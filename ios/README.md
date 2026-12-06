# Twin Snakes Recomp on iOS

This fork adds an iOS/iPadOS build of Twin Snakes Recomp. It targets iPhone, iPad and the
iPhone Duo, runs on iOS 27.2 or newer, and is built as an unsigned arm64 IPA from the user's own
GameCube discs.

The game code is recompiled ahead of time. The iOS app needs **no JIT**, no dynamic code
generation and no interpreter entitlement: the PowerPC game code is translated to C++ at build
time and compiled into the app as normal ARM64 code.

## Requirements

- macOS with full **Xcode 27.2** (not only the command line tools)
- iOS 27.2 SDK
- CMake 3.25+
- Ninja, or Make as a fallback
- Python 3

## Build

From the repository root:

```bash
tools/build_ios.sh --disc "<your Twin Snakes disc 1.rvz>"
# -> build/TwinSnakesRecomp-v<version>-ios-arm64.ipa
```

Without `--disc`, the script uses the first `assets/*Disc 1*` image. Options:

```text
--disc <path>        USA disc 1
--disc-eu <path>     Europe disc 1, built into the same IPA
--disc-jp <path>     Japan disc 1, built into the same IPA
--out <file.ipa>     output path
--host-recomp <bin>  use an existing macOS mgsrecomp
--build-dir <dir>    iOS build tree (default build/ios)
--config <name>      Release (default) or Debug
--clean              remove the iOS build tree first
--configure          force a CMake reconfigure
-D<option>=<value>   extra CMake option for the iOS configure
```

The IPA is unsigned. Install it with SideStore, AltStore, Sideloadly, TrollStore or another tool
that signs it on the device. The IPA contains the recompiled code and the port's assets, but
**no game data**: the user supplies disc 1 and disc 2.

## Why it works

The iOS build is not an emulator and does not translate code while it runs.

1. `tools/build_ios.sh` builds a macOS `mgsrecomp`.
2. `mgsrecomp` reads the user's disc and writes C++ functions for the game's PowerPC code.
3. CMake cross-compiles that generated code and the runtime for iOS arm64.
4. Aurora's Metal renderer runs through the iOS Dawn/Metal backend.
5. SDL3 provides the iOS window, touch events, audio, gamepads and text input.
6. The result is a normal signed/unsigned `.app`; the IPA is only a zip of `Payload/*.app`.

This is why no JIT entitlement is involved. The recompiled game is ordinary native code in the
app's executable; no executable memory is generated at runtime.

## iOS-specific pieces

| Area | What it does |
|---|---|
| `CMakeLists.txt` | iOS branch: arm64, iOS 27.2, static SDL3, prebuilt Dawn `ios-arm64`, flat app bundle, icons/font staging |
| `ios/Info.plist.in` | full-screen landscape app, Files sharing, controller support, launch screen, icon keys |
| `ios/bridge.mm` | native Files disc picker, `NSURLSession` HTTP, iCloud backup exclusion, screen/aspect helpers |
| `src/runtime/memory.cpp` | Apple shared-memory setup with a temp-file fallback (see LiveContainer below) |
| `src/runtime/gfx/touch.cpp` | on-screen controls, safe-area layout, resize/fold handling, controller hiding |
| `src/runtime/gfx/menu.cpp` | resume button, safe-area menu panel, FPS position/margin |
| `src/runtime/main.cpp` | `SDL_main`, Documents paths, iOS close/reopen restart |
| `src/runtime/settings.cpp` | iOS defaults: 16:9, 960p, GameCube layout/prompts, touch controls |
| `ios/font`, `ios/icons` | bundled menu font and home-screen icons |

User data lives in the app's Documents folder:

```text
Documents/
  <disc images>
  saves/          memory card images
  states/         save states
  logs/           session logs
  textures/       texture packs
  mods/           file mods
  codes.ini
  settings.ini
```

In the Files app this is `On My iPhone/iPad > Twin Snakes Recomp`.

## Controls

The touch controls follow the GameCube pad: floating stick, C-stick, D-pad, A/B/X/Y/Z, L/R,
START, CODEC, PAUSE, SAVE/LOAD and the MENU button. The MENU button opens the port menu; the
**RESUME** button at the top centre closes it without a controller.

A Bluetooth controller hides the touch controls and is used instead. Back + Start opens the port
menu on a controller. The screen layout is safe-area aware for notches, rounded corners, the home
indicator and foldable/window resizing.

## What is not available

Platform limits, not build errors:

- Discord Rich Presence (iOS has no Discord IPC)
- self-update/install (the app can check for a newer release and open its page)
- RecompLauncher
- Dolphin import and Dolphin's RetroAchievements login
- browser RetroAchievements login (the in-app username/password login works)
- raw relative mouse look
- save states across app sessions (same-session only, as on macOS and Android)
- iPad portrait (the game is landscape)

Reset, Back to launcher and save import close the app; open it again and the next start applies
the action.

## LiveContainer and the IPA name

`tools/build_ios.sh` writes one IPA:

```text
build/TwinSnakesRecomp-v<version>-ios-arm64.ipa
```

A `-livecontainer-fix` file from earlier testing was only a renamed copy of that same app, made to
tell two test installs apart. It has no different code, and the script does not produce it.

The fix is in `src/runtime/memory.cpp`. The guest's two MEM1 aliases normally come from
`shm_open`. LiveContainer's guest sandbox can refuse POSIX shared memory, so the app then creates
a temporary file with `mkstemp` in `TMPDIR`, unlinks it immediately, and maps it twice. A normal
iOS sandbox usually uses `shm_open`; LiveContainer uses the temporary file. If it still fails,
the session log now names the step and `errno`:

```text
POSIX shared memory unavailable (errno N); using a temporary file
guest memory in a temporary file (32 MiB)
```

or one of:

```text
cannot create the temporary guest store ...
cannot reserve the 4 GiB guest address space ...
cannot map MEM1 at ...
cannot reserve the guest stacks ...
```

The old v1.0.1 IPA predates this fallback and can crash under LiveContainer with:

```text
FATAL: could not reserve the guest address space
```

Use a current IPA, not an old v1.0.1 one. If LiveContainer keeps the previous guest app, remove
that guest and import the new IPA again.

## Logs

Session logs are the useful first place to look. A normal install:

```text
Files > On My iPhone/iPad > Twin Snakes Recomp > logs
```

A LiveContainer guest stores them inside LiveContainer's data:

```text
LiveContainer > Documents > Data > Application > <guest-uuid> > Documents > logs
```

With the phone connected to a Mac, list and copy them with:

```bash
DEV=<device-udid>
xcrun devicectl device info files --device $DEV \
  --domain-type appDataContainer \
  --domain-identifier <livecontainer-bundle-id> \
  --recurse | grep mgs_snakes

xcrun devicectl device copy from --device $DEV \
  --domain-type appDataContainer \
  --domain-identifier <livecontainer-bundle-id> \
  --source "Documents/Data/Application/<guest-uuid>/Documents/logs" \
  --destination /tmp/twin-logs
```

For a hard crash, also check
`Settings > Privacy & Security > Analytics & Improvements > Analytics Data` for a
`Twin Snakes Recomp-*.ips`. A fatal exit in the app (the common case for a guest) does not create
one; the session log does.
