#ifndef LX_STATION_GATE_H
#define LX_STATION_GATE_H

/* One station worker tears down; frame callbacks and state readers may run on other threads. */
struct lx_station_gate {
	unsigned users;
	bool closing;
};

static inline bool
station_use(struct lx_station_gate *gate)
{
	bool available;

	lx_os_lock();
	available = !gate->closing;
	if (available) {
		gate->users++;
	}
	lx_os_unlock();
	return available;
}

static inline void
station_done(struct lx_station_gate *gate)
{
	lx_os_lock();
	if (--gate->users == 0 && gate->closing) {
		lx_os_wakeup(&gate->users);
	}
	lx_os_unlock();
}

static inline void
station_close(struct lx_station_gate *gate)
{
	lx_os_lock();
	gate->closing = true;
	while (gate->users != 0) {
		lx_os_sleep(&gate->users, 0);
	}
	lx_os_unlock();
}

static inline void
station_open(struct lx_station_gate *gate)
{
	lx_os_lock();
	gate->closing = false;
	lx_os_unlock();
}

#endif
