# SPIKE: GStreamer position vs. playback rate

**Status: NOT YET RUN on real audio.** The answer section below is empty on
purpose. Run the spike, then fill it in.

## Question

At playback rate != 1.0, does `gst_element_query_position()` on our pipeline
report **song time** (position in the file) or **wall-clock / running time**?

This gates timestamp storage. Everything in FORMAT.md and the event log
depends on the answer. Do it before building any UI on top.

## Method

`lyroll-proto --spike [song.mp3]` (headless, no window) does the following:

1. Plays at 1.0x for 5 s, sampling `audio_position_ms()` every 200 ms
   against a monotonic wall clock.
2. Records position right before and right after the rate change.
3. Switches to 0.5x with a flushing, accurate seek to the current position
   and samples for another 5 s.
4. Ignores the first 600 ms of each phase (preroll / post-seek settling).
5. Computes `ratio = delta(reported position) / delta(wall time)`.

| ratio at 0.5x | meaning |
|---------------|---------|
| ~0.5 | position is **song time** |
| ~1.0 | position is **wall-clock** time |
| anything else | inconclusive, investigate |

The 1.0x ratio must be ~1.0 as a sanity check, or the run is invalid.

The song must be longer than about 15 s (the run plays about 12 s, or 7.5 s of song).

## How to run

    cd prototype
    meson compile -C build
    ./build/lyroll-proto --spike ~/path/to/song.mp3 | tee spike-output.txt

While it runs, **listen**: the second phase must sound slower with the pitch
unchanged. A ratio of 0.5 with unchanged speed would mean the rate never
reached the audio path, which is a different bug (see GOTCHAS.md, scaletempo).

## Results (fill in)

- Date / GStreamer version: ____
- File: ____
- Audibly slower at 0.5x, pitch preserved: yes / no
- Ratio at 1.0x: ____
- Ratio at 0.5x: ____
- Position jump at the rate change (ms): ____
- Verdict printed by the tool: ____

Paste the `=== RESULT ===` block here:

    (paste)

## Decision (fill in after the run)

- [ ] **Song time:** store `audio_position_ms()` directly as `t_ms`. No rate
      conversion. Replay at 1x lines up as-is.
- [ ] **Wall-clock time:** convert before storing:
      `song_ms += wall_delta_ms * rate` (accumulate across rate changes).

## Follow-ups (not part of this spike)

- Output latency: the audible position lags the reported one. Handled by a
  latency-offset setting, not by this spike.
- The flushing seek can make position stale for a moment right after a rate
  change. The spike's settle window hides this, but the typing-capture stage
  must not timestamp keystrokes in that window.
- Test 0.25x intelligibility by ear before committing to scaletempo for v1.
