#include "audio/audio.h"

#include <raylib.h>
#include <stdio.h>

/* Hardcoded for now. Optionally override with: lyroll-proto path/to/song.mp3 */
#define DEFAULT_MP3 "data/test.mp3"

static void format_time(int64_t ms, char *out, size_t out_size) {
  if (ms < 0) {
    snprintf(out, out_size, "--:--.---");
    return;
  }
  snprintf(out, out_size, "%02d:%02d.%03d", (int)(ms / 60000),
           (int)((ms / 1000) % 60), (int)(ms % 1000));
}

int main(int argc, char **argv) {
  const char *path = (argc > 1) ? argv[1] : DEFAULT_MP3;

  Audio *audio = audio_new();
  if (audio == NULL) {
    return 1;
  }
  if (!audio_open(audio, path)) {
    audio_free(audio);
    return 1;
  }

  InitWindow(800, 360, "Lyroll prototype");
  SetTargetFPS(60);

  while (!WindowShouldClose()) {
    audio_poll(audio);

    if (IsKeyPressed(KEY_SPACE)) {
      if (audio_is_playing(audio)) {
        audio_pause(audio);
      } else {
        audio_play(audio);
      }
    }
    if (IsKeyPressed(KEY_ONE)) {
      audio_set_rate(audio, 1.0);
    }
    if (IsKeyPressed(KEY_TWO)) {
      audio_set_rate(audio, 0.5);
    }
    if (IsKeyPressed(KEY_THREE)) {
      audio_set_rate(audio, 0.25);
    }

    char pos[16];
    format_time(audio_position_ms(audio), pos, sizeof pos);

    BeginDrawing();
    ClearBackground(RAYWHITE);
    DrawText(path, 20, 20, 18, GRAY);
    DrawText(TextFormat("position: %s", pos), 20, 70, 40, DARKBLUE);
    DrawText(TextFormat("rate: %.2fx", audio_get_rate(audio)), 20, 130, 40,
             DARKGREEN);
    DrawText(audio_is_playing(audio) ? "PLAYING" : "PAUSED", 20, 190, 30,
             audio_is_playing(audio) ? DARKGREEN : MAROON);
    if (audio_at_eos(audio)) {
      DrawText("end of stream", 20, 230, 24, ORANGE);
    }
    if (audio_error(audio) != NULL) {
      DrawText(audio_error(audio), 20, 270, 20, RED);
    }
    DrawText("SPACE play/pause    1 = 1.0x    2 = 0.5x    3 = 0.25x", 20, 320,
             18, GRAY);
    EndDrawing();
  }

  CloseWindow();
  audio_free(audio);
  return 0;
}
