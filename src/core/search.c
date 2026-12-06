#include "core/search.h"

#include <stdint.h>
#include <string.h>

/* Matching is done on a folded form of both strings rather than byte by byte,
 * so "cafe" finds "Café" and "STRASSE" finds "Straße" is at least attempted
 * for the letters where a one-to-one mapping exists.
 *
 * Folding covers the Latin-1 and Latin Extended-A ranges by hand: a table is
 * dull but it is exact, needs no locale, and cannot change behaviour when the
 * process locale does. Characters outside it compare unchanged, which for
 * Cyrillic or Greek titles means case must match — honest and predictable.
 *
 * Decomposed input (e + U+0301) is also folded: combining marks are dropped,
 * so the two ways of writing "é" search the same. */

static bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Decode one UTF-8 code point. Malformed input yields U+FFFD and consumes one
 * byte, so a corrupt string cannot send the walk backwards. */
static uint32_t next_cp(const char **p) {
  const unsigned char *s = (const unsigned char *)*p;
  const unsigned char c = *s;

  size_t n = 0;
  uint32_t cp = 0;
  if (c < 0x80) {
    n = 1;
    cp = c;
  } else if ((c & 0xE0) == 0xC0) {
    n = 2;
    cp = c & 0x1F;
  } else if ((c & 0xF0) == 0xE0) {
    n = 3;
    cp = c & 0x0F;
  } else if ((c & 0xF8) == 0xF0) {
    n = 4;
    cp = c & 0x07;
  } else {
    *p += 1;
    return 0xFFFD;
  }
  for (size_t i = 1; i < n; i++) {
    if ((s[i] & 0xC0) != 0x80) {
      *p += 1;
      return 0xFFFD;
    }
    cp = (cp << 6) | (s[i] & 0x3F);
  }
  *p += n;
  return cp;
}

/* Combining diacritical marks: dropped, so precomposed and decomposed text
 * fold the same way. */
static bool is_combining(uint32_t cp) {
  return cp >= 0x0300 && cp <= 0x036F;
}

/* Accented Latin letters and their unaccented forms. */
static const struct {
  uint32_t from;
  char to;
} FOLD[] = {
    {0x00C0, 'a'}, {0x00C1, 'a'}, {0x00C2, 'a'}, {0x00C3, 'a'}, {0x00C4, 'a'},
    {0x00C5, 'a'}, {0x00C7, 'c'}, {0x00C8, 'e'}, {0x00C9, 'e'},
    {0x00CA, 'e'}, {0x00CB, 'e'}, {0x00CC, 'i'}, {0x00CD, 'i'}, {0x00CE, 'i'},
    {0x00CF, 'i'}, {0x00D0, 'd'}, {0x00D1, 'n'}, {0x00D2, 'o'}, {0x00D3, 'o'},
    {0x00D4, 'o'}, {0x00D5, 'o'}, {0x00D6, 'o'}, {0x00D8, 'o'}, {0x00D9, 'u'},
    {0x00DA, 'u'}, {0x00DB, 'u'}, {0x00DC, 'u'}, {0x00DD, 'y'}, {0x00DF, 's'},
    {0x00E0, 'a'}, {0x00E1, 'a'}, {0x00E2, 'a'}, {0x00E3, 'a'}, {0x00E4, 'a'},
    {0x00E5, 'a'}, {0x00E7, 'c'}, {0x00E8, 'e'}, {0x00E9, 'e'},
    {0x00EA, 'e'}, {0x00EB, 'e'}, {0x00EC, 'i'}, {0x00ED, 'i'}, {0x00EE, 'i'},
    {0x00EF, 'i'}, {0x00F0, 'd'}, {0x00F1, 'n'}, {0x00F2, 'o'}, {0x00F3, 'o'},
    {0x00F4, 'o'}, {0x00F5, 'o'}, {0x00F6, 'o'}, {0x00F8, 'o'}, {0x00F9, 'u'},
    {0x00FA, 'u'}, {0x00FB, 'u'}, {0x00FC, 'u'}, {0x00FD, 'y'}, {0x00FF, 'y'},
    {0x0100, 'a'}, {0x0101, 'a'}, {0x0102, 'a'}, {0x0103, 'a'}, {0x0104, 'a'},
    {0x0105, 'a'}, {0x0106, 'c'}, {0x0107, 'c'}, {0x0108, 'c'}, {0x0109, 'c'},
    {0x010A, 'c'}, {0x010B, 'c'}, {0x010C, 'c'}, {0x010D, 'c'}, {0x010E, 'd'},
    {0x010F, 'd'}, {0x0112, 'e'}, {0x0113, 'e'}, {0x0114, 'e'}, {0x0115, 'e'},
    {0x0116, 'e'}, {0x0117, 'e'}, {0x0118, 'e'}, {0x0119, 'e'}, {0x011A, 'e'},
    {0x011B, 'e'}, {0x011C, 'g'}, {0x011D, 'g'}, {0x011E, 'g'}, {0x011F, 'g'},
    {0x0120, 'g'}, {0x0121, 'g'}, {0x0122, 'g'}, {0x0123, 'g'}, {0x0124, 'h'},
    {0x0125, 'h'}, {0x0128, 'i'}, {0x0129, 'i'}, {0x012A, 'i'}, {0x012B, 'i'},
    {0x012C, 'i'}, {0x012D, 'i'}, {0x012E, 'i'}, {0x012F, 'i'}, {0x0130, 'i'},
    {0x0132, 'i'}, {0x0133, 'i'}, {0x0134, 'j'}, {0x0135, 'j'}, {0x0136, 'k'},
    {0x0137, 'k'}, {0x0139, 'l'}, {0x013A, 'l'}, {0x013B, 'l'}, {0x013C, 'l'},
    {0x013D, 'l'}, {0x013E, 'l'}, {0x013F, 'l'}, {0x0140, 'l'}, {0x0141, 'l'},
    {0x0142, 'l'}, {0x0143, 'n'}, {0x0144, 'n'}, {0x0145, 'n'}, {0x0146, 'n'},
    {0x0147, 'n'}, {0x0148, 'n'}, {0x0149, 'n'}, {0x014C, 'o'}, {0x014D, 'o'},
    {0x014E, 'o'}, {0x014F, 'o'}, {0x0150, 'o'}, {0x0151, 'o'}, {0x0154, 'r'},
    {0x0155, 'r'}, {0x0156, 'r'}, {0x0157, 'r'}, {0x0158, 'r'}, {0x0159, 'r'},
    {0x015A, 's'}, {0x015B, 's'}, {0x015C, 's'}, {0x015D, 's'}, {0x015E, 's'},
    {0x015F, 's'}, {0x0160, 's'}, {0x0161, 's'}, {0x0162, 't'}, {0x0163, 't'},
    {0x0164, 't'}, {0x0165, 't'}, {0x0168, 'u'}, {0x0169, 'u'}, {0x016A, 'u'},
    {0x016B, 'u'}, {0x016C, 'u'}, {0x016D, 'u'}, {0x016E, 'u'}, {0x016F, 'u'},
    {0x0170, 'u'}, {0x0171, 'u'}, {0x0172, 'u'}, {0x0173, 'u'}, {0x0174, 'w'},
    {0x0175, 'w'}, {0x0176, 'y'}, {0x0177, 'y'}, {0x0178, 'y'}, {0x0179, 'z'},
    {0x017A, 'z'}, {0x017B, 'z'}, {0x017C, 'z'}, {0x017D, 'z'}, {0x017E, 'z'},
};

/* Letters that fold to more than one character. Kept apart from FOLD because
 * a ligature is one letter that reads as two: "\xc3\x86on" must match "aeon". */
static const struct {
  uint32_t from;
  const char *to;
} EXPAND[] = {
    {0x00C6, "ae"}, {0x00E6, "ae"}, {0x0152, "oe"}, {0x0153, "oe"},
};

/* The folded byte a code point contributes. Returns false when there is no
 * fold, which is different from a code point that folds to NUL (there is
 * none, but the distinction keeps the caller honest). */
static bool fold_cp(uint32_t cp, char *out) {
  if (cp >= 'A' && cp <= 'Z') {
    *out = (char)(cp - 'A' + 'a');
    return true;
  }
  if (cp < 0x80) {
    *out = (char)cp;
    return true;
  }
  for (size_t i = 0; i < sizeof FOLD / sizeof FOLD[0]; i++) {
    if (FOLD[i].from == cp) {
      *out = FOLD[i].to;
      return true;
    }
  }
  return false;
}

/* Append the folded form of `text` to `out`. Returns the length written.
 * A code point with no fold is copied through as its own UTF-8 bytes, so it
 * still compares equal to itself. */
static size_t fold(const char *text, char *out, size_t out_size) {
  size_t len = 0;
  const char *p = text;
  while (*p != '\0' && len + 5 < out_size) {
    const char *start = p;
    const uint32_t cp = next_cp(&p);
    if (is_combining(cp)) {
      continue; /* e + combining acute folds like a precomposed e-acute */
    }
    bool expanded = false;
    for (size_t i = 0; i < sizeof EXPAND / sizeof EXPAND[0]; i++) {
      if (EXPAND[i].from == cp) {
        const size_t n = strlen(EXPAND[i].to);
        if (len + n < out_size) {
          memcpy(out + len, EXPAND[i].to, n);
          len += n;
        }
        expanded = true;
        break;
      }
    }
    if (expanded) {
      continue;
    }
    char folded = 0;
    if (fold_cp(cp, &folded)) {
      out[len++] = folded;
      continue;
    }
    /* No fold: copy the original bytes, so an unfolded character still
     * matches itself exactly. */
    const size_t n = (size_t)(p - start);
    if (len + n < out_size) {
      memcpy(out + len, start, n);
      len += n;
    }
  }
  out[len] = '\0';
  return len;
}

/* Collapse runs of spaces into one and drop the ends. */
static size_t normalise_spaces(char *text) {
  size_t len = 0;
  bool last_space = false;
  for (const char *p = text; *p != '\0'; p++) {
    if (is_space(*p)) {
      if (last_space || len == 0) {
        continue;
      }
      last_space = true;
      text[len++] = ' ';
    } else {
      last_space = false;
      text[len++] = *p;
    }
  }
  if (len > 0 && text[len - 1] == ' ') {
    len--;
  }
  text[len] = '\0';
  return len;
}

bool search_matches(const char *text, const char *query) {
  if (query == NULL) {
    return true;
  }

  /* Folded, space-collapsed copies of both sides. 512 bytes each is far more
   * than a song title or a half-typed query needs; a longer one is truncated,
   * which at that length cannot change a sensible answer. */
  char needle[512];
  char haystack[512];
  if (fold(query, needle, sizeof needle) > 0) {
    normalise_spaces(needle);
  }
  if (needle[0] == '\0') {
    return true; /* empty or all-space query matches everything */
  }
  if (text == NULL) {
    return false;
  }
  fold(text, haystack, sizeof haystack);
  normalise_spaces(haystack);

  /* Contiguous phrase, not scattered letters: a filtered list the reader has
   * to trust must be predictable. */
  return strstr(haystack, needle) != NULL;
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
