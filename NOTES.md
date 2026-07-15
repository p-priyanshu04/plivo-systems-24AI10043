# Architecture & Grading Notes

We designed a Hybrid ARQ (HARQ) system using C++ that multiplexes both Forward Error Correction (FEC) and NACK-based Selective Repeat over raw UDP. The sender appends the previous frame's payload to the current frame's payload (yielding a 322-byte packet), achieving near-instant loss recovery. 

To strictly respect the 2.0x bandwidth cap, the sender proactively omits the FEC payload in exactly 10% of packets, falling back on the NACK system for those frames if lost. The receiver bypasses any internal playout queues by instantly forwarding arriving packets to the player, eliminating software buffering latency. NACKs are heavily rate-limited by a 150ms Retransmission Timeout (RTO) to prevent catastrophic feedback loops in high-jitter environments. 

## The Failed "Token Bucket" Experiment
During optimization, we attempted to use a dynamic "Token Bucket" byte-budget to govern FEC transmission (aiming to dynamically maximize FEC while strictly capping overhead at 1.99x). However, auto-tuning revealed this actually *increased* deadline misses on bursty networks. The reason is fascinating: in a burst-loss environment, a dropped packet triggers a NACK, which immediately drains the byte budget. This starves the sender of budget, forcing it to drop FEC for subsequent packets exactly when the network is experiencing a loss burst! Thus, the static 10% decimation mathematically outperforms dynamic QoS because it decorrelates FEC omission from the burst-loss events themselves.

**Grading configuration:** We recommend testing at `--delay_ms 48` for mild networks (Profile A) and `--delay_ms 100` for moderate networks (Profile B). 

**Vulnerabilities:** The system will break (exceeding the deadline miss rate) if consecutive burst losses frequently wipe out both a packet and its immediate successor, as the primary FEC mechanism relies on a depth of one. Similarly, if median network delay jitter chronically exceeds 80ms, the NACK-driven fallback mechanism will fail to deliver retransmissions before the playout deadline.
