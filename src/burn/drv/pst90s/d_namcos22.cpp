// FinalBurn Neo Namco System 22 / Super System 22 driver module
// Based on MAME driver by Phil Stroffolino, hap, R. Belmont

#include "tiles_generic.h"
#include "m68000_intf.h"
#include "m377_intf.h"
#include "tms32025.h"
#include "c352.h"
#include "burn_gun.h"
#include <math.h>
#include <algorithm>

// thready.h pulls in windows.h on win32, keep it after the C++ headers (its SAL macros __in /
// __out break libstdc++) and drop its min / max macros
#define THREADY_NO_GLOBAL
#include "thready.h"
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

// game types
enum {
	NAMCOS22_AIR_COMBAT22 = 0,
	NAMCOS22_ALPINE_RACER,
	NAMCOS22_CYBER_COMMANDO,
	NAMCOS22_CYBER_CYCLES,
	NAMCOS22_PROP_CYCLE,
	NAMCOS22_RAVE_RACER,
	NAMCOS22_RIDGE_RACER,
	NAMCOS22_RIDGE_RACER2,
	NAMCOS22_TIME_CRISIS,
	NAMCOS22_VICTORY_LAP,
	NAMCOS22_ACE_DRIVER,
	NAMCOS22_ALPINE_RACER_2,
	NAMCOS22_ALPINE_SURFER,
	NAMCOS22_TOKYO_WARS,
	NAMCOS22_AQUA_JET,
	NAMCOS22_DIRT_DASH,
	NAMCOS22_ARMADILLO_RACING
};

// rom load table
enum { REG_MAIN = 1, REG_MCU, REG_SPRITE, REG_TEXTILE, REG_TEXMAP, REG_POINT, REG_C352, REG_GAMMA, REG_EEPROM };
enum { LD_NORMAL = 0, LD_WORDSWAP, LD_32BYTE, LD_32WORDSWAP };

struct S22RomLoad {
	INT32 idx;
	INT32 region;
	UINT32 offset;
	UINT32 length;
	INT32 method;
};

struct S22GameConfig {
	const S22RomLoad *load;
	INT32 num_loads;
	UINT32 maincpu_size;
	UINT32 pointrom_size;
	INT32 is_ss22;
	INT32 gametype;
};

static const S22GameConfig *game_config = NULL;

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;

static UINT8 *Drv68KROM;
static UINT8 *DrvMCUROM;
static UINT8 *DrvMCUBios;
static UINT16 *DrvDSPROM;
static UINT8 *DrvSprROM;
static UINT8 *DrvTexROM;
static UINT16 *DrvTexMap;
static UINT8 *DrvTexAttr;
static INT32 *DrvPointROM;
static UINT8 *DrvSndROM;
static UINT8 *DrvGammaPROM;
static UINT8 *DrvEEPROM;

static UINT8 *Drv68KRAM;
static UINT8 *DrvSCIRAM;
static UINT8 *DrvShareRAM;
static UINT32 *DrvPolyRAM;
static UINT8 *DrvCZRAM;
static UINT8 *DrvMixerRAM;
static UINT8 *DrvPalRAM;
static UINT8 *DrvCGRAM;
static UINT16 *DrvSprRAM;
static UINT16 *DrvAttrRAM;
static UINT16 *DrvVICSRAM;
static UINT32 *DrvVICSCtrl;
static UINT16 *DrvMasterExtRAM;
static UINT16 *DrvMasterRAM;
static UINT16 *DrvSlaveExtRAM;
static UINT32 *DrvPointRAM;
static UINT16 *DrvSpotRAM;
static UINT16 *DrvBankedCZRAM[4];
static UINT8 *DrvRecalcCZRAM[4];

static UINT32 *DrvPalette;
static UINT32 *DrvFrameBuf;
static UINT8 *DrvPriMap;
static UINT16 *DrvMixBitmap;
static UINT8 *DrvTextMap;

// hi-res rendering: the polygons and sprites are drawn at render_w x render_h, the text layer
// stays at 640x480 and is scaled when mixed (fake dips, read at start)
static INT32 hires_mode = 0;		// 0 = native
static INT32 hires_sharp = 0;
static double hires_scale = 1.0;
static INT32 render_w = 640;
static INT32 render_h = 480;
static INT32 *HiresMapX, *HiresMapY;	// first (or nearest) native pixel of each output one
static UINT16 *HiresWX, *HiresWY;		// and how much of it the output pixel covers (/256)
static UINT8 DrvRecalc;

// unpacked texture lookup
static UINT8 *texture_ayx_to_pixel;

static INT32 is_ss22 = 0;
static INT32 gametype = 0;
static UINT32 pointrom_entries = 0;

// system controller / irqs
static UINT8 syscontrol[0x20];
static INT32 irq_state;
static INT32 irq_enabled;
static INT32 irq_level_state[8];

// dsp
static INT32 dsp_irq_enabled;
static UINT16 dsp_master_bioz;
static INT32 master_reset;
static INT32 slave_reset;
static UINT32 point_address;
static UINT32 point_data;
static UINT16 serial_slave_to_master_next;
static UINT16 serial_slave_to_master_current;
static INT32 render_buf_size;
static UINT16 render_buf_data[0x1c];
static INT32 dsp_upload_state;
static INT32 upload_dest_idx;
static UINT16 dspram_bank;
static UINT16 dspram16_latch;
static INT32 slave_simulation_active;
static INT32 pdp_render_done;
static INT32 render_refresh;
static UINT32 pdp_frame;
static UINT16 pdp_base;
static INT32 pdp_waiting;		// waiting on a "goto self" until it's changed
static UINT16 pdp_wait_at;
static UINT32 pdp_table;		// command 0xfff8: point address of the table for 0xfff9
static INT32 serial_timer;

// misc
static UINT16 keycus_rng;
static INT32 mcu_running;
static UINT32 frame_number;
static INT32 current_scanline;
static INT32 old_coin_state;
static UINT32 credits1, credits2;

// video
static UINT16 tilemapattr[8];
static UINT16 rowscroll[480];
static INT32 lastrow;
static UINT32 rs_frame;
static INT32 posirq_line;
static UINT16 czattr[8];
static INT32 cz_was_written[4];
static INT32 spotram_enable;
static UINT16 spotram_address;
static INT32 chipselect;
static INT32 draw_this_frame;

static INT32 mixer_flags;
static INT32 screen_fade_factor;
static INT32 screen_fade_r, screen_fade_g, screen_fade_b;
static INT32 poly_fade_enabled;
static INT32 poly_fade_r, poly_fade_g, poly_fade_b;
static INT32 poly_alpha_color;
static INT32 poly_alpha_pen;
static INT32 poly_alpha_factor;
static UINT32 fog_colormask;
static INT32 fog_r, fog_g, fog_b;
static INT32 fog_r_per_cztype[4], fog_g_per_cztype[4], fog_b_per_cztype[4];
static INT32 spot_factor;
static INT32 spot_light = -1;	// spot light without spotram (alpines highscore entry), worked out every frame
static INT32 text_palbase;
static INT32 bg_palbase;

// 3d state (slave dsp simulation)
static INT32 cz_adjust;
static INT32 objectflags;
static INT32 absolute_priority;
static INT32 objectshift;
static float viewmatrix[4][4];
static UINT8 reflection;
static INT32 cullflip;
static UINT8 LitSurfaceInfo[0x80];
static UINT32 LitSurfaceCount;
static UINT32 LitSurfaceIndex;
static INT32 LitSurfaceWidth;
static INT32 LitSurfaceIntensity;
static INT32 LitSurfaceGouraud;
static INT32 LitSurfaceTriangles;

static INT32 camera_vx, camera_vy, camera_vu, camera_vd, camera_vl, camera_vr;
static float camera_zoom;
static float camera_lx, camera_ly, camera_lz;
static INT32 camera_ambient, camera_power;

// mcu (super)
static UINT8 mcu_iocontrol;
static UINT8 mcu_outdata;
static UINT8 mb87078_data;
static UINT8 mb87078_control;
static UINT16 mb87078_latch[4];
static double mb87078_gain[4];

// alpine racer
static INT32 motor_status;
static INT32 motor_timer;
static INT32 motor_timer_param;

// alpine surfer
static INT32 alpines_bank;

// prop cycle / armadillo racing timer pulses
static double pulse_period[2];
static double pulse_remaining[2];
static INT32 pulse_param[2];
static INT32 pulse_timer_update;
static INT32 trackball_residual[2];

static INT32 nExtraCycles[4];

// inputs
static UINT8 DrvJoy1[16];
static UINT8 DrvDips[4];
static UINT16 DrvInputs[1];
static UINT8 DrvReset;
static INT16 DrvAnalogPort0 = 0;
static INT16 DrvAnalogPort1 = 0;
static INT16 DrvAnalogPort2 = 0;
static INT16 DrvAnalogPort3 = 0;
static UINT16 DrvAdc[4];
static ButtonToggle service;

static INT32 has_gun = 0;
static INT32 has_wheel_feedback = 0;
static INT32 has_output_feedback = 0;
static UINT8 output_feedback_last = 0;
static INT32 wheel_speed_last = 0;

#define PIXEL_CLOCK		25600000
#define HTOTAL			814
#define VTOTAL			525
#define VBSTART			480

static inline INT32 signed12(INT32 val) { return (INT32)((UINT32)val << 20) >> 20; }
static inline INT32 signed18(INT32 val) { return (INT32)((UINT32)val << 14) >> 14; }
static inline INT32 signed24(INT32 val) { return (INT32)((UINT32)val << 8) >> 8; }

// 68k-side memory is kept in the native Sek layout (16-bit words, byte address ^ 1)
static inline UINT8 be_byte(const UINT8 *p, INT32 n) { return p[n ^ 1]; }
static inline UINT16 be_word(const UINT8 *p, INT32 n) { return ((const UINT16*)p)[n]; }
static inline UINT32 be_dword(const UINT8 *p, INT32 n) { const UINT16 *w = (const UINT16*)p; return (w[n * 2] << 16) | w[n * 2 + 1]; }

static inline UINT8 nthbyte32(UINT32 v, INT32 n) { return (v >> ((3 - n) * 8)) & 0xff; }


// system controller

static void update_main_irq()
{
	INT32 level = 0;
	for (INT32 i = 7; i > 0; i--) {
		if (irq_level_state[i]) {
			level = i;
			break;
		}
	}

	if (level)
		SekSetIRQLine(level, CPU_IRQSTATUS_ACK);
	else
		SekSetIRQLine(0, CPU_IRQSTATUS_NONE);
}

static void main_set_irq_level(INT32 level, INT32 state)
{
	level &= 7;
	if (level == 0) return;
	irq_level_state[level] = state;
	update_main_irq();
}

static void syscon_irqack(INT32 offset)
{
	const INT32 line = 1 << offset;
	const INT32 level = syscontrol[offset] & 7;

	irq_state &= ~line;
	main_set_irq_level(level, 0);
}

static void syscon_irqlevel(INT32 offset, UINT8 data)
{
	const INT32 line = 1 << offset;
	const INT32 oldlevel = syscontrol[offset] & 7;
	const INT32 newlevel = data & 7;

	irq_enabled &= ~line;
	if (is_ss22)
		irq_enabled |= (newlevel != 0) ? line : 0;
	else
		irq_enabled |= (data & 0x10) ? line : 0;

	if (irq_state & line)
	{
		if (!(irq_enabled & line))
		{
			syscon_irqack(offset);
		}
		else if (oldlevel != newlevel)
		{
			main_set_irq_level(oldlevel, 0);
			main_set_irq_level(newlevel, 1);
		}
	}
}

static void master_enable(INT32 enable)
{
	master_reset = enable ? 0 : 1;
	tms32025SetRESETLineCpu(0, master_reset);
}

static void slave_enable(INT32 enable)
{
	slave_reset = enable ? 0 : 1;
	tms32025SetRESETLineCpu(1, slave_reset);
	slave_simulation_active = enable;
}

static void syscon_dspcontrol(INT32 offset, UINT8 data)
{
	if (data == syscontrol[offset])
		return;

	if (data == 0)
	{
		master_enable(0);
		slave_enable(0);
		dsp_irq_enabled = 0;
	}
	else if (data == 1)
	{
		master_enable(1);
		slave_enable(1);
		dsp_irq_enabled = 1;
	}
	else if (data == 0xff)
	{
		master_enable(1);
		dsp_irq_enabled = 0;
	}
}

static void syscon_mcucontrol(UINT8 data)
{
	if (data) {
		if (mcu_running == 0) {
			INT32 active = M377GetActive();
			if (active == -1) M377Open(0);
			M377Reset();
			if (active == -1) M377Close();
		}
		mcu_running = 1;
	} else {
		mcu_running = 0;
	}
}

static void ss22_syscon_w(INT32 offset, UINT8 data)
{
	offset &= 0x1f;

	switch (offset)
	{
		case 0x00:
		case 0x01:
		case 0x02:
		case 0x03:
			syscon_irqlevel(offset, data);
			break;

		case 0x04:
		case 0x05:
		case 0x06:
		case 0x07:
			syscon_irqack(offset - 4);
			break;

		case 0x16:
			syscon_mcucontrol(data);
			break;

		case 0x1c:
			syscon_dspcontrol(offset, data);
			break;
	}

	syscontrol[offset] = data;
}

static void s22_syscon_w(INT32 offset, UINT8 data)
{
	offset &= 0x1f;

	switch (offset)
	{
		case 0x00:
		case 0x01:
		case 0x02:
		case 0x03:
		case 0x04:
			syscon_irqlevel(offset, data);
			break;

		case 0x05:
		case 0x06:
		case 0x07:
		case 0x08:
		case 0x09:
			syscon_irqack(offset - 5);
			break;

		case 0x18:
			syscon_mcucontrol(data);
			break;

		case 0x1a:
			syscon_dspcontrol(offset, data);
			break;
	}

	syscontrol[offset] = data;
}

static void syscon_w(INT32 offset, UINT8 data)
{
	if (is_ss22) ss22_syscon_w(offset, data); else s22_syscon_w(offset, data);
}

static void raise_irq_line(INT32 line_bit)
{
	const INT32 line = 1 << line_bit;
	if (irq_enabled & line)
	{
		irq_state |= line;
		main_set_irq_level(syscontrol[line_bit] & 7, 1);
	}
}


// keycus

static UINT16 keycus_r(INT32 offset)
{
	switch (gametype)
	{
		case NAMCOS22_RIDGE_RACER2:		if (offset == 0) return 0x0172; break;
		case NAMCOS22_ACE_DRIVER:		if (offset == 3) return 0x0173; break;
		case NAMCOS22_CYBER_COMMANDO:	if (offset == 1) return 0x0185; break;
		case NAMCOS22_ALPINE_RACER:		if (offset == 1) return 0x0187; break;
		case NAMCOS22_CYBER_CYCLES:		if (offset == 0xf) return 0x0387; break;
		case NAMCOS22_VICTORY_LAP:		if (offset == 2) return 0x0188; break;
		case NAMCOS22_DIRT_DASH:		if (offset == 0) return 0x01a2; break;
		case NAMCOS22_ALPINE_SURFER:	if (offset == 1) return 0x01a9; break;
		case NAMCOS22_TOKYO_WARS:		if (offset == 4) return 0x01a8; break;
		case NAMCOS22_AIR_COMBAT22:		return 0;
		default: break;
	}

	// pick a random number, but don't pick the same twice in a row
	const UINT16 old_rng = keycus_rng;
	do
	{
		keycus_rng = BurnRandom() & 0xffff;
	} while (keycus_rng == old_rng);

	return keycus_rng;
}


// point ram / pdp

static void point_write(UINT32 offs, UINT32 data)
{
	offs &= 0x00ffffff;
	if (is_ss22)
	{
		if (offs >= 0xf80000 && offs < 0xfa0000)
			DrvPointRAM[offs - 0xf80000] = data & 0x00ffffff;
	}
	else
	{
		if (offs >= 0xf00000 && offs < 0xf20000)
			DrvPointRAM[offs - 0xf00000] = data & 0x00ffffff;
	}
}

static INT32 pointram_read(UINT32 offs)
{
	INT32 result = -1;
	if (is_ss22)
	{
		if (offs >= 0xf80000 && offs < 0xfa0000)
			result = DrvPointRAM[offs - 0xf80000];
	}
	else
	{
		if (offs >= 0xf00000 && offs < 0xf20000)
			result = DrvPointRAM[offs - 0xf00000];
	}

	return signed24(result);
}

static inline INT32 point_read(UINT32 offs)
{
	offs &= 0x00ffffff;
	return (offs < pointrom_entries) ? DrvPointROM[offs] : pointram_read(offs);
}

static inline UINT32 pdp_polygonram_read(UINT32 offs) { return DrvPolyRAM[offs & 0x7fff]; }
static inline void pdp_polygonram_write(UINT32 offs, UINT32 data) { DrvPolyRAM[offs & 0x7fff] = data; }

/*
    Command 0xfff9 (alpinr2b titlescreen: the logo morphing between two meshes, the master DSP
    blends them): 0xfff9, fields (bits 0-3), count, then that many vertices. For each field, a
    vertex has: bit 0, 1 word (brightness); bit 1, 2 words (u, v); bit 2, 3 words (x, y, z);
    bit 3, 3 words. The table from command 0xfff8 has for each vertex the number of places it's
    used, then for each field that many pointram addresses.
*/
static void pdp_scatter(UINT16 &offs)
{
	static const INT32 field_words[4] = { 1, 2, 3, 3 };
	const UINT32 fields = pdp_polygonram_read(offs++) & 0xf;
	UINT32 count = pdp_polygonram_read(offs++) & 0xffff;

	while (count--)
	{
		const UINT32 uses = point_read(pdp_table++) & 0xffff;

		for (INT32 f = 0; f < 4; f++)
		{
			if (~fields & (1 << f))
				continue;

			for (UINT32 i = 0; i < uses; i++)
			{
				const UINT32 dst = point_read(pdp_table++);

				for (INT32 w = 0; w < field_words[f]; w++)
				{
					const UINT32 value = pdp_polygonram_read(offs + w) & 0xffff;
					const UINT32 old = point_read(dst + w) & 0xffffff;

					if (f == 0) // brightness: bits 16-23
						point_write(dst, (old & 0x00ffff) | (value & 0xff) << 16);
					else if (f == 1) // u, v: bits 0-15
						point_write(dst + w, (old & 0xff0000) | value);
					else
						point_write(dst + w, (INT16)value);
				}
			}

			offs += field_words[f];
		}
	}
}

/*
    The master DSP adds to the display list while the PDP is going through it: it ends what it
    has written with a "goto self", where the PDP waits until the DSP changes that goto to go on
    (pdp_polygonram_written). The render commands are skipped here, they're handled in
    simulate_slavedsp.
*/
static void pdp_handle_commands(UINT16 offs)
{
	pdp_waiting = 0;

	for (INT32 guard = 0; guard < 0x8000; guard++)
	{
		offs &= 0x7fff;
		const UINT16 start = offs;
		const UINT16 cmd = pdp_polygonram_read(offs++);
		UINT32 srcAddr;
		UINT32 dstAddr;
		UINT16 numWords;
		UINT32 data;

		switch (cmd)
		{
			case 0xfff0:
				break;

			case 0xfff5:
				dstAddr = pdp_polygonram_read(offs++);
				data    = pdp_polygonram_read(offs++);
				point_write(dstAddr, data);
				break;

			case 0xfff6:
				srcAddr = pdp_polygonram_read(offs++);
				dstAddr = pdp_polygonram_read(offs++);
				data    = point_read(srcAddr);
				pdp_polygonram_write(dstAddr, data);
				break;

			case 0xfff7:
				srcAddr  = pdp_polygonram_read(offs++);
				dstAddr  = pdp_polygonram_read(offs++);
				numWords = pdp_polygonram_read(offs++);
				while (numWords--)
				{
					data = pdp_polygonram_read(srcAddr++);
					pdp_polygonram_write(dstAddr++, data);
				}
				break;

			case 0xfff8:
				// point address of the table for 0xfff9
				pdp_table = pdp_polygonram_read(offs++) & 0xffffff;
				break;

			case 0xfff9:
				// vertices, each written to every place it's used in pointram
				pdp_scatter(offs);
				break;

			case 0xfffa:
				srcAddr  = pdp_polygonram_read(offs++);
				dstAddr  = pdp_polygonram_read(offs++);
				numWords = pdp_polygonram_read(offs++);
				while (numWords--)
				{
					data = point_read(srcAddr++);
					pdp_polygonram_write(dstAddr++, data);
				}
				break;

			case 0xfffb:
				dstAddr  = pdp_polygonram_read(offs++);
				numWords = pdp_polygonram_read(offs++);
				while (numWords--)
				{
					data = pdp_polygonram_read(offs++);
					point_write(dstAddr++, data);
				}
				break;

			case 0xfffc:
				srcAddr  = pdp_polygonram_read(offs++);
				dstAddr  = pdp_polygonram_read(offs++);
				numWords = pdp_polygonram_read(offs++);
				while (numWords--)
				{
					data = point_read(srcAddr++);
					point_write(dstAddr++, data);
				}
				break;

			case 0xfffd:
				numWords = pdp_polygonram_read(offs++);
				while (numWords--)
				{
					data = pdp_polygonram_read(offs++);
				}
				break;

			case 0xfffe:
				data = pdp_polygonram_read(offs++);
				break;

			case 0xffff:
				offs = pdp_polygonram_read(offs) & 0x7fff;
				if (offs == start)
				{
					// wait here until the goto is changed (or pdp_begin is retriggered)
					pdp_waiting = 1;
					pdp_wait_at = start;
					return;
				}
				break;

			default:
			{
				// render command (code, length, data): skipped
				const UINT16 len = pdp_polygonram_read(offs) & 0xffff;
				if (cmd < 0xfff0 && (len == 0x15 || len == 0x10 || len == 0x0a || len == 0x0d))
				{
					offs += 1 + len;
					break;
				}
				return;
			}
		}
	}
}

static void pdp_polygonram_written(UINT32 offset)
{
	// the PDP goes on if it was waiting on this goto, and it now goes somewhere else; if the goto
	// itself is overwritten, the list is being rebuilt (the DSP tests do this): the wait ends, and
	// pdp_begin restarts the PDP
	offset &= 0x7fff;
	if (!pdp_waiting)
		return;

	if (offset == pdp_wait_at)
	{
		if ((DrvPolyRAM[offset] & 0xffff) != 0xffff)
			pdp_waiting = 0;
	}
	else if (offset == ((pdp_wait_at + 1) & 0x7fffU) && (DrvPolyRAM[offset] & 0x7fff) != pdp_wait_at)
	{
		pdp_handle_commands(pdp_wait_at);
	}
}


// dsp

static void draw_direct_poly(const UINT16 *src);

static UINT16 dspram16_read(UINT32 offset)
{
	UINT32 value = DrvPolyRAM[offset & 0x7fff];

	switch (dspram_bank & 3)
	{
		case 0:
			value &= 0xffff;
			break;

		case 1:
			value >>= 16;
			break;

		case 2:
			dspram16_latch = value >> 16;
			value &= 0xffff;
			break;

		case 3:
			return 0;
	}

	return value;
}

static void dspram16_write(UINT32 offset, UINT16 data)
{
	const UINT32 value = DrvPolyRAM[offset & 0x7fff];
	UINT16 lo = value & 0xffff;
	UINT16 hi = value >> 16;

	switch (dspram_bank & 3)
	{
		case 0:
			lo = data;
			break;

		case 1:
			hi = data;
			break;

		case 2:
			lo = data;
			hi = dspram16_latch;
			break;

		default:
			break;
	}

	DrvPolyRAM[offset & 0x7fff] = (hi << 16) | lo;
	pdp_polygonram_written(offset);
}

static UINT16 point_loword_ir()
{
	point_data = point_read(point_address);
	point_address++;
	return point_data & 0xffff;
}

static UINT16 point_hiword_r()
{
	return 0x8000 | ((point_data >> 16) & 0xff);
}

static UINT16 pdp_begin_r()
{
	pdp_frame = frame_number;
	if (current_scanline >= VBSTART)
		pdp_frame++;
	pdp_render_done = 1;

	dsp_master_bioz = 1;
	UINT16 offs = (is_ss22) ? pdp_polygonram_read(0x7fff) : pdp_base;

	if (is_ss22)
		pdp_handle_commands(offs);

	return 0;
}

static void upload_code_to_slave_dsp_w(UINT16 data)
{
	switch (dsp_upload_state)
	{
		case 0: // READY
			switch (data)
			{
				case 0x00:
					slave_enable(0);
					break;

				case 0x01:
					dsp_upload_state = 1;
					break;

				case 0x02:
					break;

				case 0x03:
					slave_enable(1);
					break;

				case 0x04:
					break;

				case 0x10:
					slave_enable(1);
					break;
			}
			break;

		case 1: // DEST
			upload_dest_idx = data;
			dsp_upload_state = 2;
			break;

		case 2: // DATA
			DrvSlaveExtRAM[upload_dest_idx & 0x1fff] = data;
			upload_dest_idx++;
			break;
	}
}

static void master_render_device_w(UINT16 data)
{
	if (render_buf_size < 0x1c)
	{
		render_buf_data[render_buf_size++] = data;
		if (render_buf_size == 0x1c)
		{
			draw_direct_poly(render_buf_data);
		}
	}
}

static UINT16 master_dsp_read_port(UINT32 port)
{
	switch (port & 0xf)
	{
		case 0x0: return point_loword_ir();
		case 0x1: return point_hiword_r();
		case 0x2: return pdp_begin_r();
		case 0x3:
			dsp_master_bioz = 0;
			dsp_upload_state = 0;
			return 0;
		case 0x8: return 0x0000;
		case 0x9: return 0x0063;
		case 0xf: return 0x0000;
	}

	return 0;
}

static void master_dsp_write_port(UINT32 port, UINT16 data)
{
	switch (port & 0xf)
	{
		case 0x0:
			point_data = (point_data & ~0xffff) | data;
			point_write(point_address++, point_data);
		return;

		case 0x1:
			point_data = (point_data & 0xffff) | (data << 16);
		return;

		case 0x2:
			pdp_base = data;
		return;

		case 0x3:
			point_address <<= 16;
			point_address |= data;
		return;

		case 0x7:
			upload_code_to_slave_dsp_w(data);
		return;

		case 0x8:
			render_buf_size = 0;
			render_refresh = 1;
		return;

		case 0xc:
			master_render_device_w(data);
		return;

		case 0xd:
			dspram_bank = data;
		return;
	}
}

static UINT16 master_dsp_read_data(UINT32 address)
{
	if (address >= 0x8000) {
		return dspram16_read(address & 0x7fff);
	}

	return 0;
}

static void master_dsp_write_data(UINT32 address, UINT16 data)
{
	if (address >= 0x8000) {
		dspram16_write(address & 0x7fff, data);
		return;
	}
}

static UINT16 master_dsp_bio_r()
{
	return dsp_master_bioz;
}

static UINT16 master_dsp_dr_r()
{
	return serial_slave_to_master_current;
}

static UINT16 slave_dsp_read_port(UINT32 port)
{
	switch (port & 0xf)
	{
		case 0x3: return 0x0010;
		case 0x4: return 0;
		case 0x5: return 0;
		case 0x6: return 0;
		case 0x8: return 0;
		case 0xb: return 0;
	}

	return 0;
}

static void slave_dsp_write_port(UINT32, UINT16)
{
}

static UINT16 slave_dsp_bio_r()
{
	return 1;
}

static void slave_dsp_dx_w(UINT16 data)
{
	serial_slave_to_master_next = data;
}


// mcu

static void mb87078_gain_recalc()
{
	for (INT32 i = 0; i < 4; i++)
	{
		INT32 gain_index;

		if (~mb87078_latch[i] & 0x40)
			gain_index = 65;
		else if (mb87078_latch[i] & 0x100)
			gain_index = 64;
		else if (mb87078_latch[i] & 0x80)
			gain_index = 0;
		else
			gain_index = ~mb87078_latch[i] & 0x3f;

		mb87078_gain[i] = (gain_index == 65) ? 0.0 : pow(10.0, (-0.5 * gain_index) / 20.0);
	}
}

static void mb87078_write(INT32 offset, UINT8 data)
{
	if (offset & 1)
		mb87078_control = data & 0x1f;
	else
	{
		mb87078_data = data & 0x3f;
		mb87078_latch[mb87078_control & 3] = ((mb87078_control << 4) & 0x1c0) | mb87078_data;
		mb87078_gain_recalc();
	}
}

static void mcu_write_byte(UINT32 address, UINT8 data)
{
	if ((address & 0xfff000) == 0x2000) {
		c352_write((address & 0xfff) / 2, data);
		return;
	}

	if (is_ss22 && (address & 0xfffffc) == 0x308000) {
		if ((address & 1) == 0) mb87078_write((address >> 1) & 1, data);
		return;
	}
}

static void mcu_write_word(UINT32 address, UINT16 data)
{
	if ((address & 0xfff000) == 0x2000) {
		c352_write((address & 0xfff) / 2, data);
		return;
	}

	if (is_ss22 && (address & 0xfffffc) == 0x308000) {
		mb87078_write((address >> 1) & 1, data & 0xff);
		return;
	}
}

static UINT8 mcu_read_byte(UINT32 address)
{
	if ((address & 0xfff000) == 0x2000) {
		UINT16 d = c352_read((address & 0xfff) / 2);
		return (address & 1) ? (d >> 8) : (d & 0xff);
	}

	return 0;
}

static UINT16 mcu_read_word(UINT32 address)
{
	if ((address & 0xfff000) == 0x2000) {
		return c352_read((address & 0xfff) / 2);
	}

	return 0;
}

static void mcu_port4_w(UINT8 data)
{
	// d3: input port select for port 5
	// d5,d6: output strobe for port 5

	if (gametype == NAMCOS22_ALPINE_RACER || gametype == NAMCOS22_ALPINE_RACER_2 || gametype == NAMCOS22_ALPINE_SURFER)
	{
		if (~mcu_iocontrol & data & 0x20)
		{
			// bits 1+2 are steplock motor outputs
			if ((mcu_outdata & 6) == 6)
			{
				if (motor_status == 2)
				{
					// free steps
					motor_status = 0;
					motor_timer = 30; // 500ms
					motor_timer_param = 1;
				}
			}
			else if (mcu_outdata & 4)
			{
				if (motor_status == 1)
				{
					// lock steps
					motor_status = 0;
					motor_timer = 30;
					motor_timer_param = 2;
				}
			}
		}
	}

	if (gametype == NAMCOS22_TIME_CRISIS)
	{
		// outputs 0-7, bit 1: gun recoil solenoid (pulses for each shot)
		if (~mcu_iocontrol & data & 0x20)
			BurnRecoilLine(0, (mcu_outdata >> 1) & 1);
	}

	if (has_output_feedback && (~mcu_iocontrol & data & 0x20))
	{
		// outputs 0-7 drive the cabinet's motion / solenoid hardware, a device switching on gives a knock
		const UINT8 on = mcu_outdata & ~output_feedback_last;
		output_feedback_last = mcu_outdata;

		switch (gametype)
		{
			case NAMCOS22_DIRT_DASH:	// 4-7: suspension valves (deluxe cabinet)
				if (on & 0xf0) BurnWheelJolt(0, 0x6000);
			break;

			case NAMCOS22_AQUA_JET:		// 7: air spring (seat bounce on the waves)
				if (on & 0x80) BurnWheelJolt(0, 0x3000);
			break;

			case NAMCOS22_TOKYO_WARS:	// 4: handle solenoid (cannon)
				if (on & 0x10) BurnWheelJolt(0, 0xc000);
			break;
		}
	}

	mcu_iocontrol = data;
}

static UINT16 get_ss22_inputs();

static void mcu_write_port(UINT32 port, UINT8 data)
{
	if (!is_ss22) return;

	switch (port)
	{
		case M37710_PORT4:
			mcu_port4_w(data);
		return;

		case M37710_PORT5:
			mcu_outdata = data;
		return;
	}
}

static UINT8 mcu_read_port(UINT32 port)
{
	if (!is_ss22)
	{
		// for C74, 0x10 selects sound MCU role, 0x00 selects control-reading role
		if (port == M37710_PORT4) return 0x10;
		return 0;
	}

	switch (port)
	{
		case M37710_PORT4:
			return mcu_iocontrol;

		case M37710_PORT5:
		{
			UINT16 inputs = get_ss22_inputs();
			return (mcu_iocontrol & 0x08) ? (inputs & 0xff) : (inputs >> 8);
		}

		case M37710_PORT6:
			return 0;

		case M37710_ADC0_L: return DrvAdc[0] & 0xff;
		case M37710_ADC0_H: return DrvAdc[0] >> 8;
		case M37710_ADC1_L: return DrvAdc[1] & 0xff;
		case M37710_ADC1_H: return DrvAdc[1] >> 8;
		case M37710_ADC2_L: return DrvAdc[2] & 0xff;
		case M37710_ADC2_H: return DrvAdc[2] >> 8;
		case M37710_ADC3_L: return DrvAdc[3] & 0xff;
		case M37710_ADC3_H: return DrvAdc[3] >> 8;
	}

	return 0;
}


// shared 68k handlers

static void polyram_write_long(UINT32 offset, UINT32 data)
{
	// only d0-23 are connected
	DrvPolyRAM[offset & 0x7fff] = signed24(data);
	pdp_polygonram_written(offset);
}

static void polyram_write_word(UINT32 address, UINT16 data)
{
	UINT32 *p = &DrvPolyRAM[(address >> 2) & 0x7fff];
	if (address & 2) {
		*p = (*p & 0xffff0000) | data;
	} else {
		*p = (*p & 0x0000ffff) | (signed24(data << 16) & 0xffff0000);
	}
	pdp_polygonram_written(address >> 2);
}

static void polyram_write_byte(UINT32 address, UINT8 data)
{
	UINT32 *p = &DrvPolyRAM[(address >> 2) & 0x7fff];
	switch (address & 3)
	{
		case 0: *p = (*p & 0x00ffffff) | (data << 24); break;
		case 1: *p = (*p & 0x0000ffff) | (signed24(data << 16) & 0xffff0000); break;
		case 2: *p = (*p & 0xffff00ff) | (data << 8); break;
		case 3: *p = (*p & 0xffffff00) | data; break;
	}
	pdp_polygonram_written(address >> 2);
}

static inline UINT32 polyram_read_long(UINT32 address)
{
	return DrvPolyRAM[(address >> 2) & 0x7fff] | 0xff000000;
}

static void tilemapattr_write(INT32 offset, UINT16 data);
static UINT16 tilemapattr_read(INT32 offset);


// super system 22 68k handlers

static UINT16 __fastcall ss22_read_word(UINT32 address);

// The 68(EC)020 splits misaligned accesses into smaller ones, with every address
// wrapping at the end of the address space (24-bit on super system 22). Adillor
// depends on this: "move.l $ffff.w" reads 0xffffff, 0x000000-0x000002 to get a
// negative terminator for its display list. Byte accesses go back through Sek, so
// ROM/RAM pages and the address mask are handled there.
static UINT32 misaligned_read_long(UINT32 a)
{
	return (SekReadByte(a) << 24) | (SekReadByte(a + 1) << 16) | (SekReadByte(a + 2) << 8) | SekReadByte(a + 3);
}

static UINT16 misaligned_read_word(UINT32 a)
{
	return (SekReadByte(a) << 8) | SekReadByte(a + 1);
}

static void misaligned_write_long(UINT32 a, UINT32 d)
{
	SekWriteByte(a + 0, d >> 24);
	SekWriteByte(a + 1, d >> 16);
	SekWriteByte(a + 2, d >> 8);
	SekWriteByte(a + 3, d);
}

static void misaligned_write_word(UINT32 a, UINT16 d)
{
	SekWriteByte(a + 0, d >> 8);
	SekWriteByte(a + 1, d);
}

static UINT32 __fastcall ss22_read_long(UINT32 address)
{
	if (address & 3) return misaligned_read_long(address);

	address &= 0xfffffc;

	if (address >= 0xc00000 && address <= 0xc1ffff) {
		return polyram_read_long(address);
	}

	return (ss22_read_word(address) << 16) | ss22_read_word(address + 2);
}

static INT32 timecris_gun_x, timecris_gun_y;

static UINT16 __fastcall ss22_read_word(UINT32 address)
{
	if (address & 1) return misaligned_read_word(address);

	address &= 0xfffffe;

	if (address >= 0xc00000 && address <= 0xc1ffff) {
		UINT32 d = polyram_read_long(address);
		return (address & 2) ? (d & 0xffff) : (d >> 16);
	}

	if ((address & 0xffffe0) == 0x400000) {
		return keycus_r((address & 0x1f) >> 1);
	}

	if ((address & 0xffffe0) == 0x700000) {
		return (syscontrol[address & 0x1f] << 8) | syscontrol[(address & 0x1f) + 1];
	}

	if ((address & 0xfffff0) == 0x420000) {
		return (address == 0x420000) ? 0x0004 : 0;
	}

	if ((address & 0xfffff0) == 0x430000 && gametype == NAMCOS22_TIME_CRISIS) {
		switch (address & 0xf) {
			case 0x0: return timecris_gun_x;
			case 0x4:
			case 0x8: return timecris_gun_y;
		}
		return 0;
	}

	if ((address & 0xfffffc) == 0x440000) {
		return (address & 2) ? 0xffff : (0xff00 | DrvDips[0]);
	}

	if ((address & 0xfffffc) == 0x450008) {
		return 1; // dev pad, not connected
	}

	if ((address & 0xffc000) == 0x460000) {
		return (DrvEEPROM[(address >> 1) & 0x1fff] << 8);
	}

	if ((address & 0xfffff0) == 0x810000) {
		return czattr[(address >> 1) & 7];
	}

	if ((address & 0xfffe00) == 0x810200) {
		INT32 offset = (address & 0x1ff) >> 2;
		INT32 bank = czattr[5] & 3;
		return (address & 2) ? DrvBankedCZRAM[bank][offset * 2 + 1] : DrvBankedCZRAM[bank][offset * 2];
	}

	if ((address & 0xfffff8) == 0x860000) {
		if ((address & 6) == 4) {
			UINT16 ret = DrvSpotRAM[(spotram_address >> 1) & 0x7ff];
			spotram_address += 2;
			return ret;
		}
		return 0;
	}

	if ((address & 0xfffff0) == 0x8a0000) {
		return tilemapattr_read((address >> 1) & 7);
	}

	if ((address & 0xffff80) == 0x940000) {
		INT32 offset = (address & 0x7f) >> 2;
		UINT32 d = (offset == 0) ? 0 : DrvVICSCtrl[offset];
		return (address & 2) ? (d & 0xffff) : (d >> 16);
	}

	return 0;
}

static UINT8 __fastcall ss22_read_byte(UINT32 address)
{
	address &= 0xffffff;

	if ((address & 0xffffe0) == 0x700000) {
		return syscontrol[address & 0x1f];
	}

	if ((address & 0xffc000) == 0x460000) {
		return (address & 1) ? 0 : DrvEEPROM[(address >> 1) & 0x1fff];
	}

	UINT16 d = ss22_read_word(address & ~1);
	return (address & 1) ? (d & 0xff) : (d >> 8);
}

static void vics_ctrl_write(UINT32 address, UINT32 data, UINT32 mask)
{
	INT32 offset = (address & 0x7f) >> 2;
	DrvVICSCtrl[offset] = (DrvVICSCtrl[offset] & ~mask) | (data & mask);
}

static void czram_ss22_write(INT32 offset, UINT32 data, UINT32 mask)
{
	for (INT32 bank = 0; bank < 4; bank++)
	{
		// write enable bit
		if (~czattr[4] >> (bank * 4) & 1)
		{
			const UINT32 prev = (DrvBankedCZRAM[bank][offset * 2] << 16) | DrvBankedCZRAM[bank][offset * 2 + 1];
			UINT32 temp = (prev & ~mask) | (data & mask);
			DrvBankedCZRAM[bank][offset * 2] = temp >> 16;
			DrvBankedCZRAM[bank][offset * 2 + 1] = temp & 0xffff;
			cz_was_written[bank] |= (prev ^ temp);
		}
	}
}

static void czattr_write(INT32 offset, UINT16 data)
{
	const UINT16 prev = czattr[offset];
	czattr[offset] = data;

	if (offset == 4)
	{
		// invalidate if compare function changed
		const UINT16 changed = prev ^ czattr[offset];
		for (INT32 bank = 0; bank < 4; bank++)
			cz_was_written[bank] |= changed >> (bank * 4) & 2;
	}
}

static void spotram_write(INT32 offset, UINT16 data)
{
	switch (offset)
	{
		case 0:
			spotram_address = data;
			break;

		case 1:
			DrvSpotRAM[(spotram_address >> 1) & 0x7ff] = data;
			spotram_address += 2;
			break;

		case 3:
			spotram_enable = data;
			break;
	}
}

static void __fastcall ss22_write_word(UINT32 address, UINT16 data)
{
	if (address & 1) { misaligned_write_word(address, data); return; }

	address &= 0xfffffe;

	if (address >= 0xc00000 && address <= 0xc1ffff) {
		polyram_write_word(address, data);
		return;
	}

	if ((address & 0xffffe0) == 0x700000) {
		syscon_w(address & 0x1f, data >> 8);
		syscon_w((address & 0x1f) + 1, data & 0xff);
		return;
	}

	if ((address & 0xffc000) == 0x460000) {
		DrvEEPROM[(address >> 1) & 0x1fff] = data >> 8;
		return;
	}

	if ((address & 0xfffffc) == 0x800000) {
		if ((address & 2) == 0) chipselect = data;
		return;
	}

	if ((address & 0xfffff0) == 0x810000) {
		czattr_write((address >> 1) & 7, data);
		return;
	}

	if ((address & 0xfffe00) == 0x810200) {
		INT32 offset = (address & 0x1ff) >> 2;
		if (address & 2) czram_ss22_write(offset, data, 0x0000ffff);
		else czram_ss22_write(offset, data << 16, 0xffff0000);
		return;
	}

	if ((address & 0xfffff8) == 0x860000) {
		spotram_write((address >> 1) & 3, data);
		return;
	}

	if ((address & 0xfffff0) == 0x8a0000) {
		tilemapattr_write((address >> 1) & 7, data);
		return;
	}

	if ((address & 0xffff80) == 0x940000) {
		if (address & 2) vics_ctrl_write(address, data, 0x0000ffff);
		else vics_ctrl_write(address, data << 16, 0xffff0000);
		return;
	}

	if (gametype == NAMCOS22_ALPINE_SURFER && (address & 0xfffffc) == 0x300000) {
		if (address & 2) {
			alpines_bank = data & 3;
			if (alpines_bank > 2) alpines_bank = 2;
			SekMapMemory(Drv68KROM + 0x200000 + alpines_bank * 0x200000, 0x200000, 0x3fffff, MAP_ROM);
		}
		return;
	}
}

static void __fastcall ss22_write_byte(UINT32 address, UINT8 data)
{
	address &= 0xffffff;

	if (address >= 0xc00000 && address <= 0xc1ffff) {
		polyram_write_byte(address, data);
		return;
	}

	if ((address & 0xffffe0) == 0x700000) {
		syscon_w(address & 0x1f, data);
		return;
	}

	if ((address & 0xffc000) == 0x460000) {
		if ((address & 1) == 0) DrvEEPROM[(address >> 1) & 0x1fff] = data;
		return;
	}

	if ((address & 0xfffffc) == 0x800000) {
		// 8-bit access (see alpinerd)
		if ((address & 2) == 0) chipselect = data;
		return;
	}

	if ((address & 0xffff80) == 0x940000) {
		INT32 shift = (3 - (address & 3)) * 8;
		vics_ctrl_write(address, data << shift, 0xff << shift);
		return;
	}

	if ((address & 0xfffe00) == 0x810200) {
		INT32 shift = (3 - (address & 3)) * 8;
		czram_ss22_write((address & 0x1ff) >> 2, data << shift, 0xff << shift);
		return;
	}

	// remaining 16-bit devices: merge byte into word
	if ((address & 0xfffff0) == 0x810000) {
		INT32 offset = (address >> 1) & 7;
		UINT16 d = czattr[offset];
		if (address & 1) d = (d & 0xff00) | data; else d = (d & 0x00ff) | (data << 8);
		czattr_write(offset, d);
		return;
	}

	if ((address & 0xfffff0) == 0x8a0000) {
		INT32 offset = (address >> 1) & 7;
		UINT16 d = tilemapattr[offset];
		if (address & 1) d = (d & 0xff00) | data; else d = (d & 0x00ff) | (data << 8);
		tilemapattr_write(offset, d);
		return;
	}

	if ((address & 0xfffff8) == 0x860000) {
		spotram_write((address >> 1) & 3, data);
		return;
	}
}

static void __fastcall ss22_write_long(UINT32 address, UINT32 data)
{
	if (address & 3) { misaligned_write_long(address, data); return; }

	address &= 0xfffffc;

	if (address >= 0xc00000 && address <= 0xc1ffff) {
		polyram_write_long(address >> 2, data);
		return;
	}

	if ((address & 0xffffe0) == 0x700000) {
		for (INT32 i = 0; i < 4; i++)
			syscon_w((address & 0x1f) + i, data >> ((3 - i) * 8));
		return;
	}

	if ((address & 0xfffffc) == 0x800000) {
		chipselect = data >> 16;
		return;
	}

	if ((address & 0xffff80) == 0x940000) {
		vics_ctrl_write(address, data, 0xffffffff);
		return;
	}

	if ((address & 0xfffe00) == 0x810200) {
		czram_ss22_write((address & 0x1ff) >> 2, data, 0xffffffff);
		return;
	}

	ss22_write_word(address, data >> 16);
	ss22_write_word(address + 2, data & 0xffff);
}


// system 22 68k handlers (68020, full 32-bit address bus)

static UINT16 __fastcall s22_read_word(UINT32 address);

static UINT32 __fastcall s22_read_long(UINT32 address)
{
	if (address & 3) return misaligned_read_long(address);

	address &= ~3;

	if ((address & 0xfffe0000) == 0x70000000) {
		return polyram_read_long(address);
	}

	if (address == 0x50000000) {
		return (DrvDips[1] << 24) | (DrvDips[0] << 16) | 0xffff;
	}

	return (s22_read_word(address) << 16) | s22_read_word(address + 2);
}

static UINT16 __fastcall s22_read_word(UINT32 address)
{
	if (address & 1) return misaligned_read_word(address);

	address &= ~1;

	if ((address & 0xfffe0000) == 0x70000000) {
		UINT32 d = polyram_read_long(address);
		return (address & 2) ? (d & 0xffff) : (d >> 16);
	}

	if ((address & 0xfffffff0) == 0x20000000) {
		return keycus_r((address & 0xf) >> 1);
	}

	if ((address & 0xfffffff0) == 0x20020000) {
		return (address == 0x20020000) ? 0x0004 : 0;
	}

	if ((address & 0xffffffe0) == 0x40000000) {
		return (syscontrol[address & 0x1f] << 8) | syscontrol[(address & 0x1f) + 1];
	}

	if ((address & 0xfffffffc) == 0x50000000) {
		return (address & 2) ? 0xffff : ((DrvDips[1] << 8) | DrvDips[0]);
	}

	if ((address & 0xfffffffc) == 0x50000008) {
		return 1; // dev pad, not connected
	}

	if ((address & 0xffffe000) == 0x58000000) {
		return (DrvEEPROM[address & 0x1fff] << 8) | DrvEEPROM[(address & 0x1fff) + 1];
	}

	if ((address & 0xfffffff0) == 0x900a0000) {
		return tilemapattr_read((address >> 1) & 7);
	}

	return 0;
}

static UINT8 __fastcall s22_read_byte(UINT32 address)
{
	if ((address & 0xffffffe0) == 0x40000000) {
		return syscontrol[address & 0x1f];
	}

	if ((address & 0xffffe000) == 0x58000000) {
		return DrvEEPROM[address & 0x1fff];
	}

	if ((address & 0xfffffffc) == 0x50000000) {
		switch (address & 3) {
			case 0: return DrvDips[1];
			case 1: return DrvDips[0];
		}
		return 0xff;
	}

	UINT16 d = s22_read_word(address & ~1);
	return (address & 1) ? (d & 0xff) : (d >> 8);
}

static void __fastcall s22_write_word(UINT32 address, UINT16 data)
{
	if (address & 1) { misaligned_write_word(address, data); return; }

	address &= ~1;

	if ((address & 0xfffe0000) == 0x70000000) {
		polyram_write_word(address, data);
		return;
	}

	if ((address & 0xffffffe0) == 0x40000000) {
		syscon_w(address & 0x1f, data >> 8);
		syscon_w((address & 0x1f) + 1, data & 0xff);
		return;
	}

	if ((address & 0xffffe000) == 0x58000000) {
		DrvEEPROM[(address & 0x1fff) + 0] = data >> 8;
		DrvEEPROM[(address & 0x1fff) + 1] = data & 0xff;
		return;
	}

	if ((address & 0xfffffff0) == 0x900a0000) {
		tilemapattr_write((address >> 1) & 7, data);
		return;
	}
}

static void __fastcall s22_write_byte(UINT32 address, UINT8 data)
{
	if ((address & 0xfffe0000) == 0x70000000) {
		polyram_write_byte(address, data);
		return;
	}

	if ((address & 0xffffffe0) == 0x40000000) {
		syscon_w(address & 0x1f, data);
		return;
	}

	if ((address & 0xffffe000) == 0x58000000) {
		DrvEEPROM[address & 0x1fff] = data;
		return;
	}

	if ((address & 0xfffffff0) == 0x900a0000) {
		INT32 offset = (address >> 1) & 7;
		UINT16 d = tilemapattr[offset];
		if (address & 1) d = (d & 0xff00) | data; else d = (d & 0x00ff) | (data << 8);
		tilemapattr_write(offset, d);
		return;
	}
}

static void __fastcall s22_write_long(UINT32 address, UINT32 data)
{
	if (address & 3) { misaligned_write_long(address, data); return; }

	address &= ~3;

	if ((address & 0xfffe0000) == 0x70000000) {
		polyram_write_long(address >> 2, data);
		return;
	}

	if ((address & 0xffffffe0) == 0x40000000) {
		for (INT32 i = 0; i < 4; i++)
			syscon_w((address & 0x1f) + i, data >> ((3 - i) * 8));
		return;
	}

	s22_write_word(address, data >> 16);
	s22_write_word(address + 2, data & 0xffff);
}


// renderer

struct s22_polyvertex
{
	float x, y, z;
	INT32 u, v;		// 0..0xfff
	INT32 bri;		// 0..0xff
};

enum { NODE_QUAD = 1, NODE_SPRITE = 2 };

struct s22_scenenode
{
	UINT32 zsort;
	UINT32 seq;
	INT32 type;
	union
	{
		struct
		{
			INT32 vx, vy;
			INT32 vu, vd, vl, vr;
			INT32 texturebank;
			INT32 color;
			INT32 cmode;
			INT32 cz_value;
			INT32 cz_type;
			INT32 cz_adjust;
			INT32 objectflags;
			INT32 direct;
			s22_polyvertex v[4];
		} quad;

		struct
		{
			INT32 tile, color;
			INT32 prioverchar;
			INT32 fade_enabled;
			INT32 flipx, flipy;
			INT32 linktype;
			INT32 cols, rows;
			INT32 xpos, ypos;
			INT32 cx_min, cx_max;
			INT32 cy_min, cy_max;
			INT32 sizex, sizey;
			INT32 alpha;
			INT32 cz;
		} sprite;
	} data;
};

static s22_scenenode *scene_nodes = NULL;
static UINT32 *scene_order = NULL;
static INT32 scene_count = 0;
static INT32 scene_alloc = 0;
static UINT32 scene_seq = 0;

static s22_scenenode *new_scenenode(UINT32 zsort, INT32 type)
{
	if (scene_count >= scene_alloc)
	{
		INT32 newalloc = (scene_alloc) ? (scene_alloc * 2) : 0x4000;
		s22_scenenode *n = (s22_scenenode*)realloc(scene_nodes, newalloc * sizeof(s22_scenenode));
		UINT32 *o = (UINT32*)realloc(scene_order, newalloc * sizeof(UINT32));
		if (n == NULL || o == NULL) {
			if (n) scene_nodes = n;
			if (o) scene_order = o;
			return NULL;
		}
		scene_nodes = n;
		scene_order = o;
		scene_alloc = newalloc;
	}

	s22_scenenode *node = &scene_nodes[scene_count++];
	memset(node, 0, sizeof(s22_scenenode));
	node->zsort = zsort & 0xffffff;
	node->seq = scene_seq++;
	node->type = type;
	return node;
}

struct s22_vertex
{
	double x, y;
	double p[4];
};

struct s22_extent
{
	INT32 startx, stopx;
	double start[4];
	double dpdx[4];
};

struct s22_object
{
	// poly / sprites
	INT32 fog_r, fog_g, fog_b;
	const UINT32 *pens;
	INT32 bn;
	INT32 prioverchar;
	INT32 cmode;
	INT32 shade_enabled;
	INT32 texture_enabled;
	INT32 fogfactor;

	// ss22
	INT32 poly_r, poly_g, poly_b;
	INT32 fade_r, fade_g, fade_b;
	INT32 fadefactor;
	INT32 pfade_enabled;
	INT32 alpha_enabled;
	INT32 alpha;
	INT32 spot_light;			// spot light without spotram, -1 (or 0): off

	// sprites
	const UINT8 *source;
	INT32 line_modulo;
	INT32 flipx;
	INT32 flipy;
};

struct s22_rect { INT32 min_x, max_x, min_y, max_y; };

static s22_rect poly_cliprect;

typedef void (*s22_scanline_cb)(INT32 scanline, const s22_extent *extent, const s22_object *extra);

// double -> INT32 conversions for the renderer, S22_TRUNC is the same as a C cast and
// S22_FLOOR is (INT32)floor(x), both for values within INT32 range
#if defined(__GNUC__) && defined(__i386__) && !defined(__SSE2_MATH__)
#define S22_X87_BUILD

// x87 fpu: a cast or floor() switches the fpu rounding mode (very slow), so round to
// nearest with the 1.5 * 2^52 trick instead and correct the result
#define S22_ROUND_X87(_x, _r, _rd) \
	union { double d; INT32 i[2]; } _m; \
	_m.d = (_x) + 6755399441055744.0; \
	INT32 _r = _m.i[0]; \
	const double _rd = (double)_r;

#define S22_TRUNC(x) __extension__ ({ \
	const double _x = (x); S22_ROUND_X87(_x, _r, _rd) \
	if (_x >= 0.0) { if (_rd > _x) _r--; } else { if (_rd < _x) _r++; } \
	_r; })

#define S22_FLOOR(x) __extension__ ({ \
	const double _x = (x); S22_ROUND_X87(_x, _r, _rd) \
	if (_rd > _x) _r--; \
	_r; })
#else
#define S22_TRUNC(x)	((INT32)(x))
#define S22_FLOOR(x)	((INT32)floor(x))
#endif

static inline INT32 round_coordinate(double value)
{
	if (value >= 2147483647.0) return 0x7fffffff;
	if (value < -2147483648.0) return (INT32)0x80000000;
	const INT32 ipart = S22_FLOOR(value);
	return ipart + ((value - ipart >= 0.5) ? 1 : 0);
}

static void render_triangle(const s22_rect &cliprect, s22_scanline_cb callback, INT32 paramcount, const s22_vertex *_v1, const s22_vertex *_v2, const s22_vertex *_v3, const s22_object *extra)
{
	const s22_vertex *v1 = _v1;
	const s22_vertex *v2 = _v2;
	const s22_vertex *v3 = _v3;

	// first sort by Y
	if (v2->y < v1->y) std::swap(v1, v2);
	if (v3->y < v2->y)
	{
		std::swap(v2, v3);
		if (v2->y < v1->y) std::swap(v1, v2);
	}

	INT32 v1y = round_coordinate(v1->y);
	INT32 v3y = round_coordinate(v3->y);

	INT32 v1yclip = std::max(v1y, cliprect.min_y);
	INT32 v3yclip = std::min(v3y, cliprect.max_y + 1);
	if (v3yclip - v1yclip <= 0)
		return;

	double dxdy_v1v2 = (v2->y == v1->y) ? 0.0 : (v2->x - v1->x) / (v2->y - v1->y);
	double dxdy_v1v3 = (v3->y == v1->y) ? 0.0 : (v3->x - v1->x) / (v3->y - v1->y);
	double dxdy_v2v3 = (v3->y == v2->y) ? 0.0 : (v3->x - v2->x) / (v3->y - v2->y);

	double param_start[4] = { 0, 0, 0, 0 };
	double param_dpdx[4] = { 0, 0, 0, 0 };
	double param_dpdy[4] = { 0, 0, 0, 0 };

	{
		double a00 = v2->y - v3->y;
		double a01 = v3->x - v2->x;
		double a02 = v2->x*v3->y - v3->x*v2->y;
		double a10 = v3->y - v1->y;
		double a11 = v1->x - v3->x;
		double a12 = v3->x*v1->y - v1->x*v3->y;
		double a20 = v1->y - v2->y;
		double a21 = v2->x - v1->x;
		double a22 = v1->x*v2->y - v2->x*v1->y;
		double det = a02 + a12 + a22;

		if (fabs(det) < 0.00001)
		{
			for (INT32 p = 0; p < paramcount; p++)
			{
				param_dpdx[p] = 0.0;
				param_dpdy[p] = 0.0;
				param_start[p] = v1->p[p];
			}
		}
		else
		{
			double idet = 1.0 / det;
			for (INT32 p = 0; p < paramcount; p++)
			{
				param_dpdx[p]  = idet * (v1->p[p]*a00 + v2->p[p]*a10 + v3->p[p]*a20);
				param_dpdy[p]  = idet * (v1->p[p]*a01 + v2->p[p]*a11 + v3->p[p]*a21);
				param_start[p] = idet * (v1->p[p]*a02 + v2->p[p]*a12 + v3->p[p]*a22);
			}
		}
	}

	s22_extent extent;

	for (INT32 curscan = v1yclip; curscan < v3yclip; curscan++)
	{
		double fully = (double)curscan + 0.5;
		double startx = v1->x + (fully - v1->y) * dxdy_v1v3;
		double stopx;
		if (fully < v2->y)
			stopx = v1->x + (fully - v1->y) * dxdy_v1v2;
		else
			stopx = v2->x + (fully - v2->y) * dxdy_v2v3;

		INT32 istartx = round_coordinate(startx);
		INT32 istopx = round_coordinate(stopx);

		if (istartx > istopx) std::swap(istartx, istopx);

		istartx = std::max(istartx, cliprect.min_x);
		istopx = std::min(istopx, cliprect.max_x + 1);

		if (istartx >= istopx)
			continue;

		extent.startx = istartx;
		extent.stopx = istopx;

		double fullstartx = (double)istartx + 0.5;
		for (INT32 p = 0; p < paramcount; p++)
		{
			extent.start[p] = param_start[p] + fullstartx * param_dpdx[p] + fully * param_dpdy[p];
			extent.dpdx[p] = param_dpdx[p];
		}

		callback(curscan, &extent, extra);
	}
}

static void render_polygon(const s22_rect &cliprect, s22_scanline_cb callback, INT32 paramcount, INT32 numverts, const s22_vertex *v, const s22_object *extra)
{
	INT32 minv = 0;
	INT32 maxv = 0;
	for (INT32 vertnum = 1; vertnum < numverts; vertnum++)
	{
		if (v[vertnum].y < v[minv].y)
			minv = vertnum;
		else if (v[vertnum].y > v[maxv].y)
			maxv = vertnum;
	}

	INT32 miny = round_coordinate(v[minv].y);
	INT32 maxy = round_coordinate(v[maxv].y);

	INT32 minyclip = std::max(miny, cliprect.min_y);
	INT32 maxyclip = std::min(maxy, cliprect.max_y + 1);
	if (maxyclip - minyclip <= 0)
		return;

	struct poly_edge
	{
		const s22_vertex *v1;
		const s22_vertex *v2;
		double dxdy;
		double dpdy[4];
	};

	poly_edge fedgelist[8];
	poly_edge *edgeptr = &fedgelist[0];
	for (INT32 curv = minv; curv != maxv; curv = (curv == numverts - 1) ? 0 : (curv + 1))
	{
		edgeptr->v1 = &v[curv];
		edgeptr->v2 = &v[(curv == numverts - 1) ? 0 : (curv + 1)];

		if (edgeptr->v1->y == edgeptr->v2->y)
			continue;

		double ooy = 1.0 / (edgeptr->v2->y - edgeptr->v1->y);
		edgeptr->dxdy = (edgeptr->v2->x - edgeptr->v1->x) * ooy;
		for (INT32 p = 0; p < paramcount; p++)
			edgeptr->dpdy[p] = (edgeptr->v2->p[p] - edgeptr->v1->p[p]) * ooy;
		++edgeptr;
	}

	poly_edge bedgelist[8];
	edgeptr = &bedgelist[0];
	for (INT32 curv = minv; curv != maxv; curv = (curv == 0) ? (numverts - 1) : (curv - 1))
	{
		edgeptr->v1 = &v[curv];
		edgeptr->v2 = &v[(curv == 0) ? (numverts - 1) : (curv - 1)];

		if (edgeptr->v1->y == edgeptr->v2->y)
			continue;

		double ooy = 1.0 / (edgeptr->v2->y - edgeptr->v1->y);
		edgeptr->dxdy = (edgeptr->v2->x - edgeptr->v1->x) * ooy;
		for (INT32 p = 0; p < paramcount; p++)
			edgeptr->dpdy[p] = (edgeptr->v2->p[p] - edgeptr->v1->p[p]) * ooy;
		++edgeptr;
	}

	const poly_edge *ledge, *redge;
	if ((fedgelist[0].v1 == bedgelist[0].v1 && fedgelist[0].dxdy < bedgelist[0].dxdy) ||
		(fedgelist[0].v1 != bedgelist[0].v1 && fedgelist[0].v1->x < bedgelist[0].v1->x))
	{
		ledge = fedgelist;
		redge = bedgelist;
	}
	else
	{
		ledge = bedgelist;
		redge = fedgelist;
	}

	s22_extent extent;

	for (INT32 curscan = minyclip; curscan < maxyclip; curscan++)
	{
		double fully = (double)curscan + 0.5;
		while (fully > ledge->v2->y && fully < v[maxv].y)
			++ledge;
		while (fully > redge->v2->y && fully < v[maxv].y)
			++redge;
		double startx = ledge->v1->x + (fully - ledge->v1->y) * ledge->dxdy;
		double stopx = redge->v1->x + (fully - redge->v1->y) * redge->dxdy;

		INT32 istartx = round_coordinate(startx);
		INT32 istopx = round_coordinate(stopx);

		if (istartx > istopx) std::swap(istartx, istopx);

		istartx = std::max(istartx, cliprect.min_x);
		istopx = std::min(istopx, cliprect.max_x + 1);

		if (istartx >= istopx)
			continue;

		double ldy = fully - ledge->v1->y;
		double rdy = fully - redge->v1->y;
		double oox = 1.0 / (stopx - startx);

		for (INT32 p = 0; p < paramcount; p++)
		{
			double lparam = ledge->v1->p[p] + ldy * ledge->dpdy[p];
			double rparam = redge->v1->p[p] + rdy * redge->dpdy[p];
			double dpdx = (rparam - lparam) * oox;

			extent.start[p] = lparam + ((double)istartx + 0.5 - startx) * dpdx;
			extent.dpdx[p] = dpdx;
		}

		extent.startx = istartx;
		extent.stopx = istopx;

		callback(curscan, &extent, extra);
	}
}

static INT32 zclip_if_less(INT32 numverts, const s22_vertex *v, s22_vertex *outv, INT32 paramcount, double clipval)
{
	INT32 prevclipped = (v[numverts - 1].p[0] < clipval);
	s22_vertex *nextout = outv;

	for (INT32 vertnum = 0; vertnum < numverts; vertnum++)
	{
		INT32 thisclipped = (v[vertnum].p[0] < clipval);

		if (thisclipped != prevclipped)
		{
			const s22_vertex &v1 = v[(vertnum == 0) ? (numverts - 1) : (vertnum - 1)];
			const s22_vertex &v2 = v[vertnum];
			double frac = (clipval - v1.p[0]) / (v2.p[0] - v1.p[0]);
			nextout->x = v1.x + frac * (v2.x - v1.x);
			nextout->y = v1.y + frac * (v2.y - v1.y);
			for (INT32 p = 0; p < paramcount; p++)
				nextout->p[p] = v1.p[p] + frac * (v2.p[p] - v1.p[p]);
			++nextout;
		}

		if (!thisclipped)
			*nextout++ = v[vertnum];

		prevclipped = thisclipped;
	}
	return nextout - outv;
}

// rgb helpers (MAME rgbaint_t semantics)
static inline INT32 clamp8(INT32 v) { return (v < 0) ? 0 : ((v > 255) ? 255 : v); }

#define RGB_SPLIT(c, r, g, b) do { r = ((c) >> 16) & 0xff; g = ((c) >> 8) & 0xff; b = (c) & 0xff; } while (0)
#define RGB_BLEND(r, g, b, or_, og, ob, factor) do { INT32 _s1 = (factor), _s2 = 256 - _s1; \
	r = ((r * _s1) + ((or_) * _s2)) >> 8; g = ((g * _s1) + ((og) * _s2)) >> 8; b = ((b * _s1) + ((ob) * _s2)) >> 8; } while (0)
#define RGB_SCALE_IMM(r, g, b, s) do { r = clamp8((r * (s)) >> 8); g = clamp8((g * (s)) >> 8); b = clamp8((b * (s)) >> 8); } while (0)
#define RGB_SCALE(r, g, b, sr, sg, sb) do { r = clamp8((r * (sr)) >> 8); g = clamp8((g * (sg)) >> 8); b = clamp8((b * (sb)) >> 8); } while (0)
#define RGB_MAKE(r, g, b) ((((r) & 0xff) << 16) | (((g) & 0xff) << 8) | ((b) & 0xff))

// The polygon scanline renderers are specialised (template) for the effects
// a polygon uses, so the per pixel loop has no tests for unused effects
enum {
	PF_TEX = 1, PF_SHADE = 2, PF_FOG = 4,		// system 22 + super system 22
	PF_PFADE = 8, PF_FADE = 16, PF_ALPHA = 32	// super system 22 only
};

// fixed blend: r = (r * f + other * (256 - f)) >> 8, "other * (256 - f)" precalculated
#define RGB_BLEND_PRE(r, g, b, pr, pg, pb, f) do { r = (r * (f) + (pr)) >> 8; g = (g * (f) + (pg)) >> 8; b = (b * (f) + (pb)) >> 8; } while (0)

// On 32-bit x86 gcc builds without SSE2 math (the default mingw 32-bit build: x87 fpu and
// -ffloat-store) every double -> int cast in the pixel loop reloads the fpu control word,
// which made the polygon renderer several times slower. There the renderer is compiled
// twice: with SSE2 math (picked when the cpu has SSE2), and for plain x87 with an exact
// truncation that doesn't touch the control word (see S22_TRUNC).

#define POLY_T8(fn, base, ss22) \
	fn<base + 0, ss22>, fn<base + 1, ss22>, fn<base + 2, ss22>, fn<base + 3, ss22>, \
	fn<base + 4, ss22>, fn<base + 5, ss22>, fn<base + 6, ss22>, fn<base + 7, ss22>
#define POLY_TABLES(fn) \
	static const s22_scanline_cb fn##_s22[8] = { POLY_T8(fn, 0, 0) }; \
	static const s22_scanline_cb fn##_ss22[64] = { \
		POLY_T8(fn, 0, 1), POLY_T8(fn, 8, 1), POLY_T8(fn, 16, 1), POLY_T8(fn, 24, 1), \
		POLY_T8(fn, 32, 1), POLY_T8(fn, 40, 1), POLY_T8(fn, 48, 1), POLY_T8(fn, 56, 1) };

#ifdef S22_X87_BUILD

#include <cpuid.h>

#define S22_POLY_NAME	renderscanline_poly_sse2
#if defined(__clang__)
#define S22_POLY_ATTR	__attribute__((target("sse2")))			// clang uses sse for fp math when the function has sse2
#else
#define S22_POLY_ATTR	__attribute__((target("sse2,fpmath=sse")))
#endif
#define S22_POLY_TRUNC(x)	((INT32)(x))
#include "d_namcos22_poly.h"
#undef S22_POLY_NAME
#undef S22_POLY_ATTR
#undef S22_POLY_TRUNC

#define S22_POLY_NAME	renderscanline_poly_x87
#define S22_POLY_ATTR
#define S22_POLY_TRUNC(x)	S22_TRUNC(x)
#include "d_namcos22_poly.h"
#undef S22_POLY_NAME
#undef S22_POLY_ATTR
#undef S22_POLY_TRUNC

POLY_TABLES(renderscanline_poly_sse2)
POLY_TABLES(renderscanline_poly_x87)

static const s22_scanline_cb *poly_scanline_s22 = renderscanline_poly_x87_s22;
static const s22_scanline_cb *poly_scanline_ss22 = renderscanline_poly_x87_ss22;

static void select_poly_renderer()
{
	UINT32 eax = 0, ebx = 0, ecx = 0, edx = 0;
	const INT32 sse2 = __get_cpuid(1, &eax, &ebx, &ecx, &edx) && (edx & bit_SSE2);
	poly_scanline_s22 = sse2 ? renderscanline_poly_sse2_s22 : renderscanline_poly_x87_s22;
	poly_scanline_ss22 = sse2 ? renderscanline_poly_sse2_ss22 : renderscanline_poly_x87_ss22;
}

#else

#define S22_POLY_NAME	renderscanline_poly_t
#define S22_POLY_ATTR
#define S22_POLY_TRUNC(x)	((INT32)(x))
#include "d_namcos22_poly.h"
#undef S22_POLY_NAME
#undef S22_POLY_ATTR
#undef S22_POLY_TRUNC

POLY_TABLES(renderscanline_poly_t)

static const s22_scanline_cb *poly_scanline_s22 = renderscanline_poly_t_s22;
static const s22_scanline_cb *poly_scanline_ss22 = renderscanline_poly_t_ss22;

static void select_poly_renderer() { }

#endif

#undef POLY_T8
#undef POLY_TABLES

static s22_scanline_cb select_poly_scanline(const s22_object *extra)
{
	INT32 f = 0;
	if (extra->texture_enabled) f |= PF_TEX;
	if (extra->shade_enabled) f |= PF_SHADE;
	if (extra->fogfactor != 0) f |= PF_FOG;

	if (!is_ss22) return poly_scanline_s22[f];

	if (extra->pfade_enabled) f |= PF_PFADE;
	if (extra->fadefactor != 0) f |= PF_FADE;
	if (extra->alpha != 0) f |= PF_ALPHA;

	return poly_scanline_ss22[f];
}

static void renderscanline_sprite(INT32 scanline, const s22_extent *extent, const s22_object *extra)
{
	const INT32 y_index = (INT32)(extent->start[1] - extra->flipy);
	float x_index = extent->start[0] - extra->flipx;
	const float dx = extent->dpdx[0];
	const UINT32 *pal = extra->pens;
	const INT32 prioverchar = extra->prioverchar;
	const INT32 alphafactor = extra->alpha;
	const INT32 alpha_enabled = extra->alpha_enabled;
	const UINT8 alpha_pen = poly_alpha_pen;
	const INT32 fogfactor = 0xff - extra->fogfactor;
	const INT32 fadefactor = 0xff - extra->fadefactor;
	const UINT8 *source = extra->source + y_index * extra->line_modulo;
	UINT32 *dest = DrvFrameBuf + scanline * render_w;
	UINT8 *primap = DrvPriMap + scanline * render_w;

	for (INT32 x = extent->startx; x < extent->stopx; x++)
	{
		INT32 pen = source[S22_TRUNC(x_index)];
		if (pen != 0xff)
		{
			INT32 r, g, b;
			RGB_SPLIT(pal[pen], r, g, b);

			if (fogfactor != 0xff)
			{
				RGB_BLEND(r, g, b, extra->fog_r, extra->fog_g, extra->fog_b, fogfactor);
			}

			if (fadefactor != 0xff)
			{
				RGB_BLEND(r, g, b, extra->fade_r, extra->fade_g, extra->fade_b, fadefactor);
			}

			if (alphafactor != 0xff && (alpha_enabled || pen == alpha_pen))
			{
				INT32 dr, dg, db;
				RGB_SPLIT(dest[x], dr, dg, db);
				RGB_BLEND(r, g, b, dr, dg, db, alphafactor);
			}

			dest[x] = RGB_MAKE(r, g, b);
			primap[x] = (primap[x] & ~1) | prioverchar;
		}
		x_index += dx;
	}
}


// render threads (thready.h)
//
// While the scene is drawn the polygons and sprites are only recorded. Then the frame is made
// in bands of rows, dealt out to the main thread and the workers as they become free: each
// band is cleared, gets the whole list drawn in order (clipped to it) and is mixed. Every
// pixel still gets the same draws in the same order: the output doesn't depend on the number
// of threads.

#define S22_MAX_WORKERS	31

struct s22_drawcmd
{
	s22_rect clip;
	INT32 ymin, ymax;			// rows drawn, ymax excluded
	s22_scanline_cb callback;
	INT32 paramcount;
	INT32 numverts;				// 3: triangle
	s22_vertex v[8];
	s22_object extra;
};

static s22_drawcmd *draw_cmds = NULL;
static INT32 draw_cmd_count = 0;
static INT32 draw_cmd_max = 0;

static threadystruct render_workers[S22_MAX_WORKERS];
static INT32 render_worker_count = 0;

static void (*band_job)(INT32 y0, INT32 y1) = NULL;
static INT32 band_height = 8;
static INT32 band_count = 0;
static volatile INT32 band_next = 0;

static void band_worker()
{
	for (;;)
	{
		const INT32 b = thready_fetch_add(&band_next, 1);
		if (b >= band_count) break;

		const INT32 y0 = b * band_height;
		band_job(y0, std::min(y0 + band_height, render_h));
	}
}

// runs job on all the rows, split between the threads
static void run_bands(void (*job)(INT32 y0, INT32 y1))
{
	band_job = job;
	band_next = 0;

	for (INT32 i = 0; i < render_worker_count; i++) render_workers[i].notify();
	band_worker();
	for (INT32 i = 0; i < render_worker_count; i++) render_workers[i].notify_wait();
}

static void render_threads_init()
{
	render_worker_count = thready_cpu_count() - 1;
	if (render_worker_count > S22_MAX_WORKERS) render_worker_count = S22_MAX_WORKERS;
	if (render_worker_count < 0) render_worker_count = 0;

	for (INT32 i = 0; i < render_worker_count; i++) {
		render_workers[i].init(band_worker);
		if (!render_workers[i].is_threaded()) {
			render_workers[i].exit();
			render_worker_count = i;
			break;
		}
	}

	// a few bands per thread, so the faster ones can take more of them
	band_height = render_h / ((render_worker_count + 1) * 4);
	if (band_height < 8) band_height = 8;
	band_count = (render_h + band_height - 1) / band_height;

	draw_cmd_count = 0;
}

static void render_threads_exit()
{
	for (INT32 i = 0; i < render_worker_count; i++) render_workers[i].exit();
	render_worker_count = 0;

	BurnFree(draw_cmds);
	draw_cmd_max = 0;
	draw_cmd_count = 0;
}

// first output pixel with its centre at or after native position n
static inline INT32 hires_edge(INT32 n)
{
	return (INT32)ceil(n * hires_scale - 0.5);
}

// records a triangle or polygon, drawn by draw_list_band()
static void submit_draw(const s22_rect &native_clip, s22_scanline_cb callback, INT32 paramcount, INT32 numverts, const s22_vertex *native_v, const s22_object *extra)
{
	s22_rect clip = native_clip;
	const s22_vertex *v = native_v;
	s22_vertex hires_v[8];

	// everything is drawn through here: scale the native screen coordinates
	if (hires_mode)
	{
		clip.min_x = hires_edge(native_clip.min_x);
		clip.max_x = hires_edge(native_clip.max_x + 1) - 1;
		clip.min_y = hires_edge(native_clip.min_y);
		clip.max_y = hires_edge(native_clip.max_y + 1) - 1;

		for (INT32 i = 0; i < numverts; i++)
		{
			hires_v[i] = native_v[i];
			hires_v[i].x *= hires_scale;
			hires_v[i].y *= hires_scale;
		}
		v = hires_v;
	}

	double miny = v[0].y, maxy = v[0].y;
	for (INT32 i = 1; i < numverts; i++)
	{
		if (v[i].y < miny) miny = v[i].y;
		if (v[i].y > maxy) maxy = v[i].y;
	}
	const INT32 ymin = std::max(round_coordinate(miny), clip.min_y);
	const INT32 ymax = std::min(round_coordinate(maxy), clip.max_y + 1);
	if (ymin >= ymax) return;

	if (draw_cmd_count == draw_cmd_max)
	{
		const INT32 new_max = draw_cmd_max ? (draw_cmd_max * 2) : 4096;
		s22_drawcmd *n = (s22_drawcmd*)(draw_cmds ? BurnRealloc(draw_cmds, new_max * sizeof(s22_drawcmd)) : BurnMalloc(new_max * sizeof(s22_drawcmd)));
		if (n == NULL) return;
		draw_cmds = n;
		draw_cmd_max = new_max;
	}

	s22_drawcmd *c = &draw_cmds[draw_cmd_count++];
	c->clip = clip;
	c->ymin = ymin;
	c->ymax = ymax;
	c->callback = callback;
	c->paramcount = paramcount;
	c->numverts = numverts;
	memcpy(c->v, v, numverts * sizeof(s22_vertex));
	c->extra = *extra;
}

static void draw_list_band(INT32 y0, INT32 y1)
{
	for (INT32 i = 0; i < draw_cmd_count; i++)
	{
		const s22_drawcmd *c = &draw_cmds[i];
		if (c->ymax <= y0 || c->ymin >= y1) continue;

		s22_rect clip = c->clip;
		clip.min_y = std::max(clip.min_y, y0);
		clip.max_y = std::min(clip.max_y, y1 - 1);

		if (c->numverts == 3)
			render_triangle(clip, c->callback, c->paramcount, &c->v[0], &c->v[1], &c->v[2], &c->extra);
		else
			render_polygon(clip, c->callback, c->paramcount, c->numverts, c->v, &c->extra);
	}
}

static void dispatch_scanline_poly(s22_scanline_cb callback, INT32 clipverts, const s22_vertex *clipv, const s22_object *extra)
{
	switch (clipverts)
	{
		case 3:
			submit_draw(poly_cliprect, callback, 4, 3, clipv, extra);
			break;

		case 4:
		case 5:
		case 6:
			submit_draw(poly_cliprect, callback, 4, clipverts, clipv, extra);
			break;
	}
}

static void set_cliprect(INT32 min_x, INT32 max_x, INT32 min_y, INT32 max_y)
{
	poly_cliprect.min_x = std::max(min_x, 0);
	poly_cliprect.max_x = std::min(max_x, 639);
	poly_cliprect.min_y = std::max(min_y, 0);
	poly_cliprect.max_y = std::min(max_y, 479);
}

static void poly3d_drawquad(s22_scenenode *node)
{
	s22_vertex v[4];
	s22_vertex clipv[8];
	INT32 clipverts;
	const INT32 direct = node->data.quad.direct;

	// scene clip
	const INT32 cx = 320 + node->data.quad.vx;
	const INT32 cy = 240 + node->data.quad.vy;
	set_cliprect(cx + node->data.quad.vl, cx - node->data.quad.vr - 1, cy + node->data.quad.vu, cy - node->data.quad.vd - 1);
	if (poly_cliprect.min_x > poly_cliprect.max_x || poly_cliprect.min_y > poly_cliprect.max_y)
		return;

	if (!direct)
	{
		for (INT32 vertnum = 0; vertnum < 4; vertnum++)
		{
			v[vertnum].x = node->data.quad.v[vertnum].x;
			v[vertnum].y = node->data.quad.v[vertnum].y;
			v[vertnum].p[0] = node->data.quad.v[vertnum].z;
			v[vertnum].p[1] = node->data.quad.v[vertnum].u;
			v[vertnum].p[2] = node->data.quad.v[vertnum].v;
			v[vertnum].p[3] = node->data.quad.v[vertnum].bri;
		}

		clipverts = zclip_if_less(4, v, clipv, 4, 0.00001);
		if (clipverts < 3)
			return;

		for (INT32 vertnum = 0; vertnum < clipverts; vertnum++)
		{
			const double ooz = 1.0 / clipv[vertnum].p[0];
			clipv[vertnum].x = cx + clipv[vertnum].x * ooz;
			clipv[vertnum].y = cy - clipv[vertnum].y * ooz;
			clipv[vertnum].p[0] = ooz;
			clipv[vertnum].p[1] = (clipv[vertnum].p[1] + 0.5) * ooz;
			clipv[vertnum].p[2] = (clipv[vertnum].p[2] + 0.5) * ooz;
			clipv[vertnum].p[3] = (clipv[vertnum].p[3] + 0.5) * ooz;
		}
	}
	else
	{
		clipverts = 4;
		for (INT32 vertnum = 0; vertnum < 4; vertnum++)
		{
			const double ooz = node->data.quad.v[vertnum].z;
			clipv[vertnum].x = cx + node->data.quad.v[vertnum].x;
			clipv[vertnum].y = cy - node->data.quad.v[vertnum].y;
			clipv[vertnum].p[0] = ooz;
			clipv[vertnum].p[1] = (node->data.quad.v[vertnum].u + 0.5) * ooz;
			clipv[vertnum].p[2] = (node->data.quad.v[vertnum].v + 0.5) * ooz;
			clipv[vertnum].p[3] = (node->data.quad.v[vertnum].bri + 0.5) * ooz;
		}
	}

	const INT32 color = node->data.quad.color;
	const INT32 cz_value = node->data.quad.cz_value;
	const INT32 cz_type = node->data.quad.cz_type;
	const INT32 node_cz_adjust = node->data.quad.cz_adjust;
	const INT32 node_objectflags = node->data.quad.objectflags;

	s22_object extra;
	memset(&extra, 0, sizeof(extra));

	extra.pfade_enabled = 0;
	extra.alpha_enabled = 0;
	extra.shade_enabled = 1;
	extra.texture_enabled = 1;
	extra.fadefactor = 0;
	extra.fogfactor = 0;
	extra.spot_light = -1;

	extra.pens = DrvPalette + ((color & 0x7f) << 8);
	extra.bn = node->data.quad.texturebank;
	extra.cmode = node->data.quad.cmode;
	extra.prioverchar = ((node->data.quad.cmode & 7) == 1) ? 1 : 0;
	extra.prioverchar |= is_ss22 ? 2 : 0;

	if (is_ss22)
	{
		// global fade
		if (mixer_flags & 1)
		{
			extra.fadefactor = screen_fade_factor;
			extra.fade_r = screen_fade_r;
			extra.fade_g = screen_fade_g;
			extra.fade_b = screen_fade_b;
		}

		// poly fade
		extra.pfade_enabled = poly_fade_enabled;
		extra.poly_r = poly_fade_r;
		extra.poly_g = poly_fade_g;
		extra.poly_b = poly_fade_b;

		// alpha
		extra.alpha = poly_alpha_factor;
		extra.alpha_enabled = (color & 0x7f) != poly_alpha_color;

		// spot light without spotram
		extra.spot_light = spot_light;

		// poly fog
		if (~color & 0x80)
		{
			const INT32 bank = czattr[6] >> (cz_type * 2) & 3;
			const INT32 bank_enabled = czattr[4] >> (bank * 4) & 4;

			if (bank_enabled)
			{
				INT16 delta = czattr[bank];

				// sign-extend
				if (delta < 0) delta |= 0xff00;
				else delta &= 0x00ff;

				extra.fog_r = fog_r;
				extra.fog_g = fog_g;
				extra.fog_b = fog_b;

				const INT32 fogfactor = DrvRecalcCZRAM[bank][cz_value] + delta;
				extra.fogfactor = std::min(std::max(fogfactor, 0), 0xff);
			}
		}
	}
	else
	{
		// poly fog
		if (~color & 0x80)
		{
			const INT32 cz_color = cz_type & nthbyte32(fog_colormask, cz_type);
			extra.fog_r = fog_r_per_cztype[cz_color];
			extra.fog_g = fog_g_per_cztype[cz_color];
			extra.fog_b = fog_b_per_cztype[cz_color];
			extra.fogfactor = be_byte(DrvCZRAM, (cz_type << 13) | cz_value);
		}
	}

	// disable textures, shading (and maybe more)
	if (node_objectflags)
	{
		extra.texture_enabled = 0;
		extra.cmode = 0;

		if (node_objectflags & 6)
		{
			// absolute pen from cz_adjust, and shading is disabled
			extra.pens = DrvPalette + (node_cz_adjust & 0x7fff);
			extra.shade_enabled = 0;
		}
		else
		{
			extra.pens += (node_cz_adjust >> 16 & 0x7f) & (color | 0x1f);
		}
	}

	// disable poly fog (and the spot light)
	if (node_cz_adjust & 0x800000)
	{
		extra.fogfactor = 0;
		extra.spot_light = -1;
	}

	dispatch_scanline_poly(select_poly_scanline(&extra), clipverts, clipv, &extra);
}

static void poly3d_drawsprite(UINT32 code, UINT32 color, INT32 flipx, INT32 flipy, INT32 sx, INT32 sy, INT32 scalex, INT32 scaley, INT32 cz_factor, INT32 prioverchar, INT32 fade_enabled, INT32 alpha)
{
	const INT32 gfx_w = 32, gfx_h = 32;
	const INT32 sprite_screen_height = (scaley * gfx_h + 0x8000) >> 16;
	const INT32 sprite_screen_width = (scalex * gfx_w + 0x8000) >> 16;

	if (sprite_screen_width && sprite_screen_height)
	{
		const double fsx = sx;
		const double fsy = sy;
		const double fwidth = gfx_w;
		const double fheight = gfx_h;
		const double fsw = sprite_screen_width;
		const double fsh = sprite_screen_height;

		s22_object extra;
		memset(&extra, 0, sizeof(extra));
		s22_vertex vert[4];

		extra.fadefactor = 0;
		extra.fogfactor = 0;
		extra.prioverchar = 2 | prioverchar;
		extra.line_modulo = 32;
		extra.flipx = flipx;
		extra.flipy = flipy;
		extra.pens = DrvPalette + 256 * (color & 0x7f);
		extra.source = DrvSprROM + (code % 0x4000) * 0x400;

		vert[0].x = fsx;
		vert[0].y = fsy;
		vert[0].p[0] = 0;
		vert[0].p[1] = 0;
		vert[1].x = fsx + fsw;
		vert[1].y = fsy;
		vert[1].p[0] = fwidth;
		vert[1].p[1] = 0;
		vert[2].x = fsx + fsw;
		vert[2].y = fsy + fsh;
		vert[2].p[0] = fwidth;
		vert[2].p[1] = fheight;
		vert[3].x = fsx;
		vert[3].y = fsy + fsh;
		vert[3].p[0] = 0;
		vert[3].p[1] = fheight;

		// global fade
		if ((mixer_flags & 2) || fade_enabled)
		{
			extra.fadefactor = screen_fade_factor;
			extra.fade_r = screen_fade_r;
			extra.fade_g = screen_fade_g;
			extra.fade_b = screen_fade_b;
		}

		// sprite fog
		if ((~color & 0x80) && cz_factor > 0)
		{
			extra.fogfactor = cz_factor;
			extra.fog_r = fog_r;
			extra.fog_g = fog_g;
			extra.fog_b = fog_b;
		}

		// alpha
		extra.alpha = alpha;
		extra.alpha_enabled = (color & 0x7f) != (UINT32)poly_alpha_color;

		submit_draw(poly_cliprect, renderscanline_sprite, 2, 4, vert, &extra);
	}
}

static void render_sprite(s22_scenenode *node)
{
	set_cliprect(node->data.sprite.cx_min, node->data.sprite.cx_max, node->data.sprite.cy_min, node->data.sprite.cy_max);
	if (poly_cliprect.min_x > poly_cliprect.max_x || poly_cliprect.min_y > poly_cliprect.max_y)
		return;

	INT32 offset = 0;

	for (INT32 row = 0; row < node->data.sprite.rows; row++)
	{
		for (INT32 col = 0; col < node->data.sprite.cols; col++)
		{
			INT32 code = node->data.sprite.tile;
			if (node->data.sprite.linktype == 0xff)
				code += offset;
			else
				code += DrvSprRAM[(0x800/2 + offset + node->data.sprite.linktype*4) & 0x3fff];

			poly3d_drawsprite(
				code,
				node->data.sprite.color,
				node->data.sprite.flipx,
				node->data.sprite.flipy,
				node->data.sprite.xpos + col * node->data.sprite.sizex,
				node->data.sprite.ypos + row * node->data.sprite.sizey,
				(node->data.sprite.sizex << 16) / 32,
				(node->data.sprite.sizey << 16) / 32,
				node->data.sprite.cz,
				node->data.sprite.prioverchar,
				node->data.sprite.fade_enabled,
				0xff - node->data.sprite.alpha
			);
			offset++;
		}
	}
}

static bool scene_compare(const UINT32 &a, const UINT32 &b)
{
	const s22_scenenode *na = &scene_nodes[a];
	const s22_scenenode *nb = &scene_nodes[b];
	if (na->zsort != nb->zsort) return na->zsort > nb->zsort; // far to near
	return na->seq > nb->seq; // newest first for equal z (matches MAME's radix tree)
}

static void render_scene()
{
	if (scene_count == 0) return;

	for (INT32 i = 0; i < scene_count; i++)
		scene_order[i] = i;

	std::sort(scene_order, scene_order + scene_count, scene_compare);

	for (INT32 i = 0; i < scene_count; i++)
	{
		s22_scenenode *node = &scene_nodes[scene_order[i]];

		switch (node->type)
		{
			case NODE_QUAD:
				poly3d_drawquad(node);
				break;

			case NODE_SPRITE:
				render_sprite(node);
				break;
		}
	}

	scene_count = 0;
	scene_seq = 0;
}


// slave dsp simulation

static inline float dspfixed_to_nativefloat(INT16 val) { return val / (float)0x7fff; }

static float dspfloat_to_nativefloat(UINT32 val)
{
	const INT16 mantissa = (INT16)val;
	float result = (float)mantissa;
	INT32 exponent = (val >> 16) & 0x3f;
	while (exponent < 0x2e)
	{
		result /= 2.0f;
		exponent++;
	}
	return result;
}

static void matrix3d_multiply(float a[4][4], float b[4][4])
{
	float result[4][4];

	for (INT32 row = 0; row < 4; row++)
	{
		for (INT32 col = 0; col < 4; col++)
		{
			float sum = 0.0f;
			for (INT32 i = 0; i < 4; i++)
			{
				sum += a[row][i] * b[i][col];
			}
			result[row][col] = sum;
		}
	}

	memcpy(a, result, sizeof(result));
}

static void matrix3d_identity(float m[4][4])
{
	for (INT32 row = 0; row < 4; row++)
		for (INT32 col = 0; col < 4; col++)
			m[row][col] = (row == col) ? 1.0f : 0.0f;
}

static void matrix3d_apply_reflection(float m[4][4])
{
	if (!reflection)
		return;

	float r[4][4];
	matrix3d_identity(r);

	if (reflection & 0x10) r[0][0] = -1.0f;
	if (reflection & 0x20) r[1][1] = -1.0f;

	matrix3d_multiply(m, r);
}

static void transform_point(float *vx, float *vy, float *vz, float m[4][4])
{
	float x = *vx;
	float y = *vy;
	float z = *vz;

	*vx = m[0][0]*x + m[1][0]*y + m[2][0]*z + m[3][0];
	*vy = m[0][1]*x + m[1][1]*y + m[2][1]*z + m[3][1];
	*vz = m[0][2]*x + m[1][2]*y + m[2][2]*z + m[3][2];
}

static void transform_normal(float *nx, float *ny, float *nz, float m[4][4])
{
	float x = *nx;
	float y = *ny;
	float z = *nz;

	*nx = m[0][0]*x + m[1][0]*y + m[2][0]*z;
	*ny = m[0][1]*x + m[1][1]*y + m[2][1]*z;
	*nz = m[0][2]*x + m[1][2]*y + m[2][2]*z;
}

static void register_normals(INT32 addr, float m[4][4])
{
	for (INT32 i = 0; i < 4; i++)
	{
		float nx = dspfixed_to_nativefloat(point_read(addr + i * 3 + 0));
		float ny = dspfixed_to_nativefloat(point_read(addr + i * 3 + 1));
		float nz = dspfixed_to_nativefloat(point_read(addr + i * 3 + 2));

		transform_normal(&nx, &ny, &nz, m);

		float cx = camera_lx;
		float cy = camera_ly;
		float cz = camera_lz;
		transform_normal(&cx, &cy, &cz, viewmatrix);

		float dotproduct = nx*cx + ny*cy + nz*cz;
		if (dotproduct < 0.0f)
			dotproduct = 0.0f;

		LitSurfaceInfo[LitSurfaceCount++ & 0x7f] = camera_ambient + LitSurfaceIntensity * dotproduct;
	}
}

static void draw_direct_poly(const UINT16 *src)
{
	if (!draw_this_frame)
		return;

	const INT32 polys_enabled = is_ss22 ? (be_byte(DrvMixerRAM, 0x1f) & 1) : 1;
	if (!polys_enabled) return;

	const UINT32 zsort = ((src[1] & 0xfff) << 12) | (src[0] & 0xfff);
	s22_scenenode *node = new_scenenode(zsort, NODE_QUAD);
	if (node == NULL) return;

	if (is_ss22)
	{
		node->data.quad.cmode = (src[2] & 0x00f0) >> 4;
		node->data.quad.texturebank = (src[2] & 0x000f);
	}
	else
	{
		node->data.quad.cmode = (src[0 + 4] & 0xf000) >> 12;
		node->data.quad.texturebank = (src[1 + 4] & 0xf000) >> 12;
	}
	node->data.quad.color = (src[2] & 0xff00) >> 8;
	node->data.quad.cz_value = src[3] >> 2 & 0x1fff;
	node->data.quad.cz_type = src[3] & 3;
	node->data.quad.cz_adjust = 0;
	node->data.quad.objectflags = 0;
	src += 4;

	for (INT32 i = 0; i < 4; i++)
	{
		s22_polyvertex *p = &node->data.quad.v[i];
		if (is_ss22)
		{
			p->u = src[0] >> 4;
			p->v = src[1] >> 4;
		}
		else
		{
			p->u = src[0] & 0x0fff;
			p->v = src[1] & 0x0fff;
		}

		const INT32 mantissa = src[5];
		INT32 exponent = src[4] & 0x3f;

		if (mantissa)
		{
			p->z = mantissa;
			while (exponent < 0x2e)
			{
				p->z /= 2.00f;
				exponent++;
			}
		}
		else
			p->z = (float)0x10000;

		p->x = (INT16)src[2];
		p->y = -(INT16)src[3];
		p->bri = src[4] >> 8;
		src += 6;
	}

	node->data.quad.direct = 1;
	node->data.quad.vx = 0;
	node->data.quad.vy = 0;
	node->data.quad.vu = -240;
	node->data.quad.vd = -240;
	node->data.quad.vl = -320;
	node->data.quad.vr = -320;
}

static void blit_single_quad(UINT32 color, UINT32 addr, float m[4][4], INT32 polyshift, INT32 flags, INT32 packetformat)
{
	s22_polyvertex v[4];

	for (INT32 i = 0; i < 4; i++)
	{
		s22_polyvertex *pv = &v[i];
		pv->x = point_read(0x8 + i * 3 + addr);
		pv->y = point_read(0x9 + i * 3 + addr);
		pv->z = point_read(0xa + i * 3 + addr);
		transform_point(&pv->x, &pv->y, &pv->z, m);
	}

	float zmin = 0.0f;
	float zmax = 0.0f;

	for (INT32 i = 0; i < 4; i++)
	{
		if (i == 0 || v[i].z > zmax) zmax = v[i].z;
		if (i == 0 || v[i].z < zmin) zmin = v[i].z;
	}

	// fully behind camera
	if (zmax < 0.0f)
		return;

	// backface cull one-sided polygons
	if (flags & 0x20)
	{
		float c1 =
			(v[2].x*((v[0].z*v[1].y)-(v[0].y*v[1].z)))+
			(v[2].y*((v[0].x*v[1].z)-(v[0].z*v[1].x)))+
			(v[2].z*((v[0].y*v[1].x)-(v[0].x*v[1].y)));
		float c2 =
			(v[0].x*((v[2].z*v[3].y)-(v[2].y*v[3].z)))+
			(v[0].y*((v[2].x*v[3].z)-(v[2].z*v[3].x)))+
			(v[0].z*((v[2].y*v[3].x)-(v[2].x*v[3].y)));

		if ((cullflip && c1 <= 0.0f && c2 <= 0.0f) || (!cullflip && c1 >= 0.0f && c2 >= 0.0f))
			return;
	}

	INT32 zsort = 0;
	if (zmin < 0.0f) zmin = 0.0f;

	switch (flags & 0x300)
	{
		case 0x000:
			zsort = (INT32)(zmin + 0.5f);
			break;

		case 0x100:
			zsort = (INT32)(zmax + 0.5f);
			break;

		default:
			zsort = (INT32)((zmin + zmax) / 2.0f + 0.5f);
			break;
	}

	if (zsort > 0x1fffff) zsort = 0x1fffff;
	INT32 abs_priority = absolute_priority & 7;

	if (polyshift & 0x200000)
		zsort = polyshift & 0x1fffff;
	else
	{
		zsort += signed18(polyshift);
		abs_priority += (polyshift & 0x1c0000) >> 18;
	}

	if (objectshift & 0x200000)
		zsort = objectshift & 0x1fffff;
	else
	{
		zsort += signed18(objectshift);
		abs_priority += (objectshift & 0x1c0000) >> 18;
	}

	zsort = std::min(std::max(zsort, 0), 0x1fffff);
	abs_priority &= 7;
	zsort |= (abs_priority << 21);

	zmax = std::min(std::max(zmax, 0.0f), (float)0x1fffff);
	INT32 cz_value = (INT32)(zmax + 0.5f); // not from zsort

	// u, v
	for (INT32 i = 0; i < 4; i++)
	{
		v[i].u = point_read(0 + i * 2 + addr);
		v[i].v = point_read(1 + i * 2 + addr);
	}

	// bri
	if (LitSurfaceCount > 0)
	{
		if (LitSurfaceGouraud)
		{
			INT32 index = LitSurfaceTriangles ? (LitSurfaceIndex >> 1) : LitSurfaceIndex;
			const INT32 normal_index[4] = { 0, LitSurfaceWidth, LitSurfaceWidth + 1, 1 };
			index = index / (LitSurfaceWidth - 1) + index;

			for (INT32 i = 0; i < 4; i++)
				v[i].bri = LitSurfaceInfo[(index + normal_index[i]) & 0x7f];

			if (LitSurfaceTriangles)
			{
				if (LitSurfaceIndex & 1)
					v[0].bri = v[1].bri;
				else
					v[2].bri = v[3].bri;
			}
		}
		else
		{
			for (INT32 i = 0; i < 4; i++)
				v[i].bri = LitSurfaceInfo[LitSurfaceIndex & 0x7f];
		}
	}
	else if (packetformat & 0x40)
	{
		for (INT32 i = 0; i < 4; i++)
			v[i].bri = point_read(i + addr) >> 16 & 0xff;
	}
	else
	{
		for (INT32 i = 0; i < 4; i++)
			v[i].bri = color >> 16 & 0xff;
	}

	s22_scenenode *node = new_scenenode(zsort, NODE_QUAD);
	if (node == NULL) return;

	node->data.quad.cmode = v[0].u >> 12 & 0xf;
	node->data.quad.texturebank = v[0].v >> 12 & 0xf;
	node->data.quad.color = color >> 8 & 0xff;
	node->data.quad.cz_value = cz_value >> 8;
	node->data.quad.cz_type = flags >> 10 & 3;
	node->data.quad.cz_adjust = cz_adjust;
	node->data.quad.objectflags = objectflags;

	for (INT32 i = 0; i < 4; i++)
	{
		s22_polyvertex *p = &node->data.quad.v[i];
		p->x = v[i].x * camera_zoom;
		p->y = v[i].y * camera_zoom;
		p->z = v[i].z;
		p->u = v[i].u & 0xfff;
		p->v = v[i].v & 0xfff;
		p->bri = v[i].bri;
	}

	node->data.quad.direct = 0;
	node->data.quad.vx = camera_vx;
	node->data.quad.vy = camera_vy;
	node->data.quad.vu = camera_vu;
	node->data.quad.vd = camera_vd;
	node->data.quad.vl = camera_vl;
	node->data.quad.vr = camera_vr;
}

static void blit_quads(INT32 addr, INT32 len, float m[4][4])
{
	const INT32 finish = addr + len;

	while (addr < finish)
	{
		const INT32 packetlength = point_read(addr++);
		const INT32 packetformat = point_read(addr + 0);
		INT32 flags, color, bias;

		switch (packetlength)
		{
			case 0x17:
				flags = point_read(addr + 1);
				color = point_read(addr + 2);
				bias = 0;
				blit_single_quad(color, addr + 3, m, bias, flags, packetformat);
				LitSurfaceIndex++;
				break;

			case 0x18:
				flags = point_read(addr + 1);
				color = point_read(addr + 2);
				bias  = point_read(addr + 3);
				blit_single_quad(color, addr + 4, m, bias, flags, packetformat);
				LitSurfaceIndex++;
				break;

			case 0x10: // vertex lighting
				LitSurfaceCount = 0;
				LitSurfaceIndex = 0;
				LitSurfaceGouraud = (point_read(addr + 1) & 3) > 0;
				LitSurfaceWidth = ((point_read(addr + 1) >> 16) & 0xf) + 1;
				LitSurfaceTriangles = ((point_read(addr + 1) >> 20) & 1) > 0;
				LitSurfaceIntensity = ((point_read(addr + 3) & 0xffff) * camera_power) >> 15;

				register_normals(addr + 4, m);
				break;

			case 0x0d: // additional normals
				register_normals(addr + 1, m);
				break;

			default:
				return;
		}
		addr += packetlength;

		if (packetformat & 0x800000 && addr != finish)
		{
			return;
		}
	}
}

static void blit_polyobject(INT32 code, float m[4][4])
{
	INT32 list_addr = point_read(code);

	LitSurfaceCount = 0;
	LitSurfaceIndex = 0;

	for (INT32 safety = 0; safety < 0x10000; safety++)
	{
		INT32 object_addr = point_read(list_addr++);

		if (object_addr < 0)
		{
			if (object_addr == -1)
			{
				break;
			}
			object_addr &= 0x00ffffff;
		}

		const UINT32 chunklength = point_read(object_addr++);
		if (chunklength > 0x100)
		{
			break;
		}

		blit_quads(object_addr, chunklength, m);
	}

	// flag applies to single object (see timecris stage 1-3 car bonnet)
	objectflags &= ~2;
}

static void slavesim_handle_bb0003(const INT32 *src)
{
	camera_ambient = src[0x1] >> 16 & 0xffff;
	camera_power = src[0x1] & 0xffff;

	camera_lx = dspfixed_to_nativefloat(src[0x2]);
	camera_ly = dspfixed_to_nativefloat(src[0x3]);
	camera_lz = dspfixed_to_nativefloat(src[0x4]);

	absolute_priority = src[0x3] >> 16 & 0xffff;
	camera_vx = signed12(src[0x5] >> 16);
	camera_vy = signed12(src[0x5] & 0xffff);
	camera_zoom = dspfloat_to_nativefloat(src[0x6]);
	camera_vr = (INT32)(dspfloat_to_nativefloat(src[0x7]) * camera_zoom - 0.5f);
	camera_vl = (INT32)(dspfloat_to_nativefloat(src[0x8]) * camera_zoom - 0.5f);
	camera_vu = (INT32)(dspfloat_to_nativefloat(src[0x9]) * camera_zoom - 0.5f);
	camera_vd = (INT32)(dspfloat_to_nativefloat(src[0xa]) * camera_zoom - 0.5f);

	reflection = src[0x2] >> 16 & 0x30;
	cullflip = (reflection == 0x10 || reflection == 0x20);

	if (reflection & 0x10)
	{
		const INT32 vl = camera_vl;
		camera_vl = camera_vr;
		camera_vr = vl;
	}
	if (reflection & 0x20)
	{
		const INT32 vu = camera_vu;
		camera_vu = camera_vd;
		camera_vd = vu;
	}

	viewmatrix[0][0] = dspfixed_to_nativefloat(src[0x0c]);
	viewmatrix[1][0] = dspfixed_to_nativefloat(src[0x0d]);
	viewmatrix[2][0] = dspfixed_to_nativefloat(src[0x0e]);

	viewmatrix[0][1] = dspfixed_to_nativefloat(src[0x0f]);
	viewmatrix[1][1] = dspfixed_to_nativefloat(src[0x10]);
	viewmatrix[2][1] = dspfixed_to_nativefloat(src[0x11]);

	viewmatrix[0][2] = dspfixed_to_nativefloat(src[0x12]);
	viewmatrix[1][2] = dspfixed_to_nativefloat(src[0x13]);
	viewmatrix[2][2] = dspfixed_to_nativefloat(src[0x14]);

	matrix3d_apply_reflection(viewmatrix);

	// clear model rendering options (see acedrive name entry screen)
	cz_adjust = 0;
	objectshift = 0;
	objectflags = 0;
}

static void slavesim_handle_200002(const INT32 *src, INT32 code)
{
	if (code == 0x5 || code >= 0x45)
	{
		float m[4][4]; // row major

		matrix3d_identity(m);

		m[0][0] = dspfixed_to_nativefloat(src[0x1]);
		m[1][0] = dspfixed_to_nativefloat(src[0x2]);
		m[2][0] = dspfixed_to_nativefloat(src[0x3]);

		m[0][1] = dspfixed_to_nativefloat(src[0x4]);
		m[1][1] = dspfixed_to_nativefloat(src[0x5]);
		m[2][1] = dspfixed_to_nativefloat(src[0x6]);

		m[0][2] = dspfixed_to_nativefloat(src[0x7]);
		m[1][2] = dspfixed_to_nativefloat(src[0x8]);
		m[2][2] = dspfixed_to_nativefloat(src[0x9]);

		m[3][0] = signed24(src[0xa]); // xpos
		m[3][1] = signed24(src[0xb]); // ypos
		m[3][2] = signed24(src[0xc]); // zpos

		matrix3d_multiply(m, viewmatrix);
		blit_polyobject(code, m);
	}
}

static void slavesim_handle_300000(const INT32 *src)
{
	viewmatrix[0][0] = dspfixed_to_nativefloat(src[1]);
	viewmatrix[1][0] = dspfixed_to_nativefloat(src[2]);
	viewmatrix[2][0] = dspfixed_to_nativefloat(src[3]);

	viewmatrix[0][1] = dspfixed_to_nativefloat(src[4]);
	viewmatrix[1][1] = dspfixed_to_nativefloat(src[5]);
	viewmatrix[2][1] = dspfixed_to_nativefloat(src[6]);

	viewmatrix[0][2] = dspfixed_to_nativefloat(src[7]);
	viewmatrix[1][2] = dspfixed_to_nativefloat(src[8]);
	viewmatrix[2][2] = dspfixed_to_nativefloat(src[9]);

	matrix3d_apply_reflection(viewmatrix);
}

static void slavesim_handle_233002(const INT32 *src)
{
	cz_adjust = src[1] & 0xffffff;
	objectshift = src[2] & 0xffffff;
	objectflags = src[3] >> 21 & 7;
}

static void simulate_slavedsp()
{
	const INT32 *base = (const INT32*)DrvPolyRAM;
	const INT32 *src = base + 0x300;

	if (is_ss22)
	{
		src += 4; // FFFE 0400
	}
	else
	{
		src--;
	}

	for (INT32 safety = 0; safety < 0x8000; safety++)
	{
		const UINT16 code = *src++;
		const UINT16 len = *src++;
		const INT32 index = src - base;

		// alpinr2b titlescreen includes PDP commands (handled by the PDP), skip to end for now
		if (gametype == NAMCOS22_ALPINE_RACER_2 && code == 0xfff8)
		{
			src += 0x56;
			if ((src - base) >= 0x7fff) return;
			continue;
		}
		else if ((index + len) >= 0x7fff)
		{
			return;
		}

		switch (len)
		{
			case 0x15:
				slavesim_handle_bb0003(src);
				break;

			case 0x10:
				slavesim_handle_233002(src);
				break;

			case 0x0a:
				slavesim_handle_300000(src);
				break;

			case 0x0d:
				slavesim_handle_200002(src, code);
				break;

			default:
				return;
		}

		src += len;
		src++; // should be 0xffff (GOTO command)
		const UINT16 next = *src++ & 0x7fff;
		if (next != (index + len + 1 + 1))
		{
			return;
		}
		else if (next == 0x7fff)
		{
			return;
		}
	}
}

static void draw_polygons()
{
	if (pdp_render_done && slave_simulation_active)
	{
		simulate_slavedsp();
	}
}

static void render_frame_active()
{
	if (frame_number > pdp_frame && render_refresh)
		pdp_render_done = 0;

	render_refresh = 0;
}


// super system 22 sprites

static void draw_sprites()
{
	INT32 sprites_on = (~DrvSprRAM[0] & 1);
	INT32 y_lowres = (~DrvSprRAM[0] & 4) ? 1 : 0;

	const INT32 deltax = DrvSprRAM[3] + DrvSprRAM[5] + 0x2d;
	const INT32 deltay = DrvSprRAM[6] + (0x2a >> (y_lowres ? 1 : 0));

	const INT32 base = DrvSprRAM[1];
	INT32 num_sprites = (DrvSprRAM[2] - base) + 1;

	if (!sprites_on || num_sprites <= 0 || num_sprites >= 0x400)
		return;

	for (INT32 i = 0; i < num_sprites; i++)
	{
		const UINT16 *src = &DrvSprRAM[(0x4000/2 + (base + i) * 8) & 0x3fff];
		const UINT16 *attr = &DrvAttrRAM[((base + i) * 4) % 0x500];

		INT32 xpos = src[0] - deltax;
		INT32 ypos = src[1] - deltay;
		INT32 sizex = src[2];
		INT32 sizey = src[3];
		const INT32 flipy = (src[5] >> 3) & 1;
		INT32 rows = src[5] & 0x7;
		const INT32 linktype = src[4] & 0xff;
		const INT32 flipx = (src[5] >> 7) & 1;
		INT32 cols = src[5] >> 4 & 0x7;
		const INT32 tile = src[6];
		const INT32 alpha = src[7] >> 8 & 0xff;

		const UINT32 zcoord = (attr[0] & 0xff) << 16 | attr[1];
		const INT32 color = attr[2] & 0xff;
		const INT32 cz = attr[3] & 0xff;

		const INT32 fade_enabled = (attr[3] >> 15) & 1;

		const INT32 prioverchar = (cz == 0xfe) ? 1 : 0;

		const INT32 clip = src[4] >> 6 & 0x1c;
		const INT32 cx_min = -deltax + (INT16)(DrvSprRAM[0x100 | clip]);
		const INT32 cx_max = -deltax + (INT16)(DrvSprRAM[0x101 | clip]);
		const INT32 cy_min = -deltay + (INT16)(DrvSprRAM[0x102 | clip]);
		const INT32 cy_max = -deltay + (INT16)(DrvSprRAM[0x103 | clip]);

		if (rows == 0) rows = 8;
		if (cols == 0) cols = 8;

		if (src[5] & 0x200)
			xpos -= sizex * cols - 1;

		if (src[5] & 0x100)
			ypos -= sizey * rows - 1;

		if (flipy)
		{
			ypos += sizey * rows - 1;
			sizey = -sizey;
		}

		if (flipx)
		{
			xpos += sizex * cols - 1;
			sizex = -sizex;
		}

		if (y_lowres)
		{
			sizey *= 2;
			ypos *= 2;
		}

		if (sizex && sizey)
		{
			s22_scenenode *node = new_scenenode(zcoord, NODE_SPRITE);
			if (node == NULL) return;

			node->data.sprite.tile = tile;
			node->data.sprite.flipx = flipx;
			node->data.sprite.flipy = flipy;
			node->data.sprite.cols = cols;
			node->data.sprite.rows = rows;
			node->data.sprite.linktype = linktype;
			node->data.sprite.xpos = xpos;
			node->data.sprite.ypos = ypos;
			node->data.sprite.cx_min = cx_min;
			node->data.sprite.cx_max = cx_max;
			node->data.sprite.cy_min = cy_min;
			node->data.sprite.cy_max = cy_max;
			node->data.sprite.sizex = sizex;
			node->data.sprite.sizey = sizey;
			node->data.sprite.alpha = alpha;
			node->data.sprite.color = color;
			node->data.sprite.cz = cz;
			node->data.sprite.prioverchar = prioverchar;
			node->data.sprite.fade_enabled = fade_enabled;
		}
	}
}

static void vics_copy_sprite_data()
{
	for (INT32 offset = 0x40; offset < 0x80; offset += 0x10)
	{
		if ((DrvVICSCtrl[offset / 4] & 0xf0000000) == 0)
			continue;

		INT32 size = (DrvVICSCtrl[(offset + 0x0) / 4] & 0xffff) / 2;
		const INT32 src = (DrvVICSCtrl[(offset + 0x8) / 4] & 0xffff) / 2;
		const INT32 dst = (DrvVICSCtrl[(offset + 0xc) / 4] & 0xffff) / 2;

		size = std::min(size, 0x8000 - src);

		if (DrvVICSCtrl[offset / 4] & 0x1000000)
		{
			if (dst < 0x500)
			{
				size = std::min(size, 0x500 - dst);
				memcpy(&DrvAttrRAM[dst], &DrvVICSRAM[src], size * 2);
			}
		}
		else
		{
			if (dst < 0x4000)
			{
				size = std::min(size, 0x4000 - dst);
				memcpy(&DrvSprRAM[dst], &DrvVICSRAM[src], size * 2);
			}
		}

		DrvVICSCtrl[offset / 4] &= ~0xf0000000;
	}
}


// text layer / mixer

static void posirq_update()
{
	INT32 scanline = 2 * tilemapattr[4];

	if (scanline < VTOTAL)
		posirq_line = (scanline + VBSTART) % VTOTAL; // 0 = vblank start
	else
		posirq_line = -1;
}

static void update_text_rowscroll()
{
	if (frame_number != rs_frame)
	{
		rs_frame = frame_number;
		lastrow = 0;
	}

	const INT32 scroll_x = (tilemapattr[0] - 0x35c) & 0x3ff;
	const INT32 y = std::min(current_scanline, 480);

	for (INT32 i = lastrow; i < y; i++)
		rowscroll[i] = scroll_x;
	lastrow = y;
}

static void tilemapattr_write(INT32 offset, UINT16 data)
{
	// alpines changes x scroll mid-screen
	if (offset == 0)
		update_text_rowscroll();

	tilemapattr[offset] = data;

	if (offset == 4)
		posirq_update();
}

static UINT16 tilemapattr_read(INT32 offset)
{
	switch (offset)
	{
		case 5: return 0x8000; // dirtdash has slowdowns if high bit is clear
		case 7: return 0;      // timecris reads it everytime the gun triggers and will decline if it's 0xffff
	}

	return tilemapattr[offset];
}

static UINT8 text_line_used[480]; // lines with visible text layer pixels (not saved, rebuilt every frame)

// the text layer is drawn at the native resolution: DrvMixBitmap has its pens and DrvTextMap
// where it has pixels (the polygon priority bits stay in DrvPriMap, at the output resolution)
static void draw_text_layer_bitmap()
{
	memset(text_line_used, 0, sizeof(text_line_used));
	memset(DrvTextMap, 0, 640 * 480);

	update_text_rowscroll();
	const INT32 scroll_y = tilemapattr[1] & 0x3ff;
	const UINT8 *textram = DrvCGRAM + 0x1e000;

	for (INT32 y = 0; y < 480; y++)
	{
		const INT32 scroll_x = (y >= 4) ? rowscroll[y - 4] : rowscroll[0];
		const INT32 ty = (y + scroll_y) & 0x3ff;
		UINT16 *mix = DrvMixBitmap + y * 640;
		UINT8 *txt = DrvTextMap + y * 640;

		for (INT32 x = 0; x < 640; )
		{
			const INT32 tx = (x + scroll_x) & 0x3ff;
			const INT32 tile_index = (ty >> 4) * 64 + (tx >> 4);
			const UINT16 data = be_word(textram, tile_index);
			const INT32 code = data & 0x3ff;
			const INT32 color = text_palbase + ((data >> 12) << 4);
			const INT32 flipx = (data & 0x400) ? 0xf : 0;
			INT32 py = ty & 0xf;
			if (data & 0x800) py ^= 0xf;

			const UINT8 *row = DrvCGRAM + code * 0x80 + py * 8;
			const UINT32 v0 = be_dword(row, 0);
			const UINT32 v1 = be_dword(row, 1);

			INT32 px = tx & 0xf;
			INT32 count = 16 - px;
			if (x + count > 640) count = 640 - x;

			if ((v0 & v1) == 0xffffffff) { // all 16 pixels transparent (pen 0xf)
				x += count;
				continue;
			}

			text_line_used[y] = 1;

			for (INT32 n = 0; n < count; n++, px++, x++)
			{
				const INT32 k = (px ^ flipx);
				const UINT32 v = (k & 8) ? v1 : v0;
				const INT32 kk = k & 7;
				const INT32 shift = 28 - (kk * 4);
				const INT32 pix = (v >> shift) & 0xf;

				if (pix != 0xf)
				{
					mix[x] = color + pix;
					txt[x] = 1;
				}
			}
		}
	}
}

// hi-res: an output pixel is mixed with each native text pixel it covers (up to 2x2, the
// "sharp" filter) or the nearest one, and the results are blended by coverage
template <class T>
static inline UINT32 text_sample(const T &f, INT32 x, INT32 y, UINT32 dest)
{
	const INT32 o = HiresMapY[y] * 640 + HiresMapX[x];
	const INT32 wx = HiresWX[x];
	const INT32 wy = HiresWY[y];

	UINT32 c = f(o, dest);
	if (wx == 256 && wy == 256) return c;

	INT32 w[4] = { wx * wy, (256 - wx) * wy, wx * (256 - wy), (256 - wx) * (256 - wy) };
	const INT32 off[4] = { 0, 1, 640, 641 };
	INT32 r = 0, g = 0, b = 0;

	for (INT32 i = 0; i < 4; i++)
	{
		if (w[i] == 0) continue;
		if (i) c = f(o + off[i], dest);
		r += ((c >> 16) & 0xff) * w[i];
		g += ((c >> 8) & 0xff) * w[i];
		b += (c & 0xff) * w[i];
	}

	return RGB_MAKE((r + 0x8000) >> 16, (g + 0x8000) >> 16, (b + 0x8000) >> 16);
}

static inline INT32 text_rows_used(INT32 y)
{
	const INT32 sy = HiresMapY[y];
	return text_line_used[sy] || (HiresWY[y] != 256 && text_line_used[sy + 1]);
}

struct s22_text_pixel
{
	const UINT32 *pens;
	INT32 shadow_enabled;
	const INT32 (*rgb_mix)[3];

	inline UINT32 operator()(INT32 o, UINT32 pixel) const
	{
		if (!DrvTextMap[o]) return pixel;

		// apply shadow
		UINT8 pen = DrvMixBitmap[o];
		if (shadow_enabled && pen >= 0xfc && pen <= 0xfe)
		{
			INT32 r, g, b;
			RGB_SPLIT(pixel, r, g, b);
			RGB_SCALE(r, g, b, rgb_mix[pen - 0xfc][0], rgb_mix[pen - 0xfc][1], rgb_mix[pen - 0xfc][2]);
			return RGB_MAKE(r, g, b);
		}

		return pens[DrvMixBitmap[o] & 0x7fff];
	}
};

static void namcos22_mix_text_layer(INT32 y0, INT32 y1)
{
	const UINT8 *rlut = DrvGammaPROM + 0x000;
	const UINT8 *glut = DrvGammaPROM + 0x100;
	const UINT8 *blut = DrvGammaPROM + 0x200;

	// prepare fader and shadow factor
	const INT32 fade_enabled = (screen_fade_r != 0x100 || screen_fade_g != 0x100 || screen_fade_b != 0x100);
	const UINT32 fade_r_add = (screen_fade_r > 0x100) ? (1 << 16) : 0;
	const UINT32 fade_g_add = (screen_fade_g > 0x100) ? (1 << 8) : 0;
	const UINT32 fade_b_add = (screen_fade_b > 0x100) ? 1 : 0;
	const INT32 fade_white = fade_r_add || fade_g_add || fade_b_add;

	INT32 rgb_mix[3][3];
	for (INT32 i = 0; i < 3; i++)
		for (INT32 j = 0; j < 3; j++)
			rgb_mix[i][j] = be_byte(DrvMixerRAM, 0x08 + i * 3 + j);

	s22_text_pixel f;
	f.pens = DrvPalette;
	f.shadow_enabled = (mixer_flags >> 8) & 1;
	f.rgb_mix = rgb_mix;

	for (INT32 y = y0; y < y1; y++)
	{
		UINT32 *dest = DrvFrameBuf + y * render_w;
		const UINT8 *pri = DrvPriMap + y * render_w;
		const INT32 has_text = text_rows_used(y);

		for (INT32 x = 0; x < render_w; x++)
		{
			UINT32 pixel = dest[x];

			// the text layer shows where no polygon is over it
			if (has_text && !(pri[x] & 1))
				pixel = text_sample(f, x, y, pixel);

			// apply global fade
			if (fade_enabled)
			{
				if (fade_white)
				{
					// need to make sure that blacks can scale up
					if (!(pixel & 0xff0000)) pixel += fade_r_add;
					if (!(pixel & 0x00ff00)) pixel += fade_g_add;
					if (!(pixel & 0x0000ff)) pixel += fade_b_add;
				}
				INT32 r, g, b;
				RGB_SPLIT(pixel, r, g, b);
				RGB_SCALE(r, g, b, screen_fade_r, screen_fade_g, screen_fade_b);
				pixel = RGB_MAKE(r, g, b);
			}

			// apply gamma
			dest[x] = (rlut[(pixel >> 16) & 0xff] << 16) | (glut[(pixel >> 8) & 0xff] << 8) | blut[pixel & 0xff];
		}
	}
}

struct ss22_text_pixel
{
	const UINT32 *pens;
	INT32 prival;
	INT32 pri_poly;
	UINT8 alpha_check12, alpha_check13, alpha_mask, alpha_factor;
	INT32 spot_enabled, spot_fact, spot_palbase, spot_light;
	INT32 fade_enabled, fade_factor;

	inline UINT32 operator()(INT32 o, UINT32 pixel) const
	{
		// the text layer is under the polygons and sprites (bit 2), which set bits 0-1
		if ((pri_poly | (DrvTextMap[o] << 2)) != prival) return pixel;

		INT32 r, g, b;
		UINT8 pen;
		const UINT16 src = DrvMixBitmap[o];

		// spot light level, already applied to the polygons
		if (spot_light >= 0 && (src & 0xf0) == 0xf0) return pixel;

		if (spot_enabled)
		{
			// remap pen
			pen = DrvSpotRAM[((src << 2) | spot_palbase) & 0x3ff];
			if (pen < 0x80)
				RGB_SPLIT(pens[(pen | text_palbase) & 0x7fff], r, g, b);
			else if (prival != 6)
				return pixel;
		}
		else
		{
			RGB_SPLIT(pens[src & 0x7fff], r, g, b);
			pen = src;
		}

		// spot pen becomes brightness factor
		if (spot_enabled && pen >= 0x80)
		{
			RGB_SPLIT(pixel, r, g, b);
			UINT16 factor = (spot_fact * (pen & 0x7f)) >> 7;
			RGB_SCALE_IMM(r, g, b, 0x100 - factor);
		}
		else
		{
			if (fade_enabled)
			{
				RGB_BLEND(r, g, b, screen_fade_r, screen_fade_g, screen_fade_b, fade_factor);
			}

			if (alpha_factor && ((pen & 0xf) == alpha_mask || (pen >= alpha_check12 && pen <= alpha_check13)))
			{
				INT32 dr, dg, db;
				RGB_SPLIT(pixel, dr, dg, db);
				RGB_BLEND(r, g, b, dr, dg, db, 0xff - alpha_factor);
			}
		}

		return RGB_MAKE(r, g, b);
	}
};

static void namcos22s_mix_text_layer(INT32 prival, INT32 y0, INT32 y1)
{
	ss22_text_pixel f;
	f.pens = DrvPalette;
	f.prival = prival;

	// prepare alpha
	f.alpha_check12 = be_byte(DrvMixerRAM, 0x12);
	f.alpha_check13 = be_byte(DrvMixerRAM, 0x13);
	f.alpha_mask    = be_byte(DrvMixerRAM, 0x14) & 0xf;
	f.alpha_factor  = be_byte(DrvMixerRAM, 0x15);

	// prepare spot
	f.spot_enabled = (spotram_enable & 1) && (chipselect & 0xc000);
	f.spot_fact = (spot_factor < 0x100) ? 0 : spot_factor & 0xff;
	f.spot_palbase = text_palbase >> 8 & 3;
	f.spot_light = spot_light;

	// prepare fader
	f.fade_enabled = (mixer_flags & 2) && screen_fade_factor;
	f.fade_factor = 0xff - screen_fade_factor;

	for (INT32 y = y0; y < y1; y++)
	{
		if (!text_rows_used(y)) continue;

		UINT32 *dest = DrvFrameBuf + y * render_w;
		const UINT8 *pri = DrvPriMap + y * render_w;

		for (INT32 x = 0; x < render_w; x++)
		{
			// a pixel can't match without the text bit
			if ((pri[x] | 4) != prival) continue;

			f.pri_poly = pri[x];
			dest[x] = text_sample(f, x, y, dest[x]);
		}
	}
}

static void update_mixer()
{
	if (is_ss22)
	{
		poly_fade_r        = be_byte(DrvMixerRAM, 0x00);
		poly_fade_g        = be_byte(DrvMixerRAM, 0x01);
		poly_fade_b        = be_byte(DrvMixerRAM, 0x02);
		fog_r              = be_byte(DrvMixerRAM, 0x05);
		fog_g              = be_byte(DrvMixerRAM, 0x06);
		fog_b              = be_byte(DrvMixerRAM, 0x07);
		spot_factor        = be_byte(DrvMixerRAM, 0x0e) << 8 | be_byte(DrvMixerRAM, 0x0d);
		poly_alpha_color   = be_byte(DrvMixerRAM, 0x0f);
		poly_alpha_pen     = be_byte(DrvMixerRAM, 0x10);
		poly_alpha_factor  = be_byte(DrvMixerRAM, 0x11);
		screen_fade_r      = be_byte(DrvMixerRAM, 0x16);
		screen_fade_g      = be_byte(DrvMixerRAM, 0x17);
		screen_fade_b      = be_byte(DrvMixerRAM, 0x18);
		screen_fade_factor = be_byte(DrvMixerRAM, 0x19);
		mixer_flags        = be_byte(DrvMixerRAM, 0x1a);
		text_palbase       = be_byte(DrvMixerRAM, 0x1b) << 8 & 0x7f00;

		poly_fade_enabled = (be_dword(DrvMixerRAM, 0) & 0xffffff00) != 0xffffff00;
	}
	else
	{
		mixer_flags         = be_byte(DrvMixerRAM, 0x00) << 8 | be_byte(DrvMixerRAM, 0x01);
		bg_palbase          = be_byte(DrvMixerRAM, 0x04) << 8 & 0x7f00;
		text_palbase        = be_byte(DrvMixerRAM, 0x07) << 8 & 0x7f00;
		screen_fade_r       = be_byte(DrvMixerRAM, 0x11) << 8 | be_byte(DrvMixerRAM, 0x12); // 0x0100 = 1.0
		screen_fade_g       = be_byte(DrvMixerRAM, 0x13) << 8 | be_byte(DrvMixerRAM, 0x14);
		screen_fade_b       = be_byte(DrvMixerRAM, 0x15) << 8 | be_byte(DrvMixerRAM, 0x16);

		// raverace is the only game using multiple fog colors (city smog, cars under tunnels, brake disc in attract mode)
		fog_colormask       = be_dword(DrvMixerRAM, 0x84/4);

		// fog color per cz type
		for (INT32 i = 0; i < 4; i++)
		{
			fog_r_per_cztype[i] = be_byte(DrvMixerRAM, 0x0100 + i);
			fog_g_per_cztype[i] = be_byte(DrvMixerRAM, 0x0180 + i);
			fog_b_per_cztype[i] = be_byte(DrvMixerRAM, 0x0200 + i);
		}
	}
}

static void update_palette()
{
	for (INT32 i = 0; i < 0x8000; i++)
	{
		const INT32 r = be_byte(DrvPalRAM, i + 0x00000);
		const INT32 g = be_byte(DrvPalRAM, i + 0x08000);
		const INT32 b = be_byte(DrvPalRAM, i + 0x10000);
		DrvPalette[i] = (r << 16) | (g << 8) | b;
	}
}

static void recalc_czram()
{
	for (INT32 bank = 0; bank < 4; bank++)
	{
		if (cz_was_written[bank])
		{
			const INT32 reverse = (czattr[4] >> (bank * 4) & 2) ? 0xff : 0;
			INT32 small_val = 0x2000;
			INT32 small_offset = reverse;
			INT32 large_val = 0;
			INT32 large_offset = reverse ^ 0xff;
			INT32 prev = 0;

			for (INT32 i = 0; i < 0x100; i++)
			{
				const INT32 factor = i ^ reverse;
				const INT32 val = std::min<UINT16>(DrvBankedCZRAM[bank][factor], 0x2000);
				const INT32 start = prev;
				const INT32 end = val;

				if (i > 0)
				{
					// discard if compare function doesn't match
					if (start >= end)
						continue;

					// fill range
					for (INT32 j = start; j < end; j++)
						DrvRecalcCZRAM[bank][j] = factor;
				}

				// remember largest/smallest for later
				if (val < small_val)
				{
					small_val = val;
					small_offset = factor;
				}
				if (val > large_val)
				{
					large_val = val;
					large_offset = factor;
				}

				prev = val;
			}

			// fill possible leftover ranges
			for (INT32 j = 0; j < small_val; j++)
				DrvRecalcCZRAM[bank][j] = small_offset;
			for (INT32 j = large_val; j < 0x2000; j++)
				DrvRecalcCZRAM[bank][j] = large_offset;

			cz_was_written[bank] = 0;
		}
	}
}

// per frame, for the bands
static UINT32 frame_bg;
static INT32 frame_layer;
static UINT32 frame_gamma[3][256];

static void frame_band_clear(INT32 y0, INT32 y1)
{
	const INT32 o = y0 * render_w;
	const INT32 n = (y1 - y0) * render_w;

	memset(DrvPriMap + o, 0, n);
	for (INT32 i = 0; i < n; i++)
		DrvFrameBuf[o + i] = frame_bg;
}

static void ss22_frame_band(INT32 y0, INT32 y1)
{
	frame_band_clear(y0, y1);

	if (frame_layer & 4) namcos22s_mix_text_layer(4, y0, y1);
	draw_list_band(y0, y1);
	if (frame_layer & 4) namcos22s_mix_text_layer(6, y0, y1);

	// apply gamma
	UINT32 *p = DrvFrameBuf + y0 * render_w;
	for (INT32 i = 0; i < (y1 - y0) * render_w; i++)
	{
		const UINT32 rgb = p[i];
		p[i] = frame_gamma[0][(rgb >> 16) & 0xff] | frame_gamma[1][(rgb >> 8) & 0xff] | frame_gamma[2][rgb & 0xff];
	}
}

static void s22_frame_band(INT32 y0, INT32 y1)
{
	frame_band_clear(y0, y1);
	draw_list_band(y0, y1);
	namcos22_mix_text_layer(y0, y1);
}

static void screen_update_namcos22s()
{
	render_frame_active();
	update_mixer();
	update_palette();
	recalc_czram();
	draw_cmd_count = 0;

	// background color
	INT32 r = be_byte(DrvMixerRAM, 0x08);
	INT32 g = be_byte(DrvMixerRAM, 0x09);
	INT32 b = be_byte(DrvMixerRAM, 0x0a);
	if ((mixer_flags & 1) && screen_fade_factor)
	{
		RGB_BLEND(r, g, b, screen_fade_r, screen_fade_g, screen_fade_b, 0xff - screen_fade_factor);
	}
	frame_bg = RGB_MAKE(r, g, b);

	for (INT32 i = 0; i < 256; i++)
	{
		frame_gamma[0][i] = be_byte(DrvMixerRAM, 0x100 + i) << 16;
		frame_gamma[1][i] = be_byte(DrvMixerRAM, 0x200 + i) << 8;
		frame_gamma[2][i] = be_byte(DrvMixerRAM, 0x300 + i);
	}

	// layers
	frame_layer = be_byte(DrvMixerRAM, 0x1f);

	// spot light without spotram (alpines highscore entry): spot_factor is on, but spotram isn't,
	// so the text layer's palette f pixels darken the polygons below them (see the poly renderer)
	const INT32 spot_enabled = (spotram_enable & 1) && (chipselect & 0xc000);
	spot_light = (spot_factor >= 0x100 && !spot_enabled && (frame_layer & 4)) ? (spot_factor & 0xff) : -1;

	if (frame_layer & 4) draw_text_layer_bitmap();
	if (frame_layer & 2) draw_sprites();
	if (frame_layer & 1) draw_polygons();
	render_scene();

	run_bands(ss22_frame_band);
}

static void screen_update_namcos22()
{
	render_frame_active();
	update_mixer();
	update_palette();
	draw_cmd_count = 0;

	// background color
	frame_bg = DrvPalette[bg_palbase | 0xff];

	// layers
	draw_polygons();
	render_scene();
	draw_text_layer_bitmap();

	run_bands(s22_frame_band);
}

static void draw_band(INT32 y0, INT32 y1)
{
	// the frame buffer is 0x00rrggbb, copy it straight over when the output format matches
	const INT32 direct = (nBurnBpp == 4 && BurnHighCol(0x12, 0x34, 0x56, 0) == 0x123456);

	for (INT32 y = y0; y < y1; y++)
	{
		const UINT32 *src = DrvFrameBuf + y * render_w;
		UINT8 *dst = pBurnDraw + y * nBurnPitch;

		if (direct)
		{
			memcpy(dst, src, render_w * sizeof(UINT32));
			continue;
		}

		switch (nBurnBpp)
		{
			case 4:
				for (INT32 x = 0; x < render_w; x++)
					((UINT32*)dst)[x] = BurnHighCol((src[x] >> 16) & 0xff, (src[x] >> 8) & 0xff, src[x] & 0xff, 0);
				break;

			case 3:
				for (INT32 x = 0; x < render_w; x++) {
					UINT32 c = BurnHighCol((src[x] >> 16) & 0xff, (src[x] >> 8) & 0xff, src[x] & 0xff, 0);
					dst[x * 3 + 0] = c & 0xff;
					dst[x * 3 + 1] = (c >> 8) & 0xff;
					dst[x * 3 + 2] = (c >> 16) & 0xff;
				}
				break;

			default:
				for (INT32 x = 0; x < render_w; x++)
					((UINT16*)dst)[x] = BurnHighCol((src[x] >> 16) & 0xff, (src[x] >> 8) & 0xff, src[x] & 0xff, 0);
				break;
		}
	}
}

static INT32 DrvDraw()
{
	if (pBurnDraw == NULL) return 0;

	run_bands(draw_band);

	if (has_gun) BurnGunDrawTargets();

	return 0;
}


// inputs

static UINT8 DrvTest = 0;

#define A(a, b, c, d) { a, b, (UINT8*)(c), d }

#define S22_COIN_INPUTS \
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 12,	"p1 coin"	}, \
	{"P2 Coin",			BIT_DIGITAL,	DrvJoy1 + 9,	"p2 coin"	},

#define S22_SYSTEM_INPUTS \
	{"Service",			BIT_DIGITAL,	DrvJoy1 + 11,	"service"	}, \
	{"Service Mode",	BIT_DIGITAL,	&DrvTest,		"diag"		}, \
	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		}, \
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		}, \
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		}, \
	{"Dip C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"		},

#define SS22_COIN_INPUTS \
	{"P1 Coin",			BIT_DIGITAL,	DrvJoy1 + 0,	"p1 coin"	},

#define SS22_SYSTEM_INPUTS \
	{"Service",			BIT_DIGITAL,	DrvJoy1 + 2,	"service"	}, \
	{"Service Mode",	BIT_DIGITAL,	&DrvTest,		"diag"		}, \
	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		}, \
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		}, \
	{"Dip C",			BIT_DIPSWITCH,	DrvDips + 2,	"dip"		},

static struct BurnInputInfo RidgeracInputList[] = {
	S22_COIN_INPUTS
	A("P1 Steering",	BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Accelerator",	BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 fire 1"	),
	A("P1 Brake",		BIT_ANALOG_REL,	&DrvAnalogPort2,"p1 fire 2"	),
	{"P1 Shift Down",	BIT_DIGITAL,	DrvJoy1 + 0,	"p1 up"		},
	{"P1 Shift Up",		BIT_DIGITAL,	DrvJoy1 + 1,	"p1 down"	},
	{"P1 Shift Left",	BIT_DIGITAL,	DrvJoy1 + 2,	"p1 left"	},
	{"P1 Shift Right",	BIT_DIGITAL,	DrvJoy1 + 3,	"p1 right"	},
	{"P1 Clutch",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 3"	},
	S22_SYSTEM_INPUTS
};

STDINPUTINFO(Ridgerac)

static struct BurnInputInfo RaveraceInputList[] = {
	S22_COIN_INPUTS
	A("P1 Steering",	BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Accelerator",	BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 fire 1"	),
	A("P1 Brake",		BIT_ANALOG_REL,	&DrvAnalogPort2,"p1 fire 2"	),
	{"P1 Shift Down",	BIT_DIGITAL,	DrvJoy1 + 0,	"p1 up"		},
	{"P1 Shift Up",		BIT_DIGITAL,	DrvJoy1 + 1,	"p1 down"	},
	{"P1 Shift Left",	BIT_DIGITAL,	DrvJoy1 + 2,	"p1 left"	},
	{"P1 Shift Right",	BIT_DIGITAL,	DrvJoy1 + 3,	"p1 right"	},
	{"P1 Clutch",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 3"	},
	{"P1 View Change",	BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 4"	},
	S22_SYSTEM_INPUTS
};

STDINPUTINFO(Raverace)

static struct BurnInputInfo AcedriveInputList[] = {
	S22_COIN_INPUTS
	A("P1 Steering",	BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Accelerator",	BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 fire 1"	),
	A("P1 Brake",		BIT_ANALOG_REL,	&DrvAnalogPort2,"p1 fire 2"	),
	{"P1 Shift Down",	BIT_DIGITAL,	DrvJoy1 + 0,	"p1 up"		},
	{"P1 Shift Up",		BIT_DIGITAL,	DrvJoy1 + 1,	"p1 down"	},
	{"P1 View Change",	BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 3"	},
	{"P1 Motion-Stop",	BIT_DIGITAL,	DrvJoy1 + 15,	"p1 fire 4"	},
	S22_SYSTEM_INPUTS
};

STDINPUTINFO(Acedrive)

static struct BurnInputInfo CybrcommInputList[] = {
	S22_COIN_INPUTS
	A("P1 Left Stick X",BIT_ANALOG_REL,	&DrvAnalogPort3,"p1 x-axis"	),
	A("P1 Left Stick Y",BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 y-axis"	),
	A("P1 Right Stick X",BIT_ANALOG_REL,&DrvAnalogPort2,"p1 rx-axis"),
	A("P1 Right Stick Y",BIT_ANALOG_REL,&DrvAnalogPort0,"p1 ry-axis"),
	{"P1 Gun Trigger",	BIT_DIGITAL,	DrvJoy1 + 0,	"p1 fire 1"	},
	{"P1 Missile",		BIT_DIGITAL,	DrvJoy1 + 1,	"p1 fire 2"	},
	{"P1 View Change",	BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 3"	},
	S22_SYSTEM_INPUTS
};

STDINPUTINFO(Cybrcomm)

static struct BurnInputInfo AlpinerInputList[] = {
	SS22_COIN_INPUTS
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 start"	},
	{"P1 Left Select",	BIT_DIGITAL,	DrvJoy1 + 5,	"p1 left"	},
	{"P1 Right Select",	BIT_DIGITAL,	DrvJoy1 + 6,	"p1 right"	},
	A("P1 Steps Swing",	BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Steps Edge",	BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 rx-axis"),
	SS22_SYSTEM_INPUTS
};

STDINPUTINFO(Alpiner)

static struct BurnInputInfo Airco22InputList[] = {
	SS22_COIN_INPUTS
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 6,	"p1 start"	},
	A("P1 Stick X",		BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Stick Y",		BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 y-axis"	),
	A("P1 Throttle",	BIT_ANALOG_REL,	&DrvAnalogPort2,"p1 ry-axis"),
	{"P1 Gun Trigger",	BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 1"	},
	{"P1 Missile",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 2"	},
	SS22_SYSTEM_INPUTS
};

STDINPUTINFO(Airco22)

static struct BurnInputInfo CybrcyccInputList[] = {
	SS22_COIN_INPUTS
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 start"	},
	A("P1 Bike Bank",	BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Accelerator",	BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 fire 1"	),
	A("P1 Brake",		BIT_ANALOG_REL,	&DrvAnalogPort2,"p1 fire 2"	),
	SS22_SYSTEM_INPUTS
};

STDINPUTINFO(Cybrcycc)

static struct BurnInputInfo DirtdashInputList[] = {
	SS22_COIN_INPUTS
	A("P1 Steering",	BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Accelerator",	BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 fire 1"	),
	A("P1 Brake",		BIT_ANALOG_REL,	&DrvAnalogPort2,"p1 fire 2"	),
	{"P1 View Change",	BIT_DIGITAL,	DrvJoy1 + 4,	"p1 fire 3"	},
	{"P1 Shift Up",		BIT_DIGITAL,	DrvJoy1 + 5,	"p1 down"	},
	{"P1 Shift Down",	BIT_DIGITAL,	DrvJoy1 + 6,	"p1 up"		},
	{"P1 Motion-Stop",	BIT_DIGITAL,	DrvJoy1 + 7,	"p1 fire 4"	},
	SS22_SYSTEM_INPUTS
};

STDINPUTINFO(Dirtdash)

static struct BurnInputInfo TokyowarInputList[] = {
	SS22_COIN_INPUTS
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 start"	},
	A("P1 Steering",	BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Forward",		BIT_ANALOG_REL,	&DrvAnalogPort2,"p1 fire 1"	),
	A("P1 Backward",	BIT_ANALOG_REL,	&DrvAnalogPort3,"p1 fire 2"	),
	{"P1 Right Trigger",BIT_DIGITAL,	DrvJoy1 + 5,	"p1 fire 3"	},
	{"P1 Left Trigger",	BIT_DIGITAL,	DrvJoy1 + 6,	"p1 fire 4"	},
	SS22_SYSTEM_INPUTS
};

STDINPUTINFO(Tokyowar)

static struct BurnInputInfo AquajetInputList[] = {
	SS22_COIN_INPUTS
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 4,	"p1 start"	},
	A("P1 Steering",	BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Accelerator",	BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 fire 1"	),
	A("P1 Control Arm",	BIT_ANALOG_REL,	&DrvAnalogPort2,"p1 y-axis"	),
	SS22_SYSTEM_INPUTS
};

STDINPUTINFO(Aquajet)

static struct BurnInputInfo AdillorInputList[] = {
	SS22_COIN_INPUTS
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 8,	"p1 start"	},
	A("P1 Trackball X",	BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Trackball Y",	BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 y-axis"	),
	SS22_SYSTEM_INPUTS
};

STDINPUTINFO(Adillor)

static struct BurnInputInfo PropcyclInputList[] = {
	SS22_COIN_INPUTS
	{"P1 Start",		BIT_DIGITAL,	DrvJoy1 + 8,	"p1 start"	},
	A("P1 Stick X",		BIT_ANALOG_REL,	&DrvAnalogPort0,"p1 x-axis"	),
	A("P1 Stick Y",		BIT_ANALOG_REL,	&DrvAnalogPort1,"p1 y-axis"	),
	A("P1 Cycle Pedal",	BIT_ANALOG_REL,	&DrvAnalogPort2,"p1 ry-axis"),
	SS22_SYSTEM_INPUTS
};

STDINPUTINFO(Propcycl)

static struct BurnInputInfo TimecrisInputList[] = {
	SS22_COIN_INPUTS
	A("P1 Gun X",		BIT_ANALOG_REL,	&DrvAnalogPort0,"mouse x-axis"	),
	A("P1 Gun Y",		BIT_ANALOG_REL,	&DrvAnalogPort1,"mouse y-axis"	),
	{"P1 Trigger",		BIT_DIGITAL,	DrvJoy1 + 4,	"mouse button 1"},
	{"P1 Foot Pedal",	BIT_DIGITAL,	DrvJoy1 + 5,	"mouse button 2"},
	SS22_SYSTEM_INPUTS
};

STDINPUTINFO(Timecris)

#undef A

// dips: Dip A = SW2 (s22) / SW4 (ss22), Dip B = SW3 (s22), Dip C = cabinet config

// fake dips in Dip C, read at start (see DrvInit)
#define RESOLUTION_DIPS(dipval) \
	{0     , 0xfd, 0   , 5   , "Resolution"			}, \
	{dipval, 0x01, 0x70, 0x00, "Original"			}, \
	{dipval, 0x01, 0x70, 0x10, "720p"				}, \
	{dipval, 0x01, 0x70, 0x20, "1080p"				}, \
	{dipval, 0x01, 0x70, 0x30, "1440p"				}, \
	{dipval, 0x01, 0x70, 0x40, "2160p"				}, \
	{0     , 0xfd, 0   , 2   , "Hi-res 2D scaling"	}, \
	{dipval, 0x82, 0x80, 0x00, "Sharp (filtered)"	}, \
	{dipval, 0x00, 0x70, 0x00, NULL					}, \
	{dipval, 0x82, 0x80, 0x80, "Nearest"			}, \
	{dipval, 0x00, 0x70, 0x00, NULL					},

static struct BurnDIPInfo RidgeracDIPList[]=
{
	DIP_OFFSET(0x0d)
	{0x00, 0xff, 0xff, 0xff, NULL				},
	{0x01, 0xff, 0xff, 0xff, NULL				},
	{0x02, 0xff, 0xff, 0x00, NULL				},

	{0   , 0xfe, 0   ,    2, "Test Mode"		},
	{0x00, 0x01, 0x01, 0x01, "Off"				},
	{0x00, 0x01, 0x01, 0x00, "On"				},

	{0   , 0xfe, 0   ,    2, "Cabinet"			},
	{0x02, 0x01, 0x01, 0x00, "Standard"			},
	{0x02, 0x01, 0x01, 0x01, "Deluxe"			},

	RESOLUTION_DIPS(0x02)
};

STDDIPINFO(Ridgerac)

static struct BurnDIPInfo Ridgera2DIPList[]=
{
	DIP_OFFSET(0x0d)
	{0x00, 0xff, 0xff, 0xff, NULL				},
	{0x01, 0xff, 0xff, 0xff, NULL				},
	{0x02, 0xff, 0xff, 0x02, NULL				},

	{0   , 0xfe, 0   ,    2, "Test Mode"		},
	{0x00, 0x01, 0x01, 0x01, "Off"				},
	{0x00, 0x01, 0x01, 0x00, "On"				},

	{0   , 0xfe, 0   ,    2, "Test Mode 2"		},
	{0x01, 0x01, 0x80, 0x80, "Off"				},
	{0x01, 0x01, 0x80, 0x00, "On"				},

	{0   , 0xfe, 0   ,    4, "Cabinet"			},
	{0x02, 0x01, 0x03, 0x00, "50 Inch"			},
	{0x02, 0x01, 0x03, 0x01, "Twin"				},
	{0x02, 0x01, 0x03, 0x02, "Standard"			},
	{0x02, 0x01, 0x03, 0x03, "Deluxe"			},

	RESOLUTION_DIPS(0x02)
};

STDDIPINFO(Ridgera2)

static struct BurnDIPInfo RaveraceDIPList[]=
{
	DIP_OFFSET(0x0e)
	{0x00, 0xff, 0xff, 0xff, NULL				},
	{0x01, 0xff, 0xff, 0xff, NULL				},
	{0x02, 0xff, 0xff, 0x02, NULL				},

	{0   , 0xfe, 0   ,    2, "Test Mode"		},
	{0x00, 0x01, 0x01, 0x01, "Off"				},
	{0x00, 0x01, 0x01, 0x00, "On"				},

	{0   , 0xfe, 0   ,    4, "Cabinet"			},
	{0x02, 0x01, 0x03, 0x00, "50 Inch"			},
	{0x02, 0x01, 0x03, 0x01, "Twin"				},
	{0x02, 0x01, 0x03, 0x02, "Standard"			},
	{0x02, 0x01, 0x03, 0x03, "Deluxe"			},

	RESOLUTION_DIPS(0x02)
};

STDDIPINFO(Raverace)

static struct BurnDIPInfo AcedriveDIPList[]=
{
	DIP_OFFSET(0x0c)
	{0x00, 0xff, 0xff, 0xff, NULL				},
	{0x01, 0xff, 0xff, 0xff, NULL				},
	{0x02, 0xff, 0xff, 0x00, NULL				},

	{0   , 0xfe, 0   ,    2, "Test Mode? (SW3:7)"	},
	{0x01, 0x01, 0x40, 0x40, "Off"				},
	{0x01, 0x01, 0x40, 0x00, "On"				},

	{0   , 0xfe, 0   ,    2, "Test Mode? (SW3:8)"	},
	{0x01, 0x01, 0x80, 0x80, "Off"				},
	{0x01, 0x01, 0x80, 0x00, "On"				},

	RESOLUTION_DIPS(0x02)
};

STDDIPINFO(Acedrive)

static struct BurnDIPInfo CybrcommDIPList[]=
{
	DIP_OFFSET(0x0c)
	{0x00, 0xff, 0xff, 0xff, NULL				},
	{0x01, 0xff, 0xff, 0xff, NULL				},
	{0x02, 0xff, 0xff, 0x00, NULL				},

	RESOLUTION_DIPS(0x02)
};

STDDIPINFO(Cybrcomm)

#define SS22_DIP_DEFAULTS \
	{0x00, 0xff, 0xff, 0xff, NULL				},

static struct BurnDIPInfo SS22TestDIPList[]=
{
	{0x01, 0xff, 0xff, 0x00, NULL				},

	{0   , 0xfe, 0   ,    2, "Test Mode"		},
	{0x00, 0x01, 0x01, 0x01, "Off"				},
	{0x00, 0x01, 0x01, 0x00, "On"				},

	RESOLUTION_DIPS(0x01)
};

static struct BurnDIPInfo SS22Test8DIPList[]=
{
	{0x01, 0xff, 0xff, 0x00, NULL				},

	{0   , 0xfe, 0   ,    2, "Test Mode"		},
	{0x00, 0x01, 0x80, 0x80, "Off"				},
	{0x00, 0x01, 0x80, 0x00, "On"				},

	RESOLUTION_DIPS(0x01)
};

static struct BurnDIPInfo DirtdashCabDIPList[]=
{
	{0x01, 0xff, 0xff, 0x01, NULL				},	// deluxe: motion seat valves (used for the rumble)

	{0   , 0xfe, 0   ,    2, "Cabinet"			},
	{0x01, 0x01, 0x01, 0x00, "Standard"			},
	{0x01, 0x01, 0x01, 0x01, "Deluxe"			},

	RESOLUTION_DIPS(0x01)
};

static struct BurnDIPInfo TokyowarCabDIPList[]=
{
	{0x01, 0xff, 0xff, 0x00, NULL				},

	{0   , 0xfe, 0   ,    2, "Cabinet"			},
	{0x01, 0x01, 0x01, 0x00, "Standard"			},
	{0x01, 0x01, 0x01, 0x01, "Deluxe"			},

	RESOLUTION_DIPS(0x01)
};

static struct BurnDIPInfo AdillorCabDIPList[]=
{
	{0x01, 0xff, 0xff, 0x01, NULL				},

	{0   , 0xfe, 0   ,    2, "Trackball Orientation"	},
	{0x01, 0x01, 0x01, 0x00, "Direct"			},
	{0x01, 0x01, 0x01, 0x01, "Natural"			},

	RESOLUTION_DIPS(0x01)
};

static struct BurnDIPInfo AlpinerOffsetDIPList[]=
{
	DIP_OFFSET(0x09)
	SS22_DIP_DEFAULTS
};

static struct BurnDIPInfo Airco22OffsetDIPList[]=
{
	DIP_OFFSET(0x0a)
	SS22_DIP_DEFAULTS
};

static struct BurnDIPInfo CybrcyccOffsetDIPList[]=
{
	DIP_OFFSET(0x08)
	SS22_DIP_DEFAULTS
};

static struct BurnDIPInfo DirtdashOffsetDIPList[]=
{
	DIP_OFFSET(0x0b)
	SS22_DIP_DEFAULTS
};

static struct BurnDIPInfo TokyowarOffsetDIPList[]=
{
	DIP_OFFSET(0x0a)
	SS22_DIP_DEFAULTS
};

static struct BurnDIPInfo AquajetOffsetDIPList[]=
{
	DIP_OFFSET(0x08)
	SS22_DIP_DEFAULTS
};

static struct BurnDIPInfo AdillorOffsetDIPList[]=
{
	DIP_OFFSET(0x07)
	SS22_DIP_DEFAULTS
};

static struct BurnDIPInfo PropcyclOffsetDIPList[]=
{
	DIP_OFFSET(0x08)
	SS22_DIP_DEFAULTS
};

static struct BurnDIPInfo TimecrisOffsetDIPList[]=
{
	DIP_OFFSET(0x08)
	SS22_DIP_DEFAULTS
};

STDDIPINFOEXT(Alpiner,	AlpinerOffset, SS22Test)
STDDIPINFOEXT(Airco22,	Airco22Offset, SS22Test)
STDDIPINFOEXT(Cybrcycc,	CybrcyccOffset, SS22Test)
STDDIPINFOEXT(Dirtdash,	DirtdashOffset, DirtdashCab)
STDDIPINFOEXT(Tokyowar,	TokyowarOffset, TokyowarCab)
STDDIPINFOEXT(Aquajet,	AquajetOffset, SS22Test)
STDDIPINFOEXT(Adillor,	AdillorOffset, AdillorCab)
STDDIPINFOEXT(Propcycl,	PropcyclOffset, SS22Test)
STDDIPINFOEXT(Timecris,	TimecrisOffset, SS22Test8)

extern bool bBurnGunPositionalMode;

// a stick or mouse move covers as much of the screen at a higher resolution
static INT16 gun_move(INT16 v)
{
	if (!hires_mode || bBurnGunPositionalMode) return v;

	const INT32 m = (INT32)(v * hires_scale);
	return (m > 0x7fff) ? 0x7fff : (m < -0x8000) ? -0x8000 : m;
}

static UINT16 scale_axis(INT16 val, INT32 reversed, INT32 minv, INT32 maxv)
{
	UINT8 a = ProcessAnalog(val, reversed, INPUT_DEADZONE, 0x00, 0xff);
	return minv + (a * (maxv - minv)) / 0xff;
}

static UINT16 scale_pedal(INT16 val, INT32 minv, INT32 maxv)
{
	UINT8 a = ProcessAnalog(val, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
	return minv + (a * (maxv - minv)) / 0xff;
}

static UINT16 get_ss22_inputs()
{
	UINT16 in = DrvInputs[0];

	switch (gametype)
	{
		case NAMCOS22_ALPINE_RACER:
		case NAMCOS22_ALPINE_RACER_2:
		case NAMCOS22_ALPINE_SURFER:
			in &= ~0x0180;
			in |= (motor_status & 1) ? 0x80 : 0;
			in |= (motor_status & 2) ? 0x100 : 0;
		break;
	}

	return in;
}

static void make_inputs()
{
	DrvInputs[0] = 0xffff;

	for (INT32 i = 0; i < 16; i++) {
		DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
	}

	UINT8 test = DrvTest;
	service.Toggle(test);
	if (test) {
		DrvInputs[0] &= ~(is_ss22 ? 0x0008 : 0x0400);
	}

	memset (DrvAdc, 0, sizeof(DrvAdc));

	switch (gametype)
	{
		case NAMCOS22_RIDGE_RACER:
		case NAMCOS22_RIDGE_RACER2:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 0, 0x280, 0xd80);
			DrvAdc[1] = scale_pedal(DrvAnalogPort1, 0, 0x610);
			DrvAdc[2] = scale_pedal(DrvAnalogPort2, 0, 0x610);
			if (gametype == NAMCOS22_RIDGE_RACER) {
				DrvInputs[0] = (DrvInputs[0] & ~0x0100) | ((DrvDips[2] & 1) << 8);
			} else {
				DrvInputs[0] = (DrvInputs[0] & ~0x2100) | ((DrvDips[2] & 1) << 8) | ((DrvDips[2] & 2) << 12);
			}
		break;

		case NAMCOS22_RAVE_RACER:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 0, 0x280, 0xd80);
			DrvAdc[1] = scale_pedal(DrvAnalogPort1, 0, 0x610);
			DrvAdc[2] = scale_pedal(DrvAnalogPort2, 0, 0x610);
			DrvInputs[0] = (DrvInputs[0] & ~0x2100) | ((DrvDips[2] & 1) << 8) | ((DrvDips[2] & 2) << 12);
		break;

		case NAMCOS22_ACE_DRIVER:
		case NAMCOS22_VICTORY_LAP:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 0, 0x200, 0xe00);
			DrvAdc[1] = scale_pedal(DrvAnalogPort1, 0, 0x480);
			DrvAdc[2] = scale_pedal(DrvAnalogPort2, 0, 0x240);
		break;

		case NAMCOS22_CYBER_COMMANDO:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 0, 0x47, 0xb7);
			DrvAdc[1] = scale_axis(DrvAnalogPort1, 0, 0x47, 0xb7);
			DrvAdc[2] = scale_axis(DrvAnalogPort2, 0, 0x47, 0xb7);
			DrvAdc[3] = scale_axis(DrvAnalogPort3, 0, 0x47, 0xb7);
		break;

		case NAMCOS22_ALPINE_RACER:
		case NAMCOS22_ALPINE_RACER_2:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 0, 0x080, 0x380);
			DrvAdc[1] = scale_axis(DrvAnalogPort1, 0, 0x080, 0x380);
		break;

		case NAMCOS22_ALPINE_SURFER:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 1, 0x080, 0x380);
			DrvAdc[1] = scale_axis(DrvAnalogPort1, 0, 0x080, 0x380);
		break;

		case NAMCOS22_AIR_COMBAT22:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 0, 0x100, 0x300);
			DrvAdc[1] = scale_axis(DrvAnalogPort1, 0, 0x100, 0x300);
			DrvAdc[2] = scale_axis(DrvAnalogPort2, 0, 0x100, 0x300);
		break;

		case NAMCOS22_CYBER_CYCLES:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 0, 0x004, 0x3fc);
			DrvAdc[1] = scale_pedal(DrvAnalogPort1, 0, 0x300);
			DrvAdc[2] = scale_pedal(DrvAnalogPort2, 0, 0x100);
		break;

		case NAMCOS22_DIRT_DASH:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 0, 0x001, 0x3ff);
			DrvAdc[1] = scale_pedal(DrvAnalogPort1, 0, 0x140);
			DrvAdc[2] = scale_pedal(DrvAnalogPort2, 0, 0x100);
			DrvInputs[0] = (DrvInputs[0] & ~0x0200) | ((DrvDips[2] & 1) << 9);
		break;

		case NAMCOS22_TOKYO_WARS:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 0, 0x100, 0x300);
			DrvAdc[2] = scale_pedal(DrvAnalogPort2, 0, 0x100);
			DrvAdc[3] = scale_pedal(DrvAnalogPort3, 0, 0x100);
			DrvInputs[0] = (DrvInputs[0] & ~0x0080) | ((~DrvDips[2] & 1) << 7);
		break;

		case NAMCOS22_AQUA_JET:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 1, 0x000, 0x3f8);
			DrvAdc[1] = 0x1fc - (scale_pedal(DrvAnalogPort1, 0x0e0, 0x1fc) - 0x0e0);
			DrvAdc[2] = scale_axis(DrvAnalogPort2, 1, 0x000, 0x3f8);
		break;

		case NAMCOS22_PROP_CYCLE:
			DrvAdc[0] = scale_axis(DrvAnalogPort0, 1, 0x0bf, 0x33f);
			DrvAdc[1] = scale_axis(DrvAnalogPort1, 0, 0x0bf, 0x33f);
		break;

		case NAMCOS22_TIME_CRISIS:
		{
			BurnGunMakeInputs(0, gun_move(DrvAnalogPort0), gun_move(DrvAnalogPort1));
			INT32 gx = BurnGunReturnX(0);
			INT32 gy = BurnGunReturnY(0);
			timecris_gun_x = 68 + (gx * 626) / 0xff;
			timecris_gun_y = 43 + (gy * 241) / 0xff;
			if (gx == 0 || gx == 0xff || gy == 0 || gy == 0xff) {
				timecris_gun_x = timecris_gun_y = 0; // off-screen
			}
		}
		break;
	}
}


// system 22 i/o mcu hle

static void handle_coinage(UINT16 flags)
{
	UINT16 *share = (UINT16*)DrvShareRAM;
	const INT32 coin_state = ((flags & 0x1000) >> 12) | ((flags & 0x0200) >> 8);

	if ((~coin_state & 1) && (old_coin_state & 1))
		credits1++;

	if ((~coin_state & 2) && (old_coin_state & 2))
		credits2++;

	old_coin_state = coin_state;
	share[0x3a/2] = (credits1 << 8) | (credits2 & 0xff);
}

static void handle_driving_io()
{
	if (syscontrol[0x18] != 0)
	{
		UINT16 *share = (UINT16*)DrvShareRAM;
		const UINT16 flags = DrvInputs[0];
		UINT16 steer = DrvAdc[0];
		UINT16 gas = DrvAdc[1];
		UINT16 brake = DrvAdc[2];

		switch (gametype)
		{
			case NAMCOS22_RIDGE_RACER:
			case NAMCOS22_RIDGE_RACER2:
				steer += 0x160;
				gas += 884;
				brake += 809;
				break;

			case NAMCOS22_RAVE_RACER:
				steer += 32;
				gas += 992;
				brake += 3008;
				break;

			case NAMCOS22_ACE_DRIVER:
			case NAMCOS22_VICTORY_LAP:
				steer += 2048;
				gas += 992;
				brake += 3008;
				break;

			default:
				break;
		}

		share[0x030/2] = flags;
		share[0x032/2] = steer;
		share[0x034/2] = gas;
		share[0x036/2] = brake;
		handle_coinage(flags);
	}
}

static void handle_cybrcomm_io()
{
	if (syscontrol[0x18] != 0)
	{
		UINT16 *share = (UINT16*)DrvShareRAM;
		const UINT16 flags = DrvInputs[0];
		share[0x030/2] = flags;
		share[0x032/2] = DrvAdc[0] * 0x10;
		share[0x034/2] = DrvAdc[1] * 0x10;
		share[0x036/2] = DrvAdc[2] * 0x10;
		share[0x038/2] = DrvAdc[3] * 0x10;
		handle_coinage(flags);
	}
}


// timers (prop cycle pedal, armadillo racing trackball)

static void pulse_timer_fire(INT32 which)
{
	if (gametype == NAMCOS22_PROP_CYCLE)
	{
		M377SetIRQLine(M37710_LINE_TIMERA3OUT, pulse_param[which] ? 1 : 0);
		M377SetIRQLine(M37710_LINE_TIMERA3TICK, 1);
	}
	else if (gametype == NAMCOS22_ARMADILLO_RACING)
	{
		const INT32 param = pulse_param[which];
		M377SetIRQLine((param & 1) ? M37710_LINE_TIMERA2OUT : M37710_LINE_TIMERA3OUT, (param & 2) ? 1 : 0);
		M377SetIRQLine((param & 1) ? M37710_LINE_TIMERA2TICK : M37710_LINE_TIMERA3TICK, 1);
	}
}

static void pulse_timer_adjust(INT32 which, double period_usec, INT32 param)
{
	if (period_usec <= 0.0)
	{
		pulse_period[which] = 0.0;
		pulse_remaining[which] = 0.0;
		pulse_param[which] = param;
		return;
	}

	if (pulse_period[which] <= 0.0 || period_usec < pulse_remaining[which])
		pulse_remaining[which] = period_usec;

	pulse_period[which] = period_usec;
	pulse_param[which] = param;
}

static void pedal_update()
{
	const INT32 pedal = ProcessAnalog(DrvAnalogPort2, 0, INPUT_DEADZONE, 0x01, 0xff) - 0x80;

	if (pedal != 0)
	{
		const double base = 750;
		const double range = 100000;

		pulse_timer_adjust(0, base + range * (1.0 / abs(pedal)), pedal < 0);
	}
	else
	{
		pulse_timer_adjust(0, 0.0, 0);
	}
}

static void trackball_update()
{
	INT32 delta[2];
	delta[0] = (ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x00, 0xff) - 0x80) / 2;
	delta[1] = -(ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE, 0x00, 0xff) - 0x80) / 2;

	trackball_residual[0] += delta[0];
	trackball_residual[1] += delta[1];
	INT32 speed[2];
	for (INT32 i = 0; i < 2; i++) {
		speed[i] = std::min(std::max(trackball_residual[i], -0x7f), 0x7f);
		trackball_residual[i] -= speed[i];
	}

	double x = speed[0] / 127.0;
	double y = speed[1] / 127.0;

	// note that it is rotated by 45 degrees, so instead of axes like (+), they are like (x)
	if (DrvDips[2] & 1)
	{
		double const ox = x, oy = y;
		double const scale = 1.0 / sqrt(2.0);
		x = (ox - oy) * scale;
		y = (oy + ox) * scale;
	}

	double t[2];
	t[0] = fabs(y);
	t[1] = fabs(x);
	INT32 params[2] = { (y >= 0.0) ? 2 : 0, (x <= 0.0) ? 3 : 1 };

	const double base = 20;
	const double range = 1250;

	for (INT32 axis = 0; axis < 2; axis++)
	{
		if (t[axis] > (1.0 / range))
		{
			pulse_timer_adjust(axis, 1000000.0 / (base + range * t[axis]), params[axis]);
		}
		else
		{
			pulse_timer_adjust(axis, 0.0, axis);
		}
	}
}

static void pulse_timers_run(double usec)
{
	for (INT32 i = 0; i < 2; i++)
	{
		if (pulse_period[i] <= 0.0) continue;

		pulse_remaining[i] -= usec;
		while (pulse_remaining[i] <= 0.0)
		{
			pulse_timer_fire(i);
			pulse_remaining[i] += pulse_period[i];
		}
	}
}


// init / exit / reset

static INT32 DrvDoReset(INT32 clear_mem)
{
	if (clear_mem) {
		memset (AllRam, 0, RamEnd - AllRam);
	}

	memset(DrvPolyRAM, 0xcc, 0x20000);

	SekOpen(0);
	SekReset();
	if (gametype == NAMCOS22_ALPINE_SURFER) {
		alpines_bank = 0;
		SekMapMemory(Drv68KROM + 0x200000, 0x200000, 0x3fffff, MAP_ROM);
	}
	SekClose();

	for (INT32 i = 0; i < 2; i++) {
		tms32025Open(i);
		tms32025Reset();
		tms32025SetRESETLine(1);
		tms32025Close();
	}
	master_reset = slave_reset = 1;
	slave_simulation_active = 0;
	dsp_irq_enabled = 0;

	M377Open(0);
	M377Reset();
	M377Close();
	mcu_running = 0;

	c352_reset();

	memset(syscontrol, 0, sizeof(syscontrol));
	irq_state = 0;
	irq_enabled = 0;
	memset(irq_level_state, 0, sizeof(irq_level_state));

	dsp_master_bioz = 0;
	point_address = 0;
	point_data = 0;
	serial_slave_to_master_next = 0;
	serial_slave_to_master_current = 0;
	render_buf_size = 0;
	dsp_upload_state = 0;
	upload_dest_idx = 0;
	dspram_bank = 0;
	dspram16_latch = 0;
	pdp_render_done = 0;
	render_refresh = 0;
	pdp_frame = 0;
	pdp_base = 0;
	pdp_waiting = 0;
	pdp_wait_at = 0;
	pdp_table = 0;
	serial_timer = 0;

	keycus_rng = 0;
	frame_number = 0;
	current_scanline = 0;
	old_coin_state = 0;
	credits1 = credits2 = 0;

	memset(tilemapattr, 0, sizeof(tilemapattr));
	memset(rowscroll, 0, sizeof(rowscroll));
	lastrow = 0;
	rs_frame = 0;
	posirq_update();
	memset(czattr, 0, sizeof(czattr));
	for (INT32 i = 0; i < 4; i++) cz_was_written[i] = 1;
	spotram_enable = 0;
	spotram_address = 0;
	chipselect = 0;

	cz_adjust = 0;
	objectflags = 0;
	absolute_priority = 0;
	objectshift = 0;
	matrix3d_identity(viewmatrix);
	reflection = 0;
	cullflip = 0;
	LitSurfaceCount = LitSurfaceIndex = 0;

	mcu_iocontrol = 0;
	mcu_outdata = 0;
	mb87078_data = 0;
	mb87078_control = 0;
	for (INT32 i = 0; i < 4; i++) mb87078_latch[i] = 0x7f;
	mb87078_gain_recalc();

	motor_status = 2;
	motor_timer = 0;
	motor_timer_param = 0;

	for (INT32 i = 0; i < 2; i++) {
		pulse_period[i] = 0.0;
		pulse_remaining[i] = 0.0;
		pulse_param[i] = 0;
		trackball_residual[i] = 0;
	}
	pulse_timer_update = 0;

	scene_count = 0;
	scene_seq = 0;

	memset(nExtraCycles, 0, sizeof(nExtraCycles));

	BurnRecoilReset();
	BurnWheelFeedbackReset();
	wheel_speed_last = 0;
	output_feedback_last = 0;

	HiscoreReset();

	return 0;
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	Drv68KROM			= Next; Next += 0x800000;
	DrvMCUROM			= Next; Next += 0x080000;
	DrvMCUBios			= Next; Next += 0x004000;
	DrvDSPROM			= (UINT16*)Next; Next += 0x002000;
	Next += 0x1000; // guard
	DrvSprROM			= Next; Next += 0x1000000;
	Next += 0x1000; // guard
	DrvTexROM			= Next; Next += 0x1000000;
	DrvTexMap			= (UINT16*)Next; Next += 0x300000;
	DrvTexAttr			= Next; Next += 0x100000;
	DrvPointROM			= (INT32*)Next; Next += 0x800000;
	DrvSndROM			= Next; Next += 0x1000000;
	DrvGammaPROM		= Next; Next += 0x000300;
	DrvEEPROM			= Next; Next += 0x002000;

	texture_ayx_to_pixel = Next; Next += 0x001000;

	DrvPalette			= (UINT32*)Next; Next += 0x8000 * sizeof(UINT32);
	DrvFrameBuf			= (UINT32*)Next; Next += render_w * render_h * sizeof(UINT32);
	DrvPriMap			= Next; Next += render_w * render_h;
	DrvMixBitmap		= (UINT16*)Next; Next += 640 * 480 * sizeof(UINT16);
	DrvTextMap			= Next; Next += 640 * 480;

	AllRam				= Next;

	Drv68KRAM			= Next; Next += 0x040000;
	DrvSCIRAM			= Next; Next += 0x004000;
	DrvShareRAM			= Next; Next += 0x008000;
	DrvPolyRAM			= (UINT32*)Next; Next += 0x020000;
	DrvCZRAM			= Next; Next += 0x008000;
	DrvMixerRAM			= Next; Next += 0x008000;
	DrvPalRAM			= Next; Next += 0x018000;
	DrvCGRAM			= Next; Next += 0x020000;
	DrvSprRAM			= (UINT16*)Next; Next += 0x008000;
	DrvAttrRAM			= (UINT16*)Next; Next += 0x000c00;
	DrvVICSRAM			= (UINT16*)Next; Next += 0x010000;
	DrvVICSCtrl			= (UINT32*)Next; Next += 0x000080;
	DrvMasterExtRAM		= (UINT16*)Next; Next += 0x008000;
	DrvMasterRAM		= (UINT16*)Next; Next += 0x006000;
	DrvSlaveExtRAM		= (UINT16*)Next; Next += 0x004000;
	DrvPointRAM			= (UINT32*)Next; Next += 0x020000 * sizeof(UINT32);
	DrvSpotRAM			= (UINT16*)Next; Next += 0x001000;
	for (INT32 i = 0; i < 4; i++) {
		DrvBankedCZRAM[i] = (UINT16*)Next; Next += 0x000200;
	}
	for (INT32 i = 0; i < 4; i++) {
		DrvRecalcCZRAM[i] = Next; Next += 0x002000;
	}

	RamEnd				= Next;

	MemEnd				= Next;

	return 0;
}

static INT32 DrvLoadRoms()
{
	UINT8 *regions[10] = { NULL, Drv68KROM, DrvMCUROM, DrvSprROM, DrvTexROM, (UINT8*)DrvTexMap, (UINT8*)DrvPointROM, DrvSndROM, DrvGammaPROM, DrvEEPROM };
	UINT32 region_size[10] = { 0, 0x800000, 0x80000, 0x1000000, 0x1000000, 0x300000, 0x800000, 0x1000000, 0x300, 0x2000 };

	memset(DrvSprROM, 0xff, 0x1000000);
	memset(DrvEEPROM, 0xff, 0x2000);

	UINT8 *tmp = (UINT8*)BurnMalloc(0x400000);
	if (tmp == NULL) return 1;

	for (INT32 i = 0; i < game_config->num_loads; i++)
	{
		const S22RomLoad *ld = &game_config->load[i];
		struct BurnRomInfo ri;
		BurnDrvGetRomInfo(&ri, ld->idx);

		if (BurnLoadRom(tmp, ld->idx, 1)) {
			BurnFree(tmp);
			return 1;
		}

		UINT8 *dst = regions[ld->region];
		const UINT32 rsize = region_size[ld->region];
		const UINT32 len = ld->length;

		switch (ld->method)
		{
			case LD_NORMAL:
				for (UINT32 j = 0; j < len; j++)
					if (ld->offset + j < rsize) dst[ld->offset + j] = tmp[j % ri.nLen];
				break;

			case LD_WORDSWAP:
				for (UINT32 j = 0; j < len; j++)
					if (ld->offset + j < rsize) dst[(ld->offset + j) ^ 1] = tmp[j % ri.nLen];
				break;

			case LD_32BYTE:
				for (UINT32 j = 0; j < len; j++)
					if (ld->offset + j * 4 < rsize) dst[ld->offset + j * 4] = tmp[j % ri.nLen];
				break;

			case LD_32WORDSWAP:
				for (UINT32 j = 0; j < len / 2; j++) {
					if (ld->offset + j * 4 + 1 < rsize) {
						dst[ld->offset + j * 4 + 0] = tmp[(j * 2 + 1) % ri.nLen];
						dst[ld->offset + j * 4 + 1] = tmp[(j * 2 + 0) % ri.nLen];
					}
				}
				break;
		}
	}

	BurnFree(tmp);

	// dsp internal rom (c71.bin, system22 board rom 0)
	{
		UINT8 *dsp = (UINT8*)BurnMalloc(0x2000);
		if (BurnLoadRom(dsp, 0x80, 1)) {
			BurnFree(dsp);
			return 1;
		}
		for (INT32 i = 0; i < 0x1000; i++)
			DrvDSPROM[i] = (dsp[i * 2 + 0] << 8) | dsp[i * 2 + 1];
		BurnFree(dsp);
	}

	// sound mcu internal rom (c74.bin, system22 board rom 1, system 22 only)
	if (!is_ss22)
	{
		if (BurnLoadRom(DrvMCUBios, 0x81, 1)) return 1;
	}

	return 0;
}

static void DrvRomPostProcess()
{
	// 68k: big endian bytes -> sek word layout
	BurnByteswap(Drv68KROM, 0x800000);

	// point rom: big endian 32-bit, sign-extend 24-bit
	pointrom_entries = game_config->pointrom_size / 4;
	{
		UINT8 *p = (UINT8*)DrvPointROM;
		for (UINT32 i = 0; i < 0x800000 / 4; i++) {
			UINT32 v = (p[i * 4 + 0] << 24) | (p[i * 4 + 1] << 16) | (p[i * 4 + 2] << 8) | p[i * 4 + 3];
			DrvPointROM[i] = signed24(v);
		}
	}

	// unpack texture attributes
	{
		UINT8 *packed_tileattr = 0x200000 + (UINT8*)DrvTexMap;
		UINT8 *unpacked_tileattr = DrvTexAttr;
		for (INT32 i = 0; i < 0x80000; i++)
		{
			*unpacked_tileattr++ = (*packed_tileattr) >> 4;
			*unpacked_tileattr++ = (*packed_tileattr) & 0xf;
			packed_tileattr++;
		}
	}

	// attr/y/x lookup table
	for (INT32 attr = 0; attr < 16; attr++)
	{
		for (INT32 y = 0; y < 16; y++)
		{
			for (INT32 x = 0; x < 16; x++)
			{
				INT32 ix = x, iy = y;

				if (attr & 4) ix = 15 - ix;
				if (attr & 2) iy = 15 - iy;
				if (attr & 8)
				{
					INT32 temp = ix;
					ix = iy;
					iy = temp;
				}

				texture_ayx_to_pixel[attr << 8 | y << 4 | x] = (iy << 4) | ix;
			}
		}
	}

	switch (gametype)
	{
		case NAMCOS22_RIDGE_RACER:
		case NAMCOS22_RIDGE_RACER2:
		case NAMCOS22_ACE_DRIVER:
		case NAMCOS22_CYBER_COMMANDO:
		{
			for (INT32 i = 0; i < 0x100000; i++)
			{
				INT32 tile = DrvTexMap[i];
				const INT32 attr = DrvTexAttr[i];
				if (~attr & 1)
				{
					tile = (tile & 0x3fff) | 0x8000;
					DrvTexMap[i] = tile;
				}
			}
			break;
		}
	}
}

// output pixel [d, d+1) covers native [d/scale, (d+1)/scale): its first native pixel and how much of it
static void hires_filter_map(INT32 *map, UINT16 *weight, INT32 dst_len, INT32 src_len)
{
	for (INT32 d = 0; d < dst_len; d++)
	{
		INT32 s = (INT32)(d / hires_scale);
		if (s > src_len - 1) s = src_len - 1;
		const double w = (s + 1) * hires_scale - d;
		INT32 wi = (INT32)(w * 256.0 + 0.5);
		if (wi > 256 || s == src_len - 1) wi = 256;
		if (wi < 1) wi = 1;
		map[d] = s;
		weight[d] = wi;
	}
}

static void hires_nearest_map(INT32 *map, UINT16 *weight, INT32 dst_len, INT32 src_len)
{
	for (INT32 d = 0; d < dst_len; d++)
	{
		const INT32 s = (INT32)((d + 0.5) / hires_scale);
		map[d] = (s < src_len) ? s : (src_len - 1);
		weight[d] = 256;
	}
}

static void hires_init()
{
	static const INT32 hires_heights[5] = { 480, 720, 1080, 1440, 2160 };

	render_h = hires_heights[hires_mode];
	render_w = render_h * 4 / 3;
	hires_scale = (double)render_h / 480;
	if (hires_mode) BurnDrvSetVisibleSize(render_w, render_h);	// restored by BurnDrvExit()

	HiresMapX = (INT32*)BurnMalloc(render_w * sizeof(INT32));
	HiresMapY = (INT32*)BurnMalloc(render_h * sizeof(INT32));
	HiresWX = (UINT16*)BurnMalloc(render_w * sizeof(UINT16));
	HiresWY = (UINT16*)BurnMalloc(render_h * sizeof(UINT16));

	if (hires_sharp) {
		hires_filter_map(HiresMapX, HiresWX, render_w, 640);
		hires_filter_map(HiresMapY, HiresWY, render_h, 480);
	} else {
		hires_nearest_map(HiresMapX, HiresWX, render_w, 640);
		hires_nearest_map(HiresMapY, HiresWY, render_h, 480);
	}
}

static void hires_exit()
{
	BurnFree(HiresMapX);
	BurnFree(HiresMapY);
	BurnFree(HiresWX);
	BurnFree(HiresWY);

	hires_mode = 0;
	hires_sharp = 0;
	hires_scale = 1.0;
	render_w = 640;
	render_h = 480;
}

static INT32 DrvInit(const S22GameConfig *cfg)
{
	game_config = cfg;
	is_ss22 = cfg->is_ss22;
	gametype = cfg->gametype;

	select_poly_renderer();

	// the "Resolution" dip is read only here, when the game starts
	hires_mode = (DrvDips[2] >> 4) & 7;
	if (hires_mode > 4) hires_mode = 0;
	hires_sharp = hires_mode && !(DrvDips[2] & 0x80);
	hires_init();

	BurnAllocMemIndex();

	if (DrvLoadRoms()) return 1;

	DrvRomPostProcess();

	if (gametype == NAMCOS22_PROP_CYCLE)
	{
		// HACK: patch out strange routine (uninitialized-eeprom related?)
		const UINT32 addr = (BurnDrvGetFlags() & BDF_CLONE) ? 0x1990a : 0x1992c;
		UINT16 *rom = (UINT16*)Drv68KROM;
		rom[addr / 2 + 0] = 0x4e75;
		rom[addr / 2 + 1] = 0x4e75;
	}

	if (is_ss22)
	{
		SekInit(0, 0x68EC020);
		SekOpen(0);
		SekMapMemory(Drv68KROM,			0x000000, 0x3fffff, MAP_ROM);
		SekMapMemory(DrvSCIRAM,			0x410000, 0x413fff, MAP_RAM);
		SekMapMemory(DrvMixerRAM,		0x824000, 0x8243ff, MAP_RAM);
		SekMapMemory(DrvPalRAM,			0x828000, 0x83ffff, MAP_RAM);
		SekMapMemory(DrvCGRAM,			0x880000, 0x89ffff, MAP_RAM);
		SekMapMemory((UINT8*)DrvVICSRAM,0x900000, 0x90ffff, MAP_RAM);
		SekMapMemory((UINT8*)DrvSprRAM,	0x980000, 0x987fff, MAP_RAM);
		SekMapMemory((UINT8*)DrvAttrRAM,0x9a0000, 0x9a0bff, MAP_RAM);
		SekMapMemory(DrvShareRAM,		0xa04000, 0xa0bfff, MAP_RAM);
		SekMapMemory(Drv68KRAM,			0xe00000, 0xe3ffff, MAP_RAM);
		SekSetWriteLongHandler(0,		ss22_write_long);
		SekSetWriteWordHandler(0,		ss22_write_word);
		SekSetWriteByteHandler(0,		ss22_write_byte);
		SekSetReadLongHandler(0,		ss22_read_long);
		SekSetReadWordHandler(0,		ss22_read_word);
		SekSetReadByteHandler(0,		ss22_read_byte);
		SekClose();
	}
	else
	{
		SekInit(0, 0x68020);
		SekOpen(0);

		SekMapMemory(Drv68KROM,			0x00000000, 0x001fffff, MAP_ROM);
		SekMapMemory(Drv68KRAM,			0x10000000, 0x1001ffff, MAP_RAM);
		SekMapMemory(Drv68KRAM,			0x18000000, 0x1801ffff, MAP_RAM); // mirror
		SekMapMemory(DrvSCIRAM,			0x20010000, 0x20013fff, MAP_RAM);
		SekMapMemory(DrvShareRAM,		0x60004000, 0x6000bfff, MAP_RAM);
		SekMapMemory(DrvCZRAM,			0x90010000, 0x90017fff, MAP_RAM);
		SekMapMemory(DrvMixerRAM,		0x90020000, 0x90027fff, MAP_RAM);
		SekMapMemory(DrvPalRAM,			0x90028000, 0x9003ffff, MAP_RAM);
		SekMapMemory(DrvCGRAM,			0x90080000, 0x9009ffff, MAP_RAM);
		SekSetWriteLongHandler(0,		s22_write_long);
		SekSetWriteWordHandler(0,		s22_write_word);
		SekSetWriteByteHandler(0,		s22_write_byte);
		SekSetReadLongHandler(0,		s22_read_long);
		SekSetReadWordHandler(0,		s22_read_word);
		SekSetReadByteHandler(0,		s22_read_byte);
		SekClose();
	}

	// master dsp
	tms32025Init(0);
	tms32025Open(0);
	tms32025SetInternalROM(DrvDSPROM);
	tms32025MapMemory(DrvMasterExtRAM,	0x4000, 0x7fff, TMS32025_PRG_READ | TMS32025_DATA_RW);
	tms32025MapMemory(DrvMasterRAM,		0x1000, 0x3fff, TMS32025_DATA_RW);
	tms32025SetDataReadHandler(master_dsp_read_data);
	tms32025SetDataWriteHandler(master_dsp_write_data);
	tms32025SetPortReadHandler(master_dsp_read_port);
	tms32025SetPortWriteHandler(master_dsp_write_port);
	tms32025SetBioHandler(master_dsp_bio_r);
	tms32025SetDRHandler(master_dsp_dr_r);
	tms32025Close();

	// slave dsp
	tms32025Init(1);
	tms32025Open(1);
	tms32025SetInternalROM(DrvDSPROM);
	tms32025MapMemory(DrvSlaveExtRAM,	0x8000, 0x9fff, TMS32025_PRG_READ | TMS32025_DATA_RW);
	tms32025SetPortReadHandler(slave_dsp_read_port);
	tms32025SetPortWriteHandler(slave_dsp_write_port);
	tms32025SetBioHandler(slave_dsp_bio_r);
	tms32025SetDXHandler(slave_dsp_dx_w);
	tms32025Close();

	// mcu
	M377Init(0, is_ss22 ? M37710 : M37702);
	M377Open(0);
	M377MapMemory(DrvShareRAM,			0x004000, 0x00bfff, MAP_RAM);
	if (is_ss22) {
		M377MapMemory(DrvMCUROM + 0xc000,	0x00c000, 0x00ffff, MAP_ROM);
	} else {
		M377MapMemory(DrvMCUBios,		0x00c000, 0x00ffff, MAP_ROM);
	}
	M377MapMemory(DrvMCUROM,			0x200000, 0x27ffff, MAP_ROM);
	M377SetWritePortHandler(mcu_write_port);
	M377SetReadPortHandler(mcu_read_port);
	M377SetWriteByteHandler(mcu_write_byte);
	M377SetWriteWordHandler(mcu_write_word);
	M377SetReadByteHandler(mcu_read_byte);
	M377SetReadWordHandler(mcu_read_word);
	M377Close();

	c352_init(24576000, 288, DrvSndROM, 0x1000000, 0);
	c352_set_sync(M377TotalCycles, 8192000);

	has_gun = (gametype == NAMCOS22_TIME_CRISIS);
	if (has_gun) {
		BurnGunInit(1, true);
		BurnRecoilInit(1, RECOIL_HANDGUN);
	}

	// steering wheel feedback, see wheel_feedback_update()
	has_wheel_feedback = (gametype == NAMCOS22_RIDGE_RACER || gametype == NAMCOS22_RIDGE_RACER2 || gametype == NAMCOS22_RAVE_RACER ||
						  gametype == NAMCOS22_ACE_DRIVER || gametype == NAMCOS22_VICTORY_LAP);
	// these drive the feedback from the cabinet outputs (see mcu_port4_w)
	has_output_feedback = (gametype == NAMCOS22_DIRT_DASH || gametype == NAMCOS22_AQUA_JET || gametype == NAMCOS22_TOKYO_WARS);
	if (has_wheel_feedback || has_output_feedback) {
		BurnWheelFeedbackInit(1);
	}

	GenericTilesInit();

	render_threads_init();

	DrvDoReset(1);

	return 0;
}

static INT32 DrvExit()
{
	GenericTilesExit();

	SekExit();
	tms32025Exit();
	M377Exit();
	c352_exit();

	if (has_gun) {
		BurnGunExit();
		BurnRecoilExit();
	}

	if (has_wheel_feedback || has_output_feedback) {
		BurnWheelFeedbackExit();
	}
	has_wheel_feedback = 0;
	has_output_feedback = 0;

	render_threads_exit();

	BurnFreeMemIndex();
	hires_exit();

	free(scene_nodes);
	free(scene_order);
	scene_nodes = NULL;
	scene_order = NULL;
	scene_alloc = 0;
	scene_count = 0;

	game_config = NULL;
	has_gun = 0;

	return 0;
}


// frame

static void vblank_start()
{
	if (draw_this_frame) {
		if (is_ss22) screen_update_namcos22s(); else screen_update_namcos22();
	} else {
		render_frame_active();
		scene_count = 0;
		scene_seq = 0;
	}

	// main cpu vblank irq (s22 does i/o mcu hle here)
	if (!is_ss22)
	{
		switch (gametype)
		{
			case NAMCOS22_RIDGE_RACER:
			case NAMCOS22_RIDGE_RACER2:
			case NAMCOS22_RAVE_RACER:
			case NAMCOS22_ACE_DRIVER:
			case NAMCOS22_VICTORY_LAP:
				handle_driving_io();
				break;

			case NAMCOS22_CYBER_COMMANDO:
				handle_cybrcomm_io();
				break;
		}
	}

	raise_irq_line(is_ss22 ? 0 : 4);

	// master dsp vblank irq
	if (dsp_irq_enabled)
		tms32025SetIRQLineCpu(0, TMS32025_INT0, 1);

	if (is_ss22)
		vics_copy_sprite_data();
}

static void wheel_feedback_update()
{
	// The wheel motors are driven by the (unemulated) i/o mcu, and a rumble motor can't push a
	// wheel anyway, so the feedback is made from the car's speed (in work ram, 0 outside races):
	// braking takes off a few per frame at most, scraping a wall 6-11, crashing into something 30+
	INT32 speed_offs = 0;
	switch (gametype) {
		case NAMCOS22_RIDGE_RACER:	speed_offs = 0x9000; break;
		case NAMCOS22_RIDGE_RACER2:	speed_offs = 0x9e9c; break;
		case NAMCOS22_RAVE_RACER:	speed_offs = 0xa088; break;
		case NAMCOS22_ACE_DRIVER:
		case NAMCOS22_VICTORY_LAP:	speed_offs = 0x1842; break;
	}

	INT32 speed = ((UINT16*)Drv68KRAM)[speed_offs / 2];
	if (speed > 0x400) speed = 0;	// not a speed (garbage before the game sets it up)

	const INT32 drop = wheel_speed_last - speed;
	if (drop >= 12) {
		BurnWheelJolt(0, drop * 0x600);		// crash
	} else if (drop >= 6) {
		BurnWheelJolt(0, 0x3000);			// scrape
	}

	wheel_speed_last = speed;

	BurnWheelFeedbackUpdate();
}

static INT32 DrvFrame()
{
	if (DrvReset) {
		DrvDoReset(1);
	}

	SekNewFrame();
	M377NewFrame();
	tms32025NewFrame();

	make_inputs();

	draw_this_frame = (pBurnDraw != NULL) ? 1 : 0;

	if (gametype == NAMCOS22_PROP_CYCLE) pedal_update();
	if (gametype == NAMCOS22_ARMADILLO_RACING) trackball_update();

	if (motor_timer > 0) {
		if (--motor_timer == 0) motor_status = motor_timer_param;
	}

	const double fps = (double)PIXEL_CLOCK / (HTOTAL * VTOTAL);
	const double usec_per_line = 1000000.0 / (fps * VTOTAL);
	const INT32 nInterleave = VTOTAL;
	INT32 nCyclesTotal[4] = { (INT32)(24576000 / fps), (INT32)(40000000 / fps), (INT32)(40000000 / fps), (INT32)(8192000 / fps) };
	INT32 nCyclesDone[4] = { nExtraCycles[0], nExtraCycles[1], nExtraCycles[2], nExtraCycles[3] };

	// dsp serial i/o pulse, 100hz
	const INT32 serial_period = 40000000 / 100;

	frame_number++;

	SekOpen(0);
	M377Open(0);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		current_scanline = i;

		if (i == VBSTART) {
			vblank_start();
		}

		if (i == posirq_line) {
			// hblank irq line differs between s22/ss22 (see syscon)
			raise_irq_line(is_ss22 ? 1 : 0);
		}

		if (is_ss22 && mcu_running) {
			if (i == 480) M377SetIRQLine(M37710_LINE_IRQ0, CPU_IRQSTATUS_HOLD);
			if (i == 240) M377SetIRQLine(M37710_LINE_IRQ2, CPU_IRQSTATUS_HOLD);
		}

		CPU_RUN(0, Sek);

		tms32025Open(0);
		CPU_RUN(1, tms32025);
		tms32025Close();

		tms32025Open(1);
		CPU_RUN(2, tms32025);
		tms32025Close();

		if (mcu_running) {
			CPU_RUN_SYNCINT(3, M377);
		} else {
			CPU_IDLE_SYNCINT(3, M377);
		}

		serial_timer += nCyclesTotal[1] / nInterleave;
		if (serial_timer >= serial_period) {
			serial_timer -= serial_period;
			if (dsp_irq_enabled)
			{
				serial_slave_to_master_current = serial_slave_to_master_next;

				tms32025SetIRQLineCpu(0, TMS32025_RINT, 1);
				tms32025SetIRQLineCpu(0, TMS32025_XINT, 1);
				tms32025SetIRQLineCpu(1, TMS32025_RINT, 1);
				tms32025SetIRQLineCpu(1, TMS32025_XINT, 1);
			}
		}

		if (gametype == NAMCOS22_PROP_CYCLE || gametype == NAMCOS22_ARMADILLO_RACING) {
			pulse_timers_run(usec_per_line);
		}
	}

	current_scanline = VTOTAL;

	if (pBurnSoundOut) {
		c352_update(pBurnSoundOut, nBurnSoundLen);

		if (is_ss22) {
			// mb87078 volume control, channels 3/2 -> front left/right
			const double gl = mb87078_gain[3];
			const double gr = mb87078_gain[2];
			for (INT32 j = 0; j < nBurnSoundLen; j++) {
				pBurnSoundOut[j * 2 + 0] = (INT16)(pBurnSoundOut[j * 2 + 0] * gl);
				pBurnSoundOut[j * 2 + 1] = (INT16)(pBurnSoundOut[j * 2 + 1] * gr);
			}
		}
	}

	nExtraCycles[0] = nCyclesDone[0] - nCyclesTotal[0];
	nExtraCycles[1] = nCyclesDone[1] - nCyclesTotal[1];
	nExtraCycles[2] = nCyclesDone[2] - nCyclesTotal[2];
	nExtraCycles[3] = M377TotalCycles() - nCyclesTotal[3];

	M377Close();
	SekClose();

	BurnRecoilUpdate();

	if (has_wheel_feedback) {
		wheel_feedback_update();
	} else if (has_output_feedback) {
		BurnWheelFeedbackUpdate();
	}

	if (pBurnDraw) {
		DrvDraw();
	}

	return 0;
}

static INT32 DrvScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029702;
	}

	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(AllRam, RamEnd - AllRam, "All Ram");
	}

	if (nAction & ACB_NVRAM) {
		ScanVar(DrvEEPROM, 0x2000, "NV RAM");
	}

	if (nAction & ACB_DRIVER_DATA) {
		SekScan(nAction);
		tms32025Scan(nAction);
		M377Scan(nAction);

		c352_scan(nAction, pnMin);

		if (has_gun) {
			BurnGunScan();
			BurnRecoilScan(nAction);
		}
		BurnWheelFeedbackScan(nAction);
		service.Scan();

		BurnRandomScan(nAction);

		SCAN_VAR(syscontrol);
		SCAN_VAR(irq_state);
		SCAN_VAR(irq_enabled);
		SCAN_VAR(irq_level_state);
		SCAN_VAR(dsp_irq_enabled);
		SCAN_VAR(dsp_master_bioz);
		SCAN_VAR(master_reset);
		SCAN_VAR(slave_reset);
		SCAN_VAR(point_address);
		SCAN_VAR(point_data);
		SCAN_VAR(serial_slave_to_master_next);
		SCAN_VAR(serial_slave_to_master_current);
		SCAN_VAR(render_buf_size);
		SCAN_VAR(render_buf_data);
		SCAN_VAR(dsp_upload_state);
		SCAN_VAR(upload_dest_idx);
		SCAN_VAR(dspram_bank);
		SCAN_VAR(dspram16_latch);
		SCAN_VAR(slave_simulation_active);
		SCAN_VAR(pdp_render_done);
		SCAN_VAR(render_refresh);
		SCAN_VAR(pdp_frame);
		SCAN_VAR(pdp_base);
		SCAN_VAR(pdp_waiting);
		SCAN_VAR(pdp_wait_at);
		SCAN_VAR(pdp_table);
		SCAN_VAR(serial_timer);
		SCAN_VAR(keycus_rng);
		SCAN_VAR(mcu_running);
		SCAN_VAR(frame_number);
		SCAN_VAR(old_coin_state);
		SCAN_VAR(credits1);
		SCAN_VAR(credits2);
		SCAN_VAR(tilemapattr);
		SCAN_VAR(rowscroll);
		SCAN_VAR(lastrow);
		SCAN_VAR(rs_frame);
		SCAN_VAR(posirq_line);
		SCAN_VAR(czattr);
		SCAN_VAR(spotram_enable);
		SCAN_VAR(spotram_address);
		SCAN_VAR(chipselect);
		SCAN_VAR(cz_adjust);
		SCAN_VAR(objectflags);
		SCAN_VAR(absolute_priority);
		SCAN_VAR(objectshift);
		SCAN_VAR(viewmatrix);
		SCAN_VAR(reflection);
		SCAN_VAR(cullflip);
		SCAN_VAR(camera_vx);
		SCAN_VAR(camera_vy);
		SCAN_VAR(camera_vu);
		SCAN_VAR(camera_vd);
		SCAN_VAR(camera_vl);
		SCAN_VAR(camera_vr);
		SCAN_VAR(camera_zoom);
		SCAN_VAR(camera_lx);
		SCAN_VAR(camera_ly);
		SCAN_VAR(camera_lz);
		SCAN_VAR(camera_ambient);
		SCAN_VAR(camera_power);
		SCAN_VAR(mcu_iocontrol);
		SCAN_VAR(mcu_outdata);
		SCAN_VAR(wheel_speed_last);
		SCAN_VAR(output_feedback_last);
		SCAN_VAR(mb87078_data);
		SCAN_VAR(mb87078_control);
		SCAN_VAR(mb87078_latch);
		SCAN_VAR(motor_status);
		SCAN_VAR(motor_timer);
		SCAN_VAR(motor_timer_param);
		SCAN_VAR(alpines_bank);
		SCAN_VAR(pulse_period);
		SCAN_VAR(pulse_remaining);
		SCAN_VAR(pulse_param);
		SCAN_VAR(trackball_residual);
		SCAN_VAR(timecris_gun_x);
		SCAN_VAR(timecris_gun_y);

		SCAN_VAR(nExtraCycles);

		if (nAction & ACB_WRITE) {
			mb87078_gain_recalc();
			for (INT32 i = 0; i < 4; i++) cz_was_written[i] = 1;

			if (gametype == NAMCOS22_ALPINE_SURFER) {
				SekOpen(0);
				SekMapMemory(Drv68KROM + 0x200000 + alpines_bank * 0x200000, 0x200000, 0x3fffff, MAP_ROM);
				SekClose();
			}
		}
	}

	return 0;
}


// rom definitions

static struct BurnRomInfo emptyRomDesc[] = {
	{ "", 0, 0, 0 },
};

static struct BurnRomInfo system22RomDesc[] = {
	{ "c71.bin",		0x002000, 0x47c623ab, BRF_BIOS | BRF_PRG | BRF_ESS }, // C71 (TMS320C25) internal ROM (all boards)
	{ "c74.bin",		0x004000, 0xa3dce360, BRF_BIOS | BRF_PRG | BRF_ESS }, // C74 (M37702) internal ROM (system 22 sound)
};

STD_ROM_PICK(system22)
STD_ROM_FN(system22)

static INT32 system22Init()
{
	return 1;
}

struct BurnDriver BurnDrvSystem22 = {
	"system22", NULL, NULL, NULL, "1993",
	"Namco System 22 / Super System 22 (Bios)\0", "BIOS only", "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_BOARDROM, 0, HARDWARE_MISC_POST90S, GBF_BIOS, 0,
	NULL, system22RomInfo, system22RomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, RidgeracDIPInfo,
	system22Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};



// Ridge Racer (World, RR2 Ver.B)

static struct BurnRomInfo ridgeracRomDesc[] = {
	{ "rr2_prgllb.4d",     0x080000, 0xd50d4fa0, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rr2_prglmb.2d",     0x080000, 0x6a266f42, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rr2_prgumb.8d",     0x080000, 0x64c3aff1, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rr2_prguub.6d",     0x080000, 0xe6ff0b8d, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rr1data.6r",        0x080000, 0x18f5f748, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rr1cg0.bin",        0x200000, 0xb557a795, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rr1cg1.bin",        0x200000, 0x0fa212d9, 4 | BRF_GRA }, //  6
	{ "rr1cg2.bin",        0x200000, 0x18e2d2bd, 4 | BRF_GRA }, //  7
	{ "rr1cg3.bin",        0x200000, 0x9564488b, 4 | BRF_GRA }, //  8
	{ "rr1ccrl.bin",       0x200000, 0x6092d181, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "rr1ccrh.bin",       0x080000, 0xdd332fd5, 5 | BRF_GRA }, // 10
	{ "rr1potl0.5b",       0x080000, 0x3ac193e3, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "rr1potm0.5c",       0x080000, 0x42a3fa08, 6 | BRF_GRA }, // 12
	{ "rr1potu0.5d",       0x080000, 0x5e367f72, 6 | BRF_GRA }, // 13
	{ "rr1potl1.4b",       0x080000, 0xac3ffba5, 6 | BRF_GRA }, // 14
	{ "rr1potm1.4c",       0x080000, 0x1bc1ea7b, 6 | BRF_GRA }, // 15
	{ "rr1potu1.4d",       0x080000, 0x31d92475, 6 | BRF_GRA }, // 16
	{ "rr1wav0.10r",       0x100000, 0xa8e85bde, 7 | BRF_SND }, // 17 C352 Samples
	{ "rr1wav1.10p",       0x100000, 0x35f47c8e, 7 | BRF_SND }, // 18
	{ "rr1wav2.10n",       0x100000, 0x3244cb59, 7 | BRF_SND }, // 19
	{ "rr1wav3.10l",       0x100000, 0xc4cda1a7, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(ridgerac, ridgerac, system22)
STD_ROM_FN(ridgerac)

static const S22RomLoad ridgeracLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig ridgeracConfig = { ridgeracLoad, sizeof(ridgeracLoad) / sizeof(ridgeracLoad[0]), 0x200000, 0x400000, 0, NAMCOS22_RIDGE_RACER };

static INT32 ridgeracInit()
{
	return DrvInit(&ridgeracConfig);
}

struct BurnDriver BurnDrvRidgerac = {
	"ridgerac", NULL, "system22", NULL, "1993",
	"Ridge Racer (World, RR2 Ver.B)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, ridgeracRomInfo, ridgeracRomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, RidgeracDIPInfo,
	ridgeracInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ridge Racer (World, RR2)

static struct BurnRomInfo ridgeracaRomDesc[] = {
	{ "rr2_prgll.4d",      0x080000, 0x4bb7fc86, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rr2_prglm.2d",      0x080000, 0x68e13830, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rr2_prgum.8d",      0x080000, 0x705ef78a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rr2_prguu.6d",      0x080000, 0xa79e456f, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rr1data.6r",        0x080000, 0x18f5f748, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rr1cg0.bin",        0x200000, 0xb557a795, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rr1cg1.bin",        0x200000, 0x0fa212d9, 4 | BRF_GRA }, //  6
	{ "rr1cg2.bin",        0x200000, 0x18e2d2bd, 4 | BRF_GRA }, //  7
	{ "rr1cg3.bin",        0x200000, 0x9564488b, 4 | BRF_GRA }, //  8
	{ "rr1ccrl.bin",       0x200000, 0x6092d181, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "rr1ccrh.bin",       0x080000, 0xdd332fd5, 5 | BRF_GRA }, // 10
	{ "rr1potl0.5b",       0x080000, 0x3ac193e3, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "rr1potm0.5c",       0x080000, 0x42a3fa08, 6 | BRF_GRA }, // 12
	{ "rr1potu0.5d",       0x080000, 0x5e367f72, 6 | BRF_GRA }, // 13
	{ "rr1potl1.4b",       0x080000, 0xac3ffba5, 6 | BRF_GRA }, // 14
	{ "rr1potm1.4c",       0x080000, 0x1bc1ea7b, 6 | BRF_GRA }, // 15
	{ "rr1potu1.4d",       0x080000, 0x31d92475, 6 | BRF_GRA }, // 16
	{ "rr1wav0.10r",       0x100000, 0xa8e85bde, 7 | BRF_SND }, // 17 C352 Samples
	{ "rr1wav1.10p",       0x100000, 0x35f47c8e, 7 | BRF_SND }, // 18
	{ "rr1wav2.10n",       0x100000, 0x3244cb59, 7 | BRF_SND }, // 19
	{ "rr1wav3.10l",       0x100000, 0xc4cda1a7, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(ridgeraca, ridgeraca, system22)
STD_ROM_FN(ridgeraca)

static const S22RomLoad ridgeracaLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig ridgeracaConfig = { ridgeracaLoad, sizeof(ridgeracaLoad) / sizeof(ridgeracaLoad[0]), 0x200000, 0x400000, 0, NAMCOS22_RIDGE_RACER };

static INT32 ridgeracaInit()
{
	return DrvInit(&ridgeracaConfig);
}

struct BurnDriver BurnDrvRidgeraca = {
	"ridgeraca", "ridgerac", "system22", NULL, "1993",
	"Ridge Racer (World, RR2)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, ridgeracaRomInfo, ridgeracaRomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, RidgeracDIPInfo,
	ridgeracaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ridge Racer (US, RR3 Ver.B)

static struct BurnRomInfo ridgeracbRomDesc[] = {
	{ "rr3_prgllb.4d",     0x080000, 0x856fe5ec, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rr3_prglmb.2d",     0x080000, 0x1e9ef0a9, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rr3_prgumb.8d",     0x080000, 0xe160f63f, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rr3_prguub.6d",     0x080000, 0xf07c78c0, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rr1data.6r",        0x080000, 0x18f5f748, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rr1cg0.bin",        0x200000, 0xb557a795, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rr1cg1.bin",        0x200000, 0x0fa212d9, 4 | BRF_GRA }, //  6
	{ "rr1cg2.bin",        0x200000, 0x18e2d2bd, 4 | BRF_GRA }, //  7
	{ "rr1cg3.bin",        0x200000, 0x9564488b, 4 | BRF_GRA }, //  8
	{ "rr1ccrl.bin",       0x200000, 0x6092d181, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "rr1ccrh.bin",       0x080000, 0xdd332fd5, 5 | BRF_GRA }, // 10
	{ "rr1potl0.5b",       0x080000, 0x3ac193e3, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "rr1potm0.5c",       0x080000, 0x42a3fa08, 6 | BRF_GRA }, // 12
	{ "rr1potu0.5d",       0x080000, 0x5e367f72, 6 | BRF_GRA }, // 13
	{ "rr1potl1.4b",       0x080000, 0xac3ffba5, 6 | BRF_GRA }, // 14
	{ "rr1potm1.4c",       0x080000, 0x1bc1ea7b, 6 | BRF_GRA }, // 15
	{ "rr1potu1.4d",       0x080000, 0x31d92475, 6 | BRF_GRA }, // 16
	{ "rr1wav0.10r",       0x100000, 0xa8e85bde, 7 | BRF_SND }, // 17 C352 Samples
	{ "rr1wav1.10p",       0x100000, 0x35f47c8e, 7 | BRF_SND }, // 18
	{ "rr1wav2.10n",       0x100000, 0x3244cb59, 7 | BRF_SND }, // 19
	{ "rr1wav3.10l",       0x100000, 0xc4cda1a7, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(ridgeracb, ridgeracb, system22)
STD_ROM_FN(ridgeracb)

static const S22RomLoad ridgeracbLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig ridgeracbConfig = { ridgeracbLoad, sizeof(ridgeracbLoad) / sizeof(ridgeracbLoad[0]), 0x200000, 0x400000, 0, NAMCOS22_RIDGE_RACER };

static INT32 ridgeracbInit()
{
	return DrvInit(&ridgeracbConfig);
}

struct BurnDriver BurnDrvRidgeracb = {
	"ridgeracb", "ridgerac", "system22", NULL, "1993",
	"Ridge Racer (US, RR3 Ver.B)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, ridgeracbRomInfo, ridgeracbRomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, RidgeracDIPInfo,
	ridgeracbInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ridge Racer (US, RR3)

static struct BurnRomInfo ridgeraccRomDesc[] = {
	{ "rr3_prgll-3s.4d",   0x080000, 0x2c3d8cb7, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rr3_prglm-3s.2d",   0x080000, 0xb15343f2, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rr3_prgum-3s.8d",   0x080000, 0x8fda06ac, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rr3_prguu-3s.6d",   0x080000, 0x868398df, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rr1data.6r",        0x080000, 0x18f5f748, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rr1cg0.bin",        0x200000, 0xb557a795, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rr1cg1.bin",        0x200000, 0x0fa212d9, 4 | BRF_GRA }, //  6
	{ "rr1cg2.bin",        0x200000, 0x18e2d2bd, 4 | BRF_GRA }, //  7
	{ "rr1cg3.bin",        0x200000, 0x9564488b, 4 | BRF_GRA }, //  8
	{ "rr1ccrl.bin",       0x200000, 0x6092d181, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "rr1ccrh.bin",       0x080000, 0xdd332fd5, 5 | BRF_GRA }, // 10
	{ "rr1potl0.5b",       0x080000, 0x3ac193e3, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "rr1potm0.5c",       0x080000, 0x42a3fa08, 6 | BRF_GRA }, // 12
	{ "rr1potu0.5d",       0x080000, 0x5e367f72, 6 | BRF_GRA }, // 13
	{ "rr1potl1.4b",       0x080000, 0xac3ffba5, 6 | BRF_GRA }, // 14
	{ "rr1potm1.4c",       0x080000, 0x1bc1ea7b, 6 | BRF_GRA }, // 15
	{ "rr1potu1.4d",       0x080000, 0x31d92475, 6 | BRF_GRA }, // 16
	{ "rr1wav0.10r",       0x100000, 0xa8e85bde, 7 | BRF_SND }, // 17 C352 Samples
	{ "rr1wav1.10p",       0x100000, 0x35f47c8e, 7 | BRF_SND }, // 18
	{ "rr1wav2.10n",       0x100000, 0x3244cb59, 7 | BRF_SND }, // 19
	{ "rr1wav3.10l",       0x100000, 0xc4cda1a7, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(ridgeracc, ridgeracc, system22)
STD_ROM_FN(ridgeracc)

static const S22RomLoad ridgeraccLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig ridgeraccConfig = { ridgeraccLoad, sizeof(ridgeraccLoad) / sizeof(ridgeraccLoad[0]), 0x200000, 0x400000, 0, NAMCOS22_RIDGE_RACER };

static INT32 ridgeraccInit()
{
	return DrvInit(&ridgeraccConfig);
}

struct BurnDriver BurnDrvRidgeracc = {
	"ridgeracc", "ridgerac", "system22", NULL, "1993",
	"Ridge Racer (US, RR3)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, ridgeraccRomInfo, ridgeraccRomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, RidgeracDIPInfo,
	ridgeraccInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ridge Racer (Japan, RR1)

static struct BurnRomInfo ridgeracjRomDesc[] = {
	{ "rr1_prgll.4d",      0x080000, 0x4bb7fc86, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rr1_prglm.2d",      0x080000, 0x68e13830, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rr1_prgum.8d",      0x080000, 0x705ef78a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rr1_prguu.6d",      0x080000, 0xc1371f96, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rr1data.6r",        0x080000, 0x18f5f748, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rr1cg0.bin",        0x200000, 0xb557a795, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rr1cg1.bin",        0x200000, 0x0fa212d9, 4 | BRF_GRA }, //  6
	{ "rr1cg2.bin",        0x200000, 0x18e2d2bd, 4 | BRF_GRA }, //  7
	{ "rr1cg3.bin",        0x200000, 0x9564488b, 4 | BRF_GRA }, //  8
	{ "rr1ccrl.bin",       0x200000, 0x6092d181, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "rr1ccrh.bin",       0x080000, 0xdd332fd5, 5 | BRF_GRA }, // 10
	{ "rr1potl0.5b",       0x080000, 0x3ac193e3, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "rr1potm0.5c",       0x080000, 0x42a3fa08, 6 | BRF_GRA }, // 12
	{ "rr1potu0.5d",       0x080000, 0x5e367f72, 6 | BRF_GRA }, // 13
	{ "rr1potl1.4b",       0x080000, 0xac3ffba5, 6 | BRF_GRA }, // 14
	{ "rr1potm1.4c",       0x080000, 0x1bc1ea7b, 6 | BRF_GRA }, // 15
	{ "rr1potu1.4d",       0x080000, 0x31d92475, 6 | BRF_GRA }, // 16
	{ "rr1wav0.10r",       0x100000, 0xa8e85bde, 7 | BRF_SND }, // 17 C352 Samples
	{ "rr1wav1.10p",       0x100000, 0x35f47c8e, 7 | BRF_SND }, // 18
	{ "rr1wav2.10n",       0x100000, 0x3244cb59, 7 | BRF_SND }, // 19
	{ "rr1wav3.10l",       0x100000, 0xc4cda1a7, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(ridgeracj, ridgeracj, system22)
STD_ROM_FN(ridgeracj)

static const S22RomLoad ridgeracjLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig ridgeracjConfig = { ridgeracjLoad, sizeof(ridgeracjLoad) / sizeof(ridgeracjLoad[0]), 0x200000, 0x400000, 0, NAMCOS22_RIDGE_RACER };

static INT32 ridgeracjInit()
{
	return DrvInit(&ridgeracjConfig);
}

struct BurnDriver BurnDrvRidgeracj = {
	"ridgeracj", "ridgerac", "system22", NULL, "1993",
	"Ridge Racer (Japan, RR1)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, ridgeracjRomInfo, ridgeracjRomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, RidgeracDIPInfo,
	ridgeracjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ridge Racer 2 (World, RRS2)

static struct BurnRomInfo ridgera2RomDesc[] = {
	{ "rrs2_prgll.4d",     0x080000, 0x88199c0f, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rrs2_prglm.2d",     0x080000, 0x8e86f199, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rrs2_prgum.8d",     0x080000, 0x78c360b6, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rrs2_prguu.6d",     0x080000, 0x60d6d4a4, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rrs1data.6r",       0x080000, 0xb7063aa8, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rrs1cg0.1a",        0x200000, 0x714c0091, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rrs1cg1.2a",        0x200000, 0x836545c1, 4 | BRF_GRA }, //  6
	{ "rrs1cg2.3a",        0x200000, 0x00e9799d, 4 | BRF_GRA }, //  7
	{ "rrs1cg3.5a",        0x200000, 0x3858983f, 4 | BRF_GRA }, //  8
	{ "rrs1ccrl.5a",       0x200000, 0x304a8b57, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "rrs1ccrh.5c",       0x080000, 0xbd3c86ab, 5 | BRF_GRA }, // 10
	{ "rrs1pol0.5b",       0x080000, 0x9376c384, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "rrs1pom0.5c",       0x080000, 0xb47a7f8b, 6 | BRF_GRA }, // 12
	{ "rrs1pou0.5d",       0x080000, 0x74d6ec84, 6 | BRF_GRA }, // 13
	{ "rrs1pol1.4b",       0x080000, 0x094fa832, 6 | BRF_GRA }, // 14
	{ "rrs1pom1.4c",       0x080000, 0x27260361, 6 | BRF_GRA }, // 15
	{ "rrs1pou1.4d",       0x080000, 0xf527caaa, 6 | BRF_GRA }, // 16
	{ "rrs1wav0.10r",      0x100000, 0x99d11a2d, 7 | BRF_SND }, // 17 C352 Samples
	{ "rrs1wav1.10p",      0x100000, 0xad28444a, 7 | BRF_SND }, // 18
	{ "rrs1wav2.10n",      0x100000, 0x6f0d4619, 7 | BRF_SND }, // 19
	{ "rrs1wav3.10l",      0x100000, 0x106e761f, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(ridgera2, ridgera2, system22)
STD_ROM_FN(ridgera2)

static const S22RomLoad ridgera2Load[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig ridgera2Config = { ridgera2Load, sizeof(ridgera2Load) / sizeof(ridgera2Load[0]), 0x200000, 0x400000, 0, NAMCOS22_RIDGE_RACER2 };

static INT32 ridgera2Init()
{
	return DrvInit(&ridgera2Config);
}

struct BurnDriver BurnDrvRidgera2 = {
	"ridgera2", NULL, "system22", NULL, "1994",
	"Ridge Racer 2 (World, RRS2)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, ridgera2RomInfo, ridgera2RomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, Ridgera2DIPInfo,
	ridgera2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ridge Racer 2 (Japan, RRS1 Ver.B)

static struct BurnRomInfo ridgera2jRomDesc[] = {
	{ "rrs1_prgllb.4d",    0x080000, 0x22f069e5, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rrs1_prglmb.2d",    0x080000, 0x8e86f199, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rrs1_prgumb.8d",    0x080000, 0x78c360b6, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rrs1_prguub.6d",    0x080000, 0x60d6d4a4, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rrs1data.6r",       0x080000, 0xb7063aa8, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rrs1cg0.1a",        0x200000, 0x714c0091, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rrs1cg1.2a",        0x200000, 0x836545c1, 4 | BRF_GRA }, //  6
	{ "rrs1cg2.3a",        0x200000, 0x00e9799d, 4 | BRF_GRA }, //  7
	{ "rrs1cg3.5a",        0x200000, 0x3858983f, 4 | BRF_GRA }, //  8
	{ "rrs1ccrl.5a",       0x200000, 0x304a8b57, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "rrs1ccrh.5c",       0x080000, 0xbd3c86ab, 5 | BRF_GRA }, // 10
	{ "rrs1pol0.5b",       0x080000, 0x9376c384, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "rrs1pom0.5c",       0x080000, 0xb47a7f8b, 6 | BRF_GRA }, // 12
	{ "rrs1pou0.5d",       0x080000, 0x74d6ec84, 6 | BRF_GRA }, // 13
	{ "rrs1pol1.4b",       0x080000, 0x094fa832, 6 | BRF_GRA }, // 14
	{ "rrs1pom1.4c",       0x080000, 0x27260361, 6 | BRF_GRA }, // 15
	{ "rrs1pou1.4d",       0x080000, 0xf527caaa, 6 | BRF_GRA }, // 16
	{ "rrs1wav0.10r",      0x100000, 0x99d11a2d, 7 | BRF_SND }, // 17 C352 Samples
	{ "rrs1wav1.10p",      0x100000, 0xad28444a, 7 | BRF_SND }, // 18
	{ "rrs1wav2.10n",      0x100000, 0x6f0d4619, 7 | BRF_SND }, // 19
	{ "rrs1wav3.10l",      0x100000, 0x106e761f, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(ridgera2j, ridgera2j, system22)
STD_ROM_FN(ridgera2j)

static const S22RomLoad ridgera2jLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig ridgera2jConfig = { ridgera2jLoad, sizeof(ridgera2jLoad) / sizeof(ridgera2jLoad[0]), 0x200000, 0x400000, 0, NAMCOS22_RIDGE_RACER2 };

static INT32 ridgera2jInit()
{
	return DrvInit(&ridgera2jConfig);
}

struct BurnDriver BurnDrvRidgera2j = {
	"ridgera2j", "ridgera2", "system22", NULL, "1994",
	"Ridge Racer 2 (Japan, RRS1 Ver.B)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, ridgera2jRomInfo, ridgera2jRomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, Ridgera2DIPInfo,
	ridgera2jInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ridge Racer 2 (Japan, RRS1)

static struct BurnRomInfo ridgera2jaRomDesc[] = {
	{ "rrs1_prgll.4d",     0x080000, 0xfbf785a2, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rrs1_prglm.2d",     0x080000, 0x562f747a, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rrs1_prgum.8d",     0x080000, 0x93259fb0, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rrs1_prguu.6d",     0x080000, 0x31cdefe8, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rrs1data.6r",       0x080000, 0xb7063aa8, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rrs1cg0.1a",        0x200000, 0x714c0091, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rrs1cg1.2a",        0x200000, 0x836545c1, 4 | BRF_GRA }, //  6
	{ "rrs1cg2.3a",        0x200000, 0x00e9799d, 4 | BRF_GRA }, //  7
	{ "rrs1cg3.5a",        0x200000, 0x3858983f, 4 | BRF_GRA }, //  8
	{ "rrs1ccrl.5a",       0x200000, 0x304a8b57, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "rrs1ccrh.5c",       0x080000, 0xbd3c86ab, 5 | BRF_GRA }, // 10
	{ "rrs1pol0.5b",       0x080000, 0x9376c384, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "rrs1pom0.5c",       0x080000, 0xb47a7f8b, 6 | BRF_GRA }, // 12
	{ "rrs1pou0.5d",       0x080000, 0x74d6ec84, 6 | BRF_GRA }, // 13
	{ "rrs1pol1.4b",       0x080000, 0x094fa832, 6 | BRF_GRA }, // 14
	{ "rrs1pom1.4c",       0x080000, 0x27260361, 6 | BRF_GRA }, // 15
	{ "rrs1pou1.4d",       0x080000, 0xf527caaa, 6 | BRF_GRA }, // 16
	{ "rrs1wav0.10r",      0x100000, 0x99d11a2d, 7 | BRF_SND }, // 17 C352 Samples
	{ "rrs1wav1.10p",      0x100000, 0xad28444a, 7 | BRF_SND }, // 18
	{ "rrs1wav2.10n",      0x100000, 0x6f0d4619, 7 | BRF_SND }, // 19
	{ "rrs1wav3.10l",      0x100000, 0x106e761f, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(ridgera2ja, ridgera2ja, system22)
STD_ROM_FN(ridgera2ja)

static const S22RomLoad ridgera2jaLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig ridgera2jaConfig = { ridgera2jaLoad, sizeof(ridgera2jaLoad) / sizeof(ridgera2jaLoad[0]), 0x200000, 0x400000, 0, NAMCOS22_RIDGE_RACER2 };

static INT32 ridgera2jaInit()
{
	return DrvInit(&ridgera2jaConfig);
}

struct BurnDriver BurnDrvRidgera2ja = {
	"ridgera2ja", "ridgera2", "system22", NULL, "1994",
	"Ridge Racer 2 (Japan, RRS1)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, ridgera2jaRomInfo, ridgera2jaRomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, Ridgera2DIPInfo,
	ridgera2jaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ridge Racer 2 (World, RRS8)

static struct BurnRomInfo ridgera28RomDesc[] = {
	{ "rrs_8_prgll.4d",    0x080000, 0xc8d2bc61, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rrs_8_prglm.2d",    0x080000, 0xbb1d23c7, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rrs_8_prgum.8d",    0x080000, 0x720c854d, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rrs_8_prguu.6d",    0x080000, 0xfb4b7e8f, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rrs_8_data.6r",     0x080000, 0x8bf75a96, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rrs1cg0.1a",        0x200000, 0x714c0091, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rrs1cg1.2a",        0x200000, 0x836545c1, 4 | BRF_GRA }, //  6
	{ "rrs1cg2.3a",        0x200000, 0x00e9799d, 4 | BRF_GRA }, //  7
	{ "rrs1cg3.5a",        0x200000, 0x3858983f, 4 | BRF_GRA }, //  8
	{ "rrs1ccrl.5a",       0x200000, 0x304a8b57, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "rrs1ccrh.5c",       0x080000, 0xbd3c86ab, 5 | BRF_GRA }, // 10
	{ "rrs1pol0.5b",       0x080000, 0x9376c384, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "rrs1pom0.5c",       0x080000, 0xb47a7f8b, 6 | BRF_GRA }, // 12
	{ "rrs1pou0.5d",       0x080000, 0x74d6ec84, 6 | BRF_GRA }, // 13
	{ "rrs1pol1.4b",       0x080000, 0x094fa832, 6 | BRF_GRA }, // 14
	{ "rrs1pom1.4c",       0x080000, 0x27260361, 6 | BRF_GRA }, // 15
	{ "rrs1pou1.4d",       0x080000, 0xf527caaa, 6 | BRF_GRA }, // 16
	{ "rrs1wav0.10r",      0x100000, 0x99d11a2d, 7 | BRF_SND }, // 17 C352 Samples
	{ "rrs1wav1.10p",      0x100000, 0xad28444a, 7 | BRF_SND }, // 18
	{ "rrs1wav2.10n",      0x100000, 0x6f0d4619, 7 | BRF_SND }, // 19
	{ "rrs1wav3.10l",      0x100000, 0x106e761f, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(ridgera28, ridgera28, system22)
STD_ROM_FN(ridgera28)

static const S22RomLoad ridgera28Load[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig ridgera28Config = { ridgera28Load, sizeof(ridgera28Load) / sizeof(ridgera28Load[0]), 0x200000, 0x400000, 0, NAMCOS22_RIDGE_RACER2 };

static INT32 ridgera28Init()
{
	return DrvInit(&ridgera28Config);
}

struct BurnDriver BurnDrvRidgera28 = {
	"ridgera28", "ridgera2", "system22", NULL, "1994",
	"Ridge Racer 2 (World, RRS8)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, ridgera28RomInfo, ridgera28RomName, NULL, NULL, NULL, NULL, RidgeracInputInfo, Ridgera2DIPInfo,
	ridgera28Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Cyber Commando (Japan, CYC1)

static struct BurnRomInfo cybrcommRomDesc[] = {
	{ "cyc1prgll.4d",      0x080000, 0xb3eab156, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "cyc1prglm.2d",      0x080000, 0x884a5b0e, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "cyc1prgum.8d",      0x080000, 0xc9c4a921, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "cyc1prguu.6d",      0x080000, 0x5f22975b, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "cyc1data.6r",       0x020000, 0x10d0005b, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "cyc1cg0.1a",        0x200000, 0xe839b9bd, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "cyc1cg1.2a",        0x200000, 0x7d13993f, 4 | BRF_GRA }, //  6
	{ "cyc1cg2.3a",        0x200000, 0x7c464566, 4 | BRF_GRA }, //  7
	{ "cyc1cg3.5a",        0x200000, 0x2222e16f, 4 | BRF_GRA }, //  8
	{ "cyc1ccrl.1c",       0x100000, 0x1a0dc5f0, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "cyc1ccrh.2c",       0x080000, 0x8c4090b8, 5 | BRF_GRA }, // 10
	{ "cyc1ptl0.5b",       0x080000, 0xd91de03d, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "cyc1ptm0.5c",       0x080000, 0xd454b5c6, 6 | BRF_GRA }, // 12
	{ "cyc1ptu0.5d",       0x080000, 0x4d40897f, 6 | BRF_GRA }, // 13
	{ "cyc1ptl1.4b",       0x080000, 0xe5b98021, 6 | BRF_GRA }, // 14
	{ "cyc1ptm1.4c",       0x080000, 0x74fdf8cc, 6 | BRF_GRA }, // 15
	{ "cyc1ptu1.4d",       0x080000, 0x3bdaeeeb, 6 | BRF_GRA }, // 16
	{ "cyc1ptl2.3b",       0x080000, 0x7ba786c6, 6 | BRF_GRA }, // 17
	{ "cyc1ptm2.3c",       0x080000, 0xb9c99a45, 6 | BRF_GRA }, // 18
	{ "cyc1ptu2.3d",       0x080000, 0xa0e73674, 6 | BRF_GRA }, // 19
	{ "cyc1wav0.10r",      0x100000, 0xc6f366a2, 7 | BRF_SND }, // 20 C352 Samples
	{ "cyc1wav1.10p",      0x100000, 0xf30b5e37, 7 | BRF_SND }, // 21
	{ "cyc1wav2.10n",      0x100000, 0xb98c1ca6, 7 | BRF_SND }, // 22
	{ "cyc1wav3.10l",      0x100000, 0x43dbac19, 7 | BRF_SND }, // 23
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 24 Gamma PROMs
	{ "cyc1eeprm.9e",      0x002000, 0x8432c066, 9 | BRF_PRG | BRF_ESS }, // 25 Default EEPROM
};

STDROMPICKEXT(cybrcomm, cybrcomm, system22)
STD_ROM_FN(cybrcomm)

static const S22RomLoad cybrcommLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x020000, LD_NORMAL },
	{  4, REG_MCU,     0x0020000, 0x020000, LD_NORMAL },
	{  4, REG_MCU,     0x0040000, 0x020000, LD_NORMAL },
	{  4, REG_MCU,     0x0060000, 0x020000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x100000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 20, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 21, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 22, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 23, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 24, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 24, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 24, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
	{ 25, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig cybrcommConfig = { cybrcommLoad, sizeof(cybrcommLoad) / sizeof(cybrcommLoad[0]), 0x200000, 0x600000, 0, NAMCOS22_CYBER_COMMANDO };

static INT32 cybrcommInit()
{
	return DrvInit(&cybrcommConfig);
}

struct BurnDriver BurnDrvCybrcomm = {
	"cybrcomm", NULL, "system22", NULL, "1994",
	"Cyber Commando (Japan, CYC1)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, cybrcommRomInfo, cybrcommRomName, NULL, NULL, NULL, NULL, CybrcommInputInfo, CybrcommDIPInfo,
	cybrcommInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Rave Racer (World, RV2 Ver.B)

static struct BurnRomInfo raveraceRomDesc[] = {
	{ "rv2_prgllb.4d",     0x080000, 0x3017cd1e, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rv2_prglmb.2d",     0x080000, 0x894be0c3, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rv2_prgumb.8d",     0x080000, 0x6414a800, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rv2_prguub.6d",     0x080000, 0xa9f18714, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rv1data.6r",        0x080000, 0xd358ec20, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rv1cg0.1a",         0x200000, 0xc518f06b, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rv1cg1.1c",         0x200000, 0x6628f792, 4 | BRF_GRA }, //  6
	{ "rv1cg2.1d",         0x200000, 0x0b707cc5, 4 | BRF_GRA }, //  7
	{ "rv1cg3.1e",         0x200000, 0x39b62921, 4 | BRF_GRA }, //  8
	{ "rv1cg4.1f",         0x200000, 0xa9791ea2, 4 | BRF_GRA }, //  9
	{ "rv1cg5.1j",         0x200000, 0xb2c79ec1, 4 | BRF_GRA }, // 10
	{ "rv1cg6.1k",         0x200000, 0x8cddedc2, 4 | BRF_GRA }, // 11
	{ "rv1cg7.1n",         0x200000, 0xb39147ca, 4 | BRF_GRA }, // 12
	{ "rv1ccrl.5a",        0x200000, 0xbc634f72, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "rv1ccrh.5c",        0x080000, 0xa741b262, 5 | BRF_GRA }, // 14
	{ "rv1potl0.5b",       0x080000, 0xde2ce519, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "rv1potm0.5c",       0x080000, 0x3c024f3a, 6 | BRF_GRA }, // 16
	{ "rv1potu0.5d",       0x080000, 0xb9eaf3cc, 6 | BRF_GRA }, // 17
	{ "rv1potl1.4b",       0x080000, 0x2215cb5a, 6 | BRF_GRA }, // 18
	{ "rv1potm1.4c",       0x080000, 0xb1a32a68, 6 | BRF_GRA }, // 19
	{ "rv1potu1.4d",       0x080000, 0xa5c55258, 6 | BRF_GRA }, // 20
	{ "rv1potl2.3b",       0x080000, 0xddb15bf7, 6 | BRF_GRA }, // 21
	{ "rv1potm2.3c",       0x080000, 0xa414fe15, 6 | BRF_GRA }, // 22
	{ "rv1potu2.3d",       0x080000, 0xc18fcb74, 6 | BRF_GRA }, // 23
	{ "rv1potl3.2b",       0x080000, 0xfa9361ca, 6 | BRF_GRA }, // 24
	{ "rv1potm3.2c",       0x080000, 0x2953bbb4, 6 | BRF_GRA }, // 25
	{ "rv1potu3.2d",       0x080000, 0x79735aaa, 6 | BRF_GRA }, // 26
	{ "rv1wav0.10r",       0x100000, 0x5aef8143, 7 | BRF_SND }, // 27 C352 Samples
	{ "rv1wav1.10p",       0x100000, 0x9ed9e6b3, 7 | BRF_SND }, // 28
	{ "rv1wav2.10n",       0x100000, 0x5af9dc83, 7 | BRF_SND }, // 29
	{ "rv1wav3.10l",       0x100000, 0xffb9ad75, 7 | BRF_SND }, // 30
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 31 Gamma PROMs
	{ "rv1eeprm.9e",       0x002000, 0xe00dd412, 9 | BRF_PRG | BRF_ESS }, // 32 Default EEPROM
};

STDROMPICKEXT(raverace, raverace, system22)
STD_ROM_FN(raverace)

static const S22RomLoad raveraceLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 27, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 28, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 29, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 30, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 31, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 31, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 31, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
	{ 32, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig raveraceConfig = { raveraceLoad, sizeof(raveraceLoad) / sizeof(raveraceLoad[0]), 0x200000, 0x800000, 0, NAMCOS22_RAVE_RACER };

static INT32 raveraceInit()
{
	return DrvInit(&raveraceConfig);
}

struct BurnDriver BurnDrvRaverace = {
	"raverace", NULL, "system22", NULL, "1995",
	"Rave Racer (World, RV2 Ver.B)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, raveraceRomInfo, raveraceRomName, NULL, NULL, NULL, NULL, RaveraceInputInfo, RaveraceDIPInfo,
	raveraceInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Rave Racer (Japan, RV1 Ver.B)

static struct BurnRomInfo raveracejRomDesc[] = {
	{ "rv1_prgllb.4d",     0x080000, 0x71da3eea, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rv1_prglmb.2d",     0x080000, 0x6ab7e9ce, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rv1_prgumb.8d",     0x080000, 0x375fabcf, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rv1_prguub.6d",     0x080000, 0x92f834d6, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rv1data.6r",        0x080000, 0xd358ec20, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rv1cg0.1a",         0x200000, 0xc518f06b, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rv1cg1.1c",         0x200000, 0x6628f792, 4 | BRF_GRA }, //  6
	{ "rv1cg2.1d",         0x200000, 0x0b707cc5, 4 | BRF_GRA }, //  7
	{ "rv1cg3.1e",         0x200000, 0x39b62921, 4 | BRF_GRA }, //  8
	{ "rv1cg4.1f",         0x200000, 0xa9791ea2, 4 | BRF_GRA }, //  9
	{ "rv1cg5.1j",         0x200000, 0xb2c79ec1, 4 | BRF_GRA }, // 10
	{ "rv1cg6.1k",         0x200000, 0x8cddedc2, 4 | BRF_GRA }, // 11
	{ "rv1cg7.1n",         0x200000, 0xb39147ca, 4 | BRF_GRA }, // 12
	{ "rv1ccrl.5a",        0x200000, 0xbc634f72, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "rv1ccrh.5c",        0x080000, 0xa741b262, 5 | BRF_GRA }, // 14
	{ "rv1potl0.5b",       0x080000, 0xde2ce519, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "rv1potm0.5c",       0x080000, 0x3c024f3a, 6 | BRF_GRA }, // 16
	{ "rv1potu0.5d",       0x080000, 0xb9eaf3cc, 6 | BRF_GRA }, // 17
	{ "rv1potl1.4b",       0x080000, 0x2215cb5a, 6 | BRF_GRA }, // 18
	{ "rv1potm1.4c",       0x080000, 0xb1a32a68, 6 | BRF_GRA }, // 19
	{ "rv1potu1.4d",       0x080000, 0xa5c55258, 6 | BRF_GRA }, // 20
	{ "rv1potl2.3b",       0x080000, 0xddb15bf7, 6 | BRF_GRA }, // 21
	{ "rv1potm2.3c",       0x080000, 0xa414fe15, 6 | BRF_GRA }, // 22
	{ "rv1potu2.3d",       0x080000, 0xc18fcb74, 6 | BRF_GRA }, // 23
	{ "rv1potl3.2b",       0x080000, 0xfa9361ca, 6 | BRF_GRA }, // 24
	{ "rv1potm3.2c",       0x080000, 0x2953bbb4, 6 | BRF_GRA }, // 25
	{ "rv1potu3.2d",       0x080000, 0x79735aaa, 6 | BRF_GRA }, // 26
	{ "rv1wav0.10r",       0x100000, 0x5aef8143, 7 | BRF_SND }, // 27 C352 Samples
	{ "rv1wav1.10p",       0x100000, 0x9ed9e6b3, 7 | BRF_SND }, // 28
	{ "rv1wav2.10n",       0x100000, 0x5af9dc83, 7 | BRF_SND }, // 29
	{ "rv1wav3.10l",       0x100000, 0xffb9ad75, 7 | BRF_SND }, // 30
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 31 Gamma PROMs
	{ "rv1eeprm.9e",       0x002000, 0xe00dd412, 9 | BRF_PRG | BRF_ESS }, // 32 Default EEPROM
};

STDROMPICKEXT(raveracej, raveracej, system22)
STD_ROM_FN(raveracej)

static const S22RomLoad raveracejLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 27, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 28, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 29, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 30, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 31, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 31, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 31, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
	{ 32, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig raveracejConfig = { raveracejLoad, sizeof(raveracejLoad) / sizeof(raveracejLoad[0]), 0x200000, 0x800000, 0, NAMCOS22_RAVE_RACER };

static INT32 raveracejInit()
{
	return DrvInit(&raveracejConfig);
}

struct BurnDriver BurnDrvRaveracej = {
	"raveracej", "raverace", "system22", NULL, "1995",
	"Rave Racer (Japan, RV1 Ver.B)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, raveracejRomInfo, raveracejRomName, NULL, NULL, NULL, NULL, RaveraceInputInfo, RaveraceDIPInfo,
	raveracejInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Rave Racer (Japan, RV1)

static struct BurnRomInfo raveracejaRomDesc[] = {
	{ "rv1_prgll.4d",      0x080000, 0x5dfce6cd, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "rv1_prglm.2d",      0x080000, 0x0d4d9f74, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "rv1_prgum.8d",      0x080000, 0x28e503e3, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "rv1_prguu.6d",      0x080000, 0xc47d9ff4, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "rv1data.6r",        0x080000, 0xd358ec20, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "rv1cg0.1a",         0x200000, 0xc518f06b, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "rv1cg1.1c",         0x200000, 0x6628f792, 4 | BRF_GRA }, //  6
	{ "rv1cg2.1d",         0x200000, 0x0b707cc5, 4 | BRF_GRA }, //  7
	{ "rv1cg3.1e",         0x200000, 0x39b62921, 4 | BRF_GRA }, //  8
	{ "rv1cg4.1f",         0x200000, 0xa9791ea2, 4 | BRF_GRA }, //  9
	{ "rv1cg5.1j",         0x200000, 0xb2c79ec1, 4 | BRF_GRA }, // 10
	{ "rv1cg6.1k",         0x200000, 0x8cddedc2, 4 | BRF_GRA }, // 11
	{ "rv1cg7.1n",         0x200000, 0xb39147ca, 4 | BRF_GRA }, // 12
	{ "rv1ccrl.5a",        0x200000, 0xbc634f72, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "rv1ccrh.5c",        0x080000, 0xa741b262, 5 | BRF_GRA }, // 14
	{ "rv1potl0.5b",       0x080000, 0xde2ce519, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "rv1potm0.5c",       0x080000, 0x3c024f3a, 6 | BRF_GRA }, // 16
	{ "rv1potu0.5d",       0x080000, 0xb9eaf3cc, 6 | BRF_GRA }, // 17
	{ "rv1potl1.4b",       0x080000, 0x2215cb5a, 6 | BRF_GRA }, // 18
	{ "rv1potm1.4c",       0x080000, 0xb1a32a68, 6 | BRF_GRA }, // 19
	{ "rv1potu1.4d",       0x080000, 0xa5c55258, 6 | BRF_GRA }, // 20
	{ "rv1potl2.3b",       0x080000, 0xddb15bf7, 6 | BRF_GRA }, // 21
	{ "rv1potm2.3c",       0x080000, 0xa414fe15, 6 | BRF_GRA }, // 22
	{ "rv1potu2.3d",       0x080000, 0xc18fcb74, 6 | BRF_GRA }, // 23
	{ "rv1potl3.2b",       0x080000, 0xfa9361ca, 6 | BRF_GRA }, // 24
	{ "rv1potm3.2c",       0x080000, 0x2953bbb4, 6 | BRF_GRA }, // 25
	{ "rv1potu3.2d",       0x080000, 0x79735aaa, 6 | BRF_GRA }, // 26
	{ "rv1wav0.10r",       0x100000, 0x5aef8143, 7 | BRF_SND }, // 27 C352 Samples
	{ "rv1wav1.10p",       0x100000, 0x9ed9e6b3, 7 | BRF_SND }, // 28
	{ "rv1wav2.10n",       0x100000, 0x5af9dc83, 7 | BRF_SND }, // 29
	{ "rv1wav3.10l",       0x100000, 0xffb9ad75, 7 | BRF_SND }, // 30
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 31 Gamma PROMs
	{ "rv1eeprm.9e",       0x002000, 0xe00dd412, 9 | BRF_PRG | BRF_ESS }, // 32 Default EEPROM
};

STDROMPICKEXT(raveraceja, raveraceja, system22)
STD_ROM_FN(raveraceja)

static const S22RomLoad raveracejaLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 27, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 28, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 29, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 30, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 31, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 31, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 31, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
	{ 32, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig raveracejaConfig = { raveracejaLoad, sizeof(raveracejaLoad) / sizeof(raveracejaLoad[0]), 0x200000, 0x800000, 0, NAMCOS22_RAVE_RACER };

static INT32 raveracejaInit()
{
	return DrvInit(&raveracejaConfig);
}

struct BurnDriver BurnDrvRaveraceja = {
	"raveraceja", "raverace", "system22", NULL, "1995",
	"Rave Racer (Japan, RV1)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, raveracejaRomInfo, raveracejaRomName, NULL, NULL, NULL, NULL, RaveraceInputInfo, RaveraceDIPInfo,
	raveracejaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ace Driver (World, AD2)

static struct BurnRomInfo acedriveRomDesc[] = {
	{ "ad2_prgll.4d",      0x080000, 0x808c5ff8, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "ad2_prglm.2d",      0x080000, 0x5f726a10, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "ad2_prgum.8d",      0x080000, 0xd5042d6e, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "ad2_prguu.6d",      0x080000, 0x86d4661d, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "ad1data.6r",        0x080000, 0x82024f74, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "ad1cg0.1a",         0x200000, 0xfaaa1ee2, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "ad1cg1.2a",         0x200000, 0x1aab1eb7, 4 | BRF_GRA }, //  6
	{ "ad1cg2.3a",         0x200000, 0xcdcd1874, 4 | BRF_GRA }, //  7
	{ "ad1cg3.5a",         0x200000, 0xeffdd2cd, 4 | BRF_GRA }, //  8
	{ "ad1ccrl.1c",        0x200000, 0xbc3c9b12, 5 | BRF_GRA }, //  9 Texture Tilemap
	{ "ad1ccrh.2c",        0x080000, 0x71f44526, 5 | BRF_GRA }, // 10
	{ "ad1potl0.5b",       0x080000, 0xdfc7e729, 6 | BRF_GRA }, // 11 Point ROM (3D Models)
	{ "ad1potm0.5c",       0x080000, 0x844bcd6b, 6 | BRF_GRA }, // 12
	{ "ad1potu0.5d",       0x080000, 0xe0f44949, 6 | BRF_GRA }, // 13
	{ "ad1potl1.4b",       0x080000, 0x5914ef8e, 6 | BRF_GRA }, // 14
	{ "ad1potm1.4c",       0x080000, 0x515cf541, 6 | BRF_GRA }, // 15
	{ "ad1potu1.4d",       0x080000, 0xf2cd2cbb, 6 | BRF_GRA }, // 16
	{ "ad1wave0.10r",      0x100000, 0xc7879a72, 7 | BRF_SND }, // 17 C352 Samples
	{ "ad1wave1.10p",      0x100000, 0x69c1d41e, 7 | BRF_SND }, // 18
	{ "ad1wave2.10n",      0x100000, 0x365a6831, 7 | BRF_SND }, // 19
	{ "ad1wave3.10l",      0x100000, 0xcd8ecb0b, 7 | BRF_SND }, // 20
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 21 Gamma PROMs
};

STDROMPICKEXT(acedrive, acedrive, system22)
STD_ROM_FN(acedrive)

static const S22RomLoad acedriveLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 11, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 12, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 13, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 17, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 18, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 19, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 20, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 21, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig acedriveConfig = { acedriveLoad, sizeof(acedriveLoad) / sizeof(acedriveLoad[0]), 0x200000, 0x400000, 0, NAMCOS22_ACE_DRIVER };

static INT32 acedriveInit()
{
	return DrvInit(&acedriveConfig);
}

struct BurnDriver BurnDrvAcedrive = {
	"acedrive", NULL, "system22", NULL, "1994",
	"Ace Driver (World, AD2)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, acedriveRomInfo, acedriveRomName, NULL, NULL, NULL, NULL, AcedriveInputInfo, AcedriveDIPInfo,
	acedriveInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ace Driver: Victory Lap (World, ADV2 Ver.B)

static struct BurnRomInfo victlapRomDesc[] = {
	{ "adv2_prgllb.4d",    0x080000, 0x03ba6e42, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "adv2_prglmb.2d",    0x080000, 0x9f4b49c0, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "adv2_prgumb.8d",    0x080000, 0xccad3e90, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "adv2_prguub.6d",    0x080000, 0xf3fffc41, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "adv1data.6r",       0x080000, 0x10eecdb4, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "adv1cg0.2a",        0x200000, 0x13353848, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "adv1cg1.1c",        0x200000, 0x1542066c, 4 | BRF_GRA }, //  6
	{ "adv1cg2.2d",        0x200000, 0x111f371c, 4 | BRF_GRA }, //  7
	{ "adv1cg3.1e",        0x200000, 0xa077831f, 4 | BRF_GRA }, //  8
	{ "adv1cg4.2f",        0x200000, 0x71abdacf, 4 | BRF_GRA }, //  9
	{ "adv1cg5.1j",        0x200000, 0xcd6cd798, 4 | BRF_GRA }, // 10
	{ "adv1cg6.2k",        0x200000, 0x94bdafba, 4 | BRF_GRA }, // 11
	{ "adv1cg7.1n",        0x200000, 0x18823475, 4 | BRF_GRA }, // 12
	{ "adv1ccrl.5a",       0x200000, 0xdd2b96ae, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "adv1ccrh.5c",       0x080000, 0x5719844a, 5 | BRF_GRA }, // 14
	{ "adv1pot.l0",        0x080000, 0x3b85b2a4, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "adv1pot.m0",        0x080000, 0x20951aa2, 6 | BRF_GRA }, // 16
	{ "adv1pot.u0",        0x080000, 0x6b73dd2a, 6 | BRF_GRA }, // 17
	{ "adv1pot.l1",        0x080000, 0x601d6488, 6 | BRF_GRA }, // 18
	{ "adv1pot.m1",        0x080000, 0x5aed6fbf, 6 | BRF_GRA }, // 19
	{ "adv1pot.u1",        0x080000, 0xc8788f74, 6 | BRF_GRA }, // 20
	{ "adv1pot.l2",        0x080000, 0xa0323a84, 6 | BRF_GRA }, // 21
	{ "adv1pot.m2",        0x080000, 0x00cbff92, 6 | BRF_GRA }, // 22
	{ "adv1pot.u2",        0x080000, 0xe67f29c5, 6 | BRF_GRA }, // 23
	{ "adv1wav0.10r",      0x100000, 0xf07b2d9d, 7 | BRF_SND }, // 24 C352 Samples
	{ "adv1wav1.10p",      0x100000, 0x737f3c7a, 7 | BRF_SND }, // 25
	{ "adv1wav2.10n",      0x100000, 0xc1a5ca5e, 7 | BRF_SND }, // 26
	{ "adv1wav3.10l",      0x100000, 0xfc6b8004, 7 | BRF_SND }, // 27
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 28 Gamma PROMs
};

STDROMPICKEXT(victlap, victlap, system22)
STD_ROM_FN(victlap)

static const S22RomLoad victlapLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 25, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 26, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 27, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 28, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 28, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 28, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig victlapConfig = { victlapLoad, sizeof(victlapLoad) / sizeof(victlapLoad[0]), 0x200000, 0x600000, 0, NAMCOS22_VICTORY_LAP };

static INT32 victlapInit()
{
	return DrvInit(&victlapConfig);
}

struct BurnDriver BurnDrvVictlap = {
	"victlap", NULL, "system22", NULL, "1996",
	"Ace Driver: Victory Lap (World, ADV2 Ver.B)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, victlapRomInfo, victlapRomName, NULL, NULL, NULL, NULL, AcedriveInputInfo, AcedriveDIPInfo,
	victlapInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ace Driver: Victory Lap (World, ADV2)

static struct BurnRomInfo victlapaRomDesc[] = {
	{ "adv2_prgll.4d",     0x080000, 0x4dc1b0ab, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "adv2_prglm.2d",     0x080000, 0x7b658bef, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "adv2_prgum.8d",     0x080000, 0xaf67f2fb, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "adv2_prguu.6d",     0x080000, 0xb60e5d2b, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "adv1data.6r",       0x080000, 0x10eecdb4, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "adv1cg0.2a",        0x200000, 0x13353848, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "adv1cg1.1c",        0x200000, 0x1542066c, 4 | BRF_GRA }, //  6
	{ "adv1cg2.2d",        0x200000, 0x111f371c, 4 | BRF_GRA }, //  7
	{ "adv1cg3.1e",        0x200000, 0xa077831f, 4 | BRF_GRA }, //  8
	{ "adv1cg4.2f",        0x200000, 0x71abdacf, 4 | BRF_GRA }, //  9
	{ "adv1cg5.1j",        0x200000, 0xcd6cd798, 4 | BRF_GRA }, // 10
	{ "adv1cg6.2k",        0x200000, 0x94bdafba, 4 | BRF_GRA }, // 11
	{ "adv1cg7.1n",        0x200000, 0x18823475, 4 | BRF_GRA }, // 12
	{ "adv1ccrl.5a",       0x200000, 0xdd2b96ae, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "adv1ccrh.5c",       0x080000, 0x5719844a, 5 | BRF_GRA }, // 14
	{ "adv1pot.l0",        0x080000, 0x3b85b2a4, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "adv1pot.m0",        0x080000, 0x20951aa2, 6 | BRF_GRA }, // 16
	{ "adv1pot.u0",        0x080000, 0x6b73dd2a, 6 | BRF_GRA }, // 17
	{ "adv1pot.l1",        0x080000, 0x601d6488, 6 | BRF_GRA }, // 18
	{ "adv1pot.m1",        0x080000, 0x5aed6fbf, 6 | BRF_GRA }, // 19
	{ "adv1pot.u1",        0x080000, 0xc8788f74, 6 | BRF_GRA }, // 20
	{ "adv1pot.l2",        0x080000, 0xa0323a84, 6 | BRF_GRA }, // 21
	{ "adv1pot.m2",        0x080000, 0x00cbff92, 6 | BRF_GRA }, // 22
	{ "adv1pot.u2",        0x080000, 0xe67f29c5, 6 | BRF_GRA }, // 23
	{ "adv1wav0.10r",      0x100000, 0xf07b2d9d, 7 | BRF_SND }, // 24 C352 Samples
	{ "adv1wav1.10p",      0x100000, 0x737f3c7a, 7 | BRF_SND }, // 25
	{ "adv1wav2.10n",      0x100000, 0xc1a5ca5e, 7 | BRF_SND }, // 26
	{ "adv1wav3.10l",      0x100000, 0xfc6b8004, 7 | BRF_SND }, // 27
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 28 Gamma PROMs
};

STDROMPICKEXT(victlapa, victlapa, system22)
STD_ROM_FN(victlapa)

static const S22RomLoad victlapaLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 25, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 26, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 27, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 28, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 28, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 28, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig victlapaConfig = { victlapaLoad, sizeof(victlapaLoad) / sizeof(victlapaLoad[0]), 0x200000, 0x600000, 0, NAMCOS22_VICTORY_LAP };

static INT32 victlapaInit()
{
	return DrvInit(&victlapaConfig);
}

struct BurnDriver BurnDrvVictlapa = {
	"victlapa", "victlap", "system22", NULL, "1996",
	"Ace Driver: Victory Lap (World, ADV2)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, victlapaRomInfo, victlapaRomName, NULL, NULL, NULL, NULL, AcedriveInputInfo, AcedriveDIPInfo,
	victlapaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Ace Driver: Victory Lap (Japan, ADV1 Ver.C)

static struct BurnRomInfo victlapjRomDesc[] = {
	{ "adv1_prgllc.4d",    0x080000, 0x1c630018, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "adv1_prglmc.2d",    0x080000, 0x78413604, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "adv1_prgumc.8d",    0x080000, 0x464388d9, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "adv1_prguuc.6d",    0x080000, 0xad3cb5f9, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "adv1data.6r",       0x080000, 0x10eecdb4, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "adv1cg0.2a",        0x200000, 0x13353848, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "adv1cg1.1c",        0x200000, 0x1542066c, 4 | BRF_GRA }, //  6
	{ "adv1cg2.2d",        0x200000, 0x111f371c, 4 | BRF_GRA }, //  7
	{ "adv1cg3.1e",        0x200000, 0xa077831f, 4 | BRF_GRA }, //  8
	{ "adv1cg4.2f",        0x200000, 0x71abdacf, 4 | BRF_GRA }, //  9
	{ "adv1cg5.1j",        0x200000, 0xcd6cd798, 4 | BRF_GRA }, // 10
	{ "adv1cg6.2k",        0x200000, 0x94bdafba, 4 | BRF_GRA }, // 11
	{ "adv1cg7.1n",        0x200000, 0x18823475, 4 | BRF_GRA }, // 12
	{ "adv1ccrl.5a",       0x200000, 0xdd2b96ae, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "adv1ccrh.5c",       0x080000, 0x5719844a, 5 | BRF_GRA }, // 14
	{ "adv1pot.l0",        0x080000, 0x3b85b2a4, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "adv1pot.m0",        0x080000, 0x20951aa2, 6 | BRF_GRA }, // 16
	{ "adv1pot.u0",        0x080000, 0x6b73dd2a, 6 | BRF_GRA }, // 17
	{ "adv1pot.l1",        0x080000, 0x601d6488, 6 | BRF_GRA }, // 18
	{ "adv1pot.m1",        0x080000, 0x5aed6fbf, 6 | BRF_GRA }, // 19
	{ "adv1pot.u1",        0x080000, 0xc8788f74, 6 | BRF_GRA }, // 20
	{ "adv1pot.l2",        0x080000, 0xa0323a84, 6 | BRF_GRA }, // 21
	{ "adv1pot.m2",        0x080000, 0x00cbff92, 6 | BRF_GRA }, // 22
	{ "adv1pot.u2",        0x080000, 0xe67f29c5, 6 | BRF_GRA }, // 23
	{ "adv1wav0.10r",      0x100000, 0xf07b2d9d, 7 | BRF_SND }, // 24 C352 Samples
	{ "adv1wav1.10p",      0x100000, 0x737f3c7a, 7 | BRF_SND }, // 25
	{ "adv1wav2.10n",      0x100000, 0xc1a5ca5e, 7 | BRF_SND }, // 26
	{ "adv1wav3.10l",      0x100000, 0xfc6b8004, 7 | BRF_SND }, // 27
	{ "rr1gam.2d",         0x000100, 0xb2161bce, 8 | BRF_GRA }, // 28 Gamma PROMs
};

STDROMPICKEXT(victlapj, victlapj, system22)
STD_ROM_FN(victlapj)

static const S22RomLoad victlapjLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x080000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x080000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x080000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x080000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_C352,    0x0000000, 0x100000, LD_NORMAL },
	{ 25, REG_C352,    0x0200000, 0x100000, LD_NORMAL },
	{ 26, REG_C352,    0x0100000, 0x100000, LD_NORMAL },
	{ 27, REG_C352,    0x0300000, 0x100000, LD_NORMAL },
	{ 28, REG_GAMMA,   0x0000000, 0x000100, LD_NORMAL },
	{ 28, REG_GAMMA,   0x0000100, 0x000100, LD_NORMAL },
	{ 28, REG_GAMMA,   0x0000200, 0x000100, LD_NORMAL },
};

static const S22GameConfig victlapjConfig = { victlapjLoad, sizeof(victlapjLoad) / sizeof(victlapjLoad[0]), 0x200000, 0x600000, 0, NAMCOS22_VICTORY_LAP };

static INT32 victlapjInit()
{
	return DrvInit(&victlapjConfig);
}

struct BurnDriver BurnDrvVictlapj = {
	"victlapj", "victlap", "system22", NULL, "1996",
	"Ace Driver: Victory Lap (Japan, ADV1 Ver.C)\0", NULL, "Namco", "System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, victlapjRomInfo, victlapjRomName, NULL, NULL, NULL, NULL, AcedriveInputInfo, AcedriveDIPInfo,
	victlapjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Alpine Racer (World, AR2 Ver.D)

static struct BurnRomInfo alpinerdRomDesc[] = {
	{ "ar2verd.1",         0x100000, 0xfa3380b9, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "ar2verd.2",         0x100000, 0x76141352, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "ar2verd.3",         0x100000, 0x9beffe6a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "ar2verd.4",         0x100000, 0x1f3f1134, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "ar1datab.8k",       0x080000, 0xc26306f8, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "ar1scg0.12f",       0x200000, 0xe7be830a, 3 | BRF_GRA }, //  5 Sprites
	{ "ar1scg1.10f",       0x200000, 0x8f15a686, 3 | BRF_GRA }, //  6
	{ "ar1cg0.8d",         0x200000, 0x93f3a9d9, 4 | BRF_GRA }, //  7 Texture Tiles
	{ "ar1cg1.10d",        0x200000, 0x39828c8b, 4 | BRF_GRA }, //  8
	{ "ar1cg2.12d",        0x200000, 0xf7b058d1, 4 | BRF_GRA }, //  9
	{ "ar1cg3.13d",        0x200000, 0xc28a3d2a, 4 | BRF_GRA }, // 10
	{ "ar1cg4.14d",        0x200000, 0xabdb161f, 4 | BRF_GRA }, // 11
	{ "ar1cg5.16d",        0x200000, 0x2381cfea, 4 | BRF_GRA }, // 12
	{ "ar1cg6.18d",        0x200000, 0xca0b6d23, 4 | BRF_GRA }, // 13
	{ "ar1cg7.19d",        0x200000, 0xffb9f9f9, 4 | BRF_GRA }, // 14
	{ "ar1ccrl.3d",        0x200000, 0x17387b2c, 5 | BRF_GRA }, // 15 Texture Tilemap
	{ "ar1ccrh.1d",        0x080000, 0xee7a4803, 5 | BRF_GRA }, // 16
	{ "ar1ptrl0.18k",      0x080000, 0x82405108, 6 | BRF_GRA }, // 17 Point ROM (3D Models)
	{ "ar1ptrm0.18j",      0x080000, 0x64bd6620, 6 | BRF_GRA }, // 18
	{ "ar1ptru0.18f",      0x080000, 0x26d88467, 6 | BRF_GRA }, // 19
	{ "ar1ptrl1.16k",      0x080000, 0x8739b09c, 6 | BRF_GRA }, // 20
	{ "ar1ptrm1.16j",      0x080000, 0x2232f0a5, 6 | BRF_GRA }, // 21
	{ "ar1ptru1.16f",      0x080000, 0xc5e2c208, 6 | BRF_GRA }, // 22
	{ "ar1ptrl2.15k",      0x080000, 0xbda693a9, 6 | BRF_GRA }, // 23
	{ "ar1ptrm2.15j",      0x080000, 0x8ee14e6f, 6 | BRF_GRA }, // 24
	{ "ar1ptru2.15f",      0x080000, 0x1321ec59, 6 | BRF_GRA }, // 25
	{ "ar1ptrl3.14k",      0x080000, 0x82797405, 6 | BRF_GRA }, // 26
	{ "ar1ptrm3.14j",      0x080000, 0x1094a970, 6 | BRF_GRA }, // 27
	{ "ar1ptru3.14f",      0x080000, 0x139d7dc1, 6 | BRF_GRA }, // 28
	{ "ar1wavea.2l",       0x200000, 0xdbf64562, 7 | BRF_SND }, // 29 C352 Samples
	{ "alpiner_defaults.nv", 0x002000, 0xefbef3d8, 9 | BRF_PRG | BRF_ESS }, // 30 Default EEPROM
};

STDROMPICKEXT(alpinerd, alpinerd, system22)
STD_ROM_FN(alpinerd)

static const S22RomLoad alpinerdLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 17, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 29, REG_C352,    0x0000000, 0x200000, LD_NORMAL },
	{ 30, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig alpinerdConfig = { alpinerdLoad, sizeof(alpinerdLoad) / sizeof(alpinerdLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_ALPINE_RACER };

static INT32 alpinerdInit()
{
	return DrvInit(&alpinerdConfig);
}

struct BurnDriver BurnDrvAlpinerd = {
	"alpinerd", NULL, "system22", NULL, "1994",
	"Alpine Racer (World, AR2 Ver.D)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SPORTSMISC, 0,
	NULL, alpinerdRomInfo, alpinerdRomName, NULL, NULL, NULL, NULL, AlpinerInputInfo, AlpinerDIPInfo,
	alpinerdInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Alpine Racer (World, AR2 Ver.C)

static struct BurnRomInfo alpinercRomDesc[] = {
	{ "ar2verc.1",         0x100000, 0x61323842, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "ar2verc.2",         0x100000, 0x43795b2d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "ar2verc.3",         0x100000, 0xacb3003b, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "ar2verc.4",         0x100000, 0x800acc21, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "ar1datab.8k",       0x080000, 0xc26306f8, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "ar1scg0.12f",       0x200000, 0xe7be830a, 3 | BRF_GRA }, //  5 Sprites
	{ "ar1scg1.10f",       0x200000, 0x8f15a686, 3 | BRF_GRA }, //  6
	{ "ar1cg0.8d",         0x200000, 0x93f3a9d9, 4 | BRF_GRA }, //  7 Texture Tiles
	{ "ar1cg1.10d",        0x200000, 0x39828c8b, 4 | BRF_GRA }, //  8
	{ "ar1cg2.12d",        0x200000, 0xf7b058d1, 4 | BRF_GRA }, //  9
	{ "ar1cg3.13d",        0x200000, 0xc28a3d2a, 4 | BRF_GRA }, // 10
	{ "ar1cg4.14d",        0x200000, 0xabdb161f, 4 | BRF_GRA }, // 11
	{ "ar1cg5.16d",        0x200000, 0x2381cfea, 4 | BRF_GRA }, // 12
	{ "ar1cg6.18d",        0x200000, 0xca0b6d23, 4 | BRF_GRA }, // 13
	{ "ar1cg7.19d",        0x200000, 0xffb9f9f9, 4 | BRF_GRA }, // 14
	{ "ar1ccrl.3d",        0x200000, 0x17387b2c, 5 | BRF_GRA }, // 15 Texture Tilemap
	{ "ar1ccrh.1d",        0x080000, 0xee7a4803, 5 | BRF_GRA }, // 16
	{ "ar1ptrl0.18k",      0x080000, 0x82405108, 6 | BRF_GRA }, // 17 Point ROM (3D Models)
	{ "ar1ptrm0.18j",      0x080000, 0x64bd6620, 6 | BRF_GRA }, // 18
	{ "ar1ptru0.18f",      0x080000, 0x26d88467, 6 | BRF_GRA }, // 19
	{ "ar1ptrl1.16k",      0x080000, 0x8739b09c, 6 | BRF_GRA }, // 20
	{ "ar1ptrm1.16j",      0x080000, 0x2232f0a5, 6 | BRF_GRA }, // 21
	{ "ar1ptru1.16f",      0x080000, 0xc5e2c208, 6 | BRF_GRA }, // 22
	{ "ar1ptrl2.15k",      0x080000, 0xbda693a9, 6 | BRF_GRA }, // 23
	{ "ar1ptrm2.15j",      0x080000, 0x8ee14e6f, 6 | BRF_GRA }, // 24
	{ "ar1ptru2.15f",      0x080000, 0x1321ec59, 6 | BRF_GRA }, // 25
	{ "ar1ptrl3.14k",      0x080000, 0x82797405, 6 | BRF_GRA }, // 26
	{ "ar1ptrm3.14j",      0x080000, 0x1094a970, 6 | BRF_GRA }, // 27
	{ "ar1ptru3.14f",      0x080000, 0x139d7dc1, 6 | BRF_GRA }, // 28
	{ "ar1wavea.2l",       0x200000, 0xdbf64562, 7 | BRF_SND }, // 29 C352 Samples
	{ "alpiner_defaults.nv", 0x002000, 0xefbef3d8, 9 | BRF_PRG | BRF_ESS }, // 30 Default EEPROM
};

STDROMPICKEXT(alpinerc, alpinerc, system22)
STD_ROM_FN(alpinerc)

static const S22RomLoad alpinercLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 17, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 29, REG_C352,    0x0000000, 0x200000, LD_NORMAL },
	{ 30, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig alpinercConfig = { alpinercLoad, sizeof(alpinercLoad) / sizeof(alpinercLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_ALPINE_RACER };

static INT32 alpinercInit()
{
	return DrvInit(&alpinercConfig);
}

struct BurnDriver BurnDrvAlpinerc = {
	"alpinerc", "alpinerd", "system22", NULL, "1994",
	"Alpine Racer (World, AR2 Ver.C)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SPORTSMISC, 0,
	NULL, alpinercRomInfo, alpinercRomName, NULL, NULL, NULL, NULL, AlpinerInputInfo, AlpinerDIPInfo,
	alpinercInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Alpine Racer (Japan, AR1 Ver.C)

static struct BurnRomInfo alpinerjcRomDesc[] = {
	{ "ar1verc.1",         0x200000, 0x8a87dc27, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "ar1verc.2",         0x200000, 0x5f4f5615, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "ar1datab.8k",       0x080000, 0xc26306f8, 2 | BRF_PRG | BRF_ESS }, //  2 MCU Data
	{ "ar1scg0.12f",       0x200000, 0xe7be830a, 3 | BRF_GRA }, //  3 Sprites
	{ "ar1scg1.10f",       0x200000, 0x8f15a686, 3 | BRF_GRA }, //  4
	{ "ar1cg0.8d",         0x200000, 0x93f3a9d9, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "ar1cg1.10d",        0x200000, 0x39828c8b, 4 | BRF_GRA }, //  6
	{ "ar1cg2.12d",        0x200000, 0xf7b058d1, 4 | BRF_GRA }, //  7
	{ "ar1cg3.13d",        0x200000, 0xc28a3d2a, 4 | BRF_GRA }, //  8
	{ "ar1cg4.14d",        0x200000, 0xabdb161f, 4 | BRF_GRA }, //  9
	{ "ar1cg5.16d",        0x200000, 0x2381cfea, 4 | BRF_GRA }, // 10
	{ "ar1cg6.18d",        0x200000, 0xca0b6d23, 4 | BRF_GRA }, // 11
	{ "ar1cg7.19d",        0x200000, 0xffb9f9f9, 4 | BRF_GRA }, // 12
	{ "ar1ccrl.3d",        0x200000, 0x17387b2c, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "ar1ccrh.1d",        0x080000, 0xee7a4803, 5 | BRF_GRA }, // 14
	{ "ar1ptrl0.18k",      0x080000, 0x82405108, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "ar1ptrm0.18j",      0x080000, 0x64bd6620, 6 | BRF_GRA }, // 16
	{ "ar1ptru0.18f",      0x080000, 0x26d88467, 6 | BRF_GRA }, // 17
	{ "ar1ptrl1.16k",      0x080000, 0x8739b09c, 6 | BRF_GRA }, // 18
	{ "ar1ptrm1.16j",      0x080000, 0x2232f0a5, 6 | BRF_GRA }, // 19
	{ "ar1ptru1.16f",      0x080000, 0xc5e2c208, 6 | BRF_GRA }, // 20
	{ "ar1ptrl2.15k",      0x080000, 0xbda693a9, 6 | BRF_GRA }, // 21
	{ "ar1ptrm2.15j",      0x080000, 0x8ee14e6f, 6 | BRF_GRA }, // 22
	{ "ar1ptru2.15f",      0x080000, 0x1321ec59, 6 | BRF_GRA }, // 23
	{ "ar1ptrl3.14k",      0x080000, 0x82797405, 6 | BRF_GRA }, // 24
	{ "ar1ptrm3.14j",      0x080000, 0x1094a970, 6 | BRF_GRA }, // 25
	{ "ar1ptru3.14f",      0x080000, 0x139d7dc1, 6 | BRF_GRA }, // 26
	{ "ar1wavea.2l",       0x200000, 0xdbf64562, 7 | BRF_SND }, // 27 C352 Samples
	{ "alpiner_defaults.nv", 0x002000, 0xefbef3d8, 9 | BRF_PRG | BRF_ESS }, // 28 Default EEPROM
};

STDROMPICKEXT(alpinerjc, alpinerjc, system22)
STD_ROM_FN(alpinerjc)

static const S22RomLoad alpinerjcLoad[] = {
	{  0, REG_MAIN,    0x0000002, 0x200000, LD_32WORDSWAP },
	{  1, REG_MAIN,    0x0000000, 0x200000, LD_32WORDSWAP },
	{  2, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  3, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  4, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 27, REG_C352,    0x0000000, 0x200000, LD_NORMAL },
	{ 28, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig alpinerjcConfig = { alpinerjcLoad, sizeof(alpinerjcLoad) / sizeof(alpinerjcLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_ALPINE_RACER };

static INT32 alpinerjcInit()
{
	return DrvInit(&alpinerjcConfig);
}

struct BurnDriver BurnDrvAlpinerjc = {
	"alpinerjc", "alpinerd", "system22", NULL, "1994",
	"Alpine Racer (Japan, AR1 Ver.C)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SPORTSMISC, 0,
	NULL, alpinerjcRomInfo, alpinerjcRomName, NULL, NULL, NULL, NULL, AlpinerInputInfo, AlpinerDIPInfo,
	alpinerjcInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Air Combat 22 (Japan, ACS1 Ver.B)

static struct BurnRomInfo airco22bRomDesc[] = {
	{ "acs1verb.1",        0x100000, 0x062c4f61, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "acs1verb.2",        0x100000, 0x8ae69711, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "acs1verb.3",        0x100000, 0x71738e67, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "acs1verb.4",        0x100000, 0x3b193add, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "acs1data.8k",       0x080000, 0x33824bc9, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "acs1scg0.12f",      0x200000, 0xe5235404, 3 | BRF_GRA }, //  5 Sprites
	{ "acs1scg1.10f",      0x200000, 0x828e91e7, 3 | BRF_GRA }, //  6
	{ "acs1cg0.8d",        0x200000, 0x1f31343e, 4 | BRF_GRA }, //  7 Texture Tiles
	{ "acs1cg1.10d",       0x200000, 0xccd5481d, 4 | BRF_GRA }, //  8
	{ "acs1cg2.12d",       0x200000, 0x14e5d0d2, 4 | BRF_GRA }, //  9
	{ "acs1cg3.13d",       0x200000, 0x1a7bcc16, 4 | BRF_GRA }, // 10
	{ "acs1cg4.14d",       0x200000, 0x1920b7fb, 4 | BRF_GRA }, // 11
	{ "acs1cg5.16d",       0x200000, 0x3dd109b7, 4 | BRF_GRA }, // 12
	{ "acs1cg6.18d",       0x200000, 0xec71c8a3, 4 | BRF_GRA }, // 13
	{ "acs1cg7.19d",       0x200000, 0x82271757, 4 | BRF_GRA }, // 14
	{ "acs1ccrl.3d",       0x200000, 0x07088ba1, 5 | BRF_GRA }, // 15 Texture Tilemap
	{ "acs1ccrh.1d",       0x080000, 0x62936af6, 5 | BRF_GRA }, // 16
	{ "acs1ptl0.18k",      0x080000, 0xbd5896c7, 6 | BRF_GRA }, // 17 Point ROM (3D Models)
	{ "acs1ptm0.18j",      0x080000, 0x949b6c58, 6 | BRF_GRA }, // 18
	{ "acs1ptu0.18f",      0x080000, 0x746b3084, 6 | BRF_GRA }, // 19
	{ "acs1ptl1.16k",      0x080000, 0xe583b975, 6 | BRF_GRA }, // 20
	{ "acs1ptm1.16j",      0x080000, 0x8b2b99d9, 6 | BRF_GRA }, // 21
	{ "acs1ptu1.16f",      0x080000, 0xb44f1d3b, 6 | BRF_GRA }, // 22
	{ "acs1ptl2.15k",      0x080000, 0x802d737a, 6 | BRF_GRA }, // 23
	{ "acs1ptm2.15j",      0x080000, 0xf1515080, 6 | BRF_GRA }, // 24
	{ "acs1ptu2.15f",      0x080000, 0xfdd2d778, 6 | BRF_GRA }, // 25
	{ "acs1ptl3.14k",      0x080000, 0xfe556ecb, 6 | BRF_GRA }, // 26
	{ "acs1ptm3.14j",      0x080000, 0xe364f4aa, 6 | BRF_GRA }, // 27
	{ "acs1ptu3.14f",      0x080000, 0x38b425d4, 6 | BRF_GRA }, // 28
	{ "acs1wav0.1",        0x400000, 0x52fb9762, 7 | BRF_SND }, // 29 C352 Samples
	{ "acs1wav1.2",        0x400000, 0xb568dca2, 7 | BRF_SND }, // 30
};

STDROMPICKEXT(airco22b, airco22b, system22)
STD_ROM_FN(airco22b)

static const S22RomLoad airco22bLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 17, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 29, REG_C352,    0x0400000, 0x400000, LD_NORMAL },
	{ 30, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
};

static const S22GameConfig airco22bConfig = { airco22bLoad, sizeof(airco22bLoad) / sizeof(airco22bLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_AIR_COMBAT22 };

static INT32 airco22bInit()
{
	return DrvInit(&airco22bConfig);
}

struct BurnDriver BurnDrvAirco22b = {
	"airco22b", NULL, "system22", NULL, "1995",
	"Air Combat 22 (Japan, ACS1 Ver.B)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SIM | GBF_SHOOT, 0,
	NULL, airco22bRomInfo, airco22bRomName, NULL, NULL, NULL, NULL, Airco22InputInfo, Airco22DIPInfo,
	airco22bInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Cyber Cycles (World, CB2 Ver.C)

static struct BurnRomInfo cybrcyccRomDesc[] = {
	{ "cb2verc.1",         0x100000, 0xa8e07a14, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "cb2verc.2",         0x100000, 0x054c504f, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "cb2verc.3",         0x100000, 0x47e6306c, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "cb2verc.4",         0x100000, 0x398426e4, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "cb1datab.8k",       0x080000, 0xe2404221, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "cb1scg0.12f",       0x200000, 0x7aaca90d, 3 | BRF_GRA }, //  5 Sprites
	{ "cb1cg0.8d",         0x200000, 0x762a47a0, 4 | BRF_GRA }, //  6 Texture Tiles
	{ "cb1cg1.10d",        0x200000, 0xdf92c3e6, 4 | BRF_GRA }, //  7
	{ "cb1cg2.12d",        0x200000, 0x07bc508e, 4 | BRF_GRA }, //  8
	{ "cb1cg3.13d",        0x200000, 0x50c86dea, 4 | BRF_GRA }, //  9
	{ "cb1cg4.14d",        0x200000, 0xe93b8894, 4 | BRF_GRA }, // 10
	{ "cb1cg5.16d",        0x200000, 0x9ee610a1, 4 | BRF_GRA }, // 11
	{ "cb1cg6.18d",        0x200000, 0xddc3b5cc, 4 | BRF_GRA }, // 12
	{ "cb1ccrl.3d",        0x200000, 0x2f171c48, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "cb1ccrh.1d",        0x080000, 0x86124b93, 5 | BRF_GRA }, // 14
	{ "cb1ptrl0.18k",      0x080000, 0xf1393a03, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "cb1ptrm0.18j",      0x080000, 0xf4eece49, 6 | BRF_GRA }, // 16
	{ "cb1ptru0.18f",      0x080000, 0x58d35341, 6 | BRF_GRA }, // 17
	{ "cb1ptrl1.16k",      0x080000, 0x2ad51de7, 6 | BRF_GRA }, // 18
	{ "cb1ptrm1.16j",      0x080000, 0x5f3cbd7d, 6 | BRF_GRA }, // 19
	{ "cb1ptru1.16f",      0x080000, 0xf4d005b0, 6 | BRF_GRA }, // 20
	{ "cb1ptrl2.15k",      0x080000, 0x78f77c0d, 6 | BRF_GRA }, // 21
	{ "cb1ptrm2.15j",      0x080000, 0x02c7e4af, 6 | BRF_GRA }, // 22
	{ "cb1ptru2.15f",      0x080000, 0x68ffcd50, 6 | BRF_GRA }, // 23
	{ "cb1ptrl3.14k",      0x080000, 0x804bfb4a, 6 | BRF_GRA }, // 24
	{ "cb1ptrm3.14j",      0x080000, 0xace3123b, 6 | BRF_GRA }, // 25
	{ "cb1ptru3.14f",      0x080000, 0xd89c1c2b, 6 | BRF_GRA }, // 26
	{ "cb1wavea.2l",       0x400000, 0xb79a624d, 7 | BRF_SND }, // 27 C352 Samples
	{ "cb1waveb.1l",       0x200000, 0x33bf08f6, 7 | BRF_SND }, // 28
	{ "cybrcycc_defaults.nv", 0x002000, 0x57fbd7d3, 9 | BRF_PRG | BRF_ESS }, // 29 Default EEPROM
};

STDROMPICKEXT(cybrcycc, cybrcycc, system22)
STD_ROM_FN(cybrcycc)

static const S22RomLoad cybrcyccLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 27, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 28, REG_C352,    0x0800000, 0x200000, LD_NORMAL },
	{ 29, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig cybrcyccConfig = { cybrcyccLoad, sizeof(cybrcyccLoad) / sizeof(cybrcyccLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_CYBER_CYCLES };

static INT32 cybrcyccInit()
{
	return DrvInit(&cybrcyccConfig);
}

struct BurnDriver BurnDrvCybrcycc = {
	"cybrcycc", NULL, "system22", NULL, "1995",
	"Cyber Cycles (World, CB2 Ver.C)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, cybrcyccRomInfo, cybrcyccRomName, NULL, NULL, NULL, NULL, CybrcyccInputInfo, CybrcyccDIPInfo,
	cybrcyccInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Cyber Cycles (Japan, CB1 Ver.C)

static struct BurnRomInfo cybrcyccjRomDesc[] = {
	{ "cb1verc.1",         0x100000, 0x91166c69, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "cb1verc.2",         0x100000, 0xb2e25e15, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "cb1verc.3",         0x100000, 0x97fa2f39, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "cb1verc.4",         0x100000, 0x529bd227, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "cb1datab.8k",       0x080000, 0xe2404221, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "cb1scg0.12f",       0x200000, 0x7aaca90d, 3 | BRF_GRA }, //  5 Sprites
	{ "cb1cg0.8d",         0x200000, 0x762a47a0, 4 | BRF_GRA }, //  6 Texture Tiles
	{ "cb1cg1.10d",        0x200000, 0xdf92c3e6, 4 | BRF_GRA }, //  7
	{ "cb1cg2.12d",        0x200000, 0x07bc508e, 4 | BRF_GRA }, //  8
	{ "cb1cg3.13d",        0x200000, 0x50c86dea, 4 | BRF_GRA }, //  9
	{ "cb1cg4.14d",        0x200000, 0xe93b8894, 4 | BRF_GRA }, // 10
	{ "cb1cg5.16d",        0x200000, 0x9ee610a1, 4 | BRF_GRA }, // 11
	{ "cb1cg6.18d",        0x200000, 0xddc3b5cc, 4 | BRF_GRA }, // 12
	{ "cb1ccrl.3d",        0x200000, 0x2f171c48, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "cb1ccrh.1d",        0x080000, 0x86124b93, 5 | BRF_GRA }, // 14
	{ "cb1ptrl0.18k",      0x080000, 0xf1393a03, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "cb1ptrm0.18j",      0x080000, 0xf4eece49, 6 | BRF_GRA }, // 16
	{ "cb1ptru0.18f",      0x080000, 0x58d35341, 6 | BRF_GRA }, // 17
	{ "cb1ptrl1.16k",      0x080000, 0x2ad51de7, 6 | BRF_GRA }, // 18
	{ "cb1ptrm1.16j",      0x080000, 0x5f3cbd7d, 6 | BRF_GRA }, // 19
	{ "cb1ptru1.16f",      0x080000, 0xf4d005b0, 6 | BRF_GRA }, // 20
	{ "cb1ptrl2.15k",      0x080000, 0x78f77c0d, 6 | BRF_GRA }, // 21
	{ "cb1ptrm2.15j",      0x080000, 0x02c7e4af, 6 | BRF_GRA }, // 22
	{ "cb1ptru2.15f",      0x080000, 0x68ffcd50, 6 | BRF_GRA }, // 23
	{ "cb1ptrl3.14k",      0x080000, 0x804bfb4a, 6 | BRF_GRA }, // 24
	{ "cb1ptrm3.14j",      0x080000, 0xace3123b, 6 | BRF_GRA }, // 25
	{ "cb1ptru3.14f",      0x080000, 0xd89c1c2b, 6 | BRF_GRA }, // 26
	{ "cb1wavea.2l",       0x400000, 0xb79a624d, 7 | BRF_SND }, // 27 C352 Samples
	{ "cb1waveb.1l",       0x200000, 0x33bf08f6, 7 | BRF_SND }, // 28
	{ "cybrcycc_defaults.nv", 0x002000, 0x57fbd7d3, 9 | BRF_PRG | BRF_ESS }, // 29 Default EEPROM
};

STDROMPICKEXT(cybrcyccj, cybrcyccj, system22)
STD_ROM_FN(cybrcyccj)

static const S22RomLoad cybrcyccjLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 27, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 28, REG_C352,    0x0800000, 0x200000, LD_NORMAL },
	{ 29, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig cybrcyccjConfig = { cybrcyccjLoad, sizeof(cybrcyccjLoad) / sizeof(cybrcyccjLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_CYBER_CYCLES };

static INT32 cybrcyccjInit()
{
	return DrvInit(&cybrcyccjConfig);
}

struct BurnDriver BurnDrvCybrcyccj = {
	"cybrcyccj", "cybrcycc", "system22", NULL, "1995",
	"Cyber Cycles (Japan, CB1 Ver.C)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, cybrcyccjRomInfo, cybrcyccjRomName, NULL, NULL, NULL, NULL, CybrcyccInputInfo, CybrcyccDIPInfo,
	cybrcyccjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Dirt Dash (World, DT2 Ver.C)

static struct BurnRomInfo dirtdashRomDesc[] = {
	{ "dt2verc.rom1",      0x100000, 0xb2d7916c, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "dt2verc.rom2",      0x100000, 0x5dc040d1, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "dt2verc.rom3",      0x100000, 0xa55157e1, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "dt2verc.rom4",      0x100000, 0xf3a9bedb, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "dt1dataa.8k",       0x080000, 0x9bcdea21, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "dt1scg0.12f",       0x200000, 0xa09b5760, 3 | BRF_GRA }, //  5 Sprites
	{ "dt1scg1.10f",       0x200000, 0xf9ac8111, 3 | BRF_GRA }, //  6
	{ "dt1cg0.8d",         0x200000, 0x10ab95e0, 4 | BRF_GRA }, //  7 Texture Tiles
	{ "dt1cg1.10d",        0x200000, 0xd9f1ba53, 4 | BRF_GRA }, //  8
	{ "dt1cg2.12d",        0x200000, 0xbd8b1e0b, 4 | BRF_GRA }, //  9
	{ "dt1cg3.13d",        0x200000, 0xba960663, 4 | BRF_GRA }, // 10
	{ "dt1cg4.14d",        0x200000, 0x424b9652, 4 | BRF_GRA }, // 11
	{ "dt1cg5.16d",        0x200000, 0x29516626, 4 | BRF_GRA }, // 12
	{ "dt1cg6.18d",        0x200000, 0xe6fa7180, 4 | BRF_GRA }, // 13
	{ "dt1cg7.19d",        0x200000, 0x2ca19153, 4 | BRF_GRA }, // 14
	{ "dt1ccrl.3d",        0x200000, 0xe536b313, 5 | BRF_GRA }, // 15 Texture Tilemap
	{ "dt1ccrh.1d",        0x080000, 0xaf257064, 5 | BRF_GRA }, // 16
	{ "dt1ptrl0.18k",      0x080000, 0x4e0cac3a, 6 | BRF_GRA }, // 17 Point ROM (3D Models)
	{ "dt1ptrm0.18j",      0x080000, 0x41f34337, 6 | BRF_GRA }, // 18
	{ "dt1ptru0.18f",      0x080000, 0x4909bd7d, 6 | BRF_GRA }, // 19
	{ "dt1ptrl1.16k",      0x080000, 0x59ba9dba, 6 | BRF_GRA }, // 20
	{ "dt1ptrm1.16j",      0x080000, 0xf620fd41, 6 | BRF_GRA }, // 21
	{ "dt1ptru1.16f",      0x080000, 0x4a5097df, 6 | BRF_GRA }, // 22
	{ "dt1ptrl2.15k",      0x080000, 0xcfe80c67, 6 | BRF_GRA }, // 23
	{ "dt1ptrm2.15j",      0x080000, 0x71e6714d, 6 | BRF_GRA }, // 24
	{ "dt1ptru2.15f",      0x080000, 0x1171eaf5, 6 | BRF_GRA }, // 25
	{ "dt1wavea.2l",       0x400000, 0xcbd52e40, 7 | BRF_SND }, // 26 C352 Samples
	{ "dt1waveb.1l",       0x400000, 0x6b736f94, 7 | BRF_SND }, // 27
};

STDROMPICKEXT(dirtdash, dirtdash, system22)
STD_ROM_FN(dirtdash)

static const S22RomLoad dirtdashLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 17, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 26, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 27, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
};

static const S22GameConfig dirtdashConfig = { dirtdashLoad, sizeof(dirtdashLoad) / sizeof(dirtdashLoad[0]), 0x400000, 0x600000, 1, NAMCOS22_DIRT_DASH };

static INT32 dirtdashInit()
{
	return DrvInit(&dirtdashConfig);
}

struct BurnDriver BurnDrvDirtdash = {
	"dirtdash", NULL, "system22", NULL, "1995",
	"Dirt Dash (World, DT2 Ver.C)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, dirtdashRomInfo, dirtdashRomName, NULL, NULL, NULL, NULL, DirtdashInputInfo, DirtdashDIPInfo,
	dirtdashInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Dirt Dash (World, DT2 Ver.A)

static struct BurnRomInfo dirtdashaRomDesc[] = {
	{ "dt2vera.1",         0x200000, 0x402a3d73, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "dt2vera.2",         0x200000, 0x66ed140d, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "dt1dataa.8k",       0x080000, 0x9bcdea21, 2 | BRF_PRG | BRF_ESS }, //  2 MCU Data
	{ "dt1scg0.12f",       0x200000, 0xa09b5760, 3 | BRF_GRA }, //  3 Sprites
	{ "dt1scg1.10f",       0x200000, 0xf9ac8111, 3 | BRF_GRA }, //  4
	{ "dt1cg0.8d",         0x200000, 0x10ab95e0, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "dt1cg1.10d",        0x200000, 0xd9f1ba53, 4 | BRF_GRA }, //  6
	{ "dt1cg2.12d",        0x200000, 0xbd8b1e0b, 4 | BRF_GRA }, //  7
	{ "dt1cg3.13d",        0x200000, 0xba960663, 4 | BRF_GRA }, //  8
	{ "dt1cg4.14d",        0x200000, 0x424b9652, 4 | BRF_GRA }, //  9
	{ "dt1cg5.16d",        0x200000, 0x29516626, 4 | BRF_GRA }, // 10
	{ "dt1cg6.18d",        0x200000, 0xe6fa7180, 4 | BRF_GRA }, // 11
	{ "dt1cg7.19d",        0x200000, 0x2ca19153, 4 | BRF_GRA }, // 12
	{ "dt1ccrl.3d",        0x200000, 0xe536b313, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "dt1ccrh.1d",        0x080000, 0xaf257064, 5 | BRF_GRA }, // 14
	{ "dt1ptrl0.18k",      0x080000, 0x4e0cac3a, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "dt1ptrm0.18j",      0x080000, 0x41f34337, 6 | BRF_GRA }, // 16
	{ "dt1ptru0.18f",      0x080000, 0x4909bd7d, 6 | BRF_GRA }, // 17
	{ "dt1ptrl1.16k",      0x080000, 0x59ba9dba, 6 | BRF_GRA }, // 18
	{ "dt1ptrm1.16j",      0x080000, 0xf620fd41, 6 | BRF_GRA }, // 19
	{ "dt1ptru1.16f",      0x080000, 0x4a5097df, 6 | BRF_GRA }, // 20
	{ "dt1ptrl2.15k",      0x080000, 0xcfe80c67, 6 | BRF_GRA }, // 21
	{ "dt1ptrm2.15j",      0x080000, 0x71e6714d, 6 | BRF_GRA }, // 22
	{ "dt1ptru2.15f",      0x080000, 0x1171eaf5, 6 | BRF_GRA }, // 23
	{ "dt1wavea.2l",       0x400000, 0xcbd52e40, 7 | BRF_SND }, // 24 C352 Samples
	{ "dt1waveb.1l",       0x400000, 0x6b736f94, 7 | BRF_SND }, // 25
};

STDROMPICKEXT(dirtdasha, dirtdasha, system22)
STD_ROM_FN(dirtdasha)

static const S22RomLoad dirtdashaLoad[] = {
	{  0, REG_MAIN,    0x0000002, 0x200000, LD_32WORDSWAP },
	{  1, REG_MAIN,    0x0000000, 0x200000, LD_32WORDSWAP },
	{  2, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  3, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  4, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 25, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
};

static const S22GameConfig dirtdashaConfig = { dirtdashaLoad, sizeof(dirtdashaLoad) / sizeof(dirtdashaLoad[0]), 0x400000, 0x600000, 1, NAMCOS22_DIRT_DASH };

static INT32 dirtdashaInit()
{
	return DrvInit(&dirtdashaConfig);
}

struct BurnDriver BurnDrvDirtdasha = {
	"dirtdasha", "dirtdash", "system22", NULL, "1995",
	"Dirt Dash (World, DT2 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, dirtdashaRomInfo, dirtdashaRomName, NULL, NULL, NULL, NULL, DirtdashInputInfo, DirtdashDIPInfo,
	dirtdashaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Dirt Dash (World, DT2 Ver.B)

static struct BurnRomInfo dirtdashbRomDesc[] = {
	{ "dt2verb.rom1",      0x100000, 0xd133c6d7, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "dt2verb.rom2",      0x100000, 0xba4d7626, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "dt2verb.rom3",      0x100000, 0xf0d9aff2, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "dt2verb.rom4",      0x100000, 0x9a80fc82, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "dt1dataa.8k",       0x080000, 0x9bcdea21, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "dt1scg0.12f",       0x200000, 0xa09b5760, 3 | BRF_GRA }, //  5 Sprites
	{ "dt1scg1.10f",       0x200000, 0xf9ac8111, 3 | BRF_GRA }, //  6
	{ "dt1cg0.8d",         0x200000, 0x10ab95e0, 4 | BRF_GRA }, //  7 Texture Tiles
	{ "dt1cg1.10d",        0x200000, 0xd9f1ba53, 4 | BRF_GRA }, //  8
	{ "dt1cg2.12d",        0x200000, 0xbd8b1e0b, 4 | BRF_GRA }, //  9
	{ "dt1cg3.13d",        0x200000, 0xba960663, 4 | BRF_GRA }, // 10
	{ "dt1cg4.14d",        0x200000, 0x424b9652, 4 | BRF_GRA }, // 11
	{ "dt1cg5.16d",        0x200000, 0x29516626, 4 | BRF_GRA }, // 12
	{ "dt1cg6.18d",        0x200000, 0xe6fa7180, 4 | BRF_GRA }, // 13
	{ "dt1cg7.19d",        0x200000, 0x2ca19153, 4 | BRF_GRA }, // 14
	{ "dt1ccrl.3d",        0x200000, 0xe536b313, 5 | BRF_GRA }, // 15 Texture Tilemap
	{ "dt1ccrh.1d",        0x080000, 0xaf257064, 5 | BRF_GRA }, // 16
	{ "dt1ptrl0.18k",      0x080000, 0x4e0cac3a, 6 | BRF_GRA }, // 17 Point ROM (3D Models)
	{ "dt1ptrm0.18j",      0x080000, 0x41f34337, 6 | BRF_GRA }, // 18
	{ "dt1ptru0.18f",      0x080000, 0x4909bd7d, 6 | BRF_GRA }, // 19
	{ "dt1ptrl1.16k",      0x080000, 0x59ba9dba, 6 | BRF_GRA }, // 20
	{ "dt1ptrm1.16j",      0x080000, 0xf620fd41, 6 | BRF_GRA }, // 21
	{ "dt1ptru1.16f",      0x080000, 0x4a5097df, 6 | BRF_GRA }, // 22
	{ "dt1ptrl2.15k",      0x080000, 0xcfe80c67, 6 | BRF_GRA }, // 23
	{ "dt1ptrm2.15j",      0x080000, 0x71e6714d, 6 | BRF_GRA }, // 24
	{ "dt1ptru2.15f",      0x080000, 0x1171eaf5, 6 | BRF_GRA }, // 25
	{ "dt1wavea.2l",       0x400000, 0xcbd52e40, 7 | BRF_SND }, // 26 C352 Samples
	{ "dt1waveb.1l",       0x400000, 0x6b736f94, 7 | BRF_SND }, // 27
};

STDROMPICKEXT(dirtdashb, dirtdashb, system22)
STD_ROM_FN(dirtdashb)

static const S22RomLoad dirtdashbLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 17, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 26, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 27, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
};

static const S22GameConfig dirtdashbConfig = { dirtdashbLoad, sizeof(dirtdashbLoad) / sizeof(dirtdashbLoad[0]), 0x400000, 0x600000, 1, NAMCOS22_DIRT_DASH };

static INT32 dirtdashbInit()
{
	return DrvInit(&dirtdashbConfig);
}

struct BurnDriver BurnDrvDirtdashb = {
	"dirtdashb", "dirtdash", "system22", NULL, "1995",
	"Dirt Dash (World, DT2 Ver.B)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, dirtdashbRomInfo, dirtdashbRomName, NULL, NULL, NULL, NULL, DirtdashInputInfo, DirtdashDIPInfo,
	dirtdashbInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Dirt Dash (Japan, DT1 Ver.A)

static struct BurnRomInfo dirtdashjRomDesc[] = {
	{ "dt1vera.1",         0x200000, 0x057b280b, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "dt1vera.2",         0x200000, 0x82f822d2, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "dt1dataa.8k",       0x080000, 0x9bcdea21, 2 | BRF_PRG | BRF_ESS }, //  2 MCU Data
	{ "dt1scg0.12f",       0x200000, 0xa09b5760, 3 | BRF_GRA }, //  3 Sprites
	{ "dt1scg1.10f",       0x200000, 0xf9ac8111, 3 | BRF_GRA }, //  4
	{ "dt1cg0.8d",         0x200000, 0x10ab95e0, 4 | BRF_GRA }, //  5 Texture Tiles
	{ "dt1cg1.10d",        0x200000, 0xd9f1ba53, 4 | BRF_GRA }, //  6
	{ "dt1cg2.12d",        0x200000, 0xbd8b1e0b, 4 | BRF_GRA }, //  7
	{ "dt1cg3.13d",        0x200000, 0xba960663, 4 | BRF_GRA }, //  8
	{ "dt1cg4.14d",        0x200000, 0x424b9652, 4 | BRF_GRA }, //  9
	{ "dt1cg5.16d",        0x200000, 0x29516626, 4 | BRF_GRA }, // 10
	{ "dt1cg6.18d",        0x200000, 0xe6fa7180, 4 | BRF_GRA }, // 11
	{ "dt1cg7.19d",        0x200000, 0x2ca19153, 4 | BRF_GRA }, // 12
	{ "dt1ccrl.3d",        0x200000, 0xe536b313, 5 | BRF_GRA }, // 13 Texture Tilemap
	{ "dt1ccrh.1d",        0x080000, 0xaf257064, 5 | BRF_GRA }, // 14
	{ "dt1ptrl0.18k",      0x080000, 0x4e0cac3a, 6 | BRF_GRA }, // 15 Point ROM (3D Models)
	{ "dt1ptrm0.18j",      0x080000, 0x41f34337, 6 | BRF_GRA }, // 16
	{ "dt1ptru0.18f",      0x080000, 0x4909bd7d, 6 | BRF_GRA }, // 17
	{ "dt1ptrl1.16k",      0x080000, 0x59ba9dba, 6 | BRF_GRA }, // 18
	{ "dt1ptrm1.16j",      0x080000, 0xf620fd41, 6 | BRF_GRA }, // 19
	{ "dt1ptru1.16f",      0x080000, 0x4a5097df, 6 | BRF_GRA }, // 20
	{ "dt1ptrl2.15k",      0x080000, 0xcfe80c67, 6 | BRF_GRA }, // 21
	{ "dt1ptrm2.15j",      0x080000, 0x71e6714d, 6 | BRF_GRA }, // 22
	{ "dt1ptru2.15f",      0x080000, 0x1171eaf5, 6 | BRF_GRA }, // 23
	{ "dt1wavea.2l",       0x400000, 0xcbd52e40, 7 | BRF_SND }, // 24 C352 Samples
	{ "dt1waveb.1l",       0x400000, 0x6b736f94, 7 | BRF_SND }, // 25
};

STDROMPICKEXT(dirtdashj, dirtdashj, system22)
STD_ROM_FN(dirtdashj)

static const S22RomLoad dirtdashjLoad[] = {
	{  0, REG_MAIN,    0x0000002, 0x200000, LD_32WORDSWAP },
	{  1, REG_MAIN,    0x0000000, 0x200000, LD_32WORDSWAP },
	{  2, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  3, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  4, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  5, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 15, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 24, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 25, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
};

static const S22GameConfig dirtdashjConfig = { dirtdashjLoad, sizeof(dirtdashjLoad) / sizeof(dirtdashjLoad[0]), 0x400000, 0x600000, 1, NAMCOS22_DIRT_DASH };

static INT32 dirtdashjInit()
{
	return DrvInit(&dirtdashjConfig);
}

struct BurnDriver BurnDrvDirtdashj = {
	"dirtdashj", "dirtdash", "system22", NULL, "1995",
	"Dirt Dash (Japan, DT1 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, dirtdashjRomInfo, dirtdashjRomName, NULL, NULL, NULL, NULL, DirtdashInputInfo, DirtdashDIPInfo,
	dirtdashjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Time Crisis (World, TS2 Ver.B)

static struct BurnRomInfo timecrisRomDesc[] = {
	{ "ts2verb.1",         0x100000, 0x29b377f7, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "ts2verb.2",         0x100000, 0x79512e25, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "ts2verb.3",         0x100000, 0x9f4ced33, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "ts2verb.4",         0x100000, 0x3e0cfb38, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "ts1data.8k",        0x080000, 0xe68aa973, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "ts1scg0.12f",       0x200000, 0x14a3674d, 3 | BRF_GRA }, //  5 Sprites
	{ "ts1scg1.10f",       0x200000, 0x11791dbf, 3 | BRF_GRA }, //  6
	{ "ts1scg2.8f",        0x200000, 0xd630fff9, 3 | BRF_GRA }, //  7
	{ "ts1scg3.7f",        0x200000, 0x1a62f015, 3 | BRF_GRA }, //  8
	{ "ts1scg4.5f",        0x200000, 0x511b8dd6, 3 | BRF_GRA }, //  9
	{ "ts1scg5.3f",        0x200000, 0x553bb246, 3 | BRF_GRA }, // 10
	{ "ts1cg0.8d",         0x200000, 0xde07b22c, 4 | BRF_GRA }, // 11 Texture Tiles
	{ "ts1cg1.10d",        0x200000, 0x992d26f6, 4 | BRF_GRA }, // 12
	{ "ts1cg2.12d",        0x200000, 0x6273954f, 4 | BRF_GRA }, // 13
	{ "ts1cg3.13d",        0x200000, 0x38171f24, 4 | BRF_GRA }, // 14
	{ "ts1cg4.14d",        0x200000, 0x51f09856, 4 | BRF_GRA }, // 15
	{ "ts1cg5.16d",        0x200000, 0x4cd9fd79, 4 | BRF_GRA }, // 16
	{ "ts1cg6.18d",        0x200000, 0xf17f2ec9, 4 | BRF_GRA }, // 17
	{ "ts1ccrl.3d",        0x200000, 0x56cad2df, 5 | BRF_GRA }, // 18 Texture Tilemap
	{ "ts1ccrh.1d",        0x080000, 0xa1cc3741, 5 | BRF_GRA }, // 19
	{ "ts1ptrl0.18k",      0x080000, 0xe5f2d275, 6 | BRF_GRA }, // 20 Point ROM (3D Models)
	{ "ts1ptrl1.16k",      0x080000, 0x2bba3800, 6 | BRF_GRA }, // 21
	{ "ts1ptrl2.15k",      0x080000, 0xd4441c08, 6 | BRF_GRA }, // 22
	{ "ts1ptrm0.18j",      0x080000, 0x8aea02ba, 6 | BRF_GRA }, // 23
	{ "ts1ptrm1.16j",      0x080000, 0xbccf19bc, 6 | BRF_GRA }, // 24
	{ "ts1ptrm2.15j",      0x080000, 0x7280be31, 6 | BRF_GRA }, // 25
	{ "ts1ptru0.18f",      0x080000, 0xc30d6332, 6 | BRF_GRA }, // 26
	{ "ts1ptru1.16f",      0x080000, 0x993cde84, 6 | BRF_GRA }, // 27
	{ "ts1ptru2.15f",      0x080000, 0x7cb25c73, 6 | BRF_GRA }, // 28
	{ "ts1wavea.2l",       0x400000, 0xd1123301, 7 | BRF_SND }, // 29 C352 Samples
	{ "ts1waveb.1l",       0x200000, 0xbf4d7272, 7 | BRF_SND }, // 30
};

STDROMPICKEXT(timecris, timecris, system22)
STD_ROM_FN(timecris)

static const S22RomLoad timecrisLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_SPRITE,  0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_SPRITE,  0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_SPRITE,  0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_SPRITE,  0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 17, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 18, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 19, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 20, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 29, REG_C352,    0x0000000, 0x400000, LD_WORDSWAP },
	{ 30, REG_C352,    0x0800000, 0x200000, LD_NORMAL },
};

static const S22GameConfig timecrisConfig = { timecrisLoad, sizeof(timecrisLoad) / sizeof(timecrisLoad[0]), 0x400000, 0x600000, 1, NAMCOS22_TIME_CRISIS };

static INT32 timecrisInit()
{
	return DrvInit(&timecrisConfig);
}

struct BurnDriver BurnDrvTimecris = {
	"timecris", NULL, "system22", NULL, "1996",
	"Time Crisis (World, TS2 Ver.B)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, timecrisRomInfo, timecrisRomName, NULL, NULL, NULL, NULL, TimecrisInputInfo, TimecrisDIPInfo,
	timecrisInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Time Crisis (World, TS2 Ver.A)

static struct BurnRomInfo timecrisaRomDesc[] = {
	{ "ts2vera.1",         0x200000, 0xd57eb74b, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "ts2vera.2",         0x200000, 0x671588af, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "ts1data.8k",        0x080000, 0xe68aa973, 2 | BRF_PRG | BRF_ESS }, //  2 MCU Data
	{ "ts1scg0.12f",       0x200000, 0x14a3674d, 3 | BRF_GRA }, //  3 Sprites
	{ "ts1scg1.10f",       0x200000, 0x11791dbf, 3 | BRF_GRA }, //  4
	{ "ts1scg2.8f",        0x200000, 0xd630fff9, 3 | BRF_GRA }, //  5
	{ "ts1scg3.7f",        0x200000, 0x1a62f015, 3 | BRF_GRA }, //  6
	{ "ts1scg4.5f",        0x200000, 0x511b8dd6, 3 | BRF_GRA }, //  7
	{ "ts1scg5.3f",        0x200000, 0x553bb246, 3 | BRF_GRA }, //  8
	{ "ts1cg0.8d",         0x200000, 0xde07b22c, 4 | BRF_GRA }, //  9 Texture Tiles
	{ "ts1cg1.10d",        0x200000, 0x992d26f6, 4 | BRF_GRA }, // 10
	{ "ts1cg2.12d",        0x200000, 0x6273954f, 4 | BRF_GRA }, // 11
	{ "ts1cg3.13d",        0x200000, 0x38171f24, 4 | BRF_GRA }, // 12
	{ "ts1cg4.14d",        0x200000, 0x51f09856, 4 | BRF_GRA }, // 13
	{ "ts1cg5.16d",        0x200000, 0x4cd9fd79, 4 | BRF_GRA }, // 14
	{ "ts1cg6.18d",        0x200000, 0xf17f2ec9, 4 | BRF_GRA }, // 15
	{ "ts1ccrl.3d",        0x200000, 0x56cad2df, 5 | BRF_GRA }, // 16 Texture Tilemap
	{ "ts1ccrh.1d",        0x080000, 0xa1cc3741, 5 | BRF_GRA }, // 17
	{ "ts1ptrl0.18k",      0x080000, 0xe5f2d275, 6 | BRF_GRA }, // 18 Point ROM (3D Models)
	{ "ts1ptrl1.16k",      0x080000, 0x2bba3800, 6 | BRF_GRA }, // 19
	{ "ts1ptrl2.15k",      0x080000, 0xd4441c08, 6 | BRF_GRA }, // 20
	{ "ts1ptrm0.18j",      0x080000, 0x8aea02ba, 6 | BRF_GRA }, // 21
	{ "ts1ptrm1.16j",      0x080000, 0xbccf19bc, 6 | BRF_GRA }, // 22
	{ "ts1ptrm2.15j",      0x080000, 0x7280be31, 6 | BRF_GRA }, // 23
	{ "ts1ptru0.18f",      0x080000, 0xc30d6332, 6 | BRF_GRA }, // 24
	{ "ts1ptru1.16f",      0x080000, 0x993cde84, 6 | BRF_GRA }, // 25
	{ "ts1ptru2.15f",      0x080000, 0x7cb25c73, 6 | BRF_GRA }, // 26
	{ "ts1wavea.2l",       0x400000, 0xd1123301, 7 | BRF_SND }, // 27 C352 Samples
	{ "ts1waveb.1l",       0x200000, 0xbf4d7272, 7 | BRF_SND }, // 28
};

STDROMPICKEXT(timecrisa, timecrisa, system22)
STD_ROM_FN(timecrisa)

static const S22RomLoad timecrisaLoad[] = {
	{  0, REG_MAIN,    0x0000002, 0x200000, LD_32WORDSWAP },
	{  1, REG_MAIN,    0x0000000, 0x200000, LD_32WORDSWAP },
	{  2, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  3, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  4, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0400000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0600000, 0x200000, LD_NORMAL },
	{  7, REG_SPRITE,  0x0800000, 0x200000, LD_NORMAL },
	{  8, REG_SPRITE,  0x0a00000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 17, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 18, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 27, REG_C352,    0x0000000, 0x400000, LD_WORDSWAP },
	{ 28, REG_C352,    0x0800000, 0x200000, LD_NORMAL },
};

static const S22GameConfig timecrisaConfig = { timecrisaLoad, sizeof(timecrisaLoad) / sizeof(timecrisaLoad[0]), 0x400000, 0x600000, 1, NAMCOS22_TIME_CRISIS };

static INT32 timecrisaInit()
{
	return DrvInit(&timecrisaConfig);
}

struct BurnDriver BurnDrvTimecrisa = {
	"timecrisa", "timecris", "system22", NULL, "1996",
	"Time Crisis (World, TS2 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, timecrisaRomInfo, timecrisaRomName, NULL, NULL, NULL, NULL, TimecrisInputInfo, TimecrisDIPInfo,
	timecrisaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Time Crisis (Japan, TS1 Ver.B)

static struct BurnRomInfo timecrisjRomDesc[] = {
	{ "ts1verb.1",         0x100000, 0x17c7ba64, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "ts1verb.2",         0x100000, 0x77bacf13, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "ts1verb.3",         0x100000, 0xb68e62f3, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "ts1verb.4",         0x100000, 0x8ea2331f, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "ts1data.8k",        0x080000, 0xe68aa973, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "ts1scg0.12f",       0x200000, 0x14a3674d, 3 | BRF_GRA }, //  5 Sprites
	{ "ts1scg1.10f",       0x200000, 0x11791dbf, 3 | BRF_GRA }, //  6
	{ "ts1scg2.8f",        0x200000, 0xd630fff9, 3 | BRF_GRA }, //  7
	{ "ts1scg3.7f",        0x200000, 0x1a62f015, 3 | BRF_GRA }, //  8
	{ "ts1scg4.5f",        0x200000, 0x511b8dd6, 3 | BRF_GRA }, //  9
	{ "ts1scg5.3f",        0x200000, 0x553bb246, 3 | BRF_GRA }, // 10
	{ "ts1cg0.8d",         0x200000, 0xde07b22c, 4 | BRF_GRA }, // 11 Texture Tiles
	{ "ts1cg1.10d",        0x200000, 0x992d26f6, 4 | BRF_GRA }, // 12
	{ "ts1cg2.12d",        0x200000, 0x6273954f, 4 | BRF_GRA }, // 13
	{ "ts1cg3.13d",        0x200000, 0x38171f24, 4 | BRF_GRA }, // 14
	{ "ts1cg4.14d",        0x200000, 0x51f09856, 4 | BRF_GRA }, // 15
	{ "ts1cg5.16d",        0x200000, 0x4cd9fd79, 4 | BRF_GRA }, // 16
	{ "ts1cg6.18d",        0x200000, 0xf17f2ec9, 4 | BRF_GRA }, // 17
	{ "ts1ccrl.3d",        0x200000, 0x56cad2df, 5 | BRF_GRA }, // 18 Texture Tilemap
	{ "ts1ccrh.1d",        0x080000, 0xa1cc3741, 5 | BRF_GRA }, // 19
	{ "ts1ptrl0.18k",      0x080000, 0xe5f2d275, 6 | BRF_GRA }, // 20 Point ROM (3D Models)
	{ "ts1ptrl1.16k",      0x080000, 0x2bba3800, 6 | BRF_GRA }, // 21
	{ "ts1ptrl2.15k",      0x080000, 0xd4441c08, 6 | BRF_GRA }, // 22
	{ "ts1ptrm0.18j",      0x080000, 0x8aea02ba, 6 | BRF_GRA }, // 23
	{ "ts1ptrm1.16j",      0x080000, 0xbccf19bc, 6 | BRF_GRA }, // 24
	{ "ts1ptrm2.15j",      0x080000, 0x7280be31, 6 | BRF_GRA }, // 25
	{ "ts1ptru0.18f",      0x080000, 0xc30d6332, 6 | BRF_GRA }, // 26
	{ "ts1ptru1.16f",      0x080000, 0x993cde84, 6 | BRF_GRA }, // 27
	{ "ts1ptru2.15f",      0x080000, 0x7cb25c73, 6 | BRF_GRA }, // 28
	{ "ts1wavea.2l",       0x400000, 0xd1123301, 7 | BRF_SND }, // 29 C352 Samples
	{ "ts1waveb.1l",       0x200000, 0xbf4d7272, 7 | BRF_SND }, // 30
};

STDROMPICKEXT(timecrisj, timecrisj, system22)
STD_ROM_FN(timecrisj)

static const S22RomLoad timecrisjLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_SPRITE,  0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_SPRITE,  0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_SPRITE,  0x0800000, 0x200000, LD_NORMAL },
	{ 10, REG_SPRITE,  0x0a00000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 17, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 18, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 19, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 20, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 29, REG_C352,    0x0000000, 0x400000, LD_WORDSWAP },
	{ 30, REG_C352,    0x0800000, 0x200000, LD_NORMAL },
};

static const S22GameConfig timecrisjConfig = { timecrisjLoad, sizeof(timecrisjLoad) / sizeof(timecrisjLoad[0]), 0x400000, 0x600000, 1, NAMCOS22_TIME_CRISIS };

static INT32 timecrisjInit()
{
	return DrvInit(&timecrisjConfig);
}

struct BurnDriver BurnDrvTimecrisj = {
	"timecrisj", "timecris", "system22", NULL, "1996",
	"Time Crisis (Japan, TS1 Ver.B)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, timecrisjRomInfo, timecrisjRomName, NULL, NULL, NULL, NULL, TimecrisInputInfo, TimecrisDIPInfo,
	timecrisjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Prop Cycle (World, PR2 Ver.A)

static struct BurnRomInfo propcyclRomDesc[] = {
	{ "pr2vera.1",         0x100000, 0x3f58594c, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "pr2vera.2",         0x100000, 0xc0da354a, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "pr2vera.3",         0x100000, 0x74bf4b74, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "pr2vera.4",         0x100000, 0xcf4d5638, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "pr1data.8k",        0x080000, 0x2e5767a4, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "pr1scg0.12f",       0x200000, 0x2d09a869, 3 | BRF_GRA }, //  5 Sprites
	{ "pr1scg1.10f",       0x200000, 0x7433c5bd, 3 | BRF_GRA }, //  6
	{ "pr1cg0.8d",         0x200000, 0x0a041238, 4 | BRF_GRA }, //  7 Texture Tiles
	{ "pr1cg1.10d",        0x200000, 0x7d09e6a7, 4 | BRF_GRA }, //  8
	{ "pr1cg2.12d",        0x200000, 0x659f006e, 4 | BRF_GRA }, //  9
	{ "pr1cg3.13d",        0x200000, 0xd30bffa3, 4 | BRF_GRA }, // 10
	{ "pr1cg4.14d",        0x200000, 0xf4636cc9, 4 | BRF_GRA }, // 11
	{ "pr1cg5.16d",        0x200000, 0x97d333de, 4 | BRF_GRA }, // 12
	{ "pr1cg6.18d",        0x200000, 0x3e081c03, 4 | BRF_GRA }, // 13
	{ "pr1cg7.19d",        0x200000, 0xec9fc5c8, 4 | BRF_GRA }, // 14
	{ "pr1ccrl.3d",        0x200000, 0xe01321fd, 5 | BRF_GRA }, // 15 Texture Tilemap
	{ "pr1ccrh.1d",        0x080000, 0x1d68bc31, 5 | BRF_GRA }, // 16
	{ "pr1ptrl0.18k",      0x080000, 0xfddb27a2, 6 | BRF_GRA }, // 17 Point ROM (3D Models)
	{ "pr1ptrm0.18j",      0x080000, 0xb6f204b7, 6 | BRF_GRA }, // 18
	{ "pr1ptru0.18f",      0x080000, 0x5d66a7c4, 6 | BRF_GRA }, // 19
	{ "pr1ptrl1.16k",      0x080000, 0x6964dd06, 6 | BRF_GRA }, // 20
	{ "pr1ptrm1.16j",      0x080000, 0x949588b7, 6 | BRF_GRA }, // 21
	{ "pr1ptru1.16f",      0x080000, 0xe9a3f72b, 6 | BRF_GRA }, // 22
	{ "pr1ptrl2.15k",      0x080000, 0x4d7ed1d4, 6 | BRF_GRA }, // 23
	{ "pr1ptrm2.15j",      0x080000, 0xdc1cef0a, 6 | BRF_GRA }, // 24
	{ "pr1ptru2.15f",      0x080000, 0xc346a842, 6 | BRF_GRA }, // 25
	{ "pr1wavea.2l",       0x400000, 0x320f3913, 7 | BRF_SND }, // 26 C352 Samples
	{ "pr1waveb.1l",       0x400000, 0xd91acb26, 7 | BRF_SND }, // 27
};

STDROMPICKEXT(propcycl, propcycl, system22)
STD_ROM_FN(propcycl)

static const S22RomLoad propcyclLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 17, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 26, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 27, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
};

static const S22GameConfig propcyclConfig = { propcyclLoad, sizeof(propcyclLoad) / sizeof(propcyclLoad[0]), 0x400000, 0x600000, 1, NAMCOS22_PROP_CYCLE };

static INT32 propcyclInit()
{
	return DrvInit(&propcyclConfig);
}

struct BurnDriver BurnDrvPropcycl = {
	"propcycl", NULL, "system22", NULL, "1996",
	"Prop Cycle (World, PR2 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SPORTSMISC, 0,
	NULL, propcyclRomInfo, propcyclRomName, NULL, NULL, NULL, NULL, PropcyclInputInfo, PropcyclDIPInfo,
	propcyclInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Prop Cycle (Japan, PR1 Ver.A)

static struct BurnRomInfo propcycljRomDesc[] = {
	{ "pr1vera.1",         0x100000, 0xdfea7ff7, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "pr1vera.2",         0x100000, 0x84a6f608, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "pr1vera.3",         0x100000, 0x77f957d2, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "pr1vera.4",         0x100000, 0x7b6844e4, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "pr1data.8k",        0x080000, 0x2e5767a4, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "pr1scg0.12f",       0x200000, 0x2d09a869, 3 | BRF_GRA }, //  5 Sprites
	{ "pr1scg1.10f",       0x200000, 0x7433c5bd, 3 | BRF_GRA }, //  6
	{ "pr1cg0.8d",         0x200000, 0x0a041238, 4 | BRF_GRA }, //  7 Texture Tiles
	{ "pr1cg1.10d",        0x200000, 0x7d09e6a7, 4 | BRF_GRA }, //  8
	{ "pr1cg2.12d",        0x200000, 0x659f006e, 4 | BRF_GRA }, //  9
	{ "pr1cg3.13d",        0x200000, 0xd30bffa3, 4 | BRF_GRA }, // 10
	{ "pr1cg4.14d",        0x200000, 0xf4636cc9, 4 | BRF_GRA }, // 11
	{ "pr1cg5.16d",        0x200000, 0x97d333de, 4 | BRF_GRA }, // 12
	{ "pr1cg6.18d",        0x200000, 0x3e081c03, 4 | BRF_GRA }, // 13
	{ "pr1cg7.19d",        0x200000, 0xec9fc5c8, 4 | BRF_GRA }, // 14
	{ "pr1ccrl.3d",        0x200000, 0xe01321fd, 5 | BRF_GRA }, // 15 Texture Tilemap
	{ "pr1ccrh.1d",        0x080000, 0x1d68bc31, 5 | BRF_GRA }, // 16
	{ "pr1ptrl0.18k",      0x080000, 0xfddb27a2, 6 | BRF_GRA }, // 17 Point ROM (3D Models)
	{ "pr1ptrm0.18j",      0x080000, 0xb6f204b7, 6 | BRF_GRA }, // 18
	{ "pr1ptru0.18f",      0x080000, 0x5d66a7c4, 6 | BRF_GRA }, // 19
	{ "pr1ptrl1.16k",      0x080000, 0x6964dd06, 6 | BRF_GRA }, // 20
	{ "pr1ptrm1.16j",      0x080000, 0x949588b7, 6 | BRF_GRA }, // 21
	{ "pr1ptru1.16f",      0x080000, 0xe9a3f72b, 6 | BRF_GRA }, // 22
	{ "pr1ptrl2.15k",      0x080000, 0x4d7ed1d4, 6 | BRF_GRA }, // 23
	{ "pr1ptrm2.15j",      0x080000, 0xdc1cef0a, 6 | BRF_GRA }, // 24
	{ "pr1ptru2.15f",      0x080000, 0xc346a842, 6 | BRF_GRA }, // 25
	{ "pr1wavea.2l",       0x400000, 0x320f3913, 7 | BRF_SND }, // 26 C352 Samples
	{ "pr1waveb.1l",       0x400000, 0xd91acb26, 7 | BRF_SND }, // 27
};

STDROMPICKEXT(propcyclj, propcyclj, system22)
STD_ROM_FN(propcyclj)

static const S22RomLoad propcycljLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 17, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 26, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 27, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
};

static const S22GameConfig propcycljConfig = { propcycljLoad, sizeof(propcycljLoad) / sizeof(propcycljLoad[0]), 0x400000, 0x600000, 1, NAMCOS22_PROP_CYCLE };

static INT32 propcycljInit()
{
	return DrvInit(&propcycljConfig);
}

struct BurnDriver BurnDrvPropcyclj = {
	"propcyclj", "propcycl", "system22", NULL, "1996",
	"Prop Cycle (Japan, PR1 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SPORTSMISC, 0,
	NULL, propcycljRomInfo, propcycljRomName, NULL, NULL, NULL, NULL, PropcyclInputInfo, PropcyclDIPInfo,
	propcycljInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Alpine Surfer (World, AF2 Ver.A)

static struct BurnRomInfo alpinesRomDesc[] = {
	{ "af2ver-a_ll.ic2",   0x200000, 0xe776159d, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "af2ver-a_lm.ic3",   0x200000, 0xc5333d38, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "af2ver-a_um.ic4",   0x200000, 0xc9095af3, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "af2ver-a_uu.ic5",   0x200000, 0x54ee33a1, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "af1data.8k",        0x080000, 0xef13ebe8, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "af1scg0b.12f",      0x200000, 0x46a6222a, 3 | BRF_GRA }, //  5 Sprites
	{ "af1cg0.8d",         0x200000, 0x7423f3ff, 4 | BRF_GRA }, //  6 Texture Tiles
	{ "af1cg1.10d",        0x200000, 0xea76689a, 4 | BRF_GRA }, //  7
	{ "af1cg2.12d",        0x200000, 0x2a38943a, 4 | BRF_GRA }, //  8
	{ "af1cg3.13d",        0x200000, 0x7f5a3e0f, 4 | BRF_GRA }, //  9
	{ "af1cg4.14d",        0x200000, 0xa5ee13e2, 4 | BRF_GRA }, // 10
	{ "af1ccrl.3d",        0x200000, 0x6c054698, 5 | BRF_GRA }, // 11 Texture Tilemap
	{ "af1ccrh.1d",        0x080000, 0x95a02a27, 5 | BRF_GRA }, // 12
	{ "af1ptrl0.18k",      0x080000, 0x31ce46d3, 6 | BRF_GRA }, // 13 Point ROM (3D Models)
	{ "af1ptrm0.18j",      0x080000, 0xef7f4d8a, 6 | BRF_GRA }, // 14
	{ "af1ptru0.18f",      0x080000, 0x177f1591, 6 | BRF_GRA }, // 15
	{ "af1ptrl1.16k",      0x080000, 0xe869bf00, 6 | BRF_GRA }, // 16
	{ "af1ptrm1.16j",      0x080000, 0x7dd01d52, 6 | BRF_GRA }, // 17
	{ "af1ptru1.16f",      0x080000, 0x7521d18e, 6 | BRF_GRA }, // 18
	{ "af1wavea.2l",       0x400000, 0x28cca494, 7 | BRF_SND }, // 19 C352 Samples
};

STDROMPICKEXT(alpines, alpines, system22)
STD_ROM_FN(alpines)

static const S22RomLoad alpinesLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x200000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x200000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x200000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x200000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 13, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 14, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 19, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
};

static const S22GameConfig alpinesConfig = { alpinesLoad, sizeof(alpinesLoad) / sizeof(alpinesLoad[0]), 0x800000, 0x400000, 1, NAMCOS22_ALPINE_SURFER };

static INT32 alpinesInit()
{
	return DrvInit(&alpinesConfig);
}

struct BurnDriver BurnDrvAlpines = {
	"alpines", NULL, "system22", NULL, "1996",
	"Alpine Surfer (World, AF2 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SPORTSMISC, 0,
	NULL, alpinesRomInfo, alpinesRomName, NULL, NULL, NULL, NULL, AlpinerInputInfo, AlpinerDIPInfo,
	alpinesInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tokyo Wars (World, TW2 Ver.A)

static struct BurnRomInfo tokyowarRomDesc[] = {
	{ "tw2vera.1",         0x100000, 0x2b17ca92, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "tw2vera.2",         0x100000, 0x12da84e3, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tw2vera.3",         0x100000, 0x7d42c516, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tw2vera.4",         0x100000, 0xb904ed16, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tw1data.8k",        0x080000, 0xbd046e4b, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "tw1scg0.12f",       0x200000, 0xe3ec4daa, 3 | BRF_GRA }, //  5 Sprites
	{ "tw1scg1.10f",       0x200000, 0xb18a06e9, 3 | BRF_GRA }, //  6
	{ "tw1scg2.8f",        0x200000, 0x36f8c3d8, 3 | BRF_GRA }, //  7
	{ "tw1scg3.7f",        0x200000, 0x8e14d013, 3 | BRF_GRA }, //  8
	{ "tw1cg0.8d",         0x200000, 0x98b9b070, 4 | BRF_GRA }, //  9 Texture Tiles
	{ "tw1cg1.10d",        0x200000, 0xf96a723a, 4 | BRF_GRA }, // 10
	{ "tw1cg2.12d",        0x200000, 0x573e9ded, 4 | BRF_GRA }, // 11
	{ "tw1cg3.13d",        0x200000, 0x302d5c74, 4 | BRF_GRA }, // 12
	{ "tw1cg4.14d",        0x200000, 0xab8aa1df, 4 | BRF_GRA }, // 13
	{ "tw1cg5.16d",        0x200000, 0x5063f3d0, 4 | BRF_GRA }, // 14
	{ "tw1cg6.18d",        0x200000, 0xd764027c, 4 | BRF_GRA }, // 15
	{ "tw1cg7.19d",        0x200000, 0x12da0a43, 4 | BRF_GRA }, // 16
	{ "tw1ccrl.3d",        0x200000, 0xd08f5794, 5 | BRF_GRA }, // 17 Texture Tilemap
	{ "tw1ccrh.1d",        0x080000, 0xad17e693, 5 | BRF_GRA }, // 18
	{ "tw1ptrl0.18k",      0x080000, 0x44ac5e86, 6 | BRF_GRA }, // 19 Point ROM (3D Models)
	{ "tw1ptrm0.18j",      0x080000, 0xe170cea2, 6 | BRF_GRA }, // 20
	{ "tw1ptru0.18f",      0x080000, 0x62a9e9fb, 6 | BRF_GRA }, // 21
	{ "tw1ptrl1.16k",      0x080000, 0x3c769860, 6 | BRF_GRA }, // 22
	{ "tw1ptrm1.16j",      0x080000, 0x36a32237, 6 | BRF_GRA }, // 23
	{ "tw1ptru1.16f",      0x080000, 0x2fd36177, 6 | BRF_GRA }, // 24
	{ "tw1ptrl2.15k",      0x080000, 0x6e94103c, 6 | BRF_GRA }, // 25
	{ "tw1ptrm2.15j",      0x080000, 0xc426c278, 6 | BRF_GRA }, // 26
	{ "tw1ptru2.15f",      0x080000, 0xceacb1c9, 6 | BRF_GRA }, // 27
	{ "tw1ptrl3.14k",      0x080000, 0xe3ce5eb2, 6 | BRF_GRA }, // 28
	{ "tw1ptrm3.14j",      0x080000, 0xd9b9a651, 6 | BRF_GRA }, // 29
	{ "tw1ptru3.14f",      0x080000, 0x939044c2, 6 | BRF_GRA }, // 30
	{ "tw1wavea.2l",       0x400000, 0xebce6366, 7 | BRF_SND }, // 31 C352 Samples
	{ "tokyowar_defaults.nv", 0x002000, 0xe8bd7d09, 9 | BRF_PRG | BRF_ESS }, // 32 Default EEPROM
};

STDROMPICKEXT(tokyowar, tokyowar, system22)
STD_ROM_FN(tokyowar)

static const S22RomLoad tokyowarLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_SPRITE,  0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_SPRITE,  0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 17, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 18, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 19, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 29, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 30, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 31, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 32, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig tokyowarConfig = { tokyowarLoad, sizeof(tokyowarLoad) / sizeof(tokyowarLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_TOKYO_WARS };

static INT32 tokyowarInit()
{
	return DrvInit(&tokyowarConfig);
}

struct BurnDriver BurnDrvTokyowar = {
	"tokyowar", NULL, "system22", NULL, "1996",
	"Tokyo Wars (World, TW2 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, tokyowarRomInfo, tokyowarRomName, NULL, NULL, NULL, NULL, TokyowarInputInfo, TokyowarDIPInfo,
	tokyowarInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Tokyo Wars (Japan, TW1 Ver.A)

static struct BurnRomInfo tokyowarjRomDesc[] = {
	{ "tw1vera.1",         0x100000, 0x29b38f05, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "tw1vera.2",         0x100000, 0x5f8e2e9e, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "tw1vera.3",         0x100000, 0x17146e7f, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "tw1vera.4",         0x100000, 0x12698e2a, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "tw1data.8k",        0x080000, 0xbd046e4b, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "tw1scg0.12f",       0x200000, 0xe3ec4daa, 3 | BRF_GRA }, //  5 Sprites
	{ "tw1scg1.10f",       0x200000, 0xb18a06e9, 3 | BRF_GRA }, //  6
	{ "tw1scg2.8f",        0x200000, 0x36f8c3d8, 3 | BRF_GRA }, //  7
	{ "tw1scg3.7f",        0x200000, 0x8e14d013, 3 | BRF_GRA }, //  8
	{ "tw1cg0.8d",         0x200000, 0x98b9b070, 4 | BRF_GRA }, //  9 Texture Tiles
	{ "tw1cg1.10d",        0x200000, 0xf96a723a, 4 | BRF_GRA }, // 10
	{ "tw1cg2.12d",        0x200000, 0x573e9ded, 4 | BRF_GRA }, // 11
	{ "tw1cg3.13d",        0x200000, 0x302d5c74, 4 | BRF_GRA }, // 12
	{ "tw1cg4.14d",        0x200000, 0xab8aa1df, 4 | BRF_GRA }, // 13
	{ "tw1cg5.16d",        0x200000, 0x5063f3d0, 4 | BRF_GRA }, // 14
	{ "tw1cg6.18d",        0x200000, 0xd764027c, 4 | BRF_GRA }, // 15
	{ "tw1cg7.19d",        0x200000, 0x12da0a43, 4 | BRF_GRA }, // 16
	{ "tw1ccrl.3d",        0x200000, 0xd08f5794, 5 | BRF_GRA }, // 17 Texture Tilemap
	{ "tw1ccrh.1d",        0x080000, 0xad17e693, 5 | BRF_GRA }, // 18
	{ "tw1ptrl0.18k",      0x080000, 0x44ac5e86, 6 | BRF_GRA }, // 19 Point ROM (3D Models)
	{ "tw1ptrm0.18j",      0x080000, 0xe170cea2, 6 | BRF_GRA }, // 20
	{ "tw1ptru0.18f",      0x080000, 0x62a9e9fb, 6 | BRF_GRA }, // 21
	{ "tw1ptrl1.16k",      0x080000, 0x3c769860, 6 | BRF_GRA }, // 22
	{ "tw1ptrm1.16j",      0x080000, 0x36a32237, 6 | BRF_GRA }, // 23
	{ "tw1ptru1.16f",      0x080000, 0x2fd36177, 6 | BRF_GRA }, // 24
	{ "tw1ptrl2.15k",      0x080000, 0x6e94103c, 6 | BRF_GRA }, // 25
	{ "tw1ptrm2.15j",      0x080000, 0xc426c278, 6 | BRF_GRA }, // 26
	{ "tw1ptru2.15f",      0x080000, 0xceacb1c9, 6 | BRF_GRA }, // 27
	{ "tw1ptrl3.14k",      0x080000, 0xe3ce5eb2, 6 | BRF_GRA }, // 28
	{ "tw1ptrm3.14j",      0x080000, 0xd9b9a651, 6 | BRF_GRA }, // 29
	{ "tw1ptru3.14f",      0x080000, 0x939044c2, 6 | BRF_GRA }, // 30
	{ "tw1wavea.2l",       0x400000, 0xebce6366, 7 | BRF_SND }, // 31 C352 Samples
	{ "tokyowar_defaults.nv", 0x002000, 0xe8bd7d09, 9 | BRF_PRG | BRF_ESS }, // 32 Default EEPROM
};

STDROMPICKEXT(tokyowarj, tokyowarj, system22)
STD_ROM_FN(tokyowarj)

static const S22RomLoad tokyowarjLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_SPRITE,  0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_SPRITE,  0x0600000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 17, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 18, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 19, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 29, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 30, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 31, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 32, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig tokyowarjConfig = { tokyowarjLoad, sizeof(tokyowarjLoad) / sizeof(tokyowarjLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_TOKYO_WARS };

static INT32 tokyowarjInit()
{
	return DrvInit(&tokyowarjConfig);
}

struct BurnDriver BurnDrvTokyowarj = {
	"tokyowarj", "tokyowar", "system22", NULL, "1996",
	"Tokyo Wars (Japan, TW1 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SHOOT, 0,
	NULL, tokyowarjRomInfo, tokyowarjRomName, NULL, NULL, NULL, NULL, TokyowarInputInfo, TokyowarDIPInfo,
	tokyowarjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Aqua Jet (World, AJ2 Ver.B)

static struct BurnRomInfo aquajetRomDesc[] = {
	{ "aj2verb.1",         0x100000, 0x3a67b9f4, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "aj2verb.2",         0x100000, 0xf5e8fc96, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "aj2verb.3",         0x100000, 0xef6ebcf7, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "aj2verb.4",         0x100000, 0x7799b909, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "aj1data.8k",        0x080000, 0x52bcc6d5, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "aj1scg0.12f",       0x200000, 0x13ea766c, 3 | BRF_GRA }, //  5 Sprites
	{ "aj1scg1.10f",       0x200000, 0xcb3638de, 3 | BRF_GRA }, //  6
	{ "aj1scg2.8f",        0x200000, 0x1048a09b, 3 | BRF_GRA }, //  7
	{ "aj1cg0.8d",         0x200000, 0xb814e1eb, 4 | BRF_GRA }, //  8 Texture Tiles
	{ "aj1cg1.10d",        0x200000, 0xdc63d496, 4 | BRF_GRA }, //  9
	{ "aj1cg2.12d",        0x200000, 0x71fbb571, 4 | BRF_GRA }, // 10
	{ "aj1cg3.13d",        0x200000, 0xe28052e2, 4 | BRF_GRA }, // 11
	{ "aj1cg4.14d",        0x200000, 0xc77ae1a0, 4 | BRF_GRA }, // 12
	{ "aj1cg5.16d",        0x200000, 0x15be0080, 4 | BRF_GRA }, // 13
	{ "aj1cg6.18d",        0x200000, 0x1a4f733a, 4 | BRF_GRA }, // 14
	{ "aj1cg7.19d",        0x200000, 0xea118130, 4 | BRF_GRA }, // 15
	{ "aj1ccrl.3d",        0x200000, 0x3cc7a247, 5 | BRF_GRA }, // 16 Texture Tilemap
	{ "aj1ccrh.1d",        0x080000, 0x9d936030, 5 | BRF_GRA }, // 17
	{ "aj1ptrl0.18k",      0x080000, 0x16205d45, 6 | BRF_GRA }, // 18 Point ROM (3D Models)
	{ "aj1ptrl1.16k",      0x080000, 0x6f114da7, 6 | BRF_GRA }, // 19
	{ "aj1ptrl2.15k",      0x080000, 0x719b73f0, 6 | BRF_GRA }, // 20
	{ "aj1ptrl3.14k",      0x080000, 0x9555fe31, 6 | BRF_GRA }, // 21
	{ "aj1ptrm0.18j",      0x080000, 0x89bee2e0, 6 | BRF_GRA }, // 22
	{ "aj1ptrm1.16j",      0x080000, 0x0ecf88c7, 6 | BRF_GRA }, // 23
	{ "aj1ptrm2.15j",      0x080000, 0x829bc7ba, 6 | BRF_GRA }, // 24
	{ "aj1ptrm3.14j",      0x080000, 0x7d0a222a, 6 | BRF_GRA }, // 25
	{ "aj1ptru0.18f",      0x080000, 0x90d4e36a, 6 | BRF_GRA }, // 26
	{ "aj1ptru1.16f",      0x080000, 0xbf0cf4bf, 6 | BRF_GRA }, // 27
	{ "aj1ptru2.15f",      0x080000, 0x91ffbb77, 6 | BRF_GRA }, // 28
	{ "aj1ptru3.14f",      0x080000, 0xd83d8d42, 6 | BRF_GRA }, // 29
	{ "aj1wavea.2l",       0x400000, 0x8c72ea59, 7 | BRF_SND }, // 30 C352 Samples
	{ "aj1waveb.1l",       0x400000, 0xab5a457f, 7 | BRF_SND }, // 31
	{ "aquajet_defaults.nv", 0x002000, 0xa00b3e44, 9 | BRF_PRG | BRF_ESS }, // 32 Default EEPROM
};

STDROMPICKEXT(aquajet, aquajet, system22)
STD_ROM_FN(aquajet)

static const S22RomLoad aquajetLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_SPRITE,  0x0400000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 17, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 18, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 29, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 30, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 31, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
	{ 32, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig aquajetConfig = { aquajetLoad, sizeof(aquajetLoad) / sizeof(aquajetLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_AQUA_JET };

static INT32 aquajetInit()
{
	return DrvInit(&aquajetConfig);
}

struct BurnDriver BurnDrvAquajet = {
	"aquajet", NULL, "system22", NULL, "1996",
	"Aqua Jet (World, AJ2 Ver.B)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, aquajetRomInfo, aquajetRomName, NULL, NULL, NULL, NULL, AquajetInputInfo, AquajetDIPInfo,
	aquajetInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Alpine Racer 2 (World, ARS2 Ver.B)

static struct BurnRomInfo alpinr2bRomDesc[] = {
	{ "ars2verb.2",        0x200000, 0xed977f83, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "ars2verb.3",        0x200000, 0x8e7a9983, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "ars2verb.4",        0x200000, 0x610e49c2, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "ars2verb.5",        0x200000, 0x7f3517b0, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "ars2data.8k",       0x080000, 0x29b36dcb, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "ars1scg0.12f",      0x200000, 0xbc49ed86, 3 | BRF_GRA }, //  5 Sprites
	{ "ars1cg0.8d",        0x200000, 0x74f4515c, 4 | BRF_GRA }, //  6 Texture Tiles
	{ "ars1cg1.10d",       0x200000, 0x329a95c1, 4 | BRF_GRA }, //  7
	{ "ars1cg2.12d",       0x200000, 0x5648345a, 4 | BRF_GRA }, //  8
	{ "ars1cg3.13d",       0x200000, 0xa752f205, 4 | BRF_GRA }, //  9
	{ "ars1cg4.14d",       0x200000, 0x54bf35b6, 4 | BRF_GRA }, // 10
	{ "ars1cg5.16d",       0x200000, 0xe24a19a2, 4 | BRF_GRA }, // 11
	{ "ars1ccrl.3d",       0x200000, 0xfc8c9161, 5 | BRF_GRA }, // 12 Texture Tilemap
	{ "ars1ccrh.1d",       0x080000, 0xa17660bb, 5 | BRF_GRA }, // 13
	{ "ars1ptrl0.18k",     0x080000, 0xf04e0e61, 6 | BRF_GRA }, // 14 Point ROM (3D Models)
	{ "ars1ptrm0.18j",     0x080000, 0xd1bdc524, 6 | BRF_GRA }, // 15
	{ "ars1ptru0.18f",     0x080000, 0xa4cf197a, 6 | BRF_GRA }, // 16
	{ "ars1ptrl1.16k",     0x080000, 0x8bdb4970, 6 | BRF_GRA }, // 17
	{ "ars1ptrm1.16j",     0x080000, 0x86b81c81, 6 | BRF_GRA }, // 18
	{ "ars1ptru1.16f",     0x080000, 0x1deb1fc0, 6 | BRF_GRA }, // 19
	{ "ars1ptrl2.15k",     0x080000, 0xec993a4f, 6 | BRF_GRA }, // 20
	{ "ars1ptrm2.15j",     0x080000, 0x24116b83, 6 | BRF_GRA }, // 21
	{ "ars1ptru2.15f",     0x080000, 0xbcfad0ba, 6 | BRF_GRA }, // 22
	{ "ars1ptrl3.14k",     0x080000, 0x4d453f3c, 6 | BRF_GRA }, // 23
	{ "ars1ptrm3.14j",     0x080000, 0x772bede3, 6 | BRF_GRA }, // 24
	{ "ars1ptru3.14f",     0x080000, 0x73ce6958, 6 | BRF_GRA }, // 25
	{ "ars1wavea.2l",      0x400000, 0xf8d107e9, 7 | BRF_SND }, // 26 C352 Samples
	{ "ars2waveb.1l",      0x400000, 0xdeab4ad1, 7 | BRF_SND }, // 27
	{ "alpiner2_defaults.nv", 0x002000, 0x1f21154e, 9 | BRF_PRG | BRF_ESS }, // 28 Default EEPROM
};

STDROMPICKEXT(alpinr2b, alpinr2b, system22)
STD_ROM_FN(alpinr2b)

static const S22RomLoad alpinr2bLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x200000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000001, 0x200000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000002, 0x200000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x200000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 14, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 26, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 27, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
	{ 28, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig alpinr2bConfig = { alpinr2bLoad, sizeof(alpinr2bLoad) / sizeof(alpinr2bLoad[0]), 0x800000, 0x800000, 1, NAMCOS22_ALPINE_RACER_2 };

static INT32 alpinr2bInit()
{
	return DrvInit(&alpinr2bConfig);
}

struct BurnDriver BurnDrvAlpinr2b = {
	"alpinr2b", NULL, "system22", NULL, "1996",
	"Alpine Racer 2 (World, ARS2 Ver.B)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SPORTSMISC, 0,
	NULL, alpinr2bRomInfo, alpinr2bRomName, NULL, NULL, NULL, NULL, AlpinerInputInfo, AlpinerDIPInfo,
	alpinr2bInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Alpine Racer 2 (World, ARS2 Ver.A)

static struct BurnRomInfo alpinr2aRomDesc[] = {
	{ "ars2vera.2",        0x200000, 0xb07b15a4, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "ars2vera.3",        0x200000, 0x90a92e40, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "ars2vera.4",        0x200000, 0x9e9d771d, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "ars2vera.5",        0x200000, 0xe93c7771, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "ars2data.8k",       0x080000, 0x29b36dcb, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "ars1scg0.12f",      0x200000, 0xbc49ed86, 3 | BRF_GRA }, //  5 Sprites
	{ "ars1cg0.8d",        0x200000, 0x74f4515c, 4 | BRF_GRA }, //  6 Texture Tiles
	{ "ars1cg1.10d",       0x200000, 0x329a95c1, 4 | BRF_GRA }, //  7
	{ "ars1cg2.12d",       0x200000, 0x5648345a, 4 | BRF_GRA }, //  8
	{ "ars1cg3.13d",       0x200000, 0xa752f205, 4 | BRF_GRA }, //  9
	{ "ars1cg4.14d",       0x200000, 0x54bf35b6, 4 | BRF_GRA }, // 10
	{ "ars1cg5.16d",       0x200000, 0xe24a19a2, 4 | BRF_GRA }, // 11
	{ "ars1ccrl.3d",       0x200000, 0xfc8c9161, 5 | BRF_GRA }, // 12 Texture Tilemap
	{ "ars1ccrh.1d",       0x080000, 0xa17660bb, 5 | BRF_GRA }, // 13
	{ "ars1ptrl0.18k",     0x080000, 0xf04e0e61, 6 | BRF_GRA }, // 14 Point ROM (3D Models)
	{ "ars1ptrm0.18j",     0x080000, 0xd1bdc524, 6 | BRF_GRA }, // 15
	{ "ars1ptru0.18f",     0x080000, 0xa4cf197a, 6 | BRF_GRA }, // 16
	{ "ars1ptrl1.16k",     0x080000, 0x8bdb4970, 6 | BRF_GRA }, // 17
	{ "ars1ptrm1.16j",     0x080000, 0x86b81c81, 6 | BRF_GRA }, // 18
	{ "ars1ptru1.16f",     0x080000, 0x1deb1fc0, 6 | BRF_GRA }, // 19
	{ "ars1ptrl2.15k",     0x080000, 0xec993a4f, 6 | BRF_GRA }, // 20
	{ "ars1ptrm2.15j",     0x080000, 0x24116b83, 6 | BRF_GRA }, // 21
	{ "ars1ptru2.15f",     0x080000, 0xbcfad0ba, 6 | BRF_GRA }, // 22
	{ "ars1ptrl3.14k",     0x080000, 0x4d453f3c, 6 | BRF_GRA }, // 23
	{ "ars1ptrm3.14j",     0x080000, 0x772bede3, 6 | BRF_GRA }, // 24
	{ "ars1ptru3.14f",     0x080000, 0x73ce6958, 6 | BRF_GRA }, // 25
	{ "ars1wavea.2l",      0x400000, 0xf8d107e9, 7 | BRF_SND }, // 26 C352 Samples
	{ "ars2waveb.1l",      0x400000, 0xdeab4ad1, 7 | BRF_SND }, // 27
	{ "alpiner2_defaults.nv", 0x002000, 0x1f21154e, 9 | BRF_PRG | BRF_ESS }, // 28 Default EEPROM
};

STDROMPICKEXT(alpinr2a, alpinr2a, system22)
STD_ROM_FN(alpinr2a)

static const S22RomLoad alpinr2aLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x200000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x200000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x200000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x200000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 14, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 15, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 16, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 17, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 26, REG_C352,    0x0000000, 0x400000, LD_NORMAL },
	{ 27, REG_C352,    0x0800000, 0x400000, LD_NORMAL },
	{ 28, REG_EEPROM,  0x0000000, 0x002000, LD_NORMAL },
};

static const S22GameConfig alpinr2aConfig = { alpinr2aLoad, sizeof(alpinr2aLoad) / sizeof(alpinr2aLoad[0]), 0x800000, 0x800000, 1, NAMCOS22_ALPINE_RACER_2 };

static INT32 alpinr2aInit()
{
	return DrvInit(&alpinr2aConfig);
}

struct BurnDriver BurnDrvAlpinr2a = {
	"alpinr2a", "alpinr2b", "system22", NULL, "1996",
	"Alpine Racer 2 (World, ARS2 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_SPORTSMISC, 0,
	NULL, alpinr2aRomInfo, alpinr2aRomName, NULL, NULL, NULL, NULL, AlpinerInputInfo, AlpinerDIPInfo,
	alpinr2aInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Armadillo Racing (World, AM2 Ver.A)

static struct BurnRomInfo adillorRomDesc[] = {
	{ "am2vera.rom1",      0x100000, 0xb974e931, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "am2vera.rom2",      0x100000, 0xc7cd78f1, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "am2vera.rom3",      0x100000, 0x80e9435a, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "am2vera.rom4",      0x100000, 0x1e3a6032, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "am1data.8k",        0x080000, 0x3c176589, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "am1scg0.12f",       0x200000, 0xe576f993, 3 | BRF_GRA }, //  5 Sprites
	{ "am1scg1.10f",       0x200000, 0xd6d26cc1, 3 | BRF_GRA }, //  6
	{ "am1cg0.8d",         0x200000, 0xb91e4259, 4 | BRF_GRA }, //  7 Texture Tiles
	{ "am1cg1.10d",        0x200000, 0xc1b82a26, 4 | BRF_GRA }, //  8
	{ "am1cg2.12d",        0x200000, 0x36a7d3fd, 4 | BRF_GRA }, //  9
	{ "am1cg3.13d",        0x200000, 0x8b0857ef, 4 | BRF_GRA }, // 10
	{ "am1cg4.14d",        0x200000, 0xebc516fe, 4 | BRF_GRA }, // 11
	{ "am1cg5.16d",        0x200000, 0x30fad30d, 4 | BRF_GRA }, // 12
	{ "am1cg6.18d",        0x200000, 0x62eea883, 4 | BRF_GRA }, // 13
	{ "am1cg7.19d",        0x200000, 0x2d257f47, 4 | BRF_GRA }, // 14
	{ "am1ccrl.3d",        0x200000, 0x76c6d5f3, 5 | BRF_GRA }, // 15 Texture Tilemap
	{ "am1ccrh.1d",        0x080000, 0x180c4a33, 5 | BRF_GRA }, // 16
	{ "am1ptrl0.18k",      0x080000, 0x6fdb34f6, 6 | BRF_GRA }, // 17 Point ROM (3D Models)
	{ "am1ptrm0.18j",      0x080000, 0xe676cd98, 6 | BRF_GRA }, // 18
	{ "am1ptru0.18f",      0x080000, 0x6a3fd855, 6 | BRF_GRA }, // 19
	{ "am1ptrl1.16k",      0x080000, 0x32e40601, 6 | BRF_GRA }, // 20
	{ "am1ptrm1.16j",      0x080000, 0xeb115d9d, 6 | BRF_GRA }, // 21
	{ "am1ptru1.16f",      0x080000, 0x551bf714, 6 | BRF_GRA }, // 22
	{ "am1ptrl2.15k",      0x080000, 0xe27e29cc, 6 | BRF_GRA }, // 23
	{ "am1ptrm2.15j",      0x080000, 0x86b4ed0c, 6 | BRF_GRA }, // 24
	{ "am1ptru2.15f",      0x080000, 0xce790635, 6 | BRF_GRA }, // 25
	{ "am1ptrl3.14k",      0x080000, 0x0c638e3e, 6 | BRF_GRA }, // 26
	{ "am1ptrm3.14j",      0x080000, 0x97c1c6b0, 6 | BRF_GRA }, // 27
	{ "am1ptru3.14f",      0x080000, 0x5e4e6333, 6 | BRF_GRA }, // 28
	{ "am1wavea.2l",       0x400000, 0x48f8c20c, 7 | BRF_SND }, // 29 C352 Samples
	{ "am1waveb.1l",       0x400000, 0xfd8e7384, 7 | BRF_SND }, // 30
};

STDROMPICKEXT(adillor, adillor, system22)
STD_ROM_FN(adillor)

static const S22RomLoad adillorLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 17, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 29, REG_C352,    0x0000000, 0x400000, LD_WORDSWAP },
	{ 30, REG_C352,    0x0800000, 0x400000, LD_WORDSWAP },
};

static const S22GameConfig adillorConfig = { adillorLoad, sizeof(adillorLoad) / sizeof(adillorLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_ARMADILLO_RACING };

static INT32 adillorInit()
{
	return DrvInit(&adillorConfig);
}

struct BurnDriver BurnDrvAdillor = {
	"adillor", NULL, "system22", NULL, "1997",
	"Armadillo Racing (World, AM2 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, adillorRomInfo, adillorRomName, NULL, NULL, NULL, NULL, AdillorInputInfo, AdillorDIPInfo,
	adillorInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};


// Armadillo Racing (Japan, AM1 Ver.A)

static struct BurnRomInfo adillorjRomDesc[] = {
	{ "am1vera.rom1",      0x100000, 0xe99157f9, 1 | BRF_PRG | BRF_ESS }, //  0 68020 Code
	{ "am1vera.rom2",      0x100000, 0xb63d79b0, 1 | BRF_PRG | BRF_ESS }, //  1
	{ "am1vera.rom3",      0x100000, 0xaf0983bc, 1 | BRF_PRG | BRF_ESS }, //  2
	{ "am1vera.rom4",      0x100000, 0x4424047f, 1 | BRF_PRG | BRF_ESS }, //  3
	{ "am1data.8k",        0x080000, 0x3c176589, 2 | BRF_PRG | BRF_ESS }, //  4 MCU Data
	{ "am1scg0.12f",       0x200000, 0xe576f993, 3 | BRF_GRA }, //  5 Sprites
	{ "am1scg1.10f",       0x200000, 0xd6d26cc1, 3 | BRF_GRA }, //  6
	{ "am1cg0.8d",         0x200000, 0xb91e4259, 4 | BRF_GRA }, //  7 Texture Tiles
	{ "am1cg1.10d",        0x200000, 0xc1b82a26, 4 | BRF_GRA }, //  8
	{ "am1cg2.12d",        0x200000, 0x36a7d3fd, 4 | BRF_GRA }, //  9
	{ "am1cg3.13d",        0x200000, 0x8b0857ef, 4 | BRF_GRA }, // 10
	{ "am1cg4.14d",        0x200000, 0xebc516fe, 4 | BRF_GRA }, // 11
	{ "am1cg5.16d",        0x200000, 0x30fad30d, 4 | BRF_GRA }, // 12
	{ "am1cg6.18d",        0x200000, 0x62eea883, 4 | BRF_GRA }, // 13
	{ "am1cg7.19d",        0x200000, 0x2d257f47, 4 | BRF_GRA }, // 14
	{ "am1ccrl.3d",        0x200000, 0x76c6d5f3, 5 | BRF_GRA }, // 15 Texture Tilemap
	{ "am1ccrh.1d",        0x080000, 0x180c4a33, 5 | BRF_GRA }, // 16
	{ "am1ptrl0.18k",      0x080000, 0x6fdb34f6, 6 | BRF_GRA }, // 17 Point ROM (3D Models)
	{ "am1ptrm0.18j",      0x080000, 0xe676cd98, 6 | BRF_GRA }, // 18
	{ "am1ptru0.18f",      0x080000, 0x6a3fd855, 6 | BRF_GRA }, // 19
	{ "am1ptrl1.16k",      0x080000, 0x32e40601, 6 | BRF_GRA }, // 20
	{ "am1ptrm1.16j",      0x080000, 0xeb115d9d, 6 | BRF_GRA }, // 21
	{ "am1ptru1.16f",      0x080000, 0x551bf714, 6 | BRF_GRA }, // 22
	{ "am1ptrl2.15k",      0x080000, 0xe27e29cc, 6 | BRF_GRA }, // 23
	{ "am1ptrm2.15j",      0x080000, 0x86b4ed0c, 6 | BRF_GRA }, // 24
	{ "am1ptru2.15f",      0x080000, 0xce790635, 6 | BRF_GRA }, // 25
	{ "am1ptrl3.14k",      0x080000, 0x0c638e3e, 6 | BRF_GRA }, // 26
	{ "am1ptrm3.14j",      0x080000, 0x97c1c6b0, 6 | BRF_GRA }, // 27
	{ "am1ptru3.14f",      0x080000, 0x5e4e6333, 6 | BRF_GRA }, // 28
	{ "am1wavea.2l",       0x400000, 0x48f8c20c, 7 | BRF_SND }, // 29 C352 Samples
	{ "am1waveb.1l",       0x400000, 0xfd8e7384, 7 | BRF_SND }, // 30
};

STDROMPICKEXT(adillorj, adillorj, system22)
STD_ROM_FN(adillorj)

static const S22RomLoad adillorjLoad[] = {
	{  0, REG_MAIN,    0x0000003, 0x100000, LD_32BYTE },
	{  1, REG_MAIN,    0x0000002, 0x100000, LD_32BYTE },
	{  2, REG_MAIN,    0x0000001, 0x100000, LD_32BYTE },
	{  3, REG_MAIN,    0x0000000, 0x100000, LD_32BYTE },
	{  4, REG_MCU,     0x0000000, 0x080000, LD_NORMAL },
	{  5, REG_SPRITE,  0x0000000, 0x200000, LD_NORMAL },
	{  6, REG_SPRITE,  0x0200000, 0x200000, LD_NORMAL },
	{  7, REG_TEXTILE, 0x0000000, 0x200000, LD_NORMAL },
	{  8, REG_TEXTILE, 0x0200000, 0x200000, LD_NORMAL },
	{  9, REG_TEXTILE, 0x0400000, 0x200000, LD_NORMAL },
	{ 10, REG_TEXTILE, 0x0600000, 0x200000, LD_NORMAL },
	{ 11, REG_TEXTILE, 0x0800000, 0x200000, LD_NORMAL },
	{ 12, REG_TEXTILE, 0x0a00000, 0x200000, LD_NORMAL },
	{ 13, REG_TEXTILE, 0x0c00000, 0x200000, LD_NORMAL },
	{ 14, REG_TEXTILE, 0x0e00000, 0x200000, LD_NORMAL },
	{ 15, REG_TEXMAP,  0x0000000, 0x200000, LD_NORMAL },
	{ 16, REG_TEXMAP,  0x0200000, 0x080000, LD_NORMAL },
	{ 17, REG_POINT,   0x0000003, 0x080000, LD_32BYTE },
	{ 18, REG_POINT,   0x0000002, 0x080000, LD_32BYTE },
	{ 19, REG_POINT,   0x0000001, 0x080000, LD_32BYTE },
	{ 20, REG_POINT,   0x0200003, 0x080000, LD_32BYTE },
	{ 21, REG_POINT,   0x0200002, 0x080000, LD_32BYTE },
	{ 22, REG_POINT,   0x0200001, 0x080000, LD_32BYTE },
	{ 23, REG_POINT,   0x0400003, 0x080000, LD_32BYTE },
	{ 24, REG_POINT,   0x0400002, 0x080000, LD_32BYTE },
	{ 25, REG_POINT,   0x0400001, 0x080000, LD_32BYTE },
	{ 26, REG_POINT,   0x0600003, 0x080000, LD_32BYTE },
	{ 27, REG_POINT,   0x0600002, 0x080000, LD_32BYTE },
	{ 28, REG_POINT,   0x0600001, 0x080000, LD_32BYTE },
	{ 29, REG_C352,    0x0000000, 0x400000, LD_WORDSWAP },
	{ 30, REG_C352,    0x0800000, 0x400000, LD_WORDSWAP },
};

static const S22GameConfig adillorjConfig = { adillorjLoad, sizeof(adillorjLoad) / sizeof(adillorjLoad[0]), 0x400000, 0x800000, 1, NAMCOS22_ARMADILLO_RACING };

static INT32 adillorjInit()
{
	return DrvInit(&adillorjConfig);
}

struct BurnDriver BurnDrvAdillorj = {
	"adillorj", "adillor", "system22", NULL, "1997",
	"Armadillo Racing (Japan, AM1 Ver.A)\0", NULL, "Namco", "Super System 22",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_CLONE | BDF_HISCORE_SUPPORTED, 1, HARDWARE_MISC_POST90S, GBF_RACING, 0,
	NULL, adillorjRomInfo, adillorjRomName, NULL, NULL, NULL, NULL, AdillorInputInfo, AdillorDIPInfo,
	adillorjInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};
