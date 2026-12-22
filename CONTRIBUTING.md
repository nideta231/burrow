# Contributing to Burrow

Thanks for helping. Burrow aims to be a file manager you never notice: instant, small, and boring in the good
way. Changes that keep it that way are very welcome.

## Ways to help

- **Try it on your distro and hardware** and report what broke, or what was slow. Include the output of
  `burrow status` and `burrow bench` for performance issues.
- **Fix a bug or pick an issue.** Issues labelled `good first issue` are small and touch one file or two.
  Comment on the issue first so two people don't do the same work.
- **Improve docs or translations of docs.**
- **Package it** for your distro (Fedora COPR, AUR, openSUSE OBS, Flathub). Open an issue so it can be linked
  from the README.

For a new feature, open an issue describing what you want and why *before* writing much code. The issue is the
place to agree on the shape of it.

## Setting up

Follow [docs/building.md](docs/building.md). In short:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build && ./build/burrow_tests && ./build/burrow
```

Where things live: [docs/architecture.md](docs/architecture.md) explains the three layers (`src/index`,
`src/fs`, `src/app`) and how they talk to each other.

## Before you open a pull request

1. `./build/burrow_tests` passes, and new logic in `src/index` or `src/fs` comes with a test in `tests/`.
2. If you changed anything visible, run the self-test and look at the PNGs at all three sizes:
   `BURROW_SELFTEST=/tmp/shots xvfb-run -a -s "-screen 0 1920x1200x24" ./build/burrow`. Attach before/after screenshots to the PR.
3. If you changed keyboard or mouse behaviour, run `python3 tests/e2e/run_e2e.py build/burrow` (and add a
   step for the new behaviour if you can).
4. Builds with no new warnings (`-Wall -Wextra` is on by default).
5. One topic per pull request, with a commit message that says what changed and why, in plain words.

## Code style

- C++20, 4-space indent, 120 columns, `camelCase` functions and variables, `PascalCase` types.
  A `.clang-format` is included: `clang-format -i <files>`.
- Keep `src/index` and `src/fs` free of UI code; they are used by the CLI and the daemon too.
- Never block the UI thread on the disk or on the index. Do the work on a thread and wake the loop.
- Memory is a feature. If a change adds per-entry bytes to the index, say how many in the PR.
- Prefer plain names and short comments that explain *why*.
- UI text: short, sentence case, no jargon ("Move to Trash", not "Trash selected inode(s)").

## Behaviour rules the UI follows

These are deliberate. Please keep them when changing dialogs or forms:

- Enter in the last field of a form submits; Esc cancels; the primary button is on the right.
- Anything destructive is undoable (Trash, move, rename, copy), or else it asks first (delete forever, empty Trash).
- A dialog takes keyboard focus when it opens; an inline rename selects the name without its extension.
- Every control works with mouse, keyboard and touch; nothing is hover-only.

## Reporting security issues

Please don't open a public issue. See [SECURITY.md](SECURITY.md).

## License

By contributing you agree that your contribution is licensed under the [MIT license](LICENSE).
