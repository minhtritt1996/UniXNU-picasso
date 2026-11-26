/* Host fixture for the scan coverage and result-merge rules the station boundary uses.
 * The networks here are synthetic fixtures, not anything heard on air. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../wifi-ath10k/kernel-full/bsd/sys/hakios.scan_cache.h"

#define NS(n) (n##ull)
#define SECOND NS(1000000000)
#define FRESH (10 * SECOND)

static const struct hakios_sta_channel radio_channels[] = {
	{ 2412, 0 }, { 2437, 0 }, { 2462, 0 }, { 5180, 0 }, { 5300, 0 },
};

static void
fixture_bss(struct hakios_sta_bss *bss, uint16_t frequency, uint8_t last, const char *ssid)
{
	static const uint8_t rsn[] = { 48, 2, 1, 0 };

	memset(bss, 0, sizeof(*bss));
	bss->bssid[0] = 0x02;
	bss->bssid[5] = last;
	bss->frequency = frequency;
	bss->rssi = -55;
	bss->ssid_length = (uint8_t)strlen(ssid);
	memcpy(bss->ssid, ssid, bss->ssid_length);
	memcpy(bss->elements, rsn, sizeof(rsn));
	bss->elements_length = sizeof(rsn);
}

static bool
has_frequency(const struct hakios_scan_cache_entry *entries, unsigned count, uint16_t frequency)
{
	for (unsigned i = 0; i < count; i++) {
		if (entries[i].bss.frequency == frequency) {
			return true;
		}
	}
	return false;
}

int
main(void)
{
	unsigned cases = 0;
	struct hakios_scan_clock clock;
	struct hakios_sta_scan all = { 0 }, low = { 0 }, high = { 0 }, directed = { 0 }, invalid = { 0 };
	struct hakios_scan_cache_entry entries[8];
	struct hakios_sta_bss a, b, c;
	unsigned count;

	memset(&clock, 0, sizeof(clock));
	memset(entries, 0, sizeof(entries));
	fixture_bss(&a, 2412, 1, "fixture-old-low");
	fixture_bss(&b, 5180, 2, "fixture-high");
	fixture_bss(&c, 2437, 3, "fixture-new-low");

	low.frequencies[low.frequency_count++] = 2412;
	low.frequencies[low.frequency_count++] = 2437;
	low.frequencies[low.frequency_count++] = 2462;
	high.frequencies[high.frequency_count++] = 5180;
	high.frequencies[high.frequency_count++] = 5300;
	invalid.frequencies[invalid.frequency_count++] = 999;

	/* Channel coverage is a union of completed scans, fresh for ten seconds. */
	hakios_scan_clock_note(&clock, &low, radio_channels, 5, 100 * SECOND);
	assert(hakios_scan_clock_covers(&clock, &low, radio_channels, 5, 109 * SECOND, FRESH));
	assert(!hakios_scan_clock_covers(&clock, &low, radio_channels, 5, 111 * SECOND, FRESH));
	assert(!hakios_scan_clock_covers(&clock, &high, radio_channels, 5, 109 * SECOND, FRESH));
	assert(!hakios_scan_clock_covers(&clock, &all, radio_channels, 5, 109 * SECOND, FRESH));
	hakios_scan_clock_note(&clock, &high, radio_channels, 5, 101 * SECOND);
	assert(hakios_scan_clock_covers(&clock, &all, radio_channels, 5, 110 * SECOND, FRESH));
	cases += 5;

	/* Frequencies outside the radio do not count; a request naming only those is not cached. */
	assert(!hakios_scan_clock_covers(&clock, &invalid, radio_channels, 5, 110 * SECOND, FRESH));
	invalid.frequencies[invalid.frequency_count++] = 2412;
	assert(hakios_scan_clock_covers(&clock, &invalid, radio_channels, 5, 110 * SECOND, FRESH));
	cases += 2;

	/* A partial scan replaces only results on the channels it scanned. */
	count = 0;
	entries[count].bss = a; entries[count++].scanned_ns = 90 * SECOND;
	entries[count].bss = b; entries[count++].scanned_ns = 91 * SECOND;
	count = hakios_scan_cache_evict(entries, count, &low);
	assert(count == 1 && entries[0].bss.frequency == 5180);
	count = hakios_scan_cache_merge_one(entries, count, 8, &c, 102 * SECOND);
	assert(count == 2 && has_frequency(entries, count, 5180) && has_frequency(entries, count, 2437));
	assert(!has_frequency(entries, count, 2412));
	assert(entries[1].bss.elements_length == 4 && entries[1].bss.elements[0] == 48);
	cases += 4;

	/* The same access point heard again replaces its older self instead of duplicating it. */
	b.frequency = 5300;
	count = hakios_scan_cache_merge_one(entries, count, 8, &b, 103 * SECOND);
	assert(count == 2);
	assert(has_frequency(entries, count, 5300) && !has_frequency(entries, count, 5180));
	cases += 2;

	/* A full scan replaces everything. */
	count = hakios_scan_cache_evict(entries, count, &all);
	assert(count == 0);
	cases += 1;

	/* A directed scan is cached only when the network itself is already present. */
	count = 0;
	entries[count].bss = c; entries[count++].scanned_ns = 102 * SECOND;
	directed.ssid_length = c.ssid_length;
	memcpy(directed.ssid, c.ssid, c.ssid_length);
	assert(hakios_scan_cache_satisfies(&clock, &directed, radio_channels, 5, entries, count, 110 * SECOND, FRESH));
	directed.ssid[0] ^= 1;
	assert(!hakios_scan_cache_satisfies(&clock, &directed, radio_channels, 5, entries, count, 110 * SECOND, FRESH));
	cases += 2;

	/* An undirected scan may be cached even when nothing was heard: an empty neighborhood is a result. */
	assert(hakios_scan_cache_satisfies(&clock, &all, radio_channels, 5, entries, 0, 110 * SECOND, FRESH));
	cases += 1;

	/* Readers see the result age advance after the scan, without mutating the cached copy. */
	entries[0].bss.age_ms = 20;
	entries[0].scanned_ns = 100 * SECOND;
	assert(hakios_scan_cache_age_ms(&entries[0], 103 * SECOND) == 3020);
	assert(entries[0].bss.age_ms == 20);
	cases += 2;

	printf("PASS scan cache: %u cases\n", cases);
	return 0;
}
