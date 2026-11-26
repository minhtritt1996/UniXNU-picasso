/* SPDX-License-Identifier: MIT */
/* Host stand-in for IOKit/IOLib.h. */
#ifndef HOST_STUB_IOKIT_IOLIB_H
#define HOST_STUB_IOKIT_IOLIB_H
#include "IOTypes.h"
#include <stdio.h>
#include <stdarg.h>
inline void IOLog(const char *format,...) {va_list args;va_start(args,format);vfprintf(stderr,format,args);va_end(args);fputc('\n',stderr);}
/* XnuMemoryFixture.h already defines IODelay for the test TUs that include it first. */
#ifndef NATIVE_ADRENO_XNU_MEMORY_FIXTURE_H
inline void IODelay(unsigned int) {}
#endif
#endif
