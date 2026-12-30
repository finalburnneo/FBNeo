// FB Neo Lazer Command driver module
// Based on MAME driver by Juergen Buchmueller

#include "tiles_generic.h"
#include "s2650_intf.h"
#include "dac.h"
#include "stream.h"
#include "burn_pal.h"
#include "burn_artwork.h"
#include <math.h>

#define CPU_CLOCK		(8000000 / 12)
#define TOTAL_LINES		262

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvS2650ROM;
static UINT8 *DrvGfxROM[1];
static UINT8 *DrvVidRAM;

static UINT8 marker_y;
static UINT8 marker_x;
static UINT8 attract;
static UINT8 coin_latch;
static UINT8 previous_coin;
static INT32 sense_count;
static INT32 sense_state;
static INT32 scanline;
static INT32 nExtraCycles;

static INT32 sense_frames;
static INT32 has_marker;
static INT32 has_sound_board;	// medlanes

struct gel_rect {
	INT32 x0, y0, x1, y1;
	INT32 color;
};

static const UINT32 gel_colors[4] = { 0xffffff, 0x33ff1a, 0xffcc1a, 0x2eff2e }; // none, green, yellow, medlanes green

static const gel_rect lazercmd_gel[6] = {
	{  0,  0, 16,  1, 1 }, { 16,  0, 32,  1, 2 },
	{  0,  1, 16, 22, 2 }, { 16,  1, 32, 22, 1 },
	{  0, 22, 16, 23, 1 }, { 16, 22, 32, 23, 2 }
};

static const gel_rect medlanes_gel[1] = {
	{  0,  0, 32, 23, 3 }
};

static const gel_rect *gel;
static INT32 gel_count;

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[8];
static UINT8 DrvJoy4[8];
static UINT8 DrvDips[3];
static UINT8 DrvInputs[4];
static UINT8 DrvReset;

static struct BurnInputInfo LazercmdInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 3,	"p1 coin"		},
	{"Start Novice",	BIT_DIGITAL,	DrvJoy3 + 2,	"p1 start"		},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy1 + 0,	"p1 up"			},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy1 + 1,	"p1 down"		},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy1 + 3,	"p1 left"		},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy1 + 2,	"p1 right"		},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy4 + 1,	"p1 fire 1"		},
	{"P1 Button 2",		BIT_DIGITAL,	DrvJoy4 + 3,	"p1 fire 2"		},

	{"Start Expert",	BIT_DIGITAL,	DrvJoy3 + 1,	"p2 start"		},
	{"P2 Up",			BIT_DIGITAL,	DrvJoy2 + 0,	"p2 up"			},
	{"P2 Down",			BIT_DIGITAL,	DrvJoy2 + 1,	"p2 down"		},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy2 + 3,	"p2 left"		},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy2 + 2,	"p2 right"		},
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy4 + 0,	"p2 fire 1"		},
	{"P2 Button 2",		BIT_DIGITAL,	DrvJoy4 + 2,	"p2 fire 2"		},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"			},
	{"Dips A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"			},
	{"Dips B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"			},
	{"Dips C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"			},
};

STDINPUTINFO(Lazercmd)

static struct BurnInputInfo MedlanesInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 3,	"p1 coin"		},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy3 + 1,	"p1 start"		},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy1 + 3,	"p1 left"		},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy1 + 2,	"p1 right"		},
	{"P1 Throw Fast",	BIT_DIGITAL,	DrvJoy1 + 0,	"p1 fire 1"		},
	{"P1 Throw Slow",	BIT_DIGITAL,	DrvJoy1 + 1,	"p1 fire 2"		},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"			},
	{"Dips A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"			},
	{"Dips B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"			},
	{"Dips C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"			},
};

STDINPUTINFO(Medlanes)

static struct BurnInputInfo BbonkInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 3,	"p1 coin"		},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy3 + 1,	"p1 start"		},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy2 + 0,	"p1 up"			},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy2 + 1,	"p1 down"		},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy2 + 3,	"p1 left"		},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy2 + 2,	"p1 right"		},

	{"P2 Start",		BIT_DIGITAL,	DrvJoy3 + 2,	"p2 start"		},
	{"P2 Up",			BIT_DIGITAL,	DrvJoy1 + 0,	"p2 up"			},
	{"P2 Down",			BIT_DIGITAL,	DrvJoy1 + 1,	"p2 down"		},
	{"P2 Left",			BIT_DIGITAL,	DrvJoy1 + 3,	"p2 left"		},
	{"P2 Right",		BIT_DIGITAL,	DrvJoy1 + 2,	"p2 right"		},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"			},
	{"Dips A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"			},
	{"Dips B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"			},
	{"Dips C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"			},
};

STDINPUTINFO(Bbonk)

static struct BurnDIPInfo LazercmdDIPList[]=
{
	DIP_OFFSET(0x10)
	{0x00, 0xff, 0xff, 0xfb, NULL					},
	{0x01, 0xff, 0xff, 0x07, NULL					},
	{0x02, 0xff, 0xff, 0x01, NULL					},

	{0   , 0xfe, 0   ,    4, "Game Time"			},
	{0x00, 0x01, 0x03, 0x00, "60 seconds"			},
	{0x00, 0x01, 0x03, 0x01, "90 seconds"			},
	{0x00, 0x01, 0x03, 0x02, "120 seconds"			},
	{0x00, 0x01, 0x03, 0x03, "180 seconds"			},

	{0   , 0xfe, 0   ,    2, "Video Invert"			},
	{0x00, 0x01, 0x20, 0x00, "Off"					},
	{0x00, 0x01, 0x20, 0x20, "On"					},

	{0   , 0xfe, 0   ,    2, "Marker Size"			},
	{0x00, 0x01, 0x40, 0x00, "Small"				},
	{0x00, 0x01, 0x40, 0x40, "Large"				},

	{0   , 0xfe, 0   ,    2, "Coinage"				},
	{0x01, 0x01, 0x01, 0x00, "2 Coins/1 Credit"		},
	{0x01, 0x01, 0x01, 0x01, "1 Coin/1 Credit"		},

	{0   , 0xfe, 0   ,    2, "Color Overlay"		},
	{0x02, 0x01, 0x01, 0x00, "Off"					},
	{0x02, 0x01, 0x01, 0x01, "On"					},
};

STDDIPINFO(Lazercmd)

static struct BurnDIPInfo MedlanesDIPList[]=
{
	DIP_OFFSET(0x07)
	{0x00, 0xff, 0xff, 0x9f, NULL					},
	{0x01, 0xff, 0xff, 0x03, NULL					},
	{0x02, 0xff, 0xff, 0x01, NULL					},

	{0   , 0xfe, 0   ,    4, "Throw Time"			},
	{0x00, 0x01, 0x03, 0x01, "3 seconds"			},
	{0x00, 0x01, 0x03, 0x03, "5 seconds"			},
	{0x00, 0x01, 0x03, 0x00, "Off"					},
	{0x00, 0x01, 0x03, 0x02, "Off"					},

	{0   , 0xfe, 0   ,    2, "Video Invert"			},
	{0x00, 0x01, 0x20, 0x00, "Off"					},
	{0x00, 0x01, 0x20, 0x20, "On"					},

	{0   , 0xfe, 0   ,    2, "Marker Size"			},
	{0x00, 0x01, 0x40, 0x00, "Small"				},
	{0x00, 0x01, 0x40, 0x40, "Large"				},

	{0   , 0xfe, 0   ,    2, "Coinage"				},
	{0x01, 0x01, 0x01, 0x00, "2 Coins/1 Credit"		},
	{0x01, 0x01, 0x01, 0x01, "1 Coin/1 Credit"		},

	{0   , 0xfe, 0   ,    2, "Color Overlay"		},
	{0x02, 0x01, 0x01, 0x00, "Off"					},
	{0x02, 0x01, 0x01, 0x01, "On"					},
};

STDDIPINFO(Medlanes)

static struct BurnDIPInfo BbonkDIPList[]=
{
	DIP_OFFSET(0x0c)
	{0x00, 0xff, 0xff, 0xdf, NULL					},
	{0x01, 0xff, 0xff, 0x07, NULL					},
	{0x02, 0xff, 0xff, 0xfe, NULL					},

	{0   , 0xfe, 0   ,    4, "Games to win"			},
	{0x00, 0x01, 0x03, 0x02, "2"					},
	{0x00, 0x01, 0x03, 0x03, "3"					},
	{0x00, 0x01, 0x03, 0x00, "4"					},
	{0x00, 0x01, 0x03, 0x01, "5"					},

	{0   , 0xfe, 0   ,    2, "Video Invert"			},
	{0x00, 0x01, 0x20, 0x00, "Off"					},
	{0x00, 0x01, 0x20, 0x20, "On"					},

	{0   , 0xfe, 0   ,    2, "Coinage"				},
	{0x01, 0x01, 0x01, 0x00, "2 Coins/1 Credit"		},
	{0x01, 0x01, 0x01, 0x01, "1 Coin/1 Credit"		},

	{0   , 0xfe, 0   ,    2, "Demo Sounds"			},
	{0x02, 0x01, 0x01, 0x00, "Partial"				},
	{0x02, 0x01, 0x01, 0x01, "On"					},
};

STDDIPINFO(Bbonk)

// The sound board of Meadows Lanes. There's no schematic of it, so the sounds are only a guess, but
// the timing is from the game:
// bit 4, rolling ball (low)
// bit 5, pin knock
#define BOARD_RATE			48000
#define BOARD_PIN_FREQ		280.0
#define BOARD_CLACKS		14
#define BOARD_LANE_START	0xb4
#define BOARD_LANE_END		0x0c

static Stream stream;

static UINT8 board_control;
static UINT32 board_noise;
static INT32 board_clacks;
static INT32 board_clack_wait;
static double board_roll_volume;
static double board_roll_phase;
static double board_roll_noise;
static double board_distance;
static double board_distance_smooth;
static double board_roll_filter[2][2];
static double board_thump;
static double board_thump_phase;
static double board_burst;
static double board_burst_filter[2];
static double board_pin[2];

static double board_random() // -1.0 to 1.0
{
	board_noise = board_noise * 1664525 + 1013904223;
	return (INT32)board_noise / 2147483648.0;
}

// state variable filter, returns the band-pass output
static double board_bandpass(double *state, double in, double f, double damp)
{
	state[0] += f * state[1];
	state[1] += f * (in - state[0] - damp * state[1]);

	return state[1] * damp;
}

static void board_update(INT16 **streams, INT32 samples)
{
	const double pin_angle = 2.0 * M_PI * BOARD_PIN_FREQ / BOARD_RATE;
	const double pin_decay = exp(-1.0 / (0.030 * BOARD_RATE));
	const double pin_coef1 = 2.0 * pin_decay * cos(pin_angle);
	const double pin_coef2 = pin_decay * pin_decay;
	const double pin_gain = sin(pin_angle);

	const double roll_freq0 = 2.0 * sin(M_PI * 130.0 / BOARD_RATE);
	const double roll_freq1 = 2.0 * sin(M_PI * 340.0 / BOARD_RATE);
	const double distance_step = 1.0 - exp(-1.0 / (0.050 * BOARD_RATE));
	const double roll_lowpass = 1.0 - exp(-2.0 * M_PI * 250.0 / BOARD_RATE);
	const double burst_freq = 2.0 * sin(M_PI * 275.0 / BOARD_RATE);
	const double roll_on = 1.0 - exp(-1.0 / (0.060 * BOARD_RATE));
	const double roll_off = 1.0 - exp(-1.0 / (0.025 * BOARD_RATE));
	const double thump_decay = exp(-1.0 / (0.045 * BOARD_RATE));
	const double burst_decay = exp(-1.0 / (0.050 * BOARD_RATE));

	for (INT32 n = 0; n < samples; n++)
	{
		double noise = board_random();

		// rolling, low noise that goes up and down as the ball turns
		INT32 rolling = (~board_control & 0x10);

		board_roll_volume += ((rolling ? 1.0 : 0.0) - board_roll_volume) * (rolling ? roll_on : roll_off);
		board_roll_phase += 9.0 / BOARD_RATE;
		if (board_roll_phase >= 1.0) board_roll_phase -= 1.0;

		// it gets quieter and duller further down the lane
		board_distance_smooth += (board_distance - board_distance_smooth) * distance_step;

		double nearness = 1.0 - board_distance_smooth;

		board_roll_noise += (noise - board_roll_noise) * roll_lowpass * (0.4 + 0.6 * nearness);

		double roll = board_bandpass(board_roll_filter[0], board_roll_noise, roll_freq0, 0.6) * 5.5;
		roll += board_bandpass(board_roll_filter[1], board_roll_noise, roll_freq1, 0.8) * 3.0;
		roll *= board_roll_volume * (0.75 + 0.25 * sin(2.0 * M_PI * board_roll_phase));
		roll *= 0.20 + 0.80 * nearness * nearness;

		// the ball lands on the lane
		board_thump_phase += (60.0 + 60.0 * board_thump) / BOARD_RATE;
		if (board_thump_phase >= 1.0) board_thump_phase -= 1.0;

		double thump = board_thump * sin(2.0 * M_PI * board_thump_phase);
		board_thump *= thump_decay;

		// the ball hits the pins, and then they hit each other
		double crash = board_bandpass(board_burst_filter, noise, burst_freq, 1.2) * board_burst * 1.1;
		board_burst *= burst_decay;

		double hit = 0.0;

		if (board_clacks > 0 && --board_clack_wait <= 0)
		{
			hit = 0.15 + 0.45 * board_clacks / BOARD_CLACKS;
			board_clacks--;

			// they get further apart, about half a second for all of them
			double wait = 0.008 + 0.050 * (BOARD_CLACKS - board_clacks) / BOARD_CLACKS;
			board_clack_wait = (INT32)(wait * (1.0 + 0.7 * board_random()) * BOARD_RATE);
		}

		double pin = pin_coef1 * board_pin[0] - pin_coef2 * board_pin[1] + hit * pin_gain;
		board_pin[1] = board_pin[0];
		board_pin[0] = pin;
		crash += pin;

		streams[0][n] = BURN_SND_CLIP((INT32)((roll * 0.55 + thump * 0.45 + crash * 0.75) * 16000.0));
	}
}

static void board_reset()
{
	board_control = 0x10;
	board_noise = 1;
	board_clacks = 0;
	board_clack_wait = 0;
	board_roll_volume = 0.0;
	board_roll_phase = 0.0;
	board_roll_noise = 0.0;
	board_distance = 0.0;
	board_distance_smooth = 0.0;
	memset (board_roll_filter, 0, sizeof(board_roll_filter));
	board_thump = 0.0;
	board_thump_phase = 0.0;
	board_burst = 0.0;
	memset (board_burst_filter, 0, sizeof(board_burst_filter));
	memset (board_pin, 0, sizeof(board_pin));
}

static void board_write(UINT8 data)
{
	if (data == board_control) return;

	stream.update();

	if (~data & board_control & 0x10) {
		board_distance = 0.0;
		board_distance_smooth = 0.0;
		board_thump = 1.0;
		board_thump_phase = 0.0;
	}

	if (data & ~board_control & 0x20) {
		board_burst = 1.0;
		board_clacks = BOARD_CLACKS;
		board_clack_wait = 0;
	}

	board_control = data;
}

static void board_ball_position(UINT8 data)
{
	if (board_control & 0x10) return; // not rolling

	stream.update();

	board_distance = (double)(BOARD_LANE_START - data) / (BOARD_LANE_START - BOARD_LANE_END);
	if (board_distance < 0.0) board_distance = 0.0;
	if (board_distance > 1.0) board_distance = 1.0;
}

static void board_scan(INT32 nAction)
{
	stream.scan(nAction);

	SCAN_VAR(board_control);
	SCAN_VAR(board_noise);
	SCAN_VAR(board_clacks);
	SCAN_VAR(board_clack_wait);
	SCAN_VAR(board_roll_volume);
	SCAN_VAR(board_roll_phase);
	SCAN_VAR(board_roll_noise);
	SCAN_VAR(board_distance);
	SCAN_VAR(board_distance_smooth);
	SCAN_VAR(board_roll_filter);
	SCAN_VAR(board_thump);
	SCAN_VAR(board_thump_phase);
	SCAN_VAR(board_burst);
	SCAN_VAR(board_burst_filter);
	SCAN_VAR(board_pin);
}

static void lazercmd_write(UINT16 address, UINT8 data)
{
	switch (address)
	{
		case 0x1f00:
			if (has_sound_board) {
				board_write(data);
				return;
			}
			DACWrite(0, (data & 0x80) ? 0xff : 0); // lazercmd running man
			DACWrite(1, (data & 0x40) ? 0xff : 0); // lazercmd tank engine
			DACWrite(2, (data & 0x20) ? 0xff : 0); // explosion, tone in bbonk
			DACWrite(3, (data & 0x10) ? 0xff : 0); // gun, tone in bbonk
		return;

		case 0x1f01:
			marker_y = data;
			if (has_sound_board) board_ball_position(data);
		return;

		case 0x1f02:
			marker_x = data;
		return;

		case 0x1f03:
			attract = data; // bit 0 attract mode, bit 5 inverts the video
			if (data & 0x10) coin_latch = 0;
		return;
	}
}

static UINT8 lazercmd_read(UINT16 address)
{
	switch (address)
	{
		case 0x1f00:
			return DrvInputs[0];

		case 0x1f01:
			return DrvInputs[1];

		case 0x1f02:
			return DrvInputs[3];

		case 0x1f03:
			return (DrvInputs[2] & 0x06) | (DrvDips[1] & 0x01) | (coin_latch ? 0x08 : 0);

		case 0x1f04: // vertical counter, high bits are reversed
			return ((scanline & 0x10) >> 1) | ((scanline & 0x20) >> 3) | ((scanline & 0x40) >> 5) | ((scanline & 0x80) >> 7);

		case 0x1f05:
			return scanline & 0x0f;

		case 0x1f06:
			return marker_x;

		case 0x1f07:
			return marker_y;
	}

	return 0;
}

static UINT8 lazercmd_read_port(UINT16 port)
{
	switch (port & 0x1ff)
	{
		case S2650_DATA_PORT:
			return DrvDips[0] & 0x0f;
	}

	return 0;
}

static tilemap_callback( bg )
{
	// the first row of characters isn't displayed, it's used by the cpu
	TILE_SET_INFO(0, DrvVidRAM[0x20 + offs], ((DrvDips[0] ^ attract) & 0x20) ? 1 : 0, 0);
}

static INT32 DrvDoReset()
{
	memset (AllRam, 0, RamEnd - AllRam);

	s2650Open(0);
	s2650Reset();
	s2650SetIRQLine(1, CPU_IRQSTATUS_NONE);
	s2650Close();

	if (has_sound_board) {
		board_reset();
	} else {
		DACReset(); // all
	}

	marker_y = 0;
	marker_x = 0;
	attract = 0;
	coin_latch = 0;
	previous_coin = 0;
	sense_count = 0;
	sense_state = 0;
	scanline = 0;
	nExtraCycles = 0;

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvS2650ROM		= Next; Next += 0x001800;

	DrvGfxROM[0]	= Next; Next += 0x005000;

	BurnPalette		= (UINT32*)Next; Next += 0x0020 * sizeof(UINT32);

	AllRam			= Next;

	DrvVidRAM		= Next; Next += 0x000300;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 DrvGfxDecode()
{
	INT32 Plane[1]  = { 0 };
	INT32 XOffs[8]  = { STEP8(0,1) };
	INT32 YOffs[10] = { STEP8(0,8), STEP2(64,8) };

	UINT8 *tmp = (UINT8*)BurnMalloc(0xa00);
	if (tmp == NULL) {
		return 1;
	}

	// The characters are 8x8, but each row has 10 lines. The top 2 bits of the video ram
	// add a line to the bottom (bit 6) and to the right (bit 7) of the character.
	for (INT32 i = 0; i < 0x100; i++)
	{
		for (INT32 y = 0; y < 10; y++)
		{
			UINT8 data = (y < 8) ? DrvGfxROM[0][(i & 0x3f) * 8 + y] : 0xff;

			if ((i & 0x40) && y == 9) data = 0;
			if (i & 0x80) data &= 0xfe;

			tmp[i * 10 + y] = data;
		}
	}

	GfxDecode(0x0100, 1, 8, 10, Plane, XOffs, YOffs, 80, tmp, DrvGfxROM[0]);

	BurnFree(tmp);

	return 0;
}

static INT32 DrvLoadRoms()
{
	char* pRomName;
	struct BurnRomInfo ri;

	UINT8 *pLoad = DrvS2650ROM;

	for (INT32 i = 0; !BurnDrvGetRomName(&pRomName, i, 0); i++)
	{
		BurnDrvGetRomInfo(&ri, i);

		if ((ri.nType & 7) == 1) // high, low
		{
			if (pLoad == DrvS2650ROM + 0x0c00) pLoad += 0x0400; // medlanes

			if (BurnLoadRomExt(pLoad, i + 0, 1, LD_HI_NIBBLE | LD_INVERT)) return 1;
			if (BurnLoadRomExt(pLoad, i + 1, 1, LD_LO_NIBBLE | LD_INVERT)) return 1;

			pLoad += ri.nLen;
			i++;
			continue;
		}

		if ((ri.nType & 7) == 2)
		{
			if (BurnLoadRom(DrvGfxROM[0], i, 1)) return 1;
			continue;
		}
	}

	return 0;
}

// The gel goes to BurnArtwork, it's used when artwork is on and there's no artwork file for the
// game. When artwork is off, gel_draw() gits 'r dun!
static void gel_register()
{
	BurnArtworkShape shapes[6];

	for (INT32 i = 0; i < gel_count; i++)
	{
		shapes[i].nType = BURN_ARTWORK_SHAPE_RECT;
		shapes[i].x0 = gel[i].x0;
		shapes[i].y0 = gel[i].y0;
		shapes[i].x1 = gel[i].x1;
		shapes[i].y1 = gel[i].y1;
		shapes[i].nColor = gel_colors[gel[i].color];
	}

	BurnArtworkSetBuiltinOverlay(shapes, gel_count, 0, 0, 32, 23);
}

static INT32 DrvInit()
{
	BurnAllocMemIndex();

	{
		if (DrvLoadRoms()) return 1;

		if (DrvGfxDecode()) return 1;
	}

	s2650Init(0);
	s2650Open(0);
	s2650MapMemory(DrvS2650ROM,		0x0000, 0x17ff, MAP_ROM);
	s2650MapMemory(DrvVidRAM,		0x1c00, 0x1eff, MAP_RAM); // 00-1f ram, 20-2ff vidram
	s2650SetWriteHandler(lazercmd_write);
	s2650SetReadHandler(lazercmd_read);
	s2650SetInHandler(lazercmd_read_port);
	s2650Close();

	if (has_sound_board) {
		stream.init(BOARD_RATE, nBurnSoundRate, 1, 0, board_update);
		stream.set_buffered(s2650TotalCycles, CPU_CLOCK);
	} else {
		for (INT32 i = 0; i < 4; i++) {
			DACInit(i, 0, 0, s2650TotalCycles, CPU_CLOCK);
			DACSetRoute(i, 0.35, BURN_SND_ROUTE_BOTH);
		}

		DACDCBlock(1);
	}

	GenericTilesInit();
	GenericTilemapInit(0, TILEMAP_SCAN_ROWS, bg_map_callback, 8, 10, 32, 23);
	GenericTilemapSetGfx(0, DrvGfxROM[0], 1, 8, 10, 0x5000, 0, 1);

	if (gel) gel_register();

	DrvDoReset();

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	s2650Exit();

	if (has_sound_board) {
		stream.exit();
	} else {
		DACExit();
	}

	BurnFreeMemIndex();

	sense_frames = 0;
	has_marker = 0;
	has_sound_board = 0;
	gel = NULL;
	gel_count = 0;

	return 0;
}

static void DrvPaletteInit()
{
	static const UINT8 pens[5] = { 0xb0, 0x00, 0x00, 0xb0, 0xff }; // normal, inverted, marker

	for (INT32 i = 0; i < 4 * 8; i++)
	{
		INT32 pen = ((i & 7) < 5) ? pens[i & 7] : 0;
		UINT32 color = gel_colors[i >> 3];

		INT32 r = pen * ((color >> 16) & 0xff) / 255;
		INT32 g = pen * ((color >>  8) & 0xff) / 255;
		INT32 b = pen * ((color >>  0) & 0xff) / 255;

		BurnPalette[i] = BurnHighCol(r, g, b, 0);
	}
}

static void draw_marker()
{
	INT32 sx = marker_x - 1; // 1 pixel behind the characters
	INT32 sy = ((marker_y & 0x07) << 1) + (marker_y >> 3) * 10 - 10;
	INT32 size = (DrvDips[0] & 0x40) ? 4 : 2;

	for (INT32 y = sy; y < sy + 2; y++)
	{
		if (y < 0 || y >= nScreenHeight) continue;

		for (INT32 x = sx; x < sx + size; x++)
		{
			if (x < 0 || x >= nScreenWidth) continue;

			pTransDraw[y * nScreenWidth + x] = 4;
		}
	}
}

static void gel_draw()
{
	for (INT32 i = 0; i < gel_count; i++)
	{
		for (INT32 y = gel[i].y0 * 10; y < gel[i].y1 * 10; y++)
		{
			UINT16 *dst = pTransDraw + y * nScreenWidth;

			for (INT32 x = gel[i].x0 * 8; x < gel[i].x1 * 8; x++)
			{
				dst[x] += gel[i].color * 8;
			}
		}
	}
}

static INT32 DrvDraw()
{
	if (BurnRecalc) {
		DrvPaletteInit();
		BurnRecalc = 0;
	}

	BurnTransferClear(1); // black

	if (nBurnLayer & 1) GenericTilemapDraw(0, pTransDraw, 0);

	if (has_marker && (nSpriteEnable & 1)) draw_marker();

	if (gel) {
		BurnArtworkShowBuiltinOverlay(DrvDips[2] & 1);

		if ((DrvDips[2] & 1) && !BurnArtworkActive()) gel_draw();
	}

	BurnTransferCopy(BurnPalette);

	return 0;
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset();
	}

	s2650NewFrame();

	{
		memset (DrvInputs, 0xff, sizeof(DrvInputs));

		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
			DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
			DrvInputs[3] ^= (DrvJoy4[i] & 1) << i;
		}

		if (has_marker == 0) {
			DrvInputs[3] = (DrvInputs[3] & ~0x01) | (DrvDips[2] & 0x01); // bbonk demo sounds

			// bbonk goes bonkers w/2 directions at once
			ProcessJoystick(&DrvInputs[1], 0, 0,1,3,2, INPUT_4WAY | INPUT_CLEAROPPOSITES | INPUT_ISACTIVELOW);
			ProcessJoystick(&DrvInputs[0], 1, 0,1,3,2, INPUT_4WAY | INPUT_CLEAROPPOSITES | INPUT_ISACTIVELOW);
		}

		if (has_sound_board) {
			// medlanes has separate buttons for the hook, but it only looks at them when the ball
			// is rolling, and the bowler can't move then. so left / right are used for both
			DrvInputs[1] = 0xfc | ((DrvInputs[0] >> 3) & 0x01) | ((DrvInputs[0] >> 1) & 0x02);
		}

		// the game can take a while to get to the coin, so there's a latch for it
		UINT8 coin = DrvJoy3[3] & 1;
		if (coin && !previous_coin) coin_latch = 1;
		previous_coin = coin;
	}

	INT32 nInterleave = TOTAL_LINES;
	INT32 nCyclesTotal[1] = { CPU_CLOCK / 60 };
	INT32 nCyclesDone[1] = { nExtraCycles };

	s2650Open(0);
	s2650Idle(nExtraCycles);

	if (sense_frames && ++sense_count >= sense_frames)
	{
		sense_count = 0;
		sense_state ^= 1;
		s2650SetIRQLine(1 /*sense*/, sense_state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
	}

	for (INT32 i = 0; i < nInterleave; i++)
	{
		scanline = i;

		CPU_RUN(0, s2650);
	}

	if (pBurnSoundOut) {
		if (has_sound_board) {
			stream.render(pBurnSoundOut, nBurnSoundLen);
		} else {
			DACUpdate(pBurnSoundOut, nBurnSoundLen);
		}
	}

	nExtraCycles = nCyclesDone[0] - nCyclesTotal[0];

	s2650Close();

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

	if (nAction & ACB_VOLATILE)
	{
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");

		s2650Scan(nAction);

		if (has_sound_board) {
			board_scan(nAction);
		} else {
			DACScan(nAction, pnMin);
		}

		SCAN_VAR(marker_y);
		SCAN_VAR(marker_x);
		SCAN_VAR(attract);
		SCAN_VAR(coin_latch);
		SCAN_VAR(previous_coin);
		SCAN_VAR(sense_count);
		SCAN_VAR(sense_state);
		SCAN_VAR(nExtraCycles);
	}

	return 0;
}


// Lazer Command

static struct BurnRomInfo lazercmdRomDesc[] = {
	{ "lc.e5",			0x000400, 0x56dc7a40,  1 | BRF_PRG | BRF_ESS },	//  0 s2650 Code
	{ "lc.f5",			0x000400, 0xfc5b38a4,  1 | BRF_PRG | BRF_ESS },	//  1 
	{ "lc.e6",			0x000400, 0xb1ef0aa2,  1 | BRF_PRG | BRF_ESS },	//  2 
	{ "lc.f6",			0x000400, 0x26eaee21,  1 | BRF_PRG | BRF_ESS },	//  3 
	{ "lc.e7",			0x000400, 0x8e6ffc97,  1 | BRF_PRG | BRF_ESS },	//  4 
	{ "lc.f7",			0x000400, 0x9ec3534d,  1 | BRF_PRG | BRF_ESS },	//  5 

	{ "lc.b8",			0x000200, 0x6d708edd,  2 | BRF_GRA },			//  6 Characters
};

STD_ROM_PICK(lazercmd)
STD_ROM_FN(lazercmd)

static INT32 LazercmdInit()
{
	sense_frames = 60; // each change of the sense line is a second of the game time
	has_marker = 1;
	gel = lazercmd_gel;
	gel_count = 6;

	return DrvInit();
}

struct BurnDriver BurnDrvLazercmd = {
	"lazercmd", NULL, NULL, NULL, "1976",
	"Lazer Command\0", NULL, "Meadows Games, Inc.", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_MAZE | GBF_SHOOT, 0,
	NULL, lazercmdRomInfo, lazercmdRomName, NULL, NULL, NULL, NULL, LazercmdInputInfo, LazercmdDIPInfo,
	LazercmdInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 0x20,
	256, 230, 4, 3
};


// Meadows Lanes

static struct BurnRomInfo medlanesRomDesc[] = {
	{ "medlanes.2a",	0x000400, 0x9c77566a,  1 | BRF_PRG | BRF_ESS },	//  0 s2650 Code
	{ "medlanes.3a",	0x000400, 0x22bc56a6,  1 | BRF_PRG | BRF_ESS },	//  1 
	{ "medlanes.2b",	0x000400, 0x7841b1a9,  1 | BRF_PRG | BRF_ESS },	//  2 
	{ "medlanes.3b",	0x000400, 0x6616dbef,  1 | BRF_PRG | BRF_ESS },	//  3 
	{ "medlanes.2c",	0x000400, 0xa359b5b8,  1 | BRF_PRG | BRF_ESS },	//  4 
	{ "medlanes.3c",	0x000400, 0xb3db0f3d,  1 | BRF_PRG | BRF_ESS },	//  5 
	{ "medlanes.1a",	0x000400, 0x0d57c596,  1 | BRF_PRG | BRF_ESS },	//  6 
	{ "medlanes.4a",	0x000400, 0x30d495e9,  1 | BRF_PRG | BRF_ESS },	//  7 
	{ "medlanes.1b",	0x000400, 0x1d451630,  1 | BRF_PRG | BRF_ESS },	//  8 
	{ "medlanes.4b",	0x000400, 0xa4abb5db,  1 | BRF_PRG | BRF_ESS },	//  9 

	{ "medlanes.8b",	0x000200, 0x44e5de8f,  2 | BRF_GRA },			// 10 Characters
};

STD_ROM_PICK(medlanes)
STD_ROM_FN(medlanes)

static INT32 MedlanesInit()
{
	sense_frames = 40; // the 3 / 5 seconds throw time is 5 / 8 changes, and the first one is shorter
	has_marker = 1;
	has_sound_board = 1;
	gel = medlanes_gel;
	gel_count = 1;

	return DrvInit();
}

struct BurnDriver BurnDrvMedlanes = {
	"medlanes", NULL, NULL, NULL, "1977",
	"Meadows Lanes\0", NULL, "Meadows Games, Inc.", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_SPORTSMISC, 0,
	NULL, medlanesRomInfo, medlanesRomName, NULL, NULL, NULL, NULL, MedlanesInputInfo, MedlanesDIPInfo,
	MedlanesInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 0x20,
	256, 230, 4, 3
};


// Bigfoot Bonkers

static struct BurnRomInfo bbonkRomDesc[] = {
	{ "bbonk.e5",		0x000400, 0xd032baa0,  1 | BRF_PRG | BRF_ESS },	//  0 s2650 Code
	{ "bbonk.f5",		0x000400, 0x748e8c7f,  1 | BRF_PRG | BRF_ESS },	//  1 
	{ "bbonk.e6",		0x000400, 0x71df0e25,  1 | BRF_PRG | BRF_ESS },	//  2 
	{ "bbonk.f6",		0x000400, 0x5ce183ed,  1 | BRF_PRG | BRF_ESS },	//  3 

	{ "bbonk.b8",		0x000200, 0x5ac34260,  2 | BRF_GRA },			//  4 Characters
};

STD_ROM_PICK(bbonk)
STD_ROM_FN(bbonk)

static INT32 BbonkInit()
{
	sense_frames = 0;
	has_marker = 0;
	gel = NULL;
	gel_count = 0;

	return DrvInit();
}

struct BurnDriver BurnDrvBbonk = {
	"bbonk", NULL, NULL, NULL, "1976",
	"Bigfoot Bonkers\0", NULL, "Meadows Games, Inc.", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_MAZE, 0,
	NULL, bbonkRomInfo, bbonkRomName, NULL, NULL, NULL, NULL, BbonkInputInfo, BbonkDIPInfo,
	BbonkInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 0x20,
	256, 230, 4, 3
};
