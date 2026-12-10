<!-- BEGIN:timer -->
| Timer measurement | Value |
| :--- | ---: |
| TSC frequency (as exposed by the hypervisor) | 1.000 GHz (1 tick = 1.000 ns) |
| Fenced timer pair (`lfence;rdtsc;lfence` .. `rdtscp;lfence`), median | 30 ns |
| Fenced timer pair, p99 | 31 ns |
| Plain `rdtsc` pair, median | 10 ns |
| Two `clock_gettime(CLOCK_MONOTONIC)` calls (vDSO) | 59 ns |
<!-- END:timer -->

<!-- BEGIN:latency_fenced_narrow -->
| variant | p50 | p90 | p99 | p99.9 | p99.99 | p99 run range |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 110 | 180 | 271 | 441 | 11,431 | 270-330 |
| A  map levels + std::list + unordered_map | 110 | 190 | 281 | 441 | 11,311 | 280-291 |
| B  + array levels (bitmap) | 81 | 140 | 220 | 410 | 9,543 | 210-301 |
| C  + intrusive list (new/delete) | 80 | 140 | 211 | 391 | 10,743 | 210-230 |
| D  + object pool | 80 | 130 | 191 | 361 | 10,135 | 190-200 |
| E  + flat hash id map (final) | 60 | 90 | 120 | 291 | 8,543 | 111-120 |
<!-- END:latency_fenced_narrow -->

<!-- BEGIN:latency_fenced_wide -->
| variant | p50 | p90 | p99 | p99.9 | p99.99 | p99 run range |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 130 | 301 | 461 | 1,122 | 13,527 | 451-551 |
| A  map levels + std::list + unordered_map | 130 | 351 | 581 | 1,453 | 14,583 | 531-811 |
| B  + array levels (bitmap) | 80 | 221 | 361 | 892 | 12,551 | 331-511 |
| C  + intrusive list (new/delete) | 70 | 220 | 371 | 741 | 11,599 | 350-521 |
| D  + object pool | 70 | 190 | 281 | 741 | 11,703 | 251-341 |
| E  + flat hash id map (final) | 60 | 120 | 190 | 441 | 9,679 | 171-220 |
<!-- END:latency_fenced_wide -->

<!-- BEGIN:latency_plain_narrow -->
| variant | p50 | p90 | p99 | p99.9 | p99.99 | p99 run range |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 80 | 150 | 250 | 431 | 12,143 | 240-270 |
| A  map levels + std::list + unordered_map | 80 | 151 | 251 | 421 | 12,287 | 250-271 |
| B  + array levels (bitmap) | 50 | 110 | 181 | 341 | 9,951 | 180-190 |
| C  + intrusive list (new/delete) | 50 | 101 | 180 | 330 | 9,327 | 171-190 |
| D  + object pool | 40 | 91 | 160 | 311 | 8,943 | 160-161 |
| E  + flat hash id map (final) | 20 | 50 | 81 | 140 | 1,322 | 81-90 |
<!-- END:latency_plain_narrow -->

<!-- BEGIN:latency_by_type_narrow -->
| op | engine | count/run | p50 ns | p99 ns | p99.9 ns |
| :--- | :--- | ---: | ---: | ---: | ---: |
| limit | reference | 1,774,362 | 100 | 231 | 401 |
| limit | E +flat map | 1,774,362 | 50 | 100 | 281 |
| market | reference | 349,751 | 70 | 270 | 521 |
| market | E +flat map | 349,751 | 60 | 121 | 461 |
| ioc | reference | 175,262 | 70 | 340 | 491 |
| ioc | E +flat map | 175,262 | 51 | 131 | 281 |
| cancel | reference | 851,191 | 130 | 230 | 401 |
| cancel | E +flat map | 851,191 | 70 | 100 | 280 |
| modify | reference | 349,434 | 181 | 341 | 581 |
| modify | E +flat map | 349,434 | 90 | 131 | 331 |
<!-- END:latency_by_type_narrow -->

<!-- BEGIN:latency_by_type_wide -->
| op | engine | count/run | p50 ns | p99 ns | p99.9 ns |
| :--- | :--- | ---: | ---: | ---: | ---: |
| limit | reference | 2,586,474 | 130 | 421 | 1,092 |
| limit | E +flat map | 2,586,474 | 60 | 161 | 411 |
| market | reference | 350,021 | 50 | 251 | 561 |
| market | E +flat map | 350,021 | 60 | 150 | 471 |
| ioc | reference | 175,128 | 60 | 310 | 491 |
| ioc | E +flat map | 175,128 | 60 | 151 | 301 |
| cancel | reference | 37,678 | 231 | 451 | 1,273 |
| cancel | E +flat map | 37,678 | 100 | 171 | 702 |
| modify | reference | 350,699 | 310 | 591 | 1,743 |
| modify | E +flat map | 350,699 | 120 | 251 | 812 |
<!-- END:latency_by_type_wide -->

<!-- BEGIN:throughput_narrow -->
| variant | M orders/s | ns/order | run range (M/s) | vs reference | vs previous row | heap allocs/order |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 10.57 | 94.6 | 10.2-10.8 | 1.00x |  | 1.128 |
| A  map levels + std::list + unordered_map | 10.47 | 95.5 | 10.3-10.7 | 0.99x | 0.99x | 1.128 |
| B  + array levels (bitmap) | 15.13 | 66.1 | 14.3-15.6 | 1.43x | 1.44x | 1.084 |
| C  + intrusive list (new/delete) | 15.27 | 65.5 | 13.8-15.6 | 1.44x | 1.01x | 1.084 |
| D  + object pool | 17.49 | 57.2 | 16.8-17.8 | 1.65x | 1.15x | 0.542 |
| E  + flat hash id map (final) | 29.32 | 34.1 | 28.6-30.0 | 2.77x | 1.68x | 0.000 |
<!-- END:throughput_narrow -->

<!-- BEGIN:throughput_wide -->
| variant | M orders/s | ns/order | run range (M/s) | vs reference | vs previous row | heap allocs/order |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| naive reference | 5.03 | 198.8 | 4.8-5.1 | 1.00x |  | 1.674 |
| A  map levels + std::list + unordered_map | 4.91 | 203.7 | 3.1-5.3 | 0.98x | 0.98x | 1.674 |
| B  + array levels (bitmap) | 7.67 | 130.3 | 7.0-8.1 | 1.52x | 1.56x | 1.571 |
| C  + intrusive list (new/delete) | 7.60 | 131.6 | 7.3-7.9 | 1.51x | 0.99x | 1.571 |
| D  + object pool | 8.18 | 122.2 | 7.9-8.3 | 1.63x | 1.08x | 0.785 |
| E  + flat hash id map (final) | 18.23 | 54.9 | 16.6-19.3 | 3.62x | 2.23x | 0.000 |
<!-- END:throughput_wide -->

<!-- BEGIN:ring_throughput -->
| configuration | M orders/s (median) | run range (M/s) | runs | vs direct |
| :--- | ---: | ---: | ---: | ---: |
| direct: one thread, engine called straight from the array | 30.66 | 29.4-31.6 | 11 | 1.00x |
| through the SPSC ring: feeder flat-out on another vCPU | 9.02 | 8.3-18.8 | 11 | 0.29x |
<!-- END:ring_throughput -->

<!-- BEGIN:ring_skew -->
| cross-vCPU probe (before each of 77 runs) | min | median | max |
| :--- | ---: | ---: | ---: |
| TSC offset estimate, consumer minus producer (ns) | -65 | -20 | 45 |
| one-way cache-line hand-off, half of a ping-pong round trip (ns) | 40 | 160 | 230 |
<!-- END:ring_skew -->

<!-- BEGIN:ring -->
| configuration | runs at target | latency p50 ns | p90 | p99 | p99 range over runs | p99.9 | service p50 ns | p99 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| direct (no ring): service time |  | 60 | 90 | 130 | 121-131 | 280 | 60 | 130 |
| ring, 1 M/s arrivals (open loop) | 11/11 | 900 | 988 | 7,563 | 6,627-20,911 | 1,802,244 | 60 | 160 |
| ring, 2 M/s arrivals (open loop) | 11/11 | 784 | 972 | 11,815 | 9,943-1,225,730 | 3,602,440 | 60 | 160 |
| ring, 4 M/s arrivals (open loop) | 9/11 | 1,023 | 6,447 | 2,830,342 | 8,935-36,765,787 | 3,123,207 | 51 | 200 |
| ring, 8 M/s arrivals (open loop) | 6/11 | 2,513 | 5,947 | 89,215 | 16,751-394,265,560 | 196,224 | 51 | 120 |
<!-- END:ring -->

<!-- BEGIN:hiccups -->
| vCPU | probe seconds | stalls >= 20 us | >= 100 us | >= 1 ms | >= 5 ms | longest stall (us) | time lost |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 30 | 631 | 66 | 27 | 19 | 16,030 | 1.001 % |
| 4 | 30 | 642 | 60 | 21 | 13 | 16,037 | 0.819 % |
<!-- END:hiccups -->

<!-- BEGIN:itch_ablation -->
| variant | M msg/s (parse+book) | ns/msg | run range (M/s) | vs A | vs previous row |
| :--- | ---: | ---: | ---: | ---: | ---: |
| A  map levels + std::list + unordered_map | 1.76 | 568 | 1.53-1.83 | 1.00x |  |
| B  + banded array levels | 2.13 | 470 | 2.01-2.23 | 1.21x | 1.21x |
| C  + intrusive list (new/delete) | 2.29 | 437 | 2.19-2.39 | 1.30x | 1.08x |
| D  + object pool | 2.22 | 451 | 2.16-2.36 | 1.26x | 0.97x |
| E  + flat hash id map (final) | 2.93 | 341 | 2.71-3.17 | 1.67x | 1.32x |
<!-- END:itch_ablation -->

<!-- BEGIN:itch_fullday -->
| input | messages | wall s | read (+inflate) s | parse + book s | M msg/s wall | M msg/s parse+book | ns/msg parse+book | peak live orders |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| raw file (8.25 GB, page cache + disk) | 268,744,780 | 107.7 | 15.7 | 92.0 | 2.50 | 2.92 | 342 | 1,924,078 |
| gzip file (3.52 GB, inflate with zlib) | 268,744,780 | 145.2 | 52.8 | 92.4 | 1.85 | 2.91 | 344 | 1,924,078 |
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

