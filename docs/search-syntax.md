# Search syntax

Type in the search box (Ctrl+F), or pass the same text to `burrow search`. Words are matched
anywhere in the **name**, case-insensitively. Every word must match unless you use `|`.

| You type | Finds |
|---|---|
| `report pdf` | names containing both *report* and *pdf* |
| `report \| invoice` | either word |
| `!draft` | leaves out names containing *draft* |
| `"annual report"` | the exact phrase, spaces included |
| `*.rs`, `rep?rt`, `IMG_*.jpg` | wildcards over the whole name (`*` any run, `?` one character) |
| `src/ui` | a word with `/` is matched against the full path |
| `case:` | makes the whole search case-sensitive |

## Filters

| Filter | Meaning | Examples |
|---|---|---|
| `ext:` | extension, `;` for several | `ext:pdf`, `ext:jpg;png;webp` |
| `type:` | files or folders only | `type:file`, `type:folder` (also `file:` / `folder:`) |
| `size:` | size, with units b, kb, mb, gb, tb (1024-based) | `size:>100mb`, `size:<=4k`, `size:1mb..50mb` |
| `size:` (named) | `empty` 0 B · `tiny` ≤10 KB · `small` ≤100 KB · `medium` ≤1 MB · `large` ≤16 MB · `huge` ≤128 MB · `gigantic` >128 MB | `size:huge` |
| `dm:` | modified date (also `date:`, `modified:`) | `dm:today`, `dm:yesterday`, `dm:week`, `dm:month`, `dm:year` |
| `dm:` (dates) | a day, month or year, ranges and comparisons | `dm:2026-03`, `dm:>2026-01-01`, `dm:2025..2026-06` |
| kind | groups of extensions | `pic:` (`image:`), `video:`, `audio:` (`music:`), `doc:`, `zip:` (`archive:`), `code:` |
| `in:` | anywhere under a folder | `in:~/Workspace` |
| `parent:` | directly inside a folder | `parent:~/Downloads` |
| `path:` | text anywhere in the full path | `path:invoices` |
| `regex:` | a regular expression over the name (ECMAScript) | `regex:^IMG_\d+\.jpg$` |
| `hidden:no` | skip dot-files and dot-folders | (the window adds this unless Settings says otherwise) |
| `content:"…"` | files whose **content** contains the text | `content:"TODO" ext:cpp in:~/Workspace` |

Filters combine with words and with each other: `invoice ext:pdf dm:year in:~/Documents`.

## Content search

`content:` reads the files that match the rest of the query, from disk, at the moment you search. Nothing about
file contents is stored. Keep the other filters tight (`ext:`, `in:`) for speed. Binary files and files over
64 MB are skipped. In the window, the **File contents** chip does the same for whatever you typed. In the
terminal, `burrow grep <text> [--in <folder>] [query…]` prints `path:line: text`.

## When nothing matches

If a search has no exact matches, Burrow retries with typo tolerance and labels the results *close matches*.
It looks for each word's letters in order and close together, with one letter allowed to be missing, so
`invoce` finds *invoice*. Filters are never loosened.

## Ranking

Results are ranked so the file you most likely meant comes first:

1. Names that start with the text.
2. Whole-word matches.
3. Shorter names.
4. Folders you work in, which rank above caches and system folders.
5. Recently modified files.

Click a column header in the window or pass `--sort name|path|size|modified|kind [--desc]` to sort instead.
