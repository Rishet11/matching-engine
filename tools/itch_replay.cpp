// itch_replay: streams an ITCH 5.0 file (raw or .gz), rebuilds the per-stock order books with the
// optimized book structures and reports counts, throughput and (optionally) periodic snapshots.
//
//   itch_replay --input 12302019.NASDAQ_ITCH50.gz|.raw [--variant A|B|C|D|E|P] [--expected-orders N]
//               [--max-messages N] [--end-ts HH:MM[:SS]] [--checkpoint-every N]
//               [--snapshot out.tsv] [--counts out.tsv] [--json out.json] [--cpu K]
//
// Throughput is reported three ways: total wall time, time inside read()/gzread() (I/O + zlib
// inflate for .gz), and parse+book time = total - read - snapshot time. Message index k counts
// every message in the file, 1-based; a checkpoint after message k*N dumps every stock's top of
// book and totals (see Replayer::write_snapshot).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include "me/bench/timer.hpp"
#include "me/itch/reader.hpp"
#include "me/itch/parse_only.hpp"
#include "me/itch/replay.hpp"

using namespace me;
using namespace me::itch;

namespace {
struct Args {
  std::string input, variant = "E", snapshot, counts, json;
  std::size_t expected_orders = 6'000'000;
  std::uint64_t max_messages = 0, checkpoint_every = 0, end_ts_ns = 0;
  int cpu = -1;
};

std::uint64_t parse_time(const char* s) {
  int h = 0, m = 0, sec = 0;
  const int n = std::sscanf(s, "%d:%d:%d", &h, &m, &sec);
  if (n < 2) {
    std::fprintf(stderr, "bad time '%s' (want HH:MM[:SS])\n", s);
    std::exit(2);
  }
  return (static_cast<std::uint64_t>(h) * 3600 + m * 60 + sec) * 1'000'000'000ull;
}

template <class Book>
int run(const Args& a) {
  if (a.cpu >= 0) bench::pin_to_cpu(a.cpu);
  ItchReader rd(a.input);
  Book book(a.expected_orders);
  Replayer<Book> rep(book);
  std::FILE* snap = a.snapshot.empty() ? nullptr : std::fopen(a.snapshot.c_str(), "w");
  if (!a.snapshot.empty() && !snap) {
    std::perror("snapshot");
    return 1;
  }

  const std::uint8_t* m = nullptr;
  std::uint16_t len = 0;
  std::uint64_t idx = 0;
  double snapshot_seconds = 0;
  const std::uint64_t every = a.checkpoint_every;
  std::uint64_t next_ckpt = every ? every : ~0ull;
  const bench::CpuTimes cpu0 = bench::read_cpu_times(a.cpu);
  const bench::OtherCpus other0 = bench::read_other_cpus(a.cpu);
  const double load1 = bench::read_loadavg1();
  const std::uint64_t cs0 = bench::read_nivcsw();
  const double t0 = bench::mono_raw_seconds();
  while (rd.next(m, len)) {
    if (a.end_ts_ns && len >= 11 && be48(m + off::kTimestamp) >= a.end_ts_ns) break;
    rep.process(m, len);
    ++idx;
    if (idx == next_ckpt) {
      if (snap) {
        const double s0 = bench::mono_raw_seconds();
        rep.write_snapshot(snap, idx);
        snapshot_seconds += bench::mono_raw_seconds() - s0;
      }
      next_ckpt += every;
    }
    if (a.max_messages && idx >= a.max_messages) break;
  }
  const double total = bench::mono_raw_seconds() - t0;
  const std::uint64_t ctxsw = bench::read_nivcsw() - cs0;
  const bench::CpuTimes cpu1 = bench::read_cpu_times(a.cpu);
  double foreign_busy = bench::other_busy_pct(other0, bench::read_other_cpus(a.cpu));
  if (foreign_busy != foreign_busy) foreign_busy = -1;  // NaN: window shorter than one /proc/stat tick
  if (snap) {
    const double s0 = bench::mono_raw_seconds();
    rep.write_snapshot(snap, idx);  // final snapshot (index = messages processed)
    snapshot_seconds += bench::mono_raw_seconds() - s0;
    std::fclose(snap);
  }
  if (!a.counts.empty()) {
    std::FILE* cf = std::fopen(a.counts.c_str(), "w");
    rep.write_counts(cf);
    std::fclose(cf);
  }

  const MessageCounts& c = rep.counts();
  const BookAnomalies& an = book.anomalies();
  const double read_s = rd.read_seconds();
  const double pb = total - read_s - snapshot_seconds;
  std::uint64_t band_levels = 0, far_levels = 0, reanchors = 0, far_inserts = 0;
  if constexpr (requires(const Book& b) { b.for_each_book([](std::uint16_t, const auto&) {}); }) {
    book.for_each_book([&](std::uint16_t, const auto& lv) {
      if constexpr (requires { lv.band_levels(Side::Buy); }) {
        for (Side s : {Side::Buy, Side::Sell}) {
          band_levels += lv.band_levels(s);
          far_levels += lv.far_levels(s);
          reanchors += lv.reanchors(s);
          far_inserts += lv.far_inserts(s);
        }
      }
    });
  }
  std::printf("variant=%s input=%s\n", a.variant.c_str(), a.input.c_str());
  std::printf("messages=%llu stocks_in_directory=%zu bytes_read=%llu truncated=%d\n", (unsigned long long)c.total,
              rep.directory().count(), (unsigned long long)rd.bytes_read(), rd.truncated() ? 1 : 0);
  std::printf("size_mismatches=%llu bad_side=%llu anomalies{dup_ref=%llu unknown_ref=%llu over_reduce=%llu zero_add=%llu} crossed_adds=%llu\n",
              (unsigned long long)c.size_mismatch, (unsigned long long)c.bad_side, (unsigned long long)an.duplicate_ref,
              (unsigned long long)an.unknown_ref, (unsigned long long)an.over_reduce, (unsigned long long)an.zero_shares_add,
              (unsigned long long)an.crossed_adds);
  std::printf("live_orders_final=%llu peak_live_orders=%llu adds=%llu growth_events=%zu\n", (unsigned long long)book.live_orders(),
              (unsigned long long)book.peak_live_orders(), (unsigned long long)book.adds(), book.growth_events());
  std::printf("levels_at_end: in_band=%llu in_fallback=%llu  fallback_level_creations=%llu reanchors=%llu\n",
              (unsigned long long)band_levels, (unsigned long long)far_levels, (unsigned long long)far_inserts,
              (unsigned long long)reanchors);
  std::printf("seconds: total=%.3f read=%.3f snapshot=%.3f parse_book=%.3f  steal_ticks=%llu  loadavg1=%.2f other_cpu_busy=%.1f%% nivcsw=%llu\n", total, read_s,
              snapshot_seconds, pb, (unsigned long long)(cpu1.steal - cpu0.steal), load1, foreign_busy, (unsigned long long)ctxsw);
  std::printf("throughput: total=%.2f Mmsg/s   parse+book(excl. read)=%.2f Mmsg/s   (%.1f ns/msg)\n",
              static_cast<double>(c.total) / total / 1e6, static_cast<double>(c.total) / pb / 1e6, pb * 1e9 / static_cast<double>(c.total));
  if constexpr (requires(const Book& b) { b.checksum(); })
    std::printf("parse_only_checksum=%016llx (decoded fields folded in; keeps the decode from being optimized away)\n",
                (unsigned long long)book.checksum());
  std::printf("msg counts: ");
  for (int t = 0; t < 256; ++t)
    if (c.by_type[t]) std::printf("%c=%llu ", t, (unsigned long long)c.by_type[t]);
  std::printf("\n");

  if (!a.json.empty()) {
    std::ofstream j(a.json);
    j << "{\n"
      << "  \"variant\": \"" << a.variant << "\",\n"
      << "  \"input\": \"" << a.input << "\",\n"
      << "  \"messages\": " << c.total << ",\n"
      << "  \"seconds_total\": " << total << ",\n"
      << "  \"seconds_read\": " << read_s << ",\n"
      << "  \"seconds_snapshot\": " << snapshot_seconds << ",\n"
      << "  \"seconds_parse_book\": " << pb << ",\n"
      << "  \"msgs_per_sec_total\": " << static_cast<double>(c.total) / total << ",\n"
      << "  \"msgs_per_sec_parse_book\": " << static_cast<double>(c.total) / pb << ",\n"
      << "  \"ns_per_msg_parse_book\": " << pb * 1e9 / static_cast<double>(c.total) << ",\n"
      << "  \"bytes_read\": " << rd.bytes_read() << ",\n"
      << "  \"size_mismatches\": " << c.size_mismatch << ",\n"
      << "  \"anomalies\": " << an.total() << ",\n"
      << "  \"crossed_adds\": " << an.crossed_adds << ",\n"
      << "  \"live_orders_final\": " << book.live_orders() << ",\n"
      << "  \"peak_live_orders\": " << book.peak_live_orders() << ",\n"
      << "  \"growth_events\": " << book.growth_events() << ",\n"
      << "  \"levels_in_band_at_end\": " << band_levels << ",\n"
      << "  \"levels_in_fallback_at_end\": " << far_levels << ",\n"
      << "  \"fallback_level_creations\": " << far_inserts << ",\n"
      << "  \"reanchors\": " << reanchors << ",\n"
      << "  \"steal_ticks\": " << (cpu1.steal - cpu0.steal) << ",\n"
      << "  \"loadavg1\": " << load1 << ",\n"
      << "  \"other_cpu_busy_pct\": " << foreign_busy << ",\n"
      << "  \"nivcsw\": " << ctxsw << "\n}\n";
  }
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  Args a;
  for (int i = 1; i < argc; ++i) {
    auto is = [&](const char* n) { return std::strcmp(argv[i], n) == 0 && i + 1 < argc; };
    if (is("--input")) a.input = argv[++i];
    else if (is("--variant")) a.variant = argv[++i];
    else if (is("--expected-orders")) a.expected_orders = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--max-messages")) a.max_messages = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--end-ts")) a.end_ts_ns = parse_time(argv[++i]);
    else if (is("--checkpoint-every")) a.checkpoint_every = std::strtoull(argv[++i], nullptr, 10);
    else if (is("--snapshot")) a.snapshot = argv[++i];
    else if (is("--counts")) a.counts = argv[++i];
    else if (is("--json")) a.json = argv[++i];
    else if (is("--cpu")) a.cpu = std::atoi(argv[++i]);
    else {
      std::fprintf(stderr, "unknown/incomplete argument: %s\n", argv[i]);
      return 2;
    }
  }
  if (a.input.empty()) {
    std::fprintf(stderr, "usage: itch_replay --input FILE [--variant A|B|C|D|E|P] [options]\n");
    return 2;
  }
  try {
    if (a.variant == "A") return run<ItchVariantA>(a);
    if (a.variant == "B") return run<ItchVariantB>(a);
    if (a.variant == "C") return run<ItchVariantC>(a);
    if (a.variant == "D") return run<ItchVariantD>(a);
    if (a.variant == "E") return run<ItchVariantE>(a);
    if (a.variant == "P") return run<ParseOnlyBook>(a);  // framing + validation + field decoding, no book
  } catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
  std::fprintf(stderr, "unknown variant %s\n", a.variant.c_str());
  return 2;
}
