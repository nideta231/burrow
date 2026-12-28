# Changelog

## 0.1.3 (2026-12-28)

- Drag files out of Burrow into other apps (Dolphin, a browser upload box, chat apps...), on Wayland and X11
- Fixed: files dropped from another app were ignored, or landed later in whatever folder the pointer passed;
  they are now copied to the folder under the pointer (list, sidebar, tabs or path bar), which lights up first
- Esc cancels a drag; the folder row under a drag is highlighted
- Fixed: opening a new tab (Ctrl+T, middle click, menus) could crash the window
- Table columns: drag an edge to resize (double-click fits), drag a header to reorder, right-click (or long press) it to
  show or hide columns. New: Extension, Created, Accessed, Permissions, Owner, Group, and Location in search and Trash.
  A table wider than the window scrolls sideways; folders, search and Trash each remember their own layout
- Sort by any column; search results can be sorted too
- Redo (Ctrl+Y, Ctrl+Shift+Z) for copy, move, rename, create and Trash
- Fixed: Alt+Enter opened Properties and closed it again at once; the same happened to any dialog opened with Enter.
  Alt+click opens Properties too
- New shortcuts: new window (Ctrl+N), reopen tab (Ctrl+Shift+T), Ctrl+PageUp/PageDown, Alt+1…9 and Alt+0 for tabs, copy or
  move to the other pane (Shift+F5 / F6), pane to a window (Shift+F3), sidebar by keyboard (Ctrl+P), search inside files
  (Ctrl+Shift+F), invert selection (Ctrl+Shift+A), Ctrl+arrows and Ctrl+Space, duplicate (Ctrl+Shift+D), create link
  (Ctrl+M), copy path (Ctrl+Shift+C), new file (Ctrl+Alt+N), open in a new window (Shift+Enter), thumbnails (F12), "/" to
  search, F6 and Alt+D for the path, F10 for the menu, Tab for the other pane, Ctrl+Q. Ctrl+W on the last tab closes the
  window. F1 lists them, and a test presses every one of them
- Middle click or Ctrl+click on a place, bookmark, drive or path segment opens it in a new tab; the wheel switches tabs
- Dragging: Shift moves even between drives, Ctrl+Shift makes links
- Menus work with the arrow keys and Enter
- Fixed: Home jumped to the last file when nothing was selected
- Fixed: a file created right after its new folder could be missing from search until the next sweep

## 0.1.2 (2026-12-25)

- Touch: a long press (0.5 s) on a file or on empty space opens its menu, and lifting the finger afterwards no
  longer also opens the file; finger drags scroll lists instead of starting a selection band
- Settings: descriptions wrap instead of ending in "…", on phones a control too wide for the row moves under its
  text, and the whole row toggles a switch (the switch alone was too small to hit)
- Fixed: an empty band under the accent colour swatches in Settings
- The address bar keeps the current folder's name whole; the search box gives up width first
- Self-test checks every settings row for overlapping text, controls and empty bands at phone, tablet and desktop size

## 0.1.1 (2026-12-25)

- Search ignores case in non-ASCII names too: `ärger` finds `Ärger.txt`, `привет` finds `ПРИВЕТ.doc`
  (Latin, Greek and Cyrillic; words, wildcards, `path:` and ranking)
- Fixed: files more than 256 folders deep showed a cut-off path and dropped out of the index at the next sweep
- Fixed: a damaged index snapshot with out-of-order name offsets could crash searches; it is now refused and rebuilt
- Fixed: deleting thousands of folders froze searches for over a second in a big index (now about 2 ms), and a
  sweep over many changed folders (a git checkout, an unpacked archive) took seconds (now about 20 ms)
- Fixed: files added to a folder created or renamed after startup waited for the next sweep; such folders are now
  watched live, deleted folders lose their watch, and an inotify queue overflow re-checks every watched folder
- Benchmarks against plocate, with `scripts/bench-vs-plocate.py` to repeat them
- Disk usage view (Ctrl+U, folder and drive menus): size tree with share bars, space per file type, cushion
  treemap with zoom and type filter, Trash / delete with Undo straight from the view; `burrow du` in the terminal
- New icons: Material Symbols Rounded with filled variants for selected places, active buttons and chips;
  redrawn file icons (coloured type sheets with a symbol in lists, paper sheets with an extension label when big)
- Fixed: the "Sort by" row in the menu was squeezed into the row below it; on phones submenus now expand in place
- Fixed: the main menu drops down from its button and never runs off a short window; Esc that closes a menu no
  longer also acts on the view behind it
- Fixed: right-clicking a bookmark removed it at once; places, bookmarks and drives now have a context menu
- Sort menu: separate Ascending / Descending choices

## 0.1.0 (2026-12-22)

First public version.

- Search every drive as you type, with filters (type, size, date, folder), wildcards, regex and typo tolerance
- Search inside files on demand, streamed, with no content database
- Index service shared by the window and the `burrow search` / `burrow grep` commands; ~45 MB per million files
- Live updates near home (inotify), plus a sweep of every folder each minute
- Details, icons and compact views; tabs; split view; preview pane with thumbnails and a text peek
- Copy and move with progress, pause, conflict choices and undo; the shared freedesktop Trash
- Inline and batch rename, archives, drives and USB sticks, Open with, terminal here, properties
- Dark and light themes with accent colours; phone-width layout
