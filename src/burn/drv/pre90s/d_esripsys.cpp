// FinalBurn Neo Entertainment Sciences RIP hardware driver module
// Based on MAME driver by Philip Bennett

#include "tiles_generic.h"
#include "m6809_intf.h"
#include "esrip.h"
#include "6840ptm.h"
#include "tms5220.h"
#include "dac.h"
#include "burn_gun.h"

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvGameROM;
static UINT8 *DrvFrameROM;
static UINT8 *DrvSoundROM;
static UINT8 *DrvSoundData;
static UINT8 *DrvRipPROM;
static UINT8 *DrvScalePROM;
static UINT8 *DrvGfxROM[3]; // 4bpp, 8bpp left, 8bpp right
static UINT8 *DrvNVRAM;
static UINT8 *DrvShareRAM;
static UINT8 *DrvPalRAM;
static UINT8 *DrvSoundRAM;
static UINT8 *DrvFDTRAM[2]; // figure data table
static UINT8 *DrvLineBuf[2];

static UINT32 *DrvPalette;
static UINT8 DrvRecalc;

static UINT8 *scale_table;
static UINT16 *fig_scale_table;

// game cpu i/o
static UINT8 g_iodata;
static UINT8 g_ioaddr;
static UINT8 g_status;
static UINT8 coin_latch;
static UINT8 keypad_status;
static UINT8 io_firq_status;
static UINT8 cmos_ram_a2_0;
static UINT8 cmos_ram_a10_3;

// game cpu <-> sound cpu
static UINT8 u56a;
static UINT8 u56b;
static UINT8 g_to_s_latch1;
static UINT8 g_to_s_latch2;
static UINT8 s_to_g_latch1;
static UINT8 s_to_g_latch2;
static UINT8 dac_msb;
static UINT8 dac_vol;
static UINT16 dac_data;

// video
static UINT8 f_status;
static UINT8 fasel;
static UINT8 fbsel;
static UINT8 frame_vbl;
static UINT8 line_select;
static UINT8 video_firq;
static UINT8 video_firq_en;
static UINT8 bg_intensity;

static INT32 scanline;
static INT32 hblank;

static INT32 nExtraCycles[4];
static INT32 skip_tests; // frames after reset

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[8];
static UINT8 DrvJoy4[8];
static UINT8 DrvInputs[4];
static UINT8 DrvDips[1];
static UINT8 DrvReset;

static INT16 Analog[2];

#define CPU_CLOCK	2000000
#define RIP_CLOCK	10000000
#define PIXEL_CLOCK	12500000

#define HTOTAL		655
#define VTOTAL		404
#define VBSTART		384

enum { CPU_GAME = 0, CPU_FRAME, CPU_SOUND };

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}
static struct BurnInputInfo TurbosubInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 5,	"p1 coin"	},
	A("P1 Stick X",			BIT_ANALOG_REL,	&Analog[0],		"p1 x-axis"	),
	A("P1 Stick Y",			BIT_ANALOG_REL,	&Analog[1],		"p1 y-axis"	),
	{"P1 Fire",				BIT_DIGITAL,	DrvJoy4 + 3,	"p1 fire 1"	},
	{"P1 Neutralizer",		BIT_DIGITAL,	DrvJoy4 + 2,	"p1 fire 2"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 4,	"p2 coin"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Keypad 0",			BIT_DIGITAL,	DrvJoy1 + 0,	"keyb_numpad0"	},
	{"Keypad 1",			BIT_DIGITAL,	DrvJoy1 + 1,	"keyb_numpad1"	},
	{"Keypad 2",			BIT_DIGITAL,	DrvJoy1 + 2,	"keyb_numpad2"	},
	{"Keypad 3",			BIT_DIGITAL,	DrvJoy1 + 3,	"keyb_numpad3"	},
	{"Keypad 4",			BIT_DIGITAL,	DrvJoy1 + 4,	"keyb_numpad4"	},
	{"Keypad 5",			BIT_DIGITAL,	DrvJoy1 + 5,	"keyb_numpad5"	},
	{"Keypad 6",			BIT_DIGITAL,	DrvJoy2 + 0,	"keyb_numpad6"	},
	{"Keypad 7",			BIT_DIGITAL,	DrvJoy2 + 1,	"keyb_numpad7"	},
	{"Keypad 8",			BIT_DIGITAL,	DrvJoy2 + 2,	"keyb_numpad8"	},
	{"Keypad 9",			BIT_DIGITAL,	DrvJoy2 + 3,	"keyb_numpad9"	},
	{"Keypad * (Menu)",		BIT_DIGITAL,	DrvJoy2 + 4,	"diag"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};

STDINPUTINFO(Turbosub)

static struct BurnInputInfo Turbosubb8InputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 5,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy4 + 0,	"p1 start"	},
	A("P1 Stick X",			BIT_ANALOG_REL,	&Analog[0],		"p1 x-axis"	),
	A("P1 Stick Y",			BIT_ANALOG_REL,	&Analog[1],		"p1 y-axis"	),
	{"P1 Fire",				BIT_DIGITAL,	DrvJoy4 + 3,	"p1 fire 1"	},
	{"P1 Neutralizer",		BIT_DIGITAL,	DrvJoy4 + 2,	"p1 fire 2"	},
	{"P1 Button 3",			BIT_DIGITAL,	DrvJoy4 + 4,	"p1 fire 3"	},
	{"P1 Button 4",			BIT_DIGITAL,	DrvJoy4 + 5,	"p1 fire 4"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 4,	"p2 coin"	},
	{"P2 Start",			BIT_DIGITAL,	DrvJoy4 + 1,	"p2 start"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Keypad 0",			BIT_DIGITAL,	DrvJoy1 + 0,	"keyb_numpad0"	},
	{"Keypad 1",			BIT_DIGITAL,	DrvJoy1 + 1,	"keyb_numpad1"	},
	{"Keypad 2",			BIT_DIGITAL,	DrvJoy1 + 2,	"keyb_numpad2"	},
	{"Keypad 3",			BIT_DIGITAL,	DrvJoy1 + 3,	"keyb_numpad3"	},
	{"Keypad 4",			BIT_DIGITAL,	DrvJoy1 + 4,	"keyb_numpad4"	},
	{"Keypad 5",			BIT_DIGITAL,	DrvJoy1 + 5,	"keyb_numpad5"	},
	{"Keypad 6",			BIT_DIGITAL,	DrvJoy2 + 0,	"keyb_numpad6"	},
	{"Keypad 7",			BIT_DIGITAL,	DrvJoy2 + 1,	"keyb_numpad7"	},
	{"Keypad 8",			BIT_DIGITAL,	DrvJoy2 + 2,	"keyb_numpad8"	},
	{"Keypad 9",			BIT_DIGITAL,	DrvJoy2 + 3,	"keyb_numpad9"	},
	{"Keypad * (Menu)",		BIT_DIGITAL,	DrvJoy2 + 4,	"diag"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};
#undef A

STDINPUTINFO(Turbosubb8)

static struct BurnDIPInfo TurbosubDIPList[] = {
	DIP_OFFSET(0x12)
	{0x00, 0xff, 0xff, 0x01, NULL						},

	{0   , 0xfe, 0   ,    2, "Startup Tests (Fake)"		},
	{0x00, 0x01, 0x01, 0x01, "Skip"						},
	{0x00, 0x01, 0x01, 0x00, "Run"						},
};

STDDIPINFO(Turbosub)

static struct BurnDIPInfo Turbosubb8DIPList[] = {
	DIP_OFFSET(0x16)
	{0x00, 0xff, 0xff, 0x01, NULL						},

	{0   , 0xfe, 0   ,    2, "Startup Tests (Fake)"		},
	{0x00, 0x01, 0x01, 0x01, "Skip"						},
	{0x00, 0x01, 0x01, 0x00, "Run"						},
};

STDDIPINFO(Turbosubb8)

// these don't have the long tests, holding * at reset locks them up
static struct BurnDIPInfo Turbosubc6DIPList[] = {
	DIP_OFFSET(0x12)
	{0x00, 0xff, 0xff, 0x00, NULL						},
};

STDDIPINFO(Turbosubc6)

static void update_rip_status()
{
	// 0: /VBLANK, 1: /HBLANK, 2: 1/2SEL, 3: /FIG (from the processor), 4: /FBSEL, 5: VO, 7: /FDONE
	esrip_set_status(((scanline < VBSTART) ? 0x01 : 0) | (hblank ? 0 : 0x02) | (line_select << 2) | (fbsel << 4) | ((scanline & 1) << 5) | (f_status & 0x80));
}

static void game_bankswitch()
{
	M6809MapMemory(DrvGameROM + 0x10000 + (g_status & 3) * 0x8000,	0x6000, 0xdfff, MAP_ROM);
}

static void game_status_write(UINT8 data)
{
	g_status = data;

	game_bankswitch();

	M6809SetIRQLine(CPU_FRAME, M6809_FIRQ_LINE, (data & 0x10) ? CPU_IRQSTATUS_NONE : CPU_IRQSTATUS_ACK);
	M6809SetIRQLine(CPU_FRAME, CPU_IRQLINE_NMI, (data & 0x80) ? CPU_IRQSTATUS_NONE : CPU_IRQSTATUS_ACK);

	esripSetRESETLine((data & 0x40) ? 0 : 1);

	if (~data & 0x20) {
		M6809SetIRQLine(M6809_IRQ_LINE, CPU_IRQSTATUS_NONE); // vblank irq ack
	}
}

static UINT8 game_io_read()
{
	switch (g_ioaddr & 0x7f)
	{
		case 0x00:
			return s_to_g_latch2 & 0x3f;

		case 0x03:
			return s_to_g_latch1;

		case 0x05:
			return DrvNVRAM[(cmos_ram_a10_3 << 3) | (cmos_ram_a2_0 & 3)];

		case 0x08: {
			UINT8 ret = DrvInputs[1] | keypad_status;
			keypad_status = 0;
			io_firq_status = 0;
			return ret;
		}

		case 0x09:
			return DrvInputs[0];

		case 0x0a: {
			UINT8 ret = coin_latch | (DrvInputs[2] & 0x30);
			coin_latch = 0;
			io_firq_status = 0;
			return ret;
		}

		case 0x10:
			return DrvInputs[3];

		case 0x11:
			return BurnGunReturnX(0);

		case 0x12:
			return 0xff - BurnGunReturnY(0);

		case 0x16:
			return io_firq_status;
	}

	return 0xff; // 0x50-0x5e: MSM5832 real time clock (not present)
}

static void game_io_write(UINT8 address)
{
	g_ioaddr = address;

	if (g_ioaddr & 0x80) return; // output disabled

	switch (g_ioaddr)
	{
		case 0x00:
			g_to_s_latch1 = g_iodata;
		return;

		case 0x02:
			M6809SetIRQLine(CPU_SOUND, CPU_IRQLINE_NMI, (g_iodata & 4) ? CPU_IRQSTATUS_NONE : CPU_IRQSTATUS_ACK);

			if (~g_to_s_latch2 & g_iodata & 1) {
				u56a = 1;
				M6809SetIRQLine(CPU_SOUND, M6809_IRQ_LINE, CPU_IRQSTATUS_ACK);
			}

			if (g_iodata & 2) {
				u56b = 0;
			}

			g_to_s_latch2 = g_iodata;
		return;

		case 0x04:
			DrvNVRAM[(cmos_ram_a10_3 << 3) | (cmos_ram_a2_0 & 3)] = g_iodata;
		return;

		case 0x06:
			cmos_ram_a10_3 = g_iodata;
		return;

		case 0x07:
			cmos_ram_a2_0 = g_iodata;
		return;

		case 0x15:
			video_firq_en = g_iodata & 1;
		return;
	}
}

static void game_write(UINT16 address, UINT8 data)
{
	if (address == 0x4300) {
		bg_intensity = data & 0x0f;
		return;
	}

	switch (address & 0xfc00)
	{
		case 0x4800:
			game_status_write(data);
		return;

		case 0x4c00:
			g_iodata = data;
		return;

		case 0x5000:
			game_io_write(data);
		return;
	}
}

static UINT8 game_read(UINT16 address)
{
	switch (address & 0xfc00)
	{
		case 0x4800:
			return ((scanline < VBSTART) ? 0x80 : 0) | ((esrip_get_status() & 0x04) << 4) | (f_status & 0x2f);

		case 0x4c00:
			return game_io_read();
	}

	return 0;
}

static void frame_write(UINT16 address, UINT8 data)
{
	if ((address & 0xf000) == 0x4000) {
		DrvFDTRAM[fasel ^ 1][address & 0xfff] = data;
		return;
	}

	switch (address)
	{
		case 0x6000:
			f_status = data;
			update_rip_status();
		return;

		case 0x8000: // swap the figure data tables
			fasel ^= 1;
			fbsel ^= 1;
			frame_vbl = 1;
			update_rip_status();
		return;
	}
}

static UINT8 frame_read(UINT16 address)
{
	if ((address & 0xf000) == 0x4000) {
		return DrvFDTRAM[fasel ^ 1][address & 0xfff];
	}

	if (address == 0x6000) {
		UINT8 rip = esrip_get_status();

		return ((scanline < VBSTART) ? 0x80 : 0) | (fbsel << 6) | (frame_vbl << 5) | (rip & 0x18) | ((rip >> 5) & 0x02) | (rip >> 7);
	}

	return 0;
}

static UINT16 rip_fdt_read(UINT16 offset)
{
	UINT8 *ram = &DrvFDTRAM[fasel][(offset & 0x7ff) << 1];

	return (ram[0] << 8) | ram[1];
}

static void rip_fdt_write(UINT16 offset, UINT16 data)
{
	UINT8 *ram = &DrvFDTRAM[fasel][(offset & 0x7ff) << 1];

	ram[0] = data >> 8;
	ram[1] = data & 0xff;
}

static void sound_bankswitch()
{
	// speech data is in the upper half of the roms
	INT32 bank = (s_to_g_latch2 & 0x20) ? 0x2000 : 0;

	M6809MapMemory(DrvSoundData + 0x0000 + bank,	0x8000, 0x9fff, MAP_ROM);
	M6809MapMemory(DrvSoundData + 0x4000 + bank,	0xa000, 0xbfff, MAP_ROM);
	M6809MapMemory(DrvSoundData + 0x8000 + bank,	0xc000, 0xdfff, MAP_ROM);
}

static void sync_ptm()
{
	INT32 cyc = M6809TotalCycles(CPU_SOUND) - ptm6840TotalCycles();
	if (cyc > 0) {
		ptm6840Run(cyc);
	}
}

static void ptm_irq(INT32 state)
{
	M6809SetIRQLine(CPU_SOUND, M6809_FIRQ_LINE, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static void dac_update()
{
	// 10 bit dac, with another 8 bit dac for the volume
	DACWrite16(0, ((dac_data - 0x200) * 64 * dac_vol) / 256);
}

static void sound_write(UINT16 address, UINT8 data)
{
	if ((address & 0xfff8) == 0x2020) {
		sync_ptm();
		ptm6840_write(address & 7, data);
		return;
	}

	switch (address)
	{
		case 0x2008:
			tms5220_write(data);
		return;

		case 0x200a:
			dac_msb = data & 3;
		return;

		case 0x200b:
			dac_data = (dac_msb << 8) | data;
			dac_update();
		return;

		case 0x200c:
			dac_vol = data;
			dac_update();
		return;

		case 0x200e:
			s_to_g_latch1 = data;
		return;

		case 0x200f:
			if (s_to_g_latch2 & 0x40) {
				u56a = 0;
				M6809SetIRQLine(M6809_IRQ_LINE, CPU_IRQSTATUS_NONE);
			}

			if (~s_to_g_latch2 & data & 0x80) {
				u56b = 1;
			}

			s_to_g_latch2 = data;
			sound_bankswitch();
		return;
	}
}

static UINT8 sound_read(UINT16 address)
{
	if ((address & 0xfff8) == 0x2020) {
		sync_ptm();
		return ptm6840_read(address & 7);
	}

	switch (address)
	{
		case 0x2008: {
			UINT8 status = tms5220_status();
			status = ((status & 0x80) >> 5) | ((status & 0x40) >> 5) | ((status & 0x20) >> 5);
			return (tms5220_ready() ? 0 : 0x80) | (tms5220_irq() ? 0 : 0x40) | status;
		}

		case 0x2009:
			return 0xff;

		case 0x200e:
			return g_to_s_latch1;

		case 0x200f:
			return (g_to_s_latch2 & 0xfc) | (u56b << 1) | u56a;
	}

	return 0;
}

static void create_scale_tables()
{
	// for each scale and position, does the shrink / stretch logic skip this pixel?
	for (INT32 i = 0; i < 64; i++)
	{
		for (INT32 j = 1; j < 65; j++)
		{
			// each scale bit picks the positions with a given number of trailing zeroes
			INT32 skip = 0;

			for (INT32 k = 0; k < 6; k++) {
				if ((i & (0x20 >> k)) && (j & ((2 << k) - 1)) == (1 << k)) skip = 1;
			}

			scale_table[i * 64 + j - 1] = skip;
		}
	}

	// length of a stretched figure
	for (INT32 i = 0; i < 1024; i++)
	{
		for (INT32 scale = 0; scale < 64; scale++)
		{
			INT32 input = i + 1;
			INT32 scaled = 0;

			while (input)
			{
				if (scale_table[scale * 64 + (scaled & 0x3f)] == 0) input--;

				scaled++;
			}

			fig_scale_table[i * 64 + scale] = scaled - 1;
		}
	}
}

static inline void draw_pixel(UINT8 *buf, UINT32 pos, UINT8 color, UINT8 priority, UINT8 intensity)
{
	if (pos < 512 && priority > buf[0x400 + pos])
	{
		buf[0x000 + pos] = color;
		buf[0x200 + pos] = intensity;
		buf[0x400 + pos] = priority;
	}
}

// draws one line of a figure, from the middle to both sides
static INT32 draw_figure(INT32 l, INT32 r, INT32 fig, INT32 attr, INT32 addr, INT32 col, INT32 x_scale, INT32 bank)
{
	UINT8 *buf = DrvLineBuf[line_select];

	UINT8 priority = attr & 0xff;
	UINT8 intensity = (attr >> 8) & 0x0f;
	INT32 flip = x_scale & 0x80;
	INT32 stretch = x_scale & 0x40;
	UINT8 *scale = scale_table + (x_scale & 0x3f) * 64;

	addr = (addr ^ (bank * 0x8000)) & 0xffff;
	col <<= 4;

	// number of pixels to draw / 2 - 1
	if (stretch) {
		fig = fig_scale_table[fig * 64 + (x_scale & 0x3f)];
	}

	UINT8 *rom0 = (attr & 0x8000) ? DrvGfxROM[flip ? 2 : 1] : DrvGfxROM[0];
	UINT8 *rom1 = (attr & 0x8000) ? DrvGfxROM[flip ? 1 : 2] : DrvGfxROM[0];

	for (INT32 i = 0, plane = 0; i <= fig; i++)
	{
		UINT8 pix0 = rom0[plane * 0x10000 + addr];
		UINT8 pix1 = rom1[plane * 0x10000 + addr];

		if (attr & 0x8000) // 8bpp
		{
			if (pix0 != 0xff) draw_pixel(buf, l, pix0, priority, intensity);
			if (pix1 != 0xff) draw_pixel(buf, r, pix1, priority, intensity);
		}
		else
		{
			if (flip) pix0 &= 0x0f; else pix0 >>= 4;
			if (flip) pix1 >>= 4;   else pix1 &= 0x0f;

			if (pix0 != 0x0f) draw_pixel(buf, l, col | pix0, priority, intensity);
			if (pix1 != 0x0f) draw_pixel(buf, r, col | pix1, priority, intensity);
		}

		INT32 skip = scale[i & 0x3f];

		if (stretch || skip) {
			l--;
			r++;
		}

		if (!stretch || !skip) {
			if (++plane == 4) {
				plane = 0;
				addr = (addr + 1) & 0xffff;
			}
		}
	}

	return fig + 1;
}

static void draw_scanline(INT32 line)
{
	UINT8 *buf = DrvLineBuf[line_select ^ 1];
	UINT16 *dst = pTransDraw + line * nScreenWidth;

	for (INT32 x = 0; x < 512; x++)
	{
		UINT8 *pal = &DrvPalRAM[buf[x]];

		dst[x] = (buf[0x200 + x] << 12) | ((pal[0x000] & 0x0f) << 8) | ((pal[0x100] & 0x0f) << 4) | (pal[0x200] & 0x0f);
	}

	// cleared as it's scanned out
	memset (buf + 0x000, 0xff, 0x200);
	memset (buf + 0x200, bg_intensity, 0x200);
	memset (buf + 0x400, 0x00, 0x200);
}

static INT32 DrvDoReset()
{
	memset (AllRam, 0, RamEnd - AllRam);

	g_iodata = g_ioaddr = g_status = 0;
	coin_latch = 0;
	keypad_status = 0;
	io_firq_status = 0;
	cmos_ram_a2_0 = cmos_ram_a10_3 = 0;

	u56a = u56b = 0;
	g_to_s_latch1 = g_to_s_latch2 = 0;
	s_to_g_latch1 = s_to_g_latch2 = 0;
	dac_msb = 0;
	dac_vol = 0;
	dac_data = 0x200;

	f_status = 0;
	fasel = 0;
	fbsel = 1;
	frame_vbl = 0;
	line_select = 0;
	video_firq = 0;
	video_firq_en = 0;
	bg_intensity = 0;
	scanline = 0;
	hblank = 0;

	M6809Open(CPU_GAME);
	game_bankswitch();
	M6809Reset();
	M6809Close();

	M6809Open(CPU_FRAME);
	M6809Reset();
	M6809Close();

	M6809Open(CPU_SOUND);
	sound_bankswitch();
	M6809Reset();
	ptm6840_reset();
	tms5220_reset();
	DACReset();
	M6809Close();

	esripReset();
	esripSetRESETLine(0);
	esrip_set_hblank(0);
	update_rip_status();

	skip_tests = 120;

	DrvInputs[0] = 0xff;
	DrvInputs[1] = 0xdf;
	DrvInputs[2] = 0x00;
	DrvInputs[3] = 0xff;

	memset (nExtraCycles, 0, sizeof(nExtraCycles));

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvGameROM			= Next; Next += 0x030000;
	DrvFrameROM			= Next; Next += 0x010000;
	DrvSoundROM			= Next; Next += 0x010000;
	DrvSoundData		= Next; Next += 0x00c000;
	DrvRipPROM			= Next; Next += 0x000e00;
	DrvScalePROM		= Next; Next += 0x000200;
	DrvGfxROM[0]		= Next; Next += 0x040000;
	DrvGfxROM[1]		= Next; Next += 0x040000;
	DrvGfxROM[2]		= Next; Next += 0x040000;

	scale_table			= Next; Next += 0x001000;
	fig_scale_table		= (UINT16*)Next; Next += 0x010000 * sizeof(UINT16);

	DrvPalette			= (UINT32*)Next; Next += 0x10000 * sizeof(UINT32);

	DrvNVRAM			= Next; Next += 0x000800;

	AllRam				= Next;

	DrvShareRAM			= Next; Next += 0x004000;
	DrvPalRAM			= Next; Next += 0x000300;
	DrvSoundRAM			= Next; Next += 0x001000;
	DrvFDTRAM[0]		= Next; Next += 0x001000;
	DrvFDTRAM[1]		= Next; Next += 0x001000;
	DrvLineBuf[0]		= Next; Next += 0x000600; // color, intensity, priority
	DrvLineBuf[1]		= Next; Next += 0x000600;

	RamEnd				= Next;

	MemEnd				= Next;

	return 0;
}

static INT32 DrvLoadRoms()
{
	struct BurnRomInfo ri;
	INT32 count[16];
	UINT8 *tmp = (UINT8*)BurnMalloc(0x8000);

	memset (count, 0, sizeof(count));

	for (INT32 i = 0; !BurnDrvGetRomInfo(&ri, i); i++)
	{
		INT32 type = ri.nType & 0x0f;
		INT32 n = count[type]++;

		if (type == 0) continue;

		if (BurnLoadRom(tmp, i, 1)) {
			BurnFree(tmp);
			return 1;
		}

		switch (type)
		{
			case 1: // each half goes to a different bank
				memcpy (DrvGameROM + 0x10000 + (n / 4) * 0x10000 + (n & 3) * 0x2000, tmp + 0x0000, 0x2000);
				memcpy (DrvGameROM + 0x18000 + (n / 4) * 0x10000 + (n & 3) * 0x2000, tmp + 0x2000, 0x2000);
			break;

			case 2: // lower half is not mapped
				memcpy (DrvGameROM + 0x0e000, tmp + 0x2000, 0x2000);
			break;

			case 3:
				memcpy (DrvFrameROM + 0x10000 - ri.nLen, tmp, ri.nLen);
			break;

			case 4:
				memcpy (DrvRipPROM + n * 0x200, tmp, 0x200);
			break;

			case 5:
				memcpy (DrvSoundROM + 0x10000 - ri.nLen, tmp, ri.nLen);
			break;

			case 6:
				memcpy (DrvSoundData + n * 0x4000, tmp, 0x4000);
			break;

			case 7:
			case 8:
			case 9: {
				UINT8 *dst = DrvGfxROM[type - 7] + (n & 3) * 0x10000 + (n / 4) * 0x4000;

				memcpy (dst, tmp, 0x4000);
				if (ri.nLen == 0x8000) { // some sets have these in 27256s
					memcpy (dst + 0x8000, tmp + 0x4000, 0x4000);
				}
			}
			break;

			case 10:
				memcpy (DrvScalePROM, tmp, 0x200);
			break;
		}
	}

	BurnFree(tmp);

	return 0;
}

// factory settings with a calibrated stick, without this the game wants to be set up with the keypad first
static const UINT8 default_cmos[0x100] = {
	0x54, 0x53, 0x43, 0x41, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xfe, 0x02, 0xff, 0x00, 0x00, 0x00,
	0x00, 0xa6, 0x5a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x46, 0x78, 0x01, 0x02, 0x00, 0x10, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
	0x15, 0x00, 0x47, 0x48, 0x5f, 0x00, 0x00, 0x14, 0x55, 0x52, 0x4e, 0x45, 0x00, 0x00, 0x14, 0x40,
	0x57, 0x4b, 0x55, 0x00, 0x00, 0x14, 0x35, 0x43, 0x50, 0x55, 0x00, 0x00, 0x13, 0x90, 0x4c, 0x52,
	0x53, 0x00, 0x00, 0x02, 0x40, 0x53, 0x55, 0x52, 0x00, 0x00, 0x02, 0x35, 0x4a, 0x45, 0x46, 0x00,
	0x00, 0x02, 0x25, 0x44, 0x46, 0x5f, 0x00, 0x00, 0x01, 0x95, 0x55, 0x4c, 0x52, 0x00, 0x00, 0x01,
	0x90, 0x53, 0x54, 0x56, 0x00, 0x01, 0x01, 0x2c, 0x03, 0x20, 0x00, 0x0a, 0x00, 0x0a, 0x00, 0x03,
	0x00, 0x03, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

static void DrvDefaultNVRAM(char revision)
{
	UINT16 sum = 0;

	for (INT32 i = 0; i < 0x100; i++) {
		DrvNVRAM[i << 3] = default_cmos[i];
	}

	DrvNVRAM[0x03 << 3] = revision;

	if (revision == '6') {
		DrvNVRAM[0xc0 << 3] = 0x01;
		DrvNVRAM[0xc2 << 3] = 0x03;
	}

	for (INT32 i = 0; i < 0x800; i++) {
		sum += DrvNVRAM[i];
	}

	DrvNVRAM[(0xfe << 3) | 3] = sum >> 8;
	DrvNVRAM[(0xff << 3) | 3] = sum & 0xff;
}

static INT32 CommonInit(char revision)
{
	BurnAllocMemIndex();

	if (DrvLoadRoms()) return 1;

	create_scale_tables();

	M6809Init(CPU_GAME);
	M6809Open(CPU_GAME);
	M6809MapMemory(DrvShareRAM,				0x0000, 0x3fff, MAP_RAM);
	M6809MapMemory(DrvPalRAM,				0x4000, 0x42ff, MAP_RAM);
	M6809MapMemory(DrvGameROM + 0xe000,		0xe000, 0xffff, MAP_ROM);
	M6809SetWriteHandler(game_write);
	M6809SetReadHandler(game_read);
	M6809Close();

	M6809Init(CPU_FRAME);
	M6809Open(CPU_FRAME);
	M6809MapMemory(DrvShareRAM,				0x0000, 0x3fff, MAP_RAM);
	M6809MapMemory(DrvFrameROM + 0xc000,	0xc000, 0xffff, MAP_ROM);
	M6809SetWriteHandler(frame_write);
	M6809SetReadHandler(frame_read);
	M6809Close();

	M6809Init(CPU_SOUND);
	M6809Open(CPU_SOUND);
	M6809MapMemory(DrvSoundRAM,				0x0000, 0x0fff, MAP_RAM);
	M6809MapMemory(DrvSoundROM + 0xe000,	0xe000, 0xffff, MAP_ROM);
	M6809SetWriteHandler(sound_write);
	M6809SetReadHandler(sound_read);
	M6809Close();

	esripInit(DrvRipPROM, DrvScalePROM, rip_fdt_read, rip_fdt_write, draw_figure);

	BurnSetRefreshRate((double)PIXEL_CLOCK / (HTOTAL * VTOTAL));

	ptm6840_init(CPU_CLOCK);
	ptm6840_set_irqcb(ptm_irq);

	DACInit(0, 0, 0, M6809TotalCycles, CPU_CLOCK);
	DACSetRoute(0, 1.00, BURN_SND_ROUTE_BOTH);
	DACDCBlock(1);

	tms5220_init(640000, M6809TotalCycles, CPU_CLOCK);
	tms5220_volume(0.50);

	GenericTilesInit();

	BurnGunInit(1, false); // the game draws its own sight

	if (revision) {
		DrvDefaultNVRAM(revision);
	}

	DrvDoReset();

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	M6809Exit();
	esripExit();
	ptm6840_exit();
	tms5220_exit();
	DACExit();

	BurnGunExit();

	BurnFreeMemIndex();

	return 0;
}

static void DrvPaletteInit()
{
	// 4 bit intensity * 4 bits per gun
	for (INT32 i = 0; i < 0x10000; i++)
	{
		INT32 r = ((i >> 8) & 0x0f) * (i >> 12) * 255 / 225;
		INT32 g = ((i >> 4) & 0x0f) * (i >> 12) * 255 / 225;
		INT32 b = ((i >> 0) & 0x0f) * (i >> 12) * 255 / 225;

		DrvPalette[i] = BurnHighCol(r, g, b, 0);
	}
}

static INT32 DrvDraw()
{
	if (DrvRecalc) {
		DrvPaletteInit();
		DrvRecalc = 0;
	}

	BurnTransferCopy(DrvPalette);

	return 0;
}

static void DrvMakeInputs()
{
	UINT8 last[3] = { DrvInputs[0], DrvInputs[1], DrvInputs[2] };

	DrvInputs[0] = 0xff;
	DrvInputs[1] = 0xff & ~0x20; // latched keypad irq
	DrvInputs[2] = 0x00;
	DrvInputs[3] = 0xff;

	for (INT32 i = 0; i < 8; i++) {
		DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
		DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
		DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
		DrvInputs[3] ^= (DrvJoy4[i] & 1) << i;
	}

	if (skip_tests) { // holding * at reset skips the (long) hardware tests
		skip_tests--;
		if (DrvDips[0] & 1) DrvInputs[1] &= ~0x10;
	}

	BurnGunMakeInputs(0, Analog[0], Analog[1]);

	// a key or coin going down causes a firq
	if ((last[0] & ~DrvInputs[0]) || (last[1] & ~DrvInputs[1])) {
		io_firq_status |= 2;
		keypad_status |= 0x20;
		M6809SetIRQLine(CPU_GAME, M6809_FIRQ_LINE, CPU_IRQSTATUS_HOLD);
	}

	if (~last[2] & DrvInputs[2]) {
		io_firq_status |= 2;
		coin_latch = DrvInputs[2] << 2;
		M6809SetIRQLine(CPU_GAME, M6809_FIRQ_LINE, CPU_IRQSTATUS_HOLD);
	}
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset();
	}

	M6809NewFrame();
	esripNewFrame();
	ptm6840NewFrame();

	DrvMakeInputs();

	const INT32 nPixels = HTOTAL * VTOTAL;
	const INT32 nCyclesTotal[4] = { (INT32)((INT64)CPU_CLOCK * nPixels / PIXEL_CLOCK), (INT32)((INT64)CPU_CLOCK * nPixels / PIXEL_CLOCK), (INT32)((INT64)CPU_CLOCK * nPixels / PIXEL_CLOCK), (INT32)((INT64)RIP_CLOCK * nPixels / PIXEL_CLOCK) };

	M6809Idle(CPU_GAME,		nExtraCycles[0]);
	M6809Idle(CPU_FRAME,	nExtraCycles[1]);
	M6809Idle(CPU_SOUND,	nExtraCycles[2]);
	esripIdle(nExtraCycles[3]);
	ptm6840Idle(nExtraCycles[2]);

	for (scanline = 0; scanline < VTOTAL; scanline++)
	{
		// start of the line: show the previous one and swap the line buffers
		hblank = 0;
		esrip_set_hblank(0);

		if (scanline > 0 && scanline <= VBSTART) {
			draw_scanline(scanline - 1);
		}

		line_select ^= 1;

		if (scanline == VBSTART) {
			M6809SetIRQLine(CPU_GAME, M6809_IRQ_LINE, CPU_IRQSTATUS_ACK);
			frame_vbl = 0;
		}

		update_rip_status();

		// the cpus talk to each other all the time: 8 slices for the visible part of the line, 2 for hblank
		for (INT32 slice = 1; slice <= 10; slice++)
		{
			INT32 pixels = scanline * HTOTAL + ((slice <= 8) ? (slice * 64) : (slice == 9) ? 584 : HTOTAL);
			INT32 target = pixels * 4 / 25; // 2MHz / 12.5MHz
			INT32 cyc;

			cyc = target - M6809TotalCycles(CPU_GAME);
			if (cyc > 0) M6809Run(CPU_GAME, cyc);

			cyc = target - M6809TotalCycles(CPU_FRAME);
			if (cyc > 0) M6809Run(CPU_FRAME, cyc);

			cyc = pixels * 4 / 5 - esripTotalCycles(); // 10MHz / 12.5MHz
			if (cyc > 0) esripRun(cyc);

			cyc = target - M6809TotalCycles(CPU_SOUND);
			if (cyc > 0) M6809Run(CPU_SOUND, cyc);

			sync_ptm();

			if (slice == 8)
			{
				hblank = 1;
				esrip_set_hblank(1);
				update_rip_status();

				if (video_firq) {
					video_firq = 0;
					M6809SetIRQLine(CPU_GAME, M6809_FIRQ_LINE, CPU_IRQSTATUS_NONE);
				}

				if (video_firq_en && scanline && (scanline % 6) == 0 && scanline < VBSTART) {
					video_firq = 1;
					M6809SetIRQLine(CPU_GAME, M6809_FIRQ_LINE, CPU_IRQSTATUS_ACK);
				}
			}
		}
	}

	scanline = 0;

	if (pBurnSoundOut) {
		M6809Open(CPU_SOUND);
		DACUpdate(pBurnSoundOut, nBurnSoundLen);
		tms5220_update(pBurnSoundOut, nBurnSoundLen);
		M6809Close();
	}

	for (INT32 i = 0; i < 3; i++) {
		nExtraCycles[i] = M6809TotalCycles(i) - nCyclesTotal[i];
	}
	nExtraCycles[3] = esripTotalCycles() - nCyclesTotal[3];

	if (pBurnDraw) {
		BurnDrvRedraw();
	}

	return 0;
}

static INT32 DrvScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029743;
	}

	if (nAction & ACB_VOLATILE) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");

		M6809Scan(nAction);
		esripScan(nAction);
		ptm6840_scan(nAction);
		tms5220_scan(nAction, pnMin);
		DACScan(nAction, pnMin);
		BurnGunScan();

		SCAN_VAR(g_iodata);
		SCAN_VAR(g_ioaddr);
		SCAN_VAR(g_status);
		SCAN_VAR(coin_latch);
		SCAN_VAR(keypad_status);
		SCAN_VAR(io_firq_status);
		SCAN_VAR(cmos_ram_a2_0);
		SCAN_VAR(cmos_ram_a10_3);

		SCAN_VAR(u56a);
		SCAN_VAR(u56b);
		SCAN_VAR(g_to_s_latch1);
		SCAN_VAR(g_to_s_latch2);
		SCAN_VAR(s_to_g_latch1);
		SCAN_VAR(s_to_g_latch2);
		SCAN_VAR(dac_msb);
		SCAN_VAR(dac_vol);
		SCAN_VAR(dac_data);

		SCAN_VAR(f_status);
		SCAN_VAR(fasel);
		SCAN_VAR(fbsel);
		SCAN_VAR(frame_vbl);
		SCAN_VAR(line_select);
		SCAN_VAR(video_firq);
		SCAN_VAR(video_firq_en);
		SCAN_VAR(bg_intensity);

		SCAN_VAR(DrvInputs);
		SCAN_VAR(skip_tests);
		SCAN_VAR(nExtraCycles);
	}

	if (nAction & ACB_NVRAM) {
		ScanVar(DrvNVRAM, 0x800, "NV RAM");
	}

	if (nAction & ACB_WRITE) {
		M6809Open(CPU_GAME);
		game_bankswitch();
		M6809Close();

		M6809Open(CPU_SOUND);
		sound_bankswitch();
		M6809Close();
	}

	return 0;
}


// Turbo Sub (prototype rev. TSCA)

static struct BurnRomInfo turbosubRomDesc[] = {
	{ "turbosub.u85",	0x4000, 0xeabb9509,  2 | BRF_PRG | BRF_ESS }, //  0 Game CPU Code (Fixed)

	{ "turbosub.u82",	0x4000, 0xde32eb6f,  1 | BRF_PRG | BRF_ESS }, //  1 Game CPU Code (Banked)
	{ "turbosub.u81",	0x4000, 0x9ae09613,  1 | BRF_PRG | BRF_ESS }, //  2
	{ "turbosub.u87",	0x4000, 0xad2284f7,  1 | BRF_PRG | BRF_ESS }, //  3
	{ "turbosub.u86",	0x4000, 0x4f51e6fd,  1 | BRF_PRG | BRF_ESS }, //  4
	{ "turbosub.u80",	0x4000, 0xff2e2870,  1 | BRF_PRG | BRF_ESS }, //  5
	{ "turbosub.u79",	0x4000, 0x13680923,  1 | BRF_PRG | BRF_ESS }, //  6
	{ "turbosub.u84",	0x4000, 0x7059842d,  1 | BRF_PRG | BRF_ESS }, //  7
	{ "turbosub.u83",	0x4000, 0x31b86fc6,  1 | BRF_PRG | BRF_ESS }, //  8

	{ "turbosub.u63",	0x4000, 0x35701532,  3 | BRF_PRG | BRF_ESS }, //  9 Frame CPU Code

	{ "27s29.u29",		0x0200, 0xd580672b,  4 | BRF_PRG | BRF_ESS }, // 10 Image Processor Microcode
	{ "27s29.u28",		0x0200, 0xf7976b87,  4 | BRF_PRG | BRF_ESS }, // 11
	{ "27s29.u27",		0x0200, 0x03ebd3ea,  4 | BRF_PRG | BRF_ESS }, // 12
	{ "27s29.u21",		0x0200, 0xe232384b,  4 | BRF_PRG | BRF_ESS }, // 13
	{ "27s29.u20",		0x0200, 0x0a8e44d8,  4 | BRF_PRG | BRF_ESS }, // 14
	{ "27s29.u19",		0x0200, 0xde17e5f0,  4 | BRF_PRG | BRF_ESS }, // 15
	{ "27s29.u18",		0x0200, 0xe33ed0a4,  4 | BRF_PRG | BRF_ESS }, // 16

	{ "turbosub.u66",	0x2000, 0x8db3bcdb,  5 | BRF_PRG | BRF_ESS }, // 17 Sound CPU Code

	{ "turbosub.u69",	0x4000, 0xad04193b,  6 | BRF_SND },			// 18 Speech Data / Sound CPU Banks
	{ "turbosub.u68",	0x4000, 0x72e3d09b,  6 | BRF_SND },			// 19
	{ "turbosub.u67",	0x4000, 0xf8ae82e9,  6 | BRF_SND },			// 20

	{ "turbosub.u44",	0x4000, 0xeaa05860,  7 | BRF_GRA },			// 21 4bpp Graphics
	{ "turbosub.u49",	0x4000, 0xb4170ac2,  7 | BRF_GRA },			// 22
	{ "turbosub.u54",	0x4000, 0xbebf98d8,  7 | BRF_GRA },			// 23
	{ "turbosub.u59",	0x4000, 0x9c1f4397,  7 | BRF_GRA },			// 24
	{ "turbosub.u43",	0x4000, 0x5d76237c,  7 | BRF_GRA },			// 25
	{ "turbosub.u48",	0x4000, 0xcea4e036,  7 | BRF_GRA },			// 26
	{ "turbosub.u53",	0x4000, 0x1352d58a,  7 | BRF_GRA },			// 27
	{ "turbosub.u58",	0x4000, 0x5024d83f,  7 | BRF_GRA },			// 28
	{ "turbosub.u42",	0x4000, 0x057a1c72,  7 | BRF_GRA },			// 29
	{ "turbosub.u47",	0x4000, 0x10def494,  7 | BRF_GRA },			// 30
	{ "turbosub.u52",	0x4000, 0x070d07d6,  7 | BRF_GRA },			// 31
	{ "turbosub.u57",	0x4000, 0x5ddb0458,  7 | BRF_GRA },			// 32
	{ "turbosub.u41",	0x4000, 0x014bb06b,  7 | BRF_GRA },			// 33
	{ "turbosub.u46",	0x4000, 0x3b866e2c,  7 | BRF_GRA },			// 34
	{ "turbosub.u51",	0x4000, 0x43cdcb5c,  7 | BRF_GRA },			// 35
	{ "turbosub.u56",	0x4000, 0x6d116adf,  7 | BRF_GRA },			// 36

	{ "turbosub.u4",	0x4000, 0x08303604,  8 | BRF_GRA },			// 37 8bpp Graphics (Left)
	{ "turbosub.u14",	0x4000, 0x83b26c8d,  8 | BRF_GRA },			// 38
	{ "turbosub.u24",	0x4000, 0x6bbb6cb3,  8 | BRF_GRA },			// 39
	{ "turbosub.u34",	0x4000, 0x7b844f4a,  8 | BRF_GRA },			// 40
	{ "turbosub.u3",	0x4000, 0x825ef29c,  8 | BRF_GRA },			// 41
	{ "turbosub.u13",	0x4000, 0x350cc17a,  8 | BRF_GRA },			// 42
	{ "turbosub.u23",	0x4000, 0xb1531916,  8 | BRF_GRA },			// 43
	{ "turbosub.u33",	0x4000, 0x0d5130cb,  8 | BRF_GRA },			// 44
	{ "turbosub.u2",	0x4000, 0xa8b8c032,  8 | BRF_GRA },			// 45
	{ "turbosub.u12",	0x4000, 0xa2c4badf,  8 | BRF_GRA },			// 46
	{ "turbosub.u22",	0x4000, 0x97b7cf0e,  8 | BRF_GRA },			// 47
	{ "turbosub.u32",	0x4000, 0xb286710e,  8 | BRF_GRA },			// 48
	{ "turbosub.u1",	0x4000, 0x88b0a7a9,  8 | BRF_GRA },			// 49
	{ "turbosub.u11",	0x4000, 0x9f0ff723,  8 | BRF_GRA },			// 50
	{ "turbosub.u21",	0x4000, 0xb4122fe2,  8 | BRF_GRA },			// 51
	{ "turbosub.u31",	0x4000, 0x3fa15c78,  8 | BRF_GRA },			// 52

	{ "turbosub.u9",	0x4000, 0x9a03eadf,  9 | BRF_GRA },			// 53 8bpp Graphics (Right)
	{ "turbosub.u19",	0x4000, 0x498253b8,  9 | BRF_GRA },			// 54
	{ "turbosub.u29",	0x4000, 0x809c374f,  9 | BRF_GRA },			// 55
	{ "turbosub.u39",	0x4000, 0x3e4e0681,  9 | BRF_GRA },			// 56
	{ "turbosub.u8",	0x4000, 0x01118737,  9 | BRF_GRA },			// 57
	{ "turbosub.u18",	0x4000, 0x39fd8e57,  9 | BRF_GRA },			// 58
	{ "turbosub.u28",	0x4000, 0x0628586d,  9 | BRF_GRA },			// 59
	{ "turbosub.u38",	0x4000, 0x7d597a7e,  9 | BRF_GRA },			// 60
	{ "turbosub.u7",	0x4000, 0x50eea315,  9 | BRF_GRA },			// 61
	{ "turbosub.u17",	0x4000, 0x8a9e19e6,  9 | BRF_GRA },			// 62
	{ "turbosub.u27",	0x4000, 0x1c81a8d9,  9 | BRF_GRA },			// 63
	{ "turbosub.u37",	0x4000, 0x59f978cb,  9 | BRF_GRA },			// 64
	{ "turbosub.u6",	0x4000, 0x841e00bd,  9 | BRF_GRA },			// 65
	{ "turbosub.u16",	0x4000, 0xd3b63d81,  9 | BRF_GRA },			// 66
	{ "turbosub.u26",	0x4000, 0x867cfe32,  9 | BRF_GRA },			// 67
	{ "turbosub.u36",	0x4000, 0x0d8ebc21,  9 | BRF_GRA },			// 68

	{ "27s29.u123",		0x0200, 0xb2e8770e, 10 | BRF_GRA },			// 69 Vertical Scaling PROM
	{ "6331_snd.u2",	0x0020, 0xf1328a5e,  0 | BRF_OPT },			// 70 PLDs / PROMs (not used)
	{ "6331_rom.u74",	0x0020, 0x7b72b34e,  0 | BRF_OPT },			// 71
	{ "6331_vid.u155",	0x0020, 0x63371737,  0 | BRF_OPT },			// 72
};

STD_ROM_PICK(turbosub)
STD_ROM_FN(turbosub)

static INT32 TurbosubInit()
{
	return CommonInit('A');
}

struct BurnDriver BurnDrvTurbosub = {
	"turbosub", NULL, NULL, NULL, "1985",
	"Turbo Sub (prototype rev. TSCA)\0", NULL, "Entertainment Sciences", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, turbosubRomInfo, turbosubRomName, NULL, NULL, NULL, NULL, TurbosubInputInfo, TurbosubDIPInfo,
	TurbosubInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10000,
	512, 384, 4, 3
};


// Turbo Sub (prototype rev. TSC8)

static struct BurnRomInfo turbosubc8RomDesc[] = {
	{ "tsc8.u85",		0x4000, 0xf27d048e,  2 | BRF_PRG | BRF_ESS }, //  0 Game CPU Code (Fixed)

	{ "tsc8.u82",		0x4000, 0x059c48de,  1 | BRF_PRG | BRF_ESS }, //  1 Game CPU Code (Banked)
	{ "tsc8.u81",		0x4000, 0x3676ab4e,  1 | BRF_PRG | BRF_ESS }, //  2
	{ "tsc8.u87",		0x4000, 0x1a1c4d84,  1 | BRF_PRG | BRF_ESS }, //  3
	{ "tsc8.u86",		0x4000, 0x84ed1936,  1 | BRF_PRG | BRF_ESS }, //  4
	{ "tsc8.u80",		0x4000, 0x9c24469b,  1 | BRF_PRG | BRF_ESS }, //  5
	{ "tsc8.u79",		0x4000, 0xa547128b,  1 | BRF_PRG | BRF_ESS }, //  6
	{ "tsc8.u84",		0x4000, 0xf3b5353d,  1 | BRF_PRG | BRF_ESS }, //  7
	{ "tsc8.u83",		0x4000, 0x48ae5676,  1 | BRF_PRG | BRF_ESS }, //  8

	{ "pcb4u63.bin",	0x4000, 0x35701532,  3 | BRF_PRG | BRF_ESS }, //  9 Frame CPU Code

	{ "27s29.u29",		0x0200, 0xd580672b,  4 | BRF_PRG | BRF_ESS }, // 10 Image Processor Microcode
	{ "27s29.u28",		0x0200, 0xf7976b87,  4 | BRF_PRG | BRF_ESS }, // 11
	{ "27s29.u27",		0x0200, 0x03ebd3ea,  4 | BRF_PRG | BRF_ESS }, // 12
	{ "27s29.u21",		0x0200, 0xe232384b,  4 | BRF_PRG | BRF_ESS }, // 13
	{ "27s29.u20",		0x0200, 0x0a8e44d8,  4 | BRF_PRG | BRF_ESS }, // 14
	{ "27s29.u19",		0x0200, 0xde17e5f0,  4 | BRF_PRG | BRF_ESS }, // 15
	{ "27s29.u18",		0x0200, 0xe33ed0a4,  4 | BRF_PRG | BRF_ESS }, // 16

	{ "mem6u66.bin",	0x4000, 0x5091bf3d,  5 | BRF_PRG | BRF_ESS }, // 17 Sound CPU Code

	{ "mem6u69.bin",	0x4000, 0xad04193b,  6 | BRF_SND },			// 18 Speech Data / Sound CPU Banks
	{ "mem6u68.bin",	0x4000, 0x72e3d09b,  6 | BRF_SND },			// 19
	{ "mem6u67.bin",	0x4000, 0xf8ae82e9,  6 | BRF_SND },			// 20

	{ "mem6u44.bin",	0x8000, 0x0dbcf4a8,  7 | BRF_GRA },			// 21 4bpp Graphics
	{ "mem6u49.bin",	0x8000, 0x68cf6096,  7 | BRF_GRA },			// 22
	{ "mem6u54.bin",	0x8000, 0x561ed51e,  7 | BRF_GRA },			// 23
	{ "mem6u59.bin",	0x8000, 0xfff98687,  7 | BRF_GRA },			// 24
	{ "mem6u43.bin",	0x8000, 0x420b5bcb,  7 | BRF_GRA },			// 25
	{ "mem6u48.bin",	0x8000, 0x03c67463,  7 | BRF_GRA },			// 26
	{ "mem6u53.bin",	0x8000, 0x5b5c4fc8,  7 | BRF_GRA },			// 27
	{ "mem6u58.bin",	0x8000, 0x3e02ef5b,  7 | BRF_GRA },			// 28

	{ "mem6u04.bin",	0x8000, 0xa42581e8,  8 | BRF_GRA },			// 29 8bpp Graphics (Left)
	{ "mem6u14.bin",	0x8000, 0x52b53a20,  8 | BRF_GRA },			// 30
	{ "mem6u24.bin",	0x8000, 0x6642da40,  8 | BRF_GRA },			// 31
	{ "mem6u34.bin",	0x8000, 0x6e230a0a,  8 | BRF_GRA },			// 32
	{ "mem6u03.bin",	0x8000, 0xed5193ce,  8 | BRF_GRA },			// 33
	{ "mem6u13.bin",	0x8000, 0x26e71525,  8 | BRF_GRA },			// 34
	{ "mem6u23.bin",	0x8000, 0x8ce207c5,  8 | BRF_GRA },			// 35
	{ "mem6u33.bin",	0x8000, 0xad12a7ae,  8 | BRF_GRA },			// 36

	{ "mem6u09.bin",	0x8000, 0x117811ec,  9 | BRF_GRA },			// 37 8bpp Graphics (Right)
	{ "mem6u19.bin",	0x8000, 0x5c9f6c06,  9 | BRF_GRA },			// 38
	{ "mem6u29.bin",	0x8000, 0xe6414c30,  9 | BRF_GRA },			// 39
	{ "mem6u39.bin",	0x8000, 0xf61c0b65,  9 | BRF_GRA },			// 40
	{ "mem6u08.bin",	0x8000, 0xb3fb8861,  9 | BRF_GRA },			// 41
	{ "mem6u18.bin",	0x8000, 0x4adff11d,  9 | BRF_GRA },			// 42
	{ "mem6u28.bin",	0x8000, 0x7702b849,  9 | BRF_GRA },			// 43
	{ "mem6u38.bin",	0x8000, 0x138dbe03,  9 | BRF_GRA },			// 44

	{ "27s29.u123",		0x0200, 0xb2e8770e, 10 | BRF_GRA },			// 45 Vertical Scaling PROM
	{ "6331_snd.u2",	0x0020, 0xf1328a5e,  0 | BRF_OPT },			// 46 PLDs / PROMs (not used)
	{ "6331_rom.u74",	0x0020, 0x7b72b34e,  0 | BRF_OPT },			// 47
	{ "6331_vid.u155",	0x0020, 0x63371737,  0 | BRF_OPT },			// 48
};

STD_ROM_PICK(turbosubc8)
STD_ROM_FN(turbosubc8)

static INT32 Turbosubc8Init()
{
	return CommonInit('8');
}

struct BurnDriver BurnDrvTurbosubc8 = {
	"turbosubc8", "turbosub", NULL, NULL, "1985",
	"Turbo Sub (prototype rev. TSC8)\0", NULL, "Entertainment Sciences", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, turbosubc8RomInfo, turbosubc8RomName, NULL, NULL, NULL, NULL, TurbosubInputInfo, Turbosubc6DIPInfo,
	Turbosubc8Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10000,
	512, 384, 4, 3
};


// Turbo Sub (prototype rev. TSC7)

static struct BurnRomInfo turbosubc7RomDesc[] = {
	{ "mem6u85.bin",	0x4000, 0x30016c8b,  2 | BRF_PRG | BRF_ESS }, //  0 Game CPU Code (Fixed)

	{ "mem6u82.bin",	0x4000, 0xecb01643,  1 | BRF_PRG | BRF_ESS }, //  1 Game CPU Code (Banked)
	{ "mem6u81.bin",	0x4000, 0x3938bc3d,  1 | BRF_PRG | BRF_ESS }, //  2
	{ "mem6u87.bin",	0x4000, 0x3398ddfe,  1 | BRF_PRG | BRF_ESS }, //  3
	{ "mem6u86.bin",	0x4000, 0xe4835206,  1 | BRF_PRG | BRF_ESS }, //  4
	{ "mem6u80.bin",	0x4000, 0x02cffdce,  1 | BRF_PRG | BRF_ESS }, //  5
	{ "mem6u79.bin",	0x4000, 0x2a756db2,  1 | BRF_PRG | BRF_ESS }, //  6
	{ "mem6u84.bin",	0x4000, 0x51a7f19b,  1 | BRF_PRG | BRF_ESS }, //  7
	{ "mem6u83.bin",	0x4000, 0xeef7963a,  1 | BRF_PRG | BRF_ESS }, //  8

	{ "pcb4u63.bin",	0x4000, 0x35701532,  3 | BRF_PRG | BRF_ESS }, //  9 Frame CPU Code

	{ "27s29.u29",		0x0200, 0xd580672b,  4 | BRF_PRG | BRF_ESS }, // 10 Image Processor Microcode
	{ "27s29.u28",		0x0200, 0xf7976b87,  4 | BRF_PRG | BRF_ESS }, // 11
	{ "27s29.u27",		0x0200, 0x03ebd3ea,  4 | BRF_PRG | BRF_ESS }, // 12
	{ "27s29.u21",		0x0200, 0xe232384b,  4 | BRF_PRG | BRF_ESS }, // 13
	{ "27s29.u20",		0x0200, 0x0a8e44d8,  4 | BRF_PRG | BRF_ESS }, // 14
	{ "27s29.u19",		0x0200, 0xde17e5f0,  4 | BRF_PRG | BRF_ESS }, // 15
	{ "27s29.u18",		0x0200, 0xe33ed0a4,  4 | BRF_PRG | BRF_ESS }, // 16

	{ "mem6u66.bin",	0x4000, 0x5091bf3d,  5 | BRF_PRG | BRF_ESS }, // 17 Sound CPU Code

	{ "mem6u69.bin",	0x4000, 0xad04193b,  6 | BRF_SND },			// 18 Speech Data / Sound CPU Banks
	{ "mem6u68.bin",	0x4000, 0x72e3d09b,  6 | BRF_SND },			// 19
	{ "mem6u67.bin",	0x4000, 0xf8ae82e9,  6 | BRF_SND },			// 20

	{ "mem6u44.bin",	0x8000, 0x0dbcf4a8,  7 | BRF_GRA },			// 21 4bpp Graphics
	{ "mem6u49.bin",	0x8000, 0x68cf6096,  7 | BRF_GRA },			// 22
	{ "mem6u54.bin",	0x8000, 0x561ed51e,  7 | BRF_GRA },			// 23
	{ "mem6u59.bin",	0x8000, 0xfff98687,  7 | BRF_GRA },			// 24
	{ "mem6u43.bin",	0x8000, 0x420b5bcb,  7 | BRF_GRA },			// 25
	{ "mem6u48.bin",	0x8000, 0x03c67463,  7 | BRF_GRA },			// 26
	{ "mem6u53.bin",	0x8000, 0x5b5c4fc8,  7 | BRF_GRA },			// 27
	{ "mem6u58.bin",	0x8000, 0x3e02ef5b,  7 | BRF_GRA },			// 28

	{ "mem6u04.bin",	0x8000, 0xa42581e8,  8 | BRF_GRA },			// 29 8bpp Graphics (Left)
	{ "mem6u14.bin",	0x8000, 0x52b53a20,  8 | BRF_GRA },			// 30
	{ "mem6u24.bin",	0x8000, 0x6642da40,  8 | BRF_GRA },			// 31
	{ "mem6u34.bin",	0x8000, 0x6e230a0a,  8 | BRF_GRA },			// 32
	{ "mem6u03.bin",	0x8000, 0xed5193ce,  8 | BRF_GRA },			// 33
	{ "mem6u13.bin",	0x8000, 0x26e71525,  8 | BRF_GRA },			// 34
	{ "mem6u23.bin",	0x8000, 0x8ce207c5,  8 | BRF_GRA },			// 35
	{ "mem6u33.bin",	0x8000, 0xad12a7ae,  8 | BRF_GRA },			// 36

	{ "mem6u09.bin",	0x8000, 0x117811ec,  9 | BRF_GRA },			// 37 8bpp Graphics (Right)
	{ "mem6u19.bin",	0x8000, 0x5c9f6c06,  9 | BRF_GRA },			// 38
	{ "mem6u29.bin",	0x8000, 0xe6414c30,  9 | BRF_GRA },			// 39
	{ "mem6u39.bin",	0x8000, 0xf61c0b65,  9 | BRF_GRA },			// 40
	{ "mem6u08.bin",	0x8000, 0xb3fb8861,  9 | BRF_GRA },			// 41
	{ "mem6u18.bin",	0x8000, 0x4adff11d,  9 | BRF_GRA },			// 42
	{ "mem6u28.bin",	0x8000, 0x7702b849,  9 | BRF_GRA },			// 43
	{ "mem6u38.bin",	0x8000, 0x138dbe03,  9 | BRF_GRA },			// 44

	{ "27s29.u123",		0x0200, 0xb2e8770e, 10 | BRF_GRA },			// 45 Vertical Scaling PROM
	{ "6331_snd.u2",	0x0020, 0xf1328a5e,  0 | BRF_OPT },			// 46 PLDs / PROMs (not used)
	{ "6331_rom.u74",	0x0020, 0x7b72b34e,  0 | BRF_OPT },			// 47
	{ "6331_vid.u155",	0x0020, 0x63371737,  0 | BRF_OPT },			// 48
};

STD_ROM_PICK(turbosubc7)
STD_ROM_FN(turbosubc7)

static INT32 Turbosubc7Init()
{
	return CommonInit('7');
}

struct BurnDriver BurnDrvTurbosubc7 = {
	"turbosubc7", "turbosub", NULL, NULL, "1985",
	"Turbo Sub (prototype rev. TSC7)\0", NULL, "Entertainment Sciences", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, turbosubc7RomInfo, turbosubc7RomName, NULL, NULL, NULL, NULL, TurbosubInputInfo, Turbosubc6DIPInfo,
	Turbosubc7Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10000,
	512, 384, 4, 3
};


// Turbo Sub (prototype rev. TSC6)

static struct BurnRomInfo turbosubc6RomDesc[] = {
	{ "u85",			0x4000, 0xd37ccb06,  2 | BRF_PRG | BRF_ESS }, //  0 Game CPU Code (Fixed)

	{ "u82",			0x4000, 0x1596a100,  1 | BRF_PRG | BRF_ESS }, //  1 Game CPU Code (Banked)
	{ "u81",			0x4000, 0x1c8e053d,  1 | BRF_PRG | BRF_ESS }, //  2
	{ "u87",			0x4000, 0xc80d0512,  1 | BRF_PRG | BRF_ESS }, //  3
	{ "u86",			0x4000, 0x8af137d3,  1 | BRF_PRG | BRF_ESS }, //  4
	{ "u80",			0x4000, 0x6f53b658,  1 | BRF_PRG | BRF_ESS }, //  5
	{ "u79",			0x4000, 0xaa6f1db6,  1 | BRF_PRG | BRF_ESS }, //  6
	{ "u84",			0x4000, 0xe856323f,  1 | BRF_PRG | BRF_ESS }, //  7
	{ "u83",			0x4000, 0x056fc173,  1 | BRF_PRG | BRF_ESS }, //  8

	{ "u63",			0x2000, 0xe85216d4,  3 | BRF_PRG | BRF_ESS }, //  9 Frame CPU Code

	{ "27s29.u29",		0x0200, 0xd580672b,  4 | BRF_PRG | BRF_ESS }, // 10 Image Processor Microcode
	{ "27s29.u28",		0x0200, 0xf7976b87,  4 | BRF_PRG | BRF_ESS }, // 11
	{ "27s29.u27",		0x0200, 0x03ebd3ea,  4 | BRF_PRG | BRF_ESS }, // 12
	{ "27s29.u21",		0x0200, 0xe232384b,  4 | BRF_PRG | BRF_ESS }, // 13
	{ "27s29.u20",		0x0200, 0x0a8e44d8,  4 | BRF_PRG | BRF_ESS }, // 14
	{ "27s29.u19",		0x0200, 0xde17e5f0,  4 | BRF_PRG | BRF_ESS }, // 15
	{ "27s29.u18",		0x0200, 0xe33ed0a4,  4 | BRF_PRG | BRF_ESS }, // 16

	{ "turbosub.u66",	0x2000, 0x8db3bcdb,  5 | BRF_PRG | BRF_ESS }, // 17 Sound CPU Code

	{ "turbosub.u69",	0x4000, 0xad04193b,  6 | BRF_SND },			// 18 Speech Data / Sound CPU Banks
	{ "turbosub.u68",	0x4000, 0x72e3d09b,  6 | BRF_SND },			// 19
	{ "turbosub.u67",	0x4000, 0xf8ae82e9,  6 | BRF_SND },			// 20

	{ "turbosub.u44",	0x4000, 0xeaa05860,  7 | BRF_GRA },			// 21 4bpp Graphics
	{ "turbosub.u49",	0x4000, 0xb4170ac2,  7 | BRF_GRA },			// 22
	{ "turbosub.u54",	0x4000, 0xbebf98d8,  7 | BRF_GRA },			// 23
	{ "turbosub.u59",	0x4000, 0x9c1f4397,  7 | BRF_GRA },			// 24
	{ "turbosub.u43",	0x4000, 0x5d76237c,  7 | BRF_GRA },			// 25
	{ "turbosub.u48",	0x4000, 0xcea4e036,  7 | BRF_GRA },			// 26
	{ "turbosub.u53",	0x4000, 0x1352d58a,  7 | BRF_GRA },			// 27
	{ "turbosub.u58",	0x4000, 0x5024d83f,  7 | BRF_GRA },			// 28
	{ "turbosub.u42",	0x4000, 0x057a1c72,  7 | BRF_GRA },			// 29
	{ "turbosub.u47",	0x4000, 0x10def494,  7 | BRF_GRA },			// 30
	{ "turbosub.u52",	0x4000, 0x070d07d6,  7 | BRF_GRA },			// 31
	{ "turbosub.u57",	0x4000, 0x5ddb0458,  7 | BRF_GRA },			// 32
	{ "turbosub.u41",	0x4000, 0x014bb06b,  7 | BRF_GRA },			// 33
	{ "turbosub.u46",	0x4000, 0x3b866e2c,  7 | BRF_GRA },			// 34
	{ "turbosub.u51",	0x4000, 0x43cdcb5c,  7 | BRF_GRA },			// 35
	{ "turbosub.u56",	0x4000, 0x6d116adf,  7 | BRF_GRA },			// 36

	{ "turbosub.u4",	0x4000, 0x08303604,  8 | BRF_GRA },			// 37 8bpp Graphics (Left)
	{ "turbosub.u14",	0x4000, 0x83b26c8d,  8 | BRF_GRA },			// 38
	{ "turbosub.u24",	0x4000, 0x6bbb6cb3,  8 | BRF_GRA },			// 39
	{ "turbosub.u34",	0x4000, 0x7b844f4a,  8 | BRF_GRA },			// 40
	{ "turbosub.u3",	0x4000, 0x825ef29c,  8 | BRF_GRA },			// 41
	{ "turbosub.u13",	0x4000, 0x350cc17a,  8 | BRF_GRA },			// 42
	{ "turbosub.u23",	0x4000, 0xb1531916,  8 | BRF_GRA },			// 43
	{ "turbosub.u33",	0x4000, 0x0d5130cb,  8 | BRF_GRA },			// 44
	{ "turbosub.u2",	0x4000, 0xa8b8c032,  8 | BRF_GRA },			// 45
	{ "turbosub.u12",	0x4000, 0xa2c4badf,  8 | BRF_GRA },			// 46
	{ "turbosub.u22",	0x4000, 0x97b7cf0e,  8 | BRF_GRA },			// 47
	{ "turbosub.u32",	0x4000, 0xb286710e,  8 | BRF_GRA },			// 48
	{ "turbosub.u1",	0x4000, 0x88b0a7a9,  8 | BRF_GRA },			// 49
	{ "turbosub.u11",	0x4000, 0x9f0ff723,  8 | BRF_GRA },			// 50
	{ "turbosub.u21",	0x4000, 0xb4122fe2,  8 | BRF_GRA },			// 51
	{ "turbosub.u31",	0x4000, 0x3fa15c78,  8 | BRF_GRA },			// 52

	{ "turbosub.u9",	0x4000, 0x9a03eadf,  9 | BRF_GRA },			// 53 8bpp Graphics (Right)
	{ "turbosub.u19",	0x4000, 0x498253b8,  9 | BRF_GRA },			// 54
	{ "turbosub.u29",	0x4000, 0x809c374f,  9 | BRF_GRA },			// 55
	{ "turbosub.u39",	0x4000, 0x3e4e0681,  9 | BRF_GRA },			// 56
	{ "turbosub.u8",	0x4000, 0x01118737,  9 | BRF_GRA },			// 57
	{ "turbosub.u18",	0x4000, 0x39fd8e57,  9 | BRF_GRA },			// 58
	{ "turbosub.u28",	0x4000, 0x0628586d,  9 | BRF_GRA },			// 59
	{ "turbosub.u38",	0x4000, 0x7d597a7e,  9 | BRF_GRA },			// 60
	{ "turbosub.u7",	0x4000, 0x50eea315,  9 | BRF_GRA },			// 61
	{ "turbosub.u17",	0x4000, 0x8a9e19e6,  9 | BRF_GRA },			// 62
	{ "turbosub.u27",	0x4000, 0x1c81a8d9,  9 | BRF_GRA },			// 63
	{ "turbosub.u37",	0x4000, 0x59f978cb,  9 | BRF_GRA },			// 64
	{ "turbosub.u6",	0x4000, 0x841e00bd,  9 | BRF_GRA },			// 65
	{ "turbosub.u16",	0x4000, 0xd3b63d81,  9 | BRF_GRA },			// 66
	{ "turbosub.u26",	0x4000, 0x867cfe32,  9 | BRF_GRA },			// 67
	{ "turbosub.u36",	0x4000, 0x0d8ebc21,  9 | BRF_GRA },			// 68

	{ "27s29.u123",		0x0200, 0xb2e8770e, 10 | BRF_GRA },			// 69 Vertical Scaling PROM
	{ "6331_snd.u2",	0x0020, 0xf1328a5e,  0 | BRF_OPT },			// 70 PLDs / PROMs (not used)
	{ "6331_rom.u74",	0x0020, 0x7b72b34e,  0 | BRF_OPT },			// 71
	{ "6331_vid.u155",	0x0020, 0x63371737,  0 | BRF_OPT },			// 72
};

STD_ROM_PICK(turbosubc6)
STD_ROM_FN(turbosubc6)

static INT32 Turbosubc6Init()
{
	return CommonInit('6');
}

struct BurnDriver BurnDrvTurbosubc6 = {
	"turbosubc6", "turbosub", NULL, NULL, "1985",
	"Turbo Sub (prototype rev. TSC6)\0", NULL, "Entertainment Sciences", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, turbosubc6RomInfo, turbosubc6RomName, NULL, NULL, NULL, NULL, TurbosubInputInfo, Turbosubc6DIPInfo,
	Turbosubc6Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10000,
	512, 384, 4, 3
};


// Turbo Sub (prototype rev. TSC5*)

static struct BurnRomInfo turbosubc5sRomDesc[] = {
	{ "tsc5s.u85",		0x4000, 0xfac9b606,  2 | BRF_PRG | BRF_ESS }, //  0 Game CPU Code (Fixed)

	{ "tsc5s.u82",		0x4000, 0xfb29b769,  1 | BRF_PRG | BRF_ESS }, //  1 Game CPU Code (Banked)
	{ "tsc5s.u81",		0x4000, 0xf181c64e,  1 | BRF_PRG | BRF_ESS }, //  2
	{ "tsc5s.u87",		0x4000, 0x7a0d8ea6,  1 | BRF_PRG | BRF_ESS }, //  3
	{ "tsc5s.u86",		0x4000, 0xaa6a3b01,  1 | BRF_PRG | BRF_ESS }, //  4
	{ "tsc5s.u80",		0x4000, 0x48573252,  1 | BRF_PRG | BRF_ESS }, //  5
	{ "tsc5s.u79",		0x4000, 0x456ea95d,  1 | BRF_PRG | BRF_ESS }, //  6
	{ "tsc5s.u84",		0x4000, 0x6c788f77,  1 | BRF_PRG | BRF_ESS }, //  7
	{ "tsc5s.u83",		0x4000, 0xe8419dbd,  1 | BRF_PRG | BRF_ESS }, //  8

	{ "turbosub.u63",	0x4000, 0x35701532,  3 | BRF_PRG | BRF_ESS }, //  9 Frame CPU Code

	{ "27s29.u29",		0x0200, 0xd580672b,  4 | BRF_PRG | BRF_ESS }, // 10 Image Processor Microcode
	{ "27s29.u28",		0x0200, 0xf7976b87,  4 | BRF_PRG | BRF_ESS }, // 11
	{ "27s29.u27",		0x0200, 0x03ebd3ea,  4 | BRF_PRG | BRF_ESS }, // 12
	{ "27s29.u21",		0x0200, 0xe232384b,  4 | BRF_PRG | BRF_ESS }, // 13
	{ "27s29.u20",		0x0200, 0x0a8e44d8,  4 | BRF_PRG | BRF_ESS }, // 14
	{ "27s29.u19",		0x0200, 0xde17e5f0,  4 | BRF_PRG | BRF_ESS }, // 15
	{ "27s29.u18",		0x0200, 0xe33ed0a4,  4 | BRF_PRG | BRF_ESS }, // 16

	{ "turbosub.u66",	0x2000, 0x8db3bcdb,  5 | BRF_PRG | BRF_ESS }, // 17 Sound CPU Code

	{ "turbosub.u69",	0x4000, 0xad04193b,  6 | BRF_SND },			// 18 Speech Data / Sound CPU Banks
	{ "turbosub.u68",	0x4000, 0x72e3d09b,  6 | BRF_SND },			// 19
	{ "turbosub.u67",	0x4000, 0xf8ae82e9,  6 | BRF_SND },			// 20

	{ "turbosub.u44",	0x4000, 0xeaa05860,  7 | BRF_GRA },			// 21 4bpp Graphics
	{ "turbosub.u49",	0x4000, 0xb4170ac2,  7 | BRF_GRA },			// 22
	{ "turbosub.u54",	0x4000, 0xbebf98d8,  7 | BRF_GRA },			// 23
	{ "turbosub.u59",	0x4000, 0x9c1f4397,  7 | BRF_GRA },			// 24
	{ "turbosub.u43",	0x4000, 0x5d76237c,  7 | BRF_GRA },			// 25
	{ "turbosub.u48",	0x4000, 0xcea4e036,  7 | BRF_GRA },			// 26
	{ "turbosub.u53",	0x4000, 0x1352d58a,  7 | BRF_GRA },			// 27
	{ "turbosub.u58",	0x4000, 0x5024d83f,  7 | BRF_GRA },			// 28
	{ "turbosub.u42",	0x4000, 0x057a1c72,  7 | BRF_GRA },			// 29
	{ "turbosub.u47",	0x4000, 0x10def494,  7 | BRF_GRA },			// 30
	{ "turbosub.u52",	0x4000, 0x070d07d6,  7 | BRF_GRA },			// 31
	{ "turbosub.u57",	0x4000, 0x5ddb0458,  7 | BRF_GRA },			// 32
	{ "turbosub.u41",	0x4000, 0x014bb06b,  7 | BRF_GRA },			// 33
	{ "turbosub.u46",	0x4000, 0x3b866e2c,  7 | BRF_GRA },			// 34
	{ "turbosub.u51",	0x4000, 0x43cdcb5c,  7 | BRF_GRA },			// 35
	{ "turbosub.u56",	0x4000, 0x6d116adf,  7 | BRF_GRA },			// 36

	{ "turbosub.u4",	0x4000, 0x08303604,  8 | BRF_GRA },			// 37 8bpp Graphics (Left)
	{ "turbosub.u14",	0x4000, 0x83b26c8d,  8 | BRF_GRA },			// 38
	{ "turbosub.u24",	0x4000, 0x6bbb6cb3,  8 | BRF_GRA },			// 39
	{ "turbosub.u34",	0x4000, 0x7b844f4a,  8 | BRF_GRA },			// 40
	{ "turbosub.u3",	0x4000, 0x825ef29c,  8 | BRF_GRA },			// 41
	{ "turbosub.u13",	0x4000, 0x350cc17a,  8 | BRF_GRA },			// 42
	{ "turbosub.u23",	0x4000, 0xb1531916,  8 | BRF_GRA },			// 43
	{ "turbosub.u33",	0x4000, 0x0d5130cb,  8 | BRF_GRA },			// 44
	{ "turbosub.u2",	0x4000, 0xa8b8c032,  8 | BRF_GRA },			// 45
	{ "turbosub.u12",	0x4000, 0xa2c4badf,  8 | BRF_GRA },			// 46
	{ "turbosub.u22",	0x4000, 0x97b7cf0e,  8 | BRF_GRA },			// 47
	{ "turbosub.u32",	0x4000, 0xb286710e,  8 | BRF_GRA },			// 48
	{ "turbosub.u1",	0x4000, 0x88b0a7a9,  8 | BRF_GRA },			// 49
	{ "turbosub.u11",	0x4000, 0x9f0ff723,  8 | BRF_GRA },			// 50
	{ "turbosub.u21",	0x4000, 0xb4122fe2,  8 | BRF_GRA },			// 51
	{ "turbosub.u31",	0x4000, 0x3fa15c78,  8 | BRF_GRA },			// 52

	{ "turbosub.u9",	0x4000, 0x9a03eadf,  9 | BRF_GRA },			// 53 8bpp Graphics (Right)
	{ "turbosub.u19",	0x4000, 0x498253b8,  9 | BRF_GRA },			// 54
	{ "turbosub.u29",	0x4000, 0x809c374f,  9 | BRF_GRA },			// 55
	{ "turbosub.u39",	0x4000, 0x3e4e0681,  9 | BRF_GRA },			// 56
	{ "turbosub.u8",	0x4000, 0x01118737,  9 | BRF_GRA },			// 57
	{ "turbosub.u18",	0x4000, 0x39fd8e57,  9 | BRF_GRA },			// 58
	{ "turbosub.u28",	0x4000, 0x0628586d,  9 | BRF_GRA },			// 59
	{ "turbosub.u38",	0x4000, 0x7d597a7e,  9 | BRF_GRA },			// 60
	{ "turbosub.u7",	0x4000, 0x50eea315,  9 | BRF_GRA },			// 61
	{ "turbosub.u17",	0x4000, 0x8a9e19e6,  9 | BRF_GRA },			// 62
	{ "turbosub.u27",	0x4000, 0x1c81a8d9,  9 | BRF_GRA },			// 63
	{ "turbosub.u37",	0x4000, 0x59f978cb,  9 | BRF_GRA },			// 64
	{ "turbosub.u6",	0x4000, 0x841e00bd,  9 | BRF_GRA },			// 65
	{ "turbosub.u16",	0x4000, 0xd3b63d81,  9 | BRF_GRA },			// 66
	{ "turbosub.u26",	0x4000, 0x867cfe32,  9 | BRF_GRA },			// 67
	{ "turbosub.u36",	0x4000, 0x0d8ebc21,  9 | BRF_GRA },			// 68

	{ "27s29.u123",		0x0200, 0xb2e8770e, 10 | BRF_GRA },			// 69 Vertical Scaling PROM
	{ "6331_snd.u2",	0x0020, 0xf1328a5e,  0 | BRF_OPT },			// 70 PLDs / PROMs (not used)
	{ "6331_rom.u74",	0x0020, 0x7b72b34e,  0 | BRF_OPT },			// 71
	{ "6331_vid.u155",	0x0020, 0x63371737,  0 | BRF_OPT },			// 72
};

STD_ROM_PICK(turbosubc5s)
STD_ROM_FN(turbosubc5s)

static INT32 Turbosubc5sInit()
{
	return CommonInit(0);
}

struct BurnDriver BurnDrvTurbosubc5s = {
	"turbosubc5s", "turbosub", NULL, NULL, "1985",
	"Turbo Sub (prototype rev. TSC5*)\0", NULL, "Entertainment Sciences", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, turbosubc5sRomInfo, turbosubc5sRomName, NULL, NULL, NULL, NULL, TurbosubInputInfo, TurbosubDIPInfo,
	Turbosubc5sInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10000,
	512, 384, 4, 3
};


// Turbo Sub (prototype rev. TSC5)

static struct BurnRomInfo turbosubc5RomDesc[] = {
	{ "tsc5.u85",		0x4000, 0x68fac402,  2 | BRF_PRG | BRF_ESS }, //  0 Game CPU Code (Fixed)

	{ "tsc5.u82",		0x4000, 0x2e46e200,  1 | BRF_PRG | BRF_ESS }, //  1 Game CPU Code (Banked)
	{ "tsc5.u81",		0x4000, 0x8e8f17cf,  1 | BRF_PRG | BRF_ESS }, //  2
	{ "tsc5.u87",		0x4000, 0xdddb8d38,  1 | BRF_PRG | BRF_ESS }, //  3
	{ "tsc5.u86",		0x4000, 0x46623f0a,  1 | BRF_PRG | BRF_ESS }, //  4
	{ "tsc5.u80",		0x4000, 0x585a908b,  1 | BRF_PRG | BRF_ESS }, //  5
	{ "tsc5.u79",		0x4000, 0x23c5b31f,  1 | BRF_PRG | BRF_ESS }, //  6
	{ "tsc5.u84",		0x4000, 0x28d30203,  1 | BRF_PRG | BRF_ESS }, //  7
	{ "tsc5.u83",		0x4000, 0x081a8236,  1 | BRF_PRG | BRF_ESS }, //  8

	{ "turbosub.u63",	0x4000, 0x35701532,  3 | BRF_PRG | BRF_ESS }, //  9 Frame CPU Code

	{ "27s29.u29",		0x0200, 0xd580672b,  4 | BRF_PRG | BRF_ESS }, // 10 Image Processor Microcode
	{ "27s29.u28",		0x0200, 0xf7976b87,  4 | BRF_PRG | BRF_ESS }, // 11
	{ "27s29.u27",		0x0200, 0x03ebd3ea,  4 | BRF_PRG | BRF_ESS }, // 12
	{ "27s29.u21",		0x0200, 0xe232384b,  4 | BRF_PRG | BRF_ESS }, // 13
	{ "27s29.u20",		0x0200, 0x0a8e44d8,  4 | BRF_PRG | BRF_ESS }, // 14
	{ "27s29.u19",		0x0200, 0xde17e5f0,  4 | BRF_PRG | BRF_ESS }, // 15
	{ "27s29.u18",		0x0200, 0xe33ed0a4,  4 | BRF_PRG | BRF_ESS }, // 16

	{ "turbosub.u66",	0x2000, 0x8db3bcdb,  5 | BRF_PRG | BRF_ESS }, // 17 Sound CPU Code

	{ "turbosub.u69",	0x4000, 0xad04193b,  6 | BRF_SND },			// 18 Speech Data / Sound CPU Banks
	{ "turbosub.u68",	0x4000, 0x72e3d09b,  6 | BRF_SND },			// 19
	{ "turbosub.u67",	0x4000, 0xf8ae82e9,  6 | BRF_SND },			// 20

	{ "turbosub.u44",	0x4000, 0xeaa05860,  7 | BRF_GRA },			// 21 4bpp Graphics
	{ "turbosub.u49",	0x4000, 0xb4170ac2,  7 | BRF_GRA },			// 22
	{ "turbosub.u54",	0x4000, 0xbebf98d8,  7 | BRF_GRA },			// 23
	{ "turbosub.u59",	0x4000, 0x9c1f4397,  7 | BRF_GRA },			// 24
	{ "turbosub.u43",	0x4000, 0x5d76237c,  7 | BRF_GRA },			// 25
	{ "turbosub.u48",	0x4000, 0xcea4e036,  7 | BRF_GRA },			// 26
	{ "turbosub.u53",	0x4000, 0x1352d58a,  7 | BRF_GRA },			// 27
	{ "turbosub.u58",	0x4000, 0x5024d83f,  7 | BRF_GRA },			// 28
	{ "turbosub.u42",	0x4000, 0x057a1c72,  7 | BRF_GRA },			// 29
	{ "turbosub.u47",	0x4000, 0x10def494,  7 | BRF_GRA },			// 30
	{ "turbosub.u52",	0x4000, 0x070d07d6,  7 | BRF_GRA },			// 31
	{ "turbosub.u57",	0x4000, 0x5ddb0458,  7 | BRF_GRA },			// 32
	{ "turbosub.u41",	0x4000, 0x014bb06b,  7 | BRF_GRA },			// 33
	{ "turbosub.u46",	0x4000, 0x3b866e2c,  7 | BRF_GRA },			// 34
	{ "turbosub.u51",	0x4000, 0x43cdcb5c,  7 | BRF_GRA },			// 35
	{ "turbosub.u56",	0x4000, 0x6d116adf,  7 | BRF_GRA },			// 36

	{ "turbosub.u4",	0x4000, 0x08303604,  8 | BRF_GRA },			// 37 8bpp Graphics (Left)
	{ "turbosub.u14",	0x4000, 0x83b26c8d,  8 | BRF_GRA },			// 38
	{ "turbosub.u24",	0x4000, 0x6bbb6cb3,  8 | BRF_GRA },			// 39
	{ "turbosub.u34",	0x4000, 0x7b844f4a,  8 | BRF_GRA },			// 40
	{ "turbosub.u3",	0x4000, 0x825ef29c,  8 | BRF_GRA },			// 41
	{ "turbosub.u13",	0x4000, 0x350cc17a,  8 | BRF_GRA },			// 42
	{ "turbosub.u23",	0x4000, 0xb1531916,  8 | BRF_GRA },			// 43
	{ "turbosub.u33",	0x4000, 0x0d5130cb,  8 | BRF_GRA },			// 44
	{ "turbosub.u2",	0x4000, 0xa8b8c032,  8 | BRF_GRA },			// 45
	{ "turbosub.u12",	0x4000, 0xa2c4badf,  8 | BRF_GRA },			// 46
	{ "turbosub.u22",	0x4000, 0x97b7cf0e,  8 | BRF_GRA },			// 47
	{ "turbosub.u32",	0x4000, 0xb286710e,  8 | BRF_GRA },			// 48
	{ "turbosub.u1",	0x4000, 0x88b0a7a9,  8 | BRF_GRA },			// 49
	{ "turbosub.u11",	0x4000, 0x9f0ff723,  8 | BRF_GRA },			// 50
	{ "turbosub.u21",	0x4000, 0xb4122fe2,  8 | BRF_GRA },			// 51
	{ "turbosub.u31",	0x4000, 0x3fa15c78,  8 | BRF_GRA },			// 52

	{ "turbosub.u9",	0x4000, 0x9a03eadf,  9 | BRF_GRA },			// 53 8bpp Graphics (Right)
	{ "turbosub.u19",	0x4000, 0x498253b8,  9 | BRF_GRA },			// 54
	{ "turbosub.u29",	0x4000, 0x809c374f,  9 | BRF_GRA },			// 55
	{ "turbosub.u39",	0x4000, 0x3e4e0681,  9 | BRF_GRA },			// 56
	{ "turbosub.u8",	0x4000, 0x01118737,  9 | BRF_GRA },			// 57
	{ "turbosub.u18",	0x4000, 0x39fd8e57,  9 | BRF_GRA },			// 58
	{ "turbosub.u28",	0x4000, 0x0628586d,  9 | BRF_GRA },			// 59
	{ "turbosub.u38",	0x4000, 0x7d597a7e,  9 | BRF_GRA },			// 60
	{ "turbosub.u7",	0x4000, 0x50eea315,  9 | BRF_GRA },			// 61
	{ "turbosub.u17",	0x4000, 0x8a9e19e6,  9 | BRF_GRA },			// 62
	{ "turbosub.u27",	0x4000, 0x1c81a8d9,  9 | BRF_GRA },			// 63
	{ "turbosub.u37",	0x4000, 0x59f978cb,  9 | BRF_GRA },			// 64
	{ "turbosub.u6",	0x4000, 0x841e00bd,  9 | BRF_GRA },			// 65
	{ "turbosub.u16",	0x4000, 0xd3b63d81,  9 | BRF_GRA },			// 66
	{ "turbosub.u26",	0x4000, 0x867cfe32,  9 | BRF_GRA },			// 67
	{ "turbosub.u36",	0x4000, 0x0d8ebc21,  9 | BRF_GRA },			// 68

	{ "27s29.u123",		0x0200, 0xb2e8770e, 10 | BRF_GRA },			// 69 Vertical Scaling PROM
	{ "6331_snd.u2",	0x0020, 0xf1328a5e,  0 | BRF_OPT },			// 70 PLDs / PROMs (not used)
	{ "6331_rom.u74",	0x0020, 0x7b72b34e,  0 | BRF_OPT },			// 71
	{ "6331_vid.u155",	0x0020, 0x63371737,  0 | BRF_OPT },			// 72
};

STD_ROM_PICK(turbosubc5)
STD_ROM_FN(turbosubc5)

static INT32 Turbosubc5Init()
{
	return CommonInit(0);
}

struct BurnDriver BurnDrvTurbosubc5 = {
	"turbosubc5", "turbosub", NULL, NULL, "1985",
	"Turbo Sub (prototype rev. TSC5)\0", NULL, "Entertainment Sciences", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, turbosubc5RomInfo, turbosubc5RomName, NULL, NULL, NULL, NULL, TurbosubInputInfo, TurbosubDIPInfo,
	Turbosubc5Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10000,
	512, 384, 4, 3
};


// Turbo Sub (prototype rev. TSB8)

static struct BurnRomInfo turbosubb8RomDesc[] = {
	{ "tsb8.u85",		0x4000, 0xcd920709,  2 | BRF_PRG | BRF_ESS }, //  0 Game CPU Code (Fixed)

	{ "tsb8.u82",		0x4000, 0x9af7c67c,  1 | BRF_PRG | BRF_ESS }, //  1 Game CPU Code (Banked)
	{ "tsb8.u81",		0x4000, 0x4ba55138,  1 | BRF_PRG | BRF_ESS }, //  2
	{ "tsb8.u87",		0x4000, 0x392c57c3,  1 | BRF_PRG | BRF_ESS }, //  3
	{ "tsb8.u86",		0x4000, 0x0bcaa52e,  1 | BRF_PRG | BRF_ESS }, //  4
	{ "tsb8.u80",		0x4000, 0xe7efa4bf,  1 | BRF_PRG | BRF_ESS }, //  5
	{ "tsb8.u79",		0x4000, 0xc74702dc,  1 | BRF_PRG | BRF_ESS }, //  6
	{ "tsb8.u84",		0x4000, 0x5af1f8fc,  1 | BRF_PRG | BRF_ESS }, //  7
	{ "tsb8.u83",		0x4000, 0x24c3877a,  1 | BRF_PRG | BRF_ESS }, //  8

	{ "turbosub.u63",	0x4000, 0x35701532,  3 | BRF_PRG | BRF_ESS }, //  9 Frame CPU Code

	{ "27s29.u29",		0x0200, 0xd580672b,  4 | BRF_PRG | BRF_ESS }, // 10 Image Processor Microcode
	{ "27s29.u28",		0x0200, 0xf7976b87,  4 | BRF_PRG | BRF_ESS }, // 11
	{ "27s29.u27",		0x0200, 0x03ebd3ea,  4 | BRF_PRG | BRF_ESS }, // 12
	{ "27s29.u21",		0x0200, 0xe232384b,  4 | BRF_PRG | BRF_ESS }, // 13
	{ "27s29.u20",		0x0200, 0x0a8e44d8,  4 | BRF_PRG | BRF_ESS }, // 14
	{ "27s29.u19",		0x0200, 0xde17e5f0,  4 | BRF_PRG | BRF_ESS }, // 15
	{ "27s29.u18",		0x0200, 0xe33ed0a4,  4 | BRF_PRG | BRF_ESS }, // 16

	{ "tsb8.u66",		0x4000, 0x5091bf3d,  5 | BRF_PRG | BRF_ESS }, // 17 Sound CPU Code

	{ "tsb8.u69",		0x4000, 0x6dda8721,  6 | BRF_SND },			// 18 Speech Data / Sound CPU Banks
	{ "tsb8.u68",		0x4000, 0xdb86b699,  6 | BRF_SND },			// 19
	{ "tsb8.u67",		0x4000, 0xbff729ea,  6 | BRF_SND },			// 20

	{ "tsb8.u44",		0x4000, 0xbc1f9dea,  7 | BRF_GRA },			// 21 4bpp Graphics
	{ "tsb8.u49",		0x4000, 0x4f512477,  7 | BRF_GRA },			// 22
	{ "tsb8.u54",		0x4000, 0x6d811d60,  7 | BRF_GRA },			// 23
	{ "tsb8.u59",		0x4000, 0x0500f3d0,  7 | BRF_GRA },			// 24
	{ "tsb8.u43",		0x4000, 0x38fa7f84,  7 | BRF_GRA },			// 25
	{ "tsb8.u48",		0x4000, 0xe2b73a98,  7 | BRF_GRA },			// 26
	{ "tsb8.u53",		0x4000, 0xcb2100a8,  7 | BRF_GRA },			// 27
	{ "tsb8.u58",		0x4000, 0x255df9d9,  7 | BRF_GRA },			// 28
	{ "tsb8.u42",		0x4000, 0x00bfe74c,  7 | BRF_GRA },			// 29
	{ "tsb8.u47",		0x4000, 0xeabc8e08,  7 | BRF_GRA },			// 30
	{ "tsb8.u52",		0x4000, 0xe81f381f,  7 | BRF_GRA },			// 31
	{ "tsb8.u57",		0x4000, 0x76880da6,  7 | BRF_GRA },			// 32
	{ "tsb8.u41",		0x4000, 0x93210509,  7 | BRF_GRA },			// 33
	{ "tsb8.u46",		0x4000, 0xe8f23e3e,  7 | BRF_GRA },			// 34
	{ "tsb8.u51",		0x4000, 0x88fb898c,  7 | BRF_GRA },			// 35
	{ "tsb8.u56",		0x4000, 0x9398c41a,  7 | BRF_GRA },			// 36

	{ "tsb8.u4",		0x4000, 0x41178df4,  8 | BRF_GRA },			// 37 8bpp Graphics (Left)
	{ "tsb8.u14",		0x4000, 0x7ca6ea75,  8 | BRF_GRA },			// 38
	{ "tsb8.u24",		0x4000, 0xd73de17f,  8 | BRF_GRA },			// 39
	{ "tsb8.u34",		0x4000, 0x383978eb,  8 | BRF_GRA },			// 40
	{ "tsb8.u3",		0x4000, 0x7d43d0d9,  8 | BRF_GRA },			// 41
	{ "tsb8.u13",		0x4000, 0xaf47888e,  8 | BRF_GRA },			// 42
	{ "tsb8.u23",		0x4000, 0xcc6250fc,  8 | BRF_GRA },			// 43
	{ "tsb8.u33",		0x4000, 0x76352bb4,  8 | BRF_GRA },			// 44
	{ "tsb8.u2",		0x4000, 0xf379b9d6,  8 | BRF_GRA },			// 45
	{ "tsb8.u12",		0x4000, 0x781be78a,  8 | BRF_GRA },			// 46
	{ "tsb8.u22",		0x4000, 0x9665210b,  8 | BRF_GRA },			// 47
	{ "tsb8.u32",		0x4000, 0x3139bcaa,  8 | BRF_GRA },			// 48
	{ "tsb8.u1",		0x4000, 0x0f82059a,  8 | BRF_GRA },			// 49
	{ "tsb8.u11",		0x4000, 0xfb9957ea,  8 | BRF_GRA },			// 50
	{ "tsb8.u21",		0x4000, 0x2fe2dea4,  8 | BRF_GRA },			// 51
	{ "tsb8.u31",		0x4000, 0xec2fc941,  8 | BRF_GRA },			// 52

	{ "tsb8.u9",		0x4000, 0x8efe1d3b,  9 | BRF_GRA },			// 53 8bpp Graphics (Right)
	{ "tsb8.u19",		0x4000, 0xaedfadf8,  9 | BRF_GRA },			// 54
	{ "tsb8.u29",		0x4000, 0x6e33feca,  9 | BRF_GRA },			// 55
	{ "tsb8.u39",		0x4000, 0x6bd55a6e,  9 | BRF_GRA },			// 56
	{ "tsb8.u8",		0x4000, 0x0fe731d0,  9 | BRF_GRA },			// 57
	{ "tsb8.u18",		0x4000, 0x5e5dfcc6,  9 | BRF_GRA },			// 58
	{ "tsb8.u28",		0x4000, 0xa132c340,  9 | BRF_GRA },			// 59
	{ "tsb8.u38",		0x4000, 0xd6bd41ea,  9 | BRF_GRA },			// 60
	{ "tsb8.u7",		0x4000, 0xba1cec21,  9 | BRF_GRA },			// 61
	{ "tsb8.u17",		0x4000, 0x7b0bee27,  9 | BRF_GRA },			// 62
	{ "tsb8.u27",		0x4000, 0x393ce06e,  9 | BRF_GRA },			// 63
	{ "tsb8.u37",		0x4000, 0xb3455eeb,  9 | BRF_GRA },			// 64
	{ "tsb8.u6",		0x4000, 0x11b91b26,  9 | BRF_GRA },			// 65
	{ "tsb8.u16",		0x4000, 0x1e36ac5e,  9 | BRF_GRA },			// 66
	{ "tsb8.u26",		0x4000, 0x2603a199,  9 | BRF_GRA },			// 67
	{ "tsb8.u36",		0x4000, 0x87f7cd28,  9 | BRF_GRA },			// 68

	{ "27s29.u123",		0x0200, 0xb2e8770e, 10 | BRF_GRA },			// 69 Vertical Scaling PROM
	{ "6331_snd.u2",	0x0020, 0xf1328a5e,  0 | BRF_OPT },			// 70 PLDs / PROMs (not used)
	{ "6331_rom.u74",	0x0020, 0x7b72b34e,  0 | BRF_OPT },			// 71
	{ "6331_vid.u155",	0x0020, 0x63371737,  0 | BRF_OPT },			// 72
};

STD_ROM_PICK(turbosubb8)
STD_ROM_FN(turbosubb8)

static INT32 Turbosubb8Init()
{
	return CommonInit(0);
}

struct BurnDriver BurnDrvTurbosubb8 = {
	"turbosubb8", "turbosub", NULL, NULL, "1985",
	"Turbo Sub (prototype rev. TSB8)\0", NULL, "Entertainment Sciences", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, turbosubb8RomInfo, turbosubb8RomName, NULL, NULL, NULL, NULL, Turbosubb8InputInfo, Turbosubb8DIPInfo,
	Turbosubb8Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10000,
	512, 384, 4, 3
};
