// FinalBurn Neo - Namco System 11 driver
// Based on the hardware description, memory maps and keycus behaviour
// documented in MAME's namcos11.cpp / ns11prot.cpp (smf, Ryan Holtz, and others)

#include "tiles_generic.h"
#include "psx_intf.h"
#include "m377_intf.h"
#include "c352.h"
#include "burn_gun.h"

#define S11_MAINROM			1
#define S11_BANKROM			2
#define S11_SUBROM			3
#define S11_WAVEROM			4

#define S11_LOAD				0
#define S11_LOAD16_BYTE			1
#define S11_LOAD16_WORD_SWAP	2
#define S11_LOAD16_BYTE_HALF	3	// ROM_CONTINUE onto the same offset: only the second half stays

struct S11RomLoad {
	INT32  nRom;
	INT32  nRegion;
	UINT32 nOffset;
	INT32  nMode;
	UINT32 nSize;
};

// game flags
#define S11_ROM8			0x0001	// 8 x 1MB banks, bank select at 0x1fa10020
#define S11_ROM8_64			0x0002	// as above, with the upper bank offset at 0x1f080000
#define S11_COH100			0x0004	// COH-100 board (CXD8538Q GPU)
#define S11_GUN				0x0008	// Point Blank 2 light guns
#define S11_POCKETRC		0x0010	// steering wheel + pedal on the ADC

// keycus chips
enum {
	KEYCUS_C406 = 0, KEYCUS_C409, KEYCUS_C410, KEYCUS_C411, KEYCUS_C430,
	KEYCUS_C431, KEYCUS_C432, KEYCUS_C442, KEYCUS_C443
};

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvMainROM;
static UINT8 *DrvBankROM;
static UINT8 *DrvSubROM;
static UINT8 *DrvMCUROM;
static UINT8 *DrvSndROM;
static UINT8 *DrvShareRAM;
static UINT8 *DrvEEPROM;
static UINT32 *DrvPalette;

static UINT32 nBankROMLen;
static INT32 nBankCount;

static UINT8 DrvRecalc;

static INT32 game_flags;
static INT32 keycus_type;

static UINT16 keycus_p[3];
static UINT8  bank_entry[8];
static UINT32 bank_offset;
static INT32  timer60hz;
static INT32  nExtraCycles;

static UINT8 DrvJoy1[8];		// PLAYER1
static UINT8 DrvJoy2[8];		// PLAYER2
static UINT8 DrvJoy3[8];		// ADC0-7 (digital use)
static UINT8 DrvJoy4[8];		// PLAYER4
static UINT8 DrvJoy5[8];		// SWITCH
static UINT8 DrvDips[1];
static UINT8 DrvReset;
static UINT8 DrvInputs[4];		// PLAYER1, PLAYER2, PLAYER4, SWITCH
static INT16 DrvAnalog[4];

static INT32 nCyclesMCU = 16934400 / 2;	// the M377 core counts a cycle per 2 clocks

// Inputs
//
// PLAYER1/2/4: 0 Right, 1 Left, 2 Down, 3 Up, 4 B1, 5 B2, 6 B3, 7 Start
// SWITCH (DrvJoy5): 7 Service, 6 Test, 5 Coin 1, 4 Coin 2, 3 Coin 3, 2 Coin 4
// ADC 0-7 (DrvJoy3): read back as 0x00 when pressed, 0xff otherwise

#define S11_SYSTEM_INPUTS \
	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		}, \
	{"Service",			BIT_DIGITAL,	DrvJoy5 + 7,	"service"	}, \
	{"Service Mode",	BIT_DIGITAL,	DrvJoy5 + 6,	"diag"		}, \
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},

#define S11_JOY(n, arr) \
	{"P" #n " Up",			BIT_DIGITAL,	arr + 3,	"p" #n " up"		}, \
	{"P" #n " Down",		BIT_DIGITAL,	arr + 2,	"p" #n " down"		}, \
	{"P" #n " Left",		BIT_DIGITAL,	arr + 1,	"p" #n " left"		}, \
	{"P" #n " Right",		BIT_DIGITAL,	arr + 0,	"p" #n " right"		},

static struct BurnInputInfo Namcos11InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy5 + 5,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	S11_JOY(1, DrvJoy1)
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 1"	},
	{"P1 Button 2",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 2"	},
	{"P1 Button 3",		BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 3"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy5 + 4,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"	},
	S11_JOY(2, DrvJoy2)
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy2 + 4,	"p2 fire 1"	},
	{"P2 Button 2",		BIT_DIGITAL,	DrvJoy2 + 5,	"p2 fire 2"	},
	{"P2 Button 3",		BIT_DIGITAL,	DrvJoy2 + 6,	"p2 fire 3"	},

	{"P3 Coin",			BIT_DIGITAL,	DrvJoy5 + 3,	"p3 coin"	},
	{"P3 Start",		BIT_DIGITAL,	DrvJoy3 + 7,	"p3 start"	},
	{"P3 Up",			BIT_DIGITAL,	DrvJoy3 + 6,	"p3 up"		},
	{"P3 Down",			BIT_DIGITAL,	DrvJoy3 + 5,	"p3 down"	},
	{"P3 Left",			BIT_DIGITAL,	DrvJoy3 + 4,	"p3 left"	},
	{"P3 Right",		BIT_DIGITAL,	DrvJoy3 + 3,	"p3 right"	},
	{"P3 Button 1",		BIT_DIGITAL,	DrvJoy3 + 2,	"p3 fire 1"	},
	{"P3 Button 2",		BIT_DIGITAL,	DrvJoy3 + 1,	"p3 fire 2"	},
	{"P3 Button 3",		BIT_DIGITAL,	DrvJoy3 + 0,	"p3 fire 3"	},

	{"P4 Coin",			BIT_DIGITAL,	DrvJoy5 + 2,	"p4 coin"	},
	{"P4 Start",		BIT_DIGITAL,	DrvJoy4 + 7,	"p4 start"	},
	S11_JOY(4, DrvJoy4)
	{"P4 Button 1",		BIT_DIGITAL,	DrvJoy4 + 4,	"p4 fire 1"	},
	{"P4 Button 2",		BIT_DIGITAL,	DrvJoy4 + 5,	"p4 fire 2"	},
	{"P4 Button 3",		BIT_DIGITAL,	DrvJoy4 + 6,	"p4 fire 3"	},

	S11_SYSTEM_INPUTS
};

STDINPUTINFO(Namcos11)

static struct BurnInputInfo TekkenInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy5 + 5,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	S11_JOY(1, DrvJoy1)
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 1"	},
	{"P1 Button 2",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 2"	},
	{"P1 Button 3",		BIT_DIGITAL,	DrvJoy3 + 2,	"p1 fire 3"	},
	{"P1 Button 4",		BIT_DIGITAL,	DrvJoy3 + 1,	"p1 fire 4"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy5 + 4,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"	},
	S11_JOY(2, DrvJoy2)
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy2 + 4,	"p2 fire 1"	},
	{"P2 Button 2",		BIT_DIGITAL,	DrvJoy2 + 5,	"p2 fire 2"	},
	{"P2 Button 3",		BIT_DIGITAL,	DrvJoy4 + 4,	"p2 fire 3"	},
	{"P2 Button 4",		BIT_DIGITAL,	DrvJoy4 + 5,	"p2 fire 4"	},

	S11_SYSTEM_INPUTS
};

STDINPUTINFO(Tekken)

static struct BurnInputInfo SouledgeInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy5 + 5,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	S11_JOY(1, DrvJoy1)
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 1"	},
	{"P1 Button 2",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 2"	},
	{"P1 Button 3",		BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 3"	},
	{"P1 Button 4",		BIT_DIGITAL,	DrvJoy3 + 2,	"p1 fire 4"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy5 + 4,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"	},
	S11_JOY(2, DrvJoy2)
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy2 + 4,	"p2 fire 1"	},
	{"P2 Button 2",		BIT_DIGITAL,	DrvJoy2 + 5,	"p2 fire 2"	},
	{"P2 Button 3",		BIT_DIGITAL,	DrvJoy2 + 6,	"p2 fire 3"	},
	{"P2 Button 4",		BIT_DIGITAL,	DrvJoy4 + 4,	"p2 fire 4"	},

	S11_SYSTEM_INPUTS
};

STDINPUTINFO(Souledge)

static struct BurnInputInfo Myangel3InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy5 + 5,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 3,	"p1 fire 1"	},
	{"P1 Button 2",		BIT_DIGITAL,	DrvJoy1 + 2,	"p1 fire 2"	},
	{"P1 Button 3",		BIT_DIGITAL,	DrvJoy1 + 1,	"p1 fire 3"	},
	{"P1 Button 4",		BIT_DIGITAL,	DrvJoy1 + 0,	"p1 fire 4"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy5 + 4,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"	},
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy2 + 3,	"p2 fire 1"	},
	{"P2 Button 2",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 fire 2"	},
	{"P2 Button 3",		BIT_DIGITAL,	DrvJoy2 + 1,	"p2 fire 3"	},
	{"P2 Button 4",		BIT_DIGITAL,	DrvJoy2 + 0,	"p2 fire 4"	},

	S11_SYSTEM_INPUTS
};

STDINPUTINFO(Myangel3)

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}
static struct BurnInputInfo Ptblank2uaInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy5 + 5,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	{"P1 Trigger",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 1"	},
	A("P1 Gun X",		BIT_ANALOG_REL,	&DrvAnalog[0],	"mouse x-axis"	),
	A("P1 Gun Y",		BIT_ANALOG_REL,	&DrvAnalog[1],	"mouse y-axis"	),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy5 + 4,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"	},
	{"P2 Trigger",		BIT_DIGITAL,	DrvJoy2 + 4,	"p2 fire 1"	},
	A("P2 Gun X",		BIT_ANALOG_REL,	&DrvAnalog[2],	"p2 x-axis"	),
	A("P2 Gun Y",		BIT_ANALOG_REL,	&DrvAnalog[3],	"p2 y-axis"	),

	S11_SYSTEM_INPUTS
};

STDINPUTINFO(Ptblank2ua)

static struct BurnInputInfo PocketrcInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy5 + 5,	"p1 coin"	},
	A("P1 Steering",	BIT_ANALOG_REL,	&DrvAnalog[0],	"p1 x-axis"	),
	A("P1 Accelerator",	BIT_ANALOG_REL,	&DrvAnalog[1],	"p1 fire 1"	),
	{"P1 View",			BIT_DIGITAL,	DrvJoy4 + 3,	"p1 fire 2"	},

	S11_SYSTEM_INPUTS
};
#undef A

STDINPUTINFO(Pocketrc)

static struct BurnDIPInfo Namcos11DIPList[] =
{
	DIP_OFFSET(0xff)		// set per input layout by S11_DIPCOMBO
	{0x00, 0xff, 0xff, 0xff, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},

	{0   , 0xfe, 0   ,    2, "DIP1 (Test)"		},
	{0x00, 0x01, 0x02, 0x02, "Off"				},
	{0x00, 0x01, 0x02, 0x00, "On"				},

	{0   , 0xfe, 0   ,    2, "DIP2 (Freeze)"	},
	{0x00, 0x01, 0x01, 0x01, "Off"				},
	{0x00, 0x01, 0x01, 0x00, "On"				},
};

// the DIP offset is the last entry of each input list
#define S11_DIPCOMBO(Inp) \
static INT32 Inp##DIPInfo(struct BurnDIPInfo* pdi, UINT32 i) \
{ \
	if (i >= sizeof(Namcos11DIPList) / sizeof(Namcos11DIPList[0])) return 1; \
	if (pdi) { \
		*pdi = Namcos11DIPList[i]; \
		if (i == 0) pdi->nInput = sizeof(Inp##InputList) / sizeof(Inp##InputList[0]) - 1; \
	} \
	return 0; \
}

S11_DIPCOMBO(Namcos11)
S11_DIPCOMBO(Tekken)
S11_DIPCOMBO(Souledge)
S11_DIPCOMBO(Myangel3)
S11_DIPCOMBO(Ptblank2ua)
S11_DIPCOMBO(Pocketrc)

// Keycus (protection) - ns11prot

static UINT16 keycus_digits(UINT32 v, INT32 lo, INT32 hi)
{
	static const UINT32 pw[6] = { 1, 10, 100, 1000, 10000, 100000 };
	UINT16 r = (v / pw[lo]) % 10;
	if (hi >= 0) r |= ((v / pw[hi]) % 10) << 8;
	return r;
}

static UINT16 keycus_read(INT32 offset)
{
	UINT16 p1 = keycus_p[0], p2 = keycus_p[1], p3 = keycus_p[2];

	switch (keycus_type)
	{
		case KEYCUS_C406:
			if (offset == 0 && p1 == 0x1234 && p2 == 0x5678 && p3 == 0x000f) return 0x3256;
		break;

		case KEYCUS_C409:
			if (offset == 7) {
				INT32 a2 = (p1 - 0x01) & 0x1f;
				INT32 a3 = (0x20 - p1) & 0x1f;
				INT32 r = (((p2 & 0x1f) * a2) + ((p3 & 0x1f) * a3)) / 0x1f;
				INT32 g = ((((p2 >> 5) & 0x1f) * a2) + (((p3 >> 5) & 0x1f) * a3)) / 0x1f;
				INT32 b = ((((p2 >> 10) & 0x1f) * a2) + (((p3 >> 10) & 0x1f) * a3)) / 0x1f;
				return r | (g << 5) | (b << 10);
			}
		break;

		case KEYCUS_C410:
			if (p2 == 0) {
				UINT16 v = p1;
				if (v == 0xfffe) v = 410;
				switch (offset) {
					case 1: return keycus_digits(v, 0, -1);
					case 2: return keycus_digits(v, 2, 3);
					case 3: return keycus_digits(v, 4, 1);
				}
			}
		break;

		case KEYCUS_C411:
			if (p2 == 0x0000 && (((p1 == 0x0000 || p1 == 0x100) && p3 == 0xff7f) || (p1 == 0x7256))) {
				UINT16 v = (p1 != 0x7256) ? 411 : p3;
				switch (offset) {
					case 0: return keycus_digits(v, 0, 1);
					case 2: return keycus_digits(v, 2, 3);
					case 8: return keycus_digits(v, 4, -1);
				}
			}
		break;

		case KEYCUS_C430:
			if (p2 == 0x0000 && ((p1 == 0xbfff && p3 == 0x0000) || p3 == 0xe296)) {
				UINT16 v = (p3 != 0xe296) ? 430 : p1;
				switch (offset) {
					case 1: return keycus_digits(v, 4, -1);
					case 4: return keycus_digits(v, 2, 3);
					case 5: return keycus_digits(v, 0, 1);
				}
			}
		break;

		case KEYCUS_C431:
			if (p2 == 0x0000 && (((p1 == 0x0000 || p1 == 0xab50) && p3 == 0x7fff) || p1 == 0x9e61)) {
				UINT16 v = (p1 != 0x9e61) ? 431 : p3;
				switch (offset) {
					case 0: return keycus_digits(v, 0, 1);
					case 4: return keycus_digits(v, 2, 3);
					case 8: return keycus_digits(v, 4, -1);
				}
			}
		break;

		case KEYCUS_C432:
			if (p1 == 0x0000 && (((p3 == 0x0000 || p3 == 0x00dc) && p2 == 0xefff) || p3 == 0x2f15)) {
				UINT16 v = (p3 != 0x2f15) ? 432 : p2;
				switch (offset) {
					case 2: return keycus_digits(v, 0, 1);
					case 4: return keycus_digits(v, 2, 3);
					case 6: return keycus_digits(v, 4, 5);
				}
			}
		break;

		case KEYCUS_C442:
			if (offset == 0 && p1 == 0x0020 && (p2 == 0x0000 || p2 == 0x0021)) return 0x0000;
			if (offset == 1 && p1 == 0x0020 && (p2 == 0x0020 || p2 == 0x3af2)) return 0x0000;
			if (offset == 1 && p1 == 0x0020 && p2 == 0x0021) return 0xc442;
		break;

		case KEYCUS_C443:
			if (offset == 0 && p1 == 0x0020 && (p2 == 0x0000 || p2 == 0xffff || p2 == 0xffe0)) return 0x0020;
			if (offset == 1 && p1 == 0x0020 && p2 == 0xffdf) return 0x0000;
			if (offset == 1 && p1 == 0x0020 && (p2 == 0xffff || p2 == 0xffe0)) return 0xc443;
		break;
	}

	return BurnRandom();
}

static void keycus_write(INT32 offset, UINT16 data)
{
	// register offsets for p1, p2, p3 per chip
	static const INT8 regs[9][3] = {
		{  1,  2,  3 },	// C406
		{  1,  3,  7 },	// C409
		{  0,  2, -1 },	// C410
		{  2,  8, 10 },	// C411
		{  0,  1,  4 },	// C430
		{  0,  4, 12 },	// C431
		{  0,  2,  6 },	// C432
		{  0,  1, -1 },	// C442
		{  0,  1, -1 },	// C443
	};

	for (INT32 i = 0; i < 3; i++) {
		if (regs[keycus_type][i] == offset) {
			keycus_p[i] = data;
			return;
		}
	}
}

// Main CPU external bus

static void bank_update()
{
	if ((game_flags & (S11_ROM8 | S11_ROM8_64)) == 0 || nBankCount == 0) return;

	for (INT32 i = 0; i < 8; i++) {
		UINT32 entry = bank_entry[i] % nBankCount;
		PsxMapReadOnly(0x1f000000 + i * 0x100000, 0x1f0fffff + i * 0x100000, DrvBankROM + entry * 0x100000);
	}

	if (game_flags & S11_GUN) {
		PsxMapReadOnly(0x1f780000, 0x1f780fff, NULL); // light gun registers
	}
}

static UINT16 gun_read(INT32 n)
{
	// port ranges: X 0xd8-0x387 / Y 0x2c-0x11b
	INT32 x = BurnGunReturnX(n >> 1);
	INT32 y = BurnGunReturnY(n >> 1);
	if (n & 1) return 0x2c + (y * (0x11b - 0x2c)) / 255;
	return 0xd8 + (x * (0x387 - 0xd8)) / 255;
}

static UINT16 main_read16(UINT32 a)
{
	if (a >= 0x1fa04000 && a <= 0x1fa0ffff) {
		return BURN_ENDIAN_SWAP_INT16(*(UINT16 *)(DrvShareRAM + (a & 0xfffe) - 0x4000));
	}

	if (a >= 0x1fa20000 && a <= 0x1fa2001f) return keycus_read((a & 0x1f) >> 1);

	if (a >= 0x1fa30000 && a <= 0x1fa30fff) return DrvEEPROM[(a & 0xfff) >> 1];

	if ((game_flags & S11_GUN) && a >= 0x1f780000 && a <= 0x1f78000f) {
		switch ((a >> 1) & 7) {
			case 0: return gun_read(0);
			case 2: return gun_read(1);
			case 3: return gun_read(1) + 1;
			case 4: return gun_read(2);
			case 6: return gun_read(3);
			case 7: return gun_read(3) + 1;
		}
		return 0;
	}

	if (a >= 0x1f000000 && a <= 0x1f7fffff && nBankCount && (game_flags & (S11_ROM8 | S11_ROM8_64))) {
		UINT32 entry = bank_entry[(a >> 20) & 7] % nBankCount;
		return BURN_ENDIAN_SWAP_INT16(*(UINT16 *)(DrvBankROM + entry * 0x100000 + (a & 0xffffe)));
	}

	return 0;
}

static UINT32 main_read32(UINT32 a)
{
	return main_read16(a) | (main_read16(a + 2) << 16);
}

static UINT8 main_read8(UINT32 a)
{
	return main_read16(a & ~1) >> ((a & 1) * 8);
}

static void main_write16(UINT32 a, UINT16 d)
{
	if (a >= 0x1fa04000 && a <= 0x1fa0ffff) {
		*(UINT16 *)(DrvShareRAM + (a & 0xfffe) - 0x4000) = BURN_ENDIAN_SWAP_INT16(d);
		return;
	}

	if (a >= 0x1fa20000 && a <= 0x1fa2001f) { keycus_write((a & 0x1f) >> 1, d); return; }

	if (a >= 0x1fa30000 && a <= 0x1fa30fff) {
		if (!(a & 1)) DrvEEPROM[(a & 0xfff) >> 1] = d & 0xff;
		return;
	}

	if (a >= 0x1fa10020 && a <= 0x1fa1002f) {
		INT32 bank = (a & 0xf) >> 1;
		if (game_flags & S11_ROM8) {
			bank_entry[bank] = ((d & 0xc0) >> 4) + (d & 0x03);
			bank_update();
		} else if (game_flags & S11_ROM8_64) {
			bank_entry[bank] = ((((d & 0xc0) >> 3) + (d & 0x07)) ^ bank_offset) & 0xff;
			bank_update();
		}
		return;
	}

	if ((game_flags & S11_ROM8_64) && a >= 0x1f080000 && a <= 0x1f080003) {
		bank_offset = ((a >> 1) & 1) * 16;
		return;
	}

	// 0x1f788000 (gun lamps / recoil), 0x1fb00000, 0x1fbf6000: ignored
}

static void main_write32(UINT32 a, UINT32 d)
{
	main_write16(a, d & 0xffff);
	main_write16(a + 2, d >> 16);
}

static void main_write8(UINT32 a, UINT8 d)
{
	if (a >= 0x1fa04000 && a <= 0x1fa0ffff) {
		DrvShareRAM[(a & 0xffff) - 0x4000] = d;
		return;
	}
	if (a >= 0x1fa30000 && a <= 0x1fa30fff) {
		if (!(a & 1)) DrvEEPROM[(a & 0xfff) >> 1] = d;
		return;
	}
	main_write16(a & ~1, (a & 1) ? (d << 8) : d);
}

// C76 (sound / IO MCU)

static UINT16 mcu_inputs(UINT32 a)
{
	switch (a & 6) {
		case 0: return DrvInputs[2];	// PLAYER4
		case 2: return DrvInputs[3];	// SWITCH
		case 4: return DrvInputs[0];	// PLAYER1
		case 6: return DrvInputs[1];	// PLAYER2
	}
	return 0;
}

static UINT8 mcu_read_byte(UINT32 a)
{
	if ((a & 0xfffff8) == 0x1000) return mcu_inputs(a) >> ((a & 1) * 8);
	if ((a & 0xfff000) == 0x2000) return c352_read((a & 0xfff) / 2) >> ((a & 1) * 8);
	return 0;
}

static UINT16 mcu_read_word(UINT32 a)
{
	if ((a & 0xfffff8) == 0x1000) return mcu_inputs(a);
	if ((a & 0xfff000) == 0x2000) return c352_read((a & 0xfff) / 2);
	return 0;
}

static void mcu_write_word(UINT32 a, UINT16 d)
{
	if ((a & 0xfff000) == 0x2000) {
		c352_write((a & 0xfff) / 2, d);
		return;
	}
}

static void mcu_write_byte(UINT32 a, UINT8 d)
{
	if ((a & 0xfff000) == 0x2000) {
		c352_write((a & 0xfff) / 2, d);
		return;
	}
}

static UINT8 adc_value(INT32 ch)
{
	if ((game_flags & S11_POCKETRC) && ch < 2) {
		if (ch == 0) {	// steering (reversed)
			INT32 v = ProcessAnalog(DrvAnalog[0], 0, INPUT_DEADZONE, 0x38, 0xc8);
			return 0x38 + 0xc8 - v;
		}
		// accelerator (reversed)
		INT32 v = ProcessAnalog(DrvAnalog[1], 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0x7f);
		return 0x7f - v;
	}

	return DrvJoy3[ch] ? 0x00 : 0xff;
}

static UINT8 mcu_read_port(UINT32 a)
{
	if (a >= M37710_ADC0_L && a <= M37710_ADC7_H) {
		if (a & 1) return 0;	// 8 bit conversion
		return adc_value((a - M37710_ADC0_L) >> 1);
	}

	return 0xff;
}

static void mcu_write_port(UINT32, UINT8)
{
}


static INT32 DrvDoReset()
{
	memset(AllRam, 0, RamEnd - AllRam);

	PsxReset();

	M377Open(0);
	M377Reset();
	M377Close();

	c352_reset();

	keycus_p[0] = keycus_p[1] = keycus_p[2] = 0;
	memset(bank_entry, 0, sizeof(bank_entry));
	bank_offset = 0;
	timer60hz = nCyclesMCU / 60;
	nExtraCycles = 0;

	bank_update();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvMainROM		= Next; Next += 0x0400000;
	DrvBankROM		= Next; Next += nBankROMLen;
	DrvSubROM		= Next; Next += 0x0080000;
	DrvMCUROM		= Next; Next += 0x0004000;
	DrvSndROM		= Next; Next += 0x1000000;

	DrvPalette		= (UINT32*)Next; Next += 96 * sizeof(UINT32);

	DrvEEPROM		= Next; Next += 0x0000800;

	AllRam			= Next;

	DrvShareRAM		= Next; Next += 0x000c000;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 S11LoadRoms(const S11RomLoad *load)
{
	UINT8 *tmp = NULL;

	for (INT32 i = 0; load[i].nRom >= 0; i++)
	{
		UINT8 *base = NULL;
		switch (load[i].nRegion) {
			case S11_MAINROM: base = DrvMainROM; break;
			case S11_BANKROM: base = DrvBankROM; break;
			case S11_SUBROM:  base = DrvSubROM; break;
			case S11_WAVEROM: base = DrvSndROM; break;
			default: return 1;
		}

		// ROM_RELOAD: same rom as the previous entry, loaded again elsewhere
		if (i > 0 && load[i].nRom == load[i - 1].nRom) {
			memcpy(base + load[i].nOffset, base + load[i - 1].nOffset, load[i].nSize);
			continue;
		}

		INT32 ret = 0;
		UINT8 *dst = base + load[i].nOffset;
		switch (load[i].nMode) {
			case S11_LOAD:				ret = BurnLoadRom(dst, load[i].nRom, 1); break;
			case S11_LOAD16_BYTE:		ret = BurnLoadRom(dst, load[i].nRom, 2); break;
			case S11_LOAD16_WORD_SWAP:	ret = BurnLoadRomExt(dst, load[i].nRom, 1, LD_BYTESWAP); break;
			case S11_LOAD16_BYTE_HALF: {
				// ROM_LOAD16_BYTE + ROM_CONTINUE at the same offset: the second half overwrites the first
				if (tmp == NULL) tmp = (UINT8*)BurnMalloc(load[i].nSize * 2);
				else tmp = (UINT8*)BurnRealloc(tmp, load[i].nSize * 2);
				ret = BurnLoadRom(tmp, load[i].nRom, 1);
				if (ret == 0) {
					for (UINT32 j = 0; j < load[i].nSize; j++) dst[j * 2] = tmp[load[i].nSize + j];
				}
				break;
			}
		}
		if (ret) { BurnFree(tmp); return 1; }
	}

	BurnFree(tmp);

	if (BurnLoadRom(DrvMCUROM, 0x80, 1)) return 1;	// C76 internal ROM (namcoc76 BIOS set)

	return 0;
}

static INT32 S11Init(const S11RomLoad *load, INT32 flags, INT32 keycus, UINT32 bank_len)
{
	game_flags = flags;
	keycus_type = keycus;

	nBankROMLen = bank_len;
	nBankCount = nBankROMLen / 0x100000;

	BurnAllocMemIndex();

	if (S11LoadRoms(load)) return 1;

	PsxInit(0x400000, DrvMainROM, 0x400000, 16934400, (flags & S11_COH100) ? PSX_GPU_TYPE1 : PSX_GPU_TYPE2, 1024);
	PsxSetReadHandlers(main_read8, main_read16, main_read32);
	PsxSetWriteHandlers(main_write8, main_write16, main_write32);
	PsxMapReadOnly(0x1fa04000, 0x1fa0ffff, DrvShareRAM);

	M377Init(0, M37702);
	M377Open(0);
	M377MapMemory(DrvShareRAM,	0x004000, 0x00bfff, MAP_RAM);
	M377MapMemory(DrvMCUROM,	0x00c000, 0x00ffff, MAP_ROM);
	M377MapMemory(DrvSubROM,	0x080000, 0x0fffff, MAP_ROM);
	M377MapMemory(DrvSubROM,	0x200000, 0x27ffff, MAP_ROM);
	M377MapMemory(DrvSubROM,	0x280000, 0x2fffff, MAP_ROM);
	M377SetWritePortHandler(mcu_write_port);
	M377SetReadPortHandler(mcu_read_port);
	M377SetWriteByteHandler(mcu_write_byte);
	M377SetWriteWordHandler(mcu_write_word);
	M377SetReadByteHandler(mcu_read_byte);
	M377SetReadWordHandler(mcu_read_word);
	M377Close();

	c352_init(25401600, 288, DrvSndROM, 0x1000000, 0);
	c352_set_sync(M377TotalCycles, nCyclesMCU);

	GenericTilesInit();

	BurnSetRefreshRate(59.94);

	if (game_flags & S11_GUN) {
		BurnGunInit(2, true);
	}

	memset(DrvEEPROM, 0xff, 0x800);

	DrvDoReset();

	return 0;
}

static INT32 S11Exit()
{
	GenericTilesExit();

	PsxExit();
	M377Exit();
	c352_exit();

	if (game_flags & S11_GUN) BurnGunExit();

	BurnFreeMemIndex();

	return 0;
}

// per channel colour table for PsxGpuDrawDirect()
static void DrvPaletteInit()
{
	for (INT32 i = 0; i < 32; i++) {
		INT32 c = (i << 3) | (i >> 2);
		DrvPalette[i +  0] = BurnHighCol(c, 0, 0, 0);
		DrvPalette[i + 32] = BurnHighCol(0, c, 0, 0);
		DrvPalette[i + 64] = BurnHighCol(0, 0, c, 0);
	}
}

static INT32 S11Draw()
{
	if (DrvRecalc) {
		DrvPaletteInit();
		DrvRecalc = 0;
	}

	INT32 w, h;
	PsxGpuGetDisplaySize(&w, &h);

	if (w != nScreenWidth || h != nScreenHeight) {
		GenericTilesSetClipRaw(0, w, 0, h);
		BurnTransferSetDimensions(w, h);
		BurnDrvSetVisibleSize(w, h);
		ReinitialiseVideo();
		BurnTransferRealloc();
		if (game_flags & S11_GUN) BurnGunResolutionChanged();
		return 1;
	}

	PsxGpuDrawDirect(pBurnDraw, nBurnPitch, nBurnBpp, nScreenWidth, nScreenHeight, DrvPalette);

	if (game_flags & S11_GUN) BurnGunDrawTargets();

	return 0;
}

static INT32 S11Frame()
{
	if (DrvReset) {
		DrvDoReset();
	}

	PsxNewFrame();
	M377NewFrame();

	{
		DrvInputs[0] = DrvInputs[1] = DrvInputs[2] = 0xff;
		DrvInputs[3] = 0xff;
		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
			DrvInputs[2] ^= (DrvJoy4[i] & 1) << i;
			if (i >= 2) DrvInputs[3] ^= (DrvJoy5[i] & 1) << i;
		}
		DrvInputs[3] &= DrvDips[0] | 0xbc;	// service mode, DIP1, DIP2

		if (game_flags & S11_GUN) {
			BurnGunMakeInputs(0, DrvAnalog[0], DrvAnalog[1]);
			BurnGunMakeInputs(1, DrvAnalog[2], DrvAnalog[3]);
		}
	}

	const double fps = 59.94;
	INT32 nInterleave = 263;
	INT32 nCyclesTotal[2] = { (INT32)(16934400 / fps), (INT32)(nCyclesMCU / fps) };
	INT32 nCyclesDone[2] = { 0, nExtraCycles };
	INT32 vblank_line = 224;

	PsxSetFrameTiming(nCyclesTotal[0], nInterleave);

	M377Open(0);
	M377Idle(nExtraCycles); // since we use CPU_RUN_SYNCINT

	for (INT32 i = 0; i < nInterleave; i++)
	{
		if (i == vblank_line) {
			if (pBurnDraw) S11Draw();
			PsxVblank();
		}

		CPU_RUN(0, Psx);

		INT32 cyc_then = M377TotalCycles();
		CPU_RUN_SYNCINT(1, M377);
		timer60hz -= M377TotalCycles() - cyc_then;
		if (timer60hz <= 0) {
			timer60hz += nCyclesMCU / 60;
			M377SetIRQLine(M37710_LINE_IRQ0, CPU_IRQSTATUS_HOLD);
			M377SetIRQLine(M37710_LINE_IRQ2, CPU_IRQSTATUS_HOLD);
		}
	}

	if (pBurnSoundOut) {
		c352_update(pBurnSoundOut, nBurnSoundLen);
	}

	nExtraCycles = M377TotalCycles() - nCyclesTotal[1];

	M377Close();

	return 0;
}

static INT32 S11Scan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029702;
	}

	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");
	}

	if (nAction & ACB_NVRAM) {
		ScanVar(DrvEEPROM, 0x800, "EEPROM");
	}

	if (nAction & ACB_DRIVER_DATA) {
		PsxScan(nAction);
		M377Scan(nAction);
		c352_scan(nAction, pnMin);

		SCAN_VAR(keycus_p);
		SCAN_VAR(bank_entry);
		SCAN_VAR(bank_offset);
		SCAN_VAR(timer60hz);
		SCAN_VAR(nExtraCycles);

		if (game_flags & S11_GUN) BurnGunScan();
	}

	if (nAction & ACB_WRITE) {
		bank_update();
	}

	return 0;
}

// Games

static struct BurnRomInfo emptyRomDesc[] = { { "", 0, 0, 0 }, }; // for bios handling

static struct BurnRomInfo namcoc76RomDesc[] = {
	{ "c76.bin",		0x004000, 0x399faac7, BRF_BIOS | BRF_PRG }, // C76 Internal ROM
};

STD_ROM_PICK(namcoc76)
STD_ROM_FN(namcoc76)

static INT32 namcoc76Init()
{
	return 1;
}

struct BurnDriver BurnDrvnamcoc76 = {
	"namcoc76", NULL, NULL, NULL, "1994",
	"Namco C76 (M37702) (Bios)\0", "BIOS only", "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, namcoc76RomInfo, namcoc76RomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	namcoc76Init, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken (World, TE2/VER.C)

static struct BurnRomInfo tekkenRomDesc[] = {
	{ "te2verc.2l",           0x0100000, 0xa24c8c57, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "te2verc.2j",           0x0100000, 0x3224c298, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "te1verb.2k",           0x0100000, 0xb9860b29, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "te1verb.2f",           0x0100000, 0x3dc01aad, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "te1rom0l.ic5",         0x0200000, 0x03786e09, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "te1rom0u.ic6",         0x0200000, 0x75d91051, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "te1rom1l.ic3",         0x0200000, 0x81416f8e, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "te1rom1u.ic8",         0x0200000, 0xfa7ba433, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "te1rom2l.ic4",         0x0200000, 0x41d77846, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "te1rom2u.ic7",         0x0200000, 0xa678987e, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "te1sprog.6d",          0x0040000, 0x849587e9, 3 | BRF_PRG | BRF_ESS }, // 10
	{ "te1wave.8k",           0x0200000, 0xfce6c57a, 4 | BRF_SND }, // 11
};

STDROMPICKEXT(tekken, tekken, namcoc76)
STD_ROM_FN(tekken)

static const S11RomLoad tekkenLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 11, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0200000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekkenInit()
{
	return S11Init(tekkenLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekken = {
	"tekken", NULL, "namcoc76", NULL, "1994",
	"Tekken (World, TE2/VER.C)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekkenRomInfo, tekkenRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekkenInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken (World, TE2/VER.B)

static struct BurnRomInfo tekkenbRomDesc[] = {
	{ "te2verb.2l",           0x0100000, 0x246cfbdd, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "te2verb.2j",           0x0100000, 0xdfa83e47, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "te1verb.2k",           0x0100000, 0xb9860b29, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "te1verb.2f",           0x0100000, 0x3dc01aad, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "te1rom0l.ic5",         0x0200000, 0x03786e09, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "te1rom0u.ic6",         0x0200000, 0x75d91051, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "te1rom1l.ic3",         0x0200000, 0x81416f8e, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "te1rom1u.ic8",         0x0200000, 0xfa7ba433, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "te1rom2l.ic4",         0x0200000, 0x41d77846, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "te1rom2u.ic7",         0x0200000, 0xa678987e, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "te1sprog.6d",          0x0040000, 0x849587e9, 3 | BRF_PRG | BRF_ESS }, // 10
	{ "te1wave.8k",           0x0200000, 0xfce6c57a, 4 | BRF_SND }, // 11
};

STDROMPICKEXT(tekkenb, tekkenb, namcoc76)
STD_ROM_FN(tekkenb)

static const S11RomLoad tekkenbLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 11, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0200000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekkenbInit()
{
	return S11Init(tekkenbLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekkenb = {
	"tekkenb", "tekken", "namcoc76", NULL, "1994",
	"Tekken (World, TE2/VER.B)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekkenbRomInfo, tekkenbRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekkenbInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken (Asia, TE4/VER.C)

static struct BurnRomInfo tekkenacRomDesc[] = {
	{ "te4verc.2l",           0x0100000, 0x7ecb7892, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "te4verc.2j",           0x0100000, 0xeea3365d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "te1verb.2k",           0x0100000, 0xb9860b29, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "te1verb.2f",           0x0100000, 0x3dc01aad, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "te1rom0l.ic5",         0x0200000, 0x03786e09, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "te1rom0u.ic6",         0x0200000, 0x75d91051, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "te1rom1l.ic3",         0x0200000, 0x81416f8e, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "te1rom1u.ic8",         0x0200000, 0xfa7ba433, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "te1rom2l.ic4",         0x0200000, 0x41d77846, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "te1rom2u.ic7",         0x0200000, 0xa678987e, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "te1sprog.6d",          0x0040000, 0x849587e9, 3 | BRF_PRG | BRF_ESS }, // 10
	{ "te1wave.8k",           0x0200000, 0xfce6c57a, 4 | BRF_SND }, // 11
};

STDROMPICKEXT(tekkenac, tekkenac, namcoc76)
STD_ROM_FN(tekkenac)

static const S11RomLoad tekkenacLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 11, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0200000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekkenacInit()
{
	return S11Init(tekkenacLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekkenac = {
	"tekkenac", "tekken", "namcoc76", NULL, "1994",
	"Tekken (Asia, TE4/VER.C)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekkenacRomInfo, tekkenacRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekkenacInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken (Japan, TE1/VER.B)

static struct BurnRomInfo tekkenjbRomDesc[] = {
	{ "te1verb.2l",           0x0100000, 0x4291afee, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "te1verb.2j",           0x0100000, 0x5c534705, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "te1verb.2k",           0x0100000, 0xb9860b29, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "te1verb.2f",           0x0100000, 0x3dc01aad, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "te1rom0l.ic5",         0x0200000, 0x03786e09, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "te1rom0u.ic6",         0x0200000, 0x75d91051, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "te1rom1l.ic3",         0x0200000, 0x81416f8e, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "te1rom1u.ic8",         0x0200000, 0xfa7ba433, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "te1rom2l.ic4",         0x0200000, 0x41d77846, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "te1rom2u.ic7",         0x0200000, 0xa678987e, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "te1sprog.6d",          0x0040000, 0x849587e9, 3 | BRF_PRG | BRF_ESS }, // 10
	{ "te1wave.8k",           0x0200000, 0xfce6c57a, 4 | BRF_SND }, // 11
};

STDROMPICKEXT(tekkenjb, tekkenjb, namcoc76)
STD_ROM_FN(tekkenjb)

static const S11RomLoad tekkenjbLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 11, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0200000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekkenjbInit()
{
	return S11Init(tekkenjbLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekkenjb = {
	"tekkenjb", "tekken", "namcoc76", NULL, "1994",
	"Tekken (Japan, TE1/VER.B)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekkenjbRomInfo, tekkenjbRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekkenjbInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken 2 Ver.B (World, TES2/VER.D)

static struct BurnRomInfo tekken2RomDesc[] = {
	{ "tes2verd.2l",          0x0100000, 0x1aef3da8, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "tes2verd.2j",          0x0100000, 0x03787fd0, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tes1verd.2k",          0x0100000, 0x846ace0a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tes1verd.2f",          0x0100000, 0x7a0663b4, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tes1rom0l.ic6",        0x0200000, 0xfc904ede, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "tes1rom0u.ic5",        0x0200000, 0x57b38f5d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "tes1rom1l.ic8",        0x0200000, 0xaa48f04b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "tes1rom1u.ic3",        0x0200000, 0xb147c543, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "tes1rom2l.ic7",        0x0200000, 0xb08da52c, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "tes1rom2u.ic4",        0x0200000, 0x8a1561b8, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "tes1rom3l.ic9",        0x0200000, 0xd5ac0f18, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "tes1rom3u.ic1",        0x0200000, 0x44ed509d, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "tes1sprog.6d",         0x0040000, 0xaf18759f, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "tes1wave.8k",          0x0400000, 0x34a34eab, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(tekken2, tekken2, namcoc76)
STD_ROM_FN(tekken2)

static const S11RomLoad tekken2Load[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken2Init()
{
	return S11Init(tekken2Load, S11_ROM8, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekken2 = {
	"tekken2", NULL, "namcoc76", NULL, "1996",
	"Tekken 2 Ver.B (World, TES2/VER.D)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken2RomInfo, tekken2RomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekken2Init, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken 2 Ver.B (World, TES2/VER.B)

static struct BurnRomInfo tekken2bRomDesc[] = {
	{ "tes2verb.2l",          0x0100000, 0xaa9a4503, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "tes2verb.2j",          0x0100000, 0x63706d8c, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tes1verb.2k",          0x0100000, 0x668ca712, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tes1verb.2f",          0x0100000, 0xc4f66a0a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tes1rom0l.ic6",        0x0200000, 0xfc904ede, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "tes1rom0u.ic5",        0x0200000, 0x57b38f5d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "tes1rom1l.ic8",        0x0200000, 0xaa48f04b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "tes1rom1u.ic3",        0x0200000, 0xb147c543, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "tes1rom2l.ic7",        0x0200000, 0xb08da52c, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "tes1rom2u.ic4",        0x0200000, 0x8a1561b8, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "tes1rom3l.ic9",        0x0200000, 0xd5ac0f18, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "tes1rom3u.ic1",        0x0200000, 0x44ed509d, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "tes1sprog.6d",         0x0040000, 0xaf18759f, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "tes1wave.8k",          0x0400000, 0x34a34eab, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(tekken2b, tekken2b, namcoc76)
STD_ROM_FN(tekken2b)

static const S11RomLoad tekken2bLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken2bInit()
{
	return S11Init(tekken2bLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekken2b = {
	"tekken2b", "tekken2", "namcoc76", NULL, "1995",
	"Tekken 2 Ver.B (World, TES2/VER.B)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken2bRomInfo, tekken2bRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekken2bInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken 2 Ver.B (US, TES3/VER.D)

static struct BurnRomInfo tekken2udRomDesc[] = {
	{ "tes3verd.2l",          0x0100000, 0x0768f36c, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "tes3verd.2j",          0x0100000, 0xd29a0545, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tes1verd.2k",          0x0100000, 0x846ace0a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tes1verd.2f",          0x0100000, 0x7a0663b4, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tes1rom0l.ic6",        0x0200000, 0xfc904ede, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "tes1rom0u.ic5",        0x0200000, 0x57b38f5d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "tes1rom1l.ic8",        0x0200000, 0xaa48f04b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "tes1rom1u.ic3",        0x0200000, 0xb147c543, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "tes1rom2l.ic7",        0x0200000, 0xb08da52c, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "tes1rom2u.ic4",        0x0200000, 0x8a1561b8, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "tes1rom3l.ic9",        0x0200000, 0xd5ac0f18, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "tes1rom3u.ic1",        0x0200000, 0x44ed509d, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "tes1sprog.6d",         0x0040000, 0xaf18759f, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "tes1wave.8k",          0x0400000, 0x34a34eab, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(tekken2ud, tekken2ud, namcoc76)
STD_ROM_FN(tekken2ud)

static const S11RomLoad tekken2udLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken2udInit()
{
	return S11Init(tekken2udLoad, S11_ROM8, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekken2ud = {
	"tekken2ud", "tekken2", "namcoc76", NULL, "1996",
	"Tekken 2 Ver.B (US, TES3/VER.D)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken2udRomInfo, tekken2udRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekken2udInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken 2 Ver.B (US, TES3/VER.B)

static struct BurnRomInfo tekken2ubRomDesc[] = {
	{ "tes3verb.2l",          0x0100000, 0x4692075f, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "tes3verb.2j",          0x0100000, 0xdb3ec640, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tes1verb.2k",          0x0100000, 0x668ca712, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tes1verb.2f",          0x0100000, 0xc4f66a0a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tes1rom0l.ic6",        0x0200000, 0xfc904ede, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "tes1rom0u.ic5",        0x0200000, 0x57b38f5d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "tes1rom1l.ic8",        0x0200000, 0xaa48f04b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "tes1rom1u.ic3",        0x0200000, 0xb147c543, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "tes1rom2l.ic7",        0x0200000, 0xb08da52c, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "tes1rom2u.ic4",        0x0200000, 0x8a1561b8, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "tes1rom3l.ic9",        0x0200000, 0xd5ac0f18, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "tes1rom3u.ic1",        0x0200000, 0x44ed509d, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "tes1sprog.6d",         0x0040000, 0xaf18759f, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "tes1wave.8k",          0x0400000, 0x34a34eab, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(tekken2ub, tekken2ub, namcoc76)
STD_ROM_FN(tekken2ub)

static const S11RomLoad tekken2ubLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken2ubInit()
{
	return S11Init(tekken2ubLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekken2ub = {
	"tekken2ub", "tekken2", "namcoc76", NULL, "1995",
	"Tekken 2 Ver.B (US, TES3/VER.B)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken2ubRomInfo, tekken2ubRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekken2ubInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken 2 Ver.B (Japan, TES1/VER.C)

static struct BurnRomInfo tekken2jcRomDesc[] = {
	{ "tes1verc.2l",          0x0100000, 0xabcb4981, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "tes1verc.2j",          0x0100000, 0xd936bf5f, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tes1verb.2k",          0x0100000, 0x668ca712, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tes1verb.2f",          0x0100000, 0xc4f66a0a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tes1rom0l.ic6",        0x0200000, 0xfc904ede, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "tes1rom0u.ic5",        0x0200000, 0x57b38f5d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "tes1rom1l.ic8",        0x0200000, 0xaa48f04b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "tes1rom1u.ic3",        0x0200000, 0xb147c543, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "tes1rom2l.ic7",        0x0200000, 0xb08da52c, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "tes1rom2u.ic4",        0x0200000, 0x8a1561b8, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "tes1rom3l.ic9",        0x0200000, 0xd5ac0f18, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "tes1rom3u.ic1",        0x0200000, 0x44ed509d, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "tes1sprog.6d",         0x0040000, 0xaf18759f, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "tes1wave.8k",          0x0400000, 0x34a34eab, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(tekken2jc, tekken2jc, namcoc76)
STD_ROM_FN(tekken2jc)

static const S11RomLoad tekken2jcLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken2jcInit()
{
	return S11Init(tekken2jcLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekken2jc = {
	"tekken2jc", "tekken2", "namcoc76", NULL, "1995",
	"Tekken 2 Ver.B (Japan, TES1/VER.C)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken2jcRomInfo, tekken2jcRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekken2jcInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken 2 Ver.B (Japan, TES1/VER.B)

static struct BurnRomInfo tekken2jbRomDesc[] = {
	{ "tes1verb.2l",          0x0100000, 0x9c333739, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "tes1verb.2j",          0x0100000, 0xdc8cfaea, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tes1verb.2k",          0x0100000, 0x668ca712, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tes1verb.2f",          0x0100000, 0xc4f66a0a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tes1rom0l.ic6",        0x0200000, 0xfc904ede, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "tes1rom0u.ic5",        0x0200000, 0x57b38f5d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "tes1rom1l.ic8",        0x0200000, 0xaa48f04b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "tes1rom1u.ic3",        0x0200000, 0xb147c543, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "tes1rom2l.ic7",        0x0200000, 0xb08da52c, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "tes1rom2u.ic4",        0x0200000, 0x8a1561b8, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "tes1rom3l.ic9",        0x0200000, 0xd5ac0f18, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "tes1rom3u.ic1",        0x0200000, 0x44ed509d, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "tes1sprog.6d",         0x0040000, 0xaf18759f, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "tes1wave.8k",          0x0400000, 0x34a34eab, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(tekken2jb, tekken2jb, namcoc76)
STD_ROM_FN(tekken2jb)

static const S11RomLoad tekken2jbLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken2jbInit()
{
	return S11Init(tekken2jbLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekken2jb = {
	"tekken2jb", "tekken2", "namcoc76", NULL, "1995",
	"Tekken 2 Ver.B (Japan, TES1/VER.B)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken2jbRomInfo, tekken2jbRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekken2jbInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken 2 (World, TES2/VER.A)

static struct BurnRomInfo tekken2aRomDesc[] = {
	{ "tes2vera.2l",          0x0100000, 0x8bb82bf0, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "tes2vera.2j",          0x0100000, 0x4e02f921, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tes1vera.2k",          0x0100000, 0x78e2ce1a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tes1vera.2f",          0x0100000, 0xfbb0b146, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tes1rom0l.ic6",        0x0200000, 0xfc904ede, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "tes1rom0u.ic5",        0x0200000, 0x57b38f5d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "tes1rom1l.ic8",        0x0200000, 0xaa48f04b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "tes1rom1u.ic3",        0x0200000, 0xb147c543, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "tes1rom2l.ic7",        0x0200000, 0xb08da52c, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "tes1rom2u.ic4",        0x0200000, 0x8a1561b8, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "tes1rom3l.ic9",        0x0200000, 0xd5ac0f18, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "tes1rom3u.ic1",        0x0200000, 0x44ed509d, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "tes1sprog.6d",         0x0040000, 0xaf18759f, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "tes1wave.8k",          0x0400000, 0x34a34eab, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(tekken2a, tekken2a, namcoc76)
STD_ROM_FN(tekken2a)

static const S11RomLoad tekken2aLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken2aInit()
{
	return S11Init(tekken2aLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekken2a = {
	"tekken2a", "tekken2", "namcoc76", NULL, "1995",
	"Tekken 2 (World, TES2/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken2aRomInfo, tekken2aRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekken2aInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Tekken 2 (US, TES3/VER.A)

static struct BurnRomInfo tekken2uaRomDesc[] = {
	{ "tes3vera.2l",          0x0100000, 0x0276680b, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "tes3vera.2j",          0x0100000, 0x80e9b5ec, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tes1vera.2k",          0x0100000, 0x78e2ce1a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tes1vera.2f",          0x0100000, 0xfbb0b146, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tes1rom0l.ic6",        0x0200000, 0xfc904ede, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "tes1rom0u.ic5",        0x0200000, 0x57b38f5d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "tes1rom1l.ic8",        0x0200000, 0xaa48f04b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "tes1rom1u.ic3",        0x0200000, 0xb147c543, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "tes1rom2l.ic7",        0x0200000, 0xb08da52c, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "tes1rom2u.ic4",        0x0200000, 0x8a1561b8, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "tes1rom3l.ic9",        0x0200000, 0xd5ac0f18, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "tes1rom3u.ic1",        0x0200000, 0x44ed509d, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "tes1sprog.6d",         0x0040000, 0xaf18759f, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "tes1wave.8k",          0x0400000, 0x34a34eab, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(tekken2ua, tekken2ua, namcoc76)
STD_ROM_FN(tekken2ua)

static const S11RomLoad tekken2uaLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken2uaInit()
{
	return S11Init(tekken2uaLoad, S11_ROM8|S11_COH100, KEYCUS_C406, 0x1000000);
}

struct BurnDriver BurnDrvTekken2ua = {
	"tekken2ua", "tekken2", "namcoc76", NULL, "1995",
	"Tekken 2 (US, TES3/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken2uaRomInfo, tekken2uaRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	tekken2uaInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Soul Edge Ver. II (Asia, SO4/VER.C)

static struct BurnRomInfo souledgeRomDesc[] = {
	{ "so4verc.2l",           0x0100000, 0x12b8ae0d, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "so4verc.2j",           0x0100000, 0x938262b0, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "so1verc.2k",           0x0100000, 0x1789e399, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "so1verc.2f",           0x0100000, 0x8cffe1c3, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "so1rom0u.ic5",         0x0200000, 0xe364d673, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "so1rom0l.ic6",         0x0200000, 0x9c5b0858, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "so1rom1u.ic3",         0x0200000, 0x8f9d8c5b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "so1rom1l.ic8",         0x0200000, 0x4406ef16, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "so1rom2u.ic4",         0x0200000, 0xb4baa886, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "so1rom2l.ic7",         0x0200000, 0x37c1f66e, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "so1rom3u.ic1",         0x0200000, 0xf11bd521, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "so1rom3l.ic9",         0x0200000, 0x84465bcc, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "so1sprogc.6d",         0x0040000, 0x2bbc118c, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "so1wave.8k",           0x0400000, 0x0e68836b, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(souledge, souledge, namcoc76)
STD_ROM_FN(souledge)

static const S11RomLoad souledgeLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 souledgeInit()
{
	return S11Init(souledgeLoad, S11_ROM8, KEYCUS_C409, 0x1000000);
}

struct BurnDriver BurnDrvSouledge = {
	"souledge", NULL, "namcoc76", NULL, "1996",
	"Soul Edge Ver. II (Asia, SO4/VER.C)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, souledgeRomInfo, souledgeRomName, NULL, NULL, NULL, NULL, SouledgeInputInfo, SouledgeDIPInfo,
	souledgeInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Soul Edge Ver. II (US, SO3/VER.C)

static struct BurnRomInfo souledgeucRomDesc[] = {
	{ "so3verc.2l",           0x0100000, 0xc90e343b, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "so3verc.2j",           0x0100000, 0xb7466db5, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "so1verc.2k",           0x0100000, 0x1789e399, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "so1verc.2f",           0x0100000, 0x8cffe1c3, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "so1rom0u.ic5",         0x0200000, 0xe364d673, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "so1rom0l.ic6",         0x0200000, 0x9c5b0858, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "so1rom1u.ic3",         0x0200000, 0x8f9d8c5b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "so1rom1l.ic8",         0x0200000, 0x4406ef16, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "so1rom2u.ic4",         0x0200000, 0xb4baa886, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "so1rom2l.ic7",         0x0200000, 0x37c1f66e, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "so1rom3u.ic1",         0x0200000, 0xf11bd521, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "so1rom3l.ic9",         0x0200000, 0x84465bcc, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "so1sprogc.6d",         0x0040000, 0x2bbc118c, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "so1wave.8k",           0x0400000, 0x0e68836b, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(souledgeuc, souledgeuc, namcoc76)
STD_ROM_FN(souledgeuc)

static const S11RomLoad souledgeucLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 souledgeucInit()
{
	return S11Init(souledgeucLoad, S11_ROM8, KEYCUS_C409, 0x1000000);
}

struct BurnDriver BurnDrvSouledgeuc = {
	"souledgeuc", "souledge", "namcoc76", NULL, "1995",
	"Soul Edge Ver. II (US, SO3/VER.C)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, souledgeucRomInfo, souledgeucRomName, NULL, NULL, NULL, NULL, SouledgeInputInfo, SouledgeDIPInfo,
	souledgeucInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Soul Edge (World, SO2/VER.A)

static struct BurnRomInfo souledgeaRomDesc[] = {
	{ "so2vera.2l",           0x0100000, 0x0e9efc5c, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "so2vera.2j",           0x0100000, 0xfda023f5, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "so2vera.2k",           0x0100000, 0x29bdc6bb, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "so2vera.2f",           0x0100000, 0xc035b71b, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "so1rom0u.ic5",         0x0200000, 0xe364d673, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "so1rom0l.ic6",         0x0200000, 0x9c5b0858, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "so1rom1u.ic3",         0x0200000, 0x8f9d8c5b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "so1rom1l.ic8",         0x0200000, 0x4406ef16, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "so1rom2u.ic4",         0x0200000, 0xb4baa886, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "so1rom2l.ic7",         0x0200000, 0x37c1f66e, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "so1rom3u.ic1",         0x0200000, 0xf11bd521, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "so1rom3l.ic9",         0x0200000, 0x84465bcc, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "so1sprog.6d",          0x0040000, 0xf6f682b7, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "so1wave.8k",           0x0400000, 0x0e68836b, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(souledgea, souledgea, namcoc76)
STD_ROM_FN(souledgea)

static const S11RomLoad souledgeaLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 souledgeaInit()
{
	return S11Init(souledgeaLoad, S11_ROM8, KEYCUS_C409, 0x1000000);
}

struct BurnDriver BurnDrvSouledgea = {
	"souledgea", "souledge", "namcoc76", NULL, "1995",
	"Soul Edge (World, SO2/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, souledgeaRomInfo, souledgeaRomName, NULL, NULL, NULL, NULL, SouledgeInputInfo, SouledgeDIPInfo,
	souledgeaInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Soul Edge (US, SO3/VER.A)

static struct BurnRomInfo souledgeuaRomDesc[] = {
	{ "so3vera.2l",           0x0100000, 0x19b39096, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "so3vera.2j",           0x0100000, 0x09eda46f, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "so1vera.2k",           0x0100000, 0x29bdc6bb, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "so1vera.2f",           0x0100000, 0xc035b71b, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "so1rom0u.ic5",         0x0200000, 0xe364d673, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "so1rom0l.ic6",         0x0200000, 0x9c5b0858, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "so1rom1u.ic3",         0x0200000, 0x8f9d8c5b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "so1rom1l.ic8",         0x0200000, 0x4406ef16, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "so1rom2u.ic4",         0x0200000, 0xb4baa886, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "so1rom2l.ic7",         0x0200000, 0x37c1f66e, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "so1rom3u.ic1",         0x0200000, 0xf11bd521, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "so1rom3l.ic9",         0x0200000, 0x84465bcc, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "so1sprog.6d",          0x0040000, 0xf6f682b7, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "so1wave.8k",           0x0400000, 0x0e68836b, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(souledgeua, souledgeua, namcoc76)
STD_ROM_FN(souledgeua)

static const S11RomLoad souledgeuaLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 souledgeuaInit()
{
	return S11Init(souledgeuaLoad, S11_ROM8, KEYCUS_C409, 0x1000000);
}

struct BurnDriver BurnDrvSouledgeua = {
	"souledgeua", "souledge", "namcoc76", NULL, "1995",
	"Soul Edge (US, SO3/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, souledgeuaRomInfo, souledgeuaRomName, NULL, NULL, NULL, NULL, SouledgeInputInfo, SouledgeDIPInfo,
	souledgeuaInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Soul Edge (Japan, SO1/VER.A)

static struct BurnRomInfo souledgejaRomDesc[] = {
	{ "so1vera.2l",           0x0100000, 0xbafb94c8, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "so1vera.2j",           0x0100000, 0xabe2d28e, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "so1vera.2k",           0x0100000, 0x29bdc6bb, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "so1vera.2f",           0x0100000, 0xc035b71b, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "so1rom0u.ic5",         0x0200000, 0xe364d673, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "so1rom0l.ic6",         0x0200000, 0x9c5b0858, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "so1rom1u.ic3",         0x0200000, 0x8f9d8c5b, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "so1rom1l.ic8",         0x0200000, 0x4406ef16, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "so1rom2u.ic4",         0x0200000, 0xb4baa886, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "so1rom2l.ic7",         0x0200000, 0x37c1f66e, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "so1rom3u.ic1",         0x0200000, 0xf11bd521, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "so1rom3l.ic9",         0x0200000, 0x84465bcc, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "so1sprog.6d",          0x0040000, 0xf6f682b7, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "so1wave.8k",           0x0400000, 0x0e68836b, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(souledgeja, souledgeja, namcoc76)
STD_ROM_FN(souledgeja)

static const S11RomLoad souledgejaLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 souledgejaInit()
{
	return S11Init(souledgejaLoad, S11_ROM8, KEYCUS_C409, 0x1000000);
}

struct BurnDriver BurnDrvSouledgeja = {
	"souledgeja", "souledge", "namcoc76", NULL, "1995",
	"Soul Edge (Japan, SO1/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, souledgejaRomInfo, souledgejaRomName, NULL, NULL, NULL, NULL, SouledgeInputInfo, SouledgeDIPInfo,
	souledgejaInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Dunk Mania (World, DM2/VER.C)

static struct BurnRomInfo dunkmniaRomDesc[] = {
	{ "dm2verc.2l",           0x0100000, 0xf6a6c46e, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "dm2verc.2j",           0x0100000, 0x1df539ce, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "dm1verc.2k",           0x0100000, 0xc8d72f78, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "dm1verc.2f",           0x0100000, 0xd379dfa9, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "dm1rom0l.ic5",         0x0400000, 0x4bb5d71d, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "dm1rom0u.ic6",         0x0400000, 0xc16b47c5, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "dm1rom1l.ic3",         0x0400000, 0x20dd3294, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "dm1rom1u.ic8",         0x0400000, 0x01e905d3, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "dm1sprog.6d",          0x0040000, 0xde1cbc78, 3 | BRF_PRG | BRF_ESS }, //  8
	{ "dm1wave.8k",           0x0400000, 0x883d7455, 4 | BRF_SND }, //  9
};

STDROMPICKEXT(dunkmnia, dunkmnia, namcoc76)
STD_ROM_FN(dunkmnia)

static const S11RomLoad dunkmniaLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  8, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  9, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  9, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 dunkmniaInit()
{
	return S11Init(dunkmniaLoad, S11_ROM8, KEYCUS_C410, 0x1000000);
}

struct BurnDriver BurnDrvDunkmnia = {
	"dunkmnia", NULL, "namcoc76", NULL, "1995",
	"Dunk Mania (World, DM2/VER.C)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 4, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, dunkmniaRomInfo, dunkmniaRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	dunkmniaInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Dunk Mania (Japan, DM1/VER.C)

static struct BurnRomInfo dunkmniajcRomDesc[] = {
	{ "dm1verc.2l",           0x0100000, 0x6c81654a, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "dm1verc.2j",           0x0100000, 0x10329b7e, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "dm1verc.2k",           0x0100000, 0xc8d72f78, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "dm1verc.2f",           0x0100000, 0xd379dfa9, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "dm1rom0l.ic5",         0x0400000, 0x4bb5d71d, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "dm1rom0u.ic6",         0x0400000, 0xc16b47c5, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "dm1rom1l.ic3",         0x0400000, 0x20dd3294, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "dm1rom1u.ic8",         0x0400000, 0x01e905d3, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "dm1sprog.6d",          0x0040000, 0xde1cbc78, 3 | BRF_PRG | BRF_ESS }, //  8
	{ "dm1wave.8k",           0x0400000, 0x883d7455, 4 | BRF_SND }, //  9
};

STDROMPICKEXT(dunkmniajc, dunkmniajc, namcoc76)
STD_ROM_FN(dunkmniajc)

static const S11RomLoad dunkmniajcLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  8, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  9, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  9, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 dunkmniajcInit()
{
	return S11Init(dunkmniajcLoad, S11_ROM8, KEYCUS_C410, 0x1000000);
}

struct BurnDriver BurnDrvDunkmniajc = {
	"dunkmniajc", "dunkmnia", "namcoc76", NULL, "1995",
	"Dunk Mania (Japan, DM1/VER.C)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 4, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, dunkmniajcRomInfo, dunkmniajcRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	dunkmniajcInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Xevious 3D/G (World, XV32/VER.B)

static struct BurnRomInfo xevi3dgRomDesc[] = {
	{ "xv32verb.2l",          0x0100000, 0x6ffcceac, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "xv32verb.2j",          0x0100000, 0xc096dd18, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "xv31vera.2k",          0x0100000, 0x3d58138e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "xv31vera.2f",          0x0100000, 0x9e8780a2, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "xv31rom0l.ic5",        0x0200000, 0x24e1e262, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "xv31rom0u.ic6",        0x0200000, 0xcae38ef3, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "xv31rom1l.ic3",        0x0200000, 0x46b4cb72, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "xv31rom1u.ic8",        0x0200000, 0xbe0eb5d1, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "xv31rom2l.ic4",        0x0200000, 0x8403a277, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "xv31rom2u.ic7",        0x0200000, 0xecf70432, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "xv31sprog.6d",         0x0040000, 0xe50b856a, 3 | BRF_PRG | BRF_ESS }, // 10
	{ "xv31wave.8k",          0x0400000, 0x14f25ddd, 4 | BRF_SND }, // 11
};

STDROMPICKEXT(xevi3dg, xevi3dg, namcoc76)
STD_ROM_FN(xevi3dg)

static const S11RomLoad xevi3dgLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 11, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 11, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 xevi3dgInit()
{
	return S11Init(xevi3dgLoad, S11_ROM8, KEYCUS_C430, 0x1000000);
}

struct BurnDriver BurnDrvXevi3dg = {
	"xevi3dg", NULL, "namcoc76", NULL, "1995",
	"Xevious 3D/G (World, XV32/VER.B)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 4, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, xevi3dgRomInfo, xevi3dgRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	xevi3dgInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Xevious 3D/G (World, XV32/VER.A)

static struct BurnRomInfo xevi3dgaRomDesc[] = {
	{ "xv32vera.2l",          0x0100000, 0xbb5c0f1b, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "xv32vera.2j",          0x0100000, 0x21e20037, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "xv31vera.2k",          0x0100000, 0x3d58138e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "xv31vera.2f",          0x0100000, 0x9e8780a2, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "xv31rom0l.ic5",        0x0200000, 0x24e1e262, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "xv31rom0u.ic6",        0x0200000, 0xcae38ef3, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "xv31rom1l.ic3",        0x0200000, 0x46b4cb72, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "xv31rom1u.ic8",        0x0200000, 0xbe0eb5d1, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "xv31rom2l.ic4",        0x0200000, 0x8403a277, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "xv31rom2u.ic7",        0x0200000, 0xecf70432, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "xv31sprog.6d",         0x0040000, 0x7e9fc6a0, 3 | BRF_PRG | BRF_ESS }, // 10
	{ "xv31wave.8k",          0x0400000, 0x14f25ddd, 4 | BRF_SND }, // 11
};

STDROMPICKEXT(xevi3dga, xevi3dga, namcoc76)
STD_ROM_FN(xevi3dga)

static const S11RomLoad xevi3dgaLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 11, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 11, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 xevi3dgaInit()
{
	return S11Init(xevi3dgaLoad, S11_ROM8, KEYCUS_C430, 0x1000000);
}

struct BurnDriver BurnDrvXevi3dga = {
	"xevi3dga", "xevi3dg", "namcoc76", NULL, "1995",
	"Xevious 3D/G (World, XV32/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 4, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, xevi3dgaRomInfo, xevi3dgaRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	xevi3dgaInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Xevious 3D/G (Japan, XV31/VER.A)

static struct BurnRomInfo xevi3dgjRomDesc[] = {
	{ "xv31vera.2l",          0x0100000, 0x419e0f13, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "xv31vera.2j",          0x0100000, 0xdf95373a, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "xv31vera.2k",          0x0100000, 0x3d58138e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "xv31vera.2f",          0x0100000, 0x9e8780a2, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "xv31rom0l.ic5",        0x0200000, 0x24e1e262, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "xv31rom0u.ic6",        0x0200000, 0xcae38ef3, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "xv31rom1l.ic3",        0x0200000, 0x46b4cb72, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "xv31rom1u.ic8",        0x0200000, 0xbe0eb5d1, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "xv31rom2l.ic4",        0x0200000, 0x8403a277, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "xv31rom2u.ic7",        0x0200000, 0xecf70432, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "xv31sprog.6d",         0x0040000, 0xe50b856a, 3 | BRF_PRG | BRF_ESS }, // 10
	{ "xv31wave.8k",          0x0400000, 0x14f25ddd, 4 | BRF_SND }, // 11
};

STDROMPICKEXT(xevi3dgj, xevi3dgj, namcoc76)
STD_ROM_FN(xevi3dgj)

static const S11RomLoad xevi3dgjLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 11, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 11, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 xevi3dgjInit()
{
	return S11Init(xevi3dgjLoad, S11_ROM8, KEYCUS_C430, 0x1000000);
}

struct BurnDriver BurnDrvXevi3dgj = {
	"xevi3dgj", "xevi3dg", "namcoc76", NULL, "1995",
	"Xevious 3D/G (Japan, XV31/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 4, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, xevi3dgjRomInfo, xevi3dgjRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	xevi3dgjInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Prime Goal EX (Japan, PG1/VER.A)

static struct BurnRomInfo primglexRomDesc[] = {
	{ "pg1vera.2l",           0x0100000, 0xfc15fd1a, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "pg1vera.2j",           0x0100000, 0x79955553, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "pg1rom0u.ic5",         0x0400000, 0x2a503f2f, 2 | BRF_PRG | BRF_ESS }, //  2
	{ "pg1rom0l.ic6",         0x0400000, 0x54cef992, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "pg1rom1u.ic3",         0x0400000, 0x1ee41152, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "pg1rom1l.ic8",         0x0400000, 0x59b5a71c, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "pg1sprog.6d",          0x0040000, 0xe7c3396d, 3 | BRF_PRG | BRF_ESS }, //  6
	{ "pg1wave.8k",           0x0400000, 0xfc9ad9eb, 4 | BRF_SND }, //  7
};

STDROMPICKEXT(primglex, primglex, namcoc76)
STD_ROM_FN(primglex)

static const S11RomLoad primglexLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  3, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  4, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  5, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE_HALF,  0x0200000 },
	{  6, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  7, S11_WAVEROM, 0x0000000, S11_LOAD16_WORD_SWAP,  0x0400000 },
	{  7, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 primglexInit()
{
	return S11Init(primglexLoad, S11_ROM8, KEYCUS_C411, 0x1000000);
}

struct BurnDriver BurnDrvPrimglex = {
	"primglex", NULL, "namcoc76", NULL, "1996",
	"Prime Goal EX (Japan, PG1/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSFOOTBALL, 0,
	NULL, primglexRomInfo, primglexRomName, NULL, NULL, NULL, NULL, TekkenInputInfo, TekkenDIPInfo,
	primglexInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Dancing Eyes (World, DC2/VER.B)

static struct BurnRomInfo danceyesRomDesc[] = {
	{ "dc2verb.2l",           0x0100000, 0x9f605dd9, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "dc2verb.2j",           0x0100000, 0x210d7e22, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "dc1vera.2k",           0x0100000, 0xbdd9484e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "dc1vera.2f",           0x0100000, 0x25a2f06f, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "dc1rom0l.ic5",         0x0200000, 0x8b5b4b13, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "dc1rom0u.ic6",         0x0200000, 0x93ca9bd0, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "dc1rom1l.ic3",         0x0200000, 0x380e0282, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "dc1rom1u.ic8",         0x0200000, 0x47d966a7, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "dc1rom2l.ic4",         0x0200000, 0x8f130220, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "dc1rom2u.ic7",         0x0200000, 0x24514dc6, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "dc1rom3l.ic1",         0x0200000, 0xa76bcd4c, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "dc1rom3u.ic9",         0x0200000, 0x1405d123, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "dc1sprog.6d",          0x0040000, 0x96cd7788, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "dc1wave.8k",           0x0400000, 0x8ba0f6a7, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(danceyes, danceyes, namcoc76)
STD_ROM_FN(danceyes)

static const S11RomLoad danceyesLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 danceyesInit()
{
	return S11Init(danceyesLoad, S11_ROM8, KEYCUS_C431, 0x1000000);
}

struct BurnDriver BurnDrvDanceyes = {
	"danceyes", NULL, "namcoc76", NULL, "1996",
	"Dancing Eyes (World, DC2/VER.B)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 4, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, danceyesRomInfo, danceyesRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	danceyesInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Dancing Eyes (US, DC3/VER.C)

static struct BurnRomInfo danceyesuRomDesc[] = {
	{ "dc3verc.2l",           0x0100000, 0xa7a00bc6, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "dc3verc.2j",           0x0100000, 0x02fc2415, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "dc1vera.2k",           0x0100000, 0xbdd9484e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "dc1vera.2f",           0x0100000, 0x25a2f06f, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "dc1rom0l.ic5",         0x0200000, 0x8b5b4b13, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "dc1rom0u.ic6",         0x0200000, 0x93ca9bd0, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "dc1rom1l.ic3",         0x0200000, 0x380e0282, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "dc1rom1u.ic8",         0x0200000, 0x47d966a7, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "dc1rom2l.ic4",         0x0200000, 0x8f130220, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "dc1rom2u.ic7",         0x0200000, 0x24514dc6, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "dc1rom3l.ic1",         0x0200000, 0xa76bcd4c, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "dc1rom3u.ic9",         0x0200000, 0x1405d123, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "dc1sprog.6d",          0x0040000, 0x96cd7788, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "dc1wave.8k",           0x0400000, 0x8ba0f6a7, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(danceyesu, danceyesu, namcoc76)
STD_ROM_FN(danceyesu)

static const S11RomLoad danceyesuLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 danceyesuInit()
{
	return S11Init(danceyesuLoad, S11_ROM8, KEYCUS_C431, 0x1000000);
}

struct BurnDriver BurnDrvDanceyesu = {
	"danceyesu", "danceyes", "namcoc76", NULL, "1996",
	"Dancing Eyes (US, DC3/VER.C)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 4, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, danceyesuRomInfo, danceyesuRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	danceyesuInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Dancing Eyes (Japan, DC1/VER.A)

static struct BurnRomInfo danceyesjRomDesc[] = {
	{ "dc1vera.2l",           0x0100000, 0xb164ad67, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "dc1vera.2j",           0x0100000, 0x28e4cb3d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "dc1vera.2k",           0x0100000, 0xbdd9484e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "dc1vera.2f",           0x0100000, 0x25a2f06f, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "dc1rom0l.ic5",         0x0200000, 0x8b5b4b13, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "dc1rom0u.ic6",         0x0200000, 0x93ca9bd0, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "dc1rom1l.ic3",         0x0200000, 0x380e0282, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "dc1rom1u.ic8",         0x0200000, 0x47d966a7, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "dc1rom2l.ic4",         0x0200000, 0x8f130220, 2 | BRF_PRG | BRF_ESS }, //  8
	{ "dc1rom2u.ic7",         0x0200000, 0x24514dc6, 2 | BRF_PRG | BRF_ESS }, //  9
	{ "dc1rom3l.ic1",         0x0200000, 0xa76bcd4c, 2 | BRF_PRG | BRF_ESS }, // 10
	{ "dc1rom3u.ic9",         0x0200000, 0x1405d123, 2 | BRF_PRG | BRF_ESS }, // 11
	{ "dc1sprog.6d",          0x0040000, 0x96cd7788, 3 | BRF_PRG | BRF_ESS }, // 12
	{ "dc1wave.8k",           0x0400000, 0x8ba0f6a7, 4 | BRF_SND }, // 13
};

STDROMPICKEXT(danceyesj, danceyesj, namcoc76)
STD_ROM_FN(danceyesj)

static const S11RomLoad danceyesjLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  6, S11_BANKROM, 0x0400000, S11_LOAD16_BYTE,       0x0200000 },
	{  7, S11_BANKROM, 0x0400001, S11_LOAD16_BYTE,       0x0200000 },
	{  8, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0200000 },
	{  9, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0200000 },
	{ 10, S11_BANKROM, 0x0c00000, S11_LOAD16_BYTE,       0x0200000 },
	{ 11, S11_BANKROM, 0x0c00001, S11_LOAD16_BYTE,       0x0200000 },
	{ 12, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{ 13, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{ 13, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 danceyesjInit()
{
	return S11Init(danceyesjLoad, S11_ROM8, KEYCUS_C431, 0x1000000);
}

struct BurnDriver BurnDrvDanceyesj = {
	"danceyesj", "danceyes", "namcoc76", NULL, "1996",
	"Dancing Eyes (Japan, DC1/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 4, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, danceyesjRomInfo, danceyesjRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	danceyesjInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Pocket Racer (Japan, PKR1/VER.B)

static struct BurnRomInfo pocketrcRomDesc[] = {
	{ "pkr1verb.2l",          0x0100000, 0x300d906a, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "pkr1verb.2j",          0x0100000, 0xd5f47526, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "pkr1rom0l.ic5",        0x0200000, 0x6c9b074c, 2 | BRF_PRG | BRF_ESS }, //  2
	{ "pkr1rom0u.ic6",        0x0200000, 0xa55c0906, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "pkr1verb.6d",          0x0040000, 0x9bf08992, 3 | BRF_PRG | BRF_ESS }, //  4
	{ "pkr1wave.8k",          0x0400000, 0x72517c46, 4 | BRF_SND }, //  5
};

STDROMPICKEXT(pocketrc, pocketrc, namcoc76)
STD_ROM_FN(pocketrc)

static const S11RomLoad pocketrcLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0200000 },
	{  3, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0200000 },
	{  4, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  5, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  5, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 pocketrcInit()
{
	return S11Init(pocketrcLoad, S11_ROM8|S11_POCKETRC, KEYCUS_C432, 0x1000000);
}

struct BurnDriver BurnDrvPocketrc = {
	"pocketrc", NULL, "namcoc76", NULL, "1996",
	"Pocket Racer (Japan, PKR1/VER.B)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 1, HARDWARE_SONY_PSX_ARCADE, GBF_RACING, 0,
	NULL, pocketrcRomInfo, pocketrcRomName, NULL, NULL, NULL, NULL, PocketrcInputInfo, PocketrcDIPInfo,
	pocketrcInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Star Sweep (World, STP2/VER.A)

static struct BurnRomInfo starswepRomDesc[] = {
	{ "stp2vera.2l",          0x0100000, 0xa03f4bac, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "stp2vera.2j",          0x0100000, 0x590da032, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "stp2vera.2k",          0x0100000, 0xac8717d5, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "stp2vera.2f",          0x0100000, 0x42733309, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "stp2vera.6d",          0x0040000, 0x08aaaf6a, 3 | BRF_PRG | BRF_ESS }, //  4
	{ "stp1wave.8k",          0x0400000, 0x18f30e92, 4 | BRF_SND }, //  5
};

STDROMPICKEXT(starswep, starswep, namcoc76)
STD_ROM_FN(starswep)

static const S11RomLoad starswepLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  5, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  5, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 starswepInit()
{
	return S11Init(starswepLoad, 0, KEYCUS_C442, 0x0000000);
}

struct BurnDriver BurnDrvStarswep = {
	"starswep", NULL, "namcoc76", NULL, "1997",
	"Star Sweep (World, STP2/VER.A)\0", NULL, "Axela / Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 4, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, starswepRomInfo, starswepRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	starswepInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Star Sweep (Japan, STP1/VER.A)

static struct BurnRomInfo starswepjRomDesc[] = {
	{ "stp1vera.1j",          0x0200000, 0xef83e126, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "stp1vera.1l",          0x0200000, 0x0ee7fe1e, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "stp1sprog.7e",         0x0040000, 0x08aaaf6a, 3 | BRF_PRG | BRF_ESS }, //  2
	{ "stp1wave.8k",          0x0400000, 0x18f30e92, 4 | BRF_SND }, //  3
};

STDROMPICKEXT(starswepj, starswepj, namcoc76)
STD_ROM_FN(starswepj)

static const S11RomLoad starswepjLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD,              0x0200000 },
	{  1, S11_MAINROM, 0x0200000, S11_LOAD,              0x0200000 },
	{  2, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  3, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  3, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 starswepjInit()
{
	return S11Init(starswepjLoad, 0, KEYCUS_C442, 0x0000000);
}

struct BurnDriver BurnDrvStarswepj = {
	"starswepj", "starswep", "namcoc76", NULL, "1997",
	"Star Sweep (Japan, STP1/VER.A)\0", NULL, "Axela / Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 4, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, starswepjRomInfo, starswepjRomName, NULL, NULL, NULL, NULL, Namcos11InputInfo, Namcos11DIPInfo,
	starswepjInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Kosodate Quiz My Angel 3 (Japan, KQT1/VER.A)

static struct BurnRomInfo myangel3RomDesc[] = {
	{ "kqt1vera.1j",          0x0200000, 0xdf7aef8a, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "kqt1vera.1l",          0x0200000, 0xffc51c01, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "kqt1prg0l.ic2",        0x0800000, 0xd67eee66, 2 | BRF_PRG | BRF_ESS }, //  2
	{ "kqt1prg0u.ic5",        0x0800000, 0x4d1c7bf3, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "kqt1prg1l.ic3",        0x0800000, 0x298d8eeb, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "kqt1prg1u.ic6",        0x0800000, 0x911783db, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "kqt1sprog.7e",         0x0040000, 0xbb1888a6, 3 | BRF_PRG | BRF_ESS }, //  6
	{ "kqt1wave.8k",          0x0400000, 0x92ca8e4f, 4 | BRF_SND }, //  7
};

STDROMPICKEXT(myangel3, myangel3, namcoc76)
STD_ROM_FN(myangel3)

static const S11RomLoad myangel3Load[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD,              0x0200000 },
	{  1, S11_MAINROM, 0x0200000, S11_LOAD,              0x0200000 },
	{  2, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0800000 },
	{  3, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0800000 },
	{  4, S11_BANKROM, 0x1000000, S11_LOAD16_BYTE,       0x0800000 },
	{  5, S11_BANKROM, 0x1000001, S11_LOAD16_BYTE,       0x0800000 },
	{  6, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  7, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  7, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 myangel3Init()
{
	return S11Init(myangel3Load, S11_ROM8_64, KEYCUS_C443, 0x2000000);
}

struct BurnDriver BurnDrvMyangel3 = {
	"myangel3", NULL, "namcoc76", NULL, "1998",
	"Kosodate Quiz My Angel 3 (Japan, KQT1/VER.A)\0", NULL, "MOSS / Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_QUIZ, 0,
	NULL, myangel3RomInfo, myangel3RomName, NULL, NULL, NULL, NULL, Myangel3InputInfo, Myangel3DIPInfo,
	myangel3Init, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Point Blank 2 (World, GNB2/VER.A)

static struct BurnRomInfo ptblank2aRomDesc[] = {
	{ "gnb2vera.2l",          0x0100000, 0x4926599d, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "gnb2vera.2j",          0x0100000, 0x2aba8c09, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "gnb1vera.2k",          0x0100000, 0xe6335e4e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "gnb1vera.2f",          0x0100000, 0x2bb7eb6d, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "gnb2prg.1",            0x0400000, 0x8a8e77c3, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "gnb2prg.2",            0x0400000, 0x563edc3f, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "gnb2prg.3",            0x0400000, 0x94fbe733, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "gnb2prg.4",            0x0400000, 0x1cbe79a6, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "gnb1vera.6d",          0x0040000, 0x6461ae77, 3 | BRF_PRG | BRF_ESS }, //  8
	{ "gnb1wave.8k",          0x0400000, 0x4e19d9d6, 4 | BRF_SND }, //  9
};

STDROMPICKEXT(ptblank2a, ptblank2a, namcoc76)
STD_ROM_FN(ptblank2a)

static const S11RomLoad ptblank2aLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0400000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0400000 },
	{  6, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0400000 },
	{  7, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0400000 },
	{  8, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  9, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  9, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ptblank2aInit()
{
	return S11Init(ptblank2aLoad, S11_ROM8_64|S11_GUN, KEYCUS_C443, 0x2000000);
}

struct BurnDriver BurnDrvPtblank2a = {
	"ptblank2a", "ptblank2", "namcoc76", NULL, "1999",
	"Point Blank 2 (World, GNB2/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, ptblank2aRomInfo, ptblank2aRomName, NULL, NULL, NULL, NULL, Ptblank2uaInputInfo, Ptblank2uaDIPInfo,
	ptblank2aInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Point Blank 2 (World, GNB2/VER.A alt)

static struct BurnRomInfo ptblank2bRomDesc[] = {
	{ "gnb2vera.1j",          0x0200000, 0xdf0bc5f0, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "gnb2vera.1l",          0x0200000, 0x8a274d96, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "gnb2prg.1",            0x0400000, 0x8a8e77c3, 2 | BRF_PRG | BRF_ESS }, //  2
	{ "gnb2prg.2",            0x0400000, 0x563edc3f, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "gnb2prg.3",            0x0400000, 0x94fbe733, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "gnb2prg.4",            0x0400000, 0x1cbe79a6, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "gnb1vera.7e",          0x0040000, 0x6461ae77, 3 | BRF_PRG | BRF_ESS }, //  6
	{ "gnb1wave.8k",          0x0400000, 0x4e19d9d6, 4 | BRF_SND }, //  7
};

STDROMPICKEXT(ptblank2b, ptblank2b, namcoc76)
STD_ROM_FN(ptblank2b)

static const S11RomLoad ptblank2bLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD,              0x0200000 },
	{  1, S11_MAINROM, 0x0200000, S11_LOAD,              0x0200000 },
	{  2, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0400000 },
	{  3, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0400000 },
	{  4, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0400000 },
	{  5, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0400000 },
	{  6, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  7, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  7, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ptblank2bInit()
{
	return S11Init(ptblank2bLoad, S11_ROM8_64|S11_GUN, KEYCUS_C443, 0x2000000);
}

struct BurnDriver BurnDrvPtblank2b = {
	"ptblank2b", "ptblank2", "namcoc76", NULL, "1999",
	"Point Blank 2 (World, GNB2/VER.A alt)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, ptblank2bRomInfo, ptblank2bRomName, NULL, NULL, NULL, NULL, Ptblank2uaInputInfo, Ptblank2uaDIPInfo,
	ptblank2bInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Point Blank 2 (World, unknown version)

static struct BurnRomInfo ptblank2cRomDesc[] = {
	{ "gnb2verx.2l",          0x0100000, 0xc2a02ccf, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "gnb2verx.2j",          0x0100000, 0x96abd746, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "gnb1vera.2k",          0x0100000, 0xe6335e4e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "gnb1vera.2f",          0x0100000, 0x2bb7eb6d, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "gnb2prg.1",            0x0400000, 0x8a8e77c3, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "gnb2prg.2",            0x0400000, 0x563edc3f, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "gnb2prg.3",            0x0400000, 0x94fbe733, 2 | BRF_PRG | BRF_ESS }, //  6
	{ "gnb2prg.4",            0x0400000, 0x1cbe79a6, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "gnb1vera.6d",          0x0040000, 0x6461ae77, 3 | BRF_PRG | BRF_ESS }, //  8
	{ "gnb1wave.8k",          0x0400000, 0x4e19d9d6, 4 | BRF_SND }, //  9
};

STDROMPICKEXT(ptblank2c, ptblank2c, namcoc76)
STD_ROM_FN(ptblank2c)

static const S11RomLoad ptblank2cLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0400000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0400000 },
	{  6, S11_BANKROM, 0x0800000, S11_LOAD16_BYTE,       0x0400000 },
	{  7, S11_BANKROM, 0x0800001, S11_LOAD16_BYTE,       0x0400000 },
	{  8, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  9, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  9, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ptblank2cInit()
{
	return S11Init(ptblank2cLoad, S11_ROM8_64|S11_GUN, KEYCUS_C443, 0x2000000);
}

struct BurnDriver BurnDrvPtblank2c = {
	"ptblank2c", "ptblank2", "namcoc76", NULL, "1999",
	"Point Blank 2 (World, unknown version)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, ptblank2cRomInfo, ptblank2cRomName, NULL, NULL, NULL, NULL, Ptblank2uaInputInfo, Ptblank2uaDIPInfo,
	ptblank2cInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Point Blank 2 (US, GNB3/VER.A)

static struct BurnRomInfo ptblank2uaRomDesc[] = {
	{ "gnb3vera.2l",          0x0100000, 0x57ad719a, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "gnb3vera.2j",          0x0100000, 0x0378af98, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "gnb1vera.2k",          0x0100000, 0xe6335e4e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "gnb1vera.2f",          0x0100000, 0x2bb7eb6d, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "gnb1prg0l.ic2",        0x0800000, 0x78746037, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "gnb1prg0u.ic5",        0x0800000, 0x697d3279, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "gnb1vera.6d",          0x0040000, 0x6461ae77, 3 | BRF_PRG | BRF_ESS }, //  6
	{ "gnb1wave.8k",          0x0400000, 0x4e19d9d6, 4 | BRF_SND }, //  7
};

STDROMPICKEXT(ptblank2ua, ptblank2ua, namcoc76)
STD_ROM_FN(ptblank2ua)

static const S11RomLoad ptblank2uaLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0800000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0800000 },
	{  6, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  7, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  7, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ptblank2uaInit()
{
	return S11Init(ptblank2uaLoad, S11_ROM8_64|S11_GUN, KEYCUS_C443, 0x2000000);
}

struct BurnDriver BurnDrvPtblank2ua = {
	"ptblank2ua", "ptblank2", "namcoc76", NULL, "1999",
	"Point Blank 2 (US, GNB3/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, ptblank2uaRomInfo, ptblank2uaRomName, NULL, NULL, NULL, NULL, Ptblank2uaInputInfo, Ptblank2uaDIPInfo,
	ptblank2uaInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};

// Gunbarl (Japan, GNB1/VER.A)

static struct BurnRomInfo gunbarlaRomDesc[] = {
	{ "gnb1vera.2l",          0x0100000, 0x405e2585, 1 | BRF_PRG | BRF_ESS }, //  0
	{ "gnb1vera.2j",          0x0100000, 0x2d2af8cf, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "gnb1vera.2k",          0x0100000, 0xe6335e4e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "gnb1vera.2f",          0x0100000, 0x2bb7eb6d, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "gnb1prg0l.ic2",        0x0800000, 0x78746037, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "gnb1prg0u.ic5",        0x0800000, 0x697d3279, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "gnb1vera.6d",          0x0040000, 0x6461ae77, 3 | BRF_PRG | BRF_ESS }, //  6
	{ "gnb1wave.8k",          0x0400000, 0x4e19d9d6, 4 | BRF_SND }, //  7
};

STDROMPICKEXT(gunbarla, gunbarla, namcoc76)
STD_ROM_FN(gunbarla)

static const S11RomLoad gunbarlaLoad[] = {
	{  0, S11_MAINROM, 0x0000000, S11_LOAD16_BYTE,       0x0100000 },
	{  1, S11_MAINROM, 0x0000001, S11_LOAD16_BYTE,       0x0100000 },
	{  2, S11_MAINROM, 0x0200000, S11_LOAD16_BYTE,       0x0100000 },
	{  3, S11_MAINROM, 0x0200001, S11_LOAD16_BYTE,       0x0100000 },
	{  4, S11_BANKROM, 0x0000000, S11_LOAD16_BYTE,       0x0800000 },
	{  5, S11_BANKROM, 0x0000001, S11_LOAD16_BYTE,       0x0800000 },
	{  6, S11_SUBROM,  0x0000000, S11_LOAD,              0x0040000 },
	{  7, S11_WAVEROM, 0x0000000, S11_LOAD,              0x0400000 },
	{  7, S11_WAVEROM, 0x0800000, S11_LOAD,              0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 gunbarlaInit()
{
	return S11Init(gunbarlaLoad, S11_ROM8_64|S11_GUN, KEYCUS_C443, 0x2000000);
}

struct BurnDriver BurnDrvGunbarla = {
	"gunbarla", "ptblank2", "namcoc76", NULL, "1999",
	"Gunbarl (Japan, GNB1/VER.A)\0", NULL, "Namco", "System 11",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, gunbarlaRomInfo, gunbarlaRomName, NULL, NULL, NULL, NULL, Ptblank2uaInputInfo, Ptblank2uaDIPInfo,
	gunbarlaInit, S11Exit, S11Frame, S11Draw, S11Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};
