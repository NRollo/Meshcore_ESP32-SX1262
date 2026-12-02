/* Unit test for mc_ascii_fold (the display text sanitiser). Built and run by run_tests.py. */
#include <stdio.h>
#include <string.h>

#include "mc_text.h"

static int fails;

static void expect(const char *in, size_t size, const char *want)
{
	char out[64];
	memset(out, 'x', sizeof(out));
	mc_ascii_fold(out, size, in);
	int ok = strcmp(out, want) == 0;
	printf("%s \"%s\" (size %zu) -> \"%s\"%s\n", ok ? "ok  " : "FAIL", in, size, out, ok ? "" : " (wanted different)");
	if (!ok) {
		printf("     wanted \"%s\"\n", want);
		fails++;
	}
}

int main(void)
{
	expect("plain ASCII 123", 64, "plain ASCII 123");
	expect("\xc3\x85rhus", 64, "Aarhus");                        /* Aarhus */
	expect("K\xc3\xb8" "benhavn", 64, "Kobenhavn");              /* Kobenhavn */
	expect("bl\xc3\xa5" "b\xc3\xa6r", 64, "blaabaer");           /* blaabaer */
	expect("Stra\xc3\x9f" "e", 64, "Strasse");
	expect("caf\xc3\xa9 \xc3\x9c" "ber", 64, "cafe Uber");
	expect("a\nb\tc", 64, "a b c");                              /* control characters */
	expect("price 5\xe2\x82\xac", 64, "price 5?");               /* euro sign: one placeholder */
	expect("hi \xf0\x9f\x98\x80!", 64, "hi ?!");                 /* emoji: one placeholder, not four */
	expect("\xc3\xb8" "k", 64, "ok");
	expect("abcdefgh", 6, "abcde");                              /* truncated, still terminated */
	expect("\xc3\x86" "x", 3, "AE");                             /* replacement cut to fit */
	expect("abc", 1, "");
	printf("%d failure(s)\n", fails);
	return fails ? 1 : 0;
}
