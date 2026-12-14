#include "log.h"

#include <cstdarg>
#include <cstdio>		// vsnprintf only: the text goes to the sink
#include <cstring>

static DrcLogSink g_sink = NULL;

void DrcSetLogSink(DrcLogSink sink)
{
	g_sink = sink;
}

namespace drc {

DrcLogSink log_sink()
{
	return g_sink;
}

void log(int level, const char* fmt, ...)
{
	if (!g_sink)
		return;
	char text[2048];
	va_list args;
	va_start(args, fmt);
	vsnprintf(text, sizeof(text), fmt, args);
	va_end(args);
	text[sizeof(text) - 1] = 0;
	// a line at a time (a trailing '\n' adds no empty line)
	char* line = text;
	while (*line) {
		char* end = strchr(line, '\n');
		if (end)
			*end = 0;
		g_sink(level, line);
		if (!end)
			break;
		line = end + 1;
	}
}

} // namespace drc
