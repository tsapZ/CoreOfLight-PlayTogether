// coop_probe: two copies connect through join and reply codes and measure the connection.
//
//   coop_probe host [--stun=host:port | --no-stun] [--seconds=N] [--video [--size=WxH] [--fps=N] [--kbps=N]
//                   [--software] [--drop-video=N] [--no-resend] [--line-delay=MS] [--line-kbps=N [--line-buffer-ms=MS]]]
//                   tests: --drop-video drops N per thousand picture packets (a bad line), --no-resend answers no
//                   NACKs (the guest's key frame fallback); the guest says lost/nacked/resent on its GUEST line;
//                   --line-delay (host and join): the picture track as if behind a line with MS round trip (LineDelay);
//                   --line-kbps (host): that line's rate, kbit/s, with a router queue of --line-buffer-ms (50) that
//                   drops what would wait longer (LINE dropped=<n> queue_max=<ms> at the end);
//                   --resend-wait-max=MS (join): the guest's longest wait for a resent picture packet (300);
//                   --default-timers (both): Windows' 15.6 ms timer tick instead of 1 ms (PreciseTimers), for A/B runs;
//                   --normal-priority (both): the process and its frame loop at normal priority (RaisePriority), A/B;
//                   --pace-kbps=N [--pace-burst-kb=K] (host): picture packets leave at most at N kbit/s after a burst
//                   of K kB (25) that goes at once (Pacer; PACE paced=<n> wait_max=<ms> at the end)
//                   --bind=<this PC's IPv4 address> (both): the connection uses that network card only; for a VPN
//                   whose route to the other PC is a detour (2026-12-16: Tailscale with both PCs on one network)
//                   --no-punch (both): no guessed ports and side doors towards a friend behind a strict router;
//                   --router / --no-router (both): ask the home router for a port (net/router_port.h). On in
//                   skylanders_coop.exe, off in coop_probe, and off with SKYLANDERS_COOP_NO_ROUTER=1 in the
//                   environment: a test's runs shouldn't open ports on the router of the PC they run on
//   coop_probe join [--stun=host:port | --no-stun] [--show] [--pad[=N] | --pad-test | --pad-script=<steps>]
//                   [--figure=<file> | --figures-dir=<folder>] [--no-figure-save]
//                   the guest's own figure plays on the host's game: one file, or the
//                   figure files under a folder, listed in the host's portal menu for the guest to pick from;
//                   --no-figure-save: their progress is not saved into the files
//   coop_probe host|join --play [--game=<exe>]   playing instead of measuring (see Options::play);
//   skylanders_coop.exe is this program built with --play always on: `host --game=ssarecompiled.exe`, `join`.
//   host --slot=N (0-2): one host per guest; slot N's guest is player N+2.
//   host --window-wait=<s> (playing, 0-3600, default 120): how long a connected host waits for the game's window.
//   "END" on stdin, playing (Core of Light's Kick and Cancel): this side ends on purpose, like the game's end, in any state, and
//   closes the router's port on its way out (net/router_port.h).
//   host --play --game-link=... --own-game=<name>: both play their own copy, only the two games' packets go over. The guest's program
//   needs its own --game-link; it says OWNGAME <name> then (Core of Light starts the guest's copy) and tells the host, which says
//   OWNGAME ready (only then its own game starts). "END" ends either side, and so does a closed stdin.
//   join --play says STREAM when the host shares its game instead (from its offer, right after CONNECTED).
//   Playing adds WAITING (the host waits for the game's window) and ENDED <why> (the run is over; the guest's
//   "ENDED the host ended the session" is a planned end, "ENDED connection closed|failed" a drop).
// (--video uses the graphics card's H.264 encoder when there is one, --software Microsoft's; --show:
// the guest shows the pictures in a window and acknowledges each after Present.)
//
// Without --video the host pings the guest 50 times a second on the unreliable "input" channel.
// With --video it also sends a moving test picture as H.264 (Media Foundation's software encoder) on a
// video track; the guest decodes each frame and acknowledges it on "input", so the host measures
// picture latency on one clock: encode + packetizing + network + decode + the way back (about half
// the ping).
//
// Lines on stdout (read by test/probe_pair.py):
//   JOIN <code> / REPLY <code>       the codes to pass on
//   CONNECTED <ms> <local> <remote>  both: time from reading the other code to the open channel
//   ENCODER <name>                   host with --video
//   RTT n=<sent> got=<n> median=<ms> p95=<ms> max=<ms>
//   VIDEO frames=<n> sent=<n> shown=<n> kbps=<n> encode_median=<ms> decode_median=<ms> latency_median=<ms>
//         latency_p95=<ms> latency_max=<ms> keyframes=<n> send=<ms> transit=<ms> queue=<ms>
//         tick_late_median=<ms> tick_late_p95=<ms>   how late the host's frame tick woke after its time; a loop
//         that can't keep the frame rate falls further behind each frame (seconds: frames went out slower than --fps).
//         sent counts the game picture's frames only, shown (acknowledged by the guest) the check's too, frames
//         the send times still kept: compare shown and sent on AFTER-CHECK, not here
//   CAPTURED arrived=<n> replaced=<n> callback_max=<ms>   host with --capture: the window frames Windows delivered,
//         those a newer one replaced before the 60 Hz frame loop took them (lost frames), the frame callback's
//         longest run
//   RATE cut t=<s> target=<kbps> from=<kbps> queue=<ms> frame_loss=<0..1> packet_loss=<0..1> arrived_kbps=<n> <why>
//         host: the rate controller cut the encoder's rate (loss or delay; src/video/rate_control.h); with
//         --rate-log instead a RATE t=<s> sent_kbps=<n> target=<kbps> ... line every second of the game picture;
//         a cut's t counts from the connection check's start when there is one (the controller already runs in it)
//   RATE start=<kbps> (arrived <kbps> of <kbps> sent in the check...)   host, where the controller cut in the check:
//         the game picture's start rate, 85 % of what arrived when the line lost over 10 % of the check (its test
//         picture can't follow the cuts below 3-4 Mbit/s), else the controller's own
//   RATECTL changes=<n> min=<kbps> mean=<kbps> last=<kbps>   host at the end: what the rate controller did
//   AFTER-CHECK sent=<n> shown=<n> latency_median=<ms> latency_p95=<ms> dropped=<n>   host at the end, after a
//         check: the game picture alone (VIDEO and LINE count the check's frames too); dropped = the test line's
//         dropped packets (not frames)
//   LOOP ping_max=<ms> picture_max=<ms> lock_max=<ms> encode_max=<ms> send_max=<ms> slow=<n>   host with --video:
//         the frame loop's longest ping send, test picture or capture take, wait for the shared lock, encode call and
//         sendFrame, and how many turns took over 50 ms (where a loop that falls behind loses its time)
//   PAD got=<n> changes=<n> latency_median=<ms> latency_p95=<ms> last=<buttons>,<lx>,<ly>   host, when the guest
//                                    sent its pad (--pad=N: XInput user N, --pad: the one in use; --pad-test: a moving one;
//                                    --pad-script="<ms>:<buttons>;...": from <ms> after the channel opened these
//                                    buttons are held (a+b, back+start, none; a, b, x, y, lb, rb, back, start, up,
//                                    down, left, right, ls, rs) until the next step)
//   FIGURE ON | OFF                  host: the guest's figure put on / taken off; guest: its figure sent
//   FIGURE SENT_WRITE                host: the game wrote the guest's figure, sent back to the guest
//   FIGURE WRITTEN | OTHER_FIGURE | BACKUP_FAILED | WRITE_FAILED   guest: a write-back into its --figure file
//   FIGURE NOT_SAVED                 guest with --no-figure-save: the game wrote the figure, the file stays as it was
//   FIGURES <n> / FIGURE LIST_SENT <n>   guest with --figures-dir: the figure files found, the list sent
//   FIGURE LIST <n>                  host: the guest's list, written for the game's portal menu
//   FIGURE DATA <n>                  host: that many of the list's figures came with what they hold (said at the last)
//   FIGURE PICK <i> | PICK OFF       host: the guest picked list entry i in the game (or took it off)
//   FIGURE PICKED <i> | PICK_REFUSED guest: that file sent; or an index not on its list, refused
//   FIGURE MARKS_SENT <f> <v> <p> <r>   guest: the host's game asked, their own favourites, versions, pins and last played ones went out
//   FIGURE MARKS <game>              host: they came, for the game's portal menu and swap wheel (src/figures/guest_marks.h)
//   FIGURE MARK SAVED | NO_CHANGE | REFUSED | FAILED | NOT_SAVED   guest: one change from the game into their own lists
//   PEER <id> <variant> <name in hex>   once: who sits at the other end (--me= on their side; src/who.h)
//   NET nat=<none|normal|strict|unknown> stun=<yes|no> map=<pcp|natpmp|upnp|no|refused|second_router|late> ipv6=<yes|no>
//       vpn=<yes|no>                 both, before their code: this PC's network (net/connect_help.h); map: the router's port,
//                                    late: no answer yet, NET map=<...> says it later when no connection came
//   NET friend nat=... stun=... mapped=<yes|no> ipv6=...   both: the friend's, as their code tells it
//   NET help guesses=<yes|no> doors=<yes|no>   both: no connection after 3 s, what this side does about it
//   NET code=outdated                this PC's public address changed after its code went out
//   NET tried host=<n> srflx=<n> prflx=<n> v6=<n> answered=<n> heard=<n> why=<reason>   both, before the ENDED or ERROR
//                                    line when no connection came: the pairs of addresses by the friend's kind, how many
//                                    were answered, how often the friend was heard; the reasons: ConnectHelp::Failed
//   ERROR <text>

#include "net/sockets.h"  // before d3d11.h: it brings windows.h, whose old winsock.h and winsock2.h don't go together

#include <rtc/rtc.hpp>

#include <d3d11.h>  // the captured window's texture (Release)

#include <algorithm>
#include <cctype>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstddef>
#include <cstring>
#include <future>
#include <iostream>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <regex>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <shellapi.h>
#include <timeapi.h>

#pragma comment(lib, "winmm.lib")

#include "crash_line.h"
#include "codes.h"
#include "direct_route.h"
#include "net/connect_help.h"
#include "net/game_link.h"
#include "peer_report.h"
#include "session_tracks.h"
#include "who.h"
#include "figures/figure_choice.h"
#include "figures/guest_figure.h"
#include "figures/guest_marks.h"
#include "video/h264.h"
#include "video/rate_control.h"
#include "audio/audio.h"
#include "input/network_figures_block.h"
#include "input/network_pad_block.h"
#include "input/pad.h"
#include "input/keyboard_pad.h"
#include "input/pad_reader.h"
#include "video/capture.h"
#include "video/viewer.h"

namespace {

using Clock = std::chrono::steady_clock;

// Every wait in this program (the host's frame tick, the guest's resend wait, --line-delay) is a sleep or a condition
// variable wait, and Windows ends those on its timer tick: 15.6 ms unless the process asks for less (2026-12-14: the
// delay series' one-way waits came out at whole ticks, 15 ms as 31 and 50 ms as 63, so a 60 fps tick woke 15.6 or
// 31.2 ms apart). 1 ms for this process only (per process since Windows 10 2004; a little more power, as every game
// asks for the same), kept while the window is hidden or minimized: Windows 11 drops the request then unless the
// process opts out of timer throttling. Both calls only ask; on an older Windows the second one fails and nothing
// else changes.
// The add-on above the game (2026-12-14): in some test runs beside a WSL build the host's frame loop lost the CPU for
// 140 to 230 ms at a time and fell seconds behind. The cause stayed unknown (34 runs afterwards had no stall, at either
// priority), so this is a precaution: when the host's PC is busy, the frame loop should be the last to wait. The
// add-on's own work per frame is small (the encoder runs on the GPU), so the game loses little.
void RaisePriority() { SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS); }

void PreciseTimers() {
  timeBeginPeriod(1);
  PROCESS_POWER_THROTTLING_STATE state{};
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  state.StateMask = 0;  // in the mask, not set: never throttle the timer resolution
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
}

using coop::kAudioPayloadType;
using coop::kAudioSsrc;
using coop::kVideoSsrc;
constexpr int kPayloadType = coop::kVideoPayloadType;

struct Options {
  bool host = false;
  std::string stun = "stun:stun.cloudflare.com:3478";
  std::string bind;  // --bind: the local address the connection's socket is tied to (empty: every network card)
  uint32_t test_router = 0;  // --test-router=127.x.x.x: a stand-in on this PC is asked, never the real one
  bool router = false;  // --router: ask the home router for a port (skylanders_coop: on)
  bool punch = true;    // --no-punch: nothing towards a friend behind a strict router
  int seconds = 10;
  bool video = false;
  bool show = false;  // guest: the pictures in a window, acknowledged after Present
  bool audio = false;       // host: an Opus track (the captured game's sound, else a test tone)
  bool play_audio = false;  // guest: play it (else decode and acknowledge only)
  std::string capture;  // host: send this window (part of its title) instead of the test picture
  std::string snap;     // guest: the 300th decoded picture into this BMP
  int test_stall_ms = 0;  // guest, tests: the decode thread stops once for this long after its 100th picture
  // The log (play mode: logs\coop_<host|join>_<time>.log next to the exe, the newest ten kept); --no-log: none.
  std::string log;
  bool no_log = false;
  std::string dump;   // the first 120 frames into this file (host) and <file>.guest (guest), Annex B
  std::string record;      // host, tests: the captured frames as raw BGRA into this file (RawRecorder)
  int record_frames = 600;  // --record-frames=
  int pad = -1;           // guest: send XInput user N's pad (-1: none, kAutoPad: the one in use)
  bool pad_test = false;  // guest: send a pad that moves by itself
  // guest, --pad-script=: timed buttons for tests, (ms after the input channel opened, buttons), in time order
  std::vector<std::pair<int64_t, uint16_t>> pad_script;
  int drop_video = 0;  // host, --drop-video=N: tests, N per thousand picture packets dropped (PacketDropper)
  bool resend = true;  // host: answer the guest's NACKs (--no-resend: tests of the guest's key frame fallback)
  // --line-delay=MS, tests on one PC: host: the picture track's packets both ways wait MS/2 (LineDelay); guest: MS
  // added to its RTT, as the SCTP RTT would show it on such a line (the data channels themselves aren't delayed)
  int line_delay_ms = 0;
  // --line-kbps=N, --line-buffer-ms=MS (host, tests on one PC): the picture track's line rate (0: none) and how long a
  // packet may queue for it before the "router" drops it (LineDelay)
  int line_kbps = 0;
  int line_buffer_ms = 50;
  // --line-jitter=MS (host, tests on one PC): every 0.5-2.5 s the line stalls MS/2..MS (Wi-Fi's retries) (LineDelay)
  int line_jitter_ms = 0;
  // --pace-kbps=N, --pace-burst-kb=K (host): the picture track's pacer (Pacer; 0: none)
  int pace_kbps = 0;
  int pace_burst_kb = 25;
  // --kbps-at=S:K (host, tests): at second S of the stream the encoder's rate goes to K kbit/s (SetBitrate);
  // --rate-log: a RATE line per second (kbit/s that went out, the target)
  int kbps_at_s = -1, kbps_at = 0;
  bool rate_log = false;
  // --no-rate-control (host, tests): the encoder's rate stays at --kbps. Otherwise it follows the line
  // (src/video/rate_control.h), down to an eighth of --kbps: on the test line with 3-5 Mbit/s for a 6 Mbit/s stream
  // it took the dropped packets from 18000-23000 to 500-1000 in 20 s and the latency median from 180 to 50 ms, and
  // on faster lines it changed nothing (2026-12-14, research note). Each cut gets a RATE cut line.
  bool rate_control = true;
  // --no-hevc (either side): the picture in H.264 only. Otherwise H.265 when the host's card encodes it and the guest
  // has an HEVC decoder (the Store's HEVC Video Extensions): on the 60 FPS game clip 91.3 against 88.6 VMAF at
  // 4 Mbit/s, 93.0 against 91.5 at 6 (2026-12-14, research note), decoding 1.4 ms longer a frame.
  bool hevc = true;
  // --sw-decode (guest): Microsoft's software decoder. Otherwise, with the window (--show, the add-on's guest), the
  // card decodes and the picture stays on it (2026-12-14: 1.1 ms a 1080p H.264 frame, 1.5 ms H.265, against 3.2 /
  // 4.5 ms in software on the test PC; a laptop's CPU is slower, its video engine not by much).
  bool hw_decode = true;
  // --stats (guest): the window's line with frames, Mbit/s and ping is on from the start (F3 shows and hides it).
  bool stats = false;
  // --capture-interval-us=N (host): the window capture's MinUpdateInterval; -1 (tests): Windows' default. 1 ms since
  // 2026-12-14: Windows' own 16 ms dropped every frame of a 60 FPS window that came a little early (41 of 60 a second
  // arrived, the CAPTURED line); the frame loop sets the pace itself
  int64_t capture_interval_us = 1000;
  // --capture-windows (host, tests): Windows' window capture even when the game hands over its own pictures
  bool capture_windows = false;
  // --share-stop-at=S (host, tests, coop_probe only): the game's own pictures end after S seconds
  int share_stop_at_s = -1;
  // --encoder-fail-at=S (host, tests, coop_probe only): the picture at second S counts as one the encoder refused
  int encoder_fail_at_s = -1;
  // guest, --resend-wait-max=MS: ResendBuffer's longest wait for a resend. 300 since 2026-12-14 (was 100): the line
  // delay series with 2 % loss lost 170/188 packets at 100/150 ms round trip with 100 (the wait the RTT asks for,
  // 1.5 x RTT + 10 ms, is 160/235 ms), 56 key frames each; with 300 none and 1 key frame, the median picture latency
  // +4/+36 ms. A resend costs one round trip and keeps the picture clean; a key frame costs as long, smears the picture
  // meanwhile and its size. Lines up to ~190 ms round trip get their full wait; below ~60 ms nothing changes.
  int resend_wait_max_ms = 300;
  bool precise_timers = true;    // --default-timers: tests, Windows' 15.6 ms timer tick as before 2026-12-14 (A/B)
  bool raise_priority = true;    // --normal-priority: tests, normal priorities as before 2026-12-14 (A/B)
  bool game_pad = true;   // host: the guest's pad into the game's network pad block (--no-game-pad: not)
  bool game_figures = true;  // host: the guest's figure into the game's network figures block (--no-game-figures)
  // --slot=N (host, 0-2): the guest slot this add-on serves, one add-on per guest: slot 0's
  // guest plays as player 2, slot 1's as 3, slot 2's as 4 (Spyro's Adventure with extra players). Each slot has its
  // own pad block and log; guest figures only on slot 0 for now (the game has one figures block).
  int slot = 0;
  // --window-wait=<s> (host, playing): how long it waits for the game's window once connected. Core of Light starts the
  // game with the first friend's connection (2 minutes are plenty); its lobby for more friends starts it by hand once
  // everyone is in, so the first friend's add-on waits longer.
  int window_wait_s = 120;
  // --me=<figure id>,<variant>,<name in hex>: this player's name and picture for the other side's seats (src/who.h);
  // without it nothing is sent. What the other side sends is reported either way.
  std::optional<coop::Who> me;
  std::string figure;  // guest: this figure file plays on the host's game; the game's writes come back into it
  std::string figures_dir;  // guest: these figure files are listed for the pick in the game
  // guest, --no-figure-save: the figure plays, but the game's writes stay out of the file ("Leave my figure as is"
  // on the launcher's figure screen; saving to the figure is the default)
  bool figure_save = true;
  // --play (skylanders_coop.exe: always): playing, not measuring. Host: until the game or the guest is gone, the
  // game's window (--game=<its exe>, waited for up to --window-wait, 2 minutes) and sound, 1080p60 at 6 Mbit/s (decision 4's
  // bitrate; 1080p since the quality bench of 2026-12-14); guest: the window, the sound,
  // XInput user 0's pad.
  bool play = false;
  std::string game;  // host: the game's exe file name (ssarecompiled.exe, ...)
  int check_seconds = 3;  // host with --play: the connection check's length (--check=N, 0: none)
  std::optional<coop::net::GameLinkSettings> game_link;  // --game-link=<own>,<other>[,<folder>]: two own copies, not a stream
  std::string own_game;  // the host, with --game-link: the game both play (--own-game=SuperChargers); the guest is told
  bool check_given = false;  // --check=N given: the check runs outside --play too (tests)
  coop::video::EncoderSettings encoder;
  bool kbps_given = false;  // --kbps=N: the most there is, on a local network too (kLocalNetworkKbps)
};

// The picture's rate between two PCs on one local network, where no home's upload is in the way: what fast pictures need
// at 1080p60 to show no blocks. The rate control climbs to it and comes down again on a weak Wi-Fi.
constexpr int kLocalNetworkKbps = 20000;
constexpr double kLocalNetworkPingMs = 5.0;  // private addresses with a longer way between them: a VPN over the internet

std::mutex g_log_mutex;
FILE* g_log = nullptr;

// Addresses in the log keep their first number only (10.x.x.x at home, a public 91.x.x.x): a player may attach
// the log to an issue, and home network or internet is all a look at a connection needs. IPv6 with three or more
// colons (a time like 20:07:35 has two) or a "::" between hex digits (fe80::1). libjuice's warnings can name an
// ICE password ("STUN integrity check failed, password=..."): hidden too.
std::string MaskAddresses(const std::string& text) {
  static const std::regex v4(R"(\b(\d{1,3})\.\d{1,3}\.\d{1,3}\.\d{1,3}\b)");
  static const std::regex v6(R"(\b[0-9a-fA-F]{1,4}(?::[0-9a-fA-F]{0,4}){3,7}\b|\b[0-9a-fA-F]{1,4}::[0-9a-fA-F]{0,4}\b)");
  static const std::regex secret(R"((password|pwd)="[^"]*")");
  const std::string masked = std::regex_replace(std::regex_replace(text, v4, "$1.x.x.x"), v6, "<v6>");
  return std::regex_replace(masked, secret, "$1=\"<hidden>\"");
}

void LogLine(const std::string& text) {
  std::lock_guard lock(g_log_mutex);
  if (!g_log) return;
  SYSTEMTIME t;
  GetLocalTime(&t);
  std::fprintf(g_log, "%02u:%02u:%02u.%03u %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
               MaskAddresses(text).c_str());
  std::fflush(g_log);
}

// One station of the pictures' way (sent, arrived, decoded, shown) or a loop that always runs (the controller's): a log
// line when two marks lie more than 50 ms apart, so the log says when a stutter was and where it began (run r10,
// 2026-12-16: 121 ms between two shown pictures, and nothing told the network from the window). Every watch belongs to
// one thread. At most 40 lines: a game that loads sends few pictures, which is no fault.
class GapWatch {
 public:
  explicit GapWatch(const char* what) : what_(what) {}
  void Mark(int64_t now_us, const std::string& more = {}) {
    const int64_t before_us = std::exchange(last_us_, now_us);
    if (before_us == 0 || now_us - before_us < 50'000 || lines_ >= 40) return;
    ++lines_;
    LogLine(std::string("GAP ") + what_ + " " + std::to_string((now_us - before_us + 500) / 1000) + " ms" + more +
            (lines_ == 40 ? " (the last one written)" : ""));
  }

 private:
  const char* what_;
  int64_t last_us_ = 0;
  int lines_ = 0;
};

// libdatachannel's own lines: the same line again ("Send failed, buffer is full" on a slow line) only counted, and
// said once as "(N more)" before the next different one, so a busy send thread doesn't write the log line by line.
void LogLibraryLine(const std::string& message) {
  static std::mutex mutex;
  static std::string last;
  static int repeats = 0;
  std::lock_guard lock(mutex);
  if (message == last) {
    ++repeats;
    return;
  }
  if (repeats > 0) LogLine("rtc (" + std::to_string(repeats) + " more of the line before)");
  repeats = 0;
  last = message;
  LogLine("rtc " + message);
}

// Play mode's default log: logs\coop_<role>_<yyyymmdd-hhmmss>.log next to the exe, the newest nine before it kept
// (ten with the new one). Wide paths throughout: the add-on lives under the user's folder, and a user name outside
// the code page made path::string() throw before main's try (review 2026-12-08). Empty when the folder can't be
// made (the add-on then runs without a log).
// `slot` > 0 (a host for a second or third guest): its own name, coop_host2_..., so two hosts started in the same
// second don't write one file; each name keeps its newest ten.
std::filesystem::path DefaultLogPath(bool host, int slot) {
  wchar_t exe[MAX_PATH] = {};
  if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return {};
  std::error_code ec;
  const std::filesystem::path dir = std::filesystem::path(exe).parent_path() / L"logs";
  std::filesystem::create_directories(dir, ec);
  if (ec) return {};
  const std::wstring prefix =
      !host ? L"coop_join_" : slot > 0 ? L"coop_host" + std::to_wstring(slot + 1) + L"_" : std::wstring(L"coop_host_");
  std::vector<std::filesystem::path> mine;
  for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    const std::wstring name = it->path().filename().wstring();
    if (name.rfind(prefix, 0) == 0 && it->path().extension() == L".log") mine.push_back(it->path());
  }
  std::sort(mine.begin(), mine.end());  // oldest first: the names end in the time
  for (size_t i = 0; i + 9 < mine.size(); ++i) std::filesystem::remove(mine[i], ec);
  SYSTEMTIME t;
  GetLocalTime(&t);
  wchar_t stamp[32];
  swprintf(stamp, 32, L"%04u%02u%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
  return dir / (prefix + stamp + L".log");
}

// Our lines for the other side's problem report and theirs for ours.
coop::PeerReport g_peer_report;

void Say(const std::string& line) {
  static std::mutex mutex;
  {
    std::lock_guard lock(mutex);
    std::fputs((line + "\n").c_str(), stdout);
    std::fflush(stdout);
  }
  g_peer_report.Add(line);
  // The codes themselves stay out of the log (addresses and the session's keys); their length is enough.
  if (line.rfind("JOIN ", 0) == 0 || line.rfind("REPLY ", 0) == 0) {
    const size_t space = line.find(' ');
    LogLine(line.substr(0, space) + " code, " + std::to_string(line.size() - space - 1) + " characters");
  } else {
    LogLine(line);
  }
}

const char* TypeName(rtc::Candidate::Type type) {
  switch (type) {
    case rtc::Candidate::Type::Host: return "host";
    case rtc::Candidate::Type::ServerReflexive: return "srflx";
    case rtc::Candidate::Type::PeerReflexive: return "prflx";
    case rtc::Candidate::Type::Relayed: return "relay";
    default: return "unknown";
  }
}

std::string Describe(const rtc::Candidate& c) {
  return std::string(TypeName(c.type())) + ":" + c.address().value_or("?") + ":" +
         std::to_string(c.port().value_or(0));
}

int64_t NowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
}

// Messages on the input channel, first byte the kind.
enum : uint8_t { kPing = 'P', kFrameShown = 'F', kSoundHeard = 'S', kPad = 'X', kLineRtt = 'T' };
// Messages on the control channel (reliable, in order), first byte the kind: the guest's figure
// kFigurePut (guest) and kFigureWritten (host) carry the whole figure after the kind;
// kFigureOff takes it off (the host's game also takes it off when the add-on ends).
enum : uint8_t { kFigurePut = 'G', kFigureOff = 'O', kFigureWritten = 'W', kFigureList = 'L', kFigurePick = 'P', kFigureListMore = 'E',
                kFigureData = 'D' };
// kQuit (host, the kind alone): the host ends on purpose (its game closed, its run is over), sent just before the
// control channel closes, so the guest tells it from a dropped connection (Core of Light #65: "Join again" only
// after a drop).
constexpr uint8_t kGameParty = 'Y';  // the control channel: a game's session description, for two own copies (net/game_link.h)
constexpr uint8_t kQuit = 'Q';
// Every kind on the control channel has its own letter. kGameParty was 'L' until 2026-12-22, the figure list's: the
// host took each guest's list for a session description and the guest saw only the host's figures (Core of Light #283).
constexpr bool AllDifferent(std::initializer_list<uint8_t> kinds) {
  for (auto a = kinds.begin(); a != kinds.end(); ++a) {
    for (auto b = a + 1; b != kinds.end(); ++b) {
      if (*a == *b) return false;
    }
  }
  return true;
}
static_assert(AllDifferent({kFigurePut, kFigureOff, kFigureWritten, kFigureList, kFigurePick, kFigureListMore, kFigureData, kGameParty,
                            kQuit, coop::kWho, coop::kReport, coop::net::kOwnGame, coop::figures::kMarksWanted, coop::figures::kMarks,
                            coop::figures::kMarkChange}));
// coop::kWho ('N', both sides, once): the player's name and picture (src/who.h).
// The pick in the game: kFigureList (guest) carries a count (2 bytes,
// little endian) and that many NetworkFigureEntry (64 bytes: id, variant, name), no figure data; kFigurePick
// (host) the list index of the game's pick (4 bytes, little endian). kFigureListMore (guest), right after it: the next
// part of a longer list, in the same form, at most kGuestListMax each; a host from before it leaves it out.
// kFigureData (guest), after the whole list, one per figure: its list index (2 bytes, little endian) and its 1024
// bytes, for the level and gold on its card in the host's game; again after a write into the guest's file.
constexpr size_t kListEntrySize = sizeof(coop::input::NetworkFigureEntry);

// RTCP shares the port with RTP (RFC 5761): its packet types 192..223 are in RTP's second byte.
bool IsRtcp(const rtc::message_ptr& m) {
  if (m->type == rtc::Message::Control) return true;
  const uint8_t b1 = std::to_integer<uint8_t>((*m)[1]);
  return b1 >= 192 && b1 <= 223;
}

// --rate-control (host): the picture packets that go out the first time and those the guest asks for again (RTCP
// generic NACK, RFC 4585 6.2.1: a packet id and a bitmask of the 16 after it), for the rate controller's packet loss.
// The guest asks for a packet at once and once more after an RTT, so a packet counts once per 500 ms. Before the
// NACK responder in the incoming order, so it sees every NACK; resends go past the chain and aren't counted as sent.
class NackCounter final : public rtc::MediaHandler {
 public:
  void incoming(rtc::message_vector& messages, const rtc::message_callback&) override {
    const int64_t now = NowUs();
    for (const auto& m : messages) {
      if (!m || m->size() < 8 || !IsRtcp(m)) continue;
      const auto at = [&](size_t i) { return std::to_integer<uint8_t>((*m)[i]); };
      // A compound RTCP packet: one header per part (version, count/format, type, length in 32-bit words - 1).
      for (size_t off = 0; off + 4 <= m->size();) {
        const size_t len = ((size_t(at(off + 2)) << 8) | at(off + 3)) * 4 + 4;
        if (off + len > m->size()) break;
        if (at(off + 1) == 205 && (at(off) & 0x1f) == 1) {
          for (size_t f = off + 12; f + 4 <= off + len; f += 4) {
            const uint16_t pid = uint16_t((at(f) << 8) | at(f + 1));
            const uint16_t blp = uint16_t((at(f + 2) << 8) | at(f + 3));
            Count(pid, now);
            for (int i = 0; i < 16; ++i)
              if (blp >> i & 1) Count(uint16_t(pid + i + 1), now);
          }
        }
        off += len;
      }
    }
  }
  void outgoing(rtc::message_vector& messages, const rtc::message_callback&) override {
    for (const auto& m : messages)
      if (m && m->size() >= 12 && !IsRtcp(m)) ++sent;
  }
  std::atomic<uint64_t> sent{0}, nacked{0};

 private:
  void Count(uint16_t seq, int64_t now) {
    if (now - last_[seq] < 500'000) return;
    last_[seq] = now;
    ++nacked;
  }
  std::vector<int64_t> last_ = std::vector<int64_t>(65536, INT64_MIN / 2);  // per sequence number: last counted
};

// The guest's picture packets in arrival order (the last handler in the chain sees them first), handed on in sequence
// order. A hole holds the packets behind it while the guest asks the host for the missing ones (RTCP NACK, at once and
// once more after an RTT; the host's RtcpNackResponder keeps the last 512 packets): the depacketizer builds a frame
// at its last packet, so a packet resent after that would only make a broken frame. A packet still missing after
// wait (about 1.5 RTT + 10 ms, 15 to 300 ms) is lost: the packets behind it go on, the frame is broken, and on_loss
// asks for a key frame (every later frame builds on the broken one). Without a hole nothing waits.
class ResendBuffer final : public rtc::MediaHandler {
 public:
  ResendBuffer(int64_t max_wait_us, std::function<int64_t()> rtt_us, std::function<void(uint64_t)> on_loss)
      : max_wait_us_(max_wait_us), rtt_us_(std::move(rtt_us)), on_loss_(std::move(on_loss)) {}

  void incoming(rtc::message_vector& messages, const rtc::message_callback& send) override {
    std::lock_guard running(running_mutex_);
    if (stopped_) return;
    rtc::message_vector out;
    out.reserve(messages.size());
    const int64_t now = NowUs();
    for (auto& m : messages) {
      if (!m || m->size() < 12 || IsRtcp(m)) {
        out.push_back(std::move(m));
        continue;
      }
      const auto* header = reinterpret_cast<const rtc::RtpHeader*>(m->data());
      ssrc_ = header->ssrc();
      NoteFirst(header->timestamp(), now);
      const uint16_t seq = header->seqNumber();
      if (!started_) {
        started_ = true;
        next_ = seq;
      }
      const uint64_t ext = next_ + uint64_t(int64_t(int16_t(uint16_t(seq - uint16_t(next_)))));
      if (ext < next_) continue;  // a copy, or a resend that came after we gave up on it
      if (ext == next_ && held_.empty()) {
        out.push_back(std::move(m));
        ++next_;
        continue;
      }
      if (ext > highest_ || held_.empty()) {
        for (uint64_t s = std::max(next_, held_.empty() ? next_ : highest_ + 1); s < ext; ++s) {
          if (!held_.count(s)) missing_.emplace(s, Missing{now, 0, 0});
        }
      }
      if (missing_.erase(ext)) ++resent;
      highest_ = std::max(highest_, ext);
      held_.emplace(ext, std::move(m));
    }
    Release(out);
    // Give up on the hole in front once it waited too long, or when too much waits behind it.
    const int64_t rtt = std::max<int64_t>(rtt_us_(), 1000);
    const int64_t wait = std::clamp<int64_t>(rtt * 3 / 2 + 10'000, 15'000, std::max<int64_t>(max_wait_us_, 15'000));
    uint64_t lost = 0;
    while (!held_.empty()) {
      auto it = missing_.find(next_);
      if (it == missing_.end()) break;
      if (now - it->second.first_us < wait && held_.size() < 2048) break;
      missing_.erase(it);
      ++next_;
      ++lost;
      Release(out);
    }
    if (held_.empty()) missing_.clear();
    // NACK: at once, once more after an RTT.
    std::vector<uint16_t> ask;
    for (auto& [s, miss] : missing_) {
      if (miss.asks >= 2 || (miss.asks == 1 && now - miss.asked_us < rtt + 5'000)) continue;
      ++miss.asks;
      miss.asked_us = now;
      ask.push_back(uint16_t(s));
      if (ask.size() >= 64) break;
    }
    if (!ask.empty()) {
      auto nack = rtc::make_message(rtc::RtcpNack::Size(unsigned(ask.size())), rtc::Message::Control);
      auto* packet = reinterpret_cast<rtc::RtcpNack*>(nack->data());
      packet->preparePacket(ssrc_, unsigned(ask.size()));
      for (size_t i = 0; i < ask.size(); ++i) {
        packet->parts[i].setPid(ask[i]);
        packet->parts[i].setBlp(0);
      }
      send(nack);
      asked += ask.size();
    }
    messages.swap(out);
    if (lost) on_loss_(lost);
  }

  // The two functions given to the constructor aren't called any more once this returns: what they use may go.
  void Stop() {
    std::lock_guard lock(running_mutex_);
    stopped_ = true;
  }

  std::atomic<uint64_t> asked{0};   // NACKed packets
  std::atomic<uint64_t> resent{0};  // holes a resend (or a late packet) filled

  // When the first packet of the frame with this RTP timestamp arrived (0: not seen). A frame's packets come one
  // after the other, so the time is noted once per timestamp; the last 256 are kept.
  int64_t FirstArrival(uint32_t rtp_timestamp) {
    std::lock_guard lock(first_mutex_);
    for (auto it = first_.rbegin(); it != first_.rend(); ++it)
      if (it->first == rtp_timestamp) return it->second;
    return 0;
  }

 private:
  struct Missing {
    int64_t first_us;
    int64_t asked_us;
    int asks;
  };
  void NoteFirst(uint32_t rtp_timestamp, int64_t now) {
    std::lock_guard lock(first_mutex_);
    const size_t look = std::min<size_t>(first_.size(), 8);
    for (size_t i = 0; i < look; ++i)
      if (first_[first_.size() - 1 - i].first == rtp_timestamp) return;
    first_.emplace_back(rtp_timestamp, now);
    if (first_.size() > 256) first_.pop_front();
  }
  std::mutex first_mutex_;
  std::deque<std::pair<uint32_t, int64_t>> first_;
  void Release(rtc::message_vector& out) {
    for (auto it = held_.find(next_); it != held_.end() && it->first == next_; it = held_.find(next_)) {
      out.push_back(std::move(it->second));
      held_.erase(it);
      ++next_;
    }
  }
  int64_t max_wait_us_;
  std::function<int64_t()> rtt_us_;
  std::function<void(uint64_t)> on_loss_;
  std::mutex running_mutex_;  // held while packets go through, for Stop
  bool stopped_ = false;      // (running_mutex_)
  std::map<uint64_t, rtc::message_ptr> held_;  // extended sequence number -> packet behind a hole
  std::map<uint64_t, Missing> missing_;
  uint64_t next_ = 0;     // the next packet to hand on (sequence numbers extended past 65535)
  uint64_t highest_ = 0;
  uint32_t ssrc_ = 0;
  bool started_ = false;
};

// --drop-video=N (tests): the host drops N per thousand picture packets after the NACK responder kept them, as a
// bad line would (a fixed pseudo-random sequence: runs compare).
class PacketDropper final : public rtc::MediaHandler {
 public:
  explicit PacketDropper(int per_mille) : per_mille_(per_mille) {}
  void outgoing(rtc::message_vector& messages, const rtc::message_callback&) override {
    std::lock_guard lock(mutex_);  // the Pacer's thread sends through here too
    std::erase_if(messages, [&](const rtc::message_ptr& m) {
      if (!m || m->size() < 12 || IsRtcp(m)) return false;
      state_ = state_ * 1103515245u + 12345u;
      if (int((state_ >> 16) % 1000u) >= per_mille_) return false;
      ++dropped;
      return true;
    });
  }
  std::atomic<uint64_t> dropped{0};

 private:
  int per_mille_;
  std::mutex mutex_;
  uint32_t state_ = 1;
};

// --line-delay=MS (tests on one PC, where a real line's delay is missing): the host's picture track as if the guest
// sat behind a line with MS of round trip. Every packet the track sends (pictures, sender reports, resends) and every
// RTCP packet the guest sends it (NACK, PLI, receiver reports) waits MS/2. Last in the chain, so it sees the guest's
// RTCP first (the incoming chain runs from the last handler to the first); it hands that RTCP to the handlers before
// it (`before`, in the chain's incoming order) itself once the time is up, with a send that waits again: the NACK
// responder's resend goes out through `send`, past the rest of the chain, and would otherwise skip the delay. So a
// resend takes the full round trip, as on a real line. The data channels (pad, acks, the ping) aren't delayed.
// --line-kbps adds the line's rate on the way out (to the guest): a packet leaves once the line is free and its bytes
// are through (plus 48 bytes of IP, UDP and SRTP), and one that would wait longer than the router's buffer is dropped.
class LineDelay final : public rtc::MediaHandler {
 public:
  LineDelay(int64_t one_way_us, int64_t rate_bps, int64_t buffer_us, int64_t jitter_us,
            std::vector<std::shared_ptr<rtc::MediaHandler>> before)
      : one_way_us_(one_way_us), rate_bps_(rate_bps), buffer_us_(buffer_us), jitter_us_(jitter_us),
        before_(std::move(before)), worker_([this](std::stop_token stop) { Run(stop); }) {}

  void outgoing(rtc::message_vector& messages, const rtc::message_callback& send) override {
    std::lock_guard lock(mutex_);
    send_ = send;
    const int64_t now = NowUs();
    for (auto& m : messages) Queue(std::move(m), now);
    messages.clear();
    wake_.notify_one();
  }

  std::atomic<uint64_t> dropped{0};      // packets the full router queue dropped (--line-kbps)
  std::atomic<uint64_t> stalls{0};       // --line-jitter's stalls
  std::atomic<int64_t> queue_max_us{0};  // the longest a packet waited for the line
  void incoming(rtc::message_vector& messages, const rtc::message_callback&) override {
    std::lock_guard lock(mutex_);
    const int64_t due = NowUs() + one_way_us_;
    for (auto& m : messages) in_.push_back({due, std::move(m)});
    messages.clear();
    wake_.notify_one();
  }

 private:
  struct Held {
    int64_t due_us;
    rtc::message_ptr message;
  };
  void SendLater(rtc::message_ptr m) {
    std::lock_guard lock(mutex_);
    Queue(std::move(m), NowUs());
    wake_.notify_one();
  }
  // Under mutex_: when the packet reaches the guest, or dropped when the line's queue is already longer than the
  // router's buffer. The line frees up in send order, so out_ stays in time order.
  void Queue(rtc::message_ptr m, int64_t now) {
    if (jitter_us_ > 0 && now >= next_stall_us_) {
      // --line-jitter: a stall of jitter/2..jitter, the next one 0.5-2.5 s later (a fixed seed: runs compare).
      seed_ = seed_ * 1664525u + 1013904223u;
      stall_until_us_ = now + jitter_us_ / 2 + int64_t(seed_ >> 8) % (jitter_us_ / 2 + 1);
      seed_ = seed_ * 1664525u + 1013904223u;
      next_stall_us_ = now + 500'000 + int64_t(seed_ >> 8) % 2'000'000;
      ++stalls;
    }
    const int64_t held = std::max(now, stall_until_us_);  // nothing leaves in a stall
    int64_t leaves = held;
    if (rate_bps_ > 0) {
      const int64_t start = std::max(held, line_free_us_);
      if (start - now > buffer_us_) {
        ++dropped;
        return;
      }
      line_free_us_ = start + (int64_t(m->size()) + 48) * 8 * 1'000'000 / rate_bps_;
      leaves = line_free_us_;
      if (leaves - now > queue_max_us) queue_max_us = leaves - now;
    }
    out_.push_back({leaves + one_way_us_, std::move(m)});
  }
  // Both queues are in time order (one delay for all, the line freeing up in send order).
  void Run(std::stop_token stop) {
    const rtc::message_callback later = [this](rtc::message_ptr m) { SendLater(std::move(m)); };
    std::unique_lock lock(mutex_);
    while (!stop.stop_requested()) {
      const int64_t now = NowUs();
      rtc::message_vector out, in;
      while (!out_.empty() && out_.front().due_us <= now) {
        out.push_back(std::move(out_.front().message));
        out_.pop_front();
      }
      while (!in_.empty() && in_.front().due_us <= now) {
        in.push_back(std::move(in_.front().message));
        in_.pop_front();
      }
      if (out.empty() && in.empty()) {
        int64_t next = now + 50'000;
        if (!out_.empty()) next = std::min(next, out_.front().due_us);
        if (!in_.empty()) next = std::min(next, in_.front().due_us);
        wake_.wait_for(lock, stop, std::chrono::microseconds(next - now),
                       [&] { return (!out_.empty() && out_.front().due_us <= NowUs()) ||
                                    (!in_.empty() && in_.front().due_us <= NowUs()); });
        continue;
      }
      const rtc::message_callback send = send_;
      lock.unlock();
      try {
        if (send) {
          for (auto& m : out) send(std::move(m));
        }
      } catch (const std::exception&) {
        // The track closed while packets were on the line (the session's end).
      }
      for (auto& handler : before_) {
        if (!in.empty()) handler->incoming(in, later);
      }
      lock.lock();
    }
  }
  const int64_t one_way_us_;
  const int64_t rate_bps_;   // 0: no rate limit
  const int64_t buffer_us_;  // the router's queue
  const int64_t jitter_us_;  // --line-jitter (0: none)
  int64_t stall_until_us_ = 0, next_stall_us_ = 0;
  uint32_t seed_ = 12345;
  const std::vector<std::shared_ptr<rtc::MediaHandler>> before_;
  std::mutex mutex_;
  std::condition_variable_any wake_;
  int64_t line_free_us_ = 0;  // when the line has sent everything queued so far
  rtc::message_callback send_;  // the track's own send (straight to the transport), from the first outgoing call
  std::deque<Held> out_, in_;
  std::jthread worker_;  // last: started after the members above, stopped and joined before they go
};

// --pace-kbps=N [--pace-burst-kb=K] (host): the picture track's packets leave at most at N kbit/s once a burst of K kB
// is spent (a token bucket; 2026-12-14, the line rate series: a key frame sent at once fills an 8 Mbit/s line's 50 ms
// router queue and the router drops the rest; spread at a little over the stream's rate the queue stays short). A
// packet goes on at once while the bucket holds its bytes and none waits before it, so a frame of the usual size isn't
// held up; the rest leaves from the pacer's own thread through the rest of the chain (the test handlers after it see
// them as well) and then the track's send. RTCP (the sender reports) never waits. Resends don't pass it: the NACK
// responder sits before it and sends past the chain. libdatachannel's own PacingHandler holds every packet for one
// interval first, even when nothing waits, so each frame would pay that.
class Pacer final : public rtc::MediaHandler {
 public:
  Pacer(int64_t rate_bps, int64_t burst_bytes)
      : rate_bps_(rate_bps), burst_bytes_(burst_bytes), tokens_(double(burst_bytes)), last_us_(NowUs()),
        worker_([this](std::stop_token stop) { Run(stop); }) {}

  void outgoing(rtc::message_vector& messages, const rtc::message_callback& send) override {
    std::lock_guard lock(mutex_);
    send_ = send;
    const int64_t now = NowUs();
    Refill(now);
    rtc::message_vector go;
    for (auto& m : messages) {
      if (!m) continue;
      if (IsRtcp(m)) {
        go.push_back(std::move(m));
      } else if (held_.empty() && !handing_on_ && tokens_ >= double(m->size())) {
        tokens_ -= double(m->size());
        go.push_back(std::move(m));
      } else {
        held_.push_back({now, std::move(m)});
      }
    }
    messages = std::move(go);
    if (!held_.empty()) wake_.notify_one();
  }

  std::atomic<uint64_t> paced{0};       // packets that waited for the bucket
  std::atomic<int64_t> wait_max_us{0};  // the longest one waited

 private:
  struct Held {
    int64_t since_us;
    rtc::message_ptr message;
  };
  // Under mutex_.
  void Refill(int64_t now) {
    tokens_ = std::min(double(burst_bytes_), tokens_ + double(now - last_us_) * double(rate_bps_) / 8e6);
    last_us_ = now;
  }
  void Run(std::stop_token stop) {
    std::unique_lock lock(mutex_);
    while (!stop.stop_requested()) {
      if (held_.empty()) {
        wake_.wait(lock, stop, [&] { return !held_.empty(); });
        continue;
      }
      const int64_t now = NowUs();
      Refill(now);
      rtc::message_vector go;
      while (!held_.empty() && tokens_ >= double(held_.front().message->size())) {
        tokens_ -= double(held_.front().message->size());
        ++paced;
        if (now - held_.front().since_us > wait_max_us) wait_max_us = now - held_.front().since_us;
        go.push_back(std::move(held_.front().message));
        held_.pop_front();
      }
      if (go.empty()) {
        // Until the bucket holds the next packet's bytes (a new packet queues behind it, so no wake is needed).
        const double missing = double(held_.front().message->size()) - tokens_;
        wake_.wait_for(lock, stop, std::chrono::microseconds(int64_t(missing * 8e6 / double(rate_bps_)) + 1),
                       [] { return false; });
        continue;
      }
      const rtc::message_callback send = send_;
      handing_on_ = true;
      lock.unlock();
      try {
        if (auto handler = next()) handler->outgoingChain(go, send);
        if (send) {
          for (auto& m : go) send(std::move(m));
        }
      } catch (const std::exception&) {
        // The track closed while packets waited (the session's end): they have nowhere to go.
      }
      lock.lock();
      handing_on_ = false;
    }
  }
  const int64_t rate_bps_;
  const int64_t burst_bytes_;  // at least one packet (the option's floor is 2 kB)
  std::mutex mutex_;
  std::condition_variable_any wake_;
  double tokens_;    // bytes that may go at once
  bool handing_on_ = false;  // the thread hands a batch on without the lock: new packets queue behind it
  int64_t last_us_;  // when tokens_ was last filled
  rtc::message_callback send_;  // the track's own send, from the first outgoing call
  std::deque<Held> held_;
  std::jthread worker_;  // last: started after the members above, stopped and joined before they go
};

struct ListedFigure {
  std::filesystem::path path;
  coop::input::NetworkFigureEntry entry{};
};

// --figures-dir: the figure files under the folder (the launcher's shared figure folder), up to kGuestListAll,
// each with its type and variant from its block 1 (plain in every dump) and its file name. The first kGuestListMax are
// chosen (ChooseFigures): a host with an older game or add-on has only those.
std::vector<ListedFigure> ListFigures(const std::filesystem::path& dir) {
  std::vector<ListedFigure> list;
  std::error_code ec;
  namespace fs = std::filesystem;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end; it.increment(ec)) {
    std::error_code file_ec;
    if (!it->is_regular_file(file_ec)) continue;
    std::string ext = it->path().extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (ext != ".dump" && ext != ".bin" && ext != ".sky" && ext != ".dmp") continue;
    if (it->file_size(file_ec) != coop::figures::kFigureSize || file_ec) continue;
    std::ifstream in(it->path(), std::ios::binary);
    uint8_t head[coop::figures::kFixedBytes];
    if (!in.read(reinterpret_cast<char*>(head), sizeof head)) continue;
    ListedFigure figure;
    figure.path = it->path();
    figure.entry.id = uint16_t(head[0x10] | head[0x11] << 8);
    figure.entry.variant = uint16_t(head[0x1C] | head[0x1D] << 8);
    const std::u8string name = it->path().stem().u8string();
    if (coop::figures::IsKeptCopy({reinterpret_cast<const char*>(name.data()), name.size()})) continue;
    size_t n = std::min(name.size(), sizeof figure.entry.name - 1);
    while (n > 0 && n < name.size() && (uint8_t(name[n]) & 0xC0) == 0x80) --n;  // not inside a UTF-8 letter
    std::memcpy(figure.entry.name, name.data(), n);
    list.push_back(std::move(figure));
  }
  std::sort(list.begin(), list.end(), [](const ListedFigure& a, const ListedFigure& b) { return a.path < b.path; });
  if (list.size() <= coop::input::kGuestListMax) return list;
  std::vector<coop::figures::ChoiceFile> files;
  for (const ListedFigure& figure : list) {
    std::error_code time_ec;
    const auto written = fs::last_write_time(figure.path, time_ec);
    files.push_back({coop::figures::GroupOf(figure.entry.id), time_ec ? 0 : int64_t(written.time_since_epoch().count())});
  }
  std::vector<ListedFigure> ordered, rest;
  const std::vector<size_t> first = coop::figures::ChooseFigures(files, coop::input::kGuestListMax);
  for (size_t i = 0; i < list.size(); ++i) {
    (std::binary_search(first.begin(), first.end(), i) ? ordered : rest).push_back(std::move(list[i]));
  }
  rest.resize(std::min(rest.size(), coop::input::kGuestListMore));
  std::move(rest.begin(), rest.end(), std::back_inserter(ordered));
  return ordered;
}

// One part of the list: the first one (kFigureList) or a later one (kFigureListMore).
rtc::binary ListMessage(std::span<const ListedFigure> list, uint8_t kind) {
  rtc::binary data(3 + list.size() * kListEntrySize);
  data[0] = std::byte{kind};
  data[1] = std::byte(list.size() & 0xFF);
  data[2] = std::byte(list.size() >> 8);
  for (size_t i = 0; i < list.size(); ++i) std::memcpy(data.data() + 3 + i * kListEntrySize, &list[i].entry, kListEntrySize);
  return data;
}

// The host's side of a list message: the entries if the sizes fit (at most kGuestListMax, the message exactly that
// long), each name cut at its last byte; nullopt for anything else.
std::optional<std::vector<coop::input::NetworkFigureEntry>> ParseListMessage(const rtc::binary& data, uint8_t kind) {
  if (data.size() < 3 || data[0] != std::byte{kind}) return std::nullopt;
  const size_t count = std::to_integer<size_t>(data[1]) | std::to_integer<size_t>(data[2]) << 8;
  if (count > coop::input::kGuestListMax || data.size() != 3 + count * kListEntrySize) return std::nullopt;
  std::vector<coop::input::NetworkFigureEntry> entries(count);
  for (size_t i = 0; i < count; ++i) {
    std::memcpy(&entries[i], data.data() + 3 + i * kListEntrySize, kListEntrySize);
    entries[i].name[coop::input::kGuestNameSize - 1] = 0;
  }
  return entries;
}

rtc::binary FigureDataMessage(size_t index, const uint8_t* figure) {
  rtc::binary data(3 + coop::figures::kFigureSize);
  data[0] = std::byte{kFigureData};
  data[1] = std::byte(index & 0xFF);
  data[2] = std::byte(index >> 8);
  std::memcpy(data.data() + 3, figure, coop::figures::kFigureSize);
  return data;
}

rtc::binary PickMessage(int32_t index) {
  rtc::binary data(5);
  data[0] = std::byte{kFigurePick};
  const uint32_t v = uint32_t(index);
  for (int i = 0; i < 4; ++i) data[1 + i] = std::byte((v >> (8 * i)) & 0xFF);
  return data;
}

std::optional<int32_t> ParsePickMessage(const rtc::binary& data) {
  if (data.size() != 5 || data[0] != std::byte{kFigurePick}) return std::nullopt;
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= std::to_integer<uint32_t>(data[1 + i]) << (8 * i);
  return int32_t(v);
}
static_assert(coop::figures::kFigureSize == coop::input::kFigureSize);

rtc::binary FigureMessage(uint8_t kind, const uint8_t* figure) {
  rtc::binary data(1 + (figure ? coop::figures::kFigureSize : 0));
  data[0] = std::byte{kind};
  if (figure) std::memcpy(data.data() + 1, figure, coop::figures::kFigureSize);
  return data;
}

bool IsFigureMessage(const rtc::binary& data, uint8_t kind) {
  return data.size() == 1 + coop::figures::kFigureSize && data[0] == std::byte{kind};
}

const char* WriteResultName(coop::figures::WriteResult result) {
  switch (result) {
    case coop::figures::WriteResult::kWritten: return "WRITTEN";
    case coop::figures::WriteResult::kOtherFigure: return "OTHER_FIGURE";
    case coop::figures::WriteResult::kBackupFailed: return "BACKUP_FAILED";
    case coop::figures::WriteResult::kWriteFailed: return "WRITE_FAILED";
  }
  return "?";
}

// A send on a channel that closed in between throws; the message is then simply lost (the other side is gone, the
// closed callbacks say so). Every send on a data channel goes through here: an exception on the guest's window, decode,
// sound or pad thread would end the program, the host's ping ended it without its end numbers (2026-12-16).
void SendQuietly(const std::shared_ptr<rtc::DataChannel>& channel, const rtc::binary& data) {
  try {
    if (channel && channel->isOpen()) channel->send(data);
  } catch (const std::exception&) {
  }
}
// A picture or a sound packet on its track. The other side may leave between the caller's isOpen and this, and the track
// then throws "Track is closed" (in the sound's thread that would end the program): the loops see the end themselves.
void SendFrameQuietly(const std::shared_ptr<rtc::Track>& track, const std::vector<uint8_t>& data, uint32_t timestamp) {
  try {
    track->sendFrame(reinterpret_cast<const std::byte*>(data.data()), data.size(), rtc::FrameInfo(timestamp));
  } catch (const std::exception&) {
  }
}
// The guest's whole pad state (src/input/pad.h): on every change and at least every 50 ms.
struct PadMessage {
  uint8_t kind = kPad;
  uint32_t seq = 0;
  int64_t sent_us = 0;
  coop::input::PadState state;
};
struct SoundHeard {
  uint8_t kind = kSoundHeard;
  uint32_t seq = 0;  // the 10 ms frame's number (its RTP timestamp / 480)
};
struct Ping {
  uint8_t kind = kPing;
  uint32_t seq = 0;
  int64_t sent_us = 0;
};
// Host to guest, twice a second while the game's picture runs: the round trip its pings measure (a running mean), for
// the guest's stats line. An older guest skips it.
struct LineRtt {
  uint8_t kind = kLineRtt;
  uint32_t rtt_us = 0;
};
struct FrameShown {
  uint8_t kind = kFrameShown;
  uint32_t frame = 0;
  uint32_t decode_us = 0;
  int64_t received_us = 0;  // when the guest got the frame (one PC in the tests: the same clock as the host's)
  int64_t decode_start_us = 0;
  int64_t first_us = 0;  // when its first packet came (the rate controller: the queue ahead, not the frame's size)
};

#ifndef COOP_PLAY
// --record=<file> (tests, coop_probe only): the captured client area as raw BGRA frames, for the quality bench. A
// staging copy per frame, mapped and written at once: the encode loop waits for it, so a record run measures nothing
// else. Stops at the frame count or when the window changes size.
class RawRecorder {
 public:
  RawRecorder(std::string path, int frames) : path_(std::move(path)), left_(frames) {}
  ~RawRecorder() { Finish(); }

  // In the capture thread: a copy of the frame into the next staging texture; the one copied two frames ago (done
  // on the GPU by now) into memory. Nothing waits for the GPU and nothing goes to the disk here.
  void Write(ID3D11Device* device, ID3D11Texture2D* texture, int x, int y, int w, int h) {
    if (left_ <= 0 || failed_ || w <= 0 || h <= 0) return;
    if (!context_) {
      D3D11_TEXTURE2D_DESC desc{};
      texture->GetDesc(&desc);
      desc.Width = UINT(w);
      desc.Height = UINT(h);
      desc.MipLevels = 1;
      desc.ArraySize = 1;
      desc.SampleDesc = {1, 0};
      desc.Usage = D3D11_USAGE_STAGING;
      desc.BindFlags = 0;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      desc.MiscFlags = 0;
      bool ok = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
      for (auto& staging : staging_) ok = ok && SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging));
      if (!ok) {
        failed_ = true;
        Say("ERROR record: no staging textures (format " + std::to_string(int(desc.Format)) + ")");
        return;
      }
      device->GetImmediateContext(&context_);
      width_ = w;
      height_ = h;
      frames_.reserve(size_t(left_));
    }
    if (w != width_ || h != height_) {
      left_ = 0;  // the window changed size: the clip ends here
      return;
    }
    const D3D11_BOX box{UINT(x), UINT(y), 0, UINT(x + w), UINT(y + h), 1};
    const size_t slot = copied_ % staging_.size();
    if (copied_ >= staging_.size()) Keep(kept_++ % staging_.size());  // the oldest copy (in `slot`) first
    context_->CopySubresourceRegion(staging_[slot], 0, 0, 0, 0, texture, 0, &box);
    ++copied_;
    if (copied_ == 1) first_us_ = NowUs();
    last_us_ = NowUs();
    --left_;
    if (left_ == 0) Drain();
  }

  void Finish() {
    if (context_) {
      Drain();
      if (FILE* out = std::fopen(path_.c_str(), "wb")) {
        for (const auto& frame : frames_) std::fwrite(frame.data(), 1, frame.size(), out);
        std::fclose(out);
        if (FILE* info = std::fopen((path_ + ".txt").c_str(), "w")) {
          std::fprintf(info, "%d %d bgra %d %.2f\n", width_, height_, int(frames_.size()), Fps());
          std::fclose(info);
        }
        char fps[32];
        std::snprintf(fps, sizeof fps, "%.1f", Fps());
        Say("RECORDED frames=" + std::to_string(frames_.size()) + " size=" + std::to_string(width_) + "x" +
            std::to_string(height_) + " fps=" + fps);
      } else {
        Say("ERROR record: can't write " + path_);
      }
      frames_.clear();
      frames_.shrink_to_fit();
    }
    for (auto& staging : staging_) {
      if (staging) staging->Release();
      staging = nullptr;
    }
    if (context_) context_->Release();
    context_ = nullptr;
  }

 private:
  double Fps() const { return copied_ > 1 ? (copied_ - 1) * 1e6 / double(last_us_ - first_us_) : 0.0; }

  // The frame in staging texture `slot` into memory.
  void Keep(size_t slot) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->Map(staging_[slot], 0, D3D11_MAP_READ, 0, &mapped))) return;
    std::vector<uint8_t> frame(size_t(width_) * 4 * size_t(height_));
    const size_t row = size_t(width_) * 4;
    for (int y = 0; y < height_; ++y) {
      std::memcpy(frame.data() + size_t(y) * row, static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch,
                  row);
    }
    context_->Unmap(staging_[slot], 0);
    frames_.push_back(std::move(frame));
  }

  // The copies not kept yet, oldest first (at most one per staging texture).
  void Drain() {
    for (; kept_ < copied_; ++kept_) Keep(kept_ % staging_.size());
  }

  std::string path_;
  int left_ = 0, width_ = 0, height_ = 0;
  size_t copied_ = 0, kept_ = 0;  // frames copied into the staging textures, and read from them
  int64_t first_us_ = 0, last_us_ = 0;
  bool failed_ = false;
  std::array<ID3D11Texture2D*, 3> staging_{};
  ID3D11DeviceContext* context_ = nullptr;
  std::vector<std::vector<uint8_t>> frames_;
};
#endif

// What one session keeps of its measurements: at most this many samples per list (hours of play), and only the last
// send times, the ones an acknowledgement can still name. A long session, or a peer that floods acknowledgements,
// can't make them grow without end (security review 2026-12-13).
constexpr size_t kMaxSamples = size_t(1) << 20;
constexpr uint32_t kSentKept = 1024;

void Keep(std::vector<double>& samples, double value) {
  if (samples.size() < kMaxSamples) samples.push_back(value);
}

void Remember(std::map<uint32_t, int64_t>& sent, uint32_t seq, int64_t us) {
  sent[seq] = us;
  if (seq >= kSentKept) sent.erase(sent.begin(), sent.lower_bound(seq - kSentKept));
}

// Whether an access unit (Annex B) holds a picture the decoder can start from: H.264 an IDR slice (NAL type 5),
// H.265 an IRAP picture (types 16-21: BLA, IDR, CRA; without B frames all start cleanly).
bool HasIdr(const rtc::binary& data, bool hevc) {
  const size_t n = data.size();
  for (size_t i = 0; i + 3 < n; ++i) {
    if (data[i] == std::byte{0} && data[i + 1] == std::byte{0} && data[i + 2] == std::byte{1}) {
      const uint8_t first = std::to_integer<uint8_t>(data[i + 3]);
      if (hevc ? ((first >> 1) & 0x3F) >= 16 && ((first >> 1) & 0x3F) <= 21 : (first & 0x1F) == 5) return true;
      i += 2;
    }
  }
  return false;
}

// The guest's queues: a second of pictures, half a second of sound. More means the decoder fell behind for good or
// the host floods; what waits is dropped (pictures: then up to the next key frame).
constexpr size_t kMaxQueuedFrames = 60;
constexpr size_t kMaxQueuedSound = 50;

template <typename T>
rtc::binary Pack(const T& value) {
  rtc::binary data(sizeof value);
  std::memcpy(data.data(), &value, sizeof value);
  return data;
}

template <typename T>
bool Unpack(const rtc::binary& data, T& value) {
  if (data.size() != sizeof value) return false;
  std::memcpy(&value, data.data(), sizeof value);
  return true;
}

// A message an older copy may send shorter (fields were added at its end): at least `oldest` bytes, the missing
// fields keep their defaults. No version check between host and guest, so both sizes come in.
template <typename T>
bool UnpackGrown(const rtc::binary& data, T& value, size_t oldest) {
  if (data.size() < oldest || data.size() > sizeof value) return false;
  value = T{};
  std::memcpy(&value, data.data(), data.size());
  return true;
}

double Median(std::vector<double> v) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

double Percentile(std::vector<double> v, int pct) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, v.size() * pct / 100)];
}

// An NV12 picture (bw x bh layout, the top-left w x h shown) as a 24-bit BMP, BT.709 limited range.
void WriteBmp(const std::string& path, const std::vector<uint8_t>& nv12, int bw, int bh, int w, int h) {
  if (nv12.size() < size_t(bw) * bh * 3 / 2 || w > bw || h > bh) return;
  const int stride = (w * 3 + 3) & ~3;
  std::vector<uint8_t> pixels(size_t(stride) * h);
  const uint8_t* uv = nv12.data() + size_t(bw) * bh;
  for (int y = 0; y < h; ++y) {
    uint8_t* row = pixels.data() + size_t(h - 1 - y) * stride;  // bottom-up
    for (int x = 0; x < w; ++x) {
      const double Y = 1.164 * (nv12[size_t(y) * bw + x] - 16);
      const double U = uv[size_t(y / 2) * bw + (x & ~1)] - 128.0;
      const double V = uv[size_t(y / 2) * bw + (x & ~1) + 1] - 128.0;
      const auto clamp = [](double v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); };
      row[x * 3 + 0] = clamp(Y + 2.112 * U);              // B
      row[x * 3 + 1] = clamp(Y - 0.213 * U - 0.533 * V);  // G
      row[x * 3 + 2] = clamp(Y + 1.793 * V);              // R
    }
  }
  FILE* out = std::fopen(path.c_str(), "wb");
  if (!out) return;
  const uint32_t data_size = uint32_t(pixels.size()), file_size = 54 + data_size;
  uint8_t header[54] = {'B', 'M'};
  const auto put32 = [&](int at, uint32_t v) { std::memcpy(header + at, &v, 4); };
  put32(2, file_size);
  put32(10, 54);
  put32(14, 40);
  put32(18, uint32_t(w));
  put32(22, uint32_t(h));
  header[26] = 1;
  header[28] = 24;
  put32(34, data_size);
  std::fwrite(header, 1, 54, out);
  std::fwrite(pixels.data(), 1, pixels.size(), out);
  std::fclose(out);
}

// A code from the launcher or the console; false when there comes none: the end of the input, or the launcher's "END".
bool ReadLine(std::string& line) {
  if (!std::getline(std::cin, line)) return false;
  return line != "END" && line != "END\r";
}

// The launcher's "END" on the pipe (its Kick): this friend's session ends on purpose. Looked at now and then from the
// host's own loops, never waited for: a thread left in a read would hold the input's lock at the program's end.
// `gone_too`: also when Core of Light itself is gone (its end of the pipe closed). Before a shared game runs nothing else would end this
// program for up to half an hour, with the router's port open; the same for two own copies all the time. A shared game that runs goes on
// until its window closes.
bool AskedToEnd(bool gone_too = false) {
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  if (!in || GetFileType(in) != FILE_TYPE_PIPE) return false;
  static std::string pending;
  DWORD waiting = 0;
  while (PeekNamedPipe(in, nullptr, 0, nullptr, &waiting, nullptr) && waiting > 0) {
    char buf[256];
    DWORD got = 0;
    if (!ReadFile(in, buf, std::min<DWORD>(waiting, sizeof buf), &got, nullptr) || got == 0) break;
    pending.append(buf, got);
  }
  for (size_t nl; (nl = pending.find('\n')) != std::string::npos; pending.erase(0, nl + 1)) {
    std::string line = pending.substr(0, nl);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line == "END") return true;
  }
  return gone_too && !PeekNamedPipe(in, nullptr, 0, nullptr, &waiting, nullptr) && GetLastError() == ERROR_BROKEN_PIPE;
}

int Run(const Options& options) {
  if (g_log) {
    rtc::InitLogger(rtc::LogLevel::Info, [](rtc::LogLevel, rtc::string message) { LogLibraryLine(message); });
  } else {
    rtc::InitLogger(rtc::LogLevel::Warning);
  }
  coop::figures::GuestFigure guest_figure;  // --figure=
  std::vector<ListedFigure> guest_list;  // --figures-dir
  std::optional<std::string> offer;  // the guest: the host's description, from the code
  std::string bind = options.bind;
  if (!options.host) {
    // The guest's figure list (--figures-dir=): read now; an empty or missing folder plays with the host's figures.
    if (!options.figures_dir.empty() && options.figure.empty()) {
      guest_list = ListFigures(std::filesystem::path(options.figures_dir));
      Say("FIGURES " + std::to_string(guest_list.size()));
    }
    // The guest's own figure (--figure=): read now, so a wrong file is said before connecting.
    if (!options.figure.empty()) {
      std::string figure_error;
      if (!guest_figure.Load(std::filesystem::path(options.figure), figure_error)) {
        Say("ERROR figure: " + figure_error);
        return 64;
      }
    }
    // The host's code before the connection is made: its addresses tell which network card the connection needs.
    std::string line;
    while (!offer && ReadLine(line)) {
      offer = coop::DecodeCode(coop::CodeKind::kJoin, line);
      if (!offer) {
        Say(coop::IsNewerCode(line) ? "ERROR that code is from a newer co-op add-on: both players need the same version"
                                    : "ERROR that is not a join code");
      }
    }
    if (!offer) return 1;
    if (bind.empty()) {
      bind = coop::DirectAddress(*offer);
      if (!bind.empty()) LogLine("a VPN's route to the host is a detour: the connection stays on the network both PCs share");
    }
  }

  rtc::Configuration config;
  if (!options.stun.empty()) config.iceServers.emplace_back(options.stun);
  if (!bind.empty()) config.bindAddress = bind;
  // The router's port, strict routers, the NET lines. Declared before the connection, whose callbacks use it.
  coop::net::ConnectHelp::Options help_options;
  help_options.stun = options.stun.starts_with("stun:") ? options.stun.substr(5) : options.stun;
  // The same operator's other names for the same service: a strict router shows itself by giving each another port.
  if (options.stun == Options{}.stun) help_options.stun_more = {"turn.cloudflare.com:3478", "stun.cloudflare.com:53"};
  help_options.bind = bind;
  help_options.router = options.router && !options.stun.empty();
  if (options.test_router) {
    coop::net::RouterPort::Options r;
    r.gateway = options.test_router;
    r.local_ip = (options.test_router & 0xFFFFFF00) | 1;
    r.pcp_port = 15351;  // test/fake_router.h
    r.ssdp_port = 19000;
    r.multicast = false;
    help_options.test_router = r;
    help_options.router = true;
  }
  help_options.guess = options.punch;
  help_options.say = [](const std::string& line) { Say(line); };
  coop::net::ConnectHelp help(help_options);
  auto pc = std::make_shared<rtc::PeerConnection>(config);
  // With --seconds=0 the run lasts until the connection is gone (the other side ended or the line broke).
  std::atomic<bool> connection_gone{false};
  pc->onIceStateChange([](rtc::PeerConnection::IceState state) {
    std::ostringstream text;
    text << "ice " << state;
    LogLine(text.str());
  });
  pc->onStateChange([&](rtc::PeerConnection::State state) {
    {
      std::ostringstream text;
      text << "connection " << state;
      LogLine(text.str());
    }
    if (state == rtc::PeerConnection::State::Disconnected || state == rtc::PeerConnection::State::Failed ||
        state == rtc::PeerConnection::State::Closed) {
      // Why, before the line that ends it for the launcher. (Not for "closed": that one can come on libjuice's own thread.)
      if (state == rtc::PeerConnection::State::Failed) help.Failed();
      if (!connection_gone.exchange(true)) Say("ENDED connection " + std::string(state == rtc::PeerConnection::State::Failed ? "failed" : "closed"));
    }
  });

  pc->onLocalCandidate([&](rtc::Candidate candidate) { help.LocalCandidate(std::string(candidate)); });
  std::promise<void> gathered;
  std::future<void> gathered_all = gathered.get_future();
  std::atomic<bool> gathered_set{false};
  pc->onGatheringStateChange([&](rtc::PeerConnection::GatheringState state) {
    if (state == rtc::PeerConnection::GatheringState::Complete && !gathered_set.exchange(true)) {
      gathered.set_value();
    }
  });

  std::promise<void> opened;
  std::atomic<bool> opened_set{false};
  std::shared_ptr<rtc::DataChannel> control, input;
  std::shared_ptr<rtc::Track> video_track;
  std::mutex mutex;  // channels, track, measurements
  Clock::time_point code_read;
  std::atomic<bool> private_network{false};  // both ends of the connection have private addresses

  // --game-link: the two players' own copies talk to each other, their packets over the channel "game" (net/game_link.h).
  std::shared_ptr<rtc::DataChannel> game_channel;
  std::shared_ptr<coop::net::GameLink> game_link;  // (mutex) the host's from the start, the guest's once the host has told it
  std::atomic<bool> own_game_told{false};          // the host: before that nothing of the game's goes out
  std::atomic<bool> own_copies{false};             // the guest: the host said so (OWNGAME), no picture comes
  std::atomic<bool> own_refused{false};            // the guest: it said so, but this side can't
  std::atomic<bool> own_ready{false};              // the host: the guest's side is open (it sent the message back)
  const auto link = [&] {
    std::lock_guard lock(mutex);
    return game_link;
  };
  const auto open_link = [&] {
    const auto send = [&mutex](const std::shared_ptr<rtc::DataChannel>& channel, const rtc::binary& data) {
      std::shared_ptr<rtc::DataChannel> to;
      {
        std::lock_guard lock(mutex);
        to = channel;
      }
      if (!to || !to->isOpen()) return false;
      SendQuietly(to, data);
      return true;
    };
    auto opened_link = std::make_shared<coop::net::GameLink>(
        *options.game_link, [&, send](const rtc::binary& packet) { return send(game_channel, packet); },
        [&, send](const rtc::binary& party) {
          if (options.host && !own_game_told) return false;
          rtc::binary message{std::byte{kGameParty}};
          message.insert(message.end(), party.begin(), party.end());
          if (!send(control, message)) return false;
          Say("GAMELINK party sent");
          return true;
        },
        [](uint64_t out, uint64_t in) { Say("GAMELINK 10s out=" + std::to_string(out) + " in=" + std::to_string(in)); });
    if (!opened_link->error().empty()) {
      Say("ERROR game link: " + opened_link->error());
      return false;
    }
    Say("GAMELINK open");
    std::lock_guard lock(mutex);
    game_link = std::move(opened_link);
    return true;
  };
  if (options.host && options.game_link && !open_link()) return 1;
  // Its thread uses what is declared above: it ends before that goes, whichever way this function is left.
  struct StopLink {
    std::function<std::shared_ptr<coop::net::GameLink>()> link;
    ~StopLink() {
      const auto open = link();
      if (!open) return;
      open->Stop();
      Say("GAMELINK packets out=" + std::to_string(open->packets_out()) + " in=" + std::to_string(open->packets_in()));
    }
  } stop_link{link};

  // The other side's name and picture: the first one counts, so a flood of them can't fill the launcher's log.
  std::atomic<bool> who_seen{false};
  const auto take_who = [&](const rtc::binary& data) {
    if (!data.empty() && data[0] == std::byte{kGameParty}) {  // it has its own size check
      if (const auto open = link()) {
        open->OnParty(data.data() + 1, data.size() - 1);
        Say("GAMELINK party received");
      }
      return true;
    }
    if (options.host && !data.empty() && data[0] == std::byte{coop::net::kOwnGame}) {
      const auto game = coop::net::ParseOwnGame(data.data(), data.size());
      if (game && game->understood && options.game_link && !own_ready.exchange(true)) Say("OWNGAME ready");
      return true;
    }
    if (!options.host && !data.empty() && data[0] == std::byte{coop::net::kOwnGame}) {
      const auto game = coop::net::ParseOwnGame(data.data(), data.size());
      if (!game || link() || own_refused) return true;
      if (!options.game_link || !game->understood) {
        // Which game: the launcher says what is missing (it gives --game-link only with that game set up).
        Say("ERROR both play their own copy of " + (game->understood ? game->name : std::string("the game")) +
            ": this co-op add-on can't, both players need the same version");
        own_refused = true;
      } else if (open_link()) {
        own_copies = true;
        SendQuietly(control, coop::net::OwnGameMessage(game->name));
        Say("OWNGAME " + game->name);  // the launcher starts the guest's own copy
      } else {
        own_refused = true;  // open_link said why
      }
      return true;
    }
    if (!data.empty() && data[0] == std::byte{coop::kReport}) {
      const std::string line = g_peer_report.Received(
          std::string_view(reinterpret_cast<const char*>(data.data()) + 1, data.size() - 1));
      if (!line.empty()) Say(line);
      return true;
    }
    const auto who = coop::ParseWhoMessage(data);
    if (!who) return false;
    if (!who_seen.exchange(true)) Say(coop::WhoLine(*who));
    return true;
  };

  // When the next LIVE line (both sides) is due: every 30 s in the first five minutes, then every two minutes.
  auto live_due = [n = 0, next = Clock::now() + std::chrono::seconds(30)]() mutable {
    if (Clock::now() < next) return false;
    next = Clock::now() + std::chrono::seconds(++n < 10 ? 30 : 120);
    return true;
  };
  const auto report_open = [&] {
    if (opened_set.exchange(true)) return;
    help.Connected();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - code_read).count();
    rtc::Candidate local, remote;
    std::string pair = "? ?";
    if (pc->getSelectedCandidatePair(&local, &remote)) {
      pair = Describe(local) + " " + Describe(remote);
      private_network = coop::IsPrivateAddress(local.address().value_or("")) &&
                        coop::IsPrivateAddress(remote.address().value_or(""));
      // A side door (net/side_doors.h) is an address of this PC's own, the friend behind it is somewhere else.
      if (remote.address().value_or("").starts_with("127.") && !local.address().value_or("").starts_with("127.")) private_network = false;
    }
    Say("CONNECTED " + std::to_string(ms) + " " + pair);
    opened.set_value();
  };

  // Host measurements.
  std::vector<double> rtts, latencies, decodes;
  uint32_t first_shown = UINT32_MAX;  // the first frame the guest showed (the connection check counts from it)
  std::shared_ptr<rtc::Track> audio_track;
  std::map<uint32_t, int64_t> audio_sent_us;  // 10 ms frame -> captured (host)
  std::vector<double> audio_latencies;
  std::vector<double> pad_latencies;  // host: the guest's pad messages, sent to received
  uint32_t pad_got = 0, pad_changes = 0;
  coop::input::PadState pad_last;
  std::map<uint32_t, int64_t> frame_sent_us;  // frame -> captured
  std::map<uint32_t, int64_t> frame_out_us;   // frame -> handed to sendFrame
  std::optional<coop::RateController> rate_control;  // --rate-control (mutex)
  std::vector<double> sends, transits, queues;
  std::atomic<int> keyframe_requests{0};
  // Guest state.
  std::mutex figure_mutex;
  std::condition_variable figure_cv;
  std::deque<coop::figures::FigureBytes> figure_written;  // write-backs not in a file yet (figure_mutex; at most 16)
  std::optional<int32_t> figure_pick;  // the host's newest pick from the list, not handled yet (figure_mutex)
  std::optional<uint32_t> marks_wanted;  // guest: the host's game asked for our own lists (figure_mutex)
  std::deque<coop::figures::NetworkMarkChange> mark_changes;  // guest: what changed there, not in a file yet (figure_mutex; at most 64)
  std::promise<void> closed;
  std::atomic<bool> closed_set{false};
  std::mutex frames_mutex;
  std::condition_variable frames_cv;
  struct Queued {
    rtc::binary data;
    uint32_t timestamp = 0;  // RTP
    int64_t received_us = 0;
    int64_t first_us = 0;  // its first packet (ResendBuffer)
  };
  std::deque<Queued> frames;
  GapWatch arrived_gap{"arrived"};       // the track's own thread
  bool frames_dropped = false;           // the queue was dropped: skip to the next key frame (frames_mutex)
  std::atomic<bool> want_keyframe{false};  // the decode thread asks the host for one (PLI)
  std::atomic<bool> loss_keyframe{false};  // one is due after a lost picture packet (ResendBuffer)
  std::atomic<int64_t> loss_keyframe_us{0};  // when the decode thread last asked for one that way (every 300 ms)
  std::atomic<uint64_t> guest_lost{0};  // picture packets lost for good (ResendBuffer gave up on them)
  std::shared_ptr<ResendBuffer> resend_buffer;  // guest: the picture packets' order and resends
  std::atomic<int64_t> rtt_cache_us{50'000};  // guest: the connection's RTT (SCTP), for ResendBuffer's wait
  int64_t rtt_read_us = 0;  // decode thread: when rtt_cache_us was last read
  std::atomic<uint32_t> line_rtt_us{0};  // both: the round trip of the host's pings (LineRtt; 0: not known yet)
  std::shared_ptr<PacketDropper> dropper;  // host, --drop-video
  std::shared_ptr<LineDelay> test_line;    // host, --line-delay / --line-kbps
  bool offer_hevc = false;                 // host: H.265 offered (the card's HEVC encoder opened)
  // host: that HEVC encoder, kept for the session (the review: a second open after the answer, minutes later, could
  // fail with no way back to H.264); closed when the answer takes H.264.
  std::optional<coop::video::H264Encoder> hevc_encoder;
  bool guest_can_hevc = false;             // guest: an HEVC decoder opened here before the answer
  std::atomic<bool> video_hevc{false};     // both: the picture is H.265 (host: the answer took it)
  std::shared_ptr<rtc::RtpPacketizationConfig> video_rtp;  // host: the picture's RTP settings
  std::shared_ptr<rtc::MediaHandler> video_chain;           // host: the handlers after the packetizer
  std::shared_ptr<Pacer> pacer;            // host, --pace-kbps
  std::shared_ptr<NackCounter> nack_counter;  // host, --rate-control
  uint32_t guest_drops = 0;  // times the picture queue was dropped (frames_mutex)
  int64_t keyframe_asked_us = 0;  // when the key frame was last asked for while frames_dropped (frames_mutex)
  std::atomic<bool> stop_decoding{false};
  uint32_t guest_received = 0, guest_decoded = 0, guest_no_channel = 0, guest_first = 0;
  std::mutex sound_mutex;
  std::condition_variable sound_cv;
  std::deque<std::pair<rtc::binary, uint32_t>> sound_queue;  // Opus packet, RTP timestamp
  coop::audio::OpusDecoder sound_decoder;
  coop::audio::Player speakers;
  std::atomic<uint32_t> guest_sound_frames{0};
  std::atomic<bool> sound_stop{false};
  std::thread sound_thread;
  int guest_dumped = 0;  // under frames_mutex
  std::thread decode_thread;

  // Host: the block the game reads the guest's pad from (src/input/network_pad_block.h).
  std::unique_ptr<coop::input::NetworkPadWriter> game_pad;
  if (options.host && options.game_pad) {
    game_pad = std::make_unique<coop::input::NetworkPadWriter>(options.slot);
    if (game_pad->taken()) {
      Say("GAMEPAD slot " + std::to_string(options.slot) +
          " is taken by another running add-on: start this one with another --slot");
      return 64;
    }
    Say(game_pad->ok() ? "GAMEPAD block ready (slot " + std::to_string(options.slot) + ", player " +
                             std::to_string(options.slot + 2) + ")"
                       : "GAMEPAD no block (CreateFileMapping failed)");
    if (!game_pad->ok()) game_pad.reset();
  }
  // Host: the block the game takes the guest's figure from and gives its writes back through
  // (src/input/network_figures_block.h); host_figure_thread sends the game's writes to the guest.
  std::unique_ptr<coop::input::NetworkFiguresWriter> game_figures;
  // One figures block per slot: the guest's own figures go to their player only.
  if (options.host && options.game_figures) {
    game_figures = std::make_unique<coop::input::NetworkFiguresWriter>(
        coop::input::kNetworkFiguresBlockNames[options.slot]);
    if (!game_figures->ok()) {
      Say("FIGURE no block (CreateFileMapping failed)");
      game_figures.reset();
    }
  }
  std::atomic<int> figure_puts{0}, figure_offs{0};  // host: counted in the callback, said by host_figure_thread
  std::atomic<int> figure_lists{0}, figure_list_count{0};  // host: the guest's lists (the same way)
  std::atomic<int> figure_datas{0};                        // host: the list's figures whose data came
  std::atomic<uint32_t> marks_came{0};                     // host: the game the guest's own lists came for, not said yet
  std::atomic<uint32_t> marks_game_asked{0};               // host: the game that asked for them; every new figure list needs them again
  std::vector<coop::input::NetworkFigureEntry> figure_list;  // host: all parts so far; only the control channel callback uses it
  std::jthread host_figure_thread;
  // Our report lines to the other side (peer_report.h), from here only.
  std::jthread report_thread([&](std::stop_token stop) {
    const auto send = [&](const std::string& line) {
      std::shared_ptr<rtc::DataChannel> channel;
      {
        std::lock_guard lock(mutex);
        channel = control;
      }
      if (!channel || !channel->isOpen()) return false;
      rtc::binary message(1 + line.size());
      message[0] = std::byte{coop::kReport};
      std::memcpy(message.data() + 1, line.data(), line.size());
      SendQuietly(channel, message);
      return true;
    };
    while (!stop.stop_requested()) {
      g_peer_report.Flush(send);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    g_peer_report.Flush(send);  // the end numbers
  });

  // The library's threads out of everything above before it goes. pc->close() only starts the end and returns: pictures,
  // messages and the state change that still came in then used mutexes and queues of a session that was gone already
  // (suspected cause of the guest's crash after the end, 3 of 5 sessions on 2026-12-21). Taking a callback off waits for
  // the one that runs. On every way out: the last thing declared goes first.
  const auto quiet = [&] {
    pc->resetCallbacks();  // no new tracks and channels
    std::vector<std::shared_ptr<rtc::Channel>> channels;
    std::vector<std::shared_ptr<rtc::Track>> tracks;
    {
      std::lock_guard lock(mutex);
      for (const auto& channel : {control, input, game_channel})
        if (channel) channels.push_back(channel);
      for (const auto& track : {video_track, audio_track})
        if (track) tracks.push_back(track);
    }
    // Not under the lock: a running callback may be waiting for it.
    for (const auto& channel : channels) channel->resetCallbacks();
    for (const auto& track : tracks) {
      track->setMediaHandler(nullptr);
      track->onFrame(nullptr);
      track->resetCallbacks();
    }
    if (resend_buffer) resend_buffer->Stop();
    // The host's handlers (its PLI counter): one that was running a moment ago is through by then.
    if (options.host && !tracks.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(30));
  };
  struct QuietAtTheEnd {
    const decltype(quiet)& stop;
    ~QuietAtTheEnd() { stop(); }
  } quiet_at_the_end{quiet};

  if (options.host) {
    if (options.video) {
      if (options.hevc) {
        // H.265 offered only when the card's HEVC encoder opens with these settings; it stays open for the session.
        coop::video::EncoderSettings probe_settings = options.encoder;
        probe_settings.hevc = true;
        std::string probe_error;
        hevc_encoder.emplace();
        offer_hevc = hevc_encoder->Open(probe_settings, &probe_error);
        if (!offer_hevc) hevc_encoder.reset();
      }
      video_track = pc->addTrack(coop::HostVideoDescription(offer_hevc));
      auto rtp = std::make_shared<rtc::RtpPacketizationConfig>(kVideoSsrc, "coop", kPayloadType,
                                                               rtc::H264RtpPacketizer::ClockRate);
      video_rtp = rtp;
      // The packetizer (H.264 or H.265) comes in front of this chain once the guest's answer says which.
      auto reporter = std::make_shared<rtc::RtcpSrReporter>(rtp);
      video_chain = reporter;
      auto* packetizer = reporter.get();
      std::shared_ptr<rtc::RtcpNackResponder> nack_responder;
      if (options.resend) {
        nack_responder = std::make_shared<rtc::RtcpNackResponder>();
        packetizer->addToChain(nack_responder);
      }
      auto pli = std::make_shared<rtc::PliHandler>([&] { ++keyframe_requests; });
      packetizer->addToChain(pli);
      if (options.rate_control) {
        nack_counter = std::make_shared<NackCounter>();
        packetizer->addToChain(nack_counter);
      }
      if (options.pace_kbps > 0) {
        // After the NACK responder (it keeps the packets as the packetizer made them), before the test handlers.
        pacer = std::make_shared<Pacer>(int64_t(options.pace_kbps) * 1000, int64_t(options.pace_burst_kb) * 1000);
        packetizer->addToChain(pacer);
        Say("PACE kbps=" + std::to_string(options.pace_kbps) + " burst=" + std::to_string(options.pace_burst_kb) +
            " kB (--pace-kbps)");
      }
      if (options.drop_video > 0) {
        dropper = std::make_shared<PacketDropper>(options.drop_video);
        packetizer->addToChain(dropper);
      }
      if (options.line_delay_ms > 0 || options.line_kbps > 0 || options.line_jitter_ms > 0) {
        // The handlers before it in the incoming chain's order (last added first); the packetizer and the dropper
        // take no incoming packets.
        std::vector<std::shared_ptr<rtc::MediaHandler>> before;
        if (nack_counter) before.push_back(nack_counter);
        before.push_back(pli);
        if (nack_responder) before.push_back(nack_responder);
        before.push_back(reporter);
        test_line = std::make_shared<LineDelay>(int64_t(options.line_delay_ms) * 500, int64_t(options.line_kbps) * 1000,
                                                int64_t(options.line_buffer_ms) * 1000,
                                                int64_t(options.line_jitter_ms) * 1000, std::move(before));
        packetizer->addToChain(test_line);
        Say("LINE round_trip=" + std::to_string(options.line_delay_ms) + " kbps=" + std::to_string(options.line_kbps) +
            " buffer=" + std::to_string(options.line_buffer_ms) + " jitter=" + std::to_string(options.line_jitter_ms) +
            " (--line-delay/--line-kbps/--line-jitter, picture track only)");
      }
    }
    if (options.audio) {
      audio_track = pc->addTrack(coop::HostAudioDescription());
      auto rtp = std::make_shared<rtc::RtpPacketizationConfig>(kAudioSsrc, "coop", kAudioPayloadType,
                                                               rtc::OpusRtpPacketizer::DefaultClockRate);
      auto packetizer = std::make_shared<rtc::OpusRtpPacketizer>(rtp);
      packetizer->addToChain(std::make_shared<rtc::RtcpSrReporter>(rtp));
      audio_track->setMediaHandler(packetizer);
    }
    control = pc->createDataChannel("control");
    if (options.me || game_link) {
      control->onOpen([&options, &own_game_told, weak = std::weak_ptr<rtc::DataChannel>(control)] {
        if (options.me) SendQuietly(weak.lock(), coop::WhoMessage(*options.me));
        if (options.game_link) {
          SendQuietly(weak.lock(), coop::net::OwnGameMessage(options.own_game));
          own_game_told = true;
        }
      });
    }
    if (!game_figures) {
      control->onMessage(
          [&](rtc::binary data) {
            if (data.size() == 1 && data[0] == std::byte{kQuit}) {  // two own copies: the friend closed theirs, or can't play it
              if (!connection_gone.exchange(true)) Say(own_ready ? "ENDED the friend left" : "ENDED no own copy at the friend's");
              return;
            }
            take_who(data);
          },
          [](rtc::string) {});
    } else {
      // The guest's figure straight into the game's block (a few memory writes, as the pad); nothing else here:
      // in a libdatachannel callback only queue-like work (README).
      control->onMessage(
          [&](rtc::binary data) {
            if (take_who(data)) return;
            if (IsFigureMessage(data, kFigurePut)) {
              game_figures->Put(reinterpret_cast<const uint8_t*>(data.data() + 1));
              ++figure_puts;
            } else if (data.size() == 1 && data[0] == std::byte{kFigureOff}) {
              game_figures->Put(nullptr);
              ++figure_offs;
            } else if (auto entries = ParseListMessage(data, kFigureList)) {
              figure_list = std::move(*entries);
              figure_datas = 0;
              game_figures->SetList(figure_list.data(), figure_list.size());
              figure_list_count = int(figure_list.size());
              ++figure_lists;
            } else if (const auto more = ParseListMessage(data, kFigureListMore)) {
              if (figure_list.size() + more->size() > coop::input::kGuestListAll) return;
              figure_list.insert(figure_list.end(), more->begin(), more->end());
              game_figures->SetList(figure_list.data(), figure_list.size());
              figure_list_count = int(figure_list.size());
              ++figure_lists;
            } else if (data.size() == 3 + coop::figures::kFigureSize && data[0] == std::byte{kFigureData}) {
              const size_t index = std::to_integer<size_t>(data[1]) | std::to_integer<size_t>(data[2]) << 8;
              if (index >= figure_list.size()) return;
              game_figures->SetData(index, reinterpret_cast<const uint8_t*>(data.data() + 3));
              ++figure_datas;
            } else if (uint32_t game = 0; const auto marks = coop::figures::ParseMarks(data, figure_list.size(), game)) {
              game_figures->SetMarks(game, *marks);
              marks_came = game;
            }
          },
          [](rtc::string) {});
      // The game's writes into the guest's figure go back to the guest from here, every 50 ms.
      host_figure_thread = std::jthread([&](std::stop_token stop) {
        coop::figures::FigureBytes written{};
        int puts_seen = 0, offs_seen = 0, lists_seen = 0;
        bool datas_said = false;
        bool ask_marks = false;
        const auto to_guest = [&](const rtc::binary& message) {
          std::shared_ptr<rtc::DataChannel> channel;
          {
            std::lock_guard lock(mutex);
            channel = control;
          }
          SendQuietly(channel, message);
        };
        const auto send_changes = [&] {
          coop::figures::NetworkMarkChange change;
          while (game_figures->TakeChange(&change)) to_guest(coop::figures::MarkChangeMessage(change));
        };
        const auto send_written = [&] {
          if (!game_figures->TakeWritten(written.data())) return;
          std::shared_ptr<rtc::DataChannel> channel;
          {
            std::lock_guard lock(mutex);
            channel = control;
          }
          SendQuietly(channel, FigureMessage(kFigureWritten, written.data()));
          Say("FIGURE SENT_WRITE");
        };
        while (!stop.stop_requested()) {
          if (const int n = figure_puts.load(); n != puts_seen) {
            puts_seen = n;
            Say("FIGURE ON");
          }
          if (const int n = figure_offs.load(); n != offs_seen) {
            offs_seen = n;
            Say("FIGURE OFF");
          }
          if (const int n = figure_lists.load(); n != lists_seen) {
            lists_seen = n;
            Say("FIGURE LIST " + std::to_string(figure_list_count.load()));
            ask_marks = true;
            datas_said = false;
          }
          if (const int n = figure_datas.load(); !datas_said && n > 0 && n >= figure_list_count.load()) {
            datas_said = true;
            Say("FIGURE DATA " + std::to_string(n));
          }
          // The guest's own favourites and last played ones: once the guest's list is here, so a guest without one isn't
          // asked. An older add-on leaves the question out and nothing comes.
          if (uint32_t game = 0; game_figures->TakeAsked(&game)) {
            marks_game_asked = game;
            ask_marks = true;
          }
          if (const uint32_t game = marks_game_asked; ask_marks && game && lists_seen > 0) {
            to_guest(coop::figures::MarksWantedMessage(game));
            ask_marks = false;
          }
          if (const uint32_t game = marks_came.exchange(0)) Say("FIGURE MARKS " + std::to_string(game));
          send_changes();
          // The guest's pick in the game's portal menu: the guest's add-on sends that figure (a 'G' as above);
          // -1 takes it off here at once.
          if (int32_t pick = 0; game_figures->TakePick(&pick)) {
            if (pick < 0) {
              game_figures->Put(nullptr);
              Say("FIGURE PICK OFF");
            } else {
              std::shared_ptr<rtc::DataChannel> channel;
              {
                std::lock_guard lock(mutex);
                channel = control;
              }
              SendQuietly(channel, PickMessage(pick));
              Say("FIGURE PICK " + std::to_string(pick));
            }
          }
          send_written();
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        send_written();  // a write the game made just before the end
        send_changes();
      });
    }
    rtc::DataChannelInit init;
    init.reliability.unordered = true;
    init.reliability.maxRetransmits = 0;
    if (game_link) {
      std::lock_guard lock(mutex);
      game_channel = pc->createDataChannel("game", init);
      game_channel->onMessage([open = game_link](rtc::binary data) { open->OnPacket(data.data(), data.size()); }, [](rtc::string) {});
    }
    input = pc->createDataChannel("input", init);
    input->onOpen(report_open);
    input->onMessage(
        [&](rtc::binary data) {
          const int64_t now = NowUs();
          Ping ping;
          FrameShown shown;
          SoundHeard heard;
          PadMessage pad;
          std::lock_guard lock(mutex);
          if (Unpack(data, pad) && pad.kind == kPad) {
            Keep(pad_latencies, (now - pad.sent_us) / 1000.0);
            ++pad_got;
            if (!(pad.state == pad_last)) ++pad_changes;
            pad_last = pad.state;
            // Into the game's network pad: a few plain memory writes, nothing that waits (in a
            // libdatachannel callback only queue-like work, see README).
            if (game_pad) game_pad->Write(pad.state, true);
          } else if (Unpack(data, heard) && heard.kind == kSoundHeard) {
            const auto it = audio_sent_us.find(heard.seq);
            if (it != audio_sent_us.end()) Keep(audio_latencies, (now - it->second) / 1000.0);
          } else if (Unpack(data, ping) && ping.kind == kPing) {
            Keep(rtts, (now - ping.sent_us) / 1000.0);
            const uint32_t rtt = uint32_t(std::clamp<int64_t>(now - ping.sent_us, 1, 10'000'000)), old = line_rtt_us;
            line_rtt_us = old == 0 ? rtt : uint32_t((uint64_t(old) * 15 + rtt + 8) / 16);
          } else if (UnpackGrown(data, shown, offsetof(FrameShown, first_us)) && shown.kind == kFrameShown) {
            first_shown = std::min(first_shown, shown.frame);
            const auto it = frame_sent_us.find(shown.frame);
            if (it != frame_sent_us.end()) Keep(latencies, (now - it->second) / 1000.0);
            Keep(decodes, shown.decode_us / 1000.0);
            const auto sent = frame_out_us.find(shown.frame);
            if (sent != frame_out_us.end() && shown.received_us > 0) {
              if (rate_control) {
                const int64_t arrived = shown.first_us > 0 ? shown.first_us : shown.received_us;
                rate_control->Shown(shown.frame, arrived - sent->second, now);
              }
              transits.push_back((shown.received_us - sent->second) / 1000.0);
              queues.push_back((shown.decode_start_us - shown.received_us) / 1000.0);
            }
          }
        },
        [](rtc::string) {});

    if (!help.WaitForCode(gathered_all, [&] { return options.play && AskedToEnd(true); })) {
      Say("ENDED by the launcher");
      return 0;
    }
    const auto offer = pc->localDescription();
    if (!offer) {
      Say("ERROR no local description");
      return 1;
    }
    Say("JOIN " + coop::EncodeCode(coop::CodeKind::kJoin, help.Improve(std::string(*offer))));

    std::string line;
    std::optional<std::string> answer;
    while (!answer && ReadLine(line)) {
      answer = coop::DecodeCode(coop::CodeKind::kReply, line);
      if (!answer) {
        Say(coop::IsNewerCode(line) ? "ERROR that code is from a newer co-op add-on: both players need the same version"
                                    : "ERROR that is not a reply code");
      }
    }
    if (!answer) return 1;
    code_read = Clock::now();
    pc->setRemoteDescription(rtc::Description(*answer, rtc::Description::Type::Answer));
    help.Begin(*answer);
    if (video_track) {
      video_hevc = offer_hevc && coop::AnswerTakesH265(*answer);
      if (!video_hevc) hevc_encoder.reset();  // H.264: the card's HEVC session isn't held for nothing
      video_rtp->payloadType = uint8_t(video_hevc ? coop::kVideoPayloadTypeH265 : coop::kVideoPayloadType);
      std::shared_ptr<rtc::MediaHandler> packetizer;
      if (video_hevc) {
        packetizer = std::make_shared<rtc::H265RtpPacketizer>(rtc::NalUnit::Separator::StartSequence, video_rtp);
      } else {
        packetizer = std::make_shared<rtc::H264RtpPacketizer>(rtc::NalUnit::Separator::StartSequence, video_rtp);
      }
      packetizer->addToChain(video_chain);
      video_track->setMediaHandler(packetizer);
      Say(std::string("CODEC ") + (video_hevc ? "H.265" : "H.264") +
          (video_hevc ? "" : offer_hevc ? " (the guest has no HEVC decoder, or --no-hevc)"
                           : options.hevc ? " (no HEVC encoder here)" : " (--no-hevc)"));
    }

    {
      auto open = opened.get_future();
      const auto until = Clock::now() + std::chrono::seconds(60);
      while (open.wait_for(std::chrono::milliseconds(100)) != std::future_status::ready) {
        if (options.play && AskedToEnd(true)) {
          connection_gone = true;  // one ENDED line
          Say("ENDED by the launcher");
          return 0;
        }
        if (Clock::now() < until) continue;
        help.Failed();
        Say("ERROR no connection within 60 s");
        return 2;
      }
    }

    coop::video::H264Encoder h264_encoder;
    coop::video::H264Encoder& h264 = hevc_encoder ? *hevc_encoder : h264_encoder;  // H.265: the one opened for the offer
    coop::video::EncoderSettings encoder_settings = options.encoder;
    encoder_settings.hevc = video_hevc;  // the answer's codec
    if (options.video) {
      std::string error;
      if (!hevc_encoder && !h264.Open(encoder_settings, &error)) {
        Say("ERROR " + error);
        return 3;
      }
      Say("ENCODER " + h264.name());
      {
        const auto& e = encoder_settings;
        const std::string refused = h264.refused();
        Say(std::string("TUNING codec=") + (e.hevc ? "hevc" : "h264") + " profile=" + std::to_string(e.profile) +
            " vbv_frames=" + std::to_string(e.vbv_frames) +
            " qvs=" + std::to_string(e.quality_vs_speed) + " min_qp=" + std::to_string(e.min_qp) +
            " refused=" + (refused.empty() ? std::string("none") : refused));
      }
    }
    // The rate controller (--no-rate-control turns it off): made before the connection check, which then already
    // finds the line's rate; the game's picture starts at it instead of losing packets on a slower line first.
    int target_kbps = options.encoder.bitrate_kbps;
    int rate_changes = 0, rate_min = target_kbps;
    double rate_sum = 0.0;
    uint64_t rate_turns = 0;
    const auto rate_start = Clock::now();
    if (options.rate_control && options.video) {
      coop::RateController::Config rc_config;
      rc_config.max_kbps = options.encoder.bitrate_kbps;
      // An eighth, but of 8 Mbit/s at most: a host who allows 40 can still fall to 1 on a bad line, not only to 5.
      rc_config.min_kbps = std::max(500, std::min(options.encoder.bitrate_kbps, 8000) / 8);
      std::lock_guard lock(mutex);
      rate_control.emplace(rc_config);
    }
    // Once per frame turn (check and frame loop): the controller's decision, the encoder's rate, a RATE cut line.
    const auto tick_rate_control = [&] {
      if (!rate_control) return;
      bool changed = false;
      int want = target_kbps;
      {
        std::lock_guard lock(mutex);
        if (nack_counter) rate_control->Packets(nack_counter->sent.load(), nack_counter->nacked.load());
        changed = rate_control->Tick(NowUs());
        want = rate_control->target_kbps();
      }
      if (changed && want != target_kbps && h264.SetBitrate(want)) {
        if (want < target_kbps && !options.rate_log) {
          char cut_line[200];
          {
            std::lock_guard lock(mutex);
            std::snprintf(cut_line, sizeof cut_line,
                          "RATE cut t=%.1f target=%d from=%d queue=%.1f frame_loss=%.3f packet_loss=%.3f "
                          "arrived_kbps=%.0f %s",
                          std::chrono::duration<double>(Clock::now() - rate_start).count(), want, target_kbps,
                          rate_control->queue_ms(), rate_control->frame_loss(), rate_control->packet_loss(),
                          rate_control->recv_kbps(), rate_control->action());
          }
          Say(cut_line);
        }
        target_kbps = want;
        ++rate_changes;
        rate_min = std::min(rate_min, want);
      }
      rate_sum += target_kbps;
      ++rate_turns;
    };

    // A planned end: kQuit first, and a moment for it to leave (at most about 0.35 s) before the channel closes.
    // connection_gone: our own close adds no "ENDED connection closed" (it came after "ENDED the game's window closed",
    // and the launcher keeps the last ENDED line: a planned end looked like a drop).
    auto say_goodbye = [&] {
      connection_gone = true;
      if (!control || !control->isOpen()) return;
      try {
        control->send(rtc::binary{std::byte{kQuit}});
        for (int i = 0; i < 30 && control->bufferedAmount() > 0; ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      } catch (const std::exception&) {
        // The channel went away meanwhile: then the guest sees the drop, which is what happened.
      }
    };
    // The connection check (plan step 2): before the game's window is taken, a few seconds of the test picture at the
    // play size and rate, a ping with each frame. The game's frames then go on from this frame number.
    uint32_t check_frames = 0;
    size_t after_check_shown = SIZE_MAX;  // the latencies' index when the check ended (SIZE_MAX: no check)
    uint64_t after_check_dropped = 0;     // the test line's dropped packets then
    if ((options.play || options.check_given) && options.video && options.check_seconds > 0) {
      bool asked_to_end = false;  // the launcher's "END" has to be seen soon here too, or it ends this program by force
      for (int i = 0; i < 50 && !(video_track && video_track->isOpen()) && !connection_gone && !asked_to_end; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        asked_to_end = options.play && AskedToEnd(true);
      }
      size_t rtt_from = 0, shown_from = 0;
      uint64_t check_shown_from = 0;  // the controller's shown bytes when the check began
      const auto check_start = Clock::now();
      {
        std::lock_guard lock(mutex);
        rtt_from = rtts.size();
        shown_from = latencies.size();
        if (rate_control) check_shown_from = rate_control->shown_bytes();
      }
      const int rate = options.encoder.fps;
      const auto period = std::chrono::microseconds(1'000'000 / rate);
      const auto until = Clock::now() + std::chrono::seconds(options.check_seconds);
      std::vector<uint8_t> picture;
      std::vector<coop::video::EncodedFrame> encoded;
      uint64_t check_bytes = 0;
      std::vector<uint32_t> check_frame_bytes;  // per check frame: its bytes (the start rate's sent side)
      int64_t check_last_send_us = 0;
      std::string error;
      for (auto next = Clock::now(); next < until && !connection_gone && !asked_to_end; next += period) {
        std::this_thread::sleep_until(next);
        if (options.play && check_frames % 6 == 5 && AskedToEnd(true)) {
          asked_to_end = true;
          break;
        }
        SendQuietly(input, Pack(Ping{kPing, check_frames, NowUs()}));
        if (video_track && video_track->isOpen()) {
          // The guest's key frame requests in the check too: the HEVC decoder shows nothing after a damaged key frame
          // until the next one (a 4 Mbit/s line: 0 of 181 check frames shown, 2026-12-14; H.264 showed them damaged).
          if (keyframe_requests.exchange(0) > 0) h264.ForceKeyFrame();
          coop::video::FillTestPattern(options.encoder.width, options.encoder.height, check_frames, picture);
          {
            std::lock_guard lock(mutex);
            Remember(frame_sent_us, check_frames, NowUs());
          }
          if (!h264.Encode(picture.data(), int64_t(check_frames) * 10'000'000 / rate, encoded, &error)) break;
          for (const auto& f : encoded) {
            const uint32_t frame = uint32_t((f.time_100ns * rate + 5'000'000) / 10'000'000);
            check_bytes += f.data.size();
            if (frame < 100'000) {
              if (check_frame_bytes.size() <= frame) check_frame_bytes.resize(size_t(frame) + 1, 0);
              check_frame_bytes[frame] += uint32_t(f.data.size());
            }
            {
              std::lock_guard lock(mutex);
              const int64_t now = NowUs();
              Remember(frame_out_us, frame, now);
              check_last_send_us = now;
              if (rate_control) rate_control->Sent(frame, uint32_t(f.data.size()), now, f.key_frame);
            }
            SendFrameQuietly(video_track, f.data, frame * (90000u / uint32_t(rate)));
          }
        }
        tick_rate_control();
        ++check_frames;
      }
      if (asked_to_end) {
        say_goodbye();
        Say("ENDED by the launcher");
        return 0;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(300));  // the last answers
      std::vector<double> check_rtts, check_latencies;
      uint32_t from_frame = 0;
      {
        std::lock_guard lock(mutex);
        check_rtts.assign(rtts.begin() + ptrdiff_t(rtt_from), rtts.end());
        check_latencies.assign(latencies.begin() + ptrdiff_t(shown_from), latencies.end());
        from_frame = first_shown == UINT32_MAX ? 0 : std::min(first_shown, check_frames);
        after_check_shown = latencies.size();
      }
      if (test_line) after_check_dropped = test_line->dropped.load();
      // From the first frame the guest showed: the ones before came while its picture was being set up.
      const uint32_t expected = check_frames - from_frame;
      const double rtt = Median(check_rtts), latency = Median(check_latencies);
      const bool slow = expected == 0 || check_latencies.size() * 10 < size_t(expected) * 9 || latency > 150.0;
      char buf[256];
      std::snprintf(buf, sizeof buf, "CHECK rtt=%.0f shown=%zu/%u latency=%.0f kbps=%llu -> %s", rtt,
                    check_latencies.size(), expected, latency,
                    (unsigned long long)(check_bytes * 8 / 1000 / uint64_t(options.check_seconds)),
                    slow ? "slow" : "ok");
      Say(buf);
      if (!error.empty()) Say("ERROR check: " + error);
      // The check's test picture can't go below 3-4 Mbit/s at 1080p60 (Baseline 4, High 3) whatever the target, so
      // where the line lost a real part of it, the controller's target says little (down to the minimum on a 3 Mbit/s
      // line, or still too high when the cuts came late): the game's picture starts at 85 % of what arrived. Sent and
      // arrived count from
      // the first frame the guest showed (those before came while its picture was set up), over the send span from
      // it. A line that carried the check (a cut from a key frame's delay, say) keeps the controller's own target.
      if (rate_control && rate_changes > 0) {
        double arrived_kbps = 0.0, sent_kbps = 0.0;
        int start_kbps = target_kbps;
        {
          std::lock_guard lock(mutex);
          const auto first = frame_out_us.find(from_frame);
          if (first != frame_out_us.end() && check_last_send_us > first->second) {
            uint64_t sent_bytes = 0;
            for (size_t i = from_frame; i < check_frame_bytes.size(); ++i) sent_bytes += check_frame_bytes[i];
            const double secs = double(check_last_send_us - first->second) / 1e6 + 1.0 / rate;
            arrived_kbps = double(rate_control->shown_bytes() - check_shown_from) * 8.0 / 1000.0 / secs;
            sent_kbps = double(sent_bytes) * 8.0 / 1000.0 / secs;
            if (arrived_kbps < 0.9 * sent_kbps) {
              rate_control->StartAt(0.85 * arrived_kbps, NowUs());
              start_kbps = rate_control->target_kbps();
            }
          }
        }
        if (start_kbps != target_kbps && h264.SetBitrate(start_kbps)) target_kbps = start_kbps;
        char start_line[160];
        std::snprintf(start_line, sizeof start_line, "RATE start=%d (arrived %.0f of %.0f kbit/s sent in the check%s)",
                      target_kbps, arrived_kbps, sent_kbps,
                      arrived_kbps < 0.9 * sent_kbps ? ": 85 % of it" : ", kept");
        Say(start_line);
      }
      if (rate_control && private_network && !options.kbps_given && !slow && !check_rtts.empty() &&
          rtt < kLocalNetworkPingMs) {
        {
          std::lock_guard lock(mutex);
          rate_control->RaiseMax(kLocalNetworkKbps);
        }
        Say("RATE local network: up to " + std::to_string(kLocalNetworkKbps) + " kbit/s");
      }
    }
    auto capture_now = std::make_unique<coop::video::WindowCapture>();  // a new one after a failed picture (reopen_video)
#ifndef COOP_PLAY
    std::unique_ptr<RawRecorder> recorder;
    if (!options.record.empty()) recorder = std::make_unique<RawRecorder>(options.record, options.record_frames);
#endif
#ifndef COOP_PLAY
    bool share_stopped = false;  // --share-stop-at
    bool encoder_failed = false;  // --encoder-fail-at
#endif
    void* captured_window = nullptr;  // the game's window: with --seconds=0 the run ends with it
    const auto start_capture = [&](std::string* error) {
      capture_now->SetMinUpdateInterval(options.capture_interval_us);
      capture_now->SetWindowsOnly(options.capture_windows);
      capture_now->SetStreamFps(options.encoder.fps);
      return capture_now->Start(captured_window, h264.device(), error);
    };
    // A picture failed (the card's driver was reset, or its encoder gave up): the encoder and the capture again, on a new
    // device. Until 2026-12-22 the first failed picture ended the session. H.264 goes on with Windows' software encoder
    // when the card's fails again within half a minute; H.265 has none. Four in half a minute: it won't get better.
    int video_restarts = 0;
    auto last_restart = Clock::now();
    const auto reopen_video = [&](std::string* error) {
      const auto now = Clock::now();
      if (now - last_restart > std::chrono::seconds(30)) video_restarts = 0;
      last_restart = now;
      if (++video_restarts > 3) return false;
      Say("RESTART video: " + *error);
      if (!options.capture.empty()) capture_now->Stop();
      encoder_settings.bitrate_kbps = target_kbps;
      if (video_restarts > 1 && !encoder_settings.hevc) encoder_settings.hardware = false;
      // Right after a driver reset there may be no device for a moment.
      for (int tries = 0; tries < 8 && !connection_gone; ++tries) {
        if (tries) std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (!h264.Open(encoder_settings, error)) continue;
        if (!options.capture.empty()) {
          if (!coop::video::WindowAlive(captured_window)) return true;  // the loop ends with the game
          if (!h264.device()) {
            *error = "no graphics card to convert the picture on";
            continue;
          }
          capture_now = std::make_unique<coop::video::WindowCapture>();
          if (!start_capture(error)) continue;
        }
        Say("ENCODER " + h264.name());
        h264.ForceKeyFrame();
        return true;
      }
      return false;
    };
    if (options.video && !options.capture.empty()) {
      void* window = coop::video::FindWindowByTitle(options.capture);
      // Playing: the game may still be starting (Core of Light starts both together): up to --window-wait (2 minutes).
      if (!window && options.play) {
        Say("WAITING for the game's window");
        for (int tries = 0; tries < options.window_wait_s * 10 && !window; ++tries) {
          std::this_thread::sleep_for(std::chrono::milliseconds(100));  // the launcher's "END" has to be seen soon
          if (tries % 5 == 4) window = coop::video::FindWindowByTitle(options.capture);
          // Kicked in the lobby, before the game started; or Core of Light is gone, and nobody will start one.
          if (AskedToEnd(true)) {
            say_goodbye();
            Say("ENDED by the launcher");
            return 0;
          }
        }
      }
      captured_window = window;
      std::string error;
      if (!window) {
        Say("ERROR no window with \"" + options.capture + "\" in its title");
        return 3;
      }
      if (!h264.device()) {
        Say("ERROR no graphics card that can convert the game's picture");
        return 3;
      }
      if (!start_capture(&error)) {
        Say("ERROR " + error);
        return 3;
      }
      Say("CAPTURE " + options.capture);
    }

    // Sound: 10 ms frames, Opus, each sent as soon as it is complete.
    coop::audio::OpusEncoder opus;
    coop::audio::ProcessLoopback loopback;
    std::thread tone;
    std::atomic<bool> audio_stop{false};
    std::vector<int16_t> audio_pending;
    uint32_t audio_seq = 0;
    uint64_t audio_bytes = 0;
    std::mutex audio_mutex;
    const auto send_sound = [&](const int16_t* samples, int frames) {
      std::lock_guard alock(audio_mutex);
      audio_pending.insert(audio_pending.end(), samples, samples + size_t(frames) * coop::audio::kChannels);
      const size_t frame_len = size_t(coop::audio::kFrameSamples) * coop::audio::kChannels;
      std::vector<uint8_t> packet;
      while (audio_pending.size() >= frame_len) {
        if (audio_track && audio_track->isOpen() && opus.Encode(audio_pending.data(), packet)) {
          {
            std::lock_guard lock(mutex);
            Remember(audio_sent_us, audio_seq, NowUs());
          }
          audio_bytes += packet.size();
          SendFrameQuietly(audio_track, packet, audio_seq * uint32_t(coop::audio::kFrameSamples));
          ++audio_seq;
        }
        audio_pending.erase(audio_pending.begin(), audio_pending.begin() + ptrdiff_t(frame_len));
      }
    };
    if (options.audio) {
      std::string error;
      if (!opus.Open(128000, &error)) {
        Say("ERROR " + error);
        return 3;
      }
      const uint32_t pid = options.capture.rfind("exe:", 0) == 0 ? coop::audio::FindProcess(options.capture.substr(4)) : 0;
      if (pid) {
        if (!loopback.Start(pid, send_sound, &error)) {
          Say("ERROR " + error);
          return 3;
        }
        Say("SOUND process " + std::to_string(pid));
      } else {
        tone = std::thread([&] {
          std::vector<int16_t> frame;
          auto next = Clock::now();
          for (uint64_t i = 0; !audio_stop; ++i) {
            coop::audio::FillTone(i, frame);
            send_sound(frame.data(), coop::audio::kFrameSamples);
            next += std::chrono::milliseconds(10);
            std::this_thread::sleep_until(next);
          }
        });
        Say("SOUND test tone");
      }
    }

    // Frames at the picture rate (with --video), a ping with every frame; without video 50 pings/s.
    const int rate = options.video ? options.encoder.fps : 50;
    const auto period = std::chrono::microseconds(1'000'000 / rate);
    // The frame loop first among the add-on's own threads too (the network threads stay at the process's level).
    if (options.raise_priority) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    const auto start = Clock::now();
    const auto end = start + std::chrono::seconds(options.seconds);
    std::vector<uint8_t> picture;
    std::vector<coop::video::EncodedFrame> encoded;
    std::vector<double> encodes;
    std::vector<double> ticks_late;  // ms the frame tick woke after its time (grows while the loop falls behind)
    // The LOOP line: each stage's longest time in one turn, ms, and the turns over 50 ms.
    double ping_max = 0, picture_max = 0, lock_max = 0, encode_max = 0, send_max = 0;
    int slow_turns = 0;
    GapWatch sent_gap("sent");
    const auto ms_since = [](Clock::time_point t) {
      return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
    };
    uint64_t bytes = 0;
    int keyframes = 0;
    uint32_t seq = check_frames;  // after the connection check's frames (their numbers and times come first)
    size_t frames_out = 0;
    const bool until_gone = options.seconds == 0;
    // With --capture the loop follows the window's frames (2026-12-14): it waits for the next one (up to a frame's
    // time) and puts its next turn 7/8 of a frame after it took one. A frame that comes up to 2 ms early waits for
    // that turn, a late one is waited for; a window faster than --fps is taken at most every 7/8 frame. The fixed
    // 60 Hz tick lost 17-22 % of a 60 FPS window's frames (two between two ticks: one replaced). From the take, not
    // the frame's arrival: at --fps=30 the frame taken is often an older one, and turns set from its arrival came too
    // close (46 frames a second went out).
    Clock::time_point taken_at{};
    bool took = false;
    auto second_start = start;  // --rate-log, --kbps-at
    uint64_t second_bytes = 0;
    bool kbps_at_done = false;
    // The log's HOST line, every 5 s with --capture: the frames the game's window gave, those a newer one replaced and
    // those sent, per second, and the longest encode and send call. The guest's STATS line says what came of them.
    auto part_start = start;
    uint64_t part_arrived = 0, part_replaced = 0, part_bytes = 0;
    size_t part_frames = 0;
    double part_encode_max = 0, part_send_max = 0;
    int said_x = -1, said_y = -1, said_w = -1, said_h = -1;  // the HOST picture line
    for (auto next = start; until_gone || next < end; next += period) {
      if (until_gone && (connection_gone || (captured_window && !coop::video::WindowAlive(captured_window)))) {
        if (!connection_gone) Say("ENDED the game's window closed");
        break;
      }
      if (options.play && seq % 15 == 0 && AskedToEnd(options.game_link.has_value())) {
        Say("ENDED by the launcher");
        break;
      }
      // An add-on from before own copies never answers: the friend would sit there without a game.
      if (options.play && options.game_link && !own_ready && Clock::now() - start > std::chrono::seconds(12)) {
        Say("ERROR both play their own copy of " + options.own_game + ": the friend's co-op add-on doesn't answer, both players need the same version");
        Say("ENDED no own copy at the friend's");
        break;
      }
      std::this_thread::sleep_until(next);
      ticks_late.push_back(std::chrono::duration<double, std::milli>(Clock::now() - next).count());
      const auto turn_start = Clock::now();
      SendQuietly(input, Pack(Ping{kPing, seq, NowUs()}));
      if (seq % 30 == 0 && line_rtt_us > 0) SendQuietly(input, Pack(LineRtt{kLineRtt, line_rtt_us}));
      ping_max = std::max(ping_max, ms_since(turn_start));
      if (options.video && video_track->isOpen()) {
        if (keyframe_requests.exchange(0) > 0) h264.ForceKeyFrame();
        std::string error;
        bool ok = true;
        if (!options.capture.empty()) {
          // The newest window frame, if one came since the last tick; its arrival is the capture time.
          int cx = 0, cy = 0, cw = 0, ch = 0;
          int64_t arrived = 0;
          capture_now->WaitFresh(NowUs() + period.count());
          const auto take_start = Clock::now();
          ID3D11Texture2D* frame_texture = capture_now->TakeNewest(&cx, &cy, &cw, &ch, &arrived);
          picture_max = std::max(picture_max, ms_since(take_start));
          encoded.clear();
          // Which part of the window goes out, once and when it changes.
          if (frame_texture && (cx != said_x || cy != said_y || cw != said_w || ch != said_h)) {
            D3D11_TEXTURE2D_DESC whole{};
            frame_texture->GetDesc(&whole);
            char text[120];
            std::snprintf(text, sizeof text, "HOST picture %d,%d %dx%d of %ux%u source=%s", cx, cy, cw, ch, whole.Width,
                          whole.Height, capture_now->FromGame() ? "game" : "windows");
            LogLine(text);
            said_x = cx, said_y = cy, said_w = cw, said_h = ch;
          }
          if (frame_texture) {
            const auto lock_start = Clock::now();
            {
              std::lock_guard lock(mutex);
              Remember(frame_sent_us, seq, arrived);
            }
            lock_max = std::max(lock_max, ms_since(lock_start));
#ifndef COOP_PLAY
            if (recorder) recorder->Write(h264.device(), frame_texture, cx, cy, cw, ch);
#endif
            const auto encode_start = Clock::now();
            ok = h264.EncodeTexture(frame_texture, cx, cy, cw, ch, int64_t(seq) * 10'000'000 / rate, encoded, &error);
            encode_max = std::max(encode_max, ms_since(encode_start));
            part_encode_max = std::max(part_encode_max, ms_since(encode_start));
            frame_texture->Release();
            taken_at = take_start;
            took = true;
          }
        } else {
          const auto fill_start = Clock::now();
          coop::video::FillTestPattern(options.encoder.width, options.encoder.height, seq, picture);
          picture_max = std::max(picture_max, ms_since(fill_start));
          const auto lock_start = Clock::now();
          {
            std::lock_guard lock(mutex);
            Remember(frame_sent_us, seq, NowUs());
          }
          lock_max = std::max(lock_max, ms_since(lock_start));
          const auto encode_start = Clock::now();
          ok = h264.Encode(picture.data(), int64_t(seq) * 10'000'000 / rate, encoded, &error);
          encode_max = std::max(encode_max, ms_since(encode_start));
        }
#ifndef COOP_PLAY
        if (!encoder_failed && options.encoder_fail_at_s >= 0 &&
            Clock::now() - start >= std::chrono::seconds(options.encoder_fail_at_s)) {
          encoder_failed = true;
          ok = false;
          error = "encoder ProcessInput failed (0x887A0005)";
        }
#endif
        if (!ok) {
          encoded.clear();
          if (!reopen_video(&error)) {
            Say("ERROR video: " + error);
            break;
          }
          part_arrived = part_replaced = 0;  // the new capture counts from 0
        }
        for (const auto& f : encoded) {
          // The frame it belongs to, from its time: a pipelining encoder hands it out a call later.
          const uint32_t frame = uint32_t((f.time_100ns * rate + 5'000'000) / 10'000'000);
          int64_t frame_captured = 0;
          {
            std::lock_guard lock(mutex);
            const auto it = frame_sent_us.find(frame);
            if (it != frame_sent_us.end()) frame_captured = it->second;
          }
          if (frame_captured) encodes.push_back((NowUs() - frame_captured) / 1000.0);
          keyframes += f.key_frame ? 1 : 0;
          bytes += f.data.size();
          if (frames_out < 120 && !options.dump.empty()) {
            // The first frames as the encoder made them (Annex B), for test/h264_sps.py.
            if (FILE* out = std::fopen(options.dump.c_str(), frames_out == 0 ? "wb" : "ab")) {
              std::fwrite(f.data.data(), 1, f.data.size(), out);
              std::fclose(out);
            }
          }
          ++frames_out;
          // The RTP timestamp carries the frame number: 90 kHz / rate per frame.
          {
            std::lock_guard lock(mutex);
            const int64_t now = NowUs();
            Remember(frame_out_us, frame, now);
            if (rate_control) rate_control->Sent(frame, uint32_t(f.data.size()), now, f.key_frame);
            if (frame_captured) Keep(sends, (now - frame_captured) / 1000.0);
          }
          const auto send_start = Clock::now();
          SendFrameQuietly(video_track, f.data, frame * (90000u / uint32_t(rate)));
          sent_gap.Mark(NowUs());
          send_max = std::max(send_max, ms_since(send_start));
          part_send_max = std::max(part_send_max, ms_since(send_start));
        }
      }
      if (ms_since(turn_start) > 50.0) ++slow_turns;
      ++seq;
      if (options.video && Clock::now() - second_start >= std::chrono::seconds(1)) {
        const double secs = std::chrono::duration<double>(Clock::now() - second_start).count();
        if (options.rate_log) {
          char rate_line[160];
          int used = std::snprintf(rate_line, sizeof rate_line, "RATE t=%.0f sent_kbps=%.0f target=%d",
                                   std::chrono::duration<double>(Clock::now() - start).count(),
                                   double(bytes - second_bytes) * 8 / 1000 / secs, target_kbps);
          if (rate_control && used > 0 && used < int(sizeof rate_line)) {
            std::lock_guard lock(mutex);
            std::snprintf(rate_line + used, sizeof rate_line - used,
                          " queue=%.1f frame_loss=%.3f packet_loss=%.3f arrived_kbps=%.0f %s", rate_control->queue_ms(),
                          rate_control->frame_loss(), rate_control->packet_loss(), rate_control->recv_kbps(),
                          rate_control->action());
          }
          Say(rate_line);
        }
        second_start = Clock::now();
        second_bytes = bytes;
      }
      if (!options.capture.empty() && Clock::now() - part_start >= std::chrono::seconds(5)) {
        const double secs = std::chrono::duration<double>(Clock::now() - part_start).count();
        uint64_t arrived = 0, replaced = 0;
        int64_t callback_max_us = 0;
        capture_now->Counts(&arrived, &replaced, &callback_max_us);
        char part[240];
        std::snprintf(part, sizeof part,
                      "HOST window=%.1f replaced=%.1f sent=%.1f fps kbps=%.0f target=%d encode_max=%.1f send_max=%.1f "
                      "source=%s",
                      double(arrived - part_arrived) / secs, double(replaced - part_replaced) / secs,
                      double(frames_out - part_frames) / secs, double(bytes - part_bytes) * 8 / 1000 / secs, target_kbps,
                      part_encode_max, part_send_max, capture_now->FromGame() ? "game" : "windows");
        LogLine(part);
        if (live_due()) {
          char live[200];
          std::lock_guard lock(mutex);
          std::snprintf(live, sizeof live, "LIVE fps=%.0f kbps=%.0f target=%d encode_max=%.1f", double(frames_out - part_frames) / secs,
                        double(bytes - part_bytes) * 8 / 1000 / secs, target_kbps, part_encode_max);
          std::string line = live;
          if (rate_control) {
            std::snprintf(live, sizeof live, " queue=%.1f jitter=%.1f frame_loss=%.3f packet_loss=%.3f arrived_kbps=%.0f",
                          rate_control->queue_ms(), rate_control->jitter_ms(), rate_control->frame_loss(),
                          rate_control->packet_loss(), rate_control->recv_kbps());
            line += live;
          }
          Say(line);
        }
        if (const std::string problem = capture_now->GameProblem(); !problem.empty()) {
          LogLine("the game's own pictures can't be used: " + problem);
        }
        part_start = Clock::now();
        part_arrived = arrived;
        part_replaced = replaced;
        part_bytes = bytes;
        part_frames = frames_out;
        part_encode_max = part_send_max = 0;
      }
#ifndef COOP_PLAY
      if (!share_stopped && options.share_stop_at_s >= 0 &&
          Clock::now() - start >= std::chrono::seconds(options.share_stop_at_s)) {
        share_stopped = true;
        capture_now->StopGamePictures();
        LogLine("--share-stop-at: the game's own pictures end here");
      }
#endif
      tick_rate_control();
      if (!kbps_at_done && options.kbps_at_s >= 0 && Clock::now() - start >= std::chrono::seconds(options.kbps_at_s)) {
        kbps_at_done = true;
        const bool set = h264.SetBitrate(options.kbps_at);
        if (set) target_kbps = options.kbps_at;
        Say("BITRATE kbps=" + std::to_string(options.kbps_at) + (set ? " (set)" : " (refused)"));
      }
      if (took) {
        // The next turn 7/8 of a frame after this take (the loop's += period comes on top).
        next = taken_at + period * 7 / 8 - period;
        took = false;
      }
    }
    // The run's real length (with --seconds=0 not known in advance), for the rates below.
    const uint64_t ran_seconds = std::max<uint64_t>(
        1, uint64_t(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - start).count()));
    audio_stop = true;
    if (tone.joinable()) tone.join();
    loopback.Stop();
    // The last answers, for the numbers below. Not half a second for a player: Core of Light waits 0.8 s for the end.
    std::this_thread::sleep_for(std::chrono::milliseconds(options.play ? 50 : 500));

    std::unique_lock lock(mutex);
    char buf[480];
    if (options.audio) {
      std::snprintf(buf, sizeof buf, "AUDIO frames=%u heard=%zu kbps=%llu latency_median=%.2f latency_p95=%.2f latency_max=%.2f",
                    audio_seq, audio_latencies.size(),
                    static_cast<unsigned long long>(audio_bytes * 8 / 1000 / ran_seconds),
                    Median(audio_latencies), Percentile(audio_latencies, 95),
                    audio_latencies.empty() ? 0.0 : *std::max_element(audio_latencies.begin(), audio_latencies.end()));
      Say(buf);
    }
    if (pad_got > 0) {
      std::snprintf(buf, sizeof buf, "PAD got=%u changes=%u latency_median=%.2f latency_p95=%.2f last=%04x,%d,%d", pad_got,
                    pad_changes, Median(pad_latencies), Percentile(pad_latencies, 95), pad_last.buttons, pad_last.lx,
                    pad_last.ly);
      Say(buf);
    }
    std::snprintf(buf, sizeof buf, "RTT n=%u got=%zu median=%.2f p95=%.2f max=%.2f", seq, rtts.size(), Median(rtts),
                  Percentile(rtts, 95), rtts.empty() ? 0.0 : *std::max_element(rtts.begin(), rtts.end()));
    Say(buf);
    if (options.video) {
      std::snprintf(buf, sizeof buf,
                    "VIDEO frames=%zu sent=%zu shown=%zu kbps=%llu encode_median=%.2f decode_median=%.2f "
                    "latency_median=%.2f latency_p95=%.2f latency_max=%.2f keyframes=%d send=%.2f transit=%.2f queue=%.2f "
                    "tick_late_median=%.2f tick_late_p95=%.2f",
                    frame_sent_us.size(), frames_out, latencies.size(),
                    static_cast<unsigned long long>(bytes * 8 / 1000 / ran_seconds), Median(encodes),
                    Median(decodes), Median(latencies), Percentile(latencies, 95),
                    latencies.empty() ? 0.0 : *std::max_element(latencies.begin(), latencies.end()), keyframes,
                    Median(sends), Median(transits), Median(queues), Median(ticks_late), Percentile(ticks_late, 95));
      Say(buf);
      std::snprintf(buf, sizeof buf,
                    "LOOP ping_max=%.1f picture_max=%.1f lock_max=%.1f encode_max=%.1f send_max=%.1f slow=%d",
                    ping_max, picture_max, lock_max, encode_max, send_max, slow_turns);
      Say(buf);
      if (!options.capture.empty()) {
        uint64_t arrived = 0, replaced = 0;
        int64_t callback_max_us = 0;
        capture_now->Counts(&arrived, &replaced, &callback_max_us);
        std::snprintf(buf, sizeof buf,
                      "CAPTURED arrived=%llu replaced=%llu callback_max=%.1f min_update_default=%.3f set=%.3f",
                      static_cast<unsigned long long>(arrived), static_cast<unsigned long long>(replaced),
                      callback_max_us / 1000.0, capture_now->DefaultMinUpdateIntervalUs() / 1000.0,
                      options.capture_interval_us / 1000.0);
        Say(buf);
      }
    }
    if (rate_control) {
      Say("RATECTL changes=" + std::to_string(rate_changes) + " min=" + std::to_string(rate_min) + " mean=" +
          std::to_string(rate_turns ? int(rate_sum / double(rate_turns)) : target_kbps) +
          " last=" + std::to_string(target_kbps) + " (--no-rate-control turns it off)");
    }
    if (dropper) Say("DROPPED picture packets=" + std::to_string(dropper->dropped.load()) + " (--drop-video)");
    if (pacer) {
      Say("PACE paced=" + std::to_string(pacer->paced.load()) +
          " wait_max=" + std::to_string(pacer->wait_max_us.load() / 1000) + " (packets that waited for the pacer)");
    }
    if (test_line && options.line_kbps > 0) {
      Say("LINE dropped=" + std::to_string(test_line->dropped.load()) +
          " queue_max=" + std::to_string(test_line->queue_max_us.load() / 1000) + " (the line's router queue)");
    }
    if (test_line && options.line_jitter_ms > 0) {
      Say("LINE stalls=" + std::to_string(test_line->stalls.load()) + " (--line-jitter)");
    }
    if (options.video && after_check_shown != SIZE_MAX) {
      std::vector<double> after;  // under the summary's lock already
      if (after_check_shown <= latencies.size())
        after.assign(latencies.begin() + ptrdiff_t(after_check_shown), latencies.end());
      char after_line[200];
      std::snprintf(after_line, sizeof after_line,
                    "AFTER-CHECK sent=%zu shown=%zu latency_median=%.2f latency_p95=%.2f dropped=%llu (the game picture "
                    "alone; dropped: line packets)",
                    frames_out, after.size(), Median(after), Percentile(after, 95),
                    (unsigned long long)(test_line ? test_line->dropped.load() - after_check_dropped : 0));
      Say(after_line);
    }
    lock.unlock();  // the report thread takes it for its last lines: waiting for it with the lock held never ended
    host_figure_thread = std::jthread();  // stopped (its last write sent) before the channel closes
    report_thread = std::jthread();
    say_goodbye();
    control->close();
  } else {
    pc->onTrack([&](std::shared_ptr<rtc::Track> track) {
      if (track->mid() == "audio") {
        // Sound: the callback only queues the packet; sound_thread decodes, plays (--play-audio) and
        // acknowledges it. Sending from inside this callback stopped the guest after a few frames.
        auto depacketizer = std::make_shared<rtc::OpusRtpDepacketizer>();
        depacketizer->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
        track->setMediaHandler(depacketizer);
        track->onFrame([&](rtc::binary data, rtc::FrameInfo info) {
          {
            std::lock_guard alock(sound_mutex);
            if (sound_queue.size() >= kMaxQueuedSound) sound_queue.pop_front();
            sound_queue.emplace_back(std::move(data), info.timestamp);
          }
          sound_cv.notify_one();
        });
        // Kept: libdatachannel answers a track nobody holds as rejected (2026-11-28: "m=audio 0").
        std::lock_guard lock(mutex);
        audio_track = track;
        return;
      }
      // One picture codec in the answer (libdatachannel answers with this description): H.265 when offered and
      // decodable here.
      auto description = track->description();
      const bool can_hevc = guest_can_hevc;
      video_hevc = coop::KeepOneVideoCodec(description, can_hevc);
      track->setDescription(std::move(description));
      Say(std::string("CODEC ") + (video_hevc ? "H.265" : "H.264") +
          (video_hevc ? "" : can_hevc ? " (the host offers no H.265)"
                           : options.hevc ? " (no HEVC decoder here: the Store's HEVC Video Extensions)"
                                          : " (--no-hevc)"));
      std::shared_ptr<rtc::MediaHandler> depacketizer;
      if (video_hevc) {
        depacketizer = std::make_shared<rtc::H265RtpDepacketizer>(rtc::NalUnit::Separator::LongStartSequence);
      } else {
        depacketizer = std::make_shared<rtc::H264RtpDepacketizer>(rtc::NalUnit::Separator::LongStartSequence);
      }
      depacketizer->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
      resend_buffer = std::make_shared<ResendBuffer>(
          int64_t(options.resend_wait_max_ms) * 1000, [&]() -> int64_t { return rtt_cache_us.load(); },
          [&](uint64_t lost) {
            guest_lost += lost;
            loss_keyframe = true;  // the decode thread asks, at most every 300 ms (a loss inside that waits for its end)
            frames_cv.notify_one();
          });
      depacketizer->addToChain(resend_buffer);
      track->setMediaHandler(depacketizer);
      // The network thread only queues the frame; decoding runs on its own thread (decode_thread
      // below). Decoding in this callback stalled the connection for good in 3 of 6 runs at 1080p
      // (2026-11-28): the first frame takes 10 ms and more while the decoder starts.
      track->onFrame([&](rtc::binary data, rtc::FrameInfo info) {
        const int64_t arrived_us = NowUs();
        int64_t first_us = 0;
        {
          std::lock_guard lock(frames_mutex);
          if (!options.dump.empty() && guest_dumped < 120) {
            // The first frames as the depacketizer handed them over, next to the host's dump.
            if (FILE* out = std::fopen((options.dump + ".guest").c_str(), guest_dumped == 0 ? "wb" : "ab")) {
              std::fwrite(data.data(), 1, data.size(), out);
              std::fclose(out);
            }
            ++guest_dumped;
          }
          if (frames.size() >= kMaxQueuedFrames) {
            frames.clear();
            ++guest_drops;
            frames_dropped = true;
            want_keyframe = true;
            keyframe_asked_us = NowUs();
          } else if (frames_dropped && NowUs() - keyframe_asked_us > 500'000) {
            want_keyframe = true;  // no key frame yet: the request (RTCP) may have been lost
            keyframe_asked_us = NowUs();
          }
          // After a drop only a key frame can start the pictures again: what comes before it is thrown away.
          if (frames_dropped && HasIdr(data, video_hevc)) frames_dropped = false;
          if (!frames_dropped) {
            first_us = resend_buffer ? resend_buffer->FirstArrival(info.timestamp) : 0;
            frames.push_back(Queued{std::move(data), info.timestamp, NowUs(), first_us});
          }
        }
        frames_cv.notify_one();
        // How long the picture's own packets took: a late first packet is the line or this PC, a long tail lost packets.
        arrived_gap.Mark(arrived_us, first_us > 0 ? ", its packets took " +
                                                        std::to_string((arrived_us - first_us + 500) / 1000) + " ms"
                                                  : std::string());
      });
      std::lock_guard lock(mutex);
      video_track = track;
    });
    pc->onDataChannel([&](std::shared_ptr<rtc::DataChannel> channel) {
      std::lock_guard lock(mutex);
      if (channel->label() == "control") {
        control = channel;
        control->onClosed([&] {
          LogLine("the host's control channel closed");
          if (!closed_set.exchange(true)) closed.set_value();
        });
        {
          // The host's planned end (kQuit); the game's writes into our figures and the host's picks (only with a
          // figure or a list): only queued here; guest_figure_thread does them.
          const bool figures = !options.figure.empty() || !guest_list.empty();
          control->onMessage(
              [&, figures](rtc::binary data) {
                if (data.size() == 1 && data[0] == std::byte{kQuit}) {
                  if (!connection_gone.exchange(true)) Say("ENDED the host ended the session");
                  return;
                }
                if (take_who(data) || !figures) return;
                if (const auto pick = ParsePickMessage(data)) {
                  // Only an index of our own list: the host can't ask for any other file.
                  if (*pick < 0 || size_t(*pick) >= guest_list.size()) {
                    Say("FIGURE PICK_REFUSED");
                    return;
                  }
                  {
                    std::lock_guard figure_lock(figure_mutex);
                    figure_pick = *pick;
                  }
                  figure_cv.notify_one();
                  return;
                }
                // Our own lists, and what we changed in them over there: only places of our own list and plain names.
                const auto wanted = guest_list.empty() ? std::nullopt : coop::figures::ParseMarksWanted(data);
                const auto change = coop::figures::ParseMarkChange(data, guest_list.size());
                if (wanted || change) {
                  {
                    std::lock_guard figure_lock(figure_mutex);
                    if (wanted) marks_wanted = wanted;
                    if (change && mark_changes.size() < 64) mark_changes.push_back(*change);
                  }
                  figure_cv.notify_one();
                  return;
                }
                if (!IsFigureMessage(data, kFigureWritten)) return;
                coop::figures::FigureBytes bytes;
                std::memcpy(bytes.data(), data.data() + 1, bytes.size());
                {
                  std::lock_guard figure_lock(figure_mutex);
                  if (figure_written.size() >= 16) figure_written.pop_front();
                  figure_written.push_back(bytes);
                }
                figure_cv.notify_one();
              },
              [](rtc::string) {});
        }
        if (options.me) SendQuietly(control, coop::WhoMessage(*options.me));  // an announced channel is open already
      } else if (channel->label() == "game" && options.game_link) {
        game_channel = channel;
        game_channel->onMessage(
            [&](rtc::binary data) {
              if (const auto open = link()) open->OnPacket(data.data(), data.size());
            },
            [](rtc::string) {});
      } else if (channel->label() == "input") {
        input = channel;
        auto weak = std::weak_ptr<rtc::DataChannel>(channel);
        // Pings go straight back.
        input->onMessage(
            [weak, &line_rtt_us](rtc::binary data) {
              LineRtt line;
              if (!data.empty() && data[0] == std::byte{kPing}) {
                SendQuietly(weak.lock(), data);
              } else if (Unpack(data, line) && line.kind == kLineRtt) {
                line_rtt_us = line.rtt_us;
              }
            },
            [](rtc::string) {});
        report_open();
      }
    });

    // The guest's numbers for the window's line (F3) and, every 5 s, the log. Each reader keeps its own mark: what the
    // counters were when it last looked.
    std::atomic<uint64_t> stat_shown{0}, stat_bytes{0};  // pictures presented, the picture's bytes
    std::atomic<uint32_t> stat_decode_us{0}, stat_screen_us{0};  // running means: decoding; arrival to Present
    std::atomic<int> picture_w{0}, picture_h{0};  // the host's picture, as the decoder says (0: none yet)
    // The longest time between two presented pictures since the last log line: a mean of 60 a second hides a stutter.
    std::atomic<uint32_t> stat_gap_us{0};
    std::atomic<int64_t> stat_presented_us{0};
    GapWatch shown_gap("shown");  // the window's thread
    struct StatsMark {
      int64_t us = NowUs();
      uint64_t shown = 0, bytes = 0;
    };
    const auto mean_us = [](std::atomic<uint32_t>& mean, int64_t us) {
      const uint32_t now = uint32_t(std::clamp<int64_t>(us, 0, 10'000'000)), old = mean.load();
      mean = old == 0 ? now : uint32_t((uint64_t(old) * 15 + now) / 16);
    };
    const auto stats_text = [&](StatsMark& mark) {
      const StatsMark now{NowUs(), stat_shown.load(), stat_bytes.load()};
      const double seconds = std::max<int64_t>(now.us - mark.us, 1) / 1e6;
      const uint32_t rtt = line_rtt_us.load();
      char ping[32] = "Ping -";
      if (rtt > 0) std::snprintf(ping, sizeof ping, rtt < 9'950 ? "Ping %.1f ms" : "Ping %.0f ms", rtt / 1000.0);
      char text[200];
      std::snprintf(text, sizeof text, "%.0f FPS   %.1f Mbps   %s   Decode %.1f ms   To screen %.1f ms   Lost %llu   %dx%d %s",
                    double(now.shown - mark.shown) / seconds, double(now.bytes - mark.bytes) * 8 / 1e6 / seconds,
                    ping, stat_decode_us.load() / 1000.0, stat_screen_us.load() / 1000.0,
                    static_cast<unsigned long long>(guest_lost.load()), picture_w.load(), picture_h.load(),
                    video_hevc.load() ? "H.265" : "H.264");
      mark = now;
      return std::string(text);
    };
    StatsMark window_mark, log_mark;

    // With --show the pictures go to a window, and each is acknowledged once it was presented.
    std::unique_ptr<coop::video::Viewer> viewer;
    std::map<uint32_t, FrameShown> shown_by_frame;  // with the viewer: the decode thread's, sent when presented (mutex)
    if (options.show) {
      viewer = std::make_unique<coop::video::Viewer>();
      std::string error;
      const auto presented = [&](uint32_t frame) {
        std::shared_ptr<rtc::DataChannel> channel;
        FrameShown msg{kFrameShown, frame, 0, 0, 0, 0};
        {
          std::lock_guard lock(mutex);
          channel = input;
          const auto it = shown_by_frame.find(frame);
          if (it != shown_by_frame.end()) msg = it->second;
          shown_by_frame.erase(shown_by_frame.begin(), shown_by_frame.upper_bound(frame));
        }
        SendQuietly(channel, Pack(msg));
        ++stat_shown;
        const int64_t now_us = NowUs(), before_us = stat_presented_us.exchange(now_us);
        if (before_us > 0 && now_us - before_us > stat_gap_us.load()) stat_gap_us = uint32_t(now_us - before_us);
        shown_gap.Mark(now_us);
        if (msg.received_us > 0) mean_us(stat_screen_us, NowUs() - msg.received_us);
      };
      viewer->SetStats([&] { return stats_text(window_mark); }, options.stats);
      if (!viewer->Start("Skylanders Coop - guest", presented, &error)) {
        Say("ERROR " + error);
        viewer.reset();
      }
    }

    // Decodes the queued frames and acknowledges each picture that comes out, by its own frame
    // number (the RTP timestamp in 100 ns: 1500 ticks of 90 kHz a frame at 60 FPS), so a decoder
    // that holds frames back shows as latency.
    decode_thread = std::thread([&] {
      coop::video::H264Decoder decoder;
      GapWatch decoded_gap("decoded");
      bool open = false;
      const uint32_t ticks = 90000u / uint32_t(options.encoder.fps);
      std::vector<uint8_t> nv12;
      std::map<uint32_t, int64_t> received_by_frame;  // input frame -> arrival
      std::map<uint32_t, int64_t> first_by_frame;     // input frame -> its first packet's arrival
      for (;;) {
        Queued item;
        {
          std::unique_lock lock(frames_mutex);
          // A lost packet's key frame: at most every 300 ms (a key frame costs several frames' bits); one asked for
          // inside that waits for its end (the queue's next frame wakes this loop at the latest 1/60 s later).
          const auto loss_due = [&] { return loss_keyframe.load() && NowUs() - loss_keyframe_us.load() >= 300'000; };
          frames_cv.wait(lock, [&] {
            return stop_decoding.load() || !frames.empty() || want_keyframe.load() || loss_due();
          });
          if (loss_due()) {
            loss_keyframe = false;
            loss_keyframe_us = NowUs();
            lock.unlock();
            std::shared_ptr<rtc::Track> track;
            {
              std::lock_guard track_lock(mutex);
              track = video_track;
            }
            if (track) track->requestKeyframe();
            LogLine("picture packets were lost: asked for a key frame");
            continue;
          }
          if (want_keyframe.exchange(false)) {
            lock.unlock();
            std::shared_ptr<rtc::Track> track;
            {
              std::lock_guard track_lock(mutex);
              track = video_track;
            }
            if (track) track->requestKeyframe();
            LogLine("pictures fell behind: dropped the queue, asked for a key frame");
            continue;
          }
          if (frames.empty()) return;
          item = std::move(frames.front());
          frames.pop_front();
        }
        stat_bytes += item.data.size();
        // The RTT for ResendBuffer's wait, read here (not from the network thread it runs on), every half second.
        if (const int64_t now = NowUs(); now - rtt_read_us >= 500'000) {
          rtt_read_us = now;
          if (const auto rtt = pc->rtt()) {
            rtt_cache_us = std::max<int64_t>(int64_t(rtt->count()) * 1000 + int64_t(options.line_delay_ms) * 1000, 1000);
          }
        }
        std::string error;
        if (!open) {
          // The card with the window (its picture stays there; --snap reads its one frame back).
          const bool on_card = options.hw_decode && viewer && viewer->device_manager();
          if (!decoder.Open(options.encoder.width, options.encoder.height, &error, video_hevc, 0, on_card,
                            on_card ? viewer->device_manager() : nullptr)) {
            Say("ERROR " + error);
            return;
          }
          Say("DECODER " + decoder.name() +
              (on_card && !decoder.hardware() ? " (the card refused: " + decoder.hardware_refused() + ")" : ""));
          open = true;
        }
        const int64_t start = NowUs();
        bool got = false;
        int64_t shown_time = -1;
        received_by_frame[item.timestamp / ticks] = item.received_us;
        if (item.first_us > 0) first_by_frame[item.timestamp / ticks] = item.first_us;
        if (!decoder.Decode(reinterpret_cast<const uint8_t*>(item.data.data()), item.data.size(),
                            int64_t(item.timestamp) * 1000 / 9, nv12, got, shown_time, &error)) {
          Say("ERROR " + error);
          return;
        }
        const uint32_t frame = shown_time >= 0 ? uint32_t((shown_time * 9 / 1000 + ticks / 2) / ticks) : 0;
        std::shared_ptr<rtc::DataChannel> channel;
        {
          std::lock_guard lock(mutex);
          if (guest_received++ == 0) guest_first = item.timestamp / ticks;
          if (got) ++guest_decoded;
          channel = input;
          if (got && !channel) ++guest_no_channel;
        }
        const uint32_t decode_us = uint32_t(NowUs() - start);
        if (got) mean_us(stat_decode_us, decode_us);
        if (got) decoded_gap.Mark(NowUs(), ", this one waited " + std::to_string((start - item.received_us + 500) / 1000) +
                                               " ms and took " + std::to_string((decode_us + 500) / 1000) + " ms");
        // The picture's size is the host's choice: from the stream, not from this side's --size (2026-12-16: the
        // guest showed 1280x720 out of the corner of a 1920x1080 picture).
        const int show_w = decoder.picture_width(), show_h = decoder.picture_height();
        if (got && (show_w != picture_w || show_h != picture_h)) {
          picture_w = show_w;
          picture_h = show_h;
          Say("PICTURE " + std::to_string(show_w) + "x" + std::to_string(show_h) + " in " +
              std::to_string(decoder.buffer_width()) + "x" + std::to_string(decoder.buffer_height()));
        }
        if (got && options.test_stall_ms > 0 && guest_decoded == 100) {
          std::this_thread::sleep_for(std::chrono::milliseconds(options.test_stall_ms));
        }
        if (got && !options.snap.empty() && guest_decoded == 300) {
          int snap_w = decoder.buffer_width(), snap_h = decoder.buffer_height();
          if (decoder.texture(nullptr) && !decoder.ReadTexture(nv12, &snap_w, &snap_h)) {
            Say("ERROR --snap: the card's picture");
          }
          WriteBmp(options.snap, nv12, snap_w, snap_h, show_w, show_h);
        }
        FrameShown msg{kFrameShown, frame, decode_us, 0, start, 0};
        if (const auto it = received_by_frame.find(frame); it != received_by_frame.end()) msg.received_us = it->second;
        if (const auto it = first_by_frame.find(frame); it != first_by_frame.end()) msg.first_us = it->second;
        if (got && viewer) {
          {
            std::lock_guard lock(mutex);
            shown_by_frame[frame] = msg;
          }
          unsigned subresource = 0;
          if (ID3D11Texture2D* texture = decoder.texture(&subresource)) {
            viewer->ShowTexture(texture, subresource, show_w, show_h, frame);
          } else {
            viewer->Show(nv12, decoder.buffer_width(), decoder.buffer_height(), show_w, show_h, frame);
          }
        } else if (got && channel) {
          SendQuietly(channel, Pack(msg));
        }
        received_by_frame.erase(received_by_frame.begin(), received_by_frame.lower_bound(frame));
        first_by_frame.erase(first_by_frame.begin(), first_by_frame.lower_bound(frame));
      }
    });
    sound_thread = std::thread([&] {
      bool open = false;
      std::vector<int16_t> pcm;
      for (;;) {
        std::pair<rtc::binary, uint32_t> item;
        {
          std::unique_lock alock(sound_mutex);
          sound_cv.wait(alock, [&] { return sound_stop.load() || !sound_queue.empty(); });
          if (sound_queue.empty()) return;
          item = std::move(sound_queue.front());
          sound_queue.pop_front();
        }
        if (!open) {
          std::string error;
          if (!sound_decoder.Open(&error)) {
            Say("ERROR " + error);
            return;
          }
          if (options.play_audio && !speakers.Start(&error)) Say("ERROR " + error);
          open = true;
        }
        if (!sound_decoder.Decode(reinterpret_cast<const uint8_t*>(item.first.data()), item.first.size(), pcm)) continue;
        ++guest_sound_frames;
        if (options.play_audio) speakers.Push(pcm.data(), int(pcm.size() / coop::audio::kChannels));
        std::shared_ptr<rtc::DataChannel> channel;
        {
          std::lock_guard lock(mutex);
          channel = input;
        }
        SendQuietly(channel, Pack(SoundHeard{kSoundHeard, item.second / uint32_t(coop::audio::kFrameSamples)}));
      }
    });
    const auto stop_decoder = [&] {
      stop_decoding = true;
      frames_cv.notify_one();
      if (decode_thread.joinable()) decode_thread.join();
      sound_stop = true;
      sound_cv.notify_one();
      if (sound_thread.joinable()) sound_thread.join();
    };
    struct OnExit {
      std::function<void()> run;
      ~OnExit() { run(); }
    } join_decoder{stop_decoder};  // also on the early returns below

    // H.265 in the answer only when an HEVC decoder really opens here (a listed one can still fail to start, and
    // after the answer there is no way back to H.264): one open and close, before the answer is made.
    if (options.hevc && coop::video::HevcDecoderAvailable()) {
      coop::video::H264Decoder probe;
      std::string probe_error;
      guest_can_hevc = probe.Open(options.encoder.width, options.encoder.height, &probe_error, true);
      if (!guest_can_hevc) LogLine("the HEVC decoder doesn't open (" + probe_error + "): answering H.264");
    }
    code_read = Clock::now();
    pc->setRemoteDescription(rtc::Description(*offer, rtc::Description::Type::Offer));
    if (!help.WaitForCode(gathered_all, [&] { return options.play && AskedToEnd(true); })) {
      connection_gone = true;  // one ENDED line
      Say("ENDED by the launcher");
      return 0;
    }
    const auto answer = pc->localDescription();
    if (!answer) {
      Say("ERROR no local description");
      return 1;
    }
    Say("REPLY " + coop::EncodeCode(coop::CodeKind::kReply, help.Improve(std::string(*answer))));
    help.Begin(*offer);
    // The friend carries the reply code back by hand (a chat, a text file on a share), so this side's ICE goes on
    // asking for a minute (cmake/PatientIce.cmake; libjuice's own 39.5 s ran out on players). The wait ends when
    // the connection is gone or the window closed; the minutes here are only the outer bound.
    {
      auto open = opened.get_future();
      const auto until = Clock::now() + std::chrono::minutes(2);
      bool connected_now = false;
      while (Clock::now() < until && !connection_gone) {
        if (open.wait_for(std::chrono::milliseconds(100)) == std::future_status::ready) {
          connected_now = true;
          break;
        }
        if (options.play && AskedToEnd(true)) {
          connection_gone = true;  // one ENDED line
          Say("ENDED by the launcher");
          return 0;
        }
        if (viewer && viewer->closed()) break;
      }
      if (!connected_now) {
        if (viewer && viewer->closed()) {
          connection_gone = true;  // one ENDED line: pc->close() below says nothing more
          Say("ENDED the window closed");
        } else {
          help.Failed();
          Say("ERROR no connection: the host has to paste the reply code within a minute");
        }
        return 2;
      }
    }
    // Playing, the host's offer tells which kind of session it is: a shared game has a picture in it, two own copies have none (the
    // host's word for it, OWNGAME, comes over the control channel a moment later). The launcher holds the guest window back until STREAM.
    const bool shares = !options.play || offer->find("m=video") != std::string::npos;
    if (options.play && shares) Say("STREAM");
    // Only now in front: before, the guest still copies the reply code in Core of Light.
    if (viewer && options.play && shares) viewer->Activate();
    // The figure: put on once the control channel is open (it opens with "input", not always first); the game's
    // writes into it go into the file, the last one also after the host ended.
    std::jthread guest_figure_thread;
    if (!options.figure.empty() || !guest_list.empty()) {
      guest_figure_thread = std::jthread([&](std::stop_token stop) {
        bool sent = false;  // the figure (--figure) or the list (--figures-dir) went out
        // The list's figures picked so far this session: loaded once (one backup each), later picks send the
        // newest bytes (Write keeps them).
        std::map<int32_t, coop::figures::GuestFigure> picked;
        // Our own favourites, pins and last played ones for the host's game, and what changes there into our files.
        std::optional<coop::figures::GuestMarkFiles> marks;
        uint32_t marks_game = 0;
        int marks_answers = 0, marks_changes = 0;  // a host asks once per start of the game and changes by hand: these have an end
        if (!guest_list.empty()) {
          std::vector<std::filesystem::path> files;
          for (const ListedFigure& figure : guest_list) files.push_back(figure.path);
          marks.emplace(std::filesystem::path(options.figures_dir), files);
        }
        const auto control_channel = [&] {
          std::lock_guard lock(mutex);
          return control;
        };
        const auto handle_marks = [&] {
          if (!marks) return;
          std::optional<uint32_t> wanted;
          std::deque<coop::figures::NetworkMarkChange> changes;
          {
            std::lock_guard figure_lock(figure_mutex);
            changes.swap(mark_changes);
            if (sent) wanted.swap(marks_wanted);  // the places are the list's, so that goes first
          }
          for (const coop::figures::NetworkMarkChange& change : changes) {
            if (!marks_game || ++marks_changes > 5000) continue;
            if (!options.figure_save) {
              Say("FIGURE MARK NOT_SAVED");
              continue;
            }
            switch (marks->Apply(change, marks_game)) {
              case coop::figures::GuestMarkFiles::Result::kSaved: Say("FIGURE MARK SAVED"); break;
              case coop::figures::GuestMarkFiles::Result::kNoChange: Say("FIGURE MARK NO_CHANGE"); break;
              case coop::figures::GuestMarkFiles::Result::kRefused: Say("FIGURE MARK REFUSED"); break;
              case coop::figures::GuestMarkFiles::Result::kFailed: Say("FIGURE MARK FAILED"); break;
            }
          }
          if (!wanted || ++marks_answers > 50) return;
          marks_game = *wanted;
          const coop::figures::GuestMarks own = marks->Read(marks_game);
          SendQuietly(control_channel(), coop::figures::MarksMessage(marks_game, own));
          Say("FIGURE MARKS_SENT " + std::to_string(own.favourites.size()) + " " + std::to_string(own.versions.size()) + " " +
              std::to_string(own.pinned.size()) + " " + std::to_string(own.recent.size()));
        };
        const auto write_pending = [&](bool wait) {
          std::deque<coop::figures::FigureBytes> writes;
          std::optional<int32_t> pick;
          {
            std::unique_lock figure_lock(figure_mutex);
            if (wait) {
              figure_cv.wait_for(figure_lock, std::chrono::milliseconds(100),
                                 [&] { return !figure_written.empty() || figure_pick.has_value() || !mark_changes.empty(); });
            }
            writes.swap(figure_written);
            pick.swap(figure_pick);
          }
          for (const coop::figures::FigureBytes& written : writes) {
            if (!options.figure_save) {
              Say("FIGURE NOT_SAVED");
              continue;
            }
            if (!options.figure.empty()) {
              Say(std::string("FIGURE ") + WriteResultName(guest_figure.Write(written.data())));
              continue;
            }
            // The picked figure this write belongs to (blocks 0 and 1 equal); none: another figure's.
            coop::figures::WriteResult result = coop::figures::WriteResult::kOtherFigure;
            for (auto& [index, figure] : picked) {
              if (std::memcmp(figure.bytes().data(), written.data(), coop::figures::kFixedBytes) == 0) {
                result = figure.Write(written.data());
                // Its card in the host's game shows it as it is now.
                if (result == coop::figures::WriteResult::kWritten) {
                  SendQuietly(control_channel(), FigureDataMessage(size_t(index), figure.bytes().data()));
                }
                break;
              }
            }
            Say(std::string("FIGURE ") + WriteResultName(result));
          }
          if (pick) {
            auto it = picked.find(*pick);
            if (it == picked.end()) {
              coop::figures::GuestFigure figure;
              std::string error;
              if (!figure.Load(guest_list[size_t(*pick)].path, error)) {
                Say("FIGURE ERROR " + error);
                return;
              }
              it = picked.emplace(*pick, std::move(figure)).first;
            }
            SendQuietly(control_channel(), FigureMessage(kFigurePut, it->second.bytes().data()));
            Say("FIGURE PICKED " + std::to_string(*pick));
          }
        };
        size_t data_next = 0;  // the list's figures whose data went out
        while (!stop.stop_requested()) {
          // A few per round (100 ms), so half a megabyte doesn't go out beside the connection check at once.
          for (int i = 0; i < 8 && sent && options.figure.empty() && data_next < guest_list.size(); ++i, ++data_next) {
            std::string error;
            if (coop::figures::GuestFigure figure; figure.Load(guest_list[data_next].path, error)) {
              SendQuietly(control_channel(), FigureDataMessage(data_next, figure.bytes().data()));
            }
            if (data_next + 1 == guest_list.size()) Say("FIGURE DATA_SENT");
          }
          if (!sent) {
            const std::shared_ptr<rtc::DataChannel> channel = control_channel();
            if (channel && channel->isOpen()) {
              if (!options.figure.empty()) {
                SendQuietly(channel, FigureMessage(kFigurePut, guest_figure.bytes().data()));
                Say("FIGURE ON");
              } else {
                const std::span<const ListedFigure> all(guest_list);
                size_t at = std::min(all.size(), coop::input::kGuestListMax);
                SendQuietly(channel, ListMessage(all.first(at), kFigureList));
                while (at < all.size()) {
                  const size_t n = std::min(all.size() - at, coop::input::kGuestListMax);
                  SendQuietly(channel, ListMessage(all.subspan(at, n), kFigureListMore));
                  at += n;
                }
                Say("FIGURE LIST_SENT " + std::to_string(guest_list.size()));
              }
              sent = true;
            }
          }
          write_pending(true);
          handle_marks();
        }
        write_pending(false);
        handle_marks();
      });
    }
    // The pad: every 4 ms a look at it, out on a change or after 50 ms without one.
    std::atomic<bool> pad_stop{false};
    std::thread pad_thread;
    if (options.pad >= 0 || options.pad_test || !options.pad_script.empty()) {
      pad_thread = std::thread([&] {
        GapWatch controller_gap("controller");
        coop::input::PadState last;
        Clock::time_point last_sent{};
        std::optional<Clock::time_point> script_start;  // --pad-script: when the input channel first was open
        uint32_t pad_seq = 0;
        std::optional<coop::input::PadReader> pads;  // kAutoPad
        if (options.pad == coop::input::kAutoPad && options.pad_script.empty() && !options.pad_test) pads.emplace();
        std::string pad_kind;
        bool have = false;
        while (!pad_stop) {
          if (!shares) {  // the guest's controller plays the guest's own copy
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
          }
          coop::input::PadState now_state;
          bool ok = true;
          if (!options.pad_script.empty()) {
            if (script_start) {
              const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - *script_start)
                                     .count();
              for (const auto& [at, buttons] : options.pad_script) {
                if (at > ms) break;
                now_state.buttons = buttons;
              }
            }
          } else if (options.pad_test) {
            now_state = coop::input::TestPattern(NowUs());
          } else if (pads) {
            ok = pads->Read(NowUs(), now_state);
            std::string kind = pads->Kind();
            // The keyboard too, with the games' own keys, while the game's window is in front (Core of Light #281).
            if (viewer) {
              if (viewer->focused()) {
                now_state = coop::input::Together(ok ? now_state : coop::input::PadState{},
                                                  coop::input::KeyboardPad([](int vk) {
                                                    return (GetAsyncKeyState(vk) & 0x8000) != 0;
                                                  }));
              }
              if (!ok) kind = "keyboard";
              ok = true;
            }
            if (pad_kind != kind) Say("CONTROLLER " + (pad_kind = kind));
            // Gone in the middle of a walk: everything let go, or the Skylander walks on in the host's game.
            if (!ok && have) ok = true;
          } else {
            ok = coop::input::ReadPad(options.pad, now_state);
          }
          const auto now = Clock::now();
          if (ok && (!have || !(now_state == last) || now - last_sent >= std::chrono::milliseconds(50))) {
            std::shared_ptr<rtc::DataChannel> channel;
            {
              std::lock_guard lock(mutex);
              channel = input;
            }
            if (channel && channel->isOpen()) {
              if (!options.pad_script.empty() && !script_start) script_start = now;
              SendQuietly(channel, Pack(PadMessage{kPad, ++pad_seq, NowUs(), now_state}));
              last = now_state;
              last_sent = now;
              have = true;
            }
          }
          coop::input::PollWait(4);
          controller_gap.Mark(NowUs());  // this one late as well: the whole PC paused, not the line or the window
        }
      });
    }
    if (options.seconds == 0) {
      // Playing: until the host ends (its control channel closes), the connection is gone, or the guest closes the
      // window (before 2026-12-08 the add-on went on without a window, connected and invisible).
      auto done = closed.get_future();
      bool hidden = false;
      while (done.wait_for(std::chrono::milliseconds(250)) != std::future_status::ready && !connection_gone) {
        if (!shares) {
          if (viewer && !hidden) viewer->Hide();
          hidden = true;
          const bool asked = AskedToEnd(true);
          if (asked || own_refused) {  // the guest's own copy was closed, or can't be played here
            connection_gone = true;
            try {
              if (control && control->isOpen()) {
                control->send(rtc::binary{std::byte{kQuit}});
                for (int i = 0; i < 30 && control->bufferedAmount() > 0; ++i) {
                  std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
              }
            } catch (const std::exception&) {
              // The channel went away meanwhile: the host sees the drop, which is what happened.
            }
            Say(asked ? "ENDED by the launcher" : "ENDED no own copy here");
            break;
          }
          continue;
        }
        if (options.play && AskedToEnd()) {
          connection_gone = true;  // one ENDED line; the host sees the connection close, as with a closed window
          Say("ENDED by the launcher");
          break;
        }
        if (viewer && NowUs() - log_mark.us >= 5'000'000) {
          char gap[40];
          const double gap_ms = stat_gap_us.exchange(0) / 1000.0;
          std::snprintf(gap, sizeof gap, "   Longest gap %.0f ms", gap_ms);
          const StatsMark before = log_mark;
          LogLine("STATS " + stats_text(log_mark) + gap);
          if (live_due()) {
            const double seconds = std::max<int64_t>(log_mark.us - before.us, 1) / 1e6;
            char live[240];
            std::snprintf(live, sizeof live,
                          "LIVE fps=%.0f kbps=%.0f ping=%.1f decode=%.1f screen=%.1f gap=%.0f lost=%llu picture=%dx%d",
                          double(log_mark.shown - before.shown) / seconds,
                          double(log_mark.bytes - before.bytes) * 8 / 1000 / seconds, line_rtt_us.load() / 1000.0,
                          stat_decode_us.load() / 1000.0, stat_screen_us.load() / 1000.0, gap_ms,
                          static_cast<unsigned long long>(guest_lost.load()), picture_w.load(), picture_h.load());
            Say(live);
          }
        }
        if (viewer && viewer->closed()) {
          connection_gone = true;  // one ENDED line: pc->close() below says nothing more
          Say("ENDED the window closed");
          break;
        }
      }
    } else {
      closed.get_future().wait_for(std::chrono::seconds(options.seconds + 600));
    }
    pad_stop = true;
    if (pad_thread.joinable()) pad_thread.join();
    report_thread = std::jthread();
    stop_decoder();
    if (guest_received > 0 || guest_sound_frames > 0) {
      std::lock_guard lock(mutex);
      Say("GUEST frames=" + std::to_string(guest_received) + " decoded=" + std::to_string(guest_decoded) +
          " sound=" + std::to_string(guest_sound_frames.load()) +
          " first=" + std::to_string(guest_first) + " no_channel=" + std::to_string(guest_no_channel) +
          " drops=" + std::to_string(guest_drops) + " lost=" + std::to_string(guest_lost.load()) +
          " nacked=" + std::to_string(resend_buffer ? resend_buffer->asked.load() : 0) +
          " resent=" + std::to_string(resend_buffer ? resend_buffer->resent.load() : 0));
    }
  }
  pc->close();
  return 0;
}

bool ParseSize(const std::string& text, int& w, int& h) {
  const size_t x = text.find('x');
  if (x == std::string::npos) return false;
  w = std::atoi(text.substr(0, x).c_str());
  h = std::atoi(text.substr(x + 1).c_str());
  return w >= 64 && h >= 64 && w <= 7680 && h <= 4320 && w % 2 == 0 && h % 2 == 0;
}

}  // namespace

// --pad-script's steps: "<ms>:<buttons>" joined with ';', buttons joined with '+' (none: all up). False on a
// name it doesn't know or a time out of order.
bool ParsePadScript(const std::string& text, std::vector<std::pair<int64_t, uint16_t>>& out) {
  static const std::map<std::string, uint16_t> kNames = {
      {"up", 0x0001},    {"down", 0x0002}, {"left", 0x0004}, {"right", 0x0008}, {"start", 0x0010},
      {"back", 0x0020},  {"ls", 0x0040},   {"rs", 0x0080},   {"lb", 0x0100},    {"rb", 0x0200},
      {"a", 0x1000},     {"b", 0x2000},    {"x", 0x4000},    {"y", 0x8000},     {"none", 0}};
  out.clear();
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find(';', start);
    if (end == std::string::npos) end = text.size();
    const std::string step = text.substr(start, end - start);
    start = end + 1;
    if (step.empty()) continue;
    const size_t colon = step.find(':');
    if (colon == std::string::npos || colon == 0) return false;
    char* stop = nullptr;
    const long long at = std::strtoll(step.c_str(), &stop, 10);
    if (stop != step.c_str() + colon || at < 0 || (!out.empty() && at < out.back().first)) return false;
    uint16_t buttons = 0;
    size_t b = colon + 1;
    while (b <= step.size()) {
      size_t plus = step.find('+', b);
      if (plus == std::string::npos) plus = step.size();
      const auto it = kNames.find(step.substr(b, plus - b));
      if (it == kNames.end()) return false;
      buttons |= it->second;
      b = plus + 1;
    }
    out.emplace_back(at, buttons);
  }
  return !out.empty();
}

// An argument in UTF-8: main's own ones are in the PC's code page, where a user name's umlaut isn't UTF-8 (and a letter
// the code page doesn't have is lost).
std::string Utf8Argument(int index) {
  int count = 0;
  std::string out;
  if (LPWSTR* const all = CommandLineToArgvW(GetCommandLineW(), &count)) {
    if (index < count) {
      const int size = WideCharToMultiByte(CP_UTF8, 0, all[index], -1, nullptr, 0, nullptr, nullptr);
      if (size > 1) {
        out.resize(size_t(size) - 1);
        WideCharToMultiByte(CP_UTF8, 0, all[index], -1, out.data(), size, nullptr, nullptr);
      }
    }
    LocalFree(all);
  }
  return out;
}

int main(int argc, char** argv) {
  SetUnhandledExceptionFilter(coop::SayCrash);
  // Window sizes in real pixels. Without this Windows gives them scaled (at 150 %: two thirds), and the host sent only the
  // top left part of the game's window (Discord, 2026-12-22). --dpi-unaware: the old way, for a test of just that.
  if (argc < 3 || std::strcmp(argv[argc - 1], "--dpi-unaware") != 0) {
    coop::video::UseRealPixels();
  }
  Options options;
#ifdef COOP_PLAY
  options.play = true;  // skylanders_coop.exe: the playing build of this program
  options.router = true;
#endif
  bool size_given = false;
  if (argc < 2 || (std::strcmp(argv[1], "host") != 0 && std::strcmp(argv[1], "join") != 0)) {
    std::fputs("usage: coop_probe host|join [--stun=host:port | --no-stun] [--seconds=N] [--video [--size=WxH] "
               "[--fps=N] [--kbps=N] [--software]] [--show]\n",
               stderr);
    return 64;
  }
  options.host = std::strcmp(argv[1], "host") == 0;
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--dpi-unaware") {  // read above
    } else if (arg == "--no-stun") {
      options.stun.clear();
    } else if (arg.rfind("--stun=", 0) == 0) {
      options.stun = "stun:" + arg.substr(7);
    } else if (arg == "--router") {
      options.router = true;
    } else if (arg.rfind("--test-router=", 0) == 0) {
      options.test_router = coop::net::ParseIp(arg.substr(14)).value_or(0);
      if (options.test_router >> 24 != 127) {
        std::fprintf(stderr, "--test-router is 127.x.x.x\n");
        return 64;
      }
    } else if (arg == "--no-router") {
      options.router = false;
    } else if (arg == "--no-punch") {
      options.punch = false;
    } else if (arg.rfind("--bind=", 0) == 0) {
      options.bind = arg.substr(7);
    } else if (arg.rfind("--seconds=", 0) == 0) {
      // 0: until the game's window or the guest is gone (playing, not measuring).
      options.seconds = std::max(0, std::atoi(arg.c_str() + 10));
    } else if (arg == "--video") {
      options.video = true;
    } else if (arg == "--software") {
      options.encoder.hardware = false;
    } else if (arg == "--default-timers") {
      options.precise_timers = false;
    } else if (arg == "--normal-priority") {
      options.raise_priority = false;
    } else if (arg == "--show") {
      options.show = true;
    } else if (arg == "--audio") {
      options.audio = true;
    } else if (arg == "--pad") {
      options.pad = coop::input::kAutoPad;
    } else if (arg.rfind("--pad=", 0) == 0) {
      options.pad = std::clamp(std::atoi(arg.c_str() + 6), 0, 3);
    } else if (arg == "--pad-test") {
      options.pad_test = true;
    } else if (arg == "--no-resend") {
      options.resend = false;
    } else if (arg.rfind("--drop-video=", 0) == 0) {
      options.drop_video = std::clamp(std::atoi(arg.c_str() + 13), 0, 500);
    } else if (arg.rfind("--line-delay=", 0) == 0) {
      options.line_delay_ms = std::clamp(std::atoi(arg.c_str() + 13), 0, 1000);
    } else if (arg.rfind("--line-kbps=", 0) == 0) {
      options.line_kbps = std::clamp(std::atoi(arg.c_str() + 12), 0, 1'000'000);
    } else if (arg.rfind("--line-buffer-ms=", 0) == 0) {
      options.line_buffer_ms = std::clamp(std::atoi(arg.c_str() + 17), 1, 2000);
    } else if (arg.rfind("--line-jitter=", 0) == 0) {
      options.line_jitter_ms = std::clamp(std::atoi(arg.c_str() + 14), 0, 1000);
    } else if (arg.rfind("--pace-kbps=", 0) == 0) {
      options.pace_kbps = std::clamp(std::atoi(arg.c_str() + 12), 0, 1'000'000);
    } else if (arg.rfind("--kbps-at=", 0) == 0) {
      const std::string v = arg.substr(10);
      const size_t colon = v.find(':');
      if (colon != std::string::npos) {
        options.kbps_at_s = std::clamp(std::atoi(v.substr(0, colon).c_str()), 0, 3600);
        options.kbps_at = std::clamp(std::atoi(v.substr(colon + 1).c_str()), 100, 100'000);
      }
    } else if (arg == "--rate-log") {
      options.rate_log = true;
    } else if (arg == "--rate-control") {
      options.rate_control = true;
    } else if (arg == "--no-rate-control") {
      options.rate_control = false;
    } else if (arg == "--no-hevc") {
      options.hevc = false;
    } else if (arg == "--stats") {
      options.stats = true;
    } else if (arg == "--sw-decode") {
      options.hw_decode = false;
    } else if (arg == "--capture-windows") {
      options.capture_windows = true;
#ifndef COOP_PLAY
    } else if (arg.rfind("--share-stop-at=", 0) == 0) {
      options.share_stop_at_s = std::max(0, std::atoi(arg.c_str() + 16));
    } else if (arg.rfind("--encoder-fail-at=", 0) == 0) {
      options.encoder_fail_at_s = std::max(0, std::atoi(arg.c_str() + 18));
#endif
    } else if (arg.rfind("--capture-interval-us=", 0) == 0) {
      options.capture_interval_us = std::clamp<int64_t>(std::atoll(arg.c_str() + 22), -1, 1'000'000);
    } else if (arg.rfind("--pace-burst-kb=", 0) == 0) {
      options.pace_burst_kb = std::clamp(std::atoi(arg.c_str() + 16), 2, 1000);
    } else if (arg.rfind("--resend-wait-max=", 0) == 0) {
      options.resend_wait_max_ms = std::clamp(std::atoi(arg.c_str() + 18), 15, 1000);
    } else if (arg.rfind("--pad-script=", 0) == 0) {
      if (!ParsePadScript(arg.substr(13), options.pad_script)) {
        std::fprintf(stderr, "--pad-script: steps are <ms>:<buttons> joined with ';' (%s)\n", arg.c_str());
        return 64;
      }
    } else if (arg == "--no-game-pad") {
      options.game_pad = false;
    } else if (arg == "--no-game-figures") {
      options.game_figures = false;
    } else if (arg.rfind("--slot=", 0) == 0) {
      options.slot = std::atoi(arg.c_str() + 7);
      if (options.slot < 0 || options.slot >= coop::input::kNetworkPadSlots) {
        std::fprintf(stderr, "--slot is 0..%d\n", coop::input::kNetworkPadSlots - 1);
        return 64;
      }
    } else if (arg.rfind("--window-wait=", 0) == 0) {
      options.window_wait_s = std::atoi(arg.c_str() + 14);
      if (options.window_wait_s < 0 || options.window_wait_s > 3600) {
        std::fprintf(stderr, "--window-wait is 0..3600 seconds\n");
        return 64;
      }
    } else if (arg.rfind("--me=", 0) == 0) {
      options.me = coop::ParseWhoOption(arg.substr(5));
      if (!options.me) {
        std::fprintf(stderr, "--me is <figure id>,<variant>,<name in hex>\n");
        return 64;
      }
    } else if (arg.rfind("--game-link=", 0) == 0) {
      options.game_link = coop::net::ParseGameLink(Utf8Argument(i).substr(12));
      if (!options.game_link) {
        std::fprintf(stderr, "--game-link is <own 127.x address>,<the other one's>[,<folder>]\n");
        return 64;
      }
    } else if (arg.rfind("--own-game=", 0) == 0) {
      options.own_game = arg.substr(11);
      if (!coop::net::IsGameName(options.own_game)) {
        std::fprintf(stderr, "--own-game is the game's name, letters and digits\n");
        return 64;
      }
    } else if (arg.rfind("--figure=", 0) == 0) {
      options.figure = arg.substr(9);
    } else if (arg.rfind("--figures-dir=", 0) == 0) {
      options.figures_dir = arg.substr(14);
    } else if (arg == "--no-figure-save") {
      options.figure_save = false;
    } else if (arg.rfind("--check=", 0) == 0) {
      options.check_seconds = std::clamp(std::atoi(arg.c_str() + 8), 0, 30);
      options.check_given = true;
    } else if (arg == "--play") {
      options.play = true;
    } else if (arg.rfind("--game=", 0) == 0) {
      options.game = arg.substr(7);
    } else if (arg == "--play-audio") {
      options.play_audio = true;
    } else if (arg.rfind("--test-stall-ms=", 0) == 0) {
      options.test_stall_ms = std::atoi(arg.c_str() + 16);
    } else if (arg.rfind("--record=", 0) == 0) {
      options.record = arg.substr(9);
    } else if (arg.rfind("--record-frames=", 0) == 0) {
      options.record_frames = std::atoi(arg.c_str() + 16);
    } else if (arg.rfind("--snap=", 0) == 0) {
      options.snap = arg.substr(7);
    } else if (arg.rfind("--capture=", 0) == 0) {
      options.capture = arg.substr(10);
    } else if (arg.rfind("--log=", 0) == 0) {
      options.log = arg.substr(6);
    } else if (arg == "--no-log") {
      options.no_log = true;
    } else if (arg.rfind("--dump=", 0) == 0) {
      options.dump = arg.substr(7);
    } else if (arg.rfind("--size=", 0) == 0) {
      size_given = true;
      if (!ParseSize(arg.substr(7), options.encoder.width, options.encoder.height)) {
        std::fprintf(stderr, "bad size %s\n", arg.c_str());
        return 64;
      }
    } else if (arg.rfind("--profile=", 0) == 0) {
      const std::string p = arg.substr(10);
      options.encoder.profile = p == "high" ? 100 : p == "main" ? 77 : 66;
    } else if (arg.rfind("--vbv-frames=", 0) == 0) {
      options.encoder.vbv_frames = std::clamp(std::atoi(arg.c_str() + 13), 0, 120);
    } else if (arg.rfind("--qvs=", 0) == 0) {
      options.encoder.quality_vs_speed = std::clamp(std::atoi(arg.c_str() + 6), -1, 100);
    } else if (arg.rfind("--min-qp=", 0) == 0) {
      options.encoder.min_qp = std::clamp(std::atoi(arg.c_str() + 9), -1, 51);
    } else if (arg.rfind("--fps=", 0) == 0) {
      options.encoder.fps = std::clamp(std::atoi(arg.c_str() + 6), 1, 120);
    } else if (arg.rfind("--kbps=", 0) == 0) {
      options.encoder.bitrate_kbps = std::clamp(std::atoi(arg.c_str() + 7), 100, 100000);
      options.kbps_given = true;
    } else {
      std::fprintf(stderr, "unknown option %s\n", arg.c_str());
      return 64;
    }
  }
  if (options.precise_timers) PreciseTimers();
  if (options.raise_priority) RaisePriority();
  if (options.play) {
    options.seconds = 0;
    if (options.host && options.game_link) {
      // Both play their own copy: only the games' packets go over.
      options.game_pad = false;
      options.game_figures = false;
    } else if (options.host) {
      options.video = true;
      options.audio = true;
      // 1080p at decision 4's 6 Mbit/s (it said 720p): in the quality bench of 2026-12-14 (a game clip, the card's
      // H.264 encoder as shipped) 1080p scored VMAF 94 at 6 Mbit/s, 720p 78 once scaled up to the guest's screen,
      // at any bitrate up to 8 Mbit/s; it costs 2.6 ms more from capture to the guest's screen on one PC (11.4
      // against 8.8 ms, median). --size=1280x720 stays for a slow guest PC.
      if (!size_given) {
        options.encoder.width = 1920;
        options.encoder.height = 1080;
      }
      if (!options.kbps_given) options.encoder.bitrate_kbps = 6000;
      if (!options.game.empty()) options.capture = "exe:" + options.game;
      if (options.capture.empty()) {
        std::fputs("host --play needs --game=<the game's exe> (or --capture=<window title part>)\n", stderr);
        return 64;
      }
    } else {
      options.show = true;
      options.play_audio = true;
      if (options.pad < 0 && !options.pad_test) options.pad = coop::input::kAutoPad;
    }
  }
  // For test scripts that start the players' program: nothing is asked of the router of the PC they run on.
  if (char set[8]; GetEnvironmentVariableA("SKYLANDERS_COOP_NO_ROUTER", set, sizeof set) > 0) options.router = false;
  if (options.host && options.game_link.has_value() == options.own_game.empty()) {
    std::fprintf(stderr, "the host's --game-link and --own-game belong together\n");
    return 64;
  }
  if (options.host && !options.figure.empty()) {
    std::fputs("--figure is the guest's (join): the host plays its own figures\n", stderr);
    return 64;
  }
  std::filesystem::path log_path;
  if (!options.no_log) {
    try {
      if (!options.log.empty()) {
        log_path = std::filesystem::path(options.log);
      } else if (options.play) {
        log_path = DefaultLogPath(options.host, options.slot);
      }
    } catch (const std::exception&) {
      log_path.clear();  // no log rather than no add-on
    }
  }
  if (!log_path.empty()) {
    {
      std::lock_guard lock(g_log_mutex);
      g_log = _wfopen(log_path.c_str(), L"w");
    }
    char head[256];
    std::snprintf(head, sizeof head, "skylanders_coop %s: %dx%d %d fps %d kbps, stun %s, figure %s, pad %d",
                  options.host ? "host" : "join", options.encoder.width, options.encoder.height,
                  options.encoder.fps, options.encoder.bitrate_kbps, options.stun.empty() ? "off" : "on",
                  options.figure.empty() ? "none" : "yes", options.pad);
    LogLine(head);
  }
  std::string error;
  if (!coop::video::StartMediaFoundation(&error)) {
    Say("ERROR " + error);
    return 1;
  }
  int result = 1;
  try {
    result = Run(options);
  } catch (const std::exception& e) {
    Say(std::string("ERROR ") + e.what());
  }
  coop::video::StopMediaFoundation();
  LogLine("end, exit code " + std::to_string(result));
  {
    // Under the lock: libdatachannel's threads may still be inside LogLine while they wind down.
    std::lock_guard lock(g_log_mutex);
    if (g_log) std::fclose(g_log);
    g_log = nullptr;
  }
  // All is said and closed: the process ends here, without the DLLs' own goodbye. On a guest's Windows 10 XINPUTUAP.dll
  // crashed in it after every session (0xC0000005 below exit(), 2026-12-22), and the launcher saw a crash.
  std::fflush(nullptr);
  TerminateProcess(GetCurrentProcess(), UINT(result));
  return result;
}
