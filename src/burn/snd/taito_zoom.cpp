// Taito Zoom ZSG-2 sound board
// Based on the MAME device by Olivier Galibert, hap, superctr and cam900
// plus: bonus HLE dsp -dink

#include "burnint.h"
#include "mn10200_intf.h"
#include "zsg2.h"
#include "tms57002.h"
#include "taito_zoom.h"
#include <math.h>

#define ZOOM_SAMPLE_CYCLES	192		// MN10200 cycles per sample (6.25MHz / 32552Hz)
#define ZOOM_DSP_CYCLES		384		// DSP cycles per sample (12.5MHz / 32552Hz)
#define ZOOM_BUFFER			4096

static INT32 zoom_halt = 0;
static INT32 zoom_dsp_hle = 1;
static void zoom_dsp_take_updates();
static tms57002_device *dsp = NULL;

static UINT8 *zoom_cpu_rom;
static UINT8 *zoom_cpu_ram;		// 128KB
static UINT8 *zoom_dsp_ram;		// 256KB (the DSP's external memory)
static UINT8 zoom_shared_ram[0x100];

static UINT8 reg_address;
static UINT8 tms_ctrl;
static INT32 sample_phase;		// MN10200 cycles into the current sample
static INT32 frame_cycles;		// MN10200 cycles run this frame
static double gain_l, gain_r;	// from the main cpu (zsg2 + dsp global volume)

static INT16 *zoom_buffer;		// this frame's samples (32552Hz, stereo)
static INT32 zoom_buffer_pos;
static INT16 zoom_last[2];

// MN10200 memory
static UINT8 zoom_read8(UINT32 a)
{
	if (a >= 0x800000 && a <= 0x8007ff) {
		UINT16 d = zsg2_read((a & 0x7ff) >> 1);
		return (a & 1) ? (d >> 8) : (d & 0xff);
	}
	if (a == 0xc00000) return dsp->data_r();
	if (a >= 0xe00000 && a <= 0xe000ff) return zoom_shared_ram[a & 0xff];
	return 0xff;
}

static UINT16 zoom_read16(UINT32 a)
{
	if (a >= 0x800000 && a <= 0x8007ff) return zsg2_read((a & 0x7ff) >> 1);
	return zoom_read8(a) | (zoom_read8(a + 1) << 8);
}

static void zoom_write8(UINT32 a, UINT8 d)
{
	if (a >= 0x800000 && a <= 0x8007ff) return;	// (16 bit accesses only)
	if (a == 0xc00000) {
		dsp->data_w(d);
		if (zoom_dsp_hle) zoom_dsp_take_updates();
		return;
	}
	if (a >= 0xe00000 && a <= 0xe000ff) { zoom_shared_ram[a & 0xff] = d; return; }
}

static void zoom_write16(UINT32 a, UINT16 d)
{
	if (a >= 0x800000 && a <= 0x8007ff) { zsg2_write((a & 0x7ff) >> 1, d); return; }
	zoom_write8(a, d & 0xff);
	zoom_write8(a + 1, d >> 8);
}

static UINT8 zoom_read_port(INT32 port)
{
	if (port == 1) return tms_ctrl;
	return 0xff;
}

static void zoom_write_port(INT32 port, UINT8 data)
{
	if (port == 1) {
		// According to the TMS57002 manual, reset should NOT be set low during the data transfer.
		dsp->cload_w(data & 2);
		dsp->pload_w(data & 1);
		// Other bits unknown (0x9F at most games)
		tms_ctrl = data;
	}
}

static void zoom_dsp_empty(int state)
{
	Mn10200SetIRQLine(MN10200_IRQ1, state ? 0 : 1);
}

// HLE: the TMS57002 doesn't run, so it can't take the coefficient updates the
// sound cpu sends it: put them in its coefficient memory now (where its program
// would have taken them, as it reads its coefficients in order), so it's ready
// if the dip goes back to LLE, and tell the sound cpu the DSP has them
static void zoom_dsp_take_updates()
{
	if (dsp->update_counter_head == dsp->update_counter_tail) return;

	UINT8 adr = dsp->sa;
	while (dsp->update_counter_head != dsp->update_counter_tail) {
		dsp->cmem[adr++] = dsp->update[dsp->update_counter_tail];
		dsp->update_counter_tail = (dsp->update_counter_tail + 1) & 0x0f;
	}
	dsp->sti &= ~tms57002_device::S_UPDATE;
	dsp->update_empty();
}

// DSP effects, high level: a reverb on the reverb send (a Schroeder / Moorer
// reverb as in Freeverb: 8 damped combs and 4 allpasses per side) and a stereo
// chorus on the chorus send, with levels and decay set from the TMS57002 program
// (impulse responses measured from it)
#define FX_COMBS		8
#define FX_ALLPASSES	4
#define FX_COMB_MAX		1280
#define FX_ALLPASS_MAX	448
#define FX_CHORUS_LEN	2048			// (power of two)

#define FX_REV_FEEDBACK	0.90f
#define FX_REV_DAMP		0.25f
#define FX_REV_IN		0.015f
#define FX_DRY			1.5f
#define FX_REV_WET		0.32f
#define FX_CHO_WET		0.38f
#define FX_CHO_DELAY	(0.020f * 32552.0f)	// 20ms
#define FX_CHO_DEPTH	(0.004f * 32552.0f)	// +/- 4ms
#define FX_CHO_RATE		0.6f				// Hz

// Freeverb's tunings (44.1kHz) at 32552Hz, the right side 23 samples longer
static const INT32 fx_comb_len[FX_COMBS] = { 824, 877, 943, 1001, 1050, 1101, 1149, 1194 };
static const INT32 fx_allpass_len[FX_ALLPASSES] = { 410, 326, 252, 166 };
#define FX_SPREAD		17

struct ZoomFx {
	float comb[2][FX_COMBS][FX_COMB_MAX];
	float comb_filt[2][FX_COMBS];
	INT32 comb_pos[2][FX_COMBS];
	float allpass[2][FX_ALLPASSES][FX_ALLPASS_MAX];
	INT32 allpass_pos[2][FX_ALLPASSES];
	float chorus[FX_CHORUS_LEN];
	INT32 chorus_pos;
	float chorus_phase;
};

static ZoomFx *fx = NULL;

static void zoom_fx_reset()
{
	memset(fx, 0, sizeof(ZoomFx));
}

static float zoom_fx_reverb(INT32 side, float in)
{
	float out = 0.0f;
	in *= FX_REV_IN;

	for (INT32 k = 0; k < FX_COMBS; k++) {
		const INT32 len = fx_comb_len[k] + side * FX_SPREAD;
		INT32 &pos = fx->comb_pos[side][k];
		float *buf = fx->comb[side][k];
		const float v = buf[pos];
		float &filt = fx->comb_filt[side][k];
		filt = v * (1.0f - FX_REV_DAMP) + filt * FX_REV_DAMP;
		if (fabsf(filt) < 1e-10f) filt = 0.0f;	// (no denormals, they're slow)
		buf[pos] = in + filt * FX_REV_FEEDBACK;
		if (++pos >= len) pos = 0;
		out += v;
	}

	for (INT32 k = 0; k < FX_ALLPASSES; k++) {
		const INT32 len = fx_allpass_len[k] + side * FX_SPREAD;
		INT32 &pos = fx->allpass_pos[side][k];
		float *buf = fx->allpass[side][k];
		const float v = buf[pos];
		buf[pos] = out + v * 0.5f;
		if (fabsf(buf[pos]) < 1e-10f) buf[pos] = 0.0f;
		out = v - out;
		if (++pos >= len) pos = 0;
	}

	return out;
}

static float zoom_fx_chorus_tap(float delay)
{
	const float p = (float)fx->chorus_pos - delay;
	INT32 i = (INT32)floorf(p);
	const float f = p - (float)i;
	const float a = fx->chorus[i & (FX_CHORUS_LEN - 1)];
	const float b = fx->chorus[(i + 1) & (FX_CHORUS_LEN - 1)];
	return a + (b - a) * f;
}

// in: reverb send, chorus send, left, right; out: left, right
static void zoom_fx_sample(const INT32 *in, INT32 *out)
{
	const float rev_l = zoom_fx_reverb(0, (float)in[0]);
	const float rev_r = zoom_fx_reverb(1, (float)in[0]);

	fx->chorus[fx->chorus_pos] = (float)in[1];
	const float m = sinf(fx->chorus_phase * 6.2831853f) * FX_CHO_DEPTH;
	const float cho_l = zoom_fx_chorus_tap(FX_CHO_DELAY + m);
	const float cho_r = zoom_fx_chorus_tap(FX_CHO_DELAY - m);
	fx->chorus_pos = (fx->chorus_pos + 1) & (FX_CHORUS_LEN - 1);
	fx->chorus_phase += FX_CHO_RATE / 32552.0f;
	if (fx->chorus_phase >= 1.0f) fx->chorus_phase -= 1.0f;

	out[0] = (INT32)(in[2] * FX_DRY + rev_l * FX_REV_WET + cho_l * FX_CHO_WET);
	out[1] = (INT32)(in[3] * FX_DRY + rev_r * FX_REV_WET + cho_r * FX_CHO_WET);
}

static void zoom_make_sample()
{
	INT32 z[4], in[4], out[4], fx_out[2];
	INT32 l, r;

	zsg2_sample(z);

	// (always runs, so it's ready when the dip goes to HLE)
	zoom_fx_sample(z, fx_out);

	in[0] = z[0] / 2;	// reverb send
	in[1] = z[1] / 2;	// chorus send
	in[2] = z[2];		// left direct
	in[3] = z[3];		// right direct

	if (zoom_dsp_hle) {
		l = (INT32)(fx_out[0] * gain_l);
		r = (INT32)(fx_out[1] * gain_r);
	} else {
		dsp->sample(in, out);
		dsp->execute_run(ZOOM_DSP_CYCLES);

		l = (INT32)((out[2] >> 16) * gain_l);
		r = (INT32)((out[3] >> 16) * gain_r);
	}

	if (zoom_buffer_pos < ZOOM_BUFFER) {
		zoom_buffer[zoom_buffer_pos * 2 + 0] = BURN_SND_CLIP(l);
		zoom_buffer[zoom_buffer_pos * 2 + 1] = BURN_SND_CLIP(r);
		zoom_buffer_pos++;
	}
}

void TaitoZoomInit(UINT8 *pCpuRom, INT32 nCpuRomLen, UINT8 *pSampleRom, INT32 nSampleRomLen)
{
	zoom_cpu_rom = pCpuRom;
	zoom_cpu_ram = (UINT8*)BurnMalloc(0x20000);
	zoom_dsp_ram = (UINT8*)BurnMalloc(0x40000);
	zoom_buffer = (INT16*)BurnMalloc(ZOOM_BUFFER * 2 * sizeof(INT16));

	Mn10200Init();
	Mn10200MapMemory(zoom_cpu_rom, 0x080000, 0x080000 + nCpuRomLen - 1, MN10200_ROM);
	Mn10200MapMemory(zoom_cpu_ram, 0x400000, 0x41ffff, MN10200_RAM);
	Mn10200SetReadHandlers(zoom_read8, zoom_read16);
	Mn10200SetWriteHandlers(zoom_write8, zoom_write16);
	Mn10200SetPortHandlers(zoom_read_port, zoom_write_port);

	zsg2_init(pSampleRom, nSampleRomLen);

	fx = (ZoomFx*)BurnMalloc(sizeof(ZoomFx));
	dsp = new tms57002_device();
	dsp->set_data_memory(zoom_dsp_ram, 0x40000);
	dsp->set_empty_callback(zoom_dsp_empty);
}

void TaitoZoomExit()
{
	zoom_halt = 0;
	zoom_dsp_hle = 1;

	Mn10200Exit();
	zsg2_exit();

	BurnFree(fx);
	delete dsp;
	dsp = NULL;

	BurnFree(zoom_cpu_ram);
	BurnFree(zoom_dsp_ram);
	BurnFree(zoom_buffer);
}

void TaitoZoomReset()
{
	memset(zoom_cpu_ram, 0, 0x20000);
	memset(zoom_dsp_ram, 0, 0x40000);
	memset(zoom_shared_ram, 0, sizeof(zoom_shared_ram));

	reg_address = 0;
	tms_ctrl = 0;
	sample_phase = 0;
	frame_cycles = 0;
	gain_l = gain_r = 1.0;
	zoom_buffer_pos = 0;
	zoom_last[0] = zoom_last[1] = 0;

	zsg2_reset();
	zoom_fx_reset();
	dsp->reset();
	Mn10200Reset();
}

// G-NET: the sound cpu is held in reset until the main cpu has put a program in its flash
void TaitoZoomSetHalt(INT32 nHalt)
{
	if (zoom_halt && !nHalt) {
		// coming out of reset: the whole board starts again (mid frame)
		INT32 cyc = frame_cycles, phase = sample_phase, pos = zoom_buffer_pos;
		TaitoZoomReset();
		frame_cycles = cyc;
		sample_phase = phase;
		zoom_buffer_pos = pos;
	}
	zoom_halt = nHalt ? 1 : 0;
}

// 1: the high level effects are heard, 0: the TMS57002's
void TaitoZoomSetDspHle(INT32 nHle)
{
	zoom_dsp_hle = nHle ? 1 : 0;
	if (zoom_dsp_hle) zoom_dsp_take_updates();
}

void TaitoZoomNewFrame()
{
	frame_cycles = 0;
}

void TaitoZoomRun(INT32 nCycles)
{
	INT32 todo = nCycles - frame_cycles;

	while (todo > 0) {
		INT32 step = ZOOM_SAMPLE_CYCLES - sample_phase;
		if (step > todo) step = todo;

		INT32 ran = zoom_halt ? step : Mn10200Run(step);
		sample_phase += ran;
		frame_cycles += ran;
		todo -= ran;

		while (sample_phase >= ZOOM_SAMPLE_CYCLES) {
			sample_phase -= ZOOM_SAMPLE_CYCLES;
			zoom_make_sample();
		}
	}
}

INT32 TaitoZoomTotalCycles()
{
	return frame_cycles;
}

void TaitoZoomUpdate(INT16 *pSoundBuf, INT32 nLen, double nVolume)
{
	const INT32 n = zoom_buffer_pos;

	if (pSoundBuf && nLen > 0 && n > 0) {
		const INT32 vol = (INT32)(nVolume * 256.0);
		for (INT32 i = 0; i < nLen; i++) {
			// linear resampling; output i sits at source position (i + 1) * n / nLen - 1
			INT32 pos16 = (INT32)(((INT64)(i + 1) * n << 16) / nLen) - 0x10000;
			INT32 idx = pos16 >> 16, frac = pos16 & 0xffff;
			for (INT32 c = 0; c < 2; c++) {
				INT32 a = (idx < 0) ? zoom_last[c] : zoom_buffer[idx * 2 + c];
				INT32 b = (idx + 1 < n) ? zoom_buffer[(idx + 1) * 2 + c] : a;
				INT32 s = a + (((b - a) * frac) >> 16);
				s = pSoundBuf[i * 2 + c] + ((s * vol) >> 8);
				pSoundBuf[i * 2 + c] = BURN_SND_CLIP(s);
			}
		}
	}

	if (n > 0) {
		zoom_last[0] = zoom_buffer[(n - 1) * 2 + 0];
		zoom_last[1] = zoom_buffer[(n - 1) * 2 + 1];
	}
	zoom_buffer_pos = 0;
}

void TaitoZoomScan(INT32 nAction, INT32 *)
{
	if (nAction & ACB_MEMORY_RAM) {
		ScanVar(zoom_cpu_ram, 0x20000, "Zoom CPU RAM");
		ScanVar(zoom_dsp_ram, 0x40000, "Zoom DSP RAM");
		ScanVar(zoom_shared_ram, 0x100, "Zoom shared RAM");
	}

	if (nAction & ACB_DRIVER_DATA) {
		Mn10200Scan(nAction);
		zsg2_scan(nAction);
		ScanVar(fx, sizeof(ZoomFx), "Zoom DSP effects");
		dsp->scan(nAction);

		SCAN_VAR(reg_address);
		SCAN_VAR(tms_ctrl);
		SCAN_VAR(sample_phase);
		SCAN_VAR(gain_l);
		SCAN_VAR(gain_r);
		SCAN_VAR(zoom_halt);
	}
}

// main cpu side
void TaitoZoomRegDataWrite(UINT16 data)
{
	switch (reg_address)
	{
		case 0x04:
			// zsg2+dsp global volume left
			gain_l = (data & 0x3f) / 63.0;
			break;
		case 0x05:
			// zsg2+dsp global volume right
			gain_r = (data & 0x3f) / 63.0;
			break;
	}
}

void TaitoZoomRegAddressWrite(UINT16 data)
{
	reg_address = data & 0xff;
}

void TaitoZoomSoundIrqWrite()
{
	Mn10200SetIRQLine(MN10200_IRQ0, 1);
	Mn10200SetIRQLine(MN10200_IRQ0, 0);
}

UINT16 TaitoZoomSoundIrqRead()
{
	// reads this before writing irq, bit 0 = busy?
	return 0;
}

UINT8 TaitoZoomSharedRamRead(INT32 offset)
{
	return zoom_shared_ram[offset & 0xff];
}

void TaitoZoomSharedRamWrite(INT32 offset, UINT8 data)
{
	zoom_shared_ram[offset & 0xff] = data;
}
