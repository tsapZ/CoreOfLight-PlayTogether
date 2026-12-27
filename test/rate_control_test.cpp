// rate_control_test: src/video/rate_control.h against a simulated line (a rate, a router queue that drops what
// does not fit, a one-way delay, a clock offset between the PCs) and an encoder that follows the target with
// jitter and a key frame every 10 s. Exit code 0 when all cases pass.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <random>

#include "video/rate_control.h"

namespace {

struct Line {
  double kbps = 10000;
  int64_t queue_limit_us = 50'000;  // the router queue, as time at the line's rate
  int64_t one_way_us = 20'000;
  int64_t busy_until_us = 0;        // when the queue's last byte has left
  // The frame's arrival on the guest (its last packet), or -1 when the queue had no room for it (tail drop);
  // first_us gets its first packet's arrival (what the guest reports to the controller).
  int64_t Send(int64_t now_us, uint32_t bytes, int64_t& first_us) {
    const int64_t start = busy_until_us > now_us ? busy_until_us : now_us;
    if (start - now_us > queue_limit_us) return -1;
    first_us = start + int64_t(std::min(1200.0, double(bytes)) * 8000.0 / kbps) + one_way_us;
    busy_until_us = start + int64_t(double(bytes) * 8000.0 / kbps);
    return busy_until_us + one_way_us;
  }
};

struct Ack {
  int64_t at_us;
  uint32_t frame;
  int64_t transit_us;
};

struct Result {
  double mean_target[4] = {};  // per quarter of the run
  int drops[4] = {};
  int frames[4] = {};
  int min_target = 1 << 30;
};

int trace_case = -1;  // rate_control_test <n>: case n prints every window
int case_number = 0;
// A key frame's size in frames: 3 with the 3-frame buffer (it gave 0 drops on the real 8 Mbit/s line with a 50 ms
// queue, so its key frames fit there), 8 for the encoder's own buffer.
double key_frame_frames = 3;
// A scene cut every this many frames (0: none), a frame of 8 frames' budget (the clip's loop point dropped packets
// on the 8 Mbit/s line even with the 3-frame buffer).
int scene_cut_every = 0;
// Above 0: every frame comes this much later on average, now more, now less (exponential), in order: Wi-Fi.
double line_jitter_ms = 0;
// Above 0: the run starts at this rate (StartAt, as after the connection check) instead of the maximum.
double start_at_kbps = 0;

// One run of `seconds` at 60 FPS. `change(t_us, line)` may change the line while it runs; `stalled(t_us)` holds
// the guest's acks back (a guest that stops showing frames for a while).
Result Run(int max_kbps, double seconds, double overshoot, const std::function<void(int64_t, Line&)>& change,
           const std::function<bool(int64_t)>& stalled = nullptr) {
  coop::RateController::Config config;
  config.max_kbps = max_kbps;
  config.min_kbps = max_kbps / 8;
  coop::RateController rc(config);
  if (start_at_kbps > 0) rc.StartAt(start_at_kbps, 0);
  Line line;
  std::deque<Ack> acks;
  const int64_t clock_offset_us = -3'000'000'000LL;  // the guest's clock 50 min behind
  const int64_t end_us = int64_t(seconds * 1e6);
  uint32_t seed = 12345;
  std::mt19937 rng(7);
  int64_t last_first = 0, last_arrival = 0;
  Result r;
  double target = start_at_kbps > 0 ? rc.target_kbps() : max_kbps;
  uint32_t frame = 0;
  uint64_t packets_sent = 0, packets_nacked = 0;  // 1200 bytes a packet; a dropped frame's packets are asked for again
  const bool trace = ++case_number == trace_case;
  int64_t traced_window = -1;
  for (int64_t t = 0; t < end_us; t += 16'667, ++frame) {
    change(t, line);
    while (!acks.empty() && acks.front().at_us <= t) {
      if (stalled && stalled(acks.front().at_us)) {
        acks.pop_front();  // the stalled guest never shows these
        continue;
      }
      rc.Shown(acks.front().frame, acks.front().transit_us, t);
      acks.pop_front();
    }
    rc.Packets(packets_sent, packets_nacked);
    if (rc.Tick(t)) target = rc.target_kbps();
    if (trace && t / 250'000 != traced_window) {
      traced_window = t / 250'000;
      std::printf("  t=%6.2f target=%5.0f queue=%5.1f loss=%.3f recv=%5.0f %s\n", double(t) / 1e6, target,
                  rc.queue_ms(), rc.loss(), rc.recv_kbps(), rc.action());
    }
    seed = seed * 1664525u + 1013904223u;
    const double jitter = 0.7 + 0.6 * double(seed >> 8) / double(1 << 24);
    double bytes = target * overshoot * 1000.0 / 8.0 / 60.0 * jitter;
    if (scene_cut_every && frame % scene_cut_every == 150) bytes = target * 1000.0 / 8.0 / 60.0 * 8;
    const bool key = frame % 600 == 0;  // a key frame every 10 s
    if (key) bytes *= key_frame_frames;
    rc.Sent(frame, uint32_t(bytes), t, key);
    const uint64_t packets = (uint64_t(bytes) + 1199) / 1200;
    packets_sent += packets;
    int64_t first = 0;
    int64_t arrival = line.Send(t, uint32_t(bytes), first);
    if (line_jitter_ms > 0 && arrival >= 0) {
      const int64_t late = int64_t(std::exponential_distribution<double>(1.0 / line_jitter_ms)(rng) * 1000);
      last_first = first = std::max(first + late, last_first);
      last_arrival = arrival = std::max(arrival + late, last_arrival);
    }
    const int q = int(4 * t / end_us);
    r.mean_target[q] += target;
    ++r.frames[q];
    if (arrival < 0) {
      ++r.drops[q];
      packets_nacked += packets;
    } else {
      acks.push_back({arrival + line.one_way_us, frame, first - t + clock_offset_us});
    }
    if (t > 2'000'000) r.min_target = std::min(r.min_target, int(target));
  }
  for (int q = 0; q < 4; ++q) r.mean_target[q] /= r.frames[q] ? r.frames[q] : 1;
  return r;
}

int failures = 0;

void Check(const char* name, bool ok, const Result& r) {
  std::printf("%s %s: target per quarter %.0f %.0f %.0f %.0f, drops %d %d %d %d, min %d\n", ok ? "ok  " : "FAIL",
              name, r.mean_target[0], r.mean_target[1], r.mean_target[2], r.mean_target[3], r.drops[0], r.drops[1],
              r.drops[2], r.drops[3], r.min_target);
  if (!ok) ++failures;
}

double DropShare(const Result& r, int q) { return r.frames[q] ? double(r.drops[q]) / r.frames[q] : 0.0; }

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) trace_case = std::atoi(argv[1]);
  {
    // A line far faster than the stream: the target stays at the maximum.
    const Result r = Run(6000, 40, 1.0, [](int64_t, Line& l) { l.kbps = 50000; });
    Check("fast line stays at the maximum", r.min_target == 6000 && r.drops[3] == 0, r);
  }
  {
    // Wi-Fi: 100 Mbit/s, but every frame's delay is another one. No queue of ours, so nothing to cut (2026-12-22: it
    // went down to the minimum and stayed there).
    line_jitter_ms = 8;
    const Result r = Run(40000, 60, 1.0, [](int64_t, Line& l) { l.kbps = 100000; });
    Check("a fast line with 8 ms jitter stays near the maximum", r.mean_target[3] > 36000, r);
    const Result slow = Run(8000, 60, 1.0, [](int64_t, Line& l) { l.kbps = 4000; });
    Check("4 Mbit/s with 8 ms jitter: still settles at the line",
          slow.mean_target[2] > 1800 && slow.mean_target[3] < 4400 && DropShare(slow, 3) < 0.03, slow);
    line_jitter_ms = 0;
  }
  {
    // A line just above the stream (the 8 Mbit/s line with a 6 Mbit/s stream of the line tests).
    const Result r = Run(6000, 40, 1.0, [](int64_t, Line& l) { l.kbps = 8000; });
    Check("8 Mbit/s line, 6 Mbit/s stream: no needless cut", r.mean_target[3] > 5500 && r.drops[3] == 0, r);
  }
  {
    // A line slower than the stream from the start.
    const Result r = Run(8000, 40, 1.0, [](int64_t, Line& l) { l.kbps = 4000; });
    Check("4 Mbit/s line, 8 Mbit/s asked: settles below the line",
          r.mean_target[2] > 2500 && r.mean_target[3] < 4000 && DropShare(r, 2) < 0.01 && DropShare(r, 3) < 0.01, r);
  }
  {
    // An encoder that makes 30 % more than asked (the test picture at low rates).
    const Result r = Run(8000, 40, 1.3, [](int64_t, Line& l) { l.kbps = 4000; });
    Check("4 Mbit/s line, encoder 30 % over its target", DropShare(r, 2) < 0.01 && DropShare(r, 3) < 0.01, r);
  }
  {
    // The line falls from 10 to 3 Mbit/s at 10 s (someone starts a download).
    const Result r = Run(8000, 40, 1.0, [](int64_t t, Line& l) { l.kbps = t < 10'000'000 ? 10000 : 3000; });
    Check("10 -> 3 Mbit/s at 10 s: follows it down",
          r.mean_target[2] < 3000 && r.mean_target[2] > 1800 && DropShare(r, 2) < 0.01 && DropShare(r, 3) < 0.01, r);
  }
  {
    // The line comes back at 20 s: the target climbs back to the maximum.
    const Result r = Run(8000, 40, 1.0,
                         [](int64_t t, Line& l) { l.kbps = t >= 10'000'000 && t < 20'000'000 ? 3000 : 20000; });
    Check("3 -> 20 Mbit/s at 20 s: climbs back", r.mean_target[3] > 7000, r);
  }
  {
    // The guest stops showing frames for 400 ms (a hitch on its side): a cut, then back to the maximum.
    const Result r = Run(8000, 40, 1.0, [](int64_t, Line& l) { l.kbps = 20000; },
                         [](int64_t t) { return t >= 10'000'000 && t < 10'400'000; });
    Check("a 400 ms guest hitch: back at the maximum", r.mean_target[3] > 7600, r);
  }
  {
    // A short router queue (20 ms): what the 3-frame buffer failed on in the line tests.
    const Result r = Run(6000, 40, 1.0, [](int64_t, Line& l) {
      l.kbps = 5000;
      l.queue_limit_us = 20'000;
    });
    Check("5 Mbit/s line with a 20 ms queue", DropShare(r, 2) < 0.02 && DropShare(r, 3) < 0.02, r);
  }
  {
    // Key frames 8 frames big (the encoder's own buffer) on the 8 Mbit/s line: they lose frames behind them, but
    // the target must not sink with every one.
    key_frame_frames = 8;
    const Result r = Run(6000, 40, 1.0, [](int64_t, Line& l) { l.kbps = 8000; });
    key_frame_frames = 3;
    Check("8 Mbit/s line, key frames of 8 frames: no cut per key frame", r.mean_target[3] > 5800, r);
  }
  {
    // Light content (the encoder makes half its rate) with a scene cut every 5 s on the 8 Mbit/s line: the cut's
    // queue may cost a step, not the 30 % that the low arrived rate would ask for.
    scene_cut_every = 300;
    const Result r = Run(6000, 40, 0.5, [](int64_t, Line& l) { l.kbps = 8000; });
    scene_cut_every = 0;
    Check("light content with scene cuts: stays near the maximum",
          r.mean_target[1] > 5400 && r.mean_target[2] > 5400 && r.mean_target[3] > 5400, r);
  }
  {
    // A guest whose FrameShown the host can't read (no version check between the two): nothing to measure, so no
    // cut (it used to count every frame as lost).
    const Result r = Run(8000, 40, 1.0, [](int64_t, Line& l) { l.kbps = 20000; }, [](int64_t) { return true; });
    Check("no FrameShown at all: stays at the maximum", r.min_target == 8000, r);
  }
  {
    // The game's picture after the connection check on a 3 Mbit/s line: it starts at 85 % of what arrived in the
    // check and stays near the line (no loss cut as from a start at the maximum).
    start_at_kbps = 2550;
    const Result r = Run(6000, 20, 1.0, [](int64_t, Line& l) { l.kbps = 3000; });
    start_at_kbps = 0;
    // (min: the later delay cuts reach about 72 % of the line, as in the 4 Mbit/s case)
    Check("started at the check's rate: no cut at the start",
          DropShare(r, 0) < 0.01 && r.mean_target[0] > 2400 && r.min_target >= 2000, r);
  }
  {
    // 20 s with no tick after the start (the game's window still to come): the first window after it is a fresh
    // one, no climb by the gap's length (it was +50 % per 10 s).
    coop::RateController::Config config;
    config.max_kbps = 6000;
    config.min_kbps = 750;
    coop::RateController rc(config);
    rc.StartAt(2550, 0);
    rc.Tick(50'000);
    for (int64_t t = 20'000'000; t < 20'600'000; t += 16'667) rc.Tick(t);
    const bool ok = rc.target_kbps() <= 2550 * 1.05;
    std::printf("%s a 20 s gap after the start: no jump: target %d\n", ok ? "ok  " : "FAIL", rc.target_kbps());
    if (!ok) ++failures;
  }
  {
    // Two PCs on one local network: after the check at 6000 the maximum goes up, and the rate climbs to it on a line
    // that carries it, within about ten seconds.
    coop::RateController::Config config;
    config.max_kbps = 6000;
    config.min_kbps = 750;
    coop::RateController rc(config);
    rc.RaiseMax(20000);
    rc.RaiseMax(8000);  // never down
    int64_t reached_us = 0;
    uint32_t frame = 0;
    for (int64_t t = 1'000'000; t < 21'000'000; t += 16'667, ++frame) {
      rc.Sent(frame, uint32_t(rc.target_kbps() * 1000 / 8 / 60), t, false);
      rc.Shown(frame, 500, t + 1000);
      rc.Tick(t + 2000);
      if (reached_us == 0 && rc.target_kbps() == 20000) reached_us = t - 1'000'000;
    }
    const bool ok = rc.target_kbps() == 20000 && reached_us > 5'000'000 && reached_us < 12'000'000;
    std::printf("%s a raised maximum: target %d, there after %.1f s\n", ok ? "ok  " : "FAIL", rc.target_kbps(),
                reached_us / 1e6);
    if (!ok) ++failures;
  }
  std::printf(failures ? "%d failed\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
