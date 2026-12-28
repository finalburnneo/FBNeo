// FinalBurn Neo Century CVS System driver module
// Based on MAME driver by Mike Coates and Couriersud

#include "tiles_generic.h"
#include "s2650_intf.h"
#include "s2636.h"
#include "tms5110.h"
#include "dac.h"
#include "stream.h"
#include "burn_pal.h"
#include "bitswap.h"

static UINT8 *AllMem;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *MemEnd;
static UINT8 *DrvMainROM;
static UINT8 *DrvSndROM;
static UINT8 *DrvSpeechROM;
static UINT8 *DrvSpeechData;
static UINT8 *DrvGfxROM;
static UINT8 *DrvGfxExp[2];
static UINT8 *DrvColPROM;
static UINT8 *DrvColTable;
static UINT8 *DrvBgCollision;
static UINT8 *DrvMainRAM;
static UINT8 *DrvVidRAM;
static UINT8 *DrvColRAM;
static UINT8 *DrvPalRAM;
static UINT8 *DrvPalBuf;
static UINT8 *DrvChrRAM;
static UINT8 *DrvBulletRAM;
static UINT8 *DrvSndRAM;

static UINT32 *DrvPalette;
static UINT8 DrvRecalc;

static UINT8 character_banking_mode;
static UINT16 character_ram_page;
static UINT8 scroll_reg;
static UINT8 collision;
static UINT8 stars_on;
static UINT16 stars_scroll;
static UINT8 audio_command;
static UINT8 protection_counter;
static UINT32 speech_bit_address;
static UINT8 speech_ctl[3];
static UINT8 dac_4bit[4];
static INT32 sense_clock;
static INT32 vblank;

static INT32 chars_dirty;

struct star_t { UINT16 x; UINT16 y; };
#define MAX_STARS	0x800
static star_t stars[MAX_STARS];
static INT32 total_stars;

struct tone_t { INT32 enable; INT32 clock; INT32 count; INT32 signal; };
static tone_t tones[3];
static INT32 tone_halved;
static Stream stream; // for the tones
#define TONE_RATE	48000

enum { PROT_NONE = 0, PROT_SUPERBIK, PROT_RAIDERS, PROT_HERO, PROT_HUNCHOLY };
static INT32 protection;

static INT32 nExtraCycles[3];

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[8];
static UINT8 DrvJoy4[8];
static UINT8 DrvDips[2];
static UINT8 DrvInputs[4];
static UINT8 DrvReset;

static struct BurnInputInfo CosmosInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 3,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 0,	"p1 start"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy2 + 5,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy2 + 4,	"p1 right"	},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 1"	},
	{"P1 Button 2",		BIT_DIGITAL,	DrvJoy2 + 1,	"p1 fire 2"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 2,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy1 + 1,	"p2 start"	},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy2 + 3,	"p2 left"	},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 right"	},
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy1 + 4,	"p2 fire 1"	},
	{"P2 Button 2",		BIT_DIGITAL,	DrvJoy2 + 0,	"p2 fire 2"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Cosmos)

static struct BurnInputInfo DarkwarInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 3,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 0,	"p1 start"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy2 + 5,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy2 + 4,	"p1 right"	},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 1"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 2,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy1 + 1,	"p2 start"	},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy2 + 3,	"p2 left"	},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 right"	},
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy1 + 4,	"p2 fire 1"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Darkwar)

static struct BurnInputInfo HunchbakInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 3,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 0,	"p1 start"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy2 + 5,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy2 + 4,	"p1 right"	},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 1"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 2,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy1 + 1,	"p2 start"	},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy2 + 3,	"p2 left"	},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 right"	},
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy1 + 4,	"p2 fire 1"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy3 + 0,	"service"	},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Hunchbak)

static struct BurnInputInfo LoggerInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 3,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 0,	"p1 start"	},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy4 + 4,	"p1 up"		},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy4 + 5,	"p1 down"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy2 + 5,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy2 + 4,	"p1 right"	},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 1"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 2,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy1 + 1,	"p2 start"	},
	{"P2 Up",			BIT_DIGITAL,	DrvJoy4 + 2,	"p2 up"		},
	{"P2 Down",			BIT_DIGITAL,	DrvJoy4 + 3,	"p2 down"	},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy2 + 3,	"p2 left"	},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 right"	},
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy1 + 4,	"p2 fire 1"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy3 + 0,	"service"	},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Logger)

static struct BurnInputInfo SuperbikInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 3,	"p1 coin"	},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 0,	"p1 start"	},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy4 + 4,	"p1 up"		},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy4 + 5,	"p1 down"	},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy2 + 5,	"p1 left"	},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy2 + 4,	"p1 right"	},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 1"	},
	{"P1 Button 2",		BIT_DIGITAL,	DrvJoy2 + 1,	"p1 fire 2"	},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 2,	"p2 coin"	},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy1 + 1,	"p2 start"	},
	{"P2 Up",			BIT_DIGITAL,	DrvJoy4 + 2,	"p2 up"		},
	{"P2 Down",			BIT_DIGITAL,	DrvJoy4 + 3,	"p2 down"	},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy2 + 3,	"p2 left"	},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 right"	},
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy1 + 4,	"p2 fire 1"	},
	{"P2 Button 2",		BIT_DIGITAL,	DrvJoy2 + 0,	"p2 fire 2"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",			BIT_DIGITAL,	DrvJoy3 + 0,	"service"	},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Superbik)

static struct BurnDIPInfo CosmosDIPList[]=
{
	DIP_OFFSET(0x0d)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x0c, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x0c, 0x0c, "10k Only"				},
	{0x01, 0x01, 0x0c, 0x08, "20k Only"				},
	{0x01, 0x01, 0x0c, 0x04, "30k Only"				},
	{0x01, 0x01, 0x0c, 0x00, "40k Only"				},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Cosmos)

static struct BurnDIPInfo DarkwarDIPList[]=
{
	DIP_OFFSET(0x0b)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x00, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Darkwar)

static struct BurnDIPInfo SpacefrtDIPList[]=
{
	DIP_OFFSET(0x0d)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x0c, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x0c, 0x0c, "100k Only"			},
	{0x01, 0x01, 0x0c, 0x08, "150k Only"			},
	{0x01, 0x01, 0x0c, 0x04, "200k Only"			},
	{0x01, 0x01, 0x0c, 0x00, "None"					},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Spacefrt)

static struct BurnDIPInfo EightballDIPList[]=
{
	DIP_OFFSET(0x10)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x0f, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    2, "Meter Pulses"			},
	{0x00, 0x01, 0x20, 0x00, "2"					},
	{0x00, 0x01, 0x20, 0x20, "5"					},

	{0   , 0xfe, 0   ,    2, "Registration"			},
	{0x01, 0x01, 0x01, 0x00, "Off"					},
	{0x01, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Registration Length"	},
	{0x01, 0x01, 0x02, 0x02, "3"					},
	{0x01, 0x01, 0x02, 0x00, "10"					},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x0c, 0x0c, "10k Only"				},
	{0x01, 0x01, 0x0c, 0x08, "20k Only"				},
	{0x01, 0x01, 0x0c, 0x04, "40k Only"				},
	{0x01, 0x01, 0x0c, 0x00, "80k Only"				},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},

	{0   , 0xfe, 0   ,    2, "Colors"				},
	{0x01, 0x01, 0x20, 0x00, "Palette 1"			},
	{0x01, 0x01, 0x20, 0x20, "Palette 2"			},
};

STDDIPINFO(Eightball)

static struct BurnDIPInfo LoggerDIPList[]=
{
	DIP_OFFSET(0x10)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x0f, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    2, "Meter Pulses"			},
	{0x00, 0x01, 0x20, 0x00, "2"					},
	{0x00, 0x01, 0x20, 0x20, "5"					},

	{0   , 0xfe, 0   ,    2, "Registration"			},
	{0x01, 0x01, 0x01, 0x00, "Off"					},
	{0x01, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Registration Length"	},
	{0x01, 0x01, 0x02, 0x02, "3"					},
	{0x01, 0x01, 0x02, 0x00, "10"					},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x0c, 0x0c, "10k Only"				},
	{0x01, 0x01, 0x0c, 0x08, "20k Only"				},
	{0x01, 0x01, 0x0c, 0x04, "40k Only"				},
	{0x01, 0x01, 0x0c, 0x00, "80k Only"				},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Logger)

static struct BurnDIPInfo DazzlerDIPList[]=
{
	DIP_OFFSET(0x10)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x0f, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    2, "Meter Pulses"			},
	{0x00, 0x01, 0x20, 0x00, "2"					},
	{0x00, 0x01, 0x20, 0x20, "5"					},

	{0   , 0xfe, 0   ,    2, "Registration"			},
	{0x01, 0x01, 0x01, 0x00, "Off"					},
	{0x01, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Registration Length"	},
	{0x01, 0x01, 0x02, 0x02, "3"					},
	{0x01, 0x01, 0x02, 0x00, "10"					},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x0c, 0x0c, "10k Only"				},
	{0x01, 0x01, 0x0c, 0x04, "20k Only"				},
	{0x01, 0x01, 0x0c, 0x08, "40k Only"				},
	{0x01, 0x01, 0x0c, 0x00, "80k Only"				},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Dazzler)

static struct BurnDIPInfo RadarzonDIPList[]=
{
	DIP_OFFSET(0x10)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x0f, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    2, "Meter Pulses"			},
	{0x00, 0x01, 0x20, 0x00, "2"					},
	{0x00, 0x01, 0x20, 0x20, "5"					},

	{0   , 0xfe, 0   ,    2, "Registration"			},
	{0x01, 0x01, 0x01, 0x00, "Off"					},
	{0x01, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Registration Length"	},
	{0x01, 0x01, 0x02, 0x02, "3"					},
	{0x01, 0x01, 0x02, 0x00, "10"					},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x0c, 0x0c, "100k Only"			},
	{0x01, 0x01, 0x0c, 0x04, "200k Only"			},
	{0x01, 0x01, 0x0c, 0x08, "400k Only"			},
	{0x01, 0x01, 0x0c, 0x00, "800k Only"			},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Radarzon)

static struct BurnDIPInfo DiggercDIPList[]=
{
	DIP_OFFSET(0x10)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x0f, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    2, "Meter Pulses"			},
	{0x00, 0x01, 0x20, 0x00, "2"					},
	{0x00, 0x01, 0x20, 0x20, "5"					},

	{0   , 0xfe, 0   ,    2, "Registration"			},
	{0x01, 0x01, 0x01, 0x00, "Off"					},
	{0x01, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Registration Length"	},
	{0x01, 0x01, 0x02, 0x02, "3"					},
	{0x01, 0x01, 0x02, 0x00, "10"					},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x0c, 0x0c, "50k Only"				},
	{0x01, 0x01, 0x0c, 0x04, "100k Only"			},
	{0x01, 0x01, 0x0c, 0x08, "150k Only"			},
	{0x01, 0x01, 0x0c, 0x00, "200k Only"			},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Diggerc)

static struct BurnDIPInfo HeartatkDIPList[]=
{
	DIP_OFFSET(0x12)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x03, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    2, "Meter Pulses"			},
	{0x00, 0x01, 0x20, 0x00, "2"					},
	{0x00, 0x01, 0x20, 0x20, "5"					},

	{0   , 0xfe, 0   ,    2, "Registration"			},
	{0x01, 0x01, 0x01, 0x00, "Off"					},
	{0x01, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Registration Length"	},
	{0x01, 0x01, 0x02, 0x02, "3"					},
	{0x01, 0x01, 0x02, 0x00, "10"					},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Heartatk)

static struct BurnDIPInfo HunchbakDIPList[]=
{
	DIP_OFFSET(0x0c)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x0f, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Lives"				},
	{0x00, 0x01, 0x10, 0x00, "3"					},
	{0x00, 0x01, 0x10, 0x10, "5"					},

	{0   , 0xfe, 0   ,    2, "Meter Pulses"			},
	{0x00, 0x01, 0x20, 0x00, "2"					},
	{0x00, 0x01, 0x20, 0x20, "5"					},

	{0   , 0xfe, 0   ,    2, "Registration"			},
	{0x01, 0x01, 0x01, 0x00, "Off"					},
	{0x01, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Registration Length"	},
	{0x01, 0x01, 0x02, 0x02, "3"					},
	{0x01, 0x01, 0x02, 0x00, "10"					},

	{0   , 0xfe, 0   ,    4, "Bonus Life"			},
	{0x01, 0x01, 0x0c, 0x0c, "10k Only"				},
	{0x01, 0x01, 0x0c, 0x04, "20k Only"				},
	{0x01, 0x01, 0x0c, 0x08, "40k Only"				},
	{0x01, 0x01, 0x0c, 0x00, "80k Only"				},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Hunchbak)

static struct BurnDIPInfo RaidersDIPList[]=
{
	DIP_OFFSET(0x12)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x03, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Meter Pulses"			},
	{0x00, 0x01, 0x20, 0x00, "2"					},
	{0x00, 0x01, 0x20, 0x20, "5"					},

	{0   , 0xfe, 0   ,    2, "Registration"			},
	{0x01, 0x01, 0x01, 0x00, "Off"					},
	{0x01, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Registration Length"	},
	{0x01, 0x01, 0x02, 0x02, "3"					},
	{0x01, 0x01, 0x02, 0x00, "10"					},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Raiders)

static struct BurnDIPInfo HeroDIPList[]=
{
	DIP_OFFSET(0x10)
	{0x00, 0xff, 0xff, 0x0c, NULL					},
	{0x01, 0xff, 0xff, 0x03, NULL					},

	{0   , 0xfe, 0   ,    4, "Coin A"				},
	{0x00, 0x01, 0x03, 0x03, "4 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x01, "3 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x02, "2 Coins 1 Credits"	},
	{0x00, 0x01, 0x03, 0x00, "1 Coin  1 Credits"	},

	{0   , 0xfe, 0   ,    4, "Coin B"				},
	{0x00, 0x01, 0x0c, 0x0c, "1 Coin  2 Credits"	},
	{0x00, 0x01, 0x0c, 0x04, "1 Coin  3 Credits"	},
	{0x00, 0x01, 0x0c, 0x08, "1 Coin  4 Credits"	},
	{0x00, 0x01, 0x0c, 0x00, "1 Coin  5 Credits"	},

	{0   , 0xfe, 0   ,    2, "Meter Pulses"			},
	{0x00, 0x01, 0x20, 0x00, "2"					},
	{0x00, 0x01, 0x20, 0x20, "5"					},

	{0   , 0xfe, 0   ,    2, "Registration"			},
	{0x01, 0x01, 0x01, 0x00, "Off"					},
	{0x01, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Registration Length"	},
	{0x01, 0x01, 0x02, 0x02, "3"					},
	{0x01, 0x01, 0x02, 0x00, "10"					},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x01, 0x01, 0x10, 0x00, "Upright"				},
	{0x01, 0x01, 0x10, 0x10, "Cocktail"				},
};

STDDIPINFO(Hero)

// The system RAM appears in all four 8k pages, as do the devices below it. The flag
// output of the main cpu selects which set of them is visible.
static void main_write(UINT16 address, UINT8 data)
{
	if (protection == PROT_RAIDERS && (address & 0x2000)) return; // not mirrored here

	address &= 0x1fff;
	if (address < 0x1400 || address > 0x1bff) return;

	if (address >= 0x1800) {
		if (s2650GetFlag()) {
			DrvVidRAM[address & 0x3ff] = data;
		} else {
			DrvColRAM[address & 0x3ff] = data;
		}
		return;
	}

	INT32 bank = (address >> 8) & 3;

	if (s2650GetFlag()) {
		if (bank == 0) {
			DrvPalRAM[address & 0x0f] = data;
		} else {
			DrvChrRAM[((3 - bank) * 0x800) | 0x400 | character_ram_page | (address & 0xff)] = data;
			chars_dirty = 1;
		}
	} else {
		if (bank == 0) {
			DrvBulletRAM[address & 0xff] = data;
		} else {
			s2636_write(3 - bank, address & 0xff, data);
		}
	}
}

static UINT8 protection_read(UINT16 address)
{
	switch (protection)
	{
		case PROT_SUPERBIK:
			if (address == 0x73f1 || address == 0x73f2) {
				protection_counter++;
				return ((protection_counter & 0x0f) == 0x02) ? 0 : 0xff;
			}
		break;

		case PROT_HERO:
			switch (address) {
				case 0x73f0: return 0xff;
				case 0x73f1: return 0x00;
				case 0x73f2: return 0x7e; // has to match the 73f0 read
				case 0x73f9: return 0x00;
				case 0x73fe: return 0xff;
			}
		break;

		case PROT_HUNCHOLY:
			if (address == 0x6ff1) return 0;
			if (address == 0x6ff2) {
				protection_counter++;
				return ((protection_counter & 0x0f) == 0x01) ? 0 : 0xff;
			}
		break;
	}

	return DrvMainROM[address];
}

static UINT8 main_read(UINT16 address)
{
	if ((address & 0x1fff) < 0x1400) return protection_read(address);

	if (protection == PROT_RAIDERS && (address & 0x2000)) return 0; // not mirrored here

	address &= 0x1fff;
	if (address > 0x1bff) return 0;

	if (address >= 0x1800) {
		return s2650GetFlag() ? DrvVidRAM[address & 0x3ff] : DrvColRAM[address & 0x3ff];
	}

	INT32 bank = (address >> 8) & 3;

	if (s2650GetFlag()) {
		if (bank == 0) return DrvPalRAM[address & 0x0f];

		return DrvChrRAM[((3 - bank) * 0x800) | 0x400 | character_ram_page | (address & 0xff)];
	}

	if (bank == 0) return DrvBulletRAM[address & 0xff];

	return s2636_read(3 - bank, address & 0xff);
}

// bring the sound & speech cpus up to the main cpu's time, call with the main cpu open
static void sync_sound()
{
	INT32 cycles = s2650TotalCycles() / 2; // they run at half the speed of the main cpu

	for (INT32 i = 1; i < 3; i++) {
		s2650Run(i, cycles - s2650TotalCycles(i));
	}
}

static void audio_command_write(UINT8 data)
{
	sync_sound(); // commands can be replaced within 42 cycles (cosmos, first coin)

	// rising edge of bit 7 interrupts the audio cpu
	if (~audio_command & data & 0x80) {
		s2650SetIRQLine(1, 0, CPU_IRQSTATUS_HOLD);
	}

	audio_command = data;
}

static void main_write_port(UINT16 port, UINT8 data)
{
	switch (port)
	{
		case S2650_CTRL_PORT:
			audio_command_write(data);
		return;

		case S2650_DATA_PORT:
			stars_on = data & 0x01;
			// bits 4,5: lamps, others: background shading & screen rotate (not emulated)
		return;
	}

	if (port < 0x100) scroll_reg = 255 - data;
}

static UINT8 main_read_port(UINT16 port)
{
	switch (port)
	{
		case S2650_CTRL_PORT:
			return collision;

		case S2650_DATA_PORT:
			collision = 0;
			return 0;

		case S2650_SENSE_PORT:
			return vblank ? 0x80 : 0;
	}

	// the upper bits of the address latch the character bank settings
	character_banking_mode = (port >> 4) & 0x03;
	character_ram_page = (port << 2) & 0x300;

	switch (port & 0x0f)
	{
		case 0x00: return DrvInputs[0];
		case 0x02: return DrvInputs[1];
		case 0x03: return DrvInputs[2];
		case 0x04: return DrvInputs[3];
		case 0x06: return DrvDips[1];
		case 0x07: return DrvDips[0];
	}

	return 0;
}

// R/C oscillator connected to the sense input of both sound cpus, measured 380Hz
#define SENSE_PERIOD	(14318181 / 16 / 380)

static UINT8 sound_read_port(UINT16 port)
{
	if (port == S2650_SENSE_PORT) {
		return (((sense_clock + s2650TotalCycles()) % SENSE_PERIOD) < (SENSE_PERIOD / 2)) ? 0x80 : 0;
	}

	return 0;
}

static void tone_set_state(INT32 which, INT32 state)
{
	if (tones[which].enable == state) return;

	stream.update();
	tones[which].enable = state;
	tones[which].count = 0;
	tones[which].signal = 1;
}

static void tone_set_clock(INT32 which, INT32 clock)
{
	if (tones[which].clock == clock) return;

	stream.update();
	tones[which].clock = clock;
	tones[which].count = 0;
	tones[which].signal = 1;
}

static void tone_update(INT16 **streams, INT32 samples)
{
	INT16 *output = streams[0];

	for (INT32 s = 0; s < samples; s++)
	{
		INT32 mix = 0;

		for (INT32 i = 0; i < 3; i++)
		{
			tone_t *t = &tones[i];
			if (t->enable == 0 || t->clock == 0) continue;

			INT32 level = (i == 2) ? (tone_halved ? 2048 : 4096) : 8192;
			mix += t->signal * level;

			t->count -= t->clock;
			while (t->count < 0) {
				t->count += TONE_RATE / 2;
				t->signal = -t->signal;
			}
		}

		output[s] = mix;
	}
}

static void sound_write(UINT16 address, UINT8 data)
{
	switch (address)
	{
		case 0x1840:
			DACWrite(0, data);
			tone_set_clock(2, data * 4); // also goes to the 8038 oscillator
		return;

		case 0x1880:
		case 0x1881:
		case 0x1882:
		case 0x1883:
			dac_4bit[address & 3] = data >> 7;
			DACWrite(1, (dac_4bit[0] | (dac_4bit[1] << 1) | (dac_4bit[2] << 2) | (dac_4bit[3] << 3)) * 0x11);
		return;

		// These trigger discrete circuits, the tones are placeholders for them!
		case 0x1884: // 8038 enable
			tone_set_state(2, data & 1);
		return;

		case 0x1885: // halves the 8038 amplitude
			if (tone_halved != (data & 1)) {
				stream.update();
				tone_halved = data & 1;
			}
		return;

		case 0x1886:
			tone_set_state(0, data & 1);
		return;

		case 0x1887:
			tone_set_state(1, data & 1);
		return;
	}
}

static UINT8 sound_read(UINT16 address)
{
	if (address == 0x1800) return audio_command;

	return 0;
}

static void speech_write(UINT16 address, UINT8 data)
{
	switch (address)
	{
		case 0x1d00:
			speech_bit_address = (speech_bit_address & 0xf800) | (data << 3);
		return;

		case 0x1d40:
			speech_bit_address = (speech_bit_address & 0x07ff) | ((data << 11) & 0xf800);
		return;

		case 0x1ddc:
		case 0x1ddd:
		case 0x1dde:
			speech_ctl[address - 0x1ddc] = (~data >> 7) & 1;
			tms5110_CTL_set((speech_ctl[1] << 1) | (speech_ctl[2] << 2) | (speech_ctl[1] << 3));
		return;

		case 0x1ddf:
			tms5110_PDC_set((~data >> 7) & 1);
		return;
	}
}

static UINT8 speech_read(UINT16 address)
{
	if (address == 0x1d80) {
		// bit 7 is the tms5100 status (active low)
		return ((tms5110_ctl_read() ^ 1) << 7) | (audio_command & 0x7f);
	}

	return 0;
}

static INT32 speech_read_bit()
{
	speech_bit_address &= 0x7fff; // 0x1000 bytes

	INT32 ret = (DrvSpeechData[speech_bit_address >> 3] >> (speech_bit_address & 7)) & 1;
	speech_bit_address++;

	return ret;
}

static INT32 irq_callback(INT32)
{
	return 0x03; // vector
}

static tilemap_callback( bg )
{
	static const INT32 ram_char_start[4] = { 0xe0, 0xc0, 0x100, 0x80 };

	INT32 code = DrvVidRAM[offs];

	TILE_SET_INFO((code < ram_char_start[character_banking_mode]) ? 0 : 1, code, DrvColRAM[offs], 0);
}

static INT32 DrvDoReset()
{
	memset (AllRam, 0, RamEnd - AllRam);
	memset (DrvChrRAM, 0xff, 0x1800); // cosmos needs this for the title screen

	for (INT32 i = 0; i < 3; i++) {
		s2650Reset(i);
	}

	s2636_reset();
	tms5110_reset();
	DACReset();

	memset (tones, 0, sizeof(tones));
	tones[0].clock = 600;
	tones[1].clock = 150;
	tone_halved = 0;

	character_banking_mode = 0;
	character_ram_page = 0;
	scroll_reg = 0;
	collision = 0;
	stars_on = 0;
	stars_scroll = 0;
	audio_command = 0;
	protection_counter = 0;
	speech_bit_address = 0;
	memset (speech_ctl, 0, sizeof(speech_ctl));
	memset (dac_4bit, 0, sizeof(dac_4bit));
	sense_clock = 0;
	vblank = 0;
	chars_dirty = 1;

	memset (nExtraCycles, 0, sizeof(nExtraCycles));

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvMainROM			= Next; Next += 0x008000;
	DrvSndROM			= Next; Next += 0x001000;
	DrvSpeechROM		= Next; Next += 0x000800;
	DrvSpeechData		= Next; Next += 0x001000;

	DrvGfxROM			= Next; Next += 0x001800;
	DrvGfxExp[0]		= Next; Next += 0x004000;
	DrvGfxExp[1]		= Next; Next += 0x004000;

	DrvColPROM			= Next; Next += 0x000820;
	DrvColTable			= Next; Next += 0x000800;
	DrvBgCollision		= Next; Next += 240 * 248;

	DrvPalette			= (UINT32*)Next; Next += 0x0010 * sizeof(UINT32);

	AllRam				= Next;

	DrvMainRAM			= Next; Next += 0x000400;
	DrvVidRAM			= Next; Next += 0x000400;
	DrvColRAM			= Next; Next += 0x000400;
	DrvPalRAM			= Next; Next += 0x000010;
	DrvPalBuf			= Next; Next += 0x000010;
	DrvChrRAM			= Next; Next += 0x001800;
	DrvBulletRAM		= Next; Next += 0x000100;
	DrvSndRAM			= Next; Next += 0x000100;

	RamEnd				= Next;

	MemEnd				= Next;

	return 0;
}

static void DrvGfxDecode(UINT8 *src, UINT8 *dst)
{
	INT32 Plane[3]  = { 0, 0x0800*8, 0x1000*8 };
	INT32 XOffs[8]  = { STEP8(0,1) };
	INT32 YOffs[8]  = { STEP8(0,8) };

	GfxDecode(0x0100, 3, 8, 8, Plane, XOffs, YOffs, 0x040, src, dst);
}

static void DrvColTableInit()
{
	for (INT32 attr = 0; attr < 0x100; attr++)
	{
		// which bitplanes collide with the sprites & bullets
		INT32 mask = 0;
		if (attr & 0x80)				mask = 6;
		else if ((attr & 0x03) == 0x03)	mask = 4;
		else if ((attr & 0x01) == 0x00)	mask = 2;

		for (INT32 i = 0; i < 8; i++)
		{
			UINT8 color = BITSWAP08(DrvColPROM[(i << 8) | attr] & 0x07, 7, 6, 5, 4, 3, 0, 1, 2);

			DrvColTable[(attr << 3) | i] = color | ((i & mask) ? 0x80 : 0);
		}
	}
}

static void StarsInit()
{
	UINT32 generator = 0;
	total_stars = 0;

	for (INT32 y = 0; y < 256; y++)
	{
		for (INT32 x = 0; x < 480; x++)
		{
			generator <<= 1;
			generator |= BIT(~generator, 17) ^ BIT(generator, 5);

			if ((generator & 0x100fe) == 0xfe && total_stars != MAX_STARS)
			{
				stars[total_stars].x = x;
				stars[total_stars].y = y;
				total_stars++;
			}
		}
	}
}

static INT32 DrvLoadRoms()
{
	INT32 k = 0;

	UINT8 *tmp = (UINT8*)BurnMalloc(0x1000);
	if (tmp == NULL) return 1;

	// each rom has 0x400 bytes for each of the four 8k pages
	for (INT32 i = 0; i < 5; i++)
	{
		if (BurnLoadRom(tmp, k++, 1)) {
			BurnFree(tmp);
			return 1;
		}

		for (INT32 page = 0; page < 4; page++) {
			memcpy (DrvMainROM + (page * 0x2000) + (i * 0x400), tmp + (page * 0x400), 0x400);
		}
	}

	BurnFree(tmp);

	if (BurnLoadRom(DrvSndROM     + 0x0000, k++, 1)) return 1;
	if (BurnLoadRom(DrvSpeechData + 0x0000, k++, 1)) return 1;

	if (BurnLoadRom(DrvGfxROM     + 0x0000, k++, 1)) return 1;
	if (BurnLoadRom(DrvGfxROM     + 0x0800, k++, 1)) return 1;
	if (BurnLoadRom(DrvGfxROM     + 0x1000, k++, 1)) return 1;

	if (BurnLoadRom(DrvSpeechROM  + 0x0000, k++, 1)) return 1;

	if (BurnLoadRom(DrvColPROM    + 0x0000, k++, 1)) return 1;
	if (BurnLoadRom(DrvColPROM    + 0x0800, k++, 1)) return 1;

	return 0;
}

static INT32 CommonInit(INT32 prot, void (*pRomCallback)())
{
	BurnSetRefreshRate(50.00);

	BurnAllocMemIndex();

	if (DrvLoadRoms()) return 1;
	if (pRomCallback) pRomCallback();

	DrvGfxDecode(DrvGfxROM, DrvGfxExp[0]);
	DrvColTableInit();
	StarsInit();

	protection = prot;

	s2650Init(0);
	s2650Init(1);
	s2650Init(2);

	s2650Open(0);
	for (INT32 i = 0; i < 0x8000; i += 0x2000) {
		s2650MapMemory(DrvMainROM + i,	i + 0x0000, i + 0x13ff, MAP_ROM);
		s2650MapMemory(DrvMainRAM,		i + 0x1c00, i + 0x1fff, MAP_RAM);
	}
	if (protection == PROT_SUPERBIK || protection == PROT_HERO) {
		s2650UnmapMemory(0x7300, 0x73ff, MAP_READ);
	}
	if (protection == PROT_HUNCHOLY) {
		s2650UnmapMemory(0x6f00, 0x6fff, MAP_READ);
	}
	s2650SetWriteHandler(main_write);
	s2650SetReadHandler(main_read);
	s2650SetOutHandler(main_write_port);
	s2650SetInHandler(main_read_port);
	s2650SetIrqCallback(irq_callback);
	s2650Close();

	s2650Open(1);
	s2650MapMemory(DrvSndROM,			0x0000, 0x0fff, MAP_ROM);
	s2650MapMemory(DrvSndRAM,			0x1000, 0x10ff, MAP_RAM); // 0x80 bytes
	s2650SetWriteHandler(sound_write);
	s2650SetReadHandler(sound_read);
	s2650SetInHandler(sound_read_port);
	s2650SetIrqCallback(irq_callback);
	s2650Close();

	s2650Open(2);
	s2650MapMemory(DrvSpeechROM,		0x0000, 0x07ff, MAP_ROM);
	s2650SetWriteHandler(speech_write);
	s2650SetReadHandler(speech_read);
	s2650SetInHandler(sound_read_port);
	s2650Close();

	s2636_init(0, 240, 248, -5, -26);
	s2636_init(1, 240, 248, -5, -26);
	s2636_init(2, 240, 248, -5, -26);

	DACInit(0, 0, 1, s2650TotalCycles, 14318181 / 16);
	DACInit(1, 0, 1, s2650TotalCycles, 14318181 / 16);
	DACSetRoute(0, 0.30, BURN_SND_ROUTE_BOTH);
	DACSetRoute(1, 0.40, BURN_SND_ROUTE_BOTH);
	DACDCBlock(1);

	tms5110_init(620000, NULL); // R/C oscillator, approximate
	tms5110_set_variant(TMS5110_IS_5100);
	tms5110_set_M0_callback(speech_read_bit);
	tms5110_set_buffered(s2650TotalCycles, 14318181 / 16);
	tms5110_volume(0.60);

	stream.init(TONE_RATE, nBurnSoundRate, 1, 1, tone_update);
	stream.set_buffered(s2650TotalCycles, 14318181 / 16);
	stream.set_volume(1.20);

	GenericTilesInit();
	GenericTilemapInit(0, TILEMAP_SCAN_ROWS, bg_map_callback, 8, 8, 32, 32);
	GenericTilemapSetGfx(0, DrvGfxExp[0], 3, 8, 8, 0x4000, 0, 0xff);
	GenericTilemapSetGfx(1, DrvGfxExp[1], 3, 8, 8, 0x4000, 0, 0xff);
	GenericTilemapSetScrollCols(0, 8);

	DrvDoReset();

	return 0;
}

static INT32 DrvInit()
{
	return CommonInit(PROT_NONE, NULL);
}

static void HunchbakaDecode()
{
	// data lines D2 and D5 swapped
	for (INT32 i = 0; i < 0x7400; i++) {
		DrvMainROM[i] = BITSWAP08(DrvMainROM[i], 7, 6, 2, 4, 3, 5, 1, 0);
	}
}

static INT32 HunchbakaInit()
{
	return CommonInit(PROT_NONE, HunchbakaDecode);
}

static INT32 SuperbikInit()
{
	return CommonInit(PROT_SUPERBIK, NULL);
}

static void RaidersDecode()
{
	// data lines D1 and D6 swapped
	for (INT32 i = 0; i < 0x7400; i++) {
		DrvMainROM[i] = BITSWAP08(DrvMainROM[i], 7, 1, 5, 4, 3, 2, 6, 0);
	}
}

static INT32 RaidersInit()
{
	return CommonInit(PROT_RAIDERS, RaidersDecode);
}

static INT32 HeroInit()
{
	return CommonInit(PROT_HERO, NULL);
}

static INT32 HuncholyInit()
{
	return CommonInit(PROT_HUNCHOLY, NULL);
}

static INT32 DrvExit()
{
	GenericTilesExit();

	s2650Exit();
	s2636_exit();

	DACExit();
	tms5110_exit();
	stream.exit();

	BurnFreeMemIndex();

	protection = PROT_NONE;

	return 0;
}

static void DrvPaletteUpdate()
{
	for (INT32 i = 0; i < 0x10; i++)
	{
		UINT8 d = ~DrvPalBuf[i];

		DrvPalette[i] = BurnHighCol(pal2bit(d >> 0), pal3bit(d >> 2), pal3bit(d >> 5), 0);
	}
}

static void draw_bullets(UINT8 **sprites)
{
	for (INT32 y = 8; y < 256; y++)
	{
		if (DrvBulletRAM[y] == 0) continue;

		for (INT32 i = 0; i < 4; i++)
		{
			INT32 x = 255 - 7 - DrvBulletRAM[y] - i;
			if (x < 0 || x >= nScreenWidth) continue;

			INT32 offs = (y - 8) * nScreenWidth + x;

			if (sprites[0][offs] | sprites[1][offs] | sprites[2][offs]) collision |= 0x08;
			if (DrvBgCollision[offs]) collision |= 0x80;

			if (nSpriteEnable & 2) pTransDraw[offs] = 7;
		}
	}
}

static void draw_sprites(UINT8 **sprites)
{
	for (INT32 offs = 0; offs < nScreenWidth * nScreenHeight; offs++)
	{
		INT32 pxl0 = sprites[0][offs];
		INT32 pxl1 = sprites[1][offs];
		INT32 pxl2 = sprites[2][offs];
		INT32 pxl = pxl0 | pxl1 | pxl2;

		if (!S2636_IS_PIXEL_DRAWN(pxl)) continue;

		if (nSpriteEnable & 1) pTransDraw[offs] = 8 + S2636_PIXEL_COLOR(pxl);

		if (S2636_IS_PIXEL_DRAWN(pxl0 & pxl1)) collision |= 0x01;
		if (S2636_IS_PIXEL_DRAWN(pxl1 & pxl2)) collision |= 0x02;
		if (S2636_IS_PIXEL_DRAWN(pxl0 & pxl2)) collision |= 0x04;

		if (DrvBgCollision[offs]) {
			if (S2636_IS_PIXEL_DRAWN(pxl0)) collision |= 0x10;
			if (S2636_IS_PIXEL_DRAWN(pxl1)) collision |= 0x20;
			if (S2636_IS_PIXEL_DRAWN(pxl2)) collision |= 0x40;
		}
	}
}

static void draw_stars()
{
	for (INT32 i = 0; i < total_stars; i++)
	{
		INT32 x = (((stars[i].x + stars_scroll) >> 1) & 0xff) % 240;
		INT32 y = stars[i].y;

		if (y >= 8 && (BIT(y, 4) ^ BIT(x, 5)))
		{
			UINT16 *dst = pTransDraw + (y - 8) * nScreenWidth + x;

			if (*dst == 0) *dst = 7;
		}
	}
}

// Collisions are detected while drawing, so this has to run every frame, even when
// the frame isn't going to be displayed.
static void render_frame()
{
	if (chars_dirty) {
		DrvGfxDecode(DrvChrRAM, DrvGfxExp[1]);
		chars_dirty = 0;
	}

	memcpy (DrvPalBuf, DrvPalRAM, 0x10);

	// only the middle of the screen scrolls, the first visible line is 8
	for (INT32 i = 0; i < 8; i++) {
		GenericTilemapSetScrollCol(0, i, (8 - ((i >= 1 && i <= 5) ? scroll_reg : 0)) & 0xff);
	}

	GenericTilemapDraw(0, pTransDraw, 0);

	for (INT32 i = 0; i < nScreenWidth * nScreenHeight; i++) {
		UINT8 pxl = DrvColTable[pTransDraw[i] & 0x7ff];

		DrvBgCollision[i] = pxl & 0x80;
		pTransDraw[i] = (nBurnLayer & 1) ? (pxl & 0x07) : 0;
	}

	UINT8 *sprites[3];
	for (INT32 i = 0; i < 3; i++) {
		sprites[i] = s2636_update(i);
	}

	draw_bullets(sprites);
	draw_sprites(sprites);

	if (stars_on && (nBurnLayer & 2)) draw_stars();
}

static INT32 DrvDraw()
{
	DrvPaletteUpdate(); // it's in ram, always update
	DrvRecalc = 0;

	BurnTransferCopy(DrvPalette);

	return 0;
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset();
	}

	{
		memset (DrvInputs, 0xff, sizeof(DrvInputs));

		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
			DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
			DrvInputs[3] ^= (DrvJoy4[i] & 1) << i;
		}
	}

	INT32 nInterleave = 256;
	INT32 nCyclesTotal[3] = { 14318181 / 8 / 50, 14318181 / 16 / 50, 14318181 / 16 / 50 };
	INT32 nCyclesDone[3] = { 0, 0, 0 };

	s2650NewFrame();

	for (INT32 i = 0; i < 3; i++) {
		s2650Idle(i, nExtraCycles[i]);
	}

	vblank = 0;

	for (INT32 i = 0; i < nInterleave; i++)
	{
		s2650Open(0);
		if (i == 224) { // 2.5ms of vblank
			vblank = 1;
			stars_scroll = (stars_scroll + 1) % 480;
			render_frame();
			s2650SetIRQLine(0, CPU_IRQSTATUS_HOLD);
		}
		CPU_RUN_SYNCINT(0, s2650);
		s2650Close();

		s2650Open(1);
		CPU_RUN_SYNCINT(1, s2650);
		s2650Close();

		s2650Open(2);
		CPU_RUN_SYNCINT(2, s2650);
		s2650Close();
	}

	for (INT32 i = 0; i < 3; i++) {
		nExtraCycles[i] = s2650TotalCycles(i) - nCyclesTotal[i];
	}

	sense_clock = (sense_clock + nCyclesTotal[1]) % SENSE_PERIOD;

	if (pBurnSoundOut) {
		BurnSoundClear();
		DACUpdate(pBurnSoundOut, nBurnSoundLen);
		tms5110_update(pBurnSoundOut, nBurnSoundLen);
		stream.render(pBurnSoundOut, nBurnSoundLen);
	}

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
		DACScan(nAction, pnMin);
		tms5110_scan(nAction, pnMin);
		stream.scan(nAction);

		SCAN_VAR(tones);
		SCAN_VAR(tone_halved);
		SCAN_VAR(character_banking_mode);
		SCAN_VAR(character_ram_page);
		SCAN_VAR(scroll_reg);
		SCAN_VAR(collision);
		SCAN_VAR(stars_on);
		SCAN_VAR(stars_scroll);
		SCAN_VAR(audio_command);
		SCAN_VAR(protection_counter);
		SCAN_VAR(speech_bit_address);
		SCAN_VAR(speech_ctl);
		SCAN_VAR(dac_4bit);
		SCAN_VAR(sense_clock);
		SCAN_VAR(nExtraCycles);
	}

	if (nAction & ACB_WRITE) {
		chars_dirty = 1;
	}

	return 0;
}

// Cosmos

static struct BurnRomInfo CosmosRomDesc[] = {
	{ "cs-gp1.bin",		0x1000, 0x7eb96ddf, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "cs-gp2.bin",		0x1000, 0x6975a8f7, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "cs-gp3.bin",		0x1000, 0x76904b13, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "cs-gp4.bin",		0x1000, 0xbdc89719, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "cs-gp5.bin",		0x1000, 0x94be44ea, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "cs-sdp1.bin",	0x0800, 0xb385b669, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "cs-sp1.bin",		0x1000, 0x3c7fe86d, 3 | BRF_SND             }, //  6 Speech Data

	{ "cs-cp1.bin",		0x0800, 0x6a48c898, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "cs-cp2.bin",		0x0800, 0xdb0dfd8c, 4 | BRF_GRA             }, //  8
	{ "cs-cp3.bin",		0x0800, 0x01eee875, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Cosmos)
STD_ROM_FN(Cosmos)

struct BurnDriver BurnDrvCosmos = {
	"cosmos", NULL, NULL, NULL, "1981",
	"Cosmos\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_VERSHOOT, 0,
	NULL, CosmosRomInfo, CosmosRomName, NULL, NULL, NULL, NULL, CosmosInputInfo, CosmosDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Dark Warrior

static struct BurnRomInfo DarkwarRomDesc[] = {
	{ "dw-gp1.bin",		0x1000, 0xf10ccf24, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "dw-gp2.bin",		0x1000, 0xb77d0483, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "dw-gp3.bin",		0x1000, 0xc01c3281, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "dw-gp4.bin",		0x1000, 0x0b0bffaf, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "dw-gp5.bin",		0x1000, 0x7fdbcaff, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "dw-sdp1.bin",	0x0800, 0xb385b669, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "dw-sp1.bin",		0x1000, 0xce815074, 3 | BRF_SND             }, //  6 Speech Data

	{ "dw-cp1.bin",		0x0800, 0x7a0f9f3e, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "dw-cp2.bin",		0x0800, 0x232e5120, 4 | BRF_GRA             }, //  8
	{ "dw-cp3.bin",		0x0800, 0x573e0a17, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Darkwar)
STD_ROM_FN(Darkwar)

struct BurnDriver BurnDrvDarkwar = {
	"darkwar", NULL, NULL, NULL, "1981",
	"Dark Warrior\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_VERSHOOT, 0,
	NULL, DarkwarRomInfo, DarkwarRomName, NULL, NULL, NULL, NULL, DarkwarInputInfo, DarkwarDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Space Fortress (CVS)

static struct BurnRomInfo SpacefrtRomDesc[] = {
	{ "sf-gp1.bin",		0x1000, 0x1158fc3a, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "sf-gp2.bin",		0x1000, 0x8b4e1582, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "sf-gp3.bin",		0x1000, 0x48f05102, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "sf-gp4.bin",		0x1000, 0xc5b14631, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "sf-gp5.bin",		0x1000, 0xd7eca1b6, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "sf-sdp1.bin",	0x0800, 0x339a327f, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "sf-sp1.bin",		0x1000, 0xc5628d30, 3 | BRF_SND             }, //  6 Speech Data

	{ "sf-cp1.bin",		0x0800, 0xda194a68, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "sf-cp2.bin",		0x0800, 0xb96977c7, 4 | BRF_GRA             }, //  8
	{ "sf-cp3.bin",		0x0800, 0xf5d67b9a, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Spacefrt)
STD_ROM_FN(Spacefrt)

struct BurnDriver BurnDrvSpacefrt = {
	"spacefrt", NULL, NULL, NULL, "1981",
	"Space Fortress (CVS)\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, SpacefrtRomInfo, SpacefrtRomName, NULL, NULL, NULL, NULL, CosmosInputInfo, SpacefrtDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Video Eight Ball

static struct BurnRomInfo EightballRomDesc[] = {
	{ "8b-gp1.bin",		0x1000, 0x1b4fb37f, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "8b-gp2.bin",		0x1000, 0xf193cdb5, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "8b-gp3.bin",		0x1000, 0x191989bf, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "8b-gp4.bin",		0x1000, 0x9c64519e, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "8b-gp5.bin",		0x1000, 0xc50d0f9d, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "8b-sdp1.bin",	0x1000, 0xa571daf4, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "8b-sp1.bin",		0x0800, 0x1ee167f3, 3 | BRF_SND             }, //  6 Speech Data

	{ "8b-cp1.bin",		0x0800, 0xc1f68754, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "8b-cp2.bin",		0x0800, 0x6ec1d711, 4 | BRF_GRA             }, //  8
	{ "8b-cp3.bin",		0x0800, 0x4a9afce4, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Eightball)
STD_ROM_FN(Eightball)

struct BurnDriver BurnDrvEightball = {
	"8ball", NULL, NULL, NULL, "1982",
	"Video Eight Ball\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SPORTSMISC, 0,
	NULL, EightballRomInfo, EightballRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, EightballDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Video Eight Ball (Rev.1)

static struct BurnRomInfo Eightball1RomDesc[] = {
	{ "8a-gp1.bin",		0x1000, 0xb5d3b763, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "8a-gp2.bin",		0x1000, 0x5e4aa61a, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "8a-gp3.bin",		0x1000, 0x3dc272fe, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "8a-gp4.bin",		0x1000, 0x33afedbf, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "8a-gp5.bin",		0x1000, 0xb8b3f373, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "8b-sdp1.bin",	0x1000, 0xa571daf4, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "8b-sp1.bin",		0x0800, 0x1ee167f3, 3 | BRF_SND             }, //  6 Speech Data

	{ "8a-cp1.bin",		0x0800, 0xd9b36c16, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "8a-cp2.bin",		0x0800, 0x6f66f0ff, 4 | BRF_GRA             }, //  8
	{ "8a-cp3.bin",		0x0800, 0xbaee8b17, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Eightball1)
STD_ROM_FN(Eightball1)

struct BurnDriver BurnDrvEightball1 = {
	"8ball1", "8ball", NULL, NULL, "1982",
	"Video Eight Ball (Rev.1)\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SPORTSMISC, 0,
	NULL, Eightball1RomInfo, Eightball1RomName, NULL, NULL, NULL, NULL, LoggerInputInfo, EightballDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Logger (Rev.3)

static struct BurnRomInfo LoggerRomDesc[] = {
	{ "1clog3.gp1",		0x1000, 0x0022b9ed, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "2clog3.gp2",		0x1000, 0x23c5c8dc, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "3clog3.gp3",		0x1000, 0xf9288f74, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "4clog3.gp4",		0x1000, 0xe52ef7bf, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "5clog3.gp5",		0x1000, 0x4ee04359, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "6clog3.sdp1",	0x1000, 0x5af8da17, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "8clog3.sp1",		0x0800, 0x74f67815, 3 | BRF_SND             }, //  6 Speech Data

	{ "11clog3.cp1",	0x0800, 0xe4ede80e, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "10clog3.cp2",	0x0800, 0xd3de8e5b, 4 | BRF_GRA             }, //  8
	{ "9clog3.cp3",		0x0800, 0x9b8d1031, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Logger)
STD_ROM_FN(Logger)

struct BurnDriver BurnDrvLogger = {
	"logger", NULL, NULL, NULL, "1982",
	"Logger (Rev.3)\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_PLATFORM, 0,
	NULL, LoggerRomInfo, LoggerRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, LoggerDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Logger (Rev.2)

static struct BurnRomInfo Loggerr2RomDesc[] = {
	{ "logger_r2_gp1_11ce.1",	0x1000, 0x02b0a75e, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "logger_r2_gp2_5265.2",	0x1000, 0x3285aa08, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "logger_r2_gp3_da04.3",	0x1000, 0xd6a2a442, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "logger_r2_gp4_657b.4",	0x1000, 0x608b551c, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "logger_r2_gp5_c2d5.5",	0x1000, 0x3d8ecdcd, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "logger_sdp1_414a.6",		0x1000, 0x5af8da17, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "logger_sp1_4626.8",		0x0800, 0x74f67815, 3 | BRF_SND             }, //  6 Speech Data

	{ "logger_r2_cp1_d9cf.11",	0x0800, 0xa1c1eb8c, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "logger_r2_cp2_cd1e.10",	0x0800, 0x432d28d0, 4 | BRF_GRA             }, //  8
	{ "logger_r2_cp3_5535.9",	0x0800, 0xc87fcfcd, 4 | BRF_GRA             }, //  9

	{ "5b.bin",					0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",				0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",				0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Loggerr2)
STD_ROM_FN(Loggerr2)

struct BurnDriver BurnDrvLoggerr2 = {
	"loggerr2", "logger", NULL, NULL, "1982",
	"Logger (Rev.2)\0", NULL, "Century Electronics (Enter-Tech, Ltd. license)", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_PLATFORM, 0,
	NULL, Loggerr2RomInfo, Loggerr2RomName, NULL, NULL, NULL, NULL, LoggerInputInfo, LoggerDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Dazzler

static struct BurnRomInfo DazzlerRomDesc[] = {
	{ "dz-gp1.bin",		0x1000, 0x2c5d75de, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "dz-gp2.bin",		0x1000, 0xd0db80d6, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "dz-gp3.bin",		0x1000, 0xd5f07796, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "dz-gp4.bin",		0x1000, 0x84e41a46, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "dz-gp5.bin",		0x1000, 0x2ae59c41, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "dz-sdp1.bin",	0x1000, 0x89847352, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "dz-sp1.bin",		0x0800, 0x25da1fc1, 3 | BRF_SND             }, //  6 Speech Data

	{ "dz-cp1.bin",		0x0800, 0x0a8a9034, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "dz-cp2.bin",		0x0800, 0x3868dd82, 4 | BRF_GRA             }, //  8
	{ "dz-cp3.bin",		0x0800, 0x755d9ed2, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Dazzler)
STD_ROM_FN(Dazzler)

struct BurnDriver BurnDrvDazzler = {
	"dazzler", NULL, NULL, NULL, "1982",
	"Dazzler\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_MAZE, 0,
	NULL, DazzlerRomInfo, DazzlerRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, DazzlerDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Wall Street

static struct BurnRomInfo WallstRomDesc[] = {
	{ "ws-gp1.bin",		0x1000, 0xbdac81b6, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "ws-gp2.bin",		0x1000, 0x9ca67cdd, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "ws-gp3.bin",		0x1000, 0xc2f407f2, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "ws-gp4.bin",		0x1000, 0x1e4b2fe1, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "ws-gp5.bin",		0x1000, 0xeec7bfd0, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "ws-sdp1.bin",	0x1000, 0xfaed2ac0, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "ws-sp1.bin",		0x0800, 0x84b72637, 3 | BRF_SND             }, //  6 Speech Data

	{ "ws-cp1.bin",		0x0800, 0x5aca11df, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "ws-cp2.bin",		0x0800, 0xca530d85, 4 | BRF_GRA             }, //  8
	{ "ws-cp3.bin",		0x0800, 0x1e0225d6, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Wallst)
STD_ROM_FN(Wallst)

struct BurnDriver BurnDrvWallst = {
	"wallst", NULL, NULL, NULL, "1982",
	"Wall Street\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_ACTION, 0,
	NULL, WallstRomInfo, WallstRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, DazzlerDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Radar Zone

static struct BurnRomInfo RadarzonRomDesc[] = {
	{ "rd-gp1.bin",		0x1000, 0x775786ba, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "rd-gp2.bin",		0x1000, 0x9f6be426, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "rd-gp3.bin",		0x1000, 0x61d11b29, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "rd-gp4.bin",		0x1000, 0x2fbc778c, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "rd-gp5.bin",		0x1000, 0x692a99d5, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "rd-sdp1.bin",	0x0800, 0xcd5aea6d, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "rd-sp1.bin",		0x0800, 0x43b17734, 3 | BRF_SND             }, //  6 Speech Data

	{ "rd-cp1.bin",		0x0800, 0xed601677, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "rd-cp2.bin",		0x0800, 0x35e317ff, 4 | BRF_GRA             }, //  8
	{ "rd-cp3.bin",		0x0800, 0x90f2c43f, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Radarzon)
STD_ROM_FN(Radarzon)

struct BurnDriver BurnDrvRadarzon = {
	"radarzon", NULL, NULL, NULL, "1982",
	"Radar Zone\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_MAZE, 0,
	NULL, RadarzonRomInfo, RadarzonRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, RadarzonDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Radar Zone (Rev.1)

static struct BurnRomInfo Radarzon1RomDesc[] = {
	{ "r1-gp1.bin",		0x1000, 0x7c73c21f, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "r1-gp2.bin",		0x1000, 0xdedbd2ce, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "r1-gp3.bin",		0x1000, 0x966a49e7, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "r1-gp4.bin",		0x1000, 0xf3175bee, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "r1-gp5.bin",		0x1000, 0x7484927b, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "rd-sdp1.bin",	0x0800, 0xcd5aea6d, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "rd-sp1.bin",		0x0800, 0x43b17734, 3 | BRF_SND             }, //  6 Speech Data

	{ "rd-cp1.bin",		0x0800, 0xed601677, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "rd-cp2.bin",		0x0800, 0x35e317ff, 4 | BRF_GRA             }, //  8
	{ "rd-cp3.bin",		0x0800, 0x90f2c43f, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Radarzon1)
STD_ROM_FN(Radarzon1)

struct BurnDriver BurnDrvRadarzon1 = {
	"radarzon1", "radarzon", NULL, NULL, "1982",
	"Radar Zone (Rev.1)\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_MAZE, 0,
	NULL, Radarzon1RomInfo, Radarzon1RomName, NULL, NULL, NULL, NULL, LoggerInputInfo, RadarzonDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Radar Zone (Tuni)

static struct BurnRomInfo RadarzontRomDesc[] = {
	{ "rt-gp1.bin",		0x1000, 0x43573974, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "rt-gp2.bin",		0x1000, 0x257a11ce, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "rt-gp3.bin",		0x1000, 0xe00f3552, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "rt-gp4.bin",		0x1000, 0xd1e824ac, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "rt-gp5.bin",		0x1000, 0xbc770af8, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "rd-sdp1.bin",	0x0800, 0xcd5aea6d, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "rd-sp1.bin",		0x0800, 0x43b17734, 3 | BRF_SND             }, //  6 Speech Data

	{ "rd-cp1.bin",		0x0800, 0xed601677, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "rd-cp2.bin",		0x0800, 0x35e317ff, 4 | BRF_GRA             }, //  8
	{ "rd-cp3.bin",		0x0800, 0x90f2c43f, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Radarzont)
STD_ROM_FN(Radarzont)

struct BurnDriver BurnDrvRadarzont = {
	"radarzont", "radarzon", NULL, NULL, "1982",
	"Radar Zone (Tuni)\0", NULL, "Century Electronics (Tuni Electro Service license)", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_MAZE, 0,
	NULL, RadarzontRomInfo, RadarzontRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, RadarzonDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Outline

static struct BurnRomInfo OutlineRomDesc[] = {
	{ "rt-gp1.bin",		0x1000, 0x43573974, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "rt-gp2.bin",		0x1000, 0x257a11ce, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "ot-gp3.bin",		0x1000, 0x699489e1, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "ot-gp4.bin",		0x1000, 0xc94aca17, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "ot-gp5.bin",		0x1000, 0x154712f4, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "ot-sdp1.bin",	0x0800, 0x739066a9, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "ot-sp1.bin",		0x1000, 0xfa21422a, 3 | BRF_SND             }, //  6 Speech Data

	{ "rd-cp1.bin",		0x0800, 0xed601677, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "rd-cp2.bin",		0x0800, 0x35e317ff, 4 | BRF_GRA             }, //  8
	{ "rd-cp3.bin",		0x0800, 0x90f2c43f, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Outline)
STD_ROM_FN(Outline)

struct BurnDriver BurnDrvOutline = {
	"outline", "radarzon", NULL, NULL, "1982",
	"Outline\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_MAZE, 0,
	NULL, OutlineRomInfo, OutlineRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, RadarzonDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Gold Bug

static struct BurnRomInfo GoldbugRomDesc[] = {
	{ "gb-gp1.bin",		0x1000, 0x8deb7761, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "gb-gp2.bin",		0x1000, 0x135036c1, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "gb-gp3.bin",		0x1000, 0xd48b1090, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "gb-gp4.bin",		0x1000, 0xc8053205, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "gb-gp5.bin",		0x1000, 0xeca17472, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "gb-sdp1.bin",	0x1000, 0xc8a4b39d, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "gb-sp1.bin",		0x0800, 0x5d0205c3, 3 | BRF_SND             }, //  6 Speech Data

	{ "gb-cp1.bin",		0x0800, 0x80e1ad5a, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "gb-cp2.bin",		0x0800, 0x0a288b29, 4 | BRF_GRA             }, //  8
	{ "gb-cp3.bin",		0x0800, 0xe5bcf8cf, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Goldbug)
STD_ROM_FN(Goldbug)

struct BurnDriver BurnDrvGoldbug = {
	"goldbug", NULL, NULL, NULL, "1982",
	"Gold Bug\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_ACTION, 0,
	NULL, GoldbugRomInfo, GoldbugRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, RadarzonDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Digger (CVS)

static struct BurnRomInfo DiggercRomDesc[] = {
	{ "dig-gp1.bin",	0x1000, 0x6a67662f, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "dig-gp2.bin",	0x1000, 0xaa9f93b5, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "dig-gp3.bin",	0x1000, 0x4aa4c87c, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "dig-gp4.bin",	0x1000, 0x127e6520, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "dig-gp5.bin",	0x1000, 0x76786827, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "dig-sdp1.bin",	0x1000, 0xf82e51f0, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "dig-sp1.bin",	0x0800, 0xdb526ee1, 3 | BRF_SND             }, //  6 Speech Data

	{ "dig-cp1.bin",	0x0800, 0xca30fb97, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "dig-cp2.bin",	0x0800, 0xbed2334c, 4 | BRF_GRA             }, //  8
	{ "dig-cp3.bin",	0x0800, 0x46db9b65, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Diggerc)
STD_ROM_FN(Diggerc)

struct BurnDriver BurnDrvDiggerc = {
	"diggerc", NULL, NULL, NULL, "1982",
	"Digger (CVS)\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_ACTION, 0,
	NULL, DiggercRomInfo, DiggercRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, DiggercDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Heart Attack

static struct BurnRomInfo HeartatkRomDesc[] = {
	{ "ha-gp1.bin",		0x1000, 0xe8297c23, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "ha-gp2.bin",		0x1000, 0xf7632afc, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "ha-gp3.bin",		0x1000, 0xa9ce3c6a, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "ha-gp4.bin",		0x1000, 0x090f30a9, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "ha-gp5.bin",		0x1000, 0x163b3d2d, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "ha-sdp1.bin",	0x1000, 0xb9c466a0, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "ha-sp1.bin",		0x1000, 0xfa21422a, 3 | BRF_SND             }, //  6 Speech Data

	{ "ha-cp1.bin",		0x0800, 0x2d0f6d13, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "ha-cp2.bin",		0x0800, 0x7f5671bd, 4 | BRF_GRA             }, //  8
	{ "ha-cp3.bin",		0x0800, 0x35b05ab4, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Heartatk)
STD_ROM_FN(Heartatk)

struct BurnDriver BurnDrvHeartatk = {
	"heartatk", NULL, NULL, NULL, "1983",
	"Heart Attack\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_MAZE, 0,
	NULL, HeartatkRomInfo, HeartatkRomName, NULL, NULL, NULL, NULL, SuperbikInputInfo, HeartatkDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Hunchback (set 1)

static struct BurnRomInfo HunchbakRomDesc[] = {
	{ "hb-gp1.bin",	0x1000, 0xaf801d54, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "hb-gp2.bin",	0x1000, 0xb448cc8e, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "hb-gp3.bin",	0x1000, 0x57c6ea7b, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "hb-gp4.bin",	0x1000, 0x7f91287b, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "hb-gp5.bin",	0x1000, 0x1dd5755c, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "6c.sdp1",	0x1000, 0xf9ba2854, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "8a.sp1",		0x0800, 0xed1cd201, 3 | BRF_SND             }, //  6 Speech Data

	{ "11a.cp1",	0x0800, 0xf256b047, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "10a.cp2",	0x0800, 0xb870c64f, 4 | BRF_GRA             }, //  8
	{ "9a.cp3",		0x0800, 0x9a7dab88, 4 | BRF_GRA             }, //  9

	{ "5b.bin",		0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",	0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",	0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Hunchbak)
STD_ROM_FN(Hunchbak)

struct BurnDriver BurnDrvHunchbak = {
	"hunchbak", NULL, NULL, NULL, "1983",
	"Hunchback (set 1)\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_PLATFORM, 0,
	NULL, HunchbakRomInfo, HunchbakRomName, NULL, NULL, NULL, NULL, HunchbakInputInfo, HunchbakDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Hunchback (set 2)

static struct BurnRomInfo HunchbakaRomDesc[] = {
	{ "1b.gp1",		0x1000, 0xc816860b, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "2a.gp2",		0x1000, 0xcab1e524, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "3a.gp3",		0x1000, 0xb2adcfeb, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "4c.gp4",		0x1000, 0x229a8b71, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "5a.gp5",		0x1000, 0xcb4f0313, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "6c.sdp1",	0x1000, 0xf9ba2854, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "8a.sp1",		0x0800, 0xed1cd201, 3 | BRF_SND             }, //  6 Speech Data

	{ "11a.cp1",	0x0800, 0xf256b047, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "10a.cp2",	0x0800, 0xb870c64f, 4 | BRF_GRA             }, //  8
	{ "9a.cp3",		0x0800, 0x9a7dab88, 4 | BRF_GRA             }, //  9

	{ "5b.bin",		0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",	0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",	0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Hunchbaka)
STD_ROM_FN(Hunchbaka)

struct BurnDriver BurnDrvHunchbaka = {
	"hunchbaka", "hunchbak", NULL, NULL, "1983",
	"Hunchback (set 2)\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_PLATFORM, 0,
	NULL, HunchbakaRomInfo, HunchbakaRomName, NULL, NULL, NULL, NULL, HunchbakInputInfo, HunchbakDIPInfo,
	HunchbakaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Superbike

static struct BurnRomInfo SuperbikRomDesc[] = {
	{ "sb-gp1.bin",		0x1000, 0xf0209700, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "sb-gp2.bin",		0x1000, 0x1956d687, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "sb-gp3.bin",		0x1000, 0xceb27b75, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "sb-gp4.bin",		0x1000, 0x430b70b3, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "sb-gp5.bin",		0x1000, 0x013615a3, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "sb-sdp1.bin",	0x0800, 0xe977c090, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "sb-sp1.bin",		0x0800, 0x0aeb9ccd, 3 | BRF_SND             }, //  6 Speech Data

	{ "sb-cp1.bin",		0x0800, 0x03ba7760, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "sb-cp2.bin",		0x0800, 0x04de69f2, 4 | BRF_GRA             }, //  8
	{ "sb-cp3.bin",		0x0800, 0xbb7d0b9a, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Superbik)
STD_ROM_FN(Superbik)

struct BurnDriver BurnDrvSuperbik = {
	"superbik", NULL, NULL, NULL, "1983",
	"Superbike\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_RACING, 0,
	NULL, SuperbikRomInfo, SuperbikRomName, NULL, NULL, NULL, NULL, SuperbikInputInfo, HeartatkDIPInfo,
	SuperbikInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Raiders

static struct BurnRomInfo RaidersRomDesc[] = {
	{ "raid4-5a.bin",	0x1000, 0x1a92a5aa, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "raid4-4b.bin",	0x1000, 0xda69e4b9, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "raid4-3b.bin",	0x1000, 0xca794f92, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "raid4-2c.bin",	0x1000, 0x9de2c085, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "raid4-1a.bin",	0x1000, 0xf4db83ed, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "raidr1-6.bin",	0x0800, 0x6f827e49, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "raidr1-8.bin",	0x0800, 0xb6b90d2e, 3 | BRF_SND             }, //  6 Speech Data

	{ "raid4-11.bin",	0x0800, 0x5eb7143b, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "raid4-10.bin",	0x0800, 0x391948a4, 4 | BRF_GRA             }, //  8
	{ "raid4-9b.bin",	0x0800, 0xfecfde80, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Raiders)
STD_ROM_FN(Raiders)

struct BurnDriver BurnDrvRaiders = {
	"raiders", NULL, NULL, NULL, "1983",
	"Raiders\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_VERSHOOT, 0,
	NULL, RaidersRomInfo, RaidersRomName, NULL, NULL, NULL, NULL, SuperbikInputInfo, RaidersDIPInfo,
	RaidersInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Raiders (Rev.3)

static struct BurnRomInfo Raidersr3RomDesc[] = {
	{ "raid3gp5.bin",	0x1000, 0xe169b71c, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "raid3gp4.bin",	0x1000, 0x9bf717ca, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "raid3gp3.bin",	0x1000, 0xac304782, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "raid3gp2.bin",	0x1000, 0x1c0fd350, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "raid3gp1.bin",	0x1000, 0x5ea24ebf, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "raidr1-6.bin",	0x0800, 0x6f827e49, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "raidr1-8.bin",	0x0800, 0xb6b90d2e, 3 | BRF_SND             }, //  6 Speech Data

	{ "raid4-11.bin",	0x0800, 0x5eb7143b, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "raid4-10.bin",	0x0800, 0x391948a4, 4 | BRF_GRA             }, //  8
	{ "raid4-9b.bin",	0x0800, 0xfecfde80, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Raidersr3)
STD_ROM_FN(Raidersr3)

struct BurnDriver BurnDrvRaidersr3 = {
	"raidersr3", "raiders", NULL, NULL, "1983",
	"Raiders (Rev.3)\0", NULL, "Century Electronics", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_VERSHOOT, 0,
	NULL, Raidersr3RomInfo, Raidersr3RomName, NULL, NULL, NULL, NULL, SuperbikInputInfo, RaidersDIPInfo,
	RaidersInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Hero

static struct BurnRomInfo HeroRomDesc[] = {
	{ "hr-gp1.bin",		0x1000, 0x82f39788, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "hr-gp2.bin",		0x1000, 0x79607812, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "hr-gp3.bin",		0x1000, 0x2902715c, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "hr-gp4.bin",		0x1000, 0x696d2f8e, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "hr-gp5.bin",		0x1000, 0x936a4ba6, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "hr-sdp1.bin",	0x0800, 0xc34ecf79, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "hr-sp1.bin",		0x0800, 0xa5c33cb1, 3 | BRF_SND             }, //  6 Speech Data

	{ "hr-cp1.bin",		0x0800, 0x2d201496, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "hr-cp2.bin",		0x0800, 0x21b61fe3, 4 | BRF_GRA             }, //  8
	{ "hr-cp3.bin",		0x0800, 0x9c8e3f9e, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Hero)
STD_ROM_FN(Hero)

struct BurnDriver BurnDrvHero = {
	"hero", NULL, NULL, NULL, "1984",
	"Hero\0", NULL, "Seatongrove UK, Ltd.", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_PLATFORM, 0,
	NULL, HeroRomInfo, HeroRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, HeroDIPInfo,
	HeroInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};


// Hunchback Olympic

static struct BurnRomInfo HuncholyRomDesc[] = {
	{ "ho-gp1.bin",		0x1000, 0x4f17cda7, 1 | BRF_PRG | BRF_ESS   }, //  0 Main CPU
	{ "ho-gp2.bin",		0x1000, 0x70fa52c7, 1 | BRF_PRG | BRF_ESS   }, //  1
	{ "ho-gp3.bin",		0x1000, 0x931934b1, 1 | BRF_PRG | BRF_ESS   }, //  2
	{ "ho-gp4.bin",		0x1000, 0xaf5cd501, 1 | BRF_PRG | BRF_ESS   }, //  3
	{ "ho-gp5.bin",		0x1000, 0x658e8974, 1 | BRF_PRG | BRF_ESS   }, //  4

	{ "ho-sdp1.bin",	0x1000, 0x3efb3ffd, 2 | BRF_PRG | BRF_ESS   }, //  5 Audio CPU

	{ "ho-sp1.bin",		0x1000, 0x3fd39b1e, 3 | BRF_SND             }, //  6 Speech Data

	{ "ho-cp1.bin",		0x0800, 0xc6c73d46, 4 | BRF_GRA             }, //  7 Character Tiles
	{ "ho-cp2.bin",		0x0800, 0xe596371c, 4 | BRF_GRA             }, //  8
	{ "ho-cp3.bin",		0x0800, 0x11fae1cf, 4 | BRF_GRA             }, //  9

	{ "5b.bin",			0x0800, 0xf055a624, 5 | BRF_PRG | BRF_ESS   }, // 10 Speech CPU

	{ "82s185.10h",		0x0800, 0xc205bca6, 6 | BRF_GRA             }, // 11 Color PROMs
	{ "82s123.10k",		0x0020, 0xb5221cec, 6 | BRF_GRA | BRF_OPT   }, // 12
};

STD_ROM_PICK(Huncholy)
STD_ROM_FN(Huncholy)

struct BurnDriver BurnDrvHuncholy = {
	"huncholy", NULL, NULL, NULL, "1984",
	"Hunchback Olympic\0", NULL, "Seatongrove UK, Ltd.", "Century CVS System",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_ORIENTATION_FLIPPED | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SPORTSMISC, 0,
	NULL, HuncholyRomInfo, HuncholyRomName, NULL, NULL, NULL, NULL, LoggerInputInfo, HeroDIPInfo,
	HuncholyInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x10,
	248, 240, 3, 4
};
