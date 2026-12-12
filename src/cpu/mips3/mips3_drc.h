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
// Plain C++03 and <stdint.h> types only: mips3.cpp includes it.
#ifndef MIPS3_DRC_H
#define MIPS3_DRC_H

#include <stddef.h>
#include <stdint.h>

// an entry of the core's direct-mapped caches of virtual pages: the page's
// address (its low 12 bits clear; ~0 for none), its host memory
struct Mips3DrcPage {
	uint32_t tag;
	uint8_t* host;
};

// the chaining table: guest pc -> native entry, direct-mapped by (pc >> 2)
// & (MIPS3_DRC_JUMPS - 1) as the interpreter's own block lookup, and kept by
// the core in step with it (an entry it has not, or a block that must go
// through the interpreter's loop, holds Mips3DrcLeave())
#define MIPS3_DRC_JUMPS		16384

struct Mips3DrcJump {
	uint32_t pc;
	uint32_t unused;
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
	uint32_t op;
	uint16_t pc;			// the page offset the interpreter gives it
	uint8_t kind;			// MIPS3_DRC_*
	uint8_t delay;			// in a delay slot
	uint32_t cycles;		// the instructions run in the block up to it, itself included (the pseudo ops don't count)
};

// The instruction a helper runs for: its pc, and info = its cycles (above)
// << 12 | in a delay slot << 31.
#define MIPS3_DRC_INFO(cycles, delay)	(((uint32_t)(cycles) << 12) | ((delay) ? 0x80000000u : 0))
#define MIPS3_DRC_INFO_CYCLES(info)		(((info) >> 12) & 0x7ffff)

struct Mips3DrcRefs {
	// architectural state: the core's variables
	uint64_t* r;			// r[32]
	uint64_t* hi;
	uint64_t* lo;
	uint32_t* pc;			// written when the block ends
	uint64_t* total_cycles;	// a block adds its instructions when it ends,
							// as the interpreter (and the extra cycles of
							// MULT, DIV... where they run)
	uint64_t* run_limit;	// blocks chain while total_cycles < *run_limit
	// a branch taken in the delay slot of a branch taken: the block ends
	// with the second one's delay slot still to run (*delay_pending), and
	// forces an event (*next_event = *run_limit = 0)
	uint32_t* delay_pending;
	uint32_t* delay_target;
	uint64_t* next_event;
	// COP0, read by MFC0 (the handlers may change Cause), and Count's origin:
	// Count = (cycles now - *count_zero) / 2
	uint64_t* cp0;			// cp0[32]
	uint64_t* count_zero;
	// what tells whether the run loop's event after a write to Status would do
	// anything (see Mips3Jit::MTC0): the cycle Count meets Compare at, and the
	// generations of the block lookup (it is flushed when they differ)
	uint64_t* compare_fire;
	uint32_t* fast_gen;
	uint32_t* fast_gen_seen;
	// the interpreter's "the block was cut short" (BREAK_BLOCK): 0 when a
	// block starts, 1 after it ended so (an exception, a likely branch not
	// taken...). Its idle loop detection looks at it, after blocks that run
	// unchained
	uint32_t* brk;

	// memory: the interpreter's caches of virtual pages (reads; writes, for
	// pages without cached code), host_mask + 1 entries, by vpn & host_mask
	const Mips3DrcPage* host_read;
	const Mips3DrcPage* host_write;
	uint32_t host_mask;
	// the access as the interpreter does it (alignment, TLB, handlers, the
	// code watch), for the instruction in *insn_pc, *insn_info. On an
	// exception the block is over: the state is left final (cycles, pc) and
	// *abort set
	uint8_t  (*read8)(uint32_t va);
	uint16_t (*read16)(uint32_t va);
	uint32_t (*read32)(uint32_t va);
	uint64_t (*read64)(uint32_t va);
	void     (*write8)(uint32_t va, uint8_t v);
	void     (*write16)(uint32_t va, uint16_t v);
	void     (*write32)(uint32_t va, uint32_t v);
	void     (*write64)(uint32_t va, uint64_t v);
	uint32_t* insn_pc;
	uint32_t* insn_info;
	uint32_t* abort;

	// runs an instruction with the interpreter's handler; nonzero when that
	// ended the block (an exception, ERET, a register that changes the
	// translation...: the state is final then)
	uint32_t (*interpret)(uint32_t op, uint32_t pc, uint32_t info);
	// the same for a branch: returns where it goes (1: not taken)
	uint32_t (*interpret_branch)(uint32_t op, uint32_t pc, uint32_t info);
	// set by a block that exits on an exception it found itself (overflow):
	// the code + 1, raised by the core at *insn_pc, *insn_info; bits 8 and up:
	// the coprocessor of a coprocessor unusable exception (Cause.CE)
	uint32_t* exception;

	// COP1: the registers (SR.FR picks how singles map onto them, as the
	// interpreter's Fpr32()), fcr31, and what CFC1 reads of fcr0
	uint64_t* fpr;			// fpr[32]
	uint32_t* fcr31;
	uint32_t fcr0;
	// the VR5500 (MIPS IV): COP1X, MOVZ/MOVN/MOVF/MOVT.fmt, the rotates, the
	// multiply-accumulates (SPECIAL2, MULT/MULTU with sa), the data cache
	int vr5500;
	// an FPU instruction the recompiler leaves to the interpreter's handler,
	// decoded once: fpu_insn() gives it for an opcode (0: none), fpu_exec()
	// runs it. For the arithmetic (the state in memory, CU1 checked already)
	uint64_t (*fpu_insn)(uint32_t op);
	void (*fpu_exec)(uint64_t insn);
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
void* Mips3DrcTranslate(uint32_t vpage, uint32_t start, const Mips3DrcEntry* entries, int count, uint32_t fall, int chain, int compile, int* full);
void Mips3DrcFlush();
// runs native code until a block goes back to the interpreter's loop
void Mips3DrcRun(void* code);
// Direct links between blocks: an exit to a pc known while translating jumps
// straight to the next block once linked. It goes back to the loop the first
// time; when the core then runs the native code of the block at pc (the one
// its block lookup gives now, chained), it calls Mips3DrcLink(), which links
// that exit to it. Mips3DrcUnlinkAll() undoes them all: whenever the chaining
// table is cleared (the blocks or their mapping may have changed).
void Mips3DrcLink(uint32_t pc, void* code);
void Mips3DrcUnlinkAll();

// Fast memory: a 4GB mirror of the virtual space (src/cpu/drc/runtime/
// mirror.h), where native code reads and writes the pages it shows straight
// at their guest address. It shows memory from Mips3DrcSharedAlloc() only
// (any time, before Mips3DrcInit() too); the core shows a virtual page there
// as its page caches fill (vpn: the virtual page number), read-only or not,
// and takes it back whenever the translation, the map or the code watch say
// so. Mips3DrcMirrorOn(): in use (after Mips3DrcInit; FBNEO_DRC_NO_MIRROR=1
// turns it off). Map: 0 when the memory isn't shared.
uint8_t* Mips3DrcSharedAlloc(size_t bytes);
int Mips3DrcSharedFree(uint8_t* p);		// 0: not from Mips3DrcSharedAlloc
int Mips3DrcMirrorOn();
int Mips3DrcMirrorMap(uint32_t vpn, const uint8_t* host, uint32_t pages, int writable);	// one view: unmapped whole, from vpn
void Mips3DrcMirrorUnmap(uint32_t vpn);
void Mips3DrcMirrorProtect(uint32_t vpn, int writable);

#endif
