// A development tool: built with DRC_DEV_TOOLS only (src/cpu/drc/README.md)
#if defined(DRC_DEV_TOOLS)

#include "sampler.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace drc {

#if defined(_WIN32)

static DWORD WINAPI sampler_thread(LPVOID p)
{
	Sampler::thread_main(static_cast<Sampler*>(p));
	return 0;
}

bool Sampler::start(int interval_us)
{
	stop();
	interval_us_ = interval_us;
	HANDLE h = NULL;
	if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h,
	                     THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0))
		return false;
	thread_ = h;
	rips_.clear();
	rips_.reserve(size_t(1) << 20);
	running_ = true;
	sampler_ = CreateThread(NULL, 0, sampler_thread, this, 0, NULL);
	if (!sampler_) {
		running_ = false;
		CloseHandle(h);
		thread_ = NULL;
		return false;
	}
	return true;
}

void Sampler::stop()
{
	if (sampler_) {
		running_ = false;
		WaitForSingleObject(static_cast<HANDLE>(sampler_), INFINITE);
		CloseHandle(static_cast<HANDLE>(sampler_));
		sampler_ = NULL;
	}
	if (thread_) {
		CloseHandle(static_cast<HANDLE>(thread_));
		thread_ = NULL;
	}
}

// busy-waits between samples: Sleep() is too coarse, and it costs a core
void Sampler::thread_main(Sampler* self)
{
	const HANDLE h = static_cast<HANDLE>(self->thread_);
	LARGE_INTEGER freq, now;
	QueryPerformanceFrequency(&freq);
	const LONGLONG step = freq.QuadPart * self->interval_us_ / 1000000;
	QueryPerformanceCounter(&now);
	LONGLONG next = now.QuadPart + step;
	while (self->running_) {
		do {
			YieldProcessor();
			QueryPerformanceCounter(&now);
		} while (now.QuadPart < next && self->running_);
		next = std::max(next + step, now.QuadPart);
		if (SuspendThread(h) == DWORD(-1))
			continue;
		CONTEXT ctx;
		ctx.ContextFlags = CONTEXT_CONTROL;
		if (GetThreadContext(h, &ctx) && self->rips_.size() < self->rips_.capacity())
#if defined(_M_X64) || defined(__x86_64__)
			self->rips_.push_back(ctx.Rip);
#elif defined(_M_ARM64) || defined(__aarch64__)
			self->rips_.push_back(ctx.Pc);
#else
			self->rips_.push_back(ctx.Eip);
#endif
		ResumeThread(h);
	}
}

namespace {

struct Symbol {
	u64 rva;
	std::string name;
};

struct ByRva {
	bool operator()(const Symbol& a, const Symbol& b) const { return a.rva < b.rva; }
	bool operator()(u64 v, const Symbol& x) const { return v < x.rva; }
};

struct ByStart {
	bool operator()(const Sampler::Range& a, const Sampler::Range& b) const { return a.start < b.start; }
	bool operator()(u64 v, const Sampler::Range& x) const { return v < x.start; }
};

typedef std::pair<size_t, std::string> Count;
struct MostFirst {
	bool operator()(const Count& a, const Count& b) const { return a.first > b.first; }
};

// the functions of the program, from its map file (MSVC /MAP), by address
std::vector<Symbol> read_map(u64& image_base, u64& image_size)
{
	std::vector<Symbol> syms;
	HMODULE mod = GetModuleHandleA(NULL);
	image_base = u64(reinterpret_cast<uintptr_t>(mod));
	const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod);
	const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const u8*>(mod) + dos->e_lfanew);
	image_size = nt->OptionalHeader.SizeOfImage;

	char path[MAX_PATH];
	const DWORD n = GetModuleFileNameA(mod, path, MAX_PATH);
	if (n == 0 || n >= MAX_PATH)
		return syms;
	char* dot = strrchr(path, '.');
	if (!dot)
		return syms;
	strcpy(dot, ".map");
	FILE* fp = fopen(path, "r");
	if (!fp)
		return syms;
	char line[2048];
	u64 preferred = 0;
	while (fgets(line, sizeof(line), fp)) {
		unsigned long long pref = 0;
		if (sscanf(line, " Preferred load address is %llx", &pref) == 1) {
			preferred = pref;
			continue;
		}
		unsigned sec = 0, off = 0;
		char name[1024];
		unsigned long long addr = 0;
		if (sscanf(line, " %x:%x %1023s %llx", &sec, &off, name, &addr) == 4 && sec == 1 && addr > preferred && preferred) {
			Symbol s;
			s.rva = addr - preferred;
			s.name = name;
			syms.push_back(s);
		}
	}
	fclose(fp);
	std::sort(syms.begin(), syms.end(), ByRva());
	return syms;
}

std::string module_of(u64 rip)
{
	HMODULE mod = NULL;
	if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                        reinterpret_cast<LPCSTR>(uintptr_t(rip)), &mod) || !mod)
		return "(unknown)";
	char path[MAX_PATH];
	const DWORD n = GetModuleFileNameA(mod, path, MAX_PATH);
	if (n == 0 || n >= MAX_PATH)
		return "(module)";
	const char* base = strrchr(path, '\\');
	return std::string("module ") + (base ? base + 1 : path);
}

} // namespace

void Sampler::report(FILE* fp, std::vector<Range> ranges) const
{
	const size_t total = rips_.size();
	fprintf(fp, "%lu samples, one per %d us\n", (unsigned long)total, interval_us_);
	if (!total)
		return;
	std::sort(ranges.begin(), ranges.end(), ByStart());
	u64 image_base = 0, image_size = 0;
	const std::vector<Symbol> syms = read_map(image_base, image_size);
	if (syms.empty())
		fprintf(fp, "(no map file next to the program: link with /MAP for function names)\n");

	std::map<std::string, size_t> count;
	std::map<std::string, std::map<u64, size_t> > offsets;	// per range: where in it
	size_t in_ranges = 0, in_program = 0;
	for (size_t k = 0; k < rips_.size(); k++) {
		const u64 rip = rips_[k];
		std::vector<Range>::const_iterator r = std::upper_bound(ranges.begin(), ranges.end(), rip, ByStart());
		if (r != ranges.begin() && rip < (r - 1)->start + (r - 1)->size) {
			count[(r - 1)->name]++;
			offsets[(r - 1)->name][rip - (r - 1)->start]++;
			in_ranges++;
			continue;
		}
		if (rip >= image_base && rip < image_base + image_size) {
			in_program++;
			const u64 rva = rip - image_base;
			std::vector<Symbol>::const_iterator s = std::upper_bound(syms.begin(), syms.end(), rva, ByRva());
			if (s == syms.begin()) {
				count["(program)"]++;
			} else {
				count[(s - 1)->name]++;
				offsets[(s - 1)->name][rva - (s - 1)->rva]++;
			}
			continue;
		}
		count[module_of(rip)]++;
	}
	fprintf(fp, "named ranges %.1f%%, the program %.1f%%, other modules %.1f%%\n\n",
		100.0 * in_ranges / total, 100.0 * in_program / total, 100.0 * (total - in_ranges - in_program) / total);

	std::vector<Count> top;
	for (std::map<std::string, size_t>::const_iterator e = count.begin(); e != count.end(); ++e)
		top.push_back(Count(e->second, e->first));
	std::sort(top.begin(), top.end(), MostFirst());
	double cumul = 0;
	for (size_t k = 0; k < top.size() && k < 80; k++) {
		const double share = 100.0 * top[k].first / total;
		cumul += share;
		fprintf(fp, "%6.2f%%  %6.1f%%  %s\n", share, cumul, top[k].second.c_str());
	}

	// the hottest named ranges, by offset (a sample lands on the instruction
	// after the one waiting, often)
	int shown = 0;
	for (size_t k = 0; k < top.size() && shown < 4; k++) {
		std::map<std::string, std::map<u64, size_t> >::const_iterator it = offsets.find(top[k].second);
		if (it == offsets.end())
			continue;
		shown++;
		fprintf(fp, "\n%s, by offset:\n", top[k].second.c_str());
		for (std::map<u64, size_t>::const_iterator o = it->second.begin(); o != it->second.end(); ++o)
			if (o->second * 200 >= top[k].first)		// 0.5% of the range or more
				fprintf(fp, "  %04llx  %5.1f%%\n", (unsigned long long)o->first, 100.0 * o->second / top[k].first);
	}
}

#else

bool Sampler::start(int) { return false; }
void Sampler::stop() {}
void Sampler::thread_main(Sampler*) {}
void Sampler::report(FILE* fp, std::vector<Range>) const { fprintf(fp, "sampling: Windows only\n"); }

#endif

} // namespace drc

// ---------------------------------------------------------------------------
// drc_sample.h

#include "../drc_sample.h"

static drc::Sampler* g_whole = NULL;

bool DrcSampleStart(int interval_us)
{
	if (!g_whole)
		g_whole = new drc::Sampler();
	return g_whole->start(interval_us);
}

void DrcSampleStop(const char* path)
{
	if (!g_whole)
		return;
	g_whole->stop();
	FILE* fp = fopen(path, "w");
	if (fp) {
		g_whole->report(fp, std::vector<drc::Sampler::Range>());
		fclose(fp);
	}
	delete g_whole;
	g_whole = NULL;
}

#endif // DRC_DEV_TOOLS
