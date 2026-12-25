// FinalBurn Neo - Sony PlayStation hardware core
// MIPS R3000A (CW33300) interpreter with COP0, load/branch delay slots,
// plus the on-chip IRQ controller, DMA controller, root counters and
// memory control registers.

#include "psx_internal.h"

// ---------------------------------------------------------------------------
// COP0

#define CP0_BPC			3
#define CP0_BDA			5
#define CP0_TAR			6
#define CP0_DCIC		7
#define CP0_BADA		8
#define CP0_BDAM		9
#define CP0_BPCM		11
#define CP0_SR			12
#define CP0_CAUSE		13
#define CP0_EPC			14
#define CP0_PRID		15

#define SR_IEC			0x00000001
#define SR_ISC			0x00010000
#define SR_BEV			0x00400000
#define SR_CU0			0x10000000
#define SR_CU2			0x40000000

#define EXC_INT			0
#define EXC_ADEL		4
#define EXC_ADES		5
#define EXC_IBE			6
#define EXC_DBE			7
#define EXC_SYS			8
#define EXC_BP			9
#define EXC_RI			10
#define EXC_CPU			11
#define EXC_OVF			12

// root counter mode bits
#define RC_STOP			0x0001
#define RC_RESET		0x0004
#define RC_COUNTTARGET	0x0008
#define RC_IRQTARGET	0x0010
#define RC_IRQOVERFLOW	0x0020
#define RC_REPEAT		0x0040
#define RC_CLC			0x0100
#define RC_DIV			0x0200
#define RC_REACHEDTARGET 0x0800
#define RC_REACHEDFFFF	0x1000

#define RCNT_CLOCK		33868800

// ---------------------------------------------------------------------------
// CPU state

struct psx_cpu_state {
	UINT32 r[32];
	UINT32 hi, lo;
	UINT32 pc;				// address of the next instruction to execute
	UINT32 npc;				// address of the one after that
	UINT32 cp0[32];
	UINT32 ld_reg;			// pending delayed load
	UINT32 ld_val;
	UINT32 delay_slot;		// next instruction to execute is in a branch delay slot
	UINT32 biu;

	UINT32 istat;
	UINT32 imask;

	// memory control
	UINT32 memctrl[9];
	UINT32 ram_config;
	UINT32 com_delay;

	// dma
	UINT32 dma_madr[7];
	UINT32 dma_bcr[7];
	UINT32 dma_chcr[7];
	UINT32 dpcr;
	UINT32 dicr;

	// root counters
	UINT32 rc_count[3];
	UINT32 rc_mode[3];
	UINT32 rc_target[3];
	UINT64 rc_start[3];		// in RCNT_CLOCK ticks
	UINT64 rc_event[3];		// in cpu cycles, ~0 = none
	// SIO0 (pad / memory card port)
	UINT32 sio_stat;		// bit 1 rx ready, bit 2 tx done, bit 7 /ACK, bit 9 irq
	UINT16 sio_mode, sio_ctrl, sio_baud;
	UINT8  sio_rx;			// last byte received
	UINT8  sio_ack;			// the device acknowledged the byte in flight
	UINT32 sio_ack_delay;	// ticks from the end of that byte to its /ACK
	UINT8  sio_rx_next;		// byte in flight
	UINT8  sio_phase;		// 0 idle, 1 byte in flight, 2 waiting for the /ACK pulse
	UINT64 sio_event;		// end of the current SIO0 phase, in cpu cycles, ~0 = none
	UINT64 spu_event;		// next SPU catch-up while its IRQ is enabled, in cpu cycles, ~0 = none
	UINT64 dev_event;		// board device timer (CD-ROM, ...), in cpu cycles, ~0 = none
	UINT64 dma2_event;		// end of the GPU DMA in progress, in cpu cycles, ~0 = none
	UINT64 dma1_event;		// end of the MDEC out DMA in progress, in cpu cycles, ~0 = none
	UINT64 dma4_event;		// end of the SPU write DMA in progress (PsxSetSpuDmaTime()), in cpu cycles, ~0 = none
	UINT64 dma2_gpu_time;	// paced GPU DMA: when the GPU can take the next packet, in cpu cycles
	UINT32 dma2_list;		// paced GPU DMA: next packet of the list, bit 23 set = none
	UINT32 dma2_packets;	// paced GPU DMA: packets sent so far (corrupt list guard)
	INT32 dma2_clip[4];		// paced GPU DMA: the drawing area (x0, y0, x1, y1) seen in the lists
	INT32 dma2_ofs[2];		// paced GPU DMA: the drawing offset seen in the lists

	UINT64 total_cycles;	// absolute
	UINT64 frame_start;		// absolute cycle count at PsxNewFrame()
};

static psx_cpu_state cpu;

// state the recompiled code reads and writes, in one struct so native code can
// reach all of it from a single base register
struct psx_jit_ctx {
	UINT32 m_side_effects;	// idle detection: CPU visible changes (RAM stores that change memory, COP0/2, ...)
	UINT32 m_blk_end_pc;	// set by branches: where execution continues after the delay slot
	INT32  m_blk_have_end;
	UINT32 m_poll_addr[32];	// last RAM load into each register (wait loop detection)
	UINT32 m_poll_val[32];
	UINT8  m_poll_kind[32];	// 0 none, 1 lw, 2 lhu, 3 lh, 4 lbu, 5 lb
	UINT64 m_stop_at;		// min(next_event, run_end): the run loop's only per-instruction limit check
	INT32  m_irq_check;		// an interrupt can be taken now
	UINT32 m_idle_armed_pc;	// loop head reached by the last taken backward branch
	UINT32 m_exit_block;	// recompiled code: block that returned to the interpreter
	INT32  m_budget;		// recompiled code: cycles left before the main loop must look (event / slice end)
	// recompiled code: virtual pc -> native entry of the block starting there,
	// so blocks can jump straight to the next one
	struct { UINT32 pc; UINT32 pad; union { void *p; UINT64 u; } entry; } m_jcache[4096];
};
static psx_jit_ctx jx;
#define side_effects	jx.m_side_effects
#define blk_end_pc		jx.m_blk_end_pc
#define blk_have_end	jx.m_blk_have_end
#define poll_addr		jx.m_poll_addr
#define poll_val		jx.m_poll_val
#define poll_kind		jx.m_poll_kind
#define stop_at			jx.m_stop_at
#define irq_check		jx.m_irq_check
#define idle_armed_pc	jx.m_idle_armed_pc
#define JCACHE_MASK		4095

static UINT8  *psx_ram = NULL;
static UINT32  psx_ram_size = 0;
static UINT32  psx_ram_mask = 0;
static UINT32  psx_ram_window = 0;
static UINT8  *psx_bios = NULL;
static UINT32  psx_bios_mask = 0;
static UINT32  bios_ovl_lo = 0;	// part of the BIOS area that goes to the external handlers instead
static UINT32  bios_ovl_len = 0;
static UINT8  *psx_scratch = NULL;
static UINT8  *psx_spu_regs = NULL;
static UINT16 (*spu_r16)(UINT32) = NULL;	// the SPU, when the board has one (else the registers are plain storage)
static void   (*spu_w16)(UINT32, UINT16) = NULL;
static UINT8  *psx_exp2 = NULL;

static INT32   psx_cpu_hz = 25000000;
static INT32   psx_cycles_per_frame = 25000000 / 60;
static INT32   psx_lines_per_frame = 263;

// idle loop detection: a short backward loop that, on consecutive passes
// through its head, leaves every register unchanged and has made no stores
// other than to the stack is polling for an interrupt/DMA/timer. Such loops
// are fast-forwarded to the next scheduled event or the end of the timeslice.
#define IDLE_SLOTS 4

struct idle_loop {
	UINT32 pc;				// loop head, ~0 = unused
	INT32  valid;			// snapshot below is from a previous pass
	INT32  count;			// consecutive identical passes
	UINT32 side;			// side_effects at the last pass
	UINT64 inst;			// instruction counter at the last pass
	UINT32 regs[32 + 4];
	// wait loop detection: the loop's exit test reads a RAM word that stays the same
	INT32  wvalid;			// previous pass polled wait_addr
	INT32  wcount;			// consecutive passes polling the same unchanged word
	UINT32 waddr;
	UINT32 wext;			// ext_effects at the last pass
	// backoff for busy loops: checking every pass of a loop that is doing real
	// work costs a trip through the main loop each time, so after a run of
	// failed checks the head isn't armed for a while (doubling, capped)
	INT32  miss;			// consecutive checks that matched nothing
	INT32  cool;			// taken branches left before arming again
	INT32  cool_len;
};

static idle_loop idle[IDLE_SLOTS];
static INT32   idle_next = 0;		// round robin replacement
static UINT32  ext_effects = 0;		// I/O and expansion writes, exceptions
static UINT32  idle_branch_pc = 0;	// backward branch that armed idle_armed_pc

// last RAM load into each register: wait loops are recognised by their exit
// test using a value loaded from RAM that never changes

static inline void poll_record(UINT32 reg, UINT32 a, UINT32 val, INT32 kind)
{
	poll_addr[reg] = a;
	poll_val[reg] = val;
	poll_kind[reg] = kind;
}
static INT32   stack_store = 0;	// current store uses $sp as its base

// instruction fetch cache: host pointer for the 4KB page the PC is in
static UINT32  fetch_tag = ~0U;

// cached "an interrupt can be taken now" flag, refreshed whenever SR or CAUSE change
static inline void update_irq_check()
{
	irq_check = (cpu.cp0[CP0_SR] & SR_IEC) && (cpu.cp0[CP0_SR] & cpu.cp0[CP0_CAUSE] & 0xff00);
}
static UINT8  *fetch_ptr = NULL;

// block cache (see "Caching interpreter" below)
static UINT8  *code_line = NULL;	// per 256 byte line of RAM: cached blocks may cover it
static UINT8  *code_shadow = NULL;	// state loads: those lines as they were before
static UINT32 *code_bits = NULL;	// per RAM word: a cached block covers it (only cleared by block_flush)

// writes to data sharing a line with code (common) leave the code alone
static inline INT32 code_word(UINT32 off)
{
	return (code_bits[off >> 7] >> ((off >> 2) & 31)) & 1;
}
static void code_invalidate_line(UINT32 line);
static void block_flush();
static void drc_reset();		// recompiler: drop all native code (with the block cache)

// a RAM byte at offset off was written
static inline void code_written(UINT32 off)
{
	if (code_line[off >> 8] && code_word(off)) code_invalidate_line(off >> 8);
}

static void code_written_range(UINT32 off, UINT32 len)
{
	if (len == 0) return;
	if (len >= psx_ram_size) { off = 0; len = psx_ram_size; }
	off &= psx_ram_mask;
	UINT32 first = off >> 8, last = ((off + len - 1) & psx_ram_mask) >> 8, lines = psx_ram_size >> 8;
	for (UINT32 l = first; ; l = (l + 1) % lines) {
		// (any code word in the line: may drop code the DMA didn't touch, which is safe)
		if (code_line[l] && (code_bits[l << 1] | code_bits[(l << 1) + 1])) code_invalidate_line(l);
		if (l == last) break;
	}
}

// everything derived from the CPU state, but not the compiled code
static void psx_reset_state_caches()
{
	fetch_tag = ~0U;
	for (INT32 i = 0; i < IDLE_SLOTS; i++) idle[i].pc = ~0U;
	idle_armed_pc = ~0U;
	memset(poll_kind, 0, sizeof(poll_kind));
	update_irq_check();
}

static void psx_reset_caches()
{
	psx_reset_state_caches();
	block_flush();
}

static UINT64  next_event = ~(UINT64)0;
static UINT64  run_end = 0;		// end of the current PsxRun() slice

// new delayed load produced by the instruction currently executing
static UINT32  new_ld_reg = 0;
static UINT32  new_ld_val = 0;
static INT32   exc_taken = 0;
static UINT32  cur_pc = 0;
static INT32   cur_in_delay = 0;
static UINT32  next_delay = 0;

static UINT8  (*ext_r8)(UINT32) = NULL;
static UINT16 (*ext_r16)(UINT32) = NULL;
static UINT32 (*ext_r32)(UINT32) = NULL;
static void   (*ext_w8)(UINT32, UINT8) = NULL;
static void   (*ext_w16)(UINT32, UINT16) = NULL;
static void   (*ext_w32)(UINT32, UINT32) = NULL;

static void (*dma_read_cb[7])(UINT32 *, UINT32, INT32);
static void (*dma_write_cb[7])(UINT32 *, UINT32, INT32);

// read-only fast map, 4KB pages over the 0x1f000000-0x1fbfffff expansion area
#define RO_PAGE_SHIFT	12
#define RO_BASE			0x1f000000
#define RO_PAGES		(0x00c00000 >> RO_PAGE_SHIFT)
static UINT8 *ro_map[RO_PAGES];

static void psx_check_irq_line();

// ---------------------------------------------------------------------------
// helpers

static inline UINT32 rd_le32(const UINT8 *p) { return *(const UINT32 *)p; }
static inline void   wr_le32(UINT8 *p, UINT32 d) { *(UINT32 *)p = d; }
static inline UINT16 rd_le16(const UINT8 *p) { return *(const UINT16 *)p; }
static inline void   wr_le16(UINT8 *p, UINT16 d) { *(UINT16 *)p = d; }

static inline UINT64 cycles_to_ticks(UINT64 c)
{
	return (c * (UINT64)RCNT_CLOCK) / (UINT64)psx_cpu_hz;
}

static inline UINT64 ticks_to_cycles_ceil(UINT64 t)
{
	return (t * (UINT64)psx_cpu_hz + RCNT_CLOCK - 1) / (UINT64)RCNT_CLOCK;
}

static inline UINT64 current_cycle()
{
	return cpu.total_cycles;
}

// ---------------------------------------------------------------------------
// IRQ controller

void PsxSetIRQ(INT32 nSource)
{
	cpu.istat |= 1 << nSource;
	psx_check_irq_line();
}

static void psx_check_irq_line()
{
	if (cpu.istat & cpu.imask & 0x7ff)
		cpu.cp0[CP0_CAUSE] |= 0x400;
	else
		cpu.cp0[CP0_CAUSE] &= ~0x400;
	update_irq_check();
}

// ---------------------------------------------------------------------------
// Root counters

static void rcnt_recalc_next_event()
{
	next_event = ~(UINT64)0;
	for (INT32 i = 0; i < 3; i++)
		if (cpu.rc_event[i] < next_event) next_event = cpu.rc_event[i];
	if (cpu.dma2_event < next_event) next_event = cpu.dma2_event;
	if (cpu.dma1_event < next_event) next_event = cpu.dma1_event;
	if (cpu.dma4_event < next_event) next_event = cpu.dma4_event;
	if (cpu.sio_event < next_event) next_event = cpu.sio_event;
	if (cpu.spu_event < next_event) next_event = cpu.spu_event;
	if (cpu.dev_event < next_event) next_event = cpu.dev_event;
	stop_at = (next_event < run_end) ? next_event : run_end;
}

static INT32 rcnt_divider(INT32 n)
{
	if (n == 0 && (cpu.rc_mode[0] & RC_CLC)) return 5;
	if (n == 1 && (cpu.rc_mode[1] & RC_CLC)) return 2150;
	if (n == 2 && (cpu.rc_mode[2] & RC_DIV)) return 8;
	return 1;
}

static UINT32 rcnt_current(INT32 n)
{
	if (cpu.rc_mode[n] & RC_STOP) return cpu.rc_count[n];

	UINT64 now = cycles_to_ticks(current_cycle());
	UINT64 cur = (now - cpu.rc_start[n]) / rcnt_divider(n) + cpu.rc_count[n];

	if (cur > 0xffff) {
		cpu.rc_count[n] = (UINT32)(cur & 0xffff);
		cpu.rc_start[n] = now;
		cpu.rc_mode[n] |= RC_REACHEDFFFF;
		cur &= 0xffff;
	}

	return (UINT32)cur;
}

static UINT32 rcnt_target(INT32 n)
{
	if (cpu.rc_mode[n] & (RC_COUNTTARGET | RC_IRQTARGET)) return cpu.rc_target[n];
	return 0x10000;
}

static void rcnt_adjust(INT32 n)
{
	if (cpu.rc_mode[n] & RC_STOP) {
		cpu.rc_event[n] = ~(UINT64)0;
	} else {
		INT32 duration = (INT32)rcnt_target(n) - (INT32)rcnt_current(n);
		if (duration < 1) {
			duration += 0x10000;
			if (cpu.rc_mode[n] & RC_COUNTTARGET)
				cpu.rc_mode[n] |= RC_REACHEDTARGET;
			else
				cpu.rc_mode[n] |= RC_REACHEDFFFF;
		}

		UINT64 now_ticks = cycles_to_ticks(current_cycle());
		UINT64 ev = ticks_to_cycles_ceil(now_ticks + (UINT64)duration * rcnt_divider(n));
		if (ev <= current_cycle()) ev = current_cycle() + 1;
		cpu.rc_event[n] = ev;
	}

	rcnt_recalc_next_event();
}

static void rcnt_fire(INT32 n)
{
	UINT64 now = cycles_to_ticks(current_cycle());

	if (cpu.rc_mode[n] & RC_COUNTTARGET)
		cpu.rc_mode[n] |= RC_REACHEDTARGET;
	else
		cpu.rc_mode[n] |= RC_REACHEDFFFF;

	cpu.rc_count[n] = 0;
	cpu.rc_start[n] = now;
	cpu.rc_event[n] = ~(UINT64)0;

	if (cpu.rc_mode[n] & RC_REPEAT)
		rcnt_adjust(n);
	else
		rcnt_recalc_next_event();

	if (cpu.rc_mode[n] & (RC_IRQOVERFLOW | RC_IRQTARGET))
		PsxSetIRQ(PSX_IRQ_RCNT0 + n);
}

static void dma_finished(INT32 ch);
static void dma_gpu_paced_run();
static void sio_event_fire();
static void (*dev_event_cb)() = NULL;
static UINT32 spu_dma_ticks = 0;	// see PsxSetSpuDmaTime()

static void process_events()
{
	UINT64 now = current_cycle();
	for (INT32 i = 0; i < 3; i++) {
		if (cpu.rc_event[i] <= now) rcnt_fire(i);
	}
	if (cpu.dma2_event <= now) {
		cpu.dma2_event = ~(UINT64)0;
		if (!(cpu.dma2_list & 0x800000)) {
			dma_gpu_paced_run();	// more packets
		} else {
			rcnt_recalc_next_event();
			dma_finished(2);
		}
	}
	if (cpu.dma1_event <= now) {
		cpu.dma1_event = ~(UINT64)0;
		rcnt_recalc_next_event();
		dma_finished(1);
	}
	if (cpu.dma4_event <= now) {
		cpu.dma4_event = ~(UINT64)0;
		rcnt_recalc_next_event();
		dma_finished(4);
	}
	if (cpu.sio_event <= now) {
		cpu.sio_event = ~(UINT64)0;
		rcnt_recalc_next_event();
		sio_event_fire();
	}
	if (cpu.dev_event <= now) {
		cpu.dev_event = ~(UINT64)0;
		rcnt_recalc_next_event();
		if (dev_event_cb) dev_event_cb();
	}
	if (cpu.spu_event <= now) {
		cpu.spu_event = ~(UINT64)0;
		rcnt_recalc_next_event();
		PsxSpuPoll();
	}
}

static UINT32 rcnt_read(INT32 n, INT32 reg)
{
	switch (reg) {
		case 0: return rcnt_current(n);
		case 1: {
			UINT32 d = cpu.rc_mode[n];
			cpu.rc_mode[n] &= ~(RC_REACHEDFFFF | RC_REACHEDTARGET);
			return d;
		}
		case 2: return cpu.rc_target[n];
	}
	return 0;
}

static void rcnt_write(INT32 n, INT32 reg, UINT32 data)
{
	UINT64 now = cycles_to_ticks(current_cycle());

	switch (reg) {
		case 0:
			cpu.rc_count[n] = data & 0xffff;
			cpu.rc_start[n] = now;
		break;

		case 1:
			// writing the mode restarts the count from 0 (Tekken 3 sets up its
			// frame timer this way from vblank: kept, the count first runs on
			// through 0xffff and the timer comes ~180 lines late, with the
			// drawing it starts still going when the frame is shown)
			rcnt_current(n);	// (latches a pending wrap into the reached-0xffff flag)
			cpu.rc_count[n] = 0;
			cpu.rc_start[n] = now;
			if (data & RC_RESET) data &= ~(RC_RESET | RC_STOP);
			data &= ~(RC_REACHEDFFFF | RC_REACHEDTARGET);
			cpu.rc_mode[n] = data | (cpu.rc_mode[n] & (RC_REACHEDFFFF | RC_REACHEDTARGET));
		break;

		case 2:
			cpu.rc_target[n] = data & 0xffff;
		break;

		default:
			return;
	}

	rcnt_adjust(n);
}

// ---------------------------------------------------------------------------
// DMA controller

static void dma_interrupt_update()
{
	UINT32 n_int  = (cpu.dicr >> 24) & 0x7f;
	UINT32 n_mask = (cpu.dicr >> 16) & 0xff;

	if ((n_mask & 0x80) && (n_int & n_mask)) {
		cpu.dicr |= 0x80000000;
		PsxSetIRQ(PSX_IRQ_DMA);
	}
	cpu.dicr &= 0x00ffffff | (cpu.dicr << 8);
}

static void dma_finished(INT32 ch)
{
	cpu.dma_chcr[ch] &= ~((1 << 24) | (1 << 28));
	cpu.dicr |= 1 << (24 + ch);
	dma_interrupt_update();
}

#ifndef DMA_GPU_CYCLES_PER_WORD
#define DMA_GPU_CYCLES_PER_WORD	1
#endif
#define DMA_GPU_NODE_CYCLES		10	// reading a packet's header
// At least as long as MAME's 500 ticks of 33.8688MHz after the end of the list.
// ptblank3's intro movie needs the completion interrupt (and with it libgpu's
// DrawSync callback) to come only after the code following its DrawOTag() has
// run: else it clears the "drawn" flag the callback just set, only swaps
// buffers every other frame, and always shows the buffer that isn't drawn.
// (the arcade boards only, see the end of dma_gpu_paced_run() for the console)
#define DMA_GPU_MIN_CYCLES		((UINT64)500 * psx_cpu_hz / 33868800)

static INT32 dma_gpu_linked_list(UINT32 addr)
{
	INT32 words = 0;
	UINT32 *ram32 = (UINT32 *)psx_ram;
	INT32 limit = 0x100000; // sanity guard against corrupt lists

	// a list that loops back on itself would never end (raystorm, psyforce, aerofgts make
	// those now and then): stop at the first node seen twice (Brent's cycle detection)
	UINT32 tortoise = ~0U;
	INT32 power = 1, lam = 0;

	addr &= 0xffffff;
	while (!(addr & 0x800000) && limit-- > 0) {
		addr &= psx_ram_mask & ~3;
		if (addr == tortoise) break;
		if (++lam == power) { tortoise = addr; power <<= 1; lam = 0; }

		UINT32 header = ram32[addr >> 2];
		INT32 size = header >> 24;
		if (size) PsxGpuDmaWrite(ram32, addr + 4, size, psx_ram_mask);
		words += size + 1;

		addr = header & 0xffffff;
	}
	cpu.dma_madr[2] = 0x00ffffff;
	return words;
}

// Paced linked-list GPU DMA (all boards, unless turned off). The GPU takes its packets as it gets
// to them, at roughly the speed it draws them, so the CPU can still change a
// primitive late in a list it has already started sending: R-Type Delta sets
// the positions of its new text after its DrawOTag(), and sent at once they
// would be stale (flashing shards from old data behind the memory card box).
static INT32 gpu_dma_paced = 1;
static INT32 gpu_console_fill = 0;	// the console's fill rates (see gpu_packet_cost)

void PsxSetGpuConsoleFillRate(INT32 nEnable)
{
	gpu_console_fill = nEnable ? 1 : 0;
}

void PsxSetGpuDmaPaced(INT32 nEnable)
{
	gpu_dma_paced = nEnable ? 1 : 0;
}

static void (*gpu_packet_cb)(UINT32 *ram32, UINT32 addr, INT32 size) = NULL;

void PsxSetGpuDmaPacketHook(void (*pCb)(UINT32 *ram32, UINT32 addr, INT32 size))
{
	gpu_packet_cb = pCb;
}

static inline INT32 gpu_sx(UINT32 w) { return (INT32)(w << 21) >> 21; }
static inline INT32 gpu_sy(UINT32 w) { return (INT32)(w << 5) >> 21; }

// pixels of a box (before the drawing offset) inside the drawing area
static UINT64 gpu_clipped_area(INT32 x0, INT32 y0, INT32 x1, INT32 y1)
{
	x0 += cpu.dma2_ofs[0]; x1 += cpu.dma2_ofs[0];
	y0 += cpu.dma2_ofs[1]; y1 += cpu.dma2_ofs[1];
	if (x0 < cpu.dma2_clip[0]) x0 = cpu.dma2_clip[0];
	if (y0 < cpu.dma2_clip[1]) y0 = cpu.dma2_clip[1];
	if (x1 > cpu.dma2_clip[2]) x1 = cpu.dma2_clip[2];
	if (y1 > cpu.dma2_clip[3]) y1 = cpu.dma2_clip[3];
	if (x1 < x0 || y1 < y0) return 0;
	return (UINT64)(x1 - x0 + 1) * (y1 - y0 + 1);
}

// the time (cpu cycles) the GPU takes for the commands in one packet: a rough
// fill rate model, as the GPU's clock runs at about 1.6x a 33.8688MHz CPU's
// (the GPU keeps its speed whatever rate the CPU runs at here: see the end)
static UINT32 gpu_packet_cost(const UINT32 *ram32, UINT32 addr, INT32 size)
{
	UINT32 cost = size;
	INT32 i = 0;
	const UINT32 gstat = PsxGpuReadStatus();
	const INT32 field_skip = (gstat & (1 << 22)) && (gstat & (1 << 19)) && !(gstat & (1 << 10));

	#define PW(n) ram32[((addr + (UINT32)(i + (n)) * 4) & psx_ram_mask) >> 2]
	while (i < size) {
		const UINT32 c = PW(0) >> 24;
		INT32 len = 1;
		UINT64 px = 0;

		if (c >= 0x20 && c < 0x40) {
			const INT32 nv = (c & 8) ? 4 : 3, tex = (c >> 2) & 1, g = (c >> 4) & 1;
			const INT32 stride = 1 + tex + g;
			len = 1 + nv * (1 + tex) + (g ? nv - 1 : 0);
			INT32 x0 = 0x7fff, x1 = -0x7fff, y0 = 0x7fff, y1 = -0x7fff;
			for (INT32 v = 0; v < nv; v++) {
				const UINT32 w = PW(1 + v * stride);
				const INT32 x = gpu_sx(w), y = gpu_sy(w);
				if (x < x0) x0 = x;
				if (x > x1) x1 = x;
				if (y < y0) y0 = y;
				if (y > y1) y1 = y;
			}
			// the GPU skips polygons wider than 1023 or taller than 511
			if (x1 - x0 < 1024 && y1 - y0 < 512) {
				const INT32 full = (x1 - x0 + 1) * (y1 - y0 + 1);
				const INT32 semi = (c >> 1) & 1;
				px = gpu_clipped_area(x0, y0, x1, y1);
				if (nv == 3 || px * 2 < (UINT64)full) px >>= 1;		// triangles, or clipped quads: about half the box
				if (gpu_console_fill) {
					// per pixel: 1 cycle shaded or textured, 0.5 flat (0.75 blended)
					px = (px * ((tex | g) ? 4 : (semi ? 3 : 2))) >> 2;
				} else {
					// the arcade boards' games want it quicker (Ehrgeiz stops drawing at
					// vblank: with the above its fighters and HUD flicker)
					px = (px * (2 + tex + semi)) >> 2;
				}
			}
		}
		else if (c >= 0x40 && c < 0x60) {
			if (c & 8) {	// polyline: up to the terminator
				const INT32 step = (c & 0x10) ? 2 : 1;
				len = 1 + step;		// first vertex
				while (i + len < size) {
					const UINT32 w = PW(len);
					if ((w & 0xf000f000) == 0x50005000) { len++; break; }
					len += step;
				}
			} else {
				len = (c & 0x10) ? 4 : 3;
			}
			px = 64;
		}
		else if (c >= 0x60 && c < 0x80) {
			const INT32 sz = (c >> 3) & 3, tex = (c >> 2) & 1;
			len = 2 + tex + (sz == 0);
			INT32 w = 1, h = 1;
			if (sz == 0) { const UINT32 d = PW(2 + tex); w = d & 0x3ff; h = (d >> 16) & 0x1ff; }
			else if (sz == 2) w = h = 8;
			else if (sz == 3) w = h = 16;
			if (w && h) {
				// (its position wraps to 11 bits with the offset added, unlike a polygon's)
				const INT32 x = gpu_sx(gpu_sx(PW(1)) + cpu.dma2_ofs[0]) - cpu.dma2_ofs[0];
				const INT32 y = gpu_sx(gpu_sy(PW(1)) + cpu.dma2_ofs[1]) - cpu.dma2_ofs[1];
				const INT32 semi = (c >> 1) & 1;
				px = (gpu_clipped_area(x, y, x + w - 1, y + h - 1) * (gpu_console_fill ? (tex ? 4 : (semi ? 3 : 2)) : (2 + tex + semi))) >> 2;
			}
		}
		else if (c == 0x02) {
			len = 3;
			const UINT32 d = PW(2);
			px = ((UINT64)(d & 0x3ff) * ((d >> 16) & 0x1ff)) >> 3;
		}
		else if (c >= 0x80 && c < 0xa0) {
			len = 4;
			const UINT32 d = PW(3);
			px = (UINT64)(d & 0x3ff) * ((d >> 16) & 0x1ff);
		}
		else if (c == 0xe3) {
			const UINT32 d = PW(0);
			cpu.dma2_clip[0] = d & 0x3ff; cpu.dma2_clip[1] = (d >> 10) & 0x1ff;
		}
		else if (c == 0xe4) {
			const UINT32 d = PW(0);
			cpu.dma2_clip[2] = d & 0x3ff; cpu.dma2_clip[3] = (d >> 10) & 0x1ff;
		}
		else if (c == 0xe5) {
			const UINT32 d = PW(0);
			cpu.dma2_ofs[0] = (INT32)(d << 21) >> 21; cpu.dma2_ofs[1] = (INT32)(d << 10) >> 21;
		}
		else if (c >= 0xa0 && c < 0xe0) {
			len = 3;
			if (c < 0xc0) {
				const UINT32 d = PW(2);
				len += ((d & 0x3ff) * ((d >> 16) & 0x1ff) + 1) >> 1;
			}
		}
		#undef PW

		// 480 line interlaced, not drawing to the displayed field: the GPU only
		// draws every other line (Rat Attack's title screen needs the time saved)
		if (px && field_skip && c >= 0x20 && c < 0x80) px >>= 1;

		cost += (UINT32)(px > 0x100000 ? 0x100000 : px);
		i += len;
	}

	// in cycles of the CPU as it runs here (System 10 / 12 at 25MHz, the console
	// at 22.58MHz unless the fast CPU dip is on): taken as 33.8688MHz cycles, the
	// GPU was 1.35 - 1.5x too slow, and Ehrgeiz, Gamshara and Star Trigon saw
	// their frames still drawing at vblank (Ehrgeiz stops them there: the
	// fighters and HUD flicker, the others show every other frame half drawn)
	return (UINT32)(((UINT64)cost * psx_cpu_hz) / 33868800);
}

// sends the packets whose turn has come, then waits for the next one (or the end)
static void dma_gpu_paced_run()
{
	UINT32 *ram32 = (UINT32 *)psx_ram;
	const UINT64 now = current_cycle();

	if (cpu.dma2_gpu_time < now) cpu.dma2_gpu_time = now;
	UINT64 last_sent = cpu.dma2_gpu_time;	// when the last packet went to the GPU
	INT32 last_size = 0;

	while (!(cpu.dma2_list & 0x800000) && cpu.dma2_gpu_time <= now) {
		const UINT32 addr = cpu.dma2_list & psx_ram_mask & ~3;
		last_sent = cpu.dma2_gpu_time;
		const UINT32 header = ram32[addr >> 2];
		const INT32 size = header >> 24;
		UINT32 next = header & 0xffffff;
		last_size = size;

		if (size) {
			if (gpu_packet_cb) gpu_packet_cb(ram32, addr + 4, size);
			PsxGpuDmaWrite(ram32, addr + 4, size, psx_ram_mask);
			cpu.dma2_gpu_time += gpu_packet_cost(ram32, addr + 4, size);
		}
		cpu.dma2_gpu_time += DMA_GPU_CYCLES_PER_WORD;

		if (!(next & 0x800000) && (next & psx_ram_mask & ~3) == addr) next = 0xffffff;	// self loop
		if (++cpu.dma2_packets >= 0x100000) next = 0xffffff;							// corrupt list
		cpu.dma2_list = next;
	}

	if (cpu.dma2_list & 0x800000) {
		// the channel is done once the last packet is in the GPU's FIFO: the
		// GPU still draws it after that (GPUSTAT shows it busy meanwhile, see
		// dma2_gpu_time). CTR's libgpu only waits for GPUSTAT when the channel
		// is idle: else it queues the call, keeping a pointer to the caller's
		// stack (its packet is gone when the queue gets to it).
		cpu.dma_madr[2] = 0x00ffffff;
		cpu.dma2_list = 0xffffff;

		// On the console it's no longer than it takes to get there: CTR (Europe)
		// calls DrawOTag() with a list on the stack right after clearing the vram
		// (3 words). With the channel still busy it was queued, and by its turn
		// the stack had other things: garbage commands, one of them an upload over
		// the whole vram.
		cpu.dma2_event = last_sent + (gpu_console_fill ? (UINT64)(DMA_GPU_NODE_CYCLES + last_size * DMA_GPU_CYCLES_PER_WORD) : DMA_GPU_MIN_CYCLES);
	} else {
		cpu.dma_madr[2] = cpu.dma2_list;
		cpu.dma2_event = cpu.dma2_gpu_time;
	}
	rcnt_recalc_next_event();
}

static void dma_start(INT32 ch)
{
	UINT32 chcr = cpu.dma_chcr[ch];
	UINT32 *ram32 = (UINT32 *)psx_ram;

	if (!(chcr & (1 << 24))) return;
	if (!(cpu.dpcr & (1 << (3 + ch * 4)))) return;

	UINT32 address = cpu.dma_madr[ch] & psx_ram_mask & ~3;
	INT32 sync = (chcr >> 9) & 3;
	INT32 from_ram = chcr & 1;

	// burst mode waits for the manual start trigger, except on OTC/PIO
	if (sync == 0 && !(chcr & (1 << 28)) && ch != 6 && ch != 5 && ch != 3) {
		// start mode 0 transfers immediately(?)
	}

	INT32 size;
	if (sync == 1) {
		UINT32 ba = cpu.dma_bcr[ch] >> 16;
		if (ba == 0) ba = 0x10000;
		size = (cpu.dma_bcr[ch] & 0xffff) * ba;
	} else if (sync == 0 && ch != 5) {
		size = cpu.dma_bcr[ch] & 0xffff;
		if (size == 0) size = 0x10000;
	} else {
		// ch5 (PIO) passes the whole block control register(?)
		size = cpu.dma_bcr[ch];
		if (size == 0) size = 0x10000;	// a word count of 0 means 0x10000 (toukon3 title screen)
	}

	switch (ch)
	{
		case 0: // MDEC in
			if (from_ram) PsxMdecDmaWrite(ram32, address, size, psx_ram_mask);
		break;

		case 1: // MDEC out
			if (!from_ram) {
				PsxMdecDmaRead(ram32, address, size, psx_ram_mask);
				code_written_range(address, size * 4);

				// The data is there at once, but the channel stays busy for a while,
				// as the MDEC takes time to decode. Soul Edge starts the transfer
				// before it enables the channel's interrupt in DICR, and only moves
				// on with its intro movie once that interrupt comes.
				cpu.dma1_event = cpu.total_cycles + DMA_GPU_MIN_CYCLES + (UINT64)size * DMA_GPU_CYCLES_PER_WORD;
				rcnt_recalc_next_event();
				return;
			}
		break;

		case 2: // GPU
			if (sync == 2 || from_ram) {
				if (sync == 2) {
					if (gpu_dma_paced) {
						cpu.dma2_list = cpu.dma_madr[2] & 0xffffff;
						cpu.dma2_packets = 0;
						// (after what the GPU is still drawing)
						if (cpu.dma2_gpu_time < current_cycle()) cpu.dma2_gpu_time = current_cycle();
						dma_gpu_paced_run();
						return;
					}

					INT32 words = dma_gpu_linked_list(cpu.dma_madr[2]);

					// The GPU gets the list now, but the channel stays busy for about
					// as long as the transfer takes. sws99 relies on this: its vblank
					// callback must see the frame it just kicked still being sent, or
					// it loses sync with the interlace field and never leaves the IRQ.
					// Block transfers stay instant: the MDEC is instant too, and FMVs
					// (ptblank2) reuse one buffer for every column they upload.
					cpu.dma2_event = cpu.total_cycles + DMA_GPU_MIN_CYCLES + (UINT64)words * DMA_GPU_CYCLES_PER_WORD;
					rcnt_recalc_next_event();
					return;
				}
				PsxGpuDmaWrite(ram32, address, size, psx_ram_mask);
				if (sync == 1) cpu.dma_madr[2] = (address + size * 4) & 0xffffff;
			} else {
				PsxGpuDmaRead(ram32, address, size, psx_ram_mask);
				code_written_range(address, size * 4);
				if (sync == 1) cpu.dma_madr[2] = (address + size * 4) & 0xffffff;
			}
		break;

		case 6: // OTC (reverse clear)
		{
			INT32 n = cpu.dma_bcr[6] & 0xffff;
			if (n == 0) n = 0x10000;
			code_written_range((address - (n - 1) * 4) & psx_ram_mask, n * 4);
			n--;
			while (n > 0) {
				UINT32 next = (address - 4) & 0xffffff;
				ram32[(address & psx_ram_mask) >> 2] = next;
				address = next;
				n--;
			}
			ram32[(address & psx_ram_mask) >> 2] = 0xffffff;
		}
		break;

		default: // generic device channels (3: CD/PIO, 4: SPU, 5: PIO)
			if (chcr == 0x01000000 || chcr == 0x01000200) {
				if (dma_read_cb[ch]) dma_read_cb[ch](ram32, address, size);
				code_written_range(address, (UINT32)size * 4);
			} else if ((chcr & 0xffbffeff) == 0x11000000) {
				INT32 n = cpu.dma_bcr[ch] >> 16;
				if (n < 1) n = 1;
				if (cpu.dma_bcr[ch] & 0xffff) n *= (cpu.dma_bcr[ch] & 0xffff);
				else n = 0x10000;
				if (dma_read_cb[ch]) dma_read_cb[ch](ram32, address, n);
				code_written_range(address, (UINT32)n * 4);
			} else if (from_ram) {
				if (dma_write_cb[ch]) dma_write_cb[ch](ram32, address, size);
				if (ch == 4 && spu_dma_ticks) {
					// the channel stays busy for a while (see PsxSetSpuDmaTime())
					cpu.dma4_event = current_cycle() + ticks_to_cycles_ceil(spu_dma_ticks);
					rcnt_recalc_next_event();
					return;
				}
			} else {
				if (dma_read_cb[ch]) dma_read_cb[ch](ram32, address, size);
				code_written_range(address, (UINT32)size * 4);
			}
		break;
	}

	dma_finished(ch);
}

static UINT32 dma_read(UINT32 offs)
{
	INT32 ch = (offs >> 4) & 7;
	INT32 reg = (offs >> 2) & 3;

	if (ch < 7) {
		switch (reg) {
			case 0: return cpu.dma_madr[ch];
			case 1: return cpu.dma_bcr[ch];
			default: return cpu.dma_chcr[ch];
		}
	}

	if (reg == 0) return cpu.dpcr;
	if (reg == 1) return cpu.dicr;
	return 0;
}

static void dma_write(UINT32 offs, UINT32 data)
{
	INT32 ch = (offs >> 4) & 7;
	INT32 reg = (offs >> 2) & 3;

	if (ch < 7) {
		switch (reg) {
			case 0: cpu.dma_madr[ch] = data & 0xffffff; break;
			case 1: cpu.dma_bcr[ch] = data; break;
			default:
				if (ch == 4 && cpu.dma4_event != ~(UINT64)0) {
					// stopped, or restarted before the end of the last transfer
					cpu.dma4_event = ~(UINT64)0;
					rcnt_recalc_next_event();
					if (data & (1 << 24)) dma_finished(4);
				}
				if (ch == 1 && cpu.dma1_event != ~(UINT64)0) {
					// stopped, or restarted before the end of the last transfer
					cpu.dma1_event = ~(UINT64)0;
					rcnt_recalc_next_event();
					if (data & (1 << 24)) dma_finished(1);
				}
				cpu.dma_chcr[ch] = data;
				if (ch == 2 && cpu.dma2_event != ~(UINT64)0 && !(data & (1 << 24))) {
					cpu.dma2_event = ~(UINT64)0;	// stopped
					cpu.dma2_list = 0xffffff;
					rcnt_recalc_next_event();
				}
				dma_start(ch);
			break;
		}
		return;
	}

	if (reg == 0) {
		cpu.dpcr = data;
	} else if (reg == 1) {
		cpu.dicr = (cpu.dicr & 0x80000000) | (cpu.dicr & ~data & 0x7f000000) | (data & 0x00ff803f);

		if ((cpu.dicr & 0x80000000) && (cpu.dicr & 0x7f000000) == 0)
			cpu.dicr &= ~0x80000000;
	}
}

// ---------------------------------------------------------------------------
// SIO0: the pad / memory card port. The board supplies the devices: each byte
// sent while a port is selected goes to sio_xfer_cb(), which returns the byte
// that comes back and whether the device pulses /ACK (wants another byte).

static UINT8 (*sio_xfer_cb)(INT32 port, UINT8 data, INT32 *ack) = NULL;
static void  (*sio_select_cb)(INT32 port, INT32 selected) = NULL;
static INT32 sio_raw = 0;	// every byte goes to sio_xfer_cb(), selected or not (ZN)

#define SIO_ACK_DELAY	338		// RCNT_CLOCK ticks between the end of a byte and /ACK (~10us)
#define SIO_ACK_LENGTH	96		// length of the /ACK pulse

static INT32 sio_port() { return (cpu.sio_ctrl >> 13) & 1; }
static INT32 sio_selected() { return (cpu.sio_ctrl & 0x0002) != 0; }

// while the SPU's IRQ is enabled, the SPU is brought up to date every 16 of its
// samples (~0.36ms), so an IRQ from a voice reaching the IRQ address comes on
// time, not only when the CPU next touches the SPU (streamed music refills its
// buffers from that IRQ)
#define SPU_POLL_TICKS	(16 * 768)

void PsxSpuSchedulePoll(INT32 nEnable)
{
	if (nEnable) {
		if (cpu.spu_event == ~(UINT64)0) cpu.spu_event = current_cycle() + ticks_to_cycles_ceil(SPU_POLL_TICKS);
	} else {
		cpu.spu_event = ~(UINT64)0;
	}
	rcnt_recalc_next_event();
}

static void sio_schedule(UINT64 ticks)
{
	cpu.sio_event = current_cycle() + ticks_to_cycles_ceil(ticks);
	rcnt_recalc_next_event();
}

static void sio_event_fire()
{
	switch (cpu.sio_phase) {
		case 1:	// the byte is through
			cpu.sio_rx = cpu.sio_rx_next;
			cpu.sio_stat |= 0x0006;
			if (cpu.sio_ack) {
				cpu.sio_phase = 2;
				sio_schedule(cpu.sio_ack_delay ? cpu.sio_ack_delay : SIO_ACK_DELAY);
			} else {
				cpu.sio_phase = 0;
			}
		break;

		case 2:	// /ACK pulse
			cpu.sio_stat |= 0x0080;
			if (cpu.sio_ctrl & 0x1000) {
				cpu.sio_stat |= 0x0200;
				PsxSetIRQ(PSX_IRQ_SIO0);
			}
			cpu.sio_phase = 3;
			sio_schedule(SIO_ACK_LENGTH);
		break;

		case 3:	// end of the pulse
			cpu.sio_stat &= ~0x0080;
			cpu.sio_phase = 0;
		break;
	}
}

static void sio_tx(UINT8 data)
{
	INT32 ack = 0;
	UINT8 rx = 0xff;

	if ((sio_raw || sio_selected()) && sio_xfer_cb) rx = sio_xfer_cb(sio_port(), data, &ack);

	cpu.sio_rx_next = rx;
	cpu.sio_ack = ack ? 1 : 0;
	cpu.sio_ack_delay = (ack > 1) ? ack : 0;
	cpu.sio_stat &= ~0x0086;
	cpu.sio_phase = 1;

	static const INT32 factor[4] = { 1, 1, 16, 64 };
	UINT64 ticks = (UINT64)(cpu.sio_baud ? cpu.sio_baud : 0x88) * factor[cpu.sio_mode & 3] * 8;
	sio_schedule(ticks);
}

static void sio_ctrl_write(UINT16 data)
{
	const INT32 was_selected = sio_selected();
	const INT32 old_port = sio_port();

	if (data & 0x0040) {	// reset
		cpu.sio_ctrl = 0;
		cpu.sio_mode = 0;
		cpu.sio_stat = 0x0005;
		cpu.sio_phase = 0;
		cpu.sio_event = ~(UINT64)0;
		rcnt_recalc_next_event();
		if (was_selected && sio_select_cb) sio_select_cb(old_port, 0);
		return;
	}

	if (data & 0x0010) cpu.sio_stat &= ~0x0200;	// acknowledge the irq

	cpu.sio_ctrl = data & ~0x0050;

	if (sio_select_cb) {
		if (was_selected && (!sio_selected() || sio_port() != old_port)) sio_select_cb(old_port, 0);
		if (sio_selected() && (!was_selected || sio_port() != old_port)) sio_select_cb(sio_port(), 1);
	}
}

void PsxSetSio0Handlers(UINT8 (*xfer)(INT32 port, UINT8 data, INT32 *ack), void (*select)(INT32 port, INT32 selected))
{
	sio_xfer_cb = xfer;
	sio_select_cb = select;
}

void PsxSetSio0Raw(INT32 nEnable)
{
	sio_raw = nEnable ? 1 : 0;
}

void PsxSio0Ack(INT64 nDelay)
{
	if (cpu.sio_phase != 0) return;	// a byte or a pulse is under way

	cpu.sio_phase = 2;
	sio_schedule(nDelay > 0 ? nDelay : 1);
}

// ---------------------------------------------------------------------------
// Board device timer and CD-ROM registers (0x1f801800 - 0x1f801803)

static UINT8 (*cd_r8)(INT32 reg) = NULL;
static void  (*cd_w8)(INT32 reg, UINT8 data) = NULL;

static inline INT32 is_cdrom(UINT32 p) { return cd_r8 && (p & 0xfffffff0) == 0x1f801800; }

void PsxSetCdromHandlers(UINT8 (*r8)(INT32 reg), void (*w8)(INT32 reg, UINT8 data))
{
	cd_r8 = r8;
	cd_w8 = w8;
}

// An interrupt that arrives while the cpu is at nStart - nEnd (inclusive) turns
// them all off instead (I_MASK = 0). For games started with the loader's still
// on, whose start code then clears the memory with the loader's handler in it.
static UINT32 irq_off_start = 0;
static UINT32 irq_off_end = 0;

void PsxSetIrqOffLoop(UINT32 nStart, UINT32 nEnd)
{
	irq_off_start = nStart;
	irq_off_end = nEnd;
}

void PsxSetSpuDmaTime(UINT32 nTicks)
{
	spu_dma_ticks = nTicks;
}

void PsxSetDeviceEventCallback(void (*fn)())
{
	dev_event_cb = fn;
}

void PsxScheduleDeviceEvent(INT64 nTicks)
{
	if (nTicks < 0) {
		cpu.dev_event = ~(UINT64)0;
	} else {
		cpu.dev_event = current_cycle() + ticks_to_cycles_ceil((UINT64)nTicks);
	}
	rcnt_recalc_next_event();
}

UINT64 PsxGetTicks()
{
	return cycles_to_ticks(current_cycle());
}

// ---------------------------------------------------------------------------
// Internal I/O (0x1f801000 - 0x1f802fff)

static UINT32 ram_window_from_config()
{
	switch ((cpu.ram_config >> 8) & 0xf) {
		case 0x0: case 0x1: return 0x0100000;
		case 0x4: case 0x8: case 0x9: return 0x0200000;
		case 0x2: case 0x3: case 0x5: case 0x6: case 0xc: return 0x0400000;
		case 0x7: case 0xa: case 0xb: case 0xd: case 0xe: return 0x0800000;
		case 0xf: return 0x1000000;
	}
	return 0x0400000;
}

static UINT32 io_read32(UINT32 p)
{
	UINT32 offs = p & 0xffc;

	if ((p & 0xfffff000) == 0x1f801000) {
		// 0x1f801000 - 0x1f801fff
		if (offs < 0x024) return cpu.memctrl[offs >> 2];
		if (offs >= 0x040 && offs < 0x060) {
			// SIO0, and a stub SIO1 (tx ready / empty, nothing attached)
			if (offs == 0x040) {
				UINT8 d = (cpu.sio_stat & 0x0002) ? cpu.sio_rx : 0xff;
				cpu.sio_stat &= ~0x0002;
				return d * 0x01010101;
			}
			if (offs == 0x044) return cpu.sio_stat | 0x0001;
			if (offs == 0x048) return cpu.sio_mode | ((UINT32)cpu.sio_ctrl << 16);
			if (offs == 0x04c) return (UINT32)cpu.sio_baud << 16;
			if (offs == 0x054) return 0x00000005;
			return 0;
		}
		if (offs == 0x060) return cpu.ram_config;
		if (offs == 0x070) return cpu.istat;
		if (offs == 0x074) return cpu.imask;
		if (offs >= 0x080 && offs < 0x100) return dma_read(offs - 0x080);
		if (offs >= 0x100 && offs < 0x130) return rcnt_read((offs >> 4) & 3, (offs >> 2) & 3);
		if (offs == 0x810) return PsxGpuReadData();
		if (offs == 0x814) {
			UINT32 st = PsxGpuReadStatus();
			// paced GPU DMA: still drawing what the DMA sent, not ready for commands
			if (gpu_dma_paced && current_cycle() < cpu.dma2_gpu_time) st &= ~(1 << 26);
			return st;
		}
		if (offs == 0x820) return PsxMdecRead(0);
		if (offs == 0x824) return PsxMdecRead(1);
		if (offs >= 0xc00) {
			if (spu_r16) return spu_r16(offs) | ((UINT32)spu_r16(offs + 2) << 16);
			return rd_le32(psx_spu_regs + (offs - 0xc00));
		}
		return 0;
	}

	return rd_le32(psx_exp2 + (offs & 0xffc));
}

static void io_write32(UINT32 p, UINT32 data, UINT32 mask)
{
	UINT32 offs = p & 0xffc;

	if ((p & 0xfffff000) == 0x1f801000) {
		if (offs < 0x024) {
			UINT32 v = (cpu.memctrl[offs >> 2] & ~mask) | (data & mask);
			if (offs == 0) v = 0x1f000000 | (v & 0x00ffffff);
			cpu.memctrl[offs >> 2] = v;
			return;
		}
		if (offs == 0x040) {
			if (mask & 0xff) sio_tx(data & 0xff);
			return;
		}
		if (offs == 0x048) {
			if (mask & 0x0000ffff) cpu.sio_mode = data & 0xffff;
			if (mask & 0xffff0000) sio_ctrl_write(data >> 16);
			return;
		}
		if (offs == 0x04c) {
			if (mask & 0xffff0000) cpu.sio_baud = data >> 16;
			return;
		}
		if (offs == 0x060) {
			cpu.ram_config = (cpu.ram_config & ~mask) | (data & mask);
			UINT32 window = ram_window_from_config();
			if (window != psx_ram_window) {
				psx_ram_window = window;
				psx_reset_caches();
			}
			return;
		}
		if (offs == 0x070) {
			cpu.istat &= (data & mask) | ~mask;
			psx_check_irq_line();
			return;
		}
		if (offs == 0x074) {
			cpu.imask = (cpu.imask & ~mask) | (data & mask);
			psx_check_irq_line();
			return;
		}
		if (offs >= 0x080 && offs < 0x100) {
			UINT32 old = dma_read(offs - 0x080);
			if (offs == 0x0f4) old &= 0x00ffffff; // never echo the write-1-to-clear flags
			dma_write(offs - 0x080, (old & ~mask) | (data & mask));
			return;
		}
		if (offs >= 0x100 && offs < 0x130) {
			rcnt_write((offs >> 4) & 3, (offs >> 2) & 3, data & mask);
			return;
		}
		if (offs == 0x810) { PsxGpuWriteGP0(data); return; }
		if (offs == 0x814) { PsxGpuWriteGP1(data); return; }
		if (offs == 0x820) { PsxMdecWrite(0, data); return; }
		if (offs == 0x824) { PsxMdecWrite(1, data); return; }
		if (offs == 0x020) { cpu.com_delay = data; return; }
		if (offs >= 0xc00) {
			if (spu_w16) {
				for (INT32 h = 0; h < 2; h++) {
					const UINT32 m = (mask >> (h * 16)) & 0xffff;
					if (!m) continue;
					UINT16 d = (UINT16)(data >> (h * 16));
					if (m != 0xffff) d = (spu_r16(offs + h * 2) & ~m) | (d & m);	// (byte writes)
					spu_w16(offs + h * 2, d);
				}
				return;
			}
			UINT32 v = rd_le32(psx_spu_regs + (offs - 0xc00));
			wr_le32(psx_spu_regs + (offs - 0xc00), (v & ~mask) | (data & mask));
			return;
		}
		return;
	}

	UINT32 v = rd_le32(psx_exp2 + (offs & 0xffc));
	wr_le32(psx_exp2 + (offs & 0xffc), (v & ~mask) | (data & mask));
}

// ---------------------------------------------------------------------------
// Memory access

static inline INT32 is_ram(UINT32 p) { return p < psx_ram_window; }

// Expansion region 2 (0x1f802000): the BIOS TTY driver talks to an SCN2681
// DUART here (debug serial on dev boards). Nothing is fitted on the arcade
// boards; report both transmitters as ready/empty and no received data, so
// TTY output doesn't spin through its 999 iteration timeout per character.
static inline INT32 is_exp2(UINT32 p) { return (p & 0xfffff000) == 0x1f802000; }

static UINT8 exp2_read8(UINT32 p)
{
	UINT32 o = p & 0xfff;
	if (o == 0x021 || o == 0x029) return 0x0c;	// SRA / SRB: TxRDY | TxEMT
	return psx_exp2[o];
}

static UINT32 ext_read32(UINT32 p)
{
	if (is_exp2(p)) return exp2_read8(p) | (exp2_read8(p + 1) << 8) | (exp2_read8(p + 2) << 16) | (exp2_read8(p + 3) << 24);
	if (p >= RO_BASE && p < RO_BASE + (RO_PAGES << RO_PAGE_SHIFT)) {
		UINT8 *m = ro_map[(p - RO_BASE) >> RO_PAGE_SHIFT];
		if (m) return rd_le32(m + (p & 0xffc));
	}
	if (ext_r32) return ext_r32(p);
	return 0;
}

static UINT16 ext_read16(UINT32 p)
{
	if (is_exp2(p)) return exp2_read8(p) | (exp2_read8(p + 1) << 8);
	if (p >= RO_BASE && p < RO_BASE + (RO_PAGES << RO_PAGE_SHIFT)) {
		UINT8 *m = ro_map[(p - RO_BASE) >> RO_PAGE_SHIFT];
		if (m) return rd_le16(m + (p & 0xffe));
	}
	if (ext_r16) return ext_r16(p);
	return 0;
}

static UINT8 ext_read8(UINT32 p)
{
	if (is_exp2(p)) return exp2_read8(p);
	if (p >= RO_BASE && p < RO_BASE + (RO_PAGES << RO_PAGE_SHIFT)) {
		UINT8 *m = ro_map[(p - RO_BASE) >> RO_PAGE_SHIFT];
		if (m) return m[p & 0xfff];
	}
	if (ext_r8) return ext_r8(p);
	return 0;
}

static UINT32 phys_read32(UINT32 a)
{
	if (a >= 0xc0000000) {
		if (a == 0xfffe0130) return cpu.biu;
		return 0;
	}
	if ((a & 0xe0000000) == 0x00000000 && a >= 0x20000000) return 0;
	UINT32 p = a & 0x1fffffff;

	if (is_ram(p)) return rd_le32(psx_ram + (p & psx_ram_mask));
	if (p >= 0x1fc00000) {
		if (p - bios_ovl_lo < bios_ovl_len) return ext_read32(p);
		return rd_le32(psx_bios + (p & psx_bios_mask));
	}
	if ((p & 0xfffffc00) == 0x1f800000) return rd_le32(psx_scratch + (p & 0x3fc));
	if (is_cdrom(p)) { UINT32 v = 0; for (INT32 i = 0; i < 4; i++) v |= (UINT32)cd_r8(i) << (i * 8); return v; }
	if ((p & 0xffffe000) == 0x1f800000) return io_read32(p);
	if (p >= 0x1f000000) return ext_read32(p);
	return 0;
}

static UINT32 mem_read32(UINT32 a)
{
	if (cpu.cp0[CP0_SR] & SR_ISC) return 0;
	return phys_read32(a);
}

static UINT16 mem_read16(UINT32 a)
{
	if (cpu.cp0[CP0_SR] & SR_ISC) return 0;
	if (a >= 0xc0000000) return (UINT16)(phys_read32(a & ~3) >> ((a & 2) * 8));
	UINT32 p = a & 0x1fffffff;

	if (is_ram(p)) return rd_le16(psx_ram + (p & psx_ram_mask));
	if (p >= 0x1fc00000) {
		if (p - bios_ovl_lo < bios_ovl_len) return ext_read16(p);
		return rd_le16(psx_bios + (p & psx_bios_mask));
	}
	if ((p & 0xfffffc00) == 0x1f800000) return rd_le16(psx_scratch + (p & 0x3fe));
	if (is_cdrom(p)) { UINT16 lo = cd_r8(p & 3); return lo | (cd_r8((p + 1) & 3) << 8); }
	if ((p & 0xffffe000) == 0x1f800000) return (UINT16)(io_read32(p & ~3) >> ((p & 2) * 8));
	if (p >= 0x1f000000) return ext_read16(p);
	return 0;
}

static UINT8 mem_read8(UINT32 a)
{
	if (cpu.cp0[CP0_SR] & SR_ISC) return 0;
	if (a >= 0xc0000000) return (UINT8)(phys_read32(a & ~3) >> ((a & 3) * 8));
	UINT32 p = a & 0x1fffffff;

	if (is_ram(p)) return psx_ram[p & psx_ram_mask];
	if (p >= 0x1fc00000) {
		if (p - bios_ovl_lo < bios_ovl_len) return ext_read8(p);
		return psx_bios[p & psx_bios_mask];
	}
	if ((p & 0xfffffc00) == 0x1f800000) return psx_scratch[p & 0x3ff];
	if (is_cdrom(p)) return cd_r8(p & 3);
	if ((p & 0xffffe000) == 0x1f800000) return (UINT8)(io_read32(p & ~3) >> ((p & 3) * 8));
	if (p >= 0x1f000000) return ext_read8(p);
	return 0;
}

static void mem_write32(UINT32 a, UINT32 d)
{
	if (cpu.cp0[CP0_SR] & SR_ISC) return; // cache isolated
	if (a >= 0xc0000000) {
		if (a == 0xfffe0130) cpu.biu = d;
		return;
	}
	UINT32 p = a & 0x1fffffff;

	if (is_ram(p)) {
		UINT8 *m = psx_ram + (p & psx_ram_mask);
		if (rd_le32(m) != d) side_effects++;
		wr_le32(m, d);
		code_written(p & psx_ram_mask);
		return;
	}
	if ((p & 0xfffffc00) == 0x1f800000) {
		UINT8 *m = psx_scratch + (p & 0x3fc);
		if (rd_le32(m) != d) side_effects++;
		wr_le32(m, d);
		return;
	}
	if (is_cdrom(p)) { side_effects++; ext_effects++; for (INT32 i = 0; i < 4; i++) cd_w8(i, d >> (i * 8)); return; }
	if ((p & 0xffffe000) == 0x1f800000) { side_effects++; ext_effects++; io_write32(p, d, 0xffffffff); return; }
	if (p >= 0x1fc00000) {
		if (p - bios_ovl_lo < bios_ovl_len && ext_w32) { side_effects++; ext_effects++; ext_w32(p, d); }
		return;
	}
	side_effects++;
	ext_effects++;
	if (is_exp2(p)) { wr_le32(psx_exp2 + (p & 0xffc), d); return; }
	if (p >= 0x1f000000 && ext_w32) ext_w32(p, d);
}

static void mem_write16(UINT32 a, UINT16 d)
{
	if (cpu.cp0[CP0_SR] & SR_ISC) return;
	if (a >= 0xc0000000) return;
	UINT32 p = a & 0x1fffffff;

	if (is_ram(p)) {
		UINT8 *m = psx_ram + (p & psx_ram_mask);
		if (rd_le16(m) != d) side_effects++;
		wr_le16(m, d);
		code_written(p & psx_ram_mask);
		return;
	}
	if ((p & 0xfffffc00) == 0x1f800000) {
		UINT8 *m = psx_scratch + (p & 0x3fe);
		if (rd_le16(m) != d) side_effects++;
		wr_le16(m, d);
		return;
	}
	if (is_cdrom(p)) { side_effects++; ext_effects++; cd_w8(p & 3, d & 0xff); cd_w8((p + 1) & 3, d >> 8); return; }
	if ((p & 0xffffe000) == 0x1f800000) {
		side_effects++;
		ext_effects++;
		INT32 sh = (p & 2) * 8;
		io_write32(p & ~3, (UINT32)d << sh, 0xffff << sh);
		return;
	}
	if (p >= 0x1fc00000) {
		if (p - bios_ovl_lo < bios_ovl_len && ext_w16) { side_effects++; ext_effects++; ext_w16(p, d); }
		return;
	}
	side_effects++;
	ext_effects++;
	if (is_exp2(p)) { wr_le16(psx_exp2 + (p & 0xffe), d); return; }
	if (p >= 0x1f000000 && ext_w16) ext_w16(p, d);
}

static void mem_write8(UINT32 a, UINT8 d)
{
	if (cpu.cp0[CP0_SR] & SR_ISC) return;
	if (a >= 0xc0000000) return;
	UINT32 p = a & 0x1fffffff;

	if (is_ram(p)) {
		UINT8 *m = psx_ram + (p & psx_ram_mask);
		if (*m != d) side_effects++;
		*m = d;
		code_written(p & psx_ram_mask);
		return;
	}
	if ((p & 0xfffffc00) == 0x1f800000) {
		if (psx_scratch[p & 0x3ff] != d) side_effects++;
		psx_scratch[p & 0x3ff] = d;
		return;
	}
	if (is_cdrom(p)) { side_effects++; ext_effects++; cd_w8(p & 3, d); return; }
	if ((p & 0xffffe000) == 0x1f800000) {
		side_effects++;
		ext_effects++;
		INT32 sh = (p & 3) * 8;
		io_write32(p & ~3, (UINT32)d << sh, 0xff << sh);
		return;
	}
	if (p >= 0x1fc00000) {
		if (p - bios_ovl_lo < bios_ovl_len && ext_w8) { side_effects++; ext_effects++; ext_w8(p, d); }
		return;
	}
	side_effects++;
	ext_effects++;
	if (is_exp2(p)) { psx_exp2[p & 0xfff] = d; return; }
	if (p >= 0x1f000000 && ext_w8) ext_w8(p, d);
}

static inline UINT32 fetch(UINT32 a)
{
	if ((a & 0xfffff003) == fetch_tag) return rd_le32(fetch_ptr + (a & 0xffc));

	UINT32 p = a & 0x1fffffff;
	if (a < 0xc0000000 && !(cpu.cp0[CP0_SR] & SR_ISC)) {
		if (p < psx_ram_window) {
			fetch_tag = a & 0xfffff000;
			fetch_ptr = psx_ram + (p & psx_ram_mask & ~0xfff);
			return rd_le32(fetch_ptr + (a & 0xffc));
		}
		if (p >= 0x1fc00000) {
			fetch_tag = a & 0xfffff000;
			fetch_ptr = psx_bios + (p & psx_bios_mask & ~0xfff);
			return rd_le32(fetch_ptr + (a & 0xffc));
		}
	}
	return phys_read32(a);
}

// ---------------------------------------------------------------------------
// Exceptions

static void exception(INT32 code)
{
	side_effects++;
	ext_effects++;
	// a pending load from the previous instruction still lands
	if (cpu.ld_reg) cpu.r[cpu.ld_reg] = cpu.ld_val;
	cpu.ld_reg = 0;
	new_ld_reg = 0;

	UINT32 cause = cpu.cp0[CP0_CAUSE] & ~(0x8000007c | 0x30000000);
	cause |= code << 2;

	if (cur_in_delay) {
		cause |= 0x80000000;
		cpu.cp0[CP0_EPC] = cur_pc - 4;
	} else {
		cpu.cp0[CP0_EPC] = cur_pc;
	}

	if (code == EXC_CPU) {
		// coprocessor number from the opcode
		cause |= ((fetch(cur_pc) >> 26) & 3) << 28;
	}

	cpu.cp0[CP0_CAUSE] = cause;
	cpu.cp0[CP0_SR] = (cpu.cp0[CP0_SR] & ~0x3f) | ((cpu.cp0[CP0_SR] << 2) & 0x3f);
	update_irq_check();

	cpu.pc = (cpu.cp0[CP0_SR] & SR_BEV) ? 0xbfc00180 : 0x80000080;
	cpu.npc = cpu.pc + 4;
	next_delay = 0;
	exc_taken = 1;
}

static void address_error(INT32 code, UINT32 addr)
{
	cpu.cp0[CP0_BADA] = addr;
	exception(code);
}

// ---------------------------------------------------------------------------
// Register helpers

static inline void wr(UINT32 reg, UINT32 val)
{
	if (reg) {
		cpu.r[reg] = val;
		if (cpu.ld_reg == reg) cpu.ld_reg = 0; // our write wins over the in-flight load
	}
}

static inline void delayed_load(UINT32 reg, UINT32 val)
{
	if (reg == 0) return;
	if (cpu.ld_reg == reg) cpu.ld_reg = 0;
	new_ld_reg = reg;
	new_ld_val = val;
}

#define RS		((op >> 21) & 0x1f)
#define RT		((op >> 16) & 0x1f)
#define RD		((op >> 11) & 0x1f)
#define SA		((op >> 6) & 0x1f)
#define IMM		((UINT32)(INT32)(INT16)(op & 0xffff))
#define IMMU	(op & 0xffff)

static inline void branch(UINT32 target)
{
	cpu.npc = target;
}

// a taken branch / jump at 'from': short backward ones are idle loop candidates
static inline void idle_note_branch(UINT32 from, UINT32 target)
{
	if (target <= from && (from - target) <= 1024) {
		for (INT32 i = 0; i < IDLE_SLOTS; i++) {
			if (idle[i].pc == target) {
				if (idle[i].cool) { idle[i].cool--; return; }	// busy loop: not checked for now
				idle_armed_pc = target;	// check the loop state when execution gets there
				idle_branch_pc = from;
				return;
			}
		}

		idle_loop *l = &idle[idle_next];
		idle_next = (idle_next + 1) % IDLE_SLOTS;
		l->pc = target;
		l->valid = 0;
		l->count = 0;
		l->wvalid = 0;
		l->wcount = 0;
		l->miss = 0;
		l->cool = 0;
		l->cool_len = 8;

		idle_armed_pc = target;
		idle_branch_pc = from;
	}
}

// conditional branches and plain jumps: candidates for idle loop detection
static inline void loop_branch(UINT32 target)
{
	cpu.npc = target;
	idle_note_branch(cur_pc, target);
}

// ---------------------------------------------------------------------------
// COP0 / COP2

static void cop0_write(INT32 reg, UINT32 v)
{
	switch (reg) {
		case CP0_SR:
			cpu.cp0[CP0_SR] = v;
		break;
		case CP0_CAUSE:
			cpu.cp0[CP0_CAUSE] = (cpu.cp0[CP0_CAUSE] & ~0x300) | (v & 0x300);
		break;
		case CP0_PRID:
		case CP0_EPC:
		case CP0_BADA:
		break;
		default:
			cpu.cp0[reg] = v;
		break;
	}
	update_irq_check();
}

static inline INT32 gte_op_pending(UINT32 op)
{
	return ((op >> 26) == 0x12) && (op & 0x02000000);
}

static void execute_one(UINT32 op)
{
	switch (op >> 26)
	{
		case 0x00: // SPECIAL
			switch (op & 0x3f)
			{
				case 0x00: wr(RD, cpu.r[RT] << SA); break;
				case 0x02: wr(RD, cpu.r[RT] >> SA); break;
				case 0x03: wr(RD, (UINT32)((INT32)cpu.r[RT] >> SA)); break;
				case 0x04: wr(RD, cpu.r[RT] << (cpu.r[RS] & 31)); break;
				case 0x06: wr(RD, cpu.r[RT] >> (cpu.r[RS] & 31)); break;
				case 0x07: wr(RD, (UINT32)((INT32)cpu.r[RT] >> (cpu.r[RS] & 31))); break;
				case 0x08: branch(cpu.r[RS]); next_delay = 1; break;
				case 0x09: { UINT32 t = cpu.r[RS]; wr(RD, cur_pc + 8); branch(t); next_delay = 1; } break;
				case 0x0c: exception(EXC_SYS); break;
				case 0x0d: exception(EXC_BP); break;
				case 0x10: wr(RD, cpu.hi); break;
				case 0x11: cpu.hi = cpu.r[RS]; break;
				case 0x12: wr(RD, cpu.lo); break;
				case 0x13: cpu.lo = cpu.r[RS]; break;
				case 0x18: {
					INT64 res = (INT64)(INT32)cpu.r[RS] * (INT64)(INT32)cpu.r[RT];
					cpu.lo = (UINT32)res; cpu.hi = (UINT32)((UINT64)res >> 32);
				}
				break;
				case 0x19: {
					UINT64 res = (UINT64)cpu.r[RS] * (UINT64)cpu.r[RT];
					cpu.lo = (UINT32)res; cpu.hi = (UINT32)(res >> 32);
				}
				break;
				case 0x1a: {
					UINT32 n = cpu.r[RS], d = cpu.r[RT];
					if (n == 0x80000000 && d == 0xffffffff) { cpu.hi = 0; cpu.lo = 0x80000000; }
					else if (d == 0) { cpu.lo = ((INT32)n < 0) ? 1 : 0xffffffff; cpu.hi = n; }
					else { cpu.lo = (UINT32)((INT32)n / (INT32)d); cpu.hi = (UINT32)((INT32)n % (INT32)d); }
				}
				break;
				case 0x1b: {
					UINT32 n = cpu.r[RS], d = cpu.r[RT];
					if (d == 0) { cpu.lo = 0xffffffff; cpu.hi = n; }
					else { cpu.lo = n / d; cpu.hi = n % d; }
				}
				break;
				case 0x20: {
					UINT32 a = cpu.r[RS], b = cpu.r[RT], res = a + b;
					if (~(a ^ b) & (a ^ res) & 0x80000000) exception(EXC_OVF);
					else wr(RD, res);
				}
				break;
				case 0x21: wr(RD, cpu.r[RS] + cpu.r[RT]); break;
				case 0x22: {
					UINT32 a = cpu.r[RS], b = cpu.r[RT], res = a - b;
					if ((a ^ b) & (a ^ res) & 0x80000000) exception(EXC_OVF);
					else wr(RD, res);
				}
				break;
				case 0x23: wr(RD, cpu.r[RS] - cpu.r[RT]); break;
				case 0x24: wr(RD, cpu.r[RS] & cpu.r[RT]); break;
				case 0x25: wr(RD, cpu.r[RS] | cpu.r[RT]); break;
				case 0x26: wr(RD, cpu.r[RS] ^ cpu.r[RT]); break;
				case 0x27: wr(RD, ~(cpu.r[RS] | cpu.r[RT])); break;
				case 0x2a: wr(RD, (INT32)cpu.r[RS] < (INT32)cpu.r[RT]); break;
				case 0x2b: wr(RD, cpu.r[RS] < cpu.r[RT]); break;
				default: exception(EXC_RI); break;
			}
		break;

		case 0x01: { // REGIMM (the PSX decodes only bit 0 and bits 4-1 == 1000 for link)
			UINT32 rt = RT;
			INT32 take = (rt & 1) ? ((INT32)cpu.r[RS] >= 0) : ((INT32)cpu.r[RS] < 0);
			if ((rt & 0x1e) == 0x10) wr(31, cur_pc + 8);
			if (take) loop_branch(cpu.pc + (IMM << 2));
			next_delay = 1;
		}
		break;

		case 0x02: loop_branch((cpu.pc & 0xf0000000) | ((op & 0x03ffffff) << 2)); next_delay = 1; break;
		case 0x03: wr(31, cur_pc + 8); branch((cpu.pc & 0xf0000000) | ((op & 0x03ffffff) << 2)); next_delay = 1; break;
		case 0x04: if (cpu.r[RS] == cpu.r[RT]) loop_branch(cpu.pc + (IMM << 2)); next_delay = 1; break;
		case 0x05: if (cpu.r[RS] != cpu.r[RT]) loop_branch(cpu.pc + (IMM << 2)); next_delay = 1; break;
		case 0x06: if ((INT32)cpu.r[RS] <= 0) loop_branch(cpu.pc + (IMM << 2)); next_delay = 1; break;
		case 0x07: if ((INT32)cpu.r[RS] > 0) loop_branch(cpu.pc + (IMM << 2)); next_delay = 1; break;

		case 0x08: {
			UINT32 a = cpu.r[RS], b = IMM, res = a + b;
			if (~(a ^ b) & (a ^ res) & 0x80000000) exception(EXC_OVF);
			else wr(RT, res);
		}
		break;
		case 0x09: wr(RT, cpu.r[RS] + IMM); break;
		case 0x0a: wr(RT, (INT32)cpu.r[RS] < (INT32)IMM); break;
		case 0x0b: wr(RT, cpu.r[RS] < IMM); break;
		case 0x0c: wr(RT, cpu.r[RS] & IMMU); break;
		case 0x0d: wr(RT, cpu.r[RS] | IMMU); break;
		case 0x0e: wr(RT, cpu.r[RS] ^ IMMU); break;
		case 0x0f: wr(RT, IMMU << 16); break;

		case 0x10: // COP0
			side_effects++;
			if ((cpu.cp0[CP0_SR] & SR_CU0) == 0 && (cpu.cp0[CP0_SR] & 0x02)) {
				exception(EXC_CPU);
				break;
			}
			switch (RS) {
				case 0x00: case 0x02: // MFC0 / CFC0
					delayed_load(RT, cpu.cp0[RD]);
				break;
				case 0x04: case 0x06: // MTC0 / CTC0
					cop0_write(RD, cpu.r[RT]);
				break;
				case 0x08: // BC0
					next_delay = 1;
				break;
				default:
					if (RS & 0x10) {
						if ((op & 0x1f) == 0x10) { // RFE
							cpu.cp0[CP0_SR] = (cpu.cp0[CP0_SR] & ~0x0f) | ((cpu.cp0[CP0_SR] >> 2) & 0x0f);
							update_irq_check();
						}
					} else {
						exception(EXC_RI);
					}
				break;
			}
		break;

		case 0x11: case 0x13: // COP1 / COP3 are not present
			exception(EXC_CPU);
		break;

		case 0x12: // COP2 (GTE)
			side_effects++;
			if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) { exception(EXC_CPU); break; }
			if (op & 0x02000000) {
				PsxGteCommand(op & 0x01ffffff);
				break;
			}
			switch (RS) {
				case 0x00: delayed_load(RT, PsxGteReadData(RD)); break;
				case 0x02: delayed_load(RT, PsxGteReadCtrl(RD)); break;
				case 0x04: PsxGteWriteData(RD, cpu.r[RT]); break;
				case 0x06: PsxGteWriteCtrl(RD, cpu.r[RT]); break;
				case 0x08: next_delay = 1; break; // BC2: condition never true
				default: exception(EXC_RI); break;
			}
		break;

		case 0x20: { // LB
			UINT32 a = cpu.r[RS] + IMM;
			UINT32 v = (UINT32)(INT32)(INT8)mem_read8(a);
			delayed_load(RT, v);
			poll_record(RT, a, v, 5);
		}
		break;
		case 0x21: { // LH
			UINT32 a = cpu.r[RS] + IMM;
			if (a & 1) { address_error(EXC_ADEL, a); break; }
			UINT32 v = (UINT32)(INT32)(INT16)mem_read16(a);
			delayed_load(RT, v);
			poll_record(RT, a, v, 3);
		}
		break;
		case 0x22: { // LWL
			UINT32 a = cpu.r[RS] + IMM;
			UINT32 rt = RT;
			UINT32 cur = (cpu.ld_reg == rt) ? cpu.ld_val : cpu.r[rt];
			UINT32 w = mem_read32(a & ~3);
			switch (a & 3) {
				case 0: cur = (cur & 0x00ffffff) | (w << 24); break;
				case 1: cur = (cur & 0x0000ffff) | (w << 16); break;
				case 2: cur = (cur & 0x000000ff) | (w << 8); break;
				case 3: cur = w; break;
			}
			delayed_load(rt, cur);
		}
		break;
		case 0x23: { // LW
			UINT32 a = cpu.r[RS] + IMM;
			if (a & 3) { address_error(EXC_ADEL, a); break; }
			UINT32 v = mem_read32(a);
			delayed_load(RT, v);
			poll_record(RT, a, v, 1);
		}
		break;
		case 0x24: { // LBU
			UINT32 a = cpu.r[RS] + IMM;
			UINT32 v = mem_read8(a);
			delayed_load(RT, v);
			poll_record(RT, a, v, 4);
		}
		break;
		case 0x25: { // LHU
			UINT32 a = cpu.r[RS] + IMM;
			if (a & 1) { address_error(EXC_ADEL, a); break; }
			UINT32 v = mem_read16(a);
			delayed_load(RT, v);
			poll_record(RT, a, v, 2);
		}
		break;
		case 0x26: { // LWR
			UINT32 a = cpu.r[RS] + IMM;
			UINT32 rt = RT;
			UINT32 cur = (cpu.ld_reg == rt) ? cpu.ld_val : cpu.r[rt];
			UINT32 w = mem_read32(a & ~3);
			switch (a & 3) {
				case 0: cur = w; break;
				case 1: cur = (cur & 0xff000000) | (w >> 8); break;
				case 2: cur = (cur & 0xffff0000) | (w >> 16); break;
				case 3: cur = (cur & 0xffffff00) | (w >> 24); break;
			}
			delayed_load(rt, cur);
		}
		break;
		case 0x28: { // SB
			stack_store = (RS == 29);
			UINT32 a = cpu.r[RS] + IMM;
			mem_write8(a, (UINT8)cpu.r[RT]);
		}
		break;
		case 0x29: { // SH
			stack_store = (RS == 29);
			UINT32 a = cpu.r[RS] + IMM;
			if (a & 1) { address_error(EXC_ADES, a); break; }
			mem_write16(a, (UINT16)cpu.r[RT]);
		}
		break;
		case 0x2a: { // SWL
			stack_store = (RS == 29);
			UINT32 a = cpu.r[RS] + IMM;
			UINT32 v = cpu.r[RT];
			UINT32 base = a & ~3;
			INT32 k = a & 3;
			// writes bytes base+0..base+k with the top k+1 bytes of v
			for (INT32 i = 0; i <= k; i++)
				mem_write8(base + i, (UINT8)(v >> (8 * (3 - k + i))));
		}
		break;
		case 0x2b: { // SW
			stack_store = (RS == 29);
			UINT32 a = cpu.r[RS] + IMM;
			if (a & 3) { address_error(EXC_ADES, a); break; }
			mem_write32(a, cpu.r[RT]);
		}
		break;
		case 0x2e: { // SWR
			stack_store = (RS == 29);
			UINT32 a = cpu.r[RS] + IMM;
			UINT32 v = cpu.r[RT];
			UINT32 base = a & ~3;
			INT32 k = a & 3;
			// writes bytes base+k..base+3 with the low 4-k bytes of v
			for (INT32 i = k; i < 4; i++)
				mem_write8(base + i, (UINT8)(v >> (8 * (i - k))));
		}
		break;

		case 0x32: { // LWC2
			side_effects++;
			if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) { exception(EXC_CPU); break; }
			UINT32 a = cpu.r[RS] + IMM;
			if (a & 3) { address_error(EXC_ADEL, a); break; }
			PsxGteWriteData(RT, mem_read32(a));
		}
		break;
		case 0x3a: { // SWC2
			stack_store = 0;
			side_effects++;
			if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) { exception(EXC_CPU); break; }
			UINT32 a = cpu.r[RS] + IMM;
			if (a & 3) { address_error(EXC_ADES, a); break; }
			mem_write32(a, PsxGteReadData(RT));
		}
		break;

		case 0x30: case 0x31: case 0x33: // LWC0/1/3
		case 0x38: case 0x39: case 0x3b: // SWC0/1/3
			exception(EXC_CPU);
		break;

		default:
			exception(EXC_RI);
		break;
	}
}

// ---------------------------------------------------------------------------
// Run loop

// ---------------------------------------------------------------------------
// Caching interpreter
//
// Code in RAM / BIOS is decoded once into blocks of up to BLK_MAX instructions,
// ending after a branch and its delay slot (or before anything that needs the
// main loop to look again, like COP0 writes or syscalls). Blocks are cached by
// physical address and run back to back without re-fetching or re-decoding.
//
// Inside a block, "fast" instructions (plain ALU ops, and loads/stores that hit
// RAM or the scratchpad) run through small pre-decoded handlers that skip all
// per-instruction bookkeeping. Everything else, and any fast instruction whose
// handler declines (I/O address, misalignment, overflow), goes through
// execute_one() exactly like the plain interpreter.
//
// Load delays are kept exact: a fast load writes its register immediately only
// when the next instruction neither reads nor writes that register (so the
// delay cannot be observed); otherwise it runs as a normal delayed load and the
// following instruction runs on the full path, which lands it.
//
// Interrupts, timer events and idle loop checks are handled between blocks.
// CPU stores and DMA into RAM invalidate cached blocks per 256 byte line.

#define BLK_MAX		32
#define BLK_POOL	(256 * 1024)	// decoded instructions
#define BLK_COUNT	(32 * 1024)

struct dinst;
typedef INT32 (*dinst_fn)(const dinst *d, UINT32 pc);	// returns 0 when done, 1 = run on the full path

struct dinst {
	dinst_fn fn;		// fast handler, NULL = always full path
	UINT32 op;
	UINT32 imm;			// sign extended immediate (zero extended for logical ops)
	UINT8  rs, rt, rd, sa;
	UINT8  slow;		// run on the full path
	UINT8  commit_now;	// full path delayed load the next instruction can't observe: land it at once
	UINT8  branch;		// branch / jump (the next instruction is its delay slot)
	UINT32 use;			// registers read or written (bit n = $n)
};


struct cblock {
	UINT32 first;		// index into blk_pool
	UINT32 len;
	void  *native;		// recompiled code (NULL: interpret)
	void  *native_chain;	// entry used when another block jumps straight in
	UINT32 native_pc;	// virtual address it was compiled for (pc values are embedded)
};

static dinst  *blk_pool = NULL;
static cblock *blk_list = NULL;
static UINT32 *blk_map_ram = NULL;	// (ram offset >> 2) -> block index + 1
static UINT32 *blk_map_bios = NULL;
static UINT32  blk_pool_used = 0;
static UINT32  blk_count = 0;

static void block_flush()
{
	if (blk_map_ram == NULL) return;
	memset(blk_map_ram, 0, (psx_ram_size >> 2) * sizeof(UINT32));
	memset(blk_map_bios, 0, ((psx_bios_mask + 1) >> 2) * sizeof(UINT32));
	memset(code_line, 0, psx_ram_size >> 8);
	memset(code_bits, 0, psx_ram_size >> 5);
	blk_pool_used = 0;
	blk_count = 0;
	drc_reset();
}

// drop all blocks that may cover RAM line 'line' (they start in it or the line before)
static void code_invalidate_line(UINT32 line)
{
	UINT32 lines = psx_ram_size >> 8;
	UINT32 prev = (line + lines - 1) % lines;
	memset(blk_map_ram + (line << 6), 0, 64 * sizeof(UINT32));
	memset(blk_map_ram + (prev << 6), 0, 64 * sizeof(UINT32));
	code_line[line] = 0;

	// jump cache: indexed by (pc >> 2) & JCACHE_MASK, and every alias / mirror
	// of a RAM word lands on the same index (they differ by multiples of 16KB)
	for (INT32 i = 0; i < 64; i++) {
		jx.m_jcache[((line << 6) + i) & JCACHE_MASK].pc = ~0U;
		jx.m_jcache[((prev << 6) + i) & JCACHE_MASK].pc = ~0U;
	}
}

// ---- fast handlers (no pending load, no delay slot, no exceptions possible)

static INT32 f_full(const dinst *, UINT32) { return 1; }	// always the full path
static INT32 f_nop(const dinst *, UINT32) { return 0; }	// writes only $zero

#define FR(n)	cpu.r[n]
#define FAST_ALU(name, expr) static INT32 name(const dinst *d, UINT32) { cpu.r[d->rd] = (expr); return 0; }
#define FAST_IMM(name, expr) static INT32 name(const dinst *d, UINT32) { cpu.r[d->rt] = (expr); return 0; }

FAST_ALU(f_sll,  FR(d->rt) << d->sa)
FAST_ALU(f_srl,  FR(d->rt) >> d->sa)
FAST_ALU(f_sra,  (UINT32)((INT32)FR(d->rt) >> d->sa))
FAST_ALU(f_sllv, FR(d->rt) << (FR(d->rs) & 31))
FAST_ALU(f_srlv, FR(d->rt) >> (FR(d->rs) & 31))
FAST_ALU(f_srav, (UINT32)((INT32)FR(d->rt) >> (FR(d->rs) & 31)))
FAST_ALU(f_mfhi, cpu.hi)
FAST_ALU(f_mflo, cpu.lo)
FAST_ALU(f_addu, FR(d->rs) + FR(d->rt))
FAST_ALU(f_subu, FR(d->rs) - FR(d->rt))
FAST_ALU(f_and,  FR(d->rs) & FR(d->rt))
FAST_ALU(f_or,   FR(d->rs) | FR(d->rt))
FAST_ALU(f_xor,  FR(d->rs) ^ FR(d->rt))
FAST_ALU(f_nor,  ~(FR(d->rs) | FR(d->rt)))
FAST_ALU(f_slt,  (INT32)FR(d->rs) < (INT32)FR(d->rt))
FAST_ALU(f_sltu, FR(d->rs) < FR(d->rt))
FAST_IMM(f_addiu, FR(d->rs) + d->imm)
FAST_IMM(f_slti,  (INT32)FR(d->rs) < (INT32)d->imm)
FAST_IMM(f_sltiu, FR(d->rs) < d->imm)
FAST_IMM(f_andi,  FR(d->rs) & d->imm)
FAST_IMM(f_ori,   FR(d->rs) | d->imm)
FAST_IMM(f_xori,  FR(d->rs) ^ d->imm)
FAST_IMM(f_lui,   d->imm)

static INT32 f_mthi(const dinst *d, UINT32) { cpu.hi = FR(d->rs); return 0; }
static INT32 f_mtlo(const dinst *d, UINT32) { cpu.lo = FR(d->rs); return 0; }

static INT32 f_mult(const dinst *d, UINT32)
{
	INT64 res = (INT64)(INT32)FR(d->rs) * (INT64)(INT32)FR(d->rt);
	cpu.lo = (UINT32)res; cpu.hi = (UINT32)((UINT64)res >> 32);
	return 0;
}

static INT32 f_multu(const dinst *d, UINT32)
{
	UINT64 res = (UINT64)FR(d->rs) * (UINT64)FR(d->rt);
	cpu.lo = (UINT32)res; cpu.hi = (UINT32)(res >> 32);
	return 0;
}

static INT32 f_div(const dinst *d, UINT32)
{
	UINT32 n = FR(d->rs), m = FR(d->rt);
	if (n == 0x80000000 && m == 0xffffffff) { cpu.hi = 0; cpu.lo = 0x80000000; }
	else if (m == 0) { cpu.lo = ((INT32)n < 0) ? 1 : 0xffffffff; cpu.hi = n; }
	else { cpu.lo = (UINT32)((INT32)n / (INT32)m); cpu.hi = (UINT32)((INT32)n % (INT32)m); }
	return 0;
}

static INT32 f_divu(const dinst *d, UINT32)
{
	UINT32 n = FR(d->rs), m = FR(d->rt);
	if (m == 0) { cpu.lo = 0xffffffff; cpu.hi = n; }
	else { cpu.lo = n / m; cpu.hi = n % m; }
	return 0;
}

static INT32 f_add(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs), b = FR(d->rt), res = a + b;
	if (~(a ^ b) & (a ^ res) & 0x80000000) return 1;	// overflow exception
	cpu.r[d->rd] = res;
	return 0;
}

static INT32 f_sub(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs), b = FR(d->rt), res = a - b;
	if ((a ^ b) & (a ^ res) & 0x80000000) return 1;
	cpu.r[d->rd] = res;
	return 0;
}

static INT32 f_addi(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs), b = d->imm, res = a + b;
	if (~(a ^ b) & (a ^ res) & 0x80000000) return 1;
	cpu.r[d->rt] = res;
	return 0;
}

// RAM / scratchpad pointer for a data access, NULL for anything else
static inline UINT8 *fast_mem(UINT32 a, UINT32 *ram_off)
{
	// blocks never run with the cache isolated (checked before each block,
	// and COP0 writes end a block), so SR_ISC needs no test here
	if (a >= 0xc0000000) return NULL;
	UINT32 p = a & 0x1fffffff;
	if (p < psx_ram_window) { *ram_off = p & psx_ram_mask; return psx_ram + *ram_off; }
	if ((p & 0xfffffc00) == 0x1f800000) { *ram_off = ~0U; return psx_scratch + (p & 0x3ff); }
	return NULL;
}

static INT32 f_lw(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs) + d->imm, o;
	if (a & 3) return 1;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	UINT32 v = rd_le32(m);
	cpu.r[d->rt] = v;
	poll_record(d->rt, a, v, 1);
	return 0;
}

static INT32 f_lhu(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs) + d->imm, o;
	if (a & 1) return 1;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	UINT32 v = rd_le16(m);
	cpu.r[d->rt] = v;
	poll_record(d->rt, a, v, 2);
	return 0;
}

static INT32 f_lh(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs) + d->imm, o;
	if (a & 1) return 1;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	UINT32 v = (UINT32)(INT32)(INT16)rd_le16(m);
	cpu.r[d->rt] = v;
	poll_record(d->rt, a, v, 3);
	return 0;
}

static INT32 f_lbu(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs) + d->imm, o;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	UINT32 v = *m;
	cpu.r[d->rt] = v;
	poll_record(d->rt, a, v, 4);
	return 0;
}

static INT32 f_lb(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs) + d->imm, o;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	UINT32 v = (UINT32)(INT32)(INT8)*m;
	cpu.r[d->rt] = v;
	poll_record(d->rt, a, v, 5);
	return 0;
}

// stores keep the idle detector's side effect count and invalidate cached code
static INT32 f_sw(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs) + d->imm, o;
	if (a & 3) return 1;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	UINT32 v = FR(d->rt);
	if (rd_le32(m) != v) side_effects++;
	wr_le32(m, v);
	if (o != ~0U) code_written(o);
	return 0;
}

static INT32 f_sh(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs) + d->imm, o;
	if (a & 1) return 1;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	UINT16 v = (UINT16)FR(d->rt);
	if (rd_le16(m) != v) side_effects++;
	wr_le16(m, v);
	if (o != ~0U) code_written(o);
	return 0;
}

static INT32 f_sb(const dinst *d, UINT32)
{
	UINT32 a = FR(d->rs) + d->imm, o;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	UINT8 v = (UINT8)FR(d->rt);
	if (*m != v) side_effects++;
	*m = v;
	if (o != ~0U) code_written(o);
	return 0;
}

// branches: pc is the branch's own address; the delay slot follows in the block
static INT32 f_beq(const dinst *d, UINT32 pc)
{
	UINT32 t = pc + 4 + (d->imm << 2);
	INT32 take = FR(d->rs) == FR(d->rt);
	blk_end_pc = take ? t : pc + 8; blk_have_end = 1;
	if (take) idle_note_branch(pc, t);
	return 0;
}

static INT32 f_bne(const dinst *d, UINT32 pc)
{
	UINT32 t = pc + 4 + (d->imm << 2);
	INT32 take = FR(d->rs) != FR(d->rt);
	blk_end_pc = take ? t : pc + 8; blk_have_end = 1;
	if (take) idle_note_branch(pc, t);
	return 0;
}

static INT32 f_blez(const dinst *d, UINT32 pc)
{
	UINT32 t = pc + 4 + (d->imm << 2);
	INT32 take = (INT32)FR(d->rs) <= 0;
	blk_end_pc = take ? t : pc + 8; blk_have_end = 1;
	if (take) idle_note_branch(pc, t);
	return 0;
}

static INT32 f_bgtz(const dinst *d, UINT32 pc)
{
	UINT32 t = pc + 4 + (d->imm << 2);
	INT32 take = (INT32)FR(d->rs) > 0;
	blk_end_pc = take ? t : pc + 8; blk_have_end = 1;
	if (take) idle_note_branch(pc, t);
	return 0;
}

static INT32 f_regimm(const dinst *d, UINT32 pc)
{
	UINT32 t = pc + 4 + (d->imm << 2);
	INT32 take = (d->rt & 1) ? ((INT32)FR(d->rs) >= 0) : ((INT32)FR(d->rs) < 0);
	if ((d->rt & 0x1e) == 0x10) cpu.r[31] = pc + 8;
	blk_end_pc = take ? t : pc + 8; blk_have_end = 1;
	if (take) idle_note_branch(pc, t);
	return 0;
}

static INT32 f_j(const dinst *d, UINT32 pc)
{
	UINT32 t = ((pc + 4) & 0xf0000000) | ((d->op & 0x03ffffff) << 2);
	blk_end_pc = t; blk_have_end = 1;
	idle_note_branch(pc, t);
	return 0;
}

static INT32 f_jal(const dinst *d, UINT32 pc)
{
	cpu.r[31] = pc + 8;
	blk_end_pc = ((pc + 4) & 0xf0000000) | ((d->op & 0x03ffffff) << 2); blk_have_end = 1;
	return 0;
}

static INT32 f_jr(const dinst *d, UINT32)
{
	blk_end_pc = FR(d->rs); blk_have_end = 1;
	return 0;
}

static INT32 f_jalr(const dinst *d, UINT32 pc)
{
	UINT32 t = FR(d->rs);
	cpu.r[d->rd] = pc + 8;
	blk_end_pc = t; blk_have_end = 1;
	return 0;
}

// GTE: register moves and commands (exceptions when COP2 is disabled go the full path)
static INT32 f_cop2cmd(const dinst *d, UINT32)
{
	if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) return 1;
	side_effects++;
	PsxGteCommand(d->op & 0x01ffffff);
	return 0;
}

static INT32 f_mfc2(const dinst *d, UINT32)
{
	if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) return 1;
	side_effects++;
	cpu.r[d->rt] = PsxGteReadData(d->rd);
	return 0;
}

static INT32 f_cfc2(const dinst *d, UINT32)
{
	if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) return 1;
	side_effects++;
	cpu.r[d->rt] = PsxGteReadCtrl(d->rd);
	return 0;
}

static INT32 f_mtc2(const dinst *d, UINT32)
{
	if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) return 1;
	side_effects++;
	PsxGteWriteData(d->rd, FR(d->rt));
	return 0;
}

static INT32 f_ctc2(const dinst *d, UINT32)
{
	if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) return 1;
	side_effects++;
	PsxGteWriteCtrl(d->rd, FR(d->rt));
	return 0;
}

static INT32 f_lwc2(const dinst *d, UINT32)
{
	if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) return 1;
	UINT32 a = FR(d->rs) + d->imm, o;
	if (a & 3) return 1;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	side_effects++;
	PsxGteWriteData(d->rt, rd_le32(m));
	return 0;
}

static INT32 f_swc2(const dinst *d, UINT32)
{
	if ((cpu.cp0[CP0_SR] & SR_CU2) == 0) return 1;
	UINT32 a = FR(d->rs) + d->imm, o;
	if (a & 3) return 1;
	UINT8 *m = fast_mem(a, &o);
	if (!m) return 1;
	side_effects++;
	wr_le32(m, PsxGteReadData(d->rt));
	if (o != ~0U) code_written(o);
	return 0;
}

#undef FAST_ALU
#undef FAST_IMM
#undef FR

// ---- decoding

enum { DK_NORMAL = 0, DK_BRANCH, DK_END, DK_LOAD };	// DK_END: stop the block after this one

// registers read / written by an instruction (bit n = $n), conservative for odd ones
static void reg_use(UINT32 op, UINT32 *rd, UINT32 *wr)
{
	UINT32 rs = 1 << ((op >> 21) & 31), rt = 1 << ((op >> 16) & 31), rdm = 1 << ((op >> 11) & 31);
	*rd = 0; *wr = 0;

	switch (op >> 26) {
		case 0x00:
			switch (op & 0x3f) {
				case 0x00: case 0x02: case 0x03: *rd = rt; *wr = rdm; return;
				case 0x04: case 0x06: case 0x07: *rd = rs | rt; *wr = rdm; return;
				case 0x08: *rd = rs; return;
				case 0x09: *rd = rs; *wr = rdm; return;
				case 0x0c: case 0x0d: return;
				case 0x10: case 0x12: *wr = rdm; return;
				case 0x11: case 0x13: *rd = rs; return;
				case 0x18: case 0x19: case 0x1a: case 0x1b: *rd = rs | rt; return;
				case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25:
				case 0x26: case 0x27: case 0x2a: case 0x2b: *rd = rs | rt; *wr = rdm; return;
			}
		break;
		case 0x01: *rd = rs; *wr = 1u << 31; return;
		case 0x02: return;
		case 0x03: *wr = 1u << 31; return;
		case 0x04: case 0x05: *rd = rs | rt; return;
		case 0x06: case 0x07: *rd = rs; return;
		case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: *rd = rs; *wr = rt; return;
		case 0x0f: *wr = rt; return;
		case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: *rd = rs; *wr = rt; return;
		case 0x22: case 0x26: *rd = rs | rt; *wr = rt; return;
		case 0x28: case 0x29: case 0x2a: case 0x2b: case 0x2e: *rd = rs | rt; return;
		case 0x32: case 0x3a: *rd = rs; return;
		case 0x12:
			if ((op >> 25) & 1) return;	// GTE command: no CPU registers
			switch ((op >> 21) & 0x1f) {
				case 0x00: case 0x02: *wr = rt; return;
				case 0x04: case 0x06: *rd = rt; return;
			}
		break;
	}
	*rd = ~0U; *wr = ~0U;	// COP0/COP2 and the rest: assume everything
}

// fills d, returns the DK_ kind
static INT32 decode(dinst *d, UINT32 op)
{
	d->op = op;
	d->rs = (op >> 21) & 31; d->rt = (op >> 16) & 31; d->rd = (op >> 11) & 31; d->sa = (op >> 6) & 31;
	d->imm = (UINT32)(INT32)(INT16)(op & 0xffff);
	d->fn = NULL;
	d->slow = 0;
	d->commit_now = 0;
	d->branch = 0;
	{ UINT32 r, w; reg_use(op, &r, &w); d->use = r | w; }

	switch (op >> 26) {
		case 0x00:
			switch (op & 0x3f) {
				case 0x00: d->fn = f_sll; break;
				case 0x02: d->fn = f_srl; break;
				case 0x03: d->fn = f_sra; break;
				case 0x04: d->fn = f_sllv; break;
				case 0x06: d->fn = f_srlv; break;
				case 0x07: d->fn = f_srav; break;
				case 0x08: d->fn = f_jr; return DK_BRANCH;
				case 0x09: d->fn = f_jalr; return DK_BRANCH;
				case 0x0c: case 0x0d: return DK_END;
				case 0x10: d->fn = f_mfhi; break;
				case 0x11: d->fn = f_mthi; break;
				case 0x12: d->fn = f_mflo; break;
				case 0x13: d->fn = f_mtlo; break;
				case 0x18: d->fn = f_mult; break;
				case 0x19: d->fn = f_multu; break;
				case 0x1a: d->fn = f_div; break;
				case 0x1b: d->fn = f_divu; break;
				case 0x20: d->fn = f_add; break;
				case 0x21: d->fn = f_addu; break;
				case 0x22: d->fn = f_sub; break;
				case 0x23: d->fn = f_subu; break;
				case 0x24: d->fn = f_and; break;
				case 0x25: d->fn = f_or; break;
				case 0x26: d->fn = f_xor; break;
				case 0x27: d->fn = f_nor; break;
				case 0x2a: d->fn = f_slt; break;
				case 0x2b: d->fn = f_sltu; break;
				default: return DK_END;	// reserved instruction
			}
			return DK_NORMAL;

		case 0x01: d->fn = f_regimm; return DK_BRANCH;
		case 0x02: d->fn = f_j;      return DK_BRANCH;
		case 0x03: d->fn = f_jal;    return DK_BRANCH;
		case 0x04: d->fn = f_beq;    return DK_BRANCH;
		case 0x05: d->fn = f_bne;    return DK_BRANCH;
		case 0x06: d->fn = f_blez;   return DK_BRANCH;
		case 0x07: d->fn = f_bgtz;   return DK_BRANCH;

		case 0x08: d->fn = f_addi; return DK_NORMAL;
		case 0x09: d->fn = f_addiu; return DK_NORMAL;
		case 0x0a: d->fn = f_slti; return DK_NORMAL;
		case 0x0b: d->fn = f_sltiu; return DK_NORMAL;
		case 0x0c: d->fn = f_andi; d->imm = op & 0xffff; return DK_NORMAL;
		case 0x0d: d->fn = f_ori;  d->imm = op & 0xffff; return DK_NORMAL;
		case 0x0e: d->fn = f_xori; d->imm = op & 0xffff; return DK_NORMAL;
		case 0x0f: d->fn = f_lui;  d->imm = (op & 0xffff) << 16; return DK_NORMAL;

		case 0x10: return DK_END;	// COP0: SR / cause writes, RFE
		case 0x12:
			// COP2: MFC2 / CFC2 are delayed loads, the rest just runs on the full path
			if ((op >> 25) & 1) { d->fn = f_cop2cmd; return DK_NORMAL; }	// GTE command
			switch ((op >> 21) & 0x1f) {
				case 0x00: d->fn = f_mfc2; return DK_LOAD;
				case 0x02: d->fn = f_cfc2; return DK_LOAD;
				case 0x04: d->fn = f_mtc2; return DK_NORMAL;
				case 0x06: d->fn = f_ctc2; return DK_NORMAL;
			}
			return DK_END;

		case 0x20: d->fn = f_lb;  return DK_LOAD;
		case 0x21: d->fn = f_lh;  return DK_LOAD;
		case 0x22: return DK_LOAD;	// LWL
		case 0x23: d->fn = f_lw;  return DK_LOAD;
		case 0x24: d->fn = f_lbu; return DK_LOAD;
		case 0x25: d->fn = f_lhu; return DK_LOAD;
		case 0x26: return DK_LOAD;	// LWR
		case 0x28: d->fn = f_sb; return DK_NORMAL;
		case 0x29: d->fn = f_sh; return DK_NORMAL;
		case 0x2a: return DK_NORMAL;	// SWL
		case 0x2b: d->fn = f_sw; return DK_NORMAL;
		case 0x2e: return DK_NORMAL;	// SWR
		case 0x32: d->fn = f_lwc2; return DK_NORMAL;
		case 0x3a: d->fn = f_swc2; return DK_NORMAL;
	}
	return DK_END;
}

// ---------------------------------------------------------------------------
// Dynamic recompiler (x86 and x64)
//
// Each cached block is translated once into native code. ALU ops, shifts,
// multiplies, branches and RAM loads / stores are emitted inline and work on
// cpu.r[] in memory (no register allocation); scratchpad accesses, GTE ops and
// divides call the C handlers above. Anything else, or a handler that declines,
// makes the native code return that instruction's index and block_run()
// finishes the block on the interpreter from there, so the semantics are
// exactly the fast handlers' (load delays, idle detection bookkeeping, code
// invalidation, ...). Interrupts and events are still handled between blocks.
//
// Native code: INT32 fn(void), returns the index of the first instruction not
// executed (the block length when it ran to the end).
//
// Register use: base registers for cpu, jx, psx_ram and code_line (callee
// saved, so C helper calls keep them), eax / ecx / edx as scratch.
//   x64: rbx = &cpu, rbp = &jx, r12 = psx_ram, r13 = code_line
//   x86: ebx = &cpu, esi = &jx, edi = psx_ram, ebp = code_line

#include <stddef.h>

#if !defined(PSX_NO_DRC) && (defined(__x86_64__) || defined(_M_X64) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86))
#define PSX_DRC 1
#endif

#ifdef PSX_DRC

#if defined(__x86_64__) || defined(_M_X64) || defined(_M_AMD64)
#define DRC_HOST64 1
#else
#define DRC_HOST64 0
#endif

#if defined(_MSC_VER) && defined(_M_IX86)
#define JITCALL __cdecl
#elif defined(__i386__)
#define JITCALL __attribute__((cdecl))
#else
#define JITCALL
#endif

#if defined(_WIN32)
#ifndef _WINDOWS_
#if DRC_HOST64
typedef unsigned __int64 drc_size_t;
#else
typedef unsigned long drc_size_t;
#endif
extern "C" __declspec(dllimport) void * __stdcall VirtualAlloc(void *lpAddress, drc_size_t dwSize, unsigned long flAllocationType, unsigned long flProtect);
extern "C" __declspec(dllimport) int __stdcall VirtualFree(void *lpAddress, drc_size_t dwSize, unsigned long dwFreeType);
#endif
#define DRC_MEM_COMMIT		0x1000
#define DRC_MEM_RESERVE		0x2000
#define DRC_MEM_RELEASE		0x8000
#define DRC_PAGE_EXECUTE_READWRITE	0x40
#else
#include <sys/mman.h>
#endif

typedef INT32 (JITCALL *drc_fn)();

#define DRC_BUF_SIZE	(32 * 1024 * 1024)
#define DRC_BLOCK_MAX	(16 * 1024)		// worst case code for one block (checked while emitting)

static UINT8  *drc_buf = NULL;
static UINT32  drc_used = 0;
static INT32   drc_enabled = 1;			// PsxSetDrc()
static INT32   drc_m64 = DRC_HOST64;	// code generation mode (only ever the host's outside of tests)

static void drc_alloc()
{
	if (drc_buf) return;
#if defined(_WIN32)
	drc_buf = (UINT8 *)VirtualAlloc(NULL, DRC_BUF_SIZE, DRC_MEM_COMMIT | DRC_MEM_RESERVE, DRC_PAGE_EXECUTE_READWRITE);
#else
	void *p = mmap(NULL, DRC_BUF_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	drc_buf = (p == MAP_FAILED) ? NULL : (UINT8 *)p;
#endif
	drc_used = 0;
}

static void drc_free()
{
	if (drc_buf == NULL) return;
#if defined(_WIN32)
	VirtualFree(drc_buf, 0, DRC_MEM_RELEASE);
#else
	munmap(drc_buf, DRC_BUF_SIZE);
#endif
	drc_buf = NULL;
	drc_used = 0;
}

// ---- C entry points for the generated code (fixed calling convention)

static INT32 JITCALL drc_handler(const dinst *d, UINT32 pc) { return d->fn(d, pc); }
static void JITCALL drc_idle_note(UINT32 from, UINT32 target) { idle_note_branch(from, target); }
static void JITCALL drc_code_written(UINT32 off) { if (code_word(off)) code_invalidate_line(off >> 8); }

#define DRC_WRAP(n) static INT32 JITCALL drcw_##n(const dinst *d, UINT32 pc) { return n(d, pc); }
DRC_WRAP(f_lw) DRC_WRAP(f_lhu) DRC_WRAP(f_lh) DRC_WRAP(f_lbu) DRC_WRAP(f_lb)
DRC_WRAP(f_sw) DRC_WRAP(f_sh) DRC_WRAP(f_sb)
DRC_WRAP(f_div) DRC_WRAP(f_divu)
DRC_WRAP(f_cop2cmd) DRC_WRAP(f_mfc2) DRC_WRAP(f_cfc2) DRC_WRAP(f_mtc2) DRC_WRAP(f_ctc2)
DRC_WRAP(f_lwc2) DRC_WRAP(f_swc2)
#undef DRC_WRAP

// ---- emitter

enum { RAX = 0, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };

static UINT8 *ep, *eend;
static INT32  eovf;

static inline void eb(UINT32 b) { if (ep < eend) *ep++ = (UINT8)b; else eovf = 1; }
static inline void ed(UINT32 d) { eb(d); eb(d >> 8); eb(d >> 16); eb(d >> 24); }

// base registers per mode
static INT32 R_CPU, R_CTX, R_RAM, R_CL;

#define NOREG	-1

// [prefix] [rex] op... modrm [sib] [disp]: reg field 'reg', memory [base + index*(1 << scale) + disp]
static void e_rm(const UINT8 *op, INT32 oplen, INT32 reg, INT32 base, INT32 index, INT32 scale, INT32 disp, INT32 w, INT32 p66)
{
	if (p66) eb(0x66);
	if (drc_m64) {
		INT32 rex = (w ? 8 : 0) | ((reg & 8) ? 4 : 0) | ((index != NOREG && (index & 8)) ? 2 : 0) | ((base & 8) ? 1 : 0);
		if (rex) eb(0x40 | rex);
	}
	for (INT32 i = 0; i < oplen; i++) eb(op[i]);

	INT32 mod;
	if (disp == 0 && (base & 7) != 5) mod = 0;
	else if (disp >= -128 && disp <= 127) mod = 1;
	else mod = 2;

	if (index != NOREG || (base & 7) == 4) {
		eb((mod << 6) | ((reg & 7) << 3) | 4);
		eb((scale << 6) | (((index == NOREG) ? 4 : index) & 7) << 3 | (base & 7));
	} else {
		eb((mod << 6) | ((reg & 7) << 3) | (base & 7));
	}
	if (mod == 1) eb(disp & 0xff);
	else if (mod == 2) ed(disp);
}

// register to register form (32 bit unless w)
static void e_rr(const UINT8 *op, INT32 oplen, INT32 reg, INT32 rm, INT32 w)
{
	if (drc_m64) {
		INT32 rex = (w ? 8 : 0) | ((reg & 8) ? 4 : 0) | ((rm & 8) ? 1 : 0);
		if (rex) eb(0x40 | rex);
	}
	for (INT32 i = 0; i < oplen; i++) eb(op[i]);
	eb(0xc0 | ((reg & 7) << 3) | (rm & 7));
}

#define OP1(a)		static const UINT8 o_##a[1]
static const UINT8 o_mov_load[1] = { 0x8b }, o_mov_store[1] = { 0x89 }, o_mov_store8[1] = { 0x88 };
static const UINT8 o_add[1] = { 0x03 }, o_or[1] = { 0x0b }, o_and[1] = { 0x23 }, o_sub[1] = { 0x2b }, o_xor[1] = { 0x33 }, o_cmp[1] = { 0x3b };
static const UINT8 o_cmp_store[1] = { 0x39 }, o_cmp_store8[1] = { 0x38 };
static const UINT8 o_movzx8[2] = { 0x0f, 0xb6 }, o_movsx8[2] = { 0x0f, 0xbe }, o_movzx16[2] = { 0x0f, 0xb7 }, o_movsx16[2] = { 0x0f, 0xbf };
static const UINT8 o_grp1_imm[1] = { 0x81 }, o_grp3[1] = { 0xf7 }, o_grp5[1] = { 0xff }, o_mov_imm_m[1] = { 0xc7 }, o_mov_imm8_m[1] = { 0xc6 };
static const UINT8 o_cmp_m8_imm[1] = { 0x80 }, o_shift_imm[1] = { 0xc1 }, o_shift_cl[1] = { 0xd3 };
#undef OP1

// cpu.r[n] / hi / lo and jx fields
#define CPU_R(n)	((INT32)(offsetof(psx_cpu_state, r) + (n) * 4))
#define CPU_HI		((INT32)offsetof(psx_cpu_state, hi))
#define CPU_LO		((INT32)offsetof(psx_cpu_state, lo))
#define CTX(f)		((INT32)offsetof(psx_jit_ctx, f))

static inline void ld_r(INT32 reg, INT32 n)		{ e_rm(o_mov_load, 1, reg, R_CPU, NOREG, 0, CPU_R(n), 0, 0); }
static inline void st_r(INT32 n, INT32 reg)		{ e_rm(o_mov_store, 1, reg, R_CPU, NOREG, 0, CPU_R(n), 0, 0); }
static inline void ld_m(INT32 reg, INT32 base, INT32 disp)	{ e_rm(o_mov_load, 1, reg, base, NOREG, 0, disp, 0, 0); }
static inline void st_m(INT32 base, INT32 disp, INT32 reg)	{ e_rm(o_mov_store, 1, reg, base, NOREG, 0, disp, 0, 0); }
static inline void st_imm(INT32 base, INT32 disp, UINT32 imm)	{ e_rm(o_mov_imm_m, 1, 0, base, NOREG, 0, disp, 0, 0); ed(imm); }
static inline void alu_rm(const UINT8 *op, INT32 reg, INT32 base, INT32 disp) { e_rm(op, 1, reg, base, NOREG, 0, disp, 0, 0); }
static inline void alu_imm(INT32 ext, INT32 reg, UINT32 imm)	{ e_rr(o_grp1_imm, 1, ext, reg, 0); ed(imm); }	// 81 /ext
static inline void shift_imm(INT32 ext, INT32 reg, INT32 n)		{ e_rr(o_shift_imm, 1, ext, reg, 0); eb(n); }	// c1 /ext
static inline void shift_cl(INT32 ext, INT32 reg)				{ e_rr(o_shift_cl, 1, ext, reg, 0); }			// d3 /ext
static inline void mov_rr(INT32 dst, INT32 src)					{ e_rr(o_mov_load, 1, dst, src, 0); }
static inline void mov_imm(INT32 reg, UINT32 imm)				{ if (drc_m64 && (reg & 8)) eb(0x41); eb(0xb8 + (reg & 7)); ed(imm); }

static void mov_ptr(INT32 reg, const void *p)	// pointer sized immediate
{
	if (drc_m64) {
		UINT64 v = (UINT64)(size_t)p;
		eb(0x48 | ((reg & 8) ? 1 : 0)); eb(0xb8 + (reg & 7));
		ed((UINT32)v); ed((UINT32)(v >> 32));
	} else {
		eb(0xb8 + (reg & 7)); ed((UINT32)(size_t)p);
	}
}

static inline void push_r(INT32 reg)	{ if (drc_m64 && (reg & 8)) eb(0x41); eb(0x50 + (reg & 7)); }
static inline void pop_r(INT32 reg)		{ if (drc_m64 && (reg & 8)) eb(0x41); eb(0x58 + (reg & 7)); }

static inline void sp_adjust(INT32 n)	// add esp/rsp, n (n may be negative), multiple of 4
{
	if (drc_m64) eb(0x48);
	eb(0x83); eb(n < 0 ? 0xec : 0xc4); eb(n < 0 ? -n : n);
}

static inline void test_eax_eax()		{ eb(0x85); eb(0xc0); }
static inline void setcc_movzx(INT32 cc)	{ eb(0x0f); eb(0x90 + cc); eb(0xc0); eb(0x0f); eb(0xb6); eb(0xc0); }	// setcc al; movzx eax, al

enum { CC_O = 0, CC_NO, CC_B, CC_AE, CC_E, CC_NE, CC_BE, CC_A, CC_S, CC_NS, CC_P, CC_NP, CC_L, CC_GE, CC_LE, CC_G };

// forward jumps (rel32), patched by jmp_here()
static inline UINT8 *jcc_fwd(INT32 cc)	{ eb(0x0f); eb(0x80 + cc); UINT8 *p = ep; ed(0); return p; }
static inline UINT8 *jmp_fwd()			{ eb(0xe9); UINT8 *p = ep; ed(0); return p; }
static inline void jmp_here(UINT8 *p)
{
	if (eovf || p == NULL) return;
	INT32 rel = (INT32)(ep - (p + 4));
	p[0] = rel; p[1] = rel >> 8; p[2] = rel >> 16; p[3] = rel >> 24;
}

static UINT8 *e_epilogue_jumps[BLK_MAX * 8 + 8];
static INT32  e_nepi;

static UINT32 e_block_id;		// block being translated
static UINT32 e_block_pc;

// return 'idx' from the block (jx.exit_block tells block_run which block it was;
// cpu.pc / npc are set to the block start, as block_run expects)
static void e_exit(INT32 idx)
{
	st_imm(R_CTX, CTX(m_exit_block), e_block_id);
	st_imm(R_CPU, (INT32)offsetof(psx_cpu_state, pc), e_block_pc);
	st_imm(R_CPU, (INT32)offsetof(psx_cpu_state, npc), e_block_pc + 4);
	mov_imm(RAX, idx);
	UINT8 *p = jmp_fwd();
	if (e_nepi < (INT32)(sizeof(e_epilogue_jumps) / sizeof(e_epilogue_jumps[0]))) e_epilogue_jumps[e_nepi++] = p;
	else eovf = 1;
}

// call fn(a1, a2); a1 pointer sized, a2 32 bit. Clobbers eax, ecx, edx (and r8-r11).
static void e_call2(const void *fn, const void *a1, UINT32 a2)
{
	if (drc_m64) {
#if defined(_WIN32)
		mov_ptr(RCX, a1); mov_imm(RDX, a2);
#else
		mov_ptr(RDI, a1); mov_imm(RSI, a2);
#endif
		mov_ptr(RAX, fn);
		eb(0xff); eb(0xd0);	// call rax
	} else {
		sp_adjust(-8);
		eb(0x68); ed(a2);					// push a2
		eb(0x68); ed((UINT32)(size_t)a1);	// push a1
		mov_ptr(RAX, fn);
		eb(0xff); eb(0xd0);	// call eax
		sp_adjust(16);
	}
}

// call fn(reg value) for one 32 bit argument held in ecx
static void e_call1_ecx(const void *fn)
{
	if (drc_m64) {
#if defined(_WIN32)
		// already in ecx
#else
		mov_rr(RDI, RCX);
#endif
		mov_ptr(RAX, fn);
		eb(0xff); eb(0xd0);
	} else {
		sp_adjust(-12);
		eb(0x51);	// push ecx
		mov_ptr(RAX, fn);
		eb(0xff); eb(0xd0);
		sp_adjust(16);
	}
}

// handler call that may decline: exit with idx when it returns non zero
static void e_call_handler(const void *fn, const dinst *d, UINT32 pc, INT32 idx)
{
	e_call2(fn, d, pc);
	test_eax_eax();
	UINT8 *ok = jcc_fwd(CC_E);
	e_exit(idx);
	jmp_here(ok);
}

static void e_prologue()
{
	if (drc_m64) {
		push_r(RBX); push_r(RBP); push_r(R12); push_r(R13);
		sp_adjust(-40);			// 32 bytes Win64 shadow space, keeps rsp 16 byte aligned at calls
	} else {
		push_r(RBX); push_r(RSI); push_r(RDI); push_r(RBP);
		sp_adjust(-12);			// keeps esp 16 byte aligned at calls
	}
	mov_ptr(R_CPU, &cpu);
	mov_ptr(R_CTX, &jx);
	mov_ptr(R_RAM, psx_ram);
	mov_ptr(R_CL, code_line);
}

static void e_epilogue()
{
	if (drc_m64) {
		sp_adjust(40);
		pop_r(R13); pop_r(R12); pop_r(RBP); pop_r(RBX);
	} else {
		sp_adjust(12);
		pop_r(RBP); pop_r(RDI); pop_r(RSI); pop_r(RBX);
	}
	eb(0xc3);
}

// ---- translation of one instruction

// branch epilogue: jx.blk_end_pc = taken ? target : pc + 8, jx.blk_have_end = 1.
// 'nt' is the not-taken jump (NULL when always taken).
static void e_branch_end(UINT8 *nt, UINT32 pc, UINT32 target, INT32 idle_candidate)
{
	st_imm(R_CTX, CTX(m_blk_end_pc), target);
	if (idle_candidate) e_call2((const void *)drc_idle_note, (const void *)(size_t)pc, target);	// pc goes as the pointer sized arg
	UINT8 *done = NULL;
	if (nt) {
		done = jmp_fwd();
		jmp_here(nt);
		st_imm(R_CTX, CTX(m_blk_end_pc), pc + 8);
	}
	jmp_here(done);
	st_imm(R_CTX, CTX(m_blk_have_end), 1);
}

static INT32 is_idle_candidate(UINT32 from, UINT32 target)
{
	return target <= from && (from - target) <= 1024;
}

// RAM fast path address check. eax = r[rs] + imm on entry; on the fast path ecx =
// RAM offset. Jumps for the slow path are added to 'slow' (returns count).
static INT32 e_ram_address(INT32 rs, UINT32 imm, INT32 align, UINT8 **slow)
{
	INT32 n = 0;
	ld_r(RAX, rs);
	if (imm) alu_imm(0, RAX, imm);
	if (align) { eb(0xa8); eb(align); slow[n++] = jcc_fwd(CC_NE); }	// test al, align
	alu_imm(7, RAX, 0xc0000000);							// cmp eax, 0xc0000000
	slow[n++] = jcc_fwd(CC_AE);
	mov_rr(RCX, RAX);
	alu_imm(4, RCX, 0x1fffffff);							// and ecx, 0x1fffffff
	alu_imm(7, RCX, psx_ram_window);						// cmp ecx, window
	slow[n++] = jcc_fwd(CC_AE);
	alu_imm(4, RCX, psx_ram_mask);							// and ecx, mask
	return n;
}

static void e_load(const dinst *d, UINT32 pc, INT32 idx, INT32 kind, const void *slowfn)
{
	UINT8 *slow[4];
	INT32 align = (kind == 1) ? 3 : (kind == 2 || kind == 3) ? 1 : 0;
	INT32 ns = e_ram_address(d->rs, d->imm, align, slow);

	switch (kind) {
		case 1: e_rm(o_mov_load, 1, RDX, R_RAM, RCX, 0, 0, 0, 0); break;
		case 2: e_rm(o_movzx16, 2, RDX, R_RAM, RCX, 0, 0, 0, 0); break;
		case 3: e_rm(o_movsx16, 2, RDX, R_RAM, RCX, 0, 0, 0, 0); break;
		case 4: e_rm(o_movzx8, 2, RDX, R_RAM, RCX, 0, 0, 0, 0); break;
		default: e_rm(o_movsx8, 2, RDX, R_RAM, RCX, 0, 0, 0, 0); break;
	}
	st_r(d->rt, RDX);
	// poll_record(rt, a, v, kind)
	st_m(R_CTX, CTX(m_poll_addr) + d->rt * 4, RAX);
	st_m(R_CTX, CTX(m_poll_val) + d->rt * 4, RDX);
	e_rm(o_mov_imm8_m, 1, 0, R_CTX, NOREG, 0, CTX(m_poll_kind) + d->rt, 0, 0); eb(kind);

	UINT8 *done = jmp_fwd();
	for (INT32 i = 0; i < ns; i++) jmp_here(slow[i]);
	e_call_handler(slowfn, d, pc, idx);
	jmp_here(done);
}

static void e_store(const dinst *d, UINT32 pc, INT32 idx, INT32 size, const void *slowfn)
{
	UINT8 *slow[4];
	INT32 align = (size == 4) ? 3 : (size == 2) ? 1 : 0;
	INT32 ns = e_ram_address(d->rs, d->imm, align, slow);

	ld_r(RDX, d->rt);
	{
		// side_effects++ when the store changes memory (stack stores too: a delay loop may count in a local)
		switch (size) {
			case 4: e_rm(o_cmp_store, 1, RDX, R_RAM, RCX, 0, 0, 0, 0); break;
			case 2: e_rm(o_cmp_store, 1, RDX, R_RAM, RCX, 0, 0, 0, 1); break;
			default: e_rm(o_cmp_store8, 1, RDX, R_RAM, RCX, 0, 0, 0, 0); break;
		}
		UINT8 *same = jcc_fwd(CC_E);
		e_rm(o_grp5, 1, 0, R_CTX, NOREG, 0, CTX(m_side_effects), 0, 0);	// inc dword [jx.side_effects]
		jmp_here(same);
	}
	switch (size) {
		case 4: e_rm(o_mov_store, 1, RDX, R_RAM, RCX, 0, 0, 0, 0); break;
		case 2: e_rm(o_mov_store, 1, RDX, R_RAM, RCX, 0, 0, 0, 1); break;
		default: e_rm(o_mov_store8, 1, RDX, R_RAM, RCX, 0, 0, 0, 0); break;
	}
	// cached code in this RAM line? (code_line[off >> 8])
	mov_rr(RAX, RCX);
	shift_imm(5, RAX, 8);								// shr eax, 8
	e_rm(o_cmp_m8_imm, 1, 7, R_CL, RAX, 0, 0, 0, 0); eb(0);	// cmp byte [cl + rax], 0
	UINT8 *nocode = jcc_fwd(CC_E);
	e_call1_ecx((const void *)drc_code_written);
	jmp_here(nocode);

	UINT8 *done = jmp_fwd();
	for (INT32 i = 0; i < ns; i++) jmp_here(slow[i]);
	e_call_handler(slowfn, d, pc, idx);
	jmp_here(done);
}

// returns 0 when the rest of the block can't be translated (an exit was emitted)
static INT32 e_inst(const dinst *d, UINT32 pc, INT32 idx)
{
	const dinst_fn fn = d->fn;
	const INT32 rs = d->rs, rt = d->rt, rd = d->rd, sa = d->sa;
	const UINT32 imm = d->imm;

	if (fn == f_nop) return 1;
	if (fn == f_full) { e_exit(idx); return 0; }

	// three register ALU ops
	const UINT8 *alu = NULL;
	if (fn == f_addu) alu = o_add;
	else if (fn == f_subu) alu = o_sub;
	else if (fn == f_and) alu = o_and;
	else if (fn == f_or) alu = o_or;
	else if (fn == f_xor) alu = o_xor;
	else if (fn == f_nor) alu = o_or;
	if (alu) {
		ld_r(RAX, rs);
		alu_rm(alu, RAX, R_CPU, CPU_R(rt));
		if (fn == f_nor) { eb(0xf7); eb(0xd0); }	// not eax
		st_r(rd, RAX);
		return 1;
	}
	if (fn == f_slt || fn == f_sltu) {
		ld_r(RAX, rs);
		alu_rm(o_cmp, RAX, R_CPU, CPU_R(rt));
		setcc_movzx(fn == f_slt ? CC_L : CC_B);
		st_r(rd, RAX);
		return 1;
	}

	// shifts
	if (fn == f_sll || fn == f_srl || fn == f_sra) {
		ld_r(RAX, rt);
		if (sa) shift_imm(fn == f_sll ? 4 : fn == f_srl ? 5 : 7, RAX, sa);
		st_r(rd, RAX);
		return 1;
	}
	if (fn == f_sllv || fn == f_srlv || fn == f_srav) {
		ld_r(RCX, rs);
		ld_r(RAX, rt);
		shift_cl(fn == f_sllv ? 4 : fn == f_srlv ? 5 : 7, RAX);
		st_r(rd, RAX);
		return 1;
	}

	// hi / lo
	if (fn == f_mfhi) { ld_m(RAX, R_CPU, CPU_HI); st_r(rd, RAX); return 1; }
	if (fn == f_mflo) { ld_m(RAX, R_CPU, CPU_LO); st_r(rd, RAX); return 1; }
	if (fn == f_mthi) { ld_r(RAX, rs); st_m(R_CPU, CPU_HI, RAX); return 1; }
	if (fn == f_mtlo) { ld_r(RAX, rs); st_m(R_CPU, CPU_LO, RAX); return 1; }
	if (fn == f_mult || fn == f_multu) {
		ld_r(RAX, rs);
		e_rm(o_grp3, 1, fn == f_mult ? 5 : 4, R_CPU, NOREG, 0, CPU_R(rt), 0, 0);	// imul / mul dword [rt]
		st_m(R_CPU, CPU_LO, RAX);
		st_m(R_CPU, CPU_HI, RDX);
		return 1;
	}
	if (fn == f_div)  { e_call2((const void *)drcw_f_div, d, pc); return 1; }
	if (fn == f_divu) { e_call2((const void *)drcw_f_divu, d, pc); return 1; }

	// trapping add / sub: overflow goes back to the interpreter, which raises the exception
	if (fn == f_add || fn == f_sub || fn == f_addi) {
		ld_r(RAX, rs);
		if (fn == f_addi) alu_imm(0, RAX, imm);
		else alu_rm(fn == f_add ? o_add : o_sub, RAX, R_CPU, CPU_R(rt));
		UINT8 *ok = jcc_fwd(CC_NO);
		e_exit(idx);
		jmp_here(ok);
		st_r(fn == f_addi ? rt : rd, RAX);
		return 1;
	}

	// immediate ops
	if (fn == f_addiu) {
		if (rs == 0) st_imm(R_CPU, CPU_R(rt), imm);
		else { ld_r(RAX, rs); if (imm) alu_imm(0, RAX, imm); st_r(rt, RAX); }
		return 1;
	}
	if (fn == f_andi || fn == f_ori || fn == f_xori) {
		ld_r(RAX, rs);
		alu_imm(fn == f_andi ? 4 : fn == f_ori ? 1 : 6, RAX, imm);
		st_r(rt, RAX);
		return 1;
	}
	if (fn == f_slti || fn == f_sltiu) {
		ld_r(RAX, rs);
		alu_imm(7, RAX, imm);
		setcc_movzx(fn == f_slti ? CC_L : CC_B);
		st_r(rt, RAX);
		return 1;
	}
	if (fn == f_lui) { st_imm(R_CPU, CPU_R(rt), imm); return 1; }

	// memory
	if (fn == f_lw)  { e_load(d, pc, idx, 1, (const void *)drcw_f_lw); return 1; }
	if (fn == f_lhu) { e_load(d, pc, idx, 2, (const void *)drcw_f_lhu); return 1; }
	if (fn == f_lh)  { e_load(d, pc, idx, 3, (const void *)drcw_f_lh); return 1; }
	if (fn == f_lbu) { e_load(d, pc, idx, 4, (const void *)drcw_f_lbu); return 1; }
	if (fn == f_lb)  { e_load(d, pc, idx, 5, (const void *)drcw_f_lb); return 1; }
	if (fn == f_sw)  { e_store(d, pc, idx, 4, (const void *)drcw_f_sw); return 1; }
	if (fn == f_sh)  { e_store(d, pc, idx, 2, (const void *)drcw_f_sh); return 1; }
	if (fn == f_sb)  { e_store(d, pc, idx, 1, (const void *)drcw_f_sb); return 1; }

	// branches (the next instruction is the delay slot)
	if (fn == f_beq || fn == f_bne) {
		UINT32 t = pc + 4 + (imm << 2);
		ld_r(RAX, rs);
		alu_rm(o_cmp, RAX, R_CPU, CPU_R(rt));
		UINT8 *nt = jcc_fwd(fn == f_beq ? CC_NE : CC_E);
		e_branch_end(nt, pc, t, is_idle_candidate(pc, t));
		return 1;
	}
	if (fn == f_blez || fn == f_bgtz) {
		UINT32 t = pc + 4 + (imm << 2);
		ld_r(RAX, rs);
		test_eax_eax();
		UINT8 *nt = jcc_fwd(fn == f_blez ? CC_G : CC_LE);
		e_branch_end(nt, pc, t, is_idle_candidate(pc, t));
		return 1;
	}
	if (fn == f_regimm) {
		UINT32 t = pc + 4 + (imm << 2);
		ld_r(RAX, rs);							// condition uses the value before the link write
		if ((rt & 0x1e) == 0x10) st_imm(R_CPU, CPU_R(31), pc + 8);
		test_eax_eax();
		UINT8 *nt = jcc_fwd((rt & 1) ? CC_S : CC_NS);	// BGEZ: not taken when negative; BLTZ: when not
		e_branch_end(nt, pc, t, is_idle_candidate(pc, t));
		return 1;
	}
	if (fn == f_j || fn == f_jal) {
		UINT32 t = ((pc + 4) & 0xf0000000) | ((d->op & 0x03ffffff) << 2);
		if (fn == f_jal) st_imm(R_CPU, CPU_R(31), pc + 8);
		e_branch_end(NULL, pc, t, fn == f_j && is_idle_candidate(pc, t));
		return 1;
	}
	if (fn == f_jr || fn == f_jalr) {
		ld_r(RAX, rs);
		if (fn == f_jalr) st_imm(R_CPU, CPU_R(rd), pc + 8);
		st_m(R_CTX, CTX(m_blk_end_pc), RAX);
		st_imm(R_CTX, CTX(m_blk_have_end), 1);
		return 1;
	}

	// GTE and the rest: call the handler
	const void *w = (const void *)drc_handler;
	if (fn == f_cop2cmd) w = (const void *)drcw_f_cop2cmd;
	else if (fn == f_mfc2) w = (const void *)drcw_f_mfc2;
	else if (fn == f_cfc2) w = (const void *)drcw_f_cfc2;
	else if (fn == f_mtc2) w = (const void *)drcw_f_mtc2;
	else if (fn == f_ctc2) w = (const void *)drcw_f_ctc2;
	else if (fn == f_lwc2) w = (const void *)drcw_f_lwc2;
	else if (fn == f_swc2) w = (const void *)drcw_f_swc2;
	e_call_handler(w, d, pc, idx);
	return 1;
}

// the block ran to the end: jump straight into the next block when the
// cycle budget allows, the target isn't an armed idle loop head (the main loop
// checks those) and the jump cache knows it; otherwise write back pc and
// return -1. Interrupts can't become pending while native code runs (nothing
// it calls touches the IRQ controller), so they need no check here.
static void e_chain(const dinst *ins, INT32 n, UINT32 pc)
{
	INT32 dynamic = 0;
	if (n >= 2 && ins[n - 2].branch) {
		ld_m(RAX, R_CTX, CTX(m_blk_end_pc));
		dynamic = (ins[n - 2].fn == f_jr || ins[n - 2].fn == f_jalr);
	} else {
		mov_imm(RAX, pc + n * 4);
	}

	UINT8 *out[4];
	INT32 no = 0;

	e_rm(o_grp1_imm, 1, 5, R_CTX, NOREG, 0, CTX(m_budget), 0, 0); ed(n);		// sub dword [budget], n
	out[no++] = jcc_fwd(CC_LE);
	alu_rm(o_cmp, RAX, R_CTX, CTX(m_idle_armed_pc));
	out[no++] = jcc_fwd(CC_E);
	if (dynamic) { eb(0xa8); eb(3); out[no++] = jcc_fwd(CC_NE); }				// test al, 3

	mov_rr(RCX, RAX);
	shift_imm(5, RCX, 2);
	alu_imm(4, RCX, JCACHE_MASK);
	shift_imm(4, RCX, 4);														// 16 byte entries
	e_rm(o_cmp, 1, RAX, R_CTX, RCX, 0, CTX(m_jcache), 0, 0);					// cmp eax, [jcache + rcx].pc
	out[no++] = jcc_fwd(CC_NE);
	e_rm(o_grp5, 1, 4, R_CTX, RCX, 0, CTX(m_jcache) + 8, 0, 0);				// jmp [jcache + rcx].entry

	for (INT32 i = 0; i < no; i++) jmp_here(out[i]);
	st_m(R_CPU, (INT32)offsetof(psx_cpu_state, pc), RAX);
	alu_imm(0, RAX, 4);
	st_m(R_CPU, (INT32)offsetof(psx_cpu_state, npc), RAX);
	mov_imm(RAX, (UINT32)-1);
	UINT8 *p = jmp_fwd();
	if (e_nepi < (INT32)(sizeof(e_epilogue_jumps) / sizeof(e_epilogue_jumps[0]))) e_epilogue_jumps[e_nepi++] = p;
	else eovf = 1;
}

static void drc_set_mode(INT32 m64)
{
	drc_m64 = m64;
	if (m64) { R_CPU = RBX; R_CTX = RBP; R_RAM = R12; R_CL = R13; }
	else     { R_CPU = RBX; R_CTX = RSI; R_RAM = RDI; R_CL = RBP; }
}

// translate n decoded instructions starting at virtual address pc into 'out'
// (at most 'room' bytes); returns the code size, 0 on failure
static UINT32 drc_translate(UINT8 *out, UINT32 room, const dinst *ins, INT32 n, UINT32 pc, UINT32 block_id, UINT32 *chain_off)
{
	ep = out; eend = out + room; eovf = 0; e_nepi = 0;
	e_block_id = block_id;
	e_block_pc = pc;

	e_prologue();
	*chain_off = (UINT32)(ep - out);				// blocks jumping in from another block start here
	st_imm(R_CTX, CTX(m_blk_have_end), 0);

	INT32 i;
	for (i = 0; i < n; i++)
		if (!e_inst(&ins[i], pc + i * 4, i)) break;
	if (i == n) e_chain(ins, n, pc);

	// all exits land here with eax = return value
	for (INT32 k = 0; k < e_nepi; k++) jmp_here(e_epilogue_jumps[k]);
	e_epilogue();

	return eovf ? 0 : (UINT32)(ep - out);
}

// compile a block; NULL when the recompiler is off or out of room
static void *drc_compile(const dinst *ins, INT32 n, UINT32 pc, UINT32 block_id, void **chain)
{
	*chain = NULL;
	if (!drc_enabled || drc_buf == NULL) return NULL;
	if (drc_used + DRC_BLOCK_MAX > DRC_BUF_SIZE) return NULL;	// block_flush() makes room

	drc_set_mode(DRC_HOST64);
	UINT8 *out = drc_buf + drc_used;
	UINT32 chain_off = 0;
	UINT32 len = drc_translate(out, DRC_BLOCK_MAX, ins, n, pc, block_id, &chain_off);
	if (len == 0) return NULL;

	drc_used = (drc_used + len + 15) & ~15;
	*chain = out + chain_off;
	return out;
}

static inline INT32 drc_full()
{
	return drc_buf && drc_used + DRC_BLOCK_MAX > DRC_BUF_SIZE;
}

static void drc_reset()
{
	drc_used = 0;
	for (INT32 i = 0; i <= JCACHE_MASK; i++) jx.m_jcache[i].pc = ~0U;
}

#else	// no recompiler for this host

static inline void drc_alloc() {}
static inline void drc_free() {}
static inline void *drc_compile(const dinst *, INT32, UINT32, UINT32, void **chain) { *chain = NULL; return NULL; }
static inline INT32 drc_full() { return 0; }
static void drc_reset() {}
static INT32 drc_enabled = 0;
typedef INT32 (*drc_fn)();

#endif

// compile the block at virtual address pc, returns its index or -1
static INT32 block_compile(UINT32 pc)
{
	UINT32 p = pc & 0x1fffffff, off, size;
	const UINT8 *src;
	UINT32 *map;
	INT32 in_ram;

	if (pc >= 0xc0000000) return -1;
	if (p < psx_ram_window) { off = p & psx_ram_mask; size = psx_ram_size; src = psx_ram; map = blk_map_ram; in_ram = 1; }
	else if (p >= 0x1fc00000) { off = p & psx_bios_mask; size = psx_bios_mask + 1; src = psx_bios; map = blk_map_bios; in_ram = 0; }
	else return -1;

	if (blk_pool_used + BLK_MAX > BLK_POOL || blk_count >= BLK_COUNT || drc_full()) block_flush();

	dinst *ins = &blk_pool[blk_pool_used];
	INT32 kind[BLK_MAX];
	INT32 n = 0;

	while (n < BLK_MAX && off + n * 4 < size) {
		UINT32 op = rd_le32(src + off + n * 4);
		INT32 k = decode(&ins[n], op);

		if (k == DK_BRANCH) {
			// keep the branch and its delay slot together
			if (n + 2 > BLK_MAX || off + (n + 1) * 4 >= size) {
				if (n == 0) { ins[n].fn = NULL; kind[n++] = k; }	// lone branch: the full path handles the slot
				break;
			}
			ins[n].branch = 1;
			kind[n++] = k;
			kind[n] = decode(&ins[n], rd_le32(src + off + n * 4));
			if (kind[n] == DK_BRANCH) { kind[n] = DK_END; ins[n].fn = NULL; }	// branch in a delay slot
			n++;
			break;
		}

		kind[n++] = k;
		if (k == DK_END) break;
	}

	// pick fast / full path per instruction, keeping load delays exact
	INT32 pending = 0;	// a load from before the block is checked when the block starts
	for (INT32 i = 0; i < n; i++) {
		dinst *d = &ins[i];
		d->slow = (d->fn == NULL || pending);
		pending = 0;

		if (kind[i] == DK_LOAD) {
			INT32 hidden = 0;	// the next instruction can't see when the load lands
			if (i + 1 < n) {
				UINT32 r, w;
				reg_use(ins[i + 1].op, &r, &w);
				UINT32 bit = 1u << ((d->op >> 16) & 31);
				hidden = !((r | w) & bit);
			}
			if (hidden) d->commit_now = 1;
			else { d->slow = 1; pending = 1; }
		}
	}

	// one dispatch for everything: full path instructions get a stub that
	// declines, and fast ones whose only effect is writing $zero become nops
	for (INT32 i = 0; i < n; i++) {
		dinst *d = &ins[i];
		if (d->slow || d->fn == NULL) { d->fn = f_full; continue; }

		UINT32 op = d->op, dst = 32, keep = 32;	// keep: writes $zero but must still run
		switch (op >> 26) {
			case 0x00:
				switch (op & 0x3f) {
					case 0x00: case 0x02: case 0x03: case 0x04: case 0x06: case 0x07:
					case 0x10: case 0x12: case 0x21: case 0x23: case 0x24: case 0x25:
					case 0x26: case 0x27: case 0x2a: case 0x2b: dst = d->rd; break;
					case 0x20: case 0x22: keep = d->rd; break;		// overflow trap
					case 0x09: if (d->rd == 0) d->fn = f_jr; break;	// JALR $zero = JR
				}
			break;
			case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f:
				dst = d->rt;
			break;
			case 0x08:												// overflow trap
			case 0x20: case 0x21: case 0x23: case 0x24: case 0x25:	// may be an I/O read
				keep = d->rt;
			break;
			case 0x12:
				if (!((op >> 25) & 1) && (((op >> 21) & 0x1f) == 0x00 || ((op >> 21) & 0x1f) == 0x02)) keep = d->rt;
			break;
		}
		if (dst == 0) d->fn = f_nop;
		if (keep == 0) d->fn = f_full;	// the full path keeps $zero at zero
	}

	if (in_ram) {
		UINT32 lines = psx_ram_size >> 8;
		code_line[off >> 8] = 1;
		code_line[((off + n * 4 - 1) >> 8) % lines] = 1;
		for (INT32 i = 0; i < n; i++) {
			UINT32 w = ((off + i * 4) & psx_ram_mask) >> 2;
			code_bits[w >> 5] |= 1u << (w & 31);
		}
	}

	cblock *b = &blk_list[blk_count];
	b->first = blk_pool_used;
	b->len = n;
	b->native = drc_compile(ins, n, pc, blk_count, &b->native_chain);
	b->native_pc = pc;
	blk_pool_used += n;
	map[off >> 2] = ++blk_count;
	return blk_count - 1;
}

static inline cblock *block_lookup(UINT32 pc)
{
	UINT32 p = pc & 0x1fffffff, id;
	if (pc >= 0xc0000000) return NULL;
	if (p < psx_ram_window) id = blk_map_ram[(p & psx_ram_mask) >> 2];
	else if (p >= 0x1fc00000) id = blk_map_bios[(p & psx_bios_mask) >> 2];
	else return NULL;

	if (id == 0) {
		INT32 n = block_compile(pc);
		if (n < 0) return NULL;
		id = n + 1;
	}
	return &blk_list[id - 1];
}

// one instruction on the full path (cpu.pc / npc / delay_slot / ld_* are live)
static inline INT32 step_full(UINT32 op)
{
	cur_pc = cpu.pc;
	cur_in_delay = cpu.delay_slot;
	exc_taken = 0;
	new_ld_reg = 0;
	next_delay = 0;

	cpu.pc = cpu.npc;
	cpu.npc += 4;

	execute_one(op);

	cpu.total_cycles++;

	if (exc_taken) {
		cpu.delay_slot = 0;
		cpu.r[0] = 0;
		return 1;
	}

	if (cpu.ld_reg) cpu.r[cpu.ld_reg] = cpu.ld_val;
	cpu.ld_reg = new_ld_reg;
	cpu.ld_val = new_ld_val;
	cpu.delay_slot = next_delay;
	cpu.r[0] = 0;
	return 0;
}

static void block_run(const cblock *b)
{
	const dinst *d = &blk_pool[b->first];
	const dinst *end = d + b->len;
	const dinst *acct = d;	// first instruction not yet added to total_cycles;
							// acct == d also means cpu.pc / npc / delay_slot are live
	UINT32 pc = cpu.pc;

	blk_have_end = 0;

	// a load still in flight from before the block lands now unless the first
	// instruction touches that register (then it runs on the full path)
	INT32 force_full = 0;
	if (cpu.ld_reg) {
		if (d->use & (1u << cpu.ld_reg)) force_full = 1;
		else { cpu.r[cpu.ld_reg] = cpu.ld_val; cpu.ld_reg = 0; }
	}

	// recompiled code runs from the start; it returns where the interpreter
	// has to take over (the block length when it ran to the end)
	if (b->native && !force_full && pc == b->native_pc) {
		jx.m_jcache[(pc >> 2) & JCACHE_MASK].pc = pc;
		jx.m_jcache[(pc >> 2) & JCACHE_MASK].entry.p = b->native_chain;

		// cycles native code may run through blocks before the main loop must look;
		// completed blocks are taken off it, the cycles are accounted here
		UINT64 room = (stop_at > cpu.total_cycles) ? stop_at - cpu.total_cycles : 0;
		INT32 budget0 = (room > 0x40000000) ? 0x40000000 : (INT32)room;
		jx.m_budget = budget0;

		INT32 done = ((drc_fn)b->native)();
		cpu.total_cycles += budget0 - jx.m_budget;
		if (done < 0) return;		// ran to the end (maybe through more blocks); pc is written back

		// returned part way through a block (possibly a later one it jumped to)
		b = &blk_list[jx.m_exit_block];
		d = &blk_pool[b->first];
		acct = d;
		end = d + b->len;
		pc = cpu.pc;
		d += done;
		pc += done * 4;
	}

	for (; d < end; d++, pc += 4)
	{
		if (force_full) force_full = 0;
		else if (d->fn(d, pc) == 0) continue;

		// full path
		if (acct != d) {
			cpu.total_cycles += d - acct;
			// after a fast branch this is its delay slot
			cpu.pc = pc;
			cpu.npc = blk_have_end ? blk_end_pc : pc + 4;
			cpu.delay_slot = blk_have_end;
		}
		acct = d + 1;

		if (step_full(d->op)) return;	// exception: the handler address is in cpu.pc

		if (d->branch) { blk_end_pc = cpu.npc; blk_have_end = 1; }

		if (d->commit_now && cpu.ld_reg) {
			cpu.r[cpu.ld_reg] = cpu.ld_val;
			cpu.ld_reg = 0;
			cpu.r[0] = 0;
		}
	}

	if (acct != end) {
		cpu.total_cycles += end - acct;
		cpu.pc = blk_have_end ? blk_end_pc : pc;
		cpu.npc = cpu.pc + 4;
		cpu.delay_slot = 0;
	}
}

// Is the exit test of the loop that just branched back to its head a value
// loaded from RAM that is still the same in memory? Returns the address or ~0.
static UINT32 wait_poll_address()
{
	UINT32 bop = fetch(idle_branch_pc);
	UINT32 rs = (bop >> 21) & 0x1f, rt = (bop >> 16) & 0x1f, reg = 0;

	switch (bop >> 26) {
		case 0x01: case 0x06: case 0x07: reg = rs; break;
		case 0x04: case 0x05:
			if (rt == 0) reg = rs;
			else if (rs == 0) reg = rt;
		break;
	}
	if (reg == 0 || poll_kind[reg] == 0 || cpu.r[reg] != poll_val[reg]) return ~0U;

	UINT32 a = poll_addr[reg], p = a & 0x1fffffff;
	const UINT8 *m;
	if (a >= 0xc0000000) return ~0U;
	if (is_ram(p)) m = psx_ram + (p & psx_ram_mask);
	else if ((p & 0xfffffc00) == 0x1f800000) m = psx_scratch + (p & 0x3ff);
	else return ~0U;	// I/O: leave alone

	UINT32 v;
	switch (poll_kind[reg]) {
		case 1: v = rd_le32(m); break;
		case 2: v = rd_le16(m); break;
		case 3: v = (UINT32)(INT32)(INT16)rd_le16(m); break;
		case 4: v = *m; break;
		default: v = (UINT32)(INT32)(INT8)*m; break;
	}
	return (v == poll_val[reg]) ? a : ~0U;
}

INT32 PsxRun(INT32 nCycles)
{
	const UINT64 start = cpu.total_cycles;
	run_end = start + nCycles;
	stop_at = (next_event < run_end) ? next_event : run_end;

	for (;;)
	{
		if (cpu.total_cycles >= stop_at) {
			if (cpu.total_cycles >= run_end) break;
			if (cpu.total_cycles >= next_event) process_events();
			stop_at = (next_event < run_end) ? next_event : run_end;
		}

		// interrupt check
		if (irq_check) {
			if (irq_off_end && cpu.pc >= irq_off_start && cpu.pc <= irq_off_end) {
				cpu.imask = 0;
				psx_check_irq_line();
				if (!irq_check) continue;
			}
			cur_pc = cpu.pc;
			cur_in_delay = cpu.delay_slot;
			exc_taken = 0;
			new_ld_reg = 0;
			next_delay = 0;
			// the hardware lets a GTE command already in the pipeline complete
			UINT32 op = fetch(cpu.pc);
			if (gte_op_pending(op) && (cpu.cp0[CP0_SR] & SR_CU2))
				PsxGteCommand(op & 0x01ffffff);

			exception(EXC_INT);
			cpu.delay_slot = 0;
			cpu.r[0] = 0;
			cpu.total_cycles++;
			continue;
		}

		if (cpu.pc & 3) {
			cur_pc = cpu.pc;
			exc_taken = 0;
			cur_in_delay = 0; // EPC points at the bad address
			address_error(EXC_ADEL, cpu.pc);
			cpu.delay_slot = 0;
			cpu.total_cycles++;
			continue;
		}

		if (cpu.pc == idle_armed_pc && !cpu.delay_slot) {
			idle_armed_pc = ~0U;
			for (INT32 i = 0; i < IDLE_SLOTS; i++) {
				idle_loop *l = &idle[i];
				if (l->pc != cpu.pc) continue;

				// wait loop: short passes polling one unchanged RAM word with no I/O.
				// Only an interrupt can end it, so skip ahead to the next event.
				INT32 matched = 0;
				UINT32 waddr = wait_poll_address();
				// (the registers must be as on the last pass too: a load record can be
				// stale - a delay loop counting in another register is not waiting)
				if (waddr != ~0U && l->wvalid && l->waddr == waddr && l->wext == ext_effects &&
					(cpu.total_cycles - l->inst) <= 256 && l->valid &&
					memcmp(l->regs, cpu.r, sizeof(cpu.r)) == 0)
				{
					matched = 1;
					if (++l->wcount >= 4) {
						if (stop_at > cpu.total_cycles + 1)
							cpu.total_cycles = stop_at - 1;
						l->wcount = 3;	// keep skipping while the loop stays unchanged
					}
				} else {
					l->wcount = 0;
				}
				l->wvalid = (waddr != ~0U);
				l->waddr = waddr;
				l->wext = ext_effects;

				if (l->valid && (cpu.total_cycles - l->inst) <= 4096 && side_effects == l->side &&
					l->regs[32] == cpu.hi && l->regs[33] == cpu.lo &&
					l->regs[34] == cpu.ld_reg && (cpu.ld_reg == 0 || l->regs[35] == cpu.ld_val) &&
					memcmp(l->regs, cpu.r, sizeof(cpu.r)) == 0)
				{
					matched = 1;
					if (++l->count >= 3) {
						if (stop_at > cpu.total_cycles + 1)
							cpu.total_cycles = stop_at - 1;
						l->count = 0;
					}
				} else {
					l->count = 0;
				}

				memcpy(l->regs, cpu.r, sizeof(cpu.r));
				l->regs[32] = cpu.hi; l->regs[33] = cpu.lo;
				l->regs[34] = cpu.ld_reg; l->regs[35] = cpu.ld_val;
				l->side = side_effects;
				l->inst = cpu.total_cycles;
				l->valid = 1;

				if (matched) {
					l->miss = 0;
					l->cool_len = 8;
				} else if (++l->miss >= 8) {
					l->miss = 0;
					l->cool = l->cool_len;
					if (l->cool_len < 512) l->cool_len *= 2;
				}
				break;
			}
		}

		// cached blocks; single steps for delay slots entered from outside a
		// block, cache isolation (BIOS cache flush) and code outside RAM / BIOS
		const cblock *b = (cpu.delay_slot || (cpu.cp0[CP0_SR] & SR_ISC)) ? NULL : block_lookup(cpu.pc);
		if (b) {
			block_run(b);
		} else {
			step_full(fetch(cpu.pc));
		}
	}

	INT32 ran = (INT32)(cpu.total_cycles - start);
	run_end = stop_at = 0;
	return ran;
}

// recompiler on / off (no effect on hosts without one); drops all cached code
void PsxSetDrc(INT32 nEnable)
{
	drc_enabled = nEnable ? 1 : 0;
	if (code_line) block_flush();
}

INT32 PsxGetDrc()
{
#ifdef PSX_DRC
	return drc_enabled && drc_buf != NULL;
#else
	return 0;
#endif
}

void PsxRunEnd()
{
	run_end = stop_at = 0;	// stop after the current instruction
}

INT32 PsxIdle(INT32 nCycles)
{
	cpu.total_cycles += nCycles;
	return nCycles;
}

INT32 PsxTotalCycles()
{
	return (INT32)(cpu.total_cycles - cpu.frame_start);
}

void PsxNewFrame()
{
	cpu.frame_start = cpu.total_cycles;
	PsxGpuVblankEnd();
}

void PsxSetFrameTiming(INT32 nCyclesPerFrame, INT32 nLinesPerFrame)
{
	psx_cycles_per_frame = nCyclesPerFrame;
	psx_lines_per_frame = nLinesPerFrame;
}

INT32 PsxGpuCurrentLine()
{
	if (psx_cycles_per_frame <= 0) return 0;
	UINT64 pos = cpu.total_cycles - cpu.frame_start;
	return (INT32)((pos * psx_lines_per_frame) / psx_cycles_per_frame) % psx_lines_per_frame;
}

void PsxVblank()
{
	PsxGpuVblank();
	PsxSetIRQ(PSX_IRQ_VBLANK);
}

// ---------------------------------------------------------------------------
// Setup

void PsxSetReadHandlers(UINT8 (*r8)(UINT32), UINT16 (*r16)(UINT32), UINT32 (*r32)(UINT32))
{
	ext_r8 = r8; ext_r16 = r16; ext_r32 = r32;
}

void PsxSetWriteHandlers(void (*w8)(UINT32, UINT8), void (*w16)(UINT32, UINT16), void (*w32)(UINT32, UINT32))
{
	ext_w8 = w8; ext_w16 = w16; ext_w32 = w32;
}

void PsxMapReadOnly(UINT32 nStart, UINT32 nEnd, UINT8 *pMem)
{
	for (UINT32 a = nStart; a <= nEnd && a >= nStart; a += (1 << RO_PAGE_SHIFT)) {
		if (a < RO_BASE || a >= RO_BASE + (RO_PAGES << RO_PAGE_SHIFT)) continue;
		ro_map[(a - RO_BASE) >> RO_PAGE_SHIFT] = pMem ? (pMem + (a - nStart)) : NULL;
		if ((UINT64)a + (1 << RO_PAGE_SHIFT) > 0xffffffffULL) break;
	}
}

void PsxSetDmaReadCallback(INT32 nChannel, void (*fn)(UINT32 *, UINT32, INT32))
{
	if (nChannel >= 0 && nChannel < 7) dma_read_cb[nChannel] = fn;
}

void PsxSetDmaWriteCallback(INT32 nChannel, void (*fn)(UINT32 *, UINT32, INT32))
{
	if (nChannel >= 0 && nChannel < 7) dma_write_cb[nChannel] = fn;
}

UINT32 PsxGetExpBase() { return cpu.memctrl[0]; }
UINT8 *PsxGetRam() { return psx_ram; }
UINT32 PsxGetRamSize() { return psx_ram_size; }
UINT32 PsxGetPC() { return cpu.pc; }

void PsxSetPC(UINT32 nPC)
{
	psx_reset_caches();
	cpu.pc = nPC;
	cpu.npc = nPC + 4;
	cpu.delay_slot = 0;
}

UINT32 PsxGetGPR(INT32 nReg) { return cpu.r[nReg & 31]; }
void PsxSetGPR(INT32 nReg, UINT32 nVal) { if (nReg & 31) cpu.r[nReg & 31] = nVal; }

void PsxWriteRomLong(UINT32 nAddress, UINT32 nData)
{
	wr_le32(psx_bios + (nAddress & psx_bios_mask & ~3), nData);
	if (code_line) block_flush();
}

void PsxSetBiosOverlay(UINT32 nStart, UINT32 nEnd)
{
	bios_ovl_lo = nStart & 0x1fffffff;
	bios_ovl_len = (nEnd > nStart) ? (nEnd - nStart) : 0;
}

void PsxSetSpuHandlers(UINT16 (*r16)(UINT32), void (*w16)(UINT32, UINT16))
{
	spu_r16 = r16;
	spu_w16 = w16;
}

// instruction rate: only safe straight before PsxReset() (cycle counts restart from 0)
void PsxSetCpuHz(INT32 nCpuHz)
{
	psx_cpu_hz = nCpuHz;
	psx_cycles_per_frame = nCpuHz / 60;
	sio_raw = 0;
	PsxSpuSetCpuHz(nCpuHz);
}

INT32 PsxGetCpuHz()
{
	return psx_cpu_hz;
}

void PsxInit(INT32 nRamSize, UINT8 *pBios, INT32 nBiosSize, INT32 nCpuHz, INT32 nGpuType, INT32 nVramLines)
{
	gpu_packet_cb = NULL;
	psx_ram_size = nRamSize;
	psx_ram_mask = nRamSize - 1;
	psx_ram = (UINT8 *)BurnMalloc(nRamSize);
	psx_scratch = (UINT8 *)BurnMalloc(0x400);
	psx_spu_regs = (UINT8 *)BurnMalloc(0x400);
	psx_exp2 = (UINT8 *)BurnMalloc(0x1000);
	psx_bios = pBios;
	psx_bios_mask = nBiosSize - 1;
	psx_cpu_hz = nCpuHz;
	psx_cycles_per_frame = nCpuHz / 60;
	gpu_console_fill = 0;
	spu_dma_ticks = 0;
	PsxSetIrqOffLoop(0, 0);
	gpu_dma_paced = 1;	// (all boards: linked-list GPU DMA goes at the GPU's speed)

	memset(ro_map, 0, sizeof(ro_map));
	memset(dma_read_cb, 0, sizeof(dma_read_cb));
	memset(dma_write_cb, 0, sizeof(dma_write_cb));
	ext_r8 = NULL; ext_r16 = NULL; ext_r32 = NULL;
	ext_w8 = NULL; ext_w16 = NULL; ext_w32 = NULL;

	code_line = (UINT8 *)BurnMalloc(nRamSize >> 8);
	code_shadow = (UINT8 *)BurnMalloc(nRamSize);
	code_bits = (UINT32 *)BurnMalloc(nRamSize >> 5);
	blk_pool = (dinst *)BurnMalloc(BLK_POOL * sizeof(dinst));
	blk_list = (cblock *)BurnMalloc(BLK_COUNT * sizeof(cblock));
	blk_map_ram = (UINT32 *)BurnMalloc((nRamSize >> 2) * sizeof(UINT32));
	blk_map_bios = (UINT32 *)BurnMalloc((nBiosSize >> 2) * sizeof(UINT32));
	drc_alloc();	// no executable memory: blocks are interpreted
	block_flush();

	PsxGpuSetType(nGpuType);
	PsxGpuInit(nVramLines);

	memset(&cpu, 0, sizeof(cpu));

	CpuCheatRegister(0, &PsxConfig);
}

void PsxExit()
{
	BurnFree(psx_ram);
	BurnFree(psx_scratch);
	BurnFree(psx_spu_regs);
	BurnFree(psx_exp2);
	BurnFree(code_line);
	BurnFree(code_shadow);
	BurnFree(code_bits);
	BurnFree(blk_pool);
	BurnFree(blk_list);
	BurnFree(blk_map_ram);
	BurnFree(blk_map_bios);
	drc_free();
	psx_bios = NULL;
	bios_ovl_lo = bios_ovl_len = 0;
	PsxSpuExit();
	PsxGpuExit();
}

void PsxReset()
{
	memset(&cpu, 0, sizeof(cpu));
	memset(psx_ram, 0, psx_ram_size);
	memset(psx_scratch, 0, 0x400);
	memset(psx_spu_regs, 0, 0x400);
	memset(psx_exp2, 0, 0x1000);

	cpu.pc = 0xbfc00000;
	cpu.npc = cpu.pc + 4;
	cpu.cp0[CP0_SR] = SR_BEV;
	cpu.cp0[CP0_PRID] = 0x00000002;
	cpu.memctrl[0] = 0x1f000000;
	cpu.memctrl[1] = 0x1f802000;
	cpu.ram_config = 0x00000b88;
	cpu.dpcr = 0x07654321;
	for (INT32 i = 0; i < 3; i++) cpu.rc_event[i] = ~(UINT64)0;
	cpu.dma2_event = ~(UINT64)0;
	cpu.dma2_list = 0xffffff;
	cpu.dma2_clip[0] = cpu.dma2_clip[1] = 0;
	cpu.dma2_clip[2] = 1023; cpu.dma2_clip[3] = 511;
	cpu.dma2_ofs[0] = cpu.dma2_ofs[1] = 0;
	cpu.dma1_event = ~(UINT64)0;
	cpu.dma4_event = ~(UINT64)0;
	cpu.sio_event = ~(UINT64)0;
	cpu.spu_event = ~(UINT64)0;
	cpu.dev_event = ~(UINT64)0;
	cpu.sio_stat = 0x0005;
	cpu.sio_baud = 0x88;
	next_event = ~(UINT64)0;

	psx_ram_window = ram_window_from_config();
	psx_reset_caches();

	PsxGteReset();
	PsxGpuReset();
	PsxMdecReset();
	PsxSpuReset();
}

INT32 PsxScan(INT32 nAction)
{
	if (nAction & ACB_VOLATILE) {
		ScanVar(&cpu, sizeof(cpu), "PSX CPU");

		// a state load (run-ahead loads one every frame) only drops the
		// compiled code whose RAM really changed, instead of all of it
		const UINT32 lines = psx_ram_size >> 8;
		const UINT32 old_window = psx_ram_window;
		if (nAction & ACB_WRITE) {
			for (UINT32 l = 0; l < lines; l++)
				if (code_line[l]) memcpy(code_shadow + (l << 8), psx_ram + (l << 8), 256);
		}

		ScanVar(psx_ram, psx_ram_size, "PSX RAM");

		if (nAction & ACB_WRITE) {
			for (UINT32 l = 0; l < lines; l++)
				if (code_line[l] && memcmp(code_shadow + (l << 8), psx_ram + (l << 8), 256)) code_invalidate_line(l);
		}

		ScanVar(psx_scratch, 0x400, "PSX Scratchpad");

		ScanVar(psx_spu_regs, 0x400, "PSX SPU regs");

		ScanVar(psx_exp2, 0x1000, "PSX EXP2");

		PsxGteScan(nAction);
		PsxGpuScan(nAction);
		PsxMdecScan(nAction);
		PsxSpuScan(nAction);

		if (nAction & ACB_WRITE) {
			psx_ram_window = ram_window_from_config();
			if (psx_ram_window != old_window) psx_reset_caches();
			else psx_reset_state_caches();
			rcnt_recalc_next_event();
		}
	}

	return 0;
}

// ---------------------------------------------------------------------------
// cpu_core_config glue

void PsxOpen(INT32) {}
void PsxClose() {}
INT32 PsxGetActive() { return 0; }

UINT8 PsxCheatRead(UINT32 a)
{
	return phys_read32(a & ~3) >> ((a & 3) * 8);
}

void PsxCheatWrite(UINT32 a, UINT8 d)
{
	UINT32 p = a & 0x1fffffff;
	if (p < psx_ram_window) { psx_ram[p & psx_ram_mask] = d; code_written(p & psx_ram_mask); }
	else if ((p & 0xfffffc00) == 0x1f800000) psx_scratch[p & 0x3ff] = d;	// scratchpad (aerofgts keeps lives, bombs etc. there)
}

static void core_set_irq(INT32, INT32 line, INT32 state)
{
	if (state) PsxSetIRQ(line);
}

static INT32 core_scan(INT32 nAction) { return PsxScan(nAction); }

cpu_core_config PsxConfig =
{
	"R3000A",
	PsxOpen,
	PsxClose,
	PsxCheatRead,
	PsxCheatWrite,
	PsxGetActive,
	PsxTotalCycles,
	PsxNewFrame,
	PsxIdle,
	core_set_irq,
	PsxRun,
	PsxRunEnd,
	PsxReset,
	core_scan,
	PsxExit,
	0x100000000ULL,
	0
};
