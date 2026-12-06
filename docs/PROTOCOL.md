# Viewer protocol (version 1)

The desktop app (Lyroll) serves the lyrics of the song it is playing to a
read-only viewer on the same local network. The viewer is a separate program
(`android/`, planned). This file is the contract between the two. Both sides
follow it; if they disagree, this file wins and the code is wrong.

## Transport

- WebSocket over plain TCP, at `ws://<host>:<port>/viewer`.
- The desktop listens only when the user turns the viewer on, and only on the
  local network. It never listens on the internet.
- Port: chosen by the desktop, shown in the pairing code. Default `47600`.
- Frames are UTF-8 JSON text frames. Binary frames are an error.
- Maximum frame size: 1 MiB. A larger frame closes the connection.

## Pairing

The desktop shows a pairing code as a QR code, containing one URL:

    lyroll://pair?v=1&host=<ip>&port=<port>&token=<token>

- `token` is 128 random bits, hex-encoded (32 characters). It is generated
  when the viewer is turned on, and is valid until the viewer is turned off or
  the user chooses "new code".
- The viewer stores `host`, `port`, `token` after a successful hello, and
  reconnects with them.
- A viewer whose token is wrong, or is missing, is refused and disconnected.

## Connection lifecycle

1. Viewer opens the WebSocket.
2. Viewer sends `hello`.
3. Desktop replies `welcome`, or `error` followed by a close.
   If a viewer is already connected, a second one is refused before the
   upgrade with an HTTP `409 Conflict` answer.
4. Desktop sends `song` once when a song is loaded, then `playhead` updates.
5. Either side may send `ping`; the other answers with `pong`. The viewer
   sends a `ping` every 2 s. Six seconds with no message from the desktop
   means the connection is stale: the viewer shows "disconnected" and retries.
   Pings are short enough that a healthy link always has a message inside
   that window, even while the song is paused.
   The desktop closes a viewer that sends nothing for 15 s.

The viewer never sends anything else. Edits, playback control, and library
access are not in version 1.

## Messages

Every message is an object with a `type` field.

### hello (viewer → desktop)

    {"type": "hello", "version": 1, "token": "<token>", "client": "<name>"}

### welcome (desktop → viewer)

    {"type": "welcome", "version": 1, "pc": "<computer name>"}

### error (desktop → viewer)

    {"type": "error", "code": "bad_token" | "bad_version" | "bad_message", "message": "<text>"}

Followed by a close. `bad_version` means the viewer's `version` is not 1.

### song (desktop → viewer)

Sent once when a song is loaded, before any `playhead` for it.

    {
      "type": "song",
      "id": "<song uuid>",
      "title": "<title>",
      "letters": [
        {"i": 0, "cp": 104, "t": 1234},
        {"i": 1, "cp": 105, "t": 1410},
        {"i": 2, "cp": 10,  "t": 1600}
      ]
    }

- `i`: position in the typed text, 0-based, in order.
- `cp`: Unicode code point. `10` is a line break.
- `t`: the corrected time in ms (the time the viewer should show the letter).
  Letters are sorted by `t` ascending. A `t` may repeat.
- The viewer draws a line break from `cp == 10`, and does not invent others.
- A song with an empty `id` and no letters means nothing is open. The viewer
  shows nothing until the next song.

### playhead (desktop → viewer)

    {"type": "playhead", "t": 73456, "playing": true, "rate": 0.5, "seq": 812}

- `t`: song position in ms.
- `playing`: false when paused or stopped.
- `rate`: playback rate. Changes the highlight granularity on the viewer, the
  same way it does on the desktop.
- `seq`: increases by one with each playhead message. The viewer ignores a
  message whose `seq` is lower than the last one it applied (out of order).

Sent about 5 times a second while playing, and at once on pause, seek, rate
change, and song change. The viewer advances `t` between messages using its
own monotonic clock while `playing` is true.

### ping / pong

    {"type": "ping"}
    {"type": "pong"}

## Rules for extending

- Unknown fields are ignored.
- Unknown `type` values are ignored, not errors.
- A change that breaks any message above bumps `version`. The desktop refuses
  a viewer whose `version` it does not speak.

## Known limits (version 1)

- Traffic is plain `ws://`, not encrypted. Anyone on the same network can read
  the lyrics and the token. The viewer is therefore a feature for a trusted
  network (home, rehearsal space), and the desktop should say so in the
  settings text. HTTPS/WSS is a later version.
- Lyrics are sent in the clear, including the song title.
- One viewer per desktop in version 1. A second viewer is refused with HTTP
  `409 Conflict` before the upgrade.
