# Security

## Reporting

Email **nideta231@gmail.com** with "Burrow security" in the subject, or use GitHub's
[private vulnerability reporting](https://github.com/nideta231/burrow/security/advisories/new).
Please include steps to reproduce and the version (`burrow version`). You should get an answer within a week.

## What Burrow does that matters for security

- The index service listens on a Unix socket in `$XDG_RUNTIME_DIR/burrow/`. The folder is created with mode 0700,
  so only your user can query it. The index holds file *names*, sizes and dates, never contents.
- `content:` searches read files with your own permissions at the moment you search. Nothing is stored.
- Burrow never runs a file you open. Executables, scripts and AppImages are refused with a message, and are
  only opened through an app you choose (for example a text editor).
- Thumbnails are generated in-process only for common image formats, with size limits. Videos and PDFs go through
  external tools (`ffmpegthumbnailer`, `ffmpeg`, `pdftoppm`) as child processes, with arguments passed as an
  array (no shell).
- Archives are extracted with system tools into a new folder.
