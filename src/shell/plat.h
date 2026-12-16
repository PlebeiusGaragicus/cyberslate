/*
 * plat.h — Linux-only stubs for files also compiled in the macOS host build (tools/build.sh --host:
 * `cyberslate-host shot`). The child processes that call these are never started on macOS.
 */
#ifndef CYBERSLATE_PLAT_H
#define CYBERSLATE_PLAT_H
#ifdef __linux__
#include <sys/prctl.h>
#else
#define PR_SET_PDEATHSIG 1
#define prctl(...) 0
#endif
#endif
