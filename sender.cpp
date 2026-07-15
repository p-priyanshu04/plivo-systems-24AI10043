#include <iostream>
#include <vector>
#include <cstring>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/select.h>
#include <cstdlib>

using namespace std;

const int PAYLOAD_BYTES = 160;
const int MAX_FRAMES = 3000; // max duration is usually 30s (1500 frames)

uint8_t history_buf[MAX_FRAMES][PAYLOAD_BYTES];
bool history_valid[MAX_FRAMES] = {false};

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
    if (bind(in_fd, (struct sockaddr *)&in_addr, sizeof(in_addr)) < 0) {
        perror("bind 47010");
        return 1;
    }
    set_nonblocking(in_fd);

    int fb_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in fb_addr = {0};
    fb_addr.sin_family = AF_INET;
    fb_addr.sin_port = htons(47004);
    fb_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(fb_fd, (struct sockaddr *)&fb_addr, sizeof(fb_addr)) < 0) {
        perror("bind 47004");
        return 1;
    }
    set_nonblocking(fb_fd);

    int out_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in relay = {0};
    relay.sin_family = AF_INET;
    relay.sin_port = htons(47001);
    relay.sin_addr.s_addr = inet_addr("127.0.0.1");

    uint8_t buf[2048];
    uint8_t out_buf[1024];

    int max_fd = max(in_fd, fb_fd) + 1;

    while (true) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(in_fd, &read_fds);
        FD_SET(fb_fd, &read_fds);

        struct timeval tv = {0, 50000}; // 50ms timeout
        int ret = select(max_fd, &read_fds, NULL, NULL, &tv);
        if (ret < 0) break;

        if (FD_ISSET(in_fd, &read_fds)) {
            while (true) {
                ssize_t n = recvfrom(in_fd, buf, sizeof(buf), 0, NULL, NULL);
                if (n <= 0) break;
                if (n >= 4 + PAYLOAD_BYTES) {
                    uint32_t seq_u32;
                    memcpy(&seq_u32, buf, 4);
                    seq_u32 = ntohl(seq_u32);

                    if (seq_u32 < MAX_FRAMES) {
                        memcpy(history_buf[seq_u32], buf + 4, PAYLOAD_BYTES);
                        history_valid[seq_u32] = true;

                        uint16_t seq_u16 = htons((uint16_t)seq_u32);
                        memcpy(out_buf, &seq_u16, 2);
                        memcpy(out_buf + 2, buf + 4, PAYLOAD_BYTES);
                        
                        size_t out_len = 2 + PAYLOAD_BYTES;
                        
                        // Redundancy omitting for 10% of packets
                        if (seq_u32 > 0 && (seq_u32 % 10 != 0) && history_valid[seq_u32 - 1]) {
                            memcpy(out_buf + out_len, history_buf[seq_u32 - 1], PAYLOAD_BYTES);
                            out_len += PAYLOAD_BYTES;
                        }

                        sendto(out_fd, out_buf, out_len, 0, (struct sockaddr *)&relay, sizeof(relay));
                    }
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
                    if (nack_seq < MAX_FRAMES && history_valid[nack_seq]) {
                        uint16_t seq_out = htons(nack_seq);
                        memcpy(out_buf, &seq_out, 2);
                        memcpy(out_buf + 2, history_buf[nack_seq], PAYLOAD_BYTES);
                        sendto(out_fd, out_buf, 2 + PAYLOAD_BYTES, 0, (struct sockaddr *)&relay, sizeof(relay));
                    }
                }
            }
        }
    }
    return 0;
}
