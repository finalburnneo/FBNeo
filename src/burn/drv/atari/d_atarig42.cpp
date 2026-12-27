// FinalBurn Neo Atari G42 hardware driver module
// Based on MAME driver by Aaron Giles

// Notes:
//  Road Riot 4WD's cabinet link isn't emulated

#include "tiles_generic.h"
#include "m68000_intf.h"
#include "m6502_intf.h"
#include "watchdog.h"
#include "atariic.h"
#include "atarijsa.h"
#include "atarirle.h"
#include "asic65.h"
#include "burn_pal.h"

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *Drv68KROM;
static UINT8 *DrvDSPROM;
static UINT8 *DrvM6502ROM;
static UINT8 *DrvGfxROM0;
static UINT8 *DrvGfxROM1;
static UINT8 *DrvGfxROM2;
static UINT8 *DrvSndROM;
static UINT8 *DrvEEPROM;
static UINT32 *DrvPalette;
static UINT8 *DrvVidRAM;
static UINT16 *DrvPfRAM;
static UINT16 *DrvAlphaRAM;
static UINT8 *Drv68KRAM;
static UINT16 *DrvPalRAM;

static UINT8 DrvRecalc;

enum { ROADRIOT = 0, DANGEREX, GUARDIAN };
static INT32 game;

static UINT8 vblank;
static UINT8 sound_reset;

static UINT16 pf_scrollx;
static UINT16 pf_scrolly;
static UINT8 pf_color_bank;
static UINT8 pf_tile_bank;

static UINT8 sloop_bank;
static UINT8 sloop_next_bank;
static UINT8 sloop_offset;
static UINT8 sloop_state;

static UINT8 adc_active;
static UINT8 adc_address;
static UINT8 adc_data;
static UINT8 adc_eoc;
static INT32 adc_start;

static INT32 scanline;
static INT32 last_drawn;

static INT32 nCyclesTotal[2];
static INT32 nExtraCycles[2];

static UINT8 DrvJoy1[16];
static UINT8 DrvJoy2[16];
static UINT8 DrvJoy3[16];
static UINT8 DrvDips[1];
static UINT16 DrvInputs[3];
static UINT8 DrvReset;
static INT16 DrvAnalogPort0 = 0;
static INT16 DrvAnalogPort1 = 0;
static UINT8 DrvAnalog[8];

#define MAIN_CLOCK	14318181

#define A(a, b, c, d) { a, b, (UINT8*)(c), d }
static struct BurnInputInfo RoadriotInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 8,	"p1 start"	},
	A("P1 Wheel",		BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Accelerator",	BIT_ANALOG_REL, &DrvAnalogPort1,"p1 fire 1"	),
	{"P1 Left Trigger",	BIT_DIGITAL,	DrvJoy1 + 10,	"p1 fire 2"	},
	{"P1 Right Trigger",	BIT_DIGITAL,	DrvJoy1 + 9,	"p1 fire 3"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy3 + 3,	"service"	},
	{"Tilt",			BIT_DIGITAL,	DrvJoy3 + 2,	"tilt"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};
#undef A

STDINPUTINFO(Roadriot)

// no start buttons, fire starts the game
static struct BurnInputInfo DangerexInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy1 + 15,	"p1 up"		},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy1 + 14,	"p1 down"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy1 + 13,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy1 + 12,	"p1 right"	},
	{"P1 Fire",			BIT_DIGITAL,	DrvJoy1 + 10,	"p1 fire 1"	},
	{"P1 Jump",			BIT_DIGITAL,	DrvJoy1 + 11,	"p1 fire 2"	},
	{"P1 Duck",			BIT_DIGITAL,	DrvJoy1 + 9,	"p1 fire 3"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	{"P2 Up",			BIT_DIGITAL,	DrvJoy2 + 15,	"p2 up"		},
	{"P2 Down",			BIT_DIGITAL,	DrvJoy2 + 14,	"p2 down"	},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy2 + 13,	"p2 left"	},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy2 + 12,	"p2 right"	},
	{"P2 Fire",			BIT_DIGITAL,	DrvJoy2 + 10,	"p2 fire 1"	},
	{"P2 Jump",			BIT_DIGITAL,	DrvJoy2 + 11,	"p2 fire 2"	},
	{"P2 Duck",			BIT_DIGITAL,	DrvJoy2 + 9,	"p2 fire 3"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy3 + 3,	"service"	},
	{"Tilt",			BIT_DIGITAL,	DrvJoy3 + 2,	"tilt"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};

STDINPUTINFO(Dangerex)

// no start buttons, defend starts the game
static struct BurnInputInfo GuardianInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy1 + 15,	"p1 up"		},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy1 + 14,	"p1 down"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy1 + 13,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy1 + 12,	"p1 right"	},
	{"P1 Punch 1",		BIT_DIGITAL,	DrvJoy1 + 10,	"p1 fire 1"	},
	{"P1 Kick 1",		BIT_DIGITAL,	DrvJoy2 + 1,	"p1 fire 2"	},
	{"P1 Defend/Start",	BIT_DIGITAL,	DrvJoy2 + 0,	"p1 fire 3"	},
	{"P1 Punch 2",		BIT_DIGITAL,	DrvJoy1 + 11,	"p1 fire 4"	},
	{"P1 Kick 2",		BIT_DIGITAL,	DrvJoy1 + 9,	"p1 fire 5"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	{"P2 Up",			BIT_DIGITAL,	DrvJoy2 + 15,	"p2 up"		},
	{"P2 Down",			BIT_DIGITAL,	DrvJoy2 + 14,	"p2 down"	},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy2 + 13,	"p2 left"	},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy2 + 12,	"p2 right"	},
	{"P2 Punch 1",		BIT_DIGITAL,	DrvJoy2 + 10,	"p2 fire 1"	},
	{"P2 Kick 1",		BIT_DIGITAL,	DrvJoy2 + 3,	"p2 fire 2"	},
	{"P2 Defend/Start",	BIT_DIGITAL,	DrvJoy2 + 2,	"p2 fire 3"	},
	{"P2 Punch 2",		BIT_DIGITAL,	DrvJoy2 + 11,	"p2 fire 4"	},
	{"P2 Kick 2",		BIT_DIGITAL,	DrvJoy2 + 9,	"p2 fire 5"	},

	{"P3 Up",			BIT_DIGITAL,	DrvJoy1 + 7,	"p3 up"		},
	{"P3 Down",			BIT_DIGITAL,	DrvJoy1 + 6,	"p3 down"	},
	{"P3 Left",			BIT_DIGITAL,	DrvJoy1 + 5,	"p3 left"	},
	{"P3 Right",		BIT_DIGITAL,	DrvJoy1 + 4,	"p3 right"	},
	{"P3 Punch 1",		BIT_DIGITAL,	DrvJoy1 + 2,	"p3 fire 1"	},
	{"P3 Kick 1",		BIT_DIGITAL,	DrvJoy2 + 5,	"p3 fire 2"	},
	{"P3 Defend/Start",	BIT_DIGITAL,	DrvJoy2 + 4,	"p3 fire 3"	},
	{"P3 Punch 2",		BIT_DIGITAL,	DrvJoy1 + 3,	"p3 fire 4"	},
	{"P3 Kick 2",		BIT_DIGITAL,	DrvJoy1 + 1,	"p3 fire 5"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy3 + 3,	"service"	},
	{"Tilt",			BIT_DIGITAL,	DrvJoy3 + 2,	"tilt"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
};

STDINPUTINFO(Guardian)

static struct BurnDIPInfo RoadriotDIPList[]=
{
	DIP_OFFSET(0x0a)
	{0x00, 0xff, 0xff, 0x40, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

STDDIPINFO(Roadriot)

static struct BurnDIPInfo DangerexDIPList[]=
{
	DIP_OFFSET(0x13)
	{0x00, 0xff, 0xff, 0x40, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

STDDIPINFO(Dangerex)

static struct BurnDIPInfo GuardianDIPList[]=
{
	DIP_OFFSET(0x20)
	{0x00, 0xff, 0xff, 0x40, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

STDDIPINFO(Guardian)

static void DrvPartialDraw(INT32 line);

static void set_irq(INT32 line, INT32 state)
{
	SekSetVIRQLine(line, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

// sound

static void sound_run(INT32 target)
{
	const INT32 cycles = target - M6502TotalCycles();

	if (cycles <= 0) return;

	if (sound_reset) {
		M6502Idle(cycles);
	} else {
		M6502Run(cycles);
	}
}

static void sound_sync()
{
	sound_run((INT32)((INT64)SekTotalCycles() * nCyclesTotal[1] / nCyclesTotal[0]));
}

static void sound_irq_callback()
{
	set_irq(5, atarijsa_int_state);
}

static void sound_reset_write(INT32 state)
{
	sound_sync();

	if (state) {
		AtariJSAResetWrite(0);
		atarigen_cpu_to_sound_ready = 0;
		M6502SetIRQLine(0x20, CPU_IRQSTATUS_NONE);
	}

	sound_reset = state;
}

static void set_sloop_bank(INT32 bank)
{
	sloop_bank = bank;

	for (INT32 i = 0x78000; i < 0x80000; i += 0x2000) {
		const INT32 end = (game == GUARDIAN && i == 0x7e000) ? 0x7f3ff : (i + 0x1fff);
		SekMapMemory(Drv68KROM + 0x78000 + sloop_bank * 0x2000, i, end, MAP_ROM);
	}
}

static void roadriot_sloop_tweak(UINT32 address)
{
	switch (address & 0x7fffe)
	{
		case 0x68000:
			sloop_state = 1;
		break;

		case 0x68eee:
			if (sloop_state == 1) sloop_state = 2;
		break;

		case 0x00124:
		case 0x00678:
		case 0x00abc:
		case 0x01024:
			if (sloop_state == 2) {
				switch (address & 0x7fffe) {
					case 0x00124: sloop_next_bank = 0; break;
					case 0x00678: sloop_next_bank = 1; break;
					case 0x00abc: sloop_next_bank = 2; break;
					case 0x01024: sloop_next_bank = 3; break;
				}
				sloop_state = 3;
			}
		break;

		// apply the bank select
		case 0x69158:
		case 0x6a690:
		case 0x6e708:
		case 0x71166:
			if (sloop_state == 3) set_sloop_bank(sloop_next_bank);
			sloop_state = 0;
		break;

		// add to the current bank
		case 0x5edb4:
		case 0x5db0a:
			if (sloop_state == 0) {
				sloop_state = 10;
				sloop_offset = 0;
			}
			sloop_offset += ((address & 0x7fffe) == 0x5edb4) ? 2 : 1;
		break;

		// apply the add
		case 0x5f042:
			if (sloop_state == 10) {
				set_sloop_bank((sloop_bank + sloop_offset) & 3);
				sloop_offset = 0;
				sloop_state = 0;
			}
		break;
	}
}

// 8 accesses in 7f7c0-7f7ff, the upper 2 bits are the bank
static void guardian_sloop_tweak(UINT32 address)
{
	static const UINT8 sequence[8] = { 0x0, 0xe, 0x2, 0xc, 0x4, 0xa, 0x6, 0x8 };

	address &= 0x7fffe;

	if (address < 0x7f7c0) return;

	const INT32 bank = (address - 0x7f7c0) >> 4;
	const INT32 offset = address & 0xe;

	if (bank > 3) {
		sloop_state = 0;
		return;
	}

	if (sloop_state && (offset != sequence[sloop_state] || bank != sloop_next_bank)) {
		sloop_state = 0;
	}

	if (offset != sequence[sloop_state]) return;

	sloop_next_bank = bank;

	if (++sloop_state == 8) {
		sloop_state = 0;
		set_sloop_bank(bank);
	}
}

static void sloop_tweak(UINT32 address)
{
	if (game == ROADRIOT) {
		roadriot_sloop_tweak(address);
	} else {
		guardian_sloop_tweak(address);
	}
}

static UINT16 __fastcall sloop_read_word(UINT32 address)
{
	sloop_tweak(address);

	address &= 0x7fffe;
	if (address >= 0x78000) address = 0x78000 + sloop_bank * 0x2000 + (address & 0x1ffe);

	return BURN_ENDIAN_SWAP_INT16(*((UINT16*)(Drv68KROM + address)));
}

static UINT8 __fastcall sloop_read_byte(UINT32 address)
{
	return sloop_read_word(address & ~1) >> ((~address & 1) * 8);
}

static void __fastcall sloop_write_word(UINT32 address, UINT16)
{
	sloop_tweak(address);
}

static void __fastcall sloop_write_byte(UINT32 address, UINT8)
{
	sloop_tweak(address);
}

static void sloop_init()
{
	// only the pages with the addresses that the sloop looks for need a handler
	if (game == ROADRIOT) {
		static const UINT32 pages[] = {
			0x00000, 0x00400, 0x00800, 0x01000, 0x5d800, 0x5ec00, 0x5f000,
			0x68000, 0x68c00, 0x69000, 0x6a400, 0x6e400, 0x71000
		};

		for (UINT32 i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
			SekMapHandler(1,		pages[i], pages[i] | 0x3ff, MAP_RAM);
		}
	}

	if (game == GUARDIAN) {
		SekMapHandler(1,			0x7f400, 0x7ffff, MAP_RAM);
	}

	SekSetReadByteHandler(1,		sloop_read_byte);
	SekSetReadWordHandler(1,		sloop_read_word);
	SekSetWriteByteHandler(1,		sloop_write_byte);
	SekSetWriteWordHandler(1,		sloop_write_word);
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

static void adc_select(INT32 offset)
{
	adc_update();

	adc_address = offset;
	adc_active = 1;
	adc_start = SekTotalCycles();
}

static UINT8 adc_read(INT32 offset)
{
	if (game != ROADRIOT) return 0xff;

	adc_update();

	const UINT8 ret = adc_data;
	adc_select(offset);

	return ret;
}

// main cpu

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
		asic65_reset_line(~data & 0x4000);
		mo_control_write((data >> 11) & 7);
	}

	if (mask & 0x00ff) {
		// bit 0 and 3 are the coin counters
		sound_reset_write((~data >> 4) & 1);
	}
}

static UINT16 special_read()
{
	UINT16 ret = 0xff37 | (DrvDips[0] & 0x40);

	sound_sync();
	adc_update();

	if (adc_eoc) ret |= 0x08;
	if (atarigen_sound_to_cpu_ready) ret &= ~0x10;
	if (atarigen_cpu_to_sound_ready) ret &= ~0x20;
	if (!vblank) ret |= 0x80;

	return ret;
}

static UINT16 sound_port_read()
{
	UINT16 ret = DrvInputs[2] & 0x0f;

	sound_sync();

	if (~DrvDips[0] & 0x40) ret |= 0x90;
	if (atarigen_sound_to_cpu_ready) ret |= 0x20;
	if (!atarigen_cpu_to_sound_ready) ret |= 0x40;

	return ret;
}

static UINT16 __fastcall atarig42_read_word(UINT32 address)
{
	if ((address & 0xfffff0) == 0xe00020) {
		return (adc_read((address >> 1) & 7) << 8) | 0xff;
	}

	switch (address & ~1)
	{
		case 0xe00000:
		return DrvInputs[0];

		case 0xe00002:
		return DrvInputs[1];

		case 0xe00010:
		return special_read();

		case 0xe00012:
		return sound_port_read();

		case 0xe00030:
			sound_sync();
		return AtariJSARead();

		case 0xf40000:
		return asic65_io_r();

		case 0xf60000:
		return asic65_read();

		case 0xfe83fc: // dangerex, nothing there
		return 0xffff;
	}

	bprintf(0, _T("RW: %6.6x\n"), address);

	return 0xffff;
}

static UINT8 __fastcall atarig42_read_byte(UINT32 address)
{
	// don't start a conversion or clear the sound latch from the unconnected byte
	if ((address & 0xfffff1) == 0xe00021 || address == 0xe00030) return 0xff;

	return atarig42_read_word(address & ~1) >> ((~address & 1) * 8);
}

static void atarig42_write(UINT32 address, UINT16 data, UINT16 mask)
{
	if ((address & 0xfffff0) == 0xe00020) {
		if (mask & 0xff00) adc_select((address >> 1) & 7);
		return;
	}

	switch (address & ~1)
	{
		case 0xe00040:
			if (mask & 0x00ff) {
				sound_sync();
				AtariJSAWrite(data & 0xff);
			}
		return;

		case 0xe00050:
			latch_write(data, mask);
		return;

		case 0xe00060:
			AtariEEPROMUnlockWrite();
		return;

		case 0xe03000:
			set_irq(4, 0);
		return;

		case 0xe03800:
			BurnWatchdogWrite();
		return;

		case 0xf80000:
		case 0xf80002:
			asic65_data_w((address >> 1) & 1, data);
		return;

		case 0xe00800: // roadriot, cabinet link
		case 0xec0000:
		case 0xfe83fc: // dangerex, nothing there
		case 0xfe83fe:
		return;
	}

	bprintf(0, _T("WW: %6.6x, %4.4x (%4.4x)\n"), address, data, mask);
}

// the 68000 puts the byte on both halves of the bus
static void __fastcall atarig42_write_word(UINT32 address, UINT16 data)
{
	atarig42_write(address, data, 0xffff);
}

static void __fastcall atarig42_write_byte(UINT32 address, UINT8 data)
{
	atarig42_write(address & ~1, data | (data << 8), 0xff << ((~address & 1) * 8));
}

// video ram ff7000 - ff73ff, has the sprite command register

static void mo_command_write(UINT32 address, UINT16 data)
{
	if ((address & 0xfffe) == 0x7000) {
		atarirle_command_w(0, (data == 0) ? ATARIRLE_COMMAND_CHECKSUM : ATARIRLE_COMMAND_DRAW);
	}
}

static void __fastcall mo_command_write_word(UINT32 address, UINT16 data)
{
	*((UINT16*)(DrvVidRAM + (address & 0xfffe))) = BURN_ENDIAN_SWAP_INT16(data);
	mo_command_write(address, data);
}

static void __fastcall mo_command_write_byte(UINT32 address, UINT8 data)
{
	DrvVidRAM[(address & 0xffff) ^ 1] = data;
	mo_command_write(address, data);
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

	AtariJSAReset();
	AtariEEPROMReset();
	asic65Reset();
	BurnWatchdogReset();

	SekOpen(0);
	if (game != DANGEREX) set_sloop_bank(0);
	SekReset();
	for (INT32 i = 1; i < 8; i++) set_irq(i, 0);
	SekClose();

	atarirle_control_w(0, 0, 0);
	atarirle_command_w(0, ATARIRLE_COMMAND_NOP);
	atarirle_eof();
	BurnBitmapFill(1, 0);
	BurnBitmapFill(2, 0);

	vblank = 0;
	sound_reset = 0;

	pf_scrollx = 0;
	pf_scrolly = 0;
	pf_color_bank = 0;
	pf_tile_bank = 0;

	sloop_next_bank = 0;
	sloop_offset = 0;
	sloop_state = 0;

	adc_active = 0;
	adc_address = 0;
	adc_data = 0;
	adc_eoc = 1;
	adc_start = 0;

	scanline = 0;
	last_drawn = 0;
	nExtraCycles[0] = nExtraCycles[1] = 0;

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	Drv68KROM		= Next; Next += 0x0080400;
	DrvDSPROM		= Next; Next += 0x0002000;
	DrvM6502ROM		= Next; Next += 0x0010000;
	DrvGfxROM0		= Next; Next += 0x0200000;
	DrvGfxROM1		= Next; Next += 0x0040000;
	DrvGfxROM2		= Next; Next += 0x0800000;
	DrvSndROM		= Next; Next += 0x0080000;
	DrvEEPROM		= Next; Next += 0x0000800;

	DrvPalette		= (UINT32*)Next; Next += 0x0800 * sizeof(UINT32);

	AllRam			= Next;

	Drv68KRAM		= Next; Next += 0x0001000;
	DrvPalRAM		= (UINT16*)Next; Next += 0x0001000;
	DrvVidRAM		= Next; Next += 0x0010000;

	DrvPfRAM		= (UINT16*)(DrvVidRAM + 0x2000);
	DrvAlphaRAM		= (UINT16*)(DrvVidRAM + 0x6000);

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 DrvGfxDecode(INT32 len)
{
	const INT32 frac = len / 3;

	INT32 XOffs0[8] = { frac*8+0, frac*8+4, 0, 4, frac*8+8, frac*8+12, 8, 12 };
	INT32 XOffs1[8] = { 3, 2, 1, 0, 11, 10, 9, 8 };
	INT32 XOffs2[8] = { STEP8(0,4) };
	INT32 YOffs0[8] = { STEP8(0,16) };
	INT32 YOffs2[8] = { STEP8(0,32) };
	INT32 Plane0[4] = { STEP4(0,1) };
	INT32 Plane1[2] = { frac*2*8+0, frac*2*8+4 };

	UINT8 *tmp0 = (UINT8*)BurnMalloc(len);
	UINT8 *tmp1 = (UINT8*)BurnMalloc(frac * 4);

	if (tmp0 == NULL || tmp1 == NULL) {
		BurnFree(tmp0);
		BurnFree(tmp1);
		return 1;
	}

	memcpy(tmp0, DrvGfxROM0, len);

	// planes 0-3 and 4-5 have a different layout
	GfxDecode(frac / 0x10, 4, 8, 8, Plane0, XOffs0, YOffs0, 0x080, tmp0, DrvGfxROM0);
	GfxDecode(frac / 0x10, 2, 8, 8, Plane1, XOffs1, YOffs0, 0x080, tmp0, tmp1);

	for (INT32 i = 0; i < frac * 4; i++) {
		DrvGfxROM0[i] |= tmp1[i] << 4;
	}

	memcpy(tmp0, DrvGfxROM1, 0x20000);

	GfxDecode(0x1000, 4, 8, 8, Plane0, XOffs2, YOffs2, 0x100, tmp0, DrvGfxROM1);

	BurnFree(tmp0);
	BurnFree(tmp1);

	return 0;
}

static INT32 DrvLoadRoms(INT32 pf_count, INT32 pf_size, INT32 mo_count, INT32 mo_size, INT32 snd_count, INT32 snd_size)
{
	INT32 k = 0;

	for (INT32 i = 0; i < 4; i++) {
		if (BurnLoadRom(Drv68KROM + (i / 2) * 0x40000 + (~i & 1), k++, 2)) return 1;
	}

	if (game == ROADRIOT) {
		if (BurnLoadRom(DrvDSPROM, k++, 1)) return 1;
	}

	if (BurnLoadRom(DrvM6502ROM, k++, 1)) return 1;

	for (INT32 i = 0; i < pf_count; i++) {
		if (BurnLoadRom(DrvGfxROM0 + i * pf_size, k++, 1)) return 1;
	}

	if (BurnLoadRom(DrvGfxROM1, k++, 1)) return 1;

	for (INT32 i = 0; i < mo_count; i++) {
		if (BurnLoadRom(DrvGfxROM2 + (i / 2) * mo_size * 2 + (~i & 1), k++, 2)) return 1;
	}

	for (INT32 i = 0; i < snd_count; i++) {
		if (BurnLoadRom(DrvSndROM + i * snd_size, k++, 1)) return 1;
	}

	if (BurnLoadRom(DrvEEPROM, k++, 1)) return 1;

	return DrvGfxDecode(pf_count * pf_size);
}

// The wheel and the pedal aren't calibrated in the default eeprom, the wheel barely works until
// the "switch test" was used. These are the settings that it saves for a range of 00-ff.
static void roadriot_calibrate()
{
	static const UINT8 data[7][2] = {
		{ 0x00, 0x37 }, { 0x02, 0x77 }, { 0x04, 0x0d },	// checksums
		{ 0x21, 0xfe }, { 0x22, 0x01 },					// wheel max, min
		{ 0x23, 0xfe }, { 0x24, 0x01 }					// pedal
	};

	for (INT32 i = 0; i < 7; i++) {
		DrvEEPROM[0x00 + data[i][0]] = data[i][1];
		DrvEEPROM[0x2a + data[i][0]] = data[i][1]; // backup
	}
}

static INT32 DrvInit(INT32 select)
{
	static struct atarirle_desc modesc =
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
		{{ 0 }}						// mask for the VRAM target
	};

	game = select;

	modesc.palettebase = (game == ROADRIOT) ? 0x200 : 0x400;
	modesc.maxcolors = modesc.palettebase;
	modesc.colormask.data[1] = (game == ROADRIOT) ? 0x01f0 : 0x03f0;

	BurnSetRefreshRate(59.92);

	BurnAllocMemIndex();

	INT32 pf_len = 0xc0000;
	INT32 mo_len = 0;

	switch (game)
	{
		case ROADRIOT:
			mo_len = 0x200000;
			if (DrvLoadRoms(6, 0x20000, 16, 0x20000, 4, 0x20000)) return 1;
			roadriot_calibrate();
		break;

		case DANGEREX:
			mo_len = 0x800000;
			if (DrvLoadRoms(6, 0x20000, 16, 0x80000, 4, 0x20000)) return 1;
		break;

		case GUARDIAN:
			pf_len = 0x180000;
			mo_len = 0x600000;
			if (DrvLoadRoms(3, 0x80000, 12, 0x80000, 1, 0x80000)) return 1;
			// the protection jumps to this address, rts
			*((UINT16*)(Drv68KROM + 0x80000)) = BURN_ENDIAN_SWAP_INT16(0x4e75);
		break;
	}

	SekInit(0, 0x68000);
	SekOpen(0);
	SekMapMemory(Drv68KROM,				0x000000, 0x0803ff, MAP_ROM);
	SekMapMemory(Drv68KRAM,				0xe80000, 0xe80fff, MAP_RAM);
	SekMapMemory((UINT8*)DrvPalRAM,		0xfc0000, 0xfc0fff, MAP_RAM);
	SekMapMemory(DrvVidRAM,				0xff0000, 0xffffff, MAP_RAM);

	SekSetReadByteHandler(0,			atarig42_read_byte);
	SekSetReadWordHandler(0,			atarig42_read_word);
	SekSetWriteByteHandler(0,			atarig42_write_byte);
	SekSetWriteWordHandler(0,			atarig42_write_word);

	if (game != DANGEREX) sloop_init(); // 1

	SekMapHandler(2,					0xff7000, 0xff73ff, MAP_WRITE);
	SekSetWriteByteHandler(2,			mo_command_write_byte);
	SekSetWriteWordHandler(2,			mo_command_write_word);

	AtariEEPROMInit(0x1000);
	AtariEEPROMInstallMap(3,			0xfa0000, 0xfa0fff);
	AtariEEPROMLoad(DrvEEPROM);
	SekClose();

	asic65Init((game == ROADRIOT) ? ASIC65_ROMBASED : ASIC65_GUARDIANS, DrvDSPROM, MAIN_CLOCK);

	BurnWatchdogInit(DrvDoReset, 180);

	AtariJSAInit(DrvM6502ROM, &sound_irq_callback, DrvSndROM, NULL);

	GenericTilesInit();
	GenericTilemapInit(0, pf_map_scan, pf_map_callback, 8, 8, 128, 64);
	GenericTilemapInit(1, TILEMAP_SCAN_ROWS, alpha_map_callback, 8, 8, 64, 32);
	// the pixels are 6bpp, but the colors are only 32 pens apart
	GenericTilemapSetGfx(0, DrvGfxROM0, 5, 8, 8, pf_len / 3 * 4, (game == ROADRIOT) ? 0x400 : 0, 0x1f);
	GenericTilemapSetGfx(1, DrvGfxROM1, 4, 8, 8, 0x040000, 0, 0x0f);
	GenericTilemapSetTransparent(1, 0);

	atarirle_0_spriteram = (UINT16*)DrvVidRAM;
	atarirle_init(0, &modesc, DrvGfxROM2, mo_len);

	DrvDoReset(1);

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	SekExit();
	AtariJSAExit();
	AtariEEPROMExit();
	asic65Exit();
	atarirle_exit();
	BurnWatchdogExit();

	BurnFreeMemIndex();

	return 0;
}

static void DrvPaletteUpdate()
{
	for (INT32 i = 0; i < 0x800; i++)
	{
		const UINT16 data = BURN_ENDIAN_SWAP_INT16(DrvPalRAM[i]);
		const INT32 n = data >> 15;

		DrvPalette[i] = BurnHighCol(pal6bit(((data >> 9) & 0x3e) | n), pal6bit(((data >> 4) & 0x3e) | n), pal6bit(((data << 1) & 0x3e) | n), 0);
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

	GenericTilesSetClip(0, nScreenWidth, start, end);
	GenericTilemapSetScrollX(0, pf_scrollx);
	GenericTilemapSetScrollY(0, pf_scrolly);

	if (nBurnLayer & 1) {
		GenericTilemapDraw(0, pTransDraw, TMAP_FORCEOPAQUE);
	} else {
		memset(pTransDraw + start * nScreenWidth, 0, (end - start) * nScreenWidth * sizeof(UINT16));
	}

	if (nSpriteEnable & 1)
	{
		const UINT16 *mo = atarirle_get_vram(0, 0) + start * nScreenWidth;
		UINT16 *dst = pTransDraw + start * nScreenWidth;
		const INT32 pfpri = (pf_color_bank >> 2) & 7;

		for (INT32 i = 0; i < (end - start) * nScreenWidth; i++) {
			if (mo[i] && (mo[i] >> ATARIRLE_PRIORITY_SHIFT) >= pfpri) {
				dst[i] = mo[i] & 0x7ff;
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
			const INT32 bank = word & 7;

			if (scroll != pf_scrolly || bank != pf_tile_bank) {
				if (line + i > 0) DrvPartialDraw(line + i - 1);
				pf_scrolly = scroll;
				pf_tile_bank = bank;
			}
		}
	}
}

// the picture was already drawn in DrvPartialDraw()
static INT32 DrvDraw()
{
	DrvPaletteUpdate();
	DrvRecalc = 0;

	BurnTransferCopy(DrvPalette);

	return 0;
}

static INT32 DrvFrame()
{
	BurnWatchdogUpdate();

	if (DrvReset) {
		DrvDoReset(1);
	}

	{
		DrvInputs[0] = 0xffff;
		DrvInputs[1] = 0xffff;
		DrvInputs[2] = 0x0000;

		for (INT32 i = 0; i < 16; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
			DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
		}

		atarijsa_input_port = DrvInputs[2];
		atarijsa_test_mask = 0x40;
		atarijsa_test_port = DrvDips[0] & atarijsa_test_mask;

		if (game == ROADRIOT) {
			memset(DrvAnalog, 0xff, sizeof(DrvAnalog));
			DrvAnalog[0] = ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x00, 0xff);
			DrvAnalog[1] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
		}
	}

	const INT32 nInterleave = 262;
	INT32 nSoundBufferPos = 0;
	nCyclesTotal[0] = (INT32)((INT64)MAIN_CLOCK * 100 / nBurnFPS);
	nCyclesTotal[1] = (INT32)((INT64)JSA_CLOCK * 100 / nBurnFPS);

	SekOpen(0);
	M6502Open(0);

	SekNewFrame();
	M6502NewFrame();
	asic65NewFrame();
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

			if (pBurnDraw) {
				BurnDrvRedraw();
			}
		}

		if ((i & 7) == 0) scanline_update(i);

		SekRun((INT32)((INT64)nCyclesTotal[0] * (i + 1) / nInterleave) - SekTotalCycles());
		sound_run((INT32)((INT64)nCyclesTotal[1] * (i + 1) / nInterleave));

		AtariJSAInterruptUpdate(nInterleave);

		if (pBurnSoundOut && (i & 1)) {
			const INT32 nSegment = nBurnSoundLen * (i + 1) / nInterleave - nSoundBufferPos;
			AtariJSAUpdate(pBurnSoundOut + (nSoundBufferPos << 1), nSegment);
			nSoundBufferPos += nSegment;
		}
	}

	asic65EndFrame(nCyclesTotal[0]);

	nExtraCycles[0] = SekTotalCycles() - nCyclesTotal[0];
	nExtraCycles[1] = M6502TotalCycles() - nCyclesTotal[1];
	adc_start -= nCyclesTotal[0];

	M6502Close();
	SekClose();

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

	if (nAction & ACB_DRIVER_DATA) {
		SekScan(nAction);
		asic65Scan(nAction, pnMin);
		atarirle_scan(nAction, pnMin);
		BurnWatchdogScan(nAction);

		// the sprites aren't rendered every frame
		ScanVar(BurnBitmapGetBitmap(1), nScreenWidth * nScreenHeight * sizeof(UINT16), "Sprite Bitmap 0");
		ScanVar(BurnBitmapGetBitmap(2), nScreenWidth * nScreenHeight * sizeof(UINT16), "Sprite Bitmap 1");

		SCAN_VAR(sound_reset);
		SCAN_VAR(pf_scrollx);
		SCAN_VAR(pf_scrolly);
		SCAN_VAR(pf_color_bank);
		SCAN_VAR(pf_tile_bank);
		SCAN_VAR(sloop_bank);
		SCAN_VAR(sloop_next_bank);
		SCAN_VAR(sloop_offset);
		SCAN_VAR(sloop_state);
		SCAN_VAR(adc_active);
		SCAN_VAR(adc_address);
		SCAN_VAR(adc_data);
		SCAN_VAR(adc_eoc);
		SCAN_VAR(adc_start);
		SCAN_VAR(nExtraCycles);
	}

	AtariJSAScan(nAction, pnMin);
	AtariEEPROMScan(nAction, pnMin);

	if ((nAction & ACB_WRITE) && (nAction & ACB_DRIVER_DATA) && game != DANGEREX) {
		SekOpen(0);
		set_sloop_bank(sloop_bank);
		SekClose();
	}

	return 0;
}

static INT32 RoadriotInit()
{
	return DrvInit(ROADRIOT);
}

static INT32 DangerexInit()
{
	return DrvInit(DANGEREX);
}

static INT32 GuardianInit()
{
	return DrvInit(GUARDIAN);
}


// Road Riot 4WD (04 Dec 1991, conversion kit)

static struct BurnRomInfo roadriotRomDesc[] = {
	{ "136089-3214.8d",       0x020000, 0x6b4dc220,  1 | BRF_PRG | BRF_ESS },    //  0 68000 Code
	{ "136089-3213.8c",       0x020000, 0x2f182b74,  1 | BRF_PRG | BRF_ESS },    //  1
	{ "136089-2016.9d",       0x020000, 0x6191653c,  1 | BRF_PRG | BRF_ESS },    //  2
	{ "136089-2015.9c",       0x020000, 0x0d34419a,  1 | BRF_PRG | BRF_ESS },    //  3
	{ "136089-1012.3f",       0x000a80, 0x7c5498e7,  2 | BRF_PRG | BRF_ESS },    //  4 ASIC65 TMS320C15 Code
	{ "136089-1047.12c",      0x010000, 0x849dd26c,  3 | BRF_PRG | BRF_ESS },    //  5 M6502 Code
	{ "136089-1041.22d",      0x020000, 0xb7451f92,  4 | BRF_GRA },              //  6 Playfield Tiles
	{ "136089-1038.22c",      0x020000, 0x90f3c6ee,  4 | BRF_GRA },              //  7
	{ "136089-1037.2021d",    0x020000, 0xd40de62b,  4 | BRF_GRA },              //  8
	{ "136089-1039.2021c",    0x020000, 0xa7e836b1,  4 | BRF_GRA },              //  9
	{ "136089-1040.20d",      0x020000, 0xa81ae93f,  4 | BRF_GRA },              // 10
	{ "136089-1042.20c",      0x020000, 0xb8a6d15a,  4 | BRF_GRA },              // 11
	{ "136089-1046.22j",      0x020000, 0x0005bab0,  5 | BRF_GRA },              // 12 Alphanumerics
	{ "136089-1018.2s",       0x020000, 0x19590a94,  6 | BRF_GRA },              // 13 RLE Sprites
	{ "136089-1017.2p",       0x020000, 0xc2bf3f69,  6 | BRF_GRA },              // 14
	{ "136089-1020.3s",       0x020000, 0xbab110e4,  6 | BRF_GRA },              // 15
	{ "136089-1019.3p",       0x020000, 0x791ad2c5,  6 | BRF_GRA },              // 16
	{ "136089-1022.4s",       0x020000, 0x79cba484,  6 | BRF_GRA },              // 17
	{ "136089-1021.4p",       0x020000, 0x86a2e257,  6 | BRF_GRA },              // 18
	{ "136089-1024.5s",       0x020000, 0x67d28478,  6 | BRF_GRA },              // 19
	{ "136089-1023.5p",       0x020000, 0x74638838,  6 | BRF_GRA },              // 20
	{ "136089-1026.6s",       0x020000, 0x24933c37,  6 | BRF_GRA },              // 21
	{ "136089-1025.6p",       0x020000, 0x054a163b,  6 | BRF_GRA },              // 22
	{ "136089-1028.7s",       0x020000, 0x31ff090a,  6 | BRF_GRA },              // 23
	{ "136089-1027.7p",       0x020000, 0xbbe5b69b,  6 | BRF_GRA },              // 24
	{ "136089-1030.8s",       0x020000, 0x6c89d2c5,  6 | BRF_GRA },              // 25
	{ "136089-1029.8p",       0x020000, 0x40d9bde5,  6 | BRF_GRA },              // 26
	{ "136089-1032.9s",       0x020000, 0xeca3c595,  6 | BRF_GRA },              // 27
	{ "136089-1031.9p",       0x020000, 0x88acdb53,  6 | BRF_GRA },              // 28
	{ "136089-1048.19e",      0x020000, 0x2db638a7,  7 | BRF_SND },              // 29 OKI6295 Samples
	{ "136089-1049.17e",      0x020000, 0xe1dd7f9e,  7 | BRF_SND },              // 30
	{ "136089-1050.15e",      0x020000, 0x64d410bb,  7 | BRF_SND },              // 31
	{ "136089-1051.12e",      0x020000, 0xbffd01c8,  7 | BRF_SND },              // 32
	{ "roadriot-eeprom.5c",   0x000800, 0x8d9b957d,  8 | BRF_PRG | BRF_ESS },    // 33 Default EEPROM Data
	{ "136089-1001.20p",      0x000200, 0x5836cb5a,  9 | BRF_OPT },              // 34 Growth Renderer Microcode
	{ "136089-1002.22p",      0x000200, 0x44288753,  9 | BRF_OPT },              // 35
	{ "136089-1003.21p",      0x000200, 0x1f571706,  9 | BRF_OPT },              // 36
	{ "136087-1025.4e",       0x010000, 0x4c645933, 10 | BRF_PRG | BRF_OPT },    // 37 ADSP-2105 Link Code (not emulated)
};

STD_ROM_PICK(roadriot)
STD_ROM_FN(roadriot)

struct BurnDriver BurnDrvRoadriot = {
	"roadriot", NULL, NULL, NULL, "1991",
	"Road Riot 4WD (04 Dec 1991, conversion kit)\0", NULL, "Atari Games", "Atari G42",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, roadriotRomInfo, roadriotRomName, NULL, NULL, NULL, NULL, RoadriotInputInfo, RoadriotDIPInfo,
	RoadriotInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Road Riot 4WD (13 Nov 1991, conversion kit)

static struct BurnRomInfo roadriotaRomDesc[] = {
	{ "136089-3114.8d",       0x020000, 0xa2bd949c,  1 | BRF_PRG | BRF_ESS },    //  0 68000 Code
	{ "136089-3113.8c",       0x020000, 0x68c45cb1,  1 | BRF_PRG | BRF_ESS },    //  1
	{ "136089-2016.9d",       0x020000, 0x6191653c,  1 | BRF_PRG | BRF_ESS },    //  2
	{ "136089-2015.9c",       0x020000, 0x0d34419a,  1 | BRF_PRG | BRF_ESS },    //  3
	{ "136089-1012.3f",       0x000a80, 0x7c5498e7,  2 | BRF_PRG | BRF_ESS },    //  4 ASIC65 TMS320C15 Code
	{ "136089-1047.12c",      0x010000, 0x849dd26c,  3 | BRF_PRG | BRF_ESS },    //  5 M6502 Code
	{ "136089-1041.22d",      0x020000, 0xb7451f92,  4 | BRF_GRA },              //  6 Playfield Tiles
	{ "136089-1038.22c",      0x020000, 0x90f3c6ee,  4 | BRF_GRA },              //  7
	{ "136089-1037.2021d",    0x020000, 0xd40de62b,  4 | BRF_GRA },              //  8
	{ "136089-1039.2021c",    0x020000, 0xa7e836b1,  4 | BRF_GRA },              //  9
	{ "136089-1040.20d",      0x020000, 0xa81ae93f,  4 | BRF_GRA },              // 10
	{ "136089-1042.20c",      0x020000, 0xb8a6d15a,  4 | BRF_GRA },              // 11
	{ "136089-1046.22j",      0x020000, 0x0005bab0,  5 | BRF_GRA },              // 12 Alphanumerics
	{ "136089-1018.2s",       0x020000, 0x19590a94,  6 | BRF_GRA },              // 13 RLE Sprites
	{ "136089-1017.2p",       0x020000, 0xc2bf3f69,  6 | BRF_GRA },              // 14
	{ "136089-1020.3s",       0x020000, 0xbab110e4,  6 | BRF_GRA },              // 15
	{ "136089-1019.3p",       0x020000, 0x791ad2c5,  6 | BRF_GRA },              // 16
	{ "136089-1022.4s",       0x020000, 0x79cba484,  6 | BRF_GRA },              // 17
	{ "136089-1021.4p",       0x020000, 0x86a2e257,  6 | BRF_GRA },              // 18
	{ "136089-1024.5s",       0x020000, 0x67d28478,  6 | BRF_GRA },              // 19
	{ "136089-1023.5p",       0x020000, 0x74638838,  6 | BRF_GRA },              // 20
	{ "136089-1026.6s",       0x020000, 0x24933c37,  6 | BRF_GRA },              // 21
	{ "136089-1025.6p",       0x020000, 0x054a163b,  6 | BRF_GRA },              // 22
	{ "136089-1028.7s",       0x020000, 0x31ff090a,  6 | BRF_GRA },              // 23
	{ "136089-1027.7p",       0x020000, 0xbbe5b69b,  6 | BRF_GRA },              // 24
	{ "136089-1030.8s",       0x020000, 0x6c89d2c5,  6 | BRF_GRA },              // 25
	{ "136089-1029.8p",       0x020000, 0x40d9bde5,  6 | BRF_GRA },              // 26
	{ "136089-1032.9s",       0x020000, 0xeca3c595,  6 | BRF_GRA },              // 27
	{ "136089-1031.9p",       0x020000, 0x88acdb53,  6 | BRF_GRA },              // 28
	{ "136089-1048.19e",      0x020000, 0x2db638a7,  7 | BRF_SND },              // 29 OKI6295 Samples
	{ "136089-1049.17e",      0x020000, 0xe1dd7f9e,  7 | BRF_SND },              // 30
	{ "136089-1050.15e",      0x020000, 0x64d410bb,  7 | BRF_SND },              // 31
	{ "136089-1051.12e",      0x020000, 0xbffd01c8,  7 | BRF_SND },              // 32
	{ "roadriot-eeprom.5c",   0x000800, 0x8d9b957d,  8 | BRF_PRG | BRF_ESS },    // 33 Default EEPROM Data
	{ "136089-1001.20p",      0x000200, 0x5836cb5a,  9 | BRF_OPT },              // 34 Growth Renderer Microcode
	{ "136089-1002.22p",      0x000200, 0x44288753,  9 | BRF_OPT },              // 35
	{ "136089-1003.21p",      0x000200, 0x1f571706,  9 | BRF_OPT },              // 36
	{ "136087-1025.4e",       0x010000, 0x4c645933, 10 | BRF_PRG | BRF_OPT },    // 37 ADSP-2105 Link Code (not emulated)
};

STD_ROM_PICK(roadriota)
STD_ROM_FN(roadriota)

struct BurnDriver BurnDrvRoadriota = {
	"roadriota", "roadriot", NULL, NULL, "1991",
	"Road Riot 4WD (13 Nov 1991, conversion kit)\0", NULL, "Atari Games", "Atari G42",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, roadriotaRomInfo, roadriotaRomName, NULL, NULL, NULL, NULL, RoadriotInputInfo, RoadriotDIPInfo,
	RoadriotInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Road Riot 4WD (04 Jun 1991, dedicated twin)

static struct BurnRomInfo roadriotbRomDesc[] = {
	{ "136089-2014.8d",       0x020000, 0xbf8aaafc,  1 | BRF_PRG | BRF_ESS },    //  0 68000 Code
	{ "136089-2013.8c",       0x020000, 0x5dd2dd70,  1 | BRF_PRG | BRF_ESS },    //  1
	{ "136089-2016.9d",       0x020000, 0x6191653c,  1 | BRF_PRG | BRF_ESS },    //  2
	{ "136089-2015.9c",       0x020000, 0x0d34419a,  1 | BRF_PRG | BRF_ESS },    //  3
	{ "136089-1012.3f",       0x000a80, 0x7c5498e7,  2 | BRF_PRG | BRF_ESS },    //  4 ASIC65 TMS320C15 Code
	{ "136089-1047.12c",      0x010000, 0x849dd26c,  3 | BRF_PRG | BRF_ESS },    //  5 M6502 Code
	{ "136089-1041.22d",      0x020000, 0xb7451f92,  4 | BRF_GRA },              //  6 Playfield Tiles
	{ "136089-1038.22c",      0x020000, 0x90f3c6ee,  4 | BRF_GRA },              //  7
	{ "136089-1037.2021d",    0x020000, 0xd40de62b,  4 | BRF_GRA },              //  8
	{ "136089-1039.2021c",    0x020000, 0xa7e836b1,  4 | BRF_GRA },              //  9
	{ "136089-1040.20d",      0x020000, 0xa81ae93f,  4 | BRF_GRA },              // 10
	{ "136089-1042.20c",      0x020000, 0xb8a6d15a,  4 | BRF_GRA },              // 11
	{ "136089-1046.22j",      0x020000, 0x0005bab0,  5 | BRF_GRA },              // 12 Alphanumerics
	{ "136089-1018.2s",       0x020000, 0x19590a94,  6 | BRF_GRA },              // 13 RLE Sprites
	{ "136089-1017.2p",       0x020000, 0xc2bf3f69,  6 | BRF_GRA },              // 14
	{ "136089-1020.3s",       0x020000, 0xbab110e4,  6 | BRF_GRA },              // 15
	{ "136089-1019.3p",       0x020000, 0x791ad2c5,  6 | BRF_GRA },              // 16
	{ "136089-1022.4s",       0x020000, 0x79cba484,  6 | BRF_GRA },              // 17
	{ "136089-1021.4p",       0x020000, 0x86a2e257,  6 | BRF_GRA },              // 18
	{ "136089-1024.5s",       0x020000, 0x67d28478,  6 | BRF_GRA },              // 19
	{ "136089-1023.5p",       0x020000, 0x74638838,  6 | BRF_GRA },              // 20
	{ "136089-1026.6s",       0x020000, 0x24933c37,  6 | BRF_GRA },              // 21
	{ "136089-1025.6p",       0x020000, 0x054a163b,  6 | BRF_GRA },              // 22
	{ "136089-1028.7s",       0x020000, 0x31ff090a,  6 | BRF_GRA },              // 23
	{ "136089-1027.7p",       0x020000, 0xbbe5b69b,  6 | BRF_GRA },              // 24
	{ "136089-1030.8s",       0x020000, 0x6c89d2c5,  6 | BRF_GRA },              // 25
	{ "136089-1029.8p",       0x020000, 0x40d9bde5,  6 | BRF_GRA },              // 26
	{ "136089-1032.9s",       0x020000, 0xeca3c595,  6 | BRF_GRA },              // 27
	{ "136089-1031.9p",       0x020000, 0x88acdb53,  6 | BRF_GRA },              // 28
	{ "136089-1048.19e",      0x020000, 0x2db638a7,  7 | BRF_SND },              // 29 OKI6295 Samples
	{ "136089-1049.17e",      0x020000, 0xe1dd7f9e,  7 | BRF_SND },              // 30
	{ "136089-1050.15e",      0x020000, 0x64d410bb,  7 | BRF_SND },              // 31
	{ "136089-1051.12e",      0x020000, 0xbffd01c8,  7 | BRF_SND },              // 32
	{ "roadriot-eeprom.5c",   0x000800, 0x8d9b957d,  8 | BRF_PRG | BRF_ESS },    // 33 Default EEPROM Data
	{ "136089-1001.20p",      0x000200, 0x5836cb5a,  9 | BRF_OPT },              // 34 Growth Renderer Microcode
	{ "136089-1002.22p",      0x000200, 0x44288753,  9 | BRF_OPT },              // 35
	{ "136089-1003.21p",      0x000200, 0x1f571706,  9 | BRF_OPT },              // 36
};

STD_ROM_PICK(roadriotb)
STD_ROM_FN(roadriotb)

struct BurnDriver BurnDrvRoadriotb = {
	"roadriotb", "roadriot", NULL, NULL, "1991",
	"Road Riot 4WD (04 Jun 1991, dedicated twin)\0", NULL, "Atari Games", "Atari G42",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, roadriotbRomInfo, roadriotbRomName, NULL, NULL, NULL, NULL, RoadriotInputInfo, RoadriotDIPInfo,
	RoadriotInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Danger Express (prototype)

static struct BurnRomInfo dangerexRomDesc[] = {
	{ "dx8d-0h.8d",           0x020000, 0x4957b65d,  1 | BRF_PRG | BRF_ESS },    //  0 68000 Code
	{ "dx8c-0l.8c",           0x020000, 0xaedcb497,  1 | BRF_PRG | BRF_ESS },    //  1
	{ "dx9d-1h.9d",           0x020000, 0x2eb943e2,  1 | BRF_PRG | BRF_ESS },    //  2
	{ "dx9c-1l.9c",           0x020000, 0x79de4c91,  1 | BRF_PRG | BRF_ESS },    //  3
	{ "dx12c-5.12c",          0x010000, 0xd72621f7,  3 | BRF_PRG | BRF_ESS },    //  4 M6502 Code
	{ "dxc117-22d.22d",       0x020000, 0x5532995a,  4 | BRF_GRA },              //  5 Playfield Tiles
	{ "dx82-22c.22c",         0x020000, 0x9548599b,  4 | BRF_GRA },              //  6
	{ "dxc116-20-21d.21d",    0x020000, 0xebbf0fd8,  4 | BRF_GRA },              //  7
	{ "dxc81-22-21c.21c",     0x020000, 0x24cb1d34,  4 | BRF_GRA },              //  8
	{ "dxc115-20d.20d",       0x020000, 0x2819ce54,  4 | BRF_GRA },              //  9
	{ "dxc80-20c.20c",        0x020000, 0xa8ffe459,  4 | BRF_GRA },              // 10
	{ "dxc187-22j.22j",       0x020000, 0x7231ecc2,  5 | BRF_GRA },              // 11 Alphanumerics
	{ "dx2s-0h.2s",           0x080000, 0x89902ce2,  6 | BRF_GRA },              // 12 RLE Sprites
	{ "dx2p-0l.2p",           0x080000, 0xdabe7e1c,  6 | BRF_GRA },              // 13
	{ "dx3s-1h.3s",           0x080000, 0xffeec3d1,  6 | BRF_GRA },              // 14
	{ "dx3p-1l.3p",           0x080000, 0x40b0a300,  6 | BRF_GRA },              // 15
	{ "dx4s-2h.4s",           0x080000, 0x1e4d0c50,  6 | BRF_GRA },              // 16
	{ "dx4p-2l.4p",           0x080000, 0x00d586e1,  6 | BRF_GRA },              // 17
	{ "dx5s-3h.5s",           0x080000, 0x98e26315,  6 | BRF_GRA },              // 18
	{ "dx5p-3l.5p",           0x080000, 0xe37b1413,  6 | BRF_GRA },              // 19
	{ "dx6s-4h.6s",           0x080000, 0xb2bc538c,  6 | BRF_GRA },              // 20
	{ "dx6p-4l.6p",           0x080000, 0x5e3aefb8,  6 | BRF_GRA },              // 21
	{ "dx7s-5h.7s",           0x080000, 0x396d706e,  6 | BRF_GRA },              // 22
	{ "dx7p-5l.7p",           0x080000, 0x102c827d,  6 | BRF_GRA },              // 23
	{ "dx8s-6h.8s",           0x080000, 0xaf3b1f90,  6 | BRF_GRA },              // 24
	{ "dx8p-6l.8p",           0x080000, 0xa0e7311b,  6 | BRF_GRA },              // 25
	{ "dx9s-7h.7h",           0x080000, 0x5bf0ce01,  6 | BRF_GRA },              // 26
	{ "dx9p-7l.7l",           0x080000, 0xe6f1d9fa,  6 | BRF_GRA },              // 27
	{ "dx19e-0.19e",          0x020000, 0xe7d9d5fb,  7 | BRF_SND },              // 28 OKI6295 Samples
	{ "dx17e-1.17e",          0x020000, 0xccb73a18,  7 | BRF_SND },              // 29
	{ "dx15e-2.15e",          0x020000, 0x11596234,  7 | BRF_SND },              // 30
	{ "dx12e-3.12e",          0x020000, 0xc0ffd43c,  7 | BRF_SND },              // 31
	{ "dx-eeprom.5c",         0x000800, 0xd14e813d,  8 | BRF_PRG | BRF_ESS },    // 32 Default EEPROM Data
};

STD_ROM_PICK(dangerex)
STD_ROM_FN(dangerex)

struct BurnDriver BurnDrvDangerex = {
	"dangerex", NULL, NULL, NULL, "1992",
	"Danger Express (prototype)\0", NULL, "Atari Games", "Atari G42",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_POST90S, GBF_SCRFIGHT, 0,
	NULL, dangerexRomInfo, dangerexRomName, NULL, NULL, NULL, NULL, DangerexInputInfo, DangerexDIPInfo,
	DangerexInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};


// Guardians of the 'Hood

static struct BurnRomInfo guardianRomDesc[] = {
	{ "136092-2021.8e",       0x020000, 0xefea1e02,  1 | BRF_PRG | BRF_ESS },    //  0 68000 Code
	{ "136092-2020.8cd",      0x020000, 0xa8f655ba,  1 | BRF_PRG | BRF_ESS },    //  1
	{ "136092-2023.9e",       0x020000, 0xcfa29316,  1 | BRF_PRG | BRF_ESS },    //  2
	{ "136092-2022.9cd",      0x020000, 0xed2abc91,  1 | BRF_PRG | BRF_ESS },    //  3
	{ "136092-0080-snd.12c",  0x010000, 0x0388f805,  3 | BRF_PRG | BRF_ESS },    //  4 M6502 Code
	{ "136092-0037a.23e",     0x080000, 0xca10b63e,  4 | BRF_GRA },              //  5 Playfield Tiles
	{ "136092-0038a.22e",     0x080000, 0xcb1431a1,  4 | BRF_GRA },              //  6
	{ "136092-0039a.20e",     0x080000, 0x2eee7188,  4 | BRF_GRA },              //  7
	{ "136092-0030.23k",      0x020000, 0x0fd7baa1,  5 | BRF_GRA },              //  8 Alphanumerics
	{ "136092-0041.2s",       0x080000, 0xa2a5ae08,  6 | BRF_GRA },              //  9 RLE Sprites
	{ "136092-0040.2p",       0x080000, 0xef95132e,  6 | BRF_GRA },              // 10
	{ "136092-0043.3s",       0x080000, 0x6438b8e4,  6 | BRF_GRA },              // 11
	{ "136092-0042.3p",       0x080000, 0x46bf7c0d,  6 | BRF_GRA },              // 12
	{ "136092-0045.4s",       0x080000, 0x4f4f2bee,  6 | BRF_GRA },              // 13
	{ "136092-0044.4p",       0x080000, 0x20a4250b,  6 | BRF_GRA },              // 14
	{ "136092-0063a.6s",      0x080000, 0x93933bcf,  6 | BRF_GRA },              // 15
	{ "136092-0062a.6p",      0x080000, 0x613e6f1d,  6 | BRF_GRA },              // 16
	{ "136092-0065a.7s",      0x080000, 0x6bcd1205,  6 | BRF_GRA },              // 17
	{ "136092-0064a.7p",      0x080000, 0x7b4dce05,  6 | BRF_GRA },              // 18
	{ "136092-0067a.9s",      0x080000, 0x15845fba,  6 | BRF_GRA },              // 19
	{ "136092-0066a.9p",      0x080000, 0x7130c575,  6 | BRF_GRA },              // 20
	{ "136092-0010-snd.19e",  0x080000, 0xbca27f40,  7 | BRF_SND },              // 21 OKI6295 Samples
	{ "guardian-eeprom.5c",   0x000800, 0x85835fab,  8 | BRF_PRG | BRF_ESS },    // 22 Default EEPROM Data
	{ "136092-1001.20p",      0x000200, 0xb3251eeb,  9 | BRF_OPT },              // 23 Growth Renderer Microcode
	{ "136092-1002.22p",      0x000200, 0x0c5314da,  9 | BRF_OPT },              // 24
	{ "136092-1003.21p",      0x000200, 0x344b406a,  9 | BRF_OPT },              // 25
};

STD_ROM_PICK(guardian)
STD_ROM_FN(guardian)

struct BurnDriver BurnDrvGuardian = {
	"guardian", NULL, NULL, NULL, "1992",
	"Guardians of the 'Hood\0", NULL, "Atari Games", "Atari G42",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 3, HARDWARE_MISC_POST90S, GBF_SCRFIGHT, 0,
	NULL, guardianRomInfo, guardianRomName, NULL, NULL, NULL, NULL, GuardianInputInfo, GuardianDIPInfo,
	GuardianInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x800,
	336, 240, 4, 3
};
