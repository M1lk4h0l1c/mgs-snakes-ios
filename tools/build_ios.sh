#!/usr/bin/env bash
# Builds Twin Snakes Recomp for iOS (arm64) and packs one unsigned IPA.
#
#   tools/build_ios.sh [--disc <disc 1>] [--disc-eu <disc 1>] [--disc-jp <disc 1>]
#                      [--out <file.ipa>] [--build-dir <dir>] [--host-recomp <mgsrecomp>]
#                      [--config Release|Debug] [--clean] [--configure] [-D<cmake option>...]
#
# Without --disc the first assets/*Disc 1* image is used. The IPA is unsigned; install it with
# AltStore, Sideloadly, TrollStore or a signing tool. Needs full Xcode 27.2, CMake 3.25+,
# Ninja (or Make) and Python 3.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
build="$root/build/ios"
host_build="$root/build/ios-host"
host_recomp=""
disc=""
disc_eu=""
disc_jp=""
out=""
config="Release"
clean=0
configure=0
cmake_args=()

die() { echo "build_ios: $*" >&2; exit 1; }

while [ $# -gt 0 ]; do
    case "$1" in
    --disc) disc="$(realpath "$2")"; shift 2 ;;
    --disc-eu) disc_eu="$(realpath "$2")"; shift 2 ;;
    --disc-jp) disc_jp="$(realpath "$2")"; shift 2 ;;
    --out) out="$2"; shift 2 ;;
    --build-dir) mkdir -p "$2"; build="$(cd "$2" && pwd)"; shift 2 ;;
    --host-recomp) host_recomp="$(realpath "$2")"; shift 2 ;;
    --config) config="$2"; shift 2 ;;
    --clean) clean=1; shift ;;
    --configure) configure=1; shift ;;
    --help|-h) sed -n '2,10p' "$0"; exit 0 ;;
    -D*) cmake_args+=("$1"); shift ;;
    *) die "unknown argument $1" ;;
    esac
done

[ "$(uname -s)" = "Darwin" ] || die "iOS builds need macOS"
command -v xcodebuild >/dev/null || die "full Xcode is required (xcode-select --install is not enough)"
xcodebuild -version >/dev/null
xcrun --sdk iphoneos --show-sdk-path >/dev/null || die "the iOS SDK is missing"
command -v cmake >/dev/null || die "cmake is required"
command -v python3 >/dev/null || die "python3 is required"
command -v zip >/dev/null || die "zip is required"

if command -v ninja >/dev/null; then
    generator="Ninja"
else
    generator="Unix Makefiles"
    echo "build_ios: Ninja not found; using Unix Makefiles"
fi
# Keep an existing build tree's generator: a later Ninja install must not invalidate it.
cached_generator() { sed -n 's/^CMAKE_GENERATOR:INTERNAL=//p' "$1/CMakeCache.txt" 2>/dev/null | head -1; }
[ -f "$build/CMakeCache.txt" ] && [ -n "$(cached_generator "$build")" ] && generator="$(cached_generator "$build")"
jobs="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
version="$(tr -d '\r\n' < "$root/VERSION")"

# --- submodules and Aurora patches ---------------------------------------------------------
if [ ! -f "$root/extern/aurora/CMakeLists.txt" ] || [ ! -f "$root/extern/rcheevos/include/rc_client.h" ]; then
    git -C "$root" submodule update --init --recursive
fi
aurora="$root/extern/aurora"
clean_tree=0
[ -z "$(git -C "$aurora" status --porcelain --untracked-files=no)" ] && clean_tree=1
for patch in $(ls "$root"/patches/aurora/*.patch 2>/dev/null | sort); do
    if [ $clean_tree -eq 0 ] && git -C "$aurora" apply --reverse --check "$patch" 2>/dev/null; then continue; fi
    if git -C "$aurora" apply "$patch" 2>/dev/null; then echo "applied $(basename "$patch")"; continue; fi
    if [ $clean_tree -eq 1 ]; then die "could not apply $(basename "$patch") to extern/aurora"; fi
    echo "note: $(basename "$patch") neither applies nor reverses on the modified extern/aurora (assumed applied)"
done

# --- disc ----------------------------------------------------------------------------------
if [ -z "$disc" ]; then
    disc="$(python3 - "$root/assets" <<'PY'
import glob, os, sys
root = sys.argv[1]
files = []
for ext in ("iso", "gcm", "rvz", "wia", "gcz"):
    for pattern in (os.path.join(root, "*." + ext), os.path.join(root, "*." + ext.upper())):
        files += glob.glob(pattern)
files = sorted(set(files))
for p in files:
    n = os.path.basename(p).lower()
    if "disc 1" in n or "disc1" in n or "(disc 1)" in n:
        print(p)
        raise SystemExit
if files:
    print(files[0])
PY
)"
fi
[ -n "$disc" ] || die "no disc 1 image: put one in assets/ or pass --disc <image>"
[ -f "$disc" ] || die "disc not found: $disc"
[ -n "$disc_eu" ] && [ ! -f "$disc_eu" ] && die "Europe disc not found: $disc_eu"
[ -n "$disc_jp" ] && [ ! -f "$disc_jp" ] && die "Japan disc not found: $disc_jp"
echo "disc 1: $disc"

# --- host recompiler -----------------------------------------------------------------------
if [ -z "$host_recomp" ]; then
    host_recomp="$host_build/mgsrecomp"
    host_generator="$generator"
    [ -f "$host_build/CMakeCache.txt" ] && [ -n "$(cached_generator "$host_build")" ] && host_generator="$(cached_generator "$host_build")"
    if [ ! -f "$host_build/CMakeCache.txt" ] || [ $configure -eq 1 ]; then
        mkdir -p "$host_build"
        cmake -S "$root" -B "$host_build" -G "$host_generator" "-DCMAKE_BUILD_TYPE=Release" \
            -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
            -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
            -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON \
            "-DCMAKE_IGNORE_PREFIX_PATH=/opt/homebrew;/usr/local" \
            -DAURORA_SDL3_PROVIDER=vendor -DAURORA_SDL3_LINKAGE=static \
            -DAURORA_DAWN_PROVIDER=package -DAURORA_DAWN_LINKAGE=static
    fi
    cmake --build "$host_build" --target mgsrecomp --parallel "$jobs"
fi
[ -x "$host_recomp" ] || die "no host recompiler: $host_recomp (pass --host-recomp or remove build/ios-host)"
echo "host recompiler: $host_recomp"

# --- iOS app -------------------------------------------------------------------------------
if [ $clean -eq 1 ]; then rm -rf "$build"; fi
mkdir -p "$build"
args=(-S "$root" -B "$build" -G "$generator" "-DCMAKE_BUILD_TYPE=$config"
    -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos
    -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=27.2
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
    -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON
    "-DCMAKE_IGNORE_PREFIX_PATH=/opt/homebrew;/usr/local"
    -DAURORA_SDL3_PROVIDER=vendor -DAURORA_SDL3_LINKAGE=static
    -DAURORA_DAWN_PROVIDER=package -DAURORA_DAWN_LINKAGE=static
    "-DR2_HOST_RECOMP=$host_recomp" "-DR2_DOL=$disc")
[ -n "$disc_eu" ] && args+=("-DR2_DOL_GGSPA4=$disc_eu")
[ -n "$disc_jp" ] && args+=("-DR2_DOL_GGSJA4=$disc_jp")
cmake "${args[@]}" ${cmake_args[@]+"${cmake_args[@]}"}
cmake --build "$build" --target mgs_snakes --parallel "$jobs"

app="$build/Twin Snakes Recomp.app"
[ -x "$app/Twin Snakes Recomp" ] || die "no app executable at $app"
[ -f "$app/font.ttf" ] || die "font.ttf was not staged into the app"
[ -f "$app/Icon-60@3x.png" ] || die "iOS icons were not staged into the app"
plutil -lint "$app/Info.plist" >/dev/null || die "invalid Info.plist"

# licenses and notices, as the other packages
cp "$root/LICENSE" "$app/LICENSE.txt"
python3 "$root/tools/third_party_notices.py" "$build" "$app/THIRD_PARTY_NOTICES.txt"

# --- unsigned IPA --------------------------------------------------------------------------
if [ -z "$out" ]; then
    out="$root/build/TwinSnakesRecomp-v$version-ios-arm64.ipa"
else
    case "$out" in /*) ;; *) out="$root/$out" ;; esac
fi
mkdir -p "$(dirname "$out")"
pkg="$build/pkg"
rm -rf "$pkg"
mkdir -p "$pkg/Payload"
cp -R "$app" "$pkg/Payload/"
rm -f "$out"
(cd "$pkg" && zip -qryX "$out" Payload)
[ -s "$out" ] || die "the IPA was not written"
echo "built $out ($(du -h "$out" | awk '{print $1}'))"
