#pragma once

#include <stddef.h>

/* Folds UTF-8 text to printable ASCII for fonts that only have ASCII glyphs: Latin-1 letters are
 * transliterated (for example the Danish letters become ae, o and aa), control characters become
 * spaces and every other code point becomes a single '?'. The result is always NUL terminated. */
void mc_ascii_fold(char *dst, size_t dst_size, const char *src);
