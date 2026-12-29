"""Runs a host and a guest coop_probe on this PC and passes the codes between them, as two players would by
chat: the host's JOIN code to the guest, the guest's REPLY code back. Prints the code lengths, both CONNECTED
lines and the host's RTT line.

    py -3 test/probe_pair.py [--exe out/build/coop_probe.exe] [--no-stun] [--seconds N] [probe options...]

Other options (--video, --fps=N, --kbps=N) go to both copies. --size=WxH goes to the host only: the guest has to take
the picture's size from the stream (2026-12-16: given to both, it hid that the guest showed a corner of the picture).
--log=<file> is the host's too: two programs in one file would mix their lines.

Guest figures: --figure=<file> goes to the guest only (use a copy or a made-up 1024-byte
file, never a real figure). With --fake-game-write a stand-in game writes the figure back through the host's block
(byte 0x100 flipped) once the host has it; afterwards the file must hold that write and <file>.before-coop the
figure as it was. With --no-figure-save as well (the guest's "Leave my figure as is") the file must stay as it was,
with no backup.
"""
import argparse
import os
import queue
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


FIGURES_BLOCK = "Local\\SkylandersNetworkFigures"  # src/input/network_figures_block.h
# NetworkFiguresBlock's offsets: magic, version, sequence, request, present, figure[1024], written_sequence,
# written[1024].
PRESENT, FIGURE, WRITTEN_SEQUENCE, WRITTEN, BLOCK_SIZE = 16, 20, 1044, 1048, 2072
# Version 2 (the pick in the game): list_sequence, list_count, list[256] of 64 bytes, pick_sequence, pick_index.
LIST_COUNT, LIST, PICK_SEQUENCE, PICK_INDEX, BLOCK_SIZE_V2 = 2076, 2080, 18464, 18468, 18472
# The guest's own lists (NetworkFiguresMarksBlock): marks_game, favourite_count, the first favourite, then the game's part:
# asked, game, change_sequence, and changes[32] of 136 bytes (kind, two places, text).
MARKS_GAME, MARKS_FAVOURITES, FAVOURITES = 1117244, 1117248, 1117600
ASKED, GAME, CHANGE_SEQUENCE, CHANGES, BLOCK_SIZE_MARKS = 1248672, 1248676, 1248680, 1248688, 1253040
FIGURE_SIZE = 1024
FLIPPED = 0x100


def close_windows(pid):
    """WM_CLOSE to every visible window of that process; how many."""
    import ctypes
    from ctypes import wintypes

    u32 = ctypes.WinDLL("user32", use_last_error=True)
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def each(hwnd, _):
        owner = wintypes.DWORD()
        u32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and u32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    u32.EnumWindows(each, 0)
    for hwnd in found:
        u32.PostMessageW(wintypes.HWND(hwnd), 0x0010, 0, 0)  # WM_CLOSE
    return len(found)


def fake_game_write():
    """What the game's skylanders-portal will do on a write to the network figure: the whole figure into
    `written`, then the count up. Returns a line to print."""
    import ctypes
    from ctypes import wintypes

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenFileMappingW.restype = wintypes.HANDLE
    k32.OpenFileMappingW.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR]
    k32.MapViewOfFile.restype = ctypes.c_void_p
    k32.MapViewOfFile.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_size_t]
    k32.UnmapViewOfFile.argtypes = [ctypes.c_void_p]
    k32.CloseHandle.argtypes = [wintypes.HANDLE]
    file_map_all_access = 0xF001F
    handle = k32.OpenFileMappingW(file_map_all_access, False, FIGURES_BLOCK)
    if not handle:
        return "fake game: no figures block (error %d)" % ctypes.get_last_error()
    view = k32.MapViewOfFile(handle, file_map_all_access, 0, 0, BLOCK_SIZE)
    if not view:
        k32.CloseHandle(handle)
        return "fake game: can't map the figures block"
    try:
        block = (ctypes.c_ubyte * BLOCK_SIZE).from_address(view)
        present = int.from_bytes(bytes(block[PRESENT:PRESENT + 4]), "little")
        if present != 1:
            return "fake game: no figure on (present=%d)" % present
        figure = bytearray(block[FIGURE:FIGURE + FIGURE_SIZE])
        figure[FLIPPED] ^= 0xFF
        block[WRITTEN:WRITTEN + FIGURE_SIZE] = list(figure)
        count = int.from_bytes(bytes(block[WRITTEN_SEQUENCE:WRITTEN_SEQUENCE + 4]), "little") + 1
        block[WRITTEN_SEQUENCE:WRITTEN_SEQUENCE + 4] = list(count.to_bytes(4, "little"))
        return "fake game: wrote the figure back (write %d)" % count
    finally:
        k32.UnmapViewOfFile(view)
        k32.CloseHandle(handle)


def open_block(size):
    import ctypes
    from ctypes import wintypes

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenFileMappingW.restype = wintypes.HANDLE
    k32.OpenFileMappingW.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR]
    k32.MapViewOfFile.restype = ctypes.c_void_p
    k32.MapViewOfFile.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_size_t]
    k32.UnmapViewOfFile.argtypes = [ctypes.c_void_p]
    k32.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = k32.OpenFileMappingW(0xF001F, False, FIGURES_BLOCK)
    if not handle:
        return None
    view = k32.MapViewOfFile(handle, 0xF001F, 0, 0, size)
    if not view:
        k32.CloseHandle(handle)
        return None
    block = (ctypes.c_ubyte * size).from_address(view)

    def close():
        k32.UnmapViewOfFile(view)
        k32.CloseHandle(handle)

    return block, close


def fake_game_pick(index):
    """What the game's portal menu does when the guest picks a figure of its list: the index, then the count up.
    Returns a line to print."""
    opened = open_block(BLOCK_SIZE_V2)
    if not opened:
        return "fake game: no figures block"
    block, close = opened
    try:
        count = int.from_bytes(bytes(block[LIST_COUNT:LIST_COUNT + 4]), "little")
        names = []
        for i in range(min(count, 3)):
            raw = bytes(block[LIST + i * 64 + 4:LIST + i * 64 + 64])
            names.append(raw.split(b"\0")[0].decode("utf-8", "replace"))
        block[PICK_INDEX:PICK_INDEX + 4] = list((index & 0xFFFFFFFF).to_bytes(4, "little"))
        seq = int.from_bytes(bytes(block[PICK_SEQUENCE:PICK_SEQUENCE + 4]), "little") + 1
        block[PICK_SEQUENCE:PICK_SEQUENCE + 4] = list((seq & 0xFFFFFFFF).to_bytes(4, "little"))
        return "fake game: list of %d (%s), picked %d" % (count, ", ".join(names), index)
    finally:
        close()


def fake_game_marks(game=None, change=None):
    """The game's side of the guest's own lists: `game` asks for them (1 to 6), `change` = (kind, place, text) is one change
    the guest made. Returns a line to print."""
    opened = open_block(BLOCK_SIZE_MARKS)
    if not opened:
        return "fake game: no figures block with the guest's lists"
    block, close = opened

    def number(at):
        return int.from_bytes(bytes(block[at:at + 4]), "little")

    def put(at, value):
        block[at:at + 4] = list((value & 0xFFFFFFFF).to_bytes(4, "little"))

    try:
        if game is not None:
            put(GAME, game)
            put(ASKED, number(ASKED) + 1)
            return "fake game: asked for the guest's lists for game %d" % game
        kind, place, text = change
        first = bytes(block[FAVOURITES:FAVOURITES + 128]).split(b"\0")[0].decode("utf-8", "replace")
        at = CHANGES + number(CHANGE_SEQUENCE) % 32 * 136
        raw = kind.to_bytes(4, "little") + place.to_bytes(2, "little", signed=True) + b"\xff\xff"
        block[at:at + 136] = list(raw + text.encode("utf-8").ljust(128, b"\0"))
        put(CHANGE_SEQUENCE, number(CHANGE_SEQUENCE) + 1)
        return "fake game: lists for game %d, %d favourites (%s), change %d" % (number(MARKS_GAME), number(MARKS_FAVOURITES), first, kind)
    finally:
        close()


def check_written_back(path, original):
    """The guest's file holds the fake game's write; the backup holds the original."""
    expected = bytearray(original)
    expected[FLIPPED] ^= 0xFF
    with open(path, "rb") as f:
        now = f.read()
    backup_path = path + ".before-coop"
    backup = open(backup_path, "rb").read() if os.path.exists(backup_path) else b""
    if now != bytes(expected):
        return "figure file: NOT written back"
    if backup != original:
        return "figure file: written back, but the backup isn't the original"
    return "figure file: written back, backup ok"


def reader(name, proc, out):
    for raw in proc.stdout:
        out.put((name, raw.rstrip("\r\n")))
    out.put((name, None))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(ROOT, "out", "build", "coop_probe.exe") if os.name == "nt"
                    else os.path.join(ROOT, "out", "linux", "coop_probe"))
    ap.add_argument("--guest-exe", help="another build for the guest (skylanders_coop.exe, an older one)")
    ap.add_argument("--close-guest", type=float, default=None,
                    help="closes the guest's window (--show) this many seconds after the start, as a player does")
    ap.add_argument("--no-stun", action="store_true")
    ap.add_argument("--paste-after", type=float, default=0,
                    help="the host gets the reply code this many seconds late (a slow player)")
    ap.add_argument("--seconds", type=int, default=10)
    ap.add_argument("--figure", help="the guest's figure file (a copy or a made-up one)")
    ap.add_argument("--fake-game-write", action="store_true")
    ap.add_argument("--figures-dir", help="the guest lists these figure files (a scratch copy)")
    ap.add_argument("--fake-game-pick", type=int, default=None,
                    help="on FIGURE LIST the stand-in game picks this index of the guest's list")
    ap.add_argument("--fake-game-marks", type=int, default=None, metavar="GAME",
                    help="with --figures-dir: the stand-in game asks for the guest's own lists for this game (1 to 6), makes the "
                         "first figure the last played one and \"Probe\" a favourite; both have to be in the folder's files then")
    ap.add_argument("--no-figure-save", action="store_true",
                    help="the guest's add-on drops the writes: the file must stay as it was, with no backup")
    ap.add_argument("--pad-script", help="the guest's scripted pad (coop_probe join --pad-script=)")
    ap.add_argument("--kill-host", type=float, default=None,
                    help="kill the host this many seconds after the start: a dropped connection, the guest must say "
                         "ENDED connection ..., not the host's planned end")
    ap.add_argument("--end-host", type=float, default=None,
                    help="write the launcher's END (its Kick) to the host this many seconds after the start: the guest "
                         "must say ENDED the host ended the session, no drop")
    ap.add_argument("--guest-no-hevc", action="store_true",
                    help="--no-hevc for the guest only: a guest without an HEVC decoder (the host offers H.265)")
    ap.add_argument("--guest-log", help="a log file for the guest (--log= is the host's)")
    args, passthrough = ap.parse_known_args()

    original = None
    if args.figure:
        with open(args.figure, "rb") as f:
            original = f.read()
    extra = (["--no-stun"] if args.no_stun else []) + passthrough
    common = dict(stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
    host = subprocess.Popen([args.exe, "host", "--seconds=%d" % args.seconds] + extra, **common)
    guest_figure = ["--figure=" + args.figure] if args.figure else []
    if args.figures_dir:
        guest_figure.append("--figures-dir=" + args.figures_dir)
    if args.no_figure_save:
        guest_figure.append("--no-figure-save")
    if args.pad_script:
        guest_figure.append("--pad-script=" + args.pad_script)
    if args.guest_no_hevc:
        guest_figure.append("--no-hevc")
    if args.guest_log:
        guest_figure.append("--log=" + args.guest_log)
    guest_extra = [a for a in extra if not a.startswith(("--size=", "--log="))]
    guest = subprocess.Popen([args.guest_exe or args.exe, "join"] + guest_extra + guest_figure, **common)
    lines = queue.Queue()
    marks_said = []
    for name, proc in (("host", host), ("guest", guest)):
        threading.Thread(target=reader, args=(name, proc, lines), daemon=True).start()

    deadline = time.time() + args.seconds + args.paste_after + 90
    ended = set()
    result = 0
    data_came = None
    late_reply = None  # --paste-after: when the host gets the reply code, and the code
    list_sent = list_came = None  # --figures-dir: the host has to get the whole list (Core of Light #283)
    kill_at = time.time() + args.kill_host if args.kill_host is not None else None
    end_at = time.time() + args.end_host if args.end_host is not None else None
    planned_end = False
    close_at = time.time() + args.close_guest if args.close_guest is not None else None
    while len(ended) < 2 and time.time() < deadline:
        if end_at is not None and time.time() >= end_at:
            end_at = None
            if host.poll() is None:
                host.stdin.write("END" + chr(10))
                host.stdin.flush()
                print("host: END written (--end-host)")
        if close_at is not None and time.time() >= close_at:
            close_at = None
            print("guest: %d windows told to close (--close-guest)" % close_windows(guest.pid))
        if kill_at is not None and time.time() >= kill_at:
            kill_at = None
            if host.poll() is None:
                host.kill()
                print("host: killed (--kill-host)")
        if late_reply and time.time() >= late_reply[0]:
            print("host: gets the reply code now")
            host.stdin.write(late_reply[1])
            host.stdin.flush()
            late_reply = None
        try:
            name, line = lines.get(timeout=1)
        except queue.Empty:
            continue
        if line is None:
            ended.add(name)
            continue
        if line.startswith("JOIN "):
            print("host: JOIN code, %d characters" % len(line[5:]))
            guest.stdin.write(line[5:] + "\n")
            guest.stdin.flush()
        elif line.startswith("REPLY "):
            print("guest: REPLY code, %d characters" % len(line[6:]))
            late_reply = (time.time() + args.paste_after, line[6:] + "\n")
        else:
            print("%s: %s" % (name, line))
            if line.startswith("ERROR"):
                result = 1
            if name == "guest" and line.startswith("FIGURE LIST_SENT "):
                list_sent = int(line.split()[-1])
            if name == "host" and line.startswith("FIGURE LIST "):
                list_came = int(line.split()[-1])
            if name == "host" and line.startswith("FIGURE DATA "):
                data_came = int(line.split()[-1])
            if name == "guest" and line == "ENDED the host ended the session":
                planned_end = True
            if name == "host" and line.startswith("FIGURE LIST ") and args.fake_game_pick is not None:
                print(fake_game_pick(args.fake_game_pick))
            if name == "host" and line.startswith("FIGURE LIST ") and args.fake_game_marks:
                print(fake_game_marks(game=args.fake_game_marks))
            if name == "host" and line.startswith("FIGURE MARKS ") and args.fake_game_marks:
                print(fake_game_marks(change=(1, -1, "Probe")))
                print(fake_game_marks(change=(4, 0, "")))
            if name == "guest" and line.startswith("FIGURE MARK "):
                marks_said.append(line.split()[-1])
            if name == "host" and line == "FIGURE ON" and args.fake_game_write:
                print(fake_game_write())
    for name, proc in (("host", host), ("guest", guest)):
        try:
            code = proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            code = "killed"
        if code != 0 and not (name == "host" and args.kill_host is not None):
            # A crash shows as a Windows status code (0xC0000005 = access violation).
            print("%s: exit %s" % (name, hex(code & 0xFFFFFFFF) if isinstance(code, int) else code))
            result = 1
    if len(ended) < 2:
        print("timeout")
        result = 1
    if args.figures_dir and data_came != list_came:
        print("what the figures hold: %s of %s came" % (data_came, list_came))
        result = 1
    if args.figures_dir and (not list_sent or list_sent != list_came):
        print("the guest's figure list: %s sent, %s came" % (list_sent, list_came))
        result = 1
    if args.fake_game_marks:
        path = os.path.join(args.figures_dir, "portal_menu_favourites_p1.txt")
        text = open(path, encoding="utf-8").read().split("\n") if os.path.exists(path) else []
        wanted = ["NOT_SAVED"] * 2 if args.no_figure_save else ["SAVED"] * 2
        print("the guest's lists: %s, favourites now %s" % (marks_said, [t for t in text if t]))
        if marks_said != wanted or ("Probe" in text) == bool(args.no_figure_save):
            result = 1
    if args.end_host is not None and not planned_end:
        print("the guest did not hear of the planned end")
        result = 1
    if args.fake_game_write and original is not None and args.no_figure_save:
        with open(args.figure, "rb") as f:
            same = f.read() == original
        backup = os.path.exists(args.figure + ".before-coop")
        print("figure file: %s, %s" % ("unchanged" if same else "CHANGED", "a backup was made" if backup else "no backup"))
        if not same or backup:
            result = 1
    elif args.fake_game_write and original is not None:
        verdict = check_written_back(args.figure, original)
        print(verdict)
        if "backup ok" not in verdict:
            result = 1
    return result


if __name__ == "__main__":
    sys.exit(main())
