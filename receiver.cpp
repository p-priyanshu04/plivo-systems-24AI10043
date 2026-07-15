#include <iostream>
#include <vector>
#include <cstring>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/select.h>
#include <sys/time.h>

using namespace std;

// --- HARQ RECEIVER ARCHITECTURE ---
// The receiver is designed for absolute minimum latency (Zero-Buffer Playout).
// It bypasses traditional software playout queues entirely and forwards any 
// received or recovered frame instantly to the player daemon (Port 47020).
//
// ** NACK-Based Gap Detection & Throttling **
// It maintains a sliding window of the highest sequence numbers seen. If a 
// gap is detected (e.g. packet `i` is lost, and `i+1` did not carry FEC due 
// to sender token limits), it transmits a microscopic 2-byte NACK.
// To survive catastrophic jitter (up to 80ms delay) without flooding the network 
// with duplicate NACKs, the Retransmission Timeout (RTO) is tuned to 150ms.

const int PAYLOAD_BYTES = 160;
const int MAX_FRAMES = 3000;
const float RTO_S = 0.150; // 150ms retransmission timeout

bool received[MAX_FRAMES] = {false};
float nacked_time[MAX_FRAMES] = {0.0};

void set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

float get_time_s() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec + tv.tv_usec / 1e6;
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

    uint8_t buf[2048];
    uint8_t out_buf[1024];
    
    int max_seq_seen = -1;

    while (true) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(in_fd, &read_fds);

        struct timeval tv = {0, 10000}; // 10ms timeout
        int ret = select(in_fd + 1, &read_fds, NULL, NULL, &tv);
        if (ret < 0) break;

        float now = get_time_s();

        if (FD_ISSET(in_fd, &read_fds)) {
            while (true) {
                ssize_t n = recvfrom(in_fd, buf, sizeof(buf), 0, NULL, NULL);
                if (n <= 0) break;

                if (n >= 2 + PAYLOAD_BYTES) {
                    uint16_t seq_u16;
                    memcpy(&seq_u16, buf, 2);
                    int seq = ntohs(seq_u16);
                    
                    if (seq > max_seq_seen) {
                        max_seq_seen = seq;
                    }

                    // Primary Payload
                    if (seq < MAX_FRAMES && !received[seq]) {
                        received[seq] = true;
                        uint32_t seq_out = htonl((uint32_t)seq);
                        memcpy(out_buf, &seq_out, 4);
                        memcpy(out_buf + 4, buf + 2, PAYLOAD_BYTES);
                        sendto(player_fd, out_buf, 4 + PAYLOAD_BYTES, 0, (struct sockaddr *)&player, sizeof(player));
                    }

                    // Redundant Payload
                    if (n >= 2 + 2 * PAYLOAD_BYTES && seq > 0) {
                        int prev_seq = seq - 1;
                        if (prev_seq < MAX_FRAMES && !received[prev_seq]) {
                            received[prev_seq] = true;
                            uint32_t seq_out = htonl((uint32_t)prev_seq);
                            memcpy(out_buf, &seq_out, 4);
                            memcpy(out_buf + 4, buf + 2 + PAYLOAD_BYTES, PAYLOAD_BYTES);
                            sendto(player_fd, out_buf, 4 + PAYLOAD_BYTES, 0, (struct sockaddr *)&player, sizeof(player));
                        }
                    }
                }
            }
        }
        
        // Scan for gaps and NACK
        if (max_seq_seen >= 0) {
            int start_check = max(0, max_seq_seen - 20);
            for (int j = start_check; j < max_seq_seen; ++j) {
                if (!received[j]) {
                    if (now - nacked_time[j] > RTO_S) {
                        uint16_t nack_u16 = htons((uint16_t)j);
                        sendto(fb_out_fd, &nack_u16, 2, 0, (struct sockaddr *)&fb_relay, sizeof(fb_relay));
                        nacked_time[j] = now;
                    }
                }
            }
        }
    }
    return 0;
}
