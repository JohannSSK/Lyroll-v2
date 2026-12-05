# SPIKE: GStreamer position vs. playback rate

**Status: RUN on real audio.** The captured output is in
[`spike-output.txt`](../spike-output.txt). The result supports storing the
reported pipeline position directly as song time.

## Question

At playback rate != 1.0, does `gst_element_query_position()` on our pipeline
report **song time** (position in the file) or **wall-clock / running time**?

This determines how the editor timestamps keystrokes. At 0.5x, song time
should advance by about 0.5 ms per millisecond of wall time; wall-clock time
would advance about 1 ms per millisecond.

## Method

The `lyroll-spike` developer tool plays at 1.0x and then 0.5x, sampling
`audio_position_ms()` every 200 ms against a monotonic wall clock. It ignores
the first 600 ms of each phase to avoid preroll and post-seek settling, then
computes:

`ratio = delta(reported position) / delta(wall time)`

| ratio at 0.5x | meaning |
|---------------|---------|
| ~0.5 | position is **song time** |
| ~1.0 | position is **wall-clock** time |
| anything else | inconclusive, investigate |

The 1.0x ratio must be ~1.0 as a sanity check. The half-rate audio should also
sound slower with its pitch preserved; the captured output does not record
that listening check.

## How to run

Build the `lyroll-spike` target and pass it a real audio file:

    meson compile -C build lyroll-spike
    ./build/lyroll-spike /path/to/song.mp3 | tee spike-output.txt

The test file should be longer than about 12 seconds so playback reaches both
measurement phases.

## Results

The captured run's date, GStreamer version, and listening check were not
recorded. Its measured timing results were:

- Ratio at 1.0x: **0.991**
- Ratio at 0.5x: **0.496**
- Verdict: **SONG TIME**
- Rate-change seek: accepted. The immediate position query returned -1 ms
  while the flushing seek settled; that transient is not a real position jump.

The 1.0x sanity check passed, and the 0.5x result is close to the expected
0.5 ratio. The output therefore supports using GStreamer's reported position
as song time with no rate conversion. `audio_song_ms()` retains the last valid
position during the brief post-seek interval when a query is unavailable.

## Decision

- [x] **Song time:** store `audio_position_ms()` directly as `t_ms`. No rate
      conversion. Replay at 1x uses the same timebase.
- [ ] **Wall-clock time:** convert before storing by accumulating
      `wall_delta_ms * rate` across rate changes.

## Follow-ups

- Output latency: audible position can lag the reported one. Handle that with
  a latency-offset setting, not by converting between song and wall time.
- The flushing seek can briefly make position unavailable after a rate change.
  The editor uses the last valid song time during that interval.
- Confirm 0.25x intelligibility by ear on the target audio setup.
