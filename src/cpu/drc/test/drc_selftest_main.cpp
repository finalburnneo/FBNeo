// The framework's self-test as a program of its own (see drc_selftest.h):
//     drc_selftest [seed [programs]]
// The exit status is 0 when every check passes. A console program: the
// report goes to its standard output.
#include "drc_selftest.h"

#include <stdio.h>
#include <stdlib.h>

static void print_line(int, const char* line)
{
	puts(line);
}

int main(int argc, char** argv)
{
	const unsigned seed = argc > 1 ? unsigned(strtoul(argv[1], NULL, 0)) : 1;
	const unsigned cases = argc > 2 ? unsigned(strtoul(argv[2], NULL, 0)) : 100000;
	DrcSetLogSink(print_line);		// (the framework's own messages too)
	return drc::selftest(print_line, seed, cases) ? 1 : 0;
}
