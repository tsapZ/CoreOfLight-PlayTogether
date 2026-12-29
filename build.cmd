@echo off
rem Release build with MSVC and Ninja into out\build. Run from any prompt; it finds Visual Studio itself.
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set VSDIR=%%i
if not defined VSDIR (
  echo Visual Studio not found
  exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist out\build\build.ninja (
  cmake -S . -B out\build -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
)
cmake --build out\build --target coop_probe skylanders_coop decode_lag decode_time encode_clip network_figures_test guest_marks_test codes_layout_test rate_control_test peer_report_test direct_route_test who_test game_link_test router_port_test connect_test fake_router coop_window_standin pad_reader_test keyboard_pad_test leave_hold_test figure_choice_test session_messages_test sound_test || exit /b 1
