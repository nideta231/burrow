#!/usr/bin/env python3
"""Burrow vs plocate on the same folder, same machine, same warm disk cache.

    python3 scripts/bench-vs-plocate.py ./build/burrow ~ [--runs 3]

Both index everything under the folder (Burrow with --everything, so no built-in skips;
updatedb with every prune list emptied), one file system, no root needed: plocate writes
a private database under $TMPDIR. Each tool runs once to warm the disk cache, then --runs
times; the median is reported. Memory is the peak RSS of the indexing process (getrusage).

Search times are not like for like: Burrow's are in-process (the daemon answers from memory),
plocate's include starting the process and reading its database, which is how it is used.
"""
import os
import re
import statistics
import subprocess
import sys
import tempfile
import time


def run(cmd):
    """Runs cmd, returns (seconds, stdout)."""
    t0 = time.perf_counter()
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    dt = time.perf_counter() - t0
    if p.returncode != 0:
        sys.exit(f"failed: {' '.join(cmd)}\n{p.stderr}")
    return dt, p.stdout


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    runs = 3
    if "--runs" in sys.argv:
        runs = int(sys.argv[sys.argv.index("--runs") + 1])
        args = [a for a in args if a != str(runs)]
    if len(args) != 2:
        sys.exit(__doc__)
    burrow, root = os.path.abspath(args[0]), os.path.abspath(os.path.expanduser(args[1]))
    tmp = tempfile.mkdtemp(prefix="burrow-vs-plocate-")
    db = os.path.join(tmp, "plocate.db")
    env_cache = os.path.join(tmp, "cache")
    os.environ["XDG_CACHE_HOME"] = env_cache  # Burrow's snapshot test file goes here, not into ~/.cache

    # Burrow: scan, index arrays, peak RSS, in-process search times.
    b_times, b_scans, b_peaks, b_out = [], [], [], ""
    run([burrow, "bench", "--everything", root])  # warm-up
    for _ in range(runs):
        dt, out = run([burrow, "bench", "--everything", root])
        b_times.append(dt)
        b_scans.append(float(re.search(r"entries in ([\d.]+) s", out).group(1)))
        b_peaks.append(float(re.search(r"peak\s+([\d.]+) MB", out).group(1)))
        b_out = out
    entries = int(re.search(r"scan\s+(\d+) entries", b_out).group(1))
    scan_s = statistics.median(b_scans)
    peak = max(b_peaks)
    arrays = re.search(r"index arrays ([\d.]+ \w+)", b_out).group(1)
    searches = re.findall(r"search\s+(.+?)\s+(\d+) matches\s+([\d.]+) ms", b_out)

    # plocate: updatedb into a private database with nothing pruned.
    upd = ["updatedb", "-l", "0", "-U", root, "-o", db, "--prunepaths", "", "--prunenames", "",
           "--prunefs", "", "--prune-bind-mounts", "no"]
    run(upd)  # warm-up
    p_times = []
    for _ in range(runs):
        dt, _ = run(upd)
        p_times.append(dt)
    # Peak RSS of updatedb alone, in a fresh child that measures only it.
    rss = subprocess.run([sys.executable, "-c",
                          "import resource,subprocess,sys;subprocess.run(sys.argv[1:],check=True);"
                          "print(resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss)"] + upd,
                         stdout=subprocess.PIPE, text=True, check=True)
    p_peak = int(rss.stdout.strip().splitlines()[-1]) / 1024.0
    p_entries = int(subprocess.run(["plocate", "-d", db, "-c", "/"], stdout=subprocess.PIPE, text=True).stdout)
    db_mb = os.path.getsize(db) / 1048576.0

    def plocate_ms(word):
        best = 1e9
        for _ in range(5):
            t0 = time.perf_counter()
            subprocess.run(["plocate", "-d", db, "-i", "-c", word], stdout=subprocess.DEVNULL)
            best = min(best, (time.perf_counter() - t0) * 1000)
        return best

    print(f"folder    {root}")
    print(f"load      {os.getloadavg()[0]:.1f} (1 min average when done; other work on the machine adds noise)")
    print(f"runs      {runs} after one warm-up, median shown")
    print()
    print(f"{'':28}{'Burrow':>18}{'plocate (updatedb)':>22}")
    print(f"{'entries indexed':28}{entries:>18,}{p_entries:>22,}")
    print(f"{'index time (warm cache)':28}{scan_s:>16.2f} s{statistics.median(p_times):>20.2f} s")
    rng = lambda v: f"{min(v):.2f}-{max(v):.2f} s"
    print(f"{'  range over the runs':28}{rng(b_scans):>18}{rng(p_times):>22}")
    print(f"{'  whole command':28}{statistics.median(b_times):>16.2f} s{'':>22}")
    print(f"{'peak RSS while indexing':28}{peak:>15.1f} MB{p_peak:>19.1f} MB")
    print(f"{'index size':28}{arrays + ' (RAM)':>18}{f'{db_mb:.1f} MB (disk)':>22}")
    print()
    print(f"{'search (5 runs, best)':28}{'Burrow in-process':>18}{'plocate -i -c':>22}")
    for q, n, ms in searches:
        if " " in q or ":" in q or "*" in q or q in ("zzqqxx", "invoce"):
            continue  # plain substrings only: plocate has no filters or typo tolerance
        print(f"{q:28}{float(ms):>13.2f} ms{plocate_ms(q):>17.2f} ms")
    subprocess.run(["rm", "-rf", tmp])


if __name__ == "__main__":
    main()
