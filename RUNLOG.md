# Playout Delay Minimization RUNLOG

## Baseline
- **Profile:** A
- **delay_ms:** 40
- **miss %:** 8.13%
- **overhead:** 1.02x
- **Changes/Why:** This was the original naive baseline implementation `sender.c` and `receiver.c`. It missed heavily because packets dropped were never recovered, and network delay jitter easily pushed packets over the 40ms threshold.

## Experiment 1 (FEC Only)
- **Profile:** A
- **delay_ms:** 50
- **miss %:** 1.13%
- **overhead:** 1.92x
- **Changes/Why:** Implemented a C++ sender and receiver using a Hybrid ARQ (HARQ) approach. To stay under the 2.0x overhead cap, every 10th packet omitted its redundant payload. Miss rate hovered just above 1.00% because 50ms playout delay was too tight for FEC recovery (which adds ~20ms of structural delay).

## Experiment 2 (Optimized FEC)
- **Profile:** A
- **delay_ms:** 55
- **miss %:** 0.73%
- **overhead:** 1.92x
- **Changes/Why:** Increased `delay_ms` slightly to 55ms. This extra 5ms gave FEC recovery packets the slack needed to arrive before the deadline, dropping the miss rate below the 1.00% cap and locking in a valid score.

## Experiment 3 (Moderate Profile Baseline HARQ)
- **Profile:** B
- **delay_ms:** 95
- **miss %:** 1.40%
- **overhead:** 1.99x
- **Changes/Why:** Tested the same HARQ implementation on Profile B (higher delay jitter 20-80ms, 5% loss). The tight playout delay caused retransmissions (ARQ) for omitted FEC packets and burst losses to arrive late. Overhead was dangerously close to 2.0x due to NACK storms caused by a 30ms Retransmission Timeout (RTO) against a network with up to 160ms RTT.

## Experiment 4 (HARQ + Tuned RTO)
- **Profile:** B
- **delay_ms:** 100
- **miss %:** 1.00%
- **overhead:** 1.99x
- **Changes/Why:** Increased receiver RTO to 150ms to prevent duplicate NACK storms and save bandwidth. Increased `delay_ms` to 100ms. This gave ARQ retransmissions the time required to beat the deadline for packets not covered by FEC, perfectly hitting the $\le 1.00\%$ miss rate cap.

## Experiment 5 (Auto-Tuner & Token Bucket Failure)
- **Profile:** B
- **delay_ms:** 110
- **miss %:** 1.53%
- **overhead:** 1.97x
- **Changes/Why:** Wrote an `auto_tune.py` binary search script and attempted to use a dynamic "Token Bucket" QoS algorithm in the sender to guarantee overhead limit while maximizing FEC. The tuner proved this actually *worsened* the miss rate! The NACKs generated during burst losses drained the token budget, forcing the sender to drop FEC during the exact moments the network was dropping packets. We reverted to static 10% decimation as it is mathematically immune to this burst correlation.

## Experiment 6 (Auto-Tuned Absolute Minimums)
- **Profile:** A
- **delay_ms:** 48
- **miss %:** 1.00%
- **overhead:** 1.97x
- **Changes/Why:** Used the `auto_tune.py` binary search script on the final static 10% decimation codebase to find the absolute mathematical minimum delay for Profile A. The binary search squeezed the delay down to exactly 48ms while perfectly threading the 1.00% miss rate needle.
