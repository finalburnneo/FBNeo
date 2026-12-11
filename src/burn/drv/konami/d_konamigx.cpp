// FinalBurn Neo Konami System GX driver module
// Based on MAME driver by R. Belmont, Acho A. Tang, Phil Stroffolino, Olivier Galibert
// 056734 (ESC) coprocessor based on MAME code by Paul Priest, R. Belmont

#include "tiles_generic.h"
#include "m68000_intf.h"
#include "k054539.h"
#include "eeprom.h"
#include "burn_gun.h"
#include "burn_shift.h"
#include "dtimer.h"
#include "tms57002.h"
#include <math.h>

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;

static UINT8 *Drv020ROM;
static UINT8 *Drv68KROM;
static UINT8 *DrvGfxROM0;		// tiles, raw
static UINT8 *DrvGfxROMExp0;	// tiles, 8x8 1 byte per pixel
static UINT8 *DrvGfxROM1;		// sprites, raw
static UINT8 *DrvGfxROMExp1;	// sprites, 16x16 1 byte per pixel
static UINT8 *DrvGfxROM2;		// type 1: PSAC CROM (raw, 3 lanes, golf 4 lanes), type 3/4: PSAC2 tiles
static UINT8 *DrvGfxROM3;		// type 1: PSAC HROM (raw, 3 lanes), type 3: PSAC2 tilemap
static UINT8 *DrvGfxROMExp2;	// type 1: CROM 16x16 6bpp (golf 8bpp) expanded
static UINT8 *DrvGfxROMExp3;	// type 1: HROM 16x16 6bpp expanded
static UINT8 *DrvSndROM;
static UINT8 *DrvEeprom;

static UINT8 *Drv020RAM;
static UINT8 *DrvSprRAM;
static UINT8 *DrvSprDma;		// the sprite list the 053246 last copied by dma (GXF_OBJDMA)
static UINT8 *DrvSprShow;		// rushhero: the sprite list shown this picture
static UINT8 *DrvSprNext;		// rushhero: the list each monitor shows next picture
static UINT8 *DrvPalRAM;		// type 1/2: d90000, type 3/4: main monitor palette (e80000)
static UINT8 *DrvPalRAM2;		// type 3/4: sub monitor palette (ea0000)
static UINT8 *DrvT34RAM;		// type 3/4: d90000 ram
static UINT8 *Drv68KRAM;
static UINT8 *DrvLanRAM;		// type 1: 056230?
static UINT8 *DrvPsacShow;		// vsnetscr: psac2 tilemap the k053936 draws from (GXF_PSACHOLD)
static UINT8 *DrvPsacPrev;		// vsnetscr: psac2 tilemap as it was at the previous vblank
static INT32 psac_still;			// vsnetscr: vblanks since the psac2 tilemap was last largely rewritten
static UINT8 *DrvPsacRAM;		// type 1: PSAC tilemap  (ec0000-edffff)
static UINT8 *DrvPsac4Ctrl;		// type 1: 056540 regs   (e20000-e2000f)
static UINT8 *DrvPsac4LRAM;		// type 1: 056540 lines  (f80000-f80fff)
static UINT8 *DrvPsac4LRAMLatch;	// type 1: lines latched with their bank's origin
static UINT16 *DrvRozLineLatch;	// type 1: roz line ctrl latched with its bank's origin
static UINT8 *DrvPsac4LRAMPend;		// golf: bank 0 lines waiting for bank 1
static UINT16 DrvRozCtrlLatch[16];		// type 1: roz regs latched with the terrain lines
static UINT16 DrvRozCtrlPend[16];
static UINT16 *DrvRozLinePend;
static UINT16 *DrvRozCtrl;		// type 1: K053936 ctrl  (e00000-e0001f)
static UINT16 *DrvRozLine;		// type 1: K053936 line  (e80000-e81fff)
static UINT8 *DrvT1Lookup;		// type 1: 22N sram      (fc0000-fc00ff)

static UINT32 *DrvPalette;

static UINT8 DrvRecalc;

// game configuration
static INT32 nGxType = 2;			// rom board type
static INT32 nTileBpp = 5;			// k056832 tile depth
static INT32 nTileReadbackBpp = 5;	// d00000 readback flavour (5 or 6)
static INT32 nTileCount = 0;		// element count (wrap)
static INT32 nSpriteBpp = 5;		// k055673 depth
static INT32 nSpriteCount = 0;
static INT32 nTileRomLen = 0;
static INT32 nSpriteRomLen = 0;
static INT32 has_esc = 0;
static INT32 is_le2 = 0;
static INT32 is_racinfrc = 0;
static INT32 spritebank_enable = 0;

// per-game configuration
#define GXF_ESC			0x0001	// 056734 ESC protection coprocessor (also enables the 2nd sprite list bank)
#define GXF_LE2GUN		0x0002	// lethal enforcers ii light guns
#define GXF_TYPE4PROT	0x0004	// xilinx protection at cc0000 (winning spike, type 4 boards)
#define GXF_FANTJOUR	0x0008	// fantastic journey dma at db0000
#define GXF_TKMMPZDM	0x0010	// tokimeki memorial puzzle-dama rom patch + voice gain
#define GXF_DRAGOON		0x0020	// dragoon might: sprite mix bits unused, sound gains
#define GXF_FLIPY		0x0040	// screen is flipped vertically (le2 u/j)
#define GXF_SYS7HI		0x0080	// d5a002 bit 7 is active high (gokuparo-based input ports)
#define GXF_ADC			0x0100	// adc0834 wheel/pedal (racin' force)
#define GXF_NOLAYERASSOC	0x0200	// k056832 layer association off (winning spike, type 3, vs net soccer)
#define GXF_GOLF		0x0400	// type 1 golf: 8bpp psac crom (4 lanes), two-bank psac4 origin
#define GXF_ROZNOWRAP	0x0800	// type 4: k053936 wraparound off (slam dunk 2)
#define GXF_NOSOUND		0x1000	// no 68000 / k054539 sound board (sexy parodius bootleg)
#define GXF_NOBIOS		0x2000	// no bios rom on the pcb (sexy parodius bootleg)
#define GXF_SPRDELAY	0x4000	// each monitor shows the sprite list from its previous picture (rushing heroes, vs net soccer, run and gun 2, crazy cross)
#define GXF_PSACHOLD	0x8000	// type 4: psac2 keeps showing the old tilemap while the game rewrites all of it (vs net soccer)
#define GXF_SCREENDIP	0x10000	// "number of screens" dip at 1: only the left monitor gets shown (resizes the output)
#define GXF_OBJDMA		0x20000	// sprites come from the 053246 dma buffer, kept while dma is off (crazy cross)
#define GXF_SOCCERSS    0x40000 // soccerss, boost voice
#define GXF_VSNETSCR    0x80000 // vsnetscr, boost stuff

struct GxConfig {
	INT32 type;					// rom board type (1, 2, 3, 4)
	INT32 tile_bpp, tile_big;	// k056832 config
	INT32 sprite_bpp;			// k055673 layout: 4 (RNG), 5 (GX), 6 (GX6), 8 (LE2)
	INT32 sprite_dx, sprite_dy;	// k055673 offsets
	INT32 ccu_x, ccu_y;			// k053252 offsets (start of visible area)
	INT32 layer_dx, layer_dy;	// added to the documented layer offsets (-2, 0, 2, 3)
	INT32 primode;				// konamigx mixer primode
	INT32 readback_bpp;			// d00000 tile rom readback (5, 6 or 8 bytes per 4-byte readback block)
	INT32 pixclk;				// pixel clock (6 or 8 MHz)
	INT32 flags;
	UINT16 esc_key; UINT8 esc_cfg; UINT32 esc_xor; UINT8 esc_lanes[16];
	const INT32 *layer_offs;	// type 3/4: k056832 layer x offsets (replaces -2, 0, 2, 3 + layer_dx)
	INT32 roz_dx, roz_dy;		// type 3/4: k053936 offsets
};

struct GxLoad {
	INT32 region;				// 0 maincpu, 1 soundcpu, 2 k056832, 3 k055673, 4 k054539, 5 eeprom, 6 gfx3, 7 gfx4, 8 not loaded
	UINT32 offset;
	INT32 group, skip, reverse;	// ROMX_LOAD: group 0 = plain load, reverse bit 1 = load the first half only (ROM_IGNORE)
};

static const GxConfig *gx_cfg = NULL;
static INT32 nSndRomLen = 0x400000;
static INT32 nPsacRomLen[2] = { 0, 0 };
static INT32 has_nv = 0;

static INT32 t1_crom_count() // type 1: color rom tile count
{
	if (gx_cfg->flags & GXF_GOLF) return nPsacRomLen[0] / 0x100; // 16x16 8bpp
	return nPsacRomLen[0] / 0xc0; // 16x16 6bpp
}


// video timing (from the K053252 CCU setup the games program)
//   type 2: 6MHz dotclock, 384 x 264 total, 288 x 225 visible -> 59.19hz
//   type 1: 8MHz dotclock, 512 x 289 total, 384 x 256 visible -> 54.07hz
static INT32 gx_total_lines = 264;
static INT32 gx_vblank_line = 225;
static double gx_refresh = 59.185606;

// main board state
static UINT8 gx_wrport1_0;
static UINT8 gx_wrport1_1;
static UINT16 gx_wrport2;
static INT32 gx_rdport1_3;
static INT32 gx_syncen;
static UINT8 tilebanks[8];
static UINT8 k053252_regs[16];
static INT32 dma_lines_left;	// object dma end countdown (scanlines)
static INT32 sound_running;
static UINT8 sound_ctrl;
static UINT8 k056800_host_to_snd[4];
static UINT8 k056800_snd_to_host[2];
static UINT8 k056800_int_pending;
static UINT8 k056800_int_enabled;
static UINT8 dasp_pc0;
static INT32 dasp_busy;		// frames the dsp reports no data ready after starting, see the tms57002 status read

// TMS57002 DASP: the 054539s' outputs also go through it (reverb / delay), its outputs go to the
// speakers with the 054539s' own (as mame).  it runs at 24MHz / 2 / 384 = 31250 samples a second.
// a frame of the 054539s' output (at the dsp rate) is fed to it during the next frame, in step
// with the sound cpu (which polls its status), and its output mixed in at the end of that frame.
#define DASP_RATE		31250
#define DASP_CYCLES		384		// dsp cycles per sample
#define DASP_FIFO		2048
static tms57002_device *dasp = NULL;
static UINT8 *DrvDaspRAM;		// (external data memory)
static INT32 dasp_held;			// reset line asserted
static INT32 dasp_hle = 1;		// effects: 1 high level, 0 the TMS57002 (only runs then)
static INT16 *dasp_in;			// [DASP_FIFO][4] 054539 #1 l/r, #2 l/r (* 0.5)
static INT16 *dasp_out;			// [DASP_FIFO][2]
static INT32 dasp_in_len;		// dsp samples this frame
static INT32 dasp_pos;			// dsp samples run this frame
static UINT32 dasp_frac;		// (dsp samples per frame, fractional part)
static INT16 *dasp_chip[2];		// host rate output of each 054539
static void dasp_reset_line(INT32 assert_line);
static UINT16 type1_bank;
static UINT16 type1_yorigin[2];		// golf has two banks (one per monitor half)
static INT32 type1_yorigin_valid;
static UINT16 type1_yorigin_pend;		// golf: bank 0 waiting for its bank 1 partner
static INT32 type1_pend_valid;
static INT32 nExtraCycles[3];

// adc0834 (type 1)
static INT32 adc_cs, adc_clk, adc_di, adc_do, adc_state, adc_bit, adc_sgl, adc_odd, adc_sel1, adc_output;

// inputs
static UINT8 DrvJoy1[8];		// P1
static UINT8 DrvJoy2[8];		// P2
static UINT8 DrvJoy3[8];		// system: coin1, coin2, service1, service2
static UINT8 DrvJoy4[8];		// test
static UINT8 DrvJoy5[8];		// P3 (dragoon might: extra buttons)
static UINT8 DrvJoy6[8];		// P4
static UINT8 DrvDips[2];
static UINT8 DrvReset;
static UINT8 DrvInputs[6];
static INT16 DrvGun0 = 0;
static INT16 DrvGun1 = 0;
static INT16 DrvGun2 = 0;
static INT16 DrvGun3 = 0;
static INT16 DrvAnalogPort0 = 0;	// steering
static INT16 DrvAnalogPort1 = 0;	// gas
static UINT8 DrvReload[2];
static UINT8 analog_steer;
static UINT8 analog_gas;


#define A(a, b, c, d) {a, b, (UINT8*)(c), d}

static struct BurnInputInfo KonamigxInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	{"P1 Up",				BIT_DIGITAL,	DrvJoy1 + 2,	"p1 up"		},
	{"P1 Down",				BIT_DIGITAL,	DrvJoy1 + 3,	"p1 down"	},
	{"P1 Left",				BIT_DIGITAL,	DrvJoy1 + 0,	"p1 left"	},
	{"P1 Right",			BIT_DIGITAL,	DrvJoy1 + 1,	"p1 right"	},
	{"P1 Button 1",			BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 1"	},
	{"P1 Button 2",			BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 2"	},
	{"P1 Button 3",			BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 3"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"	},
	{"P2 Start",			BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"	},
	{"P2 Up",				BIT_DIGITAL,	DrvJoy2 + 2,	"p2 up"		},
	{"P2 Down",				BIT_DIGITAL,	DrvJoy2 + 3,	"p2 down"	},
	{"P2 Left",				BIT_DIGITAL,	DrvJoy2 + 0,	"p2 left"	},
	{"P2 Right",			BIT_DIGITAL,	DrvJoy2 + 1,	"p2 right"	},
	{"P2 Button 1",			BIT_DIGITAL,	DrvJoy2 + 4,	"p2 fire 1"	},
	{"P2 Button 2",			BIT_DIGITAL,	DrvJoy2 + 5,	"p2 fire 2"	},
	{"P2 Button 3",			BIT_DIGITAL,	DrvJoy2 + 6,	"p2 fire 3"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy3 + 4,	"service"	},
	{"Service Mode",		BIT_DIGITAL,	DrvJoy4 + 3,	"diag"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",				BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Konamigx)

static struct BurnInputInfo DragoonjInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	{"P1 Up",				BIT_DIGITAL,	DrvJoy1 + 2,	"p1 up"		},
	{"P1 Down",				BIT_DIGITAL,	DrvJoy1 + 3,	"p1 down"	},
	{"P1 Left",				BIT_DIGITAL,	DrvJoy1 + 0,	"p1 left"	},
	{"P1 Right",			BIT_DIGITAL,	DrvJoy1 + 1,	"p1 right"	},
	{"P1 Button 1",			BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 1"	},
	{"P1 Button 2",			BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 2"	},
	{"P1 Button 3",			BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 3"	},
	{"P1 Button 4",			BIT_DIGITAL,	DrvJoy5 + 4,	"p1 fire 4"	},
	{"P1 Button 5",			BIT_DIGITAL,	DrvJoy5 + 5,	"p1 fire 5"	},
	{"P1 Button 6",			BIT_DIGITAL,	DrvJoy5 + 6,	"p1 fire 6"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"	},
	{"P2 Start",			BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"	},
	{"P2 Up",				BIT_DIGITAL,	DrvJoy2 + 2,	"p2 up"		},
	{"P2 Down",				BIT_DIGITAL,	DrvJoy2 + 3,	"p2 down"	},
	{"P2 Left",				BIT_DIGITAL,	DrvJoy2 + 0,	"p2 left"	},
	{"P2 Right",			BIT_DIGITAL,	DrvJoy2 + 1,	"p2 right"	},
	{"P2 Button 1",			BIT_DIGITAL,	DrvJoy2 + 4,	"p2 fire 1"	},
	{"P2 Button 2",			BIT_DIGITAL,	DrvJoy2 + 5,	"p2 fire 2"	},
	{"P2 Button 3",			BIT_DIGITAL,	DrvJoy2 + 6,	"p2 fire 3"	},
	{"P2 Button 4",			BIT_DIGITAL,	DrvJoy5 + 0,	"p2 fire 4"	},
	{"P2 Button 5",			BIT_DIGITAL,	DrvJoy5 + 1,	"p2 fire 5"	},
	{"P2 Button 6",			BIT_DIGITAL,	DrvJoy5 + 2,	"p2 fire 6"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy3 + 4,	"service"	},
	{"Service Mode",		BIT_DIGITAL,	DrvJoy4 + 3,	"diag"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",				BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Dragoonj)

static struct BurnInputInfo Konamigx4pInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	{"P1 Up",				BIT_DIGITAL,	DrvJoy1 + 2,	"p1 up"		},
	{"P1 Down",				BIT_DIGITAL,	DrvJoy1 + 3,	"p1 down"	},
	{"P1 Left",				BIT_DIGITAL,	DrvJoy1 + 0,	"p1 left"	},
	{"P1 Right",			BIT_DIGITAL,	DrvJoy1 + 1,	"p1 right"	},
	{"P1 Button 1",			BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 1"	},
	{"P1 Button 2",			BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 2"	},
	{"P1 Button 3",			BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 3"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"	},
	{"P2 Start",			BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"	},
	{"P2 Up",				BIT_DIGITAL,	DrvJoy2 + 2,	"p2 up"		},
	{"P2 Down",				BIT_DIGITAL,	DrvJoy2 + 3,	"p2 down"	},
	{"P2 Left",				BIT_DIGITAL,	DrvJoy2 + 0,	"p2 left"	},
	{"P2 Right",			BIT_DIGITAL,	DrvJoy2 + 1,	"p2 right"	},
	{"P2 Button 1",			BIT_DIGITAL,	DrvJoy2 + 4,	"p2 fire 1"	},
	{"P2 Button 2",			BIT_DIGITAL,	DrvJoy2 + 5,	"p2 fire 2"	},
	{"P2 Button 3",			BIT_DIGITAL,	DrvJoy2 + 6,	"p2 fire 3"	},

	{"P3 Coin",				BIT_DIGITAL,	DrvJoy3 + 2,	"p3 coin"	},
	{"P3 Start",			BIT_DIGITAL,	DrvJoy5 + 7,	"p3 start"	},
	{"P3 Up",				BIT_DIGITAL,	DrvJoy5 + 2,	"p3 up"		},
	{"P3 Down",				BIT_DIGITAL,	DrvJoy5 + 3,	"p3 down"	},
	{"P3 Left",				BIT_DIGITAL,	DrvJoy5 + 0,	"p3 left"	},
	{"P3 Right",			BIT_DIGITAL,	DrvJoy5 + 1,	"p3 right"	},
	{"P3 Button 1",			BIT_DIGITAL,	DrvJoy5 + 4,	"p3 fire 1"	},
	{"P3 Button 2",			BIT_DIGITAL,	DrvJoy5 + 5,	"p3 fire 2"	},
	{"P3 Button 3",			BIT_DIGITAL,	DrvJoy5 + 6,	"p3 fire 3"	},

	{"P4 Coin",				BIT_DIGITAL,	DrvJoy3 + 3,	"p4 coin"	},
	{"P4 Start",			BIT_DIGITAL,	DrvJoy6 + 7,	"p4 start"	},
	{"P4 Up",				BIT_DIGITAL,	DrvJoy6 + 2,	"p4 up"		},
	{"P4 Down",				BIT_DIGITAL,	DrvJoy6 + 3,	"p4 down"	},
	{"P4 Left",				BIT_DIGITAL,	DrvJoy6 + 0,	"p4 left"	},
	{"P4 Right",			BIT_DIGITAL,	DrvJoy6 + 1,	"p4 right"	},
	{"P4 Button 1",			BIT_DIGITAL,	DrvJoy6 + 4,	"p4 fire 1"	},
	{"P4 Button 2",			BIT_DIGITAL,	DrvJoy6 + 5,	"p4 fire 2"	},
	{"P4 Button 3",			BIT_DIGITAL,	DrvJoy6 + 6,	"p4 fire 3"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy3 + 4,	"service"	},
	{"Service Mode",		BIT_DIGITAL,	DrvJoy4 + 3,	"diag"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",				BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Konamigx4p)

static struct BurnInputInfo Le2InputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"			},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"			},
	{"P1 Button 1",			BIT_DIGITAL,	DrvJoy1 + 4,	"mouse button 1"	},
	{"P1 Button 2 (Reload)",BIT_DIGITAL,	DrvReload + 0,	"mouse button 2"	},
	A("P1 Gun X",			BIT_ANALOG_REL, &DrvGun0,		"mouse x-axis"		),
	A("P1 Gun Y",			BIT_ANALOG_REL, &DrvGun1,		"mouse y-axis"		),

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"			},
	{"P2 Start",			BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"			},
	{"P2 Button 1",			BIT_DIGITAL,	DrvJoy2 + 4,	"p2 fire 1"			},
	{"P2 Button 2 (Reload)",BIT_DIGITAL,	DrvReload + 1,	"p2 fire 2"			},
	A("P2 Gun X",			BIT_ANALOG_REL, &DrvGun2,		"p2 x-axis"			),
	A("P2 Gun Y",			BIT_ANALOG_REL, &DrvGun3,		"p2 y-axis"			),

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"				},
	{"Service",				BIT_DIGITAL,	DrvJoy3 + 4,	"service"			},
	{"Service Mode",		BIT_DIGITAL,	DrvJoy4 + 3,	"diag"				},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"				},
	{"Dip B",				BIT_DIPSWITCH,	DrvDips + 1,	"dip"				},
};

STDINPUTINFO(Le2)

static struct BurnInputInfo RacinfrcInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	A("P1 Steering",		BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Accelerator",		BIT_ANALOG_REL, &DrvAnalogPort1,"p1 fire 1" ),
	{"P1 Brake",			BIT_DIGITAL,	DrvJoy1 + 3,	"p1 fire 2"	},
	{"P1 Gear Shift",		BIT_DIGITAL,	DrvJoy1 + 2,	"p1 fire 3"	},
	{"Calibration skip?",	BIT_DIGITAL,	DrvJoy2 + 4,	"p1 fire 4"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy3 + 4,	"service"	},
	{"Service Mode",		BIT_DIGITAL,	DrvJoy4 + 3,	"diag"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",				BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Racinfrc)

static struct BurnInputInfo Ggreats2InputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy3 + 0,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 7,	"p1 start"	},
	{"P1 Advice",			BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 1"	},
	{"P1 Direction/Left",	BIT_DIGITAL,	DrvJoy1 + 0,	"p1 fire 2"	},
	{"P1 Direction/Right",	BIT_DIGITAL,	DrvJoy1 + 1,	"p1 fire 3"	},
	{"P1 Club/Left",		BIT_DIGITAL,	DrvJoy1 + 2,	"p1 fire 4"	},
	{"P1 Club/Right",		BIT_DIGITAL,	DrvJoy1 + 3,	"p1 fire 5"	},
	{"P1 Stance/Left",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 6"	},
	{"P1 Stance/Right",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 7"	},
	A("P1 Pedal",			BIT_ANALOG_REL, &DrvAnalogPort0,"p1 z-axis"	),

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 1,	"p2 coin"	},
	{"P2 Start",			BIT_DIGITAL,	DrvJoy2 + 7,	"p2 start"	},
	{"P2 Advice",			BIT_DIGITAL,	DrvJoy2 + 6,	"p2 fire 1"	},
	{"P2 Direction/Left",	BIT_DIGITAL,	DrvJoy2 + 0,	"p2 fire 2"	},
	{"P2 Direction/Right",	BIT_DIGITAL,	DrvJoy2 + 1,	"p2 fire 3"	},
	{"P2 Club/Left",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 fire 4"	},
	{"P2 Club/Right",		BIT_DIGITAL,	DrvJoy2 + 3,	"p2 fire 5"	},
	{"P2 Stance/Left",		BIT_DIGITAL,	DrvJoy2 + 4,	"p2 fire 6"	},
	{"P2 Stance/Right",		BIT_DIGITAL,	DrvJoy2 + 5,	"p2 fire 7"	},
	A("P2 Pedal",			BIT_ANALOG_REL, &DrvAnalogPort1,"p2 z-axis"	),

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy3 + 4,	"service"	},
	{"Service Mode",		BIT_DIGITAL,	DrvJoy4 + 3,	"diag"		},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",				BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Ggreats2)

#undef A

// TMS57002 DASP (reverb / delay) effects: high level, or the TMS57002 running the game's program
#define GX_DIP_DSP \
	{0   , 0xfe, 0   ,    2, "Sound DSP Effects"	}, \
	{0x01, 0x01, 0x80, 0x80, "HLE"					}, \
	{0x01, 0x01, 0x80, 0x00, "LLE (TMS57002)"		},

static struct BurnDIPInfo GokuparoDIPList[]=
{
	DIP_OFFSET(0x15)
	{0x00, 0xff, 0xff, 0xfe, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x00, "Stereo"				},
	{0x00, 0x01, 0x01, 0x01, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Flip Screen"			},
	{0x00, 0x01, 0x02, 0x02, "Off"					},
	{0x00, 0x01, 0x02, 0x00, "On"					},

	GX_DIP_DSP
};

STDDIPINFO(Gokuparo)

static struct BurnDIPInfo DragoonjDIPList[]=
{
	DIP_OFFSET(0x1b)
	{0x00, 0xff, 0xff, 0xfe, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x00, "Stereo"				},
	{0x00, 0x01, 0x01, 0x01, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Flip Screen"			},
	{0x00, 0x01, 0x02, 0x02, "Off"					},
	{0x00, 0x01, 0x02, 0x00, "On"					},

	GX_DIP_DSP
};

STDDIPINFO(Dragoonj)

static struct BurnDIPInfo Konamigx4pDIPList[]=
{
	DIP_OFFSET(0x27)
	{0x00, 0xff, 0xff, 0xfe, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x00, "Stereo"				},
	{0x00, 0x01, 0x01, 0x01, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Flip Screen"			},
	{0x00, 0x01, 0x02, 0x02, "Off"					},
	{0x00, 0x01, 0x02, 0x00, "On"					},

	GX_DIP_DSP
};

STDDIPINFO(Konamigx4p)

static struct BurnDIPInfo Type3DIPList[]=
{
	DIP_OFFSET(0x27)
	{0x00, 0xff, 0xff, 0xfe, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x00, "Stereo"				},
	{0x00, 0x01, 0x01, 0x01, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Left Monitor Flip Screen"	},
	{0x00, 0x01, 0x02, 0x02, "Off"					},
	{0x00, 0x01, 0x02, 0x00, "On"					},

	{0   , 0xfe, 0   ,    2, "Right Monitor Flip Screen"	},
	{0x00, 0x01, 0x04, 0x04, "Off"					},
	{0x00, 0x01, 0x04, 0x00, "On"					},

	{0   , 0xfe, 0   ,    2, "Number of Screens"	},
	{0x00, 0x01, 0x08, 0x08, "1"					},
	{0x00, 0x01, 0x08, 0x00, "2"					},

	GX_DIP_DSP
};

STDDIPINFO(Type3)

static struct BurnDIPInfo OpengolfDIPList[]=
{
	DIP_OFFSET(0x27)
	{0x00, 0xff, 0xff, 0xfa, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x00, "Stereo"				},
	{0x00, 0x01, 0x01, 0x01, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Coin Slots"			},
	{0x00, 0x01, 0x02, 0x02, "Common"				},
	{0x00, 0x01, 0x02, 0x00, "Independent"			},

	{0   , 0xfe, 0   ,    2, "Number of Players"	},
	{0x00, 0x01, 0x04, 0x04, "2P"					},
	{0x00, 0x01, 0x04, 0x00, "4P"					},

	GX_DIP_DSP
};

STDDIPINFO(Opengolf)

static struct BurnDIPInfo Ggreats2DIPList[]=
{
	DIP_OFFSET(0x17)
	{0x00, 0xff, 0xff, 0xf6, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x00, "Stereo"				},
	{0x00, 0x01, 0x01, 0x01, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Flip Screen"			},
	{0x00, 0x01, 0x02, 0x02, "Off"					},
	{0x00, 0x01, 0x02, 0x00, "On"					},

	{0   , 0xfe, 0   ,    2, "Select Connector"		},
	{0x00, 0x01, 0x08, 0x08, "3P 4P"				},
	{0x00, 0x01, 0x08, 0x00, "1P 2P"				},

	GX_DIP_DSP
};

STDDIPINFO(Ggreats2)

static struct BurnDIPInfo PuzldamaDIPList[]=
{
	DIP_OFFSET(0x15)
	{0x00, 0xff, 0xff, 0xfe, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x00, "Stereo"				},
	{0x00, 0x01, 0x01, 0x01, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Flip Screen"			},
	{0x00, 0x01, 0x04, 0x04, "Off"					},
	{0x00, 0x01, 0x04, 0x00, "On"					},

	GX_DIP_DSP
};

STDDIPINFO(Puzldama)

static struct BurnDIPInfo TokkaeDIPList[]=
{
	DIP_OFFSET(0x15)
	{0x00, 0xff, 0xff, 0xfe, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x00, "Stereo"				},
	{0x00, 0x01, 0x01, 0x01, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Flip Screen"			},
	{0x00, 0x01, 0x04, 0x04, "Off"					},
	{0x00, 0x01, 0x04, 0x00, "On"					},

	{0   , 0xfe, 0   ,    2, "Cabinet"				},
	{0x00, 0x01, 0x08, 0x08, "Upright"				},
	{0x00, 0x01, 0x08, 0x00, "Vs. Cabinet"			},

	GX_DIP_DSP
};

STDDIPINFO(Tokkae)

static struct BurnDIPInfo Le2DIPList[]=
{
	DIP_OFFSET(0x0f)
	{0x00, 0xff, 0xff, 0xf7, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x01, "Stereo"				},
	{0x00, 0x01, 0x01, 0x00, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Coin Mechanism"		},
	{0x00, 0x01, 0x02, 0x02, "Common"				},
	{0x00, 0x01, 0x02, 0x00, "Independent"			},

	{0   , 0xfe, 0   ,    2, "Stage Select"			},
	{0x00, 0x01, 0x04, 0x04, "No"					},
	{0x00, 0x01, 0x04, 0x00, "Yes"					},

	{0   , 0xfe, 0   ,    2, "Mirror"				},
	{0x00, 0x01, 0x08, 0x00, "No"					},
	{0x00, 0x01, 0x08, 0x08, "Yes"					},

	{0   , 0xfe, 0   ,    2, "Flip Screen"			},
	{0x00, 0x01, 0x10, 0x10, "Off"					},
	{0x00, 0x01, 0x10, 0x00, "On"					},

	GX_DIP_DSP
};

STDDIPINFO(Le2)

static struct BurnDIPInfo Le2uDIPList[]=
{
	DIP_OFFSET(0x0f)
	{0x00, 0xff, 0xff, 0xff, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x01, "Stereo"				},
	{0x00, 0x01, 0x01, 0x00, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Coin Mechanism"		},
	{0x00, 0x01, 0x02, 0x02, "Common"				},
	{0x00, 0x01, 0x02, 0x00, "Independent"			},

	{0   , 0xfe, 0   ,    2, "Stage Select"			},
	{0x00, 0x01, 0x04, 0x04, "No"					},
	{0x00, 0x01, 0x04, 0x00, "Yes"					},

	GX_DIP_DSP
};

STDDIPINFO(Le2u)

static struct BurnDIPInfo Le2jDIPList[]=
{
	DIP_OFFSET(0x0f)
	{0x00, 0xff, 0xff, 0xf7, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Sound Output"			},
	{0x00, 0x01, 0x01, 0x01, "Stereo"				},
	{0x00, 0x01, 0x01, 0x00, "Mono"					},

	{0   , 0xfe, 0   ,    2, "Coin Mechanism"		},
	{0x00, 0x01, 0x02, 0x02, "Common"				},
	{0x00, 0x01, 0x02, 0x00, "Independent"			},

	{0   , 0xfe, 0   ,    2, "Stage Select"			},
	{0x00, 0x01, 0x04, 0x04, "Yes"					},
	{0x00, 0x01, 0x04, 0x00, "No"					},

	{0   , 0xfe, 0   ,    2, "Mirror"				},
	{0x00, 0x01, 0x08, 0x08, "No"					},
	{0x00, 0x01, 0x08, 0x00, "Yes"					},

	{0   , 0xfe, 0   ,    2, "Flip Screen"			},
	{0x00, 0x01, 0x10, 0x10, "Off"					},
	{0x00, 0x01, 0x10, 0x00, "On"					},

	GX_DIP_DSP
};

STDDIPINFO(Le2j)

static struct BurnDIPInfo RacinfrcDIPList[]=
{
	DIP_OFFSET(0x0b)
	{0x00, 0xff, 0xff, 0xe7, NULL					},
	{0x01, 0xff, 0xff, 0xff, NULL					},

	{0   , 0xfe, 0   ,    2, "Flip Screen"			},
	{0x00, 0x01, 0x04, 0x04, "No"					},
	{0x00, 0x01, 0x04, 0x00, "Yes"					},

	{0   , 0xfe, 0   ,    4, "Cabinet"				},
	{0x00, 0x01, 0x18, 0x18, "2in1"					},
	{0x00, 0x01, 0x18, 0x10, "Upright (Mono)"		},
	{0x00, 0x01, 0x18, 0x08, "Unused"				},
	{0x00, 0x01, 0x18, 0x00, "Upright (Stereo)"		},

	{0   , 0xfe, 0   ,    8, "Car Number & Color"	},
	{0x00, 0x01, 0xe0, 0xe0, "No. 1 (Red/White)"	},
	{0x00, 0x01, 0xe0, 0xc0, "No. 2 (Blue/White)"	},
	{0x00, 0x01, 0xe0, 0xa0, "No. 3 (White/Yellow)"	},
	{0x00, 0x01, 0xe0, 0x80, "No. 4 (Green/White)"	},
	{0x00, 0x01, 0xe0, 0x60, "No. 5 (White/Red)"	},
	{0x00, 0x01, 0xe0, 0x40, "No. 6 (White/Blue)"	},
	{0x00, 0x01, 0xe0, 0x20, "No. 7 (Yellow/White)"	},
	{0x00, 0x01, 0xe0, 0x00, "No. 8 (White/Green)"	},

	GX_DIP_DSP
};

STDDIPINFO(Racinfrc)

// 056734 "ESC" security coprocessor
#define ESC_BOOT_OBJECT	0x200100
#define ESC_LOCAL_MASK	0x1fff

enum { ESC_F_Z = 0x01, ESC_F_N = 0x02, ESC_F_C = 0x04, ESC_F_V = 0x08 };
enum { ESC_S_SP = 33, ESC_S_PC = 34, ESC_S_HOST = 38, ESC_S_MAILBOX = 39, ESC_S_MULDIV = 40, ESC_S_KEY = 42, ESC_S_BOOT = 43 };
enum { ESC_ALU_ADD, ESC_ALU_SUB, ESC_ALU_AND, ESC_ALU_XOR, ESC_ALU_OR, ESC_ALU_NOR };

static const UINT32 esc_size_mask[4] = { 0xffffffff, 0x000000ff, 0x0000ffff, 0xffffffff };
static const UINT32 esc_memop_alu[4] = { ESC_ALU_ADD, ESC_ALU_SUB, ESC_ALU_AND, ESC_ALU_XOR };

static UINT32 *esc_local;		// in AllRam
static UINT32 esc_reg[64];
static UINT32 esc_pc;
static UINT8 esc_flags;
static INT32 esc_boot;
static INT32 esc_icount;
static UINT16 esc_key;
static UINT8 esc_config;
static UINT32 esc_fetch_xor;
static UINT32 esc_fetch_table[4][256];

static inline UINT32 esc_lane(UINT32 op, INT32 k) { return (op >> (k * 2)) & 3; }
static inline UINT32 esc_reg_a(UINT32 op) { return (esc_lane(op, 5) << 4) | (esc_lane(op, 15) << 2) | esc_lane(op, 9); }
static inline UINT32 esc_reg_b(UINT32 op) { return (esc_lane(op, 2) << 4) | (esc_lane(op, 1) << 2) | esc_lane(op, 4); }
static inline UINT32 esc_off10(UINT32 op) { return (esc_lane(op, 6) << 8) | (esc_lane(op, 14) << 6) | (esc_lane(op, 13) << 4) | (esc_lane(op, 12) << 2) | esc_lane(op, 11); }
static inline UINT32 esc_imm16(UINT32 op) { return (esc_reg_b(op) << 10) | esc_off10(op); }
static inline UINT32 esc_imm24(UINT32 op) { return (esc_lane(op, 7) << 22) | (esc_reg_a(op) << 16) | esc_imm16(op); }
static inline UINT32 esc_reg_d(UINT32 op) { return ((esc_lane(op, 8) & 1) << 4) | (esc_lane(op, 3) << 2) | (((esc_lane(op, 10) >> 1) & 1) << 1) | ((esc_lane(op, 10) & 1) ^ 1); }
static inline INT32 esc_is_branch(UINT32 op) { return esc_lane(op, 0) == 0 && esc_lane(op, 5) == 2 && esc_lane(op, 7) == 2 && esc_lane(op, 9) == 2 && esc_lane(op, 15) == 0; }
#define ESC_OP4(l10, l8, l3, l0)		(((l10) << 6) | ((l8) << 4) | ((l3) << 2) | (l0))
#define ESC_OP5(l10, l8, l7, l3, l0)	(((l10) << 8) | ((l8) << 6) | ((l7) << 4) | ((l3) << 2) | (l0))
static inline UINT32 esc_op4(UINT32 op) { return ESC_OP4(esc_lane(op, 10), esc_lane(op, 8), esc_lane(op, 3), esc_lane(op, 0)); }
static inline UINT32 esc_op5(UINT32 op) { return ESC_OP5(esc_lane(op, 10), esc_lane(op, 8), esc_lane(op, 7), esc_lane(op, 3), esc_lane(op, 0)); }

static void esc_configure(UINT16 key, UINT8 config, UINT32 fetch_xor, const UINT8 *lanes)
{
	esc_key = key;
	esc_config = config;
	esc_fetch_xor = fetch_xor;

	for (INT32 b = 0; b < 4; b++)
	{
		for (INT32 v = 0; v < 256; v++)
		{
			UINT32 out = 0;
			for (INT32 k = 0; k < 16; k++)
			{
				if ((lanes[k] >> 2) == b)
					out |= ((v >> ((lanes[k] & 3) * 2)) & 3) << (k * 2);
			}
			esc_fetch_table[b][v] = out;
		}
	}
}

static inline UINT32 esc_fetch(UINT32 stored)
{
	stored ^= esc_fetch_xor;
	return esc_fetch_table[0][stored & 0xff] | esc_fetch_table[1][(stored >> 8) & 0xff] | esc_fetch_table[2][(stored >> 16) & 0xff] | esc_fetch_table[3][stored >> 24];
}

static void esc_irq(INT32 state)
{
	if (state && (gx_wrport1_1 & 0x10))
	{
		gx_rdport1_3 &= ~8;
		SekSetIRQLine(0, 4, CPU_IRQSTATUS_HOLD);
	}
}

static void esc_reset()
{
	memset (esc_reg, 0, sizeof(esc_reg));
	esc_reg[ESC_S_KEY] = esc_key;
	esc_reg[ESC_S_BOOT] = ((UINT32)esc_config << 24) | ESC_BOOT_OBJECT;
	esc_reg[ESC_S_HOST] &= ~2;
	esc_pc = 0;
	esc_flags = 0;
	esc_boot = 1;
	esc_icount = 0;
}

static UINT32 esc_host_read(UINT32 addr, INT32 size)
{
	addr &= 0xffffff;
	switch (size)
	{
		case 1:
			return SekReadByte(addr);
		case 2:
			if (addr & 1) return (SekReadByte(addr) << 8) | SekReadByte(addr + 1);
			return SekReadWord(addr);
		default:
			if (addr & 1) return (SekReadByte(addr) << 24) | (SekReadByte(addr + 1) << 16) | (SekReadByte(addr + 2) << 8) | SekReadByte(addr + 3);
			return (SekReadWord(addr) << 16) | SekReadWord(addr + 2);
	}
}

static void esc_host_write(UINT32 addr, UINT32 data, INT32 size)
{
	addr &= 0xffffff;
	switch (size)
	{
		case 1:
			SekWriteByte(addr, data);
		break;
		case 2:
			if (addr & 1) { SekWriteByte(addr, data >> 8); SekWriteByte(addr + 1, data); }
			else SekWriteWord(addr, data);
		break;
		default:
			if (addr & 1) {
				SekWriteByte(addr + 0, data >> 24); SekWriteByte(addr + 1, data >> 16);
				SekWriteByte(addr + 2, data >> 8);  SekWriteByte(addr + 3, data);
			} else {
				SekWriteWord(addr + 0, data >> 16);
				SekWriteWord(addr + 2, data);
			}
		break;
	}
}

static UINT32 esc_get_reg(UINT32 r)
{
	switch (r)
	{
		case 0:
			return 0;
		case ESC_S_PC:
			return esc_pc + 2;
		case ESC_S_HOST:
			// bit 1 drives the host interrupt; the firmware pulses it with ori, so it can't read back
			return esc_reg[ESC_S_HOST] & ~2;
		case ESC_S_MAILBOX:
			if (!esc_reg[ESC_S_MAILBOX]) esc_icount = 0; // idle skip
			return esc_reg[ESC_S_MAILBOX];
		default:
			return esc_reg[r];
	}
}

static void esc_set_reg(UINT32 r, UINT32 data)
{
	switch (r)
	{
		case 0:
		case ESC_S_PC:
		break;
		case ESC_S_HOST:
			if ((data ^ esc_reg[ESC_S_HOST]) & 2)
				esc_irq((data >> 1) & 1);
			esc_reg[ESC_S_HOST] = data;
		break;
		default:
			esc_reg[r] = data;
		break;
	}
}

static inline UINT32 esc_local_r(UINT32 a) { return esc_local[a & ESC_LOCAL_MASK]; }
static inline void esc_local_w(UINT32 a, UINT32 d) { esc_local[a & ESC_LOCAL_MASK] = d; }

static void esc_push(UINT32 data)
{
	esc_reg[ESC_S_SP]--;
	esc_local_w(esc_reg[ESC_S_SP], data);
}

static UINT32 esc_pop()
{
	UINT32 data = esc_local_r(esc_reg[ESC_S_SP]);
	esc_reg[ESC_S_SP]++;
	return data;
}

static UINT32 esc_alu(UINT32 op, UINT32 a, UINT32 b, UINT32 size)
{
	UINT32 mask = esc_size_mask[size];
	UINT32 sign = (mask >> 1) + 1;
	a &= mask;
	b &= mask;

	UINT32 r;
	UINT8 flags = esc_flags & (ESC_F_C | ESC_F_V);
	switch (op)
	{
		case ESC_ALU_ADD:
			r = (a + b) & mask;
			flags = ((r < a) ? ESC_F_C : 0) | ((~(a ^ b) & (a ^ r) & sign) ? ESC_F_V : 0);
		break;
		case ESC_ALU_SUB:
			r = (a - b) & mask;
			flags = ((a < b) ? ESC_F_C : 0) | ((((a ^ b) & (a ^ r)) & sign) ? ESC_F_V : 0);
		break;
		case ESC_ALU_AND: r = a & b; break;
		case ESC_ALU_XOR: r = a ^ b; break;
		case ESC_ALU_OR:  r = a | b; break;
		default:          r = ~(a | b) & mask; break;
	}
	if (!r) flags |= ESC_F_Z;
	if (r & sign) flags |= ESC_F_N;
	esc_flags = flags;
	return r;
}

static void esc_do_boot()
{
	UINT32 base = esc_reg[ESC_S_BOOT] & 0xffffff;
	UINT32 count = esc_host_read(base, 0);
	if (count > ESC_LOCAL_MASK + 1) count = ESC_LOCAL_MASK + 1;
	for (UINT32 i = 0; i < count; i++)
		esc_local[i] = esc_host_read(base + 4 + (i * 4), 0);
	esc_icount -= count;
}

static void esc_execute_one(UINT32 op)
{
	UINT32 size = esc_lane(op, 7);
	UINT32 ra = esc_reg_a(op);
	UINT32 rb = esc_reg_b(op);
	UINT32 off = esc_off10(op);
	INT32 disp = (off & 0x200) ? (INT32)(off | ~0x3ff) : (INT32)off;
	UINT32 imm = esc_imm16(op);
	UINT32 mask = esc_size_mask[size];
	UINT32 npc = esc_pc + 1;

	if (!op)
	{
		esc_pc = npc & ESC_LOCAL_MASK;
		return;
	}

	switch (esc_lane(op, 0))
	{
		case 0:
			if (esc_is_branch(op))
			{
				// branch, displacement in words from the next instruction
				INT32 z = (esc_flags & ESC_F_Z) ? 1 : 0;
				INT32 n = (esc_flags & ESC_F_N) ? 1 : 0;
				INT32 c = (esc_flags & ESC_F_C) ? 1 : 0;
				INT32 v = (esc_flags & ESC_F_V) ? 1 : 0;
				INT32 taken = 0;
				switch (esc_op4(op))
				{
					case ESC_OP4(1, 0, 0, 0): taken = 1; break;							// jmp
					case ESC_OP4(1, 1, 0, 0): taken = 1; esc_push(npc); break;			// call
					case ESC_OP4(2, 0, 0, 0): taken = z; break;							// beq
					case ESC_OP4(3, 0, 0, 0): taken = !z; break;						// bne
					case ESC_OP4(0, 0, 1, 0): taken = n; break;							// bmi
					case ESC_OP4(1, 0, 1, 0): taken = !n; break;						// bpl
					case ESC_OP4(2, 0, 1, 0): taken = c; break;							// bcs
					case ESC_OP4(3, 0, 1, 0): taken = !c; break;						// bcc
					case ESC_OP4(1, 0, 2, 0): taken = !z && (n == v); break;			// bgt
					case ESC_OP4(3, 0, 2, 0): taken = !c && !z; break;					// bhi
					case ESC_OP4(0, 0, 3, 0): taken = n != v; break;					// blt
				}
				if (taken)
					npc = esc_pc + 1 + (INT16)imm;
			}
			else if (esc_op5(op) == ESC_OP5(1, 0, 2, 0, 0))
			{
				npc = esc_get_reg(ra) + disp; // jr
			}
			else if (esc_op5(op) == ESC_OP5(1, 1, 2, 0, 0))
			{
				esc_push(npc); // jsr
				npc = esc_get_reg(ra);
			}
			else
			{
				// li: 24-bit immediate, destination encoded in lanes 8, 3 and 10
				esc_set_reg(esc_reg_d(op), esc_imm24(op));
			}
		break;

		case 1:
			// absolute host access, 24-bit address
			if (esc_lane(op, 8) & 2)
				esc_host_write(esc_imm24(op), esc_get_reg(esc_reg_d(op)), 0);
			else
				esc_set_reg(esc_reg_d(op), esc_host_read(esc_imm24(op), 0));
		break;

		case 2:
			switch (esc_op5(op))
			{
				case ESC_OP5(1, 1, 0, 0, 2): esc_push(esc_get_reg(ra)); break;									// push
				case ESC_OP5(3, 1, 0, 0, 2): esc_set_reg(ra, esc_pop()); break;									// pop
				case ESC_OP5(1, 1, 0, 1, 2):																	// ret
				case ESC_OP5(3, 1, 0, 1, 2): npc = esc_pop(); break;
				case ESC_OP5(1, 0, 0, 3, 2): esc_set_reg(ra, (esc_get_reg(ra) & 0x0000ffff) | (imm << 16)); break;	// lih
				case ESC_OP5(3, 0, 0, 1, 2): { UINT32 t = esc_get_reg(rb); esc_set_reg(ra, (t << 16) | (t >> 16)); } break; // swap16
				case ESC_OP5(1, 0, 2, 1, 2): esc_set_reg(ra, (INT32)(INT16)esc_get_reg(rb)); break;				// ext.h
				case ESC_OP5(1, 0, 1, 1, 2): esc_set_reg(ra, (INT32)(INT8)esc_get_reg(rb)); break;				// ext.b
				case ESC_OP5(1, 0, 0, 2, 2): esc_reg[ESC_S_MULDIV] = esc_get_reg(ra) * esc_get_reg(rb); break;		// mul
				case ESC_OP5(1, 0, 2, 2, 2): esc_reg[ESC_S_MULDIV] = (INT32)(INT16)esc_get_reg(ra) * (INT32)(INT16)esc_get_reg(rb); break; // mul.h
				case ESC_OP5(3, 0, 2, 2, 2):																	// div.h
					if ((UINT16)esc_get_reg(rb))
						esc_reg[ESC_S_MULDIV] = (UINT16)esc_get_reg(ra) / (UINT16)esc_get_reg(rb);
				break;
				case ESC_OP5(3, 0, 0, 0, 2): esc_set_reg(ra, -esc_get_reg(rb)); break;							// neg (boot ram test only)
				default:
				{
					// shifts and rotates by one bit within the size; upper bits come from rB
					UINT32 sign = (mask >> 1) + 1;
					UINT32 a = esc_get_reg(rb);
					UINT32 v = a & mask;
					UINT32 r;
					switch (esc_op4(op))
					{
						case ESC_OP4(1, 2, 0, 2): // shl
						case ESC_OP4(1, 2, 1, 2): // asl
							r = (v << 1) & mask;
						break;
						case ESC_OP4(1, 2, 2, 2): r = ((v << 1) & mask) | ((v & sign) ? 1 : 0); break; // rol
						case ESC_OP4(3, 2, 0, 2): r = v >> 1; break;									// shr
						case ESC_OP4(3, 2, 1, 2): r = (v >> 1) | (v & sign); break;						// asr
						case ESC_OP4(3, 2, 2, 2): r = (v >> 1) | ((v & 1) ? sign : 0); break;			// ror
						default:
							esc_pc = npc & ESC_LOCAL_MASK;
						return;
					}
					esc_flags = (esc_flags & (ESC_F_C | ESC_F_V)) | (r ? 0 : ESC_F_Z) | ((r & sign) ? ESC_F_N : 0);
					esc_set_reg(ra, (a & ~mask) | r);
				}
				break;
			}
		break;

		case 3:
		{
			UINT32 a = esc_get_reg(ra);
			UINT32 rc = (off >> 3) & 0x3f;
			#define HOST_ADDR	(esc_get_reg(rb) + disp)
			#define LOCAL_ADDR	((esc_get_reg(rb) + disp) & ESC_LOCAL_MASK)
			switch (esc_op4(op))
			{
				// register-register: upper bits come from rB
				case ESC_OP4(1, 2, 0, 3): esc_set_reg(ra, (esc_get_reg(rb) & ~mask) | esc_alu(ESC_ALU_ADD, esc_get_reg(rb), esc_get_reg(rc), size)); break;
				case ESC_OP4(1, 2, 1, 3): esc_set_reg(ra, (esc_get_reg(rb) & ~mask) | esc_alu(ESC_ALU_SUB, esc_get_reg(rb), esc_get_reg(rc), size)); break;
				case ESC_OP4(1, 2, 2, 3): esc_set_reg(ra, (esc_get_reg(rb) & ~mask) | esc_alu(ESC_ALU_AND, esc_get_reg(rb), esc_get_reg(rc), size)); break;
				case ESC_OP4(1, 2, 3, 3): esc_set_reg(ra, (esc_get_reg(rb) & ~mask) | esc_alu(ESC_ALU_XOR, esc_get_reg(rb), esc_get_reg(rc), size)); break;
				case ESC_OP4(3, 2, 1, 3): esc_set_reg(ra, (esc_get_reg(rb) & ~mask) | esc_alu(ESC_ALU_OR,  esc_get_reg(rb), esc_get_reg(rc), size)); break;
				case ESC_OP4(3, 2, 3, 3): esc_set_reg(ra, (esc_get_reg(rb) & ~mask) | esc_alu(ESC_ALU_NOR, esc_get_reg(rb), esc_get_reg(rc), size)); break;

				// immediate, zero-extended: upper bits come from rA
				case ESC_OP4(1, 3, 0, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_ADD, a, imm, size)); break;
				case ESC_OP4(1, 3, 1, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_SUB, a, imm, size)); break;
				case ESC_OP4(1, 3, 2, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_AND, a, imm, size)); break;
				case ESC_OP4(1, 3, 3, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_XOR, a, imm, size)); break;
				case ESC_OP4(3, 3, 1, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_OR,  a, imm, size)); break;

				// loads zero-extend; local stores below a word keep the upper bits of the word
				case ESC_OP4(2, 0, 3, 3): esc_set_reg(ra, esc_host_read(HOST_ADDR, size)); break;
				case ESC_OP4(3, 0, 3, 3): esc_host_write(HOST_ADDR, a, size); break;
				case ESC_OP4(2, 1, 3, 3): esc_set_reg(ra, esc_local_r(LOCAL_ADDR) & mask); break;
				case ESC_OP4(3, 1, 3, 3): { UINT32 l = LOCAL_ADDR; esc_local_w(l, (esc_local_r(l) & ~mask) | (a & mask)); } break;

				// register op local memory
				case ESC_OP4(0, 1, 0, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_ADD, a, esc_local_r(LOCAL_ADDR), size)); break;
				case ESC_OP4(0, 1, 1, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_SUB, a, esc_local_r(LOCAL_ADDR), size)); break;
				case ESC_OP4(0, 1, 2, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_AND, a, esc_local_r(LOCAL_ADDR), size)); break;
				case ESC_OP4(0, 1, 3, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_XOR, a, esc_local_r(LOCAL_ADDR), size)); break;
				case ESC_OP4(2, 1, 1, 3): esc_set_reg(ra, (a & ~mask) | esc_alu(ESC_ALU_OR,  a, esc_local_r(LOCAL_ADDR), size)); break;

				// local memory op register
				case ESC_OP4(1, 1, 0, 3):
				case ESC_OP4(1, 1, 1, 3):
				case ESC_OP4(1, 1, 2, 3):
				case ESC_OP4(1, 1, 3, 3):
				{
					UINT32 l = LOCAL_ADDR;
					UINT32 m = esc_local_r(l);
					esc_local_w(l, (m & ~mask) | esc_alu(esc_memop_alu[esc_lane(op, 3)], m, a, size));
				}
				break;

				// compare with host memory
				case ESC_OP4(0, 0, 1, 3): esc_alu(ESC_ALU_SUB, a, esc_host_read(HOST_ADDR, size), size); break;
				case ESC_OP4(1, 0, 1, 3): esc_alu(ESC_ALU_SUB, esc_host_read(HOST_ADDR, size), a, size); break;
			}
			#undef HOST_ADDR
			#undef LOCAL_ADDR
		}
		break;
	}

	esc_pc = npc & ESC_LOCAL_MASK;
}

static void esc_run(INT32 cycles)
{
	esc_icount += cycles;

	if (esc_boot)
	{
		esc_boot = 0;
		esc_do_boot();
	}

	while (esc_icount > 0)
	{
		esc_execute_one(esc_fetch(esc_local[esc_pc & ESC_LOCAL_MASK]));
		esc_icount--;
	}

	if (esc_icount < -0x100000) esc_icount = 0;
}

static void esc_scan(INT32 nAction)
{
	SCAN_VAR(esc_reg);
	SCAN_VAR(esc_pc);
	SCAN_VAR(esc_flags);
	SCAN_VAR(esc_boot);
	SCAN_VAR(esc_icount);
}

// adc0834 (racin' force steering / gas)
static UINT8 adc_conversion()
{
	INT32 ch = adc_odd + (adc_sel1 * 2);
	INT32 pos = (ch == 0) ? analog_steer : (ch == 1) ? analog_gas : 0;
	INT32 neg = 0;
	if (adc_sgl == 0) {
		INT32 nch = ch ^ 1;
		neg = (nch == 0) ? analog_steer : (nch == 1) ? analog_gas : 0;
	}
	INT32 r = pos - neg;
	return (r < 0) ? 0 : (r > 255) ? 255 : r;
}

static void adc_write(INT32 clk, INT32 di, INT32 cs)
{
	adc_di = di;

	if (adc_cs == 0 && cs != 0) { adc_state = 0; adc_do = 1; }	// idle
	if (adc_cs != 0 && cs == 0) { adc_state = 1; adc_do = 1; }	// wait for start
	adc_cs = cs;

	if (adc_cs == 0)
	{
		if (adc_clk == 0 && clk != 0)
		{
			switch (adc_state)
			{
				case 1: // wait for start
					if (adc_di) { adc_state = 2; adc_sgl = adc_odd = adc_sel1 = 0; adc_bit = 0; }
				break;

				case 2: // shift mux
					if (adc_bit == 0 && adc_di) adc_sgl = 1;
					if (adc_bit == 1 && adc_di) adc_odd = 1;
					if (adc_bit == 2 && adc_di) adc_sel1 = 1;
					adc_bit++;
					if (adc_bit == 3) adc_state = 3;
				break;

				case 5: // wait for se
					adc_state = 6; adc_bit = 1;
				break;
			}
		}

		if (adc_clk != 0 && clk == 0)
		{
			switch (adc_state)
			{
				case 3: // mux settle
					adc_output = adc_conversion();
					adc_state = 4; adc_bit = 7; adc_do = 0;
				break;

				case 4: // msb first
					adc_do = (adc_output >> adc_bit) & 1;
					adc_bit--;
					if (adc_bit < 0) adc_state = 5;
				break;

				case 6: // lsb first
					adc_do = (adc_output >> adc_bit) & 1;
					adc_bit++;
					if (adc_bit == 8) adc_state = 7;
				break;

				case 7:
					adc_state = 0; adc_do = 0;
				break;
			}
		}
	}

	adc_clk = clk;
}

// misc main board hardware
static void k053252_write(INT32 offset, UINT8 data)
{
	offset &= 0x0f;
	k053252_regs[offset] = data;

	switch (offset)
	{
		case 0x0e: // int1 (vblank) ack
			SekSetIRQLine(0, 1, CPU_IRQSTATUS_NONE);
			gx_syncen |= 0x20;
		break;

		case 0x0f: // int2 (hblank) ack
			SekSetIRQLine(0, 2, CPU_IRQSTATUS_NONE);
			gx_syncen |= 0x40;
		break;
	}
}

static UINT8 k053252_read(INT32 offset)
{
	offset &= 0x0f;

	INT32 vc = ((k053252_regs[8] << 8) | k053252_regs[9]) & 0x1ff;
	INT32 vpos = SekTotalCycles(0) / (nSekCyclesScanline ? nSekCyclesScanline : 1);

	switch (offset)
	{
		case 0x0e: return ((vpos - (vc + 1)) >> 8) & 1;
		case 0x0f: return (vpos - (vc + 1)) & 0xff;
	}

	return k053252_regs[offset];
}

static void eeprom_port_write(INT32 offset, UINT8 data)
{
	if (offset == 0)
	{
		// 7 watchdog, 6 sprite bank, 5 bg gradient, 4,3 coin counters, 2-0 eeprom clk/cs/data
		EEPROMWrite(data & 0x04, data & 0x02, data & 0x01);
		gx_wrport1_0 = data;
	}
	else if (offset == 1)
	{
		// 7 mask all, 6 lan, 5 ccu2, 4 esc, 3 excpu, 2 obj, 1 ccu1-int2, 0 ccu1-int1
		gx_wrport1_1 = data;

		// gx_syncen ensures each irq is triggered at least once after being enabled,
		// but not when enabled by its own handler before the K053252 acknowledge
		if (gx_wrport1_1 & 0x80)
		{
			UINT8 arm = gx_wrport1_1 & 0x1f;
			if (!(gx_syncen & 0x20)) arm &= ~1;
			if (!(gx_syncen & 0x40)) arm &= ~2;
			gx_syncen |= arm;
		}
	}
}

#define K55_PALBASE_BG		0
#define K55_CONTROL			1
#define K55_COLSEL_0		2
#define K55_COLCHG_ON		6
#define K55_PRIINP_0		7
#define K55_PRIINP_1		8
#define K55_PRIINP_2		9
#define K55_PRIINP_3		10
#define K55_PRIINP_6		13
#define K55_PRIINP_7		14
#define K55_PRIINP_8		15
#define K55_PRIINP_9		16
#define K55_PRIINP_10		17
#define K55_OINPRI_ON		19
#define K55_S2INPRI_ON		21
#define K55_PALBASE_A		23
#define K55_PALBASE_B		24
#define K55_PALBASE_C		25
#define K55_PALBASE_D		26
#define K55_PALBASE_OBJ		27
#define K55_PALBASE_SUB1	28
#define K55_PALBASE_SUB2	29
#define K55_BLEND_ENABLES	33
#define K55_VINMIX_ON		34
#define K55_OSBLEND_ENABLES	35
#define K55_OSBLEND_ON		36
#define K55_SHAD1_PRI		37
#define K55_SHAD2_PRI		38
#define K55_SHAD3_PRI		39
#define K55_SHD_ON			40
#define K55_SHD_PRI_SEL		41
#define K55_VBRI			42
#define K55_OSBRI			43
#define K55_OSBRI_ON		44
#define K55_INPUT_ENABLES	45

#define K55_INP_OBJ			0x10
#define K55_INP_SUB2		0x40

#define K338_REG_BGC_R		0
#define K338_REG_BGC_GB		1
#define K338_REG_SHAD1R		2
#define K338_REG_BRI3		11
#define K338_REG_PBLEND		13
#define K338_REG_CONTROL	15
#define K338_CTL_KILL		0x01
#define K338_CTL_MIXPRI		0x02
#define K338_CTL_CLIPSL		0x20

#define GX_MIXSHIFT			16
#define GX_COLORMASK		0x0000ffff

// k056832
#define K56_PAGE_COUNT		16
#define K56_PAGE_WIDTH		512
#define K56_PAGE_HEIGHT		256

struct K056832State {
	UINT16 regs[0x20];
	INT32 x[4], y[4], w[4], h[4], dx[4], dy[4];
	INT32 layer_tile_mode[4];
	INT32 page_tile_mode[K56_PAGE_COUNT];
	INT32 layer_assoc_with_page[K56_PAGE_COUNT];
	INT32 layer_association;
	INT32 default_layer_association;
	INT32 active_layer;
	INT32 selected_page;
	INT32 cur_gfx_banks;
	INT32 rom_half;
};

static K056832State k56;
static UINT16 *k56_vram;				// 16 pages + the external linescroll page, 0x1000 words each
static INT32 k56_layer_offs[4][2];
static INT32 k56_djmain_hack;			// 2 = no layer association (winning spike)
static INT32 k56_pen_split[K56_PAGE_COUNT]; // COLPRI: (penmask << 8) | threshold, -1 = off (set by the mixer)

// tile info cache, valid for one tilemap draw
static UINT32 *k56_tc_stamp;			// [16][2048]
static UINT32 *k56_tc_info;			// [16][2048] palbase << 8 | category << 2 | flip
static INT32 *k56_tc_code;				// [16][2048]
static UINT32 k56_stamp;

// k053246 / k055673
static UINT8 k46_regs[8];
static UINT16 k47_regs[8];
static INT32 nSpriteTotal = 0;			// element count (code wrap)

// k055555
static UINT8 k55_regs[0x80];

// k054338
static UINT16 k338_regs[0x20];
static INT32 k338_shd_rgb[9];

// mixer state (konamigx_v.cpp)
static INT32 vrcbk[4];
static INT32 coreg, coregshift, k053247_opset;
static INT32 obj_oinprion, obj_ocblk, obj_opri;
static INT32 t_vcblk[6], t_vinmix, t_vmixon, t_osinmix, t_osmixon;
static UINT8 gx_brightness[3];
static UINT8 gx_current_brightness = 0xff;

static UINT32 *gx_bitmap;				// visible area, xRGB888
static UINT32 *gx_pens;				// DrvPalette with the current pen contrast (brightness)
static UINT8 gx_pens_bri = 0;			// brightness gx_pens was built with
static UINT8 *gx_objzbuf;
static UINT8 *gx_shdzbuf;
static UINT8 *gx_topmost;				// screen priority bitmap: topmost priority code at each pixel
static INT32 gx_topmost_on;
static const UINT8 *gx_topmost_shadow;	// [256] shadow enable per topmost priority, NULL = no test
static UINT32 *gx_shadow_tab[4];		// 32768-entry rgb15 shadow / highlight tables
static INT32 gx_shadow_param[4][4];		// dr, dg, db, noclip the tables were built with
static INT32 gx_shadow_mode;

static INT32 gx_minx, gx_maxx, gx_miny, gx_maxy; // visible area
static INT32 gx_w, gx_h;				// size of one screen
static INT32 gx_dual;					// type 3/4: two monitors, side by side in the output
static INT32 gx_one_screen;				// type 3/4: "number of screens" dip at 1, the output is just the left monitor
static INT32 gx_full_w;					// type 3/4: width of the output with both monitors
static UINT32 *gx_screens[2];			// type 3/4: left (main) and right (sub) monitor
static UINT32 *gx_dual_out;				// type 3/4: both monitors
static INT32 gx_cur_frame;				// type 3/4: monitor the board outputs this frame (1 = left)
static UINT8 type3_psac2_bank;			// type 3: psac2 tilemap select
static UINT8 type3_spriteram_bank;		// type 3/4: sprite list bank
static INT32 gx_xextent, gx_yextent;	// left + right + 1, top + bottom + 1 (tilemap flip centre)

struct GxObj { UINT32 order; INT32 offs, code, color, idx; };
static GxObj gx_objpool[6 * 2 + 256 + 512 + 8];
static GxObj gx_deferred[512];
static UINT8 t1_priority_used[256];	// type 1: terrain priorities in use this frame

// blending helpers
static inline UINT32 gx_alpha_blend(UINT32 d, UINT32 s, UINT8 level)
{
	return ((((s & 0x0000ff) * level + (d & 0x0000ff) * (256 - level)) >> 8) & 0x0000ff) |
		   ((((s & 0x00ff00) * level + (d & 0x00ff00) * (256 - level)) >> 8) & 0x00ff00) |
		   ((((s & 0xff0000) * level + (d & 0xff0000) * (256 - level)) >> 8) & 0xff0000);
}

static inline UINT32 gx_add_blend(UINT32 d, UINT32 s)
{
	INT32 r = ((d >> 16) & 0xff) + ((s >> 16) & 0xff); if (r > 0xff) r = 0xff;
	INT32 g = ((d >>  8) & 0xff) + ((s >>  8) & 0xff); if (g > 0xff) g = 0xff;
	INT32 b = ((d >>  0) & 0xff) + ((s >>  0) & 0xff); if (b > 0xff) b = 0xff;
	return (r << 16) | (g << 8) | b;
}

static void gx_set_shadow_dRGB32(INT32 mode, INT32 dr, INT32 dg, INT32 db, INT32 noclip)
{
	if (dr < -0xff) dr = -0xff; else if (dr > 0xff) dr = 0xff;
	if (dg < -0xff) dg = -0xff; else if (dg > 0xff) dg = 0xff;
	if (db < -0xff) db = -0xff; else if (db > 0xff) db = 0xff;
	noclip = noclip ? 1 : 0;

	INT32 *p = gx_shadow_param[mode];
	if (p[0] == dr && p[1] == dg && p[2] == db && p[3] == noclip) return;
	p[0] = dr; p[1] = dg; p[2] = db; p[3] = noclip;

	UINT32 *tab = gx_shadow_tab[mode];
	for (INT32 i = 0; i < 32768; i++)
	{
		INT32 r5 = (i >> 10) & 0x1f, g5 = (i >> 5) & 0x1f, b5 = i & 0x1f;
		INT32 r = ((r5 << 3) | (r5 >> 2)) + dr;
		INT32 g = ((g5 << 3) | (g5 >> 2)) + dg;
		INT32 b = ((b5 << 3) | (b5 >> 2)) + db;

		if (!noclip) {
			r = (r < 0) ? 0 : (r > 0xff) ? 0xff : r;
			g = (g < 0) ? 0 : (g > 0xff) ? 0xff : g;
			b = (b < 0) ? 0 : (b > 0xff) ? 0xff : b;
		}

		tab[i] = ((r & 0xff) << 16) | ((g & 0xff) << 8) | (b & 0xff);
	}
}

static inline UINT32 gx_shadow_pixel(UINT32 pix)
{
	return gx_shadow_tab[gx_shadow_mode][((pix >> 9) & 0x7c00) | ((pix >> 6) & 0x03e0) | ((pix >> 3) & 0x001f)];
}

static void gx_build_pens()
{
	// palette pen contrast
	UINT8 lut[256];
	double contrast = gx_current_brightness / 255.0;
	for (INT32 i = 0; i < 256; i++) {
		INT32 v = (INT32)((double)i * contrast);
		lut[i] = (v > 0xff) ? 0xff : v;
	}

	for (INT32 i = 0; i < 0x2000; i++) {
		UINT32 c = DrvPalette[i];
		gx_pens[i] = (lut[(c >> 16) & 0xff] << 16) | (lut[(c >> 8) & 0xff] << 8) | lut[c & 0xff];
	}

	gx_pens_bri = gx_current_brightness;
}

static void gx_set_current_brightness(UINT8 bri)
{
	if (gx_current_brightness != bri) {
		gx_current_brightness = bri;
		gx_build_pens();
	}
}

// K054338 (CLCT)
static void k338_word_w(INT32 offset, UINT16 data, UINT16 mem_mask)
{
	offset &= 0x0f;
	k338_regs[offset] = (k338_regs[offset] & ~mem_mask) | (data & mem_mask);
}

static void k338_update_all_shadows()
{
	INT32 noclip = k338_regs[K338_REG_CONTROL] & K338_CTL_CLIPSL;

	for (INT32 i = 0; i < 9; i++)
	{
		INT32 d = k338_regs[K338_REG_SHAD1R + i] & 0x1ff;
		if (d >= 0x100) d -= 0x200;
		k338_shd_rgb[i] = d;
	}

	if (nGxType == 4)
	{
		// rushing heroes seems to specify shadows in another format, or it's not being interpreted properly
		for (INT32 i = 0; i < 3; i++) gx_set_shadow_dRGB32(i, -80, -80, -80, 0);
		return;
	}

	gx_set_shadow_dRGB32(0, k338_shd_rgb[0], k338_shd_rgb[1], k338_shd_rgb[2], noclip);
	gx_set_shadow_dRGB32(1, k338_shd_rgb[3], k338_shd_rgb[4], k338_shd_rgb[5], noclip);
	gx_set_shadow_dRGB32(2, k338_shd_rgb[6], k338_shd_rgb[7], k338_shd_rgb[8], noclip);
}

static void k338_fill_solid_bg()
{
	UINT32 bgcolor = ((k338_regs[K338_REG_BGC_R] & 0xff) << 16) | k338_regs[K338_REG_BGC_GB];

	for (INT32 i = 0; i < gx_w * gx_h; i++) gx_bitmap[i] = bgcolor;
}

static void k338_fill_backcolor(INT32 palbase, INT32 mode) // unified k054338/k055555 bg fill (p.67)
{
	if ((mode & 0x02) == 0)
	{
		UINT32 c = gx_pens[palbase & 0x1fff];
		for (INT32 i = 0; i < gx_w * gx_h; i++) gx_bitmap[i] = c;
	}
	else if ((mode & 0x01) == 0)
	{
		// vertical gradient, one pen per screen line
		for (INT32 y = gx_miny; y <= gx_maxy; y++) {
			UINT32 c = gx_pens[(palbase + y) & 0x1fff];
			UINT32 *dst = gx_bitmap + (y - gx_miny) * gx_w;
			for (INT32 x = 0; x < gx_w; x++) dst[x] = c;
		}
	}
	else
	{
		// horizontal gradient
		for (INT32 y = 0; y < gx_h; y++) {
			UINT32 *dst = gx_bitmap + y * gx_w;
			for (INT32 x = gx_minx; x <= gx_maxx; x++) dst[x - gx_minx] = gx_pens[(palbase + x) & 0x1fff];
		}
	}
}

static INT32 k338_set_alpha_level(INT32 pblend)
{
	if (!pblend) return 255;

	pblend &= 3;
	UINT8 mixset = k338_regs[K338_REG_PBLEND + ((pblend >> 1) & 1)] >> ((~pblend << 3) & 8);
	INT32 mixlv = mixset & 0x1f;
	INT32 additive_mode = (mixset & 0x20) ? 1 : 0;
	if (!additive_mode) mixlv = 0x1f - mixlv; // alpha invert (konamigx_mixer_init)

	mixlv = (mixlv << 3) | (mixlv >> 2);
	INT32 mixpri = (k338_regs[K338_REG_CONTROL] & K338_CTL_MIXPRI) ? 1 : 0;
	mixlv |= additive_mode << 8;
	mixlv |= mixpri << 9;

	return mixlv; // pa llll llll: mixpri, additive, alpha level
}

// K055555 (PCU2)
static void k55_long_reg_write(UINT32 address, UINT8 data)
{
	// 8-bit registers on the even bytes (bits 31-24 and 15-8 of each dword)
	k55_regs[((address & 0xff) >> 1) & 0x7f] = data;
}

// K056832 (tilemaps)
static void k56_mark_plane_dirty(INT32 layer)
{
	for (INT32 i = 0; i < K56_PAGE_COUNT; i++)
		if (k56.layer_assoc_with_page[i] == layer)
			k56.page_tile_mode[i] = k56.layer_tile_mode[layer];
}

static void k56_mark_all_tilemaps_dirty()
{
	for (INT32 i = 0; i < K56_PAGE_COUNT; i++)
		if (k56.layer_assoc_with_page[i] != -1)
			k56.page_tile_mode[i] = k56.layer_tile_mode[k56.layer_assoc_with_page[i]];
}

static void k56_update_page_layout()
{
	k56.layer_association = k56.default_layer_association;

	// disable association if a layer grabs the entire 4x4 map
	for (INT32 layer = 0; layer < 4; layer++) {
		if (!k56.y[layer] && !k56.x[layer] && k56.h[layer] == 3 && k56.w[layer] == 3) {
			k56.layer_association = 0;
			break;
		}
	}

	if (k56_djmain_hack == 2) k56.layer_association = 0;

	for (INT32 i = 0; i < K56_PAGE_COUNT; i++) k56.layer_assoc_with_page[i] = -1;

	for (INT32 layer = 0; layer < 4; layer++)
	{
		INT32 rowstart = k56.y[layer];
		INT32 colstart = k56.x[layer];
		INT32 rowspan  = k56.h[layer] + 1;
		INT32 colspan  = k56.w[layer] + 1;
		INT32 setlayer = (k56.layer_association) ? layer : k56.active_layer;

		for (INT32 r = 0; r < rowspan; r++) {
			for (INT32 c = 0; c < colspan; c++) {
				INT32 page = (((rowstart + r) & 3) << 2) + ((colstart + c) & 3);
				if (k56_djmain_hack != 1 || k56.layer_assoc_with_page[page] == -1)
					k56.layer_assoc_with_page[page] = setlayer;
			}
		}
	}

	k56_mark_all_tilemaps_dirty();
}

static void k56_change_rambank()
{
	INT32 bank = k56.regs[0x19];

	if (k56.regs[0] & 0x02) // external linescroll enable
		k56.selected_page = K56_PAGE_COUNT;
	else
		k56.selected_page = ((bank >> 1) & 0xc) | (bank & 3);
}

static void k56_change_rombank()
{
	UINT32 bank = k56.regs[0x1a] | (k56.regs[0x1b] << 16);
	UINT32 num_banks = nTileRomLen / 0x2000;

	k56.cur_gfx_banks = num_banks ? (bank % num_banks) : 0;
}

static void k56_word_w(INT32 offset, UINT16 data, UINT16 mem_mask)
{
	offset &= 0x1f;

	UINT16 old_data = k56.regs[offset];
	k56.regs[offset] = (old_data & ~mem_mask) | (data & mem_mask);
	UINT16 new_data = k56.regs[offset];

	if (new_data == old_data) return;

	switch (offset)
	{
		case 0x00: // screen flip (handled when drawing), external linescroll ram page enable
			if ((new_data & 0x02) != (old_data & 0x02)) k56_change_rambank();
		break;

		case 0x04: // tile mode: 0 = 512x1, 1 = 8x8
			for (INT32 layer = 0; layer < 4; layer++) {
				INT32 mask = 1 << layer;
				INT32 i = new_data & mask;
				if (i != (old_data & mask)) {
					k56.layer_tile_mode[layer] = i;
					k56_mark_plane_dirty(layer);
				}
			}
		break;

		case 0x19:
			k56_change_rambank();
		break;

		case 0x1a: // rom bank select for checksum
		case 0x1b: // secondary rom bank select
			k56_change_rombank();
		break;

		default:
		{
			INT32 layer = offset & 3;

			if (offset >= 0x08 && offset <= 0x0b) {
				k56.y[layer] = (new_data & 0x18) >> 3;
				k56.h[layer] = (new_data & 0x3);
				k56.active_layer = layer;
				k56_update_page_layout();
			} else if (offset >= 0x0c && offset <= 0x0f) {
				k56.x[layer] = (new_data & 0x18) >> 3;
				k56.w[layer] = (new_data & 0x03);
				k56.active_layer = layer;
				k56_update_page_layout();
			} else if (offset >= 0x10 && offset <= 0x13) {
				k56.dy[layer] = (INT16)new_data;
			} else if (offset >= 0x14 && offset <= 0x17) {
				k56.dx[layer] = (INT16)new_data;
			}
		}
		break;
	}
}

static void k56_write_byte(INT32 offset, UINT8 data)
{
	if (offset & 1)
		k56_word_w(offset >> 1, data, 0x00ff);
	else
		k56_word_w(offset >> 1, data << 8, 0xff00);
}

static inline UINT16 k56_ram_word_r(INT32 offset)
{
	k56.rom_half = 0; // reading from tile ram resets the rom readback "half" offset
	return k56_vram[(k56.selected_page << 12) + (offset & 0xfff)];
}

static inline void k56_ram_word_w(INT32 offset, UINT16 data, UINT16 mem_mask)
{
	UINT16 *p = &k56_vram[(k56.selected_page << 12) + (offset & 0xfff)];
	*p = (*p & ~mem_mask) | (data & mem_mask);
}

// COLPRI: per page, pens with (pen & penmask) <= threshold go to tilemap layer 1
static INT32 k56_set_pen_split(const INT32 *threshold, const UINT8 *penmask)
{
	INT32 split_layers = 0;

	for (INT32 i = 0; i < K56_PAGE_COUNT; i++)
	{
		INT32 layer = k56.layer_association ? k56.layer_assoc_with_page[i] : -1;
		INT32 split = (layer >= 0 && threshold[layer] >= 0) ? ((penmask[layer] << 8) | threshold[layer]) : -1;
		if (split >= 0) split_layers |= 1 << layer;
		k56_pen_split[i] = split;
	}

	return split_layers;
}

static UINT32 k56_get_tile_info(INT32 page, INT32 tile_index, INT32 *code)
{
	static const INT32 shiftmasks[4][4] = { { 6, 0x3f, 0, 0x00 }, { 4, 0x0f, 2, 0x30 }, { 2, 0x03, 2, 0x3c }, { 0, 0x00, 2, 0x3f } };

	UINT16 *mem = &k56_vram[(page << 12) + (tile_index << 1)];
	INT32 layer;

	if (k56.layer_association) {
		layer = k56.layer_assoc_with_page[page];
		if (layer == -1) layer = 0; // use layer 0's palette info for unmapped pages
	} else {
		layer = k56.active_layer;
	}

	INT32 fbits = (k56.regs[3] >> 6) & 3;
	INT32 flip  = (k56.regs[1] >> (layer << 1)) & 3; // tile-flip override
	const INT32 *sm = shiftmasks[fbits];
	INT32 attr  = mem[0];
	INT32 c     = mem[1];

	flip &= (attr >> sm[0]) & 3;
	INT32 color = (attr & sm[1]) | ((attr >> sm[2]) & sm[3]);

	// konamigx type2_tile_callback
	c = (tilebanks[(c & 0xe000) >> 13] << 13) + (c & 0x1fff);
	INT32 category = (color >> 4) & 3; // the tile's mix code is its category

	// K055555GX_decode_vmixcolor (see p.62 7.2.6 and p.27 3.3)
	INT32 vcb  = t_vcblk[layer] << 6;
	INT32 von  = (t_vmixon >> (layer << 1)) & 3;
	INT32 pl45 = ((color >> 4) & 3) & von;
	color = (color & 0xf) | (pl45 << 4) | vcb;

	*code = c % nTileCount;

	return (((color % 512) * 16) << 8) | (category << 2) | flip;
}

struct K56Blit {
	INT32 part;			// 0 = TILEMAP_DRAW_LAYER0, 1 = TILEMAP_DRAW_LAYER1 (COLPRI back pens)
	INT32 mode[4];		// per category: 0 skip, 1 solid, 2 alpha, 3 additive
	INT32 alpha[4];
	INT32 top_on;
	UINT8 top_pri;
};

static void k56_page_draw(INT32 page, INT32 scrollx, INT32 scrolly, INT32 minx, INT32 maxx, INT32 miny, INT32 maxy, const K56Blit *b)
{
	if (minx < gx_minx) minx = gx_minx;
	if (maxx > gx_maxx) maxx = gx_maxx;
	if (miny < gx_miny) miny = gx_miny;
	if (maxy > gx_maxy) maxy = gx_maxy;
	if (minx > maxx || miny > maxy) return;

	INT32 flipx = k56.regs[0] & 0x10;
	INT32 flipy = k56.regs[0] & 0x20;
	INT32 split = k56_pen_split[page];
	INT32 split_mask = (split >= 0) ? (split >> 8) : 0;
	INT32 split_thr  = (split >= 0) ? (split & 0xff) : 0;

	UINT32 *stamp = k56_tc_stamp + page * 2048;
	UINT32 *info  = k56_tc_info + page * 2048;
	INT32  *codes = k56_tc_code + page * 2048;

	for (INT32 y = miny; y <= maxy; y++)
	{
		INT32 py = (flipy ? (gx_yextent - 1 - y + scrolly) : (y + scrolly)) & (K56_PAGE_HEIGHT - 1);
		INT32 px = (flipx ? (gx_xextent - 1 - minx + scrollx) : (minx + scrollx)) & (K56_PAGE_WIDTH - 1);
		INT32 pxinc = flipx ? -1 : 1;

		UINT32 *dst = gx_bitmap + (y - gx_miny) * gx_w - gx_minx;
		UINT8 *pri  = gx_topmost + (y - gx_miny) * gx_w - gx_minx;
		INT32 row = (py >> 3) << 6;
		INT32 last_tile = -1;
		INT32 mode = 0, alpha = 0, palbase = 0, flip = 0;
		const UINT8 *gfx = NULL;

		for (INT32 x = minx; x <= maxx; x++, px = (px + pxinc) & (K56_PAGE_WIDTH - 1))
		{
			INT32 ti = row | (px >> 3);
			if (ti != last_tile)
			{
				last_tile = ti;
				if (stamp[ti] != k56_stamp) {
					stamp[ti] = k56_stamp;
					info[ti] = k56_get_tile_info(page, ti, &codes[ti]);
				}
				UINT32 inf = info[ti];
				INT32 cat = (inf >> 2) & 3;
				mode = b->mode[cat];
				alpha = b->alpha[cat];
				palbase = inf >> 8;
				flip = inf & 3;
				INT32 ty = py & 7; if (flip & 2) ty ^= 7;
				gfx = DrvGfxROMExp0 + (codes[ti] << 6) + (ty << 3);
			}

			if (mode == 0) continue;

			INT32 tx = px & 7; if (flip & 1) tx ^= 7;
			INT32 pen = gfx[tx];
			if (pen == 0) continue;

			INT32 back = (split >= 0) ? (((pen & split_mask) <= split_thr) ? 1 : 0) : 0;
			if (back != b->part) continue;

			UINT32 c = gx_pens[(palbase + pen) & 0x1fff];

			switch (mode) {
				case 1: dst[x] = c; break;
				case 2: dst[x] = gx_alpha_blend(dst[x], c, alpha); break;
				case 3: {
					UINT32 mul = alpha + 1; // 255 is a full add
					UINT32 scaled = ((((c >> 16) & 0xff) * mul >> 8) << 16) | ((((c >> 8) & 0xff) * mul >> 8) << 8) | ((c & 0xff) * mul >> 8);
					dst[x] = gx_add_blend(dst[x], scaled);
				}
				break;
			}

			if (b->top_on) pri[x] = b->top_pri;
		}
	}
}

static void k56_tilemap_draw(INT32 layer, const K56Blit *b)
{
	INT32 last_dx, last_visible, last_active;
	INT32 sx, sy, ay, tx, ty, width, height;
	INT32 clipw, clipx, cliph, clipy, clipmaxy;
	INT32 line_height, line_endy, line_starty, line_y;
	INT32 sdat_start, sdat_walk, sdat_adv, sdat_wrapmask, sdat_offs;
	INT32 pageIndex, flipx, flipy, corr, r, c;
	INT32 cminy, cmaxy, cminx, cmaxx;
	INT32 dminy, dmaxy, dminx, dmaxx;
	INT32 drawrect_minx = 0, drawrect_maxx = -1, drawrect_miny, drawrect_maxy;
	UINT16 *p_scroll_data;
	UINT16 ram16[2];

	k56_stamp++;

	INT32 rowstart = k56.y[layer];
	INT32 colstart = k56.x[layer];
	INT32 rowspan  = k56.h[layer] + 1;
	INT32 colspan  = k56.w[layer] + 1;
	INT32 dy = k56.dy[layer];
	INT32 dx = k56.dx[layer];
	INT32 scrollbank = ((k56.regs[0x18] >> 1) & 0xc) | (k56.regs[0x18] & 3);
	INT32 scrollmode = (k56.regs[0x05] >> (layer << 1)) & 3;

	height = rowspan * K56_PAGE_HEIGHT;
	width  = colspan * K56_PAGE_WIDTH;

	cminx = gx_minx;
	cmaxx = gx_maxx;
	cminy = gx_miny;
	cmaxy = gx_maxy;

	// flip correction registers
	flipy = k56.regs[0] & 0x20;
	if (flipy) {
		corr = k56.regs[0x3c/2];
		if (corr & 0x400) corr |= 0xfffff800;
	} else {
		corr = 0;
	}

	dy += corr;
	ay = (UINT32)(dy - k56_layer_offs[layer][1]) % height;

	flipx = k56.regs[0] & 0x10;
	if (flipx) {
		corr = k56.regs[0x3a/2];
		if (corr & 0x800) corr |= 0xfffff000;
	} else {
		corr = 0;
	}

	corr -= k56_layer_offs[layer][0];

	switch (scrollmode)
	{
		case 0: // linescroll
			p_scroll_data = &k56_vram[scrollbank << 12] + ((layer << 11) >> 1);
			line_height = 1;
			sdat_wrapmask = 0x3ff;
			sdat_adv = 2;
		break;
		case 2: // rowscroll
			p_scroll_data = &k56_vram[scrollbank << 12] + ((layer << 11) >> 1);
			line_height = 8;
			sdat_wrapmask = 0x3ff;
			sdat_adv = 16;
		break;
		default: // xyscroll
			p_scroll_data = ram16;
			line_height = K56_PAGE_HEIGHT;
			sdat_wrapmask = 0;
			sdat_adv = 0;
			ram16[0] = 0;
			ram16[1] = dx;
		break;
	}
	if (flipy) sdat_adv = -sdat_adv;

	last_active = k56.active_layer;

	// the tilemap core flips each page around the visible area's center
	const INT32 page_scrolly = flipy ? (ay + gx_yextent + height - K56_PAGE_HEIGHT) % height : ay;

	for (r = 0; r < rowspan; r++)
	{
		if (rowspan > 1)
		{
			sy = page_scrolly;
			ty = r * K56_PAGE_HEIGHT;

			if (!flipy)
			{
				// handle bottom-edge wraparoundness and cull off-screen tilemaps
				if ((r == 0) && (sy > height - K56_PAGE_HEIGHT)) sy -= height;
				if ((sy + K56_PAGE_HEIGHT <= ty) || (sy - K56_PAGE_HEIGHT >= ty)) continue;

				// switch frame of reference and clip y
				if ((ty -= sy) >= 0)
				{
					cliph = K56_PAGE_HEIGHT - ty;
					clipy = line_starty = ty;
					line_endy = K56_PAGE_HEIGHT;
					sdat_start = 0;
				}
				else
				{
					cliph = K56_PAGE_HEIGHT + ty;
					ty = -ty;
					clipy = line_starty = 0;
					line_endy = cliph;
					sdat_start = ty;
					if (scrollmode == 2)
					{
						sdat_start &= ~7;
						line_starty -= ty & 7;
					}
				}
			}
			else
			{
				ty += K56_PAGE_HEIGHT;

				// handle top-edge wraparoundness and cull off-screen tilemaps
				if ((r == rowspan - 1) && (sy < K56_PAGE_HEIGHT)) sy += height;
				if ((sy + K56_PAGE_HEIGHT <= ty) || (sy - K56_PAGE_HEIGHT >= ty)) continue;

				// switch frame of reference and clip y
				if ((ty -= sy) <= 0)
				{
					cliph = K56_PAGE_HEIGHT + ty;
					clipy = line_starty = -ty;
					line_endy = K56_PAGE_HEIGHT;
					sdat_start = K56_PAGE_HEIGHT - 1;
					if (scrollmode == 2) sdat_start &= ~7;
				}
				else
				{
					cliph = K56_PAGE_HEIGHT - ty;
					clipy = line_starty = 0;
					line_endy = cliph;
					sdat_start = cliph - 1;
					if (scrollmode == 2)
					{
						sdat_start &= ~7;
						line_starty -= ty & 7;
					}
				}
			}
		}
		else
		{
			cliph = line_endy = K56_PAGE_HEIGHT;
			clipy = line_starty = 0;

			if (!flipy)
				sdat_start = dy;
			else
				sdat_start = K56_PAGE_HEIGHT - 1;

			if (scrollmode == 2)
			{
				sdat_start &= ~7;
				line_starty -= dy & 7;
			}
		}

		sdat_start += r * K56_PAGE_HEIGHT;
		sdat_start <<= 1;

		clipmaxy = clipy + cliph - 1;

		for (c = 0; c < colspan; c++)
		{
			pageIndex = (((rowstart + r) & 3) << 2) + ((colstart + c) & 3);

			if (k56.layer_association)
			{
				if (k56.layer_assoc_with_page[pageIndex] != layer) continue;
			}
			else
			{
				if (k56.layer_assoc_with_page[pageIndex] == -1) continue;

				k56.active_layer = layer;
			}

			// no k055555 attached to the k056832 on gx
			if (!pageIndex) k56.active_layer = 0;

			if (!k56.page_tile_mode[pageIndex]) continue; // linemap (512x1) mode isn't enabled on gx

			last_dx = 0x100000;
			last_visible = 0;

			for (sdat_walk = sdat_start, line_y = line_starty; line_y < line_endy; sdat_walk += sdat_adv, line_y += line_height)
			{
				dminy = line_y;
				dmaxy = line_y + line_height - 1;

				if (dminy < clipy) dminy = clipy;
				if (dmaxy > clipmaxy) dmaxy = clipmaxy;
				if (dminy > cmaxy || dmaxy < cminy) continue;

				sdat_offs = sdat_walk & sdat_wrapmask;

				drawrect_miny = (dminy < cminy) ? cminy : dminy;
				drawrect_maxy = (dmaxy > cmaxy) ? cmaxy : dmaxy;

				dx = (INT32)(((UINT32)p_scroll_data[sdat_offs] << 16) | p_scroll_data[sdat_offs + 1]) + corr;

				if (last_dx == dx)
				{
					if (last_visible) k56_page_draw(pageIndex, dx, ay, drawrect_minx, drawrect_maxx, drawrect_miny, drawrect_maxy, b);
					continue;
				}
				last_dx = dx;

				if (colspan > 1)
				{
					sx = (UINT32)dx & (width - 1);
					tx = c << 9;

					if (!flipx)
					{
						// handle right-edge wraparoundness and cull off-screen tilemaps (against the real screen width,
						// vs net soccer's monitors are 576 wide: the page right of a 512 wide one is still on screen)
						if ((c == 0) && (sx > width - K56_PAGE_WIDTH)) sx -= width;
						if ((tx - sx > cmaxx) || (sx - K56_PAGE_WIDTH >= tx)) { last_visible = 0; continue; }

						// switch frame of reference and clip x
						if ((tx -= sx) <= 0) { clipw = K56_PAGE_WIDTH + tx; clipx = 0; }
						else { clipw = K56_PAGE_WIDTH; clipx = tx; }
					}
					else
					{
						tx += K56_PAGE_WIDTH;

						// handle left-edge wraparoundness and cull off-screen tilemaps
						if ((c == colspan - 1) && (sx < K56_PAGE_WIDTH)) sx += width;
						if ((sx + K56_PAGE_WIDTH <= tx) || (sx - K56_PAGE_WIDTH >= tx)) { last_visible = 0; continue; }

						// switch frame of reference and clip x
						if ((tx -= sx) >= 0) { clipw = K56_PAGE_WIDTH - tx; clipx = 0; }
						else { clipw = K56_PAGE_WIDTH + tx; clipx = -tx; }
					}
				}
				else { clipw = K56_PAGE_WIDTH; clipx = 0; }

				last_visible = 1;

				dminx = clipx;
				dmaxx = clipx + clipw - 1;

				drawrect_minx = (dminx < cminx) ? cminx : dminx;
				drawrect_maxx = (dmaxx > cmaxx) ? cmaxx : dmaxx;

				// soccer superstars visible area is >512 pixels, this causes problems with the logic because
				// the tilemaps are 512 pixels across.  Assume that if the limits were set as below that we
				// want the tilemap to be drawn on the right hand side (same as mame's k056832)
				if ((drawrect_minx > 0) && (drawrect_maxx == 511))
					drawrect_maxx = cmaxx;

				k56_page_draw(pageIndex, dx, ay, drawrect_minx, drawrect_maxx, drawrect_miny, drawrect_maxy, b);
			}
		}
	}

	k56.active_layer = last_active;
}

// K053246 / K055673 (sprites)
// drawmode: 0 all pens solid, 1 solid pens only, 2 all pens alpha, 3 solid pens alpha, 4 shadow pens only, 5 all pens shadow
static void k47_zdrawgfxzoom32GP(UINT32 code, UINT32 color, INT32 flipx, INT32 flipy, INT32 sx, INT32 sy,
		INT32 scalex, INT32 scaley, INT32 alpha, INT32 drawmode, INT32 zcode, UINT8 pri)
{
	const INT32 FP = 19; // 13.19 fixed point

	if (!scalex || !scaley) return;

	const INT32 granularity = 1 << nSpriteBpp;
	INT32 shdpen = granularity - 1;

	if (zcode >= 0)
	{
		if (drawmode == 5)
		{
			drawmode = 4;
			shdpen = 1;
		}
	}
	else if (drawmode >= 4) return;

	if (drawmode & 2)
	{
		if (!alpha) return;
		if (alpha == 255) drawmode &= ~2;
	}

	INT32 dst_w = ((scalex << 4) + 0x8000) >> 16;
	INT32 dst_h = ((scaley << 4) + 0x8000) >> 16;
	INT32 dst_l = sx, dst_r = sx + dst_w - 1;
	INT32 dst_t = sy, dst_b = sy + dst_h - 1;

	if (dst_l > gx_maxx || dst_r < gx_minx) return;
	if (dst_t > gx_maxy || dst_b < gx_miny) return;
	if (!dst_w || !dst_h) return;

	const INT32 src_size = 16;
	const INT32 src_stride_x = (src_size << FP) / dst_w;
	const INT32 src_stride_y = (src_size << FP) / dst_h;

	const INT32 src_offset_x = (gx_minx - dst_l > 0) ? (gx_minx - dst_l) : 0;
	const INT32 src_offset_y = (gx_miny - dst_t > 0) ? (gx_miny - dst_t) : 0;

	const INT32 src_base_x = src_offset_x * src_stride_x;
	const INT32 src_base_y = src_offset_y * src_stride_y;

	if (dst_l < gx_minx) dst_l = gx_minx;
	if (dst_r > gx_maxx) dst_r = gx_maxx;
	if (dst_t < gx_miny) dst_t = gx_miny;
	if (dst_b > gx_maxy) dst_b = gx_maxy;

	const INT32 w = dst_r - dst_l + 1;
	const INT32 h = dst_b - dst_t + 1;

	UINT8 flip_mask = 0;
	if (flipx) flip_mask |= src_size - 1;
	if (flipy) flip_mask |= (src_size - 1) << 4;

	const INT32 pitch = gx_w;
	const INT32 offset = (dst_t - gx_miny) * pitch + (dst_l - gx_minx);
	UINT32 *dst_ptr = gx_bitmap + offset;
	UINT8 *ozbuf_ptr = gx_objzbuf + offset;
	UINT8 *top_ptr = gx_topmost_on ? (gx_topmost + offset) : NULL;

	const UINT8 *src_base = DrvGfxROMExp1 + (code % nSpriteTotal) * 256;
	const UINT32 *pal_base = gx_pens + (color % (0x2000 >> nSpriteBpp)) * granularity;

	const UINT8 z8 = (UINT8)zcode;

	if (zcode < 0)
	{
		// no shadow and z-buffering
		for (INT32 y = 0; y < h; ++y)
		{
			const INT32 y_off = (src_base_y + y * src_stride_y) >> FP;
			for (INT32 x = 0; x < w; ++x)
			{
				const INT32 x_off = (src_base_x + x * src_stride_x) >> FP;
				const UINT8 pal_idx = src_base[(x_off + y_off * 16) ^ flip_mask];
				if (!pal_idx || pal_idx >= shdpen) continue;
				ozbuf_ptr[x + y * pitch] = z8;
				dst_ptr[x + y * pitch] = pal_base[pal_idx];
				if (top_ptr) top_ptr[x + y * pitch] = pri;
			}
		}
	}
	else if (drawmode < 4)
	{
		for (INT32 y = 0; y < h; ++y)
		{
			const INT32 y_off = (src_base_y + y * src_stride_y) >> FP;
			for (INT32 x = 0; x < w; ++x)
			{
				const INT32 x_off = (src_base_x + x * src_stride_x) >> FP;
				const UINT8 pal_idx = src_base[(x_off + y_off * 16) ^ flip_mask];
				if (!pal_idx || ((drawmode & 3) && pal_idx >= shdpen) || ozbuf_ptr[x + y * pitch] < z8) continue;
				ozbuf_ptr[x + y * pitch] = z8;
				if (top_ptr) top_ptr[x + y * pitch] = pri;

				if (!(drawmode & 2)) // solid sprite
				{
					dst_ptr[x + y * pitch] = pal_base[pal_idx];
				}
				else // alpha blended sprite
				{
					const UINT8 alpha_level = alpha & 0xff;
					const UINT32 src = pal_base[pal_idx];
					const UINT32 dst = dst_ptr[x + y * pitch];

					if (alpha & 0x100) // additive
						dst_ptr[x + y * pitch] = gx_add_blend(dst, gx_alpha_blend(0, src, alpha_level));
					else
						dst_ptr[x + y * pitch] = gx_alpha_blend(dst, src, alpha_level);
				}
			}
		}
	}
	else
	{
		// shadow pens only
		UINT8 *szbuf_ptr = gx_shdzbuf + offset * 2;

		for (INT32 y = 0; y < h; ++y)
		{
			const INT32 y_off = (src_base_y + y * src_stride_y) >> FP;
			for (INT32 x = 0; x < w; ++x)
			{
				const INT32 x_off = (src_base_x + x * src_stride_x) >> FP;
				const UINT8 pal_idx = src_base[(x_off + y_off * 16) ^ flip_mask];
				const INT32 szbuf_offset = x * 2 + y * pitch * 2;
				if (pal_idx < shdpen || szbuf_ptr[szbuf_offset] < z8 || szbuf_ptr[szbuf_offset + 1] <= pri) continue;
				if (top_ptr && gx_topmost_shadow && !gx_topmost_shadow[top_ptr[x + y * pitch]]) continue;
				szbuf_ptr[szbuf_offset] = z8;
				szbuf_ptr[szbuf_offset + 1] = pri;

				dst_ptr[x + y * pitch] = gx_shadow_pixel(dst_ptr[x + y * pitch]);
			}
		}
	}
}

// k053247_draw_single_sprite_gxcore + k053247_draw_yxloop_gx
static void k47_draw_single_sprite_gxcore(INT32 code, const UINT16 *spr, INT32 offs, INT32 color, INT32 alpha, INT32 drawmode, INT32 zcode, INT32 pri)
{
	static const INT32 xoffset[8] = { 0, 1, 4, 5, 16, 17, 20, 21 };
	static const INT32 yoffset[8] = { 0, 2, 8, 10, 32, 34, 40, 42 };

	INT32 xa, ya, ox, oy, flipx, flipy, mirrorx, mirrory, zoomx, zoomy, scalex, scaley, nozoom;
	INT32 temp, temp4;
	INT32 flipscreenx = k46_regs[5] & 0x01;
	INT32 flipscreeny = k46_regs[5] & 0x02;

	xa = ya = 0;
	if (code & 0x01) xa += 1;
	if (code & 0x02) ya += 1;
	if (code & 0x04) xa += 2;
	if (code & 0x08) ya += 2;
	if (code & 0x10) xa += 4;
	if (code & 0x20) ya += 4;
	code &= ~0x3f;

	temp4 = BURN_ENDIAN_SWAP_INT16(spr[offs]);

	oy = BURN_ENDIAN_SWAP_INT16(spr[offs + 2]) & 0x3ff;
	ox = BURN_ENDIAN_SWAP_INT16(spr[offs + 3]) & 0x3ff;

	scaley = zoomy = BURN_ENDIAN_SWAP_INT16(spr[offs + 4]) & 0x3ff;
	if (!zoomy) zoomy = 0x400; // wrapping (fixes weirdly stretched icon in opengolf)
	zoomy = (0x400000 + (zoomy >> 1)) / zoomy;
	if (!(temp4 & 0x4000))
	{
		scalex = zoomx = BURN_ENDIAN_SWAP_INT16(spr[offs + 5]) & 0x3ff;
		if (!zoomx) zoomx = 0x400;
		zoomx = (0x400000 + (zoomx >> 1)) / zoomx;
	}
	else { zoomx = zoomy; scalex = scaley; }

	nozoom = (scalex == 0x40 && scaley == 0x40);

	flipx = temp4 & 0x1000;
	flipy = temp4 & 0x2000;

	temp = BURN_ENDIAN_SWAP_INT16(spr[offs + 6]);
	mirrorx = temp & 0x4000;
	if (mirrorx) flipx = 0; // only applies to x mirror, proven
	mirrory = temp & 0x8000;

	if (k46_regs[5] & 8) // escape kids
	{
		zoomx = zoomx >> 1;
		ox = (ox >> 1) + 1;
		if (flipscreenx) ox += (gx_cfg->pixclk == 8) ? 512 : 384;
		nozoom = 0;
	}

	if (flipscreenx) { ox = -ox; if (!mirrorx) flipx = !flipx; }
	if (flipscreeny) { oy = -oy; if (!mirrory) flipy = !flipy; }

	INT32 wrapsize, xwraplim, ywraplim;
	if (k47_regs[0xc/2] & 0x40)
	{
		wrapsize = 512;
		xwraplim = 512 - 64;
		ywraplim = 512 - 128;
	}
	else
	{
		wrapsize  = 1024;
		xwraplim  = 1024 - 384;
		ywraplim  = 1024 - 512;
	}

	// "display window" offsets
	INT32 offx = (INT16)((k46_regs[0] << 8) | k46_regs[1]);
	INT32 offy = (INT16)((k46_regs[2] << 8) | k46_regs[3]);

	temp = wrapsize - 1;

	ox += gx_cfg->sprite_dx;
	oy -= gx_cfg->sprite_dy;

	ox = ( ox - offx) & temp;
	oy = (-oy - offy) & temp;
	if (ox >= xwraplim) ox -= wrapsize;
	if (oy >= ywraplim) oy -= wrapsize;

	temp = (temp4 >> 8) & 0x0f;
	INT32 width = 1 << (temp & 3);
	INT32 height = 1 << ((temp >> 2) & 3);

	// the coordinates given are for the *center* of the sprite
	ox -= (zoomx * width) >> 13;
	oy -= (zoomy * height) >> 13;

	for (INT32 y = 0; y < height; y++)
	{
		INT32 sy = oy + ((zoomy * y + (1 << 11)) >> 12);
		INT32 zh = (oy + ((zoomy * (y + 1) + (1 << 11)) >> 12)) - sy;

		for (INT32 x = 0; x < width; x++)
		{
			INT32 sx = ox + ((zoomx * x + (1 << 11)) >> 12);
			INT32 zw = (ox + ((zoomx * (x + 1) + (1 << 11)) >> 12)) - sx;
			INT32 tempcode = code;
			INT32 fx, fy;

			if (mirrorx)
			{
				if ((!flipx) ^ ((x << 1) < width))
				{
					tempcode += xoffset[(width - 1 - x + xa) & 7];
					fx = 1;
				}
				else
				{
					tempcode += xoffset[(x + xa) & 7];
					fx = 0;
				}
			}
			else
			{
				if (flipx) tempcode += xoffset[(width - 1 - x + xa) & 7];
				else tempcode += xoffset[(x + xa) & 7];
				fx = flipx;
			}

			if (mirrory)
			{
				if ((!flipy) ^ ((y << 1) >= height))
				{
					tempcode += yoffset[(height - 1 - y + ya) & 7];
					fy = 1;
				}
				else
				{
					tempcode += yoffset[(y + ya) & 7];
					fy = 0;
				}
			}
			else
			{
				if (flipy) tempcode += yoffset[(height - 1 - y + ya) & 7];
				else tempcode += yoffset[(y + ya) & 7];
				fy = flipy;
			}

			if (nozoom) { zw = zh = 0x10; }

			k47_zdrawgfxzoom32GP(tempcode, color, fx, fy, sx, sy, zw << 12, zh << 12, alpha, drawmode, zcode, pri);
		}
	}
}

static void gx_precache_registers()
{
	// (see sprite color coding scheme on p.46 & 47)
	static const INT32 coregmasks[5] = { 0xf, 0xe, 0xc, 0x8, 0x0 };
	static const INT32 coregshifts[5] = { 4, 5, 6, 7, 8 };

	INT32 i = k47_regs[0x8/2];
	vrcbk[0] = (i & 0x000f) << 14;
	vrcbk[1] = (i & 0x0f00) << 6;
	i = k47_regs[0xa/2];
	vrcbk[2] = (i & 0x000f) << 14;
	vrcbk[3] = (i & 0x0f00) << 6;

	k053247_opset = k47_regs[0xc/2];
	i = k053247_opset & 7; if (i > 4) i = 4;
	coreg = (k47_regs[0xc/2] >> 8) & 0xf;
	coreg = (coreg & coregmasks[i]) << 12;
	coregshift = coregshifts[i];

	obj_opri     = k55_regs[K55_PRIINP_8];
	obj_oinprion = k55_regs[K55_OINPRI_ON];
	t_vcblk[0]   = k55_regs[K55_PALBASE_A];
	t_vcblk[1]   = k55_regs[K55_PALBASE_B];
	t_vcblk[2]   = k55_regs[K55_PALBASE_C];
	t_vcblk[3]   = k55_regs[K55_PALBASE_D];
	t_vcblk[4]   = k55_regs[K55_PALBASE_SUB1];
	t_vcblk[5]   = k55_regs[K55_PALBASE_SUB2];
	obj_ocblk    = k55_regs[K55_PALBASE_OBJ];
	t_vinmix     = k55_regs[K55_BLEND_ENABLES];
	t_vmixon     = k55_regs[K55_VINMIX_ON];
	t_osinmix    = k55_regs[K55_OSBLEND_ENABLES];
	t_osmixon    = k55_regs[K55_OSBLEND_ON];

	gx_brightness[0] = k338_regs[K338_REG_BRI3] & 0xff;
	gx_brightness[1] = k338_regs[K338_REG_BRI3 + 1] >> 8;
	gx_brightness[2] = k338_regs[K338_REG_BRI3 + 1] & 0xff;
}

// type2_sprite_callback / dragoonj_sprite_callback
static void gx_sprite_callback(INT32 *code, INT32 *color, INT32 *priority)
{
	INT32 num = *code;
	INT32 c18 = *color;
	// dragoon might: attribute bits 9:8 aren't a mix code (would make the attract logo, clock and effects translucent)
	INT32 effect = (gx_cfg->flags & GXF_DRAGOON) ? 0 : (((c18 >> 8) & 3) << GX_MIXSHIFT);

	*code = vrcbk[num >> 14] | (num & 0x3fff);

	// K053247GX_combine_c18
	INT32 attrib = c18;
	c18 = ((attrib & 0xff) << coregshift) | coreg;
	if (gx_wrport2 & 4) c18 &= 0x3fff;
	else if (!(gx_wrport2 & 8)) c18 = (c18 & 0x3fff) | ((attrib << 6) & 0xc000);

	// K055555GX_decode_objcolor
	INT32 opon = (obj_oinprion << 8) | 0xff;
	INT32 ocb  = (obj_ocblk & 7) << 10;
	*color = ((ocb & ~opon) | (c18 & opon)) >> coregshift;
	*color |= effect;

	// K055555GX_decode_inpri
	*priority = ((c18 >> 8) & ~obj_oinprion) | (obj_opri & obj_oinprion);
}

static void gx_wipezbuf(INT32 noshadow)
{
	memset (gx_objzbuf, 0xff, gx_w * gx_h);
	if (!noshadow) memset (gx_shdzbuf, 0xff, gx_w * gx_h * 2);
}

static void gx_set_brightness(INT32 layer)
{
	UINT8 bri_mode = (k55_regs[K55_VBRI] >> (layer * 2)) & 0x03;
	gx_set_current_brightness(bri_mode ? gx_brightness[bri_mode - 1] : 0xff);
}

static void gx_draw_basic_tilemaps(INT32 layer, UINT8 pri, INT32 part)
{
	UINT8 disp = k55_regs[K55_INPUT_ENABLES];

	if (!((disp >> layer) & 1)) return;
	if (!(nBurnLayer & (1 << layer))) return;

	gx_set_brightness(layer);

	K56Blit b;
	b.part = part;
	b.top_on = gx_topmost_on;
	// what the layer records as the topmost screen for the deferred shadows:
	// its priority code, or 0xff like the back color when SHD ON keeps shadows off it
	b.top_pri = ((k55_regs[K55_SHD_ON] >> layer) & 1) ? pri : 0xff;

	// a tile's category is its mix code; V INMIX ON selects, per bit, whether the mix code
	// comes from the tile or from V INMIX
	INT32 layer2 = layer << 1;
	INT32 von = (t_vmixon >> layer2) & 3;
	INT32 internal = (t_vinmix >> layer2) & von;

	for (INT32 cat = 0; cat < 4; cat++)
	{
		INT32 level = k338_set_alpha_level((von == 3) ? internal : ((cat & ~von) | internal));
		INT32 alpha = level & 0xff;

		b.alpha[cat] = alpha;

		if (!(level & 0x100)) {
			b.mode[cat] = (alpha == 0) ? 0 : (alpha == 255) ? 1 : 2;
		} else {
			b.mode[cat] = 3; // additive
		}
	}

	k56_tilemap_draw(layer, &b);
}

// type 1: one terrain priority (gx_mixer adds an entry per priority in use)
static void type1_terrain_draw(INT32 priority);

// SHD PRI SEL (p.66 7.2.8) enables each shadow code by comparing its priority with the priority
// code of the topmost screen at the pixel: 1 = if greater, 2 = if equal, 3 = if less.
// 1 and 2 depend on the topmost screen, so those shadows are drawn last.
static void gx_draw_deferred_shadows(const UINT16 *spr, INT32 count, UINT8 shdprisel)
{
	UINT8 enable[256];

	for (INT32 n = 0; n < count; n++)
	{
		const GxObj *obj = &gx_deferred[n];
		UINT8 spri = obj->order >> 24;
		UINT8 shadow = obj->order & 3;
		UINT8 condition = (shdprisel >> (shadow * 2)) & 3;

		for (INT32 p = 0; p < 256; p++)
			enable[p] = (condition == 2) ? (spri == p) : (spri > p);
		enable[0xff] = 0; // the back color, or a layer SHD ON keeps shadows off

		gx_topmost_shadow = enable;
		gx_shadow_mode = shadow;
		k47_draw_single_sprite_gxcore(obj->code, spr, obj->offs, obj->color & GX_COLORMASK, 255, (obj->order >> 4) & 0xf, (obj->order >> 16) & 0xff, spri);
	}

	gx_topmost_shadow = NULL;
}

static int gx_obj_compare(const void *a, const void *b)
{
	const GxObj *x = (const GxObj*)a;
	const GxObj *y = (const GxObj*)b;
	if (x->order != y->order) return (x->order > y->order) ? -1 : 1;
	return (x->idx > y->idx) ? -1 : (x->idx < y->idx) ? 1 : 0;
}

// type 3/4: K053936 (PSAC2) roz layer
#define ROZ_CTRL(n)		DrvRozCtrl[(n) ^ 1]
#define ROZ_LINE(n)		DrvRozLine[((n) ^ 1) & 0x7ff]

static inline UINT16 type4_psac_pixel(INT32 x, INT32 y) // 2048x2048 tilemap
{
	INT32 tile_index = ((x >> 4) & 0x7f) * 128 + ((y >> 4) & 0x7f);
	UINT16 d = BURN_ENDIAN_SWAP_INT16(((UINT16*)((gx_cfg->flags & GXF_PSACHOLD) ? DrvPsacShow : DrvPsacRAM))[tile_index]);
	INT32 code = (d & 0x1fff) % (nPsacRomLen[0] / 0x100);
	INT32 px = x & 15, py = y & 15;
	if (d & 0x4000) px ^= 15;
	if (d & 0x8000) py ^= 15;
	return 0x1800 + (((d >> 13) & 1) << 8) + DrvGfxROM2[(code << 8) + (px << 4) + py];
}

static inline UINT16 type3_psac_pixel(INT32 x, INT32 y) // 4096x4096 tilemap (ROM)
{
	// bank 1 (attract / team select screens) only has map data in its first 0x10000 bytes (x < 2048), the
	// rest of it is garbage - mirror it, out of range coordinates then land on blank map like the pcb (the
	// tilted logo on soccerss' team select screen showed garbage above it)
	INT32 xmask = type3_psac2_bank ? 0x7f : 0xff;
	INT32 tile_index = ((x >> 4) & xmask) * 256 + ((y >> 4) & 0xff);
	UINT8 *tmap = DrvGfxROM3 + (type3_psac2_bank ? 0x20000 : 0);
	INT32 b1 = tmap[tile_index * 2 + 1];
	INT32 code = (tmap[tile_index * 2] | ((b1 & 0x0f) << 8)) % (nPsacRomLen[0] / 0x100);
	INT32 px = x & 15, py = y & 15;
	if (b1 & 0x10) px ^= 15;
	if (b1 & 0x20) py ^= 15;
	return 0x1000 + (((b1 >> 6) & 3) << 8) + DrvGfxROM2[(code << 8) + (px << 4) + py];
}

static void type4_copyroz(INT32 minx, INT32 maxx, INT32 miny, INT32 maxy, UINT32 startx, UINT32 starty,
		INT32 incxx, INT32 incxy, INT32 incyx, INT32 incyy, INT32 blend, INT32 alpha, INT32 pixeldouble)
{
	INT32 wrap = (gx_cfg->flags & GXF_ROZNOWRAP) ? 0 : 1;
	INT32 mask = wrap ? 0x7ff : 0x1fff;

	startx += minx * incxx + miny * incyx;
	starty += minx * incxy + miny * incyy;

	for (INT32 y = miny; y <= maxy; y++, startx += incyx, starty += incyy)
	{
		INT32 cx = startx, cy = starty;
		UINT32 *dst = gx_bitmap + (y - gx_miny) * gx_w - gx_minx;

		for (INT32 x = minx; x <= maxx; x += (pixeldouble ? 2 : 1), cx += incxx, cy += incxy)
		{
			INT32 srcx = (cx >> 16) & mask;
			INT32 srcy = (cy >> 16) & mask;
			if (srcy * 2048 + srcx >= 2048 * 2048) continue;

			UINT16 pixel = type4_psac_pixel(srcx, srcy);
			if (!(pixel & 0xff)) continue;

			UINT32 c = gx_pens[pixel & 0x1fff];
			dst[x] = blend ? gx_alpha_blend(dst[x], c, alpha) : c;
			if (pixeldouble && x < maxx) dst[x + 1] = blend ? gx_alpha_blend(dst[x + 1], c, alpha) : c;
		}
	}
}

static void type4_roz_draw()
{
	INT32 blend = 0, alpha = 255;

	// k053936 reg 7 bit 5: layer enable (vs net soccer turns it off for the staff roll, drawing it anyway
	// showed the previous scene's settings stretched into vertical bands)
	if (~ROZ_CTRL(0x07) & 0x0020) return;

	// mixerflags are 0 (GXMIX_BLEND_AUTO), and type 4 draws it whatever SUB1 enable says
	if (t_osinmix != 0xff && ((t_osinmix >> 2) & 3))
	{
		alpha = k338_set_alpha_level((t_osinmix >> 2) & 3) & 0xff;
		if (alpha <= 0) return;
		if (alpha < 255) blend = 1;
	}

	INT32 pixeldouble = (gx_w > 512) ? 1 : 0; // vs net soccer
	INT32 offx = gx_cfg->roz_dx, offy = gx_cfg->roz_dy;

	if (ROZ_CTRL(0x07) & 0x0040) // "super" mode
	{
		for (INT32 y = gx_miny; y <= gx_maxy; y++)
		{
			INT32 line = ((y - offy) & 0x1ff) << 2;
			UINT32 startx = (INT16)(ROZ_LINE(line + 0) + ROZ_CTRL(0x00)) << 8;
			UINT32 starty = (INT16)(ROZ_LINE(line + 1) + ROZ_CTRL(0x01)) << 8;
			INT32 incxx = (INT16)ROZ_LINE(line + 2);
			INT32 incxy = (INT16)ROZ_LINE(line + 3);

			if (ROZ_CTRL(0x06) & 0x8000) incxx <<= 8;
			if (ROZ_CTRL(0x06) & 0x0080) incxy <<= 8;

			startx -= offx * incxx;
			starty -= offx * incxy;

			type4_copyroz(gx_minx, gx_maxx, y, y, startx << 5, starty << 5, incxx << 5, incxy << 5, 0, 0, blend, alpha, pixeldouble);
		}
	}
	else // "simple" mode
	{
		UINT32 startx = (INT16)ROZ_CTRL(0x00) << 8;
		UINT32 starty = (INT16)ROZ_CTRL(0x01) << 8;
		INT32 incyx = (INT16)ROZ_CTRL(0x02);
		INT32 incyy = (INT16)ROZ_CTRL(0x03);
		INT32 incxx = (INT16)ROZ_CTRL(0x04);
		INT32 incxy = (INT16)ROZ_CTRL(0x05);

		if (ROZ_CTRL(0x06) & 0x4000) { incyx <<= 8; incyy <<= 8; }
		if (ROZ_CTRL(0x06) & 0x0040) { incxx <<= 8; incxy <<= 8; }

		startx -= offy * incyx;
		starty -= offy * incyy;
		startx -= offx * incxx;
		starty -= offx * incxy;

		type4_copyroz(gx_minx, gx_maxx, gx_miny, gx_maxy, startx << 5, starty << 5, incxx << 5, incxy << 5, incyx << 5, incyy << 5, blend, alpha, pixeldouble);
	}
}

static void type3_roz_draw()
{
	if (!(k55_regs[K55_INPUT_ENABLES] & K55_INP_SUB2)) return;
	if (~ROZ_CTRL(0x07) & 0x0020) return; // k053936 layer enable

	if (t_osinmix != 0xff && ((t_osinmix >> 4) & 3))
	{
		if ((k338_set_alpha_level((t_osinmix >> 4) & 3) & 0xff) <= 0) return;
	}

	INT32 offx = gx_cfg->roz_dx, offy = gx_cfg->roz_dy;
	INT32 super = ROZ_CTRL(0x07) & 0x0040;
	INT32 incxx = 0, incxy = 0, incyx = 0, incyy = 0;
	UINT32 startx = 0, starty = 0;

	if (!super)
	{
		startx = 256 * (INT16)ROZ_CTRL(0x00);
		starty = 256 * (INT16)ROZ_CTRL(0x01);
		incyx = (INT16)ROZ_CTRL(0x02);
		incyy = (INT16)ROZ_CTRL(0x03);
		incxx = (INT16)ROZ_CTRL(0x04);
		incxy = (INT16)ROZ_CTRL(0x05);

		if (ROZ_CTRL(0x06) & 0x4000) { incyx *= 256; incyy *= 256; }
		if (ROZ_CTRL(0x06) & 0x0040) { incxx *= 256; incxy *= 256; }

		startx -= offy * incyx;
		starty -= offy * incyy;
		startx -= offx * incxx;
		starty -= offx * incxy;
	}

	for (INT32 y = gx_miny; y <= gx_maxy; y++)
	{
		if (super)
		{
			INT32 line = ((y - offy) & 0x1ff) << 2;
			startx = 256 * (INT16)(ROZ_LINE(line + 0) + ROZ_CTRL(0x00));
			starty = 256 * (INT16)(ROZ_LINE(line + 1) + ROZ_CTRL(0x01));
			incxx = (INT16)ROZ_LINE(line + 2);
			incxy = (INT16)ROZ_LINE(line + 3);
			incyx = incyy = 0;

			if (ROZ_CTRL(0x06) & 0x8000) incxx *= 256;
			if (ROZ_CTRL(0x06) & 0x0080) incxy *= 256;

			startx -= offx * incxx;
			starty -= offx * incxy;
		}

		UINT32 *dst = gx_bitmap + (y - gx_miny) * gx_w - gx_minx;

		// workaround: bank 1 (title, team select and result screens) holds separate pictures in 256x512 blocks
		// of the map, the pcb shows nothing around them when they zoom / rotate in (WINNERS, LOSERS, DRAW
		// showed the pictures next to them).  no hardware reason found, so: each line only draws from the
		// block under its middle, the left monitor only uses the first 256 pixels (the right monitor's
		// pictures are next to it).
		INT32 cellx = -1, celly = -1;
		if (type3_psac2_bank)
		{
			INT32 crx = ((gx_minx + gx_maxx) / 2) >> 1;
			cellx = gx_cur_frame ? 0 : ((((startx << 5) + crx * (incxx << 5) + y * (incyx << 5)) >> 16) >> 8 & 7);
			celly = (((starty << 5) + crx * (incxy << 5) + y * (incyy << 5)) >> 16) >> 9 & 7;
		}

		for (INT32 x = gx_minx; x <= gx_maxx; x++)
		{
			// roz with wraparound, at roz bitmap pixel (x / 2, y)
			INT32 rx = x >> 1;
			INT32 cx = (startx << 5) + rx * (incxx << 5) + y * (incyx << 5);
			INT32 cy = (starty << 5) + rx * (incxy << 5) + y * (incyy << 5);

			if (cellx >= 0 && ((((cx >> 16) >> 8) & 7) != cellx || (((cy >> 16) >> 9) & 7) != celly)) continue;

			UINT16 pixel = type3_psac_pixel((cx >> 16) & 0xfff, (cy >> 16) & 0xfff);
			if (pixel & 0xff) dst[x] = gx_pens[pixel & 0x1fff];
		}
	}
}

static void gx_mixer()
{
	if (gx_wrport1_0 & 0x20)
		k338_fill_backcolor(k55_regs[K55_PALBASE_BG] << 9, k55_regs[K55_CONTROL]);
	else
		k338_fill_solid_bg();

	UINT8 disp = k55_regs[K55_INPUT_ENABLES];
	if (!disp) return;

	UINT16 cltc_shdpri = k338_regs[K338_REG_CONTROL];
	if (nGxType != 4 && !(cltc_shdpri & K338_CTL_KILL)) return;

	gx_wipezbuf(0);

	gx_precache_registers();

	UINT8 layerid[6] = { 0, 1, 2, 3, 4, 5 };
	UINT8 layerpri[6];
	layerpri[0] = k55_regs[K55_PRIINP_0];
	layerpri[1] = k55_regs[K55_PRIINP_3];
	layerpri[3] = k55_regs[K55_PRIINP_7];
	layerpri[4] = k55_regs[K55_PRIINP_9];
	layerpri[5] = k55_regs[K55_PRIINP_10];

	INT32 primode = gx_cfg->primode;
	INT32 shdprisel;

	if (primode == -1)
	{
		// Lethal Enforcer hack (requires pixel color comparison)
		layerpri[2] = k55_regs[K55_PRIINP_3] + 0x20;
		shdprisel = 0x3f;
	}
	else
	{
		layerpri[2] = k55_regs[K55_PRIINP_6];
		shdprisel = k55_regs[K55_SHD_PRI_SEL];
	}

	// COLPRI (see p.62): layer A pens above COLPRI take PRI 1 when COLCHG ON bit 0 is set
	INT32 pen_split[4] = { -1, -1, -1, -1 };
	UINT8 pen_mask[4] = { 0xff, 0xff, 0xff, 0xff };
	UINT8 split_pri = 0;
	if (primode != -1 && (k55_regs[K55_COLCHG_ON] & 1))
	{
		INT32 sel = k55_regs[K55_COLSEL_0] & 7; if (sel > 4) sel = 4;
		INT32 depth = 4 + sel;
		pen_mask[0] = (1 << depth) - 1;
		pen_split[0] = k55_regs[K55_PRIINP_2];
		split_pri = k55_regs[K55_PRIINP_1];
	}
	INT32 split_layers = k56_set_pen_split(pen_split, pen_mask);

	INT32 shadowon[3] = { 0, 0, 0 };
	UINT8 shdpri[3];
	shdpri[0] = k55_regs[K55_SHAD1_PRI];
	shdpri[1] = k55_regs[K55_SHAD2_PRI];
	shdpri[2] = k55_regs[K55_SHAD3_PRI];

	INT32 spri_min = 0;
	INT32 k = 0;

	{
		// update shadows status now so it's valid for drawing the current frame
		k338_update_all_shadows();

		// only enable shadows beyond a +/-7 RGB threshold
		for (INT32 j = 0, i = 0; i < 3; j += 3, i++)
		{
			k = k338_shd_rgb[j    ]; if (k < -7 || k > 7) { shadowon[i] = 1; continue; }
			k = k338_shd_rgb[j + 1]; if (k < -7 || k > 7) { shadowon[i] = 1; continue; }
			k = k338_shd_rgb[j + 2]; if (k < -7 || k > 7) { shadowon[i] = 1; }
		}

		// SHDON specifies layers on which shadows can be projected (see p.65 7.2.8)
		INT32 temp = k55_regs[K55_SHD_ON];
		for (INT32 i = 0; i < 4; i++) if (!((temp >> i) & 1) && spri_min < layerpri[i]) spri_min = layerpri[i]; // HACK
	}

	// pre-sort layers
	for (INT32 j = 0; j < 5; j++)
	{
		for (INT32 i = j + 1; i < 6; i++)
		{
			if (layerpri[j] <= layerpri[i])
			{
				UINT8 t = layerpri[j]; layerpri[j] = layerpri[i]; layerpri[i] = t;
				t = layerid[j]; layerid[j] = layerid[i]; layerid[i] = t;
			}
		}
	}

	// build object database
	INT32 nobj = 0, ndef = 0;

#define GX_ADD(list, cnt, o, of, cd, cl) { list[cnt].order = (o); list[cnt].offs = (of); list[cnt].code = (cd); list[cnt].color = (cl); list[cnt].idx = cnt; cnt++; }

	for (INT32 i = 5; i >= 0; i--)
	{
		INT32 offs;
		UINT8 code = layerid[i];

		switch (code)
		{
			case 4: offs = (nGxType == 4) ? -2 : -128; break;	// type 4: K053936 roz
			case 5: offs = (nGxType == 1 || nGxType == 3) ? -3 : -128; break; // type 1: psac4 terrain, type 3: K053936 roz
			default: offs = -1; break;
		}

		if (offs == -128) continue;

		if (code == 5 && nGxType == 1)
		{
			// PSAC4 supplies a different priority for each terrain sample. OBJ wins a priority tie against SUB2.
			UINT8 mask = k55_regs[K55_S2INPRI_ON];
			for (INT32 p = 0; p < 256; p++)
			{
				if (t1_priority_used[p])
				{
					UINT8 pri = (p & ~mask) | (layerpri[i] & mask);
					GX_ADD(gx_objpool, nobj, ((UINT32)pri << 24) | 0x00ffffff, -6, p, 0);
				}
			}
			continue;
		}

		UINT32 order = (UINT32)layerpri[i] << 24;
		if (offs == -1 && code == 0 && (split_layers & 1))
		{
			GX_ADD(gx_objpool, nobj, order, offs, code, 1);
			GX_ADD(gx_objpool, nobj, (UINT32)split_pri << 24, offs, code, 0);
			continue;
		}

		GX_ADD(gx_objpool, nobj, order, offs, code, 0);
	}

	// the sets with the ESC double-buffer the sprite list
	const UINT16 *spr = (const UINT16*)((gx_cfg->flags & GXF_SPRDELAY) ? DrvSprShow : ((gx_cfg->flags & GXF_OBJDMA) ? DrvSprDma : DrvSprRAM));
	INT32 start_addr = (type3_spriteram_bank || (spritebank_enable && (gx_wrport1_0 & 0x40))) ? 0x800 : 0;

	for (INT32 x = 0; x < 256; ++x)
	{
		INT32 offs = start_addr + x * 8;
		INT32 pri = 0;

		if (!(BURN_ENDIAN_SWAP_INT16(spr[offs]) & 0x8000)) continue;

		UINT8 zcode = BURN_ENDIAN_SWAP_INT16(spr[offs]) & 0xff;

		// invert z-order when opset_pri is set (see p.51 OPSET PRI)
		if (k053247_opset & 0x10) zcode = 0xff - zcode;

		INT32 code  = BURN_ENDIAN_SWAP_INT16(spr[offs + 1]);
		INT32 color = k = BURN_ENDIAN_SWAP_INT16(spr[offs + 6]);

		gx_sprite_callback(&code, &color, &pri);

		UINT8 shadow_draw_mode = 0;	// shadow pens draw mode (4-5)
		INT32 add_shadow = 0;		// add shadow object
		UINT8 solid_draw_mode = 0;	// solid pens draw mode (0-3)
		INT32 add_solid = 0;		// add solid object
		UINT8 spri = 0;				// shadow priority
		UINT8 shadow = 0;			// shadow code

		shadow = (k >> 10) & 3;
		if (shadow) // object has shadow?
		{
			if (shadow != 1 || (k46_regs[5] & 0x20))
			{
				shadow--;
				add_solid = 1;
				solid_draw_mode = 1; // draw partial solid
				if (shadowon[shadow])
				{
					add_shadow = 1;
					shadow_draw_mode = 4; // draw partial shadow
				}
			}
			else
			{
				// drop the entire sprite to shadow if its shadow code is 1 and SD0EN is off (see p.48)
				shadow = 0;
				if (!shadowon[0]) continue;
				add_shadow = 1;
				shadow_draw_mode = 5; // draw full shadow
			}
		}
		else
		{
			add_solid = 1;
			solid_draw_mode = 0; // draw full solid
		}

		if (add_solid)
		{
			// tag sprite for alpha blending
			if ((color >> GX_MIXSHIFT) & 3) solid_draw_mode |= 2;
		}

		if (add_shadow)
		{
			// determine shadow priority (see p.51 OPSET SDSEL)
			spri = (k053247_opset & 0x20) ? pri : shdpri[shadow];
		}

		switch (primode & 0xf)
		{
			// Dadandarn zcode suppression
			case 1:
				zcode = 0;
				break;

			// Daisukiss bad shadow filter
			case 4:
				if ((k & 0x3000) || k == 0x0800) continue;
				// fall through

			// Tokkae shadow masking (INACCURATE)
			case 5:
				if (spri < spri_min) spri = spri_min;
				break;
		}

		/*
		    default sort order:
		    fedcba98 76543210 fedcba98 76543210
		    xxxxxxxx -------- -------- -------- (priority)
		    -------- xxxxxxxx -------- -------- (zcode)
		    -------- -------- xxxxxxxx -------- (offset)
		    -------- -------- -------- xxxx---- (shadow mode)
		    -------- -------- -------- ------xx (shadow code)
		*/
		if (add_solid)
		{
			UINT32 order = ((UINT32)pri << 24) | (zcode << 16) | (offs << (8 - 3)) | (solid_draw_mode << 4);
			GX_ADD(gx_objpool, nobj, order, offs, code, color);
		}

		if (add_shadow)
		{
			UINT32 order = ((UINT32)spri << 24) | (zcode << 16) | (offs << (8 - 3)) | (shadow_draw_mode << 4) | shadow;
			UINT8 condition = (shdprisel >> (shadow * 2)) & 3;
			if (condition == 1 || condition == 2)
			{
				GX_ADD(gx_deferred, ndef, order, offs, code, color);
			}
			else
			{
				GX_ADD(gx_objpool, nobj, order, offs, code, color);
			}
		}
	}

#undef GX_ADD

	qsort(gx_objpool, nobj, sizeof(GxObj), gx_obj_compare);

	gx_topmost_on = (ndef > 0);
	gx_topmost_shadow = NULL;
	if (gx_topmost_on)
	{
		// everything drawn from here on records its priority code; the back color is lowest
		memset (gx_topmost, 0xff, gx_w * gx_h);
	}

	// traverse draw list (konamigx_mixer_draw)
	for (INT32 count = 0; count < nobj; count++)
	{
		UINT32 order = gx_objpool[count].order;
		INT32 offs = gx_objpool[count].offs;
		INT32 code = gx_objpool[count].code;
		INT32 color = gx_objpool[count].color;

		if (offs >= 0) // sprites
		{
			if (!(disp & K55_INP_OBJ)) continue;
			if (!(nSpriteEnable & 1)) continue;

			INT32 drawmode = (order >> 4) & 0xf;
			INT32 alpha = 255;

			if (drawmode & 2)
			{
				alpha = (color >> GX_MIXSHIFT) & 3;
				if (alpha) alpha = k338_set_alpha_level(alpha);
				if (alpha <= 0) continue;
			}
			color &= GX_COLORMASK;

			if (drawmode >= 4) gx_shadow_mode = order & 0x03;

			INT32 zcode = (order >> 16) & 0xff;
			INT32 pri = (order >> 24) & 0xff;

			k47_draw_single_sprite_gxcore(code, spr, offs, color, alpha, drawmode, zcode, pri);
		}
		else
		{
			switch (offs)
			{
				case -6:
					if (disp & K55_INP_SUB2) type1_terrain_draw(code);
				break;

				case -2:
					if (nBurnLayer & 0x10) type4_roz_draw();
				break;

				case -3:
					if (nBurnLayer & 0x20) type3_roz_draw();
				break;

				case -1:
					gx_draw_basic_tilemaps(code, order >> 24, color);
				break;
			}
		}
	}

	if (gx_topmost_on)
	{
		qsort(gx_deferred, ndef, sizeof(GxObj), gx_obj_compare);

		if (nSpriteEnable & 1) gx_draw_deferred_shadows(spr, ndef, shdprisel);

		gx_topmost_on = 0;
	}
}

static void gx_video_init()
{
	gx_dual = (nGxType >= 3) ? 1 : 0;
	gx_w = nScreenWidth;
	gx_h = nScreenHeight;
	gx_full_w = nScreenWidth * (gx_dual ? 2 : 1);
	gx_one_screen = 1;

	gx_minx = gx_cfg->ccu_x;
	gx_miny = gx_cfg->ccu_y;
	gx_maxx = gx_minx + gx_w - 1;
	gx_maxy = gx_miny + gx_h - 1;
	gx_xextent = gx_minx + gx_maxx + 1;
	gx_yextent = gx_miny + gx_maxy + 1;

	gx_screens[0] = (UINT32*)BurnMalloc(gx_w * gx_h * sizeof(UINT32));
	gx_screens[1] = gx_dual ? (UINT32*)BurnMalloc(gx_w * gx_h * sizeof(UINT32)) : NULL;
	if (gx_dual) memset (gx_screens[1], 0, gx_w * gx_h * sizeof(UINT32));
	memset (gx_screens[0], 0, gx_w * gx_h * sizeof(UINT32));
	gx_bitmap = gx_screens[0];
	gx_dual_out = gx_dual ? (UINT32*)BurnMalloc(gx_full_w * gx_h * sizeof(UINT32)) : NULL;
	gx_pens     = (UINT32*)BurnMalloc(0x2000 * sizeof(UINT32));
	gx_objzbuf  = (UINT8*)BurnMalloc(gx_w * gx_h);
	gx_shdzbuf  = (UINT8*)BurnMalloc(gx_w * gx_h * 2);
	gx_topmost  = (UINT8*)BurnMalloc(gx_w * gx_h);
	for (INT32 i = 0; i < 4; i++) {
		gx_shadow_tab[i] = (UINT32*)BurnMalloc(32768 * sizeof(UINT32));
		gx_shadow_param[i][0] = 0x7fffffff; // force a rebuild
	}
	gx_set_shadow_dRGB32(3, -80, -80, -80, 0);

	k56_tc_stamp = (UINT32*)BurnMalloc(K56_PAGE_COUNT * 2048 * sizeof(UINT32));
	k56_tc_info  = (UINT32*)BurnMalloc(K56_PAGE_COUNT * 2048 * sizeof(UINT32));
	k56_tc_code  = (INT32*)BurnMalloc(K56_PAGE_COUNT * 2048 * sizeof(INT32));
	memset (k56_tc_stamp, 0, K56_PAGE_COUNT * 2048 * sizeof(UINT32));
	k56_stamp = 0;

	// documented relative layer offsets (-2, 0, 2, 3), plus the per board adjustment
	static const INT32 offs[4] = { -2, 0, 2, 3 };
	for (INT32 i = 0; i < 4; i++) {
		k56_layer_offs[i][0] = gx_cfg->layer_offs ? gx_cfg->layer_offs[i] : (offs[i] + gx_cfg->layer_dx);
		k56_layer_offs[i][1] = gx_cfg->layer_dy;
	}
	k56_djmain_hack = (gx_cfg->flags & GXF_NOLAYERASSOC) ? 2 : 0;
}

static void gx_video_exit()
{
	BurnFree(gx_screens[0]);
	BurnFree(gx_screens[1]);
	BurnFree(gx_dual_out);
	gx_bitmap = NULL;
	BurnFree(gx_pens);
	BurnFree(gx_objzbuf);
	BurnFree(gx_shdzbuf);
	BurnFree(gx_topmost);
	for (INT32 i = 0; i < 4; i++) BurnFree(gx_shadow_tab[i]);
	BurnFree(k56_tc_stamp);
	BurnFree(k56_tc_info);
	BurnFree(k56_tc_code);
}

static void gx_video_reset()
{
	memset (&k56, 0, sizeof(k56));
	for (INT32 i = 0; i < 4; i++) k56.layer_tile_mode[i] = 1;
	for (INT32 i = 0; i < K56_PAGE_COUNT; i++) {
		k56.page_tile_mode[i] = 1;
		k56_pen_split[i] = -1;
	}
	k56.default_layer_association = 1;
	k56_update_page_layout();
	k56_change_rambank();
	k56_change_rombank();

	memset (k46_regs, 0, sizeof(k46_regs));
	memset (k47_regs, 0, sizeof(k47_regs));
	memset (k55_regs, 0, sizeof(k55_regs));
	memset (k338_regs, 0, sizeof(k338_regs));
	memset (k338_shd_rgb, 0, sizeof(k338_shd_rgb));

	gx_current_brightness = 0xff;
	gx_cur_frame = 0;
	type3_psac2_bank = 0;
	type3_spriteram_bank = 0;
	gx_topmost_on = 0;
	gx_topmost_shadow = NULL;
	gx_shadow_mode = 0;
}

static void gx_video_scan()
{
	ScanVar(&k56, sizeof(k56), "K056832");
	ScanVar(k46_regs, sizeof(k46_regs), "K053246 Regs");
	ScanVar(k47_regs, sizeof(k47_regs), "K055673 Regs");
	ScanVar(k55_regs, sizeof(k55_regs), "K055555 Regs");
	ScanVar(k338_regs, sizeof(k338_regs), "K054338 Regs");
	SCAN_VAR(gx_current_brightness);
	SCAN_VAR(gx_cur_frame);
	SCAN_VAR(type3_psac2_bank);
	SCAN_VAR(type3_spriteram_bank);

	if (gx_dual) {
		// the board draws one monitor per frame - after a state load (or rewind) the redraw only
		// updates the monitor drawn last, so keep the other monitor's picture in the state
		// NOTE: dinkFIXME
		ScanVar(gx_screens[0], gx_w * gx_h * sizeof(UINT32), "Monitor");
		ScanVar(gx_screens[1], gx_w * gx_h * sizeof(UINT32), "Other Monitor");
	}
}

static void control_write(UINT8 data) // d58001 (bits 16-23)
{
	// 7 reset gfx, 6 sound cpu run, 5 vram/rom (chard), 4 objcha,
	// 3,2 sprite priority select, 1,0 dotclock
	if (data & 0x40)
	{
		if (!sound_running) {
			SekReset(1);
		}
		sound_running = 1;
	}
	else
	{
		sound_ctrl = 0;
		sound_running = 0;
		dasp_reset_line(1);
		SekSetIRQLine(1, 1, CPU_IRQSTATUS_NONE);
		SekSetIRQLine(1, 2, CPU_IRQSTATUS_NONE);
	}

	gx_wrport2 = data;
}

static void tilebank_write(INT32 offset, UINT8 data)
{
	tilebanks[offset & 7] = data;
}

// k056832 tile rom readback (d00000-d01fff)
static UINT8 tile_rom_read_b(INT32 offset, INT32 blksize, INT32 blksize2, INT32 zerosec)
{
	if (k56.rom_half && zerosec) return 0;

	offset += k56.cur_gfx_banks * 0x2000;

	// the gx tile bank registers (d44000) supply tile code bits 13-15 for every rom access, readback
	// included - a tile is 32 bytes of readback space in 5, 6 and 8bpp modes.  the mask rom check
	// in service mode reads the upper roms (salmndr2 15h, 2nd half of 13c) with banks 8-15 selected.
	{
		INT32 code = offset >> 5;
		code = (tilebanks[(code >> 13) & 7] << 13) | (code & 0x1fff);
		offset = (code << 5) | (offset & 0x1f);
	}

	INT32 base = (offset / blksize) * blksize2;
	base += (offset % blksize) * 2;

	UINT8 ret;
	if (k56.rom_half) {
		ret = DrvGfxROM0[(base + 1) % nTileRomLen];
	} else {
		ret = DrvGfxROM0[base % nTileRomLen];
		k56.rom_half = 1;
	}

	return ret;
}

static UINT8 tile_rom_readback(UINT32 address)
{
	INT32 offset = (address & 0x1fff) >> 2;
	INT32 lane = address & 3;

	return tile_rom_read_b(offset * 4 + lane, 4, nTileReadbackBpp, (nTileReadbackBpp == 5 && lane == 3) ? 1 : 0);
}

// k055673 sprite rom readback (d4a000-d4a00f)
static UINT16 sprite_rom_readback(INT32 offset)
{
	offset &= 7;

	INT32 romofs = (k46_regs[6] << 16) | (k46_regs[7] << 8) | k46_regs[4];
	UINT16 *ROM = (UINT16*)DrvGfxROM1;
	INT32 words = nSpriteRomLen / 2;

	if (nSpriteBpp == 5)
	{
		INT32 size4 = ((nSpriteRomLen / (1024 * 1024)) / 5) * 4 * 1024 * 1024;
		UINT8 *ROM8 = DrvGfxROM1 + size4;

		switch (offset)
		{
			case 0: return BURN_ENDIAN_SWAP_INT16(ROM[(romofs + 2) % words]);
			case 1: return BURN_ENDIAN_SWAP_INT16(ROM[(romofs + 3) % words]);
			case 2:
			case 3: return ROM8[((romofs / 2) + 1) % (nSpriteRomLen - size4)];
			case 4: return BURN_ENDIAN_SWAP_INT16(ROM[(romofs + 0) % words]);
			case 5: return BURN_ENDIAN_SWAP_INT16(ROM[(romofs + 1) % words]);
			case 6:
			case 7: return ROM8[(romofs / 2) % (nSpriteRomLen - size4)];
		}
		return 0;
	}

	romofs = (romofs >> 2) * nSpriteBpp;
	if ((offset & 4) == 0) romofs += nSpriteBpp >> 1;

	return BURN_ENDIAN_SWAP_INT16(ROM[(romofs + (offset & 3)) % words]);
}

static UINT8 read_inputs(INT32 port, INT32 byte)
{
	switch (port)
	{
		case 0: // d5a000 dips / system / status
			switch (byte)
			{
				case 0: return DrvDips[0];
				case 1: return DrvDips[1] | 0x80; // (bit 7: the emulator's dsp effects setting)
				case 2: return DrvInputs[2];
				case 3: return (EEPROMRead() ? 1 : 0) | (gx_rdport1_3 & 0xfe);
			}
		break;

		case 1: // d5c000 players
			switch (byte)
			{
				case 0: return DrvInputs[0];
				case 1: return DrvInputs[1];
				case 2: return DrvInputs[4];
				case 3: return DrvInputs[5];
			}
		break;

		case 2: // d5e000 service
			switch (byte)
			{
				case 0: return DrvInputs[3];
				case 1: return 0x00;
				case 2: return is_le2 ? (0xff & ~((DrvJoy2[4] || DrvReload[1]) ? 0x04 : 0)) : 0x00;
				case 3: return 0x00;
			}
		break;
	}

	return 0;
}

static UINT16 le2_gun_read(INT32 offset) // d44000-d44007
{
	INT32 p1x = (BurnGunReturnX(0) * 290) / 0xff + 20;
	INT32 p2x = (BurnGunReturnX(1) * 290) / 0xff + 20;
	INT32 g1y = BurnGunReturnY(0);
	INT32 g2y = BurnGunReturnY(1);
	if (gx_cfg->flags & GXF_FLIPY) { // screen is flipped, the guns aren't
		g1y = 0xff - g1y;
		g2y = 0xff - g2y;
	}
	INT32 p1y = (g1y * 224) / 0xff;
	INT32 p2y = (g2y * 224) / 0xff;

	// "off the bottom" reloads
	if (p1y >= 0xdf || DrvReload[0]) p1y = 0;
	if (p2y >= 0xdf || DrvReload[1]) p2y = 0;

	switch (offset & 3)
	{
		case 0: return p1x;
		case 1: return p2x;
		case 2: return p1y;
		case 3: return p2y;
	}

	return 0;
}

// type 1 roz rom readback
static UINT8 type1_roz_r1(UINT32 offset)
{
	// HBK0-2 supply ROM address bits 18-20; HBK3-4 select a byte lane. 4th height rom unpopulated
	UINT32 lane = (type1_bank >> 3) & 3;
	if (lane == 3) return 0xff;
	UINT32 address = ((type1_bank & 7) * 0x40000 + offset) % (nPsacRomLen[1] / 3);
	return DrvGfxROM3[address * 3 + lane];
}

static UINT8 type1_roz_r2(UINT32 offset)
{
	// CBK is the equivalent five-bit bank for the color ROMs. Golf populates all four lanes
	UINT32 bank = (type1_bank >> 6) & 0x1f;
	UINT32 lane = bank >> 3;
	UINT32 lanes = (gx_cfg->flags & GXF_GOLF) ? 4 : 3;
	if (lane >= lanes) return 0xff;
	UINT32 address = ((bank & 7) * 0x40000 + offset) % (nPsacRomLen[0] / lanes);
	return DrvGfxROM2[address * lanes + lane];
}

static inline UINT8 type1_lookup_r(INT32 offset)
{
	return DrvT1Lookup[(((type1_bank >> 12) << 7) | offset) & 0x7ff];
}

// type 4 (xilinx) protection and fantastic journey dma
static INT32 last_prot_op = -1;
static INT32 last_prot_clk = 0;
static INT32 last_prot_param = 0;
static UINT32 fantjour_dma[8];

static void type4_prot_w(INT32 offset, UINT32 data) // cc0000-cc0007, 32-bit (missing halves are 0)
{
	if (offset == 1) {
		last_prot_op = data >> 16;
		return;
	}

	if ((data & 0xff00) == 0) last_prot_param = data & 0xffff;
	data >>= 16;

	INT32 clk = data & 0x200;
	if (clk == 0 && last_prot_clk != 0 && last_prot_op != -1)
	{
		switch (last_prot_op)
		{
			case 0xa56: case 0xd96: case 0xd14: case 0xd1c:
				// memcpy from c01000 to c01400 for 0x400 bytes (startup check)
				for (INT32 i = 0; i < 0x400; i += 2) SekWriteWord(0xc01400 + i, SekReadWord(0xc01000 + i));
			break;

			case 0x57a: // winspike input buffers
				SekWriteLong(0xc10f00, SekReadLong(0xc00f10));
				SekWriteLong(0xc10f04, SekReadLong(0xc00f14));
				SekWriteLong(0xc10f20, SekReadLong(0xc00f20));
				SekWriteLong(0xc10f24, SekReadLong(0xc00f24));
				SekWriteLong(0xc0fe00, SekReadLong(0xc00f30));
				SekWriteLong(0xc0fe04, SekReadLong(0xc00f34));
			break;

			case 0xd97: // rushhero
			{
				UINT32 src = 0xc09ff0, dst = 0xd20000;
				if (last_prot_param == 0x0062) { src = 0xc19ff0; dst = 0xd21000; }
				for (INT32 spr = 0; spr < 256; spr++, src -= 0x10, dst += 0x10) {
					for (INT32 i = 0; i < 0x10; i += 4) SekWriteLong(dst + i, SekReadLong(src + i));
				}
				static const INT32 o[4] = { 0, 1, 4, 5 };
				for (INT32 i = 0; i < 4; i++) {
					UINT8 v = ~SekReadByte(0xc00507 + i * 0x20);
					SekWriteByte(0xc01cc0 + o[i], v);
					SekWriteByte(0xc11cc0 + o[i], v);
				}
			}
			break;

			case 0xb16: // slamdnk2
				for (INT32 spr = 0; spr < 0x100; spr++) SekWriteWord(0xd20000 + spr * 2, SekReadWord(0xc01000 + spr * 4));
			break;

			case 0x3a4f: // slamdnk2 right screen
				for (INT32 spr = 0; spr < 0x400; spr++) SekWriteWord(0xd21000 + spr * 2, SekReadWord(0xc18400 + spr * 4));
			break;

			case 0x515: // vsnetscr screen 1
				for (INT32 a = 0; a < 0x400; a += 2) SekWriteWord(0xc01c00 + a, SekReadWord(0xc01800 + a));
			break;

			case 0x115d: // vsnetscr screen 2
				for (INT32 a = 0; a < 0x400; a += 2) SekWriteWord(0xc18c00 + a, SekReadWord(0xc18800 + a));
			break;
		}

		if (gx_wrport1_1 & 0x10) {
			gx_rdport1_3 &= ~8;
			SekSetIRQLine(4, CPU_IRQSTATUS_HOLD);
		}

		last_prot_op = -1;
	}

	last_prot_clk = clk;
}

static void fantjour_dma_w(INT32 offset, UINT32 data, UINT32 mask) // db0000-db001f
{
	fantjour_dma[offset] = (fantjour_dma[offset] & ~mask) | (data & mask);

	if (offset == 0 && (mask & 0xff000000))
	{
		UINT32 sa = fantjour_dma[1];
		UINT32 da = ((fantjour_dma[3] & 0xffff) << 16) | ((fantjour_dma[4] & 0xffff0000) >> 16);
		UINT32 db = fantjour_dma[5];
		UINT8 sz2 = fantjour_dma[0] >> 16;
		UINT8 mode = fantjour_dma[0] >> 24;
		UINT32 x = fantjour_dma[6];

		if (mode == 0x93) {
			for (UINT32 i1 = 0; i1 <= sz2; i1++)
				for (UINT32 i2 = 0; i2 < db; i2 += 4, da += 4, sa += 4)
					SekWriteLong(da, SekReadLong(sa) ^ x);
		} else if (mode == 0x8f) {
			for (UINT32 i1 = 0; i1 <= sz2; i1++)
				for (UINT32 i2 = 0; i2 < db; i2 += 4, da += 4)
					SekWriteLong(da, x);
		}
	}
}

// returns 1 if the write was handled
static INT32 gx_special_write(UINT32 address, UINT32 data, INT32 size) // size 1, 2, 4
{
	if (size == 4 && (address & 2)) { // long access straddling two dwords (fantjour dma setup)
		INT32 r = gx_special_write(address + 0, data >> 16, 2);
		r |= gx_special_write(address + 2, data & 0xffff, 2);
		return r;
	}

	if ((gx_cfg->flags & GXF_TYPE4PROT) && (address & 0xfffff8) == 0xcc0000) {
		INT32 shift = (size == 4) ? 0 : (size == 2) ? ((address & 2) ? 0 : 16) : ((3 - (address & 3)) * 8);
		type4_prot_w((address >> 2) & 1, data << shift);
		return 1;
	}

	if ((gx_cfg->flags & GXF_FANTJOUR) && (address & 0xffffe0) == 0xdb0000) {
		INT32 shift = (size == 4) ? 0 : (size == 2) ? ((address & 2) ? 0 : 16) : ((3 - (address & 3)) * 8);
		UINT32 mask = ((size == 4) ? 0xffffffff : (size == 2) ? 0xffff : 0xff) << shift;
		fantjour_dma_w((address >> 2) & 7, data << shift, mask);
		return 1;
	}

	return 0;
}

static void __fastcall gx_main_write_byte(UINT32 address, UINT8 data)
{
	if (gx_special_write(address, data, 1)) return;

	if ((address & 0xffc000) == 0xd90000 || (address & 0xff8000) == 0xd90000) {
		if ((address & 3) == 0) data = 0; // palette ram: dummy byte reads back 0
		DrvPalRAM[(address & 0x7fff) ^ 1] = data;
		return;
	}

	if ((address & 0xffc000) == 0xda0000) {
		if (address & 1) k56_ram_word_w((address & 0x1fff) >> 1, data, 0x00ff);
		else k56_ram_word_w((address & 0x1fff) >> 1, data << 8, 0xff00);
		return;
	}

	if ((address & 0xffffc0) == 0xd40000) {
		k56_write_byte(address & 0x3f, data);
		return;
	}

	if ((address & 0xfffff0) == 0xd44000) {
		tilebank_write(address & 0xf, data);
		return;
	}

	if ((address & 0xfffff8) == 0xd48000) {
		k46_regs[address & 7] = data;
		return;
	}

	if ((address & 0xfffff0) == 0xd4a010) {
		INT32 r = (address & 0x0e) >> 1;
		if (address & 1) k47_regs[r] = (k47_regs[r] & 0xff00) | data;
		else k47_regs[r] = (k47_regs[r] & 0x00ff) | (data << 8);
		return;
	}

	if ((address & 0xffffe0) == 0xd4c000) {
		if ((address & 1) == 0) k053252_write((address & 0x1f) >> 1, data);
		return;
	}

	if ((address & 0xffffe0) == 0xd4e000) return; // secondary ccu

	if ((address & 0xffff00) == 0xd50000) {
		if ((address & 1) == 0) k55_long_reg_write(address, data);
		return;
	}

	if ((address & 0xffffe0) == 0xd52000) {
		if ((address & 1) == 0) {
			INT32 r = ((address & 0x1f) >> 1) & 7;
			switch (r) {
				case 0: case 1: case 2: case 3:
					k056800_host_to_snd[r] = data;
				break;
				case 7: // sound interrupt
					if (k056800_int_enabled) {
						k056800_int_pending = 1;
						SekSetIRQLine(1, 1, CPU_IRQSTATUS_ACK);
					}
				break;
			}
		}
		return;
	}

	if ((address & 0xfffffc) == 0xd56000) {
		eeprom_port_write(address & 3, data);
		return;
	}

	if ((address & 0xfffffc) == 0xd58000) {
		if ((address & 3) == 1) control_write(data);
		return;
	}

	if ((address & 0xffffe0) == 0xd80000) {
		if (address & 1) k338_word_w((address & 0x1f) >> 1, data, 0x00ff);
		else k338_word_w((address & 0x1f) >> 1, data << 8, 0xff00);
		return;
	}

	if ((address & 0xfffffc) == 0xcc0000) {
		if (has_esc) {
			INT32 shift = (3 - (address & 3)) * 8;
			esc_reg[ESC_S_MAILBOX] = (esc_reg[ESC_S_MAILBOX] & ~(0xff << shift)) | (data << shift);
		}
		return;
	}

	if (nGxType == 1)
	{
		if ((address & 0xffffe0) == 0xe00000) {
			UINT8 *r = (UINT8*)DrvRozCtrl;
			r[(address & 0x1f) ^ 1] = data;
			return;
		}

		if ((address & 0xfffff0) == 0xe20000) {
			DrvPsac4Ctrl[(address & 0xf) ^ 1] = data;
			return;
		}

		if ((address & 0xfffffc) == 0xe40000) {
			if (address & 1) type1_bank = (type1_bank & 0xff00) | data;
			else type1_bank = (type1_bank & 0x00ff) | (data << 8);
			return;
		}

		if ((address & 0xffe000) == 0xe80000) {
			UINT8 *r = (UINT8*)DrvRozLine;
			r[(address & 0x1fff) ^ 1] = data;
			return;
		}

		if ((address & 0xffff00) == 0xfc0000) {
			if ((address & 1) == 0) DrvT1Lookup[(((type1_bank >> 12) << 7) | ((address & 0xff) >> 1)) & 0x7ff] = data;
			return;
		}

		if ((address & 0xfff000) == 0xdda000) {
			if ((address & 3) == 0) adc_write(data & 1, (data >> 1) & 1, (data >> 2) & 1);
			return;
		}

		if ((address & 0xffff00) == 0xdd0000) return;
		if ((address & 0xfffffc) == 0xdde000) return; // cabinet lamps
	}

	if (nGxType >= 3)
	{
		if (address == 0xe40000) { // type3_bank_w
			type3_psac2_bank = (data & 0x10) >> 4;
			// swap sprite display bank for left/right screens: bit 6 works for soccerss, doesn't
			// for type 4 (where they never enable it), so the best candidate is bit 0
			type3_spriteram_bank = data & 0x01;
			return;
		}
	}
}

static void __fastcall gx_main_write_word(UINT32 address, UINT16 data)
{
	if (address & 1) { // 68020 misaligned access (racin' force writes the 056540 this way)
		gx_main_write_byte(address + 0, data >> 8);
		gx_main_write_byte(address + 1, data & 0xff);
		return;
	}

	if (gx_special_write(address, data, 2)) return;

	if ((address & 0xff8000) == 0xd90000) {
		if ((address & 2) == 0) data &= 0x00ff;
		*((UINT16*)(DrvPalRAM + (address & 0x7ffe))) = BURN_ENDIAN_SWAP_INT16(data);
		return;
	}

	if ((address & 0xffc000) == 0xda0000) {
		k56_ram_word_w((address & 0x1fff) >> 1, data, 0xffff);
		return;
	}

	if ((address & 0xffffc0) == 0xd40000) {
		k56_word_w((address & 0x3e) >> 1, data, 0xffff);
		return;
	}

	if ((address & 0xfffff0) == 0xd4a010) {
		k47_regs[(address & 0x0e) >> 1] = data;
		return;
	}

	if ((address & 0xffff00) == 0xd50000) {
		k55_long_reg_write(address, data >> 8);
		return;
	}

	if ((address & 0xffffe0) == 0xd80000) {
		k338_word_w((address & 0x1e) >> 1, data, 0xffff);
		return;
	}

	if ((address & 0xfffffc) == 0xcc0000) {
		if (has_esc) {
			if (address & 2) esc_reg[ESC_S_MAILBOX] = (esc_reg[ESC_S_MAILBOX] & 0xffff0000) | data;
			else esc_reg[ESC_S_MAILBOX] = (esc_reg[ESC_S_MAILBOX] & 0x0000ffff) | (data << 16);
		}
		return;
	}

	if (nGxType == 1)
	{
		if ((address & 0xffffe0) == 0xe00000) {
			DrvRozCtrl[(address & 0x1f) >> 1] = data;
			return;
		}

		if ((address & 0xfffffc) == 0xe40000) {
			type1_bank = data;
			return;
		}

		if ((address & 0xffe000) == 0xe80000) {
			DrvRozLine[(address & 0x1fff) >> 1] = data;
			return;
		}

		if ((address & 0xfffff0) == 0xe20000) {
			*((UINT16*)(DrvPsac4Ctrl + (address & 0xe))) = BURN_ENDIAN_SWAP_INT16(data);
			return;
		}
	}

	// everything else is byte-oriented
	gx_main_write_byte(address + 0, data >> 8);
	gx_main_write_byte(address + 1, data & 0xff);
}

static void __fastcall gx_main_write_long(UINT32 address, UINT32 data)
{
	if (address & 1) {
		gx_main_write_byte(address + 0, data >> 24);
		gx_main_write_byte(address + 1, data >> 16);
		gx_main_write_byte(address + 2, data >> 8);
		gx_main_write_byte(address + 3, data);
		return;
	}

	if (gx_special_write(address, data, 4)) return;

	if ((address & 0xfffffc) == 0xcc0000) {
		if (has_esc) esc_reg[ESC_S_MAILBOX] = data;
		return;
	}

	gx_main_write_word(address + 0, data >> 16);
	gx_main_write_word(address + 2, data & 0xffff);
}

static UINT8 __fastcall gx_main_read_byte(UINT32 address)
{
	if ((address & 0xffc000) == 0xda0000) {
		UINT16 d = k56_ram_word_r((address & 0x1fff) >> 1);
		return (address & 1) ? (d & 0xff) : (d >> 8);
	}

	if ((address & 0xffe000) == 0xd00000) {
		return tile_rom_readback(address);
	}

	if ((address & 0xfffff0) == 0xd4a000) {
		UINT16 d = sprite_rom_readback((address & 0xf) >> 1);
		return (address & 1) ? (d & 0xff) : (d >> 8);
	}

	if ((address & 0xfffff8) == 0xd44000 && is_le2) {
		UINT16 d = le2_gun_read((address & 7) >> 1);
		return (address & 1) ? (d & 0xff) : (d >> 8);
	}

	if ((address & 0xffffe0) == 0xd4c000) {
		if ((address & 1) == 0) return k053252_read((address & 0x1f) >> 1);
		return 0;
	}

	if ((address & 0xffffe0) == 0xd52000) {
		if ((address & 1) == 0) {
			INT32 r = ((address & 0x1f) >> 1) & 7;
			if (r < 2) return k056800_snd_to_host[r];
		}
		return 0;
	}

	if ((address & 0xfffffc) == 0xd5a000) return read_inputs(0, address & 3);
	if ((address & 0xfffffc) == 0xd5c000) return read_inputs(1, address & 3);
	if ((address & 0xfffffc) == 0xd5e000) return read_inputs(2, address & 3);

	if (nGxType == 1)
	{
		if ((address & 0xfc0000) == 0xf00000) return type1_roz_r1(address & 0x3ffff);
		if ((address & 0xfc0000) == 0xf40000) return type1_roz_r2(address & 0x3ffff);

		if ((address & 0xffffe0) == 0xe00000) {
			UINT8 *r = (UINT8*)DrvRozCtrl;
			return r[(address & 0x1f) ^ 1];
		}

		if ((address & 0xffe000) == 0xe80000) {
			UINT8 *r = (UINT8*)DrvRozLine;
			return r[(address & 0x1fff) ^ 1];
		}

		if ((address & 0xffff00) == 0xfc0000) {
			if ((address & 1) == 0) return type1_lookup_r((address & 0xff) >> 1);
			return 0;
		}

		if ((address & 0xfff000) == 0xddc000) {
			if ((address & 3) == 0) return adc_do ? 0x00 : 0x01; // active low
			return 0;
		}
	}

	if (nGxType >= 3)
	{
		if ((address & 0xfffffc) == 0xec0000) return gx_cur_frame ? 0x00 : 0xff; // type3_sync_r
	}

	return 0;
}

static UINT16 __fastcall gx_main_read_word(UINT32 address)
{
	if (address & 1) return (gx_main_read_byte(address) << 8) | gx_main_read_byte(address + 1);

	if ((address & 0xffc000) == 0xda0000) {
		return k56_ram_word_r((address & 0x1fff) >> 1);
	}

	if ((address & 0xfffff0) == 0xd4a000) {
		return sprite_rom_readback((address & 0xf) >> 1);
	}

	if ((address & 0xfffff8) == 0xd44000 && is_le2) {
		return le2_gun_read((address & 7) >> 1);
	}

	if (nGxType == 1)
	{
		if ((address & 0xffffe0) == 0xe00000) return DrvRozCtrl[(address & 0x1f) >> 1];
		if ((address & 0xffe000) == 0xe80000) return DrvRozLine[(address & 0x1fff) >> 1];
	}

	return (gx_main_read_byte(address) << 8) | gx_main_read_byte(address + 1);
}

static UINT32 __fastcall gx_main_read_long(UINT32 address)
{
	if (address & 1) return (gx_main_read_word(address) << 16) | gx_main_read_word(address + 2);
	return (gx_main_read_word(address) << 16) | gx_main_read_word(address + 2);
}

// HLE: the TMS57002 doesn't run, so it can't take the coefficient updates the sound cpu sends it:
// put them in its coefficient memory now (where its program would have taken them, as it reads
// its coefficients in order), so it's ready if the dip goes back to LLE (as the taito zoom board)
static void dasp_take_updates()
{
	if (dasp->update_counter_head == dasp->update_counter_tail) return;

	UINT8 adr = dasp->sa;
	while (dasp->update_counter_head != dasp->update_counter_tail) {
		dasp->cmem[adr++] = dasp->update[dasp->update_counter_tail];
		dasp->update_counter_tail = (dasp->update_counter_tail + 1) & 0x0f;
	}
	dasp->sti &= ~tms57002_device::S_UPDATE;
}

static void dasp_reset_line(INT32 assert_line)
{
	if (assert_line) {
		dasp_held = 1;
	} else if (dasp_held) {
		dasp_held = 0;
		dasp->reset();
	}
}

// DSP effects, high level (from the taito zoom board's): the GX sound programs make a reverb of the
// mono mix of both 054539s - a 35ms pre-delay, a few early echoes and a long tail (impulse responses
// measured from the TMS57002 running the games' programs; the games set their own levels and decay,
// this is a typical setting: rt60 ~2.2s)

#define FX_COMBS		8
#define FX_ALLPASSES	4
#define FX_COMB_MAX		1280
#define FX_ALLPASS_MAX	448
#define FX_ER_LEN		16384			// early echoes delay line (power of two)
#define FX_SPREAD		17

#define FX_RT60			2.2f
#define FX_REV_DAMP		0.25f
#define FX_REV_IN		0.015f
#define FX_ER_WET		0.14f
#define FX_REV_WET		0.26f

// Freeverb's tunings (44.1kHz) at ~31.25kHz
static const INT32 fx_comb_len[FX_COMBS] = { 791, 842, 905, 961, 1008, 1057, 1103, 1146 };
static const INT32 fx_allpass_len[FX_ALLPASSES] = { 394, 313, 242, 159 };

// early echoes: ms, gain left, gain right (measured taps)
static const float fx_er[][3] = {
	{  35.0f, 0.90f, 0.85f }, { 124.0f, 0.55f, -0.50f }, { 142.0f, -0.35f, 0.40f },
	{ 180.0f, 0.45f, 0.40f }, { 223.0f, -0.35f, 0.38f }, { 268.0f, 0.30f, -0.28f },
};
#define FX_ER_TAPS	(INT32)(sizeof(fx_er) / sizeof(fx_er[0]))
#define FX_PREDELAY	35.0f

struct GxFx {
	float comb[2][FX_COMBS][FX_COMB_MAX];
	float comb_filt[2][FX_COMBS];
	INT32 comb_pos[2][FX_COMBS];
	float allpass[2][FX_ALLPASSES][FX_ALLPASS_MAX];
	INT32 allpass_pos[2][FX_ALLPASSES];
	float er[FX_ER_LEN];
	INT32 er_pos;
};

static GxFx *gxfx = NULL;
static float fx_comb_fb[2][FX_COMBS];

static void gx_fx_init()
{
	for (INT32 side = 0; side < 2; side++) {
		for (INT32 k = 0; k < FX_COMBS; k++) {
			// feedback for a 60dB decay in FX_RT60
			const float len = (float)(fx_comb_len[k] + side * FX_SPREAD);
			fx_comb_fb[side][k] = powf(10.0f, -3.0f * len / (FX_RT60 * DASP_RATE));
		}
	}
}

static float gx_fx_reverb(INT32 side, float in)
{
	float out = 0.0f;
	in *= FX_REV_IN;

	for (INT32 k = 0; k < FX_COMBS; k++) {
		const INT32 len = fx_comb_len[k] + side * FX_SPREAD;
		INT32 &pos = gxfx->comb_pos[side][k];
		float *buf = gxfx->comb[side][k];
		const float v = buf[pos];
		float &filt = gxfx->comb_filt[side][k];
		filt = v * (1.0f - FX_REV_DAMP) + filt * FX_REV_DAMP;
		if (fabsf(filt) < 1e-10f) filt = 0.0f;	// (no denormals, they're slow)
		buf[pos] = in + filt * fx_comb_fb[side][k];
		if (++pos >= len) pos = 0;
		out += v;
	}

	for (INT32 k = 0; k < FX_ALLPASSES; k++) {
		const INT32 len = fx_allpass_len[k] + side * FX_SPREAD;
		INT32 &pos = gxfx->allpass_pos[side][k];
		float *buf = gxfx->allpass[side][k];
		const float v = buf[pos];
		buf[pos] = out + v * 0.5f;
		if (fabsf(buf[pos]) < 1e-10f) buf[pos] = 0.0f;
		out = v - out;
		if (++pos >= len) pos = 0;
	}

	return out;
}

// in: the dsp's 4 inputs (054539 #1 l/r, #2 l/r); out: left, right
static void gx_fx_sample(const INT16 *in, INT32 *out)
{
	const float send = (float)in[0] + (float)in[1] + (float)in[2] + (float)in[3];

	gxfx->er[gxfx->er_pos] = send;

	float er_l = 0.0f, er_r = 0.0f;
	for (INT32 t = 0; t < FX_ER_TAPS; t++) {
		const float v = gxfx->er[(gxfx->er_pos - (INT32)(fx_er[t][0] * DASP_RATE / 1000.0f)) & (FX_ER_LEN - 1)];
		er_l += v * fx_er[t][1];
		er_r += v * fx_er[t][2];
	}

	// the tail starts after the pre-delay
	const float pre = gxfx->er[(gxfx->er_pos - (INT32)(FX_PREDELAY * DASP_RATE / 1000.0f)) & (FX_ER_LEN - 1)];
	gxfx->er_pos = (gxfx->er_pos + 1) & (FX_ER_LEN - 1);

	out[0] = (INT32)(er_l * FX_ER_WET + gx_fx_reverb(0, pre) * FX_REV_WET);
	out[1] = (INT32)(er_r * FX_ER_WET + gx_fx_reverb(1, pre) * FX_REV_WET);
}

static void dasp_sample()
{
	INT16 *in16 = dasp_in + dasp_pos * 4;
	INT32 l = 0, r = 0;

	// (always runs, so it's ready when the dip goes to HLE)
	INT32 fx[2];
	gx_fx_sample(in16, fx);

	if (dasp_hle) {
		l = fx[0];
		r = fx[1];
	} else if (!dasp_held) {
		INT32 in[4] = { in16[0], in16[1], in16[2], in16[3] }, out[4];
		dasp->sample(in, out);
		dasp->execute_run(DASP_CYCLES);
		l = ((out[0] >> 16) + (out[2] >> 16)) * 3 / 10;
		r = ((out[1] >> 16) + (out[3] >> 16)) * 3 / 10;
	}

	dasp_out[dasp_pos * 2 + 0] = BURN_SND_CLIP(l);
	dasp_out[dasp_pos * 2 + 1] = BURN_SND_CLIP(r);
	dasp_pos++;
}

// run the dsp up to line / lines of this frame
static void dasp_run(INT32 line, INT32 lines)
{
	INT32 target = (line * dasp_in_len) / lines;
	if (target > dasp_in_len) target = dasp_in_len;
	while (dasp_pos < target) dasp_sample();
}

// end of frame: mix in the dsp's output, queue this frame's 054539 output for it
static void dasp_frame_end(INT16 *pSoundBuf, INT32 nLen)
{
	while (dasp_pos < dasp_in_len) dasp_sample();

	if (pSoundBuf && dasp_pos) {
		for (INT32 i = 0; i < nLen; i++) {
			INT32 j = (i * dasp_pos) / nLen;
			pSoundBuf[i * 2 + 0] = BURN_SND_CLIP(pSoundBuf[i * 2 + 0] + dasp_out[j * 2 + 0]);
			pSoundBuf[i * 2 + 1] = BURN_SND_CLIP(pSoundBuf[i * 2 + 1] + dasp_out[j * 2 + 1]);
		}
	}

	// next frame's samples
	UINT32 per_frame = (UINT32)(((UINT64)DASP_RATE << 16) * 100 / nBurnFPS);
	dasp_frac += per_frame & 0xffff;
	INT32 n = (per_frame >> 16) + (dasp_frac >> 16);
	dasp_frac &= 0xffff;
	if (n > DASP_FIFO) n = DASP_FIFO;

	for (INT32 i = 0; i < n; i++) {
		if (pSoundBuf && nLen) {
			INT32 j = (i * nLen) / n;
			dasp_in[i * 4 + 0] = dasp_chip[0][j * 2 + 0] / 2;
			dasp_in[i * 4 + 1] = dasp_chip[0][j * 2 + 1] / 2;
			dasp_in[i * 4 + 2] = dasp_chip[1][j * 2 + 0] / 2;
			dasp_in[i * 4 + 3] = dasp_chip[1][j * 2 + 1] / 2;
		} else {
			dasp_in[i * 4 + 0] = dasp_in[i * 4 + 1] = dasp_in[i * 4 + 2] = dasp_in[i * 4 + 3] = 0;
		}
	}

	dasp_in_len = n;
	dasp_pos = 0;
}

static void __fastcall gx_sound_write_byte(UINT32 address, UINT8 data)
{
	if ((address & 0xfff800) == 0x200000) {
		INT32 offset = (address & 0x7ff) >> 1;
		if (offset < 0x280) K054539Write((address & 1) ? 1 : 0, offset, data);
		return;
	}

	if (address == 0x300001) { // tms57002 data
		dasp->data_w(data);
		if (dasp_hle) dasp_take_updates();
		return;
	}

	if ((address & 0xffffe0) == 0x400000) {
		if (address & 1) {
			INT32 r = ((address & 0x1f) >> 1) & 7;
			switch (r) {
				case 0: case 1:
					k056800_snd_to_host[r] = data;
				break;
				case 4: // sound cpu interrupt control
					k056800_int_enabled = data & 1;
					if (k056800_int_enabled) {
						if (k056800_int_pending) SekSetIRQLine(1, CPU_IRQSTATUS_ACK);
					} else {
						k056800_int_pending = 0;
						SekSetIRQLine(1, CPU_IRQSTATUS_NONE);
					}
				break;
			}
		}
		return;
	}

	if ((address & 0xfffffe) == 0x500000) {
		if (address & 1) {
			if (!(data & 1)) SekSetIRQLine(2, CPU_IRQSTATUS_NONE);
			// 0xf0 starts the dsp after a program load: it doesn't have data ready right away.
			// winning spike's POST needs the dsp test to take a while, otherwise the main cpu
			// misses the "test running" handshake and reports every chip after 9F as bad
			if (data == 0xf0 && sound_ctrl != 0xf0) dasp_busy = 20; // ~1/3 s
			sound_ctrl = data;

			dasp->pload_w(data & 4);
			dasp->cload_w(data & 8);
			dasp_reset_line(!(data & 0x10));
			if (dasp_hle) dasp_take_updates();
		}
		return;
	}
}

static void __fastcall gx_sound_write_word(UINT32 address, UINT16 data)
{
	gx_sound_write_byte(address + 0, data >> 8);
	gx_sound_write_byte(address + 1, data & 0xff);
}

static UINT8 __fastcall gx_sound_read_byte(UINT32 address)
{
	if ((address & 0xfff800) == 0x200000) {
		INT32 offset = (address & 0x7ff) >> 1;
		if (offset < 0x280) return K054539Read((address & 1) ? 1 : 0, offset);
		return 0;
	}

	if (address == 0x300001) { // tms57002 data (0 when it has none for the host, see the status read)
		if (dasp->sti & tms57002_device::S_HOST) return dasp->data_r();
		return 0x00;
	}

	if ((address & 0xffffe0) == 0x400000) {
		if (address & 1) {
			INT32 r = ((address & 0x1f) >> 1) & 7;
			if (r < 4) return k056800_host_to_snd[r];
		}
		return 0;
	}

	if ((address & 0xfffffe) == 0x500000) {
		if (address & 1) {
			// tms57002 status: dready (4, active low), pc0 (2), empty (1)
			// DASP not emulated: always report host data ready (reads back as 0) so the POST passes
			// (the status the sound cpu sees isn't the TMS57002's, even when it runs: its
			// self test program takes ~2s to report, past the sound cpu's timeout - which then
			// makes the main cpu miss the POST handshake and report chips as bad)
			// the update queue's "empty" is the TMS57002's when it runs (the sound cpu waits for it
			// before sending the next coefficient update)
			INT32 empty = dasp_hle ? 1 : (dasp->empty_r() ? 1 : 0);
			if (sound_ctrl & 0x10) dasp_pc0 ^= 2; else dasp_pc0 = 0;
			if (dasp_busy > 0) return dasp_pc0 | 4 | empty;
			return dasp_pc0 | empty;
		}
		return 0;
	}

	return 0;
}

static UINT16 __fastcall gx_sound_read_word(UINT32 address)
{
	return (gx_sound_read_byte(address) << 8) | gx_sound_read_byte(address + 1);
}

static void k054539_timer_cb(INT32)
{
	// 054539 #1 timer -> sound cpu irq 2 (rising edge)
	if (sound_ctrl & 1)
		SekSetIRQLine(1, 2, CPU_IRQSTATUS_ACK);
}

// type 1: K053936 + 056540 (PSAC4) terrain

static UINT16 *t1_height_bmp = NULL; // 512x512 roz output (hrom)
static UINT16 *t1_color_bmp = NULL;  // 512x512 roz output (crom)
static UINT16 *t1_terrain = NULL;    // screen-sized terrain pens (0xffff = empty)
static UINT8 *t1_terrain_pri = NULL; // screen-sized terrain priorities (056540 lram parameter)

static inline UINT16 t1_tile_pixel(INT32 which, INT32 x, INT32 y) // x,y in 2048x2048 tilemap space
{
	INT32 tile_index = ((y >> 4) & 0x7f) * 128 + ((x >> 4) & 0x7f);
	UINT32 *ram = (UINT32*)DrvPsacRAM;
	UINT32 word0 = ram[tile_index * 2 + 0];
	UINT32 attr  = ram[tile_index * 2 + 1];
	word0 = (word0 << 16) | (word0 >> 16); // sek ram is word swapped
	attr  = (attr  << 16) | (attr  >> 16);

	INT32 code, color, fx, fy;
	UINT8 *gfx;

	if (which == 0) { // height (psac1a)
		fx = (attr >> 23) & 1; fy = (attr >> 22) & 1;
		code = word0 & 0x7fff; color = (word0 >> 16) & 0xff;
		gfx = DrvGfxROMExp3;
	} else {          // color (psac1b)
		fx = (attr >> 21) & 1; fy = (attr >> 20) & 1;
		code = attr & 0x7fff; color = (attr >> 18) & 3;
		gfx = DrvGfxROMExp2;
	}

	INT32 px = x & 15, py = y & 15;
	if (fx) px ^= 15;
	if (fy) py ^= 15;

	if (which == 0) {
		code %= nPsacRomLen[1] / 0xc0;
		return (color << 6) | gfx[(code << 8) | (py << 4) | px];
	}

	code %= t1_crom_count();
	if (gx_cfg->flags & GXF_GOLF) return (color << 8) | gfx[(code << 8) | (py << 4) | px]; // 8bpp
	return (color << 6) | gfx[(code << 8) | (py << 4) | px];
}

static void t1_zoom_draw(INT32 which, UINT16 *dst)
{
	UINT16 *ctrl = DrvRozCtrlLatch;
	UINT16 *linectrl = DrvRozLineLatch;

	if (ctrl[0x07] & 0x0040)
	{
		for (INT32 y = 0; y < 512; y++)
		{
			UINT16 *lineaddr = linectrl + 4 * (y & 0x1ff);

			UINT32 startx = 256 * (INT16)(lineaddr[0] + ctrl[0x00]);
			UINT32 starty = 256 * (INT16)(lineaddr[1] + ctrl[0x01]);
			INT32 incxx = (INT16)(lineaddr[2]);
			INT32 incxy = (INT16)(lineaddr[3]);

			if (ctrl[0x06] & 0x8000) incxx *= 256;
			if (ctrl[0x06] & 0x0080) incxy *= 256;

			UINT32 cx = startx << 5, cy = starty << 5;
			INT32 dx = incxx << 5, dy = incxy << 5;

			UINT16 *d = dst + y * 512;
			for (INT32 x = 0; x < 512; x++) {
				d[x] = t1_tile_pixel(which, (cx >> 16) & 0x7ff, (cy >> 16) & 0x7ff);
				cx += dx; cy += dy;
			}
		}
	}
	else
	{
		UINT32 startx = 256 * (INT16)(ctrl[0x00]);
		UINT32 starty = 256 * (INT16)(ctrl[0x01]);
		INT32 incyx = (INT16)(ctrl[0x02]);
		INT32 incyy = (INT16)(ctrl[0x03]);
		INT32 incxx = (INT16)(ctrl[0x04]);
		INT32 incxy = (INT16)(ctrl[0x05]);

		if (ctrl[0x06] & 0x4000) { incyx *= 256; incyy *= 256; }
		if (ctrl[0x06] & 0x0040) { incxx *= 256; incxy *= 256; }

		for (INT32 y = 0; y < 512; y++)
		{
			UINT32 cx = (startx << 5) + y * (incyx << 5);
			UINT32 cy = (starty << 5) + y * (incyy << 5);
			UINT16 *d = dst + y * 512;
			for (INT32 x = 0; x < 512; x++) {
				d[x] = t1_tile_pixel(which, (cx >> 16) & 0x7ff, (cy >> 16) & 0x7ff);
				cx += incxx << 5; cy += incxy << 5;
			}
		}
	}
}

static void type1_vblank_latch()
{
	INT32 golf = (gx_cfg->flags & GXF_GOLF) ? 1 : 0;
	INT32 phase = golf ? ((DrvRozCtrl[0x0e] >> 7) & 1) : 0;
	UINT32 ctrl0 = *((UINT32*)DrvPsac4Ctrl);
	ctrl0 = (ctrl0 << 16) | (ctrl0 >> 16);
	UINT16 yorigin = (ctrl0 >> 8) & 0xffff;

	if (!golf) {
		type1_yorigin[0] = yorigin;
		type1_yorigin_valid |= 1;
		memcpy (DrvPsac4LRAMLatch, DrvPsac4LRAM, 0x800);
		memcpy (DrvRozLineLatch, DrvRozLine, 512 * 4 * sizeof(UINT16));
		memcpy (DrvRozCtrlLatch, DrvRozCtrl, sizeof(DrvRozCtrlLatch));
		return;
	}

	// golf: terrain is split in two banks (near: lines 1-224, far: 225-480), the game renders a new
	// view every other frame.
	if (phase == 0) {
		memcpy (DrvPsac4LRAMPend, DrvPsac4LRAM, 225 * 4);
		memcpy (DrvRozLinePend, DrvRozLine, (224 + 14 + 1) * 4 * sizeof(UINT16));
		type1_yorigin_pend = yorigin;
		type1_pend_valid = 1;
		// the roz start position for this view is written with the lines (it carries the camera turn
		// around the players) - keep it with them, or the ground shakes every other frame
		memcpy (DrvRozCtrlPend, DrvRozCtrl, sizeof(DrvRozCtrlPend));
	} else {
		if (type1_pend_valid) {
			memcpy (DrvPsac4LRAMLatch, DrvPsac4LRAMPend, 225 * 4);
			memcpy (DrvRozLineLatch, DrvRozLinePend, (224 + 14 + 1) * 4 * sizeof(UINT16));
			type1_yorigin[0] = type1_yorigin_pend;
			type1_yorigin_valid |= 1;
			type1_pend_valid = 0;
			memcpy (DrvRozCtrlLatch, DrvRozCtrlPend, sizeof(DrvRozCtrlLatch));
		}
		memcpy (DrvPsac4LRAMLatch + 225 * 4, DrvPsac4LRAM + 225 * 4, (511 - 225 + 1) * 4);
		memcpy (DrvRozLineLatch + (225 + 14) * 4, DrvRozLine + (225 + 14) * 4, (511 - 239 + 1) * 4 * sizeof(UINT16));
		type1_yorigin[1] = yorigin;
		type1_yorigin_valid |= 2;
	}
}

static void type1_draw_terrain()
{
	INT32 golf = (gx_cfg->flags & GXF_GOLF) ? 1 : 0;

	for (INT32 i = 0; i < gx_w * gx_h; i++) t1_terrain[i] = 0xffff;
	memset (t1_priority_used, 0, sizeof(t1_priority_used));

	if (!(DrvRozCtrl[7] & 0x20)) return;

	t1_zoom_draw(0, t1_height_bmp);
	t1_zoom_draw(1, t1_color_bmp);

	// Approximate PSAC4 height-field renderer
	INT32 limit[512];
	for (INT32 i = 0; i < 512; i++) limit[i] = gx_maxy + 1;

	UINT32 *lram = (UINT32*)DrvPsac4LRAMLatch;

	for (INT32 line = 1; line <= (golf ? 480 : 255); line++)
	{
		UINT32 entry = lram[line];
		entry = (entry << 16) | (entry >> 16);
		UINT8 parameter = entry >> 8;
		if (parameter == 0xff) continue;

		INT32 bank = golf && line > 224;
		if (!((type1_yorigin_valid >> bank) & 1)) continue;

		INT32 origin = 256 + type1_yorigin[bank] - (golf ? 16 : 0);

		// the displacement wraps past 0x7f during elevated camera views
		INT32 ground = origin - line - (INT8)(entry & 0xff);
		INT32 scale = entry >> 16;
		UINT8 lookup = type1_lookup_r(parameter >> 1) >> ((parameter & 1) ? 0 : 4);

		for (INT32 x = gx_minx; x <= gx_maxx && x < 512; x++)
		{
			UINT16 c = t1_color_bmp[(line + 14) * 512 + x];
			if (!(c & (golf ? 0xff : 0x3f))) {
				// golf: deal with water prio
				if (golf && ground < limit[x]) limit[x] = (ground < 0) ? 0 : ground;
				continue;
			}

			UINT16 h = t1_height_bmp[(line + 14) * 512 + x];
			INT32 level = ((h & 0x3f) + (h >> 6)) & 0xff;
			INT32 top = ground - level * scale / (golf ? 256 : 64);
			if (top < 0) top = 0;
			UINT16 pen = (c & 0xff) | ((lookup & 0xf) << 8);
			INT32 bx = x - gx_minx;

			if (!scale)
			{
				if (ground >= gx_miny && ground <= gx_maxy) {
					INT32 o = (ground - gx_miny) * gx_w + bx;
					t1_terrain[o] = pen;
					t1_terrain_pri[o] = parameter;
					t1_priority_used[parameter] = 1;
				}
				continue;
			}

			INT32 bottom = (limit[x] < ground + 1) ? limit[x] : ground + 1;

			// golf: deal with breaks in terrain
			if (golf && limit[x] > bottom && limit[x] - bottom <= 3) bottom = limit[x];
			for (INT32 y = (top < gx_miny) ? gx_miny : top; y < bottom; y++) {
				INT32 o = (y - gx_miny) * gx_w + bx;
				t1_terrain[o] = pen;
				t1_terrain_pri[o] = parameter;
				t1_priority_used[parameter] = 1;
			}

			if (top < limit[x]) limit[x] = top;
		}
	}
}

static void type1_terrain_draw(INT32 priority) // called by the gx mixer for each terrain priority in use
{
	// the type 1 board provides one external mix bit (pen bit 11) and no brightness bits
	UINT8 bri_mask = (k55_regs[K55_OSBRI_ON] >> 4) & 3;
	UINT8 bri_mode = (k55_regs[K55_OSBRI] >> 4) & bri_mask;
	gx_set_current_brightness(bri_mode ? gx_brightness[bri_mode - 1] : 0xff);

	INT32 mix_mask = (t_osmixon >> 4) & 3;
	INT32 mix_internal = (t_osinmix >> 4) & mix_mask;
	INT32 alpha[2];
	for (INT32 m = 0; m < 2; m++)
		alpha[m] = k338_set_alpha_level((m & ~mix_mask) | mix_internal) & 0xff;

	for (INT32 i = 0; i < gx_w * gx_h; i++)
	{
		UINT16 pen = t1_terrain[i];
		if (pen == 0xffff || t1_terrain_pri[i] != priority) continue;

		INT32 a = alpha[(pen >> 11) & 1];
		UINT32 rgb = gx_pens[pen & 0x7ff];
		if (a == 255) gx_bitmap[i] = rgb;
		else if (a) gx_bitmap[i] = gx_alpha_blend(gx_bitmap[i], rgb, a);
	}
}

static INT32 gx_screens_dip_check()
{
	// "number of screens" dip: 1 = shrink the output to one monitor, 2 = both side by side (ref. d_segas32.cpp)
	if (~gx_cfg->flags & GXF_SCREENDIP) return 0;

	INT32 one = (DrvDips[0] & 0x08) ? 1 : 0;
	if (one == gx_one_screen) return 0;

	gx_one_screen = one;
	nScreenWidth = one ? gx_w : gx_full_w;
	BurnDrvSetVisibleSize(nScreenWidth, gx_h);
	if (one) {
		BurnDrvSetAspect(4, 3);
	} else {
		BurnDrvSetAspect(8, 3);
	}

	return 1; // don't draw this time around
}

static INT32 DrvDoReset()
{
	memset (AllRam, 0, RamEnd - AllRam);
	memset (DrvSprDma, 0, 0x2000);
	if (nGxType >= 3) {
		memset (DrvPsacShow, 0, 0x8000);
		memset (DrvPsacPrev, 0, 0x8000);
		psac_still = 4;
	}

	SekOpen(0);
	SekReset();
	SekClose();

	SekOpen(1);
	SekReset();
	SekClose();

	gx_video_reset();

	K054539Reset(0);
	K054539Reset(1);

	EEPROMReset();
	if (EEPROMAvailable() == 0) {
		EEPROMFill(DrvEeprom, 0, 0x80);
	}

	if (has_esc) esc_reset();

	last_prot_op = -1;
	last_prot_clk = 0;
	last_prot_param = 0;
	memset (fantjour_dma, 0, sizeof(fantjour_dma));

	gx_wrport1_0 = gx_wrport1_1 = 0;
	gx_wrport2 = 0;
	gx_rdport1_3 = 0xfc; // bit0 eeprom (don't care), bit1 dma busy (clear), bit2-7 irq ready (all set)
	gx_syncen = 0;
	memset (tilebanks, 0, sizeof(tilebanks));
	memset (k053252_regs, 0, sizeof(k053252_regs));
	dma_lines_left = -1;
	sound_running = 0;
	sound_ctrl = 0;
	memset (k056800_host_to_snd, 0, sizeof(k056800_host_to_snd));
	memset (k056800_snd_to_host, 0, sizeof(k056800_snd_to_host));
	k056800_int_pending = 0;
	k056800_int_enabled = 0;
	dasp_pc0 = 0;
	dasp_busy = 0;

	dasp->reset();
	dasp_held = 1;
	memset(gxfx, 0, sizeof(GxFx));
	dasp_in_len = dasp_pos = 0;
	dasp_frac = 0;
	type1_bank = 0;
	type1_yorigin[0] = type1_yorigin[1] = 0;
	type1_yorigin_valid = 0;
	type1_yorigin_pend = 0;
	type1_pend_valid = 0;
	memset (DrvRozCtrlLatch, 0, sizeof(DrvRozCtrlLatch));
	memset (DrvRozCtrlPend, 0, sizeof(DrvRozCtrlPend));

	adc_cs = adc_clk = adc_di = 0;
	adc_do = 1;
	adc_state = adc_bit = adc_sgl = adc_odd = adc_sel1 = adc_output = 0;
	if (is_racinfrc) BurnShiftReset();

	if (is_le2) // doesn't turn on the video output at first for the test screens
		k55_regs[K55_INPUT_ENABLES] = 1;

	memset (nExtraCycles, 0, sizeof(nExtraCycles));

	gx_screens_dip_check();

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvGfxROM2 = DrvGfxROM3 = DrvGfxROMExp2 = DrvGfxROMExp3 = NULL;

	Drv020ROM		= Next; Next += 0x800000;
	Drv68KROM		= Next; Next += 0x040000;

	DrvGfxROM0		= Next; Next += nTileRomLen;
	DrvGfxROMExp0	= Next; Next += nTileCount * 0x40 + 0x40;
	DrvGfxROM1		= Next; Next += nSpriteRomLen;
	DrvGfxROMExp1	= Next; Next += nSpriteCount * 0x100;

	if (nGxType == 1) {
		DrvGfxROM2		= Next; Next += nPsacRomLen[0];
		DrvGfxROM3		= Next; Next += nPsacRomLen[1];
		DrvGfxROMExp2	= Next; Next += t1_crom_count() * 0x100;
		DrvGfxROMExp3	= Next; Next += (nPsacRomLen[1] / 0xc0) * 0x100; // 16x16 6bpp tiles
	}

	if (nGxType >= 3) {
		DrvGfxROM2		= Next; Next += nPsacRomLen[0];
		if (nPsacRomLen[1]) { DrvGfxROM3 = Next; Next += nPsacRomLen[1]; }
	}

	DrvSndROM		= Next; Next += 0x400000; // both 054539s see a 4MB space

	DrvEeprom		= Next; Next += 0x000080;

	DrvPalette		= (UINT32*)Next; Next += 0x2000 * sizeof(UINT32);

	AllRam			= Next;

	Drv020RAM		= Next; Next += 0x020000;
	DrvSprRAM		= Next; Next += 0x004000;
	DrvSprShow		= Next; Next += 0x002000;
	DrvSprNext		= Next; Next += 0x004000;
	DrvPalRAM		= Next; Next += 0x008000;
	DrvPalRAM2		= Next; Next += 0x008000;
	DrvT34RAM		= Next; Next += 0x008000;
	k56_vram		= (UINT16*)Next; Next += 0x2000 * (K56_PAGE_COUNT + 1);
	Drv68KRAM		= Next; Next += 0x010000;
	DrvDaspRAM		= Next; Next += 0x040000;
	esc_local		= (UINT32*)Next; Next += 0x2000 * sizeof(UINT32);

	if (nGxType == 1) {
		DrvLanRAM		= Next; Next += 0x002000;
		DrvPsacRAM		= Next; Next += 0x020000;
		DrvPsac4Ctrl	= Next; Next += 0x000010;
		DrvPsac4LRAM	= Next; Next += 0x001000;
		DrvRozCtrl		= (UINT16*)Next; Next += 0x000020;
		DrvRozLine		= (UINT16*)Next; Next += 0x002000;
		DrvT1Lookup		= Next; Next += 0x000800;
		DrvPsac4LRAMLatch	= Next; Next += 0x001000;
		DrvRozLineLatch	= (UINT16*)Next; Next += 0x002000;
		DrvPsac4LRAMPend	= Next; Next += 0x001000;
		DrvRozLinePend	= (UINT16*)Next; Next += 0x002000;
	}

	if (nGxType >= 3) {
		DrvPsacRAM		= Next; Next += 0x008000;
		DrvRozCtrl		= (UINT16*)Next; Next += 0x000400;
		DrvRozLine		= (UINT16*)Next; Next += 0x001000;
	}

	RamEnd			= Next;

	DrvSprDma		= Next; Next += 0x002000;

	if (nGxType >= 3) {
		DrvPsacShow		= Next; Next += 0x008000;
		DrvPsacPrev		= Next; Next += 0x008000;
	}

	MemEnd			= Next;

	return 0;
}

// ROMX_LOAD simulator
static INT32 LoadMame(UINT8 *region, INT32 idx, INT32 offset, INT32 group, INT32 skip, INT32 reverse)
{
	struct BurnRomInfo ri;
	BurnDrvGetRomInfo(&ri, idx);
	INT32 len = ri.nLen;
	INT32 loadlen = (reverse & 2) ? (len / 2) : len; // ROM_IGNORE: only the first half is used
	reverse &= 1;

	UINT8 *tmp = (UINT8*)BurnMalloc(len);
	if (BurnLoadRom(tmp, idx, 1)) { BurnFree(tmp); return 1; }

	UINT8 *dst = region + offset;
	for (INT32 i = 0; i < loadlen; i += group, dst += group + skip) {
		for (INT32 j = 0; j < group; j++) {
			dst[j] = tmp[i + (reverse ? (group - 1 - j) : j)];
		}
	}

	BurnFree(tmp);
	return 0;
}

static void DecodeTiles()
{
	INT32 Plane4[4] = { 0, 1, 2, 3 };
	INT32 XOffs4[8] = { 2*4, 3*4, 0*4, 1*4, 6*4, 7*4, 4*4, 5*4 };
	INT32 YOffs4[8] = { STEP8(0, 8*4) };

	INT32 Plane5[5] = { 32, 24, 8, 16, 0 };
	INT32 Plane6[6] = { 40, 32, 24, 8, 16, 0 };
	INT32 Plane8[8] = { 8*7, 8*3, 8*5, 8*1, 8*6, 8*2, 8*4, 8*0 };
	INT32 XOffs[8]  = { STEP8(0, 1) };
	INT32 YOffs5[8] = { STEP8(0, 5*8) };
	INT32 YOffs6[8] = { STEP8(0, 6*8) };
	INT32 YOffs8[8] = { STEP8(0, 8*8) };

	INT32 decoded = nTileRomLen / (8 * nTileBpp); // all of it, wrap handled by nTileCount
	if (decoded > nTileCount) decoded = nTileCount;

	switch (nTileBpp)
	{
		case 4: GfxDecode(decoded, 4, 8, 8, Plane4, XOffs4, YOffs4, 8*8*4, DrvGfxROM0, DrvGfxROMExp0); break;
		case 5: GfxDecode(decoded, 5, 8, 8, Plane5, XOffs,  YOffs5, 8*8*5, DrvGfxROM0, DrvGfxROMExp0); break;
		case 6: GfxDecode(decoded, 6, 8, 8, Plane6, XOffs,  YOffs6, 8*8*6, DrvGfxROM0, DrvGfxROMExp0); break;
		case 8: GfxDecode(decoded, 8, 8, 8, Plane8, XOffs,  YOffs8, 8*8*8, DrvGfxROM0, DrvGfxROMExp0); break;
	}
}

static void DecodeSprites()
{
	switch (nSpriteBpp)
	{
		case 4: // Run and Gun sprite layout (dragoon might)
		{
			INT32 Plane[4] = { 24, 16, 8, 0 };
			INT32 XOffs[16] = { STEP8(0, 1), STEP8(32, 1) };
			INT32 YOffs[16] = { STEP16(0, 64) };
			GfxDecode(nSpriteRomLen / (16*16/2), 4, 16, 16, Plane, XOffs, YOffs, 16*16*4, DrvGfxROM1, DrvGfxROMExp1);
		}
		break;

		case 5: // System GX sprite layout (4bpp section + 1bpp section)
		{
			INT32 Plane[5] = { 32, 24, 16, 8, 0 };
			INT32 XOffs[16] = { STEP8(0, 1), STEP8(40, 1) };
			INT32 YOffs[16] = { STEP16(0, 10*8) };

			INT32 size4 = ((nSpriteRomLen / 0x100000) / 5) * 0x400000;
			UINT8 *tmp = (UINT8*)BurnMalloc(size4 * 5 / 4);
			UINT8 *d = tmp, *s1 = DrvGfxROM1, *s2 = DrvGfxROM1 + size4;
			for (INT32 i = 0; i < size4; i += 4) {
				*d++ = *s1++; *d++ = *s1++; *d++ = *s1++; *d++ = *s1++;
				*d++ = *s2++;
			}
			GfxDecode(size4 / 128, 5, 16, 16, Plane, XOffs, YOffs, 16*16*5, tmp, DrvGfxROMExp1);
			BurnFree(tmp);
		}
		break;

		case 6: // System GX 6bpp sprite layout
		{
			INT32 Plane[6] = { 40, 32, 24, 16, 8, 0 };
			INT32 XOffs[16] = { STEP8(0, 1), STEP8(48, 1) };
			INT32 YOffs[16] = { STEP16(0, 12*8) };
			GfxDecode(nSpriteRomLen / (16*16*6/8), 6, 16, 16, Plane, XOffs, YOffs, 16*16*6, DrvGfxROM1, DrvGfxROMExp1);
		}
		break;

		case 8: // Lethal Enforcers II sprite layout
		{
			INT32 Plane[8] = { 56, 48, 40, 32, 24, 16, 8, 0 };
			INT32 XOffs[16] = { STEP8(0, 1), STEP8(64, 1) };
			INT32 YOffs[16] = { STEP16(0, 128) };
			GfxDecode(nSpriteRomLen / (16*16), 8, 16, 16, Plane, XOffs, YOffs, 16*16*8, DrvGfxROM1, DrvGfxROMExp1);
		}
		break;
	}
}

static void DecodeType1Psac()
{
	// Type-1 VRAM addresses use X[10:4] for columns and Y[10:4] for rows.
	// Each ROM byte supplies two bitplanes for four adjacent horizontal pixels.
	INT32 Plane[6] = { 16, 20, 8, 12, 0, 4 };
	INT32 XOffs[16] = { 3, 2, 1, 0, 27, 26, 25, 24, 51, 50, 49, 48, 75, 74, 73, 72 };
	INT32 YOffs[16] = { STEP16(0, 16*6) };

	if (gx_cfg->flags & GXF_GOLF) {
		// golf: 8bpp color roms
		INT32 Plane8[8] = { 24, 28, 16, 20, 8, 12, 0, 4 };
		INT32 XOffs8[16] = { 3, 2, 1, 0, 35, 34, 33, 32, 67, 66, 65, 64, 99, 98, 97, 96 };
		INT32 YOffs8[16] = { STEP16(0, 16*8) };
		GfxDecode(t1_crom_count(), 8, 16, 16, Plane8, XOffs8, YOffs8, 16*16*8, DrvGfxROM2, DrvGfxROMExp2);
	} else {
		GfxDecode(t1_crom_count(), 6, 16, 16, Plane, XOffs, YOffs, 16*16*6, DrvGfxROM2, DrvGfxROMExp2);
	}
	GfxDecode(nPsacRomLen[1] / 0xc0, 6, 16, 16, Plane, XOffs, YOffs, 16*16*6, DrvGfxROM3, DrvGfxROMExp3);
}

static INT32 GxLoadRoms(const GxLoad *load, const UINT32 *regions, const UINT8 *fill)
{
	UINT8 *rgn[8] = { Drv020ROM, Drv68KROM, DrvGfxROM0, DrvGfxROM1, DrvSndROM, DrvEeprom, DrvGfxROM2, DrvGfxROM3 };

	for (INT32 r = 0; r < 8; r++) {
		if (rgn[r] && regions[r] && r != 0) memset (rgn[r], fill[r], regions[r]);
	}
	memset (Drv020ROM + 0x20000, fill[0], 0x800000 - 0x20000); // keep the bios

	for (INT32 i = 0; load[i].region >= 0; i++)
	{
		const GxLoad *l = &load[i];
		if (l->region >= 8) continue; // (oki samples on the bootleg aren't emulated)
		UINT8 *dst = rgn[l->region];
		if (dst == NULL) continue;

		if (l->region == 5) has_nv = 1;

		if (l->group == 0) {
			if (BurnLoadRom(dst + l->offset, i, 1)) return 1;
		} else {
			if (LoadMame(dst, i, l->offset, l->group, l->skip, l->reverse)) return 1;
		}
	}

	return 0;
}

static INT32 GxInit(const GxConfig *cfg, const GxLoad *load, const UINT32 *regions, const UINT8 *fill)
{
	gx_cfg = cfg;

	nGxType = cfg->type;
	nTileBpp = cfg->tile_bpp;
	nTileRomLen = regions[2];
	nTileCount = nTileRomLen / ((cfg->tile_big ? 8 : 16) * cfg->tile_bpp);
	nTileReadbackBpp = cfg->readback_bpp;
	nSpriteBpp = cfg->sprite_bpp;
	nSpriteRomLen = regions[3];
	nSndRomLen = regions[4];
	nPsacRomLen[0] = regions[6];
	nPsacRomLen[1] = regions[7];
	has_esc = (cfg->flags & GXF_ESC) ? 1 : 0;
	spritebank_enable = has_esc;
	is_le2 = (cfg->flags & GXF_LE2GUN) ? 1 : 0;
	is_racinfrc = ((cfg->flags & GXF_ADC) && !(cfg->flags & GXF_GOLF)) ? 1 : 0;
	has_nv = 0;

	if (has_esc) esc_configure(cfg->esc_key, cfg->esc_cfg, cfg->esc_xor, cfg->esc_lanes);

	switch (nSpriteBpp) {
		case 4: nSpriteCount = nSpriteRomLen / (16*16/2); break;
		case 5: nSpriteCount = ((nSpriteRomLen / 0x100000) / 5) * 0x400000 / 128; break;
		case 6: nSpriteCount = nSpriteRomLen / (16*16*6/8); break;
		case 8: nSpriteCount = nSpriteRomLen / (16*16); break;
	}
	nSpriteTotal = nSpriteCount;
	{ // round up to a power of 2 (unused slots stay blank)
		INT32 p = 1; while (p < nSpriteCount) p <<= 1;
		nSpriteCount = p;
	}

	BurnAllocMemIndex();

	{
		// bios
		if (cfg->flags & GXF_NOBIOS) {
			memset (Drv020ROM, 0, 0x20000);
		} else {
			if (BurnLoadRom(Drv020ROM, 0x80, 1)) return 1;
		}

		if (GxLoadRoms(load, regions, fill)) return 1;
		if (has_nv == 0) memset (DrvEeprom, 0xff, 0x80);

		// the sound roms are mirrored in the 054539s' 4MB space
		if (nSndRomLen) for (INT32 i = nSndRomLen; i < 0x400000; i++) DrvSndROM[i] = DrvSndROM[i % nSndRomLen];

		BurnByteswap(Drv020ROM, 0x800000);
		BurnByteswap(Drv68KROM, 0x040000);

		if (cfg->flags & GXF_TKMMPZDM) {
			// HACK the copyright screen disables planes B,C,D and doesn't restore them
			Drv020ROM[0x2043c7 ^ 1] &= ~0x01;	// fix checksum
			Drv020ROM[0x21cba9 ^ 1] |= 0x0e;	// enable plane B,C,D
		}

		DecodeTiles();
		DecodeSprites();
		if (nGxType == 1) DecodeType1Psac();
	}

	SekInit(0, 0x68EC020);
	SekOpen(0);
	SekMapMemory(Drv020ROM,			0x000000, 0x7fffff, MAP_ROM);
	SekMapMemory(Drv020RAM,			0xc00000, 0xc1ffff, MAP_RAM);
	SekMapMemory(DrvSprRAM,			0xd20000, 0xd23fff, MAP_RAM);
	if (nGxType >= 3) {
		SekMapMemory(DrvT34RAM,		0xd90000, 0xd97fff, MAP_RAM);
		SekMapMemory((UINT8*)DrvRozCtrl, 0xe00000, 0xe003ff, MAP_RAM); // 0x20 bytes used
		SekMapMemory((UINT8*)DrvRozLine, 0xe60000, 0xe60fff, MAP_RAM);
		SekMapMemory(DrvPalRAM,		0xe80000, 0xe87fff, MAP_RAM); // main monitor palette
		SekMapMemory(DrvPalRAM2,	0xea0000, 0xea7fff, MAP_RAM); // sub monitor palette
		if (nGxType == 4)
			SekMapMemory(DrvPsacRAM,	0xf00000, 0xf07fff, MAP_RAM); // PSAC2 tilemap
	} else {
		SekMapMemory(DrvPalRAM,		0xd90000, 0xd97fff, MAP_ROM); // writes via handler
	}
	if (nGxType == 1) {
		SekMapMemory(DrvLanRAM,		0xdc0000, 0xdc1fff, MAP_RAM);
		SekMapMemory(DrvPsacRAM,	0xec0000, 0xedffff, MAP_RAM);
		SekMapMemory(DrvPsac4LRAM,	0xf80000, 0xf80fff, MAP_RAM);
	}
	SekSetWriteLongHandler(0,		gx_main_write_long);
	SekSetWriteWordHandler(0,		gx_main_write_word);
	SekSetWriteByteHandler(0,		gx_main_write_byte);
	SekSetReadLongHandler(0,		gx_main_read_long);
	SekSetReadWordHandler(0,		gx_main_read_word);
	SekSetReadByteHandler(0,		gx_main_read_byte);
	SekClose();

	SekInit(1, 0x68000);
	SekOpen(1);
	SekMapMemory(Drv68KROM,			0x000000, 0x03ffff, MAP_ROM);
	SekMapMemory(Drv68KRAM,			0x100000, 0x10ffff, MAP_RAM);
	SekSetWriteWordHandler(0,		gx_sound_write_word);
	SekSetWriteByteHandler(0,		gx_sound_write_byte);
	SekSetReadWordHandler(0,		gx_sound_read_word);
	SekSetReadByteHandler(0,		gx_sound_read_byte);
	SekClose();

	EEPROMInit(&eeprom_interface_93C46);

	K054539Init(0, 18432000, DrvSndROM, 0x400000);
	K054539SetRoute(0, BURN_SND_K054539_ROUTE_1, 1.00, BURN_SND_ROUTE_LEFT);
	K054539SetRoute(0, BURN_SND_K054539_ROUTE_2, 1.00, BURN_SND_ROUTE_RIGHT);
	K054539SetIRQCallback(0, k054539_timer_cb);
	if (is_racinfrc) {
		bprintf(0, _T("setting gain for voice channel.\n"));
		K054539_set_gain(0, 6, 2.0);
	}

	K054539Init(1, 18432000, DrvSndROM, 0x400000);
	K054539SetRoute(1, BURN_SND_K054539_ROUTE_1, 1.00, BURN_SND_ROUTE_LEFT);
	K054539SetRoute(1, BURN_SND_K054539_ROUTE_2, 1.00, BURN_SND_ROUTE_RIGHT);

	dasp = new tms57002_device();
	dasp->set_data_memory(DrvDaspRAM, 0x40000);
	gxfx = (GxFx*)BurnMalloc(sizeof(GxFx));
	gx_fx_init();
	dasp_in = (INT16*)BurnMalloc(DASP_FIFO * 4 * sizeof(INT16));
	dasp_out = (INT16*)BurnMalloc(DASP_FIFO * 2 * sizeof(INT16));
	dasp_chip[0] = (INT16*)BurnMalloc(4096 * 2 * sizeof(INT16));
	dasp_chip[1] = (INT16*)BurnMalloc(4096 * 2 * sizeof(INT16));

	GenericTilesInit();

	gx_video_init();

	if (nGxType == 1) {
		t1_height_bmp = (UINT16*)BurnMalloc(512 * 512 * sizeof(UINT16));
		t1_color_bmp  = (UINT16*)BurnMalloc(512 * 512 * sizeof(UINT16));
		t1_terrain    = (UINT16*)BurnMalloc(gx_w * gx_h * sizeof(UINT16));
		t1_terrain_pri = (UINT8*)BurnMalloc(gx_w * gx_h);
	}

	if (is_le2) BurnGunInit(2, true);
	if (is_racinfrc) BurnShiftInitDefault();

	if (nGxType == 1) {
		gx_total_lines = 289;
		gx_vblank_line = 256;
		gx_refresh = 8000000.0 / (512 * 289);
	} else if (nGxType >= 3) {
		gx_total_lines = 264;
		gx_vblank_line = 224;
		gx_refresh = 8000000.0 / (512 * 264);
	} else if (cfg->pixclk == 8) {
		gx_total_lines = 264;
		gx_vblank_line = 225;
		gx_refresh = 8000000.0 / (512 * 264);
	} else {
		gx_total_lines = 264;
		gx_vblank_line = 225;
		gx_refresh = 6000000.0 / (384 * 264);
	}
	BurnSetRefreshRate(gx_refresh);


	if (cfg->flags & GXF_TKMMPZDM) {
		// boost voice (chip 1 channel 3-7)
		for (INT32 i = 3; i <= 7; i++) K054539_set_gain(1, i, 2.0);
	}
	if (cfg->flags & GXF_DRAGOON) {
		// soften percussions (chip 1 channel 0-3), boost voice (chip 1 channel 4-7)
		for (INT32 i = 0; i <= 3; i++) {
			K054539_set_gain(1, i, 0.8);
			K054539_set_gain(1, i + 4, 2.0);
		}
	}
	if (cfg->flags & GXF_SOCCERSS) {
		// boost voice
		K054539_set_gain(1, 4, 3.0);
	}
	if (cfg->flags & GXF_VSNETSCR) {
		K054539SetRoute(0, BURN_SND_K054539_ROUTE_1, 1.00, BURN_SND_ROUTE_LEFT);
		K054539SetRoute(0, BURN_SND_K054539_ROUTE_2, 1.00, BURN_SND_ROUTE_RIGHT);
		K054539SetRoute(1, BURN_SND_K054539_ROUTE_1, 0.40, BURN_SND_ROUTE_LEFT);
		K054539SetRoute(1, BURN_SND_K054539_ROUTE_2, 0.40, BURN_SND_ROUTE_RIGHT);
	}

	DrvDoReset();

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	gx_video_exit();

	SekExit();

	EEPROMExit();

	K054539Exit();

	delete dasp;
	dasp = NULL;
	BurnFree(gxfx);
	BurnFree(dasp_in);
	BurnFree(dasp_out);
	BurnFree(dasp_chip[0]);
	BurnFree(dasp_chip[1]);

	if (is_le2) BurnGunExit();
	if (is_racinfrc) BurnShiftExit();

	BurnFree(t1_height_bmp);
	BurnFree(t1_color_bmp);
	BurnFree(t1_terrain);
	BurnFree(t1_terrain_pri);

	BurnFreeMemIndex();

	nGxType = 2;
	has_esc = 0;
	is_le2 = 0;
	is_racinfrc = 0;
	spritebank_enable = 0;

	return 0;
}

static void DrvPaletteUpdate(UINT8 *ram)
{
	UINT16 *pal = (UINT16*)ram;

	if (nGxType == 3)
	{
		// type 3: 15-bit colors, two per dword
		for (INT32 i = 0; i < 0x2000; i++)
		{
			UINT16 d = BURN_ENDIAN_SWAP_INT16(pal[i]);
			UINT8 r = (d >>  0) & 0x1f;
			UINT8 g = (d >>  5) & 0x1f;
			UINT8 b = (d >> 10) & 0x1f;
			r = (r << 3) | (r >> 2);
			g = (g << 3) | (g >> 2);
			b = (b << 3) | (b >> 2);
			DrvPalette[i] = (r << 16) | (g << 8) | b;
		}
		return;
	}

	for (INT32 i = 0; i < 0x2000; i++)
	{
		DrvPalette[i] = ((BURN_ENDIAN_SWAP_INT16(pal[i * 2 + 0]) & 0xff) << 16) | BURN_ENDIAN_SWAP_INT16(pal[i * 2 + 1]);
	}
}

static void gx_copy_to_burndraw()
{
	UINT32 *src = gx_bitmap;
	INT32 n = nScreenWidth * nScreenHeight;

	if (gx_dual && gx_one_screen)
	{
		// one monitor: the game sends the same picture to both, show the left (main) one
		src = gx_screens[0];
	}
	else if (gx_dual)
	{
		// the two monitors, side by side
		src = gx_dual_out;
		for (INT32 y = 0; y < gx_h; y++) {
			memcpy (src + y * gx_full_w,        gx_screens[0] + y * gx_w, gx_w * sizeof(UINT32));
			memcpy (src + y * gx_full_w + gx_w, gx_screens[1] + y * gx_w, gx_w * sizeof(UINT32));
		}
	}

	switch (nBurnBpp)
	{
		case 4:
			memcpy (pBurnDraw, src, n * sizeof(UINT32));
		break;

		case 3:
		{
			UINT8 *dst = pBurnDraw;
			for (INT32 i = 0; i < n; i++, dst += 3) {
				dst[0] = src[i];
				dst[1] = src[i] >> 8;
				dst[2] = src[i] >> 16;
			}
		}
		break;

		case 2:
		{
			UINT16 *dst = (UINT16*)pBurnDraw;
			for (INT32 i = 0; i < n; i++) {
				dst[i] = BurnHighCol((src[i] >> 16) & 0xff, (src[i] >> 8) & 0xff, src[i] & 0xff, 0);
			}
		}
		break;
	}
}

static INT32 DrvDraw()
{
	if (gx_dual)
	{
		// the board renders one monitor per frame, the video gets demuxed by a board on the jamma
		// connector: the left (main) monitor on odd frames, the right (sub) one on even frames
		gx_bitmap = gx_screens[gx_cur_frame ? 0 : 1];
		DrvPaletteUpdate(gx_cur_frame ? DrvPalRAM : DrvPalRAM2);
	}
	else
	{
		DrvPaletteUpdate(DrvPalRAM);
	}
	gx_build_pens();

	if (nGxType == 1) type1_draw_terrain();

	gx_mixer();

	if (gx_cfg->flags & GXF_FLIPY) { // le2 u/j: ORIENTATION_FLIP_Y
		for (INT32 y = 0; y < nScreenHeight / 2; y++) {
			UINT32 *a = gx_bitmap + y * nScreenWidth;
			UINT32 *b = gx_bitmap + (nScreenHeight - 1 - y) * nScreenWidth;
			for (INT32 x = 0; x < nScreenWidth; x++) {
				UINT32 t = a[x]; a[x] = b[x]; b[x] = t;
			}
		}
	}

	gx_copy_to_burndraw();

	if (is_le2) BurnGunDrawTargets();
	if (is_racinfrc) BurnShiftRender();

	return 0;
}

static void dmastart()
{
	// raise the DMA busy flag
	gx_rdport1_3 |= 2;

	// GX object DMA timings: 6/12Mhz dotclock 42.7us(clear) + 341.3us(transfer), 8Mhz: 32us + 256us
	// type 4 (rushhero, rungun2, vsnetscr, slamdnk2)
	double us = (nGxType == 4) ? 64 : ((gx_wrport2 & 1) ? (256 + 32) : (342 + 42));
	dma_lines_left = (INT32)(us / (1000000.0 / gx_refresh / gx_total_lines) + 0.5);
}

static void dmaend()
{
	// DMA busy flag must be cleared before triggering IRQ 3
	gx_rdport1_3 &= ~2;

	// IRQ 3 is the "object DMA end" IRQ also happens during vblank
	if ((gx_wrport1_1 & 0x84) == 0x84 || ((gx_syncen & 4) && (gx_wrport1_1 & 0x80)))
	{
		gx_syncen &= ~4;
		gx_rdport1_3 &= ~0x80; // lower OBJINT-REQ flag
		SekSetIRQLine(3, CPU_IRQSTATUS_HOLD);
	}
}

static void vblank_irq()
{
	if (gx_syncen & 0x20)
	{
		gx_syncen &= ~0x20;

		if ((gx_wrport1_1 & 0x81) == 0x81 || ((gx_syncen & 1) && (gx_wrport1_1 & 0x80)))
		{
			gx_syncen &= ~1;
			SekSetIRQLine(1, CPU_IRQSTATUS_HOLD);
		}
	}

	dmastart();
}

static void type4_vblank_irq() // konamigx_type4_scanline (line 240)
{
	gx_syncen &= ~0x20;

	if ((gx_wrport1_1 & 0x81) == 0x81 || ((gx_syncen & 1) && (gx_wrport1_1 & 0x80)))
	{
		gx_syncen &= ~1;
		SekSetIRQLine(1, CPU_IRQSTATUS_HOLD);
	}

	dmastart();
}

static void hblank_irq()
{
	if (gx_syncen & 0x40)
	{
		gx_syncen &= ~0x40;

		if ((gx_wrport1_1 & 0x82) == 0x82 || ((gx_syncen & 2) && (gx_wrport1_1 & 0x80)))
		{
			gx_syncen &= ~2;
			SekSetIRQLine(2, CPU_IRQSTATUS_HOLD);
		}
	}
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset();
	}
#if 0
	{ // gainfinder 5000
		extern int counter;
		for (int i = 0; i < 8; i++) {
			K054539_set_gain(0, i, 0.0);
			K054539_set_gain(1, i, 0.0);
		}
		bprintf(0, _T("snd chip %x, channel %x\n"),(counter>7) ? 1 : 0, counter&7);
		K054539_set_gain((counter>7) ? 1 : 0, counter&7, 1.0);
	}
#endif

	{
		INT32 hle = (DrvDips[1] & 0x80) ? 1 : 0;
		if (hle && !dasp_hle) dasp_take_updates();
		dasp_hle = hle;
	}

	{
		memset (DrvInputs, 0xff, sizeof(DrvInputs));

		if (is_le2) {
			if (DrvReload[0]) DrvJoy1[4] = 1;
			if (DrvReload[1]) DrvJoy2[4] = 1;
		}

		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
			DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
			DrvInputs[3] ^= (DrvJoy4[i] & 1) << i;
			DrvInputs[4] ^= (DrvJoy5[i] & 1) << i;
			DrvInputs[5] ^= (DrvJoy6[i] & 1) << i;
		}

		if (is_le2) {
			// triggers live in the service port, p1 b1 (d5c000) is unused
			DrvInputs[3] &= ~((DrvJoy1[4]) ? 0x04 : 0);
			DrvInputs[0] |= 0x10;
			DrvInputs[1] |= 0x10;

			BurnGunMakeInputs(0, DrvGun0, DrvGun1);
			BurnGunMakeInputs(1, DrvGun2, DrvGun3);
		}

		if (is_racinfrc) {
			// 0x0400xxxx gear (toggle), 0x0800xxxx brake, p2 b1 = "calibration skip?"
			INT32 gear_state = BurnShiftInputCheckToggle(DrvJoy1[2]);

			DrvInputs[0] = 0xff & ~((gear_state ? 0x04 : 0) | (DrvJoy1[3] ? 0x08 : 0));
			DrvInputs[1] = 0xff & ~(DrvJoy2[4] ? 0x10 : 0);

			analog_steer = ProcessAnalog(DrvAnalogPort0, 1, INPUT_DEADZONE, 0x38, 0xc8);
			// reads back inverted: idle 0xff -> 0x00, floored 0x98 -> 0x67 (service mode: min 00-10, max 58-68)
			analog_gas = ProcessAnalog(DrvAnalogPort1, 1, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x98, 0xff);
		}

		if (gx_cfg->flags & GXF_GOLF) {
			// golfing greats 2: pedals (reversed), open golf: unused (reads 0xff)
			analog_steer = 0xff - ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
			analog_gas   = 0xff - ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
		}

		// d5a002: coin1, coin2, coin3, coin4, service1, service2, -, - (gokuparo-based ports read bit 7 active high)
		if (gx_cfg->flags & GXF_SYS7HI) DrvInputs[2] &= 0x7f;
	}

	SekNewFrame();
	timerNewFrame();

	INT32 nInterleave = gx_total_lines;
	INT32 nCyclesTotal[3] = { (INT32)(24000000 / gx_refresh), (INT32)(8000000 / gx_refresh), (INT32)(18432000 / gx_refresh) };
	INT32 nCyclesDone[3] = { nExtraCycles[0], nExtraCycles[1], nExtraCycles[2] };

	SekOpen(0);

	// The 68020 instruction cache is disabled during POST (enabled via CACR when it's done), and
	// every opcode fetch then goes out to the slow program ROMs.  Without that slowdown the POST's
	// sound-cpu handshake times out, so run slower while the cache is off.
	if ((m68k_get_reg(NULL, M68K_REG_CACR) & 1) == 0) {
		nCyclesTotal[0] = nCyclesTotal[0] * 2 / 3;
	}

	SekSetCyclesScanline(nCyclesTotal[0] / nInterleave);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		if (i == gx_vblank_line) {
			// draw at the start of vblank (drawing at the end of the frame makes le2's gfx flicker)
			if (gx_cfg->flags & GXF_OBJDMA) {
				// the 053246 draws the list it copies by dma at vblank, it only copies while DMAEN (OBJSET1 bit 4)
				// is set - with dma off it keeps drawing its last copy.  crazy cross turns dma off while it
				// builds its sprite lists.
				if (k46_regs[5] & 0x10) memcpy(DrvSprDma, DrvSprRAM, 0x2000);
			}

			if (gx_cfg->flags & GXF_SPRDELAY) {
				// rushhero builds each monitor's sprite list a picture ahead of the sprite banks (k053247
				// vrcbk) it sets for it, each monitor has to show the list from its previous picture, else
				// the player's sprite glitches every time it changes pose (in MAME too).
				UINT8 *next = DrvSprNext + (gx_cur_frame ? 0 : 0x2000);
				memcpy(DrvSprShow, next, 0x2000);
				memcpy(next, (gx_cfg->flags & GXF_OBJDMA) ? DrvSprDma : DrvSprRAM, 0x2000);
			}

			if (gx_cfg->flags & GXF_PSACHOLD) {
				// workaround: when the goal cam (sub monitor) switches on, the game rebuilds the whole psac2
				// tilemap one block per frame (ground fill first, then the pitch, thousands of tiles a step,
				// ending identical to what was there), which blanks the main monitor's pitch for ~12 frames.
				// the real board must keep the two apart somehow: here a large rewrite (1024+ tiles in a
				// frame) holds the old map on screen until 4 frames pass without another one (the rebuild
				// writes every other frame).  small updates, like the intro's bouncing ball (10-20 tiles a
				// frame), go straight through.
				INT32 changed = 0;
				if (memcmp(DrvPsacPrev, DrvPsacRAM, 0x8000)) {
					UINT16 *prev = (UINT16*)DrvPsacPrev, *ram = (UINT16*)DrvPsacRAM;
					for (INT32 t = 0; t < 0x4000; t++) changed += (prev[t] != ram[t]);
					memcpy(DrvPsacPrev, DrvPsacRAM, 0x8000);
				}

				INT32 released = 0;
				if (changed >= 0x400) {
					psac_still = 0;
				} else if (psac_still < 4) {
					released = (++psac_still == 4);
				}

				if (psac_still >= 4 && (changed || released)) {
					memcpy(DrvPsacShow, DrvPsacPrev, 0x8000);
				}
			}

			if (pBurnDraw) DrvDraw();

			vblank_irq();
			if (nGxType >= 3) type4_vblank_irq();
		}

		if (i == (48 - 16) && is_le2) hblank_irq();
		if (nGxType >= 3 && i < gx_vblank_line) hblank_irq(); // type 3/4: programmable, scanline resolution

		if (dma_lines_left >= 0) {
			if (dma_lines_left == 0) dmaend();
			dma_lines_left--;
		}

		INT32 nPrev = nCyclesDone[0];
		CPU_RUN(0, Sek);
		if (has_esc) esc_run(nCyclesDone[0] - nPrev);

		SekClose();

		SekOpen(1);
		if (sound_running && !(gx_cfg->flags & GXF_NOSOUND)) {
			CPU_RUN(1, Sek);
		} else {
			CPU_IDLE(1, Sek);
		}
		SekClose();

		dasp_run(i + 1, nInterleave);

		CPU_RUN(2, timer);

		SekOpen(0);
	}

	SekClose();

	nExtraCycles[0] = nCyclesDone[0] - nCyclesTotal[0];
	nExtraCycles[1] = nCyclesDone[1] - nCyclesTotal[1];

	if (dasp_busy > 0) dasp_busy--;
	nExtraCycles[2] = nCyclesDone[2] - nCyclesTotal[2];

	if (pBurnSoundOut) {
		memset(dasp_chip[0], 0, nBurnSoundLen * 2 * sizeof(INT16));
		memset(dasp_chip[1], 0, nBurnSoundLen * 2 * sizeof(INT16));
		K054539Update(0, dasp_chip[0], nBurnSoundLen);
		K054539Update(1, dasp_chip[1], nBurnSoundLen);

		for (INT32 i = 0; i < nBurnSoundLen * 2; i++) {
			pBurnSoundOut[i] = BURN_SND_CLIP(dasp_chip[0][i] + dasp_chip[1][i]);
		}
	}

	dasp_frame_end(pBurnSoundOut, pBurnSoundOut ? nBurnSoundLen : 0);

	if (gx_dual) gx_cur_frame ^= 1; // type 3/4: the video gets demuxed to the two monitors, 1 per frame.

	if (nGxType == 1) type1_vblank_latch(); // type 1: the psac4 origin

	return 0;
}

static INT32 DrvScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029740;
	}

	if (nAction & ACB_VOLATILE) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");

		SekScan(nAction);

		K054539Scan(nAction, pnMin);
		gx_video_scan();

		if (has_esc) esc_scan(nAction);
		if (is_le2) BurnGunScan();

		SCAN_VAR(gx_wrport1_0);
		SCAN_VAR(gx_wrport1_1);
		SCAN_VAR(gx_wrport2);
		SCAN_VAR(gx_rdport1_3);
		SCAN_VAR(gx_syncen);
		SCAN_VAR(tilebanks);
		SCAN_VAR(k053252_regs);
		SCAN_VAR(dma_lines_left);
		SCAN_VAR(sound_running);
		SCAN_VAR(sound_ctrl);
		SCAN_VAR(k056800_host_to_snd);
		SCAN_VAR(k056800_snd_to_host);
		SCAN_VAR(k056800_int_pending);
		SCAN_VAR(k056800_int_enabled);
		SCAN_VAR(dasp_pc0);
		SCAN_VAR(dasp_busy);

		dasp->scan(nAction);
		SCAN_VAR(dasp_held);
		SCAN_VAR(dasp_in_len);
		SCAN_VAR(dasp_pos);
		SCAN_VAR(dasp_frac);
		ScanVar(dasp_in, DASP_FIFO * 4 * sizeof(INT16), "DASP input");
		ScanVar(dasp_out, DASP_FIFO * 2 * sizeof(INT16), "DASP output");
		ScanVar(gxfx, sizeof(GxFx), "DASP effects (HLE)");
		SCAN_VAR(last_prot_op);
		SCAN_VAR(last_prot_clk);
		SCAN_VAR(last_prot_param);
		SCAN_VAR(fantjour_dma);
		SCAN_VAR(type1_bank);
		SCAN_VAR(type1_yorigin);
		SCAN_VAR(type1_yorigin_valid);
		SCAN_VAR(type1_yorigin_pend);
		SCAN_VAR(type1_pend_valid);
		SCAN_VAR(DrvRozCtrlLatch);
		SCAN_VAR(DrvRozCtrlPend);
		SCAN_VAR(adc_cs); SCAN_VAR(adc_clk); SCAN_VAR(adc_di); SCAN_VAR(adc_do); SCAN_VAR(adc_state);
		SCAN_VAR(adc_bit); SCAN_VAR(adc_sgl); SCAN_VAR(adc_odd); SCAN_VAR(adc_sel1); SCAN_VAR(adc_output);
		if (is_racinfrc) BurnShiftScan(nAction);
		SCAN_VAR(nExtraCycles);
	}

	if ((nAction & ACB_WRITE) && (gx_cfg->flags & GXF_OBJDMA)) {
		// not in the state: show the loaded sprite list
		memcpy(DrvSprDma, DrvSprRAM, 0x2000);
	}

	if ((nAction & ACB_WRITE) && (gx_cfg->flags & GXF_PSACHOLD)) {
		// not in the state: show the loaded psac2 tilemap
		memcpy(DrvPsacShow, DrvPsacRAM, 0x8000);
		memcpy(DrvPsacPrev, DrvPsacRAM, 0x8000);
		psac_still = 4;
	}

	EEPROMScan(nAction, pnMin);

	return 0;
}

// game configurations
//	type, tile bpp, big, sprite bpp, sprite dx, dy, ccu x, y, layer dx, dy, primode, readback, pixclk, flags, esc key, cfg, xor, lanes
static const GxConfig cfg_le2      = { 2, 8, 1, 8, -46, -23, 24, 16, 0,   0, -1, 5, 6, GXF_LE2GUN, 0, 0, 0, { 0 }, NULL, 0, 0 };
static const GxConfig cfg_le2flip  = { 2, 8, 1, 8, -46, -23, 24, 16, 0,   0, -1, 5, 6, GXF_LE2GUN | GXF_FLIPY, 0, 0, 0, { 0 }, NULL, 0, 0 };
static const GxConfig cfg_racinfrc = { 1, 6, 0, 5, -53, -34, 32,  0, 1, -16,  0, 6, 8, GXF_ADC, 0, 0, 0, { 0 }, NULL, 0, 0 };
static const GxConfig cfg_opengolf = { 1, 5, 0, 6, -53, -23, 40, 16, 1,   0,  0, 5, 8, GXF_ADC | GXF_GOLF, 0, 0, 0, { 0 }, NULL, 0, 0 };
static const GxConfig cfg_sexyparoebl = { 2, 5, 0, 5, -42, -23, 24, 16, 0, 0, 0, 5, 6, GXF_SYS7HI | GXF_NOSOUND | GXF_NOBIOS, 0, 0, 0, { 0 }, NULL, 0, 0 };

static const INT32 layer_offs_type3[4] = { -52, -48, -48, -48 };
static const INT32 layer_offs_type4[4] = { -27, -25, -24, -22 };
static const INT32 layer_offs_sd2[4]   = { -29, -27, -26, -24 };
static const GxConfig cfg_soccerss = { 3, 6, 0, 6, -132, -23, 0, 16, 0,  0, 0, 6, 6, GXF_SOCCERSS | GXF_NOLAYERASSOC | GXF_SCREENDIP, 0, 0, 0, { 0 }, layer_offs_type3, -30,  1 };
static const GxConfig cfg_rushhero = { 4, 8, 0, 6,  -79, -24, 0, 16, 0,  0, 0, 5, 8, GXF_TYPE4PROT | GXF_SPRDELAY | GXF_SCREENDIP, 0, 0, 0, { 0 }, layer_offs_type4, -36,  1 };
static const GxConfig cfg_vsnetscr = { 4, 8, 0, 6, -132, -23, 0, 16, 0,  0, 0, 5, 8, GXF_VSNETSCR | GXF_TYPE4PROT | GXF_NOLAYERASSOC | GXF_PSACHOLD | GXF_SPRDELAY | GXF_SCREENDIP, 0, 0, 0, { 0 }, layer_offs_type3, -30,  0 };
static const GxConfig cfg_rungun2  = { 4, 8, 0, 6,  -81, -23, 0, 16, 0, -1, 0, 5, 8, GXF_TYPE4PROT | GXF_ROZNOWRAP | GXF_SPRDELAY | GXF_SCREENDIP, 0, 0, 0, { 0 }, layer_offs_sd2, -36, -1 };
static const GxConfig cfg_winspike = { 2, 8, 0, 8, -53, -23, 39, 16, 0,   0,  0, 8, 8, GXF_TYPE4PROT | GXF_NOLAYERASSOC, 0, 0, 0, { 0 }, NULL, 0, 0 };

static const GxConfig cfg_gokuparo = { 2, 5, 0, 5, -46, -23, 24, 16, 0, 0, 0, 5, 6, GXF_ESC | GXF_SYS7HI,
	0x8d8c, 0x3, 0x2c3ea1c4, { 15, 11, 13, 14, 9, 3, 0, 7, 6, 1, 8, 5, 12, 10, 4, 2 }, NULL, 0, 0 };
static const GxConfig cfg_fantjour = { 2, 5, 0, 5, -46, -23, 24, 16, 0, 0, 0, 5, 6, GXF_ESC | GXF_SYS7HI | GXF_FANTJOUR,
	0x8d8c, 0x3, 0x2c3ea1c4, { 15, 11, 13, 14, 9, 3, 0, 7, 6, 1, 8, 5, 12, 10, 4, 2 }, NULL, 0, 0 };
static const GxConfig cfg_puzldama = { 2, 5, 0, 5, -46, -23, 24, 16, 0, 0, 5, 5, 6, GXF_ESC | GXF_SYS7HI | GXF_SPRDELAY | GXF_OBJDMA,
	0x5d32, 0x3, 0x91c2c6fb, { 11, 8, 12, 9, 4, 2, 5, 6, 10, 3, 7, 13, 14, 0, 1, 15 }, NULL, 0, 0 };
static const GxConfig cfg_tbyahhoo = { 2, 5, 0, 5, -46, -23, 24, 16, 0, 0, 0, 5, 6, GXF_ESC | GXF_SYS7HI,
	0x0424, 0xa, 0xde78b8ae, { 15, 4, 12, 2, 3, 13, 11, 1, 5, 8, 10, 0, 6, 14, 7, 9 }, NULL, 0, 0 };
static const GxConfig cfg_sexyparo = { 2, 5, 0, 5, -46, -23, 24, 16, 0, 0, 0, 5, 6, GXF_ESC | GXF_SYS7HI,
	0x896a, 0xe, 0x1886ae1d, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }, NULL, 0, 0 };
static const GxConfig cfg_daiskiss = { 2, 5, 0, 5, -46, -23, 24, 16, 0, 0, 4, 5, 6, GXF_ESC | GXF_SYS7HI,
	0x89ee, 0xd, 0x39556cc0, { 9, 12, 1, 0, 6, 10, 3, 15, 7, 14, 2, 13, 4, 5, 8, 11 }, NULL, 0, 0 };
static const GxConfig cfg_dragoon  = { 2, 5, 1, 4, -53, -23, 40, 16, 1, 0, 0, 5, 8, GXF_ESC | GXF_SYS7HI | GXF_DRAGOON,
	0x5963, 0xb, 0x049db8e5, { 4, 7, 9, 3, 14, 8, 6, 13, 5, 0, 15, 1, 11, 12, 2, 10 }, NULL, 0, 0 };
static const GxConfig cfg_tkmmpzdm = { 2, 6, 0, 5, -46, -23, 24, 16, 0, 0, 5, 6, 6, GXF_ESC | GXF_SYS7HI | GXF_TKMMPZDM,
	0x4924, 0xc, 0x88600ef4, { 9, 14, 5, 1, 13, 2, 0, 6, 11, 15, 3, 7, 8, 10, 12, 4 }, NULL, 0, 0 };
static const GxConfig cfg_tokkae   = { 2, 6, 0, 5, -46, -23, 24, 16, 0, 0, 5, 6, 6, GXF_ESC | GXF_SYS7HI,
	0x9e8e, 0xb, 0x6bfbb5b9, { 12, 2, 6, 9, 13, 0, 5, 10, 8, 11, 3, 4, 14, 15, 7, 1 }, NULL, 0, 0 };
static const GxConfig cfg_salmndr2 = { 2, 6, 1, 6, -48, -23, 24, 16, 0, 0, 0, 6, 6, GXF_ESC | GXF_SYS7HI,
	0x1ec6, 0xa, 0xb3f135b3, { 7, 8, 2, 4, 10, 14, 15, 6, 9, 1, 0, 12, 3, 5, 13, 11 }, NULL, 0, 0 };

// System GX BIOS
static struct BurnRomInfo emptyRomDesc[] = {
	{ "",				0,			0,			0 },
};

static struct BurnRomInfo konamigxRomDesc[] = {
	{ "300a01.34k",		0x020000, 0xd5fa95f5, BRF_BIOS | BRF_ESS | BRF_PRG }, // 0x80 - 68020 bios
};

STD_ROM_PICK(konamigx)
STD_ROM_FN(konamigx)

static INT32 KonamigxInit()
{
	return 1;
}

struct BurnDriver BurnDrvKonamigx = {
	"konamigx", NULL, NULL, NULL, "1994",
	"System GX\0", "BIOS only", "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_KONAMI_68K_ONLY, GBF_BIOS, 0,
	NULL, konamigxRomInfo, konamigxRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	KonamigxInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};


// Racin' Force (ver EAC)

static struct BurnRomInfo racinfrcRomDesc[] = {
	{ "250eac02.34n",   0x080000, 0xdf2a48c0, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "250eac03.31n",   0x080000, 0x6da86a4d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "250a04.34s",     0x200000, 0x45e4d43c, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "250a05.31s",     0x200000, 0xa235af3e, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "250a06.8p",      0x020000, 0x2d0a3ff1, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "250a07.6p",      0x020000, 0x612b670a, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "250a15.19y",     0x100000, 0x60abc472, 3 | BRF_GRA           }, //  6 tiles
	{ "250a14.21y",     0x080000, 0xd14abf98, 3 | BRF_GRA           }, //  7
	{ "250a12.26y",     0x200000, 0xe4ca3cff, 4 | BRF_GRA           }, //  8 sprites
	{ "250a10.31y",     0x200000, 0x75c02d12, 4 | BRF_GRA           }, //  9
	{ "250a13.24y",     0x200000, 0x7aeef929, 4 | BRF_GRA           }, // 10
	{ "250a11.28y",     0x200000, 0xdfbce309, 4 | BRF_GRA           }, // 11
	{ "250a08.36y",     0x200000, 0x25ff6414, 4 | BRF_GRA           }, // 12
	{ "250a20.10d",     0x100000, 0x26a2fcaf, 7 | BRF_GRA           }, // 13 PSAC CROM
	{ "250a21.7d",      0x100000, 0x370d7771, 7 | BRF_GRA           }, // 14
	{ "250a22.5d",      0x100000, 0xc66a7775, 7 | BRF_GRA           }, // 15
	{ "250a24.10h",     0x100000, 0xa14547da, 8 | BRF_GRA           }, // 16 PSAC HROM
	{ "250a25.7h",      0x100000, 0x58310501, 8 | BRF_GRA           }, // 17
	{ "250a26.5h",      0x100000, 0xf72e4cbe, 8 | BRF_GRA           }, // 18
	{ "250a17.14y",     0x200000, 0xadefa079, 5 | BRF_SND           }, // 19 k054539 samples
	{ "250a18.12y",     0x200000, 0x8014a2eb, 5 | BRF_SND           }, // 20
	{ "racinfrc.nv",    0x000080, 0xdc88c693, 6 | BRF_OPT           }, // 21 default eeprom
};

STDROMPICKEXT(racinfrc, racinfrc, konamigx)
STD_ROM_FN(racinfrc)

static const GxLoad racinfrcLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 2, 2, 0 },
	{ 3, 0x400002, 2, 2, 0 },
	{ 3, 0x800000, 0, 0, 0 },
	{ 6, 0x000000, 1, 2, 0 },
	{ 6, 0x000001, 1, 2, 0 },
	{ 6, 0x000002, 1, 2, 0 },
	{ 7, 0x000000, 1, 2, 0 },
	{ 7, 0x000001, 1, 2, 0 },
	{ 7, 0x000002, 1, 2, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 racinfrcRegions[8] = { 0x800000, 0x40000, 0x300000, 0xa00000, 0x400000, 0x80, 0x300000, 0x300000 };
static const UINT8 racinfrcFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 RacinfrcInit()
{
	return GxInit(&cfg_racinfrc, racinfrcLoad, racinfrcRegions, racinfrcFill);
}

struct BurnDriver BurnDrvRacinfrc = {
	"racinfrc", NULL, "konamigx", NULL, "1994",
	"Racin' Force (ver EAC)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_KONAMI_68K_ONLY, GBF_RACING, 0,
	NULL, racinfrcRomInfo, racinfrcRomName, NULL, NULL, NULL, NULL, RacinfrcInputInfo, RacinfrcDIPInfo,
	RacinfrcInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 256, 4, 3
};

// Racin' Force (ver UAB)

static struct BurnRomInfo racinfrcuRomDesc[] = {
	{ "250uab02.34n",   0x080000, 0x315040c6, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "250uab03.31n",   0x080000, 0x171134ab, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "250a04.34s",     0x200000, 0x45e4d43c, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "250a05.31s",     0x200000, 0xa235af3e, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "250a06.8p",      0x020000, 0x2d0a3ff1, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "250a07.6p",      0x020000, 0x612b670a, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "250a15.19y",     0x100000, 0x60abc472, 3 | BRF_GRA           }, //  6 tiles
	{ "250a14.21y",     0x080000, 0xd14abf98, 3 | BRF_GRA           }, //  7
	{ "250a12.26y",     0x200000, 0xe4ca3cff, 4 | BRF_GRA           }, //  8 sprites
	{ "250a10.31y",     0x200000, 0x75c02d12, 4 | BRF_GRA           }, //  9
	{ "250a13.24y",     0x200000, 0x7aeef929, 4 | BRF_GRA           }, // 10
	{ "250a11.28y",     0x200000, 0xdfbce309, 4 | BRF_GRA           }, // 11
	{ "250a08.36y",     0x200000, 0x25ff6414, 4 | BRF_GRA           }, // 12
	{ "250a20.10d",     0x100000, 0x26a2fcaf, 7 | BRF_GRA           }, // 13 PSAC CROM
	{ "250a21.7d",      0x100000, 0x370d7771, 7 | BRF_GRA           }, // 14
	{ "250a22.5d",      0x100000, 0xc66a7775, 7 | BRF_GRA           }, // 15
	{ "250a24.10h",     0x100000, 0xa14547da, 8 | BRF_GRA           }, // 16 PSAC HROM
	{ "250a25.7h",      0x100000, 0x58310501, 8 | BRF_GRA           }, // 17
	{ "250a26.5h",      0x100000, 0xf72e4cbe, 8 | BRF_GRA           }, // 18
	{ "250a17.14y",     0x200000, 0xadefa079, 5 | BRF_SND           }, // 19 k054539 samples
	{ "250a18.12y",     0x200000, 0x8014a2eb, 5 | BRF_SND           }, // 20
	{ "racinfrcu.nv",   0x000080, 0x369e1a84, 6 | BRF_OPT           }, // 21 default eeprom
};

STDROMPICKEXT(racinfrcu, racinfrcu, konamigx)
STD_ROM_FN(racinfrcu)

static const GxLoad racinfrcuLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 2, 2, 0 },
	{ 3, 0x400002, 2, 2, 0 },
	{ 3, 0x800000, 0, 0, 0 },
	{ 6, 0x000000, 1, 2, 0 },
	{ 6, 0x000001, 1, 2, 0 },
	{ 6, 0x000002, 1, 2, 0 },
	{ 7, 0x000000, 1, 2, 0 },
	{ 7, 0x000001, 1, 2, 0 },
	{ 7, 0x000002, 1, 2, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 racinfrcuRegions[8] = { 0x800000, 0x40000, 0x300000, 0xa00000, 0x400000, 0x80, 0x300000, 0x300000 };
static const UINT8 racinfrcuFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 RacinfrcuInit()
{
	return GxInit(&cfg_racinfrc, racinfrcuLoad, racinfrcuRegions, racinfrcuFill);
}

struct BurnDriver BurnDrvRacinfrcu = {
	"racinfrcu", "racinfrc", "konamigx", NULL, "1994",
	"Racin' Force (ver UAB)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_KONAMI_68K_ONLY, GBF_RACING, 0,
	NULL, racinfrcuRomInfo, racinfrcuRomName, NULL, NULL, NULL, NULL, RacinfrcInputInfo, RacinfrcDIPInfo,
	RacinfrcuInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 256, 4, 3
};

// Lethal Enforcers II: Gun Fighters (ver EAA)

static struct BurnRomInfo le2RomDesc[] = {
	{ "312eaa05.26b",   0x020000, 0x875f6561, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "312eaa04.28b",   0x020000, 0xd5fb8d30, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "312eaa03.30b",   0x020000, 0xcfe07036, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "312eaa02.33b",   0x020000, 0x5094b965, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "312b06.9c",      0x020000, 0xa6f62539, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "312b07.7c",      0x020000, 0x1aa19c41, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "312a14.17h",     0x200000, 0xdc862f19, 3 | BRF_GRA           }, //  6 tiles
	{ "312a12.22h",     0x200000, 0x98c04ddd, 3 | BRF_GRA           }, //  7
	{ "312a15.15h",     0x200000, 0x516f2941, 3 | BRF_GRA           }, //  8
	{ "312a13.20h",     0x200000, 0x16e5fdaa, 3 | BRF_GRA           }, //  9
	{ "312a11.25g",     0x200000, 0x5f474357, 4 | BRF_GRA           }, // 10 sprites
	{ "312a10.28g",     0x200000, 0x3c570d04, 4 | BRF_GRA           }, // 11
	{ "312a09.30g",     0x200000, 0xb2c5d6d5, 4 | BRF_GRA           }, // 12
	{ "312a08.33g",     0x200000, 0x29015d56, 4 | BRF_GRA           }, // 13
	{ "312a17.9g",      0x200000, 0xed101448, 5 | BRF_SND           }, // 14 k054539 samples
	{ "312a18.7g",      0x100000, 0x5717abd7, 5 | BRF_SND           }, // 15
	{ "le2.nv",         0x000080, 0xfec3bc2e, 6 | BRF_OPT           }, // 16 default eeprom
};

STDROMPICKEXT(le2, le2, konamigx)
STD_ROM_FN(le2)

static const GxLoad le2Load[] = {
	{ 0, 0x200000, 1, 3, 0 },
	{ 0, 0x200001, 1, 3, 0 },
	{ 0, 0x200002, 1, 3, 0 },
	{ 0, 0x200003, 1, 3, 0 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 2, 0x400000, 1, 1, 0 },
	{ 2, 0x400001, 1, 1, 0 },
	{ 3, 0x000000, 2, 6, 0 },
	{ 3, 0x000002, 2, 6, 0 },
	{ 3, 0x000004, 2, 6, 0 },
	{ 3, 0x000006, 2, 6, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 le2Regions[8] = { 0x800000, 0x40000, 0x800000, 0x800000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 le2Fill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 Le2Init()
{
	return GxInit(&cfg_le2, le2Load, le2Regions, le2Fill);
}

struct BurnDriver BurnDrvLe2 = {
	"le2", NULL, "konamigx", NULL, "1994",
	"Lethal Enforcers II: Gun Fighters (ver EAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_SHOOT, 0,
	NULL, le2RomInfo, le2RomName, NULL, NULL, NULL, NULL, Le2InputInfo, Le2DIPInfo,
	Le2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Lethal Enforcers II: Gun Fighters (ver UAA)

static struct BurnRomInfo le2uRomDesc[] = {
	{ "312uaa05.26b",   0x020000, 0x973aa500, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "312uaa04.28b",   0x020000, 0xcba39552, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "312uaa03.30b",   0x020000, 0x20bc94e6, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "312uaa02.33b",   0x020000, 0x04f3bd9e, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "312a06.9c",      0x020000, 0xff6f2cd4, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "312a07.7c",      0x020000, 0x3d31e989, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "312a14.17h",     0x200000, 0xdc862f19, 3 | BRF_GRA           }, //  6 tiles
	{ "312a12.22h",     0x200000, 0x98c04ddd, 3 | BRF_GRA           }, //  7
	{ "312a15.15h",     0x200000, 0x516f2941, 3 | BRF_GRA           }, //  8
	{ "312a13.20h",     0x200000, 0x16e5fdaa, 3 | BRF_GRA           }, //  9
	{ "312a11.25g",     0x200000, 0x5f474357, 4 | BRF_GRA           }, // 10 sprites
	{ "312a10.28g",     0x200000, 0x3c570d04, 4 | BRF_GRA           }, // 11
	{ "312a09.30g",     0x200000, 0xb2c5d6d5, 4 | BRF_GRA           }, // 12
	{ "312a08.33g",     0x200000, 0x29015d56, 4 | BRF_GRA           }, // 13
	{ "312a17.9g",      0x200000, 0xed101448, 5 | BRF_SND           }, // 14 k054539 samples
	{ "312a18.7g",      0x100000, 0x5717abd7, 5 | BRF_SND           }, // 15
	{ "le2u.nv",        0x000080, 0xd46b3878, 6 | BRF_OPT           }, // 16 default eeprom
};

STDROMPICKEXT(le2u, le2u, konamigx)
STD_ROM_FN(le2u)

static const GxLoad le2uLoad[] = {
	{ 0, 0x200000, 1, 3, 0 },
	{ 0, 0x200001, 1, 3, 0 },
	{ 0, 0x200002, 1, 3, 0 },
	{ 0, 0x200003, 1, 3, 0 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 2, 0x400000, 1, 1, 0 },
	{ 2, 0x400001, 1, 1, 0 },
	{ 3, 0x000000, 2, 6, 0 },
	{ 3, 0x000002, 2, 6, 0 },
	{ 3, 0x000004, 2, 6, 0 },
	{ 3, 0x000006, 2, 6, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 le2uRegions[8] = { 0x800000, 0x40000, 0x800000, 0x800000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 le2uFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 Le2uInit()
{
	return GxInit(&cfg_le2flip, le2uLoad, le2uRegions, le2uFill);
}

struct BurnDriver BurnDrvLe2u = {
	"le2u", "le2", "konamigx", NULL, "1994",
	"Lethal Enforcers II: Gun Fighters (ver UAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_SHOOT, 0,
	NULL, le2uRomInfo, le2uRomName, NULL, NULL, NULL, NULL, Le2InputInfo, Le2uDIPInfo,
	Le2uInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Lethal Enforcers II: The Western (ver JAA)

static struct BurnRomInfo le2jRomDesc[] = {
	{ "312jaa05.26b",   0x020000, 0x7eaa6ce2, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "312jaa04.28b",   0x020000, 0xc3d19ddc, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "312jaa03.30b",   0x020000, 0x9ad95a7c, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "312jaa02.33b",   0x020000, 0xe971cb87, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "312b06.9c",      0x020000, 0xa6f62539, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "312b07.7c",      0x020000, 0x1aa19c41, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "312a14.17h",     0x200000, 0xdc862f19, 3 | BRF_GRA           }, //  6 tiles
	{ "312a12.22h",     0x200000, 0x98c04ddd, 3 | BRF_GRA           }, //  7
	{ "312a15.15h",     0x200000, 0x516f2941, 3 | BRF_GRA           }, //  8
	{ "312a13.20h",     0x200000, 0x16e5fdaa, 3 | BRF_GRA           }, //  9
	{ "312a11.25g",     0x200000, 0x5f474357, 4 | BRF_GRA           }, // 10 sprites
	{ "312a10.28g",     0x200000, 0x3c570d04, 4 | BRF_GRA           }, // 11
	{ "312a09.30g",     0x200000, 0xb2c5d6d5, 4 | BRF_GRA           }, // 12
	{ "312a08.33g",     0x200000, 0x29015d56, 4 | BRF_GRA           }, // 13
	{ "312a17.9g",      0x200000, 0xed101448, 5 | BRF_SND           }, // 14 k054539 samples
	{ "312a18.7g",      0x100000, 0x5717abd7, 5 | BRF_SND           }, // 15
	{ "le2j.nv",        0x000080, 0xf6790425, 6 | BRF_OPT           }, // 16 default eeprom
};

STDROMPICKEXT(le2j, le2j, konamigx)
STD_ROM_FN(le2j)

static const GxLoad le2jLoad[] = {
	{ 0, 0x200000, 1, 3, 0 },
	{ 0, 0x200001, 1, 3, 0 },
	{ 0, 0x200002, 1, 3, 0 },
	{ 0, 0x200003, 1, 3, 0 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 2, 0x400000, 1, 1, 0 },
	{ 2, 0x400001, 1, 1, 0 },
	{ 3, 0x000000, 2, 6, 0 },
	{ 3, 0x000002, 2, 6, 0 },
	{ 3, 0x000004, 2, 6, 0 },
	{ 3, 0x000006, 2, 6, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 le2jRegions[8] = { 0x800000, 0x40000, 0x800000, 0x800000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 le2jFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 Le2jInit()
{
	return GxInit(&cfg_le2flip, le2jLoad, le2jRegions, le2jFill);
}

struct BurnDriver BurnDrvLe2j = {
	"le2j", "le2", "konamigx", NULL, "1994",
	"Lethal Enforcers II: The Western (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_SHOOT, 0,
	NULL, le2jRomInfo, le2jRomName, NULL, NULL, NULL, NULL, Le2InputInfo, Le2jDIPInfo,
	Le2jInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Fantastic Journey (ver EAA)

static struct BurnRomInfo fantjourRomDesc[] = {
	{ "321eaa02.21b",   0x080000, 0xafaf9d17, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "321eaa04.27b",   0x080000, 0xb2cfe225, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "321b06.9c",      0x020000, 0xda810554, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "321b07.7c",      0x020000, 0xc47634c0, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "321b14.17h",     0x200000, 0x437d0057, 3 | BRF_GRA           }, //  4 tiles
	{ "321b12.13g",     0x080000, 0x5f9edfa0, 3 | BRF_GRA           }, //  5
	{ "321b11.25g",     0x200000, 0xc6e2e74d, 4 | BRF_GRA           }, //  6 sprites
	{ "321b10.28g",     0x200000, 0xea9f8c48, 4 | BRF_GRA           }, //  7
	{ "321b09.30g",     0x100000, 0x94add237, 4 | BRF_GRA           }, //  8
	{ "321b17.9g",      0x200000, 0xb3e8d5d8, 5 | BRF_SND           }, //  9 k054539 samples
	{ "321b18.7g",      0x200000, 0x2c561ad0, 5 | BRF_SND           }, // 10
	{ "fantjour.nv",    0x000080, 0x35b7d8e1, 6 | BRF_OPT           }, // 11 default eeprom
};

STDROMPICKEXT(fantjour, fantjour, konamigx)
STD_ROM_FN(fantjour)

static const GxLoad fantjourLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 fantjourRegions[8] = { 0x800000, 0x40000, 0x600000, 0x500000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 fantjourFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 FantjourInit()
{
	return GxInit(&cfg_fantjour, fantjourLoad, fantjourRegions, fantjourFill);
}

struct BurnDriver BurnDrvFantjour = {
	"fantjour", NULL, "konamigx", NULL, "1994",
	"Fantastic Journey (ver EAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_HORSHOOT, 0,
	NULL, fantjourRomInfo, fantjourRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	FantjourInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Fantastic Journey (ver AAA)

static struct BurnRomInfo fantjouraRomDesc[] = {
	{ "321aaa02.21b",   0x080000, 0x5efb62f8, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "321aaa04.27b",   0x080000, 0x507becce, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "321b06.9c",      0x020000, 0xda810554, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "321b07.7c",      0x020000, 0xc47634c0, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "321b14.17h",     0x200000, 0x437d0057, 3 | BRF_GRA           }, //  4 tiles
	{ "321b12.13g",     0x080000, 0x5f9edfa0, 3 | BRF_GRA           }, //  5
	{ "321b11.25g",     0x200000, 0xc6e2e74d, 4 | BRF_GRA           }, //  6 sprites
	{ "321b10.28g",     0x200000, 0xea9f8c48, 4 | BRF_GRA           }, //  7
	{ "321b09.30g",     0x100000, 0x94add237, 4 | BRF_GRA           }, //  8
	{ "321b17.9g",      0x200000, 0xb3e8d5d8, 5 | BRF_SND           }, //  9 k054539 samples
	{ "321b18.7g",      0x200000, 0x2c561ad0, 5 | BRF_SND           }, // 10
	{ "fantjoura.nv",   0x000080, 0xd13b1ec1, 6 | BRF_OPT           }, // 11 default eeprom
};

STDROMPICKEXT(fantjoura, fantjoura, konamigx)
STD_ROM_FN(fantjoura)

static const GxLoad fantjouraLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 fantjouraRegions[8] = { 0x800000, 0x40000, 0x600000, 0x500000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 fantjouraFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 FantjouraInit()
{
	return GxInit(&cfg_fantjour, fantjouraLoad, fantjouraRegions, fantjouraFill);
}

struct BurnDriver BurnDrvFantjoura = {
	"fantjoura", "fantjour", "konamigx", NULL, "1994",
	"Fantastic Journey (ver AAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_HORSHOOT, 0,
	NULL, fantjouraRomInfo, fantjouraRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	FantjouraInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Gokujou Parodius: Kako no Eikou o Motomete (ver JAD)

static struct BurnRomInfo gokuparoRomDesc[] = {
	{ "321jad02.21b",   0x080000, 0xc2e548c0, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "321jad04.27b",   0x080000, 0x916a7951, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "321b06.9c",      0x020000, 0xda810554, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "321b07.7c",      0x020000, 0xc47634c0, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "321b14.17h",     0x200000, 0x437d0057, 3 | BRF_GRA           }, //  4 tiles
	{ "321b12.13g",     0x080000, 0x5f9edfa0, 3 | BRF_GRA           }, //  5
	{ "321b11.25g",     0x200000, 0xc6e2e74d, 4 | BRF_GRA           }, //  6 sprites
	{ "321b10.28g",     0x200000, 0xea9f8c48, 4 | BRF_GRA           }, //  7
	{ "321b09.30g",     0x100000, 0x94add237, 4 | BRF_GRA           }, //  8
	{ "321b17.9g",      0x200000, 0xb3e8d5d8, 5 | BRF_SND           }, //  9 k054539 samples
	{ "321b18.7g",      0x200000, 0x2c561ad0, 5 | BRF_SND           }, // 10
	{ "gokuparo.nv",    0x000080, 0x15c0f2d9, 6 | BRF_OPT           }, // 11 default eeprom
};

STDROMPICKEXT(gokuparo, gokuparo, konamigx)
STD_ROM_FN(gokuparo)

static const GxLoad gokuparoLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 gokuparoRegions[8] = { 0x800000, 0x40000, 0x600000, 0x500000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 gokuparoFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 GokuparoInit()
{
	return GxInit(&cfg_gokuparo, gokuparoLoad, gokuparoRegions, gokuparoFill);
}

struct BurnDriver BurnDrvGokuparo = {
	"gokuparo", "fantjour", "konamigx", NULL, "1994",
	"Gokujou Parodius: Kako no Eikou o Motomete (ver JAD)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_HORSHOOT, 0,
	NULL, gokuparoRomInfo, gokuparoRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	GokuparoInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Crazy Cross (ver EAA)

static struct BurnRomInfo crzcrossRomDesc[] = {
	{ "315eaa02.31b",   0x080000, 0x9c0faa4b, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "315eaa04.27b",   0x080000, 0xc89dd3e5, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "315a06.9c",      0x020000, 0x06580a9f, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "315a07.7c",      0x020000, 0x431c58f3, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "315a14.17h",     0x080000, 0x0ab731e0, 3 | BRF_GRA           }, //  4 tiles
	{ "315a12.13g",     0x200000, 0x3047b8d2, 3 | BRF_GRA           }, //  5
	{ "315a11.25g",     0x200000, 0xb8a99c29, 4 | BRF_GRA           }, //  6 sprites
	{ "315a10.28g",     0x200000, 0x77d175dc, 4 | BRF_GRA           }, //  7
	{ "315a09.30g",     0x100000, 0x82580329, 4 | BRF_GRA           }, //  8
	{ "315a17.9g",      0x200000, 0xea763d61, 5 | BRF_SND           }, //  9 k054539 samples
	{ "315a18.7g",      0x200000, 0x6e416cee, 5 | BRF_SND           }, // 10
	{ "crzcross.nv",    0x000080, 0x446f178c, 6 | BRF_OPT           }, // 11 default eeprom
};

STDROMPICKEXT(crzcross, crzcross, konamigx)
STD_ROM_FN(crzcross)

static const GxLoad crzcrossLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 crzcrossRegions[8] = { 0x800000, 0x40000, 0xa00000, 0x500000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 crzcrossFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 CrzcrossInit()
{
	return GxInit(&cfg_puzldama, crzcrossLoad, crzcrossRegions, crzcrossFill);
}

struct BurnDriver BurnDrvCrzcross = {
	"crzcross", NULL, "konamigx", NULL, "1994",
	"Crazy Cross (ver EAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_PUZZLE, 0,
	NULL, crzcrossRomInfo, crzcrossRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, PuzldamaDIPInfo,
	CrzcrossInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Taisen Puzzle-dama (ver JAA)

static struct BurnRomInfo puzldamaRomDesc[] = {
	{ "315jaa02.31b",   0x080000, 0xe0a35c7d, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "315jaa04.27b",   0x080000, 0xabe4f0e7, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "315a06.9c",      0x020000, 0x06580a9f, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "315a07.7c",      0x020000, 0x431c58f3, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "315a14.17h",     0x080000, 0x0ab731e0, 3 | BRF_GRA           }, //  4 tiles
	{ "315a12.13g",     0x200000, 0x3047b8d2, 3 | BRF_GRA           }, //  5
	{ "315a11.25g",     0x200000, 0xb8a99c29, 4 | BRF_GRA           }, //  6 sprites
	{ "315a10.28g",     0x200000, 0x77d175dc, 4 | BRF_GRA           }, //  7
	{ "315a09.30g",     0x100000, 0x82580329, 4 | BRF_GRA           }, //  8
	{ "315a17.9g",      0x200000, 0xea763d61, 5 | BRF_SND           }, //  9 k054539 samples
	{ "315a18.7g",      0x200000, 0x6e416cee, 5 | BRF_SND           }, // 10
	{ "puzldama.nv",    0x000080, 0xbda98b84, 6 | BRF_OPT           }, // 11 default eeprom
};

STDROMPICKEXT(puzldama, puzldama, konamigx)
STD_ROM_FN(puzldama)

static const GxLoad puzldamaLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 puzldamaRegions[8] = { 0x800000, 0x40000, 0xa00000, 0x500000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 puzldamaFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 PuzldamaInit()
{
	return GxInit(&cfg_puzldama, puzldamaLoad, puzldamaRegions, puzldamaFill);
}

struct BurnDriver BurnDrvPuzldama = {
	"puzldama", "crzcross", "konamigx", NULL, "1994",
	"Taisen Puzzle-dama (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_PUZZLE, 0,
	NULL, puzldamaRomInfo, puzldamaRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, PuzldamaDIPInfo,
	PuzldamaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Twin Bee Yahhoo! (ver JAA)

static struct BurnRomInfo tbyahhooRomDesc[] = {
	{ "424jaa02.31b",   0x080000, 0x0416ad78, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "424jaa04.27b",   0x080000, 0xbcbe0e40, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "424a06.9c",      0x020000, 0xa4760e14, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "424a07.7c",      0x020000, 0xfa90d7e2, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "424a14.17h",     0x200000, 0xb1d9fce8, 3 | BRF_GRA           }, //  4 tiles
	{ "424a12.13g",     0x080000, 0x7f9cb8b1, 3 | BRF_GRA           }, //  5
	{ "424a11.25g",     0x200000, 0x29592688, 4 | BRF_GRA           }, //  6 sprites
	{ "424a10.28g",     0x200000, 0xcf24e5e3, 4 | BRF_GRA           }, //  7
	{ "424a09.30g",     0x100000, 0xdaa07224, 4 | BRF_GRA           }, //  8
	{ "424a17.9g",      0x200000, 0xe9dd9692, 5 | BRF_SND           }, //  9 k054539 samples
	{ "424a18.7g",      0x200000, 0x0f0d9f3a, 5 | BRF_SND           }, // 10
	{ "tbyahhoo.nv",    0x000080, 0x1e6fa2f8, 6 | BRF_OPT           }, // 11 default eeprom
};

STDROMPICKEXT(tbyahhoo, tbyahhoo, konamigx)
STD_ROM_FN(tbyahhoo)

static const GxLoad tbyahhooLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 tbyahhooRegions[8] = { 0x800000, 0x40000, 0x500000, 0x500000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 tbyahhooFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 TbyahhooInit()
{
	return GxInit(&cfg_tbyahhoo, tbyahhooLoad, tbyahhooRegions, tbyahhooFill);
}

struct BurnDriver BurnDrvTbyahhoo = {
	"tbyahhoo", NULL, "konamigx", NULL, "1995",
	"Twin Bee Yahhoo! (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_VERSHOOT, 0,
	NULL, tbyahhooRomInfo, tbyahhooRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	TbyahhooInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Magical Twin Bee (ver EAA)

static struct BurnRomInfo mtwinbeeRomDesc[] = {
	{ "424eaa02.31b",   0x080000, 0x34659905, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "424eaa04.27b",   0x080000, 0xf42d3139, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "424a06.9c",      0x020000, 0xa4760e14, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "424a07.7c",      0x020000, 0xfa90d7e2, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "424a14.17h",     0x200000, 0xb1d9fce8, 3 | BRF_GRA           }, //  4 tiles
	{ "424a12.13g",     0x080000, 0x7f9cb8b1, 3 | BRF_GRA           }, //  5
	{ "424a11.25g",     0x200000, 0x29592688, 4 | BRF_GRA           }, //  6 sprites
	{ "424a10.28g",     0x200000, 0xcf24e5e3, 4 | BRF_GRA           }, //  7
	{ "424a09.30g",     0x100000, 0xdaa07224, 4 | BRF_GRA           }, //  8
	{ "424a17.9g",      0x200000, 0xe9dd9692, 5 | BRF_SND           }, //  9 k054539 samples
	{ "424a18.7g",      0x200000, 0x0f0d9f3a, 5 | BRF_SND           }, // 10
	{ "mtwinbee.nv",    0x000080, 0x942b4323, 6 | BRF_OPT           }, // 11 default eeprom
};

STDROMPICKEXT(mtwinbee, mtwinbee, konamigx)
STD_ROM_FN(mtwinbee)

static const GxLoad mtwinbeeLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 mtwinbeeRegions[8] = { 0x800000, 0x40000, 0x500000, 0x500000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 mtwinbeeFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 MtwinbeeInit()
{
	return GxInit(&cfg_tbyahhoo, mtwinbeeLoad, mtwinbeeRegions, mtwinbeeFill);
}

struct BurnDriver BurnDrvMtwinbee = {
	"mtwinbee", "tbyahhoo", "konamigx", NULL, "1995",
	"Magical Twin Bee (ver EAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_VERSHOOT, 0,
	NULL, mtwinbeeRomInfo, mtwinbeeRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	MtwinbeeInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Tokimeki Memorial Taisen Puzzle-dama (ver JAB)

static struct BurnRomInfo tkmmpzdmRomDesc[] = {
	{ "515jab02.31b",   0x080000, 0x60d4d577, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "515jab03.27b",   0x080000, 0xc383413d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "515a04.9c",      0x020000, 0xa9b7bb45, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "515a05.7c",      0x020000, 0xdea4ca2f, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "515a11.17h",     0x100000, 0x8689852d, 3 | BRF_GRA           }, //  4 tiles
	{ "515a12.13c",     0x080000, 0x6936f94a, 3 | BRF_GRA           }, //  5
	{ "515a10.25g",     0x200000, 0xe6e7ab7e, 4 | BRF_GRA           }, //  6 sprites
	{ "515a08.28g",     0x200000, 0x5613daea, 4 | BRF_GRA           }, //  7
	{ "515a09.18h",     0x200000, 0x28ffdb48, 4 | BRF_GRA           }, //  8
	{ "515a07.27g",     0x200000, 0x246e6cb1, 4 | BRF_GRA           }, //  9
	{ "515a06.30g",     0x200000, 0x13b7b953, 4 | BRF_GRA           }, // 10
	{ "515a13.9g",      0x200000, 0x4b066b00, 5 | BRF_SND           }, // 11 k054539 samples
	{ "515a14.7g",      0x200000, 0x128cc944, 5 | BRF_SND           }, // 12
	{ "tkmmpzdm.nv",    0x000080, 0x850ab8c4, 6 | BRF_OPT           }, // 13 default eeprom
};

STDROMPICKEXT(tkmmpzdm, tkmmpzdm, konamigx)
STD_ROM_FN(tkmmpzdm)

static const GxLoad tkmmpzdmLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 2, 2, 0 },
	{ 3, 0x400002, 2, 2, 0 },
	{ 3, 0x800000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 tkmmpzdmRegions[8] = { 0x800000, 0x40000, 0x500000, 0xa00000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 tkmmpzdmFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 TkmmpzdmInit()
{
	return GxInit(&cfg_tkmmpzdm, tkmmpzdmLoad, tkmmpzdmRegions, tkmmpzdmFill);
}

struct BurnDriver BurnDrvTkmmpzdm = {
	"tkmmpzdm", NULL, "konamigx", NULL, "1995",
	"Tokimeki Memorial Taisen Puzzle-dama (ver JAB)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_PUZZLE, 0,
	NULL, tkmmpzdmRomInfo, tkmmpzdmRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, TokkaeDIPInfo,
	TkmmpzdmInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Dragoon Might (ver AAB)

static struct BurnRomInfo dragoonaRomDesc[] = {
	{ "417aab02.31b",   0x080000, 0x0421c19c, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "417aab03.27b",   0x080000, 0x813dd8d5, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "417a04.26c",     0x100000, 0xdc574747, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "417a05.23c",     0x100000, 0x2ee2c587, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "417a06.9c",      0x020000, 0x8addbbee, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "417a07.7c",      0x020000, 0xc1fd7584, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "417a16.17h",     0x200000, 0x88b2213b, 3 | BRF_GRA           }, //  6 tiles
	{ "417a15.25g",     0x200000, 0x83bccd01, 4 | BRF_GRA           }, //  7 sprites
	{ "417a11.28g",     0x200000, 0x624a7c4c, 4 | BRF_GRA           }, //  8
	{ "417a14.18h",     0x200000, 0xfbf551f1, 4 | BRF_GRA           }, //  9
	{ "417a10.27g",     0x200000, 0x18fde49f, 4 | BRF_GRA           }, // 10
	{ "417a13.20h",     0x200000, 0xd2e3959d, 4 | BRF_GRA           }, // 11
	{ "417a09.30g",     0x200000, 0xb5653e24, 4 | BRF_GRA           }, // 12
	{ "417a12.23h",     0x200000, 0x25496115, 4 | BRF_GRA           }, // 13
	{ "417a08.33g",     0x200000, 0x801e9d93, 4 | BRF_GRA           }, // 14
	{ "417a17.9g",      0x200000, 0x88d47dfd, 5 | BRF_SND           }, // 15 k054539 samples
	{ "dragoona.nv",    0x000080, 0x7980ad2b, 6 | BRF_OPT           }, // 16 default eeprom
};

STDROMPICKEXT(dragoona, dragoona, konamigx)
STD_ROM_FN(dragoona)

static const GxLoad dragoonaLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 2, 2, 0 },
	{ 3, 0x400002, 2, 2, 0 },
	{ 3, 0x800000, 2, 2, 0 },
	{ 3, 0x800002, 2, 2, 0 },
	{ 3, 0xc00000, 2, 2, 0 },
	{ 3, 0xc00002, 2, 2, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 dragoonaRegions[8] = { 0x800000, 0x40000, 0x400000, 0x1000000, 0x200000, 0x80, 0x0, 0x0 };
static const UINT8 dragoonaFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 DragoonaInit()
{
	return GxInit(&cfg_dragoon, dragoonaLoad, dragoonaRegions, dragoonaFill);
}

struct BurnDriver BurnDrvDragoona = {
	"dragoona", NULL, "konamigx", NULL, "1995",
	"Dragoon Might (ver AAB)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_VSFIGHT, 0,
	NULL, dragoonaRomInfo, dragoonaRomName, NULL, NULL, NULL, NULL, DragoonjInputInfo, DragoonjDIPInfo,
	DragoonaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Dragoon Might (ver JAA)

static struct BurnRomInfo dragoonjRomDesc[] = {
	{ "417jaa02.31b",   0x080000, 0x533cbbd5, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "417jaa03.27b",   0x080000, 0x8e1f883f, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "417a04.26c",     0x100000, 0xdc574747, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "417a05.23c",     0x100000, 0x2ee2c587, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "417a06.9c",      0x020000, 0x8addbbee, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "417a07.7c",      0x020000, 0xc1fd7584, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "417a16.17h",     0x200000, 0x88b2213b, 3 | BRF_GRA           }, //  6 tiles
	{ "417a15.25g",     0x200000, 0x83bccd01, 4 | BRF_GRA           }, //  7 sprites
	{ "417a11.28g",     0x200000, 0x624a7c4c, 4 | BRF_GRA           }, //  8
	{ "417a14.18h",     0x200000, 0xfbf551f1, 4 | BRF_GRA           }, //  9
	{ "417a10.27g",     0x200000, 0x18fde49f, 4 | BRF_GRA           }, // 10
	{ "417a13.20h",     0x200000, 0xd2e3959d, 4 | BRF_GRA           }, // 11
	{ "417a09.30g",     0x200000, 0xb5653e24, 4 | BRF_GRA           }, // 12
	{ "417a12.23h",     0x200000, 0x25496115, 4 | BRF_GRA           }, // 13
	{ "417a08.33g",     0x200000, 0x801e9d93, 4 | BRF_GRA           }, // 14
	{ "417a17.9g",      0x200000, 0x88d47dfd, 5 | BRF_SND           }, // 15 k054539 samples
	{ "dragoonj.nv",    0x000080, 0xcbe16082, 6 | BRF_OPT           }, // 16 default eeprom
};

STDROMPICKEXT(dragoonj, dragoonj, konamigx)
STD_ROM_FN(dragoonj)

static const GxLoad dragoonjLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 2, 2, 0 },
	{ 3, 0x400002, 2, 2, 0 },
	{ 3, 0x800000, 2, 2, 0 },
	{ 3, 0x800002, 2, 2, 0 },
	{ 3, 0xc00000, 2, 2, 0 },
	{ 3, 0xc00002, 2, 2, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 dragoonjRegions[8] = { 0x800000, 0x40000, 0x400000, 0x1000000, 0x200000, 0x80, 0x0, 0x0 };
static const UINT8 dragoonjFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 DragoonjInit()
{
	return GxInit(&cfg_dragoon, dragoonjLoad, dragoonjRegions, dragoonjFill);
}

struct BurnDriver BurnDrvDragoonj = {
	"dragoonj", "dragoona", "konamigx", NULL, "1995",
	"Dragoon Might (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_VSFIGHT, 0,
	NULL, dragoonjRomInfo, dragoonjRomName, NULL, NULL, NULL, NULL, DragoonjInputInfo, DragoonjDIPInfo,
	DragoonjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Sexy Parodius (ver JAA)

static struct BurnRomInfo sexyparoRomDesc[] = {
	{ "533jaa02.31b",   0x080000, 0xb8030abc, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "533jaa03.27b",   0x080000, 0x4a95e80d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "533a08.9c",      0x020000, 0x06d14cff, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "533a09.7c",      0x020000, 0xa93c6f0b, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "533a19.17h",     0x200000, 0x3ec1843e, 3 | BRF_GRA           }, //  4 tiles
	{ "533a18.13g",     0x080000, 0xd3e0d058, 3 | BRF_GRA           }, //  5
	{ "533a17.25g",     0x200000, 0x9947af57, 4 | BRF_GRA           }, //  6 sprites
	{ "533a13.28g",     0x200000, 0x58f1fc38, 4 | BRF_GRA           }, //  7
	{ "533a11.30g",     0x200000, 0x983105e1, 4 | BRF_GRA           }, //  8
	{ "533a22.9g",      0x200000, 0x97233814, 5 | BRF_SND           }, //  9 k054539 samples
	{ "533a23.7g",      0x200000, 0x1bb7552b, 5 | BRF_SND           }, // 10
};

STDROMPICKEXT(sexyparo, sexyparo, konamigx)
STD_ROM_FN(sexyparo)

static const GxLoad sexyparoLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 sexyparoRegions[8] = { 0x800000, 0x40000, 0x500000, 0x600000, 0x400000, 0x0, 0x0, 0x0 };
static const UINT8 sexyparoFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 SexyparoInit()
{
	return GxInit(&cfg_sexyparo, sexyparoLoad, sexyparoRegions, sexyparoFill);
}

struct BurnDriver BurnDrvSexyparo = {
	"sexyparo", NULL, "konamigx", NULL, "1996",
	"Sexy Parodius (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_HORSHOOT, 0,
	NULL, sexyparoRomInfo, sexyparoRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	SexyparoInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Sexy Parodius (ver AAA)

static struct BurnRomInfo sexyparoaRomDesc[] = {
	{ "533aaa02.31b",   0x080000, 0x4fdc4298, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "533aaa03.27b",   0x080000, 0x9c5e07cb, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "533aaa08.9c",    0x020000, 0xf2e2c963, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "533aaa09.7c",    0x020000, 0x49086451, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "533a19.17h",     0x200000, 0x3ec1843e, 3 | BRF_GRA           }, //  4 tiles
	{ "533a18.13g",     0x080000, 0xd3e0d058, 3 | BRF_GRA           }, //  5
	{ "533a17.25g",     0x200000, 0x9947af57, 4 | BRF_GRA           }, //  6 sprites
	{ "533a13.28g",     0x200000, 0x58f1fc38, 4 | BRF_GRA           }, //  7
	{ "533a11.30g",     0x200000, 0x983105e1, 4 | BRF_GRA           }, //  8
	{ "533a22.9g",      0x200000, 0x97233814, 5 | BRF_SND           }, //  9 k054539 samples
	{ "533a23.7g",      0x200000, 0x1bb7552b, 5 | BRF_SND           }, // 10
};

STDROMPICKEXT(sexyparoa, sexyparoa, konamigx)
STD_ROM_FN(sexyparoa)

static const GxLoad sexyparoaLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 sexyparoaRegions[8] = { 0x800000, 0x40000, 0x500000, 0x600000, 0x400000, 0x0, 0x0, 0x0 };
static const UINT8 sexyparoaFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 SexyparoaInit()
{
	return GxInit(&cfg_sexyparo, sexyparoaLoad, sexyparoaRegions, sexyparoaFill);
}

struct BurnDriver BurnDrvSexyparoa = {
	"sexyparoa", "sexyparo", "konamigx", NULL, "1996",
	"Sexy Parodius (ver AAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_HORSHOOT, 0,
	NULL, sexyparoaRomInfo, sexyparoaRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	SexyparoaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Daisu-Kiss (ver JAA)

static struct BurnRomInfo daiskissRomDesc[] = {
	{ "535jaa02.31b",   0x080000, 0xe5b3e0e5, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "535jaa03.27b",   0x080000, 0x9dc10140, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "535a08.9c",      0x020000, 0x449416a7, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "535a09.7c",      0x020000, 0x8ec57ab4, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "535a19.17h",     0x200000, 0xfa1c59d1, 3 | BRF_GRA           }, //  4 tiles
	{ "535a18.13g",     0x080000, 0xd02e5103, 3 | BRF_GRA           }, //  5
	{ "535a17.25g",     0x100000, 0xb12070e2, 4 | BRF_GRA           }, //  6 sprites
	{ "535a13.28g",     0x100000, 0x10cf9d05, 4 | BRF_GRA           }, //  7
	{ "535a11.30g",     0x080000, 0x2b176b0f, 4 | BRF_GRA           }, //  8
	{ "535a22.9g",      0x200000, 0x7ee59acb, 5 | BRF_SND           }, //  9 k054539 samples
};

STDROMPICKEXT(daiskiss, daiskiss, konamigx)
STD_ROM_FN(daiskiss)

static const GxLoad daiskissLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 daiskissRegions[8] = { 0x800000, 0x40000, 0x500000, 0x500000, 0x200000, 0x0, 0x0, 0x0 };
static const UINT8 daiskissFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 DaiskissInit()
{
	return GxInit(&cfg_daiskiss, daiskissLoad, daiskissRegions, daiskissFill);
}

struct BurnDriver BurnDrvDaiskiss = {
	"daiskiss", NULL, "konamigx", NULL, "1996",
	"Daisu-Kiss (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_MINIGAMES, 0,
	NULL, daiskissRomInfo, daiskissRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	DaiskissInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Taisen Tokkae-dama (ver JAA)

static struct BurnRomInfo tokkaeRomDesc[] = {
	{ "615jaa02.31b",   0x080000, 0xf66d6dbf, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "615jaa03.27b",   0x080000, 0xb7760e2b, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "615a08.9c",      0x020000, 0xa5340de4, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "615a09.7c",      0x020000, 0xc61f954c, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "615a19.17h",     0x100000, 0x07749e1e, 3 | BRF_GRA           }, //  4 tiles
	{ "615a20.13c",     0x080000, 0x9911b5a1, 3 | BRF_GRA           }, //  5
	{ "615a17.25g",     0x200000, 0xb864654b, 4 | BRF_GRA           }, //  6 sprites
	{ "615a13.28g",     0x200000, 0x4e8afa1a, 4 | BRF_GRA           }, //  7
	{ "615a16.18h",     0x200000, 0xdfa0f0fe, 4 | BRF_GRA           }, //  8
	{ "615a12.27g",     0x200000, 0xfbc563fd, 4 | BRF_GRA           }, //  9
	{ "615a11.30g",     0x200000, 0xf25946e4, 4 | BRF_GRA           }, // 10
	{ "615a22.9g",      0x200000, 0xea7e47dd, 5 | BRF_SND           }, // 11 k054539 samples
	{ "615a23.7g",      0x200000, 0x22d71f36, 5 | BRF_SND           }, // 12
	{ "tokkae.nv",      0x000080, 0x5a6f8da6, 6 | BRF_OPT           }, // 13 default eeprom
};

STDROMPICKEXT(tokkae, tokkae, konamigx)
STD_ROM_FN(tokkae)

static const GxLoad tokkaeLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 2, 0 },
	{ 3, 0x000002, 2, 2, 0 },
	{ 3, 0x400000, 2, 2, 0 },
	{ 3, 0x400002, 2, 2, 0 },
	{ 3, 0x800000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 tokkaeRegions[8] = { 0x800000, 0x40000, 0x500000, 0xa00000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 tokkaeFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 TokkaeInit()
{
	return GxInit(&cfg_tokkae, tokkaeLoad, tokkaeRegions, tokkaeFill);
}

struct BurnDriver BurnDrvTokkae = {
	"tokkae", NULL, "konamigx", NULL, "1996",
	"Taisen Tokkae-dama (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_PUZZLE, 0,
	NULL, tokkaeRomInfo, tokkaeRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, TokkaeDIPInfo,
	TokkaeInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Salamander 2 (ver JAA)

static struct BurnRomInfo salmndr2RomDesc[] = {
	{ "521jaa02.31b",   0x080000, 0xf6c3a95b, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "521jaa03.27b",   0x080000, 0xc3be5e0a, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "521-a04.9c",     0x010000, 0xefddca7a, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "521-a05.7c",     0x010000, 0x51a3af2c, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "521-a09.17h",    0x200000, 0xfb9e2f5e, 3 | BRF_GRA           }, //  4 tiles
	{ "521-a11.15h",    0x100000, 0x25e0a6e5, 3 | BRF_GRA           }, //  5
	{ "521-a13.13c",    0x200000, 0x3ed7441b, 3 | BRF_GRA           }, //  6
	{ "521-a08.25g",    0x200000, 0xf24f76bd, 4 | BRF_GRA           }, //  7 sprites
	{ "521-a07.28g",    0x200000, 0x50ef9b7a, 4 | BRF_GRA           }, //  8
	{ "521-a06.30g",    0x200000, 0xcba5db2c, 4 | BRF_GRA           }, //  9
	{ "521-a12.9g",     0x200000, 0x66614d3b, 5 | BRF_SND           }, // 10 k054539 samples
	{ "521-a13.7g",     0x100000, 0xc3322475, 5 | BRF_SND           }, // 11
	{ "salmndr2.nv",    0x000080, 0x60cdea03, 6 | BRF_OPT           }, // 12 default eeprom
};

STDROMPICKEXT(salmndr2, salmndr2, konamigx)
STD_ROM_FN(salmndr2)

static const GxLoad salmndr2Load[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x300000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 salmndr2Regions[8] = { 0x800000, 0x40000, 0x800000, 0x600000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 salmndr2Fill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 Salmndr2Init()
{
	return GxInit(&cfg_salmndr2, salmndr2Load, salmndr2Regions, salmndr2Fill);
}

struct BurnDriver BurnDrvSalmndr2 = {
	"salmndr2", NULL, "konamigx", NULL, "1996",
	"Salamander 2 (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_HORSHOOT | GBF_VERSHOOT, 0,
	NULL, salmndr2RomInfo, salmndr2RomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	Salmndr2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Salamander 2 (ver AAB)

static struct BurnRomInfo salmndr2aRomDesc[] = {
	{ "521aab02.31b",   0x080000, 0xac9d151f, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "521aab03.27b",   0x080000, 0xfeecf34d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "521-a04.9c",     0x010000, 0xefddca7a, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "521-a05.7c",     0x010000, 0x51a3af2c, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "521-a09.17h",    0x200000, 0xfb9e2f5e, 3 | BRF_GRA           }, //  4 tiles
	{ "521-a11.15h",    0x100000, 0x25e0a6e5, 3 | BRF_GRA           }, //  5
	{ "521-a13.13c",    0x200000, 0x3ed7441b, 3 | BRF_GRA           }, //  6
	{ "521-a08.25g",    0x200000, 0xf24f76bd, 4 | BRF_GRA           }, //  7 sprites
	{ "521-a07.28g",    0x200000, 0x50ef9b7a, 4 | BRF_GRA           }, //  8
	{ "521-a06.30g",    0x200000, 0xcba5db2c, 4 | BRF_GRA           }, //  9
	{ "521-a12.9g",     0x200000, 0x66614d3b, 5 | BRF_SND           }, // 10 k054539 samples
	{ "521-a13.7g",     0x100000, 0xc3322475, 5 | BRF_SND           }, // 11
	{ "salmndr2a.nv",   0x000080, 0x3a98a8f9, 6 | BRF_OPT           }, // 12 default eeprom
};

STDROMPICKEXT(salmndr2a, salmndr2a, konamigx)
STD_ROM_FN(salmndr2a)

static const GxLoad salmndr2aLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x300000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 salmndr2aRegions[8] = { 0x800000, 0x40000, 0x800000, 0x600000, 0x400000, 0x80, 0x0, 0x0 };
static const UINT8 salmndr2aFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 Salmndr2aInit()
{
	return GxInit(&cfg_salmndr2, salmndr2aLoad, salmndr2aRegions, salmndr2aFill);
}

struct BurnDriver BurnDrvSalmndr2a = {
	"salmndr2a", "salmndr2", "konamigx", NULL, "1996",
	"Salamander 2 (ver AAB)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_HORSHOOT | GBF_VERSHOOT, 0,
	NULL, salmndr2aRomInfo, salmndr2aRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	Salmndr2aInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Winning Spike (ver EAA)

static struct BurnRomInfo winspikeRomDesc[] = {
	{ "705eaa02.31b",   0x080000, 0x522d1bbd, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "705eaa03.27b",   0x080000, 0x778de17b, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "705a08.9c",      0x020000, 0x0d531639, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "705a09.7c",      0x020000, 0x24e58845, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "705a19.17h",     0x100000, 0xbab84b30, 3 | BRF_GRA           }, //  4 tiles
	{ "705a18.22h",     0x100000, 0xeb97fb5f, 3 | BRF_GRA           }, //  5
	{ "705a17.25g",     0x400000, 0x971d2812, 4 | BRF_GRA           }, //  6 sprites
	{ "705a13.28g",     0x400000, 0x3b62584b, 4 | BRF_GRA           }, //  7
	{ "705a11.30g",     0x400000, 0x68542ce9, 4 | BRF_GRA           }, //  8
	{ "705a10.33g",     0x400000, 0xfc4dc78b, 4 | BRF_GRA           }, //  9
	{ "705a22.9g",      0x400000, 0x1a9246f6, 5 | BRF_SND           }, // 10 k054539 samples
};

STDROMPICKEXT(winspike, winspike, konamigx)
STD_ROM_FN(winspike)

static const GxLoad winspikeLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 6, 0 },
	{ 3, 0x000002, 2, 6, 0 },
	{ 3, 0x000004, 2, 6, 0 },
	{ 3, 0x000006, 2, 6, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 winspikeRegions[8] = { 0x800000, 0x40000, 0x800000, 0x1000000, 0x400000, 0x0, 0x0, 0x0 };
static const UINT8 winspikeFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 WinspikeInit()
{
	return GxInit(&cfg_winspike, winspikeLoad, winspikeRegions, winspikeFill);
}

struct BurnDriver BurnDrvWinspike = {
	"winspike", NULL, "konamigx", NULL, "1997",
	"Winning Spike (ver EAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSMISC, 0,
	NULL, winspikeRomInfo, winspikeRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Konamigx4pDIPInfo,
	WinspikeInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Winning Spike (ver AAA)

static struct BurnRomInfo winspikeaRomDesc[] = {
	{ "705aaa02.31b",   0x080000, 0x43d1bad9, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "705aaa03.27b",   0x080000, 0x2af78cca, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "705a08.9c",      0x020000, 0x0d531639, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "705a09.7c",      0x020000, 0x24e58845, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "705a19.17h",     0x100000, 0xbab84b30, 3 | BRF_GRA           }, //  4 tiles
	{ "705a18.22h",     0x100000, 0xeb97fb5f, 3 | BRF_GRA           }, //  5
	{ "705a17.25g",     0x400000, 0x971d2812, 4 | BRF_GRA           }, //  6 sprites
	{ "705a13.28g",     0x400000, 0x3b62584b, 4 | BRF_GRA           }, //  7
	{ "705a11.30g",     0x400000, 0x68542ce9, 4 | BRF_GRA           }, //  8
	{ "705a10.33g",     0x400000, 0xfc4dc78b, 4 | BRF_GRA           }, //  9
	{ "705a22.9g",      0x400000, 0x1a9246f6, 5 | BRF_SND           }, // 10 k054539 samples
};

STDROMPICKEXT(winspikea, winspikea, konamigx)
STD_ROM_FN(winspikea)

static const GxLoad winspikeaLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 6, 0 },
	{ 3, 0x000002, 2, 6, 0 },
	{ 3, 0x000004, 2, 6, 0 },
	{ 3, 0x000006, 2, 6, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 winspikeaRegions[8] = { 0x800000, 0x40000, 0x800000, 0x1000000, 0x400000, 0x0, 0x0, 0x0 };
static const UINT8 winspikeaFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 WinspikeaInit()
{
	return GxInit(&cfg_winspike, winspikeaLoad, winspikeaRegions, winspikeaFill);
}

struct BurnDriver BurnDrvWinspikea = {
	"winspikea", "winspike", "konamigx", NULL, "1997",
	"Winning Spike (ver AAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSMISC, 0,
	NULL, winspikeaRomInfo, winspikeaRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Konamigx4pDIPInfo,
	WinspikeaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Winning Spike (ver JAA)

static struct BurnRomInfo winspikejRomDesc[] = {
	{ "705jaa02.31b",   0x080000, 0x85f11b03, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "705jaa03.27b",   0x080000, 0x1d5e3922, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "705a08.9c",      0x020000, 0x0d531639, 2 | BRF_PRG | BRF_ESS }, //  2 68000 code
	{ "705a09.7c",      0x020000, 0x24e58845, 2 | BRF_PRG | BRF_ESS }, //  3
	{ "705a19.17h",     0x100000, 0xbab84b30, 3 | BRF_GRA           }, //  4 tiles
	{ "705a18.22h",     0x100000, 0xeb97fb5f, 3 | BRF_GRA           }, //  5
	{ "705a17.25g",     0x400000, 0x971d2812, 4 | BRF_GRA           }, //  6 sprites
	{ "705a13.28g",     0x400000, 0x3b62584b, 4 | BRF_GRA           }, //  7
	{ "705a11.30g",     0x400000, 0x68542ce9, 4 | BRF_GRA           }, //  8
	{ "705a10.33g",     0x400000, 0xfc4dc78b, 4 | BRF_GRA           }, //  9
	{ "705a22.9g",      0x400000, 0x1a9246f6, 5 | BRF_SND           }, // 10 k054539 samples
};

STDROMPICKEXT(winspikej, winspikej, konamigx)
STD_ROM_FN(winspikej)

static const GxLoad winspikejLoad[] = {
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x200000, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 6, 0 },
	{ 3, 0x000002, 2, 6, 0 },
	{ 3, 0x000004, 2, 6, 0 },
	{ 3, 0x000006, 2, 6, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 winspikejRegions[8] = { 0x800000, 0x40000, 0x800000, 0x1000000, 0x400000, 0x0, 0x0, 0x0 };
static const UINT8 winspikejFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 WinspikejInit()
{
	return GxInit(&cfg_winspike, winspikejLoad, winspikejRegions, winspikejFill);
}

struct BurnDriver BurnDrvWinspikej = {
	"winspikej", "winspike", "konamigx", NULL, "1997",
	"Winning Spike (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSMISC, 0,
	NULL, winspikejRomInfo, winspikejRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Konamigx4pDIPInfo,
	WinspikejInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Konami's Open Golf Championship (ver EAE)

static struct BurnRomInfo opengolfRomDesc[] = {
	{ "218eae02.34n",   0x080000, 0x6f99ddb0, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "218eae03.31n",   0x080000, 0xc173cf3c, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "218eae02.34n",   0x080000, 0x6f99ddb0, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "218eae03.31n",   0x080000, 0xc173cf3c, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "218a04.34s",     0x080000, 0xe50043a7, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "218a05.31s",     0x080000, 0x46c6b5d3, 1 | BRF_PRG | BRF_ESS }, //  5
	{ "218a06.8p",      0x020000, 0x6755ccf9, 2 | BRF_PRG | BRF_ESS }, //  6 68000 code
	{ "218a07.6p",      0x020000, 0x221e5293, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "218a15.19y",     0x200000, 0x78ddc8af, 3 | BRF_GRA           }, //  8 tiles
	{ "218a16.16y",     0x080000, 0xa41a3ec8, 3 | BRF_GRA           }, //  9
	{ "218a14.22y",     0x100000, 0x508cd75e, 3 | BRF_GRA           }, // 10
	{ "218a12.26y",     0x200000, 0x83158653, 4 | BRF_GRA           }, // 11 sprites
	{ "218a10.31y",     0x200000, 0x059bfee3, 4 | BRF_GRA           }, // 12
	{ "218a08.35y",     0x200000, 0x5b7098f3, 4 | BRF_GRA           }, // 13
	{ "218a13.24y",     0x100000, 0xb9ffd12a, 4 | BRF_GRA           }, // 14
	{ "218a11.28y",     0x100000, 0xb57231e5, 4 | BRF_GRA           }, // 15
	{ "218a09.33y",     0x100000, 0x13627443, 4 | BRF_GRA           }, // 16
	{ "218a20.10d",     0x200000, 0xf0ac2d6f, 7 | BRF_GRA           }, // 17 PSAC tiles
	{ "218a21.7d",      0x200000, 0xcb15122a, 7 | BRF_GRA           }, // 18
	{ "218a22.5d",      0x200000, 0x1b08d7dc, 7 | BRF_GRA           }, // 19
	{ "218a23.3d",      0x200000, 0x1e4224b5, 7 | BRF_GRA           }, // 20
	{ "218a24.10h",     0x200000, 0xe938d96a, 8 | BRF_GRA           }, // 21 PSAC map / HROM
	{ "218a25.7h",      0x200000, 0x11600c2d, 8 | BRF_GRA           }, // 22
	{ "218a26.5h",      0x200000, 0xb37e4b7a, 8 | BRF_GRA           }, // 23
	{ "218a17.14y",     0x200000, 0x0b525127, 5 | BRF_SND           }, // 24 k054539 samples
	{ "218a18.12y",     0x100000, 0x98ec4cfb, 5 | BRF_SND           }, // 25
	{ "opengolf.nv",    0x000080, 0xd49bf7c3, 6 | BRF_OPT           }, // 26 default eeprom
};

STDROMPICKEXT(opengolf, opengolf, konamigx)
STD_ROM_FN(opengolf)

static const GxLoad opengolfLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x300000, 2, 2, 1 },
	{ 0, 0x300002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x280000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 6, 0x000000, 1, 3, 0 },
	{ 6, 0x000001, 1, 3, 0 },
	{ 6, 0x000002, 1, 3, 0 },
	{ 6, 0x000003, 1, 3, 0 },
	{ 7, 0x000000, 1, 2, 0 },
	{ 7, 0x000001, 1, 2, 0 },
	{ 7, 0x000002, 1, 2, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 opengolfRegions[8] = { 0x800000, 0x40000, 0x600000, 0x900000, 0x400000, 0x80, 0x800000, 0x600000 };
static const UINT8 opengolfFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 OpengolfInit()
{
	return GxInit(&cfg_opengolf, opengolfLoad, opengolfRegions, opengolfFill);
}

struct BurnDriver BurnDrvOpengolf = {
	"opengolf", NULL, "konamigx", NULL, "1994",
	"Konami's Open Golf Championship (ver EAE)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSMISC, 0,
	NULL, opengolfRomInfo, opengolfRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, OpengolfDIPInfo,
	OpengolfInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Konami's Open Golf Championship (ver EAD)

static struct BurnRomInfo opengolf2RomDesc[] = {
	{ "218ead02.34n",   0x080000, 0xeeb58816, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "218ead03.31n",   0x080000, 0x5c36f84c, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "218ead02.34n",   0x080000, 0xeeb58816, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "218ead03.31n",   0x080000, 0x5c36f84c, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "218a04.34s",     0x080000, 0xe50043a7, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "218a05.31s",     0x080000, 0x46c6b5d3, 1 | BRF_PRG | BRF_ESS }, //  5
	{ "218a06.8p",      0x020000, 0x6755ccf9, 2 | BRF_PRG | BRF_ESS }, //  6 68000 code
	{ "218a07.6p",      0x020000, 0x221e5293, 2 | BRF_PRG | BRF_ESS }, //  7
	{ "218a15.19y",     0x200000, 0x78ddc8af, 3 | BRF_GRA           }, //  8 tiles
	{ "218a16.16y",     0x080000, 0xa41a3ec8, 3 | BRF_GRA           }, //  9
	{ "218a14.22y",     0x100000, 0x508cd75e, 3 | BRF_GRA           }, // 10
	{ "218a12.26y",     0x200000, 0x83158653, 4 | BRF_GRA           }, // 11 sprites
	{ "218a10.31y",     0x200000, 0x059bfee3, 4 | BRF_GRA           }, // 12
	{ "218a08.35y",     0x200000, 0x5b7098f3, 4 | BRF_GRA           }, // 13
	{ "218a13.24y",     0x100000, 0xb9ffd12a, 4 | BRF_GRA           }, // 14
	{ "218a11.28y",     0x100000, 0xb57231e5, 4 | BRF_GRA           }, // 15
	{ "218a09.33y",     0x100000, 0x13627443, 4 | BRF_GRA           }, // 16
	{ "218a20.10d",     0x200000, 0xf0ac2d6f, 7 | BRF_GRA           }, // 17 PSAC tiles
	{ "218a21.7d",      0x200000, 0xcb15122a, 7 | BRF_GRA           }, // 18
	{ "218a22.5d",      0x200000, 0x1b08d7dc, 7 | BRF_GRA           }, // 19
	{ "218a23.3d",      0x200000, 0x1e4224b5, 7 | BRF_GRA           }, // 20
	{ "218a24.10h",     0x200000, 0xe938d96a, 8 | BRF_GRA           }, // 21 PSAC map / HROM
	{ "218a25.7h",      0x200000, 0x11600c2d, 8 | BRF_GRA           }, // 22
	{ "218a26.5h",      0x200000, 0xb37e4b7a, 8 | BRF_GRA           }, // 23
	{ "218a17.14y",     0x200000, 0x0b525127, 5 | BRF_SND           }, // 24 k054539 samples
	{ "218a18.12y",     0x100000, 0x98ec4cfb, 5 | BRF_SND           }, // 25
	{ "opengolf2.nv",   0x000080, 0xc09fc0e6, 6 | BRF_OPT           }, // 26 default eeprom
};

STDROMPICKEXT(opengolf2, opengolf2, konamigx)
STD_ROM_FN(opengolf2)

static const GxLoad opengolf2Load[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x300000, 2, 2, 1 },
	{ 0, 0x300002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x280000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 6, 0x000000, 1, 3, 0 },
	{ 6, 0x000001, 1, 3, 0 },
	{ 6, 0x000002, 1, 3, 0 },
	{ 6, 0x000003, 1, 3, 0 },
	{ 7, 0x000000, 1, 2, 0 },
	{ 7, 0x000001, 1, 2, 0 },
	{ 7, 0x000002, 1, 2, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 opengolf2Regions[8] = { 0x800000, 0x40000, 0x600000, 0x900000, 0x400000, 0x80, 0x800000, 0x600000 };
static const UINT8 opengolf2Fill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 Opengolf2Init()
{
	return GxInit(&cfg_opengolf, opengolf2Load, opengolf2Regions, opengolf2Fill);
}

struct BurnDriver BurnDrvOpengolf2 = {
	"opengolf2", "opengolf", "konamigx", NULL, "1994",
	"Konami's Open Golf Championship (ver EAD)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSMISC, 0,
	NULL, opengolf2RomInfo, opengolf2RomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, OpengolfDIPInfo,
	Opengolf2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Golfing Greats 2 (ver JAC)

static struct BurnRomInfo ggreats2RomDesc[] = {
	{ "218jac02.34n",   0x080000, 0xe4d47f92, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "218jac03.31n",   0x080000, 0xec10c0b2, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "218a04.34s",     0x080000, 0xe50043a7, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "218a05.31s",     0x080000, 0x46c6b5d3, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "218a06.8p",      0x020000, 0x6755ccf9, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "218a07.6p",      0x020000, 0x221e5293, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "218a15.19y",     0x200000, 0x78ddc8af, 3 | BRF_GRA           }, //  6 tiles
	{ "218a16.16y",     0x080000, 0xa41a3ec8, 3 | BRF_GRA           }, //  7
	{ "218a14.22y",     0x100000, 0x508cd75e, 3 | BRF_GRA           }, //  8
	{ "218a12.26y",     0x200000, 0x83158653, 4 | BRF_GRA           }, //  9 sprites
	{ "218a10.31y",     0x200000, 0x059bfee3, 4 | BRF_GRA           }, // 10
	{ "218a08.35y",     0x200000, 0x5b7098f3, 4 | BRF_GRA           }, // 11
	{ "218a13.24y",     0x100000, 0xb9ffd12a, 4 | BRF_GRA           }, // 12
	{ "218a11.28y",     0x100000, 0xb57231e5, 4 | BRF_GRA           }, // 13
	{ "218a09.33y",     0x100000, 0x13627443, 4 | BRF_GRA           }, // 14
	{ "218a20.10d",     0x200000, 0xf0ac2d6f, 7 | BRF_GRA           }, // 15 PSAC tiles
	{ "218a21.7d",      0x200000, 0xcb15122a, 7 | BRF_GRA           }, // 16
	{ "218a22.5d",      0x200000, 0x1b08d7dc, 7 | BRF_GRA           }, // 17
	{ "218a23.3d",      0x200000, 0x1e4224b5, 7 | BRF_GRA           }, // 18
	{ "218a24.10h",     0x200000, 0xe938d96a, 8 | BRF_GRA           }, // 19 PSAC map / HROM
	{ "218a25.7h",      0x200000, 0x11600c2d, 8 | BRF_GRA           }, // 20
	{ "218a26.5h",      0x200000, 0xb37e4b7a, 8 | BRF_GRA           }, // 21
	{ "218a17.14y",     0x200000, 0x0b525127, 5 | BRF_SND           }, // 22 k054539 samples
	{ "218a18.12y",     0x100000, 0x98ec4cfb, 5 | BRF_SND           }, // 23
	{ "ggreats2.nv",    0x000080, 0x4db10b5c, 6 | BRF_OPT           }, // 24 default eeprom
};

STDROMPICKEXT(ggreats2, ggreats2, konamigx)
STD_ROM_FN(ggreats2)

static const GxLoad ggreats2Load[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x280000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 6, 0x000000, 1, 3, 0 },
	{ 6, 0x000001, 1, 3, 0 },
	{ 6, 0x000002, 1, 3, 0 },
	{ 6, 0x000003, 1, 3, 0 },
	{ 7, 0x000000, 1, 2, 0 },
	{ 7, 0x000001, 1, 2, 0 },
	{ 7, 0x000002, 1, 2, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 ggreats2Regions[8] = { 0x800000, 0x40000, 0x600000, 0x900000, 0x400000, 0x80, 0x800000, 0x600000 };
static const UINT8 ggreats2Fill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 Ggreats2Init()
{
	return GxInit(&cfg_opengolf, ggreats2Load, ggreats2Regions, ggreats2Fill);
}

struct BurnDriver BurnDrvGgreats2 = {
	"ggreats2", "opengolf", "konamigx", NULL, "1994",
	"Golfing Greats 2 (ver JAC)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSMISC, 0,
	NULL, ggreats2RomInfo, ggreats2RomName, NULL, NULL, NULL, NULL, Ggreats2InputInfo, Ggreats2DIPInfo,
	Ggreats2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Sexy Parodius (ver EAA, bootleg)

static struct BurnRomInfo sexyparoeblRomDesc[] = {
	{ "03.bin",         0x080000, 0xdaa3a77c, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "04.bin",         0x080000, 0xb7bf9603, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "06.bin",         0x200000, 0x487af653, 3 | BRF_GRA           }, //  2 tiles
	{ "05.bin",         0x080000, 0xd3e0d058, 3 | BRF_GRA           }, //  3
	{ "08.bin",         0x200000, 0xf7e50aa0, 4 | BRF_GRA           }, //  4 sprites
	{ "09.bin",         0x200000, 0x5f0b3593, 4 | BRF_GRA           }, //  5
	{ "07.bin",         0x200000, 0xfafb2066, 4 | BRF_GRA           }, //  6
	{ "10.bin",         0x200000, 0x60d0d02f, 4 | BRF_GRA           }, //  7
	{ "11.bin",         0x200000, 0x47a74033, 4 | BRF_GRA           }, //  8
	{ "02.bin",         0x100000, 0x391b2309, 5 | BRF_SND           }, //  9 oki samples (not emulated)
	{ "01.bin",         0x040000, 0xc48ba934, 5 | BRF_SND           }, // 10
};

STDROMPICKEXT(sexyparoebl, sexyparoebl, konamigx)
STD_ROM_FN(sexyparoebl)

static const GxLoad sexyparoeblLoad[] = {
	{ 0, 0x020002, 2, 2, 1 },
	{ 0, 0x020000, 2, 2, 1 },
	{ 2, 0x000000, 4, 1, 0 },
	{ 2, 0x000004, 1, 4, 0 },
	{ 3, 0x000000, 1, 3, 2 },
	{ 3, 0x000001, 1, 3, 2 },
	{ 3, 0x000002, 1, 3, 2 },
	{ 3, 0x000003, 1, 3, 2 },
	{ 3, 0x400000, 0, 0, 0 },
	{ 8, 0x000000, 0, 0, 0 },
	{ 8, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 sexyparoeblRegions[8] = { 0x800000, 0x0, 0x500000, 0x600000, 0x0, 0x0, 0x0, 0x0 };
static const UINT8 sexyparoeblFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 SexyparoeblInit()
{
	return GxInit(&cfg_sexyparoebl, sexyparoeblLoad, sexyparoeblRegions, sexyparoeblFill);
}

struct BurnDriver BurnDrvSexyparoebl = {
	"sexyparoebl", "sexyparo", "konamigx", NULL, "1996",
	"Sexy Parodius (ver EAA, bootleg)\0", "No sound", "bootleg", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_NOT_WORKING | BDF_BOOTLEG | BDF_CLONE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_KONAMI_68K_ONLY, GBF_HORSHOOT, 0,
	NULL, sexyparoeblRomInfo, sexyparoeblRomName, NULL, NULL, NULL, NULL, KonamigxInputInfo, GokuparoDIPInfo,
	SexyparoeblInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	288, 224, 4, 3
};

// Soccer Superstars (ver EAC)

static struct BurnRomInfo soccerssRomDesc[] = {
	{ "427eac02.28m",   0x080000, 0x1817b218, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "427eac03.30m",   0x080000, 0x8a17f509, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "427a04.28r",     0x080000, 0xc7d3e1a2, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "427a05.30r",     0x080000, 0x5372f0a5, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "427a07.6m",      0x020000, 0x8dbaf4c7, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "427a06.9m",      0x020000, 0x979df65d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "427a15.11r",     0x100000, 0x33ce2b8e, 3 | BRF_GRA           }, //  6 tiles
	{ "427a14.143",     0x080000, 0x7575a0ed, 3 | BRF_GRA           }, //  7
	{ "427a13.18r",     0x200000, 0x815a9b87, 4 | BRF_GRA           }, //  8 sprites
	{ "427a11.23r",     0x200000, 0xc1ca74c1, 4 | BRF_GRA           }, //  9
	{ "427a09.137",     0x200000, 0x56bdd480, 4 | BRF_GRA           }, // 10
	{ "427a12.21r",     0x200000, 0x97d6fd38, 4 | BRF_GRA           }, // 11
	{ "427a10.25r",     0x200000, 0x6b3ccb41, 4 | BRF_GRA           }, // 12
	{ "427a08.140",     0x200000, 0x221250af, 4 | BRF_GRA           }, // 13
	{ "427a18.145",     0x100000, 0xbb6e6ec6, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "427a17.24c",     0x080000, 0xfb6eb01f, 8 | BRF_GRA           }, // 15 PSAC map / HROM
	{ "427a16.9r",      0x200000, 0x39547265, 5 | BRF_SND           }, // 16 k054539 samples
	{ "soccerss.nv",    0x000080, 0xf222dae4, 6 | BRF_OPT           }, // 17 default eeprom
};

STDROMPICKEXT(soccerss, soccerss, konamigx)
STD_ROM_FN(soccerss)

static const GxLoad soccerssLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 7, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 soccerssRegions[8] = { 0x800000, 0x40000, 0x500000, 0xc00000, 0x400000, 0x80, 0x100000, 0x80000 };
static const UINT8 soccerssFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 SoccerssInit()
{
	return GxInit(&cfg_soccerss, soccerssLoad, soccerssRegions, soccerssFill);
}

struct BurnDriver BurnDrvSoccerss = {
	"soccerss", NULL, "konamigx", NULL, "1994",
	"Soccer Superstars (ver EAC)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, soccerssRomInfo, soccerssRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	SoccerssInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Soccer Superstars (ver UAC)

static struct BurnRomInfo soccerssuRomDesc[] = {
	{ "427uac02.28m",   0x080000, 0xcd999967, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "427uac03.30m",   0x080000, 0x2edd4d49, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "427a04.28r",     0x080000, 0xc7d3e1a2, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "427a05.30r",     0x080000, 0x5372f0a5, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "427a07.6m",      0x020000, 0x8dbaf4c7, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "427a06.9m",      0x020000, 0x979df65d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "427a15.11r",     0x100000, 0x33ce2b8e, 3 | BRF_GRA           }, //  6 tiles
	{ "427a14.143",     0x080000, 0x7575a0ed, 3 | BRF_GRA           }, //  7
	{ "427a13.18r",     0x200000, 0x815a9b87, 4 | BRF_GRA           }, //  8 sprites
	{ "427a11.23r",     0x200000, 0xc1ca74c1, 4 | BRF_GRA           }, //  9
	{ "427a09.137",     0x200000, 0x56bdd480, 4 | BRF_GRA           }, // 10
	{ "427a12.21r",     0x200000, 0x97d6fd38, 4 | BRF_GRA           }, // 11
	{ "427a10.25r",     0x200000, 0x6b3ccb41, 4 | BRF_GRA           }, // 12
	{ "427a08.140",     0x200000, 0x221250af, 4 | BRF_GRA           }, // 13
	{ "427a18.145",     0x100000, 0xbb6e6ec6, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "427a17.24c",     0x080000, 0xfb6eb01f, 8 | BRF_GRA           }, // 15 PSAC map / HROM
	{ "427a16.9r",      0x200000, 0x39547265, 5 | BRF_SND           }, // 16 k054539 samples
	{ "soccerssu.nv",   0x000080, 0x812f6878, 6 | BRF_OPT           }, // 17 default eeprom
};

STDROMPICKEXT(soccerssu, soccerssu, konamigx)
STD_ROM_FN(soccerssu)

static const GxLoad soccerssuLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 7, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 soccerssuRegions[8] = { 0x800000, 0x40000, 0x500000, 0xc00000, 0x400000, 0x80, 0x100000, 0x80000 };
static const UINT8 soccerssuFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 SoccerssuInit()
{
	return GxInit(&cfg_soccerss, soccerssuLoad, soccerssuRegions, soccerssuFill);
}

struct BurnDriver BurnDrvSoccerssu = {
	"soccerssu", "soccerss", "konamigx", NULL, "1994",
	"Soccer Superstars (ver UAC)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, soccerssuRomInfo, soccerssuRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	SoccerssuInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Soccer Superstars (ver JAC)

static struct BurnRomInfo soccerssjRomDesc[] = {
	{ "427jac02.28m",   0x080000, 0x399fe89d, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "427jac03.30m",   0x080000, 0xf9c6ab08, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "427a04.28r",     0x080000, 0xc7d3e1a2, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "427a05.30r",     0x080000, 0x5372f0a5, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "427a07.6m",      0x020000, 0x8dbaf4c7, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "427a06.9m",      0x020000, 0x979df65d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "427a15.11r",     0x100000, 0x33ce2b8e, 3 | BRF_GRA           }, //  6 tiles
	{ "427a14.143",     0x080000, 0x7575a0ed, 3 | BRF_GRA           }, //  7
	{ "427a13.18r",     0x200000, 0x815a9b87, 4 | BRF_GRA           }, //  8 sprites
	{ "427a11.23r",     0x200000, 0xc1ca74c1, 4 | BRF_GRA           }, //  9
	{ "427a09.137",     0x200000, 0x56bdd480, 4 | BRF_GRA           }, // 10
	{ "427a12.21r",     0x200000, 0x97d6fd38, 4 | BRF_GRA           }, // 11
	{ "427a10.25r",     0x200000, 0x6b3ccb41, 4 | BRF_GRA           }, // 12
	{ "427a08.140",     0x200000, 0x221250af, 4 | BRF_GRA           }, // 13
	{ "427a18.145",     0x100000, 0xbb6e6ec6, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "427a17.24c",     0x080000, 0xfb6eb01f, 8 | BRF_GRA           }, // 15 PSAC map / HROM
	{ "427a16.9r",      0x200000, 0x39547265, 5 | BRF_SND           }, // 16 k054539 samples
	{ "soccerssj.nv",   0x000080, 0x7440255e, 6 | BRF_OPT           }, // 17 default eeprom
};

STDROMPICKEXT(soccerssj, soccerssj, konamigx)
STD_ROM_FN(soccerssj)

static const GxLoad soccerssjLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 7, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 soccerssjRegions[8] = { 0x800000, 0x40000, 0x500000, 0xc00000, 0x400000, 0x80, 0x100000, 0x80000 };
static const UINT8 soccerssjFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 SoccerssjInit()
{
	return GxInit(&cfg_soccerss, soccerssjLoad, soccerssjRegions, soccerssjFill);
}

struct BurnDriver BurnDrvSoccerssj = {
	"soccerssj", "soccerss", "konamigx", NULL, "1994",
	"Soccer Superstars (ver JAC)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, soccerssjRomInfo, soccerssjRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	SoccerssjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Soccer Superstars (ver JAA)

static struct BurnRomInfo soccerssjaRomDesc[] = {
	{ "427jaa02.28m",   0x080000, 0x210f9ba7, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "427jaa03.30m",   0x080000, 0xf76add04, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "427a04.28r",     0x080000, 0xc7d3e1a2, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "427a05.30r",     0x080000, 0x5372f0a5, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "427a07.6m",      0x020000, 0x8dbaf4c7, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "427a06.9m",      0x020000, 0x979df65d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "427a15.11r",     0x100000, 0x33ce2b8e, 3 | BRF_GRA           }, //  6 tiles
	{ "427a14.143",     0x080000, 0x7575a0ed, 3 | BRF_GRA           }, //  7
	{ "427a13.18r",     0x200000, 0x815a9b87, 4 | BRF_GRA           }, //  8 sprites
	{ "427a11.23r",     0x200000, 0xc1ca74c1, 4 | BRF_GRA           }, //  9
	{ "427a09.137",     0x200000, 0x56bdd480, 4 | BRF_GRA           }, // 10
	{ "427a12.21r",     0x200000, 0x97d6fd38, 4 | BRF_GRA           }, // 11
	{ "427a10.25r",     0x200000, 0x6b3ccb41, 4 | BRF_GRA           }, // 12
	{ "427a08.140",     0x200000, 0x221250af, 4 | BRF_GRA           }, // 13
	{ "427a18.145",     0x100000, 0xbb6e6ec6, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "427a17.24c",     0x080000, 0xfb6eb01f, 8 | BRF_GRA           }, // 15 PSAC map / HROM
	{ "427a16.9r",      0x200000, 0x39547265, 5 | BRF_SND           }, // 16 k054539 samples
	{ "soccerssja.nv",  0x000080, 0x60dba700, 6 | BRF_OPT           }, // 17 default eeprom
};

STDROMPICKEXT(soccerssja, soccerssja, konamigx)
STD_ROM_FN(soccerssja)

static const GxLoad soccerssjaLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 7, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 soccerssjaRegions[8] = { 0x800000, 0x40000, 0x500000, 0xc00000, 0x400000, 0x80, 0x100000, 0x80000 };
static const UINT8 soccerssjaFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 SoccerssjaInit()
{
	return GxInit(&cfg_soccerss, soccerssjaLoad, soccerssjaRegions, soccerssjaFill);
}

struct BurnDriver BurnDrvSoccerssja = {
	"soccerssja", "soccerss", "konamigx", NULL, "1994",
	"Soccer Superstars (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, soccerssjaRomInfo, soccerssjaRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	SoccerssjaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Soccer Superstars (ver AAA)

static struct BurnRomInfo soccerssaRomDesc[] = {
	{ "427aaa02.28m",   0x080000, 0xa001d4bf, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "427aaa03.30m",   0x080000, 0x83d37f48, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "427a04.28r",     0x080000, 0xc7d3e1a2, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "427a05.30r",     0x080000, 0x5372f0a5, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "427a07.6m",      0x020000, 0x8dbaf4c7, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "427a06.9m",      0x020000, 0x979df65d, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "427a15.11r",     0x100000, 0x33ce2b8e, 3 | BRF_GRA           }, //  6 tiles
	{ "427a14.143",     0x080000, 0x7575a0ed, 3 | BRF_GRA           }, //  7
	{ "427a13.18r",     0x200000, 0x815a9b87, 4 | BRF_GRA           }, //  8 sprites
	{ "427a11.23r",     0x200000, 0xc1ca74c1, 4 | BRF_GRA           }, //  9
	{ "427a09.137",     0x200000, 0x56bdd480, 4 | BRF_GRA           }, // 10
	{ "427a12.21r",     0x200000, 0x97d6fd38, 4 | BRF_GRA           }, // 11
	{ "427a10.25r",     0x200000, 0x6b3ccb41, 4 | BRF_GRA           }, // 12
	{ "427a08.140",     0x200000, 0x221250af, 4 | BRF_GRA           }, // 13
	{ "427a18.145",     0x100000, 0xbb6e6ec6, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "427a17.24c",     0x080000, 0xfb6eb01f, 8 | BRF_GRA           }, // 15 PSAC map / HROM
	{ "427a16.9r",      0x200000, 0x39547265, 5 | BRF_SND           }, // 16 k054539 samples
	{ "soccerssa.nv",   0x000080, 0xe3a3f3d5, 6 | BRF_OPT           }, // 17 default eeprom
};

STDROMPICKEXT(soccerssa, soccerssa, konamigx)
STD_ROM_FN(soccerssa)

static const GxLoad soccerssaLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 4, 2, 0 },
	{ 2, 0x000004, 2, 4, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 7, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 5, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 soccerssaRegions[8] = { 0x800000, 0x40000, 0x500000, 0xc00000, 0x400000, 0x80, 0x100000, 0x80000 };
static const UINT8 soccerssaFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 SoccerssaInit()
{
	return GxInit(&cfg_soccerss, soccerssaLoad, soccerssaRegions, soccerssaFill);
}

struct BurnDriver BurnDrvSoccerssa = {
	"soccerssa", "soccerss", "konamigx", NULL, "1994",
	"Soccer Superstars (ver AAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, soccerssaRomInfo, soccerssaRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	SoccerssaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Versus Net Soccer (ver EAD)

static struct BurnRomInfo vsnetscrRomDesc[] = {
	{ "627ead03.29m",   0x080000, 0x2da707e2, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "627ead02.31m",   0x080000, 0x01ab336a, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "627a05.29r",     0x100000, 0xbe4e7b3c, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "627a04.31r",     0x100000, 0x17334e9a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "627b06.9m",      0x020000, 0xc8337b9d, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "627b07.7m",      0x020000, 0xd7d92579, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "627a21.11r",     0x100000, 0xd0755fb8, 3 | BRF_GRA           }, //  6 tiles
	{ "627a20.11m",     0x100000, 0xf68b28f2, 3 | BRF_GRA           }, //  7
	{ "627a19.14r",     0x400000, 0x39989087, 4 | BRF_GRA           }, //  8 sprites
	{ "627a15.18r",     0x400000, 0x94c557e9, 4 | BRF_GRA           }, //  9
	{ "627a11.23r",     0x400000, 0x8185b19f, 4 | BRF_GRA           }, // 10
	{ "627a17.16r",     0x400000, 0x5c79a0a5, 4 | BRF_GRA           }, // 11
	{ "627a13.21r",     0x400000, 0x934c758b, 4 | BRF_GRA           }, // 12
	{ "627a09.25r",     0x400000, 0x980b0f87, 4 | BRF_GRA           }, // 13
	{ "627a24.22h",     0x200000, 0x2cd73305, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "627a23.7r",      0x400000, 0xd70c59dd, 5 | BRF_SND           }, // 15 k054539 samples
};

STDROMPICKEXT(vsnetscr, vsnetscr, konamigx)
STD_ROM_FN(vsnetscr)

static const GxLoad vsnetscrLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0xc00000, 2, 4, 0 },
	{ 3, 0xc00002, 2, 4, 0 },
	{ 3, 0xc00004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 vsnetscrRegions[8] = { 0x800000, 0x40000, 0x500000, 0x1800000, 0x400000, 0x0, 0x200000, 0x0 };
static const UINT8 vsnetscrFill[8] = { 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00 };

static INT32 VsnetscrInit()
{
	return GxInit(&cfg_vsnetscr, vsnetscrLoad, vsnetscrRegions, vsnetscrFill);
}

struct BurnDriver BurnDrvVsnetscr = {
	"vsnetscr", NULL, "konamigx", NULL, "1996",
	"Versus Net Soccer (ver EAD)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, vsnetscrRomInfo, vsnetscrRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	VsnetscrInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Versus Net Soccer (ver EAB)

static struct BurnRomInfo vsnetscrebRomDesc[] = {
	{ "627eab03.29m",   0x080000, 0x878b2369, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "627eab02.31m",   0x080000, 0xcc76bce8, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "627a05.29r",     0x100000, 0xbe4e7b3c, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "627a04.31r",     0x100000, 0x17334e9a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "627b06.9m",      0x020000, 0xc8337b9d, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "627b07.7m",      0x020000, 0xd7d92579, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "627a21.11r",     0x100000, 0xd0755fb8, 3 | BRF_GRA           }, //  6 tiles
	{ "627a20.11m",     0x100000, 0xf68b28f2, 3 | BRF_GRA           }, //  7
	{ "627a19.14r",     0x400000, 0x39989087, 4 | BRF_GRA           }, //  8 sprites
	{ "627a15.18r",     0x400000, 0x94c557e9, 4 | BRF_GRA           }, //  9
	{ "627a11.23r",     0x400000, 0x8185b19f, 4 | BRF_GRA           }, // 10
	{ "627a17.16r",     0x400000, 0x5c79a0a5, 4 | BRF_GRA           }, // 11
	{ "627a13.21r",     0x400000, 0x934c758b, 4 | BRF_GRA           }, // 12
	{ "627a09.25r",     0x400000, 0x980b0f87, 4 | BRF_GRA           }, // 13
	{ "627a24.22h",     0x200000, 0x2cd73305, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "627a23.7r",      0x400000, 0xd70c59dd, 5 | BRF_SND           }, // 15 k054539 samples
};

STDROMPICKEXT(vsnetscreb, vsnetscreb, konamigx)
STD_ROM_FN(vsnetscreb)

static const GxLoad vsnetscrebLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0xc00000, 2, 4, 0 },
	{ 3, 0xc00002, 2, 4, 0 },
	{ 3, 0xc00004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 vsnetscrebRegions[8] = { 0x800000, 0x40000, 0x500000, 0x1800000, 0x400000, 0x0, 0x200000, 0x0 };
static const UINT8 vsnetscrebFill[8] = { 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00 };

static INT32 VsnetscrebInit()
{
	return GxInit(&cfg_vsnetscr, vsnetscrebLoad, vsnetscrebRegions, vsnetscrebFill);
}

struct BurnDriver BurnDrvVsnetscreb = {
	"vsnetscreb", "vsnetscr", "konamigx", NULL, "1996",
	"Versus Net Soccer (ver EAB)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, vsnetscrebRomInfo, vsnetscrebRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	VsnetscrebInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Versus Net Soccer (ver UAB)

static struct BurnRomInfo vsnetscruRomDesc[] = {
	{ "627uab03.29m",   0x080000, 0x53ca7eec, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "627uab02.31m",   0x080000, 0xc352cc6f, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "627a05.29r",     0x100000, 0xbe4e7b3c, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "627a04.31r",     0x100000, 0x17334e9a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "627b06.9m",      0x020000, 0xc8337b9d, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "627b07.7m",      0x020000, 0xd7d92579, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "627a21.11r",     0x100000, 0xd0755fb8, 3 | BRF_GRA           }, //  6 tiles
	{ "627a20.11m",     0x100000, 0xf68b28f2, 3 | BRF_GRA           }, //  7
	{ "627a19.14r",     0x400000, 0x39989087, 4 | BRF_GRA           }, //  8 sprites
	{ "627a15.18r",     0x400000, 0x94c557e9, 4 | BRF_GRA           }, //  9
	{ "627a11.23r",     0x400000, 0x8185b19f, 4 | BRF_GRA           }, // 10
	{ "627a17.16r",     0x400000, 0x5c79a0a5, 4 | BRF_GRA           }, // 11
	{ "627a13.21r",     0x400000, 0x934c758b, 4 | BRF_GRA           }, // 12
	{ "627a09.25r",     0x400000, 0x980b0f87, 4 | BRF_GRA           }, // 13
	{ "627a24.22h",     0x200000, 0x2cd73305, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "627a23.7r",      0x400000, 0xd70c59dd, 5 | BRF_SND           }, // 15 k054539 samples
};

STDROMPICKEXT(vsnetscru, vsnetscru, konamigx)
STD_ROM_FN(vsnetscru)

static const GxLoad vsnetscruLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0xc00000, 2, 4, 0 },
	{ 3, 0xc00002, 2, 4, 0 },
	{ 3, 0xc00004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 vsnetscruRegions[8] = { 0x800000, 0x40000, 0x500000, 0x1800000, 0x400000, 0x0, 0x200000, 0x0 };
static const UINT8 vsnetscruFill[8] = { 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00 };

static INT32 VsnetscruInit()
{
	return GxInit(&cfg_vsnetscr, vsnetscruLoad, vsnetscruRegions, vsnetscruFill);
}

struct BurnDriver BurnDrvVsnetscru = {
	"vsnetscru", "vsnetscr", "konamigx", NULL, "1996",
	"Versus Net Soccer (ver UAB)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, vsnetscruRomInfo, vsnetscruRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	VsnetscruInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Versus Net Soccer (ver AAA)

static struct BurnRomInfo vsnetscraRomDesc[] = {
	{ "627aaa03.29m",   0x080000, 0x50e23a50, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "627aaa02.31m",   0x080000, 0xe3d21afe, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "627a05.29r",     0x100000, 0xbe4e7b3c, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "627a04.31r",     0x100000, 0x17334e9a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "627b06.9m",      0x020000, 0xc8337b9d, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "627b07.7m",      0x020000, 0xd7d92579, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "627a21.11r",     0x100000, 0xd0755fb8, 3 | BRF_GRA           }, //  6 tiles
	{ "627a20.11m",     0x100000, 0xf68b28f2, 3 | BRF_GRA           }, //  7
	{ "627a19.14r",     0x400000, 0x39989087, 4 | BRF_GRA           }, //  8 sprites
	{ "627a15.18r",     0x400000, 0x94c557e9, 4 | BRF_GRA           }, //  9
	{ "627a11.23r",     0x400000, 0x8185b19f, 4 | BRF_GRA           }, // 10
	{ "627a17.16r",     0x400000, 0x5c79a0a5, 4 | BRF_GRA           }, // 11
	{ "627a13.21r",     0x400000, 0x934c758b, 4 | BRF_GRA           }, // 12
	{ "627a09.25r",     0x400000, 0x980b0f87, 4 | BRF_GRA           }, // 13
	{ "627a24.22h",     0x200000, 0x2cd73305, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "627a23.7r",      0x400000, 0xd70c59dd, 5 | BRF_SND           }, // 15 k054539 samples
};

STDROMPICKEXT(vsnetscra, vsnetscra, konamigx)
STD_ROM_FN(vsnetscra)

static const GxLoad vsnetscraLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0xc00000, 2, 4, 0 },
	{ 3, 0xc00002, 2, 4, 0 },
	{ 3, 0xc00004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 vsnetscraRegions[8] = { 0x800000, 0x40000, 0x500000, 0x1800000, 0x400000, 0x0, 0x200000, 0x0 };
static const UINT8 vsnetscraFill[8] = { 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00 };

static INT32 VsnetscraInit()
{
	return GxInit(&cfg_vsnetscr, vsnetscraLoad, vsnetscraRegions, vsnetscraFill);
}

struct BurnDriver BurnDrvVsnetscra = {
	"vsnetscra", "vsnetscr", "konamigx", NULL, "1996",
	"Versus Net Soccer (ver AAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, vsnetscraRomInfo, vsnetscraRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	VsnetscraInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Versus Net Soccer (ver JAB)

static struct BurnRomInfo vsnetscrjRomDesc[] = {
	{ "627jab03.29m",   0x080000, 0x68c4bb17, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "627jab02.31m",   0x080000, 0xf10929d7, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "627a05.29r",     0x100000, 0xbe4e7b3c, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "627a04.31r",     0x100000, 0x17334e9a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "627b06.9m",      0x020000, 0xc8337b9d, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "627b07.7m",      0x020000, 0xd7d92579, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "627a21.11r",     0x100000, 0xd0755fb8, 3 | BRF_GRA           }, //  6 tiles
	{ "627a20.11m",     0x100000, 0xf68b28f2, 3 | BRF_GRA           }, //  7
	{ "627a19.14r",     0x400000, 0x39989087, 4 | BRF_GRA           }, //  8 sprites
	{ "627a15.18r",     0x400000, 0x94c557e9, 4 | BRF_GRA           }, //  9
	{ "627a11.23r",     0x400000, 0x8185b19f, 4 | BRF_GRA           }, // 10
	{ "627a17.16r",     0x400000, 0x5c79a0a5, 4 | BRF_GRA           }, // 11
	{ "627a13.21r",     0x400000, 0x934c758b, 4 | BRF_GRA           }, // 12
	{ "627a09.25r",     0x400000, 0x980b0f87, 4 | BRF_GRA           }, // 13
	{ "627a24.22h",     0x200000, 0x2cd73305, 7 | BRF_GRA           }, // 14 PSAC tiles
	{ "627a23.7r",      0x400000, 0xd70c59dd, 5 | BRF_SND           }, // 15 k054539 samples
};

STDROMPICKEXT(vsnetscrj, vsnetscrj, konamigx)
STD_ROM_FN(vsnetscrj)

static const GxLoad vsnetscrjLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0xc00000, 2, 4, 0 },
	{ 3, 0xc00002, 2, 4, 0 },
	{ 3, 0xc00004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 vsnetscrjRegions[8] = { 0x800000, 0x40000, 0x500000, 0x1800000, 0x400000, 0x0, 0x200000, 0x0 };
static const UINT8 vsnetscrjFill[8] = { 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00 };

static INT32 VsnetscrjInit()
{
	return GxInit(&cfg_vsnetscr, vsnetscrjLoad, vsnetscrjRegions, vsnetscrjFill);
}

struct BurnDriver BurnDrvVsnetscrj = {
	"vsnetscrj", "vsnetscr", "konamigx", NULL, "1996",
	"Versus Net Soccer (ver JAB)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, vsnetscrjRomInfo, vsnetscrjRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	VsnetscrjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	576, 224, 4, 3
};

// Run and Gun 2 (ver UAA)

static struct BurnRomInfo rungun2RomDesc[] = {
	{ "505uaa03.27b",   0x080000, 0xad7f9ded, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "505uaa02.31b",   0x080000, 0xcfca23f7, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "505a05.29r",     0x100000, 0x5da5d695, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "505a04.31r",     0x100000, 0x11a73f01, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "505a06.9m",      0x020000, 0x920013f1, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "505a07.7m",      0x020000, 0x5641c603, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "505a21.11r",     0x100000, 0x03fda175, 3 | BRF_GRA           }, //  6 tiles
	{ "505a20.11m",     0x100000, 0xa6a300fb, 3 | BRF_GRA           }, //  7
	{ "505a19.14r",     0x200000, 0xffde4f17, 4 | BRF_GRA           }, //  8 sprites
	{ "505a15.18r",     0x200000, 0xd9ab1e6c, 4 | BRF_GRA           }, //  9
	{ "505a11.23r",     0x200000, 0x75c13df0, 4 | BRF_GRA           }, // 10
	{ "505a17.16r",     0x200000, 0x8176f2f5, 4 | BRF_GRA           }, // 11
	{ "505a13.21r",     0x200000, 0xe60c5191, 4 | BRF_GRA           }, // 12
	{ "505a09.25r",     0x200000, 0x3e1d5a15, 4 | BRF_GRA           }, // 13
	{ "505a18.18m",     0x200000, 0xc12bacfe, 4 | BRF_GRA           }, // 14
	{ "505a14.14m",     0x200000, 0x356a75b0, 4 | BRF_GRA           }, // 15
	{ "505a10.23m",     0x200000, 0xfc315ee0, 4 | BRF_GRA           }, // 16
	{ "505a16.16m",     0x200000, 0xca9c2193, 4 | BRF_GRA           }, // 17
	{ "505a12.21m",     0x200000, 0x421d5034, 4 | BRF_GRA           }, // 18
	{ "505a08.25m",     0x200000, 0x442ed3ec, 4 | BRF_GRA           }, // 19
	{ "505a24.22h",     0x200000, 0x70e906da, 7 | BRF_GRA           }, // 20 PSAC tiles
	{ "505a23.7r",      0x200000, 0x67f03445, 5 | BRF_SND           }, // 21 k054539 samples
	{ "505a22.9r",      0x200000, 0xc2b67a9d, 5 | BRF_SND           }, // 22
};

STDROMPICKEXT(rungun2, rungun2, konamigx)
STD_ROM_FN(rungun2)

static const GxLoad rungun2Load[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 3, 0xc00000, 2, 4, 0 },
	{ 3, 0xc00002, 2, 4, 0 },
	{ 3, 0xc00004, 2, 4, 0 },
	{ 3, 0x1200000, 2, 4, 0 },
	{ 3, 0x1200002, 2, 4, 0 },
	{ 3, 0x1200004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 rungun2Regions[8] = { 0x800000, 0x40000, 0x600000, 0x1800000, 0x400000, 0x0, 0x200000, 0x0 };
static const UINT8 rungun2Fill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 Rungun2Init()
{
	return GxInit(&cfg_rungun2, rungun2Load, rungun2Regions, rungun2Fill);
}

struct BurnDriver BurnDrvRungun2 = {
	"rungun2", NULL, "konamigx", NULL, "1996",
	"Run and Gun 2 (ver UAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSMISC, 0,
	NULL, rungun2RomInfo, rungun2RomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	Rungun2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Slam Dunk 2 (ver JAA)

static struct BurnRomInfo slamdnk2RomDesc[] = {
	{ "505jaa03.29m",   0x080000, 0x52513794, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "505jaa02.31m",   0x080000, 0x9f72d48e, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "505a05.29r",     0x100000, 0x5da5d695, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "505a04.31r",     0x100000, 0x11a73f01, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "505a06.9m",      0x020000, 0x920013f1, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "505a07.7m",      0x020000, 0x5641c603, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "505a21.11r",     0x100000, 0x03fda175, 3 | BRF_GRA           }, //  6 tiles
	{ "505a20.11m",     0x100000, 0xa6a300fb, 3 | BRF_GRA           }, //  7
	{ "505a19.14r",     0x200000, 0xffde4f17, 4 | BRF_GRA           }, //  8 sprites
	{ "505a15.18r",     0x200000, 0xd9ab1e6c, 4 | BRF_GRA           }, //  9
	{ "505a11.23r",     0x200000, 0x75c13df0, 4 | BRF_GRA           }, // 10
	{ "505a17.16r",     0x200000, 0x8176f2f5, 4 | BRF_GRA           }, // 11
	{ "505a13.21r",     0x200000, 0xe60c5191, 4 | BRF_GRA           }, // 12
	{ "505a09.25r",     0x200000, 0x3e1d5a15, 4 | BRF_GRA           }, // 13
	{ "505a18.18m",     0x200000, 0xc12bacfe, 4 | BRF_GRA           }, // 14
	{ "505a14.14m",     0x200000, 0x356a75b0, 4 | BRF_GRA           }, // 15
	{ "505a10.23m",     0x200000, 0xfc315ee0, 4 | BRF_GRA           }, // 16
	{ "505a16.16m",     0x200000, 0xca9c2193, 4 | BRF_GRA           }, // 17
	{ "505a12.21m",     0x200000, 0x421d5034, 4 | BRF_GRA           }, // 18
	{ "505a08.25m",     0x200000, 0x442ed3ec, 4 | BRF_GRA           }, // 19
	{ "505a24.22h",     0x200000, 0x70e906da, 7 | BRF_GRA           }, // 20 PSAC tiles
	{ "505a23.7r",      0x200000, 0x67f03445, 5 | BRF_SND           }, // 21 k054539 samples
	{ "505a22.9r",      0x200000, 0xc2b67a9d, 5 | BRF_SND           }, // 22
};

STDROMPICKEXT(slamdnk2, slamdnk2, konamigx)
STD_ROM_FN(slamdnk2)

static const GxLoad slamdnk2Load[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0x600000, 2, 4, 0 },
	{ 3, 0x600002, 2, 4, 0 },
	{ 3, 0x600004, 2, 4, 0 },
	{ 3, 0xc00000, 2, 4, 0 },
	{ 3, 0xc00002, 2, 4, 0 },
	{ 3, 0xc00004, 2, 4, 0 },
	{ 3, 0x1200000, 2, 4, 0 },
	{ 3, 0x1200002, 2, 4, 0 },
	{ 3, 0x1200004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ 4, 0x200000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 slamdnk2Regions[8] = { 0x800000, 0x40000, 0x600000, 0x1800000, 0x400000, 0x0, 0x200000, 0x0 };
static const UINT8 slamdnk2Fill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 Slamdnk2Init()
{
	return GxInit(&cfg_rungun2, slamdnk2Load, slamdnk2Regions, slamdnk2Fill);
}

struct BurnDriver BurnDrvSlamdnk2 = {
	"slamdnk2", "rungun2", "konamigx", NULL, "1996",
	"Slam Dunk 2 (ver JAA)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSMISC, 0,
	NULL, slamdnk2RomInfo, slamdnk2RomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	Slamdnk2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};

// Rushing Heroes (ver UAB)

static struct BurnRomInfo rushheroRomDesc[] = {
	{ "605uab03.29m",   0x080000, 0xc5b8d31d, 1 | BRF_PRG | BRF_ESS }, //  0 68020 code
	{ "605uab02.31m",   0x080000, 0x94c3d835, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "605a05.29r",     0x100000, 0x9bca4297, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "605a04.31r",     0x100000, 0xf6788154, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "605a06.9m",      0x020000, 0x9ca03dce, 2 | BRF_PRG | BRF_ESS }, //  4 68000 code
	{ "605a07.7m",      0x020000, 0x3116a8b0, 2 | BRF_PRG | BRF_ESS }, //  5
	{ "605a21.11r",     0x100000, 0x0e5add29, 3 | BRF_GRA           }, //  6 tiles
	{ "605a20.11m",     0x100000, 0xa8fb4288, 3 | BRF_GRA           }, //  7
	{ "605a19.14r",     0x400000, 0x293427d0, 4 | BRF_GRA           }, //  8 sprites
	{ "605a15.18r",     0x400000, 0x19e6e356, 4 | BRF_GRA           }, //  9
	{ "605a11.23r",     0x400000, 0xbc61339c, 4 | BRF_GRA           }, // 10
	{ "605a17.16r",     0x400000, 0x7a8f1cf9, 4 | BRF_GRA           }, // 11
	{ "605a13.21r",     0x400000, 0x9a6dff6d, 4 | BRF_GRA           }, // 12
	{ "605a09.25r",     0x400000, 0x624fd486, 4 | BRF_GRA           }, // 13
	{ "605a18.14m",     0x400000, 0x4d4dbecb, 4 | BRF_GRA           }, // 14
	{ "605a14.18m",     0x400000, 0xb5115d76, 4 | BRF_GRA           }, // 15
	{ "605a10.23m",     0x400000, 0x4f47d434, 4 | BRF_GRA           }, // 16
	{ "605a16.16m",     0x400000, 0xaab542ca, 4 | BRF_GRA           }, // 17
	{ "605a12.21m",     0x400000, 0x194ffad0, 4 | BRF_GRA           }, // 18
	{ "605a08.25m",     0x400000, 0xea80ddfd, 4 | BRF_GRA           }, // 19
	{ "605a24.22h",     0x200000, 0x73f06065, 7 | BRF_GRA           }, // 20 PSAC tiles
	{ "605a23.7r",      0x400000, 0x458ecee1, 5 | BRF_SND           }, // 21 k054539 samples
};

STDROMPICKEXT(rushhero, rushhero, konamigx)
STD_ROM_FN(rushhero)

static const GxLoad rushheroLoad[] = {
	{ 0, 0x200000, 2, 2, 1 },
	{ 0, 0x200002, 2, 2, 1 },
	{ 0, 0x400000, 2, 2, 1 },
	{ 0, 0x400002, 2, 2, 1 },
	{ 1, 0x000000, 1, 1, 0 },
	{ 1, 0x000001, 1, 1, 0 },
	{ 2, 0x000000, 1, 1, 0 },
	{ 2, 0x000001, 1, 1, 0 },
	{ 3, 0x000000, 2, 4, 0 },
	{ 3, 0x000002, 2, 4, 0 },
	{ 3, 0x000004, 2, 4, 0 },
	{ 3, 0xc00000, 2, 4, 0 },
	{ 3, 0xc00002, 2, 4, 0 },
	{ 3, 0xc00004, 2, 4, 0 },
	{ 3, 0x1800000, 2, 4, 0 },
	{ 3, 0x1800002, 2, 4, 0 },
	{ 3, 0x1800004, 2, 4, 0 },
	{ 3, 0x2400000, 2, 4, 0 },
	{ 3, 0x2400002, 2, 4, 0 },
	{ 3, 0x2400004, 2, 4, 0 },
	{ 6, 0x000000, 0, 0, 0 },
	{ 4, 0x000000, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }
};
static const UINT32 rushheroRegions[8] = { 0x800000, 0x40000, 0x600000, 0x3000000, 0x400000, 0x0, 0x200000, 0x0 };
static const UINT8 rushheroFill[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static INT32 RushheroInit()
{
	return GxInit(&cfg_rushhero, rushheroLoad, rushheroRegions, rushheroFill);
}

struct BurnDriver BurnDrvRushhero = {
	"rushhero", NULL, "konamigx", NULL, "1997",
	"Rushing Heroes (ver UAB)\0", NULL, "Konami", "System GX",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 4, HARDWARE_KONAMI_68K_ONLY, GBF_SPORTSFOOTBALL, 0,
	NULL, rushheroRomInfo, rushheroRomName, NULL, NULL, NULL, NULL, Konamigx4pInputInfo, Type3DIPInfo,
	RushheroInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
	384, 224, 4, 3
};
