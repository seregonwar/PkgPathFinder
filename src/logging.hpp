#pragma once

#include <cstdarg>

namespace pkp {

enum class LogLevel : int {
  Info = 0,
  Warn = 1,
  Error = 2,
  Debug = 3,
};

void log_init();
void log_line(LogLevel level, const char* fmt, ...);
void notify_toast(const char* fmt, ...);

} // namespace pkp

#define PKP_LOGI(...) ::pkp::log_line(::pkp::LogLevel::Info, __VA_ARGS__)
#define PKP_LOGW(...) ::pkp::log_line(::pkp::LogLevel::Warn, __VA_ARGS__)
#define PKP_LOGE(...) ::pkp::log_line(::pkp::LogLevel::Error, __VA_ARGS__)
#define PKP_LOGD(...) ::pkp::log_line(::pkp::LogLevel::Debug, __VA_ARGS__)
