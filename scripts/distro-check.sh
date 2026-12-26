#!/usr/bin/env bash
# Builds Burrow and runs the unit tests + the off-screen UI self-test inside a clean container of
# each supported distro. Same commands as docs/building.md, so a pass here proves those steps.
#
#   scripts/distro-check.sh                 # every distro
#   scripts/distro-check.sh fedora ubuntu   # some of them
#
# Needs docker (or podman with `alias docker=podman`). Logs: build-distro/<name>.log
set -u
cd "$(dirname "$0")/.."
mkdir -p build-distro

declare -A IMAGE DEPS VENDOR
IMAGE[arch]=archlinux:latest
DEPS[arch]="pacman -Syu --noconfirm --needed base-devel tar cmake ninja sdl3 zlib mesa wayland libx11 xorg-server-xvfb"
IMAGE[fedora]=fedora:42
DEPS[fedora]="dnf install -y gcc-c++ cmake ninja-build SDL3-devel zlib-devel mesa-libGLES-devel wayland-devel libX11-devel mesa-dri-drivers xorg-x11-server-Xvfb"
IMAGE[opensuse]=opensuse/tumbleweed:latest
DEPS[opensuse]="zypper --non-interactive install gcc-c++ cmake ninja SDL3-devel zlib-devel Mesa-libGLESv2-devel Mesa-libGLESv3-devel wayland-devel libX11-devel Mesa-dri xvfb-run"
IMAGE[debian]=debian:trixie
DEPS[debian]="apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y g++ cmake ninja-build libsdl3-dev zlib1g-dev libgles-dev libwayland-dev libx11-dev libgl1-mesa-dri xvfb xauth"
# Ubuntu 24.04 LTS has no SDL3 package: Burrow builds SDL3 itself (static) with -DBURROW_VENDOR_SDL=ON.
IMAGE[ubuntu]=ubuntu:24.04
DEPS[ubuntu]="apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y g++ cmake ninja-build git ca-certificates zlib1g-dev libgles-dev libegl-dev libgl1-mesa-dri xvfb xauth libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxfixes-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev"
VENDOR[ubuntu]=ON

names=("$@")
[ ${#names[@]} -eq 0 ] && names=(arch fedora opensuse debian ubuntu)
fail=0
for n in "${names[@]}"; do
  img=${IMAGE[$n]:-}
  [ -z "$img" ] && { echo "unknown distro: $n"; exit 2; }
  log=build-distro/$n.log
  echo "== $n ($img)"
  start=$(date +%s)
  docker run --rm -v "$PWD":/src:ro "$img" bash -c "
    set -e
    ${DEPS[$n]} >/tmp/deps.log 2>&1 || { tail -30 /tmp/deps.log; exit 1; }
    mkdir /work && tar -C /src --exclude=./build --exclude=./build-distro --exclude=./.git -cf - . | tar -C /work -xf - && cd /work
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBURROW_VENDOR_SDL=${VENDOR[$n]:-OFF}
    cmake --build build
    ./build/burrow_tests | tail -1
    BURROW_SELFTEST=/tmp/shots BURROW_SELFTEST_ONLY=desktop xvfb-run -a -s '-screen 0 1920x1200x24' ./build/burrow | tail -1
    ./build/burrow version
    ls -la build/burrow
  " >"$log" 2>&1
  rc=$?
  secs=$(( $(date +%s) - start ))
  if [ $rc -eq 0 ] && grep -q "0 failed checks" "$log" && grep -q "failures=0" "$log"; then
    echo "   PASS in ${secs}s: $(grep -m1 'failed checks' "$log"); $(grep -m1 'SELFTEST DONE' "$log")"
  else
    echo "   FAIL (exit $rc) in ${secs}s, see $log"; tail -5 "$log" | sed 's/^/   | /'
    fail=1
  fi
done
exit $fail
