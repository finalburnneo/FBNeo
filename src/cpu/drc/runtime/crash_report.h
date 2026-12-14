// A report on stderr when the process crashes (an access violation, an
// illegal instruction): the host registers, the image offset of the faulting
// address and what on the stack looks like return addresses into the image
// (resolve them with the linker's /MAP file), and what each recompiler that
// registered says of the address (its block, IR and native code).
//
// The fuzz tests install it; FBNEO_DRC_CRASH_REPORT=1 installs it for any run
// (a runtime's init checks). Windows only; elsewhere these do nothing.
// A development tool: built with DRC_DEV_TOOLS only (src/cpu/drc/README.md).
// Plain C++03 and <stdint.h> types: the cores include it.
#ifndef DRC_CRASH_REPORT_H
#define DRC_CRASH_REPORT_H

#include <stddef.h>
#include <stdint.h>

// prints what the recompiler knows of host address rip (nothing if it isn't
// its code); FBNEO_DRC_CRASH_DUMP=path: also its block to path.txt / path.bin
typedef void (*DrcCrashDescribe)(uint64_t rip);

void DrcCrashReportInstall();
void DrcCrashReportAdd(DrcCrashDescribe describe);		// once per runtime
void DrcCrashReportCheckEnv();							// installs it if FBNEO_DRC_CRASH_REPORT is set

// for the description: the block's IR and native code into the dump files
// (the .bin: the guest pc and instruction count, u32 each; the code's host
// address, u64; its size, u32; then its bytes. All little-endian)
void DrcCrashDump(const char* ir_text, uint32_t pc, uint32_t insns, const void* native, uint32_t bytes);

// memory at a host address (null when it can't be had): the fuzz tests put
// their memory where the code that depends on it may differ
void* DrcAllocAt(uint64_t addr, size_t size);

#endif
