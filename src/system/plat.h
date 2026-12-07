/*
 * plat.h — what only Linux has, for the files the Mac build compiles too (tools/build-rossini.sh --host: `rossini
 * shot`, screens drawn on the Mac; 2026-11-12). There the children that use these are never started.
 */
#ifndef ROSSINI_PLAT_H
#define ROSSINI_PLAT_H
#ifdef __linux__
#include <sys/prctl.h>
#else
#define PR_SET_PDEATHSIG 1
#define prctl(...) 0
#endif
#endif
