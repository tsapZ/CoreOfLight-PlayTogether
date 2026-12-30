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
  add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/d1trimfile:${COOP_SOURCE_ROOT}>")  # not for the resource compiler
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
add_subdirectory(thirdparty/sdl3 EXCLUDE_FROM_ALL)

# What makes two players' PCs find each other: the router's port, strict routers (src/net/connect_help.h).
set(COOP_CONNECT src/net/connect_help.cpp src/net/nat_probe.cpp src/net/own_route.cpp src/net/router_port.cpp
                 src/net/side_doors.cpp)

add_executable(coop_probe src/probe/main.cpp src/codes.cpp src/direct_route.cpp src/net/game_link.cpp ${COOP_CONNECT} src/video/h264_mf.cpp src/video/h264_encoder_mf.cpp
                          src/video/viewer.cpp src/video/capture.cpp src/video/frame_share_reader.cpp
                          src/audio/audio_win.cpp
                          src/input/pad_win.cpp src/input/pad_sdl.cpp src/input/pad_reader.cpp src/input/network_pad_win.cpp src/input/network_figures_win.cpp
                          src/figures/guest_figure.cpp src/figures/guest_marks.cpp)
target_include_directories(coop_probe PRIVATE src)
# windowsapp: the WinRT runtime for Windows.Graphics.Capture (src/video/capture.cpp, C++/WinRT headers);
# mmdevapi: ActivateAudioInterfaceAsync (the process loopback); xinput: the guest's pad (src/input/pad_win.cpp).
target_link_libraries(coop_probe PRIVATE datachannel-static opus mfplat mfuuid wmcodecdspuuid ole32 oleaut32 d3d11
                      dxgi windowsapp dwmapi mmdevapi xinput SDL3::SDL3-static)
if(MSVC)
  target_compile_options(coop_probe PRIVATE /W4 /utf-8)
  # fopen for the --dump file; NOMINMAX: windows.h (capture, viewer) would turn std::min/max into macros.
  target_compile_definitions(coop_probe PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# decode_lag: a dumped stream through the guest's decoder, one access unit at a time (test/decode_lag.cpp).
# skylanders_coop.exe: the same program built to play (COOP_PLAY: --play always on), what Core of Light starts
# coop_probe stays for measuring.
add_executable(skylanders_coop src/probe/main.cpp src/codes.cpp src/direct_route.cpp src/net/game_link.cpp ${COOP_CONNECT} src/video/h264_mf.cpp src/video/h264_encoder_mf.cpp
                               src/video/viewer.cpp src/video/capture.cpp src/video/frame_share_reader.cpp
                               src/audio/audio_win.cpp
                               src/input/pad_win.cpp src/input/pad_sdl.cpp src/input/pad_reader.cpp src/input/network_pad_win.cpp src/input/network_figures_win.cpp
                               src/figures/guest_figure.cpp src/figures/guest_marks.cpp)
target_include_directories(skylanders_coop PRIVATE src)
target_link_libraries(skylanders_coop PRIVATE datachannel-static opus mfplat mfuuid wmcodecdspuuid ole32 oleaut32 d3d11
                      dxgi windowsapp dwmapi mmdevapi xinput SDL3::SDL3-static)
target_compile_definitions(skylanders_coop PRIVATE COOP_PLAY)
# Name and version in the file's properties, Core of Light's own (src/version.rc.in); 0.0.0 when it doesn't say.
if(WIN32)
  set(COOP_VERSION "$ENV{CORE_OF_LIGHT_VERSION}")
  if(COOP_VERSION MATCHES "^([0-9]+)[.]([0-9]+)[.]([0-9]+)(-beta[.]([0-9]+))?$")
    set(COOP_VERSION_LAST 0)
    if(CMAKE_MATCH_5)
      set(COOP_VERSION_LAST ${CMAKE_MATCH_5})
    endif()
    set(COOP_VERSION_NUMBERS "${CMAKE_MATCH_1},${CMAKE_MATCH_2},${CMAKE_MATCH_3},${COOP_VERSION_LAST}")
  else()
    set(COOP_VERSION "0.0.0")
    set(COOP_VERSION_NUMBERS "0,0,0,0")
  endif()
  enable_language(RC)
  configure_file(src/version.rc.in ${CMAKE_CURRENT_BINARY_DIR}/version.rc @ONLY)
  target_sources(skylanders_coop PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/version.rc)
endif()
if(MSVC)
  target_compile_options(skylanders_coop PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W4> $<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>)
  target_compile_definitions(skylanders_coop PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# network_figures_test: the guest figures' block handshake with a stand-in game side and the guest's file
# write-back (test/network_figures_test.cpp); exit code 0 when all pass.
add_executable(network_figures_test test/network_figures_test.cpp src/input/network_figures_win.cpp
                                    src/figures/guest_figure.cpp src/figures/guest_marks.cpp)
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
target_link_libraries(game_link_test PRIVATE ws2_32)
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
add_executable(decode_time test/decode_time.cpp src/video/h264_mf.cpp)
target_include_directories(decode_time PRIVATE src)
target_link_libraries(decode_time PRIVATE mfplat mfuuid wmcodecdspuuid ole32 oleaut32 d3d11)
if(MSVC)
  target_compile_definitions(decode_time PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

add_executable(decode_lag test/decode_lag.cpp src/video/h264_mf.cpp)
target_include_directories(decode_lag PRIVATE src)
target_link_libraries(decode_lag PRIVATE mfplat mfuuid wmcodecdspuuid ole32 oleaut32 d3d11)
if(MSVC)
  target_compile_definitions(decode_lag PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# encode_clip: NV12 frames from stdin through our own H.264 encoder (the settings coop_probe uses) into an Annex B
# file, for the quality bench (test/encode_clip.cpp; ffmpeg's h264_mf can't set the encoder's buffer size).
add_executable(encode_clip test/encode_clip.cpp src/video/h264_mf.cpp src/video/h264_encoder_mf.cpp)
target_include_directories(encode_clip PRIVATE src)
target_link_libraries(encode_clip PRIVATE mfplat mfuuid wmcodecdspuuid ole32 oleaut32 d3d11 dxgi)
if(MSVC)
  target_compile_options(encode_clip PRIVATE /W4 /utf-8)
  target_compile_definitions(encode_clip PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# figure_choice_test: which figure files go on the guest's list (test/figure_choice_test.cpp); exit code 0 when all pass.
add_executable(figure_choice_test test/figure_choice_test.cpp)
target_include_directories(figure_choice_test PRIVATE src)
if(MSVC)
  target_compile_options(figure_choice_test PRIVATE /W4 /utf-8)
  target_compile_definitions(figure_choice_test PRIVATE NOMINMAX)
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
                               src/input/pad_win.cpp)
target_include_directories(pad_reader_test PRIVATE src)
target_link_libraries(pad_reader_test PRIVATE xinput SDL3::SDL3-static)
if(MSVC)
  target_compile_options(pad_reader_test PRIVATE /W4 /utf-8)
  target_compile_definitions(pad_reader_test PRIVATE NOMINMAX)
endif()
