// A module for keeping parents who have no driver in FBA

#include "burnint.h"

static UINT8 ParentReset         = 0;

static struct BurnInputInfo ParentInputList[] = {
	{"Reset"             , BIT_DIGITAL  , &ParentReset        , "reset"     },
};

STDINPUTINFO(Parent)

static INT32 ParentInit()
{
	return 1;
}

static INT32 ParentExit()
{
	return 0;
}

static struct BurnRomInfo EightballactRomDesc[] = {
	{ "8b-dk.5e",           0x01000, 0x166c1c9b, BRF_ESS | BRF_PRG },
	{ "8b-dk.5c",           0x01000, 0x9ec87baa, BRF_ESS | BRF_PRG },
	{ "8b-dk.5b",           0x01000, 0xf836a962, BRF_ESS | BRF_PRG },
	{ "8b-dk.5a",           0x01000, 0xd45866d4, BRF_ESS | BRF_PRG },
	
	{ "8b-dk.3h",           0x00800, 0xa8752c60, BRF_ESS | BRF_PRG },

	{ "8b-dk.3n",           0x00800, 0x44830867, BRF_GRA },
	{ "8b-dk.3p",           0x00800, 0x6148c6f2, BRF_GRA },
	
	{ "8b-dk.7c",           0x00800, 0xe34409f5, BRF_GRA },
	{ "8b-dk.7d",           0x00800, 0xb4dc37ca, BRF_GRA },
	{ "8b-dk.7e",           0x00800, 0x655af8a8, BRF_GRA },
	{ "8b-dk.7f",           0x00800, 0xa29b2763, BRF_GRA },
	
	{ "8b.2e",              0x00100, 0xc7379a12, BRF_GRA },
	{ "8b.2f",              0x00100, 0x116612b4, BRF_GRA },
	{ "8b.2n",              0x00100, 0x30586988, BRF_GRA },
	
	{ "82s147.prm",         0x00200, 0x46e5bc92, BRF_GRA },
	
	{ "pls153h.bin",        0x000eb, 0x00000000, BRF_NODUMP },
};

STD_ROM_PICK(Eightballact)
STD_ROM_FN(Eightballact)

struct BurnDriver BurnDrvEightballact = {
	"8ballact", NULL, NULL, NULL, "1984",
	"Eight Ball Action (DK conversion)\0", "Parent set for working drivers", "Seatongrove UK, Ltd. (Magic Electronics USA license)", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	0, 2, HARDWARE_MISC_PRE90S, GBF_SPORTSMISC, 0,
	NULL, EightballactRomInfo, EightballactRomName, NULL, NULL, NULL, NULL, ParentInputInfo, NULL,
	ParentInit, ParentExit, NULL, NULL, NULL,
	NULL, 0, 256, 224, 4, 3
};

static struct BurnRomInfo BullsdrtRomDesc[] = {
	{ "27128.bin",          0x04000, 0x2729f585, BRF_ESS | BRF_PRG },

	{ "2764_b.bin",         0x02000, 0x49a19aba, BRF_GRA },
	{ "2764_a.bin",         0x02000, 0x361ff09d, BRF_GRA },

	{ "82s147.bin",         0x00200, 0xd841b7e0, BRF_GRA },

	{ "82s153.bin",         0x000eb, 0xff7e0ced, BRF_OPT },
};

STD_ROM_PICK(Bullsdrt)
STD_ROM_FN(Bullsdrt)

struct BurnDriver BurnDrvBullsdrt = {
	"bullsdrt", NULL, NULL, NULL, "1985",
	"Bulls Eye Darts\0", "Parent set for working drivers", "Shinkai Inc. (Magic Electronics Inc. license)", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	0, 2, HARDWARE_MISC_PRE90S, GBF_SPORTSMISC, 0,
	NULL, BullsdrtRomInfo, BullsdrtRomName, NULL, NULL, NULL, NULL, ParentInputInfo, NULL,
	ParentInit, ParentExit, NULL, NULL, NULL,
	NULL, 0, 240, 256, 3, 4
};

// TomCat (prototype)

static struct BurnRomInfo TomcatRomDesc[] = {
	{ "rom1k.bin",          0x08000, 0x5535a1ff, BRF_ESS | BRF_PRG },
	{ "rom2k.bin",          0x08000, 0x021a01d2, BRF_ESS | BRF_PRG },

	{ "136021-105.1l",      0x00100, 0x82fc3eb2, BRF_GRA },
};

STD_ROM_PICK(Tomcat)
STD_ROM_FN(Tomcat)

struct BurnDriver BurnDrvTomcat = {
	"tomcat", NULL, NULL, NULL, "1985",
	"TomCat (prototype)\0", "Parent set for working drivers", "Atari", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_PROTOTYPE, 2, HARDWARE_MISC_PRE90S, GBF_SHOOT | GBF_VECTOR, 0,
	NULL, TomcatRomInfo, TomcatRomName, NULL, NULL, NULL, NULL, ParentInputInfo, NULL,
	ParentInit, ParentExit, NULL, NULL, NULL,
	NULL, 0, 640, 480, 4, 3
};
