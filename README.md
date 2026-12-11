# matching-engine

[![CI](https://github.com/Rishet11/matching-engine/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/Rishet11/matching-engine/actions/workflows/ci.yml)

A fast, heavily tested C++20 order-matching engine, plus a replay tool that rebuilds every NASDAQ order book from a full day of real market data.

## What this is

An exchange keeps an **order book** for each instrument: the list of buy and sell orders that are waiting for
a counterparty. A **matching engine** takes each new order and pairs it with the best-priced order on the other
side; at equal prices, the oldest order goes first (price-time priority). This repository is a single-threaded
engine of that kind (limit, market, IOC, cancel and modify orders), fed through a lock-free single-producer
single-consumer (SPSC) ring. It adds two things on top: a measured answer to *how much each data-structure
choice buys* (the optimized engine is ablated one change at a time against a naive reference engine), and a
streaming replay of a full day of NASDAQ TotalView-ITCH 5.0 data, cross-checked against an independent parser.

## Results at a glance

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

Every number above is generated from a file under [`results/`](results/). The full tables, the timer
measurements and the methodology are in [docs/BENCHMARKS.md](docs/BENCHMARKS.md).

![throughput ablation](results/charts/ablation_throughput.png)

Each bar adds one change to the bar before it, so the chart shows where the speed-up comes from: the flat
hash id map is the largest single step, then the array price levels, then the object pool.

## How it works

There is one copy of the matching logic ([`include/me/matcher.hpp`](include/me/matcher.hpp)), templated over
its storage, so each layer can be swapped on its own:

* **Array price levels + bitmap.** One slot per price tick, so finding a level is one address computation. A
  64-ary hierarchical bitmap finds the next non-empty level in a few `ctz`/`clz` instructions, and the best
  level of each side is cached.
* **Intrusive lists.** The FIFO links live inside each order, so cancelling from the middle of a level is O(1).
* **Object pool.** Orders come from a pre-touched pool with a LIFO free list, so there is no `malloc` on the
  hot path. A counting `operator new` proves zero heap allocations in the timed region.
* **Flat hash id map.** An open-addressing table (Fibonacci hashing, backward-shift delete) maps order ids to
  orders, usually in one cache line.
* **Threading.** The engine itself is single-threaded. A feeder thread hands it commands through a
  cache-line-padded SPSC ring.

For ITCH data, which has about 9,000 symbols and 32-bit prices, the dense array becomes a 512-tick band per
side with a `std::map` fallback. Details: [docs/DESIGN.md](docs/DESIGN.md).

## How correctness is checked

* **Differential tests.** The same seeded stream goes to the independent naive engine and to every optimized
  variant, and after every command their complete event streams must be identical. 5/5 runs of 10 M commands
  (four order-flow profiles, two seeds) match. CI runs 1 M commands per profile.
* **Shadow-model invariants.** A model built only from the emitted events checks, on every command, price-time
  priority, fills at the resting order's price, the taker's limit, quantity conservation, an uncrossed book and
  the expected rejects.
* **Mutation check.** 12 deliberate bugs are injected into the engine and the tests must catch each one: 12/12
  are caught, 10 by a reported mismatch and 2 by a crash (SIGSEGV) before a mismatch could be reported.
* **ITCH cross-check.** An independent pure-Python parser and book builder is run over the same day. Over the
  whole day it is compared at 13 checkpoints (top of book and totals for every stock) plus the per-type
  message counts: 0 mismatches. The same check over the first 70.4 M messages uses 15 checkpoints.
* **Sanitizers.** CI runs the unit tests under ASan + UBSan and the SPSC ring tests under ThreadSanitizer.

Details: [docs/CORRECTNESS.md](docs/CORRECTNESS.md).

## Quick start

Requirements: a C++20 compiler (developed with GCC 13.3), CMake >= 3.20, Ninja and zlib. GoogleTest is
downloaded at configure time (pinned version, SHA-256 verified).

```bash
git clone https://github.com/Rishet11/matching-engine && cd matching-engine
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build -L unit --output-on-failure

# Replay a full day of NASDAQ ITCH 5.0 (3.5 GB download, never committed)
mkdir -p data
curl -L -o data/12302019.NASDAQ_ITCH50.gz "https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/12302019.NASDAQ_ITCH50.gz"
build/tools/itch_replay --input data/12302019.NASDAQ_ITCH50.gz --variant E
```

`-march=native` is on by default (`-DME_NATIVE=OFF` for a portable binary). Sanitizer builds, the 10 M-command
run, the mutation check and the ITCH cross-check are in [docs/CORRECTNESS.md](docs/CORRECTNESS.md#running-the-checks);
the full benchmark run is in [docs/BENCHMARKS.md](docs/BENCHMARKS.md#reproducing-everything).

## Limitations

* **The >= 10x throughput target was NOT met.** The final engine is 2.8x the reference on the narrow stream and
  3.4x on the wide one. The reference is a sensible `std::map` + `std::list` + `std::unordered_map` engine whose
  working set fits in cache (about 10 M orders/s on the narrow stream), a much stronger baseline than a typical
  naive book. The remaining cost points at unpredictable branches and cache misses in cancels, modifies and
  sweeps, but no profiler was available, so that is an inference, not a measurement.
* **Cloud VM, not bare metal.** All numbers come from one shared KVM guest and one compiler (GCC 13.3). Nothing
  was run on bare metal or Apple silicon, and other machines will give different numbers.
* **vCPU stalls set the tails.** The host takes the vCPU away (14-18 stalls of >= 1 ms per 30 s), which sets
  p99.99 and the maximum, and the open-loop ring tail. The p99 < 1 us target is met at p99 and p99.9 only.
* **Latency is service time.** It is a closed-loop, flat-out replay on a pinned vCPU, not client-observed latency.
  The SPSC ring adds a cross-core hand-off that costs more than matching an order (flat-out, 0.31x of a direct call).
* **ITCH replay is book maintenance, not matching.** The feed is post-match, so there is no engine latency to
  report for it, only parse + book throughput.
* **The Python cross-check shares the C++ reading of the spec.** Both parsers were written by the same author from
  the same specification, so a shared misreading would pass. It catches implementation bugs.
* **The `exchange-core` comparison was skipped.** The only baseline is the in-repo naive engine.
* **Scope.** One instrument per engine; no self-trade prevention, no FOK, stop, iceberg or pegged orders, no
  persistence and no network layer.

The full list of caveats is in [docs/BENCHMARKS.md](docs/BENCHMARKS.md#honest-notes-and-limitations).

## More detail

* [docs/DESIGN.md](docs/DESIGN.md): repository layout, the engine's exact semantics, the ablation ladder, why
  each structure was chosen, the ITCH book and the SPSC ring.
* [docs/CORRECTNESS.md](docs/CORRECTNESS.md): the four test layers, the order-flow generator, the ITCH
  cross-check and how to run every check.
* [docs/BENCHMARKS.md](docs/BENCHMARKS.md): methodology, every latency, throughput, ring and ITCH table, the VM
  noise measurements, the complete honest notes and how to reproduce everything.
