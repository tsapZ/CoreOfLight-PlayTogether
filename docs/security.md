# Security (review 2026-12-13)

The code is open source, so everything here assumes the other side knows the protocol and runs its own build. Two
roles: the host (runs the game) and the guest (sees it, sends a pad and maybe a figure). Either one can be the bad
side: a friend's PC with a changed add-on, or a stranger who got hold of a code.

## Who can connect

- Nothing listens before a session: the add-on opens its UDP ports only while a code is out, and ICE drops every
  packet without the session's user name and password, which only the two codes carry.
- The DTLS certificate fingerprint is in the code, so a connection is encrypted and tied to the code that was
  pasted. Someone in between (the chat, a router) has to change the code itself to get in the middle.
- A join code alone gets nobody in: the host pastes one reply, from the friend they chose. A join code posted
  in public only invites replies, and the host decides which one to paste.
- A code holds the player's addresses (public and local IPs). The screens say so: share it with the friend only.

## The router's port and strict routers (2026-12-24)

- The add-on asks the home router to open one port, its own UDP port, and nothing else (`src/net/router_port.cpp`). It asks
  when a code is made, for ten minutes at a time, and closes the port at the end; if the launcher ends the add-on hard,
  the port closes by itself within ten minutes. A router that opens ports only for good is left alone; since some
  say yes to ten minutes and keep the port for good, the rule is read back, and closed at once when it doesn't say it ends
  within them. The same for a router that grants longer than asked. A packet that comes
  in through the port still needs the session's user name and password (above).
- A router's answers are untrusted: only the gateway's own address is listened to and connected to, sizes are limited,
  redirects aren't followed, a description can't point to another device. `test/router_port_test.cpp` feeds the readers
  cut, malformed and 200,000 randomly damaged answers.
- It looks first whether the router has a rule for the port already, and takes another port then: somebody's saved rule
  is neither replaced nor closed. Every port asked for is closed at the end, also when the answer never came. A port
  that may have gone to another PC meanwhile (a missed renewal) is closed only if the router still has it as this PC's.
- A code says where packets go, so a bad one could name somebody else's address: ICE's own checks go to each of its 16
  addresses, one every few seconds. The extra packets go to one address of the internet only, for about a minute:
  60 packets of 20 bytes a second when the code says "strict router", 5 a second to the 128 nearest ports when it
  doesn't, and 80 checks of about 100 bytes a second from a PC that is behind a strict router itself.
- A side door passes on only what comes from the friend's address in the code, and only to the connection itself.
- The `NET` lines hold known words and small numbers, so a problem report has no address in it.

## What a bad guest can do, and what stops it

| Sends | Lands in | Guard |
|---|---|---|
| Pad state (16 bytes) | the game's network pad, player 2 | The size is checked. The pad is mute outside play (title, menus, loads). Since 2026-12-13 it opens nothing of the host's: not the settings menu (quit, restart, cheats, settings), not the player menu (who is player 1); the host's own screens (settings, player menu, achievements, problem note, portal check and overview) skip it. It keeps the game's buttons and its own portal menu. |
| A figure (1024 bytes) | the software portal, first free slot, no file on the host | Exactly 1024 bytes. The game's own checks run on the data. The host's game polls the block every 100 ms, so a flood of on/off swaps is at most 10 a second. |
| Pings, acknowledgements | the host's measurements | Since 2026-12-13 the lists keep at most 2^20 samples and the send times only the last 1024, so a flood can't grow them. |
| Its own data channels | nothing | The host only reads the channels it opened. |

The guest's portal menu lists the host's figure library (like a friend on the couch). It also
shows the guest's own figures: the guest's add-on sends a list (file names and figure types, no figure data), and a
figure's 1024 bytes go over only when the guest picks it. The list's names are the guest's file names, so the
host sees them: the join screen says so.

## What a bad host can do, and what stops it

| Sends | Lands in | Guard |
|---|---|---|
| Pictures (H.264) | Microsoft's decoder | Since 2026-12-13 the queue holds a second; beyond it, it is dropped and the guest waits for a key frame. Decoder bugs themselves are Windows', kept up to date by Windows Update. |
| Sound (Opus) | libopus | The queue holds half a second. libopus is fuzzed upstream. |
| Figure writes (1024 bytes) | the guest's figure file | Refused when blocks 0 and 1 (serial and type) differ: the host can only change that figure's progress, never swap the figure. The file as it was is kept once per session (`<file>.before-coop`). "Don't save progress on my figure" drops every write. |

The host can still write nonsense progress into the guest's figure (it plays it, after all). The backup covers
that, and saving is the guest's choice when joining.

## The codes

- Only the add-on parses a code. The launcher first strips everything below a space and passes a text only if it
  looks like a code (`SKJ`/`SKR`, a digit, a dot, base64url); it goes to the add-on's stdin, never onto a command line.
- The compact form (`SKJ3.`) is unpacked with a bounds check per field, at most 16 candidates, ICE characters only.
  Since 2026-12-13 a code over 16 KiB is refused before decoding (the `SKJ1.` form carries a whole SDP).
- The add-on never prints anything the other side sent as it came (no labels, no names), so a peer can't fake a status
  line (`CONNECTED`, `ENDED`) for the launcher. The one thing that comes from there, the player's name and picture
  (`src/who.h`, since 2026-12-16), is at most 32 bytes of UTF-8 without control, line and direction characters, goes to
  the launcher as hex (`PEER <id> <variant> <hex>`), and only the first one of a session counts. The picture is a figure
  number: the launcher draws its own picture of it, no picture data goes over the line.
- What a player sends of themselves is the name they typed into their launcher profile and that profile's figure
  picture, never the Windows name; a switch on the co-op screen turns it off (then nothing is sent).

## The host's PC

- The picture is the game's window only (the game's own finished picture, or Windows.Graphics.Capture on that window,
  never a screen), and the sound
  is the game's process only (process loopback). Other windows, notifications and programs never go out.
- The shared blocks (`Local\SkylandersNetworkPad`, `Local\SkylandersNetworkFigures`, and the pictures'
  `Local\ReXGlueFrameShare.<process id>.<0 to 2>`) are in the user's own session: only programs of the same user can open them
  (such a program could take the game's window with Windows' own capture as well). The game checks their magic and version.
