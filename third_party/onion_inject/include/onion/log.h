/* Compatibility logger for vendored OnionHEN injector sources. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void pkp_c_log(int level, const char* fmt, ...);

#ifdef __cplusplus
}
#endif

#define LOG_ERROR(...) pkp_c_log(2, __VA_ARGS__)
#define LOG_WARN(...) pkp_c_log(1, __VA_ARGS__)
#define LOG_INFO(...) pkp_c_log(0, __VA_ARGS__)
#define LOG_DEBUG(...) pkp_c_log(3, __VA_ARGS__)
#define LOG_TRACE(...) pkp_c_log(3, __VA_ARGS__)
