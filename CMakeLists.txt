cmake_minimum_required(VERSION 3.21)
project(SkylandersCoop LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Everything static in one exe (libdatachannel's option would make Opus a DLL; 2026-11-28: the probe then
# didn't start, 0xC0000135).
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
# Our FindMbedTLS.cmake goes first: it reports the Mbed TLS built below to libsrtp's find_package.
list(PREPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)

# __FILE__ without this checkout's folder, for the libraries too: their asserts would carry the build machine's paths
# (and its user name) into the exe that players get.
if(MSVC)
  file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/" COOP_SOURCE_ROOT)
  add_compile_options("/d1trimfile:${COOP_SOURCE_ROOT}")
else()
  add_compile_options("-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}/=" "-ffile-prefix-map=${CMAKE_BINARY_DIR}/=")
endif()

# Mbed TLS 3.6 from the submodule, with DTLS-SRTP switched on (libdatachannel's media transport
# needs it; the default config has it off). The define reaches every target below, so Mbed TLS,
# libsrtp and libdatachannel all see the same config.
add_compile_definitions(
  MBEDTLS_USER_CONFIG_FILE="${CMAKE_CURRENT_SOURCE_DIR}/config/mbedtls_user_config.h")
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
add_subdirectory(thirdparty/mbedtls EXCLUDE_FROM_ALL)

# One imported name for it: libdatachannel skips its own find_package when this target exists, and
# an imported target may appear in libdatachannel's install export (the Mbed TLS targets may not).
add_library(MbedTLS::MbedTLS INTERFACE IMPORTED)
set_target_properties(MbedTLS::MbedTLS PROPERTIES INTERFACE_LINK_LIBRARIES "mbedtls;mbedx509;mbedcrypto")

# libdatachannel: WebRTC (ICE through libjuice, DTLS, SCTP data channels, SRTP media).
set(USE_MBEDTLS ON CACHE BOOL "" FORCE)
set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
set(ENABLE_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
set(LIBSRTP_TEST_APPS OFF CACHE BOOL "" FORCE)
add_subdirectory(thirdparty/libdatachannel EXCLUDE_FROM_ALL)
include(PatientIce)  # the guest waits a minute for the host's paste, not 39.5 s

# coop_probe: two copies (host and guest) connect by join and reply code and measure the round trip,
# with --video also a test picture as H.264 and its latency.
# Opus (BSD) for the sound, from the submodule.
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(thirdparty/opus EXCLUDE_FROM_ALL)

# SDL 3 (zlib licence), only for the guest's controllers that aren't Xbox ones (src/input/pad_sdl.cpp): the version of
# the games' SDK. SDL_VIDEO is on because its DirectX switch, which brings the DirectInput pads, needs it.
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_VIDEO ON CACHE BOOL "" FORCE)
foreach(part AUDIO RENDER GPU CAMERA HAPTIC SENSOR POWER DIALOG TRAY OPENGL OPENGLES VULKAN OPENVR DUMMYVIDEO OFFSCREEN)
  set(SDL_${part} OFF CACHE BOOL "" FORCE)
endforeach()
# On Linux also the guest's window and sound; the "dummy" ones for the tests.
if(NOT WIN32)
  foreach(part AUDIO RENDER OPENGL OPENGLES DUMMYVIDEO DUMMYAUDIO)
    set(SDL_${part} ON CACHE BOOL "" FORCE)
  endforeach()
endif()
add_subdirectory(thirdparty/sdl3 EXCLUDE_FROM_ALL)

# What makes two players' PCs find each other: the router's port, strict routers (src/net/connect_help.h).
set(COOP_CONNECT src/net/connect_help.cpp src/net/nat_probe.cpp src/net/own_route.cpp src/net/router_port.cpp
                 src/net/side_doors.cpp)

# What the program is made of beside src/probe/main.cpp: the same on both systems, then each system's own
# (docs/linux.md).
set(COOP_SOURCES src/codes.cpp src/direct_route.cpp src/net/game_link.cpp ${COOP_CONNECT} src/video/test_pattern.cpp
                 src/audio/opus_codec.cpp src/input/pad_sdl.cpp src/input/pad_reader.cpp src/figures/guest_figure.cpp
                 src/figures/guest_marks.cpp)
if(WIN32)
  list(APPEND COOP_SOURCES src/platform/platform_win.cpp src/video/h264_mf.cpp src/video/h264_encoder_mf.cpp
                           src/video/viewer.cpp src/video/capture.cpp src/video/frame_share_reader.cpp src/audio/audio_win.cpp
                           src/input/pad_win.cpp src/input/network_pad_win.cpp src/input/network_figures_win.cpp)
  # windowsapp: the WinRT runtime for Windows.Graphics.Capture (src/video/capture.cpp, C++/WinRT headers);
  # mmdevapi: ActivateAudioInterfaceAsync (the process loopback); xinput: the guest's pad (src/input/pad_win.cpp).
  set(COOP_LIBRARIES mfplat mfuuid wmcodecdspuuid ole32 oleaut32 d3d11 dxgi windowsapp dwmapi mmdevapi xinput)
  set(COOP_PAD_SOURCES src/input/pad_win.cpp)
  set(COOP_PAD_LIBRARIES xinput)
else()
  # The guest's decoder: the system's libavcodec, opened while the program runs; nothing of FFmpeg is needed here.
  set(COOP_DECODER_SOURCES src/video/decoder_ffmpeg.cpp src/linux/ffmpeg_system.cpp)
  list(APPEND COOP_SOURCES src/platform/platform_linux.cpp ${COOP_DECODER_SOURCES} src/video/viewer_sdl.cpp
                           src/audio/audio_sdl.cpp src/linux/pad_linux.cpp src/linux/host_none.cpp)
  set(COOP_LIBRARIES ${CMAKE_DL_LIBS})
  set(COOP_PAD_SOURCES src/linux/pad_linux.cpp)
  set(COOP_PAD_LIBRARIES)
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-Wall>)
endif()

add_executable(coop_probe src/probe/main.cpp ${COOP_SOURCES})
target_include_directories(coop_probe PRIVATE src)
target_link_libraries(coop_probe PRIVATE datachannel-static opus ${COOP_LIBRARIES} SDL3::SDL3-static)
if(MSVC)
  target_compile_options(coop_probe PRIVATE /W4 /utf-8)
  # fopen for the --dump file; NOMINMAX: windows.h (capture, viewer) would turn std::min/max into macros.
  target_compile_definitions(coop_probe PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# decode_lag: a dumped stream through the guest's decoder, one access unit at a time (test/decode_lag.cpp).
# skylanders_coop.exe: the same program built to play (COOP_PLAY: --play always on), what Core of Light starts
# coop_probe stays for measuring.
add_executable(skylanders_coop src/probe/main.cpp ${COOP_SOURCES})
target_include_directories(skylanders_coop PRIVATE src)
target_link_libraries(skylanders_coop PRIVATE datachannel-static opus ${COOP_LIBRARIES} SDL3::SDL3-static)
target_compile_definitions(skylanders_coop PRIVATE COOP_PLAY)
if(MSVC)
  target_compile_options(skylanders_coop PRIVATE /W4 /utf-8)
  target_compile_definitions(skylanders_coop PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# network_figures_test: the guest figures' block handshake with a stand-in game side and the guest's file
# write-back (test/network_figures_test.cpp); exit code 0 when all pass.
# On Linux only the file part: no game takes the guest's figures there yet.
add_executable(network_figures_test test/network_figures_test.cpp src/figures/guest_figure.cpp src/figures/guest_marks.cpp)
if(WIN32)
  target_sources(network_figures_test PRIVATE src/input/network_figures_win.cpp)
endif()
target_include_directories(network_figures_test PRIVATE src)
if(MSVC)
  target_compile_options(network_figures_test PRIVATE /W4 /utf-8)
  target_compile_definitions(network_figures_test PRIVATE NOMINMAX)
endif()

# guest_marks_test: the guest's own favourites, pins and last played ones: the messages from a good, a broken and an older
# other side, and the guest's list files (test/guest_marks_test.cpp); exit code 0 when all pass.
add_executable(guest_marks_test test/guest_marks_test.cpp src/figures/guest_marks.cpp)
target_include_directories(guest_marks_test PRIVATE src)
if(MSVC)
  target_compile_options(guest_marks_test PRIVATE /W4 /utf-8)
  target_compile_definitions(guest_marks_test PRIVATE NOMINMAX)
endif()

# codes_layout_test: the host's offer and the guest's answer, made in-process as the program makes them, each fit a
# layout of src/codes.cpp (short codes) and decode back to descriptions a connection takes (test/codes_layout_test.cpp);
# exit code 0 when all pass.
add_executable(codes_layout_test test/codes_layout_test.cpp src/codes.cpp)
target_include_directories(codes_layout_test PRIVATE src)
target_link_libraries(codes_layout_test PRIVATE datachannel-static)
if(MSVC)
  target_compile_options(codes_layout_test PRIVATE /W4 /utf-8)
  target_compile_definitions(codes_layout_test PRIVATE NOMINMAX)
endif()

# who_test: the players' names and pictures (src/who.h): what passes as a name, the option, the message, the line;
# exit code 0 when all pass.
add_executable(who_test test/who_test.cpp)
target_include_directories(who_test PRIVATE src)
if(MSVC)
  target_compile_options(who_test PRIVATE /W4 /utf-8)
endif()

# direct_route_test: which network card the guest ties the connection to when a VPN's route to the host is a detour
# (test/direct_route_test.cpp); exit code 0 when all pass.
add_executable(direct_route_test test/direct_route_test.cpp src/direct_route.cpp)
target_include_directories(direct_route_test PRIVATE src)
if(MSVC)
  target_compile_options(direct_route_test PRIVATE /W4 /utf-8)
  target_compile_definitions(direct_route_test PRIVATE NOMINMAX)
endif()

# game_link_test: the cable between two own copies of a game (src/net/game_link.h), two links joined in memory
# (test/game_link_test.cpp); exit code 0 when all pass.
add_executable(game_link_test test/game_link_test.cpp src/net/game_link.cpp)
target_include_directories(game_link_test PRIVATE src)
if(WIN32)
  target_link_libraries(game_link_test PRIVATE ws2_32)
endif()
if(MSVC)
  target_compile_options(game_link_test PRIVATE /W4 /utf-8)
  target_compile_definitions(game_link_test PRIVATE NOMINMAX)
endif()

# router_port_test: asking the home router for a port, against malformed answers and a stand-in router on loopback
# (test/router_port_test.cpp); connect_test: two real connections behind every kind of router, on loopback too
# (test/connect_test.cpp; about a minute and a half, --quick half a minute). Exit code 0 when all pass.
add_executable(router_port_test test/router_port_test.cpp src/net/router_port.cpp src/net/nat_probe.cpp src/net/own_route.cpp)
target_include_directories(router_port_test PRIVATE src)
add_executable(connect_test test/connect_test.cpp src/codes.cpp ${COOP_CONNECT})
target_include_directories(connect_test PRIVATE src)
target_link_libraries(connect_test PRIVATE datachannel-static)
# For test/cancel_test.py: the stand-in router and a window to share as programs of their own.
add_executable(fake_router test/fake_router_main.cpp src/net/router_port.cpp)
target_include_directories(fake_router PRIVATE src)
if(WIN32)
  add_executable(coop_window_standin WIN32 test/window_standin.cpp)
  target_link_libraries(coop_window_standin PRIVATE user32 gdi32)
  target_link_libraries(router_port_test PRIVATE ws2_32)
  target_link_libraries(fake_router PRIVATE ws2_32)
endif()
if(MSVC)
  foreach(test router_port_test connect_test fake_router)
    target_compile_options(${test} PRIVATE /W4 /utf-8)
    target_compile_definitions(${test} PRIVATE NOMINMAX)
  endforeach()
endif()

# peer_report_test: what one side tells the other for a problem report (src/peer_report.h); exit code 0 when all pass.
add_executable(peer_report_test test/peer_report_test.cpp)
target_include_directories(peer_report_test PRIVATE src)
if(MSVC)
  target_compile_options(peer_report_test PRIVATE /W4 /utf-8)
  target_compile_definitions(peer_report_test PRIVATE NOMINMAX)
endif()

# rate_control_test: the picture stream's rate controller (src/video/rate_control.h) against a simulated line with
# a rate, a router queue and a clock offset (test/rate_control_test.cpp); exit code 0 when all pass.
add_executable(rate_control_test test/rate_control_test.cpp)
target_include_directories(rate_control_test PRIVATE src)
if(MSVC)
  target_compile_options(rate_control_test PRIVATE /W4 /utf-8)
  target_compile_definitions(rate_control_test PRIVATE NOMINMAX)
endif()

# decode_time: a bench stream (H.264 or HEVC) through the guest's decoder, the time per frame (test/decode_time.cpp).
add_executable(decode_time test/decode_time.cpp)
target_include_directories(decode_time PRIVATE src)
if(WIN32)
  target_sources(decode_time PRIVATE src/video/h264_mf.cpp)
  target_link_libraries(decode_time PRIVATE mfplat mfuuid wmcodecdspuuid ole32 oleaut32 d3d11)
else()
  target_sources(decode_time PRIVATE ${COOP_DECODER_SOURCES})
  target_link_libraries(decode_time PRIVATE ${CMAKE_DL_LIBS})
endif()
if(MSVC)
  target_compile_definitions(decode_time PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

add_executable(decode_lag test/decode_lag.cpp)
target_include_directories(decode_lag PRIVATE src)
if(WIN32)
  target_sources(decode_lag PRIVATE src/video/h264_mf.cpp)
  target_link_libraries(decode_lag PRIVATE mfplat mfuuid wmcodecdspuuid ole32 oleaut32 d3d11)
else()
  target_sources(decode_lag PRIVATE ${COOP_DECODER_SOURCES})
  target_link_libraries(decode_lag PRIVATE ${CMAKE_DL_LIBS})
endif()
if(MSVC)
  target_compile_definitions(decode_lag PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# encode_clip: NV12 frames from stdin through our own H.264 encoder (the settings coop_probe uses) into an Annex B
# file, for the quality bench (test/encode_clip.cpp; ffmpeg's h264_mf can't set the encoder's buffer size).
if(WIN32)
  add_executable(encode_clip test/encode_clip.cpp src/video/h264_mf.cpp src/video/h264_encoder_mf.cpp src/video/test_pattern.cpp)
  target_include_directories(encode_clip PRIVATE src)
  target_link_libraries(encode_clip PRIVATE mfplat mfuuid wmcodecdspuuid ole32 oleaut32 d3d11 dxgi)
  if(MSVC)
    target_compile_options(encode_clip PRIVATE /W4 /utf-8)
    target_compile_definitions(encode_clip PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
  endif()
endif()

# figure_choice_test: which figure files go on the guest's list (test/figure_choice_test.cpp); exit code 0 when all pass.
add_executable(figure_choice_test test/figure_choice_test.cpp)
target_include_directories(figure_choice_test PRIVATE src)
if(MSVC)
  target_compile_options(figure_choice_test PRIVATE /W4 /utf-8)
  target_compile_definitions(figure_choice_test PRIVATE NOMINMAX)
endif()

# leave_hold_test: Back + Start held leaves the friend's game and stays out of it (test/leave_hold_test.cpp); exit code 0
# when all pass.
add_executable(leave_hold_test test/leave_hold_test.cpp)
target_include_directories(leave_hold_test PRIVATE src)
if(MSVC)
  target_compile_options(leave_hold_test PRIVATE /W4 /utf-8)
  target_compile_definitions(leave_hold_test PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

# keyboard_pad_test: the guest's keyboard as a controller (test/keyboard_pad_test.cpp); exit code 0 when all pass.
add_executable(keyboard_pad_test test/keyboard_pad_test.cpp)
target_include_directories(keyboard_pad_test PRIVATE src)
if(MSVC)
  target_compile_options(keyboard_pad_test PRIVATE /W4 /utf-8)
  target_compile_definitions(keyboard_pad_test PRIVATE NOMINMAX)
endif()

# pad_reader_test: the guest's controllers with SDL's virtual ones (test/pad_reader_test.cpp); exit code 0 when all pass.
add_executable(pad_reader_test test/pad_reader_test.cpp src/input/pad_reader.cpp src/input/pad_sdl.cpp
                               ${COOP_PAD_SOURCES})
target_include_directories(pad_reader_test PRIVATE src)
target_link_libraries(pad_reader_test PRIVATE ${COOP_PAD_LIBRARIES} SDL3::SDL3-static)
if(MSVC)
  target_compile_options(pad_reader_test PRIVATE /W4 /utf-8)
  target_compile_definitions(pad_reader_test PRIVATE NOMINMAX)
endif()

# session_messages_test: the structs on the data channels, byte by byte (src/session_messages.h): Windows and Linux
# lay them out the same; exit code 0 when all pass.
add_executable(session_messages_test test/session_messages_test.cpp)
target_include_directories(session_messages_test PRIVATE src)
if(MSVC)
  target_compile_options(session_messages_test PRIVATE /W4 /utf-8)
  target_compile_definitions(session_messages_test PRIVATE NOMINMAX)
endif()

# sound_test: Opus there and back, and the short queue before the speakers (test/sound_test.cpp); exit code 0 when all pass.
add_executable(sound_test test/sound_test.cpp src/audio/opus_codec.cpp)
target_include_directories(sound_test PRIVATE src)
target_link_libraries(sound_test PRIVATE opus)
if(MSVC)
  target_compile_options(sound_test PRIVATE /W4 /utf-8)
  target_compile_definitions(sound_test PRIVATE NOMINMAX)
endif()

if(NOT WIN32)
  # viewer_sdl_test: the guest's window without a screen (test/viewer_sdl_test.cpp); exit code 0 when all pass.
  add_executable(viewer_sdl_test test/viewer_sdl_test.cpp src/video/viewer_sdl.cpp src/platform/platform_linux.cpp)
  target_include_directories(viewer_sdl_test PRIVATE src)
  target_link_libraries(viewer_sdl_test PRIVATE SDL3::SDL3-static)

  # decoder_package_test: what a player without an H.264 decoder is told to install (src/linux/decoder_package.h).
  add_executable(decoder_package_test test/decoder_package_test.cpp)
  target_include_directories(decoder_package_test PRIVATE src)
endif()
