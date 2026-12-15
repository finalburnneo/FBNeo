// FinalBurn Neo - Namco System 12 driver
// Based on the hardware description and per-game quirks documented in MAME's
// namcos12.cpp (R. Belmont, smf, and others).

#include "tiles_generic.h"
#include "psx_intf.h"
#include "h8_intf.h"
#include "c352.h"
#include "burn_gun.h"

// ROM loading tables
#define S12_MAINROM			1
#define S12_BANKROM			2
#define S12_SUBROM			3
#define S12_WAVEROM			4

#define S12_LOAD			0
#define S12_LOAD16_BYTE		1
#define S12_LOAD16_WORD_SWAP 2
#define S12_LOAD32_WORD		3
#define S12_LOAD32_BYTE		4

struct S12RomLoad {
	INT32  nRom;
	INT32  nRegion;
	UINT32 nOffset;
	INT32  nMode;
	UINT32 nSize;
};

// game flags
#define S12_BOOTHACK		0x0001	// COH-700b: 12 bytes copied to RAM before boot
#define S12_ALTBANK			0x0002
#define S12_TEKTAGT			0x0004
#define S12_SYS11GUN		0x0008	// Point Blank 2 / Ghoul Panic light guns
#define S12_ADCGUN			0x0010	// Golgo 13 gun via the H8 ADC
#define S12_PTBLANK2_PATCH	0x0020

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvMainROM;
static UINT8 *DrvBankROM;
static UINT8 *DrvSubROM;
static UINT8 *DrvSndROM;
static UINT8 *DrvShareRAM;
static UINT8 *DrvEEPROM;
static UINT32 *DrvPalette;

static UINT32 nBankROMLen;
static INT32 nBankCount;

static UINT8 DrvRecalc;

static INT32 game_flags;

static UINT32 dmaoffset;
static UINT32 bankoffset;
static UINT32 tektagdmaoffset;
static INT32  has_tektagt_dma;
static INT32  ttt_cnt;
static UINT32 ttt_val[2];

static UINT8  sub_port8;
static UINT8  sub_porta;
static UINT8  sub_portb;

static INT32  rtc_ce;
static INT32  rtc_curbit;
static UINT8  rtc_regs[7];

static UINT8 DrvJoy1[16];
static UINT8 DrvJoy2[16];
static UINT8 DrvJoy3[4];
static UINT8 DrvDips[1];
static UINT8 DrvReset;
static UINT16 DrvJvs[2];
static UINT8  DrvSys;
static INT16  DrvAnalog[4];

static ButtonToggle service;

// Inputs
#define S12_P1(name, info, bit) {name, BIT_DIGITAL, DrvJoy1 + bit, info}
#define S12_P2(name, info, bit) {name, BIT_DIGITAL, DrvJoy2 + bit, info}

#define S12_SYSTEM_INPUTS \
	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		}, \
	{"Service Mode",	BIT_DIGITAL,	DrvJoy3 + 2,	"diag"		}, \
	{"Service",			BIT_DIGITAL,	DrvJoy3 + 3,	"service"	}, \
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},

static struct BurnInputInfo Namcos12InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	S12_P1("P1 Start",		"p1 start",		7),
	S12_P1("P1 Up",			"p1 up",		5),
	S12_P1("P1 Down",		"p1 down",		4),
	S12_P1("P1 Left",		"p1 left",		3),
	S12_P1("P1 Right",		"p1 right",		2),
	S12_P1("P1 Button 1",	"p1 fire 1",	1),
	S12_P1("P1 Button 2",	"p1 fire 2",	0),
	S12_P1("P1 Button 3",	"p1 fire 3",	15),
	S12_P1("P1 Button 4",	"p1 fire 4",	14),
	S12_P1("P1 Button 5",	"p1 fire 5",	13),
	S12_P1("P1 Button 6",	"p1 fire 6",	12),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"	},
	S12_P2("P2 Start",		"p2 start",		7),
	S12_P2("P2 Up",			"p2 up",		5),
	S12_P2("P2 Down",		"p2 down",		4),
	S12_P2("P2 Left",		"p2 left",		3),
	S12_P2("P2 Right",		"p2 right",		2),
	S12_P2("P2 Button 1",	"p2 fire 1",	1),
	S12_P2("P2 Button 2",	"p2 fire 2",	0),
	S12_P2("P2 Button 3",	"p2 fire 3",	15),
	S12_P2("P2 Button 4",	"p2 fire 4",	14),
	S12_P2("P2 Button 5",	"p2 fire 5",	13),
	S12_P2("P2 Button 6",	"p2 fire 6",	12),

	S12_SYSTEM_INPUTS
};

STDINPUTINFO(Namcos12)

static struct BurnInputInfo Tekken3InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	S12_P1("P1 Start",		"p1 start",		7),
	S12_P1("P1 Up",			"p1 up",		5),
	S12_P1("P1 Down",		"p1 down",		4),
	S12_P1("P1 Left",		"p1 left",		3),
	S12_P1("P1 Right",		"p1 right",		2),
	S12_P1("P1 Left Punch",	"p1 fire 1",	1),
	S12_P1("P1 Right Punch","p1 fire 2",	0),
	S12_P1("P1 Left Kick",	"p1 fire 3",	14),
	S12_P1("P1 Right Kick",	"p1 fire 4",	13),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"	},
	S12_P2("P2 Start",		"p2 start",		7),
	S12_P2("P2 Up",			"p2 up",		5),
	S12_P2("P2 Down",		"p2 down",		4),
	S12_P2("P2 Left",		"p2 left",		3),
	S12_P2("P2 Right",		"p2 right",		2),
	S12_P2("P2 Left Punch",	"p2 fire 1",	1),
	S12_P2("P2 Right Punch","p2 fire 2",	0),
	S12_P2("P2 Left Kick",	"p2 fire 3",	14),
	S12_P2("P2 Right Kick",	"p2 fire 4",	13),

	S12_SYSTEM_INPUTS
};

STDINPUTINFO(Tekken3)

static struct BurnInputInfo MrdrillrInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	S12_P1("P1 Start",		"p1 start",		7),
	S12_P1("P1 Up",			"p1 up",		5),
	S12_P1("P1 Down",		"p1 down",		4),
	S12_P1("P1 Left",		"p1 left",		3),
	S12_P1("P1 Right",		"p1 right",		2),
	S12_P1("P1 Button 1",	"p1 fire 1",	1),

	S12_P2("P2 Start",		"p2 start",		7),
	S12_P2("P2 Up",			"p2 up",		5),
	S12_P2("P2 Down",		"p2 down",		4),
	S12_P2("P2 Left",		"p2 left",		3),
	S12_P2("P2 Right",		"p2 right",		2),
	S12_P2("P2 Button 1",	"p2 fire 1",	1),

	S12_SYSTEM_INPUTS
};

STDINPUTINFO(Mrdrillr)

// Paca Paca Passion: four coloured buttons wired to the joystick lines
static struct BurnInputInfo PacappInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	S12_P1("P1 Start",				"p1 start",		7),
	S12_P1("P1 Button 1 (Yellow)",	"p1 fire 1",	5),
	S12_P1("P1 Button 2 (Red)",		"p1 fire 2",	4),
	S12_P1("P1 Button 3 (Blue)",	"p1 fire 3",	3),
	S12_P1("P1 Button 4 (Green)",	"p1 fire 4",	2),

	S12_P2("P2 Start",				"p2 start",		7),
	S12_P2("P2 Button 1 (Yellow)",	"p2 fire 1",	5),
	S12_P2("P2 Button 2 (Red)",		"p2 fire 2",	4),
	S12_P2("P2 Button 3 (Blue)",	"p2 fire 3",	3),
	S12_P2("P2 Button 4 (Green)",	"p2 fire 4",	2),

	S12_SYSTEM_INPUTS
};

STDINPUTINFO(Pacapp)

static struct BurnInputInfo Pacapp2InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	S12_P1("P1 Start",				"p1 start",		7),
	S12_P1("P1 Button 1 (Yellow)",	"p1 fire 1",	5),
	S12_P1("P1 Button 2 (Red)",		"p1 fire 2",	4),
	S12_P1("P1 Button 3 (Blue)",	"p1 fire 3",	3),
	S12_P1("P1 Button 4 (Green)",	"p1 fire 4",	2),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"	},
	S12_P2("P2 Start",				"p2 start",		7),
	S12_P2("P2 Button 1 (Yellow)",	"p2 fire 1",	5),
	S12_P2("P2 Button 2 (Red)",		"p2 fire 2",	4),
	S12_P2("P2 Button 3 (Blue)",	"p2 fire 3",	3),
	S12_P2("P2 Button 4 (Green)",	"p2 fire 4",	2),

	S12_SYSTEM_INPUTS
};

STDINPUTINFO(Pacapp2)

static struct BurnInputInfo MdhorseInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	S12_P1("P1 Start",		"p1 start",		7),
	S12_P1("P1 Button 1",	"p1 fire 1",	5),
	S12_P1("P1 Button 2",	"p1 fire 2",	4),
	S12_P1("P1 Button 3",	"p1 fire 3",	3),
	S12_P1("P1 Button 4",	"p1 fire 4",	2),

	S12_P2("P2 Start",		"p2 start",		7),
	S12_P2("P2 Button 1",	"p2 fire 1",	5),
	S12_P2("P2 Button 2",	"p2 fire 2",	4),
	S12_P2("P2 Button 3",	"p2 fire 3",	3),
	S12_P2("P2 Button 4",	"p2 fire 4",	2),

	S12_SYSTEM_INPUTS
};

STDINPUTINFO(Mdhorse)

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}
static struct BurnInputInfo Ptblank2InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	S12_P1("P1 Start",		"p1 start",		7),
	S12_P1("P1 Trigger",	"p1 fire 1",	1),
	A("P1 Gun X",		BIT_ANALOG_REL,	&DrvAnalog[0],	"mouse x-axis"	),
	A("P1 Gun Y",		BIT_ANALOG_REL,	&DrvAnalog[1],	"mouse y-axis"	),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"	},
	S12_P2("P2 Start",		"p2 start",		7),
	S12_P2("P2 Trigger",	"p2 fire 1",	1),
	A("P2 Gun X",		BIT_ANALOG_REL,	&DrvAnalog[2],	"p2 x-axis"	),
	A("P2 Gun Y",		BIT_ANALOG_REL,	&DrvAnalog[3],	"p2 y-axis"	),

	S12_SYSTEM_INPUTS
};

STDINPUTINFO(Ptblank2)

static struct BurnInputInfo Golgo13InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	S12_P1("P1 Start",		"p1 start",		7),
	S12_P1("P1 Up Select",	"p1 up",		5),
	S12_P1("P1 Down Select","p1 down",		4),
	S12_P1("P1 Trigger",	"p1 fire 1",	0),
	S12_P1("P1 Sensor",		"p1 fire 2",	11),
	S12_P1("P1 Enter",		"p1 fire 3",	1),
	A("P1 Gun X",		BIT_ANALOG_REL,	&DrvAnalog[0],	"mouse x-axis"	),
	A("P1 Gun Y",		BIT_ANALOG_REL,	&DrvAnalog[1],	"mouse y-axis"	),

	S12_SYSTEM_INPUTS
};
#undef A

STDINPUTINFO(Golgo13)

static struct BurnDIPInfo Namcos12DIPList[] =
{
	DIP_OFFSET(0xff)		// set per input layout by S12_DIPCOMBO
	{0x00, 0xff, 0xff, 0xff, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x80, 0x80, "Off"				},
	{0x00, 0x01, 0x80, 0x00, "On"				},

	{0   , 0xfe, 0   ,    2, "Freeze"			},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

static struct BurnDIPInfo LbgrandeDIPList[] =
{
	DIP_OFFSET(0xff)
	{0x00, 0xff, 0xff, 0xff, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x80, 0x80, "Off"				},
	{0x00, 0x01, 0x80, 0x00, "On"				},
};

static struct BurnDIPInfo Golgo13DIPList[] =
{
	DIP_OFFSET(0xff)
	{0x00, 0xff, 0xff, 0xff, NULL				},

	{0   , 0xfe, 0   ,    2, "Freeze"			},
	{0x00, 0x01, 0x40, 0x40, "Off"				},
	{0x00, 0x01, 0x40, 0x00, "On"				},
};

// DIP info per input layout (DIP_OFFSET differs between layouts)
#define S12_DIPCOMBO(Dip, Inp) \
static INT32 Dip##_##Inp##DIPInfo(struct BurnDIPInfo* pdi, UINT32 i) \
{ \
	if (i >= sizeof(Dip##DIPList) / sizeof(Dip##DIPList[0])) return 1; \
	if (pdi) { \
		*pdi = Dip##DIPList[i]; \
		if (i == 0) pdi->nInput = sizeof(Inp##InputList) / sizeof(Inp##InputList[0]) - 1; \
	} \
	return 0; \
}

S12_DIPCOMBO(Namcos12, Namcos12)
S12_DIPCOMBO(Namcos12, Tekken3)
S12_DIPCOMBO(Namcos12, Mdhorse)
S12_DIPCOMBO(Namcos12, Pacapp)
S12_DIPCOMBO(Namcos12, Pacapp2)
S12_DIPCOMBO(Namcos12, Ptblank2)
S12_DIPCOMBO(Lbgrande, Namcos12)
S12_DIPCOMBO(Lbgrande, Mrdrillr)
S12_DIPCOMBO(Golgo13, Golgo13)

// Main CPU external bus
static void bank_update()
{
	UINT32 bank = bankoffset;
	if (nBankCount) bank %= nBankCount;

	PsxMapReadOnly(0x1fa00000, 0x1fbfffff, DrvBankROM + bank * 0x200000);

	if (game_flags & S12_TEKTAGT) {
		// protection registers sit on top of the banked area
		PsxMapReadOnly(0x1fb00000, 0x1fb00fff, NULL);
		PsxMapReadOnly(0x1fb80000, 0x1fb80fff, NULL);
	}
}

static void bankoffset_w(UINT16 data)
{
	if (game_flags & S12_ALTBANK) {
		if (data & 8)
			bankoffset = (data - 8) << 2;
		else
			bankoffset = (bankoffset & ~7) | (data & 7);
	} else {
		bankoffset = data;
	}

	bank_update();
}

static void namcos12_rom_read(UINT32 *psxram, UINT32 address, INT32 size)
{
	UINT32 offset = has_tektagt_dma ? tektagdmaoffset : dmaoffset;
	INT32 is_mainrom = (offset & 0x80000000) || PsxGetExpBase() == 0x1f300000;

	UINT16 *source;
	UINT32 region_len;

	if (is_mainrom) {
		source = (UINT16 *)DrvMainROM;
		region_len = 0x400000;
		offset &= 0xffffff;
	} else {
		source = (UINT16 *)DrvBankROM;
		region_len = nBankROMLen;
		offset &= 0x7fffffff;
		if (!has_tektagt_dma && (game_flags & S12_ALTBANK))
			offset += bankoffset * 0x200000;
	}

	has_tektagt_dma = 0;

	address /= 4;
	offset /= 2;

	INT32 romleft = ((INT32)(region_len / 2) - (INT32)offset) / 2;
	if (size > romleft) size = romleft;

	INT32 ramleft = (INT32)(PsxGetRamSize() / 4) - (INT32)address;
	if (size > ramleft) size = ramleft;

	while (size > 0) {
		psxram[address] = BURN_ENDIAN_SWAP_INT16(source[offset]) | (BURN_ENDIAN_SWAP_INT16(source[offset + 1]) << 16);
		address++;
		offset += 2;
		size--;
	}
}

// shared RAM is kept in H8 (big endian) byte order
static inline UINT16 share_read16(UINT32 a)
{
	a &= 0x3ffe;
	return (DrvShareRAM[a] << 8) | DrvShareRAM[a + 1];
}

static inline void share_write16(UINT32 a, UINT16 d)
{
	a &= 0x3ffe;
	DrvShareRAM[a] = d >> 8;
	DrvShareRAM[a + 1] = d & 0xff;
}

static UINT16 gun_read(INT32 n)
{
	// port ranges: X 0xdc-0x387 / Y 0x28-0x11b (ptblank2), ghoul panic is similar
	INT32 x = BurnGunReturnX(n >> 1);
	INT32 y = BurnGunReturnY(n >> 1);
	if (n & 1) return 0x28 + (y * (0x11b - 0x28)) / 255;
	return 0xdc + (x * (0x387 - 0xdc)) / 255;
}

static UINT16 main_read16(UINT32 a)
{
	if (a >= 0x1f080000 && a <= 0x1f083fff) return share_read16(a);

	if (a >= 0x1f140000 && a <= 0x1f140fff) return DrvEEPROM[(a & 0xfff) >> 1];

	if (game_flags & S12_TEKTAGT) {
		if ((a & ~3) == 0x1f700000) { has_tektagt_dma = 1; return 0; }
		if ((a & ~3) == 0x1fb00000) return (a & 2) ? 0 : 0x8000;
		if ((a & ~3) == 0x1fb80000) {
			INT32 offs = (a >> 1) & 1;
			if (ttt_cnt == 2) {
				if (ttt_val[0] == 0x806d2c24 && ttt_val[1] == 0xd5545715) { if (offs == 0) return 0x36e2; }
				else if (ttt_val[0] == 0x804c2c84 && ttt_val[1] == 0xd5545615) { if (offs == 0) return 0x2651; }
				else if (ttt_val[0] == 0x2aaba8e6 && ttt_val[1] == 0x00820040) { if (offs == 1) return 0x4186; }
				else if (ttt_val[0] == 0x2aaba592 && ttt_val[1] == 0x01780544) { if (offs == 1) return 0x3c7d; }
				else if (((ttt_val[1] >> 16) & 0xff) == 0xa9) return 0x552e;
			}
			return 0;
		}
	}

	if ((game_flags & S12_SYS11GUN) && a >= 0x1f780000 && a <= 0x1f78000f) {
		INT32 offs = (a >> 1) & 7;
		UINT16 data = gun_read(offs >> 1);
		if ((data & 3) == 3) data++;
		return data;
	}

	if (a >= 0x1fa00000 && a <= 0x1fbfffff) {
		UINT32 bank = bankoffset;
		if (nBankCount) bank %= nBankCount;
		UINT32 o = bank * 0x200000 + (a & 0x1ffffe);
		return BURN_ENDIAN_SWAP_INT16(*(UINT16 *)(DrvBankROM + o));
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
	if ((a & ~1) == 0x1f000000) { bankoffset_w(d); return; }

	if (a >= 0x1f080000 && a <= 0x1f083fff) { share_write16(a, d); return; }

	if (a >= 0x1f140000 && a <= 0x1f140fff) {
		if (!(a & 1)) DrvEEPROM[(a & 0xfff) >> 1] = d & 0xff;
		return;
	}

	if (game_flags & S12_TEKTAGT) {
		if ((a & ~3) == 0x1fb00000) {
			if (!(a & 2)) {
				tektagdmaoffset = d;
				if (ttt_cnt != 2) ttt_val[ttt_cnt] = d;
			} else {
				tektagdmaoffset |= (UINT32)d << 16;
				if (ttt_cnt != 2) ttt_val[ttt_cnt++] |= (UINT32)d << 16;
			}
			return;
		}
		if ((a & ~3) == 0x1fb80000) {
			if (!(a & 2)) ttt_cnt = 0;
			return;
		}
	}

	if (a >= 0x1f700000 && a <= 0x1f70ffff) {
		dmaoffset = (a & 0xffff) | ((UINT32)d << 16);
		return;
	}

	// 0x1f008000, 0x1f010000, 0x1f018000, 0x1f1bff08, 0x1f788000 (gun outputs): ignored
}

static void main_write32(UINT32 a, UINT32 d)
{
	main_write16(a, d & 0xffff);
	if ((a & ~3) != 0x1f000000) main_write16(a + 2, d >> 16);
}

static void main_write8(UINT32 a, UINT8 d)
{
	if (a >= 0x1f080000 && a <= 0x1f083fff) {
		DrvShareRAM[(a & 0x3fff) ^ 1] = d;
		return;
	}
	if (a >= 0x1f140000 && a <= 0x1f140fff) {
		if (!(a & 1)) DrvEEPROM[(a & 0xfff) >> 1] = d;
		return;
	}
	main_write16(a & ~1, (a & 1) ? (d << 8) : d);
}

// Sound / IO CPU
static UINT8 in_r(INT32 offset)
{
	UINT16 p1 = DrvJvs[0], p2 = DrvJvs[1];

	#define BIT(x, n) (((x) >> (n)) & 1)
	switch (offset & 3)
	{
		case 0:
			return ~((BIT(p2, 7) << 7) | (BIT(p2, 15) << 6) | (BIT(p2, 0) << 5) | (BIT(p2, 1) << 4) |
					 (BIT(p2, 5) << 3) | (BIT(p2, 4) << 2) | (BIT(p2, 3) << 1) | (BIT(p2, 2) << 0));
		case 1:
			return ~((BIT(p1, 7) << 7) | (BIT(p1, 15) << 6) | (BIT(p1, 0) << 5) | (BIT(p1, 1) << 4) |
					 (BIT(p1, 5) << 3) | (BIT(p1, 4) << 2) | (BIT(p1, 3) << 1) | (BIT(p1, 2) << 0));
		case 2:
			return ~((BIT(p1, 6) << 7) | (BIT(DrvSys, 7) << 6) |
					 (BIT(DrvSys, 0) << 5) | (BIT(DrvSys, 1) << 4) |
					 (BIT(p1, 11) << 3) | (BIT(p2, 11) << 2) |
					 (BIT(p1, 10) << 1) | (BIT(p2, 10) << 0));
		case 3:
			return ~((BIT(p2, 12) << 7) | (BIT(p2, 13) << 6) | (BIT(p2, 14) << 5) |
					 (BIT(p1, 12) << 3) | (BIT(p1, 13) << 2) | (BIT(p1, 14) << 1));
	}
	#undef BIT

	return 0xff;
}

static UINT8 sub_read8(UINT32 a)
{
	if (a >= 0x280000 && a <= 0x287fff) {
		UINT16 w = c352_read((a & 0x7fff) >> 1);
		return (a & 1) ? (w & 0xff) : (w >> 8);
	}
	if (a >= 0x300000 && a <= 0x300003) return in_r(a & 3);
	return 0xff;
}

static UINT16 sub_read16(UINT32 a)
{
	if (a >= 0x280000 && a <= 0x287fff) return c352_read((a & 0x7fff) >> 1);
	if (a >= 0x300000 && a <= 0x300003) return (in_r(a & 2) << 8) | in_r((a & 2) | 1);
	return 0xffff;
}

static void sub_write16(UINT32 a, UINT16 d)
{
	if (a >= 0x280000 && a <= 0x287fff) { c352_write((a & 0x7fff) >> 1, d); return; }
	// 0x300010 / 0x300030: wait state generators
}

static void sub_write8(UINT32 a, UINT8 d)
{
	if (a >= 0x280000 && a <= 0x287fff) {
		UINT16 w = c352_read((a & 0x7fff) >> 1);
		if (a & 1) w = (w & 0xff00) | d;
		else w = (w & 0x00ff) | (d << 8);
		c352_write((a & 0x7fff) >> 1, w);
	}
}

// Epson RTC-4543 (serial, read only here)

static UINT8 to_bcd(INT32 v) { return ((v / 10) << 4) | (v % 10); }

static void rtc_load()
{
	tm tmLocal;
	BurnGetLocalTime(&tmLocal);

	static const INT32 weekday[7] = { 7, 1, 2, 3, 4, 5, 6 };
	rtc_regs[0] = to_bcd(tmLocal.tm_sec);
	rtc_regs[1] = to_bcd(tmLocal.tm_min);
	rtc_regs[2] = to_bcd(tmLocal.tm_hour);
	rtc_regs[3] = to_bcd(weekday[tmLocal.tm_wday]);
	rtc_regs[4] = to_bcd(tmLocal.tm_mday);
	rtc_regs[5] = to_bcd(tmLocal.tm_mon + 1);
	rtc_regs[6] = to_bcd(tmLocal.tm_year % 100);
}

static void rtc_update_ce()
{
	INT32 ce = ((sub_portb >> 5) & 1) && (sub_porta & 1);
	if (ce && !rtc_ce) {
		rtc_load();
		rtc_curbit = 0;
	}
	rtc_ce = ce;
}

static INT32 rtc_next_bit()
{
	if (rtc_curbit >= 56) return (rtc_regs[6] >> 7) & 1; // output holds at the end

	INT32 bit = (rtc_regs[rtc_curbit / 8] >> (rtc_curbit & 7)) & 1;
	rtc_curbit++;
	if (rtc_curbit == 28) rtc_curbit += 4; // day-of-week only has 4 bits
	return bit;
}

static INT32 sub_sci_rx(INT32 ch)
{
	if (ch != 1) return -1;		// SCI0 is the JVS port: nothing attached
	if (!rtc_ce) return 0xff;

	UINT8 d = 0;
	for (INT32 i = 0; i < 8; i++) d |= rtc_next_bit() << i;
	return d;
}

static UINT8 sub_read_port(INT32 port)
{
	switch (port) {
		case H8_PORT_6: return 0xff;			// no JVS: sense != initialised
		case H8_PORT_7: return DrvDips[0];
		case H8_PORT_8: return 0xef;			// no JVS: sense == none
		case H8_PORT_A: return 0xff;
		case H8_PORT_B: return sub_portb | 0x7f;
	}
	return 0xff;
}

static void sub_write_port(INT32 port, UINT8 data)
{
	switch (port) {
		case H8_PORT_8: sub_port8 = data; break;
		case H8_PORT_A:
			sub_porta = data;
			rtc_update_ce();
		break;
		case H8_PORT_B:
			sub_portb = (sub_portb & 0x80) | (data & 0x7f);
			rtc_update_ce();
		break;
	}
}

static UINT16 sub_adc_read(INT32 ch)
{
	if (game_flags & S12_ADCGUN) {
		if (ch == 1) {
			INT32 x = (BurnGunReturnX(0) * 0x1ff) / 255;
			return ((x * 0x240) / 0x1ff) + 0x7a;
		}
		if (ch == 2) {
			INT32 y = 0x1ff - (BurnGunReturnY(0) * 0x1ff) / 255;
			return ((y * 0x1bf) / 0x1ff) + 0x1f;
		}
	}
	return 0;
}

static void sub_vblank(INT32 state)
{
	H8SetIRQLine(H8_IRQ1, state);
	if (state) H8AdcTrigger();
	sub_portb = (state ? 0x80 : 0) | (sub_portb & 0x7f);
}

static INT32 DrvDoReset()
{
	memset(AllRam, 0, RamEnd - AllRam);

	PsxReset();

	if (game_flags & S12_BOOTHACK) {
		memcpy(PsxGetRam() + 0x10000, DrvMainROM + 0x20280, 12);
	}

	H8Reset();
	c352_reset();

	dmaoffset = 0;
	bankoffset = 0;
	tektagdmaoffset = 0;
	has_tektagt_dma = 0;
	ttt_cnt = 0;
	ttt_val[0] = ttt_val[1] = 0;
	sub_port8 = 0;
	sub_porta = 0;
	sub_portb = 0x50;
	rtc_ce = 0;
	rtc_curbit = 0;
	rtc_load();

	bank_update();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvMainROM		= Next; Next += 0x0400000;
	DrvBankROM		= Next; Next += nBankROMLen;
	DrvSubROM		= Next; Next += 0x0080000;
	DrvSndROM		= Next; Next += 0x1000000;

	DrvPalette		= (UINT32*)Next; Next += 96 * sizeof(UINT32);

	DrvEEPROM		= Next; Next += 0x0000800;

	AllRam			= Next;

	DrvShareRAM		= Next; Next += 0x0010000;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static UINT32 bank_rom_length(const S12RomLoad *load)
{
	UINT32 len = 0;
	for (INT32 i = 0; load[i].nRom >= 0; i++) {
		if (load[i].nRegion != S12_BANKROM) continue;
		UINT32 end = 0;
		switch (load[i].nMode) {
			case S12_LOAD16_BYTE: end = (load[i].nOffset & ~1) + load[i].nSize * 2; break;
			case S12_LOAD32_WORD: end = (load[i].nOffset & ~3) + load[i].nSize * 2; break;
			case S12_LOAD32_BYTE: end = (load[i].nOffset & ~3) + load[i].nSize * 4; break;
			default: end = load[i].nOffset + load[i].nSize; break;
		}
		if (end > len) len = end;
	}
	return (len + 0x1fffff) & ~0x1fffff;
}

static INT32 S12LoadRoms(const S12RomLoad *load)
{
	for (INT32 i = 0; load[i].nRom >= 0; i++)
	{
		UINT8 *base = NULL;
		switch (load[i].nRegion) {
			case S12_MAINROM: base = DrvMainROM; break;
			case S12_BANKROM: base = DrvBankROM; break;
			case S12_SUBROM:  base = DrvSubROM; break;
			case S12_WAVEROM: base = DrvSndROM; break;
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
			case S12_LOAD:				ret = BurnLoadRom(dst, load[i].nRom, 1); break;
			case S12_LOAD16_BYTE:		ret = BurnLoadRom(dst, load[i].nRom, 2); break;
			case S12_LOAD16_WORD_SWAP:	ret = BurnLoadRomExt(dst, load[i].nRom, 1, LD_BYTESWAP); break;
			case S12_LOAD32_WORD:		ret = BurnLoadRomExt(dst, load[i].nRom, 4, LD_GROUP(2)); break;
			case S12_LOAD32_BYTE:		ret = BurnLoadRom(dst, load[i].nRom, 4); break;
		}
		if (ret) return 1;
	}

	return 0;
}

static INT32 S12Init(const S12RomLoad *load, INT32 flags)
{
	game_flags = flags;

	nBankROMLen = bank_rom_length(load);
	nBankCount = nBankROMLen / 0x200000;

	BurnAllocMemIndex();

	if (S12LoadRoms(load)) return 1;

	if (game_flags & S12_PTBLANK2_PATCH) {
		// HACK: skip the wait for the DMA5 ROM transfer to finish
		*((UINT32 *)(DrvMainROM + 0x331c4)) = 0;
	}

	PsxInit(0x400000, DrvMainROM, 0x400000, 25000000, PSX_GPU_TYPE2, 1024);
	PsxSetReadHandlers(main_read8, main_read16, main_read32);
	PsxSetWriteHandlers(main_write8, main_write16, main_write32);
	PsxSetDmaReadCallback(5, namcos12_rom_read);

	H8Init(0);
	H8MapMemory(DrvSubROM,		0x000000, 0x07ffff, H8_ROM);
	H8MapMemory(DrvShareRAM,	0x080000, 0x08ffff, H8_RAM);
	H8SetReadByteHandler(sub_read8);
	H8SetReadWordHandler(sub_read16);
	H8SetWriteByteHandler(sub_write8);
	H8SetWriteWordHandler(sub_write16);
	H8SetReadPortHandler(sub_read_port);
	H8SetWritePortHandler(sub_write_port);
	H8SetAdcReadHandler(sub_adc_read);
	H8SetSciRxHandler(sub_sci_rx);

	c352_init(25401600, 288, DrvSndROM, 0x1000000, 0);
	c352_set_sync(H8TotalCycles, 16934400);

	GenericTilesInit();

	BurnSetRefreshRate(59.94);

	if (game_flags & (S12_SYS11GUN | S12_ADCGUN)) {
		BurnGunInit((game_flags & S12_ADCGUN) ? 1 : 2, true);
	}

	memset(DrvEEPROM, 0xff, 0x800);

	DrvDoReset();

	return 0;
}

static INT32 S12Exit()
{
	GenericTilesExit();

	PsxExit();
	H8Exit();
	c352_exit();

	if (game_flags & (S12_SYS11GUN | S12_ADCGUN)) BurnGunExit();

	BurnFreeMemIndex();

	return 0;
}

// per channel colour table for PsxGpuDrawDirect(): entry n of each 32 is the
// output colour for that 5 bit level of red / green / blue on its own
static void DrvPaletteInit()
{
	for (INT32 i = 0; i < 32; i++) {
		INT32 c = (i << 3) | (i >> 2);
		DrvPalette[i +  0] = BurnHighCol(c, 0, 0, 0);
		DrvPalette[i + 32] = BurnHighCol(0, c, 0, 0);
		DrvPalette[i + 64] = BurnHighCol(0, 0, c, 0);
	}
}

static INT32 S12Draw()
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
		if (game_flags & (S12_SYS11GUN | S12_ADCGUN)) BurnGunResolutionChanged();
		return 1;
	}

	PsxGpuDrawDirect(pBurnDraw, nBurnPitch, nBurnBpp, nScreenWidth, nScreenHeight, DrvPalette);

	if (game_flags & (S12_SYS11GUN | S12_ADCGUN)) BurnGunDrawTargets();

	return 0;
}

static INT32 S12Frame()
{
	if (DrvReset) {
		DrvDoReset();
	}

	PsxNewFrame();
	H8NewFrame();

	{
		if (game_flags & S12_ADCGUN) service.Toggle(DrvJoy3[2]); // Golgo 13 uses a latching test switch

		DrvJvs[0] = DrvJvs[1] = 0;
		for (INT32 i = 0; i < 16; i++) {
			DrvJvs[0] |= (DrvJoy1[i] & 1) << i;
			DrvJvs[1] |= (DrvJoy2[i] & 1) << i;
		}

		// the cabinet service button is wired as P1 "service" on the JVS map
		if (DrvJoy3[3]) DrvJvs[0] |= 1 << 6;

		DrvSys = (DrvJoy3[0] ? 0x01 : 0) | (DrvJoy3[1] ? 0x02 : 0) | (DrvJoy3[2] ? 0x80 : 0);

		if (game_flags & S12_SYS11GUN) {
			BurnGunMakeInputs(0, DrvAnalog[0], DrvAnalog[1]);
			BurnGunMakeInputs(1, DrvAnalog[2], DrvAnalog[3]);
		}
		if (game_flags & S12_ADCGUN) {
			BurnGunMakeInputs(0, DrvAnalog[0], DrvAnalog[1]);
		}
	}

	const double fps = 59.94;
	INT32 nInterleave = 263;
	INT32 nCyclesTotal[2] = { (INT32)(25000000 / fps), (INT32)(16934400 / fps) };
	INT32 nCyclesDone[2] = { 0, 0 };
	INT32 vblank_line = 224;

	PsxSetFrameTiming(nCyclesTotal[0], nInterleave);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		if (i == vblank_line) {
			if (pBurnDraw) S12Draw();
			PsxVblank();
			sub_vblank(1);
		}

		CPU_RUN(0, Psx);
		CPU_RUN_SYNCINT(1, H8);
	}

	sub_vblank(0);

	if (pBurnSoundOut) {
		c352_update(pBurnSoundOut, nBurnSoundLen);
	}

	return 0;
}

static INT32 S12Scan(INT32 nAction, INT32 *pnMin)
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
		H8Scan(nAction);
		c352_scan(nAction, pnMin);

		SCAN_VAR(dmaoffset);
		SCAN_VAR(bankoffset);
		SCAN_VAR(tektagdmaoffset);
		SCAN_VAR(has_tektagt_dma);
		SCAN_VAR(ttt_cnt);
		SCAN_VAR(ttt_val);
		SCAN_VAR(sub_port8);
		SCAN_VAR(sub_porta);
		SCAN_VAR(sub_portb);
		SCAN_VAR(rtc_ce);
		SCAN_VAR(rtc_curbit);
		SCAN_VAR(rtc_regs);

		service.Scan();
		if (game_flags & (S12_SYS11GUN | S12_ADCGUN)) BurnGunScan();
	}

	if (nAction & ACB_WRITE) {
		bank_update();
	}

	return 0;
}

// Tekken 3 (World, TET2/VER.E1)

static struct BurnRomInfo tekken3RomDesc[] = {
	{ "tet2vere1.2e",            0x0200000, 0x7ded5461, BRF_PRG | BRF_ESS }, //  0
	{ "tet2vere1.2j",            0x0200000, 0x25c96e1e, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1fl3l.12",             0x0200000, 0x45513073, BRF_PRG | BRF_ESS }, //  8
	{ "tet1fl3u.13",             0x0200000, 0x1917d993, BRF_PRG | BRF_ESS }, //  9
	{ "tet1vere.11s",            0x0080000, 0xc92b98d1, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3)
STD_ROM_FN(tekken3)

static const S12RomLoad tekken3Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3Init()
{
	return S12Init(tekken3Load, 0);
}

struct BurnDriver BurnDrvTekken3 = {
	"tekken3", NULL, NULL, NULL, "1997",
	"Tekken 3 (World, TET2/VER.E1)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3RomInfo, tekken3RomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken 3 (World, TET2/VER.A)

static struct BurnRomInfo tekken3aRomDesc[] = {
	{ "tet2vera.2e",             0x0200000, 0x7270f157, BRF_PRG | BRF_ESS }, //  0
	{ "tet2vera.2j",             0x0200000, 0x94ceb446, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1verafl3l.12",         0x0200000, 0x64fa1f83, BRF_PRG | BRF_ESS }, //  8
	{ "tet1verafl3u.13",         0x0200000, 0x32a2516b, BRF_PRG | BRF_ESS }, //  9
	{ "tet1vera.11s",            0x0080000, 0xa74dfe7f, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3a)
STD_ROM_FN(tekken3a)

static const S12RomLoad tekken3aLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3aInit()
{
	return S12Init(tekken3aLoad, 0);
}

struct BurnDriver BurnDrvTekken3a = {
	"tekken3a", "tekken3", NULL, NULL, "1997",
	"Tekken 3 (World, TET2/VER.A)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3aRomInfo, tekken3aRomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3aInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken 3 (World, TET2/VER.B)

static struct BurnRomInfo tekken3bRomDesc[] = {
	{ "tet2verb.2e",             0x0200000, 0xa6cbc434, BRF_PRG | BRF_ESS }, //  0
	{ "tet2verb.2j",             0x0200000, 0xc8f95ec5, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1fl3l.12",             0x0200000, 0x45513073, BRF_PRG | BRF_ESS }, //  8
	{ "tet1fl3u.13",             0x0200000, 0x1917d993, BRF_PRG | BRF_ESS }, //  9
	{ "tet1verb.11s",            0x0080000, 0xb13d88a9, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3b)
STD_ROM_FN(tekken3b)

static const S12RomLoad tekken3bLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3bInit()
{
	return S12Init(tekken3bLoad, 0);
}

struct BurnDriver BurnDrvTekken3b = {
	"tekken3b", "tekken3", NULL, NULL, "1997",
	"Tekken 3 (World, TET2/VER.B)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3bRomInfo, tekken3bRomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3bInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken 3 (World, TET2/VER.C)

static struct BurnRomInfo tekken3cRomDesc[] = {
	{ "tet2verc.2e",             0x0200000, 0x4483d76e, BRF_PRG | BRF_ESS }, //  0
	{ "tet2verc.2j",             0x0200000, 0x3b4fee42, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1fl3l.12",             0x0200000, 0x45513073, BRF_PRG | BRF_ESS }, //  8
	{ "tet1fl3u.13",             0x0200000, 0x1917d993, BRF_PRG | BRF_ESS }, //  9
	{ "tet1verb.11s",            0x0080000, 0xb13d88a9, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3c)
STD_ROM_FN(tekken3c)

static const S12RomLoad tekken3cLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3cInit()
{
	return S12Init(tekken3cLoad, 0);
}

struct BurnDriver BurnDrvTekken3c = {
	"tekken3c", "tekken3", NULL, NULL, "1997",
	"Tekken 3 (World, TET2/VER.C)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3cRomInfo, tekken3cRomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3cInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken 3 (World, TET2/VER.D)

static struct BurnRomInfo tekken3dRomDesc[] = {
	{ "tet2verd.2e",             0x0200000, 0xff269bcd, BRF_PRG | BRF_ESS }, //  0
	{ "tet2verd.2j",             0x0200000, 0x46f9205c, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1fl3l.12",             0x0200000, 0x45513073, BRF_PRG | BRF_ESS }, //  8
	{ "tet1fl3u.13",             0x0200000, 0x1917d993, BRF_PRG | BRF_ESS }, //  9
	{ "tet1verb.11s",            0x0080000, 0xb13d88a9, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3d)
STD_ROM_FN(tekken3d)

static const S12RomLoad tekken3dLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3dInit()
{
	return S12Init(tekken3dLoad, 0);
}

struct BurnDriver BurnDrvTekken3d = {
	"tekken3d", "tekken3", NULL, NULL, "1997",
	"Tekken 3 (World, TET2/VER.D)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3dRomInfo, tekken3dRomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3dInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken 3 (US, TET3/VER.A)

static struct BurnRomInfo tekken3uaRomDesc[] = {
	{ "tet3vera.2e",             0x0200000, 0x2fb6fac2, BRF_PRG | BRF_ESS }, //  0
	{ "tet3vera.2j",             0x0200000, 0x968af792, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1verafl3l.12",         0x0200000, 0x64fa1f83, BRF_PRG | BRF_ESS }, //  8
	{ "tet1verafl3u.13",         0x0200000, 0x32a2516b, BRF_PRG | BRF_ESS }, //  9
	{ "tet1vera.11s",            0x0080000, 0xa74dfe7f, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3ua)
STD_ROM_FN(tekken3ua)

static const S12RomLoad tekken3uaLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3uaInit()
{
	return S12Init(tekken3uaLoad, 0);
}

struct BurnDriver BurnDrvTekken3ua = {
	"tekken3ua", "tekken3", NULL, NULL, "1997",
	"Tekken 3 (US, TET3/VER.A)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3uaRomInfo, tekken3uaRomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3uaInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken 3 (US, TET3/VER.D)

static struct BurnRomInfo tekken3udRomDesc[] = {
	{ "tet3verd.2e",             0x0200000, 0x9056a8d1, BRF_PRG | BRF_ESS }, //  0
	{ "tet3verd.2j",             0x0200000, 0x60ae06f4, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1fl3l.12",             0x0200000, 0x45513073, BRF_PRG | BRF_ESS }, //  8
	{ "tet1fl3u.13",             0x0200000, 0x1917d993, BRF_PRG | BRF_ESS }, //  9
	{ "tet1verb.11s",            0x0080000, 0xb13d88a9, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3ud)
STD_ROM_FN(tekken3ud)

static const S12RomLoad tekken3udLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3udInit()
{
	return S12Init(tekken3udLoad, 0);
}

struct BurnDriver BurnDrvTekken3ud = {
	"tekken3ud", "tekken3", NULL, NULL, "1997",
	"Tekken 3 (US, TET3/VER.D)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3udRomInfo, tekken3udRomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3udInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken 3 (Japan, TET1/VER.A)

static struct BurnRomInfo tekken3jaRomDesc[] = {
	{ "tet1vera.2e",             0x0200000, 0x98fe53b4, BRF_PRG | BRF_ESS }, //  0
	{ "tet1vera.2j",             0x0200000, 0x4dc6bb4a, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1verafl3l.12",         0x0200000, 0x64fa1f83, BRF_PRG | BRF_ESS }, //  8
	{ "tet1verafl3u.13",         0x0200000, 0x32a2516b, BRF_PRG | BRF_ESS }, //  9
	{ "tet1vera.11s",            0x0080000, 0xa74dfe7f, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3ja)
STD_ROM_FN(tekken3ja)

static const S12RomLoad tekken3jaLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3jaInit()
{
	return S12Init(tekken3jaLoad, 0);
}

struct BurnDriver BurnDrvTekken3ja = {
	"tekken3ja", "tekken3", NULL, NULL, "1997",
	"Tekken 3 (Japan, TET1/VER.A)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3jaRomInfo, tekken3jaRomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3jaInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken 3 (Japan, TET1/VER.D)

static struct BurnRomInfo tekken3jdRomDesc[] = {
	{ "tet1verd.2e",             0x0200000, 0x8a2e5ed5, BRF_PRG | BRF_ESS }, //  0
	{ "tet1verd.2j",             0x0200000, 0xfd2128f7, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1fl3l.12",             0x0200000, 0x45513073, BRF_PRG | BRF_ESS }, //  8
	{ "tet1fl3u.13",             0x0200000, 0x1917d993, BRF_PRG | BRF_ESS }, //  9
	{ "tet1verb.11s",            0x0080000, 0xb13d88a9, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3jd)
STD_ROM_FN(tekken3jd)

static const S12RomLoad tekken3jdLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3jdInit()
{
	return S12Init(tekken3jdLoad, 0);
}

struct BurnDriver BurnDrvTekken3jd = {
	"tekken3jd", "tekken3", NULL, NULL, "1997",
	"Tekken 3 (Japan, TET1/VER.D)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3jdRomInfo, tekken3jdRomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3jdInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken 3 (Japan, TET1/VER.E1)

static struct BurnRomInfo tekken3je1RomDesc[] = {
	{ "tet1vere1.2e",            0x0200000, 0x8b01113b, BRF_PRG | BRF_ESS }, //  0
	{ "tet1vere1.2j",            0x0200000, 0xdf4c96fb, BRF_PRG | BRF_ESS }, //  1
	{ "tet1rom0l.6",             0x0400000, 0x2886bb32, BRF_PRG | BRF_ESS }, //  2
	{ "tet1rom0u.9",             0x0400000, 0xc5705b92, BRF_PRG | BRF_ESS }, //  3
	{ "tet1rom1l.7",             0x0400000, 0x0397d283, BRF_PRG | BRF_ESS }, //  4
	{ "tet1rom1u.10",            0x0400000, 0x502ba5cd, BRF_PRG | BRF_ESS }, //  5
	{ "tet1rom2l.8",             0x0400000, 0xe03b1c24, BRF_PRG | BRF_ESS }, //  6
	{ "tet1rom2u.11",            0x0400000, 0x75eb2ab3, BRF_PRG | BRF_ESS }, //  7
	{ "tet1fl3l.12",             0x0200000, 0x45513073, BRF_PRG | BRF_ESS }, //  8
	{ "tet1fl3u.13",             0x0200000, 0x1917d993, BRF_PRG | BRF_ESS }, //  9
	{ "tet1vere.11s",            0x0080000, 0xc92b98d1, BRF_PRG | BRF_ESS }, // 10
	{ "tet1wave0.5",             0x0400000, 0x77ba7975, BRF_SND }, // 11
	{ "tet1wave1.4",             0x0400000, 0xffeba79f, BRF_SND }, // 12
};

STD_ROM_PICK(tekken3je1)
STD_ROM_FN(tekken3je1)

static const S12RomLoad tekken3je1Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  12, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tekken3je1Init()
{
	return S12Init(tekken3je1Load, 0);
}

struct BurnDriver BurnDrvTekken3je1 = {
	"tekken3je1", "tekken3", NULL, NULL, "1997",
	"Tekken 3 (Japan, TET1/VER.E1)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tekken3je1RomInfo, tekken3je1RomName, NULL, NULL, NULL, NULL, Tekken3InputInfo, Namcos12_Tekken3DIPInfo,
	tekken3je1Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Libero Grande (World, LG2/VER.A)

static struct BurnRomInfo lbgrandeRomDesc[] = {
	{ "lg2vera.2l",              0x0200000, 0x5ed6b152, BRF_PRG | BRF_ESS }, //  0
	{ "lg2vera.2p",              0x0200000, 0x97c57149, BRF_PRG | BRF_ESS }, //  1
	{ "lg1rom0l.6",              0x0400000, 0xc5df7f27, BRF_PRG | BRF_ESS }, //  2
	{ "lg1rom0u.9",              0x0400000, 0x74607817, BRF_PRG | BRF_ESS }, //  3
	{ "lg1fl3l.12",              0x0200000, 0xc9947d3e, BRF_PRG | BRF_ESS }, //  4
	{ "lg1fl3u.13",              0x0200000, 0xf3d69f45, BRF_PRG | BRF_ESS }, //  5
	{ "lg1vera.11s",             0x0080000, 0xde717a09, BRF_PRG | BRF_ESS }, //  6
	{ "lg1wave0.5",              0x0400000, 0x4647fada, BRF_SND }, //  7
};

STD_ROM_PICK(lbgrande)
STD_ROM_FN(lbgrande)

static const S12RomLoad lbgrandeLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   5, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   7, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 lbgrandeInit()
{
	return S12Init(lbgrandeLoad, 0);
}

struct BurnDriver BurnDrvLbgrande = {
	"lbgrande", NULL, NULL, NULL, "1997",
	"Libero Grande (World, LG2/VER.A)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSFOOTBALL, 0,
	NULL, lbgrandeRomInfo, lbgrandeRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Lbgrande_Namcos12DIPInfo,
	lbgrandeInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Shin Nihon Pro Wrestling Toukon Retsuden 3 Arcade Edition (Japan, TR1/VER.A)

static struct BurnRomInfo toukon3RomDesc[] = {
	{ "tr1vera.2e",              0x0200000, 0x126ebb73, BRF_PRG | BRF_ESS }, //  0
	{ "tr1vera.2j",              0x0200000, 0x2edb3ad2, BRF_PRG | BRF_ESS }, //  1
	{ "tr1rom0l.6",              0x0400000, 0x42946d26, BRF_PRG | BRF_ESS }, //  2
	{ "tr1rom0u.9",              0x0400000, 0xe3cd0be0, BRF_PRG | BRF_ESS }, //  3
	{ "tr1vera.11s",             0x0080000, 0xf9ecbd19, BRF_PRG | BRF_ESS }, //  4
	{ "tr1wave0.5",              0x0400000, 0x07d10e55, BRF_SND }, //  5
	{ "tr1wave1.4",              0x0400000, 0x34539cdd, BRF_SND }, //  6
};

STD_ROM_PICK(toukon3)
STD_ROM_FN(toukon3)

static const S12RomLoad toukon3Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   5, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{   6, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 toukon3Init()
{
	return S12Init(toukon3Load, 0);
}

struct BurnDriver BurnDrvToukon3 = {
	"toukon3", NULL, NULL, NULL, "1997",
	"Shin Nihon Pro Wrestling Toukon Retsuden 3 Arcade Edition (Japan, TR1/VER.A)\0", NULL, "Namco / Tomy", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, toukon3RomInfo, toukon3RomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Lbgrande_Namcos12DIPInfo,
	toukon3Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Soul Calibur (World, SOC12/VER.A2)

static struct BurnRomInfo soulclbrRomDesc[] = {
	{ "soc12vera.2l",            0x0200000, 0xceadcc9a, BRF_PRG | BRF_ESS }, //  0
	{ "soc12vera.2p",            0x0200000, 0x65a74cf0, BRF_PRG | BRF_ESS }, //  1
	{ "soc1rom0.7",              0x0800000, 0xcdc47b55, BRF_PRG | BRF_ESS }, //  2
	{ "soc1rom1.8",              0x0800000, 0x30d2dd5a, BRF_PRG | BRF_ESS }, //  3
	{ "soc1rom2.9",              0x0800000, 0xdbb93955, BRF_PRG | BRF_ESS }, //  4
	{ "soc1fl3.6",               0x0400000, 0x24d94c38, BRF_PRG | BRF_ESS }, //  5
	{ "soc1fl4.5",               0x0400000, 0x6212090e, BRF_PRG | BRF_ESS }, //  6
	{ "soc1vera.11s",            0x0080000, 0x52aa206a, BRF_PRG | BRF_ESS }, //  7
	{ "soc1wave0.2",             0x0800000, 0xc100618d, BRF_SND }, //  8
};

STD_ROM_PICK(soulclbr)
STD_ROM_FN(soulclbr)

static const S12RomLoad soulclbrLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD, 0x0400000 },
	{   6, S12_BANKROM, 0x1c00000, S12_LOAD, 0x0400000 },
	{   7, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   8, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 soulclbrInit()
{
	return S12Init(soulclbrLoad, 0);
}

struct BurnDriver BurnDrvSoulclbr = {
	"soulclbr", NULL, NULL, NULL, "1998",
	"Soul Calibur (World, SOC12/VER.A2)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, soulclbrRomInfo, soulclbrRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	soulclbrInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Soul Calibur (Asia, SOC14/VER.B)

static struct BurnRomInfo soulclbrabRomDesc[] = {
	{ "soc14verb.2l",            0x0200000, 0x6af5c5f6, BRF_PRG | BRF_ESS }, //  0
	{ "soc14verb.2p",            0x0200000, 0x23e7a4c4, BRF_PRG | BRF_ESS }, //  1
	{ "soc1rom0.7",              0x0800000, 0xcdc47b55, BRF_PRG | BRF_ESS }, //  2
	{ "soc1rom1.8",              0x0800000, 0x30d2dd5a, BRF_PRG | BRF_ESS }, //  3
	{ "soc1rom2.9",              0x0800000, 0xdbb93955, BRF_PRG | BRF_ESS }, //  4
	{ "soc1fl3.6",               0x0400000, 0x24d94c38, BRF_PRG | BRF_ESS }, //  5
	{ "soc1fl4.5",               0x0400000, 0x6212090e, BRF_PRG | BRF_ESS }, //  6
	{ "soc1vera.11s",            0x0080000, 0x52aa206a, BRF_PRG | BRF_ESS }, //  7
	{ "soc1wave0.2",             0x0800000, 0xc100618d, BRF_SND }, //  8
};

STD_ROM_PICK(soulclbrab)
STD_ROM_FN(soulclbrab)

static const S12RomLoad soulclbrabLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD, 0x0400000 },
	{   6, S12_BANKROM, 0x1c00000, S12_LOAD, 0x0400000 },
	{   7, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   8, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 soulclbrabInit()
{
	return S12Init(soulclbrabLoad, 0);
}

struct BurnDriver BurnDrvSoulclbrab = {
	"soulclbrab", "soulclbr", NULL, NULL, "1998",
	"Soul Calibur (Asia, SOC14/VER.B)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, soulclbrabRomInfo, soulclbrabRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	soulclbrabInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Soul Calibur (Asia, SOC14/VER.C)

static struct BurnRomInfo soulclbracRomDesc[] = {
	{ "soc14verc.2e",            0x0200000, 0xc40e9614, BRF_PRG | BRF_ESS }, //  0
	{ "soc14verc.2j",            0x0200000, 0x80c41446, BRF_PRG | BRF_ESS }, //  1
	{ "soc1rom0.7",              0x0800000, 0xcdc47b55, BRF_PRG | BRF_ESS }, //  2
	{ "soc1rom1.8",              0x0800000, 0x30d2dd5a, BRF_PRG | BRF_ESS }, //  3
	{ "soc1rom2.9",              0x0800000, 0xdbb93955, BRF_PRG | BRF_ESS }, //  4
	{ "soc1fl3.6",               0x0400000, 0x24d94c38, BRF_PRG | BRF_ESS }, //  5
	{ "soc1fl4.5",               0x0400000, 0x6212090e, BRF_PRG | BRF_ESS }, //  6
	{ "soc1vera.11s",            0x0080000, 0x52aa206a, BRF_PRG | BRF_ESS }, //  7
	{ "soc1wave0.2",             0x0800000, 0xc100618d, BRF_SND }, //  8
};

STD_ROM_PICK(soulclbrac)
STD_ROM_FN(soulclbrac)

static const S12RomLoad soulclbracLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD, 0x0400000 },
	{   6, S12_BANKROM, 0x1c00000, S12_LOAD, 0x0400000 },
	{   7, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   8, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 soulclbracInit()
{
	return S12Init(soulclbracLoad, 0);
}

struct BurnDriver BurnDrvSoulclbrac = {
	"soulclbrac", "soulclbr", NULL, NULL, "1998",
	"Soul Calibur (Asia, SOC14/VER.C)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, soulclbracRomInfo, soulclbracRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	soulclbracInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Soul Calibur (US, SOC13/VER.B)

static struct BurnRomInfo soulclbrubRomDesc[] = {
	{ "soc13verb.2e",            0x0200000, 0xad7cfb1e, BRF_PRG | BRF_ESS }, //  0
	{ "soc13verb.2j",            0x0200000, 0x7449c045, BRF_PRG | BRF_ESS }, //  1
	{ "soc1rom0.7",              0x0800000, 0xcdc47b55, BRF_PRG | BRF_ESS }, //  2
	{ "soc1rom1.8",              0x0800000, 0x30d2dd5a, BRF_PRG | BRF_ESS }, //  3
	{ "soc1rom2.9",              0x0800000, 0xdbb93955, BRF_PRG | BRF_ESS }, //  4
	{ "soc1fl3.6",               0x0400000, 0x24d94c38, BRF_PRG | BRF_ESS }, //  5
	{ "soc1fl4.5",               0x0400000, 0x6212090e, BRF_PRG | BRF_ESS }, //  6
	{ "soc1vera.11s",            0x0080000, 0x52aa206a, BRF_PRG | BRF_ESS }, //  7
	{ "soc1wave0.2",             0x0800000, 0xc100618d, BRF_SND }, //  8
};

STD_ROM_PICK(soulclbrub)
STD_ROM_FN(soulclbrub)

static const S12RomLoad soulclbrubLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD, 0x0400000 },
	{   6, S12_BANKROM, 0x1c00000, S12_LOAD, 0x0400000 },
	{   7, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   8, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 soulclbrubInit()
{
	return S12Init(soulclbrubLoad, 0);
}

struct BurnDriver BurnDrvSoulclbrub = {
	"soulclbrub", "soulclbr", NULL, NULL, "1998",
	"Soul Calibur (US, SOC13/VER.B)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, soulclbrubRomInfo, soulclbrubRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	soulclbrubInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Soul Calibur (US, SOC13/VER.C)

static struct BurnRomInfo soulclbrucRomDesc[] = {
	{ "soc13verc.2l",            0x0200000, 0x4ba962fb, BRF_PRG | BRF_ESS }, //  0
	{ "soc13verc.2p",            0x0200000, 0x140c40de, BRF_PRG | BRF_ESS }, //  1
	{ "soc1rom0.7",              0x0800000, 0xcdc47b55, BRF_PRG | BRF_ESS }, //  2
	{ "soc1rom1.8",              0x0800000, 0x30d2dd5a, BRF_PRG | BRF_ESS }, //  3
	{ "soc1rom2.9",              0x0800000, 0xdbb93955, BRF_PRG | BRF_ESS }, //  4
	{ "soc1fl3.6",               0x0400000, 0x24d94c38, BRF_PRG | BRF_ESS }, //  5
	{ "soc1fl4.5",               0x0400000, 0x6212090e, BRF_PRG | BRF_ESS }, //  6
	{ "soc1vera.11s",            0x0080000, 0x52aa206a, BRF_PRG | BRF_ESS }, //  7
	{ "soc1wave0.2",             0x0800000, 0xc100618d, BRF_SND }, //  8
};

STD_ROM_PICK(soulclbruc)
STD_ROM_FN(soulclbruc)

static const S12RomLoad soulclbrucLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD, 0x0400000 },
	{   6, S12_BANKROM, 0x1c00000, S12_LOAD, 0x0400000 },
	{   7, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   8, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 soulclbrucInit()
{
	return S12Init(soulclbrucLoad, 0);
}

struct BurnDriver BurnDrvSoulclbruc = {
	"soulclbruc", "soulclbr", NULL, NULL, "1998",
	"Soul Calibur (US, SOC13/VER.C)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, soulclbrucRomInfo, soulclbrucRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	soulclbrucInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Soul Calibur (Japan, SOC11/VER.A2)

static struct BurnRomInfo soulclbrja2RomDesc[] = {
	{ "soc1vera.2l",             0x0200000, 0x37e0a203, BRF_PRG | BRF_ESS }, //  0
	{ "soc1vera.2p",             0x0200000, 0x7cd87a35, BRF_PRG | BRF_ESS }, //  1
	{ "soc1rom0.7",              0x0800000, 0xcdc47b55, BRF_PRG | BRF_ESS }, //  2
	{ "soc1rom1.8",              0x0800000, 0x30d2dd5a, BRF_PRG | BRF_ESS }, //  3
	{ "soc1rom2.9",              0x0800000, 0xdbb93955, BRF_PRG | BRF_ESS }, //  4
	{ "soc1fl3.6",               0x0400000, 0x24d94c38, BRF_PRG | BRF_ESS }, //  5
	{ "soc1fl4.5",               0x0400000, 0x6212090e, BRF_PRG | BRF_ESS }, //  6
	{ "soc1vera.11s",            0x0080000, 0x52aa206a, BRF_PRG | BRF_ESS }, //  7
	{ "soc1wave0.2",             0x0800000, 0xc100618d, BRF_SND }, //  8
};

STD_ROM_PICK(soulclbrja2)
STD_ROM_FN(soulclbrja2)

static const S12RomLoad soulclbrja2Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD, 0x0400000 },
	{   6, S12_BANKROM, 0x1c00000, S12_LOAD, 0x0400000 },
	{   7, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   8, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 soulclbrja2Init()
{
	return S12Init(soulclbrja2Load, 0);
}

struct BurnDriver BurnDrvSoulclbrja2 = {
	"soulclbrja2", "soulclbr", NULL, NULL, "1998",
	"Soul Calibur (Japan, SOC11/VER.A2)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, soulclbrja2RomInfo, soulclbrja2RomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	soulclbrja2Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Soul Calibur (Japan, SOC11/VER.B)

static struct BurnRomInfo soulclbrjbRomDesc[] = {
	{ "soc11verb.2e",            0x0200000, 0x9660d996, BRF_PRG | BRF_ESS }, //  0
	{ "soc11verb.2j",            0x0200000, 0x49939880, BRF_PRG | BRF_ESS }, //  1
	{ "soc1rom0.7",              0x0800000, 0xcdc47b55, BRF_PRG | BRF_ESS }, //  2
	{ "soc1rom1.8",              0x0800000, 0x30d2dd5a, BRF_PRG | BRF_ESS }, //  3
	{ "soc1rom2.9",              0x0800000, 0xdbb93955, BRF_PRG | BRF_ESS }, //  4
	{ "soc1fl3.6",               0x0400000, 0x24d94c38, BRF_PRG | BRF_ESS }, //  5
	{ "soc1fl4.5",               0x0400000, 0x6212090e, BRF_PRG | BRF_ESS }, //  6
	{ "soc1vera.11s",            0x0080000, 0x52aa206a, BRF_PRG | BRF_ESS }, //  7
	{ "soc1wave0.2",             0x0800000, 0xc100618d, BRF_SND }, //  8
};

STD_ROM_PICK(soulclbrjb)
STD_ROM_FN(soulclbrjb)

static const S12RomLoad soulclbrjbLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD, 0x0400000 },
	{   6, S12_BANKROM, 0x1c00000, S12_LOAD, 0x0400000 },
	{   7, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   8, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 soulclbrjbInit()
{
	return S12Init(soulclbrjbLoad, 0);
}

struct BurnDriver BurnDrvSoulclbrjb = {
	"soulclbrjb", "soulclbr", NULL, NULL, "1998",
	"Soul Calibur (Japan, SOC11/VER.B)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, soulclbrjbRomInfo, soulclbrjbRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	soulclbrjbInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Soul Calibur (Japan, SOC11/VER.C)

static struct BurnRomInfo soulclbrjcRomDesc[] = {
	{ "soc11verc.2l",            0x0200000, 0xf5e3679c, BRF_PRG | BRF_ESS }, //  0
	{ "soc11verc.2p",            0x0200000, 0x7537719c, BRF_PRG | BRF_ESS }, //  1
	{ "soc1rom0.7",              0x0800000, 0xcdc47b55, BRF_PRG | BRF_ESS }, //  2
	{ "soc1rom1.8",              0x0800000, 0x30d2dd5a, BRF_PRG | BRF_ESS }, //  3
	{ "soc1rom2.9",              0x0800000, 0xdbb93955, BRF_PRG | BRF_ESS }, //  4
	{ "soc1fl3.6",               0x0400000, 0x24d94c38, BRF_PRG | BRF_ESS }, //  5
	{ "soc1fl4.5",               0x0400000, 0x6212090e, BRF_PRG | BRF_ESS }, //  6
	{ "soc1vera.11s",            0x0080000, 0x52aa206a, BRF_PRG | BRF_ESS }, //  7
	{ "soc1wave0.2",             0x0800000, 0xc100618d, BRF_SND }, //  8
};

STD_ROM_PICK(soulclbrjc)
STD_ROM_FN(soulclbrjc)

static const S12RomLoad soulclbrjcLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD, 0x0400000 },
	{   6, S12_BANKROM, 0x1c00000, S12_LOAD, 0x0400000 },
	{   7, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   8, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 soulclbrjcInit()
{
	return S12Init(soulclbrjcLoad, 0);
}

struct BurnDriver BurnDrvSoulclbrjc = {
	"soulclbrjc", "soulclbr", NULL, NULL, "1998",
	"Soul Calibur (Japan, SOC11/VER.C)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, soulclbrjcRomInfo, soulclbrjcRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	soulclbrjcInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ehrgeiz (World, EG2/VER.A)

static struct BurnRomInfo ehrgeizRomDesc[] = {
	{ "eg2vera.2e",              0x0200000, 0x9174ec90, BRF_PRG | BRF_ESS }, //  0
	{ "eg2vera.2j",              0x0200000, 0xa8388248, BRF_PRG | BRF_ESS }, //  1
	{ "eg1rom0l.12",             0x0800000, 0xfe11a48e, BRF_PRG | BRF_ESS }, //  2
	{ "eg1rom0u.11",             0x0800000, 0x7cb90c25, BRF_PRG | BRF_ESS }, //  3
	{ "eg1fl1l.9",               0x0200000, 0xdd4cac2b, BRF_PRG | BRF_ESS }, //  4
	{ "eg1fl1u.10",              0x0200000, 0xe3348407, BRF_PRG | BRF_ESS }, //  5
	{ "eg1fl2l.7",               0x0200000, 0x34493262, BRF_PRG | BRF_ESS }, //  6
	{ "eg1fl2u.8",               0x0200000, 0x4fb84f1d, BRF_PRG | BRF_ESS }, //  7
	{ "eg1fl3l.5",               0x0200000, 0xf9441f87, BRF_PRG | BRF_ESS }, //  8
	{ "eg1fl3u.6",               0x0200000, 0xcea397de, BRF_PRG | BRF_ESS }, //  9
	{ "eg1vera.11s",             0x0080000, 0x9e44645e, BRF_PRG | BRF_ESS }, // 10
	{ "eg1wave0.2",              0x0800000, 0x961fe69f, BRF_SND }, // 11
};

STD_ROM_PICK(ehrgeiz)
STD_ROM_FN(ehrgeiz)

static const S12RomLoad ehrgeizLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0200000 },
	{   5, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_BANKROM, 0x1400000, S12_LOAD16_BYTE, 0x0200000 },
	{   7, S12_BANKROM, 0x1400001, S12_LOAD16_BYTE, 0x0200000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ehrgeizInit()
{
	return S12Init(ehrgeizLoad, 0);
}

struct BurnDriver BurnDrvEhrgeiz = {
	"ehrgeiz", NULL, NULL, NULL, "1998",
	"Ehrgeiz (World, EG2/VER.A)\0", NULL, "Square / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ehrgeizRomInfo, ehrgeizRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Lbgrande_Namcos12DIPInfo,
	ehrgeizInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ehrgeiz (US, EG3/VER.A)

static struct BurnRomInfo ehrgeizuaRomDesc[] = {
	{ "eg3vera.2l",              0x0200000, 0x64c00ff0, BRF_PRG | BRF_ESS }, //  0
	{ "eg3vera.2p",              0x0200000, 0xe722c030, BRF_PRG | BRF_ESS }, //  1
	{ "eg1rom0l.12",             0x0800000, 0xfe11a48e, BRF_PRG | BRF_ESS }, //  2
	{ "eg1rom0u.11",             0x0800000, 0x7cb90c25, BRF_PRG | BRF_ESS }, //  3
	{ "eg1fl1l.9",               0x0200000, 0xdd4cac2b, BRF_PRG | BRF_ESS }, //  4
	{ "eg1fl1u.10",              0x0200000, 0xe3348407, BRF_PRG | BRF_ESS }, //  5
	{ "eg1fl2l.7",               0x0200000, 0x34493262, BRF_PRG | BRF_ESS }, //  6
	{ "eg1fl2u.8",               0x0200000, 0x4fb84f1d, BRF_PRG | BRF_ESS }, //  7
	{ "eg1fl3l.5",               0x0200000, 0xf9441f87, BRF_PRG | BRF_ESS }, //  8
	{ "eg1fl3u.6",               0x0200000, 0xcea397de, BRF_PRG | BRF_ESS }, //  9
	{ "eg1vera.11s",             0x0080000, 0x9e44645e, BRF_PRG | BRF_ESS }, // 10
	{ "eg1wave0.2",              0x0800000, 0x961fe69f, BRF_SND }, // 11
};

STD_ROM_PICK(ehrgeizua)
STD_ROM_FN(ehrgeizua)

static const S12RomLoad ehrgeizuaLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0200000 },
	{   5, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_BANKROM, 0x1400000, S12_LOAD16_BYTE, 0x0200000 },
	{   7, S12_BANKROM, 0x1400001, S12_LOAD16_BYTE, 0x0200000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ehrgeizuaInit()
{
	return S12Init(ehrgeizuaLoad, 0);
}

struct BurnDriver BurnDrvEhrgeizua = {
	"ehrgeizua", "ehrgeiz", NULL, NULL, "1998",
	"Ehrgeiz (US, EG3/VER.A)\0", NULL, "Square / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ehrgeizuaRomInfo, ehrgeizuaRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Lbgrande_Namcos12DIPInfo,
	ehrgeizuaInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ehrgeiz (Japan, EG1/VER.A)

static struct BurnRomInfo ehrgeizjaRomDesc[] = {
	{ "eg1vera.2l",              0x0200000, 0x302d62cf, BRF_PRG | BRF_ESS }, //  0
	{ "eg1vera.2p",              0x0200000, 0x1d7fb3a1, BRF_PRG | BRF_ESS }, //  1
	{ "eg1rom0l.12",             0x0800000, 0xfe11a48e, BRF_PRG | BRF_ESS }, //  2
	{ "eg1rom0u.11",             0x0800000, 0x7cb90c25, BRF_PRG | BRF_ESS }, //  3
	{ "eg1fl1l.9",               0x0200000, 0xdd4cac2b, BRF_PRG | BRF_ESS }, //  4
	{ "eg1fl1u.10",              0x0200000, 0xe3348407, BRF_PRG | BRF_ESS }, //  5
	{ "eg1fl2l.7",               0x0200000, 0x34493262, BRF_PRG | BRF_ESS }, //  6
	{ "eg1fl2u.8",               0x0200000, 0x4fb84f1d, BRF_PRG | BRF_ESS }, //  7
	{ "eg1fl3l.5",               0x0200000, 0xf9441f87, BRF_PRG | BRF_ESS }, //  8
	{ "eg1fl3u.6",               0x0200000, 0xcea397de, BRF_PRG | BRF_ESS }, //  9
	{ "eg1vera.11s",             0x0080000, 0x9e44645e, BRF_PRG | BRF_ESS }, // 10
	{ "eg1wave0.2",              0x0800000, 0x961fe69f, BRF_SND }, // 11
};

STD_ROM_PICK(ehrgeizja)
STD_ROM_FN(ehrgeizja)

static const S12RomLoad ehrgeizjaLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0200000 },
	{   5, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_BANKROM, 0x1400000, S12_LOAD16_BYTE, 0x0200000 },
	{   7, S12_BANKROM, 0x1400001, S12_LOAD16_BYTE, 0x0200000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ehrgeizjaInit()
{
	return S12Init(ehrgeizjaLoad, 0);
}

struct BurnDriver BurnDrvEhrgeizja = {
	"ehrgeizja", "ehrgeiz", NULL, NULL, "1998",
	"Ehrgeiz (Japan, EG1/VER.A)\0", NULL, "Square / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ehrgeizjaRomInfo, ehrgeizjaRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Lbgrande_Namcos12DIPInfo,
	ehrgeizjaInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Super World Stadium '98 (Japan, SS81/VER.A)

static struct BurnRomInfo sws98RomDesc[] = {
	{ "ss81vera.2l",             0x0200000, 0x94b1f34c, BRF_PRG | BRF_ESS }, //  0
	{ "ss81vera.2p",             0x0200000, 0x7d0ed33d, BRF_PRG | BRF_ESS }, //  1
	{ "ss81fl1l.9",              0x0200000, 0xb0b5dc77, BRF_PRG | BRF_ESS }, //  2
	{ "ss81fl1u.10",             0x0200000, 0xe526dba5, BRF_PRG | BRF_ESS }, //  3
	{ "ss81fl2l.7",              0x0200000, 0x2dc6f6b5, BRF_PRG | BRF_ESS }, //  4
	{ "ss81fl2u.8",              0x0200000, 0xc8341c9f, BRF_PRG | BRF_ESS }, //  5
	{ "ss81fl3l.5",              0x0200000, 0xce5d2a96, BRF_PRG | BRF_ESS }, //  6
	{ "ss81fl3u.6",              0x0200000, 0x02df4df8, BRF_PRG | BRF_ESS }, //  7
	{ "ss81vera.11s",            0x0080000, 0xc6bc5c31, BRF_PRG | BRF_ESS }, //  8
	{ "ss81wave0.2",             0x0800000, 0x1c5e2ff1, BRF_SND }, //  9
	{ "ss81wave1.1",             0x0800000, 0x5f4c8861, BRF_SND }, // 10
};

STD_ROM_PICK(sws98)
STD_ROM_FN(sws98)

static const S12RomLoad sws98Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0200000 },
	{   3, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0200000 },
	{   4, S12_BANKROM, 0x1400000, S12_LOAD16_BYTE, 0x0200000 },
	{   5, S12_BANKROM, 0x1400001, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   7, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{   8, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   9, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  10, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sws98Init()
{
	return S12Init(sws98Load, 0);
}

struct BurnDriver BurnDrvSws98 = {
	"sws98", NULL, NULL, NULL, "1998",
	"Super World Stadium '98 (Japan, SS81/VER.A)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, sws98RomInfo, sws98RomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	sws98Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Derby Quiz My Dream Horse (Japan, MDH1/VER.A2)

static struct BurnRomInfo mdhorseRomDesc[] = {
	{ "mdh1vera.2l",             0x0200000, 0xfbb567b2, BRF_PRG | BRF_ESS }, //  0
	{ "mdh1vera.2p",             0x0200000, 0xa0f182ab, BRF_PRG | BRF_ESS }, //  1
	{ "mdh1rom0l",               0x0800000, 0xca5bf806, BRF_PRG | BRF_ESS }, //  2
	{ "mdh1rom0u",               0x0800000, 0x315e9539, BRF_PRG | BRF_ESS }, //  3
	{ "mdh1rom1l",               0x0800000, 0x9f610211, BRF_PRG | BRF_ESS }, //  4
	{ "mdh1rom1u",               0x0800000, 0xa2e43560, BRF_PRG | BRF_ESS }, //  5
	{ "mdh1rom2l",               0x0800000, 0x84840fa9, BRF_PRG | BRF_ESS }, //  6
	{ "mdh1rom2u",               0x0800000, 0x9490dafe, BRF_PRG | BRF_ESS }, //  7
	{ "mdh1vera.11s",            0x0080000, 0x20d7ba29, BRF_PRG | BRF_ESS }, //  8
	{ "mdh1wave0",               0x0800000, 0x7b031123, BRF_SND }, //  9
};

STD_ROM_PICK(mdhorse)
STD_ROM_FN(mdhorse)

static const S12RomLoad mdhorseLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0800000 },
	{   5, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0800000 },
	{   6, S12_BANKROM, 0x2000000, S12_LOAD16_BYTE, 0x0800000 },
	{   7, S12_BANKROM, 0x2000001, S12_LOAD16_BYTE, 0x0800000 },
	{   8, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   9, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 mdhorseInit()
{
	return S12Init(mdhorseLoad, S12_ALTBANK);
}

struct BurnDriver BurnDrvMdhorse = {
	"mdhorse", NULL, NULL, NULL, "1998",
	"Derby Quiz My Dream Horse (Japan, MDH1/VER.A2)\0", NULL, "MOSS / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_QUIZ, 0,
	NULL, mdhorseRomInfo, mdhorseRomName, NULL, NULL, NULL, NULL, MdhorseInputInfo, Namcos12_MdhorseDIPInfo,
	mdhorseInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tenkomori Shooting (World, TKM2/VER.A1)

static struct BurnRomInfo tenkomorRomDesc[] = {
	{ "tkm2vera.2e",             0x0200000, 0xa9b81653, BRF_PRG | BRF_ESS }, //  0
	{ "tkm2vera.2j",             0x0200000, 0x28cff9ee, BRF_PRG | BRF_ESS }, //  1
	{ "tkm1rom0l.12",            0x0800000, 0xdddebb39, BRF_PRG | BRF_ESS }, //  2
	{ "tkm1rom0u.11",            0x0800000, 0xdbcc3838, BRF_PRG | BRF_ESS }, //  3
	{ "tkm1fl1l.9",              0x0200000, 0x071ef722, BRF_PRG | BRF_ESS }, //  4
	{ "tkm1fl1u.10",             0x0200000, 0x580f8391, BRF_PRG | BRF_ESS }, //  5
	{ "tkm1fl2l.7",              0x0200000, 0xbd54efe3, BRF_PRG | BRF_ESS }, //  6
	{ "tkm1fl2u.8",              0x0200000, 0x6e4e6320, BRF_PRG | BRF_ESS }, //  7
	{ "tkm1fl3l.5",              0x0200000, 0xa31ffb10, BRF_PRG | BRF_ESS }, //  8
	{ "tkm1fl3u.6",              0x0200000, 0xbc566162, BRF_PRG | BRF_ESS }, //  9
	{ "tkm1vera.11s",            0x0080000, 0x0b414dae, BRF_PRG | BRF_ESS }, // 10
	{ "tkm1wave0.2",             0x0800000, 0x6085387d, BRF_SND }, // 11
	{ "tkm1wave1.1",             0x0800000, 0x7567796b, BRF_SND }, // 12
};

STD_ROM_PICK(tenkomor)
STD_ROM_FN(tenkomor)

static const S12RomLoad tenkomorLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0200000 },
	{   5, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_BANKROM, 0x1400000, S12_LOAD16_BYTE, 0x0200000 },
	{   7, S12_BANKROM, 0x1400001, S12_LOAD16_BYTE, 0x0200000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  12, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tenkomorInit()
{
	return S12Init(tenkomorLoad, S12_BOOTHACK);
}

struct BurnDriver BurnDrvTenkomor = {
	"tenkomor", NULL, NULL, NULL, "1998",
	"Tenkomori Shooting (World, TKM2/VER.A1)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, tenkomorRomInfo, tenkomorRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	tenkomorInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	480, 640, 3, 4
};


// Tenkomori Shooting (Japan, TKM1/VER.A1)

static struct BurnRomInfo tenkomorja1RomDesc[] = {
	{ "tkm1vera.2e",             0x0200000, 0xd4c89229, BRF_PRG | BRF_ESS }, //  0
	{ "tkm1vera.2j",             0x0200000, 0xa6bfcaf4, BRF_PRG | BRF_ESS }, //  1
	{ "tkm1rom0l.12",            0x0800000, 0xdddebb39, BRF_PRG | BRF_ESS }, //  2
	{ "tkm1rom0u.11",            0x0800000, 0xdbcc3838, BRF_PRG | BRF_ESS }, //  3
	{ "tkm1fl1l.9",              0x0200000, 0x071ef722, BRF_PRG | BRF_ESS }, //  4
	{ "tkm1fl1u.10",             0x0200000, 0x580f8391, BRF_PRG | BRF_ESS }, //  5
	{ "tkm1fl2l.7",              0x0200000, 0xbd54efe3, BRF_PRG | BRF_ESS }, //  6
	{ "tkm1fl2u.8",              0x0200000, 0x6e4e6320, BRF_PRG | BRF_ESS }, //  7
	{ "tkm1fl3l.5",              0x0200000, 0xa31ffb10, BRF_PRG | BRF_ESS }, //  8
	{ "tkm1fl3u.6",              0x0200000, 0xbc566162, BRF_PRG | BRF_ESS }, //  9
	{ "tkm1vera.11s",            0x0080000, 0x0b414dae, BRF_PRG | BRF_ESS }, // 10
	{ "tkm1wave0.2",             0x0800000, 0x6085387d, BRF_SND }, // 11
	{ "tkm1wave1.1",             0x0800000, 0x7567796b, BRF_SND }, // 12
};

STD_ROM_PICK(tenkomorja1)
STD_ROM_FN(tenkomorja1)

static const S12RomLoad tenkomorja1Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0200000 },
	{   5, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_BANKROM, 0x1400000, S12_LOAD16_BYTE, 0x0200000 },
	{   7, S12_BANKROM, 0x1400001, S12_LOAD16_BYTE, 0x0200000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  11, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  12, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tenkomorja1Init()
{
	return S12Init(tenkomorja1Load, S12_BOOTHACK);
}

struct BurnDriver BurnDrvTenkomorja1 = {
	"tenkomorja1", "tenkomor", NULL, NULL, "1998",
	"Tenkomori Shooting (Japan, TKM1/VER.A1)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, tenkomorja1RomInfo, tenkomorja1RomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	tenkomorja1Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	480, 640, 3, 4
};


// Fighting Layer (Asia, FTL3/VER.A)

static struct BurnRomInfo fgtlayerRomDesc[] = {
	{ "ftl3vera.2e",             0x0200000, 0x17c23471, BRF_PRG | BRF_ESS }, //  0
	{ "ftl3vera.2j",             0x0200000, 0x1626465d, BRF_PRG | BRF_ESS }, //  1
	{ "ftl1rom0.9",              0x0800000, 0xe33ce365, BRF_PRG | BRF_ESS }, //  2
	{ "ftl1rom1.10",             0x0800000, 0xa1ec7d08, BRF_PRG | BRF_ESS }, //  3
	{ "ftl1rom2.11",             0x0800000, 0x204be858, BRF_PRG | BRF_ESS }, //  4
	{ "ftl1fl3l.7",              0x0200000, 0xe4fb01e1, BRF_PRG | BRF_ESS }, //  5
	{ "ftl1fl3h.8",              0x0200000, 0x67a5c56f, BRF_PRG | BRF_ESS }, //  6
	{ "ftl1fl4l.5",              0x0200000, 0x8039242c, BRF_PRG | BRF_ESS }, //  7
	{ "ftl1fl4h.6",              0x0200000, 0x5ad59726, BRF_PRG | BRF_ESS }, //  8
	{ "ftl1vera.11s",            0x0080000, 0xe3f957cd, BRF_PRG | BRF_ESS }, //  9
	{ "ftl1wave0.2",             0x0800000, 0xee009a2b, BRF_SND }, // 10
	{ "ftl1wave1.1",             0x0800000, 0xa54a89cd, BRF_SND }, // 11
};

STD_ROM_PICK(fgtlayer)
STD_ROM_FN(fgtlayer)

static const S12RomLoad fgtlayerLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{   7, S12_BANKROM, 0x1c00000, S12_LOAD16_BYTE, 0x0200000 },
	{   8, S12_BANKROM, 0x1c00001, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  10, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  11, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 fgtlayerInit()
{
	return S12Init(fgtlayerLoad, S12_BOOTHACK);
}

struct BurnDriver BurnDrvFgtlayer = {
	"fgtlayer", NULL, NULL, NULL, "1998",
	"Fighting Layer (Asia, FTL3/VER.A)\0", NULL, "Arika / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, fgtlayerRomInfo, fgtlayerRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Lbgrande_Namcos12DIPInfo,
	fgtlayerInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Fighting Layer (Japan, FTL0/VER.A)

static struct BurnRomInfo fgtlayerjaRomDesc[] = {
	{ "ftl0vera.2e",             0x0200000, 0xf4156e79, BRF_PRG | BRF_ESS }, //  0
	{ "ftl0vera.2j",             0x0200000, 0xc65b57c0, BRF_PRG | BRF_ESS }, //  1
	{ "ftl1rom0.9",              0x0800000, 0xe33ce365, BRF_PRG | BRF_ESS }, //  2
	{ "ftl1rom1.10",             0x0800000, 0xa1ec7d08, BRF_PRG | BRF_ESS }, //  3
	{ "ftl1rom2.11",             0x0800000, 0x204be858, BRF_PRG | BRF_ESS }, //  4
	{ "ftl1fl3l.7",              0x0200000, 0xe4fb01e1, BRF_PRG | BRF_ESS }, //  5
	{ "ftl1fl3h.8",              0x0200000, 0x67a5c56f, BRF_PRG | BRF_ESS }, //  6
	{ "ftl1fl4l.5",              0x0200000, 0x8039242c, BRF_PRG | BRF_ESS }, //  7
	{ "ftl1fl4h.6",              0x0200000, 0x5ad59726, BRF_PRG | BRF_ESS }, //  8
	{ "ftl1vera.11s",            0x0080000, 0xe3f957cd, BRF_PRG | BRF_ESS }, //  9
	{ "ftl1wave0.2",             0x0800000, 0xee009a2b, BRF_SND }, // 10
	{ "ftl1wave1.1",             0x0800000, 0xa54a89cd, BRF_SND }, // 11
};

STD_ROM_PICK(fgtlayerja)
STD_ROM_FN(fgtlayerja)

static const S12RomLoad fgtlayerjaLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{   7, S12_BANKROM, 0x1c00000, S12_LOAD16_BYTE, 0x0200000 },
	{   8, S12_BANKROM, 0x1c00001, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  10, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  11, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 fgtlayerjaInit()
{
	return S12Init(fgtlayerjaLoad, S12_BOOTHACK);
}

struct BurnDriver BurnDrvFgtlayerja = {
	"fgtlayerja", "fgtlayer", NULL, NULL, "1998",
	"Fighting Layer (Japan, FTL0/VER.A)\0", NULL, "Arika / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, fgtlayerjaRomInfo, fgtlayerjaRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Lbgrande_Namcos12DIPInfo,
	fgtlayerjaInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Paca Paca Passion (Japan, PPP1/VER.A2)

static struct BurnRomInfo pacappRomDesc[] = {
	{ "ppp1vera.2l",             0x0200000, 0x6e74bd05, BRF_PRG | BRF_ESS }, //  0
	{ "ppp1vera.2p",             0x0200000, 0xb7a2f724, BRF_PRG | BRF_ESS }, //  1
	{ "ppp1rom0l.6",             0x0400000, 0xb152fdd8, BRF_PRG | BRF_ESS }, //  2
	{ "ppp1rom0u.9",             0x0400000, 0xc615c26e, BRF_PRG | BRF_ESS }, //  3
	{ "ppp1rom1l.7",             0x0400000, 0x46eaedbd, BRF_PRG | BRF_ESS }, //  4
	{ "ppp1rom1u.10",            0x0400000, 0x32f27dce, BRF_PRG | BRF_ESS }, //  5
	{ "ppp1rom2l.8",             0x0400000, 0xdca7e5ed, BRF_PRG | BRF_ESS }, //  6
	{ "ppp1rom2u.11",            0x0400000, 0xcada7a0d, BRF_PRG | BRF_ESS }, //  7
	{ "ppp1vera.11s",            0x0080000, 0x22242317, BRF_PRG | BRF_ESS }, //  8
	{ "ppp1wave0.5",             0x0800000, 0x184ccc7d, BRF_SND }, //  9
	{ "ppp1wave1.4",             0x0800000, 0xcbcf74c5, BRF_SND }, // 10
};

STD_ROM_PICK(pacapp)
STD_ROM_FN(pacapp)

static const S12RomLoad pacappLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD16_BYTE, 0x0400000 },
	{   5, S12_BANKROM, 0x0800001, S12_LOAD16_BYTE, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0400000 },
	{   7, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0400000 },
	{   8, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   9, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  10, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 pacappInit()
{
	return S12Init(pacappLoad, S12_BOOTHACK);
}

struct BurnDriver BurnDrvPacapp = {
	"pacapp", NULL, NULL, NULL, "1998",
	"Paca Paca Passion (Japan, PPP1/VER.A2)\0", NULL, "Produce / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_ACTION, 0,
	NULL, pacappRomInfo, pacappRomName, NULL, NULL, NULL, NULL, PacappInputInfo, Namcos12_PacappDIPInfo,
	pacappInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Point Blank 2 (World, GNB5/VER.A)

static struct BurnRomInfo ptblank2RomDesc[] = {
	{ "gnb5vera.2l",             0x0200000, 0x4d0ef3b7, BRF_PRG | BRF_ESS }, //  0
	{ "gnb5vera.2p",             0x0200000, 0x5d1d19ff, BRF_PRG | BRF_ESS }, //  1
	{ "gnb1prg0l.ic12",          0x0800000, 0x78746037, BRF_PRG | BRF_ESS }, //  2
	{ "gnb1prg0u.ic11",          0x0800000, 0x697d3279, BRF_PRG | BRF_ESS }, //  3
	{ "gnb_vera.11s",            0x0080000, 0xd45a53eb, BRF_PRG | BRF_ESS }, //  4
	{ "gnb1waveb.ic2",           0x0400000, 0x4e19d9d6, BRF_SND }, //  5
};

STD_ROM_PICK(ptblank2)
STD_ROM_FN(ptblank2)

static const S12RomLoad ptblank2Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   5, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{   5, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ptblank2Init()
{
	return S12Init(ptblank2Load, S12_BOOTHACK | S12_SYS11GUN | S12_PTBLANK2_PATCH);
}

struct BurnDriver BurnDrvPtblank2 = {
	"ptblank2", NULL, NULL, NULL, "1999",
	"Point Blank 2 (World, GNB5/VER.A)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, ptblank2RomInfo, ptblank2RomName, NULL, NULL, NULL, NULL, Ptblank2InputInfo, Namcos12_Ptblank2DIPInfo,
	ptblank2Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Gunbarl (Japan, GNB4/VER.A)

static struct BurnRomInfo gunbarlRomDesc[] = {
	{ "gnb4vera.2l",             0x0200000, 0x88c05cde, BRF_PRG | BRF_ESS }, //  0
	{ "gnb4vera.2p",             0x0200000, 0x7d57437a, BRF_PRG | BRF_ESS }, //  1
	{ "gnb1prg0l.ic12",          0x0800000, 0x78746037, BRF_PRG | BRF_ESS }, //  2
	{ "gnb1prg0u.ic11",          0x0800000, 0x697d3279, BRF_PRG | BRF_ESS }, //  3
	{ "gnb_vera.11s",            0x0080000, 0xd45a53eb, BRF_PRG | BRF_ESS }, //  4
	{ "gnb1waveb.ic2",           0x0400000, 0x4e19d9d6, BRF_SND }, //  5
};

STD_ROM_PICK(gunbarl)
STD_ROM_FN(gunbarl)

static const S12RomLoad gunbarlLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   5, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{   5, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 gunbarlInit()
{
	return S12Init(gunbarlLoad, S12_BOOTHACK | S12_SYS11GUN | S12_PTBLANK2_PATCH);
}

struct BurnDriver BurnDrvGunbarl = {
	"gunbarl", "ptblank2", NULL, NULL, "1999",
	"Gunbarl (Japan, GNB4/VER.A)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, gunbarlRomInfo, gunbarlRomName, NULL, NULL, NULL, NULL, Ptblank2InputInfo, Namcos12_Ptblank2DIPInfo,
	gunbarlInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Super World Stadium '99 (Japan, SS91/VER.A3)

static struct BurnRomInfo sws99RomDesc[] = {
	{ "ss91vera.2e",             0x0200000, 0x4dd928d7, BRF_PRG | BRF_ESS }, //  0
	{ "ss91vera.2j",             0x0200000, 0x40777a48, BRF_PRG | BRF_ESS }, //  1
	{ "ss91rom0.9",              0x0800000, 0xdb5bc50d, BRF_PRG | BRF_ESS }, //  2
	{ "ss91rom1.10",             0x0800000, 0x4d71f29f, BRF_PRG | BRF_ESS }, //  3
	{ "ss91fl3l.7",              0x0200000, 0x61efd65b, BRF_PRG | BRF_ESS }, //  4
	{ "ss91fl3h.8",              0x0200000, 0x7f3c8c54, BRF_PRG | BRF_ESS }, //  5
	{ "ss91fl4l.5",              0x0200000, 0xa6af9511, BRF_PRG | BRF_ESS }, //  6
	{ "ss91fl4h.6",              0x0200000, 0xbe3730a4, BRF_PRG | BRF_ESS }, //  7
	{ "ss91vera.11s",            0x0080000, 0xc6bc5c31, BRF_PRG | BRF_ESS }, //  8
	{ "ss91wave0.2",             0x0800000, 0x1c5e2ff1, BRF_SND }, //  9
	{ "ss91wave1.1",             0x0800000, 0x5f4c8861, BRF_SND }, // 10
};

STD_ROM_PICK(sws99)
STD_ROM_FN(sws99)

static const S12RomLoad sws99Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1800000, S12_LOAD16_BYTE, 0x0200000 },
	{   5, S12_BANKROM, 0x1800001, S12_LOAD16_BYTE, 0x0200000 },
	{   6, S12_BANKROM, 0x1c00000, S12_LOAD16_BYTE, 0x0200000 },
	{   7, S12_BANKROM, 0x1c00001, S12_LOAD16_BYTE, 0x0200000 },
	{   8, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   9, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  10, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sws99Init()
{
	return S12Init(sws99Load, 0);
}

struct BurnDriver BurnDrvSws99 = {
	"sws99", NULL, NULL, NULL, "1999",
	"Super World Stadium '99 (Japan, SS91/VER.A3)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, sws99RomInfo, sws99RomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	sws99Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken Tag Tournament (World, TEG2/VER.C1, set 1)

static struct BurnRomInfo tektagtRomDesc[] = {
	{ "teg2verc1.2e",            0x0200000, 0xc6da0717, BRF_PRG | BRF_ESS }, //  0
	{ "teg2verc1.2j",            0x0200000, 0x25a1d2ff, BRF_PRG | BRF_ESS }, //  1
	{ "teg1_rom0e.ic9",          0x0800000, 0xc962a373, BRF_PRG | BRF_ESS }, //  2
	{ "teg1_rom0o.ic13",         0x0800000, 0xbadb7dcf, BRF_PRG | BRF_ESS }, //  3
	{ "teg1_rom1e.ic10",         0x0800000, 0xb3d56124, BRF_PRG | BRF_ESS }, //  4
	{ "teg1_rom1o.ic14",         0x0800000, 0x2434ceb6, BRF_PRG | BRF_ESS }, //  5
	{ "teg1_rom2e.ic11",         0x0800000, 0x6e5c3428, BRF_PRG | BRF_ESS }, //  6
	{ "teg1_rom2o.ic15",         0x0800000, 0x21ce9dfa, BRF_PRG | BRF_ESS }, //  7
	{ "flel.ic4",                0x0200000, 0x88b3823c, BRF_PRG | BRF_ESS }, //  8
	{ "fleu.ic5",                0x0200000, 0x36df0867, BRF_PRG | BRF_ESS }, //  9
	{ "flol.ic6",                0x0200000, 0x03a76765, BRF_PRG | BRF_ESS }, // 10
	{ "flou.ic7",                0x0200000, 0x6d6947d1, BRF_PRG | BRF_ESS }, // 11
	{ "teg1.11s",                0x0080000, 0x67d0c469, BRF_PRG | BRF_ESS }, // 12
	{ "teg1_wave0.ic1",          0x0800000, 0x4bd99104, BRF_SND }, // 13
	{ "teg1_wave1.ic12",         0x0800000, 0xdbc74fff, BRF_SND }, // 14
};

STD_ROM_PICK(tektagt)
STD_ROM_FN(tektagt)

static const S12RomLoad tektagtLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD32_WORD, 0x0800000 },
	{   3, S12_BANKROM, 0x0000002, S12_LOAD32_WORD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD32_WORD, 0x0800000 },
	{   5, S12_BANKROM, 0x1000002, S12_LOAD32_WORD, 0x0800000 },
	{   6, S12_BANKROM, 0x2000000, S12_LOAD32_WORD, 0x0800000 },
	{   7, S12_BANKROM, 0x2000002, S12_LOAD32_WORD, 0x0800000 },
	{   8, S12_BANKROM, 0x3000000, S12_LOAD32_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x3000001, S12_LOAD32_BYTE, 0x0200000 },
	{  10, S12_BANKROM, 0x3000002, S12_LOAD32_BYTE, 0x0200000 },
	{  11, S12_BANKROM, 0x3000003, S12_LOAD32_BYTE, 0x0200000 },
	{  12, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  13, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  14, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tektagtInit()
{
	return S12Init(tektagtLoad, S12_BOOTHACK | S12_TEKTAGT);
}

struct BurnDriver BurnDrvTektagt = {
	"tektagt", NULL, NULL, NULL, "1999",
	"Tekken Tag Tournament (World, TEG2/VER.C1, set 1)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tektagtRomInfo, tektagtRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	tektagtInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken Tag Tournament (World, TEG2/VER.C1, set 2)

static struct BurnRomInfo tektagtc1aRomDesc[] = {
	{ "teg2ver_c1.2e",           0x0200000, 0xc0800960, BRF_PRG | BRF_ESS }, //  0
	{ "teg2ver_c1.2j",           0x0200000, 0xc0476713, BRF_PRG | BRF_ESS }, //  1
	{ "teg2roml0",               0x0400000, 0xcf984e85, BRF_PRG | BRF_ESS }, //  2
	{ "teg2roml00.ic13",         0x0400000, 0x927723a5, BRF_PRG | BRF_ESS }, //  3
	{ "teg2romh0",               0x0400000, 0xea088657, BRF_PRG | BRF_ESS }, //  4
	{ "teg2romh00",              0x0400000, 0xa85aa306, BRF_PRG | BRF_ESS }, //  5
	{ "teg2roml1",               0x0400000, 0x8552f0ef, BRF_PRG | BRF_ESS }, //  6
	{ "teg2roml10.ic14",         0x0400000, 0x13eb424b, BRF_PRG | BRF_ESS }, //  7
	{ "teg2romh1",               0x0400000, 0x86eb5abe, BRF_PRG | BRF_ESS }, //  8
	{ "teg2romh10",              0x0400000, 0x25131a87, BRF_PRG | BRF_ESS }, //  9
	{ "teg2roml2",               0x0400000, 0xabdfc6ca, BRF_PRG | BRF_ESS }, // 10
	{ "teg2roml20.ic15",         0x0400000, 0xed5ec7f7, BRF_PRG | BRF_ESS }, // 11
	{ "teg2romh2",               0x0400000, 0x8c03b301, BRF_PRG | BRF_ESS }, // 12
	{ "teg2romh20",              0x0400000, 0xc873c362, BRF_PRG | BRF_ESS }, // 13
	{ "teg2rf4",                 0x0400000, 0x612f6a37, BRF_PRG | BRF_ESS }, // 14
	{ "teg2rf6",                 0x0400000, 0x0c9292ce, BRF_PRG | BRF_ESS }, // 15
	{ "teg1.11s",                0x0080000, 0x67d0c469, BRF_PRG | BRF_ESS }, // 16
	{ "teg2wavel0.ic12",         0x0400000, 0x1865336f, BRF_SND }, // 17
	{ "teg2wavel1",              0x0400000, 0xf5ab70e6, BRF_SND }, // 18
	{ "teg2waveh0",              0x0400000, 0xbc0325bf, BRF_SND }, // 19
	{ "teg2waveh1",              0x0400000, 0x6c654921, BRF_SND }, // 20
};

STD_ROM_PICK(tektagtc1a)
STD_ROM_FN(tektagtc1a)

static const S12RomLoad tektagtc1aLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD32_WORD, 0x0400000 },
	{   3, S12_BANKROM, 0x0000002, S12_LOAD32_WORD, 0x0400000 },
	{   4, S12_BANKROM, 0x0800000, S12_LOAD32_WORD, 0x0400000 },
	{   5, S12_BANKROM, 0x0800002, S12_LOAD32_WORD, 0x0400000 },
	{   6, S12_BANKROM, 0x1000000, S12_LOAD32_WORD, 0x0400000 },
	{   7, S12_BANKROM, 0x1000002, S12_LOAD32_WORD, 0x0400000 },
	{   8, S12_BANKROM, 0x1800000, S12_LOAD32_WORD, 0x0400000 },
	{   9, S12_BANKROM, 0x1800002, S12_LOAD32_WORD, 0x0400000 },
	{  10, S12_BANKROM, 0x2000000, S12_LOAD32_WORD, 0x0400000 },
	{  11, S12_BANKROM, 0x2000002, S12_LOAD32_WORD, 0x0400000 },
	{  12, S12_BANKROM, 0x2800000, S12_LOAD32_WORD, 0x0400000 },
	{  13, S12_BANKROM, 0x2800002, S12_LOAD32_WORD, 0x0400000 },
	{  14, S12_BANKROM, 0x3000000, S12_LOAD32_WORD, 0x0400000 },
	{  15, S12_BANKROM, 0x3000002, S12_LOAD32_WORD, 0x0400000 },
	{  16, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  17, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0400000 },
	{  18, S12_WAVEROM, 0x0400000, S12_LOAD, 0x0400000 },
	{  19, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0400000 },
	{  20, S12_WAVEROM, 0x0c00000, S12_LOAD, 0x0400000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tektagtc1aInit()
{
	return S12Init(tektagtc1aLoad, S12_BOOTHACK | S12_TEKTAGT);
}

struct BurnDriver BurnDrvTektagtc1a = {
	"tektagtc1a", "tektagt", NULL, NULL, "1999",
	"Tekken Tag Tournament (World, TEG2/VER.C1, set 2)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tektagtc1aRomInfo, tektagtc1aRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	tektagtc1aInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken Tag Tournament (US, TEG3/VER.B)

static struct BurnRomInfo tektagtubRomDesc[] = {
	{ "teg3verb.2l",             0x0200000, 0x97df2855, BRF_PRG | BRF_ESS }, //  0
	{ "teg3verb.2p",             0x0200000, 0x1dbe7591, BRF_PRG | BRF_ESS }, //  1
	{ "teg1_rom0e.ic9",          0x0800000, 0xc962a373, BRF_PRG | BRF_ESS }, //  2
	{ "teg1_rom0o.ic13",         0x0800000, 0xbadb7dcf, BRF_PRG | BRF_ESS }, //  3
	{ "teg1_rom1e.ic10",         0x0800000, 0xb3d56124, BRF_PRG | BRF_ESS }, //  4
	{ "teg1_rom1o.ic14",         0x0800000, 0x2434ceb6, BRF_PRG | BRF_ESS }, //  5
	{ "teg1_rom2e.ic11",         0x0800000, 0x6e5c3428, BRF_PRG | BRF_ESS }, //  6
	{ "teg1_rom2o.ic15",         0x0800000, 0x21ce9dfa, BRF_PRG | BRF_ESS }, //  7
	{ "flel.ic4",                0x0200000, 0x88b3823c, BRF_PRG | BRF_ESS }, //  8
	{ "fleu.ic5",                0x0200000, 0x36df0867, BRF_PRG | BRF_ESS }, //  9
	{ "flol.ic6",                0x0200000, 0x03a76765, BRF_PRG | BRF_ESS }, // 10
	{ "flou.ic7",                0x0200000, 0x6d6947d1, BRF_PRG | BRF_ESS }, // 11
	{ "teg1.11s",                0x0080000, 0x67d0c469, BRF_PRG | BRF_ESS }, // 12
	{ "teg1_wave0.ic1",          0x0800000, 0x4bd99104, BRF_SND }, // 13
	{ "teg1_wave1.ic12",         0x0800000, 0xdbc74fff, BRF_SND }, // 14
};

STD_ROM_PICK(tektagtub)
STD_ROM_FN(tektagtub)

static const S12RomLoad tektagtubLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD32_WORD, 0x0800000 },
	{   3, S12_BANKROM, 0x0000002, S12_LOAD32_WORD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD32_WORD, 0x0800000 },
	{   5, S12_BANKROM, 0x1000002, S12_LOAD32_WORD, 0x0800000 },
	{   6, S12_BANKROM, 0x2000000, S12_LOAD32_WORD, 0x0800000 },
	{   7, S12_BANKROM, 0x2000002, S12_LOAD32_WORD, 0x0800000 },
	{   8, S12_BANKROM, 0x3000000, S12_LOAD32_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x3000001, S12_LOAD32_BYTE, 0x0200000 },
	{  10, S12_BANKROM, 0x3000002, S12_LOAD32_BYTE, 0x0200000 },
	{  11, S12_BANKROM, 0x3000003, S12_LOAD32_BYTE, 0x0200000 },
	{  12, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  13, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  14, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tektagtubInit()
{
	return S12Init(tektagtubLoad, S12_BOOTHACK | S12_TEKTAGT);
}

struct BurnDriver BurnDrvTektagtub = {
	"tektagtub", "tektagt", NULL, NULL, "1999",
	"Tekken Tag Tournament (US, TEG3/VER.B)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tektagtubRomInfo, tektagtubRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	tektagtubInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken Tag Tournament (US, TEG3/VER.C1)

static struct BurnRomInfo tektagtuc1RomDesc[] = {
	{ "teg3verc1.2l",            0x0200000, 0x1efb7b85, BRF_PRG | BRF_ESS }, //  0
	{ "teg3verc1.2p",            0x0200000, 0x7caef9b2, BRF_PRG | BRF_ESS }, //  1
	{ "teg1_rom0e.ic9",          0x0800000, 0xc962a373, BRF_PRG | BRF_ESS }, //  2
	{ "teg1_rom0o.ic13",         0x0800000, 0xbadb7dcf, BRF_PRG | BRF_ESS }, //  3
	{ "teg1_rom1e.ic10",         0x0800000, 0xb3d56124, BRF_PRG | BRF_ESS }, //  4
	{ "teg1_rom1o.ic14",         0x0800000, 0x2434ceb6, BRF_PRG | BRF_ESS }, //  5
	{ "teg1_rom2e.ic11",         0x0800000, 0x6e5c3428, BRF_PRG | BRF_ESS }, //  6
	{ "teg1_rom2o.ic15",         0x0800000, 0x21ce9dfa, BRF_PRG | BRF_ESS }, //  7
	{ "flel.ic4",                0x0200000, 0x88b3823c, BRF_PRG | BRF_ESS }, //  8
	{ "fleu.ic5",                0x0200000, 0x36df0867, BRF_PRG | BRF_ESS }, //  9
	{ "flol.ic6",                0x0200000, 0x03a76765, BRF_PRG | BRF_ESS }, // 10
	{ "flou.ic7",                0x0200000, 0x6d6947d1, BRF_PRG | BRF_ESS }, // 11
	{ "teg1.11s",                0x0080000, 0x67d0c469, BRF_PRG | BRF_ESS }, // 12
	{ "teg1_wave0.ic1",          0x0800000, 0x4bd99104, BRF_SND }, // 13
	{ "teg1_wave1.ic12",         0x0800000, 0xdbc74fff, BRF_SND }, // 14
};

STD_ROM_PICK(tektagtuc1)
STD_ROM_FN(tektagtuc1)

static const S12RomLoad tektagtuc1Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD32_WORD, 0x0800000 },
	{   3, S12_BANKROM, 0x0000002, S12_LOAD32_WORD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD32_WORD, 0x0800000 },
	{   5, S12_BANKROM, 0x1000002, S12_LOAD32_WORD, 0x0800000 },
	{   6, S12_BANKROM, 0x2000000, S12_LOAD32_WORD, 0x0800000 },
	{   7, S12_BANKROM, 0x2000002, S12_LOAD32_WORD, 0x0800000 },
	{   8, S12_BANKROM, 0x3000000, S12_LOAD32_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x3000001, S12_LOAD32_BYTE, 0x0200000 },
	{  10, S12_BANKROM, 0x3000002, S12_LOAD32_BYTE, 0x0200000 },
	{  11, S12_BANKROM, 0x3000003, S12_LOAD32_BYTE, 0x0200000 },
	{  12, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  13, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  14, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tektagtuc1Init()
{
	return S12Init(tektagtuc1Load, S12_BOOTHACK | S12_TEKTAGT);
}

struct BurnDriver BurnDrvTektagtuc1 = {
	"tektagtuc1", "tektagt", NULL, NULL, "1999",
	"Tekken Tag Tournament (US, TEG3/VER.C1)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tektagtuc1RomInfo, tektagtuc1RomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	tektagtuc1Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tekken Tag Tournament (Japan, TEG1/VER.C1)

static struct BurnRomInfo tektagtjc1RomDesc[] = {
	{ "teg1verc1.2e",            0x0200000, 0xadbdfc2e, BRF_PRG | BRF_ESS }, //  0
	{ "teg1verc1.2j",            0x0200000, 0x2fa33418, BRF_PRG | BRF_ESS }, //  1
	{ "teg1_rom0e.ic9",          0x0800000, 0xc962a373, BRF_PRG | BRF_ESS }, //  2
	{ "teg1_rom0o.ic13",         0x0800000, 0xbadb7dcf, BRF_PRG | BRF_ESS }, //  3
	{ "teg1_rom1e.ic10",         0x0800000, 0xb3d56124, BRF_PRG | BRF_ESS }, //  4
	{ "teg1_rom1o.ic14",         0x0800000, 0x2434ceb6, BRF_PRG | BRF_ESS }, //  5
	{ "teg1_rom2e.ic11",         0x0800000, 0x6e5c3428, BRF_PRG | BRF_ESS }, //  6
	{ "teg1_rom2o.ic15",         0x0800000, 0x21ce9dfa, BRF_PRG | BRF_ESS }, //  7
	{ "flel.ic4",                0x0200000, 0x88b3823c, BRF_PRG | BRF_ESS }, //  8
	{ "fleu.ic5",                0x0200000, 0x36df0867, BRF_PRG | BRF_ESS }, //  9
	{ "flol.ic6",                0x0200000, 0x03a76765, BRF_PRG | BRF_ESS }, // 10
	{ "flou.ic7",                0x0200000, 0x6d6947d1, BRF_PRG | BRF_ESS }, // 11
	{ "teg1.11s",                0x0080000, 0x67d0c469, BRF_PRG | BRF_ESS }, // 12
	{ "teg1_wave0.ic1",          0x0800000, 0x4bd99104, BRF_SND }, // 13
	{ "teg1_wave1.ic12",         0x0800000, 0xdbc74fff, BRF_SND }, // 14
};

STD_ROM_PICK(tektagtjc1)
STD_ROM_FN(tektagtjc1)

static const S12RomLoad tektagtjc1Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD32_WORD, 0x0800000 },
	{   3, S12_BANKROM, 0x0000002, S12_LOAD32_WORD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD32_WORD, 0x0800000 },
	{   5, S12_BANKROM, 0x1000002, S12_LOAD32_WORD, 0x0800000 },
	{   6, S12_BANKROM, 0x2000000, S12_LOAD32_WORD, 0x0800000 },
	{   7, S12_BANKROM, 0x2000002, S12_LOAD32_WORD, 0x0800000 },
	{   8, S12_BANKROM, 0x3000000, S12_LOAD32_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x3000001, S12_LOAD32_BYTE, 0x0200000 },
	{  10, S12_BANKROM, 0x3000002, S12_LOAD32_BYTE, 0x0200000 },
	{  11, S12_BANKROM, 0x3000003, S12_LOAD32_BYTE, 0x0200000 },
	{  12, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  13, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  14, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tektagtjc1Init()
{
	return S12Init(tektagtjc1Load, S12_BOOTHACK | S12_TEKTAGT);
}

struct BurnDriver BurnDrvTektagtjc1 = {
	"tektagtjc1", "tektagt", NULL, NULL, "1999",
	"Tekken Tag Tournament (Japan, TEG1/VER.C1)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, tektagtjc1RomInfo, tektagtjc1RomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Namcos12_Namcos12DIPInfo,
	tektagtjc1Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ghoul Panic (World, OB2/VER.A)

static struct BurnRomInfo ghlpanicRomDesc[] = {
	{ "ob2vera.2e",              0x0200000, 0x77162ae0, BRF_PRG | BRF_ESS }, //  0
	{ "ob2vera.2j",              0x0200000, 0x628f0830, BRF_PRG | BRF_ESS }, //  1
	{ "ob1rom0l.ic12",           0x0400000, 0xf8b6a599, BRF_PRG | BRF_ESS }, //  2
	{ "ob1rom0u.ic11",           0x0400000, 0x0625db92, BRF_PRG | BRF_ESS }, //  3
	{ "ob1vera.11s",             0x0080000, 0xf8c459f2, BRF_PRG | BRF_ESS }, //  4
	{ "ob1wave.ic2",             0x0800000, 0xe7bc7202, BRF_SND }, //  5
};

STD_ROM_PICK(ghlpanic)
STD_ROM_FN(ghlpanic)

static const S12RomLoad ghlpanicLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   5, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ghlpanicInit()
{
	return S12Init(ghlpanicLoad, S12_BOOTHACK | S12_SYS11GUN);
}

struct BurnDriver BurnDrvGhlpanic = {
	"ghlpanic", NULL, NULL, NULL, "1999",
	"Ghoul Panic (World, OB2/VER.A)\0", NULL, "Eighting / Raizing / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, ghlpanicRomInfo, ghlpanicRomName, NULL, NULL, NULL, NULL, Ptblank2InputInfo, Namcos12_Ptblank2DIPInfo,
	ghlpanicInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Oh! Bakyuuun (Japan, OB1/VER.A)

static struct BurnRomInfo ohbakyuunRomDesc[] = {
	{ "ob1vera.2l",              0x0200000, 0x4cb3c25a, BRF_PRG | BRF_ESS }, //  0
	{ "ob1vera.2p",              0x0200000, 0x85abbe30, BRF_PRG | BRF_ESS }, //  1
	{ "ob1rom0l.ic12",           0x0400000, 0xf8b6a599, BRF_PRG | BRF_ESS }, //  2
	{ "ob1rom0u.ic11",           0x0400000, 0x0625db92, BRF_PRG | BRF_ESS }, //  3
	{ "ob1vera.11s",             0x0080000, 0xf8c459f2, BRF_PRG | BRF_ESS }, //  4
	{ "ob1wave.ic2",             0x0800000, 0xe7bc7202, BRF_SND }, //  5
};

STD_ROM_PICK(ohbakyuun)
STD_ROM_FN(ohbakyuun)

static const S12RomLoad ohbakyuunLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   5, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ohbakyuunInit()
{
	return S12Init(ohbakyuunLoad, S12_BOOTHACK | S12_SYS11GUN);
}

struct BurnDriver BurnDrvOhbakyuun = {
	"ohbakyuun", "ghlpanic", NULL, NULL, "1999",
	"Oh! Bakyuuun (Japan, OB1/VER.A)\0", NULL, "Eighting / Raizing / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, ohbakyuunRomInfo, ohbakyuunRomName, NULL, NULL, NULL, NULL, Ptblank2InputInfo, Namcos12_Ptblank2DIPInfo,
	ohbakyuunInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Paca Paca Passion 2 (Japan, PKS1/VER.A)

static struct BurnRomInfo pacapp2RomDesc[] = {
	{ "pks1vera.2l",             0x0200000, 0xaec428d3, BRF_PRG | BRF_ESS }, //  0
	{ "pks1vera.2p",             0x0200000, 0x289e6e8a, BRF_PRG | BRF_ESS }, //  1
	{ "pks1rom0.ic7",            0x0800000, 0x91f151fc, BRF_PRG | BRF_ESS }, //  2
	{ "pks1rom1.ic8",            0x0800000, 0x8195f981, BRF_PRG | BRF_ESS }, //  3
	{ "pks1rom2.ic9",            0x0800000, 0xfea93ddc, BRF_PRG | BRF_ESS }, //  4
	{ "pks1vera.11s",            0x0080000, 0x4942b588, BRF_PRG | BRF_ESS }, //  5
	{ "pks1wave0.ic2",           0x0800000, 0x3ebd27c3, BRF_SND }, //  6
	{ "pks1wave1.ic1",           0x0800000, 0x07e426b7, BRF_SND }, //  7
};

STD_ROM_PICK(pacapp2)
STD_ROM_FN(pacapp2)

static const S12RomLoad pacapp2Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   6, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   7, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 pacapp2Init()
{
	return S12Init(pacapp2Load, S12_BOOTHACK);
}

struct BurnDriver BurnDrvPacapp2 = {
	"pacapp2", NULL, NULL, NULL, "1999",
	"Paca Paca Passion 2 (Japan, PKS1/VER.A)\0", NULL, "Produce / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_ACTION, 0,
	NULL, pacapp2RomInfo, pacapp2RomName, NULL, NULL, NULL, NULL, Pacapp2InputInfo, Namcos12_Pacapp2DIPInfo,
	pacapp2Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Mr. Driller (US, DRI3/VER.A2)

static struct BurnRomInfo mrdrillrRomDesc[] = {
	{ "dri3vera2.2l",            0x0200000, 0x36b9eeab, BRF_PRG | BRF_ESS }, //  0
	{ "dri3vera2.2p",            0x0200000, 0x811c00d5, BRF_PRG | BRF_ESS }, //  1
	{ "dri1rom0l.6",             0x0400000, 0x021bb2fa, BRF_PRG | BRF_ESS }, //  2
	{ "dri1rom0u.9",             0x0400000, 0x5aae85ea, BRF_PRG | BRF_ESS }, //  3
	{ "dri1vera.11s",            0x0080000, 0x33ea9c0e, BRF_PRG | BRF_ESS }, //  4
	{ "dri1wave0.5",             0x0800000, 0x32928df1, BRF_SND }, //  5
};

STD_ROM_PICK(mrdrillr)
STD_ROM_FN(mrdrillr)

static const S12RomLoad mrdrillrLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   5, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 mrdrillrInit()
{
	return S12Init(mrdrillrLoad, S12_BOOTHACK);
}

struct BurnDriver BurnDrvMrdrillr = {
	"mrdrillr", NULL, NULL, NULL, "1999",
	"Mr. Driller (US, DRI3/VER.A2)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, mrdrillrRomInfo, mrdrillrRomName, NULL, NULL, NULL, NULL, MrdrillrInputInfo, Lbgrande_MrdrillrDIPInfo,
	mrdrillrInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Mr. Driller (Japan, DRI1/VER.A2)

static struct BurnRomInfo mrdrillrja2RomDesc[] = {
	{ "dri1vera2.2l",            0x0200000, 0x751ca21d, BRF_PRG | BRF_ESS }, //  0
	{ "dri1vera2.2p",            0x0200000, 0x2a2b0704, BRF_PRG | BRF_ESS }, //  1
	{ "dri1rom0l.6",             0x0400000, 0x021bb2fa, BRF_PRG | BRF_ESS }, //  2
	{ "dri1rom0u.9",             0x0400000, 0x5aae85ea, BRF_PRG | BRF_ESS }, //  3
	{ "dri1vera.11s",            0x0080000, 0x33ea9c0e, BRF_PRG | BRF_ESS }, //  4
	{ "dri1wave0.5",             0x0800000, 0x32928df1, BRF_SND }, //  5
};

STD_ROM_PICK(mrdrillrja2)
STD_ROM_FN(mrdrillrja2)

static const S12RomLoad mrdrillrja2Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0400000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0400000 },
	{   4, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   5, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 mrdrillrja2Init()
{
	return S12Init(mrdrillrja2Load, S12_BOOTHACK);
}

struct BurnDriver BurnDrvMrdrillrja2 = {
	"mrdrillrja2", "mrdrillr", NULL, NULL, "1999",
	"Mr. Driller (Japan, DRI1/VER.A2)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, mrdrillrja2RomInfo, mrdrillrja2RomName, NULL, NULL, NULL, NULL, MrdrillrInputInfo, Lbgrande_MrdrillrDIPInfo,
	mrdrillrja2Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Kaiun Quiz (Japan, KW1/VER.A)

static struct BurnRomInfo kaiunqzRomDesc[] = {
	{ "kw1vera.2l",              0x0200000, 0xfd1d2324, BRF_PRG | BRF_ESS }, //  0
	{ "kw1vera.2p",              0x0200000, 0xd8bdea6b, BRF_PRG | BRF_ESS }, //  1
	{ "kw1rom0l.12",             0x0800000, 0xe0768f0b, BRF_PRG | BRF_ESS }, //  2
	{ "kw1rom0u.11",             0x0800000, 0x04101a16, BRF_PRG | BRF_ESS }, //  3
	{ "kw1rom1l.10",             0x0800000, 0x6a4edfa6, BRF_PRG | BRF_ESS }, //  4
	{ "kw1rom1u.9",              0x0800000, 0xe6150b0d, BRF_PRG | BRF_ESS }, //  5
	{ "kw1rom2l.7",              0x0800000, 0x21c376e4, BRF_PRG | BRF_ESS }, //  6
	{ "kw1rom2u.8",              0x0800000, 0xd850c222, BRF_PRG | BRF_ESS }, //  7
	{ "kw1vera.11s",             0x0080000, 0xd863fafa, BRF_PRG | BRF_ESS }, //  8
	{ "kw1wave0.2",              0x0800000, 0x060e52ae, BRF_SND }, //  9
};

STD_ROM_PICK(kaiunqz)
STD_ROM_FN(kaiunqz)

static const S12RomLoad kaiunqzLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0800000 },
	{   5, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0800000 },
	{   6, S12_BANKROM, 0x2000000, S12_LOAD16_BYTE, 0x0800000 },
	{   7, S12_BANKROM, 0x2000001, S12_LOAD16_BYTE, 0x0800000 },
	{   8, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   9, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 kaiunqzInit()
{
	return S12Init(kaiunqzLoad, S12_ALTBANK);
}

struct BurnDriver BurnDrvKaiunqz = {
	"kaiunqz", NULL, NULL, NULL, "1999",
	"Kaiun Quiz (Japan, KW1/VER.A)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_QUIZ, 0,
	NULL, kaiunqzRomInfo, kaiunqzRomName, NULL, NULL, NULL, NULL, MdhorseInputInfo, Namcos12_MdhorseDIPInfo,
	kaiunqzInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Paca Paca Passion Special (Japan, PSP1/VER.A)

static struct BurnRomInfo pacappspRomDesc[] = {
	{ "psp1vera.2l",             0x0200000, 0x4b6943af, BRF_PRG | BRF_ESS }, //  0
	{ "psp1vera.2p",             0x0200000, 0x91397f04, BRF_PRG | BRF_ESS }, //  1
	{ "psp1rom0.ic7",            0x0800000, 0x7c26ff47, BRF_PRG | BRF_ESS }, //  2
	{ "psp1rom1.ic8",            0x0800000, 0x4b764fc3, BRF_PRG | BRF_ESS }, //  3
	{ "psp1rom2.ic9",            0x0800000, 0xa3fa6730, BRF_PRG | BRF_ESS }, //  4
	{ "psp1vera.11s",            0x0080000, 0x47b9ccab, BRF_PRG | BRF_ESS }, //  5
	{ "psp1wave0.ic2",           0x0800000, 0x44b9a327, BRF_SND }, //  6
	{ "psp1wave1.ic1",           0x0800000, 0xc045b09c, BRF_SND }, //  7
};

STD_ROM_PICK(pacappsp)
STD_ROM_FN(pacappsp)

static const S12RomLoad pacappspLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD, 0x0800000 },
	{   5, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   6, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   7, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 pacappspInit()
{
	return S12Init(pacappspLoad, S12_BOOTHACK);
}

struct BurnDriver BurnDrvPacappsp = {
	"pacappsp", NULL, NULL, NULL, "1999",
	"Paca Paca Passion Special (Japan, PSP1/VER.A)\0", NULL, "Produce / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_ACTION, 0,
	NULL, pacappspRomInfo, pacappspRomName, NULL, NULL, NULL, NULL, Pacapp2InputInfo, Namcos12_Pacapp2DIPInfo,
	pacappspInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Aqua Rush (Japan, AQ1/VER.A1)

static struct BurnRomInfo aquarushRomDesc[] = {
	{ "aq1vera.2l",              0x0200000, 0x91eb9258, BRF_PRG | BRF_ESS }, //  0
	{ "aq1vera.2p",              0x0200000, 0xa92f21aa, BRF_PRG | BRF_ESS }, //  1
	{ "aq1rom0.7",               0x0800000, 0x3e64dd33, BRF_PRG | BRF_ESS }, //  2
	{ "aq1rom1.8",               0x0800000, 0xe4d415cf, BRF_PRG | BRF_ESS }, //  3
	{ "aq1vera.11s",             0x0080000, 0x78277e02, BRF_PRG | BRF_ESS }, //  4
	{ "aq1wave0.2",              0x0800000, 0x0cf7278d, BRF_SND }, //  5
};

STD_ROM_PICK(aquarush)
STD_ROM_FN(aquarush)

static const S12RomLoad aquarushLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD, 0x0800000 },
	{   3, S12_BANKROM, 0x0800000, S12_LOAD, 0x0800000 },
	{   4, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{   5, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 aquarushInit()
{
	return S12Init(aquarushLoad, 0);
}

struct BurnDriver BurnDrvAquarush = {
	"aquarush", NULL, NULL, NULL, "1999",
	"Aqua Rush (Japan, AQ1/VER.A1)\0", NULL, "Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, aquarushRomInfo, aquarushRomName, NULL, NULL, NULL, NULL, Namcos12InputInfo, Lbgrande_Namcos12DIPInfo,
	aquarushInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Golgo 13 (Japan, GLG1/VER.A)

static struct BurnRomInfo golgo13RomDesc[] = {
	{ "glg1vera.2l",             0x0200000, 0xaa15abfe, BRF_PRG | BRF_ESS }, //  0
	{ "glg1vera.2p",             0x0200000, 0x37a4cf90, BRF_PRG | BRF_ESS }, //  1
	{ "glg1rom0l.10",            0x0800000, 0x2837524e, BRF_PRG | BRF_ESS }, //  2
	{ "glg1rom0u.14",            0x0800000, 0x4482deff, BRF_PRG | BRF_ESS }, //  3
	{ "glg1rom1l.11",            0x0800000, 0x080f3550, BRF_PRG | BRF_ESS }, //  4
	{ "glg1rom1u.15",            0x0800000, 0xb49e8613, BRF_PRG | BRF_ESS }, //  5
	{ "glg1rom2l.12",            0x0800000, 0xe1a79a87, BRF_PRG | BRF_ESS }, //  6
	{ "glg1rom2u.16",            0x0800000, 0xcda22852, BRF_PRG | BRF_ESS }, //  7
	{ "glg1fl3l.4",              0x0200000, 0x16ddc2cb, BRF_PRG | BRF_ESS }, //  8
	{ "glg1fl3u.5",              0x0200000, 0xd90d72d1, BRF_PRG | BRF_ESS }, //  9
	{ "glg1fl4l.6",              0x0200000, 0x820d8133, BRF_PRG | BRF_ESS }, // 10
	{ "glg1fl4u.7",              0x0200000, 0x02d78160, BRF_PRG | BRF_ESS }, // 11
	{ "glg1fl5l.8",              0x0200000, 0x090b2508, BRF_PRG | BRF_ESS }, // 12
	{ "glg1fl5u.9",              0x0200000, 0x2231a07c, BRF_PRG | BRF_ESS }, // 13
	{ "glg1vera.11s",            0x0080000, 0x5c33f240, BRF_PRG | BRF_ESS }, // 14
	{ "glg1wave0.1",             0x0800000, 0x672d4f7c, BRF_SND }, // 15
	{ "glg1wave1.13",            0x0800000, 0x480b0a1a, BRF_SND }, // 16
};

STD_ROM_PICK(golgo13)
STD_ROM_FN(golgo13)

static const S12RomLoad golgo13Load[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0800000 },
	{   5, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0800000 },
	{   6, S12_BANKROM, 0x2000000, S12_LOAD16_BYTE, 0x0800000 },
	{   7, S12_BANKROM, 0x2000001, S12_LOAD16_BYTE, 0x0800000 },
	{   8, S12_BANKROM, 0x3000000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x3000001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_BANKROM, 0x3400000, S12_LOAD16_BYTE, 0x0200000 },
	{  11, S12_BANKROM, 0x3400001, S12_LOAD16_BYTE, 0x0200000 },
	{  12, S12_BANKROM, 0x3800000, S12_LOAD16_BYTE, 0x0200000 },
	{  13, S12_BANKROM, 0x3800001, S12_LOAD16_BYTE, 0x0200000 },
	{  14, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  15, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  16, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 golgo13Init()
{
	return S12Init(golgo13Load, S12_BOOTHACK | S12_ALTBANK | S12_ADCGUN);
}

struct BurnDriver BurnDrvGolgo13 = {
	"golgo13", NULL, NULL, NULL, "1999",
	"Golgo 13 (Japan, GLG1/VER.A)\0", NULL, "Eighting / Raizing / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, golgo13RomInfo, golgo13RomName, NULL, NULL, NULL, NULL, Golgo13InputInfo, Golgo13_Golgo13DIPInfo,
	golgo13Init, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Golgo 13 Kiseki no Dandou (Japan, GLS1/VER.A)

static struct BurnRomInfo g13kndRomDesc[] = {
	{ "gls1vera.2e",             0x0200000, 0x904c39a7, BRF_PRG | BRF_ESS }, //  0
	{ "gls1vera.2j",             0x0200000, 0xf8f9d6d2, BRF_PRG | BRF_ESS }, //  1
	{ "gls1rom0l.ic10",          0x0800000, 0x91e04e7e, BRF_PRG | BRF_ESS }, //  2
	{ "gls1rom0u.ic14",          0x0800000, 0x29f67094, BRF_PRG | BRF_ESS }, //  3
	{ "gls1rom1l.ic11",          0x0800000, 0xfc69578f, BRF_PRG | BRF_ESS }, //  4
	{ "gls1rom1u.ic15",          0x0800000, 0xdb46d626, BRF_PRG | BRF_ESS }, //  5
	{ "gls1rom2l.ic12",          0x0800000, 0x707cec76, BRF_PRG | BRF_ESS }, //  6
	{ "gls1rom2u.ic16",          0x0800000, 0x970abad0, BRF_PRG | BRF_ESS }, //  7
	{ "gls1fl3l.ic4",            0x0200000, 0x3a0ffd17, BRF_PRG | BRF_ESS }, //  8
	{ "gls1fl3u.ic5",            0x0200000, 0x565567ff, BRF_PRG | BRF_ESS }, //  9
	{ "gls1fl4l.ic6",            0x0200000, 0xb4591cc0, BRF_PRG | BRF_ESS }, // 10
	{ "gls1fl4u.ic7",            0x0200000, 0x679d545c, BRF_PRG | BRF_ESS }, // 11
	{ "gls1fl5l.ic8",            0x0200000, 0xa5581533, BRF_PRG | BRF_ESS }, // 12
	{ "gls1fl5u.ic9",            0x0200000, 0xa8b6832a, BRF_PRG | BRF_ESS }, // 13
	{ "gls1vera.11s",            0x0080000, 0xa1e68d02, BRF_PRG | BRF_ESS }, // 14
	{ "gls1wave0.ic1",           0x0800000, 0x9de10ef5, BRF_SND }, // 15
	{ "gls1wave1.ic13",          0x0800000, 0x4c92b6bf, BRF_SND }, // 16
};

STD_ROM_PICK(g13knd)
STD_ROM_FN(g13knd)

static const S12RomLoad g13kndLoad[] = {
	{   0, S12_MAINROM, 0x0000000, S12_LOAD16_BYTE, 0x0200000 },
	{   1, S12_MAINROM, 0x0000001, S12_LOAD16_BYTE, 0x0200000 },
	{   2, S12_BANKROM, 0x0000000, S12_LOAD16_BYTE, 0x0800000 },
	{   3, S12_BANKROM, 0x0000001, S12_LOAD16_BYTE, 0x0800000 },
	{   4, S12_BANKROM, 0x1000000, S12_LOAD16_BYTE, 0x0800000 },
	{   5, S12_BANKROM, 0x1000001, S12_LOAD16_BYTE, 0x0800000 },
	{   6, S12_BANKROM, 0x2000000, S12_LOAD16_BYTE, 0x0800000 },
	{   7, S12_BANKROM, 0x2000001, S12_LOAD16_BYTE, 0x0800000 },
	{   8, S12_BANKROM, 0x3000000, S12_LOAD16_BYTE, 0x0200000 },
	{   9, S12_BANKROM, 0x3000001, S12_LOAD16_BYTE, 0x0200000 },
	{  10, S12_BANKROM, 0x3400000, S12_LOAD16_BYTE, 0x0200000 },
	{  11, S12_BANKROM, 0x3400001, S12_LOAD16_BYTE, 0x0200000 },
	{  12, S12_BANKROM, 0x3800000, S12_LOAD16_BYTE, 0x0200000 },
	{  13, S12_BANKROM, 0x3800001, S12_LOAD16_BYTE, 0x0200000 },
	{  14, S12_SUBROM, 0x0000000, S12_LOAD16_WORD_SWAP, 0x0080000 },
	{  15, S12_WAVEROM, 0x0000000, S12_LOAD, 0x0800000 },
	{  16, S12_WAVEROM, 0x0800000, S12_LOAD, 0x0800000 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 g13kndInit()
{
	return S12Init(g13kndLoad, S12_BOOTHACK | S12_ALTBANK | S12_ADCGUN);
}

struct BurnDriver BurnDrvG13knd = {
	"g13knd", NULL, NULL, NULL, "2000",
	"Golgo 13 Kiseki no Dandou (Japan, GLS1/VER.A)\0", NULL, "Eighting / Raizing / Namco", "System 12",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, g13kndRomInfo, g13kndRomName, NULL, NULL, NULL, NULL, Golgo13InputInfo, Golgo13_Golgo13DIPInfo,
	g13kndInit, S12Exit, S12Frame, S12Draw, S12Scan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


