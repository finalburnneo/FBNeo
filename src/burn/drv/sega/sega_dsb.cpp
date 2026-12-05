// Sega digital sound boards, as on Model 1 and Model 2
// DSB: a z80 drives the mpeg decoder through i/o ports
// DSB2: a 68000 drives it through a command fifo, paced by a 1KHz interrupt

#include "burnint.h"
#include "z80_intf.h"
#include "m68000_intf.h"
#include "model1_snd.h"
#include "mpeg_audio.h"
#include "sega_dsb.h"

#define DSB_RATE	32000

static mpeg_audio *dsb_decoder = NULL;
static UINT32 dsb_mp_start, dsb_mp_end, dsb_lp_start, dsb_lp_end, dsb_start, dsb_end;
static INT32 dsb_mp_pos, dsb_mp_vol, dsb_mp_pan, dsb_mp_state;
static INT32 dsb_audio_pos, dsb_audio_avail;
static INT16 dsb_audio_buf[1152 * 2];
static INT32 dsb_frac;
static INT16 dsb_last[2];	// the previous frame's last sample, for the interpolation
static INT32 dsb_gain = 0x10000;
static INT16 *dsb_stream = NULL;

static INT32 dsb_type;		// 0 z80, 1 68000
static UINT8 dsb2_mix[8];	// a0-a7 output levels: a0 l to l, a1 l to r, a4 r to l, a5 r to r
static UINT8 dsb2_arg_cmd;
static INT32 dsb2_command;
static INT32 dsb2_tick_left;

#define DSB2_TICK	(DSB2_CLOCK / 1000)

enum { CMD_IDLE = 0, CMD_START_HI, CMD_START_MD, CMD_START_LO, CMD_END_HI, CMD_END_MD, CMD_END_LO, CMD_ARG };

void DsbIRQUpdate()
{
	ZetSetIRQLine(0, M1UsartRxRdy(M1_USART_DSB) ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static void __fastcall dsb_write_port(UINT16 port, UINT8 data)
{
	port &= 0xff;

	switch (port) {
		case 0xe0:
			dsb_mp_state = data;
			if (data == 0) {
				dsb_audio_pos = dsb_audio_avail = 0;
			} else if (data == 1 || data == 2) {
				dsb_mp_pos = dsb_mp_start * 8;
			}
			return;

		// writes while playing are latched, used when the current stream ends
		case 0xe2: case 0xe3: case 0xe4: {
			INT32 shift = (0xe4 - port) * 8;
			dsb_start = (dsb_start & ~(0xff << shift)) | (data << shift);
			if (port == 0xe4) {
				if (dsb_mp_state == 0) dsb_mp_start = dsb_start;
				else dsb_lp_start = dsb_start;
			}
			return;
		}

		case 0xe5: case 0xe6: case 0xe7: {
			INT32 shift = (0xe7 - port) * 8;
			dsb_end = (dsb_end & ~(0xff << shift)) | (data << shift);
			if (port == 0xe7) {
				if (dsb_mp_state == 0) dsb_mp_end = dsb_end;
				else dsb_lp_end = dsb_end;
			}
			return;
		}

		case 0xe8:
			dsb_mp_vol = ~data & 0x7f;
			return;

		case 0xe9:
			dsb_mp_pan = data & 3;
			return;

		case 0xf0:
			M1UsartDataWrite(M1_USART_DSB, data);
			return;

		case 0xf1:
			M1UsartControlWrite(M1_USART_DSB, data);
			return;
	}
}

static UINT8 __fastcall dsb_read_port(UINT16 port)
{
	port &= 0xff;

	switch (port) {
		case 0xe2: case 0xe3: case 0xe4:
			return ((dsb_mp_pos >> 3) >> ((0xe4 - port) * 8)) & 0xff;

		case 0xf0:
		case 0xf1: {
			UINT8 r = M1UsartRead(M1_USART_DSB, port & 1);
			DsbIRQUpdate();
			return r;
		}
	}

	return 0;
}

static void dsb_stream_update(INT16 *out, INT32 samples)
{
	while (samples) {
		while (samples && dsb_audio_pos < dsb_audio_avail) {
			INT32 l = dsb_audio_buf[dsb_audio_pos * 2 + 0];
			INT32 r = dsb_audio_buf[dsb_audio_pos * 2 + 1];
			if (dsb_mp_pan == 1) r = l;
			if (dsb_mp_pan == 2) l = r;
			if (dsb_mp_pan == 3) l = r = 0;
			if (dsb_type == 1) {
				out[0] = BURN_SND_CLIP((l * dsb2_mix[0] + r * dsb2_mix[4]) >> 8);
				out[1] = BURN_SND_CLIP((l * dsb2_mix[1] + r * dsb2_mix[5]) >> 8);
			} else {
				out[0] = (l * dsb_mp_vol) >> 7;
				out[1] = (r * dsb_mp_vol) >> 7;
			}
			out += 2;
			dsb_audio_pos++;
			samples--;
		}

		if (!samples) break;

		if (dsb_mp_state == 0) {
			memset(out, 0, samples * 2 * sizeof(INT16));
			break;
		}

		INT32 sample_rate, channel_count;
		if (dsb_decoder->decode_buffer(dsb_mp_pos, dsb_mp_end * 8, dsb_audio_buf, dsb_audio_avail, sample_rate, channel_count)) {
			dsb_audio_pos = 0;
		} else {
			if (dsb_mp_state == 2) {
				// looping on undecodable data, give up
				if (dsb_mp_pos == (INT32)(dsb_lp_start * 8)) dsb_mp_state = 0;
				dsb_mp_pos = dsb_lp_start * 8;
				if (dsb_lp_end) dsb_mp_end = dsb_lp_end;
			} else {
				dsb_mp_state = 0;
			}
		}
	}
}

void DsbRender(INT16 *out, INT32 len)
{
	INT32 total = dsb_frac + DSB_RATE * 100;
	INT32 count = total / nBurnFPS;
	dsb_frac = total % nBurnFPS;

	dsb_stream_update(dsb_stream, count);

	if (count == 0) return;

	// 32KHz to the output rate, linear interpolation: output sample i is at (i + 1) * count / len - 1
	// in the stream, the previous frame's last sample standing at -1
	for (INT32 i = 0; out && i < len; i++) {
		INT64 t = ((INT64)(i + 1) * count << 16) / len - 0x10000;
		INT32 k = (INT32)(t >> 16);
		INT32 f = (INT32)(t & 0xffff);
		for (INT32 c = 0; c < 2; c++) {
			INT32 a = (k < 0) ? dsb_last[c] : dsb_stream[k * 2 + c];
			INT32 b = (k + 1 < count) ? dsb_stream[(k + 1) * 2 + c] : a;
			INT32 v = a + (((b - a) * f) >> 16);
			out[i * 2 + c] = BURN_SND_CLIP(out[i * 2 + c] + (INT32)(((INT64)v * dsb_gain) >> 16));
		}
	}

	dsb_last[0] = dsb_stream[(count - 1) * 2 + 0];
	dsb_last[1] = dsb_stream[(count - 1) * 2 + 1];
}

void DsbInit(INT32 nCpu, UINT8 *rom, UINT8 *ram, UINT8 *mpeg)
{
	dsb_gain = 0x10000;
	dsb_type = 0;
	ZetInit(nCpu);
	ZetOpen(nCpu);
	ZetMapMemory(rom,	0x0000, 0x7fff, MAP_ROM);
	ZetMapMemory(ram,	0x8000, 0xffff, MAP_RAM);
	ZetSetOutHandler(dsb_write_port);
	ZetSetInHandler(dsb_read_port);
	ZetClose();

	dsb_decoder = new mpeg_audio(mpeg, mpeg_audio::L2, false, 0);
	dsb_stream = (INT16*)BurnMalloc(2048 * 2 * sizeof(INT16));
}

void DsbSetRoute(double nVolume)
{
	dsb_gain = (INT32)(nVolume * 0x10000);
}

void DsbExit()
{
	delete dsb_decoder;
	dsb_decoder = NULL;
	BurnFree(dsb_stream);
}

void DsbReset()
{
	dsb_decoder->clear();
	dsb_mp_start = dsb_mp_end = dsb_lp_start = dsb_lp_end = dsb_start = dsb_end = 0;
	dsb_mp_pos = 0;
	dsb_mp_vol = 0x7f;
	dsb_mp_pan = 0;
	dsb_mp_state = 0;
	dsb_audio_pos = dsb_audio_avail = 0;
	memset(dsb_audio_buf, 0, sizeof(dsb_audio_buf));
	dsb_frac = 0;
	dsb_last[0] = dsb_last[1] = 0;
	dsb2_command = CMD_IDLE;
	dsb2_tick_left = DSB2_TICK;
	memset(dsb2_mix, 0, sizeof(dsb2_mix));
	dsb2_mix[0] = dsb2_mix[5] = 0xff;
	dsb2_arg_cmd = 0;
}

void DsbScan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		dsb_decoder->scan();
		SCAN_VAR(dsb_mp_start);
		SCAN_VAR(dsb_mp_end);
		SCAN_VAR(dsb_lp_start);
		SCAN_VAR(dsb_lp_end);
		SCAN_VAR(dsb_start);
		SCAN_VAR(dsb_end);
		SCAN_VAR(dsb_mp_pos);
		SCAN_VAR(dsb_mp_vol);
		SCAN_VAR(dsb_mp_pan);
		SCAN_VAR(dsb_mp_state);
		SCAN_VAR(dsb_audio_pos);
		SCAN_VAR(dsb_audio_avail);
		SCAN_VAR(dsb_audio_buf);
		SCAN_VAR(dsb_frac);
		SCAN_VAR(dsb_last);
		if (dsb_type == 1) {
			SCAN_VAR(dsb2_command);
			SCAN_VAR(dsb2_mix);
			SCAN_VAR(dsb2_arg_cmd);
			SCAN_VAR(dsb2_tick_left);
		}
	}
}

// DSB2

static void dsb2_irq_update()
{
	SekSetVIRQLine(1, M1UsartRxRdy(M1_USART_DSB) ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
}

static void dsb2_fifo_w(UINT8 data)
{
	switch (dsb2_command) {
		case CMD_START_HI: dsb_start = (dsb_start & 0x00ffff) | (data << 16); dsb2_command = CMD_START_MD; return;
		case CMD_START_MD: dsb_start = (dsb_start & 0xff00ff) | (data << 8); dsb2_command = CMD_START_LO; return;
		case CMD_START_LO: dsb_start = (dsb_start & 0xffff00) | data; dsb_mp_start = dsb_start; dsb2_command = CMD_IDLE; return;
		case CMD_END_HI: dsb_end = (dsb_end & 0x00ffff) | (data << 16); dsb2_command = CMD_END_MD; return;
		case CMD_END_MD: dsb_end = (dsb_end & 0xff00ff) | (data << 8); dsb2_command = CMD_END_LO; return;
		case CMD_END_LO: dsb_end = (dsb_end & 0xffff00) | data; dsb_mp_end = dsb_end; dsb2_command = CMD_IDLE; return;
		case CMD_ARG:
			if ((dsb2_arg_cmd & 0xf0) == 0xa0) dsb2_mix[dsb2_arg_cmd & 7] = data;
			dsb2_command = CMD_IDLE;
			return;
	}

	// a0-a7 set an output level, b0-b7 (output settings, not emulated) too take a byte, which can look like a command
	if ((data & 0xe0) == 0xa0 && (data & 0x08) == 0) {
		dsb2_arg_cmd = data;
		dsb2_command = CMD_ARG;
		return;
	}

	// the low bit is the player number
	switch (data & 0xfe) {
		case 0x14: dsb2_command = CMD_START_HI; break;
		case 0x24: dsb2_command = CMD_END_HI; break;
		case 0x74:	// play, stopping at the end
			if (dsb_mp_end > dsb_mp_start) {
				dsb_mp_pos = dsb_mp_start * 8;
				dsb_mp_state = 1;
			} else {
				dsb_mp_state = 0;
				dsb_audio_pos = dsb_audio_avail = 0;
			}
			break;
		case 0x84:	// stop
			dsb_mp_state = 0;
			dsb_audio_pos = dsb_audio_avail = 0;
			break;
	}
}

static void __fastcall dsb2_write_byte(UINT32 address, UINT8 data)
{
	switch (address & 0xffffff) {
		case 0xc00001: M1UsartDataWrite(M1_USART_DSB, data); return;
		case 0xc00003: M1UsartControlWrite(M1_USART_DSB, data); return;
		case 0xe00003: dsb2_fifo_w(data); return;
	}
}

static void __fastcall dsb2_write_word(UINT32 address, UINT16 data)
{
	dsb2_write_byte(address | 1, data & 0xff);
}

static UINT8 __fastcall dsb2_read_byte(UINT32 address)
{
	switch (address & 0xffffff) {
		case 0xc00001:
		case 0xc00003: {
			UINT8 r = M1UsartRead(M1_USART_DSB, (address >> 1) & 1);
			dsb2_irq_update();
			return r;
		}

		case 0xe80001:
			return 0x01;	// mpeg status
	}

	return 0;
}

static UINT16 __fastcall dsb2_read_word(UINT32 address)
{
	return dsb2_read_byte(address | 1);
}

void Dsb2Init(INT32 nCpu, UINT8 *rom, UINT8 *ram, UINT8 *mpeg)
{
	dsb_gain = 0x10000;
	dsb_type = 1;

	SekInit(nCpu, 0x68000);
	SekOpen(nCpu);
	SekMapMemory(rom,	0x000000, 0x01ffff, MAP_ROM);
	SekMapMemory(ram,	0xf00000, 0xf1ffff, MAP_RAM);
	SekSetWriteByteHandler(0, dsb2_write_byte);
	SekSetWriteWordHandler(0, dsb2_write_word);
	SekSetReadByteHandler(0, dsb2_read_byte);
	SekSetReadWordHandler(0, dsb2_read_word);
	SekClose();

	dsb_decoder = new mpeg_audio(mpeg, mpeg_audio::L2, false, 0);
	dsb_stream = (INT16*)BurnMalloc(2048 * 2 * sizeof(INT16));
}

void Dsb2Run(INT32 nCycles)
{
	while (nCycles > 0) {
		INT32 chunk = (nCycles < dsb2_tick_left) ? nCycles : dsb2_tick_left;

		dsb2_irq_update();
		INT32 done = SekRun(chunk);
		nCycles -= done;
		dsb2_tick_left -= done;

		if (dsb2_tick_left <= 0) {
			dsb2_tick_left += DSB2_TICK;
			SekSetVIRQLine(2, CPU_IRQSTATUS_AUTO);
		}
	}
}
