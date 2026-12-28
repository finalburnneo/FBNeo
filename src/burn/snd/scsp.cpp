// Yamaha YMF292-F (SCSP), from MAME's scsp.cpp / scspdsp.cpp (ElSemi, R. Belmont, kingshriek)
// FBNeo: one chip, rendered at its own rate (clock / 512) up to the cpu's position, resampled per frame.

#include "burnint.h"
#include "scsp.h"
#include <math.h>

#define SHIFT		12
#define LFO_SHIFT	8
#define FIX(v)		((UINT32)((float)(1 << SHIFT) * (v)))
#define EG_SHIFT	16

enum { SCSP_ATTACK = 0, SCSP_DECAY1, SCSP_DECAY2, SCSP_RELEASE };

struct scsp_eg {
	INT32 volume;
	INT32 state;
	INT32 step;
	INT32 AR, D1R, D2R, RR;
	INT32 DL;
	UINT8 EGHOLD;
	UINT8 LPLINK;
};

struct scsp_lfo {
	UINT16 phase;
	UINT32 phase_step;
};

struct scsp_slot {
	union {
		UINT16 data[0x10];
		UINT8 datab[0x20];
	} udata;

	UINT8 Backwards;
	UINT8 active;
	UINT32 cur_addr;
	UINT32 nxt_addr;
	UINT32 step;
	scsp_eg EG;
	scsp_lfo PLFO;
	scsp_lfo ALFO;
	INT32 slot;
	INT16 Prev;
};

struct scsp_dsp {
	UINT32 RBP;
	UINT32 RBL;

	INT16 COEF[64];
	UINT16 MADRS[32];
	UINT16 MPRO[128 * 4];
	INT32 TEMP[128];
	INT32 MEMS[32];
	UINT32 DEC;

	INT32 MIXS[16];
	INT16 EXTS[2];

	INT16 EFREG[16];

	UINT8 Stopped;
	INT32 LastStep;
};

// saved state
struct scsp_state {
	union {
		UINT16 data[0x30 / 2];
		UINT8 datab[0x30];
	} udata;

	scsp_slot Slots[32];
	INT16 RINGBUF[128];
	UINT8 BUFPTR;

	UINT32 IrqTimA, IrqTimBC, IrqMidi, IrqCPU, IrqDMA;

	UINT8 latched_MSLC;
	UINT16 latched_MSLC_data;
	UINT8 MidiOutStack[32];
	UINT8 MidiOutW, MidiOutR;
	UINT8 MidiInOverflow;
	UINT8 MidiStack[32];
	UINT8 MidiW, MidiR;

	INT32 TimPris[3];
	INT32 TimCnt[3];
	UINT32 sample_clock;	// free running, the index of the next sample
	INT32 cycle_phase;		// cpu cycles * rate past the last sample of the previous frame
	UINT32 timer_due[3];	// sample that sets the timer's interrupt
	UINT8 timer_on[3];
	INT32 midi_out_left;	// in samples << 16, the byte being sent

	UINT32 dma_dmea;
	UINT16 dma_drga;
	UINT16 dma_dtlg;
	UINT8 dma_dgate;
	UINT8 dma_ddir;

	UINT16 mcieb;
	UINT16 mcipd;

	UINT32 rng;

	scsp_dsp DSP;
};

static scsp_state sc;

static UINT8 *scsp_ram;
static UINT32 scsp_ram_size;
static INT32 scsp_rate;
static void (*scsp_irq)(INT32, INT32);
static void (*scsp_midi_out)(UINT8);
static INT32 (*scsp_cycles)();
static INT32 scsp_cpu_clock;
static double scsp_volume;

static UINT16 read_mask;
static INT32 side_effects_disabled;
static UINT32 irq_lines;	// level presented to the 68000

static INT16 *RBUFDST;

static INT32 *scsp_buffer;	// stereo, the frame's samples
static INT32 samples_done;
#define SCSP_BUFFER_SIZE	0x2000

// the slots' lfo tables, set from their registers
static INT32 *plfo_table[32], *plfo_scale[32];
static INT32 *alfo_table[32], *alfo_scale[32];

// tables
static INT32 EG_TABLE[0x400];
static INT32 LPANTABLE[0x10000];
static INT32 RPANTABLE[0x10000];
static INT32 ARTABLE[64], DRTABLE[64];
static INT32 PLFO_TRI[256], PLFO_SQR[256], PLFO_SAW[256], PLFO_NOI[256];
static INT32 ALFO_TRI[256], ALFO_SQR[256], ALFO_SAW[256], ALFO_NOI[256];
static INT32 PSCALES[8][256];
static INT32 ASCALES[8][256];

#define KEYONEX(slot)	((slot->udata.data[0x0] >> 0x0) & 0x1000)
#define KEYONB(slot)	((slot->udata.data[0x0] >> 0x0) & 0x0800)
#define SBCTL(slot)		((slot->udata.data[0x0] >> 0x9) & 0x0003)
#define SSCTL(slot)		((slot->udata.data[0x0] >> 0x7) & 0x0003)
#define LPCTL(slot)		((slot->udata.data[0x0] >> 0x5) & 0x0003)
#define PCM8B(slot)		((slot->udata.data[0x0] >> 0x0) & 0x0010)

#define SA(slot)		(((slot->udata.data[0x0] & 0xF) << 16) | (slot->udata.data[0x1]))
#define LSA(slot)		(slot->udata.data[0x2])
#define LEA(slot)		(slot->udata.data[0x3])

#define D2R(slot)		((slot->udata.data[0x4] >> 0xB) & 0x001F)
#define D1R(slot)		((slot->udata.data[0x4] >> 0x6) & 0x001F)
#define EGHOLD(slot)	((slot->udata.data[0x4] >> 0x0) & 0x0020)
#define AR(slot)		((slot->udata.data[0x4] >> 0x0) & 0x001F)

#define LPSLNK(slot)	((slot->udata.data[0x5] >> 0x0) & 0x4000)
#define KRS(slot)		((slot->udata.data[0x5] >> 0xA) & 0x000F)
#define DL(slot)		((slot->udata.data[0x5] >> 0x5) & 0x001F)
#define RR(slot)		((slot->udata.data[0x5] >> 0x0) & 0x001F)

#define STWINH(slot)	((slot->udata.data[0x6] >> 0x0) & 0x0200)
#define SDIR(slot)		((slot->udata.data[0x6] >> 0x0) & 0x0100)
#define TL(slot)		((slot->udata.data[0x6] >> 0x0) & 0x00FF)

#define MDL(slot)		((slot->udata.data[0x7] >> 0xC) & 0x000F)
#define MDXSL(slot)		((slot->udata.data[0x7] >> 0x6) & 0x003F)
#define MDYSL(slot)		((slot->udata.data[0x7] >> 0x0) & 0x003F)

#define OCT(slot)		((slot->udata.data[0x8] >> 0xB) & 0x000F)
#define FNS(slot)		((slot->udata.data[0x8] >> 0x0) & 0x03FF)

#define LFORE(slot)		((slot->udata.data[0x9] >> 0x0) & 0x8000)
#define LFOF(slot)		((slot->udata.data[0x9] >> 0xA) & 0x001F)
#define PLFOWS(slot)	((slot->udata.data[0x9] >> 0x8) & 0x0003)
#define PLFOS(slot)		((slot->udata.data[0x9] >> 0x5) & 0x0007)
#define ALFOWS(slot)	((slot->udata.data[0x9] >> 0x3) & 0x0003)
#define ALFOS(slot)		((slot->udata.data[0x9] >> 0x0) & 0x0007)

#define ISEL(slot)		((slot->udata.data[0xA] >> 0x3) & 0x000F)
#define IMXL(slot)		((slot->udata.data[0xA] >> 0x0) & 0x0007)

#define DISDL(slot)		((slot->udata.data[0xB] >> 0xD) & 0x0007)
#define DIPAN(slot)		((slot->udata.data[0xB] >> 0x8) & 0x001F)
#define EFSDL(slot)		((slot->udata.data[0xB] >> 0x5) & 0x0007)
#define EFPAN(slot)		((slot->udata.data[0xB] >> 0x0) & 0x001F)

#define MEM4B()		((sc.udata.data[0] >> 0x0) & 0x0200)
#define DAC18B()	((sc.udata.data[0] >> 0x0) & 0x0100)
#define MVOL()		((sc.udata.data[0] >> 0x0) & 0x000F)
#define RBL()		((sc.udata.data[1] >> 0x7) & 0x0003)
#define RBP()		((sc.udata.data[1] >> 0x0) & 0x003F)

#define SCILV0()	((sc.udata.data[0x24 / 2] >> 0x0) & 0xff)
#define SCILV1()	((sc.udata.data[0x26 / 2] >> 0x0) & 0xff)
#define SCILV2()	((sc.udata.data[0x28 / 2] >> 0x0) & 0xff)

#define SCIMID	3
#define SCIDMA	4
#define SCIIRQ	5
#define SCITMA	6
#define SCITMB	7

static const double ARTimes[64] = {100000/*infinity*/,100000/*infinity*/,8100.0,6900.0,6000.0,4800.0,4000.0,3400.0,3000.0,2400.0,2000.0,1700.0,1500.0,
					1200.0,1000.0,860.0,760.0,600.0,500.0,430.0,380.0,300.0,250.0,220.0,190.0,150.0,130.0,110.0,95.0,
					76.0,63.0,55.0,47.0,38.0,31.0,27.0,24.0,19.0,15.0,13.0,12.0,9.4,7.9,6.8,6.0,4.7,3.8,3.4,3.0,2.4,
					2.0,1.8,1.6,1.3,1.1,0.93,0.85,0.65,0.53,0.44,0.40,0.35,0.0,0.0};
static const double DRTimes[64] = {100000/*infinity*/,100000/*infinity*/,118200.0,101300.0,88600.0,70900.0,59100.0,50700.0,44300.0,35500.0,29600.0,25300.0,22200.0,17700.0,
					14800.0,12700.0,11100.0,8900.0,7400.0,6300.0,5500.0,4400.0,3700.0,3200.0,2800.0,2200.0,1800.0,1600.0,1400.0,1100.0,
					920.0,790.0,690.0,550.0,460.0,390.0,340.0,270.0,230.0,200.0,170.0,140.0,110.0,98.0,85.0,68.0,57.0,49.0,43.0,34.0,
					28.0,25.0,22.0,18.0,14.0,12.0,11.0,8.5,7.1,6.1,5.4,4.3,3.6,3.1};

static const float SDLT[8] = {-1000000.0f,-36.0f,-30.0f,-24.0f,-18.0f,-12.0f,-6.0f,0.0f};

static const float LFOFreq[32] = {
	0.17f,0.19f,0.23f,0.27f,0.34f,0.39f,0.45f,0.55f,0.68f,0.78f,0.92f,1.10f,1.39f,1.60f,1.87f,2.27f,
	2.87f,3.31f,3.92f,4.79f,6.15f,7.18f,8.60f,10.8f,14.4f,17.2f,21.5f,28.7f,43.1f,57.4f,86.1f,172.3f
};
static const float ASCALE[8] = {0.0f,0.4f,0.8f,1.5f,3.0f,6.0f,12.0f,24.0f};
static const float PSCALE[8] = {0.0f,7.0f,13.5f,27.0f,55.0f,112.0f,230.0f,494.0f};

// -----------------------------------------------------------------------------
// sound ram, as the 68000 stores it (16-bit words in host order)

static inline UINT8 ram_read_byte(UINT32 addr)
{
	addr &= 0xfffff;
	if (addr >= scsp_ram_size) return 0;
#ifdef LSB_FIRST
	return scsp_ram[addr ^ 1];
#else
	return scsp_ram[addr];
#endif
}

static inline UINT16 ram_read_word(UINT32 addr)
{
	addr &= 0xffffe;
	if (addr >= scsp_ram_size) return 0;
	return *((UINT16*)(scsp_ram + addr));
}

static inline void ram_write_word(UINT32 addr, UINT16 data)
{
	addr &= 0xffffe;
	if (addr >= scsp_ram_size) return;
	*((UINT16*)(scsp_ram + addr)) = data;
}

static inline INT32 sext24(INT32 v)
{
	return (INT32)((UINT32)v << 8) >> 8;
}

static inline INT32 sext13(INT32 v)
{
	return (INT32)((UINT32)v << 19) >> 19;
}

static UINT32 scsp_rand()
{
	sc.rng = sc.rng * 1103515245 + 12345;
	return sc.rng >> 16;
}

// -----------------------------------------------------------------------------
// dsp

static UINT16 dsp_pack(INT32 val)
{
	INT32 sign = (val >> 23) & 1;
	UINT32 temp = (val ^ (val << 1)) & 0xFFFFFF;
	INT32 exponent = 0;
	for (INT32 k = 0; k < 12; k++) {
		if (temp & 0x800000) break;
		temp <<= 1;
		exponent += 1;
	}
	if (exponent < 12)
		val = (val << exponent) & 0x3FFFFF;
	else
		val <<= 11;
	val >>= 11;
	val &= 0x7FF;
	val |= sign << 15;
	val |= exponent << 11;

	return (UINT16)val;
}

static INT32 dsp_unpack(UINT16 val)
{
	INT32 sign = (val >> 15) & 1;
	INT32 exponent = (val >> 11) & 0xF;
	INT32 mantissa = val & 0x7FF;
	INT32 uval = mantissa << 11;
	if (exponent > 11) {
		exponent = 11;
		uval |= sign << 22;
	} else {
		uval |= (sign ^ 1) << 22;
	}
	uval |= sign << 23;
	uval = sext24(uval);
	uval >>= exponent;

	return uval;
}

// the program's steps, decoded when written (not saved: rebuilt from MPRO)
enum {
	DF_TWT = 1 << 0, DF_XSEL = 1 << 1, DF_IWT = 1 << 2, DF_MRD = 1 << 3, DF_MWT = 1 << 4, DF_TABLE = 1 << 5,
	DF_EWT = 1 << 6, DF_ADRL = 1 << 7, DF_FRCL = 1 << 8, DF_YRL = 1 << 9, DF_NEGB = 1 << 10, DF_BACC = 1 << 11,
	DF_BTEMP = 1 << 12, DF_NOFL = 1 << 13, DF_ADREB = 1 << 14, DF_NXADR = 1 << 15
};

struct dsp_op {
	UINT32 flags;
	UINT8 TRA, TWA, IWA, EWA, COEF, MASA, YSEL, SHFT;
	UINT8 IRA, in_kind, in_idx;	// in_kind: 0 MEMS, 1 MIXS, 2 EXTS, 3 stops the program
};
static dsp_op dsp_ops[128];

static void dsp_decode(INT32 step)
{
	const UINT16 *IPtr = sc.DSP.MPRO + (step * 4);
	dsp_op *o = &dsp_ops[step];
	UINT32 f = 0;

	o->TRA  = (IPtr[0] >> 8) & 0x7f;
	if (IPtr[0] & 0x80) f |= DF_TWT;
	o->TWA  = (IPtr[0] >> 0) & 0x7f;

	if (IPtr[1] & 0x8000) f |= DF_XSEL;
	o->YSEL = (IPtr[1] >> 13) & 0x03;
	o->IRA  = (IPtr[1] >>  6) & 0x3f;
	if (IPtr[1] & 0x20) f |= DF_IWT;
	o->IWA  = (IPtr[1] >>  0) & 0x1f;

	if (o->IRA <= 0x1f) { o->in_kind = 0; o->in_idx = o->IRA; }
	else if (o->IRA <= 0x2f) { o->in_kind = 1; o->in_idx = o->IRA - 0x20; }
	else if (o->IRA <= 0x31) { o->in_kind = 2; o->in_idx = o->IRA - 0x30; }
	else { o->in_kind = 3; o->in_idx = 0; }

	// memory accesses on the odd steps
	if (IPtr[2] & 0x8000) f |= DF_TABLE;
	if ((IPtr[2] & 0x4000) && (step & 1)) f |= DF_MWT;
	if ((IPtr[2] & 0x2000) && (step & 1)) f |= DF_MRD;
	if (IPtr[2] & 0x1000) f |= DF_EWT;
	o->EWA  = (IPtr[2] >> 8) & 0x0f;
	if (IPtr[2] & 0x80) f |= DF_ADRL;
	if (IPtr[2] & 0x40) f |= DF_FRCL;
	o->SHFT = (IPtr[2] >> 4) & 0x03;
	if (IPtr[2] & 0x08) f |= DF_YRL;
	if (!(IPtr[2] & 0x02)) {	// ZERO
		f |= (IPtr[2] & 0x01) ? DF_BACC : DF_BTEMP;
		if (IPtr[2] & 0x04) f |= DF_NEGB;
	}

	if (IPtr[3] & 0x8000) f |= DF_NOFL;
	o->COEF = (IPtr[3] >> 9) & 0x3f;
	o->MASA = (IPtr[3] >> 2) & 0x1f;
	if (IPtr[3] & 0x02) f |= DF_ADREB;
	if (IPtr[3] & 0x01) f |= DF_NXADR;

	o->flags = f;
}

static void dsp_decode_all()
{
	for (INT32 i = 0; i < 128; i++) dsp_decode(i);
}

static void dsp_init()
{
	memset(&sc.DSP, 0, sizeof(sc.DSP));
	sc.DSP.RBL = 8 * 1024;
	sc.DSP.Stopped = 1;
	dsp_decode_all();
}

static void dsp_start()
{
	scsp_dsp *d = &sc.DSP;
	d->Stopped = 0;
	INT32 i;
	for (i = 127; i >= 0; --i) {
		UINT16 *IPtr = d->MPRO + (i * 4);
		if (IPtr[0] || IPtr[1] || IPtr[2] || IPtr[3]) break;
	}
	d->LastStep = i + 1;
}

static inline INT32 clamp24(INT32 v)
{
	return (v < -0x00800000) ? -0x00800000 : ((v > 0x007fffff) ? 0x007fffff : v);
}

static void dsp_step()
{
	scsp_dsp *d = &sc.DSP;

	if (d->Stopped) return;

	memset(d->EFREG, 0, sizeof(d->EFREG));

	INT32 ACC = 0;
	INT32 MEMVAL = 0;
	INT32 FRC_REG = 0;
	INT32 Y_REG = 0;
	UINT32 ADRS_REG = 0;

	INT32 *TEMP = d->TEMP;
	const UINT32 DEC = d->DEC;

	for (INT32 step = 0; step < d->LastStep; ++step)
	{
		const dsp_op *o = &dsp_ops[step];
		const UINT32 f = o->flags;

		INT32 INPUTS;
		switch (o->in_kind) {
			case 0: INPUTS = d->MEMS[o->in_idx]; break;
			case 1: INPUTS = d->MIXS[o->in_idx] << 4; break;
			case 2: INPUTS = d->EXTS[o->in_idx] << 8; break;
			default: return;
		}
		INPUTS = sext24(INPUTS);

		if (f & DF_IWT) {
			d->MEMS[o->IWA] = MEMVAL;
			if (o->IRA == o->IWA) INPUTS = MEMVAL;
		}

		const INT32 T = sext24(TEMP[(o->TRA + DEC) & 0x7f]);

		INT32 B = 0;
		if (f & DF_BACC) B = ACC;
		else if (f & DF_BTEMP) B = T;
		if (f & DF_NEGB) B = 0 - B;

		const INT32 X = (f & DF_XSEL) ? INPUTS : T;

		INT32 Y;
		switch (o->YSEL) {
			case 0: Y = FRC_REG; break;
			case 1: Y = d->COEF[o->COEF] >> 3; break;
			case 2: Y = (Y_REG >> 11) & 0x1fff; break;
			default: Y = (Y_REG >> 4) & 0x0fff; break;
		}

		if (f & DF_YRL) Y_REG = INPUTS;

		INT32 SHIFTED;
		switch (o->SHFT) {
			case 0: SHIFTED = clamp24(ACC); break;
			case 1: SHIFTED = clamp24(ACC * 2); break;
			case 2: SHIFTED = sext24(ACC * 2); break;
			default: SHIFTED = sext24(ACC); break;
		}

		ACC = (INT32)((((INT64)X * (INT64)sext13(Y)) >> 12) + B);

		if (f & DF_TWT) TEMP[(o->TWA + DEC) & 0x7f] = SHIFTED;

		if (f & DF_FRCL) {
			if (o->SHFT == 3) FRC_REG = SHIFTED & 0x0fff;
			else FRC_REG = (SHIFTED >> 11) & 0x1fff;
		}

		if (f & (DF_MRD | DF_MWT)) {
			UINT32 ADDR = d->MADRS[o->MASA];
			if (!(f & DF_TABLE)) ADDR += DEC;
			if (f & DF_ADREB) ADDR += ADRS_REG & 0x0FFF;
			if (f & DF_NXADR) ADDR++;
			if (!(f & DF_TABLE)) ADDR &= d->RBL - 1;
			else ADDR &= 0xffff;
			ADDR += d->RBP << 12;
			ADDR <<= 1;
			if (f & DF_MRD) {
				if (f & DF_NOFL) MEMVAL = ram_read_word(ADDR) << 8;
				else MEMVAL = dsp_unpack(ram_read_word(ADDR));
			}
			if (f & DF_MWT) {
				if (f & DF_NOFL) ram_write_word(ADDR, SHIFTED >> 8);
				else ram_write_word(ADDR, dsp_pack(SHIFTED));
			}
		}

		if (f & DF_ADRL) {
			if (o->SHFT == 3) ADRS_REG = (SHIFTED >> 12) & 0xfff;
			else ADRS_REG = INPUTS >> 16;
		}

		if (f & DF_EWT) d->EFREG[o->EWA] += SHIFTED >> 8;
	}

	--d->DEC;
	memset(d->MIXS, 0, sizeof(d->MIXS));
}

// -----------------------------------------------------------------------------
// interrupts

static UINT8 DecodeSCI(UINT8 irq)
{
	UINT8 SCI = 0;
	SCI |= (SCILV0() & (1 << irq)) ? 1 : 0;
	SCI |= ((SCILV1() & (1 << irq)) ? 1 : 0) << 1;
	SCI |= ((SCILV2() & (1 << irq)) ? 1 : 0) << 2;
	return SCI;
}

// the 68000 sees the highest level among the enabled pending interrupts
static void CheckPendingIRQ()
{
	if (sc.MidiW != sc.MidiR) sc.udata.data[0x20 / 2] |= 8;

	UINT32 act = sc.udata.data[0x20 / 2] & sc.udata.data[0x1e / 2];
	UINT32 top = 0;
	if (act & 0x020) { if (sc.IrqCPU > top) top = sc.IrqCPU; }
	if (act & 0x040) { if (sc.IrqTimA > top) top = sc.IrqTimA; }
	if (act & 0x180) { if (sc.IrqTimBC > top) top = sc.IrqTimBC; }
	if (act & 0x008) { if (sc.IrqMidi > top) top = sc.IrqMidi; }

	if (top != irq_lines) {
		irq_lines = top;
		if (scsp_irq) scsp_irq(top, top ? CPU_IRQSTATUS_ACK : CPU_IRQSTATUS_NONE);
	}
}

static void (*scsp_main_irq)(INT32 state) = NULL;

// the main cpu's interrupt (saturn: scu sound request), not connected on model 2
static void MainCheckPendingIRQ(UINT16 irq_type)
{
	sc.mcipd |= irq_type;
	if (scsp_main_irq) scsp_main_irq((sc.mcipd & sc.mcieb) ? 1 : 0);
}

static void (*scsp_exts)(INT16 *lr) = NULL;

void SCSPSetExtsCallback(void (*exts)(INT16 *lr))
{
	scsp_exts = exts;
}

void SCSPSetMainIRQCallback(void (*main_irq)(INT32 state))
{
	scsp_main_irq = main_irq;
}

static void timer_expired(INT32 n)
{
	static const UINT16 bits[3] = { 0x40, 0x80, 0x100 };

	sc.TimCnt[n] = 0xFFFF;
	sc.udata.data[0x20 / 2] |= bits[n];
	sc.udata.data[(0x18 + n * 2) / 2] &= 0xff00;
	sc.udata.data[(0x18 + n * 2) / 2] |= sc.TimCnt[n] >> 8;

	CheckPendingIRQ();
	if (n == 0) MainCheckPendingIRQ(0x40);
}

static void timer_start(INT32 n)
{
	UINT16 reg = sc.udata.data[(0x18 + n * 2) / 2];
	INT32 p = (reg >> 8) & 0x7;

	sc.TimPris[n] = 1 << p;
	sc.TimCnt[n] = (reg & 0xff) << 8;

	// an 8-bit up counter, loaded on the next sample boundary of its prescaler, that interrupts
	// as it overflows: a real sega rally cabinet's timer a period is 51 samples for 0xce
	sc.timer_due[n] = ((sc.sample_clock >> p) + 256 - (reg & 0xff)) << p;
	sc.timer_on[n] = 1;
}

// -----------------------------------------------------------------------------
// slots

static inline INT32 clampi(INT32 v, INT32 lo, INT32 hi)
{
	return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static INT32 Get_AR(INT32 base, INT32 R)
{
	return ARTABLE[clampi(base + (R << 1), 0, 63)];
}

static INT32 Get_DR(INT32 base, INT32 R)
{
	return DRTABLE[clampi(base + (R << 1), 0, 63)];
}

static void StopSlot(scsp_slot *slot, INT32 keyoff);

static void Compute_EG(scsp_slot *slot)
{
	INT32 octave = (OCT(slot) ^ 8) - 8;
	INT32 rate;
	if (KRS(slot) != 0xf)
		rate = octave + 2 * KRS(slot) + ((FNS(slot) >> 9) & 1);
	else
		rate = 0;

	slot->EG.volume = 0x17F << EG_SHIFT;
	slot->EG.AR = Get_AR(rate, AR(slot));
	slot->EG.D1R = Get_DR(rate, D1R(slot));
	slot->EG.D2R = Get_DR(rate, D2R(slot));
	slot->EG.RR = Get_DR(rate, RR(slot));
	slot->EG.DL = 0x1f - DL(slot);
	slot->EG.EGHOLD = EGHOLD(slot);
}

static INT32 EG_Update(scsp_slot *slot)
{
	switch (slot->EG.state)
	{
		case SCSP_ATTACK:
			slot->EG.volume += slot->EG.AR;
			if (slot->EG.volume >= (0x3ff << EG_SHIFT)) {
				if (!LPSLNK(slot)) {
					slot->EG.state = SCSP_DECAY1;
					if (slot->EG.D1R >= (1024 << EG_SHIFT)) slot->EG.state = SCSP_DECAY2;
				}
				slot->EG.volume = 0x3ff << EG_SHIFT;
			}
			if (slot->EG.EGHOLD) return 0x3ff << (SHIFT - 10);
			break;

		case SCSP_DECAY1:
			slot->EG.volume -= slot->EG.D1R;
			if (slot->EG.volume <= 0) slot->EG.volume = 0;
			if (slot->EG.volume >> (EG_SHIFT + 5) <= slot->EG.DL) slot->EG.state = SCSP_DECAY2;
			break;

		case SCSP_DECAY2:
			if (D2R(slot) == 0) return (slot->EG.volume >> EG_SHIFT) << (SHIFT - 10);
			slot->EG.volume -= slot->EG.D2R;
			if (slot->EG.volume <= 0) slot->EG.volume = 0;
			break;

		case SCSP_RELEASE:
			slot->EG.volume -= slot->EG.RR;
			if (slot->EG.volume <= 0) {
				slot->EG.volume = 0;
				StopSlot(slot, 0);
			}
			break;

		default:
			return 1 << SHIFT;
	}
	return (slot->EG.volume >> EG_SHIFT) << (SHIFT - 10);
}

static UINT32 Step(scsp_slot *slot)
{
	INT32 octave = (OCT(slot) ^ 8) - 8 + SHIFT - 10;
	UINT32 Fn = FNS(slot) + (1 << 10);
	if (octave >= 0) Fn <<= octave;
	else Fn >>= -octave;
	return Fn;
}

static void LFO_ComputeStep(INT32 s, scsp_lfo *LFO, UINT32 lfof, UINT32 lfows, UINT32 lfos, INT32 alfo)
{
	float step = (float)LFOFreq[lfof] * 256.0f / 44100.0f;
	LFO->phase_step = (UINT32)((float)(1 << LFO_SHIFT) * step);
	if (alfo) {
		switch (lfows) {
			case 0: alfo_table[s] = ALFO_SAW; break;
			case 1: alfo_table[s] = ALFO_SQR; break;
			case 2: alfo_table[s] = ALFO_TRI; break;
			case 3: alfo_table[s] = ALFO_NOI; break;
		}
		alfo_scale[s] = ASCALES[lfos];
	} else {
		switch (lfows) {
			case 0: plfo_table[s] = PLFO_SAW; break;
			case 1: plfo_table[s] = PLFO_SQR; break;
			case 2: plfo_table[s] = PLFO_TRI; break;
			case 3: plfo_table[s] = PLFO_NOI; break;
		}
		plfo_scale[s] = PSCALES[lfos];
	}
}

static void Compute_LFO(scsp_slot *slot)
{
	if (PLFOS(slot) != 0) LFO_ComputeStep(slot->slot, &slot->PLFO, LFOF(slot), PLFOWS(slot), PLFOS(slot), 0);
	if (ALFOS(slot) != 0) LFO_ComputeStep(slot->slot, &slot->ALFO, LFOF(slot), ALFOWS(slot), ALFOS(slot), 1);
}

static inline INT32 PLFO_Step(scsp_slot *slot)
{
	scsp_lfo *LFO = &slot->PLFO;
	LFO->phase += LFO->phase_step;
	INT32 p = plfo_table[slot->slot][(LFO->phase >> LFO_SHIFT) & 0xff];
	p = plfo_scale[slot->slot][p + 128];
	return p << (SHIFT - LFO_SHIFT);
}

static inline INT32 ALFO_Step(scsp_slot *slot)
{
	scsp_lfo *LFO = &slot->ALFO;
	LFO->phase += LFO->phase_step;
	INT32 p = alfo_table[slot->slot][(LFO->phase >> LFO_SHIFT) & 0xff];
	p = alfo_scale[slot->slot][p];
	return p << (SHIFT - LFO_SHIFT);
}

static void StartSlot(scsp_slot *slot)
{
	slot->active = 1;
	slot->cur_addr = 0;
	slot->nxt_addr = 1 << SHIFT;
	slot->step = Step(slot);
	Compute_EG(slot);
	slot->EG.state = SCSP_ATTACK;
	slot->EG.volume = 0x17F << EG_SHIFT;
	slot->Prev = 0;
	slot->Backwards = 0;

	Compute_LFO(slot);
}

static void StopSlot(scsp_slot *slot, INT32 keyoff)
{
	if (keyoff) slot->EG.state = SCSP_RELEASE;
	else slot->active = 0;
	slot->udata.data[0] &= ~0x800;
}

// -----------------------------------------------------------------------------
// registers

static void exec_dma();
static UINT16 r16(UINT32 addr);
static void w16(UINT32 addr, UINT16 val);

static void UpdateSlotReg(INT32 s, INT32 r)
{
	scsp_slot *slot = sc.Slots + s;
	switch (r & 0x3f)
	{
		case 0:
		case 1:
			if (KEYONEX(slot)) {
				for (INT32 sl = 0; sl < 32; ++sl) {
					scsp_slot *s2 = sc.Slots + sl;
					if (KEYONB(s2) && s2->EG.state == SCSP_RELEASE) StartSlot(s2);
					if (!KEYONB(s2)) StopSlot(s2, 1);
				}
				slot->udata.data[0] &= ~0x1000;
			}
			break;

		case 0x10:
		case 0x11:
			slot->step = Step(slot);
			break;

		case 0xA:
		case 0xB:
			slot->EG.RR = Get_DR(0, RR(slot));
			slot->EG.DL = 0x1f - DL(slot);
			break;

		case 0x12:
		case 0x13:
			Compute_LFO(slot);
			break;
	}
}

static void midi_out_start()
{
	sc.midi_out_left = (scsp_rate * 10 << 16) / 31250;	// 10 bits at 31250 bauds
}

static void UpdateReg(INT32 reg)
{
	switch (reg & 0x3f)
	{
		case 0x2:
		case 0x3:
			sc.DSP.RBL = (8 * 1024) << RBL();
			sc.DSP.RBP = RBP();
			break;

		case 0x6:
		case 0x7: {
			UINT8 data = sc.udata.data[0x6 / 2] & 0xff;
			if (sc.MidiOutR == sc.MidiOutW) midi_out_start();	// not busy
			sc.MidiOutStack[sc.MidiOutW++] = data;
			sc.MidiOutW &= 31;
			break;
		}

		case 8:
		case 9:
			sc.latched_MSLC = (sc.udata.data[0x8 / 2] & 0xf800) >> 11;
			break;

		case 0x12:
		case 0x13:
			sc.dma_dmea = (sc.udata.data[0x12 / 2] & 0xfffe) | (sc.dma_dmea & 0xf0000);
			break;

		case 0x14:
		case 0x15:
			sc.dma_dmea = ((sc.udata.data[0x14 / 2] & 0xf000) << 4) | (sc.dma_dmea & 0xfffe);
			sc.dma_drga = (sc.udata.data[0x14 / 2] & 0x0ffe);
			break;

		case 0x16:
		case 0x17:
			sc.dma_dtlg = (sc.udata.data[0x16 / 2] & 0x0ffe);
			sc.dma_ddir = (sc.udata.data[0x16 / 2] & 0x2000) >> 13;
			sc.dma_dgate = (sc.udata.data[0x16 / 2] & 0x4000) >> 14;
			if (sc.udata.data[0x16 / 2] & 0x1000) exec_dma();
			break;

		case 0x18:
		case 0x19:
			timer_start(0);
			break;

		case 0x1a:
		case 0x1b:
			timer_start(1);
			break;

		case 0x1c:
		case 0x1d:
			timer_start(2);
			break;

		case 0x1e:	// SCIEB
		case 0x1f:
			CheckPendingIRQ();
			break;

		case 0x20:	// SCIPD
		case 0x21:
			if (sc.udata.data[0x1e / 2] & sc.udata.data[0x20 / 2] & 0x20) CheckPendingIRQ();
			break;

		case 0x22:	// SCIRE
		case 0x23:
			sc.udata.data[0x20 / 2] &= ~sc.udata.data[0x22 / 2];
			CheckPendingIRQ();

			// clearing an expired timer brings it back
			if (sc.TimCnt[0] == 0xffff) sc.udata.data[0x20 / 2] |= 0x40;
			if (sc.TimCnt[1] == 0xffff) sc.udata.data[0x20 / 2] |= 0x80;
			if (sc.TimCnt[2] == 0xffff) sc.udata.data[0x20 / 2] |= 0x100;
			break;

		case 0x24:
		case 0x25:
		case 0x26:
		case 0x27:
		case 0x28:
		case 0x29:
			sc.IrqTimA = DecodeSCI(SCITMA);
			sc.IrqTimBC = DecodeSCI(SCITMB);
			sc.IrqMidi = DecodeSCI(SCIMID);
			sc.IrqCPU = DecodeSCI(SCIIRQ);
			sc.IrqDMA = DecodeSCI(SCIDMA);
			CheckPendingIRQ();
			break;

		case 0x2a:
		case 0x2b:
			sc.mcieb = sc.udata.data[0x2a / 2];
			MainCheckPendingIRQ(0);
			break;

		case 0x2c:
		case 0x2d:
			if (sc.udata.data[0x2c / 2] & 0x20) MainCheckPendingIRQ(0x20);
			break;

		case 0x2e:
		case 0x2f:
			sc.mcipd &= ~sc.udata.data[0x2e / 2];
			MainCheckPendingIRQ(0);
			break;
	}
}

static void UpdateRegR(INT32 reg)
{
	switch (reg & 0x3f)
	{
		case 4:
		case 5: {
			UINT16 v = sc.MidiStack[sc.MidiR];
			if (((sc.MidiOutW + 1) & 31) == sc.MidiOutR) v |= 0x1000;
			if (sc.MidiOutR == sc.MidiOutW) v |= 0x0800;
			if (sc.MidiInOverflow) v |= 0x0400;
			if (((sc.MidiW + 1) & 31) == sc.MidiR) v |= 0x0200;
			if (sc.MidiR == sc.MidiW) v |= 0x0100;
			sc.udata.data[0x4 / 2] = v;

			// only reading MIBUF takes the byte
			if ((read_mask & 0x00ff) && !side_effects_disabled) {
				sc.MidiInOverflow = 0;
				if (sc.MidiR != sc.MidiW) {
					++sc.MidiR;
					sc.MidiR &= 31;
				}
				if (sc.MidiR == sc.MidiW) {
					sc.udata.data[0x20 / 2] &= ~8;
					CheckPendingIRQ();
				}
			}
			break;
		}

		case 8:
		case 9:
			sc.udata.data[0x8 / 2] = sc.latched_MSLC_data;
			break;

		case 0x2a:
		case 0x2b:
			sc.udata.data[0x2a / 2] = sc.mcieb;
			break;

		case 0x2c:
		case 0x2d:
			sc.udata.data[0x2c / 2] = sc.mcipd;
			break;
	}
}

static void w16(UINT32 addr, UINT16 val)
{
	scsp_dsp *d = &sc.DSP;

	addr &= 0xffff;
	if (addr < 0x400) {
		INT32 slot = addr / 0x20;
		addr &= 0x1f;
		sc.Slots[slot].udata.data[addr >> 1] = val;
		UpdateSlotReg(slot, addr & 0x1f);
	} else if (addr < 0x600) {
		if (addr < 0x430) {
			// SCIPD and MCIPD are read only, but for the cpu interrupt bit
			if (addr == 0x420 || addr == 0x42e)
				sc.udata.data[(addr & 0x3f) >> 1] |= val & 0x20;
			else
				sc.udata.data[(addr & 0x3f) >> 1] = val;
			UpdateReg(addr & 0x3f);
		}
	} else if (addr < 0x700) {
		sc.RINGBUF[(addr - 0x600) / 2] = val;
	} else {
		if (addr < 0x780) d->COEF[(addr - 0x700) / 2] = val;
		else if (addr < 0x7c0) d->MADRS[(addr - 0x780) / 2] = val;
		else if (addr < 0x800) {
			// 0x7c0-0x7ff isn't a mirror of MADRS for writes
		} else if (addr < 0xC00) {
			d->MPRO[(addr - 0x800) / 2] = val;
			dsp_decode((addr - 0x800) / 8);
			if (addr == 0xBF0) dsp_start();
		}
	}
}

static UINT16 r16(UINT32 addr)
{
	scsp_dsp *d = &sc.DSP;
	UINT16 v = 0;

	addr &= 0xffff;
	if (addr < 0x400) {
		INT32 slot = addr / 0x20;
		addr &= 0x1f;
		v = sc.Slots[slot].udata.data[addr >> 1];
	} else if (addr < 0x600) {
		if (addr < 0x430) {
			UpdateRegR(addr & 0x3f);
			v = sc.udata.data[(addr & 0x3f) >> 1];
		}
	} else if (addr < 0x700) {
		v = sc.RINGBUF[(addr - 0x600) / 2];
	} else {
		if (addr < 0x780) v = d->COEF[(addr - 0x700) / 2];
		else if (addr < 0x7c0) v = d->MADRS[(addr - 0x780) / 2];
		else if (addr < 0x800) v = d->MADRS[(addr - 0x7c0) / 2];
		else if (addr < 0xC00) v = d->MPRO[(addr - 0x800) / 2];
		else if (addr < 0xE00) {
			if (addr & 2) v = d->TEMP[(addr >> 2) & 0x7f] & 0xffff;
			else v = d->TEMP[(addr >> 2) & 0x7f] >> 16;
		} else if (addr < 0xE80) {
			if (addr & 2) v = d->MEMS[(addr >> 2) & 0x1f] & 0xffff;
			else v = d->MEMS[(addr >> 2) & 0x1f] >> 16;
		} else if (addr < 0xEC0) {
			if (addr & 2) v = d->MIXS[(addr >> 2) & 0xf] & 0xffff;
			else v = d->MIXS[(addr >> 2) & 0xf] >> 16;
		} else if (addr < 0xEE0) {
			v = d->EFREG[(addr - 0xec0) / 2];
		} else if (addr < 0xEE4) {
			v = d->EXTS[(addr - 0xee0) / 2];
		}
	}
	return v;
}

static void exec_dma()
{
	UINT16 tmp_dma[3] = { 0, 0, 0 };
	INT32 i;

	// the parameters are kept
	if (!sc.dma_ddir) {
		for (i = 0; i < 3; i++) tmp_dma[i] = sc.udata.data[(0x12 + (i * 2)) / 2];
	}

	if (sc.dma_ddir) {
		if (sc.dma_dgate) {
			for (i = 0; i < sc.dma_dtlg; i += 2) {
				ram_write_word(sc.dma_dmea, 0);
				sc.dma_dmea += 2;
			}
		} else {
			for (i = 0; i < sc.dma_dtlg; i += 2) {
				UINT16 tmp = r16(sc.dma_drga);
				ram_write_word(sc.dma_dmea, tmp);
				sc.dma_dmea += 2;
				sc.dma_drga += 2;
			}
		}
	} else {
		if (sc.dma_dgate) {
			for (i = 0; i < sc.dma_dtlg; i += 2) {
				w16(sc.dma_drga, 0);
				sc.dma_drga += 2;
			}
		} else {
			for (i = 0; i < sc.dma_dtlg; i += 2) {
				UINT16 tmp = ram_read_word(sc.dma_dmea);
				w16(sc.dma_drga, tmp);
				sc.dma_dmea += 2;
				sc.dma_drga += 2;
			}
		}
	}

	if (!sc.dma_ddir) {
		for (i = 0; i < 3; i++) sc.udata.data[(0x12 + (i * 2)) / 2] = tmp_dma[i];
	}

	sc.udata.data[0x16 / 2] &= ~0x1000;

	if ((sc.udata.data[0x1e / 2] & 0x10) && sc.IrqDMA && scsp_irq) scsp_irq(sc.IrqDMA, CPU_IRQSTATUS_HOLD);
}

// -----------------------------------------------------------------------------
// rendering

static INT32 UpdateSlot(scsp_slot *slot)
{
	if (SSCTL(slot) == 3) return 0;	// can't be used

	INT32 sample = 0;
	INT32 step = slot->step;
	UINT32 addr1, addr2;
	UINT32 *addr[2] = { &addr1, &addr2 };
	UINT32 *slot_addr[2] = { &slot->cur_addr, &slot->nxt_addr };

	if (PLFOS(slot) != 0) {
		step = step * PLFO_Step(slot);
		step >>= SHIFT;
	}

	if (PCM8B(slot)) {
		addr1 = slot->cur_addr >> SHIFT;
		addr2 = slot->nxt_addr >> SHIFT;
	} else {
		addr1 = (slot->cur_addr >> (SHIFT - 1)) & ~1;
		addr2 = (slot->nxt_addr >> (SHIFT - 1)) & ~1;
	}

	if (MDL(slot) != 0 || MDXSL(slot) != 0 || MDYSL(slot) != 0) {
		INT32 smp = (sc.RINGBUF[(sc.BUFPTR + MDXSL(slot)) & 63] + sc.RINGBUF[(sc.BUFPTR + MDYSL(slot)) & 63]) / 2;

		smp <<= 0xA;
		smp >>= 0x1A - MDL(slot);
		if (!PCM8B(slot)) smp <<= 1;

		addr1 += smp;
		addr2 += smp;
	}

	if (SSCTL(slot) == 0) {
		if (PCM8B(slot)) {
			INT8 p1 = (INT8)ram_read_byte(SA(slot) + addr1);
			INT8 p2 = (INT8)ram_read_byte(SA(slot) + addr2);
			INT32 fpart = slot->cur_addr & ((1 << SHIFT) - 1);
			INT32 s = (INT32)(p1 << 8) * ((1 << SHIFT) - fpart) + (INT32)(p2 << 8) * fpart;
			sample = s >> SHIFT;
		} else {
			INT16 p1 = (INT16)ram_read_word(SA(slot) + addr1);
			INT16 p2 = (INT16)ram_read_word(SA(slot) + addr2);
			INT32 fpart = slot->cur_addr & ((1 << SHIFT) - 1);
			INT32 s = (INT32)p1 * ((1 << SHIFT) - fpart) + (INT32)p2 * fpart;
			sample = s >> SHIFT;
		}
	} else if (SSCTL(slot) == 1) {
		sample = (INT16)(scsp_rand() & 0xffff);	// noise, the algorithm is unknown
	} else {
		sample = 0;
	}

	if (SBCTL(slot) & 0x1) sample ^= 0x7FFF;
	if (SBCTL(slot) & 0x2) sample = (INT16)(sample ^ 0x8000);

	if (slot->Backwards) slot->cur_addr -= step;
	else slot->cur_addr += step;
	slot->nxt_addr = slot->cur_addr + (1 << SHIFT);

	addr1 = slot->cur_addr >> SHIFT;
	addr2 = slot->nxt_addr >> SHIFT;

	if (addr1 >= LSA(slot) && !slot->Backwards) {
		if (LPSLNK(slot) && slot->EG.state == SCSP_ATTACK) slot->EG.state = SCSP_DECAY1;
	}

	for (INT32 addr_select = 0; addr_select < 2; addr_select++)
	{
		INT32 rem_addr;
		switch (LPCTL(slot))
		{
			case 0:	// no loop
				if (*addr[addr_select] >= LSA(slot) && *addr[addr_select] >= LEA(slot)) StopSlot(slot, 0);
				break;

			case 1:	// normal loop
				if (*addr[addr_select] >= LEA(slot)) {
					rem_addr = *slot_addr[addr_select] - (LEA(slot) << SHIFT);
					*slot_addr[addr_select] = (LSA(slot) << SHIFT) + rem_addr;
				}
				break;

			case 2:	// reverse loop
				if ((*addr[addr_select] >= LSA(slot)) && !slot->Backwards) {
					rem_addr = *slot_addr[addr_select] - (LSA(slot) << SHIFT);
					*slot_addr[addr_select] = (LEA(slot) << SHIFT) - rem_addr;
					slot->Backwards = 1;
				} else if ((*addr[addr_select] < LSA(slot) || (*slot_addr[addr_select] & 0x80000000)) && slot->Backwards) {
					rem_addr = (LSA(slot) << SHIFT) - *slot_addr[addr_select];
					*slot_addr[addr_select] = (LEA(slot) << SHIFT) - rem_addr;
				}
				break;

			case 3:	// ping-pong
				if (*addr[addr_select] >= LEA(slot)) {
					rem_addr = *slot_addr[addr_select] - (LEA(slot) << SHIFT);
					*slot_addr[addr_select] = (LEA(slot) << SHIFT) - rem_addr;
					slot->Backwards = 1;
				} else if ((*addr[addr_select] < LSA(slot) || (*slot_addr[addr_select] & 0x80000000)) && slot->Backwards) {
					rem_addr = (LSA(slot) << SHIFT) - *slot_addr[addr_select];
					*slot_addr[addr_select] = (LSA(slot) << SHIFT) + rem_addr;
					slot->Backwards = 0;
				}
				break;
		}
	}

	if (!SDIR(slot)) {
		if (ALFOS(slot) != 0) {
			sample = sample * ALFO_Step(slot);
			sample >>= SHIFT;
		}

		if (slot->EG.state == SCSP_ATTACK)
			sample = (sample * EG_Update(slot)) >> SHIFT;
		else
			sample = (sample * EG_TABLE[EG_Update(slot) >> (SHIFT - 10)]) >> SHIFT;
	}

	if (!STWINH(slot)) {
		UINT16 Enc = SDIR(slot) ? (0x7 << 0xd) : ((TL(slot) << 0x0) | (0x7 << 0xd));
		*RBUFDST = (sample * LPANTABLE[Enc]) >> (SHIFT + 1);
	}

	return sample;
}

static inline INT32 clamp_out(INT32 v, INT32 range)
{
	return (v < -range) ? -range : ((v > range - 1) ? range - 1 : v);
}

static void render_sample(INT32 *out)
{
	INT32 smpl = 0, smpr = 0;

	for (INT32 sl = 0; sl < 32; ++sl)
	{
		RBUFDST = sc.RINGBUF + sc.BUFPTR;

		if (sc.Slots[sl].active) {
			scsp_slot *slot = sc.Slots + sl;

			INT32 sample = UpdateSlot(slot);

			// sound direct bypasses the envelope and the total level, on both mixes
			UINT16 eff_tl = SDIR(slot) ? 0 : TL(slot);
			UINT16 Enc = (eff_tl << 0x0) | (IMXL(slot) << 0xd);
			sc.DSP.MIXS[ISEL(slot)] += (sample * LPANTABLE[Enc]) >> (SHIFT - 2);

			Enc = (eff_tl << 0x0) | (DIPAN(slot) << 0x8) | (DISDL(slot) << 0xd);
			smpl += (sample * LPANTABLE[Enc]) >> SHIFT;
			smpr += (sample * RPANTABLE[Enc]) >> SHIFT;
		}

		++sc.BUFPTR;
		sc.BUFPTR &= 63;
	}

	if (scsp_exts) {
		INT16 lr[2];
		scsp_exts(lr);
		sc.DSP.EXTS[0] = lr[0];
		sc.DSP.EXTS[1] = lr[1];
	}

	dsp_step();

	for (INT32 i = 0; i < 16; ++i) {
		scsp_slot *slot = sc.Slots + i;
		if (EFSDL(slot)) {
			UINT16 Enc = (EFPAN(slot) << 0x8) | (EFSDL(slot) << 0xd);
			smpl += (sc.DSP.EFREG[i] * LPANTABLE[Enc]) >> SHIFT;
			smpr += (sc.DSP.EFREG[i] * RPANTABLE[Enc]) >> SHIFT;
		}
	}

	// EXTS0/1 have their level and pan in slots 16 and 17 (manual table 4.24)
	for (INT32 i = 0; i < 2; ++i) {
		scsp_slot *slot = sc.Slots + 16 + i;
		if (EFSDL(slot)) {
			UINT16 Enc = (EFPAN(slot) << 0x8) | (EFSDL(slot) << 0xd);
			smpl += (sc.DSP.EXTS[i] * LPANTABLE[Enc]) >> SHIFT;
			smpr += (sc.DSP.EXTS[i] * RPANTABLE[Enc]) >> SHIFT;
		}
	}

	if (DAC18B()) {
		out[0] = clamp_out(smpl, 131072) >> 2;
		out[1] = clamp_out(smpr, 131072) >> 2;
	} else {
		out[0] = clamp_out(smpl >> 2, 32768);
		out[1] = clamp_out(smpr >> 2, 32768);
	}

	// the monitored slot's state, every sample
	scsp_slot *slot = sc.Slots + sc.latched_MSLC;
	UINT32 SGC = slot->EG.state & 3;
	UINT32 CA = (slot->cur_addr >> (SHIFT + 12)) & 0xf;
	UINT32 EG = (0x1f - (slot->EG.volume >> (EG_SHIFT + 5))) & 0x1f;
	sc.latched_MSLC_data = (CA << 7) | (SGC << 5) | EG;
}

static void run_events()
{
	for (INT32 n = 0; n < 3; n++) {
		if (sc.timer_on[n] && sc.sample_clock == sc.timer_due[n]) {
			sc.timer_on[n] = 0;
			timer_expired(n);
		}
	}
	sc.sample_clock++;

	if (sc.MidiOutR != sc.MidiOutW) {
		sc.midi_out_left -= 1 << 16;
		while (sc.midi_out_left <= 0 && sc.MidiOutR != sc.MidiOutW) {
			UINT8 data = sc.MidiOutStack[sc.MidiOutR];
			sc.MidiOutR = (sc.MidiOutR + 1) & 31;
			if (scsp_midi_out) scsp_midi_out(data);
			if (sc.MidiOutR != sc.MidiOutW) sc.midi_out_left += (scsp_rate * 10 << 16) / 31250;
		}
	}
}

static void render(INT32 target)
{
	if (target > SCSP_BUFFER_SIZE) target = SCSP_BUFFER_SIZE;

	while (samples_done < target) {
		render_sample(scsp_buffer + samples_done * 2);
		run_events();
		samples_done++;
	}
}

static INT32 sync_target()
{
	if (scsp_cycles == NULL) return samples_done;
	return (INT32)(((INT64)scsp_cycles() * scsp_rate + sc.cycle_phase) / scsp_cpu_clock);
}

// the cpu cycle (in the scsp_cycles() count) when the next timer interrupt comes up, so the
// cpu can stop there: its handler then re-arms the timer within the sample, as on the board
INT32 SCSPNextEvent()
{
	INT32 next = 0x7fffffff;

	for (INT32 n = 0; n < 3; n++) {
		if (!sc.timer_on[n]) continue;
		// the samples to render (this frame's count) until the one that sets the interrupt is done
		INT64 target = (INT64)samples_done + (INT32)(sc.timer_due[n] - sc.sample_clock) + 1;
		INT64 cyc = (target * scsp_cpu_clock - sc.cycle_phase + scsp_rate - 1) / scsp_rate;
		if (cyc < next) next = (INT32)cyc;
	}

	return next;
}

void SCSPSync()
{
	render(sync_target());
}

void SCSPUpdate(INT16 *buffer, INT32 samples)
{
	SCSPSync();

	if (buffer && samples > 0 && samples_done > 0) {
		double vol = scsp_volume * MVOL() / 15.0;

		for (INT32 i = 0; i < samples; i++) {
			// linear interpolation over the frame's samples
			INT64 pos = ((INT64)i * samples_done << 16) / samples;
			INT32 p = (INT32)(pos >> 16);
			INT32 f = (INT32)(pos & 0xffff);
			INT32 q = (p + 1 < samples_done) ? (p + 1) : p;

			for (INT32 c = 0; c < 2; c++) {
				INT32 a = scsp_buffer[p * 2 + c];
				INT32 b = scsp_buffer[q * 2 + c];
				INT32 v = (INT32)((a + (((INT64)(b - a) * f) >> 16)) * vol);
				buffer[i * 2 + c] = BURN_SND_CLIP(v);
			}
		}
	} else if (buffer && samples > 0) {
		memset(buffer, 0, samples * 2 * sizeof(INT16));
	}

	// the sample clock runs on across frames: a register read right after a frame's last sample
	// must not land on the same sample as a write just before it (hotd's streamed voices)
	if (scsp_cycles) {
		INT64 phase = (INT64)scsp_cycles() * scsp_rate + sc.cycle_phase - (INT64)samples_done * scsp_cpu_clock;
		sc.cycle_phase = (phase < 0 || phase >= scsp_cpu_clock) ? 0 : (INT32)phase;
	}

	samples_done = 0;
}

void SCSPMidiIn(UINT8 data)
{
	SCSPSync();

	if (((sc.MidiW + 1) & 31) == sc.MidiR) {
		sc.MidiInOverflow = 1;	// fifo full: the byte is lost
	} else {
		sc.MidiStack[sc.MidiW++] = data;
		sc.MidiW &= 31;
	}

	CheckPendingIRQ();
}

UINT16 SCSPRead(UINT32 offset, UINT16 mem_mask)
{
	SCSPSync();

	read_mask = mem_mask;
	UINT16 data = r16(offset & 0xffe);
	read_mask = 0xffff;
	return data;
}

void SCSPWrite(UINT32 offset, UINT16 data, UINT16 mem_mask)
{
	SCSPSync();

	side_effects_disabled = 1;
	UINT16 tmp = r16(offset & 0xffe);
	side_effects_disabled = 0;

	tmp = (tmp & ~mem_mask) | (data & mem_mask);
	w16(offset & 0xffe, tmp);
}

// -----------------------------------------------------------------------------

static void tables_init()
{
	for (INT32 i = 0; i < 0x400; ++i) {
		float envDB = ((float)(3 * (i - 0x3ff))) / 32.0f;
		float scale = (float)(1 << SHIFT);
		EG_TABLE[i] = (INT32)(powf(10.0f, envDB / 20.0f) * scale);
	}

	for (INT32 i = 0; i < 0x10000; ++i) {
		INT32 iTL  = (i >> 0x0) & 0xff;
		INT32 iPAN = (i >> 0x8) & 0x1f;
		INT32 iSDL = (i >> 0xD) & 0x07;
		float SegaDB = 0.0f;
		float fSDL, PAN, LPAN, RPAN;

		if (iTL & 0x01) SegaDB -= 0.4f;
		if (iTL & 0x02) SegaDB -= 0.8f;
		if (iTL & 0x04) SegaDB -= 1.5f;
		if (iTL & 0x08) SegaDB -= 3.0f;
		if (iTL & 0x10) SegaDB -= 6.0f;
		if (iTL & 0x20) SegaDB -= 12.0f;
		if (iTL & 0x40) SegaDB -= 24.0f;
		if (iTL & 0x80) SegaDB -= 48.0f;

		float TLv = powf(10.0f, SegaDB / 20.0f);

		SegaDB = 0;
		if (iPAN & 0x1) SegaDB -= 3.0f;
		if (iPAN & 0x2) SegaDB -= 6.0f;
		if (iPAN & 0x4) SegaDB -= 12.0f;
		if (iPAN & 0x8) SegaDB -= 24.0f;

		if ((iPAN & 0xf) == 0xf) PAN = 0.0f;
		else PAN = powf(10.0f, SegaDB / 20.0f);

		if (iPAN < 0x10) {
			LPAN = PAN;
			RPAN = 1.0f;
		} else {
			RPAN = PAN;
			LPAN = 1.0f;
		}

		if (iSDL) fSDL = powf(10.0f, SDLT[iSDL] / 20.0f);
		else fSDL = 0.0f;

		LPANTABLE[i] = FIX((4.0f * LPAN * TLv * fSDL));
		RPANTABLE[i] = FIX((4.0f * RPAN * TLv * fSDL));
	}

	ARTABLE[0] = DRTABLE[0] = 0;
	ARTABLE[1] = DRTABLE[1] = 0;
	for (INT32 i = 2; i < 64; ++i) {
		double step, scale;
		double t = ARTimes[i];
		if (t != 0.0) {
			step = (1023 * 1000.0) / (44100.0 * t);
			scale = (double)(1 << EG_SHIFT);
			ARTABLE[i] = (INT32)(step * scale);
		} else {
			ARTABLE[i] = 1024 << EG_SHIFT;
		}

		t = DRTimes[i];
		step = (1023 * 1000.0) / (44100.0 * t);
		scale = (double)(1 << EG_SHIFT);
		DRTABLE[i] = (INT32)(step * scale);
	}

	UINT32 rng = 1;
	for (INT32 i = 0; i < 256; ++i) {
		INT32 a, p;

		a = 255 - i;	// saw
		p = (i < 128) ? i : (i - 256);
		ALFO_SAW[i] = a;
		PLFO_SAW[i] = p;

		if (i < 128) {	// square
			a = 255;
			p = 127;
		} else {
			a = 0;
			p = -128;
		}
		ALFO_SQR[i] = a;
		PLFO_SQR[i] = p;

		if (i < 128) a = 255 - (i * 2);	// triangle
		else a = (i * 2) - 256;
		if (i < 64) p = i * 2;
		else if (i < 128) p = 255 - i * 2;
		else if (i < 192) p = 256 - i * 2;
		else p = i * 2 - 511;
		ALFO_TRI[i] = a;
		PLFO_TRI[i] = p;

		rng = rng * 1103515245 + 12345;	// noise
		a = (rng >> 16) & 0xff;
		p = 128 - a;
		ALFO_NOI[i] = a;
		PLFO_NOI[i] = p;
	}

	for (INT32 s = 0; s < 8; ++s) {
		float limit = PSCALE[s];
		for (INT32 i = -128; i < 128; ++i)
			PSCALES[s][i + 128] = (INT32)(UINT32)((float)(1 << LFO_SHIFT) * powf(2.0f, ((limit * (float)i) / 128.0f) / 1200.0f));
		limit = -ASCALE[s];
		for (INT32 i = 0; i < 256; ++i)
			ASCALES[s][i] = (INT32)(UINT32)((float)(1 << LFO_SHIFT) * powf(10.0f, ((limit * (float)i) / 256.0f) / 20.0f));
	}
}

void SCSPInit(INT32 clock, UINT8 *ram, INT32 ram_size, void (*irq)(INT32, INT32), void (*midi_out)(UINT8), INT32 (*total_cycles)(), INT32 cpu_clock)
{
	scsp_rate = clock / 512;
	scsp_ram = ram;
	scsp_ram_size = ram_size;
	scsp_irq = irq;
	scsp_midi_out = midi_out;
	scsp_cycles = total_cycles;
	scsp_cpu_clock = cpu_clock;
	scsp_volume = 1.0;

	tables_init();

	scsp_buffer = (INT32*)BurnMalloc(SCSP_BUFFER_SIZE * 2 * sizeof(INT32));

	SCSPReset();
}

void SCSPSetRoute(double volume)
{
	scsp_volume = volume;
}

void SCSPExit()
{
	BurnFree(scsp_buffer);
	scsp_irq = NULL;
	scsp_main_irq = NULL;
	scsp_exts = NULL;
	scsp_midi_out = NULL;
	scsp_cycles = NULL;
}

static void lfo_tables_default()
{
	for (INT32 i = 0; i < 32; i++) {
		plfo_table[i] = PLFO_SAW;
		plfo_scale[i] = PSCALES[0];
		alfo_table[i] = ALFO_SAW;
		alfo_scale[i] = ASCALES[0];
	}
}

void SCSPReset()
{
	memset(&sc, 0, sizeof(sc));

	dsp_init();

	for (INT32 i = 0; i < 32; ++i) {
		sc.Slots[i].slot = i;
		sc.Slots[i].active = 0;
		sc.Slots[i].EG.state = SCSP_RELEASE;
	}

	sc.TimCnt[0] = sc.TimCnt[1] = sc.TimCnt[2] = 0xffff;
	sc.rng = 1;

	lfo_tables_default();

	irq_lines = 0;
	read_mask = 0xffff;
	side_effects_disabled = 0;
	samples_done = 0;
}

void SCSPScan(INT32 nAction, INT32 *pnMin)
{
	if (nAction & ACB_DRIVER_DATA) {
		SCAN_VAR(sc);
		SCAN_VAR(irq_lines);

		if (nAction & ACB_WRITE) {
			for (INT32 i = 0; i < 32; i++) Compute_LFO(&sc.Slots[i]);
			dsp_decode_all();
		}
	}
}
