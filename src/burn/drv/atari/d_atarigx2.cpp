// FinalBurn Neo Atari GX2 hardware driver module
// Based on MAME driver by Aaron Giles. Protection (atarixga) reverse engineered by
// Morten Shearman Kirkegaard, Samuel Neves, Peter Wilhelmsen and Andrea Bogazzi

// Notes:
//  the cabinet link (ADSP2105 board) isn't emulated

#include "tiles_generic.h"
#include "m68000_intf.h"
#include "m6502_intf.h"
#include "atarijsa.h"
#include "atarirle.h"
#include "msm6295.h"
#include "burn_pal.h"
#include "bitswap.h"

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *Drv68KROM;
static UINT8 *DrvM6502ROM;
static UINT8 *DrvGfxROM0;
static UINT8 *DrvGfxROM1;
static UINT8 *DrvGfxROM2;
static UINT8 *DrvSndROM;
static UINT8 *DrvEEPROM;
static UINT32 *DrvPalette;
static UINT8 *Drv68KRAM;
static UINT8 *DrvExtRAM;
static UINT8 *DrvVidRAM;
static UINT16 *DrvPalRAM;
static UINT16 *DrvPfRAM;
static UINT16 *DrvAlphaRAM;
static UINT16 *xga_ram;

static UINT8 DrvRecalc;

enum { GAME_SPCLORDS = 0, GAME_MOTOFREN, GAME_RRREVENG };

static INT32 game_select;
static INT32 pf_color_base;

static INT32 nGfxROM0Len;
static INT32 nGfxROM2Len;

static UINT8 xga_clocks[0x80];

static UINT8 vblank;
static UINT8 eeprom_unlocked;
static UINT8 sound_halted;
static UINT8 mo_control;

static UINT16 pf_scrollx;
static UINT16 pf_scrolly;
static UINT8 pf_color_bank;
static UINT8 pf_tile_bank;

static UINT8 xga_mode;
static UINT16 xga_address;
static UINT16 xga_cipher;
static UINT16 xga_reply;
static UINT16 xga_poly_address;
static UINT8 xga_poly_lsb;

static UINT8 adc_active;
static UINT8 adc_address;
static UINT8 adc_data;
static UINT8 adc_eoc;
static INT32 adc_start;
static INT32 stick_sweep; // frames since the first conversion

static INT32 scanline;
static INT32 last_drawn; // next line to draw

static INT32 nExtraCycles[2];

static UINT8 DrvJoy1[16];
static UINT8 DrvJoy2[16];
static UINT8 DrvJoy3[16];
static UINT8 DrvDips[1];
static UINT16 DrvInputs[3];
static UINT8 DrvReset;
static INT16 Analog[4];
static UINT8 DrvAnalog[8];

#define A(a, b, c, d) { a, b, (UINT8*)(c), d }
static struct BurnInputInfo SpclordsInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	{"P1 Start / Hyperspace",BIT_DIGITAL,	DrvJoy2 + 8,	"p1 start"	},
	A("P1 Stick X",			BIT_ANALOG_REL, &Analog[0],		"p1 x-axis"	),
	A("P1 Stick Y",			BIT_ANALOG_REL, &Analog[1],		"p1 y-axis"	),
	{"P1 Laser",			BIT_DIGITAL,	DrvJoy1 + 10,	"p1 fire 1"	},
	{"P1 Nuke",				BIT_DIGITAL,	DrvJoy1 + 9,	"p1 fire 2"	},
	{"P1 Thrust Forward",	BIT_DIGITAL,	DrvJoy1 + 11,	"p1 fire 3"	},
	{"P1 Thrust Reverse",	BIT_DIGITAL,	DrvJoy2 + 11,	"p1 fire 4"	},
	{"P1 Rear View",		BIT_DIGITAL,	DrvJoy1 + 14,	"p1 fire 5"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	{"P2 Start / Cloak",	BIT_DIGITAL,	DrvJoy1 + 8,	"p2 start"	},
	A("P2 Stick X",			BIT_ANALOG_REL, &Analog[2],		"p2 x-axis"	),
	A("P2 Stick Y",			BIT_ANALOG_REL, &Analog[3],		"p2 y-axis"	),
	{"P2 Laser",			BIT_DIGITAL,	DrvJoy2 + 10,	"p2 fire 1"	},
	{"P2 Nuke",				BIT_DIGITAL,	DrvJoy2 + 9,	"p2 fire 2"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy3 + 3,	"service"	},
	{"Tilt",				BIT_DIGITAL,	DrvJoy3 + 2,	"tilt"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};

STDINPUTINFO(Spclords)

static struct BurnInputInfo MotofrenInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	{"P1 Start / Fire",		BIT_DIGITAL,	DrvJoy1 + 8,	"p1 start"	},
	A("P1 Handlebar",		BIT_ANALOG_REL, &Analog[0],		"p1 x-axis"	),
	A("P1 Accelerator",		BIT_ANALOG_REL, &Analog[1],		"p1 fire 1"	),
	{"P1 Aux 1",			BIT_DIGITAL,	DrvJoy1 + 11,	"p1 fire 2"	},
	{"P1 Aux 2",			BIT_DIGITAL,	DrvJoy1 + 10,	"p1 fire 3"	},
	{"P1 Aux 3",			BIT_DIGITAL,	DrvJoy1 + 9,	"p1 fire 4"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy3 + 3,	"service"	},
	{"Tilt",				BIT_DIGITAL,	DrvJoy3 + 2,	"tilt"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};

STDINPUTINFO(Motofren)

static struct BurnInputInfo RrrevengInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	{"P1 Start / Fire",		BIT_DIGITAL,	DrvJoy1 + 8,	"p1 start"	},
	A("P1 Wheel",			BIT_ANALOG_REL, &Analog[0],		"p1 x-axis"	),
	A("P1 Accelerator",		BIT_ANALOG_REL, &Analog[1],		"p1 fire 1"	),
	{"P1 Left Trigger",		BIT_DIGITAL,	DrvJoy1 + 10,	"p1 fire 2"	},
	{"P1 Left Thumb",		BIT_DIGITAL,	DrvJoy1 + 14,	"p1 fire 4"	},
	{"P1 Right Trigger",	BIT_DIGITAL,	DrvJoy1 + 9,	"p1 fire 3"	},
	{"P1 Right Thumb",		BIT_DIGITAL,	DrvJoy1 + 11,	"p1 fire 5"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	{"P2 Start",			BIT_DIGITAL,	DrvJoy2 + 8,	"p2 start"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy3 + 3,	"service"	},
	{"Tilt",				BIT_DIGITAL,	DrvJoy3 + 2,	"tilt"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};
#undef A

STDINPUTINFO(Rrreveng)

static struct BurnDIPInfo SpclordsDIPList[]=
{
	DIP_OFFSET(0x12)
	{0x00, 0xff, 0xff, 0x40, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

STDDIPINFO(Spclords)

static struct BurnDIPInfo MotofrenDIPList[]=
{
	DIP_OFFSET(0x0b)
	{0x00, 0xff, 0xff, 0x40, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

STDDIPINFO(Motofren)

static struct BurnDIPInfo RrrevengDIPList[]=
{
	DIP_OFFSET(0x0d)
	{0x00, 0xff, 0xff, 0x40, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

STDDIPINFO(Rrreveng)

static void DrvPartialDraw(INT32 line);

static void set_irq(INT32 line, INT32 state)
{
	SekSetVIRQLine(line, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static void update_interrupts()
{
	set_irq(5, atarijsa_int_state);
}

// catch the sound cpu up with the 68020, plus a head start
static void sound_sync(INT32 ahead)
{
	const INT32 cycles = (SekTotalCycles() / 8) + ahead - M6502TotalCycles();

	if (cycles <= 0) return;

	if (sound_halted) {
		M6502Idle(cycles);
	} else {
		M6502Run(cycles);
	}
}

static UINT8 sound_read()
{
	sound_sync(0);

	return AtariJSARead() & 0xff;
}

static void sound_write(UINT8 data)
{
	sound_sync(0);
	AtariJSAWrite(data);

	// rrreveng sends the next command without waiting for the 6502, music stops when one gets lost
	if (game_select == GAME_RRREVENG) sound_sync(1789773 / 20000); // 50us
}

// protection
//
// All games have a FPGA that gets a key table and then deciphers words. It loads the word into a
// LFSR and clocks it n times, n depends on the key byte that belongs to the address that the word
// was written to. The mode changes when certain addresses are read.

enum { XGA_RESET = 0, XGA_SETKEY, XGA_DECIPHER, XGA_PROCESS, XGA_RESULT };

static inline UINT16 xga_parity(UINT16 x)
{
	x ^= x >> 8;
	x ^= x >> 4;
	x ^= x >> 2;
	x ^= x >> 1;
	return x & 1;
}

static void xga_init()
{
	const UINT8 feedback = (game_select == GAME_MOTOFREN) ? 0x6a : 0x53;
	UINT8 state = 1;

	memset(xga_clocks, 14, sizeof(xga_clocks));

	for (INT32 clocks = 126; clocks >= 15; clocks--) {
		xga_clocks[state ^ 0x28] = clocks;
		state = ((state << 1) | xga_parity(state & feedback)) & 0x7f;
	}
}

static void xga_reset()
{
	memset(xga_ram, 0, 0x800 * sizeof(UINT16));
	xga_mode = (game_select == GAME_MOTOFREN) ? XGA_RESET : XGA_SETKEY;
	xga_address = 0;
	xga_cipher = 0;
	xga_reply = 0;
	xga_poly_address = 0;
	xga_poly_lsb = 0;
}

static UINT16 xga_decipher(UINT16 cipher, UINT8 key, UINT16 taps)
{
	if (key & 0x80) key ^= 0xa8;
	INT32 clocks = xga_clocks[key];

	UINT16 state = cipher ? cipher : 1;
	if (cipher == 0) clocks--;

	UINT16 previous = state;
	INT32 early = 0;

	for (INT32 i = 0; i < clocks; i++) {
		previous = state;
		state = (state << 1) | xga_parity(state & taps);
		if (state == 1) early = 1;
	}

	// passing state 1 is one clock short, landing on it is 0
	if (!early) return state;
	return (state == 1) ? 0 : previous;
}

// 136094-0072
static UINT16 motofren_xga_read(UINT32 offset)
{
	switch (offset & ~2)
	{
		case 0x0fc0:
			xga_mode = XGA_RESET;
		break;

		case 0x0010:
			xga_mode = XGA_SETKEY;
		break;

		case 0x0008:
			if (xga_mode == XGA_DECIPHER) xga_mode = XGA_RESULT;
		break;

		case 0x0020:
			xga_mode = XGA_DECIPHER;
		break;
	}

	if (xga_mode == XGA_DECIPHER) {
		return (offset == 0x0400) ? 0x8000 : 0; // ready
	}

	if (xga_mode == XGA_RESULT && (offset - 0x400) == (xga_address & 0x1ff))
	{
		const INT32 key = BITSWAP16(xga_address, 15, 15, 15, 15, 15, 15, 10, 9, 5, 7, 6, 1, 3, 8, 2, 4) & 0x3ff;

		return xga_decipher(xga_cipher, xga_ram[key ^ 0x099], 0x8016);
	}

	return 0;
}

static void motofren_xga_write(UINT32 offset, UINT16 data)
{
	switch (xga_mode)
	{
		case XGA_SETKEY:
			xga_ram[offset >> 1] = data;
		break;

		case XGA_DECIPHER:
			xga_address = offset;
			xga_cipher = data;
		break;
	}
}

// 136095-0072
static UINT16 spclords_xga_read(UINT32 offset)
{
	switch (offset)
	{
		case 0x0020:
			xga_mode = XGA_SETKEY;
		break;

		case 0x0042:
			xga_mode = XGA_DECIPHER;
		break;

		case 0x0c00:
			xga_mode = XGA_PROCESS;
		return 0xffff; // ready

		case 0x0fc0:
			xga_mode = XGA_RESULT;
		return xga_reply;
	}

	return 0;
}

static void spclords_xga_write(UINT32 offset, UINT16 data)
{
	switch (xga_mode)
	{
		case XGA_SETKEY:
			xga_ram[offset >> 1] = data;
		break;

		case XGA_DECIPHER:
		{
			const INT32 key = BITSWAP16(offset, 15, 15, 15, 15, 12, 11, 10, 9, 6, 3, 5, 4, 1, 7, 2, 8) & 0x7ff;
			const UINT16 taps = ((game_select == GAME_RRREVENG) ? 0xf000 : 0xc100) | xga_poly_lsb;

			xga_reply = xga_decipher(data, xga_ram[key ^ 0x0b3], taps);
		}
		break;
	}
}

static UINT16 __fastcall xga_read_word(UINT32 address)
{
	address &= 0xffe;

	return (game_select == GAME_MOTOFREN) ? motofren_xga_read(address) : spclords_xga_read(address);
}

static UINT8 __fastcall xga_read_byte(UINT32 address)
{
	return xga_read_word(address) >> ((~address & 1) * 8);
}

static void __fastcall xga_write_word(UINT32 address, UINT16 data)
{
	address &= 0xffe;

	if (game_select == GAME_MOTOFREN) {
		motofren_xga_write(address, data);
	} else {
		spclords_xga_write(address, data);
	}
}

static void __fastcall xga_write_byte(UINT32 address, UINT8 data)
{
	xga_write_word(address, data << ((~address & 1) * 8));
}

// link ram 0xc80c00 - 0xc80fff. reading back the last word written to the final 0x100 bytes sets the feedback

static UINT16 __fastcall link_read_word(UINT32 address)
{
	address &= 0xffe;

	const UINT16 data = BURN_ENDIAN_SWAP_INT16(*((UINT16*)(DrvExtRAM + address)));

	if (address >= 0xf00 && address == xga_poly_address) {
		xga_poly_lsb = data & 0xff;
	}

	return data;
}

static UINT8 __fastcall link_read_byte(UINT32 address)
{
	return link_read_word(address) >> ((~address & 1) * 8);
}

static void __fastcall link_write_word(UINT32 address, UINT16 data)
{
	address &= 0xffe;

	*((UINT16*)(DrvExtRAM + address)) = BURN_ENDIAN_SWAP_INT16(data);

	if (address >= 0xf00) xga_poly_address = address;
}

static void __fastcall link_write_byte(UINT32 address, UINT8 data)
{
	DrvExtRAM[(address & 0xfff) ^ 1] = data;

	if ((address & 0xfff) >= 0xf00) xga_poly_address = address & 0xffe;
}

// palette

static void palette_write(INT32 offset)
{
	const UINT16 data = BURN_ENDIAN_SWAP_INT16(DrvPalRAM[offset]);
	const INT32 i = data >> 15;

	const UINT8 r = pal6bit(((data >> 9) & 0x3e) | i);
	const UINT8 g = pal6bit(((data >> 4) & 0x3e) | i);
	const UINT8 b = pal6bit(((data << 1) & 0x3e) | i);

	DrvPalette[offset] = BurnHighCol(r, g, b, 0);
}

static void __fastcall palette_write_word(UINT32 address, UINT16 data)
{
	const INT32 offset = (address & 0xffe) >> 1;

	DrvPalRAM[offset] = BURN_ENDIAN_SWAP_INT16(data);
	palette_write(offset);
}

static void __fastcall palette_write_byte(UINT32 address, UINT8 data)
{
	((UINT8*)DrvPalRAM)[(address & 0xfff) ^ 1] = data;
	palette_write((address & 0xffe) >> 1);
}

// ADC0809. conversion starts with the read of the previous result

#define ADC_CYCLES(x)	((x) * 16)

static void adc_update()
{
	if (!adc_active) return;

	const INT32 elapsed = SekTotalCycles() - adc_start;

	if (elapsed >= ADC_CYCLES(2)) {
		adc_data = DrvAnalog[adc_address];
		adc_eoc = 0;
	}

	if (elapsed >= ADC_CYCLES(2 + 64)) {
		adc_eoc = 1;
		adc_active = 0;
	}
}

static UINT8 adc_read(INT32 offset)
{
	adc_update();

	if (stick_sweep == 0) stick_sweep = 1;

	const UINT8 ret = adc_data;

	adc_address = offset;
	adc_active = 1;
	adc_start = SekTotalCycles();

	return ret;
}

// main cpu

static void mo_control_write(UINT8 data)
{
	if (mo_control == data) return;
	mo_control = data;

	DrvPartialDraw(scanline);

	// sprite ram isn't buffered, get the current contents just before the sprites are rendered
	if (data & ATARIRLE_CONTROL_MOGO) {
		for (INT32 i = 0; i < 0x800; i++) atarirle_0_spriteram_w(i);
	}

	atarirle_control_w(0, data, scanline);
}

static void latch_write(UINT16 data, UINT16 mask)
{
	if (mask & 0xff00) {
		mo_control_write((data >> 11) & 7);
	}

	if (mask & 0x00ff) {
		sound_sync(0);

		const INT32 halt = (~data >> 4) & 1;
		if (halt && !sound_halted) M6502Reset();
		sound_halted = halt;
	}
}

static UINT16 __fastcall atarigx2_read_word(UINT32 address)
{
	if ((address & 0xfffff0) == 0xd00000) {
		return (adc_read((address >> 1) & 7) << 8) | 0xff;
	}

	if ((address & 0xfff000) == 0xd20000) {
		if (eeprom_unlocked) return 0xffff;
		return (DrvEEPROM[(address >> 1) & 0x7ff] << 8) | 0xff;
	}

	switch (address & ~1)
	{
		case 0xe80000:
		return DrvInputs[0];

		case 0xe80002:
		return DrvInputs[1];

		case 0xe82000:
		case 0xe82002:
		{
			sound_sync(0);
			adc_update();

			UINT16 ret = 0xff37 | (DrvDips[0] & 0x40);
			if (adc_eoc) ret |= 0x08;
			if (atarigen_sound_to_cpu_ready) ret &= ~0x10;
			if (atarigen_cpu_to_sound_ready) ret &= ~0x20;
			if (vblank) ret |= 0x80;
			return ret;
		}

		case 0xe82004:
		case 0xe82006:
		return 0xffff;

		case 0xe86000:
		return (sound_read() << 8) | 0xff;
	}

	return 0xffff;
}

static UINT8 __fastcall atarigx2_read_byte(UINT32 address)
{
	// don't start a conversion from the unconnected byte
	if ((address & 0xfffff1) == 0xd00001) return 0xff;

	// nor clear the sound latch
	if (address == 0xe86001) return 0xff;

	return atarigx2_read_word(address & ~1) >> ((~address & 1) * 8);
}

static void atarigx2_write(UINT32 address, UINT16 data, UINT16 mask)
{
	if ((address & 0xfff000) == 0xd20000) {
		if ((mask & 0xff00) && eeprom_unlocked) {
			DrvEEPROM[(address >> 1) & 0x7ff] = data >> 8;
			eeprom_unlocked = 0; // locks after every write
		}
		return;
	}

	if ((address & 0xfe0000) == 0xd80000) {
		eeprom_unlocked = 1;
		return;
	}

	switch (address & ~1)
	{
		case 0xe06000:
			if (mask & 0xff00) sound_write(data >> 8);
		return;

		case 0xe08000:
			latch_write(data, mask);
		return;

		case 0xe0c000:
		case 0xe0c002:
			set_irq(4, 0);
		return;

		case 0xe0e000: // watchdog
		case 0xe0e002:
		return;
	}
}

static void __fastcall atarigx2_write_word(UINT32 address, UINT16 data)
{
	atarigx2_write(address, data, 0xffff);
}

static void __fastcall atarigx2_write_byte(UINT32 address, UINT8 data)
{
	const INT32 shift = (~address & 1) * 8;
	atarigx2_write(address & ~1, data << shift, 0xff << shift);
}

// video ram 0xd7a000 - 0xd7a3ff, has the sprite command register

static void __fastcall mo_command_write_word(UINT32 address, UINT16 data)
{
	*((UINT16*)(DrvVidRAM + (address & 0xfffe))) = BURN_ENDIAN_SWAP_INT16(data);

	if ((address & ~1) == 0xd7a202) {
		atarirle_command_w(0, (data == 2) ? ATARIRLE_COMMAND_CHECKSUM : ATARIRLE_COMMAND_DRAW);
	}
}

static void __fastcall mo_command_write_byte(UINT32 address, UINT8 data)
{
	const INT32 shift = (~address & 1) * 8;

	DrvVidRAM[(address & 0xffff) ^ 1] = data;

	if ((address & ~1) == 0xd7a202) {
		atarirle_command_w(0, ((data << shift) == 2) ? ATARIRLE_COMMAND_CHECKSUM : ATARIRLE_COMMAND_DRAW);
	}
}

// tilemaps

static tilemap_scan( pf )
{
	return (((col & 0x40) ^ 0x40) << 6) | ((row & 0x3f) << 6) | (col & 0x3f);
}

static tilemap_callback( pf )
{
	const UINT16 data = BURN_ENDIAN_SWAP_INT16(DrvPfRAM[offs]);

	TILE_SET_INFO(0, (pf_tile_bank << 12) | (data & 0xfff), ((pf_color_bank & 3) << 3) | ((data >> 12) & 7), (data & 0x8000) ? TILE_FLIPX : 0);
}

static tilemap_callback( alpha )
{
	const UINT16 data = BURN_ENDIAN_SWAP_INT16(DrvAlphaRAM[offs]);

	TILE_SET_INFO(1, data & 0xfff, data >> 12, (data & 0x8000) ? TILE_OPAQUE : 0);
}

static INT32 DrvDoReset(INT32 clear_mem)
{
	if (clear_mem) {
		memset(AllRam, 0, RamEnd - AllRam);
	}

	SekOpen(0);
	SekReset();
	for (INT32 i = 1; i < 8; i++) set_irq(i, 0);
	AtariJSAReset();
	SekClose();

	atarirle_control_w(0, 0, 0);
	atarirle_command_w(0, ATARIRLE_COMMAND_NOP);
	atarirle_eof();
	BurnBitmapFill(1, 0);
	BurnBitmapFill(2, 0);

	xga_reset();

	vblank = 0;
	eeprom_unlocked = 0;
	sound_halted = 0;
	mo_control = 0;

	pf_scrollx = 0;
	pf_scrolly = 0;
	pf_color_bank = 0;
	pf_tile_bank = 0;

	adc_active = 0;
	adc_address = 0;
	adc_data = 0xff;
	adc_eoc = 1;
	adc_start = 0;
	stick_sweep = 0;

	scanline = 0;
	last_drawn = 0;

	nExtraCycles[0] = nExtraCycles[1] = 0;

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	Drv68KROM		= Next; Next += 0x080000;
	DrvM6502ROM		= Next; Next += 0x010000;
	DrvGfxROM0		= Next; Next += 0x400000;
	DrvGfxROM1		= Next; Next += 0x040000;
	DrvGfxROM2		= Next; Next += 0x700000;

	MSM6295ROM		= Next;
	DrvSndROM		= Next; Next += 0x100000;

	DrvEEPROM		= Next; Next += 0x000800;

	DrvPalette		= (UINT32*)Next; Next += 0x0800 * sizeof(UINT32);

	AllRam			= Next;

	Drv68KRAM		= Next; Next += 0x008000;
	DrvExtRAM		= Next; Next += 0x001000;
	DrvVidRAM		= Next; Next += 0x010000;
	DrvPalRAM		= (UINT16*)Next; Next += 0x001000;
	xga_ram			= (UINT16*)Next; Next += 0x001000;

	DrvPfRAM		= (UINT16*)(DrvVidRAM + 0x2000);
	DrvAlphaRAM		= (UINT16*)(DrvVidRAM + 0x6000);

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 DrvLoadRoms()
{
	struct BurnRomInfo ri;
	INT32 nPrg = 0, nTile = 0, nSprite = 0, nSample = 0;

	for (INT32 i = 0; BurnDrvGetRomInfo(&ri, i) == 0; i++)
	{
		switch (ri.nType & 7)
		{
			case 1: // the 68020 is big endian, words are swapped
				if (BurnLoadRom(Drv68KROM + (nPrg ^ 1), i, 4)) return 1;
				nPrg++;
			break;

			case 2:
				if (BurnLoadRom(DrvM6502ROM, i, 1)) return 1;
			break;

			case 3:
				if (BurnLoadRom(DrvGfxROM0 + nTile, i, 1)) return 1;
				nTile += ri.nLen;
			break;

			case 4:
				if (BurnLoadRom(DrvGfxROM1, i, 1)) return 1;
			break;

			case 5: // high byte first
				if (BurnLoadRom(DrvGfxROM2 + (nSprite >> 1) * 0x100000 + (~nSprite & 1), i, 2)) return 1;
				nSprite++;
			break;

			case 6:
				if (BurnLoadRom(DrvSndROM + nSample, i, 1)) return 1;
				nSample += ri.nLen;
			break;
		}
	}

	nGfxROM0Len = (game_select == GAME_SPCLORDS) ? 0x060000 : 0x180000; // spclords only has planes 0-3
	nGfxROM2Len = (nSprite >> 1) * 0x100000;

	return 0;
}

static INT32 DrvGfxDecode()
{
	const INT32 plane = (nGfxROM0Len / 3) * 8;

	INT32 XOffs0[8] = { plane+0, plane+4, 0, 4, plane+8, plane+12, 8, 12 };
	INT32 XOffs1[8] = { 3, 2, 1, 0, 11, 10, 9, 8 };
	INT32 XOffs2[8] = { STEP8(0,4) };
	INT32 YOffs0[8] = { STEP8(0,16) };
	INT32 YOffs2[8] = { STEP8(0,32) };
	INT32 Plane0[4] = { 0, 1, 2, 3 };
	INT32 Plane1[2] = { plane*2+0, plane*2+4 };

	const INT32 tiles = plane / 0x80;

	UINT8 *tmp0 = (UINT8*)BurnMalloc(nGfxROM0Len);
	UINT8 *tmp1 = (UINT8*)BurnMalloc(tiles * 8 * 8);

	if (tmp0 == NULL || tmp1 == NULL) {
		BurnFree(tmp0);
		BurnFree(tmp1);
		return 1;
	}

	memcpy(tmp0, DrvGfxROM0, nGfxROM0Len);

	// planes 0-3 and 4-5 have a different layout
	GfxDecode(tiles, 4, 8, 8, Plane0, XOffs0, YOffs0, 0x080, tmp0, DrvGfxROM0);
	GfxDecode(tiles, 2, 8, 8, Plane1, XOffs1, YOffs0, 0x080, tmp0, tmp1);

	for (INT32 i = 0; i < tiles * 8 * 8; i++) {
		DrvGfxROM0[i] |= tmp1[i] << 4;
	}

	memcpy(tmp0, DrvGfxROM1, 0x20000);

	GfxDecode(0x1000, 4, 8, 8, Plane0, XOffs2, YOffs2, 0x100, tmp0, DrvGfxROM1);

	BurnFree(tmp0);
	BurnFree(tmp1);

	return 0;
}

static INT32 DrvInit(INT32 game)
{
	struct atarirle_desc modesc =
	{
		0,							// region where the GFX data lives
		256,						// number of entries in sprite RAM
		0,							// left clip coordinate
		0,							// right clip coordinate

		0x0400,						// base palette entry
		0x0400,						// maximum number of colors

		{{ 0x7fff,0,0,0,0,0,0,0 }},	// mask for the code index
		{{ 0,0x03f0,0,0,0,0,0,0 }},	// mask for the color
		{{ 0,0,0xffc0,0,0,0,0,0 }},	// mask for the X position
		{{ 0,0,0,0xffc0,0,0,0,0 }},	// mask for the Y position
		{{ 0,0,0,0,0xffff,0,0,0 }},	// mask for the scale factor
		{{ 0x8000,0,0,0,0,0,0,0 }},	// mask for the horizontal flip
		{{ 0,0,0,0,0,0,0x00ff,0 }},	// mask for the order
		{{ 0,0x0e00,0,0,0,0,0,0 }},	// mask for the priority
		{{ 0,0,0,0,0,0,0,0 }}		// mask for the VRAM target
	};

	game_select = game;
	pf_color_base = 0;

	if (game_select == GAME_MOTOFREN) {
		modesc.palettebase = 0x200;
		modesc.maxcolors = 0x200;
		modesc.colormask.data[1] = 0x01f0;
		pf_color_base = 0x400;
	}

	BurnSetRefreshRate(59.92);

	BurnAllocMemIndex();

	if (DrvLoadRoms()) return 1;
	if (DrvGfxDecode()) return 1;

	memset(DrvEEPROM, 0xff, 0x800);

	xga_init();

	SekInit(0, 0x68ec020);
	SekOpen(0);
	SekMapMemory(Drv68KROM,				0x000000, 0x07ffff, MAP_ROM);
	SekMapMemory(DrvExtRAM,				0xc80000, 0xc80fff, MAP_RAM);
	SekMapMemory((UINT8*)DrvPalRAM,		0xd40000, 0xd40fff, MAP_ROM);
	SekMapMemory(DrvVidRAM,				0xd70000, 0xd7ffff, MAP_RAM);
	SekMapMemory(Drv68KRAM,				0xff8000, 0xffffff, MAP_RAM);

	SekSetReadByteHandler(0,			atarigx2_read_byte);
	SekSetReadWordHandler(0,			atarigx2_read_word);
	SekSetWriteByteHandler(0,			atarigx2_write_byte);
	SekSetWriteWordHandler(0,			atarigx2_write_word);

	SekMapHandler(1,					0xca0000, 0xca0fff, MAP_RAM);
	SekSetReadByteHandler(1,			xga_read_byte);
	SekSetReadWordHandler(1,			xga_read_word);
	SekSetWriteByteHandler(1,			xga_write_byte);
	SekSetWriteWordHandler(1,			xga_write_word);

	SekMapHandler(2,					0xd40000, 0xd40fff, MAP_WRITE);
	SekSetWriteByteHandler(2,			palette_write_byte);
	SekSetWriteWordHandler(2,			palette_write_word);

	SekMapHandler(3,					0xd7a000, 0xd7a3ff, MAP_WRITE);
	SekSetWriteByteHandler(3,			mo_command_write_byte);
	SekSetWriteWordHandler(3,			mo_command_write_word);

	if (game_select != GAME_MOTOFREN) {
		SekMapHandler(4,				0xc80c00, 0xc80fff, MAP_READ | MAP_WRITE);
		SekSetReadByteHandler(4,		link_read_byte);
		SekSetReadWordHandler(4,		link_read_word);
		SekSetWriteByteHandler(4,		link_write_byte);
		SekSetWriteWordHandler(4,		link_write_word);
	}
	SekClose();

	switch (game_select)
	{
		case GAME_SPCLORDS:
			// twin cabinets have one speaker for each board, a single board only plays on the left one
			AtariJSA3Init(DrvM6502ROM, &update_interrupts, DrvSndROM, DrvSndROM, 0, 1, 0.60);
		break;

		case GAME_MOTOFREN:
			AtariJSA3Init(DrvM6502ROM, &update_interrupts, DrvSndROM, DrvSndROM, 0, 0, 0.60);
		break;

		case GAME_RRREVENG:
			AtariJSA3Init(DrvM6502ROM, &update_interrupts, DrvSndROM, NULL, 1, 1, 0.30);
		break;
	}

	GenericTilesInit();

	GenericTilemapInit(0, pf_map_scan, pf_map_callback, 8, 8, 128, 64);
	GenericTilemapInit(1, TILEMAP_SCAN_ROWS, alpha_map_callback, 8, 8, 64, 32);
	// the pixels are 6bpp, but the colors are only 32 pens apart
	GenericTilemapSetGfx(0, DrvGfxROM0, 5, 8, 8, (nGfxROM0Len / 3) * 8, pf_color_base, 0x1f);
	GenericTilemapSetGfx(1, DrvGfxROM1, 4, 8, 8, 0x040000, 0, 0x0f);
	GenericTilemapSetTransparent(1, 0);

	atarirle_0_spriteram = (UINT16*)(DrvVidRAM + 0x8000);
	atarirle_init(0, &modesc, DrvGfxROM2, nGfxROM2Len);

	DrvDoReset(1);

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	SekExit();
	AtariJSAExit();
	atarirle_exit();

	BurnFreeMemIndex();

	return 0;
}

// draw everything up to and including this line
static void DrvPartialDraw(INT32 line)
{
	const INT32 start = last_drawn;
	const INT32 end = (line >= nScreenHeight) ? nScreenHeight : (line + 1);

	if (start >= end) return;
	last_drawn = end;

	if (pBurnDraw == NULL) return;

	GenericTilesSetClip(0, nScreenWidth, start, end);

	if (nBurnLayer & 1) {
		GenericTilemapSetScrollX(0, pf_scrollx);
		GenericTilemapSetScrollY(0, pf_scrolly);
		GenericTilemapDraw(0, pTransDraw, TMAP_FORCEOPAQUE);
	} else {
		memset(pTransDraw + start * nScreenWidth, 0, (end - start) * nScreenWidth * sizeof(UINT16));
	}

	if (nSpriteEnable & 1) {
		const UINT16 *mo = atarirle_get_vram(0, 0) + start * nScreenWidth;
		UINT16 *dst = pTransDraw + start * nScreenWidth;
		const INT32 pfpri = pf_color_bank >> 2;

		for (INT32 i = 0; i < (end - start) * nScreenWidth; i++) {
			if (mo[i] && (mo[i] >> ATARIRLE_PRIORITY_SHIFT) >= pfpri) {
				dst[i] = mo[i] & ATARIRLE_DATA_MASK;
			}
		}
	}

	if (nBurnLayer & 2) GenericTilemapDraw(1, pTransDraw, 0);

	GenericTilesClearClip();
}

// latch the playfield scroll and banks for the next 8 lines
static void scanline_update(INT32 line)
{
	INT32 offset = ((line & ~7) << 3) + 48;
	if (offset >= 0x800) return;

	for (INT32 i = 0; i < 8; i++)
	{
		UINT16 word = BURN_ENDIAN_SWAP_INT16(DrvAlphaRAM[offset++]);

		if (word & 0x8000)
		{
			const INT32 scroll = (word >> 5) & 0x3ff;
			const INT32 bank = word & 0x1f;

			if (scroll != pf_scrollx || bank != pf_color_bank) {
				if (line + i > 0) DrvPartialDraw(line + i - 1);
				pf_scrollx = scroll;
				pf_color_bank = bank;
			}
		}

		word = BURN_ENDIAN_SWAP_INT16(DrvAlphaRAM[offset++]);

		if (word & 0x8000)
		{
			const INT32 scroll = ((word >> 6) - (line + i)) & 0x1ff;
			const INT32 bank = word & 0x0f;

			if (scroll != pf_scrolly || bank != pf_tile_bank) {
				if (line + i > 0) DrvPartialDraw(line + i - 1);
				pf_scrolly = scroll;
				pf_tile_bank = bank;
			}
		}
	}
}

// the layers were already drawn in DrvPartialDraw()
static INT32 DrvDraw()
{
	if (DrvRecalc) {
		for (INT32 i = 0; i < 0x800; i++) palette_write(i);
		DrvRecalc = 0;
	}

	BurnTransferCopy(DrvPalette);

	return 0;
}

static void DrvMakeInputs()
{
	DrvInputs[0] = 0xffff;
	DrvInputs[1] = 0xffff;
	DrvInputs[2] = 0x0040;

	for (INT32 i = 0; i < 16; i++) {
		DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
		DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
		DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
	}

	atarijsa_input_port = DrvInputs[2];
	atarijsa_test_mask = 0x40;
	atarijsa_test_port = DrvDips[0] & atarijsa_test_mask;

	memset(DrvAnalog, 0xff, sizeof(DrvAnalog));

	switch (game_select)
	{
		case GAME_SPCLORDS:
			DrvAnalog[4] = ProcessAnalog(Analog[0], 0, INPUT_DEADZONE, 0x10, 0xf0);
			DrvAnalog[1] = ProcessAnalog(Analog[1], 0, INPUT_DEADZONE, 0x10, 0xf0);
			DrvAnalog[2] = ProcessAnalog(Analog[2], 0, INPUT_DEADZONE, 0x10, 0xf0);
			DrvAnalog[3] = ProcessAnalog(Analog[3], 0, INPUT_DEADZONE, 0x10, 0xf0);

			// the game learns the range of the sticks while they're moved, and the ship keeps turning until
			// it has seen both ends. do that once, a second after it starts to read them
			if (stick_sweep > 0 && stick_sweep < 80) {
				if (stick_sweep >= 60) memset(DrvAnalog + 1, (stick_sweep < 70) ? 0x10 : 0xf0, 4);
				stick_sweep++;
			}
		break;

		case GAME_MOTOFREN:
			DrvAnalog[1] = ProcessAnalog(Analog[0], 1, INPUT_DEADZONE, 0x00, 0xff);
			DrvAnalog[2] = 0xff - ProcessAnalog(Analog[1], 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
		break;

		case GAME_RRREVENG:
			DrvAnalog[1] = ProcessAnalog(Analog[0], 0, INPUT_DEADZONE, 0x10, 0xf0);
			DrvAnalog[2] = ProcessAnalog(Analog[1], 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x10, 0xf0);
		break;
	}
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset(1);
	}

	DrvMakeInputs();

	SekNewFrame();
	M6502NewFrame();

	const INT32 nInterleave = 262;
	const INT32 nCyclesTotal[2] = { (INT32)((INT64)14318181 * 100 / nBurnFPS), (INT32)((INT64)14318181 * 100 / nBurnFPS) / 8 };
	INT32 nSoundBufferPos = 0;

	SekOpen(0);
	M6502Open(0);
	SekIdle(nExtraCycles[0]);
	M6502Idle(nExtraCycles[1]);

	vblank = 0;
	last_drawn = 0;

	for (INT32 i = 0; i < nInterleave; i++)
	{
		scanline = i;

		if (i == 240)
		{
			DrvPartialDraw(239);
			atarirle_eof();

			vblank = 1;
			set_irq(4, 1);
		}

		if ((i & 7) == 0) scanline_update(i);

		const INT32 target = (INT32)((INT64)nCyclesTotal[0] * (i + 1) / nInterleave);
		if (target > SekTotalCycles()) SekRun(target - SekTotalCycles());

		sound_sync(0);
		AtariJSAInterruptUpdate(nInterleave);

		if (pBurnSoundOut && (i & 1)) {
			INT32 nSegment = nBurnSoundLen / (nInterleave / 2);
			AtariJSAUpdate(pBurnSoundOut + (nSoundBufferPos << 1), nSegment);
			nSoundBufferPos += nSegment;
		}
	}

	if (pBurnSoundOut) {
		INT32 nSegment = nBurnSoundLen - nSoundBufferPos;
		if (nSegment > 0) {
			AtariJSAUpdate(pBurnSoundOut + (nSoundBufferPos << 1), nSegment);
		}
	}

	nExtraCycles[0] = SekTotalCycles() - nCyclesTotal[0];
	nExtraCycles[1] = M6502TotalCycles() - nCyclesTotal[1];
	adc_start -= nCyclesTotal[0];

	M6502Close();
	SekClose();

	if (pBurnDraw) {
		BurnDrvRedraw();
	}

	return 0;
}

static INT32 DrvScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029722;
	}

	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");
	}

	if (nAction & ACB_NVRAM) {
		ScanVar(DrvEEPROM, 0x800, "NV RAM");
	}

	if (nAction & ACB_DRIVER_DATA) {
		SekScan(nAction);
		AtariJSAScan(nAction, pnMin);
		atarirle_scan(nAction, pnMin);

		// the sprites aren't rendered every frame
		ScanVar(BurnBitmapGetBitmap(1), nScreenWidth * nScreenHeight * sizeof(UINT16), "Sprite Bitmap 0");
		ScanVar(BurnBitmapGetBitmap(2), nScreenWidth * nScreenHeight * sizeof(UINT16), "Sprite Bitmap 1");

		SCAN_VAR(eeprom_unlocked);
		SCAN_VAR(sound_halted);
		SCAN_VAR(mo_control);
		SCAN_VAR(pf_scrollx);
		SCAN_VAR(pf_scrolly);
		SCAN_VAR(pf_color_bank);
		SCAN_VAR(pf_tile_bank);
		SCAN_VAR(xga_mode);
		SCAN_VAR(xga_address);
		SCAN_VAR(xga_cipher);
		SCAN_VAR(xga_reply);
		SCAN_VAR(xga_poly_address);
		SCAN_VAR(xga_poly_lsb);
		SCAN_VAR(adc_active);
		SCAN_VAR(adc_address);
		SCAN_VAR(adc_data);
		SCAN_VAR(adc_eoc);
		SCAN_VAR(adc_start);
		SCAN_VAR(stick_sweep);
		SCAN_VAR(nExtraCycles);
	}

	return 0;
}

static INT32 SpclordsInit()
{
	return DrvInit(GAME_SPCLORDS);
}

static INT32 MotofrenInit()
{
	return DrvInit(GAME_MOTOFREN);
}

static INT32 RrrevengInit()
{
	return DrvInit(GAME_RRREVENG);
}


// Space Lords (rev C)

static struct BurnRomInfo spclordsRomDesc[] = {
	{ "main0rc.095",          0x020000, 0x82ddf575, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "main1rc.095",          0x020000, 0x69d64819, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "main2rc.095",          0x020000, 0x49d30630, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "main3rc.095",          0x020000, 0x3872424c, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "136095.80a",           0x010000, 0x33bc0ede, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "136095.30a",           0x020000, 0x27e0cfec, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "136095.31a",           0x020000, 0x5529cdc7, 3 | BRF_GRA },                 //  6
	{ "136095.25a",           0x020000, 0x1669496e, 4 | BRF_GRA },                 //  7 Alphanumerics
	{ "136095.41b",           0x080000, 0x02ce7e07, 5 | BRF_GRA },                 //  8 RLE Sprites
	{ "136095.40b",           0x080000, 0xabb80720, 5 | BRF_GRA },                 //  9
	{ "136095.43b",           0x080000, 0x26526345, 5 | BRF_GRA },                 // 10
	{ "136095.42b",           0x080000, 0xc7a163df, 5 | BRF_GRA },                 // 11
	{ "136095.45b",           0x080000, 0x53d01714, 5 | BRF_GRA },                 // 12
	{ "136095.44b",           0x080000, 0x60a16e4d, 5 | BRF_GRA },                 // 13
	{ "136095.47b",           0x080000, 0x41c873a3, 5 | BRF_GRA },                 // 14
	{ "136095.46b",           0x080000, 0xe885aece, 5 | BRF_GRA },                 // 15
	{ "136095.49b",           0x080000, 0x7af90faf, 5 | BRF_GRA },                 // 16
	{ "136095.48b",           0x080000, 0x6c553406, 5 | BRF_GRA },                 // 17
	{ "136095.51b",           0x080000, 0x97541074, 5 | BRF_GRA },                 // 18
	{ "136095.50b",           0x080000, 0xa1c11ae8, 5 | BRF_GRA },                 // 19
	{ "136095.81a",           0x080000, 0x212560dd, 6 | BRF_SND },                 // 20 OKI6295 Samples
	{ "136095-001a.bin",      0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 21 Growth Renderer Microcode
	{ "136095-002a.bin",      0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 22
	{ "136095-003a.bin",      0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 23
};

STD_ROM_PICK(spclords)
STD_ROM_FN(spclords)

struct BurnDriver BurnDrvSpclords = {
	"spclords", NULL, NULL, NULL, "1992",
	"Space Lords (rev C)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, spclordsRomInfo, spclordsRomName, NULL, NULL, NULL, NULL, SpclordsInputInfo, SpclordsDIPInfo,
	SpclordsInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Space Lords (rev B)

static struct BurnRomInfo spclordsbRomDesc[] = {
	{ "136095.21b",           0x020000, 0x2ba99ce2, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "136095.22b",           0x020000, 0x631c5009, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "136095.23b",           0x020000, 0xbc64ab63, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "136095.24b",           0x020000, 0x7284a01a, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "136095.80a",           0x010000, 0x33bc0ede, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "136095.30a",           0x020000, 0x27e0cfec, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "136095.31a",           0x020000, 0x5529cdc7, 3 | BRF_GRA },                 //  6
	{ "136095.25a",           0x020000, 0x1669496e, 4 | BRF_GRA },                 //  7 Alphanumerics
	{ "136095.41b",           0x080000, 0x02ce7e07, 5 | BRF_GRA },                 //  8 RLE Sprites
	{ "136095.40b",           0x080000, 0xabb80720, 5 | BRF_GRA },                 //  9
	{ "136095.43b",           0x080000, 0x26526345, 5 | BRF_GRA },                 // 10
	{ "136095.42b",           0x080000, 0xc7a163df, 5 | BRF_GRA },                 // 11
	{ "136095.45b",           0x080000, 0x53d01714, 5 | BRF_GRA },                 // 12
	{ "136095.44b",           0x080000, 0x60a16e4d, 5 | BRF_GRA },                 // 13
	{ "136095.47b",           0x080000, 0x41c873a3, 5 | BRF_GRA },                 // 14
	{ "136095.46b",           0x080000, 0xe885aece, 5 | BRF_GRA },                 // 15
	{ "136095.49b",           0x080000, 0x7af90faf, 5 | BRF_GRA },                 // 16
	{ "136095.48b",           0x080000, 0x6c553406, 5 | BRF_GRA },                 // 17
	{ "136095.51b",           0x080000, 0x97541074, 5 | BRF_GRA },                 // 18
	{ "136095.50b",           0x080000, 0xa1c11ae8, 5 | BRF_GRA },                 // 19
	{ "136095.81a",           0x080000, 0x212560dd, 6 | BRF_SND },                 // 20 OKI6295 Samples
	{ "136095-001a.bin",      0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 21 Growth Renderer Microcode
	{ "136095-002a.bin",      0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 22
	{ "136095-003a.bin",      0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 23
};

STD_ROM_PICK(spclordsb)
STD_ROM_FN(spclordsb)

struct BurnDriver BurnDrvSpclordsb = {
	"spclordsb", "spclords", NULL, NULL, "1992",
	"Space Lords (rev B)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, spclordsbRomInfo, spclordsbRomName, NULL, NULL, NULL, NULL, SpclordsInputInfo, SpclordsDIPInfo,
	SpclordsInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Space Lords (rev A, German)

static struct BurnRomInfo spclordsgRomDesc[] = {
	{ "german0.095",          0x020000, 0x5a885f8e, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "german1.095",          0x020000, 0x56f8d517, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "german2.095",          0x020000, 0x9527df10, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "german3.095",          0x020000, 0x0aaaad66, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "136095.80a",           0x010000, 0x33bc0ede, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "136095.30a",           0x020000, 0x27e0cfec, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "136095.31a",           0x020000, 0x5529cdc7, 3 | BRF_GRA },                 //  6
	{ "136095.25a",           0x020000, 0x1669496e, 4 | BRF_GRA },                 //  7 Alphanumerics
	{ "136095.41a",           0x080000, 0x5f9743ee, 5 | BRF_GRA },                 //  8 RLE Sprites
	{ "136095.40a",           0x080000, 0x99b26863, 5 | BRF_GRA },                 //  9
	{ "136095.43a",           0x080000, 0x9c0e09a5, 5 | BRF_GRA },                 // 10
	{ "136095.42a",           0x080000, 0x523bbb39, 5 | BRF_GRA },                 // 11
	{ "136095.45a",           0x080000, 0xac9bf600, 5 | BRF_GRA },                 // 12
	{ "136095.44a",           0x080000, 0x58949b04, 5 | BRF_GRA },                 // 13
	{ "136095.47a",           0x080000, 0x675fee50, 5 | BRF_GRA },                 // 14
	{ "136095.46a",           0x080000, 0xc948c7b6, 5 | BRF_GRA },                 // 15
	{ "136095.49a",           0x080000, 0x04af9a77, 5 | BRF_GRA },                 // 16
	{ "136095.48a",           0x080000, 0x5ad113aa, 5 | BRF_GRA },                 // 17
	{ "136095.51a",           0x080000, 0x4635c534, 5 | BRF_GRA },                 // 18
	{ "136095.50a",           0x080000, 0x94bde47d, 5 | BRF_GRA },                 // 19
	{ "136095.81a",           0x080000, 0x212560dd, 6 | BRF_SND },                 // 20 OKI6295 Samples
	{ "136095-001a.bin",      0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 21 Growth Renderer Microcode
	{ "136095-002a.bin",      0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 22
	{ "136095-003a.bin",      0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 23
};

STD_ROM_PICK(spclordsg)
STD_ROM_FN(spclordsg)

struct BurnDriver BurnDrvSpclordsg = {
	"spclordsg", "spclords", NULL, NULL, "1992",
	"Space Lords (rev A, German)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, spclordsgRomInfo, spclordsgRomName, NULL, NULL, NULL, NULL, SpclordsInputInfo, SpclordsDIPInfo,
	SpclordsInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Space Lords (rev A)

static struct BurnRomInfo spclordsaRomDesc[] = {
	{ "136095.21a",           0x020000, 0xfe8edb0b, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "136095.22a",           0x020000, 0xc2d2867b, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "136095.23a",           0x020000, 0x20a0e443, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "136095.24a",           0x020000, 0xd3f0439c, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "136095.80a",           0x010000, 0x33bc0ede, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "136095.30a",           0x020000, 0x27e0cfec, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "136095.31a",           0x020000, 0x5529cdc7, 3 | BRF_GRA },                 //  6
	{ "136095.25a",           0x020000, 0x1669496e, 4 | BRF_GRA },                 //  7 Alphanumerics
	{ "136095.41a",           0x080000, 0x5f9743ee, 5 | BRF_GRA },                 //  8 RLE Sprites
	{ "136095.40a",           0x080000, 0x99b26863, 5 | BRF_GRA },                 //  9
	{ "136095.43a",           0x080000, 0x9c0e09a5, 5 | BRF_GRA },                 // 10
	{ "136095.42a",           0x080000, 0x523bbb39, 5 | BRF_GRA },                 // 11
	{ "136095.45a",           0x080000, 0xac9bf600, 5 | BRF_GRA },                 // 12
	{ "136095.44a",           0x080000, 0x58949b04, 5 | BRF_GRA },                 // 13
	{ "136095.47a",           0x080000, 0x675fee50, 5 | BRF_GRA },                 // 14
	{ "136095.46a",           0x080000, 0xc948c7b6, 5 | BRF_GRA },                 // 15
	{ "136095.49a",           0x080000, 0x04af9a77, 5 | BRF_GRA },                 // 16
	{ "136095.48a",           0x080000, 0x5ad113aa, 5 | BRF_GRA },                 // 17
	{ "136095.51a",           0x080000, 0x4635c534, 5 | BRF_GRA },                 // 18
	{ "136095.50a",           0x080000, 0x94bde47d, 5 | BRF_GRA },                 // 19
	{ "136095.81a",           0x080000, 0x212560dd, 6 | BRF_SND },                 // 20 OKI6295 Samples
	{ "136095-001a.bin",      0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 21 Growth Renderer Microcode
	{ "136095-002a.bin",      0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 22
	{ "136095-003a.bin",      0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 23
};

STD_ROM_PICK(spclordsa)
STD_ROM_FN(spclordsa)

struct BurnDriver BurnDrvSpclordsa = {
	"spclordsa", "spclords", NULL, NULL, "1992",
	"Space Lords (rev A)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, spclordsaRomInfo, spclordsaRomName, NULL, NULL, NULL, NULL, SpclordsInputInfo, SpclordsDIPInfo,
	SpclordsInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Moto Frenzy

static struct BurnRomInfo motofrenRomDesc[] = {
	{ "136094-0021i.23e",     0x020000, 0x2c6ec446, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "136094-0022i.23j",     0x020000, 0xe7163e7b, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "136094-0023i.37e",     0x020000, 0x6b1c7626, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "136094-0024i.37j",     0x020000, 0x44c3cd2a, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "136094-0080a.12c",     0x010000, 0x0b1e565c, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "136094-0036a.2d",      0x080000, 0x1b63b493, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "136094-0037a.5d",      0x080000, 0x6d290056, 3 | BRF_GRA },                 //  6
	{ "136094-0038a.8d",      0x080000, 0x38197c88, 3 | BRF_GRA },                 //  7
	{ "136094-0025a.13n",     0x020000, 0x6ab762ad, 4 | BRF_GRA },                 //  8 Alphanumerics
	{ "136094-0041a.31n",     0x080000, 0x474770e9, 5 | BRF_GRA },                 //  9 RLE Sprites
	{ "136094-0040a.31l",     0x080000, 0xcb777468, 5 | BRF_GRA },                 // 10
	{ "136094-0043a.33n",     0x080000, 0x353d2dc3, 5 | BRF_GRA },                 // 11
	{ "136094-0042a.33l",     0x080000, 0x17d49f77, 5 | BRF_GRA },                 // 12
	{ "136094-0045a.35n",     0x080000, 0x13d89355, 5 | BRF_GRA },                 // 13
	{ "136094-0044a.35l",     0x080000, 0x924c817e, 5 | BRF_GRA },                 // 14
	{ "136094-0047a.37n",     0x080000, 0x43ee7453, 5 | BRF_GRA },                 // 15
	{ "136094-0046a.37l",     0x080000, 0x980b9b92, 5 | BRF_GRA },                 // 16
	{ "136094-0049a.31t",     0x080000, 0x25ac33af, 5 | BRF_GRA },                 // 17
	{ "136094-0048a.31r",     0x080000, 0xd725a27d, 5 | BRF_GRA },                 // 18
	{ "136094-0051a.33t",     0x080000, 0xa0fc90b2, 5 | BRF_GRA },                 // 19
	{ "136094-0050a.33r",     0x080000, 0xdcc206cf, 5 | BRF_GRA },                 // 20
	{ "136094-0053a.35t",     0x080000, 0x74320763, 5 | BRF_GRA },                 // 21
	{ "136094-0052a.35r",     0x080000, 0xa7f9df2e, 5 | BRF_GRA },                 // 22
	{ "136094-0082a.19e",     0x080000, 0xfde543c4, 6 | BRF_SND },                 // 23 OKI6295 Samples
	{ "136094-001a.22s",      0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 24 Growth Renderer Microcode
	{ "136094-002a.21s",      0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 25
	{ "136094-003a.20s",      0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 26
};

STD_ROM_PICK(motofren)
STD_ROM_FN(motofren)

struct BurnDriver BurnDrvMotofren = {
	"motofren", NULL, NULL, NULL, "1992",
	"Moto Frenzy\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, motofrenRomInfo, motofrenRomName, NULL, NULL, NULL, NULL, MotofrenInputInfo, MotofrenDIPInfo,
	MotofrenInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Moto Frenzy (Mini Deluxe)

static struct BurnRomInfo motofrenmdRomDesc[] = {
	{ "136094-0221a.23e",     0x020000, 0x134e9ff0, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "136094-0222a.23j",     0x020000, 0xf6df65c7, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "136094-0223a.37e",     0x020000, 0xcdb04a4a, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "136094-0224a.37j",     0x020000, 0xf3a9949f, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "136094-0080b.12c",     0x010000, 0x5e542608, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "136094-0036a.2d",      0x080000, 0x1b63b493, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "136094-0037a.5d",      0x080000, 0x6d290056, 3 | BRF_GRA },                 //  6
	{ "136094-0038a.8d",      0x080000, 0x38197c88, 3 | BRF_GRA },                 //  7
	{ "136094-0025a.13n",     0x020000, 0x6ab762ad, 4 | BRF_GRA },                 //  8 Alphanumerics
	{ "136094-0041a.31n",     0x080000, 0x474770e9, 5 | BRF_GRA },                 //  9 RLE Sprites
	{ "136094-0040a.31l",     0x080000, 0xcb777468, 5 | BRF_GRA },                 // 10
	{ "136094-0043a.33n",     0x080000, 0x353d2dc3, 5 | BRF_GRA },                 // 11
	{ "136094-0042a.33l",     0x080000, 0x17d49f77, 5 | BRF_GRA },                 // 12
	{ "136094-0045a.35n",     0x080000, 0x13d89355, 5 | BRF_GRA },                 // 13
	{ "136094-0044a.35l",     0x080000, 0x924c817e, 5 | BRF_GRA },                 // 14
	{ "136094-0047a.37n",     0x080000, 0x43ee7453, 5 | BRF_GRA },                 // 15
	{ "136094-0046a.37l",     0x080000, 0x980b9b92, 5 | BRF_GRA },                 // 16
	{ "136094-0049a.31t",     0x080000, 0x25ac33af, 5 | BRF_GRA },                 // 17
	{ "136094-0048a.31r",     0x080000, 0xd725a27d, 5 | BRF_GRA },                 // 18
	{ "136094-0051a.33t",     0x080000, 0xa0fc90b2, 5 | BRF_GRA },                 // 19
	{ "136094-0050a.33r",     0x080000, 0xdcc206cf, 5 | BRF_GRA },                 // 20
	{ "136094-0053a.35t",     0x080000, 0x74320763, 5 | BRF_GRA },                 // 21
	{ "136094-0052a.35r",     0x080000, 0xa7f9df2e, 5 | BRF_GRA },                 // 22
	{ "136094-0082a.19e",     0x080000, 0xfde543c4, 6 | BRF_SND },                 // 23 OKI6295 Samples
	{ "136094-001a.22s",      0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 24 Growth Renderer Microcode
	{ "136094-002a.21s",      0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 25
	{ "136094-003a.20s",      0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 26
	{ "136094-0071a.1j",      0x010000, 0x089bc0a4, 0 | BRF_OPT },                 // 27 ADSP2105 Code (cabinet link)
};

STD_ROM_PICK(motofrenmd)
STD_ROM_FN(motofrenmd)

struct BurnDriver BurnDrvMotofrenmd = {
	"motofrenmd", "motofren", NULL, NULL, "1992",
	"Moto Frenzy (Mini Deluxe)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, motofrenmdRomInfo, motofrenmdRomName, NULL, NULL, NULL, NULL, MotofrenInputInfo, MotofrenDIPInfo,
	MotofrenInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Moto Frenzy (Field Test Version, Jul 17, 1992)

static struct BurnRomInfo motofrenftRomDesc[] = {
	{ "136094-ft0.23e",       0x020000, 0x99158754, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "136094-ft1.23j",       0x020000, 0x33c4e205, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "136094-ft2.37e",       0x020000, 0x30eb94bb, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "136094-ft3.37j",       0x020000, 0xa92e05e3, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "136094-0080a.12c",     0x010000, 0x0b1e565c, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "136094-0036a.2d",      0x080000, 0x1b63b493, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "136094-0037a.5d",      0x080000, 0x6d290056, 3 | BRF_GRA },                 //  6
	{ "136094-0038a.8d",      0x080000, 0x38197c88, 3 | BRF_GRA },                 //  7
	{ "136094-0025a.13n",     0x020000, 0x6ab762ad, 4 | BRF_GRA },                 //  8 Alphanumerics
	{ "136094-0041a.31n",     0x080000, 0x474770e9, 5 | BRF_GRA },                 //  9 RLE Sprites
	{ "136094-0040a.31l",     0x080000, 0xcb777468, 5 | BRF_GRA },                 // 10
	{ "136094-0043a.33n",     0x080000, 0x353d2dc3, 5 | BRF_GRA },                 // 11
	{ "136094-0042a.33l",     0x080000, 0x17d49f77, 5 | BRF_GRA },                 // 12
	{ "136094-0045a.35n",     0x080000, 0x13d89355, 5 | BRF_GRA },                 // 13
	{ "136094-0044a.35l",     0x080000, 0x924c817e, 5 | BRF_GRA },                 // 14
	{ "136094-0047a.37n",     0x080000, 0x43ee7453, 5 | BRF_GRA },                 // 15
	{ "136094-0046a.37l",     0x080000, 0x980b9b92, 5 | BRF_GRA },                 // 16
	{ "136094-0049a.31t",     0x080000, 0x25ac33af, 5 | BRF_GRA },                 // 17
	{ "136094-0048a.31r",     0x080000, 0xd725a27d, 5 | BRF_GRA },                 // 18
	{ "136094-0051a.33t",     0x080000, 0xa0fc90b2, 5 | BRF_GRA },                 // 19
	{ "136094-0050a.33r",     0x080000, 0xdcc206cf, 5 | BRF_GRA },                 // 20
	{ "136094-0053a.35t",     0x080000, 0x74320763, 5 | BRF_GRA },                 // 21
	{ "136094-0052a.35r",     0x080000, 0xa7f9df2e, 5 | BRF_GRA },                 // 22
	{ "136094-0082a.19e",     0x080000, 0xfde543c4, 6 | BRF_SND },                 // 23 OKI6295 Samples
	{ "136094-001a.22s",      0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 24 Growth Renderer Microcode
	{ "136094-002a.21s",      0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 25
	{ "136094-003a.20s",      0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 26
};

STD_ROM_PICK(motofrenft)
STD_ROM_FN(motofrenft)

struct BurnDriver BurnDrvMotofrenft = {
	"motofrenft", "motofren", NULL, NULL, "1992",
	"Moto Frenzy (Field Test Version, Jul 17, 1992)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, motofrenftRomInfo, motofrenftRomName, NULL, NULL, NULL, NULL, MotofrenInputInfo, MotofrenDIPInfo,
	MotofrenInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Moto Frenzy (Field Test Version, Jul 22, 1992)

static struct BurnRomInfo motofrenftaRomDesc[] = {
	{ "136094-0021d.23e",     0x020000, 0x9f2c4280, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "136094-0022d.23j",     0x020000, 0xefaee63a, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "136094-0023d.37e",     0x020000, 0xe966c3b5, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "136094-0024d.37j",     0x020000, 0x29796ead, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "136094-0080a.12c",     0x010000, 0x0b1e565c, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "136094-0036a.2d",      0x080000, 0x1b63b493, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "136094-0037a.5d",      0x080000, 0x6d290056, 3 | BRF_GRA },                 //  6
	{ "136094-0038a.8d",      0x080000, 0x38197c88, 3 | BRF_GRA },                 //  7
	{ "136094-0025a.13n",     0x020000, 0x6ab762ad, 4 | BRF_GRA },                 //  8 Alphanumerics
	{ "136094-0041a.31n",     0x080000, 0x474770e9, 5 | BRF_GRA },                 //  9 RLE Sprites
	{ "136094-0040a.31l",     0x080000, 0xcb777468, 5 | BRF_GRA },                 // 10
	{ "136094-0043a.33n",     0x080000, 0x353d2dc3, 5 | BRF_GRA },                 // 11
	{ "136094-0042a.33l",     0x080000, 0x17d49f77, 5 | BRF_GRA },                 // 12
	{ "136094-0045a.35n",     0x080000, 0x13d89355, 5 | BRF_GRA },                 // 13
	{ "136094-0044a.35l",     0x080000, 0x924c817e, 5 | BRF_GRA },                 // 14
	{ "136094-0047a.37n",     0x080000, 0x43ee7453, 5 | BRF_GRA },                 // 15
	{ "136094-0046a.37l",     0x080000, 0x980b9b92, 5 | BRF_GRA },                 // 16
	{ "136094-0049a.31t",     0x080000, 0x25ac33af, 5 | BRF_GRA },                 // 17
	{ "136094-0048a.31r",     0x080000, 0xd725a27d, 5 | BRF_GRA },                 // 18
	{ "136094-0051a.33t",     0x080000, 0xa0fc90b2, 5 | BRF_GRA },                 // 19
	{ "136094-0050a.33r",     0x080000, 0xdcc206cf, 5 | BRF_GRA },                 // 20
	{ "136094-0053a.35t",     0x080000, 0x74320763, 5 | BRF_GRA },                 // 21
	{ "136094-0052a.35r",     0x080000, 0xa7f9df2e, 5 | BRF_GRA },                 // 22
	{ "136094-0082a.19e",     0x080000, 0xfde543c4, 6 | BRF_SND },                 // 23 OKI6295 Samples
	{ "136094-001a.22s",      0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 24 Growth Renderer Microcode
	{ "136094-002a.21s",      0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 25
	{ "136094-003a.20s",      0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 26
};

STD_ROM_PICK(motofrenfta)
STD_ROM_FN(motofrenfta)

struct BurnDriver BurnDrvMotofrenfta = {
	"motofrenfta", "motofren", NULL, NULL, "1992",
	"Moto Frenzy (Field Test Version, Jul 22, 1992)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, motofrenftaRomInfo, motofrenftaRomName, NULL, NULL, NULL, NULL, MotofrenInputInfo, MotofrenDIPInfo,
	MotofrenInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Moto Frenzy (Mini Deluxe Field Test Version)

static struct BurnRomInfo motofrenmfRomDesc[] = {
	{ "136094-ftmd0.23e",     0x020000, 0x9be0803e, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "136094-ftmd1.23j",     0x020000, 0x2a5e9b18, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "136094-ftmd2.37e",     0x020000, 0x769223fc, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "136094-ftmd3.37j",     0x020000, 0x96382cc0, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "136094-0080a.12c",     0x010000, 0x0b1e565c, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "136094-0036a.2d",      0x080000, 0x1b63b493, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "136094-0037a.5d",      0x080000, 0x6d290056, 3 | BRF_GRA },                 //  6
	{ "136094-0038a.8d",      0x080000, 0x38197c88, 3 | BRF_GRA },                 //  7
	{ "136094-0025a.13n",     0x020000, 0x6ab762ad, 4 | BRF_GRA },                 //  8 Alphanumerics
	{ "136094-0041a.31n",     0x080000, 0x474770e9, 5 | BRF_GRA },                 //  9 RLE Sprites
	{ "136094-0040a.31l",     0x080000, 0xcb777468, 5 | BRF_GRA },                 // 10
	{ "136094-0043a.33n",     0x080000, 0x353d2dc3, 5 | BRF_GRA },                 // 11
	{ "136094-0042a.33l",     0x080000, 0x17d49f77, 5 | BRF_GRA },                 // 12
	{ "136094-0045a.35n",     0x080000, 0x13d89355, 5 | BRF_GRA },                 // 13
	{ "136094-0044a.35l",     0x080000, 0x924c817e, 5 | BRF_GRA },                 // 14
	{ "136094-0047a.37n",     0x080000, 0x43ee7453, 5 | BRF_GRA },                 // 15
	{ "136094-0046a.37l",     0x080000, 0x980b9b92, 5 | BRF_GRA },                 // 16
	{ "136094-0049a.31t",     0x080000, 0x25ac33af, 5 | BRF_GRA },                 // 17
	{ "136094-0048a.31r",     0x080000, 0xd725a27d, 5 | BRF_GRA },                 // 18
	{ "136094-0051a.33t",     0x080000, 0xa0fc90b2, 5 | BRF_GRA },                 // 19
	{ "136094-0050a.33r",     0x080000, 0xdcc206cf, 5 | BRF_GRA },                 // 20
	{ "136094-0053a.35t",     0x080000, 0x74320763, 5 | BRF_GRA },                 // 21
	{ "136094-0052a.35r",     0x080000, 0xa7f9df2e, 5 | BRF_GRA },                 // 22
	{ "136094-0082a.19e",     0x080000, 0xfde543c4, 6 | BRF_SND },                 // 23 OKI6295 Samples
	{ "136094-001a.22s",      0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 24 Growth Renderer Microcode
	{ "136094-002a.21s",      0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 25
	{ "136094-003a.20s",      0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 26
};

STD_ROM_PICK(motofrenmf)
STD_ROM_FN(motofrenmf)

struct BurnDriver BurnDrvMotofrenmf = {
	"motofrenmf", "motofren", NULL, NULL, "1992",
	"Moto Frenzy (Mini Deluxe Field Test Version)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, motofrenmfRomInfo, motofrenmfRomName, NULL, NULL, NULL, NULL, MotofrenInputInfo, MotofrenDIPInfo,
	MotofrenInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Road Riot's Revenge (prototype, Sep 06, 1994)

static struct BurnRomInfo rrrevengRomDesc[] = {
	{ "revenge.23e",          0x020000, 0x3ade13a6, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "revenge.23j",          0x020000, 0xaff623d5, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "revenge.37e",          0x020000, 0xb5e2a3e2, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "revenge.37j",          0x020000, 0x6c7f114b, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "rr65snd.bin",          0x010000, 0xd78429da, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "rralpl.2d",            0x080000, 0x00488dad, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "rralpm.5d",            0x080000, 0xade27447, 3 | BRF_GRA },                 //  6
	{ "rralph.8d",            0x080000, 0xef04f04e, 3 | BRF_GRA },                 //  7
	{ "alpha.13n",            0x020000, 0xf2efbd66, 4 | BRF_GRA },                 //  8 Alphanumerics
	{ "mo0h.31n",             0x080000, 0xfc2755d5, 5 | BRF_GRA },                 //  9 RLE Sprites
	{ "mo0l.31l",             0x080000, 0xf9f6bfe3, 5 | BRF_GRA },                 // 10
	{ "rrmo1h.33n",           0x080000, 0xc7a48389, 5 | BRF_GRA },                 // 11
	{ "rrmo1l.33l",           0x080000, 0x085a67c1, 5 | BRF_GRA },                 // 12
	{ "rrmo2h.35n",           0x080000, 0xaea35aff, 5 | BRF_GRA },                 // 13
	{ "rrmo2l.35l",           0x080000, 0xb256d6d6, 5 | BRF_GRA },                 // 14
	{ "mo3h.37n",             0x080000, 0x563baaeb, 5 | BRF_GRA },                 // 15
	{ "mo3l.37l",             0x080000, 0xe0cf3396, 5 | BRF_GRA },                 // 16
	{ "revenge.31t",          0x080000, 0x086fb896, 5 | BRF_GRA },                 // 17
	{ "revenge.31r",          0x080000, 0x518fdd7c, 5 | BRF_GRA },                 // 18
	{ "rralpc0.bin",          0x080000, 0x1f7b6ecf, 6 | BRF_SND },                 // 19 OKI6295 Samples
	{ "rralpc1.bin",          0x080000, 0x7ccd26d7, 6 | BRF_SND },                 // 20
	{ "136094-0001a.22s",     0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 21 Growth Renderer Microcode
	{ "136094-0002a.21s",     0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 22
	{ "136094-0003a.20s",     0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 23
	{ "136094-0019b.3n",      0x000157, 0x598d5009, 0 | BRF_OPT },                 // 24 PLDs
	{ "136094-0010a.5n",      0x000117, 0x87ff6393, 0 | BRF_OPT },                 // 25
	{ "136094-0011b.5r",      0x000117, 0x832671eb, 0 | BRF_OPT },                 // 26
	{ "136094-0009a.7n",      0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 27
	{ "136094-0012a.7r",      0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 28
	{ "136094-0007a.12l",     0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 29
	{ "136094-0006a.13r",     0x000117, 0xd5c84926, 0 | BRF_OPT },                 // 30
	{ "136094-0008a.17l",     0x000117, 0xb85ab18d, 0 | BRF_OPT },                 // 31
	{ "136094-0014a.22r",     0x000117, 0x9dc3831d, 0 | BRF_OPT },                 // 32
	{ "136094-0016a.23r",     0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 33
	{ "136094-0015a.23s",     0x000117, 0x9404e122, 0 | BRF_OPT },                 // 34
	{ "136094-0013a.24c",     0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 35
	{ "136094-0018a.24j",     0x000117, 0x9def4158, 0 | BRF_OPT },                 // 36
	{ "136094-0017a.25c",     0x000117, 0x76d8fa5b, 0 | BRF_OPT },                 // 37
};

STD_ROM_PICK(rrreveng)
STD_ROM_FN(rrreveng)

struct BurnDriver BurnDrvRrreveng = {
	"rrreveng", NULL, NULL, NULL, "1994",
	"Road Riot's Revenge (prototype, Sep 06, 1994)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, rrrevengRomInfo, rrrevengRomName, NULL, NULL, NULL, NULL, RrrevengInputInfo, RrrevengDIPInfo,
	RrrevengInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Road Riot's Revenge (prototype, Jan 27, 1994, set 1)

static struct BurnRomInfo rrrevengaRomDesc[] = {
	{ "rrprghh.23e",          0x020000, 0xd2903e9d, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "rrprghl.23j",          0x020000, 0x1afd500c, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "rrprglh.37e",          0x020000, 0x2b03a6fc, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "rrprgll.37j",          0x020000, 0xacf078da, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "rr65snd.bin",          0x010000, 0xd78429da, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "rralpl.2d",            0x080000, 0x00488dad, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "rralpm.5d",            0x080000, 0xade27447, 3 | BRF_GRA },                 //  6
	{ "rralph.8d",            0x080000, 0xef04f04e, 3 | BRF_GRA },                 //  7
	{ "alpha.13n",            0x020000, 0xf2efbd66, 4 | BRF_GRA },                 //  8 Alphanumerics
	{ "mo0h.31n",             0x080000, 0xfc2755d5, 5 | BRF_GRA },                 //  9 RLE Sprites
	{ "mo0l.31l",             0x080000, 0xf9f6bfe3, 5 | BRF_GRA },                 // 10
	{ "rrmo1h.33n",           0x080000, 0xc7a48389, 5 | BRF_GRA },                 // 11
	{ "rrmo1l.33l",           0x080000, 0x085a67c1, 5 | BRF_GRA },                 // 12
	{ "rrmo2h.35n",           0x080000, 0xaea35aff, 5 | BRF_GRA },                 // 13
	{ "rrmo2l.35l",           0x080000, 0xb256d6d6, 5 | BRF_GRA },                 // 14
	{ "mo3h.37n",             0x080000, 0x563baaeb, 5 | BRF_GRA },                 // 15
	{ "mo3l.37l",             0x080000, 0xe0cf3396, 5 | BRF_GRA },                 // 16
	{ "mo4h.31t",             0x080000, 0xaf6a027e, 5 | BRF_GRA },                 // 17
	{ "mo4l.31r",             0x080000, 0x9ebc5369, 5 | BRF_GRA },                 // 18
	{ "rralpc0.bin",          0x080000, 0x1f7b6ecf, 6 | BRF_SND },                 // 19 OKI6295 Samples
	{ "rralpc1.bin",          0x080000, 0x7ccd26d7, 6 | BRF_SND },                 // 20
	{ "136094-0001a.22s",     0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 21 Growth Renderer Microcode
	{ "136094-0002a.21s",     0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 22
	{ "136094-0003a.20s",     0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 23
	{ "136094-0019b.3n",      0x000157, 0x598d5009, 0 | BRF_OPT },                 // 24 PLDs
	{ "136094-0010a.5n",      0x000117, 0x87ff6393, 0 | BRF_OPT },                 // 25
	{ "136094-0011b.5r",      0x000117, 0x832671eb, 0 | BRF_OPT },                 // 26
	{ "136094-0009a.7n",      0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 27
	{ "136094-0012a.7r",      0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 28
	{ "136094-0007a.12l",     0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 29
	{ "136094-0006a.13r",     0x000117, 0xd5c84926, 0 | BRF_OPT },                 // 30
	{ "136094-0008a.17l",     0x000117, 0xb85ab18d, 0 | BRF_OPT },                 // 31
	{ "136094-0014a.22r",     0x000117, 0x9dc3831d, 0 | BRF_OPT },                 // 32
	{ "136094-0016a.23r",     0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 33
	{ "136094-0015a.23s",     0x000117, 0x9404e122, 0 | BRF_OPT },                 // 34
	{ "136094-0013a.24c",     0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 35
	{ "136094-0018a.24j",     0x000117, 0x9def4158, 0 | BRF_OPT },                 // 36
	{ "136094-0017a.25c",     0x000117, 0x76d8fa5b, 0 | BRF_OPT },                 // 37
};

STD_ROM_PICK(rrrevenga)
STD_ROM_FN(rrrevenga)

struct BurnDriver BurnDrvRrrevenga = {
	"rrrevenga", "rrreveng", NULL, NULL, "1994",
	"Road Riot's Revenge (prototype, Jan 27, 1994, set 1)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, rrrevengaRomInfo, rrrevengaRomName, NULL, NULL, NULL, NULL, RrrevengInputInfo, RrrevengDIPInfo,
	RrrevengInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Road Riot's Revenge (prototype, Jan 27, 1994, set 2)

static struct BurnRomInfo rrrevengbRomDesc[] = {
	{ "rrprghh.23e",          0x020000, 0xd2903e9d, 1 | BRF_PRG | BRF_ESS },       //  0 68EC020 Code
	{ "rrprghl.23j",          0x020000, 0x1afd500c, 1 | BRF_PRG | BRF_ESS },       //  1
	{ "rrprglh.37e",          0x020000, 0x2b03a6fc, 1 | BRF_PRG | BRF_ESS },       //  2
	{ "rrprgll.37j",          0x020000, 0xacf078da, 1 | BRF_PRG | BRF_ESS },       //  3
	{ "rr65snd.bin",          0x010000, 0xd78429da, 2 | BRF_PRG | BRF_ESS },       //  4 M6502 Code
	{ "rralpl.2d",            0x080000, 0x00488dad, 3 | BRF_GRA },                 //  5 Playfield Tiles
	{ "rralpm.5d",            0x080000, 0xade27447, 3 | BRF_GRA },                 //  6
	{ "rralph.8d",            0x080000, 0xef04f04e, 3 | BRF_GRA },                 //  7
	{ "rralalph.13n",         0x020000, 0x7ca93790, 4 | BRF_GRA },                 //  8 Alphanumerics
	{ "rrmo0h.31n",           0x080000, 0x9b7e0315, 5 | BRF_GRA },                 //  9 RLE Sprites
	{ "rrmo0l.31l",           0x080000, 0x10478697, 5 | BRF_GRA },                 // 10
	{ "rrmo1h.33n",           0x080000, 0xc7a48389, 5 | BRF_GRA },                 // 11
	{ "rrmo1l.33l",           0x080000, 0x085a67c1, 5 | BRF_GRA },                 // 12
	{ "rrmo2h.35n",           0x080000, 0xaea35aff, 5 | BRF_GRA },                 // 13
	{ "rrmo2l.35l",           0x080000, 0xb256d6d6, 5 | BRF_GRA },                 // 14
	{ "rrmo3h.37n",           0x080000, 0xe02549d7, 5 | BRF_GRA },                 // 15
	{ "rrmo3l.37l",           0x080000, 0x8c81b537, 5 | BRF_GRA },                 // 16
	{ "rrmo4h.31t",           0x080000, 0x12bf3e11, 5 | BRF_GRA },                 // 17
	{ "rrmo4l.31r",           0x080000, 0xa80175f6, 5 | BRF_GRA },                 // 18
	{ "rralpc0.bin",          0x080000, 0x1f7b6ecf, 6 | BRF_SND },                 // 19 OKI6295 Samples
	{ "rralpc1.bin",          0x080000, 0x7ccd26d7, 6 | BRF_SND },                 // 20
	{ "136094-0001a.22s",     0x000200, 0xa70ade3f, 7 | BRF_OPT },                 // 21 Growth Renderer Microcode
	{ "136094-0002a.21s",     0x000200, 0xf4768b4d, 7 | BRF_OPT },                 // 22
	{ "136094-0003a.20s",     0x000200, 0x22a76ad4, 7 | BRF_OPT },                 // 23
	{ "136094-0019b.3n",      0x000157, 0x598d5009, 0 | BRF_OPT },                 // 24 PLDs
	{ "136094-0010a.5n",      0x000117, 0x87ff6393, 0 | BRF_OPT },                 // 25
	{ "136094-0011b.5r",      0x000117, 0x832671eb, 0 | BRF_OPT },                 // 26
	{ "136094-0009a.7n",      0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 27
	{ "136094-0012a.7r",      0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 28
	{ "136094-0007a.12l",     0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 29
	{ "136094-0006a.13r",     0x000117, 0xd5c84926, 0 | BRF_OPT },                 // 30
	{ "136094-0008a.17l",     0x000117, 0xb85ab18d, 0 | BRF_OPT },                 // 31
	{ "136094-0014a.22r",     0x000117, 0x9dc3831d, 0 | BRF_OPT },                 // 32
	{ "136094-0016a.23r",     0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 33
	{ "136094-0015a.23s",     0x000117, 0x9404e122, 0 | BRF_OPT },                 // 34
	{ "136094-0013a.24c",     0x000117, 0x00000000, 0 | BRF_OPT | BRF_NODUMP },    // 35
	{ "136094-0018a.24j",     0x000117, 0x9def4158, 0 | BRF_OPT },                 // 36
	{ "136094-0017a.25c",     0x000117, 0x76d8fa5b, 0 | BRF_OPT },                 // 37
};

STD_ROM_PICK(rrrevengb)
STD_ROM_FN(rrrevengb)

struct BurnDriver BurnDrvRrrevengb = {
	"rrrevengb", "rrreveng", NULL, NULL, "1994",
	"Road Riot's Revenge (prototype, Jan 27, 1994, set 2)\0", NULL, "Atari Games", "Atari GX2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, rrrevengbRomInfo, rrrevengbRomName, NULL, NULL, NULL, NULL, RrrevengInputInfo, RrrevengDIPInfo,
	RrrevengInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};
