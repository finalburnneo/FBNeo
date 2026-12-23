// FinalBurn Neo Atari GT hardware driver module
// Based on MAME driver by Aaron Giles. Protection (atarixga) reverse engineered by
// Morten Shearman Kirkegaard, Samuel Neves, Peter Wilhelmsen and Andrea Bogazzi

// Notes:
//  T-MEK's cabinet link isn't emulated

#include "tiles_generic.h"
#include "m68000_intf.h"
#include "atarirle.h"
#include "cage.h"
#include "burn_pal.h"
#include "bitswap.h"

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *Drv68KROM;
static UINT8 *DrvBootROM;
static UINT8 *DrvCageROM;
static UINT8 *DrvGfxROM0;
static UINT8 *DrvGfxROM1;
static UINT8 *DrvGfxROM2;
static UINT8 *DrvEEPROM;
static UINT32 *DrvPalette;
static UINT32 *DrvFrameBuf;
static UINT8 *DrvVidRAM;
static UINT16 *DrvPfRAM;
static UINT16 *DrvAlphaRAM;
static UINT8 *Drv68KRAM;
static UINT16 *DrvColRAM;
static UINT16 *xga_ram;

static UINT8 DrvRecalc;

static INT32 is_primrage;
static INT32 has_xga;

static UINT8 xga_clocks[0x80];

static UINT8 scanline_int_state;
static UINT8 video_int_state;
static UINT8 vblank;
static UINT8 ignore_writes;
static UINT8 eeprom_unlocked;

static UINT16 pf_scrollx;
static UINT16 pf_scrolly;
static UINT8 pf_color_bank;
static UINT8 pf_tile_bank;

static UINT8 xga_mode;
static UINT8 xga_select_pending;
static UINT16 xga_taps;
static UINT16 xga_reply;

static UINT8 adc_active;
static UINT8 adc_address;
static UINT8 adc_data;
static UINT8 adc_eoc;
static INT32 adc_start;

static INT32 scanline;
static INT32 last_drawn;	// next line to draw
static INT32 nNextIRQ6;

static INT32 nCyclesTotal[2];
static INT32 nExtraCycles;

static UINT8 DrvJoy1[16];
static UINT8 DrvJoy2[16];
static UINT8 DrvJoy3[16];
static UINT8 DrvDips[1];
static UINT16 DrvInputs[3];
static UINT8 DrvReset;
static INT16 DrvAnalogPort0 = 0;
static INT16 DrvAnalogPort1 = 0;
static INT16 DrvAnalogPort2 = 0;
static INT16 DrvAnalogPort3 = 0;
static UINT8 DrvAnalog[8];

#define A(a, b, c, d) { a, b, (UINT8*)(c), d }
// no start button, pull a trigger to start
static struct BurnInputInfo TmekInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 7,	"p1 coin"	},
	A("P1 Left Stick X",	BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Left Stick Y",	BIT_ANALOG_REL, &DrvAnalogPort1,"p1 y-axis"	),
	A("P1 Right Stick X",	BIT_ANALOG_REL, &DrvAnalogPort2,"p1 rx-axis"),
	A("P1 Right Stick Y",	BIT_ANALOG_REL, &DrvAnalogPort3,"p1 ry-axis"),
	{"P1 Left Trigger",		BIT_DIGITAL,	DrvJoy1 + 9,	"p1 fire 1"	},
	{"P1 Left Thumb",		BIT_DIGITAL,	DrvJoy1 + 10,	"p1 fire 2"	},
	{"P1 Right Trigger",	BIT_DIGITAL,	DrvJoy2 + 9,	"p1 fire 3"	},
	{"P1 Right Thumb",		BIT_DIGITAL,	DrvJoy2 + 10,	"p1 fire 4"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 6,	"p2 coin"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Tilt",				BIT_DIGITAL,	DrvJoy3 + 1,	"tilt"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};
#undef A

STDINPUTINFO(Tmek)

static struct BurnInputInfo PrimrageInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 7,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 8,	"p1 start"	},
	{"P1 Up",				BIT_DIGITAL,	DrvJoy1 + 15,	"p1 up"		},
	{"P1 Down",				BIT_DIGITAL,	DrvJoy1 + 14,	"p1 down"	},
	{"P1 Left",				BIT_DIGITAL,	DrvJoy1 + 13,	"p1 left"	},
	{"P1 Right",			BIT_DIGITAL,	DrvJoy1 + 12,	"p1 right"	},
	{"P1 Button 1",			BIT_DIGITAL,	DrvJoy1 + 9,	"p1 fire 1"	},
	{"P1 Button 2",			BIT_DIGITAL,	DrvJoy1 + 10,	"p1 fire 2"	},
	{"P1 Button 3",			BIT_DIGITAL,	DrvJoy1 + 11,	"p1 fire 3"	},
	{"P1 Button 4",			BIT_DIGITAL,	DrvJoy2 + 1,	"p1 fire 4"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 6,	"p2 coin"	},
	{"P2 Start",			BIT_DIGITAL,	DrvJoy2 + 8,	"p2 start"	},
	{"P2 Up",				BIT_DIGITAL,	DrvJoy2 + 15,	"p2 up"		},
	{"P2 Down",				BIT_DIGITAL,	DrvJoy2 + 14,	"p2 down"	},
	{"P2 Left",				BIT_DIGITAL,	DrvJoy2 + 13,	"p2 left"	},
	{"P2 Right",			BIT_DIGITAL,	DrvJoy2 + 12,	"p2 right"	},
	{"P2 Button 1",			BIT_DIGITAL,	DrvJoy2 + 9,	"p2 fire 1"	},
	{"P2 Button 2",			BIT_DIGITAL,	DrvJoy2 + 10,	"p2 fire 2"	},
	{"P2 Button 3",			BIT_DIGITAL,	DrvJoy2 + 11,	"p2 fire 3"	},
	{"P2 Button 4",			BIT_DIGITAL,	DrvJoy2 + 3,	"p2 fire 4"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Tilt",				BIT_DIGITAL,	DrvJoy3 + 1,	"tilt"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};

STDINPUTINFO(Primrage)

// no start buttons, the attack buttons start the game
static struct BurnInputInfo PrimrageoInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 7,	"p1 coin"	},
	{"P1 Up",				BIT_DIGITAL,	DrvJoy1 + 15,	"p1 up"		},
	{"P1 Down",				BIT_DIGITAL,	DrvJoy1 + 14,	"p1 down"	},
	{"P1 Left",				BIT_DIGITAL,	DrvJoy1 + 13,	"p1 left"	},
	{"P1 Right",			BIT_DIGITAL,	DrvJoy1 + 12,	"p1 right"	},
	{"P1 Button 1",			BIT_DIGITAL,	DrvJoy1 + 8,	"p1 fire 1"	},
	{"P1 Button 2",			BIT_DIGITAL,	DrvJoy1 + 9,	"p1 fire 2"	},
	{"P1 Button 3",			BIT_DIGITAL,	DrvJoy1 + 10,	"p1 fire 3"	},
	{"P1 Button 4",			BIT_DIGITAL,	DrvJoy1 + 11,	"p1 fire 4"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 6,	"p2 coin"	},
	{"P2 Up",				BIT_DIGITAL,	DrvJoy2 + 15,	"p2 up"		},
	{"P2 Down",				BIT_DIGITAL,	DrvJoy2 + 14,	"p2 down"	},
	{"P2 Left",				BIT_DIGITAL,	DrvJoy2 + 13,	"p2 left"	},
	{"P2 Right",			BIT_DIGITAL,	DrvJoy2 + 12,	"p2 right"	},
	{"P2 Button 1",			BIT_DIGITAL,	DrvJoy2 + 8,	"p2 fire 1"	},
	{"P2 Button 2",			BIT_DIGITAL,	DrvJoy2 + 9,	"p2 fire 2"	},
	{"P2 Button 3",			BIT_DIGITAL,	DrvJoy2 + 10,	"p2 fire 3"	},
	{"P2 Button 4",			BIT_DIGITAL,	DrvJoy2 + 11,	"p2 fire 4"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Tilt",				BIT_DIGITAL,	DrvJoy3 + 1,	"tilt"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};

STDINPUTINFO(Primrageo)

static struct BurnDIPInfo TmekDIPList[]=
{
	DIP_OFFSET(0x0c)
	{0x00, 0xff, 0xff, 0x40, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

STDDIPINFO(Tmek)

static struct BurnDIPInfo PrimrageDIPList[]=
{
	DIP_OFFSET(0x16)
	{0x00, 0xff, 0xff, 0x40, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

STDDIPINFO(Primrage)

static struct BurnDIPInfo PrimrageoDIPList[]=
{
	DIP_OFFSET(0x14)
	{0x00, 0xff, 0xff, 0x40, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

STDDIPINFO(Primrageo)

static void DrvPartialDraw(INT32 line);

// interrupts

static void set_irq(INT32 line, INT32 state)
{
	SekSetVIRQLine(line, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static void cage_irq_callback(INT32 state)
{
	set_irq(3, state);
}

// protection
//
// The FPGA sits on the color ram bus, it sees every access but only drives the bus for the
// status and result reads. It loads the ciphertext into a LFSR and clocks it n times, n depends
// on the key byte that belongs to the address that the ciphertext was written to.

enum { XGA_IDLE = 0, XGA_SETKEY, XGA_DECIPHER };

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
	UINT8 state = 1;

	memset(xga_clocks, 14, sizeof(xga_clocks));

	for (INT32 clocks = 126; clocks >= 15; clocks--) {
		xga_clocks[state ^ 0x28] = clocks;
		state = ((state << 1) | xga_parity(state & 0x53)) & 0x7f;
	}
}

static void xga_reset()
{
	memset(xga_ram, 0, 0x800 * sizeof(UINT16));
	xga_mode = XGA_IDLE;
	xga_select_pending = 0;
	xga_taps = is_primrage ? 0 : 0xc100;
	xga_reply = is_primrage ? 0 : 0xffff;
}

static UINT16 xga_decipher(UINT16 cipher, UINT8 key)
{
	if (key & 0x80) key ^= 0xa8;
	INT32 clocks = xga_clocks[key];

	UINT16 state = cipher ? cipher : 1;
	if (cipher == 0) clocks--;

	UINT16 previous = state;
	INT32 early = 0;

	for (INT32 i = 0; i < clocks; i++) {
		previous = state;
		state = (state << 1) | xga_parity(state & xga_taps);
		if (state == 1) early = 1;
	}

	// passing state 1 is one clock short, landing on it is 0
	if (!early) return state;
	return (state == 1) ? 0 : previous;
}

static UINT16 tmek_decipher(INT32 index, UINT16 cipher)
{
	const INT32 a = index * 2;
	const INT32 offset = BITSWAP16(a, 15, 15, 15, 15, 12, 11, 10, 9, 6, 3, 5, 4, 1, 7, 2, 8) & 0xfff;

	return xga_decipher(cipher, xga_ram[(offset ^ 0x0b3) & 0x7ff]);
}

static UINT16 primrage_decipher(INT32 index, UINT16 cipher)
{
	const INT32 offset = BITSWAP16(index, 15, 15, 15, 15, 15, 10, 9, 8, 6, 7, 1, 0, 4, 2, 5, 3) & 0x7ff;
	const UINT8 key = xga_ram[offset ^ 0x096];

	return xga_decipher(cipher, BITSWAP08(key, 7, 6, 0, 3, 4, 2, 5, 1));
}

static void tmek_xga_write(UINT32 offset, UINT16 data)
{
	if (offset == 0x30000) {
		xga_mode = XGA_IDLE;
		return;
	}

	if (offset >= 0x38000 && offset < 0x39000)
	{
		const INT32 index = (offset - 0x38000) >> 1;

		if (xga_mode == XGA_SETKEY) {
			xga_ram[index] = data & 0xff;
			return;
		}

		if (xga_mode == XGA_DECIPHER) {
			xga_reply = tmek_decipher(index, data);
			xga_mode = XGA_IDLE;
			return;
		}
	}

	if (offset == 0x387c0) {
		if (data == 0x0002 || data == 0x1234) xga_select_pending = 1;
	}
	else if (offset == 0x38700 && xga_select_pending) {
		xga_taps = 0xc100 | (data & 0xff);
		xga_select_pending = 0;
	}
}

static UINT16 tmek_xga_read(UINT32 offset, UINT16 data)
{
	switch (offset)
	{
		case 0x38010:
			xga_mode = XGA_SETKEY;
		return data;

		case 0x38022:
			xga_mode = XGA_DECIPHER;
		return data;

		case 0x38488:
			xga_mode = XGA_IDLE;
		return data;

		case 0x38700: // status
		return 0x8000;

		case 0x387c0: // result
			xga_mode = XGA_IDLE;
		return xga_reply;
	}

	return data;
}

static void primrage_xga_write(UINT32 offset, UINT16 data)
{
	if (offset >= 0x47800 && offset < 0x48800)
	{
		const INT32 index = (offset - 0x47800) >> 1;

		if (xga_mode == XGA_SETKEY) {
			xga_ram[index] = data & 0xff;
			return;
		}

		if (xga_mode == XGA_DECIPHER) {
			xga_reply = primrage_decipher(index, data);
			return;
		}
	}

	if (offset == 0x48700 || offset == 0x64000 || offset == 0x6c000) // character select
	{
		if (data != 0x8016) {
			xga_taps = BITSWAP16(data, 15, 10, 9, 14, 13, 8, 11, 12, 0, 3, 1, 5, 2, 4, 7, 6) ^ 0xd4c6;
		}
	}
}

static UINT16 primrage_xga_read(UINT32 offset, UINT16 data)
{
	switch (offset)
	{
		case 0x44010:
			xga_mode = XGA_SETKEY;
		return data;

		case 0x44022:
			xga_mode = XGA_DECIPHER;
		return data;

		case 0x4c7c0:
		case 0x4c7c4:
			if (xga_mode == XGA_SETKEY) xga_mode = XGA_IDLE;
		return data;

		case 0x44700: // status
		return 0x8000;

		case 0x4c7c2: // result
			if (xga_mode != XGA_DECIPHER) return data;
			xga_mode = XGA_IDLE;
		return xga_reply;
	}

	return data;
}

// color ram

static void palette_write(UINT32 offset) // word offset
{
	const UINT16 data = BURN_ENDIAN_SWAP_INT16(DrvColRAM[offset]);
	UINT32 *p = &DrvPalette[offset & 0x7fff];

	if (offset >= 0x20000 && offset < 0x28000) {
		*p = (*p & 0x0000ff) | (data << 8);
	}
	else if (offset >= 0x30000 && offset < 0x38000) {
		*p = (*p & 0xffff00) | (data & 0xff);
	}
}

static void DrvPaletteUpdate()
{
	for (INT32 i = 0; i < 0x8000; i++) {
		palette_write(0x20000 + i);
		palette_write(0x30000 + i);
	}
}

static void colorram_write(UINT32 offset, UINT16 data, UINT16 mask)
{
	if (!ignore_writes)
	{
		UINT16 *p = &DrvColRAM[offset >> 1];
		*p = BURN_ENDIAN_SWAP_INT16((BURN_ENDIAN_SWAP_INT16(*p) & ~mask) | (data & mask));
		palette_write(offset >> 1);
	}

	if (is_primrage) {
		if (has_xga) primrage_xga_write(offset, data);
	} else {
		if (offset == 0x30000) ignore_writes = (data == 0x18);
		if (has_xga) tmek_xga_write(offset, data);
	}
}

static UINT16 __fastcall colorram_read_word(UINT32 address)
{
	const UINT32 offset = address & 0x7fffe;
	const UINT16 data = BURN_ENDIAN_SWAP_INT16(DrvColRAM[offset >> 1]);

	if (!has_xga) return data;

	return is_primrage ? primrage_xga_read(offset, data) : tmek_xga_read(offset, data);
}

static UINT8 __fastcall colorram_read_byte(UINT32 address)
{
	return colorram_read_word(address) >> ((~address & 1) * 8);
}

static void __fastcall colorram_write_word(UINT32 address, UINT16 data)
{
	colorram_write(address & 0x7fffe, data, 0xffff);
}

static void __fastcall colorram_write_byte(UINT32 address, UINT8 data)
{
	const INT32 shift = (~address & 1) * 8;
	colorram_write(address & 0x7fffe, data << shift, 0xff << shift);
}

// ADC0809. conversion starts with the read of the previous result

#define ADC_CYCLES(x)	((INT32)((INT64)(x) * 25000000 * 16 / 14318181))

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

static UINT8 analog_port_read(INT32 offset)
{
	if (is_primrage) return 0xff;

	adc_update();

	const UINT8 ret = adc_data;

	adc_address = offset;
	adc_active = 1;
	adc_start = SekTotalCycles();

	return ret;
}

// main cpu

static void cage_sync()
{
	cageRun((INT32)((INT64)SekTotalCycles() * nCyclesTotal[1] / nCyclesTotal[0]));
}

static void mo_control_write(UINT8 data)
{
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
		cage_sync();
		cage_reset_w((~data >> 5) & 1);
	}
}

static UINT16 __fastcall atarigt_read_word(UINT32 address)
{
	if ((address & 0xfffff0) == 0xd00010) {
		return analog_port_read((address >> 1) & 7) << 8;
	}

	if ((address & 0xfff000) == 0xd20000) {
		if (eeprom_unlocked) return 0;
		return DrvEEPROM[(address >> 1) & 0x7ff] << 8;
	}

	switch (address & ~1)
	{
		case 0xc00000:
			cage_sync();
		return cage_main_r();

		case 0xc00002:
			cage_sync();
		return cage_control_r();

		case 0xe80000:
		return DrvInputs[0];

		case 0xe80002:
		return DrvInputs[1];

		case 0xe82000:
		case 0xe82002:
		{
			UINT16 ret = 0xff7e & ~((DrvJoy3[1] & 1) << 1); // a2drdy low
			if ((DrvDips[0] & 0x40) == 0) ret &= ~0x40;
			if (vblank) ret |= 0x80;
			if (!is_primrage) {
				adc_update();
				if (!adc_eoc) ret &= ~0x08;
			}
			return ret;
		}

		case 0xe82004:
		case 0xe82006:
		return DrvInputs[2] ^ (video_int_state ? 1 : 0) ^ (scanline_int_state ? 2 : 0);
	}

	return 0;
}

static UINT8 __fastcall atarigt_read_byte(UINT32 address)
{
	// don't start a conversion from the unconnected byte
	if ((address & 0xfffff1) == 0xd00011) return 0;

	return atarigt_read_word(address & ~1) >> ((~address & 1) * 8);
}

static UINT32 __fastcall atarigt_read_long(UINT32 address)
{
	if (address == 0xc00000) {
		// the status is latched before the data read clears it
		const UINT16 control = atarigt_read_word(0xc00002);
		return (atarigt_read_word(0xc00000) << 16) | control;
	}

	const UINT32 high = atarigt_read_word(address) << 16;
	return high | atarigt_read_word(address + 2);
}

static void atarigt_write(UINT32 address, UINT16 data, UINT16 mask)
{
	if ((address & 0xfff000) == 0xd20000) {
		if ((mask & 0xff00) && eeprom_unlocked) {
			DrvEEPROM[(address >> 1) & 0x7ff] = data >> 8;
			eeprom_unlocked = 0; // locks after every write
		}
		return;
	}

	if ((address & 0xff0000) == 0xd40000) {
		eeprom_unlocked = 1;
		return;
	}

	switch (address & ~1)
	{
		case 0xc00000:
			cage_sync();
			cage_main_w(data);
		return;

		case 0xc00002:
			cage_sync();
			cage_control_w(data);
		return;

		case 0xe04000: // leds
		case 0xe04002:
		return;

		case 0xe08000:
			latch_write(data, mask);
		return;

		case 0xe0a000:
		case 0xe0a002:
			scanline_int_state = 0;
			set_irq(6, 0);
		return;

		case 0xe0c000:
		case 0xe0c002:
			video_int_state = 0;
			set_irq(4, 0);
		return;

		case 0xe0e000: // watchdog
		case 0xe0e002:
		return;
	}
}

static void __fastcall atarigt_write_word(UINT32 address, UINT16 data)
{
	atarigt_write(address, data, 0xffff);
}

static void __fastcall atarigt_write_byte(UINT32 address, UINT8 data)
{
	const INT32 shift = (~address & 1) * 8;
	atarigt_write(address & ~1, data << shift, 0xff << shift);
}

static void __fastcall atarigt_write_long(UINT32 address, UINT32 data)
{
	if (address == 0xc00000) {
		atarigt_write(0xc00002, data & 0xffff, 0xffff);
		atarigt_write(0xc00000, data >> 16, 0xffff);
		return;
	}

	atarigt_write(address + 0, data >> 16, 0xffff);
	atarigt_write(address + 2, data & 0xffff, 0xffff);
}

// video ram 0x7a000 - 0x7a3ff, has the sprite command register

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
	const UINT16 old = BURN_ENDIAN_SWAP_INT16(*((UINT16*)(DrvVidRAM + (address & 0xfffe))));
	const UINT16 cmd = data << shift;

	mo_command_write_word(address, (old & ~(0xff << shift)) | cmd);

	if ((address & ~1) == 0xd7a202) {
		atarirle_command_w(0, (cmd == 2) ? ATARIRLE_COMMAND_CHECKSUM : ATARIRLE_COMMAND_DRAW);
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

	TILE_SET_INFO(0, (pf_tile_bank << 12) | (data & 0xfff), (pf_color_bank << 3) | ((data >> 12) & 7), (data & 0x8000) ? TILE_FLIPX : 0);
}

static tilemap_callback( alpha )
{
	const UINT16 data = BURN_ENDIAN_SWAP_INT16(DrvAlphaRAM[offs]);

	TILE_SET_INFO(1, data & 0xfff, data >> 12, 0);
}

static INT32 DrvDoReset(INT32 clear_mem)
{
	if (clear_mem) {
		memset(AllRam, 0, RamEnd - AllRam);
	}

	SekOpen(0);
	SekReset();
	for (INT32 i = 1; i < 8; i++) set_irq(i, 0);
	cageReset();
	SekClose();

	atarirle_control_w(0, 0, 0);
	atarirle_command_w(0, ATARIRLE_COMMAND_NOP);
	atarirle_eof();
	for (INT32 i = 1; i < 5; i++) BurnBitmapFill(i, 0);

	xga_reset();
	DrvPaletteUpdate();

	scanline_int_state = 0;
	video_int_state = 0;
	vblank = 0;
	ignore_writes = 0;
	eeprom_unlocked = 0;

	pf_scrollx = 0;
	pf_scrolly = 0;
	pf_color_bank = 0;
	pf_tile_bank = 0;

	adc_active = 0;
	adc_address = 0;
	adc_data = 0;
	adc_eoc = 1;
	adc_start = 0;

	scanline = 0;
	last_drawn = 0;
	nNextIRQ6 = 0;
	nExtraCycles = 0;

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	Drv68KROM		= Next; Next += 0x0200000;
	DrvBootROM		= Next; Next += 0x0200000;
	DrvCageROM		= Next; Next += 0x1000000;
	DrvGfxROM0		= Next; Next += 0x0400000;
	DrvGfxROM1		= Next; Next += 0x0040000;
	DrvGfxROM2		= Next; Next += is_primrage ? 0x2000000 : 0x1000000;

	DrvEEPROM		= Next; Next += 0x0000800;

	DrvPalette		= (UINT32*)Next; Next += 0x8000 * sizeof(UINT32);
	DrvFrameBuf		= (UINT32*)Next; Next += 336 * 240 * sizeof(UINT32);

	AllRam			= Next;

	Drv68KRAM		= Next; Next += 0x0080000;
	DrvVidRAM		= Next; Next += 0x0010000;
	DrvColRAM		= (UINT16*)Next; Next += 0x0080000;
	xga_ram			= (UINT16*)Next; Next += 0x0001000;

	DrvPfRAM		= (UINT16*)(DrvVidRAM + 0x2000);
	DrvAlphaRAM		= (UINT16*)(DrvVidRAM + 0x6000);

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 DrvGfxDecode()
{
	INT32 XOffs0[8] = { 0x800000+0, 0x800000+4, 0, 4, 0x800000+8, 0x800000+12, 8, 12 };
	INT32 XOffs1[8] = { 3, 2, 1, 0, 11, 10, 9, 8 };
	INT32 XOffs2[8] = { STEP8(0,4) };
	INT32 YOffs0[8] = { STEP8(0,16) };
	INT32 YOffs2[8] = { STEP8(0,32) };
	INT32 Plane0[4] = { 0, 1, 2, 3 };
	INT32 Plane1[2] = { 0x1000000+0, 0x1000000+4 };

	UINT8 *tmp0 = (UINT8*)BurnMalloc(0x300000);
	UINT8 *tmp1 = (UINT8*)BurnMalloc(0x400000);

	if (tmp0 == NULL || tmp1 == NULL) {
		BurnFree(tmp0);
		BurnFree(tmp1);
		return 1;
	}

	memcpy(tmp0, DrvGfxROM0, 0x300000);

	// planes 0-3 and 4-5 have a different layout
	GfxDecode(0x10000, 4, 8, 8, Plane0, XOffs0, YOffs0, 0x080, tmp0, DrvGfxROM0);
	GfxDecode(0x10000, 2, 8, 8, Plane1, XOffs1, YOffs0, 0x080, tmp0, tmp1);

	for (INT32 i = 0; i < 0x400000; i++) {
		DrvGfxROM0[i] |= tmp1[i] << 4;
	}

	memcpy(tmp0, DrvGfxROM1, 0x20000);

	GfxDecode(0x1000, 4, 8, 8, Plane0, XOffs2, YOffs2, 0x100, tmp0, DrvGfxROM1);

	BurnFree(tmp0);
	BurnFree(tmp1);

	return 0;
}

static INT32 TmekLoadRoms()
{
	INT32 k = 0;

	if (BurnLoadRom(Drv68KROM  + 0x0000001, k++, 4)) return 1;
	if (BurnLoadRom(Drv68KROM  + 0x0000000, k++, 4)) return 1;
	if (BurnLoadRom(Drv68KROM  + 0x0000003, k++, 4)) return 1;
	if (BurnLoadRom(Drv68KROM  + 0x0000002, k++, 4)) return 1;

	if (BurnLoadRom(DrvBootROM + 0x0000000, k++, 4)) return 1;

	if (BurnLoadRomExt(DrvCageROM + 0x0400000, k++, 4, LD_GROUP(2))) return 1;
	if (BurnLoadRom(DrvCageROM + 0x0400002, k++, 4)) return 1;
	if (BurnLoadRom(DrvCageROM + 0x0400003, k++, 4)) return 1;
	if (BurnLoadRom(DrvCageROM + 0x0600002, k++, 4)) return 1;
	if (BurnLoadRom(DrvCageROM + 0x0600003, k++, 4)) return 1;
	if (BurnLoadRomExt(DrvCageROM + 0x0800000, k++, 4, LD_GROUP(2))) return 1;
	if (BurnLoadRomExt(DrvCageROM + 0x0800002, k++, 4, LD_GROUP(2))) return 1;

	for (INT32 i = 0; i < 6; i++) {
		if (BurnLoadRom(DrvGfxROM0 + i * 0x80000, k++, 1)) return 1;
	}

	if (BurnLoadRom(DrvGfxROM1 + 0x0000000, k++, 1)) return 1;

	for (INT32 i = 0; i < 16; i++) {
		if (BurnLoadRom(DrvGfxROM2 + (i / 2) * 0x200000 + (i & 1), k++, 2)) return 1;
	}

	return 0;
}

static INT32 PrimrageLoadRoms()
{
	INT32 k = 0;

	if (BurnLoadRom(Drv68KROM  + 0x0000001, k++, 4)) return 1;
	if (BurnLoadRom(Drv68KROM  + 0x0000000, k++, 4)) return 1;
	if (BurnLoadRom(Drv68KROM  + 0x0000003, k++, 4)) return 1;
	if (BurnLoadRom(Drv68KROM  + 0x0000002, k++, 4)) return 1;

	if (BurnLoadRom(DrvBootROM + 0x0000000, k++, 4)) return 1;

	if (BurnLoadRomExt(DrvCageROM + 0x0400000, k++, 4, LD_GROUP(2))) return 1;
	if (BurnLoadRomExt(DrvCageROM + 0x0400002, k++, 4, LD_GROUP(2))) return 1;

	for (INT32 i = 0; i < 3; i++) {
		if (BurnLoadRom(DrvGfxROM0 + i * 0x100000, k++, 1)) return 1;
	}

	if (BurnLoadRom(DrvGfxROM1 + 0x0000000, k++, 1)) return 1;

	if (BurnLoadRom(DrvGfxROM2 + 0x0000000, k++, 2)) return 1;
	if (BurnLoadRom(DrvGfxROM2 + 0x0000001, k++, 2)) return 1;

	for (INT32 i = 0; i < 24; i++) {
		if (BurnLoadRom(DrvGfxROM2 + 0x800000 + (i / 2) * 0x200000 + (i & 1), k++, 2)) return 1;
	}

	return 0;
}

static INT32 DrvInit(INT32 primrage, INT32 xga, UINT32 cage_speedup)
{
	static const struct atarirle_desc modesc =
	{
		0,							// region where the GFX data lives
		256,						// number of entries in sprite RAM
		0,							// left clip coordinate
		0,							// right clip coordinate

		0x0000,						// base palette entry
		0x1000,						// maximum number of colors

		{{ 0x7fff,0,0,0,0,0,0,0 }},	// mask for the code index
		{{ 0,0x0ff0,0,0,0,0,0,0 }},	// mask for the color
		{{ 0,0,0xffc0,0,0,0,0,0 }},	// mask for the X position
		{{ 0,0,0,0xffc0,0,0,0,0 }},	// mask for the Y position
		{{ 0,0,0,0,0xffff,0,0,0 }},	// mask for the scale factor
		{{ 0x8000,0,0,0,0,0,0,0 }},	// mask for the horizontal flip
		{{ 0,0,0,0,0,0,0x00ff,0 }},	// mask for the order
		{{ 0,0x0e00,0,0,0,0,0,0 }},	// mask for the priority
		{{ 0,0x8000,0,0,0,0,0,0 }}	// mask for the VRAM target
	};

	is_primrage = primrage;
	has_xga = xga;

	BurnSetRefreshRate(59.92);

	BurnAllocMemIndex();

	if (is_primrage) {
		if (PrimrageLoadRoms()) return 1;
	} else {
		if (TmekLoadRoms()) return 1;
	}

	if (DrvGfxDecode()) return 1;

	memset(DrvEEPROM, 0xff, 0x800);

	xga_init();

	SekInit(0, 0x68ec020);
	SekOpen(0);
	SekMapMemory(Drv68KROM,				0x000000, 0x1fffff, MAP_ROM);
	SekMapMemory(DrvVidRAM,				0xd70000, 0xd7ffff, MAP_RAM);
	SekMapMemory(Drv68KRAM,				0xf80000, 0xffffff, MAP_RAM);

	SekSetReadByteHandler(0,			atarigt_read_byte);
	SekSetReadWordHandler(0,			atarigt_read_word);
	SekSetReadLongHandler(0,			atarigt_read_long);
	SekSetWriteByteHandler(0,			atarigt_write_byte);
	SekSetWriteWordHandler(0,			atarigt_write_word);
	SekSetWriteLongHandler(0,			atarigt_write_long);

	SekMapHandler(1,					0xd80000, 0xdfffff, MAP_RAM);
	SekSetReadByteHandler(1,			colorram_read_byte);
	SekSetReadWordHandler(1,			colorram_read_word);
	SekSetWriteByteHandler(1,			colorram_write_byte);
	SekSetWriteWordHandler(1,			colorram_write_word);

	SekMapHandler(2,					0xd7a000, 0xd7a3ff, MAP_WRITE);
	SekSetWriteByteHandler(2,			mo_command_write_byte);
	SekSetWriteWordHandler(2,			mo_command_write_word);
	SekClose();

	cageInit(DrvBootROM, DrvCageROM, cage_irq_callback, cage_speedup);
	// front right, back left, front left, back right
	cageSetRoute(0, 0.00, 0.50);
	cageSetRoute(1, 0.50, 0.00);
	cageSetRoute(2, 0.50, 0.00);
	cageSetRoute(3, 0.00, 0.50);

	GenericTilesInit();
	BurnBitmapAllocate(5, nScreenWidth, nScreenHeight, false);

	GenericTilemapInit(0, pf_map_scan, pf_map_callback, 8, 8, 128, 64);
	GenericTilemapInit(1, TILEMAP_SCAN_ROWS, alpha_map_callback, 8, 8, 64, 32);
	// the pixels are 6bpp, but the colors are only 32 pens apart
	GenericTilemapSetGfx(0, DrvGfxROM0, 5, 8, 8, 0x400000, 0, 0xff);
	GenericTilemapSetGfx(1, DrvGfxROM1, 4, 8, 8, 0x040000, 0, 0x0f);

	atarirle_0_spriteram = (UINT16*)(DrvVidRAM + 0x8000);
	atarirle_init(0, &modesc, DrvGfxROM2, is_primrage ? 0x2000000 : 0x1000000);

	DrvDoReset(1);

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	SekExit();
	cageExit();
	atarirle_exit();

	BurnFreeMemIndex();

	return 0;
}

// video

#define WASH(c) ( \
	((((((c) >> 16) & 0xff) / 3) + 149) << 16) | \
	((((((c) >>  8) & 0xff) / 3) + 163) <<  8) | \
	((((((c) >>  0) & 0xff) / 3) + 144) <<  0))

static void mix_primrage(UINT32 *dst, const UINT16 *an, const UINT16 *pf, const UINT16 *mo, const UINT16 *cram, const UINT32 *mram, INT32 lcr)
{
	// lightning. effects for the playfield only, and for the entire picture: 0 none, 1 black, 2 wash
	const INT32 far_fx = (lcr == 1) ? 1 : (lcr == 3) ? 2 : 0;
	const INT32 all_fx = (lcr == 2) ? 1 : (lcr >= 4) ? 2 : 0;

	for (INT32 x = 0; x < nScreenWidth; x++)
	{
		const INT32 pfpri = (pf[x] >> 10) & 7;
		const INT32 mopri = mo[x] >> ATARIRLE_PRIORITY_SHIFT;
		const INT32 mgep = (mopri >= pfpri) && !(pfpri & 4);
		INT32 cra, from_pf = 0;

		if (an[x] & 0x8f) {
			cra = an[x] & 0xff;
		} else if ((mo[x] & 0x3f) && ((mo[x] & 0x800) || mgep || !(pf[x] & 0x3f))) {
			cra = 0x1000 | (mo[x] & 0x7ff);
		} else {
			cra = pf[x] & 0xfff;
			from_pf = 1;
		}

		cra = BURN_ENDIAN_SWAP_INT16(cram[cra]);

		UINT32 rgb;
		rgb  = mram[(cra >> 10) & 0x1f] & 0xff0000;
		rgb |= mram[(cra >>  5) & 0x1f] & 0x00ff00;
		rgb |= mram[(cra >>  0) & 0x1f] & 0x0000ff;

		if (far_fx && from_pf && (!(pf[x] & 0x3f) || !(pf[x] & 0x2000))) {
			rgb = (far_fx == 1) ? 0 : WASH(rgb);
		}

		if (all_fx) {
			rgb = (all_fx == 1) ? 0 : WASH(rgb);
		}

		dst[x] = rgb;
	}
}

static void mix_tmek(UINT32 *dst, const UINT16 *an, const UINT16 *pf, const UINT16 *mo, const UINT16 *tm, const UINT16 *cram, const UINT16 *tram, const UINT32 *mram, INT32 lcr)
{
	for (INT32 x = 0; x < nScreenWidth; x++)
	{
		const INT32 pfpri = (pf[x] >> 10) & 7;
		const INT32 mopri = mo[x] >> ATARIRLE_PRIORITY_SHIFT;
		const INT32 mgep = (mopri >= pfpri) && !(pfpri & 4);
		INT32 cra, tra;

		if (an[x] & 0x8f) {
			cra = an[x] & 0xff;
			tra = tm[x] & 0xff;
		} else if ((mo[x] & 0x3f) && (mgep || !(pf[x] & 0x3f))) {
			cra = 0x1000 | (mo[x] & 0xfff);
			tra = 0x400 | (tm[x] & 0x3ff);
		} else {
			cra = pf[x] & 0xfff;
			tra = tm[x] & 0x3ff;
		}

		cra = BURN_ENDIAN_SWAP_INT16(cram[cra]);
		tra = BURN_ENDIAN_SWAP_INT16(tram[tra]);

		const INT32 mra = (tm[x] & 0xe00) << 1;

		// turn off color or translucency ram as appropriate
		const INT32 no_cra = !(pf[x] & 0x1000) && (tra & 0x8000);
		const INT32 no_tra = (cra & 0x8000) || ((pf[x] & 0x1000) && (pf[x] & 0x3f));
		if (no_cra) cra = 0;
		if (no_tra) tra = 0;

		UINT32 rgb;
		rgb  = mram[mra | ((cra >> 10) & 0x1f) | ((tra >> 5) & 0x3e0)] & 0xff0000;
		rgb |= mram[mra | ((cra >>  5) & 0x1f) | ((tra >> 0) & 0x3e0)] & 0x00ff00;
		rgb |= mram[mra | ((cra >>  0) & 0x1f) | ((tra << 5) & 0x3e0)] & 0x0000ff;

		if (lcr && (!(pf[x] & 0x3f) || !(pf[x] & 0x2000))) {
			rgb = 0xffffff;
		}

		dst[x] = rgb;
	}
}

// draw everything up to and including this line
static void DrvPartialDraw(INT32 line)
{
	const INT32 start = last_drawn;
	const INT32 end = (line >= nScreenHeight) ? nScreenHeight : (line + 1);

	if (start >= end) return;
	last_drawn = end;

	if (pBurnDraw == NULL) return;

	UINT16 *an_bitmap = BurnBitmapGetBitmap(5);

	GenericTilesSetClip(0, nScreenWidth, start, end);
	GenericTilemapSetScrollX(0, pf_scrollx);
	GenericTilemapSetScrollY(0, pf_scrolly);
	if (nBurnLayer & 1) {
		GenericTilemapDraw(0, pTransDraw, TMAP_FORCEOPAQUE);
	} else {
		memset(pTransDraw + start * nScreenWidth, 0, (end - start) * nScreenWidth * sizeof(UINT16));
	}
	if (nBurnLayer & 2) {
		GenericTilemapDraw(1, an_bitmap, TMAP_FORCEOPAQUE);
	} else {
		memset(an_bitmap + start * nScreenWidth, 0, (end - start) * nScreenWidth * sizeof(UINT16));
	}
	GenericTilesClearClip();

	const UINT16 *mo_bitmap = atarirle_get_vram(0, 0);
	const UINT16 *tm_bitmap = atarirle_get_vram(0, 1);

	const INT32 latch = BURN_ENDIAN_SWAP_INT16(DrvColRAM[0x30000 / 2]);
	const UINT16 *cram = DrvColRAM + 0x00000 / 2 + ((latch & 0x08) << 10);
	const UINT16 *tram = DrvColRAM + 0x20000 / 2 + ((latch & 0x30) << 8);
	const UINT32 *mram = DrvPalette + ((latch & 0xc0) << 7);

	for (INT32 y = start; y < end; y++)
	{
		const INT32 offset = y * nScreenWidth;

		if (is_primrage) {
			mix_primrage(DrvFrameBuf + offset, an_bitmap + offset, pTransDraw + offset, mo_bitmap + offset, cram, mram, latch & 7);
		} else {
			mix_tmek(DrvFrameBuf + offset, an_bitmap + offset, pTransDraw + offset, mo_bitmap + offset, tm_bitmap + offset, cram, tram, mram, latch & 7);
		}
	}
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

// the picture was already mixed in DrvPartialDraw(), this only copies it to the screen
static INT32 DrvDraw()
{
	if (pBurnDraw == NULL) return 0;

	const UINT32 *src = DrvFrameBuf;
	const INT32 direct = (nBurnBpp == 4 && BurnHighCol(0x12, 0x34, 0x56, 0) == 0x123456);

	for (INT32 y = 0; y < nScreenHeight; y++, src += nScreenWidth)
	{
		UINT8 *dst = pBurnDraw + y * nBurnPitch;

		if (direct) {
			memcpy(dst, src, nScreenWidth * sizeof(UINT32));
			continue;
		}

		for (INT32 x = 0; x < nScreenWidth; x++, dst += nBurnBpp) {
			PutPix(dst, BurnHighCol((src[x] >> 16) & 0xff, (src[x] >> 8) & 0xff, src[x] & 0xff, 0));
		}
	}

	return 0;
}

static void run_main_cpu(INT32 target)
{
	while (SekTotalCycles() < target)
	{
		if (SekTotalCycles() >= nNextIRQ6) {
			nNextIRQ6 += 25000000 / 250; // every 4ms
			scanline_int_state = 1;
			set_irq(6, 1);
		}

		const INT32 end = (nNextIRQ6 < target) ? nNextIRQ6 : target;
		SekRun(end - SekTotalCycles());
	}
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset(1);
	}

	{
		DrvInputs[0] = 0xffff;
		DrvInputs[1] = 0xffff;
		DrvInputs[2] = 0xffff;

		for (INT32 i = 0; i < 16; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
			if (i == 6 || i == 7) DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
		}

		if (!is_primrage) {
			DrvAnalog[3] = ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x00, 0xff);
			DrvAnalog[2] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE, 0x00, 0xff);
			DrvAnalog[7] = ProcessAnalog(DrvAnalogPort2, 0, INPUT_DEADZONE, 0x00, 0xff);
			DrvAnalog[6] = ProcessAnalog(DrvAnalogPort3, 0, INPUT_DEADZONE, 0x00, 0xff);
		}
	}

	const INT32 nInterleave = 262;
	nCyclesTotal[0] = (INT32)((INT64)25000000 * 100 / nBurnFPS);
	nCyclesTotal[1] = (INT32)((INT64)CAGE_CLOCK * 100 / nBurnFPS);

	SekOpen(0);
	SekNewFrame();
	SekIdle(nExtraCycles);
	cageNewFrame(nCyclesTotal[1]);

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
			video_int_state = 1;
			set_irq(4, 1);
		}

		if ((i & 7) == 0) scanline_update(i);

		run_main_cpu((INT32)((INT64)nCyclesTotal[0] * (i + 1) / nInterleave));
		cage_sync();
	}

	cageRun(nCyclesTotal[1]);

	nExtraCycles = SekTotalCycles() - nCyclesTotal[0];
	nNextIRQ6 -= nCyclesTotal[0];
	adc_start -= nCyclesTotal[0];

	SekClose();

	cageUpdate(pBurnSoundOut, nBurnSoundLen);

	if (pBurnDraw) {
		BurnDrvRedraw();
	}

	return 0;
}

static INT32 DrvScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029702;
	}

	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");
	}

	if (nAction & ACB_NVRAM) {
		ScanVar(DrvEEPROM, 0x800, "NV RAM");
	}

	if (nAction & ACB_DRIVER_DATA) {
		SekScan(nAction);
		cageScan(nAction, pnMin);
		atarirle_scan(nAction, pnMin);

		// the sprites aren't rendered every frame
		for (INT32 i = 1; i < 5; i++) {
			ScanVar(BurnBitmapGetBitmap(i), nScreenWidth * nScreenHeight * sizeof(UINT16), "Sprite Bitmap");
		}

		SCAN_VAR(scanline_int_state);
		SCAN_VAR(video_int_state);
		SCAN_VAR(ignore_writes);
		SCAN_VAR(eeprom_unlocked);
		SCAN_VAR(pf_scrollx);
		SCAN_VAR(pf_scrolly);
		SCAN_VAR(pf_color_bank);
		SCAN_VAR(pf_tile_bank);
		SCAN_VAR(xga_mode);
		SCAN_VAR(xga_select_pending);
		SCAN_VAR(xga_taps);
		SCAN_VAR(xga_reply);
		SCAN_VAR(adc_active);
		SCAN_VAR(adc_address);
		SCAN_VAR(adc_data);
		SCAN_VAR(adc_eoc);
		SCAN_VAR(adc_start);
		SCAN_VAR(nNextIRQ6);
		SCAN_VAR(nExtraCycles);
	}

	if (nAction & ACB_WRITE) {
		DrvPaletteUpdate();
	}

	return 0;
}

static INT32 TmekInit()
{
	return DrvInit(0, 1, 0x4fad);
}

static INT32 Tmek20Init() // no protection
{
	return DrvInit(0, 0, 0x4fad);
}

static INT32 PrimrageInit()
{
	return DrvInit(1, 1, 0x42f2);
}

static INT32 Primrage20Init()
{
	return DrvInit(1, 1, 0x48a4);
}


// T-MEK (v5.1, The Warlords)

static struct BurnRomInfo tmekRomDesc[] = {
	{ "0044d",                           0x020000, 0x1cd62725, 1 | BRF_PRG | BRF_ESS },            //  0 68EC020 Code
	{ "0043d",                           0x020000, 0x82185051, 1 | BRF_PRG | BRF_ESS },            //  1
	{ "0042d",                           0x020000, 0xef9feda4, 1 | BRF_PRG | BRF_ESS },            //  2
	{ "0041d",                           0x020000, 0x179da056, 1 | BRF_PRG | BRF_ESS },            //  3
	{ "0078c",                           0x080000, 0xff5b979a, 2 | BRF_PRG | BRF_ESS },            //  4 TMS320C31 Boot ROM
	{ "0077",                            0x200000, 0x8f650f8b, 3 | BRF_SND },                      //  5 TMS320C31 Sound ROMs
	{ "2501a",                           0x080000, 0x98e51103, 3 | BRF_SND },                      //  6
	{ "2500a",                           0x080000, 0x49c0136c, 3 | BRF_SND },                      //  7
	{ "2503a",                           0x080000, 0x4376f3eb, 3 | BRF_SND },                      //  8
	{ "2502a",                           0x080000, 0xa48e6a5f, 3 | BRF_SND },                      //  9
	{ "0076",                            0x200000, 0x74dffe2d, 3 | BRF_SND },                      // 10
	{ "0074",                            0x200000, 0x8dfc6ce0, 3 | BRF_SND },                      // 11
	{ "0250",                            0x080000, 0x56bd9f25, 4 | BRF_GRA },                      // 12 Playfield Tiles
	{ "0253a",                           0x080000, 0x23e2f83d, 4 | BRF_GRA },                      // 13
	{ "0251",                            0x080000, 0x0d3b08f7, 4 | BRF_GRA },                      // 14
	{ "0254a",                           0x080000, 0x448aea87, 4 | BRF_GRA },                      // 15
	{ "0252",                            0x080000, 0x95a1c23b, 4 | BRF_GRA },                      // 16
	{ "0255a",                           0x080000, 0xf0fbb700, 4 | BRF_GRA },                      // 17
	{ "0045a",                           0x020000, 0x057a5304, 5 | BRF_GRA },                      // 18 Alphanumerics
	{ "0300",                            0x100000, 0x8367ddac, 6 | BRF_GRA },                      // 19 RLE Sprites
	{ "0301",                            0x100000, 0x94524b5b, 6 | BRF_GRA },                      // 20
	{ "0302",                            0x100000, 0xc03f1aa7, 6 | BRF_GRA },                      // 21
	{ "0303",                            0x100000, 0x3ac5b24f, 6 | BRF_GRA },                      // 22
	{ "0304",                            0x100000, 0xb053ef78, 6 | BRF_GRA },                      // 23
	{ "0305",                            0x100000, 0xb012b8e9, 6 | BRF_GRA },                      // 24
	{ "0306",                            0x100000, 0xd086f149, 6 | BRF_GRA },                      // 25
	{ "0307",                            0x100000, 0x49c1a541, 6 | BRF_GRA },                      // 26
	{ "0308",                            0x100000, 0x97033c8a, 6 | BRF_GRA },                      // 27
	{ "0309",                            0x100000, 0xe095ecb3, 6 | BRF_GRA },                      // 28
	{ "0310",                            0x100000, 0xe056a0c3, 6 | BRF_GRA },                      // 29
	{ "0311",                            0x100000, 0x05afb2dc, 6 | BRF_GRA },                      // 30
	{ "0312",                            0x100000, 0xcc224dae, 6 | BRF_GRA },                      // 31
	{ "0313",                            0x100000, 0xa8cf049d, 6 | BRF_GRA },                      // 32
	{ "0314",                            0x100000, 0x4f01db8d, 6 | BRF_GRA },                      // 33
	{ "0315",                            0x100000, 0x28e97d06, 6 | BRF_GRA },                      // 34
	{ "0001a",                           0x000200, 0xa70ade3f, 7 | BRF_OPT },                      // 35 Growth Renderer Microcode
	{ "0001b",                           0x000200, 0xf4768b4d, 7 | BRF_OPT },                      // 36
	{ "0001c",                           0x000200, 0x22a76ad4, 7 | BRF_OPT },                      // 37
};

STD_ROM_PICK(tmek)
STD_ROM_FN(tmek)

struct BurnDriver BurnDrvTmek = {
	"tmek", NULL, NULL, NULL, "1994",
	"T-MEK (v5.1, The Warlords)\0", NULL, "Atari Games", "Atari GT",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, tmekRomInfo, tmekRomName, NULL, NULL, NULL, NULL, TmekInputInfo, TmekDIPInfo,
	TmekInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	336, 240, 4, 3
};


// T-MEK (v5.1, prototype)

static struct BurnRomInfo tmek51pRomDesc[] = {
	{ "prog0",                           0x020000, 0xdf16ffc1, 1 | BRF_PRG | BRF_ESS },            //  0 68EC020 Code
	{ "prog1",                           0x020000, 0xa5ab6b62, 1 | BRF_PRG | BRF_ESS },            //  1
	{ "prog2",                           0x020000, 0xbdcf5942, 1 | BRF_PRG | BRF_ESS },            //  2
	{ "prog3",                           0x020000, 0x7b59022a, 1 | BRF_PRG | BRF_ESS },            //  3
	{ "0078c",                           0x080000, 0xff5b979a, 2 | BRF_PRG | BRF_ESS },            //  4 TMS320C31 Boot ROM
	{ "0077",                            0x200000, 0x8f650f8b, 3 | BRF_SND },                      //  5 TMS320C31 Sound ROMs
	{ "2501a",                           0x080000, 0x98e51103, 3 | BRF_SND },                      //  6
	{ "2500a",                           0x080000, 0x49c0136c, 3 | BRF_SND },                      //  7
	{ "2503a",                           0x080000, 0x4376f3eb, 3 | BRF_SND },                      //  8
	{ "2502a",                           0x080000, 0xa48e6a5f, 3 | BRF_SND },                      //  9
	{ "0076",                            0x200000, 0x74dffe2d, 3 | BRF_SND },                      // 10
	{ "0074",                            0x200000, 0x8dfc6ce0, 3 | BRF_SND },                      // 11
	{ "0250",                            0x080000, 0x56bd9f25, 4 | BRF_GRA },                      // 12 Playfield Tiles
	{ "0253a",                           0x080000, 0x23e2f83d, 4 | BRF_GRA },                      // 13
	{ "0251",                            0x080000, 0x0d3b08f7, 4 | BRF_GRA },                      // 14
	{ "0254a",                           0x080000, 0x448aea87, 4 | BRF_GRA },                      // 15
	{ "0252",                            0x080000, 0x95a1c23b, 4 | BRF_GRA },                      // 16
	{ "0255a",                           0x080000, 0xf0fbb700, 4 | BRF_GRA },                      // 17
	{ "0045a",                           0x020000, 0x057a5304, 5 | BRF_GRA },                      // 18 Alphanumerics
	{ "0300",                            0x100000, 0x8367ddac, 6 | BRF_GRA },                      // 19 RLE Sprites
	{ "0301",                            0x100000, 0x94524b5b, 6 | BRF_GRA },                      // 20
	{ "0302",                            0x100000, 0xc03f1aa7, 6 | BRF_GRA },                      // 21
	{ "0303",                            0x100000, 0x3ac5b24f, 6 | BRF_GRA },                      // 22
	{ "0304",                            0x100000, 0xb053ef78, 6 | BRF_GRA },                      // 23
	{ "0305",                            0x100000, 0xb012b8e9, 6 | BRF_GRA },                      // 24
	{ "0306",                            0x100000, 0xd086f149, 6 | BRF_GRA },                      // 25
	{ "0307",                            0x100000, 0x49c1a541, 6 | BRF_GRA },                      // 26
	{ "0308",                            0x100000, 0x97033c8a, 6 | BRF_GRA },                      // 27
	{ "0309",                            0x100000, 0xe095ecb3, 6 | BRF_GRA },                      // 28
	{ "0310",                            0x100000, 0xe056a0c3, 6 | BRF_GRA },                      // 29
	{ "0311",                            0x100000, 0x05afb2dc, 6 | BRF_GRA },                      // 30
	{ "0312",                            0x100000, 0xcc224dae, 6 | BRF_GRA },                      // 31
	{ "0313",                            0x100000, 0xa8cf049d, 6 | BRF_GRA },                      // 32
	{ "0314",                            0x100000, 0x4f01db8d, 6 | BRF_GRA },                      // 33
	{ "0315",                            0x100000, 0x28e97d06, 6 | BRF_GRA },                      // 34
	{ "0001a",                           0x000200, 0xa70ade3f, 7 | BRF_OPT },                      // 35 Growth Renderer Microcode
	{ "0001b",                           0x000200, 0xf4768b4d, 7 | BRF_OPT },                      // 36
	{ "0001c",                           0x000200, 0x22a76ad4, 7 | BRF_OPT },                      // 37
};

STD_ROM_PICK(tmek51p)
STD_ROM_FN(tmek51p)

struct BurnDriver BurnDrvTmek51p = {
	"tmek51p", "tmek", NULL, NULL, "1994",
	"T-MEK (v5.1, prototype)\0", NULL, "Atari Games", "Atari GT",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, tmek51pRomInfo, tmek51pRomName, NULL, NULL, NULL, NULL, TmekInputInfo, TmekDIPInfo,
	TmekInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	336, 240, 4, 3
};


// T-MEK (v4.5)

static struct BurnRomInfo tmek45RomDesc[] = {
	{ "0044c",                           0x020000, 0x6079fc3f, 1 | BRF_PRG | BRF_ESS },            //  0 68EC020 Code
	{ "0043c",                           0x020000, 0x23d6388b, 1 | BRF_PRG | BRF_ESS },            //  1
	{ "0042c",                           0x020000, 0xba8745be, 1 | BRF_PRG | BRF_ESS },            //  2
	{ "0041c",                           0x020000, 0x0285bc17, 1 | BRF_PRG | BRF_ESS },            //  3
	{ "0078b",                           0x080000, 0xa952771c, 2 | BRF_PRG | BRF_ESS },            //  4 TMS320C31 Boot ROM
	{ "0077",                            0x200000, 0x8f650f8b, 3 | BRF_SND },                      //  5 TMS320C31 Sound ROMs
	{ "2501a",                           0x080000, 0x98e51103, 3 | BRF_SND },                      //  6
	{ "2500a",                           0x080000, 0x49c0136c, 3 | BRF_SND },                      //  7
	{ "2503a",                           0x080000, 0x4376f3eb, 3 | BRF_SND },                      //  8
	{ "2502a",                           0x080000, 0xa48e6a5f, 3 | BRF_SND },                      //  9
	{ "0076",                            0x200000, 0x74dffe2d, 3 | BRF_SND },                      // 10
	{ "0074",                            0x200000, 0x8dfc6ce0, 3 | BRF_SND },                      // 11
	{ "0250",                            0x080000, 0x56bd9f25, 4 | BRF_GRA },                      // 12 Playfield Tiles
	{ "0253a",                           0x080000, 0x23e2f83d, 4 | BRF_GRA },                      // 13
	{ "0251",                            0x080000, 0x0d3b08f7, 4 | BRF_GRA },                      // 14
	{ "0254a",                           0x080000, 0x448aea87, 4 | BRF_GRA },                      // 15
	{ "0252",                            0x080000, 0x95a1c23b, 4 | BRF_GRA },                      // 16
	{ "0255a",                           0x080000, 0xf0fbb700, 4 | BRF_GRA },                      // 17
	{ "0045a",                           0x020000, 0x057a5304, 5 | BRF_GRA },                      // 18 Alphanumerics
	{ "0300",                            0x100000, 0x8367ddac, 6 | BRF_GRA },                      // 19 RLE Sprites
	{ "0301",                            0x100000, 0x94524b5b, 6 | BRF_GRA },                      // 20
	{ "0302",                            0x100000, 0xc03f1aa7, 6 | BRF_GRA },                      // 21
	{ "0303",                            0x100000, 0x3ac5b24f, 6 | BRF_GRA },                      // 22
	{ "0304",                            0x100000, 0xb053ef78, 6 | BRF_GRA },                      // 23
	{ "0305",                            0x100000, 0xb012b8e9, 6 | BRF_GRA },                      // 24
	{ "0306",                            0x100000, 0xd086f149, 6 | BRF_GRA },                      // 25
	{ "0307",                            0x100000, 0x49c1a541, 6 | BRF_GRA },                      // 26
	{ "0308",                            0x100000, 0x97033c8a, 6 | BRF_GRA },                      // 27
	{ "0309",                            0x100000, 0xe095ecb3, 6 | BRF_GRA },                      // 28
	{ "0310",                            0x100000, 0xe056a0c3, 6 | BRF_GRA },                      // 29
	{ "0311",                            0x100000, 0x05afb2dc, 6 | BRF_GRA },                      // 30
	{ "0312",                            0x100000, 0xcc224dae, 6 | BRF_GRA },                      // 31
	{ "0313",                            0x100000, 0xa8cf049d, 6 | BRF_GRA },                      // 32
	{ "0314",                            0x100000, 0x4f01db8d, 6 | BRF_GRA },                      // 33
	{ "0315",                            0x100000, 0x28e97d06, 6 | BRF_GRA },                      // 34
	{ "0001a",                           0x000200, 0xa70ade3f, 7 | BRF_OPT },                      // 35 Growth Renderer Microcode
	{ "0001b",                           0x000200, 0xf4768b4d, 7 | BRF_OPT },                      // 36
	{ "0001c",                           0x000200, 0x22a76ad4, 7 | BRF_OPT },                      // 37
};

STD_ROM_PICK(tmek45)
STD_ROM_FN(tmek45)

struct BurnDriver BurnDrvTmek45 = {
	"tmek45", "tmek", NULL, NULL, "1994",
	"T-MEK (v4.5)\0", NULL, "Atari Games", "Atari GT",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, tmek45RomInfo, tmek45RomName, NULL, NULL, NULL, NULL, TmekInputInfo, TmekDIPInfo,
	TmekInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	336, 240, 4, 3
};


// T-MEK (v4.4)

static struct BurnRomInfo tmek44RomDesc[] = {
	{ "0044b",                           0x020000, 0xf7cc0590, 1 | BRF_PRG | BRF_ESS },            //  0 68EC020 Code
	{ "0043b",                           0x020000, 0x9fb8e072, 1 | BRF_PRG | BRF_ESS },            //  1
	{ "0042b",                           0x020000, 0xce68a9b3, 1 | BRF_PRG | BRF_ESS },            //  2
	{ "0041b",                           0x020000, 0xb71ec759, 1 | BRF_PRG | BRF_ESS },            //  3
	{ "0078a",                           0x080000, 0x314d736f, 2 | BRF_PRG | BRF_ESS },            //  4 TMS320C31 Boot ROM
	{ "0077",                            0x200000, 0x8f650f8b, 3 | BRF_SND },                      //  5 TMS320C31 Sound ROMs
	{ "2501a",                           0x080000, 0x98e51103, 3 | BRF_SND },                      //  6
	{ "2500a",                           0x080000, 0x49c0136c, 3 | BRF_SND },                      //  7
	{ "2503a",                           0x080000, 0x4376f3eb, 3 | BRF_SND },                      //  8
	{ "2502a",                           0x080000, 0xa48e6a5f, 3 | BRF_SND },                      //  9
	{ "0076",                            0x200000, 0x74dffe2d, 3 | BRF_SND },                      // 10
	{ "0074",                            0x200000, 0x8dfc6ce0, 3 | BRF_SND },                      // 11
	{ "0250",                            0x080000, 0x56bd9f25, 4 | BRF_GRA },                      // 12 Playfield Tiles
	{ "0253a",                           0x080000, 0x23e2f83d, 4 | BRF_GRA },                      // 13
	{ "0251",                            0x080000, 0x0d3b08f7, 4 | BRF_GRA },                      // 14
	{ "0254a",                           0x080000, 0x448aea87, 4 | BRF_GRA },                      // 15
	{ "0252",                            0x080000, 0x95a1c23b, 4 | BRF_GRA },                      // 16
	{ "0255a",                           0x080000, 0xf0fbb700, 4 | BRF_GRA },                      // 17
	{ "0045a",                           0x020000, 0x057a5304, 5 | BRF_GRA },                      // 18 Alphanumerics
	{ "0300",                            0x100000, 0x8367ddac, 6 | BRF_GRA },                      // 19 RLE Sprites
	{ "0301",                            0x100000, 0x94524b5b, 6 | BRF_GRA },                      // 20
	{ "0302",                            0x100000, 0xc03f1aa7, 6 | BRF_GRA },                      // 21
	{ "0303",                            0x100000, 0x3ac5b24f, 6 | BRF_GRA },                      // 22
	{ "0304",                            0x100000, 0xb053ef78, 6 | BRF_GRA },                      // 23
	{ "0305",                            0x100000, 0xb012b8e9, 6 | BRF_GRA },                      // 24
	{ "0306",                            0x100000, 0xd086f149, 6 | BRF_GRA },                      // 25
	{ "0307",                            0x100000, 0x49c1a541, 6 | BRF_GRA },                      // 26
	{ "0308",                            0x100000, 0x97033c8a, 6 | BRF_GRA },                      // 27
	{ "0309",                            0x100000, 0xe095ecb3, 6 | BRF_GRA },                      // 28
	{ "0310",                            0x100000, 0xe056a0c3, 6 | BRF_GRA },                      // 29
	{ "0311",                            0x100000, 0x05afb2dc, 6 | BRF_GRA },                      // 30
	{ "0312",                            0x100000, 0xcc224dae, 6 | BRF_GRA },                      // 31
	{ "0313",                            0x100000, 0xa8cf049d, 6 | BRF_GRA },                      // 32
	{ "0314",                            0x100000, 0x4f01db8d, 6 | BRF_GRA },                      // 33
	{ "0315",                            0x100000, 0x28e97d06, 6 | BRF_GRA },                      // 34
	{ "0001a",                           0x000200, 0xa70ade3f, 7 | BRF_OPT },                      // 35 Growth Renderer Microcode
	{ "0001b",                           0x000200, 0xf4768b4d, 7 | BRF_OPT },                      // 36
	{ "0001c",                           0x000200, 0x22a76ad4, 7 | BRF_OPT },                      // 37
};

STD_ROM_PICK(tmek44)
STD_ROM_FN(tmek44)

struct BurnDriver BurnDrvTmek44 = {
	"tmek44", "tmek", NULL, NULL, "1994",
	"T-MEK (v4.4)\0", NULL, "Atari Games", "Atari GT",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, tmek44RomInfo, tmek44RomName, NULL, NULL, NULL, NULL, TmekInputInfo, TmekDIPInfo,
	TmekInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	336, 240, 4, 3
};


// T-MEK (v2.0, prototype)

static struct BurnRomInfo tmek20RomDesc[] = {
	{ "pgm0",                            0x020000, 0xf5f7f7be, 1 | BRF_PRG | BRF_ESS },            //  0 68EC020 Code
	{ "pgm1",                            0x020000, 0x284f7971, 1 | BRF_PRG | BRF_ESS },            //  1
	{ "pgm2",                            0x020000, 0xce9a77d4, 1 | BRF_PRG | BRF_ESS },            //  2
	{ "pgm3",                            0x020000, 0x28b0e210, 1 | BRF_PRG | BRF_ESS },            //  3
	{ "0078",                            0x080000, 0x314d736f, 2 | BRF_PRG | BRF_ESS },            //  4 TMS320C31 Boot ROM
	{ "0077",                            0x200000, 0x8f650f8b, 3 | BRF_SND },                      //  5 TMS320C31 Sound ROMs
	{ "2501a",                           0x080000, 0x98e51103, 3 | BRF_SND },                      //  6
	{ "2500a",                           0x080000, 0x49c0136c, 3 | BRF_SND },                      //  7
	{ "2503a",                           0x080000, 0x4376f3eb, 3 | BRF_SND },                      //  8
	{ "2502a",                           0x080000, 0xa48e6a5f, 3 | BRF_SND },                      //  9
	{ "0076",                            0x200000, 0x74dffe2d, 3 | BRF_SND },                      // 10
	{ "0074",                            0x200000, 0x8dfc6ce0, 3 | BRF_SND },                      // 11
	{ "0250",                            0x080000, 0x56bd9f25, 4 | BRF_GRA },                      // 12 Playfield Tiles
	{ "0253a",                           0x080000, 0x23e2f83d, 4 | BRF_GRA },                      // 13
	{ "0251",                            0x080000, 0x0d3b08f7, 4 | BRF_GRA },                      // 14
	{ "0254a",                           0x080000, 0x448aea87, 4 | BRF_GRA },                      // 15
	{ "0252",                            0x080000, 0x95a1c23b, 4 | BRF_GRA },                      // 16
	{ "0255a",                           0x080000, 0xf0fbb700, 4 | BRF_GRA },                      // 17
	{ "alpha",                           0x020000, 0x8f57a604, 5 | BRF_GRA },                      // 18 Alphanumerics
	{ "0300",                            0x100000, 0x8367ddac, 6 | BRF_GRA },                      // 19 RLE Sprites
	{ "0301",                            0x100000, 0x94524b5b, 6 | BRF_GRA },                      // 20
	{ "0302",                            0x100000, 0xc03f1aa7, 6 | BRF_GRA },                      // 21
	{ "0303",                            0x100000, 0x3ac5b24f, 6 | BRF_GRA },                      // 22
	{ "0304",                            0x100000, 0xb053ef78, 6 | BRF_GRA },                      // 23
	{ "0305",                            0x100000, 0xb012b8e9, 6 | BRF_GRA },                      // 24
	{ "0306",                            0x100000, 0xd086f149, 6 | BRF_GRA },                      // 25
	{ "0307",                            0x100000, 0x49c1a541, 6 | BRF_GRA },                      // 26
	{ "0308",                            0x100000, 0x97033c8a, 6 | BRF_GRA },                      // 27
	{ "0309",                            0x100000, 0xe095ecb3, 6 | BRF_GRA },                      // 28
	{ "0310",                            0x100000, 0xe056a0c3, 6 | BRF_GRA },                      // 29
	{ "0311",                            0x100000, 0x05afb2dc, 6 | BRF_GRA },                      // 30
	{ "0312",                            0x100000, 0xcc224dae, 6 | BRF_GRA },                      // 31
	{ "0313",                            0x100000, 0xa8cf049d, 6 | BRF_GRA },                      // 32
	{ "0314",                            0x100000, 0x4f01db8d, 6 | BRF_GRA },                      // 33
	{ "0315",                            0x100000, 0x28e97d06, 6 | BRF_GRA },                      // 34
	{ "0001a",                           0x000200, 0xa70ade3f, 7 | BRF_OPT },                      // 35 Growth Renderer Microcode
	{ "0001b",                           0x000200, 0xf4768b4d, 7 | BRF_OPT },                      // 36
	{ "0001c",                           0x000200, 0x22a76ad4, 7 | BRF_OPT },                      // 37
};

STD_ROM_PICK(tmek20)
STD_ROM_FN(tmek20)

struct BurnDriver BurnDrvTmek20 = {
	"tmek20", "tmek", NULL, NULL, "1994",
	"T-MEK (v2.0, prototype)\0", NULL, "Atari Games", "Atari GT",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, tmek20RomInfo, tmek20RomName, NULL, NULL, NULL, NULL, TmekInputInfo, TmekDIPInfo,
	Tmek20Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	336, 240, 4, 3
};


// Primal Rage (version 2.3, Jan 1995)

static struct BurnRomInfo primrageRomDesc[] = {
	{ "rage_136102-2044a_pgmuu.29l",     0x080000, 0x85556b91, 1 | BRF_PRG | BRF_ESS },            //  0 68EC020 Code
	{ "rage_136102-2043a_pgmum.28l",     0x080000, 0x4d3414d0, 1 | BRF_PRG | BRF_ESS },            //  1
	{ "rage_136102-2042a_pgmlm.26l",     0x080000, 0x6b91e8ea, 1 | BRF_PRG | BRF_ESS },            //  2
	{ "rage_136102-2041a_pgmll.24l",     0x080000, 0x9958f715, 1 | BRF_PRG | BRF_ESS },            //  3
	{ "rage_136102-1045b_dspsub.11a",    0x080000, 0x0656435f, 2 | BRF_PRG | BRF_ESS },            //  4 TMS320C31 Boot ROM
	{ "136102-0075_dspsub.11c",          0x200000, 0x02448be6, 3 | BRF_SND },                      //  5 TMS320C31 Sound ROMs
	{ "136102-0077_dspsub.11e",          0x200000, 0x057aff9a, 3 | BRF_SND },                      //  6
	{ "rage_136102-0050a_pf0l.25n",      0x080000, 0x66896e8f, 4 | BRF_GRA },                      //  7 Playfield Tiles
	{ "rage_136102-0051a_pf0m.27n",      0x080000, 0xfb5b3e7b, 4 | BRF_GRA },                      //  8
	{ "rage_136102-0052a_pf0h.28n",      0x080000, 0xcbe38670, 4 | BRF_GRA },                      //  9
	{ "rage_136102-1078a_alpha.22p",     0x020000, 0x1d3260bf, 5 | BRF_GRA },                      // 10 Alphanumerics
	{ "136102-2100a_mol0.2v",            0x080000, 0x433d4925, 6 | BRF_GRA },                      // 11 RLE Sprites
	{ "136102-2101a_moh0.2w",            0x080000, 0x78c7bb2b, 6 | BRF_GRA },                      // 12
	{ "136102-0332.mol1.0",              0x100000, 0x610cfcb4, 6 | BRF_GRA },                      // 13
	{ "136102-0333.moh1.0",              0x100000, 0x3320448e, 6 | BRF_GRA },                      // 14
	{ "136102-0334.mol1.1",              0x100000, 0xbe3acb6f, 6 | BRF_GRA },                      // 15
	{ "136102-0335.moh1.1",              0x100000, 0xe4f6e87a, 6 | BRF_GRA },                      // 16
	{ "136102-0336.mol1.2",              0x100000, 0xa78a8525, 6 | BRF_GRA },                      // 17
	{ "136102-0337.moh1.2",              0x100000, 0x73fdd050, 6 | BRF_GRA },                      // 18
	{ "136102-0338.mol1.3",              0x100000, 0xfa19cae6, 6 | BRF_GRA },                      // 19
	{ "136102-0339.moh1.3",              0x100000, 0xe0cd1393, 6 | BRF_GRA },                      // 20
	{ "136102-0316.mol0.0",              0x100000, 0x9301c672, 6 | BRF_GRA },                      // 21
	{ "136102-0317.moh0.0",              0x100000, 0x9e3b831a, 6 | BRF_GRA },                      // 22
	{ "136102-0318.mol0.1",              0x100000, 0x8523db5d, 6 | BRF_GRA },                      // 23
	{ "136102-0319.moh0.1",              0x100000, 0x42f22e4b, 6 | BRF_GRA },                      // 24
	{ "136102-0320.mol0.2",              0x100000, 0x21369d13, 6 | BRF_GRA },                      // 25
	{ "136102-0321.moh0.2",              0x100000, 0x3b7d498a, 6 | BRF_GRA },                      // 26
	{ "136102-0322.mol0.3",              0x100000, 0x05e9f407, 6 | BRF_GRA },                      // 27
	{ "136102-0323.moh0.3",              0x100000, 0x603f3bb6, 6 | BRF_GRA },                      // 28
	{ "136102-0324.mol0.4",              0x100000, 0x3c37769f, 6 | BRF_GRA },                      // 29
	{ "136102-0325.moh0.4",              0x100000, 0xf43321e3, 6 | BRF_GRA },                      // 30
	{ "136102-0326.mol0.5",              0x100000, 0x63d4ccea, 6 | BRF_GRA },                      // 31
	{ "136102-0327.moh0.5",              0x100000, 0x9f4806d5, 6 | BRF_GRA },                      // 32
	{ "136102-0328.mol0.6",              0x100000, 0xa08d73e1, 6 | BRF_GRA },                      // 33
	{ "136102-0329.moh0.6",              0x100000, 0xeff3d2cd, 6 | BRF_GRA },                      // 34
	{ "136102-0330.mol0.7",              0x100000, 0x7bf6bb8f, 6 | BRF_GRA },                      // 35
	{ "136102-0331.moh0.7",              0x100000, 0xc6a64dad, 6 | BRF_GRA },                      // 36
	{ "136094-0001a.13s",                0x000200, 0xa70ade3f, 7 | BRF_OPT },                      // 37 Growth Renderer Microcode
	{ "136094-0002a.14s",                0x000200, 0xf4768b4d, 7 | BRF_OPT },                      // 38
	{ "136094-0003a.15s",                0x000200, 0x22a76ad4, 7 | BRF_OPT },                      // 39
};

STD_ROM_PICK(primrage)
STD_ROM_FN(primrage)

struct BurnDriver BurnDrvPrimrage = {
	"primrage", NULL, NULL, NULL, "1994",
	"Primal Rage (version 2.3, Jan 1995)\0", NULL, "Atari Games", "Atari GT",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_POST90S, GBF_VSFIGHT, 0,
	NULL, primrageRomInfo, primrageRomName, NULL, NULL, NULL, NULL, PrimrageInputInfo, PrimrageDIPInfo,
	PrimrageInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	336, 240, 4, 3
};


// Primal Rage (version 2.3, Dec 1994)

static struct BurnRomInfo primrageoRomDesc[] = {
	{ "136102-1044b.29l",                0x080000, 0x35c9c34b, 1 | BRF_PRG | BRF_ESS },            //  0 68EC020 Code
	{ "136102-1043b.28l",                0x080000, 0x86322829, 1 | BRF_PRG | BRF_ESS },            //  1
	{ "136102-1042b.27l",                0x080000, 0x750e8095, 1 | BRF_PRG | BRF_ESS },            //  2
	{ "136102-1041b.25l",                0x080000, 0x6a90d283, 1 | BRF_PRG | BRF_ESS },            //  3
	{ "136102-1078a.11a",                0x080000, 0x0656435f, 2 | BRF_PRG | BRF_ESS },            //  4 TMS320C31 Boot ROM
	{ "136102-0075",                     0x200000, 0xb685a88e, 3 | BRF_SND },                      //  5 TMS320C31 Sound ROMs
	{ "136102-0077",                     0x200000, 0x3283cea8, 3 | BRF_SND },                      //  6
	{ "136102-0050a.25n",                0x080000, 0x66896e8f, 4 | BRF_GRA },                      //  7 Playfield Tiles
	{ "136102-0051a.27n",                0x080000, 0xfb5b3e7b, 4 | BRF_GRA },                      //  8
	{ "136102-0052a.28n",                0x080000, 0xcbe38670, 4 | BRF_GRA },                      //  9
	{ "136102-1045b.23p",                0x020000, 0x1d3260bf, 5 | BRF_GRA },                      // 10 Alphanumerics
	{ "136102-1100a.2v",                 0x080000, 0x6e9c80b5, 6 | BRF_GRA },                      // 11 RLE Sprites
	{ "136102-1101a.2w",                 0x080000, 0xbb7ee624, 6 | BRF_GRA },                      // 12
	{ "136102-0332.mol1.0",              0x100000, 0x610cfcb4, 6 | BRF_GRA },                      // 13
	{ "136102-0333.moh1.0",              0x100000, 0x3320448e, 6 | BRF_GRA },                      // 14
	{ "136102-0334.mol1.1",              0x100000, 0xbe3acb6f, 6 | BRF_GRA },                      // 15
	{ "136102-0335.moh1.1",              0x100000, 0xe4f6e87a, 6 | BRF_GRA },                      // 16
	{ "136102-0336.mol1.2",              0x100000, 0xa78a8525, 6 | BRF_GRA },                      // 17
	{ "136102-0337.moh1.2",              0x100000, 0x73fdd050, 6 | BRF_GRA },                      // 18
	{ "136102-0338.mol1.3",              0x100000, 0xfa19cae6, 6 | BRF_GRA },                      // 19
	{ "136102-0339.moh1.3",              0x100000, 0xe0cd1393, 6 | BRF_GRA },                      // 20
	{ "136102-0316.mol0.0",              0x100000, 0x9301c672, 6 | BRF_GRA },                      // 21
	{ "136102-0317.moh0.0",              0x100000, 0x9e3b831a, 6 | BRF_GRA },                      // 22
	{ "136102-0318.mol0.1",              0x100000, 0x8523db5d, 6 | BRF_GRA },                      // 23
	{ "136102-0319.moh0.1",              0x100000, 0x42f22e4b, 6 | BRF_GRA },                      // 24
	{ "136102-0320.mol0.2",              0x100000, 0x21369d13, 6 | BRF_GRA },                      // 25
	{ "136102-0321.moh0.2",              0x100000, 0x3b7d498a, 6 | BRF_GRA },                      // 26
	{ "136102-0322.mol0.3",              0x100000, 0x05e9f407, 6 | BRF_GRA },                      // 27
	{ "136102-0323.moh0.3",              0x100000, 0x603f3bb6, 6 | BRF_GRA },                      // 28
	{ "136102-0324.mol0.4",              0x100000, 0x3c37769f, 6 | BRF_GRA },                      // 29
	{ "136102-0325.moh0.4",              0x100000, 0xf43321e3, 6 | BRF_GRA },                      // 30
	{ "136102-0326.mol0.5",              0x100000, 0x63d4ccea, 6 | BRF_GRA },                      // 31
	{ "136102-0327.moh0.5",              0x100000, 0x9f4806d5, 6 | BRF_GRA },                      // 32
	{ "136102-0328.mol0.6",              0x100000, 0xa08d73e1, 6 | BRF_GRA },                      // 33
	{ "136102-0329.moh0.6",              0x100000, 0xeff3d2cd, 6 | BRF_GRA },                      // 34
	{ "136102-0330.mol0.7",              0x100000, 0x7bf6bb8f, 6 | BRF_GRA },                      // 35
	{ "136102-0331.moh0.7",              0x100000, 0xc6a64dad, 6 | BRF_GRA },                      // 36
	{ "136094-0001a.13s",                0x000200, 0xa70ade3f, 7 | BRF_OPT },                      // 37 Growth Renderer Microcode
	{ "136094-0002a.14s",                0x000200, 0xf4768b4d, 7 | BRF_OPT },                      // 38
	{ "136094-0003a.15s",                0x000200, 0x22a76ad4, 7 | BRF_OPT },                      // 39
};

STD_ROM_PICK(primrageo)
STD_ROM_FN(primrageo)

struct BurnDriver BurnDrvPrimrageo = {
	"primrageo", "primrage", NULL, NULL, "1994",
	"Primal Rage (version 2.3, Dec 1994)\0", NULL, "Atari Games", "Atari GT",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_POST90S, GBF_VSFIGHT, 0,
	NULL, primrageoRomInfo, primrageoRomName, NULL, NULL, NULL, NULL, PrimrageoInputInfo, PrimrageoDIPInfo,
	PrimrageInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	336, 240, 4, 3
};


// Primal Rage (version 2.0)

static struct BurnRomInfo primrage20RomDesc[] = {
	{ "136102-0044b.29l",                0x080000, 0x26139575, 1 | BRF_PRG | BRF_ESS },            //  0 68EC020 Code
	{ "136102-0043b.28l",                0x080000, 0x928d2447, 1 | BRF_PRG | BRF_ESS },            //  1
	{ "136102-0042b.27l",                0x080000, 0xcd6062b9, 1 | BRF_PRG | BRF_ESS },            //  2
	{ "136102-0041b.25l",                0x080000, 0x3008f6f0, 1 | BRF_PRG | BRF_ESS },            //  3
	{ "136102-0078a.11a",                0x080000, 0x91df8d8f, 2 | BRF_PRG | BRF_ESS },            //  4 TMS320C31 Boot ROM
	{ "136102-0075",                     0x200000, 0xb685a88e, 3 | BRF_SND },                      //  5 TMS320C31 Sound ROMs
	{ "136102-0077",                     0x200000, 0x3283cea8, 3 | BRF_SND },                      //  6
	{ "136102-0050a.25n",                0x080000, 0x66896e8f, 4 | BRF_GRA },                      //  7 Playfield Tiles
	{ "136102-0051a.27n",                0x080000, 0xfb5b3e7b, 4 | BRF_GRA },                      //  8
	{ "136102-0052a.28n",                0x080000, 0xcbe38670, 4 | BRF_GRA },                      //  9
	{ "136102-0045a.23p",                0x020000, 0xc8b39b1c, 5 | BRF_GRA },                      // 10 Alphanumerics
	{ "136102-0100a.2v",                 0x080000, 0x5299fb2a, 6 | BRF_GRA },                      // 11 RLE Sprites
	{ "136102-0101a.2w",                 0x080000, 0x3e234711, 6 | BRF_GRA },                      // 12
	{ "136102-0332.mol1.0",              0x100000, 0x610cfcb4, 6 | BRF_GRA },                      // 13
	{ "136102-0333.moh1.0",              0x100000, 0x3320448e, 6 | BRF_GRA },                      // 14
	{ "136102-0334.mol1.1",              0x100000, 0xbe3acb6f, 6 | BRF_GRA },                      // 15
	{ "136102-0335.moh1.1",              0x100000, 0xe4f6e87a, 6 | BRF_GRA },                      // 16
	{ "136102-0336.mol1.2",              0x100000, 0xa78a8525, 6 | BRF_GRA },                      // 17
	{ "136102-0337.moh1.2",              0x100000, 0x73fdd050, 6 | BRF_GRA },                      // 18
	{ "136102-0338.mol1.3",              0x100000, 0xfa19cae6, 6 | BRF_GRA },                      // 19
	{ "136102-0339.moh1.3",              0x100000, 0xe0cd1393, 6 | BRF_GRA },                      // 20
	{ "136102-0316.mol0.0",              0x100000, 0x9301c672, 6 | BRF_GRA },                      // 21
	{ "136102-0317.moh0.0",              0x100000, 0x9e3b831a, 6 | BRF_GRA },                      // 22
	{ "136102-0318.mol0.1",              0x100000, 0x8523db5d, 6 | BRF_GRA },                      // 23
	{ "136102-0319.moh0.1",              0x100000, 0x42f22e4b, 6 | BRF_GRA },                      // 24
	{ "136102-0320.mol0.2",              0x100000, 0x21369d13, 6 | BRF_GRA },                      // 25
	{ "136102-0321.moh0.2",              0x100000, 0x3b7d498a, 6 | BRF_GRA },                      // 26
	{ "136102-0322.mol0.3",              0x100000, 0x05e9f407, 6 | BRF_GRA },                      // 27
	{ "136102-0323.moh0.3",              0x100000, 0x603f3bb6, 6 | BRF_GRA },                      // 28
	{ "136102-0324.mol0.4",              0x100000, 0x3c37769f, 6 | BRF_GRA },                      // 29
	{ "136102-0325.moh0.4",              0x100000, 0xf43321e3, 6 | BRF_GRA },                      // 30
	{ "136102-0326.mol0.5",              0x100000, 0x63d4ccea, 6 | BRF_GRA },                      // 31
	{ "136102-0327.moh0.5",              0x100000, 0x9f4806d5, 6 | BRF_GRA },                      // 32
	{ "136102-0328.mol0.6",              0x100000, 0xa08d73e1, 6 | BRF_GRA },                      // 33
	{ "136102-0329.moh0.6",              0x100000, 0xeff3d2cd, 6 | BRF_GRA },                      // 34
	{ "136102-0330.mol0.7",              0x100000, 0x7bf6bb8f, 6 | BRF_GRA },                      // 35
	{ "136102-0331.moh0.7",              0x100000, 0xc6a64dad, 6 | BRF_GRA },                      // 36
	{ "136094-0001a.13s",                0x000200, 0xa70ade3f, 7 | BRF_OPT },                      // 37 Growth Renderer Microcode
	{ "136094-0002a.14s",                0x000200, 0xf4768b4d, 7 | BRF_OPT },                      // 38
	{ "136094-0003a.15s",                0x000200, 0x22a76ad4, 7 | BRF_OPT },                      // 39
};

STD_ROM_PICK(primrage20)
STD_ROM_FN(primrage20)

struct BurnDriver BurnDrvPrimrage20 = {
	"primrage20", "primrage", NULL, NULL, "1994",
	"Primal Rage (version 2.0)\0", NULL, "Atari Games", "Atari GT",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_POST90S, GBF_VSFIGHT, 0,
	NULL, primrage20RomInfo, primrage20RomName, NULL, NULL, NULL, NULL, PrimrageoInputInfo, PrimrageoDIPInfo,
	Primrage20Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	336, 240, 4, 3
};
