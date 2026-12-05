#define _POSIX_C_SOURCE 200809L

#include "audio/audio.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

/* Position-vs-rate spike. See docs/SPIKE-gstreamer-position.md.
 *
 * Plays the file at rate 1.0, then switches to 0.5, and samples
 * audio_position_ms() every 200 ms against a monotonic wall clock.
 *
 *   ratio = (change in reported position) / (change in wall time)
 *
 * At rate 0.5:  ratio ~ 0.5  -> position is SONG time
 *               ratio ~ 1.0  -> position is WALL-CLOCK (running) time
 */

#define SAMPLE_INTERVAL_MS 200
#define PHASE_MS 5000
#define SETTLE_MS 600 /* ignore samples right after play / rate change */

static int64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(int ms) {
  struct timespec ts = {.tv_sec = ms / 1000,
                        .tv_nsec = (long)(ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

/* Returns measured ratio, or -1.0 if the phase could not be measured. */
static double run_phase(Audio *audio, double rate) {
  printf("\n--- rate %.2fx ---\n", rate);
  printf("%8s %10s %10s\n", "wall_ms", "pos_ms", "note");

  const int64_t start = now_ms();
  int64_t first_wall = -1;
  int64_t first_pos = -1;
  int64_t last_wall = -1;
  int64_t last_pos = -1;

  for (;;) {
    const int64_t wall = now_ms() - start;
    if (wall > PHASE_MS) {
      break;
    }

    audio_poll(audio);
    if (audio_error(audio) != NULL || audio_at_eos(audio)) {
      printf("stopped early (error or end of file); use a longer file\n");
      return -1.0;
    }

    const int64_t pos = audio_position_ms(audio);
    const bool settling = wall < SETTLE_MS;
    printf("%8lld %10lld %10s\n", (long long)wall, (long long)pos,
           settling ? "settling" : "");

    if (!settling && pos >= 0) {
      if (first_wall < 0) {
        first_wall = wall;
        first_pos = pos;
      }
      last_wall = wall;
      last_pos = pos;
    }
    sleep_ms(SAMPLE_INTERVAL_MS);
  }

  if (first_wall < 0 || last_wall <= first_wall) {
    printf("no usable samples\n");
    return -1.0;
  }
  const double ratio =
      (double)(last_pos - first_pos) / (double)(last_wall - first_wall);
  printf("measured: position advanced %lld ms over %lld ms wall -> ratio %.3f\n",
         (long long)(last_pos - first_pos), (long long)(last_wall - first_wall),
         ratio);
  return ratio;
}

static bool near(double value, double target, double tol) {
  return value > target - tol && value < target + tol;
}

static int spike_run(const char *path) {
  Audio *audio = audio_new();
  if (audio == NULL) {
    return 1;
  }
  if (!audio_open(audio, path)) {
    audio_free(audio);
    return 1;
  }

  printf("Spike: position vs rate\nfile: %s\n", path);
  printf("LISTEN: the second phase must sound slower, pitch unchanged.\n");

  audio_play(audio);
  const double ratio_1x = run_phase(audio, 1.0);

  const int64_t before = audio_position_ms(audio);
  const bool seek_ok = audio_set_rate(audio, 0.5);
  const int64_t after = audio_position_ms(audio);
  printf("\nrate change: position before=%lld ms, right after=%lld ms "
         "(jump %lld ms), seek %s\n",
         (long long)before, (long long)after, (long long)(after - before),
         seek_ok ? "accepted" : "REJECTED");

  const double ratio_half = seek_ok ? run_phase(audio, 0.5) : -1.0;

  printf("\n=== RESULT ===\n");
  printf("ratio at 1.0x: %.3f (expect ~1.0)\n", ratio_1x);
  printf("ratio at 0.5x: %.3f\n", ratio_half);

  int rc = 0;
  if (ratio_1x < 0.0 || ratio_half < 0.0 || !near(ratio_1x, 1.0, 0.1)) {
    printf("VERDICT: INCONCLUSIVE (1.0x sanity check failed or no data)\n");
    rc = 2;
  } else if (near(ratio_half, 0.5, 0.1)) {
    printf("VERDICT: SONG TIME. Position advances at the playback rate.\n"
           "         Store reported position as-is; no rate conversion.\n");
  } else if (near(ratio_half, 1.0, 0.1)) {
    printf("VERDICT: WALL-CLOCK TIME. Position ignores the rate.\n"
           "         Convert before storing: song_ms += wall_delta * rate.\n");
  } else {
    printf("VERDICT: INCONCLUSIVE (ratio matches neither 0.5 nor 1.0)\n");
    rc = 2;
  }

  audio_free(audio);
  return rc;
}

int main(int argc, char **argv) {
  return spike_run(argc > 1 ? argv[1] : "data/test.mp3");
}
