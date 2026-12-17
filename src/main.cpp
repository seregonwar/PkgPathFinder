#include "hooks.hpp"
#include "logging.hpp"
#include "mono_api.hpp"
#include "version.hpp"

#include <unistd.h>

int main(int argc, char** argv) {
  (void)argc;
  (void)argv;

  pkp::log_init();
  pkp::log_line(pkp::LogLevel::Info, "PkgPathFinder starting pid=%d",
                static_cast<int>(::getpid()));

  if (!pkp::mono::resolve_symbols()) {
    pkp::log_line(pkp::LogLevel::Error, "Mono symbol resolution failed");
    pkp::notify_toast("PkgPathFinder: Mono symbols failed (see log)");
    return 1;
  }
  if (!pkp::mono::wait_for_root_domain(60000)) {
    pkp::log_line(pkp::LogLevel::Error,
                  "Mono runtime not initialized in this process");
    pkp::notify_toast("PkgPathFinder: Mono runtime not ready (see log)");
    return 1;
  }
  if (!pkp::mono::initialize_runtime()) {
    pkp::log_line(pkp::LogLevel::Error, "Mono runtime init failed");
    pkp::notify_toast("PkgPathFinder: Mono init failed (see log)");
    return 1;
  }
  if (!pkp::hooks::install_all()) {
    pkp::log_line(pkp::LogLevel::Error,
                  "PkgPathFinder hooks failed; feature unavailable");
    pkp::notify_toast("PkgPathFinder: hooks failed (see log)");
    return 1;
  }

  pkp::log_line(pkp::LogLevel::Info, "PkgPathFinder hooks ready");
  pkp::notify_toast("%s v%s - by %s", pkp::kProgramName,
                    pkp::kProgramVersion, pkp::kProgramAuthor);

  // Keep the injected image/thread alive for the lifetime of SceShellUI.
  for (;;)
    ::sleep(3600);
  return 0;
}
