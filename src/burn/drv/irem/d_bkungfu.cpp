// FinalBurn Neo Irem Beyond Kung-Fu driver module
// M62 hardware details based on MAME's m62.cpp / m62_v.cpp by smf and David Haywood (BSD-3-Clause)
// MCU simulation based on MAME's m62_bkungfu_mcu.cpp by David Haywood and Andrea Bogazzi (BSD-3-Clause)

// DINKNOTE:
// 1: Super-Ultra-Mega thumbs-up to Haze and Andrea Andrea Bogazzi for their work on the
// MCU, and the decision to keep sane licensing.
// 2: If anyone wants to use this to emulate the game, feel free, as long as
// your licensing agrees with "BSD-3-Clause"
// 3: This driver was 100% generated without touching or even viewing
// the gpl-garbage m62_bkungfu.cpp file. gfys, really, if that's why you're here.

// The Z80 side (memory map, ports, dips, rom layout) was worked out from the game's own code.
// Notes:
//   This is the Kung-Fu Master board set with a new tile board. The Z80 doesn't have access to video
//   ram, it leaves commands in a 2k mailbox and the MCU draws everything on the tilemap, using text
//   and (encrypted) map data from its own rom (km-z.4h).
//
//   The z80 rom has leftovers from Spelunker II's test mode, i.e. it banks rom through $d003 and
//   writes text straight to $c800. There's no such hardware here, so service mode shows nothing.

#include "tiles_generic.h"
#include "z80_intf.h"
#include "irem_sound.h"
#include "samples.h"

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *DrvZ80ROM;
static UINT8 *DrvM6803ROM;
static UINT8 *DrvMCUROM;
static UINT8 *DrvGfxROM0;
static UINT8 *DrvGfxROM1;
static UINT8 *DrvColPROM;
static UINT8 *DrvHeightPROM;
static UINT8 *DrvZ80RAM;
static UINT8 *DrvSprRAM;
static UINT8 *DrvVidRAM;
static UINT8 *DrvMailbox;

static UINT32 *DrvPalette;
static UINT8 DrvRecalc;

static UINT16 scrollx;
static UINT8 tile_bank;
static UINT8 flipscreen;

static struct {
	INT32 running;
	INT32 hud_enabled;
	UINT32 p1_score;
	UINT32 p2_score;
	UINT32 top_score;
	UINT16 timer;
	UINT8 lives;
	UINT8 player_energy;
	UINT8 boss_energy;
	UINT8 floor;
	UINT8 floor_state;
	UINT8 valid;
	UINT8 level;
	INT32 level_row;
	INT32 level_column;
	INT32 level_cycles; // z80 cycles until the next step, 0 = idle
} mcu;

static INT32 nExtraCycles[2];

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[8];
static UINT8 DrvDips[2];
static UINT8 DrvInputs[3];
static UINT8 DrvReset;

#define Z80_CLOCK			3072000
#define M6803_CLOCK			894886

// 175us per 4x1 tile step, 56 columns * 26 rows takes about 14 frames
#define LEVEL_STEP_CYCLES	((INT32)((INT64)Z80_CLOCK * 175 / 1000000))

static struct BurnInputInfo BkungfuInputList[] = {
	{"P1 Coin",				BIT_DIGITAL,	DrvJoy1 + 3,	"p1 coin"	},
	{"P1 Start",			BIT_DIGITAL,	DrvJoy1 + 0,	"p1 start"	},
	{"P1 Up",				BIT_DIGITAL,	DrvJoy2 + 3,	"p1 up"		},
	{"P1 Down",				BIT_DIGITAL,	DrvJoy2 + 2,	"p1 down"	},
	{"P1 Left",				BIT_DIGITAL,	DrvJoy2 + 1,	"p1 left"	},
	{"P1 Right",			BIT_DIGITAL,	DrvJoy2 + 0,	"p1 right"	},
	{"P1 Button 1",			BIT_DIGITAL,	DrvJoy2 + 7,	"p1 fire 1"	},
	{"P1 Button 2",			BIT_DIGITAL,	DrvJoy2 + 5,	"p1 fire 2"	},

	{"P2 Coin",				BIT_DIGITAL,	DrvJoy3 + 4,	"p2 coin"	},
	{"P2 Start",			BIT_DIGITAL,	DrvJoy1 + 1,	"p2 start"	},
	{"P2 Up",				BIT_DIGITAL,	DrvJoy3 + 3,	"p2 up"		},
	{"P2 Down",				BIT_DIGITAL,	DrvJoy3 + 2,	"p2 down"	},
	{"P2 Left",				BIT_DIGITAL,	DrvJoy3 + 1,	"p2 left"	},
	{"P2 Right",			BIT_DIGITAL,	DrvJoy3 + 0,	"p2 right"	},
	{"P2 Button 1",			BIT_DIGITAL,	DrvJoy3 + 7,	"p2 fire 1"	},
	{"P2 Button 2",			BIT_DIGITAL,	DrvJoy3 + 5,	"p2 fire 2"	},

	{"Reset",				BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Service",				BIT_DIGITAL,	DrvJoy1 + 2,	"service"	},
	{"Dip A",				BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",				BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};

STDINPUTINFO(Bkungfu)

static struct BurnDIPInfo BkungfuDIPList[]=
{
	DIP_OFFSET(0x12)
	{0x00, 0xff, 0xff, 0xff, NULL						},
	{0x01, 0xff, 0xff, 0xfd, NULL						},

	{0   , 0xfe, 0   ,    2, "Difficulty"				},
	{0x00, 0x01, 0x01, 0x01, "Easy"						},
	{0x00, 0x01, 0x01, 0x00, "Hard"						},

	{0   , 0xfe, 0   ,    2, "Energy Loss"				},
	{0x00, 0x01, 0x02, 0x02, "Slow"						},
	{0x00, 0x01, 0x02, 0x00, "Fast"						},

	{0   , 0xfe, 0   ,    4, "Lives"					},
	{0x00, 0x01, 0x0c, 0x08, "2"						},
	{0x00, 0x01, 0x0c, 0x0c, "3"						},
	{0x00, 0x01, 0x0c, 0x04, "4"						},
	{0x00, 0x01, 0x0c, 0x00, "5"						},

	{0   , 0xfe, 0   ,   16, "Coinage"					},
	{0x00, 0x01, 0xf0, 0xa0, "6 Coins 1 Credits"		},
	{0x00, 0x01, 0xf0, 0xb0, "5 Coins 1 Credits"		},
	{0x00, 0x01, 0xf0, 0xc0, "4 Coins 1 Credits"		},
	{0x00, 0x01, 0xf0, 0xd0, "3 Coins 1 Credits"		},
	{0x00, 0x01, 0xf0, 0x10, "8 Coins 3 Credits"		},
	{0x00, 0x01, 0xf0, 0xe0, "2 Coins 1 Credits"		},
	{0x00, 0x01, 0xf0, 0x20, "5 Coins 3 Credits"		},
	{0x00, 0x01, 0xf0, 0x30, "3 Coins 2 Credits"		},
	{0x00, 0x01, 0xf0, 0xf0, "1 Coin  1 Credits"		},
	{0x00, 0x01, 0xf0, 0x40, "2 Coins 3 Credits"		},
	{0x00, 0x01, 0xf0, 0x90, "1 Coin  2 Credits"		},
	{0x00, 0x01, 0xf0, 0x80, "1 Coin  3 Credits"		},
	{0x00, 0x01, 0xf0, 0x70, "1 Coin  4 Credits"		},
	{0x00, 0x01, 0xf0, 0x60, "1 Coin  5 Credits"		},
	{0x00, 0x01, 0xf0, 0x50, "1 Coin  6 Credits"		},
	{0x00, 0x01, 0xf0, 0x00, "Free Play"				},

	{0   , 0xfe, 0   ,    2, "Flip Screen"				},
	{0x01, 0x01, 0x01, 0x01, "Off"						},
	{0x01, 0x01, 0x01, 0x00, "On"						},

	{0   , 0xfe, 0   ,    2, "Cabinet"					},
	{0x01, 0x01, 0x02, 0x00, "Upright"					},
	{0x01, 0x01, 0x02, 0x02, "Cocktail"					},

	// only changes the prices on the credit screen. the code that counts coins checks 0x20 instead.
	{0   , 0xfe, 0   ,    2, "Coin Mode (Display)"		},
	{0x01, 0x01, 0x04, 0x04, "Mode 1"					},
	{0x01, 0x01, 0x04, 0x00, "Mode 2"					},

	// press start 2 to stop, start 1 to continue
	{0   , 0xfe, 0   ,    2, "Stop Mode (Cheat)"		},
	{0x01, 0x01, 0x20, 0x20, "Off"						},
	{0x01, 0x01, 0x20, 0x00, "On"						},

	{0   , 0xfe, 0   ,    2, "Invulnerability (Cheat)"	},
	{0x01, 0x01, 0x40, 0x40, "Off"						},
	{0x01, 0x01, 0x40, 0x00, "On"						},

	{0   , 0xfe, 0   ,    2, "Service Mode (Broken)"	},
	{0x01, 0x01, 0x80, 0x80, "Off"						},
	{0x01, 0x01, 0x80, 0x00, "On"						},
};

STDDIPINFO(Bkungfu)

// Commands and hud values are acknowledged by writing 0xfe back
static void mcu_done(INT32 offset)
{
	DrvMailbox[offset] = 0xfe;
}

static UINT16 mcu_rom_word(UINT16 address)
{
	return DrvMCUROM[address & 0x7fff] | (DrvMCUROM[(address + 1) & 0x7fff] << 8);
}

// First layer of encryption, starts at $153d in the rom
static UINT8 mcu_decrypt(UINT16 address)
{
	if (address >= 0x8000) return 0xff;

	UINT8 cipher = DrvMCUROM[address];
	UINT8 sum = (address & 0xff) + (address >> 8);

	if (sum & 1) {
		return (sum ^ ((sum & 2) ? 0x7e : 0x12)) - 0x20 - cipher;
	}

	return cipher ^ sum ^ ((sum & 2) ? 0x5e : 0xae);
}

// Second layer, used for tiles, attributes and pointers
static UINT8 mcu_payload(UINT16 address)
{
	UINT8 value = mcu_decrypt(address);

	if (((address & 0xff) + (address >> 8)) & 1) {
		return 0x60 - value;
	}

	return ((value & 0x20) ? 0xa0 : 0x60) - value - ((value & 1) ? 0 : 2);
}

static UINT16 mcu_payload_word(UINT16 address)
{
	return mcu_payload(address) | (mcu_payload(address + 1) << 8);
}

// Text and objects only have coordinates for a 64x32 page, so repeat them on all 4 pages
static void mcu_page_write(INT32 offset, UINT8 data)
{
	offset &= 0xfff;

	for (INT32 page = 0; page < 4; page++) {
		DrvVidRAM[((offset & 0xf80) << 2) | (page << 7) | (offset & 0x7f)] = data;
	}
}

static void mcu_draw_digits(INT32 x, INT32 y, UINT32 number, INT32 digits)
{
	for (INT32 i = 0; i < digits; i++) {
		mcu_page_write((y * 64 + x + i) * 2, 0x30 + ((number >> ((digits - 1 - i) * 4)) & 0xf));
	}
}

static void mcu_draw_energy(INT32 y, UINT8 energy, UINT8 tile)
{
	if (energy > 0x40) return;

	for (INT32 i = 0; i < 8; i++) {
		INT32 part = energy - (i * 8);
		if (part > 8) part = 8;

		mcu_page_write((y * 64 + 0x17 + i) * 2, (part > 0) ? (tile + 8 - part) : 0xc2);
	}
}

static void mcu_draw_hud(INT32 slot)
{
	if (!mcu.hud_enabled) return;

	switch (slot)
	{
		case 0: mcu_draw_digits(0x14, 0, mcu.p1_score, 6); break;
		case 1: mcu_draw_digits(0x29, 0, mcu.p2_score, 6); break;
		case 2: mcu_draw_digits(0x1f, 0, mcu.top_score, 6); break;
		case 3: mcu_draw_digits(0x25, 5, mcu.timer, 4); break;

		case 4: {
			INT32 lit = mcu.floor - ((mcu.floor_state == 2) ? 1 : 0); // current floor blinks
			for (INT32 i = 0; i < 8; i++) {
				mcu_page_write((3 * 64 + 0x20 + i * 2) * 2, (i <= lit) ? 0xd5 : 0xd6);
			}
		}
		break;

		case 5: mcu_draw_digits(0x2d, 5, mcu.lives, 1); break;
		case 6: mcu_draw_energy(2, mcu.player_energy, 0xc4); break;
		case 7: mcu_draw_energy(4, mcu.boss_energy, 0xcc); break;
	}
}

// Mailbox $10-$2f, 8 hud values. The first byte of each triggers it, followed by the data
static void mcu_hud_write(INT32 slot)
{
	UINT8 *data = DrvMailbox + 0x10 + slot * 4;
	UINT32 bcd = (data[1] << 16) | (data[2] << 8) | data[3];

	switch (slot)
	{
		case 0: mcu.p1_score = bcd; break;
		case 1: mcu.p2_score = bcd; break;
		case 2: mcu.top_score = bcd; break;
		case 3: mcu.timer = bcd >> 8; break;
		case 4: mcu.floor = data[1]; mcu.floor_state = data[0]; break;
		case 5: mcu.lives = data[1]; break;
		case 6: mcu.player_energy = data[1]; break;
		case 7: mcu.boss_energy = data[1]; break;
	}

	mcu.valid |= 1 << slot;
	mcu_draw_hud(slot);
	mcu_done(0x10 + slot * 4);
}

// Text stream: 00 = end, 01 aa = set attribute, 02 ll hh = set position, others = tile
// The position and attribute carry over from (and back to) pos and attr
static void mcu_draw_text(UINT8 *src, INT32 mask, UINT16 address, UINT16 *pos, UINT8 *attr)
{
	for (INT32 i = 0; i <= mask; i++)
	{
		UINT8 data = src[address++ & mask];

		if (data == 0x00) return;

		if (data == 0x01) {
			*attr = src[address++ & mask];
		} else if (data == 0x02) {
			*pos = src[address & mask] | (src[(address + 1) & mask] << 8);
			address += 2;
		} else {
			mcu_page_write(*pos + 0, data);
			mcu_page_write(*pos + 1, *attr);
			*pos = (*pos & ~0x7f) | ((*pos + 2) & 0x7f);
		}
	}
}

// Same, but position and attribute are kept in the mailbox (3 bytes at param)
static void mcu_draw_mailbox_text(UINT8 *src, INT32 mask, UINT16 address, INT32 param)
{
	UINT16 pos = DrvMailbox[param + 0] | (DrvMailbox[param + 1] << 8);
	UINT8 attr = DrvMailbox[param + 2];

	mcu_draw_text(src, mask, address, &pos, &attr);

	DrvMailbox[param + 0] = pos & 0xff;
	DrvMailbox[param + 1] = pos >> 8;
	DrvMailbox[param + 2] = attr;
}

// Title dragons, flames, doors and trapdoors
static void mcu_draw_object(UINT8 id)
{
	if (id < 0x80 || id > 0x90) return;

	UINT16 record = mcu_rom_word(0x100 + (id - 0x80) * 2);
	if (record == 0 || record >= 0x7ffb) return;

	INT32 width = DrvMCUROM[record];
	UINT16 dest = mcu_rom_word(record + 1);
	UINT16 address = mcu_rom_word(record + 3);
	if (width == 0 || width > 0x20) return;

	UINT8 attr = 0;

	for (INT32 cell = 0; cell < 512 && address < 0x8000; address++)
	{
		UINT8 token = mcu_decrypt(address);

		if (token == 0x5e || token == 0x60) return;

		if (token == 0x5f) {
			attr = mcu_payload(++address);
			continue;
		}

		INT32 offset = dest + (cell / width) * 0x80 + (cell % width) * 2;
		mcu_page_write(offset + 0, mcu_payload(address));
		mcu_page_write(offset + 1, attr);
		cell++;
	}
}

// Finds one tile/attribute pair in a level stream (00 = end, 01 aa = set attribute)
static INT32 mcu_level_tile(UINT16 address, INT32 index, UINT8 *tile, UINT8 *attr)
{
	*attr = 0;

	while (address < 0x8000)
	{
		UINT8 data = mcu_payload(address++);

		if (data == 0x00) return 0;

		if (data == 0x01) {
			*attr = mcu_payload(address++);
		} else if (index-- == 0) {
			*tile = data;
			return 1;
		}
	}

	return 0;
}

// Draw 4x1 tiles of the current level.
// Each pair of 4 tile wide columns has 2 entries in the level: one for the top 10 rows, another for the
// bottom 16. An entry points to 4 streams, which are all 2 tiles wide and placed left to right.
static void mcu_draw_level_step(INT32 column, INT32 row)
{
	UINT8 *dest = DrvVidRAM + ((row + 6) * 256 + column * 4) * 2;

	INT32 lower = (row >= 10) ? 1 : 0;
	INT32 line = lower ? (row - 10) : row;

	UINT16 level = mcu_rom_word(0x200 + (mcu.level & 0x0f) * 2);
	UINT16 entry = mcu_payload_word(level + ((column & ~1) | lower) * 2);

	for (INT32 x = 0; x < 4; x++)
	{
		UINT8 tile, attr;
		UINT16 stream = mcu_payload_word(entry + ((column & 1) * 4) + (x & 2));

		if (!mcu_level_tile(stream, line * 2 + (x & 1), &tile, &attr)) {
			tile = 0x05; // blank
			attr = 0x19;
		}

		dest[x * 2 + 0] = tile;
		dest[x * 2 + 1] = attr;
	}
}

static void mcu_update(INT32 cycles)
{
	if (mcu.level_cycles == 0) return;

	mcu.level_cycles -= cycles;

	while (mcu.level_cycles <= 0)
	{
		mcu_draw_level_step(mcu.level_column, mcu.level_row);

		if (++mcu.level_row == 26) {
			mcu.level_row = 0;

			if (++mcu.level_column == 56) {
				mcu.level_cycles = 0;
				mcu_done(0);
				return;
			}
		}

		mcu.level_cycles += LEVEL_STEP_CYCLES;
	}
}

static void mcu_command(UINT8 command)
{
	switch (command)
	{
		case 0x01: // select level
			mcu.level = DrvMailbox[1];
		break;

		case 0x02: // draw level, acknowledged when it's finished
			mcu.level_row = 0;
			mcu.level_column = 0;
			mcu.level_cycles = LEVEL_STEP_CYCLES;
		return;

		case 0x05: // sent after 0x0f for some of the objects, purpose unknown
		break;

		case 0x08: // clear screen, hud off
			if (mcu.running) {
				for (INT32 i = 0; i < 0x4000; i += 2) {
					DrvVidRAM[i + 0] = DrvMailbox[2];
					DrvVidRAM[i + 1] = DrvMailbox[1];
				}
			}
			mcu.hud_enabled = 0;
		break;

		case 0x0a: // draw hud
		{
			UINT16 pos = 0;
			UINT8 attr = 0;
			mcu_draw_text(DrvMCUROM, 0x7fff, mcu_rom_word(0x140), &pos, &attr);

			mcu.hud_enabled = 1;
			for (INT32 i = 0; i < 8; i++) {
				if (mcu.valid & (1 << i)) mcu_draw_hud(i);
			}
		}
		break;

		case 0x0c: // text from the mailbox
			if (mcu.running) mcu_draw_mailbox_text(DrvMailbox, 0x7ff, 0x100, 3);
		break;

		case 0x0d: // text from rom
		case 0x14:
			if (mcu.running) mcu_draw_mailbox_text(DrvMCUROM, 0x7fff, mcu_rom_word(DrvMailbox[1] * 2), 2);
		break;

		case 0x0f: // object from rom
			mcu_draw_object(DrvMailbox[1]);
		break;

		case 0x10: // 2 digit number
			if (mcu.running) {
				INT32 pos = DrvMailbox[2] | (DrvMailbox[3] << 8);
				mcu_page_write(pos + 0, 0x30 | (DrvMailbox[1] >> 4));
				mcu_page_write(pos + 1, DrvMailbox[4]);
				mcu_page_write(pos + 2, 0x30 | (DrvMailbox[1] & 0x0f));
				mcu_page_write(pos + 3, DrvMailbox[4]);
			}
		break;

		case 0xfe: // boot handshake
			mcu.running = 1;
			for (INT32 i = 0x10; i < 0x30; i += 4) mcu_done(i);
			mcu_done(0x102);
			mcu_done(0x106);
			mcu_done(0x118);
			mcu_done(0x11c);
		break;

		default:
			if (command) bprintf(0, _T("mcu: unknown command %2.2x\n"), command);
		return;
	}

	mcu_done(0);
}

static void __fastcall bkungfu_main_write(UINT16 address, UINT8 data)
{
	if ((address & 0xf800) == 0xc800) {
		INT32 offset = address & 0x7ff;

		DrvMailbox[offset] = data;

		if (offset == 0) {
			mcu_command(data);
		} else if (mcu.running && offset >= 0x10 && offset < 0x30 && (offset & 3) == 0) {
			mcu_hud_write((offset - 0x10) / 4);
		}
		return;
	}
}

static UINT8 __fastcall bkungfu_main_read(UINT16)
{
	return 0xff;
}

static void __fastcall bkungfu_main_write_port(UINT16 port, UINT8 data)
{
	switch (port & 0xff)
	{
		case 0x00:
			IremSoundWrite(data);
		return;

		case 0x01:
			// bits 1, 2: coin counters
			flipscreen = (data ^ ~DrvDips[1]) & 1;
		return;

		case 0x80:
			scrollx = (scrollx & 0xff00) | data;
		return;

		case 0x81:
			scrollx = (scrollx & 0x00ff) | (data << 8);
		return;

		case 0x83:
			tile_bank = data & 1;
		return;

		case 0x82: // written once at boot, always 0
		case 0x84:
		return;
	}
}

static UINT8 __fastcall bkungfu_main_read_port(UINT16 port)
{
	switch (port & 0xff)
	{
		case 0x00:
		case 0x01:
		case 0x02:
			return DrvInputs[port & 3];

		case 0x03:
			return DrvDips[0];

		case 0x04:
			return DrvDips[1];
	}

	return 0xff;
}

static tilemap_callback( bg )
{
	UINT8 code = DrvVidRAM[offs * 2 + 0];
	UINT8 attr = DrvVidRAM[offs * 2 + 1];
#if 0
	// FIRST VERSION
	// the hud and the last 6 colors are in front of the sprites
	INT32 group = ((offs / 256) < 6 || (attr & 0x1f) >= 0x1a) ? 1 : 0;
#endif
#if 0
	// SECOND VERSION (fix titlescreen)
	// the hud and the last 4 colors are in front of the sprites. color 0x1a has to be behind,
	// it's used for the fire on the title screen, where the player shows up
	INT32 group = ((offs / 256) < 6 || (attr & 0x1f) >= 0x1c) ? 1 : 0;
#endif
	// Third version:
	// Fix titlescreen
	// 0x60 over all: text layer, game over
	INT32 group = ((offs / 256) < 6 || (attr & 0x1f) >= 0x1c || attr == 0x60) ? 1 : 0;

	TILE_SET_INFO(0, code | ((attr & 0xe0) << 3) | (tile_bank << 11), attr & 0x1f, TILE_GROUP(group));
}

// The 2nd AY8910 triggers the analog drums (TR-606 style), these use samples just like in d_m62
static void drumkit_write(UINT8 data)
{
	if (data == 0xff) return; // init

	if (data & 0x01) BurnSamplePlay(2); // bass drum
	if (data & 0x02) BurnSamplePlay(1); // snare drum
	if (data & 0x04) BurnSamplePlay(3); // open hat
	if (data & 0x08) BurnSamplePlay(0); // closed hat
}

static INT32 DrvDoReset()
{
	memset (AllRam, 0, RamEnd - AllRam);

	ZetOpen(0);
	ZetReset();
	ZetClose();

	IremSoundReset();
	BurnSampleReset();

	memset (&mcu, 0, sizeof(mcu));

	scrollx = 0;
	tile_bank = 0;
	flipscreen = 0;

	memset (nExtraCycles, 0, sizeof(nExtraCycles));

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvZ80ROM		= Next; Next += 0x00c000;
	DrvM6803ROM		= Next; Next += 0x010000;
	DrvMCUROM		= Next; Next += 0x008000;

	DrvGfxROM0		= Next; Next += 0x1000 * 8 * 8;
	DrvGfxROM1		= Next; Next += 0x0800 * 16 * 16;

	DrvColPROM		= Next; Next += 0x000600;
	DrvHeightPROM	= Next; Next += 0x000020;

	DrvPalette		= (UINT32*)Next; Next += 0x200 * sizeof(UINT32);

	AllRam			= Next;

	DrvZ80RAM		= Next; Next += 0x001000;
	DrvSprRAM		= Next; Next += 0x000100;
	DrvMailbox		= Next; Next += 0x000800;
	DrvVidRAM		= Next; Next += 0x004000;

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static INT32 DrvGfxDecode()
{
	INT32 Plane0[3] = { RGN_FRAC(0x18000, 2, 3), RGN_FRAC(0x18000, 1, 3), 0 };
	INT32 Plane1[3] = { RGN_FRAC(0x30000, 2, 3), RGN_FRAC(0x30000, 1, 3), 0 };
	INT32 XOffs[16] = { STEP8(0,1), STEP8(128,1) };
	INT32 YOffs[16] = { STEP16(0,8) };

	UINT8 *tmp = (UINT8*)BurnMalloc(0x30000);
	if (tmp == NULL) return 1;

	memcpy (tmp, DrvGfxROM0, 0x18000);
	GfxDecode(0x1000, 3,  8,  8, Plane0, XOffs, YOffs, 0x040, tmp, DrvGfxROM0);

	memcpy (tmp, DrvGfxROM1, 0x30000);
	GfxDecode(0x0800, 3, 16, 16, Plane1, XOffs, YOffs, 0x100, tmp, DrvGfxROM1);

	BurnFree (tmp);

	return 0;
}

static INT32 DrvInit()
{
	BurnSetRefreshRate(56.338028);

	BurnAllocMemIndex();

	{
		INT32 k = 0;
		for (INT32 i = 0; i < 3; i++) if (BurnLoadRom(DrvZ80ROM + i * 0x4000, k++, 1)) return 1;
		for (INT32 i = 1; i < 4; i++) if (BurnLoadRom(DrvM6803ROM + i * 0x4000, k++, 1)) return 1;
		if (BurnLoadRom(DrvMCUROM, k++, 1)) return 1;
		for (INT32 i = 0; i < 3; i++) if (BurnLoadRom(DrvGfxROM0 + i * 0x8000, k++, 1)) return 1;
		for (INT32 i = 0; i < 12; i++) if (BurnLoadRom(DrvGfxROM1 + i * 0x4000, k++, 1)) return 1;
		for (INT32 i = 0; i < 6; i++) if (BurnLoadRom(DrvColPROM + i * 0x100, k++, 1)) return 1;
		if (BurnLoadRom(DrvHeightPROM, k++, 1)) return 1;

		if (DrvGfxDecode()) return 1;
	}

	ZetInit(0);
	ZetOpen(0);
	ZetMapMemory(DrvZ80ROM,		0x0000, 0xbfff, MAP_ROM);
	ZetMapMemory(DrvSprRAM,		0xc000, 0xc0ff, MAP_RAM);
	ZetMapMemory(DrvMailbox,	0xc800, 0xcfff, MAP_ROM); // writes go through handler
	ZetMapMemory(DrvZ80RAM,		0xe000, 0xefff, MAP_RAM);
	ZetSetWriteHandler(bkungfu_main_write);
	ZetSetReadHandler(bkungfu_main_read);
	ZetSetOutHandler(bkungfu_main_write_port);
	ZetSetInHandler(bkungfu_main_read_port);
	ZetClose();

	IremSoundInit(DrvM6803ROM, 1, Z80_CLOCK, drumkit_write);
	AY8910SetBuffered(ZetTotalCycles, Z80_CLOCK);

	bBurnSampleTrimSampleEnd = 1;
	BurnSampleInit(1);
	BurnSampleSetAllRoutesAllSamples(0.40, BURN_SND_ROUTE_BOTH);
	BurnSampleSetAllRoutes(0, 0.11, BURN_SND_ROUTE_BOTH); // hats are quieter
	BurnSampleSetAllRoutes(3, 0.11, BURN_SND_ROUTE_BOTH);

	GenericTilesInit();
	GenericTilemapInit(0, TILEMAP_SCAN_ROWS, bg_map_callback, 8, 8, 256, 32);
	GenericTilemapSetGfx(0, DrvGfxROM0, 3, 8, 8, 0x1000 * 8 * 8, 0x000, 0x1f);
	GenericTilemapSetScrollRows(0, 32);
	GenericTilemapSetOffsets(0, -128, 0);

	DrvDoReset();

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();
	ZetExit();
	IremSoundExit();
	BurnSampleExit();

	BurnFreeMemIndex();

	return 0;
}

static void DrvPaletteInit()
{
	for (INT32 i = 0; i < 0x200; i++)
	{
		UINT8 *prom = DrvColPROM + ((i & 0x100) * 3) + (i & 0xff);
		INT32 rgb[3];

		for (INT32 j = 0; j < 3; j++) {
			UINT8 d = prom[j * 0x100];
			rgb[j] = ((d >> 0) & 1) * 0x0e + ((d >> 1) & 1) * 0x1f + ((d >> 2) & 1) * 0x43 + ((d >> 3) & 1) * 0x8f;
		}

		DrvPalette[i] = BurnHighCol(rgb[0], rgb[1], rgb[2], 0);
	}
}

static void draw_sprites()
{
	for (INT32 offs = 0; offs < 0x100; offs += 8)
	{
		UINT8 *ram = DrvSprRAM + offs;

		INT32 color = ram[0] & 0x1f;
		INT32 sy    = 369 - (ram[2] | ((ram[3] & 1) << 8));
		INT32 code  = ram[4] | ((ram[5] & 7) << 8);
		INT32 flipx = ram[5] & 0x40;
		INT32 flipy = ram[5] & 0x80;
		INT32 sx    = ram[6] | ((ram[7] & 1) << 8);

		INT32 height = 1 << (DrvHeightPROM[(code >> 5) & 0x1f] & 3); // 1, 2 or 4 tiles tall

		code &= ~(height - 1);
		sy -= (height - 1) * 16;

		if (flipscreen) {
			sx = 494 - sx;
			sy = 242 - (height - 1) * 16 - sy;
			flipx = !flipx;
			flipy = !flipy;
		}

		for (INT32 i = 0; i < height; i++) {
			Draw16x16MaskTile(pTransDraw, code + (flipy ? (height - 1 - i) : i), sx - 128, sy + i * 16, flipx, flipy, color, 3, 0, 0x100, DrvGfxROM1);
		}
	}
}

static INT32 DrvDraw()
{
	if (DrvRecalc) {
		DrvPaletteInit();
		DrvRecalc = 0;
	}

	GenericTilemapSetFlip(0, flipscreen ? TMAP_FLIPXY : 0);

	// when flipped, the game moves the playfield by 4 and the sprites by 2 pixels to compensate for the hw
	INT32 adjust = flipscreen ? 4 : 0;

	for (INT32 i = 0; i < 32; i++) {
		GenericTilemapSetScrollRow(0, i, adjust + ((i < 6) ? 0 : scrollx));
	}

	BurnTransferClear();

	if (nBurnLayer & 1) GenericTilemapDraw(0, pTransDraw, TMAP_SET_GROUP(0));
	if (nSpriteEnable & 1) draw_sprites();
	if (nBurnLayer & 2) GenericTilemapDraw(0, pTransDraw, TMAP_SET_GROUP(1));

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
		}

		ProcessJoystick(&DrvInputs[1], 0, 3,2,1,0, INPUT_CLEAROPPOSITES | INPUT_ISACTIVELOW | INPUT_MAKEACTIVELOW);
		ProcessJoystick(&DrvInputs[2], 1, 3,2,1,0, INPUT_CLEAROPPOSITES | INPUT_ISACTIVELOW | INPUT_MAKEACTIVELOW);
	}

	ZetNewFrame();
	M6803NewFrame();

	INT32 nInterleave = MSM5205CalcInterleave(0, Z80_CLOCK);
	INT32 nCyclesTotal[2] = { (INT32)((INT64)Z80_CLOCK * 100 / nBurnFPS), (INT32)((INT64)M6803_CLOCK * 100 / nBurnFPS) };
	INT32 nCyclesDone[2] = { nExtraCycles[0], nExtraCycles[1] };

	ZetOpen(0);
	M6803Open(0);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		INT32 nPrevious = nCyclesDone[0];
		CPU_RUN(0, Zet);
		mcu_update(nCyclesDone[0] - nPrevious);

		if (i == nInterleave - 1) ZetSetIRQLine(0, CPU_IRQSTATUS_HOLD);

		CPU_RUN(1, M6803);

		MSM5205Update();
		IremSoundClockSlave();
	}

	M6803Close();

	if (pBurnSoundOut) {
		AY8910Render(pBurnSoundOut, nBurnSoundLen);
		MSM5205Render(0, pBurnSoundOut, nBurnSoundLen);
		MSM5205Render(1, pBurnSoundOut, nBurnSoundLen);
		BurnSampleRender(pBurnSoundOut, nBurnSoundLen);
	}

	ZetClose();

	nExtraCycles[0] = nCyclesDone[0] - nCyclesTotal[0];
	nExtraCycles[1] = nCyclesDone[1] - nCyclesTotal[1];

	if (pBurnDraw) {
		DrvDraw();
	}

	return 0;
}

static INT32 DrvScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029743;
	}

	if (nAction & ACB_VOLATILE) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");

		ZetScan(nAction);
		IremSoundScan(nAction, pnMin);
		BurnSampleScan(nAction, pnMin);

		SCAN_VAR(mcu);
		SCAN_VAR(scrollx);
		SCAN_VAR(tile_bank);
		SCAN_VAR(flipscreen);
		SCAN_VAR(nExtraCycles);
	}

	return 0;
}


// Beyond Kung-Fu

static struct BurnRomInfo bkungfuRomDesc[] = {
	{ "km-a.4e",		0x04000, 0x083632aa, 1 | BRF_PRG | BRF_ESS }, //  0 Z80 Code
	{ "km-a.4d",		0x04000, 0x08b14684, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "km-z.7j",		0x04000, 0x2bd2aa83, 1 | BRF_PRG | BRF_ESS }, //  2

	{ "km-a.3a",		0x04000, 0xbb709dd6, 2 | BRF_PRG | BRF_ESS }, //  3 M6803 Code / ADPCM Data
	{ "km-a.3d",		0x04000, 0xef8551cb, 2 | BRF_PRG | BRF_ESS }, //  4
	{ "km-a.3f",		0x04000, 0xbec93bdc, 2 | BRF_PRG | BRF_ESS }, //  5

	{ "km-z.4h",		0x08000, 0x252bb4a9, 3 | BRF_PRG | BRF_ESS }, //  6 MCU Data

	{ "km-z.3d",		0x08000, 0xa8007429, 4 | BRF_GRA }, //  7 Tiles
	{ "km-z.3c",		0x08000, 0xa99be837, 4 | BRF_GRA }, //  8
	{ "km-z.3a",		0x08000, 0x0bb7fda0, 4 | BRF_GRA }, //  9

	{ "km-b.4k",		0x04000, 0x7e8bec97, 5 | BRF_GRA }, // 10 Sprites
	{ "km-b.4f",		0x04000, 0x3a75305b, 5 | BRF_GRA }, // 11
	{ "km-b.4l",		0x04000, 0xfe746127, 5 | BRF_GRA }, // 12
	{ "km-b.4h",		0x04000, 0xf322c5dd, 5 | BRF_GRA }, // 13
	{ "km-b.3n",		0x04000, 0xb88a4d16, 5 | BRF_GRA }, // 14
	{ "km-b.4n",		0x04000, 0xf92be992, 5 | BRF_GRA }, // 15
	{ "km-b.4m",		0x04000, 0x53623913, 5 | BRF_GRA }, // 16
	{ "km-b.3m",		0x04000, 0x1d1ec6f2, 5 | BRF_GRA }, // 17
	{ "km-b.4c",		0x04000, 0x31cb5b98, 5 | BRF_GRA }, // 18
	{ "km-b.4e",		0x04000, 0x942e60fc, 5 | BRF_GRA }, // 19
	{ "km-b.4d",		0x04000, 0x90a03502, 5 | BRF_GRA }, // 20
	{ "km-b.4a",		0x04000, 0x018509c2, 5 | BRF_GRA }, // 21

	{ "km-z-1j",		0x00100, 0x1da0ad7f, 6 | BRF_GRA }, // 22 Tile Palette Red
	{ "km-z-1h",		0x00100, 0x23a217c0, 6 | BRF_GRA }, // 23 Tile Palette Green
	{ "km-z-1f",		0x00100, 0xec9df4f2, 6 | BRF_GRA }, // 24 Tile Palette Blue
	{ "km-b.1m",		0x00100, 0x73638418, 6 | BRF_GRA }, // 25 Sprite Palette Red
	{ "km-b.1n",		0x00100, 0x7967dfdf, 6 | BRF_GRA }, // 26 Sprite Palette Green
	{ "km-b.1l",		0x00100, 0x4f44ef5c, 6 | BRF_GRA }, // 27 Sprite Palette Blue

	{ "km-b.5p",		0x00020, 0x33409e90, 7 | BRF_GRA }, // 28 Sprite Height

	{ "km-b.6f",		0x00100, 0x82c20d12, 8 | BRF_OPT }, // 29 Video Timing (not used)
};

STD_ROM_PICK(bkungfu)
STD_ROM_FN(bkungfu)

static struct BurnSampleInfo bkungfuSampleDesc[] = {
#if !defined ROM_VERIFY
	{ "TR606 - Hat",		SAMPLE_NOLOOP },
	{ "TR606 - Snare",		SAMPLE_NOLOOP },
	{ "TR606 - Kick",		SAMPLE_NOLOOP },
	{ "TR606 - Open Hat",	SAMPLE_NOLOOP },
	{ "TR606 - High Tom",	SAMPLE_NOLOOP },
	{ "TR606 - Low Tom",	SAMPLE_NOLOOP },
	{ "TR606 - Cymbal",		SAMPLE_NOLOOP },
#endif
	{ "", 0 }
};

STD_SAMPLE_PICK(bkungfu)
STD_SAMPLE_FN(bkungfu)

struct BurnDriver BurnDrvBkungfu = {
	"bkungfu", NULL, NULL, "tr606drumkit", "1987",
	"Beyond Kung-Fu\0", NULL, "Irem", "Irem M62",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 2, HARDWARE_IREM_M62, GBF_SCRFIGHT, 0,
	NULL, bkungfuRomInfo, bkungfuRomName, NULL, NULL, bkungfuSampleInfo, bkungfuSampleName, BkungfuInputInfo, BkungfuDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x200,
	256, 256, 4, 3
};
