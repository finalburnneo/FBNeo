// FinalBurn Neo Tatsumi Apache 3 & Round Up 5 driver module
// Based on MAME drivers by Bryan McPhail and Angelo Salese

#include "tiles_generic.h"
#include "m68000_intf.h"
#include "z80_intf.h"
#include "nec_intf.h"
#include "8255ppi.h"
#include "watchdog.h"
#include "burn_ym2151.h"
#include "msm6295.h"
#include "burn_shift.h"
#include "burn_pal.h"

static UINT8 *AllMem;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *MemEnd;
static UINT8 *DrvV30ROM;
static UINT8 *Drv68KROM;
static UINT8 *DrvSubROM;
static UINT8 *DrvSprROM[2];
static UINT8 *DrvSprGfx[2];
static UINT8 *DrvTxtGfx;
static UINT8 *DrvRoadPROM;
static UINT8 *DrvSndROM;
static UINT16 *DrvSprClut;
static UINT8 *DrvNVRAM;
static UINT8 *DrvV30RAM;
static UINT8 *DrvTxtRAM;
static UINT8 *DrvVidRegs;
static UINT8 *DrvShareRAM;
static UINT8 *DrvSprRAM;
static UINT8 *DrvSprCtrl;
static UINT8 *DrvSubRAM;
static UINT8 *DrvZ80RAM;
static UINT8 *DrvGroundRAM;
static INT16 *DrvRoadXRAM;
static UINT8 *DrvRoadCtrlRAM;
static UINT8 *DrvRoadPixRAM;
static UINT8 *DrvRoadColRAM;
static UINT8 *DrvGfxRAM[2];

static UINT16 control_word;
static UINT16 last_control;
static UINT8 crtc_address;
static UINT8 crtc_regs[0x40];

static UINT16 rotate_ctrl[12];
static INT32 rotate_idx;
static UINT8 road_z;
static UINT8 adc_channel;

static INT32 wheel_count;
static INT32 wheel_hold;

static ButtonToggle Diag;

static UINT16 bg_scrollx;
static UINT16 bg_scrolly;
static UINT16 road_yclip;
static UINT16 road_vregs;

static INT32 is_roundup5;
static INT32 sprite_tile_count;
static INT32 sprite_color_base;

static INT32 ym2151_busy;

static INT32 nExtraCycles[3];

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[2];
static UINT8 DrvDips[3];
static UINT8 DrvInputs[2];
static UINT8 DrvReset;

static INT16 Analog[3];
static UINT8 AnalogVal[3];

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}
static struct BurnInputInfo Apache3InputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy1 + 3,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 6,	"p1 start"	},
	A("P1 Stick X",			BIT_ANALOG_REL,	&Analog[0],		"p1 x-axis"	),
	A("P1 Stick Y",			BIT_ANALOG_REL,	&Analog[1],		"p1 y-axis"	),
	A("P1 Throttle",		BIT_ANALOG_REL,	&Analog[2],		"p1 z-axis"	),
	{"P1 Throttle Up",		BIT_DIGITAL,	DrvJoy3 + 0,	"p1 fire 4"	},
	{"P1 Throttle Down",	BIT_DIGITAL,	DrvJoy3 + 1,	"p1 fire 5"	},
	{"P1 Trigger",			BIT_DIGITAL,	DrvJoy1 + 1,	"p1 fire 1"	},
	{"P1 Rocket",			BIT_DIGITAL,	DrvJoy1 + 7,	"p1 fire 2"	},
	{"P1 Turbo",			BIT_DIGITAL,	DrvJoy1 + 2,	"p1 fire 3"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy1 + 4,	"p2 coin"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy1 + 5,	"service"	},
	{"Service Mode",		BIT_DIGITAL,	DrvJoy1 + 0,	"diag"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",				BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Apache3)

static struct BurnInputInfo Roundup5InputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy2 + 1,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 5,	"p1 start"	},
	A("P1 Wheel",			BIT_ANALOG_REL,	&Analog[0],		"p1 x-axis"	),
	{"P1 Accelerator",		BIT_DIGITAL,	DrvJoy1 + 0,	"p1 fire 1"	},
	{"P1 Brake",			BIT_DIGITAL,	DrvJoy1 + 2,	"p1 fire 2"	},
	{"P1 Shift",			BIT_DIGITAL,	DrvJoy1 + 3,	"p1 fire 3"	},
	{"P1 Turbo",			BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 4"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy2 + 2,	"p2 coin"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy2 + 3,	"service"	},
	{"Service Mode",		BIT_DIGITAL,	DrvJoy2 + 0,	"diag"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",				BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
	{"Dip C",				BIT_DIPSWITCH,	DrvDips + 2,	"dip"		},
};
#undef A

STDINPUTINFO(Roundup5)

static struct BurnDIPInfo Apache3DIPList[]=
{
	DIP_OFFSET(0x0e)
	{0x00, 0xff, 0xff, 0x40, NULL					},
	{0x01, 0xff, 0xff, 0x80, NULL					},

	{0   , 0xfe, 0   ,    4, "Lives"				},
	{0x00, 0x01, 0x03, 0x00, "3"					},
	{0x00, 0x01, 0x03, 0x01, "4"					},
	{0x00, 0x01, 0x03, 0x02, "5"					},
	{0x00, 0x01, 0x03, 0x03, "6"					},

	{0   , 0xfe, 0   ,    4, "Difficulty"			},
	{0x00, 0x01, 0x0c, 0x04, "Easy"					},
	{0x00, 0x01, 0x0c, 0x00, "Normal"				},
	{0x00, 0x01, 0x0c, 0x08, "Hard"					},
	{0x00, 0x01, 0x0c, 0x0c, "Hardest"				},

	{0   , 0xfe, 0   ,    2, "Demo Sounds"			},
	{0x00, 0x01, 0x10, 0x10, "Off"					},
	{0x00, 0x01, 0x10, 0x00, "On"					},

	{0   , 0xfe, 0   ,    2, "Cabinet Type"			},
	{0x00, 0x01, 0x20, 0x00, "Moving"				},
	{0x00, 0x01, 0x20, 0x20, "Not Moving"			},

	{0   , 0xfe, 0   ,    2, "Use Throttle"			},
	{0x00, 0x01, 0x40, 0x00, "No"					},
	{0x00, 0x01, 0x40, 0x40, "Yes"					},

	{0   , 0xfe, 0   ,    2, "Disable Coins"		},
	{0x00, 0x01, 0x80, 0x00, "No"					},
	{0x00, 0x01, 0x80, 0x80, "Yes"					},

	{0   , 0xfe, 0   ,    8, "Coin A"				},
	{0x01, 0x01, 0x07, 0x02, "3 Coins 1 Credits"	},
	{0x01, 0x01, 0x07, 0x01, "2 Coins 1 Credits"	},
	{0x01, 0x01, 0x07, 0x07, "3 Coins 2 Credits"	},
	{0x01, 0x01, 0x07, 0x00, "1 Coin  1 Credits"	},
	{0x01, 0x01, 0x07, 0x06, "2 Coins 3 Credits"	},
	{0x01, 0x01, 0x07, 0x03, "1 Coin  2 Credits"	},
	{0x01, 0x01, 0x07, 0x04, "1 Coin  5 Credits"	},
	{0x01, 0x01, 0x07, 0x05, "1 Coin  6 Credits"	},

	{0   , 0xfe, 0   ,    8, "Coin B"				},
	{0x01, 0x01, 0x38, 0x30, "4 Coins 1 Credits"	},
	{0x01, 0x01, 0x38, 0x38, "4 Coins 3 Credits"	},
	{0x01, 0x01, 0x38, 0x08, "2 Coins 1 Credits"	},
	{0x01, 0x01, 0x38, 0x00, "1 Coin  1 Credits"	},
	{0x01, 0x01, 0x38, 0x10, "1 Coin  2 Credits"	},
	{0x01, 0x01, 0x38, 0x18, "1 Coin  3 Credits"	},
	{0x01, 0x01, 0x38, 0x20, "1 Coin  4 Credits"	},
	{0x01, 0x01, 0x38, 0x28, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Unknown"				},
	{0x01, 0x01, 0x40, 0x00, "Off"					},
	{0x01, 0x01, 0x40, 0x40, "On"					},

	{0   , 0xfe, 0   ,    2, "Test"					},
	{0x01, 0x01, 0x80, 0x80, "Off"					},
	{0x01, 0x01, 0x80, 0x00, "On"					},
};

STDDIPINFO(Apache3)

static struct BurnDIPInfo Roundup5DIPList[]=
{
	DIP_OFFSET(0x0b)
	{0x00, 0xff, 0xff, 0x00, NULL					},
	{0x01, 0xff, 0xff, 0x80, NULL					},
	{0x02, 0xff, 0xff, 0xf0, NULL					},

	{0   , 0xfe, 0   ,    4, "Game Time"			},
	{0x00, 0x01, 0x03, 0x03, "Shortest"				},
	{0x00, 0x01, 0x03, 0x02, "Short"				},
	{0x00, 0x01, 0x03, 0x00, "Medium"				},
	{0x00, 0x01, 0x03, 0x01, "Long"					},

	{0   , 0xfe, 0   ,    4, "Difficulty"			},
	{0x00, 0x01, 0x0c, 0x04, "Easy"					},
	{0x00, 0x01, 0x0c, 0x00, "Medium"				},
	{0x00, 0x01, 0x0c, 0x08, "Hard"					},
	{0x00, 0x01, 0x0c, 0x0c, "Hardest"				},

	{0   , 0xfe, 0   ,    2, "Demo Sounds"			},
	{0x00, 0x01, 0x10, 0x10, "Off"					},
	{0x00, 0x01, 0x10, 0x00, "On"					},

	{0   , 0xfe, 0   ,    2, "Language"				},
	{0x00, 0x01, 0x20, 0x20, "Japanese"				},
	{0x00, 0x01, 0x20, 0x00, "English"				},

	{0   , 0xfe, 0   ,    2, "Stage 5 Continue"		},
	{0x00, 0x01, 0x40, 0x40, "Off"					},
	{0x00, 0x01, 0x40, 0x00, "On"					},

	{0   , 0xfe, 0   ,    2, "Output Mode"			},
	{0x00, 0x01, 0x80, 0x00, "A (Light)"			},
	{0x00, 0x01, 0x80, 0x80, "B (Vibration)"		},

	{0   , 0xfe, 0   ,    2, "Coinage Table"		},
	{0x02, 0x01, 0x10, 0x10, "1"					},
	{0x02, 0x01, 0x10, 0x00, "2"					},

	{0   , 0xfe, 0   ,   16, "Coin A"				},
	{0x01, 0x02, 0x07, 0x02, "3 Coins 1 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x07, 0x01, "2 Coins 1 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x07, 0x00, "1 Coin  1 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x07, 0x07, "3 Coins 2 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x07, 0x06, "2 Coins 3 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x07, 0x03, "1 Coin  2 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x07, 0x04, "1 Coin  5 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x07, 0x05, "1 Coin  6 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x07, 0x06, "6 Coins 1 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x07, 0x05, "5 Coins 1 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x07, 0x04, "4 Coins 1 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x07, 0x03, "3 Coins 1 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x07, 0x02, "2 Coins 1 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x07, 0x00, "1 Coin  1 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x07, 0x01, "1 Coin  2 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x07, 0x07, "Free Play"			},
	{0x02, 0x00, 0x10, 0x00, NULL					},

	{0   , 0xfe, 0   ,   16, "Coin B"				},
	{0x01, 0x02, 0x38, 0x30, "4 Coins 1 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x38, 0x38, "4 Coins 3 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x38, 0x08, "2 Coins 1 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x38, 0x00, "1 Coin  1 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x38, 0x10, "1 Coin  2 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x38, 0x18, "1 Coin  3 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x38, 0x20, "1 Coin  4 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x38, 0x28, "1 Coin  5 Credits"	},
	{0x02, 0x00, 0x10, 0x10, NULL					},
	{0x01, 0x02, 0x38, 0x00, "1 Coin  1 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x38, 0x08, "1 Coin  2 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x38, 0x10, "1 Coin  3 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x38, 0x18, "1 Coin  4 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x38, 0x20, "1 Coin  5 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x38, 0x28, "1 Coin  6 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x38, 0x30, "1 Coin  7 Credits"	},
	{0x02, 0x00, 0x10, 0x00, NULL					},
	{0x01, 0x02, 0x38, 0x38, "Free Play"			},
	{0x02, 0x00, 0x10, 0x00, NULL					},

	{0   , 0xfe, 0   ,    2, "Unknown"				},
	{0x01, 0x01, 0x40, 0x40, "Off"					},
	{0x01, 0x01, 0x40, 0x00, "On"					},

	{0   , 0xfe, 0   ,    2, "Hardware Test Mode"	},
	{0x01, 0x01, 0x80, 0x80, "Off"					},
	{0x01, 0x01, 0x80, 0x00, "On"					},

	{0   , 0xfe, 0   ,    8, "Wheel Travel"			},
	{0x02, 0x01, 0xe0, 0xe0, "34 (Default)"			},
	{0x02, 0x01, 0xe0, 0x20, "21"					},
	{0x02, 0x01, 0xe0, 0x40, "24"					},
	{0x02, 0x01, 0xe0, 0x60, "29"					},
	{0x02, 0x01, 0xe0, 0x80, "38"					},
	{0x02, 0x01, 0xe0, 0xa0, "43"					},
	{0x02, 0x01, 0xe0, 0xc0, "48"					},
	{0x02, 0x01, 0xe0, 0x00, "64"					},
};

STDDIPINFO(Roundup5)

static inline UINT16 read16(UINT8 *ram, INT32 offset)
{
	return BURN_ENDIAN_SWAP_INT16(((UINT16*)ram)[offset]);
}

static void crtc_write(INT32 offset, UINT8 data)
{
	if (offset == 0) {
		crtc_address = data & 0x3f;
	} else {
		crtc_regs[crtc_address] = data;
	}
}

static UINT16 v30_68k_window_read(UINT32 address)
{
	if ((control_word & 0x1f) == 0x18) {
		return read16(DrvShareRAM, (address & 0x3ffe) / 2);
	}

	return read16(Drv68KROM, ((control_word & 7) * 0x10000 + (address & 0xfffe)) / 2);
}

static void v30_68k_window_write(UINT32 address, UINT16 data, UINT16 mask)
{
	UINT16 *p = (UINT16*)(DrvShareRAM + (address & 0x3ffe));
	*p = BURN_ENDIAN_SWAP_INT16((BURN_ENDIAN_SWAP_INT16(*p) & ~mask) | (data & mask));
}

static UINT8 apache3_v20_window_read(UINT32 address)
{
	UINT32 offset = (address & 0xffff) / 2;

	switch (control_word & 0xe0)
	{
		case 0xc0: offset += 0xf0000; break;
		case 0xe0: offset += 0xf8000; break;
	}

	VezCPUPush(1);
	UINT8 ret = VezReadByte(offset);
	VezCPUPop();

	return ret;
}

static void apache3_control_write(UINT16 data, UINT16 mask)
{
	control_word = (control_word & ~mask) | (data & mask);

	if (control_word & 0x7f00) {
		ZetSetHALT(0, 0); // ?
	}

	SekSetHALT(0, (control_word & 0x10) ? 1 : 0);
	VezSetHALT(1, (control_word & 0x80) ? 1 : 0);

	last_control = control_word;
}

static void apache3_main_write(UINT32 address, UINT16 data, UINT16 mask)
{
	switch (address & 0xf0000)
	{
		case 0x10000:
			if (mask & 0xff) { // only 8 bits of the V30 data bus are connected
				VezCPUPush(1);
				VezWriteByte((address & 0xffff) / 2, data & 0xff);
				VezCPUPop();
			}
		return;

		case 0x20000:
			v30_68k_window_write(address, data, mask);
		return;
	}

	switch (address)
	{
		case 0x0e800:
		case 0x0e802:
			if (mask & 0xff) crtc_write((address / 2) & 1, data & 0xff);
		return;

		case 0x0f000: // ?
		return;

		case 0x0f800:
			apache3_control_write(data, mask);
		return;
	}
}

static UINT16 apache3_main_read(UINT32 address)
{
	switch (address & 0xf0000)
	{
		case 0x10000:
			return 0xff00 | apache3_v20_window_read(address);

		case 0x20000:
			return v30_68k_window_read(address);
	}

	switch (address)
	{
		case 0x0f000:
			return (DrvDips[1] << 8) | DrvDips[0];

		case 0x0f800:
			return control_word;
	}

	return 0;
}

static void apache3_main_write_word(UINT32 address, UINT16 data)
{
	apache3_main_write(address, data, 0xffff);
}

static void __fastcall apache3_main_write_byte(UINT32 address, UINT8 data)
{
	apache3_main_write(address & ~1, data * 0x101, (address & 1) ? 0xff00 : 0x00ff);
}

static UINT8 __fastcall apache3_main_read_byte(UINT32 address)
{
	return apache3_main_read(address & ~1) >> ((address & 1) * 8);
}

static void __fastcall apache3_sub_write_word(UINT32 address, UINT16 data)
{
	if ((address & 0xf8000) == 0xe0000) {
		DrvZ80RAM[(address / 2) & 0x1fff] = data & 0xff;
		return;
	}

	switch (address)
	{
		case 0xa0000: // ground & sky rotation, 12 words loaded into the TZ2213 accumulators
			rotate_ctrl[rotate_idx] = data;
			rotate_idx = (rotate_idx + 1) % 12;
		return;

		case 0xb0000: // d1 - Z80 bus request, d0 - 68K access to ground RAM
			ZetSetHALT(0, (data & 2) ? 1 : 0);
		return;

		case 0xc0000:
			road_z = data & 0xff;
		return;
	}
}

static void __fastcall apache3_sub_write_byte(UINT32 address, UINT8 data)
{
	apache3_sub_write_word(address & ~1, data * 0x101); // the 68K drives both halves of the bus with the same byte
}

static UINT16 __fastcall apache3_sub_read_word(UINT32 address)
{
	if ((address & 0xf8000) == 0xe0000) {
		return DrvZ80RAM[(address / 2) & 0x1fff];
	}

	return 0;
}

static UINT8 __fastcall apache3_sub_read_byte(UINT32 address)
{
	return apache3_sub_read_word(address & ~1) >> ((~address & 1) * 8);
}

static INT32 __fastcall apache3_sub_reset_callback()
{
	ZetSetRESETLine(0, 1);
	ZetSetRESETLine(0, 0);

	return 0;
}

static void __fastcall apache3_road_write(UINT16 address, UINT8 data)
{
	if (address & 0x8000) {
		DrvRoadXRAM[data] = (INT16)(address << 4) >> 4;
	}
}

static UINT8 adc_read()
{
	switch (adc_channel)
	{
		case 0: return AnalogVal[0]; // stick x
		case 1: return AnalogVal[1]; // stick y
		case 5: return AnalogVal[2]; // throttle
		case 3: return 0xff; // not connected
	}

	return 0; // 2: VSP1, 4: VR1, 6: RPSNC, 7: LPSNC
}

// the self-tests in both games check the YM2151 busy flag, which is up for 64 clocks after a data write
static void ym2151_write(INT32 offset, UINT8 data)
{
	BurnYM2151Write(offset & 1, data);

	if (offset & 1) {
		ym2151_busy = is_roundup5 ? (ZetTotalCycles() + 64) : (VezTotalCycles() + 128);
	}
}

static UINT8 ym2151_read()
{
	INT32 cycles = is_roundup5 ? ZetTotalCycles() : VezTotalCycles();

	return (BurnYM2151Read() & 0x7f) | ((cycles < ym2151_busy) ? 0x80 : 0);
}

static void __fastcall apache3_sound_write(UINT32 address, UINT8 data)
{
	switch (address)
	{
		case 0x04000:
		case 0x04001:
		case 0x04002:
		case 0x04003:
			ppi8255_w(0, address & 3, data);
		return;

		case 0x08000:
		case 0x08001:
			ym2151_write(address, data);
		return;

		case 0x0a000:
			MSM6295Write(0, data);
		return;

		case 0x0e000:
		case 0x0e001:
		case 0x0e002:
		case 0x0e003:
		case 0x0e004:
		case 0x0e005:
		case 0x0e006:
		case 0x0e007:
			adc_channel = address & 7;
		return;
	}
}

static UINT8 __fastcall apache3_sound_read(UINT32 address)
{
	switch (address)
	{
		case 0x04000:
		case 0x04001:
		case 0x04002:
		case 0x04003:
			return ppi8255_r(0, address & 3);

		case 0x06000:
			return DrvInputs[0];

		case 0x08000:
		case 0x08001:
			return ym2151_read();

		case 0x0a000:
			return MSM6295Read(0);
	}

	if ((address & 0xffff8) == 0x0e000) {
		return adc_read();
	}

	return 0;
}

static void roundup5_control_write(UINT16 data, UINT16 mask)
{
	control_word = (control_word & ~mask) | (data & mask);

	SekSetHALT(0, (control_word & 0x10) ? 1 : 0);
	ZetSetHALT(0, (control_word & 0x04) ? 1 : 0);

	if ((last_control & 0x100) && (~control_word & 0x100)) {
		BurnWatchdogWrite();
	}

	if ((control_word & 0x08) == 0 && (last_control & 0x08) == 0) {
		SekSetIRQLine(0, 4, CPU_IRQSTATUS_ACK);
	}

	last_control = control_word;
}

static inline void expand_text_row(INT32 offset)
{
	UINT8 *dst = DrvTxtGfx + offset * 8;
	UINT8 p0 = DrvGfxRAM[0][offset + 0x00000];
	UINT8 p1 = DrvGfxRAM[0][offset + 0x08000];
	UINT8 p2 = DrvGfxRAM[0][offset + 0x10000];

	for (INT32 x = 0; x < 8; x++) {
		INT32 b = 7 - x;
		dst[x] = ((p0 >> b) & 1) | (((p1 >> b) & 1) << 1) | (((p2 >> b) & 1) << 2);
	}
}

static UINT8 *roundup5_gfxram(UINT32 address)
{
	UINT32 offset = (address & 0xffff) / 2;

	if (control_word & 0x200) { // background bitmaps
		return DrvGfxRAM[1] + offset + ((control_word & 0x6000) << 2);
	}

	return DrvGfxRAM[0] + offset + ((control_word & 0x0c00) >> 10) * 0x8000; // text tiles
}

static UINT16 roundup5_z80_window(UINT32 address)
{
	return ((address & 0xffff) / 2) + ((control_word & 0x20) ? 0x8000 : 0);
}

static void roundup5_main_write(UINT32 address, UINT16 data, UINT16 mask)
{
	switch (address & 0xf0000)
	{
		case 0x10000:
			if (mask & 0xff) ZetWriteByte(roundup5_z80_window(address), data & 0xff);
		return;

		case 0x20000:
			v30_68k_window_write(address, data, mask);
		return;

		case 0x30000:
			if (mask & 0xff) {
				*roundup5_gfxram(address) = data & 0xff;

				if ((control_word & 0x200) == 0) {
					expand_text_row((address & 0xffff) / 2);
				}
			}
		return;
	}

	switch (address)
	{
		case 0x0c000:
		case 0x0c002:
			if (mask & 0xff) crtc_write((address / 2) & 1, data & 0xff);
		return;

		case 0x0d400:
		case 0x0d402:
		case 0x0d404:
		case 0x0d406:
		case 0x0d408:
		case 0x0d40a:
		case 0x0d40c:
		case 0x0d40e: {
			UINT16 *p = (UINT16*)(DrvVidRegs + (address & 0xe));
			*p = BURN_ENDIAN_SWAP_INT16((BURN_ENDIAN_SWAP_INT16(*p) & ~mask) | (data & mask));
		}
		return;

		case 0x0d800:
			bg_scrollx = (bg_scrollx & ~mask) | (data & mask);
		return;

		case 0x0dc00:
			bg_scrolly = (bg_scrolly & ~mask) | (data & mask);
		return;

		case 0x0e000:
			roundup5_control_write(data, mask);
		return;
	}
}

static UINT16 roundup5_main_read(UINT32 address)
{
	switch (address & 0xf0000)
	{
		case 0x10000:
			return 0xff00 | ZetReadByte(roundup5_z80_window(address));

		case 0x20000:
			return v30_68k_window_read(address);

		case 0x30000:
			return *roundup5_gfxram(address);
	}

	if ((address & 0xffff0) == 0x0d400) {
		return read16(DrvVidRegs, (address & 0xe) / 2);
	}

	if (address == 0x0d000) {
		return (DrvDips[1] << 8) | DrvDips[0];
	}

	return 0;
}

static void roundup5_main_write_word(UINT32 address, UINT16 data)
{
	roundup5_main_write(address, data, 0xffff);
}

static void __fastcall roundup5_main_write_byte(UINT32 address, UINT8 data)
{
	roundup5_main_write(address & ~1, data * 0x101, (address & 1) ? 0xff00 : 0x00ff);
}

static UINT8 __fastcall roundup5_main_read_byte(UINT32 address)
{
	return roundup5_main_read(address & ~1) >> ((address & 1) * 8);
}

static void roundup5_sub_write(UINT32 address, UINT16 data, UINT16 mask)
{
	switch (address)
	{
		case 0xd0000:
			road_yclip = (road_yclip & ~mask) | (data & mask);
		return;

		case 0xe0000:
			road_vregs = (road_vregs & ~mask) | (data & mask);
			SekSetIRQLine(4, CPU_IRQSTATUS_NONE); // guess
		return;
	}
}

static void __fastcall roundup5_sub_write_word(UINT32 address, UINT16 data)
{
	roundup5_sub_write(address, data, 0xffff);
}

static void __fastcall roundup5_sub_write_byte(UINT32 address, UINT8 data)
{
	roundup5_sub_write(address & ~1, data * 0x101, (address & 1) ? 0x00ff : 0xff00);
}

static UINT16 __fastcall roundup5_sub_read_word(UINT32 address)
{
	switch (address)
	{
		case 0xd0000:
			return road_yclip;

		case 0xe0000:
			return road_vregs;
	}

	return 0;
}

static UINT8 __fastcall roundup5_sub_read_byte(UINT32 address)
{
	return roundup5_sub_read_word(address & ~1) >> ((~address & 1) * 8);
}

static void __fastcall roundup5_sound_write(UINT16 address, UINT8 data)
{
	if (address >= 0xe000 && address <= 0xffef) {
		DrvSubRAM[address & 0x1fff] = data;
		return;
	}

	switch (address)
	{
		case 0xfff0:
		case 0xfff1:
			ym2151_write(address, data);
		return;

		case 0xfff4:
			MSM6295Write(0, data);
		return;

		case 0xfff8:
		case 0xfff9:
		case 0xfffa:
		case 0xfffb:
			ppi8255_w(0, address & 3, data);
		return;
	}
}

static UINT8 __fastcall roundup5_sound_read(UINT16 address)
{
	if (address >= 0xe000 && address <= 0xffef) {
		return DrvSubRAM[address & 0x1fff];
	}

	switch (address)
	{
		case 0xfff0:
		case 0xfff1:
			return ym2151_read();

		case 0xfff4:
			return MSM6295Read(0);

		case 0xfff8:
		case 0xfff9:
		case 0xfffa:
		case 0xfffb:
			return ppi8255_r(0, address & 3);

		case 0xfffc:
			return wheel_count & 0xff;
	}

	return 0;
}

static UINT8 roundup5_ppi_a_read()
{
	return DrvInputs[0];
}

static UINT8 roundup5_ppi_b_read()
{
	return DrvInputs[1];
}

static void Apache3YM2151IrqHandler(INT32 state)
{
	VezSetIRQLineAndVector(1, 0, 0xff, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static void Roundup5YM2151IrqHandler(INT32 state)
{
	ZetSetIRQLine(0, 0, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static tilemap_callback( text )
{
	UINT16 data = read16(DrvTxtRAM, offs);

	TILE_SET_INFO(0, data & 0xfff, data >> 12, 0);
}

static INT32 DrvDoReset(INT32 clear_mem)
{
	if (clear_mem) {
		memset (AllRam, 0, RamEnd - AllRam);

		if (is_roundup5) memset (DrvTxtGfx, 0, 0x40000); // decoded from RAM
	}

	VezSetHALT(0, 0);
	VezReset(0);

	SekSetHALT(0, 0);
	SekSetIRQLine(0, 4, CPU_IRQSTATUS_NONE);
	SekReset(0);

	if (is_roundup5) {
		ZetOpen(0);
	} else {
		VezSetHALT(1, 0);
		VezReset(1);
		VezOpen(1);
	}
	BurnYM2151Reset();
	if (is_roundup5) {
		ZetClose();
	} else {
		VezClose();
	}

	ZetReset(0);
	ZetSetHALT(0, 0);
	ZetSetRESETLine(0, is_roundup5 ? 0 : 1); // apache3: held until the 68K executes a RESET instruction

	MSM6295Reset(0);
	ppi8255_reset();
	BurnWatchdogReset();

	if (is_roundup5) BurnShiftReset();

	control_word = 0;
	last_control = 0;
	crtc_address = 0;
	memset (crtc_regs, 0, sizeof(crtc_regs));
	memset (rotate_ctrl, 0, sizeof(rotate_ctrl));
	rotate_idx = 0;
	road_z = 0;
	adc_channel = 0;
	wheel_count = 0;
	wheel_hold = 120;
	ym2151_busy = 0;
	bg_scrollx = 0;
	bg_scrolly = 0;
	road_yclip = 0;
	road_vregs = 0;

	memset (nExtraCycles, 0, sizeof(nExtraCycles));

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvV30ROM		= Next; Next += 0x080000;
	Drv68KROM		= Next; Next += 0x080000;
	DrvSubROM		= Next; Next += 0x010000;

	DrvSprROM[0]	= Next; Next += 0x100000;
	DrvSprROM[1]	= Next; Next += 0x100000;
	DrvSprGfx[0]	= Next; Next += 0x200000;
	DrvSprGfx[1]	= Next; Next += 0x200000;
	DrvTxtGfx		= Next; Next += 0x040000;
	DrvSprClut		= (UINT16*)Next; Next += 0x1000 * sizeof(UINT16);

	DrvRoadPROM		= Next; Next += 0x000200;

	MSM6295ROM		= Next;
	DrvSndROM		= Next; Next += 0x040000;

	BurnPalette		= (UINT32*)Next; Next += 0x1000 * sizeof(UINT32);

	DrvNVRAM		= Next; Next += 0x004000;

	AllRam			= Next;

	DrvV30RAM		= Next; Next += 0x008000;
	DrvTxtRAM		= Next; Next += 0x004000;
	BurnPalRAM		= Next; Next += 0x001000;
	DrvVidRegs		= Next; Next += 0x000010;
	DrvShareRAM		= Next; Next += 0x004000;
	DrvSprRAM		= Next; Next += 0x004000;
	DrvSprCtrl		= Next; Next += 0x000400;
	DrvSubRAM		= Next; Next += 0x002000;
	DrvZ80RAM		= Next; Next += 0x002000;
	DrvGroundRAM	= Next; Next += 0x010000;
	DrvRoadXRAM		= (INT16*)Next; Next += 0x100 * sizeof(INT16);
	DrvRoadCtrlRAM	= Next; Next += 0x001000;
	DrvRoadPixRAM	= Next; Next += 0x001000;
	DrvRoadColRAM	= Next; Next += 0x001000;
	DrvGfxRAM[0]	= Next; Next += 0x020000;
	DrvGfxRAM[1]	= Next; Next += 0x020000;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 DrvSpriteDecode(INT32 nLen)
{
	INT32 Plane[4]  = { STEP4(0,1) };
	INT32 XOffs[8]  = { 8, 12, 0, 4, 24, 28, 16, 20 };
	INT32 YOffs[8]  = { STEP8(0,32) };

	sprite_tile_count = nLen / 0x20;

	GfxDecode(sprite_tile_count, 4, 8, 8, Plane, XOffs, YOffs, 0x100, DrvSprROM[0], DrvSprGfx[0]);
	GfxDecode(sprite_tile_count, 4, 8, 8, Plane, XOffs, YOffs, 0x100, DrvSprROM[1], DrvSprGfx[1]);

	// color lookup tables are stored in the last 0x800 bytes of each sprite bank
	UINT8 *bank0 = DrvSprROM[0] + nLen - 0x800;
	UINT8 *bank1 = DrvSprROM[1] + nLen - 0x800;

	for (INT32 i = 0; i < 0x1000; i += 8)
	{
		for (INT32 j = 0; j < 4; j++)
		{
			DrvSprClut[i + 0 + j] = bank0[(i / 2) + (j ^ 1)];
			DrvSprClut[i + 4 + j] = bank1[(i / 2) + (j ^ 1)];
		}
	}

	return 0;
}

static INT32 DrvTextDecode()
{
	INT32 Plane[3]  = { 0x10000*8, 0x8000*8, 0 };
	INT32 XOffs[8]  = { STEP8(0,1) };
	INT32 YOffs[8]  = { STEP8(0,8) };

	UINT8 *tmp = (UINT8*)BurnMalloc(0x18000);
	if (tmp == NULL) {
		return 1;
	}

	memcpy (tmp, DrvTxtGfx, 0x18000);

	GfxDecode(0x1000, 3, 8, 8, Plane, XOffs, YOffs, 0x040, tmp, DrvTxtGfx);

	BurnFree (tmp);

	return 0;
}

static INT32 LoadSpriteRoms(INT32 k)
{
	for (INT32 i = 0; i < 16; i++, k++) {
		if (BurnLoadRom(DrvSprROM[i / 8] + ((i & 4) ? 0x080000 : 0) + (i & 3), k, 4)) return 1;
	}

	return 0;
}

static INT32 Apache3LoadRoms(INT32 set)
{
	if (BurnLoadRom(DrvV30ROM   + 0x020001,  0, 2)) return 1;
	if (BurnLoadRom(DrvV30ROM   + 0x020000,  1, 2)) return 1;
	if (BurnLoadRom(DrvV30ROM   + 0x060001,  2, 2)) return 1;
	if (BurnLoadRom(DrvV30ROM   + 0x060000,  3, 2)) return 1;

	if (BurnLoadRom(Drv68KROM   + 0x000000,  4, 2)) return 1;
	if (BurnLoadRom(Drv68KROM   + 0x000001,  5, 2)) return 1;
	if (BurnLoadRom(Drv68KROM   + 0x040000,  6, 2)) return 1;
	if (BurnLoadRom(Drv68KROM   + 0x040001,  7, 2)) return 1;

	if (BurnLoadRom(DrvSubROM   + 0x000000,  8, 1)) return 1;

	if (LoadSpriteRoms(9)) return 1;

	if (BurnLoadRom(DrvTxtGfx   + 0x000000, 25, 1)) return 1;
	if (set == 0) {
		if (BurnLoadRom(DrvTxtGfx + 0x008000, 26, 1)) return 1;
		if (BurnLoadRom(DrvTxtGfx + 0x010000, 27, 1)) return 1;
	} else {
		if (BurnLoadRom(DrvTxtGfx + 0x008000, 26, 1)) return 1; // only the second half is used
		if (BurnLoadRom(DrvTxtGfx + 0x008000, 27, 1)) return 1;
	}

	if (BurnLoadRom(DrvSndROM   + 0x000000, 28, 1)) return 1;
	if (BurnLoadRom(DrvSndROM   + 0x020000, 29, 1)) return 1;

	if (BurnLoadRom(DrvRoadPROM + 0x000000, 30, 1)) return 1;

	DrvSpriteDecode(0x100000);

	return DrvTextDecode();
}

static INT32 Roundup5LoadRoms()
{
	if (BurnLoadRom(DrvV30ROM   + 0x000000,  0, 2)) return 1;
	if (BurnLoadRom(DrvV30ROM   + 0x000001,  1, 2)) return 1;
	if (BurnLoadRom(DrvV30ROM   + 0x040000,  2, 2)) return 1;
	if (BurnLoadRom(DrvV30ROM   + 0x040001,  3, 2)) return 1;

	if (BurnLoadRom(Drv68KROM   + 0x000001,  4, 2)) return 1;
	if (BurnLoadRom(Drv68KROM   + 0x000000,  5, 2)) return 1;
	if (BurnLoadRom(Drv68KROM   + 0x040001,  6, 2)) return 1;
	if (BurnLoadRom(Drv68KROM   + 0x040000,  7, 2)) return 1;

	if (BurnLoadRom(DrvSubROM   + 0x000000,  8, 1)) return 1;

	if (LoadSpriteRoms(9)) return 1;

	if (BurnLoadRom(DrvSndROM   + 0x000000, 25, 1)) return 1;
	if (BurnLoadRom(DrvSndROM   + 0x020000, 26, 1)) return 1;

	return DrvSpriteDecode(0x0c0000);
}

static void SoundInit()
{
	BurnYM2151InitBuffered(4000000, 1, NULL, 0);
	BurnYM2151SetIrqHandler(is_roundup5 ? Roundup5YM2151IrqHandler : Apache3YM2151IrqHandler);
	BurnYM2151SetRoute(BURN_SND_YM2151_YM2151_ROUTE_1, 0.45, BURN_SND_ROUTE_LEFT);
	BurnYM2151SetRoute(BURN_SND_YM2151_YM2151_ROUTE_2, 0.45, BURN_SND_ROUTE_RIGHT);

	if (is_roundup5) {
		BurnTimerAttachZet(4000000);
	} else {
		BurnTimerAttachVez(8000000);
	}

	MSM6295Init(0, 2000000 / MSM6295_PIN7_HIGH, 1);
	MSM6295SetRoute(0, 0.75, BURN_SND_ROUTE_BOTH);
}

static INT32 Apache3CommonInit(INT32 set)
{
	is_roundup5 = 0;
	sprite_color_base = 0;

	BurnAllocMemIndex();

	if (Apache3LoadRoms(set)) return 1;

	BurnSetRefreshRate(6250000.0 / (400 * 280));

	VezInit(0, V30_TYPE);
	VezOpen(0);
	VezMapMemory(DrvV30RAM,			0x00000, 0x03fff, MAP_RAM);
	VezMapMemory(DrvNVRAM,			0x04000, 0x07fff, MAP_RAM);
	VezMapMemory(BurnPalRAM,		0x08000, 0x08fff, MAP_RAM);
	VezMapMemory(DrvTxtRAM,			0x0c000, 0x0dfff, MAP_RAM);
	VezMapMemory(DrvV30ROM,			0x80000, 0xfffff, MAP_ROM);
	VezSetWriteHandler(apache3_main_write_byte);
	VezSetWriteWordHandler(apache3_main_write_word);
	VezSetReadHandler(apache3_main_read_byte);
	VezSetReadWordHandler(apache3_main_read);
	VezClose();

	VezInit(1, V20_TYPE);
	VezOpen(1);
	VezMapMemory(DrvSubRAM,			0x00000, 0x01fff, MAP_RAM);
	VezMapMemory(DrvSubROM,			0xf0000, 0xfffff, MAP_ROM);
	VezSetWriteHandler(apache3_sound_write);
	VezSetReadHandler(apache3_sound_read);
	VezClose();

	SekInit(0, 0x68000);
	SekOpen(0);
	SekMapMemory(Drv68KROM,			0x00000, 0x7ffff, MAP_ROM);
	SekMapMemory(DrvShareRAM,		0x80000, 0x83fff, MAP_RAM);
	SekMapMemory(DrvSprRAM,			0x90000, 0x93fff, MAP_RAM);
	SekMapMemory(DrvSprCtrl,		0x9a000, 0x9a3ff, MAP_RAM); // 0-1ff
	SekMapMemory(DrvGroundRAM,		0xd0000, 0xdffff, MAP_RAM);
	SekSetWriteWordHandler(0,		apache3_sub_write_word);
	SekSetWriteByteHandler(0,		apache3_sub_write_byte);
	SekSetReadWordHandler(0,		apache3_sub_read_word);
	SekSetReadByteHandler(0,		apache3_sub_read_byte);
	SekSetResetCallback(apache3_sub_reset_callback);
	SekClose();

	ZetInit(0);
	ZetOpen(0);
	ZetMapMemory(DrvZ80RAM,			0x0000, 0x1fff, MAP_RAM);
	ZetSetWriteHandler(apache3_road_write);
	ZetClose();

	ppi8255_init(1);

	BurnWatchdogInit(DrvDoReset, -1); // not used

	SoundInit();

	GenericTilesInit();
	GenericTilemapInit(0, TILEMAP_SCAN_ROWS, text_map_callback, 8, 8, 64, 64);
	GenericTilemapSetGfx(0, DrvTxtGfx, 3, 8, 8, 0x40000, 0x300, 0xf);
	GenericTilemapSetTransparent(0, 0);
	GenericTilemapSetScrollX(0, 24);

	DrvDoReset(1);

	return 0;
}

static INT32 Apache3Init()
{
	return Apache3CommonInit(0);
}

static INT32 Apache3aInit()
{
	return Apache3CommonInit(1);
}

static INT32 Roundup5Init()
{
	is_roundup5 = 1;
	sprite_color_base = 0x200;

	BurnAllocMemIndex();

	if (Roundup5LoadRoms()) return 1;

	BurnSetRefreshRate(6250000.0 / (400 * 272));

	VezInit(0, V30_TYPE);
	VezOpen(0);
	VezMapMemory(DrvV30RAM,			0x00000, 0x07fff, MAP_RAM);
	VezMapMemory(DrvTxtRAM,			0x08000, 0x0bfff, MAP_RAM);
	VezMapMemory(BurnPalRAM,		0x0f000, 0x0ffff, MAP_RAM);
	VezMapMemory(DrvV30ROM,			0x80000, 0xfffff, MAP_ROM);
	VezSetWriteHandler(roundup5_main_write_byte);
	VezSetWriteWordHandler(roundup5_main_write_word);
	VezSetReadHandler(roundup5_main_read_byte);
	VezSetReadWordHandler(roundup5_main_read);
	VezClose();

	SekInit(0, 0x68000);
	SekOpen(0);
	SekMapMemory(Drv68KROM,			0x00000, 0x7ffff, MAP_ROM);
	SekMapMemory(DrvShareRAM,		0x80000, 0x83fff, MAP_RAM);
	SekMapMemory(DrvSprRAM,			0x90000, 0x93fff, MAP_RAM);
	SekMapMemory(DrvSprCtrl,		0x9a000, 0x9a3ff, MAP_RAM); // 0-1ff
	SekMapMemory(DrvRoadCtrlRAM,	0xa0000, 0xa0fff, MAP_RAM);
	SekMapMemory(DrvRoadPixRAM,		0xb0000, 0xb0fff, MAP_RAM);
	SekMapMemory(DrvRoadColRAM,		0xc0000, 0xc0fff, MAP_RAM);
	SekSetWriteWordHandler(0,		roundup5_sub_write_word);
	SekSetWriteByteHandler(0,		roundup5_sub_write_byte);
	SekSetReadWordHandler(0,		roundup5_sub_read_word);
	SekSetReadByteHandler(0,		roundup5_sub_read_byte);
	SekClose();

	ZetInit(0);
	ZetOpen(0);
	ZetMapMemory(DrvSubROM,			0x0000, 0xdfff, MAP_ROM);
	ZetMapMemory(DrvSubRAM,			0xe000, 0xfeff, MAP_RAM);
	ZetSetWriteHandler(roundup5_sound_write);
	ZetSetReadHandler(roundup5_sound_read);
	ZetClose();

	ppi8255_init(1);
	ppi8255_set_read_ports(0, roundup5_ppi_a_read, roundup5_ppi_b_read, NULL);

	BurnWatchdogInit(DrvDoReset, 287); // MB3773, 5 seconds

	SoundInit();

	BurnShiftInit(SHIFT_POSITION_BOTTOM_RIGHT, SHIFT_COLOR_GREEN, 80);

	GenericTilesInit();
	GenericTilemapInit(0, TILEMAP_SCAN_ROWS, text_map_callback, 8, 8, 128, 64);
	GenericTilemapSetGfx(0, DrvTxtGfx, 3, 8, 8, 0x40000, 0, 0xf);
	GenericTilemapSetTransparent(0, 0);
	GenericTilemapSetScrollX(0, 24);

	DrvDoReset(1);

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	VezExit();
	SekExit();
	ZetExit();

	ppi8255_exit();
	BurnWatchdogExit();

	BurnYM2151Exit();
	MSM6295Exit(0);

	if (is_roundup5) BurnShiftExit();

	BurnFreeMemIndex();

	MSM6295ROM = NULL;
	Diag = ButtonToggle();
	is_roundup5 = 0;

	return 0;
}

static void Apache3PaletteUpdate()
{
	for (INT32 i = 0; i < 0x800; i++)
	{
		UINT16 p = read16(BurnPalRAM, i);
		UINT8 r = pal5bit(p >> 10);
		UINT8 g = pal5bit(p >>  5);
		UINT8 b = pal5bit(p >>  0);

		BurnPalette[i + 0x000] = BurnHighCol(r, g, b, 0);
		BurnPalette[i + 0x800] = BurnHighCol(r >> 1, g >> 1, b >> 1, 0); // shadow
	}
}

static void Roundup5PaletteUpdate()
{
	for (INT32 i = 0; i < 0x400; i++)
	{
		UINT16 p = (BurnPalRAM[i * 4 + 0] << 8) | BurnPalRAM[i * 4 + 2]; // 8-bit RAM on the low half of the bus

		BurnPalette[i] = BurnHighCol(pal5bit(p >> 10), pal5bit(p >> 5), pal5bit(p >> 0), 0);
	}
}

// screen position relative to the sprite's origin (16 fractional bits) -> position in the scaled sprite (40 fractional bits)
static inline void sprite_unrotate(INT32 slope, INT64 shrink, INT64 px, INT64 py, INT64 *ox, INT64 *oy)
{
	*ox = (px + ((slope * py) >> 8)) * shrink;
	*oy = (py - ((slope * px) >> 8)) * shrink;
}

// The rotation value is a signed 9-bit slope t (0x100 = 1.0). The chip maps the flipped and scaled sprite
// through [1 -t; t 1] about its origin, which turns it by atan(t) and enlarges it by sqrt(1 + t^2).
static void draw_sprite(INT32 index, INT32 color, INT32 sx, INT32 sy, INT32 scale, INT32 rotate, INT32 flipx, INT32 flipy, INT32 shadow_pass)
{
	const UINT8 *src0 = DrvSprROM[0] + (index * 4);
	const UINT8 *src1 = DrvSprROM[1] + (index * 4);

	const INT32 repeat = src0[3] & 0x80;
	const INT32 top = src0[0] & 0xf8;
	const INT32 lines = src0[2] | ((src0[3] & 1) << 8);
	const INT32 rows = (lines - top + 7) / 8;
	if (scale == 0 || rows <= 0) return;
	const INT32 bottom = top + rows * 8;

	// one run of tiles per row of 8 lines, taken from alternate banks
	INT32 run_left[64], run_right[64], run_base[64];
	INT32 width = 0;

	for (INT32 h = 0; h < rows; h++)
	{
		const UINT8 *entry = (h & 1) ? (src0 + 4 + (h / 2) * 4) : (src1 + (h / 2) * 4);

		run_left[h]  = entry[1] * 8;
		run_right[h] = run_left[h] + (entry[0] + 1) * 8;
		run_base[h]  = (entry[2] | (entry[3] << 8)) * 2;

		if (run_right[h] > width) width = run_right[h];
	}

	INT32 slope = (rotate & 0x100) ? (rotate - 0x200) : rotate;
	if (flipx) slope = -slope;
	const INT64 shrink = ((INT64)1 << 40) / (0x10000 + slope * slope); // 1 / (1 + t^2), 24 fractional bits

	// size of the scaled sprite. scale 0x80 is 1:1
	const INT32 scaled_top    = (top * scale) >> 7;
	const INT32 scaled_bottom = (bottom * scale + 0x7f) >> 7;
	INT32 scaled_right        = (width * scale + 0x7f) >> 7;

	if (repeat)
	{
		// repeated lines run on to the edge of the screen, find how far that is in the sprite
		for (INT32 i = 0; i < 4; i++)
		{
			INT64 zx, zy;
			sprite_unrotate(slope, shrink, (INT64)(((i & 1) ? nScreenWidth : 0) - sx) * 0x10000, (INT64)(((i & 2) ? nScreenHeight : 0) - sy) * 0x10000, &zx, &zy);
			INT32 r = (INT32)((flipx ? -zx : zx) >> 40) + 2;
			if (r > scaled_right) scaled_right = r;
		}
	}

	// screen bounds: rotate the corners of the scaled sprite (8 fractional bits)
	INT64 minx = 0, maxx = 0, miny = 0, maxy = 0;

	for (INT32 i = 0; i < 4; i++)
	{
		const INT32 cx = (i & 1) ? scaled_right : 0;
		const INT32 cy = (i & 2) ? scaled_bottom : scaled_top;
		const INT32 lx = flipx ? -cx : cx;
		const INT32 ly = flipy ? -cy : cy;
		const INT64 rx = (INT64)lx * 0x100 - (INT64)slope * ly;
		const INT64 ry = (INT64)slope * lx + (INT64)ly * 0x100;

		if (i == 0 || rx < minx) minx = rx;
		if (i == 0 || rx > maxx) maxx = rx;
		if (i == 0 || ry < miny) miny = ry;
		if (i == 0 || ry > maxy) maxy = ry;
	}

	INT32 x0 = sx + (INT32)(minx >> 8) - 1;
	INT32 x1 = sx + (INT32)(maxx >> 8) + 2;
	INT32 y0 = sy + (INT32)(miny >> 8) - 1;
	INT32 y1 = sy + (INT32)(maxy >> 8) + 2;

	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > nScreenWidth - 1) x1 = nScreenWidth - 1;
	if (y1 > nScreenHeight - 1) y1 = nScreenHeight - 1;
	if (x0 > x1 || y0 > y1) return;

	const UINT16 *clut = DrvSprClut + (color & 0xff) * 16;

	// moving one pixel along a scanline moves the same amount through the scaled sprite each time
	const INT64 step_x = shrink * 0x10000;
	const INT64 step_y = -((INT64)slope * 0x100) * shrink;

	for (INT32 y = y0; y <= y1; y++)
	{
		INT64 spr_x, spr_y;
		sprite_unrotate(slope, shrink, (INT64)(x0 - sx) * 0x10000 + 0x8000, (INT64)(y - sy) * 0x10000 + 0x8000, &spr_x, &spr_y);

		UINT16 *dst = pTransDraw + y * nScreenWidth;
		UINT8 *pri = pPrioDraw + y * nScreenWidth;
		INT32 last_dist_y = -1, line = 0, h = -1;

		for (INT32 x = x0; x <= x1; x++, spr_x += step_x, spr_y += step_y)
		{
			// distance from the origin in the scaled sprite, whichever way it is flipped
			const INT32 dist_x = flipx ? (INT32)(-(spr_x >> 40) - 1) : (INT32)(spr_x >> 40);
			const INT32 dist_y = flipy ? (INT32)(-(spr_y >> 40) - 1) : (INT32)(spr_y >> 40);
			if (dist_x < 0 || dist_y < 0) continue;

			if (dist_y != last_dist_y)
			{
				last_dist_y = dist_y;
				line = (dist_y << 7) / scale;
				h = (line >= top && line < bottom) ? ((line - top) >> 3) : -1;
			}
			if (h < 0) continue;

			INT32 col = (dist_x << 7) / scale;
			if (col < run_left[h]) continue;

			if (col >= run_right[h])
			{
				if (!repeat) continue;
				col = run_left[h] + (col - run_left[h]) % (run_right[h] - run_left[h]);
			}

			const INT32 tile = run_base[h] + ((col - run_left[h]) >> 3);
			const INT32 pxl = DrvSprGfx[tile & 1][((tile >> 1) % sprite_tile_count) * 0x40 + (line & 7) * 8 + (col & 7)];
			if (pxl == 0) continue;

			const UINT16 pen = clut[pxl]; // pen 0xff is a shadow

			if (shadow_pass) {
				pri[x] = (pen == 0xff) ? 1 : 0;
			} else if (pen != 0xff) {
				dst[x] = pen + sprite_color_base;
			}
		}
	}
}

static void draw_sprites(INT32 bank_reg, INT32 shadow_pass)
{
	// sprite data is double buffered
	INT32 bank = read16(DrvSprCtrl, bank_reg) & 0x1000;

	for (INT32 offs = bank; offs < bank + 0x800; offs += 6)
	{
		INT32 index = read16(DrvSprRAM, offs + 0);
		INT32 attr  = read16(DrvSprRAM, offs + 1);
		INT32 sx    = (INT16)read16(DrvSprRAM, offs + 2);
		INT32 sy    = (INT16)read16(DrvSprRAM, offs + 3);
		INT32 scale = read16(DrvSprRAM, offs + 4);
		INT32 rot   = read16(DrvSprRAM, offs + 5) & 0x1ff;

		if (index == 0xffff || scale == 0xffff) break; // end of list
		if (index >= 0x4000) continue;

		draw_sprite(index, attr >> 3, sx, sy, scale & 0x1ff, rot, attr & 0x8000, attr & 0x4000, shadow_pass);
	}
}

static inline INT32 acc24(UINT16 hi, UINT16 lo)
{
	return (INT32)(((UINT32)hi << 16) | ((lo & 0xff) << 8)) >> 8;
}

// 12 words are written per frame to the TZ2213 accumulators. The horizontal and ground accumulators have 8 fractional
// bits and are stepped per pixel and per line. The ground accumulator is the distance below the horizon, which picks a
// row of the ground pattern (512 x 256, 2 bits per pixel, mirrored about the centre). Above the horizon it goes negative
// and picks the sky gradient.
static void apache3_draw_ground()
{
	const INT32 h0   = (INT32)(((UINT32)rotate_ctrl[0] << 24) | (rotate_ctrl[4] << 8)) >> 8;
	const INT32 g0   = acc24(rotate_ctrl[9], rotate_ctrl[10]);
	const INT32 h_dx = (INT16)rotate_ctrl[2];
	const INT32 h_dy = (INT16)rotate_ctrl[6];
	const INT32 g_dx = (INT16)rotate_ctrl[8];
	const INT32 g_dy = (INT16)rotate_ctrl[11];

	for (INT32 y = 0; y < nScreenHeight; y++)
	{
		UINT16 *dst = pTransDraw + y * nScreenWidth;
		UINT8 *pri = pPrioDraw + y * nScreenWidth;
		INT32 h = h0 + y * h_dy;
		INT32 g = g0 + y * g_dy;

		for (INT32 x = 0; x < nScreenWidth; x++, h += h_dx, g += g_dx)
		{
			INT32 row = g >> 8;
			INT32 pen;

			if (row < 0)
			{
				pen = 0x100 + ((row < -0x80) ? 0 : (row + 0x80));
			}
			else
			{
				if (row > 0xff) row = 0xff;

				INT32 hval = (h >> 8) + DrvRoadXRAM[row];
				INT32 side = hval & 0x800;
				if (side) hval = ~hval;
				hval &= 0x7ff;

				INT32 pxl = 0;
				if (hval < 0x200) {
					pxl = (read16(DrvGroundRAM, (row << 7) | (hval >> 2)) >> ((hval & 3) * 2)) & 3;
				}

				INT32 stripe = ((DrvRoadPROM[row] + road_z) >> 5) & 3;

				pen = 0x200 + (side ? 0x10 : 0) + (pxl << 2) + stripe;
			}

			dst[x] = pen + (pri[x] ? 0x800 : 0);
		}
	}
}

// Each line of the road has two sets of 128 pixels that can be positioned and scaled on the x axis. The second set is used
// for forks and tunnels, and has its own palette bank. 4 words per line, 2 banks:
//  0 - position of set 1, 13.3 signed
//  1 - scale, 5.11 (byte swapped)
//  2 - position of set 2 relative to set 1, 13.3 signed
//  3 - unknown
static void roundup5_draw_road()
{
	if ((read16(DrvVidRegs, 1) & 1) == 0) return; // enable?

	const INT32 bank = (road_vregs & 0x10) ? 0x400 : 0;
	INT32 y = 256 - ((read16(DrvVidRegs, 5) >> 8) + road_yclip);

	for (INT32 line = 0; y < nScreenHeight; y++, line++)
	{
		if (y < 0) continue;

		const INT32 offs   = bank + y * 4;
		const UINT16 shift = read16(DrvRoadCtrlRAM, offs + 0);
		const UINT16 zoom  = read16(DrvRoadCtrlRAM, offs + 1);
		const UINT16 shift2= read16(DrvRoadCtrlRAM, offs + 2);
		const INT32 step   = (INT16)((zoom << 8) | (zoom >> 8));

		const INT32 color  = (read16(DrvRoadColRAM, (line / 8) & 0x7ff) >> (line & 7)) & 1;
		const INT32 base   = 0x140 + color * 0x10;

		const INT32 start1 = step ? ((-(INT16)shift * 256) + 0x80) / step : 0x10000;
		const INT32 start2 = step ? ((-(INT16)(shift + shift2) * 256) + 0x80) / step : 0x10000;

		// pixels outside of both sets take the edge pen of the outermost set on that side
		const INT32 set2_left = start2 < start1;
		const INT32 left_pen  = set2_left ? ((read16(DrvRoadPixRAM, 0x200) & 0xf) + 0x20) : (read16(DrvRoadPixRAM, 0x000) & 0xf);
		const INT32 right_pen = set2_left ? (read16(DrvRoadPixRAM, 0x07f) & 0xf) : ((read16(DrvRoadPixRAM, 0x27f) & 0xf) + 0x20);
		const INT32 mid_pen   = (read16(DrvRoadPixRAM, 0x080) & 0xf) + 0x20;

		UINT16 *dst = pTransDraw + y * nScreenWidth;
		UINT8 *pri = pPrioDraw + y * nScreenWidth;

		for (INT32 x = 0; x < nScreenWidth; x++)
		{
			const INT64 pos1 = ((INT64)(x - start1) * step) >> 11;
			const INT64 pos2 = ((INT64)(x - start2) * step) >> 11;
			const INT32 in1 = pos1 >= 0 && pos1 < 0x80;
			const INT32 in2 = pos2 >= 0 && pos2 < 0x80;
			INT32 pen;

			if (in1 || in2)
			{
				const INT32 pen1 = in1 ? (read16(DrvRoadPixRAM, (INT32)pos1) & 0xf) : -1;
				const INT32 pen2 = in2 ? (read16(DrvRoadPixRAM, (INT32)pos2 + 0x200) & 0xf) : -1;

				// where the sets overlap, the higher pen wins so that the two roads merge
				pen = (pen2 > pen1) ? (pen2 + 0x20) : pen1;
			}
			else if (x < start1 && x < start2)
			{
				pen = left_pen;
			}
			else if (x >= start1 && x >= start2)
			{
				pen = right_pen;
			}
			else
			{
				pen = mid_pen;
			}

			dst[x] = base + pen + (pri[x] ? 0x200 : 0);
		}
	}
}

// two bitmap layers, the back one is 512 x 128 and the front one 512 x 64
static void roundup5_draw_landscape(INT32 front)
{
	const UINT8 *src   = DrvGfxRAM[1] + (front ? 0x18000 : 0x10000);
	const INT32 scrollx= front ? bg_scrollx : read16(DrvVidRegs, 6);
	const INT32 starty = 0x180 - (bg_scrolly & 0x1ff) + (front ? 64 : 0);
	const INT32 height = front ? 64 : 128;
	const INT32 color  = front ? 0x100 : 0x110;

	for (INT32 y = 0; y < height; y++)
	{
		const INT32 sy = starty + y;
		if (sy < 0 || sy >= nScreenHeight) continue;

		UINT16 *dst = pTransDraw + sy * nScreenWidth;
		UINT8 *pri = pPrioDraw + sy * nScreenWidth;

		for (INT32 x = 0; x < nScreenWidth; x++)
		{
			const INT32 sx = (scrollx + x) & 0x1ff;
			const INT32 pxl = (src[y * 0x100 + (sx >> 1)] >> ((sx & 1) * 4)) & 0xf;

			if (pxl) dst[x] = color + pxl + (pri[x] ? 0x200 : 0);
		}
	}
}

static INT32 Apache3Draw()
{
	Apache3PaletteUpdate(); // palette is mapped straight to the V30
	BurnRecalc = 0;

	BurnTransferClear(0);

	if (nSpriteEnable & 1) draw_sprites(0x20, 1);
	if (nBurnLayer & 1) apache3_draw_ground();
	if (nSpriteEnable & 2) draw_sprites(0x20, 0);
	if (nBurnLayer & 2) GenericTilemapDraw(0, 0, 0);

	BurnTransferCopy(BurnPalette);

	return 0;
}

static INT32 Roundup5Draw()
{
	Roundup5PaletteUpdate(); // palette is mapped straight to the V30
	BurnRecalc = 0;

	GenericTilemapSetScrollY(0, ((((crtc_regs[0x0c] << 8) | crtc_regs[0x0d]) & 0x3fff) >> 4) | crtc_regs[0x1d]);

	BurnTransferClear(0x180);

	// Pixels under a shadow sprite take their color from the second half of the palette. In a tunnel the game puts the
	// scenery colors there, so that the tunnel mouth (a shadow sprite) reveals the scenery beyond it.

	// The flash that happens after entering the cave -is PCB accurate!-  (dink)

	if (nSpriteEnable & 1) draw_sprites(0xe0, 1);

	for (INT32 i = 0; i < nScreenWidth * nScreenHeight; i++) {
		if (pPrioDraw[i]) pTransDraw[i] += 0x200;
	}

	if (nBurnLayer & 1) roundup5_draw_landscape(0);
	if (nBurnLayer & 2) roundup5_draw_landscape(1);
	if (nBurnLayer & 4) roundup5_draw_road();

	const INT32 text_first = control_word & 0x80; // map screen

	if (text_first && (nBurnLayer & 8)) GenericTilemapDraw(0, 0, 0);
	if (nSpriteEnable & 2) draw_sprites(0xe0, 0);
	if (!text_first && (nBurnLayer & 8)) GenericTilemapDraw(0, 0, 0);

	BurnTransferCopy(BurnPalette);
	BurnShiftRender();

	return 0;
}

static void roundup5_wheel_update()
{
	static const UINT8 lock[8] = { 0x40, 0x15, 0x18, 0x1d, 0x26, 0x2b, 0x30, 0x22 }; // from the Z80 rom, selected with SW3:2-4
	const INT32 max_step = 0x20;

	// wheel needs to stay centered for 100 frames after reset
	if (wheel_hold > 0) {
		wheel_hold--;
		return;
	}

	INT32 target = ((ProcessAnalog(Analog[0], 0, INPUT_DEADZONE, 0x00, 0xff) - 0x80) * lock[DrvDips[2] >> 5] * 4) / 0x7f;
	INT32 step = target - wheel_count;

	if (step >  max_step) step =  max_step;
	if (step < -max_step) step = -max_step;

	wheel_count += step;
}

static INT32 Apache3Frame()
{
	if (DrvReset) {
		DrvDoReset(1);
	}

	{
		Diag.Toggle(DrvJoy1[0]);

		DrvInputs[0] = 0xff;
		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
		}

		AnalogVal[0] = ProcessAnalog(Analog[0], 0, INPUT_DEADZONE, 0x00, 0xff);
		AnalogVal[1] = ProcessAnalog(Analog[1], 0, INPUT_DEADZONE, 0x00, 0xff);
		AnalogVal[2] = ProcessAnalog(Analog[2], 0, INPUT_DEADZONE, 0x00, 0xff);
		if (DrvJoy3[0]) AnalogVal[2] = 0xff; // faster
		if (DrvJoy3[1]) AnalogVal[2] = 0x00; // slower
	}

	VezNewFrame();
	SekNewFrame();
	ZetNewFrame();

	INT32 nInterleave = 280;
	// 400 x 280 clocks per frame @ 6.25mhz
	INT32 nCyclesTotal[4] = { 8000000 / 6250 * 112, 12500000 / 6250 * 112, 6250000 / 6250 * 112, 8000000 / 6250 * 112 };
	INT32 nCyclesDone[4] = { nExtraCycles[0], nExtraCycles[1], nExtraCycles[2], 0 };

	for (INT32 i = 0; i < nInterleave; i++)
	{
		if (i == 0) {
			VezSetIRQLineAndVector(0, 0, 0xc8 / 4, CPU_IRQSTATUS_NONE);
		}

		if (i == 240) {
			if (pBurnDraw) {
				BurnDrvRedraw();
			}

			VezSetIRQLineAndVector(0, 0, 0xc8 / 4, CPU_IRQSTATUS_ACK);
			SekSetIRQLine(0, 4, CPU_IRQSTATUS_AUTO);
			ZetSetIRQLine(0, 0, CPU_IRQSTATUS_HOLD);
		}

		VezOpen(0);
		CPU_RUN(0, Vez);
		VezClose();

		SekOpen(0);
		CPU_RUN(1, Sek);
		SekClose();

		ZetOpen(0);
		CPU_RUN(2, Zet);
		ZetClose();

		VezOpen(1);
		CPU_RUN_TIMER(3);
		VezClose();
	}

	nExtraCycles[0] = nCyclesDone[0] - nCyclesTotal[0];
	nExtraCycles[1] = nCyclesDone[1] - nCyclesTotal[1];
	nExtraCycles[2] = nCyclesDone[2] - nCyclesTotal[2];

	ym2151_busy = (ym2151_busy > nCyclesTotal[3]) ? (ym2151_busy - nCyclesTotal[3]) : 0;

	if (pBurnSoundOut) {
		BurnYM2151Render(pBurnSoundOut, nBurnSoundLen);
		MSM6295Render(0, pBurnSoundOut, nBurnSoundLen);
	}

	return 0;
}

static INT32 Roundup5Frame()
{
	BurnWatchdogUpdate();

	if (DrvReset) {
		DrvDoReset(1);
	}

	{
		Diag.Toggle(DrvJoy2[0]);

		DrvInputs[0] = 0xff;
		DrvInputs[1] = DrvDips[2] | 0x0f;
		for (INT32 i = 0; i < 8; i++) {
			if (i != 3) DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			if (i <= 3) DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
		}

		if (!BurnShiftInputCheckToggle(DrvJoy1[3])) { // low gear pulls the line low
			DrvInputs[0] ^= 0x08;
		}

		roundup5_wheel_update();
	}

	VezNewFrame();
	SekNewFrame();
	ZetNewFrame();

	INT32 nInterleave = 272;
	// 400 x 272 clocks per frame @ 6.25mhz
	INT32 nCyclesTotal[3] = { 8000000 / 6250 * 1088 / 10, 12500000 / 6250 * 1088 / 10, 4000000 / 6250 * 1088 / 10 };
	INT32 nCyclesDone[3] = { nExtraCycles[0], nExtraCycles[1], 0 };

	ZetOpen(0);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		if (i == 0) {
			VezSetIRQLineAndVector(0, 0, 0xc8 / 4, CPU_IRQSTATUS_NONE);
		}

		if (i == 240) {
			if (pBurnDraw) {
				BurnDrvRedraw();
			}

			VezSetIRQLineAndVector(0, 0, 0xc8 / 4, CPU_IRQSTATUS_ACK);
		}

		VezOpen(0);
		CPU_RUN(0, Vez);
		VezClose();

		SekOpen(0);
		CPU_RUN(1, Sek);
		SekClose();

		CPU_RUN_TIMER(2);
	}

	ZetClose();

	nExtraCycles[0] = nCyclesDone[0] - nCyclesTotal[0];
	nExtraCycles[1] = nCyclesDone[1] - nCyclesTotal[1];

	ym2151_busy = (ym2151_busy > nCyclesTotal[2]) ? (ym2151_busy - nCyclesTotal[2]) : 0;

	if (pBurnSoundOut) {
		BurnYM2151Render(pBurnSoundOut, nBurnSoundLen);
		MSM6295Render(0, pBurnSoundOut, nBurnSoundLen);
	}

	return 0;
}

static INT32 DrvScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin != NULL) {
		*pnMin = 0x029744;
	}

	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");
	}

	if ((nAction & ACB_NVRAM) && !is_roundup5) {
		ScanVar(DrvNVRAM, 0x4000, "NV RAM");
	}

	if (nAction & ACB_DRIVER_DATA) {
		VezScan(nAction);
		SekScan(nAction);
		ZetScan(nAction);

		ppi8255_scan();
		BurnWatchdogScan(nAction);

		BurnYM2151Scan(nAction, pnMin);
		MSM6295Scan(nAction, pnMin);

		if (is_roundup5) BurnShiftScan(nAction);

		Diag.Scan();

		SCAN_VAR(control_word);
		SCAN_VAR(last_control);
		SCAN_VAR(crtc_address);
		SCAN_VAR(crtc_regs);
		SCAN_VAR(rotate_ctrl);
		SCAN_VAR(rotate_idx);
		SCAN_VAR(road_z);
		SCAN_VAR(adc_channel);
		SCAN_VAR(wheel_count);
		SCAN_VAR(wheel_hold);
		SCAN_VAR(ym2151_busy);
		SCAN_VAR(bg_scrollx);
		SCAN_VAR(bg_scrolly);
		SCAN_VAR(road_yclip);
		SCAN_VAR(road_vregs);
		SCAN_VAR(nExtraCycles);
	}

	if ((nAction & ACB_WRITE) && is_roundup5) {
		for (INT32 i = 0; i < 0x8000; i++) {
			expand_text_row(i);
		}
	}

	return 0;
}

// Apache 3 (rev F)

static struct BurnRomInfo apache3RomDesc[] = {
	{ "ap-25f.125",	0x010000, 0x3c7530f4,  1 | BRF_PRG | BRF_ESS },	//  0 V30 Code
	{ "ap-26f.133",	0x010000, 0x2955997f,  1 | BRF_PRG | BRF_ESS },	//  1
	{ "ap-23f.110",	0x010000, 0xd7077149,  1 | BRF_PRG | BRF_ESS },	//  2
	{ "ap-24f.118",	0x010000, 0x0bdef11b,  1 | BRF_PRG | BRF_ESS },	//  3

	{ "ap-19c.80",	0x010000, 0x0908e468,  2 | BRF_PRG | BRF_ESS },	//  4 68K Code
	{ "ap-21c.97",	0x010000, 0x38a056fb,  2 | BRF_PRG | BRF_ESS },	//  5
	{ "ap-20a.89",	0x020000, 0x92d24b5e,  2 | BRF_PRG | BRF_ESS },	//  6
	{ "ap-22a.105",	0x020000, 0xa8458a92,  2 | BRF_PRG | BRF_ESS },	//  7

	{ "ap-27d.151",	0x010000, 0x294b4d79,  3 | BRF_PRG | BRF_ESS },	//  8 V20 Code

	{ "ap-00c.15",	0x020000, 0xad1ddc2b,  4 | BRF_GRA },			//  9 Sprites (Low)
	{ "ap-01c.22",	0x020000, 0x6286ff00,  4 | BRF_GRA },			// 10
	{ "ap-04c.58",	0x020000, 0xdc6d55e4,  4 | BRF_GRA },			// 11
	{ "ap-05c.65",	0x020000, 0x2e6e495f,  4 | BRF_GRA },			// 12
	{ "ap-02c.34",	0x020000, 0xaf4ee7cb,  4 | BRF_GRA },			// 13
	{ "ap-03c.46",	0x020000, 0x60ab495c,  4 | BRF_GRA },			// 14
	{ "ap-06c.71",	0x020000, 0x0ea90e55,  4 | BRF_GRA },			// 15
	{ "ap-07c.75",	0x020000, 0xba685543,  4 | BRF_GRA },			// 16

	{ "ap-08c.14",	0x020000, 0x6437b580,  5 | BRF_GRA },			// 17 Sprites (High)
	{ "ap-09c.21",	0x020000, 0x54d18ef9,  5 | BRF_GRA },			// 18
	{ "ap-12c.57",	0x020000, 0xf95cf5cf,  5 | BRF_GRA },			// 19
	{ "ap-13c.64",	0x020000, 0x67a248c3,  5 | BRF_GRA },			// 20
	{ "ap-10c.33",	0x020000, 0x74418df4,  5 | BRF_GRA },			// 21
	{ "ap-11c.45",	0x020000, 0x195bf78e,  5 | BRF_GRA },			// 22
	{ "ap-14c.70",	0x020000, 0x58f7fe16,  5 | BRF_GRA },			// 23
	{ "ap-15c.74",	0x020000, 0x1ffd5496,  5 | BRF_GRA },			// 24

	{ "ap-18d.73",	0x008000, 0x55e664bf,  6 | BRF_GRA },			// 25 Characters
	{ "ap-17d.68",	0x008000, 0x6199afe4,  6 | BRF_GRA },			// 26
	{ "ap-16d.63",	0x008000, 0xf115656d,  6 | BRF_GRA },			// 27

	{ "ap-28c.171",	0x020000, 0xb349f0c2,  7 | BRF_SND },			// 28 MSM6295 Samples
	{ "ap-29c.176",	0x010000, 0xb38fced3,  7 | BRF_SND },			// 29

	{ "am27s29.ic41",	0x000200, 0xc981f1e0,  8 | BRF_GRA },			// 30 Road Stripe PROM
};

STD_ROM_PICK(apache3)
STD_ROM_FN(apache3)

struct BurnDriver BurnDrvApache3 = {
	"apache3", NULL, NULL, NULL, "1988",
	"Apache 3 (rev F)\0", NULL, "Tatsumi", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, apache3RomInfo, apache3RomName, NULL, NULL, NULL, NULL, Apache3InputInfo, Apache3DIPInfo,
	Apache3Init, DrvExit, Apache3Frame, Apache3Draw, DrvScan, &BurnRecalc, 0x1000,
	320, 240, 4, 3
};

// Apache 3 (rev E)

static struct BurnRomInfo apache3aRomDesc[] = {
	{ "ap-25c.125",	0x010000, 0x7bc496a6,  1 | BRF_PRG | BRF_ESS },	//  0 V30 Code
	{ "ap-26c.133",	0x010000, 0x9393a470,  1 | BRF_PRG | BRF_ESS },	//  1
	{ "ap-23e.110",	0x010000, 0x3e465b8e,  1 | BRF_PRG | BRF_ESS },	//  2
	{ "ap-24e.118",	0x010000, 0x1ef746f2,  1 | BRF_PRG | BRF_ESS },	//  3

	{ "ap-19c.80",	0x010000, 0x0908e468,  2 | BRF_PRG | BRF_ESS },	//  4 68K Code
	{ "ap-21c.97",	0x010000, 0x38a056fb,  2 | BRF_PRG | BRF_ESS },	//  5
	{ "ap-20a.89",	0x020000, 0x92d24b5e,  2 | BRF_PRG | BRF_ESS },	//  6
	{ "ap-22a.105",	0x020000, 0xa8458a92,  2 | BRF_PRG | BRF_ESS },	//  7

	{ "ap-27d.151",	0x010000, 0x294b4d79,  3 | BRF_PRG | BRF_ESS },	//  8 V20 Code

	{ "ap-00c.15",	0x020000, 0xad1ddc2b,  4 | BRF_GRA },			//  9 Sprites (Low)
	{ "ap-01c.22",	0x020000, 0x6286ff00,  4 | BRF_GRA },			// 10
	{ "ap-04c.58",	0x020000, 0xdc6d55e4,  4 | BRF_GRA },			// 11
	{ "ap-05c.65",	0x020000, 0x2e6e495f,  4 | BRF_GRA },			// 12
	{ "ap-02c.34",	0x020000, 0xaf4ee7cb,  4 | BRF_GRA },			// 13
	{ "ap-03c.46",	0x020000, 0x60ab495c,  4 | BRF_GRA },			// 14
	{ "ap-06c.71",	0x020000, 0x0ea90e55,  4 | BRF_GRA },			// 15
	{ "ap-07c.75",	0x020000, 0xba685543,  4 | BRF_GRA },			// 16

	{ "ap-08c.14",	0x020000, 0x6437b580,  5 | BRF_GRA },			// 17 Sprites (High)
	{ "ap-09c.21",	0x020000, 0x54d18ef9,  5 | BRF_GRA },			// 18
	{ "ap-12c.57",	0x020000, 0xf95cf5cf,  5 | BRF_GRA },			// 19
	{ "ap-13c.64",	0x020000, 0x67a248c3,  5 | BRF_GRA },			// 20
	{ "ap-10c.33",	0x020000, 0x74418df4,  5 | BRF_GRA },			// 21
	{ "ap-11c.45",	0x020000, 0x195bf78e,  5 | BRF_GRA },			// 22
	{ "ap-14c.70",	0x020000, 0x58f7fe16,  5 | BRF_GRA },			// 23
	{ "ap-15c.74",	0x020000, 0x1ffd5496,  5 | BRF_GRA },			// 24

	{ "ap-18e.73",	0x010000, 0xd7861a26,  6 | BRF_GRA },			// 25 Characters
	{ "ap-16e.63",	0x010000, 0xd3251965,  6 | BRF_GRA },			// 26
	{ "ap-17e.68",	0x008000, 0x4509c2ed,  6 | BRF_GRA },			// 27

	{ "ap-28c.171",	0x020000, 0xb349f0c2,  7 | BRF_SND },			// 28 MSM6295 Samples
	{ "ap-29c.176",	0x010000, 0xb38fced3,  7 | BRF_SND },			// 29

	{ "am27s29.ic41",	0x000200, 0xc981f1e0,  8 | BRF_GRA },			// 30 Road Stripe PROM
};

STD_ROM_PICK(apache3a)
STD_ROM_FN(apache3a)

struct BurnDriver BurnDrvApache3a = {
	"apache3a", "apache3", NULL, NULL, "1988",
	"Apache 3 (rev E)\0", NULL, "Tatsumi", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, apache3aRomInfo, apache3aRomName, NULL, NULL, NULL, NULL, Apache3InputInfo, Apache3DIPInfo,
	Apache3aInit, DrvExit, Apache3Frame, Apache3Draw, DrvScan, &BurnRecalc, 0x1000,
	320, 240, 4, 3
};

// Apache 3 (Kana Corporation license, rev G)

static struct BurnRomInfo apache3bRomDesc[] = {
	{ "ap-25c.125",	0x010000, 0x7bc496a6,  1 | BRF_PRG | BRF_ESS },	//  0 V30 Code
	{ "ap-26c.133",	0x010000, 0x9393a470,  1 | BRF_PRG | BRF_ESS },	//  1
	{ "ap-23g.110",	0x010000, 0x0ab485e4,  1 | BRF_PRG | BRF_ESS },	//  2
	{ "ap-24g.118",	0x010000, 0x6348e196,  1 | BRF_PRG | BRF_ESS },	//  3

	{ "ap-19c.80",	0x010000, 0x0908e468,  2 | BRF_PRG | BRF_ESS },	//  4 68K Code
	{ "ap-21c.97",	0x010000, 0x38a056fb,  2 | BRF_PRG | BRF_ESS },	//  5
	{ "ap-20a.89",	0x020000, 0x92d24b5e,  2 | BRF_PRG | BRF_ESS },	//  6
	{ "ap-22a.105",	0x020000, 0xa8458a92,  2 | BRF_PRG | BRF_ESS },	//  7

	{ "ap-27d.151",	0x010000, 0x294b4d79,  3 | BRF_PRG | BRF_ESS },	//  8 V20 Code

	{ "ap-00c.15",	0x020000, 0xad1ddc2b,  4 | BRF_GRA },			//  9 Sprites (Low)
	{ "ap-01c.22",	0x020000, 0x6286ff00,  4 | BRF_GRA },			// 10
	{ "ap-04c.58",	0x020000, 0xdc6d55e4,  4 | BRF_GRA },			// 11
	{ "ap-05c.65",	0x020000, 0x2e6e495f,  4 | BRF_GRA },			// 12
	{ "ap-02c.34",	0x020000, 0xaf4ee7cb,  4 | BRF_GRA },			// 13
	{ "ap-03c.46",	0x020000, 0x60ab495c,  4 | BRF_GRA },			// 14
	{ "ap-06c.71",	0x020000, 0x0ea90e55,  4 | BRF_GRA },			// 15
	{ "ap-07c.75",	0x020000, 0xba685543,  4 | BRF_GRA },			// 16

	{ "ap-08c.14",	0x020000, 0x6437b580,  5 | BRF_GRA },			// 17 Sprites (High)
	{ "ap-09c.21",	0x020000, 0x54d18ef9,  5 | BRF_GRA },			// 18
	{ "ap-12c.57",	0x020000, 0xf95cf5cf,  5 | BRF_GRA },			// 19
	{ "ap-13c.64",	0x020000, 0x67a248c3,  5 | BRF_GRA },			// 20
	{ "ap-10c.33",	0x020000, 0x74418df4,  5 | BRF_GRA },			// 21
	{ "ap-11c.45",	0x020000, 0x195bf78e,  5 | BRF_GRA },			// 22
	{ "ap-14c.70",	0x020000, 0x58f7fe16,  5 | BRF_GRA },			// 23
	{ "ap-15c.74",	0x020000, 0x1ffd5496,  5 | BRF_GRA },			// 24

	{ "ap-18e.73",	0x010000, 0xd7861a26,  6 | BRF_GRA },			// 25 Characters
	{ "ap-16e.63",	0x010000, 0xd3251965,  6 | BRF_GRA },			// 26
	{ "ap-17e.68",	0x008000, 0x4509c2ed,  6 | BRF_GRA },			// 27

	{ "ap-28c.171",	0x020000, 0xb349f0c2,  7 | BRF_SND },			// 28 MSM6295 Samples
	{ "ap-29c.176",	0x010000, 0xb38fced3,  7 | BRF_SND },			// 29

	{ "am27s29.ic41",	0x000200, 0xc981f1e0,  8 | BRF_GRA },			// 30 Road Stripe PROM
};

STD_ROM_PICK(apache3b)
STD_ROM_FN(apache3b)

struct BurnDriver BurnDrvApache3b = {
	"apache3b", "apache3", NULL, NULL, "1988",
	"Apache 3 (Kana Corporation license, rev G)\0", NULL, "Tatsumi (Kana Corporation license)", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, apache3bRomInfo, apache3bRomName, NULL, NULL, NULL, NULL, Apache3InputInfo, Apache3DIPInfo,
	Apache3aInit, DrvExit, Apache3Frame, Apache3Draw, DrvScan, &BurnRecalc, 0x1000,
	320, 240, 4, 3
};

// Round Up 5 - Super Delta Force

static struct BurnRomInfo roundup5RomDesc[] = {
	{ "ru-23s",		0x020000, 0x2dc8c521,  1 | BRF_PRG | BRF_ESS },	//  0 V30 Code
	{ "ru-26s",		0x020000, 0x1e16b531,  1 | BRF_PRG | BRF_ESS },	//  1
	{ "ru-22t",		0x020000, 0x9611382e,  1 | BRF_PRG | BRF_ESS },	//  2
	{ "ru-25t",		0x020000, 0xb6cd0f2d,  1 | BRF_PRG | BRF_ESS },	//  3

	{ "ru-20s",		0x020000, 0xc5524558,  2 | BRF_PRG | BRF_ESS },	//  4 68K Code
	{ "ru-18s",		0x020000, 0x163ef03d,  2 | BRF_PRG | BRF_ESS },	//  5
	{ "ru-21s",		0x020000, 0xb9f91b70,  2 | BRF_PRG | BRF_ESS },	//  6
	{ "ru-19s",		0x020000, 0xe3953800,  2 | BRF_PRG | BRF_ESS },	//  7

	{ "ru-28d",		0x010000, 0xdf36c6c5,  3 | BRF_PRG | BRF_ESS },	//  8 Z80 Code

	{ "ru-00b",		0x020000, 0x388a0647,  4 | BRF_GRA },			//  9 Sprites (Low)
	{ "ru-02b",		0x020000, 0xeff33945,  4 | BRF_GRA },			// 10
	{ "ru-04b",		0x020000, 0x40fda247,  4 | BRF_GRA },			// 11
	{ "ru-06b",		0x020000, 0xcd2484f3,  4 | BRF_GRA },			// 12
	{ "ru-01b",		0x010000, 0x5e91f401,  4 | BRF_GRA },			// 13
	{ "ru-03b",		0x010000, 0x2fb109de,  4 | BRF_GRA },			// 14
	{ "ru-05b",		0x010000, 0x23dd10e1,  4 | BRF_GRA },			// 15
	{ "ru-07b",		0x010000, 0xbb40f46e,  4 | BRF_GRA },			// 16

	{ "ru-08b",		0x020000, 0x01729e3c,  5 | BRF_GRA },			// 17 Sprites (High)
	{ "ru-10b",		0x020000, 0xcd2357a7,  5 | BRF_GRA },			// 18
	{ "ru-12b",		0x020000, 0xca63b1f8,  5 | BRF_GRA },			// 19
	{ "ru-14b",		0x020000, 0xdde79bfc,  5 | BRF_GRA },			// 20
	{ "ru-09b",		0x010000, 0x629ac0a6,  5 | BRF_GRA },			// 21
	{ "ru-11b",		0x010000, 0xfe3fbf53,  5 | BRF_GRA },			// 22
	{ "ru-13b",		0x010000, 0xd0f6e747,  5 | BRF_GRA },			// 23
	{ "ru-15b",		0x010000, 0x6ee6b22e,  5 | BRF_GRA },			// 24

	{ "ru-17b",		0x020000, 0x82391b47,  6 | BRF_SND },			// 25 MSM6295 Samples
	{ "ru-16b",		0x010000, 0x374fe170,  6 | BRF_SND },			// 26
};

STD_ROM_PICK(roundup5)
STD_ROM_FN(roundup5)

struct BurnDriver BurnDrvRoundup5 = {
	"roundup5", NULL, NULL, NULL, "1989",
	"Round Up 5 - Super Delta Force\0", NULL, "Tatsumi", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_RACING, 0,
	NULL, roundup5RomInfo, roundup5RomName, NULL, NULL, NULL, NULL, Roundup5InputInfo, Roundup5DIPInfo,
	Roundup5Init, DrvExit, Roundup5Frame, Roundup5Draw, DrvScan, &BurnRecalc, 0x400,
	320, 240, 4, 3
};
