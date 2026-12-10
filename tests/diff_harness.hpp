// Differential test driver: one seeded command stream is fed, command by
// command, to the naive ReferenceEngine and to N candidate engines. After each
// command:
//   * every candidate's event list must be IDENTICAL (fills incl. maker ids and
//     order, rests incl. sequence numbers, cancels, rejects) to the reference's
//   * the independent ShadowModel (built only from events) must accept the
//     reference's events (price-time priority, conservation, never crossed ...)
//   * every engine's top of book / order count must equal the shadow's
// and periodically full depth + each engine's own validate() are checked.
// Streaming: nothing is stored per command, so 10M+ commands run in O(book) memory.
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <tuple>
#include <vector>

#include "me/engines.hpp"
#include "me/synthetic.hpp"
#include "shadow_model.hpp"

namespace me::test {

struct DiffOptions {
  GenConfig gen;
  std::uint64_t commands = 1'000'000;
  std::uint64_t depth_every = 5'000;     // full depth / resting-qty / membership comparison
  std::uint64_t validate_every = 25'000;  // engines' internal validate() (O(price band))
  std::uint64_t progress_every = 0;       // print a progress line every N commands (0 = quiet)
  std::vector<std::string> names;         // optional candidate names for messages
};

struct DiffResult {
  bool ok = true;
  std::string message;
  std::uint64_t commands = 0;
  std::uint64_t events = 0;
  std::uint64_t fills = 0, rests = 0, cancels = 0, rejects = 0;
  std::uint64_t digest = 0;  // FNV-1a over the whole reference event stream
  GenStats gen;
  double seconds = 0;
};

inline void digest_event(std::uint64_t& h, const Event& e) {
  auto mix = [&](std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
      h ^= (v >> (8 * i)) & 0xFF;
      h *= 0x100000001b3ull;
    }
  };
  mix(e.id);
  mix(e.maker_id);
  mix(e.seq);
  mix((std::uint64_t{e.price} << 32) | e.qty);
  mix((std::uint64_t{static_cast<std::uint8_t>(e.type)} << 16) | (std::uint64_t{static_cast<std::uint8_t>(e.side)} << 8) | e.reason);
}

inline std::string describe(const std::vector<Event>& v) {
  std::string s;
  for (const Event& e : v) s += "    " + to_string(e) + "\n";
  return s.empty() ? "    (none)\n" : s;
}

template <class... Cands>
DiffResult run_differential(const DiffOptions& opt) {
  EngineConfig ecfg;
  ecfg.min_price = opt.gen.min_price;
  ecfg.max_price = opt.gen.max_price;
  ecfg.expected_orders = static_cast<std::size_t>(opt.gen.target_live) * 2 + 1024;

  ReferenceEngine ref(ecfg);
  std::tuple<Cands...> cands{(static_cast<void>(sizeof(Cands)), ecfg)...};
  ShadowModel shadow(ecfg);
  SyntheticGenerator gen(opt.gen);
  RecordingSink rsink;
  std::vector<RecordingSink> csinks(sizeof...(Cands));

  DiffResult res;
  res.digest = 0xcbf29ce484222325ull;
  const auto t0 = std::chrono::steady_clock::now();

  auto name_of = [&](std::size_t k) {
    return k < opt.names.size() ? opt.names[k] : "candidate#" + std::to_string(k);
  };
  auto fail = [&](std::uint64_t idx, const Command& c, const std::string& what) {
    res.ok = false;
    res.message = "FAILED at command " + std::to_string(idx) + " (seed " + std::to_string(opt.gen.seed) + "): " +
                  to_string(c) + "\n  " + what;
    return res;
  };

  for (std::uint64_t n = 0; n < opt.commands; ++n) {
    const Command c = gen.next();
    rsink.clear();
    ref.process(c, rsink);

    if (std::string err = shadow.check(c, rsink.events); !err.empty())
      return fail(n, c, "shadow model rejects the REFERENCE engine's events: " + err + "\n  events:\n" + describe(rsink.events));

    // Candidates: identical event stream.
    std::string mismatch;
    std::size_t k = 0;
    std::apply(
        [&](auto&... cand) {
          (([&] {
             auto& sink = csinks[k];
             sink.clear();
             cand.process(c, sink);
             if (mismatch.empty() && !(sink.events == rsink.events))
               mismatch = name_of(k) + " event stream differs from reference\n  reference:\n" + describe(rsink.events) +
                          "  " + name_of(k) + ":\n" + describe(sink.events);
             ++k;
           })(),
           ...);
        },
        cands);
    if (!mismatch.empty()) return fail(n, c, mismatch);

    // Introspection vs shadow after every command (light), full at intervals.
    const bool full = opt.depth_every && (n % opt.depth_every == opt.depth_every - 1);
    if (std::string err = shadow.compare(ref, full); !err.empty()) return fail(n, c, "reference vs shadow: " + err);
    k = 0;
    std::string cerr;
    std::apply(
        [&](auto&... cand) {
          (([&] {
             if (cerr.empty()) {
               if (std::string e = shadow.compare(cand, full); !e.empty()) cerr = name_of(k) + " vs shadow: " + e;
             }
             ++k;
           })(),
           ...);
        },
        cands);
    if (!cerr.empty()) return fail(n, c, cerr);

    if (opt.validate_every && (n % opt.validate_every == opt.validate_every - 1)) {
      std::string why;
      if (!ref.validate(&why)) return fail(n, c, "reference validate(): " + why);
      k = 0;
      std::string verr;
      std::apply(
          [&](auto&... cand) {
            (([&] {
               std::string w;
               if (verr.empty() && !cand.validate(&w)) verr = name_of(k) + " validate(): " + w;
               ++k;
             })(),
             ...);
          },
          cands);
      if (!verr.empty()) return fail(n, c, verr);
    }

    for (const Event& e : rsink.events) {
      ++res.events;
      digest_event(res.digest, e);
      switch (e.type) {
        case EventType::Fill: ++res.fills; break;
        case EventType::Rested: ++res.rests; break;
        case EventType::Cancelled: ++res.cancels; break;
        case EventType::Rejected: ++res.rejects; break;
      }
    }
    gen.observe(rsink.events);
    ++res.commands;
    if (opt.progress_every && res.commands % opt.progress_every == 0) {
      const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      std::fprintf(stderr, "  ... %llu commands, %.1fs, live=%zu\n", (unsigned long long)res.commands, dt, gen.live_count());
    }
  }

  // Final complete check.
  if (std::string err = shadow.compare(ref, true); !err.empty()) res.ok = false, res.message = "final reference vs shadow: " + err;
  std::apply(
      [&](auto&... cand) {
        std::size_t kk = 0;
        (([&] {
           if (res.ok) {
             std::string why;
             if (std::string e = shadow.compare(cand, true); !e.empty()) res.ok = false, res.message = name_of(kk) + " final vs shadow: " + e;
             else if (!cand.validate(&why)) res.ok = false, res.message = name_of(kk) + " final validate(): " + why;
           }
           ++kk;
         })(),
         ...);
      },
      cands);
  res.gen = gen.stats();
  res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  return res;
}

// Variants A-E (+ the tiny-band banded-levels variant) against the reference, in one pass.
inline DiffResult run_all_variants(DiffOptions opt) {
  opt.names = {"A(map+list+umap)", "B(array)", "C(intrusive)", "D(pool)", "E(flat map)", "X(tiny banded levels)"};
  return run_differential<VariantA, VariantB, VariantC, VariantD, VariantE, VariantBandedTiny>(opt);
}

}  // namespace me::test
