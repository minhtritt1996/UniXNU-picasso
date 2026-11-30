#pragma once
#include <time.h>
/*
 * iOS 16 backboardd's Seatbelt sandbox denies SYS_thread_selfusage (482) with SIGKILL,
 * which is invoked by clock_gettime(CLOCK_THREAD_CPUTIME_ID, ...). Redirect to
 * CLOCK_MONOTONIC for compiler timing stats.
 */
#ifdef CLOCK_THREAD_CPUTIME_ID
#undef CLOCK_THREAD_CPUTIME_ID
#endif
#define CLOCK_THREAD_CPUTIME_ID CLOCK_MONOTONIC
