// FinalBurn Neo Zaccaria Laser Battle / Lazarian / Cat and Mouse driver module
// Based on MAME driver by Vas Crabb

#include "tiles_generic.h"
#include "s2650_intf.h"
#include "m6800_intf.h"
#include "s2636.h"
#include "6821pia.h"
#include "ay8910.h"
#include "rescap.h"
#include "stream.h"
#include "burn_pal.h"
#include "bitswap.h"
#include "dtimer.h"

static UINT8 *AllMem;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *MemEnd;
static UINT8 *DrvMainROM;
static UINT8 *DrvSndROM;
static UINT8 *DrvGfxROM[2];
static UINT8 *DrvGfxExp;
static UINT8 *DrvPLA;
static UINT8 *DrvMixTable;
static UINT8 *DrvBitmap;
static UINT8 *DrvMainRAM;
static UINT8 *DrvBgRAM;
static UINT8 *DrvEffRAM;
static UINT8 *DrvSndRAM;

static UINT32 *DrvPalette;
static UINT8 DrvRecalc;

static INT32 is_catnmous;
static UINT8 eff2_mask;

static UINT8 input_mux;
static UINT8 cnt_eff;
static UINT8 cnt_nav;
static UINT8 sprite_x;
static UINT8 sprite_y;
static UINT8 sprite_bank;
static UINT8 flipscreen;
static UINT8 csound1;
static UINT8 csound2;
static INT32 vblank;
static INT32 scanline;
static INT32 next_line;
static INT32 bg_dirty;

// laserbat sound
static UINT32 organ_keys;
static INT32 organ_count[2][13];
static UINT32 organ_out[2];
static Stream stream;

// catnmous sound
static UINT8 sound_command;
static UINT8 sound_porta;
static INT32 sound_porta_pos;
static dtimer sound_timer;

static INT32 nExtraCycles[2];

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[8];
static UINT8 DrvDips[3];
static UINT8 DrvInputs[3];
static UINT8 DrvReset;

#define XTAL_MAIN		14318181
#define MAIN_CLOCK		(XTAL_MAIN / 4)
#define SOUND_CLOCK		(3579545 / 4)
#define TOTAL_LINES		312
#define FIRST_LINE		8
#define LAST_LINE		255
#define SCREEN_WIDTH	246
#define SCREEN_HEIGHT	(LAST_LINE - FIRST_LINE)
#define ORGAN_RATE		125000

static struct BurnInputInfo LaserbatInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy2 + 6,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 0,	"p1 start"	},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy3 + 6,	"p1 up"		},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy3 + 7,	"p1 down"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy3 + 4,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy3 + 5,	"p1 right"	},
	{"P1 Fire Left",	BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 1"	},
	{"P1 Fire Right",	BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 2"	},
	{"P1 Fire Up",		BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 3"	},
	{"P1 Fire Down",	BIT_DIGITAL,	DrvJoy1 + 7,	"p1 fire 4"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 2,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy1 + 1,	"p2 start"	},
	{"P2 Up",			BIT_DIGITAL,	DrvJoy3 + 2,	"p2 up"		},
	{"P2 Down",			BIT_DIGITAL,	DrvJoy3 + 3,	"p2 down"	},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 left"	},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy3 + 1,	"p2 right"	},
	{"P2 Fire Left",	BIT_DIGITAL,	DrvJoy2 + 0,	"p2 fire 1"	},
	{"P2 Fire Right",	BIT_DIGITAL,	DrvJoy2 + 1,	"p2 fire 2"	},
	{"P2 Fire Up",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 fire 3"	},
	{"P2 Fire Down",	BIT_DIGITAL,	DrvJoy2 + 3,	"p2 fire 4"	},

	{"P3 Coin",			BIT_DIGITAL,	DrvJoy1 + 3,	"p3 coin"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy2 + 5,	"service"	},
	{"Tilt",			BIT_DIGITAL,	DrvJoy2 + 7,	"tilt"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
	{"Dip C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"		},
};

STDINPUTINFO(Laserbat)

static struct BurnInputInfo CatnmousInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy2 + 6,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 0,	"p1 start"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy3 + 4,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy3 + 5,	"p1 right"	},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 1"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 2,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy1 + 1,	"p2 start"	},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 left"	},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy3 + 1,	"p2 right"	},
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 fire 1"	},

	{"P3 Coin",			BIT_DIGITAL,	DrvJoy1 + 3,	"p3 coin"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy2 + 5,	"service"	},
	{"Tilt",			BIT_DIGITAL,	DrvJoy2 + 7,	"tilt"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
	{"Dip C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"		},
};

STDINPUTINFO(Catnmous)

static struct BurnDIPInfo LaserbatDIPList[]=
{
	DIP_OFFSET(0x18)
	{0x00, 0xff, 0xff, 0x90, NULL					},
	{0x01, 0xff, 0xff, 0xcf, NULL					},
	{0x02, 0xff, 0xff, 0x10, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x03, 0x03, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  5 Credits"	},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  7 Credits"	},

	{0   , 0xfe, 0   ,    4, "Lives"				},
	{0x00, 0x01, 0x30, 0x00, "2"					},
	{0x00, 0x01, 0x30, 0x10, "3"					},
	{0x00, 0x01, 0x30, 0x20, "5"					},
	{0x00, 0x01, 0x30, 0x30, "6"					},

	{0   , 0xfe, 0   ,    2, "Infinite Lives"		},
	{0x00, 0x01, 0x40, 0x00, "Off"					},
	{0x00, 0x01, 0x40, 0x40, "On"					},

	{0   , 0xfe, 0   ,    2, "Collision Detection"	},
	{0x00, 0x01, 0x80, 0x00, "Off"					},
	{0x00, 0x01, 0x80, 0x80, "On"					},

	{0   , 0xfe, 0   ,    4, "Difficulty"			},
	{0x01, 0x01, 0x18, 0x00, "Easy"					},
	{0x01, 0x01, 0x18, 0x08, "Medium"				},
	{0x01, 0x01, 0x18, 0x10, "Difficult"			},
	{0x01, 0x01, 0x18, 0x18, "Very Difficult"		},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x60, 0x00, "Off"					},
	{0x01, 0x01, 0x60, 0x20, "10,000"				},
	{0x01, 0x01, 0x60, 0x40, "14,000"				},
	{0x01, 0x01, 0x60, 0x60, "18,000"				},

	{0   , 0xfe, 0   ,    2, "Coin C"				},
	{0x01, 0x01, 0x80, 0x00, "2 Coins 1 Credits"	},
	{0x01, 0x01, 0x80, 0x80, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x02, 0x01, 0x10, 0x10, "Upright"				},
	{0x02, 0x01, 0x10, 0x00, "Cocktail"				},
};

STDDIPINFO(Laserbat)

static struct BurnDIPInfo LazarianDIPList[]=
{
	DIP_OFFSET(0x18)
	{0x00, 0xff, 0xff, 0x91, NULL					},
	{0x01, 0xff, 0xff, 0xcb, NULL					},
	{0x02, 0xff, 0xff, 0x10, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x00, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "1 Coin  1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x03, 0x03, "1 Coin  3 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  5 Credits"	},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  7 Credits"	},

	{0   , 0xfe, 0   ,    4, "Lives"				},
	{0x00, 0x01, 0x30, 0x00, "2"					},
	{0x00, 0x01, 0x30, 0x10, "3"					},
	{0x00, 0x01, 0x30, 0x20, "4"					},
	{0x00, 0x01, 0x30, 0x30, "5"					},

	{0   , 0xfe, 0   ,    2, "Calibration Display"	},
	{0x00, 0x01, 0x40, 0x00, "Off"					},
	{0x00, 0x01, 0x40, 0x40, "On"					},

	{0   , 0xfe, 0   ,    2, "Collision Detection"	},
	{0x00, 0x01, 0x80, 0x00, "Off"					},
	{0x00, 0x01, 0x80, 0x80, "On"					},

	{0   , 0xfe, 0   ,    2, "Firing"				},
	{0x01, 0x01, 0x02, 0x02, "Rapid"				},
	{0x01, 0x01, 0x02, 0x00, "Normal"				},

	{0   , 0xfe, 0   ,    2, "Freeze"				},
	{0x01, 0x01, 0x04, 0x00, "Off"					},
	{0x01, 0x01, 0x04, 0x04, "On"					},

	{0   , 0xfe, 0   ,    4, "Difficulty"			},
	{0x01, 0x01, 0x18, 0x00, "Easy"					},
	{0x01, 0x01, 0x18, 0x08, "Medium"				},
	{0x01, 0x01, 0x18, 0x10, "Difficult"			},
	{0x01, 0x01, 0x18, 0x18, "Very Difficult"		},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x60, 0x00, "Off"					},
	{0x01, 0x01, 0x60, 0x20, "10,000"				},
	{0x01, 0x01, 0x60, 0x40, "14,000"				},
	{0x01, 0x01, 0x60, 0x60, "18,000"				},

	{0   , 0xfe, 0   ,    2, "Coin C"				},
	{0x01, 0x01, 0x80, 0x00, "2 Coins 1 Credits"	},
	{0x01, 0x01, 0x80, 0x80, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x02, 0x01, 0x10, 0x10, "Upright"				},
	{0x02, 0x01, 0x10, 0x00, "Cocktail"				},
};

STDDIPINFO(Lazarian)

static struct BurnDIPInfo CatnmousDIPList[]=
{
	DIP_OFFSET(0x0e)
	{0x00, 0xff, 0xff, 0x90, NULL					},
	{0x01, 0xff, 0xff, 0xcf, NULL					},
	{0x02, 0xff, 0xff, 0x10, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x03, 0x03, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  5 Credits"	},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  7 Credits"	},

	{0   , 0xfe, 0   ,    4, "Lives"				},
	{0x00, 0x01, 0x30, 0x00, "2"					},
	{0x00, 0x01, 0x30, 0x10, "3"					},
	{0x00, 0x01, 0x30, 0x20, "4"					},
	{0x00, 0x01, 0x30, 0x30, "5"					},

	{0   , 0xfe, 0   ,    2, "Infinite Lives"		},
	{0x00, 0x01, 0x40, 0x00, "Off"					},
	{0x00, 0x01, 0x40, 0x40, "On"					},

	{0   , 0xfe, 0   ,    2, "Demo Sounds"			},
	{0x00, 0x01, 0x80, 0x00, "Off"					},
	{0x00, 0x01, 0x80, 0x80, "On"					},

	{0   , 0xfe, 0   ,    2, "Free Play"			},
	{0x01, 0x01, 0x01, 0x01, "Win Play"				},
	{0x01, 0x01, 0x01, 0x00, "No Win Play"			},

	{0   , 0xfe, 0   ,    4, "Difficulty"			},
	{0x01, 0x01, 0x18, 0x00, "Easy"					},
	{0x01, 0x01, 0x18, 0x08, "Medium"				},
	{0x01, 0x01, 0x18, 0x10, "Difficult"			},
	{0x01, 0x01, 0x18, 0x18, "Very Difficult"		},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x60, 0x00, "Off"					},
	{0x01, 0x01, 0x60, 0x20, "20,000"				},
	{0x01, 0x01, 0x60, 0x40, "24,000"				},
	{0x01, 0x01, 0x60, 0x60, "28,000"				},

	{0   , 0xfe, 0   ,    2, "Coin C"				},
	{0x01, 0x01, 0x80, 0x00, "2 Coins 1 Credits"	},
	{0x01, 0x01, 0x80, 0x80, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x02, 0x01, 0x10, 0x10, "Upright"				},
	{0x02, 0x01, 0x10, 0x00, "Cocktail"				},
};

STDDIPINFO(Catnmous)

static void draw_lines(); // forwards
static void psg_reset();

static void sound_sync()
{
	INT32 cycles = (INT32)((INT64)s2650TotalCycles() * SOUND_CLOCK / MAIN_CLOCK) - M6800TotalCycles();

	if (cycles > 0) M6800Run(cycles);
}

static void sound_porta_write(UINT8 data);

static void sound_timer_cb(INT32 state)
{
	pia_set_input_cb1(0, state);
}

static void catnmous_csound1_write(UINT8 data)
{
	sound_sync();

	pia_set_input_ca1(0, (data >> 5) & 1);
	sound_command = data | 0xc0;
}

static void catnmous_csound2_write(UINT8 data)
{
	sprite_bank = data & 1;

	if ((data ^ csound2) & 0x80)
	{
		sound_sync();
		M6800SetRESETLine((data & 0x80) ? 1 : 0);

		if (data & 0x80) {
			pia_reset();
			AY8910Reset(0);
			AY8910Reset(1);
			sound_porta_write(0);
		}
	}
}

// Laser Battle sound board, from the schematic in the Lazarian manual (page 9-9).
//
// Two TMS3615 organ chips play the music. The sound effects are more unusual: the output
// of the SN76477 isn't used as sound, it's a digital signal (US) that opens and closes
// analog switches. There are two effects, both added to the music through 22k resistors:
//
// 1. US connects the voltage of a capacitor (C17). The volume of the sound is the charge
//    in that capacitor. DEGR or A (active low) keep it charged, without them it's
//    discharged by the sound itself and fades out. FILT adds a 10nF capacitor (C18)
//    that takes the edge off.
// 2. US connects a fixed voltage, with a 10nF capacitor (C40). Enabled by csound2 bit 5, low.
//
// The whole network is solved node by node at 125kHz. All of the switches have two
// positions, so the matrices are calculated once for each combination.
enum { NODE_ORGAN = 0, NODE_C20, NODE_C22, NODE_C30, NODE_OUT, NODE_FX1, NODE_FX2, NODE_C18, NODE_C17, NODES };

#define NET_US		0x01
#define NET_FILT	0x02
#define NET_FX2		0x04
#define NET_A		0x08
#define NET_DEGR	0x10
#define NET_CONFIGS	0x20

static double net_matrix[NET_CONFIGS][NODES][NODES];	// from the previous voltages
static double net_const[NET_CONFIGS][NODES];			// from the supplies
static double net_organ[NET_CONFIGS][NODES];			// from the current of the organ chips
static double net_volts[NODES];
static double net_dc[2];

// the parts of the SN76477 that are used here
static UINT32 csg_rng;
static INT32 csg_noise_count;
static INT32 csg_noise_bit;
static INT32 csg_noise_out;
static double csg_noise_volts;
static double csg_vco_volts;
static double csg_slf_volts;
static INT32 csg_vco_out;
static INT32 csg_slf_out;
static UINT8 csg_control;

#define SWITCH_RES		400.0	// 4016
#define DEGR_VOLTS		3.76	// 5V through R33 / R31, less D2
#define DEGR_RES		872.0
#define ORGAN_CURRENT	0.00012	// for each key, not in the schematic

static void net_resistor(double m[NODES][NODES * 2], INT32 a, INT32 b, double res)
{
	m[a][a] += 1.0 / res;
	if (b >= 0) {
		m[b][b] += 1.0 / res;
		m[a][b] -= 1.0 / res;
		m[b][a] -= 1.0 / res;
	}
}

static void net_init()
{
	for (INT32 config = 0; config < NET_CONFIGS; config++)
	{
		double m[NODES][NODES * 2];
		double c[NODES][NODES];
		double supply[NODES];

		memset (m, 0, sizeof(m));
		memset (c, 0, sizeof(c));
		memset (supply, 0, sizeof(supply));

		static const struct { INT32 a, b; double cap; } caps[] = {
			{ NODE_ORGAN,	NODE_C20,	CAP_U(1)		},	// C29
			{ NODE_C20,		-1,			CAP_U(0.01)		},
			{ NODE_C22,		-1,			CAP_U(0.047)	},
			{ NODE_C30,		NODE_OUT,	CAP_U(0.1)		},
			{ NODE_FX2,		-1,			CAP_U(0.01)		},	// C40
			{ NODE_C18,		-1,			CAP_U(0.01)		},
			{ NODE_C17,		-1,			CAP_U(10)		}
		};

		for (INT32 i = 0; i < (INT32)(sizeof(caps) / sizeof(caps[0])); i++) {
			double g = caps[i].cap * ORGAN_RATE;
			INT32 a = caps[i].a, b = caps[i].b;

			c[a][a] += g;
			if (b >= 0) {
				c[b][b] += g;
				c[a][b] -= g;
				c[b][a] -= g;
			}
		}

		net_resistor(m, NODE_ORGAN,	-1,			RES_K(6.8));	// R9
		net_resistor(m, NODE_C20,	NODE_C22,	RES_K(3.9));	// R80
		net_resistor(m, NODE_C22,	NODE_C30,	RES_K(2.2));	// R18
		net_resistor(m, NODE_OUT,	-1,			RES_K(10));		// P1
		net_resistor(m, NODE_OUT,	NODE_FX1,	RES_K(22));		// R50

		if (config & NET_US) {
			net_resistor(m, NODE_FX1, NODE_C17, SWITCH_RES);

			double res = SWITCH_RES + (10000.0 * 6800.0) / (10000.0 + 6800.0); // R82 / R83
			net_resistor(m, NODE_FX2, -1, res);
			supply[NODE_FX2] += (12.0 * 6800.0 / (10000.0 + 6800.0)) / res;
		}
		if (config & NET_FILT) {
			net_resistor(m, NODE_FX1, NODE_C18, SWITCH_RES);
		}
		if (config & NET_FX2) {
			net_resistor(m, NODE_OUT, NODE_FX2, RES_K(22) + SWITCH_RES); // R81
		}
		if (config & NET_A) {
			net_resistor(m, NODE_C17, -1, 100.0);	// Q1
			supply[NODE_C17] += 5.0 / 100.0;
		}
		if (config & NET_DEGR) {
			net_resistor(m, NODE_C17, -1, DEGR_RES);
			supply[NODE_C17] += DEGR_VOLTS / DEGR_RES;
		}

		for (INT32 i = 0; i < NODES; i++) {
			for (INT32 j = 0; j < NODES; j++) m[i][j] += c[i][j];
			m[i][NODES + i] = 1.0;
		}

		// invert it. no pivoting needed, the diagonal is always the largest
		for (INT32 i = 0; i < NODES; i++) {
			double div = m[i][i];
			for (INT32 j = 0; j < NODES * 2; j++) m[i][j] /= div;

			for (INT32 k = 0; k < NODES; k++) {
				if (k == i) continue;
				double mul = m[k][i];
				for (INT32 j = 0; j < NODES * 2; j++) m[k][j] -= m[i][j] * mul;
			}
		}

		for (INT32 i = 0; i < NODES; i++) {
			net_const[config][i] = 0;
			net_organ[config][i] = m[i][NODES + NODE_ORGAN];

			for (INT32 j = 0; j < NODES; j++) {
				net_const[config][i] += m[i][NODES + j] * supply[j];
				net_matrix[config][i][j] = 0;
				for (INT32 k = 0; k < NODES; k++) {
					net_matrix[config][i][j] += m[i][NODES + k] * c[k][j];
				}
			}
		}
	}
}

// chip 0 runs from chip 1's divide by two clock output, so it's an octave lower.
// the notes are 250kHz (125kHz) / divisor, checked with a recording of the pcb.
static void laserbat_sound_update(INT16 **streams, INT32 len)
{
	static const INT32 divisor[13] = { 478, 451, 426, 402, 379, 358, 338, 319, 301, 284, 268, 253, 239 };
	static const double noise_res[8] = { 270, 220, 150, 120, 82, 68, 47, 33 };
	static const double vco_res[8] = { 47, 27, 22, 15, 12, 8.2, 6.8, 4.7 };
	static const double slf_res[4] = { 27, 22, 22, 12 };

	UINT32 enable[2] = { organ_keys & 0x1fff, (organ_keys >> 12) & 0x1ffe };

	if (~csound2 & 0x80) enable[0] = enable[1] = 0; // reset

	// SN76477 timing (measured on a real chip)
	double res = RES_K(noise_res[csg_control & 7]) * CAP_P(1000);
	double noise_up   = 5.0 / (0.1571 * res + 0.00001430) / ORGAN_RATE;
	double noise_down = 5.0 / (0.1331 * res + 0.00001734) / ORGAN_RATE;

	// C25 isn't on the schematic, only in the parts list. the pitch matches a recording of
	// the pcb with it as the capacitor of the vco
	double vco_step = 0.64 * 2 * (2.72 - 0.33) / (RES_K(vco_res[csg_control & 7]) * CAP_U(0.1)) / ORGAN_RATE;

	double slf_up = 0, slf_down = 0;
	if (~csound2 & 0x10) {
		res = RES_K(slf_res[(csound2 >> 2) & 3]) * CAP_U(6.0); // C24, 4.7uF on the schematic. adjusted to a recording of the pcb
		slf_up   = 2.04 / (0.5885 * res + 0.001300) / ORGAN_RATE;
		slf_down = 2.04 / (0.5413 * res + 0.001343) / ORGAN_RATE;
	}

	INT32 config = 0;
	if ( csg_control & 0x40) config |= NET_FILT;
	if (~csg_control & 0x80) config |= NET_A;
	if (~csound2     & 0x20) config |= NET_FX2;

	for (INT32 i = 0; i < len; i++)
	{
		INT32 keys = 0;

		for (INT32 chip = 0; chip < 2; chip++)
		{
			for (INT32 tone = 0; tone < 13; tone++)
			{
				organ_count[chip][tone] -= (1 + chip) * 2; // two edges per period

				if (organ_count[chip][tone] <= 0) {
					organ_count[chip][tone] += divisor[tone];
					organ_out[chip] ^= 1 << tone;
				}
			}

			for (UINT32 on = organ_out[chip] & enable[chip]; on; on &= on - 1) keys++;
		}

		// noise: 25kHz clock (47k)
		csg_noise_count -= 24900;
		if (csg_noise_count <= 0) {
			csg_noise_count += ORGAN_RATE;
			csg_noise_bit = ((csg_rng >> 28) ^ csg_rng) & 1;
			if ((csg_rng & 0x1000001f) == 0) csg_noise_bit = 1;
			csg_rng = (csg_rng >> 1) | (csg_noise_bit << 30);
		}

		if (csg_noise_bit) {
			csg_noise_volts += noise_up;
			if (csg_noise_volts > 5.0) csg_noise_volts = 5.0;
		} else {
			csg_noise_volts -= noise_down;
			if (csg_noise_volts < 0.0) csg_noise_volts = 0.0;
		}

		if (csg_noise_volts >= 3.35) csg_noise_out = 0;
		if (csg_noise_volts <= 0.74) csg_noise_out = 1;

		// slf
		csg_slf_volts += csg_slf_out ? -slf_down : slf_up;
		if (csg_slf_volts >= 2.37) { csg_slf_volts = 2.37; csg_slf_out = 1; }
		if (csg_slf_volts <= 0.33) { csg_slf_volts = 0.33; csg_slf_out = 0; }

		// vco, controlled by either the slf or a fixed voltage (R22 / R19)
		double vco_max = 0.35 + ((csound2 & 0x40) ? (5.0 * 2.2 / (4.7 + 2.2)) : csg_slf_volts);

		csg_vco_volts += csg_vco_out ? -vco_step : vco_step;
		if (csg_vco_volts >= vco_max) { csg_vco_volts = vco_max; csg_vco_out = 1; }
		if (csg_vco_volts <= 0.33)    { csg_vco_volts = 0.33;    csg_vco_out = 0; }

		INT32 now = config;

		if (~csg_control & 0x08) {
			if ((csg_control & 0x10) ? csg_noise_out : csg_vco_out) now |= NET_US;
		}

		// D2 only lets it charge
		if ((csg_control & 0x20) && net_volts[NODE_C17] < DEGR_VOLTS) now |= NET_DEGR;

		double volts[NODES];

		for (INT32 j = 0; j < NODES; j++) {
			volts[j] = net_const[now][j] + net_organ[now][j] * keys * ORGAN_CURRENT;
			for (INT32 k = 0; k < NODES; k++) {
				volts[j] += net_matrix[now][j][k] * net_volts[k];
			}
		}

		memcpy (net_volts, volts, sizeof(net_volts));

		// C8 and the speaker, 80Hz. turning an effect on or off moves the dc level, the
		// thump would be louder than the effect itself without the second one
		double out = volts[NODE_OUT];

		for (INT32 j = 0; j < 2; j++) {
			net_dc[j] += (out - net_dc[j]) * 0.004;
			out -= net_dc[j];
		}

		INT32 sample = (INT32)(out * 16384.0);

		streams[0][i] = BURN_SND_CLIP(sample);
	}
}

static void laserbat_sound_reset()
{
	organ_keys = 0;
	memset (organ_count, 0, sizeof(organ_count));
	memset (organ_out, 0, sizeof(organ_out));

	memset (net_volts, 0, sizeof(net_volts));
	memset (net_dc, 0, sizeof(net_dc));

	csg_rng = 0;
	csg_noise_count = 0;
	csg_noise_bit = 0;
	csg_noise_out = 0;
	csg_noise_volts = 0;
	csg_vco_volts = 0.33;
	csg_slf_volts = 0.33;
	csg_vco_out = 0;
	csg_slf_out = 0;
	csg_control = 0x88; // inhibited
}

static void laserbat_csound2_write(UINT8 data)
{
	UINT8 diff = data ^ csound2;

	stream.update();

	// bits 0-2: noise filter / vco resistor, 3: inhibit, 4: vco / noise, 5: DEGR, 6: FILT, 7: A
	if (data & diff & 0x01) {
		csg_control = csound1;
	}

	// the keys are latched when the selected clock goes back up
	organ_keys = (organ_keys & 0x00ffffff) | ((data & 0x02) << 23);

	if ((csound2 & 0x10) && (diff & 0x1c))
	{
		INT32 select = (csound2 >> 2) & 3;

		if (select) {
			INT32 shift = (select - 1) * 8;
			organ_keys = (organ_keys & ~(0xff << shift)) | (csound1 << shift);
		}
	}
}

static void main_write(UINT16 address, UINT8 data)
{
	address &= 0x1fff;

	if (address >= 0x1500 && address <= 0x17ff) {
		draw_lines();
		s2636_write((address >> 8) - 0x15, address & 0xff, data);
		return;
	}

	if (address >= 0x1800 && address <= 0x1bff) {
		draw_lines();
		if (cnt_nav & 0x10) {
			DrvEffRAM[address & 0x1ff] = data; // A9 isn't connected
		} else {
			DrvBgRAM[address & 0x3ff] = data;
			bg_dirty = 1;
		}
		return;
	}
}

static UINT8 main_read(UINT16 address)
{
	address &= 0x1fff;

	if (address >= 0x1500 && address <= 0x17ff) {
		draw_lines();
		return s2636_read((address >> 8) - 0x15, address & 0xff);
	}

	return 0xff;
}

static void main_write_port(UINT16 port, UINT8 data)
{
	switch (port)
	{
		case 0x00:
			draw_lines();
			cnt_eff = data;
		return;

		case 0x01:
			draw_lines();
			cnt_nav = data;
		return;

		case 0x02:
			if (is_catnmous) catnmous_csound1_write(data);
			csound1 = data;
		return;

		case 0x03:
			// second sound board interface, not used
		return;

		case 0x04:
			draw_lines();
			sprite_x = data;
		return;

		case 0x05:
			draw_lines();
			sprite_y = data;
		return;

		case 0x06:
			// bits 0-2: coin counters
			// the screen is flipped by an extra board that only the cocktail cabinet has
			flipscreen = ((data & 0x08) && (~DrvDips[2] & 0x10)) ? 1 : 0;
			input_mux = (data >> 4) & 3;
		return;

		case 0x07:
			draw_lines();
			if (is_catnmous) {
				catnmous_csound2_write(data);
			} else {
				laserbat_csound2_write(data);
			}
			csound2 = data;
		return;
	}
}

static UINT8 main_read_port(UINT16 port)
{
	switch (port)
	{
		case 0x00:
			return 0; // second sound board interface, not used

		case 0x02:
			if (cnt_eff & 0x80) return DrvInputs[2];

			switch (input_mux) {
				case 0: return DrvInputs[0];
				case 1: return DrvInputs[1];
				case 2: return DrvDips[0];
				case 3: return DrvDips[1];
			}
		break;

		case S2650_SENSE_PORT:
			return vblank ? 0x80 : 0;
	}

	return 0xff;
}

static INT32 irq_callback(INT32)
{
	return 0x0a; // vector
}

static void sound_write(UINT16 address, UINT8 data)
{
	if ((address & 0xe00c) == 0x400c) {
		pia_write(0, address & 3, data);
		return;
	}
}

static UINT8 sound_read(UINT16 address)
{
	if ((address & 0xe00c) == 0x400c) {
		return pia_read(0, address & 3);
	}

	return 0xff;
}

static UINT8 sound_pia_in_a(UINT16)
{
	UINT8 control = pia_get_b(0);
	UINT8 data = 0xff;

	if ((control & 0x03) == 0x01) data &= AY8910Read(0);
	if ((control & 0x0c) == 0x04) data &= AY8910Read(1);

	return data;
}

static void sound_ay_write(UINT8 control, UINT8 data)
{
	if (control & 0x02) AY8910Write(0, ~control & 1, data);
	if (control & 0x08) AY8910Write(1, (~control >> 2) & 1, data);
}

static void sound_pia_out_a(UINT16, UINT8 data)
{
	sound_ay_write(pia_get_b(0), data);
}

static void sound_pia_out_b(UINT16, UINT8 data)
{
	sound_ay_write(data, pia_get_a(0));
}

static void sound_pia_irqa(INT32 state)
{
	M6800SetIRQLine(CPU_IRQLINE_NMI, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static void sound_pia_irqb(INT32 state)
{
	M6800SetIRQLine(M6800_IRQ_LINE, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static UINT8 ay8910_0_portB_read(UINT32)
{
	return sound_command;
}

// Cat and Mouse sound board (1B11107). There's no schematic for it, but the program uses the
// two psgs in the same way as the later 1B11142 board (Money Money / Jack Rabbit), and that
// schematic matches a recording of the pcb. Each channel has a circuit of its own:
//
// psg 0 A: noise, for the snare and bass drums (port A bits 4 and 3)
// psg 0 B: bass
// psg 0 C: sound effects
// psg 1 A: piano
// psg 1 B: trumpet, volume in port A bits 0-2
// psg 1 C: not used
//
// The op-amps are LM3900s. These amplify current instead of voltage, their inputs are always
// one diode drop above ground.
enum { CH_DRUMS = 0, CH_BASS, CH_EFFECTS, CH_PIANO, CH_TRUMPET, CH_COUNT };

#define PSG_VOLUME		8000.0	// for each volt
#define PSG_STEPS		4		// for each sample
#define AMP_IN			0.55
#define AMP_MIN			0.1
#define AMP_MAX			4.0
#define TRUMPET_RESET	0.000191	// R39 220 ohm, C37 1uF
#define TRUMPET_SLOPE	10640.0		// volts per second, C50 1nF
#define TRUMPET_RAMP	((AMP_MAX - AMP_IN) / TRUMPET_SLOPE)

static UINT8 sound_porta_buf[0x800];	// port A for each sample of the frame
static INT32 psg_last[CH_COUNT][2];
static INT32 trumpet_in;
static double trumpet_time;				// since the last reset of the ramp
static double psg_amp[4];
static double psg_cap[9];
static double psg_dc;

static void sound_porta_update(INT32 end)
{
	if (end > nBurnSoundLen) end = nBurnSoundLen;

	while (sound_porta_pos < end) {
		sound_porta_buf[sound_porta_pos++] = sound_porta;
	}
}

static void sound_porta_write(UINT8 data)
{
	if (pBurnSoundOut) {
		sound_porta_update((INT32)((INT64)M6800TotalCycles() * nBurnSoundLen * MAIN_CLOCK / ((INT64)227 * TOTAL_LINES * SOUND_CLOCK)));
	}

	sound_porta = data;
}

static void ay8910_0_portA_write(UINT32, UINT32 data)
{
	sound_porta_write(data);
}

// The psg core has 3dB for each step of the volume, but a real AY-3-8910 with a 1k load
// has less than that. "peak" is the volume and "sample" is the part of it that's high.
static double psg_volts(INT32 sample, INT32 peak)
{
	static const double volts[16] = {
		0.300, 0.311, 0.316, 0.323, 0.333, 0.347, 0.365, 0.409, 0.436, 0.526, 0.615, 0.720, 0.863, 1.015, 1.248, 1.498
	};

	if (peak <= 0) return volts[0];

	INT32 level = 15;
	for (double v = 0x7fff * 0.841; level > 1 && peak < v; v *= 0.708) level--;

	return volts[0] + (volts[level] - volts[0]) * sample / peak;
}

static inline double amp_limit(double v)
{
	return (v < AMP_MIN) ? AMP_MIN : ((v > AMP_MAX) ? AMP_MAX : v);
}

// amplifier with a resistor and capacitor for the feedback
static inline double amp_filter(INT32 num, double current, double res, double decay)
{
	double target = AMP_IN + current * res;

	psg_amp[num] = amp_limit(target + (psg_amp[num] - target) * decay);

	return psg_amp[num];
}

// The falling edge of the psg sets a flip-flop, that shorts the capacitor of a ramp
// generator until C37 is charged. This is the area below the output since that edge.
static double trumpet_area(double time)
{
	if (time <= TRUMPET_RESET) return time * AMP_IN;

	double area = TRUMPET_RESET * AMP_IN;
	time -= TRUMPET_RESET;

	if (time <= TRUMPET_RAMP) return area + time * AMP_IN + time * time * TRUMPET_SLOPE * 0.5;

	return area + TRUMPET_RAMP * (AMP_IN + AMP_MAX) * 0.5 + (time - TRUMPET_RAMP) * AMP_MAX;
}

static double trumpet_run(INT32 sample, INT32 peak)
{
	double dt = 1.0 / nBurnSoundRate;
	double area = 0.0;
	double left = dt;

	if (trumpet_in && (peak == 0 || sample < peak - (peak >> 7))) {
		double edge = (peak) ? (dt * sample / peak) : 0.0;

		area = trumpet_area(trumpet_time + edge) - trumpet_area(trumpet_time);
		left -= edge;
		trumpet_time = 0.0;
		trumpet_in = 0;
	} else if (sample > 0) {
		trumpet_in = 1;
	}

	area += trumpet_area(trumpet_time + left) - trumpet_area(trumpet_time);
	trumpet_time += left;
	if (trumpet_time > 1.0) trumpet_time = 1.0; // off

	return area / dt;
}

// the volts of the channels to the volts at the output
static double psg_run(const double *in, double trumpet, UINT8 porta)
{
	static const double trumpet_res[8] = { 8200, 820, 3300, 150, 5600, 390, 1500, 47 };

	const double dt = 1.0 / (nBurnSoundRate * PSG_STEPS);
	const double decay_kick  = exp(-dt / (RES_K(560) * CAP_N(1)));
	const double decay_bass1 = exp(-dt / (RES_K(180) * CAP_N(22)));
	const double decay_bass2 = exp(-dt / (RES_K(120) * CAP_N(1)));
	const double decay_piano = exp(-dt / (RES_K(100) * CAP_N(10)));

	double out = 0.0;

	// the 74LS156 connects one of the resistors to ground, 50 ohm for its output
	double res = trumpet_res[porta & 7] + 50.0;
	trumpet *= res / (res + 4700.0);

	// the resistors to the mixer input
	const double load = 1.0 / RES_K(39) + 1.0 / RES_K(56) + 2.0 / RES_K(68) + 1.0 / RES_K(20) + 1.0 / RES_K(150) + 1.0 / RES_K(10);

	for (INT32 i = 0; i < PSG_STEPS; i++)
	{
		double current;

		// snare drum
		double snare = amp_limit(AMP_IN - (((porta & 0x10) ? in[CH_DRUMS] : 0.0) - AMP_IN) * RES_K(33) / RES_K(150));

		// bass drum, a lot of gain and then only the lowest frequencies are left
		double kick = amp_filter(0, -((((porta & 0x08) ? in[CH_DRUMS] : 0.0) - AMP_IN) / RES_K(56) + 0.00000397), RES_K(560), decay_kick);
		psg_cap[0] += (kick - psg_cap[0]) * dt / (RES_K(1) * CAP_U(10));
		current = (psg_cap[0] - psg_cap[1] - AMP_IN) / RES_K(33);
		psg_cap[1] += current * dt / CAP_U(0.1);
		kick = amp_limit(AMP_IN + (0.0000091 - current) * RES_K(120));

		// bass
		current = (in[CH_BASS] - psg_cap[2] - AMP_IN) / RES_K(2.7);
		psg_cap[2] += current * dt / CAP_U(0.1);
		double bass = amp_filter(1, 0.0000068 - current, RES_K(180), decay_bass1);
		current = (bass - psg_cap[3] - psg_cap[4]) / RES_K(33);
		psg_cap[3] += current * dt / CAP_N(22);
		double current2 = (psg_cap[4] - AMP_IN) / RES_K(2.2);
		psg_cap[4] += (current - current2) * dt / CAP_U(1); // 2.2uF on the 1B11142
		bass = amp_filter(2, 0.0000092 - current2, RES_K(120), decay_bass2);

		// piano
		current = (in[CH_PIANO] - psg_cap[5] - AMP_IN) / RES_K(47.5);
		psg_cap[5] += current * dt / CAP_U(0.1);
		double piano = amp_filter(3, 0.0000072 - current, RES_K(100), decay_piano);

		// mixer
		double mix = snare / RES_K(39) + kick / RES_K(56) + (bass + piano) / RES_K(68);
		mix += (psg_cap[6] - psg_cap[7]) / RES_K(20);
		mix += (trumpet + psg_cap[8]) / RES_K(150);
		mix = (mix + AMP_IN / RES_K(10)) / load;

		// sound effects, only a low-pass filter
		current = (psg_cap[6] - psg_cap[7] - mix) / RES_K(20);
		psg_cap[6] += ((in[CH_EFFECTS] - psg_cap[6]) / RES_K(10.5) - current) * dt / CAP_N(22); // 10nF on the 1B11142
		psg_cap[7] += current * dt / CAP_U(0.1);
		psg_cap[8] += (mix - psg_cap[8] - trumpet) * dt / (RES_K(150) * CAP_U(0.1));

		out += mix * RES_K(82) / RES_K(10);
	}

	return out / PSG_STEPS;
}

static void psg_reset()
{
	double in[CH_COUNT];

	for (INT32 i = 0; i < CH_COUNT; i++) in[i] = psg_volts(0, 0);

	memset (psg_last, 0, sizeof(psg_last));
	memset (psg_amp, 0, sizeof(psg_amp));
	memset (psg_cap, 0, sizeof(psg_cap));

	sound_porta = 0;
	sound_porta_pos = 0;
	trumpet_in = 0;
	trumpet_time = 1.0;

	// charge the capacitors, or there's a loud pop
	for (INT32 i = 0; i < nBurnSoundRate; i++) {
		psg_dc = psg_run(in, AMP_MAX, 0);
	}
}

static void psg_render(INT16 *dest, INT32 length)
{
	AY8910RenderInternal(length);

	sound_porta_update(length);
	sound_porta_pos = 0;

	for (INT32 i = 0; i < length; i++)
	{
		double in[CH_COUNT];
		double trumpet = 0.0;

		// one sample behind, to know the volume when a sample is only partly high
		for (INT32 ch = 0; ch < CH_COUNT; ch++)
		{
			INT32 next = pAY8910Buffer[ch][i];
			INT32 sample = psg_last[ch][0];
			INT32 peak = sample;
			if (next > peak) peak = next;
			if (psg_last[ch][1] > peak) peak = psg_last[ch][1];

			if (ch == CH_TRUMPET) {
				trumpet = trumpet_run(sample, peak);
			} else {
				in[ch] = psg_volts(sample, peak);
			}

			psg_last[ch][1] = sample;
			psg_last[ch][0] = next;
		}

		double out = psg_run(in, trumpet, sound_porta_buf[i]);

		psg_dc += (out - psg_dc) / (nBurnSoundRate * RES_K(100) * CAP_U(0.1));

		dest[0] = dest[1] = BURN_SND_CLIP((out - psg_dc) * PSG_VOLUME);
		dest += 2;
	}
}

static const pia6821_interface sound_pia = {
	sound_pia_in_a, NULL, NULL, NULL, NULL, NULL,
	sound_pia_out_a, sound_pia_out_b, NULL, NULL, sound_pia_irqa, sound_pia_irqb
};

static tilemap_callback( bg )
{
	TILE_SET_INFO(0, DrvBgRAM[offs], 0, 0);
}

static INT32 DrvDoReset()
{
	memset (AllRam, 0, RamEnd - AllRam);

	s2650Reset(0);

	s2636_reset();

	if (is_catnmous) {
		M6800Open(0);
		M6800SetRESETLine(0);
		M6800Reset();
		pia_reset();
		AY8910Reset(0);
		AY8910Reset(1);
		psg_reset();
		M6800Close();

		timerReset();
	} else {
		laserbat_sound_reset();
	}

	input_mux = 0;
	cnt_eff = 0;
	cnt_nav = 0;
	sprite_x = 0;
	sprite_y = 0;
	sprite_bank = 0;
	flipscreen = 0;
	csound1 = 0;
	csound2 = 0;
	vblank = 0;

	sound_command = 0;

	memset (nExtraCycles, 0, sizeof(nExtraCycles));

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvMainROM			= Next; Next += 0x008000;
	DrvSndROM			= Next; Next += 0x010000;
	DrvGfxROM[0]		= Next; Next += 0x001800;
	DrvGfxROM[1]		= Next; Next += 0x001000;
	DrvGfxExp			= Next; Next += 0x004000;
	DrvPLA				= Next; Next += 0x000100;
	DrvMixTable			= Next; Next += 0x010000;
	DrvPalette			= (UINT32*)Next; Next += 0x0100 * sizeof(UINT32);

	DrvBitmap			= Next; Next += SCREEN_WIDTH * SCREEN_HEIGHT;

	AllRam				= Next;

	DrvMainRAM			= Next; Next += 0x000400;
	DrvBgRAM			= Next; Next += 0x000400;
	DrvEffRAM			= Next; Next += 0x000200;
	DrvSndRAM			= Next; Next += 0x000100;

	RamEnd				= Next;

	MemEnd				= Next;

	return 0;
}

static void DrvGfxDecode()
{
	INT32 Plane[3]  = { 0x1000*8, 0x0800*8, 0 };
	INT32 XOffs[8]  = { STEP8(0,1) };
	INT32 YOffs[8]  = { STEP8(0,8) };

	GfxDecode(0x0100, 3, 8, 8, Plane, XOffs, YOffs, 0x40, DrvGfxROM[0], DrvGfxExp);
}

// The layers go into a PLA (82S100: 16 inputs, 48 terms, 8 outputs) that gives the
// color, priorities included. Work out the output for all of the possible inputs.
static inline INT32 pla_fuse(INT32 fuse)
{
	return (DrvPLA[4 + (fuse >> 3)] >> (fuse & 7)) & 1; // 4 byte header
}

static void DrvMixTableInit()
{
	UINT16 care_low[48], care_high[48]; // inputs that have to be low / high
	UINT8 outputs[48];
	UINT8 invert = 0;
	INT32 fuse = 0;

	for (INT32 term = 0; term < 48; term++)
	{
		care_low[term] = care_high[term] = outputs[term] = 0;

		for (INT32 i = 0; i < 16; i++) {
			if (!pla_fuse(fuse++)) care_low[term] |= 1 << i;
			if (!pla_fuse(fuse++)) care_high[term] |= 1 << i;
		}

		for (INT32 i = 0; i < 8; i++) {
			if (!pla_fuse(fuse++)) outputs[term] |= 1 << i;
		}
	}

	for (INT32 i = 0; i < 8; i++) {
		invert |= pla_fuse(fuse++) << i;
	}

	for (INT32 input = 0; input < 0x10000; input++)
	{
		UINT8 output = 0;

		for (INT32 term = 0; term < 48; term++) {
			if ((input & care_low[term]) == 0 && (~input & care_high[term]) == 0) output |= outputs[term];
		}

		DrvMixTable[input] = output ^ invert;
	}
}

static INT32 DrvLoadRoms()
{
	INT32 k = 0;
	struct BurnRomInfo ri;

	UINT8 *tmp = (UINT8*)BurnMalloc(0x1000);
	if (tmp == NULL) return 1;

	for (INT32 i = 0; i < 10; i++, k++)
	{
		INT32 offset = ((i / 5) * 0x2000) + ((i % 5) * 0x400);

		if (BurnLoadRom(tmp, k, 1)) {
			BurnFree(tmp);
			return 1;
		}

		BurnDrvGetRomInfo(&ri, k);

		if (ri.nLen == 0x1000) { // the last one can be twice the size
			memcpy (DrvMainROM + 0x3800, tmp + 0x000, 0x400);
			memcpy (DrvMainROM + 0x7800, tmp + 0x400, 0x400);
			memcpy (DrvMainROM + 0x3000, tmp + 0x800, 0x400);
			memcpy (DrvMainROM + 0x7000, tmp + 0xc00, 0x400);
		} else {
			memcpy (DrvMainROM + 0x0000 + offset, tmp + 0x000, 0x400);
			memcpy (DrvMainROM + 0x4000 + offset, tmp + 0x400, 0x400);
		}
	}

	BurnFree(tmp);

	if (BurnLoadRom(DrvGfxROM[0] + 0x0000, k++, 1)) return 1;
	if (BurnLoadRom(DrvGfxROM[0] + 0x0800, k++, 1)) return 1;
	if (BurnLoadRom(DrvGfxROM[0] + 0x1000, k++, 1)) return 1;

	if (BurnLoadRom(DrvGfxROM[1] + 0x0000, k++, 1)) return 1;

	if (BurnLoadRom(DrvPLA       + 0x0000, k++, 1)) return 1;

	if (is_catnmous) {
		if (BurnLoadRom(DrvSndROM + 0xc000, k++, 1)) return 1;
		if (BurnLoadRom(DrvSndROM + 0xe000, k++, 1)) return 1;
		if (BurnLoadRom(DrvSndROM + 0xf000, k++, 1)) return 1;
	}

	return 0;
}

static INT32 CommonInit()
{
	BurnSetRefreshRate((double)XTAL_MAIN / (227 * 4) / TOTAL_LINES); // 50.54Hz

	BurnAllocMemIndex();

	if (DrvLoadRoms()) return 1;

	DrvGfxDecode();
	DrvMixTableInit();

	s2650Init(0);
	s2650Open(0);
	for (INT32 i = 0; i < 0x8000; i += 0x2000) {
		s2650MapMemory(DrvMainROM + i,			i + 0x0000, i + 0x13ff, MAP_ROM);
		if (i & 0x2000) {
			s2650MapMemory(DrvMainROM + i + 0x1800,	i + 0x1800, i + 0x1bff, MAP_ROM);
		}
		s2650MapMemory(DrvMainRAM,				i + 0x1c00, i + 0x1fff, MAP_RAM);
	}
	s2650SetWriteHandler(main_write);
	s2650SetReadHandler(main_read);
	s2650SetOutHandler(main_write_port);
	s2650SetInHandler(main_read_port);
	s2650SetIrqCallback(irq_callback);
	s2650Close();

	for (INT32 i = 0; i < 3; i++) {
		s2636_init(i, SCREEN_WIDTH, SCREEN_HEIGHT, -8, -16);
	}

	if (is_catnmous)
	{
		eff2_mask = 0x03; // pins 8-11 of 13I are pulled high

		M6800Init(0);
		M6800Open(0);
		M6800MapMemory(DrvSndRAM,				0x0000, 0x007f, MAP_RAM);
		M6800MapMemory(DrvSndROM + 0xc000,		0xc000, 0xcfff, MAP_ROM);
		M6800MapMemory(DrvSndROM + 0xe000,		0xe000, 0xffff, MAP_ROM);
		M6800SetWriteHandler(sound_write);
		M6800SetReadHandler(sound_read);
		M6800Close();

		timerInit();
		timerAddClockSource(sound_timer, 1024, sound_timer_cb); // 6802 clock / 2048 (437Hz)

		pia_init();
		pia_config(0, PIA_STANDARD_ORDERING, &sound_pia);

		AY8910Init(0, 3579545 / 2, 0);
		AY8910Init(1, 3579545 / 2, 1);
		AY8910SetPorts(0, NULL, &ay8910_0_portB_read, &ay8910_0_portA_write, NULL);
		AY8910SetBuffered(M6800TotalCycles, SOUND_CLOCK);
	}
	else
	{
		eff2_mask = 0x00;

		net_init();

		stream.init(ORGAN_RATE, nBurnSoundRate, 1, 1, laserbat_sound_update);
		stream.set_buffered(s2650TotalCycles, MAIN_CLOCK);
		stream.set_volume(1.00);
	}

	GenericTilesInit();
	GenericTilemapInit(0, TILEMAP_SCAN_ROWS, bg_map_callback, 8, 8, 32, 32);
	GenericTilemapSetGfx(0, DrvGfxExp, 3, 8, 8, 0x4000, 0, 0);
	GenericTilemapSetOffsets(0, 1, -FIRST_LINE);

	DrvDoReset();

	return 0;
}

static INT32 LaserbatInit()
{
	is_catnmous = 0;

	return CommonInit();
}

static INT32 CatnmousInit()
{
	is_catnmous = 1;

	return CommonInit();
}

static INT32 DrvExit()
{
	GenericTilesExit();

	s2650Exit();
	s2636_exit();

	if (is_catnmous) {
		M6800Exit();
		timerExit();
		pia_exit();
		AY8910Exit(0);
		AY8910Exit(1);
	} else {
		stream.exit();
	}

	BurnFreeMemIndex();

	is_catnmous = 0;

	return 0;
}

static void DrvPaletteInit()
{
	static const UINT8 laserbat_rg[8] = { 0, 136, 148, 193, 255, 255, 255, 255 };
	static const UINT8 laserbat_b[4]  = { 0, 149, 255, 255 };
	static const UINT8 catnmous_rg[8] = { 0, 40, 51, 87, 123, 189, 224, 255 };
	static const UINT8 catnmous_b[4]  = { 0, 70, 165, 255 };

	const UINT8 *rg   = is_catnmous ? catnmous_rg : laserbat_rg;
	const UINT8 *blue = is_catnmous ? catnmous_b  : laserbat_b;

	// GRBGRBGR: the top two bits are the lowest bits of green and red, the middle ones the highest
	for (INT32 i = 0; i < 0x100; i++)
	{
		INT32 r = (BIT(i, 3) << 2) | (BIT(i, 0) << 1) | BIT(i, 6);
		INT32 g = (BIT(i, 4) << 2) | (BIT(i, 1) << 1) | BIT(i, 7);
		INT32 b = (BIT(i, 5) << 1) | BIT(i, 2);

		DrvPalette[i] = BurnHighCol(rg[r], rg[g], blue[b], 0);
	}
}

static void draw_lines()
{
	INT32 last = (scanline < LAST_LINE) ? (scanline + 1) : LAST_LINE;

	if (next_line >= last) return;

	if (next_line == FIRST_LINE) {
		for (INT32 i = 0; i < 3; i++) s2636_start_frame(i);
	}

	// the rest of the screen, so it's only drawn again if the ram changes
	if (bg_dirty) {
		GenericTilesSetClip(-1, -1, next_line - FIRST_LINE, -1);
		GenericTilemapDraw(0, pTransDraw, 0);
		GenericTilesClearClip();
		bg_dirty = 0;
	}

	for (; next_line < last; next_line++)
	{
		INT32 line = next_line - FIRST_LINE;
		UINT16 *bg = pTransDraw + line * nScreenWidth;
		UINT8 *dst = DrvBitmap + line * SCREEN_WIDTH;
		UINT8 *pvi[3];
		UINT16 mix[SCREEN_WIDTH];

		for (INT32 i = 0; i < 3; i++) pvi[i] = s2636_render_line(i, line);

		// PLA inputs:
		// 0-1 sprite, 2-4 sprite color & luminance, 5-7 S2636 colors (active low), 8-10 tilemap,
		// 11 shell, 12-13 area effects 1 & 2, 14-15 area effect color
		UINT16 common = ((cnt_eff & 0x18) << 11) | ((cnt_nav & 0x0e) << 1);

		bool eff1_on   = (~cnt_eff & 0x01) && (nBurnLayer & 2);
		bool eff2_on   = (~cnt_eff & 0x02) && (cnt_eff & 0x04) && (nBurnLayer & 4);
		bool shell_on  = (~cnt_eff & 0x02) && (~cnt_eff & 0x04) && (nBurnLayer & 4);
		bool eff1_flip = (cnt_eff & 0x20) ? false : true;
		bool eff2_flip = (cnt_eff & 0x40) ? false : true;

		UINT8 eff1_val = DrvEffRAM[0x100 | next_line];
		UINT8 eff2_val = DrvEffRAM[0x000 | next_line];

		for (INT32 x = 0; x < SCREEN_WIDTH; x++)
		{
			UINT16 pxl = common;

			if (x && (nBurnLayer & 1)) pxl |= (bg[x] & 7) << 8; // starts at the second pixel

			UINT8 obj = ~(pvi[0][x] | pvi[1][x] | pvi[2][x]);
			if (~nSpriteEnable & 1) obj = 0xff;
			pxl |= ((obj & 1) << 7) | ((obj & 2) << 5) | ((obj & 4) << 3);

			// the area effects are symmetrical, the ram has the distance from the edges
			UINT8 ex = x + 8;
			UINT8 pos = ex & 0x7f;
			UINT8 pos2 = pos | eff2_mask;

			if (eff1_on) {
				bool in = (ex & 0x80) ? (pos < (eff1_val & 0x7f)) : (pos > (~eff1_val & 0x7f));
				if (in != eff1_flip) pxl |= 0x1000;
			}

			if (eff2_on) {
				bool in = (ex & 0x80) ? (pos2 < ((eff2_val & 0x7f) | eff2_mask)) : (pos2 > ((~eff2_val & 0x7f) | eff2_mask));
				if (in != eff2_flip) pxl |= 0x2000;
			}

			if (shell_on && (ex | eff2_mask) == (eff2_val | eff2_mask)) pxl |= 0x0800;

			mix[x] = pxl;
		}

		// 32x32 sprite
		INT32 row = next_line - ((256 - sprite_y) & 0xff);

		if ((~cnt_nav & 0x01) && row >= 0 && row < 32 && (nSpriteEnable & 2))
		{
			UINT8 *gfx = DrvGfxROM[1] + (sprite_bank << 11) + ((cnt_nav >> 5) << 8) + (row << 3);
			INT32 sx = ((256 - sprite_x + 5) & 0xff) - 8;

			for (INT32 x = 0; x < 32; x++, sx++) {
				if (sx >= 0 && sx < SCREEN_WIDTH) mix[sx] |= (gfx[x >> 2] >> (6 - (x & 3) * 2)) & 3;
			}
		}

		for (INT32 x = 0; x < SCREEN_WIDTH; x++) {
			dst[x] = DrvMixTable[mix[x]];
		}
	}
}

static INT32 DrvDraw()
{
	if (DrvRecalc) {
		DrvPaletteInit();
		DrvRecalc = 0;
	}

	for (INT32 i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT; i++) {
		pTransDraw[i] = DrvBitmap[flipscreen ? (SCREEN_WIDTH * SCREEN_HEIGHT - 1 - i) : i];
	}

	BurnTransferCopy(DrvPalette);

	return 0;
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset();
	}

	s2650NewFrame();

	if (is_catnmous) {
		M6800NewFrame();
		timerNewFrame();
	}

	{
		memset (DrvInputs, 0xff, sizeof(DrvInputs));

		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
			DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
		}

		DrvInputs[1] = (DrvInputs[1] & ~0x10) | (DrvDips[2] & 0x10);
	}

	INT32 nInterleave = TOTAL_LINES;
	INT32 nSoundCycles = (INT32)((INT64)227 * TOTAL_LINES * SOUND_CLOCK / MAIN_CLOCK);
	INT32 nCyclesTotal[3] = { 227 * TOTAL_LINES, nSoundCycles, nSoundCycles };
	INT32 nCyclesDone[3] = { 0, 0, 0 };

	s2650Open(0);
	s2650Idle(nExtraCycles[0]); // _SYNCINT

	if (is_catnmous) {
		M6800Open(0);
		M6800Idle(nExtraCycles[1]); // _SYNCINT
	}

	next_line = FIRST_LINE;
	bg_dirty = 1; // the bitmap is also used by DrvDraw

	for (INT32 i = 0; i < nInterleave; i++)
	{
		scanline = i;

		if (i == FIRST_LINE) {
			vblank = 0;
		}

		if (i == LAST_LINE) {
			draw_lines();
			vblank = 1;
			s2650SetIRQLine(0, CPU_IRQSTATUS_HOLD);
		}

		CPU_RUN_SYNCINT(0, s2650);

		if (is_catnmous) {
			CPU_RUN_SYNCINT(1, M6800);
			CPU_RUN(2, timer); // clock for the pia
		}
	}

	nExtraCycles[0] = s2650TotalCycles() - nCyclesTotal[0];

	if (is_catnmous) {
		nExtraCycles[1] = M6800TotalCycles() - nCyclesTotal[1];
	}

	if (pBurnSoundOut) {
		BurnSoundClear();

		if (is_catnmous) {
			psg_render(pBurnSoundOut, nBurnSoundLen);
		} else {
			stream.render(pBurnSoundOut, nBurnSoundLen);
		}
	}

	if (is_catnmous) {
		M6800Close();
	}
	s2650Close();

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

	if (nAction & ACB_VOLATILE)
	{
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");

		s2650Scan(nAction);
		s2636_scan(nAction, pnMin);

		if (is_catnmous) {
			M6800Scan(nAction);
			timerScan();
			pia_scan(nAction, pnMin);
			AY8910Scan(nAction, pnMin);

			SCAN_VAR(sound_command);
			SCAN_VAR(sound_porta);
			SCAN_VAR(sound_porta_pos);
			SCAN_VAR(psg_last);
			SCAN_VAR(trumpet_in);
			SCAN_VAR(trumpet_time);
			SCAN_VAR(psg_amp);
			SCAN_VAR(psg_cap);
			SCAN_VAR(psg_dc);
		} else {
			stream.scan(nAction);

			SCAN_VAR(organ_keys);
			SCAN_VAR(organ_count);
			SCAN_VAR(organ_out);
			SCAN_VAR(net_volts);
			SCAN_VAR(net_dc);
			SCAN_VAR(csg_rng);
			SCAN_VAR(csg_noise_count);
			SCAN_VAR(csg_noise_bit);
			SCAN_VAR(csg_noise_out);
			SCAN_VAR(csg_noise_volts);
			SCAN_VAR(csg_vco_volts);
			SCAN_VAR(csg_slf_volts);
			SCAN_VAR(csg_vco_out);
			SCAN_VAR(csg_slf_out);
			SCAN_VAR(csg_control);
		}

		SCAN_VAR(input_mux);
		SCAN_VAR(cnt_eff);
		SCAN_VAR(cnt_nav);
		SCAN_VAR(sprite_x);
		SCAN_VAR(sprite_y);
		SCAN_VAR(sprite_bank);
		SCAN_VAR(flipscreen);
		SCAN_VAR(csound1);
		SCAN_VAR(csound2);
		SCAN_VAR(vblank);
		SCAN_VAR(nExtraCycles);
	}

	return 0;
}


// Laser Battle

static struct BurnRomInfo LaserbatRomDesc[] = {
	{ "lb02.7c",                              0x0800, 0x23a257cd, 1 | BRF_PRG | BRF_ESS }, //  0 S2650 Code
	{ "lb02.6c",                              0x0800, 0xd1d6a67a, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "lb02.5c",                              0x0800, 0x8116f1d3, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "lb02.3c",                              0x0800, 0x443ef61e, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "lb02.2c",                              0x0800, 0x0cb8f5f1, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "lb02.7b",                              0x0800, 0xbdc769d1, 1 | BRF_PRG | BRF_ESS }, //  5
	{ "lb02.6b",                              0x0800, 0x2103646f, 1 | BRF_PRG | BRF_ESS }, //  6
	{ "lb02.5b",                              0x0800, 0x3f8c4246, 1 | BRF_PRG | BRF_ESS }, //  7
	{ "lb02.3b",                              0x0800, 0x3e557d52, 1 | BRF_PRG | BRF_ESS }, //  8
	{ "lb02.2b",                              0x0800, 0x39000248, 1 | BRF_PRG | BRF_ESS }, //  9

	{ "lb02.8g",                              0x0800, 0x4bb9f452, 2 | BRF_GRA           }, // 10 Background Tiles
	{ "lb02.10g",                             0x0800, 0x5fec6517, 2 | BRF_GRA           }, // 11
	{ "lb02.11g",                             0x0800, 0xceaf00a4, 2 | BRF_GRA           }, // 12

	{ "lb02.14l",                             0x0800, 0xd29962d1, 3 | BRF_GRA           }, // 13 Sprites

	{ "82s100_prom",                          0x00f5, 0xc3eb562a, 4 | BRF_GRA           }, // 14 Color Mixing PLA
};

STD_ROM_PICK(Laserbat)
STD_ROM_FN(Laserbat)

struct BurnDriver BurnDrvLaserbat = {
	"laserbat", NULL, NULL, NULL, "1981",
	"Laser Battle\0", NULL, "Zaccaria", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SHOOT | GBF_MAZE, 0,
	NULL, LaserbatRomInfo, LaserbatRomName, NULL, NULL, NULL, NULL, LaserbatInputInfo, LaserbatDIPInfo,
	LaserbatInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x100,
	SCREEN_WIDTH, SCREEN_HEIGHT, 4, 3
};


// Lazarian

static struct BurnRomInfo LazarianRomDesc[] = {
	{ "laz.7c",                               0x0800, 0xa2454cf2, 1 | BRF_PRG | BRF_ESS }, //  0 S2650 Code
	{ "laz.6c",                               0x0800, 0x23ee6013, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "laz.5c",                               0x0800, 0x4234a2ed, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "laz.3c",                               0x0800, 0xe901a636, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "laz.2c",                               0x0800, 0x657ed7c2, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "laz.7b",                               0x0800, 0x43135808, 1 | BRF_PRG | BRF_ESS }, //  5
	{ "laz.6b",                               0x0800, 0x95701e50, 1 | BRF_PRG | BRF_ESS }, //  6
	{ "laz.5b",                               0x0800, 0x685842ba, 1 | BRF_PRG | BRF_ESS }, //  7
	{ "laz.3b",                               0x0800, 0x9ddbe048, 1 | BRF_PRG | BRF_ESS }, //  8
	{ "laz10-62.2b",                          0x1000, 0x4ad9f7af, 1 | BRF_PRG | BRF_ESS }, //  9

	{ "laz.8g",                               0x0800, 0x3cf76c01, 2 | BRF_GRA           }, // 10 Background Tiles
	{ "laz.10g",                              0x0800, 0x256ae65d, 2 | BRF_GRA           }, // 11
	{ "laz.11g",                              0x0800, 0xfec8266a, 2 | BRF_GRA           }, // 12

	{ "laz.14l",                              0x0800, 0xd29962d1, 3 | BRF_GRA           }, // 13 Sprites

	{ "lz82s100.10m",                         0x00f5, 0xc3eb562a, 4 | BRF_GRA           }, // 14 Color Mixing PLA
};

STD_ROM_PICK(Lazarian)
STD_ROM_FN(Lazarian)

struct BurnDriver BurnDrvLazarian = {
	"lazarian", "laserbat", NULL, NULL, "1981",
	"Lazarian\0", NULL, "Zaccaria (Bally Midway license)", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SHOOT | GBF_MAZE, 0,
	NULL, LazarianRomInfo, LazarianRomName, NULL, NULL, NULL, NULL, LaserbatInputInfo, LazarianDIPInfo,
	LaserbatInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x100,
	SCREEN_WIDTH, SCREEN_HEIGHT, 4, 3
};


// Cat and Mouse (type 02 program)

static struct BurnRomInfo CatnmousRomDesc[] = {
	{ "cat_n_mouse_type_02_mem_n_1.7c",       0x0800, 0xd26ec566, 1 | BRF_PRG | BRF_ESS }, //  0 S2650 Code
	{ "cat_n_mouse_type_02_mem_n_2.6c",       0x0800, 0x02a7e36c, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "cat_n_mouse_type_02_mem_n_3.5c",       0x0800, 0xee9f90ee, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "cat_n_mouse_type_02_mem_n_4.3c",       0x0800, 0x71b97af9, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "cat_n_mouse_type_02_mem_n_5.2c",       0x0800, 0x887a1da2, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "cat_n_mouse_type_02_mem_n_6.7b",       0x0800, 0x22e045e9, 1 | BRF_PRG | BRF_ESS }, //  5
	{ "cat_n_mouse_type_02_mem_n_7.6b",       0x0800, 0xaf330ad2, 1 | BRF_PRG | BRF_ESS }, //  6
	{ "cat_n_mouse_type_02_mem_n_8.5b",       0x0800, 0xc7d38401, 1 | BRF_PRG | BRF_ESS }, //  7
	{ "cat_n_mouse_type_02_mem_n_9.3b",       0x0800, 0xc4a33f20, 1 | BRF_PRG | BRF_ESS }, //  8
	{ "cat_n_mouse_type_02_mem_n_10-11.2b",   0x1000, 0x3f7d4b89, 1 | BRF_PRG | BRF_ESS }, //  9

	{ "cat_n_mouse_type_01_mem_n_8g.8g",      0x0800, 0x2b180d4a, 2 | BRF_GRA           }, // 10 Background Tiles
	{ "cat_n_mouse_type_01_mem_n_10g.10g",    0x0800, 0xe5259f9b, 2 | BRF_GRA           }, // 11
	{ "cat_n_mouse_type_01_mem_n_11g.11g",    0x0800, 0x2999f378, 2 | BRF_GRA           }, // 12

	{ "cat_n_mouse_type_01_mem_n_14l.14l",    0x1000, 0x83502383, 3 | BRF_GRA           }, // 13 Sprites

	{ "82s100.10m",                           0x00f5, 0x6b724cdb, 4 | BRF_GRA           }, // 14 Color Mixing PLA

	{ "cat_n_mouse_sound_01_mem_n_1f.1f",     0x1000, 0x473c44de, 5 | BRF_PRG | BRF_ESS }, // 15 M6802 Code
	{ "cat_n_mouse_sound_01_mem_n_1d.1d",     0x1000, 0xf65cb9d0, 5 | BRF_PRG | BRF_ESS }, // 16
	{ "cat_n_mouse_sound_01_mem_n_1e.1e",     0x1000, 0x1bd90c93, 5 | BRF_PRG | BRF_ESS }, // 17
};

STD_ROM_PICK(Catnmous)
STD_ROM_FN(Catnmous)

struct BurnDriver BurnDrvCatnmous = {
	"catnmous", NULL, NULL, NULL, "1982",
	"Cat and Mouse (type 02 program)\0", NULL, "Zaccaria", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_ACTION, 0,
	NULL, CatnmousRomInfo, CatnmousRomName, NULL, NULL, NULL, NULL, CatnmousInputInfo, CatnmousDIPInfo,
	CatnmousInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x100,
	SCREEN_HEIGHT, SCREEN_WIDTH, 3, 4
};


// Cat and Mouse (type 01 program)

static struct BurnRomInfo CatnmousaRomDesc[] = {
	{ "cat_n_mouse_type_01_mem_n_1.7c",       0x0800, 0x0bf9fc06, 1 | BRF_PRG | BRF_ESS }, //  0 S2650 Code
	{ "cat_n_mouse_type_01_mem_n_2.6c",       0x0800, 0xb0e140a0, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "cat_n_mouse_type_01_mem_n_3.5c",       0x0800, 0x7bbc0fe5, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "cat_n_mouse_type_01_mem_n_4.3c",       0x0800, 0x0350531d, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "cat_n_mouse_type_01_mem_n_5.2c",       0x0800, 0x4a26e963, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "cat_n_mouse_type_01_mem_n_6.7b",       0x0800, 0xd8d6a029, 1 | BRF_PRG | BRF_ESS }, //  5
	{ "cat_n_mouse_type_01_mem_n_7.6b",       0x0800, 0xccc871d9, 1 | BRF_PRG | BRF_ESS }, //  6
	{ "cat_n_mouse_type_01_mem_n_8.5b",       0x0800, 0x23783b84, 1 | BRF_PRG | BRF_ESS }, //  7
	{ "cat_n_mouse_type_01_mem_n_9.3b",       0x0800, 0xe99fce4b, 1 | BRF_PRG | BRF_ESS }, //  8
	{ "cat_n_mouse_type_01_mem_n_10.2b",      0x1000, 0x807b7109, 1 | BRF_PRG | BRF_ESS }, //  9

	{ "cat_n_mouse_type_01_mem_n_8g.8g",      0x0800, 0x2b180d4a, 2 | BRF_GRA           }, // 10 Background Tiles
	{ "cat_n_mouse_type_01_mem_n_10g.10g",    0x0800, 0xe5259f9b, 2 | BRF_GRA           }, // 11
	{ "cat_n_mouse_type_01_mem_n_11g.11g",    0x0800, 0x2999f378, 2 | BRF_GRA           }, // 12

	{ "cat_n_mouse_type_01_mem_n_14l.14l",    0x1000, 0x83502383, 3 | BRF_GRA           }, // 13 Sprites

	{ "cnm_82s100.10m",                       0x00f5, 0x6b724cdb, 4 | BRF_GRA           }, // 14 Color Mixing PLA

	{ "cat_n_mouse_sound_01_mem_n_1f.1f",     0x1000, 0x473c44de, 5 | BRF_PRG | BRF_ESS }, // 15 M6802 Code
	{ "cat_n_mouse_sound_01_mem_n_1d.1d",     0x1000, 0xf65cb9d0, 5 | BRF_PRG | BRF_ESS }, // 16
	{ "cat_n_mouse_sound_01_mem_n_1e.1e",     0x1000, 0x1bd90c93, 5 | BRF_PRG | BRF_ESS }, // 17
};

STD_ROM_PICK(Catnmousa)
STD_ROM_FN(Catnmousa)

struct BurnDriver BurnDrvCatnmousa = {
	"catnmousa", "catnmous", NULL, NULL, "1982",
	"Cat and Mouse (type 01 program)\0", NULL, "Zaccaria", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_ACTION, 0,
	NULL, CatnmousaRomInfo, CatnmousaRomName, NULL, NULL, NULL, NULL, CatnmousInputInfo, CatnmousDIPInfo,
	CatnmousInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x100,
	SCREEN_HEIGHT, SCREEN_WIDTH, 3, 4
};
