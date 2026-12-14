// The framework's side of drc_log.h: printf-style messages, handed to the
// core's sink a line at a time.
#pragma once

#include "../drc_log.h"

namespace drc {

#if defined(__GNUC__) && !defined(__MINGW32__)
void log(int level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
#else
void log(int level, const char* fmt, ...);
#endif

// the sink set (NULL: none)
DrcLogSink log_sink();

} // namespace drc
