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

const int PAYLOAD_BYTES = 160;
const int RING_SIZE = 4096;
const int PARITY_D = 5;

bool frame_received[RING_SIZE] = {false};
uint32_t frame_seq[RING_SIZE];
uint8_t frame_buf[RING_SIZE][PAYLOAD_BYTES];

bool parity_received[RING_SIZE] = {false};
uint32_t parity_seq[RING_SIZE];
uint8_t parity_buf[RING_SIZE][PAYLOAD_BYTES];

float nacked_time[RING_SIZE] = {0.0};
uint32_t nacked_seq[RING_SIZE];

void set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

float get_time_s() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec + tv.tv_usec / 1e6;
}

void forward_to_player(int fd, struct sockaddr_in& player, uint32_t seq, uint8_t* payload) {
    uint8_t out_buf[1024];
    uint32_t seq_out = htonl(seq);
    memcpy(out_buf, &seq_out, 4);
    memcpy(out_buf + 4, payload, PAYLOAD_BYTES);
    sendto(fd, out_buf, 4 + PAYLOAD_BYTES, 0, (struct sockaddr *)&player, sizeof(player));
}

int main() {
    int in_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in in_addr = {0};
    in_addr.sin_family = AF_INET;
    in_addr.sin_port = htons(47002);
    in_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(in_fd, (struct sockaddr *)&in_addr, sizeof(in_addr)) < 0) {
        perror("bind 47002");
        return 1;
    }
    set_nonblocking(in_fd);

    int fb_out_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in fb_relay = {0};
    fb_relay.sin_family = AF_INET;
    fb_relay.sin_port = htons(47003);
    fb_relay.sin_addr.s_addr = inet_addr("127.0.0.1");

    int player_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in player = {0};
    player.sin_family = AF_INET;
    player.sin_port = htons(47020);
    player.sin_addr.s_addr = inet_addr("127.0.0.1");

    float rto_s = 0.150;
    const char* env_delay = getenv("DELAY_MS");
    if (env_delay) {
        int delay_ms = atoi(env_delay);
        rto_s = delay_ms * 0.001f * 0.8f;
        if (rto_s < 0.020f) rto_s = 0.020f;
    }

    uint8_t buf[2048];
    int max_seq_seen = -1;

    while (true) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(in_fd, &read_fds);

        struct timeval tv = {0, 10000}; // 10ms timeout
        int ret = select(in_fd + 1, &read_fds, NULL, NULL, &tv);
        if (ret < 0) break;

        float now = get_time_s();
        bool received_new_data = false;

        if (FD_ISSET(in_fd, &read_fds)) {
            while (true) {
                ssize_t n = recvfrom(in_fd, buf, sizeof(buf), 0, NULL, NULL);
                if (n <= 0) break;

                // Minimum packet is seq (2) + flags (1) + payload (160) = 163 bytes
                if (n >= 3 + PAYLOAD_BYTES) {
                    uint16_t seq_u16;
                    memcpy(&seq_u16, buf, 2);
                    uint32_t seq = ntohs(seq_u16);
                    uint8_t flags = buf[2];
                    
                    if ((int)seq > max_seq_seen) {
                        max_seq_seen = seq;
                    }

                    int idx = seq % RING_SIZE;

                    // Save Primary Payload
                    if (!frame_received[idx] || frame_seq[idx] != seq) {
                        frame_received[idx] = true;
                        frame_seq[idx] = seq;
                        memcpy(frame_buf[idx], buf + 3, PAYLOAD_BYTES);
                        forward_to_player(player_fd, player, seq, frame_buf[idx]);
                        received_new_data = true;
                    }

                    // Save Parity if attached
                    if ((flags & 0x01) && n >= 3 + 2 * PAYLOAD_BYTES && seq > PARITY_D) {
                        if (!parity_received[idx] || parity_seq[idx] != seq) {
                            parity_received[idx] = true;
                            parity_seq[idx] = seq;
                            memcpy(parity_buf[idx], buf + 3 + PAYLOAD_BYTES, PAYLOAD_BYTES);
                            received_new_data = true;
                        }
                    }
                }
            }
        }
        
        // Iterative XOR Recovery
        if (received_new_data && max_seq_seen >= 0) {
            bool recovered_something = true;
            while (recovered_something) {
                recovered_something = false;
                
                int start_scan = max(0, max_seq_seen - 100);
                for (int p_seq = start_scan; p_seq <= max_seq_seen; p_seq++) {
                    int p_idx = p_seq % RING_SIZE;
                    
                    if (parity_received[p_idx] && parity_seq[p_idx] == (uint32_t)p_seq) {
                        uint32_t seq_a = p_seq - 1;
                        uint32_t seq_b = p_seq - 1 - PARITY_D;
                        
                        int idx_a = seq_a % RING_SIZE;
                        int idx_b = seq_b % RING_SIZE;
                        
                        bool have_a = frame_received[idx_a] && frame_seq[idx_a] == seq_a;
                        bool have_b = frame_received[idx_b] && frame_seq[idx_b] == seq_b;
                        
                        if (have_a && !have_b) {
                            for (int i=0; i<PAYLOAD_BYTES; i++) {
                                frame_buf[idx_b][i] = parity_buf[p_idx][i] ^ frame_buf[idx_a][i];
                            }
                            frame_seq[idx_b] = seq_b;
                            frame_received[idx_b] = true;
                            forward_to_player(player_fd, player, seq_b, frame_buf[idx_b]);
                            recovered_something = true;
                        } else if (!have_a && have_b) {
                            for (int i=0; i<PAYLOAD_BYTES; i++) {
                                frame_buf[idx_a][i] = parity_buf[p_idx][i] ^ frame_buf[idx_b][i];
                            }
                            frame_seq[idx_a] = seq_a;
                            frame_received[idx_a] = true;
                            forward_to_player(player_fd, player, seq_a, frame_buf[idx_a]);
                            recovered_something = true;
                        }
                    }
                }
            }
        }

        // Scan for gaps and NACK
        if (max_seq_seen >= 0) {
            int start_check = max(0, max_seq_seen - 20);
            for (int j = start_check; j < max_seq_seen; ++j) {
                int j_idx = j % RING_SIZE;
                if (!frame_received[j_idx] || frame_seq[j_idx] != (uint32_t)j) {
                    if (nacked_seq[j_idx] != (uint32_t)j || now - nacked_time[j_idx] > rto_s) {
                        uint16_t nack_u16 = htons((uint16_t)j);
                        sendto(fb_out_fd, &nack_u16, 2, 0, (struct sockaddr *)&fb_relay, sizeof(fb_relay));
                        nacked_time[j_idx] = now;
                        nacked_seq[j_idx] = j;
                    }
                }
            }
        }
    }
    return 0;
}
