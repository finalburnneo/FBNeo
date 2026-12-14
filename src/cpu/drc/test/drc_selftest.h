// A test of the framework on its own, with no cpu core: a toy guest written
// in the DSL, random programs run by a plain C++ reference and by every
// backend the host has, from the same state, then compared. Also the
// decoders against a linear search of their tables.
#pragma once

#include "../drc_log.h"

namespace drc {

// Runs `cases` random programs from `seed`; reports to `out` a line at a time
// (NULL: quiet). Returns the number of failures. Call it before a core sets
// its mirror's fault handler (runtime/mirror.h): the test sets its own, then
// clears it.
int selftest(DrcLogSink out, unsigned seed, unsigned cases);

} // namespace drc
