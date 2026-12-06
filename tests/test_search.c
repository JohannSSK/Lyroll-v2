/* The library filter's matching rule, tested without a list widget. */
#include <assert.h>
#include <stdio.h>

#include "core/search.h"

static void test_empty_query_matches_all(void) {
  assert(search_matches("anything", ""));
  assert(search_matches("anything", NULL));
  assert(search_matches("anything", "   "));
  assert(search_matches("", ""));
  /* No title at all: only an empty query matches. */
  assert(!search_matches(NULL, "a"));
  assert(search_matches(NULL, ""));
}

static void test_substring(void) {
  assert(search_matches("Midnight City", "mid"));
  assert(search_matches("Midnight City", "night"));
  assert(search_matches("Midnight City", "city"));
  assert(!search_matches("Midnight City", "moon"));
  /* Case-insensitive, in both directions. */
  assert(search_matches("Midnight City", "MID"));
  assert(search_matches("midnight city", "Mid"));
}

/* A phrase, not scattered letters: "mnc" must not list "Midnight City". */
static void test_letters_must_be_contiguous(void) {
  assert(!search_matches("Midnight City", "mnc"));
  assert(!search_matches("Midnight City", "mdcty"));
  assert(search_matches("Midnight City", "night c"));
}

/* Typing a space should not stop the match before the next word. */
static void test_spaces(void) {
  assert(search_matches("Dark Star", "dark s"));
  assert(search_matches("Dark  Star", "dark star")); /* double space */
  assert(search_matches("Dark Star", "  dark  "));   /* padded query */
  assert(search_matches("Dark Star", "dark "));
}

static void test_count(void) {
  const char *const titles[] = {"Dark Star", "Midnight City", "dark horse"};
  assert(search_count_matches(titles, 3, "dark") == 2);
  assert(search_count_matches(titles, 3, "") == 3);
  assert(search_count_matches(titles, 3, "zzz") == 0);
  assert(search_count_matches(NULL, 3, "dark") == 0);
}

/* One rule for titles and lyric lines: accents are optional when typing. */
static void test_accents_fold(void) {
  assert(search_matches("Caf\xc3\xa9", "cafe"));
  assert(search_matches("Cafe", "caf\xc3\xa9"));
  assert(search_matches("Mot\xc3\xb6rhead", "motorhead"));
  assert(search_matches("Sigur R\xc3\xb3s", "sigur ros"));
  assert(search_matches("\xc3\x86on Flux", "aeon"));
  /* Decomposed (e + combining acute) folds the same as precomposed. */
  assert(search_matches("Cafe\xcc\x81", "caf\xc3\xa9"));
  assert(search_matches("Caf\xc3\xa9", "cafe\xcc\x81"));
}

/* Text outside the folded ranges still compares, just case-sensitively: no
 * locale tables, no surprises. */
static void test_other_scripts_pass_through(void) {
  assert(search_matches("\xd0\x9c\xd0\xbe\xd1\x81\xd0\xba\xd0\xb2\xd0\xb0",
                        "\xd0\x9c\xd0\xbe\xd1\x81\xd0\xba\xd0\xb2\xd0\xb0"));
  assert(!search_matches("\xd0\x9c\xd0\xbe\xd1\x81\xd0\xba\xd0\xb2\xd0\xb0", "zzz"));
}

/* Malformed UTF-8 must not walk backwards or read past the end. */
static void test_malformed_utf8(void) {
  assert(search_matches("bad \xff\xfe text", "bad"));
  assert(search_matches("bad \xff\xfe text", "text"));
  assert(!search_matches("\xc3", "abc"));
}

int main(void) {
  test_empty_query_matches_all();
  test_substring();
  test_letters_must_be_contiguous();
  test_spaces();
  test_count();
  test_accents_fold();
  test_other_scripts_pass_through();
  test_malformed_utf8();
  printf("ok\n");
  return 0;
}
