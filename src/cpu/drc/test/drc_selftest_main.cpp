// The framework's self-test as a program of its own (see drc_selftest.h):
//     drc_selftest [seed [programs]]
// The exit status is 0 when every check passes.
#include "drc_selftest.h"

#include <stdlib.h>

int main(int argc, char** argv)
{
	const unsigned seed = argc > 1 ? unsigned(strtoul(argv[1], NULL, 0)) : 1;
	const unsigned cases = argc > 2 ? unsigned(strtoul(argv[2], NULL, 0)) : 100000;
	return drc::selftest(stdout, seed, cases) ? 1 : 0;
}
