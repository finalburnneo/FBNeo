// FB Neo Atari Sky Raider driver module
// Based on MAME driver by Stefan Jokisch

#include "tiles_generic.h"
#include "m6502_intf.h"
#include "watchdog.h"
#include "burn_pal.h"
#include "burn_artwork.h"
#include "burn_led.h"
#include "stream.h"
#include "rescap.h"
#include <math.h>

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvM6502ROM;
static UINT8 *DrvGfxROM[5];
static UINT8 *DrvM6502RAM;
static UINT8 *DrvPosRAM;
static UINT8 *DrvAlphaRAM;
static UINT8 *DrvObjRAM;

static UINT8 scroll;
static UINT8 analog_offset;
static UINT8 analog_range;
static UINT8 analog_port[2];

static INT32 nExtraCycles;

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvDips[4];
static UINT8 DrvInputs[2];
static INT16 Analog[2];
static UINT8 DrvReset;

#define A(a, b, c, d) { a, b, (UINT8*)(c), d }

static struct BurnInputInfo SkyraidInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 6,	"p1 coin"		},
	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 7,	"p2 coin"		},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy2 + 6,	"p1 start"		},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 1"		},
	A("P1 Stick X",		BIT_ANALOG_REL,	&Analog[0],		"p1 x-axis"		),
	A("P1 Stick Y",		BIT_ANALOG_REL,	&Analog[1],		"p1 y-axis"		),

	{"Hiscore Reset",	BIT_DIGITAL,	DrvJoy2 + 5,	"service"		},
	{"Tilt",			BIT_DIGITAL,	DrvJoy2 + 4,	"tilt"			},
	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"			},
	{"Dips A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"			},
	{"Dips B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"			},
	{"Dips C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"			},
	{"Dips D",			BIT_DIPSWITCH,	DrvDips + 3,	"dip"			},
};

STDINPUTINFO(Skyraid)

#undef A

static struct BurnDIPInfo SkyraidDIPList[]=
{
	DIP_OFFSET(0x09)
	{0x00, 0xff, 0xff, 0x00, NULL												},
	{0x01, 0xff, 0xff, 0x50, NULL												},
	{0x02, 0xff, 0xff, 0x11, NULL												},
	{0x03, 0xff, 0xff, 0x80, NULL												},

	{0   , 0xfe, 0   ,    4, "Language"											},
	{0x00, 0x01, 0x30, 0x00, "English"											},
	{0x00, 0x01, 0x30, 0x10, "French"											},
	{0x00, 0x01, 0x30, 0x20, "German"											},
	{0x00, 0x01, 0x30, 0x30, "Spanish"											},

	{0   , 0xfe, 0   ,    4, "Play Time"										},
	{0x01, 0x01, 0x30, 0x00, "60 Seconds"										},
	{0x01, 0x01, 0x30, 0x10, "80 Seconds"										},
	{0x01, 0x01, 0x30, 0x20, "100 Seconds"										},
	{0x01, 0x01, 0x30, 0x30, "120 Seconds"										},

	{0   , 0xfe, 0   ,    2, "DIP #5 (must be off)"								},
	{0x01, 0x01, 0x40, 0x40, "Off"												},
	{0x01, 0x01, 0x40, 0x00, "On"												},

	{0   , 0xfe, 0   ,    2, "Extended Play"									},
	{0x01, 0x01, 0x80, 0x80, "No"												},
	{0x01, 0x01, 0x80, 0x00, "Yes"												},

	// "never credits" is a bug in the game, its coin counter gets stuck after the first coin
	{0   , 0xfe, 0   ,   16, "Coinage"											},
	{0x02, 0x01, 0x0f, 0x00, "2 Coins/1 Play"									},
	{0x02, 0x01, 0x0f, 0x01, "1 Coin/1 Play"									},
	{0x02, 0x01, 0x0f, 0x02, "1 Coin/2 Plays"									},
	{0x02, 0x01, 0x0f, 0x03, "1 Coin/3 Plays"									},
	{0x02, 0x01, 0x0f, 0x04, "1st Coin 1 Play, then 2"							},
	{0x02, 0x01, 0x0f, 0x05, "1st Coin 2 Plays, then 3"							},
	{0x02, 0x01, 0x0f, 0x06, "P1 1C/1P, P2 1C/2P"								},
	{0x02, 0x01, 0x0f, 0x07, "P1 1C/2P, P2 1C/1P"								},
	{0x02, 0x01, 0x0f, 0x08, "P1 1C/4P, P2 1C/2P"								},
	{0x02, 0x01, 0x0f, 0x09, "P1 1st 3P then 4P, P2 1st 1P then 2P"				},
	{0x02, 0x01, 0x0f, 0x0a, "P1 1st 5P then 6P, P2 1st 2P then 3P"				},
	{0x02, 0x01, 0x0f, 0x0b, "P1 1st 7P then 8P, P2 1st 3P then 4P"				},
	{0x02, 0x01, 0x0f, 0x0c, "P1 1C/1P, P2 3C/1P (P2 never credits)"			},
	{0x02, 0x01, 0x0f, 0x0d, "P1 1C/3P, P2 1C/1P"								},
	{0x02, 0x01, 0x0f, 0x0e, "P1 1C/6P, P2 1C/3P"								},
	{0x02, 0x01, 0x0f, 0x0f, "1 Coin/4 Plays"									},

	{0   , 0xfe, 0   ,    2, "Score for Extended Play (60/80/100/120 Seconds)"	},
	{0x02, 0x01, 0x10, 0x00, "Low (13000/18000/27000/34000)"					},
	{0x02, 0x01, 0x10, 0x10, "High (22000/29000/36000/43000)"					},

	{0   , 0xfe, 0   ,    2, "Service Mode"										},
	{0x03, 0x01, 0x80, 0x80, "Off"												},
	{0x03, 0x01, 0x80, 0x00, "On"												},
};

STDDIPINFO(Skyraid)

#define MASTER_CLOCK	12096000
#define CPU_CLOCK		(MASTER_CLOCK / 12)
#define LINE_CYCLES		64
#define TOTAL_LINES		262		// from the sync PROM

#define SOUND_RATE		(CPU_CLOCK / 8)
#define SOUND_VOLUME	(32700.0 / 8)	// for each volt
#define TTL_HIGH		3.4
#define SWITCH_OHMS		270.0			// 4066

static Stream stream;

static UINT8 sound_latch;
static UINT16 noise_shift;
static UINT16 plane_shift;
static UINT16 missile_shift;
static double noise_clock;		// fraction of the next clock
static double plane_clock;
static double missile_clock;
static double plane_volts;		// C49
static double missile_volts;	// C44
static double explosion_volts;	// C68
static double output_volts;		// C93
static double filter_in[2];
static double filter_out[2];

static double charge_rate(double rc)
{
	return 1.0 - exp(-1.0 / (SOUND_RATE * rc));
}

static void charge(double &volts, double target, double rate)
{
	volts += (target - volts) * rate;

	if (fabs(target - volts) < 1e-9) volts = target; // keep denormals away
}

static double clamp_volts(double volts, double low, double high)
{
	return (volts < low) ? low : ((volts > high) ? high : volts);
}

// NE566 with +5V and -5V, the timing capacitor goes between 1.940V and 3.364V over the negative
// supply. The frequency goes up when the control voltage goes down, and it stops near the top.
static INT32 ne566_clock(double &phase, double control, double charge_volts, double res, double cap)
{
	double drop = charge_volts - control - 0.1;

	if (drop <= 0.0) return 0;

	phase += (drop * 0.95 / res) / (cap * 2.0 * (3.364 - 1.940)) / SOUND_RATE;

	if (phase < 1.0) return 0;

	phase -= 1.0;

	return 1;
}

static void sound_update(INT16 **streams, INT32 samples)
{
	const INT32 attract = sound_latch & 0x20;

	const double noise_step = 1.49 / ((RES_K(47) + 2 * RES_K(10)) * CAP_U(0.01)) / SOUND_RATE;

	// plane oscillator control, R24, R25 and C49
	const double plane_target = (sound_latch & 0x01) ? (TTL_HIGH * RES_VOLTAGE_DIVIDER(RES_M(3.9), RES_M(10))) : 0.0;
	const double plane_rate = charge_rate(RES_2_PARALLEL(RES_M(3.9), RES_M(10)) * CAP_U(0.1));

	// missile oscillator control, clamped by a diode to 5.7V. R12, R13, R14 and C44
	const double missile_high = 5.0 + 0.7;
	const double missile_target = (sound_latch & 0x02) ? (missile_high * (1.0 - RES_VOLTAGE_DIVIDER(RES_K(1 + 100), RES_K(10)))) : 0.0;
	const double missile_rate = charge_rate(((sound_latch & 0x02) ? RES_2_PARALLEL(RES_K(1 + 100), RES_K(10)) : RES_K(100)) * CAP_U(4.7));

	// explosion envelope, R84, R85, R86 and C68
	const double explosion_res = RES_2_PARALLEL(RES_K(22), RES_K(100) + 820.0);
	const double explosion_drop = RES_VOLTAGE_DIVIDER(SWITCH_OHMS, SWITCH_OHMS + explosion_res);
	const double explosion_charge = charge_rate(SWITCH_OHMS * CAP_U(10));
	const double explosion_discharge = charge_rate((SWITCH_OHMS + explosion_res) * CAP_U(10));

	// explosion band-pass filter, R85, R86, R110, C85 and C86
	const double filter_res = RES_2_PARALLEL(RES_K(100), 820.0);
	const double filter_freq = 1.0 / sqrt(filter_res * RES_K(330) * CAP_U(0.068) * CAP_U(0.1));
	const double filter_damp = (CAP_U(0.068) + CAP_U(0.1)) / sqrt(RES_K(330) / filter_res * CAP_U(0.068) * CAP_U(0.1));
	const double filter_gain = -RES_K(330) / filter_res * 0.1 / (0.068 + 0.1);
	const double t = 2.0 * SOUND_RATE;
	const double w = t * tan(filter_freq / t);
	const double den = t * t + filter_damp * w * t + w * w;
	const double a1 = 2.0 * (w * w - t * t) / den;
	const double a2 = (t * t - filter_damp * w * t + w * w) / den;
	const double b0 = filter_gain * filter_damp * w * t / den;

	// mixer, the plane also has a 4066 in series
	const double plane_res = RES_2_PARALLEL(RES_M(1.5), RES_M(1.5));
	const double mixer_load = 1.0 / RES_K(220) + 2.0 / RES_M(4.7) + 2.0 / RES_M(1);
	const double mixer_total = mixer_load + ((sound_latch & 0x10) ? (1.0 / (plane_res + SWITCH_OHMS)) : 0.0);

	// output amplifier, R118, R122 and C93
	const double output_rate = charge_rate((RES_K(150) + 1.0 / (mixer_load + 1.0 / plane_res)) * CAP_U(0.1));
	const double output_gain = -RES_K(470) / (RES_K(150) + 1.0 / mixer_load);

	for (INT32 i = 0; i < samples; i++)
	{
		noise_clock += noise_step;
		if (noise_clock >= 1.0) {
			noise_clock -= 1.0;
			if (attract) {
				noise_shift = (noise_shift << 1) & 0xff00; // only the low half has the reset
			} else {
				noise_shift = (noise_shift << 1) | (~(noise_shift ^ (noise_shift >> 14)) & 1);
			}
		}

		INT32 noise = noise_shift >> 15;

		charge(plane_volts, plane_target, plane_rate);
		if (ne566_clock(plane_clock, plane_volts, 5.0, RES_K(10), CAP_U(0.0047))) {
			plane_shift = (plane_shift << 1) | noise;
		}

		charge(missile_volts, missile_target, missile_rate);
		if (ne566_clock(missile_clock, missile_high - missile_volts, missile_high, RES_K(10), CAP_U(0.0047))) {
			missile_shift = (missile_shift << 1) | noise;
		}

		// the noise switches the capacitor to the filter, the trigger bit charges it and holds the noise
		double explosion = 0.0;

		if (sound_latch & 0x04) {
			charge(explosion_volts, 5.0, explosion_charge);
		} else if (noise == 0) {
			charge(explosion_volts, 0.0, explosion_discharge);
			explosion = explosion_volts * explosion_drop;
		}

		double in = explosion * filter_res / RES_K(100);
		double out = b0 * (in - filter_in[1]) - a1 * filter_out[0] - a2 * filter_out[1];
		out = clamp_volts(out, -5.0, 12.0 - 1.5);
		if (fabs(out) < 1e-12) out = 0.0;
		filter_in[1] = filter_in[0];
		filter_in[0] = in;
		filter_out[1] = filter_out[0];
		filter_out[0] = out;

		double mix = 0.0;

		if (!attract) {
			mix += clamp_volts(out * (RES_K(10) / RES_K(1) + 1.0), -5.0, 12.0 - 1.5) / RES_K(220);
			mix += TTL_HIGH * ((plane_shift & 1) + (plane_shift >> 15)) / RES_M(4.7);
			mix += TTL_HIGH * ((missile_shift & 1) + (missile_shift >> 15)) / RES_M(1);
			if (sound_latch & 0x10) {
				mix += TTL_HIGH * ((plane_shift & 1) + (plane_shift >> 15)) / 2.0 / (plane_res + SWITCH_OHMS);
			}
			mix /= mixer_total;
		}

		double level = (mix - output_volts) * output_gain;
		charge(output_volts, mix, output_rate);

		streams[0][i] = BURN_SND_CLIP(clamp_volts(level, -5.0, 12.0 - 1.5) * SOUND_VOLUME);
	}
}

static void sound_reset()
{
	sound_latch = 0x20;
	noise_shift = 0;
	plane_shift = 0;
	missile_shift = 0;
	noise_clock = 0.0;
	plane_clock = 0.0;
	missile_clock = 0.0;
	plane_volts = 0.0;
	missile_volts = 0.0;
	explosion_volts = 0.0;
	output_volts = 0.0;
	memset (filter_in, 0, sizeof(filter_in));
	memset (filter_out, 0, sizeof(filter_out));
}

static void sound_write(UINT8 data)
{
	// 0 plane sweep, 1 missile, 2 explosion, 3 start lamp (active low), 4 plane on, 5 attract
	if ((data ^ sound_latch) & 0x37) stream.update();

	sound_latch = data;

	BurnOutputSet("led", (~data >> 3) & 1);
	BurnLEDSetStatus(0, ~data & 0x08);
}

static void skyraid_write(UINT16 address, UINT8 data)
{
	if ((address & 0xfff0) == 0x0400) {
		DrvPosRAM[address & 0xf] = data;
		return;
	}

	if ((address & 0xfb00) == 0x0800) {
		DrvAlphaRAM[address & 0x7f] = data;
		return;
	}

	if ((address & 0xfff0) == 0x1c00) {
		DrvObjRAM[address & 0xf] = data;
		return;
	}

	switch (address)
	{
		case 0x4000:
			scroll = data;
		return;

		case 0x4400:
			sound_write(data);
		return;

		case 0x4800:
			analog_range = data & 0x3f;
		return;

		case 0x5000:
			BurnWatchdogWrite();
		return;

		case 0x5800:
			// The game moves this when the stick gets to either end of the range, to keep an old
			// or badly adjusted potentiometer centered. Nothing to do for a perfect one.
			analog_offset = data & 0x3f;
		return;
	}
}

static UINT8 skyraid_read(UINT16 address)
{
	if ((address & 0xfb00) == 0x0800) {
		return DrvAlphaRAM[address & 0x7f];
	}

	switch (address)
	{
		case 0x1000:
		{
			UINT8 val = DrvDips[0] & 0x30;

			if (analog_port[1] > analog_range) val |= 0x40;
			if (analog_port[0] > analog_range) val |= 0x80;

			return val;
		}

		case 0x1001:
			return DrvDips[1];

		case 0x1400:
			return (DrvInputs[0] & 0xe0) | (DrvDips[2] & 0x1f);

		case 0x1401:
			return (DrvInputs[1] & 0x70) | (DrvDips[3] & 0x80);
	}

	return 0;
}

static INT32 DrvDoReset(INT32 clear_mem)
{
	if (clear_mem) {
		memset (AllRam, 0, RamEnd - AllRam);
	}

	M6502Open(0);
	M6502Reset();
	M6502SetIRQLine(0, CPU_IRQSTATUS_NONE);
	M6502Close();

	BurnWatchdogReset();
	BurnLEDReset();

	sound_reset();

	scroll = 0;
	analog_offset = 0;
	analog_range = 0;

	nExtraCycles = 0;

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvM6502ROM		= Next; Next += 0x001000;

	DrvGfxROM[0]	= Next; Next += 0x002000;
	DrvGfxROM[1]	= Next; Next += 0x002000;
	DrvGfxROM[2]	= Next; Next += 0x000800;
	DrvGfxROM[3]	= Next; Next += 0x000800;
	DrvGfxROM[4]	= Next; Next += 0x000100;

	BurnPalette		= (UINT32*)Next; Next += 0x0020 * sizeof(UINT32);

	AllRam			= Next;

	DrvM6502RAM		= Next; Next += 0x000100;
	DrvAlphaRAM		= Next; Next += 0x000080;
	DrvObjRAM		= Next; Next += 0x000010;
	DrvPosRAM		= Next; Next += 0x000010;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 DrvGfxDecode()
{
	INT32 Plane[2]   = { 0, 1 };
	INT32 XOffs0[16] = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 };
	INT32 YOffs0[ 8] = { STEP8(56,-8) };
	INT32 XOffs1[32] = { STEP32(0,2) };
	INT32 YOffs1[32] = { STEP32(0,64) };
	INT32 XOffs2[16] = { STEP16(0,1) };
	INT32 YOffs2[16] = { STEP16(0,16) };

	UINT8 *tmp = (UINT8*)BurnMalloc(0x800);
	if (tmp == NULL) {
		return 1;
	}

	memcpy (tmp, DrvGfxROM[0], 0x200);

	GfxDecode(0x0040, 1, 16,  8, Plane, XOffs0, YOffs0, 0x040, tmp, DrvGfxROM[0]);

	memcpy (tmp, DrvGfxROM[1], 0x800);

	GfxDecode(0x0008, 2, 32, 32, Plane, XOffs1, YOffs1, 0x800, tmp, DrvGfxROM[1]);

	memcpy (tmp, DrvGfxROM[2], 0x100);

	GfxDecode(0x0008, 1, 16, 16, Plane, XOffs2, YOffs2, 0x100, tmp, DrvGfxROM[2]);

	BurnFree(tmp);

	return 0;
}

static INT32 DrvInit()
{
	BurnAllocMemIndex();

	BurnSetRefreshRate((double)CPU_CLOCK / (LINE_CYCLES * TOTAL_LINES));

	{
		INT32 k = 0;
		if (BurnLoadRom(DrvM6502ROM  + 0x0000, k++, 1)) return 1;
		if (BurnLoadRom(DrvM6502ROM  + 0x0800, k++, 1)) return 1;

		if (BurnLoadRom(DrvGfxROM[0] + 0x0000, k++, 1)) return 1;

		if (BurnLoadRom(DrvGfxROM[1] + 0x0000, k++, 1)) return 1;

		if (BurnLoadRomExt(DrvGfxROM[2] + 0x0000, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvGfxROM[2] + 0x0000, k++, 1, LD_HI_NIBBLE)) return 1;

		if (BurnLoadRomExt(DrvGfxROM[3] + 0x0000, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvGfxROM[3] + 0x0000, k++, 1, LD_HI_NIBBLE)) return 1;

		if (BurnLoadRomExt(DrvGfxROM[4] + 0x0000, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvGfxROM[4] + 0x0000, k++, 1, LD_HI_NIBBLE)) return 1;

		if (DrvGfxDecode()) return 1;
	}

	M6502Init(0, TYPE_M6502);
	M6502Open(0);
	M6502SetAddressMask(0x7fff);
	M6502MapMemory(DrvM6502RAM,		0x0000, 0x00ff, MAP_RAM);
	M6502MapMemory(DrvM6502RAM,		0x0100, 0x01ff, MAP_RAM);
	M6502MapMemory(DrvM6502RAM,		0x0200, 0x02ff, MAP_RAM);
	M6502MapMemory(DrvM6502RAM,		0x0300, 0x03ff, MAP_RAM);
	M6502MapMemory(DrvM6502ROM,		0x7000, 0x7fff, MAP_ROM);
	M6502SetWriteHandler(skyraid_write);
	M6502SetReadHandler(skyraid_read);
	M6502Close();

	BurnWatchdogInit(DrvDoReset, 4);

	GenericTilesInit();
	GenericTilesSetGfx(0, DrvGfxROM[0], 1, 16,  8, 0x02000, 0x12, 0);
	GenericTilesSetGfx(1, DrvGfxROM[1], 2, 32, 32, 0x02000, 0x08, 1);
	GenericTilesSetGfx(2, DrvGfxROM[2], 1, 16, 16, 0x00800, 0x10, 0);
	BurnBitmapAllocate(1, 128, 240, false);

	BurnLEDInit(1, LED_POSITION_BOTTOM_RIGHT, LED_SIZE_4x4, LED_COLOR_RED, 80);

	stream.init(SOUND_RATE, nBurnSoundRate, 1, 0, sound_update);
	stream.set_buffered(M6502TotalCycles, CPU_CLOCK);

	DrvDoReset(1);

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	M6502Exit();
	BurnWatchdogExit();
	BurnLEDExit();
	stream.exit();

	BurnFreeMemIndex();

	return 0;
}

static void DrvPaletteInit()
{
	const UINT8 color[20] = {
		0x00, 0x18, 0x30, 0x48, 0x60, 0x78, 0x90, 0xa8, 0x10, 0xe0,
		0xa0, 0x48, 0x10, 0x48, 0xa0, 0xe0, 0x00, 0xff, 0x00, 0xe0
	};

	for (INT32 i = 0; i < 20; i++) {
		BurnPalette[i] = BurnHighCol(color[i], color[i], color[i], 0);
	}
}

static void draw_terrain()
{
	for (INT32 y = 0; y < 240; y++)
	{
		UINT16 *dst = BurnBitmapGetPosition(1, 0, y);

		INT32 offset = 16 * scroll + 16 * ((y + 1) / 2);

		// each byte has a color and a run length
		for (INT32 x = 0; x < 128; offset++)
		{
			UINT8 val = DrvGfxROM[3][offset & 0x7ff];

			for (INT32 count = 32 - (val & 0x1f); count > 0 && x < 128; count--, x++) {
				dst[x] = val >> 5;
			}
		}
	}
}

static void draw_sprites()
{
	for (INT32 i = 0; i < 4; i++)
	{
		INT32 code = DrvObjRAM[8 + 2 * i + 0] & 0xf;
		INT32 flag = DrvObjRAM[8 + 2 * i + 1] & 1;
		INT32 sy   = DrvPosRAM[8 + 2 * i + 0] - 31;
		INT32 sx   = DrvPosRAM[8 + 2 * i + 1] >> 1;

		if (flag) DrawGfxMaskTile(1, 1, ~code & 7, sx, sy, 0, 0, code >> 3, 2);
	}
}

static void draw_missiles()
{
	for (INT32 i = 0; i < 4; i++)
	{
		INT32 code = ~DrvObjRAM[2 * i + 0] & 7;
		INT32 sy   = DrvPosRAM[2 * i + 0] - 15;
		INT32 sx   = (DrvPosRAM[2 * i + 1] - 31) >> 1;

		DrawGfxMaskTile(1, 2, code, sx, sy, 0, 0, 0, 0);
	}
}

// The hardware draws everything upside down, and there's no orientation flag to flip only the y axis,
// so the lines are flipped here (and in draw_text).
static void draw_trapezoid()
{
	for (INT32 y = 0; y < 240; y++)
	{
		UINT16 *src = BurnBitmapGetPosition(1, 0, y);
		UINT16 *dst = BurnBitmapGetPosition(0, 0, 239 - y);

		INT32 x1 = 0x000 + DrvGfxROM[4][(y & ~1) + 0];
		INT32 x2 = 0x100 + DrvGfxROM[4][(y & ~1) + 1];

		for (INT32 x = x1; x < x2; x++)
		{
			dst[x] = src[(128 * (x - x1) / (x2 - x1)) & 0x7f];
		}
	}
}

static void draw_text()
{
	for (INT32 i = 0, offs = 0; i < 4; i++)
	{
		INT32 sy = 136 + 16 * (i ^ 1);

		for (INT32 sx = 0; sx < nScreenWidth; sx += 16, offs++)
		{
			DrawGfxMaskTile(0, 0, DrvAlphaRAM[offs], sx, 232 - sy, 0, 1, 0, 0);
		}
	}
}

static INT32 DrvDraw()
{
	if (BurnRecalc) {
		DrvPaletteInit();
		BurnRecalc = 0;
	}

	BurnTransferClear();

	if (nBurnLayer & 1) draw_terrain(); else BurnBitmapFill(1, 0);
	if (nSpriteEnable & 1) draw_sprites();
	if (nSpriteEnable & 2) draw_missiles();
	draw_trapezoid();
	if (nBurnLayer & 2) draw_text();

	BurnTransferCopy(BurnPalette);

	if (!BurnArtworkActive()) BurnLEDRender();

	return 0;
}

static INT32 DrvFrame()
{
	BurnWatchdogUpdate();

	if (DrvReset) {
		DrvDoReset(1);
	}

	M6502NewFrame();

	{
		DrvInputs[0] = 0x20;
		DrvInputs[1] = 0x70;

		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
		}

		analog_port[0] = ProcessAnalog(Analog[0], 0, INPUT_DEADZONE, 0x00, 0x3f);
		analog_port[1] = ProcessAnalog(Analog[1], 1, INPUT_DEADZONE, 0x00, 0x3f);
	}

	INT32 nInterleave = TOTAL_LINES;
	INT32 nCyclesTotal[1] = { LINE_CYCLES * TOTAL_LINES };
	INT32 nCyclesDone[1] = { nExtraCycles };

	M6502Open(0);
	M6502Idle(nExtraCycles);

	// The frame starts with vblank. The irq handler moves everything, and it has to be drawn with
	// those positions, after the 240 visible lines and before the next irq.
	for (INT32 i = 0; i < nInterleave; i++)
	{
		if (i == 0) {
			M6502SetIRQLine(0, CPU_IRQSTATUS_HOLD);
		}

		CPU_RUN(0, M6502);
	}

	if (pBurnSoundOut) {
		stream.render(pBurnSoundOut, nBurnSoundLen);
	}

	nExtraCycles = nCyclesDone[0] - nCyclesTotal[0];

	M6502Close();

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

		M6502Scan(nAction);
		BurnWatchdogScan(nAction);
		BurnLEDScan(nAction, pnMin);
		stream.scan(nAction);

		SCAN_VAR(scroll);
		SCAN_VAR(analog_offset);
		SCAN_VAR(analog_range);
		SCAN_VAR(nExtraCycles);

		SCAN_VAR(sound_latch);
		SCAN_VAR(noise_shift);
		SCAN_VAR(plane_shift);
		SCAN_VAR(missile_shift);
		SCAN_VAR(noise_clock);
		SCAN_VAR(plane_clock);
		SCAN_VAR(missile_clock);
		SCAN_VAR(plane_volts);
		SCAN_VAR(missile_volts);
		SCAN_VAR(explosion_volts);
		SCAN_VAR(output_volts);
		SCAN_VAR(filter_in);
		SCAN_VAR(filter_out);
	}

	return 0;
}


// Sky Raider

static struct BurnRomInfo skyraidRomDesc[] = {
	{ "030595.e1",		0x000800, 0xc6cb3a2b,  1 | BRF_PRG | BRF_ESS },	//  0 M6502 Code
	{ "030594.d1",		0x000800, 0x27979e96,  1 | BRF_PRG | BRF_ESS },	//  1

	{ "030598.h2",		0x000200, 0x2a7c5fa0,  2 | BRF_GRA },			//  2 Characters

	{ "030599.m7",		0x000800, 0x0cd179ea,  3 | BRF_GRA },			//  3 Sprites

	{ "030597.n5",		0x000100, 0x319ff49c,  4 | BRF_GRA },			//  4 Missiles
	{ "030596.m4",		0x000100, 0x30454ed0,  4 | BRF_GRA },			//  5

	{ "030584.j5",		0x000800, 0x81f6e8a5,  5 | BRF_GRA },			//  6 Terrain
	{ "030585.k5",		0x000800, 0xb49bec3f,  5 | BRF_GRA },			//  7

	{ "030582.a6",		0x000100, 0x0eacd595,  6 | BRF_GRA },			//  8 Trapezoid
	{ "030583.b6",		0x000100, 0x3edd6fbc,  6 | BRF_GRA },			//  9

	{ "006559.c4",		0x000100, 0x5a8d0e42,  0 | BRF_OPT },			// 10 Sync PROM
};

STD_ROM_PICK(skyraid)
STD_ROM_FN(skyraid)

struct BurnDriver BurnDrvSkyraid = {
	"skyraid", NULL, NULL, NULL, "1978",
	"Sky Raider\0", NULL, "Atari", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_VERSHOOT, 0,
	NULL, skyraidRomInfo, skyraidRomName, NULL, NULL, NULL, NULL, SkyraidInputInfo, SkyraidDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 20,
	512, 240, 4, 3
};
