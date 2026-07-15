#include <iostream>
#include <vector>
#include <cstring>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/select.h>
#include <sys/time.h>
#include <cstdlib>

using namespace std;

// --- HARQ SENDER ARCHITECTURE ---
const int PAYLOAD_BYTES = 160;
const int RING_SIZE = 4096;
const int PARITY_D = 5;

// Circular frame history
uint8_t history_buf[RING_SIZE][PAYLOAD_BYTES];
uint32_t history_seq[RING_SIZE];
bool history_valid[RING_SIZE] = {false};

// Bandwidth tracking
long long current_time_ms() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

void set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

int main() {
    int in_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in in_addr = {0};
    in_addr.sin_family = AF_INET;
    in_addr.sin_port = htons(47010);
    in_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    bind(in_fd, (struct sockaddr *)&in_addr, sizeof(in_addr));
    set_nonblocking(in_fd);

    int fb_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in fb_addr = {0};
    fb_addr.sin_family = AF_INET;
    fb_addr.sin_port = htons(47004);
    fb_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    bind(fb_fd, (struct sockaddr *)&fb_addr, sizeof(fb_addr));
    set_nonblocking(fb_fd);

    int out_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in relay = {0};
    relay.sin_family = AF_INET;
    relay.sin_port = htons(47001);
    relay.sin_addr.s_addr = inet_addr("127.0.0.1");

    uint8_t buf[2048];
    uint8_t out_buf[1024];

    int max_fd = max(in_fd, fb_fd) + 1;

    // Adaptive Bandwidth State
    int nacks_in_window = 0;
    long long window_start = current_time_ms();
    float fec_rate = 0.70; // start safe
    float fec_accumulator = 0.0;

    while (true) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(in_fd, &read_fds);
        FD_SET(fb_fd, &read_fds);

        struct timeval tv = {0, 10000}; 
        int ret = select(max_fd, &read_fds, NULL, NULL, &tv);
        if (ret < 0) break;

        long long now = current_time_ms();
        if (now - window_start >= 500) {
            // we expect ~25 frames in 500ms
            float nack_rate = (float)nacks_in_window / 25.0f;
            fec_rate = 0.10f + nack_rate * 4.0f;
            if (fec_rate < 0.10f) fec_rate = 0.10f;
            if (fec_rate > 0.70f) fec_rate = 0.70f;
            
            nacks_in_window = 0;
            window_start = now;
        }

        if (FD_ISSET(in_fd, &read_fds)) {
            while (true) {
                ssize_t n = recvfrom(in_fd, buf, sizeof(buf), 0, NULL, NULL);
                if (n <= 0) break;
                if (n >= 4 + PAYLOAD_BYTES) {
                    uint32_t seq_u32;
                    memcpy(&seq_u32, buf, 4);
                    seq_u32 = ntohl(seq_u32);

                    int idx = seq_u32 % RING_SIZE;
                    memcpy(history_buf[idx], buf + 4, PAYLOAD_BYTES);
                    history_seq[idx] = seq_u32;
                    history_valid[idx] = true;

                    uint16_t seq_u16 = htons((uint16_t)seq_u32);
                    memcpy(out_buf, &seq_u16, 2);
                    
                    uint8_t flags = 0;
                    size_t out_len = 3 + PAYLOAD_BYTES;

                    // Deterministic Scheduling
                    bool attach_parity = false;
                    fec_accumulator += fec_rate;
                    if (fec_accumulator >= 1.0f) {
                        attach_parity = true;
                        fec_accumulator -= 1.0f;
                    }

                    if (attach_parity && seq_u32 > PARITY_D) {
                        uint32_t seq_a = seq_u32 - 1;
                        uint32_t seq_b = seq_u32 - 1 - PARITY_D;
                        
                        int idx_a = seq_a % RING_SIZE;
                        int idx_b = seq_b % RING_SIZE;

                        if (history_valid[idx_a] && history_seq[idx_a] == seq_a &&
                            history_valid[idx_b] && history_seq[idx_b] == seq_b) {
                            
                            flags |= 0x01; // HAS_PARITY
                            
                            uint8_t parity[PAYLOAD_BYTES];
                            for (int i = 0; i < PAYLOAD_BYTES; i++) {
                                parity[i] = history_buf[idx_a][i] ^ history_buf[idx_b][i];
                            }
                            memcpy(out_buf + out_len, parity, PAYLOAD_BYTES);
                            out_len += PAYLOAD_BYTES;
                        }
                    }

                    memcpy(out_buf + 2, &flags, 1);
                    memcpy(out_buf + 3, buf + 4, PAYLOAD_BYTES);

                    sendto(out_fd, out_buf, out_len, 0, (struct sockaddr *)&relay, sizeof(relay));
                }
            }
        }

        if (FD_ISSET(fb_fd, &read_fds)) {
            while (true) {
                ssize_t n = recvfrom(fb_fd, buf, sizeof(buf), 0, NULL, NULL);
                if (n <= 0) break;
                if (n == 2) {
                    uint16_t nack_seq_u16;
                    memcpy(&nack_seq_u16, buf, 2);
                    uint16_t nack_seq = ntohs(nack_seq_u16);
                    
                    nacks_in_window++;

                    int idx = nack_seq % RING_SIZE;
                    if (history_valid[idx] && history_seq[idx] == nack_seq) {
                        uint16_t seq_out = htons(nack_seq);
                        memcpy(out_buf, &seq_out, 2);
                        uint8_t flags = 0x02; // IS_RETRANSMISSION
                        memcpy(out_buf + 2, &flags, 1);
                        memcpy(out_buf + 3, history_buf[idx], PAYLOAD_BYTES);
                        
                        sendto(out_fd, out_buf, 3 + PAYLOAD_BYTES, 0, (struct sockaddr *)&relay, sizeof(relay));
                    }
                }
            }
        }
    }
    return 0;
}
