// The MIPS III / MIPS IV core and its dynamic recompiler meet here.
//
// The interpreter (mips3.cpp) caches decoded blocks, and only between blocks
// (and at a superblock's exits) does it look at interrupts, the timer and the
// end of the slice. The recompiler translates those very blocks, from the
// entries the interpreter decoded: a block runs natively with the same
// boundaries, the same idle skipping (the interpreter keeps it) and, should
// memory change behind the code watch, the same code. What isn't translated
// runs as the interpreter's own handlers.
//
// Plain C++03, in the emulator's types (burn.h): include it after burnint.h.
#ifndef MIPS3_DRC_H
#define MIPS3_DRC_H

#include <stddef.h>

// an entry of the core's direct-mapped caches of virtual pages: the page's
// address (its low 12 bits clear; ~0 for none), its host memory
struct Mips3DrcPage {
	UINT32 tag;
	UINT8* host;
};

// the chaining table: guest pc -> native entry, direct-mapped by (pc >> 2)
// & (MIPS3_DRC_JUMPS - 1) as the interpreter's own block lookup, and kept by
// the core in step with it (an entry it has not, or a block that must go
// through the interpreter's loop, holds Mips3DrcLeave())
#define MIPS3_DRC_JUMPS		16384

struct Mips3DrcJump {
	UINT32 pc;
	UINT32 unused;
	void* code;
};

// An entry of an interpreter's block: an instruction, or one of its pseudo
// ops (opcode 0). A branch in the delay slot of the block's last branch is
// kept as A, PRE, B, POST, C; a superblock goes on past a conditional branch,
// its delay slot then followed by SB_EXIT (which leaves when the branch was
// taken, or when the run loop would have looked at events there).
#define MIPS3_DRC_INSN		0
#define MIPS3_DRC_PRE		1
#define MIPS3_DRC_POST		2
#define MIPS3_DRC_SB_EXIT	3

struct Mips3DrcEntry {
	UINT32 op;
	UINT16 pc;			// the page offset the interpreter gives it
	UINT8 kind;			// MIPS3_DRC_*
	UINT8 delay;			// in a delay slot
	UINT32 cycles;		// the instructions run in the block up to it, itself included (the pseudo ops don't count)
};

// The instruction a helper runs for: its pc, and info = its cycles (above)
// << 12 | in a delay slot << 31.
#define MIPS3_DRC_INFO(cycles, delay)	(((UINT32)(cycles) << 12) | ((delay) ? 0x80000000u : 0))
#define MIPS3_DRC_INFO_CYCLES(info)		(((info) >> 12) & 0x7ffff)

struct Mips3DrcRefs {
	// architectural state: the core's variables
	UINT64* r;			// r[32]
	UINT64* hi;
	UINT64* lo;
	UINT32* pc;			// written when the block ends
	UINT64* total_cycles;	// a block adds its instructions when it ends,
							// as the interpreter (and the extra cycles of
							// MULT, DIV... where they run)
	UINT64* run_limit;	// blocks chain while total_cycles < *run_limit
	// a branch taken in the delay slot of a branch taken: the block ends
	// with the second one's delay slot still to run (*delay_pending), and
	// forces an event (*next_event = *run_limit = 0)
	UINT32* delay_pending;
	UINT32* delay_target;
	UINT64* next_event;
	// COP0, read by MFC0 (the handlers may change Cause), and Count's origin:
	// Count = (cycles now - *count_zero) / 2
	UINT64* cp0;			// cp0[32]
	UINT64* count_zero;
	// what tells whether the run loop's event after a write to Status would do
	// anything (see Mips3Jit::MTC0): the cycle Count meets Compare at, and the
	// generations of the block lookup (it is flushed when they differ)
	UINT64* compare_fire;
	UINT32* fast_gen;
	UINT32* fast_gen_seen;
	// the interpreter's "the block was cut short" (BREAK_BLOCK): 0 when a
	// block starts, 1 after it ended so (an exception, a likely branch not
	// taken...). Its idle loop detection looks at it, after blocks that run
	// unchained
	UINT32* brk;

	// memory: the interpreter's caches of virtual pages (reads; writes, for
	// pages without cached code), host_mask + 1 entries, by vpn & host_mask
	const Mips3DrcPage* host_read;
	const Mips3DrcPage* host_write;
	UINT32 host_mask;
	// the access as the interpreter does it (alignment, TLB, handlers, the
	// code watch), for the instruction in *insn_pc, *insn_info. On an
	// exception the block is over: the state is left final (cycles, pc) and
	// *abort set
	UINT8  (*read8)(UINT32 va);
	UINT16 (*read16)(UINT32 va);
	UINT32 (*read32)(UINT32 va);
	UINT64 (*read64)(UINT32 va);
	void     (*write8)(UINT32 va, UINT8 v);
	void     (*write16)(UINT32 va, UINT16 v);
	void     (*write32)(UINT32 va, UINT32 v);
	void     (*write64)(UINT32 va, UINT64 v);
	UINT32* insn_pc;
	UINT32* insn_info;
	UINT32* abort;

	// runs an instruction with the interpreter's handler; nonzero when that
	// ended the block (an exception, ERET, a register that changes the
	// translation...: the state is final then)
	UINT32 (*interpret)(UINT32 op, UINT32 pc, UINT32 info);
	// the same for a branch: returns where it goes (1: not taken)
	UINT32 (*interpret_branch)(UINT32 op, UINT32 pc, UINT32 info);
	// set by a block that exits on an exception it found itself (overflow):
	// the code + 1, raised by the core at *insn_pc, *insn_info; bits 8 and up:
	// the coprocessor of a coprocessor unusable exception (Cause.CE)
	UINT32* exception;

	// COP1: the registers (SR.FR picks how singles map onto them, as the
	// interpreter's Fpr32()), fcr31, and what CFC1 reads of fcr0
	UINT64* fpr;			// fpr[32]
	UINT32* fcr31;
	UINT32 fcr0;
	// the VR5500 (MIPS IV): COP1X, MOVZ/MOVN/MOVF/MOVT.fmt, the rotates, the
	// multiply-accumulates (SPECIAL2, MULT/MULTU with sa), the data cache
	int vr5500;
	// an FPU instruction the recompiler leaves to the interpreter's handler,
	// decoded once: fpu_insn() gives it for an opcode (0: none), fpu_exec()
	// runs it. For the arithmetic (the state in memory, CU1 checked already)
	UINT64 (*fpu_insn)(UINT32 op);
	void (*fpu_exec)(UINT64 insn);
};

// implemented by the recompiler (src/cpu/drc/frontends/mips3). Init: 0 when
// this host has no recompiler (nothing is set up then: the interpreter runs,
// and no other call may be made but the shared memory's); Exit after a 1 only
int Mips3DrcInit(const Mips3DrcRefs* refs);
void Mips3DrcExit();
Mips3DrcJump* Mips3DrcJumps();
void* Mips3DrcLeave();		// the code going back to the interpreter's loop
// The native code of a block: count entries at vpage + their pc, the first
// at vpage + start; fall: the page offset it goes on at when nothing changed
// the flow (the interpreter's Mips3Block::fall). chain: the block may be
// entered from another one, and go on to the next one itself (else it always
// goes back to the interpreter's loop: the idle loops, which it runs its own
// way). A translation already made for the same code is used again; else,
// only with compile, it is made now. NULL: not translated (*full: the code
// cache is full; the core forgets every native pointer it holds, calls
// Mips3DrcFlush(), and may try again).
void* Mips3DrcTranslate(UINT32 vpage, UINT32 start, const Mips3DrcEntry* entries, int count, UINT32 fall, int chain, int compile, int* full);
void Mips3DrcFlush();
// runs native code until a block goes back to the interpreter's loop
void Mips3DrcRun(void* code);
// Direct links between blocks: an exit to a pc known while translating jumps
// straight to the next block once linked. It goes back to the loop the first
// time; when the core then runs the native code of the block at pc (the one
// its block lookup gives now, chained), it calls Mips3DrcLink(), which links
// that exit to it. Mips3DrcUnlinkAll() undoes them all: whenever the chaining
// table is cleared (the blocks or their mapping may have changed).
void Mips3DrcLink(UINT32 pc, void* code);
void Mips3DrcUnlinkAll();

// Fast memory: a 4GB mirror of the virtual space (src/cpu/drc/runtime/
// mirror.h), where native code reads and writes the pages it shows straight
// at their guest address. It shows memory from Mips3DrcSharedAlloc() only
// (any time, before Mips3DrcInit() too); the core shows a virtual page there
// as its page caches fill (vpn: the virtual page number), read-only or not,
// and takes it back whenever the translation, the map or the code watch say
// so. Mips3DrcMirrorOn(): in use (after Mips3DrcInit; FBNEO_DRC_NO_MIRROR=1
// turns it off). Map: 0 when the memory isn't shared.
UINT8* Mips3DrcSharedAlloc(size_t bytes);
int Mips3DrcSharedFree(UINT8* p);		// 0: not from Mips3DrcSharedAlloc
int Mips3DrcMirrorOn();
int Mips3DrcMirrorMap(UINT32 vpn, const UINT8* host, UINT32 pages, int writable);	// one view: unmapped whole, from vpn
void Mips3DrcMirrorUnmap(UINT32 vpn);
void Mips3DrcMirrorProtect(UINT32 vpn, int writable);

#endif
