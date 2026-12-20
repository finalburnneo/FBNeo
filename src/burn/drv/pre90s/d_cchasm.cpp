// FinalBurn Neo Cinematronics Cosmic Chasm driver module
// Based on MAME driver by Mathis Rosenhauer

#include "tiles_generic.h"
#include "m68000_intf.h"
#include "z80_intf.h"
#include "z80ctc.h"
#include "z80daisy.h"
#include "6840ptm.h"
#include "burn_gun.h"
#include "watchdog.h"
#include "vector.h"
#include "ay8910.h"
#include "dac.h"

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;
static UINT8 *Drv68KROM;
static UINT8 *DrvZ80ROM;
static UINT8 *Drv68KRAM;
static UINT8 *DrvZ80RAM0;
static UINT8 *DrvZ80RAM1;

static UINT32 *DrvPalette;
static UINT8 DrvRecalc;

static UINT16 *DrvColorMap;
static UINT16 *DrvColorSlot;
static INT32 *DrvColorCount;

static UINT8 soundlatch[4];
static INT32 sound_flags;
static INT32 coin_flag;
static INT32 dac_output[2];
static INT32 refresh_end_cycle;

static INT32 nExtraCycles[2];

static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[2];
static UINT8 DrvDips[2];
static UINT8 DrvInputs[2];
static UINT8 DrvReset;
static UINT8 coin_last;

static INT16 Analog[1];

#define MAIN_CLOCK		8000000
#define SOUND_CLOCK		3584229

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}
static struct BurnInputInfo CchasmInputList[] = {
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy2 + 4,	"p1 coin"		},
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 6,	"p1 start"		},
	{"P1 Left",			BIT_DIGITAL,	DrvJoy3 + 0,	"p1 left"		},
	{"P1 Right",		BIT_DIGITAL,	DrvJoy3 + 1,	"p1 right"		},
	{"P1 Button 1",		BIT_DIGITAL,	DrvJoy1 + 2,	"p1 fire 1"		},
	{"P1 Button 2",		BIT_DIGITAL,	DrvJoy1 + 3,	"p1 fire 2"		},
	{"P1 Button 3",		BIT_DIGITAL,	DrvJoy1 + 1,	"p1 fire 3"		},
	A("P1 Dial",		BIT_ANALOG_REL,	&Analog[0],		"p1 x-axis"		),

	{"P2 Coin",			BIT_DIGITAL,	DrvJoy2 + 5,	"p2 coin"		},
	{"P2 Start",		BIT_DIGITAL,	DrvJoy1 + 7,	"p2 start"		},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"			},
	{"Test",			BIT_DIGITAL,	DrvJoy2 + 0,	"service"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"			},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"			},
};
#undef A
STDINPUTINFO(Cchasm)

static struct BurnDIPInfo CchasmDIPList[]=
{
	DIP_OFFSET(0x0c)
	{0x00, 0xff, 0xff, 0xdf, NULL							},
	{0x01, 0xff, 0xff, 0x00, NULL							},

	{0   , 0xfe, 0   ,    2, "Lives"						},
	{0x00, 0x01, 0x01, 0x01, "3"							},
	{0x00, 0x01, 0x01, 0x00, "5"							},

	{0   , 0xfe, 0   ,    4, "Bonus Life"					},
	{0x00, 0x01, 0x06, 0x06, "40000"						},
	{0x00, 0x01, 0x06, 0x04, "60000"						},
	{0x00, 0x01, 0x06, 0x02, "80000"						},
	{0x00, 0x01, 0x06, 0x00, "100000"						},

	{0   , 0xfe, 0   ,    2, "Difficulty"					},
	{0x00, 0x01, 0x08, 0x00, "Easy"							},
	{0x00, 0x01, 0x08, 0x08, "Hard"							},

	{0   , 0xfe, 0   ,    2, "Bonus Frequency"				},
	{0x00, 0x01, 0x10, 0x00, "Once"							},
	{0x00, 0x01, 0x10, 0x10, "Every"						},

	{0   , 0xfe, 0   ,    2, "Demo Sounds"					},
	{0x00, 0x01, 0x20, 0x20, "Off"							},
	{0x00, 0x01, 0x20, 0x00, "On"							},

	{0   , 0xfe, 0   ,    2, "Coinage"						},
	{0x00, 0x01, 0x40, 0x00, "2 Coins 1 Credits"			},
	{0x00, 0x01, 0x40, 0x40, "1 Coin  1 Credits"			},

	{0   , 0xfe, 0   ,    2, "Service Mode"					},
	{0x00, 0x01, 0x80, 0x80, "Off"							},
	{0x00, 0x01, 0x80, 0x00, "On"							},

#ifndef __LIBRETRO__
	{0   , 0xfe, 0   ,    2, "Hires Mode"					},
	{0x01, 0x01, 0x01, 0x00, "No"							},
	{0x01, 0x01, 0x01, 0x01, "Yes"							},
#endif
};

STDDIPINFO(Cchasm)

static void sync_sound()
{
	INT32 cyc = (INT32)(((INT64)SekTotalCycles() * SOUND_CLOCK) / MAIN_CLOCK) - ZetTotalCycles();
	if (cyc > 0) {
		ZetRun(cyc);
	}
}

static void sync_ptm()
{
	INT32 cyc = (SekTotalCycles() / 10) - ptm6840TotalCycles();
	if (cyc > 0) {
		ptm6840Run(cyc);
	}
}

static INT32 color_slot(INT32 color)
{
	if (DrvColorMap[color] == 0) {
		if (*DrvColorCount >= 0x100) return 0xff; // out of slots, shouldn't happen (the game uses ~40)

		DrvColorSlot[*DrvColorCount] = color;
		DrvColorMap[color] = ++(*DrvColorCount);
	}

	return DrvColorMap[color] - 1;
}

static void refresh()
{
	// the refresh processor walks a display list in main ram
	UINT16 *ram = (UINT16*)Drv68KRAM;

	INT32 xcenter = (1024 / 2) << 16;
	INT32 ycenter = (768 / 2) << 16;

	INT32 pc = 0;
	INT32 done = 0;
	INT32 currentx = 0, currenty = 0;
	INT32 scalex = 0, scaley = 0;
	INT32 color = 0;
	INT32 total_length = 1;
	INT32 move = 0;

	vector_reset();

	while (!done)
	{
		if (pc < 0 || pc >= 0x2800) break; // list ran off the end of ram

		INT32 data = BURN_ENDIAN_SWAP_INT16(ram[pc]);
		INT32 opcode = data >> 12;
		data &= 0xfff;
		if ((opcode > 2) && (data & 0x800))
			data |= 0xfffff000;

		pc++;

		switch (opcode)
		{
			case 0: // halt
				done = 1;
			break;

			case 1: // jump
				pc = data - 0xb00;
			break;

			case 2: // color
				color = (data ^ 0xfff) & 0xfff;
			break;

			case 3: // scale y
				scaley = data << 5;
			break;

			case 4: // position y
				move = 1;
				currenty = ycenter + (data << 16);
			break;

			case 5: // scale x
				scalex = data << 5;
			break;

			case 6: // position x
				move = 1;
				currentx = xcenter - (data << 16);
			break;

			case 7: // draw
				if (move) {
					vector_add_point(currentx, currenty, 0, 0);
					move = 0;
				}

				currentx -= data * scalex;
				currenty += data * scaley;

				total_length += abs(data);

				if (color)
					vector_add_point(currentx, currenty, color_slot(color), 0xff);
				else
					move = 1;
			break;

			default:
				done = 1;
			break;
		}
	}

	// the refresh processor runs at 6MHz, it interrupts the 68k when the list is done
	refresh_end_cycle = SekTotalCycles() + (INT32)(((INT64)total_length * MAIN_CLOCK) / 6000000);
}

static void refresh_control_write(UINT8 data)
{
	switch (data)
	{
		case 0x37:
			refresh();
		break;

		case 0xf7:
			SekSetVIRQLine(2, CPU_IRQSTATUS_NONE);
		break;
	}
}

static void io_write(INT32 offset, UINT8 data)
{
	sync_sound();

	switch (offset & 0x0f)
	{
		case 0:
			soundlatch[0] = data;
		break;

		case 1:
			sound_flags |= 0x80;
			soundlatch[1] = data;
			z80ctc_trg_write(2, 1);
			ZetNmi();
		break;
	}
}

static UINT8 io_read(INT32 offset)
{
	sync_sound();

	switch (offset & 0x0f)
	{
		case 0x0:
			return soundlatch[2];

		case 0x1:
			sound_flags &= ~0x40;
			return soundlatch[3];

		case 0x2:
			return sound_flags | (DrvInputs[1] & 0x07) | 0x08;

		case 0x5:
			return DrvInputs[0];

		case 0x8:
			return BurnTrackballRead(0, 0);
	}

	return 0xff;
}

static void __fastcall cchasm_write_word(UINT32 address, UINT16 data)
{
	if ((address & 0xfffff0) == 0x040000) {
		sync_ptm();
		ptm6840_write((address & 0xf) >> 1, data & 0xff);
		return;
	}

	if ((address & 0xffff00) == 0xf80000) {
		io_write((address >> 1) & 0x0f, data >> 8);
		return;
	}

	switch (address)
	{
		case 0x050000:
			refresh_control_write(data >> 8);
		return;

		case 0x060000: // leds
		return;

		case 0x070000:
			BurnWatchdogWrite();
		return;
	}
}

static void __fastcall cchasm_write_byte(UINT32 address, UINT8 data)
{
	if ((address & 0xfffff0) == 0x040000) {
		if (address & 1) {
			sync_ptm();
			ptm6840_write((address & 0xf) >> 1, data);
		}
		return;
	}

	if ((address & 0xffff00) == 0xf80000) {
		if ((address & 1) == 0) {
			io_write((address >> 1) & 0x0f, data);
		}
		return;
	}

	switch (address)
	{
		case 0x050000:
			refresh_control_write(data);
		return;

		case 0x070000:
		case 0x070001:
			BurnWatchdogWrite();
		return;
	}
}

static UINT16 __fastcall cchasm_read_word(UINT32 address)
{
	if ((address & 0xfffff0) == 0x040000) {
		sync_ptm();
		return 0xff00 | ptm6840_read((address & 0xf) >> 1);
	}

	if ((address & 0xffff00) == 0xf80000) {
		return (io_read((address >> 1) & 0x0f) << 8) | 0xff;
	}

	switch (address)
	{
		case 0x060000:
			return DrvDips[0];
	}

	return 0xffff;
}

static UINT8 __fastcall cchasm_read_byte(UINT32 address)
{
	if ((address & 0xfffff0) == 0x040000) {
		if (address & 1) {
			sync_ptm();
			return ptm6840_read((address & 0xf) >> 1);
		}
		return 0xff;
	}

	if ((address & 0xffff00) == 0xf80000) {
		if ((address & 1) == 0) {
			return io_read((address >> 1) & 0x0f);
		}
		return 0xff;
	}

	switch (address)
	{
		case 0x060000:
			return 0x00;

		case 0x060001:
			return DrvDips[0];
	}

	return 0xff;
}

static void __fastcall cchasm_sound_write(UINT16 address, UINT8 data)
{
	if ((address & 0xf000) == 0x6000) {
		switch (address & 0x61)
		{
			case 0x00:
			case 0x01:
				AY8910Write(0, address & 1, data);
			return;

			case 0x20:
			case 0x21:
				AY8910Write(1, address & 1, data);
			return;

			case 0x40:
				soundlatch[2] = data;
			return;

			case 0x41:
				sound_flags |= 0x40;
				soundlatch[3] = data;
				SekSetVIRQLine(1, CPU_IRQSTATUS_AUTO);
			return;

			case 0x61:
				if (coin_flag) {
					coin_flag = 0;
					z80ctc_trg_write(0, coin_flag);
				}
			return;
		}
	}
}

static UINT8 __fastcall cchasm_sound_read(UINT16 address)
{
	if ((address & 0xf000) == 0x6000) {
		switch (address & 0x61)
		{
			case 0x00:
				return sound_flags | (coin_flag << 3) | ((DrvInputs[1] >> 4) & 0x07);

			case 0x01:
				return AY8910Read(0);

			case 0x21:
				return AY8910Read(1);

			case 0x40:
				return soundlatch[0];

			case 0x41:
				sound_flags &= ~0x80;
				z80ctc_trg_write(2, 0);
				return soundlatch[1];
		}
	}

	return 0xff;
}

static void __fastcall cchasm_sound_write_port(UINT16 port, UINT8 data)
{
	if ((port & 0xfc) == 0x00) {
		z80ctc_write(port & 3, data);
	}
}

static UINT8 __fastcall cchasm_sound_read_port(UINT16 port)
{
	if ((port & 0xfc) == 0x00) {
		return z80ctc_read(port & 3);
	}

	return 0xff;
}

static void ctc_interrupt(INT32 state)
{
	ZetSetIRQLine(0, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static void ctc_timer_1(INT32, UINT8 state)
{
	if (state) {
		dac_output[0] ^= 1;
		DACWrite(0, dac_output[0] ? 0xff : 0x00);
	}
}

static void ctc_timer_2(INT32, UINT8 state)
{
	if (state) {
		dac_output[1] ^= 1;
		DACWrite(1, dac_output[1] ? 0xff : 0x00);
	}
}

static void ptm_irq(INT32 state)
{
	SekSetVIRQLine(4, state ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static INT32 res_check()
{
#ifdef __LIBRETRO__
	return 0;
#endif
	INT32 Width, Height;
	BurnDrvGetVisibleSize(&Width, &Height);

	INT32 target = (DrvDips[1] & 1) ? 1024 : 640;

	if (Height != target) {
		vector_rescale(target, (target * 480 / 640));
		return 1;
	}

	return 0;
}

static INT32 DrvDoReset(INT32 clear_mem)
{
	if (clear_mem) {
		memset (AllRam, 0, RamEnd - AllRam);
	}

	SekOpen(0);
	SekReset();
	SekSetVIRQLine(1, CPU_IRQSTATUS_NONE);
	SekSetVIRQLine(2, CPU_IRQSTATUS_NONE);
	ptm6840_reset(); // drops irq 4 through ptm_irq(), so the 68k must be open
	SekClose();

	ZetOpen(0);
	ZetReset();
	z80ctc_reset();
	ZetClose();

	AY8910Reset(0);
	AY8910Reset(1);
	DACReset();

	BurnWatchdogReset();

	vector_reset();

	memset (soundlatch, 0, sizeof(soundlatch));
	sound_flags = 0;
	coin_flag = 0;
	coin_last = 0;
	dac_output[0] = dac_output[1] = 0;
	refresh_end_cycle = -1;

	nExtraCycles[0] = nExtraCycles[1] = 0;

	res_check();

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	Drv68KROM		= Next; Next += 0x010000;
	DrvZ80ROM		= Next; Next += 0x001000;

	DrvPalette		= (UINT32*)Next; Next += 0x100 * 256 * sizeof(UINT32);

	AllRam			= Next;

	Drv68KRAM		= Next; Next += 0x005000;
	DrvZ80RAM0		= Next; Next += 0x000400;
	DrvZ80RAM1		= Next; Next += 0x000400;

	DrvColorMap		= (UINT16*)Next; Next += 0x1000 * sizeof(UINT16);
	DrvColorSlot	= (UINT16*)Next; Next += 0x0100 * sizeof(UINT16);
	DrvColorCount	= (INT32*)Next; Next += 0x0001 * sizeof(INT32);

	RamEnd			= Next;

	MemEnd			= Next;

	return 0;
}

static void DrvPaletteUpdate()
{
	// 4 bits per gun, 256 intensity levels each (32bit palette, see vector.cpp)
	for (INT32 i = 0; i < *DrvColorCount; i++)
	{
		INT32 c = DrvColorSlot[i];
		INT32 r = ((c >> 8) & 0x0f) * 0x11;
		INT32 g = ((c >> 4) & 0x0f) * 0x11;
		INT32 b = ((c >> 0) & 0x0f) * 0x11;

		for (INT32 j = 0; j < 256; j++)
		{
			DrvPalette[i * 256 + j] = ((r * j / 255) << 16) | ((g * j / 255) << 8) | (b * j / 255);
		}
	}
}

static INT32 DrvInit()
{
	BurnSetRefreshRate(40.00);

	BurnAllocMemIndex();

	{
		for (INT32 i = 0; i < 16; i++) {
			if (BurnLoadRom(Drv68KROM + (i / 2) * 0x2000 + ((i & 1) ^ 1), i, 2)) return 1;
		}

		if (BurnLoadRom(DrvZ80ROM + 0x0000, 16, 1)) return 1;
	}

	SekInit(0, 0x68000);
	SekOpen(0);
	SekMapMemory(Drv68KROM,		0x000000, 0x00ffff, MAP_ROM);
	SekMapMemory(Drv68KRAM,		0xffb000, 0xffffff, MAP_RAM);
	SekSetWriteWordHandler(0,	cchasm_write_word);
	SekSetWriteByteHandler(0,	cchasm_write_byte);
	SekSetReadWordHandler(0,	cchasm_read_word);
	SekSetReadByteHandler(0,	cchasm_read_byte);
	SekClose();

	ZetInit(0);
	ZetOpen(0);
	ZetDaisyInit(Z80_CTC, 0);
	ZetMapMemory(DrvZ80ROM,		0x0000, 0x0fff, MAP_ROM);
	ZetMapMemory(DrvZ80RAM0,	0x4000, 0x43ff, MAP_RAM);
	ZetMapMemory(DrvZ80RAM1,	0x5000, 0x53ff, MAP_RAM);
	ZetSetWriteHandler(cchasm_sound_write);
	ZetSetReadHandler(cchasm_sound_read);
	ZetSetOutHandler(cchasm_sound_write_port);
	ZetSetInHandler(cchasm_sound_read_port);
	z80ctc_init(SOUND_CLOCK, SOUND_CLOCK, 0, ctc_interrupt, NULL, ctc_timer_1, ctc_timer_2);
	ZetClose();

	ptm6840_init(MAIN_CLOCK / 10);
	ptm6840_set_external_clocks(0, MAIN_CLOCK / 10, 0);
	ptm6840_set_irqcb(ptm_irq);

	BurnWatchdogInit(DrvDoReset, 180);

	AY8910Init(0, 1818182, 0);
	AY8910Init(1, 1818182, 1);
	AY8910SetAllRoutes(0, 0.15, BURN_SND_ROUTE_BOTH);
	AY8910SetAllRoutes(1, 0.15, BURN_SND_ROUTE_BOTH);

	DACInit(0, 0, 1, ZetTotalCycles, SOUND_CLOCK);
	DACInit(1, 0, 1, ZetTotalCycles, SOUND_CLOCK);
	DACSetRoute(0, 0.375, BURN_SND_ROUTE_BOTH);
	DACSetRoute(1, 0.375, BURN_SND_ROUTE_BOTH);
	DACDCBlock(1);

	BurnTrackballInit(1);

	GenericTilesInit();

	vector_init();
	vector_set_scale(1024, 768);

	DrvDoReset(1);

	return 0;
}

static INT32 DrvExit()
{
	vector_exit();

	GenericTilesExit();

	SekExit();
	ZetExit();
	z80ctc_exit();

	ptm6840_exit();

	AY8910Exit(0);
	AY8910Exit(1);
	DACExit();

	BurnTrackballExit();

	BurnFreeMemIndex();

	return 0;
}

static INT32 DrvDraw()
{
	DrvPaletteUpdate();

	if (res_check()) return 0; // resolution was changed

	draw_vector(DrvPalette);

	return 0;
}

static INT32 DrvFrame()
{
	BurnWatchdogUpdate();

	if (DrvReset) {
		DrvDoReset(1);
	}

	SekNewFrame();
	ZetNewFrame();
	ptm6840NewFrame();

	{
		DrvInputs[0] = 0xff;
		DrvInputs[1] = 0xff;

		for (INT32 i = 0; i < 8; i++) {
			DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
			DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
		}

		BurnTrackballConfig(0, AXIS_NORMAL, AXIS_NORMAL);
		BurnTrackballFrame(0, Analog[0], 0, 1, 7);
		BurnTrackballUDLR(0, 0, 0, DrvJoy3[0], DrvJoy3[1], 4);
		BurnTrackballUpdate(0);
	}

	INT32 nInterleave = 400;
	INT32 nCyclesTotal[2] = { MAIN_CLOCK / 40, SOUND_CLOCK / 40 };
	INT32 nCyclesDone[2] = { 0, 0 };

	SekOpen(0);
	ZetOpen(0);

	SekIdle(nExtraCycles[0]);
	ZetIdle(nExtraCycles[1]);
	ptm6840Idle(nExtraCycles[0] / 10);

	{
		// the coin inputs latch a flag that also triggers ctc channel 0
		UINT8 coins = (~DrvInputs[1] >> 4) & 0x07;
		if ((coins & ~coin_last) && !coin_flag) {
			sync_sound();
			coin_flag = 1;
			z80ctc_trg_write(0, coin_flag);
		}
		coin_last = coins;
	}

	for (INT32 i = 0; i < nInterleave; i++)
	{
		CPU_RUN_SYNCINT(0, Sek);

		sync_ptm();

		if (refresh_end_cycle >= 0 && SekTotalCycles() >= refresh_end_cycle) {
			refresh_end_cycle = -1;
			SekSetVIRQLine(2, CPU_IRQSTATUS_ACK);
		}

		CPU_RUN_SYNCINT(1, Zet);
	}

	nExtraCycles[0] = SekTotalCycles() - nCyclesTotal[0];
	nExtraCycles[1] = ZetTotalCycles() - nCyclesTotal[1];

	if (refresh_end_cycle >= 0) {
		refresh_end_cycle -= nCyclesTotal[0];
		if (refresh_end_cycle < 0) refresh_end_cycle = 0;
	}

	if (pBurnSoundOut) {
		AY8910Render(pBurnSoundOut, nBurnSoundLen);
		DACUpdate(pBurnSoundOut, nBurnSoundLen);
	}

	ZetClose();
	SekClose();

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

		SekScan(nAction);
		ZetScan(nAction);
		z80ctc_scan(nAction);

		ptm6840_scan(nAction);

		AY8910Scan(nAction, pnMin);
		DACScan(nAction, pnMin);

		BurnWatchdogScan(nAction);
		BurnTrackballScan();

		SCAN_VAR(soundlatch);
		SCAN_VAR(sound_flags);
		SCAN_VAR(coin_flag);
		SCAN_VAR(coin_last);
		SCAN_VAR(dac_output);
		SCAN_VAR(refresh_end_cycle);

		SCAN_VAR(nExtraCycles);
	}

	vector_scan(nAction);

	return 0;
}


// Cosmic Chasm (set 1)

static struct BurnRomInfo cchasmRomDesc[] = {
	{ "chasm.u4",		0x1000, 0x19244f25, 1 | BRF_PRG | BRF_ESS }, //  0 68K Code
	{ "chasm.u12",		0x1000, 0x5d702c7d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "chasm.u8",		0x1000, 0x56a7ce8a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "chasm.u16",		0x1000, 0x2e192db0, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "chasm.u3",		0x1000, 0x9c71c600, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "chasm.u11",		0x1000, 0xa4eb59a5, 1 | BRF_PRG | BRF_ESS }, //  5
	{ "chasm.u7",		0x1000, 0x8308dd6e, 1 | BRF_PRG | BRF_ESS }, //  6
	{ "chasm.u15",		0x1000, 0x9d3abf97, 1 | BRF_PRG | BRF_ESS }, //  7
	{ "u2",				0x1000, 0x4e076ae7, 1 | BRF_PRG | BRF_ESS }, //  8
	{ "u10",			0x1000, 0xcc9e19ca, 1 | BRF_PRG | BRF_ESS }, //  9
	{ "chasm.u6",		0x1000, 0xa96525d2, 1 | BRF_PRG | BRF_ESS }, // 10
	{ "chasm.u14",		0x1000, 0x8e426628, 1 | BRF_PRG | BRF_ESS }, // 11
	{ "u1",				0x1000, 0x88b71027, 1 | BRF_PRG | BRF_ESS }, // 12
	{ "chasm.u9",		0x1000, 0xd90c9773, 1 | BRF_PRG | BRF_ESS }, // 13
	{ "chasm.u5",		0x1000, 0xe4a58b7d, 1 | BRF_PRG | BRF_ESS }, // 14
	{ "chasm.u13",		0x1000, 0x877e849c, 1 | BRF_PRG | BRF_ESS }, // 15

	{ "2732.bin",		0x1000, 0x715adc4a, 2 | BRF_PRG | BRF_ESS }, // 16 Z80 Code

	{ "pal12l6.u76",	0x0034, 0xa30e02b7, 3 | BRF_OPT },           // 17 PLDs
	{ "pal12l6.u77",	0x0034, 0x458b9cdb, 3 | BRF_OPT },           // 18
};

STD_ROM_PICK(cchasm)
STD_ROM_FN(cchasm)

struct BurnDriver BurnDrvCchasm = {
	"cchasm", NULL, NULL, NULL, "1983",
	"Cosmic Chasm (set 1)\0", NULL, "Cinematronics / GCE", "Vector",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_ORIENTATION_VERTICAL | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SHOOT | GBF_VECTOR, 0,
	NULL, cchasmRomInfo, cchasmRomName, NULL, NULL, NULL, NULL, CchasmInputInfo, CchasmDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x100 * 256,
	480, 640, 3, 4
};


// Cosmic Chasm (set 2)

static struct BurnRomInfo cchasm1RomDesc[] = {
	{ "chasm.u4",		0x1000, 0x19244f25, 1 | BRF_PRG | BRF_ESS }, //  0 68K Code
	{ "chasm.u12",		0x1000, 0x5d702c7d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "chasm.u8",		0x1000, 0x56a7ce8a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "chasm.u16",		0x1000, 0x2e192db0, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "chasm.u3",		0x1000, 0x9c71c600, 1 | BRF_PRG | BRF_ESS }, //  4
	{ "chasm.u11",		0x1000, 0xa4eb59a5, 1 | BRF_PRG | BRF_ESS }, //  5
	{ "chasm.u7",		0x1000, 0x8308dd6e, 1 | BRF_PRG | BRF_ESS }, //  6
	{ "chasm.u15",		0x1000, 0x9d3abf97, 1 | BRF_PRG | BRF_ESS }, //  7
	{ "chasm.u2",		0x1000, 0x008b26ef, 1 | BRF_PRG | BRF_ESS }, //  8
	{ "chasm.u10",		0x1000, 0xc2c532a3, 1 | BRF_PRG | BRF_ESS }, //  9
	{ "chasm.u6",		0x1000, 0xa96525d2, 1 | BRF_PRG | BRF_ESS }, // 10
	{ "chasm.u14",		0x1000, 0x8e426628, 1 | BRF_PRG | BRF_ESS }, // 11
	{ "chasm.u1",		0x1000, 0xe02293f8, 1 | BRF_PRG | BRF_ESS }, // 12
	{ "chasm.u9",		0x1000, 0xd90c9773, 1 | BRF_PRG | BRF_ESS }, // 13
	{ "chasm.u5",		0x1000, 0xe4a58b7d, 1 | BRF_PRG | BRF_ESS }, // 14
	{ "chasm.u13",		0x1000, 0x877e849c, 1 | BRF_PRG | BRF_ESS }, // 15

	{ "2732.bin",		0x1000, 0x715adc4a, 2 | BRF_PRG | BRF_ESS }, // 16 Z80 Code
};

STD_ROM_PICK(cchasm1)
STD_ROM_FN(cchasm1)

struct BurnDriver BurnDrvCchasm1 = {
	"cchasm1", "cchasm", NULL, NULL, "1983",
	"Cosmic Chasm (set 2)\0", NULL, "Cinematronics / GCE", "Vector",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_ORIENTATION_VERTICAL | BDF_HISCORE_SUPPORTED, 2, HARDWARE_MISC_PRE90S, GBF_SHOOT | GBF_VECTOR, 0,
	NULL, cchasm1RomInfo, cchasm1RomName, NULL, NULL, NULL, NULL, CchasmInputInfo, CchasmDIPInfo,
	DrvInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x100 * 256,
	480, 640, 3, 4
};
