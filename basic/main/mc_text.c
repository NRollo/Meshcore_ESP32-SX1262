#include <stdint.h>

#include "mc_text.h"

void mc_ascii_fold(char *dst, size_t dst_size, const char *src)
{
	static const char *latin1[64] = {   /* U+00C0 .. U+00FF */
		"A","A","A","A","A","Aa","AE","C","E","E","E","E","I","I","I","I",
		"D","N","O","O","O","O","O","x","O","U","U","U","U","Y","Th","ss",
		"a","a","a","a","a","aa","ae","c","e","e","e","e","i","i","i","i",
		"d","n","o","o","o","o","o","/","o","u","u","u","u","y","th","y"
	};
	size_t n = 0;
	const uint8_t *s = (const uint8_t *)src;

	if (dst_size == 0) return;
	while (*s && n + 1 < dst_size) {
		if (*s < 0x20 || *s == 0x7F) {
			dst[n++] = ' ';
			s++;
		} else if (*s < 0x7F) {
			dst[n++] = (char)*s++;
		} else if (*s == 0xC3 && (s[1] & 0xC0) == 0x80) {   /* U+00C0 .. U+00FF */
			const char *r = latin1[s[1] & 0x3F];
			while (*r && n + 1 < dst_size) dst[n++] = *r++;
			s += 2;
		} else {
			dst[n++] = '?';   /* one placeholder per code point */
			s++;
			while ((*s & 0xC0) == 0x80) s++;
		}
	}
	dst[n] = 0;
}
