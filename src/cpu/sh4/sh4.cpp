/* ported from mame 0.155 */
/*
Copyright (c) 1997-2015 Nicola Salmoria and the MAME team
Redistributions may not be sold, nor may they be used in a commercial product or activity.
*/
/*****************************************************************************
 *
 *   sh4.c
 *   Portable Hitachi SH-4 (SH7750 family) emulator
 *
 *   By R. Belmont, based on sh2.c by Juergen Buchmueller, Mariusz Wojcieszek,
 *      Olivier Galibert, Sylvain Glaize, and James Forshaw.
 *
 *
 *   TODO: FPU
 *         DMA
 *         on-board peripherals
 *
 *   DONE: boot/reset setup
 *         64-bit data bus
 *         banked registers
 *         additional registers for supervisor mode
 *         FPU status and data registers
 *         state save for the new registers
 *         interrupts
 *         store queues
 *
 *****************************************************************************/

#include "burnint.h"
#include "sh4_intf.h"
#include <stddef.h>
#include "sh4.h"
#include "sh4regs.h"
#include "sh4comn.h"
#include "sh3comn.h"
#include "sh4dmac.h"
#include "sh4tmu.h"
#include "math.h"

#define COMBINE_DATA(varptr)		(*(varptr) = (*(varptr) & ~mem_mask) | (data & mem_mask))

static int c_md2;
static int c_md1;
static int c_md0;
static int c_md6;
static int c_md4;
static int c_md3;
static int c_md5;
static int c_md7;
static int c_md8;
static int c_clock;

static UINT32  m_ppc;
static UINT32  m_pc;
static UINT32  m_spc;
static UINT32  m_pr;
static UINT32  m_sr;
static UINT32  m_ssr;
static UINT32  m_gbr;
static UINT32  m_vbr;
static UINT32  m_mach;
static UINT32  m_macl;
static UINT32  m_r[16];
static UINT32  m_rbnk[2][8];
static UINT32  m_sgr;
static UINT32  m_fr[16];
static UINT32  m_xf[16];
static UINT32  m_ea;
static UINT32  m_delay;
static UINT32  m_cpu_off;
static UINT32  m_pending_irq;
static UINT32  m_test_irq;
static UINT32  m_fpscr;
static UINT32  m_fpul;
static UINT32  m_dbr;

static UINT32  m_exception_priority[128];
static int     m_exception_requesting[128];

static UINT32  m_irq_line_state[17];

// sh4 internal
static UINT32 m_m[16384];

// timer regs handled manually for reuse
static UINT32 m_SH4_TSTR;
static UINT32 m_SH4_TCNT0;
static UINT32 m_SH4_TCNT1;
static UINT32 m_SH4_TCNT2;
static UINT32 m_SH4_TCR0;
static UINT32 m_SH4_TCR1;
static UINT32 m_SH4_TCR2;
static UINT32 m_SH4_TCOR0;
static UINT32 m_SH4_TCOR1;
static UINT32 m_SH4_TCOR2;
static UINT32 m_SH4_TOCR;
static UINT32 m_SH4_TCPR2;

// INTC regs
static UINT32 m_SH4_IPRA;

static UINT32 m_SH4_IPRC;

// DMAC regs
static UINT32 m_SH4_SAR0;
static UINT32 m_SH4_SAR1;
static UINT32 m_SH4_SAR2;
static UINT32 m_SH4_SAR3;

static UINT32 m_SH4_DAR0;
static UINT32 m_SH4_DAR1;
static UINT32 m_SH4_DAR2;
static UINT32 m_SH4_DAR3;

static UINT32 m_SH4_CHCR0;
static UINT32 m_SH4_CHCR1;
static UINT32 m_SH4_CHCR2;
static UINT32 m_SH4_CHCR3;

static UINT32 m_SH4_DMATCR0;
static UINT32 m_SH4_DMATCR1;
static UINT32 m_SH4_DMATCR2;
static UINT32 m_SH4_DMATCR3;

static UINT32 m_SH4_DMAOR;

static UINT32  m_nmi_line_state;

static UINT32  m_sleep_mode;

static int     m_frt_input;
static int     m_irln;
static int     m_internal_irq_level;
static int     m_internal_irq_vector;

/*emu_timer *m_dma_timer[4];
emu_timer *m_refresh_timer;
emu_timer *m_rtc_timer;
emu_timer *m_timer[3];*/

static UINT32  m_refresh_timer_base;
static int     m_dma_timer_active[4];
static UINT32  m_dma_source[4];
static UINT32  m_dma_destination[4];
static UINT32  m_dma_count[4];
static int     m_dma_wordsize[4];
static int     m_dma_source_increment[4];
static int     m_dma_destination_increment[4];
static int     m_dma_mode[4];

static int     m_sh4_icount;
static int     m_is_slave;
static int     m_cpu_clock;
static int     m_bus_clock;
static int     m_pm_clock;

static int	   m_pm_divider; // clock divider of timer unit

// for scaling up to the prescaler of timer unit when using cpu rate selection
// see notes in Sh3SetClockCV1k
#define ratio_multi 100000 // float -> int, format ii.fffff  (for speed)
static int     m_ratio;
static int     m_ratio_rev;

static int     m_fpu_sz;
static int     m_fpu_pr;
static int     m_ioport16_pullup;
static int     m_ioport16_direction;
static int     m_ioport4_pullup;
static int     m_ioport4_direction;

//static void    (*m_ftcsr_read_callback)(UINT32 data);

/* This MMU simulation is good for the simple remap used on Naomi GD-ROM SQ access *ONLY* */
static UINT32  m_sh4_tlb_address[64];
static UINT32  m_sh4_tlb_data[64];
static UINT8   m_sh4_mmu_enabled;

static int     m_cpu_type;

// sh3 internal
static UINT32  m_sh3internal_upper[0x3000/4];
static UINT32  m_sh3internal_lower[0x1000];

static INT32   sh3_total_cycles; // used externally (drivers/etc)

static INT32   sh3_end_run;

static UINT32  area_last = 0;
static UINT32  area_cur = 0;
static UINT32  area_write = 0;

// Wait state config (WCR2 -> AreaWS[7]) - see sh3comn.c
#define EAT(c) { sh3_total_cycles += c; }

// cycles left in the slice: the slice ends at sh3_run_end, only sh3_total_cycles moves
static INT32 sh3_run_end;
#define SH3_ICOUNT	(sh3_run_end - sh3_total_cycles)

#include "sh7709s.inc"
static INT32  AreaWS1[7];
static INT32  AreaWS2[7];
//extern int counter;
#if 0
static inline void WaitState(UINT32 a, UINT32 is_write) {
	// causes too much game-lag, perhaps I messed up the impl?
	extern int counter; // enabled via-debug counter (m/n keys in fbneo)
	if (counter) {
		area_cur = a & 0xff000000;
		if (area_cur != area_last || area_write != is_write) {
			EAT(AreaWS1[a >> (24+2)]);
		}
		area_last = area_cur;
		area_write = is_write;
	}
}
#else
#define WaitState
#endif

// logging stuff
static TCHAR *tag() { static TCHAR id[10] = _T("sh-3\0"); return &id[0]; }
#define logerror //(s, ...) bprintf(0, _T(s), __VA_ARGS__);
#define fatalerror(s, ...) bprintf(0, _T(s), __VA_ARGS__);
#define INPUT_LINE_NMI 0x20
#define CLEAR_LINE 0
#ifdef LSB_FIRST
#define NATIVE_ENDIAN_VALUE_LE_BE(le, be) (le)
#else
#define NATIVE_ENDIAN_VALUE_LE_BE(le, be) (be)
#endif

//-- timer jibbajabba --------------------+1
// simple timer system -dink 2019, v2 (2022-upgreydde ver.)
struct sh4_dtimer
{
	INT32 running;
	UINT32 time_trig;
	UINT32 time_current;
	INT32 timer_param;
	INT32 timer_prescaler;
	UINT32 prescale_counter;
	INT32 retrig;
	void (*timer_exec)(int);

	void scan() {
		SCAN_VAR(running);
		SCAN_VAR(time_trig);
		SCAN_VAR(time_current);
		SCAN_VAR(timer_param);
		SCAN_VAR(timer_prescaler);
		SCAN_VAR(prescale_counter);
		SCAN_VAR(retrig);
	}

	void start(UINT32 trig_at, INT32 tparam, INT32 run_now, INT32 retrigger) {
		running = run_now;
		if (tparam != -1) timer_param = tparam;
		time_trig = trig_at;
		time_current = 0;
		//prescale_counter = 0; <-- not here!
		retrig = retrigger;
		//if (counter) bprintf(0, _T("timer %d START:  %d  cycles - running: %d\n"), timer_param, time_trig, running);
		//if (counter) bprintf(0, _T("timer %d   running %d - timeleft  %d  time_trig %d  time_current %d\n"), timer_param, running, time_trig - time_current, time_trig, time_current);
	}

	void init(INT32 tparam, void (*callback)(int)) {
		config(tparam, callback);
		reset();
	}

	void config(INT32 tparam, void (*callback)(int)) {
		timer_param = tparam;
		timer_exec = callback;
		timer_prescaler = 1 * ratio_multi;
	}

	void set_prescaler(INT32 prescale) {
		timer_prescaler = prescale;
	}

	void run_prescale(INT32 cyc) {
		// 64-bit accumulator: timers are now advanced in batches (see sh4_timers_sync)
		UINT64 acc = (UINT64)prescale_counter + (UINT64)cyc * m_ratio;

		for (;;) {
			// note: the callback can & will restart the timer and change the prescaler
			UINT32 prescaler = (UINT32)timer_prescaler;
			if (acc < prescaler) break;

			UINT64 ticks = acc / prescaler;

			if (running == 0) {
				acc -= ticks * prescaler;
				break;
			}

			// ticks that can be skipped without reaching the trigger
			UINT32 left = (time_current < time_trig) ? (time_trig - time_current) : 0;
			if (left > 1) {
				UINT64 skip = ((UINT64)(left - 1) < ticks) ? (UINT64)(left - 1) : ticks;
				time_current += (UINT32)skip;
				acc -= skip * prescaler;
				continue;
			}

			acc -= prescaler;
			time_current += 1;

			if (time_current >= time_trig) { // should be while (retrig needs this, not used by sh4)
				if (retrig == 0) {
					running = 0;
				}
				if (timer_exec) {
					timer_exec(timer_param); // NOTE: this cb _might_ re-start/init the timer!
				}
			}
		}

		prescale_counter = (UINT32)acc;
	}

	// cpu cycles until the next call of the callback (0: on the next run, capped)
	UINT32 cycles_to_fire_prescale() {
		if (running == 0 || m_ratio <= 0) return 0x20000000;
		UINT64 ticks = (time_current < time_trig) ? (time_trig - time_current) : 1;
		UINT64 need = ticks * (UINT32)timer_prescaler - prescale_counter;
		UINT64 cyc = (need + m_ratio - 1) / m_ratio;
		return (cyc < 0x20000000) ? (UINT32)cyc : 0x20000000;
	}

	UINT32 cycles_to_fire() {
		if (running == 0) return 0x20000000;
		UINT32 left = (time_current < time_trig) ? (time_trig - time_current) : 0;
		return (left < 0x20000000) ? left : 0x20000000;
	}

	void run(INT32 cyc) {
		if (running) {
			time_current += cyc;

			if (time_current >= time_trig) { // should be while (retrig needs this, not used by sh4)
				//if (counter) bprintf(0, _T("timer %d hits @ %d\n"), timer_param, time_current);

				if (retrig == 0) {
					running = 0;
					//time_trig = -1;
					//stop();
					//break;
				}
				if (timer_exec) {
					timer_exec(timer_param); // NOTE: this cb _might_ re-start/init the timer!
				}
				//time_current -= time_trig;
			}
		}
	}

	void reset() {
		stop();
		prescale_counter = 0; // this must be free-running (only reset here!)
	}
	void stop() {
		running = 0;
		time_current = 0;
		timer_param = 0;
	}
	INT32 isrunning() {
		return running;
	}
	UINT32 timeleft() {
		return time_trig - time_current;
	}
};

static sh4_dtimer m_timer[3];
static sh4_dtimer m_dma_timer[4];
static sh4_dtimer cave_blitter_delay;

static void sh4_run_timers(INT32 cycles) {
	m_timer[0].run_prescale(cycles);
	m_timer[1].run_prescale(cycles);
	m_timer[2].run_prescale(cycles);

	m_dma_timer[0].run(cycles);
	m_dma_timer[1].run(cycles);
	m_dma_timer[2].run(cycles);
	m_dma_timer[3].run(cycles);

	cave_blitter_delay.run(cycles);
}

// Timers are advanced lazily: only when one of them is due, when the cpu touches the
// timer/dma registers, or when a device restarts a timer. The result is identical to
// running them after every instruction.
static INT32 tmr_last;			// sh3_total_cycles up to which the timers have run
static INT32 tmr_deadline;		// sh3_total_cycles at which a timer may fire (0: check now)
static INT32 sh3_step_start;	// sh3_total_cycles before the current instruction
static INT32 sh3_in_run;
static INT32 sh3_stop;			// min(tmr_deadline, sh3_run_end): leave the block when reached

#define SH3_STOP_UPDATE() { sh3_stop = (tmr_deadline < sh3_run_end) ? tmr_deadline : sh3_run_end; }

static void sh4_timers_sync_to(INT32 t)
{
	INT32 cyc = t - tmr_last;
	if (cyc > 0) {
		tmr_last = t;
		sh4_run_timers(cyc);
	}
}

static void sh4_timers_deadline()
{
	UINT32 c = m_timer[0].cycles_to_fire_prescale();
	UINT32 t;
	t = m_timer[1].cycles_to_fire_prescale(); if (t < c) c = t;
	t = m_timer[2].cycles_to_fire_prescale(); if (t < c) c = t;
	for (INT32 i = 0; i < 4; i++) {
		t = m_dma_timer[i].cycles_to_fire(); if (t < c) c = t;
	}
	t = cave_blitter_delay.cycles_to_fire(); if (t < c) c = t;

	tmr_deadline = tmr_last + (INT32)c;
	SH3_STOP_UPDATE();
}

// end of an instruction that reached the deadline
static void sh4_timers_step()
{
	sh4_timers_sync_to(sh3_step_start);
	sh4_timers_sync_to(sh3_total_cycles);
	sh4_timers_deadline();
}

// the cpu (or a device) is about to read or change timer state in the middle of an instruction
static void sh4_timers_sync()
{
	if (sh3_in_run) {
		sh4_timers_sync_to(sh3_step_start);
		tmr_deadline = 0;
	sh3_stop = 0;
		sh3_stop = 0;
	}
}

static void (*pCaveBlitterDelayFunc)(int);

void sh4_set_cave_blitter_delay_func(void (*pfunc)(int))
{
	pCaveBlitterDelayFunc = pfunc;
}

void sh4_set_cave_blitter_delay_timer(int cycles)
{
	sh4_timers_sync();
	cave_blitter_delay.start(cycles, -1, 1, 0);
}

static void cave_blitter_delay_func(int param)
{
	if (pCaveBlitterDelayFunc) {
		pCaveBlitterDelayFunc(0);
	}
}

void Sh3SetClockCV1k(INT32 clock)
{
	c_clock = clock;
	bprintf(0, _T("Sh3SetClockCV1k:  %d   tmu prescale %d\n"), c_clock, m_pm_divider);

	// cpu rate change
	// scale-up using integer representing floating point (ii.fffff, 1 = 100000 (ratio_multi))
	//m_ratio_needed = m_pm_divider * ratio_multi;
	m_ratio = ((double)(12800000 * 8) / clock) * ratio_multi;
	m_ratio_rev = ((double)clock / (12800000 * 8)) * ratio_multi;
}

INT32 sh4_get_cpu_speed() {
	return c_clock;
}

static void Sh3CacheFlushWritable();
static void Sh3BuildOpTable();

INT32 Sh3Scan(INT32 nAction)
{
	SCAN_VAR(m_ppc);
	SCAN_VAR(m_pc);
	SCAN_VAR(m_spc);
	SCAN_VAR(m_pr);
	SCAN_VAR(m_sr);
	SCAN_VAR(m_ssr);
	SCAN_VAR(m_gbr);
	SCAN_VAR(m_vbr);
	SCAN_VAR(m_mach);
	SCAN_VAR(m_macl);
	SCAN_VAR(m_r);
	SCAN_VAR(m_rbnk);
	SCAN_VAR(m_sgr);
	SCAN_VAR(m_fr);
	SCAN_VAR(m_xf);
	SCAN_VAR(m_ea);
	SCAN_VAR(m_delay);
	SCAN_VAR(m_cpu_off);
	SCAN_VAR(m_pending_irq);
	SCAN_VAR(m_test_irq);
	SCAN_VAR(m_fpscr);
	SCAN_VAR(m_fpul);
	SCAN_VAR(m_dbr);

	SCAN_VAR(m_exception_priority);
	SCAN_VAR(m_exception_requesting);

	SCAN_VAR(m_irq_line_state);

	SCAN_VAR(m_m);

	SCAN_VAR(m_SH4_TSTR);
	SCAN_VAR(m_SH4_TCNT0);
	SCAN_VAR(m_SH4_TCNT1);
	SCAN_VAR(m_SH4_TCNT2);
	SCAN_VAR(m_SH4_TCR0);
	SCAN_VAR(m_SH4_TCR1);
	SCAN_VAR(m_SH4_TCR2);
	SCAN_VAR(m_SH4_TCOR0);
	SCAN_VAR(m_SH4_TCOR1);
	SCAN_VAR(m_SH4_TCOR2);
	SCAN_VAR(m_SH4_TOCR);
	SCAN_VAR(m_SH4_TCPR2);

	SCAN_VAR(m_SH4_IPRA);

	SCAN_VAR(m_SH4_IPRC);


	SCAN_VAR(m_SH4_SAR0);
	SCAN_VAR(m_SH4_SAR1);
	SCAN_VAR(m_SH4_SAR2);
	SCAN_VAR(m_SH4_SAR3);

	SCAN_VAR(m_SH4_DAR0);
	SCAN_VAR(m_SH4_DAR1);
	SCAN_VAR(m_SH4_DAR2);
	SCAN_VAR(m_SH4_DAR3);

	SCAN_VAR(m_SH4_CHCR0);
	SCAN_VAR(m_SH4_CHCR1);
	SCAN_VAR(m_SH4_CHCR2);
	SCAN_VAR(m_SH4_CHCR3);

	SCAN_VAR(m_SH4_DMATCR0);
	SCAN_VAR(m_SH4_DMATCR1);
	SCAN_VAR(m_SH4_DMATCR2);
	SCAN_VAR(m_SH4_DMATCR3);

	SCAN_VAR(m_SH4_DMAOR);

	SCAN_VAR(m_nmi_line_state);

	SCAN_VAR(m_sleep_mode);

	SCAN_VAR(m_frt_input);
	SCAN_VAR(m_irln);
	SCAN_VAR(m_internal_irq_level);
	SCAN_VAR(m_internal_irq_vector);

	SCAN_VAR(m_refresh_timer_base);
	SCAN_VAR(m_dma_timer_active);
	SCAN_VAR(m_dma_source);
	SCAN_VAR(m_dma_destination);
	SCAN_VAR(m_dma_count);
	SCAN_VAR(m_dma_wordsize);
	SCAN_VAR(m_dma_source_increment);
	SCAN_VAR(m_dma_destination_increment);
	SCAN_VAR(m_dma_mode);

	SCAN_VAR(m_sh4_icount);
	SCAN_VAR(m_is_slave);
	SCAN_VAR(m_cpu_clock);
	SCAN_VAR(m_bus_clock);
	SCAN_VAR(m_pm_clock);

	SCAN_VAR(m_pm_divider); // timer clock prescaler
	SCAN_VAR(m_ratio);

	SCAN_VAR(m_fpu_sz);
	SCAN_VAR(m_fpu_pr);
	SCAN_VAR(m_ioport16_pullup);
	SCAN_VAR(m_ioport16_direction);
	SCAN_VAR(m_ioport4_pullup);
	SCAN_VAR(m_ioport4_direction);

	SCAN_VAR(m_sh4_tlb_address);
	SCAN_VAR(m_sh4_tlb_data);
	SCAN_VAR(m_sh4_mmu_enabled);

	SCAN_VAR(m_sh3internal_upper);
	SCAN_VAR(m_sh3internal_lower);

	SCAN_VAR(sh3_total_cycles);

	SCAN_VAR(sh3_end_run);

	SCAN_VAR(AreaWS1);
	SCAN_VAR(AreaWS2);
	SCAN_VAR(area_last);
	SCAN_VAR(area_write);

	m_timer[0].scan();
	m_timer[1].scan();
	m_timer[2].scan();

	m_dma_timer[0].scan();
	m_dma_timer[1].scan();
	m_dma_timer[2].scan();
	m_dma_timer[3].scan();

	cave_blitter_delay.scan();

	sh7709s_scan();

	if (nAction & ACB_WRITE) {
		Sh3CacheFlushWritable();
	}

	return 0;
}

//-- sh3 memory handler for Finalburn Neo ---------------------

#define SH3_BITS		(16)					// 16 = 0x10000 page size
#define SH3_PAGE_COUNT  (1 << (32 - SH3_BITS))	// Number of pages
#define SH3_SHIFT		(SH3_BITS)				// Shift value = page bits
#define SH3_PAGE_SIZE	(1 << SH3_BITS)			// Page size
#define SH3_PAGEM		(SH3_PAGE_SIZE - 1)
#define SH3_WADD		(SH3_PAGE_COUNT)		// Value to add for write section = Number of pages
#define SH3_MASK		(SH3_WADD - 1)

#define	SH3_MAXHANDLER	(8)

static UINT8 *MemMapR[SH3_PAGE_COUNT];
static UINT8 *MemMapW[SH3_PAGE_COUNT];
static UINT8 *MemMapF[SH3_PAGE_COUNT];
static pSh3ReadByteHandler ReadByte[SH3_MAXHANDLER];
static pSh3WriteByteHandler WriteByte[SH3_MAXHANDLER];
static pSh3ReadWordHandler ReadWord[SH3_MAXHANDLER];
static pSh3WriteWordHandler WriteWord[SH3_MAXHANDLER];
static pSh3ReadLongHandler ReadLong[SH3_MAXHANDLER];
static pSh3WriteLongHandler WriteLong[SH3_MAXHANDLER];

static pSh3ReadLongHandler ReadPort;
static pSh3WriteLongHandler WritePort;

//-- cached interpreter -------------------------------------------------------
// Decoded instructions are kept in blocks (straight-line code from an entry point up to an
// unconditional branch + its delay slot, TRAPA/SLEEP, a 64k page boundary or SH3_BLOCK_MAX).
// Each entry holds the final handler of the opcode, so replaying a block skips the fetch and
// both levels of the decode switch. Conditional branches don't end a block: the replay leaves
// as soon as the pc doesn't follow the block anymore.
// Define SH3_CACHED_INTERPRETER to 0 to fetch/decode every instruction (same handlers).

#ifndef SH3_CACHED_INTERPRETER
#define SH3_CACHED_INTERPRETER	1
#endif

#define SH3_BLOCK_MAX		64
#define SH3_FAST_ENTRIES	8192
#define SH3_ARENA_SIZE		(4 * 1024 * 1024)
#define SH3_CHUNK_SHIFT		6		// write invalidation granularity: 64 bytes

typedef void (*Sh3OpHandler)(const UINT16 opcode);

static Sh3OpHandler *Sh3OpTable = NULL;	// opcode -> final handler
static UINT8 *Sh3OpClass = NULL;		// opcode -> SH3_OP_PLAIN / SH3_OP_FLOW
#define SH3_OP_PLAIN	1
#define SH3_OP_FLOW		2

struct Sh3Insn {
	Sh3OpHandler fn;
	UINT16 op;
	UINT8 flow;		// can change pc / start a delay slot
	UINT8 run;		// number of "plain" instructions starting here (1 cycle, registers only)
};

struct Sh3Block {
	UINT16 start;	// offset in the 64k page
	UINT16 count;
	UINT32 checked;	// nLoadGen when its opcodes were last known to match memory
	Sh3Insn insn[1];
};

// one per distinct host memory page that code is fetched from (mirrors share it)
struct Sh3BlockPage {
	UINT8 *host;
	INT32 writable;							// the cpu can write this memory
	Sh3Block **sub[SH3_PAGE_SIZE / 0x1000];	// 2048 slots per 4k, allocated on first use
	UINT8 chunk[SH3_PAGE_SIZE >> SH3_CHUNK_SHIFT];	// chunks holding cached code
};

struct Sh3FastEntry {
	UINT32 pc;
	UINT32 gen;
	Sh3Block *b;
};

static Sh3BlockPage **CodeF = NULL;		// address page -> code page (fetch)
static Sh3BlockPage **CodeW = NULL;		// address page -> code page hit by writes there
static Sh3BlockPage **BlockPages = NULL;
static INT32 nBlockPages = 0;
static UINT8 *Arena = NULL;
static UINT32 ArenaUsed = 0;
static Sh3FastEntry *FastCache = NULL;
static UINT32 nFastGen = 1;
static UINT32 nLoadGen = 1;		// bumped by state loads

// state load (runahead does it every frame): writable memory may have changed behind our back.
// Blocks there are kept, and checked against memory the next time they are looked up.
static void Sh3CacheFlushWritable()
{
	nLoadGen++;
	nFastGen++;
	tmr_deadline = 0;
	sh3_stop = 0;
}

static void Sh3CacheFlush()
{
	for (INT32 i = 0; i < nBlockPages; i++) {
		Sh3BlockPage *bp = BlockPages[i];
		for (INT32 j = 0; j < SH3_PAGE_SIZE / 0x1000; j++) {
			if (bp->sub[j]) memset(bp->sub[j], 0, 2048 * sizeof(Sh3Block*));
		}
		memset(bp->chunk, 0, sizeof(bp->chunk));
	}
	ArenaUsed = 0;
	nFastGen++;
	tmr_deadline = 0; // leave the running block, if any
	sh3_stop = 0;
}

// the memory map changed: forget which pages hold code
static void Sh3CacheRemap()
{
	if (CodeF == NULL) return;
	Sh3CacheFlush();
	memset(CodeF, 0, SH3_PAGE_COUNT * sizeof(Sh3BlockPage*));
	memset(CodeW, 0, SH3_PAGE_COUNT * sizeof(Sh3BlockPage*));
}

static Sh3BlockPage *Sh3RegisterPage(UINT32 page, UINT8 *host)
{
	Sh3BlockPage *bp = NULL;
	for (INT32 i = 0; i < nBlockPages; i++) {
		if (BlockPages[i]->host == host) { bp = BlockPages[i]; break; }
	}

	if (bp == NULL) {
		bp = (Sh3BlockPage*)calloc(1, sizeof(Sh3BlockPage));
		bp->host = host;
		BlockPages = (Sh3BlockPage**)realloc(BlockPages, (nBlockPages + 1) * sizeof(Sh3BlockPage*));
		BlockPages[nBlockPages++] = bp;
	}

	CodeF[page] = bp;

	// every page whose writes can land in this memory: direct mirrors, and handler-written fetch pages
	for (UINT32 p = 0; p < SH3_PAGE_COUNT; p++) {
		UINT8 *w = MemMapW[p];
		if (w == host || ((uintptr_t)w < SH3_MAXHANDLER && MemMapF[p] == host)) {
			CodeW[p] = bp;
			bp->writable = 1;
		}
	}

	return bp;
}

static void Sh3CodeWrite(Sh3BlockPage *bp, UINT32 off)
{
	INT32 c0 = off & ~((1 << SH3_CHUNK_SHIFT) - 1);
	INT32 first = c0 - (SH3_BLOCK_MAX - 1) * 2;
	if (first < 0) first = 0;

	for (INT32 o = first; o < c0 + (1 << SH3_CHUNK_SHIFT); o += 2) {
		Sh3Block **sub = bp->sub[o >> 12];
		if (sub == NULL) { o |= 0xffe; continue; }
		Sh3Block *b = sub[(o & 0xfff) >> 1];
		if (b && b->start + b->count * 2 > c0) sub[(o & 0xfff) >> 1] = NULL;
	}

	bp->chunk[off >> SH3_CHUNK_SHIFT] = 0;
	nFastGen++;
	tmr_deadline = 0; // the running block may be stale now
	sh3_stop = 0;
}

#if SH3_CACHED_INTERPRETER
#define SH3_CODE_CHECK(A) { Sh3BlockPage *cp_ = CodeW[(A) >> SH3_SHIFT]; if (cp_ && cp_->chunk[((A) & SH3_PAGEM) >> SH3_CHUNK_SHIFT]) Sh3CodeWrite(cp_, (A) & SH3_PAGEM); }
#else
#define SH3_CODE_CHECK(A)
#endif

void Sh3CacheInvalidate(UINT32 nStart, UINT32 nEnd)
{
#if SH3_CACHED_INTERPRETER
	if (CodeW == NULL) return;
	for (UINT64 a = nStart & ~((1 << SH3_CHUNK_SHIFT) - 1); a <= nEnd; a += (1 << SH3_CHUNK_SHIFT)) {
		SH3_CODE_CHECK((UINT32)a);
	}
#endif
}

static UINT32 __fastcall Sh3DummyReadLong(UINT32) { return 0; }
static void __fastcall Sh3DummyWriteLong(UINT32, UINT32) { }

static INT32 Sh3MapInit()
{
	//bprintf(0, _T("Init Sh3 MEMMAP\n"));
	memset(MemMapR, 0, sizeof(MemMapR));
	memset(MemMapW, 0, sizeof(MemMapW));
	memset(MemMapF, 0, sizeof(MemMapF));

	Sh3CacheRemap();

	return 0;
}

INT32 Sh3MapMemory(UINT8* pMemory, UINT32 nStart, UINT32 nEnd, INT32 nType)
{
	UINT8* Ptr = pMemory - nStart;
	UINT8** pMemMapR = MemMapR + (nStart >> SH3_SHIFT);
	UINT8** pMemMapW = MemMapW + (nStart >> SH3_SHIFT);
	UINT8** pMemMapF = MemMapF + (nStart >> SH3_SHIFT);

	for (UINT64 i = (nStart & ~SH3_PAGEM); i <= nEnd; i += SH3_PAGE_SIZE, pMemMapR++, pMemMapW++, pMemMapF++) {
		if (nType & MAP_READ)	  pMemMapR[0] = Ptr + i;
		if (nType & MAP_WRITE)	  pMemMapW[0] = Ptr + i;
		if (nType & MAP_FETCHOP)  pMemMapF[0] = Ptr + i;
	}

	Sh3CacheRemap();

	return 0;
}

INT32 Sh3MapHandler(uintptr_t nHandler, UINT32 nStart, UINT32 nEnd, INT32 nType)
{
	UINT8** pMemMapR = MemMapR + (nStart >> SH3_SHIFT);
	UINT8** pMemMapW = MemMapW + (nStart >> SH3_SHIFT);
	UINT8** pMemMapF = MemMapF + (nStart >> SH3_SHIFT);

	for (UINT64 i = (nStart & ~SH3_PAGEM); i <= nEnd; i += SH3_PAGE_SIZE, pMemMapR++, pMemMapW++, pMemMapF++) {
		if (nType & MAP_READ)	 pMemMapR[0] = (UINT8*)nHandler;
		if (nType & MAP_WRITE)	 pMemMapW[0] = (UINT8*)nHandler;
		if (nType & MAP_FETCHOP) pMemMapF[0] = (UINT8*)nHandler;
	}

	Sh3CacheRemap();

	return 0;
}

INT32 Sh3SetReadPortHandler(pSh3ReadLongHandler pHandler)
{
	ReadPort = pHandler;
	return 0;
}

INT32 Sh3SetWritePortHandler(pSh3WriteLongHandler pHandler)
{
	WritePort = pHandler;
	return 0;
}

INT32 Sh3SetReadByteHandler(INT32 i, pSh3ReadByteHandler pHandler)
{
	if (i >= SH3_MAXHANDLER) {
		bprintf(PRINT_ERROR, _T("Sh3SetReadByteHandler called with invalid index %x\n"), i);
		return 1;
	}

	ReadByte[i] = pHandler;
	return 0;
}

INT32 Sh3SetWriteByteHandler(INT32 i, pSh3WriteByteHandler pHandler)
{
	if (i >= SH3_MAXHANDLER) {
		bprintf(PRINT_ERROR, _T("Sh3SetWriteByteHandler called with invalid index %x\n"), i);
		return 1;
	}

	WriteByte[i] = pHandler;
	return 0;
}

INT32 Sh3SetReadWordHandler(INT32 i, pSh3ReadWordHandler pHandler)
{
	if (i >= SH3_MAXHANDLER) {
		bprintf(PRINT_ERROR, _T("Sh3SetReadWordHandler called with invalid index %x\n"), i);
		return 1;
	}

	ReadWord[i] = pHandler;
	return 0;
}

INT32 Sh3SetWriteWordHandler(INT32 i, pSh3WriteWordHandler pHandler)
{
	if (i >= SH3_MAXHANDLER) {
		bprintf(PRINT_ERROR, _T("Sh3SetWriteWordHandler called with invalid index %x\n"), i);
		return 1;
	}

	WriteWord[i] = pHandler;
	return 0;
}

INT32 Sh3SetReadLongHandler(INT32 i, pSh3ReadLongHandler pHandler)
{
	if (i >= SH3_MAXHANDLER) {
		bprintf(PRINT_ERROR, _T("Sh3SetReadLongHandler called with invalid index %x\n"), i);
		return 1;
	}

	ReadLong[i] = pHandler;
	return 0;
}

INT32 Sh3SetWriteLongHandler(INT32 i, pSh3WriteLongHandler pHandler)
{
	if (i >= SH3_MAXHANDLER) {
		bprintf(PRINT_ERROR, _T("Sh3SetWriteLongHandler called with invalid index %x\n"), i);
		return 1;
	}

	WriteLong[i] = pHandler;
	return 0;
}

UINT32 Sh3GetPC(int)
{
	return (m_delay) ? (m_delay & AM) : (m_pc & AM);
}

void Sh3BurnUntilInt()
{
	m_cpu_off = 1;
}

void Sh3RunEnd()
{
	bprintf(PRINT_ERROR, _T("Sh3RunEnd() disabled (for speed)\n"));
	sh3_end_run = 1;
}

INT32 Sh3TotalCycles()
{
	return sh3_total_cycles;
}

void Sh3NewFrame()
{
	sh7709s_cycle_base += sh3_total_cycles;
	sh3_total_cycles = 0;
}

void Sh3BurnCycles(INT32 cycles)
{
	sh3_total_cycles += cycles;
}

INT32 Sh3Idle(INT32 cycles)
{
	sh3_total_cycles += cycles;

	return cycles;
}

static UINT8 __fastcall Sh3LowerReadByte(UINT32 a)
{
	return sh3_internal_r((a - SH3_LOWER_REGBASE)>>2, (0xff << (((~a) & 3)*8))) >> (((~a) & 3)*8);
}

static UINT16 __fastcall Sh3LowerReadWord(UINT32 a)
{
	return sh3_internal_r((a - SH3_LOWER_REGBASE)>>2, (0xffff << (((~a) & 2)*8))) >> (((~a) & 2)*8);
}

static UINT32 __fastcall Sh3LowerReadLong(UINT32 a)
{
	return sh3_internal_r((a - SH3_LOWER_REGBASE)>>2, 0xffffffff);
}

static void __fastcall Sh3LowerWriteByte(UINT32 a, UINT8 d)
{
	sh3_internal_w((a - SH3_LOWER_REGBASE)>>2, d << (((~a) & 3)*8), (0xff << (((~a) & 3)*8)));
}

static void __fastcall Sh3LowerWriteWord(UINT32 a, UINT16 d)
{
	sh3_internal_w((a - SH3_LOWER_REGBASE)>>2, d << (((~a) & 2)*8), (0xffff << (((~a) & 2)*8)));
}

static void __fastcall Sh3LowerWriteLong(UINT32 a, UINT32 d)
{
	sh3_internal_w((a - SH3_LOWER_REGBASE)>>2, d, 0xffffffff);
}

static UINT8 __fastcall Sh3UpperReadByte(UINT32 a)
{
	return sh3_internal_high_r((a - SH3_UPPER_REGBASE)>>2, (0xff << (((~a) & 3)*8))) >> (((~a) & 3)*8);
}

static UINT16 __fastcall Sh3UpperReadWord(UINT32 a)
{
	return sh3_internal_high_r((a - SH3_UPPER_REGBASE)>>2, (0xffff << (((~a) & 2)*8))) >> (((~a) & 2)*8);
}

static UINT32 __fastcall Sh3UpperReadLong(UINT32 a)
{
	return sh3_internal_high_r((a - SH3_UPPER_REGBASE)>>2, 0xffffffff);
}

static void __fastcall Sh3UpperWriteByte(UINT32 a, UINT8 d)
{
	sh3_internal_high_w((a - SH3_UPPER_REGBASE)>>2, d << (((~a) & 3)*8), (0xff << (((~a) & 3)*8)));
}

static void __fastcall Sh3UpperWriteWord(UINT32 a, UINT16 d)
{
	sh3_internal_high_w((a - SH3_UPPER_REGBASE)>>2, d << (((~a) & 2)*8), (0xffff << (((~a) & 2)*8)));
}

static void __fastcall Sh3UpperWriteLong(UINT32 a, UINT32 d)
{
	sh3_internal_high_w((a - SH3_UPPER_REGBASE)>>2, d, 0xffffffff);
}

static inline void WB_nt(UINT32 A, UINT8 V); // forward
static inline UINT8 RB_nt(UINT32 A); // forward

static void cheat_write(UINT32 a, UINT8 d)
{
	WB_nt(a, d);
}

static UINT8 cheat_read(UINT32 a)
{
	return RB_nt(a);
}

void Sh3CheatSetIRQLine(INT32 cpunum, INT32 line, INT32 state)
{
	Sh3SetIRQLine(line, state);
}

cpu_core_config sh3Config =
{
	"sh3",
	Sh3Open,
	Sh3Close,
	cheat_read,
	cheat_write,
	Sh3GetActive,
	Sh3TotalCycles,
	Sh3NewFrame,
	Sh3Idle,
	Sh3CheatSetIRQLine,
	Sh3Run,
	Sh3RunEnd,
	Sh3Reset,
	Sh3Scan,
	Sh3Exit,
	0x100000000ULL,	// full 32-bit space, cv1k ram is at 0x0c000000
	0
};

void Sh3Init(INT32 num, INT32 hz, char md0, char md1, char md2, char md3, char md4, char md5, char md6, char md7, char md8 )
{
	if (num != 0) {
		bprintf(0, _T("--- Sh3Init(): only supports single cpu.\n"));
		return;
	}

	bprintf(0, _T("--  sh3 init @ %dhz\n"), hz);

	c_clock = hz;

	m_cpu_type = CPU_TYPE_SH3;

	c_md0 = md0; c_md1 = md1; c_md2 = md2; c_md3 = md3;
	c_md4 = md4; c_md5 = md5; c_md6 = md6; c_md7 = md7; c_md8 = md8;

	Sh3SetReadPortHandler(Sh3DummyReadLong);
	Sh3SetWritePortHandler(Sh3DummyWriteLong);

	Sh3BuildOpTable();

#if SH3_CACHED_INTERPRETER
	CodeF = (Sh3BlockPage**)calloc(SH3_PAGE_COUNT, sizeof(Sh3BlockPage*));
	CodeW = (Sh3BlockPage**)calloc(SH3_PAGE_COUNT, sizeof(Sh3BlockPage*));
	FastCache = (Sh3FastEntry*)calloc(SH3_FAST_ENTRIES, sizeof(Sh3FastEntry));
	Arena = (UINT8*)malloc(SH3_ARENA_SIZE);
	ArenaUsed = 0;
#endif

	Sh3MapInit();

	Sh3MapHandler(SH3_MAXHANDLER - 1, SH3_LOWER_REGBASE, SH3_LOWER_REGEND, MAP_READ | MAP_WRITE);
	Sh3MapHandler(SH3_MAXHANDLER - 2, SH3_UPPER_REGBASE, SH3_UPPER_REGEND, MAP_READ | MAP_WRITE);

	Sh3SetReadByteHandler (SH3_MAXHANDLER - 1, Sh3LowerReadByte);
	Sh3SetReadWordHandler (SH3_MAXHANDLER - 1, Sh3LowerReadWord);
	Sh3SetReadLongHandler (SH3_MAXHANDLER - 1, Sh3LowerReadLong);
	Sh3SetWriteByteHandler(SH3_MAXHANDLER - 1, Sh3LowerWriteByte);
	Sh3SetWriteWordHandler(SH3_MAXHANDLER - 1, Sh3LowerWriteWord);
	Sh3SetWriteLongHandler(SH3_MAXHANDLER - 1, Sh3LowerWriteLong);

	Sh3SetReadByteHandler (SH3_MAXHANDLER - 2, Sh3UpperReadByte);
	Sh3SetReadWordHandler (SH3_MAXHANDLER - 2, Sh3UpperReadWord);
	Sh3SetReadLongHandler (SH3_MAXHANDLER - 2, Sh3UpperReadLong);
	Sh3SetWriteByteHandler(SH3_MAXHANDLER - 2, Sh3UpperWriteByte);
	Sh3SetWriteWordHandler(SH3_MAXHANDLER - 2, Sh3UpperWriteWord);
	Sh3SetWriteLongHandler(SH3_MAXHANDLER - 2, Sh3UpperWriteLong);

	for (INT32 i = 0; i < 3; i++) {
		m_timer[i].init(i, sh4_timer_callback);
	}

	for (INT32 i = 0; i < 4; i++) {
		m_dma_timer[i].init(i | 0x10, sh4_dmac_callback); // "| 0x10" for timer logging
	}

	cave_blitter_delay.init(0 | 0x100, cave_blitter_delay_func); // "| 0x100" for timer logging

	sh4_set_cave_blitter_delay_func(NULL);

	sh4_parse_configuration();
	sh4_default_exception_priorities();
	m_irln = 15;
	m_test_irq = 0;

	Sh3SetClockCV1k(c_clock);

	CpuCheatRegister(0, &sh3Config);
}

void Sh3Exit()
{
	for (INT32 i = 0; i < nBlockPages; i++) {
		for (INT32 j = 0; j < SH3_PAGE_SIZE / 0x1000; j++) free(BlockPages[i]->sub[j]);
		free(BlockPages[i]);
	}
	free(BlockPages); BlockPages = NULL; nBlockPages = 0;
	free(CodeF); CodeF = NULL;
	free(CodeW); CodeW = NULL;
	free(FastCache); FastCache = NULL;
	free(Arena); Arena = NULL;
	free(Sh3OpTable); Sh3OpTable = NULL;
	free(Sh3OpClass); Sh3OpClass = NULL;
}

void Sh3Open(const INT32 i)
{
	if (i != 0) bprintf(0, _T("Sh3Open(%d): only supports single cpu, currently.\n"));
}

void Sh3Close()
{
}

INT32 Sh3GetActive()
{
	return 0;
}

/* Called for unimplemented opcodes */
static void TODO(const UINT16 opcode)
{
}

//static UINT8 *pr = NULL;

static inline UINT16 sh3_cpu_readop16(UINT32 A)
{
	WaitState(A, 0);

	UINT8 *pr = MemMapF[ A >> SH3_SHIFT ]; // fetch

	return *((UINT16 *)(pr + (A & SH3_PAGEM)));
}

static inline UINT8 RB_nt(UINT32 A)
{
	if (A < 0xe0000000) {
		A &= AM;
		WaitState(A, 0);
	}

	UINT8 *pr = MemMapR[ A >> SH3_SHIFT ];
	if ( (uintptr_t)pr >= SH3_MAXHANDLER ) {
#ifdef LSB_FIRST
		A ^= 1;
#endif
		return pr[A & SH3_PAGEM];
	}
	return ReadByte[(uintptr_t)pr](A);
}

static inline UINT16 RW_nt(UINT32 A)
{
	if (A < 0xe0000000) {
		A &= AM;
		WaitState(A, 0);
	}

	UINT8 *pr = MemMapR[ A >> SH3_SHIFT ];
	if ( (uintptr_t)pr >= SH3_MAXHANDLER ) {
#ifdef LSB_FIRST
	//	A ^= 2;
#endif
		//return (pr[A & SH3_PAGEM] << 8) | pr[(A & SH3_PAGEM) + 1];
		return *((UINT16 *)(pr + (A & SH3_PAGEM)));
	}
	return ReadWord[(uintptr_t)pr](A);
}

static inline UINT32 RL_nt(UINT32 A)
{
	if (A < 0xe0000000) {
		A &= AM;
		WaitState(A, 0);
	}

	UINT8 *pr = MemMapR[ A >> SH3_SHIFT ];
	if ( (uintptr_t)pr >= SH3_MAXHANDLER ) {
		UINT32 V = *((UINT32 *)(pr + (A & SH3_PAGEM)));
#ifdef LSB_FIRST
		V = (V << 16) | (V >> 16);
#endif
		return V;
	}
	return ReadLong[(uintptr_t)pr](A);
}

static inline void WB_nt(UINT32 A, UINT8 V)
{
	if (A < 0xe0000000) {
		A &= AM;
		WaitState(A, 1);
	}

	SH3_CODE_CHECK(A);

	UINT8 *pr = MemMapW[ A >> SH3_SHIFT ];
	if ((uintptr_t)pr >= SH3_MAXHANDLER) {
#ifdef LSB_FIRST
	    A ^= 1;
#endif
		pr[A & SH3_PAGEM] = (UINT8)V;
		return;
	}
	WriteByte[(uintptr_t)pr](A, V);
}

static inline void WW_nt(UINT32 A, UINT16 V)
{
	if (A < 0xe0000000) {
		A &= AM;
		WaitState(A, 1);
	}

	SH3_CODE_CHECK(A);

	UINT8 *pr = MemMapW[ A >> SH3_SHIFT ];
	if ((uintptr_t)pr >= SH3_MAXHANDLER) {
#ifdef LSB_FIRST
	 //   A ^= 2;
#endif
		*((UINT16 *)(pr + (A & SH3_PAGEM))) = (UINT16)V;
		return;
	}
	WriteWord[(uintptr_t)pr](A, V);
}

static inline void WL_nt(UINT32 A, UINT32 V)
{
	if (A < 0xe0000000) {
		A &= AM;
		WaitState(A, 1);
	}

	SH3_CODE_CHECK(A);

	UINT8 *pr = MemMapW[ A >> SH3_SHIFT ];
	if ((uintptr_t)pr >= SH3_MAXHANDLER) {
#ifdef LSB_FIRST
		V = (V << 16) | (V >> 16);
#endif
		*((UINT32 *)(pr + (A & SH3_PAGEM))) = (UINT32)V;
		return;
	}
	WriteLong[(uintptr_t)pr](A, V);
}

// accesses made by instructions: they pay the cache / bus timing when enabled
static void sh7709s_data_access(UINT32 A, INT32 write)
{
	if (A < 0xe0000000) sh7709s_access_addr = A;
	sh7709s_update_access_cycles(sh7709s_access_addr, write);
}

static inline UINT8 RB(UINT32 A)
{
	UINT8 V = RB_nt(A);
	if (sh7709s_enabled) sh7709s_data_access(A, 0);
	return V;
}

static inline UINT16 RW(UINT32 A)
{
	UINT16 V = RW_nt(A);
	if (sh7709s_enabled) sh7709s_data_access(A, 0);
	return V;
}

static inline UINT32 RL(UINT32 A)
{
	UINT32 V = RL_nt(A);
	if (sh7709s_enabled) sh7709s_data_access(A, 0);
	return V;
}

static inline void WB(UINT32 A, UINT8 V)
{
	WB_nt(A, V);
	if (sh7709s_enabled) {
		SH7709S_ARRAY_WRITE(A, (UINT32)V << ((3 - (A & 3)) * 8));
		sh7709s_data_access(A, 1);
	}
}

static inline void WW(UINT32 A, UINT16 V)
{
	WW_nt(A, V);
	if (sh7709s_enabled) {
		SH7709S_ARRAY_WRITE(A, (UINT32)V << ((2 - (A & 2)) * 8));
		sh7709s_data_access(A, 1);
	}
}

static inline void WL(UINT32 A, UINT32 V)
{
	WL_nt(A, V);
	if (sh7709s_enabled) {
		SH7709S_ARRAY_WRITE(A, V);
		sh7709s_data_access(A, 1);
	}
}

#include "sh4comn.inc"
#include "sh3comn.inc"
#include "sh4tmu.inc"
#include "sh4dmac.inc"

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 1100  1       -
 *  ADD     Rm,Rn
 */
static inline void ADD(const UINT16 opcode)
{
	m_r[Rn] += m_r[Rm];
}

/*  code                 cycles  t-bit
 *  0111 nnnn iiii iiii  1       -
 *  ADD     #imm,Rn
 */
static inline void ADDI(const UINT16 opcode)
{
	m_r[Rn] += (INT32)(INT16)(INT8)(opcode&0xff);
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 1110  1       carry
 *  ADDC    Rm,Rn
 */
static inline void ADDC(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;
	UINT32 tmp0, tmp1;

	tmp1 = m_r[n] + m_r[m];
	tmp0 = m_r[n];
	m_r[n] = tmp1 + (m_sr & T);
	if (tmp0 > tmp1)
		m_sr |= T;
	else
		m_sr &= ~T;
	if (tmp1 > m_r[n])
		m_sr |= T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 1111  1       overflow
 *  ADDV    Rm,Rn
 */
static inline void ADDV(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;
	INT32 dest, src, ans;

	if ((INT32) m_r[n] >= 0)
		dest = 0;
	else
		dest = 1;
	if ((INT32) m_r[m] >= 0)
		src = 0;
	else
		src = 1;
	src += dest;
	m_r[n] += m_r[m];
	if ((INT32) m_r[n] >= 0)
		ans = 0;
	else
		ans = 1;
	ans += dest;
	if (src == 0 || src == 2)
	{
		if (ans == 1)
			m_sr |= T;
		else
			m_sr &= ~T;
	}
	else
		m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0010 nnnn mmmm 1001  1       -
 *  AND     Rm,Rn
 */
static inline void AND(const UINT16 opcode)
{
	m_r[Rn] &= m_r[Rm];
}


/*  code                 cycles  t-bit
 *  1100 1001 iiii iiii  1       -
 *  AND     #imm,R0
 */
static inline void ANDI(const UINT16 opcode)
{
	m_r[0] &= (opcode&0xff);
}

/*  code                 cycles  t-bit
 *  1100 1101 iiii iiii  1       -
 *  AND.B   #imm,@(R0,GBR)
 */
static inline void ANDM(const UINT16 opcode)
{
	UINT32 temp;

	m_ea = m_gbr + m_r[0];
	temp = (opcode&0xff) & RB( m_ea );
	WB(m_ea, temp );
	sh3_total_cycles += 2;
}

/*  code                 cycles  t-bit
 *  1000 1011 dddd dddd  3/1     -
 *  BF      disp8
 */
static inline void BF(const UINT16 opcode)
{
	if ((m_sr & T) == 0)
	{
		INT32 disp = ((INT32)(opcode&0xff) << 24) >> 24;
		m_pc = m_ea = m_pc + disp * 2 + 2;
		sh3_total_cycles += 2;
	}
}

/*  code                 cycles  t-bit
 *  1000 1111 dddd dddd  3/1     -
 *  BFS     disp8
 */
static inline void BFS(const UINT16 opcode)
{
	if ((m_sr & T) == 0)
	{
		INT32 disp = ((INT32)(opcode&0xff) << 24) >> 24;
		m_delay = m_pc;
		m_pc = m_ea = m_pc + disp * 2 + 2;
		sh3_total_cycles += 1;
	}
}

/*  code                 cycles  t-bit
 *  1010 dddd dddd dddd  2       -
 *  BRA     disp12
 */
static inline void BRA(const UINT16 opcode)
{
	INT32 disp = ((INT32)(opcode&0xfff) << 20) >> 20;

#if BUSY_LOOP_HACKS
	if (disp == -2)
	{
		UINT32 next_opcode = RW_nt(m_pc & AM);
		/* BRA  $
		 * NOP
		 */
		if (next_opcode == 0x0009) {
			INT32 left = SH3_ICOUNT;
			sh3_run_end -= left - left % 3;   /* cycles for BRA $ and NOP taken (3) */
			SH3_STOP_UPDATE();
		}
	}
#endif
	m_delay = m_pc;
	m_pc = m_ea = m_pc + disp * 2 + 2;
	sh3_total_cycles += 1;
}

/*  code                 cycles  t-bit
 *  0000 mmmm 0010 0011  2       -
 *  BRAF    Rm
 */
static inline void BRAF(const UINT16 opcode)
{
	m_delay = m_pc;
	m_pc += m_r[Rn] + 2;
	sh3_total_cycles += 1;
}

/*  code                 cycles  t-bit
 *  1011 dddd dddd dddd  2       -
 *  BSR     disp12
 */
static inline void BSR(const UINT16 opcode)
{
	INT32 disp = ((INT32)(opcode&0xfff) << 20) >> 20;

	m_pr = m_pc + 2;
	m_delay = m_pc;
	m_pc = m_ea = m_pc + disp * 2 + 2;
	sh3_total_cycles += 1;
}

/*  code                 cycles  t-bit
 *  0000 mmmm 0000 0011  2       -
 *  BSRF    Rm
 */
static inline void BSRF(const UINT16 opcode)
{
	m_pr = m_pc + 2;
	m_delay = m_pc;
	m_pc += m_r[Rn] + 2;
	sh3_total_cycles += 1;
}

/*  code                 cycles  t-bit
 *  1000 1001 dddd dddd  3/1     -
 *  BT      disp8
 */
static inline void BT(const UINT16 opcode)
{
	if ((m_sr & T) != 0)
	{
		INT32 disp = ((INT32)(opcode&0xff) << 24) >> 24;
		m_pc = m_ea = m_pc + disp * 2 + 2;
		sh3_total_cycles += 2;
	}
}

/*  code                 cycles  t-bit
 *  1000 1101 dddd dddd  2/1     -
 *  BTS     disp8
 */
static inline void BTS(const UINT16 opcode)
{
	if ((m_sr & T) != 0)
	{
		INT32 disp = ((INT32)(opcode&0xff) << 24) >> 24;
		m_delay = m_pc;
		m_pc = m_ea = m_pc + disp * 2 + 2;
		sh3_total_cycles += 1;
	}
}

/*  code                 cycles  t-bit
 *  0000 0000 0010 1000  1       -
 *  CLRMAC
 */
static inline void CLRMAC(const UINT16 opcode)
{
	m_mach = 0;
	m_macl = 0;
}

/*  code                 cycles  t-bit
 *  0000 0000 0000 1000  1       -
 *  CLRT
 */
static inline void CLRT(const UINT16 opcode)
{
	m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0000  1       comparison result
 *  CMP_EQ  Rm,Rn
 */
static inline void CMPEQ(const UINT16 opcode)
{
	if (m_r[Rn] == m_r[Rm])
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0011  1       comparison result
 *  CMP_GE  Rm,Rn
 */
static inline void CMPGE(const UINT16 opcode)
{
	if ((INT32) m_r[Rn] >= (INT32) m_r[Rm])
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0111  1       comparison result
 *  CMP_GT  Rm,Rn
 */
static inline void CMPGT(const UINT16 opcode)
{
	if ((INT32) m_r[Rn] > (INT32) m_r[Rm])
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0110  1       comparison result
 *  CMP_HI  Rm,Rn
 */
static inline void CMPHI(const UINT16 opcode)
{
	if ((UINT32) m_r[Rn] > (UINT32) m_r[Rm])
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0010  1       comparison result
 *  CMP_HS  Rm,Rn
 */
static inline void CMPHS(const UINT16 opcode)
{
	if ((UINT32) m_r[Rn] >= (UINT32) m_r[Rm])
		m_sr |= T;
	else
		m_sr &= ~T;
}


/*  code                 cycles  t-bit
 *  0100 nnnn 0001 0101  1       comparison result
 *  CMP_PL  Rn
 */
static inline void CMPPL(const UINT16 opcode)
{
	if ((INT32) m_r[Rn] > 0)
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0100 nnnn 0001 0001  1       comparison result
 *  CMP_PZ  Rn
 */
static inline void CMPPZ(const UINT16 opcode)
{
	if ((INT32) m_r[Rn] >= 0)
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0010 nnnn mmmm 1100  1       comparison result
 * CMP_STR  Rm,Rn
 */
static inline void CMPSTR(const UINT16 opcode)
{
	UINT32 temp;
	INT32 HH, HL, LH, LL;
	temp = m_r[Rn] ^ m_r[Rm];
	HH = (temp >> 24) & 0xff;
	HL = (temp >> 16) & 0xff;
	LH = (temp >> 8) & 0xff;
	LL = temp & 0xff;
	if (HH && HL && LH && LL)
	m_sr &= ~T;
	else
	m_sr |= T;
	}


/*  code                 cycles  t-bit
 *  1000 1000 iiii iiii  1       comparison result
 *  CMP/EQ #imm,R0
 */
static inline void CMPIM(const UINT16 opcode)
{
	UINT32 imm = (UINT32)(INT32)(INT16)(INT8)(opcode&0xff);

	if (m_r[0] == imm)
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0010 nnnn mmmm 0111  1       calculation result
 *  DIV0S   Rm,Rn
 */
static inline void DIV0S(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if ((m_r[n] & 0x80000000) == 0)
		m_sr &= ~Q;
	else
		m_sr |= Q;
	if ((m_r[m] & 0x80000000) == 0)
		m_sr &= ~M;
	else
		m_sr |= M;
	if ((m_r[m] ^ m_r[n]) & 0x80000000)
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0000 0000 0001 1001  1       0
 *  DIV0U
 */
static inline void DIV0U(const UINT16 opcode)
{
	m_sr &= ~(M | Q | T);
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0100  1       calculation result
 *  DIV1 Rm,Rn
 */
static inline void DIV1(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	UINT32 tmp0;
	UINT32 old_q;

	old_q = m_sr & Q;
	if (0x80000000 & m_r[n])
		m_sr |= Q;
	else
		m_sr &= ~Q;

	m_r[n] = (m_r[n] << 1) | (m_sr & T);

	if (!old_q)
	{
		if (!(m_sr & M))
		{
			tmp0 = m_r[n];
			m_r[n] -= m_r[m];
			if(!(m_sr & Q))
				if(m_r[n] > tmp0)
					m_sr |= Q;
				else
					m_sr &= ~Q;
			else
				if(m_r[n] > tmp0)
					m_sr &= ~Q;
				else
					m_sr |= Q;
		}
		else
		{
			tmp0 = m_r[n];
			m_r[n] += m_r[m];
			if(!(m_sr & Q))
			{
				if(m_r[n] < tmp0)
					m_sr &= ~Q;
				else
					m_sr |= Q;
			}
			else
			{
				if(m_r[n] < tmp0)
					m_sr |= Q;
				else
					m_sr &= ~Q;
			}
		}
	}
	else
	{
		if (!(m_sr & M))
		{
			tmp0 = m_r[n];
			m_r[n] += m_r[m];
			if(!(m_sr & Q))
				if(m_r[n] < tmp0)
					m_sr |= Q;
				else
					m_sr &= ~Q;
			else
				if(m_r[n] < tmp0)
					m_sr &= ~Q;
				else
					m_sr |= Q;
		}
		else
		{
			tmp0 = m_r[n];
			m_r[n] -= m_r[m];
			if(!(m_sr & Q))
				if(m_r[n] > tmp0)
					m_sr &= ~Q;
				else
					m_sr |= Q;
			else
				if(m_r[n] > tmp0)
					m_sr |= Q;
				else
					m_sr &= ~Q;
		}
	}

	tmp0 = (m_sr & (Q | M));
	if((!tmp0) || (tmp0 == 0x300)) /* if Q == M set T else clear T */
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  DMULS.L Rm,Rn */
static inline void DMULS(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	UINT32 RnL, RnH, RmL, RmH, Res0, Res1, Res2;
	UINT32 temp0, temp1, temp2, temp3;
	INT32 tempm, tempn, fnLmL;

	tempn = (INT32) m_r[n];
	tempm = (INT32) m_r[m];
	if (tempn < 0)
		tempn = 0 - tempn;
	if (tempm < 0)
		tempm = 0 - tempm;
	if ((INT32) (m_r[n] ^ m_r[m]) < 0)
		fnLmL = -1;
	else
		fnLmL = 0;
	temp1 = (UINT32) tempn;
	temp2 = (UINT32) tempm;
	RnL = temp1 & 0x0000ffff;
	RnH = (temp1 >> 16) & 0x0000ffff;
	RmL = temp2 & 0x0000ffff;
	RmH = (temp2 >> 16) & 0x0000ffff;
	temp0 = RmL * RnL;
	temp1 = RmH * RnL;
	temp2 = RmL * RnH;
	temp3 = RmH * RnH;
	Res2 = 0;
	Res1 = temp1 + temp2;
	if (Res1 < temp1)
		Res2 += 0x00010000;
	temp1 = (Res1 << 16) & 0xffff0000;
	Res0 = temp0 + temp1;
	if (Res0 < temp0)
		Res2++;
	Res2 = Res2 + ((Res1 >> 16) & 0x0000ffff) + temp3;
	if (fnLmL < 0)
	{
		Res2 = ~Res2;
		if (Res0 == 0)
			Res2++;
		else
			Res0 = (~Res0) + 1;
	}
	m_mach = Res2;
	m_macl = Res0;
	sh3_total_cycles += 1;
}

/*  DMULU.L Rm,Rn */
static inline void DMULU(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	UINT32 RnL, RnH, RmL, RmH, Res0, Res1, Res2;
	UINT32 temp0, temp1, temp2, temp3;

	RnL = m_r[n] & 0x0000ffff;
	RnH = (m_r[n] >> 16) & 0x0000ffff;
	RmL = m_r[m] & 0x0000ffff;
	RmH = (m_r[m] >> 16) & 0x0000ffff;
	temp0 = RmL * RnL;
	temp1 = RmH * RnL;
	temp2 = RmL * RnH;
	temp3 = RmH * RnH;
	Res2 = 0;
	Res1 = temp1 + temp2;
	if (Res1 < temp1)
		Res2 += 0x00010000;
	temp1 = (Res1 << 16) & 0xffff0000;
	Res0 = temp0 + temp1;
	if (Res0 < temp0)
		Res2++;
	Res2 = Res2 + ((Res1 >> 16) & 0x0000ffff) + temp3;
	m_mach = Res2;
	m_macl = Res0;
	sh3_total_cycles += 1;
}

/*  DT      Rn */
static inline void DT(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n]--;
	if (m_r[n] == 0)
		m_sr |= T;
	else
		m_sr &= ~T;
#if BUSY_LOOP_HACKS
	{
		UINT32 next_opcode = RW_nt(m_pc & AM);
		/* DT   Rn
		 * BF   $-2
		 */
		if (next_opcode == 0x8bfd)
		{
			while (m_r[n] > 1 && SH3_ICOUNT > 4)
			{
				m_r[n]--;
				sh3_total_cycles += 4;   /* cycles for DT (1) and BF taken (3) */
			}
		}
	}
#endif
}

/*  EXTS.B  Rm,Rn */
static inline void EXTSB(const UINT16 opcode)
{
	m_r[Rn] = ((INT32)m_r[Rm] << 24) >> 24;
}

/*  EXTS.W  Rm,Rn */
static inline void EXTSW(const UINT16 opcode)
{
	m_r[Rn] = ((INT32)m_r[Rm] << 16) >> 16;
}

/*  EXTU.B  Rm,Rn */
static inline void EXTUB(const UINT16 opcode)
{
	m_r[Rn] = m_r[Rm] & 0x000000ff;
}

/*  EXTU.W  Rm,Rn */
static inline void EXTUW(const UINT16 opcode)
{
	m_r[Rn] = m_r[Rm] & 0x0000ffff;
}

/*  JMP     @Rm */
static inline void JMP(const UINT16 opcode)
{
	m_delay = m_pc;
	m_pc = m_ea = m_r[Rn];
	sh3_total_cycles += 1;
}

/*  JSR     @Rm */
static inline void JSR(const UINT16 opcode)
{
	m_delay = m_pc;
	m_pr = m_pc + 2;
	m_pc = m_ea = m_r[Rn];
	sh3_total_cycles += 1;
}


/*  LDC     Rm,SR */
static inline void LDCSR(const UINT16 opcode)
{
	UINT32 reg;

	reg = m_r[Rn];
//	if ((machine().debug_flags & DEBUG_FLAG_ENABLED) != 0)
//		sh4_syncronize_register_bank((m_sr & sRB) >> 29);
	if ((m_r[Rn] & sRB) != (m_sr & sRB))
		sh4_change_register_bank(m_r[Rn] & sRB ? 1 : 0);
	m_sr = reg & FLAGS;
	sh4_exception_recompute();
}

/*  LDC     Rm,GBR */
static inline void LDCGBR(const UINT16 opcode)
{
	m_gbr = m_r[Rn];
}

/*  LDC     Rm,VBR */
static inline void LDCVBR(const UINT16 opcode)
{
	m_vbr = m_r[Rn];
}

/*  LDC.L   @Rm+,SR */
static inline void LDCMSR(const UINT16 opcode)
{
	UINT32 old;

	old = m_sr;
	m_ea = m_r[Rn];
	m_sr = RL(m_ea ) & FLAGS;
//	if ((machine().debug_flags & DEBUG_FLAG_ENABLED) != 0)
//		sh4_syncronize_register_bank((old & sRB) >> 29);
	if ((old & sRB) != (m_sr & sRB))
		sh4_change_register_bank(m_sr & sRB ? 1 : 0);
	m_r[Rn] += 4;
	sh3_total_cycles += 2;
	sh4_exception_recompute();
}

/*  LDC.L   @Rm+,GBR */
static inline void LDCMGBR(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	m_gbr = RL(m_ea );
	m_r[Rn] += 4;
	sh3_total_cycles += 2;
}

/*  LDC.L   @Rm+,VBR */
static inline void LDCMVBR(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	m_vbr = RL(m_ea );
	m_r[Rn] += 4;
	sh3_total_cycles += 2;
}

/*  LDS     Rm,MACH */
static inline void LDSMACH(const UINT16 opcode)
{
	m_mach = m_r[Rn];
}

/*  LDS     Rm,MACL */
static inline void LDSMACL(const UINT16 opcode)
{
	m_macl = m_r[Rn];
}

/*  LDS     Rm,PR */
static inline void LDSPR(const UINT16 opcode)
{
	m_pr = m_r[Rn];
}

/*  LDS.L   @Rm+,MACH */
static inline void LDSMMACH(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	m_mach = RL(m_ea );
	m_r[Rn] += 4;
}

/*  LDS.L   @Rm+,MACL */
static inline void LDSMMACL(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	m_macl = RL(m_ea );
	m_r[Rn] += 4;
}

/*  LDS.L   @Rm+,PR */
static inline void LDSMPR(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	m_pr = RL(m_ea );
	m_r[Rn] += 4;
}

/*  MAC.L   @Rm+,@Rn+ */
static inline void MAC_L(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	UINT32 RnL, RnH, RmL, RmH, Res0, Res1, Res2;
	UINT32 temp0, temp1, temp2, temp3;
	INT32 tempm, tempn, fnLmL;

	tempn = (INT32) RL(m_r[n] );
	m_r[n] += 4;
	tempm = (INT32) RL(m_r[m] );
	m_r[m] += 4;
	if ((INT32) (tempn ^ tempm) < 0)
		fnLmL = -1;
	else
		fnLmL = 0;
	if (tempn < 0)
		tempn = 0 - tempn;
	if (tempm < 0)
		tempm = 0 - tempm;
	temp1 = (UINT32) tempn;
	temp2 = (UINT32) tempm;
	RnL = temp1 & 0x0000ffff;
	RnH = (temp1 >> 16) & 0x0000ffff;
	RmL = temp2 & 0x0000ffff;
	RmH = (temp2 >> 16) & 0x0000ffff;
	temp0 = RmL * RnL;
	temp1 = RmH * RnL;
	temp2 = RmL * RnH;
	temp3 = RmH * RnH;
	Res2 = 0;
	Res1 = temp1 + temp2;
	if (Res1 < temp1)
		Res2 += 0x00010000;
	temp1 = (Res1 << 16) & 0xffff0000;
	Res0 = temp0 + temp1;
	if (Res0 < temp0)
		Res2++;
	Res2 = Res2 + ((Res1 >> 16) & 0x0000ffff) + temp3;
	if (fnLmL < 0)
	{
		Res2 = ~Res2;
		if (Res0 == 0)
			Res2++;
		else
			Res0 = (~Res0) + 1;
	}
	if (m_sr & S)
	{
		Res0 = m_macl + Res0;
		if (m_macl > Res0)
			Res2++;
		Res2 += (m_mach & 0x0000ffff);
		if (((INT32) Res2 < 0) && (Res2 < 0xffff8000))
		{
			Res2 = 0x00008000;
			Res0 = 0x00000000;
		}
		else if (((INT32) Res2 > 0) && (Res2 > 0x00007fff))
		{
			Res2 = 0x00007fff;
			Res0 = 0xffffffff;
		}
		m_mach = Res2;
		m_macl = Res0;
	}
	else
	{
		Res0 = m_macl + Res0;
		if (m_macl > Res0)
			Res2++;
		Res2 += m_mach;
		m_mach = Res2;
		m_macl = Res0;
	}
	sh3_total_cycles += 2;
}

/*  MAC.W   @Rm+,@Rn+ */
static inline void MAC_W(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	INT32 tempm, tempn, dest, src, ans;
	UINT32 templ;

	tempn = (INT32) RW(m_r[n] );
	m_r[n] += 2;
	tempm = (INT32) RW(m_r[m] );
	m_r[m] += 2;
	templ = m_macl;
	tempm = ((INT32) (short) tempn * (INT32) (short) tempm);
	if ((INT32) m_macl >= 0)
		dest = 0;
	else
		dest = 1;
	if ((INT32) tempm >= 0)
	{
		src = 0;
		tempn = 0;
	}
	else
	{
		src = 1;
		tempn = 0xffffffff;
	}
	src += dest;
	m_macl += tempm;
	if ((INT32) m_macl >= 0)
		ans = 0;
	else
		ans = 1;
	ans += dest;
	if (m_sr & S)
	{
		if (ans == 1)
			{
				if (src == 0)
					m_macl = 0x7fffffff;
				if (src == 2)
					m_macl = 0x80000000;
			}
	}
	else
	{
		m_mach += tempn;
		if (templ > m_macl)
			m_mach += 1;
	}
	sh3_total_cycles += 2;
}

/*  MOV     Rm,Rn */
static inline void MOV(const UINT16 opcode)
{
	m_r[Rn] = m_r[Rm];
}

/*  MOV.B   Rm,@Rn */
static inline void MOVBS(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	WB(m_ea, m_r[Rm] & 0x000000ff);
}

/*  MOV.W   Rm,@Rn */
static inline void MOVWS(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	WW(m_ea, m_r[Rm] & 0x0000ffff);
}

/*  MOV.L   Rm,@Rn */
static inline void MOVLS(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	WL(m_ea, m_r[Rm] );
}

/*  MOV.B   @Rm,Rn */
static inline void MOVBL(const UINT16 opcode)
{
	m_ea = m_r[Rm];
	m_r[Rn] = (UINT32)(INT32)(INT16)(INT8) RB( m_ea );
}

/*  MOV.W   @Rm,Rn */
static inline void MOVWL(const UINT16 opcode)
{
	m_ea = m_r[Rm];
	m_r[Rn] = (UINT32)(INT32)(INT16) RW(m_ea );
}

/*  MOV.L   @Rm,Rn */
static inline void MOVLL(const UINT16 opcode)
{
	m_ea = m_r[Rm];
	m_r[Rn] = RL(m_ea );
}

/*  MOV.B   Rm,@-Rn */
static inline void MOVBM(const UINT16 opcode)
{
	UINT32 data = m_r[Rm] & 0x000000ff;

	m_r[Rn] -= 1;
	WB(m_r[Rn], data );
}

/*  MOV.W   Rm,@-Rn */
static inline void MOVWM(const UINT16 opcode)
{
	UINT32 data = m_r[Rm] & 0x0000ffff;

	m_r[Rn] -= 2;
	WW(m_r[Rn], data );
}

/*  MOV.L   Rm,@-Rn */
static inline void MOVLM(const UINT16 opcode)
{
	UINT32 data = m_r[Rm];

	m_r[Rn] -= 4;
	WL(m_r[Rn], data );
}

/*  MOV.B   @Rm+,Rn */
static inline void MOVBP(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	m_r[n] = (UINT32)(INT32)(INT16)(INT8) RB( m_r[m] );
	if (n != m)
		m_r[m] += 1;
}

/*  MOV.W   @Rm+,Rn */
static inline void MOVWP(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	m_r[n] = (UINT32)(INT32)(INT16) RW(m_r[m] );
	if (n != m)
		m_r[m] += 2;
}

/*  MOV.L   @Rm+,Rn */
static inline void MOVLP(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	m_r[n] = RL(m_r[m] );
	if (n != m)
		m_r[m] += 4;
}

/*  MOV.B   Rm,@(R0,Rn) */
static inline void MOVBS0(const UINT16 opcode)
{
	m_ea = m_r[Rn] + m_r[0];
	WB(m_ea, m_r[Rm] & 0x000000ff );
}

/*  MOV.W   Rm,@(R0,Rn) */
static inline void MOVWS0(const UINT16 opcode)
{
	m_ea = m_r[Rn] + m_r[0];
	WW(m_ea, m_r[Rm] & 0x0000ffff );
}

/*  MOV.L   Rm,@(R0,Rn) */
static inline void MOVLS0(const UINT16 opcode)
{
	m_ea = m_r[Rn] + m_r[0];
	WL(m_ea, m_r[Rm] );
}

/*  MOV.B   @(R0,Rm),Rn */
static inline void MOVBL0(const UINT16 opcode)
{
	m_ea = m_r[Rm] + m_r[0];
	m_r[Rn] = (UINT32)(INT32)(INT16)(INT8) RB( m_ea );
}

/*  MOV.W   @(R0,Rm),Rn */
static inline void MOVWL0(const UINT16 opcode)
{
	m_ea = m_r[Rm] + m_r[0];
	m_r[Rn] = (UINT32)(INT32)(INT16) RW(m_ea );
}

/*  MOV.L   @(R0,Rm),Rn */
static inline void MOVLL0(const UINT16 opcode)
{
	m_ea = m_r[Rm] + m_r[0];
	m_r[Rn] = RL(m_ea );
}

/*  MOV     #imm,Rn */
static inline void MOVI(const UINT16 opcode)
{
	m_r[Rn] = (UINT32)(INT32)(INT16)(INT8)(opcode&0xff);
}

/*  MOV.W   @(disp8,PC),Rn */
static inline void MOVWI(const UINT16 opcode)
{
	UINT32 disp = opcode & 0xff;
	m_ea = m_pc + disp * 2 + 2;
	m_r[Rn] = (UINT32)(INT32)(INT16) RW(m_ea );
}

/*  MOV.L   @(disp8,PC),Rn */
static inline void MOVLI(const UINT16 opcode)
{
	UINT32 disp = opcode & 0xff;
	m_ea = ((m_pc + 2) & ~3) + disp * 4;
	m_r[Rn] = RL(m_ea );
}

/*  MOV.B   @(disp8,GBR),R0 */
static inline void MOVBLG(const UINT16 opcode)
{
	UINT32 disp = opcode & 0xff;
	m_ea = m_gbr + disp;
	m_r[0] = (UINT32)(INT32)(INT16)(INT8) RB( m_ea );
}

/*  MOV.W   @(disp8,GBR),R0 */
static inline void MOVWLG(const UINT16 opcode)
{
	UINT32 disp = opcode & 0xff;
	m_ea = m_gbr + disp * 2;
	m_r[0] = (INT32)(INT16) RW(m_ea );
}

/*  MOV.L   @(disp8,GBR),R0 */
static inline void MOVLLG(const UINT16 opcode)
{
	UINT32 disp = opcode & 0xff;
	m_ea = m_gbr + disp * 4;
	m_r[0] = RL(m_ea );
}

/*  MOV.B   R0,@(disp8,GBR) */
static inline void MOVBSG(const UINT16 opcode)
{
	UINT32 disp = opcode & 0xff;
	m_ea = m_gbr + disp;
	WB(m_ea, m_r[0] & 0x000000ff );
}

/*  MOV.W   R0,@(disp8,GBR) */
static inline void MOVWSG(const UINT16 opcode)
{
	UINT32 disp = opcode & 0xff;
	m_ea = m_gbr + disp * 2;
	WW(m_ea, m_r[0] & 0x0000ffff );
}

/*  MOV.L   R0,@(disp8,GBR) */
static inline void MOVLSG(const UINT16 opcode)
{
	UINT32 disp = opcode & 0xff;
	m_ea = m_gbr + disp * 4;
	WL(m_ea, m_r[0] );
}

/*  MOV.B   R0,@(disp4,Rm) */
static inline void MOVBS4(const UINT16 opcode)
{
	UINT32 disp = opcode & 0x0f;
	m_ea = m_r[Rm] + disp;
	WB(m_ea, m_r[0] & 0x000000ff );
}

/*  MOV.W   R0,@(disp4,Rm) */
static inline void MOVWS4(const UINT16 opcode)
{
	UINT32 disp = opcode & 0x0f;
	m_ea = m_r[Rm] + disp * 2;
	WW(m_ea, m_r[0] & 0x0000ffff );
}

/* MOV.L Rm,@(disp4,Rn) */
static inline void MOVLS4(const UINT16 opcode)
{
	UINT32 disp = opcode & 0x0f;
	m_ea = m_r[Rn] + disp * 4;
	WL(m_ea, m_r[Rm] );
}

/*  MOV.B   @(disp4,Rm),R0 */
static inline void MOVBL4(const UINT16 opcode)
{
	UINT32 disp = opcode & 0x0f;
	m_ea = m_r[Rm] + disp;
	m_r[0] = (UINT32)(INT32)(INT16)(INT8) RB( m_ea );
}

/*  MOV.W   @(disp4,Rm),R0 */
static inline void MOVWL4(const UINT16 opcode)
{
	UINT32 disp = opcode & 0x0f;
	m_ea = m_r[Rm] + disp * 2;
	m_r[0] = (UINT32)(INT32)(INT16) RW(m_ea );
}

/*  MOV.L   @(disp4,Rm),Rn */
static inline void MOVLL4(const UINT16 opcode)
{
	UINT32 disp = opcode & 0x0f;
	m_ea = m_r[Rm] + disp * 4;
	m_r[Rn] = RL(m_ea );
}

/*  MOVA    @(disp8,PC),R0 */
static inline void MOVA(const UINT16 opcode)
{
	UINT32 disp = opcode & 0xff;
	m_ea = ((m_pc + 2) & ~3) + disp * 4;
	m_r[0] = m_ea;
}

/*  MOVT    Rn */
void MOVT(const UINT16 opcode)
{
	m_r[Rn] = m_sr & T;
}

/*  MUL.L   Rm,Rn */
static inline void MULL(const UINT16 opcode)
{
	m_macl = m_r[Rn] * m_r[Rm];
	sh3_total_cycles += 1;
}

/*  MULS    Rm,Rn */
static inline void MULS(const UINT16 opcode)
{
	m_macl = (INT16) m_r[Rn] * (INT16) m_r[Rm];
}

/*  MULU    Rm,Rn */
static inline void MULU(const UINT16 opcode)
{
	m_macl = (UINT16) m_r[Rn] * (UINT16) m_r[Rm];
}

/*  NEG     Rm,Rn */
static inline void NEG(const UINT16 opcode)
{
	m_r[Rn] = 0 - m_r[Rm];
}

/*  NEGC    Rm,Rn */
static inline void NEGC(const UINT16 opcode)
{
	UINT32 temp;

	temp = m_r[Rm];
	m_r[Rn] = -temp - (m_sr & T);
	if (temp || (m_sr & T))
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  NOP */
static inline void NOP(const UINT16 opcode)
{
}

/*  NOT     Rm,Rn */
static inline void NOT(const UINT16 opcode)
{
	m_r[Rn] = ~m_r[Rm];
}

/*  OR      Rm,Rn */
static inline void OR(const UINT16 opcode)
{
	m_r[Rn] |= m_r[Rm];
}

/*  OR      #imm,R0 */
static inline void ORI(const UINT16 opcode)
{
	m_r[0] |= (opcode&0xff);
}

/*  OR.B    #imm,@(R0,GBR) */
static inline void ORM(const UINT16 opcode)
{
	UINT32 temp;

	m_ea = m_gbr + m_r[0];
	temp = RB( m_ea );
	temp |= (opcode&0xff);
	WB(m_ea, temp );
	sh3_total_cycles += 2;
}

/*  ROTCL   Rn */
static inline void ROTCL(const UINT16 opcode)
{
	UINT32 n = Rn;

	UINT32 temp;

	temp = (m_r[n] >> 31) & T;
	m_r[n] = (m_r[n] << 1) | (m_sr & T);
	m_sr = (m_sr & ~T) | temp;
}

/*  ROTCR   Rn */
static inline void ROTCR(const UINT16 opcode)
{
	UINT32 n = Rn;

	UINT32 temp;
	temp = (m_sr & T) << 31;
	if (m_r[n] & T)
		m_sr |= T;
	else
		m_sr &= ~T;
	m_r[n] = (m_r[n] >> 1) | temp;
}

/*  ROTL    Rn */
static inline void ROTL(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_sr = (m_sr & ~T) | ((m_r[n] >> 31) & T);
	m_r[n] = (m_r[n] << 1) | (m_r[n] >> 31);
}

/*  ROTR    Rn */
static inline void ROTR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_sr = (m_sr & ~T) | (m_r[n] & T);
	m_r[n] = (m_r[n] >> 1) | (m_r[n] << 31);
}

/*  RTE */
static inline void RTE(const UINT16 opcode)
{
	m_delay = m_pc;
	m_pc = m_ea = m_spc;
//	if ((machine().debug_flags & DEBUG_FLAG_ENABLED) != 0)
//		sh4_syncronize_register_bank((m_sr & sRB) >> 29);
	if ((m_ssr & sRB) != (m_sr & sRB))
		sh4_change_register_bank(m_ssr & sRB ? 1 : 0);
	m_sr = m_ssr;
	sh3_total_cycles += 3;
	sh4_exception_recompute();
}

/*  RTS */
static inline void RTS(const UINT16 opcode)
{
	m_delay = m_pc;
	m_pc = m_ea = m_pr;
	sh3_total_cycles += 1;
}

/*  SETT */
static inline void SETT(const UINT16 opcode)
{
	m_sr |= T;
}

/*  SHAL    Rn      (same as SHLL) */
static inline void SHAL(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_sr = (m_sr & ~T) | ((m_r[n] >> 31) & T);
	m_r[n] <<= 1;
}

/*  SHAR    Rn */
static inline void SHAR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_sr = (m_sr & ~T) | (m_r[n] & T);
	m_r[n] = (UINT32)((INT32)m_r[n] >> 1);
}

/*  SHLL    Rn      (same as SHAL) */
static inline void SHLL(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_sr = (m_sr & ~T) | ((m_r[n] >> 31) & T);
	m_r[n] <<= 1;
}

/*  SHLL2   Rn */
static inline void SHLL2(const UINT16 opcode)
{
	m_r[Rn] <<= 2;
}

/*  SHLL8   Rn */
static inline void SHLL8(const UINT16 opcode)
{
	m_r[Rn] <<= 8;
}

/*  SHLL16  Rn */
static inline void SHLL16(const UINT16 opcode)
{
	m_r[Rn] <<= 16;
}

/*  SHLR    Rn */
static inline void SHLR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_sr = (m_sr & ~T) | (m_r[n] & T);
	m_r[n] >>= 1;
}

/*  SHLR2   Rn */
static inline void SHLR2(const UINT16 opcode)
{
	m_r[Rn] >>= 2;
}

/*  SHLR8   Rn */
static inline void SHLR8(const UINT16 opcode)
{
	m_r[Rn] >>= 8;
}

/*  SHLR16  Rn */
static inline void SHLR16(const UINT16 opcode)
{
	m_r[Rn] >>= 16;
}

/*  SLEEP */
static inline void SLEEP(const UINT16 opcode)
{
	/* 0 = normal mode */
	/* 1 = enters into power-down mode */
	/* 2 = go out the power-down mode after an exception */
	if(m_sleep_mode != 2)
		m_pc -= 2;
	sh3_total_cycles += 2;
	/* Wait_for_exception; */
	if(m_sleep_mode == 0)
		m_sleep_mode = 1;
	else if(m_sleep_mode == 2)
		m_sleep_mode = 0;
}

/*  STC     SR,Rn */
static inline void STCSR(const UINT16 opcode)
{
	m_r[Rn] = m_sr;
}

/*  STC     GBR,Rn */
static inline void STCGBR(const UINT16 opcode)
{
	m_r[Rn] = m_gbr;
}

/*  STC     VBR,Rn */
static inline void STCVBR(const UINT16 opcode)
{
	m_r[Rn] = m_vbr;
}

/*  STC.L   SR,@-Rn */
static inline void STCMSR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_sr );
	sh3_total_cycles += 1;
}

/*  STC.L   GBR,@-Rn */
static inline void STCMGBR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_gbr );
	sh3_total_cycles += 1;
}

/*  STC.L   VBR,@-Rn */
static inline void STCMVBR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_vbr );
	sh3_total_cycles += 1;
}

/*  STS     MACH,Rn */
static inline void STSMACH(const UINT16 opcode)
{
	m_r[Rn] = m_mach;
}

/*  STS     MACL,Rn */
static inline void STSMACL(const UINT16 opcode)
{
	m_r[Rn] = m_macl;
}

/*  STS     PR,Rn */
static inline void STSPR(const UINT16 opcode)
{
	m_r[Rn] = m_pr;
}

/*  STS.L   MACH,@-Rn */
static inline void STSMMACH(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_mach );
}

/*  STS.L   MACL,@-Rn */
static inline void STSMMACL(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_macl );
}

/*  STS.L   PR,@-Rn */
static inline void STSMPR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_pr );
}

/*  SUB     Rm,Rn */
static inline void SUB(const UINT16 opcode)
{
	m_r[Rn] -= m_r[Rm];
}

/*  SUBC    Rm,Rn */
static inline void SUBC(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	UINT32 tmp0, tmp1;

	tmp1 = m_r[n] - m_r[m];
	tmp0 = m_r[n];
	m_r[n] = tmp1 - (m_sr & T);
	if (tmp0 < tmp1)
		m_sr |= T;
	else
		m_sr &= ~T;
	if (tmp1 < m_r[n])
		m_sr |= T;
}

/*  SUBV    Rm,Rn */
static inline void SUBV(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	INT32 dest, src, ans;

	if ((INT32) m_r[n] >= 0)
		dest = 0;
	else
		dest = 1;
	if ((INT32) m_r[m] >= 0)
		src = 0;
	else
		src = 1;
	src += dest;
	m_r[n] -= m_r[m];
	if ((INT32) m_r[n] >= 0)
		ans = 0;
	else
		ans = 1;
	ans += dest;
	if (src == 1)
	{
		if (ans == 1)
			m_sr |= T;
		else
			m_sr &= ~T;
	}
	else
		m_sr &= ~T;
}

/*  SWAP.B  Rm,Rn */
static inline void SWAPB(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	UINT32 temp0, temp1;

	temp0 = m_r[m] & 0xffff0000;
	temp1 = (m_r[m] & 0x000000ff) << 8;
	m_r[n] = (m_r[m] >> 8) & 0x000000ff;
	m_r[n] = m_r[n] | temp1 | temp0;
}

/*  SWAP.W  Rm,Rn */
static inline void SWAPW(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	UINT32 temp;

	temp = (m_r[m] >> 16) & 0x0000ffff;
	m_r[n] = (m_r[m] << 16) | temp;
}

/*  TAS.B   @Rn */
static inline void TAS(const UINT16 opcode)
{
	UINT32 n = Rn;

	UINT32 temp;
	m_ea = m_r[n];
	/* Bus Lock enable */
	temp = RB( m_ea );
	if (temp == 0)
		m_sr |= T;
	else
		m_sr &= ~T;
	temp |= 0x80;
	/* Bus Lock disable */
	WB(m_ea, temp );
	sh3_total_cycles += 3;
}

/*  TRAPA   #imm */
static inline void TRAPA(const UINT16 opcode)
{
	UINT32 imm = opcode & 0xff;

	if (m_cpu_type == CPU_TYPE_SH4)
	{
		m_m[TRA] = imm << 2;
	}
	else /* SH3 */
	{
		m_sh3internal_upper[SH3_TRA_ADDR] = imm << 2;
	}


	m_ssr = m_sr;
	m_spc = m_pc;
	m_sgr = m_r[15];

	m_sr |= MD;
//	if ((machine().debug_flags & DEBUG_FLAG_ENABLED) != 0)
//		sh4_syncronize_register_bank((m_sr & sRB) >> 29);
	if (!(m_sr & sRB))
		sh4_change_register_bank(1);
	m_sr |= sRB;
	m_sr |= BL;
	sh4_exception_recompute();

	if (m_cpu_type == CPU_TYPE_SH4)
	{
		m_m[EXPEVT] = 0x00000160;
	}
	else /* SH3 */
	{
		m_sh3internal_upper[SH3_EXPEVT_ADDR] = 0x00000160;
	}

	m_pc = m_vbr + 0x00000100;

	sh3_total_cycles += 7;
}

/*  TST     Rm,Rn */
static inline void TST(const UINT16 opcode)
{
	if ((m_r[Rn] & m_r[Rm]) == 0)
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  TST     #imm,R0 */
static inline void TSTI(const UINT16 opcode)
{
	UINT32 imm = opcode & 0xff;

	if ((imm & m_r[0]) == 0)
		m_sr |= T;
	else
		m_sr &= ~T;
}

/*  TST.B   #imm,@(R0,GBR) */
static inline void TSTM(const UINT16 opcode)
{
	UINT32 imm = opcode & 0xff;

	m_ea = m_gbr + m_r[0];
	if ((imm & RB( m_ea )) == 0)
		m_sr |= T;
	else
		m_sr &= ~T;
	sh3_total_cycles += 2;
}

/*  XOR     Rm,Rn */
static inline void XOR(const UINT16 opcode)
{
	m_r[Rn] ^= m_r[Rm];
}

/*  XOR     #imm,R0 */
static inline void XORI(const UINT16 opcode)
{
	UINT32 imm = opcode & 0xff;
	m_r[0] ^= imm;
}

/*  XOR.B   #imm,@(R0,GBR) */
static inline void XORM(const UINT16 opcode)
{
	UINT32 imm = opcode & 0xff;
	UINT32 temp;

	m_ea = m_gbr + m_r[0];
	temp = RB( m_ea );
	temp ^= imm;
	WB(m_ea, temp );
	sh3_total_cycles += 2;
}

/*  XTRCT   Rm,Rn */
static inline void XTRCT(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	UINT32 temp;

	temp = (m_r[m] << 16) & 0xffff0000;
	m_r[n] = (m_r[n] >> 16) & 0x0000ffff;
	m_r[n] |= temp;
}

/*  STC     SSR,Rn */
static inline void STCSSR(const UINT16 opcode)
{
	m_r[Rn] = m_ssr;
}

/*  STC     SPC,Rn */
static inline void STCSPC(const UINT16 opcode)
{
	m_r[Rn] = m_spc;
}

/*  STC     SGR,Rn */
static inline void STCSGR(const UINT16 opcode)
{
	m_r[Rn] = m_sgr;
}

/*  STS     FPUL,Rn */
static inline void STSFPUL(const UINT16 opcode)
{
	m_r[Rn] = m_fpul;
}

/*  STS     FPSCR,Rn */
static inline void STSFPSCR(const UINT16 opcode)
{
	m_r[Rn] = m_fpscr & 0x003FFFFF;
}

/*  STC     DBR,Rn */
static inline void STCDBR(const UINT16 opcode)
{
	m_r[Rn] = m_dbr;
}

/*  STCRBANK   Rm_BANK,Rn */
static inline void STCRBANK(const UINT16 opcode)
{
	UINT32 m = Rm;

	m_r[Rn] = m_rbnk[m_sr&sRB ? 0 : 1][m & 7];
}

/*  STCMRBANK   Rm_BANK,@-Rn */
static inline void STCMRBANK(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_rbnk[m_sr&sRB ? 0 : 1][m & 7]);
}

/*  MOVCA.L     R0,@Rn */
static inline void MOVCAL(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	WL(m_ea, m_r[0] );
}

static inline void CLRS(const UINT16 opcode)
{
	m_sr &= ~S;
}

static inline void SETS(const UINT16 opcode)
{
	m_sr |= S;
}

/*  STS.L   SGR,@-Rn */
static inline void STCMSGR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_sgr );
}

/*  STS.L   FPUL,@-Rn */
static inline void STSMFPUL(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_fpul );
}

/*  STS.L   FPSCR,@-Rn */
static inline void STSMFPSCR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_fpscr & 0x003FFFFF);
}

/*  STC.L   DBR,@-Rn */
static inline void STCMDBR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_dbr );
}

/*  STC.L   SSR,@-Rn */
static inline void STCMSSR(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_ssr );
}

/*  STC.L   SPC,@-Rn */
static inline void STCMSPC(const UINT16 opcode)
{
	UINT32 n = Rn;

	m_r[n] -= 4;
	m_ea = m_r[n];
	WL(m_ea, m_spc );
}

/*  LDS.L   @Rm+,FPUL */
static inline void LDSMFPUL(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	m_fpul = RL(m_ea );
	m_r[Rn] += 4;
}

/*  LDS.L   @Rm+,FPSCR */
static inline void LDSMFPSCR(const UINT16 opcode)
{
	UINT32 s;

	s = m_fpscr;
	m_ea = m_r[Rn];
	m_fpscr = RL(m_ea );
	m_fpscr &= 0x003FFFFF;
	m_r[Rn] += 4;
	if ((s & FR) != (m_fpscr & FR))
		sh4_swap_fp_registers();
#ifdef LSB_FIRST
	if ((s & PR) != (m_fpscr & PR))
		sh4_swap_fp_couples();
#endif
	m_fpu_sz = (m_fpscr & SZ) ? 1 : 0;
	m_fpu_pr = (m_fpscr & PR) ? 1 : 0;
}

/*  LDC.L   @Rm+,DBR */
static inline void LDCMDBR(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	m_dbr = RL(m_ea );
	m_r[Rn] += 4;
}

/*  LDC.L   @Rn+,Rm_BANK */
static inline void LDCMRBANK(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	m_ea = m_r[n];
	m_rbnk[m_sr&sRB ? 0 : 1][m & 7] = RL(m_ea );
	m_r[n] += 4;
}

/*  LDC.L   @Rm+,SSR */
static inline void LDCMSSR(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	m_ssr = RL(m_ea );
	m_r[Rn] += 4;
}

/*  LDC.L   @Rm+,SPC */
static inline void LDCMSPC(const UINT16 opcode)
{
	m_ea = m_r[Rn];
	m_spc = RL(m_ea );
	m_r[Rn] += 4;
}

/*  LDS     Rm,FPUL */
static inline void LDSFPUL(const UINT16 opcode)
{
	m_fpul = m_r[Rn];
}

/*  LDS     Rm,FPSCR */
static inline void LDSFPSCR(const UINT16 opcode)
{
	UINT32 s;

	s = m_fpscr;
	m_fpscr = m_r[Rn] & 0x003FFFFF;
	if ((s & FR) != (m_fpscr & FR))
		sh4_swap_fp_registers();
#ifdef LSB_FIRST
	if ((s & PR) != (m_fpscr & PR))
		sh4_swap_fp_couples();
#endif
	m_fpu_sz = (m_fpscr & SZ) ? 1 : 0;
	m_fpu_pr = (m_fpscr & PR) ? 1 : 0;
}

/*  LDC     Rm,DBR */
static inline void LDCDBR(const UINT16 opcode)
{
	m_dbr = m_r[Rn];
}

/*  SHAD    Rm,Rn */
static inline void SHAD(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if ((m_r[m] & 0x80000000) == 0)
		m_r[n] = m_r[n] << (m_r[m] & 0x1F);
	else if ((m_r[m] & 0x1F) == 0) {
		if ((m_r[n] & 0x80000000) == 0)
			m_r[n] = 0;
		else
			m_r[n] = 0xFFFFFFFF;
	} else
		m_r[n]=(INT32)m_r[n] >> ((~m_r[m] & 0x1F)+1);
}

/*  SHLD    Rm,Rn */
static inline void SHLD(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if ((m_r[m] & 0x80000000) == 0)
		m_r[n] = m_r[n] << (m_r[m] & 0x1F);
	else if ((m_r[m] & 0x1F) == 0)
		m_r[n] = 0;
	else
		m_r[n] = m_r[n] >> ((~m_r[m] & 0x1F)+1);
}

/*  LDCRBANK   Rn,Rm_BANK */
static inline void LDCRBANK(const UINT16 opcode)
{
	UINT32 m = Rm;

	m_rbnk[m_sr&sRB ? 0 : 1][m & 7] = m_r[Rn];
}

/*  LDC     Rm,SSR */
static inline void LDCSSR(const UINT16 opcode)
{
	m_ssr = m_r[Rn];
}

/*  LDC     Rm,SPC */
static inline void LDCSPC(const UINT16 opcode)
{
	m_spc = m_r[Rn];
}

/*  PREF     @Rn */
static inline void PREFM(const UINT16 opcode)
{
	int a;
	UINT32 addr,dest,sq;

	addr = m_r[Rn]; // address
	if ((addr >= 0xE0000000) && (addr <= 0xE3FFFFFF))
	{
		if (m_sh4_mmu_enabled)
		{
			addr = addr & 0xFFFFFFE0;
			dest = sh4_getsqremap(addr); // good enough for naomi-gd rom, probably not much else

		}
		else
		{
			sq = (addr & 0x20) >> 5;
			dest = addr & 0x03FFFFE0;
			if (sq == 0)
			{
				if (m_cpu_type == CPU_TYPE_SH4)
				{
					dest |= (m_m[QACR0] & 0x1C) << 24;
				}
				else
				{
					fatalerror("m_cpu_type != CPU_TYPE_SH4 but access internal regs\n", 0);
				}
			}
			else
			{
				if (m_cpu_type == CPU_TYPE_SH4)
				{
					dest |= (m_m[QACR1] & 0x1C) << 24;
				}
				else
				{
					fatalerror("m_cpu_type != CPU_TYPE_SH4 but access internal regs\n", 0);
				}

			}
			addr = addr & 0xFFFFFFE0;
		}

		for (a = 0;a < 4;a++)
		{
			// shouldn't be causing a memory read, should store sq writes in registers.
			//m_program->write_qword(dest, m_program->read_qword(addr));
			WL(dest, RL(addr));
			WL(dest+4, RL(addr+4));
			addr += 8;
			dest += 8;
		}
	}
}

/*****************************************************************************
 *  OPCODE DISPATCHERS
 *****************************************************************************/

















/*  FMOV.S  @Rm+,FRn PR=0 SZ=0 1111nnnnmmmm1001 */
/*  FMOV    @Rm+,DRn PR=0 SZ=1 1111nnn0mmmm1001 */
/*  FMOV    @Rm+,XDn PR=0 SZ=1 1111nnn1mmmm1001 */
/*  FMOV    @Rm+,XDn PR=1      1111nnn1mmmm1001 */
static inline void FMOVMRIFR(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		m_ea = m_r[m];
		m_r[m] += 8;
		m_xf[n+NATIVE_ENDIAN_VALUE_LE_BE(1,0)] = RL(m_ea );
		m_xf[n+NATIVE_ENDIAN_VALUE_LE_BE(0,1)] = RL(m_ea+4 );
	} else {              /* PR = 0 */
		if (m_fpu_sz) { /* SZ = 1 */
			if (n & 1) {
				n = n & 14;
				m_ea = m_r[m];
				m_xf[n] = RL(m_ea );
				m_r[m] += 4;
				m_xf[n+1] = RL(m_ea+4 );
				m_r[m] += 4;
			} else {
				m_ea = m_r[m];
				m_fr[n] = RL(m_ea );
				m_r[m] += 4;
				m_fr[n+1] = RL(m_ea+4 );
				m_r[m] += 4;
			}
		} else {              /* SZ = 0 */
			m_ea = m_r[m];
			m_fr[n] = RL(m_ea );
			m_r[m] += 4;
		}
	}
}

/*  FMOV.S  FRm,@Rn PR=0 SZ=0 1111nnnnmmmm1010 */
/*  FMOV    DRm,@Rn PR=0 SZ=1 1111nnnnmmm01010 */
/*  FMOV    XDm,@Rn PR=0 SZ=1 1111nnnnmmm11010 */
/*  FMOV    XDm,@Rn PR=1      1111nnnnmmm11010 */
static inline void FMOVFRMR(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		m= m & 14;
		m_ea = m_r[n];
		WL(m_ea,m_xf[m+NATIVE_ENDIAN_VALUE_LE_BE(1,0)] );
		WL(m_ea+4,m_xf[m+NATIVE_ENDIAN_VALUE_LE_BE(0,1)] );
	} else {              /* PR = 0 */
		if (m_fpu_sz) { /* SZ = 1 */
			if (m & 1) {
				m= m & 14;
				m_ea = m_r[n];
				WL(m_ea,m_xf[m] );
				WL(m_ea+4,m_xf[m+1] );
			} else {
				m_ea = m_r[n];
				WL(m_ea,m_fr[m] );
				WL(m_ea+4,m_fr[m+1] );
			}
		} else {              /* SZ = 0 */
			m_ea = m_r[n];
			WL(m_ea,m_fr[m] );
		}
	}
}

/*  FMOV.S  FRm,@-Rn PR=0 SZ=0 1111nnnnmmmm1011 */
/*  FMOV    DRm,@-Rn PR=0 SZ=1 1111nnnnmmm01011 */
/*  FMOV    XDm,@-Rn PR=0 SZ=1 1111nnnnmmm11011 */
/*  FMOV    XDm,@-Rn PR=1      1111nnnnmmm11011 */
static inline void FMOVFRMDR(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		m= m & 14;
		m_r[n] -= 8;
		m_ea = m_r[n];
		WL(m_ea,m_xf[m+NATIVE_ENDIAN_VALUE_LE_BE(1,0)] );
		WL(m_ea+4,m_xf[m+NATIVE_ENDIAN_VALUE_LE_BE(0,1)] );
	} else {              /* PR = 0 */
		if (m_fpu_sz) { /* SZ = 1 */
			if (m & 1) {
				m= m & 14;
				m_r[n] -= 8;
				m_ea = m_r[n];
				WL(m_ea,m_xf[m] );
				WL(m_ea+4,m_xf[m+1] );
			} else {
				m_r[n] -= 8;
				m_ea = m_r[n];
				WL(m_ea,m_fr[m] );
				WL(m_ea+4,m_fr[m+1] );
			}
		} else {              /* SZ = 0 */
			m_r[n] -= 4;
			m_ea = m_r[n];
			WL(m_ea,m_fr[m] );
		}
	}
}

/*  FMOV.S  FRm,@(R0,Rn) PR=0 SZ=0 1111nnnnmmmm0111 */
/*  FMOV    DRm,@(R0,Rn) PR=0 SZ=1 1111nnnnmmm00111 */
/*  FMOV    XDm,@(R0,Rn) PR=0 SZ=1 1111nnnnmmm10111 */
/*  FMOV    XDm,@(R0,Rn) PR=1      1111nnnnmmm10111 */
static inline void FMOVFRS0(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		m= m & 14;
		m_ea = m_r[0] + m_r[n];
		WL(m_ea,m_xf[m+NATIVE_ENDIAN_VALUE_LE_BE(1,0)] );
		WL(m_ea+4,m_xf[m+NATIVE_ENDIAN_VALUE_LE_BE(0,1)] );
	} else {              /* PR = 0 */
		if (m_fpu_sz) { /* SZ = 1 */
			if (m & 1) {
				m= m & 14;
				m_ea = m_r[0] + m_r[n];
				WL(m_ea,m_xf[m] );
				WL(m_ea+4,m_xf[m+1] );
			} else {
				m_ea = m_r[0] + m_r[n];
				WL(m_ea,m_fr[m] );
				WL(m_ea+4,m_fr[m+1] );
			}
		} else {              /* SZ = 0 */
			m_ea = m_r[0] + m_r[n];
			WL(m_ea,m_fr[m] );
		}
	}
}

/*  FMOV.S  @(R0,Rm),FRn PR=0 SZ=0 1111nnnnmmmm0110 */
/*  FMOV    @(R0,Rm),DRn PR=0 SZ=1 1111nnn0mmmm0110 */
/*  FMOV    @(R0,Rm),XDn PR=0 SZ=1 1111nnn1mmmm0110 */
/*  FMOV    @(R0,Rm),XDn PR=1      1111nnn1mmmm0110 */
static inline void FMOVS0FR(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n= n & 14;
		m_ea = m_r[0] + m_r[m];
		m_xf[n+NATIVE_ENDIAN_VALUE_LE_BE(1,0)] = RL(m_ea );
		m_xf[n+NATIVE_ENDIAN_VALUE_LE_BE(0,1)] = RL(m_ea+4 );
	} else {              /* PR = 0 */
		if (m_fpu_sz) { /* SZ = 1 */
			if (n & 1) {
				n= n & 14;
				m_ea = m_r[0] + m_r[m];
				m_xf[n] = RL(m_ea );
				m_xf[n+1] = RL(m_ea+4 );
			} else {
				m_ea = m_r[0] + m_r[m];
				m_fr[n] = RL(m_ea );
				m_fr[n+1] = RL(m_ea+4 );
			}
		} else {              /* SZ = 0 */
			m_ea = m_r[0] + m_r[m];
			m_fr[n] = RL(m_ea );
		}
	}
}

/*  FMOV.S  @Rm,FRn PR=0 SZ=0 1111nnnnmmmm1000 */
/*  FMOV    @Rm,DRn PR=0 SZ=1 1111nnn0mmmm1000 */
/*  FMOV    @Rm,XDn PR=0 SZ=1 1111nnn1mmmm1000 */
/*  FMOV    @Rm,XDn PR=1      1111nnn1mmmm1000 */
/*  FMOV    @Rm,DRn PR=1      1111nnn0mmmm1000 */
static inline void FMOVMRFR(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		if (n & 1) {
			n= n & 14;
			m_ea = m_r[m];
			m_xf[n+NATIVE_ENDIAN_VALUE_LE_BE(1,0)] = RL(m_ea );
			m_xf[n+NATIVE_ENDIAN_VALUE_LE_BE(0,1)] = RL(m_ea+4 );
		} else {
			n= n & 14;
			m_ea = m_r[m];
			m_fr[n+NATIVE_ENDIAN_VALUE_LE_BE(1,0)] = RL(m_ea );
			m_fr[n+NATIVE_ENDIAN_VALUE_LE_BE(0,1)] = RL(m_ea+4 );
		}
	} else {              /* PR = 0 */
		if (m_fpu_sz) { /* SZ = 1 */
			if (n & 1) {
				n= n & 14;
				m_ea = m_r[m];
				m_xf[n] = RL(m_ea );
				m_xf[n+1] = RL(m_ea+4 );
			} else {
				n= n & 14;
				m_ea = m_r[m];
				m_fr[n] = RL(m_ea );
				m_fr[n+1] = RL(m_ea+4 );
			}
		} else {              /* SZ = 0 */
			m_ea = m_r[m];
			m_fr[n] = RL(m_ea );
		}
	}
}

/*  FMOV    FRm,FRn PR=0 SZ=0 FRm -> FRn 1111nnnnmmmm1100 */
/*  FMOV    DRm,DRn PR=0 SZ=1 DRm -> DRn 1111nnn0mmm01100 */
/*  FMOV    XDm,DRn PR=1      XDm -> DRn 1111nnn0mmm11100 */
/*  FMOV    DRm,XDn PR=1      DRm -> XDn 1111nnn1mmm01100 */
/*  FMOV    XDm,XDn PR=1      XDm -> XDn 1111nnn1mmm11100 */
static inline void FMOVFR(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if ((m_fpu_sz == 0) && (m_fpu_pr == 0)) /* SZ = 0 */
		m_fr[n] = m_fr[m];
	else { /* SZ = 1 or PR = 1 */
		if (m & 1) {
			if (n & 1) {
				m_xf[n & 14] = m_xf[m & 14];
				m_xf[n | 1] = m_xf[m | 1];
			} else {
				m_fr[n] = m_xf[m & 14];
				m_fr[n | 1] = m_xf[m | 1];
			}
		} else {
			if (n & 1) {
				m_xf[n & 14] = m_fr[m];
				m_xf[n | 1] = m_fr[m | 1]; // (a&14)+1 -> a|1
			} else {
				m_fr[n] = m_fr[m];
				m_fr[n | 1] = m_fr[m | 1];
			}
		}
	}
}

/*  FLDI1  FRn 1111nnnn10011101 */
static inline void FLDI1(const UINT16 opcode)
{
	m_fr[Rn] = 0x3F800000;
}

/*  FLDI0  FRn 1111nnnn10001101 */
static inline void FLDI0(const UINT16 opcode)
{
	m_fr[Rn] = 0;
}

/*  FLDS FRm,FPUL 1111mmmm00011101 */
static inline void  FLDS(const UINT16 opcode)
{
	m_fpul = m_fr[Rn];
}

/*  FSTS FPUL,FRn 1111nnnn00001101 */
static inline void  FSTS(const UINT16 opcode)
{
	m_fr[Rn] = m_fpul;
}

/* FRCHG 1111101111111101 */
void FRCHG()
{
	m_fpscr ^= FR;
	sh4_swap_fp_registers();
}

/* FSCHG 1111001111111101 */
void FSCHG()
{
	m_fpscr ^= SZ;
	m_fpu_sz = (m_fpscr & SZ) ? 1 : 0;
}

/* FTRC FRm,FPUL PR=0 1111mmmm00111101 */
/* FTRC DRm,FPUL PR=1 1111mmm000111101 */
static inline void FTRC(const UINT16 opcode)
{
	UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		if(n & 1)
			fatalerror("SH-4: FTRC opcode used with n %d",n);

		n = n & 14;
		*((INT32 *)&m_fpul) = (INT32)FP_RFD(n);
	} else {              /* PR = 0 */
		/* read m_fr[n] as float -> truncate -> fpul(32) */
		*((INT32 *)&m_fpul) = (INT32)FP_RFS(n);
	}
}

/* FLOAT FPUL,FRn PR=0 1111nnnn00101101 */
/* FLOAT FPUL,DRn PR=1 1111nnn000101101 */
static inline void FLOAT(const UINT16 opcode)
{
	UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		if(n & 1)
			fatalerror("SH-4: FLOAT opcode used with n %d",n);

		n = n & 14;
		FP_RFD(n) = (double)*((INT32 *)&m_fpul);
	} else {              /* PR = 0 */
		FP_RFS(n) = (float)*((INT32 *)&m_fpul);
	}
}

/* FNEG FRn PR=0 1111nnnn01001101 */
/* FNEG DRn PR=1 1111nnn001001101 */
static inline void FNEG(const UINT16 opcode)
{
	UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		FP_RFD(n) = -FP_RFD(n);
	} else {              /* PR = 0 */
		FP_RFS(n) = -FP_RFS(n);
	}
}

/* FABS FRn PR=0 1111nnnn01011101 */
/* FABS DRn PR=1 1111nnn001011101 */
static inline void FABS(const UINT16 opcode)
{
	UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
#ifdef LSB_FIRST
		n = n | 1; // n & 14 + 1
		m_fr[n] = m_fr[n] & 0x7fffffff;
#else
		n = n & 14;
		m_fr[n] = m_fr[n] & 0x7fffffff;
#endif
	} else {              /* PR = 0 */
		m_fr[n] = m_fr[n] & 0x7fffffff;
	}
}

/* FCMP/EQ FRm,FRn PR=0 1111nnnnmmmm0100 */
/* FCMP/EQ DRm,DRn PR=1 1111nnn0mmm00100 */
static inline void FCMP_EQ(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		m = m & 14;
		if (FP_RFD(n) == FP_RFD(m))
			m_sr |= T;
		else
			m_sr &= ~T;
	} else {              /* PR = 0 */
		if (FP_RFS(n) == FP_RFS(m))
			m_sr |= T;
		else
			m_sr &= ~T;
	}
}

/* FCMP/GT FRm,FRn PR=0 1111nnnnmmmm0101 */
/* FCMP/GT DRm,DRn PR=1 1111nnn0mmm00101 */
static inline void FCMP_GT(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		m = m & 14;
		if (FP_RFD(n) > FP_RFD(m))
			m_sr |= T;
		else
			m_sr &= ~T;
	} else {              /* PR = 0 */
		if (FP_RFS(n) > FP_RFS(m))
			m_sr |= T;
		else
			m_sr &= ~T;
	}
}

/* FCNVDS DRm,FPUL PR=1 1111mmm010111101 */
static inline void FCNVDS(const UINT16 opcode)
{
	UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		if (m_fpscr & RM)
			m_fr[n | NATIVE_ENDIAN_VALUE_LE_BE(0,1)] &= 0xe0000000; /* round toward zero*/
		*((float *)&m_fpul) = (float)FP_RFD(n);
	}
}

/* FCNVSD FPUL, DRn PR=1 1111nnn010101101 */
static inline void FCNVSD(const UINT16 opcode)
{
	UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		FP_RFD(n) = (double)*((float *)&m_fpul);
	}
}

/* FADD FRm,FRn PR=0 1111nnnnmmmm0000 */
/* FADD DRm,DRn PR=1 1111nnn0mmm00000 */
static inline void FADD(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		m = m & 14;
		FP_RFD(n) = FP_RFD(n) + FP_RFD(m);
	} else {              /* PR = 0 */
		FP_RFS(n) = FP_RFS(n) + FP_RFS(m);
	}
}

/* FSUB FRm,FRn PR=0 1111nnnnmmmm0001 */
/* FSUB DRm,DRn PR=1 1111nnn0mmm00001 */
static inline void FSUB(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		m = m & 14;
		FP_RFD(n) = FP_RFD(n) - FP_RFD(m);
	} else {              /* PR = 0 */
		FP_RFS(n) = FP_RFS(n) - FP_RFS(m);
	}
}


/* FMUL FRm,FRn PR=0 1111nnnnmmmm0010 */
/* FMUL DRm,DRn PR=1 1111nnn0mmm00010 */
static inline void FMUL(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		m = m & 14;
		FP_RFD(n) = FP_RFD(n) * FP_RFD(m);
	} else {              /* PR = 0 */
		FP_RFS(n) = FP_RFS(n) * FP_RFS(m);
	}
}

/* FDIV FRm,FRn PR=0 1111nnnnmmmm0011 */
/* FDIV DRm,DRn PR=1 1111nnn0mmm00011 */
static inline void FDIV(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		m = m & 14;
		if (FP_RFD(m) == 0)
			return;
		FP_RFD(n) = FP_RFD(n) / FP_RFD(m);
	} else {              /* PR = 0 */
		if (FP_RFS(m) == 0)
			return;
		FP_RFS(n) = FP_RFS(n) / FP_RFS(m);
	}
}

/* FMAC FR0,FRm,FRn PR=0 1111nnnnmmmm1110 */
static inline void FMAC(const UINT16 opcode)
{
	UINT32 m = Rm; UINT32 n = Rn;

	if (m_fpu_pr == 0) { /* PR = 0 */
		FP_RFS(n) = (FP_RFS(0) * FP_RFS(m)) + FP_RFS(n);
	}
}

/* FSQRT FRn PR=0 1111nnnn01101101 */
/* FSQRT DRn PR=1 1111nnnn01101101 */
static inline void FSQRT(const UINT16 opcode)
{
	UINT32 n = Rn;

	if (m_fpu_pr) { /* PR = 1 */
		n = n & 14;
		if (FP_RFD(n) < 0)
			return;
		FP_RFD(n) = sqrtf(FP_RFD(n));
	} else {              /* PR = 0 */
		if (FP_RFS(n) < 0)
			return;
		FP_RFS(n) = sqrtf(FP_RFS(n));
	}
}

/* FSRRA FRn PR=0 1111nnnn01111101 */
static inline void FSRRA(const UINT16 opcode)
{
	UINT32 n = Rn;

	if (FP_RFS(n) < 0)
		return;
	FP_RFS(n) = 1.0 / sqrtf(FP_RFS(n));
}

/*  FSSCA FPUL,FRn PR=0 1111nnn011111101 */
void FSSCA(const UINT16 opcode)
{
	UINT32 n = Rn;

float angle;

	angle = (((float)(m_fpul & 0xFFFF)) / 65536.0) * 2.0 * M_PI;
	FP_RFS(n) = sinf(angle);
	FP_RFS(n+1) = cosf(angle);
}

/* FIPR FVm,FVn PR=0 1111nnmm11101101 */
static inline void FIPR(const UINT16 opcode)
{
	UINT32 n = Rn;

UINT32 m;
float ml[4];
int a;

	m = (n & 3) << 2;
	n = n & 12;
	for (a = 0;a < 4;a++)
		ml[a] = FP_RFS(n+a) * FP_RFS(m+a);
	FP_RFS(n+3) = ml[0] + ml[1] + ml[2] + ml[3];
}

/* FTRV XMTRX,FVn PR=0 1111nn0111111101 */
void FTRV(const UINT16 opcode)
{
	UINT32 n = Rn;

int i,j;
float sum[4];

	n = n & 12;
	for (i = 0;i < 4;i++) {
		sum[i] = 0;
		for (j=0;j < 4;j++)
			sum[i] += FP_XFS((j << 2) + i)*FP_RFS(n + j);
	}
	for (i = 0;i < 4;i++)
		FP_RFS(n + i) = sum[i];
}

static inline void op1111_0xf13(const UINT16 opcode)
{
	if (opcode & 0x100) {
			if (opcode & 0x200) {
				switch (opcode & 0xC00)
				{
					case 0x000:
						FSCHG();
						break;
					case 0x800:
						FRCHG();
						break;
					default:
						//debugger_break(machine());
						break;
				}
			} else {
				FTRV(opcode);
			}
		} else {
			FSSCA(opcode);
		}
}

static void dbreak(const UINT16 opcode)
{
	//debugger_break(machine());
}


static inline void op1111_0x13(UINT16 opcode)
{
	switch((opcode >> 4) & 0x0f)
	{
		case 0x00:  FSTS(opcode); break;
		case 0x01:  FLDS(opcode); break;
		case 0x02:  FLOAT(opcode); break;
		case 0x03:  FTRC(opcode); break;
		case 0x04:  FNEG(opcode); break;
		case 0x05:  FABS(opcode); break;
		case 0x06:  FSQRT(opcode); break;
		case 0x07:  FSRRA(opcode); break;
		case 0x08:  FLDI0(opcode); break;
		case 0x09:  FLDI1(opcode); break;
		case 0x0a:  FCNVSD(opcode); break;
		case 0x0b:  FCNVDS(opcode); break;
		case 0x0c:  dbreak(opcode); break;
		case 0x0d:  dbreak(opcode); break;
		case 0x0e:  FIPR(opcode); break;
		case 0x0f:  op1111_0xf13(opcode); break;
	}
}


/*****************************************************************************
 *  MAME CPU INTERFACE
 *****************************************************************************/

static void sh34_device_reset()
{
	m_ppc = 0;
	m_spc = 0;
	m_pr = 0;
	m_sr = 0;
	m_ssr = 0;
	m_gbr = 0;
	m_vbr = 0;
	m_mach = 0;
	m_macl = 0;
	memset(m_r, 0, sizeof(m_r));
	memset(m_rbnk, 0, sizeof(m_rbnk));
	m_sgr = 0;
	memset(m_fr, 0, sizeof(m_fr));
	memset(m_xf, 0, sizeof(m_xf));
	m_ea = 0;
	m_delay = 0;
	m_cpu_off = 0;
	m_pending_irq = 0;
	m_test_irq = 0;
	memset(m_exception_priority, 0, sizeof(m_exception_priority));
	memset(m_exception_requesting, 0, sizeof(m_exception_requesting));
	memset(m_m, 0, sizeof(m_m));
	memset(m_sh3internal_upper, 0, sizeof(m_sh3internal_upper));
	memset(m_sh3internal_lower, 0, sizeof(m_sh3internal_lower));
	memset(m_irq_line_state, 0, sizeof(m_irq_line_state));
	m_SH4_TSTR = 0;
	m_SH4_TCNT0 = 0;
	m_SH4_TCNT1 = 0;
	m_SH4_TCNT2 = 0;
	m_SH4_TCR0 = 0;
	m_SH4_TCR1 = 0;
	m_SH4_TCR2 = 0;
	m_SH4_TCOR0 = 0;
	m_SH4_TCOR1 = 0;
	m_SH4_TCOR2 = 0;
	m_SH4_TOCR = 0;
	m_SH4_TCPR2 = 0;
	m_SH4_IPRA = 0;
	m_SH4_IPRC = 0;
	m_SH4_SAR0 = 0;
	m_SH4_SAR1 = 0;
	m_SH4_SAR2 = 0;
	m_SH4_SAR3 = 0;
	m_SH4_DAR0 = 0;
	m_SH4_DAR1 = 0;
	m_SH4_DAR2 = 0;
	m_SH4_DAR3 = 0;
	m_SH4_CHCR0 = 0;
	m_SH4_CHCR1 = 0;
	m_SH4_CHCR2 = 0;
	m_SH4_CHCR3 = 0;
	m_SH4_DMATCR0 = 0;
	m_SH4_DMATCR1 = 0;
	m_SH4_DMATCR2 = 0;
	m_SH4_DMATCR3 = 0;
	m_SH4_DMAOR = 0;
	m_nmi_line_state = 0;
	m_frt_input = 0;
	m_internal_irq_vector = 0;
	m_refresh_timer_base = 0;
	memset(m_dma_timer_active, 0, sizeof(m_dma_timer_active));
	memset(m_dma_source, 0, sizeof(m_dma_source));
	memset(m_dma_destination, 0, sizeof(m_dma_destination));
	memset(m_dma_count, 0, sizeof(m_dma_count));
	memset(m_dma_wordsize, 0, sizeof(m_dma_wordsize));
	memset(m_dma_source_increment, 0, sizeof(m_dma_source_increment));
	memset(m_dma_destination_increment, 0, sizeof(m_dma_destination_increment));
	memset(m_dma_mode, 0, sizeof(m_dma_mode));
	m_ioport16_pullup = 0;
	m_ioport16_direction = 0;
	m_ioport4_pullup = 0;
	m_ioport4_direction = 0;

	sh4_default_exception_priorities();

	//m_rtc_timer->adjust(attotime::from_hz(128)); sh4 only.

	m_pc = 0xa0000000;
	m_r[15] = RL_nt(4);
	m_sr = 0x700000f0;
	m_fpscr = 0x00040001;
	m_fpu_sz = (m_fpscr & SZ) ? 1 : 0;
	m_fpu_pr = (m_fpscr & PR) ? 1 : 0;
	m_fpul = 0;
	m_dbr = 0;

	m_internal_irq_level = -1;
	m_irln = 15;
	m_sleep_mode = 0;

	m_sh4_mmu_enabled = 0;

	m_sh4_icount = 0;
	sh3_total_cycles = 0;
	sh3_end_run = 0;

	memset(AreaWS1, 0, sizeof(AreaWS1));
	memset(AreaWS2, 0, sizeof(AreaWS2));
	area_cur = 0;
	area_last = 0;
	area_write = 0;
}

/*-------------------------------------------------
    sh3_reset - reset the processor
-------------------------------------------------*/

void Sh3Reset()
{
	Sh3CacheFlush(); // the driver may have rewritten ram behind our back

	sh34_device_reset();
	sh7709s_reset();
	sh7709s_power_on_registers();

	m_SH4_TCOR0 = 0xffffffff;
	m_SH4_TCNT0 = 0xffffffff;
	m_SH4_TCOR1 = 0xffffffff;
	m_SH4_TCNT1 = 0xffffffff;
	m_SH4_TCOR2 = 0xffffffff;
	m_SH4_TCNT2 = 0xffffffff;

	m_timer[0].reset();
	m_timer[1].reset();
	m_timer[2].reset();

	m_dma_timer[0].reset();
	m_dma_timer[1].reset();
	m_dma_timer[2].reset();
	m_dma_timer[3].reset();

	cave_blitter_delay.reset();
}

#if 0
// no sh4 -dink
void sh4_base_device::device_reset()
{
	device_reset();

	m_m[RCR2] = 0x09;
	m_SH4_TCOR0 = 0xffffffff;
	m_SH4_TCNT0 = 0xffffffff;
	m_SH4_TCOR1 = 0xffffffff;
	m_SH4_TCNT1 = 0xffffffff;
	m_SH4_TCOR2 = 0xffffffff;
	m_SH4_TCNT2 = 0xffffffff;
}
#endif

static inline void execute_one_0000(const UINT16 opcode)
{
	switch(opcode & 0xff)
	{
		// 0x00
		case 0x00:  NOP(opcode); break;
		case 0x10:  NOP(opcode); break;
		case 0x20:  NOP(opcode); break;
		case 0x30:  NOP(opcode); break;
		case 0x40:  NOP(opcode); break;
		case 0x50:  NOP(opcode); break;
		case 0x60:  NOP(opcode); break;
		case 0x70:  NOP(opcode); break;
		case 0x80:  NOP(opcode); break;
		case 0x90:  NOP(opcode); break;
		case 0xa0:  NOP(opcode); break;
		case 0xb0:  NOP(opcode); break;
		case 0xc0:  NOP(opcode); break;
		case 0xd0:  NOP(opcode); break;
		case 0xe0:  NOP(opcode); break;
		case 0xf0:  NOP(opcode); break;
		// 0x10
		case 0x01:  NOP(opcode); break;
		case 0x11:  NOP(opcode); break;
		case 0x21:  NOP(opcode); break;
		case 0x31:  NOP(opcode); break;
		case 0x41:  NOP(opcode); break;
		case 0x51:  NOP(opcode); break;
		case 0x61:  NOP(opcode); break;
		case 0x71:  NOP(opcode); break;
		case 0x81:  NOP(opcode); break;
		case 0x91:  NOP(opcode); break;
		case 0xa1:  NOP(opcode); break;
		case 0xb1:  NOP(opcode); break;
		case 0xc1:  NOP(opcode); break;
		case 0xd1:  NOP(opcode); break;
		case 0xe1:  NOP(opcode); break;
		case 0xf1:  NOP(opcode); break;
		// 0x20
		case 0x02:  STCSR(opcode); break;
		case 0x12:  STCGBR(opcode); break;
		case 0x22:  STCVBR(opcode); break;
		case 0x32:  STCSSR(opcode); break;
		case 0x42:  STCSPC(opcode); break;
		case 0x52:  NOP(opcode); break;
		case 0x62:  NOP(opcode); break;
		case 0x72:  NOP(opcode); break;
		case 0x82:  STCRBANK(opcode); break;
		case 0x92:  STCRBANK(opcode); break;
		case 0xa2:  STCRBANK(opcode); break;
		case 0xb2:  STCRBANK(opcode); break;
		case 0xc2:  STCRBANK(opcode); break;
		case 0xd2:  STCRBANK(opcode); break;
		case 0xe2:  STCRBANK(opcode); break;
		case 0xf2:  STCRBANK(opcode); break;
		// 0x30
		case 0x03:  BSRF(opcode); break;
		case 0x13:  NOP(opcode); break;
		case 0x23:  BRAF(opcode); break;
		case 0x33:  NOP(opcode); break;
		case 0x43:  NOP(opcode); break;
		case 0x53:  NOP(opcode); break;
		case 0x63:  NOP(opcode); break;
		case 0x73:  NOP(opcode); break;
		case 0x83:  PREFM(opcode); break;
		case 0x93:  TODO(opcode); break;
		case 0xa3:  TODO(opcode); break;
		case 0xb3:  TODO(opcode); break;
		case 0xc3:  MOVCAL(opcode); break;
		case 0xd3:  NOP(opcode); break;
		case 0xe3:  NOP(opcode); break;
		case 0xf3:  NOP(opcode); break;
		// 0x40
		case 0x04:  MOVBS0(opcode); break;
		case 0x14:  MOVBS0(opcode); break;
		case 0x24:  MOVBS0(opcode); break;
		case 0x34:  MOVBS0(opcode); break;
		case 0x44:  MOVBS0(opcode); break;
		case 0x54:  MOVBS0(opcode); break;
		case 0x64:  MOVBS0(opcode); break;
		case 0x74:  MOVBS0(opcode); break;
		case 0x84:  MOVBS0(opcode); break;
		case 0x94:  MOVBS0(opcode); break;
		case 0xa4:  MOVBS0(opcode); break;
		case 0xb4:  MOVBS0(opcode); break;
		case 0xc4:  MOVBS0(opcode); break;
		case 0xd4:  MOVBS0(opcode); break;
		case 0xe4:  MOVBS0(opcode); break;
		case 0xf4:  MOVBS0(opcode); break;
		// 0x50
		case 0x05:  MOVWS0(opcode); break;
		case 0x15:  MOVWS0(opcode); break;
		case 0x25:  MOVWS0(opcode); break;
		case 0x35:  MOVWS0(opcode); break;
		case 0x45:  MOVWS0(opcode); break;
		case 0x55:  MOVWS0(opcode); break;
		case 0x65:  MOVWS0(opcode); break;
		case 0x75:  MOVWS0(opcode); break;
		case 0x85:  MOVWS0(opcode); break;
		case 0x95:  MOVWS0(opcode); break;
		case 0xa5:  MOVWS0(opcode); break;
		case 0xb5:  MOVWS0(opcode); break;
		case 0xc5:  MOVWS0(opcode); break;
		case 0xd5:  MOVWS0(opcode); break;
		case 0xe5:  MOVWS0(opcode); break;
		case 0xf5:  MOVWS0(opcode); break;
		// 0x60
		case 0x06:  MOVLS0(opcode); break;
		case 0x16:  MOVLS0(opcode); break;
		case 0x26:  MOVLS0(opcode); break;
		case 0x36:  MOVLS0(opcode); break;
		case 0x46:  MOVLS0(opcode); break;
		case 0x56:  MOVLS0(opcode); break;
		case 0x66:  MOVLS0(opcode); break;
		case 0x76:  MOVLS0(opcode); break;
		case 0x86:  MOVLS0(opcode); break;
		case 0x96:  MOVLS0(opcode); break;
		case 0xa6:  MOVLS0(opcode); break;
		case 0xb6:  MOVLS0(opcode); break;
		case 0xc6:  MOVLS0(opcode); break;
		case 0xd6:  MOVLS0(opcode); break;
		case 0xe6:  MOVLS0(opcode); break;
		case 0xf6:  MOVLS0(opcode); break;
		// 0x70
		case 0x07:  MULL(opcode); break;
		case 0x17:  MULL(opcode); break;
		case 0x27:  MULL(opcode); break;
		case 0x37:  MULL(opcode); break;
		case 0x47:  MULL(opcode); break;
		case 0x57:  MULL(opcode); break;
		case 0x67:  MULL(opcode); break;
		case 0x77:  MULL(opcode); break;
		case 0x87:  MULL(opcode); break;
		case 0x97:  MULL(opcode); break;
		case 0xa7:  MULL(opcode); break;
		case 0xb7:  MULL(opcode); break;
		case 0xc7:  MULL(opcode); break;
		case 0xd7:  MULL(opcode); break;
		case 0xe7:  MULL(opcode); break;
		case 0xf7:  MULL(opcode); break;
		// 0x80
		case 0x08:  CLRT(opcode); break;
		case 0x18:  SETT(opcode); break;
		case 0x28:  CLRMAC(opcode); break;
		case 0x38:  TODO(opcode); break;
		case 0x48:  CLRS(opcode); break;
		case 0x58:  SETS(opcode); break;
		case 0x68:  NOP(opcode); break;
		case 0x78:  NOP(opcode); break;
		case 0x88:  CLRT(opcode); break;
		case 0x98:  SETT(opcode); break;
		case 0xa8:  CLRMAC(opcode); break;
		case 0xb8:  TODO(opcode); break;
		case 0xc8:  CLRS(opcode); break;
		case 0xd8:  SETS(opcode); break;
		case 0xe8:  NOP(opcode); break;
		case 0xf8:  NOP(opcode); break;
		// 0x90
		case 0x09:  NOP(opcode); break;
		case 0x19:  DIV0U(opcode); break;
		case 0x29:  MOVT(opcode); break;
		case 0x39:  NOP(opcode); break;
		case 0x49:  NOP(opcode); break;
		case 0x59:  DIV0U(opcode); break;
		case 0x69:  MOVT(opcode); break;
		case 0x79:  NOP(opcode); break;
		case 0x89:  NOP(opcode); break;
		case 0x99:  DIV0U(opcode); break;
		case 0xa9:  MOVT(opcode); break;
		case 0xb9:  NOP(opcode); break;
		case 0xc9:  NOP(opcode); break;
		case 0xd9:  DIV0U(opcode); break;
		case 0xe9:  MOVT(opcode); break;
		case 0xf9:  NOP(opcode); break;
		// 0xa0
		case 0x0a:  STSMACH(opcode); break;
		case 0x1a:  STSMACL(opcode); break;
		case 0x2a:  STSPR(opcode); break;
		case 0x3a:  STCSGR(opcode); break;
		case 0x4a:  NOP(opcode); break;
		case 0x5a:  STSFPUL(opcode); break;
		case 0x6a:  STSFPSCR(opcode); break;
		case 0x7a:  STCDBR(opcode); break;
		case 0x8a:  STSMACH(opcode); break;
		case 0x9a:  STSMACL(opcode); break;
		case 0xaa:  STSPR(opcode); break;
		case 0xba:  STCSGR(opcode); break;
		case 0xca:  NOP(opcode); break;
		case 0xda:  STSFPUL(opcode); break;
		case 0xea:  STSFPSCR(opcode); break;
		case 0xfa:  STCDBR(opcode); break;
		// 0xb0
		case 0x0b:  RTS(opcode); break;
		case 0x1b:  SLEEP(opcode); break;
		case 0x2b:  RTE(opcode); break;
		case 0x3b:  NOP(opcode); break;
		case 0x4b:  RTS(opcode); break;
		case 0x5b:  SLEEP(opcode); break;
		case 0x6b:  RTE(opcode); break;
		case 0x7b:  NOP(opcode); break;
		case 0x8b:  RTS(opcode); break;
		case 0x9b:  SLEEP(opcode); break;
		case 0xab:  RTE(opcode); break;
		case 0xbb:  NOP(opcode); break;
		case 0xcb:  RTS(opcode); break;
		case 0xdb:  SLEEP(opcode); break;
		case 0xeb:  RTE(opcode); break;
		case 0xfb:  NOP(opcode); break;
		// 0xc0
		case 0x0c:  MOVBL0(opcode); break;
		case 0x1c:  MOVBL0(opcode); break;
		case 0x2c:  MOVBL0(opcode); break;
		case 0x3c:  MOVBL0(opcode); break;
		case 0x4c:  MOVBL0(opcode); break;
		case 0x5c:  MOVBL0(opcode); break;
		case 0x6c:  MOVBL0(opcode); break;
		case 0x7c:  MOVBL0(opcode); break;
		case 0x8c:  MOVBL0(opcode); break;
		case 0x9c:  MOVBL0(opcode); break;
		case 0xac:  MOVBL0(opcode); break;
		case 0xbc:  MOVBL0(opcode); break;
		case 0xcc:  MOVBL0(opcode); break;
		case 0xdc:  MOVBL0(opcode); break;
		case 0xec:  MOVBL0(opcode); break;
		case 0xfc:  MOVBL0(opcode); break;
		// 0xd0
		case 0x0d:  MOVWL0(opcode); break;
		case 0x1d:  MOVWL0(opcode); break;
		case 0x2d:  MOVWL0(opcode); break;
		case 0x3d:  MOVWL0(opcode); break;
		case 0x4d:  MOVWL0(opcode); break;
		case 0x5d:  MOVWL0(opcode); break;
		case 0x6d:  MOVWL0(opcode); break;
		case 0x7d:  MOVWL0(opcode); break;
		case 0x8d:  MOVWL0(opcode); break;
		case 0x9d:  MOVWL0(opcode); break;
		case 0xad:  MOVWL0(opcode); break;
		case 0xbd:  MOVWL0(opcode); break;
		case 0xcd:  MOVWL0(opcode); break;
		case 0xdd:  MOVWL0(opcode); break;
		case 0xed:  MOVWL0(opcode); break;
		case 0xfd:  MOVWL0(opcode); break;
		// 0xe0
		case 0x0e:  MOVLL0(opcode); break;
		case 0x1e:  MOVLL0(opcode); break;
		case 0x2e:  MOVLL0(opcode); break;
		case 0x3e:  MOVLL0(opcode); break;
		case 0x4e:  MOVLL0(opcode); break;
		case 0x5e:  MOVLL0(opcode); break;
		case 0x6e:  MOVLL0(opcode); break;
		case 0x7e:  MOVLL0(opcode); break;
		case 0x8e:  MOVLL0(opcode); break;
		case 0x9e:  MOVLL0(opcode); break;
		case 0xae:  MOVLL0(opcode); break;
		case 0xbe:  MOVLL0(opcode); break;
		case 0xce:  MOVLL0(opcode); break;
		case 0xde:  MOVLL0(opcode); break;
		case 0xee:  MOVLL0(opcode); break;
		case 0xfe:  MOVLL0(opcode); break;
		// 0xf0
		case 0x0f:  MAC_L(opcode); break;
		case 0x1f:  MAC_L(opcode); break;
		case 0x2f:  MAC_L(opcode); break;
		case 0x3f:  MAC_L(opcode); break;
		case 0x4f:  MAC_L(opcode); break;
		case 0x5f:  MAC_L(opcode); break;
		case 0x6f:  MAC_L(opcode); break;
		case 0x7f:  MAC_L(opcode); break;
		case 0x8f:  MAC_L(opcode); break;
		case 0x9f:  MAC_L(opcode); break;
		case 0xaf:  MAC_L(opcode); break;
		case 0xbf:  MAC_L(opcode); break;
		case 0xcf:  MAC_L(opcode); break;
		case 0xdf:  MAC_L(opcode); break;
		case 0xef:  MAC_L(opcode); break;
		case 0xff:  MAC_L(opcode); break;
	}
}

static inline void execute_one_4000(const UINT16 opcode)
{
	switch(opcode & 0xff)
	{
		// 0x00
		case 0x00:  SHLL(opcode); break;
		case 0x10:  DT(opcode); break;
		case 0x20:  SHAL(opcode); break;
		case 0x30:  NOP(opcode); break;
		case 0x40:  SHLL(opcode); break;
		case 0x50:  DT(opcode); break;
		case 0x60:  SHAL(opcode); break;
		case 0x70:  NOP(opcode); break;
		case 0x80:  SHLL(opcode); break;
		case 0x90:  DT(opcode); break;
		case 0xa0:  SHAL(opcode); break;
		case 0xb0:  NOP(opcode); break;
		case 0xc0:  SHLL(opcode); break;
		case 0xd0:  DT(opcode); break;
		case 0xe0:  SHAL(opcode); break;
		case 0xf0:  NOP(opcode); break;
		// 0x10
		case 0x01:  SHLR(opcode); break;
		case 0x11:  CMPPZ(opcode); break;
		case 0x21:  SHAR(opcode); break;
		case 0x31:  NOP(opcode); break;
		case 0x41:  SHLR(opcode); break;
		case 0x51:  CMPPZ(opcode); break;
		case 0x61:  SHAR(opcode); break;
		case 0x71:  NOP(opcode); break;
		case 0x81:  SHLR(opcode); break;
		case 0x91:  CMPPZ(opcode); break;
		case 0xa1:  SHAR(opcode); break;
		case 0xb1:  NOP(opcode); break;
		case 0xc1:  SHLR(opcode); break;
		case 0xd1:  CMPPZ(opcode); break;
		case 0xe1:  SHAR(opcode); break;
		case 0xf1:  NOP(opcode); break;
		// 0x20
		case 0x02:  STSMMACH(opcode); break;
		case 0x12:  STSMMACL(opcode); break;
		case 0x22:  STSMPR(opcode); break;
		case 0x32:  STCMSGR(opcode); break;
		case 0x42:  NOP(opcode); break;
		case 0x52:  STSMFPUL(opcode); break;
		case 0x62:  STSMFPSCR(opcode); break;
		case 0x72:  NOP(opcode); break;
		case 0x82:  NOP(opcode); break;
		case 0x92:  NOP(opcode); break;
		case 0xa2:  NOP(opcode); break;
		case 0xb2:  NOP(opcode); break;
		case 0xc2:  NOP(opcode); break;
		case 0xd2:  NOP(opcode); break;
		case 0xe2:  NOP(opcode); break;
		case 0xf2:  STCMDBR(opcode); break;
		// 0x30
		case 0x03:  STCMSR(opcode); break;
		case 0x13:  STCMGBR(opcode); break;
		case 0x23:  STCMVBR(opcode); break;
		case 0x33:  STCMSSR(opcode); break;
		case 0x43:  STCMSPC(opcode); break;
		case 0x53:  NOP(opcode); break;
		case 0x63:  NOP(opcode); break;
		case 0x73:  NOP(opcode); break;
		case 0x83:  STCMRBANK(opcode); break;
		case 0x93:  STCMRBANK(opcode); break;
		case 0xa3:  STCMRBANK(opcode); break;
		case 0xb3:  STCMRBANK(opcode); break;
		case 0xc3:  STCMRBANK(opcode); break;
		case 0xd3:  STCMRBANK(opcode); break;
		case 0xe3:  STCMRBANK(opcode); break;
		case 0xf3:  STCMRBANK(opcode); break;
		// 0x40
		case 0x04:  ROTL(opcode); break;
		case 0x14:  NOP(opcode); break;
		case 0x24:  ROTCL(opcode); break;
		case 0x34:  NOP(opcode); break;
		case 0x44:  ROTL(opcode); break;
		case 0x54:  NOP(opcode); break;
		case 0x64:  ROTCL(opcode); break;
		case 0x74:  NOP(opcode); break;
		case 0x84:  ROTL(opcode); break;
		case 0x94:  NOP(opcode); break;
		case 0xa4:  ROTCL(opcode); break;
		case 0xb4:  NOP(opcode); break;
		case 0xc4:  ROTL(opcode); break;
		case 0xd4:  NOP(opcode); break;
		case 0xe4:  ROTCL(opcode); break;
		case 0xf4:  NOP(opcode); break;
		// 0x50
		case 0x05:  ROTR(opcode); break;
		case 0x15:  CMPPL(opcode); break;
		case 0x25:  ROTCR(opcode); break;
		case 0x35:  NOP(opcode); break;
		case 0x45:  ROTR(opcode); break;
		case 0x55:  CMPPL(opcode); break;
		case 0x65:  ROTCR(opcode); break;
		case 0x75:  NOP(opcode); break;
		case 0x85:  ROTR(opcode); break;
		case 0x95:  CMPPL(opcode); break;
		case 0xa5:  ROTCR(opcode); break;
		case 0xb5:  NOP(opcode); break;
		case 0xc5:  ROTR(opcode); break;
		case 0xd5:  CMPPL(opcode); break;
		case 0xe5:  ROTCR(opcode); break;
		case 0xf5:  NOP(opcode); break;
		// 0x60
		case 0x06:  LDSMMACH(opcode); break;
		case 0x16:  LDSMMACL(opcode); break;
		case 0x26:  LDSMPR(opcode); break;
		case 0x36:  NOP(opcode); break;
		case 0x46:  NOP(opcode); break;
		case 0x56:  LDSMFPUL(opcode); break;
		case 0x66:  LDSMFPSCR(opcode); break;
		case 0x76:  NOP(opcode); break;
		case 0x86:  NOP(opcode); break;
		case 0x96:  NOP(opcode); break;
		case 0xa6:  NOP(opcode); break;
		case 0xb6:  NOP(opcode); break;
		case 0xc6:  NOP(opcode); break;
		case 0xd6:  NOP(opcode); break;
		case 0xe6:  NOP(opcode); break;
		case 0xf6:  LDCMDBR(opcode); break;
		// 0x70
		case 0x07:  LDCMSR(opcode); break;
		case 0x17:  LDCMGBR(opcode); break;
		case 0x27:  LDCMVBR(opcode); break;
		case 0x37:  LDCMSSR(opcode); break;
		case 0x47:  LDCMSPC(opcode); break;
		case 0x57:  NOP(opcode); break;
		case 0x67:  NOP(opcode); break;
		case 0x77:  NOP(opcode); break;
		case 0x87:  LDCMRBANK(opcode); break;
		case 0x97:  LDCMRBANK(opcode); break;
		case 0xa7:  LDCMRBANK(opcode); break;
		case 0xb7:  LDCMRBANK(opcode); break;
		case 0xc7:  LDCMRBANK(opcode); break;
		case 0xd7:  LDCMRBANK(opcode); break;
		case 0xe7:  LDCMRBANK(opcode); break;
		case 0xf7:  LDCMRBANK(opcode); break;
		// 0x80
		case 0x08:  SHLL2(opcode); break;
		case 0x18:  SHLL8(opcode); break;
		case 0x28:  SHLL16(opcode); break;
		case 0x38:  NOP(opcode); break;
		case 0x48:  SHLL2(opcode); break;
		case 0x58:  SHLL8(opcode); break;
		case 0x68:  SHLL16(opcode); break;
		case 0x78:  NOP(opcode); break;
		case 0x88:  SHLL2(opcode); break;
		case 0x98:  SHLL8(opcode); break;
		case 0xa8:  SHLL16(opcode); break;
		case 0xb8:  NOP(opcode); break;
		case 0xc8:  SHLL2(opcode); break;
		case 0xd8:  SHLL8(opcode); break;
		case 0xe8:  SHLL16(opcode); break;
		case 0xf8:  NOP(opcode); break;
		// 0x90
		case 0x09:  SHLR2(opcode); break;
		case 0x19:  SHLR8(opcode); break;
		case 0x29:  SHLR16(opcode); break;
		case 0x39:  NOP(opcode); break;
		case 0x49:  SHLR2(opcode); break;
		case 0x59:  SHLR8(opcode); break;
		case 0x69:  SHLR16(opcode); break;
		case 0x79:  NOP(opcode); break;
		case 0x89:  SHLR2(opcode); break;
		case 0x99:  SHLR8(opcode); break;
		case 0xa9:  SHLR16(opcode); break;
		case 0xb9:  NOP(opcode); break;
		case 0xc9:  SHLR2(opcode); break;
		case 0xd9:  SHLR8(opcode); break;
		case 0xe9:  SHLR16(opcode); break;
		case 0xf9:  NOP(opcode); break;
		// 0xa0
		case 0x0a:  LDSMACH(opcode); break;
		case 0x1a:  LDSMACL(opcode); break;
		case 0x2a:  LDSPR(opcode); break;
		case 0x3a:  NOP(opcode); break;
		case 0x4a:  NOP(opcode); break;
		case 0x5a:  LDSFPUL(opcode); break;
		case 0x6a:  LDSFPSCR(opcode); break;
		case 0x7a:  NOP(opcode); break;
		case 0x8a:  NOP(opcode); break;
		case 0x9a:  NOP(opcode); break;
		case 0xaa:  NOP(opcode); break;
		case 0xba:  NOP(opcode); break;
		case 0xca:  NOP(opcode); break;
		case 0xda:  NOP(opcode); break;
		case 0xea:  NOP(opcode); break;
		case 0xfa:  LDCDBR(opcode); break;
		// 0xb0
		case 0x0b:  JSR(opcode); break;
		case 0x1b:  TAS(opcode); break;
		case 0x2b:  JMP(opcode); break;
		case 0x3b:  NOP(opcode); break;
		case 0x4b:  JSR(opcode); break;
		case 0x5b:  TAS(opcode); break;
		case 0x6b:  JMP(opcode); break;
		case 0x7b:  NOP(opcode); break;
		case 0x8b:  JSR(opcode); break;
		case 0x9b:  TAS(opcode); break;
		case 0xab:  JMP(opcode); break;
		case 0xbb:  NOP(opcode); break;
		case 0xcb:  JSR(opcode); break;
		case 0xdb:  TAS(opcode); break;
		case 0xeb:  JMP(opcode); break;
		case 0xfb:  NOP(opcode); break;
		// 0xc0
		case 0x0c:  SHAD(opcode); break;
		case 0x1c:  SHAD(opcode); break;
		case 0x2c:  SHAD(opcode); break;
		case 0x3c:  SHAD(opcode); break;
		case 0x4c:  SHAD(opcode); break;
		case 0x5c:  SHAD(opcode); break;
		case 0x6c:  SHAD(opcode); break;
		case 0x7c:  SHAD(opcode); break;
		case 0x8c:  SHAD(opcode); break;
		case 0x9c:  SHAD(opcode); break;
		case 0xac:  SHAD(opcode); break;
		case 0xbc:  SHAD(opcode); break;
		case 0xcc:  SHAD(opcode); break;
		case 0xdc:  SHAD(opcode); break;
		case 0xec:  SHAD(opcode); break;
		case 0xfc:  SHAD(opcode); break;
		// 0xd0
		case 0x0d:  SHLD(opcode); break;
		case 0x1d:  SHLD(opcode); break;
		case 0x2d:  SHLD(opcode); break;
		case 0x3d:  SHLD(opcode); break;
		case 0x4d:  SHLD(opcode); break;
		case 0x5d:  SHLD(opcode); break;
		case 0x6d:  SHLD(opcode); break;
		case 0x7d:  SHLD(opcode); break;
		case 0x8d:  SHLD(opcode); break;
		case 0x9d:  SHLD(opcode); break;
		case 0xad:  SHLD(opcode); break;
		case 0xbd:  SHLD(opcode); break;
		case 0xcd:  SHLD(opcode); break;
		case 0xdd:  SHLD(opcode); break;
		case 0xed:  SHLD(opcode); break;
		case 0xfd:  SHLD(opcode); break;
		// 0xe0
		case 0x0e:  LDCSR(opcode); break;
		case 0x1e:  LDCGBR(opcode); break;
		case 0x2e:  LDCVBR(opcode); break;
		case 0x3e:  LDCSSR(opcode); break;
		case 0x4e:  LDCSPC(opcode); break;
		case 0x5e:  NOP(opcode); break;
		case 0x6e:  NOP(opcode); break;
		case 0x7e:  NOP(opcode); break;
		case 0x8e:  LDCRBANK(opcode); break;
		case 0x9e:  LDCRBANK(opcode); break;
		case 0xae:  LDCRBANK(opcode); break;
		case 0xbe:  LDCRBANK(opcode); break;
		case 0xce:  LDCRBANK(opcode); break;
		case 0xde:  LDCRBANK(opcode); break;
		case 0xee:  LDCRBANK(opcode); break;
		case 0xfe:  LDCRBANK(opcode); break;
		// 0xf0
		case 0x0f:  MAC_W(opcode); break;
		case 0x1f:  MAC_W(opcode); break;
		case 0x2f:  MAC_W(opcode); break;
		case 0x3f:  MAC_W(opcode); break;
		case 0x4f:  MAC_W(opcode); break;
		case 0x5f:  MAC_W(opcode); break;
		case 0x6f:  MAC_W(opcode); break;
		case 0x7f:  MAC_W(opcode); break;
		case 0x8f:  MAC_W(opcode); break;
		case 0x9f:  MAC_W(opcode); break;
		case 0xaf:  MAC_W(opcode); break;
		case 0xbf:  MAC_W(opcode); break;
		case 0xcf:  MAC_W(opcode); break;
		case 0xdf:  MAC_W(opcode); break;
		case 0xef:  MAC_W(opcode); break;
		case 0xff:  MAC_W(opcode); break;
	}
}


static inline void execute_one(const UINT16 opcode)
{
	switch(opcode & 0xf000)
	{
		case 0x0000:
			execute_one_0000(opcode);
			break;

		case 0x1000:
			MOVLS4(opcode);
			break;

		case 0x2000:
			switch(opcode & 0x0f)
			{
				case 0x00:  MOVBS(opcode); break;
				case 0x01:  MOVWS(opcode); break;
				case 0x02:  MOVLS(opcode); break;
				case 0x03:  NOP(opcode); break;
				case 0x04:  MOVBM(opcode); break;
				case 0x05:  MOVWM(opcode); break;
				case 0x06:  MOVLM(opcode); break;
				case 0x07:  DIV0S(opcode); break;
				case 0x08:  TST(opcode); break;
				case 0x09:  AND(opcode); break;
				case 0x0a:  XOR(opcode); break;
				case 0x0b:  OR(opcode); break;
				case 0x0c:  CMPSTR(opcode); break;
				case 0x0d:  XTRCT(opcode); break;
				case 0x0e:  MULU(opcode); break;
				case 0x0f:  MULS(opcode); break;
			}
			break;

		case 0x3000:
			switch(opcode & 0x0f)
			{
				case 0x00:  CMPEQ(opcode); break;
				case 0x01:  NOP(opcode); break;
				case 0x02:  CMPHS(opcode); break;
				case 0x03:  CMPGE(opcode); break;
				case 0x04:  DIV1(opcode); break;
				case 0x05:  DMULU(opcode); break;
				case 0x06:  CMPHI(opcode); break;
				case 0x07:  CMPGT(opcode); break;
				case 0x08:  SUB(opcode); break;
				case 0x09:  NOP(opcode); break;
				case 0x0a:  SUBC(opcode); break;
				case 0x0b:  SUBV(opcode); break;
				case 0x0c:  ADD(opcode); break;
				case 0x0d:  DMULS(opcode); break;
				case 0x0e:  ADDC(opcode); break;
				case 0x0f:  ADDV(opcode); break;
			}
			break;

		case 0x4000:
			execute_one_4000(opcode);
			break;

		case 0x5000:
			MOVLL4(opcode);
			break;

		case 0x6000:
			switch(opcode & 0x0f)
			{
				case 0x00:  MOVBL(opcode); break;
				case 0x01:  MOVWL(opcode); break;
				case 0x02:  MOVLL(opcode); break;
				case 0x03:  MOV(opcode); break;
				case 0x04:  MOVBP(opcode); break;
				case 0x05:  MOVWP(opcode); break;
				case 0x06:  MOVLP(opcode); break;
				case 0x07:  NOT(opcode); break;
				case 0x08:  SWAPB(opcode); break;
				case 0x09:  SWAPW(opcode); break;
				case 0x0a:  NEGC(opcode); break;
				case 0x0b:  NEG(opcode); break;
				case 0x0c:  EXTUB(opcode); break;
				case 0x0d:  EXTUW(opcode); break;
				case 0x0e:  EXTSB(opcode); break;
				case 0x0f:  EXTSW(opcode); break;
			}
			break;

		case 0x7000:
			ADDI(opcode);
			break;

		case 0x8000:
			switch((opcode >> 8) & 0x0f)
			{
				case 0x00:  MOVBS4(opcode); break;
				case 0x01:  MOVWS4(opcode); break;
				case 0x02:  NOP(opcode); break;
				case 0x03:  NOP(opcode); break;
				case 0x04:  MOVBL4(opcode); break;
				case 0x05:  MOVWL4(opcode); break;
				case 0x06:  NOP(opcode); break;
				case 0x07:  NOP(opcode); break;
				case 0x08:  CMPIM(opcode); break;
				case 0x09:  BT(opcode); break;
				case 0x0a:  NOP(opcode); break;
				case 0x0b:  BF(opcode); break;
				case 0x0c:  NOP(opcode); break;
				case 0x0d:  BTS(opcode); break;
				case 0x0e:  NOP(opcode); break;
				case 0x0f:  BFS(opcode); break;
			}
			break;

		case 0x9000:
			MOVWI(opcode);
			break;

		case 0xa000:
			BRA(opcode);
			break;

		case 0xb000:
			BSR(opcode);
			break;

		case 0xc000:
			switch((opcode >> 8) & 0x0f)
			{
				case 0x00:  MOVBSG(opcode); break;
				case 0x01:  MOVWSG(opcode); break;
				case 0x02:  MOVLSG(opcode); break;
				case 0x03:  TRAPA(opcode); break;
				case 0x04:  MOVBLG(opcode); break;
				case 0x05:  MOVWLG(opcode); break;
				case 0x06:  MOVLLG(opcode); break;
				case 0x07:  MOVA(opcode); break;
				case 0x08:  TSTI(opcode); break;
				case 0x09:  ANDI(opcode); break;
				case 0x0a:  XORI(opcode); break;
				case 0x0b:  ORI(opcode); break;
				case 0x0c:  TSTM(opcode); break;
				case 0x0d:  ANDM(opcode); break;
				case 0x0e:  XORM(opcode); break;
				case 0x0f:  ORM(opcode); break;
			}
			break;

		case 0xd000:
			MOVLI(opcode);
			break;

		case 0xe000:
			MOVI(opcode);
			break;

		case 0xf000:
			switch(opcode & 0x0f)
			{
				case 0x00:  FADD(opcode); break;
				case 0x01:  FSUB(opcode); break;
				case 0x02:  FMUL(opcode); break;
				case 0x03:  FDIV(opcode); break;
				case 0x04:  FCMP_EQ(opcode); break;
				case 0x05:  FCMP_GT(opcode); break;
				case 0x06:  FMOVS0FR(opcode); break;
				case 0x07:  FMOVFRS0(opcode); break;
				case 0x08:  FMOVMRFR(opcode); break;
				case 0x09:  FMOVMRIFR(opcode); break;
				case 0x0a:  FMOVFRMR(opcode); break;
				case 0x0b:  FMOVFRMDR(opcode); break;
				case 0x0c:  FMOVFR(opcode); break;
				case 0x0d:  op1111_0x13(opcode); break;
				case 0x0e:  FMAC(opcode); break;
				case 0x0f:  dbreak(opcode); break;
			}
			break;
	}
}

	static inline void sh4_check_pending_irq(/*const char *message*/) // look for highest priority active exception and handle it
	{
		int a,irq,z;

		irq = 0;
		z = -1;
		for (a=0;a <= SH4_INTC_ROVI;a++)
		{
			if (m_exception_requesting[a])
			{
				if ((int)m_exception_priority[a] > z)
				{
					z = m_exception_priority[a];
					irq = a;
				}
			}
		}
		if (z >= 0)
		{
			sh4_exception(/*message, */irq);
		}
	}


// generated from the execute_one() switches: returns the final handler of an opcode

static Sh3OpHandler Sh3Resolve_execute_one_0000(const UINT16 opcode)
{
	switch(opcode & 0xff)
	{
		// 0x00
		case 0x00:  return NOP;
		case 0x10:  return NOP;
		case 0x20:  return NOP;
		case 0x30:  return NOP;
		case 0x40:  return NOP;
		case 0x50:  return NOP;
		case 0x60:  return NOP;
		case 0x70:  return NOP;
		case 0x80:  return NOP;
		case 0x90:  return NOP;
		case 0xa0:  return NOP;
		case 0xb0:  return NOP;
		case 0xc0:  return NOP;
		case 0xd0:  return NOP;
		case 0xe0:  return NOP;
		case 0xf0:  return NOP;
		// 0x10
		case 0x01:  return NOP;
		case 0x11:  return NOP;
		case 0x21:  return NOP;
		case 0x31:  return NOP;
		case 0x41:  return NOP;
		case 0x51:  return NOP;
		case 0x61:  return NOP;
		case 0x71:  return NOP;
		case 0x81:  return NOP;
		case 0x91:  return NOP;
		case 0xa1:  return NOP;
		case 0xb1:  return NOP;
		case 0xc1:  return NOP;
		case 0xd1:  return NOP;
		case 0xe1:  return NOP;
		case 0xf1:  return NOP;
		// 0x20
		case 0x02:  return STCSR;
		case 0x12:  return STCGBR;
		case 0x22:  return STCVBR;
		case 0x32:  return STCSSR;
		case 0x42:  return STCSPC;
		case 0x52:  return NOP;
		case 0x62:  return NOP;
		case 0x72:  return NOP;
		case 0x82:  return STCRBANK;
		case 0x92:  return STCRBANK;
		case 0xa2:  return STCRBANK;
		case 0xb2:  return STCRBANK;
		case 0xc2:  return STCRBANK;
		case 0xd2:  return STCRBANK;
		case 0xe2:  return STCRBANK;
		case 0xf2:  return STCRBANK;
		// 0x30
		case 0x03:  return BSRF;
		case 0x13:  return NOP;
		case 0x23:  return BRAF;
		case 0x33:  return NOP;
		case 0x43:  return NOP;
		case 0x53:  return NOP;
		case 0x63:  return NOP;
		case 0x73:  return NOP;
		case 0x83:  return PREFM;
		case 0x93:  return TODO;
		case 0xa3:  return TODO;
		case 0xb3:  return TODO;
		case 0xc3:  return MOVCAL;
		case 0xd3:  return NOP;
		case 0xe3:  return NOP;
		case 0xf3:  return NOP;
		// 0x40
		case 0x04:  return MOVBS0;
		case 0x14:  return MOVBS0;
		case 0x24:  return MOVBS0;
		case 0x34:  return MOVBS0;
		case 0x44:  return MOVBS0;
		case 0x54:  return MOVBS0;
		case 0x64:  return MOVBS0;
		case 0x74:  return MOVBS0;
		case 0x84:  return MOVBS0;
		case 0x94:  return MOVBS0;
		case 0xa4:  return MOVBS0;
		case 0xb4:  return MOVBS0;
		case 0xc4:  return MOVBS0;
		case 0xd4:  return MOVBS0;
		case 0xe4:  return MOVBS0;
		case 0xf4:  return MOVBS0;
		// 0x50
		case 0x05:  return MOVWS0;
		case 0x15:  return MOVWS0;
		case 0x25:  return MOVWS0;
		case 0x35:  return MOVWS0;
		case 0x45:  return MOVWS0;
		case 0x55:  return MOVWS0;
		case 0x65:  return MOVWS0;
		case 0x75:  return MOVWS0;
		case 0x85:  return MOVWS0;
		case 0x95:  return MOVWS0;
		case 0xa5:  return MOVWS0;
		case 0xb5:  return MOVWS0;
		case 0xc5:  return MOVWS0;
		case 0xd5:  return MOVWS0;
		case 0xe5:  return MOVWS0;
		case 0xf5:  return MOVWS0;
		// 0x60
		case 0x06:  return MOVLS0;
		case 0x16:  return MOVLS0;
		case 0x26:  return MOVLS0;
		case 0x36:  return MOVLS0;
		case 0x46:  return MOVLS0;
		case 0x56:  return MOVLS0;
		case 0x66:  return MOVLS0;
		case 0x76:  return MOVLS0;
		case 0x86:  return MOVLS0;
		case 0x96:  return MOVLS0;
		case 0xa6:  return MOVLS0;
		case 0xb6:  return MOVLS0;
		case 0xc6:  return MOVLS0;
		case 0xd6:  return MOVLS0;
		case 0xe6:  return MOVLS0;
		case 0xf6:  return MOVLS0;
		// 0x70
		case 0x07:  return MULL;
		case 0x17:  return MULL;
		case 0x27:  return MULL;
		case 0x37:  return MULL;
		case 0x47:  return MULL;
		case 0x57:  return MULL;
		case 0x67:  return MULL;
		case 0x77:  return MULL;
		case 0x87:  return MULL;
		case 0x97:  return MULL;
		case 0xa7:  return MULL;
		case 0xb7:  return MULL;
		case 0xc7:  return MULL;
		case 0xd7:  return MULL;
		case 0xe7:  return MULL;
		case 0xf7:  return MULL;
		// 0x80
		case 0x08:  return CLRT;
		case 0x18:  return SETT;
		case 0x28:  return CLRMAC;
		case 0x38:  return TODO;
		case 0x48:  return CLRS;
		case 0x58:  return SETS;
		case 0x68:  return NOP;
		case 0x78:  return NOP;
		case 0x88:  return CLRT;
		case 0x98:  return SETT;
		case 0xa8:  return CLRMAC;
		case 0xb8:  return TODO;
		case 0xc8:  return CLRS;
		case 0xd8:  return SETS;
		case 0xe8:  return NOP;
		case 0xf8:  return NOP;
		// 0x90
		case 0x09:  return NOP;
		case 0x19:  return DIV0U;
		case 0x29:  return MOVT;
		case 0x39:  return NOP;
		case 0x49:  return NOP;
		case 0x59:  return DIV0U;
		case 0x69:  return MOVT;
		case 0x79:  return NOP;
		case 0x89:  return NOP;
		case 0x99:  return DIV0U;
		case 0xa9:  return MOVT;
		case 0xb9:  return NOP;
		case 0xc9:  return NOP;
		case 0xd9:  return DIV0U;
		case 0xe9:  return MOVT;
		case 0xf9:  return NOP;
		// 0xa0
		case 0x0a:  return STSMACH;
		case 0x1a:  return STSMACL;
		case 0x2a:  return STSPR;
		case 0x3a:  return STCSGR;
		case 0x4a:  return NOP;
		case 0x5a:  return STSFPUL;
		case 0x6a:  return STSFPSCR;
		case 0x7a:  return STCDBR;
		case 0x8a:  return STSMACH;
		case 0x9a:  return STSMACL;
		case 0xaa:  return STSPR;
		case 0xba:  return STCSGR;
		case 0xca:  return NOP;
		case 0xda:  return STSFPUL;
		case 0xea:  return STSFPSCR;
		case 0xfa:  return STCDBR;
		// 0xb0
		case 0x0b:  return RTS;
		case 0x1b:  return SLEEP;
		case 0x2b:  return RTE;
		case 0x3b:  return NOP;
		case 0x4b:  return RTS;
		case 0x5b:  return SLEEP;
		case 0x6b:  return RTE;
		case 0x7b:  return NOP;
		case 0x8b:  return RTS;
		case 0x9b:  return SLEEP;
		case 0xab:  return RTE;
		case 0xbb:  return NOP;
		case 0xcb:  return RTS;
		case 0xdb:  return SLEEP;
		case 0xeb:  return RTE;
		case 0xfb:  return NOP;
		// 0xc0
		case 0x0c:  return MOVBL0;
		case 0x1c:  return MOVBL0;
		case 0x2c:  return MOVBL0;
		case 0x3c:  return MOVBL0;
		case 0x4c:  return MOVBL0;
		case 0x5c:  return MOVBL0;
		case 0x6c:  return MOVBL0;
		case 0x7c:  return MOVBL0;
		case 0x8c:  return MOVBL0;
		case 0x9c:  return MOVBL0;
		case 0xac:  return MOVBL0;
		case 0xbc:  return MOVBL0;
		case 0xcc:  return MOVBL0;
		case 0xdc:  return MOVBL0;
		case 0xec:  return MOVBL0;
		case 0xfc:  return MOVBL0;
		// 0xd0
		case 0x0d:  return MOVWL0;
		case 0x1d:  return MOVWL0;
		case 0x2d:  return MOVWL0;
		case 0x3d:  return MOVWL0;
		case 0x4d:  return MOVWL0;
		case 0x5d:  return MOVWL0;
		case 0x6d:  return MOVWL0;
		case 0x7d:  return MOVWL0;
		case 0x8d:  return MOVWL0;
		case 0x9d:  return MOVWL0;
		case 0xad:  return MOVWL0;
		case 0xbd:  return MOVWL0;
		case 0xcd:  return MOVWL0;
		case 0xdd:  return MOVWL0;
		case 0xed:  return MOVWL0;
		case 0xfd:  return MOVWL0;
		// 0xe0
		case 0x0e:  return MOVLL0;
		case 0x1e:  return MOVLL0;
		case 0x2e:  return MOVLL0;
		case 0x3e:  return MOVLL0;
		case 0x4e:  return MOVLL0;
		case 0x5e:  return MOVLL0;
		case 0x6e:  return MOVLL0;
		case 0x7e:  return MOVLL0;
		case 0x8e:  return MOVLL0;
		case 0x9e:  return MOVLL0;
		case 0xae:  return MOVLL0;
		case 0xbe:  return MOVLL0;
		case 0xce:  return MOVLL0;
		case 0xde:  return MOVLL0;
		case 0xee:  return MOVLL0;
		case 0xfe:  return MOVLL0;
		// 0xf0
		case 0x0f:  return MAC_L;
		case 0x1f:  return MAC_L;
		case 0x2f:  return MAC_L;
		case 0x3f:  return MAC_L;
		case 0x4f:  return MAC_L;
		case 0x5f:  return MAC_L;
		case 0x6f:  return MAC_L;
		case 0x7f:  return MAC_L;
		case 0x8f:  return MAC_L;
		case 0x9f:  return MAC_L;
		case 0xaf:  return MAC_L;
		case 0xbf:  return MAC_L;
		case 0xcf:  return MAC_L;
		case 0xdf:  return MAC_L;
		case 0xef:  return MAC_L;
		case 0xff:  return MAC_L;
	}
	return NOP;
}

static Sh3OpHandler Sh3Resolve_execute_one_4000(const UINT16 opcode)
{
	switch(opcode & 0xff)
	{
		// 0x00
		case 0x00:  return SHLL;
		case 0x10:  return DT;
		case 0x20:  return SHAL;
		case 0x30:  return NOP;
		case 0x40:  return SHLL;
		case 0x50:  return DT;
		case 0x60:  return SHAL;
		case 0x70:  return NOP;
		case 0x80:  return SHLL;
		case 0x90:  return DT;
		case 0xa0:  return SHAL;
		case 0xb0:  return NOP;
		case 0xc0:  return SHLL;
		case 0xd0:  return DT;
		case 0xe0:  return SHAL;
		case 0xf0:  return NOP;
		// 0x10
		case 0x01:  return SHLR;
		case 0x11:  return CMPPZ;
		case 0x21:  return SHAR;
		case 0x31:  return NOP;
		case 0x41:  return SHLR;
		case 0x51:  return CMPPZ;
		case 0x61:  return SHAR;
		case 0x71:  return NOP;
		case 0x81:  return SHLR;
		case 0x91:  return CMPPZ;
		case 0xa1:  return SHAR;
		case 0xb1:  return NOP;
		case 0xc1:  return SHLR;
		case 0xd1:  return CMPPZ;
		case 0xe1:  return SHAR;
		case 0xf1:  return NOP;
		// 0x20
		case 0x02:  return STSMMACH;
		case 0x12:  return STSMMACL;
		case 0x22:  return STSMPR;
		case 0x32:  return STCMSGR;
		case 0x42:  return NOP;
		case 0x52:  return STSMFPUL;
		case 0x62:  return STSMFPSCR;
		case 0x72:  return NOP;
		case 0x82:  return NOP;
		case 0x92:  return NOP;
		case 0xa2:  return NOP;
		case 0xb2:  return NOP;
		case 0xc2:  return NOP;
		case 0xd2:  return NOP;
		case 0xe2:  return NOP;
		case 0xf2:  return STCMDBR;
		// 0x30
		case 0x03:  return STCMSR;
		case 0x13:  return STCMGBR;
		case 0x23:  return STCMVBR;
		case 0x33:  return STCMSSR;
		case 0x43:  return STCMSPC;
		case 0x53:  return NOP;
		case 0x63:  return NOP;
		case 0x73:  return NOP;
		case 0x83:  return STCMRBANK;
		case 0x93:  return STCMRBANK;
		case 0xa3:  return STCMRBANK;
		case 0xb3:  return STCMRBANK;
		case 0xc3:  return STCMRBANK;
		case 0xd3:  return STCMRBANK;
		case 0xe3:  return STCMRBANK;
		case 0xf3:  return STCMRBANK;
		// 0x40
		case 0x04:  return ROTL;
		case 0x14:  return NOP;
		case 0x24:  return ROTCL;
		case 0x34:  return NOP;
		case 0x44:  return ROTL;
		case 0x54:  return NOP;
		case 0x64:  return ROTCL;
		case 0x74:  return NOP;
		case 0x84:  return ROTL;
		case 0x94:  return NOP;
		case 0xa4:  return ROTCL;
		case 0xb4:  return NOP;
		case 0xc4:  return ROTL;
		case 0xd4:  return NOP;
		case 0xe4:  return ROTCL;
		case 0xf4:  return NOP;
		// 0x50
		case 0x05:  return ROTR;
		case 0x15:  return CMPPL;
		case 0x25:  return ROTCR;
		case 0x35:  return NOP;
		case 0x45:  return ROTR;
		case 0x55:  return CMPPL;
		case 0x65:  return ROTCR;
		case 0x75:  return NOP;
		case 0x85:  return ROTR;
		case 0x95:  return CMPPL;
		case 0xa5:  return ROTCR;
		case 0xb5:  return NOP;
		case 0xc5:  return ROTR;
		case 0xd5:  return CMPPL;
		case 0xe5:  return ROTCR;
		case 0xf5:  return NOP;
		// 0x60
		case 0x06:  return LDSMMACH;
		case 0x16:  return LDSMMACL;
		case 0x26:  return LDSMPR;
		case 0x36:  return NOP;
		case 0x46:  return NOP;
		case 0x56:  return LDSMFPUL;
		case 0x66:  return LDSMFPSCR;
		case 0x76:  return NOP;
		case 0x86:  return NOP;
		case 0x96:  return NOP;
		case 0xa6:  return NOP;
		case 0xb6:  return NOP;
		case 0xc6:  return NOP;
		case 0xd6:  return NOP;
		case 0xe6:  return NOP;
		case 0xf6:  return LDCMDBR;
		// 0x70
		case 0x07:  return LDCMSR;
		case 0x17:  return LDCMGBR;
		case 0x27:  return LDCMVBR;
		case 0x37:  return LDCMSSR;
		case 0x47:  return LDCMSPC;
		case 0x57:  return NOP;
		case 0x67:  return NOP;
		case 0x77:  return NOP;
		case 0x87:  return LDCMRBANK;
		case 0x97:  return LDCMRBANK;
		case 0xa7:  return LDCMRBANK;
		case 0xb7:  return LDCMRBANK;
		case 0xc7:  return LDCMRBANK;
		case 0xd7:  return LDCMRBANK;
		case 0xe7:  return LDCMRBANK;
		case 0xf7:  return LDCMRBANK;
		// 0x80
		case 0x08:  return SHLL2;
		case 0x18:  return SHLL8;
		case 0x28:  return SHLL16;
		case 0x38:  return NOP;
		case 0x48:  return SHLL2;
		case 0x58:  return SHLL8;
		case 0x68:  return SHLL16;
		case 0x78:  return NOP;
		case 0x88:  return SHLL2;
		case 0x98:  return SHLL8;
		case 0xa8:  return SHLL16;
		case 0xb8:  return NOP;
		case 0xc8:  return SHLL2;
		case 0xd8:  return SHLL8;
		case 0xe8:  return SHLL16;
		case 0xf8:  return NOP;
		// 0x90
		case 0x09:  return SHLR2;
		case 0x19:  return SHLR8;
		case 0x29:  return SHLR16;
		case 0x39:  return NOP;
		case 0x49:  return SHLR2;
		case 0x59:  return SHLR8;
		case 0x69:  return SHLR16;
		case 0x79:  return NOP;
		case 0x89:  return SHLR2;
		case 0x99:  return SHLR8;
		case 0xa9:  return SHLR16;
		case 0xb9:  return NOP;
		case 0xc9:  return SHLR2;
		case 0xd9:  return SHLR8;
		case 0xe9:  return SHLR16;
		case 0xf9:  return NOP;
		// 0xa0
		case 0x0a:  return LDSMACH;
		case 0x1a:  return LDSMACL;
		case 0x2a:  return LDSPR;
		case 0x3a:  return NOP;
		case 0x4a:  return NOP;
		case 0x5a:  return LDSFPUL;
		case 0x6a:  return LDSFPSCR;
		case 0x7a:  return NOP;
		case 0x8a:  return NOP;
		case 0x9a:  return NOP;
		case 0xaa:  return NOP;
		case 0xba:  return NOP;
		case 0xca:  return NOP;
		case 0xda:  return NOP;
		case 0xea:  return NOP;
		case 0xfa:  return LDCDBR;
		// 0xb0
		case 0x0b:  return JSR;
		case 0x1b:  return TAS;
		case 0x2b:  return JMP;
		case 0x3b:  return NOP;
		case 0x4b:  return JSR;
		case 0x5b:  return TAS;
		case 0x6b:  return JMP;
		case 0x7b:  return NOP;
		case 0x8b:  return JSR;
		case 0x9b:  return TAS;
		case 0xab:  return JMP;
		case 0xbb:  return NOP;
		case 0xcb:  return JSR;
		case 0xdb:  return TAS;
		case 0xeb:  return JMP;
		case 0xfb:  return NOP;
		// 0xc0
		case 0x0c:  return SHAD;
		case 0x1c:  return SHAD;
		case 0x2c:  return SHAD;
		case 0x3c:  return SHAD;
		case 0x4c:  return SHAD;
		case 0x5c:  return SHAD;
		case 0x6c:  return SHAD;
		case 0x7c:  return SHAD;
		case 0x8c:  return SHAD;
		case 0x9c:  return SHAD;
		case 0xac:  return SHAD;
		case 0xbc:  return SHAD;
		case 0xcc:  return SHAD;
		case 0xdc:  return SHAD;
		case 0xec:  return SHAD;
		case 0xfc:  return SHAD;
		// 0xd0
		case 0x0d:  return SHLD;
		case 0x1d:  return SHLD;
		case 0x2d:  return SHLD;
		case 0x3d:  return SHLD;
		case 0x4d:  return SHLD;
		case 0x5d:  return SHLD;
		case 0x6d:  return SHLD;
		case 0x7d:  return SHLD;
		case 0x8d:  return SHLD;
		case 0x9d:  return SHLD;
		case 0xad:  return SHLD;
		case 0xbd:  return SHLD;
		case 0xcd:  return SHLD;
		case 0xdd:  return SHLD;
		case 0xed:  return SHLD;
		case 0xfd:  return SHLD;
		// 0xe0
		case 0x0e:  return LDCSR;
		case 0x1e:  return LDCGBR;
		case 0x2e:  return LDCVBR;
		case 0x3e:  return LDCSSR;
		case 0x4e:  return LDCSPC;
		case 0x5e:  return NOP;
		case 0x6e:  return NOP;
		case 0x7e:  return NOP;
		case 0x8e:  return LDCRBANK;
		case 0x9e:  return LDCRBANK;
		case 0xae:  return LDCRBANK;
		case 0xbe:  return LDCRBANK;
		case 0xce:  return LDCRBANK;
		case 0xde:  return LDCRBANK;
		case 0xee:  return LDCRBANK;
		case 0xfe:  return LDCRBANK;
		// 0xf0
		case 0x0f:  return MAC_W;
		case 0x1f:  return MAC_W;
		case 0x2f:  return MAC_W;
		case 0x3f:  return MAC_W;
		case 0x4f:  return MAC_W;
		case 0x5f:  return MAC_W;
		case 0x6f:  return MAC_W;
		case 0x7f:  return MAC_W;
		case 0x8f:  return MAC_W;
		case 0x9f:  return MAC_W;
		case 0xaf:  return MAC_W;
		case 0xbf:  return MAC_W;
		case 0xcf:  return MAC_W;
		case 0xdf:  return MAC_W;
		case 0xef:  return MAC_W;
		case 0xff:  return MAC_W;
	}
	return NOP;
}

static Sh3OpHandler Sh3Resolve_op1111_0x13(const UINT16 opcode)
{
	switch((opcode >> 4) & 0x0f)
	{
		case 0x00:  return FSTS;
		case 0x01:  return FLDS;
		case 0x02:  return FLOAT;
		case 0x03:  return FTRC;
		case 0x04:  return FNEG;
		case 0x05:  return FABS;
		case 0x06:  return FSQRT;
		case 0x07:  return FSRRA;
		case 0x08:  return FLDI0;
		case 0x09:  return FLDI1;
		case 0x0a:  return FCNVSD;
		case 0x0b:  return FCNVDS;
		case 0x0c:  return dbreak;
		case 0x0d:  return dbreak;
		case 0x0e:  return FIPR;
		case 0x0f:  return op1111_0xf13;
	}
	return NOP;
}

static Sh3OpHandler Sh3Resolve_execute_one(const UINT16 opcode)
{
	switch(opcode & 0xf000)
	{
		case 0x0000:
			return Sh3Resolve_execute_one_0000(opcode);

		case 0x1000:
			return MOVLS4;

		case 0x2000:
			switch(opcode & 0x0f)
			{
				case 0x00:  return MOVBS;
				case 0x01:  return MOVWS;
				case 0x02:  return MOVLS;
				case 0x03:  return NOP;
				case 0x04:  return MOVBM;
				case 0x05:  return MOVWM;
				case 0x06:  return MOVLM;
				case 0x07:  return DIV0S;
				case 0x08:  return TST;
				case 0x09:  return AND;
				case 0x0a:  return XOR;
				case 0x0b:  return OR;
				case 0x0c:  return CMPSTR;
				case 0x0d:  return XTRCT;
				case 0x0e:  return MULU;
				case 0x0f:  return MULS;
			}
			break;

		case 0x3000:
			switch(opcode & 0x0f)
			{
				case 0x00:  return CMPEQ;
				case 0x01:  return NOP;
				case 0x02:  return CMPHS;
				case 0x03:  return CMPGE;
				case 0x04:  return DIV1;
				case 0x05:  return DMULU;
				case 0x06:  return CMPHI;
				case 0x07:  return CMPGT;
				case 0x08:  return SUB;
				case 0x09:  return NOP;
				case 0x0a:  return SUBC;
				case 0x0b:  return SUBV;
				case 0x0c:  return ADD;
				case 0x0d:  return DMULS;
				case 0x0e:  return ADDC;
				case 0x0f:  return ADDV;
			}
			break;

		case 0x4000:
			return Sh3Resolve_execute_one_4000(opcode);

		case 0x5000:
			return MOVLL4;

		case 0x6000:
			switch(opcode & 0x0f)
			{
				case 0x00:  return MOVBL;
				case 0x01:  return MOVWL;
				case 0x02:  return MOVLL;
				case 0x03:  return MOV;
				case 0x04:  return MOVBP;
				case 0x05:  return MOVWP;
				case 0x06:  return MOVLP;
				case 0x07:  return NOT;
				case 0x08:  return SWAPB;
				case 0x09:  return SWAPW;
				case 0x0a:  return NEGC;
				case 0x0b:  return NEG;
				case 0x0c:  return EXTUB;
				case 0x0d:  return EXTUW;
				case 0x0e:  return EXTSB;
				case 0x0f:  return EXTSW;
			}
			break;

		case 0x7000:
			return ADDI;

		case 0x8000:
			switch((opcode >> 8) & 0x0f)
			{
				case 0x00:  return MOVBS4;
				case 0x01:  return MOVWS4;
				case 0x02:  return NOP;
				case 0x03:  return NOP;
				case 0x04:  return MOVBL4;
				case 0x05:  return MOVWL4;
				case 0x06:  return NOP;
				case 0x07:  return NOP;
				case 0x08:  return CMPIM;
				case 0x09:  return BT;
				case 0x0a:  return NOP;
				case 0x0b:  return BF;
				case 0x0c:  return NOP;
				case 0x0d:  return BTS;
				case 0x0e:  return NOP;
				case 0x0f:  return BFS;
			}
			break;

		case 0x9000:
			return MOVWI;

		case 0xa000:
			return BRA;

		case 0xb000:
			return BSR;

		case 0xc000:
			switch((opcode >> 8) & 0x0f)
			{
				case 0x00:  return MOVBSG;
				case 0x01:  return MOVWSG;
				case 0x02:  return MOVLSG;
				case 0x03:  return TRAPA;
				case 0x04:  return MOVBLG;
				case 0x05:  return MOVWLG;
				case 0x06:  return MOVLLG;
				case 0x07:  return MOVA;
				case 0x08:  return TSTI;
				case 0x09:  return ANDI;
				case 0x0a:  return XORI;
				case 0x0b:  return ORI;
				case 0x0c:  return TSTM;
				case 0x0d:  return ANDM;
				case 0x0e:  return XORM;
				case 0x0f:  return ORM;
			}
			break;

		case 0xd000:
			return MOVLI;

		case 0xe000:
			return MOVI;

		case 0xf000:
			switch(opcode & 0x0f)
			{
				case 0x00:  return FADD;
				case 0x01:  return FSUB;
				case 0x02:  return FMUL;
				case 0x03:  return FDIV;
				case 0x04:  return FCMP_EQ;
				case 0x05:  return FCMP_GT;
				case 0x06:  return FMOVS0FR;
				case 0x07:  return FMOVFRS0;
				case 0x08:  return FMOVMRFR;
				case 0x09:  return FMOVMRIFR;
				case 0x0a:  return FMOVFRMR;
				case 0x0b:  return FMOVFRMDR;
				case 0x0c:  return FMOVFR;
				case 0x0d:  return Sh3Resolve_op1111_0x13(opcode);
				case 0x0e:  return FMAC;
				case 0x0f:  return dbreak;
			}
			break;
	}
	return NOP;
}

static void Sh3BuildOpTable()
{
	// register-only, single cycle handlers: can be replayed back to back
	static const Sh3OpHandler plain[] = { ADD, ADDI, ADDC, ADDV, AND, ANDI, OR, ORI, XOR, XORI, NOT, NEG, NEGC, SUB, SUBC, SUBV, MOV, MOVI, EXTSB, EXTSW, EXTUB, EXTUW, SHAL, SHAR, SHLL, SHLL2, SHLL8, SHLL16, SHLR, SHLR2, SHLR8, SHLR16, ROTL, ROTR, ROTCL, ROTCR, CMPEQ, CMPGE, CMPGT, CMPHI, CMPHS, CMPPL, CMPPZ, CMPSTR, CMPIM, TST, TSTI, DIV0S, DIV0U, DIV1, MULU, MULS, SWAPB, SWAPW, XTRCT, CLRT, SETT, CLRMAC, MOVT, STSMACH, STSMACL, STSPR, STCGBR, LDCGBR, LDSMACH, LDSMACL, LDSPR, SHAD, SHLD, NOP };
	// handlers that change the pc or start a delay slot
	static const Sh3OpHandler flow[] = { BF, BFS, BRA, BRAF, BSR, BSRF, BT, BTS, JMP, JSR, RTE, RTS, SLEEP, TRAPA };

	if (Sh3OpTable == NULL) Sh3OpTable = (Sh3OpHandler*)malloc(0x10000 * sizeof(Sh3OpHandler));
	if (Sh3OpClass == NULL) Sh3OpClass = (UINT8*)malloc(0x10000);

	for (INT32 i = 0; i < 0x10000; i++) {
		Sh3OpHandler fn = Sh3Resolve_execute_one(i);
		Sh3OpTable[i] = fn;
		Sh3OpClass[i] = 0;
		for (UINT32 j = 0; j < sizeof(plain) / sizeof(plain[0]); j++) if (fn == plain[j]) Sh3OpClass[i] = SH3_OP_PLAIN;
		for (UINT32 j = 0; j < sizeof(flow) / sizeof(flow[0]); j++) if (fn == flow[j]) Sh3OpClass[i] = SH3_OP_FLOW;
	}
}

// one instruction, fetched and decoded
static inline void Sh3Step()
{
	sh3_step_start = sh3_total_cycles;

	if (m_delay)
	{
		const UINT16 opcode = sh3_cpu_readop16((UINT32)(m_delay & AM));

		SH7709S_PC(m_delay);
		m_delay = 0;
		m_ppc = m_pc;

		Sh3OpTable[opcode](opcode);
	}
	else
	{
		const UINT16 opcode = sh3_cpu_readop16((UINT32)(m_pc & AM));

		SH7709S_PC(m_pc);
		m_pc += 2;
		m_ppc = m_pc;

		Sh3OpTable[opcode](opcode);
	}

	if (m_test_irq && !m_delay)
	{
		sh4_check_pending_irq();
	}

	EAT(1);
}

#if SH3_CACHED_INTERPRETER
static Sh3Block *Sh3BuildBlock(Sh3BlockPage *bp, UINT8 *host, UINT32 off)
{
	Sh3Insn tmp[SH3_BLOCK_MAX + 1];
	INT32 n = 0;
	UINT32 o = off;

	for (;;) {
		UINT16 op = *((UINT16*)(host + o));
		Sh3OpHandler fn = Sh3OpTable[op];
		tmp[n].fn = fn;
		tmp[n].op = op;
		tmp[n].flow = (Sh3OpClass[op] == SH3_OP_FLOW);
		n++;
		o += 2;

		if (fn == BRA || fn == BSR || fn == BRAF || fn == BSRF || fn == JMP || fn == JSR || fn == RTS || fn == RTE) {
			if (o < SH3_PAGE_SIZE) {
				op = *((UINT16*)(host + o));
				tmp[n].fn = Sh3OpTable[op];
				tmp[n].op = op;
				tmp[n].flow = (Sh3OpClass[op] == SH3_OP_FLOW);
				n++;
				o += 2;
			}
			break;
		}

		if (fn == TRAPA || fn == SLEEP) break;

		if (o >= SH3_PAGE_SIZE || n >= SH3_BLOCK_MAX) break;
	}

	INT32 run = 0;
	for (INT32 i = n - 1; i >= 0; i--) {
		run = (Sh3OpClass[tmp[i].op] == SH3_OP_PLAIN) ? run + 1 : 0;
		tmp[i].run = run;
	}

	UINT32 size = (sizeof(Sh3Block) - sizeof(Sh3Insn) + n * sizeof(Sh3Insn) + 15) & ~15;
	if (ArenaUsed + size > SH3_ARENA_SIZE) Sh3CacheFlush();

	Sh3Block *b = (Sh3Block*)(Arena + ArenaUsed);
	ArenaUsed += size;

	b->start = off;
	b->count = n;
	b->checked = nLoadGen;
	memcpy(b->insn, tmp, n * sizeof(Sh3Insn));

	Sh3Block **sub = bp->sub[off >> 12];
	if (sub == NULL) sub = bp->sub[off >> 12] = (Sh3Block**)calloc(2048, sizeof(Sh3Block*));
	sub[(off & 0xfff) >> 1] = b;

	for (UINT32 c = off >> SH3_CHUNK_SHIFT; c <= ((o - 1) >> SH3_CHUNK_SHIFT); c++) bp->chunk[c] = 1;

	return b;
}

static inline Sh3Block *Sh3GetBlock(UINT32 pc)
{
	Sh3FastEntry *fe = &FastCache[(pc >> 1) & (SH3_FAST_ENTRIES - 1)];
	if (fe->pc == pc && fe->gen == nFastGen) return fe->b;

	UINT32 a = pc & AM;
	UINT32 page = a >> SH3_SHIFT;
	UINT8 *host = MemMapF[page];
	if ((uintptr_t)host < SH3_MAXHANDLER || (a & 1)) return NULL;

	Sh3BlockPage *bp = CodeF[page];
	if (bp == NULL) bp = Sh3RegisterPage(page, host);

	UINT32 off = a & SH3_PAGEM;
	Sh3Block **sub = bp->sub[off >> 12];
	Sh3Block *b = sub ? sub[(off & 0xfff) >> 1] : NULL;
	if (b && b->checked != nLoadGen && bp->writable) {
		// a block is made from its opcodes only: same opcodes, same block
		const UINT16 *mem = (const UINT16*)(host + b->start);
		for (INT32 i = 0; i < b->count; i++) {
			if (b->insn[i].op != mem[i]) { b = NULL; break; }
		}
		if (b) b->checked = nLoadGen;
	}
	if (b == NULL) b = Sh3BuildBlock(bp, host, off);

	fe->pc = pc;
	fe->gen = nFastGen;
	fe->b = b;
	return b;
}

// same sequence as Sh3Step() for every instruction, without the fetch/decode
static void Sh3ExecBlock(Sh3Block *b)
{
	const Sh3Insn *op = b->insn;
	const Sh3Insn *end = op + b->count;

	for (;;) {
		// a run of plain instructions that can't reach the end of the slice or a timer:
		// the per-instruction checks can't trigger, do them once
		const INT32 run = op->run;
		if (run > 1 && sh3_total_cycles + run < sh3_stop && !m_test_irq) {
			const Sh3Insn *e = op + run;
			m_pc += run * 2;
			do {
				op->fn(op->op);
			} while (++op < e);
			sh3_total_cycles += run;
			if (op >= end) return;
			continue;
		}

		const UINT32 npc = m_pc + 2;
		sh3_step_start = sh3_total_cycles;
		SH7709S_PC(m_pc);
		m_pc = npc;

		op->fn(op->op);

		if (op->flow && m_delay) {
			// taken delayed branch: its slot is the next entry
			sh3_total_cycles++;
			op++;
			if (op >= end || m_delay != npc || sh3_total_cycles >= sh3_stop) return;

			sh3_step_start = sh3_total_cycles;
			SH7709S_PC(npc);
			m_delay = 0;

			op->fn(op->op);

			if (m_test_irq && !m_delay) sh4_check_pending_irq();
			sh3_total_cycles++;
			return;
		}

		if (m_test_irq) sh4_check_pending_irq();
		sh3_total_cycles++;
		op++;

		if (m_pc != npc || op >= end || sh3_total_cycles >= sh3_stop) return;
	}
}
#endif

int Sh3Run(int cycles)
{
	sh3_end_run = 0;

	if (m_cpu_off)
	{
		sh3_total_cycles += cycles;
		return cycles;
	}

	sh3_run_end = sh3_total_cycles + cycles;
	sh3_in_run = 1;
	tmr_last = sh3_total_cycles;
	sh4_timers_deadline();

	do
	{
#if SH3_CACHED_INTERPRETER
		if (m_delay == 0) {
			Sh3Block *b = Sh3GetBlock(m_pc);
			if (b) {
				Sh3ExecBlock(b);
				m_ppc = m_pc;
				if (sh3_total_cycles >= tmr_deadline) sh4_timers_step();
				continue;
			}
		}
#endif
		Sh3Step();
		if (sh3_total_cycles >= tmr_deadline) sh4_timers_step();
	} while (SH3_ICOUNT > 0);

	sh4_timers_sync_to(sh3_total_cycles);
	sh3_in_run = 0;

	return cycles - SH3_ICOUNT;
}

#if 0
void device_start()
{
	for (int i=0; i<3; i++)
	{
		m_timer[i] = machine().scheduler().timer_alloc(timer_expired_delegate(FUNC(sh4_timer_callback), this));
		m_timer[i]->adjust(attotime::never, i);
	}

	for (int i=0; i<4; i++)
	{
		m_dma_timer[i] = machine().scheduler().timer_alloc(timer_expired_delegate(FUNC(sh4_dmac_callback), this));
		m_dma_timer[i]->adjust(attotime::never, i);
	}

	m_refresh_timer = machine().scheduler().timer_alloc(timer_expired_delegate(FUNC(sh4_refresh_timer_callback), this));
	m_refresh_timer->adjust(attotime::never);
	m_refresh_timer_base = 0;

	m_rtc_timer = machine().scheduler().timer_alloc(timer_expired_delegate(FUNC(sh4_rtc_timer_callback), this));
	m_rtc_timer->adjust(attotime::never);

	sh4_parse_configuration();

	m_internal = &space(AS_PROGRAM);
	m_program = &space(AS_PROGRAM);
	m_io = &space(AS_IO);
	m_direct = &m_program->direct();
	sh4_default_exception_priorities();
	m_irln = 15;
	m_test_irq = 0;

	save_item(NAME(m_pc));
	save_item(NAME(m_r[15]));
	save_item(NAME(m_sr));
	save_item(NAME(m_pr));
	save_item(NAME(m_gbr));
	save_item(NAME(m_vbr));
	save_item(NAME(m_mach));
	save_item(NAME(m_macl));
	save_item(NAME(m_spc));
	save_item(NAME(m_ssr));
	save_item(NAME(m_sgr));
	save_item(NAME(m_fpscr));
	save_item(NAME(m_r[ 0]));
	save_item(NAME(m_r[ 1]));
	save_item(NAME(m_r[ 2]));
	save_item(NAME(m_r[ 3]));
	save_item(NAME(m_r[ 4]));
	save_item(NAME(m_r[ 5]));
	save_item(NAME(m_r[ 6]));
	save_item(NAME(m_r[ 7]));
	save_item(NAME(m_r[ 8]));
	save_item(NAME(m_r[ 9]));
	save_item(NAME(m_r[10]));
	save_item(NAME(m_r[11]));
	save_item(NAME(m_r[12]));
	save_item(NAME(m_r[13]));
	save_item(NAME(m_r[14]));
	save_item(NAME(m_fr[ 0]));
	save_item(NAME(m_fr[ 1]));
	save_item(NAME(m_fr[ 2]));
	save_item(NAME(m_fr[ 3]));
	save_item(NAME(m_fr[ 4]));
	save_item(NAME(m_fr[ 5]));
	save_item(NAME(m_fr[ 6]));
	save_item(NAME(m_fr[ 7]));
	save_item(NAME(m_fr[ 8]));
	save_item(NAME(m_fr[ 9]));
	save_item(NAME(m_fr[10]));
	save_item(NAME(m_fr[11]));
	save_item(NAME(m_fr[12]));
	save_item(NAME(m_fr[13]));
	save_item(NAME(m_fr[14]));
	save_item(NAME(m_fr[15]));
	save_item(NAME(m_xf[ 0]));
	save_item(NAME(m_xf[ 1]));
	save_item(NAME(m_xf[ 2]));
	save_item(NAME(m_xf[ 3]));
	save_item(NAME(m_xf[ 4]));
	save_item(NAME(m_xf[ 5]));
	save_item(NAME(m_xf[ 6]));
	save_item(NAME(m_xf[ 7]));
	save_item(NAME(m_xf[ 8]));
	save_item(NAME(m_xf[ 9]));
	save_item(NAME(m_xf[10]));
	save_item(NAME(m_xf[11]));
	save_item(NAME(m_xf[12]));
	save_item(NAME(m_xf[13]));
	save_item(NAME(m_xf[14]));
	save_item(NAME(m_xf[15]));
	save_item(NAME(m_ea));
	save_item(NAME(m_fpul));
	save_item(NAME(m_dbr));
	save_item(NAME(m_exception_priority));
	save_item(NAME(m_exception_requesting));

	save_item(NAME(m_SH4_TSTR));
	save_item(NAME(m_SH4_TCNT0));
	save_item(NAME(m_SH4_TCNT1));
	save_item(NAME(m_SH4_TCNT2));
	save_item(NAME(m_SH4_TCR0));
	save_item(NAME(m_SH4_TCR1));
	save_item(NAME(m_SH4_TCR2));
	save_item(NAME(m_SH4_TCOR0));
	save_item(NAME(m_SH4_TCOR1));
	save_item(NAME(m_SH4_TCOR2));
	save_item(NAME(m_SH4_TOCR));
	save_item(NAME(m_SH4_TCPR2));

	save_item(NAME(m_SH4_IPRA));

	save_item(NAME(m_SH4_IPRC));

	// Debugger state

	state_add(SH4_PC,             "PC", m_pc).formatstr("%08X").callimport();
	state_add(SH4_SR,             "SR", m_sr).formatstr("%08X").callimport();
	state_add(SH4_PR,             "PR", m_pr).formatstr("%08X");
	state_add(SH4_GBR,            "GBR", m_gbr).formatstr("%08X");
	state_add(SH4_VBR,            "VBR", m_vbr).formatstr("%08X");
	state_add(SH4_DBR,            "DBR", m_dbr).formatstr("%08X");
	state_add(SH4_MACH,           "MACH", m_mach).formatstr("%08X");
	state_add(SH4_MACL,           "MACL", m_macl).formatstr("%08X");
	state_add(SH4_R0,             "R0", m_r[ 0]).formatstr("%08X");
	state_add(SH4_R1,             "R1", m_r[ 1]).formatstr("%08X");
	state_add(SH4_R2,             "R2", m_r[ 2]).formatstr("%08X");
	state_add(SH4_R3,             "R3", m_r[ 3]).formatstr("%08X");
	state_add(SH4_R4,             "R4", m_r[ 4]).formatstr("%08X");
	state_add(SH4_R5,             "R5", m_r[ 5]).formatstr("%08X");
	state_add(SH4_R6,             "R6", m_r[ 6]).formatstr("%08X");
	state_add(SH4_R7,             "R7", m_r[ 7]).formatstr("%08X");
	state_add(SH4_R8,             "R8", m_r[ 8]).formatstr("%08X");
	state_add(SH4_R9,             "R9", m_r[ 9]).formatstr("%08X");
	state_add(SH4_R10,            "R10", m_r[10]).formatstr("%08X");
	state_add(SH4_R11,            "R11", m_r[11]).formatstr("%08X");
	state_add(SH4_R12,            "R12", m_r[12]).formatstr("%08X");
	state_add(SH4_R13,            "R13", m_r[13]).formatstr("%08X");
	state_add(SH4_R14,            "R14", m_r[14]).formatstr("%08X");
	state_add(SH4_R15,            "R15", m_r[15]).formatstr("%08X");
	state_add(SH4_EA,             "EA", m_ea).formatstr("%08X");
	state_add(SH4_R0_BK0,         "R0 BK 0", m_rbnk[0][0]).formatstr("%08X");
	state_add(SH4_R1_BK0,         "R1 BK 0", m_rbnk[0][1]).formatstr("%08X");
	state_add(SH4_R2_BK0,         "R2 BK 0", m_rbnk[0][2]).formatstr("%08X");
	state_add(SH4_R3_BK0,         "R3 BK 0", m_rbnk[0][3]).formatstr("%08X");
	state_add(SH4_R4_BK0,         "R4 BK 0", m_rbnk[0][4]).formatstr("%08X");
	state_add(SH4_R5_BK0,         "R5 BK 0", m_rbnk[0][5]).formatstr("%08X");
	state_add(SH4_R6_BK0,         "R6 BK 0", m_rbnk[0][6]).formatstr("%08X");
	state_add(SH4_R7_BK0,         "R7 BK 0", m_rbnk[0][7]).formatstr("%08X");
	state_add(SH4_R0_BK1,         "R0 BK 1", m_rbnk[1][0]).formatstr("%08X");
	state_add(SH4_R1_BK1,         "R1 BK 1", m_rbnk[1][1]).formatstr("%08X");
	state_add(SH4_R2_BK1,         "R2 BK 1", m_rbnk[1][2]).formatstr("%08X");
	state_add(SH4_R3_BK1,         "R3 BK 1", m_rbnk[1][3]).formatstr("%08X");
	state_add(SH4_R4_BK1,         "R4 BK 1", m_rbnk[1][4]).formatstr("%08X");
	state_add(SH4_R5_BK1,         "R5 BK 1", m_rbnk[1][5]).formatstr("%08X");
	state_add(SH4_R6_BK1,         "R6 BK 1", m_rbnk[1][6]).formatstr("%08X");
	state_add(SH4_R7_BK1,         "R7 BK 1", m_rbnk[1][7]).formatstr("%08X");
	state_add(SH4_SPC,            "SPC", m_spc).formatstr("%08X");
	state_add(SH4_SSR,            "SSR", m_ssr).formatstr("%08X");
	state_add(SH4_SGR,            "SGR", m_sgr).formatstr("%08X");
	state_add(SH4_FPSCR,          "FPSCR", m_fpscr).formatstr("%08X");
	state_add(SH4_FPUL,           "FPUL", m_fpul).formatstr("%08X");

	state_add(SH4_FR0,            "FR0", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR1,            "FR1", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR2,            "FR2", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR3,            "FR3", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR4,            "FR4", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR5,            "FR5", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR6,            "FR6", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR7,            "FR7", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR8,            "FR8", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR9,            "FR9", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR10,           "FR10", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR11,           "FR11", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR12,           "FR12", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR13,           "FR13", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR14,           "FR14", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_FR15,           "FR15", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF0,            "XF0", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF1,            "XF1", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF2,            "XF2", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF3,            "XF3", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF4,            "XF4", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF5,            "XF5", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF6,            "XF6", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF7,            "XF7", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF8,            "XF8", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF9,            "XF9", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF10,           "XF10", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF11,           "XF11", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF12,           "XF12", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF13,           "XF13", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF14,           "XF14", m_debugger_temp).callimport().formatstr("%25s");
	state_add(SH4_XF15,           "XF15", m_debugger_temp).callimport().formatstr("%25s");

	state_add(STATE_GENPC, "GENPC", m_debugger_temp).callimport().callexport().noshow();
	state_add(STATE_GENSP, "GENSP", m_r[15]).noshow();
	state_add(STATE_GENPCBASE, "GENPCBASE", m_ppc).noshow();
	state_add(STATE_GENFLAGS, "GENFLAGS", m_sr).formatstr("%20s").noshow();

	m_icountptr = &m_sh4_icount;
}

void state_import(const device_state_entry &entry)
{
#ifdef LSB_FIRST
	UINT8 fpu_xor = m_fpu_pr;
#else
	UINT8 fpu_xor = 0;
#endif

	switch (entry.index())
	{
		case STATE_GENPC:
			m_pc = m_debugger_temp;
		case SH4_PC:
			m_delay = 0;
			break;

		case SH4_SR:
			sh4_exception_recompute();
			sh4_check_pending_irq("sh4_set_info");
			break;

		case SH4_FR0:
			m_fr[0 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR1:
			m_fr[1 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR2:
			m_fr[2 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR3:
			m_fr[3 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR4:
			m_fr[4 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR5:
			m_fr[5 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR6:
			m_fr[6 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR7:
			m_fr[7 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR8:
			m_fr[8 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR9:
			m_fr[9 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR10:
			m_fr[10 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR11:
			m_fr[11 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR12:
			m_fr[12 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR13:
			m_fr[13 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR14:
			m_fr[14 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_FR15:
			m_fr[15 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF0:
			m_xf[0 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF1:
			m_xf[1 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF2:
			m_xf[2 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF3:
			m_xf[3 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF4:
			m_xf[4 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF5:
			m_xf[5 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF6:
			m_xf[6 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF7:
			m_xf[7 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF8:
			m_xf[8 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF9:
			m_xf[9 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF10:
			m_xf[10 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF11:
			m_xf[11 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF12:
			m_xf[12 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF13:
			m_xf[13 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF14:
			m_xf[14 ^ fpu_xor] = m_debugger_temp;
			break;

		case SH4_XF15:
			m_xf[15 ^ fpu_xor] = m_debugger_temp;
			break;
	}
}

void state_export(const device_state_entry &entry)
{
	switch (entry.index())
	{
		case STATE_GENPC:
			m_debugger_temp = (m_delay) ? (m_delay & AM) : (m_pc & AM);
			break;
	}
}

void state_string_export(const device_state_entry &entry, astring &string)
{
#ifdef LSB_FIRST
	UINT8 fpu_xor = m_fpu_pr;
#else
	UINT8 fpu_xor = 0;
#endif

	switch (entry.index())
	{
		case STATE_GENFLAGS:
			string.printf("%s%s%s%s%c%c%d%c%c",
					m_sr & MD ? "MD ":"   ",
					m_sr & sRB ? "RB ":"   ",
					m_sr & BL ? "BL ":"   ",
					m_sr & FD ? "FD ":"   ",
					m_sr & M ? 'M':'.',
					m_sr & Q ? 'Q':'.',
					(m_sr & I) >> 4,
					m_sr & S ? 'S':'.',
					m_sr & T ? 'T':'.');
			break;

		case SH4_FR0:
			string.printf("%08X %f", m_fr[0 ^ fpu_xor], (double)FP_RFS(0 ^ fpu_xor));
			break;

		case SH4_FR1:
			string.printf("%08X %f", m_fr[1 ^ fpu_xor], (double)FP_RFS(1 ^ fpu_xor));
			break;

		case SH4_FR2:
			string.printf("%08X %f", m_fr[2 ^ fpu_xor], (double)FP_RFS(2 ^ fpu_xor));
			break;

		case SH4_FR3:
			string.printf("%08X %f", m_fr[3 ^ fpu_xor], (double)FP_RFS(3 ^ fpu_xor));
			break;

		case SH4_FR4:
			string.printf("%08X %f", m_fr[4 ^ fpu_xor], (double)FP_RFS(4 ^ fpu_xor));
			break;

		case SH4_FR5:
			string.printf("%08X %f", m_fr[5 ^ fpu_xor], (double)FP_RFS(5 ^ fpu_xor));
			break;

		case SH4_FR6:
			string.printf("%08X %f", m_fr[6 ^ fpu_xor], (double)FP_RFS(6 ^ fpu_xor));
			break;

		case SH4_FR7:
			string.printf("%08X %f", m_fr[7 ^ fpu_xor], (double)FP_RFS(7 ^ fpu_xor));
			break;

		case SH4_FR8:
			string.printf("%08X %f", m_fr[8 ^ fpu_xor], (double)FP_RFS(8 ^ fpu_xor));
			break;

		case SH4_FR9:
			string.printf("%08X %f", m_fr[9 ^ fpu_xor], (double)FP_RFS(9 ^ fpu_xor));
			break;

		case SH4_FR10:
			string.printf("%08X %f", m_fr[10 ^ fpu_xor], (double)FP_RFS(10 ^ fpu_xor));
			break;

		case SH4_FR11:
			string.printf("%08X %f", m_fr[11 ^ fpu_xor], (double)FP_RFS(11 ^ fpu_xor));
			break;

		case SH4_FR12:
			string.printf("%08X %f", m_fr[12 ^ fpu_xor], (double)FP_RFS(12 ^ fpu_xor));
			break;

		case SH4_FR13:
			string.printf("%08X %f", m_fr[13 ^ fpu_xor], (double)FP_RFS(13 ^ fpu_xor));
			break;

		case SH4_FR14:
			string.printf("%08X %f", m_fr[14 ^ fpu_xor], (double)FP_RFS(14 ^ fpu_xor));
			break;

		case SH4_FR15:
			string.printf("%08X %f", m_fr[15 ^ fpu_xor], (double)FP_RFS(15 ^ fpu_xor));
			break;

		case SH4_XF0:
			string.printf("%08X %f", m_xf[0 ^ fpu_xor], (double)FP_XFS(0 ^ fpu_xor));
			break;

		case SH4_XF1:
			string.printf("%08X %f", m_xf[1 ^ fpu_xor], (double)FP_XFS(1 ^ fpu_xor));
			break;

		case SH4_XF2:
			string.printf("%08X %f", m_xf[2 ^ fpu_xor], (double)FP_XFS(2 ^ fpu_xor));
			break;

		case SH4_XF3:
			string.printf("%08X %f", m_xf[3 ^ fpu_xor], (double)FP_XFS(3 ^ fpu_xor));
			break;

		case SH4_XF4:
			string.printf("%08X %f", m_xf[4 ^ fpu_xor], (double)FP_XFS(4 ^ fpu_xor));
			break;

		case SH4_XF5:
			string.printf("%08X %f", m_xf[5 ^ fpu_xor], (double)FP_XFS(5 ^ fpu_xor));
			break;

		case SH4_XF6:
			string.printf("%08X %f", m_xf[6 ^ fpu_xor], (double)FP_XFS(6 ^ fpu_xor));
			break;

		case SH4_XF7:
			string.printf("%08X %f", m_xf[7 ^ fpu_xor], (double)FP_XFS(7 ^ fpu_xor));
			break;

		case SH4_XF8:
			string.printf("%08X %f", m_xf[8 ^ fpu_xor], (double)FP_XFS(8 ^ fpu_xor));
			break;

		case SH4_XF9:
			string.printf("%08X %f", m_xf[9 ^ fpu_xor], (double)FP_XFS(9 ^ fpu_xor));
			break;

		case SH4_XF10:
			string.printf("%08X %f", m_xf[10 ^ fpu_xor], (double)FP_XFS(10 ^ fpu_xor));
			break;

		case SH4_XF11:
			string.printf("%08X %f", m_xf[11 ^ fpu_xor], (double)FP_XFS(11 ^ fpu_xor));
			break;

		case SH4_XF12:
			string.printf("%08X %f", m_xf[12 ^ fpu_xor], (double)FP_XFS(12 ^ fpu_xor));
			break;

		case SH4_XF13:
			string.printf("%08X %f", m_xf[13 ^ fpu_xor], (double)FP_XFS(13 ^ fpu_xor));
			break;

		case SH4_XF14:
			string.printf("%08X %f", m_xf[14 ^ fpu_xor], (double)FP_XFS(14 ^ fpu_xor));
			break;

		case SH4_XF15:
			string.printf("%08X %f", m_xf[15 ^ fpu_xor], (double)FP_XFS(15 ^ fpu_xor));
			break;

	}
}


void sh4_set_ftcsr_callback(sh4_ftcsr_callback callback)
{
	m_ftcsr_read_callback = callback;
}
// unnecessary -dink
#endif
