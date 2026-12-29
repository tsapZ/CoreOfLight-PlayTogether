# Core of Light: Play together

The program behind *Play together* in [Core of Light](https://github.com/tsapZ/SkylandersCoreOfLight), the launcher for the PC ports of
six Skylanders games. One player runs the game, a friend joins from their own PC over the internet, sees and hears it, plays along with
their own controller and can bring their own figures.

There is nothing to download here: the launcher has it on board. How to use it: [Play together](https://github.com/tsapZ/SkylandersCoreOfLight/blob/main/docs/play-together.md).

## How it works

- **No server in between.** The host makes a code, the friend sends one back, and the two PCs connect directly (WebRTC data and media
  channels over [libdatachannel](https://github.com/paullouisageneau/libdatachannel)). Everything between them is encrypted.
- **Picture:** the game's window only, as H.264 through the graphics card's encoder, up to 6 Mbit/s over the internet and up to
  20 Mbit/s in one home network. It goes down by itself when the line is slower.
- **Sound:** the game's own sound only, as Opus.
- **Controller:** the friend's controller goes to the game as one more controller.
- **Figures:** the friend can put their own figure file on the host's portal. Its progress comes back into their file.

## How the two PCs find each other

Cloudflare's public STUN service tells a PC its own public address, nothing else runs over it.

- The home router is asked to open one UDP port (PCP, NAT-PMP, UPnP) for ten minutes at a time. It is closed at the end of the session.
  `--no-router`, or `SKYLANDERS_COOP_NO_ROUTER=1` in the environment, leaves the router alone.
- Strict routers (another port for every target) are recognized, and both sides try many ports for a moment.
- Two strict routers with no port to open, or a network that lets no UDP out, stay impossible without a server in between.

What a bad friend or a stranger could try, and what stops it: [docs/security.md](docs/security.md).

## Build (Windows)

    git clone --recursive https://github.com/tsapZ/CoreOfLight-PlayTogether.git
    build.cmd

It needs Visual Studio 2022 with the C++ tools, everything else is a submodule. `out\build\skylanders_coop.exe` is the program,
`coop_probe.exe` the same with switches for measuring. The tests lie next to them (`*_test.exe`), `py -3 test\probe_pair.py` plays host and
friend on one PC.

The guest's side also runs on Linux: [docs/linux.md](docs/linux.md) (`tools/build_linux.sh`). The player's own FFmpeg decodes the
picture there, nothing of it is in here. Hosting from Linux isn't there yet.

## License

[MIT](LICENSE). The libraries have their own: libdatachannel and libjuice (MPL-2.0, one file of libjuice is changed while building, see
`cmake/PatientIce.cmake`), Mbed TLS (Apache-2.0), Opus and libsrtp (BSD), usrsctp (BSD), plog (MIT), SDL (Zlib).

This is a fan project. It is not connected to Activision or Toys for Bob, and there is no game code or artwork in it.
