// SDL counts who started which of its parts without a lock, and here the window, the sound and the controllers do it
// from their own threads: each holds this while it starts or ends one.
#pragma once

#include <mutex>

namespace coop::platform {

inline std::mutex& SdlStartLock() {
  static std::mutex mutex;
  return mutex;
}

}  // namespace coop::platform
