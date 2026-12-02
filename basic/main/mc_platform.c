#include <sys/time.h>
#include <time.h>

#include "esp_random.h"
#include "esp_timer.h"
#include "bootloader_random.h"

#include "mc_crypto.h"
#include "mc_platform.h"

/* 15 May 2024: a fixed point in the past so timestamps are sane before a phone sets the clock. */
#define MC_FALLBACK_EPOCH 1715770351

void mc_random(uint8_t *dest, size_t len)
{
	esp_fill_random(dest, len);
}

/* The hardware RNG only has true entropy while the radio (or this helper) feeds it. */
void mc_platform_entropy_begin(void)
{
	bootloader_random_enable();
}

void mc_platform_entropy_end(void)
{
	bootloader_random_disable();
}

uint32_t mc_millis(void)
{
	return (uint32_t)(esp_timer_get_time() / 1000);
}

uint32_t mc_rtc_get(void)
{
	time_t now = time(NULL);
	if (now < MC_FALLBACK_EPOCH) {
		mc_rtc_set(MC_FALLBACK_EPOCH);
		return MC_FALLBACK_EPOCH;
	}
	return (uint32_t)now;
}

void mc_rtc_set(uint32_t epoch_secs)
{
	struct timeval tv = { .tv_sec = (time_t)epoch_secs, .tv_usec = 0 };
	settimeofday(&tv, NULL);
}

/* Strictly increasing timestamps, even for several messages within one second. */
uint32_t mc_rtc_get_unique(void)
{
	static uint32_t last_unique;
	uint32_t t = mc_rtc_get();
	if (t <= last_unique) return ++last_unique;
	return last_unique = t;
}
