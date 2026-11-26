/*
 * Darwin-on-hakios: the scan cache's channel and result bookkeeping.
 *
 * Pure C, with no kernel dependency, so the host fixture pins the same rules the
 * station boundary uses: when a scan's channels are fresh, which cached results a
 * later partial scan replaces, and how old a cached result really is.
 */
#ifndef _SYS_HAKIOS_SCAN_CACHE_H_
#define _SYS_HAKIOS_SCAN_CACHE_H_

#include <string.h>

#include "hakios.sta.h"

#define HAKIOS_SCAN_CLOCK_MOST  96       /* as many channels as the station boundary keeps */

/* When each channel was last scanned, in the caller's nanosecond time base. Zero: never. */
struct hakios_scan_clock {
	uint16_t frequency[HAKIOS_SCAN_CLOCK_MOST];
	uint64_t at[HAKIOS_SCAN_CLOCK_MOST];
};

/* A cached scan result and when the scan that supplied it completed. */
struct hakios_scan_cache_entry {
	struct hakios_sta_bss bss;
	uint64_t scanned_ns;
};

static inline bool
hakios_scan_has_frequency(const struct hakios_sta_scan *scan, uint16_t frequency)
{
	if (scan->frequency_count == 0) {
		return true;                    /* no list: every channel */
	}
	for (unsigned i = 0; i < scan->frequency_count && i < 64; i++) {
		if (scan->frequencies[i] == frequency) {
			return true;
		}
	}
	return false;
}

static inline bool
hakios_scan_channel_listed(const struct hakios_sta_channel *channels, unsigned count, uint16_t frequency)
{
	for (unsigned i = 0; i < count; i++) {
		if (channels[i].frequency == frequency) {
			return true;
		}
	}
	return false;
}

static inline void
hakios_scan_clock_mark(struct hakios_scan_clock *clock, uint16_t frequency, uint64_t now)
{
	unsigned use = HAKIOS_SCAN_CLOCK_MOST;

	if (frequency == 0) {
		return;
	}
	for (unsigned i = 0; i < HAKIOS_SCAN_CLOCK_MOST; i++) {
		if (clock->frequency[i] == frequency) {
			clock->at[i] = now;
			return;
		}
	}
	for (unsigned i = 0; i < HAKIOS_SCAN_CLOCK_MOST && use == HAKIOS_SCAN_CLOCK_MOST; i++) {
		if (clock->at[i] == 0) {
			use = i;
		}
	}
	if (use == HAKIOS_SCAN_CLOCK_MOST) {
		for (unsigned i = 0; i < HAKIOS_SCAN_CLOCK_MOST; i++) {
			if (use == HAKIOS_SCAN_CLOCK_MOST || clock->at[i] < clock->at[use]) {
				use = i;
			}
		}
	}
	clock->frequency[use] = frequency;
	clock->at[use] = now;
}

/* Note a scan that completed. A scan with no channel list covers the radio's whole list. */
static inline void
hakios_scan_clock_note(struct hakios_scan_clock *clock, const struct hakios_sta_scan *scan,
    const struct hakios_sta_channel *channels, unsigned channel_count, uint64_t now)
{
	if (scan->frequency_count == 0) {
		for (unsigned i = 0; i < channel_count; i++) {
			hakios_scan_clock_mark(clock, channels[i].frequency, now);
		}
		return;
	}
	for (unsigned i = 0; i < scan->frequency_count && i < 64; i++) {
		if (hakios_scan_channel_listed(channels, channel_count, scan->frequencies[i])) {
			hakios_scan_clock_mark(clock, scan->frequencies[i], now);
		}
	}
}

static inline bool
hakios_scan_clock_fresh(const struct hakios_scan_clock *clock, uint16_t frequency, uint64_t now, uint64_t fresh_for)
{
	for (unsigned i = 0; i < HAKIOS_SCAN_CLOCK_MOST; i++) {
		if (clock->frequency[i] == frequency) {
			return clock->at[i] != 0 && now - clock->at[i] <= fresh_for;
		}
	}
	return false;
}

/* Whether the cached scan coverage answers this request. Frequencies the radio does not
 * have cannot have been scanned and do not count either way; a request naming only those
 * is never answered from coverage. */
static inline bool
hakios_scan_clock_covers(const struct hakios_scan_clock *clock, const struct hakios_sta_scan *scan,
    const struct hakios_sta_channel *channels, unsigned channel_count, uint64_t now, uint64_t fresh_for)
{
	bool any = false;

	if (scan->frequency_count == 0) {
		for (unsigned i = 0; i < channel_count; i++) {
			if (channels[i].frequency == 0) {
				continue;
			}
			any = true;
			if (!hakios_scan_clock_fresh(clock, channels[i].frequency, now, fresh_for)) {
				return false;
			}
		}
		return any;
	}
	for (unsigned i = 0; i < scan->frequency_count && i < 64; i++) {
		if (!hakios_scan_channel_listed(channels, channel_count, scan->frequencies[i])) {
			continue;
		}
		any = true;
		if (!hakios_scan_clock_fresh(clock, scan->frequencies[i], now, fresh_for)) {
			return false;
		}
	}
	return any;
}

/* Whether the cache answers the scan. A directed scan is answered only when the name is
 * already present: broadcast scan results cannot prove that a hidden network is absent. */
static inline bool
hakios_scan_cache_satisfies(const struct hakios_scan_clock *clock, const struct hakios_sta_scan *scan,
    const struct hakios_sta_channel *channels, unsigned channel_count,
    const struct hakios_scan_cache_entry *entries, unsigned entry_count,
    uint64_t now, uint64_t fresh_for)
{
	if (!hakios_scan_clock_covers(clock, scan, channels, channel_count, now, fresh_for)) {
		return false;
	}
	if (scan->ssid_length == 0) {
		return true;
	}
	if (scan->ssid_length > sizeof(scan->ssid)) {
		return false;
	}
	for (unsigned i = 0; i < entry_count; i++) {
		if (entries[i].bss.ssid_length == scan->ssid_length &&
		    memcmp(entries[i].bss.ssid, scan->ssid, scan->ssid_length) == 0) {
			return true;
		}
	}
	return false;
}

/* Drop the cached results whose channels this scan covered; the scan's own results replace them. */
static inline unsigned
hakios_scan_cache_evict(struct hakios_scan_cache_entry *entries, unsigned count,
    const struct hakios_sta_scan *scan)
{
	unsigned kept = 0;

	for (unsigned i = 0; i < count; i++) {
		if (!hakios_scan_has_frequency(scan, entries[i].bss.frequency)) {
			if (kept != i) {
				entries[kept] = entries[i];
			}
			kept++;
		}
	}
	return kept;
}

/* Merge one result of the scan after the eviction above. The same access point heard on
 * another channel replaces its older self; with the cache full an entirely new result is
 * the one dropped. Returns the new count. */
static inline unsigned
hakios_scan_cache_merge_one(struct hakios_scan_cache_entry *entries, unsigned count, unsigned most,
    const struct hakios_sta_bss *bss, uint64_t now)
{
	unsigned kept = 0;

	for (unsigned i = 0; i < count; i++) {
		if (memcmp(entries[i].bss.bssid, bss->bssid, sizeof(bss->bssid)) != 0) {
			if (kept != i) {
				entries[kept] = entries[i];
			}
			kept++;
		}
	}
	if (kept >= most) {
		return kept;
	}
	entries[kept].bss = *bss;
	entries[kept].scanned_ns = now;
	return kept + 1;
}

/* The result's age as a reader should see it: the beacon's age when the scan ended, plus
 * the time since that scan. The result itself is not mutated for the passage of time. */
static inline uint32_t
hakios_scan_cache_age_ms(const struct hakios_scan_cache_entry *entry, uint64_t now)
{
	uint64_t age = entry->bss.age_ms;

	if (entry->scanned_ns != 0 && now > entry->scanned_ns) {
		age += (now - entry->scanned_ns) / 1000000ull;
	}
	return age > UINT32_MAX ? UINT32_MAX : (uint32_t)age;
}

#endif /* _SYS_HAKIOS_SCAN_CACHE_H_ */
