/*
 * faad_quiet.h — included first in each FAAD2 file (tools/build-rossini.sh, -include): its warnings and debug output
 * go nowhere. They name stderr and stdout, and a dynamic zig binary on these Kindles must not import those data
 * symbols (it crashes before main: lab/audiobook/README-EXPERIMENT.md); rossini-play would.
 */
#include <stdio.h>
#undef fprintf
#define fprintf(...) ((void)0)
#undef fflush
#define fflush(f) ((void)0)
