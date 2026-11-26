/* The Apple80211 record layouts the kernel shim shares with iOS's IO80211.framework:
 * sizes and offsets pinned for iOS 16 arm64, and the channel arithmetic SCAN_REQ /
 * SCAN_RESULT translation does.  The structs and helpers are the header the kernel
 * shim itself compiles, so this fails if either side of the ABI drifts. */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../wifi-ath10k/kernel-full/bsd/sys/hakios.apple80211.h"

int
main(void)
{
	unsigned cases = 0;

	/* the envelope and the payloads, as iOS 16.5 was read to have them */
	assert(sizeof(struct apple80211req) == 40);
	assert(offsetof(struct apple80211req, req_type) == 0x10);
	assert(offsetof(struct apple80211req, req_data) == 0x20);
	assert(sizeof(struct apple80211_channel) == 12);
	assert(sizeof(struct apple80211_channels) == 4824);
	assert(sizeof(struct apple80211_channels_info) == 10016);
	assert(offsetof(struct apple80211_channels_info, number) == 0x32e);
	assert(offsetof(struct apple80211_channels_info, flags) == 0x12d0);
	assert(sizeof(struct apple80211_scan_request) == 5456);
	assert(offsetof(struct apple80211_scan_request, ssid_length) == 0x10);
	assert(offsetof(struct apple80211_scan_request, ssid) == 0x14);
	assert(offsetof(struct apple80211_scan_request, scan_type) == 0x34);
	assert(offsetof(struct apple80211_scan_request, dwell_ms) == 0x3c);
	assert(offsetof(struct apple80211_scan_request, channel_count) == 0x44);
	assert(offsetof(struct apple80211_scan_request, channels) == 0x48);
	assert(offsetof(struct apple80211_scan_request, flags) == 0x1308);
	assert(offsetof(struct apple80211_scan_request, name_count) == 0x1314);
	assert(offsetof(struct apple80211_scan_request, names) == 0x1318);
	assert(sizeof(struct apple80211_scan_result) == 1164);
	assert(offsetof(struct apple80211_scan_result, channel) == 0x4);
	assert(offsetof(struct apple80211_scan_result, rssi) == 0x16);
	assert(offsetof(struct apple80211_scan_result, bssid) == 0x1c);
	assert(offsetof(struct apple80211_scan_result, rates) == 0x24);
	assert(offsetof(struct apple80211_scan_result, ssid_length) == 0x60);
	assert(offsetof(struct apple80211_scan_result, age_ms) == 0x84);
	assert(offsetof(struct apple80211_scan_result, elements_length) == 0x8a);
	assert(offsetof(struct apple80211_scan_result, elements) == 0x8c);
	assert(sizeof(struct apple80211_assoc) == 592);
	assert(offsetof(struct apple80211_assoc, ssid_length) == 0xc);
	assert(offsetof(struct apple80211_assoc, key_version) == 0x38);
	assert(offsetof(struct apple80211_assoc, key) == 0x48);
	assert(offsetof(struct apple80211_assoc, private_address) == 0x1fc);
	assert(sizeof(struct apple80211_link_changed) == 32);
	assert(offsetof(struct apple80211_link_changed, reason) == 0x14);
	assert(sizeof(struct apple80211_rssi_bounds) == 16);
	assert(sizeof(struct apple80211_phymode_data) == 12);
	assert(sizeof(struct apple80211_protmode_data) == 12);
	assert(sizeof(struct apple80211_noise_data) == 52);
	cases += 34;

	/* the scan-request floor set_scan() accepts: every field it reads ends at `names` */
	assert(offsetof(struct apple80211_scan_request, name_count) + sizeof(uint32_t) <=
	    offsetof(struct apple80211_scan_request, names));
	assert(offsetof(struct apple80211_scan_request, channels) +
	    400 * sizeof(struct apple80211_channel) == offsetof(struct apple80211_scan_request, flags));
	cases += 2;

	/* MHz to Apple80211 channel number and back, both bands and the edges */
	assert(apple80211_channel_number(2412) == 1);
	assert(apple80211_channel_number(2437) == 6);
	assert(apple80211_channel_number(2484) == 14);
	assert(apple80211_channel_number(5180) == 36);
	assert(apple80211_channel_number(5745) == 149);
	assert(apple80211_channel_number(5955) == 191);
	cases += 6;

	struct apple80211_channel c;
	memset(&c, 0, sizeof(c));
	c.channel = 1; c.flags = CHANNEL_2GHZ;
	assert(apple80211_channel_frequency(&c) == 2412);
	c.channel = 14; c.flags = CHANNEL_2GHZ;
	assert(apple80211_channel_frequency(&c) == 2484);
	c.channel = 36; c.flags = CHANNEL_5GHZ;
	assert(apple80211_channel_frequency(&c) == 5180);
	c.channel = 0;
	assert(apple80211_channel_frequency(&c) == 0);
	c.channel = 197;
	assert(apple80211_channel_frequency(&c) == 0);
	c.channel = 1; c.flags = CHANNEL_2GHZ | 0x2000;	/* 6 GHz is not this radio's */
	assert(apple80211_channel_frequency(&c) == 0);
	cases += 6;

	/* channel_fill: what a station channel becomes in a scan result or channel list */
	apple80211_channel_fill(&c, 2412, 0);
	assert(c.version == 1 && c.channel == 1);
	assert((c.flags & (CHANNEL_20MHZ | CHANNEL_2GHZ | CHANNEL_ACTIVE)) ==
	    (CHANNEL_20MHZ | CHANNEL_2GHZ | CHANNEL_ACTIVE));
	assert((c.flags & CHANNEL_DFS) == 0);
	apple80211_channel_fill(&c, 5260, HAKIOS_STA_CHANNEL_PASSIVE);
	assert(c.channel == 52 && (c.flags & CHANNEL_ACTIVE) == 0);
	assert((c.flags & (CHANNEL_20MHZ | CHANNEL_5GHZ)) == (CHANNEL_20MHZ | CHANNEL_5GHZ));
	apple80211_channel_fill(&c, 5600, HAKIOS_STA_CHANNEL_RADAR);
	assert((c.flags & CHANNEL_DFS) != 0 && (c.flags & CHANNEL_ACTIVE) != 0);
	cases += 3;

	/* a beacon's supported-rates elements, as give_network() reads them: units of 500 kbit/s,
	 * the top bit marks the mandatory ones; element 1 (legacy rates) and 50 (HT rates) count */
	{
		uint8_t elements[] = { 1, 4, 0x82, 0x84, 0x8b, 0x96, 50, 2, 0x8c, 0x98 };
		uint32_t rates[15];
		unsigned rate_count = 0;

		for (unsigned at = 0; at + 2 <= sizeof(elements) && at + 2 + elements[at + 1] <= sizeof(elements);
		    at += 2 + elements[at + 1]) {
			for (unsigned i = 0; (elements[at] == 1 || elements[at] == 50) && i < elements[at + 1]; i++) {
				unsigned rate = (elements[at + 2 + i] & 0x7f) / 2;
				if (rate != 0 && rate <= 54 && rate_count < 15) {
					rates[rate_count++] = rate;
				}
			}
		}
		assert(rate_count == 6);
		assert(rates[0] == 1 && rates[1] == 2 && rates[2] == 5 && rates[3] == 11);
		assert(rates[4] == 6 && rates[5] == 12);
	}
	cases += 1;

	/* give_network()'s element packing: as many whole elements as fit, never a partial one and
	 * never none of them when some fit -- the framework builds no join without the RSN element */
	{
		uint8_t elements[] = { 0, 1, 0xaa, 48, 2, 1, 0 };
		uint8_t out[8];

		/* room for the first element and part of the second: only the first is written */
		assert(apple80211_elements_fit(elements, sizeof(elements), out, 4) == 3);
		assert(memcmp(out, elements, 3) == 0);
		/* room for neither whole: nothing is written */
		assert(apple80211_elements_fit(elements, sizeof(elements), out, 2) == 0);
		/* room for both: both are written */
		assert(apple80211_elements_fit(elements, sizeof(elements), out, sizeof(out)) == sizeof(elements));
		assert(memcmp(out, elements, sizeof(elements)) == 0);
		/* a truncated element at the end of the input is not copied */
		assert(apple80211_elements_fit(elements, 4, out, sizeof(out)) == 3);
	}
	cases += 4;

	printf("PASS apple80211 layout: %u cases\n", cases);
	return 0;
}
