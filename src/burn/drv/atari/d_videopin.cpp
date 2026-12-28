// FB Neo Atari Video Pinball driver module
// Based on MAME driver by Sebastien Monassa

#include "tiles_generic.h"
#include "m6502_intf.h"
#include "watchdog.h"
#include "burn_pal.h"
#include "burn_artwork.h"
#include "stream.h"
#include "rescap.h"

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvM6502ROM;
static UINT8 *DrvGfxROM[2];
static UINT8 *DrvVideoRAM;
static UINT8 *DrvVideoBuf;
static UINT8 *DrvM6502RAM;

static UINT8 ball_x;
static UINT8 ball_y;
static UINT8 ball_position;		// for drawing
static UINT8 nmi_mask;
static UINT8 previous_plunger;
static UINT8 led_status[32];

static INT64 total_cycles;		// at the start of the frame
static INT64 time_pushed;
static INT64 time_released;

static INT32 scanline;
static INT32 vblank;
static INT32 nExtraCycles;

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[8];
static UINT8 DrvDips[2];
static UINT8 DrvInputs[3];
static UINT8 DrvReset;

static struct BurnInputInfo VideopinInputList[] = {
	{"Coin 1",			BIT_DIGITAL,	DrvJoy1 + 0,	"p1 coin"		},
	{"Coin 2",			BIT_DIGITAL,	DrvJoy1 + 1,	"p2 coin"		},
	{"Start",			BIT_DIGITAL,	DrvJoy1 + 4,	"p1 start"		},
	{"Left Flipper",	BIT_DIGITAL,	DrvJoy1 + 2,	"p1 fire 1"		},
	{"Right Flipper",	BIT_DIGITAL,	DrvJoy1 + 3,	"p1 fire 2"		},
	{"Nudge",			BIT_DIGITAL,	DrvJoy2 + 6,	"p1 fire 3"		},
	{"Ball Shooter",	BIT_DIGITAL,	DrvJoy3 + 0,	"p1 fire 4"		},

	{"Tilt",			BIT_DIGITAL,	DrvJoy1 + 5,	"tilt"			},
	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"			},
	{"Dips A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"			},
	{"Dips B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"			},
};

STDINPUTINFO(Videopin)

static struct BurnDIPInfo VideopinDIPList[]=
{
	DIP_OFFSET(0x09)
	{0x00, 0xff, 0xff, 0xff, NULL									},
	{0x01, 0xff, 0xff, 0x89, NULL									},

	{0   , 0xfe, 0   ,    2, "Service Mode"							},
	{0x00, 0x01, 0x40, 0x40, "Off"									},
	{0x00, 0x01, 0x40, 0x00, "On"									},

	{0   , 0xfe, 0   ,    4, "Coinage"								},
	{0x01, 0x01, 0xc0, 0xc0, "2 Coins/1 Credit"						},
	{0x01, 0x01, 0xc0, 0x80, "1 Coin/1 Credit"						},
	{0x01, 0x01, 0xc0, 0x40, "1 Coin/2 Credits"						},
	{0x01, 0x01, 0xc0, 0x00, "Free Play"							},

	{0   , 0xfe, 0   ,    4, "Language"								},
	{0x01, 0x01, 0x30, 0x00, "English"								},
	{0x01, 0x01, 0x30, 0x10, "German"								},
	{0x01, 0x01, 0x30, 0x20, "French"								},
	{0x01, 0x01, 0x30, 0x30, "Spanish"								},

	{0   , 0xfe, 0   ,    2, "Balls"								},
	{0x01, 0x01, 0x08, 0x08, "3"									},
	{0x01, 0x01, 0x08, 0x00, "5"									},

	{0   , 0xfe, 0   ,    2, "Replay"								},
	{0x01, 0x01, 0x04, 0x04, "Off (award 80000 points instead)"		},
	{0x01, 0x01, 0x04, 0x00, "On"									},

	{0   , 0xfe, 0   ,    2, "Extra Ball"							},
	{0x01, 0x01, 0x02, 0x02, "Off (award 50000 points instead)"		},
	{0x01, 0x01, 0x02, 0x00, "On"									},

	{0   , 0xfe, 0   ,    2, "Replay Level"							},
	{0x01, 0x01, 0x01, 0x00, "180000 (3 balls) / 300000 (5 balls)"	},
	{0x01, 0x01, 0x01, 0x01, "210000 (3 balls) / 350000 (5 balls)"	},
};

STDDIPINFO(Videopin)

static struct BurnDIPInfo SolarwarDIPList[]=
{
	DIP_OFFSET(0x09)
	{0x00, 0xff, 0xff, 0xff, NULL									},
	{0x01, 0xff, 0xff, 0x39, NULL									},

	{0   , 0xfe, 0   ,    2, "Service Mode"							},
	{0x00, 0x01, 0x40, 0x40, "Off"									},
	{0x00, 0x01, 0x40, 0x00, "On"									},

	{0   , 0xfe, 0   ,    4, "Coinage"								},
	{0x01, 0x01, 0xc0, 0xc0, "2 Coins/1 Credit"						},
	{0x01, 0x01, 0xc0, 0x80, "1 Coin/1 Credit"						},
	{0x01, 0x01, 0xc0, 0x40, "1 Coin/2 Credits"						},
	{0x01, 0x01, 0xc0, 0x00, "Free Play"							},

	{0   , 0xfe, 0   ,    2, "Unknown"								},
	{0x01, 0x01, 0x30, 0x30, "Off"									},
	{0x01, 0x01, 0x30, 0x00, "On"									},

	{0   , 0xfe, 0   ,    2, "Balls"								},
	{0x01, 0x01, 0x08, 0x08, "3"									},
	{0x01, 0x01, 0x08, 0x00, "5"									},

	{0   , 0xfe, 0   ,    2, "Replay"								},
	{0x01, 0x01, 0x04, 0x04, "Off (award 80000 points instead)"		},
	{0x01, 0x01, 0x04, 0x00, "On"									},

	{0   , 0xfe, 0   ,    2, "Extra Ball"							},
	{0x01, 0x01, 0x02, 0x02, "Off (award 50000 points instead)"		},
	{0x01, 0x01, 0x02, 0x00, "On"									},

	{0   , 0xfe, 0   ,    2, "Replay Level"							},
	{0x01, 0x01, 0x01, 0x00, "180000 (3 balls) / 300000 (5 balls)"	},
	{0x01, 0x01, 0x01, 0x01, "300000 (3 balls) / 500000 (5 balls)"	},
};

STDDIPINFO(Solarwar)

#define MASTER_CLOCK	12096000
#define CPU_CLOCK		(MASTER_CLOCK / 16)
#define PIXEL_CLOCK		(MASTER_CLOCK / 2)
#define LINE_CYCLES		48
#define LINE_PIXELS		384
#define TOTAL_LINES		263
#define VBLANK_LINE		256

// Sound, from the schematic in the manual (TM-130, figure 4-18). There are three generators:
// a tone with 7 octaves, 8-bit note divider and 3 volume bits, a bell that fades out with C50,
// and a bong that's only the 32V signal.
#define SOUND_PIXELS	32		// pixel clocks for each sample
#define SOUND_RATE		(PIXEL_CLOCK / SOUND_PIXELS)
#define SOUND_VOLUME	19000.0	// for each volt
#define TTL_HIGH		3.5
#define TTL_LOW			0.2

static Stream stream;

static UINT8 sound_note;
static UINT8 sound_octave;
static UINT8 sound_control;
static INT32 tone_count;
static INT32 tone_out;
static INT32 bell_count;
static INT32 video_count;		// pixel clocks since the start of the frame
static double bell_volts;		// C50
static double mixer_cap[5];		// C44-C48
static double amp_cap[3];		// C54, C55, C59
static double amp_gain;

static void sound_update(INT16 **streams, INT32 samples)
{
	// tone volume bits 0-2, bong, bell
	static const double cap[5] = { CAP_U(0.1), CAP_U(0.1), CAP_U(0.1), CAP_U(0.22), CAP_U(0.22) };

	const double dt = 1.0 / SOUND_RATE;

	double volts[5];
	double res[5] = { RES_K(47), RES_K(22), RES_K(10), RES_K(10), RES_K(10) };

	// 32H, 16H, 8H, 4H, 2H, 1H, 6MHz, off. this is divided by 3, by the note and then by 2
	INT32 tone_length = (sound_octave == 7) ? 0 : ((64 >> sound_octave) * 3 * (0x100 - sound_note));

	if (tone_length && tone_count > tone_length) tone_count = tone_length;

	for (INT32 i = 0; i < samples; i++)
	{
		// the average of the tone in this sample
		INT32 high = 0;
		INT32 left = SOUND_PIXELS;

		while (tone_length && left >= tone_count) {
			if (tone_out) high += tone_count;
			left -= tone_count;
			tone_out ^= 1;
			tone_count = tone_length;
		}

		if (tone_out) high += left;
		if (tone_length) tone_count -= left;

		for (INT32 bit = 0; bit < 3; bit++) {
			volts[bit] = TTL_LOW + (((sound_control >> bit) & 1) ? ((TTL_HIGH - TTL_LOW) * high / SOUND_PIXELS) : 0.0);
		}

		// the vertical counter isn't a multiple of 64 lines, so 32V is low for longer once each frame
		volts[3] = ((sound_control & 0x20) && ((video_count / LINE_PIXELS) & 0x20)) ? TTL_HIGH : TTL_LOW;

		video_count += SOUND_PIXELS;
		if (video_count >= LINE_PIXELS * TOTAL_LINES) video_count -= LINE_PIXELS * TOTAL_LINES;

		// bell, C50 charges for as long as the bit is high and the hsync / 16 counter is held in reset
		if (sound_control & 0x40) {
			bell_volts += (4.9 - bell_volts) * dt / 0.00005;
			bell_count = 0;
		} else {
			bell_count = (bell_count + SOUND_PIXELS) % (LINE_PIXELS * 16);
		}

		double emitter = (bell_volts > 0.65) ? (bell_volts - 0.65) : 0.0; // Q18

		bell_volts -= (bell_volts / RES_M(1) + emitter / (RES_K(47) * 100.0)) * dt / CAP_U(1);

		if (bell_count >= LINE_PIXELS * 8) {
			volts[4] = 0.1; // Q17
			res[4] = RES_K(10);
		} else {
			volts[4] = emitter;
			res[4] = RES_K(10 + 47);
		}

		// mixer, all of them go to the top of the volume control
		double current = 0.0;
		double load = 1.0 / RES_K(50);

		for (INT32 ch = 0; ch < 5; ch++) {
			current += (volts[ch] - mixer_cap[ch]) / res[ch];
			load += 1.0 / res[ch];
		}

		double mix = current / load;

		for (INT32 ch = 0; ch < 5; ch++) {
			mixer_cap[ch] += (volts[ch] - mixer_cap[ch] - mix) * dt / (res[ch] * cap[ch]);
		}

		// LM380 amplifier with the volume control in the middle, turned off by the attract bit
		mix *= 0.5;
		double input = mix - amp_cap[0];
		amp_cap[0] += input * dt / (RES_K(150) * CAP_U(0.1));
		amp_cap[1] += (input - amp_cap[1]) * dt / (RES_K(12.5) * CAP_N(1));
		amp_gain += (((sound_control & 0x80) ? 0.0 : 1.0) - amp_gain) * dt / ((sound_control & 0x80) ? 0.001 : 0.025);

		double out = amp_cap[1] * amp_gain;
		amp_cap[2] += (out - amp_cap[2]) * dt / (8.0 * CAP_U(1000)); // speaker

		streams[0][i] = BURN_SND_CLIP((out - amp_cap[2]) * SOUND_VOLUME);
	}
}

static void sound_reset()
{
	sound_note = 0;
	sound_octave = 0;
	sound_control = 0;
	tone_count = 1;
	tone_out = 0;
	bell_count = 0;
	video_count = 0;
	bell_volts = 0.0;
	memset (amp_cap, 0, sizeof(amp_cap));
	amp_gain = 1.0;

	for (INT32 i = 0; i < 5; i++) {
		mixer_cap[i] = (i < 4) ? TTL_LOW : 0.0;
	}
}

static void led_write(UINT8 data)
{
	// figure 4-14 in the manual. 30 is the start button, 31 and 32 are not used
	static const UINT8 matrix[8][4] = {
		{ 26, 18, 11, 13 }, { 25, 17, 10,  8 }, { 24, 29,  9,  7 }, { 23, 28,  4,  6 },
		{ 22, 27,  3,  5 }, { 21, 16,  2, 32 }, { 20, 15,  1, 31 }, { 19, 14, 12, 30 }
	};

	for (INT32 i = 0; i < 4; i++)
	{
		INT32 led = matrix[(scanline >> 5) & 7][i];
		char name[8];

		led_status[led - 1] = (data >> i) & 1;

		snprintf (name, sizeof(name), "LED%02d", led);
		BurnOutputSet(name, (data >> i) & 1);
	}
}

static void videopin_write(UINT16 address, UINT8 data)
{
	switch (address)
	{
		case 0x0800:
			stream.update();
			sound_note = data;
		return;

		case 0x0801:
			led_write(data);
			M6502SetIRQLine(0, CPU_IRQSTATUS_NONE);
		return;

		case 0x0802:
			BurnWatchdogWrite();
		return;

		case 0x0804:
			ball_x = data & 0xf;
			ball_y = data >> 4;
		return;

		case 0x0805:
			stream.update();
			sound_octave = data & 7;
			// coin lockout = ~data & 0x08
			nmi_mask = ~data & 0x10;
			if (nmi_mask) M6502SetIRQLine(CPU_IRQLINE_NMI, CPU_IRQSTATUS_NONE);
		return;

		case 0x0806:
			stream.update();
			sound_control = data; // 0-2 tone volume, 5 bong, 6 bell, 7 attract
			// coin counter = data & 0x10
		return;
	}
}

static UINT8 misc_read()
{
	UINT8 ret = (DrvInputs[1] & 0x7f) | (vblank ? 0x80 : 0);

	// The flag on the plunger goes through two optical sensors, and the game measures the time
	// between them. The longer the button was held, the faster it goes.
	double held = (double)(time_released - time_pushed) / CPU_CLOCK;
	double moved = (double)(total_cycles + M6502TotalCycles() - time_released) / CPU_CLOCK;
	double plunger = moved * (held + 0.2);

	if (plunger >= 0.000 && plunger <= 0.001) ret &= ~0x01;
	if (plunger >= 0.006 && plunger <= 0.007) ret &= ~0x02;

	return ret;
}

static UINT8 videopin_read(UINT16 address)
{
	switch (address)
	{
		case 0x0800:
			return misc_read();

		case 0x1000:
			return (DrvDips[0] & 0x40) | (DrvInputs[0] & 0xbf);

		case 0x1800:
			return DrvDips[1];
	}

	return 0;
}

static tilemap_scan( bg )
{
	return 32 * ((col + 15) % 48) + row; // starts one column early, delayed loading of the shift register
}

static tilemap_callback( bg )
{
	UINT8 code = DrvVideoBuf[offs];

	TILE_SET_INFO(0, code & 0x3f, 0, (code & 0x40) ? TILE_FLIPY : 0);
}

static INT32 DrvDoReset(INT32 clear_ram)
{
	if (clear_ram) {
		memset (AllRam, 0, RamEnd - AllRam);
	}

	M6502Open(0);
	M6502Reset();
	M6502SetIRQLine(0, CPU_IRQSTATUS_NONE);
	M6502SetIRQLine(CPU_IRQLINE_NMI, CPU_IRQSTATUS_NONE);
	M6502Close();

	BurnWatchdogReset();

	sound_reset();

	ball_x = 0;
	ball_y = 0;
	ball_position = 0;
	nmi_mask = 0x10;
	previous_plunger = 0;
	total_cycles = 0;
	time_pushed = -CPU_CLOCK;
	time_released = -CPU_CLOCK;
	nExtraCycles = 0;

	memset (led_status, 0, sizeof(led_status));

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvM6502ROM		= Next; Next += 0x002000;

	DrvGfxROM[0]	= Next; Next += 0x001000;
	DrvGfxROM[1]	= Next; Next += 0x000100;

	BurnPalette		= (UINT32*)Next; Next += 0x0003 * sizeof(UINT32);

	AllRam			= Next;

	DrvM6502RAM		= Next; Next += 0x000200;
	DrvVideoRAM		= Next; Next += 0x000600;
	DrvVideoBuf		= Next; Next += 0x000600;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 DrvGfxDecode()
{
	INT32 Plane[1]  = { 0 };
	INT32 XOffs[16] = { STEP8(0,1), STEP8(128,1) };
	INT32 YOffs[16] = { STEP16(0,8) };

	UINT8 *tmp = (UINT8*)BurnMalloc(0x200);
	if (tmp == NULL) {
		return 1;
	}

	memcpy (tmp, DrvGfxROM[0], 0x200);

	GfxDecode(0x0040, 1,  8,  8, Plane, XOffs, YOffs, 0x040, tmp, DrvGfxROM[0]);

	memcpy (tmp, DrvGfxROM[1], 0x020);

	GfxDecode(0x0001, 1, 16, 16, Plane, XOffs, YOffs, 0x100, tmp, DrvGfxROM[1]);

	BurnFree(tmp);

	return 0;
}

static INT32 DrvInit(INT32 videopina)
{
	BurnAllocMemIndex();

	BurnSetRefreshRate((double)CPU_CLOCK / (LINE_CYCLES * TOTAL_LINES));

	if (videopina)
	{
		INT32 k = 0;
		if (BurnLoadRom(DrvM6502ROM     + 0x0000, k++, 1)) return 1;
		if (BurnLoadRom(DrvM6502ROM     + 0x0800, k++, 1)) return 1;
		if (BurnLoadRom(DrvM6502ROM     + 0x1000, k++, 1)) return 1;
		if (BurnLoadRom(DrvM6502ROM     + 0x1800, k++, 1)) return 1;

		if (BurnLoadRomExt(DrvGfxROM[0] + 0x0000, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvGfxROM[0] + 0x0000, k++, 1, LD_HI_NIBBLE)) return 1;

		if (BurnLoadRom(DrvGfxROM[1]    + 0x0000, k++, 1)) return 1;

		DrvGfxDecode();
	}
	else
	{
		INT32 k = 0;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x0000, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x0000, k++, 1, LD_HI_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x0400, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x0400, k++, 1, LD_HI_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x0800, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x0800, k++, 1, LD_HI_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x0c00, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x0c00, k++, 1, LD_HI_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x1000, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x1000, k++, 1, LD_HI_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x1400, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x1400, k++, 1, LD_HI_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x1800, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x1800, k++, 1, LD_HI_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x1c00, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvM6502ROM  + 0x1c00, k++, 1, LD_HI_NIBBLE)) return 1;

		if (BurnLoadRomExt(DrvGfxROM[0] + 0x0000, k++, 1, LD_LO_NIBBLE)) return 1;
		if (BurnLoadRomExt(DrvGfxROM[0] + 0x0000, k++, 1, LD_HI_NIBBLE)) return 1;

		if (BurnLoadRom(DrvGfxROM[1]    + 0x0000, k++, 1)) return 1;

		DrvGfxDecode();
	}

	M6502Init(0, TYPE_M6502);
	M6502Open(0);
	M6502SetAddressMask(0x3fff);
	M6502MapMemory(DrvM6502RAM,			0x0000, 0x01ff, MAP_RAM);
	M6502MapMemory(DrvVideoRAM,			0x0200, 0x07ff, MAP_RAM);
	M6502MapMemory(DrvM6502ROM,			0x2000, 0x3fff, MAP_ROM);
	M6502SetWriteHandler(videopin_write);
	M6502SetReadHandler(videopin_read);
	M6502Close();

	BurnWatchdogInit(DrvDoReset, 180);

	GenericTilesInit();
	GenericTilemapInit(0, bg_map_scan, bg_map_callback, 8, 8, 48, 32);
	GenericTilemapSetGfx(0, DrvGfxROM[0], 1,  8,  8, 0x01000, 0, 0);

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
	stream.exit();

	BurnFreeMemIndex();

	return 0;
}

static void draw_ball()
{
	for (INT32 offs = 0; offs < 32 * 48; offs++)
	{
		INT32 row = offs % 32;
		INT32 col = offs / 32;

		if (DrvVideoBuf[32 * ((col + 16) % 48) + row] & 0x80) // top-left corner of a 16x16 window
		{
			INT32 sx = col * 8 + 4;
			INT32 sy = row * 8;

			for (INT32 y = 0; y < 16; y++)
			{
				for (INT32 x = 0; x < 16; x++)
				{
					INT32 dx = sx + x;
					INT32 dy = sy + y;

					if (dx >= nScreenWidth || dy >= nScreenHeight) continue;

					if (DrvGfxROM[1][((y + (ball_position >> 4)) & 0xf) * 16 + ((x + ball_position) & 0xf)]) {
						pTransDraw[dy * nScreenWidth + dx] = 1;
					}
				}
			}

			return;
		}
	}
}

// The LEDs behind the playfield, in the same positions as in the default layout of MAME. This
// is only for when there's no artwork.
static void draw_leds()
{
	static const UINT16 position[29][2] = { // on a screen of 300x400
		{  34,  36 }, {  15,  43 }, {  12,  65 }, {  50,  73 }, { 103,  48 }, { 131,  33 }, { 158,  47 }, { 222, 102 },
		{  18, 117 }, {   7, 140 }, {  21, 163 }, { 126, 132 }, { 190, 133 }, {   8, 252 }, {  38, 251 }, {  67, 229 },
		{ 125, 246 }, { 125, 256 }, { 125, 265 }, { 125, 275 }, { 125, 285 }, { 125, 295 }, { 125, 304 }, { 125, 314 },
		{ 125, 324 }, { 125, 334 }, { 186, 229 }, { 197, 288 }, { 141, 366 }
	};
	static const UINT8 shape[6] = { 0x1e, 0x3f, 0x3f, 0x3f, 0x3f, 0x1e };

	for (INT32 i = 0; i < 29; i++)
	{
		if (led_status[i] == 0) continue;

		INT32 sx = (nScreenWidth - 6) - position[i][1] * nScreenWidth / 400;
		INT32 sy = position[i][0] * nScreenHeight / 300;

		for (INT32 y = 0; y < 6; y++) {
			for (INT32 x = 0; x < 6; x++) {
				UINT16 *dst = pTransDraw + (sy + y) * nScreenWidth + sx + x;

				if (((shape[y] >> x) & 1) && dst[0] == 0) dst[0] = 2;
			}
		}
	}
}

static INT32 DrvDraw()
{
	if (BurnRecalc) {
		BurnPalette[0] = 0; // black
		BurnPalette[1] = BurnHighCol(0xff, 0xff, 0xff, 0); // white
		BurnPalette[2] = BurnHighCol(0xff, 0x20, 0x20, 0); // led
		BurnRecalc = 0;
	}

	BurnTransferClear();

	// tiles aren't loaded in hblank, so the first 8 pixels are always empty
	GenericTilesSetClip(8, nScreenWidth, 0, nScreenHeight);
	if (nBurnLayer & 1) GenericTilemapDraw(0, pTransDraw, 0);
	GenericTilesClearClip();

	if (nBurnLayer & 2) draw_ball();

	if ((nBurnLayer & 4) && !BurnArtworkActive()) draw_leds();

	BurnTransferCopy(BurnPalette);

	return 0;
}

static void update_plunger()
{
	UINT8 plunger = DrvJoy3[0] & 1;

	if (previous_plunger != plunger)
	{
		if (plunger) {
			time_pushed = total_cycles + M6502TotalCycles();
		} else {
			time_released = total_cycles + M6502TotalCycles();

			if (!nmi_mask) M6502SetIRQLine(CPU_IRQLINE_NMI, CPU_IRQSTATUS_ACK);
		}

		previous_plunger = plunger;
	}
}

static INT32 DrvFrame()
{
	BurnWatchdogUpdate();

	if (DrvReset) {
		DrvDoReset(1);
	}

	M6502NewFrame();

	{
		memset (DrvInputs, 0xff, sizeof(DrvInputs));

		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
		}
	}

	INT32 nInterleave = TOTAL_LINES;
	INT32 nCyclesTotal[1] = { LINE_CYCLES * TOTAL_LINES };
	INT32 nCyclesDone[1] = { nExtraCycles };

	M6502Open(0);
	M6502Idle(nExtraCycles);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		scanline = i;
		vblank = (i >= VBLANK_LINE) ? 1 : 0;

		if (i == VBLANK_LINE)
		{
			// the game erases and moves the ball in vblank, so it's gone at the end of the frame
			memcpy (DrvVideoBuf, DrvVideoRAM, 0x600);
			ball_position = (ball_y << 4) | ball_x;
		}

		if (i && (i & 0x1f) == 0)
		{
			update_plunger();
			M6502SetIRQLine(0, CPU_IRQSTATUS_ACK);
		}

		CPU_RUN(0, M6502);
	}

	if (pBurnSoundOut) {
		stream.render(pBurnSoundOut, nBurnSoundLen);
	}

	nExtraCycles = nCyclesDone[0] - nCyclesTotal[0];
	total_cycles += nCyclesTotal[0];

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

	if (nAction & ACB_VOLATILE)
	{
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");

		M6502Scan(nAction);
		BurnWatchdogScan(nAction);
		stream.scan(nAction);

		SCAN_VAR(ball_x);
		SCAN_VAR(ball_y);
		SCAN_VAR(ball_position);
		SCAN_VAR(nmi_mask);
		SCAN_VAR(previous_plunger);
		SCAN_VAR(led_status);
		SCAN_VAR(total_cycles);
		SCAN_VAR(time_pushed);
		SCAN_VAR(time_released);
		SCAN_VAR(nExtraCycles);

		SCAN_VAR(sound_note);
		SCAN_VAR(sound_octave);
		SCAN_VAR(sound_control);
		SCAN_VAR(tone_count);
		SCAN_VAR(tone_out);
		SCAN_VAR(bell_count);
		SCAN_VAR(video_count);
		SCAN_VAR(bell_volts);
		SCAN_VAR(mixer_cap);
		SCAN_VAR(amp_cap);
		SCAN_VAR(amp_gain);
	}

	return 0;
}


// Video Pinball (16 PROMs version)

static struct BurnRomInfo videopinRomDesc[] = {
	{ "34242-01.e0",		0x000400, 0xc6a83795,  1 | BRF_PRG | BRF_ESS },	//  0 M6502 Code
	{ "34237-01.k0",		0x000400, 0x9b5ef087,  1 | BRF_PRG | BRF_ESS },	//  1
	{ "34243-01.d0",		0x000400, 0xdc87d023,  1 | BRF_PRG | BRF_ESS },	//  2
	{ "34238-01.j0",		0x000400, 0x280d9e67,  1 | BRF_PRG | BRF_ESS },	//  3
	{ "34250-01.h1",		0x000400, 0x26fdd5a3,  1 | BRF_PRG | BRF_ESS },	//  4
	{ "34249-01.h1",		0x000400, 0x923b3609,  1 | BRF_PRG | BRF_ESS },	//  5
	{ "34244-01.c0",		0x000400, 0x4c12a4b1,  1 | BRF_PRG | BRF_ESS },	//  6
	{ "34240-01.h0",		0x000400, 0xd487eff5,  1 | BRF_PRG | BRF_ESS },	//  7
	{ "34252-01.e1",		0x000400, 0x4858d87a,  1 | BRF_PRG | BRF_ESS },	//  8
	{ "34247-01.k1",		0x000400, 0xd3083368,  1 | BRF_PRG | BRF_ESS },	//  9
	{ "34246-01.a0",		0x000400, 0x39ff2d49,  1 | BRF_PRG | BRF_ESS },	// 10
	{ "34239-01.h0",		0x000400, 0x692de455,  1 | BRF_PRG | BRF_ESS },	// 11
	{ "34251-01.f1",		0x000400, 0x5d416efc,  1 | BRF_PRG | BRF_ESS },	// 12
	{ "34248-01.j1",		0x000400, 0x9f120e95,  1 | BRF_PRG | BRF_ESS },	// 13
	{ "34245-01.b0",		0x000400, 0xda02c194,  1 | BRF_PRG | BRF_ESS },	// 14
	{ "34241-01.f0",		0x000400, 0x5bfb83da,  1 | BRF_PRG | BRF_ESS },	// 15

	{ "34259-01.d5",		0x000200, 0x6cd98c06,  2 | BRF_GRA },			// 16 Background Tiles
	{ "34258-01.c5",		0x000200, 0x91a5f117,  2 | BRF_GRA },			// 17

	{ "34257-01.m1",		0x000020, 0x50245866,  3 | BRF_GRA },			// 18 Ball Graphics

	{ "9402-01.h4",			0x000100, 0xb8094b4c,  0 | BRF_OPT },			// 19 Sync PROM
};

STD_ROM_PICK(videopin)
STD_ROM_FN(videopin)

static INT32 VideopinInit()
{
	return DrvInit(0);
}

struct BurnDriver BurnDrvVideopin = {
	"videopin", NULL, NULL, NULL, "1979",
	"Video Pinball (16 PROMs version)\0", NULL, "Atari", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_PINBALL, 0,
	NULL, videopinRomInfo, videopinRomName, NULL, NULL, NULL, NULL, VideopinInputInfo, VideopinDIPInfo,
	VideopinInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 2,
	256, 304, 3, 4
};


// Video Pinball (4 ROMs version)

static struct BurnRomInfo videopinaRomDesc[] = {
	{ "034253-01.m0",		0x000800, 0x981b5986,  1 | BRF_PRG | BRF_ESS },	//  0 M6502 Code
	{ "034254-01.h2",		0x000800, 0xc3eebf23,  1 | BRF_PRG | BRF_ESS },	//  1
	{ "034255-01.j2",		0x000800, 0x5565ae42,  1 | BRF_PRG | BRF_ESS },	//  2
	{ "034256-01.k2",		0x000800, 0x9f24428c,  1 | BRF_PRG | BRF_ESS },	//  3

	{ "34259-01.d5",		0x000200, 0x6cd98c06,  2 | BRF_GRA },			//  4 Background Tiles
	{ "34258-01.c5",		0x000200, 0x91a5f117,  2 | BRF_GRA },			//  5

	{ "34257-01.m1",		0x000020, 0x50245866,  3 | BRF_GRA },			//  6 Ball Graphics

	{ "9402-01.h4",			0x000100, 0xb8094b4c,  0 | BRF_OPT },			//  7 Sync PROM
};

STD_ROM_PICK(videopina)
STD_ROM_FN(videopina)

static INT32 VideopinaInit()
{
	return DrvInit(1);
}

struct BurnDriver BurnDrvVideopina = {
	"videopina", "videopin", NULL, NULL, "1979",
	"Video Pinball (4 ROMs version)\0", NULL, "Atari", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_PINBALL, 0,
	NULL, videopinaRomInfo, videopinaRomName, NULL, NULL, NULL, NULL, VideopinInputInfo, VideopinDIPInfo,
	VideopinaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 2,
	256, 304, 3, 4
};


// Solar War

static struct BurnRomInfo solarwarRomDesc[] = {
	{ "36159-01.e0",		0x000400, 0x0db9f0fc,  1 | BRF_PRG | BRF_ESS },	//  0 M6502 Code
	{ "36154-01.k0",		0x000400, 0x64629efc,  1 | BRF_PRG | BRF_ESS },	//  1
	{ "36160-01.d0",		0x000400, 0x63a25dee,  1 | BRF_PRG | BRF_ESS },	//  2
	{ "36155-01.j0",		0x000400, 0x5fa64f47,  1 | BRF_PRG | BRF_ESS },	//  3
	{ "36167-01.h1",		0x000400, 0x5a85bca8,  1 | BRF_PRG | BRF_ESS },	//  4
	{ "36166-01.h1",		0x000400, 0x6ce095a6,  1 | BRF_PRG | BRF_ESS },	//  5
	{ "36161-01.c0",		0x000400, 0xa9e2e08f,  1 | BRF_PRG | BRF_ESS },	//  6
	{ "36157-01.h0",		0x000400, 0x30b6eb18,  1 | BRF_PRG | BRF_ESS },	//  7
	{ "36169-01.e1",		0x000400, 0xf702127c,  1 | BRF_PRG | BRF_ESS },	//  8
	{ "36164-01.k1",		0x000400, 0x3dcded96,  1 | BRF_PRG | BRF_ESS },	//  9
	{ "36163-02.a0",		0x000400, 0x3e176619,  1 | BRF_PRG | BRF_ESS },	// 10
	{ "36156-02.h0",		0x000400, 0xe51363fb,  1 | BRF_PRG | BRF_ESS },	// 11
	{ "36168-01.f1",		0x000400, 0x5ccbcf7e,  1 | BRF_PRG | BRF_ESS },	// 12
	{ "36165-01.j1",		0x000400, 0xe2ee4f7d,  1 | BRF_PRG | BRF_ESS },	// 13
	{ "36162-02.b0",		0x000400, 0xcec1baaa,  1 | BRF_PRG | BRF_ESS },	// 14
	{ "36158-02.f0",		0x000400, 0x2606b87e,  1 | BRF_PRG | BRF_ESS },	// 15

	{ "34259-01.d5",		0x000200, 0x6cd98c06,  2 | BRF_GRA },			// 16 Background Tiles
	{ "34258-01.c5",		0x000200, 0x91a5f117,  2 | BRF_GRA },			// 17

	{ "34257-01.m1",		0x000020, 0x50245866,  3 | BRF_GRA },			// 18 Ball Graphics

	{ "9402-01.h4",			0x000100, 0xb8094b4c,  0 | BRF_OPT },			// 19 Sync PROM
};

STD_ROM_PICK(solarwar)
STD_ROM_FN(solarwar)

struct BurnDriver BurnDrvSolarwar = {
	"solarwar", NULL, NULL, NULL, "1979",
	"Solar War\0", NULL, "Atari", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_PRE90S, GBF_PINBALL, 0,
	NULL, solarwarRomInfo, solarwarRomName, NULL, NULL, NULL, NULL, VideopinInputInfo, SolarwarDIPInfo,
	VideopinInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &BurnRecalc, 2,
	256, 304, 3, 4
};
