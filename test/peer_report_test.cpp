// peer_report_test: src/peer_report.h, what one side of a session tells the other for a problem report. Exit code 0 when
// all pass.
#include <cstdio>
#include <string>
#include <vector>

#include "peer_report.h"
#include "session_line.h"

static int failed = 0;

static void Check(const char* what, bool ok) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failed;
}

int main() {
  std::vector<std::string> sent;
  const auto send = [&](const std::string& line) {
    sent.push_back(line);
    return true;
  };
  {
    coop::PeerReport report;
    report.Add("DECODER NVIDIA Something Else (hardware)");
    report.Add("JOIN SKY1-abcdefghijklmnopqrstuvwxyz0123456789");
    report.Add("PEER 416 0 4d61786d75737465726d616e6e");
    report.Add("ERROR can't read C:\\Users\\Maxmustermann\\Figures\\Sparky.bin");
    report.Add("CONNECTED 16 host:192.0.2.17:65167 srflx:203.0.113.9:50000");
    report.Add("LIVE fps=59 kbps=950 ping=41.5 picture=1920x1080 name=Maxmustermann");
    report.Flush([](const std::string&) { return false; });  // not open yet: nothing is lost
    report.Flush(send);
    Check("only what a report may hold is sent",
          sent == std::vector<std::string>{"DECODER NVIDIA hardware", "ERROR other", "CONNECTED host srflx",
                                           "LIVE fps=59 kbps=950 ping=41.5 picture=1920x1080"});
    sent.clear();
    report.Flush(send);
    Check("each line once", sent.empty());
  }
  {
    coop::PeerReport report;
    Check("a line from the other side", report.Received("LIVE fps=12") == "OTHER LIVE fps=12");
    Check("the other side's line is filtered too",
          report.Received("LIVE fps=12 path=C:\\x 203.0.113.9") == "OTHER LIVE fps=12" &&
              report.Received("hello Maxmustermann").empty() && report.Received("OTHER LIVE fps=1").empty() &&
              report.Received("LIVE fps=1\nJOIN x").empty() && report.Received(std::string(5000, 'x')).empty());
    int kept = 0;
    for (int i = 0; i < 5000; ++i) kept += !report.Received("LIVE fps=12").empty();
    Check("no flood from the other side", kept < coop::PeerReport::kMostLines);
  }
  {
    coop::PeerReport report;
    sent.clear();
    for (int i = 0; i < 5000; ++i) report.Add("RATE cut t=1 target=900");
    report.Add("LIVE fps=12");
    report.Flush(send);
    Check("rate cuts leave room for the rest", sent.size() == size_t(coop::PeerReport::kMostCuts) + 1);
  }
  // Which step of which card encoder failed, and nothing of the driver's own text.
  Check("the network's lines whole", [] {
    for (const char* line : {"NET nat=strict stun=yes map=second_router ipv6=no vpn=no", "NET friend nat=normal stun=yes mapped=yes ipv6=yes",
                             "NET help guesses=yes doors=no", "NET code=outdated", "NET map=refused",
                             "NET tried host=2 srflx=2 prflx=0 v6=1 answered=0 heard=0 why=both_strict"}) {
      if (coop::SessionLine(line) != line) return false;
    }
    return true;
  }());
  Check("and nothing else in them", coop::SessionLine("NET nat=203.0.113.9 map=upnp host=203 x=1 port=50000 why=Max") == "NET map=upnp host=203" &&
                                        coop::SessionLine("NET 203.0.113.9:50000").empty() && coop::SessionLine("NET").empty());
  Check("the card encoders' steps",
        coop::SessionLine("ENCODER Microsoft H.264 encoder (software); hardware: giving the encoder the D3D11 device failed "
                          "(0x80004005); encoder output type failed (0xC00D36B4)") ==
            "ENCODER Microsoft (card encoder: giving the encoder the D3D11 device 0x80004005, encoder output type 0xC00D36B4)");
  Check("an unknown step stays unnamed",
        coop::SessionLine("ENCODER Microsoft H.264 encoder (software); hardware: some driver text (0x12)") ==
            "ENCODER Microsoft (card encoder: failed)");
  Check("no card encoder",
        coop::SessionLine("ENCODER Microsoft H.264 encoder (software); hardware: no hardware H.264 encoder") ==
            "ENCODER Microsoft (card encoder: none)");
  Check("a failed picture's step",
        coop::SessionLine("RESTART video: encoder ProcessInput failed (0x887A0005)") ==
                "RESTART video: encoder ProcessInput failed (0x887A0005)" &&
            coop::SessionLine("ERROR video: the frame's buffer failed (0x80004005)") ==
                "ERROR video: the frame's buffer failed (0x80004005)" &&
            coop::SessionLine("ERROR the hardware encoder asks for no input") ==
                "ERROR the hardware encoder asks for no input");
  Check("nothing else with a code",
        coop::SessionLine("ERROR video: C:/Users/Maxmustermann failed (0x887A0005)") == "ERROR other" &&
            coop::SessionLine("ERROR video: 203.0.113.9 failed (0x887A0005)") == "ERROR other" &&
            coop::SessionLine("ERROR video: encoder ProcessInput failed (0x887A0005) x") == "ERROR other");
  Check("a card encoder", coop::SessionLine("ENCODER AMDh264Encoder (hardware)") == "ENCODER AMD hardware");
  std::printf(failed ? "%d failed\n" : "all passed\n", failed);
  return failed != 0;
}
