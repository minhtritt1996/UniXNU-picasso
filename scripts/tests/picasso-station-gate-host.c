#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t drained = PTHREAD_COND_INITIALIZER;
static pthread_cond_t waiting = PTHREAD_COND_INITIALIZER;
static unsigned sleep_count;

static void lx_os_lock(void) { pthread_mutex_lock(&lock); }
static void lx_os_unlock(void) { pthread_mutex_unlock(&lock); }
static void lx_os_wakeup(const void *event)
{
	(void)event;
	pthread_cond_signal(&drained);
}
static void lx_os_sleep(const void *event, unsigned long long ns)
{
	(void)event;
	assert(ns == 0);
	sleep_count++;
	pthread_cond_signal(&waiting);
	pthread_cond_wait(&drained, &lock);
}

#include "../../wifi-ath10k/wifi/lx/src/lx_station_gate.h"

static void *close_station(void *arg)
{
	station_close(arg);
	return NULL;
}

int main(void)
{
	struct lx_station_gate gate = { 0 };
	pthread_t worker;

	assert(station_use(&gate) && station_use(&gate));
	assert(pthread_create(&worker, NULL, close_station, &gate) == 0);
	lx_os_lock();
	while (sleep_count == 0) {
		pthread_cond_wait(&waiting, &lock);
	}
	/* A wake before both callers finish must not release the station. */
	pthread_cond_signal(&drained);
	while (sleep_count < 2) {
		pthread_cond_wait(&waiting, &lock);
	}
	lx_os_unlock();
	assert(!station_use(&gate));
	station_done(&gate);
	assert(!station_use(&gate));
	station_done(&gate);
	assert(pthread_join(worker, NULL) == 0);
	assert(!station_use(&gate));
	station_open(&gate);
	assert(station_use(&gate));
	station_done(&gate);
	station_close(&gate);
	return 0;
}
