"""cancel_test.py [--windows] [--folder=<build folder>]: does the players' add-on end by itself, and soon, when Core of Light
asks it to ("END", then the pipe closes; its coop_ui.cpp, Addon::AskToEnd), and when Core of Light is gone (only the closed
pipe)? Core of Light waits 800 ms before it ends the program by force, and a program ended that way leaves the port open that
it had the home router open.

One state after the other, as the host and as the friend. Every add-on has a stand-in router (fake_router) that says which
ports are open: one while it runs, none once it is gone. Everything stays on this PC: no STUN server, and the real router
isn't asked. The playing host shares a window off the screen (coop_window_standin). The friend's later states open its
window, so only with --windows and not while somebody uses the PC. Exit code 0 when all pass. Standard library only.
"""
import os
import subprocess
import sys
import threading
import time

MOST_MS = 800
ENV = dict(os.environ, SKYLANDERS_COOP_NO_ROUTER="1")


class Program:
    def __init__(self, exe, *args):
        self.p = subprocess.Popen([exe, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True, bufsize=1, env=ENV)
        self.lines = []
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for line in self.p.stdout:
            self.lines.append(line.rstrip("\n"))

    def wait(self, start, seconds=30):
        until = time.time() + seconds
        while time.time() < until:
            for line in self.lines:
                if line.startswith(start):
                    return line
            time.sleep(0.02)
        raise SystemExit("no line '%s': %s" % (start, [x[:60] for x in self.lines]))

    def kill(self):
        if self.p.poll() is None:
            self.p.kill()
        self.p.wait()


class Addon(Program):
    routers = 0

    def __init__(self, folder, exe, *args, way="upnp"):
        Addon.routers += 1
        ip = "127.60.%d.254" % Addon.routers
        self.router = Program(os.path.join(folder, "fake_router.exe"), ip, way)
        self.router.wait("READY")
        super().__init__(os.path.join(folder, exe), *args, "--no-stun", "--test-router=" + ip)

    def give(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()

    def end(self, say):
        """How many ms until it was gone; None when it had to be ended."""
        start = time.perf_counter()
        if say:
            self.p.stdin.write("END\n")
        self.p.stdin.close()
        try:
            self.p.wait(5)
        except subprocess.TimeoutExpired:
            self.p.kill()
            return None
        return (time.perf_counter() - start) * 1000

    def kill(self):
        super().kill()
        self.router.kill()


def main():
    folder = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "out", "build")
    for a in sys.argv[1:]:
        if a.startswith("--folder="):
            folder = a[9:]
    windows = "--windows" in sys.argv
    player, probe = "skylanders_coop.exe", "coop_probe.exe"
    # A game that isn't there: the host waits for its window once connected.
    nobody = ("host", "--no-log", "--game=no_such_game_for_this_test.exe", "--window-wait=60")
    failed = 0

    def check(what, addon, said=None, say=True, port=True):
        nonlocal failed
        # A friend who has no code yet has no connection either, and so no port.
        opened = not port
        for _ in range(60):
            opened = opened or any(x.startswith("OPEN ") for x in addon.router.lines)
            if opened:
                break
            time.sleep(0.05)
        ms = addon.end(say)
        time.sleep(0.2)
        last = addon.router.lines[-1]
        ok = (ms is not None and ms <= MOST_MS and (said is None or said in addon.lines) and opened and
              (not port or last == "CLOSE 0"))
        failed += not ok
        print("%s %s%s: %s, the router: %s%s" % (
            "ok  " if ok else "FAIL", what, "" if say else ", Core of Light is gone", "had to be ended" if ms is None else "%d ms" % ms,
            last, "" if ok else " " + str([x[:60] for x in addon.lines[-4:]])), flush=True)
        addon.kill()

    def pair(host_args, guest_exe=probe, *guest_args, **options):
        host = Addon(folder, player, *host_args, **options)
        guest = Addon(folder, guest_exe, "join", *guest_args)
        guest.give(host.wait("JOIN ")[5:])
        host.give(guest.wait("REPLY ")[6:])
        return host, guest

    by = "ENDED by the launcher"
    for way in ("upnp", "pcp", "pmp"):
        host = Addon(folder, player, *nobody, way=way)
        host.wait("JOIN ")
        check("host, waits for the reply code (%s)" % way, host)

    # A reply code from somebody who is gone: the host tries for a minute.
    for say in (True, False):
        host, guest = Addon(folder, player, *nobody), Addon(folder, probe, "join")
        guest.give(host.wait("JOIN ")[5:])
        reply = guest.wait("REPLY ")[6:]
        guest.kill()
        host.give(reply)
        time.sleep(1.5)
        check("host, tries to connect", host, by, say)

    # The connection check runs for three seconds after CONNECTED, before its CHECK line.
    for say in (True, False):
        for after in (0.05, 1.5):
            host, guest = pair(nobody)
            host.wait("CONNECTED")
            time.sleep(after)
            early = not any(x.startswith("CHECK ") for x in host.lines)
            check("host, %.2f s into the connection check%s" % (after, "" if early else " (TOO LATE)"), host, by, say)
            failed += not early
            guest.kill()

    for say in (True, False):
        host, guest = pair(nobody)
        host.wait("WAITING")
        check("host, connected, waits for the game", host, by, say)
        guest.kill()

    # Playing: "END" ends it. Core of Light gone doesn't, the friends play on; the game's end does.
    game = Program(os.path.join(folder, "coop_window_standin.exe"))
    host, guest = pair(("host", "--no-log", "--game=coop_window_standin.exe", "--window-wait=60"))
    host.wait("CAPTURE ")
    time.sleep(2)
    check("host, playing", host, by)
    guest.kill()
    host, guest = pair(("host", "--no-log", "--game=coop_window_standin.exe", "--window-wait=60"))
    host.wait("CAPTURE ")
    time.sleep(1)
    host.p.stdin.close()
    time.sleep(1.5)
    on = host.p.poll() is None
    game.kill()
    try:
        host.p.wait(5)
        time.sleep(0.2)
    except subprocess.TimeoutExpired:
        on = False
    ok = on and host.router.lines[-1] == "CLOSE 0"
    failed += not ok
    print("%s host, playing, Core of Light is gone: goes on until the game ends, the router: %s" % (
        "ok  " if ok else "FAIL", host.router.lines[-1]), flush=True)
    host.kill()
    guest.kill()

    guest = Addon(folder, player, "join", "--no-log")
    time.sleep(1)
    check("friend, waits for the join code", guest, port=False)

    if windows:
        for say in (True, False):
            host, guest = Addon(folder, player, *nobody), Addon(folder, player, "join", "--no-log")
            guest.give(host.wait("JOIN ")[5:])
            guest.wait("REPLY ")
            time.sleep(1)
            check("friend, waits for the host", guest, by, say)
            host.kill()
        host, guest = pair(nobody, player, "--no-log")
        guest.wait("STREAM")
        time.sleep(1)
        check("friend, connected", guest, by)
        host.kill()
    print("%d failed" % failed if failed else "all passed" + ("" if windows else " (without the friend's window)"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
