// license:BSD-3-Clause
// copyright-holders:Aaron Giles
/***************************************************************************

    dsp32.cpp
    Core implementation for the portable DSP32 emulator.
    Written by Aaron Giles

    The interrupts and the serial port aren't emulated.

***************************************************************************/

#include "burnint.h"
#include "dsp32.h"
#include <math.h>

// internal register numbering for PIO registers
#define PIO_PAR         0
#define PIO_PDR         1
#define PIO_EMR         2
#define PIO_ESR         3
#define PIO_PCR         4
#define PIO_PIR         5
#define PIO_PARE        6
#define PIO_PDR2        7
#define PIO_RESERVED    8

#define UPPER           (0x00ff << 8)
#define LOWER           (0xff00 << 8)

// bits in the PCR register
#define PCR_RESET       0x001
#define PCR_REGMAP      0x002
#define PCR_ENI         0x004
#define PCR_DMA         0x008
#define PCR_AUTO        0x010
#define PCR_PDFs        0x020
#define PCR_PIFs        0x040
#define PCR_RES         0x080
#define PCR_DMA32       0x100
#define PCR_PIO16       0x200
#define PCR_FLG         0x400

// internal flag bits
#define UFLAGBIT        1
#define VFLAGBIT        2

// register mapping
#define R0              dsp.r[0]
#define R1              dsp.r[1]
#define R2              dsp.r[2]
#define R3              dsp.r[3]
#define R4              dsp.r[4]
#define R5              dsp.r[5]
#define R6              dsp.r[6]
#define R7              dsp.r[7]
#define R8              dsp.r[8]
#define R9              dsp.r[9]
#define R10             dsp.r[10]
#define R11             dsp.r[11]
#define R12             dsp.r[12]
#define R13             dsp.r[13]
#define R14             dsp.r[14]
#define PC              dsp.r[15]
#define R0_ALT          dsp.r[16]
#define R15             dsp.r[17]
#define R16             dsp.r[18]
#define R17             dsp.r[19]
#define R18             dsp.r[20]
#define R19             dsp.r[21]
#define RMM             dsp.r[22]
#define RPP             dsp.r[23]
#define R20             dsp.r[24]
#define R21             dsp.r[25]
#define DAUC            dsp.r[26]
#define IOC             dsp.r[27]
#define R22             dsp.r[29]
#define PCSH            dsp.r[30]

#define A0              dsp.a[0]
#define A1              dsp.a[1]
#define A2              dsp.a[2]
#define A3              dsp.a[3]
#define A_0             dsp.a[4]
#define A_1             dsp.a[5]

#define zFLAG           ((dsp.nzcflags & 0xffffff) == 0)
#define nFLAG           ((dsp.nzcflags & 0x800000) != 0)
#define cFLAG           ((dsp.nzcflags & 0x1000000) != 0)
#define vFLAG           ((dsp.vflags & 0x800000) != 0)
#define ZFLAG           (dsp.NZflags == 0)
#define NFLAG           (dsp.NZflags < 0)
#define UFLAG           (dsp.VUflags & UFLAGBIT)
#define VFLAG           (dsp.VUflags & VFLAGBIT)

#define PAGE_SHIFT		11
#define PAGE_MASK		((1 << PAGE_SHIFT) - 1)
#define PAGE_COUNT		(1 << (24 - PAGE_SHIFT))

struct dsp32_state
{
	UINT32 r[32];
	UINT32 pin, pout;
	UINT32 ivtp;
	UINT32 nzcflags;
	UINT32 vflags;

	double a[6];
	double NZflags;
	double abuf[4];
	double abufNZflags[4];
	UINT8 VUflags;
	UINT8 abufreg[4];
	UINT8 abufVUflags[4];
	INT32 abufcycle[4];
	INT32 abuf_index;

	INT32 mbufaddr[4];
	UINT32 mbufdata[4];
	INT32 mbuf_index;

	UINT16 par;
	UINT8 pare;
	UINT16 pdr;
	UINT16 pdr2;
	UINT16 pir;
	UINT16 pcr;
	UINT16 emr;
	UINT8 esr;
	UINT16 pcw;
	UINT8 piop;

	UINT32 ibuf;
	UINT32 isr;
	UINT32 obuf;
	UINT32 osr;

	INT32 lastp;
	UINT32 lastpins;
	UINT32 ppc;

	INT32 icount;
	INT32 cycles_start;
	INT32 total_cycles;
};

static dsp32_state dsp;
static UINT8 **mem_map = NULL; // read, then write
static void (*output_pins_changed)(UINT32) = NULL;
static INT32 delay_depth;

// unmapped code runs as nops, race drivin' rev 1 releases the reset with empty ram
static inline UINT32 ROPCODE(UINT32 address)
{
	UINT8 *ptr = mem_map[(address & 0xffffff) >> PAGE_SHIFT];
	return (ptr) ? BURN_ENDIAN_SWAP_INT32(*((UINT32*)(ptr + (address & PAGE_MASK & ~3)))) : 0;
}

static inline UINT8 RBYTE(UINT32 address)
{
	UINT8 *ptr = mem_map[(address & 0xffffff) >> PAGE_SHIFT];
	return (ptr) ? ptr[address & PAGE_MASK] : 0xff;
}

static inline UINT16 RWORD(UINT32 address)
{
	UINT8 *ptr = mem_map[(address & 0xffffff) >> PAGE_SHIFT];
	return (ptr) ? BURN_ENDIAN_SWAP_INT16(*((UINT16*)(ptr + (address & PAGE_MASK & ~1)))) : 0xffff;
}

static inline UINT32 RLONG(UINT32 address)
{
	UINT8 *ptr = mem_map[(address & 0xffffff) >> PAGE_SHIFT];
	return (ptr) ? BURN_ENDIAN_SWAP_INT32(*((UINT32*)(ptr + (address & PAGE_MASK & ~3)))) : 0xffffffff;
}

static inline void WBYTE(UINT32 address, UINT8 data)
{
	UINT8 *ptr = mem_map[PAGE_COUNT + ((address & 0xffffff) >> PAGE_SHIFT)];
	if (ptr) ptr[address & PAGE_MASK] = data;
}

static inline void WWORD(UINT32 address, UINT16 data)
{
	UINT8 *ptr = mem_map[PAGE_COUNT + ((address & 0xffffff) >> PAGE_SHIFT)];
	if (ptr) *((UINT16*)(ptr + (address & PAGE_MASK & ~1))) = BURN_ENDIAN_SWAP_INT16(data);
}

static inline void WLONG(UINT32 address, UINT32 data)
{
	UINT8 *ptr = mem_map[PAGE_COUNT + ((address & 0xffffff) >> PAGE_SHIFT)];
	if (ptr) *((UINT32*)(ptr + (address & PAGE_MASK & ~3))) = BURN_ENDIAN_SWAP_INT32(data);
}

void Dsp32MapMemory(UINT8 *mem, UINT32 start, UINT32 end, INT32 type)
{
	for (UINT32 page = start >> PAGE_SHIFT; page <= (end >> PAGE_SHIFT); page++, mem += 1 << PAGE_SHIFT) {
		if (type & MAP_READ) mem_map[page] = mem;
		if (type & MAP_WRITE) mem_map[PAGE_COUNT + page] = mem;
	}
}

void Dsp32Init(void (*output_pins_cb)(UINT32))
{
	mem_map = (UINT8**)BurnMalloc(PAGE_COUNT * 2 * sizeof(UINT8*));
	output_pins_changed = output_pins_cb;

	memset(&dsp, 0, sizeof(dsp));
}

void Dsp32Exit()
{
	BurnFree(mem_map);
	output_pins_changed = NULL;
}

void Dsp32Reset()
{
	PC = 0;

	dsp.pcw &= 0x03ff;
	dsp.pcr = PCR_RESET;
	dsp.esr = 0;
	dsp.emr = 0xffff;

	dsp.lastpins = 0;
	if (output_pins_changed) output_pins_changed(0);

	// fixed registers
	R0 = R0_ALT = 0;
	RMM = -1;
	RPP = 1;
	A_0 = 0.0;
	A_1 = 1.0;

	for (INT32 i = 0; i < 4; i++) {
		dsp.abufcycle[i] = 12345678;
		dsp.mbufaddr[i] = 1;
	}
}

static void update_pcr(UINT16 newval)
{
	UINT16 oldval = dsp.pcr;
	dsp.pcr = newval;

	if ((oldval & PCR_RESET) == 0 && (newval & PCR_RESET) != 0) Dsp32Reset();
}

static void update_pins()
{
	if (~dsp.pcr & PCR_ENI) return;

	UINT32 pins = 0;
	if (dsp.pcr & PCR_PIFs) pins |= DSP32_OUTPUT_PIF;
	if (dsp.pcr & PCR_PDFs) pins |= DSP32_OUTPUT_PDF;

	if (pins != dsp.lastpins) {
		dsp.lastpins = pins;
		if (output_pins_changed) output_pins_changed(pins);
	}
}

#include "dsp32ops.h"

INT32 Dsp32Run(INT32 cycles)
{
	if ((dsp.pcr & PCR_RESET) == 0) return Dsp32Idle(cycles); // halted

	// results are ready some cycles later, these are when they were written
	for (INT32 i = 0; i < 4; i++) {
		dsp.abufcycle[i] += cycles;
		if (dsp.abufcycle[i] > 12345678) dsp.abufcycle[i] = 12345678;
	}

	dsp.cycles_start = cycles;
	dsp.icount = cycles;
	delay_depth = 0;

	while (dsp.icount > 0) {
		execute_one();
		delay_depth = 0;
	}

	for (INT32 i = 0; i < 4; i++) {
		dsp.abufcycle[i] -= dsp.icount;
	}

	cycles = dsp.cycles_start - dsp.icount;
	dsp.total_cycles += cycles;
	dsp.cycles_start = dsp.icount = 0;

	return cycles;
}

INT32 Dsp32Idle(INT32 cycles)
{
	dsp.total_cycles += cycles;
	return cycles;
}

INT32 Dsp32TotalCycles()
{
	return dsp.total_cycles + dsp.cycles_start - dsp.icount;
}

void Dsp32NewFrame()
{
	dsp.total_cycles = 0;
}

void Dsp32RunEnd()
{
	for (INT32 i = 0; i < 4; i++) dsp.abufcycle[i] -= dsp.icount;
	dsp.cycles_start -= dsp.icount;
	dsp.icount = 0;
}

UINT32 Dsp32GetPC()
{
	return PC;
}

INT32 Dsp32Scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		ScanVar(&dsp, sizeof(dsp), "DSP32C");
	}

	return 0;
}

static const UINT32 s_regmap[4][16] =
{
	{   // DSP32 compatible mode
		PIO_PAR|LOWER, PIO_PAR|UPPER, PIO_PDR|LOWER, PIO_PDR|UPPER,
		PIO_EMR|LOWER, PIO_EMR|UPPER, PIO_ESR|LOWER, PIO_PCR|LOWER,
		PIO_PIR|UPPER, PIO_PIR|UPPER, PIO_PIR|UPPER, PIO_PIR|UPPER,
		PIO_PIR|UPPER, PIO_PIR|UPPER, PIO_PIR|UPPER, PIO_PIR|UPPER
	},
	{   // DSP32C 8-bit mode
		PIO_PAR|LOWER, PIO_PAR|UPPER, PIO_PDR|LOWER, PIO_PDR|UPPER,
		PIO_EMR|LOWER, PIO_EMR|UPPER, PIO_ESR|LOWER, PIO_PCR|LOWER,
		PIO_PIR|LOWER, PIO_PIR|UPPER, PIO_PCR|UPPER, PIO_PARE|LOWER,
		PIO_PDR2|LOWER,PIO_PDR2|UPPER,PIO_RESERVED,  PIO_RESERVED
	},
	{   // DSP32C illegal mode
		PIO_RESERVED,  PIO_RESERVED,  PIO_RESERVED,  PIO_RESERVED,
		PIO_RESERVED,  PIO_RESERVED,  PIO_RESERVED,  PIO_RESERVED,
		PIO_RESERVED,  PIO_RESERVED,  PIO_RESERVED,  PIO_RESERVED,
		PIO_RESERVED,  PIO_RESERVED,  PIO_RESERVED,  PIO_RESERVED
	},
	{   // DSP32C 16-bit mode
		PIO_PAR,       PIO_RESERVED,  PIO_PDR,       PIO_RESERVED,
		PIO_EMR,       PIO_RESERVED,  PIO_ESR|LOWER, PIO_PCR,
		PIO_PIR,       PIO_RESERVED,  PIO_RESERVED,  PIO_PARE|LOWER,
		PIO_PDR2,      PIO_RESERVED,  PIO_RESERVED,  PIO_RESERVED
	}
};

static void dma_increment()
{
	if (dsp.pcr & PCR_AUTO)
	{
		int amount = (dsp.pcr & PCR_DMA32) ? 4 : 2;
		dsp.par += amount;
		if (dsp.par < amount)
			dsp.pare++;
	}
}

static void dma_load()
{
	// only process if DMA is enabled
	if (dsp.pcr & PCR_DMA)
	{
		UINT32 addr = dsp.par | (dsp.pare << 16);

		// 16-bit case
		if (!(dsp.pcr & PCR_DMA32))
			dsp.pdr = RWORD(addr & 0xfffffe);

		// 32-bit case
		else
		{
			UINT32 temp = RLONG(addr & 0xfffffc);
			dsp.pdr = temp >> 16;
			dsp.pdr2 = temp & 0xffff;
		}

		// set the PDF flag to indicate we have data ready
		update_pcr(dsp.pcr | PCR_PDFs);
	}
}

static void dma_store()
{
	// only process if DMA is enabled
	if (dsp.pcr & PCR_DMA)
	{
		UINT32 addr = dsp.par | (dsp.pare << 16);

		// 16-bit case
		if (!(dsp.pcr & PCR_DMA32))
			WWORD(addr & 0xfffffe, dsp.pdr);

		// 32-bit case
		else
			WLONG(addr & 0xfffffc, (dsp.pdr << 16) | dsp.pdr2);

		// clear the PDF flag to indicate we have taken the data
		update_pcr(dsp.pcr & ~PCR_PDFs);
	}
}

void Dsp32PioWrite(int reg, int data)
{
	UINT16 mask;
	UINT8 mode;

	// look up register and mask
	mode = ((dsp.pcr >> 8) & 2) | ((dsp.pcr >> 1) & 1);
	reg = s_regmap[mode][reg];
	mask = reg >> 8;
	if (mask == 0x00ff) data <<= 8;
	data &= ~mask;
	reg &= 0xff;

	// switch off the register
	switch (reg)
	{
		case PIO_PAR:
			dsp.par = (dsp.par & mask) | data;

			// trigger a load on the upper half
			if (!(mask & 0xff00))
				dma_load();
			break;

		case PIO_PARE:
			dsp.pare = (dsp.pare & mask) | data;
			break;

		case PIO_PDR:
			dsp.pdr = (dsp.pdr & mask) | data;

			// trigger a write and PDF setting on the upper half
			if (!(mask & 0xff00))
			{
				dma_store();
				dma_increment();
				update_pins();
			}
			break;

		case PIO_PDR2:
			dsp.pdr2 = (dsp.pdr2 & mask) | data;
			break;

		case PIO_EMR:
			dsp.emr = (dsp.emr & mask) | data;
			break;

		case PIO_ESR:
			dsp.esr = (dsp.esr & mask) | data;
			break;

		case PIO_PCR:
			mask |= 0x0060;
			data &= ~mask;
			update_pcr((dsp.pcr & mask) | data);
			break;

		case PIO_PIR:
			dsp.pir = (dsp.pir & mask) | data;

			// set PIF on upper half
			if (!(mask & 0xff00))
			{
				update_pcr(dsp.pcr | PCR_PIFs);
				update_pins();
			}
			break;

		// error case
		default:
			bprintf(0, _T("DSP32: invalid pio register %d\n"), reg);
			break;
	}
}

INT32 Dsp32PioRead(int reg)
{
	UINT16 mask, result = 0xffff;
	UINT8 mode, shift = 0;

	// look up register and mask
	mode = ((dsp.pcr >> 8) & 2) | ((dsp.pcr >> 1) & 1);
	reg = s_regmap[mode][reg];
	mask = reg >> 8;
	if (mask == 0x00ff) mask = 0xff00, shift = 8;
	reg &= 0xff;

	// switch off the register
	switch (reg)
	{
		case PIO_PAR:
			result = dsp.par | 1;
			break;

		case PIO_PARE:
			result = dsp.pare;
			break;

		case PIO_PDR:
			result = dsp.pdr;

			// trigger an increment on the lower half
			if (shift != 8)
				dma_increment();

			// trigger a fetch on the upper half
			if (!(mask & 0xff00))
			{
				dma_load();
				update_pins();
			}
			break;

		case PIO_PDR2:
			result = dsp.pdr2;
			break;

		case PIO_EMR:
			result = dsp.emr;
			break;

		case PIO_ESR:
			result = dsp.esr;
			break;

		case PIO_PCR:
			result = dsp.pcr;
			break;

		case PIO_PIR:
			if (!(mask & 0xff00))
			{
				update_pcr(dsp.pcr & ~PCR_PIFs);  // clear PIFs
				update_pins();
			}
			result = dsp.pir;
			break;

		// error case
		default:
			bprintf(0, _T("DSP32: invalid pio register %d\n"), reg);
			break;
	}

	return (result >> shift) & ~mask;
}
