#include "core/search.h"

#include <stdint.h>

static char ascii_lower(char c) {
  if (c >= 'A' && c <= 'Z') {
    return (char)(c - 'A' + 'a');
  }
  return c;
}

static bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Copy `query` into `out`, lowercased and with every run of spaces turned
 * into a single space. Returns the length. Caller provides the room. */
static size_t normalise(const char *query, char *out, size_t out_size) {
  size_t len = 0;
  bool last_space = false;
  while (*query != '\0' && len + 1 < out_size) {
    const char c = *query++;
    if (is_space(c)) {
      if (last_space || len == 0) {
        continue; /* collapse runs and drop leading space */
      }
      last_space = true;
      out[len++] = ' ';
    } else {
      last_space = false;
      out[len++] = ascii_lower(c);
    }
  }
  /* Drop a trailing space. */
  if (len > 0 && out[len - 1] == ' ') {
    len--;
  }
  out[len] = '\0';
  return len;
}

/* Whether `text`, starting here, contains `needle` (already lowercased and
 * space-normalised), comparing spaces loosely. */
static bool contains_from(const char *text, const char *needle) {
  for (const char *start = text; *start != '\0'; start++) {
    const char *t = start;
    const char *n = needle;
    while (*n != '\0') {
      if (*n == ' ') {
        if (!is_space(*t)) {
          break;
        }
        while (is_space(*t)) {
          t++;
        }
        n++;
        continue;
      }
      if (ascii_lower(*t) != *n) {
        break;
      }
      t++;
      n++;
    }
    if (*n == '\0') {
      return true;
    }
  }
  return false;
}

bool search_matches(const char *text, const char *query) {
  if (query == NULL) {
    return true;
  }
  char needle[256];
  const size_t needle_len = normalise(query, needle, sizeof needle);
  if (needle_len == 0) {
    return true; /* an empty or all-space query matches everything */
  }
  if (text == NULL) {
    return false;
  }
  return contains_from(text, needle);
}

size_t search_count_matches(const char *const *items, size_t count,
                            const char *query) {
  if (items == NULL) {
    return 0;
  }
  size_t matches = 0;
  for (size_t i = 0; i < count; i++) {
    if (search_matches(items[i], query)) {
      matches++;
    }
  }
  return matches;
}
