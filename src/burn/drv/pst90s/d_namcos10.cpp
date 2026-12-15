// FinalBurn Neo - Namco System 10 driver
// Based on MAME's namcos10.cpp (smf, windyfairy), namcos10_exio.cpp,
// lc82310.cpp (windyfairy) and ns10crypt.cpp (Andreas Naive).

#include "tiles_generic.h"
#include "psx_intf.h"
#include "tlcs900_intf.h"
#include "burn_gun.h"
#include "bitswap.h"
#include "dr_mp3.h"

enum { BOARD_MEMM = 0, BOARD_MEMN, BOARD_MEMP3 };
enum { CRYPT_NONE = 0, CRYPT_TYPE1, CRYPT_TYPE2, CRYPT_TYPE2_TABLE };

#define S10_EXIO		0x0001		// EXIO board (sub CPU, analog inputs)
#define S10_GUNS		0x0002		// light guns on the EXIO board
#define S10_ANALOG		0x0004		// 8 analog inputs on the EXIO board (GAHAHA)
#define S10_SCOPE		0x0008		// scope X / Y on the MEM(P3) sub CPU A/D (Golgo 13)
#define S10_SNAPLEFT	0x0010		// show the picture from the left edge (see PsxGpuSetSnapLeft())

struct S10Crypt {
	INT32 type;
	UINT64 e[16], d[16];
	UINT16 x;
	UINT16 (*nonlinear)(UINT64 prev_cipher, UINT64 prev_plain);	// CRYPT_TYPE2
	UINT16 (*nonlinear_bit)(UINT16 bit);						// CRYPT_TYPE2_TABLE
	UINT64 (*iv)(INT32 iv);
};

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvBiosROM;
static UINT32 *DrvPalette;

// MEM(M)
static UINT16 *DrvNandROM;		// program flash (read only)
static UINT16 *DrvFlash;		// the flash chip itself (written by the game, saved as NVRAM)
static UINT8 *DrvDataROM;

// MEM(N)
#define NAND_PAGE		0x210
#define NAND_PAGES		(32 * 1024)
#define NAND_SIZE		(NAND_PAGE * NAND_PAGES)	// 0x1080000
#define MAX_NAND		16
static UINT8 *DrvNand[MAX_NAND];
static INT32 nand_count;
static UINT8 *DrvShare3;		// 1MB at 0x1f500000 (the NAND block table built by the game)
static UINT8 *DrvNonlinear;		// type 2 decrypter bit table (when it has one)
static INT32 nonlinear_bits;

// EXIO
static UINT8 *DrvExioRAM;		// shared with the main CPU (0x5000 bytes)
static UINT8 *DrvExioLowRAM;	// sub CPU stack etc. (0x100 - 0x2fff)

// MEM(P3)
static UINT8 *DrvMcuRAM;		// 8MB at 0x800000 on the sub CPU, banked into the main CPU's space

static UINT8 DrvRecalc;

static UINT8 DrvJoy1[16];
static UINT8 DrvJoy2[16];
static UINT8 DrvJoy3[8];
static UINT8 DrvJoy4[8];
static UINT8 DrvDips[2];
static UINT8 DrvReset;
static UINT32 DrvInputs;
static INT16 DrvAnalog[8];

static ButtonToggle service;
static ButtonToggle scope_sensor;

static INT32 board_type;
static INT32 game_flags;
static const S10Crypt *crypt_def;
static UINT16 (*unscramble)(UINT16) = NULL;
static UINT16 data_xor;

// board state
static UINT16 int_state;

static UINT16 i2c_host_clock, i2c_host_data, i2c_dev_clock, i2c_dev_data, i2c_prev_clock, i2c_prev_data;
static INT32 i2c_mode, i2c_bit;
static UINT8 i2c_byte;

static INT32 exio_ident_bit;
static UINT32 exio_ident_byte;

static INT32 io_timer;			// 100Hz I/O interrupt

// MEM(M) window
static UINT32 bank_idx;
static UINT32 bank_not_direct;	// 0: the window reads the flash chip directly

// type 1 decrypter (Mr. Driller 2)
static INT32 crypt_active;
static UINT16 crypt_mask;
static UINT8 crypt_counter;

// type 2 decrypter
static UINT16 t2_mask;
static UINT64 t2_prev_cipher, t2_prev_plain;
static UINT32 t2_nonlinear_count;
static UINT16 *t2_etab = NULL;	// [8][256]: what each byte of the previous cipher words adds to the mask
static UINT16 *t2_dtab = NULL;	// same for the previous plain words

// Intel 28F640J5 flash
enum { FM_NORMAL = 0, FM_READID, FM_READSTATUS, FM_WRITEPART1, FM_CLEARPART1, FM_SETMASTER, FM_WRITEBUFFER1, FM_WRITEBUFFER2 };
static INT32 flash_mode;
static UINT8 flash_status;
static UINT32 flash_wb_count, flash_wb_pos, flash_wb_start;
static UINT16 flash_wb[16];

#define FLASH_WORDS		0x400000		// 8MB

// MEM(N) NAND chips + board registers
enum { NM_INIT = 0, NM_READ, NM_PROGRAM, NM_ERASE, NM_READSTATUS, NM_READID };
enum { NPM_A = 0, NPM_B, NPM_C };
struct nand_state {
	INT32 mode, pointer_mode;
	UINT32 page_addr, byte_addr;
	INT32 addr_load_ptr, program_byte_count;
	UINT8 status;
	UINT8 pagereg[NAND_PAGE];
};
static nand_state nand[MAX_NAND];
static UINT32 nand_ctrl_reg;
static UINT32 nand_device_idx;
static UINT32 nand_address;

// EXIO
static INT32 exio_cpu_running;
static INT32 exio_is_active;
static UINT8 exio_analog_idx;
static UINT16 exio_bus_req;
static UINT16 exio_ctrl;

// MEM(P3)
static INT32 mcu_running;
static UINT16 mcu_ram_bank;
static UINT16 mp3_unk_val, mp3_unk2_val, mp3_unk3_val;
static UINT8 mp3_port7_data, mp3_porta_data;
static INT32 mp3_stream_available;
static INT32 subcomm_busy;

// LC82310 MP3 decoder
#define LC_BUFSIZE		0x1000
static struct {
	UINT8 data[LC_BUFSIZE];
	INT32 data_count;
	INT16 pcm[1152 * 2];
	INT32 pcm_count, pcm_idx;
	INT32 channels, rate;
	INT32 found_stream;
	UINT32 pos_frac;			// output resampling position (16.16, in decoded samples)
	INT16 last[2];
	INT32 gain[2];				// 0..0x10000
	UINT8 csctl, ckctl, dictl, doctl;
	INT32 ctl_state, ctl_bits;
	UINT8 ctl_cmd, ctl_byte, ctl_out_byte;
} lc;
static drmp3dec *lc_dec = NULL;

#define EXIO_CLOCK		22118400
#define MCU_CLOCK		50745600	// 101.4912MHz / 2

// Inputs (bit numbers are those of the 32 bit IN1 port)
#define A(a, b, c, d) {a, b, (UINT8*)(c), d}

#define S10_P1(name, info, bit) {name, BIT_DIGITAL, DrvJoy1 + bit, info}
#define S10_P2(name, info, bit) {name, BIT_DIGITAL, DrvJoy2 + bit, info}

#define S10_SYSTEM_INPUTS \
	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		}, \
	{"Service Mode",	BIT_DIGITAL,	DrvJoy3 + 2,	"diag"		}, \
	{"Service",			BIT_DIGITAL,	DrvJoy3 + 3,	"service"	}, \
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},

static struct BurnInputInfo Mrdrilr2InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	S10_P1("P1 Start",		"p1 start",		7),
	S10_P1("P1 Up",			"p1 up",		3),
	S10_P1("P1 Down",		"p1 down",		2),
	S10_P1("P1 Left",		"p1 left",		1),
	S10_P1("P1 Right",		"p1 right",		0),
	S10_P1("P1 Button 1",	"p1 fire 1",	4),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	S10_P2("P2 Start",		"p2 start",		7),
	S10_P2("P2 Up",			"p2 up",		3),
	S10_P2("P2 Down",		"p2 down",		2),
	S10_P2("P2 Left",		"p2 left",		1),
	S10_P2("P2 Right",		"p2 right",		0),
	S10_P2("P2 Button 1",	"p2 fire 1",	4),

	S10_SYSTEM_INPUTS
};

STDINPUTINFO(Mrdrilr2)

static struct BurnInputInfo GahahaInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	S10_P1("P1 Start",		"p1 start",		7),
	S10_P1("P1 Button 1",	"p1 fire 1",	1),
	S10_P1("P1 Button 2",	"p1 fire 2",	0),
	A("P1 Left Lever X",	BIT_ANALOG_REL,	&DrvAnalog[0],	"p1 x-axis"	),
	A("P1 Left Lever Y",	BIT_ANALOG_REL,	&DrvAnalog[1],	"p1 y-axis"	),
	A("P1 Right Lever X",	BIT_ANALOG_REL,	&DrvAnalog[2],	"p1 rx-axis"),
	A("P1 Right Lever Y",	BIT_ANALOG_REL,	&DrvAnalog[3],	"p1 ry-axis"),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	S10_P2("P2 Start",		"p2 start",		7),
	S10_P2("P2 Button 1",	"p2 fire 1",	1),
	S10_P2("P2 Button 2",	"p2 fire 2",	0),
	A("P2 Left Lever X",	BIT_ANALOG_REL,	&DrvAnalog[4],	"p2 x-axis"	),
	A("P2 Left Lever Y",	BIT_ANALOG_REL,	&DrvAnalog[5],	"p2 y-axis"	),
	A("P2 Right Lever X",	BIT_ANALOG_REL,	&DrvAnalog[6],	"p2 rx-axis"),
	A("P2 Right Lever Y",	BIT_ANALOG_REL,	&DrvAnalog[7],	"p2 ry-axis"),

	S10_P1("Select Up",		"p1 up",		3),
	S10_P1("Select Down",	"p1 down",		2),
	S10_P1("Enter",			"p1 fire 3",	4),

	S10_SYSTEM_INPUTS
};

STDINPUTINFO(Gahaha)

static struct BurnInputInfo Ptblank3InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	S10_P1("P1 Start",		"p1 start",		7),
	S10_P1("P1 Trigger",	"mouse button 1",	4),
	A("P1 Gun X",			BIT_ANALOG_REL,	&DrvAnalog[0],	"mouse x-axis"	),
	A("P1 Gun Y",			BIT_ANALOG_REL,	&DrvAnalog[1],	"mouse y-axis"	),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	S10_P2("P2 Start",		"p2 start",		7),
	S10_P2("P2 Trigger",	"p2 fire 1",	4),
	A("P2 Gun X",			BIT_ANALOG_REL,	&DrvAnalog[2],	"p2 x-axis"	),
	A("P2 Gun Y",			BIT_ANALOG_REL,	&DrvAnalog[3],	"p2 y-axis"	),

	S10_SYSTEM_INPUTS
};

STDINPUTINFO(Ptblank3)

static struct BurnInputInfo G13jnrInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	S10_P1("P1 Start",		"p1 start",		7),
	S10_P1("P1 Trigger",	"mouse button 1",	5),
	A("P1 Scope X",			BIT_ANALOG_REL,	&DrvAnalog[0],	"mouse x-axis"	),
	A("P1 Scope Y",			BIT_ANALOG_REL,	&DrvAnalog[1],	"mouse y-axis"	),
	{"P1 Scope Sensor (toggle)", BIT_DIGITAL, DrvJoy4 + 0,	"p1 fire 3"	},
	S10_P1("Up Select",		"p1 up",		3),
	S10_P1("Down Select",	"p1 down",		2),
	S10_P1("Enter",			"p1 fire 2",	4),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},

	S10_SYSTEM_INPUTS
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(G13jnr)

static struct BurnInputInfo Namcos10InputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	S10_P1("P1 Start",		"p1 start",		7),
	S10_P1("P1 Up",			"p1 up",		3),
	S10_P1("P1 Down",		"p1 down",		2),
	S10_P1("P1 Left",		"p1 left",		1),
	S10_P1("P1 Right",		"p1 right",		0),
	S10_P1("P1 Button 1",	"p1 fire 1",	4),
	S10_P1("P1 Button 2",	"p1 fire 2",	5),
	S10_P1("P1 Button 3",	"p1 fire 3",	6),
	S10_P1("P1 Button 4",	"p1 fire 4",	8),
	S10_P1("P1 Button 5",	"p1 fire 5",	9),
	S10_P1("P1 Button 6",	"p1 fire 6",	10),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	S10_P2("P2 Start",		"p2 start",		7),
	S10_P2("P2 Up",			"p2 up",		3),
	S10_P2("P2 Down",		"p2 down",		2),
	S10_P2("P2 Left",		"p2 left",		1),
	S10_P2("P2 Right",		"p2 right",		0),
	S10_P2("P2 Button 1",	"p2 fire 1",	4),
	S10_P2("P2 Button 2",	"p2 fire 2",	5),
	S10_P2("P2 Button 3",	"p2 fire 3",	6),
	S10_P2("P2 Button 4",	"p2 fire 4",	8),
	S10_P2("P2 Button 5",	"p2 fire 5",	9),
	S10_P2("P2 Button 6",	"p2 fire 6",	10),

	S10_SYSTEM_INPUTS
};

STDINPUTINFO(Namcos10)

// two 8-way joysticks, three buttons each (GekiToride-Jong Space, Gamshara)
static struct BurnInputInfo Namcos10_3bInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	S10_P1("P1 Start",		"p1 start",		7),
	S10_P1("P1 Up",			"p1 up",		3),
	S10_P1("P1 Down",		"p1 down",		2),
	S10_P1("P1 Left",		"p1 left",		1),
	S10_P1("P1 Right",		"p1 right",		0),
	S10_P1("P1 Button 1",	"p1 fire 1",	4),
	S10_P1("P1 Button 2",	"p1 fire 2",	5),
	S10_P1("P1 Button 3",	"p1 fire 3",	6),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	S10_P2("P2 Start",		"p2 start",		7),
	S10_P2("P2 Up",			"p2 up",		3),
	S10_P2("P2 Down",		"p2 down",		2),
	S10_P2("P2 Left",		"p2 left",		1),
	S10_P2("P2 Right",		"p2 right",		0),
	S10_P2("P2 Button 1",	"p2 fire 1",	4),
	S10_P2("P2 Button 2",	"p2 fire 2",	5),
	S10_P2("P2 Button 3",	"p2 fire 3",	6),

	S10_SYSTEM_INPUTS
};

STDINPUTINFO(Namcos10_3b)

static struct BurnInputInfo StartrgnInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	S10_P1("P1 Start",		"p1 start",		7),
	S10_P1("P1 Button 1",	"p1 fire 1",	4),
	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},

	S10_SYSTEM_INPUTS
};

STDINPUTINFO(Startrgn)

static struct BurnInputInfo KonotakoInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	S10_P1("P1 Start",		"p1 start",		7),
	S10_P1("P1 Up",			"p1 up",		3),
	S10_P1("P1 Down",		"p1 down",		2),
	S10_P1("P1 Left",		"p1 left",		1),
	S10_P1("P1 Right",		"p1 right",		0),
	S10_P1("P1 Button 1",	"p1 fire 1",	4),
	S10_P1("P1 Button 2",	"p1 fire 2",	5),

	S10_P2("P2 Start",		"p2 start",		7),
	S10_P2("P2 Up",			"p2 up",		3),
	S10_P2("P2 Down",		"p2 down",		2),
	S10_P2("P2 Left",		"p2 left",		1),
	S10_P2("P2 Right",		"p2 right",		0),
	S10_P2("P2 Button 1",	"p2 fire 1",	4),
	S10_P2("P2 Button 2",	"p2 fire 2",	5),

	S10_SYSTEM_INPUTS
};

STDINPUTINFO(Konotako)

static struct BurnInputInfo NicetsukInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	S10_P1("Choose",		"p1 start",		7),
	S10_P1("Up",			"p1 up",		0),
	S10_P1("Down",			"p1 down",		1),
	S10_P1("Forehead",		"p1 fire 1",	8),
	S10_P2("Chest",			"p1 fire 2",	4),
	S10_P1("Back of Head",	"p1 fire 3",	9),
	S10_P1("Pedal",			"p1 fire 4",	5),
	S10_P1("Enter",			"p1 fire 5",	4),
	S10_P1("Down Select",	"p1 fire 6",	2),
	S10_P1("Up Select",		"p1 fire 7",	3),

	S10_SYSTEM_INPUTS
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Nicetsuk)

static struct BurnInputInfo SquizchsInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 coin"	},
	S10_P1("P1 Start",		"p1 start",		7),
	S10_P1("P1 Button 1",	"p1 fire 1",	3),
	S10_P1("P1 Button 2",	"p1 fire 2",	2),
	S10_P1("P1 Button 3",	"p1 fire 3",	1),
	S10_P1("P1 Button 4",	"p1 fire 4",	0),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 coin"	},
	S10_P2("P2 Start",		"p2 start",		7),
	S10_P2("P2 Button 1",	"p2 fire 1",	3),
	S10_P2("P2 Button 2",	"p2 fire 2",	2),
	S10_P2("P2 Button 3",	"p2 fire 3",	1),
	S10_P2("P2 Button 4",	"p2 fire 4",	0),

	S10_SYSTEM_INPUTS
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Squizchs)

#define S10_UNKNOWN_DIP(bit, name) \
	{0   , 0xfe, 0   ,    2, name							}, \
	{0x00, 0x01, bit, bit, "Off"							}, \
	{0x00, 0x01, bit, 0x00, "On"							},

static struct BurnDIPInfo Mrdrilr2DIPList[] =
{
	DIP_OFFSET(0x11)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	S10_UNKNOWN_DIP(0x80, "Unknown (SW1:1)")
	S10_UNKNOWN_DIP(0x40, "Unknown (SW1:2)")
	S10_UNKNOWN_DIP(0x20, "Unknown (SW1:3)")
	S10_UNKNOWN_DIP(0x10, "Unknown (SW1:4)")
	S10_UNKNOWN_DIP(0x08, "Unknown (SW1:5)")
	S10_UNKNOWN_DIP(0x04, "Unknown (SW1:6)")
	S10_UNKNOWN_DIP(0x02, "Unknown (SW1:7)")
	S10_UNKNOWN_DIP(0x01, "Unknown (SW1:8)")
};

STDDIPINFO(Mrdrilr2)

static struct BurnDIPInfo GahahaDIPList[] =
{
	DIP_OFFSET(0x16)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	S10_UNKNOWN_DIP(0x80, "Unknown (SW1:1)")
	S10_UNKNOWN_DIP(0x40, "Unknown (SW1:2)")
	S10_UNKNOWN_DIP(0x20, "Unknown (SW1:3)")
	S10_UNKNOWN_DIP(0x10, "Unknown (SW1:4)")
	S10_UNKNOWN_DIP(0x08, "Unknown (SW1:5)")
	S10_UNKNOWN_DIP(0x04, "Unknown (SW1:6)")
	S10_UNKNOWN_DIP(0x02, "Unknown (SW1:7)")
	{0   , 0xfe, 0   ,    2, "Service Mode (SW1:8)"		},
	{0x00, 0x01, 0x01, 0x01, "Off"						},
	{0x00, 0x01, 0x01, 0x00, "On"						},
};

STDDIPINFO(Gahaha)

static struct BurnDIPInfo Ptblank3DIPList[] =
{
	DIP_OFFSET(0x0d)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	{0   , 0xfe, 0   ,    2, "Service Mode (SW1:1)"		},
	{0x00, 0x01, 0x80, 0x80, "Off"						},
	{0x00, 0x01, 0x80, 0x00, "On"						},
	S10_UNKNOWN_DIP(0x40, "Unknown (SW1:2)")
	S10_UNKNOWN_DIP(0x20, "Unknown (SW1:3)")
	S10_UNKNOWN_DIP(0x10, "Unknown (SW1:4)")
	S10_UNKNOWN_DIP(0x08, "Unknown (SW1:5)")
	S10_UNKNOWN_DIP(0x04, "Unknown (SW1:6)")
	S10_UNKNOWN_DIP(0x02, "Unknown (SW1:7)")
	S10_UNKNOWN_DIP(0x01, "Unknown (SW1:8)")
};

STDDIPINFO(Ptblank3)

static struct BurnDIPInfo G13jnrDIPList[] =
{
	DIP_OFFSET(0x0d)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	{0x01, 0xff, 0xff, 0x0f, NULL						},

	S10_UNKNOWN_DIP(0x80, "Unknown (SW1:1, freezes the game)")
	S10_UNKNOWN_DIP(0x40, "Unknown (SW1:2)")
	S10_UNKNOWN_DIP(0x20, "Unknown (SW1:3)")
	S10_UNKNOWN_DIP(0x10, "Unknown (SW1:4)")
	S10_UNKNOWN_DIP(0x08, "Unknown (SW1:5)")
	S10_UNKNOWN_DIP(0x04, "Unknown (SW1:6)")
	S10_UNKNOWN_DIP(0x02, "Unknown (SW1:7)")
	{0   , 0xfe, 0   ,    2, "Show Crosshair (SW1:8)"	},
	{0x00, 0x01, 0x01, 0x01, "Off"						},
	{0x00, 0x01, 0x01, 0x00, "On"						},

	{0   , 0xfe, 0   ,    2, "MP3 Board Debug Mode"		},
	{0x01, 0x01, 0x08, 0x08, "Off"						},
	{0x01, 0x01, 0x08, 0x00, "On"						},
};

STDDIPINFO(G13jnr)

#define S10_UNKNOWN_DIPS_1_TO_7 \
	S10_UNKNOWN_DIP(0x80, "Unknown (SW1:1)") \
	S10_UNKNOWN_DIP(0x40, "Unknown (SW1:2)") \
	S10_UNKNOWN_DIP(0x20, "Unknown (SW1:3)") \
	S10_UNKNOWN_DIP(0x10, "Unknown (SW1:4)") \
	S10_UNKNOWN_DIP(0x08, "Unknown (SW1:5)") \
	S10_UNKNOWN_DIP(0x04, "Unknown (SW1:6)") \
	S10_UNKNOWN_DIP(0x02, "Unknown (SW1:7)")

#define S10_UNKNOWN_DIPS_2_TO_8 \
	S10_UNKNOWN_DIP(0x40, "Unknown (SW1:2)") \
	S10_UNKNOWN_DIP(0x20, "Unknown (SW1:3)") \
	S10_UNKNOWN_DIP(0x10, "Unknown (SW1:4)") \
	S10_UNKNOWN_DIP(0x08, "Unknown (SW1:5)") \
	S10_UNKNOWN_DIP(0x04, "Unknown (SW1:6)") \
	S10_UNKNOWN_DIP(0x02, "Unknown (SW1:7)") \
	S10_UNKNOWN_DIP(0x01, "Unknown (SW1:8)")

#define S10_SERVICE_DIP_SW1_1 \
	{0   , 0xfe, 0   ,    2, "Service Mode (SW1:1)"		}, \
	{0x00, 0x01, 0x80, 0x80, "Off"						}, \
	{0x00, 0x01, 0x80, 0x00, "On"						},

#define S10_MEMP3_DIPS \
	{0   , 0xfe, 0   ,    2, "MP3 Board Debug Mode"		}, \
	{0x01, 0x01, 0x08, 0x08, "Off"						}, \
	{0x01, 0x01, 0x08, 0x00, "On"						},

static struct BurnDIPInfo Namcos10DIPList[] =
{
	DIP_OFFSET(0x1b)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	S10_UNKNOWN_DIPS_1_TO_7
	S10_UNKNOWN_DIP(0x01, "Unknown (SW1:8)")
};

STDDIPINFO(Namcos10)

static struct BurnDIPInfo GjspaceDIPList[] =
{
	DIP_OFFSET(0x15)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	S10_SERVICE_DIP_SW1_1
	S10_UNKNOWN_DIPS_2_TO_8
};

STDDIPINFO(Gjspace)

static struct BurnDIPInfo GamsharaDIPList[] =
{
	DIP_OFFSET(0x15)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	S10_SERVICE_DIP_SW1_1
	// only exactly 0x6e gives the world version, anything else Japan
	{0   , 0xfe, 0   ,    2, "Region (SW1:2-8)"			},
	{0x00, 0x01, 0x7f, 0x7f, "Japan"					},
	{0x00, 0x01, 0x7f, 0x6e, "World"					},
};

STDDIPINFO(Gamshara)

static struct BurnDIPInfo StartrgnDIPList[] =
{
	DIP_OFFSET(0x07)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	S10_UNKNOWN_DIPS_1_TO_7
	S10_UNKNOWN_DIP(0x01, "Unknown (SW1:8)")
};

STDDIPINFO(Startrgn)

static struct BurnDIPInfo KonotakoDIPList[] =
{
	DIP_OFFSET(0x12)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	S10_UNKNOWN_DIPS_1_TO_7
	{0   , 0xfe, 0   ,    2, "Region (SW1:8)"			},
	{0x00, 0x01, 0x01, 0x00, "Export (Cristaltec license)"	},
	{0x00, 0x01, 0x01, 0x01, "Japan"					},
};

STDDIPINFO(Konotako)

static struct BurnDIPInfo NicetsukDIPList[] =
{
	DIP_OFFSET(0x0f)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	{0x01, 0xff, 0xff, 0x0f, NULL						},
	S10_UNKNOWN_DIPS_1_TO_7
	S10_UNKNOWN_DIP(0x01, "Unknown (SW1:8)")
	S10_MEMP3_DIPS
};

STDDIPINFO(Nicetsuk)

static struct BurnDIPInfo SquizchsDIPList[] =
{
	DIP_OFFSET(0x0f)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	{0x01, 0xff, 0xff, 0x0f, NULL						},
	S10_UNKNOWN_DIPS_1_TO_7
	S10_UNKNOWN_DIP(0x01, "Unknown (SW1:8)")
	S10_MEMP3_DIPS
};

STDDIPINFO(Squizchs)

// Type 1 decrypter (from ns10crypt.cpp)
static const INT32 crypt_init_sbox[16] = { 16, 16, 16, 0, 4, 9, 16, 16, 16, 8, 16, 1, 16, 9, 16, 5 };

#define B(x, n) (((x) >> (n)) & 1)

static UINT16 type1_decrypt(UINT16 c)
{
	const UINT8 k = crypt_counter;
	UINT16 plain = crypt_mask ^ BITSWAP16(c, 9, 13, 15, 7, 14, 8, 6, 10, 11, 12, 3, 5, 0, 1, 4, 2);

	UINT16 nbs =
		(B(k, 4) << 15) ^
		((B(c, 2) ^ B(c, 5)) << 14) ^
		(B(c, 0) << 13) ^
		((B(c, 4) | B(c, 5)) << 12) ^
		(B(k, 0) << 11) ^
		(B(c, 6) << 10) ^
		((B(c, 4) & B(k, 1)) << 8) ^
		(B(k, 3) << 6) ^
		((B(c, 3) | B(k, 7)) << 5) ^
		((B(c, 2) ^ B(k, 3)) << 4) ^
		(B(k, 2) << 3) ^
		((B(c, 7) & B(k, 7)) << 2) ^
		(B(k, 5) << 1) ^
		((B(c, 7) | B(k, 1)) << 0);

	crypt_mask = nbs ^ BITSWAP16(c, 6, 11, 3, 1, 13, 5, 15, 10, 2, 9, 8, 4, 0, 12, 7, 14)
					 ^ BITSWAP16(plain, 9, 7, 5, 2, 14, 4, 13, 8, 0, 15, 10, 1, 3, 6, 12, 11) ^ 0xecbe;
	crypt_counter++;

	return plain;
}

#undef B

// Type 2 decrypter (from mame's ns10crypt.cpp)
//
// Each mask bit is the parity of the previous 3 cipher words and the previous
// 3 plain words under a fixed bit mask: linear over GF(2), so it is the XOR
// of per-byte table lookups.

static inline INT32 parity64(UINT64 v)
{
	v ^= v >> 32; v ^= v >> 16; v ^= v >> 8; v ^= v >> 4; v ^= v >> 2; v ^= v >> 1;
	return (INT32)(v & 1);
}

static void type2_build_tables()
{
	t2_etab = (UINT16*)BurnMalloc(8 * 256 * sizeof(UINT16));
	t2_dtab = (UINT16*)BurnMalloc(8 * 256 * sizeof(UINT16));

	for (INT32 k = 0; k < 8; k++) {
		for (INT32 v = 0; v < 256; v++) {
			const UINT64 w = (UINT64)v << (8 * k);
			UINT16 e = 0, d = 0;
			for (INT32 j = 0; j < 16; j++) {
				e |= parity64(crypt_def->e[j] & w) << j;
				d |= parity64(crypt_def->d[j] & w) << j;
			}
			t2_etab[k * 256 + v] = e;
			t2_dtab[k * 256 + v] = d;
		}
	}
}

static inline UINT16 type2_linear(UINT64 pc, UINT64 pp)
{
	UINT16 m = 0;
	for (INT32 k = 0; k < 8; k++) {
		m ^= t2_etab[k * 256 + ((pc >> (8 * k)) & 0xff)];
		m ^= t2_dtab[k * 256 + ((pp >> (8 * k)) & 0xff)];
	}
	return m;
}

static UINT16 type2_decrypt(UINT16 c)
{
	const UINT16 plain = c ^ t2_mask;

	t2_prev_cipher = (t2_prev_cipher << 16) ^ c;
	t2_prev_plain = (t2_prev_plain << 16) ^ plain;

	t2_mask = type2_linear(t2_prev_cipher, t2_prev_plain) ^ crypt_def->x;

	if (crypt_def->type == CRYPT_TYPE2_TABLE) {
		UINT16 bit = (DrvNonlinear[t2_nonlinear_count >> 3] >> (7 - (t2_nonlinear_count & 7))) & 1;
		if (++t2_nonlinear_count >= (UINT32)nonlinear_bits) t2_nonlinear_count = 0;
		t2_mask ^= crypt_def->nonlinear_bit(bit);
	} else if (crypt_def->nonlinear) {
		t2_mask ^= crypt_def->nonlinear(t2_prev_cipher, t2_prev_plain);
	}

	return plain;
}

static const INT32 type2_init_sbox[16] = { 0, 12, 13, 6, 2, 4, 9, 8, 11, 1, 7, 15, 10, 5, 14, 3 };

static void crypt_switch_w(UINT16 data)
{
	if (crypt_def == NULL) return;

	if (data & 0x8000) {
		const INT32 iv = data & 0xf;
		if (crypt_def->type == CRYPT_TYPE1) {
			crypt_mask = crypt_init_sbox[iv];
			crypt_counter = 0;
		} else {
			if (crypt_def->iv) {
				t2_prev_cipher = crypt_def->iv(iv);
			} else {
				const INT32 s = type2_init_sbox[iv];
				t2_prev_cipher = (((s >> 3) & 1) << 15) | (((s >> 2) & 1) << 12) | (((s >> 1) & 1) << 11) | ((s & 1) << 8);
			}
			t2_prev_plain = 0;
			t2_mask = 0;
		}
		crypt_active = 1;
	} else {
		crypt_active = 0;
	}
}

static inline UINT16 crypt_decrypt(UINT16 c)
{
	return (crypt_def->type == CRYPT_TYPE1) ? type1_decrypt(c) : type2_decrypt(c);
}

// Intel 28F640J5 (16 bit)

static UINT16 flash_read(UINT32 a)
{
	a &= FLASH_WORDS - 1;

	switch (flash_mode) {
		case FM_READSTATUS:
		case FM_WRITEBUFFER2:
			return flash_status;
		case FM_WRITEBUFFER1:
			return 0x80;
		case FM_READID:
			switch (a & 0xff) {
				case 0: return 0x89;	// Intel
				case 1: return 0x15;	// 28F640J5
			}
			return 0;
	}

	return DrvFlash[a];
}

static void flash_write(UINT32 a, UINT16 d)
{
	a &= FLASH_WORDS - 1;

	switch (flash_mode)
	{
		case FM_NORMAL:
		case FM_READSTATUS:
		case FM_READID:
			switch (d & 0xff) {
				case 0xf0:
				case 0xff: flash_mode = FM_NORMAL; break;
				case 0x90: flash_mode = FM_READID; break;
				case 0x40:
				case 0x10: flash_mode = FM_WRITEPART1; break;
				case 0x50: flash_status = 0x80; flash_mode = FM_READSTATUS; break;
				case 0x20: flash_mode = FM_CLEARPART1; break;
				case 0x60: flash_mode = FM_SETMASTER; break;
				case 0x70: flash_mode = FM_READSTATUS; break;
				case 0xe8: flash_mode = FM_WRITEBUFFER1; break;
			}
		break;

		case FM_WRITEPART1:
			DrvFlash[a] &= d;
			flash_status = 0x80;
			flash_mode = FM_READSTATUS;
		break;

		case FM_CLEARPART1:
			if ((d & 0xff) == 0xd0) {
				// 128KB blocks
				for (UINT32 i = 0; i < 0x10000; i++) DrvFlash[(a & ~0xffff) + i] = 0xffff;
				flash_status = 0x80;	// (done straight away)
			} else {
				flash_status = 0x30;	// command sequence error
			}
			flash_mode = FM_READSTATUS;
		break;

		case FM_SETMASTER:
			flash_mode = FM_READSTATUS;
		break;

		case FM_WRITEBUFFER1:
			flash_wb_count = ((d > 0xf) ? 0xf : d) + 1;
			flash_wb_pos = 0;
			flash_status = 0x80;
			flash_mode = FM_WRITEBUFFER2;
		break;

		case FM_WRITEBUFFER2:
			if (flash_wb_pos < flash_wb_count) {
				if (flash_wb_pos == 0) flash_wb_start = a;
				if (a >= flash_wb_start + flash_wb_count) {
					flash_status = 0x30;
					flash_mode = FM_READSTATUS;
				} else {
					flash_wb[flash_wb_pos++] = d;
				}
			} else {
				if ((d & 0xff) == 0xd0) {
					for (UINT32 i = 0; i < flash_wb_count; i++)
						DrvFlash[(flash_wb_start + i) & (FLASH_WORDS - 1)] &= flash_wb[i];
					flash_status = 0x80;
				} else {
					flash_status = 0x30;
				}
				flash_mode = FM_READSTATUS;
			}
		break;
	}
}

// MEM(M) window, banks

static UINT16 range_r(UINT32 offset)	// offset in words
{
	if (bank_not_direct == 0) {
		return flash_read(0x100000 * bank_idx + offset);
	}

	UINT16 data;
	if (bank_idx < 0x10) {
		data = DrvNandROM[(0x100000 * bank_idx + offset) & (FLASH_WORDS - 1)];
	} else {
		const UINT8 *p = DrvDataROM + ((0x200000 * (bank_idx - 0x10) + offset * 2) & 0x1ffffff);
		data = p[0] | (p[1] << 8);
	}

	if (crypt_active) return crypt_decrypt(data);

	if (bank_idx < 0x10) data = unscramble(data ^ 0xaaaa);

	return data;
}

static void memm_nand_w(UINT32 offset, UINT16 data)
{
	if (bank_not_direct != 0) return;
	flash_write(offset, data);	// (no bank offset)
}

// Samsung K9F2808U0B NAND flash

static void nand_command_w(INT32 n, UINT8 data)
{
	nand_state *s = &nand[n];

	switch (data)
	{
		case 0xff:	// reset
			s->mode = NM_INIT;
			s->pointer_mode = NPM_A;
			s->status = (s->status & 0x80) | 0x40;
		break;

		case 0x00: s->mode = NM_READ; s->pointer_mode = NPM_A; s->addr_load_ptr = 0; break;
		case 0x01: s->mode = NM_READ; s->pointer_mode = NPM_B; s->addr_load_ptr = 0; break;
		case 0x50: s->mode = NM_READ; s->pointer_mode = NPM_C; s->addr_load_ptr = 0; break;

		case 0x80:	// page program
			s->mode = NM_PROGRAM;
			s->addr_load_ptr = 0;
			s->program_byte_count = 0;
			memset(s->pagereg, 0xff, NAND_PAGE);
		break;

		case 0x10:
		case 0x15:
			if (s->mode != NM_PROGRAM) { s->mode = NM_INIT; break; }
			if (s->page_addr < NAND_PAGES) {
				UINT8 *dst = DrvNand[n] + s->page_addr * NAND_PAGE;
				for (INT32 i = 0; i < NAND_PAGE; i++) dst[i] &= s->pagereg[i];
			}
			s->status = (s->status & 0x80) | 0x40;
			s->mode = NM_INIT;
		break;

		case 0x60:	// block erase
			s->mode = NM_ERASE;
			s->page_addr = 0;
			s->addr_load_ptr = 0;
		break;

		case 0xd0:
			if (s->mode != NM_ERASE) { s->mode = NM_INIT; break; }
			s->status &= 0x80;
			memset(DrvNand[n] + ((s->page_addr & ~31) % NAND_PAGES) * NAND_PAGE, 0xff, 32 * NAND_PAGE);
			s->status |= 0x40;
			s->mode = NM_INIT;
			if (s->pointer_mode == NPM_B) s->pointer_mode = NPM_A;
		break;

		case 0x70: s->mode = NM_READSTATUS; break;
		case 0x90: s->mode = NM_READID; s->addr_load_ptr = 0; break;

		default: s->mode = NM_INIT; break;
	}
}

static void nand_address_w(INT32 n, UINT8 data)
{
	nand_state *s = &nand[n];

	switch (s->mode)
	{
		case NM_READ:
		case NM_PROGRAM:
			if (s->addr_load_ptr == 0) {
				s->page_addr = 0;
				switch (s->pointer_mode) {
					case NPM_A: s->byte_addr = data; break;
					case NPM_B: s->byte_addr = data + 256; s->pointer_mode = NPM_A; break;
					case NPM_C: s->byte_addr = (data & 0x0f) + 512; break;
				}
			} else if (s->addr_load_ptr < 3) {
				const INT32 sh = (s->addr_load_ptr - 1) * 8;
				s->page_addr = (s->page_addr & ~(0xff << sh)) | (data << sh);
			}
			s->addr_load_ptr++;
		break;

		case NM_ERASE:
			if (s->addr_load_ptr < 2) {
				const INT32 sh = s->addr_load_ptr * 8;
				s->page_addr = (s->page_addr & ~(0xff << sh)) | (data << sh);
			}
			s->addr_load_ptr++;
		break;

		case NM_READID:
			if (s->addr_load_ptr == 0) s->byte_addr = data;
			s->addr_load_ptr++;
		break;
	}
}

static UINT8 nand_data_r8(INT32 n)
{
	nand_state *s = &nand[n];
	UINT8 r = 0;

	switch (s->mode)
	{
		case NM_READ:
			if (s->byte_addr < NAND_PAGE && s->page_addr < NAND_PAGES)
				r = DrvNand[n][s->page_addr * NAND_PAGE + s->byte_addr];
			else
				r = 0xff;
			s->byte_addr++;	// (no sequential row read on this part)
		break;

		case NM_READSTATUS:
			r = s->status & 0xc1;
		break;

		case NM_READID: {
			static const UINT8 id[2] = { 0xec, 0x73 };
			r = (s->byte_addr < 2) ? id[s->byte_addr] : 0;
			s->byte_addr++;
		}
		break;
	}

	return r;
}

static void nand_data_w8(INT32 n, UINT8 data)
{
	nand_state *s = &nand[n];

	if (s->mode == NM_PROGRAM) {
		if (s->program_byte_count++ < NAND_PAGE) s->pagereg[s->byte_addr] = data;
		s->byte_addr++;
		if (s->byte_addr == NAND_PAGE) s->byte_addr = (s->pointer_mode != NPM_C) ? 0 : 512;
	}
}

static inline INT32 nand_present(UINT32 n) { return n < (UINT32)nand_count; }

static UINT16 memn_data_r()
{
	if (!nand_present(nand_device_idx)) return 0xffff;

	UINT16 data = nand_data_r8(nand_device_idx) << 8;
	data |= nand_data_r8(nand_device_idx);

	if (crypt_active) return crypt_decrypt(data);

	// blocks 0 (bad block table) and 1 (settings) of the first chip are plain
	if (nand_device_idx == 0 && ((nand_address >> 8) & 0xffff) >> 5 < 2)
		return data;

	return unscramble(data ^ data_xor);
}

static void memn_data_w(UINT16 data)
{
	if (!nand_present(nand_device_idx)) return;
	nand_data_w8(nand_device_idx, data >> 8);
	nand_data_w8(nand_device_idx, data & 0xff);
}

static void pio_dma_read(UINT32 *ram, UINT32 addr, INT32 words)
{
	for (INT32 i = 0; i < words * 2; i++) {
		const UINT32 a = (addr + i * 2) & 0x3ffffe;
		UINT16 d = memn_data_r();
		UINT8 *p = (UINT8*)ram + a;
		p[0] = d & 0xff;
		p[1] = d >> 8;
	}
}

static void pio_dma_write(UINT32 *, UINT32, INT32)
{
}

// I2C (only acknowledges; nothing is attached)

static void i2c_update()
{
	UINT16 clock = i2c_dev_clock & i2c_host_clock & 1;
	UINT16 data = i2c_dev_data & i2c_host_data & 1;

	if (i2c_prev_data == data && i2c_prev_clock == clock) return;

	switch (i2c_mode) {
		case 0:	// idle
			if (clock && !data) {
				i2c_byte = 0;
				i2c_bit = 7;
				i2c_mode = 1;
			}
		break;
		case 1:	// receive byte
			if (clock && data && !i2c_prev_data) {
				i2c_mode = 0;
			} else if (clock && !i2c_prev_clock) {
				i2c_byte |= (data << i2c_bit);
				i2c_bit--;
				if (i2c_bit < 0) {
					i2c_mode = 2;
					i2c_dev_data = 0;
					data = 0;
				}
			}
		break;
		case 2:	// ack 1
			if (clock && !i2c_prev_clock) i2c_mode = 3;
		break;
		case 3:	// ack 0
			if (!clock && i2c_prev_clock) {
				i2c_dev_data = 1;
				data = i2c_host_data & 1;
				i2c_byte = 0;
				i2c_bit = 7;
				i2c_mode = 1;
			}
		break;
	}

	i2c_prev_data = data;
	i2c_prev_clock = clock;
}

static UINT16 exio_ident_r()
{
	const UINT8 resp = (game_flags & S10_EXIO) ? 0x30 : 0xff;	// 0x30: EXIO with CPU, 0xff: none
	UINT16 res = (exio_ident_byte >= 0x20) ? 3 : ((((resp >> exio_ident_bit) & 1) ? 3 : 0));

	exio_ident_bit--;
	if (exio_ident_bit == -1) {
		exio_ident_bit = 7;
		exio_ident_byte++;
	}
	return res;
}

// EXIO board (0x1fe00000 - 0x1febffff, over the top of the BIOS area)

#define EXIO_START		0x1fe00000
#define EXIO_END		0x1fec0000

static UINT16 exio_gun_r(INT32 n)
{
	// port ranges: X 0 - 0x13f, Y 0 - 0xef
	const INT32 player = n >> 2;
	const INT32 axis = (n >> 1) & 1;
	INT32 v = axis ? (BurnGunReturnY(player) * 0xef) / 255 : (BurnGunReturnX(player) * 0x13f) / 255;
	return (n & 1) ? (v >> 6) : (v & 0x3f);
}

static UINT16 exio_read16(UINT32 a)
{
	const UINT32 o = a - EXIO_START;

	if (o >= 0x06000 && o < 0x10000) {
		const UINT32 off = (o - 0x06000) >> 1;	// one RAM byte per 16 bit word
		return (off < 0x5000) ? DrvExioRAM[off] : 0;
	}
	if (o >= 0x10000 && o < 0x10004) return exio_ctrl;
	if (o >= 0x18000 && o < 0x18004) return (exio_bus_req == 1) ? 2 : 0;
	if (o >= 0x28000 && o < 0x28004) return exio_is_active ? 0x0101 : 0;
	if (o >= 0x50000 && o < 0x50004) return 0xffff;		// EXIO_IN1 (nothing used)
	if (o >= 0x58000 && o < 0x58004) return 0xffff;		// EXIO_IN2
	if (o >= 0x80000 && o < 0xc0000 && (o & 0x7ffc) == 0) {
		if (game_flags & S10_GUNS) return exio_gun_r((o - 0x80000) >> 15);
		return 0;
	}

	// not a register: the BIOS behind it
	const UINT32 b = a & 0x3ffffe;
	return DrvBiosROM[b] | (DrvBiosROM[b + 1] << 8);
}

static void exio_cpu_reset()
{
	tlcs900Open(0);
	tlcs900Reset();
	tlcs900Close();
}

static void exio_write16(UINT32 a, UINT16 d)
{
	const UINT32 o = a - EXIO_START;

	if (o >= 0x06000 && o < 0x10000) {
		const UINT32 off = (o - 0x06000) >> 1;
		if (off < 0x5000) DrvExioRAM[off] = d & 0xff;
		return;
	}
	if (o >= 0x10000 && o < 0x10004) {
		if ((d & 1) && !(exio_ctrl & 1)) {
			exio_cpu_reset();
			exio_cpu_running = 1;
		} else if (!(d & 1) && (exio_ctrl & 1)) {
			exio_cpu_running = 0;
		}
		exio_ctrl = d;
		return;
	}
	if (o >= 0x18000 && o < 0x18004) { exio_bus_req = d; return; }
}

// sub CPU side
static UINT8 exio_port_r(INT32)
{
	return 0;
}

static void exio_port_w(INT32 port, UINT8 data)
{
	if (port == 7) exio_analog_idx = data;		// which analog pair the program wants
	if (port == 8) exio_is_active |= (data != 0);	// (just to see the CPU is alive)
}

static UINT16 exio_analog_value(INT32 i)
{
	if (!(game_flags & S10_ANALOG)) return 0;
	// self centering levers; reversed axes
	static const INT32 reverse[8] = { 0, 1, 1, 0, 0, 1, 1, 0 };
	return ProcessAnalog(DrvAnalog[i], reverse[i], INPUT_DEADZONE, 0x00, 0xff) << 2;
}

static UINT16 exio_an_r(INT32 ch)
{
	if (ch > 1) return 0;
	return exio_analog_value((exio_analog_idx & 3) * 2 + ch);
}

// LC82310 MP3 decoder (MEM(P3))

static void lc_reset_playback()
{
	memset(lc.data, 0, sizeof(lc.data));
	memset(lc.pcm, 0, sizeof(lc.pcm));
	lc.data_count = 0;
	lc.pcm_count = 0;
	lc.pcm_idx = 0;
	lc.channels = 2;
	lc.found_stream = 0;
	if (lc_dec) drmp3dec_init(lc_dec);
}

static void lc_reset()
{
	lc.gain[0] = lc.gain[1] = 0;
	lc.csctl = lc.ckctl = lc.dictl = lc.doctl = 0;
	lc.ctl_bits = 0;
	lc.ctl_byte = 0;
	lc.ctl_out_byte = 0;
	lc.ctl_state = 0;
	lc.rate = 44100;
	lc.pos_frac = 0;
	lc.last[0] = lc.last[1] = 0;
	lc_reset_playback();
}

static void lc_command(UINT8 cmd, UINT8 param)
{
	if (cmd == 0x13 || cmd == 0x15) {	// output volume (L / R, guessed)
		static const double gain_table[0x4d] = {
			1.0, 30.0/31, 29.0/31, 28.0/31, 27.0/31, 26.0/31, 25.0/31, 24.0/31, 23.0/31, 22.0/31,
			21.0/31, 20.0/31, 19.0/31, 18.0/31, 17.0/31, 16.0/31, 15.0/31, 14.0/31, 13.0/31, 12.0/31,
			11.0/31, 10.0/31, 9.0/31, 8.5/31, 8.0/31, 7.0/31, 6.0/31, 5.5/31, 5.0/31, 4.5/31,
			4.0/31, 3.5/31, 3.0/31, 2.75/31, 2.5/31, 2.25/31, 2.0/31,
			(1.0 + 5.0/6)/31, (1.0 + 4.0/6)/31, (1.0 + 3.0/6)/31, (1.0 + 2.0/6)/31, (1.0 + 1.0/6)/31, 1.0/31,
			(33.0/34)/31, (32.0/34)/31, (31.0/34)/31, (30.0/34)/31, (29.0/34)/31, (28.0/34)/31, (27.0/34)/31,
			(26.0/34)/31, (25.0/34)/31, (24.0/34)/31, (23.0/34)/31, (22.0/34)/31, (21.0/34)/31, (20.0/34)/31,
			(19.0/34)/31, (18.0/34)/31, (17.0/34)/31, (16.0/34)/31, (15.0/34)/31, (14.0/34)/31, (13.0/34)/31,
			(12.0/34)/31, (11.0/34)/31, (10.0/34)/31, (9.0/34)/31, (8.0/34)/31, (7.0/34)/31, (6.0/34)/31,
			(5.0/34)/31, (4.0/34)/31, (3.0/34)/31, (2.0/34)/31, (1.0/34)/31, 0.0,
		};
		lc.gain[(cmd == 0x15) ? 1 : 0] = (INT32)(gain_table[(param > 0x4c) ? 0x4c : param] * 65536.0 + 0.5);
	}
}

static void lc_ckctl_w(INT32 state)
{
	if (lc.csctl == 0 && lc.ckctl == 0 && state == 1) {
		lc.ctl_byte |= lc.dictl << lc.ctl_bits;
		lc.ctl_bits++;
		if (lc.ctl_bits > 7) {
			if (lc.ctl_state == 0) {
				lc.ctl_out_byte = 0;
				lc.ctl_cmd = lc.ctl_byte;
				lc.ctl_state = 1;
			} else {
				lc_command(lc.ctl_cmd, lc.ctl_byte);
				lc.ctl_state = 0;
			}
			lc.ctl_byte = 0;
			lc.ctl_bits = 0;
		}
		lc.doctl = lc.ctl_out_byte & 1;
		lc.ctl_out_byte >>= 1;
	}
	lc.ckctl = state;
}

static inline INT32 lc_demand() { return lc.data_count < LC_BUFSIZE; }

static void lc_data_w(UINT8 data)
{
	if (lc.data_count >= LC_BUFSIZE) {
		memmove(lc.data, lc.data + 1, LC_BUFSIZE - 1);
		lc.data_count--;
	}
	lc.data[lc.data_count++] = data;
}

// decode the next frame; 0 when there isn't one (yet)
static INT32 lc_fill()
{
	lc.pcm_idx = 0;
	lc.pcm_count = 0;

	if (!lc.found_stream) {
		// want a few frames buffered first, so a frame header isn't
		// found in the middle of garbage
		if (lc.data_count < LC_BUFSIZE) return 0;
		lc.found_stream = 1;
	}

	drmp3dec_frame_info info;
	memset(&info, 0, sizeof(info));
	INT32 samples = drmp3dec_decode_frame(lc_dec, lc.data, lc.data_count, lc.pcm, &info);
	INT32 used = info.frame_bytes;

	if (samples <= 0 || used <= 0 || used > lc.data_count) {
		// a whole frame (or junk) that gave no samples, with more data after it: skip it
		if (samples <= 0 && used > 0 && used < lc.data_count) {
			memmove(lc.data, lc.data + used, lc.data_count - used);
			lc.data_count -= used;
			return 0;
		}
		if (lc.data_count >= LC_BUFSIZE) {
			memmove(lc.data, lc.data + 1, LC_BUFSIZE - 1);
			lc.data_count--;
		}
		return 0;
	}

	memmove(lc.data, lc.data + used, lc.data_count - used);
	lc.data_count -= used;

	if (info.channels == 1) {	// make it stereo
		for (INT32 i = samples - 1; i >= 0; i--) lc.pcm[i * 2 + 1] = lc.pcm[i * 2] = lc.pcm[i];
	}
	lc.channels = 2;
	lc.pcm_count = samples;
	if (info.sample_rate > 0) lc.rate = info.sample_rate;
	return 1;
}

// mix nLen samples at nBurnSoundRate into pOut
static void lc_update(INT16 *pOut, INT32 nLen)
{
	if (nLen <= 0 || nBurnSoundRate <= 0) return;

	const UINT32 step = (UINT32)(((UINT64)lc.rate << 16) / nBurnSoundRate);

	for (INT32 i = 0; i < nLen; i++) {
		INT32 l = 0, r = 0;

		if (lc.pcm_count > 0) {
			l = lc.pcm[lc.pcm_idx * 2 + 0];
			r = lc.pcm[lc.pcm_idx * 2 + 1];
		}

		lc.pos_frac += step;
		while (lc.pos_frac >= 0x10000) {
			lc.pos_frac -= 0x10000;
			if (lc.pcm_count > 0) {
				if (++lc.pcm_idx >= lc.pcm_count) lc.pcm_count = 0;
			}
			if (lc.pcm_count == 0 && !lc_fill()) {
				lc.pcm_idx = 0;
			}
		}

		l = (l * lc.gain[0]) >> 16;
		r = (r * lc.gain[1]) >> 16;

		if (pOut) {
			pOut[i * 2 + 0] = BURN_SND_CLIP(pOut[i * 2 + 0] + l);
			pOut[i * 2 + 1] = BURN_SND_CLIP(pOut[i * 2 + 1] + r);
		}
	}
}

// MEM(P3) sub CPU (TMP95C061)

static UINT8 mcu_read(UINT32 a)
{
	if (a >= 0x100000 && a < 0x100040) {
		UINT16 v = 0;
		switch (a & ~1) {
			case 0x100000: v = mp3_unk_val; break;
			case 0x100002: v = 0xfff0 | (DrvDips[1] & 0x0f); break;	// MEMP3_DIPSW
			case 0x100004: v = mp3_unk2_val; break;
			case 0x10000e: v = 1; break;	// DECODE PLD version
			case 0x100010: v = mp3_unk3_val; break;
			case 0x10001e: case 0x100020: case 0x100022: case 0x100024: case 0x100026:
			case 0x100028: case 0x10002a: case 0x10002c: v = 1; break;	// DRAM-C PLD version
			case 0x10002e: v = 1; break;	// NAND-C PLD version
			case 0x100032: v = mp3_stream_available; break;
		}
		return (a & 1) ? (v >> 8) : (v & 0xff);
	}
	return 0;
}

static void mcu_write(UINT32 a, UINT8 d)
{
	if (a >= 0x100000 && a < 0x100040) {
		const INT32 hi = a & 1;
		switch (a & ~1) {
			case 0x100000: mp3_unk_val = hi ? ((mp3_unk_val & 0xff) | (d << 8)) : ((mp3_unk_val & 0xff00) | d); break;
			case 0x100004: mp3_unk2_val = hi ? ((mp3_unk2_val & 0xff) | (d << 8)) : ((mp3_unk2_val & 0xff00) | d); break;
			case 0x100008:
				if (!hi) {
					subcomm_busy = 0;
					tlcs900SetIRQLine(TLCS900_INT5, CPU_IRQSTATUS_NONE);
				}
			break;
			case 0x100010: mp3_unk3_val = hi ? ((mp3_unk3_val & 0xff) | (d << 8)) : ((mp3_unk3_val & 0xff00) | d); break;
			case 0x100030:
				if (!hi) {
					lc_data_w(d);
				}
			break;
			case 0x100032:
				if (!hi) {
					INT32 avail = d & 1;
					if (mp3_stream_available && !avail) lc_reset_playback();
					mp3_stream_available = avail;
				}
			break;
		}
	}
}

static UINT8 mcu_port_r(INT32 port)
{
	switch (port) {
		case 7:  return (mp3_port7_data & ~1) | lc.doctl;
		case 10: return mp3_porta_data;
		case 11:
			return lc_demand() ? 1 : 0;
	}
	return 0;
}

static void mcu_port_w(INT32 port, UINT8 data)
{
	if (port == 7) {
		lc.csctl = (data >> 3) & 1;
		lc.dictl = (data >> 1) & 1;
		lc_ckctl_w((data >> 2) & 1);
		mp3_port7_data = data;
	} else if (port == 10) {
		mp3_porta_data = data;
	}
}

static UINT16 mcu_an_r(INT32 ch)
{
	if (!(game_flags & S10_SCOPE)) return 0;
	// P3_ANALOG1 = Y (reversed), P3_ANALOG2 = X, 0 - 0x3ff
	if (ch == 0) return 0x3ff - ((BurnGunReturnY(0) * 0x3ff) / 255);
	if (ch == 1) return (BurnGunReturnX(0) * 0x3ff) / 255;
	return 0;
}

// Main CPU memory map (physical addresses)
static UINT16 base_read16(UINT32 a)
{
	switch (a & ~1) {
		case 0x1fba0000: return 0xff00 | DrvDips[0];						// SYSTEM
		case 0x1fba0002: return exio_ident_r();
		case 0x1fba0004: return DrvInputs & 0xffff;							// IN1
		case 0x1fba0006: return DrvInputs >> 16;
		case 0x1fba0008: return i2c_dev_clock & i2c_host_clock & 1;
		case 0x1fba000a: return i2c_dev_data & i2c_host_data & 1;
		case 0x1fba001a: return int_state;
	}

	if (a >= 0x1fbf0000 && a < 0x1fbf0010) return 1;	// "CD drive present?" (none used here)

	return 0;
}

static INT32 base_write16(UINT32 a, UINT16 d)
{
	switch (a & ~1) {
		case 0x1fba0002: exio_ident_bit = 7; exio_ident_byte = 0; return 1;
		case 0x1fba0008: i2c_host_clock = d; i2c_update(); return 1;
		case 0x1fba000a: i2c_host_data = d; i2c_update(); return 1;
		case 0x1fba0012: case 0x1fba0014: case 0x1fba0016: case 0x1fba0018:
			int_state &= ~(1 << (((a & ~1) - 0x1fba0012) >> 1));
		return 1;
	}
	return 0;
}

static UINT16 main_read16(UINT32 a)
{
	a &= 0x1fffffff;

	if (a >= EXIO_START && a < EXIO_END) return exio_read16(a);

	if (board_type == BOARD_MEMM) {
		if (a >= 0x1f400000 && a < 0x1f600000) return range_r((a - 0x1f400000) >> 1);
		if (a >= 0x1fb40000 && a < 0x1fb60000) { bank_not_direct = 1; return 0; }
		return base_read16(a);
	}

	// MEM(N) / MEM(P3)
	if (board_type == BOARD_MEMP3) {
		if ((a & ~1) == 0x1f300006) return !subcomm_busy;
		if ((a & ~1) == 0x1f30000e) return 1;	// (needed to upload the sub CPU program)
		if (a >= 0x1f320000 && a < 0x1f340000) {
			const UINT32 w = (mcu_ram_bank * 0x10000 + ((a - 0x1f320000) >> 1)) & 0x3fffff;
			return DrvMcuRAM[w * 2] | (DrvMcuRAM[w * 2 + 1] << 8);
		}
	}

	switch (a & ~1) {
		case 0x1f400000: return 0;		// NAND ready / busy (never busy)
		case 0x1f450000: return memn_data_r();
		case 0x1f470000: return nand_ctrl_reg;
	}

	if (a >= 0x1f500000 && a < 0x1f600000) {
		const UINT32 o = a & 0xffffe;
		return DrvShare3[o] | (DrvShare3[o + 1] << 8);
	}

	return base_read16(a);
}

static UINT32 main_read32(UINT32 a)
{
	UINT16 lo = main_read16(a);	// (low half first: the decrypters are streams)
	UINT16 hi = main_read16(a + 2);
	return lo | (hi << 16);
}

static UINT8 main_read8(UINT32 a)
{
	return main_read16(a & ~1) >> ((a & 1) * 8);
}

static void main_write16(UINT32 a, UINT16 d)
{
	a &= 0x1fffffff;

	if (a >= EXIO_START && a < EXIO_END) { exio_write16(a, d); return; }

	if (board_type == BOARD_MEMM) {
		if (a >= 0x1f400000 && a < 0x1f600000) { memm_nand_w((a - 0x1f400000) >> 1, d); return; }
		if (a >= 0x1fb40000 && a < 0x1fb60000) {
			bank_idx = (a - 0x1fb40000) >> 1;
			bank_not_direct = (bank_idx >= 0x10);
			return;
		}
		if ((a & ~1) == 0x1f300000) { crypt_switch_w(d); return; }
		base_write16(a, d);
		return;
	}

	// MEM(N) / MEM(P3)
	if (board_type == BOARD_MEMP3) {
		switch (a & ~1) {
			case 0x1f300000:	// sub CPU program uploaded: start it
				if (d == 1) {
					tlcs900Open(0);
					tlcs900Reset();
					tlcs900Close();
					mcu_running = 1;
				}
			return;
			case 0x1f300006:	// command for the sub CPU
				tlcs900Open(0);
				tlcs900SetIRQLine(TLCS900_INT5, CPU_IRQSTATUS_ACK);
				tlcs900Close();
				subcomm_busy = 1;
			return;
			case 0x1f30000c: mcu_ram_bank = d; return;
		}
		if (a >= 0x1f320000 && a < 0x1f340000) {
			const UINT32 w = (mcu_ram_bank * 0x10000 + ((a - 0x1f320000) >> 1)) & 0x3fffff;
			DrvMcuRAM[w * 2] = d & 0xff;
			DrvMcuRAM[w * 2 + 1] = d >> 8;
			return;
		}
	} else {
		if ((a & ~1) == 0x1f300000) { crypt_switch_w(d); return; }
	}

	switch (a & ~1) {
		case 0x1f380000: crypt_switch_w(d); return;
		case 0x1f410000: if (nand_present(nand_device_idx)) nand_command_w(nand_device_idx, d & 0xff); return;
		case 0x1f420000:
			if (nand_present(nand_device_idx)) nand_address_w(nand_device_idx, d & 0xff);
			nand_address = (nand_address & 0xffff00) | (d & 0xff);
		return;
		case 0x1f430000:
			if (nand_present(nand_device_idx)) nand_address_w(nand_device_idx, d & 0xff);
			nand_address = (nand_address & 0xff00ff) | ((d & 0xff) << 8);
		return;
		case 0x1f440000:
			if (nand_present(nand_device_idx)) nand_address_w(nand_device_idx, d & 0xff);
			nand_address = (nand_address & 0x00ffff) | ((d & 0xff) << 16);
		return;
		case 0x1f450000: memn_data_w(d); return;
		case 0x1f460000: if ((nand_ctrl_reg & 4) == 0) nand_device_idx = d; return;
		case 0x1f470000: nand_ctrl_reg = d; return;
	}

	if (a >= 0x1f500000 && a < 0x1f600000) {
		const UINT32 o = a & 0xffffe;
		DrvShare3[o] = d & 0xff;
		DrvShare3[o + 1] = d >> 8;
		return;
	}

	base_write16(a, d);
}

static void main_write32(UINT32 a, UINT32 d)
{
	main_write16(a, d & 0xffff);
	main_write16(a + 2, d >> 16);
}

static void main_write8(UINT32 a, UINT8 d)
{
	a &= 0x1fffffff;

	// share RAM keeps byte writes
	if (board_type != BOARD_MEMM && a >= 0x1f500000 && a < 0x1f600000) {
		DrvShare3[a & 0xfffff] = d;
		return;
	}

	main_write16(a & ~1, (a & 1) ? (d << 8) : d);
}


static INT32 DrvDoReset()
{
	memset(AllRam, 0, RamEnd - AllRam);

	PsxReset();

	int_state = 0;

	i2c_dev_clock = i2c_dev_data = 1;
	i2c_host_clock = i2c_host_data = 1;
	i2c_prev_clock = i2c_prev_data = 1;
	i2c_mode = 0;
	i2c_byte = 0;
	i2c_bit = 0;

	exio_ident_bit = 0;
	exio_ident_byte = 0;

	io_timer = 0;

	bank_idx = 0;
	bank_not_direct = 0;

	crypt_active = 0;
	crypt_mask = 0;
	crypt_counter = 0;
	t2_mask = 0;
	t2_prev_cipher = t2_prev_plain = 0;
	t2_nonlinear_count = 0;

	flash_mode = FM_NORMAL;
	flash_status = 0x80;
	flash_wb_count = flash_wb_pos = flash_wb_start = 0;

	memset(nand, 0, sizeof(nand));
	for (INT32 i = 0; i < MAX_NAND; i++) nand[i].status = 0xc0;
	nand_ctrl_reg = 0;
	nand_device_idx = 0;
	nand_address = 0;

	exio_cpu_running = 0;
	exio_is_active = 0;
	exio_analog_idx = 0;
	exio_bus_req = 0;
	exio_ctrl = 0;

	mcu_running = 0;
	mcu_ram_bank = 0;
	mp3_unk_val = mp3_unk3_val = 0;
	mp3_unk2_val = 0xffff;
	mp3_port7_data = mp3_porta_data = 0;
	mp3_stream_available = 0;
	subcomm_busy = 0;

	if (game_flags & S10_EXIO || board_type == BOARD_MEMP3) {
		tlcs900Open(0);
		tlcs900Reset();
		tlcs900SetIRQLine(TLCS900_INT5, CPU_IRQSTATUS_NONE);
		tlcs900Close();
		if (board_type == BOARD_MEMP3) lc_reset();
	}

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvBiosROM		= Next; Next += 0x0400000;

	if (board_type == BOARD_MEMM) {
		DrvNandROM	= (UINT16*)Next; Next += FLASH_WORDS * 2;
		DrvDataROM	= Next; Next += 0x2000000;
	} else {
		for (INT32 i = 0; i < nand_count; i++) {
			DrvNand[i] = Next; Next += NAND_SIZE;
		}
		if (crypt_def && crypt_def->type == CRYPT_TYPE2_TABLE) {
			DrvNonlinear = Next; Next += 0x40000;
		}
	}

	DrvPalette		= (UINT32*)Next; Next += 96 * sizeof(UINT32);

	if (board_type == BOARD_MEMM) {
		DrvFlash	= (UINT16*)Next; Next += FLASH_WORDS * 2;
	}

	AllRam			= Next;

	if (board_type != BOARD_MEMM) {
		DrvShare3	= Next; Next += 0x100000;
	}
	if (game_flags & S10_EXIO) {
		DrvExioRAM		= Next; Next += 0x5000;
		DrvExioLowRAM	= Next; Next += 0x3000;
	}
	if (board_type == BOARD_MEMP3) {
		DrvMcuRAM	= Next; Next += 0x800000;
	}

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static void sub_cpu_init()
{
	tlcs900Init(0);
	tlcs900Open(0);

	if (board_type == BOARD_MEMP3) {
		tlcs900MapMemory(DrvMcuRAM, 0x800000, 0xffffff, MAP_RAM);
		tlcs900SetReadHandler(mcu_read);
		tlcs900SetWriteHandler(mcu_write);
		tlcs900SetPortHandlers(mcu_port_r, mcu_port_w);
		tlcs900SetAnalogHandler(mcu_an_r);
	} else {
		// EXIO: 0x100 - 0x2fff work RAM, shared RAM at 0x3000 - 0x7fff in every 32KB
		tlcs900MapMemory(DrvExioLowRAM + 0x100, 0x000100, 0x002fff, MAP_RAM);
		for (UINT32 base = 0; base < 0x1000000; base += 0x8000)
			tlcs900MapMemory(DrvExioRAM, base + 0x3000, base + 0x7fff, MAP_RAM);
		tlcs900SetPortHandlers(exio_port_r, exio_port_w);
		tlcs900SetAnalogHandler(exio_an_r);
	}

	tlcs900Close();
}

static void common_init_tail()
{
	PsxInit(0x400000, DrvBiosROM, 0x400000, 25372800, PSX_GPU_TYPE2, 1024);	// 101.4912MHz / 4
	PsxSetReadHandlers(main_read8, main_read16, main_read32);
	PsxSetWriteHandlers(main_write8, main_write16, main_write32);
	PsxSpuInit(50745600);	// 101.4912MHz / 2

	if (game_flags & S10_SNAPLEFT) PsxGpuSetSnapLeft(1);
	if (game_flags & S10_EXIO) PsxSetBiosOverlay(EXIO_START, EXIO_END);

	if (board_type != BOARD_MEMM) {
		PsxSetDmaReadCallback(5, pio_dma_read);
		PsxSetDmaWriteCallback(5, pio_dma_write);
	}

	if (game_flags & S10_EXIO || board_type == BOARD_MEMP3) sub_cpu_init();

	if (board_type == BOARD_MEMP3) {
		lc_dec = (drmp3dec*)BurnMalloc(sizeof(drmp3dec));
		drmp3dec_init(lc_dec);
	}

	if (crypt_def && crypt_def->type != CRYPT_TYPE1) type2_build_tables();

	if (game_flags & (S10_GUNS | S10_SCOPE)) BurnGunInit((game_flags & S10_GUNS) ? 2 : 1, true);

	GenericTilesInit();

	BurnSetRefreshRate(59.94);

	DrvDoReset();
}

static INT32 MemMInit(UINT16 (*pUnscramble)(UINT16), const S10Crypt *pCrypt)
{
	board_type = BOARD_MEMM;
	game_flags = 0;
	crypt_def = pCrypt;
	unscramble = pUnscramble;

	BurnAllocMemIndex();

	{
		// rom 0: program flash, roms 1 + 2: data mask ROMs
		if (BurnLoadRom((UINT8*)DrvNandROM, 0, 1)) return 1;
		if (BurnLoadRom(DrvDataROM + 0x0000000, 1, 1)) return 1;
		if (BurnLoadRom(DrvDataROM + 0x1000000, 2, 1)) return 1;

		// stored little endian: make the 16 bit words native
		UINT8 *b = (UINT8*)DrvNandROM;
		for (INT32 i = 0; i < FLASH_WORDS; i++) DrvNandROM[i] = b[i * 2] | (b[i * 2 + 1] << 8);

		memcpy(DrvFlash, DrvNandROM, FLASH_WORDS * 2);

		// the BIOS is the start of the flash, descrambled
		memset(DrvBiosROM, 0x55, 0x400000);
		for (INT32 i = 0; i < 0x62000 / 2; i++) {
			UINT16 w = unscramble(DrvNandROM[i] ^ 0xaaaa);
			DrvBiosROM[i * 2 + 0] = w & 0xff;
			DrvBiosROM[i * 2 + 1] = w >> 8;
		}
	}

	common_init_tail();

	return 0;
}

// copy (and descramble) NAND pages: the BIOS as the board's CPLD presents it
static void nand_copy(UINT8 *dst, UINT32 start_page, INT32 pages)
{
	for (UINT32 page = start_page; page < start_page + pages; page++) {
		const UINT8 *src = DrvNand[0] + page * NAND_PAGE;
		for (INT32 i = 0; i < 0x200; i += 2) {
			UINT16 w = unscramble((src[i + 1] | (src[i] << 8)) ^ data_xor);
			*dst++ = w & 0xff;
			*dst++ = w >> 8;
		}
	}
}

static INT32 MemNInit(INT32 nBoard, INT32 nNands, INT32 nFlags, UINT16 (*pUnscramble)(UINT16), const S10Crypt *pCrypt)
{
	board_type = nBoard;
	game_flags = nFlags;
	nand_count = nNands;
	crypt_def = pCrypt;
	unscramble = pUnscramble;
	data_xor = 0xaaaa;

	BurnAllocMemIndex();

	{
		for (INT32 i = 0; i < nand_count; i++) {
			if (BurnLoadRom(DrvNand[i], i, 1)) return 1;
		}

		if (crypt_def && crypt_def->type == CRYPT_TYPE2_TABLE) {
			struct BurnRomInfo ri;
			BurnDrvGetRomInfo(&ri, nand_count);
			if (BurnLoadRom(DrvNonlinear, nand_count, 1)) return 1;
			nonlinear_bits = ri.nLen * 8;
		}

		memset(DrvBiosROM, 0x55, 0x400000);
		nand_copy(DrvBiosROM, 0x40, 0xe0);
		nand_copy(DrvBiosROM + 0x20000, 0x120, 0x1f00);
	}

	common_init_tail();

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	PsxExit();

	if (game_flags & S10_EXIO || board_type == BOARD_MEMP3) tlcs900Exit();
	if (game_flags & (S10_GUNS | S10_SCOPE)) BurnGunExit();

	BurnFreeMemIndex();

	BurnFree(t2_etab);
	BurnFree(t2_dtab);
	BurnFree(lc_dec);

	memset(DrvNand, 0, sizeof(DrvNand));
	unscramble = NULL;
	crypt_def = NULL;

	return 0;
}

static void DrvPaletteInit()
{
	for (INT32 i = 0; i < 32; i++) {
		INT32 c = (i << 3) | (i >> 2);
		DrvPalette[i +  0] = BurnHighCol(c, 0, 0, 0);
		DrvPalette[i + 32] = BurnHighCol(0, c, 0, 0);
		DrvPalette[i + 64] = BurnHighCol(0, 0, c, 0);
	}
}

static INT32 DrvDraw()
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
		if (game_flags & (S10_GUNS | S10_SCOPE)) BurnGunResolutionChanged();
		return 1;
	}

	PsxGpuDrawDirect(pBurnDraw, nBurnPitch, nBurnBpp, nScreenWidth, nScreenHeight, DrvPalette);

	if (game_flags & (S10_GUNS | S10_SCOPE)) BurnGunDrawTargets();

	return 0;
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset();
	}

	PsxNewFrame();

	const INT32 has_sub = (game_flags & S10_EXIO) || board_type == BOARD_MEMP3;
	if (has_sub) {
		tlcs900Open(0);
		tlcs900NewFrame();
		tlcs900Close();
	}

	{
		service.Toggle(DrvJoy3[2]);	// the test switch is a slide switch

		// IN1 is active low
		UINT32 in = 0;
		for (INT32 i = 0; i < 8; i++) {
			in |= (DrvJoy1[i] & 1) << i;
			in |= (DrvJoy2[i] & 1) << (i + 8);
		}
		in |= (DrvJoy1[8] & 1) << 17;	// P1 buttons 4-6
		in |= (DrvJoy1[9] & 1) << 18;
		in |= (DrvJoy1[10] & 1) << 19;
		in |= (DrvJoy2[8] & 1) << 21;	// P2 buttons 4-6
		in |= (DrvJoy2[9] & 1) << 22;
		in |= (DrvJoy2[10] & 1) << 23;
		in |= (DrvJoy3[0] & 1) << 28;	// coin 2
		in |= (DrvJoy3[1] & 1) << 29;	// coin 1
		in |= (DrvJoy3[2] & 1) << 30;	// test (latched by service.Toggle)
		in |= (DrvJoy3[3] & 1) << 31;	// service
		DrvInputs = ~in;

		if (game_flags & S10_SCOPE) {
			// scope sensor (active high): a toggle here, so it needn't be held
			scope_sensor.Toggle(DrvJoy4[0]);	// (leaves the toggled state in DrvJoy4[0])
			if (DrvJoy4[0]) DrvInputs |= 0x08000000; else DrvInputs &= ~0x08000000;
		}

		if (game_flags & S10_GUNS) {
			BurnGunMakeInputs(0, DrvAnalog[0], DrvAnalog[1]);
			BurnGunMakeInputs(1, DrvAnalog[2], DrvAnalog[3]);
		}
		if (game_flags & S10_SCOPE) {
			BurnGunMakeInputs(0, DrvAnalog[0], DrvAnalog[1]);
		}
	}

	const double fps = 59.94;
	INT32 nInterleave = 263;
	INT32 nCyclesTotal[2] = { (INT32)(25372800 / fps), (INT32)(((board_type == BOARD_MEMP3) ? MCU_CLOCK : EXIO_CLOCK) / fps) };
	INT32 nCyclesDone[2] = { 0, 0 };
	INT32 vblank_line = 224;

	PsxSetFrameTiming(nCyclesTotal[0], nInterleave);

	if (has_sub) tlcs900Open(0);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		if (i == vblank_line) {
			// output the frame as it stands when vblank starts (as System 12): the
			// games kick the drawing of the next field right after it, so the GPU
			// thread gets a whole field to finish instead of being waited on
			if (pBurnDraw) DrvDraw();
			PsxVblank();
		}

		// 100Hz I/O interrupt (int10)
		io_timer += 100;
		if (io_timer >= (INT32)(fps * nInterleave)) {
			io_timer -= (INT32)(fps * nInterleave);
			int_state |= 8;
			PsxSetIRQ(PSX_IRQ_EXT);
		}

		CPU_RUN(0, Psx);

		if (has_sub) {
			const INT32 running = (board_type == BOARD_MEMP3) ? mcu_running : exio_cpu_running;
			if (running) {
				CPU_RUN(1, tlcs900);
			} else {
				CPU_IDLE(1, tlcs900);
			}
		}
	}

	if (has_sub) tlcs900Close();

	PsxSpuUpdate(pBurnSoundOut, nBurnSoundLen);

	if (board_type == BOARD_MEMP3) lc_update(pBurnSoundOut, nBurnSoundLen);

	return 0;
}

static INT32 DrvScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029702;
	}

	if (nAction & ACB_NVRAM) {
		if (board_type == BOARD_MEMM) {
			ScanVar(DrvFlash, FLASH_WORDS * 2, "Program Flash");
		} else {
			// block 1 of the first NAND holds the settings (the only writable block)
			ScanVar(DrvNand[0] + 32 * NAND_PAGE, 32 * NAND_PAGE, "NAND Settings Block");
		}
	}

	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(AllRam, RamEnd - AllRam, "Board RAM");
	}

	if (nAction & ACB_DRIVER_DATA) {
		PsxScan(nAction);

		if ((game_flags & S10_EXIO) || board_type == BOARD_MEMP3) {
			tlcs900Open(0);
			tlcs900Scan(nAction);
			tlcs900Close();
		}

		SCAN_VAR(int_state);
		SCAN_VAR(i2c_host_clock);
		SCAN_VAR(i2c_host_data);
		SCAN_VAR(i2c_dev_clock);
		SCAN_VAR(i2c_dev_data);
		SCAN_VAR(i2c_prev_clock);
		SCAN_VAR(i2c_prev_data);
		SCAN_VAR(i2c_mode);
		SCAN_VAR(i2c_bit);
		SCAN_VAR(i2c_byte);
		SCAN_VAR(exio_ident_bit);
		SCAN_VAR(exio_ident_byte);
		SCAN_VAR(io_timer);

		SCAN_VAR(bank_idx);
		SCAN_VAR(bank_not_direct);
		SCAN_VAR(crypt_active);
		SCAN_VAR(crypt_mask);
		SCAN_VAR(crypt_counter);
		SCAN_VAR(t2_mask);
		SCAN_VAR(t2_prev_cipher);
		SCAN_VAR(t2_prev_plain);
		SCAN_VAR(t2_nonlinear_count);

		SCAN_VAR(flash_mode);
		SCAN_VAR(flash_status);
		SCAN_VAR(flash_wb_count);
		SCAN_VAR(flash_wb_pos);
		SCAN_VAR(flash_wb_start);
		SCAN_VAR(flash_wb);

		SCAN_VAR(nand);
		SCAN_VAR(nand_ctrl_reg);
		SCAN_VAR(nand_device_idx);
		SCAN_VAR(nand_address);

		SCAN_VAR(exio_cpu_running);
		SCAN_VAR(exio_is_active);
		SCAN_VAR(exio_analog_idx);
		SCAN_VAR(exio_bus_req);
		SCAN_VAR(exio_ctrl);

		SCAN_VAR(mcu_running);
		SCAN_VAR(mcu_ram_bank);
		SCAN_VAR(mp3_unk_val);
		SCAN_VAR(mp3_unk2_val);
		SCAN_VAR(mp3_unk3_val);
		SCAN_VAR(mp3_port7_data);
		SCAN_VAR(mp3_porta_data);
		SCAN_VAR(mp3_stream_available);
		SCAN_VAR(subcomm_busy);

		if (board_type == BOARD_MEMP3) {
			SCAN_VAR(lc);
			ScanVar(lc_dec, sizeof(drmp3dec), "MP3 Decoder");
		}

		service.Scan();
		scope_sensor.Scan();

		if (game_flags & (S10_GUNS | S10_SCOPE)) BurnGunScan();
	}

	return 0;
}

// ---- MEM(M) ----

static UINT16 mrdrilr2_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xc, 0xd, 0xf, 0xe, 0xb, 0xa, 0x9, 0x8, 0x7, 0x6, 0x4, 0x1, 0x2, 0x5, 0x0, 0x3);
}

static const S10Crypt mrdrilr2_crypt = { CRYPT_TYPE1, { 0 }, { 0 }, 0, NULL, NULL, NULL };

static INT32 mrdrilr2Init()
{
	return MemMInit(mrdrilr2_unscramble, &mrdrilr2_crypt);
}


// Mr. Driller 2 (World, DR22 Ver.A)

static struct BurnRomInfo mrdrilr2RomDesc[] = {
	{ "dr22vera.1a",	0x0800000, 0x140eafb6, BRF_PRG | BRF_ESS }, //  0 program flash (with BIOS)
	{ "dr21ma1.1d",		0x1000000, 0x26dc6f55, BRF_PRG | BRF_ESS }, //  1 data
	{ "dr21ma2.2d",		0x1000000, 0x702556ff, BRF_PRG | BRF_ESS }, //  2
};

STD_ROM_PICK(mrdrilr2)
STD_ROM_FN(mrdrilr2)

struct BurnDriver BurnDrvMrdrilr2 = {
	"mrdrilr2", NULL, NULL, NULL, "2000",
	"Mr. Driller 2 (World, DR22 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, mrdrilr2RomInfo, mrdrilr2RomName, NULL, NULL, NULL, NULL, Mrdrilr2InputInfo, Mrdrilr2DIPInfo,
	mrdrilr2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Mr. Driller 2 (Japan, DR21 Ver.A)

static struct BurnRomInfo mrdrilr2jRomDesc[] = {
	{ "dr21vera.1a",	0x0800000, 0x03e0241e, BRF_PRG | BRF_ESS }, //  0 program flash (with BIOS)
	{ "dr21ma1.1d",		0x1000000, 0x26dc6f55, BRF_PRG | BRF_ESS }, //  1 data
	{ "dr21ma2.2d",		0x1000000, 0x702556ff, BRF_PRG | BRF_ESS }, //  2
};

STD_ROM_PICK(mrdrilr2j)
STD_ROM_FN(mrdrilr2j)

struct BurnDriver BurnDrvMrdrilr2j = {
	"mrdrilr2j", "mrdrilr2", NULL, NULL, "2000",
	"Mr. Driller 2 (Japan, DR21 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, mrdrilr2jRomInfo, mrdrilr2jRomName, NULL, NULL, NULL, NULL, Mrdrilr2InputInfo, Mrdrilr2DIPInfo,
	mrdrilr2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Mr. Driller 2 (US, DR23 Ver.A)

static struct BurnRomInfo mrdrilr2uRomDesc[] = {
	{ "dr23vera.1a",	0x0800000, 0x5f32b6fb, BRF_PRG | BRF_ESS }, //  0 program flash (with BIOS)
	{ "dr21ma1.1d",		0x1000000, 0x26dc6f55, BRF_PRG | BRF_ESS }, //  1 data
	{ "dr21ma2.2d",		0x1000000, 0x702556ff, BRF_PRG | BRF_ESS }, //  2
};

STD_ROM_PICK(mrdrilr2u)
STD_ROM_FN(mrdrilr2u)

struct BurnDriver BurnDrvMrdrilr2u = {
	"mrdrilr2u", "mrdrilr2", NULL, NULL, "2000",
	"Mr. Driller 2 (US, DR23 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, mrdrilr2uRomInfo, mrdrilr2uRomName, NULL, NULL, NULL, NULL, Mrdrilr2InputInfo, Mrdrilr2DIPInfo,
	mrdrilr2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// ---- MEM(N) ----

// GAHAHA Ippatsudou (World, GID2 Ver.A)

static UINT16 gahaha_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xd, 0xe, 0xc, 0xf, 0xa, 0x8, 0xb, 0x9, 0x6, 0x7, 0x4, 0x5, 0x0, 0x3, 0x2, 0x1);
}

static UINT16 gahaha_nonlinear(UINT64, UINT64)
{
	return 0;
}

static const S10Crypt gahaha_crypt = {
	CRYPT_TYPE2,
	{
		0x0000000010a08200ULL, 0x00000000001b0204ULL, 0x00004ba503024016ULL, 0x0000000000000004ULL,
		0x0000000000000240ULL, 0x0000000088080180ULL, 0x000011821ce50066ULL, 0x000000000a204200ULL,
		0x0000000014018800ULL, 0x00000000000000a0ULL, 0x0000000000000412ULL, 0x0000000000004002ULL,
		0x000000003100c002ULL, 0x0000000000002100ULL, 0x00000000084000a4ULL, 0x0000000031010180ULL,
	}, {
		0x0000000000808000ULL, 0x0000004400130200ULL, 0x0000021804a54036ULL, 0x0000000000000014ULL,
		0x0000000000000240ULL, 0x0000000085000100ULL, 0x000008ca15400166ULL, 0x000000009822c280ULL,
		0x0000000014008008ULL, 0x00000000000010a0ULL, 0x0000000000000016ULL, 0x0000000000004002ULL,
		0x000000003120c000ULL, 0x0000000000002100ULL, 0x0000000018e002a6ULL, 0x00000000a19121a0ULL,
	},
	0xaea7, gahaha_nonlinear, NULL, NULL
};

static INT32 gahahaInit()
{
	return MemNInit(BOARD_MEMN, 3, S10_EXIO | S10_ANALOG, gahaha_unscramble, &gahaha_crypt);
}

static struct BurnRomInfo gahahaRomDesc[] = {
	{ "gid2vera_0.8e",	0x1080000, 0xd7888ca3, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "gid2vera_1.8d",	0x1080000, 0x102932a7, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "gid2vera_2.7e",	0x1080000, 0xdf8ec017, BRF_PRG | BRF_ESS }, //  2 NAND 2
};

STD_ROM_PICK(gahaha)
STD_ROM_FN(gahaha)

struct BurnDriver BurnDrvGahaha = {
	"gahaha", NULL, NULL, NULL, "2000",
	"GAHAHA Ippatsudou (World, GID2 Ver.A)\0", NULL, "Namco / Metro", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_MISC, 0,
	NULL, gahahaRomInfo, gahahaRomName, NULL, NULL, NULL, NULL, GahahaInputInfo, GahahaDIPInfo,
	gahahaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Point Blank 3 (World, GNN2 Ver.A)

static UINT16 ptblank3_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xd, 0xc, 0xf, 0xe, 0x8, 0x9, 0xb, 0xa, 0x5, 0x7, 0x4, 0x6, 0x1, 0x0, 0x2, 0x3);
}

static UINT16 ptblank3_nonlinear_bit(UINT16 bit)
{
	return bit << 11;
}

static const S10Crypt ptblank3_crypt = {
	CRYPT_TYPE2_TABLE,
	{
		0x0000000057001200ULL, 0x00000000000000a4ULL, 0x0000000000000150ULL, 0x0000000000008004ULL,
		0x0000000057002204ULL, 0x0000000009001000ULL, 0x0000000000102000ULL, 0x0000000064004888ULL,
		0x0000000000100008ULL, 0x000000a0c0980600ULL, 0x000000001801c020ULL, 0x00005810881a09c0ULL,
		0x0000000400980600ULL, 0x0000000000000300ULL, 0x0000000000000080ULL, 0x0000000000a00c0aULL,
	}, {
		0x0000000041051000ULL, 0x0000000000000024ULL, 0x0000000000000050ULL, 0x0000000000008004ULL,
		0x0000000041052200ULL, 0x0000000009401100ULL, 0x0000000000122000ULL, 0x0000000004100898ULL,
		0x0000000000120088ULL, 0x0000000040a80400ULL, 0x0000000019004000ULL, 0x000001859830281dULL,
		0x0000002400880201ULL, 0x0000000000000300ULL, 0x00000000000000c0ULL, 0x0000000000000408ULL,
	},
	0xe1b8, NULL, ptblank3_nonlinear_bit, NULL
};

static INT32 ptblank3Init()
{
	return MemNInit(BOARD_MEMN, 2, S10_EXIO | S10_GUNS, ptblank3_unscramble, &ptblank3_crypt);
}

static struct BurnRomInfo ptblank3RomDesc[] = {
	{ "gnn2vera_0.8e",		0x1080000, 0x5ae03e23, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "gnn2vera_1.8d",		0x1080000, 0x82d2cfb5, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "ptblank3_nonlinear",	0x002ec00, 0x5997d7dd, BRF_PRG | BRF_ESS }, //  2 decrypter bit table
};

STD_ROM_PICK(ptblank3)
STD_ROM_FN(ptblank3)

struct BurnDriver BurnDrvPtblank3 = {
	"ptblank3", NULL, NULL, NULL, "2000",
	"Point Blank 3 (World, GNN2 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, ptblank3RomInfo, ptblank3RomName, NULL, NULL, NULL, NULL, Ptblank3InputInfo, Ptblank3DIPInfo,
	ptblank3Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Gunbalina (Japan, GNN1 Ver.A)

static struct BurnRomInfo gunbalinaRomDesc[] = {
	{ "gnn1a.8e",			0x1080000, 0x2371aaba, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "gnn1a.8d",			0x1080000, 0x6cd343e0, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "ptblank3_nonlinear",	0x002ec00, 0x5997d7dd, BRF_PRG | BRF_ESS }, //  2 decrypter bit table
};

STD_ROM_PICK(gunbalina)
STD_ROM_FN(gunbalina)

struct BurnDriver BurnDrvGunbalina = {
	"gunbalina", "ptblank3", NULL, NULL, "2000",
	"Gunbalina (Japan, GNN1 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, gunbalinaRomInfo, gunbalinaRomName, NULL, NULL, NULL, NULL, Ptblank3InputInfo, Ptblank3DIPInfo,
	ptblank3Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// GAHAHA Ippatsudou 2 (Japan, GIS1 Ver.A)

static UINT16 gahaha2_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xe, 0xc, 0xf, 0xd, 0xa, 0x9, 0x8, 0xb, 0x4, 0x5, 0x6, 0x7, 0x0, 0x1, 0x3, 0x2);
}

static UINT16 gahaha2_nonlinear(UINT64 pc, UINT64 pp)
{
	const UINT64 m = pc ^ pp;
	return (UINT16)((1 & ((m >> 26) ^ (m >> 37)) & (m >> 46)) * 0x8860);
}

static const S10Crypt gahaha2_crypt = {
	CRYPT_TYPE2,
	{
		0x0000000080064001ULL, 0x000000000a000104ULL, 0x0000018220912000ULL, 0x0000000001822010ULL,
		0x00000000000001a0ULL, 0x00000481a4220004ULL, 0x0000a11490041269ULL, 0x0000000000000810ULL,
		0x000000000a008200ULL, 0x00000000010b0010ULL, 0x0000000052108820ULL, 0x0000042209a00258ULL,
		0x0000000001820401ULL, 0x0000000090040040ULL, 0x0000000000001002ULL, 0x0000209008020004ULL,
	}, {
		0x0000000000020001ULL, 0x000000000a000024ULL, 0x0000018000830400ULL, 0x0000000001802002ULL,
		0x0000000000000130ULL, 0x0000200110060004ULL, 0x00000581080c1260ULL, 0x0000000000000810ULL,
		0x000000000a008040ULL, 0x0000000021bf0010ULL, 0x0000000040588820ULL, 0x0000003000220210ULL,
		0x0000000001800400ULL, 0x0000000090000040ULL, 0x0000000000009002ULL, 0x00000403a5020004ULL,
	},
	0x925a, gahaha2_nonlinear, NULL, NULL
};

static INT32 gahaha2Init()
{
	return MemNInit(BOARD_MEMN, 3, S10_EXIO | S10_ANALOG, gahaha2_unscramble, &gahaha2_crypt);
}

static struct BurnRomInfo gahaha2RomDesc[] = {
	{ "gis1vera_0.8e",    0x1080000, 0xd1e4a8b8, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "gis1vera_1.8d",    0x1080000, 0xeeb680ac, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "gis1vera_2.7e",    0x1080000, 0xd22c9ee1, BRF_PRG | BRF_ESS }, //  2 NAND 2
};

STD_ROM_PICK(gahaha2)
STD_ROM_FN(gahaha2)

struct BurnDriver BurnDrvGahaha2 = {
	"gahaha2", NULL, NULL, NULL, "2001",
	"GAHAHA Ippatsudou 2 (Japan, GIS1 Ver.A)\0", NULL, "Namco / Metro", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_MISC, 0,
	NULL, gahaha2RomInfo, gahaha2RomName, NULL, NULL, NULL, NULL, GahahaInputInfo, GahahaDIPInfo,
	gahaha2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// GekiToride-Jong Space (10011 Ver.A)

static UINT16 gjspace_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0x8, 0xa, 0x6, 0x5, 0x7, 0xe, 0x4, 0xf, 0xd, 0x9, 0x1, 0x0, 0x2, 0xb, 0xc, 0x3);
}

static const S10Crypt gjspace_crypt = {
	CRYPT_TYPE2,
	{
		0x0000000000000240ULL, 0x0000d617eb0f1ab1ULL, 0x00000000451111c0ULL, 0x00000000013b1f44ULL,
		0x0000aab0b356abceULL, 0x00007ca76b89602aULL, 0x0000000000001800ULL, 0x00000000031d1303ULL,
		0x0000000000000801ULL, 0x0000000030111160ULL, 0x0000000001ab3978ULL, 0x00000000c131b160ULL,
		0x0000000000001110ULL, 0x0000000000008002ULL, 0x00000000e1113540ULL, 0x0000d617fdce8bfcULL,
	}, {
		0x0000000000008240ULL, 0x000000002f301ab1ULL, 0x00000000050011c0ULL, 0x00000000412817c4ULL,
		0x00000004c338abc6ULL, 0x000000046108602aULL, 0x0000000000005800ULL, 0x00000000c3081347ULL,
		0x0000000000000801ULL, 0x0000000061001160ULL, 0x0000000061183978ULL, 0x00000000e520b142ULL,
		0x0000000000001101ULL, 0x000000000000a002ULL, 0x0000000029001740ULL, 0x00000000a4309bfcULL,
	},
	0x2e7f, NULL, NULL, NULL
};

static INT32 gjspaceInit()
{
	return MemNInit(BOARD_MEMN, 4, 0, gjspace_unscramble, &gjspace_crypt);
}

static struct BurnRomInfo gjspaceRomDesc[] = {
	{ "10011.8e",         0x1080000, 0xc581bca7, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "10011.8d",         0x1080000, 0x7fb4a3fe, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "10011.7e",         0x1080000, 0x31bfc843, BRF_PRG | BRF_ESS }, //  2 NAND 2
	{ "10011.7d",         0x1080000, 0x15d83649, BRF_PRG | BRF_ESS }, //  3 NAND 3
};

STD_ROM_PICK(gjspace)
STD_ROM_FN(gjspace)

struct BurnDriver BurnDrvGjspace = {
	"gjspace", NULL, NULL, NULL, "2001",
	"GekiToride-Jong Space (10011 Ver.A)\0", NULL, "Namco / Metro", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, gjspaceRomInfo, gjspaceRomName, NULL, NULL, NULL, NULL, Namcos10_3bInputInfo, GjspaceDIPInfo,
	gjspaceInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Kotoba no Puzzle Mojipittan (Japan, KPM1 Ver.A)

static UINT16 knpuzzle_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xe, 0xf, 0xc, 0xd, 0xa, 0x8, 0xb, 0x9, 0x4, 0x5, 0x6, 0x7, 0x1, 0x3, 0x0, 0x2);
}

static UINT16 knpuzzle_nonlinear(UINT64 pc, UINT64 pp)
{
	const UINT64 m = pc ^ pp;
	return (UINT16)(((m >> 0x13) & (parity64(0x0000000014001290ULL & pc) ^ parity64(0x0000000000021290ULL & pp)) & 1) << 1);
}

static const S10Crypt knpuzzle_crypt = {
	CRYPT_TYPE2,
	{
		0x00000000c0a4208cULL, 0x00000000204100a8ULL, 0x000000000c0306a0ULL, 0x000000000819e944ULL,
		0x0000000000001400ULL, 0x0000000000000061ULL, 0x000000000141401cULL, 0x0000000000000020ULL,
		0x0000000001418010ULL, 0x00008d6a1eb690cfULL, 0x00008d6a4d3b90ceULL, 0x0000000000004201ULL,
		0x00000000012c00a2ULL, 0x000000000c0304a4ULL, 0x0000000000000500ULL, 0x0000000000000980ULL,
	}, {
		0x000000002a22608cULL, 0x00000000002300a8ULL, 0x0000000000390ea0ULL, 0x000000000100a9c4ULL,
		0x0000000000001400ULL, 0x0000000000000041ULL, 0x0000000003014014ULL, 0x0000000000000022ULL,
		0x0000000003010110ULL, 0x00000800031a80cfULL, 0x00000800003398deULL, 0x0000000000004200ULL,
		0x00000000012a04a2ULL, 0x00000000003984a4ULL, 0x0000000000000700ULL, 0x0000000000000882ULL,
	},
	0x01e2, knpuzzle_nonlinear, NULL, NULL
};

static INT32 knpuzzleInit()
{
	return MemNInit(BOARD_MEMN, 3, 0, knpuzzle_unscramble, &knpuzzle_crypt);
}

static struct BurnRomInfo knpuzzleRomDesc[] = {
	{ "kpm1vera_0.8e",    0x1080000, 0x4b4255da, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "kpm1vera_1.8d",    0x1080000, 0x644595a6, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "kpm1vera_2.7e",    0x1080000, 0x6bf164e5, BRF_PRG | BRF_ESS }, //  2 NAND 2
};

STD_ROM_PICK(knpuzzle)
STD_ROM_FN(knpuzzle)

struct BurnDriver BurnDrvKnpuzzle = {
	"knpuzzle", NULL, NULL, NULL, "2001",
	"Kotoba no Puzzle Mojipittan (Japan, KPM1 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, knpuzzleRomInfo, knpuzzleRomName, NULL, NULL, NULL, NULL, Namcos10InputInfo, Namcos10DIPInfo,
	knpuzzleInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Mr. Driller G (Japan, DRG1 Ver.A)

static UINT16 mrdrilrg_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xe, 0xc, 0xf, 0xd, 0xa, 0x9, 0x8, 0xb, 0x4, 0x5, 0x6, 0x7, 0x0, 0x1, 0x3, 0x2);
}

static UINT16 mrdrilrg_nonlinear(UINT64 pc, UINT64 pp)
{
	const UINT64 m = pc ^ pp;
	return (UINT16)((1 & parity64(m & 0x120100400000ULL) & parity64(m & 0x11800020000ULL)) * 0x11);
}

static UINT64 mrdrilrg_iv(INT32 iv)
{
	static const UINT64 values[16] = {
		0x0000, 0x0000, 0x0000, 0x2000, 0x801a, 0x6000, 0x0002, 0x0000,
		0x0000, 0x0018, 0x0000, 0x0420, 0x0000, 0x8800, 0x0000, 0xc000,
	};
	return values[iv & 0x0f];
}

static const S10Crypt mrdrilrg_crypt = {
	CRYPT_TYPE2,
	{
		0x0000115c68620401ULL, 0x0000008102802094ULL, 0x00000081a65270a8ULL, 0x0000000000810010ULL,
		0x00004c2c080f3059ULL, 0x00000081470a9500ULL, 0x000000816a123009ULL, 0x00000081a2b23038ULL,
		0x00002d18a06b9000ULL, 0x000001186c02000cULL, 0x00000081a2b2704cULL, 0x0000702811016302ULL,
		0x00000081470a1122ULL, 0x0000000000006200ULL, 0x00009170ac403013ULL, 0x0000000000001044ULL,
	}, {
		0x0000115c68620401ULL, 0x0000008102802094ULL, 0x00000081a65270a8ULL, 0x0000000000810010ULL,
		0x00004c2c080f3059ULL, 0x00000081470a9500ULL, 0x000000816a123009ULL, 0x00000081a2b23038ULL,
		0x00002d18a06b9000ULL, 0x000001186c02000cULL, 0x00000081a2b2704cULL, 0x0000702811016302ULL,
		0x00000081470a1122ULL, 0x0000000000006200ULL, 0x00009170ac403013ULL, 0x0000000000001044ULL,
	},
	0x0000, mrdrilrg_nonlinear, NULL, mrdrilrg_iv
};

static INT32 mrdrilrgInit()
{
	return MemNInit(BOARD_MEMN, 3, 0, mrdrilrg_unscramble, &mrdrilrg_crypt);
}

static struct BurnRomInfo mrdrilrgRomDesc[] = {
	{ "0.8e",             0x1080000, 0x4b61ac62, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "1.8d",             0x1080000, 0xc87b5e86, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "2.7e",             0x1080000, 0xe0a9339f, BRF_PRG | BRF_ESS }, //  2 NAND 2
};

STD_ROM_PICK(mrdrilrg)
STD_ROM_FN(mrdrilrg)

struct BurnDriver BurnDrvMrdrilrg = {
	"mrdrilrg", NULL, NULL, NULL, "2001",
	"Mr. Driller G (Japan, DRG1 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, mrdrilrgRomInfo, mrdrilrgRomName, NULL, NULL, NULL, NULL, Mrdrilr2InputInfo, Mrdrilr2DIPInfo,
	mrdrilrgInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Uchuu Daisakusen: Chocovader Contactee (Japan, CVC1 Ver.A)

static UINT16 chocovdr_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xd, 0xc, 0xe, 0xf, 0x9, 0x8, 0xa, 0xb, 0x4, 0x7, 0x6, 0x5, 0x0, 0x3, 0x2, 0x1);
}

static UINT16 chocovdr_nonlinear(UINT64 pc, UINT64 pp)
{
	const UINT64 m = pc ^ pp;
	return (UINT16)(((m >> 9) & (parity64(0x0000000010065810ULL & pc) ^ parity64(0x0000000021005810ULL & pp)) & 1) << 10);
}

static const S10Crypt chocovdr_crypt = {
	CRYPT_TYPE2,
	{
		0x00005239351ec1daULL, 0x0000000000008090ULL, 0x0000000048264808ULL, 0x0000000000004820ULL,
		0x0000000000000500ULL, 0x0000000058ff5a54ULL, 0x00000000d8220208ULL, 0x00005239351e91d3ULL,
		0x000000009a1dfaffULL, 0x0000000090040001ULL, 0x0000000000000100ULL, 0x0000000000001408ULL,
		0x0000000032efd3f1ULL, 0x00000000000000d0ULL, 0x0000000032efd2d7ULL, 0x0000000000000840ULL,
	}, {
		0x00002000410485daULL, 0x0000000000008081ULL, 0x0000000008044088ULL, 0x0000000000004802ULL,
		0x0000000000000500ULL, 0x00000000430cda54ULL, 0x0000000010000028ULL, 0x00002000410491dbULL,
		0x000000001100fafeULL, 0x0000000018040001ULL, 0x0000000000000010ULL, 0x0000000000000508ULL,
		0x000000006800d3f5ULL, 0x0000000000000058ULL, 0x000000006800d2d5ULL, 0x0000000000001840ULL,
	},
	0x5b22, chocovdr_nonlinear, NULL, NULL
};

static INT32 chocovdrInit()
{
	return MemNInit(BOARD_MEMN, 5, 0, chocovdr_unscramble, &chocovdr_crypt);
}

static struct BurnRomInfo chocovdrRomDesc[] = {
	{ "0.8e",             0x1080000, 0x330d86d3, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "1.8d",             0x1080000, 0x4aecd6fc, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "2.7e",             0x1080000, 0xac212e5a, BRF_PRG | BRF_ESS }, //  2 NAND 2
	{ "3.7d",             0x1080000, 0x907d3d15, BRF_PRG | BRF_ESS }, //  3 NAND 3
	{ "4.6e",             0x1080000, 0x1ed957dd, BRF_PRG | BRF_ESS }, //  4 NAND 4
};

STD_ROM_PICK(chocovdr)
STD_ROM_FN(chocovdr)

struct BurnDriver BurnDrvChocovdr = {
	"chocovdr", NULL, NULL, NULL, "2002",
	"Uchuu Daisakusen: Chocovader Contactee (Japan, CVC1 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, chocovdrRomInfo, chocovdrRomName, NULL, NULL, NULL, NULL, Namcos10InputInfo, Namcos10DIPInfo,
	chocovdrInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Gamshara (20020912A / 10021 Ver.A)

static UINT16 gamshara_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xd, 0xc, 0xf, 0xe, 0x8, 0x9, 0xb, 0xa, 0x5, 0x7, 0x4, 0x6, 0x0, 0x1, 0x2, 0x3);
}

static UINT16 gamshara_nonlinear(UINT64 pc, UINT64 pp)
{
	const UINT64 m = pc ^ pp;
	return (UINT16)(((m >> 7) & (m >> 13) & 1) << 2);
}

static const S10Crypt gamshara_crypt = {
	CRYPT_TYPE2,
	{
		0x0000000000000028ULL, 0x0000cae83f389fd9ULL, 0x0000000000001000ULL, 0x0000000042823402ULL,
		0x0000cae8736a0592ULL, 0x0000cae8736a8596ULL, 0x000000008b4095b9ULL, 0x0000000000002100ULL,
		0x0000000004018228ULL, 0x0000000000000042ULL, 0x0000000000000818ULL, 0x0000000000004010ULL,
		0x000000008b4099f1ULL, 0x00000000044bce08ULL, 0x00000000000000c1ULL, 0x0000000042823002ULL,
	}, {
		0x0000000000000028ULL, 0x00000904c2048dd9ULL, 0x0000000000008000ULL, 0x0000000054021002ULL,
		0x00000904e0078592ULL, 0x00000904e00785b2ULL, 0x00000000440097f9ULL, 0x0000000000002104ULL,
		0x0000000029018308ULL, 0x0000000000000042ULL, 0x0000000000000850ULL, 0x0000000000004012ULL,
		0x000000004400d1f1ULL, 0x000000006001ce08ULL, 0x00000000000000c8ULL, 0x0000000054023002ULL,
	},
	0x25ab, gamshara_nonlinear, NULL, NULL
};

static INT32 gamsharaInit()
{
	// (its lines start 12 GPU clocks late, a 3 pixel black border on the left)
	return MemNInit(BOARD_MEMN, 2, S10_SNAPLEFT, gamshara_unscramble, &gamshara_crypt);
}

static struct BurnRomInfo gamsharaRomDesc[] = {
	{ "10021a_e.8e",      0x1080000, 0x1413b7d2, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "10021a.8d",        0x1080000, 0x73669ff7, BRF_PRG | BRF_ESS }, //  1 NAND 1
};

STD_ROM_PICK(gamshara)
STD_ROM_FN(gamshara)

struct BurnDriver BurnDrvGamshara = {
	"gamshara", NULL, NULL, NULL, "2002",
	"Gamshara (20020912A / 10021 Ver.A)\0", NULL, "Mitchell", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, gamsharaRomInfo, gamsharaRomName, NULL, NULL, NULL, NULL, Namcos10_3bInputInfo, GamsharaDIPInfo,
	gamsharaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Gamshara (20020716A / 10021 Ver.A)

static struct BurnRomInfo gamsharaoRomDesc[] = {
	{ "10021a.8e",        0x1080000, 0x6c0361fc, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "10021a.8d",        0x1080000, 0x73669ff7, BRF_PRG | BRF_ESS }, //  1 NAND 1
};

STD_ROM_PICK(gamsharao)
STD_ROM_FN(gamsharao)

struct BurnDriver BurnDrvGamsharao = {
	"gamsharao", "gamshara", NULL, NULL, "2002",
	"Gamshara (20020716A / 10021 Ver.A)\0", NULL, "Mitchell", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, gamsharaoRomInfo, gamsharaoRomName, NULL, NULL, NULL, NULL, Namcos10_3bInputInfo, GamsharaDIPInfo,
	gamsharaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Panikuru Panekuru (Japan, PPA1 Ver.A)

static UINT16 panikuru_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xe, 0xc, 0xf, 0xd, 0x8, 0x9, 0xa, 0xb, 0x4, 0x7, 0x6, 0x5, 0x1, 0x0, 0x3, 0x2);
}

static UINT16 panikuru_nonlinear(UINT64 pc, UINT64 pp)
{
	return (UINT16)((1 & (parity64(0x0000000088300281ULL & pc) ^ parity64(0x0000000004600281ULL & pp)) & (parity64(0x0000a13140090000ULL & pc) ^ parity64(0x0000806240090000ULL & pp))) << 2);
}

static UINT64 panikuru_iv(INT32 iv)
{
	static const UINT64 values[16] = {
		0x0000, 0x020e, 0x0412, 0x0411, 0x0204, 0x001b, 0x0009, 0x0207,
		0x2040, 0x2440, 0x0012, 0x0001, 0x0614, 0x000a, 0x0214, 0x041b,
	};
	return values[iv & 0x0f];
}

static const S10Crypt panikuru_crypt = {
	CRYPT_TYPE2,
	{
		0x0000000000000130ULL, 0x0000000018802004ULL, 0x0000b04a04781081ULL, 0x0000000006802000ULL,
		0x0000000000000c02ULL, 0x0000000042040020ULL, 0x0000000000000003ULL, 0x0000b040c00c0940ULL,
		0x0000000000000009ULL, 0x00001020a0010400ULL, 0x0000000010204104ULL, 0x000000005a840004ULL,
		0x0000000000000290ULL, 0x0000000010204380ULL, 0x0000000000001041ULL, 0x0000000000006100ULL,
	}, {
		0x0000000000000120ULL, 0x0000000028002004ULL, 0x0000010800480001ULL, 0x0000000006040100ULL,
		0x0000000000000c00ULL, 0x0000000042000820ULL, 0x0000000000001003ULL, 0x0000910212040100ULL,
		0x0000000000008009ULL, 0x0000900021018000ULL, 0x0000000090004104ULL, 0x000000006a004004ULL,
		0x0000000000000214ULL, 0x0000000090004190ULL, 0x0000000000001040ULL, 0x0000000000006008ULL,
	},
	0x7c29, panikuru_nonlinear, NULL, panikuru_iv
};

static INT32 panikuruInit()
{
	return MemNInit(BOARD_MEMN, 3, 0, panikuru_unscramble, &panikuru_crypt);
}

static struct BurnRomInfo panikuruRomDesc[] = {
	{ "0.8e",             0x1080000, 0xa68b0965, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "1.8d",             0x1080000, 0x18e5135d, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "2.7e",             0x1080000, 0xcd3b25e0, BRF_PRG | BRF_ESS }, //  2 NAND 2
};

STD_ROM_PICK(panikuru)
STD_ROM_FN(panikuru)

struct BurnDriver BurnDrvPanikuru = {
	"panikuru", NULL, NULL, NULL, "2002",
	"Panikuru Panekuru (Japan, PPA1 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, panikuruRomInfo, panikuruRomName, NULL, NULL, NULL, NULL, Namcos10InputInfo, Namcos10DIPInfo,
	panikuruInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Star Trigon (Japan, STT1 Ver.A)

static UINT16 startrgn_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xe, 0xd, 0xc, 0xf, 0x9, 0xb, 0x8, 0xa, 0x4, 0x5, 0x6, 0x7, 0x0, 0x3, 0x2, 0x1);
}

static UINT16 startrgn_nonlinear(UINT64 pc, UINT64 pp)
{
	const UINT64 m = pc ^ pp;
	return (UINT16)(((m >> 12) & (m >> 14) & 1) << 4);
}

static const S10Crypt startrgn_crypt = {
	CRYPT_TYPE2,
	{
		0x00003e4bfe92c6a9ULL, 0x000000000000010cULL, 0x00003e4b7bd6c4aaULL, 0x0000b1a904b8fab8ULL,
		0x0000000000000080ULL, 0x0000000000008c00ULL, 0x0000b1a9b2f0b4cdULL, 0x000000006c100828ULL,
		0x000000006c100838ULL, 0x0000b1a9d3913fcdULL, 0x000000006161aa00ULL, 0x0000000000006040ULL,
		0x0000000000000420ULL, 0x0000000000001801ULL, 0x00003e4b7bd6deabULL, 0x0000000000000105ULL,
	}, {
		0x000012021f00c6a8ULL, 0x0000000000000008ULL, 0x000012020b1046aaULL, 0x000012001502fea8ULL,
		0x0000000000002000ULL, 0x0000000000008800ULL, 0x000012001e02b4cdULL, 0x000000002c0008aaULL,
		0x000000002c00083aULL, 0x000012003f027ecdULL, 0x0000000021008a00ULL, 0x0000000000002040ULL,
		0x0000000000000428ULL, 0x0000000000001001ULL, 0x000012020b10ceabULL, 0x0000000000000144ULL,
	},
	0x8c46, startrgn_nonlinear, NULL, NULL
};

static INT32 startrgnInit()
{
	return MemNInit(BOARD_MEMN, 2, 0, startrgn_unscramble, &startrgn_crypt);
}

static struct BurnRomInfo startrgnRomDesc[] = {
	{ "stt1a_0.bin",      0x1080000, 0x1e090644, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "stt1a_1.bin",      0x1080000, 0xaa527694, BRF_PRG | BRF_ESS }, //  1 NAND 1
};

STD_ROM_PICK(startrgn)
STD_ROM_FN(startrgn)

struct BurnDriver BurnDrvStartrgn = {
	"startrgn", NULL, NULL, NULL, "2002",
	"Star Trigon (Japan, STT1 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, startrgnRomInfo, startrgnRomName, NULL, NULL, NULL, NULL, StartrgnInputInfo, StartrgnDIPInfo,
	startrgnInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Kono e Tako (10021 Ver.A)

static UINT16 konotako_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xe, 0xf, 0xc, 0xd, 0x8, 0x9, 0xb, 0xa, 0x5, 0x4, 0x7, 0x6, 0x0, 0x1, 0x3, 0x2);
}

static UINT16 konotako_nonlinear(UINT64 pc, UINT64 pp)
{
	const UINT64 m = pc ^ pp;
	return (UINT16)(((m >> 7) & (m >> 15) & 1) << 15);
}

static const S10Crypt konotako_crypt = {
	CRYPT_TYPE2,
	{
		0x000000000000004cULL, 0x00000000d39e3d3dULL, 0x0000000000001110ULL, 0x0000000000002200ULL,
		0x000000003680c008ULL, 0x0000000000000281ULL, 0x0000000000005002ULL, 0x00002a7371895a47ULL,
		0x0000000000000003ULL, 0x00002a7371897a4eULL, 0x00002a73aea17a41ULL, 0x00002a73fd895a4fULL,
		0x000000005328200aULL, 0x0000000000000010ULL, 0x0000000000000040ULL, 0x0000000000000200ULL,
	}, {
		0x000000000000008cULL, 0x0000000053003d25ULL, 0x0000000000001120ULL, 0x0000000000002200ULL,
		0x0000000037004008ULL, 0x0000000000000282ULL, 0x0000000000006002ULL, 0x0000060035005a47ULL,
		0x0000000000000003ULL, 0x0000060035001a4eULL, 0x0000060025007a41ULL, 0x00000600b5005a2fULL,
		0x000000009000200bULL, 0x0000000000000310ULL, 0x0000000000001840ULL, 0x0000000000000400ULL,
	},
	0x0748, konotako_nonlinear, NULL, NULL
};

static INT32 konotakoInit()
{
	return MemNInit(BOARD_MEMN, 2, 0, konotako_unscramble, &konotako_crypt);
}

static struct BurnRomInfo konotakoRomDesc[] = {
	{ "0.8e",             0x1080000, 0x63d23a0c, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "1.8d",             0x1080000, 0xbdbed53c, BRF_PRG | BRF_ESS }, //  1 NAND 1
};

STD_ROM_PICK(konotako)
STD_ROM_FN(konotako)

struct BurnDriver BurnDrvKonotako = {
	"konotako", NULL, NULL, NULL, "2003",
	"Kono e Tako (10021 Ver.A)\0", NULL, "Mitchell", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, konotakoRomInfo, konotakoRomName, NULL, NULL, NULL, NULL, KonotakoInputInfo, KonotakoDIPInfo,
	konotakoInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// ---- MEM(P3) ----

// Golgo 13: Juusei no Requiem (Japan, GLT1 VER.A)

static UINT16 g13jnr_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xe, 0xd, 0xc, 0xf, 0x9, 0xb, 0x8, 0xa, 0x6, 0x7, 0x4, 0x5, 0x1, 0x3, 0x0, 0x2);
}

static UINT16 g13jnr_nonlinear(UINT64 pc, UINT64 pp)
{
	UINT64 m = pc ^ pp;
	return (UINT16)((1 & (m >> 6) & (m >> 10)) << 14);
}

static const S10Crypt g13jnr_crypt = {
	CRYPT_TYPE2,
	{
		0x00005600001c0582ULL, 0x0000000000004024ULL, 0x0000010212403000ULL, 0x0000000000008404ULL,
		0x0000005121060021ULL, 0x0000010212402001ULL, 0x0000000001024000ULL, 0x0000000000000840ULL,
		0x00000981c2100148ULL, 0x0000000020108400ULL, 0x0000000008110134ULL, 0x0000000000000003ULL,
		0x00004c9801080102ULL, 0x0000000040860083ULL, 0x0000000000000001ULL, 0x0000000000000288ULL,
	}, {
		0x0000441800340584ULL, 0x0000000000004028ULL, 0x0000010212800000ULL, 0x0000000000000404ULL,
		0x0000485022000041ULL, 0x0000010212804001ULL, 0x0000000001028000ULL, 0x0000000000000841ULL,
		0x00000e0104080150ULL, 0x0000000023208400ULL, 0x0000000040110104ULL, 0x0000000000000003ULL,
		0x0000470001100102ULL, 0x00000000408c0083ULL, 0x0000000000000002ULL, 0x0000000000000308ULL,
	},
	0x9546, g13jnr_nonlinear, NULL, NULL
};

static INT32 g13jnrInit()
{
	return MemNInit(BOARD_MEMP3, 6, S10_SCOPE, g13jnr_unscramble, &g13jnr_crypt);
}

static struct BurnRomInfo g13jnrRomDesc[] = {
	{ "glt1vera_0.2j",	0x1080000, 0x24f5bb06, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "glt1vera_1.1j",	0x1080000, 0x5ec552da, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "glt1vera_2.2h",	0x1080000, 0x0835d6ed, BRF_PRG | BRF_ESS }, //  2 NAND 2
	{ "glt1vera_3.1h",	0x1080000, 0xf7486979, BRF_PRG | BRF_ESS }, //  3 NAND 3
	{ "glt1vera_4.2f",	0x1080000, 0xe60b526a, BRF_PRG | BRF_ESS }, //  4 NAND 4
	{ "glt1vera_5.1f",	0x1080000, 0x0cb2df20, BRF_PRG | BRF_ESS }, //  5 NAND 5
};

STD_ROM_PICK(g13jnr)
STD_ROM_FN(g13jnr)

struct BurnDriver BurnDrvG13jnr = {
	"g13jnr", NULL, NULL, NULL, "2001",
	"Golgo 13: Juusei no Requiem (Japan, GLT1 VER.A)\0", NULL, "Eighting / Raizing / Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, g13jnrRomInfo, g13jnrRomName, NULL, NULL, NULL, NULL, G13jnrInputInfo, G13jnrDIPInfo,
	g13jnrInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tsukkomi Yousei Gips Nice Tsukkomi (NTK1 Ver.A)

static UINT16 nicetsuk_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xc, 0xf, 0xe, 0xd, 0xa, 0x8, 0xb, 0x9, 0x5, 0x4, 0x6, 0x7, 0x2, 0x3, 0x0, 0x1);
}

static UINT16 nicetsuk_nonlinear(UINT64 pc, UINT64 pp)
{
	const UINT64 m = pc ^ pp;
	return (UINT16)((1 & (m >> 12) & (parity64(pc & 0x808400410000ULL) ^ parity64(pp & 0x81100630000ULL))) << 4);
}

static const S10Crypt nicetsuk_crypt = {
	CRYPT_TYPE2,
	{
		0x0000000000000022ULL, 0x0000000000008082ULL, 0x0000808400d10000ULL, 0x0000000000000088ULL,
		0x0000000000001040ULL, 0x0000000000001600ULL, 0x0000000714400404ULL, 0x0000000021c40800ULL,
		0x0000000000004018ULL, 0x000000002c450200ULL, 0x0000000000000c01ULL, 0x0000000000000180ULL,
		0x000000000c000414ULL, 0x0000000000000110ULL, 0x0000000023006000ULL, 0x0000000000000068ULL,
	}, {
		0x0000000000000026ULL, 0x0000000000008802ULL, 0x0000081100f22000ULL, 0x000000000000008aULL,
		0x0000000000001400ULL, 0x0000000000000600ULL, 0x00000012d8400404ULL, 0x0000000021804800ULL,
		0x0000000000004090ULL, 0x0000000068012000ULL, 0x0000000000004801ULL, 0x0000000000000180ULL,
		0x00000000c8000504ULL, 0x0000000000000111ULL, 0x0000000032086008ULL, 0x0000000000000248ULL,
	},
	0x9f6b, nicetsuk_nonlinear, NULL, NULL
};

static INT32 nicetsukInit()
{
	return MemNInit(BOARD_MEMP3, 8, 0, nicetsuk_unscramble, &nicetsuk_crypt);
}

static struct BurnRomInfo nicetsukRomDesc[] = {
	{ "ntk1vera_0.2j",    0x1080000, 0x92b60f09, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "ntk1vera_1.1j",    0x1080000, 0x5d5a4ca2, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "ntk1vera_2.2h",    0x1080000, 0xdf2ba95f, BRF_PRG | BRF_ESS }, //  2 NAND 2
	{ "ntk1vera_3.1h",    0x1080000, 0xee0c6a94, BRF_PRG | BRF_ESS }, //  3 NAND 3
	{ "ntk1vera_4.2f",    0x1080000, 0xcf9ad49e, BRF_PRG | BRF_ESS }, //  4 NAND 4
	{ "ntk1vera_5.1f",    0x1080000, 0xcf73d26b, BRF_PRG | BRF_ESS }, //  5 NAND 5
	{ "ntk1vera_6.2e",    0x1080000, 0xee63d5ee, BRF_PRG | BRF_ESS }, //  6 NAND 6
	{ "ntk1vera_7.1e",    0x1080000, 0x5c8981e4, BRF_PRG | BRF_ESS }, //  7 NAND 7
};

STD_ROM_PICK(nicetsuk)
STD_ROM_FN(nicetsuk)

struct BurnDriver BurnDrvNicetsuk = {
	"nicetsuk", NULL, NULL, NULL, "2002",
	"Tsukkomi Yousei Gips Nice Tsukkomi (NTK1 Ver.A)\0", NULL, "Namco / Metro", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_MISC, 0,
	NULL, nicetsukRomInfo, nicetsukRomName, NULL, NULL, NULL, NULL, NicetsukInputInfo, NicetsukDIPInfo,
	nicetsukInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Seishun-Quiz Colorful High School (CHS1 Ver.A)

static UINT16 squizchs_unscramble(UINT16 d)
{
	return BITSWAP16(d, 0xe, 0xc, 0xf, 0xd, 0xa, 0x8, 0xb, 0x9, 0x6, 0x4, 0x7, 0x5, 0x0, 0x1, 0x3, 0x2);
}

static UINT16 squizchs_nonlinear(UINT64 pc, UINT64 pp)
{
	const UINT64 m = pc ^ pp;
	return (UINT16)((1 & (m >> 12) & (parity64(pc & 0x140840000000ULL) ^ parity64(pp & 0x141040000000ULL))) << 14);
}

static UINT64 squizchs_iv(INT32 iv)
{
	// (16: not known)
	static const UINT64 values[16] = {
		16, 0x9000, 0x9101, 16, 16, 16, 16, 16,
		16, 16, 16, 16, 16, 16, 16, 16,
	};
	return values[iv & 0x0f];
}

static const S10Crypt squizchs_crypt = {
	CRYPT_TYPE2,
	{
		0x0000000080203001ULL, 0x000000008e001402ULL, 0x0000000000000005ULL, 0x0000000002030840ULL,
		0x0000000000008420ULL, 0x0000000000000088ULL, 0x000000001c020442ULL, 0x00000080c0a01041ULL,
		0x00000000a1800d08ULL, 0x0000000000002240ULL, 0x0000020385a08010ULL, 0x0000008054080024ULL,
		0x0000000080209020ULL, 0x00001408c4200004ULL, 0x0000000000000010ULL, 0x0000000000004108ULL,
	}, {
		0x0000000080203001ULL, 0x0000000008001404ULL, 0x0000000000000005ULL, 0x0000000002001040ULL,
		0x0000000000000420ULL, 0x0000000000000089ULL, 0x0000000020020842ULL, 0x00000100c1201081ULL,
		0x00000000dc800b08ULL, 0x0000000000004240ULL, 0x0000020006a08010ULL, 0x0000010054100044ULL,
		0x0000000080209020ULL, 0x0000141044200008ULL, 0x0000000000000020ULL, 0x0000000000008108ULL,
	},
	0x0000, squizchs_nonlinear, NULL, squizchs_iv
};

static INT32 squizchsInit()
{
	return MemNInit(BOARD_MEMP3, 14, 0, squizchs_unscramble, &squizchs_crypt);
}

static struct BurnRomInfo squizchsRomDesc[] = {
	{ "chs1vera_0.2j",    0x1080000, 0x2e92071c, BRF_PRG | BRF_ESS }, //  0 NAND 0 (with BIOS)
	{ "chs1vera_1.1j",    0x1080000, 0x85212a85, BRF_PRG | BRF_ESS }, //  1 NAND 1
	{ "chs1vera_2.2h",    0x1080000, 0x6a6a1ee7, BRF_PRG | BRF_ESS }, //  2 NAND 2
	{ "chs1vera_3.1h",    0x1080000, 0xb7ccfaf6, BRF_PRG | BRF_ESS }, //  3 NAND 3
	{ "chs1vera_4.2f",    0x1080000, 0x6623029d, BRF_PRG | BRF_ESS }, //  4 NAND 4
	{ "chs1vera_5.1f",    0x1080000, 0x5f771c16, BRF_PRG | BRF_ESS }, //  5 NAND 5
	{ "chs1vera_6.2e",    0x1080000, 0x840514fd, BRF_PRG | BRF_ESS }, //  6 NAND 6
	{ "chs1vera_7.1e",    0x1080000, 0x24c38637, BRF_PRG | BRF_ESS }, //  7 NAND 7
	{ "chs1vera_8.2d",    0x1080000, 0xd59d87ec, BRF_PRG | BRF_ESS }, //  8 NAND 8
	{ "chs1vera_9.1d",    0x1080000, 0x822532d8, BRF_PRG | BRF_ESS }, //  9 NAND 9
	{ "chs1vera_10.2c",   0x1080000, 0x46752e59, BRF_PRG | BRF_ESS }, // 10 NAND 10
	{ "chs1vera_11.1c",   0x1080000, 0xfc9ed471, BRF_PRG | BRF_ESS }, // 11 NAND 11
	{ "chs1vera_12.2b",   0x1080000, 0xab786753, BRF_PRG | BRF_ESS }, // 12 NAND 12
	{ "chs1vera_13.1b",   0x1080000, 0x739e3b1e, BRF_PRG | BRF_ESS }, // 13 NAND 13
};

STD_ROM_PICK(squizchs)
STD_ROM_FN(squizchs)

struct BurnDriver BurnDrvSquizchs = {
	"squizchs", NULL, NULL, NULL, "2003",
	"Seishun-Quiz Colorful High School (CHS1 Ver.A)\0", NULL, "Namco", "System 10",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_QUIZ, 0,
	NULL, squizchsRomInfo, squizchsRomName, NULL, NULL, NULL, NULL, SquizchsInputInfo, SquizchsDIPInfo,
	squizchsInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};
