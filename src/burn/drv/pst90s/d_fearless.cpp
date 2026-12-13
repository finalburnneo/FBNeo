// FinalBurn Neo IGS Fearless Pinocchio driver module
// Based on MAME driver by David Haywood and XingXing

#include "tiles_generic.h"
#include "arm7_intf.h"
#include "timer.h"
#include "xa_intf.h"
#include "ics2115.h"
#include "burn_pal.h"
#include "burn_gun.h"
#include "v3021.h"
#include "dtimer.h"

static UINT8 *AllMem;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *MemEnd;
static UINT8 *DrvInternalROM;
static UINT8 *DrvExternalROM;
static UINT8 *DrvExternalBase;
static UINT8 *DrvMCUROM;
static UINT8 *DrvSpriteROM;
static UINT8 *DrvSoundROM;
static UINT8 *DrvStaticRAM;
static UINT8 *DrvVideoRAM;
static UINT8 *DrvXorTable;
static UINT8 *DrvInternalRAM;
static UINT8 *DrvXaRAM;

static UINT32 irq_enable;
static UINT32 irq_pending;

static UINT8 GPIO;
static UINT16 xa_command;
static UINT16 xa_response_low;
static UINT16 xa_response_high;
static INT32 xa_num_params;
static UINT8 xa_port_dat[4];
static UINT8 xa_port0_latch;
static UINT8 xa_port2_latch;
static UINT8 xa_irq_out;
static UINT8 kbd_sel;

static INT32 trackball_cnt;
static INT32 trackball_axis[2];
static INT32 trackball_axis_pre[2];
static INT32 trackball_axis_diff[2];

// ticket dispenser (fearless, superkds) / hopper (mjzb)
static INT32 disp_power;
static INT32 disp_status;
static INT32 disp_timer;

static INT32 disp_period;		// in frames
static INT32 disp_is_hopper;
static UINT8 disp_motor_bit;

static dtimer irq_timer0;
static dtimer irq_timer1;
static bool frame_odd;

static INT32 nSoundROMLen;
static INT32 nSpriteROMMask;
static INT32 game_select;		// 0 fearless, 1 superkds, 2 mjzb

static UINT16 DrvInputs[2];
static UINT8 DrvKeys[5];
static UINT8 DrvJoy1[16];
static UINT8 DrvJoy2[16];
static UINT8 DrvJoy3[4];		// superkds: digital trackball
static UINT8 DrvMah[5][8];
static UINT8 DrvStart;
static UINT8 DrvDips[2];
static UINT8 DrvReset;
static INT16 Analog[2];

static struct BurnInputInfo FearlessInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 13,	"p1 coin"	},
	{"P2 Coin",			BIT_DIGITAL,	DrvJoy2 + 4,	"p2 coin"	},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy1 + 8,	"p1 up"		},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy1 + 9,	"p1 down"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy1 + 10,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy1 + 11,	"p1 right"	},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 1"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy1 + 15,	"service"	},
	{"Service 2",		BIT_DIGITAL,	DrvJoy1 + 7,	"service2"	},
	{"Service Mode",	BIT_DIGITAL,	DrvJoy2 + 5,	"diag"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Fearless)

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}
static struct BurnInputInfo SuperkdsInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 13,	"p1 coin"	},
	{"P2 Coin",			BIT_DIGITAL,	DrvJoy2 + 4,	"p2 coin"	},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 up"		},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 down"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy3 + 2,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy3 + 3,	"p1 right"	},
	A("P1 Trackball X",	BIT_ANALOG_REL,	&Analog[0],		"p1 x-axis"	),
	A("P1 Trackball Y",	BIT_ANALOG_REL,	&Analog[1],		"p1 y-axis"	),
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 1"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy1 + 15,	"service"	},
	{"Service 2",		BIT_DIGITAL,	DrvJoy1 + 7,	"service2"	},
	{"Service Mode",	BIT_DIGITAL,	DrvJoy2 + 5,	"diag"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};
#undef A

STDINPUTINFO(Superkds)

static struct BurnInputInfo MjzbInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 13,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	&DrvStart,		"p1 start"	},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy1 + 9,	"p1 up"		},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy1 + 10,	"p1 down"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy1 + 11,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy1 + 12,	"p1 right"	},

	{"P1 A",			BIT_DIGITAL,	DrvMah[0] + 0,	"mah a"		},
	{"P1 B",			BIT_DIGITAL,	DrvMah[1] + 0,	"mah b"		},
	{"P1 C",			BIT_DIGITAL,	DrvMah[2] + 0,	"mah c"		},
	{"P1 D",			BIT_DIGITAL,	DrvMah[3] + 0,	"mah d"		},
	{"P1 E",			BIT_DIGITAL,	DrvMah[0] + 1,	"mah e"		},
	{"P1 F",			BIT_DIGITAL,	DrvMah[1] + 1,	"mah f"		},
	{"P1 G",			BIT_DIGITAL,	DrvMah[2] + 1,	"mah g"		},
	{"P1 H",			BIT_DIGITAL,	DrvMah[3] + 1,	"mah h"		},
	{"P1 I",			BIT_DIGITAL,	DrvMah[0] + 2,	"mah i"		},
	{"P1 J",			BIT_DIGITAL,	DrvMah[1] + 2,	"mah j"		},
	{"P1 K",			BIT_DIGITAL,	DrvMah[2] + 2,	"mah k"		},
	{"P1 L",			BIT_DIGITAL,	DrvMah[3] + 2,	"mah l"		},
	{"P1 M",			BIT_DIGITAL,	DrvMah[0] + 3,	"mah m"		},
	{"P1 N",			BIT_DIGITAL,	DrvMah[1] + 3,	"mah n"		},
	{"P1 Kan",			BIT_DIGITAL,	DrvMah[0] + 4,	"mah kan"	},
	{"P1 Reach",		BIT_DIGITAL,	DrvMah[1] + 4,	"mah reach"	},
	{"P1 Bet",			BIT_DIGITAL,	DrvMah[1] + 5,	"mah bet"	},
	{"P1 Chi",			BIT_DIGITAL,	DrvMah[2] + 3,	"mah chi"	},
	{"P1 Ron",			BIT_DIGITAL,	DrvMah[2] + 4,	"mah ron"	},
	{"P1 Pon",			BIT_DIGITAL,	DrvMah[3] + 3,	"mah pon"	},
	{"P1 Last Chance",	BIT_DIGITAL,	DrvMah[4] + 0,	"mah lc"	},
	{"P1 Score",		BIT_DIGITAL,	DrvMah[4] + 1,	"mah score"	},
	{"P1 Double Up",	BIT_DIGITAL,	DrvMah[4] + 2,	"mah wup"	},
	{"P1 Big",			BIT_DIGITAL,	DrvMah[4] + 4,	"mah big"	},
	{"P1 Small",		BIT_DIGITAL,	DrvMah[4] + 5,	"mah small"	},

	{"Key In",			BIT_DIGITAL,	DrvJoy1 + 14,	"service2"	},
	{"Key Out",			BIT_DIGITAL,	DrvJoy2 + 3,	"service3"	},
	{"Payout",			BIT_DIGITAL,	DrvJoy2 + 4,	"payout"	},
	{"Book",			BIT_DIGITAL,	DrvJoy1 + 15,	"service4"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service Mode",	BIT_DIGITAL,	DrvJoy2 + 6,	"diag"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Mjzb)

static struct BurnDIPInfo FearlessDIPList[]=
{
	DIP_OFFSET(0x0b)
	{0x00, 0xff, 0xff, 0x00, NULL					},
	{0x01, 0xff, 0xff, 0x00, NULL					},
};

STDDIPINFO(Fearless)

static struct BurnDIPInfo SuperkdsDIPList[]=
{
	DIP_OFFSET(0x0d)
	{0x00, 0xff, 0xff, 0x01, NULL					},
	{0x01, 0xff, 0xff, 0x0f, NULL					},

	{0   , 0xfe, 0   ,    4, "Scene"				},
	{0x00, 0x01, 0x03, 0x03, "Volcano"				},
	{0x00, 0x01, 0x03, 0x02, "Jungle"				},
	{0x00, 0x01, 0x03, 0x01, "Ice Field"			},
	{0x00, 0x01, 0x03, 0x00, "Ice Field (duplicate)"},

	{0   , 0xfe, 0   ,    2, "Ticket Dispenser"		},
	{0x00, 0x01, 0x04, 0x00, "Off"					},
	{0x00, 0x01, 0x04, 0x04, "On"					},

	{0   , 0xfe, 0   ,   32, "Ticket Payout Table"	},
	{0x00, 0x01, 0xf8, 0xf8, "3 2 2 1 1 0 0 0"		},
	{0x00, 0x01, 0xf8, 0xf0, "3 2 2 2 1 1 1 1"		},
	{0x00, 0x01, 0xf8, 0xe8, "3 2 2 2 2 2 2 2"		},
	{0x00, 0x01, 0xf8, 0xe0, "3 3 3 3 3 3 3 3"		},
	{0x00, 0x01, 0xf8, 0xd8, "6 5 4 3 2 1 0 0"		},
	{0x00, 0x01, 0xf8, 0xd0, "6 5 4 3 3 2 1 1"		},
	{0x00, 0x01, 0xf8, 0xc8, "6 5 4 4 3 3 2 2"		},
	{0x00, 0x01, 0xf8, 0xc0, "6 5 5 4 4 3 3 3"		},
	{0x00, 0x01, 0xf8, 0xb8, "9 7 6 5 3 2 1 0"		},
	{0x00, 0x01, 0xf8, 0xb0, "9 7 6 5 4 3 2 1"		},
	{0x00, 0x01, 0xf8, 0xa8, "9 8 7 6 5 4 3 2"		},
	{0x00, 0x01, 0xf8, 0xa0, "9 8 7 6 5 4 3 3"		},
	{0x00, 0x01, 0xf8, 0x98, "12 10 8 6 5 3 1 0"	},
	{0x00, 0x01, 0xf8, 0x90, "12 10 8 7 5 4 2 1"	},
	{0x00, 0x01, 0xf8, 0x88, "12 10 9 7 6 4 3 2"	},
	{0x00, 0x01, 0xf8, 0x80, "12 10 9 8 6 5 4 3"	},
	{0x00, 0x01, 0xf8, 0x78, "20 17 14 11 8 5 2 0"	},
	{0x00, 0x01, 0xf8, 0x70, "20 17 14 11 9 6 3 1"	},
	{0x00, 0x01, 0xf8, 0x68, "20 17 14 12 9 7 4 2"	},
	{0x00, 0x01, 0xf8, 0x60, "20 17 15 12 10 7 5 3"	},
	{0x00, 0x01, 0xf8, 0x58, "30 25 21 17 12 8 4 0"	},
	{0x00, 0x01, 0xf8, 0x50, "30 25 21 17 13 9 5 1"	},
	{0x00, 0x01, 0xf8, 0x48, "30 26 22 18 14 10 6 2"},
	{0x00, 0x01, 0xf8, 0x40, "30 26 22 18 14 10 6 3"},
	{0x00, 0x01, 0xf8, 0x38, "40 34 28 22 17 11 5 0"},
	{0x00, 0x01, 0xf8, 0x30, "40 34 28 23 17 12 6 1"},
	{0x00, 0x01, 0xf8, 0x28, "40 34 29 23 18 12 7 2"},
	{0x00, 0x01, 0xf8, 0x20, "40 34 29 24 18 13 8 3"},
	{0x00, 0x01, 0xf8, 0x18, "50 42 35 28 21 14 7 0"},
	{0x00, 0x01, 0xf8, 0x10, "50 43 36 29 22 15 8 1"},
	{0x00, 0x01, 0xf8, 0x08, "50 43 36 29 22 15 8 2"},
	{0x00, 0x01, 0xf8, 0x00, "50 43 36 29 23 16 9 3"},

	{0   , 0xfe, 0   ,    2, "Free Play"			},
	{0x01, 0x01, 0x01, 0x01, "Off"					},
	{0x01, 0x01, 0x01, 0x00, "On"					},

	{0   , 0xfe, 0   ,    4, "Coinage"				},
	{0x01, 0x01, 0x06, 0x00, "4 Coins 1 Credits"	},
	{0x01, 0x01, 0x06, 0x02, "3 Coins 1 Credits"	},
	{0x01, 0x01, 0x06, 0x04, "2 Coins 1 Credits"	},
	{0x01, 0x01, 0x06, 0x06, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    2, "Demo Sounds"			},
	{0x01, 0x01, 0x08, 0x00, "Off"					},
	{0x01, 0x01, 0x08, 0x08, "On"					},

	{0   , 0xfe, 0   ,    8, "Slave ID"				},
	{0x01, 0x01, 0x70, 0x70, "0"					},
	{0x01, 0x01, 0x70, 0x60, "1"					},
	{0x01, 0x01, 0x70, 0x50, "2"					},
	{0x01, 0x01, 0x70, 0x40, "3"					},
	{0x01, 0x01, 0x70, 0x30, "4"					},
	{0x01, 0x01, 0x70, 0x20, "5"					},
	{0x01, 0x01, 0x70, 0x10, "6"					},
	{0x01, 0x01, 0x70, 0x00, "Single"				},

	{0   , 0xfe, 0   ,    2, "Language"				},
	{0x01, 0x01, 0x80, 0x80, "Chinese"				},
	{0x01, 0x01, 0x80, 0x00, "English"				},
};

STDDIPINFO(Superkds)

static struct BurnDIPInfo MjzbDIPList[]=
{
	DIP_OFFSET(0x25)
	{0x00, 0xff, 0xff, 0xff, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    4, "Coinage"				},
	{0x00, 0x01, 0x03, 0x03, "1 Coin  1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "1 Coin  5 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  10 Credits"	},

	{0   , 0xfe, 0   ,    4, "Key-In Rate"			},
	{0x00, 0x01, 0x0c, 0x0c, "10"					},
	{0x00, 0x01, 0x0c, 0x08, "20"					},
	{0x00, 0x01, 0x0c, 0x04, "50"					},
	{0x00, 0x01, 0x0c, 0x00, "100"					},

	{0   , 0xfe, 0   ,    2, "Credit Limit"			},
	{0x00, 0x01, 0x10, 0x10, "1000"					},
	{0x00, 0x01, 0x10, 0x00, "2000"					},

	{0   , 0xfe, 0   ,    2, "Demo Sounds"			},
	{0x00, 0x01, 0x80, 0x00, "Off"					},
	{0x00, 0x01, 0x80, 0x80, "On"					},

	{0   , 0xfe, 0   ,    4, "Double Up Jackpot"	},
	{0x01, 0x01, 0x03, 0x03, "500"					},
	{0x01, 0x01, 0x03, 0x02, "1000"					},
	{0x01, 0x01, 0x03, 0x01, "1500"					},
	{0x01, 0x01, 0x03, 0x00, "2000"					},

	{0   , 0xfe, 0   ,    2, "Double Up Game"		},
	{0x01, 0x01, 0x10, 0x00, "Off"					},
	{0x01, 0x01, 0x10, 0x10, "On"					},

	{0   , 0xfe, 0   ,    2, "Double Up Game Name"	},
	{0x01, 0x01, 0x20, 0x20, "Double Up"			},
	{0x01, 0x01, 0x20, 0x00, "Continue Play"		},

	{0   , 0xfe, 0   ,    2, "Controls"				},
	{0x01, 0x01, 0x40, 0x40, "Mahjong"				},
	{0x01, 0x01, 0x40, 0x00, "Joystick"				},
};

STDDIPINFO(Mjzb)

static void trigger_irq(INT32 num)
{
	if ((irq_enable & (1 << num)) == 0)
	{
		irq_pending &= ~(1 << num);
		Arm7SetIRQLine(CPU_IRQLINE_IRQ, CPU_IRQSTATUS_AUTO);
	}
}

// ticket dispenser / hopper (see MAME machine/ticket.cpp)
static void dispenser_motor_w(INT32 state)
{
	if (state && !disp_power)
	{
		disp_timer = disp_period;
		disp_power = 1;
		disp_status = 0;
	}
	else if (!state && disp_power)
	{
		if (!disp_is_hopper || !disp_status)
			disp_timer = 0;

		disp_power = 0;
	}
}

static void dispenser_update() // once per frame
{
	if (disp_timer == 0 || --disp_timer != 0) return;

	if (disp_power)
	{
		disp_status ^= 1;
		disp_timer = disp_period;
	}
	else if (disp_is_hopper)
	{
		disp_status ^= 1;
	}
}

// the internal rom programs a 256-byte table that is xored with the upper byte of every
// 16-bit word of the external rom (indexed by 32-bit word address), keep the external
// rom in sync with it whenever an entry changes
static void xor_table_w(INT32 offset, UINT8 data)
{
	UINT8 diff = DrvXorTable[offset] ^ data;
	if (diff == 0) return;

	DrvXorTable[offset] = data;

	for (INT32 i = offset * 4; i < 0x80000; i += 0x400) {
		DrvExternalROM[i + 1] ^= diff;
		DrvExternalROM[i + 3] ^= diff;
	}
}

static void xor_table_rebuild()
{
	memcpy (DrvExternalROM, DrvExternalBase, 0x80000);

	for (INT32 i = 0; i < 0x80000; i += 4) {
		UINT8 x = DrvXorTable[(i >> 2) & 0xff];
		DrvExternalROM[i + 1] ^= x;
		DrvExternalROM[i + 3] ^= x;
	}
}

static void cpld_w(INT32 offset, UINT32 data)
{
	switch (offset)
	{
		case 0x0:
			kbd_sel = data & 0x1f;
		return;

		case 0x8:
			// bit 2 & 3 - coin counters
			dispenser_motor_w((data >> disp_motor_bit) & 1);
		return;
	}
}

static void xa_cmd_w(UINT16 data)
{
	xa_command = data;

	xa_num_params--;
	if (xa_num_params <= 0)
		xa_num_params = xa_command & 0x00ff;

	xaSetIRQLine(0, 1);
}

// IGS027A internal peripherals (timers / irq controller), accessed with any width
static INT32 igs027_periph_w(UINT32 address, UINT32 data)
{
	switch (address)
	{
		case 0x70000100:
			irq_timer0.start(25000000 / ((data & 0xff) / 2 + ((data & 0xff) < 2)), 0, 1, 1);
		return 1;

		case 0x70000104:
			irq_timer1.start(25000000 / ((data & 0xff) / 2 + ((data & 0xff) < 2)), 0, 1, 1);
		return 1;

		case 0x70000200:
			irq_enable = data & 0xff;
		return 1;
	}

	if ((address & 0xfffff000) == 0x70000000) return 1; // other timer/irq regs - ignored

	return 0;
}

static void main_write_byte(UINT32 address, UINT8 data)
{
	if ((address & 0xfffffc00) == 0x50000000) {
		if ((address & 3) == 0) xor_table_w((address >> 2) & 0xff, data);
		return;
	}

	if ((address & 0xfffffff0) == 0x68000000) {
		if ((address & 3) == 0) cpld_w(address & 0x0c, data);
		return;
	}

	switch (address)
	{
		case 0x28000000:
			v3021Write(data);
		return;

		case 0x40000018:
			GPIO = data;
		return;

	}

	if (igs027_periph_w(address, data)) return;

	bprintf (0, _T("MWB: %8.8x %2.2x\n"), address, data);
}

static void main_write_word(UINT32 address, UINT16 data)
{
	if ((address & 0xfffffc00) == 0x50000000) {
		if ((address & 2) == 0) xor_table_w((address >> 2) & 0xff, data & 0xff);
		return;
	}

	if ((address & 0xfffffff0) == 0x68000000) {
		if ((address & 2) == 0) cpld_w(address & 0x0c, data);
		return;
	}

	switch (address)
	{
		case 0x38008000:
		case 0x38008100:
		case 0x38008200:
		case 0x38008700:
		return;

		case 0x38008500:
			xa_cmd_w(data);
		return;
	}

	if (igs027_periph_w(address, data)) return;

	bprintf (0, _T("MWW: %8.8x %4.4x\n"), address, data);
}

static void main_write_long(UINT32 address, UINT32 data)
{
	if ((address & 0xfffffc00) == 0x50000000) {
		xor_table_w((address >> 2) & 0xff, data & 0xff);
		return;
	}

	if ((address & 0xfffffff0) == 0x68000000) {
		cpld_w(address & 0x0c, data);
		return;
	}

	switch (address)
	{
		case 0x38008500:
			xa_cmd_w(data);
		return;

		case 0x40000008:
		return; // GPIO
	}

	if (igs027_periph_w(address, data)) return;

	bprintf (0, _T("MWL: %8.8x %8.8x\n"), address, data);
}

// trackball is read through the XA (serial), handled here until that is emulated
static UINT32 xa_r(INT32 offset)
{
	UINT32 data = ~0;

	switch (offset)
	{
		case 0:
		{
			data = xa_response_low;

			if (xa_command == 0xa301)
			{
				switch (trackball_cnt++)
				{
					case 0:
						data = 0x80;
						for (INT32 i = 0; i < 2; i++)
						{
							trackball_axis_pre[i] = trackball_axis[i];
							trackball_axis[i] = (game_select == 1) ? BurnTrackballRead(0, i) : 0;
							if (trackball_axis[i] & 0x80)
								trackball_axis[i] -= 0x100;
							trackball_axis_diff[i] = trackball_axis[i] - trackball_axis_pre[i];
							if (trackball_axis_diff[i] >= 128)
								trackball_axis_diff[i] -= 256;
							if (trackball_axis_diff[i] <= -128)
								trackball_axis_diff[i] += 256;
						}
					break;

					case 1:
						data = 0x80;
					break;

					case 2:
						data = (trackball_axis_diff[0] - trackball_axis_diff[1]) / 2;
					break;

					case 3:
						data = (trackball_axis_diff[0] + trackball_axis_diff[1]) / 2;
					break;

					default:
						trackball_cnt = 0;
					break;
				}
			}
		}
		break;

		case 0x80:
			data = xa_response_high;
		break;
	}

	return data;
}

static void xa_arm_irq_w(INT32 state)
{
	if (xa_irq_out != state) {
		xa_irq_out = state;

		if (state) trigger_irq(3);
	}
}

static UINT8 xa_port_r(UINT32 port)
{
	switch (port)
	{
		case 0: return xa_port0_latch;
		case 1: return xa_port_dat[1];
		case 2: return xa_port2_latch;
		case 3: return xa_port_dat[3];
	}

	return 0xff;
}

static void xa_port_w(UINT32 port, UINT8 data)
{
	switch (port)
	{
		case 0:
			xa_port_dat[0] = data;
		return;

		case 1:
			xa_port_dat[1] = data;
			xa_arm_irq_w((data >> 3) & 1);
		return;

		case 2:
			xa_port_dat[2] = data;
		return;

		case 3:
		{
			UINT8 falling = xa_port_dat[3] & ~data;
			xa_port_dat[3] = data;

			if (falling & 0x80) // read strobe
			{
				if (!(data & 0x10))
				{
					xa_port0_latch = ics2115read(xa_port_dat[1] & 7);
				}
				else if (!(data & 0x20))
				{
					xa_port2_latch = xa_command >> 8;
					xa_port0_latch = xa_command & 0x00ff;
				}
			}

			if (falling & 0x40) // write strobe
			{
				if (!(data & 0x10))
				{
					ics2115write(xa_port_dat[1] & 7, xa_port_dat[0]);
				}
				else if (!(data & 0x20))
				{
					UINT16 dat = (xa_port_dat[2] << 8) | xa_port_dat[0];
					switch (xa_port_dat[1] & 7)
					{
						case 1: xa_response_high = dat; break;
						case 2: xa_response_low  = dat; break;
					}
				}
			}
		}
		return;
	}
}

static UINT16 inputs_r(INT32 port)
{
	if (port == 0)
	{
		if (game_select == 2) // mjzb - mahjong keyboard on bits 0-5
		{
			UINT8 kbd = 0xff;
			for (INT32 i = 0; i < 5; i++) {
				if (kbd_sel & (1 << i)) kbd &= DrvKeys[i];
			}

			return (DrvInputs[0] & 0xffc0) | (kbd & 0x3f);
		}

		return DrvInputs[0];
	}

	if (game_select == 2) // hopper
		return (DrvInputs[1] & 0xff7f) | (disp_status ? 0 : 0x80);

	return (DrvInputs[1] & 0xfff7) | (disp_status ? 0 : 0x08); // ticket
}

static UINT8 irq_pending_r()
{
	UINT8 data = irq_pending;
	irq_pending = 0xff;
	return data;
}

static UINT8 main_read_byte(UINT32 address)
{
	switch (address)
	{
		case 0x28000000:
			return v3021Read();

		case 0x58000000:
		case 0x58000001:
			return inputs_r(0) >> ((address & 1) * 8);

		case 0x58100000:
		case 0x58100001:
			return inputs_r(1) >> ((address & 1) * 8);

		case 0x70000200:
			return irq_pending_r();
	}

	bprintf (0, _T("MRB: %8.8x\n"), address);

	return 0;
}

static UINT16 main_read_word(UINT32 address)
{
	switch (address)
	{
		case 0x38008500:
			return xa_r(0);

		case 0x38008582:
			return xa_r(0x80);

		case 0x58000000:
			return inputs_r(0);

		case 0x58100000:
			return inputs_r(1);

		case 0x70000200:
			return irq_pending_r();
	}

	if ((address & 0xffffff00) == 0x38008500) return 0xffff;

	bprintf (0, _T("MRW: %8.8x\n"), address);

	return 0;
}

static UINT32 main_read_long(UINT32 address)
{
	switch (address)
	{
		case 0x38008500:
			return xa_r(0);

		case 0x38008580:
			return xa_r(0x80) << 16;

		case 0x4000000c:
		{
			UINT16 ret = 0xff;
			if ((GPIO & 0x01) == 0) ret &= DrvDips[0];
			if ((GPIO & 0x02) == 0) ret &= DrvDips[1];
			return 0x2000 | (ret << 3);
		}

		case 0x58000000:
			return inputs_r(0);

		case 0x58100000:
			return inputs_r(1);

		case 0x70000200:
			return irq_pending_r();
	}

	if ((address & 0xffffff00) == 0x38008500) return ~0;

	bprintf (0, _T("MRL: %8.8x\n"), address);

	return 0;
}

static void ics_irq_cb(INT32 state)
{
	xaSetIRQLine(2, state);
}

static void irq_timer0_cb(INT32)
{
	trigger_irq(0);
}

static void irq_timer1_cb(INT32)
{
	trigger_irq(1);
}

static INT32 DrvDoReset()
{
	memset (AllRam, 0, RamEnd - AllRam);

	xor_table_rebuild();

	Arm7Open(0);
	Arm7Reset();
	Arm7Close();

	xaOpen(0);
	xaReset();
	xaClose();

	ics2115_reset();

	timerReset();

	irq_enable = 0xff;
	irq_pending = 0xff;

	GPIO = 0;
	xa_command = 0;
	xa_response_low = 0;
	xa_response_high = 0;
	xa_num_params = 0;
	memset(xa_port_dat, 0, sizeof(xa_port_dat));
	xa_port0_latch = 0;
	xa_port2_latch = 0;
	xa_irq_out = 0;
	kbd_sel = 0;

	trackball_cnt = 0;
	memset(trackball_axis, 0, sizeof(trackball_axis));
	memset(trackball_axis_pre, 0, sizeof(trackball_axis_pre));
	memset(trackball_axis_diff, 0, sizeof(trackball_axis_diff));

	disp_power = 0;
	disp_status = 0;
	disp_timer = 0;

	frame_odd = false;

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvInternalROM		= Next; Next += 0x0004000;
	DrvExternalROM		= Next; Next += 0x0080000;
	DrvExternalBase		= Next; Next += 0x0080000;
	DrvMCUROM			= Next; Next += 0x0010000;
	DrvSpriteROM		= Next; Next += 0x4000000;
	DrvSoundROM			= Next; Next += 0x0800000;

	BurnPalette			= (UINT32*)Next; Next += 0x2000 * sizeof(UINT32);

	DrvStaticRAM		= Next; Next += 0x0010000; // nvram

	AllRam				= Next;

	BurnPalRAM			= Next; Next += 0x0004000;
	DrvVideoRAM			= Next; Next += 0x0002000;
	DrvXorTable			= Next; Next += 0x0000100;
	DrvInternalRAM		= Next; Next += 0x0001000;
	DrvXaRAM			= Next; Next += 0x0000800;

	RamEnd				= Next;

	MemEnd				= Next;

	return 0;
}

#define IGS27_CRYPT1		if ((i & 0x040480) != 0x000080) x ^= 0x0001;
#define IGS27_CRYPT2_ALT	if ((i & 0x004008) == 0x004008) x ^= 0x0002;
#define IGS27_CRYPT3		if ((i & 0x080030) == 0x080010) x ^= 0x0004;
#define IGS27_CRYPT3_ALT2	if ((i & 0x000030) == 0x000010) x ^= 0x0004;
#define IGS27_CRYPT4		if ((i & 0x000242) != 0x000042) x ^= 0x0008;
#define IGS27_CRYPT5		if ((i & 0x008100) == 0x008000) x ^= 0x0010;
#define IGS27_CRYPT6		if ((i & 0x002004) != 0x000004) x ^= 0x0020;
#define IGS27_CRYPT6_ALT	if ((i & 0x022004) != 0x000004) x ^= 0x0020;
#define IGS27_CRYPT7		if ((i & 0x011800) != 0x010000) x ^= 0x0040;
#define IGS27_CRYPT7_ALT	if ((i & 0x001800) != 0x000000) x ^= 0x0040;
#define IGS27_CRYPT8		if ((i & 0x004820) == 0x004820) x ^= 0x0080;

static void superkds_decrypt()
{
	UINT16 *src = (UINT16*)DrvExternalBase;

	for (INT32 i = 0; i < 0x80000 / 2; i++)
	{
		UINT16 x = 0;

		IGS27_CRYPT1
		IGS27_CRYPT2_ALT
		IGS27_CRYPT3
		IGS27_CRYPT4
		IGS27_CRYPT6
		IGS27_CRYPT7
		IGS27_CRYPT8

		src[i] ^= BURN_ENDIAN_SWAP_INT16(x);
	}
}

static void fearless_decrypt()
{
	UINT16 *src = (UINT16*)DrvExternalBase;

	for (INT32 i = 0; i < 0x80000 / 2; i++)
	{
		UINT16 x = 0;

		IGS27_CRYPT1
		IGS27_CRYPT3_ALT2
		IGS27_CRYPT4
		IGS27_CRYPT6
		IGS27_CRYPT7
		IGS27_CRYPT8

		src[i] ^= BURN_ENDIAN_SWAP_INT16(x);
	}
}

static void mjzb_decrypt()
{
	UINT16 *src = (UINT16*)DrvExternalBase;

	for (INT32 i = 0; i < 0x80000 / 2; i++)
	{
		UINT16 x = 0;

		IGS27_CRYPT1
		IGS27_CRYPT2_ALT
		IGS27_CRYPT3_ALT2
		IGS27_CRYPT4
		IGS27_CRYPT5
		IGS27_CRYPT6_ALT
		IGS27_CRYPT7_ALT
		IGS27_CRYPT8

		src[i] ^= BURN_ENDIAN_SWAP_INT16(x);
	}
}

static INT32 DrvLoadRoms()
{
	char* pRomName;
	struct BurnRomInfo ri;

	UINT8 *pLoad[6] = { 0, DrvInternalROM, DrvExternalBase, DrvMCUROM, DrvSpriteROM, DrvSoundROM };

	for (INT32 i = 0; !BurnDrvGetRomName(&pRomName, i, 0); i++)
	{
		BurnDrvGetRomInfo(&ri, i);

		if ((ri.nType & 0x0f) && (ri.nType & 0x0f) != 4)
		{
			if (BurnLoadRom(pLoad[(ri.nType & 0xf)], i, 1)) return 1;
			pLoad[(ri.nType & 0xf)] += ri.nLen;
			continue;
		}

		if ((ri.nType & 0x0f) == 4)
		{
			if (BurnLoadRomExt(pLoad[(ri.nType & 0xf)] + 0, i + 0, 4, LD_GROUP(2))) return 1;
			if (BurnLoadRomExt(pLoad[(ri.nType & 0xf)] + 2, i + 1, 4, LD_GROUP(2))) return 1;
			pLoad[(ri.nType & 0xf)] += ri.nLen * 2;
			i++;
			continue;
		}
	}

	nSpriteROMMask = 1;
	while (nSpriteROMMask < (pLoad[4] - DrvSpriteROM)) nSpriteROMMask <<= 1;
	nSpriteROMMask -= 1;
	nSoundROMLen = pLoad[5] - DrvSoundROM;

	return 0;
}

static INT32 DrvInit(void (*pDecryptCallback)(), INT32 game)
{
	game_select = game;

	BurnAllocMemIndex();

	if (DrvLoadRoms()) return 1;

	if (pDecryptCallback) {
		pDecryptCallback();
	}

	Arm7Init(0);
	Arm7Open(0);
	Arm7MapMemory(DrvInternalROM,			0x00000000, 0x00003fff, MAP_ROM);
	Arm7MapMemory(DrvExternalROM,			0x08000000, 0x0807ffff, MAP_ROM);
	Arm7MapMemory(DrvInternalRAM,			0x10000000, 0x100003ff, MAP_RAM);
	Arm7MapMemory(DrvStaticRAM,				0x18000000, 0x1800ffff, MAP_RAM);
	Arm7MapMemory(DrvVideoRAM,				0x38000000, 0x38001fff, MAP_RAM);
	Arm7MapMemory(BurnPalRAM,				0x38004000, 0x38007fff, MAP_RAM);
	Arm7SetWriteByteHandler(main_write_byte);
	Arm7SetWriteWordHandler(main_write_word);
	Arm7SetWriteLongHandler(main_write_long);
	Arm7SetReadByteHandler(main_read_byte);
	Arm7SetReadWordHandler(main_read_word);
	Arm7SetReadLongHandler(main_read_long);
	Arm7Close();

	xaInit(0, 50000000/15);
	xaOpen(0);
	xaMapMemory(DrvMCUROM, 0x000000, 0x00ffff, 1);     // program ROM, read/fetch only (mx10exa: 64K internal ROM)
	xaMapDataMemory(DrvXaRAM, 0x000000, 0x0007ff, 3);  // data RAM, read+write (mx10exa: 2K internal RAM)
	xaSetPortReadHandler(xa_port_r);
	xaSetPortWriteHandler(xa_port_w);
	xaClose();

	v3021Init();

	ics2115_init(ics_irq_cb, DrvSoundROM, nSoundROMLen);
	ics_2115_set_volume(2.00);

	BurnTimerAttachXa(50000000/15);

	timerInit();
	timerAdd(irq_timer0, 0, irq_timer0_cb);
	timerAdd(irq_timer1, 0, irq_timer1_cb);

	if (game_select == 2) {
		disp_is_hopper = 1;
		disp_period = 3;		// 50ms
		disp_motor_bit = 6;
	} else {
		disp_is_hopper = 0;
		disp_period = 12;		// 200ms
		disp_motor_bit = 7;
	}

	BurnTrackballInit(1);

	GenericTilesInit();

	DrvDoReset();

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	timerExit();

	Arm7Exit();
	xaExit();
	ics2115_exit();
	v3021Exit();

	BurnTrackballExit();

	BurnFreeMemIndex();

	return 0;
}

static void draw_sprites()
{
	UINT16 *ram = (UINT16*)DrvVideoRAM;

	for (INT32 i = 0; i < 0x2000 / 0x10; i++)
	{
		INT32 xpos    =  BURN_ENDIAN_SWAP_INT16(ram[(i * 8) + 0]);
		INT32 ypos    =  BURN_ENDIAN_SWAP_INT16(ram[(i * 8) + 1]);
		INT32 height  =  BURN_ENDIAN_SWAP_INT16(ram[(i * 8) + 2]) & 0x3ff;
		INT32 width   =  BURN_ENDIAN_SWAP_INT16(ram[(i * 8) + 3]) & 0x3ff;
		INT32 color   =  BURN_ENDIAN_SWAP_INT16(ram[(i * 8) + 4]) & 0x003f;
		INT32 flipx   = ~BURN_ENDIAN_SWAP_INT16(ram[(i * 8) + 4]) & 0x0100;
		INT32 rom_msb =  BURN_ENDIAN_SWAP_INT16(ram[(i * 8) + 5]);
		INT32 rom_lsb =  BURN_ENDIAN_SWAP_INT16(ram[(i * 8) + 6]);

		UINT32 romoffset = rom_msb | (rom_lsb << 16);

		if ((romoffset == 0) || (romoffset == 0xffffffff))
			continue;

		if (xpos & 0x8000) xpos -= 0x10000;
		if (ypos & 0x8000) ypos -= 0x10000;

		width = (width + 1) << 2;
		height = height + 1;

		romoffset = (romoffset << 2) & nSpriteROMMask;
		if ((romoffset + (width * height)) > 0x4000000) continue;

		DrawCustomMaskTile(pTransDraw, width, height, 0, xpos, ypos, flipx, 0, color, 7, 0, 0, DrvSpriteROM + romoffset);
	}
}

static INT32 DrvDraw()
{
	if (BurnRecalc) {
		BurnPaletteUpdate_xBBBBBGGGGGRRRRR();
		BurnRecalc = 1;
	}

	BurnTransferClear(0x3ff);

	draw_sprites();

	BurnTransferCopy(BurnPalette);

	return 0;
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset();
	}

	Arm7NewFrame();
	xaNewFrame();

	{
		memset(DrvInputs, 0xff, sizeof(DrvInputs));

		for (INT32 i = 0; i < 16; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
		}

		if (game_select == 1)
		{
			BurnTrackballConfig(0, AXIS_NORMAL, AXIS_NORMAL);
			BurnTrackballFrame(0, Analog[0], Analog[1], 0x01, 0x20);
			BurnTrackballUDLR(0, DrvJoy3[0], DrvJoy3[1], DrvJoy3[2], DrvJoy3[3]);
			BurnTrackballUpdate(0);
		}

		if (game_select == 2)
		{
			memset (DrvKeys, 0xff, sizeof(DrvKeys));

			if (DrvDips[1] & 0x40) // mahjong panel
			{
				DrvInputs[0] |= 0x1e00; // joystick inactive

				for (INT32 i = 0; i < 5; i++) {
					for (INT32 j = 0; j < 8; j++) {
						DrvKeys[i] ^= (DrvMah[i][j] & 1) << j;
					}
				}

				DrvKeys[0] ^= (DrvStart & 1) << 5;
			}
			else // joystick panel
			{
				DrvInputs[0] ^= (DrvStart & 1) << 8;
				DrvInputs[1] ^= (DrvMah[0][0] & 1) << 0; // A
				DrvInputs[1] ^= (DrvMah[1][0] & 1) << 1; // B
				DrvInputs[1] ^= (DrvMah[2][0] & 1) << 2; // C
			}
		}
	}

	INT32 nInterleave = 4166;
	INT32 nCyclesTotal[3] = { 25000000 / 60, (50000000/15) / 60, 25000000 / 60 };
	INT32 nCyclesDone[3] = { 0, 0, 0 };

	Arm7Open(0);
	xaOpen(0);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		CPU_RUN(0, Arm7);

		CPU_RUN_TIMER(1);

		CPU_RUN(2, timer);

		if (i == (nInterleave - 1) && frame_odd) Arm7SetIRQLine(CPU_IRQLINE_FIRQ, CPU_IRQSTATUS_AUTO);
	}

	xaClose();
	Arm7Close();

	frame_odd = !frame_odd;

	dispenser_update();

	if (pBurnSoundOut) {
		ics2115_update(nBurnSoundLen);
	}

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

	if (nAction & ACB_VOLATILE) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");

		Arm7Scan(nAction);
		xaScan(nAction);
		ics2115_scan(nAction, pnMin);
		v3021Scan();
		timerScan();

		if (game_select == 1) BurnTrackballScan();

		SCAN_VAR(irq_enable);
		SCAN_VAR(irq_pending);
		SCAN_VAR(GPIO);
		SCAN_VAR(xa_command);
		SCAN_VAR(xa_response_low);
		SCAN_VAR(xa_response_high);
		SCAN_VAR(xa_num_params);
		SCAN_VAR(xa_port_dat);
		SCAN_VAR(xa_port0_latch);
		SCAN_VAR(xa_port2_latch);
		SCAN_VAR(xa_irq_out);
		SCAN_VAR(kbd_sel);
		SCAN_VAR(trackball_cnt);
		SCAN_VAR(trackball_axis);
		SCAN_VAR(trackball_axis_pre);
		SCAN_VAR(trackball_axis_diff);
		SCAN_VAR(disp_power);
		SCAN_VAR(disp_status);
		SCAN_VAR(disp_timer);
		SCAN_VAR(frame_odd);
	}

	if (nAction & ACB_NVRAM) {
		ScanVar(DrvStaticRAM, 0x10000, "NV RAM");
	}

	if (nAction & ACB_WRITE) {
		xor_table_rebuild();
	}

	return 0;
}


// Fearless Pinocchio (V101US)

static struct BurnRomInfo fearlessRomDesc[] = {
	{ "fearless_igs027a.bin", 		0x004000, 0x2121f01b, 1 | BRF_ESS | BRF_PRG }, //  0 ARM7 Internal Code

	{ "fearlessp_v-101us.u37", 		0x080000, 0x2522873c, 2 | BRF_ESS | BRF_PRG }, //  1 ARM7 External Code

	{ "o7.u33", 					0x010000, 0x7dae4900, 3 | BRF_ESS | BRF_PRG }, //  2 MX10EXAQC Code

	{ "fearlessp_u7_cg-0l.u7",   	0x800000, 0xca254db4, 4 | BRF_GRA },           //  3 Sprites
	{ "fearlessp_u6_cg-0h.u6",   	0x800000, 0x02d8bbbf, 4 | BRF_GRA },           //  4
	{ "fearlessp_u14_cg-1l.u14", 	0x800000, 0x7fe312d2, 4 | BRF_GRA },           //  5
	{ "fearlessp_u13_cg-1h.u13", 	0x800000, 0xc9d2a56d, 4 | BRF_GRA },           //  6
	{ "fearlessp_u18_cg-2l.u18", 	0x800000, 0x07623d66, 4 | BRF_GRA },           //  7
	{ "fearlessp_u17_cg-2h.u17", 	0x800000, 0x756fe1f2, 4 | BRF_GRA },           //  8

	{ "fearlessp_u25_music0.u25", 	0x400000, 0xa015b9b1, 5 | BRF_SND },           //  9 ICS2115 Samples
	{ "fearlessp_u26_music1.u26", 	0x400000, 0x9d5f18da, 5 | BRF_SND },           // 10
};

STD_ROM_PICK(fearless)
STD_ROM_FN(fearless)

static INT32 FearlessInit()
{
	return DrvInit(fearless_decrypt, 0);
}

struct BurnDriver BurnDrvFearless = {
	"fearless", NULL, NULL, NULL, "2006",
	"Fearless Pinocchio (V101US)\0", NULL, "IGS (American Alpha license)", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SCRFIGHT, 0,
	NULL, fearlessRomInfo, fearlessRomName, NULL, NULL, NULL, NULL, FearlessInputInfo, FearlessDIPInfo,
	FearlessInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 0x2000,
	640, 480, 4, 3
};


// Super Kids / Jiu Nan Xiao Yingxiong (S019CN)

static struct BurnRomInfo superkdsRomDesc[] = {
	{ "superkids_igs027a.bin", 		0x004000, 0x9a8e790d, 1 | BRF_ESS | BRF_PRG }, //  0 ARM7 Internal Code

	{ "superkids_s019cn.u37", 		0x080000, 0x1a7f17dd, 2 | BRF_ESS | BRF_PRG }, //  1 ARM7 External Code

	{ "superkids_mx10exa.u33", 		0x010000, 0x8baf5ba2, 3 | BRF_ESS | BRF_PRG }, //  2 MX10EXAQC Code

	{ "superkids_cg-0l.u7",  		0x800000, 0x6c4eff23, 4 | BRF_GRA },           //  3 Sprites
	{ "superkids_cg-0h.u6",  		0x800000, 0xb797b0b6, 4 | BRF_GRA },           //  4
	{ "superkids_cg-1l.u14", 		0x800000, 0x57081c96, 4 | BRF_GRA },           //  5
	{ "superkids_cg-1h.u13", 		0x800000, 0xcd1e41ef, 4 | BRF_GRA },           //  6

	{ "superkids_music0.u25", 		0x400000, 0xd7c37216, 5 | BRF_SND },           //  7 ICS2115 Samples
	{ "superkids_music1.u26", 		0x400000, 0x5f080dbf, 5 | BRF_SND },           //  8
};

STD_ROM_PICK(superkds)
STD_ROM_FN(superkds)

static INT32 SuperkdsInit()
{
	return DrvInit(superkds_decrypt, 1);
}

struct BurnDriver BurnDrvSuperkds = {
	"superkds", NULL, NULL, NULL, "2005",
	"Super Kids / Jiu Nan Xiao Yingxiong (S019CN)\0", NULL, "IGS (Golden Dragon Amusement license)", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_MISC, 0,
	NULL, superkdsRomInfo, superkdsRomName, NULL, NULL, NULL, NULL, SuperkdsInputInfo, SuperkdsDIPInfo,
	SuperkdsInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 0x2000,
	640, 480, 4, 3
};


// Majiang Zhengba (V103CN)

static struct BurnRomInfo mjzbRomDesc[] = {
	{ "igs027_a7.u50", 				0x004000, 0x0b9e8477, 1 | BRF_ESS | BRF_PRG }, //  0 ARM7 Internal Code

	{ "mjzbv-103cn.u37", 			0x080000, 0x269e88b5, 2 | BRF_ESS | BRF_PRG }, //  1 ARM7 External Code

	{ "a9.u38", 					0x010000, 0x7dae4900, 3 | BRF_ESS | BRF_PRG }, //  2 MX10EXAQC Code

	{ "mjzb_cg_u7.u7",   			0x800000, 0x9a09b5d9, 4 | BRF_GRA },           //  3 Sprites
	{ "mjzb_cg_u6.u6",   			0x800000, 0x6f78c584, 4 | BRF_GRA },           //  4
	{ "mjzb_cg_u14.u14", 			0x800000, 0x87d9f66e, 4 | BRF_GRA },           //  5
	{ "mjzb_cg_u13.u13", 			0x800000, 0xbcd686b2, 4 | BRF_GRA },           //  6

	{ "mjzb_sp_u25.u25", 			0x200000, 0x28ff3b6e, 5 | BRF_SND },           //  7 ICS2115 Samples
	{ "mjzb_sp_u26.u26", 			0x200000, 0xd87108f5, 5 | BRF_SND },           //  8
};

STD_ROM_PICK(mjzb)
STD_ROM_FN(mjzb)

static INT32 MjzbInit()
{
	return DrvInit(mjzb_decrypt, 2);
}

struct BurnDriver BurnDrvMjzb = {
	"mjzb", NULL, NULL, NULL, "2003",
	"Majiang Zhengba (V103CN)\0", NULL, "IGS", "Miscellaneous",
	L"\u9ebb\u5c06\u4e89\u9738 (V103CN)\0", NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_MAHJONG, 0,
	NULL, mjzbRomInfo, mjzbRomName, NULL, NULL, NULL, NULL, MjzbInputInfo, MjzbDIPInfo,
	MjzbInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 0x2000,
	640, 480, 4, 3
};
