// license:BSD-3-Clause
// copyright-holders:Aaron Giles
/***************************************************************************

    TMS320C3x family 32-bit floating point DSP emulator

    FBNeo port dec '26

    Differences from MAME:
    - one instance
    - the microcomputer/boot loader mode is HLE (rom not req'd)

***************************************************************************/

#include "burnint.h"
#include "tms32031_intf.h"
#include <math.h>
#include <stdint.h>
#include <stdarg.h>
#include <stddef.h>

#define TMS320C3X_LOG_OPCODE_USAGE	0

#if defined(_MSC_VER)
#define TMS_FORCEINLINE __forceinline
#elif defined(__GNUC__)
#define TMS_FORCEINLINE inline __attribute__((always_inline))
#else
#define TMS_FORCEINLINE inline
#endif

//**************************************************************************
//  COMPATIBILITY
//**************************************************************************

#ifdef LSB_FIRST
#define TMS_BYTE_XOR_BE(a)	((a) ^ 1)
#else
#define TMS_BYTE_XOR_BE(a)	(a)
#endif

#ifndef ASSERT_LINE
#define ASSERT_LINE	1
#endif
#ifndef CLEAR_LINE
#define CLEAR_LINE	0
#endif

static inline int tms_clz(uint32_t v)
{
	if (v == 0) return 32;
#if defined(__GNUC__) || defined(__clang__)
	return __builtin_clz(v);
#elif defined(_MSC_VER)
	unsigned long idx;
	_BitScanReverse(&idx, v);
	return 31 - (int)idx;
#else
	int n = 0;
	while ((v & 0x80000000) == 0) { v <<= 1; n++; }
	return n;
#endif
}

static inline int tms_clo(uint32_t v)
{
	return tms_clz(~v);
}

static inline int32_t tms_sext(uint32_t v, int bits)
{
	return (int32_t)(v << (32 - bits)) >> (32 - bits);
}

static inline int64_t tms_mul_32x32(int32_t a, int32_t b)
{
	return (int64_t)a * (int64_t)b;
}

template <typename T> static inline T tms_clamp(T v, T lo, T hi)
{
	return (v < lo) ? lo : ((v > hi) ? hi : v);
}

#define TMS_PAGE_SHIFT	10
#define TMS_PAGE_SIZE	(1 << TMS_PAGE_SHIFT)
#define TMS_PAGE_MASK	(TMS_PAGE_SIZE - 1)
#define TMS_PAGE_COUNT	(1 << (24 - TMS_PAGE_SHIFT))

static UINT32 **tms_read_map = NULL;
static UINT32 **tms_write_map = NULL;
static UINT32 *tms_low_read[0x1000 >> TMS_PAGE_SHIFT];	// what's mapped below 0x1000 (hidden by the boot rom in mcbl mode)
static void tms_update_low_pages();
static UINT32 tms_fetch_page = ~0;		// opcode fetch: the last page fetched from (directly mapped), ~0 = none
static UINT32 *tms_fetch_ptr = NULL;
static UINT32 (*tms_read_handler)(UINT32) = NULL;
static void (*tms_write_handler)(UINT32, UINT32) = NULL;
static UINT32 (*tms_periph_read)(UINT32) = NULL;
static void (*tms_periph_write)(UINT32, UINT32) = NULL;
static void (*tms_iack_handler)(UINT32, INT32) = NULL;
static void (*tms_xf_handler)(INT32, INT32) = NULL;

//**************************************************************************
//  CONSTANTS
//**************************************************************************

// indexes into the register file
enum
{
	TMR_R0 = 0,
	TMR_R1,
	TMR_R2,
	TMR_R3,
	TMR_R4,
	TMR_R5,
	TMR_R6,
	TMR_R7,
	TMR_AR0,
	TMR_AR1,
	TMR_AR2,
	TMR_AR3,
	TMR_AR4,
	TMR_AR5,
	TMR_AR6,
	TMR_AR7,
	TMR_DP,
	TMR_IR0,
	TMR_IR1,
	TMR_BK,
	TMR_SP,
	TMR_ST,
	TMR_IE,
	TMR_IF,
	TMR_IOF,
	TMR_RS,
	TMR_RE,
	TMR_RC,
	TMR_R8,     // 3204x only
	TMR_R9,     // 3204x only
	TMR_R10,    // 3204x only
	TMR_R11,    // 3204x only
	TMR_TEMP1,  // used by the interpreter
	TMR_TEMP2,  // used by the interpreter
	TMR_TEMP3   // used by the interpreter
};

// flags
const int CFLAG     = 0x0001;
const int VFLAG     = 0x0002;
const int ZFLAG     = 0x0004;
const int NFLAG     = 0x0008;
const int UFFLAG    = 0x0010;
const int LVFLAG    = 0x0020;
const int LUFFLAG   = 0x0040;
const int OVMFLAG   = 0x0080;
const int RMFLAG    = 0x0100;
const int GIEFLAG   = 0x2000;

#define IREG(rnum)  (m_r[rnum].i32[0])

//**************************************************************************
//  CORE CLASS
//**************************************************************************

class tms320c3x_device
{
public:
	struct tmsreg
	{
		tmsreg() { i32[0] = i32[1] = 0; }
		tmsreg(double value) { from_double(value); }
		tmsreg(int32_t mantissa, int8_t exponent) { set_mantissa(mantissa); set_exponent(exponent); }

		uint32_t integer() const { return i32[0]; }
		int32_t mantissa() const { return i32[0]; }
		int8_t exponent() const { return i32[1]; }
		void set_mantissa(int32_t man) { i32[0] = man; }
		void set_exponent(int8_t exp) { i32[1] = exp; }

		float as_float() const;
		double as_double() const;
		void from_double(double);

		uint32_t i32[2];
	};

	enum
	{
		CHIP_TYPE_TMS320C30,
		CHIP_TYPE_TMS320C31,
		CHIP_TYPE_TMS320C32
	};

	union int_double
	{
		double d;
		float f[2];
		uint32_t i[2];
	};

	// --- state (scanned) ---
	uint32_t            m_pc;
	tmsreg              m_r[36];
	uint32_t            m_bkmask;
	uint32_t            m_primary_bus_control;
	uint16_t            m_irq_state;
	bool                m_delayed;
	bool                m_irq_pending;
	bool                m_is_idling;
	bool                m_mcbl_mode;
	bool                m_hold_state;
	bool                m_is_lopower;
	bool                m_in_reset;
	int                 m_icount;
	int                 m_cycles_to_run;
	int                 m_end_run;
	int64_t             m_total_cycles;
	// --- end of state ---

	uint32_t            m_chip_type;

	tms320c3x_device() : m_chip_type(CHIP_TYPE_TMS320C31) { }

	void device_reset();
	void boot_loader(uint32_t offset);
	int execute_run_cycles(int cycles);
	void execute_set_input(int inputnum, int state);

	// helpers in place of the MAME device interfaces
	bool debugger_enabled() const { return false; }
	void debugger_instruction_hook(uint32_t) { }
	void logerror(const char *, ...) { }
	void fatalerror(const char *, ...)
	{
		bprintf(PRINT_ERROR, _T("tms32031: unimplemented opcode at %06x\n"), m_pc - 1);
	}
	void m_xf0_cb(uint32_t, int state) { if (tms_xf_handler) tms_xf_handler(0, state); }
	void m_xf1_cb(uint32_t, int state) { if (tms_xf_handler) tms_xf_handler(1, state); }
	void m_iack_cb(uint32_t addr, int state) { if (tms_iack_handler) tms_iack_handler(addr, state); }

	// memory helpers
	uint32_t ROPCODE(uint32_t pc);
	uint32_t RMEM(uint32_t addr);
	void WMEM(uint32_t addr, uint32_t data);

	// internal peripheral device handlers
	uint32_t primary_bus_control_r() { return m_primary_bus_control; }
	void primary_bus_control_w(uint32_t data);

	enum primary_bus_control_mask
	{
		HOLDST = 0x00000001, // hold status
		NOHOLD = 0x00000002, // external hold disable
		HIZ    = 0x00000004, // internal hold
		SWW    = 0x00000018, // software wait mode
		WTCNT  = 0x000000e0, // software wait count
		BNKCMP = 0x00001f00, // bank compare
		WMASK  = 0x00001ffe
	};

	// misc helpers
	void check_irqs();
	void execute_one();
	void update_special(int dreg);
	void burn_cycle(int cycle);
	bool condition(int which);

	// floating point helpers
	void int2float(tmsreg &srcdst);
	void float2int(tmsreg &srcdst, bool setflags);
	void negf(tmsreg &dst, tmsreg &src);
	void addf(tmsreg &dst, tmsreg &src1, tmsreg &src2);
	void subf(tmsreg &dst, tmsreg &src1, tmsreg &src2);
	void mpyf(tmsreg &dst, tmsreg &src1, tmsreg &src2);
	void norm(tmsreg &dst, tmsreg &src);

	// addressing modes and instructions
	uint32_t mod00_d(uint32_t op, uint8_t ar);
	uint32_t mod01_d(uint32_t op, uint8_t ar);
	uint32_t mod02_d(uint32_t op, uint8_t ar);
	uint32_t mod03_d(uint32_t op, uint8_t ar);
	uint32_t mod04_d(uint32_t op, uint8_t ar);
	uint32_t mod05_d(uint32_t op, uint8_t ar);
	uint32_t mod06_d(uint32_t op, uint8_t ar);
	uint32_t mod07_d(uint32_t op, uint8_t ar);
	uint32_t mod00_1(uint32_t op, uint8_t ar);
	uint32_t mod01_1(uint32_t op, uint8_t ar);
	uint32_t mod02_1(uint32_t op, uint8_t ar);
	uint32_t mod03_1(uint32_t op, uint8_t ar);
	uint32_t mod04_1(uint32_t op, uint8_t ar);
	uint32_t mod05_1(uint32_t op, uint8_t ar);
	uint32_t mod06_1(uint32_t op, uint8_t ar);
	uint32_t mod07_1(uint32_t op, uint8_t ar);
	uint32_t mod08(uint32_t op, uint8_t ar);
	uint32_t mod09(uint32_t op, uint8_t ar);
	uint32_t mod0a(uint32_t op, uint8_t ar);
	uint32_t mod0b(uint32_t op, uint8_t ar);
	uint32_t mod0c(uint32_t op, uint8_t ar);
	uint32_t mod0d(uint32_t op, uint8_t ar);
	uint32_t mod0e(uint32_t op, uint8_t ar);
	uint32_t mod0f(uint32_t op, uint8_t ar);
	uint32_t mod10(uint32_t op, uint8_t ar);
	uint32_t mod11(uint32_t op, uint8_t ar);
	uint32_t mod12(uint32_t op, uint8_t ar);
	uint32_t mod13(uint32_t op, uint8_t ar);
	uint32_t mod14(uint32_t op, uint8_t ar);
	uint32_t mod15(uint32_t op, uint8_t ar);
	uint32_t mod16(uint32_t op, uint8_t ar);
	uint32_t mod17(uint32_t op, uint8_t ar);
	uint32_t mod18(uint32_t op, uint8_t ar);
	uint32_t mod19(uint32_t op, uint8_t ar);
	uint32_t modillegal(uint32_t op, uint8_t ar);
	uint32_t mod00_1_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod01_1_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod02_1_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod03_1_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod04_1_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod05_1_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod06_1_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod07_1_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod08_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod09_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod0a_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod0b_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod0c_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod0d_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod0e_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod0f_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod10_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod11_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod12_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod13_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod14_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod15_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod16_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod17_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod18_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t mod19_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	uint32_t modillegal_def(uint32_t op, uint8_t ar, uint32_t *&defptrptr);
	void illegal(uint32_t op);
	void unimplemented(uint32_t op);
	void absf_reg(uint32_t op);
	void absf_dir(uint32_t op);
	void absf_ind(uint32_t op);
	void absf_imm(uint32_t op);
	void absi_reg(uint32_t op);
	void absi_dir(uint32_t op);
	void absi_ind(uint32_t op);
	void absi_imm(uint32_t op);
	void addc_reg(uint32_t op);
	void addc_dir(uint32_t op);
	void addc_ind(uint32_t op);
	void addc_imm(uint32_t op);
	void addf_reg(uint32_t op);
	void addf_dir(uint32_t op);
	void addf_ind(uint32_t op);
	void addf_imm(uint32_t op);
	void addi_reg(uint32_t op);
	void addi_dir(uint32_t op);
	void addi_ind(uint32_t op);
	void addi_imm(uint32_t op);
	void and_reg(uint32_t op);
	void and_dir(uint32_t op);
	void and_ind(uint32_t op);
	void and_imm(uint32_t op);
	void andn_reg(uint32_t op);
	void andn_dir(uint32_t op);
	void andn_ind(uint32_t op);
	void andn_imm(uint32_t op);
	void ash_reg(uint32_t op);
	void ash_dir(uint32_t op);
	void ash_ind(uint32_t op);
	void ash_imm(uint32_t op);
	void cmpf_reg(uint32_t op);
	void cmpf_dir(uint32_t op);
	void cmpf_ind(uint32_t op);
	void cmpf_imm(uint32_t op);
	void cmpi_reg(uint32_t op);
	void cmpi_dir(uint32_t op);
	void cmpi_ind(uint32_t op);
	void cmpi_imm(uint32_t op);
	void fix_reg(uint32_t op);
	void fix_dir(uint32_t op);
	void fix_ind(uint32_t op);
	void fix_imm(uint32_t op);
	void float_reg(uint32_t op);
	void float_dir(uint32_t op);
	void float_ind(uint32_t op);
	void float_imm(uint32_t op);
	void idle(uint32_t op);
	void lde_reg(uint32_t op);
	void lde_dir(uint32_t op);
	void lde_ind(uint32_t op);
	void lde_imm(uint32_t op);
	void ldf_reg(uint32_t op);
	void ldf_dir(uint32_t op);
	void ldf_ind(uint32_t op);
	void ldf_imm(uint32_t op);
	void ldfi_dir(uint32_t op);
	void ldfi_ind(uint32_t op);
	void ldi_reg(uint32_t op);
	void ldi_dir(uint32_t op);
	void ldi_ind(uint32_t op);
	void ldi_imm(uint32_t op);
	void ldii_dir(uint32_t op);
	void ldii_ind(uint32_t op);
	void ldm_reg(uint32_t op);
	void ldm_dir(uint32_t op);
	void ldm_ind(uint32_t op);
	void ldm_imm(uint32_t op);
	void lsh_reg(uint32_t op);
	void lsh_dir(uint32_t op);
	void lsh_ind(uint32_t op);
	void lsh_imm(uint32_t op);
	void mpyf_reg(uint32_t op);
	void mpyf_dir(uint32_t op);
	void mpyf_ind(uint32_t op);
	void mpyf_imm(uint32_t op);
	void mpyi_reg(uint32_t op);
	void mpyi_dir(uint32_t op);
	void mpyi_ind(uint32_t op);
	void mpyi_imm(uint32_t op);
	void negb_reg(uint32_t op);
	void negb_dir(uint32_t op);
	void negb_ind(uint32_t op);
	void negb_imm(uint32_t op);
	void negf_reg(uint32_t op);
	void negf_dir(uint32_t op);
	void negf_ind(uint32_t op);
	void negf_imm(uint32_t op);
	void negi_reg(uint32_t op);
	void negi_dir(uint32_t op);
	void negi_ind(uint32_t op);
	void negi_imm(uint32_t op);
	void nop_reg(uint32_t op);
	void nop_ind(uint32_t op);
	void norm_reg(uint32_t op);
	void norm_dir(uint32_t op);
	void norm_ind(uint32_t op);
	void norm_imm(uint32_t op);
	void not_reg(uint32_t op);
	void not_dir(uint32_t op);
	void not_ind(uint32_t op);
	void not_imm(uint32_t op);
	void pop(uint32_t op);
	void popf(uint32_t op);
	void push(uint32_t op);
	void pushf(uint32_t op);
	void or_reg(uint32_t op);
	void or_dir(uint32_t op);
	void or_ind(uint32_t op);
	void or_imm(uint32_t op);
	void maxspeed(uint32_t op);
	void rnd_reg(uint32_t op);
	void rnd_dir(uint32_t op);
	void rnd_ind(uint32_t op);
	void rnd_imm(uint32_t op);
	void rol(uint32_t op);
	void rolc(uint32_t op);
	void ror(uint32_t op);
	void rorc(uint32_t op);
	void rpts_reg(uint32_t op);
	void rpts_dir(uint32_t op);
	void rpts_ind(uint32_t op);
	void rpts_imm(uint32_t op);
	void stf_dir(uint32_t op);
	void stf_ind(uint32_t op);
	void stfi_dir(uint32_t op);
	void stfi_ind(uint32_t op);
	void sti_dir(uint32_t op);
	void sti_ind(uint32_t op);
	void stii_dir(uint32_t op);
	void stii_ind(uint32_t op);
	void sigi(uint32_t op);
	void subb_reg(uint32_t op);
	void subb_dir(uint32_t op);
	void subb_ind(uint32_t op);
	void subb_imm(uint32_t op);
	void subc_reg(uint32_t op);
	void subc_dir(uint32_t op);
	void subc_ind(uint32_t op);
	void subc_imm(uint32_t op);
	void subf_reg(uint32_t op);
	void subf_dir(uint32_t op);
	void subf_ind(uint32_t op);
	void subf_imm(uint32_t op);
	void subi_reg(uint32_t op);
	void subi_dir(uint32_t op);
	void subi_ind(uint32_t op);
	void subi_imm(uint32_t op);
	void subrb_reg(uint32_t op);
	void subrb_dir(uint32_t op);
	void subrb_ind(uint32_t op);
	void subrb_imm(uint32_t op);
	void subrf_reg(uint32_t op);
	void subrf_dir(uint32_t op);
	void subrf_ind(uint32_t op);
	void subrf_imm(uint32_t op);
	void subri_reg(uint32_t op);
	void subri_dir(uint32_t op);
	void subri_ind(uint32_t op);
	void subri_imm(uint32_t op);
	void tstb_reg(uint32_t op);
	void tstb_dir(uint32_t op);
	void tstb_ind(uint32_t op);
	void tstb_imm(uint32_t op);
	void xor_reg(uint32_t op);
	void xor_dir(uint32_t op);
	void xor_ind(uint32_t op);
	void xor_imm(uint32_t op);
	void iack_dir(uint32_t op);
	void iack_ind(uint32_t op);
	void addc3_regreg(uint32_t op);
	void addc3_indreg(uint32_t op);
	void addc3_regind(uint32_t op);
	void addc3_indind(uint32_t op);
	void addf3_regreg(uint32_t op);
	void addf3_indreg(uint32_t op);
	void addf3_regind(uint32_t op);
	void addf3_indind(uint32_t op);
	void addi3_regreg(uint32_t op);
	void addi3_indreg(uint32_t op);
	void addi3_regind(uint32_t op);
	void addi3_indind(uint32_t op);
	void and3_regreg(uint32_t op);
	void and3_indreg(uint32_t op);
	void and3_regind(uint32_t op);
	void and3_indind(uint32_t op);
	void andn3_regreg(uint32_t op);
	void andn3_indreg(uint32_t op);
	void andn3_regind(uint32_t op);
	void andn3_indind(uint32_t op);
	void ash3_regreg(uint32_t op);
	void ash3_indreg(uint32_t op);
	void ash3_regind(uint32_t op);
	void ash3_indind(uint32_t op);
	void cmpf3_regreg(uint32_t op);
	void cmpf3_indreg(uint32_t op);
	void cmpf3_regind(uint32_t op);
	void cmpf3_indind(uint32_t op);
	void cmpi3_regreg(uint32_t op);
	void cmpi3_indreg(uint32_t op);
	void cmpi3_regind(uint32_t op);
	void cmpi3_indind(uint32_t op);
	void lsh3_regreg(uint32_t op);
	void lsh3_indreg(uint32_t op);
	void lsh3_regind(uint32_t op);
	void lsh3_indind(uint32_t op);
	void mpyf3_regreg(uint32_t op);
	void mpyf3_indreg(uint32_t op);
	void mpyf3_regind(uint32_t op);
	void mpyf3_indind(uint32_t op);
	void mpyi3_regreg(uint32_t op);
	void mpyi3_indreg(uint32_t op);
	void mpyi3_regind(uint32_t op);
	void mpyi3_indind(uint32_t op);
	void or3_regreg(uint32_t op);
	void or3_indreg(uint32_t op);
	void or3_regind(uint32_t op);
	void or3_indind(uint32_t op);
	void subb3_regreg(uint32_t op);
	void subb3_indreg(uint32_t op);
	void subb3_regind(uint32_t op);
	void subb3_indind(uint32_t op);
	void subf3_regreg(uint32_t op);
	void subf3_indreg(uint32_t op);
	void subf3_regind(uint32_t op);
	void subf3_indind(uint32_t op);
	void subi3_regreg(uint32_t op);
	void subi3_indreg(uint32_t op);
	void subi3_regind(uint32_t op);
	void subi3_indind(uint32_t op);
	void tstb3_regreg(uint32_t op);
	void tstb3_indreg(uint32_t op);
	void tstb3_regind(uint32_t op);
	void tstb3_indind(uint32_t op);
	void xor3_regreg(uint32_t op);
	void xor3_indreg(uint32_t op);
	void xor3_regind(uint32_t op);
	void xor3_indind(uint32_t op);
	void ldfu_reg(uint32_t op);
	void ldfu_dir(uint32_t op);
	void ldfu_ind(uint32_t op);
	void ldfu_imm(uint32_t op);
	void ldflo_reg(uint32_t op);
	void ldflo_dir(uint32_t op);
	void ldflo_ind(uint32_t op);
	void ldflo_imm(uint32_t op);
	void ldfls_reg(uint32_t op);
	void ldfls_dir(uint32_t op);
	void ldfls_ind(uint32_t op);
	void ldfls_imm(uint32_t op);
	void ldfhi_reg(uint32_t op);
	void ldfhi_dir(uint32_t op);
	void ldfhi_ind(uint32_t op);
	void ldfhi_imm(uint32_t op);
	void ldfhs_reg(uint32_t op);
	void ldfhs_dir(uint32_t op);
	void ldfhs_ind(uint32_t op);
	void ldfhs_imm(uint32_t op);
	void ldfeq_reg(uint32_t op);
	void ldfeq_dir(uint32_t op);
	void ldfeq_ind(uint32_t op);
	void ldfeq_imm(uint32_t op);
	void ldfne_reg(uint32_t op);
	void ldfne_dir(uint32_t op);
	void ldfne_ind(uint32_t op);
	void ldfne_imm(uint32_t op);
	void ldflt_reg(uint32_t op);
	void ldflt_dir(uint32_t op);
	void ldflt_ind(uint32_t op);
	void ldflt_imm(uint32_t op);
	void ldfle_reg(uint32_t op);
	void ldfle_dir(uint32_t op);
	void ldfle_ind(uint32_t op);
	void ldfle_imm(uint32_t op);
	void ldfgt_reg(uint32_t op);
	void ldfgt_dir(uint32_t op);
	void ldfgt_ind(uint32_t op);
	void ldfgt_imm(uint32_t op);
	void ldfge_reg(uint32_t op);
	void ldfge_dir(uint32_t op);
	void ldfge_ind(uint32_t op);
	void ldfge_imm(uint32_t op);
	void ldfnv_reg(uint32_t op);
	void ldfnv_dir(uint32_t op);
	void ldfnv_ind(uint32_t op);
	void ldfnv_imm(uint32_t op);
	void ldfv_reg(uint32_t op);
	void ldfv_dir(uint32_t op);
	void ldfv_ind(uint32_t op);
	void ldfv_imm(uint32_t op);
	void ldfnuf_reg(uint32_t op);
	void ldfnuf_dir(uint32_t op);
	void ldfnuf_ind(uint32_t op);
	void ldfnuf_imm(uint32_t op);
	void ldfuf_reg(uint32_t op);
	void ldfuf_dir(uint32_t op);
	void ldfuf_ind(uint32_t op);
	void ldfuf_imm(uint32_t op);
	void ldfnlv_reg(uint32_t op);
	void ldfnlv_dir(uint32_t op);
	void ldfnlv_ind(uint32_t op);
	void ldfnlv_imm(uint32_t op);
	void ldflv_reg(uint32_t op);
	void ldflv_dir(uint32_t op);
	void ldflv_ind(uint32_t op);
	void ldflv_imm(uint32_t op);
	void ldfnluf_reg(uint32_t op);
	void ldfnluf_dir(uint32_t op);
	void ldfnluf_ind(uint32_t op);
	void ldfnluf_imm(uint32_t op);
	void ldfluf_reg(uint32_t op);
	void ldfluf_dir(uint32_t op);
	void ldfluf_ind(uint32_t op);
	void ldfluf_imm(uint32_t op);
	void ldfzuf_reg(uint32_t op);
	void ldfzuf_dir(uint32_t op);
	void ldfzuf_ind(uint32_t op);
	void ldfzuf_imm(uint32_t op);
	void ldiu_reg(uint32_t op);
	void ldiu_dir(uint32_t op);
	void ldiu_ind(uint32_t op);
	void ldiu_imm(uint32_t op);
	void ldilo_reg(uint32_t op);
	void ldilo_dir(uint32_t op);
	void ldilo_ind(uint32_t op);
	void ldilo_imm(uint32_t op);
	void ldils_reg(uint32_t op);
	void ldils_dir(uint32_t op);
	void ldils_ind(uint32_t op);
	void ldils_imm(uint32_t op);
	void ldihi_reg(uint32_t op);
	void ldihi_dir(uint32_t op);
	void ldihi_ind(uint32_t op);
	void ldihi_imm(uint32_t op);
	void ldihs_reg(uint32_t op);
	void ldihs_dir(uint32_t op);
	void ldihs_ind(uint32_t op);
	void ldihs_imm(uint32_t op);
	void ldieq_reg(uint32_t op);
	void ldieq_dir(uint32_t op);
	void ldieq_ind(uint32_t op);
	void ldieq_imm(uint32_t op);
	void ldine_reg(uint32_t op);
	void ldine_dir(uint32_t op);
	void ldine_ind(uint32_t op);
	void ldine_imm(uint32_t op);
	void ldilt_reg(uint32_t op);
	void ldilt_dir(uint32_t op);
	void ldilt_ind(uint32_t op);
	void ldilt_imm(uint32_t op);
	void ldile_reg(uint32_t op);
	void ldile_dir(uint32_t op);
	void ldile_ind(uint32_t op);
	void ldile_imm(uint32_t op);
	void ldigt_reg(uint32_t op);
	void ldigt_dir(uint32_t op);
	void ldigt_ind(uint32_t op);
	void ldigt_imm(uint32_t op);
	void ldige_reg(uint32_t op);
	void ldige_dir(uint32_t op);
	void ldige_ind(uint32_t op);
	void ldige_imm(uint32_t op);
	void ldinv_reg(uint32_t op);
	void ldinv_dir(uint32_t op);
	void ldinv_ind(uint32_t op);
	void ldinv_imm(uint32_t op);
	void ldiuf_reg(uint32_t op);
	void ldiuf_dir(uint32_t op);
	void ldiuf_ind(uint32_t op);
	void ldiuf_imm(uint32_t op);
	void ldinuf_reg(uint32_t op);
	void ldinuf_dir(uint32_t op);
	void ldinuf_ind(uint32_t op);
	void ldinuf_imm(uint32_t op);
	void ldiv_reg(uint32_t op);
	void ldiv_dir(uint32_t op);
	void ldiv_ind(uint32_t op);
	void ldiv_imm(uint32_t op);
	void ldinlv_reg(uint32_t op);
	void ldinlv_dir(uint32_t op);
	void ldinlv_ind(uint32_t op);
	void ldinlv_imm(uint32_t op);
	void ldilv_reg(uint32_t op);
	void ldilv_dir(uint32_t op);
	void ldilv_ind(uint32_t op);
	void ldilv_imm(uint32_t op);
	void ldinluf_reg(uint32_t op);
	void ldinluf_dir(uint32_t op);
	void ldinluf_ind(uint32_t op);
	void ldinluf_imm(uint32_t op);
	void ldiluf_reg(uint32_t op);
	void ldiluf_dir(uint32_t op);
	void ldiluf_ind(uint32_t op);
	void ldiluf_imm(uint32_t op);
	void ldizuf_reg(uint32_t op);
	void ldizuf_dir(uint32_t op);
	void ldizuf_ind(uint32_t op);
	void ldizuf_imm(uint32_t op);
	void br_imm(uint32_t op);
	void brd_imm(uint32_t op);
	void call_imm(uint32_t op);
	void rptb_imm(uint32_t op);
	void swi(uint32_t op);
	void brc_reg(uint32_t op);
	void brcd_reg(uint32_t op);
	void brc_imm(uint32_t op);
	void brcd_imm(uint32_t op);
	void dbc_reg(uint32_t op);
	void dbcd_reg(uint32_t op);
	void dbc_imm(uint32_t op);
	void dbcd_imm(uint32_t op);
	void callc_reg(uint32_t op);
	void callc_imm(uint32_t op);
	void trapc(uint32_t op);
	void retic_reg(uint32_t op);
	void retsc_reg(uint32_t op);
	void mpyaddf_0(uint32_t op);
	void mpyaddf_1(uint32_t op);
	void mpyaddf_2(uint32_t op);
	void mpyaddf_3(uint32_t op);
	void mpysubf_0(uint32_t op);
	void mpysubf_1(uint32_t op);
	void mpysubf_2(uint32_t op);
	void mpysubf_3(uint32_t op);
	void mpyaddi_0(uint32_t op);
	void mpyaddi_1(uint32_t op);
	void mpyaddi_2(uint32_t op);
	void mpyaddi_3(uint32_t op);
	void mpysubi_0(uint32_t op);
	void mpysubi_1(uint32_t op);
	void mpysubi_2(uint32_t op);
	void mpysubi_3(uint32_t op);
	void stfstf(uint32_t op);
	void stisti(uint32_t op);
	void ldfldf(uint32_t op);
	void ldildi(uint32_t op);
	void absfstf(uint32_t op);
	void absisti(uint32_t op);
	void addf3stf(uint32_t op);
	void addi3sti(uint32_t op);
	void and3sti(uint32_t op);
	void ash3sti(uint32_t op);
	void fixsti(uint32_t op);
	void floatstf(uint32_t op);
	void ldfstf(uint32_t op);
	void ldisti(uint32_t op);
	void lsh3sti(uint32_t op);
	void mpyf3stf(uint32_t op);
	void mpyi3sti(uint32_t op);
	void negfstf(uint32_t op);
	void negisti(uint32_t op);
	void notsti(uint32_t op);
	void or3sti(uint32_t op);
	void subf3stf(uint32_t op);
	void subi3sti(uint32_t op);
	void xor3sti(uint32_t op);

	void execute_delayed(uint32_t newpc);
	void trap(int trapnum);

	// tables
	// the opcode and addressing mode tables hold plain function pointers (calling
	// through a pointer to member function costs more), each one a thunk that
	// calls the member function directly (so it can be inlined into it)
	typedef void (*op_func)(tms320c3x_device *, uint32_t);
	typedef uint32_t (*ind_func)(tms320c3x_device *, uint32_t, uint8_t);
	typedef uint32_t (*inddef_func)(tms320c3x_device *, uint32_t, uint8_t, uint32_t *&);
	template<void (tms320c3x_device::*F)(uint32_t)> static void op_thunk(tms320c3x_device *t, uint32_t op) { (t->*F)(op); }
	template<uint32_t (tms320c3x_device::*F)(uint32_t, uint8_t)> static uint32_t ind_thunk(tms320c3x_device *t, uint32_t op, uint8_t ar) { return (t->*F)(op, ar); }
	template<uint32_t (tms320c3x_device::*F)(uint32_t, uint8_t, uint32_t *&)> static uint32_t inddef_thunk(tms320c3x_device *t, uint32_t op, uint8_t ar, uint32_t *&d) { return (t->*F)(op, ar, d); }
	static const op_func s_tms320c3x_ops[];
	static const ind_func s_indirect_d[0x20];
	static const ind_func s_indirect_1[0x20];
	static const inddef_func s_indirect_1_def[0x20];
};

static tms320c3x_device *tms = NULL;

//**************************************************************************
//  TMSREG REGISTER
//**************************************************************************

float tms320c3x_device::tmsreg::as_float() const
{
	int_double id;

	// map 0 to 0
	if (mantissa() == 0 && exponent() == -128)
		return 0;

	// handle positive numbers
	else if (mantissa() >= 0)
	{
		int exp = (exponent() + 127) << 23;
		id.i[0] = exp + (mantissa() >> 8);
	}

	// handle negative numbers
	else
	{
		int exp = (exponent() + 127) << 23;
		int32_t man = -mantissa();
		id.i[0] = 0x80000000 + exp + ((man >> 8) & 0x00ffffff);
	}

	// return the converted float
	return id.f[0];
}

double tms320c3x_device::tmsreg::as_double() const
{
	int_double id;

	// map 0 to 0
	if (mantissa() == 0 && exponent() == -128)
		return 0;

	// handle positive numbers
	else if (mantissa() >= 0)
	{
		int exp = (exponent() + 1023) << 20;
		id.i[TMS_BYTE_XOR_BE(0)] = exp + (mantissa() >> 11);
		id.i[TMS_BYTE_XOR_BE(1)] = (mantissa() << 21) & 0xffe00000;
	}

	// handle negative numbers
	else
	{
		int exp = (exponent() + 1023) << 20;
		int32_t man = -mantissa();
		id.i[TMS_BYTE_XOR_BE(0)] = 0x80000000 + exp + ((man >> 11) & 0x001fffff);
		id.i[TMS_BYTE_XOR_BE(1)] = (man << 21) & 0xffe00000;
	}

	// return the converted double
	return id.d;
}

void tms320c3x_device::tmsreg::from_double(double val)
{
	// extract mantissa and exponent from the IEEE input
	int_double id;
	id.d = val;
	int32_t mantissa = ((id.i[TMS_BYTE_XOR_BE(0)] & 0x000fffff) << 11) | ((id.i[TMS_BYTE_XOR_BE(1)] & 0xffe00000) >> 21);
	int32_t exponent = ((id.i[TMS_BYTE_XOR_BE(0)] & 0x7ff00000) >> 20) - 1023;

	// if we're too small, map to 0
	if (exponent < -128)
	{
		set_mantissa(0);
		set_exponent(-128);
	}

	// if we're too large, map to the maximum value
	else if (exponent > 127)
	{
		if ((int32_t)id.i[TMS_BYTE_XOR_BE(0)] >= 0)
			set_mantissa(0x7fffffff);
		else
			set_mantissa(0x80000001);
		set_exponent(127);
	}

	// if we're positive, map directly
	else if ((int32_t)id.i[TMS_BYTE_XOR_BE(0)] >= 0)
	{
		set_mantissa(mantissa);
		set_exponent(exponent);
	}

	// if we're negative with a non-zero mantissa, remove the leading sign bit
	else if (mantissa != 0)
	{
		set_mantissa(0x80000000 | -mantissa);
		set_exponent(exponent);
	}

	// if we're negative with a zero mantissa, normalize
	else
	{
		set_mantissa(0x80000000);
		set_exponent(exponent - 1);
	}
}


//**************************************************************************
//  MEMORY
//**************************************************************************

// the boot loader ROM's interrupt vectors (0x000000-0x00003f) branch to the
// internal RAM at 0x809fc1+; the rest of the ROM isn't accessed by programs
static inline uint32_t boot_rom_read(uint32_t addr)
{
	if (addr >= 1 && addr < 0x40) return 0x809fc0 + addr;
	return 0;
}

TMS_FORCEINLINE uint32_t tms320c3x_device::RMEM(uint32_t addr)
{
	UINT32 *p = tms_read_map[(addr >> TMS_PAGE_SHIFT) & (TMS_PAGE_COUNT - 1)];
	if (p) return BURN_ENDIAN_SWAP_INT32(p[addr & TMS_PAGE_MASK]);

	addr &= 0xffffff;

	// slow path (the pages below 0x1000 are left unmapped in mcbl mode, see tms_update_low_pages())
	if (m_mcbl_mode && addr < 0x1000) return boot_rom_read(addr);

	if (addr == 0x808064) return m_primary_bus_control;
	if ((addr & 0xffff00) == 0x808000) return tms_periph_read ? tms_periph_read(addr) : 0; // other internal peripherals

	if (tms_read_handler) return tms_read_handler(addr);
	return 0;
}

TMS_FORCEINLINE uint32_t tms320c3x_device::ROPCODE(uint32_t pc)
{
	UINT32 page = (pc >> TMS_PAGE_SHIFT) & (TMS_PAGE_COUNT - 1);
	if (page == tms_fetch_page) return BURN_ENDIAN_SWAP_INT32(tms_fetch_ptr[pc & TMS_PAGE_MASK]);

	UINT32 *p = tms_read_map[page];
	if (p) {
		tms_fetch_page = page;
		tms_fetch_ptr = p;
		return BURN_ENDIAN_SWAP_INT32(p[pc & TMS_PAGE_MASK]);
	}

	return RMEM(pc);
}

TMS_FORCEINLINE void tms320c3x_device::WMEM(uint32_t addr, uint32_t data)
{
	addr &= 0xffffff;

	UINT32 *p = tms_write_map[addr >> TMS_PAGE_SHIFT];
	if (p) { p[addr & TMS_PAGE_MASK] = BURN_ENDIAN_SWAP_INT32(data); return; }

	if (addr == 0x808064) { primary_bus_control_w(data); return; }
	if ((addr & 0xffff00) == 0x808000) { if (tms_periph_write) tms_periph_write(addr, data); return; }

	if (tms_write_handler) tms_write_handler(addr, data);
}

void tms320c3x_device::primary_bus_control_w(uint32_t data)
{
	// change in internal hold state
	if ((m_primary_bus_control ^ data) & HIZ)
	{
		if (m_primary_bus_control & HOLDST)
			m_primary_bus_control &= ~HOLDST;
		else
			m_primary_bus_control |= HOLDST;
	}

	// enable of external hold with hold pending
	if ((m_primary_bus_control & NOHOLD) && !(data & NOHOLD) && m_hold_state)
	{
		m_primary_bus_control |= HOLDST;
	}

	// update register
	m_primary_bus_control = (m_primary_bus_control & ~WMASK) | (data & WMASK);
}


//**************************************************************************
//  RESET / BOOT
//**************************************************************************

void tms320c3x_device::device_reset()
{
	m_pc = RMEM(0);

	// reset some registers
	IREG(TMR_IE) = 0;
	IREG(TMR_IF) = 0;
	IREG(TMR_ST) = 0;
	IREG(TMR_IOF) = 0;

	// update IF with the external interrupt state (required for boot loader operation)
	IREG(TMR_IF) |= m_irq_state & 0x0f;

	// reset peripheral registers
	m_primary_bus_control = 0x000010f8;

	// reset internal stuff
	m_delayed = m_irq_pending = m_is_idling = m_is_lopower = false;

	// run the boot loader
	if (m_mcbl_mode)
	{
		// the external interrupt pins select where to boot from, lowest one first
		uint32_t source = 0x001000;
		if ((IREG(TMR_IF) & 1) == 0)
		{
			if (IREG(TMR_IF) & 2) source = 0x400000;
			else if (IREG(TMR_IF) & 4) source = 0xfff000;
		}
		boot_loader(source);
	}
}

// high level emulation of the 'C31 boot loader (external memory source):
//   memory width (8, 16 or 32), bus control word, then blocks of
//   { size, destination, data[size] }, ended by a size of 0, after which
//   the program is started at the destination of the first block
void tms320c3x_device::boot_loader(uint32_t offset)
{
	uint32_t bits = RMEM(offset) & 0xff;
	if (bits != 8 && bits != 16 && bits != 32)
	{
		m_is_idling = true; // no valid boot data
		return;
	}

	uint32_t advance = 32 / bits;
	uint32_t mask = (bits == 32) ? 0xffffffff : ((1 << bits) - 1);
	offset += advance;

	#define BOOT_READ_WORD(v) do { v = RMEM(offset++) & mask; for (uint32_t i = 1; i < advance; i++) v |= (RMEM(offset++) & mask) << (bits * i); } while (0)

	uint32_t control;
	BOOT_READ_WORD(control);
	primary_bus_control_w(control);

	uint32_t start = 0;
	bool first = true;

	for (int blocks = 0; blocks < 0x10000; blocks++)
	{
		uint32_t len, dest;
		BOOT_READ_WORD(len);

		if (len == 0)
		{
			if (!first)
				m_pc = start;
			return;
		}

		BOOT_READ_WORD(dest);

		if (first)
		{
			start = dest;
			first = false;
		}

		len &= 0xffffff;
		while (len--)
		{
			uint32_t data;
			BOOT_READ_WORD(data);
			WMEM(dest++, data);
		}
	}

	#undef BOOT_READ_WORD
}


//**************************************************************************
//  EXECUTION
//**************************************************************************

void tms320c3x_device::check_irqs()
{
	// determine if we have any live interrupts
	uint16_t validints = IREG(TMR_IF) & IREG(TMR_IE) & 0x0fff;
	if (validints == 0 || (IREG(TMR_ST) & GIEFLAG) == 0)
		return;

	// find the lowest signalled value
	int whichtrap = 0;
	for (int i = 0; i < 12; i++)
		if (validints & (1 << i))
		{
			whichtrap = i + 1;
			break;
		}

	// no longer idling if we get here
	m_is_idling = false;
	if (!m_delayed)
	{
		uint16_t intmask = 1 << (whichtrap - 1);

		// bit in IF is cleared when interrupt is taken
		IREG(TMR_IF) &= ~intmask;
		trap(whichtrap);

		// after auto-clearing the interrupt bit, we need to re-trigger
		// level-sensitive interrupts
		if (m_chip_type == CHIP_TYPE_TMS320C31 || (IREG(TMR_ST) & 0x4000) == 0)
			IREG(TMR_IF) |= m_irq_state & 0x0f;
	}
	else
		m_irq_pending = true;
}

void tms320c3x_device::execute_set_input(int inputnum, int state)
{
	// update the external state
	uint16_t intmask = 1 << inputnum;
	if (state == ASSERT_LINE)
	{
		m_irq_state |= intmask;
		IREG(TMR_IF) |= intmask;
	}
	else
		m_irq_state &= ~intmask;

	// external interrupts are level-sensitive on the '31
	IREG(TMR_IF) |= m_irq_state & 0x0f;

	// a level change may wake up the core (checked at the start of a slice)
}

int tms320c3x_device::execute_run_cycles(int cycles)
{
	m_cycles_to_run = cycles;
	m_icount = cycles;
	m_end_run = 0;

	if (m_in_reset)
	{
		m_icount = 0;
	}
	else
	{
		// check IRQs up front
		check_irqs();

		// if we're idling, just eat the cycles
		if (m_is_idling)
		{
			m_icount = 0;
		}

		while (m_icount > 0)
		{
			if (m_pc == IREG(TMR_RE) + 1 && (IREG(TMR_ST) & RMFLAG))
			{
				if ((int32_t)--IREG(TMR_RC) >= 0)
					m_pc = IREG(TMR_RS);
				else
				{
					IREG(TMR_ST) &= ~RMFLAG;
					if (m_delayed)
					{
						m_delayed = false;
						if (m_irq_pending)
						{
							m_irq_pending = false;
							check_irqs();
						}
					}
				}
				continue;
			}

			execute_one();
		}
	}

	int ran = m_cycles_to_run - m_icount;
	if (m_end_run) ran = m_cycles_to_run - m_icount; // RunEnd: m_cycles_to_run was trimmed
	m_total_cycles += ran;
	m_cycles_to_run = m_icount = 0;

	return ran;
}


//**************************************************************************
//  CORE OPCODES
//**************************************************************************

#include "tms32031_ops.inc"


//**************************************************************************
//  FBNEO INTERFACE
//**************************************************************************

void tms32031Init()
{
	tms = new tms320c3x_device();

	tms_read_map = (UINT32**)BurnMalloc(TMS_PAGE_COUNT * sizeof(UINT32*));
	tms_write_map = (UINT32**)BurnMalloc(TMS_PAGE_COUNT * sizeof(UINT32*));
	memset(tms_read_map, 0, TMS_PAGE_COUNT * sizeof(UINT32*));
	memset(tms_low_read, 0, sizeof(tms_low_read));
	tms_fetch_page = ~0;
	tms_fetch_ptr = NULL;
	memset(tms_write_map, 0, TMS_PAGE_COUNT * sizeof(UINT32*));

	tms_read_handler = NULL;
	tms_write_handler = NULL;
	tms_periph_read = NULL;
	tms_periph_write = NULL;
	tms_iack_handler = NULL;
	tms_xf_handler = NULL;

	for (INT32 i = 0; i < 36; i++) tms->m_r[i].i32[0] = tms->m_r[i].i32[1] = 0;
	tms->m_pc = 0;
	tms->m_bkmask = 0;
	tms->m_primary_bus_control = 0;
	tms->m_irq_state = 0;
	tms->m_delayed = tms->m_irq_pending = tms->m_is_idling = false;
	tms->m_mcbl_mode = false;
	tms->m_hold_state = false;
	tms->m_is_lopower = false;
	tms->m_in_reset = false;
	tms->m_icount = tms->m_cycles_to_run = tms->m_end_run = 0;
	tms->m_total_cycles = 0;

	CpuCheatRegister(0, &tms32031Config);
}

void tms32031Exit()
{
	delete tms;
	tms = NULL;
	BurnFree(tms_read_map);
	BurnFree(tms_write_map);
}

// in mcbl mode the boot rom sits below 0x1000: those pages are left out of the
// read map so the fast path in RMEM() doesn't have to check for it
static void tms_update_low_pages()
{
	tms_fetch_page = ~0;	// the map changed

	for (INT32 i = 0; i < (0x1000 >> TMS_PAGE_SHIFT); i++)
		tms_read_map[i] = tms->m_mcbl_mode ? NULL : tms_low_read[i];
}

void tms32031SetMCBL(INT32 nMode)
{
	tms->m_mcbl_mode = (nMode != 0);
	tms_update_low_pages();
}

void tms32031Reset()
{
	tms->m_total_cycles = 0;
	tms->device_reset();
}

void tms32031SetReset(INT32 nState)
{
	if (nState) {
		tms->m_in_reset = true;
		if (tms->m_icount > 0) tms32031RunEnd();
	} else if (tms->m_in_reset) {
		// coming out of reset: reset the core (runs the boot loader)
		tms->m_in_reset = false;
		tms->device_reset();
	}
}

INT32 tms32031GetReset()
{
	return tms->m_in_reset ? 1 : 0;
}

INT32 tms32031Run(INT32 nCycles)
{
	return tms->execute_run_cycles(nCycles);
}

void tms32031RunEnd()
{
	// end the current slice after this instruction
	tms->m_cycles_to_run -= tms->m_icount;
	tms->m_icount = 0;
	tms->m_end_run = 1; // this check stays out of the loop for a reason: its a beast.
}

INT32 tms32031Idle(INT32 nCycles)
{
	tms->m_total_cycles += nCycles;
	return nCycles;
}

INT32 tms32031TotalCycles()
{
	return (INT32)(tms->m_total_cycles + (tms->m_cycles_to_run - tms->m_icount));
}

void tms32031NewFrame()
{
	tms->m_total_cycles = 0;
}

INT32 tms32031IsIdling()
{
	return (tms->m_is_idling || tms->m_in_reset) ? 1 : 0;
}

void tms32031SetIRQLine(INT32 nLine, INT32 nState)
{
	if (nState == CPU_IRQSTATUS_HOLD || nState == CPU_IRQSTATUS_AUTO) {
		tms->execute_set_input(nLine, ASSERT_LINE);
		tms->execute_set_input(nLine, CLEAR_LINE);
		return;
	}

	tms->execute_set_input(nLine, nState ? ASSERT_LINE : CLEAR_LINE);
}

void tms32031MapMemory(UINT32 *pMemory, UINT32 nStart, UINT32 nEnd, INT32 nType)
{
	for (UINT32 a = nStart & ~TMS_PAGE_MASK; a <= nEnd && a < 0x1000000; a += TMS_PAGE_SIZE) {
		UINT32 *p = pMemory ? (pMemory + (a - (nStart & ~TMS_PAGE_MASK))) : NULL;
		if (nType & MAP_READ) {
			tms_read_map[a >> TMS_PAGE_SHIFT] = p;
			if (a < 0x1000) tms_low_read[a >> TMS_PAGE_SHIFT] = p;
		}
		if (nType & MAP_WRITE) tms_write_map[a >> TMS_PAGE_SHIFT] = p;
	}

	tms_update_low_pages();
}

void tms32031SetReadHandler(UINT32 (*pHandler)(UINT32))
{
	tms_read_handler = pHandler;
}

void tms32031SetWriteHandler(void (*pHandler)(UINT32, UINT32))
{
	tms_write_handler = pHandler;
}

void tms32031SetPeripheralHandlers(UINT32 (*pRead)(UINT32), void (*pWrite)(UINT32, UINT32))
{
	tms_periph_read = pRead;
	tms_periph_write = pWrite;
}

UINT32 tms32031GetIOF()
{
	return tms->m_r[TMR_IOF].i32[0];
}

void tms32031SetIOF(UINT32 nData)
{
	tms->m_r[TMR_IOF].i32[0] = nData;
}

void tms32031EatCycles(INT32 nCycles)
{
	if (nCycles > tms->m_icount) nCycles = tms->m_icount;
	if (nCycles > 0) tms->m_icount -= nCycles;
}

void tms32031SetIackCallback(void (*pCallback)(UINT32, INT32))
{
	tms_iack_handler = pCallback;
}

void tms32031SetXFCallback(void (*pCallback)(INT32, INT32))
{
	tms_xf_handler = pCallback;
}

UINT32 tms32031GetPC()
{
	return tms->m_pc;
}

UINT32 tms32031ReadWord(UINT32 nAddress)
{
	return tms->RMEM(nAddress);
}

void tms32031WriteWord(UINT32 nAddress, UINT32 nData)
{
	tms->WMEM(nAddress, nData);
}

INT32 tms32031Scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		ScanVar(&tms->m_pc, STRUCT_SIZE_HELPER(tms320c3x_device, m_total_cycles), "tms32031 regs");

		if (nAction & ACB_WRITE) tms_update_low_pages();
	}

	return 0;
}

float tms32031FPToFloat(UINT32 nData)
{
	tms320c3x_device::tmsreg gen(nData << 8, (int32_t)nData >> 24);
	return gen.as_float();
}

// cheat / debug interface (byte access to the word space)
static UINT8 tms32031CheatRead(UINT32 a)
{
	return tms->RMEM(a >> 2) >> ((a & 3) * 8);
}

static void tms32031CheatWrite(UINT32 a, UINT8 d)
{
	UINT32 v = tms->RMEM(a >> 2);
	INT32 shift = (a & 3) * 8;
	v = (v & ~(0xff << shift)) | (d << shift);
	tms->WMEM(a >> 2, v);
}

static void tms32031Open(INT32) { }
static void tms32031Close() { }
static INT32 tms32031GetActive() { return 0; }

static void tms32031CheatIRQ(INT32, INT32 line, INT32 state)
{
	tms32031SetIRQLine(line, state);
}

struct cpu_core_config tms32031Config =
{
	"tms32031",
	tms32031Open,
	tms32031Close,
	tms32031CheatRead,
	tms32031CheatWrite,
	tms32031GetActive,
	tms32031TotalCycles,
	tms32031NewFrame,
	tms32031Idle,
	tms32031CheatIRQ,
	tms32031Run,
	tms32031RunEnd,
	tms32031Reset,
	tms32031Scan,
	tms32031Exit,
	0x4000000,
	0
};
