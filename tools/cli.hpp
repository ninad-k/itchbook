// Minimal command-line helpers shared by the tools.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "itchbook/histogram.hpp"

namespace cli {

class Args {
 public:
  Args(int argc, char** argv) : args_(argv + 1, argv + argc), used_(args_.size(), false) {}

  /// True if the flag is present, e.g. flag("--threaded").
  bool flag(std::string_view name) {
    for (std::size_t i = 0; i < args_.size(); ++i) {
      if (args_[i] == name) {
        used_[i] = true;
        return true;
      }
    }
    return false;
  }

  /// Every value given for a repeatable option, e.g. values("--symbol").
  std::vector<std::string> values(std::string_view name) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i + 1 < args_.size(); ++i) {
      if (args_[i] == name) {
        used_[i] = used_[i + 1] = true;
        out.push_back(args_[i + 1]);
        ++i;
      }
    }
    return out;
  }

  std::string value(std::string_view name, std::string fallback) {
    const std::vector<std::string> all = values(name);
    return all.empty() ? std::move(fallback) : all.back();
  }

  std::uint64_t number(std::string_view name, std::uint64_t fallback) {
    const std::vector<std::string> all = values(name);
    if (all.empty()) {
      return fallback;
    }
    char* end = nullptr;
    const std::uint64_t parsed = std::strtoull(all.back().c_str(), &end, 10);
    if (end == all.back().c_str() || *end != '\0') {
      std::fprintf(stderr, "error: %s expects a number, got '%s'\n", std::string(name).c_str(),
                   all.back().c_str());
      std::exit(2);
    }
    return parsed;
  }

  /// Arguments not consumed by any option, in order.
  std::vector<std::string> positional() const {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < args_.size(); ++i) {
      if (!used_[i]) {
        out.push_back(args_[i]);
      }
    }
    return out;
  }

 private:
  std::vector<std::string> args_;
  std::vector<bool> used_;
};

inline void print_latency(const char* label, const itchbook::LatencyHistogram& h) {
  if (h.count() == 0) {
    std::printf("  %-22s (not measured)\n", label);
    return;
  }
  std::printf(
      "  %-22s p50 %6llu ns   p99 %6llu ns   p99.9 %6llu ns   max %8llu ns   (%llu samples)\n",
      label, static_cast<unsigned long long>(h.percentile(50.0)),
      static_cast<unsigned long long>(h.percentile(99.0)),
      static_cast<unsigned long long>(h.percentile(99.9)), static_cast<unsigned long long>(h.max()),
      static_cast<unsigned long long>(h.count()));
}

}  // namespace cli
