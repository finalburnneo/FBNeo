// Intel 80960KA/KB, from MAME's i960 core (Farfetch'd, R. Belmont)
// FBNeo: single instance, direct page map for 0x00000000-0x1fffffff, handlers for the rest.
// Like the real chip (80960KB manuals): float -> integer conversions round halfway values to even
// and clamp numbers that don't fit.

#include "burnint.h"
#include "i960_intf.h"
#include <math.h>

#define I960_PFP	0
#define I960_SP		1
#define I960_RIP	2
#define I960_FP		31
#define I960_RCACHE_SIZE	4
#define I960_IRQ0	0
#define I960_IRQ1	1
#define I960_IRQ2	2
#define I960_IRQ3	3

#define DWORD_ALIGNED(a)	(((a) & 3) == 0)
#define WORD_ALIGNED(a)		(((a) & 1) == 0)

#define PAGE_SHIFT	12
#define PAGE_COUNT	(0x20000000 >> PAGE_SHIFT)

static UINT8 **mem_read;
static UINT8 **mem_write;
static UINT8 *page_burst;

static UINT8  (*read_byte_handler)(UINT32) = NULL;
static UINT16 (*read_word_handler)(UINT32) = NULL;
static UINT32 (*read_dword_handler)(UINT32) = NULL;
static void (*write_byte_handler)(UINT32, UINT8) = NULL;
static void (*write_word_handler)(UINT32, UINT16) = NULL;
static void (*write_dword_handler)(UINT32, UINT32) = NULL;

// cpu state (scanned)
struct stall_state_t {
	UINT32 t1, t2;
	INT32 index, size;
	UINT8 burst_mode;
	UINT8 iswriteop;
};
static stall_state_t m_stall_state;
static bool m_stalled;
static UINT32 m_r[0x20];
static UINT32 m_rcache[I960_RCACHE_SIZE][0x10];
static UINT32 m_rcache_frame_addr[I960_RCACHE_SIZE];
static INT32 m_rcache_pos;
static double m_fp[4];
static UINT32 m_SAT, m_PRCB, m_PC, m_AC, m_IP, m_PIP, m_ICR;
static UINT32 m_int_tab, m_int_sp;	// read from the prcb at (re)initialization only, it may be overwritten later
static INT32 m_immediate_irq, m_immediate_vector, m_immediate_pri;
static INT8 m_irq_line_state[4];	// 0, 1 or IRQ_HELD (asserted, not taken yet)
#define IRQ_HELD	2

static INT32 m_icount;

// polling loop detection: the state at a backward branch equals the one at the previous backward
// branch, with no write, no read through a handler, no call or interrupt in between
static INT32 loop_dirty;
static INT32 loop_read_stable;
static INT32 loop_armed;
static INT32 loop_icount;
static UINT32 loop_ip;
static UINT32 loop_r[0x20];
static UINT32 loop_ac, loop_pc;
static double loop_fp[4];
static UINT32 loop_delta[0x20];		// a counter in the loop: the change of each register per turn
static UINT32 loop_delta_mask;
static INT32 loop_delta_valid;
static INT32 cycles_start;
static INT32 total_cycles;
static INT32 end_run;
static INT32 is_open;

static void i960_fatal(const char *fmt, ...)
{
	(void)fmt;
#if defined FBNEO_DEBUG
	bprintf(PRINT_ERROR, _T("i960: fatal error at %08x\n"), m_PIP);
#endif
}

static inline void i960_log(...) {}

// ---------------------------------------------------------------------------
// memory

static inline UINT32 program_read_dword(UINT32 a)
{
	a &= ~3;
	if (a < 0x20000000) {
		UINT8 *p = mem_read[a >> PAGE_SHIFT];
		if (p) return BURN_ENDIAN_SWAP_INT32(*(UINT32*)(p + (a & ((1 << PAGE_SHIFT) - 1))));
	}
	if (read_dword_handler == NULL) return 0;
	loop_read_stable = 0;
	UINT32 v = read_dword_handler(a);
	if (!loop_read_stable) loop_dirty = 1;
	return v;
}

static inline UINT16 program_read_word(UINT32 a)
{
	a &= ~1;
	if (a < 0x20000000) {
		UINT8 *p = mem_read[a >> PAGE_SHIFT];
		if (p) return BURN_ENDIAN_SWAP_INT16(*(UINT16*)(p + (a & ((1 << PAGE_SHIFT) - 1))));
	}
	if (read_word_handler == NULL) return 0;
	loop_read_stable = 0;
	UINT16 v = read_word_handler(a);
	if (!loop_read_stable) loop_dirty = 1;
	return v;
}

static inline UINT8 program_read_byte(UINT32 a)
{
	if (a < 0x20000000) {
		UINT8 *p = mem_read[a >> PAGE_SHIFT];
		if (p) return p[a & ((1 << PAGE_SHIFT) - 1)];
	}
	if (read_byte_handler == NULL) return 0;
	loop_read_stable = 0;
	UINT8 v = read_byte_handler(a);
	if (!loop_read_stable) loop_dirty = 1;
	return v;
}

static inline void program_write_dword(UINT32 a, UINT32 d)
{
	loop_dirty = 1;
	a &= ~3;
	if (a < 0x20000000) {
		UINT8 *p = mem_write[a >> PAGE_SHIFT];
		if (p) { *(UINT32*)(p + (a & ((1 << PAGE_SHIFT) - 1))) = BURN_ENDIAN_SWAP_INT32(d); return; }
	}
	if (write_dword_handler) write_dword_handler(a, d);
}

static inline void program_write_word(UINT32 a, UINT16 d)
{
	loop_dirty = 1;
	a &= ~1;
	if (a < 0x20000000) {
		UINT8 *p = mem_write[a >> PAGE_SHIFT];
		if (p) { *(UINT16*)(p + (a & ((1 << PAGE_SHIFT) - 1))) = BURN_ENDIAN_SWAP_INT16(d); return; }
	}
	if (write_word_handler) write_word_handler(a, d);
}

static inline void program_write_byte(UINT32 a, UINT8 d)
{
	loop_dirty = 1;
	if (a < 0x20000000) {
		UINT8 *p = mem_write[a >> PAGE_SHIFT];
		if (p) { p[a & ((1 << PAGE_SHIFT) - 1)] = d; return; }
	}
	if (write_byte_handler) write_byte_handler(a, d);
}

static inline UINT32 fetch_dword(UINT32 a)
{
	return program_read_dword(a);
}

// multi-word loads and stores step through memory, but not through a fifo port
static inline INT32 is_burst(UINT32 a)
{
	return (a < 0x20000000) ? page_burst[a >> PAGE_SHIFT] : 0;
}

static UINT32 i960_read_dword_unaligned(UINT32 address)
{
	if (!DWORD_ALIGNED(address))
		return program_read_byte(address) | program_read_byte(address+1)<<8 | program_read_byte(address+2)<<16 | program_read_byte(address+3)<<24;
	else
		return program_read_dword(address);
}

static UINT16 i960_read_word_unaligned(UINT32 address)
{
	if (!WORD_ALIGNED(address))
		return program_read_byte(address) | program_read_byte(address+1)<<8;
	else
		return program_read_word(address);
}

static void i960_write_dword_unaligned(UINT32 address, UINT32 data)
{
	if (!DWORD_ALIGNED(address)) {
		program_write_byte(address, data & 0xff);
		program_write_byte(address+1, (data>>8)&0xff);
		program_write_byte(address+2, (data>>16)&0xff);
		program_write_byte(address+3, (data>>24)&0xff);
	} else {
		program_write_dword(address, data);
	}
}

static void i960_write_word_unaligned(UINT32 address, UINT16 data)
{
	if (!WORD_ALIGNED(address)) {
		program_write_byte(address, data & 0xff);
		program_write_byte(address+1, (data>>8)&0xff);
	} else {
		program_write_word(address, data);
	}
}

// ---------------------------------------------------------------------------
// helpers (no C99 maths: some compilers building FBNeo lack it)

static inline float u2f(UINT32 v) { float f; memcpy(&f, &v, 4); return f; }
static inline UINT32 f2u(float f) { UINT32 v; memcpy(&v, &f, 4); return v; }
static inline double u2d(UINT64 v) { double d; memcpy(&d, &v, 8); return d; }
static inline UINT64 d2u(double d) { UINT64 v; memcpy(&v, &d, 8); return v; }

static inline UINT32 sext(UINT32 v, INT32 bits) { return (UINT32)(((INT32)(v << (32 - bits))) >> (32 - bits)); }
static inline UINT32 rotl32(UINT32 v, UINT32 n) { n &= 31; return n ? ((v << n) | (v >> (32 - n))) : v; }

static inline INT32 dbl_isnan(double x) { return (d2u(x) & 0x7fffffffffffffffULL) > 0x7ff0000000000000ULL; }
static inline INT32 dbl_isinf(double x) { return (d2u(x) & 0x7fffffffffffffffULL) == 0x7ff0000000000000ULL; }
static inline double dbl_trunc(double x) { return (x < 0.0) ? ceil(x) : floor(x); }
static inline double dbl_log2(double x) { return log(x) * 1.4426950408889634073599246810019; }

static double dbl_logb(double x)
{
	if (x == 0.0) return -u2d(0x7ff0000000000000ULL);
	if (dbl_isnan(x)) return x;
	if (dbl_isinf(x)) return u2d(0x7ff0000000000000ULL);
	int e;
	frexp(x, &e);
	return (double)(e - 1);
}

// round to nearest, halfway values to even
static double round_even(double x)
{
	double r = floor(x);
	double d = x - r;
	if (d > 0.5) return r + 1.0;
	if (d < 0.5) return r;
	return (fmod(r, 2.0) == 0.0) ? r : r + 1.0;
}

static INT32 to_int32(double x)
{
	if (dbl_isnan(x)) return (INT32)0x80000000;
	if (x >= 2147483647.0) return 0x7fffffff;
	if (x <= -2147483648.0) return (INT32)0x80000000;
	return (INT32)x;
}

static INT64 to_int64(double x)
{
	if (dbl_isnan(x)) return (INT64)0x8000000000000000ULL;
	if (x >= 9223372036854775807.0) return (INT64)0x7fffffffffffffffULL;
	if (x <= -9223372036854775808.0) return (INT64)0x8000000000000000ULL;
	return (INT64)x;
}

static void send_iac(UINT32 adr);
static UINT32 get_ea(UINT32 opcode);
static void double_to_extended(double val, UINT32 *words);
static double extended_to_double(const UINT32 *words);
static UINT32 get_1_ri(UINT32 opcode);
static UINT32 get_2_ri(UINT32 opcode);
static UINT64 get_2_ri64(UINT32 opcode);
static void set_ri(UINT32 opcode, UINT32 val);
static void set_ri2(UINT32 opcode, UINT32 val, UINT32 val2);
static void set_ri64(UINT32 opcode, UINT64 val);
static double get_1_rif(UINT32 opcode);
static double get_2_rif(UINT32 opcode);
static void set_rif(UINT32 opcode, double val);
static double get_1_rifl(UINT32 opcode);
static double get_2_rifl(UINT32 opcode);
static void set_rifl(UINT32 opcode, double val);
static UINT32 get_1_ci(UINT32 opcode);
static UINT32 get_2_ci(UINT32 opcode);
static UINT32 get_disp(UINT32 opcode);
static UINT32 get_disp_s(UINT32 opcode);
static void cmp_s(INT32 v1, INT32 v2);
static void cmp_u(UINT32 v1, UINT32 v2);
static void concmp_s(INT32 v1, INT32 v2);
static void concmp_u(UINT32 v1, UINT32 v2);
static void cmp_d(double v1, double v2);
static void bxx(UINT32 opcode, int mask);
static void fxx(UINT32 opcode, int mask);
static void bxx_s(UINT32 opcode, int mask);
static void test(UINT32 opcode, int mask);
static double round_to_int(double val);
static void take_interrupt(int vector, int lvl);
static void check_immediate_irqs();
static void check_pending_irqs();
static void do_call(UINT32 adr, int type, UINT32 stack);
static void do_ret_0();
static void do_ret();
static void burst_stall_save(UINT32 t1, UINT32 t2, int index, int size, bool iswriteop);
static void execute_burst_stall_op(UINT32 opcode);
static void execute_op(UINT32 opcode);
static void execute_set_input(int irqline, int state);

static void send_iac(UINT32 adr)
{
	loop_dirty = 1;
	UINT32 iac[4];
	iac[0] = program_read_dword(adr);
	iac[1] = program_read_dword(adr+4);
	iac[2] = program_read_dword(adr+8);
	iac[3] = program_read_dword(adr+12);

	switch(iac[0]>>24) {
	case 0x40:  // generate irq
		i960_log("I960: %x: IAC %08x %08x %08x %08x (generate IRQ)\n", m_PIP, iac[0], iac[1], iac[2], iac[3]);
		break;
	case 0x41:  // test for pending interrupts
		i960_log("I960: %x: IAC %08x %08x %08x %08x (test for pending interrupts)\n", m_PIP, iac[0], iac[1], iac[2], iac[3]);
		check_pending_irqs();
		break;
	case 0x80:  // store SAT & PRCB in memory
		program_write_dword(iac[1], m_SAT);
		program_write_dword(iac[1]+4, m_PRCB);
		break;
	case 0x89:  // invalidate internal instruction cache
		i960_log("I960: %x: IAC %08x %08x %08x %08x (invalidate internal instruction cache)\n", m_PIP, iac[0], iac[1], iac[2], iac[3]);
		// we do not emulate the instruction cache, so this is safe to ignore
		break;
	case 0x8f:  // enable/disable breakpoints
		i960_log("I960: %x: IAC %08x %08x %08x %08x (enable/disable breakpoints)\n", m_PIP, iac[0], iac[1], iac[2], iac[3]);
		// processor breakpoints are not emulated, safe to ignore
		break;
	case 0x91:  // stop processor
		i960_log("I960: %x: IAC %08x %08x %08x %08x (stop processor)\n", m_PIP, iac[0], iac[1], iac[2], iac[3]);
		break;
	case 0x92:  // continue initialization
		i960_log("I960: %x: IAC %08x %08x %08x %08x (continue initialization)\n", m_PIP, iac[0], iac[1], iac[2], iac[3]);
		break;
	case 0x93: // reinit
		m_SAT  = iac[1];
		m_PRCB = iac[2];
		m_IP   = iac[3];
		m_int_tab = program_read_dword(m_PRCB + 20);
		m_int_sp  = program_read_dword(m_PRCB + 24);
		break;
	default:
		i960_fatal("I960: %x: IAC %08x %08x %08x %08x\n", m_PIP, iac[0], iac[1], iac[2], iac[3]);
	}
}

static UINT32 get_ea(UINT32 opcode)
{
	int abase = (opcode >> 14) & 0x1f;
	if(!(opcode & 0x00001000)) { // MEMA
		UINT32 offset = opcode & 0x1fff;
		if(!(opcode & 0x2000))
			return offset;
		else
			return m_r[abase]+offset;
	} else {                     // MEMB
		int index = opcode & 0x1f;
		int scale = (opcode >> 7) & 0x7;
		int mode  = (opcode >> 10) & 0xf;
		UINT32 ret;

		switch(mode) {
		case 0x4:
			return m_r[abase];

		case 0x5:   // address of this instruction + the offset dword + 8
			// which in reality is "address of next instruction + the offset dword"
			ret = fetch_dword(m_IP);
			m_IP += 4;
			ret += m_IP;
			return ret;

		case 0x7:
			return m_r[abase] + (m_r[index] << scale);

		case 0xc:
			ret = fetch_dword(m_IP);
			m_IP += 4;
			return ret;

		case 0xd:
			ret = fetch_dword(m_IP) + m_r[abase];
			m_IP += 4;
			return ret;

		case 0xe:
			ret = fetch_dword(m_IP) + (m_r[index] << scale);
			m_IP += 4;
			return ret;

		case 0xf:
			ret = fetch_dword(m_IP) + m_r[abase] + (m_r[index] << scale);
			m_IP += 4;
			return ret;

		default:
			i960_fatal("I960: %x: unhandled MEMB mode %x\n", m_PIP, mode);
			return 0;
		}
	}
}

// i960 Extended-real register image: words 0/1 hold the 64-bit fraction with
// an explicit integer bit in bit 63, word 2 holds the sign in bit 15 and the
// 15-bit biased exponent (bias 16383) in bits 14:0, with the upper 16 bits zero.
static void double_to_extended(double val, UINT32 *words)
{
	const UINT64 bits = d2u(val);
	const UINT32 sign = UINT32(bits >> 63) << 15;
	UINT64 frac;
	UINT32 e;

	if(dbl_isnan(val) || dbl_isinf(val))
	{
		frac = (1ULL << 63) | ((bits & 0x000fffffffffffffULL) << 11);
		e = 0x7fff;
	}
	else if(val == 0.0)
	{
		frac = 0;
		e = 0;
	}
	else
	{
		int exp2;
		const double m = frexp(fabs(val), &exp2);   // 0.5 <= m < 1, exact for denormals too
		frac = UINT64(ldexp(m, 64));              // integer bit lands in bit 63
		e = exp2 - 1 + 16383;
	}

	words[0] = UINT32(frac);
	words[1] = UINT32(frac >> 32);
	words[2] = sign | e;
}

static double extended_to_double(const UINT32 *words)
{
	const UINT64 frac = words[0] | (UINT64(words[1]) << 32);
	const UINT32 e = words[2] & 0x7fff;
	double val;

	if(e == 0x7fff)
	{
		if(!(frac << 1))    // integer bit only: infinity
		{
			val = u2d(0x7ff0000000000000ULL);
		}
		else                // NaN: keep whatever payload fits, always quiet
		{
			val = u2d(0x7ff8000000000000ULL | ((frac & 0x7fffffffffffffffULL) >> 11));
		}
	}
	else
	{
		// value = fraction * 2^(exponent - bias - 63); e == 0 is a denormal (exponent 1)
		val = ldexp(double(frac), int(e ? e : 1) - 16383 - 63);
	}

	return ((words[2] >> 15) & 1) ? -val : val;
}

static UINT32 get_1_ri(UINT32 opcode)
{
	if(!(opcode & 0x00000800))
		return m_r[opcode & 0x1f];
	else
		return opcode & 0x1f;
}

static UINT32 get_2_ri(UINT32 opcode)
{
	if(!(opcode & 0x00001000))
		return m_r[(opcode>>14) & 0x1f];
	else
		return (opcode>>14) & 0x1f;
}

static UINT64 get_2_ri64(UINT32 opcode)
{
	if(!(opcode & 0x00001000))
		return m_r[(opcode>>14) & 0x1f] | ((UINT64)m_r[((opcode>>14) & 0x1f)+1]<<32);
	else
		return (opcode>>14) & 0x1f;
}

static void set_ri(UINT32 opcode, UINT32 val)
{
	if(!(opcode & 0x00002000))
		m_r[(opcode>>19) & 0x1f] = val;
	else {
		i960_fatal("I960: %x: set_ri on literal?\n", m_PIP);
	}
}

static void set_ri2(UINT32 opcode, UINT32 val, UINT32 val2)
{
	if(!(opcode & 0x00002000))
	{
		m_r[(opcode>>19) & 0x1f] = val;
		m_r[((opcode>>19) & 0x1f)+1] = val2;
	}
	else {
		i960_fatal("I960: %x: set_ri2 on literal?\n", m_PIP);
	}
}

static void set_ri64(UINT32 opcode, UINT64 val)
{
	if(!(opcode & 0x00002000)) {
		m_r[(opcode>>19) & 0x1f] = val;
		m_r[((opcode>>19) & 0x1f)+1] = val >> 32;
	} else
		i960_fatal("I960: %x: set_ri64 on literal?\n", m_PIP);
}

static double get_1_rif(UINT32 opcode)
{
	if(!(opcode & 0x00000800))
		return u2f(m_r[opcode & 0x1f]);
	else {
		int idx = opcode & 0x1f;
		if(idx < 4)
			return m_fp[idx];
		if(idx == 0x16)
			return 1.0;
		return 0.0;
	}
}

static double get_2_rif(UINT32 opcode)
{
	if(!(opcode & 0x00001000))
		return u2f(m_r[(opcode>>14) & 0x1f]);
	else {
		int idx = (opcode>>14) & 0x1f;
		if(idx < 4)
			return m_fp[idx];
		if(idx == 0x16)
			return 1.0;
		return 0.0;
	}
}

static void set_rif(UINT32 opcode, double val)
{
	if(!(opcode & 0x00002000))
		m_r[(opcode>>19) & 0x1f] = f2u(val);
	else if(!(opcode & 0x00e00000))
		m_fp[(opcode>>19) & 3] = val;
	else
		i960_fatal("I960: %x: set_rif on literal?\n", m_PIP);
}

static double get_1_rifl(UINT32 opcode)
{
	if(!(opcode & 0x00000800)) {
		UINT64 v = m_r[opcode & 0x1e];
		v |= ((UINT64)(m_r[(opcode & 0x1e)+1]))<<32;
		return u2d(v);
	} else {
		int idx = opcode & 0x1f;
		if(idx < 4)
			return m_fp[idx];
		if(idx == 0x16)
			return 1.0;
		return 0.0;
	}
}

static double get_2_rifl(UINT32 opcode)
{
	if(!(opcode & 0x00001000)) {
		UINT64 v = m_r[(opcode >> 14) & 0x1e];
		v |= ((UINT64)(m_r[((opcode>>14) & 0x1e)+1]))<<32;
		return u2d(v);
	} else {
		int idx = (opcode>>14) & 0x1f;
		if(idx < 4)
			return m_fp[idx];
		if(idx == 0x16)
			return 1.0;
		return 0.0;
	}
}

static void set_rifl(UINT32 opcode, double val)
{
	if(!(opcode & 0x00002000)) {
		UINT64 v = d2u(val);
		m_r[(opcode>>19) & 0x1e] = v;
		m_r[((opcode>>19) & 0x1e)+1] = v>>32;
	} else if(!(opcode & 0x00e00000))
		m_fp[(opcode>>19) & 3] = val;
	else
		i960_fatal("I960: %x: set_rifl on literal?\n", m_PIP);
}

static UINT32 get_1_ci(UINT32 opcode)
{
	if(!(opcode & 0x00002000))
		return m_r[(opcode >> 19) & 0x1f];
	else
		return (opcode >> 19) & 0x1f;
}

static UINT32 get_2_ci(UINT32 opcode)
{
	return m_r[(opcode >> 14) & 0x1f];
}

static UINT32 get_disp(UINT32 opcode)
{
	return sext(opcode, 24) - 4;
}

static UINT32 get_disp_s(UINT32 opcode)
{
	return sext(opcode, 13) - 4;
}

static void cmp_s(INT32 v1, INT32 v2)
{
	m_AC &= ~7;
	if(v1<v2)
		m_AC |= 4;
	else if(v1 == v2)
		m_AC |= 2;
	else
		m_AC |= 1;
}

static void cmp_u(UINT32 v1, UINT32 v2)
{
	m_AC &= ~7;
	if(v1<v2)
		m_AC |= 4;
	else if(v1 == v2)
		m_AC |= 2;
	else
		m_AC |= 1;
}

static void concmp_s(INT32 v1, INT32 v2)
{
	m_AC &= ~7;
	if(v1 <= v2)
		m_AC |= 2;
	else
		m_AC |= 1;
}

static void concmp_u(UINT32 v1, UINT32 v2)
{
	m_AC &= ~7;
	if(v1 <= v2)
		m_AC |= 2;
	else
		m_AC |= 1;
}

static void cmp_d(double v1, double v2)
{
	m_AC &= ~7;
	if (dbl_isnan(v1) || dbl_isnan(v2))
		return;		// unordered
	if(v1<v2)
		m_AC |= 4;
	else if(v1 == v2)
		m_AC |= 2;
	else if(v1 > v2)
		m_AC |= 1;
}

static void bxx(UINT32 opcode, int mask)
{
	if(m_AC & mask) {
		m_IP += get_disp(opcode);
		m_IP &= ~3;
	}
}

static void fxx(UINT32 opcode, int mask)
{
	if(m_AC & mask) {
		i960_fatal("Taking the fault on a FAULT insn not yet supported\n");
	}
}

static void bxx_s(UINT32 opcode, int mask)
{
	if(m_AC & mask) {
		m_IP += get_disp_s(opcode);
		m_IP &= ~3;
	}
}

static void test(UINT32 opcode, int mask)
{
	if(m_AC & mask)
		m_r[(opcode>>19) & 0x1f] = 1;
	else
		m_r[(opcode>>19) & 0x1f] = 0;
}

static double round_to_int(double val)
{
	// apply rounding mode
	switch ((m_AC >> 30) & 3)
	{
	case 0: return round_even(val);
	case 1: return floor(val);
	case 2: return ceil(val);
	default: return dbl_trunc(val);
	}
}


// interrupt dispatch
static void take_interrupt(int vector, int lvl)
{
	loop_dirty = 1;
	int int_tab = m_int_tab;    // interrupt table
	int int_SP  = m_int_sp;     // interrupt stack
	int SP;
	UINT32 IRQV;

	IRQV = program_read_dword(int_tab + 36 + (vector-8)*4);

	// start the process
	if(!(m_PC & 0x2000))    // if this is a nested interrupt, don't re-get int_SP
	{
		SP = int_SP;
	}
	else
	{
		SP = m_r[I960_SP];
	}

	SP = (SP + 63) & ~63;
	SP += 64;   // add padding to prevent buffer underflow when saving processor state

	do_call(IRQV, 7, SP);

	// save the processor state
	program_write_dword(m_r[I960_FP]-16, m_PC);
	program_write_dword(m_r[I960_FP]-12, m_AC);
	// store the vector
	program_write_dword(m_r[I960_FP]-8, vector-8);

	m_PC &= ~0x001f0401;    // clear priority (bits 16-20), trace-fault pending (bit 10) and trace enable (bit 0)
	m_PC |= (lvl<<16);      // set CPU level to current IRQ level
	m_PC |= 0x2002;         // set supervisor mode & interrupt flag
}

static void check_immediate_irqs()
{
	int cpu_pri = (m_PC >> 16) & 0x1f;

	// a held line (see execute_set_input) is latched once nothing else is and the priority allows it
	if (!m_immediate_irq) {
		for (int line = 3; line >= 0; line--) {
			if (m_irq_line_state[line] != IRQ_HELD) continue;
			int vector = (m_ICR >> (8 * line)) & 0xff;
			int priority = vector / 8;
			if (vector && (!m_immediate_irq || priority > m_immediate_pri) && ((cpu_pri < priority) || (priority == 31))) {
				m_immediate_irq = 1;
				m_immediate_vector = vector;
				m_immediate_pri = priority;
			}
		}
		if (m_immediate_irq) {
			for (int line = 0; line < 4; line++) {
				if (m_irq_line_state[line] == IRQ_HELD && (INT32)((m_ICR >> (8 * line)) & 0xff) == m_immediate_vector)
					m_irq_line_state[line] = 1;
			}
		}
	}

	if ((m_immediate_irq) && ((cpu_pri < m_immediate_pri) || (m_immediate_pri == 31)))
	{
		take_interrupt(m_immediate_vector, m_immediate_pri);
		m_immediate_irq = 0;
	}
}

static void check_pending_irqs()
{
	int int_tab = m_int_tab;    // interrupt table
	int cpu_pri = (m_PC >> 16) & 0x1f;
	int pending_pri = program_read_dword(int_tab);    // read pending priorities
	int take = -1;
	static const UINT32 lvlmask[4] = { 0x000000ff, 0x0000ff00, 0x00ff0000, 0xff000000 };

	for (int lvl = 31; lvl >= 0; lvl--) {
		if ((pending_pri & (1 << lvl)) && ((cpu_pri < lvl) || (lvl == 31))) {
			int word, wordl, wordh;

			// figure out which word contains this level's priorities
			word = ((lvl / 4) * 4) + 4; // (lvl/4) = word address, *4 for byte address, +4 to skip pending priorities
			wordl = (lvl % 4) * 8;
			wordh = (wordl + 8) - 1;

			int vword = program_read_dword(int_tab + word);

			// take the first vector we find for this level
			for (int irq = wordh; irq >= wordl; irq--) {
				if (vword & (1 << irq)) {
					// clear pending bit
					vword &= ~(1 << irq);
					program_write_dword(int_tab + word, vword);
					take = irq;
					break;
				}
			}

			// if no vectors were found at our level, it's an error
			if (take == -1) {
				i960_log("i960: ERROR! no vector found for pending level %d\n", lvl);

				// try to recover...
				pending_pri &= ~(1 << lvl);
				program_write_dword(int_tab, pending_pri);
				return;
			}

			// if no vectors are waiting for this level, clear the level bit
			if (!(vword & lvlmask[lvl % 4])) {
				pending_pri &= ~(1 << lvl);
				program_write_dword(int_tab, pending_pri);
			}

			take += ((lvl / 4) * 32);

			take_interrupt(take, lvl);
			return;
		}
	}
}

static void do_call(UINT32 adr, int type, UINT32 stack)
{
	loop_dirty = 1;
	int i;
	UINT32 FP;

	// call and callx take 9 cycles base
	m_icount -= 9;

	// set the new RIP
	m_r[I960_RIP] = m_IP;
//  osd_printf_debug("CALL (type %d): FP %x, %x => %x, stack %x, rcache_pos %d\n", type, m_r[I960_FP], m_r[I960_RIP], adr, stack, m_rcache_pos);

	// are we out of cache entries?
	if (m_rcache_pos >= I960_RCACHE_SIZE) {
		// flush the current register set to the current frame
		FP = m_r[I960_FP] & ~0x3f;
		for (i = 0; i < 16; i++) {
			program_write_dword(FP + (i*4), m_r[i]);
		}
	}
	else    // a cache entry is available, use it
	{
		memcpy(&m_rcache[m_rcache_pos][0], m_r, 0x10 * sizeof(UINT32));
		m_rcache_frame_addr[m_rcache_pos] = m_r[I960_FP] & ~0x3f;
	}
	m_rcache_pos++;

	m_IP = adr;
	m_r[I960_PFP] = m_r[I960_FP] & ~7;
	m_r[I960_PFP] |= type;

	if(type == 7) { // interrupts need special handling
		// set the stack to the passed-in value to properly handle nested interrupts
		// (can't set it externally or the original program's SP will be lost)
		m_r[I960_SP] = stack;
	}

	m_r[I960_FP]  = (m_r[I960_SP] + 63) & ~63;
	m_r[I960_SP]  = m_r[I960_FP] + 64;
}

static void do_ret_0()
{
	loop_dirty = 1;
//  int type = m_r[I960_PFP] & 7;

	m_r[I960_FP] = m_r[I960_PFP] & ~0x3f;

	m_rcache_pos--;

	// normal situation: if we're still above rcache size, we're not in cache.
	// abnormal situation (after the app does a FLUSHREG): rcache_pos will be 0
	// coming in, but we must still treat it as a not-in-cache situation.
	if ((m_rcache_pos >= I960_RCACHE_SIZE) || (m_rcache_pos < 0))
	{
		int i;
		for(i=0; i<0x10; i++)
			m_r[i] = program_read_dword(m_r[I960_FP]+4*i);

		if (m_rcache_pos < 0)
		{
			m_rcache_pos = 0;
		}
	}
	else
	{
		memcpy(m_r, m_rcache[m_rcache_pos], 0x10*sizeof(UINT32));
	}

//  osd_printf_debug("RET (type %d): FP %x, %x => %x, rcache_pos %d\n", type, m_r[I960_FP], m_IP, m_r[I960_RIP], m_rcache_pos);
	m_IP = m_r[I960_RIP];
}

static void do_ret()
{
	loop_dirty = 1;
	UINT32 x, y;
	m_icount -= 7;
	switch(m_r[I960_PFP] & 7) {
	case 0:
		do_ret_0();
		break;

	case 7:
		x = program_read_dword(m_r[I960_FP]-16);
		y = program_read_dword(m_r[I960_FP]-12);
		do_ret_0();
		m_AC = y;
		// #### test supervisor
		m_PC = x;

		// check for another IRQ now that we're back, a held line included
		check_pending_irqs();
		check_immediate_irqs();
		break;

	default:
		i960_fatal("I960: %x: Unsupported return mode %d\n", m_PIP, m_r[I960_PFP] & 7);
	}
}

// if last opcode was a multi dword burst read opcode save the data here
// i.e. Model 2 FIFO reads with ldl, ldt, ldq
static void burst_stall_save(UINT32 t1, UINT32 t2, int index, int size, bool iswriteop)
{
	m_stall_state.t1 = t1;
	m_stall_state.t2 = t2;
	m_stall_state.index = index;
	m_stall_state.size = size;
	m_stall_state.iswriteop = iswriteop;
	m_stall_state.burst_mode = true;
}

// resume from a burst stall opcode
static void execute_burst_stall_op(UINT32 opcode)
{
	int i;
	// in case opcode uses an operand call effective address function to fix IP register
	(void)get_ea(opcode);

	// check if our data is ready
	for(i=m_stall_state.index ; i<m_stall_state.size ;i++)
	{
		// count down 1 icount for every op
		m_icount--;
		if(m_stall_state.iswriteop == true)
			i960_write_dword_unaligned(m_stall_state.t1, m_r[m_stall_state.t2+i]);
		else
			m_r[m_stall_state.t2+i] = i960_read_dword_unaligned(m_stall_state.t1);

		// if the host returned stall just save the index and try again on a later moment
		if(m_stalled == true)
		{
			m_stall_state.index = i;
			return;
		}
	}

	// clear stall burst mode
	m_stall_state.burst_mode = false;
	// now that we are done we might as well check if there's an irq too
	check_immediate_irqs();
}

static void execute_op(UINT32 opcode)
{
	UINT32 t1, t2;
	double t1f, t2f;

	switch(opcode >> 24) {
		case 0x08: // b
			m_icount--;
			m_IP += get_disp(opcode);
			break;

		case 0x09: // call
			do_call(m_IP+get_disp(opcode), 0, m_r[I960_SP]);
			break;

		case 0x0a: // ret
			do_ret();
			break;

		case 0x0b: // bal
			m_icount -= 5;
			m_r[0x1e] = m_IP;
			m_IP += get_disp(opcode);
			break;

		case 0x10: // bno
			m_icount--;
			if(!(m_AC & 7)) {
				m_IP += get_disp(opcode);
			}
			break;

		case 0x11: // bg
			m_icount--;
			bxx(opcode, 1);
			break;

		case 0x12: // be
			m_icount--;
			bxx(opcode, 2);
			break;

		case 0x13: // bge
			m_icount--;
			bxx(opcode, 3);
			break;

		case 0x14: // bl
			m_icount--;
			bxx(opcode, 4);
			break;

		case 0x15: // bne
			m_icount--;
			bxx(opcode, 5);
			break;

		case 0x16: // ble
			m_icount--;
			bxx(opcode, 6);
			break;

		case 0x17: // bo
			m_icount--;
			bxx(opcode, 7);
			break;

		case 0x18: // faultno
			m_icount--;
			if(!(m_AC & 7)) {
				m_IP += get_disp(opcode);
			}
			break;

		case 0x19: // faultg
			m_icount--;
			fxx(opcode, 1);
			break;

		case 0x1a: // faulte
			m_icount--;
			fxx(opcode, 2);
			break;

		case 0x1b: // faultge
			m_icount--;
			fxx(opcode, 3);
			break;

		case 0x1c: // faultl
			m_icount--;
			fxx(opcode, 4);
			break;

		case 0x1d: // faultne
			m_icount--;
			fxx(opcode, 5);
			break;

		case 0x1e: // faultle
			m_icount--;
			fxx(opcode, 6);
			break;

		case 0x1f: // faulto
			m_icount--;
			fxx(opcode, 7);
			break;

		case 0x20: // testno
			m_icount--;
			if(!(m_AC & 7))
				m_r[(opcode>>19) & 0x1f] = 1;
			else
				m_r[(opcode>>19) & 0x1f] = 0;
			break;

		case 0x21: // testg
			m_icount--;
			test(opcode, 1);
			break;

		case 0x22: // teste
			m_icount--;
			test(opcode, 2);
			break;

		case 0x23: // testge
			m_icount--;
			test(opcode, 3);
			break;

		case 0x24: // testl
			m_icount--;
			test(opcode, 4);
			break;

		case 0x25: // testne
			m_icount--;
			test(opcode, 5);
			break;

		case 0x26: // testle
			m_icount--;
			test(opcode, 6);
			break;

		case 0x27: // testo
			m_icount--;
			test(opcode, 7);
			break;

		case 0x30: // bbc
			m_icount -= 4;
			t1 = get_1_ci(opcode) & 0x1f;
			t2 = get_2_ci(opcode);
			if(!(t2 & (1<<t1))) {
				m_AC = (m_AC & ~7) | 2;
				m_IP += get_disp_s(opcode);
			} else
				m_AC &= ~7;
			break;

		case 0x31: // cmp0bg
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_u(t1, t2);
			bxx_s(opcode, 1);
			break;

		case 0x32: // cmpobe
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_u(t1, t2);
			bxx_s(opcode, 2);
			break;

		case 0x33: // cmpobge
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_u(t1, t2);
			bxx_s(opcode, 3);
			break;

		case 0x34: // cmpobl
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_u(t1, t2);
			bxx_s(opcode, 4);
			break;

		case 0x35: // cmpobne
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_u(t1, t2);
			bxx_s(opcode, 5);
			break;

		case 0x36: // cmpoble
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_u(t1, t2);
			bxx_s(opcode, 6);
			break;

		case 0x37: // bbs
			m_icount -= 4;
			t1 = get_1_ci(opcode) & 0x1f;
			t2 = get_2_ci(opcode);
			if(t2 & (1<<t1)) {
				m_AC = (m_AC & ~7) | 2;
				m_IP += get_disp_s(opcode);
			} else
				m_AC &= ~7;
			break;

		case 0x39: // cmpibg
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_s(t1, t2);
			bxx_s(opcode, 1);
			break;

		case 0x3a: // cmpibe
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_s(t1, t2);
			bxx_s(opcode, 2);
			break;

		case 0x3b: // cmpibge
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_s(t1, t2);
			bxx_s(opcode, 3);
			break;

		case 0x3c: // cmpibl
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_s(t1, t2);
			bxx_s(opcode, 4);
			break;

		case 0x3d: // cmpibne
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_s(t1, t2);
			bxx_s(opcode, 5);
			break;

		case 0x3e: // cmpible
			m_icount -= 4;
			t1 = get_1_ci(opcode);
			t2 = get_2_ci(opcode);
			cmp_s(t1, t2);
			bxx_s(opcode, 6);
			break;

		case 0x58:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // notbit
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2 ^ (1<<(t1 & 31)));
				break;

			case 0x1: // and
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2 & t1);
				break;

			case 0x2: // andnot
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2 & ~t1);
				break;

			case 0x3: // setbit
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2 | (1<<(t1 & 31)));
				break;

			case 0x4: // notand
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, (~t2) & t1);
				break;

			case 0x6: // xor
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2 ^ t1);
				break;

			case 0x7: // or
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2 | t1);
				break;

			case 0x8: // nor
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, ((~t2) & (~t1)));
				break;

			case 0x9: // xnor
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, ~(t2 ^ t1));
				break;

			case 0xa: // not
				m_icount--;
				t1 = get_1_ri(opcode);
				set_ri(opcode, ~t1);
				break;

			case 0xb: // ornot
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2 | ~t1);
				break;

			case 0xc: // clrbit
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2 & ~(1<<(t1 & 31)));
				break;

			case 0xd: // notor
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, (~t2) | t1);
				break;

			case 0xe: // nand
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, ~t2 | ~t1);
				break;

			case 0xf: // alterbit
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				if(m_AC & 2)
					set_ri(opcode, t2 | (1<<(t1 & 31)));
				else
					set_ri(opcode, t2 & ~(1<<(t1 & 31)));
				break;

			default:
				i960_fatal("I960: %x: Unhandled 58.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x59:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // addo
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2+t1);
				break;

			case 0x1: // addi
				// #### overflow
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2+t1);
				break;

			case 0x2: // subo
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2-t1);
				break;

			case 0x3: // subi
				// #### overflow
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2-t1);
				break;

			case 0x8: // shro
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t1 >= 32 ? 0 : t2>>t1);
				break;

			case 0xa: // shrdi
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				if(t1 >= 32)
					set_ri(opcode, 0);
				else if(((INT32)t2) < 0) {
					if(t2 & ((1<<t1)-1))
						set_ri(opcode, (((INT32)t2)>>t1)+1);
					else
						set_ri(opcode, ((INT32)t2)>>t1);
				} else
					set_ri(opcode, t2>>t1);
				break;

			case 0xb: // shri
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				if(t1 >= 32)
					set_ri(opcode, (INT32)t2 < 0 ? -1 : 0);
				else
					set_ri(opcode, ((INT32)t2)>>t1);
				break;

			case 0xc: // shlo
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t1 >= 32 ? 0 : t2<<t1);
				break;

			case 0xd: // rotate
				m_icount--;
				t1 = get_1_ri(opcode) & 0x1f;
				t2 = get_2_ri(opcode);
				set_ri(opcode, rotl32(t2, t1));
				break;

			case 0xe: // shli
				// missing overflow
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				// TODO: on later models, sign is always preserved even upon overflow
				set_ri(opcode, t1 >= 32 ? 0 : t2<<t1);
				break;

			default:
				i960_fatal("I960: %x: Unhandled 59.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x5a:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // cmpo
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				cmp_u(t1, t2);
				break;

			case 0x1: // cmpi
				m_icount--;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				cmp_s(t1, t2);
				break;

			case 0x2: // concmpo
				m_icount--;
				if(!(m_AC & 0x4)) {
					t1 = get_1_ri(opcode);
					t2 = get_2_ri(opcode);
					concmp_u(t1, t2);
				}
				break;

			case 0x3: // concmpi
				m_icount--;
				if(!(m_AC & 0x4)) {
					t1 = get_1_ri(opcode);
					t2 = get_2_ri(opcode);
					concmp_s(t1, t2);
				}
				break;

			case 0x4: // cmpinco
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				cmp_u(t1, t2);
				set_ri(opcode, t2+1);
				break;

			case 0x5: // cmpinci
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				cmp_s(t1, t2);
				set_ri(opcode, t2+1);
				break;

			case 0x6: // cmpdeco
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				cmp_u(t1, t2);
				set_ri(opcode, t2-1);
				break;

			case 0x7: // cmpdeci
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				cmp_s(t1, t2);
				set_ri(opcode, t2-1);
				break;

			case 0xc: // scanbyte
				m_icount -= 2;
				m_AC &= ~7;     // clear CC
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				if ((t1 & 0xff000000) == (t2 & 0xff000000) ||
					(t1 & 0x00ff0000) == (t2 & 0x00ff0000) ||
					(t1 & 0x0000ff00) == (t2 & 0x0000ff00) ||
					(t1 & 0x000000ff) == (t2 & 0x000000ff))
				{
					m_AC |= 2;
				}
				break;

			case 0xe: // chkbit
				m_icount -= 2;
				t1 = get_1_ri(opcode) & 0x1f;
				t2 = get_2_ri(opcode);
				if(t2 & (1<<t1))
					m_AC = (m_AC & ~7) | 2;
				else
					m_AC &= ~7;
				break;

			default:
				i960_fatal("I960: %x: Unhandled 5a.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x5b:
			switch((opcode >> 7) & 0xf) {
			case 0x0:   // addc
				{
					UINT64 res;

					m_icount -= 2;
					t1 = get_1_ri(opcode);
					t2 = get_2_ri(opcode);
					res = t2+(t1+((m_AC>>1)&1));
					set_ri(opcode, res&0xffffffff);

					m_AC &= ~0x3;   // clear C and V
					// set carry
					m_AC |= ((res) & (((UINT64)1) << 32)) ? 0x2 : 0;
					// set overflow
					m_AC |= (((res) ^ (t1)) & ((res) ^ (t2)) & 0x80000000) ? 1: 0;
				}
				break;

			case 0x2:   // subc
				{
					UINT64 res;

					m_icount -= 2;
					t1 = get_1_ri(opcode);
					t2 = get_2_ri(opcode);
					// dst = src2 - src1 - 1 + C, or src2 + ~src1 + C
					res = (UINT64)t2 + (UINT64)(UINT32)~t1 + ((m_AC>>1)&1);
					set_ri(opcode, res&0xffffffff);

					m_AC &= ~0x7;   // cc = 0CV
					// set carry
					m_AC |= ((res) & (((UINT64)1) << 32)) ? 0x2 : 0;
					// set overflow
					m_AC |= (((t2) ^ (t1)) & ((t2) ^ (res)) & 0x80000000) ? 1 : 0;
				}
				break;

			default:
				i960_fatal("I960: %x: Unhandled 5b.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x5c:
			switch((opcode >> 7) & 0xf) {
			case 0xc: // mov
				m_icount -= 2;
				t1 = get_1_ri(opcode);
				set_ri(opcode, t1);
				break;

			default:
				i960_fatal("I960: %x: Unhandled 5c.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x5d:
			switch((opcode >> 7) & 0xf) {
			case 0xc: // movl
				m_icount -= 2;
				t2 = (opcode>>19) & 0x1e;
				if(opcode & 0x00000800) { // litteral
					t1 = opcode & 0x1f;
					m_r[t2] = m_r[t2+1] = t1;
				} else
					memcpy(m_r+t2, m_r+(opcode & 0x1f), 2*sizeof(UINT32));
				break;

			default:
				i960_fatal("I960: %x: Unhandled 5d.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x5e:
			switch((opcode >> 7) & 0xf) {
			case 0xc: // movt
				m_icount -= 3;
				t2 = (opcode>>19) & 0x1c;
				if(opcode & 0x00000800) { // litteral
					t1 = opcode & 0x1f;
					m_r[t2] = m_r[t2+1] = m_r[t2+2]= t1;
				} else
					memcpy(m_r+t2, m_r+(opcode & 0x1f), 3*sizeof(UINT32));
				break;

			default:
				i960_fatal("I960: %x: Unhandled 5e.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x5f:
			switch((opcode >> 7) & 0xf) {
			case 0xc: // movq
				m_icount -= 4;
				t2 = (opcode>>19) & 0x1c;
				if(opcode & 0x00000800) { // litteral
					t1 = opcode & 0x1f;
					m_r[t2] = m_r[t2+1] = m_r[t2+2] = m_r[t2+3] = t1;
				} else
					memcpy(m_r+t2, m_r+(opcode & 0x1f), 4*sizeof(UINT32));
				break;

			default:
				i960_fatal("I960: %x: Unhandled 5f.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x60:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // synmov
				m_icount -= 6;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				// interrupt control register
				if(t1 == 0xff000004)
					m_ICR = program_read_dword(t2);
				else
					program_write_dword(t1,    program_read_dword(t2));
				m_AC = (m_AC & ~7) | 2;
				break;

			case 0x2: // synmovq
				m_icount -= 12;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				if(t1 == 0xff000010)
					send_iac(t2);
				else {
					program_write_dword(t1,    program_read_dword(t2));
					program_write_dword(t1+4,  program_read_dword(t2+4));
					program_write_dword(t1+8,  program_read_dword(t2+8));
					program_write_dword(t1+12, program_read_dword(t2+12));
				}
				m_AC = (m_AC & ~7) | 2;
				break;

			default:
				i960_fatal("I960: %x: Unhandled 60.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x64:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // spanbit
				{
					UINT32 res = 0xffffffff;
					int i;

					m_icount -= 10;

					t1 = get_1_ri(opcode);
					m_AC &= ~7;

					for (i = 31; i >= 0; i--)
					{
						if (!(t1 & (1<<i)))
						{
							m_AC |= 2;
							res = i;
							break;
						}
					}

					set_ri(opcode, res);
				}
				break;

			case 0x1: // scanbit
				{
					UINT32 res = 0xffffffff;
					int i;

					m_icount -= 10;

					t1 = get_1_ri(opcode);
					m_AC &= ~7;

					for (i = 31; i >= 0; i--)
					{
						if (t1 & (1<<i))
						{
							m_AC |= 2;
							res = i;
							break;
						}
					}

					set_ri(opcode, res);
				}
				break;

			case 0x4: // dmovt
				/*
				    The dmovt instruction moves a 32-bit word from one register to another
				    and tests the least-significant byte of the operand to determine if it is a
				    valid ASCII-coded decimal digit (001100002 through 001110012,
				    corresponding to the decimal digits 0 through 9). For valid digits, the
				    condition code (CC) is set to 000; otherwise the condition code is set to
				    010.
				*/
				m_icount -= 7;
				t1 = get_1_ri(opcode);
				set_ri(opcode, t1);
				m_AC &= 0xfff8;
				if ((t1 & 0xff) < 0x30 || (t1 & 0xff) > 0x39)
					m_AC |= 2;
				break;

			case 0x5: // modac
				m_icount -= 10;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, m_AC);
				m_AC = (m_AC & ~t1) | (t2 & t1);
				break;

			default:
				i960_fatal("I960: %x: Unhandled 64.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x65:
			switch((opcode >> 7) & 0xf) {
			case 0x5: // modpc
				m_icount -= 10;
				t1 = m_PC;
				t2 = get_2_ri(opcode);
				m_PC = (m_PC & ~t2) | (m_r[(opcode>>19) & 0x1f] & t2);
				set_ri(opcode, t1);
				if ((t1 >> 16 & 0x1f) > (m_PC >> 16 & 0x1f)) {
					check_pending_irqs();
					check_immediate_irqs();
				}
				break;

			default:
				i960_fatal("I960: %x: Unhandled 65.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x66:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // calls
				t1 = get_1_ri(opcode);
				t2 = program_read_dword(m_SAT + 152);    // get pointer to system procedure table
				t2 = program_read_dword(t2 + 48 + (t1 * 4));
				if ((t2 & 3) != 0)
				{
					i960_fatal("I960: system calls that jump into supervisor mode aren't yet supported\n");
				}
				do_call(t2, 0, m_r[I960_SP]);
				break;

			case 0xd: // flushreg
				if (m_rcache_pos > 4)
				{
					m_rcache_pos = 4;
				}
				for(t1=0; t1 < (UINT32)m_rcache_pos; t1++)
				{
					int i;

					for (i = 0; i < 0x10; i++)
					{
						program_write_dword(m_rcache_frame_addr[t1] + (i * sizeof(UINT32)), m_rcache[t1][i]);
					}
				}
				m_rcache_pos = 0;
				break;

			default:
				i960_fatal("I960: %x: Unhandled 66.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x67:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // emul
				m_icount -= 37;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);

				set_ri64(opcode, (UINT64)t1 * (UINT64)t2);
				break;

			case 0x1: // ediv
				m_icount -= 37;
				{
					UINT64 src1, src2;

					src1 = get_1_ri(opcode);
					src2 = get_2_ri64(opcode);

					set_ri2(opcode, src2 % src1, src2 / src1);
				}
				break;

			case 0x4: // cvtir
				m_icount -= 30;
				t1 = get_1_ri(opcode);
				set_rif(opcode, (double)(INT32)t1);
				break;

			case 0x5: // cvtilr
				m_icount -= 30;
				t1 = get_1_ri(opcode);
				set_rifl(opcode, (double)(INT32)t1);
				break;

			case 0x6: // scalerl
				m_icount -= 30;
				t1 = get_1_ri(opcode);
				t2f = get_2_rifl(opcode);
				set_rifl(opcode, t2f * pow(2.0, (double)(INT32)t1));
				break;

			case 0x7: // scaler
				m_icount -= 30;
				t1 = get_1_ri(opcode);
				t2f = get_2_rif(opcode);
			set_rif(opcode, t2f * pow(2.0, (double)(INT32)t1));
				break;

			default:
				i960_fatal("I960: %x: Unhandled 67.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x68:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // atanr
				m_icount -= 267;
				t1f = get_1_rif(opcode);
				t2f = get_2_rif(opcode);
				set_rif(opcode, atan2(t2f, t1f));
				break;

			case 0x1: // logepr
				m_icount -= 400;
				t1f = get_1_rif(opcode);
				t2f = get_2_rif(opcode);
				set_rif(opcode, t2f*dbl_log2(t1f+1.0));
				break;

			case 0x2: // logr
				m_icount -= 438;
				t1f = get_1_rif(opcode);
				t2f = get_2_rif(opcode);
				set_rif(opcode, t2f*dbl_log2(t1f));
				break;

			case 0x3: // remr
				m_icount -= 67; // (67 to 75878 depending on opcodes!!!)
				t1f = get_1_rif(opcode);
				t2f = get_2_rif(opcode);
				set_rif(opcode, fmod(t2f, t1f));
				break;

			case 0x5: // cmpr
				m_icount -= 10;
				t1f = get_1_rif(opcode);
				t2f = get_2_rif(opcode);
				cmp_d(t1f, t2f);
				break;

			case 0x8: // sqrtr
				m_icount -= 104;
				t1f = get_1_rif(opcode);
				set_rif(opcode, sqrt(t1f));
				break;

			case 0x9: // expr
				m_icount -= 334; // checkme
				t1f = get_1_rif(opcode);
				set_rif(opcode, pow(2.0, t1f) - 1.0);
				break;

			case 0xa: // logbnr
				m_icount -= 37;
				t1f = get_1_rif(opcode);
				set_rif(opcode, dbl_logb(t1f));
				break;

			case 0xb: // roundr
				m_icount -= 69;
				t1f = get_1_rif(opcode);
				set_rif(opcode, round_to_int(t1f));
				break;

			case 0xc: // sinr
				m_icount -= 406;
				t1f = get_1_rif(opcode);
				set_rif(opcode, sin(t1f));
				break;

			case 0xd: // cosr
				m_icount -= 406;
				t1f = get_1_rif(opcode);
				set_rif(opcode, cos(t1f));
				break;

			case 0xe: // tanr
				m_icount -= 293;
				t1f = get_1_rif(opcode);
				set_rif(opcode, tan(t1f));
				break;

			default:
				i960_fatal("I960: %x: Unhandled 68.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x69:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // atanrl
				m_icount -= 350;
				t1f = get_1_rifl(opcode);
				t2f = get_2_rifl(opcode);
				set_rifl(opcode, atan2(t2f, t1f));
				break;

			case 0x2: // logrl
				m_icount -= 438;
				t1f = get_1_rifl(opcode);
				t2f = get_2_rifl(opcode);
				set_rifl(opcode, t2f*dbl_log2(t1f));
				break;

			case 0x5: // cmprl
				m_icount -= 12;
				t1f = get_1_rifl(opcode);
				t2f = get_2_rifl(opcode);
				cmp_d(t1f, t2f);
				break;

			case 0x8: // sqrtrl
				m_icount -= 104;
				t1f = get_1_rifl(opcode);
				set_rifl(opcode, sqrt(t1f));
				break;

			case 0x9: // exprl
				m_icount -= 334;
				t1f = get_1_rifl(opcode);
				set_rifl(opcode, pow(2.0, t1f)-1.0);
				break;

			case 0xa: // logbnrl
				m_icount -= 37;
				t1f = get_1_rifl(opcode);
				set_rifl(opcode, dbl_logb(t1f));
				break;

			case 0xb: // roundrl
				m_icount -= 70;
				t1f = get_1_rifl(opcode);
				set_rifl(opcode, round_to_int(t1f));
				break;

			case 0xc: // sinrl
				m_icount -= 441;
				t1f = get_1_rifl(opcode);
				set_rifl(opcode, sin(t1f));
				break;

			case 0xd: // cosrl
				m_icount -= 441;
				t1f = get_1_rifl(opcode);
				set_rifl(opcode, cos(t1f));
				break;

			case 0xe: // tanrl
				m_icount -= 323;
				t1f = get_1_rifl(opcode);
				set_rifl(opcode, tan(t1f));
				break;

			default:
				i960_fatal("I960: %x: Unhandled 69.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x6c:
			switch((opcode >> 7) & 0xf) {
			case 0x0: // cvtri
				m_icount -= 33;
				t1f = get_1_rif(opcode);
				set_ri(opcode, (UINT32)to_int32(round_to_int(t1f)));
				break;

			case 0x1: // cvtril
				m_icount -= 35;
				t1f = get_1_rif(opcode);
				set_ri64(opcode, (UINT64)to_int64(round_to_int(t1f)));
				break;

			case 0x2: // cvtzri
				m_icount -= 43;
				t1f = get_1_rif(opcode);
				set_ri(opcode, (UINT32)to_int32(dbl_trunc(t1f)));
				break;

			case 0x3: // cvtzril
				m_icount -= 44;
				t1f = get_1_rif(opcode);
				set_ri64(opcode, (UINT64)to_int64(dbl_trunc(t1f)));
				break;

			case 0x9: // movr
				m_icount -= 5;
				t1f = get_1_rif(opcode);
				set_rif(opcode, t1f);
				break;

			default:
				i960_fatal("I960: %x: Unhandled 6c.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x6d:
			switch((opcode >> 7) & 0xf) {
			case 0x9: // movrl
				m_icount -= 6;
				t1f = get_1_rifl(opcode);
				set_rifl(opcode, t1f);
				break;

			default:
				i960_fatal("I960: %x: Unhandled 6d.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x6e:
			switch((opcode >> 7) & 0xf) {
			case 0x1: // movre (undocumented encoding, used by Dead or Alive to save/restore fp0-fp3)
			case 0x9: // movre
				{
					UINT32 v[3];

					m_icount -= 8;

					// source: three g/l registers (multiple of 4), a floating-point register or a literal
					if(!(opcode & 0x00000800))
					{
						const int src = opcode & 0x1c;
						v[0] = m_r[src];
						v[1] = m_r[src+1];
						v[2] = m_r[src+2] & 0xffff;    // upper 16 bits of the third word are truncated
					}
					else
					{
						const int idx = opcode & 0x1f;
						if(idx < 4)
							double_to_extended(m_fp[idx], v);
						else
							double_to_extended((idx == 0x16) ? 1.0 : 0.0, v);
					}

					// destination: three g/l registers (multiple of 4) or a floating-point register
					if(!(opcode & 0x00002000))
					{
						const int dst = (opcode>>19) & 0x1c;
						m_r[dst] = v[0];
						m_r[dst+1] = v[1];
						m_r[dst+2] = v[2];
					}
					else if(!(opcode & 0x00e00000))
						m_fp[(opcode>>19) & 3] = extended_to_double(v);
					else
						i960_fatal("i960: %x: movre to literal?\n", m_PIP);
				}
				break;
			case 0x2: // cpysre
				m_icount -= 8;
				t1f = get_1_rifl(opcode);
				t2f = get_2_rifl(opcode);

				if (t2f >= 0.0)
					set_rifl(opcode, fabs(t1f));
				else
					set_rifl(opcode, -fabs(t1f));
				break;
			default:
				i960_fatal("I960: %x: Unhandled 6e.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x70:
			switch((opcode >> 7) & 0xf) {
			case 0x1: // mulo
				m_icount -= 18;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2*t1);
				break;

			case 0x8: // remo
				m_icount -= 37;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, t2%t1);
				break;

			case 0xb: // divo
				m_icount -= 37;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				if (t1 == 0)    // HACK!
					set_ri(opcode, 0);
				else
					set_ri(opcode, t2/t1);
				break;

			default:
				i960_fatal("I960: %x: Unhandled 70.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x74:
			switch((opcode >> 7) & 0xf) {
			case 0x1: // muli
				m_icount -= 18;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, ((INT32)t2)*((INT32)t1));
				break;

			case 0x8: // remi
				m_icount -= 37;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, ((INT32)t2)%((INT32)t1));
				break;

			case 0x9:{// modi
				INT32 src1, src2, dst;
				m_icount -= 37;
				src1 = (INT32)get_1_ri(opcode);
				src2 = (INT32)get_2_ri(opcode);
				dst = src2 - ((src2/src1)*src1);
				if(((src1 ^ src2) < 0) && (dst != 0))   // operands of opposite sign (the product would overflow)
					dst += src1;
				set_ri(opcode, dst);
				break;
			}

			case 0xb: // divi
				m_icount -= 37;
				t1 = get_1_ri(opcode);
				t2 = get_2_ri(opcode);
				set_ri(opcode, ((INT32)t2)/((INT32)t1));
				break;

			default:
				i960_fatal("I960: %x: Unhandled 74.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x78:
			switch((opcode >> 7) & 0xf) {
			case 0xb: // divr
				m_icount -= 35;
				t1f = get_1_rif(opcode);
				t2f = get_2_rif(opcode);
				set_rif(opcode, t2f/t1f);
				break;

			case 0xc: // mulr
				m_icount -= 18;
				t1f = get_1_rif(opcode);
				t2f = get_2_rif(opcode);
				set_rif(opcode, t2f*t1f);
				break;

			case 0xd: // subr
				m_icount -= 10;
				t1f = get_1_rif(opcode);
				t2f = get_2_rif(opcode);
				set_rif(opcode, t2f-t1f);
				break;

			case 0xf: // addr
				m_icount -= 10;
				t1f = get_1_rif(opcode);
				t2f = get_2_rif(opcode);
				set_rif(opcode, t2f+t1f);
				break;

			default:
				i960_fatal("I960: %x: Unhandled 78.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x79:
			switch((opcode >> 7) & 0xf) {
			case 0xb: // divrl
				m_icount -= 77;
				t1f = get_1_rifl(opcode);
				t2f = get_2_rifl(opcode);
				set_rifl(opcode, t2f/t1f);
				break;

			case 0xc: // mulrl
				m_icount -= 36;
				t1f = get_1_rifl(opcode);
				t2f = get_2_rifl(opcode);
				set_rifl(opcode, t2f*t1f);
				break;

			case 0xd: // subrl
				m_icount -= 13;
				t1f = get_1_rifl(opcode);
				t2f = get_2_rifl(opcode);
				set_rifl(opcode, t2f-t1f);
				break;

			case 0xf: // addrl
				m_icount -= 13;
				t1f = get_1_rifl(opcode);
				t2f = get_2_rifl(opcode);
				set_rifl(opcode, t2f+t1f);
				break;

			default:
				i960_fatal("I960: %x: Unhandled 79.%x\n", m_PIP, (opcode >> 7) & 0xf);
			}
			break;

		case 0x80: { // ldob
			m_icount -= 4;
			UINT8 v = program_read_byte(get_ea(opcode));
			if(!m_stalled)
				m_r[(opcode>>19)&0x1f] = v;
			break;
		}

		case 0x82: // stob
			m_icount -= 2;
			program_write_byte(get_ea(opcode), m_r[(opcode>>19)&0x1f]);
			break;

		case 0x84: // bx
			m_icount -= 3;
			m_IP = get_ea(opcode);
			break;

		case 0x85: // balx
			m_icount -= 5;
			t1 = get_ea(opcode);
			m_r[(opcode>>19)&0x1f] = m_IP;
			m_IP = t1;
			break;

		case 0x86: // callx
			t1 = get_ea(opcode);
			do_call(t1, 0, m_r[I960_SP]);
			break;

		case 0x88: { // ldos
			m_icount -= 4;
			UINT16 v = i960_read_word_unaligned(get_ea(opcode));
			if(!m_stalled)
				m_r[(opcode>>19)&0x1f] = v;
			break;
		}

		case 0x8a: // stos
			m_icount -= 2;
			i960_write_word_unaligned(get_ea(opcode), m_r[(opcode>>19)&0x1f]);
			break;

		case 0x8c: // lda
			m_icount--;
			m_r[(opcode>>19)&0x1f] = get_ea(opcode);
			break;

		case 0x90: { // ld
			m_icount -= 4;
			UINT32 v = i960_read_dword_unaligned(get_ea(opcode));
			if(!m_stalled)
				m_r[(opcode>>19)&0x1f] = v;
			break;
		}

		case 0x92: // st
			m_icount -= 2;
			i960_write_dword_unaligned(get_ea(opcode), m_r[(opcode>>19)&0x1f]);
			break;

		case 0x98:{// ldl
			int i;
			m_icount -= 5;
			t1 = get_ea(opcode);
			t2 = (opcode>>19)&0x1e;
			for(i=0; i<2; i++) {
				UINT32 v = i960_read_dword_unaligned(t1);
				if(m_stalled)
				{
					burst_stall_save(t1,t2,i,2,false);
					return;
				}
				m_r[t2+i] = v;
				if(is_burst(t1))
					t1 += 4;
			}
			break;
		}

		case 0x9a:{// stl
			int i;
			m_icount -= 3;
			t1 = get_ea(opcode);
			t2 = (opcode>>19)&0x1e;
			for(i=0; i<2; i++) {
				i960_write_dword_unaligned(t1, m_r[t2+i]);
				if(m_stalled)
				{
					burst_stall_save(t1,t2,i,2,true);
					return;
				}
				if(is_burst(t1))
					t1 += 4;
			}
			break;
		}

		case 0xa0:{// ldt
			int i;
			m_icount -= 6;
			t1 = get_ea(opcode);
			t2 = (opcode>>19)&0x1c;
			for(i=0; i<3; i++) {
				UINT32 v = i960_read_dword_unaligned(t1);
				if(m_stalled)
				{
					burst_stall_save(t1,t2,i,3,false);
					return;
				}
				m_r[t2+i] = v;
				if(is_burst(t1))
					t1 += 4;
			}
			break;
		}

		case 0xa2:{// stt
			int i;
			m_icount -= 4;
			t1 = get_ea(opcode);
			t2 = (opcode>>19)&0x1c;
			for(i=0; i<3; i++) {
				i960_write_dword_unaligned(t1, m_r[t2+i]);
				if(m_stalled)
				{
					burst_stall_save(t1,t2,i,3,true);
					return;
				}
				if(is_burst(t1))
					t1 += 4;
			}
			break;
		}

		case 0xb0:{// ldq
			int i;
			m_icount -= 7;
			t1 = get_ea(opcode);
			t2 = (opcode>>19)&0x1c;
			for(i=0; i<4; i++) {
				UINT32 v = i960_read_dword_unaligned(t1);
				if(m_stalled)
				{
					burst_stall_save(t1,t2,i,4,false);
					return;
				}
				m_r[t2+i] = v;
				if(is_burst(t1))
					t1 += 4;
			}
			break;
		}

		case 0xb2:{// stq
			int i;
			m_icount -= 5;
			t1 = get_ea(opcode);
			t2 = (opcode>>19)&0x1c;
			for(i=0; i<4; i++) {
				i960_write_dword_unaligned(t1, m_r[t2+i]);
				if(m_stalled)
				{
					burst_stall_save(t1,t2,i,4,true);
					return;
				}
				if(is_burst(t1))
					t1 += 4;
			}
			break;
		}

		case 0xc0: { // ldib
			m_icount -= 4;
			INT8 v = program_read_byte(get_ea(opcode));
			if(!m_stalled)
				m_r[(opcode>>19)&0x1f] = v;
			break;
		}

		case 0xc2: // stib
			m_icount -= 2;
			program_write_byte(get_ea(opcode), m_r[(opcode>>19)&0x1f]);
			break;

		case 0xc8: { // ldis
			m_icount -= 4;
			INT16 v = i960_read_word_unaligned(get_ea(opcode));
			if(!m_stalled)
				m_r[(opcode>>19)&0x1f] = v;
			break;
		}

		case 0xca: // stis
			m_icount -= 2;
			i960_write_word_unaligned(get_ea(opcode), m_r[(opcode>>19)&0x1f]);
			break;

		default:
			i960_fatal("I960: %x: Unhandled %02x\n", m_PIP, opcode >> 24);
	}

}

static void execute_set_input(int irqline, int state)
{
	if ((m_irq_line_state[irqline] != 0) == (state != 0))
		return;

	m_irq_line_state[irqline] = state;

	int cpu_pri = (m_PC>>16)&0x1f;
	int vector =0;
	int priority;

	// We support the 4 external IRQ lines in "normal" mode only.
	// The i960's interrupt support is a bit more complete than that,
	// but Namco and Sega both went for the cheapest solution.

	switch (irqline)
	{
		case I960_IRQ0:
			vector = m_ICR & 0xff;
			break;

		case I960_IRQ1:
			vector = (m_ICR>>8)&0xff;
			break;

		case I960_IRQ2:
			vector = (m_ICR>>16)&0xff;
			break;

		case I960_IRQ3:
			vector = (m_ICR>>24)&0xff;
			break;
	}

	if(!vector)
	{
		i960_log("i960: interrupt line %d in IAC mode, unsupported!\n", irqline);
		return;
	}


	priority = vector / 8;

	if(state) {
		// check if we can take this "right now"
		if (((cpu_pri < priority) || (priority == 31)) && (m_immediate_irq == 0))
		{
			m_immediate_irq = 1;
			m_immediate_vector = vector;
			m_immediate_pri = priority;
		}
		else
		{
			// the lines stay asserted until acknowledged, so the interrupt is held
			// rather than posted to the table's pending bits, which may be in rom
			// (sky target): it's taken once the priority allows (check_immediate_irqs)
			m_irq_line_state[irqline] = IRQ_HELD;
		}

		// and ack it to the core now that it's queued
	}
}



// ---------------------------------------------------------------------------
// interface

// The registers in mask only count the turns (a free time counter): each is changed by one addo or
// subo of a constant, and nothing else in the loop reads or writes it, so it can't decide anything.
// The loop is straight code (moves, arithmetic, loads at fixed addresses) up to its branch back
static INT32 loop_counters_ok(UINT32 ip, UINT32 end, UINT32 mask)
{
	UINT32 counted = 0;

	for (INT32 n = 0; n < 16 && ip <= end; n++) {
		UINT32 op = program_read_dword(ip);
		UINT32 top = op >> 24;

		if (ip == end) {
			if (top >= 0x08 && top <= 0x1f) return counted == mask;		// branch on the condition codes
			if (top >= 0x30 && top <= 0x3f) {							// compare and branch
				UINT32 regs = (1 << ((op >> 14) & 0x1f));
				if (!(op & 0x2000)) regs |= (1 << ((op >> 19) & 0x1f));
				return !(regs & mask) && counted == mask;
			}
			return 0;
		}

		if (top >= 0x58 && top <= 0x5f) {
			UINT32 sub = (op >> 7) & 0xf;
			UINT32 s1 = op & 0x1f, s2 = (op >> 14) & 0x1f, d = (op >> 19) & 0x1f;
			UINT32 r1 = (op & 0x800) ? 0 : (1 << s1);
			UINT32 r2 = (op & 0x1000) ? 0 : (1 << s2);
			UINT32 rd = (op & 0x2000) ? 0 : (0x0f << d);		// up to movq

			if (top == 0x59 && (sub == 0 || sub == 2) && !(op & 0x2000) && (mask & (1 << d)) && !(counted & (1 << d))) {
				// counter += / -= constant
				if (r2 == (UINT32)(1 << d) && !(r1 & mask)) { counted |= 1 << d; ip += 4; continue; }
				if (sub == 0 && r1 == (UINT32)(1 << d) && !(r2 & mask)) { counted |= 1 << d; ip += 4; continue; }
				return 0;
			}

			if ((r1 | r2 | rd) & mask) return 0;
			ip += 4;
			continue;
		}

		if (top == 0x80 || top == 0x88 || top == 0x8c || top == 0x90 || top == 0x98 || top == 0xa0 || top == 0xb0 || top == 0xc0 || top == 0xc8) {
			// loads (and lda): a fixed address only
			UINT32 rd = 0x0f << ((op >> 19) & 0x1f);
			if (rd & mask) return 0;
			if (!(op & 0x1000)) {
				if (op & 0x2000) return 0;				// abase + offset
				ip += 4;
				continue;
			}
			UINT32 mode = (op >> 10) & 0xf;
			if (mode != 0xc) return 0;					// absolute displacement only
			ip += 8;
			continue;
		}

		return 0;
	}

	return 0;
}

// a callback after a few cycles of execution (a device answering an access with a short delay)
static void (*timer_cb)() = NULL;
static INT64 timer_at;

static void timer_fire()
{
	void (*cb)() = timer_cb;
	timer_cb = NULL;
	cb();
}

INT32 i960Run(INT32 nCycles)
{
	m_icount = nCycles;
	cycles_start = nCycles;
	end_run = 0;

	if (timer_cb) timer_fire();

	// delay checking irqs if we are in burst stall mode
	if (!m_stall_state.burst_mode)
		check_immediate_irqs();

	loop_armed = 0;		// memory may have changed since the last run

	while (m_icount > 0 && !end_run) {
		m_PIP = m_IP;

		UINT32 opcode = fetch_dword(m_IP);
		m_IP += 4;

		m_stalled = false;

		if (m_stall_state.burst_mode)
			execute_burst_stall_op(opcode);
		else
			execute_op(opcode);

		// a stalled access (fifo empty / full) gives up the rest of the slice
		if (m_stalled) m_icount = 0;

		if (timer_cb && total_cycles + (cycles_start - m_icount) >= timer_at) timer_fire();

		// an irq raised by this instruction (e.g. an irq enable write) is taken before the next one,
		// not at the start of the next run, which could fall in a section where the game masked it
		if (m_immediate_irq && !m_stall_state.burst_mode) check_immediate_irqs();

		// a polling loop: nothing changes until something outside the i960 does, between runs.
		// Its whole turns are skipped, the end of the run is executed (same timing)
		if (m_IP < m_PIP && m_icount > 0 && !m_stall_state.burst_mode && !timer_cb) {
			INT32 valid = 0;
			if (loop_armed && !loop_dirty && m_IP == loop_ip && m_AC == loop_ac && m_PC == loop_pc && !memcmp(m_fp, loop_fp, sizeof(m_fp))) {
				INT32 turn = loop_icount - m_icount;
				UINT32 mask = 0, same = 1;
				for (INT32 i = 0; i < 0x20; i++) {
					UINT32 d = m_r[i] - loop_r[i];
					if (d) mask |= 1 << i;
					if (d != loop_delta[i]) same = 0;
					loop_delta[i] = d;
				}

				if (turn > 0 && (mask == 0 || (loop_delta_valid && same && mask == loop_delta_mask && loop_counters_ok(m_IP, m_PIP, mask)))) {
					INT32 turns = m_icount / turn;
					m_icount -= turns * turn;
					for (INT32 i = 0; i < 0x20; i++) m_r[i] += loop_delta[i] * turns;
				}
				loop_delta_mask = mask;
				valid = 1;
			}
			loop_delta_valid = valid;
			loop_armed = 1;
			loop_dirty = 0;
			loop_icount = m_icount;
			loop_ip = m_IP;
			loop_ac = m_AC;
			loop_pc = m_PC;
			memcpy(loop_r, m_r, sizeof(m_r));
			memcpy(loop_fp, m_fp, sizeof(m_fp));
		}
	}

	INT32 ran = cycles_start - m_icount;
	total_cycles += ran;
	cycles_start = m_icount = 0;

	// not kept across runs (nor in savestates): it's due a few cycles from now anyway
	if (timer_cb) timer_fire();

	return ran;
}

void i960SetTimer(INT32 nCycles, void (*cb)())
{
	timer_cb = cb;
	timer_at = total_cycles + (cycles_start - m_icount) + nCycles;
}

void i960ReadIsStable()
{
	loop_read_stable = 1;
}

void i960RunEnd()
{
	end_run = 1;
}

// a handler waiting on another chip (a fifo) spends that time
void i960BurnCycles(INT32 nCycles)
{
	m_icount -= nCycles;
}

INT32 i960Idle(INT32 nCycles)
{
	total_cycles += nCycles;
	return nCycles;
}

INT32 i960TotalCycles()
{
	return total_cycles + (cycles_start - m_icount);
}

void i960NewFrame()
{
	total_cycles = 0;
}

// called from a memory handler: the access is retried when the core runs again
void i960Stall()
{
	m_stalled = true;
	m_IP = m_PIP;
}

void i960SetIRQLine(INT32 nLine, INT32 nState)
{
	if (nLine < 0 || nLine > 3) return;
	execute_set_input(nLine, nState ? 1 : 0);
}

UINT32 i960GetPC()
{
	return m_PIP;
}

void i960Reset()
{
	m_SAT  = program_read_dword(0);
	m_PRCB = program_read_dword(4);
	m_int_tab = program_read_dword(m_PRCB + 20);
	m_int_sp  = program_read_dword(m_PRCB + 24);
	m_IP   = program_read_dword(12);
	m_PC   = 0x001f2002;
	m_AC   = 0;
	m_ICR  = 0xff000000;
	m_immediate_irq = 0;
	m_immediate_vector = 0;
	m_immediate_pri = 0;

	memset(m_r, 0, sizeof(m_r));
	memset(m_rcache, 0, sizeof(m_rcache));
	memset(m_rcache_frame_addr, 0, sizeof(m_rcache_frame_addr));
	memset(m_fp, 0, sizeof(m_fp));
	memset(m_irq_line_state, 0, sizeof(m_irq_line_state));

	m_r[I960_FP] = program_read_dword(m_PRCB+24);
	m_r[I960_SP] = m_r[I960_FP] + 64;
	m_rcache_pos = 0;
	m_PIP = 0;

	memset(&m_stall_state, 0, sizeof(m_stall_state));
	m_stalled = false;
	timer_cb = NULL;
}

void i960Init()
{
	mem_read = (UINT8**)BurnMalloc(PAGE_COUNT * sizeof(UINT8*));
	mem_write = (UINT8**)BurnMalloc(PAGE_COUNT * sizeof(UINT8*));
	page_burst = (UINT8*)BurnMalloc(PAGE_COUNT);
	memset(mem_read, 0, PAGE_COUNT * sizeof(UINT8*));
	memset(mem_write, 0, PAGE_COUNT * sizeof(UINT8*));
	memset(page_burst, 0, PAGE_COUNT);

	read_byte_handler = NULL;
	read_word_handler = NULL;
	read_dword_handler = NULL;
	write_byte_handler = NULL;
	write_word_handler = NULL;
	write_dword_handler = NULL;

	total_cycles = 0;
	is_open = 0;

	CpuCheatRegister(0, &i960Config);
}

void i960Exit()
{
	BurnFree(mem_read);
	BurnFree(mem_write);
	BurnFree(page_burst);
}

void i960Open(INT32)
{
	is_open = 1;
}

void i960Close()
{
	is_open = 0;
}

INT32 i960GetActive()
{
	return is_open ? 0 : -1;
}

// ptr covers start-end; pages must be 4KB aligned
void i960MapMemory(UINT8 *ptr, UINT32 start, UINT32 end, INT32 flags)
{
	for (UINT64 a = start & ~((1 << PAGE_SHIFT) - 1); a <= end && a < 0x20000000; a += (1 << PAGE_SHIFT)) {
		UINT8 *p = ptr ? (ptr + (a - start)) : NULL;
		if (flags & MAP_READ) mem_read[a >> PAGE_SHIFT] = p;
		if (flags & MAP_WRITE) mem_write[a >> PAGE_SHIFT] = p;
		page_burst[a >> PAGE_SHIFT] = p ? 1 : page_burst[a >> PAGE_SHIFT];
	}
}

void i960SetBurst(UINT32 start, UINT32 end, INT32 burst)
{
	for (UINT64 a = start & ~((1 << PAGE_SHIFT) - 1); a <= end && a < 0x20000000; a += (1 << PAGE_SHIFT))
		page_burst[a >> PAGE_SHIFT] = burst ? 1 : 0;
}

void i960SetReadByteHandler(UINT8 (*h)(UINT32)) { read_byte_handler = h; }
void i960SetReadWordHandler(UINT16 (*h)(UINT32)) { read_word_handler = h; }
void i960SetReadDwordHandler(UINT32 (*h)(UINT32)) { read_dword_handler = h; }
void i960SetWriteByteHandler(void (*h)(UINT32, UINT8)) { write_byte_handler = h; }
void i960SetWriteWordHandler(void (*h)(UINT32, UINT16)) { write_word_handler = h; }
void i960SetWriteDwordHandler(void (*h)(UINT32, UINT32)) { write_dword_handler = h; }

INT32 i960Scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		SCAN_VAR(m_stall_state);
		SCAN_VAR(m_stalled);
		SCAN_VAR(m_r);
		SCAN_VAR(m_rcache);
		SCAN_VAR(m_rcache_frame_addr);
		SCAN_VAR(m_rcache_pos);
		SCAN_VAR(m_fp);
		SCAN_VAR(m_SAT);
		SCAN_VAR(m_PRCB);
		SCAN_VAR(m_int_tab);
		SCAN_VAR(m_int_sp);
		SCAN_VAR(m_PC);
		SCAN_VAR(m_AC);
		SCAN_VAR(m_IP);
		SCAN_VAR(m_PIP);
		SCAN_VAR(m_ICR);
		SCAN_VAR(m_immediate_irq);
		SCAN_VAR(m_immediate_vector);
		SCAN_VAR(m_immediate_pri);
		SCAN_VAR(m_irq_line_state);
		SCAN_VAR(total_cycles);
	}

	return 0;
}

static UINT8 i960CheatRead(UINT32 a)
{
	return program_read_byte(a);
}

static void i960CheatWrite(UINT32 a, UINT8 d)
{
	program_write_byte(a, d);
}

static void i960SetIRQLineCheat(INT32, INT32 line, INT32 state)
{
	i960SetIRQLine(line, state);
}

static INT32 i960RunCheat(INT32 n) { return i960Run(n); }

cpu_core_config i960Config =
{
	"i960",
	i960Open,
	i960Close,
	i960CheatRead,
	i960CheatWrite,
	i960GetActive,
	i960TotalCycles,
	i960NewFrame,
	i960Idle,
	i960SetIRQLineCheat,
	i960RunCheat,
	i960RunEnd,
	i960Reset,
	i960Scan,
	i960Exit,
	0x100000000ULL,
	0
};
