#include "code_cache.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace drc {

static char g_anchor;		// somewhere in the program's image

#if defined(_WIN32)

static u8* alloc_at(u64 addr, size_t size)
{
	return static_cast<u8*>(VirtualAlloc(reinterpret_cast<void*>(uintptr_t(addr)), size,
		MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
}

static void release(u8* p, size_t)
{
	VirtualFree(p, 0, MEM_RELEASE);
}

static void flush_icache(u8* p, size_t n)
{
#if defined(_M_X64) || defined(_M_IX86)
	(void)p; (void)n;		// x86 keeps the instruction cache coherent: no system call per block
#else
	FlushInstructionCache(GetCurrentProcess(), p, n);
#endif
}

#else

static u8* alloc_at(u64 addr, size_t size)
{
	void* p = mmap(reinterpret_cast<void*>(uintptr_t(addr)), size, PROT_READ | PROT_WRITE | PROT_EXEC,
		MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED)
		return NULL;
	if (addr && u64(reinterpret_cast<uintptr_t>(p)) != addr) {	// only a hint: not where asked
		munmap(p, size);
		return NULL;
	}
	return static_cast<u8*>(p);
}

static void release(u8* p, size_t size)
{
	munmap(p, size);
}

static void flush_icache(u8* p, size_t n)
{
#if defined(__x86_64__) || defined(__i386__)
	(void)p; (void)n;		// coherent on x86
#else
	__builtin___clear_cache(reinterpret_cast<char*>(p), reinterpret_cast<char*>(p + n));
#endif
}

#endif

CodeCache::CodeCache(size_t size) : base_(NULL), size_(size), half_((size / 2) & ~size_t(0xfff)), used_(0), cold_used_(0), near_(false)
{
	// try below, then above the image, within 1.5 GB of it
	const u64 anchor = u64(reinterpret_cast<uintptr_t>(&g_anchor));
	const u64 step = u64(16) << 20;
	const u64 range = u64(1536) << 20;
	for (u64 d = u64(64) << 20; d < range && !base_; d += step) {
		if (anchor > d + size)
			base_ = alloc_at((anchor - d - size) & ~u64(0xffff), size);
		if (!base_)
			base_ = alloc_at((anchor + d) & ~u64(0xffff), size);
	}
	near_ = base_ != NULL;
	if (!base_)
		base_ = alloc_at(0, size);		// anywhere: the code then uses 64-bit addresses
}

CodeCache::~CodeCache()
{
	if (base_)
		release(base_, size_);
}

void CodeCache::commit(size_t bytes)
{
	flush_icache(base_ + used_, bytes);
	used_ += (bytes + 15) & ~size_t(15);		// next block 16-byte aligned
	if (used_ > half_)
		used_ = half_;
}

void CodeCache::commit_cold(size_t bytes)
{
	flush_icache(base_ + half_ + cold_used_, bytes);
	cold_used_ += bytes;
	if (half_ + cold_used_ > size_)
		cold_used_ = size_ - half_;
}

} // namespace drc
