#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <utility>

// Small versioned settings record, independent of SD/FFat and the audio driver.
// Serialization contains only populated entries, not unused fixed-size slots.
class InternetPresets {
public:
  static constexpr size_t maxUrl = 512, maxName = 64, maxFavorites = 10;
  static constexpr size_t maxBytes = 5 + maxUrl + 1 + maxFavorites * (maxName + maxUrl + 2) + 4;
  struct Station { std::string name, url; };
  static bool validUrl(const std::string &url) {
    if (url.size() > maxUrl) return false;
    size_t start = url.compare(0, 7, "http://") == 0 ? 7 :
                   url.compare(0, 8, "https://") == 0 ? 8 : 0;
    if (!start || start >= url.size()) return false;
    for (unsigned char c : url) if (c <= 32 || c >= 127 || c == '#' || c == '\\') return false;
    size_t end = url.find_first_of("/?", start);
    std::string host = url.substr(start, end == std::string::npos ? end : end - start);
    if (host.empty() || host.find('@') != std::string::npos) return false;
    // The installed library's host parser targets DNS names / IPv4, not IPv6 URLs.
    if (host.find_first_of("[]") != std::string::npos || host.front() == ':') return false;
    size_t colon = host.find(':');
    if (colon != std::string::npos) {
      unsigned port = 0;
      if (colon + 1 == host.size()) return false;
      for (size_t i = colon + 1; i < host.size(); ++i) {
        if (host[i] < '0' || host[i] > '9') return false;
        port = port * 10 + unsigned(host[i] - '0');
        if (port > 65535) return false;
      }
      if (!port) return false;
    }
    return true;
  }
  static std::string hostName(const std::string &url) {
    size_t start = url.find("://");
    if (start == std::string::npos) return "Internet audio";
    start += 3;
    return url.substr(start, url.find_first_of("/?", start) - start);
  }
  const std::string &lastUrl() const { return last_; }
  const std::vector<Station> &favorites() const { return stations_; }
  std::string title(const std::string &url) const {
    for (const auto &station : stations_) if (station.url == url) return station.name;
    return hostName(url);
  }
  bool remember(const std::string &url) {
    if (!validUrl(url)) return false;
    last_ = url; return true;
  }
  bool favorite(std::string name, const std::string &url) {
    if (!validUrl(url) || name.size() > maxName) return false;
    for (unsigned char c : name) if (c < 32 || c == 127) return false;
    if (name.empty()) name = hostName(url).substr(0, maxName);
    for (auto &station : stations_) if (station.url == url) {
      station.name = name; last_ = url; return true;
    }
    if (stations_.size() == maxFavorites) return false;
    stations_.push_back({name, url}); last_ = url; return true;
  }
  bool remove(const std::string &url) {
    for (auto it = stations_.begin(); it != stations_.end(); ++it) if (it->url == url) {
      stations_.erase(it); return true; // Keep last URL even if its favorite is removed.
    }
    return false;
  }
  std::string serialize() const {
    std::string bytes("RAD1", 4);
    bytes += char(stations_.size()); bytes += last_; bytes += '\0';
    for (const auto &station : stations_) {
      bytes += station.name; bytes += '\0'; bytes += station.url; bytes += '\0';
    }
    uint32_t sum = checksum(bytes.data(), bytes.size());
    for (unsigned i = 0; i < 4; ++i) bytes += char(sum >> (8 * i));
    return bytes;
  }
  bool load(const void *data, size_t size) {
    if (!data || size < 10 || size > maxBytes) return false;
    const char *bytes = static_cast<const char *>(data);
    if (memcmp(bytes, "RAD1", 4) || uint8_t(bytes[4]) > maxFavorites) return false;
    uint32_t expected = 0;
    for (unsigned i = 0; i < 4; ++i) expected |= uint32_t(uint8_t(bytes[size - 4 + i])) << (8 * i);
    if (checksum(bytes, size - 4) != expected) return false;
    InternetPresets next; size_t at = 5;
    auto take = [&](std::string &out) {
      if (at >= size - 4) return false;
      const char *end = static_cast<const char *>(memchr(bytes + at, 0, size - 4 - at));
      if (!end) return false;
      out.assign(bytes + at, size_t(end - bytes - at)); at = size_t(end - bytes) + 1; return true;
    };
    std::string last;
    if (!take(last) || (!last.empty() && !validUrl(last))) return false;
    for (unsigned i = 0; i < uint8_t(bytes[4]); ++i) {
      std::string name, url;
      if (!take(name) || !take(url) || name.empty() || !next.favorite(name, url) || next.stations_.size() != i + 1) return false;
    }
    if (at != size - 4) return false;
    next.last_ = last; *this = std::move(next); return true;
  }
private:
  static uint32_t checksum(const char *bytes, size_t size) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < size; ++i) { hash ^= uint8_t(bytes[i]); hash *= 16777619u; }
    return hash;
  }
  std::string last_;
  std::vector<Station> stations_;
};
