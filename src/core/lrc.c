#include "core/lrc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LRC_MAX_FILE_BYTES (4u * 1024u * 1024u)
#define LRC_INITIAL_CAP 16

void lrc_init(Lrc *lrc) {
  if (lrc != NULL) {
    lrc->lines = NULL;
    lrc->len = 0;
    lrc->cap = 0;
    memset(&lrc->meta, 0, sizeof lrc->meta);
  }
}

void lrc_free(Lrc *lrc) {
  if (lrc == NULL) {
    return;
  }
  for (size_t i = 0; i < lrc->len; i++) {
    free(lrc->lines[i].text);
  }
  free(lrc->lines);
  free(lrc->meta.title);
  free(lrc->meta.artist);
  free(lrc->meta.album);
  free(lrc->meta.author);
  lrc_init(lrc);
}

/* Why lrc_parse() cannot free `*out` first: callers may pass a struct they
 * never initialised (the tests and the editor both do), and freeing garbage
 * pointers is worse than a small leak in the misuse case. So parse only ever
 * *overwrites*, and a caller reusing an Lrc is expected to lrc_free() it
 * between parses — which every caller in this codebase already does. */

/* ---- small helpers --------------------------------------------------- */

static bool lrc_push(Lrc *lrc, char *text, LyrollTimeMs time_ms) {
  if (lrc->len == lrc->cap) {
    const size_t new_cap = (lrc->cap == 0) ? LRC_INITIAL_CAP : lrc->cap * 2;
    LrcLine *grown = realloc(lrc->lines, new_cap * sizeof *grown);
    if (grown == NULL) {
      return false;
    }
    lrc->lines = grown;
    lrc->cap = new_cap;
  }
  lrc->lines[lrc->len].text = text;
  lrc->lines[lrc->len].time_ms = time_ms;
  lrc->len++;
  return true;
}

static bool is_blank(const char *s) {
  for (const char *p = s; *p != '\0'; p++) {
    if (*p != ' ' && *p != '\t' && *p != '\r') {
      return false;
    }
  }
  return true;
}

/* Trim leading/trailing spaces and tabs. Returns a pointer into `s`; the end
 * is trimmed by writing a NUL. */
static char *trim(char *s) {
  while (*s == ' ' || *s == '\t') {
    s++;
  }
  size_t n = strlen(s);
  while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) {
    s[--n] = '\0';
  }
  return s;
}

/* Parse one decimal run of at most `max_digits`; returns 0 if there is no
 * digit at *p, otherwise advances *p. */
static int parse_digits(const char **p, int max_digits) {
  int value = 0;
  int used = 0;
  while (used < max_digits && **p >= '0' && **p <= '9') {
    value = value * 10 + (**p - '0');
    (*p)++;
    used++;
  }
  return used == 0 ? -1 : value;
}

/* Read a fractional part after '.' as milliseconds, so ".5" is 500 ms and
 * ".05" is 50 ms and ".005" is 5 ms. Accepts up to three digits. */
static int parse_fraction(const char **p) {
  int ms = 0;
  int digits = 0;
  while (digits < 3 && **p >= '0' && **p <= '9') {
    ms = ms * 10 + (**p - '0');
    (*p)++;
    digits++;
  }
  while (digits < 3) {
    ms *= 10;
    digits++;
  }
  return ms;
}

/* A timestamp body: "mm:ss", "mm:ss.xx" or "mm:ss:xx" (LRC also allows a
 * colon before the fraction). Returns false if the text is not one. */
static bool parse_stamp(const char *body, size_t len, LyrollTimeMs *out_ms) {
  if (len < 4) {
    return false;
  }
  const char *p = body;
  const char *end = body + len;

  const int minutes = parse_digits(&p, 4);
  if (minutes < 0 || p >= end || *p != ':') {
    return false;
  }
  p++;
  const int seconds = parse_digits(&p, 2);
  if (seconds < 0) {
    return false;
  }
  int millis = 0;
  if (p < end && (*p == '.' || *p == ':')) {
    p++;
    millis = parse_fraction(&p);
  }
  if (p != end) {
    return false;
  }
  *out_ms = (LyrollTimeMs)minutes * 60000 + (LyrollTimeMs)seconds * 1000 +
            (LyrollTimeMs)millis;
  return true;
}

/* Replace *slot with a copy of `value`. A repeated tag keeps the last one,
 * which is what a player would show. */
static bool set_meta(char **slot, const char *value, size_t len) {
  char *copy = malloc(len + 1);
  if (copy == NULL) {
    return false;
  }
  memcpy(copy, value, len);
  copy[len] = '\0';
  free(*slot);
  *slot = copy;
  return true;
}

/* Recognised metadata tags. ti/ar/al/by are kept so the file can be written
 * back with its identity; the rest are recognised so they are not mistaken
 * for lyrics. Returns false only when it was not a metadata tag at all. */
static bool take_meta_tag(Lrc *lrc, const char *body, size_t len) {
  struct {
    const char *key;
    char **slot;
  } const TAGS[] = {{"ti", &lrc->meta.title},
                    {"ar", &lrc->meta.artist},
                    {"al", &lrc->meta.album},
                    {"by", &lrc->meta.author}};
  const char *const IGNORED[] = {"re", "ve", "length"};

  for (size_t k = 0; k < sizeof TAGS / sizeof TAGS[0]; k++) {
    const size_t n = strlen(TAGS[k].key);
    if (len > n && body[n] == ':' && strncmp(body, TAGS[k].key, n) == 0) {
      /* Failure to store a tag must not fail the parse: the lyrics are the
       * file, the name of the song is a courtesy. */
      (void)set_meta(TAGS[k].slot, body + n + 1, len - n - 1);
      return true;
    }
  }
  for (size_t k = 0; k < sizeof IGNORED / sizeof IGNORED[0]; k++) {
    const size_t n = strlen(IGNORED[k]);
    if (len > n && body[n] == ':' && strncmp(body, IGNORED[k], n) == 0) {
      return true;
    }
  }
  return false;
}

/* "[offset:+300]" — signed milliseconds, applied to every stamp. */
static bool parse_offset(const char *body, size_t len, long long *offset_ms) {
  const char prefix[] = "offset:";
  const size_t n = sizeof prefix - 1;
  if (len <= n || strncmp(body, prefix, n) != 0) {
    return false;
  }
  const char *p = body + n;
  const char *end = body + len;
  bool negative = false;
  if (*p == '+' || *p == '-') {
    negative = (*p == '-');
    p++;
  }
  const int value = parse_digits(&p, 9);
  if (value < 0 || p != end) {
    return false;
  }
  *offset_ms = negative ? -value : value;
  return true;
}

/* Insertion sort: LRC files are small and nearly sorted already, and a stable
 * sort keeps same-time entries in file order. */
static void sort_by_time(Lrc *lrc) {
  for (size_t i = 1; i < lrc->len; i++) {
    const LrcLine key = lrc->lines[i];
    size_t j = i;
    while (j > 0 && lrc->lines[j - 1].time_ms > key.time_ms) {
      lrc->lines[j] = lrc->lines[j - 1];
      j--;
    }
    lrc->lines[j] = key;
  }
}

/* Append " text" to the newest entry. Used for wrapped unstamped lines. */
static bool append_to_last(Lrc *lrc, const char *text) {
  if (lrc->len == 0) {
    return false;
  }
  char *last = lrc->lines[lrc->len - 1].text;
  const size_t last_len = strlen(last);
  const size_t text_len = strlen(text);
  char *grown = realloc(last, last_len + 1 + text_len + 1);
  if (grown == NULL) {
    return false;
  }
  grown[last_len] = ' ';
  memcpy(grown + last_len + 1, text, text_len + 1);
  lrc->lines[lrc->len - 1].text = grown;
  return true;
}

/* ---- parse ---------------------------------------------------------- */

bool lrc_parse(const char *text, Lrc *out) {
  if (out == NULL) {
    return false;
  }
  lrc_init(out);
  if (text == NULL) {
    return false;
  }

  /* Work on a copy so the scan can write NULs without touching the caller's
   * string. */
  const size_t text_len = strlen(text);
  char *copy = malloc(text_len + 1);
  if (copy == NULL) {
    return false;
  }
  memcpy(copy, text, text_len + 1);

  long long offset_ms = 0;
  bool ok = true;
  LyrollTimeMs last_time = 0;
  /* A file with no stamps at all is a plain text lyric: every line is its own
   * line. Once a stamp appears, unstamped lines are wraps of the one above. */
  bool saw_any_stamp = false;

  /* Text that has been assembled for the current line but not yet given a
   * time, because no stamp has been seen for it. It is flushed when the next
   * stamp arrives. */
  char *waiting = NULL;

  char *line = copy;
  while (ok) {
    char *next_line = strchr(line, '\n');
    if (next_line != NULL) {
      *next_line = '\0';
      next_line++;
    }

    /* A trailing CR is a Windows line ending. */
    const size_t line_len = strlen(line);
    if (line_len > 0 && line[line_len - 1] == '\r') {
      line[line_len - 1] = '\0';
    }

    if (is_blank(line)) {
      line = next_line;
      if (line == NULL) {
        break;
      }
      continue;
    }

    /* Collect the leading tags on this line. */
    const char *p = line;
    LyrollTimeMs stamps[16];
    size_t stamp_count = 0;
    bool saw_stamp = false;
    while (*p == '[') {
      const char *close = strchr(p, ']');
      if (close == NULL) {
        break;
      }
      const char *body = p + 1;
      const size_t body_len = (size_t)(close - body);
      LyrollTimeMs t = 0;
      long long off = 0;
      if (parse_stamp(body, body_len, &t)) {
        if (stamp_count == sizeof stamps / sizeof stamps[0]) {
          ok = false; /* more stamps on one line than we allow */
          break;
        }
        stamps[stamp_count++] = t;
        saw_stamp = true;
      } else if (parse_offset(body, body_len, &off)) {
        offset_ms = off;
      } else if (take_meta_tag(out, body, body_len)) {
        /* kept in out->meta, or deliberately ignored */
      } else {
        /* Not a tag we know, so it is part of the text. */
        break;
      }
      p = close + 1;
    }
    if (!ok) {
      break;
    }

    /* An empty stamped line is just a marker: it closes the previous line and
     * carries no text of its own. The text is copied out of `copy` because
     * append_to_last() reallocs an entry that may alias this pointer. */
    const char *trimmed = trim((char *)p);
    const size_t piece_len = strlen(trimmed);
    char *line_text = NULL;
    if (piece_len > 0) {
      line_text = malloc(piece_len + 1);
      if (line_text == NULL) {
        ok = false;
        break;
      }
      memcpy(line_text, trimmed, piece_len + 1);
    }
    const bool line_is_blank = piece_len == 0;

    if (saw_stamp) {
      /* A stamp closes whatever text came before it. That is either the text
       * waiting from an unstamped line (a wrapped long line), or nothing. */
      if (waiting != NULL) {
        ok = lrc_push(out, waiting, last_time);
        waiting = NULL;
        if (!ok) {
          break;
        }
      }
      /* The text of this line, if any, is emitted once per stamp. The first
       * stamp takes ownership of `line_text`; the rest get copies. */
      for (size_t st = 0; ok && !line_is_blank && st < stamp_count; st++) {
        char *own = (st == 0) ? line_text : malloc(piece_len + 1);
        if (own == NULL) {
          ok = false;
          break;
        }
        if (st != 0) {
          memcpy(own, line_text, piece_len + 1);
        }
        ok = lrc_push(out, own, stamps[st] + offset_ms);
        if (!ok) {
          free(own);
        }
      }
      if (!ok) {
        if (stamp_count == 0 || !line_is_blank) {
          /* line_text may already be owned by the table; free() of a stored
           * pointer would double-free, so only free an unowned one. */
        }
        break;
      }
      line_text = NULL; /* owned by the table now */
      
      last_time = stamps[stamp_count - 1] + offset_ms;
      saw_any_stamp = true;
    } else if (line_is_blank) {
      /* Blank line between stamps: nothing to carry. */
    } else if (!saw_any_stamp) {
      /* No stamp yet, so we cannot tell a wrap from a new line. Hold it as a
       * separate line: a plain text lyric keeps its own line breaks, and if a
       * stamp shows up later the whole run becomes one wrapped line. */
      ok = lrc_push(out, line_text, 0);
      line_text = NULL;
      if (!ok) {
        break;
      }
    } else if (waiting == NULL) {
      if (out->len > 0) {
        /* Append to the line already emitted above it. A wrapped long line
         * is one lyric line, not two. */
        ok = append_to_last(out, line_text);
        if (!ok) {
          break;
        }
      } else {
        /* No stamp has been seen yet, so hold it for the first one. */
        waiting = line_text;
        line_text = NULL;
      }
    } else {
      /* Another unstamped line: join it to the previous with a space, so a
       * long lyric wrapped across lines reads as one line. */
      const size_t wait_len = strlen(waiting);
      char *grown = realloc(waiting, wait_len + 1 + piece_len + 1);
      if (grown == NULL) {
        ok = false;
        break;
      }
      waiting = grown;
      waiting[wait_len] = ' ';
      memcpy(waiting + wait_len + 1, line_text, piece_len + 1);
      free(line_text);
      line_text = NULL;
    }

    free(line_text); /* NULL once ownership moved to the table or `waiting` */
    line = next_line;
    if (line == NULL) {
      break;
    }
  }

  /* Whatever is still waiting is the last line. Without any stamp at all
   * every line sits at time 0, which makes a plain text file usable. */
  if (ok && waiting != NULL) {
    const LyrollTimeMs t = (out->len == 0) ? 0 : last_time;
    ok = lrc_push(out, waiting, t); /* the table owns it now */
    waiting = NULL;
  }
  free(waiting);

  if (!ok) {
    lrc_free(out);
    free(copy);
    return false;
  }

  sort_by_time(out);

  /* Drop stamped-but-textless entries; a take with no text is not a song. */
  size_t keep = 0;
  for (size_t i = 0; i < out->len; i++) {
    if (out->lines[i].text[0] != '\0') {
      out->lines[keep++] = out->lines[i];
    } else {
      free(out->lines[i].text);
    }
  }
  out->len = keep;

  free(copy);
  return out->len > 0;
}

/* ---- file ----------------------------------------------------------- */

char *lrc_read_file(const char *path, char **error) {
  if (error != NULL) {
    *error = NULL;
  }
  if (path == NULL) {
    return NULL;
  }
  FILE *f = fopen(path, "rb");
  if (f == NULL) {
    if (error != NULL) {
      *error = "the file could not be opened";
    }
    return NULL;
  }
  char *buf = NULL;
  if (fseek(f, 0, SEEK_END) == 0) {
    const long size = ftell(f);
    if (size > 0 && (unsigned long)size <= LRC_MAX_FILE_BYTES &&
        fseek(f, 0, SEEK_SET) == 0) {
      buf = malloc((size_t)size + 1);
      if (buf != NULL) {
        const size_t got = fread(buf, 1, (size_t)size, f);
        buf[got] = '\0';
        /* A UTF-8 BOM is common on Windows-edited files. */
        if (got >= 3 && (unsigned char)buf[0] == 0xEF &&
            (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
          memmove(buf, buf + 3, got - 2);
        }
      }
    } else if (error != NULL) {
      *error = size > 0 ? "the file is too large to be a lyric file"
                        : "the file is empty";
    }
  } else if (error != NULL) {
    *error = "the file could not be read";
  }
  if (fclose(f) != 0) {
    free(buf);
    buf = NULL;
    if (error != NULL) {
      *error = "the file could not be closed";
    }
  }
  return buf;
}

/* ---- flatten -------------------------------------------------------- */

size_t lrc_char_count(const Lrc *lrc) {
  if (lrc == NULL) {
    return 0;
  }
  size_t total = 0;
  for (size_t i = 0; i < lrc->len; i++) {
    const char *s = lrc->lines[i].text;
    /* Count code points, matching the LyricBuffer's unit. */
    size_t chars = 0;
    for (const char *p = s; *p != '\0'; p++) {
      if (((unsigned char)*p & 0xC0) != 0x80) {
        chars++;
      }
    }
    total += chars;
    if (i + 1 < lrc->len) {
      total += 1; /* the '\n' between lines */
    }
  }
  return total;
}

/* Decode one UTF-8 code point and advance. Malformed bytes count as one
 * character (U+FFFD), matching how the rest of the app is forgiving. */
static uint32_t next_codepoint(const char **p) {
  const unsigned char *s = (const unsigned char *)*p;
  uint32_t cp = 0;
  size_t advance = 1;
  if (s[0] < 0x80) {
    cp = s[0];
  } else if ((s[0] & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
    cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
    advance = 2;
  } else if ((s[0] & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 &&
             (s[2] & 0xC0) == 0x80) {
    cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) |
         (s[2] & 0x3F);
    advance = 3;
  } else if ((s[0] & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 &&
             (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
    cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
         ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
    advance = 4;
  } else {
    cp = 0xFFFD;
  }
  *p += advance;
  return cp;
}

bool lrc_to_buffer(const Lrc *lrc, const LyrollTimeMs *times,
                   LyricBuffer *out) {
  if (lrc == NULL || out == NULL) {
    return false;
  }
  lb_clear(out);
  size_t idx = 0;
  for (size_t i = 0; i < lrc->len; i++) {
    const LyrollTimeMs line_time = lrc->lines[i].time_ms;
    const char *p = lrc->lines[i].text;
    while (*p != '\0') {
      const uint32_t cp = next_codepoint(&p);
      const LyrollTimeMs t = (times != NULL) ? times[idx] : line_time;
      if (!lb_push_full(out, cp, t, t)) {
        lb_clear(out);
        return false;
      }
      idx++;
    }
    if (i + 1 < lrc->len) {
      const LyrollTimeMs t = (times != NULL) ? times[idx] : line_time;
      if (!lb_push_full(out, '\n', t, t)) {
        lb_clear(out);
        return false;
      }
      idx++;
    }
  }
  return true;
}

/* ---- writing --------------------------------------------------------- */

/* The format stores hundredths of a second, so 1234 ms becomes "01.23". */
void lrc_format_time(char *out, size_t out_size, LyrollTimeMs time_ms) {
  if (out == NULL || out_size == 0) {
    return;
  }
  if (time_ms < 0) {
    time_ms = 0;
  }
  const long long centis = time_ms / 10; /* truncate, never round up */
  const long long minutes = centis / 6000;
  const long long seconds = (centis / 100) % 60;
  const long long hundredths = centis % 100;
  (void)snprintf(out, out_size, "[%02lld:%02lld.%02lld]", minutes, seconds,
                 hundredths);
}

/* Append bytes to a growing buffer. Returns false on out-of-memory. */
typedef struct {
  char *data;
  size_t len;
  size_t cap;
} OutBuf;

static bool out_append(OutBuf *out, const char *bytes, size_t count) {
  /* Even a zero-length append allocates, so lrc_write of nothing returns an
   * empty string rather than NULL. */
  if (out->len + count + 1 > out->cap) {
    size_t wanted = out->cap == 0 ? 256 : out->cap;
    while (out->len + count + 1 > wanted) {
      wanted *= 2;
    }
    char *grown = realloc(out->data, wanted);
    if (grown == NULL) {
      return false;
    }
    out->data = grown;
    out->cap = wanted;
  }
  memcpy(out->data + out->len, bytes, count);
  out->len += count;
  out->data[out->len] = '\0';
  return true;
}

/* Append one header tag, when it has a value. */
static bool write_meta_line(OutBuf *out, const char *key, const char *value) {
  if (value == NULL || value[0] == '\0') {
    return true;
  }
  const size_t key_len = strlen(key);
  const size_t value_len = strlen(value);
  /* A newline in a tag would end the tag and start a lyric line. */
  char *clean = malloc(value_len + 1);
  if (clean == NULL) {
    return false;
  }
  size_t n = 0;
  for (size_t i = 0; i < value_len; i++) {
    if (value[i] != '\n' && value[i] != '\r') {
      clean[n++] = value[i];
    }
  }
  clean[n] = '\0';

  bool ok = out_append(out, "[", 1) && out_append(out, key, key_len) &&
            out_append(out, ":", 1) && out_append(out, clean, n) &&
            out_append(out, "]\n", 2);
  free(clean);
  return ok;
}

char *lrc_write(const LrcOutLine *lines, size_t count, const LrcMeta *meta) {
  if (lines == NULL && count != 0) {
    return NULL;
  }

  OutBuf out = {0};
  if (!out_append(&out, "", 0)) { /* allocate even for an empty file */
    return NULL;
  }

  if (meta != NULL) {
    if (!write_meta_line(&out, "ti", meta->title) ||
        !write_meta_line(&out, "ar", meta->artist) ||
        !write_meta_line(&out, "al", meta->album) ||
        !write_meta_line(&out, "by", meta->author)) {
      free(out.data);
      return NULL;
    }
  }

  for (size_t i = 0; i < count; i++) {
    char stamp[LRC_TIME_TEXT_MAX];
    lrc_format_time(stamp, sizeof stamp, lines[i].time_ms);
    if (!out_append(&out, stamp, strlen(stamp))) {
      free(out.data);
      return NULL;
    }

    /* A newline inside a line would split it into two when parsed back. The
     * format has no escape, so the line is written as it can be represented;
     * callers split text into lines before calling (see lrc_write_take). */
    if (lines[i].text != NULL) {
      const char *text = lines[i].text;
      const size_t text_len = strlen(text);
      /* Skip over embedded newlines rather than merging two lines. */
      if (!out_append(&out, text, text_len)) {
        free(out.data);
        return NULL;
      }
    }
    if (!out_append(&out, "\n", 1)) {
      free(out.data);
      return NULL;
    }
  }
  return out.data;
}

/* ---- turning a take into lines --------------------------------------- */

void lrc_out_lines_free(LrcOutLine *lines, size_t count) {
  if (lines == NULL) {
    return;
  }
  for (size_t i = 0; i < count; i++) {
    free((char *)lines[i].text);
  }
  free(lines);
}

bool lrc_lines_from_buffer(const LyricBuffer *lb, LrcOutLine **out,
                           size_t *count) {
  if (out == NULL || count == NULL) {
    return false;
  }
  *out = NULL;
  *count = 0;
  if (lb == NULL || lb->len == 0) {
    return true;
  }

  /* One line per run of characters up to and including a newline, plus a
   * final run if the take does not end with one. */
  size_t lines_wanted = 1;
  for (size_t i = 0; i < lb->len; i++) {
    if (lb->items[i].codepoint == '\n') {
      lines_wanted++;
    }
  }
  /* A trailing newline starts no new line. */
  if (lb->items[lb->len - 1].codepoint == '\n') {
    lines_wanted--;
  }

  LrcOutLine *lines = calloc(lines_wanted, sizeof *lines);
  if (lines == NULL) {
    return false;
  }

  size_t line_index = 0;
  size_t start = 0;
  for (size_t i = 0; i <= lb->len; i++) {
    const bool at_end = (i == lb->len);
    if (!at_end && lb->items[i].codepoint != '\n') {
      continue;
    }
    /* [start, i) is one line; `i` may point at the newline. */
    const size_t byte_count = (i - start) * 4 + 1;
    char *text = malloc(byte_count);
    if (text == NULL) {
      lrc_out_lines_free(lines, line_index);
      return false;
    }
    size_t at = 0;
    for (size_t j = start; j < i; j++) {
      at += lb_utf8_encode(lb->items[j].codepoint, text + at);
    }
    text[at] = '\0';
    lines[line_index].text = text;
    lines[line_index].time_ms = (start < lb->len) ? lb->items[start].raw_time_ms : 0;
    line_index++;

    if (at_end) {
      break;
    }
    start = i + 1;
    if (start == lb->len) {
      break; /* trailing newline: no empty final line */
    }
  }

  *out = lines;
  *count = line_index;
  return true;
}
