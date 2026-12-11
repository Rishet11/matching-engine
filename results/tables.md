<!-- BEGIN:timer -->
| Timer measurement | Value |
| :--- | ---: |
| TSC frequency (as exposed by the hypervisor) | 1.000 GHz (1 tick = 1.000 ns) |
| Fenced timer pair (`lfence;rdtsc;lfence` .. `rdtscp;lfence`), median | 30 ns |
| Fenced timer pair, p99 | 31 ns |
| Plain `rdtsc` pair, median | 10 ns |
| Two `clock_gettime(CLOCK_MONOTONIC)` calls (vDSO) | 59 ns |
| **TSC step** (counter advances in steps of this size; every timing below is quantised to it) | **10 ticks = 10 ns** |
| Sweep: reads separated by 0-~100 ns of work (1,999,942 samples): share of deltas that are exact multiples of the step | 95.1 % (only 13 distinct delta values) |
| Back-to-back `rdtsc` reads: smallest non-zero delta / share that returned the same value | 10 ticks / 0.0 % |
| Most common back-to-back deltas (ticks: share of reads) | 10: 87.2 %, 20: 10.7 %, 11: 1.7 %, 21: 0.4 % |
<!-- END:timer -->

<!-- BEGIN:streams -->
| workload | resting orders at the end of the warm-up | resting orders over the timed window: avg (min-max) | price levels with resting orders: bid / ask (avg) | limit | cancel | modify | market | IOC |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| narrow | 3,077 | 1,926 (166-3,730) | 93 / 96 | 50.7 % | 24.3 % | 10.0 % | 10.0 % | 5.0 % |
| wide | 17,810 | 19,345 (6,345-23,230) | 1,926 / 1,757 | 50.0 % | 25.1 % | 10.0 % | 10.0 % | 5.0 % |
<!-- END:streams -->

<!-- BEGIN:latency_fenced_narrow -->
| variant | p50 | p90 | p99 | p99.9 | p99.99 | p99 run range |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 110 | 180 | 280 | 521 | 11,759 | 280-281 |
| A  map levels + std::list + unordered_map | 110 | 190 | 281 | 420 | 12,207 | 280-290 |
| B  + array levels (bitmap) | 81 | 150 | 230 | 421 | 11,903 | 210-241 |
| C  + intrusive list (new/delete) | 80 | 140 | 210 | 371 | 10,623 | 210-210 |
| D  + object pool | 80 | 130 | 191 | 360 | 9,871 | 190-200 |
| E  + flat hash id map (final) | 60 | 90 | 120 | 281 | 8,239 | 120-120 |
<!-- END:latency_fenced_narrow -->

<!-- BEGIN:latency_fenced_wide -->
| variant | p50 | p90 | p99 | p99.9 | p99.99 | p99 run range |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 171 | 311 | 481 | 852 | 12,015 | 471-491 |
| A  map levels + std::list + unordered_map | 180 | 340 | 521 | 831 | 11,807 | 521-531 |
| B  + array levels (bitmap) | 120 | 201 | 341 | 681 | 11,143 | 340-351 |
| C  + intrusive list (new/delete) | 111 | 200 | 331 | 651 | 10,967 | 331-350 |
| D  + object pool | 110 | 190 | 320 | 672 | 10,735 | 320-331 |
| E  + flat hash id map (final) | 70 | 120 | 200 | 391 | 2,065 | 180-210 |
<!-- END:latency_fenced_wide -->

<!-- BEGIN:latency_plain_narrow -->
| variant | p50 | p90 | p99 | p99.9 | p99.99 | p99 run range |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 80 | 141 | 231 | 381 | 11,727 | 231-251 |
| A  map levels + std::list + unordered_map | 71 | 151 | 250 | 381 | 11,983 | 241-251 |
| B  + array levels (bitmap) | 50 | 110 | 180 | 321 | 11,271 | 180-181 |
| C  + intrusive list (new/delete) | 50 | 101 | 171 | 311 | 11,471 | 171-180 |
| D  + object pool | 40 | 90 | 151 | 271 | 11,127 | 150-160 |
| E  + flat hash id map (final) | 20 | 50 | 81 | 130 | 772 | 81-90 |
<!-- END:latency_plain_narrow -->

<!-- BEGIN:latency_by_type_narrow -->
| op | engine | count/run | share of timed orders | p50 ns | p99 ns | p99.9 ns |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: |
| limit | reference | 1,774,362 | 50.7 % | 100 | 241 | 470 |
| limit | E +flat map | 1,774,362 | 50.7 % | 50 | 100 | 270 |
| market | reference | 349,751 | 10.0 % | 70 | 280 | 941 |
| market | E +flat map | 349,751 | 10.0 % | 60 | 121 | 431 |
| ioc | reference | 175,262 | 5.0 % | 70 | 341 | 541 |
| ioc | E +flat map | 175,262 | 5.0 % | 51 | 131 | 290 |
| cancel | reference | 851,191 | 24.3 % | 130 | 240 | 571 |
| cancel | E +flat map | 851,191 | 24.3 % | 70 | 100 | 251 |
| modify | reference | 349,434 | 10.0 % | 181 | 350 | 801 |
| modify | E +flat map | 349,434 | 10.0 % | 90 | 131 | 300 |
<!-- END:latency_by_type_narrow -->

<!-- BEGIN:latency_by_type_wide -->
| op | engine | count/run | share of timed orders | p50 ns | p99 ns | p99.9 ns |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: |
| limit | reference | 1,748,905 | 50.0 % | 131 | 350 | 601 |
| limit | E +flat map | 1,748,905 | 50.0 % | 60 | 170 | 360 |
| market | reference | 349,625 | 10.0 % | 150 | 601 | 941 |
| market | E +flat map | 349,625 | 10.0 % | 81 | 231 | 361 |
| ioc | reference | 175,279 | 5.0 % | 60 | 260 | 451 |
| ioc | E +flat map | 175,279 | 5.0 % | 50 | 140 | 290 |
| cancel | reference | 876,936 | 25.1 % | 230 | 431 | 1,162 |
| cancel | E +flat map | 876,936 | 25.1 % | 100 | 191 | 421 |
| modify | reference | 349,255 | 10.0 % | 321 | 571 | 1,353 |
| modify | E +flat map | 349,255 | 10.0 % | 120 | 240 | 501 |
<!-- END:latency_by_type_wide -->

<!-- BEGIN:throughput_narrow -->
| variant | M orders/s | ns/order | run range (M/s) | vs reference | vs previous row | heap allocs/order |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 10.78 | 92.8 | 10.0-10.9 | 1.00x |  | 1.128 |
| A  map levels + std::list + unordered_map | 10.61 | 94.3 | 9.9-10.9 | 0.98x | 0.98x | 1.128 |
| B  + array levels (bitmap) | 15.26 | 65.5 | 14.2-15.7 | 1.42x | 1.44x | 1.084 |
| C  + intrusive list (new/delete) | 15.78 | 63.4 | 15.5-16.2 | 1.46x | 1.03x | 1.084 |
| D  + object pool | 17.60 | 56.8 | 17.2-18.0 | 1.63x | 1.12x | 0.542 |
| E  + flat hash id map (final) | 30.11 | 33.2 | 29.7-30.2 | 2.79x | 1.71x | 0.000 |
<!-- END:throughput_narrow -->

<!-- BEGIN:throughput_wide -->
| variant | M orders/s | ns/order | run range (M/s) | vs reference | vs previous row | heap allocs/order |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 5.97 | 167.5 | 5.7-6.0 | 1.00x |  | 1.260 |
| A  map levels + std::list + unordered_map | 5.71 | 175.1 | 5.6-5.8 | 0.96x | 0.96x | 1.260 |
| B  + array levels (bitmap) | 10.08 | 99.2 | 9.7-10.3 | 1.69x | 1.77x | 1.133 |
| C  + intrusive list (new/delete) | 10.13 | 98.7 | 10.0-10.4 | 1.70x | 1.00x | 1.133 |
| D  + object pool | 10.80 | 92.6 | 10.5-10.9 | 1.81x | 1.07x | 0.566 |
| E  + flat hash id map (final) | 20.42 | 49.0 | 18.9-20.8 | 3.42x | 1.89x | 0.000 |
<!-- END:throughput_wide -->

<!-- BEGIN:ring_throughput -->
| configuration | M orders/s (median) | run range (M/s) | runs | vs direct |
| :--- | ---: | ---: | ---: | ---: |
| direct: one thread, engine called straight from the array | 28.82 | 27.5-29.1 | 7 | 1.00x |
| through the SPSC ring: feeder flat-out on another vCPU | 9.04 | 8.7-9.3 | 7 | 0.31x |
<!-- END:ring_throughput -->

<!-- BEGIN:ring_skew -->
| cross-vCPU probe (before each of 49 runs) | min | median | max |
| :--- | ---: | ---: | ---: |
| TSC offset estimate, consumer minus producer (ns) | -25 | -16 | 0 |
| one-way cache-line hand-off, half of a ping-pong round trip (ns) | 85 | 100 | 110 |
<!-- END:ring_skew -->

<!-- BEGIN:ring -->
| configuration | runs at target | latency p50 ns | p90 | p99 | p99 range over runs | p99.9 | service p50 ns | p99 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| direct (no ring): service time |  | 60 | 90 | 120 | 111-120 | 311 | 60 | 120 |
| ring, 1 M/s arrivals (open loop) | 7/7 | 543 | 681 | 6,491 | 4,663-8,191 | 45,215 | 60 | 171 |
| ring, 2 M/s arrivals (open loop) | 7/7 | 503 | 628 | 8,155 | 7,291-10,271 | 1,585,155 | 60 | 131 |
| ring, 4 M/s arrivals (open loop) | 7/7 | 510 | 713 | 10,679 | 8,631-1,969,156 | 127,679 | 60 | 131 |
| ring, 8 M/s arrivals (open loop) | 1/7 | 124,256,566 | 240,124,503 | 260,440,714 | 13,535-292,815,579 | 262,275,727 | 60 | 211 |
<!-- END:ring -->

<!-- BEGIN:hiccups -->
| vCPU | probe seconds | stalls >= 20 us | >= 100 us | >= 1 ms | >= 5 ms | longest stall (us) | time lost | stalls >= 20 us with a context switch | >= 1 ms with a context switch | context switches in probe (total) |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 30 | 667 | 18 | 14 | 5 | 8,662 | 0.309 % | 17 | 0 | 17 |
| 4 | 30 | 592 | 32 | 18 | 1 | 5,024 | 0.308 % | 20 | 0 | 21 |
<!-- END:hiccups -->

<!-- BEGIN:hiccups_first_session -->
| vCPU | probe seconds | stalls >= 20 us | >= 100 us | >= 1 ms | >= 5 ms | longest stall (us) | time lost |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 30 | 631 | 66 | 27 | 19 | 16,030 | 1.001 % |
| 4 | 30 | 642 | 60 | 21 | 13 | 16,037 | 0.819 % |
<!-- END:hiccups_first_session -->

<!-- BEGIN:ring_first_session -->
| ring benchmark | first session (load not recorded; 11 runs per row) | this session (serialised; 7 runs per row) |
| :--- | ---: | ---: |
| flat-out ring throughput, median (range), M orders/s | 9.02 (8.3-18.8) | 9.04 (8.7-9.3) |
| open-loop latency p50 / p99 / p99.9 (ns, medians over runs) at 1 M/s arrivals | 900 / 7,563 / 1,802,244 | 543 / 6,491 / 45,215 |
| open-loop latency p50 / p99 / p99.9 (ns, medians over runs) at 2 M/s arrivals | 784 / 11,815 / 3,602,440 | 503 / 8,155 / 1,585,155 |
| open-loop latency p50 / p99 / p99.9 (ns, medians over runs) at 4 M/s arrivals | 1,023 / 2,830,342 / 3,123,207 | 510 / 10,679 / 127,679 |
| open-loop latency p50 / p99 / p99.9 (ns, medians over runs) at 8 M/s arrivals | 2,513 / 89,215 / 196,224 | 124,256,566 / 260,440,714 / 262,275,727 |
<!-- END:ring_first_session -->

<!-- BEGIN:itch_ablation -->
| variant | M msg/s (parse+book) | ns/msg | run range (M/s) | vs A | vs previous row |
| :--- | ---: | ---: | ---: | ---: | ---: |
| A  map levels + std::list + unordered_map | 1.79 | 560 | 1.65-1.89 | 1.00x |  |
| B  + banded array levels | 2.23 | 448 | 2.04-2.29 | 1.25x | 1.25x |
| C  + intrusive list (new/delete) | 2.40 | 417 | 2.18-2.58 | 1.34x | 1.08x |
| D  + object pool | 2.34 | 428 | 2.20-2.45 | 1.31x | 0.98x |
| E  + flat hash id map (final) | 2.92 | 342 | 2.81-3.15 | 1.64x | 1.25x |
<!-- END:itch_ablation -->

<!-- BEGIN:itch_parse_split -->
| workload | parse only ns/msg | parse + book ns/msg | book only ns/msg (difference) | parse share of the total |
| :--- | ---: | ---: | ---: | ---: |
| first 70.4 M messages (to 10:30): parse only (P) | 14 |  |  |  |
|   + book, variant A | 14 | 560 | 545 | 3 % |
|   + book, variant B | 14 | 448 | 434 | 3 % |
|   + book, variant C | 14 | 417 | 403 | 3 % |
|   + book, variant D | 14 | 428 | 413 | 3 % |
|   + book, variant E | 14 | 342 | 328 | 4 % |
| whole day (268.7 M messages), raw file, variant E | 17 | 326 | 309 | 5 % |
<!-- END:itch_parse_split -->

<!-- BEGIN:itch_fullday -->
| input | messages | wall s | read (+inflate) s | parse + book s | M msg/s wall | M msg/s parse+book | ns/msg parse+book | peak live orders |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| raw file (8.25 GB, page cache + disk) | 268,744,780 | 141.5 | 54.1 | 87.5 | 1.90 | 3.07 | 326 | 1,924,078 |
| gzip file (3.52 GB, inflate with zlib) | 268,744,780 | 248.2 | 151.7 | 96.5 | 1.08 | 2.78 | 359 | 1,924,078 |
<!-- END:itch_fullday -->

<!-- BEGIN:itch_crosscheck -->
| cross-check (C++ vs independent Python) | result |
| :--- | ---: |
| messages compared | 70,442,358 |
| checkpoints compared | 15 |
| stock top-of-book/totals lines compared | 133,341 |
| distinct stocks seen | 8,891 |
| snapshot mismatches | 0 |
| message types compared / count mismatches | 18 / 0 |
| verdict | MATCH |
<!-- END:itch_crosscheck -->

<!-- BEGIN:itch_crosscheck_fullday -->
| whole-day cross-check (C++ vs independent Python) | result |
| :--- | ---: |
| messages compared | 268,744,780 |
| checkpoints compared | 13 |
| stock top-of-book/totals lines compared | 115,580 |
| distinct stocks seen | 8,891 |
| snapshot mismatches | 0 |
| message types compared / count mismatches | 18 / 0 |
| verdict | MATCH |
<!-- END:itch_crosscheck_fullday -->

<!-- BEGIN:itch_counts -->
| type | message | count (whole day) | share |
| :--- | :--- | ---: | ---: |
| A | Add order (no MPID) | 117,145,568 | 43.59 % |
| D | Order delete | 114,360,997 | 42.55 % |
| U | Order replace | 21,639,067 | 8.05 % |
| E | Order executed | 5,722,824 | 2.13 % |
| I | NOII | 4,024,315 | 1.50 % |
| X | Order cancel (partial) | 2,787,676 | 1.04 % |
| F | Add order (MPID) | 1,485,888 | 0.55 % |
| P | Trade (non-cross) | 1,218,602 | 0.45 % |
| L | Market participant position | 215,161 | 0.08 % |
| C | Order executed with price | 99,917 | 0.04 % |
| Q | Cross trade | 17,836 | 0.01 % |
| Y | Reg SHO restriction | 9,013 | 0.00 % |
| H | Trading action | 8,966 | 0.00 % |
| R | Stock directory | 8,906 | 0.00 % |
| J | LULD auction collar | 34 | 0.00 % |
| S | System event | 6 | 0.00 % |
| K | IPO quoting period | 3 | 0.00 % |
| V | MWCB decline level | 1 | 0.00 % |
|  | total | 268,744,780 |  |
<!-- END:itch_counts -->

<!-- BEGIN:load -->
| stage | runs | loadavg 1 min (median) | (max) | other vCPUs busy (median) | (max) | steal ticks (sum) | involuntary context switches of the timed thread (sum) |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| latency, fenced timer | 84 | 2.77 | 3.68 | 0.3 % | 13.3 % | 0 | 42 (39 of 84 runs) |
| latency, plain timer | 42 | 1.76 | 1.90 | 0.4 % | 11.4 % | 0 | 12 (12 of 42 runs) |
| throughput | 108 | 1.52 | 1.70 | 0.0 % | 11.6 % | 0 | 23 (23 of 108 runs) |
| ring (producer + consumer vCPUs excluded) | 49 | 1.39 | 1.63 | 0.2 % | 1.8 % | 0 | n/a |
| hiccup probe | 2 | 3.52 | 5.43 | 0.9 % | 0.9 % | 0 | 38 (2 of 2 runs) |
| ITCH full-day replays | 3 | 1.56 | 1.66 | 1.8 % | 3.5 % | 0 | 470 (3 of 3 runs) |
| ITCH ablation runs | 42 | 1.01 | 1.11 | 0.2 % | 2.6 % | 0 | 912 (42 of 42 runs) |
<!-- END:load -->

<!-- BEGIN:headline -->
|  | Result |
| :--- | :--- |
| Per-order latency, final engine, narrow synthetic stream (service time, p50 / p99 / p99.9) | **60 / 120 / 281 ns** (fenced timer; ~30 ns of timer cost included, not subtracted; every value is quantised to ~10 ns) |
| Same, wide stream (price band 1,000,000 ticks, steady state) | **70 / 200 / 391 ns** |
| Throughput, final engine, narrow / wide | **30.1 / 20.4 M orders/s** |
| Speed-up over the naive reference engine, narrow / wide | **2.8x / 3.4x** (ablation tables: each step measured) |
| Heap allocations on the hot path (final engine, timed region) | **0 / 0** (narrow / wide; counting `operator new`, the program fails otherwise) |
| ITCH 5.0, full day, 268,744,780 messages | **3.07 M msg/s** parse + book (326 ns/msg, of which 17 ns/msg is parsing alone (59.2 M msg/s)) (1.08 M msg/s wall-clock including gzip inflation, reported separately) |
| ITCH book vs independent Python parser | **0 mismatches** at 15 checkpoints over the first 70.4 M messages (10:30 prefix) and **0 mismatches** at 13 checkpoints over the whole 268.7 M-message day (top of book and totals of every stock, plus per-type counts) |
| Differential tests (reference vs variants A-E) | 5/5 runs of 10 M commands (default x2 seeds, tiny-band, invalid-heavy, modify-heavy): identical event streams; 12/12 injected bugs caught |
| Tests | 433 unit/property tests pass on Release and under ASan + UBSan; the SPSC ring tests are TSan-clean |
<!-- END:headline -->

<!-- BEGIN:glance -->
|  | Result |
| :--- | :--- |
| Latency per order, narrow stream (p50 / p99 / p99.9) | **60 / 120 / 281 ns** |
| Latency per order, wide stream (p50 / p99 / p99.9) | **70 / 200 / 391 ns** |
| Throughput, narrow / wide | **30.1 / 20.4 M orders/s** |
| Speed-up over the naive reference engine, narrow / wide | **2.8x / 3.4x** (the >= 10x target is NOT met) |
| Heap allocations on the hot path, narrow / wide | **0 / 0** (counted with a replaced `operator new`) |
| NASDAQ ITCH 5.0 full-day replay (268,744,780 messages) | **3.07 M msg/s** (parse + book) |
| ITCH book vs an independent Python parser, whole day | **0 mismatches** at 13 checkpoints |

Machine: AMD EPYC 7003 cloud VM (8 vCPU, KVM), matching thread pinned to one vCPU. Latencies are service time per order, quantised to ~10 ns, and include ~30 ns of timer cost (measured, not subtracted).
<!-- END:glance -->

<!-- BEGIN:resume -->
> Built a C++20 limit-order-book matching engine (price-time priority; limit/market/IOC/cancel/modify) with bitmap-indexed array levels, intrusive lists, an object pool and a flat hash id map: **p99 120 ns per order** (synthetic flow, one pinned vCPU of an AMD EPYC cloud VM; timings quantised to ~10 ns, ~30 ns timer overhead included), **30.1 M orders/s, 2.8x / 3.4x the throughput of a `std::map`-based reference** (narrow / wide workload; ablated one change at a time; zero hot-path heap allocations proven with a counting allocator). Differential-tested against the reference on 10M-order streams; unit tests ASan/UBSan-clean and a TSan-clean SPSC ring; replays a full 268.7M-message NASDAQ ITCH 5.0 day at 3.07 M msg/s (parse + book) with 0 mismatches at 13 checkpoints across the full day (top of book per symbol and per-type counts) against an independent Python parser.
>
> (The 120 ns p99 is the narrow synthetic workload, the wide workload is 200 ns; the throughput gain is below the 10x target, see the honest notes above.)
<!-- END:resume -->

<!-- BEGIN:targets -->
Targets: **p99 < 1 us per order is met** (120 ns narrow, 200 ns wide; timer cost included, timings quantised to ~10 ns). **>= 10x throughput over the naive engine is NOT met** (2.8x narrow / 3.4x wide) - see [Honest notes](#honest-notes-and-limitations) for why and what was and was not established. The optional Java `exchange-core` comparison was skipped.
<!-- END:targets -->

