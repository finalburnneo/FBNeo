// A sampling profiler for finding where the time goes, generated code or
// not: a thread stops the profiled thread every few hundred microseconds and
// notes its instruction pointer. Windows only (elsewhere it samples nothing).
//
// The report attributes each sample to a range the user names (the blocks of
// generated code), or else to a function of the program, from the linker's
// map file when there is one (MSVC: link with /MAP).
//
// A development tool: built with DRC_DEV_TOOLS only (src/cpu/drc/README.md).
#pragma once

#include "../core/ir.h"

#include <cstdio>
#include <string>
#include <vector>

namespace drc {

class Sampler {
public:
	Sampler() : thread_(NULL), sampler_(NULL), running_(false), interval_us_(250) {}
	~Sampler() { stop(); }

	// samples the calling thread from now on
	bool start(int interval_us);
	void stop();
	size_t samples() const { return rips_.size(); }
	const std::vector<u64>& rips() const { return rips_; }

	struct Range {
		u64 start, size;
		std::string name;
	};
	// writes the report: the ranges first, then the program's functions
	void report(FILE* fp, std::vector<Range> ranges) const;

	static void thread_main(Sampler* self);

private:
	Sampler(const Sampler&);				// (not copied)
	Sampler& operator=(const Sampler&);

	std::vector<u64> rips_;
	void* thread_;			// the sampled thread
	void* sampler_;			// the sampling thread
	volatile bool running_;
	int interval_us_;
};

} // namespace drc
