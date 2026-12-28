// FB Neo Atari Drag Race driver module
// Based on MAME driver by Stefan Jokisch

#include "tiles_generic.h"
#include "m6800_intf.h"
#include "watchdog.h"
#include "burn_pal.h"
#include "burn_gun.h"
#include "burn_shift.h"
#include "burn_artwork.h"
#include "stream.h"
#include "rescap.h"
#include <math.h>

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvM6800ROM;
static UINT8 *DrvGfxROM[2];
static UINT8 *DrvGelMap;
static UINT8 *DrvM6800RAM;
static UINT8 *DrvVidRAM;
static UINT8 *DrvPosRAM;

static UINT8 latch[4];
static UINT8 gear[2];
static UINT8 gear_flash[2];
static UINT8 gear_previous[2];
static UINT8 race_lights;
static UINT8 wheel[2];
static UINT8 wheel_hold[2];
static UINT8 wheel_stick[2];
static INT32 wheel_ignore[2];

static INT32 scanline;
static INT32 nExtraCycles;

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[8];
static UINT8 DrvJoy4[8];
static INT16 Analog[2];
static UINT8 DrvDips[4];
static UINT8 DrvInputs[3];
static UINT8 DrvReset;

#define A(a, b, c, d) { a, b, (UINT8*)(c), d }

static struct BurnInputInfo DragraceInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy3 + 2,	"p1 coin"		},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy3 + 4,	"p1 start"		},
	{"P1 Up",			BIT_DIGITAL,	DrvJoy4 + 0,	"p1 up"			},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy4 + 1,	"p1 down"		},
	{"P1 Gas",			BIT_DIGITAL,	DrvJoy1 + 0,	"p1 fire 1"		},
	{"P1 Gear Up",		BIT_DIGITAL,	DrvJoy4 + 4,	"p1 fire 2"		},
	{"P1 Gear Down",	BIT_DIGITAL,	DrvJoy4 + 5,	"p1 fire 3"		},
	A("P1 Wheel",		BIT_ANALOG_REL,	&Analog[0],		"p1 y-axis"		),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy3 + 3,	"p2 coin"		},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy3 + 5,	"p2 start"		},
	{"P2 Up",			BIT_DIGITAL,	DrvJoy4 + 2,	"p2 up"			},
	{"P2 Down",			BIT_DIGITAL,	DrvJoy4 + 3,	"p2 down"		},
	{"P2 Gas",			BIT_DIGITAL,	DrvJoy2 + 0,	"p2 fire 1"		},
	{"P2 Gear Up",		BIT_DIGITAL,	DrvJoy4 + 6,	"p2 fire 2"		},
	{"P2 Gear Down",	BIT_DIGITAL,	DrvJoy4 + 7,	"p2 fire 3"		},
	A("P2 Wheel",		BIT_ANALOG_REL,	&Analog[1],		"p2 y-axis"		),

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"			},
	{"Dips A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"			},
	{"Dips B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"			},
	{"Dips C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"			},
	{"Dips D",			BIT_DIPSWITCH,	DrvDips + 3,	"dip"			},
};

STDINPUTINFO(Dragrace)

#undef A

static struct BurnDIPInfo DragraceDIPList[]=
{
	DIP_OFFSET(0x11)
	{0x00, 0xff, 0xff, 0xbf, NULL					},
	{0x01, 0xff, 0xff, 0xbf, NULL					},
	{0x02, 0xff, 0xff, 0x40, NULL					},
	{0x03, 0xff, 0xff, 0x03, NULL					},

	{0   , 0xfe, 0   ,    2, "Service Mode"			},
	{0x00, 0x01, 0x20, 0x20, "Off"					},
	{0x00, 0x01, 0x20, 0x00, "On"					},

	{0   , 0xfe, 0   ,    4, "Extended Play"		},
	{0x00, 0x01, 0xc0, 0x00, "6.9 seconds"			},
	{0x00, 0x01, 0xc0, 0x80, "5.9 seconds"			},
	{0x00, 0x01, 0xc0, 0x40, "4.9 seconds"			},
	{0x00, 0x01, 0xc0, 0xc0, "Never"				},

	{0   , 0xfe, 0   ,    3, "Number Of Heats"		},
	{0x01, 0x01, 0xc0, 0xc0, "3"					},
	{0x01, 0x01, 0xc0, 0x80, "4"					},
	{0x01, 0x01, 0xc0, 0x00, "5"					},

	{0   , 0xfe, 0   ,    4, "Coinage"				},
	{0x02, 0x01, 0xc0, 0xc0, "2 Coins/1 Credit"		},
	{0x02, 0x01, 0xc0, 0x40, "1 Coin/1 Credit"		},
	{0x02, 0x01, 0xc0, 0x80, "1 Coin/2 Credits"		},
	{0x02, 0x01, 0xc0, 0x00, "Free Play"			},

	{0   , 0xfe, 0   ,    2, "Color Overlay"		},
	{0x03, 0x01, 0x01, 0x00, "Off"					},
	{0x03, 0x01, 0x01, 0x01, "On"					},

	{0   , 0xfe, 0   ,    2, "Tachometers"			},
	{0x03, 0x01, 0x02, 0x00, "Off"					},
	{0x03, 0x01, 0x02, 0x02, "On"					},
};

STDDIPINFO(Dragrace)

#define MASTER_CLOCK	12096000
#define CPU_CLOCK		(MASTER_CLOCK / 12)
#define LINE_CYCLES		64
#define TOTAL_LINES		262
#define VBLANK_LINE		240

#define LINE_SAMPLES	6
#define SOUND_RATE		(CPU_CLOCK / LINE_CYCLES * LINE_SAMPLES)

#define LEVEL_TONE		593.8
#define LEVEL_MOTOR		581.6
#define LEVEL_EXPLODE	1000.0
#define LEVEL_SCREECH	407.8 
#define LEVEL_OUTPUT	(65534.0 / (LEVEL_TONE + LEVEL_MOTOR + LEVEL_EXPLODE + 57.6))

static Stream stream;

static double motor_scale[2];		// "Motor RPM" adjusters
static double motor_rpm[2];
static double motor_phase[2][3];
static double motor_cap[2][3];
static double explode_level[2];
static double explode_cap[2];
static double screech_cap;
static double screech_phase;
static INT32 noise_shift;
static INT32 noise_out;
static INT32 noise_count;
static INT32 tone_count;

static inline double rc_charge(double rc)
{
	return 1.0 - exp(-1.0 / (rc * SOUND_RATE));
}

static void sound_update(INT16 **streams, INT32 samples)
{
	// the 555 clock is divided by 12, with 1/6, 1/4 and 1/3 of it mixed together
	static const double motor_mult[3] = { 2.0, 3.0, 4.0 };
	static const double motor_duty[3] = { 0.5, 0.5, 1.0 / 3 };

	const double rpm_charge		= rc_charge(119898 * CAP_U(2.2));
	const double motor_charge	= rc_charge(RES_K(10) * CAP_U(0.1));
	const double explode_charge	= rc_charge(RES_K(1.5) * CAP_U(0.22));
	const double screech_charge	= rc_charge(RES_K(1) * CAP_U(10));

	const INT32 attract = latch[1] & 0x10; // low in attract mode, turns everything off
	const INT32 lotone = latch[1] & 0x20;
	const INT32 hitone = latch[3] & 0x20;

	for (INT32 i = 0; i < samples; i++)
	{
		// lotone is 32V, hitone is 4V
		double tone = 0.0;
		if (lotone) tone += ((tone_count / (LINE_SAMPLES * 32)) & 1) ? (LEVEL_TONE / 2) : -(LEVEL_TONE / 2);
		if (hitone) tone += ((tone_count / (LINE_SAMPLES * 4)) & 1) ? (LEVEL_TONE / 2) : -(LEVEL_TONE / 2);
		tone_count = (tone_count + 1) % (LINE_SAMPLES * 64);

		// 16-bit shift register, clocked by 1V
		if (attract == 0) {
			noise_shift = 0;
			noise_out = 0;
			noise_count = 0;
		} else if (++noise_count == LINE_SAMPLES * 2) {
			noise_count = 0;
			noise_shift = ((noise_shift << 1) | (~(noise_shift ^ (noise_shift >> 14)) & 1)) & 0xffff;
			noise_out = noise_shift >> 15;
		}

		double noise = noise_out ? 0.5 : -0.5;

		// screech, an oscillator that's modulated by the noise (630 - 940hz)
		screech_cap += (785.0 - noise * 310.0 - screech_cap) * screech_charge;
		double screech = (screech_phase > 0.685) ? (LEVEL_SCREECH / 2) : -(LEVEL_SCREECH / 2);
		screech_phase += screech_cap / SOUND_RATE;
		if (screech_phase >= 1.0) screech_phase -= 1.0;

		for (INT32 car = 0; car < 2; car++)
		{
			const UINT8 *control = &latch[car * 2];
			double mix = tone;

			// motor, the frequency changes slowly because of a capacitor on the dac
			motor_rpm[car] += ((~control[0] & 0x1f) - motor_rpm[car]) * rpm_charge;

			double motor = 0.0;

			for (INT32 n = 0; n < 3; n++) {
				double out = (motor_phase[car][n] > (1.0 - motor_duty[n])) ? (LEVEL_MOTOR / 6) : -(LEVEL_MOTOR / 6);

				motor_phase[car][n] += (motor_rpm[car] * motor_scale[car] + 27.0 / 12) * motor_mult[n] / SOUND_RATE;
				if (motor_phase[car][n] >= 1.0) motor_phase[car][n] -= 1.0;

				motor_cap[car][n] += (out - motor_cap[car][n]) * motor_charge;
				motor += motor_cap[car][n];
			}

			if (control[1] & 0x08) mix += motor;

			// explosion, bit 5 of the first latch makes it fade out in a second
			if (control[0] & 0x20) {
				explode_level[car] -= LEVEL_EXPLODE / SOUND_RATE;
				if (explode_level[car] < 0.0) explode_level[car] = 0.0;
			} else {
				explode_level[car] = LEVEL_EXPLODE;
			}

			explode_cap[car] += (noise * explode_level[car] - explode_cap[car]) * explode_charge;

			if (control[1] & 0x02) mix += explode_cap[car];
			if (control[0] & 0x40) mix += screech;

			streams[car][i] = attract ? BURN_SND_CLIP(mix * LEVEL_OUTPUT) : 0;
		}
	}
}

static void sound_reset()
{
	memset (motor_rpm, 0, sizeof(motor_rpm));
	memset (motor_phase, 0, sizeof(motor_phase));
	memset (motor_cap, 0, sizeof(motor_cap));
	memset (explode_cap, 0, sizeof(explode_cap));
	motor_phase[0][2] = motor_phase[1][2] = 1.0 / 3;
	explode_level[0] = explode_level[1] = LEVEL_EXPLODE;
	screech_cap = 0.0;
	screech_phase = 0.0;
	noise_shift = 0;
	noise_out = 0;
	noise_count = 0;
	tone_count = 0;
}

static void sound_init()
{
	static const double adjuster[2] = { 0.81, 0.85 };

	for (INT32 car = 0; car < 2; car++) {
		motor_scale[car] = (214.0 - 27.0) / 12 / 31 * pow((4416.0 - 27.0) / (214.0 - 27.0), adjuster[car]);
	}

	stream.init(SOUND_RATE, nBurnSoundRate, 2, 0, sound_update);
	stream.set_buffered(M6800TotalCycles, CPU_CLOCK);
}

static void latch_write(INT32 num, UINT8 data)
{
	// f5 (car 1), h5 (car 2)
	// 0-4	speed (inverted, for the engine and the tachometer)
	// 5	explosion fade
	// 6	screech

	// a5 (car 1), e5 (car 2)
	// 1	explosion
	// 3	engine
	// 4	attract (a5 only)
	// 5	low tone (a5), high tone (e5)
	// 7	start lamp

	if (latch[num] != data) {
		stream.update();
		latch[num] = data;
	}
}

static void dragrace_write(UINT16 address, UINT8 data)
{
	if ((address & 0x1f80) == 0x0080) {
		DrvM6800RAM[address & 0x7f] = data;
		return;
	}

	if ((address & 0x1fe0) == 0x0900) {
		INT32 num = (address >> 3) & 3;
		INT32 bit = address & 7;
		latch_write(num, (latch[num] & ~(1 << bit)) | ((data & 1) << bit));
		return;
	}

	if ((address & 0x1fe0) == 0x0920) {
		latch_write((address >> 3) & 3, 0);
		return;
	}

	if ((address & 0x1f00) == 0x0e00) {
		BurnWatchdogWrite();
		return;
	}
}

static UINT8 input_read(INT32 offset)
{
	UINT8 val = DrvInputs[2];
	UINT8 maskA = 1 << (offset & 7);
	UINT8 maskB = 1 << (offset >> 3);

	for (INT32 i = 0; i < 2; i++)
	{
		UINT8 in = DrvInputs[i];

		if (gear[i] != 0) in &= ~(1 << gear[i]);

		if (in & maskA)	val |= (1 << i);
	}

	return (val & maskB) ? 0xff : 0x7f;
}

static UINT8 steering_read()
{
	INT32 bitA[2];
	INT32 bitB[2];

	for (INT32 i = 0; i < 2; i++)
	{
		bitA[i] = ((wheel[i] + 1) / 2) & 1;
		bitB[i] = ((wheel[i] + 0) / 2) & 1;
	}

	return (bitA[0] << 0) | (bitB[0] << 1) | (bitA[1] << 2) | (bitB[1] << 3);
}

static UINT8 dragrace_read(UINT16 address)
{
	if ((address & 0x1f80) == 0x0080) {
		return DrvM6800RAM[address & 0x7f];
	}

	if ((address & 0x1fc0) == 0x0800) {
		return input_read(address & 0x3f);
	}

	switch (address)
	{
		case 0x0c00:
			return steering_read();

		case 0x0d00:
			return (scanline ^ 0xf0) | 0x0f;
	}

	return 0;
}

static tilemap_callback( bg )
{
	UINT8 attr = DrvVidRAM[offs];

	INT32 code = (attr & 0x1f) | (((attr & 0xc0) == 0x40) ? 0x20 : 0);
	INT32 color = 0;
	INT32 bank = 0;

	switch (attr & 0xa0)
	{
	//	case 0x00: color = 0; break;
		case 0x20: color = 1; break;
		case 0x80: color = (attr & 0x40) ? 1 : 0; bank = 1; break;
		case 0xa0: color = (attr & 0x40) ? 3 : 2; break;
	}

	TILE_SET_INFO(bank, code, color, 0);
}

static INT32 DrvDoReset(INT32 clear_mem)
{
	if (clear_mem) {
		memset (AllRam, 0, RamEnd - AllRam);
	}

	M6800Open(0);
	M6800Reset();
	M6800Close();

	BurnWatchdogReset();

	BurnShiftReset();
	BurnTrackballReadReset();

	sound_reset();

	memset (latch, 0, sizeof(latch));
	memset (gear, 0, sizeof(gear));
	memset (gear_flash, 0, sizeof(gear_flash));
	memset (gear_previous, 0, sizeof(gear_previous));
	race_lights = 0;
	memset (wheel, 0, sizeof(wheel));
	memset (wheel_hold, 0, sizeof(wheel_hold));
	memset (wheel_stick, 0, sizeof(wheel_stick));
	memset (wheel_ignore, 0, sizeof(wheel_ignore));

	nExtraCycles = 0;

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvM6800ROM		= Next; Next += 0x001000;

	DrvGfxROM[0]	= Next; Next += 0x004000;
	DrvGfxROM[1]	= Next; Next += 0x002000;

	DrvGelMap		= Next; Next += 256 * 240;

	BurnPalette		= (UINT32*)Next; Next += 0x0063 * sizeof(UINT32);

	AllRam			= Next;

	DrvM6800RAM		= Next; Next += 0x000080;
	DrvVidRAM		= Next; Next += 0x000100;
	DrvPosRAM		= Next; Next += 0x000100;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 DrvGfxDecode()
{
	INT32 Plane[2]  = { 0, 0x2000 };
	INT32 XOffs[16] = { STEP8(0,1), STEP8(128,1) };
	INT32 YOffs[16] = { STEP16(0,8) };

	UINT8 *tmp = (UINT8*)BurnMalloc(0x800);
	if (tmp == NULL) {
		return 1;
	}

	memcpy (tmp, DrvGfxROM[0], 0x800);

	GfxDecode(0x0040, 1, 16, 16, Plane, XOffs, YOffs, 0x100, tmp, DrvGfxROM[0]);

	memcpy (tmp, DrvGfxROM[1], 0x800);

	GfxDecode(0x0020, 2, 16, 16, Plane, XOffs, YOffs, 0x100, tmp, DrvGfxROM[1]);

	BurnFree(tmp);

	return 0;
}

#define GEL_LENS(x, color)	{ BURN_ARTWORK_SHAPE_DISK, (x) * 0.64f, 168.5f * 0.8f, ((x) + 24.0f) * 0.64f, 192.5f * 0.8f, color }

static const struct BurnArtworkShape gel_shapes[7] = {
	{ BURN_ARTWORK_SHAPE_RECT, 0.0f,  47.0f, 256.0f, 129.0f, 0xf21421 },
	{ BURN_ARTWORK_SHAPE_RECT, 0.0f, 159.0f, 256.0f, 240.0f, 0xfff74f },
	GEL_LENS( 24.5f, 0xf21421),
	GEL_LENS( 49.5f, 0x299440),
	GEL_LENS( 74.5f, 0xfff74f),
	GEL_LENS( 99.5f, 0xfff74f),
	GEL_LENS(124.5f, 0xfff74f),
};

#undef GEL_LENS

// the colors of the gel, these select the palette
static const UINT32 gel_colors[6] = {
	0xffffff, 0xf21421, 0xfff74f,	// none, red lane, yellow lane
	0xf21421, 0x299440, 0xfff74f	// lenses
};

static void gel_init()
{
	static const UINT8 gel_num[7] = { 1, 2, 3, 4, 5, 5, 5 };

	for (INT32 y = 0; y < nScreenHeight; y++)
	{
		for (INT32 x = 0; x < nScreenWidth; x++)
		{
			UINT8 color = 0;

			for (INT32 i = 0; i < 7; i++)
			{
				const struct BurnArtworkShape *s = &gel_shapes[i];

				if (s->nType == BURN_ARTWORK_SHAPE_DISK) {
					float rx = (s->x1 - s->x0) / 2;
					float ry = (s->y1 - s->y0) / 2;
					float dx = (x + 0.5f - s->x0 - rx) / rx;
					float dy = (y + 0.5f - s->y0 - ry) / ry;

					if (dx * dx + dy * dy <= 1.0f) color = gel_num[i];
				} else {
					if (y >= s->y0 && y < s->y1) color = gel_num[i];
				}
			}

			DrvGelMap[y * nScreenWidth + x] = color;
		}
	}

	BurnArtworkSetBuiltinOverlay(gel_shapes, 7, 0.0f, 0.0f, 256.0f, 240.0f);
}

static INT32 DrvInit()
{
	BurnAllocMemIndex();

	BurnSetRefreshRate((double)CPU_CLOCK / (LINE_CYCLES * TOTAL_LINES));

	{
		INT32 k = 0;
		if (BurnLoadRom(DrvM6800ROM  + 0x0000, k++, 1)) return 1;
		if (BurnLoadRom(DrvM6800ROM  + 0x0800, k++, 1)) return 1;

		if (BurnLoadRom(DrvGfxROM[0] + 0x0000, k++, 1)) return 1;
		if (BurnLoadRom(DrvGfxROM[0] + 0x0200, k++, 1)) return 1;
		if (BurnLoadRom(DrvGfxROM[0] + 0x0400, k++, 1)) return 1;

		if (BurnLoadRom(DrvGfxROM[1] + 0x0000, k++, 1)) return 1;
		if (BurnLoadRom(DrvGfxROM[1] + 0x0200, k++, 1)) return 1;
		if (BurnLoadRom(DrvGfxROM[1] + 0x0400, k++, 1)) return 1;
		if (BurnLoadRom(DrvGfxROM[1] + 0x0600, k++, 1)) return 1;

		DrvGfxDecode();
	}

	M6800Init(0);
	M6800Open(0);
	M6800SetAddressMask(0x1fff);
	M6800MapMemory(DrvVidRAM,		0x0a00, 0x0aff, MAP_WRITE);
	M6800MapMemory(DrvPosRAM,		0x0b00, 0x0bff, MAP_WRITE);
	M6800MapMemory(DrvM6800ROM,		0x1000, 0x1fff, MAP_ROM);
	M6800SetWriteHandler(dragrace_write);
	M6800SetReadHandler(dragrace_read);
	M6800Close();

	BurnWatchdogInit(DrvDoReset, 8);

	BurnTrackballInit(2);
	BurnShiftInit(SHIFT_POSITION_TOP_LEFT, SHIFT_COLOR_RED, 80);

	sound_init();

	GenericTilesInit();
	GenericTilemapInit(0, TILEMAP_SCAN_ROWS, bg_map_callback, 16, 16, 16, 16);
	GenericTilemapSetGfx(0, DrvGfxROM[0], 1, 16, 16, 0x4000, 0, 3);
	GenericTilemapSetGfx(1, DrvGfxROM[1], 2, 16, 16, 0x2000, 8, 1);

	gel_init();

	DrvDoReset(1);

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	M6800Exit();
	BurnWatchdogExit();
	BurnTrackballExit();
	BurnShiftExit();
	stream.exit();

	BurnFreeMemIndex();

	return 0;
}

#define TACHO_COLOR	(6 * 16)

static void DrvPaletteInit()
{
	const UINT8 colors[16] = { 0xff, 0x00, 0x00, 0xff, 0x00, 0x00, 0xff, 0xff, 0xff, 0xb0, 0x5f, 0x00, 0xff, 0x5f, 0xb0, 0x00 };

	const INT32 gel = DrvDips[3] & 1;

	for (INT32 i = 0; i < 6 * 16; i++)
	{
		INT32 level = colors[i & 0xf];
		UINT32 color = 0xffffff;

		if (gel)
		{
			if (i >= 3 * 16) level += 0x4d; // the lenses can be seen when the light is off

			// with artwork on, it's BurnArtwork that draws the gel
			if (!BurnArtworkActive()) color = gel_colors[i >> 4];
		}

		INT32 r = level * ((color >> 16) & 0xff) / 0xff;
		INT32 g = level * ((color >>  8) & 0xff) / 0xff;
		INT32 b = level * ((color >>  0) & 0xff) / 0xff;

		if (r > 0xff) r = 0xff;
		if (g > 0xff) g = 0xff;
		if (b > 0xff) b = 0xff;

		BurnPalette[i] = BurnHighCol(r, g, b, 0);
	}

	BurnPalette[TACHO_COLOR + 0] = BurnHighCol(0x30, 0x30, 0x30, 0); // off
	BurnPalette[TACHO_COLOR + 1] = BurnHighCol(0x00, 0xc0, 0x40, 0);
	BurnPalette[TACHO_COLOR + 2] = BurnHighCol(0xff, 0x30, 0x20, 0); // too fast
}

// The game moves the cars while the screen is being displayed, each one when the beam isn't there
static void draw_strip(INT32 y)
{
	UINT8 scrollx = (DrvPosRAM[y + 0] & 0xf) | (DrvPosRAM[y + 1] << 4);
	UINT8 scrolly = (DrvPosRAM[y + 2] & 0xf) | (DrvPosRAM[y + 3] << 4);

	GenericTilemapSetScrollX(0, scrollx - 8);
	GenericTilemapSetScrollY(0, scrolly);

	GenericTilesSetClip(-1, -1, y, y + 4);
	GenericTilemapDraw(0, pTransDraw, 0);
	GenericTilesClearClip();
}

// The gear and tachometer of each player go in the empty space above their lane
static const INT32 gear_pos[2][2] = { { 209, 39 }, { 209, 151 } };
static const INT32 tacho_pos[2][2] = { { 220, 40 }, { 220, 152 } };

static void draw_gears()
{
	static const INT32 color[2] = { SHIFT_COLOR_RED, SHIFT_COLOR_YELLOW }; // same as the lane

	UINT8 *screen = pBurnDraw;

	// burn_shift has one indicator that goes in a corner, so set it up for each player, and move
	// the top left corner (it's 1 pixel from the edge) to where it has to be
	for (INT32 i = 0; i < 2; i++)
	{
		pBurnDraw = screen + (gear_pos[i][1] - 1) * nBurnPitch + (gear_pos[i][0] - 1) * nBurnBpp;

		BurnShiftInit(SHIFT_POSITION_TOP_LEFT, gear_flash[i] ? SHIFT_COLOR_WHITE : color[i], 80);
		BurnShiftSetGear(gear[i], 0);
		BurnShiftRender();
	}

	pBurnDraw = screen;
}

// The cabinet has a tachometer for each player, and the engine blows if it stays at the top
static void draw_tachometers()
{
	for (INT32 i = 0; i < 2; i++)
	{
		INT32 speed = ~latch[i * 2] & 0x1f;

		for (INT32 y = 0; y < 5; y++)
		{
			UINT16 *dst = pTransDraw + (tacho_pos[i][1] + y) * nScreenWidth + tacho_pos[i][0];

			for (INT32 x = 0; x < 31; x++) {
				dst[x] = TACHO_COLOR + ((x >= speed) ? 0 : ((x >= 26) ? 2 : 1));
			}
		}
	}
}

static INT32 DrvDraw()
{
	BurnArtworkShowBuiltinOverlay(DrvDips[3] & 1);

	DrvPaletteInit(); // depends on the dips and artwork
	BurnRecalc = 0;

	for (INT32 i = 0; i < nScreenWidth * nScreenHeight; i++) {
		pTransDraw[i] = (pTransDraw[i] & 0x0f) | (DrvGelMap[i] << 4);
	}

	if (DrvDips[3] & 2) draw_tachometers();

	BurnTransferCopy(BurnPalette);

	draw_gears();

	return 0;
}

static void update_gears()
{
	for (INT32 i = 0; i < 2; i++)
	{
		INT32 previous = gear[i];

		// one gear for each press, from neutral to 4
		UINT8 shift = (DrvJoy4[4 + i * 2] & 1) | ((DrvJoy4[5 + i * 2] & 1) << 1);
		UINT8 pressed = shift & ~gear_previous[i];
		gear_previous[i] = shift;

		if (pressed == 1 && gear[i] < 4) gear[i]++;
		if (pressed == 2 && gear[i] > 0) gear[i]--;

		if (gear[i] != previous) {
			gear_flash[i] = 10;
		} else if (gear_flash[i]) {
			gear_flash[i]--;
		}
	}
}

// Back to neutral at the end of each race. The game has the lights of the christmas tree at $c0 (0x20
// is green, on for the whole race) and turns all of them off when both cars are done.
static void check_race_end()
{
	UINT8 lights = DrvM6800RAM[0x40];

	if ((race_lights & 0x20) && lights == 0) {
		gear[0] = gear[1] = 0;
	}

	race_lights = lights;
}

// By default the same keys (or stick) are mapped to up / down and to the wheel, and a key slider goes
// on for a while after the key is released. Only use one of them, or a short tap turns a lot.
static void steering_input()
{
	for (INT32 i = 0; i < 2; i++)
	{
		UINT8 up = DrvJoy4[0 + i * 2] & 1;
		UINT8 down = DrvJoy4[1 + i * 2] & 1;
		INT32 analog = Analog[i] / 4;

		// a stick is already halfway when it counts as up or down, a key slider starts from the center
		if ((up | down) == 0) {
			wheel_stick[i] = 0;
		} else if (wheel_hold[i] == 0 && wheel_ignore[i] == 0 && abs(Analog[i]) >= 0x100) {
			wheel_stick[i] = 1;
		}

		if (wheel_stick[i]) up = down = 0;

		if (up | down) {
			if (wheel_hold[i] < 0xff) wheel_hold[i]++;
			wheel_ignore[i] = analog;
			analog = 0;
		} else {
			wheel_hold[i] = 0;

			// ignore the analog input until it stops going back to the center
			if (wheel_ignore[i]) {
				if (abs(analog) < abs(wheel_ignore[i])) {
					wheel_ignore[i] = analog;
					analog = 0;
				} else {
					wheel_ignore[i] = 0;
				}
			}
		}

		// The wheel goes from -32 to 32 in the game, more than 2 steps in a frame is too fast
		BurnTrackballConfig(i, AXIS_NORMAL, AXIS_NORMAL);
		BurnTrackballUDLR(i, 0, 0, 0, 0, (wheel_hold[i] > 8) ? 2 : 1); // speed for this frame
		BurnTrackballFrame(i, analog, 0, 0x01, 0x02);
		BurnTrackballUDLR(i, 0, 0, up, down, (wheel_hold[i] > 8) ? 2 : 1);
		BurnTrackballUpdate(i);
	}
}

// The game reads the wheels in the interrupt, and only sees one step at a time
static void update_wheels()
{
	for (INT32 i = 0; i < 2; i++)
	{
		INT8 moved = BurnTrackballRead(i, 0) - wheel[i];

		if (moved > 0) wheel[i]++;
		if (moved < 0) wheel[i]--;
	}
}

static void update_outputs()
{
	BurnOutputSet("P1gear", gear[0]);
	BurnOutputSet("P2gear", gear[1]);
	BurnOutputSet("tachometer1", ~latch[0] & 0x1f);
	BurnOutputSet("tachometer2", ~latch[2] & 0x1f);
	BurnOutputSet("led0", latch[1] >> 7);
	BurnOutputSet("led1", latch[3] >> 7);
}

static INT32 DrvFrame()
{
	BurnWatchdogUpdate();

	if (DrvReset) {
		DrvDoReset(1);
	}

	M6800NewFrame();

	{
		memcpy (DrvInputs, DrvDips, 3);

		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
			DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
		}

		update_gears();

		steering_input();

		if ((DrvInputs[0] & 0x20) == 0) { // watchdog is disabled in service mode
			BurnWatchdogReset();
		}
	}

	INT32 nInterleave = TOTAL_LINES;
	INT32 nCyclesTotal[1] = { LINE_CYCLES * TOTAL_LINES };
	INT32 nCyclesDone[1] = { nExtraCycles };

	M6800Open(0);
	M6800Idle(nExtraCycles);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		scanline = i;

		if (i < VBLANK_LINE && (i & 3) == 0 && pBurnDraw) {
			draw_strip(i);
		}

		if (i == 64 || i == 128 || i == 192 || i == VBLANK_LINE) {
			update_wheels();
			M6800SetIRQLine(0, CPU_IRQSTATUS_ACK);
		}
		if (i == 67 || i == 131 || i == 195 || i == VBLANK_LINE + 3) {
			M6800SetIRQLine(0, CPU_IRQSTATUS_NONE);
		}

		CPU_RUN(0, M6800);
	}

	if (pBurnSoundOut) {
		stream.render(pBurnSoundOut, nBurnSoundLen);
	}

	nExtraCycles = nCyclesDone[0] - nCyclesTotal[0];

	M6800Close();

	check_race_end();
	update_outputs();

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

		M6800Scan(nAction);
		BurnWatchdogScan(nAction);

		BurnTrackballScan();
		BurnShiftScan(nAction);
		stream.scan(nAction);

		SCAN_VAR(latch);
		SCAN_VAR(gear);
		SCAN_VAR(gear_flash);
		SCAN_VAR(gear_previous);
		SCAN_VAR(race_lights);
		SCAN_VAR(wheel);
		SCAN_VAR(wheel_hold);
		SCAN_VAR(wheel_stick);
		SCAN_VAR(wheel_ignore);
		SCAN_VAR(nExtraCycles);

		SCAN_VAR(motor_rpm);
		SCAN_VAR(motor_phase);
		SCAN_VAR(motor_cap);
		SCAN_VAR(explode_level);
		SCAN_VAR(explode_cap);
		SCAN_VAR(screech_cap);
		SCAN_VAR(screech_phase);
		SCAN_VAR(noise_shift);
		SCAN_VAR(noise_out);
		SCAN_VAR(noise_count);
		SCAN_VAR(tone_count);
	}

	return 0;
}


// Drag Race

static struct BurnRomInfo dragraceRomDesc[] = {
	{ "8513.c1",		0x000800, 0x543bbb30,  1 | BRF_PRG | BRF_ESS },	//  0 M6800 Code
	{ "8514.a1",		0x000800, 0xad218690,  1 | BRF_PRG | BRF_ESS },	//  1 

	{ "8519dr.j0",		0x000200, 0xaa221ba0,  2 | BRF_GRA },			//  2 Tile Bank 1 (1BPP)
	{ "8521dr.k0",		0x000200, 0x0cb33f12,  2 | BRF_GRA },			//  3 
	{ "8520dr.r0",		0x000200, 0xee1ae6a7,  2 | BRF_GRA },			//  4 

	{ "8515dr.e0",		0x000200, 0x9510a59e,  3 | BRF_GRA },			//  5 Tile Bank 2 (2BPP)
	{ "8517dr.h0",		0x000200, 0x8b5bff1f,  3 | BRF_GRA },			//  6 
	{ "8516dr.l0",		0x000200, 0xd1e74af1,  3 | BRF_GRA },			//  7 
	{ "8518dr.n0",		0x000200, 0xb1369028,  3 | BRF_GRA },			//  8 

	{ "l8.bin",			0x000100, 0x3610b453,  0 | BRF_OPT },			//  9 Sync PROM
};

STD_ROM_PICK(dragrace)
STD_ROM_FN(dragrace)

struct BurnDriver BurnDrvDragrace = {
	"dragrace", NULL, NULL, NULL, "1977",
	"Drag Race\0", NULL, "Atari (Kee Games)", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_RACING, 0,
	NULL, dragraceRomInfo, dragraceRomName, NULL, NULL, NULL, NULL, DragraceInputInfo, DragraceDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 0x63,
	256, 240, 4, 3
};
