# Benchmarks

Every number below was measured, not estimated. The commands are given so you can repeat them on your
own machine. Please share your results in an issue, especially on large or slow disks.

## Machine

| | |
|---|---|
| CPU | Intel Core i5-10300H (4 cores / 8 threads) |
| RAM | 16 GB |
| Disks | two NVMe SSDs, btrfs |
| Distro | CachyOS (Arch), Linux 7.x, Mesa 26.1, NVIDIA 610 |
| Data | `/home/nath` + a second data drive: **967,868 files and folders** after the default skips |

Date: 2026-12-22, Burrow 0.1.0 (commit on `main` of that day).

## Index

```sh
burrow bench          # scans the default roots into a fresh index, then runs a fixed query set
```

| | Result |
|---|---|
| Entries | 967,868 (829,015 files, 138,892 folders) |
| Index arrays | **43.5 MB** (≈47 bytes per entry, names included) |
| Index service RSS | 46.2 MB (`burrow daemon`, measured from `/proc/<pid>/smaps_rollup`) |
| Peak RSS while scanning | 87–89 MB |
| Snapshot on disk | 36 MB (`~/.cache/burrow/index.bin`), saved in 21 ms, loaded in 40 ms |
| Scan, warm disk cache | **1.68 s** (577k entries/s); earlier runs 1.10–1.23 s |
| Scan, cold (after heavy memory pressure) | 26.2 s (37k entries/s), bound by disk reads |

Without the default skips (`smart_excludes = false`) the same data is 1,433,537 entries, 64.5 MB of arrays and
117 MB RSS. Two thirds of the extra entries are `node_modules`, `.git` objects and browser caches.

### Search latency

From `burrow bench`, one thread pool across 8 hardware threads, over all 967,868 entries:

| Query | Matches | Time |
|---|---:|---:|
| `invoice` | 3,178 | 7.8 ms |
| `main.rs` | 28 | 7.0 ms |
| `ext:pdf` | 188 | 3.9 ms |
| `*.png` | 48,156 | 17.1 ms |
| `size:>100mb` | 717 | 2.9 ms |
| `dm:week` | 133,528 | 16.9 ms |
| `pic: dm:year` | 90,296 | 27.0 ms |
| `zzqqxx` (no match → typo-tolerant pass) | 4 | 35.9 ms |
| `invoce` (typo-tolerant) | 15,500 | 48.6 ms |
| `report pdf` (typo-tolerant) | 58 | 52.2 ms |

The window waits 60 ms after a keystroke before it searches, so every query above lands in the next frame
or the one after.

## Memory of the window

Measured with `smaps_rollup` after opening a home folder with ~14 items and letting it idle, at 1440×900:

| Driver | RSS | PSS | Private |
|---|---:|---:|---:|
| Intel UHD via Mesa (EGL), the normal case on an Intel or AMD laptop | 68.7 MB | **46.8 MB** | 41.7 MB |
| NVIDIA 610 proprietary (EGL) | 108.2 MB | 90.5 MB | 85.6 MB |
| Mesa llvmpipe (software, Xvfb) | 126.4 MB | 93.0 MB | 77.8 MB |

PSS counts shared libraries in proportion to how many processes use them. It is the fairest single number for
"what this app costs". Most of the window's memory is the GL driver: `mallinfo` reports 30 MB allocated
right after the GL context is created, and 41 MB after the first frame. So Burrow's own UI state, fonts and
draw lists come to about 11 MB. The NVIDIA driver alone adds about 44 MB. On a hybrid laptop, the desktop
session normally runs apps on the integrated GPU, which is the first row.

**Window + index together: 46.8 + 43.4 MB PSS ≈ 90 MB** for a million files.

## How to measure

```sh
burrow status                                   # entries and index memory
pid=$(pgrep -x burrow -n)                       # or the window's pid
grep -E '^(Rss|Pss|Private)' /proc/$pid/smaps_rollup
```

Memory for comparison (same laptop, before Burrow): `baloo_file` 1.9 GB RSS with an 8.6 GB
`~/.local/share/baloo` index. Not a like-for-like comparison: Baloo also indexes file contents and metadata.
Burrow reads file contents only when you ask (`content:`).
