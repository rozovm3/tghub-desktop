# TGHub for Windows

Unofficial Telegram client for Windows, based on the official [Telegram Desktop](https://github.com/telegramdesktop/tdesktop) source, version 7.5.3.

TGHub is not affiliated with Telegram. It talks only to Telegram's servers: no telemetry, crash reports or remote
configuration.

## Source and licence

This repository is the source of every TGHub Windows build, as the licence of the official source (GPL v3) requires.
The branch `tghub` is the official commit `2ace1e89` with TGHub's own commits on top,
one per change, each titled `TGHub: …`. Everything TGHub changes: [`2ace1e89...tghub`](https://github.com/rozovm3/tghub-desktop/compare/2ace1e894515be4cf8c9e9c69347346404effe42...tghub).

TGHub adds no `api_id`, `api_hash`, signing keys or other secrets to the repository. A build needs your own `api_id` and
`api_hash` from [my.telegram.org](https://my.telegram.org).

## Building

See [`tghub/README.md`](../tghub/README.md): Visual Studio 2022, `python tghub\build.py prepare` once, then
`python tghub\build.py build`.

The official project's own README is [`README.md`](../README.md) in the repository root.
