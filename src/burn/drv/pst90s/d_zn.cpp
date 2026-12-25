// FinalBurn Neo Sony ZN-1 / ZN-2 driver module
// Based on the MAME driver by smf, O. Galibert

#include "tiles_generic.h"
#include "psx_intf.h"
#include "z80_intf.h"
#include "m68000_intf.h"
#include "burn_ym2610.h"
#include "burn_ymf271.h"
#include "ymz280b.h"
#include "taito_ic.h"
#include "taito_zoom.h"
#include "rax.h"
#include "burn_hdd.h"
#include "burn_gun.h"

// QSound
INT32 QscInit(INT32 nRate);
void QscSetRoute(INT32 nIndex, double nVolume, INT32 nRouteDir);
void QscReset();
void QscExit();
INT32 QscScan(INT32 nAction, INT32 bScanHistory);
void QscNewFrame();
void QscWrite(INT32 a, INT32 d);
UINT8 QscRead();
INT32 QscUpdate(INT32 nEnd);
extern INT32 nCpsZ80Cycles;
extern INT8 *CpsQSam;
extern UINT32 nCpsQSamLen;
extern UINT32 nCpsQSamMask;

// ROM loading
enum {
	ZR_NONE = 0, ZR_CAT702, ZR_COUNTRY, ZR_FIXED, ZR_BANKED, ZR_AUDIO, ZR_QSOUND, ZR_ADPCMA, ZR_YMF,
	ZR_YMZ, ZR_EEPROM, ZR_RAX, ZR_MN10200, ZR_ZSG2, ZR_LINK, ZR_MAX
};

enum { Z_SIZE = 0, Z_LOAD, Z_LOAD16_BYTE, Z_LOAD16_WORD_SWAP, Z_RELOAD, Z_FILL };

struct ZnRomLoad {
	INT32  nRom;		// rom index (Z_SIZE / Z_FILL: fill value, Z_RELOAD: the rom loaded again)
	UINT8  nRegion;
	UINT8  nMode;
	UINT32 nOffset;		// Z_SIZE: unused
	UINT32 nSize;
};

// boards
enum {
	ZN_CAPCOM_1M = 0, ZN_CAPCOM_2M, ZN_CAPCOM_ZN2, ZN_GLPRACR, ZN_TAITO_FX1A, ZN_TAITO_FX1B_1M, ZN_TAITO_FX1B_2M,
	ZN_RAIZING, ZN_ACCLAIM, ZN_ATLUS, ZN_VISCO, ZN_TECMO, ZN_CBAJ, ZN_TECMO_LINK, ZN_GNET, ZN_JDREDD, ZN_TW, ZN_GNET_ZN1
};

enum { F_CAPCOM = 0, F_TAITO_A, F_TAITO_B, F_RAIZING, F_ACCLAIM, F_ATLUS, F_VISCO, F_TECMO, F_CBAJ, F_GNET, F_JDREDD, F_TW };

struct ZnBoard {
	INT32 nFamily;
	INT32 nVramLines;	// 512 = 1MB, 1024 = 2MB
	INT32 bZn2;
	INT32 bNoSound;		// Capcom board without its QSound ROMs (Gallop Racer)
};

static const ZnBoard zn_boards[] = {
	{ F_CAPCOM,   512, 0, 0 },	// ZN_CAPCOM_1M   COH-1000C
	{ F_CAPCOM,  1024, 0, 0 },	// ZN_CAPCOM_2M   COH-1002C
	{ F_CAPCOM,  1024, 1, 0 },	// ZN_CAPCOM_ZN2  COH-3002C
	{ F_CAPCOM,   512, 0, 1 },	// ZN_GLPRACR
	{ F_TAITO_A,  512, 0, 0 },	// ZN_TAITO_FX1A  COH-1000T + FX-1A
	{ F_TAITO_B,  512, 0, 0 },	// ZN_TAITO_FX1B_1M
	{ F_TAITO_B, 1024, 0, 0 },	// ZN_TAITO_FX1B_2M (COH-1002T)
	{ F_RAIZING, 1024, 0, 0 },	// ZN_RAIZING     COH-1002E
	{ F_ACCLAIM, 1024, 0, 0 },	// ZN_ACCLAIM     COH-1000A
	{ F_ATLUS,   1024, 0, 0 },	// ZN_ATLUS       COH-1001L
	{ F_VISCO,   1024, 0, 0 },	// ZN_VISCO       COH-1002V
	{ F_TECMO,   1024, 0, 0 },	// ZN_TECMO       COH-1002M
	{ F_CBAJ,    1024, 0, 0 },	// ZN_CBAJ
	{ F_TECMO,   1024, 0, 0 },	// ZN_TECMO_LINK (the link board's Z80 isn't emulated)
	{ F_GNET,    1024, 1, 0 },	// ZN_GNET        COH-3002T (Taito G-NET)
	{ F_JDREDD,  1024, 0, 0 },	// ZN_JDREDD      COH-1000A with a hard disk and light guns
	{ F_TW,      1024, 0, 0 },	// ZN_TW          COH-1000W (Atari / Time Warner): 8MB RAM, a hard disk
	{ F_GNET,    1024, 0, 0 },	// ZN_GNET_ZN1    COH-1002T (Taito G-NET, on a ZN-1 board)
};

static const ZnBoard *board;
static INT32 board_type;

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvBiosROM;
static UINT8 *DrvEEPROM;		// AT28C16
static UINT8 *DrvFRAM;			// FM1208S (Taito FX-1B)
static UINT8 *DrvSRAM;			// battery backed 71256 (NBA Jam Extreme)
static UINT8 *DrvSndRAM;
static UINT8 *DrvDummyPage;		// 0xff filled, for banks past the end of the ROMs
static UINT32 *DrvPalette;
static INT16 *DrvSpuBuf;

static UINT8 *ZnRegion[ZR_MAX];
static UINT32 ZnRegionLen[ZR_MAX];

static UINT8 DrvRecalc;

static UINT8 ZnJoy[8][8];		// P1, P2, SERVICE, SYSTEM, P3, P4, KICK1, KICK2
static UINT8 ZnPort[8];
static UINT8 DrvDips[2];		// DSW (through the MCU), BIOS select (G-NET: bit 0 JP1, bits 4-5 BIOS)
static UINT8 DrvReset;

static INT32 psx_cpu_hz;
static INT32 psx_cycles_frame;
static INT32 snd_cycles_frame;
static INT32 snd_cpu_hz;

// board registers
static UINT8 znsecsel;
static UINT8 coin_reg;
static UINT16 zn2_spu_hack;
static UINT8 rom_bank;
static UINT8 snd_bank;
static UINT8 soundlatch;
static UINT16 soundlatch16;
static UINT8 soundlatch_pending;
static INT32 capcom_irq_acc;
static UINT16 acclaim_bank[2];

// CAT702 protection chips
struct Cat702 {
	UINT8 coef[8][8];	// sbox coefficients, from the chip's transform bytes
	INT32 select;
	INT32 clock;
	INT32 datain;
	UINT8 state;
	INT32 bit;
	INT32 dataout;
};
static Cat702 cat702[2];

// ZN MCU (inputs, DSW)
struct ZnMcu {
	INT32 select;
	INT32 sck;
	INT32 bit;
	INT32 byte;
	INT32 databytes;
	INT32 analog_read;
	INT32 trackball_read;
	INT32 dataout;
	INT32 ack_next;
	UINT8 send[10];
};
static ZnMcu znmcu;
static INT32 zn_rc_controller;	// Go By RC
static INT32 zn_handles;		// Mawasunda!!
static UINT8 ZnHandleJoy[4];
static UINT16 zn_handle_last[2];
static INT32 zn_handle_frac;
static INT32 zn_handle_moved[2];	// steps this frame
static INT32 zn_handle_speed[2];	// the same, smoothed
static UINT8 zn_handle_weight[2];	// how hard the motors make them to turn: 0 - 31
static INT16 ZnAnalog[2];
static INT16 ZnGun[4];			// Judge Dredd: P1 X, Y, P2 X, Y
static UINT8 jd_gun_mux;		// which gun the GPU latched at the last vblank
static UINT8 ZnReload[2];		// Judge Dredd: aim off the screen and pull the trigger
static UINT8 ZnAnalogPort[8];

// cbaj FIFOs (IDT7202, 1024 bytes each)
struct ZnFifo {
	UINT8 data[1024];
	INT32 rd, wr, count;
};
static ZnFifo fifo[2];

#define ZI(name, info, port, bit) { name, BIT_DIGITAL, &ZnJoy[port][bit], info }

#define ZN_P1_DIR \
	ZI("P1 Up",			"p1 up",		0, 0), \
	ZI("P1 Down",		"p1 down",		0, 1), \
	ZI("P1 Left",		"p1 left",		0, 2), \
	ZI("P1 Right",		"p1 right",		0, 3)

#define ZN_P2_DIR \
	ZI("P2 Up",			"p2 up",		1, 0), \
	ZI("P2 Down",		"p2 down",		1, 1), \
	ZI("P2 Left",		"p2 left",		1, 2), \
	ZI("P2 Right",		"p2 right",		1, 3)

#define ZN_P1_START ZI("P1 Coin", "p1 coin", 3, 4), ZI("P1 Start", "p1 start", 3, 0)
#define ZN_P2_START ZI("P2 Coin", "p2 coin", 3, 5), ZI("P2 Start", "p2 start", 3, 1)

#define ZN_SYSTEM \
	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		}, \
	ZI("Service",		"service",		2, 1), \
	ZI("Service Mode",	"diag",			2, 0), \
	ZI("Tilt",			"tilt",			2, 2), \
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		}, \
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		}

static struct BurnInputInfo ZnInputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	0, 6),
	ZI("P1 Button 4",	"p1 fire 4",	0, 7),
	ZI("P1 Button 5",	"p1 fire 5",	2, 4),
	ZN_P2_START, ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZI("P2 Button 3",	"p2 fire 3",	1, 6),
	ZI("P2 Button 4",	"p2 fire 4",	1, 7),
	ZI("P2 Button 5",	"p2 fire 5",	2, 5),
	ZI("P3 Coin",		"p3 coin",		3, 6),
	ZI("P3 Start",		"p3 start",		3, 2),
	ZI("P3 Up",			"p3 up",		4, 0),
	ZI("P3 Down",		"p3 down",		4, 1),
	ZI("P3 Left",		"p3 left",		4, 2),
	ZI("P3 Right",		"p3 right",		4, 3),
	ZI("P3 Button 1",	"p3 fire 1",	4, 4),
	ZI("P3 Button 2",	"p3 fire 2",	4, 5),
	ZI("P3 Button 3",	"p3 fire 3",	4, 6),
	ZI("P3 Button 4",	"p3 fire 4",	4, 7),
	ZI("P3 Button 5",	"p3 fire 5",	2, 6),
	ZI("P4 Coin",		"p4 coin",		3, 7),
	ZI("P4 Start",		"p4 start",		3, 3),
	ZI("P4 Up",			"p4 up",		5, 0),
	ZI("P4 Down",		"p4 down",		5, 1),
	ZI("P4 Left",		"p4 left",		5, 2),
	ZI("P4 Right",		"p4 right",		5, 3),
	ZI("P4 Button 1",	"p4 fire 1",	5, 4),
	ZI("P4 Button 2",	"p4 fire 2",	5, 5),
	ZI("P4 Button 3",	"p4 fire 3",	5, 6),
	ZI("P4 Button 4",	"p4 fire 4",	5, 7),
	ZI("P4 Button 5",	"p4 fire 5",	2, 7),
	ZN_SYSTEM
};

STDINPUTINFO(Zn)

static struct BurnInputInfo NbajamexInputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	0, 6),
	ZI("P1 Button 4",	"p1 fire 4",	0, 7),
	ZN_P2_START, ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZI("P2 Button 3",	"p2 fire 3",	1, 6),
	ZI("P2 Button 4",	"p2 fire 4",	1, 7),
	ZI("P3 Coin",		"p3 coin",		3, 6),
	ZI("P3 Start",		"p3 start",		3, 2),
	ZI("P3 Up",			"p3 up",		4, 0),
	ZI("P3 Down",		"p3 down",		4, 1),
	ZI("P3 Left",		"p3 left",		4, 2),
	ZI("P3 Right",		"p3 right",		4, 3),
	ZI("P3 Button 1",	"p3 fire 1",	4, 4),
	ZI("P3 Button 2",	"p3 fire 2",	4, 5),
	ZI("P3 Button 3",	"p3 fire 3",	4, 6),
	ZI("P3 Button 4",	"p3 fire 4",	4, 7),
	ZI("P4 Coin",		"p4 coin",		3, 7),
	ZI("P4 Start",		"p4 start",		3, 3),
	ZI("P4 Up",			"p4 up",		5, 0),
	ZI("P4 Down",		"p4 down",		5, 1),
	ZI("P4 Left",		"p4 left",		5, 2),
	ZI("P4 Right",		"p4 right",		5, 3),
	ZI("P4 Button 1",	"p4 fire 1",	5, 4),
	ZI("P4 Button 2",	"p4 fire 2",	5, 5),
	ZI("P4 Button 3",	"p4 fire 3",	5, 6),
	ZI("P4 Button 4",	"p4 fire 4",	5, 7),
	ZN_SYSTEM
};

STDINPUTINFO(Nbajamex)

// 2 players, 3 buttons
static struct BurnInputInfo Zn2pInputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	0, 6),
	ZN_P2_START, ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZI("P2 Button 3",	"p2 fire 3",	1, 6),
	ZN_SYSTEM
};

STDINPUTINFO(Zn2p)

// 2 players, 6 buttons (Primal Rage 2: buttons 4-6 on the P4 port)
static struct BurnInputInfo Primrag2InputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	0, 6),
	ZI("P1 Button 4",	"p1 fire 4",	5, 0),
	ZI("P1 Button 5",	"p1 fire 5",	5, 1),
	ZI("P1 Button 6",	"p1 fire 6",	5, 2),
	ZN_P2_START, ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZI("P2 Button 3",	"p2 fire 3",	1, 6),
	ZI("P2 Button 4",	"p2 fire 4",	5, 4),
	ZI("P2 Button 5",	"p2 fire 5",	5, 5),
	ZI("P2 Button 6",	"p2 fire 6",	5, 6),
	ZN_SYSTEM
};

STDINPUTINFO(Primrag2)

#define Znt2pInputList Zn2pInputList
STDINPUTINFO(Znt2p)

// 1 player, 3 buttons (second coin slot)
static struct BurnInputInfo Zn1pInputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	0, 6),
	ZI("P2 Coin",		"p2 coin",		3, 5),
	ZN_SYSTEM
};

STDINPUTINFO(Zn1p)

// 2 players, 2 buttons
static struct BurnInputInfo Raystorm_InputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZN_P2_START, ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZN_SYSTEM
};

#define RaystormInputList Raystorm_InputList
STDINPUTINFO(Raystorm)
#define AerofgtsInputList Raystorm_InputList
STDINPUTINFO(Aerofgts)

// 2 players, 2 buttons, one coin slot
static struct BurnInputInfo Glpracr2InputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P2 Start",		"p2 start",		3, 1),
	ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZN_SYSTEM
};

STDINPUTINFO(Glpracr2)

// Bloody Roar 2: 2 players, 4 buttons (the 4th on the P3 port)
static struct BurnInputInfo Bldyror2InputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	0, 6),
	ZI("P1 Button 4",	"p1 fire 4",	4, 4),
	ZN_P2_START, ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZI("P2 Button 3",	"p2 fire 3",	1, 6),
	ZI("P2 Button 4",	"p2 fire 4",	4, 5),
	ZN_SYSTEM
};

STDINPUTINFO(Bldyror2)

// Capcom: 6 buttons (4-6 on the P3 / P4 ports)
static struct BurnInputInfo Capcom6bInputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	0, 6),
	ZI("P1 Button 4",	"p1 fire 4",	4, 4),
	ZI("P1 Button 5",	"p1 fire 5",	4, 5),
	ZI("P1 Button 6",	"p1 fire 6",	4, 6),
	ZN_P2_START, ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZI("P2 Button 3",	"p2 fire 3",	1, 6),
	ZI("P2 Button 4",	"p2 fire 4",	5, 4),
	ZI("P2 Button 5",	"p2 fire 5",	5, 5),
	ZI("P2 Button 6",	"p2 fire 6",	5, 6),
	ZN_SYSTEM
};

STDINPUTINFO(Capcom6b)

#define TgmjInputList Zn2pInputList
STDINPUTINFO(Tgmj)

// Capcom 4 buttons (3 & 4 on the P3 / P4 ports)
static struct BurnInputInfo Capcom4bInputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	4, 4),
	ZI("P1 Button 4",	"p1 fire 4",	4, 5),
	ZN_P2_START, ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZI("P2 Button 3",	"p2 fire 3",	5, 4),
	ZI("P2 Button 4",	"p2 fire 4",	5, 5),
	ZN_SYSTEM
};

STDINPUTINFO(Capcom4b)

// Plasma Sword / Tech Romancer: 4 buttons (the 4th on the P3 / P4 ports)
static struct BurnInputInfo PlsmaswdInputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	0, 6),
	ZI("P1 Button 4",	"p1 fire 4",	4, 4),
	ZN_P2_START, ZN_P2_DIR,
	ZI("P2 Button 1",	"p2 fire 1",	1, 4),
	ZI("P2 Button 2",	"p2 fire 2",	1, 5),
	ZI("P2 Button 3",	"p2 fire 3",	1, 6),
	ZI("P2 Button 4",	"p2 fire 4",	5, 4),
	ZN_SYSTEM
};

STDINPUTINFO(Plsmaswd)

// Strider 2: 1 player, 3 buttons
static struct BurnInputInfo Strider2InputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZI("P1 Button 3",	"p1 fire 3",	0, 6),
	ZI("P2 Coin",		"p2 coin",		3, 5),
	ZN_SYSTEM
};

STDINPUTINFO(Strider2)

// Gallop Racer: 1 player, 2 buttons
static struct BurnInputInfo GlpracrInputList[] = {
	ZN_P1_START, ZN_P1_DIR,
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZN_SYSTEM
};

STDINPUTINFO(Glpracr)

// Go By RC: the RC transmitter's wheel and trigger (accelerate / brake)
static struct BurnInputInfo GobyrcInputList[] = {
	ZN_P1_START,
	{"P1 Wheel",		BIT_ANALOG_REL,	(UINT8*)&ZnAnalog[0],	"p1 x-axis"	},
	{"P1 Trigger",		BIT_ANALOG_REL,	(UINT8*)&ZnAnalog[1],	"p1 y-axis"	},	// up: accelerate, down: brake
	ZI("P1 Button 1",	"p1 fire 1",	0, 4),
	ZI("P1 Button 2",	"p1 fire 2",	0, 5),
	ZN_SYSTEM
};

STDINPUTINFO(Gobyrc)

// Mawasunda!!: each player has a handle to spin
static struct BurnInputInfo MawasundaInputList[] = {
	ZN_P1_START,
	{"P1 Handle",		BIT_ANALOG_REL,	(UINT8*)&ZnAnalog[0],	"p1 x-axis"	},
	{"P1 Handle Left",	BIT_DIGITAL,	&ZnHandleJoy[0],	"p1 left"	},
	{"P1 Handle Right",	BIT_DIGITAL,	&ZnHandleJoy[1],	"p1 right"	},
	ZN_P2_START,
	{"P2 Handle",		BIT_ANALOG_REL,	(UINT8*)&ZnAnalog[1],	"p2 x-axis"	},
	{"P2 Handle Left",	BIT_DIGITAL,	&ZnHandleJoy[2],	"p2 left"	},
	{"P2 Handle Right",	BIT_DIGITAL,	&ZnHandleJoy[3],	"p2 right"	},
	ZN_SYSTEM
};

STDINPUTINFO(Mawasunda)

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}

static struct BurnInputInfo JdreddInputList[] = {
	ZN_P1_START,
	A("P1 Gun X",		BIT_ANALOG_REL,	&ZnGun[0],		"mouse x-axis"	),
	A("P1 Gun Y",		BIT_ANALOG_REL,	&ZnGun[1],		"mouse y-axis"	),
	ZI("P1 Trigger",	"mouse button 1",	2, 6),
	ZI("P1 Button 2",	"mouse button 2",	0, 4),
	{"P1 Reload",		BIT_DIGITAL,	&ZnReload[0],	"mouse button 3"	},
	ZN_P2_START,
	A("P2 Gun X",		BIT_ANALOG_REL,	&ZnGun[2],		"p2 x-axis"		),
	A("P2 Gun Y",		BIT_ANALOG_REL,	&ZnGun[3],		"p2 y-axis"		),
	ZI("P2 Trigger",	"p2 fire 1",	2, 7),
	ZI("P2 Button 2",	"p2 fire 2",	1, 4),
	{"P2 Reload",		BIT_DIGITAL,	&ZnReload[1],	"p2 fire 3"		},
	ZN_SYSTEM
};

STDINPUTINFO(Jdredd)

#undef A

// DIP switches (Dip A: the 4 position switch read through the MCU)

static struct BurnDIPInfo ZnDIPList[] =
{
	DIP_OFFSET(0x00)	// (set per input list)
	{0x00, 0xff, 0xff, 0x0f, NULL				},
	{0x01, 0xff, 0xff, 0x00, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x02, 0x02, "Off"				},
	{0x00, 0x01, 0x02, 0x00, "On"				},
};

static struct BurnDIPInfo Znt2pDIPList[] =
{
	DIP_OFFSET(0x00)
	{0x00, 0xff, 0xff, 0x0f, NULL				},
	{0x01, 0xff, 0xff, 0x00, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x02, 0x02, "Off"				},
	{0x00, 0x01, 0x02, 0x00, "On"				},

	{0   , 0xfe, 0   ,    2, "Test Mode"		},
	{0x00, 0x01, 0x08, 0x08, "Off"				},
	{0x00, 0x01, 0x08, 0x00, "On"				},
};

static struct BurnDIPInfo AerofgtsDIPList[] =
{
	DIP_OFFSET(0x00)
	{0x00, 0xff, 0xff, 0x0f, NULL				},
	{0x01, 0xff, 0xff, 0x00, NULL				},

	{0   , 0xfe, 0   ,    2, "Service Mode"		},
	{0x00, 0x01, 0x02, 0x02, "Off"				},
	{0x00, 0x01, 0x02, 0x00, "On"				},

	{0   , 0xfe, 0   ,    2, "Test Mode"		},
	{0x00, 0x01, 0x04, 0x04, "Off"				},
	{0x00, 0x01, 0x04, 0x00, "On"				},

	{0   , 0xfe, 0   ,    2, "Save"				},
	{0x00, 0x01, 0x08, 0x08, "Yes"				},
	{0x00, 0x01, 0x08, 0x00, "No"				},
};

static struct BurnDIPInfo BiosDIPList[] =
{
	{0   , 0xfe, 0   ,    2, "BIOS"				},
	{0x01, 0x01, 0x01, 0x00, "Japan"			},
	{0x01, 0x01, 0x01, 0x01, "English (debug)"	},
};

// Taito Zoom sound board: the DSP's effects in high level or on the TMS57002 (both run)
#define ZOOM_DIP_DSP \
	{0   , 0xfe, 0   ,    2, "Sound DSP Effects"	}, \
	{0x01, 0x01, 0x80, 0x00, "HLE"				}, \
	{0x01, 0x01, 0x80, 0x80, "LLE (TMS57002)"	},

static struct BurnDIPInfo ZoomDIPList[] =
{
	ZOOM_DIP_DSP
};

// DIP_OFFSET: "Dip A" is the second last input of every list
#define ZN_DIPINFO(Name, Inp, Dip) \
static INT32 Name##DIPInfo(struct BurnDIPInfo* pdi, UINT32 i) \
{ \
	if (i >= sizeof(Dip##DIPList) / sizeof(Dip##DIPList[0])) return 1; \
	if (pdi) { \
		*pdi = Dip##DIPList[i]; \
		if (i == 0) pdi->nInput = sizeof(Inp##InputList) / sizeof(Inp##InputList[0]) - 2; \
	} \
	return 0; \
}

#define ZN_DIPINFO_BIOS(Name, Inp, Dip) \
static INT32 Name##BiosDIPInfo(struct BurnDIPInfo* pdi, UINT32 i) \
{ \
	const UINT32 n = sizeof(Dip##DIPList) / sizeof(Dip##DIPList[0]); \
	if (i < n) return Name##DIPInfo(pdi, i); \
	i -= n; \
	if (i >= sizeof(BiosDIPList) / sizeof(BiosDIPList[0])) return 1; \
	if (pdi) *pdi = BiosDIPList[i]; \
	return 0; \
}

#define ZN_DIPINFO_ZOOM(Name, Inp, Dip) \
static INT32 Name##ZoomDIPInfo(struct BurnDIPInfo* pdi, UINT32 i) \
{ \
	const UINT32 n = sizeof(Dip##DIPList) / sizeof(Dip##DIPList[0]); \
	if (i < n) return Name##DIPInfo(pdi, i); \
	i -= n; \
	if (i >= sizeof(ZoomDIPList) / sizeof(ZoomDIPList[0])) return 1; \
	if (pdi) *pdi = ZoomDIPList[i]; \
	return 0; \
}

ZN_DIPINFO(Zn, Zn, Zn)
ZN_DIPINFO(Nbajamex, Nbajamex, Zn)
ZN_DIPINFO(Jdredd, Jdredd, Zn)
ZN_DIPINFO(Primrag2, Primrag2, Zn)
ZN_DIPINFO(Zn2p, Zn2p, Zn)
ZN_DIPINFO(Znt2p, Znt2p, Znt2p)
ZN_DIPINFO(Zn1p, Zn1p, Zn)
ZN_DIPINFO(Raystorm, Raystorm, Znt2p)
ZN_DIPINFO_ZOOM(Raystorm, Raystorm, Znt2p)
ZN_DIPINFO_ZOOM(Znt2p, Znt2p, Znt2p)
ZN_DIPINFO(Aerofgts, Aerofgts, Aerofgts)
ZN_DIPINFO(Glpracr2, Glpracr2, Zn)
ZN_DIPINFO(Bldyror2, Bldyror2, Znt2p)
ZN_DIPINFO(Capcom6b, Capcom6b, Zn)
ZN_DIPINFO(Tgmj, Tgmj, Zn)
ZN_DIPINFO(Capcom4b, Capcom4b, Zn)
ZN_DIPINFO(Plsmaswd, Plsmaswd, Zn)
ZN_DIPINFO(Strider2, Strider2, Zn)
ZN_DIPINFO(Glpracr, Glpracr, Zn)
ZN_DIPINFO_BIOS(Capcom6b, Capcom6b, Zn)
ZN_DIPINFO_BIOS(Capcom4b, Capcom4b, Zn)
ZN_DIPINFO_BIOS(Glpracr, Glpracr, Zn)

// CAT702 (a serial protection device on SIO0; based on the MAME device by smf / O. Galibert)
static const UINT8 cat702_initial_sbox[8] = { 0xff, 0xfe, 0xfc, 0xf8, 0xf0, 0xe0, 0xc0, 0x7f };

static UINT8 cat702_compute_coef(const UINT8 *transform, INT32 sel, INT32 bit)
{
	if (!sel)
		return transform[bit];

	UINT8 r = cat702_compute_coef(transform, (sel - 1) & 7, (bit - 1) & 7);
	r = (r << 1) | (((r >> 7) ^ (r >> 6)) & 1);
	if (bit != 7)
		return r;

	return r ^ cat702_compute_coef(transform, sel, 0);
}

static void cat702_init(Cat702 *c, const UINT8 *transform)
{
	for (INT32 sel = 0; sel < 8; sel++)
		for (INT32 bit = 0; bit < 8; bit++)
			c->coef[sel][bit] = cat702_compute_coef(transform, sel, bit);
}

static void cat702_reset(Cat702 *c)
{
	c->select = 1;
	c->clock = 1;
	c->datain = 1;
	c->state = 0;
	c->bit = 0;
	c->dataout = 1;
}

static void cat702_apply_sbox(Cat702 *c, const UINT8 *sbox)
{
	UINT8 r = 0;
	for (INT32 i = 0; i < 8; i++)
		if (c->state & (1 << i)) r ^= sbox[i];
	c->state = r;
}

static void cat702_write_select(Cat702 *c, INT32 state)
{
	if (c->select != state) {
		if (!state) {
			c->state = 0xfc;
			c->bit = 0;
		} else {
			c->dataout = 1;
		}
		c->select = state;
	}
}

static void cat702_write_clock(Cat702 *c, INT32 state)
{
	if (!state && c->clock && !c->select) {
		if (c->bit == 0) cat702_apply_sbox(c, cat702_initial_sbox);
		c->dataout = (c->state >> c->bit) & 1;
	}

	if (state && !c->clock && !c->select) {
		if (!c->datain) cat702_apply_sbox(c, c->coef[c->bit]);
		c->bit = (c->bit + 1) & 7;
	}

	c->clock = state;
}

// ZN MCU (uPD78081: reads the DSW, analog and trackball inputs for the main CPU)
#define ZNMCU_DSR_DELAY		1693	// 50us in 33.8688MHz ticks

static void znmcu_reset()
{
	memset(&znmcu, 0, sizeof(znmcu));
	znmcu.select = 1;
	znmcu.sck = 1;
	znmcu.dataout = 1;
}

static void znmcu_latch()
{
	znmcu.databytes = znmcu.analog_read ? 8 : znmcu.trackball_read ? 6 : 1;
	znmcu.send[0] = (znmcu.databytes << 4) | (DrvDips[0] & 0x0f);
	for (INT32 i = 1; i < 10; i++) znmcu.send[i] = 0;
	if (znmcu.analog_read) {
		for (INT32 i = 0; i < 8; i++) znmcu.send[1 + i] = ZnAnalogPort[i];
	} else if (znmcu.trackball_read && zn_handles) {
		// how far each one has moved since the last time, 12 bits signed (the other two aren't connected)
		INT32 d[2];
		for (INT32 i = 0; i < 2; i++) {
			const UINT16 pos = BurnTrackballReadWord(0, i);
			d[i] = (INT16)(pos - zn_handle_last[i]);
			zn_handle_last[i] = pos;
			zn_handle_moved[i] += abs(d[i]);
		}

		// the 2nd player's turns the other way, and has less steps (from MAME)
		zn_handle_frac -= d[1] * 193;
		d[1] = zn_handle_frac >> 8;
		zn_handle_frac &= 0xff;

		znmcu.send[1] = d[0];
		znmcu.send[2] = ((d[0] >> 8) & 0x0f) | ((d[1] >> 4) & 0xf0);
		znmcu.send[3] = d[1];
	}
}

static void znmcu_select(INT32 state)
{
	if (znmcu.select != state) {
		if (!state) {
			znmcu.bit = 0;
			znmcu.byte = 0;
			znmcu_latch();
			PsxSio0Ack(ZNMCU_DSR_DELAY);
		} else {
			znmcu.dataout = 1;
		}
		znmcu.select = state;
	}
}

static void znmcu_write_sck(INT32 state)
{
	if (znmcu.sck != state) {
		if (!state && !znmcu.select) {
			UINT8 data = 0;
			if (znmcu.byte <= znmcu.databytes && znmcu.byte < 10) data = znmcu.send[znmcu.byte];

			znmcu.dataout = (data >> znmcu.bit) & 1;

			znmcu.bit++;
			if (znmcu.bit == 8) {
				if (znmcu.byte < znmcu.databytes) znmcu.ack_next = 1;
				znmcu.bit = 0;
				znmcu.byte++;
			}
		}
		znmcu.sck = state;
	}
}

// SIO0: each byte is clocked out bit by bit (LSB first) to the CAT702s and the MCU,
// the data line back is the AND of their outputs
static UINT8 zn_sio_xfer(INT32 /*port*/, UINT8 data, INT32 *ack)
{
	UINT8 rx = 0;

	znmcu.ack_next = 0;

	for (INT32 b = 0; b < 8; b++) {
		znmcu_write_sck(0);
		cat702_write_clock(&cat702[0], 0);
		cat702_write_clock(&cat702[1], 0);

		const INT32 txd = (data >> b) & 1;
		cat702[0].datain = txd;
		cat702[1].datain = txd;

		znmcu_write_sck(1);
		cat702_write_clock(&cat702[0], 1);
		cat702_write_clock(&cat702[1], 1);

		const INT32 rxd = cat702[0].dataout & cat702[1].dataout & znmcu.dataout;
		rx |= rxd << b;
	}

	*ack = znmcu.ack_next ? ZNMCU_DSR_DELAY : 0;

	return rx;
}

static void znsecsel_w(UINT8 data)
{
	cat702_write_select(&cat702[0], (data >> 2) & 1);
	cat702_write_select(&cat702[1], (data >> 3) & 1);
	znmcu.analog_read = (data >> 4) & 1;
	znmcu.trackball_read = (data >> 5) & 1;
	znmcu_select((data & 0x8c) != 0x8c);

	znsecsel = data;
}

// FIFOs (Cool Boarders Arcade Jam)
static void fifo_write(INT32 n, UINT8 d)
{
	ZnFifo *f = &fifo[n];
	if (f->count >= 1024) return;
	f->data[f->wr] = d;
	f->wr = (f->wr + 1) & 1023;
	f->count++;
}

static UINT8 fifo_read(INT32 n)
{
	ZnFifo *f = &fifo[n];
	if (f->count == 0) return f->data[(f->rd - 1) & 1023];
	UINT8 d = f->data[f->rd];
	f->rd = (f->rd + 1) & 1023;
	f->count--;
	return d;
}

static INT32 fifo_ef(INT32 n) { return fifo[n].count ? 1 : 0; }	// /EF: 1 = not empty

static INT32 snd_cpu_present()
{
	switch (board->nFamily) {
		case F_CAPCOM: return !board->bNoSound;
		case F_TAITO_A: case F_TAITO_B: case F_RAIZING: case F_ACCLAIM: case F_ATLUS: case F_CBAJ: case F_GNET: return 1;
	}
	return 0;
}

static INT32 snd_target()
{
	return (INT32)(((INT64)PsxTotalCycles() * snd_cycles_frame) / psx_cycles_frame);
}

// bring the sound CPU up to the main CPU before a latch write
static void sound_sync()
{
	if (!snd_cpu_present()) return;

	INT32 target = snd_target();

	switch (board->nFamily) {
		case F_CAPCOM:
		case F_CBAJ:
			ZetOpen(0);
			if (target > ZetTotalCycles()) ZetRun(target - ZetTotalCycles());
			ZetClose();
			break;

		case F_TAITO_A:
			ZetOpen(0);
			BurnTimerUpdate(target);
			ZetClose();
			break;

		case F_TAITO_B:
		case F_GNET:
			TaitoZoomRun(target);
			break;

		case F_ACCLAIM:
			RaxRun(target);
			break;

		case F_RAIZING:
			SekOpen(0);
			BurnTimerUpdate(target);
			SekClose();
			break;

		case F_ATLUS:
			SekOpen(0);
			if (target > SekTotalCycles()) SekRun(target - SekTotalCycles());
			SekClose();
			break;
	}
}

static void map_rom(UINT32 start, UINT32 len, UINT8 *rom, UINT32 romlen, UINT32 offset)
{
	for (UINT32 a = 0; a < len; a += 0x1000) {
		UINT32 o = offset + a;
		PsxMapReadOnly(start + a, start + a + 0xfff, (rom && o + 0x1000 <= romlen) ? (rom + o) : DrvDummyPage);
	}
}

static void bank_update()
{
	UINT8 *bank = ZnRegion[ZR_BANKED];
	UINT32 banklen = ZnRegionLen[ZR_BANKED];

	switch (board->nFamily) {
		case F_CAPCOM:
			map_rom(0x1f000000, 0x400000, bank, banklen, 0);
			map_rom(0x1f400000, 0x400000, bank, banklen, 0x400000 + (rom_bank & 0x0f) * 0x400000);
			map_rom(0x1fb80000, 0x080000, ZnRegion[ZR_COUNTRY], ZnRegionLen[ZR_COUNTRY], 0);
		break;

		case F_TAITO_A:
		case F_TAITO_B:
		case F_RAIZING:
		case F_ATLUS:
			map_rom(0x1f000000, 0x800000, bank, banklen, (rom_bank & 3) * 0x800000);
		break;

		case F_GNET:
			PsxMapReadOnly(0x1f000000, 0x1f7fffff, NULL);	// flash chips, through the handlers
		break;

		case F_TECMO:
		case F_CBAJ:
			map_rom(0x1f000000, 0x800000, bank, banklen, (rom_bank < 9) ? (rom_bank * 0x800000) : 0xffffffff);
		break;

		case F_JDREDD:
		case F_TW:
			map_rom(0x1f000000, 0x200000, bank, banklen, 0);
		break;

		case F_VISCO:
			map_rom(0x1f000000, 0x280000, ZnRegion[ZR_FIXED], ZnRegionLen[ZR_FIXED], 0);
			map_rom(0x1fb00000, 0x100000, bank, banklen, (rom_bank < 24) ? (rom_bank * 0x100000) : 0xffffffff);
		break;

		case F_ACCLAIM: {
			// bank map 0: rom bank 0 at 0x000000-0x1fffff, battery RAM at 0x200000
			// bank map 1: rom bank 0 at 0x000000-0x1fffff, rom bank 1 from 0x200000
			UINT32 b0 = ((acclaim_bank[0] >> 4) & 1) | ((acclaim_bank[0] & 7) << 1);
			UINT32 b1 = ((~acclaim_bank[1] >> 4) & 1) | ((acclaim_bank[1] & 7) << 1);
			map_rom(0x1f000000, 0x200000, bank, banklen, b0 * 0x200000);
			if (acclaim_bank[0] == 0) {
				PsxMapReadOnly(0x1f200000, 0x1f7fffff, NULL);
			} else {
				map_rom(0x1f200000, 0x600000, bank, banklen, b1 * 0x200000);
			}
		}
		break;
	}
}

static void capcom_sound_bank()
{
	UINT32 off = 0x8000 + (snd_bank & 0x0f) * 0x4000;
	if (off + 0x4000 > ZnRegionLen[ZR_AUDIO]) off = 0x8000;
	ZetMapMemory(ZnRegion[ZR_AUDIO] + off, 0x8000, 0xbfff, MAP_ROM);
}

static void taito_sound_bank()
{
	UINT32 off = (snd_bank & 7) * 0x4000;
	if (off + 0x4000 > ZnRegionLen[ZR_AUDIO]) off = 0;
	ZetMapMemory(ZnRegion[ZR_AUDIO] + off, 0x4000, 0x7fff, MAP_ROM);
}

// Taito G-NET (COH-3002T)
enum { GN_CARD_ATAFLASH = 0, GN_CARD_TAITO1, GN_CARD_TAITO2, GN_CARD_TAITOCF };

static INT32 gnet_card_type;	// set by the game's init, before ZnInit()
static INT32 gnet_has_zoom;		//  "

#define GN_TICKS_MS		33869		// 33.8688MHz ticks per millisecond

// Intel / Sharp flash
enum { FL_FIRM = 0, FL_ZOOMPROG, FL_WAVE0, FL_WAVE1, FL_WAVE2, FL_MAX };
enum { FLM_NORMAL = 0, FLM_READID, FLM_READSTATUS, FLM_WRITEPART1, FLM_CLEARPART1, FLM_SETMASTER };

struct GnFlash {
	UINT8 *data;		// little endian 16 bit words (as the cpus see them)
	UINT32 size;
	UINT16 maker, device;
	INT32 mode;
	UINT8 status;
	UINT8 master_lock;
	UINT64 busy_until;	// erase in progress until this time (ticks)
};

static GnFlash gn_flash[FL_MAX];
static UINT8 *GnFlashMem;	// firm (2MB) + zoom program (512KB) + waves (3 x 2MB, together for the ZSG-2)
static UINT8 *GnEprom;		// the BIOS flasher EPROM (1MB)

static UINT8 gnet_control;
static INT32 gnet_watchdog;		// frames since the MB3773 was last clocked
static UINT8 gnet_control3;
static UINT16 gnet_control2;

static void gn_flash_init(GnFlash *f, UINT8 *data, UINT32 size, UINT16 maker, UINT16 device)
{
	f->data = data;
	f->size = size;
	f->maker = maker;
	f->device = device;
}

static void gn_flash_reset(GnFlash *f)
{
	f->mode = FLM_NORMAL;
	f->status = 0x80;
	f->master_lock = 0;
	f->busy_until = 0;
}

static UINT16 gn_flash_read(GnFlash *f, UINT32 offset)	// offset: in words
{
	switch (f->mode) {
		case FLM_READSTATUS:
			if (f->status == 0 && PsxGetTicks() >= f->busy_until) f->status = 0x80;
			return f->status;

		case FLM_READID:
			switch (offset & 0xff) {
				case 0: return f->maker;
				case 1: return f->device;
				case 3: return f->master_lock;
			}
			return 0;
	}

	offset = (offset * 2) & (f->size - 1);
	return f->data[offset] | (f->data[offset + 1] << 8);
}

static void gn_flash_erase(GnFlash *f, UINT32 offset)
{
	UINT32 base = (offset * 2) & (f->size - 1), size;

	if (f->maker == 0x89 && f->device == 0x4471) {
		// E28F400B: 16KB boot block, two 8KB parameter blocks, a 96KB and three 128KB main blocks
		if (base < 0x4000)       { base = 0;               size = 0x4000;  }
		else if (base < 0x8000)  { base &= 0x6000;         size = 0x2000;  }
		else if (base < 0x20000) { base = 0x8000;          size = 0x18000; }
		else                     { base &= 0x60000;        size = 0x20000; }
	} else {
		base &= ~0xffff;	// 64KB blocks
		size = 0x10000;
	}

	memset(f->data + base, 0xff, size);

	f->status = 0x00;
	f->busy_until = PsxGetTicks() + 20 * GN_TICKS_MS;	// (much quicker than the real chips)
}

static void gn_flash_write(GnFlash *f, UINT32 offset, UINT16 data)
{
	switch (f->mode) {
		case FLM_NORMAL:
		case FLM_READSTATUS:
		case FLM_READID:
			switch (data & 0xff) {
				case 0xf0:
				case 0xff: f->mode = FLM_NORMAL; break;
				case 0x90: f->mode = FLM_READID; break;
				case 0x40:
				case 0x10: f->mode = FLM_WRITEPART1; break;
				case 0x50: f->status = 0x80; f->mode = FLM_READSTATUS; break;
				case 0x20: f->mode = FLM_CLEARPART1; break;
				case 0x60: f->mode = FLM_SETMASTER; break;
				case 0x70: f->mode = FLM_READSTATUS; break;
			}
		break;

		case FLM_WRITEPART1: {
			UINT32 o = (offset * 2) & (f->size - 1);
			f->data[o + 0] &= data;
			f->data[o + 1] &= data >> 8;
			f->status = 0x80;
			f->mode = FLM_READSTATUS;
		}
		break;

		case FLM_CLEARPART1:
			if ((data & 0xff) == 0xd0) {
				gn_flash_erase(f, offset);
				f->mode = FLM_READSTATUS;
			}
		break;

		case FLM_SETMASTER:
			if ((data & 0xff) == 0xf1) f->master_lock = 1;
			if ((data & 0xff) == 0xd0) f->master_lock = 0;
			f->mode = FLM_READSTATUS;
		break;
	}
}

// ---- ATA flash PC card -------------------------------------------------------

#define ATA_ST_ERR		0x01
#define ATA_ST_DRQ		0x08
#define ATA_ST_DSC		0x10
#define ATA_ST_DRDY		0x40
#define ATA_ST_BSY		0x80

enum { ATA_BUSY_NONE = 0, ATA_BUSY_DETECT, ATA_BUSY_DIAG, ATA_BUSY_COMMAND, ATA_BUSY_RESET };

struct GnAta {
	UINT8 buffer[512];
	UINT16 buffer_offset, buffer_size;

	UINT8 status, error, feature, command;
	UINT16 sector_count;
	UINT8 sector_number, cylinder_low, cylinder_high, device_head, device_control;

	UINT16 sectors_remaining;
	UINT16 block_count;

	INT32 busy;				// what finishes when the busy time is over
	UINT64 busy_until;

	UINT16 locked;			// Taito cards: needs the key first
	UINT8 config_option, config_status;
	UINT16 pin_replacement;
	UINT8 card_reg;			// RF5C296 register index
};

static GnAta gn_ata;
static BurnHDD *gn_disk;
static UINT8 gn_cis[512];
static UINT8 gn_key[5];
static INT32 gn_has_key;
static UINT16 gn_identify[256];
static INT32 gn_cyls, gn_heads, gn_secs;
static INT32 gn_ata_hdd;		// Judge Dredd, Primal Rage 2: a hard disk, its interrupt on IRQ 10 (G-NET's card has none)
static UINT16 tw_irqctrl;		// COH-1000W: bit 0 lets the disk's interrupt through

static void gn_ata_irq()
{
	if (gn_ata_hdd && !(gn_ata.device_control & 0x02) && (board->nFamily != F_TW || (tw_irqctrl & 1))) PsxSetIRQ(PSX_IRQ_EXT);
}

static void gn_ata_open()
{
	gn_disk = BurnHDDOpen(0);

	memset(gn_cis, 0xff, sizeof(gn_cis));
	memset(gn_key, 0, sizeof(gn_key));
	gn_has_key = 0;
	gn_cyls = gn_heads = gn_secs = 0;

	if (gn_disk == NULL) return;

	UINT32 len = 0;
	if (BurnHDDGetMetadata(gn_disk, BURN_HDD_TAG('C','I','S',' '), 0, gn_cis, sizeof(gn_cis), &len) || len == 0) {
		static const UINT8 cis_default[] = {
			0x01, 0x04, 0xdf, 0x4a, 0x01, 0xff,				// CISTPL_DEVICE
			0x20, 0x04, 0x00, 0x00, 0x00, 0x00,				// CISTPL_MANFID
			0x21, 0x02, 0x04, 0x01,							// CISTPL_FUNCID
			0x1a, 0x05, 0x01, 0x03, 0x00, 0x02, 0x0f,		// CISTPL_CONFIG
			0x15, 0x14, 0x05, 0x01, 'F','B','N','E','O',0, 'A','T',' ','F','L','A','S','H',0, '1','.','0',0,	// CISTPL_VERS_1
			0xff, 0xff										// CISTPL_END
		};
		memset(gn_cis, 0xff, sizeof(gn_cis));
		memcpy(gn_cis, cis_default, sizeof(cis_default));
	} else if (len < sizeof(gn_cis)) {
		memset(gn_cis + len, 0xff, sizeof(gn_cis) - len);
	}

	if (BurnHDDGetMetadata(gn_disk, BURN_HDD_TAG('K','E','Y',' '), 0, gn_key, sizeof(gn_key), &len) == 0 && len == 5) {
		gn_has_key = 1;
	} else {
		memset(gn_key, 0, sizeof(gn_key));
	}

	if (BurnHDDGetGeometry(gn_disk, &gn_cyls, &gn_heads, &gn_secs)) {
		gn_heads = 16;
		gn_secs = 63;
		gn_cyls = BurnHDDGetSectorCount(gn_disk) / (gn_heads * gn_secs);
	}

	UINT8 ident[512];
	if (BurnHDDGetMetadata(gn_disk, BURN_HDD_TAG('I','D','N','T'), 0, ident, sizeof(ident), &len) == 0 && len == 512) {
		for (INT32 i = 0; i < 256; i++) gn_identify[i] = ident[i * 2] | (ident[i * 2 + 1] << 8);
	} else {
		// a CompactFlash card's identify data (or a hard disk's)
		const UINT32 total = gn_cyls * gn_heads * gn_secs;
		memset(gn_identify, 0, sizeof(gn_identify));
		gn_identify[0] = gn_ata_hdd ? 0x0040 : 0x848a;
		gn_identify[1] = gn_cyls;
		gn_identify[3] = gn_heads;
		gn_identify[6] = gn_secs;
		gn_identify[7] = total >> 16;
		gn_identify[8] = total & 0xffff;
		gn_identify[22] = 4;
		gn_identify[47] = 0x0001;
		gn_identify[49] = 0x0200;
		gn_identify[51] = 0x0200;
		gn_identify[53] = 0x0003;
		gn_identify[54] = gn_cyls;
		gn_identify[55] = gn_heads;
		gn_identify[56] = gn_secs;
		gn_identify[57] = total & 0xffff;
		gn_identify[58] = total >> 16;
		gn_identify[60] = total & 0xffff;
		gn_identify[61] = total >> 16;
		const char *model = gn_ata_hdd ? "FBNEO   Virtual Hard Disk       " : "FBNEO   Virtual CompactFlash    ";	// (words hold the characters big end first)
		for (INT32 i = 0; i < 16; i++) gn_identify[27 + i] = (model[i * 2] << 8) | model[i * 2 + 1];
	}
	if (!gn_ata_hdd && (gnet_card_type != GN_CARD_TAITO1 || gn_identify[0] == 0)) gn_identify[0] = 0x848a;
}

static void gn_ata_close()
{
	if (gn_disk) BurnHDDClose(gn_disk);
	gn_disk = NULL;
}

static INT32 gn_ata_ready()
{
	return (gn_disk != NULL) && (gn_ata.locked == 0);
}

static UINT64 gn_ata_now = ~0ULL;	// while finishing a busy period: when it ended

static void gn_ata_start_busy(INT32 what, UINT64 ticks)
{
	gn_ata.status |= ATA_ST_BSY;
	gn_ata.busy = what;
	gn_ata.busy_until = ((gn_ata_now != ~0ULL) ? gn_ata_now : PsxGetTicks()) + ticks;

	if (gn_ata_hdd) {
		// its interrupt comes when the time is over, whether or not the game is looking
		const INT64 left = (INT64)(gn_ata.busy_until - PsxGetTicks());
		PsxScheduleDeviceEvent((left > 0) ? left : 1);
	}
}

static void gn_ata_soft_reset()
{
	gn_ata.buffer_offset = 0;
	gn_ata.buffer_size = 0;
	gn_ata.status = 0;
	gn_ata_start_busy(ATA_BUSY_DIAG, 2 * GN_TICKS_MS);
	gn_ata.status |= ATA_ST_DSC;
}

// the card's reset line (power on, or from the RF5C296)
static void gn_ata_card_reset()
{
	GnAta *a = &gn_ata;
	UINT8 reg = a->card_reg;

	memset(a, 0, sizeof(*a));
	a->card_reg = reg;
	a->pin_replacement = 0x002e;
	a->block_count = 1;

	if (gn_has_key) {
		a->locked = (gnet_card_type == GN_CARD_TAITO1) ? 0x1ff : (gnet_card_type == GN_CARD_ATAFLASH) ? 0 : 1;
	}

	a->status = 0;
	gn_ata_start_busy(ATA_BUSY_DETECT, 2 * GN_TICKS_MS);
}

static UINT32 gn_ata_lba()
{
	GnAta *a = &gn_ata;
	if (a->device_head & 0x40) {
		return ((a->device_head & 0x0f) << 24) | (a->cylinder_high << 16) | (a->cylinder_low << 8) | a->sector_number;
	}
	return (((a->cylinder_high << 8) | a->cylinder_low) * gn_heads + (a->device_head & 0x0f)) * gn_secs + a->sector_number - 1;
}

static void gn_ata_next_sector()
{
	GnAta *a = &gn_ata;
	UINT8 head = a->device_head & 0x0f;

	if (a->device_head & 0x40) {
		if (++a->sector_number == 0) {
			if (++a->cylinder_low == 0) {
				if (++a->cylinder_high == 0) head++;
			}
		}
	} else {
		if (++a->sector_number > gn_secs) {
			a->sector_number = 1;
			if (++head >= gn_heads) {
				head = 0;
				if (++a->cylinder_low == 0) a->cylinder_high++;
			}
		}
	}

	a->device_head = (a->device_head & ~0x0f) | (head & 0x0f);
}

static void gn_ata_finished_read()
{
	GnAta *a = &gn_ata;

	if (gn_disk && BurnHDDRead(gn_disk, gn_ata_lba(), 1, a->buffer) == 0) {
		if (a->sectors_remaining != 1) gn_ata_next_sector();
		a->buffer_offset = 0;
		a->buffer_size = 512;
		if (a->command == 0x40 || a->command == 0x41) {
			// verify: nothing to transfer
			if (a->sectors_remaining > 0) a->sectors_remaining--;
			a->sector_count = a->sectors_remaining;
			if (a->sectors_remaining > 0) gn_ata_start_busy(ATA_BUSY_COMMAND, 14);
			else gn_ata_irq();
		} else {
			a->status |= ATA_ST_DRQ;
			gn_ata_irq();
		}
	} else {
		a->status |= ATA_ST_ERR;
		a->error = 0x80;	// bad sector
		gn_ata_irq();
	}
}

static void gn_ata_finished_command()
{
	GnAta *a = &gn_ata;

	switch (a->command) {
		case 0xec:	// identify device
			for (INT32 i = 0; i < 256; i++) {
				a->buffer[i * 2 + 0] = gn_identify[i] & 0xff;
				a->buffer[i * 2 + 1] = gn_identify[i] >> 8;
			}
			a->buffer_offset = 0;
			a->buffer_size = 512;
			a->status |= ATA_ST_DRQ;
			gn_ata_irq();
		break;

		case 0x20: case 0x21: case 0xc4: case 0x40: case 0x41:
			gn_ata_finished_read();
		break;

		case 0x30: case 0x31: case 0xc5:
			// write: the next sector's buffer is ready
			a->buffer_offset = 0;
			a->buffer_size = 512;
			a->status |= ATA_ST_DRQ;
			gn_ata_irq();
		break;

		default:	// recalibrate, initialize device parameters, set features
			gn_ata_irq();
		break;
	}
}

static void gn_ata_update()
{
	GnAta *a = &gn_ata;

	while ((a->status & ATA_ST_BSY) && a->busy != ATA_BUSY_RESET && PsxGetTicks() >= a->busy_until) {
		INT32 what = a->busy;
		a->status &= ~ATA_ST_BSY;
		a->busy = ATA_BUSY_NONE;
		gn_ata_now = a->busy_until;	// (what it starts next starts then)

		switch (what) {
			case ATA_BUSY_DETECT:
				gn_ata_soft_reset();
			break;

			case ATA_BUSY_DIAG:
				a->error = gn_disk ? 0x01 : 0x00;	// diagnostic passed
				if (gn_ata_ready()) a->status |= ATA_ST_DRDY;
				a->sector_count = 1;	// signature
				a->sector_number = 1;
				a->cylinder_low = 0;
				a->cylinder_high = 0;
				a->device_head = 0;
				if (a->command == 0x90) gn_ata_irq();	// (not after a reset)
			break;

			case ATA_BUSY_COMMAND:
				gn_ata_finished_command();
			break;
		}
		gn_ata_now = ~0ULL;
	}
}

static void gn_ata_command(UINT8 cmd)
{
	GnAta *a = &gn_ata;

	a->command = cmd;
	a->buffer_offset = 0;
	a->buffer_size = 512;
	a->status &= ~ATA_ST_ERR;
	a->error = 0;

	// Taito protection
	switch (gnet_card_type) {
		case GN_CARD_TAITO2:
			if (cmd == 0xfe) { a->sector_count = 1; a->status |= ATA_ST_DRDY; return; }	// unlock 1
			if (cmd == 0xfc) { a->status |= ATA_ST_DRQ; return; }							// unlock 2 (key in the buffer)
		break;

		case GN_CARD_TAITOCF:
			if (cmd == 0x0f) {
				if (a->feature == gn_key[0] && (a->sector_count & 0xff) == gn_key[1] && a->sector_number == gn_key[2] && a->cylinder_low == gn_key[3] && a->cylinder_high == gn_key[4]) {
					a->locked = 0;
				} else {
					a->status &= ~ATA_ST_DRDY;
				}
				return;
			}
		break;
	}

	if (a->locked) {
		a->status |= ATA_ST_ERR;
		a->error = 0;
		a->status &= ~ATA_ST_DRDY;
		return;
	}

	switch (cmd) {
		case 0x20: case 0x21: case 0xc4:	// read sectors / read multiple
		case 0x40: case 0x41:				// read verify
			a->sectors_remaining = a->sector_count ? a->sector_count : 0x100;
			gn_ata_start_busy(ATA_BUSY_COMMAND, 0);
		break;

		case 0x30: case 0x31: case 0xc5:	// write sectors / write multiple
			a->sectors_remaining = a->sector_count ? a->sector_count : 0x100;
			a->status |= ATA_ST_DRQ;
		break;

		case 0xec:							// identify device
		case 0x10:							// recalibrate
		case 0x91:							// initialize device parameters
		case 0xef:							// set features
			gn_ata_start_busy(ATA_BUSY_COMMAND, 339);
		break;

		case 0xc6:							// set multiple mode
			a->block_count = a->sector_count ? a->sector_count : 0x100;
			gn_ata_irq();
		break;

		case 0x70: case 0xe0: case 0xe1: case 0xe3: case 0xe5: case 0xe7:	// seek, idle, flush...
			gn_ata_irq();
		break;

		case 0x90:							// execute device diagnostic
			gn_ata_start_busy(ATA_BUSY_DIAG, 2 * GN_TICKS_MS);
		break;

		default:
			a->status |= ATA_ST_ERR;
			a->error = 0x04;	// aborted
			gn_ata_irq();
		break;
	}
}

// the buffer has been read out
static void gn_ata_read_buffer_empty()
{
	GnAta *a = &gn_ata;
	a->buffer_offset = 0;
	a->status &= ~ATA_ST_DRQ;

	if (a->command == 0xec || a->command == 0xfc) return;

	if (a->sectors_remaining > 0) {
		a->sectors_remaining--;
		a->sector_count = a->sectors_remaining;
	}
	if (a->sectors_remaining > 0) {
		if (a->command == 0xc4) gn_ata_finished_read();
		else gn_ata_start_busy(ATA_BUSY_COMMAND, 14);
	}
}

// a full buffer has been written
static void gn_ata_write_buffer_full()
{
	GnAta *a = &gn_ata;
	a->buffer_offset = 0;
	a->status &= ~ATA_ST_DRQ;

	if (a->command == 0xfc) {
		// Taito type 2 unlock: the key is in bytes 2-6, the rest are zeroes
		INT32 bad = 0;
		for (INT32 i = 0; !bad && i < 512; i++) {
			bad = ((i < 2 || i >= 7) && a->buffer[i]) || ((i >= 2 && i < 7) && a->buffer[i] != gn_key[i - 2]);
		}
		if (bad) {
			a->status |= ATA_ST_ERR;
			a->error = 0;
		} else {
			a->locked = 0;
		}
		return;
	}

	if (a->command == 0x30 || a->command == 0x31 || a->command == 0xc5) {
		if (gn_disk == NULL || BurnHDDWrite(gn_disk, gn_ata_lba(), 1, a->buffer)) {
			a->status |= ATA_ST_ERR;
			a->error = 0x10;
			return;
		}
		if (a->sectors_remaining > 0) {
			a->sectors_remaining--;
			a->sector_count = a->sectors_remaining;
		}
		if (a->sectors_remaining > 0) {
			gn_ata_next_sector();
			gn_ata_start_busy(ATA_BUSY_COMMAND, 14);
		} else {
			gn_ata_irq();	// all written
		}
	}
}

// io space (byte offsets 0-7: command block, 8-15: control block); bytes: nMask 0x00ff
static UINT16 gn_ata_read(UINT32 offset, UINT16 nMask)
{
	GnAta *a = &gn_ata;

	gn_ata_update();

	if (a->device_head & 0x10) return 0;	// device 1: not there

	if (offset >= 8) {
		if ((offset & 7) == 6) return a->status;	// alternate status
		if ((offset & 7) == 7) return 1;			// drive address
		return 0xffff;
	}

	if ((a->status & ATA_ST_BSY) && offset != 0) return a->status;

	switch (offset) {
		case 0: {
			if ((a->status & (ATA_ST_BSY | ATA_ST_DRQ)) != ATA_ST_DRQ) return 0xffff;
			UINT16 d = a->buffer[a->buffer_offset & 0x1ff];
			INT32 size = 1;
			if (nMask & 0xff00) {
				d |= a->buffer[(a->buffer_offset + 1) & 0x1ff] << 8;
				size = 2;
			} else {
				d |= 0xff00;
			}
			a->buffer_offset += size;
			if (a->buffer_offset >= a->buffer_size) gn_ata_read_buffer_empty();
			return d;
		}
		case 1: return 0xff00 | a->error;
		case 2: return 0xff00 | (a->sector_count & 0xff);
		case 3: return 0xff00 | a->sector_number;
		case 4: return 0xff00 | a->cylinder_low;
		case 5: return 0xff00 | a->cylinder_high;
		case 6: return 0xff00 | a->device_head;
		case 7: return 0xff00 | a->status;
	}

	return 0xffff;
}

static void gn_ata_write(UINT32 offset, UINT16 data, UINT16 nMask)
{
	GnAta *a = &gn_ata;

	gn_ata_update();

	if (offset >= 8) {
		if ((offset & 7) == 6) {
			UINT8 old = a->device_control;
			a->device_control = data;
			if ((old ^ data) & 0x04) {
				if (data & 0x04) {
					a->status |= ATA_ST_BSY;	// held in reset
					a->busy = ATA_BUSY_RESET;
				} else if (a->busy == ATA_BUSY_RESET) {
					a->busy = ATA_BUSY_NONE;
					gn_ata_soft_reset();
				}
			}
		}
		return;
	}

	if ((a->status & ATA_ST_DRQ) && offset != 0 && (offset != 6 || (data & 0xff) != a->device_head)) {
		// a register write in the middle of a transfer stops it
		a->status &= ~(ATA_ST_DRQ | ATA_ST_BSY);
		a->busy = ATA_BUSY_NONE;
		a->status |= ATA_ST_ERR;
		a->error = 0x04;
	}

	if (a->status & ATA_ST_BSY) return;

	switch (offset) {
		case 0:
			if (a->device_head & 0x10) return;
			if (!(a->status & ATA_ST_DRQ)) return;
			a->buffer[a->buffer_offset++ & 0x1ff] = data;
			if (nMask & 0xff00) a->buffer[a->buffer_offset++ & 0x1ff] = data >> 8;
			if (a->buffer_offset >= a->buffer_size) gn_ata_write_buffer_full();
		break;
		case 1: a->feature = data; break;
		case 2: a->sector_count = data & 0xff; break;
		case 3: a->sector_number = data; break;
		case 4: a->cylinder_low = data; break;
		case 5: a->cylinder_high = data; break;
		case 6: a->device_head = data; break;
		case 7:
			if (a->device_head & 0x10) return;
			gn_ata_command(data & 0xff);
		break;
	}
}

// attribute memory (word offsets): the CIS, the configuration registers and the Taito key
static UINT16 gn_card_read_reg(UINT32 offset)
{
	if (gn_disk == NULL) return 0xffff;

	if (gnet_card_type == GN_CARD_TAITO1 && offset == 0x201) return gn_ata.locked != 0;

	switch (offset) {
		case 0x100: return gn_ata.config_option;
		case 0x101: return gn_ata.config_status;
		case 0x102: return gn_ata.pin_replacement;
	}
	if (offset < 0x100) return gn_cis[offset];

	return 0xffff;
}

static void gn_card_write_reg(UINT32 offset, UINT16 data)
{
	if (gnet_card_type == GN_CARD_TAITO1 && offset >= 0x280 && offset <= 0x288) {
		const INT32 pos = offset - 0x280;
		const UINT8 k = (pos < 5) ? gn_key[pos] : 0;
		if ((data & 0xff) == k) gn_ata.locked &= ~(1 << pos);
		else gn_ata.locked |= 1 << pos;
		return;
	}

	switch (offset) {
		case 0x100: gn_ata.config_option = data; break;
		case 0x101: gn_ata.config_status = data; break;
	}
}

// RF5C296 io space (byte offsets)
static UINT16 gn_io_read(UINT32 offset, UINT16 nMask)
{
	switch (offset) {
		case 0x3e0: return gn_ata.card_reg;
		case 0x3e1: return 0;
	}
	return gn_ata_read(offset, nMask);
}

static void gn_io_write(UINT32 offset, UINT16 data, UINT16 nMask)
{
	switch (offset) {
		case 0x3e0: gn_ata.card_reg = data; return;
		case 0x3e1:
			// interrupt and general control register: bit 6 clear = card reset
			if (gn_ata.card_reg == 0x03 && !(data & 0x40)) gn_ata_card_reset();
			return;
	}
	gn_ata_write(offset, data, nMask);
}

// Judge Dredd's hard disk: one register per halfword, control block at
// 0x1fbfff80, command block at 0x1fbfff90
static inline INT32 jd_ata_reg(UINT32 a)
{
	return (a >= 0x1fbfff90) ? ((a - 0x1fbfff90) >> 1) : (8 + ((a - 0x1fbfff80) >> 1));
}

static inline INT32 jd_ata_range(UINT32 a)
{
	return board->nFamily == F_JDREDD && a >= 0x1fbfff80 && a <= 0x1fbfff9f;
}

static void hdd_ata_event()
{
	gn_ata_update();
}

// COH-1000W: the disk behind a VIA VT83C461 (16 bit window at 0x1f7e4000,
// 32 bit data port at 0x1f7f4000), its data also read by DMA channel 5
static UINT16 tw_latch;
static UINT8 tw_config[0x10];
static UINT8 tw_config_num;
static UINT8 tw_config_unk;

static inline INT32 tw_range(UINT32 a)
{
	return board->nFamily == F_TW && a >= 0x1f7e4000 && a <= 0x1f7f4fff;
}

static INT32 tw_ata_reg(UINT32 b)	// (byte offset in the window: -1 nothing)
{
	if (b >= 0x1f0 && b <= 0x1f7) return b - 0x1f0;
	if (b >= 0x3f0 && b <= 0x3f7) return 8 + (b - 0x3f0);
	return -1;
}

static UINT8 tw_config_r(INT32 n)
{
	switch (n) {
		case 1: return tw_config_unk;
		case 2: return tw_config_num;
		case 3: return (tw_config_num < 0x10) ? tw_config[tw_config_num] : 0;
	}
	return 0;
}

static void tw_config_w(INT32 n, UINT8 d)
{
	switch (n) {
		case 1: tw_config_unk = d; break;
		case 2: tw_config_num = d; break;
		case 3: if (tw_config_num < 0x10) tw_config[tw_config_num] = d; break;
	}
}

static UINT16 tw_read16(UINT32 a)
{
	if (a >= 0x1f7e8000 && a <= 0x1f7e8003) return tw_irqctrl;

	const UINT32 b = a & 0xffe;

	if (a >= 0x1f7f4000) {
		// a 32 bit read of the data port, a halfword at a time
		if (b == 0x1f0) {
			const UINT16 lo = gn_ata_read(0, 0xffff);
			tw_latch = gn_ata_read(0, 0xffff);
			return lo;
		}
		if (b == 0x1f2) return tw_latch;
		return 0xffff;
	}

	if (a > 0x1f7e4fff) return 0xffff;
	if (b >= 0x30 && b < 0x40) return (b & 2) ? 0 : tw_config_r((b >> 2) & 3);

	const INT32 r = tw_ata_reg(b);
	if (r < 0) return 0xffff;
	if (r == 0) return gn_ata_read(0, 0xffff);
	return gn_ata_read(r, 0x00ff) & 0xff;	// (only the register at the even address)
}

static UINT8 tw_read8(UINT32 a)
{
	if (a >= 0x1f7e8000 && a <= 0x1f7e8003) return tw_irqctrl >> ((a & 1) * 8);
	if (a < 0x1f7e4000 || a > 0x1f7e4fff) return tw_read16(a & ~1) >> ((a & 1) * 8);

	const UINT32 b = a & 0xfff;
	if (b >= 0x30 && b < 0x40) return (b & 3) ? 0 : tw_config_r((b >> 2) & 3);

	const INT32 r = tw_ata_reg(b);
	if (r < 0) return 0xff;
	return gn_ata_read(r, 0x00ff) & 0xff;
}

static void tw_write16(UINT32 a, UINT16 d)
{
	if (a >= 0x1f7e8000 && a <= 0x1f7e8003) { tw_irqctrl = d; return; }
	if (a > 0x1f7e4fff) return;

	const UINT32 b = a & 0xffe;
	if (b >= 0x30 && b < 0x40) {
		if (!(b & 2)) tw_config_w((b >> 2) & 3, d);
		return;
	}

	const INT32 r = tw_ata_reg(b);
	if (r == 0) gn_ata_write(0, d, 0xffff);
	else if (r > 0) gn_ata_write(r, d & 0xff, 0x00ff);
}

static void tw_write8(UINT32 a, UINT8 d)
{
	if (a >= 0x1f7e8000 && a <= 0x1f7e8003) {
		if (a & 1) tw_irqctrl = (tw_irqctrl & 0x00ff) | (d << 8);
		else tw_irqctrl = (tw_irqctrl & 0xff00) | d;
		return;
	}
	if (a > 0x1f7e4fff) return;

	const UINT32 b = a & 0xfff;
	if (b >= 0x30 && b < 0x40) {
		if (!(b & 3)) tw_config_w((b >> 2) & 3, d);
		return;
	}

	const INT32 r = tw_ata_reg(b);
	if (r > 0) gn_ata_write(r, d, 0x00ff);
}

static void tw_dma5_read(UINT32 *ram, UINT32 addr, INT32 size)
{
	UINT8 *p = (UINT8*)ram;
	const UINT32 mask = PsxGetRamSize() - 1;

	for (INT32 i = 0; i < size * 2; i++, addr += 2) {
		const UINT16 d = gn_ata_read(0, 0xffff);
		p[addr & mask] = d & 0xff;
		p[(addr + 1) & mask] = d >> 8;
	}
}

// the GPU latches one gun a frame, the game reads which one from SERVICE bit 3
static void jd_vblank()
{
	jd_gun_mux ^= 1;

	const INT32 x = 0x392 + (BurnGunReturnX(jd_gun_mux) * (0xcb3 - 0x392)) / 255;
	const INT32 y = 0x02c + (BurnGunReturnY(jd_gun_mux) * (0x218 - 0x02c)) / 255;

	// at the edge: aiming off the screen (reload)
	if (x > 0x393 && x < 0xcb2 && y > 0x02d && y < 0x217 && !ZnReload[jd_gun_mux]) PsxGpuSetLightgun(x, y);
}

// flash bank at 0x1f000000
enum { GNB_NONE = -1, GNB_CARD = -2, GNB_EPROM = -3 };

static INT32 gnet_bank()
{
	return ((gnet_control >> 2) & 1) | ((DrvDips[1] & 1) << 1);
}

static INT32 gnet_decode(UINT32 a, UINT32 *off)
{
	a &= 0x7fffff;

	switch (gnet_bank()) {
		case 0:
			if (a < 0x200000) { *off = a; return FL_FIRM; }
			if (a < 0x300000) { *off = a - 0x200000; return GNB_CARD; }
			if (a < 0x380000) { *off = a - 0x300000; return FL_ZOOMPROG; }
		break;

		case 1:
		case 3:
			if (a < 0x600000) { *off = a & 0x1fffff; return FL_WAVE0 + (a >> 21); }
		break;

		case 2:
			if (a < 0x100000) { *off = a; return GNB_EPROM; }
			if (a < 0x200000) { *off = a & 0x7ffff; return FL_ZOOMPROG; }
			if (a < 0x400000) { *off = a - 0x200000; return FL_FIRM; }
		break;
	}

	return GNB_NONE;
}

static UINT16 gnet_bus_read16(UINT32 a)
{
	UINT32 off = 0;
	INT32 chip = gnet_decode(a, &off);

	if (chip >= 0) return gn_flash_read(&gn_flash[chip], off >> 1);
	if (chip == GNB_CARD) return gn_card_read_reg(off >> 1);
	if (chip == GNB_EPROM) return GnEprom[off & ~1] | (GnEprom[off | 1] << 8);

	return 0xffff;
}

static void gnet_bus_write16(UINT32 a, UINT16 d)
{
	UINT32 off = 0;
	INT32 chip = gnet_decode(a, &off);

	if (chip >= 0) gn_flash_write(&gn_flash[chip], off >> 1, d);
	if (chip == GNB_CARD) gn_card_write_reg(off >> 1, d);

	if (zn_handles && chip == GNB_NONE && gnet_bank() == 0 && (a & 0x7ffffe) == 0x600000) {
		zn_handle_weight[0] = d & 0x1f;
		zn_handle_weight[1] = (d >> 8) & 0x1f;
	}
}

static void gnet_control_w(UINT8 data)
{
	// 20 = watchdog, 10 = sound reset, 04 = flash bank
	if (gnet_has_zoom) {
		sound_sync();
		TaitoZoomSetHalt((data >> 4) & 1);

		if (~data & gnet_control & 0x10) {
			// this also readies the sound flash chips
			for (INT32 i = FL_ZOOMPROG; i <= FL_WAVE2; i++) gn_flash_write(&gn_flash[i], 0, 0xff);
		}
	}

	if ((data ^ gnet_control) & 0x20) gnet_watchdog = 0;

	gnet_control = data;
}

// returns 1 when the access was G-NET's
static INT32 gnet_read(UINT32 a, INT32 size, UINT32 *val)
{
	if (a >= 0x1f000000 && a <= 0x1f7fffff) {
		switch (size) {
			case 1: *val = gnet_bus_read16(a & ~1) >> ((a & 1) * 8); break;
			case 2: *val = gnet_bus_read16(a); break;
			default: *val = gnet_bus_read16(a) | (gnet_bus_read16(a + 2) << 16); break;
		}
		return 1;
	}

	if (a >= 0x1fb00000 && a <= 0x1fb0ffff) {
		const UINT32 o = a & 0xffff;
		switch (size) {
			case 1: *val = gn_io_read(o, 0x00ff) & 0xff; break;
			case 2: *val = gn_io_read(o, 0xffff); break;
			default: *val = gn_io_read(o, 0xffff) | (gn_io_read(o + 2, 0xffff) << 16); break;
		}
		return 1;
	}

	switch (a & ~3) {
		case 0x1fa30000: *val = gnet_control3; return 1;
		case 0x1fb40000: *val = gnet_control; return 1;
		case 0x1fb70000: *val = 2; return 1;
		case 0x1fbc0000: *val = TaitoZoomSoundIrqRead(); return 1;
	}

	if (a >= 0x1fbe0000 && a <= 0x1fbe01ff) {
		sound_sync();
		const INT32 o = (a & 0x1fc) >> 1;
		UINT32 v = TaitoZoomSharedRamRead(o) | (TaitoZoomSharedRamRead(o + 1) << 16);
		*val = v >> ((a & 3) * 8);
		return 1;
	}

	return 0;
}

static INT32 gnet_write(UINT32 a, INT32 size, UINT32 d)
{
	if (a >= 0x1f000000 && a <= 0x1f7fffff) {
		if (size == 1) {
			gnet_bus_write16(a & ~1, (a & 1) ? (d << 8) : d);
		} else {
			gnet_bus_write16(a, d);	// (32 bit accesses come here as two halves)
		}
		return 1;
	}

	if (a >= 0x1fb00000 && a <= 0x1fb0ffff) {
		const UINT32 o = a & 0xffff;
		gn_io_write(o, d & ((size == 1) ? 0xff : 0xffff), (size == 1) ? 0x00ff : 0xffff);
		return 1;
	}

	if (a == 0x1fa30000) { gnet_control3 = d; return 1; }
	if (a == 0x1fb40000) { gnet_control_w(d); return 1; }
	if (a == 0x1fb60000) { gnet_control2 = d; return 1; }
	if (a == 0x1fb60001 || a == 0x1fb70000 || a == 0x1fb70001) return 1;

	if (size == 2) {
		if (a == 0x1fb80000) { sound_sync(); TaitoZoomRegDataWrite(d); return 1; }
		if (a == 0x1fb80002) { sound_sync(); TaitoZoomRegAddressWrite(d); return 1; }
		if (a == 0x1fba0000) { sound_sync(); TaitoZoomSoundIrqWrite(); return 1; }
	}

	if (a >= 0x1fbe0000 && a <= 0x1fbe01ff) {
		if ((a & 1) == 0) {
			sound_sync();
			TaitoZoomSharedRamWrite((a & 0x1ff) >> 1, d);
		}
		return 1;
	}

	return 0;
}

static void gnet_reset()
{
	for (INT32 i = 0; i < FL_MAX; i++) gn_flash_reset(&gn_flash[i]);

	gnet_control = 0x10;
	gnet_control2 = 0;
	gnet_control3 = 0;
	gnet_watchdog = 0;

	TaitoZoomReset();
	TaitoZoomSetHalt(1);	// no valid program in the flash before the BIOS has put one there

	gn_ata.card_reg = 0;
	gn_ata_card_reset();
}

static void gnet_scan(INT32 nAction)
{
	if (nAction & ACB_NVRAM) {
		ScanVar(GnFlashMem, 0x200000 + 0x80000 + 0x600000, "G-NET flash");
	}

	if (nAction & ACB_DRIVER_DATA) {
		for (INT32 i = 0; i < FL_MAX; i++) {
			SCAN_VAR(gn_flash[i].mode);
			SCAN_VAR(gn_flash[i].status);
			SCAN_VAR(gn_flash[i].master_lock);
			SCAN_VAR(gn_flash[i].busy_until);
		}
		SCAN_VAR(gn_ata);
		SCAN_VAR(gnet_control);
		SCAN_VAR(gnet_control2);
		SCAN_VAR(gnet_control3);
		SCAN_VAR(gnet_watchdog);
	}
}


// Main CPU external bus
static inline UINT32 port32(INT32 n)
{
	if (n == 2 && board->nFamily == F_JDREDD) return (ZnPort[2] & ~0x08) | (jd_gun_mux ? 0 : 0x08);
	return ZnPort[n];
}

static UINT32 zn_read32(UINT32 a)
{
	if (jd_ata_range(a)) return gn_ata_read(jd_ata_reg(a), 0xffff) | (gn_ata_read(jd_ata_reg(a + 2), 0xffff) << 16);
	if (tw_range(a)) {
		if (a == 0x1f7e41f0) return gn_ata_read(0, 0xffff) | (gn_ata_read(0, 0xffff) << 16);
		return tw_read16(a) | (tw_read16(a + 2) << 16);
	}

	if (board->nFamily == F_GNET) {
		UINT32 v;
		if (gnet_read(a, 4, &v)) return v;
	}

	// common ZN board
	switch (a) {
		case 0x1fa00000: return port32(0);
		case 0x1fa00100: return port32(1);
		case 0x1fa00200: return port32(2);
		case 0x1fa00300: return port32(3);
		case 0x1fa10000: return port32(4);
		case 0x1fa10100: return port32(5);
		case 0x1fa10200: return 0x60 | ((board->nFamily == F_TW) ? 2 : 1) | ((board->nVramLines > 512) ? 8 : 0);	// rev 0, 4/8MB RAM, 512KB SPU RAM, 1/2MB VRAM
		case 0x1fa10300: return znsecsel;
		case 0x1fa20000: return coin_reg;
		case 0x1fb20000:
		case 0x1fb20004: return 0xffffffff;
	}

	if (a >= 0x1faf0000 && a <= 0x1faf07ff) {
		const UINT32 o = a & 0x7fc;
		return DrvEEPROM[o] | (DrvEEPROM[o + 1] << 8) | (DrvEEPROM[o + 2] << 16) | (DrvEEPROM[o + 3] << 24);
	}

	if (board->bZn2) {
		if (a >= 0x1fa51c00 && a <= 0x1fa51dff) return 0;
		if (a == 0x1fa60000) {
			zn2_spu_hack ^= 8;
			return zn2_spu_hack;
		}
	}

	switch (board->nFamily) {
		case F_CAPCOM:
			if (a == 0x1fb40010) return 0xffffffff;	// KICK1 (the kick harness buttons are the P3/P4 ones)
			if (a == 0x1fb40020) return 0xffffffff;	// KICK2
		break;

		case F_TAITO_A:
			if (a == 0x1fb80000) {
				UINT32 r = 0;
				sound_sync();
				r = TC0140SYTCommRead();
				return r << 16;	// (0x1fb80002)
			}
		break;

		case F_TAITO_B:
			if (a >= 0x1fb00000 && a <= 0x1fb003ff) {
				const UINT32 o = (a & 0x3fc) >> 1;
				return DrvFRAM[o] | (DrvFRAM[o + 1] << 16);
			}
			if (a == 0x1fbc0000) return TaitoZoomSoundIrqRead();
			if (a >= 0x1fbe0000 && a <= 0x1fbe01ff) {
				sound_sync();
				const INT32 o = (a & 0x1fc) >> 1;
				return TaitoZoomSharedRamRead(o) | (TaitoZoomSharedRamRead(o + 1) << 16);
			}
		break;

		case F_ACCLAIM:
			if (a >= 0x1f200000 && a <= 0x1f207fff && acclaim_bank[0] == 0) {
				const UINT32 o = a & 0x7ffc;
				return DrvSRAM[o] | (DrvSRAM[o + 1] << 8) | (DrvSRAM[o + 2] << 16) | (DrvSRAM[o + 3] << 24);
			}
			if (a == 0x1fbfff08) return 0x400;
			if (a == 0x1fbfff80) return 0xffff;
		break;

		case F_CBAJ:
			if (a == 0x1fb00000) return fifo_read(1) | ((fifo_ef(1) << 1) << 24);
		break;
	}

	return 0;
}

static UINT8 zn_read8(UINT32 a)
{
	if (jd_ata_range(a)) return gn_ata_read(jd_ata_reg(a & ~1), (a & 1) ? 0xff00 : 0x00ff) >> ((a & 1) * 8);
	if (tw_range(a)) return tw_read8(a);
	if (board->nFamily == F_GNET) {
		UINT32 v;
		if (gnet_read(a, 1, &v)) return v;
	}
	// byte wide registers with side effects
	if (board->nFamily == F_CBAJ) {
		if (a == 0x1fb00000) { sound_sync(); return fifo_read(1); }
		if (a == 0x1fb00003) { sound_sync(); return fifo_ef(1) << 1; }
		// (nothing at 1 and 2: going on to zn_read32() below would take a byte out of
		// the FIFO. The game reads the status as a halfword at 0x1fb00002, so every
		// poll lost the Z80's reply: "Z80 HARDWEAR ERROR!!")
		if (a == 0x1fb00001 || a == 0x1fb00002) return 0;
	}
	if (board->nFamily == F_TAITO_A && a == 0x1fb80002) {
		sound_sync();
		return TC0140SYTCommRead();
	}

	return zn_read32(a & ~3) >> ((a & 3) * 8);
}

static UINT16 zn_read16(UINT32 a)
{
	if (jd_ata_range(a)) return gn_ata_read(jd_ata_reg(a), 0xffff);
	if (tw_range(a)) return tw_read16(a);
	if (board->nFamily == F_GNET) {
		UINT32 v;
		if (gnet_read(a, 2, &v)) return v;
	}
	if (board->nFamily == F_CBAJ && (a & ~3) == 0x1fb00000) {
		return zn_read8(a) | (zn_read8(a + 1) << 8);
	}
	if (board->nFamily == F_TAITO_A && a == 0x1fb80002) {
		return zn_read8(a);
	}

	return zn_read32(a & ~3) >> ((a & 2) * 8);
}

static void zn_write8(UINT32 a, UINT8 d)
{
	if (jd_ata_range(a)) {
		if (!(a & 1)) gn_ata_write(jd_ata_reg(a), d, 0x00ff);
		return;
	}
	if (tw_range(a)) { tw_write8(a, d); return; }

	switch (a) {
		case 0x1fa10300:
			znsecsel_w(d);
			if (board->nFamily == F_RAIZING && rom_bank != (d & 3)) {
				rom_bank = d & 3;	// the Raizing board's ROM bank is the low bits of znsecsel
				bank_update();
			}
		return;
		case 0x1fa20000: coin_reg = d; return;
	}

	if (a >= 0x1faf0000 && a <= 0x1faf07ff) {
		DrvEEPROM[a & 0x7ff] = d;
		return;
	}

	if (board->nFamily == F_GNET && gnet_write(a, 1, d)) return;

	switch (board->nFamily) {
		case F_CAPCOM:
			if (a == 0x1fb00000) { rom_bank = d & 0x0f; bank_update(); return; }
			if (a == 0x1fb60000) {
				if (!board->bNoSound) {
					sound_sync();
					soundlatch = d;
					ZetOpen(0);
					ZetNmi();
					ZetClose();
				}
				return;
			}
		break;

		case F_TAITO_A:
		case F_TAITO_B:
			if (a == 0x1fb40000) { rom_bank = d & 3; bank_update(); return; }	// (bit 5: watchdog)
			if (board->nFamily == F_TAITO_A) {
				if (a == 0x1fb80000) { sound_sync(); TC0140SYTPortWrite(d); return; }
				if (a == 0x1fb80002) { sound_sync(); TC0140SYTCommWrite(d); return; }
			} else {
				if (a >= 0x1fb00000 && a <= 0x1fb003ff) {
					if ((a & 1) == 0) DrvFRAM[(a & 0x3ff) >> 1] = d;
					return;
				}
				if (a >= 0x1fbe0000 && a <= 0x1fbe01ff) {
					if ((a & 1) == 0) {
						sound_sync();
						TaitoZoomSharedRamWrite((a & 0x1ff) >> 1, d);
					}
					return;
				}
			}
		break;

		case F_RAIZING:
			if (a == 0x1fb00000) { sound_sync(); soundlatch = d; return; }
			if (a == 0x1fb00004) {
				sound_sync();
				SekOpen(0);
				SekSetIRQLine(2, CPU_IRQSTATUS_HOLD);
				SekClose();
				return;
			}
		break;

		case F_ACCLAIM:
			if (a >= 0x1f200000 && a <= 0x1f207fff) { DrvSRAM[a & 0x7fff] = d; return; }
		break;

		case F_ATLUS:
			if (a == 0x1fb00002) { rom_bank = d & 3; bank_update(); return; }
		break;

		case F_VISCO:
			if (a == 0x1fb00000) { rom_bank = d; bank_update(); return; }
		break;

		case F_TECMO:
			if (a == 0x1fb00006) { rom_bank = d; bank_update(); return; }
		break;

		case F_CBAJ:
			if (a == 0x1fb00006) { rom_bank = d; bank_update(); return; }
			if (a == 0x1fb00000) { sound_sync(); fifo_write(0, d); return; }
		break;
	}
}

static void atlus_irq_update();

static void zn_write16(UINT32 a, UINT16 d)
{
	if (jd_ata_range(a)) { gn_ata_write(jd_ata_reg(a), d, 0xffff); return; }
	if (tw_range(a)) { tw_write16(a, d); return; }
	if (board->nFamily == F_GNET && (a < 0x1faf0000 || a > 0x1faf07ff) && gnet_write(a, 2, d)) return;

	switch (board->nFamily) {
		case F_ATLUS:
			if (a == 0x1fb00000) {
				sound_sync();
				soundlatch16 = d;
				soundlatch_pending = 1;
				SekOpen(0);
				atlus_irq_update();
				SekClose();
				return;
			}
		break;

		case F_ACCLAIM:
			if (a == 0x1fbfff00 || a == 0x1fbfff02) {
				const INT32 offset = (a >> 1) & 1;
				acclaim_bank[offset] = d;
				bank_update();
				return;
			}
			if (a == 0x1fbfff80) {
				// all 16 bits go to the RAX sound board's latch
				sound_sync();
				RaxDataWrite(d);
				return;
			}
			if (a == 0x1fbfff12) return;
		break;

		case F_TAITO_B:
			if (a == 0x1fb80000) { sound_sync(); TaitoZoomRegDataWrite(d); return; }
			if (a == 0x1fb80002) { sound_sync(); TaitoZoomRegAddressWrite(d); return; }
			if (a == 0x1fba0000) { sound_sync(); TaitoZoomSoundIrqWrite(); return; }
		break;
	}

	zn_write8(a, d & 0xff);
	zn_write8(a + 1, d >> 8);
}

static void zn_write32(UINT32 a, UINT32 d)
{
	if (tw_range(a) && a == 0x1f7e41f0) {
		gn_ata_write(0, d & 0xffff, 0xffff);
		gn_ata_write(0, d >> 16, 0xffff);
		return;
	}
	zn_write16(a, d & 0xffff);
	zn_write16(a + 2, d >> 16);
}

// Capcom: Z80 + QSound
static void __fastcall capcom_z80_write(UINT16 a, UINT8 d)
{
	static UINT8 cmd[2];

	switch (a) {
		case 0xd000: cmd[0] = d; return;
		case 0xd001: cmd[1] = d; return;
		case 0xd002: QscWrite(d, (cmd[0] << 8) | cmd[1]); return;
		case 0xd003: snd_bank = d & 0x0f; capcom_sound_bank(); return;
	}
}

static UINT8 __fastcall capcom_z80_read(UINT16 a)
{
	if (a == 0xd007) return QscRead();
	return 0;
}

static UINT8 __fastcall capcom_z80_in(UINT16 a)
{
	if ((a & 0xff) == 0x00) return soundlatch;
	return 0;
}

// Taito FX-1A: Z80 + YM2610B
static void __fastcall taito_z80_write(UINT16 a, UINT8 d)
{
	switch (a) {
		case 0xe000:
		case 0xe001:
		case 0xe002:
		case 0xe003:
			BurnYM2610Write(a & 3, d);
		return;

		case 0xe200: TC0140SYTSlavePortWrite(d); return;
		case 0xe201: TC0140SYTSlaveCommWrite(d); return;

		case 0xf200: snd_bank = d & 7; taito_sound_bank(); return;
	}
}

static UINT8 __fastcall taito_z80_read(UINT16 a)
{
	switch (a) {
		case 0xe000:
		case 0xe001:
		case 0xe002:
		case 0xe003:
			return BurnYM2610Read(a & 3);

		case 0xe201: return TC0140SYTSlaveCommRead();
	}
	return 0;
}

static void taito_fm_irq(INT32, INT32 state)
{
	ZetSetIRQLine(0, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}


// Raizing: 68000 + YMF271
static UINT8 __fastcall raizing_68k_read_byte(UINT32 a)
{
	if (a >= 0x100000 && a <= 0x10001f) return (a & 1) ? BurnYMF271Read((a >> 1) & 0x0f) : 0xff;
	if (a == 0x180009) return soundlatch;
	return 0;
}

static UINT16 __fastcall raizing_68k_read_word(UINT32 a)
{
	if (a >= 0x100000 && a <= 0x10001f) return 0xff00 | BurnYMF271Read((a >> 1) & 0x0f);
	if (a == 0x180008) return soundlatch;
	return 0;
}

static void __fastcall raizing_68k_write_byte(UINT32 a, UINT8 d)
{
	if (a >= 0x100000 && a <= 0x10001f) {
		if (a & 1) BurnYMF271Write((a >> 1) & 0x0f, d);
		return;
	}
}

static void __fastcall raizing_68k_write_word(UINT32 a, UINT16 d)
{
	if (a >= 0x100000 && a <= 0x10001f) {
		BurnYMF271Write((a >> 1) & 0x0f, d & 0xff);
		return;
	}
}

static INT32 sek_stream_sync(INT32 nSoundRate)
{
	return (INT32)(((INT64)SekTotalCycles() * nSoundRate) / snd_cpu_hz);
}


// Atlus: 68000 + YMZ280B
static UINT8 atlus_ymz_irq_state;

static void atlus_irq_update()
{
	if (soundlatch_pending) SekSetIRQLine(3, CPU_IRQSTATUS_ACK);
	else if (atlus_ymz_irq_state) SekSetIRQLine(2, CPU_IRQSTATUS_ACK);
	else SekSetIRQLine(2, CPU_IRQSTATUS_NONE);
}

static UINT8 __fastcall atlus_68k_read_byte(UINT32 a)
{
	if (a == 0x100000 || a == 0x100001) {
		soundlatch_pending = 0;
		atlus_irq_update();
		return (a & 1) ? (soundlatch16 & 0xff) : (soundlatch16 >> 8);
	}
	if (a >= 0x200000 && a <= 0x200003) return (a & 1) ? YMZ280BRead((a >> 1) & 1) : 0xff;
	return 0;
}

static UINT16 __fastcall atlus_68k_read_word(UINT32 a)
{
	if (a == 0x100000) {
		soundlatch_pending = 0;
		atlus_irq_update();
		return soundlatch16;
	}
	if (a >= 0x200000 && a <= 0x200003) return 0xff00 | YMZ280BRead((a >> 1) & 1);
	return 0;
}

static void __fastcall atlus_68k_write_byte(UINT32 a, UINT8 d)
{
	if (a >= 0x200000 && a <= 0x200003) {
		if (a & 1) YMZ280BWrite((a >> 1) & 1, d);
		return;
	}
}

static void __fastcall atlus_68k_write_word(UINT32 a, UINT16 d)
{
	if (a >= 0x200000 && a <= 0x200003) {
		YMZ280BWrite((a >> 1) & 1, d & 0xff);
		return;
	}
}

static void atlus_ymz_irq(INT32 state)
{
	atlus_ymz_irq_state = state ? 1 : 0;
	atlus_irq_update();
}


// Cool Boarders Arcade Jam: Z80 + YMZ280B, FIFOs to the main CPU
static UINT8 __fastcall cbaj_z80_in(UINT16 a)
{
	switch (a & 0xff) {
		case 0x84:
		case 0x85: return YMZ280BRead(a & 1);
		case 0x90: return fifo_read(0);
		case 0x91: return fifo_ef(0) << 1;
	}
	return 0;
}

static void __fastcall cbaj_z80_out(UINT16 a, UINT8 d)
{
	switch (a & 0xff) {
		case 0x84:
		case 0x85: YMZ280BWrite(a & 1, d); return;
		case 0x90: fifo_write(1, d); return;
	}
}

static INT32 DrvDoReset()
{
	memset(AllRam, 0, RamEnd - AllRam);

	PsxReset();

	cat702_reset(&cat702[0]);
	cat702_reset(&cat702[1]);
	znmcu_reset();

	znsecsel = 0;
	coin_reg = 0;
	zn2_spu_hack = 0;
	zn_handle_last[0] = zn_handle_last[1] = 0;
	zn_handle_frac = 0;
	memset(zn_handle_moved, 0, sizeof(zn_handle_moved));
	memset(zn_handle_speed, 0, sizeof(zn_handle_speed));
	memset(zn_handle_weight, 0, sizeof(zn_handle_weight));
	if (zn_handles) {
		BurnTrackballReadReset();
		BurnWheelFeedbackReset();
	}
	rom_bank = 0;
	snd_bank = 0;
	soundlatch = 0;
	soundlatch16 = 0;
	soundlatch_pending = 0;
	atlus_ymz_irq_state = 0;
	capcom_irq_acc = 0;
	acclaim_bank[0] = acclaim_bank[1] = 0;
	memset(fifo, 0, sizeof(fifo));

	bank_update();

	switch (board->nFamily) {
		case F_CAPCOM:
			if (!board->bNoSound) {
				ZetOpen(0);
				ZetReset();
				capcom_sound_bank();
				ZetClose();
				QscReset();
			}
		break;

		case F_TAITO_A:
			snd_bank = 1;
			ZetOpen(0);
			ZetReset();
			taito_sound_bank();
			BurnYM2610Reset();
			ZetClose();
			TC0140SYTReset();
		break;

		case F_TAITO_B:
			TaitoZoomReset();
		break;

		case F_GNET:
			gnet_reset();
		break;

		case F_JDREDD:
			gn_ata.card_reg = 0;
			gn_ata_card_reset();
			jd_gun_mux = 0;
		break;

		case F_TW:
			gn_ata.card_reg = 0;
			gn_ata_card_reset();
			tw_irqctrl = 0;
			tw_latch = 0;
			memset(tw_config, 0, sizeof(tw_config));
			tw_config_num = 0;
			tw_config_unk = 0;
		break;

		case F_ACCLAIM:
			RaxReset();
		break;

		case F_RAIZING:
			SekOpen(0);
			SekReset();
			SekClose();
			BurnYMF271Reset();
		break;

		case F_ATLUS:
			SekOpen(0);
			SekReset();
			SekClose();
			YMZ280BReset();
		break;

		case F_CBAJ:
			ZetOpen(0);
			ZetReset();
			ZetClose();
			YMZ280BReset();
		break;
	}

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvBiosROM		= Next; Next += 0x080000;
	DrvDummyPage	= Next; Next += 0x001000;

	DrvPalette		= (UINT32*)Next; Next += 96 * sizeof(UINT32);
	DrvSpuBuf		= (INT16*)Next; Next += 2048 * 2 * sizeof(INT16);

	DrvEEPROM		= Next; Next += 0x000800;
	DrvFRAM			= Next; Next += 0x000200;
	DrvSRAM			= Next; Next += 0x008000;

	AllRam			= Next;

	DrvSndRAM		= Next; Next += 0x080000;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 ZnLoadRoms(const ZnRomLoad *load)
{
	// region sizes
	for (INT32 i = 0; load[i].nRom >= 0; i++) {
		if (load[i].nMode != Z_SIZE) continue;
		const INT32 r = load[i].nRegion;
		ZnRegionLen[r] = load[i].nSize;
		ZnRegion[r] = (UINT8*)BurnMalloc(load[i].nSize);
		if (ZnRegion[r] == NULL) return 1;
		memset(ZnRegion[r], load[i].nRom, load[i].nSize);
	}

	const INT32 m68k_audio = (board->nFamily == F_RAIZING || board->nFamily == F_ATLUS);

	for (INT32 i = 0; load[i].nRom >= 0; i++) {
		const ZnRomLoad *l = &load[i];
		if (l->nMode == Z_SIZE) continue;

		UINT8 *base = ZnRegion[l->nRegion];
		if (base == NULL) return 1;

		{
			struct BurnRomInfo ri;
			UINT32 len = l->nSize;
			if (l->nMode == Z_LOAD || l->nMode == Z_LOAD16_BYTE || l->nMode == Z_LOAD16_WORD_SWAP) {
				memset(&ri, 0, sizeof(ri));
				BurnDrvGetRomInfo(&ri, l->nRom);
				len = ri.nLen;
			}
			const UINT32 end = (l->nMode == Z_LOAD16_BYTE) ? ((l->nOffset & ~1) + len * 2) : (l->nOffset + len);
			if (end > ZnRegionLen[l->nRegion]) return 1;	// (a mistake in the load table)
		}

		switch (l->nMode) {
			case Z_LOAD:
				if (BurnLoadRom(base + l->nOffset, l->nRom, 1)) return 1;
			break;

			case Z_LOAD16_BYTE: {
				UINT32 off = l->nOffset;
				if (m68k_audio && l->nRegion == ZR_AUDIO) off ^= 1;	// 68000 code is kept as little endian words
				if (BurnLoadRom(base + off, l->nRom, 2)) return 1;
			}
			break;

			case Z_LOAD16_WORD_SWAP:
				if (BurnLoadRomExt(base + l->nOffset, l->nRom, 1, LD_BYTESWAP)) return 1;
			break;

			case Z_RELOAD: {
				// the same rom again: copy it from where the last entry put it
				for (INT32 k = i - 1; k >= 0; k--) {
					if (load[k].nRom == l->nRom && load[k].nMode != Z_SIZE && load[k].nMode != Z_FILL && load[k].nRegion == l->nRegion) {
						memcpy(base + l->nOffset, base + load[k].nOffset, l->nSize);
						break;
					}
				}
			}
			break;

			case Z_FILL:
				memset(base + l->nOffset, l->nRom, l->nSize);
			break;
		}
	}

	if (board->nFamily == F_GNET) {
		// G-NET: BIOS, both CAT702 keys, the sub-BIOS flash and the BIOS flasher EPROMs are all on the board
		struct BurnRomInfo ri;
		INT32 nkeys = 0, got_bios = 0, got_firm = 0, neprom = 0;
		INT32 eprom_rom[4] = { -1, -1, -1, -1 };
		const INT32 eprom_sel = (DrvDips[1] >> 4) & 3;
		UINT8 key[2][8];
		memset(key, 0xff, sizeof(key));

		for (INT32 i = 0x80; i < 0x90; i++) {
			memset(&ri, 0, sizeof(ri));
			if (BurnDrvGetRomInfo(&ri, i)) break;
			if (ri.nLen == 0) break;

			if (ri.nLen == 8) {
				if (nkeys < 2 && BurnLoadRom(key[nkeys], i, 1)) return 1;
				nkeys++;
			} else if (ri.nLen == 0x80000) {
				if (BurnLoadRom(DrvBiosROM, i, 1)) return 1;
				got_bios = 1;
			} else if (ri.nLen == 0x200000) {
				if (BurnLoadRom(GnFlashMem, i, 1)) return 1;
				got_firm = 1;
			} else if (ri.nLen == 0x100000) {
				if (neprom < 4) eprom_rom[neprom] = i;
				neprom++;
			}
		}

		// the chosen BIOS flasher (or the first one, when it's missing)
		if (eprom_rom[eprom_sel] < 0 || BurnLoadRom(GnEprom, eprom_rom[eprom_sel], 1)) {
			if (eprom_rom[0] >= 0) BurnLoadRom(GnEprom, eprom_rom[0], 1);
		}

		if (!got_bios || !got_firm || nkeys < 2) return 1;

		cat702_init(&cat702[0], key[0]);
		cat702_init(&cat702[1], key[1]);

		return 0;
	}

	// the BIOS and the first CAT702 key come from the board roms
	{
		struct BurnRomInfo ri;
		INT32 bios_alt = DrvDips[1] & 1;
		INT32 nbios = 0, got_bios = 0, got_key = 0;
		UINT8 key[8];
		memset(key, 0xff, 8);

		for (INT32 i = 0x80; i < 0x90; i++) {
			memset(&ri, 0, sizeof(ri));
			if (BurnDrvGetRomInfo(&ri, i)) break;
			if (ri.nLen == 0) break;

			if (ri.nLen == 8) {
				if (BurnLoadRom(key, i, 1)) return 1;
				got_key = 1;
			} else if (ri.nLen == 0x80000) {
				if (nbios == bios_alt || (!got_bios && nbios == 0)) {
					if (BurnLoadRom(DrvBiosROM, i, 1) == 0) got_bios = 1;
					else if (nbios == 0) return 1;
				}
				nbios++;
			}
		}

		if (!got_bios || !got_key) return 1;

		cat702_init(&cat702[0], key);
		cat702_init(&cat702[1], ZnRegion[ZR_CAT702] ? ZnRegion[ZR_CAT702] : key);
	}

	return 0;
}

// Street Fighter EX lights its models at 30Hz: on the other frames the faces
// are only moved and relinked, keeping the colour of their last lighting pass.
// A face that comes into view on such a frame still has the template colour
// 0x808080 (full bright), and drawn like that it shows as white pixels along
// the edges of the intro's models (the PCB doesn't show them). Give it the
// colour of the last lit face drawn before it, which is a neighbour.
static UINT32 sfex_last_lit;

static void sfex_gpu_packet(UINT32 *ram32, UINT32 addr, INT32 /*size*/)
{
	const UINT32 a = (addr - 4) & 0x3fffff;
	if (a < 0x1b000 || a >= 0x22000) return;

	const UINT32 c = ram32[addr >> 2];
	if ((c >> 24) != 0x2c) return;

	if (c == 0x2c808080) {
		if (sfex_last_lit) ram32[addr >> 2] = sfex_last_lit;
	} else {
		sfex_last_lit = c;
	}
}

static INT32 ZnInit(const ZnRomLoad *load, INT32 type)
{
	board_type = type;
	board = &zn_boards[type];

	memset(ZnRegion, 0, sizeof(ZnRegion));
	memset(ZnRegionLen, 0, sizeof(ZnRegionLen));

	BurnAllocMemIndex();

	GnFlashMem = NULL;
	GnEprom = NULL;
	if (board->nFamily == F_GNET) {
		GnFlashMem = (UINT8*)BurnMalloc(0x200000 + 0x80000 + 0x600000);
		GnEprom = (UINT8*)BurnMalloc(0x100000);
		if (GnFlashMem == NULL || GnEprom == NULL) return 1;
		memset(GnFlashMem, 0xff, 0x200000 + 0x80000 + 0x600000);
		memset(GnEprom, 0xff, 0x100000);
		gn_flash_init(&gn_flash[FL_FIRM],     GnFlashMem,            0x200000, 0xb0, 0xd0);	// TE28F160 (Sharp id)
		gn_flash_init(&gn_flash[FL_ZOOMPROG], GnFlashMem + 0x200000, 0x080000, 0x89, 0x4471);	// E28F400B
		for (INT32 i = 0; i < 3; i++) {
			gn_flash_init(&gn_flash[FL_WAVE0 + i], GnFlashMem + 0x280000 + i * 0x200000, 0x200000, 0xb0, 0xd0);
		}
	}

	if (ZnLoadRoms(load)) return 1;

	memset(DrvDummyPage, 0xff, 0x1000);
	memset(DrvEEPROM, 0xff, 0x800);
	memset(DrvFRAM, 0xff, 0x200);
	memset(DrvSRAM, 0xff, 0x8000);
	if (ZnRegion[ZR_EEPROM]) memcpy(DrvEEPROM, ZnRegion[ZR_EEPROM], 0x800);

	psx_cpu_hz = board->bZn2 ? 25000000 : 16934400;
	if (board->nFamily == F_VISCO) psx_cpu_hz = 25000000;

	PsxInit((board->nFamily == F_TW) ? 0x800000 : 0x400000, DrvBiosROM, 0x80000, psx_cpu_hz, PSX_GPU_TYPE2, board->nVramLines);
	PsxSetReadHandlers(zn_read8, zn_read16, zn_read32);
	PsxSetWriteHandlers(zn_write8, zn_write16, zn_write32);
	PsxSpuInit(33868800);
	PsxSetSio0Handlers(zn_sio_xfer, NULL);
	PsxSetSio0Raw(1);

	sfex_last_lit = 0;
	if (strncmp(BurnDrvGetTextA(DRV_NAME), "sfex", 4) == 0 && strncmp(BurnDrvGetTextA(DRV_NAME), "sfex2", 5) != 0) {
		PsxSetGpuDmaPacketHook(sfex_gpu_packet);
	}

	snd_cpu_hz = 0;

	switch (board->nFamily) {
		case F_CAPCOM:
			if (!board->bNoSound) {
				snd_cpu_hz = 8000000;
				ZetInit(0);
				ZetOpen(0);
				ZetMapMemory(ZnRegion[ZR_AUDIO], 0x0000, 0x7fff, MAP_ROM);
				ZetMapMemory(DrvSndRAM, 0xf000, 0xffff, MAP_RAM);
				ZetSetWriteHandler(capcom_z80_write);
				ZetSetReadHandler(capcom_z80_read);
				ZetSetInHandler(capcom_z80_in);
				capcom_sound_bank();
				ZetClose();

				CpsQSam = (INT8*)ZnRegion[ZR_QSOUND];
				nCpsQSamLen = ZnRegionLen[ZR_QSOUND];
				nCpsQSamMask = 0;
				QscInit(nBurnSoundRate);
			}
		break;

		case F_TAITO_A: {
			snd_cpu_hz = 4000000;
			ZetInit(0);
			ZetOpen(0);
			ZetMapMemory(ZnRegion[ZR_AUDIO], 0x0000, 0x3fff, MAP_ROM);
			ZetMapMemory(DrvSndRAM, 0xc000, 0xdfff, MAP_RAM);
			ZetSetWriteHandler(taito_z80_write);
			ZetSetReadHandler(taito_z80_read);
			snd_bank = 1;
			taito_sound_bank();
			ZetClose();

			TC0140SYTInit(0);

			static INT32 adpcm_len;
			adpcm_len = ZnRegionLen[ZR_ADPCMA];
			BurnYM2610Init(8000000, ZnRegion[ZR_ADPCMA], &adpcm_len, ZnRegion[ZR_ADPCMA], &adpcm_len, &taito_fm_irq, 0);
			BurnYM2610SetYM2610B(1);
			BurnTimerAttachZet(4000000);
			BurnYM2610SetRoute(BURN_SND_YM2610_YM2610_ROUTE_1, 1.00, BURN_SND_ROUTE_LEFT);
			BurnYM2610SetRoute(BURN_SND_YM2610_YM2610_ROUTE_2, 1.00, BURN_SND_ROUTE_RIGHT);
			BurnYM2610SetRoute(BURN_SND_YM2610_AY8910_ROUTE, 0.75, BURN_SND_ROUTE_BOTH);
		}
		break;

		case F_ACCLAIM:
			snd_cpu_hz = RAX_CPU_CLOCK;
			RaxInit(ZnRegion[ZR_RAX], ZnRegionLen[ZR_RAX]);
		break;

		case F_TAITO_B:
			snd_cpu_hz = TAITO_ZOOM_CPU_CLOCK;
			TaitoZoomInit(ZnRegion[ZR_MN10200], ZnRegionLen[ZR_MN10200], ZnRegion[ZR_ZSG2], ZnRegionLen[ZR_ZSG2]);
		break;

		case F_GNET:
			snd_cpu_hz = TAITO_ZOOM_CPU_CLOCK;
			TaitoZoomInit(GnFlashMem + 0x200000, 0x80000, GnFlashMem + 0x280000, 0x600000);
			gn_ata_open();
			if (gn_disk == NULL) {
				bprintf(PRINT_ERROR, _T("G-NET: no PC card image!\n"));
			}
		break;

		case F_JDREDD:
			gn_ata_hdd = 1;
			gn_ata_open();
			if (gn_disk == NULL) {
				bprintf(PRINT_ERROR, _T("Judge Dredd: no hard disk image!\n"));
			}
			PsxSetDeviceEventCallback(hdd_ata_event);
			BurnGunInit(2, true);
		break;

		case F_TW:
			gn_ata_hdd = 1;
			gn_ata_open();
			if (gn_disk == NULL) {
				bprintf(PRINT_ERROR, _T("COH-1000W: no hard disk image!\n"));
			}
			PsxSetDeviceEventCallback(hdd_ata_event);
			PsxSetDmaReadCallback(5, tw_dma5_read);
			PsxSetSpuDmaTime(24000);	// its sound streaming wants the SPU DMA to take a while
		break;

		case F_RAIZING:
			snd_cpu_hz = 12000000;
			SekInit(0, 0x68000);
			SekOpen(0);
			SekMapMemory(ZnRegion[ZR_AUDIO], 0x000000, 0x07ffff, MAP_ROM);
			SekMapMemory(DrvSndRAM, 0x080000, 0x0fffff, MAP_RAM);
			SekSetReadByteHandler(0, raizing_68k_read_byte);
			SekSetReadWordHandler(0, raizing_68k_read_word);
			SekSetWriteByteHandler(0, raizing_68k_write_byte);
			SekSetWriteWordHandler(0, raizing_68k_write_word);
			SekClose();

			BurnYMF271Init(16934400, ZnRegion[ZR_YMF], ZnRegionLen[ZR_YMF], NULL, sek_stream_sync, 0);
			BurnTimerAttachSek(12000000);
			BurnYMF271SetRoute(0, 1.00, BURN_SND_ROUTE_LEFT);
			BurnYMF271SetRoute(1, 1.00, BURN_SND_ROUTE_RIGHT);
			BurnYMF271SetRoute(2, 0.00, BURN_SND_ROUTE_LEFT);
			BurnYMF271SetRoute(3, 0.00, BURN_SND_ROUTE_RIGHT);
		break;

		case F_ATLUS:
			snd_cpu_hz = 10000000;
			SekInit(0, 0x68000);
			SekOpen(0);
			SekMapMemory(ZnRegion[ZR_AUDIO], 0x000000, 0x03ffff, MAP_ROM);
			SekMapMemory(DrvSndRAM, 0x700000, 0x70ffff, MAP_RAM);
			SekSetReadByteHandler(0, atlus_68k_read_byte);
			SekSetReadWordHandler(0, atlus_68k_read_word);
			SekSetWriteByteHandler(0, atlus_68k_write_byte);
			SekSetWriteWordHandler(0, atlus_68k_write_word);
			SekClose();

			YMZ280BInit(16934400, atlus_ymz_irq, ZnRegionLen[ZR_YMZ]);
			YMZ280BROM = ZnRegion[ZR_YMZ];
			YMZ280BSetRoute(BURN_SND_YMZ280B_YMZ280B_ROUTE_1, 0.35, BURN_SND_ROUTE_LEFT);
			YMZ280BSetRoute(BURN_SND_YMZ280B_YMZ280B_ROUTE_2, 0.35, BURN_SND_ROUTE_RIGHT);
		break;

		case F_CBAJ:
			snd_cpu_hz = 4000000;
			ZetInit(0);
			ZetOpen(0);
			ZetMapMemory(ZnRegion[ZR_AUDIO], 0x0000, 0x7fff, MAP_ROM);
			ZetMapMemory(DrvSndRAM, 0x8000, 0xffff, MAP_RAM);
			ZetSetInHandler(cbaj_z80_in);
			ZetSetOutHandler(cbaj_z80_out);
			ZetClose();

			YMZ280BInit(16934400, NULL, ZnRegionLen[ZR_YMZ]);
			YMZ280BROM = ZnRegion[ZR_YMZ];
			YMZ280BSetRoute(BURN_SND_YMZ280B_YMZ280B_ROUTE_1, 0.35, BURN_SND_ROUTE_LEFT);
			YMZ280BSetRoute(BURN_SND_YMZ280B_YMZ280B_ROUTE_2, 0.35, BURN_SND_ROUTE_RIGHT);
		break;
	}

	GenericTilesInit();

	BurnSetRefreshRate(59.94);

	DrvDoReset();

	return 0;
}

static INT32 ZnExit()
{
	GenericTilesExit();

	switch (board->nFamily) {
		case F_CAPCOM:
			if (!board->bNoSound) {
				ZetExit();
				QscExit();
				CpsQSam = NULL;
				nCpsQSamLen = 0;
			}
		break;

		case F_TAITO_A:
			ZetExit();
			BurnYM2610Exit();
			TC0140SYTExit();
		break;

		case F_TAITO_B:
			TaitoZoomExit();
		break;

		case F_GNET:
			TaitoZoomExit();
			gn_ata_close();
			BurnFree(GnFlashMem);
			BurnFree(GnEprom);
		break;

		case F_JDREDD:
			gn_ata_close();
			gn_ata_hdd = 0;
			BurnGunExit();
		break;

		case F_TW:
			gn_ata_close();
			gn_ata_hdd = 0;
		break;

		case F_ACCLAIM:
			RaxExit();
		break;

		case F_RAIZING:
			SekExit();
			BurnYMF271Exit();
		break;

		case F_ATLUS:
			SekExit();
			YMZ280BExit();
		break;

		case F_CBAJ:
			ZetExit();
			YMZ280BExit();
		break;
	}

	PsxExit();

	for (INT32 i = 0; i < ZR_MAX; i++) {
		BurnFree(ZnRegion[i]);
		ZnRegionLen[i] = 0;
	}

	if (zn_handles) {
		BurnTrackballExit();
		BurnWheelFeedbackExit();
	}
	zn_handles = 0;

	zn_rc_controller = 0;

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

static INT32 ZnDraw()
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
		if (board->nFamily == F_JDREDD) BurnGunResolutionChanged();
		return 1;
	}

	PsxGpuDrawDirect(pBurnDraw, nBurnPitch, nBurnBpp, nScreenWidth, nScreenHeight, DrvPalette);

	if (board->nFamily == F_JDREDD) BurnGunDrawTargets();

	return 0;
}

static void spu_mix(double gain)
{
	// SPU at our default level is MAME's 0.75 route; the ZN's is 0.35
	const INT32 g = (INT32)(gain / 0.75 * 65536.0);
	for (INT32 i = 0; i < nBurnSoundLen * 2; i++) {
		INT32 s = pBurnSoundOut[i] + ((DrvSpuBuf[i] * g) >> 16);
		pBurnSoundOut[i] = BURN_SND_CLIP(s);
	}
}

// Mawasunda!!: the weight is only felt while the handle turns, the faster the more
static void handle_feedback()
{
	for (INT32 i = 0; i < 2; i++) {
		INT32 speed = zn_handle_speed[i] * 7 / 8;	// (a mouse doesn't move every frame)
		if (zn_handle_moved[i] > speed) speed = zn_handle_moved[i];
		if (speed > 0x30) speed = 0x30;
		zn_handle_speed[i] = speed;
		zn_handle_moved[i] = 0;

		// 2: let go, 5: the menus, 12: most games, 20: heavy
		INT32 weight = zn_handle_weight[i] - 2;
		if (weight < 0) weight = 0;
		if (weight > 18) weight = 18;

		const INT32 level = weight * speed * 0xffff / (18 * 0x30);
		BurnWheelForce(i, level / 2);
		BurnWheelVibration(i, level / 2);
	}

	BurnWheelFeedbackUpdate();
}

static INT32 ZnFrame()
{
	if (DrvReset || (board->nFamily == F_GNET && ++gnet_watchdog > 300)) {
		DrvDoReset();
	}

	sfex_last_lit = 0;	// a neighbour from this frame's lists only

	// inputs (active low)
	for (INT32 p = 0; p < 8; p++) {
		UINT8 v = 0xff;
		for (INT32 b = 0; b < 8; b++) if (ZnJoy[p][b]) v &= ~(1 << b);
		ZnPort[p] = v;
	}

	if (zn_handles) {
		BurnTrackballConfig(0, AXIS_NORMAL, AXIS_NORMAL);
		BurnTrackballFrame(0, ZnAnalog[0] * 8, ZnAnalog[1] * 8, 0x02, 0x7f);
		BurnTrackballUDLR(0, ZnHandleJoy[2], ZnHandleJoy[3], ZnHandleJoy[0], ZnHandleJoy[1], 0x30);
		BurnTrackballUpdate(0);
	}

	memset(ZnAnalogPort, 0xff, sizeof(ZnAnalogPort));
	if (zn_rc_controller) {
		ZnAnalogPort[0] = ProcessAnalog(ZnAnalog[0], 0, INPUT_DEADZONE, 0x00, 0xff);	// wheel: 0x00 left .. 0xff right
		ZnAnalogPort[1] = ProcessAnalog(ZnAnalog[1], 1, INPUT_DEADZONE, 0x00, 0xff);	// trigger: 0x00 brake .. 0xff accelerate
	}

	if (board->nFamily == F_JDREDD) {
		if (ZnReload[0]) ZnPort[2] &= ~0x40;	// (with the trigger)
		if (ZnReload[1]) ZnPort[2] &= ~0x80;
		BurnGunMakeInputs(0, ZnGun[0], ZnGun[1]);
		BurnGunMakeInputs(1, ZnGun[2], ZnGun[3]);
	}

	PsxNewFrame();

	const double fps = 59.94;
	const INT32 nInterleave = 263;
	const INT32 vblank_line = 224;
	psx_cycles_frame = (INT32)(psx_cpu_hz / fps);
	snd_cycles_frame = (INT32)(snd_cpu_hz / fps);
	INT32 nCyclesDone = 0;
	INT32 nSoundBufferPos = 0;

	PsxSetFrameTiming(psx_cycles_frame, nInterleave);

	const INT32 fam = board->nFamily;
	const INT32 snd = snd_cpu_present();

	if (snd) {
		if (fam == F_CAPCOM || fam == F_TAITO_A || fam == F_CBAJ) ZetNewFrame();
		else if (fam == F_TAITO_B || fam == F_GNET) {
			TaitoZoomNewFrame();
			TaitoZoomSetDspHle(!(DrvDips[1] & 0x80));
		}
		else if (fam == F_ACCLAIM) RaxNewFrame();
		else SekNewFrame();
	}
	if (fam == F_CAPCOM && snd) {
		nCpsZ80Cycles = snd_cycles_frame;
		QscNewFrame();
	}

	for (INT32 i = 0; i < nInterleave; i++)
	{
		if (i == vblank_line) {
			if (pBurnDraw) ZnDraw();
			if (fam == F_JDREDD) jd_vblank();
			PsxVblank();
		}

		nCyclesDone += PsxRun(((i + 1) * psx_cycles_frame / nInterleave) - nCyclesDone);

		if (snd) {
			const INT32 target = (i + 1) * snd_cycles_frame / nInterleave;

			switch (fam) {
				case F_CAPCOM:
					ZetOpen(0);
					if (target > ZetTotalCycles()) ZetRun(target - ZetTotalCycles());
					// QSound Z80: 250Hz timer interrupt
					capcom_irq_acc += 250 * 100;
					if (capcom_irq_acc >= 5994 * nInterleave) {
						capcom_irq_acc -= 5994 * nInterleave;
						ZetSetIRQLine(0, CPU_IRQSTATUS_HOLD);
					}
					ZetClose();
				break;

				case F_TAITO_A:
					ZetOpen(0);
					BurnTimerUpdate(target);
					ZetClose();
				break;

				case F_CBAJ:
					ZetOpen(0);
					if (target > ZetTotalCycles()) ZetRun(target - ZetTotalCycles());
					ZetClose();
				break;

				case F_TAITO_B:
				case F_GNET:
					TaitoZoomRun(target);
				break;

				case F_ACCLAIM:
					RaxRun(target);
				break;

				case F_RAIZING:
					SekOpen(0);
					BurnTimerUpdate(target);
					SekClose();
				break;

				case F_ATLUS:
					SekOpen(0);
					if (target > SekTotalCycles()) SekRun(target - SekTotalCycles());
					SekClose();
				break;
			}

		}

		// YMZ280B output in slices (its IRQ comes from the rendering)
		if ((fam == F_ATLUS || fam == F_CBAJ) && pBurnSoundOut) {
			INT32 nSegmentLength = nBurnSoundLen / nInterleave;
			INT16 *pSoundBuf = pBurnSoundOut + (nSoundBufferPos << 1);
			if (fam == F_ATLUS) SekOpen(0);
			YMZ280BRender(pSoundBuf, nSegmentLength);
			if (fam == F_ATLUS) SekClose();
			nSoundBufferPos += nSegmentLength;
		}
	}

	if (fam == F_TAITO_A) {
		ZetOpen(0);
		BurnTimerEndFrame(snd_cycles_frame);
		ZetClose();
	}
	if (fam == F_RAIZING) {
		SekOpen(0);
		BurnTimerEndFrame(snd_cycles_frame);
		SekClose();
	}

	if (zn_handles) handle_feedback();

	PsxSpuUpdate(DrvSpuBuf, nBurnSoundLen);

	if (pBurnSoundOut) {
		double spu_gain = 0.35;

		switch (fam) {
			case F_CAPCOM:
				if (snd) {
					ZetOpen(0);
					QscUpdate(nBurnSoundLen);
					ZetClose();
				} else {
					BurnSoundClear();	// (no QSound: SPU only, at our usual level)
					spu_gain = 0.75;
				}
			break;

			case F_TAITO_A:
				ZetOpen(0);
				BurnYM2610Update(pBurnSoundOut, nBurnSoundLen);
				ZetClose();
			break;

			case F_RAIZING:
				SekOpen(0);
				BurnYMF271Update(nBurnSoundLen);
				SekClose();
			break;

			case F_ATLUS:
			case F_CBAJ: {
				INT32 nSegmentLength = nBurnSoundLen - nSoundBufferPos;
				if (nSegmentLength > 0) {
					if (fam == F_ATLUS) SekOpen(0);
					YMZ280BRender(pBurnSoundOut + (nSoundBufferPos << 1), nSegmentLength);
					if (fam == F_ATLUS) SekClose();
				}
				if (fam == F_ATLUS) spu_gain = 0.175;
			}
			break;

			case F_TAITO_B:
			case F_GNET:
				BurnSoundClear();
				TaitoZoomUpdate(pBurnSoundOut, nBurnSoundLen, 0.5);
				spu_gain = 0.7;
			break;

			case F_ACCLAIM:
				BurnSoundClear();
				RaxUpdate(pBurnSoundOut, nBurnSoundLen);
			break;

			default:
				// SPU only: at our usual level
				BurnSoundClear();
				spu_gain = 0.75;
			break;
		}

		spu_mix(spu_gain);
	}

	return 0;
}

static INT32 ZnScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029702;
	}

	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");
	}

	if (nAction & ACB_NVRAM) {
		ScanVar(DrvEEPROM, 0x800, "AT28C16");
		if (board->nFamily == F_TAITO_B) ScanVar(DrvFRAM, 0x200, "FM1208S");
		if (board->nFamily == F_ACCLAIM) ScanVar(DrvSRAM, 0x8000, "Battery RAM");
		if (board->nFamily == F_GNET) gnet_scan(ACB_NVRAM);
	}

	if (nAction & ACB_DRIVER_DATA) {
		PsxScan(nAction);

		switch (board->nFamily) {
			case F_CAPCOM:
				if (!board->bNoSound) {
					ZetScan(nAction);
					QscScan(nAction, 0);
				}
			break;

			case F_TAITO_A:
				ZetScan(nAction);
				BurnYM2610Scan(nAction, pnMin);
				TC0140SYTScan(nAction);
			break;

			case F_TAITO_B:
				TaitoZoomScan(nAction, pnMin);
			break;

			case F_GNET:
				TaitoZoomScan(nAction, pnMin);
				gnet_scan(ACB_DRIVER_DATA);
			break;

			case F_JDREDD:
				SCAN_VAR(gn_ata);
				SCAN_VAR(jd_gun_mux);
				BurnGunScan();
			break;

			case F_TW:
				SCAN_VAR(gn_ata);
				SCAN_VAR(tw_irqctrl);
				SCAN_VAR(tw_latch);
				SCAN_VAR(tw_config);
				SCAN_VAR(tw_config_num);
				SCAN_VAR(tw_config_unk);
			break;

			case F_ACCLAIM:
				RaxScan(nAction, pnMin);
			break;

			case F_RAIZING:
				SekScan(nAction);
				BurnYMF271Scan(nAction, pnMin);
			break;

			case F_ATLUS:
				SekScan(nAction);
				YMZ280BScan(nAction, pnMin);
			break;

			case F_CBAJ:
				ZetScan(nAction);
				YMZ280BScan(nAction, pnMin);
			break;
		}

		SCAN_VAR(cat702[0].select); SCAN_VAR(cat702[0].clock); SCAN_VAR(cat702[0].datain);
		SCAN_VAR(cat702[0].state); SCAN_VAR(cat702[0].bit); SCAN_VAR(cat702[0].dataout);
		SCAN_VAR(cat702[1].select); SCAN_VAR(cat702[1].clock); SCAN_VAR(cat702[1].datain);
		SCAN_VAR(cat702[1].state); SCAN_VAR(cat702[1].bit); SCAN_VAR(cat702[1].dataout);
		SCAN_VAR(znmcu);
		SCAN_VAR(znsecsel);
		if (zn_handles) {
			BurnTrackballScan();
			SCAN_VAR(zn_handle_last);
			SCAN_VAR(zn_handle_frac);
			SCAN_VAR(zn_handle_moved);
			SCAN_VAR(zn_handle_speed);
			SCAN_VAR(zn_handle_weight);
			BurnWheelFeedbackScan(nAction);
		}
		SCAN_VAR(coin_reg);
		SCAN_VAR(zn2_spu_hack);
		SCAN_VAR(rom_bank);
		SCAN_VAR(snd_bank);
		SCAN_VAR(soundlatch);
		SCAN_VAR(soundlatch16);
		SCAN_VAR(soundlatch_pending);
		SCAN_VAR(atlus_ymz_irq_state);
		SCAN_VAR(capcom_irq_acc);
		SCAN_VAR(acclaim_bank);
		if (board->nFamily == F_CBAJ) SCAN_VAR(fifo);
	}

	if (nAction & ACB_WRITE) {
		bank_update();
		if (board->nFamily == F_CAPCOM && !board->bNoSound) {
			ZetOpen(0);
			capcom_sound_bank();
			ZetClose();
		}
		if (board->nFamily == F_TAITO_A) {
			ZetOpen(0);
			taito_sound_bank();
			ZetClose();
		}
	}

	return 0;
}

static struct BurnRomInfo emptyRomDesc[] = {
	{ "", 0, 0, 0 },
};

// Capcom ZN-1

static struct BurnRomInfo coh1000cRomDesc[] = {
	{ "m534002c-13.ic353",       0x080000, 0x50033af6, BRF_BIOS | BRF_ESS }, // 0x80 BIOS
	{ "msm27c402zb.ic353",       0x080000, 0xf20f7fe5, BRF_BIOS | BRF_OPT }, // 0x81 BIOS (alternative)
	{ "cp01.ic652",              0x000008, 0xbb7ba033, BRF_BIOS | BRF_ESS }, // 0x82 CAT702 key
};

STD_ROM_PICK(coh1000c)
STD_ROM_FN(coh1000c)

struct BurnDriver BurnDrvCoh1000c = {
	"coh1000c", NULL, NULL, NULL, "1995",
	"Capcom ZN-1\0", "BIOS only", "Capcom", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh1000cRomInfo, coh1000cRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};


// Capcom ZN-2

static struct BurnRomInfo coh3002cRomDesc[] = {
	{ "m534002c-59.ic353",       0x080000, 0xe860ea8b, BRF_BIOS | BRF_ESS }, // 0x80 BIOS
	{ "cp10.ic652",              0x000008, 0x7808fcef, BRF_BIOS | BRF_ESS }, // 0x81 CAT702 key
};

STD_ROM_PICK(coh3002c)
STD_ROM_FN(coh3002c)

struct BurnDriver BurnDrvCoh3002c = {
	"coh3002c", NULL, NULL, NULL, "1997",
	"Capcom ZN-2\0", "BIOS only", "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh3002cRomInfo, coh3002cRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};


// Tecmo TPS System

static struct BurnRomInfo coh1002mRomDesc[] = {
	{ "m534002c-61.ic353",       0x080000, 0x69ffbcb4, BRF_BIOS | BRF_ESS }, // 0x80 BIOS
	{ "mg01.ic652",              0x000008, 0x50dc8322, BRF_BIOS | BRF_ESS }, // 0x81 CAT702 key
};

STD_ROM_PICK(coh1002m)
STD_ROM_FN(coh1002m)

struct BurnDriver BurnDrvCoh1002m = {
	"coh1002m", NULL, NULL, NULL, "1997",
	"Tecmo TPS System\0", "BIOS only", "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh1002mRomInfo, coh1002mRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};


// Video System ZN-1

static struct BurnRomInfo coh1002vRomDesc[] = {
	{ "coh-1002v.ic353",         0x080000, 0x5ff165f3, BRF_BIOS | BRF_ESS }, // 0x80 BIOS
	{ "kn01.ic652",              0x000008, 0x1ce271df, BRF_BIOS | BRF_ESS }, // 0x81 CAT702 key
};

STD_ROM_PICK(coh1002v)
STD_ROM_FN(coh1002v)

struct BurnDriver BurnDrvCoh1002v = {
	"coh1002v", NULL, NULL, NULL, "1996",
	"Video System ZN-1\0", "BIOS only", "Video System Co.", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh1002vRomInfo, coh1002vRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};


// Taito FX-1

static struct BurnRomInfo coh1000tRomDesc[] = {
	{ "m534002c-14.ic353",       0x080000, 0xe3f23b6e, BRF_BIOS | BRF_ESS }, // 0x80 BIOS
	{ "tt01.ic652",              0x000008, 0xdaac13e7, BRF_BIOS | BRF_ESS }, // 0x81 CAT702 key
};

STD_ROM_PICK(coh1000t)
STD_ROM_FN(coh1000t)

struct BurnDriver BurnDrvCoh1000t = {
	"coh1000t", NULL, NULL, NULL, "1995",
	"Taito FX-1\0", "BIOS only", "Taito", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh1000tRomInfo, coh1000tRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};


// Eighting / Raizing ZN-1

static struct BurnRomInfo coh1002eRomDesc[] = {
	{ "m27c402cz-54.ic353",      0x080000, 0x910f3a8b, BRF_BIOS | BRF_ESS }, // 0x80 BIOS
	{ "et01.ic652",              0x000008, 0xa7dd922e, BRF_BIOS | BRF_ESS }, // 0x81 CAT702 key
};

STD_ROM_PICK(coh1002e)
STD_ROM_FN(coh1002e)

struct BurnDriver BurnDrvCoh1002e = {
	"coh1002e", NULL, NULL, NULL, "1996",
	"Eighting / Raizing ZN-1\0", "BIOS only", "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh1002eRomInfo, coh1002eRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};


// Acclaim ZN-1

static struct BurnRomInfo coh1000aRomDesc[] = {
	{ "m534002c-15.ic353",       0x080000, 0x8d8d0764, BRF_BIOS | BRF_ESS }, // 0x80 BIOS
	{ "ac01.ic652",              0x000008, 0xc425eaf5, BRF_BIOS | BRF_ESS }, // 0x81 CAT702 key
};

STD_ROM_PICK(coh1000a)
STD_ROM_FN(coh1000a)

struct BurnDriver BurnDrvCoh1000a = {
	"coh1000a", NULL, NULL, NULL, "1995",
	"Acclaim ZN-1\0", "BIOS only", "Acclaim", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh1000aRomInfo, coh1000aRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};


// Atlus ZN-1

static struct BurnRomInfo coh1001lRomDesc[] = {
	{ "m534002c-17.ic353",       0x080000, 0x6721146b, BRF_BIOS | BRF_ESS }, // 0x80 BIOS
	{ "at01.ic652",              0x000008, 0x181668b3, BRF_BIOS | BRF_ESS }, // 0x81 CAT702 key
};

STD_ROM_PICK(coh1001l)
STD_ROM_FN(coh1001l)

struct BurnDriver BurnDrvCoh1001l = {
	"coh1001l", NULL, NULL, NULL, "1995",
	"Atlus ZN-1\0", "BIOS only", "Atlus", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh1001lRomInfo, coh1001lRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};


// Battle Arena Toshinden 2 (Europe 951124)

static struct BurnRomInfo ts2RomDesc[] = {
	{ "ts2e_04.2h",                      0x0080000, 0x7a3b535f, BRF_PRG | BRF_ESS }, //  0
	{ "ts2-05m.3h",                      0x0400000, 0x7f4228e2, BRF_PRG | BRF_ESS }, //  1
	{ "ts2-06m.4h",                      0x0200000, 0x67be6797, BRF_PRG | BRF_ESS }, //  2
	{ "ts2-07m.5h",                      0x0200000, 0xdb73e2b8, BRF_PRG | BRF_ESS }, //  3
	{ "ts2-08m.2k",                      0x0200000, 0x01a48431, BRF_PRG | BRF_ESS }, //  4
	{ "ts2-09m.3k",                      0x0200000, 0x83f408de, BRF_PRG | BRF_ESS }, //  5
	{ "ts2-10m.4k",                      0x0200000, 0xad90679a, BRF_PRG | BRF_ESS }, //  6
	{ "ts2_02.2e",                       0x0020000, 0x2f45c461, BRF_PRG | BRF_ESS }, //  7
	{ "ts2-01m.3b",                      0x0400000, 0xd7a505e0, BRF_SND }, //  8
	{ "cp02",                            0x0000008, 0x40b0b697, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(ts2, ts2, coh1000c)
STD_ROM_FN(ts2)

static const ZnRomLoad ts2Load[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0600000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    6, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{ 0xff, ZR_AUDIO,  Z_FILL,             0x0020000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ts2Init()
{
	return ZnInit(ts2Load, ZN_CAPCOM_1M);
}

struct BurnDriver BurnDrvTs2 = {
	"ts2", NULL, "coh1000c", NULL, "1995",
	"Battle Arena Toshinden 2 (Europe 951124)\0", NULL, "Capcom / Takara", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ts2RomInfo, ts2RomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	ts2Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Battle Arena Toshinden 2 (USA 951124)

static struct BurnRomInfo ts2uRomDesc[] = {
	{ "ts2u_04.2h",                      0x0080000, 0xddb52e7c, BRF_PRG | BRF_ESS }, //  0
	{ "ts2-05m.3h",                      0x0400000, 0x7f4228e2, BRF_PRG | BRF_ESS }, //  1
	{ "ts2-06m.4h",                      0x0200000, 0x67be6797, BRF_PRG | BRF_ESS }, //  2
	{ "ts2-07m.5h",                      0x0200000, 0xdb73e2b8, BRF_PRG | BRF_ESS }, //  3
	{ "ts2-08m.2k",                      0x0200000, 0x01a48431, BRF_PRG | BRF_ESS }, //  4
	{ "ts2-09m.3k",                      0x0200000, 0x83f408de, BRF_PRG | BRF_ESS }, //  5
	{ "ts2-10m.4k",                      0x0200000, 0xad90679a, BRF_PRG | BRF_ESS }, //  6
	{ "ts2_02.2e",                       0x0020000, 0x2f45c461, BRF_PRG | BRF_ESS }, //  7
	{ "ts2-01m.3b",                      0x0400000, 0xd7a505e0, BRF_SND }, //  8
	{ "cp02",                            0x0000008, 0x40b0b697, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(ts2u, ts2u, coh1000c)
STD_ROM_FN(ts2u)

static const ZnRomLoad ts2uLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0600000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    6, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{ 0xff, ZR_AUDIO,  Z_FILL,             0x0020000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ts2uInit()
{
	return ZnInit(ts2uLoad, ZN_CAPCOM_1M);
}

struct BurnDriver BurnDrvTs2u = {
	"ts2u", "ts2", "coh1000c", NULL, "1995",
	"Battle Arena Toshinden 2 (USA 951124)\0", NULL, "Capcom / Takara", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ts2uRomInfo, ts2uRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	ts2uInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Battle Arena Toshinden 2 (USA 951124, 32Mb mask ROMs)

static struct BurnRomInfo ts2uaRomDesc[] = {
	{ "ts2u_04.2h",                      0x0080000, 0xddb52e7c, BRF_PRG | BRF_ESS }, //  0
	{ "ts2-05m.3h",                      0x0400000, 0x7f4228e2, BRF_PRG | BRF_ESS }, //  1
	{ "ts2-06m",                         0x0400000, 0xcd7e0a27, BRF_PRG | BRF_ESS }, //  2
	{ "ts2-08m",                         0x0400000, 0xb1f7f115, BRF_PRG | BRF_ESS }, //  3
	{ "ts2-10m.4k",                      0x0200000, 0xad90679a, BRF_PRG | BRF_ESS }, //  4
	{ "ts2_02.2e",                       0x0020000, 0x2f45c461, BRF_PRG | BRF_ESS }, //  5
	{ "ts2-01m.3b",                      0x0400000, 0xd7a505e0, BRF_SND }, //  6
	{ "cp02",                            0x0000008, 0x40b0b697, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(ts2ua, ts2ua, coh1000c)
STD_ROM_FN(ts2ua)

static const ZnRomLoad ts2uaLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    5, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{ 0xff, ZR_AUDIO,  Z_FILL,             0x0020000, 0x0020000 },
	{    6, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ts2uaInit()
{
	return ZnInit(ts2uaLoad, ZN_CAPCOM_1M);
}

struct BurnDriver BurnDrvTs2ua = {
	"ts2ua", "ts2", "coh1000c", NULL, "1995",
	"Battle Arena Toshinden 2 (USA 951124, 32Mb mask ROMs)\0", NULL, "Capcom / Takara", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ts2uaRomInfo, ts2uaRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	ts2uaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Battle Arena Toshinden 2 (Japan 951124)

static struct BurnRomInfo ts2jRomDesc[] = {
	{ "ts2j_04.2h",                      0x0080000, 0x4aba8c5e, BRF_PRG | BRF_ESS }, //  0
	{ "ts2-05m.3h",                      0x0400000, 0x7f4228e2, BRF_PRG | BRF_ESS }, //  1
	{ "ts2-06m.4h",                      0x0200000, 0x67be6797, BRF_PRG | BRF_ESS }, //  2
	{ "ts2-07m.5h",                      0x0200000, 0xdb73e2b8, BRF_PRG | BRF_ESS }, //  3
	{ "ts2-08m.2k",                      0x0200000, 0x01a48431, BRF_PRG | BRF_ESS }, //  4
	{ "ts2-09m.3k",                      0x0200000, 0x83f408de, BRF_PRG | BRF_ESS }, //  5
	{ "ts2-10m.4k",                      0x0200000, 0xad90679a, BRF_PRG | BRF_ESS }, //  6
	{ "ts2_02.2e",                       0x0020000, 0x2f45c461, BRF_PRG | BRF_ESS }, //  7
	{ "ts2-01m.3b",                      0x0400000, 0xd7a505e0, BRF_SND }, //  8
	{ "cp02",                            0x0000008, 0x40b0b697, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(ts2j, ts2j, coh1000c)
STD_ROM_FN(ts2j)

static const ZnRomLoad ts2jLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0600000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    6, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{ 0xff, ZR_AUDIO,  Z_FILL,             0x0020000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ts2jInit()
{
	return ZnInit(ts2jLoad, ZN_CAPCOM_1M);
}

struct BurnDriver BurnDrvTs2j = {
	"ts2j", "ts2", "coh1000c", NULL, "1995",
	"Battle Arena Toshinden 2 (Japan 951124)\0", NULL, "Capcom / Takara", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ts2jRomInfo, ts2jRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	ts2jInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Battle Arena Toshinden 2 (Japan 951124, 32Mb mask ROMs)

static struct BurnRomInfo ts2jaRomDesc[] = {
	{ "ts2j_04.2h",                      0x0080000, 0x4aba8c5e, BRF_PRG | BRF_ESS }, //  0
	{ "ts2-05m.3h",                      0x0400000, 0x7f4228e2, BRF_PRG | BRF_ESS }, //  1
	{ "ts2-06m",                         0x0400000, 0xcd7e0a27, BRF_PRG | BRF_ESS }, //  2
	{ "ts2-08m",                         0x0400000, 0xb1f7f115, BRF_PRG | BRF_ESS }, //  3
	{ "ts2-10m.4k",                      0x0200000, 0xad90679a, BRF_PRG | BRF_ESS }, //  4
	{ "ts2_02.2e",                       0x0020000, 0x2f45c461, BRF_PRG | BRF_ESS }, //  5
	{ "ts2-01m.3b",                      0x0400000, 0xd7a505e0, BRF_SND }, //  6
	{ "cp02",                            0x0000008, 0x40b0b697, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(ts2ja, ts2ja, coh1000c)
STD_ROM_FN(ts2ja)

static const ZnRomLoad ts2jaLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    5, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{ 0xff, ZR_AUDIO,  Z_FILL,             0x0020000, 0x0020000 },
	{    6, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ts2jaInit()
{
	return ZnInit(ts2jaLoad, ZN_CAPCOM_1M);
}

struct BurnDriver BurnDrvTs2ja = {
	"ts2ja", "ts2", "coh1000c", NULL, "1995",
	"Battle Arena Toshinden 2 (Japan 951124, 32Mb mask ROMs)\0", NULL, "Capcom / Takara", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ts2jaRomInfo, ts2jaRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	ts2jaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Star Gladiator Episode I: Final Crusade (USA 960627)

static struct BurnRomInfo stargladRomDesc[] = {
	{ "ps1u_04.2h",                      0x0080000, 0x121fb234, BRF_PRG | BRF_ESS }, //  0
	{ "ps1-05m.3h",                      0x0400000, 0x8ad72c4f, BRF_PRG | BRF_ESS }, //  1
	{ "ps1-06m.4h",                      0x0400000, 0x95d8ed61, BRF_PRG | BRF_ESS }, //  2
	{ "ps1-07m.5h",                      0x0400000, 0xc06752db, BRF_PRG | BRF_ESS }, //  3
	{ "ps1-08m.2k",                      0x0400000, 0x381f9ded, BRF_PRG | BRF_ESS }, //  4
	{ "ps1-09m.3k",                      0x0400000, 0xbd894812, BRF_PRG | BRF_ESS }, //  5
	{ "ps1-10m.4k",                      0x0400000, 0xff80c18a, BRF_PRG | BRF_ESS }, //  6
	{ "ps1_02a.2e",                      0x0020000, 0xb854df92, BRF_PRG | BRF_ESS }, //  7
	{ "ps1_03a.3e",                      0x0020000, 0xa2562fbb, BRF_PRG | BRF_ESS }, //  8
	{ "ps1-01m.3b",                      0x0400000, 0x0bfb17aa, BRF_SND }, //  9
	{ "cp03",                            0x0000008, 0x27970400, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(starglad, starglad, coh1000c)
STD_ROM_FN(starglad)

static const ZnRomLoad stargladLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 stargladInit()
{
	return ZnInit(stargladLoad, ZN_CAPCOM_1M);
}

struct BurnDriver BurnDrvStarglad = {
	"starglad", NULL, "coh1000c", NULL, "1996",
	"Star Gladiator Episode I: Final Crusade (USA 960627)\0", NULL, "Capcom", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, stargladRomInfo, stargladRomName, NULL, NULL, NULL, NULL, Capcom4bInputInfo, Capcom4bBiosDIPInfo,
	stargladInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Star Gladiator Episode I: Final Crusade (Japan 960627)

static struct BurnRomInfo stargladjRomDesc[] = {
	{ "ps1j_04.2h",                      0x0080000, 0xf865006d, BRF_PRG | BRF_ESS }, //  0
	{ "ps1-05m.3h",                      0x0400000, 0x8ad72c4f, BRF_PRG | BRF_ESS }, //  1
	{ "ps1-06m.4h",                      0x0400000, 0x95d8ed61, BRF_PRG | BRF_ESS }, //  2
	{ "ps1-07m.5h",                      0x0400000, 0xc06752db, BRF_PRG | BRF_ESS }, //  3
	{ "ps1-08m.2k",                      0x0400000, 0x381f9ded, BRF_PRG | BRF_ESS }, //  4
	{ "ps1-09m.3k",                      0x0400000, 0xbd894812, BRF_PRG | BRF_ESS }, //  5
	{ "ps1-10m.4k",                      0x0400000, 0xff80c18a, BRF_PRG | BRF_ESS }, //  6
	{ "ps1_02a.2e",                      0x0020000, 0xb854df92, BRF_PRG | BRF_ESS }, //  7
	{ "ps1_03a.3e",                      0x0020000, 0xa2562fbb, BRF_PRG | BRF_ESS }, //  8
	{ "ps1-01m.3b",                      0x0400000, 0x0bfb17aa, BRF_SND }, //  9
	{ "cp03",                            0x0000008, 0x27970400, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(stargladj, stargladj, coh1000c)
STD_ROM_FN(stargladj)

static const ZnRomLoad stargladjLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 stargladjInit()
{
	return ZnInit(stargladjLoad, ZN_CAPCOM_1M);
}

struct BurnDriver BurnDrvStargladj = {
	"stargladj", "starglad", "coh1000c", NULL, "1996",
	"Star Gladiator Episode I: Final Crusade (Japan 960627)\0", NULL, "Capcom", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, stargladjRomInfo, stargladjRomName, NULL, NULL, NULL, NULL, Capcom4bInputInfo, Capcom4bBiosDIPInfo,
	stargladjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Gallop Racer (English Ver 10.17.K)

static struct BurnRomInfo glpracrRomDesc[] = {
	{ "gra_ep-eng.2h",                   0x0080000, 0xf3ab9c85, BRF_PRG | BRF_ESS }, //  0
	{ "gra-05m.3h",                      0x0400000, 0x78053700, BRF_PRG | BRF_ESS }, //  1
	{ "gra-06m.4h",                      0x0400000, 0xd73b392b, BRF_PRG | BRF_ESS }, //  2
	{ "gra-07m.5h",                      0x0400000, 0xacaefe3a, BRF_PRG | BRF_ESS }, //  3
	{ "cp05",                            0x0000008, 0xae930900, BRF_PRG | BRF_ESS }, //  4
};

STDROMPICKEXT(glpracr, glpracr, coh1000c)
STD_ROM_FN(glpracr)

static const ZnRomLoad glpracrLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0xff, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0xff, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 glpracrInit()
{
	return ZnInit(glpracrLoad, ZN_GLPRACR);
}

struct BurnDriver BurnDrvGlpracr = {
	"glpracr", NULL, "coh1000c", NULL, "1996",
	"Gallop Racer (English Ver 10.17.K)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 1, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, glpracrRomInfo, glpracrRomName, NULL, NULL, NULL, NULL, GlpracrInputInfo, GlpracrBiosDIPInfo,
	glpracrInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Gallop Racer (Japanese Ver 9.01.12)

static struct BurnRomInfo glpracrjRomDesc[] = {
	{ "gpaj_04.2h",                      0x0080000, 0x53bf551c, BRF_PRG | BRF_ESS }, //  0
	{ "gra-05m.3h",                      0x0400000, 0x78053700, BRF_PRG | BRF_ESS }, //  1
	{ "gra-06m.4h",                      0x0400000, 0xd73b392b, BRF_PRG | BRF_ESS }, //  2
	{ "gra-07m.5h",                      0x0400000, 0xacaefe3a, BRF_PRG | BRF_ESS }, //  3
	{ "cp05",                            0x0000008, 0xae930900, BRF_PRG | BRF_ESS }, //  4
};

STDROMPICKEXT(glpracrj, glpracrj, coh1000c)
STD_ROM_FN(glpracrj)

static const ZnRomLoad glpracrjLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0xff, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0xff, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 glpracrjInit()
{
	return ZnInit(glpracrjLoad, ZN_GLPRACR);
}

struct BurnDriver BurnDrvGlpracrj = {
	"glpracrj", "glpracr", "coh1000c", NULL, "1996",
	"Gallop Racer (Japanese Ver 9.01.12)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, glpracrjRomInfo, glpracrjRomName, NULL, NULL, NULL, NULL, GlpracrInputInfo, GlpracrBiosDIPInfo,
	glpracrjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX (Europe 961219)

static struct BurnRomInfo sfexRomDesc[] = {
	{ "sfee_04a.2h",                     0x0080000, 0x092cfa2e, BRF_PRG | BRF_ESS }, //  0
	{ "sfe-05m.3h",                      0x0400000, 0xeab781fe, BRF_PRG | BRF_ESS }, //  1
	{ "sfe-06m.4h",                      0x0400000, 0x999de60c, BRF_PRG | BRF_ESS }, //  2
	{ "sfe-07m.5h",                      0x0400000, 0x76117b0a, BRF_PRG | BRF_ESS }, //  3
	{ "sfe-08m.2k",                      0x0400000, 0xa36bbec5, BRF_PRG | BRF_ESS }, //  4
	{ "sfe-09m.3k",                      0x0400000, 0x62c424cc, BRF_PRG | BRF_ESS }, //  5
	{ "sfe-10m.4k",                      0x0400000, 0x83791a8b, BRF_PRG | BRF_ESS }, //  6
	{ "sfe_02.2e",                       0x0020000, 0x1908475c, BRF_PRG | BRF_ESS }, //  7
	{ "sfe_03.3e",                       0x0020000, 0x95c1e2e0, BRF_PRG | BRF_ESS }, //  8
	{ "sfe-01m.3b",                      0x0400000, 0xf5afff0d, BRF_SND }, //  9
	{ "cp04",                            0x0000008, 0xe0dc24ae, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfex, sfex, coh1000c)
STD_ROM_FN(sfex)

static const ZnRomLoad sfexLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfexInit()
{
	return ZnInit(sfexLoad, ZN_CAPCOM_2M);
}

struct BurnDriver BurnDrvSfex = {
	"sfex", NULL, "coh1000c", NULL, "1996",
	"Street Fighter EX (Europe 961219)\0", NULL, "Capcom / Arika", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfexRomInfo, sfexRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	sfexInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX (USA 961219)

static struct BurnRomInfo sfexuRomDesc[] = {
	{ "sfeu_04b.2h",                     0x0080000, 0xde02bd29, BRF_PRG | BRF_ESS }, //  0
	{ "sfe-05m.3h",                      0x0400000, 0xeab781fe, BRF_PRG | BRF_ESS }, //  1
	{ "sfe-06m.4h",                      0x0400000, 0x999de60c, BRF_PRG | BRF_ESS }, //  2
	{ "sfe-07m.5h",                      0x0400000, 0x76117b0a, BRF_PRG | BRF_ESS }, //  3
	{ "sfe-08m.2k",                      0x0400000, 0xa36bbec5, BRF_PRG | BRF_ESS }, //  4
	{ "sfe-09m.3k",                      0x0400000, 0x62c424cc, BRF_PRG | BRF_ESS }, //  5
	{ "sfe-10m.4k",                      0x0400000, 0x83791a8b, BRF_PRG | BRF_ESS }, //  6
	{ "sfe_02.2e",                       0x0020000, 0x1908475c, BRF_PRG | BRF_ESS }, //  7
	{ "sfe_03.3e",                       0x0020000, 0x95c1e2e0, BRF_PRG | BRF_ESS }, //  8
	{ "sfe-01m.3b",                      0x0400000, 0xf5afff0d, BRF_SND }, //  9
	{ "cp04",                            0x0000008, 0xe0dc24ae, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfexu, sfexu, coh1000c)
STD_ROM_FN(sfexu)

static const ZnRomLoad sfexuLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfexuInit()
{
	return ZnInit(sfexuLoad, ZN_CAPCOM_2M);
}

struct BurnDriver BurnDrvSfexu = {
	"sfexu", "sfex", "coh1000c", NULL, "1996",
	"Street Fighter EX (USA 961219)\0", NULL, "Capcom / Arika", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfexuRomInfo, sfexuRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	sfexuInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX (Asia 961219)

static struct BurnRomInfo sfexaRomDesc[] = {
	{ "sfea_04a.2h",                     0x0080000, 0x08247bd4, BRF_PRG | BRF_ESS }, //  0
	{ "sfe-05m.3h",                      0x0400000, 0xeab781fe, BRF_PRG | BRF_ESS }, //  1
	{ "sfe-06m.4h",                      0x0400000, 0x999de60c, BRF_PRG | BRF_ESS }, //  2
	{ "sfe-07m.5h",                      0x0400000, 0x76117b0a, BRF_PRG | BRF_ESS }, //  3
	{ "sfe-08m.2k",                      0x0400000, 0xa36bbec5, BRF_PRG | BRF_ESS }, //  4
	{ "sfe-09m.3k",                      0x0400000, 0x62c424cc, BRF_PRG | BRF_ESS }, //  5
	{ "sfe-10m.4k",                      0x0400000, 0x83791a8b, BRF_PRG | BRF_ESS }, //  6
	{ "sfe_02.2e",                       0x0020000, 0x1908475c, BRF_PRG | BRF_ESS }, //  7
	{ "sfe_03.3e",                       0x0020000, 0x95c1e2e0, BRF_PRG | BRF_ESS }, //  8
	{ "sfe-01m.3b",                      0x0400000, 0xf5afff0d, BRF_SND }, //  9
	{ "cp04",                            0x0000008, 0xe0dc24ae, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfexa, sfexa, coh1000c)
STD_ROM_FN(sfexa)

static const ZnRomLoad sfexaLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfexaInit()
{
	return ZnInit(sfexaLoad, ZN_CAPCOM_2M);
}

struct BurnDriver BurnDrvSfexa = {
	"sfexa", "sfex", "coh1000c", NULL, "1996",
	"Street Fighter EX (Asia 961219)\0", NULL, "Capcom / Arika", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfexaRomInfo, sfexaRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	sfexaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX (Japan 961130)

static struct BurnRomInfo sfexjRomDesc[] = {
	{ "sfej_04.2h",                      0x0080000, 0xea100607, BRF_PRG | BRF_ESS }, //  0
	{ "sfe-05m.3h",                      0x0400000, 0xeab781fe, BRF_PRG | BRF_ESS }, //  1
	{ "sfe-06m.4h",                      0x0400000, 0x999de60c, BRF_PRG | BRF_ESS }, //  2
	{ "sfe-07m.5h",                      0x0400000, 0x76117b0a, BRF_PRG | BRF_ESS }, //  3
	{ "sfe-08m.2k",                      0x0400000, 0xa36bbec5, BRF_PRG | BRF_ESS }, //  4
	{ "sfe-09m.3k",                      0x0400000, 0x62c424cc, BRF_PRG | BRF_ESS }, //  5
	{ "sfe-10m.4k",                      0x0400000, 0x83791a8b, BRF_PRG | BRF_ESS }, //  6
	{ "sfe_02.2e",                       0x0020000, 0x1908475c, BRF_PRG | BRF_ESS }, //  7
	{ "sfe_03.3e",                       0x0020000, 0x95c1e2e0, BRF_PRG | BRF_ESS }, //  8
	{ "sfe-01m.3b",                      0x0400000, 0xf5afff0d, BRF_SND }, //  9
	{ "cp04",                            0x0000008, 0xe0dc24ae, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfexj, sfexj, coh1000c)
STD_ROM_FN(sfexj)

static const ZnRomLoad sfexjLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfexjInit()
{
	return ZnInit(sfexjLoad, ZN_CAPCOM_2M);
}

struct BurnDriver BurnDrvSfexj = {
	"sfexj", "sfex", "coh1000c", NULL, "1996",
	"Street Fighter EX (Japan 961130)\0", NULL, "Capcom / Arika", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfexjRomInfo, sfexjRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	sfexjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX Plus (USA 970407)

static struct BurnRomInfo sfexpRomDesc[] = {
	{ "sfpu_04a.2h",                     0x0080000, 0x4617adc2, BRF_PRG | BRF_ESS }, //  0
	{ "sfp-05m.3h",                      0x0400000, 0xac7dcc5e, BRF_PRG | BRF_ESS }, //  1
	{ "sfp-06m.4h",                      0x0400000, 0x1d504758, BRF_PRG | BRF_ESS }, //  2
	{ "sfp-07m.5h",                      0x0400000, 0x0f585f30, BRF_PRG | BRF_ESS }, //  3
	{ "sfp-08m.2k",                      0x0400000, 0x65eabc61, BRF_PRG | BRF_ESS }, //  4
	{ "sfp-09m.3k",                      0x0400000, 0x15f8b71e, BRF_PRG | BRF_ESS }, //  5
	{ "sfp-10m.4k",                      0x0400000, 0xc1ecf652, BRF_PRG | BRF_ESS }, //  6
	{ "sfe_02.2e",                       0x0020000, 0x1908475c, BRF_PRG | BRF_ESS }, //  7
	{ "sfe_03.3e",                       0x0020000, 0x95c1e2e0, BRF_PRG | BRF_ESS }, //  8
	{ "sfe-01m.3b",                      0x0400000, 0xf5afff0d, BRF_SND }, //  9
	{ "cp04",                            0x0000008, 0xe0dc24ae, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfexp, sfexp, coh1000c)
STD_ROM_FN(sfexp)

static const ZnRomLoad sfexpLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfexpInit()
{
	return ZnInit(sfexpLoad, ZN_CAPCOM_2M);
}

struct BurnDriver BurnDrvSfexp = {
	"sfexp", NULL, "coh1000c", NULL, "1997",
	"Street Fighter EX Plus (USA 970407)\0", NULL, "Capcom / Arika", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfexpRomInfo, sfexpRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	sfexpInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX Plus (USA 970311)

static struct BurnRomInfo sfexpu1RomDesc[] = {
	{ "sfpu_04.2h",                      0x0080000, 0x305e4ec0, BRF_PRG | BRF_ESS }, //  0
	{ "sfp-05m.3h",                      0x0400000, 0xac7dcc5e, BRF_PRG | BRF_ESS }, //  1
	{ "sfp-06m.4h",                      0x0400000, 0x1d504758, BRF_PRG | BRF_ESS }, //  2
	{ "sfp-07m.5h",                      0x0400000, 0x0f585f30, BRF_PRG | BRF_ESS }, //  3
	{ "sfp-08m.2k",                      0x0400000, 0x65eabc61, BRF_PRG | BRF_ESS }, //  4
	{ "sfp-09m.3k",                      0x0400000, 0x15f8b71e, BRF_PRG | BRF_ESS }, //  5
	{ "sfp-10m.4k",                      0x0400000, 0xc1ecf652, BRF_PRG | BRF_ESS }, //  6
	{ "sfe_02.2e",                       0x0020000, 0x1908475c, BRF_PRG | BRF_ESS }, //  7
	{ "sfe_03.3e",                       0x0020000, 0x95c1e2e0, BRF_PRG | BRF_ESS }, //  8
	{ "sfe-01m.3b",                      0x0400000, 0xf5afff0d, BRF_SND }, //  9
	{ "cp04",                            0x0000008, 0xe0dc24ae, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfexpu1, sfexpu1, coh1000c)
STD_ROM_FN(sfexpu1)

static const ZnRomLoad sfexpu1Load[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfexpu1Init()
{
	return ZnInit(sfexpu1Load, ZN_CAPCOM_2M);
}

struct BurnDriver BurnDrvSfexpu1 = {
	"sfexpu1", "sfexp", "coh1000c", NULL, "1997",
	"Street Fighter EX Plus (USA 970311)\0", NULL, "Capcom / Arika", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfexpu1RomInfo, sfexpu1RomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	sfexpu1Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX Plus (Japan 970407)

static struct BurnRomInfo sfexpjRomDesc[] = {
	{ "sfpj_04a.2h",                     0x0080000, 0x6e99a0f7, BRF_PRG | BRF_ESS }, //  0
	{ "sfp-05m.3h",                      0x0400000, 0xac7dcc5e, BRF_PRG | BRF_ESS }, //  1
	{ "sfp-06m.4h",                      0x0400000, 0x1d504758, BRF_PRG | BRF_ESS }, //  2
	{ "sfp-07m.5h",                      0x0400000, 0x0f585f30, BRF_PRG | BRF_ESS }, //  3
	{ "sfp-08m.2k",                      0x0400000, 0x65eabc61, BRF_PRG | BRF_ESS }, //  4
	{ "sfp-09m.3k",                      0x0400000, 0x15f8b71e, BRF_PRG | BRF_ESS }, //  5
	{ "sfp-10m.4k",                      0x0400000, 0xc1ecf652, BRF_PRG | BRF_ESS }, //  6
	{ "sfe_02.2e",                       0x0020000, 0x1908475c, BRF_PRG | BRF_ESS }, //  7
	{ "sfe_03.3e",                       0x0020000, 0x95c1e2e0, BRF_PRG | BRF_ESS }, //  8
	{ "sfe-01m.3b",                      0x0400000, 0xf5afff0d, BRF_SND }, //  9
	{ "cp04",                            0x0000008, 0xe0dc24ae, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfexpj, sfexpj, coh1000c)
STD_ROM_FN(sfexpj)

static const ZnRomLoad sfexpjLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfexpjInit()
{
	return ZnInit(sfexpjLoad, ZN_CAPCOM_2M);
}

struct BurnDriver BurnDrvSfexpj = {
	"sfexpj", "sfexp", "coh1000c", NULL, "1997",
	"Street Fighter EX Plus (Japan 970407)\0", NULL, "Capcom / Arika", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfexpjRomInfo, sfexpjRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	sfexpjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX Plus (Japan 970311)

static struct BurnRomInfo sfexpj1RomDesc[] = {
	{ "sfpj_04.2h",                      0x0080000, 0x18d043f5, BRF_PRG | BRF_ESS }, //  0
	{ "sfp-05m.3h",                      0x0400000, 0xac7dcc5e, BRF_PRG | BRF_ESS }, //  1
	{ "sfp-06m.4h",                      0x0400000, 0x1d504758, BRF_PRG | BRF_ESS }, //  2
	{ "sfp-07m.5h",                      0x0400000, 0x0f585f30, BRF_PRG | BRF_ESS }, //  3
	{ "sfp-08m.2k",                      0x0400000, 0x65eabc61, BRF_PRG | BRF_ESS }, //  4
	{ "sfp-09m.3k",                      0x0400000, 0x15f8b71e, BRF_PRG | BRF_ESS }, //  5
	{ "sfp-10m.4k",                      0x0400000, 0xc1ecf652, BRF_PRG | BRF_ESS }, //  6
	{ "sfe_02.2e",                       0x0020000, 0x1908475c, BRF_PRG | BRF_ESS }, //  7
	{ "sfe_03.3e",                       0x0020000, 0x95c1e2e0, BRF_PRG | BRF_ESS }, //  8
	{ "sfe-01m.3b",                      0x0400000, 0xf5afff0d, BRF_SND }, //  9
	{ "cp04",                            0x0000008, 0xe0dc24ae, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfexpj1, sfexpj1, coh1000c)
STD_ROM_FN(sfexpj1)

static const ZnRomLoad sfexpj1Load[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2400000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfexpj1Init()
{
	return ZnInit(sfexpj1Load, ZN_CAPCOM_2M);
}

struct BurnDriver BurnDrvSfexpj1 = {
	"sfexpj1", "sfexp", "coh1000c", NULL, "1997",
	"Street Fighter EX Plus (Japan 970311)\0", NULL, "Capcom / Arika", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfexpj1RomInfo, sfexpj1RomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bBiosDIPInfo,
	sfexpj1Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Super Football Champ (Ver 2.5O)

static struct BurnRomInfo sfchampRomDesc[] = {
	{ "e18-12.2",                        0x0080000, 0x72304685, BRF_PRG | BRF_ESS }, //  0
	{ "e18-13.7",                        0x0080000, 0xfa4d01ee, BRF_PRG | BRF_ESS }, //  1
	{ "e18-02.12",                       0x0200000, 0xc7b4fe29, BRF_PRG | BRF_ESS }, //  2
	{ "e18-03.16",                       0x0200000, 0x76392346, BRF_PRG | BRF_ESS }, //  3
	{ "e18-04.19",                       0x0200000, 0xfc3731da, BRF_PRG | BRF_ESS }, //  4
	{ "e18-05.21",                       0x0200000, 0x2e984c50, BRF_PRG | BRF_ESS }, //  5
	{ "e18-09.22",                       0x0020000, 0xbb5a5319, BRF_PRG | BRF_ESS }, //  6
	{ "e18-01.15",                       0x0200000, 0xdbd1408c, BRF_SND }, //  7
	{ "tt02",                            0x0000008, 0xb1585ac7, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfchamp, sfchamp, coh1000t)
STD_ROM_FN(sfchamp)

static const ZnRomLoad sfchampLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0020000 },
	{ 0x00, ZR_ADPCMA, Z_SIZE,             0x0000000, 0x0200000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0600000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_ADPCMA, Z_LOAD,             0x0000000, 0x0200000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfchampInit()
{
	return ZnInit(sfchampLoad, ZN_TAITO_FX1A);
}

struct BurnDriver BurnDrvSfchamp = {
	"sfchamp", NULL, "coh1000t", NULL, "1995",
	"Super Football Champ (Ver 2.5O)\0", NULL, "Taito", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSFOOTBALL, 0,
	NULL, sfchampRomInfo, sfchampRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	sfchampInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Super Football Champ (Ver 2.4O)

static struct BurnRomInfo sfchampoRomDesc[] = {
	{ "e18-11.2",                        0x0080000, 0xf5462f30, BRF_PRG | BRF_ESS }, //  0
	{ "e18-08.7",                        0x0080000, 0x6a5558cd, BRF_PRG | BRF_ESS }, //  1
	{ "e18-02.12",                       0x0200000, 0xc7b4fe29, BRF_PRG | BRF_ESS }, //  2
	{ "e18-03.16",                       0x0200000, 0x76392346, BRF_PRG | BRF_ESS }, //  3
	{ "e18-04.19",                       0x0200000, 0xfc3731da, BRF_PRG | BRF_ESS }, //  4
	{ "e18-05.21",                       0x0200000, 0x2e984c50, BRF_PRG | BRF_ESS }, //  5
	{ "e18-09.22",                       0x0020000, 0xbb5a5319, BRF_PRG | BRF_ESS }, //  6
	{ "e18-01.15",                       0x0200000, 0xdbd1408c, BRF_SND }, //  7
	{ "tt02",                            0x0000008, 0xb1585ac7, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfchampo, sfchampo, coh1000t)
STD_ROM_FN(sfchampo)

static const ZnRomLoad sfchampoLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0020000 },
	{ 0x00, ZR_ADPCMA, Z_SIZE,             0x0000000, 0x0200000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0600000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_ADPCMA, Z_LOAD,             0x0000000, 0x0200000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfchampoInit()
{
	return ZnInit(sfchampoLoad, ZN_TAITO_FX1A);
}

struct BurnDriver BurnDrvSfchampo = {
	"sfchampo", "sfchamp", "coh1000t", NULL, "1995",
	"Super Football Champ (Ver 2.4O)\0", NULL, "Taito", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSFOOTBALL, 0,
	NULL, sfchampoRomInfo, sfchampoRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	sfchampoInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Super Football Champ (Ver 2.4A)

static struct BurnRomInfo sfchampuRomDesc[] = {
	{ "e18-10.2",                        0x0080000, 0x82411fa6, BRF_PRG | BRF_ESS }, //  0
	{ "e18-08.7",                        0x0080000, 0x6a5558cd, BRF_PRG | BRF_ESS }, //  1
	{ "e18-02.12",                       0x0200000, 0xc7b4fe29, BRF_PRG | BRF_ESS }, //  2
	{ "e18-03.16",                       0x0200000, 0x76392346, BRF_PRG | BRF_ESS }, //  3
	{ "e18-04.19",                       0x0200000, 0xfc3731da, BRF_PRG | BRF_ESS }, //  4
	{ "e18-05.21",                       0x0200000, 0x2e984c50, BRF_PRG | BRF_ESS }, //  5
	{ "e18-09.22",                       0x0020000, 0xbb5a5319, BRF_PRG | BRF_ESS }, //  6
	{ "e18-01.15",                       0x0200000, 0xdbd1408c, BRF_SND }, //  7
	{ "tt02",                            0x0000008, 0xb1585ac7, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfchampu, sfchampu, coh1000t)
STD_ROM_FN(sfchampu)

static const ZnRomLoad sfchampuLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0020000 },
	{ 0x00, ZR_ADPCMA, Z_SIZE,             0x0000000, 0x0200000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0600000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_ADPCMA, Z_LOAD,             0x0000000, 0x0200000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfchampuInit()
{
	return ZnInit(sfchampuLoad, ZN_TAITO_FX1A);
}

struct BurnDriver BurnDrvSfchampu = {
	"sfchampu", "sfchamp", "coh1000t", NULL, "1995",
	"Super Football Champ (Ver 2.4A)\0", NULL, "Taito America", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSFOOTBALL, 0,
	NULL, sfchampuRomInfo, sfchampuRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	sfchampuInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Super Football Champ (Ver 2.4J)

static struct BurnRomInfo sfchampjRomDesc[] = {
	{ "e18-07.2",                        0x0080000, 0x1b484e1c, BRF_PRG | BRF_ESS }, //  0
	{ "e18-08.7",                        0x0080000, 0x6a5558cd, BRF_PRG | BRF_ESS }, //  1
	{ "e18-02.12",                       0x0200000, 0xc7b4fe29, BRF_PRG | BRF_ESS }, //  2
	{ "e18-03.16",                       0x0200000, 0x76392346, BRF_PRG | BRF_ESS }, //  3
	{ "e18-04.19",                       0x0200000, 0xfc3731da, BRF_PRG | BRF_ESS }, //  4
	{ "e18-05.21",                       0x0200000, 0x2e984c50, BRF_PRG | BRF_ESS }, //  5
	{ "e18-09.22",                       0x0020000, 0xbb5a5319, BRF_PRG | BRF_ESS }, //  6
	{ "e18-01.15",                       0x0200000, 0xdbd1408c, BRF_SND }, //  7
	{ "tt02",                            0x0000008, 0xb1585ac7, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfchampj, sfchampj, coh1000t)
STD_ROM_FN(sfchampj)

static const ZnRomLoad sfchampjLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0020000 },
	{ 0x00, ZR_ADPCMA, Z_SIZE,             0x0000000, 0x0200000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0600000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_ADPCMA, Z_LOAD,             0x0000000, 0x0200000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfchampjInit()
{
	return ZnInit(sfchampjLoad, ZN_TAITO_FX1A);
}

struct BurnDriver BurnDrvSfchampj = {
	"sfchampj", "sfchamp", "coh1000t", NULL, "1995",
	"Super Football Champ (Ver 2.4J)\0", NULL, "Taito", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSFOOTBALL, 0,
	NULL, sfchampjRomInfo, sfchampjRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	sfchampjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Psychic Force (Ver 2.4O)

static struct BurnRomInfo psyforceRomDesc[] = {
	{ "e22-09_.2",                       0x0080000, 0x997e4500, BRF_PRG | BRF_ESS }, //  0
	{ "e22-06_.7",                       0x0080000, 0xf6341d63, BRF_PRG | BRF_ESS }, //  1
	{ "e22-02.16",                       0x0200000, 0x03b50064, BRF_PRG | BRF_ESS }, //  2
	{ "e22-03.19",                       0x0200000, 0x8372f839, BRF_PRG | BRF_ESS }, //  3
	{ "e22-04.21",                       0x0200000, 0x397b71aa, BRF_PRG | BRF_ESS }, //  4
	{ "e22-07.22",                       0x0020000, 0x739af589, BRF_PRG | BRF_ESS }, //  5
	{ "e22-01.15",                       0x0200000, 0x808b8340, BRF_SND }, //  6
	{ "tt03",                            0x0000008, 0x5799d8c9, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(psyforce, psyforce, coh1000t)
STD_ROM_FN(psyforce)

static const ZnRomLoad psyforceLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0020000 },
	{ 0x00, ZR_ADPCMA, Z_SIZE,             0x0000000, 0x0200000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    5, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    6, ZR_ADPCMA, Z_LOAD,             0x0000000, 0x0200000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 psyforceInit()
{
	return ZnInit(psyforceLoad, ZN_TAITO_FX1A);
}

struct BurnDriver BurnDrvPsyforce = {
	"psyforce", NULL, "coh1000t", NULL, "1995",
	"Psychic Force (Ver 2.4O)\0", NULL, "Taito", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, psyforceRomInfo, psyforceRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	psyforceInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Psychic Force (Ver 2.4J)

static struct BurnRomInfo psyforcejRomDesc[] = {
	{ "e22-05_.2",                       0x0080000, 0x7770242c, BRF_PRG | BRF_ESS }, //  0
	{ "e22-10_.7",                       0x0080000, 0xf6341d63, BRF_PRG | BRF_ESS }, //  1
	{ "e22-02.16",                       0x0200000, 0x03b50064, BRF_PRG | BRF_ESS }, //  2
	{ "e22-03.19",                       0x0200000, 0x8372f839, BRF_PRG | BRF_ESS }, //  3
	{ "e22-04.21",                       0x0200000, 0x397b71aa, BRF_PRG | BRF_ESS }, //  4
	{ "e22-07.22",                       0x0020000, 0x739af589, BRF_PRG | BRF_ESS }, //  5
	{ "e22-01.15",                       0x0200000, 0x808b8340, BRF_SND }, //  6
	{ "tt03",                            0x0000008, 0x5799d8c9, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(psyforcej, psyforcej, coh1000t)
STD_ROM_FN(psyforcej)

static const ZnRomLoad psyforcejLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0020000 },
	{ 0x00, ZR_ADPCMA, Z_SIZE,             0x0000000, 0x0200000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    5, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    6, ZR_ADPCMA, Z_LOAD,             0x0000000, 0x0200000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 psyforcejInit()
{
	return ZnInit(psyforcejLoad, ZN_TAITO_FX1A);
}

struct BurnDriver BurnDrvPsyforcej = {
	"psyforcej", "psyforce", "coh1000t", NULL, "1995",
	"Psychic Force (Ver 2.4J)\0", NULL, "Taito", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, psyforcejRomInfo, psyforcejRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	psyforcejInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Psychic Force EX (Ver 2.0J)

static struct BurnRomInfo psyforcexRomDesc[] = {
	{ "e22-11.2",                        0x0080000, 0x29ebebc9, BRF_PRG | BRF_ESS }, //  0
	{ "e22-12.7",                        0x0080000, 0x7426ffc5, BRF_PRG | BRF_ESS }, //  1
	{ "e22-02.16",                       0x0200000, 0x03b50064, BRF_PRG | BRF_ESS }, //  2
	{ "e22-03.19",                       0x0200000, 0x8372f839, BRF_PRG | BRF_ESS }, //  3
	{ "e22-04.21",                       0x0200000, 0x397b71aa, BRF_PRG | BRF_ESS }, //  4
	{ "e22-07.22",                       0x0020000, 0x739af589, BRF_PRG | BRF_ESS }, //  5
	{ "e22-01.15",                       0x0200000, 0x808b8340, BRF_SND }, //  6
	{ "tt03",                            0x0000008, 0x5799d8c9, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(psyforcex, psyforcex, coh1000t)
STD_ROM_FN(psyforcex)

static const ZnRomLoad psyforcexLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0020000 },
	{ 0x00, ZR_ADPCMA, Z_SIZE,             0x0000000, 0x0200000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    5, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    6, ZR_ADPCMA, Z_LOAD,             0x0000000, 0x0200000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 psyforcexInit()
{
	return ZnInit(psyforcexLoad, ZN_TAITO_FX1A);
}

struct BurnDriver BurnDrvPsyforcex = {
	"psyforcex", "psyforce", "coh1000t", NULL, "1995",
	"Psychic Force EX (Ver 2.0J)\0", NULL, "Taito", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, psyforcexRomInfo, psyforcexRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	psyforcexInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Magical Date / Magical Date - Dokidoki Kokuhaku Daisakusen (Ver 2.02J)

static struct BurnRomInfo mgcldateRomDesc[] = {
	{ "e32-05.2",                        0x0080000, 0x72fc7f7b, BRF_PRG | BRF_ESS }, //  0
	{ "e32-06.7",                        0x0080000, 0xd11c3881, BRF_PRG | BRF_ESS }, //  1
	{ "e32-01.1",                        0x0400000, 0xcf5f1d01, BRF_PRG | BRF_ESS }, //  2
	{ "e32-02.6",                        0x0400000, 0x61c8438c, BRF_PRG | BRF_ESS }, //  3
	{ "e32-03.12",                       0x0200000, 0x190d1618, BRF_PRG | BRF_ESS }, //  4
	{ "e32-07.22",                       0x0020000, 0xadf3feb5, BRF_PRG | BRF_ESS }, //  5
	{ "e32-04.15",                       0x0400000, 0xc72f9eea, BRF_SND }, //  6
	{ "tt06",                            0x0000008, 0xce282fc9, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(mgcldate, mgcldate, coh1000t)
STD_ROM_FN(mgcldate)

static const ZnRomLoad mgcldateLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0020000 },
	{ 0x00, ZR_ADPCMA, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    5, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    6, ZR_ADPCMA, Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 mgcldateInit()
{
	return ZnInit(mgcldateLoad, ZN_TAITO_FX1A);
}

struct BurnDriver BurnDrvMgcldate = {
	"mgcldate", "mgcldtex", "coh1000t", NULL, "1996",
	"Magical Date / Magical Date - Dokidoki Kokuhaku Daisakusen (Ver 2.02J)\0", NULL, "Taito", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_QUIZ, 0,
	NULL, mgcldateRomInfo, mgcldateRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	mgcldateInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Magical Date EX / Magical Date - Sotsugyou Kokuhaku Daisakusen (Ver 2.01J)

static struct BurnRomInfo mgcldtexRomDesc[] = {
	{ "e32-08.2",                        0x0100000, 0x3d42cd28, BRF_PRG | BRF_ESS }, //  0
	{ "e32-09.7",                        0x0100000, 0xdb7ec115, BRF_PRG | BRF_ESS }, //  1
	{ "e32-01.1",                        0x0400000, 0xcf5f1d01, BRF_PRG | BRF_ESS }, //  2
	{ "e32-02.6",                        0x0400000, 0x61c8438c, BRF_PRG | BRF_ESS }, //  3
	{ "e32-03.12",                       0x0200000, 0x190d1618, BRF_PRG | BRF_ESS }, //  4
	{ "e32-10.22",                       0x0020000, 0xadf3feb5, BRF_PRG | BRF_ESS }, //  5
	{ "e32-04.15",                       0x0400000, 0xc72f9eea, BRF_SND }, //  6
	{ "tt06",                            0x0000008, 0xce282fc9, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(mgcldtex, mgcldtex, coh1000t)
STD_ROM_FN(mgcldtex)

static const ZnRomLoad mgcldtexLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0020000 },
	{ 0x00, ZR_ADPCMA, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    5, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    6, ZR_ADPCMA, Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 mgcldtexInit()
{
	return ZnInit(mgcldtexLoad, ZN_TAITO_FX1A);
}

struct BurnDriver BurnDrvMgcldtex = {
	"mgcldtex", NULL, "coh1000t", NULL, "1997",
	"Magical Date EX / Magical Date - Sotsugyou Kokuhaku Daisakusen (Ver 2.01J)\0", NULL, "Taito", "Taito FX-1A",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_QUIZ, 0,
	NULL, mgcldtexRomInfo, mgcldtexRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	mgcldtexInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// RayStorm (Ver 2.06A)

static struct BurnRomInfo raystormRomDesc[] = {
	{ "e24-xx.ic4",                      0x0080000, 0x33f63638, BRF_PRG | BRF_ESS }, //  0
	{ "e24-xx.ic3",                      0x0080000, 0x5eeed3b2, BRF_PRG | BRF_ESS }, //  1
	{ "e24-02.1",                        0x0400000, 0x9f70950d, BRF_PRG | BRF_ESS }, //  2
	{ "e24-03.2",                        0x0400000, 0x6c1f0a5d, BRF_PRG | BRF_ESS }, //  3
	{ "e24-09.14",                       0x0080000, 0x808589e1, BRF_PRG | BRF_ESS }, //  4
	{ "e24-04.27",                       0x0400000, 0xf403493a, BRF_SND }, //  5
	{ "tt04",                            0x0000008, 0x013363df, BRF_PRG | BRF_ESS }, //  6
};

STDROMPICKEXT(raystorm, raystorm, coh1000t)
STD_ROM_FN(raystorm)

static const ZnRomLoad raystormLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    5, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 raystormInit()
{
	return ZnInit(raystormLoad, ZN_TAITO_FX1B_1M);
}

struct BurnDriver BurnDrvRaystorm = {
	"raystorm", NULL, "coh1000t", NULL, "1996",
	"RayStorm (Ver 2.06A)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, raystormRomInfo, raystormRomName, NULL, NULL, NULL, NULL, RaystormInputInfo, RaystormZoomDIPInfo,
	raystormInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// RayStorm (Ver 2.05O)

static struct BurnRomInfo raystormoRomDesc[] = {
	{ "e24-08.4",                        0x0080000, 0xae071b95, BRF_PRG | BRF_ESS }, //  0
	{ "e24-06.3",                        0x0080000, 0xd70cdf46, BRF_PRG | BRF_ESS }, //  1
	{ "e24-02.1",                        0x0400000, 0x9f70950d, BRF_PRG | BRF_ESS }, //  2
	{ "e24-03.2",                        0x0400000, 0x6c1f0a5d, BRF_PRG | BRF_ESS }, //  3
	{ "e24-09.14",                       0x0080000, 0x808589e1, BRF_PRG | BRF_ESS }, //  4
	{ "e24-04.27",                       0x0400000, 0xf403493a, BRF_SND }, //  5
	{ "tt04",                            0x0000008, 0x013363df, BRF_PRG | BRF_ESS }, //  6
};

STDROMPICKEXT(raystormo, raystormo, coh1000t)
STD_ROM_FN(raystormo)

static const ZnRomLoad raystormoLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    5, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 raystormoInit()
{
	return ZnInit(raystormoLoad, ZN_TAITO_FX1B_1M);
}

struct BurnDriver BurnDrvRaystormo = {
	"raystormo", "raystorm", "coh1000t", NULL, "1996",
	"RayStorm (Ver 2.05O)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, raystormoRomInfo, raystormoRomName, NULL, NULL, NULL, NULL, RaystormInputInfo, RaystormZoomDIPInfo,
	raystormoInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// RayStorm (Ver 2.05A)

static struct BurnRomInfo raystormuRomDesc[] = {
	{ "e24-07.4",                        0x0080000, 0xd9002b03, BRF_PRG | BRF_ESS }, //  0
	{ "e24-06.3",                        0x0080000, 0xd70cdf46, BRF_PRG | BRF_ESS }, //  1
	{ "e24-02.1",                        0x0400000, 0x9f70950d, BRF_PRG | BRF_ESS }, //  2
	{ "e24-03.2",                        0x0400000, 0x6c1f0a5d, BRF_PRG | BRF_ESS }, //  3
	{ "e24-09.14",                       0x0080000, 0x808589e1, BRF_PRG | BRF_ESS }, //  4
	{ "e24-04.27",                       0x0400000, 0xf403493a, BRF_SND }, //  5
	{ "tt04",                            0x0000008, 0x013363df, BRF_PRG | BRF_ESS }, //  6
};

STDROMPICKEXT(raystormu, raystormu, coh1000t)
STD_ROM_FN(raystormu)

static const ZnRomLoad raystormuLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    5, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 raystormuInit()
{
	return ZnInit(raystormuLoad, ZN_TAITO_FX1B_1M);
}

struct BurnDriver BurnDrvRaystormu = {
	"raystormu", "raystorm", "coh1000t", NULL, "1996",
	"RayStorm (Ver 2.05A)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, raystormuRomInfo, raystormuRomName, NULL, NULL, NULL, NULL, RaystormInputInfo, RaystormZoomDIPInfo,
	raystormuInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// RayStorm (Ver 2.05J)

static struct BurnRomInfo raystormjRomDesc[] = {
	{ "e24-05.4",                        0x0080000, 0x40097ab9, BRF_PRG | BRF_ESS }, //  0
	{ "e24-06.3",                        0x0080000, 0xd70cdf46, BRF_PRG | BRF_ESS }, //  1
	{ "e24-02.1",                        0x0400000, 0x9f70950d, BRF_PRG | BRF_ESS }, //  2
	{ "e24-03.2",                        0x0400000, 0x6c1f0a5d, BRF_PRG | BRF_ESS }, //  3
	{ "e24-09.14",                       0x0080000, 0x808589e1, BRF_PRG | BRF_ESS }, //  4
	{ "e24-04.27",                       0x0400000, 0xf403493a, BRF_SND }, //  5
	{ "tt04",                            0x0000008, 0x013363df, BRF_PRG | BRF_ESS }, //  6
};

STDROMPICKEXT(raystormj, raystormj, coh1000t)
STD_ROM_FN(raystormj)

static const ZnRomLoad raystormjLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    5, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 raystormjInit()
{
	return ZnInit(raystormjLoad, ZN_TAITO_FX1B_1M);
}

struct BurnDriver BurnDrvRaystormj = {
	"raystormj", "raystorm", "coh1000t", NULL, "1996",
	"RayStorm (Ver 2.05J)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, raystormjRomInfo, raystormjRomName, NULL, NULL, NULL, NULL, RaystormInputInfo, RaystormZoomDIPInfo,
	raystormjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Fighters' Impact (Ver 2.02O)

static struct BurnRomInfo ftimpactRomDesc[] = {
	{ "e25-09.4",                        0x0080000, 0xd457bfc7, BRF_PRG | BRF_ESS }, //  0
	{ "e25-07.3",                        0x0080000, 0x829be1cc, BRF_PRG | BRF_ESS }, //  1
	{ "e25-01.1",                        0x0400000, 0x8cc4be0c, BRF_PRG | BRF_ESS }, //  2
	{ "e25-02.2",                        0x0400000, 0x8e8b4c82, BRF_PRG | BRF_ESS }, //  3
	{ "e25-03.12",                       0x0400000, 0x43b1c085, BRF_PRG | BRF_ESS }, //  4
	{ "e25-10.14",                       0x0080000, 0x2b2ad1b1, BRF_PRG | BRF_ESS }, //  5
	{ "e25-04.27",                       0x0400000, 0x09a66d35, BRF_SND }, //  6
	{ "e25-05.28",                       0x0200000, 0x3fb57636, BRF_SND }, //  7
	{ "tt05",                            0x0000008, 0x66045c83, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(ftimpact, ftimpact, coh1000t)
STD_ROM_FN(ftimpact)

static const ZnRomLoad ftimpactLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0600000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    6, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_ZSG2,   Z_LOAD,             0x0400000, 0x0200000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ftimpactInit()
{
	return ZnInit(ftimpactLoad, ZN_TAITO_FX1B_1M);
}

struct BurnDriver BurnDrvFtimpact = {
	"ftimpact", "ftimpcta", "coh1000t", NULL, "1996",
	"Fighters' Impact (Ver 2.02O)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ftimpactRomInfo, ftimpactRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pZoomDIPInfo,
	ftimpactInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Fighters' Impact (Ver 2.02A)

static struct BurnRomInfo ftimpactuRomDesc[] = {
	{ "e25-08.4",                        0x0080000, 0xa3508f51, BRF_PRG | BRF_ESS }, //  0
	{ "e25-07.3",                        0x0080000, 0x829be1cc, BRF_PRG | BRF_ESS }, //  1
	{ "e25-01.1",                        0x0400000, 0x8cc4be0c, BRF_PRG | BRF_ESS }, //  2
	{ "e25-02.2",                        0x0400000, 0x8e8b4c82, BRF_PRG | BRF_ESS }, //  3
	{ "e25-03.12",                       0x0400000, 0x43b1c085, BRF_PRG | BRF_ESS }, //  4
	{ "e25-10.14",                       0x0080000, 0x2b2ad1b1, BRF_PRG | BRF_ESS }, //  5
	{ "e25-04.27",                       0x0400000, 0x09a66d35, BRF_SND }, //  6
	{ "e25-05.28",                       0x0200000, 0x3fb57636, BRF_SND }, //  7
	{ "tt05",                            0x0000008, 0x66045c83, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(ftimpactu, ftimpactu, coh1000t)
STD_ROM_FN(ftimpactu)

static const ZnRomLoad ftimpactuLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0600000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    6, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_ZSG2,   Z_LOAD,             0x0400000, 0x0200000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ftimpactuInit()
{
	return ZnInit(ftimpactuLoad, ZN_TAITO_FX1B_1M);
}

struct BurnDriver BurnDrvFtimpactu = {
	"ftimpactu", "ftimpcta", "coh1000t", NULL, "1996",
	"Fighters' Impact (Ver 2.02A)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ftimpactuRomInfo, ftimpactuRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pZoomDIPInfo,
	ftimpactuInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Fighters' Impact (Ver 2.02J)

static struct BurnRomInfo ftimpactjRomDesc[] = {
	{ "e25-06.4",                        0x0080000, 0x3a59deeb, BRF_PRG | BRF_ESS }, //  0
	{ "e25-07.3",                        0x0080000, 0x829be1cc, BRF_PRG | BRF_ESS }, //  1
	{ "e25-01.1",                        0x0400000, 0x8cc4be0c, BRF_PRG | BRF_ESS }, //  2
	{ "e25-02.2",                        0x0400000, 0x8e8b4c82, BRF_PRG | BRF_ESS }, //  3
	{ "e25-03.12",                       0x0400000, 0x43b1c085, BRF_PRG | BRF_ESS }, //  4
	{ "e25-10.14",                       0x0080000, 0x2b2ad1b1, BRF_PRG | BRF_ESS }, //  5
	{ "e25-04.27",                       0x0400000, 0x09a66d35, BRF_SND }, //  6
	{ "e25-05.28",                       0x0200000, 0x3fb57636, BRF_SND }, //  7
	{ "tt05",                            0x0000008, 0x66045c83, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(ftimpactj, ftimpactj, coh1000t)
STD_ROM_FN(ftimpactj)

static const ZnRomLoad ftimpactjLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0600000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    6, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_ZSG2,   Z_LOAD,             0x0400000, 0x0200000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ftimpactjInit()
{
	return ZnInit(ftimpactjLoad, ZN_TAITO_FX1B_1M);
}

struct BurnDriver BurnDrvFtimpactj = {
	"ftimpactj", "ftimpcta", "coh1000t", NULL, "1996",
	"Fighters' Impact (Ver 2.02J)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ftimpactjRomInfo, ftimpactjRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pZoomDIPInfo,
	ftimpactjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Fighters' Impact A (Ver 2.00J)

static struct BurnRomInfo ftimpctaRomDesc[] = {
	{ "e25-13.4",                        0x0100000, 0x7f078d7b, BRF_PRG | BRF_ESS }, //  0
	{ "e25-14.3",                        0x0100000, 0x0c5f474f, BRF_PRG | BRF_ESS }, //  1
	{ "e25-01.1",                        0x0400000, 0x8cc4be0c, BRF_PRG | BRF_ESS }, //  2
	{ "e25-02.2",                        0x0400000, 0x8e8b4c82, BRF_PRG | BRF_ESS }, //  3
	{ "e25-03.12",                       0x0400000, 0x43b1c085, BRF_PRG | BRF_ESS }, //  4
	{ "e25-10.14",                       0x0080000, 0x2b2ad1b1, BRF_PRG | BRF_ESS }, //  5
	{ "e25-04.27",                       0x0400000, 0x09a66d35, BRF_SND }, //  6
	{ "e25-05.28",                       0x0200000, 0x3fb57636, BRF_SND }, //  7
	{ "tt05",                            0x0000008, 0x66045c83, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(ftimpcta, ftimpcta, coh1000t)
STD_ROM_FN(ftimpcta)

static const ZnRomLoad ftimpctaLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0600000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    6, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_ZSG2,   Z_LOAD,             0x0400000, 0x0200000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 ftimpctaInit()
{
	return ZnInit(ftimpctaLoad, ZN_TAITO_FX1B_1M);
}

struct BurnDriver BurnDrvFtimpcta = {
	"ftimpcta", NULL, "coh1000t", NULL, "1997",
	"Fighters' Impact A (Ver 2.00J)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, ftimpctaRomInfo, ftimpctaRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pZoomDIPInfo,
	ftimpctaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// G-Darius (Ver 2.02O)

static struct BurnRomInfo gdariusRomDesc[] = {
	{ "e39-09.ic4",                      0x0100000, 0xf457794d, BRF_PRG | BRF_ESS }, //  0
	{ "e39-10.ic3",                      0x0100000, 0x6ba4d941, BRF_PRG | BRF_ESS }, //  1
	{ "e39-01.1",                        0x0400000, 0xbdaaa251, BRF_PRG | BRF_ESS }, //  2
	{ "e39-02.2",                        0x0400000, 0xa47aab5d, BRF_PRG | BRF_ESS }, //  3
	{ "e39-03.12",                       0x0400000, 0xa883b6a5, BRF_PRG | BRF_ESS }, //  4
	{ "e39-07.14",                       0x0080000, 0x2252c7c1, BRF_PRG | BRF_ESS }, //  5
	{ "e39-04.27",                       0x0400000, 0x6ee35e68, BRF_SND }, //  6
	{ "tt07",                            0x0000008, 0xccf2f332, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(gdarius, gdarius, coh1000t)
STD_ROM_FN(gdarius)

static const ZnRomLoad gdariusLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    6, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 gdariusInit()
{
	return ZnInit(gdariusLoad, ZN_TAITO_FX1B_2M);
}

struct BurnDriver BurnDrvGdarius = {
	"gdarius", "gdarius2", "coh1000t", NULL, "1997",
	"G-Darius (Ver 2.02O)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_HORSHOOT, 0,
	NULL, gdariusRomInfo, gdariusRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pZoomDIPInfo,
	gdariusInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// G-Darius (Ver 2.02A)

static struct BurnRomInfo gdariusuRomDesc[] = {
	{ "e39-08.ic4",                      0x0100000, 0x835049db, BRF_PRG | BRF_ESS }, //  0
	{ "e39-10.ic3",                      0x0100000, 0x6ba4d941, BRF_PRG | BRF_ESS }, //  1
	{ "e39-01.1",                        0x0400000, 0xbdaaa251, BRF_PRG | BRF_ESS }, //  2
	{ "e39-02.2",                        0x0400000, 0xa47aab5d, BRF_PRG | BRF_ESS }, //  3
	{ "e39-03.12",                       0x0400000, 0xa883b6a5, BRF_PRG | BRF_ESS }, //  4
	{ "e39-07.14",                       0x0080000, 0x2252c7c1, BRF_PRG | BRF_ESS }, //  5
	{ "e39-04.27",                       0x0400000, 0x6ee35e68, BRF_SND }, //  6
	{ "tt07",                            0x0000008, 0xccf2f332, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(gdariusu, gdariusu, coh1000t)
STD_ROM_FN(gdariusu)

static const ZnRomLoad gdariusuLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    6, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 gdariusuInit()
{
	return ZnInit(gdariusuLoad, ZN_TAITO_FX1B_2M);
}

struct BurnDriver BurnDrvGdariusu = {
	"gdariusu", "gdarius2", "coh1000t", NULL, "1997",
	"G-Darius (Ver 2.02A)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_HORSHOOT, 0,
	NULL, gdariusuRomInfo, gdariusuRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pZoomDIPInfo,
	gdariusuInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// G-Darius (Ver 2.01J)

static struct BurnRomInfo gdariusjRomDesc[] = {
	{ "e39-06.4",                        0x0100000, 0x2980c30d, BRF_PRG | BRF_ESS }, //  0
	{ "e39-05.3",                        0x0100000, 0x750e5b13, BRF_PRG | BRF_ESS }, //  1
	{ "e39-01.1",                        0x0400000, 0xbdaaa251, BRF_PRG | BRF_ESS }, //  2
	{ "e39-02.2",                        0x0400000, 0xa47aab5d, BRF_PRG | BRF_ESS }, //  3
	{ "e39-03.12",                       0x0400000, 0xa883b6a5, BRF_PRG | BRF_ESS }, //  4
	{ "e39-07.14",                       0x0080000, 0x2252c7c1, BRF_PRG | BRF_ESS }, //  5
	{ "e39-04.27",                       0x0400000, 0x6ee35e68, BRF_SND }, //  6
	{ "tt07",                            0x0000008, 0xccf2f332, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(gdariusj, gdariusj, coh1000t)
STD_ROM_FN(gdariusj)

static const ZnRomLoad gdariusjLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    6, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 gdariusjInit()
{
	return ZnInit(gdariusjLoad, ZN_TAITO_FX1B_2M);
}

struct BurnDriver BurnDrvGdariusj = {
	"gdariusj", "gdarius2", "coh1000t", NULL, "1997",
	"G-Darius (Ver 2.01J)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_HORSHOOT, 0,
	NULL, gdariusjRomInfo, gdariusjRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pZoomDIPInfo,
	gdariusjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// G-Darius Ver.2 (Ver 2.03J)

static struct BurnRomInfo gdarius2RomDesc[] = {
	{ "e39-12.4",                        0x0100000, 0xb23266c3, BRF_PRG | BRF_ESS }, //  0
	{ "e39-11.3",                        0x0100000, 0x766f73df, BRF_PRG | BRF_ESS }, //  1
	{ "e39-01.1",                        0x0400000, 0xbdaaa251, BRF_PRG | BRF_ESS }, //  2
	{ "e39-02.2",                        0x0400000, 0xa47aab5d, BRF_PRG | BRF_ESS }, //  3
	{ "e39-03.12",                       0x0400000, 0xa883b6a5, BRF_PRG | BRF_ESS }, //  4
	{ "e39-07.14",                       0x0080000, 0x2252c7c1, BRF_PRG | BRF_ESS }, //  5
	{ "e39-04.27",                       0x0400000, 0x6ee35e68, BRF_SND }, //  6
	{ "tt07",                            0x0000008, 0xccf2f332, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(gdarius2, gdarius2, coh1000t)
STD_ROM_FN(gdarius2)

static const ZnRomLoad gdarius2Load[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_MN10200, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_ZSG2,   Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_MN10200, Z_LOAD,             0x0000000, 0x0080000 },
	{    6, ZR_ZSG2,   Z_LOAD,             0x0000000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 gdarius2Init()
{
	return ZnInit(gdarius2Load, ZN_TAITO_FX1B_2M);
}

struct BurnDriver BurnDrvGdarius2 = {
	"gdarius2", NULL, "coh1000t", NULL, "1997",
	"G-Darius Ver.2 (Ver 2.03J)\0", NULL, "Taito", "Taito FX-1B",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_HORSHOOT, 0,
	NULL, gdarius2RomInfo, gdarius2RomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pZoomDIPInfo,
	gdarius2Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// NBA Jam Extreme (ver. 1.10I)

static struct BurnRomInfo nbajamexRomDesc[] = {
	{ "nba_jam_110i_odd_cs_cc48.u36",    0x0100000, 0x533041e7, BRF_PRG | BRF_ESS }, //  0
	{ "nba_jam_110i_even_cs_9567.u35",   0x0100000, 0x63d7f15d, BRF_PRG | BRF_ESS }, //  1
	{ "nba0o.u28",                       0x0200000, 0xbe13c5af, BRF_PRG | BRF_ESS }, //  2
	{ "nba0e.u41",                       0x0200000, 0x077f4355, BRF_PRG | BRF_ESS }, //  3
	{ "nba1o.u29",                       0x0200000, 0x3650e85b, BRF_PRG | BRF_ESS }, //  4
	{ "nba1e.u42",                       0x0200000, 0xf1212cf9, BRF_PRG | BRF_ESS }, //  5
	{ "nba2o.u30",                       0x0200000, 0xccbb6125, BRF_PRG | BRF_ESS }, //  6
	{ "nba2e.u43",                       0x0200000, 0xc20ab628, BRF_PRG | BRF_ESS }, //  7
	{ "nba3o.u31",                       0x0200000, 0xd5238edf, BRF_PRG | BRF_ESS }, //  8
	{ "nba3e.u44",                       0x0200000, 0x07ba00a3, BRF_PRG | BRF_ESS }, //  9
	{ "nba4o.u3",                        0x0200000, 0x1cf16a34, BRF_PRG | BRF_ESS }, // 10
	{ "nba4e.u17",                       0x0200000, 0xb5977765, BRF_PRG | BRF_ESS }, // 11
	{ "nba5o.u4",                        0x0200000, 0x5272754b, BRF_PRG | BRF_ESS }, // 12
	{ "nba5e.u18",                       0x0200000, 0x0eb917da, BRF_PRG | BRF_ESS }, // 13
	{ "nba6o.u5",                        0x0200000, 0xb1dfb42e, BRF_PRG | BRF_ESS }, // 14
	{ "nba6e.u19",                       0x0200000, 0x6f17d8c1, BRF_PRG | BRF_ESS }, // 15
	{ "360snda1.u52",                    0x0080000, 0x36d8a628, BRF_PRG | BRF_ESS }, // 16
	{ "sound0.u48",                      0x0200000, 0x38873b67, BRF_SND }, // 17
	{ "sound1.u49",                      0x0200000, 0x57014589, BRF_SND }, // 18
	{ "ac02",                            0x0000008, 0x1412d475, BRF_PRG | BRF_ESS }, // 19
};

STDROMPICKEXT(nbajamex, nbajamex, coh1000a)
STD_ROM_FN(nbajamex)

static const ZnRomLoad nbajamexLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2000000 },
	{ 0x00, ZR_RAX,    Z_SIZE,             0x0000000, 0x0800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD16_BYTE,      0x0200001, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD16_BYTE,      0x0200000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD16_BYTE,      0x0600001, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD16_BYTE,      0x0600000, 0x0200000 },
	{    6, ZR_BANKED, Z_LOAD16_BYTE,      0x0a00001, 0x0200000 },
	{    7, ZR_BANKED, Z_LOAD16_BYTE,      0x0a00000, 0x0200000 },
	{    8, ZR_BANKED, Z_LOAD16_BYTE,      0x0e00001, 0x0200000 },
	{    9, ZR_BANKED, Z_LOAD16_BYTE,      0x0e00000, 0x0200000 },
	{   10, ZR_BANKED, Z_LOAD16_BYTE,      0x1200001, 0x0200000 },
	{   11, ZR_BANKED, Z_LOAD16_BYTE,      0x1200000, 0x0200000 },
	{   12, ZR_BANKED, Z_LOAD16_BYTE,      0x1600001, 0x0200000 },
	{   13, ZR_BANKED, Z_LOAD16_BYTE,      0x1600000, 0x0200000 },
	{   14, ZR_BANKED, Z_LOAD16_BYTE,      0x1a00001, 0x0200000 },
	{   15, ZR_BANKED, Z_LOAD16_BYTE,      0x1a00000, 0x0200000 },
	{   16, ZR_RAX,    Z_LOAD,             0x0000000, 0x0080000 },
	{   17, ZR_RAX,    Z_LOAD,             0x0400000, 0x0200000 },
	{   18, ZR_RAX,    Z_LOAD,             0x0600000, 0x0200000 },
	{   19, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 nbajamexInit()
{
	return ZnInit(nbajamexLoad, ZN_ACCLAIM);
}

struct BurnDriver BurnDrvNbajamex = {
	"nbajamex", NULL, "coh1000a", NULL, "1996",
	"NBA Jam Extreme (ver. 1.10I)\0", NULL, "Acclaim", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 4, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, nbajamexRomInfo, nbajamexRomName, NULL, NULL, NULL, NULL, NbajamexInputInfo, NbajamexDIPInfo,
	nbajamexInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// NBA Jam Extreme (ver. 1.04)

static struct BurnRomInfo nbajamexaRomDesc[] = {
	{ "360-mp-a1_odd_cs_e0fe.u36",       0x0100000, 0xc433e827, BRF_PRG | BRF_ESS }, //  0
	{ "360-mp-a1_even_cs_295a.u35",      0x0100000, 0xd8f5b2f7, BRF_PRG | BRF_ESS }, //  1
	{ "nba0o.u28",                       0x0200000, 0xbe13c5af, BRF_PRG | BRF_ESS }, //  2
	{ "nba0e.u41",                       0x0200000, 0x077f4355, BRF_PRG | BRF_ESS }, //  3
	{ "nba1o.u29",                       0x0200000, 0x3650e85b, BRF_PRG | BRF_ESS }, //  4
	{ "nba1e.u42",                       0x0200000, 0xf1212cf9, BRF_PRG | BRF_ESS }, //  5
	{ "nba2o.u30",                       0x0200000, 0xccbb6125, BRF_PRG | BRF_ESS }, //  6
	{ "nba2e.u43",                       0x0200000, 0xc20ab628, BRF_PRG | BRF_ESS }, //  7
	{ "nba3o.u31",                       0x0200000, 0xd5238edf, BRF_PRG | BRF_ESS }, //  8
	{ "nba3e.u44",                       0x0200000, 0x07ba00a3, BRF_PRG | BRF_ESS }, //  9
	{ "nba4o.u3",                        0x0200000, 0x1cf16a34, BRF_PRG | BRF_ESS }, // 10
	{ "nba4e.u17",                       0x0200000, 0xb5977765, BRF_PRG | BRF_ESS }, // 11
	{ "nba5o.u4",                        0x0200000, 0x5272754b, BRF_PRG | BRF_ESS }, // 12
	{ "nba5e.u18",                       0x0200000, 0x0eb917da, BRF_PRG | BRF_ESS }, // 13
	{ "nba6o.u5",                        0x0200000, 0xb1dfb42e, BRF_PRG | BRF_ESS }, // 14
	{ "nba6e.u19",                       0x0200000, 0x6f17d8c1, BRF_PRG | BRF_ESS }, // 15
	{ "360snda1.u52",                    0x0080000, 0x36d8a628, BRF_PRG | BRF_ESS }, // 16
	{ "sound0.u48",                      0x0200000, 0x38873b67, BRF_SND }, // 17
	{ "sound1.u49",                      0x0200000, 0x57014589, BRF_SND }, // 18
	{ "ac02",                            0x0000008, 0x1412d475, BRF_PRG | BRF_ESS }, // 19
};

STDROMPICKEXT(nbajamexa, nbajamexa, coh1000a)
STD_ROM_FN(nbajamexa)

static const ZnRomLoad nbajamexaLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2000000 },
	{ 0x00, ZR_RAX,    Z_SIZE,             0x0000000, 0x0800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD16_BYTE,      0x0200001, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD16_BYTE,      0x0200000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD16_BYTE,      0x0600001, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD16_BYTE,      0x0600000, 0x0200000 },
	{    6, ZR_BANKED, Z_LOAD16_BYTE,      0x0a00001, 0x0200000 },
	{    7, ZR_BANKED, Z_LOAD16_BYTE,      0x0a00000, 0x0200000 },
	{    8, ZR_BANKED, Z_LOAD16_BYTE,      0x0e00001, 0x0200000 },
	{    9, ZR_BANKED, Z_LOAD16_BYTE,      0x0e00000, 0x0200000 },
	{   10, ZR_BANKED, Z_LOAD16_BYTE,      0x1200001, 0x0200000 },
	{   11, ZR_BANKED, Z_LOAD16_BYTE,      0x1200000, 0x0200000 },
	{   12, ZR_BANKED, Z_LOAD16_BYTE,      0x1600001, 0x0200000 },
	{   13, ZR_BANKED, Z_LOAD16_BYTE,      0x1600000, 0x0200000 },
	{   14, ZR_BANKED, Z_LOAD16_BYTE,      0x1a00001, 0x0200000 },
	{   15, ZR_BANKED, Z_LOAD16_BYTE,      0x1a00000, 0x0200000 },
	{   16, ZR_RAX,    Z_LOAD,             0x0000000, 0x0080000 },
	{   17, ZR_RAX,    Z_LOAD,             0x0400000, 0x0200000 },
	{   18, ZR_RAX,    Z_LOAD,             0x0600000, 0x0200000 },
	{   19, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 nbajamexaInit()
{
	return ZnInit(nbajamexaLoad, ZN_ACCLAIM);
}

struct BurnDriver BurnDrvNbajamexa = {
	"nbajamexa", "nbajamex", "coh1000a", NULL, "1996",
	"NBA Jam Extreme (ver. 1.04)\0", NULL, "Acclaim", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 4, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, nbajamexaRomInfo, nbajamexaRomName, NULL, NULL, NULL, NULL, NbajamexInputInfo, NbajamexDIPInfo,
	nbajamexaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Judge Dredd (Rev C Dec. 17 1997)

static struct BurnRomInfo jdreddRomDesc[] = {
	{ "9e54_01-16-98_1566_u_36.u36",     0x0020000, 0x37addbf9, BRF_PRG | BRF_ESS }, //  0
	{ "79d3_01-16-98_1565_u_35.u35",     0x0020000, 0xc1e17191, BRF_PRG | BRF_ESS }, //  1
	{ "ac02",                            0x0000008, 0x1412d475, BRF_PRG | BRF_ESS }, //  2
};

STDROMPICKEXT(jdredd, jdredd, coh1000a)
STD_ROM_FN(jdredd)

static struct BurnHDDInfo jdreddHDDDesc[] = {
	{ "jdreddc", "eee205f83e5f590f8baf36452c873d7063156bd0" }
};

STD_HDD_PICK(jdredd)
STD_HDD_FN(jdredd)

static const ZnRomLoad jdreddLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x0200000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0020000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0020000 },
	{    2, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 jdreddInit()
{
	return ZnInit(jdreddLoad, ZN_JDREDD);
}

struct BurnDriver BurnDrvJdredd = {
	"jdredd", NULL, "coh1000a", NULL, "1996",
	"Judge Dredd (Rev C Dec. 17 1997)\0", NULL, "Acclaim", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, jdreddRomInfo, jdreddRomName, jdreddHDDInfo, jdreddHDDName, NULL, NULL, JdreddInputInfo, JdreddDIPInfo,
	jdreddInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Atari / Time Warner ZN-1

static struct BurnRomInfo coh1000wRomDesc[] = {
	{ "msm27c402zb.ic353",       0x080000, 0x45e8a4b4, BRF_BIOS | BRF_ESS }, // 0x80 BIOS
	{ "tw01.ic652",              0x000008, 0x1cac067e, BRF_BIOS | BRF_ESS }, // 0x81 CAT702 key
};

STD_ROM_PICK(coh1000w)
STD_ROM_FN(coh1000w)

struct BurnDriver BurnDrvCoh1000w = {
	"coh1000w", NULL, NULL, NULL, "1995",
	"Time Warner ZN-1\0", "BIOS only", "Atari", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh1000wRomInfo, coh1000wRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};


// Primal Rage II (Test Version 0.36a)

static struct BurnRomInfo primrag2RomDesc[] = {
	{ "pr2_036.u16",                     0x0080000, 0x3ee39e4f, BRF_PRG | BRF_ESS }, //  0
	{ "pr2_036.u14",                     0x0080000, 0xc86450cd, BRF_PRG | BRF_ESS }, //  1
	{ "pr2_036.u17",                     0x0080000, 0x3681516c, BRF_PRG | BRF_ESS }, //  2
	{ "pr2_036.u15",                     0x0080000, 0x4b24bd54, BRF_PRG | BRF_ESS }, //  3
	{ "at28c16",                         0x0000800, 0x62c21283, BRF_PRG | BRF_ESS }, //  4
	{ "tw02",                            0x0000008, 0x583e8e1c, BRF_PRG | BRF_ESS }, //  5
};

STDROMPICKEXT(primrag2, primrag2, coh1000w)
STD_ROM_FN(primrag2)

static struct BurnHDDInfo primrag2HDDDesc[] = {
	{ "primrag2", "bc615068ddf4fd967f770ee01c02f285c052c4c5" }
};

STD_HDD_PICK(primrag2)
STD_HDD_FN(primrag2)

static const ZnRomLoad primrag2Load[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x0200000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD16_BYTE,      0x0100001, 0x0080000 },
	{    3, ZR_BANKED, Z_LOAD16_BYTE,      0x0100000, 0x0080000 },
	{    4, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{    5, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 primrag2Init()
{
	return ZnInit(primrag2Load, ZN_TW);
}

struct BurnDriver BurnDrvPrimrag2 = {
	"primrag2", NULL, "coh1000w", NULL, "1997",
	"Primal Rage II (Test Version 0.36a)\0", NULL, "Atari", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_PROTOTYPE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, primrag2RomInfo, primrag2RomName, primrag2HDDInfo, primrag2HDDName, NULL, NULL, Primrag2InputInfo, Primrag2DIPInfo,
	primrag2Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Heaven's Gate

static struct BurnRomInfo hvnsgateRomDesc[] = {
	{ "athg-01b.18",                     0x0080000, 0xe820136f, BRF_PRG | BRF_ESS }, //  0
	{ "athg-02b.17",                     0x0080000, 0x11bfa89b, BRF_PRG | BRF_ESS }, //  1
	{ "athg-07.027",                     0x0400000, 0x46411f67, BRF_PRG | BRF_ESS }, //  2
	{ "athg-08.028",                     0x0400000, 0x85289345, BRF_PRG | BRF_ESS }, //  3
	{ "athg-09.210",                     0x0400000, 0x19e558b5, BRF_PRG | BRF_ESS }, //  4
	{ "athg-10.029",                     0x0400000, 0x748f936e, BRF_PRG | BRF_ESS }, //  5
	{ "athg-11.215",                     0x0200000, 0xac8e53bd, BRF_PRG | BRF_ESS }, //  6
	{ "athg-04.21",                      0x0020000, 0x18523e85, BRF_PRG | BRF_ESS }, //  7
	{ "athg-03.22",                      0x0020000, 0x7eef7e68, BRF_PRG | BRF_ESS }, //  8
	{ "athg-05.4136",                    0x0200000, 0x74469a15, BRF_SND }, //  9
	{ "athg-06.4134",                    0x0200000, 0x443ade73, BRF_SND }, // 10
	{ "at02",                            0x0000008, 0x55fe469e, BRF_PRG | BRF_ESS }, // 11
};

STDROMPICKEXT(hvnsgate, hvnsgate, coh1001l)
STD_ROM_FN(hvnsgate)

static const ZnRomLoad hvnsgateLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_YMZ,    Z_SIZE,             0x0000000, 0x0800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0100000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0500000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0900000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0d00000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1100000, 0x0200000 },
	{    7, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0020000 },
	{ 0xff, ZR_YMZ,    Z_FILL,             0x0000000, 0x0400000 },
	{    9, ZR_YMZ,    Z_LOAD,             0x0400000, 0x0200000 },
	{   10, ZR_YMZ,    Z_LOAD,             0x0600000, 0x0200000 },
	{   11, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 hvnsgateInit()
{
	return ZnInit(hvnsgateLoad, ZN_ATLUS);
}

struct BurnDriver BurnDrvHvnsgate = {
	"hvnsgate", NULL, "coh1001l", NULL, "1996",
	"Heaven's Gate\0", NULL, "Racdym / Atlus", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, hvnsgateRomInfo, hvnsgateRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	hvnsgateInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Aero Fighters Special (USA)

static struct BurnRomInfo aerofgtsRomDesc[] = {
	{ "1-8_prog0_usa_aa9e.ic5",          0x0080000, 0xd15a4904, BRF_PRG | BRF_ESS }, //  0
	{ "1-8_prog1_usa_0a1e.ic6",          0x0080000, 0xd6625176, BRF_PRG | BRF_ESS }, //  1
	{ "1-8_prog2_usa_c4b3.ic7",          0x0080000, 0xdf5ba2f7, BRF_PRG | BRF_ESS }, //  2
	{ "1-8_prog3_usa_e1d8.ic8",          0x0080000, 0x8711574a, BRF_PRG | BRF_ESS }, //  3
	{ "1-8_prog4_usa_9127.ic9",          0x0080000, 0x670d9b27, BRF_PRG | BRF_ESS }, //  4
	{ "ic11.bin",                        0x0400000, 0xa93f6fee, BRF_PRG | BRF_ESS }, //  5
	{ "ic12.bin",                        0x0400000, 0x9f584ef7, BRF_PRG | BRF_ESS }, //  6
	{ "ic13.bin",                        0x0400000, 0x652e9c78, BRF_PRG | BRF_ESS }, //  7
	{ "ic14.bin",                        0x0400000, 0xc4ef1424, BRF_PRG | BRF_ESS }, //  8
	{ "ic15.bin",                        0x0400000, 0x2551d816, BRF_PRG | BRF_ESS }, //  9
	{ "ic16.bin",                        0x0400000, 0x21b401bc, BRF_PRG | BRF_ESS }, // 10
	{ "kn02",                            0x0000008, 0x0d2001b4, BRF_PRG | BRF_ESS }, // 11
};

STDROMPICKEXT(aerofgts, aerofgts, coh1002v)
STD_ROM_FN(aerofgts)

static const ZnRomLoad aerofgtsLoad[] = {
	{ 0x00, ZR_FIXED,  Z_SIZE,             0x0000000, 0x0280000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_FIXED,  Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_FIXED,  Z_LOAD,             0x0080000, 0x0080000 },
	{    2, ZR_FIXED,  Z_LOAD,             0x0100000, 0x0080000 },
	{    3, ZR_FIXED,  Z_LOAD,             0x0180000, 0x0080000 },
	{    4, ZR_FIXED,  Z_LOAD,             0x0200000, 0x0080000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{   10, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{   11, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 aerofgtsInit()
{
	return ZnInit(aerofgtsLoad, ZN_VISCO);
}

struct BurnDriver BurnDrvAerofgts = {
	"aerofgts", NULL, "coh1002v", NULL, "1996",
	"Aero Fighters Special (USA)\0", NULL, "McO'River, Inc.", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, FBF_SONICWI,
	NULL, aerofgtsRomInfo, aerofgtsRomName, NULL, NULL, NULL, NULL, AerofgtsInputInfo, AerofgtsDIPInfo,
	aerofgtsInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};


// Aero Fighters Special (Taiwan)

static struct BurnRomInfo aerofgtstRomDesc[] = {
	{ "vs.ic5",                          0x0080000, 0x453dd514, BRF_PRG | BRF_ESS }, //  0
	{ "vs.ic6",                          0x0080000, 0x24257295, BRF_PRG | BRF_ESS }, //  1
	{ "vs.ic7",                          0x0080000, 0xdf5ba2f7, BRF_PRG | BRF_ESS }, //  2
	{ "vs.ic8",                          0x0080000, 0xdf638f92, BRF_PRG | BRF_ESS }, //  3
	{ "vs.ic9",                          0x0080000, 0x1294aa24, BRF_PRG | BRF_ESS }, //  4
	{ "ic11.bin",                        0x0400000, 0xa93f6fee, BRF_PRG | BRF_ESS }, //  5
	{ "ic12.bin",                        0x0400000, 0x9f584ef7, BRF_PRG | BRF_ESS }, //  6
	{ "ic13.bin",                        0x0400000, 0x652e9c78, BRF_PRG | BRF_ESS }, //  7
	{ "ic14.bin",                        0x0400000, 0xc4ef1424, BRF_PRG | BRF_ESS }, //  8
	{ "ic15.bin",                        0x0400000, 0x2551d816, BRF_PRG | BRF_ESS }, //  9
	{ "ic16.bin",                        0x0400000, 0x21b401bc, BRF_PRG | BRF_ESS }, // 10
	{ "kn02",                            0x0000008, 0x0d2001b4, BRF_PRG | BRF_ESS }, // 11
};

STDROMPICKEXT(aerofgtst, aerofgtst, coh1002v)
STD_ROM_FN(aerofgtst)

static const ZnRomLoad aerofgtstLoad[] = {
	{ 0x00, ZR_FIXED,  Z_SIZE,             0x0000000, 0x0280000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_FIXED,  Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_FIXED,  Z_LOAD,             0x0080000, 0x0080000 },
	{    2, ZR_FIXED,  Z_LOAD,             0x0100000, 0x0080000 },
	{    3, ZR_FIXED,  Z_LOAD,             0x0180000, 0x0080000 },
	{    4, ZR_FIXED,  Z_LOAD,             0x0200000, 0x0080000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{   10, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{   11, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 aerofgtstInit()
{
	return ZnInit(aerofgtstLoad, ZN_VISCO);
}

struct BurnDriver BurnDrvAerofgtst = {
	"aerofgtst", "aerofgts", "coh1002v", NULL, "1996",
	"Aero Fighters Special (Taiwan)\0", NULL, "Video System Co.", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, FBF_SONICWI,
	NULL, aerofgtstRomInfo, aerofgtstRomName, NULL, NULL, NULL, NULL, AerofgtsInputInfo, AerofgtsDIPInfo,
	aerofgtstInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};


// Sonic Wings Limited (Japan)

static struct BurnRomInfo sncwgltdRomDesc[] = {
	{ "ic5.bin",                         0x0080000, 0x458f14aa, BRF_PRG | BRF_ESS }, //  0
	{ "ic6.bin",                         0x0080000, 0x8233dd1e, BRF_PRG | BRF_ESS }, //  1
	{ "ic7.bin",                         0x0080000, 0xdf5ba2f7, BRF_PRG | BRF_ESS }, //  2
	{ "ic8.bin",                         0x0080000, 0xe8145f2b, BRF_PRG | BRF_ESS }, //  3
	{ "ic9.bin",                         0x0080000, 0x605c9370, BRF_PRG | BRF_ESS }, //  4
	{ "ic11.bin",                        0x0400000, 0xa93f6fee, BRF_PRG | BRF_ESS }, //  5
	{ "ic12.bin",                        0x0400000, 0x9f584ef7, BRF_PRG | BRF_ESS }, //  6
	{ "ic13.bin",                        0x0400000, 0x652e9c78, BRF_PRG | BRF_ESS }, //  7
	{ "ic14.bin",                        0x0400000, 0xc4ef1424, BRF_PRG | BRF_ESS }, //  8
	{ "ic15.bin",                        0x0400000, 0x2551d816, BRF_PRG | BRF_ESS }, //  9
	{ "ic16.bin",                        0x0400000, 0x21b401bc, BRF_PRG | BRF_ESS }, // 10
	{ "kn02",                            0x0000008, 0x0d2001b4, BRF_PRG | BRF_ESS }, // 11
};

STDROMPICKEXT(sncwgltd, sncwgltd, coh1002v)
STD_ROM_FN(sncwgltd)

static const ZnRomLoad sncwgltdLoad[] = {
	{ 0x00, ZR_FIXED,  Z_SIZE,             0x0000000, 0x0280000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_FIXED,  Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_FIXED,  Z_LOAD,             0x0080000, 0x0080000 },
	{    2, ZR_FIXED,  Z_LOAD,             0x0100000, 0x0080000 },
	{    3, ZR_FIXED,  Z_LOAD,             0x0180000, 0x0080000 },
	{    4, ZR_FIXED,  Z_LOAD,             0x0200000, 0x0080000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{   10, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{   11, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sncwgltdInit()
{
	return ZnInit(sncwgltdLoad, ZN_VISCO);
}

struct BurnDriver BurnDrvSncwgltd = {
	"sncwgltd", "aerofgts", "coh1002v", NULL, "1996",
	"Sonic Wings Limited (Japan)\0", NULL, "Video System Co.", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, FBF_SONICWI,
	NULL, sncwgltdRomInfo, sncwgltdRomName, NULL, NULL, NULL, NULL, AerofgtsInputInfo, AerofgtsDIPInfo,
	sncwgltdInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};


// Beastorizer (USA, Sep 22 1997)

static struct BurnRomInfo beastrzrRomDesc[] = {
	{ "b.roar_u0213.u0213",              0x0080000, 0x2c586534, BRF_PRG | BRF_ESS }, //  0
	{ "b.roar_u0212.u0212",              0x0080000, 0x1c85d7fb, BRF_PRG | BRF_ESS }, //  1
	{ "b.roar_u0215.u0215",              0x0080000, 0x31c8e055, BRF_PRG | BRF_ESS }, //  2
	{ "b.roar_u0214.u0214",              0x0080000, 0x1cdc450a, BRF_PRG | BRF_ESS }, //  3
	{ "8ing_ra-b.roar_rom-1.u0217",      0x0400000, 0x11f1ba36, BRF_PRG | BRF_ESS }, //  4
	{ "8ing_ra-b.roar_rom-2.u0216",      0x0400000, 0xd46d46b7, BRF_PRG | BRF_ESS }, //  5
	{ "b.roar_u046.u046",                0x0040000, 0xd4bb261a, BRF_PRG | BRF_ESS }, //  6
	{ "b.roar_u042.u042",                0x0040000, 0x4d537f88, BRF_PRG | BRF_ESS }, //  7
	{ "8ing_ra-b.roar_rom-3.u0326",      0x0400000, 0xb74cc4d1, BRF_SND }, //  8
	{ "et02",                            0x0000008, 0x187ce61a, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(beastrzr, beastrzr, coh1002e)
STD_ROM_FN(beastrzr)

static const ZnRomLoad beastrzrLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD16_BYTE,      0x0100001, 0x0080000 },
	{    3, ZR_BANKED, Z_LOAD16_BYTE,      0x0100000, 0x0080000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0040000 },
	{    7, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0040000 },
	{    8, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 beastrzrInit()
{
	return ZnInit(beastrzrLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBeastrzr = {
	"beastrzr", NULL, "coh1002e", NULL, "1997",
	"Beastorizer (USA, Sep 22 1997)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, beastrzrRomInfo, beastrzrRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	beastrzrInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Beastorizer (USA, Jun 21 1997)

static struct BurnRomInfo beastrzraRomDesc[] = {
	{ "b.roar_u0213.u0213",              0x0080000, 0x5c3ca4d3, BRF_PRG | BRF_ESS }, //  0
	{ "b.roar_u0212.u0212",              0x0080000, 0x45f1269b, BRF_PRG | BRF_ESS }, //  1
	{ "b.roar_u0215.u0215",              0x0080000, 0x31c8e055, BRF_PRG | BRF_ESS }, //  2
	{ "b.roar_u0214.u0214",              0x0080000, 0x1cdc450a, BRF_PRG | BRF_ESS }, //  3
	{ "8ing_ra-b.roar_rom-1.u0217",      0x0400000, 0x11f1ba36, BRF_PRG | BRF_ESS }, //  4
	{ "8ing_ra-b.roar_rom-2.u0216",      0x0400000, 0xd46d46b7, BRF_PRG | BRF_ESS }, //  5
	{ "b.roar_u046.u046",                0x0040000, 0xd4bb261a, BRF_PRG | BRF_ESS }, //  6
	{ "b.roar_u042.u042",                0x0040000, 0x4d537f88, BRF_PRG | BRF_ESS }, //  7
	{ "8ing_ra-b.roar_rom-3.u0326",      0x0400000, 0xb74cc4d1, BRF_SND }, //  8
	{ "et02",                            0x0000008, 0x187ce61a, BRF_PRG | BRF_ESS }, //  9
	{ "gal16v8b.u0219",                  0x0000114, 0x00000000, BRF_OPT | BRF_NODUMP }, // 10
};

STDROMPICKEXT(beastrzra, beastrzra, coh1002e)
STD_ROM_FN(beastrzra)

static const ZnRomLoad beastrzraLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD16_BYTE,      0x0100001, 0x0080000 },
	{    3, ZR_BANKED, Z_LOAD16_BYTE,      0x0100000, 0x0080000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0040000 },
	{    7, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0040000 },
	{    8, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 beastrzraInit()
{
	return ZnInit(beastrzraLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBeastrzra = {
	"beastrzra", "beastrzr", "coh1002e", NULL, "1997",
	"Beastorizer (USA, Jun 21 1997)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, beastrzraRomInfo, beastrzraRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	beastrzraInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Bloody Roar (Japan, Jun 21 1997)

static struct BurnRomInfo bldyroarRomDesc[] = {
	{ "b.roar_u0213.u0213",              0x0080000, 0x63769342, BRF_PRG | BRF_ESS }, //  0
	{ "b.roar_u0212.u0212",              0x0080000, 0x966b7169, BRF_PRG | BRF_ESS }, //  1
	{ "b.roar_u0215.u0215",              0x0080000, 0x31c8e055, BRF_PRG | BRF_ESS }, //  2
	{ "b.roar_u0214.u0214",              0x0080000, 0x1cdc450a, BRF_PRG | BRF_ESS }, //  3
	{ "8ing_ra-b.roar_rom-1.u0217",      0x0400000, 0x11f1ba36, BRF_PRG | BRF_ESS }, //  4
	{ "8ing_ra-b.roar_rom-2.u0216",      0x0400000, 0xd46d46b7, BRF_PRG | BRF_ESS }, //  5
	{ "b.roar_u046.u046",                0x0040000, 0xd4bb261a, BRF_PRG | BRF_ESS }, //  6
	{ "b.roar_u042.u042",                0x0040000, 0x4d537f88, BRF_PRG | BRF_ESS }, //  7
	{ "8ing_ra-b.roar_rom-3.u0326",      0x0400000, 0xb74cc4d1, BRF_SND }, //  8
	{ "et02",                            0x0000008, 0x187ce61a, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(bldyroar, bldyroar, coh1002e)
STD_ROM_FN(bldyroar)

static const ZnRomLoad bldyroarLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD16_BYTE,      0x0100001, 0x0080000 },
	{    3, ZR_BANKED, Z_LOAD16_BYTE,      0x0100000, 0x0080000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0040000 },
	{    7, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0040000 },
	{    8, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 bldyroarInit()
{
	return ZnInit(bldyroarLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBldyroar = {
	"bldyroar", "beastrzr", "coh1002e", NULL, "1997",
	"Bloody Roar (Japan, Jun 21 1997)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, bldyroarRomInfo, bldyroarRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	bldyroarInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Bloody Roar 2 (World)

static struct BurnRomInfo bldyror2RomDesc[] = {
	{ "flash0.021",                      0x0200000, 0xfa7602e1, BRF_PRG | BRF_ESS }, //  0
	{ "flash1.024",                      0x0200000, 0x03465a69, BRF_PRG | BRF_ESS }, //  1
	{ "rom-1a.028",                      0x0400000, 0x0e711461, BRF_PRG | BRF_ESS }, //  2
	{ "rom-1b.29",                       0x0400000, 0x0cf153f9, BRF_PRG | BRF_ESS }, //  3
	{ "rom-2a.026",                      0x0400000, 0xb71d955d, BRF_PRG | BRF_ESS }, //  4
	{ "rom-2b.210",                      0x0400000, 0x89959dde, BRF_PRG | BRF_ESS }, //  5
	{ "br2_u0412.412",                   0x0080000, 0xe254dd8a, BRF_PRG | BRF_ESS }, //  6
	{ "br2_u049.049",                    0x0080000, 0x10dc855b, BRF_PRG | BRF_ESS }, //  7
	{ "rom-3.336",                       0x0400000, 0xb74cc4d1, BRF_SND }, //  8
	{ "at28c16_world",                   0x0000800, 0x01b42397, BRF_PRG | BRF_ESS }, //  9
	{ "et03",                            0x0000008, 0x779b0bfd, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(bldyror2, bldyror2, coh1002e)
STD_ROM_FN(bldyror2)

static const ZnRomLoad bldyror2Load[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0100000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD,             0x0000000, 0x0200000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0200000, 0x0200000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    7, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    8, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    9, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 bldyror2Init()
{
	return ZnInit(bldyror2Load, ZN_RAIZING);
}

struct BurnDriver BurnDrvBldyror2 = {
	"bldyror2", NULL, "coh1002e", NULL, "1998",
	"Bloody Roar 2 (World)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, bldyror2RomInfo, bldyror2RomName, NULL, NULL, NULL, NULL, Bldyror2InputInfo, Bldyror2DIPInfo,
	bldyror2Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Bloody Roar 2 (USA)

static struct BurnRomInfo bldyror2uRomDesc[] = {
	{ "flash0.021",                      0x0200000, 0xfa7602e1, BRF_PRG | BRF_ESS }, //  0
	{ "flash1.024",                      0x0200000, 0x03465a69, BRF_PRG | BRF_ESS }, //  1
	{ "rom-1a.028",                      0x0400000, 0x0e711461, BRF_PRG | BRF_ESS }, //  2
	{ "rom-1b.29",                       0x0400000, 0x0cf153f9, BRF_PRG | BRF_ESS }, //  3
	{ "rom-2a.026",                      0x0400000, 0xb71d955d, BRF_PRG | BRF_ESS }, //  4
	{ "rom-2b.210",                      0x0400000, 0x89959dde, BRF_PRG | BRF_ESS }, //  5
	{ "br2_u0412.412",                   0x0080000, 0xe254dd8a, BRF_PRG | BRF_ESS }, //  6
	{ "br2_u049.049",                    0x0080000, 0x10dc855b, BRF_PRG | BRF_ESS }, //  7
	{ "rom-3.336",                       0x0400000, 0xb74cc4d1, BRF_SND }, //  8
	{ "at28c16_usa",                     0x0000800, 0xb78d6fc3, BRF_PRG | BRF_ESS }, //  9
	{ "et03",                            0x0000008, 0x779b0bfd, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(bldyror2u, bldyror2u, coh1002e)
STD_ROM_FN(bldyror2u)

static const ZnRomLoad bldyror2uLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0100000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD,             0x0000000, 0x0200000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0200000, 0x0200000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    7, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    8, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    9, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 bldyror2uInit()
{
	return ZnInit(bldyror2uLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBldyror2u = {
	"bldyror2u", "bldyror2", "coh1002e", NULL, "1998",
	"Bloody Roar 2 (USA)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, bldyror2uRomInfo, bldyror2uRomName, NULL, NULL, NULL, NULL, Bldyror2InputInfo, Bldyror2DIPInfo,
	bldyror2uInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Bloody Roar 2 (Asia)

static struct BurnRomInfo bldyror2aRomDesc[] = {
	{ "flash0.021",                      0x0200000, 0xfa7602e1, BRF_PRG | BRF_ESS }, //  0
	{ "flash1.024",                      0x0200000, 0x03465a69, BRF_PRG | BRF_ESS }, //  1
	{ "rom-1a.028",                      0x0400000, 0x0e711461, BRF_PRG | BRF_ESS }, //  2
	{ "rom-1b.29",                       0x0400000, 0x0cf153f9, BRF_PRG | BRF_ESS }, //  3
	{ "rom-2a.026",                      0x0400000, 0xb71d955d, BRF_PRG | BRF_ESS }, //  4
	{ "rom-2b.210",                      0x0400000, 0x89959dde, BRF_PRG | BRF_ESS }, //  5
	{ "br2_u0412.412",                   0x0080000, 0xe254dd8a, BRF_PRG | BRF_ESS }, //  6
	{ "br2_u049.049",                    0x0080000, 0x10dc855b, BRF_PRG | BRF_ESS }, //  7
	{ "rom-3.336",                       0x0400000, 0xb74cc4d1, BRF_SND }, //  8
	{ "at28c16_asia",                    0x0000800, 0xda8c1a64, BRF_PRG | BRF_ESS }, //  9
	{ "et03",                            0x0000008, 0x779b0bfd, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(bldyror2a, bldyror2a, coh1002e)
STD_ROM_FN(bldyror2a)

static const ZnRomLoad bldyror2aLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0100000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD,             0x0000000, 0x0200000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0200000, 0x0200000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    7, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    8, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    9, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 bldyror2aInit()
{
	return ZnInit(bldyror2aLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBldyror2a = {
	"bldyror2a", "bldyror2", "coh1002e", NULL, "1998",
	"Bloody Roar 2 (Asia)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, bldyror2aRomInfo, bldyror2aRomName, NULL, NULL, NULL, NULL, Bldyror2InputInfo, Bldyror2DIPInfo,
	bldyror2aInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Bloody Roar 2 (Japan)

static struct BurnRomInfo bldyror2jRomDesc[] = {
	{ "flash0.021",                      0x0200000, 0xfa7602e1, BRF_PRG | BRF_ESS }, //  0
	{ "flash1.024",                      0x0200000, 0x03465a69, BRF_PRG | BRF_ESS }, //  1
	{ "rom-1a.028",                      0x0400000, 0x0e711461, BRF_PRG | BRF_ESS }, //  2
	{ "rom-1b.29",                       0x0400000, 0x0cf153f9, BRF_PRG | BRF_ESS }, //  3
	{ "rom-2a.026",                      0x0400000, 0xb71d955d, BRF_PRG | BRF_ESS }, //  4
	{ "rom-2b.210",                      0x0400000, 0x89959dde, BRF_PRG | BRF_ESS }, //  5
	{ "br2_u0412.412",                   0x0080000, 0xe254dd8a, BRF_PRG | BRF_ESS }, //  6
	{ "br2_u049.049",                    0x0080000, 0x10dc855b, BRF_PRG | BRF_ESS }, //  7
	{ "rom-3.336",                       0x0400000, 0xb74cc4d1, BRF_SND }, //  8
	{ "at28c16_japan",                   0x0000800, 0x6cb55630, BRF_PRG | BRF_ESS }, //  9
	{ "et03",                            0x0000008, 0x779b0bfd, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(bldyror2j, bldyror2j, coh1002e)
STD_ROM_FN(bldyror2j)

static const ZnRomLoad bldyror2jLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0100000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD,             0x0000000, 0x0200000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0200000, 0x0200000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    7, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    8, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    9, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 bldyror2jInit()
{
	return ZnInit(bldyror2jLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBldyror2j = {
	"bldyror2j", "bldyror2", "coh1002e", NULL, "1998",
	"Bloody Roar 2 (Japan)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, bldyror2jRomInfo, bldyror2jRomName, NULL, NULL, NULL, NULL, Bldyror2InputInfo, Bldyror2DIPInfo,
	bldyror2jInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Rival Schools: United By Fate (Europe 971117)

static struct BurnRomInfo rvschoolRomDesc[] = {
	{ "jste_04.2h",                      0x0080000, 0x1567555a, BRF_PRG | BRF_ESS }, //  0
	{ "jst-05m.3h",                      0x0400000, 0x723372b8, BRF_PRG | BRF_ESS }, //  1
	{ "jst-06m.4h",                      0x0400000, 0x4248988e, BRF_PRG | BRF_ESS }, //  2
	{ "jst-07m.5h",                      0x0400000, 0xc84c5a16, BRF_PRG | BRF_ESS }, //  3
	{ "jst-08m.2k",                      0x0400000, 0x791b57f3, BRF_PRG | BRF_ESS }, //  4
	{ "jst-09m.3k",                      0x0400000, 0x6df42048, BRF_PRG | BRF_ESS }, //  5
	{ "jst-10m.4k",                      0x0400000, 0xd7e22769, BRF_PRG | BRF_ESS }, //  6
	{ "jst-11m.5k",                      0x0400000, 0x0a033ac5, BRF_PRG | BRF_ESS }, //  7
	{ "jst-12m.6k",                      0x0400000, 0x43bd2ddd, BRF_PRG | BRF_ESS }, //  8
	{ "jst-13m.7k",                      0x0400000, 0x6b443235, BRF_PRG | BRF_ESS }, //  9
	{ "jst_02.2e",                       0x0020000, 0x7809e2c3, BRF_PRG | BRF_ESS }, // 10
	{ "jst_03.3e",                       0x0020000, 0x860ff24d, BRF_PRG | BRF_ESS }, // 11
	{ "jst-01m.3b",                      0x0400000, 0x9a7c98f9, BRF_SND }, // 12
	{ "cp06",                            0x0000008, 0x99b22128, BRF_PRG | BRF_ESS }, // 13
};

STDROMPICKEXT(rvschool, rvschool, coh3002c)
STD_ROM_FN(rvschool)

static const ZnRomLoad rvschoolLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   10, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{   11, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{   12, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   13, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 rvschoolInit()
{
	return ZnInit(rvschoolLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvRvschool = {
	"rvschool", NULL, "coh3002c", NULL, "1997",
	"Rival Schools: United By Fate (Europe 971117)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, rvschoolRomInfo, rvschoolRomName, NULL, NULL, NULL, NULL, Capcom4bInputInfo, Capcom4bDIPInfo,
	rvschoolInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Rival Schools: United By Fate (USA 971117)

static struct BurnRomInfo rvschooluRomDesc[] = {
	{ "jstu_04.2h",                      0x0080000, 0xd83724ae, BRF_PRG | BRF_ESS }, //  0
	{ "jst-05m.3h",                      0x0400000, 0x723372b8, BRF_PRG | BRF_ESS }, //  1
	{ "jst-06m.4h",                      0x0400000, 0x4248988e, BRF_PRG | BRF_ESS }, //  2
	{ "jst-07m.5h",                      0x0400000, 0xc84c5a16, BRF_PRG | BRF_ESS }, //  3
	{ "jst-08m.2k",                      0x0400000, 0x791b57f3, BRF_PRG | BRF_ESS }, //  4
	{ "jst-09m.3k",                      0x0400000, 0x6df42048, BRF_PRG | BRF_ESS }, //  5
	{ "jst-10m.4k",                      0x0400000, 0xd7e22769, BRF_PRG | BRF_ESS }, //  6
	{ "jst-11m.5k",                      0x0400000, 0x0a033ac5, BRF_PRG | BRF_ESS }, //  7
	{ "jst-12m.6k",                      0x0400000, 0x43bd2ddd, BRF_PRG | BRF_ESS }, //  8
	{ "jst-13m.7k",                      0x0400000, 0x6b443235, BRF_PRG | BRF_ESS }, //  9
	{ "jst_02.2e",                       0x0020000, 0x7809e2c3, BRF_PRG | BRF_ESS }, // 10
	{ "jst_03.3e",                       0x0020000, 0x860ff24d, BRF_PRG | BRF_ESS }, // 11
	{ "jst-01m.3b",                      0x0400000, 0x9a7c98f9, BRF_SND }, // 12
	{ "cp06",                            0x0000008, 0x99b22128, BRF_PRG | BRF_ESS }, // 13
};

STDROMPICKEXT(rvschoolu, rvschoolu, coh3002c)
STD_ROM_FN(rvschoolu)

static const ZnRomLoad rvschooluLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   10, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{   11, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{   12, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   13, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 rvschooluInit()
{
	return ZnInit(rvschooluLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvRvschoolu = {
	"rvschoolu", "rvschool", "coh3002c", NULL, "1997",
	"Rival Schools: United By Fate (USA 971117)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, rvschooluRomInfo, rvschooluRomName, NULL, NULL, NULL, NULL, Capcom4bInputInfo, Capcom4bDIPInfo,
	rvschooluInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Rival Schools: United By Fate (Asia 971117)

static struct BurnRomInfo rvschoolaRomDesc[] = {
	{ "jsta_04.2h",                      0x0080000, 0x034b1011, BRF_PRG | BRF_ESS }, //  0
	{ "jst-05m.3h",                      0x0400000, 0x723372b8, BRF_PRG | BRF_ESS }, //  1
	{ "jst-06m.4h",                      0x0400000, 0x4248988e, BRF_PRG | BRF_ESS }, //  2
	{ "jst-07m.5h",                      0x0400000, 0xc84c5a16, BRF_PRG | BRF_ESS }, //  3
	{ "jst-08m.2k",                      0x0400000, 0x791b57f3, BRF_PRG | BRF_ESS }, //  4
	{ "jst-09m.3k",                      0x0400000, 0x6df42048, BRF_PRG | BRF_ESS }, //  5
	{ "jst-10m.4k",                      0x0400000, 0xd7e22769, BRF_PRG | BRF_ESS }, //  6
	{ "jst-11m.5k",                      0x0400000, 0x0a033ac5, BRF_PRG | BRF_ESS }, //  7
	{ "jst-12m.6k",                      0x0400000, 0x43bd2ddd, BRF_PRG | BRF_ESS }, //  8
	{ "jst-13m.7k",                      0x0400000, 0x6b443235, BRF_PRG | BRF_ESS }, //  9
	{ "jst_02.2e",                       0x0020000, 0x7809e2c3, BRF_PRG | BRF_ESS }, // 10
	{ "jst_03.3e",                       0x0020000, 0x860ff24d, BRF_PRG | BRF_ESS }, // 11
	{ "jst-01m.3b",                      0x0400000, 0x9a7c98f9, BRF_SND }, // 12
	{ "cp06",                            0x0000008, 0x99b22128, BRF_PRG | BRF_ESS }, // 13
};

STDROMPICKEXT(rvschoola, rvschoola, coh3002c)
STD_ROM_FN(rvschoola)

static const ZnRomLoad rvschoolaLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   10, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{   11, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{   12, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   13, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 rvschoolaInit()
{
	return ZnInit(rvschoolaLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvRvschoola = {
	"rvschoola", "rvschool", "coh3002c", NULL, "1997",
	"Rival Schools: United By Fate (Asia 971117)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, rvschoolaRomInfo, rvschoolaRomName, NULL, NULL, NULL, NULL, Capcom4bInputInfo, Capcom4bDIPInfo,
	rvschoolaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Shiritsu Justice Gakuen: Legion of Heroes (Japan 971216)

static struct BurnRomInfo jgakuenRomDesc[] = {
	{ "jstj_04a.2h",                     0x0080000, 0x91b36f38, BRF_PRG | BRF_ESS }, //  0
	{ "jst-05m.3h",                      0x0400000, 0x723372b8, BRF_PRG | BRF_ESS }, //  1
	{ "jst-06m.4h",                      0x0400000, 0x4248988e, BRF_PRG | BRF_ESS }, //  2
	{ "jst-07m.5h",                      0x0400000, 0xc84c5a16, BRF_PRG | BRF_ESS }, //  3
	{ "jst-08m.2k",                      0x0400000, 0x791b57f3, BRF_PRG | BRF_ESS }, //  4
	{ "jst-09m.3k",                      0x0400000, 0x6df42048, BRF_PRG | BRF_ESS }, //  5
	{ "jst-10m.4k",                      0x0400000, 0xd7e22769, BRF_PRG | BRF_ESS }, //  6
	{ "jst-11m.5k",                      0x0400000, 0x0a033ac5, BRF_PRG | BRF_ESS }, //  7
	{ "jst-12m.6k",                      0x0400000, 0x43bd2ddd, BRF_PRG | BRF_ESS }, //  8
	{ "jst-13m.7k",                      0x0400000, 0x6b443235, BRF_PRG | BRF_ESS }, //  9
	{ "jst_02.2e",                       0x0020000, 0x7809e2c3, BRF_PRG | BRF_ESS }, // 10
	{ "jst_03.3e",                       0x0020000, 0x860ff24d, BRF_PRG | BRF_ESS }, // 11
	{ "jst-01m.3b",                      0x0400000, 0x9a7c98f9, BRF_SND }, // 12
	{ "cp06",                            0x0000008, 0x99b22128, BRF_PRG | BRF_ESS }, // 13
};

STDROMPICKEXT(jgakuen, jgakuen, coh3002c)
STD_ROM_FN(jgakuen)

static const ZnRomLoad jgakuenLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   10, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{   11, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{   12, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   13, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 jgakuenInit()
{
	return ZnInit(jgakuenLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvJgakuen = {
	"jgakuen", "rvschool", "coh3002c", NULL, "1997",
	"Shiritsu Justice Gakuen: Legion of Heroes (Japan 971216)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, jgakuenRomInfo, jgakuenRomName, NULL, NULL, NULL, NULL, Capcom4bInputInfo, Capcom4bDIPInfo,
	jgakuenInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Shiritsu Justice Gakuen: Legion of Heroes (Japan 971117)

static struct BurnRomInfo jgakuen1RomDesc[] = {
	{ "jstj_04.2h",                      0x0080000, 0x28b8000a, BRF_PRG | BRF_ESS }, //  0
	{ "jst-05m.3h",                      0x0400000, 0x723372b8, BRF_PRG | BRF_ESS }, //  1
	{ "jst-06m.4h",                      0x0400000, 0x4248988e, BRF_PRG | BRF_ESS }, //  2
	{ "jst-07m.5h",                      0x0400000, 0xc84c5a16, BRF_PRG | BRF_ESS }, //  3
	{ "jst-08m.2k",                      0x0400000, 0x791b57f3, BRF_PRG | BRF_ESS }, //  4
	{ "jst-09m.3k",                      0x0400000, 0x6df42048, BRF_PRG | BRF_ESS }, //  5
	{ "jst-10m.4k",                      0x0400000, 0xd7e22769, BRF_PRG | BRF_ESS }, //  6
	{ "jst-11m.5k",                      0x0400000, 0x0a033ac5, BRF_PRG | BRF_ESS }, //  7
	{ "jst-12m.6k",                      0x0400000, 0x43bd2ddd, BRF_PRG | BRF_ESS }, //  8
	{ "jst-13m.7k",                      0x0400000, 0x6b443235, BRF_PRG | BRF_ESS }, //  9
	{ "jst_02.2e",                       0x0020000, 0x7809e2c3, BRF_PRG | BRF_ESS }, // 10
	{ "jst_03.3e",                       0x0020000, 0x860ff24d, BRF_PRG | BRF_ESS }, // 11
	{ "jst-01m.3b",                      0x0400000, 0x9a7c98f9, BRF_SND }, // 12
	{ "cp06",                            0x0000008, 0x99b22128, BRF_PRG | BRF_ESS }, // 13
};

STDROMPICKEXT(jgakuen1, jgakuen1, coh3002c)
STD_ROM_FN(jgakuen1)

static const ZnRomLoad jgakuen1Load[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   10, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{   11, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{   12, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   13, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 jgakuen1Init()
{
	return ZnInit(jgakuen1Load, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvJgakuen1 = {
	"jgakuen1", "rvschool", "coh3002c", NULL, "1997",
	"Shiritsu Justice Gakuen: Legion of Heroes (Japan 971117)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, jgakuen1RomInfo, jgakuen1RomName, NULL, NULL, NULL, NULL, Capcom4bInputInfo, Capcom4bDIPInfo,
	jgakuen1Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 (Europe 980312)

static struct BurnRomInfo sfex2RomDesc[] = {
	{ "ex2e_04.2h",                      0x0080000, 0x77e1622b, BRF_PRG | BRF_ESS }, //  0
	{ "ex2-05m.3h",                      0x0800000, 0x78726b17, BRF_PRG | BRF_ESS }, //  1
	{ "ex2-06m.4h",                      0x0800000, 0xbe1075ed, BRF_PRG | BRF_ESS }, //  2
	{ "ex2-07m.5h",                      0x0800000, 0x6496c6ed, BRF_PRG | BRF_ESS }, //  3
	{ "ex2-08m.2k",                      0x0800000, 0x3194132e, BRF_PRG | BRF_ESS }, //  4
	{ "ex2-09m.3k",                      0x0400000, 0x075ae585, BRF_PRG | BRF_ESS }, //  5
	{ "ex2_02.2e",                       0x0020000, 0x9489875e, BRF_PRG | BRF_ESS }, //  6
	{ "ex2-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  7
	{ "cp08",                            0x0000008, 0xa63d6fa6, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfex2, sfex2, coh3002c)
STD_ROM_FN(sfex2)

static const ZnRomLoad sfex2Load[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2Init()
{
	return ZnInit(sfex2Load, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2 = {
	"sfex2", NULL, "coh3002c", NULL, "1998",
	"Street Fighter EX2 (Europe 980312)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2RomInfo, sfex2RomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 (USA 980526)

static struct BurnRomInfo sfex2uRomDesc[] = {
	{ "ex2u_04a.2h",                     0x0080000, 0x8dc5317f, BRF_PRG | BRF_ESS }, //  0
	{ "ex2-05m.3h",                      0x0800000, 0x78726b17, BRF_PRG | BRF_ESS }, //  1
	{ "ex2-06m.4h",                      0x0800000, 0xbe1075ed, BRF_PRG | BRF_ESS }, //  2
	{ "ex2-07m.5h",                      0x0800000, 0x6496c6ed, BRF_PRG | BRF_ESS }, //  3
	{ "ex2-08m.2k",                      0x0800000, 0x3194132e, BRF_PRG | BRF_ESS }, //  4
	{ "ex2-09m.3k",                      0x0400000, 0x075ae585, BRF_PRG | BRF_ESS }, //  5
	{ "ex2_02.2e",                       0x0020000, 0x9489875e, BRF_PRG | BRF_ESS }, //  6
	{ "ex2-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  7
	{ "cp08",                            0x0000008, 0xa63d6fa6, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfex2u, sfex2u, coh3002c)
STD_ROM_FN(sfex2u)

static const ZnRomLoad sfex2uLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2uInit()
{
	return ZnInit(sfex2uLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2u = {
	"sfex2u", "sfex2", "coh3002c", NULL, "1998",
	"Street Fighter EX2 (USA 980526)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2uRomInfo, sfex2uRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2uInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 (USA 980312)

static struct BurnRomInfo sfex2u1RomDesc[] = {
	{ "ex2u_04.2h",                      0x0080000, 0xeb417c2c, BRF_PRG | BRF_ESS }, //  0
	{ "ex2-05m.3h",                      0x0800000, 0x78726b17, BRF_PRG | BRF_ESS }, //  1
	{ "ex2-06m.4h",                      0x0800000, 0xbe1075ed, BRF_PRG | BRF_ESS }, //  2
	{ "ex2-07m.5h",                      0x0800000, 0x6496c6ed, BRF_PRG | BRF_ESS }, //  3
	{ "ex2-08m.2k",                      0x0800000, 0x3194132e, BRF_PRG | BRF_ESS }, //  4
	{ "ex2-09m.3k",                      0x0400000, 0x075ae585, BRF_PRG | BRF_ESS }, //  5
	{ "ex2_02.2e",                       0x0020000, 0x9489875e, BRF_PRG | BRF_ESS }, //  6
	{ "ex2-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  7
	{ "cp08",                            0x0000008, 0xa63d6fa6, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfex2u1, sfex2u1, coh3002c)
STD_ROM_FN(sfex2u1)

static const ZnRomLoad sfex2u1Load[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2u1Init()
{
	return ZnInit(sfex2u1Load, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2u1 = {
	"sfex2u1", "sfex2", "coh3002c", NULL, "1998",
	"Street Fighter EX2 (USA 980312)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2u1RomInfo, sfex2u1RomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2u1Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 (Asia 980312)

static struct BurnRomInfo sfex2aRomDesc[] = {
	{ "ex2a_04.2h",                      0x0080000, 0xac9a872d, BRF_PRG | BRF_ESS }, //  0
	{ "ex2-05m.3h",                      0x0800000, 0x78726b17, BRF_PRG | BRF_ESS }, //  1
	{ "ex2-06m.4h",                      0x0800000, 0xbe1075ed, BRF_PRG | BRF_ESS }, //  2
	{ "ex2-07m.5h",                      0x0800000, 0x6496c6ed, BRF_PRG | BRF_ESS }, //  3
	{ "ex2-08m.2k",                      0x0800000, 0x3194132e, BRF_PRG | BRF_ESS }, //  4
	{ "ex2-09m.3k",                      0x0400000, 0x075ae585, BRF_PRG | BRF_ESS }, //  5
	{ "ex2_02.2e",                       0x0020000, 0x9489875e, BRF_PRG | BRF_ESS }, //  6
	{ "ex2-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  7
	{ "cp08",                            0x0000008, 0xa63d6fa6, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfex2a, sfex2a, coh3002c)
STD_ROM_FN(sfex2a)

static const ZnRomLoad sfex2aLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2aInit()
{
	return ZnInit(sfex2aLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2a = {
	"sfex2a", "sfex2", "coh3002c", NULL, "1998",
	"Street Fighter EX2 (Asia 980312)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2aRomInfo, sfex2aRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2aInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 (Hispanic 980312)

static struct BurnRomInfo sfex2hRomDesc[] = {
	{ "ex2h_04.2h",                      0x0080000, 0x68f2ef80, BRF_PRG | BRF_ESS }, //  0
	{ "ex2-05m.3h",                      0x0800000, 0x78726b17, BRF_PRG | BRF_ESS }, //  1
	{ "ex2-06m.4h",                      0x0800000, 0xbe1075ed, BRF_PRG | BRF_ESS }, //  2
	{ "ex2-07m.5h",                      0x0800000, 0x6496c6ed, BRF_PRG | BRF_ESS }, //  3
	{ "ex2-08m.2k",                      0x0800000, 0x3194132e, BRF_PRG | BRF_ESS }, //  4
	{ "ex2-09m.3k",                      0x0400000, 0x075ae585, BRF_PRG | BRF_ESS }, //  5
	{ "ex2_02.2e",                       0x0020000, 0x9489875e, BRF_PRG | BRF_ESS }, //  6
	{ "ex2-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  7
	{ "cp08",                            0x0000008, 0xa63d6fa6, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfex2h, sfex2h, coh3002c)
STD_ROM_FN(sfex2h)

static const ZnRomLoad sfex2hLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2hInit()
{
	return ZnInit(sfex2hLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2h = {
	"sfex2h", "sfex2", "coh3002c", NULL, "1998",
	"Street Fighter EX2 (Hispanic 980312)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2hRomInfo, sfex2hRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2hInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 (Japan 980312)

static struct BurnRomInfo sfex2jRomDesc[] = {
	{ "ex2j_04.2h",                      0x0080000, 0x5d603586, BRF_PRG | BRF_ESS }, //  0
	{ "ex2-05m.3h",                      0x0800000, 0x78726b17, BRF_PRG | BRF_ESS }, //  1
	{ "ex2-06m.4h",                      0x0800000, 0xbe1075ed, BRF_PRG | BRF_ESS }, //  2
	{ "ex2-07m.5h",                      0x0800000, 0x6496c6ed, BRF_PRG | BRF_ESS }, //  3
	{ "ex2-08m.2k",                      0x0800000, 0x3194132e, BRF_PRG | BRF_ESS }, //  4
	{ "ex2-09m.3k",                      0x0400000, 0x075ae585, BRF_PRG | BRF_ESS }, //  5
	{ "ex2_02.2e",                       0x0020000, 0x9489875e, BRF_PRG | BRF_ESS }, //  6
	{ "ex2-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  7
	{ "cp08",                            0x0000008, 0xa63d6fa6, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(sfex2j, sfex2j, coh3002c)
STD_ROM_FN(sfex2j)

static const ZnRomLoad sfex2jLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2jInit()
{
	return ZnInit(sfex2jLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2j = {
	"sfex2j", "sfex2", "coh3002c", NULL, "1998",
	"Street Fighter EX2 (Japan 980312)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2jRomInfo, sfex2jRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2jInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Plasma Sword: Nightmare of Bilstein (USA 980316)

static struct BurnRomInfo plsmaswdRomDesc[] = {
	{ "sg2u_04.2h",                      0x0080000, 0x154187c0, BRF_PRG | BRF_ESS }, //  0
	{ "sg2-05m.3h",                      0x0800000, 0xf1759236, BRF_PRG | BRF_ESS }, //  1
	{ "sg2-06m.4h",                      0x0800000, 0x33de4f72, BRF_PRG | BRF_ESS }, //  2
	{ "sg2-07m.5h",                      0x0800000, 0x72f724ba, BRF_PRG | BRF_ESS }, //  3
	{ "sg2-08m.2k",                      0x0800000, 0x9e169eee, BRF_PRG | BRF_ESS }, //  4
	{ "sg2-09m.3k",                      0x0400000, 0x33f73d4c, BRF_PRG | BRF_ESS }, //  5
	{ "sg2_02.2e",                       0x0020000, 0x415ee138, BRF_PRG | BRF_ESS }, //  6
	{ "sg2_03.3e",                       0x0020000, 0x43806735, BRF_PRG | BRF_ESS }, //  7
	{ "sg2-01m.3a",                      0x0400000, 0x643ea27b, BRF_SND }, //  8
	{ "cp07",                            0x0000008, 0x4c1acdc2, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(plsmaswd, plsmaswd, coh3002c)
STD_ROM_FN(plsmaswd)

static const ZnRomLoad plsmaswdLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 plsmaswdInit()
{
	return ZnInit(plsmaswdLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvPlsmaswd = {
	"plsmaswd", NULL, "coh3002c", NULL, "1998",
	"Plasma Sword: Nightmare of Bilstein (USA 980316)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, plsmaswdRomInfo, plsmaswdRomName, NULL, NULL, NULL, NULL, PlsmaswdInputInfo, PlsmaswdDIPInfo,
	plsmaswdInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Plasma Sword: Nightmare of Bilstein (Asia 980316)

static struct BurnRomInfo plsmaswdaRomDesc[] = {
	{ "sg2a_04.2h",                      0x0080000, 0x66e5dada, BRF_PRG | BRF_ESS }, //  0
	{ "sg2-05m.3h",                      0x0800000, 0xf1759236, BRF_PRG | BRF_ESS }, //  1
	{ "sg2-06m.4h",                      0x0800000, 0x33de4f72, BRF_PRG | BRF_ESS }, //  2
	{ "sg2-07m.5h",                      0x0800000, 0x72f724ba, BRF_PRG | BRF_ESS }, //  3
	{ "sg2-08m.2k",                      0x0800000, 0x9e169eee, BRF_PRG | BRF_ESS }, //  4
	{ "sg2-09m.3k",                      0x0400000, 0x33f73d4c, BRF_PRG | BRF_ESS }, //  5
	{ "sg2_02.2e",                       0x0020000, 0x415ee138, BRF_PRG | BRF_ESS }, //  6
	{ "sg2_03.3e",                       0x0020000, 0x43806735, BRF_PRG | BRF_ESS }, //  7
	{ "sg2-01m.3a",                      0x0400000, 0x643ea27b, BRF_SND }, //  8
	{ "cp07",                            0x0000008, 0x4c1acdc2, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(plsmaswda, plsmaswda, coh3002c)
STD_ROM_FN(plsmaswda)

static const ZnRomLoad plsmaswdaLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 plsmaswdaInit()
{
	return ZnInit(plsmaswdaLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvPlsmaswda = {
	"plsmaswda", "plsmaswd", "coh3002c", NULL, "1998",
	"Plasma Sword: Nightmare of Bilstein (Asia 980316)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, plsmaswdaRomInfo, plsmaswdaRomName, NULL, NULL, NULL, NULL, PlsmaswdInputInfo, PlsmaswdDIPInfo,
	plsmaswdaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Star Gladiator 2: Nightmare of Bilstein (Japan 980316)

static struct BurnRomInfo stargld2RomDesc[] = {
	{ "sg2j_04.2h",                      0x0080000, 0xcf4ce6ac, BRF_PRG | BRF_ESS }, //  0
	{ "sg2-05m.3h",                      0x0800000, 0xf1759236, BRF_PRG | BRF_ESS }, //  1
	{ "sg2-06m.4h",                      0x0800000, 0x33de4f72, BRF_PRG | BRF_ESS }, //  2
	{ "sg2-07m.5h",                      0x0800000, 0x72f724ba, BRF_PRG | BRF_ESS }, //  3
	{ "sg2-08m.2k",                      0x0800000, 0x9e169eee, BRF_PRG | BRF_ESS }, //  4
	{ "sg2-09m.3k",                      0x0400000, 0x33f73d4c, BRF_PRG | BRF_ESS }, //  5
	{ "sg2_02.2e",                       0x0020000, 0x415ee138, BRF_PRG | BRF_ESS }, //  6
	{ "sg2_03.3e",                       0x0020000, 0x43806735, BRF_PRG | BRF_ESS }, //  7
	{ "sg2-01m.3a",                      0x0400000, 0x643ea27b, BRF_SND }, //  8
	{ "cp07",                            0x0000008, 0x4c1acdc2, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(stargld2, stargld2, coh3002c)
STD_ROM_FN(stargld2)

static const ZnRomLoad stargld2Load[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    6, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 stargld2Init()
{
	return ZnInit(stargld2Load, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvStargld2 = {
	"stargld2", "plsmaswd", "coh3002c", NULL, "1998",
	"Star Gladiator 2: Nightmare of Bilstein (Japan 980316)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, stargld2RomInfo, stargld2RomName, NULL, NULL, NULL, NULL, PlsmaswdInputInfo, PlsmaswdDIPInfo,
	stargld2Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Tetris: The Grand Master (Japan 980710)

static struct BurnRomInfo tgmjRomDesc[] = {
	{ "atej_04.2h",                      0x0080000, 0xbb4bbb96, BRF_PRG | BRF_ESS }, //  0
	{ "ate-05m.3h",                      0x0400000, 0x50977f5a, BRF_PRG | BRF_ESS }, //  1
	{ "ate-06m.4h",                      0x0400000, 0x05973f16, BRF_PRG | BRF_ESS }, //  2
	{ "ate_02.2e",                       0x0020000, 0xf4f6e82f, BRF_PRG | BRF_ESS }, //  3
	{ "ate-01m.3a",                      0x0400000, 0xa21c6521, BRF_SND }, //  4
	{ "cp11",                            0x0000008, 0x22d77c59, BRF_PRG | BRF_ESS }, //  5
};

STDROMPICKEXT(tgmj, tgmj, coh3002c)
STD_ROM_FN(tgmj)

static const ZnRomLoad tgmjLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0400000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    4, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{    5, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tgmjInit()
{
	return ZnInit(tgmjLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvTgmj = {
	"tgmj", NULL, "coh3002c", NULL, "1998",
	"Tetris: The Grand Master (Japan 980710)\0", NULL, "Arika / Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, tgmjRomInfo, tgmjRomName, NULL, NULL, NULL, NULL, TgmjInputInfo, TgmjDIPInfo,
	tgmjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Tech Romancer (Europe 980914)

static struct BurnRomInfo techromnRomDesc[] = {
	{ "kioe_04.2h",                      0x0080000, 0xebd33b09, BRF_PRG | BRF_ESS }, //  0
	{ "kio-05m.3h",                      0x0800000, 0x98e9eb24, BRF_PRG | BRF_ESS }, //  1
	{ "kio-06m.4h",                      0x0800000, 0xbe8d7d73, BRF_PRG | BRF_ESS }, //  2
	{ "kio-07m.5h",                      0x0800000, 0xffd81f18, BRF_PRG | BRF_ESS }, //  3
	{ "kio-08m.2k",                      0x0800000, 0x17302226, BRF_PRG | BRF_ESS }, //  4
	{ "kio-09m.3k",                      0x0800000, 0xa34f2119, BRF_PRG | BRF_ESS }, //  5
	{ "kio-10m.4k",                      0x0800000, 0x7400037a, BRF_PRG | BRF_ESS }, //  6
	{ "kio_02.2e",                       0x0020000, 0x174309b3, BRF_PRG | BRF_ESS }, //  7
	{ "kio_03.3e",                       0x0020000, 0x0b313ae5, BRF_PRG | BRF_ESS }, //  8
	{ "kio-01m.3a",                      0x0400000, 0x6dc5bd07, BRF_SND }, //  9
	{ "cp09",                            0x0000008, 0x02939f83, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(techromn, techromn, coh3002c)
STD_ROM_FN(techromn)

static const ZnRomLoad techromnLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0800000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 techromnInit()
{
	return ZnInit(techromnLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvTechromn = {
	"techromn", NULL, "coh3002c", NULL, "1998",
	"Tech Romancer (Europe 980914)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, techromnRomInfo, techromnRomName, NULL, NULL, NULL, NULL, PlsmaswdInputInfo, PlsmaswdDIPInfo,
	techromnInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Tech Romancer (USA 980914)

static struct BurnRomInfo techromnuRomDesc[] = {
	{ "kiou_04.2h",                      0x0080000, 0x08aca34a, BRF_PRG | BRF_ESS }, //  0
	{ "kio-05m.3h",                      0x0800000, 0x98e9eb24, BRF_PRG | BRF_ESS }, //  1
	{ "kio-06m.4h",                      0x0800000, 0xbe8d7d73, BRF_PRG | BRF_ESS }, //  2
	{ "kio-07m.5h",                      0x0800000, 0xffd81f18, BRF_PRG | BRF_ESS }, //  3
	{ "kio-08m.2k",                      0x0800000, 0x17302226, BRF_PRG | BRF_ESS }, //  4
	{ "kio-09m.3k",                      0x0800000, 0xa34f2119, BRF_PRG | BRF_ESS }, //  5
	{ "kio-10m.4k",                      0x0800000, 0x7400037a, BRF_PRG | BRF_ESS }, //  6
	{ "kio_02.2e",                       0x0020000, 0x174309b3, BRF_PRG | BRF_ESS }, //  7
	{ "kio_03.3e",                       0x0020000, 0x0b313ae5, BRF_PRG | BRF_ESS }, //  8
	{ "kio-01m.3a",                      0x0400000, 0x6dc5bd07, BRF_SND }, //  9
	{ "cp09",                            0x0000008, 0x02939f83, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(techromnu, techromnu, coh3002c)
STD_ROM_FN(techromnu)

static const ZnRomLoad techromnuLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0800000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 techromnuInit()
{
	return ZnInit(techromnuLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvTechromnu = {
	"techromnu", "techromn", "coh3002c", NULL, "1998",
	"Tech Romancer (USA 980914)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, techromnuRomInfo, techromnuRomName, NULL, NULL, NULL, NULL, PlsmaswdInputInfo, PlsmaswdDIPInfo,
	techromnuInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Tech Romancer (Asia 980914)

static struct BurnRomInfo techromnaRomDesc[] = {
	{ "kioa_04.2h",                      0x0080000, 0x8ff43381, BRF_PRG | BRF_ESS }, //  0
	{ "kio-05m.3h",                      0x0800000, 0x98e9eb24, BRF_PRG | BRF_ESS }, //  1
	{ "kio-06m.4h",                      0x0800000, 0xbe8d7d73, BRF_PRG | BRF_ESS }, //  2
	{ "kio-07m.5h",                      0x0800000, 0xffd81f18, BRF_PRG | BRF_ESS }, //  3
	{ "kio-08m.2k",                      0x0800000, 0x17302226, BRF_PRG | BRF_ESS }, //  4
	{ "kio-09m.3k",                      0x0800000, 0xa34f2119, BRF_PRG | BRF_ESS }, //  5
	{ "kio-10m.4k",                      0x0800000, 0x7400037a, BRF_PRG | BRF_ESS }, //  6
	{ "kio_02.2e",                       0x0020000, 0x174309b3, BRF_PRG | BRF_ESS }, //  7
	{ "kio_03.3e",                       0x0020000, 0x0b313ae5, BRF_PRG | BRF_ESS }, //  8
	{ "kio-01m.3a",                      0x0400000, 0x6dc5bd07, BRF_SND }, //  9
	{ "cp09",                            0x0000008, 0x02939f83, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(techromna, techromna, coh3002c)
STD_ROM_FN(techromna)

static const ZnRomLoad techromnaLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0800000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 techromnaInit()
{
	return ZnInit(techromnaLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvTechromna = {
	"techromna", "techromn", "coh3002c", NULL, "1998",
	"Tech Romancer (Asia 980914)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, techromnaRomInfo, techromnaRomName, NULL, NULL, NULL, NULL, PlsmaswdInputInfo, PlsmaswdDIPInfo,
	techromnaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Choukou Senki Kikaioh (Japan 980914)

static struct BurnRomInfo kikaiohRomDesc[] = {
	{ "kioj_04.2h",                      0x0080000, 0x3a2a3bc8, BRF_PRG | BRF_ESS }, //  0
	{ "kio-05m.3h",                      0x0800000, 0x98e9eb24, BRF_PRG | BRF_ESS }, //  1
	{ "kio-06m.4h",                      0x0800000, 0xbe8d7d73, BRF_PRG | BRF_ESS }, //  2
	{ "kio-07m.5h",                      0x0800000, 0xffd81f18, BRF_PRG | BRF_ESS }, //  3
	{ "kio-08m.2k",                      0x0800000, 0x17302226, BRF_PRG | BRF_ESS }, //  4
	{ "kio-09m.3k",                      0x0800000, 0xa34f2119, BRF_PRG | BRF_ESS }, //  5
	{ "kio-10m.4k",                      0x0800000, 0x7400037a, BRF_PRG | BRF_ESS }, //  6
	{ "kio_02.2e",                       0x0020000, 0x174309b3, BRF_PRG | BRF_ESS }, //  7
	{ "kio_03.3e",                       0x0020000, 0x0b313ae5, BRF_PRG | BRF_ESS }, //  8
	{ "kio-01m.3a",                      0x0400000, 0x6dc5bd07, BRF_SND }, //  9
	{ "cp09",                            0x0000008, 0x02939f83, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(kikaioh, kikaioh, coh3002c)
STD_ROM_FN(kikaioh)

static const ZnRomLoad kikaiohLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0800000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 kikaiohInit()
{
	return ZnInit(kikaiohLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvKikaioh = {
	"kikaioh", "techromn", "coh3002c", NULL, "1998",
	"Choukou Senki Kikaioh (Japan 980914)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, kikaiohRomInfo, kikaiohRomName, NULL, NULL, NULL, NULL, PlsmaswdInputInfo, PlsmaswdDIPInfo,
	kikaiohInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 Plus (Europe 990611)

static struct BurnRomInfo sfex2pRomDesc[] = {
	{ "x2pe_04.2h",                      0x0080000, 0x2cbd44ff, BRF_PRG | BRF_ESS }, //  0
	{ "x2p-05m.3h",                      0x0800000, 0x4ee3110f, BRF_PRG | BRF_ESS }, //  1
	{ "x2p-06m.4h",                      0x0800000, 0x4cd53a45, BRF_PRG | BRF_ESS }, //  2
	{ "x2p-07m.5h",                      0x0800000, 0x11207c2a, BRF_PRG | BRF_ESS }, //  3
	{ "x2p-08m.2k",                      0x0800000, 0x3560c2cc, BRF_PRG | BRF_ESS }, //  4
	{ "x2p-09m.3k",                      0x0800000, 0x344aa227, BRF_PRG | BRF_ESS }, //  5
	{ "x2p-10m.4k",                      0x0800000, 0x2eef5931, BRF_PRG | BRF_ESS }, //  6
	{ "x2p_02.2e",                       0x0020000, 0x3705de5e, BRF_PRG | BRF_ESS }, //  7
	{ "x2p_03.3e",                       0x0020000, 0x6ae828f6, BRF_PRG | BRF_ESS }, //  8
	{ "x2p-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  9
	{ "cp12",                            0x0000008, 0x7cc2ed68, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfex2p, sfex2p, coh3002c)
STD_ROM_FN(sfex2p)

static const ZnRomLoad sfex2pLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0800000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2pInit()
{
	return ZnInit(sfex2pLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2p = {
	"sfex2p", NULL, "coh3002c", NULL, "1999",
	"Street Fighter EX2 Plus (Europe 990611)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2pRomInfo, sfex2pRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2pInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 Plus (USA 990611)

static struct BurnRomInfo sfex2puRomDesc[] = {
	{ "x2pu_04.2h",                      0x0080000, 0x2938118c, BRF_PRG | BRF_ESS }, //  0
	{ "x2p-05m.3h",                      0x0800000, 0x4ee3110f, BRF_PRG | BRF_ESS }, //  1
	{ "x2p-06m.4h",                      0x0800000, 0x4cd53a45, BRF_PRG | BRF_ESS }, //  2
	{ "x2p-07m.5h",                      0x0800000, 0x11207c2a, BRF_PRG | BRF_ESS }, //  3
	{ "x2p-08m.2k",                      0x0800000, 0x3560c2cc, BRF_PRG | BRF_ESS }, //  4
	{ "x2p-09m.3k",                      0x0800000, 0x344aa227, BRF_PRG | BRF_ESS }, //  5
	{ "x2p-10m.4k",                      0x0800000, 0x2eef5931, BRF_PRG | BRF_ESS }, //  6
	{ "x2p_02.2e",                       0x0020000, 0x3705de5e, BRF_PRG | BRF_ESS }, //  7
	{ "x2p_03.3e",                       0x0020000, 0x6ae828f6, BRF_PRG | BRF_ESS }, //  8
	{ "x2p-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  9
	{ "cp12",                            0x0000008, 0x7cc2ed68, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfex2pu, sfex2pu, coh3002c)
STD_ROM_FN(sfex2pu)

static const ZnRomLoad sfex2puLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0800000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2puInit()
{
	return ZnInit(sfex2puLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2pu = {
	"sfex2pu", "sfex2p", "coh3002c", NULL, "1999",
	"Street Fighter EX2 Plus (USA 990611)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2puRomInfo, sfex2puRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2puInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 Plus (Asia 990611)

static struct BurnRomInfo sfex2paRomDesc[] = {
	{ "x2pa_04.2h",                      0x0080000, 0xc437d602, BRF_PRG | BRF_ESS }, //  0
	{ "x2p-05m.3h",                      0x0800000, 0x4ee3110f, BRF_PRG | BRF_ESS }, //  1
	{ "x2p-06m.4h",                      0x0800000, 0x4cd53a45, BRF_PRG | BRF_ESS }, //  2
	{ "x2p-07m.5h",                      0x0800000, 0x11207c2a, BRF_PRG | BRF_ESS }, //  3
	{ "x2p-08m.2k",                      0x0800000, 0x3560c2cc, BRF_PRG | BRF_ESS }, //  4
	{ "x2p-09m.3k",                      0x0800000, 0x344aa227, BRF_PRG | BRF_ESS }, //  5
	{ "x2p-10m.4k",                      0x0800000, 0x2eef5931, BRF_PRG | BRF_ESS }, //  6
	{ "x2p_02.2e",                       0x0020000, 0x3705de5e, BRF_PRG | BRF_ESS }, //  7
	{ "x2p_03.3e",                       0x0020000, 0x6ae828f6, BRF_PRG | BRF_ESS }, //  8
	{ "x2p-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  9
	{ "cp12",                            0x0000008, 0x7cc2ed68, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfex2pa, sfex2pa, coh3002c)
STD_ROM_FN(sfex2pa)

static const ZnRomLoad sfex2paLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0800000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2paInit()
{
	return ZnInit(sfex2paLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2pa = {
	"sfex2pa", "sfex2p", "coh3002c", NULL, "1999",
	"Street Fighter EX2 Plus (Asia 990611)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2paRomInfo, sfex2paRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2paInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 Plus (Hispanic 990611)

static struct BurnRomInfo sfex2phRomDesc[] = {
	{ "x2ph_04.2h",                      0x0080000, 0xa4f07439, BRF_PRG | BRF_ESS }, //  0
	{ "x2p-05m.3h",                      0x0800000, 0x4ee3110f, BRF_PRG | BRF_ESS }, //  1
	{ "x2p-06m.4h",                      0x0800000, 0x4cd53a45, BRF_PRG | BRF_ESS }, //  2
	{ "x2p-07m.5h",                      0x0800000, 0x11207c2a, BRF_PRG | BRF_ESS }, //  3
	{ "x2p-08m.2k",                      0x0800000, 0x3560c2cc, BRF_PRG | BRF_ESS }, //  4
	{ "x2p-09m.3k",                      0x0800000, 0x344aa227, BRF_PRG | BRF_ESS }, //  5
	{ "x2p-10m.4k",                      0x0800000, 0x2eef5931, BRF_PRG | BRF_ESS }, //  6
	{ "x2p_02.2e",                       0x0020000, 0x3705de5e, BRF_PRG | BRF_ESS }, //  7
	{ "x2p_03.3e",                       0x0020000, 0x6ae828f6, BRF_PRG | BRF_ESS }, //  8
	{ "x2p-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  9
	{ "cp12",                            0x0000008, 0x7cc2ed68, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfex2ph, sfex2ph, coh3002c)
STD_ROM_FN(sfex2ph)

static const ZnRomLoad sfex2phLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0800000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2phInit()
{
	return ZnInit(sfex2phLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2ph = {
	"sfex2ph", "sfex2p", "coh3002c", NULL, "1999",
	"Street Fighter EX2 Plus (Hispanic 990611)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2phRomInfo, sfex2phRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2phInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Street Fighter EX2 Plus (Japan 990611)

static struct BurnRomInfo sfex2pjRomDesc[] = {
	{ "x2pj_04.2h",                      0x0080000, 0xc6d0aea3, BRF_PRG | BRF_ESS }, //  0
	{ "x2p-05m.3h",                      0x0800000, 0x4ee3110f, BRF_PRG | BRF_ESS }, //  1
	{ "x2p-06m.4h",                      0x0800000, 0x4cd53a45, BRF_PRG | BRF_ESS }, //  2
	{ "x2p-07m.5h",                      0x0800000, 0x11207c2a, BRF_PRG | BRF_ESS }, //  3
	{ "x2p-08m.2k",                      0x0800000, 0x3560c2cc, BRF_PRG | BRF_ESS }, //  4
	{ "x2p-09m.3k",                      0x0800000, 0x344aa227, BRF_PRG | BRF_ESS }, //  5
	{ "x2p-10m.4k",                      0x0800000, 0x2eef5931, BRF_PRG | BRF_ESS }, //  6
	{ "x2p_02.2e",                       0x0020000, 0x3705de5e, BRF_PRG | BRF_ESS }, //  7
	{ "x2p_03.3e",                       0x0020000, 0x6ae828f6, BRF_PRG | BRF_ESS }, //  8
	{ "x2p-01m.3a",                      0x0400000, 0x14a5bb0e, BRF_SND }, //  9
	{ "cp12",                            0x0000008, 0x7cc2ed68, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(sfex2pj, sfex2pj, coh3002c)
STD_ROM_FN(sfex2pj)

static const ZnRomLoad sfex2pjLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0800000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_AUDIO,  Z_LOAD,             0x0020000, 0x0020000 },
	{    9, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 sfex2pjInit()
{
	return ZnInit(sfex2pjLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvSfex2pj = {
	"sfex2pj", "sfex2p", "coh3002c", NULL, "1999",
	"Street Fighter EX2 Plus (Japan 990611)\0", NULL, "Capcom / Arika", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, FBF_SF,
	NULL, sfex2pjRomInfo, sfex2pjRomName, NULL, NULL, NULL, NULL, Capcom6bInputInfo, Capcom6bDIPInfo,
	sfex2pjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Strider 2 (Europe 991213)

static struct BurnRomInfo strider2RomDesc[] = {
	{ "hr2e_04.2h",                      0x0080000, 0x32d89b1c, BRF_PRG | BRF_ESS }, //  0
	{ "hr2-05m.3h",                      0x0800000, 0x18716fe8, BRF_PRG | BRF_ESS }, //  1
	{ "hr2-06m.4h",                      0x0800000, 0x6f13b69c, BRF_PRG | BRF_ESS }, //  2
	{ "hr2-07m.5h",                      0x0800000, 0x3925701b, BRF_PRG | BRF_ESS }, //  3
	{ "hr2-08m.2k",                      0x0800000, 0xd844c0dc, BRF_PRG | BRF_ESS }, //  4
	{ "hr2-09m.3k",                      0x0800000, 0xcdd43e6b, BRF_PRG | BRF_ESS }, //  5
	{ "hr2-10m.4k",                      0x0400000, 0xd95b3f37, BRF_PRG | BRF_ESS }, //  6
	{ "hr2_02.2e",                       0x0020000, 0xacd8d385, BRF_PRG | BRF_ESS }, //  7
	{ "hr2-01m.3a",                      0x0200000, 0x510a16d1, BRF_SND }, //  8
	{ "cp13",                            0x0000008, 0x606edf50, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(strider2, strider2, coh3002c)
STD_ROM_FN(strider2)

static const ZnRomLoad strider2Load[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0200000 },
	{    8, ZR_QSOUND, Z_RELOAD,           0x0200000, 0x0200000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 strider2Init()
{
	return ZnInit(strider2Load, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvStrider2 = {
	"strider2", NULL, "coh3002c", NULL, "1999",
	"Strider 2 (Europe 991213)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 1, HARDWARE_SONY_PSX_ARCADE, GBF_PLATFORM | GBF_SCRFIGHT, 0,
	NULL, strider2RomInfo, strider2RomName, NULL, NULL, NULL, NULL, Strider2InputInfo, Strider2DIPInfo,
	strider2Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Strider 2 (USA 991213)

static struct BurnRomInfo strider2uRomDesc[] = {
	{ "hr2u_04.2h",                      0x0080000, 0xb28b01c6, BRF_PRG | BRF_ESS }, //  0
	{ "hr2-05m.3h",                      0x0800000, 0x18716fe8, BRF_PRG | BRF_ESS }, //  1
	{ "hr2-06m.4h",                      0x0800000, 0x6f13b69c, BRF_PRG | BRF_ESS }, //  2
	{ "hr2-07m.5h",                      0x0800000, 0x3925701b, BRF_PRG | BRF_ESS }, //  3
	{ "hr2-08m.2k",                      0x0800000, 0xd844c0dc, BRF_PRG | BRF_ESS }, //  4
	{ "hr2-09m.3k",                      0x0800000, 0xcdd43e6b, BRF_PRG | BRF_ESS }, //  5
	{ "hr2-10m.4k",                      0x0400000, 0xd95b3f37, BRF_PRG | BRF_ESS }, //  6
	{ "hr2_02.2e",                       0x0020000, 0xacd8d385, BRF_PRG | BRF_ESS }, //  7
	{ "hr2-01m.3a",                      0x0200000, 0x510a16d1, BRF_SND }, //  8
	{ "cp13",                            0x0000008, 0x606edf50, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(strider2u, strider2u, coh3002c)
STD_ROM_FN(strider2u)

static const ZnRomLoad strider2uLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0200000 },
	{    8, ZR_QSOUND, Z_RELOAD,           0x0200000, 0x0200000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 strider2uInit()
{
	return ZnInit(strider2uLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvStrider2u = {
	"strider2u", "strider2", "coh3002c", NULL, "1999",
	"Strider 2 (USA 991213)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SONY_PSX_ARCADE, GBF_PLATFORM | GBF_SCRFIGHT, 0,
	NULL, strider2uRomInfo, strider2uRomName, NULL, NULL, NULL, NULL, Strider2InputInfo, Strider2DIPInfo,
	strider2uInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Strider 2 (Asia 991213)

static struct BurnRomInfo strider2aRomDesc[] = {
	{ "hr2a_04.2h",                      0x0080000, 0x56ff9394, BRF_PRG | BRF_ESS }, //  0
	{ "hr2-05m.3h",                      0x0800000, 0x18716fe8, BRF_PRG | BRF_ESS }, //  1
	{ "hr2-06m.4h",                      0x0800000, 0x6f13b69c, BRF_PRG | BRF_ESS }, //  2
	{ "hr2-07m.5h",                      0x0800000, 0x3925701b, BRF_PRG | BRF_ESS }, //  3
	{ "hr2-08m.2k",                      0x0800000, 0xd844c0dc, BRF_PRG | BRF_ESS }, //  4
	{ "hr2-09m.3k",                      0x0800000, 0xcdd43e6b, BRF_PRG | BRF_ESS }, //  5
	{ "hr2-10m.4k",                      0x0400000, 0xd95b3f37, BRF_PRG | BRF_ESS }, //  6
	{ "hr2_02.2e",                       0x0020000, 0xacd8d385, BRF_PRG | BRF_ESS }, //  7
	{ "hr2-01m.3a",                      0x0200000, 0x510a16d1, BRF_SND }, //  8
	{ "cp13",                            0x0000008, 0x606edf50, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(strider2a, strider2a, coh3002c)
STD_ROM_FN(strider2a)

static const ZnRomLoad strider2aLoad[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0200000 },
	{    8, ZR_QSOUND, Z_RELOAD,           0x0200000, 0x0200000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 strider2aInit()
{
	return ZnInit(strider2aLoad, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvStrider2a = {
	"strider2a", "strider2", "coh3002c", NULL, "1999",
	"Strider 2 (Asia 991213)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SONY_PSX_ARCADE, GBF_PLATFORM | GBF_SCRFIGHT, 0,
	NULL, strider2aRomInfo, strider2aRomName, NULL, NULL, NULL, NULL, Strider2InputInfo, Strider2DIPInfo,
	strider2aInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Strider Hiryu 2 (Japan 991213)

static struct BurnRomInfo shiryu2RomDesc[] = {
	{ "hr2j_04.2h",                      0x0080000, 0x0824ee5f, BRF_PRG | BRF_ESS }, //  0
	{ "hr2-05m.3h",                      0x0800000, 0x18716fe8, BRF_PRG | BRF_ESS }, //  1
	{ "hr2-06m.4h",                      0x0800000, 0x6f13b69c, BRF_PRG | BRF_ESS }, //  2
	{ "hr2-07m.5h",                      0x0800000, 0x3925701b, BRF_PRG | BRF_ESS }, //  3
	{ "hr2-08m.2k",                      0x0800000, 0xd844c0dc, BRF_PRG | BRF_ESS }, //  4
	{ "hr2-09m.3k",                      0x0800000, 0xcdd43e6b, BRF_PRG | BRF_ESS }, //  5
	{ "hr2-10m.4k",                      0x0400000, 0xd95b3f37, BRF_PRG | BRF_ESS }, //  6
	{ "hr2_02.2e",                       0x0020000, 0xacd8d385, BRF_PRG | BRF_ESS }, //  7
	{ "hr2-01m.3a",                      0x0200000, 0x510a16d1, BRF_SND }, //  8
	{ "cp13",                            0x0000008, 0x606edf50, BRF_PRG | BRF_ESS }, //  9
};

STDROMPICKEXT(shiryu2, shiryu2, coh3002c)
STD_ROM_FN(shiryu2)

static const ZnRomLoad shiryu2Load[] = {
	{ 0x00, ZR_COUNTRY, Z_SIZE,             0x0000000, 0x0080000 },
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3000000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_QSOUND, Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_COUNTRY, Z_LOAD,             0x0000000, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0000000, 0x0800000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0800000 },
	{    3, ZR_BANKED, Z_LOAD,             0x1000000, 0x0800000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1800000, 0x0800000 },
	{    5, ZR_BANKED, Z_LOAD,             0x2000000, 0x0800000 },
	{    6, ZR_BANKED, Z_LOAD,             0x2800000, 0x0400000 },
	{    7, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{    8, ZR_QSOUND, Z_LOAD16_WORD_SWAP, 0x0000000, 0x0200000 },
	{    8, ZR_QSOUND, Z_RELOAD,           0x0200000, 0x0200000 },
	{    9, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 shiryu2Init()
{
	return ZnInit(shiryu2Load, ZN_CAPCOM_ZN2);
}

struct BurnDriver BurnDrvShiryu2 = {
	"shiryu2", "strider2", "coh3002c", NULL, "1999",
	"Strider Hiryu 2 (Japan 991213)\0", NULL, "Capcom", "ZN-2",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SONY_PSX_ARCADE, GBF_PLATFORM | GBF_SCRFIGHT, 0,
	NULL, shiryu2RomInfo, shiryu2RomName, NULL, NULL, NULL, NULL, Strider2InputInfo, Strider2DIPInfo,
	shiryu2Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Gallop Racer 2 (Export)

static struct BurnRomInfo glpracr2RomDesc[] = {
	{ "gallop2u.119",                    0x0100000, 0x9899911c, BRF_PRG | BRF_ESS }, //  0
	{ "gallop2u.120",                    0x0100000, 0xfd69bd4b, BRF_PRG | BRF_ESS }, //  1
	{ "gra2-0.217",                      0x0400000, 0xa077ffa3, BRF_PRG | BRF_ESS }, //  2
	{ "gra2-1.218",                      0x0400000, 0x28ce033c, BRF_PRG | BRF_ESS }, //  3
	{ "gra2-2.219",                      0x0400000, 0x0c9cb7da, BRF_PRG | BRF_ESS }, //  4
	{ "gra2-3.220",                      0x0400000, 0x264e3a0c, BRF_PRG | BRF_ESS }, //  5
	{ "gra2-4.221",                      0x0400000, 0x056bf022, BRF_PRG | BRF_ESS }, //  6
	{ "gra2-5.222",                      0x0400000, 0x3eb97009, BRF_PRG | BRF_ESS }, //  7
	{ "gra2-6.223",                      0x0400000, 0x8c6b4c4c, BRF_PRG | BRF_ESS }, //  8
	{ "gra2-7.323",                      0x0400000, 0x7dfb6c54, BRF_PRG | BRF_ESS }, //  9
	{ "mg02",                            0x0000008, 0xce1d5558, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(glpracr2, glpracr2, coh1002m)
STD_ROM_FN(glpracr2)

static const ZnRomLoad glpracr2Load[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2400000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 glpracr2Init()
{
	return ZnInit(glpracr2Load, ZN_TECMO);
}

struct BurnDriver BurnDrvGlpracr2 = {
	"glpracr2", NULL, "coh1002m", NULL, "1997",
	"Gallop Racer 2 (Export)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, glpracr2RomInfo, glpracr2RomName, NULL, NULL, NULL, NULL, Glpracr2InputInfo, Glpracr2DIPInfo,
	glpracr2Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Gallop Racer 2 (Japan)

static struct BurnRomInfo glpracr2jRomDesc[] = {
	{ "1.119",                           0x0100000, 0x0fe2d2df, BRF_PRG | BRF_ESS }, //  0
	{ "2.120",                           0x0100000, 0x8e3fb1c0, BRF_PRG | BRF_ESS }, //  1
	{ "gra2-0.217",                      0x0400000, 0xa077ffa3, BRF_PRG | BRF_ESS }, //  2
	{ "gra2-1.218",                      0x0400000, 0x28ce033c, BRF_PRG | BRF_ESS }, //  3
	{ "gra2-2.219",                      0x0400000, 0x0c9cb7da, BRF_PRG | BRF_ESS }, //  4
	{ "gra2-3.220",                      0x0400000, 0x264e3a0c, BRF_PRG | BRF_ESS }, //  5
	{ "gra2-4.221",                      0x0400000, 0x056bf022, BRF_PRG | BRF_ESS }, //  6
	{ "gra2-5.222",                      0x0400000, 0x3eb97009, BRF_PRG | BRF_ESS }, //  7
	{ "gra2-6.223",                      0x0400000, 0x8c6b4c4c, BRF_PRG | BRF_ESS }, //  8
	{ "gra2-7.323",                      0x0400000, 0x7dfb6c54, BRF_PRG | BRF_ESS }, //  9
	{ "mg02",                            0x0000008, 0xce1d5558, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(glpracr2j, glpracr2j, coh1002m)
STD_ROM_FN(glpracr2j)

static const ZnRomLoad glpracr2jLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2400000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 glpracr2jInit()
{
	return ZnInit(glpracr2jLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvGlpracr2j = {
	"glpracr2j", "glpracr2", "coh1002m", NULL, "1997",
	"Gallop Racer 2 (Japan)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, glpracr2jRomInfo, glpracr2jRomName, NULL, NULL, NULL, NULL, Glpracr2InputInfo, Glpracr2DIPInfo,
	glpracr2jInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Gallop Racer 2 Link HW (Japan)

static struct BurnRomInfo glpracr2lRomDesc[] = {
	{ "gra2b.119",                       0x0100000, 0x43abee7c, BRF_PRG | BRF_ESS }, //  0
	{ "gra2a.120",                       0x0100000, 0xf60096d4, BRF_PRG | BRF_ESS }, //  1
	{ "gra2-0.217",                      0x0400000, 0xa077ffa3, BRF_PRG | BRF_ESS }, //  2
	{ "gra2-1.218",                      0x0400000, 0x28ce033c, BRF_PRG | BRF_ESS }, //  3
	{ "gra2-2.219",                      0x0400000, 0x0c9cb7da, BRF_PRG | BRF_ESS }, //  4
	{ "gra2-3.220",                      0x0400000, 0x264e3a0c, BRF_PRG | BRF_ESS }, //  5
	{ "gra2-4.221",                      0x0400000, 0x056bf022, BRF_PRG | BRF_ESS }, //  6
	{ "gra2-5.222",                      0x0400000, 0x3eb97009, BRF_PRG | BRF_ESS }, //  7
	{ "gra2-6.223",                      0x0400000, 0x8c6b4c4c, BRF_PRG | BRF_ESS }, //  8
	{ "gra2-7.323",                      0x0400000, 0x7dfb6c54, BRF_PRG | BRF_ESS }, //  9
	{ "link3118.bin",                    0x0040000, 0xa4d4761e, BRF_OPT }, // 10
	{ "mg02",                            0x0000008, 0xce1d5558, BRF_PRG | BRF_ESS }, // 11
};

STDROMPICKEXT(glpracr2l, glpracr2l, coh1002m)
STD_ROM_FN(glpracr2l)

static const ZnRomLoad glpracr2lLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_LINK,   Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2400000, 0x0400000 },
	{   10, ZR_LINK,   Z_LOAD,             0x0000000, 0x0040000 },
	{   11, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 glpracr2lInit()
{
	return ZnInit(glpracr2lLoad, ZN_TECMO_LINK);
}

struct BurnDriver BurnDrvGlpracr2l = {
	"glpracr2l", "glpracr2", "coh1002m", NULL, "1997",
	"Gallop Racer 2 Link HW (Japan)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, glpracr2lRomInfo, glpracr2lRomName, NULL, NULL, NULL, NULL, Glpracr2InputInfo, Glpracr2DIPInfo,
	glpracr2lInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Dead Or Alive ++ (Japan/USA/Export)

static struct BurnRomInfo doappRomDesc[] = {
	{ "doapp119.bin",                    0x0100000, 0xbbe04cef, BRF_PRG | BRF_ESS }, //  0
	{ "doapp120.bin",                    0x0100000, 0xb614d7e6, BRF_PRG | BRF_ESS }, //  1
	{ "doapp-0.216",                     0x0400000, 0xacc6c539, BRF_PRG | BRF_ESS }, //  2
	{ "doapp-1.217",                     0x0400000, 0x14b961c4, BRF_PRG | BRF_ESS }, //  3
	{ "doapp-2.218",                     0x0400000, 0x134f698f, BRF_PRG | BRF_ESS }, //  4
	{ "doapp-3.219",                     0x0400000, 0x1c6540f3, BRF_PRG | BRF_ESS }, //  5
	{ "doapp-4.220",                     0x0400000, 0xf83bacf7, BRF_PRG | BRF_ESS }, //  6
	{ "doapp-5.221",                     0x0400000, 0xe11e8b71, BRF_PRG | BRF_ESS }, //  7
	{ "mg05",                            0x0000008, 0x5748a4ca, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(doapp, doapp, coh1002m)
STD_ROM_FN(doapp)

static const ZnRomLoad doappLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 doappInit()
{
	return ZnInit(doappLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvDoapp = {
	"doapp", NULL, "coh1002m", NULL, "1998",
	"Dead Or Alive ++ (Japan/USA/Export)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, doappRomInfo, doappRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	doappInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Dead Or Alive ++ (Korea)

static struct BurnRomInfo doappkRomDesc[] = {
	{ "doapp_u0119.119",                 0x0100000, 0x9084704e, BRF_PRG | BRF_ESS }, //  0
	{ "doapp_u0120.120",                 0x0100000, 0x720a6983, BRF_PRG | BRF_ESS }, //  1
	{ "doapp-0.216",                     0x0400000, 0xacc6c539, BRF_PRG | BRF_ESS }, //  2
	{ "doapp-1.217",                     0x0400000, 0x14b961c4, BRF_PRG | BRF_ESS }, //  3
	{ "doapp-2.218",                     0x0400000, 0x134f698f, BRF_PRG | BRF_ESS }, //  4
	{ "doapp-3.219",                     0x0400000, 0x1c6540f3, BRF_PRG | BRF_ESS }, //  5
	{ "doapp-4.220",                     0x0400000, 0xf83bacf7, BRF_PRG | BRF_ESS }, //  6
	{ "doapp-5.221",                     0x0400000, 0xe11e8b71, BRF_PRG | BRF_ESS }, //  7
	{ "mg05",                            0x0000008, 0x5748a4ca, BRF_PRG | BRF_ESS }, //  8
};

STDROMPICKEXT(doappk, doappk, coh1002m)
STD_ROM_FN(doappk)

static const ZnRomLoad doappkLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 doappkInit()
{
	return ZnInit(doappkLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvDoappk = {
	"doappk", "doapp", "coh1002m", NULL, "1998",
	"Dead Or Alive ++ (Korea)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VSFIGHT, 0,
	NULL, doappkRomInfo, doappkRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	doappkInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Cool Boarders Arcade Jam (Export)

static struct BurnRomInfo cbajRomDesc[] = {
	{ "cbaj_1.119",                      0x0080000, 0x814f8b4b, BRF_PRG | BRF_ESS }, //  0
	{ "cbaj_2.120",                      0x0080000, 0x89286229, BRF_PRG | BRF_ESS }, //  1
	{ "cb-00.216",                       0x0400000, 0x3db68bea, BRF_PRG | BRF_ESS }, //  2
	{ "cb-01.217",                       0x0400000, 0x481040bc, BRF_PRG | BRF_ESS }, //  3
	{ "cb-02.218",                       0x0400000, 0x858f116c, BRF_PRG | BRF_ESS }, //  4
	{ "cb-03.219",                       0x0400000, 0x3576ea2a, BRF_PRG | BRF_ESS }, //  5
	{ "cb-04.220",                       0x0400000, 0x551c4b29, BRF_PRG | BRF_ESS }, //  6
	{ "cb-05.221",                       0x0400000, 0x7da453da, BRF_PRG | BRF_ESS }, //  7
	{ "cb-06.222",                       0x0400000, 0x833cb18b, BRF_PRG | BRF_ESS }, //  8
	{ "cb-07.223",                       0x0400000, 0x3b64ce9e, BRF_PRG | BRF_ESS }, //  9
	{ "cb-08.323",                       0x0400000, 0x57cc482e, BRF_PRG | BRF_ESS }, // 10
	{ "cbaj_z80.3118",                   0x0040000, 0x92b02ad2, BRF_PRG | BRF_ESS }, // 11
	{ "cb-vo.5120",                      0x0400000, 0xafb05d6d, BRF_SND }, // 12
	{ "cb-se.5121",                      0x0400000, 0xf12b3db9, BRF_SND }, // 13
	{ "mg03",                            0x0000008, 0x8be79633, BRF_PRG | BRF_ESS }, // 14
	{ "gal16v8d-15lp.sop-rom1.uo117",    0x0000117, 0xcf8ebc23, BRF_OPT }, // 15
	{ "gal16v8d-15lp.sop-rom2b.uo4138",  0x0000117, 0x098662c1, BRF_OPT }, // 16
	{ "gal16v8d-15lp.sop-rom3.uo3125",   0x0000117, 0xf9c92db7, BRF_OPT }, // 17
	{ "gal16v8d-15lp.sop-rom4c.uo4131",  0x0000117, 0xe87179ef, BRF_OPT }, // 18
	{ "gal16v8d-15lp.sop-rom5b.uo4128",  0x0000117, 0xf32a1803, BRF_OPT }, // 19
	{ "gal16v8d-15lp.sop-rom6a.uo4134",  0x0000117, 0x40e1f6f2, BRF_OPT }, // 20
};

STDROMPICKEXT(cbaj, cbaj, coh1002m)
STD_ROM_FN(cbaj)

static const ZnRomLoad cbajLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_YMZ,    Z_SIZE,             0x0000000, 0x0800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   10, ZR_BANKED, Z_LOAD,             0x2400000, 0x0400000 },
	{   11, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0040000 },
	{   12, ZR_YMZ,    Z_LOAD,             0x0000000, 0x0400000 },
	{   13, ZR_YMZ,    Z_LOAD,             0x0400000, 0x0400000 },
	{   14, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 cbajInit()
{
	return ZnInit(cbajLoad, ZN_CBAJ);
}

struct BurnDriver BurnDrvCbaj = {
	"cbaj", NULL, "coh1002m", NULL, "1998",
	"Cool Boarders Arcade Jam (Export)\0", NULL, "UEP Systems", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 1, HARDWARE_SONY_PSX_ARCADE, GBF_RACING, 0,
	NULL, cbajRomInfo, cbajRomName, NULL, NULL, NULL, NULL, Zn1pInputInfo, Zn1pDIPInfo,
	cbajInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Cool Boarders Arcade Jam (Export bootleg)

static struct BurnRomInfo cbajblRomDesc[] = {
	{ "uo119.bin",                       0x0080000, 0x814f8b4b, BRF_PRG | BRF_ESS }, //  0
	{ "uo120.bin",                       0x0080000, 0x89286229, BRF_PRG | BRF_ESS }, //  1
	{ "uo216.bin",                       0x0200000, 0x1b18e0e9, BRF_PRG | BRF_ESS }, //  2
	{ "uo216h.bin",                      0x0200000, 0xbb86ee76, BRF_PRG | BRF_ESS }, //  3
	{ "uo217.bin",                       0x0200000, 0x02d8dfcd, BRF_PRG | BRF_ESS }, //  4
	{ "uo217h.bin",                      0x0200000, 0x6e0f34da, BRF_PRG | BRF_ESS }, //  5
	{ "uo218.bin",                       0x0200000, 0x14eaaff6, BRF_PRG | BRF_ESS }, //  6
	{ "uo218h.bin",                      0x0200000, 0x9f6420dc, BRF_PRG | BRF_ESS }, //  7
	{ "uo219.bin",                       0x0200000, 0x89e727b1, BRF_PRG | BRF_ESS }, //  8
	{ "uo219h.bin",                      0x0200000, 0x727b7ae5, BRF_PRG | BRF_ESS }, //  9
	{ "uo220.bin",                       0x0200000, 0x19102f15, BRF_PRG | BRF_ESS }, // 10
	{ "uo220h.bin",                      0x0200000, 0xe7b94df3, BRF_PRG | BRF_ESS }, // 11
	{ "uo221.bin",                       0x0200000, 0x701d7c4e, BRF_PRG | BRF_ESS }, // 12
	{ "uo221h.bin",                      0x0200000, 0x5e93c0d6, BRF_PRG | BRF_ESS }, // 13
	{ "uo222.bin",                       0x0200000, 0x76ad7801, BRF_PRG | BRF_ESS }, // 14
	{ "uo222h.bin",                      0x0200000, 0x34561670, BRF_PRG | BRF_ESS }, // 15
	{ "uo223.bin",                       0x0200000, 0xd4a80392, BRF_PRG | BRF_ESS }, // 16
	{ "uo223h.bin",                      0x0200000, 0xeb5b6b3a, BRF_PRG | BRF_ESS }, // 17
	{ "uo323.bin",                       0x0200000, 0xe9140f6c, BRF_PRG | BRF_ESS }, // 18
	{ "near_z80.bin",                    0x0020000, 0x10b30c5b, BRF_PRG | BRF_ESS }, // 19
	{ "uo5120.bin",                      0x0200000, 0x973bc8fe, BRF_SND }, // 20
	{ "uo5120h.bin",                     0x0200000, 0x01bede31, BRF_SND }, // 21
	{ "uo5121.bin",                      0x0200000, 0x76112372, BRF_SND }, // 22
	{ "near_a1020b.bin",                 0x0020000, 0xd4a68a96, BRF_OPT }, // 23
	{ "mg03",                            0x0000008, 0x8be79633, BRF_PRG | BRF_ESS }, // 24
};

STDROMPICKEXT(cbajbl, cbajbl, coh1002m)
STD_ROM_FN(cbajbl)

static const ZnRomLoad cbajblLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0040000 },
	{ 0x00, ZR_YMZ,    Z_SIZE,             0x0000000, 0x0800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0200000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0600000, 0x0200000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0800000, 0x0200000 },
	{    5, ZR_BANKED, Z_LOAD,             0x0a00000, 0x0200000 },
	{    6, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0200000 },
	{    7, ZR_BANKED, Z_LOAD,             0x0e00000, 0x0200000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1000000, 0x0200000 },
	{    9, ZR_BANKED, Z_LOAD,             0x1200000, 0x0200000 },
	{   10, ZR_BANKED, Z_LOAD,             0x1400000, 0x0200000 },
	{   11, ZR_BANKED, Z_LOAD,             0x1600000, 0x0200000 },
	{   12, ZR_BANKED, Z_LOAD,             0x1800000, 0x0200000 },
	{   13, ZR_BANKED, Z_LOAD,             0x1a00000, 0x0200000 },
	{   14, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0200000 },
	{   15, ZR_BANKED, Z_LOAD,             0x1e00000, 0x0200000 },
	{   16, ZR_BANKED, Z_LOAD,             0x2000000, 0x0200000 },
	{   17, ZR_BANKED, Z_LOAD,             0x2200000, 0x0200000 },
	{   18, ZR_BANKED, Z_LOAD,             0x2400000, 0x0200000 },
	{   19, ZR_AUDIO,  Z_LOAD,             0x0000000, 0x0020000 },
	{   20, ZR_YMZ,    Z_LOAD,             0x0000000, 0x0200000 },
	{   21, ZR_YMZ,    Z_LOAD,             0x0200000, 0x0200000 },
	{   22, ZR_YMZ,    Z_LOAD,             0x0400000, 0x0200000 },
	{   24, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 cbajblInit()
{
	return ZnInit(cbajblLoad, ZN_CBAJ);
}

struct BurnDriver BurnDrvCbajbl = {
	"cbajbl", "cbaj", "coh1002m", NULL, "1998",
	"Cool Boarders Arcade Jam (Export bootleg)\0", NULL, "bootleg", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_BOOTLEG, 1, HARDWARE_SONY_PSX_ARCADE, GBF_RACING, 0,
	NULL, cbajblRomInfo, cbajblRomName, NULL, NULL, NULL, NULL, Zn1pInputInfo, Zn1pDIPInfo,
	cbajblInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Shanghai Matekibuyuu (Japan)

static struct BurnRomInfo shngmtkbRomDesc[] = {
	{ "shmj-b.119",                      0x0080000, 0x65522c67, BRF_PRG | BRF_ESS }, //  0
	{ "shmj-a.120",                      0x0080000, 0xa789defa, BRF_PRG | BRF_ESS }, //  1
	{ "sh-00.217",                       0x0400000, 0x081fed1c, BRF_PRG | BRF_ESS }, //  2
	{ "sh-01.218",                       0x0400000, 0x5a84ea96, BRF_PRG | BRF_ESS }, //  3
	{ "sh-02.219",                       0x0400000, 0xc8f80d76, BRF_PRG | BRF_ESS }, //  4
	{ "sh-03.220",                       0x0400000, 0xdaaa4c73, BRF_PRG | BRF_ESS }, //  5
	{ "mg04",                            0x0000008, 0x2711a75f, BRF_PRG | BRF_ESS }, //  6
};

STDROMPICKEXT(shngmtkb, shngmtkb, coh1002m)
STD_ROM_FN(shngmtkb)

static const ZnRomLoad shngmtkbLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 shngmtkbInit()
{
	return ZnInit(shngmtkbLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvShngmtkb = {
	"shngmtkb", NULL, "coh1002m", NULL, "1998",
	"Shanghai Matekibuyuu (Japan)\0", NULL, "Sunsoft / Activision", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, shngmtkbRomInfo, shngmtkbRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	shngmtkbInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Tondemo Crisis (Japan)

static struct BurnRomInfo tondemoRomDesc[] = {
	{ "u0119.bin",                       0x0100000, 0x5711e301, BRF_PRG | BRF_ESS }, //  0
	{ "u0120.bin",                       0x0100000, 0x0b8312c6, BRF_PRG | BRF_ESS }, //  1
	{ "tca-0.217",                       0x0400000, 0xef175910, BRF_PRG | BRF_ESS }, //  2
	{ "tca-1.218",                       0x0400000, 0xc3474e8a, BRF_PRG | BRF_ESS }, //  3
	{ "tca-2.219",                       0x0400000, 0x89b8e1a8, BRF_PRG | BRF_ESS }, //  4
	{ "tca-3.220",                       0x0400000, 0x4fcf8032, BRF_PRG | BRF_ESS }, //  5
	{ "tca-4.221",                       0x0400000, 0xc9e23f25, BRF_PRG | BRF_ESS }, //  6
	{ "mg09",                            0x0000008, 0xbb4a157c, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(tondemo, tondemo, coh1002m)
STD_ROM_FN(tondemo)

static const ZnRomLoad tondemoLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tondemoInit()
{
	return ZnInit(tondemoLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvTondemo = {
	"tondemo", NULL, "coh1002m", NULL, "1999",
	"Tondemo Crisis (Japan)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 1, HARDWARE_SONY_PSX_ARCADE, GBF_MINIGAMES, 0,
	NULL, tondemoRomInfo, tondemoRomName, NULL, NULL, NULL, NULL, Zn1pInputInfo, Zn1pDIPInfo,
	tondemoInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Gallop Racer 3 (Export)

static struct BurnRomInfo glpracr3RomDesc[] = {
	{ "1.119",                           0x0100000, 0x89bdf567, BRF_PRG | BRF_ESS }, //  0
	{ "2.120",                           0x0100000, 0x042273fb, BRF_PRG | BRF_ESS }, //  1
	{ "gra3-0.216",                      0x0400000, 0xb405ee65, BRF_PRG | BRF_ESS }, //  2
	{ "gra3-1.217",                      0x0400000, 0xa06f05ac, BRF_PRG | BRF_ESS }, //  3
	{ "gra3-2.218",                      0x0400000, 0x31793f9b, BRF_PRG | BRF_ESS }, //  4
	{ "gra3-3.219",                      0x0400000, 0xd59fb3eb, BRF_PRG | BRF_ESS }, //  5
	{ "gra3-4.220",                      0x0400000, 0x59a0a105, BRF_PRG | BRF_ESS }, //  6
	{ "gra3-5.221",                      0x0400000, 0x4994fb17, BRF_PRG | BRF_ESS }, //  7
	{ "gra3-6.222",                      0x0400000, 0x1362c1af, BRF_PRG | BRF_ESS }, //  8
	{ "gra3-7.223",                      0x0400000, 0x73565e1f, BRF_PRG | BRF_ESS }, //  9
	{ "rom1.gal16v8d.u0117.bin",         0x0000117, 0xcf8ebc23, BRF_OPT }, // 10
	{ "mg08",                            0x0000008, 0x679367fe, BRF_PRG | BRF_ESS }, // 11
};

STDROMPICKEXT(glpracr3, glpracr3, coh1002m)
STD_ROM_FN(glpracr3)

static const ZnRomLoad glpracr3Load[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   11, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 glpracr3Init()
{
	return ZnInit(glpracr3Load, ZN_TECMO);
}

struct BurnDriver BurnDrvGlpracr3 = {
	"glpracr3", NULL, "coh1002m", NULL, "1999",
	"Gallop Racer 3 (Export)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, glpracr3RomInfo, glpracr3RomName, NULL, NULL, NULL, NULL, Glpracr2InputInfo, Glpracr2DIPInfo,
	glpracr3Init, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Gallop Racer 3 (Japan)

static struct BurnRomInfo glpracr3jRomDesc[] = {
	{ "gra3u119.119",                    0x0100000, 0xaba69017, BRF_PRG | BRF_ESS }, //  0
	{ "gra3u120.120",                    0x0100000, 0x8aa98d99, BRF_PRG | BRF_ESS }, //  1
	{ "gra3-0.216",                      0x0400000, 0xb405ee65, BRF_PRG | BRF_ESS }, //  2
	{ "gra3-1.217",                      0x0400000, 0xa06f05ac, BRF_PRG | BRF_ESS }, //  3
	{ "gra3-2.218",                      0x0400000, 0x31793f9b, BRF_PRG | BRF_ESS }, //  4
	{ "gra3-3.219",                      0x0400000, 0xd59fb3eb, BRF_PRG | BRF_ESS }, //  5
	{ "gra3-4.220",                      0x0400000, 0x59a0a105, BRF_PRG | BRF_ESS }, //  6
	{ "gra3-5.221",                      0x0400000, 0x4994fb17, BRF_PRG | BRF_ESS }, //  7
	{ "gra3-6.222",                      0x0400000, 0x1362c1af, BRF_PRG | BRF_ESS }, //  8
	{ "gra3-7.223",                      0x0400000, 0x73565e1f, BRF_PRG | BRF_ESS }, //  9
	{ "mg08",                            0x0000008, 0x679367fe, BRF_PRG | BRF_ESS }, // 10
};

STDROMPICKEXT(glpracr3j, glpracr3j, coh1002m)
STD_ROM_FN(glpracr3j)

static const ZnRomLoad glpracr3jLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   10, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 glpracr3jInit()
{
	return ZnInit(glpracr3jLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvGlpracr3j = {
	"glpracr3j", "glpracr3", "coh1002m", NULL, "1999",
	"Gallop Racer 3 (Japan)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, glpracr3jRomInfo, glpracr3jRomName, NULL, NULL, NULL, NULL, Glpracr2InputInfo, Glpracr2DIPInfo,
	glpracr3jInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Flame Gunner (Export)

static struct BurnRomInfo flamegunRomDesc[] = {
	{ "flamegun.119",                    0x0100000, 0xbc8e9e29, BRF_PRG | BRF_ESS }, //  0
	{ "flamegun.120",                    0x0100000, 0x387f3070, BRF_PRG | BRF_ESS }, //  1
	{ "fg00.216",                        0x0400000, 0xf33736ca, BRF_PRG | BRF_ESS }, //  2
	{ "fg01.217",                        0x0400000, 0x8980ff44, BRF_PRG | BRF_ESS }, //  3
	{ "fg02.218",                        0x0400000, 0x97d1b032, BRF_PRG | BRF_ESS }, //  4
	{ "fg03.219",                        0x0400000, 0xcf84508c, BRF_PRG | BRF_ESS }, //  5
	{ "fg04.220",                        0x0400000, 0x5cc333fa, BRF_PRG | BRF_ESS }, //  6
	{ "fg05.221",                        0x0400000, 0x9490bc1b, BRF_PRG | BRF_ESS }, //  7
	{ "fg06.222",                        0x0400000, 0x8c29b754, BRF_PRG | BRF_ESS }, //  8
	{ "fg07.223",                        0x0400000, 0xf62cefe8, BRF_PRG | BRF_ESS }, //  9
	{ "fg08.323",                        0x0400000, 0x855959b4, BRF_PRG | BRF_ESS }, // 10
	{ "fg09.324",                        0x0400000, 0x82f129b4, BRF_PRG | BRF_ESS }, // 11
	{ "fg0a.325",                        0x0400000, 0xf8d2b20c, BRF_PRG | BRF_ESS }, // 12
	{ "fb0b.326",                        0x0400000, 0xad78ec79, BRF_PRG | BRF_ESS }, // 13
	{ "mg06",                            0x0000008, 0xa10556fe, BRF_PRG | BRF_ESS }, // 14
};

STDROMPICKEXT(flamegun, flamegun, coh1002m)
STD_ROM_FN(flamegun)

static const ZnRomLoad flamegunLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   10, ZR_BANKED, Z_LOAD,             0x2400000, 0x0400000 },
	{   11, ZR_BANKED, Z_LOAD,             0x2800000, 0x0400000 },
	{   12, ZR_BANKED, Z_LOAD,             0x2c00000, 0x0400000 },
	{   13, ZR_BANKED, Z_LOAD,             0x3000000, 0x0400000 },
	{   14, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 flamegunInit()
{
	return ZnInit(flamegunLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvFlamegun = {
	"flamegun", NULL, "coh1002m", NULL, "1999",
	"Flame Gunner (Export)\0", NULL, "Gaps Inc.", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, flamegunRomInfo, flamegunRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	flamegunInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Flame Gunner (Japan)

static struct BurnRomInfo flamegunjRomDesc[] = {
	{ "fg_1.119",                        0x0100000, 0x1f2aa527, BRF_PRG | BRF_ESS }, //  0
	{ "fg_2.120",                        0x0100000, 0xa2cd4cad, BRF_PRG | BRF_ESS }, //  1
	{ "fg00.216",                        0x0400000, 0xf33736ca, BRF_PRG | BRF_ESS }, //  2
	{ "fg01.217",                        0x0400000, 0x8980ff44, BRF_PRG | BRF_ESS }, //  3
	{ "fg02.218",                        0x0400000, 0x97d1b032, BRF_PRG | BRF_ESS }, //  4
	{ "fg03.219",                        0x0400000, 0xcf84508c, BRF_PRG | BRF_ESS }, //  5
	{ "fg04.220",                        0x0400000, 0x5cc333fa, BRF_PRG | BRF_ESS }, //  6
	{ "fg05.221",                        0x0400000, 0x9490bc1b, BRF_PRG | BRF_ESS }, //  7
	{ "fg06.222",                        0x0400000, 0x8c29b754, BRF_PRG | BRF_ESS }, //  8
	{ "fg07.223",                        0x0400000, 0xf62cefe8, BRF_PRG | BRF_ESS }, //  9
	{ "fg08.323",                        0x0400000, 0x855959b4, BRF_PRG | BRF_ESS }, // 10
	{ "fg09.324",                        0x0400000, 0x82f129b4, BRF_PRG | BRF_ESS }, // 11
	{ "fg0a.325",                        0x0400000, 0xf8d2b20c, BRF_PRG | BRF_ESS }, // 12
	{ "fb0b.326",                        0x0400000, 0xad78ec79, BRF_PRG | BRF_ESS }, // 13
	{ "mg06",                            0x0000008, 0xa10556fe, BRF_PRG | BRF_ESS }, // 14
};

STDROMPICKEXT(flamegunj, flamegunj, coh1002m)
STD_ROM_FN(flamegunj)

static const ZnRomLoad flamegunjLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x3800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{   10, ZR_BANKED, Z_LOAD,             0x2400000, 0x0400000 },
	{   11, ZR_BANKED, Z_LOAD,             0x2800000, 0x0400000 },
	{   12, ZR_BANKED, Z_LOAD,             0x2c00000, 0x0400000 },
	{   13, ZR_BANKED, Z_LOAD,             0x3000000, 0x0400000 },
	{   14, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 flamegunjInit()
{
	return ZnInit(flamegunjLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvFlamegunj = {
	"flamegunj", "flamegun", "coh1002m", NULL, "1999",
	"Flame Gunner (Japan)\0", NULL, "Gaps Inc.", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SHOOT, 0,
	NULL, flamegunjRomInfo, flamegunjRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	flamegunjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Logic Pro Adventure (Japan)

static struct BurnRomInfo lpadvRomDesc[] = {
	{ "lp_3.u0119",                      0x0100000, 0x18cade44, BRF_PRG | BRF_ESS }, //  0
	{ "lp_4.u0120",                      0x0100000, 0x12fffc02, BRF_PRG | BRF_ESS }, //  1
	{ "rp00.u0216",                      0x0400000, 0xd759d0d4, BRF_PRG | BRF_ESS }, //  2
	{ "rp01.u0217",                      0x0400000, 0x5be576e1, BRF_PRG | BRF_ESS }, //  3
	{ "mg07",                            0x0000008, 0xafec0e8e, BRF_PRG | BRF_ESS }, //  4
};

STDROMPICKEXT(lpadv, lpadv, coh1002m)
STD_ROM_FN(lpadv)

static const ZnRomLoad lpadvLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1000000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 lpadvInit()
{
	return ZnInit(lpadvLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvLpadv = {
	"lpadv", NULL, "coh1002m", NULL, "1999",
	"Logic Pro Adventure (Japan)\0", NULL, "Amuse World", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, lpadvRomInfo, lpadvRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	lpadvInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// The Block Kuzushi (Japan)

static struct BurnRomInfo tblkkuzuRomDesc[] = {
	{ "tbk.u119",                        0x0100000, 0x621b07e1, BRF_PRG | BRF_ESS }, //  0
	{ "tbk.u120",                        0x0100000, 0xbb390f7d, BRF_PRG | BRF_ESS }, //  1
	{ "tbk.u0216",                       0x0400000, 0x41f8285f, BRF_PRG | BRF_ESS }, //  2
	{ "mg12",                            0x0000008, 0x584e6ea2, BRF_PRG | BRF_ESS }, //  3
};

STDROMPICKEXT(tblkkuzu, tblkkuzu, coh1002m)
STD_ROM_FN(tblkkuzu)

static const ZnRomLoad tblkkuzuLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 tblkkuzuInit()
{
	return ZnInit(tblkkuzuLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvTblkkuzu = {
	"tblkkuzu", NULL, "coh1002m", NULL, "2000",
	"The Block Kuzushi (Japan)\0", NULL, "Tamsoft / D3 Publisher", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_BREAKOUT, 0,
	NULL, tblkkuzuRomInfo, tblkkuzuRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	tblkkuzuInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// 1 on 1 Government (Japan)

static struct BurnRomInfo zn1on1govRomDesc[] = {
	{ "1on1.u119",                       0x0100000, 0x10aecc19, BRF_PRG | BRF_ESS }, //  0
	{ "1on1.u120",                       0x0100000, 0xeea158bd, BRF_PRG | BRF_ESS }, //  1
	{ "oog-0.u0217",                     0x0400000, 0x8b42f365, BRF_PRG | BRF_ESS }, //  2
	{ "oog-1.u0218",                     0x0400000, 0x65162f46, BRF_PRG | BRF_ESS }, //  3
	{ "oog-2.u0219",                     0x0400000, 0x14cf3a84, BRF_PRG | BRF_ESS }, //  4
	{ "oog-3.u0220",                     0x0400000, 0x9a45f6ff, BRF_PRG | BRF_ESS }, //  5
	{ "oog-4.u0221",                     0x0400000, 0xba20a1fd, BRF_PRG | BRF_ESS }, //  6
	{ "oog-5.u0222",                     0x0400000, 0xeed1953d, BRF_PRG | BRF_ESS }, //  7
	{ "oog-6.u0223",                     0x0400000, 0xf74f38b6, BRF_PRG | BRF_ESS }, //  8
	{ "oog-7.u0323",                     0x0400000, 0x0e58777c, BRF_PRG | BRF_ESS }, //  9
	{ "at28c16",                         0x0000800, 0xfe992f29, BRF_PRG | BRF_ESS }, // 10
	{ "mg10",                            0x0000008, 0x8a73da40, BRF_PRG | BRF_ESS }, // 11
};

STDROMPICKEXT(zn1on1gov, zn1on1gov, coh1002m)
STD_ROM_FN(zn1on1gov)

static const ZnRomLoad zn1on1govLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1800000, 0x0400000 },
	{    7, ZR_BANKED, Z_LOAD,             0x1c00000, 0x0400000 },
	{    8, ZR_BANKED, Z_LOAD,             0x2000000, 0x0400000 },
	{    9, ZR_BANKED, Z_LOAD,             0x2400000, 0x0400000 },
	{   10, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{   11, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 zn1on1govInit()
{
	return ZnInit(zn1on1govLoad, ZN_TECMO);
}

struct BurnDriver BurnDrv1on1gov = {
	"1on1gov", NULL, "coh1002m", NULL, "2000",
	"1 on 1 Government (Japan)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 4, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSMISC, 0,
	NULL, zn1on1govRomInfo, zn1on1govRomName, NULL, NULL, NULL, NULL, ZnInputInfo, ZnDIPInfo,
	zn1on1govInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Tecmo World Cup Millennium (Japan)

static struct BurnRomInfo twcupmilRomDesc[] = {
	{ "twm-ep.119",                      0x0100000, 0x5f2908fb, BRF_PRG | BRF_ESS }, //  0
	{ "twm-ep.120",                      0x0100000, 0x1a0ef17a, BRF_PRG | BRF_ESS }, //  1
	{ "twm-0.216",                       0x0400000, 0x39cbc56a, BRF_PRG | BRF_ESS }, //  2
	{ "twm-1.217",                       0x0400000, 0xfae0687a, BRF_PRG | BRF_ESS }, //  3
	{ "twm-2.218",                       0x0400000, 0xcb852264, BRF_PRG | BRF_ESS }, //  4
	{ "twm-3.219",                       0x0400000, 0x7c9f6925, BRF_PRG | BRF_ESS }, //  5
	{ "twm-4.220",                       0x0400000, 0x17cd0ec9, BRF_PRG | BRF_ESS }, //  6
	{ "mg13",                            0x0000008, 0x5778418e, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(twcupmil, twcupmil, coh1002m)
STD_ROM_FN(twcupmil)

static const ZnRomLoad twcupmilLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    4, ZR_BANKED, Z_LOAD,             0x0c00000, 0x0400000 },
	{    5, ZR_BANKED, Z_LOAD,             0x1000000, 0x0400000 },
	{    6, ZR_BANKED, Z_LOAD,             0x1400000, 0x0400000 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 twcupmilInit()
{
	return ZnInit(twcupmilLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvTwcupmil = {
	"twcupmil", NULL, "coh1002m", NULL, "2000",
	"Tecmo World Cup Millennium (Japan)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SPORTSFOOTBALL, 0,
	NULL, twcupmilRomInfo, twcupmilRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	twcupmilInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Monster Farm Jump (Japan)

static struct BurnRomInfo mfjumpRomDesc[] = {
	{ "mfj-o.119",                       0x0100000, 0x0d724dc5, BRF_PRG | BRF_ESS }, //  0
	{ "mfj-e.120",                       0x0100000, 0x86292bca, BRF_PRG | BRF_ESS }, //  1
	{ "mfj.216",                         0x0400000, 0x0d518dba, BRF_PRG | BRF_ESS }, //  2
	{ "mg14",                            0x0000008, 0x5fa9a8c2, BRF_PRG | BRF_ESS }, //  3
};

STDROMPICKEXT(mfjump, mfjump, coh1002m)
STD_ROM_FN(mfjump)

static const ZnRomLoad mfjumpLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x2800000 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD16_BYTE,      0x0000001, 0x0100000 },
	{    1, ZR_BANKED, Z_LOAD16_BYTE,      0x0000000, 0x0100000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0400000, 0x0400000 },
	{    3, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 mfjumpInit()
{
	return ZnInit(mfjumpLoad, ZN_TECMO);
}

struct BurnDriver BurnDrvMfjump = {
	"mfjump", NULL, "coh1002m", NULL, "2001",
	"Monster Farm Jump (Japan)\0", NULL, "Tecmo", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_ACTION, 0,
	NULL, mfjumpRomInfo, mfjumpRomName, NULL, NULL, NULL, NULL, Zn2pInputInfo, Zn2pDIPInfo,
	mfjumpInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};


// Brave Blade (World)

static struct BurnRomInfo brvbladeRomDesc[] = {
	{ "flash0.021",                      0x0200000, 0x97e12c63, BRF_PRG | BRF_ESS }, //  0
	{ "flash1.024",                      0x0200000, 0xd9d40a34, BRF_PRG | BRF_ESS }, //  1
	{ "ra-bbl_rom1.028",                 0x0400000, 0x418535e0, BRF_PRG | BRF_ESS }, //  2
	{ "spu1u412.bin",                    0x0080000, 0x6408b5b2, BRF_PRG | BRF_ESS }, //  3
	{ "spu0u049.bin",                    0x0080000, 0xc9df8ed9, BRF_PRG | BRF_ESS }, //  4
	{ "ra-bbl_rom2.336",                 0x0400000, 0xcd052c02, BRF_SND }, //  5
	{ "at28c16_world",                   0x0000800, 0xfe7f7d34, BRF_PRG | BRF_ESS }, //  6
	{ "mg11",                            0x0000008, 0x56d917de, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(brvblade, brvblade, coh1002m)
STD_ROM_FN(brvblade)

static const ZnRomLoad brvbladeLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0100000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD,             0x0000000, 0x0200000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0200000, 0x0200000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    4, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    5, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 brvbladeInit()
{
	return ZnInit(brvbladeLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBrvblade = {
	"brvblade", NULL, "coh1002m", NULL, "2000",
	"Brave Blade (World)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, brvbladeRomInfo, brvbladeRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	brvbladeInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};


// Brave Blade (USA)

static struct BurnRomInfo brvbladeuRomDesc[] = {
	{ "flash0.021",                      0x0200000, 0x97e12c63, BRF_PRG | BRF_ESS }, //  0
	{ "flash1.024",                      0x0200000, 0xd9d40a34, BRF_PRG | BRF_ESS }, //  1
	{ "ra-bbl_rom1.028",                 0x0400000, 0x418535e0, BRF_PRG | BRF_ESS }, //  2
	{ "spu1u412.bin",                    0x0080000, 0x6408b5b2, BRF_PRG | BRF_ESS }, //  3
	{ "spu0u049.bin",                    0x0080000, 0xc9df8ed9, BRF_PRG | BRF_ESS }, //  4
	{ "ra-bbl_rom2.336",                 0x0400000, 0xcd052c02, BRF_SND }, //  5
	{ "at28c16_usa",                     0x0000800, 0x0a2c042f, BRF_PRG | BRF_ESS }, //  6
	{ "mg11",                            0x0000008, 0x56d917de, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(brvbladeu, brvbladeu, coh1002m)
STD_ROM_FN(brvbladeu)

static const ZnRomLoad brvbladeuLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0100000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD,             0x0000000, 0x0200000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0200000, 0x0200000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    4, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    5, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 brvbladeuInit()
{
	return ZnInit(brvbladeuLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBrvbladeu = {
	"brvbladeu", "brvblade", "coh1002m", NULL, "2000",
	"Brave Blade (USA)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, brvbladeuRomInfo, brvbladeuRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	brvbladeuInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};


// Brave Blade (Asia)

static struct BurnRomInfo brvbladeaRomDesc[] = {
	{ "flash0.021",                      0x0200000, 0x97e12c63, BRF_PRG | BRF_ESS }, //  0
	{ "flash1.024",                      0x0200000, 0xd9d40a34, BRF_PRG | BRF_ESS }, //  1
	{ "ra-bbl_rom1.028",                 0x0400000, 0x418535e0, BRF_PRG | BRF_ESS }, //  2
	{ "spu1u412.bin",                    0x0080000, 0x6408b5b2, BRF_PRG | BRF_ESS }, //  3
	{ "spu0u049.bin",                    0x0080000, 0xc9df8ed9, BRF_PRG | BRF_ESS }, //  4
	{ "ra-bbl_rom2.336",                 0x0400000, 0xcd052c02, BRF_SND }, //  5
	{ "at28c16_asia",                    0x0000800, 0xadb1aa3d, BRF_PRG | BRF_ESS }, //  6
	{ "mg11",                            0x0000008, 0x56d917de, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(brvbladea, brvbladea, coh1002m)
STD_ROM_FN(brvbladea)

static const ZnRomLoad brvbladeaLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0100000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD,             0x0000000, 0x0200000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0200000, 0x0200000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    4, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    5, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 brvbladeaInit()
{
	return ZnInit(brvbladeaLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBrvbladea = {
	"brvbladea", "brvblade", "coh1002m", NULL, "2000",
	"Brave Blade (Asia)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, brvbladeaRomInfo, brvbladeaRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	brvbladeaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};


// Brave Blade (Japan)

static struct BurnRomInfo brvbladejRomDesc[] = {
	{ "flash0.021",                      0x0200000, 0x97e12c63, BRF_PRG | BRF_ESS }, //  0
	{ "flash1.024",                      0x0200000, 0xd9d40a34, BRF_PRG | BRF_ESS }, //  1
	{ "ra-bbl_rom1.028",                 0x0400000, 0x418535e0, BRF_PRG | BRF_ESS }, //  2
	{ "spu1u412.bin",                    0x0080000, 0x6408b5b2, BRF_PRG | BRF_ESS }, //  3
	{ "spu0u049.bin",                    0x0080000, 0xc9df8ed9, BRF_PRG | BRF_ESS }, //  4
	{ "ra-bbl_rom2.336",                 0x0400000, 0xcd052c02, BRF_SND }, //  5
	{ "at28c16_japan",                   0x0000800, 0x59e2d326, BRF_PRG | BRF_ESS }, //  6
	{ "mg11",                            0x0000008, 0x56d917de, BRF_PRG | BRF_ESS }, //  7
};

STDROMPICKEXT(brvbladej, brvbladej, coh1002m)
STD_ROM_FN(brvbladej)

static const ZnRomLoad brvbladejLoad[] = {
	{ 0x00, ZR_BANKED, Z_SIZE,             0x0000000, 0x1800000 },
	{ 0x00, ZR_AUDIO,  Z_SIZE,             0x0000000, 0x0100000 },
	{ 0x00, ZR_YMF,    Z_SIZE,             0x0000000, 0x0400000 },
	{ 0x00, ZR_EEPROM, Z_SIZE,             0x0000000, 0x0000800 },
	{ 0x00, ZR_CAT702, Z_SIZE,             0x0000000, 0x0000008 },
	{    0, ZR_BANKED, Z_LOAD,             0x0000000, 0x0200000 },
	{    1, ZR_BANKED, Z_LOAD,             0x0200000, 0x0200000 },
	{    2, ZR_BANKED, Z_LOAD,             0x0800000, 0x0400000 },
	{    3, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000001, 0x0080000 },
	{    4, ZR_AUDIO,  Z_LOAD16_BYTE,      0x0000000, 0x0080000 },
	{    5, ZR_YMF,    Z_LOAD,             0x0000000, 0x0400000 },
	{    6, ZR_EEPROM, Z_LOAD,             0x0000000, 0x0000800 },
	{    7, ZR_CAT702, Z_LOAD,             0x0000000, 0x0000008 },
	{ -1, 0, 0, 0, 0 }
};

static INT32 brvbladejInit()
{
	return ZnInit(brvbladejLoad, ZN_RAIZING);
}

struct BurnDriver BurnDrvBrvbladej = {
	"brvbladej", "brvblade", "coh1002m", NULL, "2000",
	"Brave Blade (Japan)\0", NULL, "Eighting / Raizing", "ZN-1",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, brvbladejRomInfo, brvbladejRomName, NULL, NULL, NULL, NULL, Znt2pInputInfo, Znt2pDIPInfo,
	brvbladejInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};


// Taito G-NET
#define GNET_BIOS_ROMS \
	{ "m534002c-60.ic353",                               0x080000, 0x03967fa7, BRF_BIOS | BRF_ESS }, \
	{ "tt10.ic652",                                      0x000008, 0x235510b1, BRF_BIOS | BRF_ESS }, \
	{ "tt16.u17",                                        0x000008, 0x6bb167b3, BRF_BIOS | BRF_ESS }, \
	{ "flash.u30",                                       0x200000, 0xc48c8236, BRF_BIOS | BRF_ESS }, \
	{ "f35-01_m27c800_v1.bin",                           0x100000, 0xcd15cc30, BRF_BIOS | BRF_OPT }, \
	{ "f35-01_m27c800.bin",                              0x100000, 0x6225ec11, BRF_BIOS | BRF_OPT }, \
	{ "f35-01_m27c800_modbios_mb-2009_dump_by_aje_fr.bin", 0x100000, 0x6367aedf, BRF_BIOS | BRF_OPT }, \
	{ "f35-01_m27c800_modbios_mb-2011.bin",              0x100000, 0xf98ae118, BRF_BIOS | BRF_OPT },

static struct BurnRomInfo coh3002tRomDesc[] = {
	GNET_BIOS_ROMS
};

STD_ROM_PICK(coh3002t)
STD_ROM_FN(coh3002t)

struct BurnDriver BurnDrvCoh3002t = {
	"coh3002t", NULL, NULL, NULL, "1998",
	"Taito G-NET\0", "BIOS only", "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh3002tRomInfo, coh3002tRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};

static struct BurnRomInfo coh1002tRomDesc[] = {
	{ "m534002c-14.ic353",                               0x080000, 0xe3f23b6e, BRF_BIOS | BRF_ESS },
	{ "tt01.ic652",                                      0x000008, 0xdaac13e7, BRF_BIOS | BRF_ESS },
	{ "tt99.u17",                                        0x000008, 0x2989b6eb, BRF_BIOS | BRF_ESS },
	{ "flash.u30",                                       0x200000, 0x9100dbf2, BRF_BIOS | BRF_ESS },
};

STD_ROM_PICK(coh1002t)
STD_ROM_FN(coh1002t)

struct BurnDriver BurnDrvCoh1002t = {
	"coh1002t", NULL, NULL, NULL, "1999",
	"Taito G-NET (COH-1002T)\0", "BIOS only", "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_SONY_PSX_ARCADE, GBF_BIOS, 0,
	NULL, coh1002tRomInfo, coh1002tRomName, NULL, NULL, NULL, NULL, NULL, NULL,
	NULL, NULL, NULL, NULL, NULL, NULL, 0x8000,
	640, 480, 4, 3
};

#define GN_DIP_BIOS(def) \
	{0x01, 0xff, 0xff, def, NULL				}, \
	{0   , 0xfe, 0   ,    2, "BIOS Flash (JP1)"	}, \
	{0x01, 0x01, 0x01, 0x00, "Off"				}, \
	{0x01, 0x01, 0x01, 0x01, "On"				}, \
	{0   , 0xfe, 0   ,    4, "BIOS Flasher"		}, \
	{0x01, 0x01, 0x30, 0x00, "v1"				}, \
	{0x01, 0x01, 0x30, 0x10, "v2"				}, \
	{0x01, 0x01, 0x30, 0x20, "MB2009"			}, \
	{0x01, 0x01, 0x30, 0x30, "MB2011"			}, \
	ZOOM_DIP_DSP

#define GN_DIP_ZNT2P \
	{0x00, 0xff, 0xff, 0x0f, NULL				}, \
	{0   , 0xfe, 0   ,    2, "Service Mode"		}, \
	{0x00, 0x01, 0x02, 0x02, "Off"				}, \
	{0x00, 0x01, 0x02, 0x00, "On"				}, \
	{0   , 0xfe, 0   ,    2, "Test Mode"		}, \
	{0x00, 0x01, 0x08, 0x08, "Off"				}, \
	{0x00, 0x01, 0x08, 0x00, "On"				},

#define GN_DIP_AEROFGTS \
	{0x00, 0xff, 0xff, 0x0f, NULL				}, \
	{0   , 0xfe, 0   ,    2, "Service Mode"		}, \
	{0x00, 0x01, 0x02, 0x02, "Off"				}, \
	{0x00, 0x01, 0x02, 0x00, "On"				}, \
	{0   , 0xfe, 0   ,    2, "Test Mode"		}, \
	{0x00, 0x01, 0x04, 0x04, "Off"				}, \
	{0x00, 0x01, 0x04, 0x00, "On"				}, \
	{0   , 0xfe, 0   ,    2, "Save"				}, \
	{0x00, 0x01, 0x08, 0x08, "Yes"				}, \
	{0x00, 0x01, 0x08, 0x00, "No"				},

static const ZnRomLoad gnetLoad[] = {
	{ -1, 0, 0, 0, 0 }
};
static struct BurnDIPInfo GnZnt2p00DIPList[] =
{
	DIP_OFFSET(0x00)
	GN_DIP_ZNT2P
	GN_DIP_BIOS(0x00)
};
static struct BurnDIPInfo GnZnt2p11DIPList[] =
{
	DIP_OFFSET(0x00)
	GN_DIP_ZNT2P
	GN_DIP_BIOS(0x11)
};
static struct BurnDIPInfo GnAerofgts31DIPList[] =
{
	DIP_OFFSET(0x00)
	GN_DIP_AEROFGTS
	GN_DIP_BIOS(0x31)
};
static struct BurnDIPInfo GnZnt2p31DIPList[] =
{
	DIP_OFFSET(0x00)
	GN_DIP_ZNT2P
	GN_DIP_BIOS(0x31)
};
static struct BurnDIPInfo GnCoh1002tDIPList[] =
{
	DIP_OFFSET(0x00)
	GN_DIP_ZNT2P
	{0x01, 0xff, 0xff, 0x00, NULL				},
	ZOOM_DIP_DSP
};
ZN_DIPINFO(Znt2pGnZnt2p00, Znt2p, GnZnt2p00)
ZN_DIPINFO(Znt2pGnZnt2p11, Znt2p, GnZnt2p11)
ZN_DIPINFO(GobyrcGnZnt2p00, Gobyrc, GnZnt2p00)
ZN_DIPINFO(MawasundaGnCoh1002t, Mawasunda, GnCoh1002t)
ZN_DIPINFO(RaystormGnAerofgts31, Raystorm, GnAerofgts31)
//ZN_DIPINFO(Znt2pGnZnt2p31, Znt2p, GnZnt2p31)
//ZN_DIPINFO(RaystormGnZnt2p31, Raystorm, GnZnt2p31)

// Chaos Heat (V2.09O 1998/10/02 17:00)

static struct BurnRomInfo chaosheaRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(chaoshea, chaoshea, coh3002t)
STD_ROM_FN(chaoshea)

static struct BurnHDDInfo chaosheaHDDDesc[] = {
	{ "chaosheat", "c13b7d7025eee05f1f696d108801c7bafb3f1356" }
};

STD_HDD_PICK(chaoshea)
STD_HDD_FN(chaoshea)

static INT32 chaosheaInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvChaoshea = {
	"chaoshea", NULL, "coh3002t", NULL, "1998",
	"Chaos Heat (V2.09O 1998/10/02 17:00)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SCRFIGHT, 0,
	NULL, chaosheaRomInfo, chaosheaRomName, chaosheaHDDInfo, chaosheaHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	chaosheaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Chaos Heat (V2.08J 1998/09/25 17:00)

static struct BurnRomInfo chaosheajRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(chaosheaj, chaosheaj, coh3002t)
STD_ROM_FN(chaosheaj)

static struct BurnHDDInfo chaosheajHDDDesc[] = {
	{ "chaosheatj", "2f211ac08675ea8ec33c7659a13951db94eaa627" }
};

STD_HDD_PICK(chaosheaj)
STD_HDD_FN(chaosheaj)

static INT32 chaosheajInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvChaosheaj = {
	"chaosheaj", "chaoshea", "coh3002t", NULL, "1998",
	"Chaos Heat (V2.08J 1998/09/25 17:00)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_SCRFIGHT, 0,
	NULL, chaosheajRomInfo, chaosheajRomName, chaosheajHDDInfo, chaosheajHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	chaosheajInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// RayCrisis (V2.03O 1998/11/15 15:43)

static struct BurnRomInfo raycrisRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(raycris, raycris, coh3002t)
STD_ROM_FN(raycris)

static struct BurnHDDInfo raycrisHDDDesc[] = {
	{ "raycris", "9d255710c87c3286542d357820d828807cc6ca07" }
};

STD_HDD_PICK(raycris)
STD_HDD_FN(raycris)

static INT32 raycrisInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvRaycris = {
	"raycris", NULL, "coh3002t", NULL, "1998",
	"RayCrisis (V2.03O 1998/11/15 15:43)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, raycrisRomInfo, raycrisRomName, raycrisHDDInfo, raycrisHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	raycrisInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// RayCrisis (V2.03J 1998/11/15 15:43)

static struct BurnRomInfo raycrisjRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(raycrisj, raycrisj, coh3002t)
STD_ROM_FN(raycrisj)

static struct BurnHDDInfo raycrisjHDDDesc[] = {
	{ "raycrisj", "015cb0e6c4421cc38809de28c4793b4491386aee" }
};

STD_HDD_PICK(raycrisj)
STD_HDD_FN(raycrisj)

static INT32 raycrisjInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvRaycrisj = {
	"raycrisj", "raycris", "coh3002t", NULL, "1998",
	"RayCrisis (V2.03J 1998/11/15 15:43)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, raycrisjRomInfo, raycrisjRomName, raycrisjHDDInfo, raycrisjHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	raycrisjInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Super Puzzle Bobble (V2.05O 1999/2/24 18:00)

static struct BurnRomInfo spuzboblRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(spuzbobl, spuzbobl, coh3002t)
STD_ROM_FN(spuzbobl)

static struct BurnHDDInfo spuzboblHDDDesc[] = {
	{ "spuzbobl", "1b1c72fb7e5656021485fefaef8f2ba48e2b4ea8" }
};

STD_HDD_PICK(spuzbobl)
STD_HDD_FN(spuzbobl)

static INT32 spuzboblInit()
{
	gnet_card_type = GN_CARD_TAITO2;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvSpuzbobl = {
	"spuzbobl", NULL, "coh3002t", NULL, "1999",
	"Super Puzzle Bobble (V2.05O 1999/2/24 18:00)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, spuzboblRomInfo, spuzboblRomName, spuzboblHDDInfo, spuzboblHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	spuzboblInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Super Puzzle Bobble (V2.04J 1999/2/17 02:10)

static struct BurnRomInfo spuzbobljRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(spuzboblj, spuzboblj, coh3002t)
STD_ROM_FN(spuzboblj)

static struct BurnHDDInfo spuzbobljHDDDesc[] = {
	{ "spuzbobj", "dac433cf88543d2499bf797d7406b82ae4338726" }
};

STD_HDD_PICK(spuzboblj)
STD_HDD_FN(spuzboblj)

static INT32 spuzbobljInit()
{
	gnet_card_type = GN_CARD_TAITO2;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvSpuzboblj = {
	"spuzboblj", "spuzbobl", "coh3002t", NULL, "1999",
	"Super Puzzle Bobble (V2.04J 1999/2/17 02:10)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, spuzbobljRomInfo, spuzbobljRomName, spuzbobljHDDInfo, spuzbobljHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	spuzbobljInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Flip Maze (V2.04J 1999/09/02 20:00)

static struct BurnRomInfo flipmazeRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(flipmaze, flipmaze, coh3002t)
STD_ROM_FN(flipmaze)

static struct BurnHDDInfo flipmazeHDDDesc[] = {
	{ "flipmaze", "423b6c06f4f2d9a608ce20b61a3ac11687d22c40" }
};

STD_HDD_PICK(flipmaze)
STD_HDD_FN(flipmaze)

static INT32 flipmazeInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvFlipmaze = {
	"flipmaze", NULL, "coh3002t", NULL, "1999",
	"Flip Maze (V2.04J 1999/09/02 20:00)\0", NULL, "MOSS / Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, flipmazeRomInfo, flipmazeRomName, flipmazeHDDInfo, flipmazeHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	flipmazeInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Go By RC (V2.03O 1999/05/25 13:31)

static struct BurnRomInfo gobyrcRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(gobyrc, gobyrc, coh3002t)
STD_ROM_FN(gobyrc)

static struct BurnHDDInfo gobyrcHDDDesc[] = {
	{ "gobyrc", "0bee1f495fc8b033fd56aad9260ae94abb35eb58" }
};

STD_HDD_PICK(gobyrc)
STD_HDD_FN(gobyrc)

static INT32 gobyrcInit()
{
	gnet_card_type = GN_CARD_TAITO2;
	gnet_has_zoom = 1;
	zn_rc_controller = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvGobyrc = {
	"gobyrc", NULL, "coh3002t", NULL, "1999",
	"Go By RC (V2.03O 1999/05/25 13:31)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 1, HARDWARE_SONY_PSX_ARCADE, GBF_RACING, 0,
	NULL, gobyrcRomInfo, gobyrcRomName, gobyrcHDDInfo, gobyrcHDDName, NULL, NULL, GobyrcInputInfo, GobyrcGnZnt2p00DIPInfo,
	gobyrcInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// RC De Go (V2.03J 1999/05/22 19:29)

static struct BurnRomInfo rcdegoRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(rcdego, rcdego, coh3002t)
STD_ROM_FN(rcdego)

static struct BurnHDDInfo rcdegoHDDDesc[] = {
	{ "rcdego", "9e177f2a3954cfea0c8c5a288e116324d10f5dd1" }
};

STD_HDD_PICK(rcdego)
STD_HDD_FN(rcdego)

static INT32 rcdegoInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	zn_rc_controller = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvRcdego = {
	"rcdego", "gobyrc", "coh3002t", NULL, "1999",
	"RC De Go (V2.03J 1999/05/22 19:29)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SONY_PSX_ARCADE, GBF_RACING, 0,
	NULL, rcdegoRomInfo, rcdegoRomName, rcdegoHDDInfo, rcdegoHDDName, NULL, NULL, GobyrcInputInfo, GobyrcGnZnt2p00DIPInfo,
	rcdegoInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Shikigami no Shiro (V2.03J 2001/08/07 18:11)

static struct BurnRomInfo shikigamRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(shikigam, shikigam, coh3002t)
STD_ROM_FN(shikigam)

static struct BurnHDDInfo shikigamHDDDesc[] = {
	{ "shikigam", "fa49a0bc47f5cb7c30d7e49e2c3696b21bafb840" }
};

STD_HDD_PICK(shikigam)
STD_HDD_FN(shikigam)

static INT32 shikigamInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvShikigam = {
	"shikigam", NULL, "coh3002t", NULL, "2001",
	"Shikigami no Shiro (V2.03J 2001/08/07 18:11)\0", NULL, "Alfa System / Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, shikigamRomInfo, shikigamRomName, shikigamHDDInfo, shikigamHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	shikigamInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};

// Shikigami no Shiro - internal build (V1.02J 2001/09/27 18:45)

static struct BurnRomInfo shikigamaRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(shikigama, shikigama, coh3002t)
STD_ROM_FN(shikigama)

static struct BurnHDDInfo shikigamaHDDDesc[] = {
	{ "shikigama", "a6fe194c86730963301be9710782ca4ac1bf3e8d" }
};

STD_HDD_PICK(shikigama)
STD_HDD_FN(shikigama)

static INT32 shikigamaInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvShikigama = {
	"shikigama", "shikigam", "coh3002t", NULL, "2001",
	"Shikigami no Shiro - internal build (V1.02J 2001/09/27 18:45)\0", NULL, "Alfa System / Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, shikigamaRomInfo, shikigamaRomName, shikigamaHDDInfo, shikigamaHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	shikigamaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};

// Mawasunda!! (V2.08J 2000/02/01 11:02:54)

static struct BurnRomInfo mawasundaRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(mawasunda, mawasunda, coh1002t)
STD_ROM_FN(mawasunda)

static struct BurnHDDInfo mawasundaHDDDesc[] = {
	{ "e83-01__", "ae5b14186905c93401ca65231dec43724df7957a" }
};

STD_HDD_PICK(mawasunda)
STD_HDD_FN(mawasunda)

static INT32 mawasundaInit()
{
	gnet_card_type = GN_CARD_TAITOCF;
	gnet_has_zoom = 1;
	zn_handles = 1;
	BurnTrackballInit(2);
	BurnWheelFeedbackInit(2);
	return ZnInit(gnetLoad, ZN_GNET_ZN1);
}

struct BurnDriver BurnDrvMawasunda = {
	"mawasunda", NULL, "coh1002t", NULL, "2000",
	"Mawasunda!! (V2.08J 2000/02/01 11:02:54)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_MISC, 0,
	NULL, mawasundaRomInfo, mawasundaRomName, mawasundaHDDInfo, mawasundaHDDName, NULL, NULL, MawasundaInputInfo, MawasundaGnCoh1002tDIPInfo,
	mawasundaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Space Invaders Anniversary (V2.02J 2003/09/12 20:00)

static struct BurnRomInfo siannivRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(sianniv, sianniv, coh3002t)
STD_ROM_FN(sianniv)

static struct BurnHDDInfo siannivHDDDesc[] = {
	{ "sianniv", "1e08b813190a9e1baf29bc16884172d6c8da7ae3" }
};

STD_HDD_PICK(sianniv)
STD_HDD_FN(sianniv)

static INT32 siannivInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 0;
	INT32 nRet = ZnInit(gnetLoad, ZN_GNET);

	// The loader starts it with the interrupts on. Clearing its memory it also
	// clears the loader's interrupt handler, and the next vblank crashes it.
	if (nRet == 0) PsxSetIrqOffLoop(0x80010008, 0x80010028);

	return nRet;
}

struct BurnDriver BurnDrvSianniv = {
	"sianniv", NULL, "coh3002t", NULL, "2003",
	"Space Invaders Anniversary (V2.02J 2003/09/12 20:00)\0", NULL, "Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, siannivRomInfo, siannivRomName, siannivHDDInfo, siannivHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	siannivInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};

// Kollon (V2.04JC 2003/11/01 12:00)

static struct BurnRomInfo kolloncRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(kollonc, kollonc, coh3002t)
STD_ROM_FN(kollonc)

static struct BurnHDDInfo kolloncHDDDesc[] = {
	{ "kollonc", "ce62181659701cfb8f7c564870ab902be4d8e060" }
};

STD_HDD_PICK(kollonc)
STD_HDD_FN(kollonc)

static INT32 kolloncInit()
{
	gnet_card_type = GN_CARD_TAITOCF;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvKollonc = {
	"kollonc", NULL, "coh3002t", NULL, "2003",
	"Kollon (V2.04JC 2003/11/01 12:00)\0", "Set BIOS Flash to Off after first run!", "CyberFront", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, kolloncRomInfo, kolloncRomName, kolloncHDDInfo, kolloncHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p11DIPInfo,
	kolloncInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Otenami Haiken (V2.04J 1999/02/01 18:00:00)

static struct BurnRomInfo otenamihRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(otenamih, otenamih, coh3002t)
STD_ROM_FN(otenamih)

static struct BurnHDDInfo otenamihHDDDesc[] = {
	{ "otenamih", "b3babe3a1876c43745616ee1e7d87276ce7dad0b" }
};

STD_HDD_PICK(otenamih)
STD_HDD_FN(otenamih)

static INT32 otenamihInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 0;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvOtenamih = {
	"otenamih", NULL, "coh3002t", NULL, "1999",
	"Otenami Haiken (V2.04J 1999/02/01 18:00:00)\0", NULL, "Success", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, otenamihRomInfo, otenamihRomName, otenamihHDDInfo, otenamihHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	otenamihInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Psyvariar -Medium Unit- (V2.02O 2000/02/22 13:00)

static struct BurnRomInfo psyvariaRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(psyvaria, psyvaria, coh3002t)
STD_ROM_FN(psyvaria)

static struct BurnHDDInfo psyvariaHDDDesc[] = {
	{ "psyvaria", "3c7fca5180356190a8bf94b22a847fdd2e6a4e13" }
};

STD_HDD_PICK(psyvaria)
STD_HDD_FN(psyvaria)

static INT32 psyvariaInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvPsyvaria = {
	"psyvaria", NULL, "coh3002t", NULL, "2000",
	"Psyvariar -Medium Unit- (V2.02O 2000/02/22 13:00)\0", NULL, "Success", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, psyvariaRomInfo, psyvariaRomName, psyvariaHDDInfo, psyvariaHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	psyvariaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};

// Psyvariar -Medium Unit- (V2.04J 2000/02/15 11:00)

static struct BurnRomInfo psyvarijRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(psyvarij, psyvarij, coh3002t)
STD_ROM_FN(psyvarij)

static struct BurnHDDInfo psyvarijHDDDesc[] = {
	{ "psyvarij", "b981a42a10069322b77f7a268beae1d409b4156d" }
};

STD_HDD_PICK(psyvarij)
STD_HDD_FN(psyvarij)

static INT32 psyvarijInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvPsyvarij = {
	"psyvarij", "psyvaria", "coh3002t", NULL, "2000",
	"Psyvariar -Medium Unit- (V2.04J 2000/02/15 11:00)\0", NULL, "Success", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, psyvarijRomInfo, psyvarijRomName, psyvarijHDDInfo, psyvarijHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	psyvarijInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};

// Psyvariar -Revision- (V2.04J 2000/08/11 22:00)

static struct BurnRomInfo psyvarrvRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(psyvarrv, psyvarrv, coh3002t)
STD_ROM_FN(psyvarrv)

static struct BurnHDDInfo psyvarrvHDDDesc[] = {
	{ "psyvarrv", "277c4f52502bcd7acc1889840962ec80d56465f3" }
};

STD_HDD_PICK(psyvarrv)
STD_HDD_FN(psyvarrv)

static INT32 psyvarrvInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvPsyvarrv = {
	"psyvarrv", NULL, "coh3002t", NULL, "2000",
	"Psyvariar -Revision- (V2.04J 2000/08/11 22:00)\0", NULL, "Success", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, psyvarrvRomInfo, psyvarrvRomName, psyvarrvHDDInfo, psyvarrvHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	psyvarrvInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};

// Zoku Otenamihaiken (V2.05J 2003/05/12 18:00)

static struct BurnRomInfo zokuotenRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(zokuoten, zokuoten, coh3002t)
STD_ROM_FN(zokuoten)

static struct BurnHDDInfo zokuotenHDDDesc[] = {
	{ "zokuoten", "116e58c90f39a3c18ca6fe0216c998ba02c58814" }
};

STD_HDD_PICK(zokuoten)
STD_HDD_FN(zokuoten)

static INT32 zokuotenInit()
{
	gnet_card_type = GN_CARD_TAITO2;
	gnet_has_zoom = 0;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvZokuoten = {
	"zokuoten", NULL, "coh3002t", NULL, "2003",
	"Zoku Otenamihaiken (V2.05J 2003/05/12 18:00)\0", NULL, "Success", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, zokuotenRomInfo, zokuotenRomName, zokuotenHDDInfo, zokuotenHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	zokuotenInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Zoku Otenamihaiken (V2.03J 2001/02/16 16:00)

static struct BurnRomInfo zokuotenaRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(zokuotena, zokuotena, coh3002t)
STD_ROM_FN(zokuotena)

static struct BurnHDDInfo zokuotenaHDDDesc[] = {
	{ "zokuotena", "5ce13db00518f96af64935176c71ec68d2a51938" }
};

STD_HDD_PICK(zokuotena)
STD_HDD_FN(zokuotena)

static INT32 zokuotenaInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 0;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvZokuotena = {
	"zokuotena", "zokuoten", "coh3002t", NULL, "2001",
	"Zoku Otenamihaiken (V2.03J 2001/02/16 16:00)\0", NULL, "Success", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, zokuotenaRomInfo, zokuotenaRomName, zokuotenaHDDInfo, zokuotenaHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	zokuotenaInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Zooo (V2.01JA 2004/04/13 12:00)

static struct BurnRomInfo zoooRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(zooo, zooo, coh3002t)
STD_ROM_FN(zooo)

static struct BurnHDDInfo zoooHDDDesc[] = {
	{ "zooo", "e275b3141b2bc49142990e6b497a5394a314a30b" }
};

STD_HDD_PICK(zooo)
STD_HDD_FN(zooo)

static INT32 zoooInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 0;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvZooo = {
	"zooo", NULL, "coh3002t", NULL, "2004",
	"Zooo (V2.01JA 2004/04/13 12:00)\0", NULL, "Success", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, zoooRomInfo, zoooRomName, zoooHDDInfo, zoooHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	zoooInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Otenami Haiken Final (V2.07JC 2005/04/20 15:36)

static struct BurnRomInfo otenamhfRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(otenamhf, otenamhf, coh3002t)
STD_ROM_FN(otenamhf)

static struct BurnHDDInfo otenamhfHDDDesc[] = {
	{ "otenamhf", "5b15c33bf401e5546d78e905f538513d6ffcf562" }
};

STD_HDD_PICK(otenamhf)
STD_HDD_FN(otenamhf)

static INT32 otenamhfInit()
{
	gnet_card_type = GN_CARD_TAITOCF;
	gnet_has_zoom = 0;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvOtenamhf = {
	"otenamhf", NULL, "coh3002t", NULL, "2005",
	"Otenami Haiken Final (V2.07JC 2005/04/20 15:36)\0", "Set BIOS Flash to Off after first run!", "Success / Warashi", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, otenamhfRomInfo, otenamhfRomName, otenamhfHDDInfo, otenamhfHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p11DIPInfo,
	otenamhfInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Shanghai Shoryu Sairin (V2.03J 2000/05/26 12:45:28)

static struct BurnRomInfo shanghssRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(shanghss, shanghss, coh3002t)
STD_ROM_FN(shanghss)

static struct BurnHDDInfo shanghssHDDDesc[] = {
	{ "shanghss", "7964f71ec5c81d2120d83b63a82f97fbad5a8e6d" }
};

STD_HDD_PICK(shanghss)
STD_HDD_FN(shanghss)

static INT32 shanghssInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvShanghss = {
	"shanghss", NULL, "coh3002t", NULL, "2000",
	"Shanghai Shoryu Sairin (V2.03J 2000/05/26 12:45:28)\0", NULL, "Warashi", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, shanghssRomInfo, shanghssRomName, shanghssHDDInfo, shanghssHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	shanghssInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Soutenryu (V2.07J 2000/12/14 11:13:02)

static struct BurnRomInfo soutenryRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(soutenry, soutenry, coh3002t)
STD_ROM_FN(soutenry)

static struct BurnHDDInfo soutenryHDDDesc[] = {
	{ "soutenry", "9204d0be833d29f37b8cd3fbdf09da69b622254b" }
};

STD_HDD_PICK(soutenry)
STD_HDD_FN(soutenry)

static INT32 soutenryInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvSoutenry = {
	"soutenry", NULL, "coh3002t", NULL, "2000",
	"Soutenryu (V2.07J 2000/12/14 11:13:02)\0", NULL, "Warashi", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, soutenryRomInfo, soutenryRomName, soutenryHDDInfo, soutenryHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	soutenryInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Shanghai Sangokuhai Tougi (Ver 2.01J 2002/01/18 18:26:58)

static struct BurnRomInfo shangtouRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(shangtou, shangtou, coh3002t)
STD_ROM_FN(shangtou)

static struct BurnHDDInfo shangtouHDDDesc[] = {
	{ "shanghaito", "9901db5a9aae77e3af4157aa2c601eaab5b7ca85" }
};

STD_HDD_PICK(shangtou)
STD_HDD_FN(shangtou)

static INT32 shangtouInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvShangtou = {
	"shangtou", NULL, "coh3002t", NULL, "2002",
	"Shanghai Sangokuhai Tougi (Ver 2.01J 2002/01/18 18:26:58)\0", NULL, "Warashi / Sunsoft / Taito", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, shangtouRomInfo, shangtouRomName, shangtouHDDInfo, shangtouHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	shangtouInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Night Raid (V2.03J 2001/02/26 17:00)

static struct BurnRomInfo nightraiRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(nightrai, nightrai, coh3002t)
STD_ROM_FN(nightrai)

static struct BurnHDDInfo nightraiHDDDesc[] = {
	{ "nightrai", "74d0458f851cbcf10453c5cc4c47bb4388244cdf" }
};

STD_HDD_PICK(nightrai)
STD_HDD_FN(nightrai)

static INT32 nightraiInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvNightrai = {
	"nightrai", NULL, "coh3002t", NULL, "2001",
	"Night Raid (V2.03J 2001/02/26 17:00)\0", NULL, "Takumi", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_HORSHOOT, 0,
	NULL, nightraiRomInfo, nightraiRomName, nightraiHDDInfo, nightraiHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	nightraiInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// Otenki Kororin (V2.01J 2001/07/02 10:00)

static struct BurnRomInfo otenkiRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(otenki, otenki, coh3002t)
STD_ROM_FN(otenki)

static struct BurnHDDInfo otenkiHDDDesc[] = {
	{ "otenki", "7e745ca4c4570215f452fd09cdd56a42c39caeba" }
};

STD_HDD_PICK(otenki)
STD_HDD_FN(otenki)

static INT32 otenkiInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvOtenki = {
	"otenki", NULL, "coh3002t", NULL, "2001",
	"Otenki Kororin (V2.01J 2001/07/02 10:00)\0", NULL, "Takumi", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING, 2, HARDWARE_SONY_PSX_ARCADE, GBF_PUZZLE, 0,
	NULL, otenkiRomInfo, otenkiRomName, otenkiHDDInfo, otenkiHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	otenkiInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	320, 240, 4, 3
};

// XII Stag (V2.01J 2002/6/26 22:27)

static struct BurnRomInfo xiistagRomDesc[] = {
	{ "",                                0x0000000, 0x00000000, 0 },
};

STDROMPICKEXT(xiistag, xiistag, coh3002t)
STD_ROM_FN(xiistag)

static struct BurnHDDInfo xiistagHDDDesc[] = {
	{ "xiistag", "586e37c8d926293b2bd928e5f0d693910cfb05a2" }
};

STD_HDD_PICK(xiistag)
STD_HDD_FN(xiistag)

static INT32 xiistagInit()
{
	gnet_card_type = GN_CARD_TAITO1;
	gnet_has_zoom = 1;
	return ZnInit(gnetLoad, ZN_GNET);
}

struct BurnDriver BurnDrvXiistag = {
	"xiistag", NULL, "coh3002t", NULL, "2002",
	"XII Stag (V2.01J 2002/6/26 22:27)\0", NULL, "Triangle Service", "Taito G-NET",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL, 2, HARDWARE_SONY_PSX_ARCADE, GBF_VERSHOOT, 0,
	NULL, xiistagRomInfo, xiistagRomName, xiistagHDDInfo, xiistagHDDName, NULL, NULL, Znt2pInputInfo, Znt2pGnZnt2p00DIPInfo,
	xiistagInit, ZnExit, ZnFrame, ZnDraw, ZnScan, &DrvRecalc, 0x8000,
	240, 320, 3, 4
};
