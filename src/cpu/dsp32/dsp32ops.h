// license:BSD-3-Clause
// copyright-holders:Aaron Giles
/***************************************************************************

    dsp32ops.h
    Core implementation for the portable DSP32 emulator.

****************************************************************************/

// Compile-time options

// these defined latencies are a pain to implement, but are necessary
#define EMULATE_MEMORY_LATENCY      (1)
#define EMULATE_MULTIPLIER_LATENCY  (1)
#define EMULATE_AFLAGS_LATENCY      (1)

// these optimizations should have some effect, but they don't really, so
// leave them off
#define IGNORE_DAU_UV_FLAGS         (0)
#define ASSUME_WRITEABLE            (0)
#define ASSUME_UNCONDITIONAL_CAU    (0)

// Macros

#define SET_V_16(a,b,r)         dsp.vflags = (((a) ^ (b) ^ (r) ^ ((r) >> 1)) << 8)
#define SET_NZC_16(r)           dsp.nzcflags = ((r) << 8)
#define SET_NZCV_16(a,b,r)      SET_NZC_16(r); SET_V_16(a,b,r)
#define SET_NZ00_16(r)          dsp.nzcflags = (((r) << 8) & 0xffffff); dsp.vflags = 0

#define SET_V_24(a,b,r)         dsp.vflags = ((a) ^ (b) ^ (r) ^ ((r) >> 1))
#define SET_NZC_24(r)           dsp.nzcflags = (r)
#define SET_NZCV_24(a,b,r)      SET_NZC_24(r); SET_V_24(a,b,r)
#define SET_NZ00_24(r)          dsp.nzcflags = ((r) & 0xffffff); dsp.vflags = 0

#define TRUNCATE24(a)           ((a) & 0xffffff)
#define SEXT24(a)               ((INT32)((UINT32)(a) << 8) >> 8)
#define EXTEND16_TO_24(a)       TRUNCATE24((INT32)(INT16)(a))
#define REG16(a)                ((UINT16)dsp.r[a])
#define REG24(a)                (dsp.r[a])

#define WRITEABLE_REGS          (0x6f3efffe)
#if ASSUME_WRITEABLE
#define IS_WRITEABLE(r)         (1)
#else
#define IS_WRITEABLE(r)         (WRITEABLE_REGS & (1 << (r)))
#endif

#if ASSUME_UNCONDITIONAL_CAU
#define CONDITION_IS_TRUE()     (1)
#else
#define CONDITION_IS_TRUE()     (!(op & 0x400) || (condition((op >> 12) & 15)))
#endif

#if EMULATE_MEMORY_LATENCY
#define WWORD_DEFERRED(a,v)     do { int bufidx = dsp.mbuf_index & 3; dsp.mbufaddr[bufidx] = -(a); dsp.mbufdata[bufidx] = (v); } while (0)
#define WLONG_DEFERRED(a,v)     do { int bufidx = dsp.mbuf_index & 3; dsp.mbufaddr[bufidx] = (a); dsp.mbufdata[bufidx] = (v); } while (0)
#define PROCESS_DEFERRED_MEMORY()                                   \
	if (dsp.mbufaddr[++dsp.mbuf_index & 3] != 1)                    \
	{                                                                   \
		int bufidx = dsp.mbuf_index & 3;                              \
		if (dsp.mbufaddr[bufidx] >= 0)                                \
			WLONG(dsp.mbufaddr[bufidx], dsp.mbufdata[bufidx]);  \
		else                                                            \
			WWORD(-dsp.mbufaddr[bufidx], dsp.mbufdata[bufidx]); \
		dsp.mbufaddr[bufidx] = 1;                                     \
	}
#else
#define WWORD_DEFERRED(a,v) WWORD(a,v)
#define WLONG_DEFERRED(a,v) WLONG(a,v)
#define PROCESS_DEFERRED_MEMORY()
#endif

#if EMULATE_MULTIPLIER_LATENCY
#define DEFERRED_MULTIPLIER(x)  dau_get_amult(x)
#else
#define DEFERRED_MULTIPLIER(x)  dsp.a[x]
#endif

#if EMULATE_AFLAGS_LATENCY
#define DEFERRED_NZFLAGS()  dau_get_anzflags()
#define DEFERRED_VUFLAGS()  dau_get_avuflags()
#else
#define DEFERRED_NZFLAGS()  dsp.NZflags
#define DEFERRED_VUFLAGS()  dsp.VUflags
#endif

// Typedefs

union int_double
{
	double d;
	UINT32 i[2];
};

#ifdef LSB_FIRST
#define BYTE_XOR_BE(x)  ((x) ^ 1)
#else
#define BYTE_XOR_BE(x)  (x)
#endif

// Implementation

static void illegal(UINT32 op)
{
}

static void unimplemented(UINT32 op)
{
	bprintf(0, _T("Unimplemented op @ %06X: %08X (dis=%02X, tbl=%03X)\n"), PC - 4, op, op >> 25, op >> 21);
}

static inline void run_op(UINT32 op); // at the end, needs the table

static void execute_one()
{
	UINT32 op;

	if (delay_depth >= 16) return; // endless jumps in delay slots
	delay_depth++;

	PROCESS_DEFERRED_MEMORY();
	dsp.ppc = PC;
	op = ROPCODE(PC);
	dsp.icount -= 4;  // 4 clocks per cycle
	PC += 4;
	if (op)
		run_op(op);

	delay_depth--;
}

// Cau helpers

static UINT32 cau_read_pi_special(UINT8 i)
{
	switch (i)
	{
		case 4:     return dsp.ibuf;
		case 5:     return dsp.obuf;
		case 6:     update_pcr(dsp.pcr & ~PCR_PDFs); update_pins(); return dsp.pdr;
		case 14:    return dsp.piop;
		case 20:    return dsp.pdr2;
		case 22:    update_pcr(dsp.pcr & ~PCR_PIFs); update_pins(); return dsp.pir;
		case 30:    return dsp.pcw;
		default:    bprintf(0, _T("Unimplemented CAU PI read = %X\n"), i);
	}
	return 0;
}

static void cau_write_pi_special(UINT8 i, UINT32 val)
{
	switch (i)
	{
		case 4:     dsp.ibuf = val;   break;
		case 5:     dsp.obuf = val;   break;
		case 6:     dsp.pdr = val; update_pcr(dsp.pcr | PCR_PDFs); update_pins(); break;
		case 14:    dsp.piop = val;   break;
		case 20:    dsp.pdr2 = val;   break;
		case 22:    dsp.pir = val; update_pcr(dsp.pcr | PCR_PIFs); update_pins(); break;
		case 30:    dsp.pcw = val;    break;
		default:    bprintf(0, _T("Unimplemented CAU PI write = %X\n"), i);
	}
}

static inline UINT8 cau_read_pi_1byte(int pi)
{
	int p = (pi >> 5) & 0x1f;
	int i = (pi >> 0) & 0x1f;
	if (p)
	{
		UINT32 result = RBYTE(dsp.r[p]);
		dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i]);
		return result;
	}
	else
		return cau_read_pi_special(i);
}

static inline UINT16 cau_read_pi_2byte(int pi)
{
	int p = (pi >> 5) & 0x1f;
	int i = (pi >> 0) & 0x1f;
	if (p)
	{
		UINT32 result = RWORD(dsp.r[p]);
		if (i < 22 || i > 23)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i] * 2);
		return result;
	}
	else
		return cau_read_pi_special(i);
}

static inline UINT32 cau_read_pi_4byte(int pi)
{
	int p = (pi >> 5) & 0x1f;
	int i = (pi >> 0) & 0x1f;
	if (p)
	{
		UINT32 result = RLONG(dsp.r[p]);
		if (i < 22 || i > 23)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i] * 4);
		return result;
	}
	else
		return cau_read_pi_special(i);
}

static inline void cau_write_pi_1byte(int pi, UINT8 val)
{
	int p = (pi >> 5) & 0x1f;
	int i = (pi >> 0) & 0x1f;
	if (p)
	{
		WBYTE(dsp.r[p], val);
		dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i]);
	}
	else
		cau_write_pi_special(i, val);
}

static inline void cau_write_pi_2byte(int pi, UINT16 val)
{
	int p = (pi >> 5) & 0x1f;
	int i = (pi >> 0) & 0x1f;
	if (p)
	{
		WWORD(dsp.r[p], val);
		if (i < 22 || i > 23)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i] * 2);
	}
	else
		cau_write_pi_special(i, val);
}

static inline void cau_write_pi_4byte(int pi, UINT32 val)
{
	int p = (pi >> 5) & 0x1f;
	int i = (pi >> 0) & 0x1f;
	if (p)
	{
		WLONG(dsp.r[p], SEXT24(val));
		if (i < 22 || i > 23)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i] * 4);
	}
	else
		cau_write_pi_special(i, val);
}

// Dau helpers

static inline double dau_get_amult(int aidx)
{
	int bufidx = (dsp.abuf_index - 1) & 3;
	double val = dsp.a[aidx];
	while (dsp.icount >= dsp.abufcycle[bufidx] - 2 * 4)
	{
		if (dsp.abufreg[bufidx] == aidx)
			val = dsp.abuf[bufidx];
		bufidx = (bufidx - 1) & 3;
	}
	return val;
}

static inline double dau_get_anzflags()
{
	int bufidx = (dsp.abuf_index - 1) & 3;
	double nzflags = dsp.NZflags;
	while (dsp.icount >= dsp.abufcycle[bufidx] - 3 * 4)
	{
		nzflags = dsp.abufNZflags[bufidx];
		bufidx = (bufidx - 1) & 3;
	}
	return nzflags;
}

static inline UINT8 dau_get_avuflags()
{
#if (!IGNORE_DAU_UV_FLAGS)
	int bufidx = (dsp.abuf_index - 1) & 3;
	UINT8 vuflags = dsp.VUflags;
	while (dsp.icount >= dsp.abufcycle[bufidx] - 3 * 4)
	{
		vuflags = dsp.abufVUflags[bufidx];
		bufidx = (bufidx - 1) & 3;
	}
	return vuflags;
#else
	return 0;
#endif
}

static inline void remember_last_dau(int aidx)
{
#if (EMULATE_MULTIPLIER_LATENCY || EMULATE_AFLAGS_LATENCY)
	int bufidx = dsp.abuf_index++ & 3;
	dsp.abuf[bufidx] = dsp.a[aidx];
	dsp.abufreg[bufidx] = aidx;
	dsp.abufNZflags[bufidx] = dsp.NZflags;
#if (!IGNORE_DAU_UV_FLAGS)
	dsp.abufVUflags[bufidx] = dsp.VUflags;
#endif
	dsp.abufcycle[bufidx] = dsp.icount;
#endif
}

static inline void dau_set_val_noflags(int aidx, double res)
{
	remember_last_dau(aidx);
	dsp.a[aidx] = res;
}

static inline void dau_set_val_flags(int aidx, double res)
{
	remember_last_dau(aidx);
#if (!IGNORE_DAU_UV_FLAGS)
{
	double absres = (res < 0) ? -res : res;
	dsp.VUflags = 0;
	if (absres < 5.87747e-39)
	{
		if (absres != 0)
			dsp.VUflags = UFLAGBIT;
		res = 0.0;
	}
	else if (absres > 3.40282e38)
	{
		dsp.VUflags = VFLAGBIT;
		res = (res < 0) ? -3.40282e38 : 3.40282e38;
	}
}
#endif
	dsp.NZflags = res;
	dsp.a[aidx] = res;
}

static inline double dsp_to_double(UINT32 val)
{
	int_double id;

	if (val == 0)
		return 0;
	else if ((INT32)val > 0)
	{
		UINT32 exponent = ((val & 0xff) - 128 + 1023) << 20;
		id.i[BYTE_XOR_BE(0)] = exponent + (val >> 11);
		id.i[BYTE_XOR_BE(1)] = (val << 21) & 0xe0000000;
	}
	else
	{
		UINT32 exponent = ((val & 0xff) - 128 + 1023) << 20;
		val = -(val & 0xffffff00);
		id.i[BYTE_XOR_BE(0)] = 0x80000000 + exponent + ((val >> 11) & 0x001fffff);
		id.i[BYTE_XOR_BE(1)] = (val << 21) & 0xe0000000;
	}
	return id.d;
}

static inline UINT32 double_to_dsp(double val)
{
	int mantissa, exponent;
	int_double id;
	id.d = val;
	mantissa = ((id.i[BYTE_XOR_BE(0)] & 0x000fffff) << 11) | ((id.i[BYTE_XOR_BE(1)] & 0xe0000000) >> 21);
	exponent = ((id.i[BYTE_XOR_BE(0)] & 0x7ff00000) >> 20) - 1023 + 128;
	if (exponent < 0)
		return 0x00000000;
	else if (exponent > 255)
	{
		return ((INT32)id.i[BYTE_XOR_BE(0)] >= 0) ? 0x7fffffff : 0x800000ff;
	}
	else if ((INT32)id.i[BYTE_XOR_BE(0)] >= 0)
		return exponent | mantissa;
	else
	{
		mantissa = -mantissa;
		if (mantissa == 0) { mantissa = 0x80000000; exponent--; }
		return 0x80000000 | exponent | (mantissa & 0xffffff00);
	}
}

static double dau_read_pi_special(int i)
{
	bprintf(0, _T("Unimplemented dau_read_pi_special(%d)\n"), i);
	return 0;
}

static void dau_write_pi_special(int i, double val)
{
	bprintf(0, _T("Unimplemented dau_write_pi_special(%d)\n"), i);
}

static inline double dau_read_pi_double_1st(int pi, int multiplier)
{
	int p = (pi >> 3) & 15;
	int i = (pi >> 0) & 7;

	dsp.lastp = p;
	if (p)
	{
		UINT32 result = RLONG(dsp.r[p]);
		if (i < 6)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16] * 4);
		return dsp_to_double(result);
	}
	else if (i < 4)
		return multiplier ? DEFERRED_MULTIPLIER(i) : dsp.a[i];
	else
		return dau_read_pi_special(i);
}

static inline double dau_read_pi_double_2nd(int pi, int multiplier, double xval)
{
	int p = (pi >> 3) & 15;
	int i = (pi >> 0) & 7;

	if (p == 15) p = dsp.lastp;       // P=15 means Z inherits from Y, Y inherits from X
	dsp.lastp = p;
	if (p)
	{
		UINT32 result;
		result = RLONG(dsp.r[p]);
		if (i < 6)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16] * 4);
		return dsp_to_double(result);
	}
	else if (i < 4)
		return multiplier ? DEFERRED_MULTIPLIER(i) : dsp.a[i];
	else
		return dau_read_pi_special(i);
}

static inline UINT32 dau_read_pi_4bytes(int pi)
{
	int p = (pi >> 3) & 15;
	int i = (pi >> 0) & 7;

	dsp.lastp = p;
	if (p)
	{
		UINT32 result = RLONG(dsp.r[p]);
		if (i < 6)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16] * 4);
		return result;
	}
	else if (i < 4)
		return double_to_dsp(dsp.a[i]);
	else
		return dau_read_pi_special(i);
}

static inline UINT16 dau_read_pi_2bytes(int pi)
{
	int p = (pi >> 3) & 15;
	int i = (pi >> 0) & 7;

	dsp.lastp = p;
	if (p)
	{
		UINT32 result = RWORD(dsp.r[p]);
		if (i < 6)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16] * 2);
		return result;
	}
	else if (i < 4)
		return double_to_dsp(dsp.a[i]);
	else
		return dau_read_pi_special(i);
}

static inline void dau_write_pi_double(int pi, double val)
{
	int p = (pi >> 3) & 15;
	int i = (pi >> 0) & 7;

	if (p == 15) p = dsp.lastp;       // P=15 means Z inherits from Y, Y inherits from X
	if (p)
	{
		WLONG_DEFERRED(dsp.r[p], double_to_dsp(val));
		if (i < 6)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16] * 4);
	}
	else if (i < 4)
		dau_set_val_noflags(i, val);
	else
		dau_write_pi_special(i, val);
}

static inline void dau_write_pi_4bytes(int pi, UINT32 val)
{
	int p = (pi >> 3) & 15;
	int i = (pi >> 0) & 7;

	if (p == 15) p = dsp.lastp;       // P=15 means Z inherits from Y, Y inherits from X
	if (p)
	{
		dsp.lastp = p;
		WLONG_DEFERRED(dsp.r[p], val);
		if (i < 6)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16] * 4);
	}
	else if (i < 4)
		dau_set_val_noflags(i, dsp_to_double(val));
	else
		dau_write_pi_special(i, val);
}

static inline void dau_write_pi_2bytes(int pi, UINT16 val)
{
	int p = (pi >> 3) & 15;
	int i = (pi >> 0) & 7;

	if (p == 15) p = dsp.lastp;       // P=15 means Z inherits from Y, Y inherits from X
	if (p)
	{
		dsp.lastp = p;
		WWORD_DEFERRED(dsp.r[p], val);
		if (i < 6)
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16]);
		else
			dsp.r[p] = TRUNCATE24(dsp.r[p] + dsp.r[i+16] * 2);
	}
	else if (i < 4)
		dau_set_val_noflags(i, dsp_to_double((UINT32)val << 16));
	else
		dau_write_pi_special(i, val);
}

// Common condition routine

#if (!ASSUME_UNCONDITIONAL_CAU)
static int condition(int cond)
{
	switch (cond)
	{
		case 0:
			return 0;
		case 1:
			return 1;
		case 2:
			return !nFLAG;
		case 3:
			return nFLAG;
		case 4:
			return !zFLAG;
		case 5:
			return zFLAG;
		case 6:
			return !vFLAG;
		case 7:
			return vFLAG;
		case 8:
			return !cFLAG;
		case 9:
			return cFLAG;
		case 10:
			return !(nFLAG ^ cFLAG);
		case 11:
			return (nFLAG ^ cFLAG);
		case 12:
			return !(zFLAG | (nFLAG ^ vFLAG));
		case 13:
			return (zFLAG | (nFLAG ^ vFLAG));
		case 14:
			return !(cFLAG | zFLAG);
		case 15:
			return (cFLAG | zFLAG);

		case 16:
			return !(DEFERRED_VUFLAGS() & UFLAGBIT);
		case 17:
			return (DEFERRED_VUFLAGS() & UFLAGBIT);
		case 18:
			return !(DEFERRED_NZFLAGS() < 0);
		case 19:
			return (DEFERRED_NZFLAGS() < 0);
		case 20:
			return !(DEFERRED_NZFLAGS() == 0);
		case 21:
			return (DEFERRED_NZFLAGS() == 0);
		case 22:
			return !(DEFERRED_VUFLAGS() & VFLAGBIT);
		case 23:
			return (DEFERRED_VUFLAGS() & VFLAGBIT);
		case 24:
			return !(DEFERRED_NZFLAGS() <= 0);
		case 25:
			return (DEFERRED_NZFLAGS() <= 0);

		case 32:    // !ibf
		case 33:    // ibf
		case 34:    // !obe
		case 35:    // obe
		case 36:    // !pdf
		case 37:    // pdf
		case 38:    // !pif
		case 39:    // pif
		case 40:    // !sy
		case 41:    // sy
		case 42:    // !fb
		case 43:    // fb
		case 44:    // !ireq1
		case 45:    // ireq1
		case 46:    // !ireq2
		case 47:    // ireq2
		default:
			bprintf(0, _T("Unimplemented condition: %X\n"), cond);
			return 0;
	}
}
#endif

// Cau branch instruction implementation

static void nop(UINT32 op)
{
	if (op == 0)
		return;
	execute_one();
	PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
}

static void goto_t(UINT32 op)
{
	execute_one();
	PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
}

static void goto_pl(UINT32 op)
{
	if (!nFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_mi(UINT32 op)
{
	if (nFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_ne(UINT32 op)
{
	if (!zFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_eq(UINT32 op)
{
	if (zFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_vc(UINT32 op)
{
	if (!vFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_vs(UINT32 op)
{
	if (vFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_cc(UINT32 op)
{
	if (!cFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_cs(UINT32 op)
{
	if (cFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_ge(UINT32 op)
{
	if (!(nFLAG ^ vFLAG))
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_lt(UINT32 op)
{
	if (nFLAG ^ vFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_gt(UINT32 op)
{
	if (!(zFLAG | (nFLAG ^ vFLAG)))
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_le(UINT32 op)
{
	if (zFLAG | (nFLAG ^ vFLAG))
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_hi(UINT32 op)
{
	if (!cFLAG && !zFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_ls(UINT32 op)
{
	if (cFLAG || zFLAG)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_auc(UINT32 op)
{
	if (!(DEFERRED_VUFLAGS() & UFLAGBIT))
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_aus(UINT32 op)
{
	if (DEFERRED_VUFLAGS() & UFLAGBIT)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_age(UINT32 op)
{
	if (DEFERRED_NZFLAGS() >= 0)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_alt(UINT32 op)
{
	if (DEFERRED_NZFLAGS() < 0)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_ane(UINT32 op)
{
	if (DEFERRED_NZFLAGS() != 0)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_aeq(UINT32 op)
{
	if (DEFERRED_NZFLAGS() == 0)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_avc(UINT32 op)
{
	if (!(DEFERRED_VUFLAGS() & VFLAGBIT))
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_avs(UINT32 op)
{
	if (DEFERRED_VUFLAGS() & VFLAGBIT)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_agt(UINT32 op)
{
	if (DEFERRED_NZFLAGS() > 0)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_ale(UINT32 op)
{
	if (DEFERRED_NZFLAGS() <= 0)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_ibe(UINT32 op)
{
	unimplemented(op);
}

static void goto_ibf(UINT32 op)
{
	unimplemented(op);
}

static void goto_obf(UINT32 op)
{
	unimplemented(op);
}

static void goto_obe(UINT32 op)
{
	unimplemented(op);
}

static void goto_pde(UINT32 op)
{
	if (!(dsp.pcr & PCR_PDFs))
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_pdf(UINT32 op)
{
	if (dsp.pcr & PCR_PDFs)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_pie(UINT32 op)
{
	if (!(dsp.pcr & PCR_PIFs))
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_pif(UINT32 op)
{
	if (dsp.pcr & PCR_PIFs)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void goto_syc(UINT32 op)
{
	unimplemented(op);
}

static void goto_sys(UINT32 op)
{
	unimplemented(op);
}

static void goto_fbc(UINT32 op)
{
	unimplemented(op);
}

static void goto_fbs(UINT32 op)
{
	unimplemented(op);
}

static void goto_irq1lo(UINT32 op)
{
	unimplemented(op);
}

static void goto_irq1hi(UINT32 op)
{
	unimplemented(op);
}

static void goto_irq2lo(UINT32 op)
{
	unimplemented(op);
}

static void goto_irq2hi(UINT32 op)
{
	unimplemented(op);
}

static void dec_goto(UINT32 op)
{
	int hr = (op >> 21) & 0x1f;
	int old = (INT16)dsp.r[hr];
	dsp.r[hr] = EXTEND16_TO_24(dsp.r[hr] - 1);
	if (old >= 0)
	{
		execute_one();
		PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
	}
}

static void call(UINT32 op)
{
	int mr = (op >> 21) & 0x1f;
	if (IS_WRITEABLE(mr))
		dsp.r[mr] = PC + 4;
	execute_one();
	PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (INT16)op);
}

static void goto24(UINT32 op)
{
	execute_one();
	PC = TRUNCATE24(REG24((op >> 16) & 0x1f) + (op & 0xffff) + ((op >> 5) & 0xff0000));
}

static void call24(UINT32 op)
{
	int mr = (op >> 16) & 0x1f;
	if (IS_WRITEABLE(mr))
		dsp.r[mr] = PC + 4;
	execute_one();
	PC = (op & 0xffff) + ((op >> 5) & 0xff0000);
}

static void do_i(UINT32 op)
{
	unimplemented(op);
}

static void do_r(UINT32 op)
{
	unimplemented(op);
}

// Cau 16-bit arithmetic implementation

static void add_si(UINT32 op)
{
	int dr = (op >> 21) & 0x1f;
	int hrval = REG16((op >> 16) & 0x1f);
	int res = hrval + (UINT16)op;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	SET_NZCV_16(hrval, op, res);
}

static void add_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG16((op >> 0) & 0x1f) : REG16(dr);
		int res = s2rval + s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		SET_NZCV_16(s1rval, s2rval, res);
	}
}

static void mul2_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int res = s1rval * 2;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		SET_NZCV_16(s1rval, 0, res);
	}
}

static void subr_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG16((op >> 0) & 0x1f) : REG16(dr);
		int res = s1rval - s2rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		SET_NZCV_16(s1rval, s2rval, res);
	}
}

static void addr_ss(UINT32 op)
{
	unimplemented(op);
}

static void sub_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG16((op >> 0) & 0x1f) : REG16(dr);
		int res = s2rval - s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		SET_NZCV_16(s1rval, s2rval, res);
	}
}

static void neg_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int res = -s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		SET_NZCV_16(s1rval, 0, res);
	}
}

static void andc_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG16((op >> 0) & 0x1f) : REG16(dr);
		int res = s2rval & ~s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		SET_NZ00_16(res);
	}
}

static void cmp_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int drval = REG16((op >> 16) & 0x1f);
		int s1rval = REG16((op >> 5) & 0x1f);
		int res = drval - s1rval;
		SET_NZCV_16(drval, s1rval, res);
	}
}

static void xor_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG16((op >> 0) & 0x1f) : REG16(dr);
		int res = s2rval ^ s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		SET_NZ00_16(res);
	}
}

static void rcr_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int res = ((dsp.nzcflags >> 9) & 0x8000) | (s1rval >> 1);
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		dsp.nzcflags = ((res & 0xffff) << 8) | ((s1rval & 1) << 24);
		dsp.vflags = 0;
	}
}

static void or_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG16((op >> 0) & 0x1f) : REG16(dr);
		int res = s2rval | s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		SET_NZ00_16(res);
	}
}

static void rcl_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int res = ((dsp.nzcflags >> 24) & 0x0001) | (s1rval << 1);
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		dsp.nzcflags = ((res & 0xffff) << 8) | ((s1rval & 0x8000) << 9);
		dsp.vflags = 0;
	}
}

static void shr_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int res = s1rval >> 1;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		dsp.nzcflags = ((res & 0xffff) << 8) | ((s1rval & 1) << 24);
		dsp.vflags = 0;
	}
}

static void div2_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int res = (s1rval & 0x8000) | (s1rval >> 1);
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		dsp.nzcflags = ((res & 0xffff) << 8) | ((s1rval & 1) << 24);
		dsp.vflags = 0;
	}
}

static void and_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG16((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG16((op >> 0) & 0x1f) : REG16(dr);
		int res = s2rval & s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		SET_NZ00_16(res);
	}
}

static void test_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int drval = REG16((op >> 16) & 0x1f);
		int s1rval = REG16((op >> 5) & 0x1f);
		int res = drval & s1rval;
		SET_NZ00_16(res);
	}
}

static void add_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG16(dr);
	int res = drval + (UINT16)op;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	SET_NZCV_16(drval, op, res);
}

static void subr_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG16(dr);
	int res = (UINT16)op - drval;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	SET_NZCV_16(drval, op, res);
}

static void addr_di(UINT32 op)
{
	unimplemented(op);
}

static void sub_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG16(dr);
	int res = drval - (UINT16)op;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	SET_NZCV_16(drval, op, res);
}

static void andc_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG16(dr);
	int res = drval & ~(UINT16)op;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	SET_NZ00_16(res);
}

static void cmp_di(UINT32 op)
{
	int drval = REG16((op >> 16) & 0x1f);
	int res = drval - (UINT16)op;
	SET_NZCV_16(drval, op, res);
}

static void xor_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG16(dr);
	int res = drval ^ (UINT16)op;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	SET_NZ00_16(res);
}

static void or_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG16(dr);
	int res = drval | (UINT16)op;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	SET_NZ00_16(res);
}

static void and_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG16(dr);
	int res = drval & (UINT16)op;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	SET_NZ00_16(res);
}

static void test_di(UINT32 op)
{
	int drval = REG16((op >> 16) & 0x1f);
	int res = drval & (UINT16)op;
	SET_NZ00_16(res);
}

// Cau 24-bit arithmetic implementation

static void adde_si(UINT32 op)
{
	int dr = (op >> 21) & 0x1f;
	int hrval = REG24((op >> 16) & 0x1f);
	int res = hrval + EXTEND16_TO_24(op);
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = TRUNCATE24(res);
	SET_NZCV_24(hrval, op << 8, res);
}

static void adde_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG24((op >> 0) & 0x1f) : REG24(dr);
		int res = s2rval + s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = TRUNCATE24(res);
		SET_NZCV_24(s1rval, s2rval, res);
	}
}

static void mul2e_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int res = s1rval * 2;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = TRUNCATE24(res);
		SET_NZCV_24(s1rval, 0, res);
	}
}

static void subre_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG24((op >> 0) & 0x1f) : REG24(dr);
		int res = s1rval - s2rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = TRUNCATE24(res);
		SET_NZCV_24(s1rval, s2rval, res);
	}
}

static void addre_ss(UINT32 op)
{
	unimplemented(op);
}

static void sube_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG24((op >> 0) & 0x1f) : REG24(dr);
		int res = s2rval - s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = TRUNCATE24(res);
		SET_NZCV_24(s1rval, s2rval, res);
	}
}

static void nege_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int res = -s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = TRUNCATE24(res);
		SET_NZCV_24(s1rval, 0, res);
	}
}

static void andce_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG24((op >> 0) & 0x1f) : REG24(dr);
		int res = s2rval & ~s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = res;
		SET_NZ00_24(res);
	}
}

static void cmpe_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int drval = REG24((op >> 16) & 0x1f);
		int s1rval = REG24((op >> 5) & 0x1f);
		int res = drval - s1rval;
		SET_NZCV_24(drval, s1rval, res);
	}
}

static void xore_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG24((op >> 0) & 0x1f) : REG24(dr);
		int res = s2rval ^ s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = res;
		SET_NZ00_24(res);
	}
}

static void rcre_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int res = ((dsp.nzcflags >> 1) & 0x800000) | (s1rval >> 1);
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = TRUNCATE24(res);
		dsp.nzcflags = res | ((s1rval & 1) << 24);
		dsp.vflags = 0;
	}
}

static void ore_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG24((op >> 0) & 0x1f) : REG24(dr);
		int res = s2rval | s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = res;
		SET_NZ00_24(res);
	}
}

static void rcle_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int res = ((dsp.nzcflags >> 24) & 0x000001) | (s1rval << 1);
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = TRUNCATE24(res);
		dsp.nzcflags = res | ((s1rval & 0x800000) << 1);
		dsp.vflags = 0;
	}
}

static void shre_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int res = s1rval >> 1;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = res;
		dsp.nzcflags = res | ((s1rval & 1) << 24);
		dsp.vflags = 0;
	}
}

static void div2e_s(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int res = (s1rval & 0x800000) | (s1rval >> 1);
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = TRUNCATE24(res);
		dsp.nzcflags = res | ((s1rval & 1) << 24);
		dsp.vflags = 0;
	}
}

static void ande_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int dr = (op >> 16) & 0x1f;
		int s1rval = REG24((op >> 5) & 0x1f);
		int s2rval = (op & 0x800) ? REG24((op >> 0) & 0x1f) : REG24(dr);
		int res = s2rval & s1rval;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = res;
		SET_NZ00_24(res);
	}
}

static void teste_ss(UINT32 op)
{
	if (CONDITION_IS_TRUE())
	{
		int drval = REG24((op >> 16) & 0x1f);
		int s1rval = REG24((op >> 5) & 0x1f);
		int res = drval & s1rval;
		SET_NZ00_24(res);
	}
}

static void adde_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG24(dr);
	int res = drval + EXTEND16_TO_24(op);
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = TRUNCATE24(res);
	SET_NZCV_24(drval, op << 8, res);
}

static void subre_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG24(dr);
	int res = EXTEND16_TO_24(op) - drval;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = TRUNCATE24(res);
	SET_NZCV_24(drval, op << 8, res);
}

static void addre_di(UINT32 op)
{
	unimplemented(op);
}

static void sube_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG24(dr);
	int res = drval - EXTEND16_TO_24(op);
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = TRUNCATE24(res);
	SET_NZCV_24(drval, op << 8, res);
}

static void andce_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG24(dr);
	int res = drval & ~EXTEND16_TO_24(op);
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = res;
	SET_NZ00_24(res);
}

static void cmpe_di(UINT32 op)
{
	int drval = REG24((op >> 16) & 0x1f);
	int res = drval - EXTEND16_TO_24(op);
	SET_NZCV_24(drval, op << 8, res);
}

static void xore_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG24(dr);
	int res = drval ^ EXTEND16_TO_24(op);
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = res;
	SET_NZ00_24(res);
}

static void ore_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG24(dr);
	int res = drval | EXTEND16_TO_24(op);
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = res;
	SET_NZ00_24(res);
}

static void ande_di(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	int drval = REG24(dr);
	int res = drval & EXTEND16_TO_24(op);
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = res;
	SET_NZ00_24(res);
}

static void teste_di(UINT32 op)
{
	int drval = REG24((op >> 16) & 0x1f);
	int res = drval & EXTEND16_TO_24(op);
	SET_NZ00_24(res);
}

// Cau load/store implementation

static void load_hi(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	UINT32 res = RBYTE(EXTEND16_TO_24(op));
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	dsp.nzcflags = res << 8;
	dsp.vflags = 0;
}

static void load_li(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	UINT32 res = RBYTE(EXTEND16_TO_24(op));
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = res;
	dsp.nzcflags = res << 8;
	dsp.vflags = 0;
}

static void load_i(UINT32 op)
{
	UINT32 res = RWORD(EXTEND16_TO_24(op));
	int dr = (op >> 16) & 0x1f;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = EXTEND16_TO_24(res);
	dsp.nzcflags = res << 8;
	dsp.vflags = 0;
}

static void load_ei(UINT32 op)
{
	UINT32 res = TRUNCATE24(RLONG(EXTEND16_TO_24(op)));
	int dr = (op >> 16) & 0x1f;
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = res;
	dsp.nzcflags = res;
	dsp.vflags = 0;
}

static void store_hi(UINT32 op)
{
	WBYTE(EXTEND16_TO_24(op), dsp.r[(op >> 16) & 0x1f] >> 8);
}

static void store_li(UINT32 op)
{
	WBYTE(EXTEND16_TO_24(op), dsp.r[(op >> 16) & 0x1f]);
}

static void store_i(UINT32 op)
{
	WWORD(EXTEND16_TO_24(op), REG16((op >> 16) & 0x1f));
}

static void store_ei(UINT32 op)
{
	WLONG(EXTEND16_TO_24(op), SEXT24(REG24((op >> 16) & 0x1f)));
}

static void load_hr(UINT32 op)
{
	if (!(op & 0x400))
	{
		int dr = (op >> 16) & 0x1f;
		UINT32 res = cau_read_pi_1byte(op) << 8;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		dsp.nzcflags = res << 8;
		dsp.vflags = 0;
	}
	else
		unimplemented(op);
}

static void load_lr(UINT32 op)
{
	if (!(op & 0x400))
	{
		int dr = (op >> 16) & 0x1f;
		UINT32 res = cau_read_pi_1byte(op);
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = res;
		dsp.nzcflags = res << 8;
		dsp.vflags = 0;
	}
	else
		unimplemented(op);
}

static void load_r(UINT32 op)
{
	if (!(op & 0x400))
	{
		UINT32 res = cau_read_pi_2byte(op);
		int dr = (op >> 16) & 0x1f;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = EXTEND16_TO_24(res);
		dsp.nzcflags = res << 8;
		dsp.vflags = 0;
	}
	else
		unimplemented(op);
}

static void load_er(UINT32 op)
{
	if (!(op & 0x400))
	{
		UINT32 res = TRUNCATE24(cau_read_pi_4byte(op));
		int dr = (op >> 16) & 0x1f;
		if (IS_WRITEABLE(dr))
			dsp.r[dr] = res;
		dsp.nzcflags = res;
		dsp.vflags = 0;
	}
	else
		unimplemented(op);
}

static void store_hr(UINT32 op)
{
	if (!(op & 0x400))
		cau_write_pi_1byte(op, dsp.r[(op >> 16) & 0x1f] >> 8);
	else
		unimplemented(op);
}

static void store_lr(UINT32 op)
{
	if (!(op & 0x400))
		cau_write_pi_1byte(op, dsp.r[(op >> 16) & 0x1f]);
	else
		unimplemented(op);
}

static void store_r(UINT32 op)
{
	if (!(op & 0x400))
		cau_write_pi_2byte(op, REG16((op >> 16) & 0x1f));
	else
		unimplemented(op);
}

static void store_er(UINT32 op)
{
	if (!(op & 0x400))
		cau_write_pi_4byte(op, REG24((op >> 16) & 0x1f));
	else
		unimplemented(op);
}

static void load24(UINT32 op)
{
	int dr = (op >> 16) & 0x1f;
	UINT32 res = (op & 0xffff) + ((op >> 5) & 0xff0000);
	if (IS_WRITEABLE(dr))
		dsp.r[dr] = res;
}

// Dau form 1 implementation

static void d1_aMpp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = yval + DEFERRED_MULTIPLIER((op >> 26) & 7) * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d1_aMpm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = yval - DEFERRED_MULTIPLIER((op >> 26) & 7) * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d1_aMmp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = -yval + DEFERRED_MULTIPLIER((op >> 26) & 7) * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d1_aMmm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = -yval - DEFERRED_MULTIPLIER((op >> 26) & 7) * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d1_0px(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = yval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
	(void)xval;
}

static void d1_0mx(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = -yval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
	(void)xval;
}

static void d1_1pp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = yval + xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d1_1pm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = yval - xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d1_1mp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = -yval + xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d1_1mm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = -yval - xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d1_aMppr(UINT32 op)
{
	unimplemented(op);
}

static void d1_aMpmr(UINT32 op)
{
	unimplemented(op);
}

static void d1_aMmpr(UINT32 op)
{
	unimplemented(op);
}

static void d1_aMmmr(UINT32 op)
{
	unimplemented(op);
}

// Dau form 2 implementation

static void d2_aMpp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 1, xval);
	double res = dsp.a[(op >> 26) & 7] + yval * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, yval);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d2_aMpm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 1, xval);
	double res = dsp.a[(op >> 26) & 7] - yval * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, yval);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d2_aMmp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 1, xval);
	double res = -dsp.a[(op >> 26) & 7] + yval * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, yval);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d2_aMmm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 1, xval);
	double res = -dsp.a[(op >> 26) & 7] - yval * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, yval);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d2_aMppr(UINT32 op)
{
	unimplemented(op);
}

static void d2_aMpmr(UINT32 op)
{
	unimplemented(op);
}

static void d2_aMmpr(UINT32 op)
{
	unimplemented(op);
}

static void d2_aMmmr(UINT32 op)
{
	unimplemented(op);
}

// Dau form 3 implementation

static void d3_aMpp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 1, xval);
	double res = dsp.a[(op >> 26) & 7] + yval * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d3_aMpm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 1, xval);
	double res = dsp.a[(op >> 26) & 7] - yval * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d3_aMmp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 1, xval);
	double res = -dsp.a[(op >> 26) & 7] + yval * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d3_aMmm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 1, xval);
	double res = -dsp.a[(op >> 26) & 7] - yval * xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d3_aMppr(UINT32 op)
{
	unimplemented(op);
}

static void d3_aMpmr(UINT32 op)
{
	unimplemented(op);
}

static void d3_aMmpr(UINT32 op)
{
	unimplemented(op);
}

static void d3_aMmmr(UINT32 op)
{
	unimplemented(op);
}

// Dau form 4 implementation

static void d4_pp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = yval + xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, yval);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d4_pm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = yval - xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, yval);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d4_mp(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = -yval + xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, yval);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d4_mm(UINT32 op)
{
	double xval = dau_read_pi_double_1st(op >> 14, 1);
	double yval = dau_read_pi_double_2nd(op >> 7, 0, xval);
	double res = -yval - xval;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, yval);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d4_ppr(UINT32 op)
{
	unimplemented(op);
}

static void d4_pmr(UINT32 op)
{
	unimplemented(op);
}

static void d4_mpr(UINT32 op)
{
	unimplemented(op);
}

static void d4_mmr(UINT32 op)
{
	unimplemented(op);
}

// Dau form 5 implementation

static void d5_ic(UINT32 op)
{
	unimplemented(op);
}

static void d5_oc(UINT32 op)
{
	unimplemented(op);
}

static void d5_float(UINT32 op)
{
	double res = (double)(INT16)dau_read_pi_2bytes(op >> 7);
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d5_int(UINT32 op)
{
	double val = dau_read_pi_double_1st(op >> 7, 0);
	int zpi = (op >> 0) & 0x7f;
	INT16 res;
	if (!(DAUC & 0x10)) val = floor(val + 0.5);
	else val = ceil(val - 0.5);
	res = (INT16)val;
	if (zpi != 7)
		dau_write_pi_2bytes(zpi, res);
	dau_set_val_noflags((op >> 21) & 3, dsp_to_double((UINT32)res << 16));
}

static void d5_round(UINT32 op)
{
	double res = (double)(float)dau_read_pi_double_1st(op >> 7, 0);
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d5_ifalt(UINT32 op)
{
	int ar = (op >> 21) & 3;
	double res = dsp.a[ar];
	int zpi = (op >> 0) & 0x7f;
	if (NFLAG)
		res = dau_read_pi_double_1st(op >> 7, 0);
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_noflags(ar, res);
}

static void d5_ifaeq(UINT32 op)
{
	int ar = (op >> 21) & 3;
	double res = dsp.a[ar];
	int zpi = (op >> 0) & 0x7f;
	if (ZFLAG)
		res = dau_read_pi_double_1st(op >> 7, 0);
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_noflags(ar, res);
}

static void d5_ifagt(UINT32 op)
{
	int ar = (op >> 21) & 3;
	double res = dsp.a[ar];
	int zpi = (op >> 0) & 0x7f;
	if (!NFLAG && !ZFLAG)
		res = dau_read_pi_double_1st(op >> 7, 0);
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_noflags(ar, res);
}

static void d5_float24(UINT32 op)
{
	double res = (double)SEXT24(dau_read_pi_4bytes(op >> 7));
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_double(zpi, res);
	dau_set_val_flags((op >> 21) & 3, res);
}

static void d5_int24(UINT32 op)
{
	double val = dau_read_pi_double_1st(op >> 7, 0);
	int zpi = (op >> 0) & 0x7f;
	if (!(DAUC & 0x10)) val = floor(val + 0.5);
	else val = ceil(val - 0.5);
	if (val < -8388608.0) val = -8388608.0;
	if (val > 8388607.0) val = 8388607.0;
	INT32 res = (INT32)val;
	if (zpi != 7)
		dau_write_pi_4bytes(zpi, res);
	dau_set_val_noflags((op >> 21) & 3, dsp_to_double((UINT32)res << 8));
}

static void d5_ieee(UINT32 op)
{
	unimplemented(op);
}

static void d5_dsp(UINT32 op)
{
	unimplemented(op);
}

static void d5_seed(UINT32 op)
{
	UINT32 val = dau_read_pi_4bytes(op >> 7);
	INT32 res = val ^ 0x7fffffff;
	int zpi = (op >> 0) & 0x7f;
	if (zpi != 7)
		dau_write_pi_4bytes(zpi, res);
	dau_set_val_flags((op >> 21) & 3, dsp_to_double((INT32)res));
}

// Function table

static void (*const s_dsp32ops[])(UINT32 op) =
{
	nop,        goto_t,     goto_pl,    goto_mi,    goto_ne,    goto_eq,    goto_vc,    goto_vs,    // 00
	goto_cc,    goto_cs,    goto_ge,    goto_lt,    goto_gt,    goto_le,    goto_hi,    goto_ls,
	goto_auc,   goto_aus,   goto_age,   goto_alt,   goto_ane,   goto_aeq,   goto_avc,   goto_avs,   // 01
	goto_agt,   goto_ale,   illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	goto_ibe,   goto_ibf,   goto_obf,   goto_obe,   goto_pde,   goto_pdf,   goto_pie,   goto_pif,   // 02
	goto_syc,   goto_sys,   goto_fbc,   goto_fbs,   goto_irq1lo,goto_irq1hi,goto_irq2lo,goto_irq2hi,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 03
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,

	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 04
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 05
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   // 06
	dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,
	dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   // 07
	dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,   dec_goto,

	call,       call,       call,       call,       call,       call,       call,       call,       // 08
	call,       call,       call,       call,       call,       call,       call,       call,
	call,       call,       call,       call,       call,       call,       call,       call,       // 09
	call,       call,       call,       call,       call,       call,       call,       call,
	add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     // 0a
	add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     add_si,
	add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     // 0b
	add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     add_si,     add_si,

	add_ss,     mul2_s,     subr_ss,    addr_ss,    sub_ss,     neg_s,      andc_ss,    cmp_ss,     // 0c
	xor_ss,     rcr_s,      or_ss,      rcl_s,      shr_s,      div2_s,     and_ss,     test_ss,
	add_di,     illegal,    subr_di,    addr_di,    sub_di,     illegal,    andc_di,    cmp_di,     // 0d
	xor_di,     illegal,    or_di,      illegal,    illegal,    illegal,    and_di,     test_di,
	load_hi,    load_hi,    load_li,    load_li,    load_i,     load_i,     load_ei,    load_ei,    // 0e
	store_hi,   store_hi,   store_li,   store_li,   store_i,    store_i,    store_ei,   store_ei,
	load_hr,    load_hr,    load_lr,    load_lr,    load_r,     load_r,     load_er,    load_er,    // 0f
	store_hr,   store_hr,   store_lr,   store_lr,   store_r,    store_r,    store_er,   store_er,

	d1_aMpp,    d1_aMpp,    d1_aMpp,    d1_aMpp,    d1_aMpm,    d1_aMpm,    d1_aMpm,    d1_aMpm,    // 10
	d1_aMmp,    d1_aMmp,    d1_aMmp,    d1_aMmp,    d1_aMmm,    d1_aMmm,    d1_aMmm,    d1_aMmm,
	d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   // 11
	d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,
	d1_aMpp,    d1_aMpp,    d1_aMpp,    d1_aMpp,    d1_aMpm,    d1_aMpm,    d1_aMpm,    d1_aMpm,    // 12
	d1_aMmp,    d1_aMmp,    d1_aMmp,    d1_aMmp,    d1_aMmm,    d1_aMmm,    d1_aMmm,    d1_aMmm,
	d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   // 13
	d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,

	d1_aMpp,    d1_aMpp,    d1_aMpp,    d1_aMpp,    d1_aMpm,    d1_aMpm,    d1_aMpm,    d1_aMpm,    // 14
	d1_aMmp,    d1_aMmp,    d1_aMmp,    d1_aMmp,    d1_aMmm,    d1_aMmm,    d1_aMmm,    d1_aMmm,
	d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   // 15
	d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,
	d1_aMpp,    d1_aMpp,    d1_aMpp,    d1_aMpp,    d1_aMpm,    d1_aMpm,    d1_aMpm,    d1_aMpm,    // 16
	d1_aMmp,    d1_aMmp,    d1_aMmp,    d1_aMmp,    d1_aMmm,    d1_aMmm,    d1_aMmm,    d1_aMmm,
	d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   // 17
	d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,

	d1_0px,     d1_0px,     d1_0px,     d1_0px,     d1_0px,     d1_0px,     d1_0px,     d1_0px,     // 18
	d1_0mx,     d1_0mx,     d1_0mx,     d1_0mx,     d1_0mx,     d1_0mx,     d1_0mx,     d1_0mx,
	d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   // 19
	d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,
	d1_1pp,     d1_1pp,     d1_1pp,     d1_1pp,     d1_1pm,     d1_1pm,     d1_1pm,     d1_1pm,     // 1a
	d1_1mp,     d1_1mp,     d1_1mp,     d1_1mp,     d1_1mm,     d1_1mm,     d1_1mm,     d1_1mm,
	d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMppr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   d1_aMpmr,   // 1b
	d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmpr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,   d1_aMmmr,

	d4_pp,      d4_pp,      d4_pp,      d4_pp,      d4_pm,      d4_pm,      d4_pm,      d4_pm,      // 1c
	d4_mp,      d4_mp,      d4_mp,      d4_mp,      d4_mm,      d4_mm,      d4_mm,      d4_mm,
	d4_ppr,     d4_ppr,     d4_ppr,     d4_ppr,     d4_pmr,     d4_pmr,     d4_pmr,     d4_pmr,     // 1d
	d4_mpr,     d4_mpr,     d4_mpr,     d4_mpr,     d4_mmr,     d4_mmr,     d4_mmr,     d4_mmr,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 1e
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 1f
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,

	d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpm,    d2_aMpm,    d2_aMpm,    d2_aMpm,    // 20
	d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmm,    d2_aMmm,    d2_aMmm,    d2_aMmm,
	d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   // 21
	d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,
	d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpm,    d2_aMpm,    d2_aMpm,    d2_aMpm,    // 22
	d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmm,    d2_aMmm,    d2_aMmm,    d2_aMmm,
	d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   // 23
	d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,

	d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpm,    d2_aMpm,    d2_aMpm,    d2_aMpm,    // 24
	d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmm,    d2_aMmm,    d2_aMmm,    d2_aMmm,
	d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   // 25
	d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,
	d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpm,    d2_aMpm,    d2_aMpm,    d2_aMpm,    // 26
	d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmm,    d2_aMmm,    d2_aMmm,    d2_aMmm,
	d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   // 27
	d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,

	d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpm,    d2_aMpm,    d2_aMpm,    d2_aMpm,    // 28
	d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmm,    d2_aMmm,    d2_aMmm,    d2_aMmm,
	d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   // 29
	d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,
	d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpp,    d2_aMpm,    d2_aMpm,    d2_aMpm,    d2_aMpm,    // 2a
	d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmp,    d2_aMmm,    d2_aMmm,    d2_aMmm,    d2_aMmm,
	d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMppr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   d2_aMpmr,   // 2b
	d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmpr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,   d2_aMmmr,

	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 2c
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 2d
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 2e
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 2f
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,

	d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpm,    d3_aMpm,    d3_aMpm,    d3_aMpm,    // 30
	d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmm,    d3_aMmm,    d3_aMmm,    d3_aMmm,
	d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   // 31
	d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,
	d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpm,    d3_aMpm,    d3_aMpm,    d3_aMpm,    // 32
	d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmm,    d3_aMmm,    d3_aMmm,    d3_aMmm,
	d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   // 33
	d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,

	d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpm,    d3_aMpm,    d3_aMpm,    d3_aMpm,    // 34
	d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmm,    d3_aMmm,    d3_aMmm,    d3_aMmm,
	d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   // 35
	d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,
	d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpm,    d3_aMpm,    d3_aMpm,    d3_aMpm,    // 36
	d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmm,    d3_aMmm,    d3_aMmm,    d3_aMmm,
	d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   // 37
	d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,

	d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpm,    d3_aMpm,    d3_aMpm,    d3_aMpm,    // 38
	d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmm,    d3_aMmm,    d3_aMmm,    d3_aMmm,
	d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   // 39
	d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,
	d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpp,    d3_aMpm,    d3_aMpm,    d3_aMpm,    d3_aMpm,    // 3a
	d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmp,    d3_aMmm,    d3_aMmm,    d3_aMmm,    d3_aMmm,
	d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMppr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   d3_aMpmr,   // 3b
	d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmpr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,   d3_aMmmr,

	d5_ic,      d5_ic,      d5_ic,      d5_ic,      d5_oc,      d5_oc,      d5_oc,      d5_oc,      // 3c
	d5_float,   d5_float,   d5_float,   d5_float,   d5_int,     d5_int,     d5_int,     d5_int,
	d5_round,   d5_round,   d5_round,   d5_round,   d5_ifalt,   d5_ifalt,   d5_ifalt,   d5_ifalt,   // 3d
	d5_ifaeq,   d5_ifaeq,   d5_ifaeq,   d5_ifaeq,   d5_ifagt,   d5_ifagt,   d5_ifagt,   d5_ifagt,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 3e
	d5_float24, d5_float24, d5_float24, d5_float24, d5_int24,   d5_int24,   d5_int24,   d5_int24,
	d5_ieee,    d5_ieee,    d5_ieee,    d5_ieee,    d5_dsp,     d5_dsp,     d5_dsp,     d5_dsp,     // 3f
	d5_seed,    d5_seed,    d5_seed,    d5_seed,    illegal,    illegal,    illegal,    illegal,

	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 40
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 41
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 42
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 43
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,

	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 44
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 45
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	do_i,       do_r,       illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 46
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 47
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,

	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 48
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 49
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    // 4a
	adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,
	adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    // 4b
	adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,    adde_si,

	adde_ss,    mul2e_s,    subre_ss,   addre_ss,   sube_ss,    nege_s,     andce_ss,   cmpe_ss,    // 4c
	xore_ss,    rcre_s,     ore_ss,     rcle_s,     shre_s,     div2e_s,    ande_ss,    teste_ss,
	adde_di,    illegal,    subre_di,   addre_di,   sube_di,    illegal,    andce_di,   cmpe_di,    // 4d
	xore_di,    illegal,    ore_di,     illegal,    illegal,    illegal,    ande_di,    teste_di,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 4e
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    // 4f
	illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,    illegal,

	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 50
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 51
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 52
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 53
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,

	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 54
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 55
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 56
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 57
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,

	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 58
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 59
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 5a
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 5b
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,

	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 5c
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 5d
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 5e
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     // 5f
	goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,     goto24,

	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 60
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 61
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 62
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 63
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,

	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 64
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 65
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 66
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 67
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,

	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 68
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 69
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 6a
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 6b
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,

	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 6c
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 6d
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 6e
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,     // 6f
	load24,     load24,     load24,     load24,     load24,     load24,     load24,     load24,

	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 70
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 71
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 72
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 73
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,

	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 74
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 75
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 76
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 77
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,

	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 78
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 79
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 7a
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 7b
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,

	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 7c
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 7d
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 7e
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24,     // 7f
	call24,     call24,     call24,     call24,     call24,     call24,     call24,     call24
};

static inline void run_op(UINT32 op)
{
	s_dsp32ops[op >> 21](op);
}
