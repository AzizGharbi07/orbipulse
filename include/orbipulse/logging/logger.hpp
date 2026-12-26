#pragma once

#include <chrono>
#include <cstdio>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>

namespace orbipulse::logging {

inline std::string json_escape(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (const char ch : input) {
    switch (ch) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        out.push_back(ch);
        break;
    }
  }
  return out;
}

inline void log_json(std::string_view level, std::string_view component,
                     std::string_view message) {
  static std::mutex log_mutex;
  const auto now = std::chrono::system_clock::now();
  const auto ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();

  std::ostringstream oss;
  oss << "{\"ts_ms\":" << ms << ",\"level\":\"" << json_escape(level) << "\",\"component\":\""
      << json_escape(component) << "\",\"msg\":\"" << json_escape(message) << "\"}\n";
  const std::string line = oss.str();

  std::lock_guard<std::mutex> lock(log_mutex);
  std::fputs(line.c_str(), stderr);
  std::fflush(stderr);
}

}  // namespace orbipulse::logging
