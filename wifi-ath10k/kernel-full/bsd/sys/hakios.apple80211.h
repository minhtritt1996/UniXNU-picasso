/*
 * Darwin-on-hakios: the Apple80211 records, as iOS has them.
 *
 * The request and answer layouts of SIOCGA80211/SIOCSA80211: the envelope a
 * caller fills (struct apple80211req), and the payloads the request types carry
 * -- the channel lists, the scan request and its results, the association
 * request, the link event.  bsd/dev/hakios.apple80211.c answers the requests
 * from these; nothing but C's own types here, so a host program can pin the
 * sizes and offsets against what iOS 16 reads and writes on the other side
 * (IO80211.framework of 16.5 was read out for them; scripts/tests keeps them
 * honest).
 */
#ifndef _SYS_HAKIOS_APPLE80211_H_
#define _SYS_HAKIOS_APPLE80211_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "hakios.sta.h"

#define SIOCSA80211             0x802869c8u     /* _IOW('i', 200, struct apple80211req) */
#define SIOCGA80211             0xc02869c9u     /* _IOWR('i', 201, struct apple80211req) */

struct apple80211req {
	char req_if_name[16];
	int32_t req_type;
	int32_t req_val;
	uint32_t req_len;
	uintptr_t req_data __attribute__((aligned(8)));
};

#define CHANNEL_20MHZ           0x2u
#define CHANNEL_2GHZ            0x8u
#define CHANNEL_5GHZ            0x10u
#define CHANNEL_ACTIVE          0x80u           /* the radio may send there */
#define CHANNEL_DFS             0x100u

struct apple80211_channel {
	uint32_t version, channel, flags;
};

/* SUPPORTED_CHANNELS (27) and HW_SUPPORTED_CHANNELS (254): 4824 bytes */
struct apple80211_channels {
	uint32_t version, count;
	struct apple80211_channel channels[401];
	uint32_t unused;
};

/* CHANNELS_INFO (207): 10016 bytes; of each channel a byte in each of several rows, and a word of flags */
struct apple80211_channels_info {
	uint8_t unknown_0[12];
	uint16_t count;
	uint8_t unknown_1[800];
	uint8_t number[400], indoor[400], dfs[400], passive[400], wide_40[400], wide_80[400];
	uint8_t unknown_2[1602];
	uint32_t flags[400];
	uint8_t unknown_3[3600];
} __attribute__((packed));

/* SCAN_REQ (10): 5456 bytes */
struct apple80211_scan_request {
	uint32_t version, bss_type;
	uint8_t bssid[6], unused_0[2];
	uint32_t ssid_length;
	uint8_t ssid[32];
	uint32_t scan_type;                     /* 1: asking, 2: listening only */
	uint32_t phy_mode;
	uint16_t dwell_ms, unused_1;
	uint32_t rest_ms;
	uint32_t channel_count;
	struct apple80211_channel channels[400];
	uint64_t flags;
	uint32_t unused_2;
	uint32_t name_count;                    /* networks asked for by name, each in 56 bytes */
	uint8_t names[10][56];
	uint32_t short_ssid, unused_3;
};

/* SCAN_RESULT (11) and CURRENT_NETWORK (103): 1164 bytes */
struct apple80211_scan_result {
	uint32_t version;
	struct apple80211_channel channel;
	uint16_t noise_known;
	int16_t noise, snr, rssi;
	uint16_t beacon_interval, capability;
	uint8_t bssid[6];
	uint8_t rate_count, unused_0;
	uint32_t rates[15];                     /* Mbit/s */
	uint8_t ssid_length, ssid[32], unused_1[3];
	uint32_t age_ms;
	uint8_t flags, unused_2;
	uint16_t elements_length;               /* comes in as the room there is */
	uint8_t elements[1024];
};

/* ASSOCIATE (20): 592 bytes; of what follows the key the private address is used (0x1fc) */
struct apple80211_assoc {
	uint32_t version;
	uint16_t mode, auth_lower, auth_upper, unused_0;
	uint32_t ssid_length;
	uint8_t ssid[32];
	uint8_t bssid[6], unused_1[2];
	uint32_t key_version, key_length, key_cipher;   /* cipher 10: a passphrase as typed; 6: the key (from 64 hex digits) */
	uint16_t key_flags, key_index;
	uint8_t key[64];
	uint8_t rest[0x1fc - 0x88];             /* the RSN element wifid built (0xcc), the colocated networks' scope, flags */
	uint8_t private_address[6];             /* iOS's private Wi-Fi address for the network, or zeros */
	uint8_t rest2[0x250 - 0x202];
};

#define CIPHER_PMK              6
#define CIPHER_PASSPHRASE       10
#define AUTH_WPA3_SAE           0x1000u

/* RSSI_BOUNDS (106): the range of signal strengths, in dBm, the status bar and the join
 * logic judge a network by; without it wifid keeps the threshold at 0 and calls every
 * network "Below minimum RSSI threshold". */
struct apple80211_rssi_bounds {
	uint32_t version, min, max, threshold;
};

/* PHY_MODE (14): the PHY modes the card does, as a vector, and the one in use */
struct apple80211_phymode_data {
	uint32_t version, phy_mode, active_phy_mode;
};

/* PROTMODE (6): the protection in use (CTS-to-self, RTS-CTS), not the network's cipher */
struct apple80211_protmode_data {
	uint32_t version, protmode, threshold;  /* threshold: bytes */
};

/* NOISE (17): the noise floor, the same shape as RSSI's */
struct apple80211_noise_data {
	uint32_t version, num_radios, noise_unit;
	int32_t noise[4], aggregate_noise;
	int32_t noise_ext[4], aggregate_noise_ext;
};

/* the link event's data (at least 32 bytes, or the framework drops the event) */
struct apple80211_link_changed {
	uint8_t down, unused_0[3];
	int32_t rssi;
	uint16_t snr, noise;
	uint8_t unused_1[4];
	uint8_t involuntary, unused_2[3];
	uint32_t reason, subreason;
	uint8_t unused_3[4];
};

_Static_assert(sizeof(struct apple80211_rssi_bounds) == 16, "the RSSI bounds as iOS 16.5 has them");
_Static_assert(sizeof(struct apple80211req) == 40 && offsetof(struct apple80211req, req_data) == 0x20,
    "the request envelope as iOS 16.5 has it");
_Static_assert(sizeof(struct apple80211_assoc) == 592 && offsetof(struct apple80211_assoc, key) == 0x48 &&
    offsetof(struct apple80211_assoc, private_address) == 0x1fc,
    "the association request as iOS 16.5 has it");
_Static_assert(sizeof(struct apple80211_phymode_data) == 12 && sizeof(struct apple80211_protmode_data) == 12 &&
    sizeof(struct apple80211_noise_data) == 52, "the PHY mode, protection and noise answers as iOS 16.5 has them");
_Static_assert(sizeof(struct apple80211_link_changed) == 32 && offsetof(struct apple80211_link_changed, reason) == 0x14,
    "the link event as iOS 16.5 reads it");
_Static_assert(sizeof(struct apple80211_channels) == 4824, "the channel list as iOS 16.5 has it");
_Static_assert(sizeof(struct apple80211_channels_info) == 10016 && offsetof(struct apple80211_channels_info, number) == 0x32e &&
    offsetof(struct apple80211_channels_info, flags) == 0x12d0, "the channels' description as iOS 16.5 has it");
_Static_assert(sizeof(struct apple80211_scan_request) == 5456 && offsetof(struct apple80211_scan_request, channels) == 0x48 &&
    offsetof(struct apple80211_scan_request, flags) == 0x1308 && offsetof(struct apple80211_scan_request, names) == 0x1318,
    "the scan request as iOS 16.5 has it");
_Static_assert(sizeof(struct apple80211_scan_result) == 1164 && offsetof(struct apple80211_scan_result, ssid_length) == 0x60 &&
    offsetof(struct apple80211_scan_result, age_ms) == 0x84 && offsetof(struct apple80211_scan_result, elements) == 0x8c,
    "a scan's result as iOS 16.5 has it");

/* The channel arithmetic the shim does: a radio frequency in MHz to the number Apple80211
 * calls it, and back, with the flags that say which band and whether the radio may send. */
static inline unsigned
apple80211_channel_number(unsigned frequency)
{
	return frequency == 2484 ? 14 : frequency < 4000 ? (frequency - 2407) / 5 : (frequency - 5000) / 5;
}

static inline unsigned
apple80211_channel_frequency(const struct apple80211_channel *channel)
{
	bool low = channel->flags & CHANNEL_2GHZ ? true : channel->flags & CHANNEL_5GHZ ? false : channel->channel <= 14;

	if (channel->channel == 0 || channel->channel > 196 || (channel->flags & 0x2000)) {     /* (0x2000: 6 GHz) */
		return 0;
	}
	return low ? (channel->channel == 14 ? 2484 : 2407 + 5 * channel->channel) : 5000 + 5 * channel->channel;
}

static inline void
apple80211_channel_fill(struct apple80211_channel *channel, unsigned frequency, unsigned flags)
{
	channel->version = 1;
	channel->channel = apple80211_channel_number(frequency);
	channel->flags = CHANNEL_20MHZ | (frequency < 4000 ? CHANNEL_2GHZ : CHANNEL_5GHZ) | (flags & HAKIOS_STA_CHANNEL_PASSIVE ?
	    0 : CHANNEL_ACTIVE) | (flags & HAKIOS_STA_CHANNEL_RADAR ? CHANNEL_DFS : 0);
}

/* As many of a network's information elements, whole, as there is room for: the length written.
 * Never none of them when some fit -- the framework reads the network's protection out of them
 * and builds no join without the RSN element. */
static inline unsigned
apple80211_elements_fit(const uint8_t *in, unsigned length, uint8_t *out, unsigned room)
{
	unsigned written = 0;

	for (unsigned at = 0; at + 2 <= length && at + 2 + in[at + 1] <= length && written + 2 + in[at + 1] <= room;
	    at += 2 + in[at + 1]) {
		memcpy(out + written, in + at, 2 + in[at + 1]);
		written += 2 + in[at + 1];
	}
	return written;
}

#endif /* _SYS_HAKIOS_APPLE80211_H_ */
