#include "mirror.h"

#if defined(DRC_MIRROR)		// (mirror.h: 64-bit Windows on x86-64; ARM64's pc is below)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// (older SDKs)
#ifndef MEM_RESERVE_PLACEHOLDER
#define MEM_RESERVE_PLACEHOLDER		0x00040000
#endif
#ifndef MEM_REPLACE_PLACEHOLDER
#define MEM_REPLACE_PLACEHOLDER		0x00004000
#endif
#ifndef MEM_PRESERVE_PLACEHOLDER
#define MEM_PRESERVE_PLACEHOLDER	0x00000002
#endif
#ifndef MEM_COALESCE_PLACEHOLDERS
#define MEM_COALESCE_PLACEHOLDERS	0x00000001
#endif

namespace drc {

namespace {

// Windows 10 1803 and later only: looked up, not linked
typedef PVOID (WINAPI *VirtualAlloc2Fn)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, void*, ULONG);
typedef PVOID (WINAPI *MapViewOfFile3Fn)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG, void*, ULONG);
typedef BOOL (WINAPI *UnmapViewOfFile2Fn)(HANDLE, PVOID, ULONG);

struct Api {
	VirtualAlloc2Fn virtual_alloc2;
	MapViewOfFile3Fn map_view3;
	UnmapViewOfFile2Fn unmap_view2;
	bool loaded;
};

// (through an integer: GCC's -Wcast-function-type has FARPROC's type
// incompatible with every other)
template <typename F> F proc(HMODULE k, const char* name)
{
	return reinterpret_cast<F>(reinterpret_cast<uintptr_t>(GetProcAddress(k, name)));
}

Api& api()
{
	static Api a = { NULL, NULL, NULL, false };
	if (!a.loaded) {
		a.loaded = true;
		HMODULE k = GetModuleHandleW(L"kernelbase.dll");
		if (k) {
			a.virtual_alloc2 = proc<VirtualAlloc2Fn>(k, "VirtualAlloc2");
			a.map_view3 = proc<MapViewOfFile3Fn>(k, "MapViewOfFile3");
			a.unmap_view2 = proc<UnmapViewOfFile2Fn>(k, "UnmapViewOfFile2");
		}
	}
	return a;
}

bool have_mirrors()
{
	const Api& a = api();
	return a.virtual_alloc2 && a.map_view3 && a.unmap_view2;
}

// the shared memory given out: a section each, seen at view
struct Shared {
	u8* view;
	size_t size;
	HANDLE section;
};
const int kMaxShared = 16;
Shared g_shared[kMaxShared];
int g_num_shared = 0;

const Shared* shared_of(const u8* p)
{
	for (int k = 0; k < g_num_shared; k++)
		if (p >= g_shared[k].view && p < g_shared[k].view + g_shared[k].size)
			return &g_shared[k];
	return NULL;
}

// the faulting instruction, and where the code goes on
#if defined(_M_ARM64) || defined(__aarch64__)
#define DRC_FAULT_PC(c)		((c)->Pc)
#else
#define DRC_FAULT_PC(c)		((c)->Rip)
#endif

u64 g_fault_lo = 0, g_fault_hi = 0;
FaultFn g_fault_fn = NULL;
void* g_fault_ctx = NULL;
PVOID g_veh = NULL;

LONG CALLBACK on_fault(EXCEPTION_POINTERS* e)
{
	if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || !g_fault_fn || e->ExceptionRecord->NumberParameters < 2)
		return EXCEPTION_CONTINUE_SEARCH;
	const u64 addr = u64(e->ExceptionRecord->ExceptionInformation[1]);
	if (addr < g_fault_lo || addr >= g_fault_hi)
		return EXCEPTION_CONTINUE_SEARCH;
	const u64 to = g_fault_fn(g_fault_ctx, u64(DRC_FAULT_PC(e->ContextRecord)), addr, e->ExceptionRecord->ExceptionInformation[0] == 1);
	if (!to)
		return EXCEPTION_CONTINUE_SEARCH;
	DRC_FAULT_PC(e->ContextRecord) = DWORD64(to);
	return EXCEPTION_CONTINUE_EXECUTION;
}

} // namespace

u8* shared_alloc(size_t bytes)
{
	if (!have_mirrors() || g_num_shared >= kMaxShared || bytes == 0)
		return NULL;
	bytes = (bytes + 0xffff) & ~size_t(0xffff);
	HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, DWORD(u64(bytes) >> 32), DWORD(bytes), NULL);
	if (!h)
		return NULL;
	u8* v = static_cast<u8*>(MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, bytes));
	if (!v) {
		CloseHandle(h);
		return NULL;
	}
	Shared& s = g_shared[g_num_shared++];
	s.view = v;
	s.size = bytes;
	s.section = h;
	return v;
}

bool shared_free(u8* p)
{
	for (int k = 0; k < g_num_shared; k++) {
		if (g_shared[k].view != p)
			continue;
		UnmapViewOfFile(p);
		CloseHandle(g_shared[k].section);
		g_shared[k] = g_shared[--g_num_shared];
		return true;
	}
	return false;
}

bool shared_any()
{
	return g_num_shared > 0;
}

Mirror::Mirror() : maps(0), unmaps(0), protects(0), base_(NULL), size_(0), guard_(0) {}

Mirror::~Mirror()
{
	release();
}

bool Mirror::init(u64 bytes, u64 guard)
{
	release();
	if (!have_mirrors())
		return false;
	u8* p = static_cast<u8*>(api().virtual_alloc2(GetCurrentProcess(), NULL, SIZE_T(bytes + 2 * guard),
		MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, NULL, 0));
	if (!p)
		return false;
	base_ = p + guard;
	size_ = bytes;
	guard_ = guard;
	return true;
}

void Mirror::release()
{
	if (!base_)
		return;
	// every view, every placeholder (split as the views came), the guards' too
	u8* p = base_ - guard_;
	while (p < base_ + size_ + guard_) {
		MEMORY_BASIC_INFORMATION mbi;
		if (!VirtualQuery(p, &mbi, sizeof(mbi)))
			break;
		u8* next = static_cast<u8*>(mbi.BaseAddress) + mbi.RegionSize;
		if (mbi.Type == MEM_MAPPED)
			UnmapViewOfFile(mbi.AllocationBase);
		else if (mbi.State == MEM_RESERVE)
			VirtualFree(mbi.AllocationBase, 0, MEM_RELEASE);
		p = next;
	}
	base_ = NULL;
	size_ = 0;
}

namespace {

// the placeholder holding p: [start, end)
bool placeholder_at(u8* p, u8*& start, u8*& end)
{
	MEMORY_BASIC_INFORMATION mbi;
	if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_RESERVE)
		return false;
	start = static_cast<u8*>(mbi.AllocationBase);
	end = static_cast<u8*>(mbi.BaseAddress) + mbi.RegionSize;
	return true;
}

// [at, at + bytes) as a placeholder of its own: the placeholders there are
// split where they reach out of it, and joined when there are several
bool carve(u8* at, size_t bytes)
{
	u8 *start, *end;
	if (!placeholder_at(at, start, end))
		return false;
	if (start < at && !VirtualFree(start, SIZE_T(at - start), MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER))
		return false;
	if (end < at + bytes) {
		u8 *s2, *e2;
		if (!placeholder_at(at + bytes - 1, s2, e2))
			return false;
		if (e2 > at + bytes && !VirtualFree(s2, SIZE_T(at + bytes - s2), MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER))
			return false;
		if (!VirtualFree(at, bytes, MEM_RELEASE | MEM_COALESCE_PLACEHOLDERS))
			return false;
		if (!placeholder_at(at, start, end))
			return false;
	}
	if (end > at + bytes && !VirtualFree(at, bytes, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER))
		return false;
	return true;
}

} // namespace

bool Mirror::map(u64 off, const u8* host, u64 bytes, bool writable)
{
	const Shared* s = shared_of(host);
	if (!s || !base_ || ((host - s->view) & 0xfff) || (off & 0xfff) || (bytes & 0xfff) || bytes == 0 || off + bytes > size_
		|| u64(host - s->view) + bytes > s->size)
		return false;
	u8* at = base_ + off;
	if (!carve(at, size_t(bytes)))
		return false;
	// (read-write, then lowered: a page of it may be made writable again)
	void* v = api().map_view3(s->section, GetCurrentProcess(), at, ULONG64(host - s->view), SIZE_T(bytes), MEM_REPLACE_PLACEHOLDER,
		PAGE_READWRITE, NULL, 0);
	if (v != at)
		return false;
	maps++;
	if (!writable) {
		DWORD old;
		VirtualProtect(at, SIZE_T(bytes), PAGE_READONLY, &old);
		protects++;
	}
	return true;
}

void Mirror::unmap(u64 off)
{
	if (!base_)
		return;
	api().unmap_view2(GetCurrentProcess(), base_ + off, MEM_PRESERVE_PLACEHOLDER);
	unmaps++;
}

void Mirror::protect(u64 off, bool writable)
{
	if (!base_)
		return;
	DWORD old;
	VirtualProtect(base_ + off, 0x1000, writable ? PAGE_READWRITE : PAGE_READONLY, &old);
	protects++;
}

void set_fault_handler(u64 lo, u64 hi, FaultFn fn, void* ctx)
{
	g_fault_lo = lo;
	g_fault_hi = hi;
	g_fault_ctx = ctx;
	g_fault_fn = fn;
	if (!g_veh)
		g_veh = AddVectoredExceptionHandler(1, on_fault);
}

void clear_fault_handler()
{
	g_fault_fn = NULL;
	if (g_veh)
		RemoveVectoredExceptionHandler(g_veh);
	g_veh = NULL;
}

bool in_fault_range(u64 addr)
{
	return g_fault_fn && addr >= g_fault_lo && addr < g_fault_hi;
}

} // namespace drc

#else

namespace drc {

u8* shared_alloc(size_t) { return NULL; }
bool shared_free(u8*) { return false; }
bool shared_any() { return false; }
Mirror::Mirror() : maps(0), unmaps(0), protects(0), base_(NULL), size_(0), guard_(0) {}
Mirror::~Mirror() {}
bool Mirror::init(u64, u64) { return false; }
void Mirror::release() {}
bool Mirror::map(u64, const u8*, u64, bool) { return false; }
void Mirror::unmap(u64) {}
void Mirror::protect(u64, bool) {}
void set_fault_handler(u64, u64, FaultFn, void*) {}
void clear_fault_handler() {}
bool in_fault_range(u64) { return false; }

} // namespace drc

#endif
