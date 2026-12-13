// FinalBurn Neo - Sony PlayStation SPU (CXD2925Q / CXD2938Q / CXD2941R)
//
// 24 ADPCM voices with 4 point gaussian interpolation, ADSR and volume
// sweep envelopes, pitch modulation, noise, the reverb unit (with its 39 tap
// FIR resampling), the capture buffers, SPU IRQs and 512KB of sound RAM.
//
// Written from the hardware description in Martin Korth's psx-spx document
// (problemkaputt.de / psx-spx.consoledev.net).
//
// The SPU makes a sample every 768 clocks (44100Hz at a PlayStation's 33.8688MHz,
// 66075Hz on System 10's 50.7456MHz), kept in step with the CPU. Every
// register access first brings it up to the CPU's current time, so status
// reads (ENDX, ENVX, IRQs) see what the hardware would; the frame's samples
// are then resampled to the output rate.

#include "psx_internal.h"

#define SPU_RAM_SIZE	0x80000
#define SPU_RAM_MASK	(SPU_RAM_SIZE - 1)
#define SPU_MAX_FRAME	4096		// samples buffered per frame

static const INT16 gauss[512] = {
	    -1,     -1,     -1,     -1,     -1,     -1,     -1,     -1,
	    -1,     -1,     -1,     -1,     -1,     -1,     -1,     -1,
	     0,      0,      0,      0,      0,      0,      0,      1,
	     1,      1,      1,      2,      2,      2,      3,      3,
	     3,      4,      4,      5,      5,      6,      7,      7,
	     8,      9,      9,     10,     11,     12,     13,     14,
	    15,     16,     17,     18,     19,     21,     22,     24,
	    25,     27,     28,     30,     32,     33,     35,     37,
	    39,     41,     44,     46,     48,     51,     53,     56,
	    58,     61,     64,     67,     70,     73,     77,     80,
	    84,     87,     91,     95,     99,    103,    107,    111,
	   116,    120,    125,    130,    135,    140,    145,    150,
	   156,    161,    167,    173,    179,    186,    192,    199,
	   205,    212,    219,    227,    234,    242,    250,    257,
	   266,    274,    283,    291,    300,    309,    319,    328,
	   338,    348,    358,    369,    379,    390,    401,    412,
	   424,    436,    448,    460,    473,    485,    498,    512,
	   525,    539,    553,    567,    582,    597,    612,    627,
	   643,    659,    675,    692,    708,    726,    743,    761,
	   779,    797,    816,    835,    854,    874,    894,    914,
	   935,    956,    977,    999,   1020,   1043,   1066,   1089,
	  1112,   1136,   1160,   1184,   1209,   1234,   1260,   1286,
	  1312,   1339,   1366,   1394,   1422,   1450,   1479,   1508,
	  1537,   1567,   1598,   1628,   1660,   1691,   1723,   1756,
	  1789,   1822,   1856,   1890,   1924,   1959,   1995,   2031,
	  2067,   2104,   2141,   2179,   2217,   2256,   2295,   2334,
	  2374,   2415,   2456,   2497,   2539,   2582,   2624,   2668,
	  2712,   2756,   2801,   2846,   2892,   2938,   2985,   3032,
	  3079,   3128,   3176,   3225,   3275,   3325,   3376,   3427,
	  3479,   3531,   3584,   3637,   3691,   3745,   3799,   3855,
	  3910,   3967,   4023,   4081,   4138,   4197,   4255,   4315,
	  4374,   4435,   4495,   4557,   4619,   4681,   4744,   4807,
	  4871,   4935,   5000,   5065,   5131,   5197,   5264,   5332,
	  5399,   5468,   5536,   5606,   5676,   5746,   5817,   5888,
	  5959,   6032,   6104,   6177,   6251,   6325,   6400,   6475,
	  6550,   6626,   6702,   6779,   6856,   6934,   7012,   7091,
	  7170,   7249,   7329,   7409,   7490,   7571,   7653,   7735,
	  7817,   7900,   7983,   8066,   8150,   8234,   8319,   8404,
	  8489,   8575,   8661,   8748,   8834,   8922,   9009,   9097,
	  9185,   9273,   9362,   9451,   9541,   9630,   9720,   9811,
	  9901,   9992,  10083,  10174,  10266,  10358,  10450,  10542,
	 10635,  10727,  10820,  10913,  11007,  11100,  11194,  11288,
	 11382,  11476,  11571,  11665,  11760,  11855,  11950,  12045,
	 12140,  12236,  12331,  12427,  12522,  12618,  12714,  12809,
	 12905,  13001,  13097,  13193,  13289,  13385,  13481,  13577,
	 13673,  13769,  13865,  13961,  14056,  14152,  14248,  14343,
	 14439,  14534,  14630,  14725,  14820,  14915,  15010,  15104,
	 15199,  15293,  15387,  15481,  15575,  15669,  15762,  15855,
	 15948,  16041,  16133,  16226,  16317,  16409,  16500,  16592,
	 16682,  16773,  16863,  16953,  17042,  17131,  17220,  17308,
	 17396,  17484,  17571,  17658,  17744,  17830,  17916,  18001,
	 18086,  18170,  18254,  18337,  18420,  18502,  18584,  18665,
	 18746,  18826,  18905,  18985,  19063,  19141,  19219,  19295,
	 19372,  19447,  19522,  19597,  19671,  19744,  19816,  19888,
	 19959,  20030,  20100,  20169,  20238,  20306,  20373,  20439,
	 20505,  20570,  20634,  20698,  20760,  20822,  20884,  20944,
	 21004,  21063,  21121,  21178,  21235,  21290,  21345,  21399,
	 21452,  21505,  21556,  21607,  21657,  21706,  21754,  21801,
	 21848,  21893,  21938,  21982,  22025,  22066,  22107,  22148,
	 22187,  22225,  22262,  22299,  22334,  22369,  22402,  22435,
	 22467,  22498,  22527,  22556,  22584,  22611,  22637,  22662,
	 22686,  22709,  22731,  22752,  22772,  22791,  22809,  22826,
	 22842,  22857,  22872,  22885,  22897,  22908,  22918,  22927,
	 22935,  22942,  22948,  22953,  22957,  22960,  22962,  22963,
};

// the reverb unit's 39 tap resampling FIR (every other tap is zero but the centre)
static const INT32 rev_fir[39] = {
	-0x0001,  0x0000,  0x0002,  0x0000, -0x000a,  0x0000,  0x0023,  0x0000,
	-0x0067,  0x0000,  0x010a,  0x0000, -0x0268,  0x0000,  0x0534,  0x0000,
	-0x0b90,  0x0000,  0x2806,  0x4000,  0x2806,  0x0000, -0x0b90,  0x0000,
	 0x0534,  0x0000, -0x0268,  0x0000,  0x010a,  0x0000, -0x0067,  0x0000,
	 0x0023,  0x0000, -0x000a,  0x0000,  0x0002,  0x0000, -0x0001,
};

enum { ENV_OFF = 0, ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE };

struct spu_env {
	INT32 level;
	UINT32 counter;
};

struct spu_voice {
	UINT32 addr;			// current ADPCM block (byte address)
	UINT32 repeat;			// loop address (byte address)
	UINT32 counter;			// pitch counter (sample index << 12 | fraction)
	INT16 smp[3 + 28];		// last 3 samples of the previous block + this block
	INT32 prev[2];			// ADPCM filter history
	UINT8 flags;			// header flags of the current block
	UINT8 has_block;
	UINT8 ignore_loop;		// the loop address register was written after key on
	UINT8 phase;
	spu_env env;
	spu_env vol[2];			// current left / right volume (sweep state)
	INT32 out;				// last output after the envelope (pitch modulation source)
};

static struct {
	UINT16 regs[0x200];		// register file as written (0x1f801c00 - 0x1f801fff)
	spu_voice v[24];
	spu_env mvol[2];

	UINT32 endx;
	UINT32 xfer_addr;		// current transfer address (bytes)
	UINT16 stat;

	INT32 noise_level, noise_timer;

	UINT32 rev_cur;			// reverb buffer position (halfwords)
	INT32 rev_in[2][64];	// reverb input history (for the downsampling FIR)
	INT32 rev_out[2][64];	// reverb output history (upsampling FIR, zero stuffed)
	INT32 rev_pos;
	INT32 odd;				// reverb runs every other sample

	UINT32 capture_pos;		// capture buffer position (halfwords, 0 - 0x1ff)

	INT64 carry;			// CPU cycles x spu_rate not yet turned into samples
	INT32 frame_samples;	// samples generated so far this frame
	INT16 last_out[2];		// last sample of the previous frame (for resampling)
} spu;

static UINT8 *spu_ram = NULL;
static INT16 *spu_frame = NULL;		// this frame's samples, interleaved stereo
static INT64 spu_cpu_hz = 33868800;
static INT64 spu_rate = 44100;		// SPU clock / 768
static INT32 spu_enabled = 0;

#define R(x)		spu.regs[(x) >> 1]
#define REG_MVOLL	0x180
#define REG_MVOLR	0x182
#define REG_EVOLL	0x184
#define REG_EVOLR	0x186
#define REG_KON		0x188
#define REG_KOFF	0x18c
#define REG_PMON	0x190
#define REG_NON		0x194
#define REG_EON		0x198
#define REG_ENDX	0x19c
#define REG_ESA		0x1a2
#define REG_IRQA	0x1a4
#define REG_TSA		0x1a6
#define REG_FIFO	0x1a8
#define REG_ATTR	0x1aa
#define REG_RAMCTL	0x1ac
#define REG_STAT	0x1ae

static inline INT32 clamp16(INT32 v) { return (v < -0x8000) ? -0x8000 : (v > 0x7fff) ? 0x7fff : v; }
static inline INT32 mul15(INT32 a, INT32 b) { return (a * b) >> 15; }

static inline INT16 ram16(UINT32 a) { return (INT16)(spu_ram[a & SPU_RAM_MASK] | (spu_ram[(a + 1) & SPU_RAM_MASK] << 8)); }
static inline void ram16_w(UINT32 a, UINT16 d) { spu_ram[a & SPU_RAM_MASK] = d & 0xff; spu_ram[(a + 1) & SPU_RAM_MASK] = d >> 8; }

// ---------------------------------------------------------------------------
// IRQ

static void irq_check(UINT32 addr, UINT32 len)
{
	if ((R(REG_ATTR) & 0x8040) != 0x8040) return;	// enabled, and not yet acknowledged
	if (spu.stat & 0x40) return;
	UINT32 irq = (UINT32)R(REG_IRQA) << 3;
	if (((irq - addr) & SPU_RAM_MASK) < len) {
		spu.stat |= 0x40;
		PsxSetIRQ(PSX_IRQ_SPU);
	}
}

// ---------------------------------------------------------------------------
// Envelopes (ADSR and volume sweep share the same stepping logic)

static void env_step(spu_env *e, INT32 rate, INT32 exponential, INT32 decreasing, INT32 negative)
{
	const INT32 shift = rate >> 2;
	const INT32 stepv = rate & 3;

	INT32 step = 7 - stepv;
	if (decreasing ^ negative) step = ~step;
	if (shift < 11) step <<= (11 - shift);
	UINT32 inc = (shift > 11) ? (0x8000 >> (shift - 11)) : 0x8000;

	if (exponential && !decreasing && e->level > 0x6000) {
		if (shift < 10) step >>= 2;
		else if (shift >= 11) inc >>= 2;
		else { step >>= 1; inc >>= 1; }
	} else if (exponential && decreasing) {
		step = (step * e->level) >> 15;
	}

	if (rate != 0x7f) {
		if (inc == 0) inc = 1;
	} else {
		return;		// all rate bits set: never steps
	}

	e->counter += inc;
	if (!(e->counter & 0x8000)) return;
	e->counter = 0;

	INT32 l = e->level + step;
	if (!decreasing) l = clamp16(l);
	else if (negative) { if (l < -0x8000) l = -0x8000; if (l > 0) l = 0; }
	else if (l < 0) l = 0;
	e->level = l;
}

static void adsr_tick(spu_voice *v, INT32 n)
{
	const UINT16 a1 = R(n * 16 + 8);
	const UINT16 a2 = R(n * 16 + 10);

	switch (v->phase)
	{
		case ENV_ATTACK:
			env_step(&v->env, (a1 >> 8) & 0x7f, a1 >> 15, 0, 0);
			if (v->env.level >= 0x7fff) { v->env.level = 0x7fff; v->phase = ENV_DECAY; v->env.counter = 0; }
		break;

		case ENV_DECAY: {
			INT32 target = ((a1 & 0xf) + 1) << 11;
			if (target > 0x7fff) target = 0x7fff;
			if ((a1 & 0xf0) != 0xf0) env_step(&v->env, ((a1 >> 4) & 0xf) << 2, 1, 1, 0);
			if (v->env.level <= target) { v->phase = ENV_SUSTAIN; v->env.counter = 0; }
		}
		break;

		case ENV_SUSTAIN:
			env_step(&v->env, (a2 >> 6) & 0x7f, a2 >> 15, (a2 >> 14) & 1, 0);
		break;

		case ENV_RELEASE:
			if ((a2 & 0x1f) != 0x1f) env_step(&v->env, (a2 & 0x1f) << 2, (a2 >> 5) & 1, 1, 0);
			if (v->env.level <= 0) { v->env.level = 0; v->phase = ENV_OFF; }
		break;
	}
}

// voice / main volume register: fixed, or a sweep from the current level
static void volume_tick(spu_env *e, UINT16 reg)
{
	if (!(reg & 0x8000)) {
		e->level = (INT16)(reg << 1);
		return;
	}
	env_step(e, reg & 0x7f, (reg >> 14) & 1, (reg >> 13) & 1, (reg >> 12) & 1);
}

// ---------------------------------------------------------------------------
// Voices

static void decode_block(spu_voice *v)
{
	static const INT32 fpos[5] = { 0, 60, 115, 98, 122 };
	static const INT32 fneg[5] = { 0, 0, -52, -55, -60 };

	const UINT32 a = v->addr & SPU_RAM_MASK & ~7;
	irq_check(a, 16);

	const UINT8 hdr = spu_ram[a];
	INT32 shift = hdr & 0x0f;
	if (shift > 12) shift = 9;
	INT32 filter = (hdr >> 4) & 7;
	if (filter > 4) filter = 4;
	v->flags = spu_ram[(a + 1) & SPU_RAM_MASK];

	INT32 p0 = v->prev[0], p1 = v->prev[1];
	for (INT32 i = 0; i < 28; i++) {
		const UINT8 b = spu_ram[(a + 2 + (i >> 1)) & SPU_RAM_MASK];
		INT32 s = (INT16)(((i & 1) ? (b >> 4) : (b & 0xf)) << 12) >> shift;
		s += (p0 * fpos[filter] + p1 * fneg[filter] + 32) >> 6;
		s = clamp16(s);
		v->smp[3 + i] = s;
		p1 = p0; p0 = s;
	}
	v->prev[0] = p0; v->prev[1] = p1;
}

static void key_on(INT32 n)
{
	spu_voice *v = &spu.v[n];
	v->addr = (UINT32)R(n * 16 + 6) << 3;
	v->counter = 0;
	v->has_block = 0;
	v->ignore_loop = 0;
	v->prev[0] = v->prev[1] = 0;
	memset(v->smp, 0, sizeof(v->smp));
	v->phase = ENV_ATTACK;
	v->env.level = 0;
	v->env.counter = 0;
	spu.endx &= ~(1 << n);
}

static void key_off(INT32 n)
{
	spu_voice *v = &spu.v[n];
	if (v->phase != ENV_OFF) {
		v->phase = ENV_RELEASE;
		v->env.counter = 0;
	}
}

// one voice for one sample: returns the sample after the envelope
static INT32 voice_sample(INT32 n, INT32 noise)
{
	spu_voice *v = &spu.v[n];

	if (!v->has_block) {
		decode_block(v);
		v->has_block = 1;
		if ((v->flags & 4) && !v->ignore_loop) v->repeat = v->addr & SPU_RAM_MASK & ~7;
	}

	INT32 s;
	if ((R(REG_NON) | (R(REG_NON + 2) << 16)) & (1 << n)) {
		s = noise;
	} else {
		const INT32 idx = (v->counter >> 12) & 0x1f;	// 0..27
		const INT32 g = (v->counter >> 4) & 0xff;
		const INT16 *p = &v->smp[idx];					// p[0..3] = oldest..new
		s  = (gauss[0x0ff - g] * p[0]) >> 15;
		s += (gauss[0x1ff - g] * p[1]) >> 15;
		s += (gauss[0x100 + g] * p[2]) >> 15;
		s += (gauss[0x000 + g] * p[3]) >> 15;
	}

	adsr_tick(v, n);
	s = mul15(s, v->env.level);
	v->out = s;

	// pitch
	INT32 step = R(n * 16 + 4);
	if (n > 0 && ((R(REG_PMON) | (R(REG_PMON + 2) << 16)) & (1 << n))) {
		INT32 factor = spu.v[n - 1].out + 0x8000;
		step = ((INT32)(INT16)step * factor) >> 15;
		step &= 0xffff;
	}
	if (step > 0x3fff) step = 0x4000;
	v->counter += step;

	if ((v->counter >> 12) >= 28) {
		v->counter -= 28 << 12;
		v->has_block = 0;
		v->smp[0] = v->smp[28]; v->smp[1] = v->smp[29]; v->smp[2] = v->smp[30];

		if (v->flags & 1) {
			spu.endx |= 1 << n;
			v->addr = v->repeat;
			if (!(v->flags & 2)) {
				v->phase = ENV_OFF;
				v->env.level = 0;
			}
		} else {
			v->addr = (v->addr + 16) & SPU_RAM_MASK;
		}
	}

	return s;
}

static void noise_tick()
{
	const UINT16 attr = R(REG_ATTR);
	const INT32 nstep = ((attr >> 8) & 3) + 4;
	const INT32 nshift = (attr >> 10) & 0xf;

	spu.noise_timer -= nstep;
	INT32 l = spu.noise_level;
	INT32 parity = ((l >> 15) ^ (l >> 12) ^ (l >> 11) ^ (l >> 10) ^ 1) & 1;
	if (spu.noise_timer < 0) {
		spu.noise_level = ((l << 1) | parity) & 0xffff;
		spu.noise_timer += 0x20000 >> nshift;
		if (spu.noise_timer < 0) spu.noise_timer += 0x20000 >> nshift;
	}
}

// ---------------------------------------------------------------------------
// Reverb

static inline UINT32 rev_addr(INT32 reg_bytes8, INT32 adjust)
{
	// halfword address inside the work area (ESA .. 0x7fffe), relative to the current position
	const UINT32 MASK = (SPU_RAM_SIZE / 2) - 1;
	const UINT32 base = (UINT32)R(REG_ESA) << 2;
	UINT32 off = spu.rev_cur + ((((UINT32)reg_bytes8 << 2) + adjust) & MASK);
	if (off & (MASK + 1)) off += base;
	return (off & MASK) << 1;
}

static inline INT32 rev_rd(INT32 reg, INT32 adjust = 0)
{
	UINT32 a = rev_addr(R(reg), adjust);
	return ram16(a);
}

static inline void rev_wr(INT32 reg, INT32 val)
{
	if (!(R(REG_ATTR) & 0x80)) return;
	UINT32 a = rev_addr(R(reg), 0);
	irq_check(a, 2);
	ram16_w(a, clamp16(val));
}

static inline INT32 rv(INT32 reg) { return (INT16)R(reg); }

// one side (0 = left, 1 = right) of the reverb, at 22050Hz
static INT32 reverb_side(INT32 side, INT32 in)
{
	const INT32 o = side ? 2 : 0;	// right registers follow the left ones

	const INT32 vIIR = rv(0x1c4), vWALL = rv(0x1ce);
	const INT32 vAPF1 = rv(0x1d0), vAPF2 = rv(0x1d2);

	// same side and different side reflections
	{
		const INT32 mSAME = 0x1d4 + o, dSAME = 0x1e0 + o;
		const INT32 mDIFF = 0x1e4 + o, dDIFF = 0x1f0 + (side ? 0 : 2);	// from the other side

		INT32 same_prev = rev_rd(mSAME, -1);
		INT32 same = mul15(in + mul15(rev_rd(dSAME), vWALL) - same_prev, vIIR) + same_prev;
		INT32 diff_prev = rev_rd(mDIFF, -1);
		INT32 diff = mul15(in + mul15(rev_rd(dDIFF), vWALL) - diff_prev, vIIR) + diff_prev;
		rev_wr(mSAME, same);
		rev_wr(mDIFF, diff);
	}

	// early echo
	INT32 out = mul15(rv(0x1c6), rev_rd(0x1d8 + o)) + mul15(rv(0x1c8), rev_rd(0x1dc + o))
			  + mul15(rv(0x1ca), rev_rd(0x1e8 + o)) + mul15(rv(0x1cc), rev_rd(0x1ec + o));

	// all pass filters
	{
		const INT32 mAPF1 = 0x1f4 + o, mAPF2 = 0x1f8 + o;
		INT32 d1 = rev_rd(mAPF1, -((INT32)R(0x1c0) << 2));
		out = clamp16(out - mul15(vAPF1, d1));
		rev_wr(mAPF1, out);
		out = clamp16(mul15(out, vAPF1) + d1);

		INT32 d2 = rev_rd(mAPF2, -((INT32)R(0x1c2) << 2));
		out = clamp16(out - mul15(vAPF2, d2));
		rev_wr(mAPF2, out);
		out = clamp16(mul15(out, vAPF2) + d2);
	}

	return out;
}

static inline INT32 fir_apply(const INT32 *hist, INT32 pos)
{
	INT32 acc = 0;
	for (INT32 i = 0; i < 39; i++) acc += hist[(pos - 38 + i) & 63] * rev_fir[i];
	return acc >> 15;
}

// feed this sample's reverb input, get this sample's reverb output
static void reverb_tick(INT32 inl, INT32 inr, INT32 *outl, INT32 *outr)
{
	const INT32 p = spu.rev_pos;
	spu.rev_in[0][p] = inl;
	spu.rev_in[1][p] = inr;

	// the reverb unit itself runs at half rate: its input is filtered down by the
	// FIR, its output zero stuffed and filtered back up (x2 to make up for the zeros)
	if (spu.odd) {
		INT32 l = reverb_side(0, clamp16(mul15(fir_apply(spu.rev_in[0], p), rv(0x1fc))));
		INT32 r = reverb_side(1, clamp16(mul15(fir_apply(spu.rev_in[1], p), rv(0x1fe))));
		spu.rev_out[0][p] = l;
		spu.rev_out[1][p] = r;

		UINT32 cur = (spu.rev_cur + 1) & ((SPU_RAM_SIZE / 2) - 1);
		UINT32 base = (UINT32)R(REG_ESA) << 2;
		spu.rev_cur = (cur < base) ? base : cur;
	} else {
		spu.rev_out[0][p] = 0;
		spu.rev_out[1][p] = 0;
	}

	*outl = clamp16(fir_apply(spu.rev_out[0], p) * 2);
	*outr = clamp16(fir_apply(spu.rev_out[1], p) * 2);

	spu.rev_pos = (p + 1) & 63;
	spu.odd ^= 1;
}

// ---------------------------------------------------------------------------
// One sample (768 SPU clocks)

static void (*cd_audio_cb)(INT32 *, INT32 *) = NULL;

void PsxSpuSetCdAudioCallback(void (*fn)(INT32 *pnLeft, INT32 *pnRight))
{
	cd_audio_cb = fn;
}

static void spu_tick(INT16 *out)
{
	const UINT16 attr = R(REG_ATTR);

	// the CD keeps playing whatever the SPU does
	INT32 cdl = 0, cdr = 0;
	if (cd_audio_cb) {
		cd_audio_cb(&cdl, &cdr);
		cdl = clamp16(cdl);
		cdr = clamp16(cdr);
	}

	if (!(attr & 0x8000)) {
		out[0] = out[1] = 0;
		return;
	}

	noise_tick();
	const INT32 noise = (INT16)spu.noise_level;
	const UINT32 eon = R(REG_EON) | (R(REG_EON + 2) << 16);

	INT32 suml = 0, sumr = 0, revl = 0, revr = 0;

	for (INT32 n = 0; n < 24; n++) {
		spu_voice *v = &spu.v[n];
		INT32 s = voice_sample(n, noise);

		volume_tick(&v->vol[0], R(n * 16 + 0));
		volume_tick(&v->vol[1], R(n * 16 + 2));

		if (s == 0) continue;
		INT32 l = mul15(s, v->vol[0].level);
		INT32 r = mul15(s, v->vol[1].level);
		suml += l; sumr += r;
		if (eon & (1 << n)) { revl += l; revr += r; }
	}

	// CD audio input
	INT32 cdmixl = 0, cdmixr = 0;
	if (attr & 0x0001) {
		cdmixl = mul15(cdl, (INT16)R(0x1b0));
		cdmixr = mul15(cdr, (INT16)R(0x1b2));
		suml += cdmixl; sumr += cdmixr;
		if (attr & 0x0004) { revl += cdmixl; revr += cdmixr; }
	}

	// capture buffers: CD and voices 1 and 3
	{
		const UINT32 cp = spu.capture_pos << 1;
		ram16_w(0x000 + cp, cdl);
		ram16_w(0x400 + cp, cdr);
		ram16_w(0x800 + cp, clamp16(spu.v[1].out));
		ram16_w(0xc00 + cp, clamp16(spu.v[3].out));
		if (R(REG_RAMCTL) & 0x0c) {
			irq_check(0x000 + cp, 2); irq_check(0x400 + cp, 2);
			irq_check(0x800 + cp, 2); irq_check(0xc00 + cp, 2);
		}
		spu.capture_pos = (spu.capture_pos + 1) & 0x1ff;
		spu.stat = (spu.stat & ~0x800) | ((spu.capture_pos & 0x100) ? 0x800 : 0);
	}

	INT32 rl, rr;
	reverb_tick(clamp16(revl), clamp16(revr), &rl, &rr);
	suml = clamp16(suml) + mul15(rl, rv(REG_EVOLL));
	sumr = clamp16(sumr) + mul15(rr, rv(REG_EVOLR));

	volume_tick(&spu.mvol[0], R(REG_MVOLL));
	volume_tick(&spu.mvol[1], R(REG_MVOLR));

	if (!(attr & 0x4000)) {		// muted (the CD audio isn't)
		out[0] = clamp16(mul15(clamp16(cdmixl), spu.mvol[0].level));
		out[1] = clamp16(mul15(clamp16(cdmixr), spu.mvol[1].level));
		return;
	}

	out[0] = clamp16(mul15(clamp16(suml), spu.mvol[0].level));
	out[1] = clamp16(mul15(clamp16(sumr), spu.mvol[1].level));
}

// bring the SPU up to the CPU's current time
static void spu_sync()
{
	INT32 target = (INT32)(((INT64)PsxTotalCycles() * spu_rate + spu.carry) / spu_cpu_hz);
	if (target > SPU_MAX_FRAME) target = SPU_MAX_FRAME;
	while (spu.frame_samples < target) {
		spu_tick(spu_frame + spu.frame_samples * 2);
		spu.frame_samples++;
	}
}

// ---------------------------------------------------------------------------
// Registers

static UINT16 spu_read16(UINT32 offs)
{
	offs &= 0x3fe;
	spu_sync();

	if (offs < 0x180) {
		const INT32 n = offs >> 4;
		switch (offs & 0xf) {
			case 0x0c: return spu.v[n].env.level;
			case 0x0e: return spu.v[n].repeat >> 3;
		}
		return R(offs);
	}

	switch (offs) {
		case REG_ENDX:		return spu.endx & 0xffff;
		case REG_ENDX + 2:	return spu.endx >> 16;
		case REG_STAT:		return (spu.stat & 0xffc0) | (R(REG_ATTR) & 0x3f) | ((R(REG_ATTR) & 0x20) ? 0x80 : 0);
		case 0x1b8:			return spu.mvol[0].level;
		case 0x1ba:			return spu.mvol[1].level;
	}

	if (offs >= 0x200 && offs < 0x260) {
		const INT32 n = (offs - 0x200) >> 2;
		return spu.v[n].vol[(offs >> 1) & 1].level;
	}

	return R(offs);
}

static void spu_write16(UINT32 offs, UINT16 data)
{
	offs &= 0x3fe;
	spu_sync();

	if (offs < 0x180) {
		const INT32 n = offs >> 4;
		R(offs) = data;
		switch (offs & 0xf) {
			case 0x0c: spu.v[n].env.level = (INT16)data; break;
			case 0x0e: spu.v[n].repeat = ((UINT32)data << 3) & SPU_RAM_MASK; spu.v[n].ignore_loop = 1; break;
		}
		return;
	}

	switch (offs) {
		case REG_KON:
			for (INT32 n = 0; n < 16; n++) if (data & (1 << n)) key_on(n);
		break;
		case REG_KON + 2:
			for (INT32 n = 0; n < 8; n++) if (data & (1 << n)) key_on(16 + n);
		break;
		case REG_KOFF:
			for (INT32 n = 0; n < 16; n++) if (data & (1 << n)) key_off(n);
		break;
		case REG_KOFF + 2:
			for (INT32 n = 0; n < 8; n++) if (data & (1 << n)) key_off(16 + n);
		break;
		case REG_ENDX: case REG_ENDX + 2:
			return;		// read only
		case REG_ESA:
			R(offs) = data;
			spu.rev_cur = (UINT32)data << 2;
		return;
		case REG_TSA:
			spu.xfer_addr = ((UINT32)data << 3) & SPU_RAM_MASK;
		break;
		case REG_FIFO:
			irq_check(spu.xfer_addr, 2);
			ram16_w(spu.xfer_addr, data);
			spu.xfer_addr = (spu.xfer_addr + 2) & SPU_RAM_MASK;
		break;
		case REG_ATTR:
			PsxSpuSchedulePoll((data & 0x8040) == 0x8040);
			if (!(data & 0x40)) spu.stat &= ~0x40;	// acknowledge
			if (!(data & 0x8000)) {
				// SPU off: everything stops
				for (INT32 n = 0; n < 24; n++) { spu.v[n].phase = ENV_OFF; spu.v[n].env.level = 0; }
			}
		break;
		case REG_STAT:
			return;
	}

	R(offs) = data;
}

// ---------------------------------------------------------------------------
// DMA (channel 4)

static void spu_dma_write(UINT32 *ram, UINT32 addr, INT32 words)
{
	spu_sync();
	const UINT32 mask = PsxGetRamSize() - 1;
	irq_check(spu.xfer_addr, words * 4);
	for (INT32 i = 0; i < words; i++) {
		UINT32 d = ram[((addr + i * 4) & mask) >> 2];
		ram16_w(spu.xfer_addr, d & 0xffff);
		ram16_w(spu.xfer_addr + 2, d >> 16);
		spu.xfer_addr = (spu.xfer_addr + 4) & SPU_RAM_MASK;
	}
}

static void spu_dma_read(UINT32 *ram, UINT32 addr, INT32 words)
{
	spu_sync();
	const UINT32 mask = PsxGetRamSize() - 1;
	irq_check(spu.xfer_addr, words * 4);
	for (INT32 i = 0; i < words; i++) {
		UINT32 d = (UINT16)ram16(spu.xfer_addr) | ((UINT32)(UINT16)ram16(spu.xfer_addr + 2) << 16);
		ram[((addr + i * 4) & mask) >> 2] = d;
		spu.xfer_addr = (spu.xfer_addr + 4) & SPU_RAM_MASK;
	}
}

// ---------------------------------------------------------------------------

void PsxSpuSetCpuHz(INT32 nCpuHz)
{
	spu_cpu_hz = nCpuHz;
	spu.carry = 0;
}

void PsxSpuInit(INT32 nSpuClock)
{
	spu_rate = nSpuClock / 768;
	spu_ram = (UINT8 *)BurnMalloc(SPU_RAM_SIZE);
	spu_frame = (INT16 *)BurnMalloc(SPU_MAX_FRAME * 2 * sizeof(INT16));
	spu_cpu_hz = PsxGetCpuHz();
	spu_enabled = 1;

	PsxSetSpuHandlers(spu_read16, spu_write16);
	PsxSetDmaReadCallback(4, spu_dma_read);
	PsxSetDmaWriteCallback(4, spu_dma_write);

	PsxSpuReset();
}

void PsxSpuExit()
{
	if (!spu_enabled) return;
	PsxSetSpuHandlers(NULL, NULL);
	BurnFree(spu_ram);
	BurnFree(spu_frame);
	spu_enabled = 0;
}

void PsxSpuReset()
{
	if (!spu_enabled) return;
	memset(&spu, 0, sizeof(spu));
	memset(spu_ram, 0, SPU_RAM_SIZE);
}

// a catch-up while the SPU IRQ is enabled (from the core's event)
void PsxSpuPoll()
{
	if (!spu_enabled) return;
	spu_sync();
	if ((R(REG_ATTR) & 0x8040) == 0x8040) PsxSpuSchedulePoll(1);
}

// render the rest of this frame and resample it to nLen stereo samples
// (call once per frame, before the next PsxNewFrame())
void PsxSpuUpdate(INT16 *pOut, INT32 nLen)
{
	if (!spu_enabled) return;

	spu_sync();

	INT64 total = (INT64)PsxTotalCycles() * spu_rate + spu.carry;
	INT32 n = spu.frame_samples;
	spu.carry = total - (INT64)n * spu_cpu_hz;
	if (spu.carry < 0 || spu.carry > spu_cpu_hz * 64) spu.carry = 0;	// (after a reset / state load)

	if (pOut && nLen > 0) {
		if (n <= 0) {
			memset(pOut, 0, nLen * 2 * sizeof(INT16));
		} else {
			// linear resampling; output i sits at source position (i + 1) * n / nLen - 1
			const INT16 *src = spu_frame;
			for (INT32 i = 0; i < nLen; i++) {
				INT32 pos16 = (INT32)(((INT64)(i + 1) * n << 16) / nLen) - 0x10000;
				INT32 idx = pos16 >> 16, frac = pos16 & 0xffff;
				for (INT32 c = 0; c < 2; c++) {
					INT32 a = (idx < 0) ? spu.last_out[c] : src[idx * 2 + c];
					INT32 b = (idx + 1 < n) ? src[(idx + 1) * 2 + c] : a;
					INT32 s = a + (((b - a) * frac) >> 16);
					pOut[i * 2 + c] = (INT16)((s * 3) >> 2);
				}
			}
		}
	}

	if (n > 0) {
		spu.last_out[0] = spu_frame[(n - 1) * 2 + 0];
		spu.last_out[1] = spu_frame[(n - 1) * 2 + 1];
	}
	spu.frame_samples = 0;
}

void PsxSpuScan(INT32 nAction)
{
	if (!spu_enabled) return;

	if (nAction & ACB_VOLATILE) {
		ScanVar(spu_ram, SPU_RAM_SIZE, "SPU RAM");

		ScanVar(&spu, sizeof(spu), "SPU");
	}
}
