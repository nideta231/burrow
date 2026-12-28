<p align="center">
  <img src="packaging/burrow.svg" width="96" alt="Burrow icon">
</p>

<h1 align="center">Burrow</h1>

<p align="center">
  A Linux file manager that finds any file on your drives as you type,<br>
  using less memory than many desktop search indexers use on their own.
</p>

<p align="center">
  <a href="https://github.com/nideta231/burrow/actions/workflows/ci.yml"><img src="https://github.com/nideta231/burrow/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <img src="https://img.shields.io/badge/license-MIT-blue" alt="MIT license">
  <img src="https://img.shields.io/badge/C%2B%2B-20-informational" alt="C++20">
  <img src="https://img.shields.io/badge/platform-Linux-lightgrey" alt="Linux">
</p>

<p align="center">
  <img src="docs/media/demo.gif" width="860" alt="Burrow: browsing, searching every drive as you type, filters, icon view, rename and undo, split view">
</p>

## Why

On a desktop Linux machine, "find that file" usually means one of two things. You get a full file manager
backed by a desktop search database: on the laptop this was built on, KDE's Baloo indexer used **1.9 GB of RAM**
and an **8.6 GB index**. Or you get a separate search-only tool. Burrow is both in one app, built on an
Everything-style index of file *names* that is small enough to keep in memory all the time.

Measured on that laptop (i5-10300H, NVMe, 967,868 files and folders in `/home` plus a data drive):

| | Burrow |
|---|---|
| Index in memory | **43.5 MB** (index service, 46 MB RSS) |
| Index snapshot on disk | 36 MB |
| Window while browsing | **47 MB** PSS on the Intel GPU (Mesa) |
| Window + index together | **≈ 90 MB** |
| Name search | **3–17 ms**; typo-tolerant fallback 36–52 ms |
| Full rescan | 1.7 s with a warm disk cache, 26 s cold |

How each number was measured, and what makes it worse (the NVIDIA driver adds about 40 MB to the window, for example):
[docs/benchmarks.md](docs/benchmarks.md).

Against `plocate` on a second machine (Ryzen 7 2700X, SATA SSD), same folder, nothing skipped, one script
anyone can rerun (`scripts/bench-vs-plocate.py`):

| 1.4 million files in `~/Workspace` | Burrow | plocate |
|---|---:|---:|
| Index, warm disk cache | **0.77 s** | 3.77 s |
| Peak memory while indexing | **130 MB** | 204 MB |
| Search `invoice` (common word) | **10 ms** | 23 ms |
| Search `main.rs` (rare word) | 8.7 ms | **2.0 ms** |
| Index size | 58 MB in RAM | **25 MB** on disk |

plocate is still about **10× faster for a cold full index** of a whole home folder (6.6 s vs 65 s for 2.6 million
entries), because Burrow reads every file's size and date and `updatedb` does not. Burrow pays that once and then
only re-reads folders that changed. The full write-up, including where plocate wins, is in the benchmarks page.

## Features

**Find**
- Search every drive as you type, names and folders, with typo tolerance when nothing matches exactly
- Filters as chips or as words: `ext:pdf`, `size:>100mb`, `dm:week`, `pic:`, `in:~/Work`, `!draft`, `"exact"`, `a | b`, wildcards, regex
- Search inside files on demand (`content:"text"`). Results stream in, with no content database.
- Live: folders you work in update at once (inotify); everything else is re-checked every minute
- Skips build and cache folders by default (`node_modules`, `.git`, browser caches, Wine system files), so results stay useful and the index stays small
- `burrow search` and `burrow grep` in the terminal use the same index

**Browse and manage**
- Details, icons and compact views with natural sort; tabs, split view, and a preview pane with a text peek
- Table columns you can resize, reorder, show, hide and sort by, remembered for folders, search and the Trash
- Thumbnails for images, video and PDF, in the shared freedesktop cache that Dolphin and Nautilus also use
- Copy and move with progress, pause and stop, conflict choices (skip, replace or merge, keep both) and **undo**
- The shared freedesktop Trash with restore; delete forever only after a confirmation
- Inline rename that selects the name but not the extension; batch rename (find/replace or numbering)
- Archives: extract here, compress to zip / tar.gz / tar.xz / tar.zst / 7z
- Drives and USB sticks: usage bars, mount on click, safe eject (udisks2)
- **Disk usage** (Ctrl+U, or right-click any folder or drive): a WinDirStat-style view with a size-sorted folder tree, space per file type, and a cushion treemap where every file is a block sized by its bytes. Click a block to find it in the tree, double-click to zoom in, filter the map by type, and move what you don't need to the Trash with Undo. `burrow du` prints the same in the terminal.
- Open with (freedesktop apps and defaults), terminal here, properties with permissions
- A clipboard that works with other file managers (`text/uri-list`, GNOME and KDE cut flags)
- Drag and drop with other apps in both directions, on Wayland and X11
- Keyboard first: type-ahead, a shortcut for every action (F1 lists them), mouse back/forward buttons
- Dark and light themes with six accent colours; follows the system theme
- Works at phone width too (Linux phones): drawer sidebar, larger rows, no hover-only controls

<table>
  <tr>
    <td><img src="docs/media/search-dark.png" alt="Search results with filter chips"></td>
    <td><img src="docs/media/grid-light.png" alt="Icon view in the light theme"></td>
  </tr>
  <tr>
    <td><img src="docs/media/menu-dark.png" alt="Context menu"></td>
    <td><img src="docs/media/settings-light.png" alt="Search index settings"></td>
  </tr>
  <tr>
    <td colspan="2"><img src="docs/media/usage-dark.png" alt="Disk usage: size tree, file types and treemap"></td>
  </tr>
  <tr>
    <td><img src="docs/media/split-dark.png" alt="Split view"></td>
    <td align="center"><img src="docs/media/home-phone-dark.png" height="420" alt="Phone-size layout"> <img src="docs/media/search-phone-light.png" height="420" alt="Phone-size search"></td>
  </tr>
</table>

## Install

**AppImage** (any distro, x86_64): download `Burrow-*.AppImage` from [Releases](https://github.com/nideta231/burrow/releases), then:

```sh
sha256sum -c Burrow-*.AppImage.sha256        # optional: check the download (the .sha256 file is next to it)
chmod +x Burrow-*.AppImage && ./Burrow-*.AppImage
```

**Arch Linux**: a `PKGBUILD` is in [`packaging/arch`](packaging/arch/PKGBUILD); build and install it with `makepkg -si`.

**From source** (about a minute on any distro below). The exact packages for each distro are in [docs/building.md](docs/building.md).

```sh
git clone https://github.com/nideta231/burrow && cd burrow
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
sudo cmake --install build          # or run ./build/burrow directly
```

| Distro | How it builds |
|---|---|
| Arch, Manjaro, EndeavourOS, CachyOS | system SDL3 |
| Fedora 42+ | system SDL3 |
| openSUSE Tumbleweed | system SDL3 |
| Debian 13 (trixie) | system SDL3 |
| Ubuntu 24.04 LTS, Linux Mint 22, Pop!\_OS 24.04 | no SDL3 package, so `-DBURROW_VENDOR_SDL=ON` builds SDL3 into Burrow |
| Anything else with glibc and OpenGL ES 3 | the AppImage |

Every row is built and tested in a clean container by CI and by `scripts/distro-check.sh`.

Optional helpers, used when installed:
- `ffmpegthumbnailer` or `ffmpeg`: video thumbnails
- `pdftoppm` from poppler: PDF thumbnails
- `bsdtar`, `7z` or `zip`: archives
- `udisks2`: mounting drives without root

## Use

```sh
burrow                    # open the window (restores your tabs)
burrow ~/Downloads        # open a folder
burrow search invoice ext:pdf dm:year
burrow grep "TODO" --in ~/Workspace ext:cpp
burrow du ~/Downloads     # biggest folders, files and file types (no index needed)
burrow status             # index size, memory, what is watched
burrow bench              # measure scan + search speed on this machine
```

The index runs as a small background service, `burrow daemon`. The window starts it on demand, and the
terminal commands share it. To have it ready from login, run
`systemctl --user enable --now burrow-index.service`. Choose what gets indexed in **Settings → Search index**,
or in `~/.config/burrow/index.conf`.

Full search syntax: [docs/search-syntax.md](docs/search-syntax.md).

## How it works

- **The index:** a struct-of-arrays structure that stores each file *name* once, plus a link to its parent folder.
  Full paths are rebuilt only for the results on screen. That comes to about 47 bytes per entry.
- **Filling it:** a parallel scanner fills it at 0.6–1.2 million entries per second.
- **Keeping it fresh:** inotify catches changes in the folders you use, and periodic sweeps of folders catch the rest.
- **Searching:** a linear scan over a packed, case-folded name arena, split across CPU cores. It is fast because the
  data is small and contiguous.
- **The window:** SDL3 + Dear ImGui. It draws only while something changes, so it uses no CPU when idle.

Details and trade-offs: [docs/architecture.md](docs/architecture.md).

```
┌────────── burrow (window) ──────────┐          ┌──────── burrow daemon ────────┐
│ views · jobs · thumbnails           │  query   │ index (struct of arrays)      │
│ fs layer: list, trash, copy, mime   │ ───────► │ scanner · inotify · sweeps    │
└─────────────────────────────────────┘ ◄─────── │ query engine · content grep   │
     burrow search / grep  ──── Unix socket ───► │ snapshot in ~/.cache/burrow   │
                                                 └───────────────────────────────┘
```

## Proof

Every claim in this README is checked by code in this repo:

- `build/burrow_tests`: 41 unit tests covering the index, query language, scanner, Trash, copy/move with conflicts, archives,
  disk usage and more, plus the edge cases that broke indexers before: non-ASCII names (`ärger` finds `Ärger.txt`),
  folders 300 levels deep, damaged snapshots, deleting thousands of folders in a 400k-entry index, and live updates in
  folders created or renamed after startup.
- `BURROW_SELFTEST=<dir> burrow`: renders 7 screens × 3 window sizes × 2 themes off-screen. The screenshots above come from it.
- `tests/e2e/run_e2e.py`: starts the real app on a private X server and presses real keys, then checks the files on disk.
  It covers new folder, rename, Esc to cancel, Trash and undo, copy/paste, opening with the default app, and search.
- `scripts/distro-check.sh`: builds and tests in clean Arch, Fedora, openSUSE, Debian and Ubuntu containers.
- `scripts/record-demo.sh`: records the demo above from a scripted session.

## Contributing

Bug reports, distro reports and pull requests are welcome. Start with [CONTRIBUTING.md](CONTRIBUTING.md).
Issues labelled *good first issue* are small and self-contained. Please follow the [code of conduct](CODE_OF_CONDUCT.md).

## License

[MIT](LICENSE). Bundled third-party code and fonts:
- [Dear ImGui](https://github.com/ocornut/imgui) (MIT)
- [stb_image](https://github.com/nothings/stb) (MIT / public domain)
- [Inter](https://rsms.me/inter/) (OFL-1.1)
- [Material Symbols](https://github.com/google/material-design-icons) (Apache-2.0)
