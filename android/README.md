# Lyroll Viewer (Android)

A second app, read-only. It receives the lyrics of the song playing on the
desktop Lyroll and shows the current line on the phone. It does not play
audio, edit lyrics, or change the library.

The wire format is in [`docs/PROTOCOL.md`](../docs/PROTOCOL.md). If the viewer
and the desktop disagree, the spec wins.

## How it works

1. The desktop shows a pairing code (`lyroll://pair?...`), as a QR code.
2. Scan it with **Scan the code on screen**, or paste the text.
3. The viewer connects over the local network, says hello with the token, and
   shows the current line in one row. The position moves between the desktop's
   updates using the phone's own clock.
4. **Forget this computer** removes the saved pairing.

## Layout

| File | What it does | Testable on a JVM |
|---|---|---|
| `Model.kt` | song, letters, line splitting, current line | yes |
| `Protocol.kt` | JSON to messages, hello and ping | yes |
| `Pairing.kt` | parses the pairing code | yes |
| `ViewerState.kt` | playhead clock, sequence numbers | yes |
| `ViewerClient.kt` | WebSocket, ping, stale detection, reconnect (OkHttp) | no |
| `LyricView.kt` | draws the line | no |
| `MainActivity.kt` | pairing screen, viewer screen, saved pairing | no |

## Build

Requires JDK 17 and the Android SDK (platform 34). Open this folder in Android
Studio, or run from here:

    gradle testDebugUnitTest assembleDebug

The APK is at `app/build/outputs/apk/debug/app-debug.apk`. CI does the same
on every push (`.github/workflows/viewer.yml`).

## Status

Not yet built or run. The Kotlin was written without a compiler at hand: the
Android SDK is not available in the development sandbox. The first real build
may need small fixes. The protocol parser and pairing parser have unit tests,
and the desktop side of the protocol is tested against real sockets
(`tests/test_viewer.c`).

## Known limits

- Plain `ws://` on the local network. Anyone on that network can read the
  lyrics and the token. See `docs/PROTOCOL.md`.
- Android 8.0 and later.
