# Building

Burrow is one C++20 program. Besides the compiler and CMake it needs **SDL3**, **zlib** and
**OpenGL ES 3** headers (Mesa's `libGLESv2`),
plus the **wayland-client** and **libX11** headers for dragging files out to other apps (CMake warns when they are missing). Dear ImGui, stb_image and the fonts are bundled.

## Packages per distro

The exact lines below are run in clean containers by `scripts/distro-check.sh` and CI.

**Arch, Manjaro, EndeavourOS, CachyOS**
```sh
sudo pacman -S --needed base-devel cmake ninja sdl3 zlib mesa wayland libx11
```

**Fedora 42+**
```sh
sudo dnf install gcc-c++ cmake ninja-build SDL3-devel zlib-devel mesa-libGLES-devel wayland-devel libX11-devel
```

**openSUSE Tumbleweed**
```sh
sudo zypper install gcc-c++ cmake ninja SDL3-devel zlib-devel Mesa-libGLESv2-devel Mesa-libGLESv3-devel wayland-devel libX11-devel
```

**Debian 13 (trixie)**
```sh
sudo apt install g++ cmake ninja-build libsdl3-dev zlib1g-dev libgles-dev libwayland-dev libx11-dev
```

**Ubuntu 24.04, Linux Mint 22, Pop!_OS 24.04** have no SDL3 package. Install SDL's own build dependencies,
then configure with `-DBURROW_VENDOR_SDL=ON`, which downloads SDL 3.2 and links it in statically:
```sh
sudo apt install g++ cmake ninja-build git zlib1g-dev libgles-dev libegl-dev \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxfixes-dev \
  libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev
```

## Build

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release   # add -DBURROW_VENDOR_SDL=ON on Ubuntu 24.04
cmake --build build
./build/burrow_tests        # unit tests
./build/burrow              # run it from the build folder
sudo cmake --install build  # /usr/local: binary, menu entry, icon, AppStream data, systemd user unit
```

| CMake option | Default | |
|---|---|---|
| `BURROW_GUI` | ON | OFF builds only the CLI and index daemon (no SDL or GL needed; for servers) |
| `BURROW_VENDOR_SDL` | OFF | build SDL3 from source and link it in statically |
| `BURROW_TESTS` | ON | build `burrow_tests` |

## Checks before a pull request

```sh
./build/burrow_tests
BURROW_SELFTEST=/tmp/shots xvfb-run -a -s "-screen 0 1920x1200x24" ./build/burrow            # renders every screen; look at the PNGs
python3 tests/e2e/run_e2e.py build/burrow --shots /tmp/e2e         # real key presses (needs Xvfb + xdotool)
python3 tests/e2e/run_keys.py build/burrow                         # every shortcut of the F1 list
python3 tests/e2e/run_dnd.py x11 build/burrow                      # drag and drop with a Qt app (also needs PyQt6)
python3 tests/e2e/run_dnd.py wayland build/burrow                  # the same in a nested, invisible KWin (see the file header)
scripts/distro-check.sh fedora ubuntu                              # optional: other distros in docker
```

`BURROW_SELFTEST_ONLY=search` limits the self-test to screens whose name contains the text.

## AppImage

```sh
packaging/appimage.sh       # -> dist/Burrow-<version>-x86_64.AppImage (+ .sha256)
```

It builds with the bundled SDL3, so the AppImage needs only glibc, `libGLESv2`/`libEGL` and zlib from the host.
The release workflow builds it on Ubuntu 22.04, so it also runs on older distros.

## Useful environment variables

| Variable | Effect |
|---|---|
| `BURROW_SCALE=1.5` | override the display scale |
| `BURROW_SIZE=1280x800` | initial window size |
| `BURROW_TOUCH=1` | touch behaviour: single tap opens, drag scrolls |
| `BURROW_FORCE_RENDERER=opengles2\|default\|software` | pick the GL path |
| `BURROW_SELFTEST=<dir>` | render screenshots off-screen and exit |
| `BURROW_BENCH_DETAIL=1` | `burrow bench` also lists the biggest folders |
