// Acclaim RAX sound board
// Based MAME dev. by Phil Bennett

#include "burnint.h"
#include "adsp2100_intf.h"
#include "adsp2100/adsp2100.h"
#include "rax.h"

// These are some of the control registers. We don't use them all
enum
{
	IDMA_CONTROL_REG = 0,	// 3fe0
	BDMA_INT_ADDR_REG,		// 3fe1
	BDMA_EXT_ADDR_REG,		// 3fe2
	BDMA_CONTROL_REG,		// 3fe3
	BDMA_WORD_COUNT_REG,	// 3fe4
	PROG_FLAG_DATA_REG,		// 3fe5
	PROG_FLAG_CONTROL_REG,	// 3fe6
	S1_AUTOBUF_REG = 15,	// 3fef
	S1_RFSDIV_REG,			// 3ff0
	S1_SCLKDIV_REG,			// 3ff1
	S1_CONTROL_REG,			// 3ff2
	S0_AUTOBUF_REG,			// 3ff3
	S0_RFSDIV_REG,			// 3ff4
	S0_SCLKDIV_REG,			// 3ff5
	S0_CONTROL_REG,			// 3ff6
	S0_MCTXLO_REG,			// 3ff7
	S0_MCTXHI_REG,			// 3ff8
	S0_MCRXLO_REG,			// 3ff9
	S0_MCRXHI_REG,			// 3ffa
	TIMER_SCALE_REG,		// 3ffb
	TIMER_COUNT_REG,		// 3ffc
	TIMER_PERIOD_REG,		// 3ffd
	WAITSTATES_REG,			// 3ffe
	SYSCONTROL_REG			// 3fff
};

#define RAX_BUFFER		8192	// stereo samples

static UINT8 *rax_rom;
static INT32 rax_rom_len;
static UINT32 *rax_pram;		// 16K x 24 bit program RAM
static UINT16 *rax_dram;		// data RAM: 0x2000 words internal + 4 banks of 0x2000 external
static UINT16 *rax_iram;		// internal data RAM 0x2000-0x3fdf

static struct {
	UINT16 control_regs[32];
	UINT16 data_in, data_out;
	UINT8  pf0;
	UINT8  data_bank;
	UINT16 rom_bank;
	UINT8  dmovlay;
	INT32  size, incs, ireg, ireg_base;
	INT32  autobuf_on;
	INT32  sample_period;		// adsp cycles per (stereo) sample
	INT32  irq_period;			// adsp cycles per half buffer
	INT32  irq_countdown;
	INT32  dma_countdown;		// adsp cycles until the BDMA transfer ends (-1 none)
	UINT32 dma_param;
	INT32  frame_cycles;
	INT32  out_rate;			// samples per second
} rax;

static INT16 *rax_buffer;
static INT32 rax_buffer_pos;
static INT32 rax_render_acc;
static INT16 rax_last[2];

// data memory
static void update_data_ram_bank()
{
	UINT8 *p = (UINT8*)rax_dram + ((rax.dmovlay == 0) ? 0 : (1 + rax.data_bank)) * 0x2000 * 2;
	Adsp2100MapData(p, 0x0000, 0x1fff, MAP_READ | MAP_WRITE);
}

static void rax_dmovlay(INT32 data)
{
	if (data > 1) return;
	rax.dmovlay = data;
	update_data_ram_bank();
}

static void adsp_dma_word(INT32 type, UINT32 addr, UINT32 value)
{
	if (type == 0) {
		adsp21xx_write_dword_32le((addr & 0x3fff) << 2, value & 0xffffff);
	} else {
		adsp21xx_data_write_word_16le((addr & 0x3fff) << 1, value);
	}
}

static UINT16 adsp_control_r(UINT32 address)
{
	const INT32 offset = address & 0x1f;

	switch (offset)
	{
		case PROG_FLAG_DATA_REG:
			return rax.pf0;
	}

	return rax.control_regs[offset];
}

static void recompute_sample_rate()
{
	// the time per bit sent, 16 bits per sample
	rax.sample_period = 16 * (rax.control_regs[S0_SCLKDIV_REG] + 1);
	rax.out_rate = RAX_CPU_CLOCK / rax.sample_period;

	// a timer every half buffer
	if (rax.incs) {
		rax.irq_period = (INT32)(((INT64)rax.sample_period * rax.size) / (4 * 2 * rax.incs));
		if (rax.irq_period < 1) rax.irq_period = 1;
		rax.irq_countdown = rax.irq_period;
		rax.autobuf_on = 1;
		Adsp2100RunEnd();
	}
}

static void adsp_control_w(UINT32 address, UINT16 data)
{
	const INT32 offset = address & 0x1f;

	rax.control_regs[offset] = data;

	switch (offset)
	{
		case 0x1:
			rax.control_regs[BDMA_INT_ADDR_REG] = data & 0x3fff;
			break;

		case 0x2:
			rax.control_regs[BDMA_EXT_ADDR_REG] = data & 0x3fff;
			break;

		case 0x3:
			rax.control_regs[BDMA_CONTROL_REG] = data & 0xff0f;
			break;

		case 0x4:
		{
			rax.control_regs[BDMA_WORD_COUNT_REG] = data & 0x3fff;

			const UINT32 rombase = rax.rom_bank * 0x400000;
			const UINT32 page = (rax.control_regs[BDMA_CONTROL_REG] >> 8) & 0xff;
			const UINT32 dir = (rax.control_regs[BDMA_CONTROL_REG] >> 2) & 1;
			const UINT32 type = rax.control_regs[BDMA_CONTROL_REG] & 3;
			UINT32 src_addr = (page << 14) | rax.control_regs[BDMA_EXT_ADDR_REG];
			UINT32 count = rax.control_regs[BDMA_WORD_COUNT_REG];

			#define RAX_ROM(a) ((rombase + (a) < (UINT32)rax_rom_len) ? rax_rom[rombase + (a)] : 0xff)

			if (!dir)
			{
				if (type == 0)
				{
					while (count)
					{
						UINT32 src_dword = (RAX_ROM(src_addr + 0) << 16) | (RAX_ROM(src_addr + 1) << 8) | RAX_ROM(src_addr + 2);
						adsp_dma_word(0, rax.control_regs[BDMA_INT_ADDR_REG], src_dword);
						src_addr += 3;
						++rax.control_regs[BDMA_INT_ADDR_REG];
						--count;
					}
				}
				else if (type == 1)
				{
					while (count)
					{
						UINT16 src_word = (RAX_ROM(src_addr + 0) << 8) | RAX_ROM(src_addr + 1);
						adsp_dma_word(1, rax.control_regs[BDMA_INT_ADDR_REG], src_word);
						src_addr += 2;
						++rax.control_regs[BDMA_INT_ADDR_REG];
						--count;
					}
				}
				else
				{
					const INT32 shift = (type == 2) ? 8 : 0;
					while (count)
					{
						UINT16 src_word = RAX_ROM(src_addr) << shift;
						adsp_dma_word(1, rax.control_regs[BDMA_INT_ADDR_REG], src_word);
						++src_addr;
						++rax.control_regs[BDMA_INT_ADDR_REG];
						--count;
					}
				}
			}

			#undef RAX_ROM

			// the transfer takes a cycle per word
			rax.dma_param = src_addr;
			rax.dma_countdown = (data & 0x3fff);
			if (rax.dma_countdown < 1) rax.dma_countdown = 1;
			Adsp2100RunEnd();
			break;
		}

		case S0_AUTOBUF_REG:
			// autobuffer off: stop the transfers
			if (~data & 0x0002) {
				rax.autobuf_on = 0;
			}
			break;
	}
}

static void dma_done()
{
	// Update external address count and page
	const UINT32 param = rax.dma_param;
	rax.control_regs[BDMA_WORD_COUNT_REG] = 0;
	rax.control_regs[BDMA_EXT_ADDR_REG] = param & 0x3fff;
	rax.control_regs[BDMA_CONTROL_REG] &= ~0xff00;
	rax.control_regs[BDMA_CONTROL_REG] |= ((param >> 14) & 0xff) << 8;

	if (rax.control_regs[BDMA_CONTROL_REG] & 8) {
		Adsp2100Reset();
	} else {
		Adsp2100SetIRQLine(ADSP2181_BDMA, CPU_IRQSTATUS_ACK);
	}
}

// I/O space
static UINT16 rax_io_read(UINT32 address)
{
	if (address == 3) {
		// host latch
		Adsp2100SetIRQLine(ADSP2181_IRQL2, CPU_IRQSTATUS_NONE);	// (IRQL0)
		return rax.data_in;
	}
	return 0xffff;
}

static void rax_io_write(UINT32 address, UINT16 data)
{
	switch (address)
	{
		case 0:
			// Note: The PCB has two unstuffed RAM locations
			rax.data_bank = data & 3;
			update_data_ram_bank();
			break;

		case 1:
			rax.rom_bank = data;
			break;

		case 3:
			rax.data_out = data;
			rax.pf0 = 0;
			break;
	}
}

// SPORT0 autobuffered output
static void rax_tx_callback(INT32 port, INT32 /*data*/)
{
	if (port != 0) return;

	// check if SPORT0 is enabled, with autobuffer
	if ((rax.control_regs[SYSCONTROL_REG] & 0x1000) && (rax.control_regs[S0_AUTOBUF_REG] & 0x0002))
	{
		adsp2100_state *adsp = Adsp2100GetState();

		// get the autobuffer registers
		rax.ireg = (rax.control_regs[S0_AUTOBUF_REG] >> 9) & 7;
		INT32 mreg = (rax.control_regs[S0_AUTOBUF_REG] >> 7) & 3;
		mreg |= rax.ireg & 0x04; // msb comes from ireg
		const INT32 lreg = rax.ireg;

		UINT16 source = adsp->i[rax.ireg];
		rax.incs = adsp->m[mreg];
		rax.size = adsp->l[lreg];

		// get the base value, since we need to keep it around for wrapping
		source -= rax.incs;

		// make it go back one so we dont lose the first sample
		adsp->i[rax.ireg] = source;

		// save it as it is now
		rax.ireg_base = source;

		recompute_sample_rate();
		return;
	}

	rax.autobuf_on = 0;
}

static void rax_buffer_irq()
{
	adsp2100_state *adsp = Adsp2100GetState();

	INT32 reg = adsp->i[rax.ireg];
	const INT32 count = rax.size / (4 * (rax.incs ? rax.incs : 1));

	// copy the current data into the buffer (stereo pairs)
	for (INT32 i = 0; i + 1 < count; i += 2) {
		INT16 l = adsp21xx_data_read_word_16le((reg & 0x3fff) << 1);
		reg += rax.incs;
		INT16 r = adsp21xx_data_read_word_16le((reg & 0x3fff) << 1);
		reg += rax.incs;

		if (rax_buffer_pos < RAX_BUFFER) {
			rax_buffer[rax_buffer_pos * 2 + 0] = l;
			rax_buffer[rax_buffer_pos * 2 + 1] = r;
			rax_buffer_pos++;
		}
	}

	// check for wrapping
	if (reg >= rax.ireg_base + rax.size) {
		// reset the base pointer
		reg = rax.ireg_base;
	}

	adsp->i[rax.ireg] = reg;
	adsp->base[rax.ireg] = reg & adsp->lmask[rax.ireg];
}

static UINT16 rax_page3f_read(UINT32 address);
static void rax_page3f_write(UINT32 address, UINT16 data);

void RaxInit(UINT8 *pRom, INT32 nRomLen)
{
	rax_rom = pRom;
	rax_rom_len = nRomLen;

	rax_pram = (UINT32*)BurnMalloc(0x4000 * sizeof(UINT32));
	rax_dram = (UINT16*)BurnMalloc(0x2000 * 5 * sizeof(UINT16));
	rax_iram = (UINT16*)BurnMalloc(0x2000 * sizeof(UINT16));
	rax_buffer = (INT16*)BurnMalloc(RAX_BUFFER * 2 * sizeof(INT16));

	Adsp2181Init();
	Adsp2100SetTxCallback(rax_tx_callback);
	Adsp2100SetIOHandlers(rax_io_read, rax_io_write);
	Adsp2100SetDmovlayCallback(rax_dmovlay);

	Adsp2100MapMemory((UINT8*)rax_pram, 0x0000, 0x3fff, MAP_READ | MAP_WRITE);

	Adsp2100MapData((UINT8*)rax_iram, 0x2000, 0x3eff, MAP_READ | MAP_WRITE);
	// 0x3f00-0x3fff: the last internal RAM page and the control registers
	Adsp2100SetReadDataWordHandler(1, rax_page3f_read);
	Adsp2100SetWriteDataWordHandler(1, rax_page3f_write);
	Adsp2100MapDataHandler(1, 0x3f00, 0x3fff, MAP_READ | MAP_WRITE);
}

static UINT16 rax_page3f_read(UINT32 address)
{
	if (address >= 0x3fe0) return adsp_control_r(address);
	return rax_iram[address & 0x1fff];
}

static void rax_page3f_write(UINT32 address, UINT16 data)
{
	if (address >= 0x3fe0) { adsp_control_w(address, data); return; }
	rax_iram[address & 0x1fff] = data;
}

void RaxExit()
{
	Adsp2100Exit();

	BurnFree(rax_pram);
	BurnFree(rax_dram);
	BurnFree(rax_iram);
	BurnFree(rax_buffer);
}

void RaxReset()
{
	memset(rax_pram, 0, 0x4000 * sizeof(UINT32));
	memset(rax_dram, 0, 0x2000 * 5 * sizeof(UINT16));
	memset(rax_iram, 0, 0x2000 * sizeof(UINT16));
	memset(&rax, 0, sizeof(rax));

	// Load 32 program words (96 bytes) via BDMA
	for (INT32 i = 0; i < 32; i++)
	{
		UINT32 word = rax_rom[i*3 + 0] << 16;
		word |= rax_rom[i*3 + 1] << 8;
		word |= rax_rom[i*3 + 2];
		rax_pram[i] = word;
	}

	rax.pf0 = 1;
	rax.rom_bank = 0;
	rax.dmovlay = 0;
	rax.data_bank = 0;
	rax.dma_countdown = -1;
	rax.out_rate = 0;

	update_data_ram_bank();

	Adsp2100Reset();

	rax_buffer_pos = 0;
	rax_render_acc = 0;
	rax_last[0] = rax_last[1] = 0;
}

void RaxNewFrame()
{
	Adsp2100NewFrame();
	rax.frame_cycles = 0;
}

void RaxRun(INT32 nCycles)
{
	INT32 todo = nCycles - rax.frame_cycles;

	while (todo > 0) {
		INT32 seg = todo;
		if (rax.autobuf_on && rax.irq_countdown < seg) seg = rax.irq_countdown;
		if (rax.dma_countdown >= 0 && rax.dma_countdown < seg) seg = rax.dma_countdown;
		if (seg < 1) seg = 1;

		INT32 ran = Adsp2100Run(seg);
		if (ran <= 0) ran = 1;

		todo -= ran;
		rax.frame_cycles += ran;

		if (rax.dma_countdown >= 0) {
			rax.dma_countdown -= ran;
			if (rax.dma_countdown <= 0) {
				rax.dma_countdown = -1;
				dma_done();
			}
		}

		if (rax.autobuf_on) {
			rax.irq_countdown -= ran;
			while (rax.autobuf_on && rax.irq_countdown <= 0) {
				rax.irq_countdown += rax.irq_period;
				rax_buffer_irq();
			}
		}
	}
}

INT32 RaxTotalCycles()
{
	return rax.frame_cycles;
}

void RaxUpdate(INT16 *pSoundBuf, INT32 nLen)
{
	// The DAC samples arrive in blocks of half a buffer, so a frame gets a varying count.
	INT32 avail = rax_buffer_pos;

	if (pSoundBuf && nLen > 0 && nBurnSoundRate > 0 && rax.out_rate > 0) {
		INT64 step = ((INT64)rax.out_rate << 16) / nBurnSoundRate;

		// keep the fifo level around two blocks
		const INT32 block = rax.size / (4 * (rax.incs ? rax.incs : 1)) / 2;
		const INT32 level = avail - (INT32)((step * nLen) >> 16);
		if (level > block * 3) step += step / 128;
		else if (level < block) step -= step / 128;

		INT64 pos = rax_render_acc;
		for (INT32 i = 0; i < nLen; i++, pos += step) {
			INT32 idx = (INT32)(pos >> 16), frac = (INT32)(pos & 0xffff);
			for (INT32 c = 0; c < 2; c++) {
				INT32 a, b;
				if (idx < avail) {
					a = rax_buffer[idx * 2 + c];
					b = (idx + 1 < avail) ? rax_buffer[(idx + 1) * 2 + c] : a;
				} else {
					a = b = rax_last[c];
				}
				INT32 s = pSoundBuf[i * 2 + c] + a + (((b - a) * frac) >> 16);
				pSoundBuf[i * 2 + c] = BURN_SND_CLIP(s);
			}
		}

		INT32 used = (INT32)(pos >> 16);
		if (used > avail) used = avail;
		rax_render_acc = (used == avail) ? 0 : (INT32)(pos - ((INT64)used << 16));
		if (rax_render_acc > 0xffff) rax_render_acc = 0;
		if (avail > 0) {
			rax_last[0] = rax_buffer[(avail - 1) * 2 + 0];
			rax_last[1] = rax_buffer[(avail - 1) * 2 + 1];
		}
		memmove(rax_buffer, rax_buffer + used * 2, (avail - used) * 2 * sizeof(INT16));
		rax_buffer_pos = avail - used;
	} else {
		rax_buffer_pos = 0;
		rax_render_acc = 0;
	}
}

void RaxScan(INT32 nAction, INT32 *)
{
	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(rax_pram, 0x4000 * sizeof(UINT32), "RAX program RAM");
		ScanVar(rax_dram, 0x2000 * 5 * sizeof(UINT16), "RAX data RAM");
		ScanVar(rax_iram, 0x2000 * sizeof(UINT16), "RAX internal RAM");
	}

	if (nAction & ACB_DRIVER_DATA) {
		Adsp2100Scan(nAction);
		ScanVar(&rax, sizeof(rax), "RAX");

		if (nAction & ACB_WRITE) {
			update_data_ram_bank();
			rax_buffer_pos = 0;
			rax_render_acc = 0;
		}
	}
}

// main cpu side
void RaxDataWrite(UINT16 data)
{
	rax.data_in = data;
	Adsp2100SetIRQLine(ADSP2181_IRQL2, CPU_IRQSTATUS_ACK);	// (IRQL0)
}

UINT16 RaxDataRead()
{
	rax.pf0 = 1;
	return rax.data_out;
}
