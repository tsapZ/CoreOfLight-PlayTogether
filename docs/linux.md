# Linux

The guest's side runs on Linux: it joins a friend's game on Windows, shows the picture, plays the sound and sends the
controller. Sharing a game from Linux isn't there yet (`src/linux/host_none.cpp`); the program says so.

## Building

Ubuntu 24.04 packages: `build-essential cmake ninja-build pkg-config`, and for SDL
`libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev libwayland-dev
wayland-protocols libxkbcommon-dev libdecor-0-dev libegl-dev libgl-dev libgles-dev libasound2-dev libpulse-dev
libpipewire-0.3-dev libudev-dev libdbus-1-dev`.

    git submodule update --init --recursive
    tools/build_linux.sh            # into out/linux, and runs the tests

The result is one program with nothing beside it.

## The decoder

The picture is decoded by the system's own FFmpeg: `src/linux/ffmpeg_system.cpp` opens `libavcodec` and `libavutil` while
the program runs (majors 58 to 62: Ubuntu 22.04 to Arch), uses VA-API through it when the card and the library can, else
software. Without the library, or with one built without H.264 (Fedora's `ffmpeg-free`), the guest says so before its reply
code is made, with the package to install (`src/linux/decoder_package.h`): `ERROR no H.264 decoder: <package>`, which Core
of Light turns into a sentence in the player's language, and both sentences in the log. On SteamOS the word there is
`SteamOS`: FFmpeg comes with it and its system is read-only, so the player is asked for a report instead.

One field, `AVCodecContext::hw_device_ctx`, lies elsewhere in each major version. A new major version needs a line in the table
in `ffmpeg_system.cpp`; `tools/ffmpeg_layout.sh <tag>` prints the numbers from its headers. Until then it isn't tried.

Licences: no part of FFmpeg is built, linked or shipped (the few declarations are our own), so its LGPL asks nothing of the
package, and there is no H.264 decoder in it either. `libva` is only opened by the system's libavutil.

## Steam Deck

- Game Mode runs under gamescope, which sets `XDG_CURRENT_DESKTOP=gamescope` and `GAMESCOPE_WAYLAND_DISPLAY`
  (`src/platform/gamescope.h`). The guest's window is full screen from the start then.
- View + Menu (Back + Start) held for two seconds leaves, on every Linux. The two open the portal menu in the host's game,
  so `src/input/leave_hold.h` decides what of them goes out: a short press of both goes to the host when they are let go, a
  hold never does, and one of them alone goes out 200 ms late.
- SIGTERM (Steam's "Exit game") ends the program as the launcher's "END" does.

## What is different

| | Windows | Linux |
|---|---|---|
| Decoder | Media Foundation, on the window's device | the system's FFmpeg, VA-API or software, the picture read back into memory |
| Window | D3D11 video processor | SDL's renderer (`src/video/viewer_sdl.cpp`) |
| Speakers | WASAPI | SDL |
| Controllers | XInput and SDL | SDL for all |
| Keyboard | asked from the system | from the window's own key events |
| The way to the internet (router, VPN) | `GetBestRoute2`, the card's kind | `/proc/net/route`, the card's name (`src/net/own_route.cpp`) |
| Process, crash lines, the pipe to Core of Light | `src/platform/platform_win.cpp` | `src/platform/platform_linux.cpp` |

`--pad=N` (one XInput controller) finds none on Linux; `--pad` takes the one in use.

The router's port and the strict routers (`src/net/connect_help.h`) are the same code; `router_port_test` and `connect_test` run
on Linux too, on loopback. `SKYLANDERS_COOP_NO_ROUTER=1` leaves the real router alone.

What goes over the line is the same: `src/session_messages.h` holds the messages and checks their layout while
compiling, `test/session_messages_test.cpp` compares the bytes.

## Tests without a screen

`viewer_sdl_test` uses SDL's `dummy` video. A whole guest runs without a window as `coop_probe join`, or with
`SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy coop_probe join --show --play-audio`.
