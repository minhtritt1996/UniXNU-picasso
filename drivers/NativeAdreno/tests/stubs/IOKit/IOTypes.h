/* SPDX-License-Identifier: MIT */
/* Host stand-in for the XNU IOKit types header: everything it declares comes
 * from XnuMemoryFixture.h, the deliberately small authored double. Only the
 * host tests use this tree (-I stubs); the kernel build uses real IOKit. */
#ifndef HOST_STUB_IOKIT_IOTYPES_H
#define HOST_STUB_IOKIT_IOTYPES_H
#include "../../XnuMemoryFixture.h"
#endif
