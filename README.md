<p align="center">
    <img height="200px" src="assets/icon/256.png" />
</p>

<h1 align="center">Xenia Edge — libretro core</h1>

This is a libretro core for [Xenia Edge](https://github.com/has207/xenia-edge),
forked from [DanP142's work](https://github.com/danprice142/xenia-edge-libretro).
It builds the emulator as a single `xenia_edge_libretro` library that RetroArch
loads like any other core.

It works across RetroArch versions rather than against one: every frontend
capability it uses is probed for and has a fallback, so an older build that
lacks a callback gets the fallback instead of a broken core.

**This project is written with [Claude Code](https://claude.com/claude-code),
Anthropic's agentic coding tool.** Commits carry a `Co-Authored-By` trailer
saying so, and every change is reviewed and tested against real games before it
ships.

[![CI](https://github.com/Tharwidu/xenia-edge-libretro/actions/workflows/CI.yml/badge.svg?branch=ra175-compat)](https://github.com/Tharwidu/xenia-edge-libretro/actions/workflows/CI.yml)

**[Download the latest build](https://github.com/Tharwidu/xenia-edge-libretro/releases)** — Windows x64 and Linux x64.

## What this is, and is not

- **Not a new emulator.** Emulation behaviour, compatibility and performance are
  upstream xenia-edge's. Bugs in a game are almost always upstream bugs.
- **Headless by design.** There is no xenia window and no ImGui dialog stack, so
  the core answers the 360's own system dialogs itself — message boxes, the
  storage-device picker, sign-in, and the virtual keyboard. Those answers are
  steerable; see *Configuring*.
- **A personal build.** It is not on the libretro buildbot and is not distributed
  through RetroArch's core downloader. Releases here are the channel.

## Install

Download the zip for your platform and copy the pieces where RetroArch expects
them:

```
xenia_edge_libretro.dll  ->  RetroArch\cores\
xenia_edge_libretro.info ->  RetroArch\info\
config\ (folder)         ->  merge into RetroArch\config\
```

The `config` folder holds a per-core override that stops the left analog stick
doubling as the d-pad — otherwise the stick scrolls menus while you walk. A core
cannot set that itself; there is no libretro call for it. Merge the folder in
rather than replacing your own.

Rendering is Vulkan on every platform, so the GPU and its driver need Vulkan
support. Releases up to v0.4.3 also shipped a `D3D12` folder; upstream removed
that backend in December 2026 and the folder can be deleted.

On Linux, keep `libSDL3.so.0` beside the `.so` — the core resolves it through an
`$ORIGIN` rpath.

## The console's achievement sound and icon

Achievement popups work out of the box, silently and with a plain icon. For the
Xbox 360's own sound, logo and trophy, add Microsoft's last system update, which they
still offer: download
[SystemUpdate_17559_USB.zip](https://download.microsoft.com/download/8/f/4/8f456817-e264-4207-9b95-6efc990fee98/SystemUpdate_17559_USB.zip)
(111 MB, from microsoft.com) and put the zip, unopened, in `system/xenia/`. The
next game you start takes the three files it needs into
`system/xenia/achievement/`; the zip can be deleted after that. The files are
Microsoft's, so this core does not include them.

To use your own instead, put `popup.wav` (16-bit), `logo.png` and `icon.png` in that folder.

## Content formats

| Format | How to launch it |
|---|---|
| ISO (XGD2/XGD3) | the `.iso` directly |
| GOD / SVOD | the extension-less package header file, with its `.data` folder beside it |
| XBLA / STFS | the package file directly |
| ZAR | the `.zar` directly |

Because GOD and XBLA packages have no file extension, frontends that filter by
extension cannot see them. Drop a **`.x360` pointer file** next to your library
instead: a one-line text file containing the absolute path to the package
header. The core follows it.

## Configuring

Three separate mechanisms change how a game runs, and two of them involve files
called "config":

| | What it reaches | Where |
|---|---|---|
| Core options | the exposed settings | RetroArch's own config |
| xenia config | every xenia setting | `system/xenia/` |
| Game patches | guest memory, not settings | `<save dir>/patches/` |

Which one wins, how per-title overrides work, and the traps that waste the most
time are documented in **[docs/libretro-configuration.md](docs/libretro-configuration.md)**.
Two worth knowing before you start:

- A per-game `.opt` file **replaces** your global core options rather than
  merging with them, so anything it omits falls back to the *core's* default.
- An option absent from `retroarch-core-options.cfg` likewise takes the core
  default, not whatever you set globally.

## Compatibility

Verified on Windows with earlier releases: Zuma, Viva Piñata, Sonic Unleashed, Halo: Reach, Fable II
(including DLC) and Skate 2 — covering ISO, GOD/SVOD and XBLA/STFS containers,
boot to gameplay.

The same set runs on Linux **except Fable II**, which never presents a frame
there. That failure reproduces on the standalone emulator with this core removed
entirely, so it is an upstream Linux issue rather than a packaging one.

Achievement unlocks show a popup at the bottom of the picture (option
*Achievement Popups*). Multiplayer stays on the local network unless *Online
Play* is set to Internet.

Save states are not supported — xenia has no save-state implementation to expose.

## Building

Linux:

```sh
python3 xenia-build.py slang
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DXENIA_BUILD_LIBRETRO=ON -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
python3 -c "import importlib.util as u; s=u.spec_from_file_location('xb','xenia-build.py'); \
m=u.module_from_spec(s); s.loader.exec_module(m); m.generate_version_h('build')"
ninja -C build xenia-libretro
```

The result is `build/bin/Linux/xenia_edge_libretro.so`. Windows builds go
through `.github/workflows/libretro-release.yml` (clang-cl, static CRT), which
also produces the redistributable zips.

## Per-game compatibility

How a given title behaves, and the settings it needs, is a property of the
emulator rather than this core. The community tracker for that is
[xenia-canary/game-compatibility](https://github.com/xenia-canary/game-compatibility);
game patches live in
[xenia-canary/game-patches](https://github.com/xenia-canary/game-patches) and
this core can apply them — see the configuration doc above.

## Credits

The emulator is [Xenia Edge](https://github.com/has207/xenia-edge), itself built
on the work of Ben Vanik and the Xenia contributors. The libretro front end is
[DanP142's](https://github.com/danprice142/xenia-edge-libretro); this repository
is a fork of it.

Released under the BSD license; see [LICENSE](LICENSE).

This project is not affiliated with or endorsed by the Xenia project, and not
affiliated with Microsoft. Xbox 360 and Xbox LIVE are trademarks of Microsoft
Corporation. Please do not take support requests for this core to Xenia's
channels — open an issue here instead.
