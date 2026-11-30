/*
 * Darwin-on-hakios: what stands between the two sides of the station boundary
 * (sys/hakios.sta.h).
 *
 * Whoever wants a network asks from wherever it happens to be: an ioctl of wifid's, the thread
 * that brings the radio up. The station side wants to be called by one thread, one call at a
 * time, and a scan or a join takes seconds. So what is asked for is noted here and done by a
 * thread of this file's; the asker returns at once and hears the outcome as an event. One
 * request of each kind can wait: a second scan asked for while the first has not begun
 * replaces it, as does a second join.
 *
 * What the last scan heard is kept here, so that it can be read without entering the station
 * side, and so is the list of channels.
 *
 * The network the kernel was given in a file is a standing request: joined at the start, and
 * again whenever the radio is turned back on (Settings' switch), until somebody asks for
 * another network -- as iOS itself rejoins the networks it knows. If that other network cannot
 * be joined (a wrong passphrase), the standing one is joined again.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <sys/errno.h>
#include <sys/hakios.input.h>
#include <sys/hakios.scan_cache.h>
#include <sys/hakios.sta.h>
#include <sys/systm.h>

extern void thread_set_thread_name(thread_t thread, const char *name);

#define HEARD_MOST      128
#define CHANNELS_MOST   96
#define REJOIN_MOST     20          /* involuntary losses answered before the standing network is left alone */
#define SCAN_CACHE_FRESH_NS (60ull * NSEC_PER_SEC)  /* keep UI scans off the radio; wifid asks overlapping scans continuously */
#define SCAN_CACHE_EVENT_MS 10                      /* long enough for the scan ioctl to return first */

static uint64_t
sta_nanoseconds(void)
{
	uint64_t nanoseconds = 0;

	absolutetime_to_nanoseconds(mach_absolute_time(), &nanoseconds);
	return nanoseconds;
}

static void scan_done_cached(thread_call_param_t, thread_call_param_t);
static thread_call_t scan_done_call;

static void
scan_done_cached(__unused thread_call_param_t parameter0, __unused thread_call_param_t parameter1)
{
	hakios_apple80211_event(HAKIOS_STA_SCAN_DONE, 0);
}

/* A scan answered from the cache is still asynchronous: iOS may connect the event to the
 * request only after the ioctl has returned, so the event is posted a few milliseconds later. */
static void
scan_done_soon(void)
{
	uint64_t deadline;

	if (scan_done_call == NULL) {
		hakios_apple80211_event(HAKIOS_STA_SCAN_DONE, 0);
		return;
	}
	clock_interval_to_deadline(SCAN_CACHE_EVENT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(scan_done_call, deadline);
}

static LCK_GRP_DECLARE(sta_lock_group, "hakios-sta");
static LCK_MTX_DECLARE(sta_lock, &sta_lock_group);

static const struct hakios_sta_ops *sta_ops;   /* the station side, while there is one */
static bool sta_thread_made;
static bool sta_calls;                          /* the thread is in a call of the station side's */
static unsigned sta_reads;                      /* ... and so many others are in its state() */
static bool sta_on;                             /* the radio's power, as last asked for */
static int sta_ps_mode = 1;                     /* default: APPLE80211_POWERSAVE_MODE_80211 (Fast Dynamic PS) */

/* what has been asked for and not begun */
static bool asked_power, asked_power_on, asked_scan, asked_join, asked_leave, asked_ps;
static int asked_ps_mode = 1;
static struct hakios_sta_scan asked_scan_what;
static struct hakios_sta_join asked_join_what;
static struct hakios_sta_join standing;        /* the network joined whenever the radio comes on (ssid_length 0: none) */
static struct hakios_sta_join fallback;        /* ... as it was before a join that has not come through yet */
static unsigned rejoin_tries;                  /* losses answered by joining the standing network again, since the last word from outside */

static struct hakios_scan_cache_entry *heard;  /* by the scans that came to an end, merged by channel */
static unsigned heard_count;
static struct hakios_scan_clock scanned;       /* when each channel's part of that cache was heard */
static struct hakios_sta_channel channels[CHANNELS_MOST];
static unsigned channel_count;

static void
heard_one(const struct hakios_sta_bss *bss, void *context)
{
	uint64_t completed = *(uint64_t *)context;

	lck_mtx_lock(&sta_lock);
	heard_count = hakios_scan_cache_merge_one(heard, heard_count, HEARD_MOST, bss, completed);
	lck_mtx_unlock(&sta_lock);
}

static void
sta_runs(__unused void *parameter, __unused wait_result_t result)
{
	static struct hakios_sta_scan scan;
	static struct hakios_sta_join join;

	for (;;) {
		const struct hakios_sta_ops *ops;
		bool power = false, power_on = false, leave = false, do_join = false, do_scan = false, do_ps = false;
		int error = 0, ps_mode = 1;

		lck_mtx_lock(&sta_lock);
		while (sta_ops == NULL || !(asked_power || asked_leave || asked_join || asked_scan || asked_ps)) {
			lck_mtx_sleep(&sta_lock, LCK_SLEEP_DEFAULT, (event_t)&sta_ops, THREAD_UNINT);
		}
		ops = sta_ops;
		/* one thing at a time, in the order that makes sense when several wait */
		if (asked_power) {
			power = true;
			power_on = asked_power_on;
			asked_power = false;
		} else if (asked_leave) {
			leave = true;
			asked_leave = false;
		} else if (asked_join) {
			do_join = true;
			join = asked_join_what;
			bzero(&asked_join_what, sizeof(asked_join_what));
			asked_join = false;
		} else if (asked_ps) {
			do_ps = true;
			ps_mode = asked_ps_mode;
			asked_ps = false;
		} else {
			do_scan = true;
			scan = asked_scan_what;
			asked_scan = false;
		}
		sta_calls = true;
		lck_mtx_unlock(&sta_lock);

		if (power) {
			struct hakios_sta_state *state = kalloc_data(sizeof(*state), Z_WAITOK | Z_ZERO);
			bool was_joined = false;

			if (state != NULL) {
				ops->state(state);
				was_joined = state->phase == HAKIOS_STA_JOINED;
				kfree_data(state, sizeof(*state));
			}
			error = ops->power(power_on);
			if (!power_on && was_joined) {
				hakios_apple80211_event(HAKIOS_STA_LINK, 0);
			}
			hakios_apple80211_event(HAKIOS_STA_POWER, error == 0 ? power_on : !power_on);
			lck_mtx_lock(&sta_lock);
			if (error == 0 && power_on && standing.ssid_length != 0 && !asked_join) {
				asked_join_what = standing;
				asked_join = true;
			}
			lck_mtx_unlock(&sta_lock);
		} else if (leave) {
			ops->leave();
			hakios_apple80211_event(HAKIOS_STA_LINK, 0);
		} else if (do_join) {
			error = ops->join(&join);
			bzero(&join, sizeof(join));
			hakios_apple80211_event(HAKIOS_STA_JOIN_DONE, error);
			if (error == 0) {
				if (ops->powersave != NULL) {
					(void)ops->powersave(sta_ps_mode);
				}
				hakios_apple80211_event(HAKIOS_STA_LINK, 1);
			}
			/* a join that did not come through (a wrong passphrase) leaves things as they were: the standing network again */
			lck_mtx_lock(&sta_lock);
			if (error != 0 && fallback.ssid_length != 0 && !asked_join && !asked_leave && !asked_power) {
				standing = asked_join_what = fallback;
				asked_join = true;
			}
			bzero(&fallback, sizeof(fallback));
			lck_mtx_unlock(&sta_lock);
		} else if (do_ps) {
			if (ops->powersave != NULL) {
				(void)ops->powersave(ps_mode);
			}
		} else if (do_scan) {
			uint64_t now = sta_nanoseconds(), completed;
			bool cached;

			/* The scan may have been queued behind another one whose results already answer it
			 * (wifid asks overlapping 2.4 GHz, 5 GHz, all-channel and auto-join scans in a row). */
			lck_mtx_lock(&sta_lock);
			cached = hakios_scan_cache_satisfies(&scanned, &scan, channels, channel_count, heard, heard_count, now,
			    SCAN_CACHE_FRESH_NS);
			lck_mtx_unlock(&sta_lock);
			if (cached) {
				hakios_apple80211_event(HAKIOS_STA_SCAN_DONE, 0);
			} else {
				error = ops->scan(&scan);
				if (error == 0) {
					completed = sta_nanoseconds();
					lck_mtx_lock(&sta_lock);
					heard_count = hakios_scan_cache_evict(heard, heard_count, &scan);
					lck_mtx_unlock(&sta_lock);
					ops->heard(heard_one, &completed);
					lck_mtx_lock(&sta_lock);
					hakios_scan_clock_note(&scanned, &scan, channels, channel_count, completed);
					lck_mtx_unlock(&sta_lock);
				}
				hakios_apple80211_event(HAKIOS_STA_SCAN_DONE, error);
			}
		}

		lck_mtx_lock(&sta_lock);
		sta_calls = false;
		lck_mtx_unlock(&sta_lock);
		thread_wakeup((event_t)&sta_calls);
	}
}

/* ---- the station side ---------------------------------------------------------------------------------- */

void
hakios_sta_attach(const struct hakios_sta_ops *ops)
{
	thread_t thread;

	if (ops == NULL) {
		lck_mtx_lock(&sta_lock);
		sta_ops = NULL;
		asked_power = asked_scan = asked_join = asked_leave = asked_ps = false;
		while (sta_calls || sta_reads != 0) {
			lck_mtx_sleep(&sta_lock, LCK_SLEEP_DEFAULT, (event_t)&sta_calls, THREAD_UNINT);
		}
		heard_count = channel_count = 0;
		bzero(&scanned, sizeof(scanned));
		lck_mtx_unlock(&sta_lock);
		if (scan_done_call != NULL) {
			thread_call_cancel(scan_done_call);
		}
		return;
	}
	if (heard == NULL) {
		heard = kalloc_data(HEARD_MOST * sizeof(*heard), Z_WAITOK | Z_ZERO);
	}
	if (heard == NULL) {
		hakios_wifi_tell("wifi: no memory for what a scan hears: nobody can ask the radio for a network\n");
		return;
	}
	if (scan_done_call == NULL) {
		scan_done_call = thread_call_allocate(scan_done_cached, NULL);
	}
	if (!sta_thread_made) {
		if (kernel_thread_start(sta_runs, NULL, &thread) != KERN_SUCCESS) {
			hakios_wifi_tell("wifi: no thread for the station: nobody can ask the radio for a network\n");
			return;
		}
		thread_set_thread_name(thread, "wifi-station");
		thread_deallocate(thread);
		sta_thread_made = true;
	}
	channel_count = ops->channels(channels, CHANNELS_MOST);
	lck_mtx_lock(&sta_lock);
	sta_ops = ops;
	sta_on = true;
	rejoin_tries = 0;
	lck_mtx_unlock(&sta_lock);
	thread_wakeup((event_t)&sta_ops);
	hakios_apple80211_event(HAKIOS_STA_POWER, 1);
}

void
hakios_sta_lost(int error)
{
	hakios_apple80211_event(HAKIOS_STA_LINK, error != 0 ? error : ECONNRESET);
	/* An access point can show us the door (a deauthentication, a disassociation) while
	 * everything here still wants the network: the link then stayed down until the next
	 * power cycle, which is not what iOS does. The standing network is joined again -- as
	 * it is when the radio is turned back on -- bounded so that a network which keeps
	 * turning us away does not spin the radio for ever; a word from outside (a join, a
	 * scan, the power, a leave) starts the count over. */
	if (error != 0) {
		bool rejoin = false;

		lck_mtx_lock(&sta_lock);
		if (sta_on && standing.ssid_length != 0 && !asked_leave && !asked_power &&
		    !asked_join && rejoin_tries < REJOIN_MOST) {
			asked_join_what = standing;
			asked_join = true;
			rejoin_tries++;
			rejoin = true;
		}
		lck_mtx_unlock(&sta_lock);
		if (rejoin) {
			thread_wakeup((event_t)&sta_ops);
		}
	}
}

/* ---- who wants a network ------------------------------------------------------------------------------- */

bool
hakios_sta_present(void)
{
	return sta_ops != NULL;
}

bool
hakios_sta_powered(void)
{
	return sta_ops != NULL && sta_on;
}

bool
hakios_sta_busy(void)
{
	bool busy;

	lck_mtx_lock(&sta_lock);
	busy = sta_ops != NULL && (sta_calls || asked_power || asked_leave || asked_join || asked_scan);
	lck_mtx_unlock(&sta_lock);
	return busy;
}

int
hakios_sta_ask_power(bool on)
{
	lck_mtx_lock(&sta_lock);
	if (sta_ops == NULL) {
		lck_mtx_unlock(&sta_lock);
		return ENXIO;
	}
	sta_on = on;
	asked_power = true;
	asked_power_on = on;
	if (!on) {
		asked_scan = asked_join = asked_leave = false;
	} else {
		rejoin_tries = 0;
	}
	lck_mtx_unlock(&sta_lock);
	thread_wakeup((event_t)&sta_ops);
	return 0;
}

int
hakios_sta_ask_powersave(int mode)
{
	if (mode < 0 || mode > 4) {
		return EINVAL;
	}
	lck_mtx_lock(&sta_lock);
	sta_ps_mode = mode;
	asked_ps_mode = mode;
	if (sta_ops != NULL) {
		asked_ps = true;
	}
	lck_mtx_unlock(&sta_lock);
	if (sta_ops != NULL) {
		thread_wakeup((event_t)&sta_ops);
	}
	return 0;
}

int
hakios_sta_powersave_mode(void)
{
	int mode;

	lck_mtx_lock(&sta_lock);
	mode = sta_ps_mode;
	lck_mtx_unlock(&sta_lock);
	return mode;
}

int
hakios_sta_ask_scan(const struct hakios_sta_scan *what)
{
	uint64_t now = sta_nanoseconds();
	bool cached = false;

	lck_mtx_lock(&sta_lock);
	if (sta_ops == NULL || !sta_on) {
		lck_mtx_unlock(&sta_lock);
		return sta_ops == NULL ? ENXIO : ENETDOWN;
	}
	cached = hakios_scan_cache_satisfies(&scanned, what, channels, channel_count, heard, heard_count, now,
	    SCAN_CACHE_FRESH_NS);
	if (!cached) {
		asked_scan_what = *what;
		asked_scan = true;
	}
	lck_mtx_unlock(&sta_lock);
	if (cached) {
		scan_done_soon();
	} else {
		thread_wakeup((event_t)&sta_ops);
	}
	return 0;
}

int
hakios_sta_ask_join_standing(const struct hakios_sta_join *what)
{
	int error = hakios_sta_ask_join(what);

	lck_mtx_lock(&sta_lock);
	if (error == 0) {
		standing = *what;
	}
	lck_mtx_unlock(&sta_lock);
	return error;
}

int
hakios_sta_ask_join(const struct hakios_sta_join *what)
{
	lck_mtx_lock(&sta_lock);
	if (sta_ops == NULL || !sta_on) {
		lck_mtx_unlock(&sta_lock);
		return sta_ops == NULL ? ENXIO : ENETDOWN;
	}
	if (standing.ssid_length != 0) {
		fallback = standing;
	}
	bzero(&standing, sizeof(standing));     /* (whoever asks for a network now has the say) */
	asked_join_what = *what;
	asked_join = true;
	asked_leave = false;
	rejoin_tries = 0;
	lck_mtx_unlock(&sta_lock);
	thread_wakeup((event_t)&sta_ops);
	return 0;
}

int
hakios_sta_ask_leave(void)
{
	lck_mtx_lock(&sta_lock);
	if (sta_ops == NULL) {
		lck_mtx_unlock(&sta_lock);
		return ENXIO;
	}
	asked_leave = true;
	asked_join = false;
	bzero(&asked_join_what, sizeof(asked_join_what));
	bzero(&fallback, sizeof(fallback));
	rejoin_tries = 0;
	lck_mtx_unlock(&sta_lock);
	thread_wakeup((event_t)&sta_ops);
	return 0;
}

bool
hakios_sta_heard(unsigned index, struct hakios_sta_bss *bss)
{
	uint64_t now = sta_nanoseconds();
	bool there;

	lck_mtx_lock(&sta_lock);
	if ((there = index < heard_count)) {
		*bss = heard[index].bss;
		bss->age_ms = hakios_scan_cache_age_ms(&heard[index], now);
	}
	lck_mtx_unlock(&sta_lock);
	return there;
}

void
hakios_sta_state(struct hakios_sta_state *state)
{
	const struct hakios_sta_ops *ops;

	bzero(state, sizeof(*state));
	lck_mtx_lock(&sta_lock);
	if ((ops = sta_ops) != NULL) {
		sta_reads++;
	}
	lck_mtx_unlock(&sta_lock);
	if (ops != NULL) {
		ops->state(state);
		lck_mtx_lock(&sta_lock);
		sta_reads--;
		lck_mtx_unlock(&sta_lock);
		thread_wakeup((event_t)&sta_calls);
	}
}

unsigned
hakios_sta_channels(struct hakios_sta_channel *out, unsigned most)
{
	unsigned count;

	lck_mtx_lock(&sta_lock);
	count = channel_count < most ? channel_count : most;
	memcpy(out, channels, count * sizeof(*out));
	lck_mtx_unlock(&sta_lock);
	return count;
}

bool
hakios_sta_address(uint8_t *address)
{
	const struct hakios_sta_ops *ops = sta_ops;

	if (ops != NULL) {
		memcpy(address, ops->address, 6);
	}
	return ops != NULL;
}
