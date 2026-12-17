#include "logging.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <pthread.h>
#include <sys/time.h>
#include <unistd.h>

extern "C" int sceKernelSendNotificationRequest(int32_t, void*, size_t,
                                                 int32_t);

namespace pkp {
namespace {

constexpr const char* kLogPath = "/user/data/PkgPathFinder.log";

int g_log_fd = -1;
pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;

const char* level_name(LogLevel level) {
  switch (level) {
  case LogLevel::Info:
    return "INFO";
  case LogLevel::Warn:
    return "WARN";
  case LogLevel::Error:
    return "ERROR";
  case LogLevel::Debug:
    return "DEBUG";
  }
  return "?";
}

struct OrbisNotificationRequest {
  int32_t type;
  int32_t req_id;
  int32_t priority;
  int32_t msg_id;
  int32_t target_id;
  int32_t user_id;
  int32_t unk1;
  int32_t unk2;
  int32_t app_id;
  int32_t error_num;
  int32_t unk3;
  char use_icon_image_uri;
  char message[1024];
  char uri[1024];
  char unkstr[1024];
  char pad_to_c30[3];
};
static_assert(sizeof(OrbisNotificationRequest) == 0xC30,
              "OrbisNotificationRequest ABI size mismatch");

} // namespace

void log_init() {
  if (g_log_fd >= 0)
    return;
  g_log_fd = ::open(kLogPath, O_WRONLY | O_CREAT | O_APPEND, 0666);
}

void log_line(LogLevel level, const char* fmt, ...) {
  if (!fmt)
    return;
  if (g_log_fd < 0)
    log_init();

  char message[2048];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(message, sizeof(message), fmt, ap);
  va_end(ap);

  struct timeval tv {};
  ::gettimeofday(&tv, nullptr);
  char line[2304];
  const int n = std::snprintf(line, sizeof(line), "[%ld.%03ld] [%d] [%s] %s\n",
                              static_cast<long>(tv.tv_sec),
                              static_cast<long>(tv.tv_usec / 1000),
                              static_cast<int>(::getpid()), level_name(level),
                              message);
  if (n <= 0)
    return;
  const size_t length =
      static_cast<size_t>(n) < sizeof(line) ? static_cast<size_t>(n)
                                            : sizeof(line) - 1;

  ::pthread_mutex_lock(&g_log_mutex);
  if (g_log_fd < 0)
    log_init();
  if (g_log_fd >= 0) {
    size_t written = 0;
    while (written < length) {
      const ssize_t rc =
          ::write(g_log_fd, line + written, length - written);
      if (rc <= 0)
        break;
      written += static_cast<size_t>(rc);
    }
  }
  ::pthread_mutex_unlock(&g_log_mutex);
}

void notify_toast(const char* fmt, ...) {
  if (!fmt)
    return;

  OrbisNotificationRequest req {};
  req.type = 0;
  req.target_id = -1;
  req.unk3 = 0;
  req.use_icon_image_uri = 1;
  std::strncpy(req.uri, "cxml://psnotification/tex_icon_system",
               sizeof(req.uri) - 1);

  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(req.message, sizeof(req.message), fmt, ap);
  va_end(ap);

  (void)sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

} // namespace pkp

extern "C" void pkp_c_log(int level, const char* fmt, ...) {
  if (!fmt)
    return;
  char message[2048];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(message, sizeof(message), fmt, ap);
  va_end(ap);
  pkp::log_line(static_cast<pkp::LogLevel>(level), "%s", message);
}
