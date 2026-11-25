// SPDX-License-Identifier: MIT
#include <cassert>
#include <cstdint>
#include <cstdio>
static unsigned sleeps,elapsed;
static void IOSleep(unsigned ms){++sleeps;elapsed+=ms;}
#include "wait.inc"
int main(){
    // One minute of normal service: 120 watchdog waits of msm's 500 ms period.
    for(unsigned i=0;i<120;++i)nativeAdrenoHangcheckWait();
    assert(elapsed==60000 && sleeps==120);
    puts("PASS normal 120 wakes/minute at the 500 ms hangcheck period");
}
