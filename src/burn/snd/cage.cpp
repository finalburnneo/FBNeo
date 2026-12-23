// license:BSD-3-Clause
// copyright-holders:Aaron Giles

// Atari CAGE audio board
// Based on MAME sources by Aaron Giles

#include "burnint.h"
#include "tms32031_intf.h"
#include "cage.h"

#define DAC_CHANNELS		4
#define DAC_BUFFER_SIZE		0x8000	// in samples per channel, has to be a power of 2

// on-chip peripheral registers
#define DMA_GLOBAL_CTL		0x00
#define DMA_SOURCE_ADDR		0x04
#define DMA_DEST_ADDR		0x06
#define DMA_TRANSFER_COUNT	0x08
#define TIMER0_GLOBAL_CTL	0x20
#define TIMER0_COUNTER		0x24
#define TIMER0_PERIOD		0x28
#define TIMER1_GLOBAL_CTL	0x30
#define TIMER1_COUNTER		0x34
#define TIMER1_PERIOD		0x38
#define SPORT_GLOBAL_CTL	0x40
#define SPORT_RX_CTL		0x43
#define SPORT_TIMER_CTL		0x44
#define SPORT_TIMER_PERIOD	0x46
#define SPORT_DATA_TX		0x48

enum { EVENT_TIMER0 = 0, EVENT_TIMER1, EVENT_DMA, EVENT_COUNT };

// "when" is a DSP cycle, relative to the start of the current frame
struct cage_event {
	INT32 active;
	INT32 when;
	INT32 period;	// 0 for one shot
	UINT32 param;
};

static UINT32 *cage_ram;			// 64k words
static UINT32 *cage_iram;			// 2k words, internal to the DSP
static INT16 *dac_buffer;			// interleaved

static void (*cage_irq)(INT32) = NULL;
static UINT32 cage_speedup;
static double cage_gain[DAC_CHANNELS][2];

static INT32 frame_cycles;

// state
static cage_event events[EVENT_COUNT];
static UINT32 io_regs[0x100];
static UINT16 from_main;
static UINT16 to_main;
static UINT16 cage_control;
static UINT8 cpu_to_cage_ready;
static UINT8 cage_to_cpu_ready;
static UINT8 dma_enabled;
static UINT8 dma_timer_enabled;
static UINT8 timer_enabled[2];
static INT32 serial_cycles_per_word;	// 0 = not running
static INT32 dac_period;				// DSP cycles per sample, 0 = off
static UINT32 dac_in;
static UINT32 dac_out;
static double dac_frac;
static INT16 dac_hist[4][DAC_CHANNELS];

static void event_set(INT32 which, INT32 base, INT32 period, UINT32 param, INT32 periodic)
{
	events[which].active = 1;
	events[which].when = base + period;
	events[which].period = periodic ? period : 0;
	events[which].param = param;

	// recalculate the timeslice
	tms32031RunEnd();
}

static void event_clear(INT32 which)
{
	events[which].active = 0;
}


// main cpu irq and the handshake lines

static void update_control_lines()
{
	INT32 reason = 0;

	if ((cage_control & 3) == 3 && !cpu_to_cage_ready) reason |= CAGE_IRQ_BUFFER_EMPTY;
	if ((cage_control & 2) && cage_to_cpu_ready) reason |= CAGE_IRQ_DATA_READY;

	if (cage_irq) cage_irq(reason);

	UINT32 iof = tms32031GetIOF() & ~0x88;
	if (cpu_to_cage_ready) iof |= 0x08;
	if (cage_to_cpu_ready) iof |= 0x80;
	tms32031SetIOF(iof);
}


// DMA from DSP ram to the serial port, which has the DACs on it

static void dma_expired()
{
	if (!dma_enabled) {
		if (dma_timer_enabled) {
			event_clear(EVENT_DMA);
			dma_timer_enabled = 0;
		}
		return;
	}

	// set the final count to 0 and the source address to the final address
	io_regs[DMA_TRANSFER_COUNT] = 0;
	io_regs[DMA_SOURCE_ADDR] = events[EVENT_DMA].param;

	tms32031SetIRQLine(TMS32031_DINT0, CPU_IRQSTATUS_ACK);
	dma_enabled = 0;
}

static void update_dma_state()
{
	const INT32 enabled = ((io_regs[DMA_GLOBAL_CTL] & 3) == 3) && io_regs[DMA_TRANSFER_COUNT] != 0;

	if (enabled && !dma_enabled)
	{
		// do the transfer up front
		UINT32 addr = io_regs[DMA_SOURCE_ADDR];
		const UINT32 inc = (io_regs[DMA_GLOBAL_CTL] >> 4) & 1;
		const UINT32 frames = (io_regs[DMA_TRANSFER_COUNT] & 0xffffff) / DAC_CHANNELS;

		for (UINT32 i = 0; i < frames; i++)
		{
			const INT32 full = (dac_in - dac_out) >= DAC_BUFFER_SIZE;
			INT16 *dst = dac_buffer + (dac_in & (DAC_BUFFER_SIZE - 1)) * DAC_CHANNELS;

			for (INT32 ch = 0; ch < DAC_CHANNELS; ch++, addr += inc) {
				if (!full) dst[ch] = (INT16)tms32031ReadWord(addr);
			}

			if (!full) dac_in++;
		}
		addr += (io_regs[DMA_TRANSFER_COUNT] & (DAC_CHANNELS - 1)) * inc;

		// compute the time of the interrupt
		if (!dma_timer_enabled && serial_cycles_per_word)
		{
			event_set(EVENT_DMA, tms32031TotalCycles(), serial_cycles_per_word * io_regs[DMA_TRANSFER_COUNT], addr, 1);
			dma_timer_enabled = 1;
		}
	}
	else if (!enabled && dma_enabled)
	{
		event_clear(EVENT_DMA);
		dma_timer_enabled = 0;
	}

	dma_enabled = enabled;
}


// internal timers

static void update_timer(INT32 which, INT32 now)
{
	const INT32 base = TIMER0_GLOBAL_CTL + which * 0x10;
	INT32 enabled = ((io_regs[base] & 0xc0) == 0xc0);

	if (enabled && !timer_enabled[which])
	{
		const INT32 period = (io_regs[base + (TIMER0_PERIOD - TIMER0_GLOBAL_CTL)] & 0x3fffffff) * 2;

		if (period) {
			event_set(EVENT_TIMER0 + which, now, period, 0, 0);
		} else {
			enabled = 0;
		}
	}
	else if (!enabled && timer_enabled[which])
	{
		event_clear(EVENT_TIMER0 + which);
	}

	timer_enabled[which] = enabled;
}

static void timer_expired(INT32 which, INT32 when)
{
	tms32031SetIRQLine(TMS32031_TINT0 + which, CPU_IRQSTATUS_ACK);
	timer_enabled[which] = 0;
	update_timer(which, when);
}


// serial port

static void update_serial()
{
	// half of the H1 clock, halved again in clock mode
	INT32 bit_cycles = (io_regs[SPORT_GLOBAL_CTL] & 4) ? 4 : 2;
	const INT32 period = io_regs[SPORT_TIMER_PERIOD] & 0xffff;

	if (period) {
		bit_cycles *= period;
	} else if ((io_regs[SPORT_GLOBAL_CTL] & 4) == 0) {
		bit_cycles = 0; // stopped
	}

	serial_cycles_per_word = bit_cycles * 8 * (((io_regs[SPORT_GLOBAL_CTL] >> 18) & 3) + 1);

	if (serial_cycles_per_word) {
		const INT32 freq = CAGE_CLOCK / serial_cycles_per_word / DAC_CHANNELS;
		if (freq > 0 && freq < 100000) dac_period = serial_cycles_per_word * DAC_CHANNELS;
	}
}

static UINT32 cage_periph_read(UINT32 address)
{
	const INT32 offset = address & 0xff;
	UINT16 result = io_regs[offset];

	if (offset == DMA_GLOBAL_CTL) {
		result = (result & ~0xc) | (dma_enabled ? 0xc : 0x0);
	}

	return result;
}

static void cage_periph_write(UINT32 address, UINT32 data)
{
	const INT32 offset = address & 0xff;
	io_regs[offset] = data;

	switch (offset)
	{
		case DMA_GLOBAL_CTL:
		case DMA_SOURCE_ADDR:
		case DMA_DEST_ADDR:
		case DMA_TRANSFER_COUNT:
			update_dma_state();
		break;

		case TIMER0_GLOBAL_CTL:
		case TIMER0_COUNTER:
		case TIMER0_PERIOD:
			update_timer(0, tms32031TotalCycles());
		break;

		case TIMER1_GLOBAL_CTL:
		case TIMER1_COUNTER:
		case TIMER1_PERIOD:
			update_timer(1, tms32031TotalCycles());
		break;

		case SPORT_DATA_TX:
			if (serial_cycles_per_word && CAGE_CLOCK / serial_cycles_per_word == 22050 * 4 && (io_regs[SPORT_RX_CTL] & 0xff) == 0x62) {
				io_regs[SPORT_RX_CTL] ^= 0x800;
			}
		break;

		case SPORT_GLOBAL_CTL:
		case SPORT_TIMER_CTL:
		case SPORT_TIMER_PERIOD:
			update_serial();
		break;
	}
}


// DSP memory handlers

static UINT32 cage_read(UINT32 address)
{
	if (address == 0xa00000)
	{
		cpu_to_cage_ready = 0;
		update_control_lines();
		tms32031SetIRQLine(TMS32031_IRQ0, CPU_IRQSTATUS_NONE);
		return from_main;
	}

	return 0;
}

static void cage_write(UINT32 address, UINT32 data)
{
	if (address < 0x10000) // the page with the speedup
	{
		if (address == cage_speedup) tms32031EatCycles(100);
		cage_ram[address] = BURN_ENDIAN_SWAP_INT32(data);
		return;
	}

	if (address == 0xa00000)
	{
		to_main = data;
		cage_to_cpu_ready = 1;
		update_control_lines();
		return;
	}
}


// main cpu interface

UINT16 cage_main_r()
{
	cage_to_cpu_ready = 0;
	update_control_lines();
	return to_main;
}

void cage_main_w(UINT16 data)
{
	from_main = data;
	cpu_to_cage_ready = 1;
	update_control_lines();
	tms32031SetIRQLine(TMS32031_IRQ0, CPU_IRQSTATUS_ACK);
}

UINT16 cage_control_r()
{
	return (cpu_to_cage_ready ? 2 : 0) | (cage_to_cpu_ready ? 1 : 0);
}

void cage_control_w(UINT16 data)
{
	cage_control = data;

	// the DSP is reset if both control lines are 0
	if ((cage_control & 3) == 0)
	{
		tms32031SetReset(1);

		// IRQ1 selects the boot rom. IRQ0 has priority over it, so get rid of any pending command
		tms32031SetIRQLine(TMS32031_IRQ0, CPU_IRQSTATUS_NONE);
		tms32031SetIRQLine(TMS32031_IRQ1, CPU_IRQSTATUS_ACK);

		dma_enabled = 0;
		dma_timer_enabled = 0;
		timer_enabled[0] = timer_enabled[1] = 0;
		for (INT32 i = 0; i < EVENT_COUNT; i++) event_clear(i);

		memset(io_regs, 0, 0x60 * sizeof(UINT32));

		cpu_to_cage_ready = 0;
		cage_to_cpu_ready = 0;
	}
	else
	{
		tms32031SetReset(0);
		tms32031SetIRQLine(TMS32031_IRQ1, CPU_IRQSTATUS_NONE);
	}

	update_control_lines();
}

void cage_reset_w(INT32 state)
{
	if (state) cage_control_w(0);
	tms32031SetReset(state);
}


// execution

void cageNewFrame(INT32 cycles_per_frame)
{
	// carry the cycles that were run past the end of the last frame over to this one
	const INT32 extra = tms32031TotalCycles() - frame_cycles;

	for (INT32 i = 0; i < EVENT_COUNT; i++) {
		if (events[i].active) events[i].when -= frame_cycles;
	}

	frame_cycles = cycles_per_frame;

	tms32031NewFrame();
	tms32031Idle(extra);
}

void cageRun(INT32 cycle)
{
	INT32 now = tms32031TotalCycles();

	while (now < cycle)
	{
		INT32 target = cycle;

		for (INT32 i = 0; i < EVENT_COUNT; i++) {
			if (events[i].active && events[i].when < target) target = events[i].when;
		}

		if (target > now) {
			if (tms32031GetReset()) {
				tms32031Idle(target - now);
			} else {
				tms32031Run(target - now);
			}
			now = tms32031TotalCycles();
		}

		for (INT32 i = 0; i < EVENT_COUNT; i++)
		{
			if (!events[i].active || events[i].when > now) continue;

			const INT32 when = events[i].when;

			if (events[i].period) {
				events[i].when += events[i].period;
			} else {
				events[i].active = 0;
			}

			if (i == EVENT_DMA) {
				dma_expired();
			} else {
				timer_expired(i - EVENT_TIMER0, when);
			}
		}
	}
}


// sound output

void cageUpdate(INT16 *output, INT32 samples)
{
	if (samples <= 0) return;

	// The DACs are resampled with the exact ratio between the DSP cycles and output samples in
	// this frame, the amount of buffered data stays the same as long as the DMA is running.
	const double step = dac_period ? ((double)frame_cycles / dac_period / samples) : 0;

	for (INT32 i = 0; i < samples; i++)
	{
		dac_frac += step;

		while (dac_frac >= 1.0)
		{
			dac_frac -= 1.0;

			memmove(dac_hist[0], dac_hist[1], sizeof(dac_hist[0]) * 3);

			if (dac_in != dac_out) {
				memcpy(dac_hist[3], dac_buffer + (dac_out & (DAC_BUFFER_SIZE - 1)) * DAC_CHANNELS, sizeof(dac_hist[0]));
				dac_out++;
			} else {
				// nothing left, fade to silence
				for (INT32 ch = 0; ch < DAC_CHANNELS; ch++) dac_hist[3][ch] = (dac_hist[3][ch] * 63) / 64;
			}
		}

		if (output == NULL) continue;

		const double t = dac_frac;
		double left = 0, right = 0;

		for (INT32 ch = 0; ch < DAC_CHANNELS; ch++)
		{
			const double s0 = dac_hist[0][ch], s1 = dac_hist[1][ch], s2 = dac_hist[2][ch], s3 = dac_hist[3][ch];
			const double s = s1 + 0.5 * t * (s2 - s0 + t * (2.0 * s0 - 5.0 * s1 + 4.0 * s2 - s3 + t * (3.0 * (s1 - s2) + s3 - s0)));

			left  += s * cage_gain[ch][0];
			right += s * cage_gain[ch][1];
		}

		output[0] = (INT16)((left < -32768) ? -32768 : (left > 32767) ? 32767 : left);
		output[1] = (INT16)((right < -32768) ? -32768 : (right > 32767) ? 32767 : right);
		output += 2;
	}
}

void cageSetRoute(INT32 channel, double left, double right)
{
	cage_gain[channel & 3][0] = left;
	cage_gain[channel & 3][1] = right;
}


// setup

void cageReset()
{
	memset(cage_ram, 0, 0x10000 * sizeof(UINT32));
	memset(cage_iram, 0, 0x800 * sizeof(UINT32));
	memset(dac_buffer, 0, DAC_BUFFER_SIZE * DAC_CHANNELS * sizeof(INT16));

	memset(events, 0, sizeof(events));
	memset(io_regs, 0, sizeof(io_regs));
	memset(timer_enabled, 0, sizeof(timer_enabled));
	memset(dac_hist, 0, sizeof(dac_hist));

	from_main = 0;
	to_main = 0;
	cage_control = 0;
	cpu_to_cage_ready = 0;
	cage_to_cpu_ready = 0;
	dma_enabled = 0;
	dma_timer_enabled = 0;
	serial_cycles_per_word = 0;
	dac_period = 0;
	dac_in = dac_out = 0;
	dac_frac = 0;
	frame_cycles = 0;

	for (INT32 i = 0; i < 12; i++) tms32031SetIRQLine(i, CPU_IRQSTATUS_NONE);
	tms32031SetReset(0);
	tms32031Reset();
}

void cageInit(UINT8 *boot_rom, UINT8 *main_rom, void (*irq_cb)(INT32 state), UINT32 speedup)
{
	cage_ram = (UINT32*)BurnMalloc(0x10000 * sizeof(UINT32));
	cage_iram = (UINT32*)BurnMalloc(0x800 * sizeof(UINT32));
	dac_buffer = (INT16*)BurnMalloc(DAC_BUFFER_SIZE * DAC_CHANNELS * sizeof(INT16));

	cage_irq = irq_cb;
	cage_speedup = speedup;

	tms32031Init();
	tms32031SetMCBL(1);
	tms32031MapMemory(cage_ram,				0x000000, 0x00ffff, MAP_RAM);
	tms32031MapMemory((UINT32*)boot_rom,	0x400000, 0x47ffff, MAP_ROM);
	tms32031MapMemory(cage_iram,			0x809800, 0x809fff, MAP_RAM);
	tms32031MapMemory((UINT32*)main_rom,	0xc00000, 0xffffff, MAP_ROM);
	if (cage_speedup) {
		tms32031MapMemory(NULL, cage_speedup & ~0x3ff, cage_speedup | 0x3ff, MAP_WRITE);
	}
	tms32031SetReadHandler(cage_read);
	tms32031SetWriteHandler(cage_write);
	tms32031SetPeripheralHandlers(cage_periph_read, cage_periph_write);

	for (INT32 i = 0; i < DAC_CHANNELS; i++) cageSetRoute(i, 0.25, 0.25);
}

void cageExit()
{
	tms32031Exit();

	BurnFree(cage_ram);
	BurnFree(cage_iram);
	BurnFree(dac_buffer);

	cage_irq = NULL;
}

INT32 cageScan(INT32 nAction, INT32 *)
{
	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(cage_ram, 0x10000 * sizeof(UINT32), "CAGE RAM");
		ScanVar(cage_iram, 0x800 * sizeof(UINT32), "CAGE Internal RAM");
	}

	if (nAction & ACB_DRIVER_DATA) {
		tms32031Scan(nAction);

		ScanVar(dac_buffer, DAC_BUFFER_SIZE * DAC_CHANNELS * sizeof(INT16), "CAGE DAC Buffer");

		SCAN_VAR(events);
		SCAN_VAR(io_regs);
		SCAN_VAR(from_main);
		SCAN_VAR(to_main);
		SCAN_VAR(cage_control);
		SCAN_VAR(cpu_to_cage_ready);
		SCAN_VAR(cage_to_cpu_ready);
		SCAN_VAR(dma_enabled);
		SCAN_VAR(dma_timer_enabled);
		SCAN_VAR(timer_enabled);
		SCAN_VAR(serial_cycles_per_word);
		SCAN_VAR(dac_period);
		SCAN_VAR(dac_in);
		SCAN_VAR(dac_out);
		SCAN_VAR(dac_frac);
		SCAN_VAR(dac_hist);
		SCAN_VAR(frame_cycles);
	}

	return 0;
}
