# Twin Snakes Recomp

[![release](https://img.shields.io/github/v/release/gminustwo/mgs-snakes?filter=v%2A&sort=semver&display_name=tag&label=release&color=orange)](https://github.com/gminustwo/mgs-snakes/releases/latest)
[![downloads](https://img.shields.io/github/downloads/gminustwo/mgs-snakes/total?label=downloads&color=brightgreen)](https://github.com/gminustwo/mgs-snakes/releases)
[![Patreon](https://img.shields.io/badge/Patreon-support-F96854?logo=patreon&logoColor=white)](https://www.patreon.com/rengar1)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-support-FF5E5B?logo=kofi&logoColor=white)](https://ko-fi.com/rengar12707)
[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-support-FFDD00?logo=buymeacoffee&logoColor=black)](https://buymeacoffee.com/rengar)

A static recompilation of **Metal Gear Solid: The Twin Snakes** (GameCube) for PC.

The game's own PowerPC code (`main.dol` and the game module `mgso.rel` it links at start) is
translated to C++ ahead of time and runs on a native runtime that stands in for the console's
hardware. **No game data is included**: you need your own disc images of the USA release
(`GGSEA4`, revision 0, discs 1 and 2), for the downloads as for your own build.

> Status: in development. The game boots and plays (disc 1 so far tested up to Ocelot's torture),
> with sound, widescreen, the port's menu, Discord Rich Presence and RetroAchievements. There are
> no downloads yet.

## Building (Windows)

Requirements: Visual Studio 2022 Build Tools (C++), CMake 3.25+, Ninja, clang-cl (LLVM).

```powershell
# 1. Build: recompiles the game straight from your disc 1 image (RVZ, WIA, ISO or GCM)
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Disc "<your Twin Snakes disc 1.rvz>"

# 2. Run
build\windows\mgs_snakes.exe --disc "<your Twin Snakes disc 1.rvz>"
```

The code generated from your disc ends up in `build/` and is yours alone: never share it.
`tools\rvz.py` (Python + libzstd) can extract a disc or convert it to ISO.

## Building (Linux)

Requirements: clang, lld, CMake 3.25+, Ninja, git, and SDL3's build dependencies (X11, Wayland,
xkbcommon, ALSA / PulseAudio / PipeWire, udev and D-Bus development packages).

```bash
tools/build_linux.sh --disc "<your Twin Snakes disc 1.rvz>"     # -> build/linux/mgs_snakes
```

On a Steam Deck the game asks SteamOS for full CPU speed while it runs (F1, DISPLAY ->
PERFORMANCE, "Full CPU speed", on by default) and puts the old setting back when it quits:
SteamOS otherwise keeps the CPU near its base clock, and busy places run at 30 fps.

## Reporting a problem

Open an issue on the [Issues](../../issues/new/choose) page and pick **Bug report** (or **Feature
request** for an idea): the form asks for what helps. Please check the open issues first, and
report one problem per issue. What to have at hand:

- **The version**: under the menu's title (F1, or the controller's Back / Select), e.g.
  "VERSION 0.1.0". Newer versions may already fix it: the menu offers updates at the top of its
  first page.
- **What happened and where**: the area (or menu, cutscene, codec call) and the moment, whether
  it happens every time, and how to get there.
- **The session log (required)**: a bug report needs the log of the play session where the
  problem happened. Every start writes a new one, named by the date and time it started, so if
  you started the game again afterwards, the newest log is from that later start: pick the right
  one by its date and time, and drag it into the issue. It's in:
  - Windows: `user\logs` next to `mgs_snakes.exe`
  - Steam Deck / Linux: `~/.local/share/Twin Snakes Recomp/logs`

  It lists your settings, the frame rate every 30 seconds, and what the game was doing in a
  freeze or a crash. It also shows folder paths, which can include your user name: edit those
  out if you like.
- **Your setup**: the controller (and whether Steam starts the game), your display and aspect
  ratio, a texture pack if you use one, your CPU and graphics card.
- **A screenshot or a short video** for anything you can see.

## How it works

- `src/recompiler`: finds the functions of `main.dol` and of the module (`shared/mgso.rel`,
  linked here at the addresses the game gives it) without symbols, and writes one C++ function
  per PowerPC function.
- `src/runtime`: the console's hardware (CPU state, memory and the virtual memory the game pages
  from ARAM, video, disc drive, controllers, memory card, audio DSP), rendering through
  [Aurora](https://github.com/encounter/aurora), the menu, save states, mods and the updater.

Built on [Red Two](https://github.com/gminustwo/red_two), the Rogue Leader recompilation: its
recompiler and runtime are this project's base.

## Legal

Twin Snakes Recomp is not affiliated with or endorsed by Konami, Silicon Knights or Nintendo.
It contains no game code or data: you supply your own discs. Licensed under the MIT license (see
`LICENSE`); third-party libraries keep their own licenses.
