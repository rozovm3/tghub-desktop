# TGHub for Windows

Unofficial Telegram client based on the official [Telegram Desktop](https://github.com/telegramdesktop/tdesktop) source.

- Branch `tghub` = the official release commit pinned in [`pins.json`](pins.json) plus TGHub's own commits on top,
  one per feature (`TGHub: …`). Everything TGHub changes: `git log <telegram_commit>..tghub`.
  Our code lives in `Telegram/SourceFiles/tghub/`; upstream files only get small hooks marked `TGHub`.
- New Telegram version: fetch the official tag, `git rebase --onto <new commit> <old commit> tghub`,
  update `pins.json`, keep the old state as a branch (`tghub-7.5.3`).

## Build (Windows, x64)

Visual Studio 2022 with *Desktop development with C++* (MSVC 14.44, Windows SDK 10.0.26100) and its
English language pack (ffmpeg's configure only knows the English compiler banner), Python 3, Git.
Run the commands from cmd or PowerShell, not Git Bash. About 16 GB of RAM is enough: the build runs
four compilers at a time (`TGHUB_JOBS` to change it).
The build folder is the parent of this checkout (dependencies go to `..\ThirdParty` and `..\Libraries`).

1. `api_id` / `api_hash` from my.telegram.org go to `..\TGHubPrivate\api_credentials.txt`
   (outside every repository), two lines: `api_id=…` and `api_hash=…`.
2. `python tghub\build.py prepare` once: builds the dependencies with the official script (hours, ~40 GB).
3. `python tghub\build.py build`: configures CMake on first run and builds `out\Release\TGHub.exe`.

The build switches off the updater and crash reports (`DESKTOP_APP_DISABLE_AUTOUPDATE`,
`DESKTOP_APP_DISABLE_CRASH_REPORTS`). The exe contains the api_id/api_hash: don't publish it.
Data (`tdata`, `log.txt`) lives next to `TGHub.exe`, or in `%APPDATA%\TGHub` if that folder is not
writable, apart from the official app. `-workdir <folder>` puts it elsewhere.

`python tghub\icons.py` renders the app icon into `Telegram/Resources/art` (needs Pillow).
