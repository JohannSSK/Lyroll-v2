#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Filtering the library by name.
 *
 * Typing "mid" should find "Midnight City" wherever the letters fall, and
 * should not care about case or accents the user did not type. This is the
 * matching rule on its own, with no list widget attached, so the behaviour is
 * testable and the UI only has to decide what to do with a match.
 *
 * Pure C: no GTK, GLib, SQLite or GStreamer. */

/* True when `query` appears as a contiguous phrase in `text`, ignoring ASCII
 * case.
 *
 * Substring, not "letters in order": searching "mdcty" should NOT list
 * "Midnight City". Predictable beats clever when the result is a filtered
 * list the user has to trust.
 *
 * - An empty or NULL query matches everything (nothing filtered out).
 * - A space in the query matches any run of spaces, so "dark star" finds
 *   "Dark  Star"; leading and trailing spaces are ignored.
 * - The query is limited to 255 bytes; longer queries are truncated, which
 *   at that length cannot change a sensible result.
 *
 * ASCII case only: folding non-ASCII case needs locale tables, and a library
 * of song titles does not justify them. */
bool search_matches(const char *text, const char *query);

/* How many of `items` match, so the UI can say "3 of 40". A NULL `text`
 * matches nothing (and an empty query still matches everything else). */
size_t search_count_matches(const char *const *items, size_t count,
                            const char *query);
