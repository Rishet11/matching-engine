# Correctness

How the engine and the ITCH book builder are checked. The design they check is in [DESIGN.md](DESIGN.md).

## Correctness strategy

Four independent layers, strongest first.

1. **Differential testing against the naive engine.** One seeded command stream is fed command by
   command to the reference engine and to variants A-E (plus a "banded-tiny" candidate that exercises the
   fallback/re-anchoring path). After *every* command the complete event list of every candidate must equal
   the reference's (fills including maker ids and order, rests including sequence numbers, cancels, rejects),
   and the introspection API (top of book, per-side quantity, order count) must agree; periodically the full
   book depth and each engine's own `validate()` are compared. The stream is processed on the fly, so
   10 million commands need O(book) memory. The default profile runs 1M commands inside `ctest`; the 10M run
   is opt-in (`-DME_LONG_TESTS=ON`, label `long`, or `me_difftest --orders 10000000`).
2. **Property tests via an event-built shadow model** (`tests/shadow_model.hpp`). The oracle is built
   *only from emitted events*, never from engine internals, and checks on every command and every event:
   rejects are exactly those the contract predicts; every fill's maker is live, on the opposite side, at the
   best opposite price and is the earliest-arrived order at that level (price-time priority); the fill
   price is the maker's price; the taker's limit is respected; the book is never crossed; quantity is
   conserved over each order's life (original = filled + resting + cancelled); rest sequence numbers are
   exactly 1, 2, 3, ...; nothing crossable is left behind.
3. **The tests are tested.** `scripts/mutation_check.py` injects 12 deliberate bugs into the optimized
   engine (fill at the taker's price, off-by-one crossing test, LIFO instead of FIFO, stale level totals,
   a partial maker fill that forgets to reduce the maker's quantity, best-level not recomputed, a broken hash-map shift, a modify that keeps priority, an IOC remainder that
   rests, a market remainder reported with the wrong quantity, a missing duplicate-id check, a stale
   pool handle) and requires the differential run to fail for each. All 12 are killed
   (`results/mutation_check.txt`, which prints how each one died): 10 by a reported differential mismatch,
   and 2 (the stale best level and the stale pool handle) by the run crashing with SIGSEGV before a mismatch
   could be reported - caught, but by a crash rather than by the oracle. The first version of the generator let one survive (the market-remainder
   quantity), which is why it now injects rare book-sweeping market orders. The shadow model itself has
   negative tests (`Fixture.Rejects...`) showing that it fails on a time-priority violation, a fill at the
   wrong price, a missed match, and so on.
4. **Hand-written semantic tests.** ~46 typed tests run against *all seven* engine types (reference, A-E,
   banded-tiny): every order type, partial fills, multi-level sweeps, FIFO within a price, price priority,
   IOC partials, market against an empty/thin book, every reject reason (incl. duplicate and stale ids), id
   reuse after fill/cancel, modify that crosses / loses priority / is rejected, and book invariants.

The generator is deterministic and integer-only (`(config, seed)` gives the identical stream on any
platform), reacts to engine events so cancels and modifies mostly target live orders, and deliberately
injects stale ids, duplicate ids, zero quantities, bad prices and out-of-band prices. The default mix is
50 % limit, 25 % cancel, 10 % modify, 10 % market, 5 % IOC with a controller that keeps the book from
emptying or growing without bound. Four profiles run (default, `tiny` price range with heavy crossing,
`invalid`-heavy, and `modify`-heavy deep book).

## SPSC ring tests

Tests: unit tests (capacity rounding, FIFO, wrap-around, zero-copy peek/pop, carrying `Command`s) and
two-thread stress tests (tiny, small and large rings; every element's value and order verified) that also
pass under ThreadSanitizer (`-DME_TSAN=ON`).

## ITCH cross-check

* **Cross-check against an independent implementation.** `scripts/itch_check.py` is a pure-Python
  parser/book builder that shares nothing with the C++ (layouts written as field lists, plain dicts, top of
  book by `max()`/`min()`). It is compared with the C++ replay in two modes. The default
  (`scripts/run_itch_check.sh`) uses the **prefix of the day up to 10:30 ET** (the first 70.4M messages:
  pre-open, the opening cross and the first hour of trading; ~3 minutes of Python) because an order book is only
  valid from the start of the file, so the prefix is the one always-valid slice, and it can be cut once and
  replayed repeatedly. `FULL=1 scripts/run_itch_check.sh` runs the **whole day** (268.7M messages, ~11 minutes of
  Python). At every checkpoint (every 5M messages for the prefix, every 20M for the whole day, plus the end)
  the top of book, order count, share totals and level counts of **every** stock with resting orders are
  compared, together with the per-message-type counts. Results: `results/itch/itch_crosscheck.{txt,json}`
  and `results/itch/fullday_itch_crosscheck.{txt,json}`: **0 mismatches** in both. A real limitation: both
  implementations were written by the same author from the same specification, so a *shared misreading of
  the specification* would not be caught; the cross-check catches implementation bugs (and found none in the
  final code).
* **The slice tool** (`itch_slice`) cuts the prefix; the script verifies the slice is byte-identical to the
  head of an independently inflated file (`gzip -dc`).
* **Download integrity.** Nasdaq publishes no checksum for this file (the `.md5sum` URL returns a 404 page).
  Integrity was checked with `gzip -t` (OK, whole 3,524,013,057-byte archive) and the local MD5
  `23514ef98821448a3f8f4c5b4095f3f5` is recorded for reference. The data itself is never committed.

Per-type message counts for the whole day (identical in the C++ and Python parsers; written by the C++ replay,
and the same counts were compared for the 10:30 prefix, 18 message types, 0 mismatches):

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

Cross-check of the book builder against the independent Python implementation, first on the prefix of the
day up to 10:30 ET and then on the whole day (see the bullets above):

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

A few top-of-book values from the Python dump at the 10:30 checkpoint
(`results/itch/top_of_book_watchlist.tsv`; prices in dollars) as a sanity check that this is the right
market: at message 70,442,358 (10:30 ET) the Python dump has AAPL 286.37 / 286.40, MSFT 157.11 / 157.12,
AMZN 1,852.54 / 1,853.84, TSLA 413.70 / 413.87 and SPY 320.90 / 320.91 (bid / ask) - one-cent spreads on the
liquid names, as expected, and the same values the C++ replay produced.

## Running the checks

```bash
# Release build + unit/property/differential tests (about 1M-command differential per profile)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -G Ninja
cmake --build build
ctest --test-dir build -L unit --output-on-failure

# Long run: 10M-command differential (all variants vs the reference); ~15 s on the reference VM
cmake -S . -B build -DME_LONG_TESTS=ON && cmake --build build
ctest --test-dir build -L long --output-on-failure        # or: build/tests/me_difftest --orders 10000000
build/tests/me_difftest --orders 10000000 --profile modify  # profiles: default tiny invalid modify

# Sanitizers (Debug + ASan + UBSan; and TSan for the ring)
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DME_SANITIZE=ON && cmake --build build-asan
ME_DIFF_ORDERS=300000 ctest --test-dir build-asan -L unit
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DME_TSAN=ON && cmake --build build-tsan
build-tsan/tests/me_tests --gtest_filter='SpscRing*'

# Mutation check: all 12 injected bugs must be detected
scripts/mutation_check.py --orders 200000
```

`ME_DIFF_ORDERS` overrides the per-profile command count of the differential unit test (default 1M).
Benchmarks and tools are built by default (`-DME_BUILD_BENCH=OFF` to skip); `-march=native` is on by default
(`-DME_NATIVE=OFF` for a portable binary).

ITCH replay of the real file (download it first, see [BENCHMARKS.md](BENCHMARKS.md#reproducing-everything)):

```bash
build/tools/itch_replay --input data/12302019.NASDAQ_ITCH50.gz --variant E --cpu 2     # whole day (variant P = parse only)
build/tools/itch_replay --input data/12302019.NASDAQ_ITCH50.gz --end-ts 10:30 --checkpoint-every 5000000 \
        --snapshot snap.tsv --counts counts.tsv                                    # prefix + snapshots
scripts/run_itch_check.sh                                                           # full C++ vs Python cross-check
```
