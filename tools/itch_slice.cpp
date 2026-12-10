// itch_slice: copies the prefix of an ITCH 5.0 file (raw or .gz) up to (not including) the first
// message whose timestamp is >= --end-ts, writing a raw (uncompressed) length-prefixed file.
// Because ITCH books depend on every earlier add, the only always-correct slice is a PREFIX of
// the day (stock directory and all pre-open orders included); this is what the independent
// Python cross-check consumes.
//
//   itch_slice --input day.gz --end-ts 10:30 --output prefix_1030.itch
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "me/itch/reader.hpp"

using namespace me::itch;

int main(int argc, char** argv) {
  std::string in, out;
  std::uint64_t end_ns = 0;
  for (int i = 1; i < argc; ++i) {
    auto is = [&](const char* n) { return std::strcmp(argv[i], n) == 0 && i + 1 < argc; };
    if (is("--input")) in = argv[++i];
    else if (is("--output")) out = argv[++i];
    else if (is("--end-ts")) {
      int h = 0, m = 0, s = 0;
      if (std::sscanf(argv[++i], "%d:%d:%d", &h, &m, &s) < 2) return 2;
      end_ns = (static_cast<std::uint64_t>(h) * 3600 + m * 60 + s) * 1'000'000'000ull;
    } else return 2;
  }
  if (in.empty() || out.empty() || end_ns == 0) {
    std::fprintf(stderr, "usage: itch_slice --input FILE --end-ts HH:MM[:SS] --output FILE\n");
    return 2;
  }
  ItchReader rd(in);
  std::FILE* f = std::fopen(out.c_str(), "wb");
  if (!f) {
    std::perror("output");
    return 1;
  }
  static char iobuf[1 << 22];
  std::setvbuf(f, iobuf, _IOFBF, sizeof iobuf);
  const std::uint8_t* m;
  std::uint16_t len;
  std::uint64_t n = 0, last_ts = 0;
  while (rd.next(m, len)) {
    const std::uint64_t ts = len >= 11 ? be48(m + off::kTimestamp) : 0;
    if (ts >= end_ns) break;
    last_ts = ts;
    const std::uint8_t hdr[2] = {static_cast<std::uint8_t>(len >> 8), static_cast<std::uint8_t>(len & 0xFF)};
    std::fwrite(hdr, 1, 2, f);
    std::fwrite(m, 1, len, f);
    ++n;
  }
  std::fclose(f);
  std::printf("messages=%llu last_timestamp_ns=%llu\n", (unsigned long long)n, (unsigned long long)last_ts);
  return 0;
}
