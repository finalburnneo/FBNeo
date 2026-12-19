// FinalBurn Neo Atari Liberator driver module
// Based on MAME driver by Stefan Jokisch

#include "tiles_generic.h"
#include "m6502_intf.h"
#include "burn_gun.h"
#include "watchdog.h"
#include "earom.h"
#include "pokey.h"

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvM6502ROM;
static UINT8 *DrvPlanetROM;
static UINT8 *DrvLatScale;
static UINT8 *DrvLonScale;
static UINT8 *DrvMainRAM;
static UINT8 *DrvVidRAM;
static UINT8 *DrvBaseRAM;
static UINT8 *DrvColRAM;

static UINT32 *DrvPalette;
static UINT8 DrvRecalc;

// pre-built planet frames: [planet][longitude] -> offset into PlanetData[planet]
static UINT8 *PlanetData[2] = { NULL, NULL };
static INT32 PlanetOffs[2][256];

static UINT8 planet_frame;
static UINT8 planet_select;
static UINT8 ctrld;
static UINT8 trackball_offset;

static INT32 scanline;
static INT32 is_prototype = 0;

static INT32 nExtraCycles;

static double filt_coef;
static double filt_cap;

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[4];
static UINT8 DrvDips[3];
static UINT8 DrvInputs[2];
static UINT8 DrvReset;

static INT16 Analog[2];

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}
static struct BurnInputInfo LiberatrInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 1,	"p1 coin"		},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy2 + 6,	"p1 start"		},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy2 + 3,	"p1 fire 1"		},
	{"P1 Button 2",		BIT_DIGITAL,	DrvJoy2 + 2,	"p1 fire 2"		},
	A("P1 Trackball X",	BIT_ANALOG_REL,	&Analog[0],		"p1 x-axis"		),
	A("P1 Trackball Y",	BIT_ANALOG_REL,	&Analog[1],		"p1 y-axis"		),
	{"P1 Up",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 up"			},
	{"P1 Down",			BIT_DIGITAL,	DrvJoy3 + 1,	"p1 down"		},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy3 + 2,	"p1 left"		},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy3 + 3,	"p1 right"		},

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 2,	"p2 coin"		},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy2 + 5,	"p2 start"		},
	{"P2 Button 1",		BIT_DIGITAL,	DrvJoy2 + 1,	"p2 fire 1"		},
	{"P2 Button 2",		BIT_DIGITAL,	DrvJoy2 + 0,	"p2 fire 2"		},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"			},
	{"Tilt",			BIT_DIGITAL,	DrvJoy1 + 3,	"tilt"			},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"			},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"			},
	{"Dip C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"			},
};
#undef A
STDINPUTINFO(Liberatr)

static struct BurnDIPInfo LiberatrDIPList[]=
{
	DIP_OFFSET(0x10)
	{0x00, 0xff, 0xff, 0x04, NULL							},
	{0x01, 0xff, 0xff, 0x02, NULL							},
	{0x02, 0xff, 0xff, 0x80, NULL							},

	{0   , 0xfe, 0   ,    4, "Lives"						},
	{0x00, 0x01, 0x03, 0x00, "4"							},
	{0x00, 0x01, 0x03, 0x01, "5"							},
	{0x00, 0x01, 0x03, 0x02, "6"							},
	{0x00, 0x01, 0x03, 0x03, "8"							},

	{0   , 0xfe, 0   ,    4, "Bonus Life"					},
	{0x00, 0x01, 0x0c, 0x00, "15000"						},
	{0x00, 0x01, 0x0c, 0x04, "20000"						},
	{0x00, 0x01, 0x0c, 0x08, "25000"						},
	{0x00, 0x01, 0x0c, 0x0c, "30000"						},

	{0   , 0xfe, 0   ,    4, "Difficulty"					},
	{0x00, 0x01, 0x30, 0x10, "Easy"							},
	{0x00, 0x01, 0x30, 0x00, "Normal"						},
	{0x00, 0x01, 0x30, 0x20, "Hard"							},
	{0x00, 0x01, 0x30, 0x30, "???"							},

	{0   , 0xfe, 0   ,    2, "Unknown"						},
	{0x00, 0x01, 0x40, 0x40, "Off"							},
	{0x00, 0x01, 0x40, 0x00, "On"							},

	{0   , 0xfe, 0   ,    2, "Unknown"						},
	{0x00, 0x01, 0x80, 0x80, "Off"							},
	{0x00, 0x01, 0x80, 0x00, "On"							},

	{0   , 0xfe, 0   ,    4, "Coinage"						},
	{0x01, 0x01, 0x03, 0x03, "2 Coins 1 Credits"			},
	{0x01, 0x01, 0x03, 0x02, "1 Coin  1 Credits"			},
	{0x01, 0x01, 0x03, 0x01, "1 Coin  2 Credits"			},
	{0x01, 0x01, 0x03, 0x00, "Free Play"					},

	{0   , 0xfe, 0   ,    4, "Right Coin"					},
	{0x01, 0x01, 0x0c, 0x00, "*1"							},
	{0x01, 0x01, 0x0c, 0x04, "*4"							},
	{0x01, 0x01, 0x0c, 0x08, "*5"							},
	{0x01, 0x01, 0x0c, 0x0c, "*6"							},

	{0   , 0xfe, 0   ,    2, "Left Coin"					},
	{0x01, 0x01, 0x10, 0x00, "*1"							},
	{0x01, 0x01, 0x10, 0x10, "*2"							},

	{0   , 0xfe, 0   ,    8, "Bonus Coins"					},
	{0x01, 0x01, 0xe0, 0x00, "None"							},
	{0x01, 0x01, 0xe0, 0x80, "1 each 5"						},
	{0x01, 0x01, 0xe0, 0x40, "1 each 4 (+Demo)"				},
	{0x01, 0x01, 0xe0, 0xa0, "1 each 3"						},
	{0x01, 0x01, 0xe0, 0x60, "2 each 4 (+Demo)"				},
	{0x01, 0x01, 0xe0, 0x20, "1 each 2"						},
	{0x01, 0x01, 0xe0, 0xc0, "Freeze Mode"					},
	{0x01, 0x01, 0xe0, 0xe0, "Freeze Mode"					},

	{0   , 0xfe, 0   ,    2, "Service Mode"					},
	{0x02, 0x01, 0x80, 0x80, "Off"							},
	{0x02, 0x01, 0x80, 0x00, "On"							},
};

STDDIPINFO(Liberatr)

static void bitmap_write(UINT16 offset, UINT8 data)
{
	DrvMainRAM[offset] = data;

	// each byte of bitmap ram covers 4 horizontal pixels
	UINT8 x = (offset & 0x3f) << 2;
	UINT8 y = offset >> 6;

	data &= 0xe0;

	UINT8 *dst = DrvVidRAM + (y << 8) + x;
	dst[0] = dst[1] = dst[2] = dst[3] = data;
}

static UINT8 trackball_read()
{
	return ((BurnTrackballRead(0, 1) << 4) & 0xf0) | (BurnTrackballRead(0, 0) & 0x0f);
}

static UINT8 port0_read()
{
	// ctrld selects trackball movement or digital inputs
	if (ctrld) {
		UINT8 tb = trackball_read();
		return ((tb & 0xf0) - (trackball_offset & 0xf0)) | ((tb - trackball_offset) & 0x0f);
	}

	return DrvInputs[0];
}

static UINT8 port1_read()
{
	UINT8 ret = DrvInputs[1] & 0x7f;

	if (scanline >= 245 || scanline < 27) ret |= 0x80;

	return ret;
}

static void output_latch_write(INT32 offset, UINT8 data)
{
	INT32 state = (data >> 4) & 1;

	switch (offset & 7)
	{
		case 4: // ctrld
			// on the rising edge the switch inputs become the trackball counters' starting value
			if (!ctrld && state) {
				UINT8 tb = trackball_read();
				trackball_offset = ((tb & 0xf0) - (DrvInputs[0] & 0xf0)) | ((tb - DrvInputs[0]) & 0x0f);
			}
			ctrld = state;
		break;

		case 7:
			planet_select = state;
		break;
	}
}

static void common_write(UINT16 address, UINT8 data)
{
	switch (address)
	{
		case 0x0000:
		case 0x0001:
			DrvMainRAM[address] = data;
		return;

		case 0x0002:
			DrvVidRAM[(DrvMainRAM[1] << 8) | DrvMainRAM[0]] = data & 0xe0;
		return;
	}

	bitmap_write(address, data);
}

static UINT8 common_read(UINT16 address)
{
	if (address == 0x0002) {
		return DrvVidRAM[(DrvMainRAM[1] << 8) | DrvMainRAM[0]];
	}

	return DrvMainRAM[address];
}

static void liberatr_write(UINT16 address, UINT8 data)
{
	if (address < 0x4000) {
		common_write(address, data);
		return;
	}

	if ((address & 0xfff0) == 0x6000) {
		DrvBaseRAM[address & 0x0f] = data;
		return;
	}

	if ((address & 0xffe0) == 0x6200) {
		DrvColRAM[address & 0x1f] = data;
		return;
	}

	if ((address & 0xfff8) == 0x6c00) {
		output_latch_write(address, data);
		return;
	}

	if ((address & 0xffc0) == 0x6e00) {
		earom_write(address & 0x3f, data);
		return;
	}

	if ((address & 0xfff0) == 0x7000) {
		pokey2_w(address & 0x0f, data);
		return;
	}

	if ((address & 0xfff0) == 0x7800) {
		pokey1_w(address & 0x0f, data);
		return;
	}

	switch (address)
	{
		case 0x6400: // intack
		return;

		case 0x6600:
			earom_ctrl_write(address, data);
		return;

		case 0x6800:
			planet_frame = data;
		return;

		case 0x6a00:
			BurnWatchdogWrite();
		return;
	}
}

static UINT8 liberatr_read(UINT16 address)
{
	if (address < 0x4000) {
		return common_read(address);
	}

	if ((address & 0xffc0) == 0x4000) {
		return earom_read(address);
	}

	if ((address & 0xfff0) == 0x7000) {
		return pokey2_r(address & 0x0f);
	}

	if ((address & 0xfff0) == 0x7800) {
		return pokey1_r(address & 0x0f);
	}

	switch (address)
	{
		case 0x5000:
			return port0_read();

		case 0x5001:
			return port1_read();
	}

	return 0;
}

static void liberatp_write(UINT16 address, UINT8 data)
{
	if (address < 0x4000) {
		common_write(address, data);
		return;
	}

	if ((address & 0xfff0) == 0x4000) {
		DrvBaseRAM[address & 0x0f] = data;
		return;
	}

	if ((address & 0xffe0) == 0x4200) {
		DrvColRAM[address & 0x1f] = data;
		return;
	}

	if ((address & 0xfff8) == 0x4c00) {
		output_latch_write(address, data);
		return;
	}

	if ((address & 0xffc0) == 0x4e00) {
		earom_write(address & 0x3f, data);
		return;
	}

	if ((address & 0xfff0) == 0x5000) {
		pokey2_w(address & 0x0f, data);
		return;
	}

	if ((address & 0xfff0) == 0x5800) {
		pokey1_w(address & 0x0f, data);
		return;
	}

	switch (address)
	{
		case 0x4400: // intack
		return;

		case 0x4600:
			earom_ctrl_write(address, data);
		return;

		case 0x4800:
			planet_frame = data;
		return;

		case 0x4a00:
			BurnWatchdogWrite();
		return;
	}
}

static UINT8 liberatp_read(UINT16 address)
{
	if (address < 0x4000) {
		return common_read(address);
	}

	if ((address & 0xffc0) == 0x4800) {
		return earom_read(address);
	}

	if ((address & 0xfff0) == 0x5000) {
		return pokey2_r(address & 0x0f);
	}

	if ((address & 0xfff0) == 0x5800) {
		return pokey1_r(address & 0x0f);
	}

	switch (address)
	{
		case 0x4000:
			return port0_read();

		case 0x4001:
			return port1_read();
	}

	return 0;
}

static INT32 dsw1_read(INT32)
{
	return DrvDips[0];
}

static INT32 dsw2_read(INT32)
{
	return DrvDips[1];
}

static INT32 DrvDoReset(INT32 clear_mem)
{
	if (clear_mem) {
		memset (AllRam, 0, RamEnd - AllRam);
	}

	M6502Open(0);
	M6502Reset();
	M6502Close();

	PokeyReset();

	BurnWatchdogReset();

	earom_reset();

	planet_frame = 0;
	planet_select = 0;
	ctrld = 0;
	trackball_offset = 0;

	filt_coef = 0.0;
	filt_cap = 0.0;

	nExtraCycles = 0;

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvM6502ROM		= Next; Next += 0x010000;
	DrvPlanetROM	= Next; Next += 0x004000;
	DrvLatScale		= Next; Next += 0x000100;
	DrvLonScale		= Next; Next += 0x000100;

	DrvPalette		= (UINT32*)Next; Next += 0x0019 * sizeof(UINT32);

	AllRam			= Next;

	DrvMainRAM		= Next; Next += 0x004000;
	DrvVidRAM		= Next; Next += 0x010000;
	DrvBaseRAM		= Next; Next += 0x000010;
	DrvColRAM		= Next; Next += 0x000020;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

// The planet is stored in ROM as run-length segments.  Build, for every starting longitude,
// a packed list of (color, length) runs per latitude line so drawing is just a copy.
static void init_planet(INT32 num, UINT8 *planet_rom)
{
	// worst case: 128 lines * (2 header bytes + 32 segments * 2 bytes)
	PlanetData[num] = (UINT8*)BurnMalloc(256 * 128 * (2 + 32 * 2));
	UINT8 *buffer = PlanetData[num];

	for (INT32 longitude = 0; longitude < 0x100; longitude++)
	{
		PlanetOffs[num][longitude] = buffer - PlanetData[num];

		for (INT32 latitude = 0; latitude < 0x80; latitude++)
		{
			UINT8 x_array[32], color_array[32], visible_array[32];
			UINT8 line_color[32], line_x[32];

			UINT8 latitude_scale_factor = DrvLatScale[latitude];

			for (INT32 segment = 0; segment < 0x20; segment++)
			{
				UINT16 address = (latitude << 5) + segment;
				UINT16 planet_data = (planet_rom[address] << 8) | planet_rom[address + 0x1000];

				UINT8 color = (planet_data >> 8) & 0x0f;
				UINT16 length = ((planet_data << 1) & 0x1fe) + ((planet_data >> 15) & 0x01);

				// scale the longitude limit (adding the starting longitude)
				address = longitude + (length >> 1) + (length & 1);
				visible_array[segment] = (address >> 8) & 1;

				UINT8 longitude_scale_factor;
				if (address & 0x80) {
					longitude_scale_factor = 0xff;
				} else {
					address = ((address & 0x7f) << 1) + (((length & 1) || visible_array[segment]) ? 0 : 1);
					longitude_scale_factor = DrvLonScale[address];
				}

				x_array[segment] = (((UINT16)latitude_scale_factor * (UINT16)longitude_scale_factor) + 0x80) >> 8;
				color_array[segment] = color;
			}

			// find the western horizon
			UINT8 start_segment;
			for (start_segment = 0; start_segment < 0x1f; start_segment++) {
				if (visible_array[start_segment]) break;
			}

			UINT8 max_x = (latitude_scale_factor * 0xc0) >> 8;
			if (max_x & 1) max_x += 1;

			// stitch together runs of the same color
			UINT8 segment = start_segment;
			UINT8 segment_count = 0;
			UINT8 i = 0;
			UINT8 x = 0;

			do
			{
				UINT8 color = color_array[segment];
				while (color == color_array[segment])
				{
					x = x_array[segment];
					segment = (segment + 1) & 0x1f;
					if (segment == start_segment)
						break;
				}

				line_color[i] = color;
				line_x[i] = (x > max_x) ? max_x : x;
				i++;
				segment_count++;
			} while ((i < 32) && (x <= max_x));

			*buffer++ = segment_count;

			// center of bitmap - (the number of planet pixels) / 4
			*buffer++ = 128 - ((max_x + 2) / 4);

			UINT8 last_x = 0;
			for (i = 0; i < segment_count; i++)
			{
				UINT8 current_x = (line_x[i] + 1) / 2;

				*buffer++ = line_color[i];
				*buffer++ = current_x - last_x;

				last_x = current_x;
			}
		}
	}
}

static INT32 DrvInit(INT32 prototype)
{
	BurnAllocMemIndex();

	is_prototype = prototype;

	{
		INT32 k = 0;

		if (is_prototype) {
			for (INT32 i = 0; i < 6; i++) {
				if (BurnLoadRom(DrvM6502ROM + 0x6000 + i * 0x1000, k++, 1)) return 1;
			}
			memcpy (DrvM6502ROM + 0xf000, DrvM6502ROM + 0xb000, 0x1000);
		} else {
			for (INT32 i = 0; i < 7; i++) {
				if (BurnLoadRom(DrvM6502ROM + 0x8000 + i * 0x1000, k++, 1)) return 1;
			}
			memcpy (DrvM6502ROM + 0xf000, DrvM6502ROM + 0xe000, 0x1000);
		}

		for (INT32 i = 0; i < 4; i++) {
			if (BurnLoadRom(DrvPlanetROM + i * 0x1000, k++, 1)) return 1;
		}

		// scaling proms are nibble-wide, low nibble prom first
		UINT8 *tmp = (UINT8*)BurnMalloc(0x100);

		if (BurnLoadRom(tmp, k++, 1)) return 1;
		for (INT32 i = 0; i < 0x100; i++) DrvLatScale[i] = tmp[i] & 0x0f;
		if (BurnLoadRom(tmp, k++, 1)) return 1;
		for (INT32 i = 0; i < 0x100; i++) DrvLatScale[i] |= tmp[i] << 4;

		if (BurnLoadRom(tmp, k++, 1)) return 1;
		for (INT32 i = 0; i < 0x100; i++) DrvLonScale[i] = tmp[i] & 0x0f;
		if (BurnLoadRom(tmp, k++, 1)) return 1;
		for (INT32 i = 0; i < 0x100; i++) DrvLonScale[i] |= tmp[i] << 4;

		BurnFree(tmp);
	}

	init_planet(0, DrvPlanetROM + 0x2000);
	init_planet(1, DrvPlanetROM + 0x0000);

	M6502Init(0, TYPE_M6502);
	M6502Open(0);
	// 0page (0-ff) goes through the handler because of the bitmap x/y port at 0x0002
	M6502MapMemory(DrvMainRAM + 0x0100,			0x0100, 0x3fff, MAP_ROM);
	if (is_prototype) {
		M6502MapMemory(DrvM6502ROM + 0x6000,	0x6000, 0xbfff, MAP_ROM);
		M6502SetWriteHandler(liberatp_write);
		M6502SetReadHandler(liberatp_read);
	} else {
		M6502MapMemory(DrvM6502ROM + 0x8000,	0x8000, 0xefff, MAP_ROM);
		M6502SetWriteHandler(liberatr_write);
		M6502SetReadHandler(liberatr_read);
	}
	M6502MapMemory(DrvM6502ROM + 0xf000,		0xf000, 0xffff, MAP_ROM);
	M6502Close();

	BurnWatchdogInit(DrvDoReset, 180);

	PokeyInit(1250000, 2, 1.50, 0);
	PokeySetTotalCyclesCB(M6502TotalCycles);
	PokeyAllPotCallback(0, dsw2_read);
	PokeyAllPotCallback(1, dsw1_read);

	earom_init();

	BurnTrackballInit(1);

	GenericTilesInit();

	DrvDoReset(1);

	return 0;
}

static INT32 LiberatrInit()
{
	return DrvInit(0);
}

static INT32 LiberatpInit()
{
	return DrvInit(1);
}

static INT32 DrvExit()
{
	GenericTilesExit();

	M6502Exit();
	PokeyExit();

	earom_exit();

	BurnTrackballExit();

	BurnFree(PlanetData[0]);
	BurnFree(PlanetData[1]);

	BurnFreeMemIndex();

	is_prototype = 0;

	return 0;
}

static void DrvPaletteUpdate()
{
	// the hardware flips the bit order from 765 to 576 between vram and color ram
	static const UINT8 penmap[0x18] = {
		0x0f, 0x0e, 0x0d, 0x0c, 0x0b, 0x0a, 0x09, 0x08,
		0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00,
		0x10, 0x12, 0x14, 0x16, 0x11, 0x13, 0x15, 0x17
	};

	for (INT32 i = 0; i < 0x18; i++)
	{
		UINT8 data = DrvColRAM[i];

		INT32 r = ((~data >> 3) & 0x07) * 0x24 + 3; if (r == 3) r = 0;
		INT32 g = ((~data >> 0) & 0x07) * 0x24 + 3; if (g == 3) g = 0;
		INT32 b = ((~data >> 5) & 0x06) * 0x24 + 3; if (b == 3) b = 0;

		DrvPalette[penmap[i]] = BurnHighCol(r, g, b, 0);
	}

	DrvPalette[0x18] = BurnHighCol(0, 0, 0, 0);
}

static void draw_planet()
{
	UINT8 *buffer = PlanetData[planet_select] + PlanetOffs[planet_select][planet_frame];

	for (INT32 latitude = 0; latitude < 0x80; latitude++)
	{
		UINT8 base_color = DrvBaseRAM[latitude >> 3] ^ 0x0f;

		UINT8 segment_count = *buffer++;
		INT32 x = *buffer++;
		INT32 sy = 64 + latitude - 13;

		UINT16 *dst = (sy >= 0 && sy < nScreenHeight) ? (pTransDraw + sy * nScreenWidth) : NULL;

		for (INT32 segment = 0; segment < segment_count; segment++)
		{
			UINT8 color = *buffer++;
			UINT8 length = *buffer++;

			if ((color & 0x0c) == 0x0c)
				color = base_color;

			if (dst == NULL) {
				x += length;
				continue;
			}

			for (INT32 i = 0; i < length; i++, x++)
			{
				INT32 sx = (x & 0xff) - 8;
				if (sx >= 0 && sx < nScreenWidth)
					dst[sx] = color;
			}
		}
	}
}

static void draw_bitmap()
{
	for (INT32 sy = 0; sy < nScreenHeight; sy++)
	{
		UINT8 *src = DrvVidRAM + ((sy + 13) << 8) + 8;
		UINT16 *dst = pTransDraw + sy * nScreenWidth;

		for (INT32 sx = 0; sx < nScreenWidth; sx++)
		{
			if (src[sx])
				dst[sx] = (src[sx] >> 5) | 0x10;
		}
	}
}

static INT32 DrvDraw()
{
	DrvPaletteUpdate();

	BurnTransferClear(0x18);

	if (nBurnLayer & 1) draw_planet();
	if (nBurnLayer & 2) draw_bitmap();

	BurnTransferCopy(DrvPalette);

	return 0;
}

static void sound_filter(INT16 *buf, INT32 len)
{
	// op-amp low pass on the pokey outputs (4.7k / 0.01uF)
	if (filt_coef == 0.0) {
		filt_coef = 1.0 - exp(-1.0 / (4700.0 * 0.00000001 * nBurnSoundRate));
	}

	for (INT32 i = 0; i < len; i++) {
		filt_cap += (buf[i * 2 + 0] - filt_cap) * filt_coef;
		buf[i * 2 + 0] = buf[i * 2 + 1] = (INT16)filt_cap;
	}
}

static INT32 DrvFrame()
{
	BurnWatchdogUpdate();

	if (DrvReset) {
		DrvDoReset(1);
	}

	{
		DrvInputs[0] = 0xff;
		DrvInputs[1] = 0xff;

		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
		}

		// upright cabinet only, service mode from the dip
		DrvInputs[0] = (DrvInputs[0] & 0x3f) | 0x40 | (DrvDips[2] & 0x80);

		BurnTrackballConfig(0, AXIS_NORMAL, AXIS_NORMAL);
		BurnTrackballFrame(0, Analog[0], Analog[1], 1, 7);
		BurnTrackballUDLR(0, DrvJoy3[0], DrvJoy3[1], DrvJoy3[2], DrvJoy3[3], 3);
		BurnTrackballUpdate(0);
	}

	INT32 nInterleave = 256;
	INT32 nCyclesTotal[1] = { 1250000 / 60 };
	INT32 nCyclesDone[1] = { nExtraCycles };
	INT32 nSoundBufferPos = 0;

	M6502Open(0);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		scanline = i;

		CPU_RUN(0, M6502);

		// 4 interrupts per frame
		if ((i & 0x3f) == 0x3f) {
			M6502SetIRQLine(0, CPU_IRQSTATUS_HOLD);
		}

		if (pBurnSoundOut) {
			INT32 nSegmentLength = nBurnSoundLen / nInterleave;
			INT16* pSoundBuf = pBurnSoundOut + (nSoundBufferPos << 1);
			pokey_update(pSoundBuf, nSegmentLength);
			nSoundBufferPos += nSegmentLength;
		}
	}

	M6502Close();

	nExtraCycles = nCyclesDone[0] - nCyclesTotal[0];

	if (pBurnSoundOut) {
		INT32 nSegmentLength = nBurnSoundLen - nSoundBufferPos;
		INT16* pSoundBuf = pBurnSoundOut + (nSoundBufferPos << 1);
		if (nSegmentLength) {
			pokey_update(pSoundBuf, nSegmentLength);
		}
		sound_filter(pBurnSoundOut, nBurnSoundLen);
		BurnSoundDCFilter();
	}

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

		pokey_scan(nAction, pnMin);

		BurnWatchdogScan(nAction);
		BurnTrackballScan();

		SCAN_VAR(planet_frame);
		SCAN_VAR(planet_select);
		SCAN_VAR(ctrld);
		SCAN_VAR(trackball_offset);

		SCAN_VAR(nExtraCycles);
	}

	earom_scan(nAction, pnMin);

	return 0;
}


// Liberator (version 2)

static struct BurnRomInfo liberatrRomDesc[] = {
	{ "136012-206.j1",	0x1000, 0x1a0cb4a0, 1 | BRF_PRG | BRF_ESS }, //  0 M6502 Code
	{ "136012-205.kl1",	0x1000, 0x2f071920, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "136012-204.lm1",	0x1000, 0xbcc91827, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "136012-203.n1",	0x1000, 0xb558c3d4, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "136012-202.pr1",	0x1000, 0x569ba7ea, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "136012-201.rs1",	0x1000, 0xd12cd6d0, 1 | BRF_PRG | BRF_ESS }, //  5
	{ "136012-200.t1",	0x1000, 0x1e98d21a, 1 | BRF_PRG | BRF_ESS }, //  6

	{ "136012-110.p8",	0x1000, 0x6eb11221, 2 | BRF_GRA },           //  7 Planet Data
	{ "136012-107.rs8",	0x1000, 0x8a616a63, 2 | BRF_GRA },           //  8
	{ "136012-108.mn8",	0x1000, 0x3f8e4cf6, 2 | BRF_GRA },           //  9
	{ "136012-109.t8",	0x1000, 0xdda0c0ef, 2 | BRF_GRA },           // 10

	{ "136012-123.n6",	0x0100, 0xb8c806e0, 3 | BRF_GRA },           // 11 Latitude Scaler
	{ "136012-124.p6",	0x0100, 0xe51ec78f, 3 | BRF_GRA },           // 12

	{ "136012-125.t7",	0x0100, 0x52ac8dd9, 4 | BRF_GRA },           // 13 Longitude Scaler
	{ "136012-126.s7",	0x0100, 0x2e670aa6, 4 | BRF_GRA },           // 14

	{ "136012-021.c5",	0x0100, 0xffdcd7bc, 5 | BRF_OPT },           // 15 Write Protect PROM
	{ "136012-022.k8",	0x0100, 0x3353edce, 5 | BRF_OPT },           // 16 Sync PROM
};

STD_ROM_PICK(liberatr)
STD_ROM_FN(liberatr)

struct BurnDriver BurnDrvLiberatr = {
	"liberatr", NULL, NULL, NULL, "1982",
	"Liberator (version 2)\0", NULL, "Atari", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, liberatrRomInfo, liberatrRomName, NULL, NULL, NULL, NULL, LiberatrInputInfo, LiberatrDIPInfo,
	LiberatrInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x19,
	240, 232, 4, 3
};


// Liberator (prototype)

static struct BurnRomInfo liberatrpRomDesc[] = {
	{ "l6.bin",			0x1000, 0x78093d06, 1 | BRF_PRG | BRF_ESS }, //  0 M6502 Code
	{ "l5.bin",			0x1000, 0x988db636, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "l4.bin",			0x1000, 0xec114540, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "l3.bin",			0x1000, 0x184c751f, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "l2.bin",			0x1000, 0xc3f61f88, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "l1.bin",			0x1000, 0xef6e9f9e, 1 | BRF_PRG | BRF_ESS }, //  5

	{ "136012-110.p8",	0x1000, 0x6eb11221, 2 | BRF_GRA },           //  6 Planet Data
	{ "136012-107.rs8",	0x1000, 0x8a616a63, 2 | BRF_GRA },           //  7
	{ "136012-108.mn8",	0x1000, 0x3f8e4cf6, 2 | BRF_GRA },           //  8
	{ "136012-109.t8",	0x1000, 0xdda0c0ef, 2 | BRF_GRA },           //  9

	{ "136012-123.n6",	0x0100, 0xb8c806e0, 3 | BRF_GRA },           // 10 Latitude Scaler
	{ "136012-124.p6",	0x0100, 0xe51ec78f, 3 | BRF_GRA },           // 11

	{ "136012-125.t7",	0x0100, 0x52ac8dd9, 4 | BRF_GRA },           // 12 Longitude Scaler
	{ "136012-126.s7",	0x0100, 0x2e670aa6, 4 | BRF_GRA },           // 13

	{ "136012-021.c5",	0x0100, 0xffdcd7bc, 5 | BRF_OPT },           // 14 Write Protect PROM
	{ "136012-022.k8",	0x0100, 0x3353edce, 5 | BRF_OPT },           // 15 Sync PROM
};

STD_ROM_PICK(liberatrp)
STD_ROM_FN(liberatrp)

struct BurnDriver BurnDrvLiberatrp = {
	"liberatrp", "liberatr", NULL, NULL, "1982",
	"Liberator (prototype)\0", NULL, "Atari", "Miscellaneous",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SHOOT, 0,
	NULL, liberatrpRomInfo, liberatrpRomName, NULL, NULL, NULL, NULL, LiberatrInputInfo, LiberatrDIPInfo,
	LiberatpInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x19,
	240, 232, 4, 3
};
