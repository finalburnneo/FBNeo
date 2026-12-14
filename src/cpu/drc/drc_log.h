// The framework's messages (its statistics, a host without a recompiler, a
// bad decoding table...): lines of text handed to the sink a core sets, which
// prints them its way (in FBNeo: bprintf). With no sink set they go nowhere.
// Plain C++03: the cores include it.
#ifndef DRC_LOG_H
#define DRC_LOG_H

enum {
	DRC_LOG_NORMAL = 0,
	DRC_LOG_IMPORTANT = 1,
	DRC_LOG_ERROR = 2
};

// one line, without its '\n'
typedef void (*DrcLogSink)(int level, const char* line);

void DrcSetLogSink(DrcLogSink sink);

#endif
