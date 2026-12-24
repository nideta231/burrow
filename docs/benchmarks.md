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

## Burrow vs plocate (second machine, 2026-12-25)

`plocate` is the fastest common file-name search on Linux, so it is the fair yardstick for the name index.
Both tools index the same folder with nothing skipped, and each runs once to warm the disk cache before the
measured runs. One command repeats it on any machine (no root needed: plocate writes a private database):

```sh
python3 scripts/bench-vs-plocate.py ./build/burrow ~/Workspace --runs 5
```

Machine: AMD Ryzen 7 2700X (8 cores / 16 threads), 32 GB RAM, `/home` on a SATA SSD (SanDisk SSD PLUS, ext4),
CachyOS, Linux 7.3, plocate 1.1.25, Burrow at commit `966cd82`. This is a shared office machine: other jobs kept
the load average between 11 and 24 during the runs, so the ranges are wide and the medians are what to compare.

**`~/Workspace`: 1,403,791 files and folders (code, many small files), median of 5 runs**

| | Burrow | plocate (`updatedb`) |
|---|---:|---:|
| Index time, warm cache | **0.77 s** (0.60–8.57) | 3.77 s (2.81–24.90) |
| Peak memory while indexing | **130 MB** | 204 MB |
| Index size | 58 MB in RAM | **25 MB** on disk |
| Search `invoice` | **10.0 ms** | 22.5 ms |
| Search `main.rs` | 8.7 ms | **2.0 ms** |

**Whole home folder: 2,638,170 files and folders, median of 3 runs**

| | Burrow | plocate (`updatedb`) |
|---|---:|---:|
| Index time | 65.0 s (22.9–144.7) | **6.6 s** (6.0–11.8) |
| Peak memory while indexing | 243 MB | **224 MB** |
| Index size | 126 MB in RAM | **54 MB** on disk |
| Search `invoice` | **18.2 ms** | 28.0 ms |
| Search `main.rs` | 19.0 ms | **4.6 ms** |

What the numbers say:

- **Full index of a big home folder: plocate is about 10× faster.** Burrow reads each file's size and date
  (`fstatat`) so that `size:`, `dm:` and sorting work. `updatedb` reads folder listings only. When the kernel keeps
  the file inodes cached, Burrow's parallel scan wins (first table). On the busy machine the 2.6 million inodes of the
  whole home did not stay cached between runs, and every Burrow pass went back to the SSD.
- **Burrow rarely does a full index.** It loads its snapshot at start (28 ms for 612k entries) and then re-reads
  only folders that changed. Its cold-scan cost is paid once, not every night like `updatedb`'s.
- **Search:** plocate's trigram index wins for rare, specific words (`main.rs`). Burrow's linear scan wins for common
  words that match thousands of names, and filters (`ext:`, `size:`, `dm:`) run at the same speed as words. plocate's
  times include starting the process and opening its database, which is how it is used. Burrow's are in-process,
  because its daemon answers from memory.
- **Memory:** plocate keeps nothing resident between searches. Burrow keeps its index in RAM: 58 MB for 1.4 million
  entries with nothing skipped. With the default skips (`node_modules`, `.git`, caches) the same home folder is
  611,785 entries in **28 MB** (`burrow bench ~`: 0.39 s warm, 56.5 s cold, 66 MB peak).
- **What plocate does not do:** size and date filters, typo tolerance, live updates (it is as old as the last
  `updatedb`), or a file manager around the results.

**Baloo** is disabled on this machine, so it was not measured live. Its leftover index from earlier use is
2.0 GB on disk (`~/.local/share/baloo/index`, 2,119,122,944 bytes). On the laptop above it used 1.9 GB of RAM.

## How to measure

```sh
burrow status                                   # entries and index memory
pid=$(pgrep -x burrow -n)                       # or the window's pid
grep -E '^(Rss|Pss|Private)' /proc/$pid/smaps_rollup
```

Memory for comparison (same laptop, before Burrow): `baloo_file` 1.9 GB RSS with an 8.6 GB
`~/.local/share/baloo` index. Not a like-for-like comparison: Baloo also indexes file contents and metadata.
Burrow reads file contents only when you ask (`content:`).
