/* SPDX-License-Identifier: MIT */
/* Host stand-in for IOKit/IOLib.h. */
#ifndef HOST_STUB_IOKIT_IOLIB_H
#define HOST_STUB_IOKIT_IOLIB_H
#include "IOTypes.h"
#include <stdio.h>
#include <stdarg.h>
inline void IOLog(const char *format,...) {va_list args;va_start(args,format);vfprintf(stderr,format,args);va_end(args);fputc('\n',stderr);}
#endif
