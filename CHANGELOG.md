# Changelog

## Unreleased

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
