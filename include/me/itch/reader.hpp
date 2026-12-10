// Streaming reader for ITCH 5.0 files: never holds more than one buffer in memory.
// Works on raw files (.itch/.raw) and gzip files (.gz, via zlib's gzread) alike.
#pragma once

#include <fcntl.h>
#include <unistd.h>
#include <zlib.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "me/bench/timer.hpp"
#include "me/itch/messages.hpp"

namespace me::itch {

class ItchReader {
 public:
  explicit ItchReader(const std::string& path, std::size_t buffer_bytes = 8u << 20) : buf_(buffer_bytes) {
    gz_ = path.size() > 3 && path.compare(path.size() - 3, 3, ".gz") == 0;
    if (gz_) {
      gzf_ = gzopen(path.c_str(), "rb");
      if (!gzf_) throw std::runtime_error("cannot open " + path);
      gzbuffer(gzf_, 1u << 20);
    } else {
      fd_ = ::open(path.c_str(), O_RDONLY);
      if (fd_ < 0) throw std::runtime_error("cannot open " + path);
    }
  }
  ~ItchReader() {
    if (gzf_) gzclose(gzf_);
    if (fd_ >= 0) ::close(fd_);
  }
  ItchReader(const ItchReader&) = delete;
  ItchReader& operator=(const ItchReader&) = delete;

  // Next message: msg points at the payload (type byte first) and stays valid until the next call.
  // Returns false at end of file (or on a truncated tail, see truncated()).
  bool next(const std::uint8_t*& msg, std::uint16_t& len) {
    if (!ensure(2)) return false;
    len = be16(buf_.data() + pos_);
    if (len == 0) {  // zero-length frame: malformed; treat as end of stream
      truncated_ = true;
      return false;
    }
    if (!ensure(2u + len)) {
      truncated_ = true;
      return false;
    }
    msg = buf_.data() + pos_ + 2;
    pos_ += 2u + len;
    ++messages_;
    return true;
  }

  std::uint64_t messages() const noexcept { return messages_; }
  std::uint64_t bytes_read() const noexcept { return bytes_; }
  double read_seconds() const noexcept { return read_seconds_; }  // wall time spent inside read()/gzread()
  bool truncated() const noexcept { return truncated_; }

 private:
  bool ensure(std::size_t n) {
    while (end_ - pos_ < n) {
      if (eof_) return false;
      if (pos_ > 0) {  // slide the unread tail to the front
        std::memmove(buf_.data(), buf_.data() + pos_, end_ - pos_);
        end_ -= pos_;
        pos_ = 0;
      }
      const double t0 = me::bench::mono_raw_seconds();
      long got;
      if (gz_) got = gzread(gzf_, buf_.data() + end_, static_cast<unsigned>(buf_.size() - end_));
      else got = ::read(fd_, buf_.data() + end_, buf_.size() - end_);
      read_seconds_ += me::bench::mono_raw_seconds() - t0;
      if (got < 0) throw std::runtime_error("read error");
      if (got == 0) {
        eof_ = true;
        return false;
      }
      end_ += static_cast<std::size_t>(got);
      bytes_ += static_cast<std::uint64_t>(got);
    }
    return true;
  }

  std::vector<std::uint8_t> buf_;
  std::size_t pos_ = 0, end_ = 0;
  bool gz_ = false, eof_ = false, truncated_ = false;
  gzFile gzf_ = nullptr;
  int fd_ = -1;
  std::uint64_t messages_ = 0, bytes_ = 0;
  double read_seconds_ = 0;
};

}  // namespace me::itch
