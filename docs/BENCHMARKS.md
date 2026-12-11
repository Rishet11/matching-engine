# Benchmarks

Methodology, every measured table, and the full list of caveats. Every number here is spliced in from
[`results/`](../results/) by `scripts/update_readme.py`.

## Headline results

AMD EPYC 7003 cloud VM, 8 vCPU, KVM; matching thread pinned to one vCPU; GCC 13.3 `-O3 -march=native`.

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

<!-- BEGIN:targets -->
Targets: **p99 < 1 us per order is met** (120 ns narrow, 200 ns wide; timer cost included, timings quantised to ~10 ns). **>= 10x throughput over the naive engine is NOT met** (2.8x narrow / 3.4x wide) - see [Honest notes](#honest-notes-and-limitations) for why and what was and was not established. The optional Java `exchange-core` comparison was skipped.
<!-- END:targets -->

## Benchmark methodology

* **Machine**: AMD EPYC 7003 cloud VM (8 vCPU, KVM), 15.6 GB RAM, GCC 13.3, `-O3 -march=native`
  (details in `results/system.json`). This is a *shared virtual machine*: other tenants can disturb
  it, and the numbers below are what this VM measured, not what dedicated bare metal would give.
* **Pinning.** The matching thread is pinned to one vCPU with `sched_setaffinity` (vCPU 2); in the ring
  benchmark the feeder is pinned to another (vCPU 4). The benchmark verifies it stayed on the requested CPU.
  `lscpu` reports one thread per core, but the hypervisor's vCPU-to-host-thread mapping is invisible from the
  guest, so *whether the two vCPUs share a physical SMT sibling is unknown* and the cross-thread numbers may
  or may not include SMT interference.
* **Timing.** Per-order latency is `lfence; rdtsc` before and `rdtscp; lfence` after each `process()` call.
  The TSC is exposed at 1.000 GHz (1 tick = 1 ns), but on this VM it advances in steps of ~10 ticks, so
  every latency below is **quantised to ~10 ns** (measured in `me_bench info`, Timer table). The fenced timer pair has
  its own cost of about 30 ns (10 ns for an unfenced `rdtsc` pair), **measured and reported but not
  subtracted** - it is part of every latency number below, which is therefore slightly pessimistic for
  p50. Samples go to a pre-faulted array and the histogram (HdrHistogram-style, 3 significant digits)
  is built *afterwards*, so no histogram work is inside the timed region; the histogram percentiles are
  checked against exact sorted percentiles (largest discrepancy is recorded in the CSV).
* **Protocol.** The command stream is generated up front (same stream for every variant and run). Each run
  builds a **fresh** engine, replays 500,000 warm-up commands untimed (pool, hash map, caches and branch
  predictors warm), then times 3.5M commands. Reported numbers are the **median over 7 runs**; the min-max
  spread is shown. Throughput runs time whole batches with no per-order timer (9 runs).
  Steal time (`/proc/stat`) is sampled around every run and is zero in all recorded runs.
* **What the latency is.** A flat-out replay measures *service time* per order. It says nothing about
  queueing delay at a given arrival rate, so it understates what a client would see under bursts
  (coordinated omission). The ring benchmark therefore also reports an **open-loop** run: orders are released
  on a fixed schedule and latency is measured from the *intended* send time, so a backlog shows up in the tail.
* **Workloads.** `narrow`: 20,000-tick band, orders within a few hundred ticks of a drifting mid, about 2k
  resting orders - everything fits in L1/L2 and array levels are at their best. `wide`: 1,000,000-tick
  band (64 MB of level slots), ~1,800 levels per side and ~19k resting orders on average over the timed
  window (the book is already at that size when the untimed warm-up ends, so the timed part is steady
  state, not a ramp-up) - the working set is far beyond L2. In both, the *timed* mix is 50/25/10/10/5 %
  limit/cancel/modify/market/IOC, as measured by `me_stream_stats` on the exact benchmark streams (table
  below). Real ITCH data is the third workload (ITCH replay ablation).

<!-- BEGIN:streams -->
| workload | resting orders at the end of the warm-up | resting orders over the timed window: avg (min-max) | price levels with resting orders: bid / ask (avg) | limit | cancel | modify | market | IOC |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| narrow | 3,077 | 1,926 (166-3,730) | 93 / 96 | 50.7 % | 24.3 % | 10.0 % | 10.0 % | 5.0 % |
| wide | 17,810 | 19,345 (6,345-23,230) | 1,926 / 1,757 | 50.0 % | 25.1 % | 10.0 % | 10.0 % | 5.0 % |
<!-- END:streams -->

## Results

Everything in this section is generated by `scripts/run_benchmarks.sh` from the raw CSV/JSON under
[`results/`](../results/) (`scripts/make_report.py` writes `results/tables.md`, `summary.json` and the
charts; `scripts/update_readme.py` splices the tables below). Machine: **AMD EPYC 7003 cloud VM (8 vCPU,
KVM)**, 15.6 GB, Ubuntu 24.04, kernel 6.1, GCC 13.3, `-O3 -march=native`, matching thread pinned to vCPU 2 (full
details: [`results/system.json`](../results/system.json)).

### Timer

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

### Per-order latency (service time, flat-out replay, nanoseconds)

Median over 7 runs per variant, 3.5 M timed orders per run after a 500 k warm-up, fenced timer, timer cost
(~30 ns) **included** (see "Benchmark methodology"). "p99 run range" is the min-max of the p99 across the
7 runs.

**Narrow workload**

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

**Wide workload**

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

![latency percentiles](../results/charts/latency_percentiles.png)

Timer sensitivity - the same narrow workload with a bare `rdtsc` pair (10 ns of timer cost instead of 30 ns,
but not serialised, so the measured instruction window can leak across the timer; it is a cross-check, not
the headline):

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

Per operation type (final engine vs reference, fenced timer). The mixes differ because the generator keeps
the live book near a target size: the narrow stream is 51 % limit / 24 % cancel / 10 % modify / 10 % market /
5 % IOC, the wide stream (whose book is still growing) is 74 % limit / 1 % cancel with the same
modify/market/IOC shares.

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

### Throughput and ablation (synthetic streams)

Whole-batch timing without per-order timers, median of 9 runs. Each row changes one thing relative to the row
above ("vs previous row"); "vs reference" is the cumulative gain. The last column is the **measured** number
of heap allocations per order inside the timed region (counting `operator new`, `me_alloc_proof`); the final
engine's row is exactly 0.000 and the program exits non-zero if it ever is not.

**Narrow workload**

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

**Wide workload**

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

![throughput ablation](../results/charts/ablation_throughput.png)

Reading the ablation: variant A (the shared matcher on the reference's own storage) is as fast as the
independent reference, so the matcher logic itself is not what makes the later rows faster. Array
levels with the bitmap are the first real step; swapping `std::list` for an intrusive list while still
calling `new`/`delete` changes nothing measurable (the allocation just moves); the pool removes half the
allocations; the flat id map removes the rest and is the single largest step, because every
`unordered_map` insert/erase is a heap allocation plus a pointer chase.

### Environment noise: vCPU stalls

A pinned spin loop that does nothing but read the TSC and record gaps shows how often this VM takes a vCPU
away. Probe run before the ring/ITCH measurements, on the matching vCPU and the feeder vCPU.

<!-- BEGIN:hiccups -->
| vCPU | probe seconds | stalls >= 20 us | >= 100 us | >= 1 ms | >= 5 ms | longest stall (us) | time lost | stalls >= 20 us with a context switch | >= 1 ms with a context switch | context switches in probe (total) |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 30 | 667 | 18 | 14 | 5 | 8,662 | 0.309 % | 17 | 0 | 17 |
| 4 | 30 | 592 | 32 | 18 | 1 | 5,024 | 0.308 % | 20 | 0 | 21 |
<!-- END:hiccups -->

The context-switch columns count the probe thread's involuntary context switches (`getrusage`) that fell
inside a stall. **None of the >= 1 ms stalls coincides with an in-guest context switch**, so they are not
other guest processes preempting the probe: the vCPU itself was not running, i.e. descheduling on the host.
All timed stages of this session ran one at a time under a lock with the rest of the guest idle (load
average and steal before/after every stage: `results/load_log.csv`; steal stayed 0).

For comparison, the first measurement session (kept in `results/first_session/`) recorded neither load nor
context switches and probably overlapped with another project's 8-thread benchmarks on the same VM. It lost
about three times as much time to stalls:

<!-- BEGIN:hiccups_first_session -->
| vCPU | probe seconds | stalls >= 20 us | >= 100 us | >= 1 ms | >= 5 ms | longest stall (us) | time lost |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 30 | 631 | 66 | 27 | 19 | 16,030 | 1.001 % |
| 4 | 30 | 642 | 60 | 21 | 13 | 16,037 | 0.819 % |
<!-- END:hiccups_first_session -->

### SPSC ring

Narrow workload, 4096-slot ring, feeder on vCPU 4 and consumer (the matching thread) on vCPU 2, 7 runs per
row, 2.5 M orders per run after a 500 k warm-up. **Throughput** rows use no per-order timer on either thread.

<!-- BEGIN:ring_throughput -->
| configuration | M orders/s (median) | run range (M/s) | runs | vs direct |
| :--- | ---: | ---: | ---: | ---: |
| direct: one thread, engine called straight from the array | 28.82 | 27.5-29.1 | 7 | 1.00x |
| through the SPSC ring: feeder flat-out on another vCPU | 9.04 | 8.7-9.3 | 7 | 0.31x |
<!-- END:ring_throughput -->

**Latency** rows use the fenced timer around every engine call (so ~30 ns of timer cost is included).
"direct" is one thread, service time only. The open-loop rows release orders on a fixed schedule and measure
from the *intended* send time to the end of matching, so any backlog is charged to latency; "service" is
pop-to-done only. "runs at target" counts runs that sustained >= 99 % of the target arrival rate; the median
columns are medians over all 7 runs, including the ones that fell behind.

<!-- BEGIN:ring -->
| configuration | runs at target | latency p50 ns | p90 | p99 | p99 range over runs | p99.9 | service p50 ns | p99 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| direct (no ring): service time |  | 60 | 90 | 120 | 111-120 | 311 | 60 | 120 |
| ring, 1 M/s arrivals (open loop) | 7/7 | 543 | 681 | 6,491 | 4,663-8,191 | 45,215 | 60 | 171 |
| ring, 2 M/s arrivals (open loop) | 7/7 | 503 | 628 | 8,155 | 7,291-10,271 | 1,585,155 | 60 | 131 |
| ring, 4 M/s arrivals (open loop) | 7/7 | 510 | 713 | 10,679 | 8,631-1,969,156 | 127,679 | 60 | 131 |
| ring, 8 M/s arrivals (open loop) | 1/7 | 124,256,566 | 240,124,503 | 260,440,714 | 13,535-292,815,579 | 262,275,727 | 60 | 211 |
<!-- END:ring -->

![ring latency](../results/charts/ring_latency.png)

The cross-vCPU probe (ping-pong of a cache line between the two pinned vCPUs, repeated before every run;
the TSC offset it also estimates is reported and *not* subtracted from any latency):

<!-- BEGIN:ring_skew -->
| cross-vCPU probe (before each of 49 runs) | min | median | max |
| :--- | ---: | ---: | ---: |
| TSC offset estimate, consumer minus producer (ns) | -25 | -16 | 0 |
| one-way cache-line hand-off, half of a ping-pong round trip (ns) | 85 | 100 | 110 |
<!-- END:ring_skew -->

* **Flat-out, the two-thread pipeline is slower than calling the engine directly** (table above: about a
  third of the direct throughput, 0.31x, with a tight run range). The ring costs cross-core cache-line
  transfers (tail index, then slot payload, then the head index back), and one cross-vCPU hand-off takes
  ~85-110 ns here (probe table), more than matching an order. A ring is there to decouple the
  network/parse thread from the matching thread, not to speed matching up.
* **At 1-4 M/s arrivals the typical order is matched about half a microsecond after its intended send
  time** (p50 ~500-540 ns, p90 ~630-710 ns), consistent with a few dependent cross-core transfers plus the
  ~60 ns service time. That is the cost of the hand-off.
* **The p99 / p99.9 columns are set by vCPU stalls, not by the ring.** The median p99 is 6-11 us at 1-4 M/s,
  and single runs reach milliseconds; the hiccup table shows 14-18 stalls of >= 1 ms per 30 s on these
  vCPUs, and one 5 ms stall at 4 M/s delays ~20 k orders in an open-loop test. Do not read these tail
  figures as properties of the ring.
* **8 M/s is beyond what this pipeline sustains:** with a fenced timer serialising the consumer, only 1 of
  7 runs kept up ("runs at target"); the rest fall behind for good and show hundreds of milliseconds of
  backlog. They are kept in the medians rather than excluded. (The first session kept up in 6 of 11 runs at
  8 M/s: the pipeline is at its limit there, and small differences decide whether a run keeps up.)
* **First session vs this one.** The first, uninstrumented session (probably overlapping another project's
  benchmarks) saw a bimodal flat-out throughput, a cross-vCPU hand-off drifting between 40 and 230 ns, and
  a median p50 of ~0.8-1.0 us. The comparison below shows how much of that was the shared load. Whether the
  two vCPUs sit on SMT siblings of one physical core is unknowable from inside the guest.

<!-- BEGIN:ring_first_session -->
| ring benchmark | first session (load not recorded; 11 runs per row) | this session (serialised; 7 runs per row) |
| :--- | ---: | ---: |
| flat-out ring throughput, median (range), M orders/s | 9.02 (8.3-18.8) | 9.04 (8.7-9.3) |
| open-loop latency p50 / p99 / p99.9 (ns, medians over runs) at 1 M/s arrivals | 900 / 7,563 / 1,802,244 | 543 / 6,491 / 45,215 |
| open-loop latency p50 / p99 / p99.9 (ns, medians over runs) at 2 M/s arrivals | 784 / 11,815 / 3,602,440 | 503 / 8,155 / 1,585,155 |
| open-loop latency p50 / p99 / p99.9 (ns, medians over runs) at 4 M/s arrivals | 1,023 / 2,830,342 / 3,123,207 | 510 / 10,679 / 127,679 |
| open-loop latency p50 / p99 / p99.9 (ns, medians over runs) at 8 M/s arrivals | 2,513 / 89,215 / 196,224 | 124,256,566 / 260,440,714 / 262,275,727 |
<!-- END:ring_first_session -->

### ITCH replay (real data: NASDAQ TotalView-ITCH 5.0, 2019-12-30)

Whole day, final engine, book maintenance only. "read" includes disk I/O for the raw file and, for the
`.gz`, zlib inflation, so **decompression is reported separately** from parse + book time (the throughput that
matters is the parse + book column; the wall-clock column is what a user of the `.gz` sees).

<!-- BEGIN:itch_fullday -->
| input | messages | wall s | read (+inflate) s | parse + book s | M msg/s wall | M msg/s parse+book | ns/msg parse+book | peak live orders |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| raw file (8.25 GB, page cache + disk) | 268,744,780 | 141.5 | 54.1 | 87.5 | 1.90 | 3.07 | 326 | 1,924,078 |
| gzip file (3.52 GB, inflate with zlib) | 268,744,780 | 248.2 | 151.7 | 96.5 | 1.08 | 2.78 | 359 | 1,924,078 |
<!-- END:itch_fullday -->

Ablation on real data (first 70.4 M messages, to 10:30 ET, variants A-E, 7 runs each in round-robin
order, parse + book time only, input from the raw file). The ITCH "array levels" step is the *banded*
store. The run-to-run range is wide on this memory-bound workload; where adjacent rows' ranges overlap, the
difference between them is not established by this data.

<!-- BEGIN:itch_ablation -->
| variant | M msg/s (parse+book) | ns/msg | run range (M/s) | vs A | vs previous row |
| :--- | ---: | ---: | ---: | ---: | ---: |
| A  map levels + std::list + unordered_map | 1.79 | 560 | 1.65-1.89 | 1.00x |  |
| B  + banded array levels | 2.23 | 448 | 2.04-2.29 | 1.25x | 1.25x |
| C  + intrusive list (new/delete) | 2.40 | 417 | 2.18-2.58 | 1.34x | 1.08x |
| D  + object pool | 2.34 | 428 | 2.20-2.45 | 1.31x | 0.98x |
| E  + flat hash id map (final) | 2.92 | 342 | 2.81-3.15 | 1.64x | 1.25x |
<!-- END:itch_ablation -->

![ITCH ablation](../results/charts/itch_ablation.png)

On real data the final engine is **1.64x** variant A (see the table), a smaller factor than on the synthetic
streams. The run ranges separate A from B (the banded array levels) and D/C from E (the flat id map); the
intrusive-list and pool steps (B, C, D) are within each other's noise here, i.e. this data does not show a
benefit from the pool. The ITCH replay is dominated by cache misses on a table of up to 1.9 M live orders and
by parsing; that attribution is an inference (no profiler available), not a measurement.

## Honest notes and limitations

**Targets, stated plainly.**

* **p99 < 1 us per order on synthetic flow: met**, with a wide margin: the final engine's p99 is well under
  a quarter of a microsecond on both workloads *including* the ~30 ns of timer cost (see the latency
  tables). The target is met at p99 and p99.9; it is **not** a claim about p99.99 or the maximum. Those
  tails (several microseconds at p99.99, milliseconds at the max) are dominated by the VM, not by the engine - see
  "VM stalls" below.
* **>= 10x throughput over the naive reference: NOT met.** The measured speed-up of the final engine over
  the reference is 2.8x on the narrow workload and 3.4x on the wide one (throughput tables). The reference was
  not tuned down to make the ratio look better: it is a sensible `std::map` + `std::list` +
  `std::unordered_map` engine whose working set fits in cache on these streams (it runs at ~10 M orders/s
  on the narrow stream), which is a much stronger baseline than a typical "naive" order book with linear
  scans. The ablation shows where the gain comes from (largest single step: the flat id map, then array
  levels, then the pool). What remains was measured but not fully explained: the per-operation tables
  show cancels and modifies (cold-cache hash probe + list unlink) and market/IOC sweeps costing more than
  plain limit orders, and replacing the event sink by a branch-free one did not move the final engine's
  throughput, which points to unpredictable branches and cache misses in the data-dependent
  parts rather than to the matching arithmetic. No profiler (`perf`) is available on this VM, so
  that attribution is an inference, not a measurement.
* **Array levels favour narrow price bands.** Direct-indexed levels are at their best when the live prices
  sit in a few hundred adjacent ticks, which is what the `narrow` workload is. The `wide` workload (64 MB of
  level slots, working set far beyond L2) and the real ITCH data (a dense array is not even possible there,
  so it uses banded levels, see [DESIGN.md](DESIGN.md#why-each-structure)) are the checks on that, which is why the ablation is shown on three
  workloads and not just the friendly one. On the ITCH data the banded-array step is worth +25 % over
  map levels (ITCH ablation table), against +44 % (narrow) and +77 % (wide) for the dense array on synthetic
  flow: still a real gain on real data, but a smaller one.

**VM stalls.** This is a shared 8-vCPU KVM guest. The hiccup probe (table in Results, `results/hiccups.csv`)
spins on the TSC on a pinned vCPU and counts gaps in which the vCPU was not running: in the final, serialised
session it lost about 0.3 % of the time, with 14-18 stalls of >= 1 ms and 1-5 of >= 5 ms (longest 8.7 ms)
per 30 s, and none of the >= 1 ms stalls coincided with an in-guest context switch - so they come from the
host, not from other processes in the guest. (The first session, which probably overlapped another
project's benchmarks, lost ~1 %, with 13-19 stalls of >= 5 ms; it is kept in `results/first_session/` for
comparison.) Those stalls are invisible in p50/p99 of the closed-loop runs (they hit a handful of orders per
second) but they set the p99.99 and max of those runs, and they dominate the *open-loop* ring latency tail.
Run-to-run variance is real and is shown, not hidden. `steal` as reported by `/proc/stat` was zero
throughout, but the hypervisor may simply not export it, so a zero is not proof of a quiet host (the hiccup
probe says otherwise).

**What the latency numbers are.** Closed-loop *service time* of a flat-out replay on a pinned core, with the
timer cost (about 30 ns for the fenced pair, 10 ns plain; reported, not subtracted) included. They are not
client-observed latencies and they say nothing about queueing delay at a given arrival rate; the open-loop
ring experiment is the (single, noisy) attempt at that. Percentiles come from a 3-significant-digit
histogram; the exact-vs-histogram error is below 0.1 % in every recorded run. Throughput figures
(untimed batches) are higher than 1/latency would suggest, because without the serialising fences the CPU
overlaps consecutive orders.

**SPSC ring.** Pinned producer and consumer vCPUs, 4096-slot ring, 32-byte slots (24-byte command plus an
8-byte timestamp). Arrival rates 1, 2, 4 and 8 M orders/s plus a flat-out feeder. See the Results
section for what it showed: the ring did *not* speed anything up on this VM, the hand-off cost is above the
cost of matching an order, and the tail columns are mostly hypervisor noise. Whether the two vCPUs share a
physical core (SMT sibling) on the host cannot be known from inside the guest.

**ITCH.**

* The replay is *book maintenance*, not matching: the feed is post-match, so there are no engine
  latencies to report for it, only parse + book throughput.
* The independent Python cross-check was run on the 10:30 prefix (70.4 M messages) **and** on the whole day
  (268.7 M messages): 0 snapshot and 0 message-count mismatches in both. Both implementations come from the
  same author and the same reading of the specification, so a shared misreading would pass. What the
  cross-check does establish is that the C++ parser, framing, per-type accounting and book arithmetic agree with a second, structurally different
  implementation on real data, on every stock.
* End-of-day sanity: after the last message the C++ book holds **zero** live orders and recorded zero
  anomalies (no duplicate order refs, no unknown refs, no over-reductions, no zero-quantity adds, no size
  mismatches) over 268.7 M messages. A parser or reduce/replace bug would almost certainly leave orphans or
  anomalies.
* `crossed_adds` counts adds that arrive at or through the opposite best price (2,630 of 140 M adds). They
  are kept in the book as published, not "matched".
* The ITCH ablation uses banded levels (512 one-cent ticks plus a map fallback) as the "array" step,
  because a dense array is impossible for ~9,000 symbols with `uint32` prices.
* Parsing is not the bottleneck: a parse-only pass (variant `P`: same framing and decoding, no book) runs
  at 17 ns/msg (59 M msg/s) against 326 ns/msg for parse + book, so ~95 % of the replay time is book
  maintenance. That this is mostly cache misses (random order-reference lookups into a table of up to
  1.9 M live orders) is an inference, not a profiler measurement; software prefetching or huge pages would be
  the obvious next step and are **not** implemented.

**Not done / out of scope.**

* The optional Java `exchange-core` baseline was **skipped** (no JVM comparison is made; the only baseline is
  the in-repo naive engine).
* One instrument per engine instance; no self-trade prevention, no order-type extensions (FOK, stop,
  iceberg, pegged), no persistence or recovery, no market-data publication, no network layer.
* Benchmarks use valid order flow (3 % of cancels/modifies still target stale ids); malformed commands are
  covered by the tests, not the benchmarks.
* Results are from one VM and one compiler (GCC 13.3). Nothing here was run on Apple silicon or bare metal.
* No isolated-core / `nohz_full` / IRQ-affinity tuning was possible inside the guest, and the engine does not
  request huge pages (transparent hugepages are `madvise`-only on this VM).

## Reproducing everything

```bash
# 0. toolchain: g++ >= 13 (C++20), CMake >= 3.20, Ninja, zlib, util-linux (taskset, flock), Python 3.
#    matplotlib is needed only for the PNG charts (the report script skips charts without it):
python3 -m venv .venv && .venv/bin/pip install matplotlib && export PY=$PWD/.venv/bin/python

# 1. build Release with the long differential test registered (everything below uses ./build by default)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DME_LONG_TESTS=ON
cmake --build build

# 2. data (git-ignored, never committed): the 2019-12-30 NASDAQ ITCH 5.0 file, integrity check, inflated copy
mkdir -p data
curl -L -o data/12302019.NASDAQ_ITCH50.gz "https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/12302019.NASDAQ_ITCH50.gz"   # 3,524,013,057 bytes
gzip -t data/12302019.NASDAQ_ITCH50.gz && echo OK                       # Nasdaq publishes no checksum, so gzip -t it is
gzip -dc data/12302019.NASDAQ_ITCH50.gz > data/12302019.NASDAQ_ITCH50.raw   # 8,251,407,909 bytes (optional; faster input)

# 3. correctness evidence -> results/*.txt (10M differential x5, ctest, ASan/UBSan, TSan, mutation check)
scripts/run_long_checks.sh
scripts/run_itch_check.sh                 # C++ vs independent Python over the 10:30 prefix -> results/itch/
FULL=1 scripts/run_itch_check.sh          # same, whole day (Python takes ~11 min)

# 4. benchmarks -> results/*.csv, results/itch/*.json, results/summary.json, results/tables.md, results/charts/*.png
scripts/run_benchmarks.sh                 # about an hour on the reference VM; QUICK=1 for a smoke run
python3 scripts/update_readme.py          # splice results/tables.md into README.md and docs/*.md
```

On a shared machine set `LOCKFILE=/tmp/vm-bench.lock` (any path): every heavy command of the three scripts then
runs as `flock $LOCKFILE <command>`, so only one job at a time uses the box; the benchmark binaries also record
the load average and the other vCPUs' busy share during every run.

Paths, core numbers and run counts are environment variables of the scripts (`BUILD`, `GZ`, `RAW`, `CPU`, `PCPU`,
`RUNS`, `ITCH_RUNS`, `ONLY=<stage,...>`; see the header of each script). Pick `CPU`/`PCPU` as two
vCPUs that are otherwise idle. The engine, ITCH and test sources (`include/`, `tools/`, `tests/`) are byte-identical
between the benchmark runs and the commit recorded in `results/system.json`; the numbers will differ on other
machines.

Layout of `results/`: `latency_runs*.csv`, `throughput_runs.csv`, `ring_runs.csv`, `hiccups.csv`,
`alloc_proof.{csv,txt}`, `timer.csv`, `system.json` (raw measurements); `itch/` (replay JSON/TXT, ablation runs,
Python cross-check outputs, message counts, top-of-book extract); `differential_10M.txt`, `tests_*.txt`,
`mutation_check.txt` (long correctness runs); `summary.json`, `tables.md`, `charts/` (generated from the above).
