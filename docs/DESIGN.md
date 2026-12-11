# Design

How the engine is built and why. For the evidence that it is correct see [CORRECTNESS.md](CORRECTNESS.md);
for the measurements see [BENCHMARKS.md](BENCHMARKS.md).

## What is in the box

```
include/me/            header-only library
  types.hpp            Command, TopOfBook, EngineConfig and the written semantics contract
  events.hpp           Event (40-byte POD), sinks
  reference_engine.hpp naive engine: std::map levels, std::list queues, std::unordered_map index
  matcher.hpp          optimized engine: Matcher<StoragePolicy<Levels, Queue, IdMap>>
  engines.hpp          the named ablation variants A-E
  storage/             level stores (map / array+bitmap / banded), order queues, id maps
  bitmap.hpp           64-ary hierarchical bitmap (next non-empty price level in a few ctz/clz)
  object_pool.hpp      pre-touched fixed-size pool with an intrusive free list
  flat_hash_map.hpp    open-addressing hash map (Fibonacci hash, backward-shift delete)
  spsc_ring.hpp        cache-line padded lock-free SPSC ring
  synthetic.hpp        seeded, integer-only order-flow generator
  itch/                ITCH 5.0 message table, streaming reader (raw + gzip), book maintenance, replay
  bench/               HdrHistogram-style histogram and TSC timer helpers
tests/                 GoogleTest unit, property and differential tests, plus me_difftest (long runs)
bench/                 me_bench (latency/throughput), me_alloc_proof, me_ring_bench
tools/                 itch_replay, itch_slice
scripts/               benchmark runner, report/chart generator, ITCH cross-check, mutation check
results/               committed CSV/JSON/PNG outputs - every number in README.md and docs/ comes from here
```

## Engine semantics (the contract)

One instrument, price-time priority, integer tick prices, no self-trade prevention. The same text is
at the top of [`include/me/types.hpp`](../include/me/types.hpp) and the tests enforce it event for event.

| Command | Behaviour |
| --- | --- |
| **Limit** | Matches the opposite side while it crosses (buy: ask <= price, sell: bid >= price), best price first, FIFO within a price. Fills trade at the **resting (maker) price**. A remainder rests at the back of its level with a new sequence number. |
| **Market** | Like a limit order with no price bound. An unfilled remainder is cancelled (`Cancelled/MarketRemainder`) and never rests, so a market order against an empty book yields exactly one cancel for its full quantity. |
| **IOC** | Limit price bound; an unfilled remainder is cancelled (`Cancelled/IocRemainder`). |
| **Cancel** | Removes a live order and reports the remaining quantity (`Cancelled/User`). |
| **Modify** | **Cancel-replace.** The old order is removed first (`Cancelled/Replaced`, with its remaining quantity), then the new (price, quantity) is processed as a brand-new limit order with the same id and side. It may therefore cross and trade, and any remainder rests at the **back** of its level with a new sequence number. Time priority is *always* lost, even when only the quantity is reduced or the price is unchanged. (This is the simple, conservative convention; exchanges that preserve priority on a size reduction would need a different rule.) |

Validation (a rejected command changes nothing - a rejected modify leaves the original order resting with its
time priority): new orders are checked for `InvalidId`, `ZeroQty`, `BadPrice` (not for market) and `DuplicateId`
(an id that is currently *live*); cancel for `UnknownId`; modify for `UnknownId`, `ZeroQty`, `BadPrice`. Ids of
filled or cancelled orders may be reused. The id `0xFFFF...FFFF` is reserved (empty-slot sentinel of the flat
hash map).

Engines report everything through a sink as a stream of `Rested / Fill / Cancelled / Rejected` events
(`events.hpp`), so tests can compare *complete* event streams, not just final state.

## Data structures

### The ablation ladder

There is exactly one copy of the matching logic (`matcher.hpp`). It is parameterised over three storage
policies, and each ablation row changes exactly **one** of them relative to the row above:

| Variant | Price levels | Per-level FIFO | Node allocation | Order-id index |
| --- | --- | --- | --- | --- |
| **reference** | `std::map` | `std::list` | `std::list` nodes | `std::unordered_map` (separate, independent code) |
| **A** | `std::map` | `std::list` | `std::list` nodes | `std::unordered_map` (shared matcher) |
| **B** | **array indexed by tick + hierarchical bitmap + cached best index** | `std::list` | `std::list` nodes | `std::unordered_map` |
| **C** | array + bitmap | **intrusive doubly linked list** | `new`/`delete` | `std::unordered_map` |
| **D** | array + bitmap | intrusive list | **pre-touched object pool** | `std::unordered_map` |
| **E** (final) | array + bitmap | intrusive list | object pool | **open-addressing flat hash map** |

The reference engine (`reference_engine.hpp`) is deliberately *independent* code: it shares no storage and no
matching logic with the optimized engines, so it can serve as the oracle for differential tests. Variant A
runs the shared matcher on the reference's storage, which separates "the matcher's logic" from "the storage".

### Why each structure

* **Array levels + bitmap (B).** In a limit order book almost every operation touches a price at or near
  the touch. A direct-indexed slot per tick turns the level lookup into one address computation. The only
  non-O(1) operation is "which price is the next best after the best level empties", and a 64-ary
  hierarchical bitmap answers it with three `ctz`/`clz` instructions on cache-resident words for 20,000
  levels (four for 16M). The best level of each side is cached, so the usual match loop never searches.
* **Intrusive list (C).** The FIFO links live inside the order node, so cancelling an order from the middle
  of a level is O(1) via a handle stored in the id map - no search, no separate list node allocation.
* **Object pool (D).** Orders come from a pre-touched pool with a LIFO free list: no `malloc` on the hot
  path, and recently freed nodes (still in cache) are reused first.
* **Flat hash map (E).** The id index is an open-addressing table at load factor <= 0.5 with Fibonacci
  hashing and backward-shift deletion (no tombstones). Typically one cache line per lookup instead of a
  pointer chase through `unordered_map` buckets and nodes.
* **Zero hot-path allocation** is *proven*, not assumed: `me_alloc_proof` replaces the global
  `operator new`/`delete` with counting versions, and fails loudly (non-zero exit) if the final engine
  performs a single heap allocation, or a pool/map growth event, in the timed region. Capacity is sized
  up-front through `EngineConfig::expected_orders`.
* **Banded levels (ITCH only).** A dense array over the whole `uint32` price domain times ~9,000 symbols
  is impossible. For ITCH each side of each symbol gets a lazily allocated dense band of 512 one-cent
  ticks plus a `std::map` fallback for everything else (far-from-the-market orders, sub-penny prices).
  The band re-anchors itself when the market drifts away. Correctness never depends on where the band sits
  (it is differential-tested with a 64-tick window so the fallback and re-anchoring run constantly); only
  speed does.

The whole core is header-only and allocation-free after construction; events leave through a template
sink parameter so the engine pays nothing for sinks it does not use.

## ITCH replay

`itch_replay` streams a TotalView-ITCH 5.0 file (raw or `.gz`, via zlib `gzread`), validates the length of
**every** message against the 5.0 size table, counts every message type, tracks the `R` stock directory and
rebuilds one book per stock from the order-affecting messages **A, F, E, C, X, D, U**.

* **Maintenance mode, no matching.** ITCH is a *post-match* feed: the exchange has already matched, and
  executions arrive as explicit `E`/`C` messages that reduce a named resting order. Re-matching would
  double-count. So adds never cross (2,630 adds on the test day arrived at or through the opposite best price;
  they are counted, not "matched"), `E`/`C`/`X` reduce, `D` deletes, `U` is delete + add that inherits
  side and stock and loses priority. `P`, `Q`, `B` and the administrative messages do not touch the
  displayed book.
* **Variants and levels.** The book reuses the engine's storage policies, so the ablation ladder runs on
  real data too. Because of ~9,000 symbols and `uint32` prices, "array levels" means *banded* array levels
  here (see [Why each structure](#why-each-structure)), not a dense array.

How the replay is checked against an independent parser is in [CORRECTNESS.md](CORRECTNESS.md#itch-cross-check).

## SPSC ring

`include/me/spsc_ring.hpp`: power-of-two capacity (mask instead of modulo), producer state
`{tail, cached head}` and consumer state `{head, cached tail}` each on their own 64-byte cache line, slot
array on its own lines, release-store publish / acquire-load observe. Each side keeps a private cached copy
of the other side's index and re-reads the shared atomic only when the cached value says the ring looks
full or empty, so under streaming the cross-core traffic is amortised over many elements. `T` must be
trivially copyable (commands are 24 bytes).
