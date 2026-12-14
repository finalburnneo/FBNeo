// A development tool: built with DRC_DEV_TOOLS only (src/cpu/drc/README.md)
#if defined(DRC_DEV_TOOLS)

#include "crash_report.h"
#include "mirror.h"

#include <cstdio>
#include <cstdlib>
#include <string>

static DrcCrashDescribe g_describe[8];
static int g_describe_count = 0;

void DrcCrashReportAdd(DrcCrashDescribe describe)
{
	for (int k = 0; k < g_describe_count; k++)
		if (g_describe[k] == describe)
			return;
	if (g_describe_count < 8)
		g_describe[g_describe_count++] = describe;
}

void DrcCrashReportCheckEnv()
{
	if (getenv("FBNEO_DRC_CRASH_REPORT"))
		DrcCrashReportInstall();
}

void DrcCrashDump(const char* ir_text, uint32_t pc, uint32_t insns, const void* native, uint32_t bytes)
{
	const char* path = getenv("FBNEO_DRC_CRASH_DUMP");
	if (!path)
		return;
	const std::string p(path);
	FILE* f = fopen((p + ".txt").c_str(), "w");
	if (f) {
		fputs(ir_text, f);
		fclose(f);
	}
	f = fopen((p + ".bin").c_str(), "wb");
	if (f) {
		const uint32_t hdr[2] = { pc, insns };
		const uint64_t at = uint64_t(reinterpret_cast<uintptr_t>(native));
		fwrite(hdr, 4, 2, f);
		fwrite(&at, 8, 1, f);
		fwrite(&bytes, 4, 1, f);
		fwrite(native, 1, bytes, f);
		fclose(f);
	}
}

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

static LONG CALLBACK crashed(EXCEPTION_POINTERS* e)
{
	const DWORD code = e->ExceptionRecord->ExceptionCode;
	if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_PRIV_INSTRUCTION)
		return EXCEPTION_CONTINUE_SEARCH;
	// fast memory's faults are no crash (its handler takes them)
	if (code == EXCEPTION_ACCESS_VIOLATION && e->ExceptionRecord->NumberParameters >= 2
		&& drc::in_fault_range(uint64_t(e->ExceptionRecord->ExceptionInformation[1])))
		return EXCEPTION_CONTINUE_SEARCH;
	typedef unsigned long long ull;
	const CONTEXT& c = *e->ContextRecord;
#if defined(_M_X64) || defined(__x86_64__)
	const uint64_t rip = c.Rip;
	fprintf(stderr, "drc: exception %08lx at %016llx", code, (ull)rip);
	if (code == EXCEPTION_ACCESS_VIOLATION)
		fprintf(stderr, " (%s %016llx)", e->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
			(ull)e->ExceptionRecord->ExceptionInformation[1]);
	fprintf(stderr, "\n  rax %016llx rbx %016llx rcx %016llx rdx %016llx\n  rsi %016llx rdi %016llx rbp %016llx rsp %016llx\n"
		"  r8  %016llx r9  %016llx r10 %016llx r11 %016llx\n  r12 %016llx r13 %016llx r14 %016llx r15 %016llx\n",
		(ull)c.Rax, (ull)c.Rbx, (ull)c.Rcx, (ull)c.Rdx, (ull)c.Rsi, (ull)c.Rdi, (ull)c.Rbp, (ull)c.Rsp,
		(ull)c.R8, (ull)c.R9, (ull)c.R10, (ull)c.R11, (ull)c.R12, (ull)c.R13, (ull)c.R14, (ull)c.R15);
	// the image, and what on the stack looks like return addresses into it
	const uint64_t image = uint64_t(reinterpret_cast<uintptr_t>(GetModuleHandleW(NULL)));
	const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(
		image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
	const uint64_t end = image + nt->OptionalHeader.SizeOfImage;
	fprintf(stderr, "  image %016llx", (ull)image);
	if (rip >= image && rip < end)
		fprintf(stderr, ", rip at +%llx", (ull)(rip - image));
	fprintf(stderr, "; stack:");
	MEMORY_BASIC_INFORMATION mbi;
	const uint64_t* sp = reinterpret_cast<const uint64_t*>(c.Rsp);
	size_t words = 512;
	if (VirtualQuery(sp, &mbi, sizeof(mbi))) {
		const size_t left = (reinterpret_cast<const char*>(mbi.BaseAddress) + mbi.RegionSize - reinterpret_cast<const char*>(sp)) / 8;
		if (left < words) words = left;
	}
	for (size_t k = 0, n = 0; k < words && n < 24; k++)
		if (sp[k] >= image && sp[k] < end) { fprintf(stderr, " +%llx", (ull)(sp[k] - image)); n++; }
	fprintf(stderr, "\n");
#else
	// 32-bit x86, ARM64: no generated code there (the IR interpreter runs)
#if defined(_M_ARM64) || defined(__aarch64__)
	const uint64_t rip = c.Pc;
#elif defined(_M_IX86) || defined(__i386__)
	const uint64_t rip = c.Eip;
#else
	const uint64_t rip = 0;
#endif
	fprintf(stderr, "drc: exception %08lx at %016llx\n", code, (ull)rip);
#endif
	for (int k = 0; k < g_describe_count; k++)
		g_describe[k](rip);
	fflush(stderr);
	return EXCEPTION_CONTINUE_SEARCH;
}

void DrcCrashReportInstall()
{
	static bool installed = false;
	if (!installed)
		AddVectoredExceptionHandler(1, crashed);
	installed = true;
}

void* DrcAllocAt(uint64_t addr, size_t size)
{
	return VirtualAlloc(reinterpret_cast<void*>(uintptr_t(addr)), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

#else

void DrcCrashReportInstall() {}
void* DrcAllocAt(uint64_t, size_t) { return NULL; }

#endif

#endif // DRC_DEV_TOOLS
