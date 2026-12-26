# Architecture

Burrow has three layers. Each one depends only on the layers below it.

```
src/app   the window: state, views, dialogs, jobs UI, thumbnails     (SDL3 + Dear ImGui + GL ES 3)
src/fs    file system work: listing, MIME/apps, Trash, copy/move      (no UI)
src/index the name index, scanner, query engine, daemon + client      (no UI, no SDL)
```

`burrow` is a single binary. With a command (`search`, `grep`, `status`, `daemon`, `bench`…) it runs the CLI,
which needs no display. Without one it opens the window. `-DBURROW_GUI=OFF` builds the CLI alone.

## The index (`src/index/index.*`)

Struct of arrays, one slot per file or folder:

| Array | Type | Per entry |
|---|---|---|
| `names` | one byte arena; each name stored once, NUL-ended | name length + 1 |
| `nameOff` | `u32` offset into `names` | 4 B |
| `parent` | `u32` index of the parent folder | 4 B |
| `size` | `u32`; files of 4 GiB or more keep the real size in a small side map | 4 B |
| `mtime` | `u32` seconds (good until 2106) | 4 B |
| `flags` | dir, hidden, link, dead, root, skipped | 1 B |

Full paths are **not** stored. A result's path is rebuilt by walking `parent` links. That is done only for the
few hundred rows a window shows, never during the search itself. A million entries cost ~47 bytes each.

Deletes leave a tombstone (`dead` flag). `compact()` rewrites the arrays once more than 20,000 entries and 10% of the index are dead.
A rescan never builds a second full index next to the first: FSearch did that, and doubled its memory during
updates. Burrow rescans one folder at a time and patches entries in place.

## The scanner (`src/index/scanner.*`)

A work queue of folders shared by up to 8 threads. Each folder is opened once (`open` + `fdopendir`), and its
entries are stat'ed relative to that descriptor (`fstatat`, no path rebuilding). Results are merged into the index
under one lock in batches. Roots are the home folder plus mounted data drives; `/` only when asked.
Only real local filesystems are scanned (ext4, btrfs, xfs, f2fs, ntfs3, vfat, exfat…). Network and
pseudo filesystems never are.

**Smart skips** keep the folder entry itself but don't descend into it. Covered: dependency stores
(`node_modules`, `site-packages`, `.venv`…), VCS internals (`.git`, `.hg`), build caches (`.gradle`, `.next`,
`.cxx`…), Chromium/Electron profile caches (`Cache`, `Code Cache`, `GPUCache`, `Service Worker`…) and Wine's
`drive_c/windows`. On the benchmark machine this removed a third of the entries and 30 MB. You can still open
those folders; they just don't show up in global search. Turn it off in Settings → Search index.

## Keeping it fresh (`src/index/engine.*`)

- **inotify** watches the home folder and two levels below it, so changes where you work show up at once.
  Watches are a limited kernel resource, which is why not everything is watched. (The window separately
  watches the folders it shows, to refresh them.)
- A **sweep** every 60 s compares each folder's mtime with the index and rescans only the folders that changed.
  This catches adds, deletes and renames anywhere.
- A **deep sweep** every 30 min also re-reads file sizes and dates, which don't change a folder's mtime.
- File operations done in Burrow report the folders they touched (`TOUCH`), so those update immediately.
- The index is saved as a snapshot on exit, and at most every 5 minutes while it changes. The next start loads it in ~40 ms and sweeps
  in the background, so search is ready before the first sweep finishes.

## Search (`src/index/query.*`, `search.*`)

The query text is parsed into terms (words, phrases, wildcards, filters, `|` groups, `!` negation).
Matching is a linear scan over the name arena, split into slices across threads, folding case as it goes.
Linear sounds slow, but the data is ~40 MB and contiguous, so it runs close to memory bandwidth
(3–17 ms for a million names). It needs no extra memory for a trigram or suffix
index, and every filter is just a check on the same arrays.

Filters on folders (`in:`, `parent:`, `path:`) resolve the folder once to an index and then check `parent` chains.
If nothing matches exactly, a second pass looks for each word's letters in order and close together, allowing
one letter to be missing (`invoce`, `reprot`). Scattered matches are rejected, so it stays a typo fix, not a guess. Results are ranked (name starts with the word, whole words, shorter names and recent changes score higher;
hits inside `node_modules`, caches and system folders lower), cut to the requested page, and turned into
paths only for that page.

`content:` takes the name matches (or everything under a scope), skips binary and very large files, reads
each one with `mmap` and streams hits back. Closing the connection cancels the search. Nothing is cached.

## Daemon and client (`src/index/service.*`)

`burrow daemon` owns the index and listens on `$XDG_RUNTIME_DIR/burrow/index.sock` (folder mode 0700, so only
your user can connect). The protocol is line-based and tab-separated (documented at the top of `service.h`):
`SEARCH`, `CONTENT`, `STATUS`, `TOUCH`, `REBUILD`, `QUIT`. The window and the CLI are clients. The first client
starts the daemon if none is running, so there is exactly one index per session however many windows are open.
It can also run from login through `burrow-index.service`, which sets a 200 MB `MemoryHigh` and idle I/O priority.

## The file system layer (`src/fs`)

- `dir`: one `readdir` pass per folder with `fstatat` per entry; natural sort; child counts for folders.
- `mime`: shared-mime-info globs and `/usr/share/mime/*.xml` descriptions; `.desktop` files and `mimeapps.list`
  for defaults and "Open with" (and writing the default back).
- `trash`: the freedesktop Trash spec (`$XDG_DATA_HOME/Trash`, and `$topdir/.Trash-$uid` on other drives) with
  `.trashinfo` files and restore that handles name clashes, so Dolphin, Nautilus and Burrow see the same Trash.
- `ops`: background jobs (copy, move, trash, delete, restore, extract, compress). They copy with
  `copy_file_range` and keep modes and times. Moves are a `rename` on the same drive and copy + delete across
  drives. Progress, pause and cancel; on a name clash the job stops and asks, and the answer can apply to the
  rest of the job. Each job records `(from, to)` pairs, which is what undo replays.
- `places`: XDG user dirs, bookmarks (plus GTK's read-only), drives from `lsblk -P` with usage, mount and eject
  through `udisksctl`.
- `archive`: `bsdtar`, `tar`, `unzip`, `7z` and `zip`, whichever are installed, run as child processes.
- `thumbs`: freedesktop thumbnail cache (`~/.cache/thumbnails/{normal,large}/<md5(uri)>.png` with `Thumb::URI` and
  `Thumb::MTime`). Images decode in-process (stb_image, with size limits). Video and PDF go through
  `ffmpegthumbnailer`/`ffmpeg`/`pdftoppm`. Two worker threads, newest request first, and an LRU of 240 textures.

## Disk usage (`src/fs/du.*`, `src/app/usage.cpp`)

The WinDirStat idea inside a pane. Unlike the name index, this is a full walk of one folder tree, done when you
ask for it: up to 8 threads share a queue of folders, each `fstatat`s its entries, and nodes are appended in one
lock per folder. Hard links count once, other file systems are not entered (like `du -x`), and `/proc`, `/sys`,
`/dev` and `/run` are always skipped. Because every child is stored after its parent, one backward pass rolls
sizes, file counts and newest dates up to the folders; children are then sorted biggest first.

Nodes are 40 bytes and names sit in 1 MB blocks, both in chunked storage so a scan never copies everything to grow:
a home folder with 4.4 million files peaked at about 400 MB and is freed when the view closes.

The treemap is the squarified layout (Bruls, Huizing, van Wijk 2000) with van Wijk and van de Wetering's cushion
shading (each nesting level adds a parabolic ridge, so blocks read as groups), rendered on the CPU into one texture.
Children smaller than a quarter pixel are merged into a "smaller items" block in their folder's colour.

## The window (`src/app`, `src/ui`)

Dear ImGui in immediate mode, drawn with ImDrawList on top of ImGui's input and focus handling. The look comes
from Burrow's own widgets: buttons, chips, segmented controls, menus, dialogs, toasts, and file icons drawn as
vectors. There are no image assets except fonts: Inter, and two ~30 KB Material Symbols Rounded subsets (outline,
plus filled for selected states), rebuilt from Google's variable font by `tools/make_icon_fonts.py`.

- **Idle costs nothing:** the loop sleeps in `SDL_WaitEventTimeout` until input arrives, a worker thread wakes
  it, or a timer is due (a toast expiring, the search debounce). It draws continuously only while an animation runs.
- **Never blocks on the disk:** folder listings, searches, properties sizes, thumbnails and file jobs all run on
  other threads and hand back results that the next frame picks up.
- **Drag and drop:** SDL3 receives drops but cannot start a drag, so `src/platform/dragout.*` does it on SDL's own
  connection. On Wayland the compositor runs the whole drag, and over our own window it comes back as SDL drop
  events; the data source is served by a thread, because SDL blocks the main thread while reading a drop. On X11
  Burrow is an XDND source once the pointer leaves the window. `src/app/dnd.cpp` turns both, and drags from other
  apps, into the same "folder under the pointer" logic that drags inside the window use.
- **State:** `App` holds tabs → panes (folder or search results), selection by path, an undo stack, toasts and
  dialog state. Drawing reads it; actions in `actions.cpp` change it.
- **Sizes:** everything is in dp × display scale. Below 700 dp wide the layout switches to the phone form
  (drawer sidebar, two-line rows, no preview pane).

## Testing

- `tests/*_tests.cpp`: unit tests with a tiny harness (`tests/test.h`), running against temp folders.
- `src/app/selftest.cpp`: builds a demo home folder and renders every main screen off-screen at three sizes and
  in both themes, then fails if a frame is blank.
- `tests/e2e/run_e2e.py`: the real binary on Xvfb, driven with xdotool, with results checked on disk.
- `scripts/distro-check.sh` and `.github/workflows/ci.yml`: the same build and tests on five distros.
