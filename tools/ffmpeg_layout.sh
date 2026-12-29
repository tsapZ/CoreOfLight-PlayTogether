#!/bin/sh
# Prints where the fields that src/linux/ffmpeg_system.h uses lie in each FFmpeg version, from that version's own
# headers: tools/ffmpeg_layout.sh [tag...]. For a new major version: add its tag here and its line to the table there.
set -e
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
git init -q "$work/git"
cat > "$work/layout.c" <<'EOF'
#include <stddef.h>
#include <stdio.h>
#include <libavcodec/avcodec.h>
#define AT(type, field) printf(" " #type "." #field "=%zu", offsetof(type, field))
int main(void) {
  printf("libavcodec %d libavutil %d:", LIBAVCODEC_VERSION_MAJOR, LIBAVUTIL_VERSION_MAJOR);
  AT(AVCodecContext, hw_device_ctx);
  AT(AVFrame, data); AT(AVFrame, linesize); AT(AVFrame, width); AT(AVFrame, height); AT(AVFrame, format); AT(AVFrame, pts);
  AT(AVPacket, pts); AT(AVPacket, data); AT(AVPacket, size);
  puts("");
  return 0;
}
EOF
for tag in ${*:-n4.4 n5.1 n6.1 n7.1 n8.0}; do
  git -C "$work/git" fetch -q --depth 1 https://github.com/FFmpeg/FFmpeg.git tag "$tag"
  mkdir "$work/$tag"
  git -C "$work/git" archive "$tag" libavcodec libavutil | tar x -C "$work/$tag"
  echo '#define AV_HAVE_BIGENDIAN 0' > "$work/$tag/libavutil/avconfig.h"
  echo '#define AV_HAVE_FAST_UNALIGNED 1' >> "$work/$tag/libavutil/avconfig.h"
  ${CC:-cc} -w -I"$work/$tag" "$work/layout.c" -o "$work/layout"
  printf '%s: ' "$tag"
  "$work/layout"
done
