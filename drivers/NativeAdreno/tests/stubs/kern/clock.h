/* SPDX-License-Identifier: MIT */
/* Host stand-in for kern/clock.h. */
#ifndef HOST_STUB_KERN_CLOCK_H
#define HOST_STUB_KERN_CLOCK_H
#include <stdint.h>
inline void absolutetime_to_nanoseconds(uint64_t ticks,uint64_t *out) {*out=ticks;}
#endif
