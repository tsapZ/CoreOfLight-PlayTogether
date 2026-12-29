// Which package the guest is told to install when no H.264 decoder is there (src/linux/decoder_package.h).
#include "linux/decoder_package.h"

#include <cstdio>

int main() {
  const struct {
    const char* os_release;
    const char* package;
  } cases[] = {
      {"NAME=\"Ubuntu\"\nID=ubuntu\nID_LIKE=debian\n", "ffmpeg"},
      {"ID=debian\n", "ffmpeg"},
      {"NAME=\"SteamOS\"\nID=steamos\nID_LIKE=arch\n", "SteamOS"},
      {"ID_LIKE=arch\nID=\"steamos\"\n", "SteamOS"},
      {"ID=arch\n", "ffmpeg"},
      {"ID=bazzite\nID_LIKE=\"fedora\"\n", "libavcodec-freeworld (RPM Fusion)"},
      {"ID=fedora\nVERSION_ID=43\n", "libavcodec-freeworld (RPM Fusion)"},
      {"ID=\"nobara\"\nID_LIKE=\"rhel centos fedora\"\n", "libavcodec-freeworld (RPM Fusion)"},
      {"ID=\"opensuse-tumbleweed\"\nID_LIKE=\"opensuse suse\"\n", "ffmpeg (Packman)"},
      {"VARIANT_ID=fedora\nID=other\n", "ffmpeg"},
      {"", "ffmpeg"},
  };
  int bad = 0;
  for (const auto& one : cases) {
    const std::string got = coop::DecoderPackage(one.os_release);
    if (got == one.package) continue;
    std::printf("FAIL: \"%s\" instead of \"%s\"\n", got.c_str(), one.package);
    ++bad;
  }
  if (bad) std::printf("%d failed\n", bad);
  if (!bad) std::printf("all passed\n");
  return bad ? 1 : 0;
}
