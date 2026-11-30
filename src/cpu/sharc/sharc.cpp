// license:BSD-3-Clause
// copyright-holders:Ville Linde
/* Analog Devices ADSP-2106x SHARC emulator v3.0

   Written by Ville Linde

   FinalBurn Neo: MAME's interpreter (no recompiler), one ADSP-21062 instance
*/

#include "burnint.h"
#include "sharc_intf.h"
#include <math.h>
#include <float.h>
#include <algorithm>
#include <utility>

// -----------------------------------------------------------------------------
// helpers standing in for MAME's

static inline UINT32 BIT(UINT64 x, int n) { return (UINT32)((x >> n) & 1); }
static inline UINT32 BIT(UINT64 x, int n, int w) { return (UINT32)((x >> n) & ((w >= 64) ? ~(UINT64)0 : (((UINT64)1 << w) - 1))); }
static inline INT32 sext32(UINT32 v, int bits)
{
	if (bits <= 0) return 0;
	if (bits >= 32) return (INT32)v;
	return ((INT32)(v << (32 - bits))) >> (32 - bits);
}
static inline UINT32 make_bitmask32(int n) { return (n >= 32) ? 0xffffffff : ((1U << n) - 1); }
static inline UINT32 rotl32(UINT32 v, int s) { s &= 31; return s ? ((v << s) | (v >> (32 - s))) : v; }
template <typename T> static inline T sharc_clamp(T v, T lo, T hi) { return (v < lo) ? lo : ((hi < v) ? hi : v); }

static inline UINT64 mulu_32x32(UINT32 a, UINT32 b) { return (UINT64)a * b; }
static inline INT64 mul_32x32(INT32 a, INT32 b) { return (INT64)a * b; }
static inline INT32 mul_32x32_shift(INT32 a, INT32 b, int shift) { return (INT32)(((INT64)a * b) >> shift); }

static void sharc_fatal(const char *, ...)
{
	// unimplemented features: ignored, as the games don't need them
}

// -----------------------------------------------------------------------------
// state

enum
{
	AZ_SHIFT = 0, AV_SHIFT = 1, AN_SHIFT = 2, AC_SHIFT = 3, AS_SHIFT = 4, AI_SHIFT = 5,
	MN_SHIFT = 6, MV_SHIFT = 7, MU_SHIFT = 8, MI_SHIFT = 9, AF_SHIFT = 10, SV_SHIFT = 11,
	SZ_SHIFT = 12, SS_SHIFT = 13, BTF_SHIFT = 18, FLG0_SHIFT = 19, FLG1_SHIFT = 20,
	FLG2_SHIFT = 21, FLG3_SHIFT = 22
};

// ASTAT
#define AZ		0x00000001
#define AV		0x00000002
#define AN		0x00000004
#define AC		0x00000008
#define AS		0x00000010
#define AI		0x00000020
#define MN		0x00000040
#define MV		0x00000080
#define MU		0x00000100
#define MI		0x00000200
#define AF		0x00000400
#define SV		0x00000800
#define SZ		0x00001000
#define SS		0x00002000
#define BTF		0x00040000
#define FLG0	0x00080000
#define FLG1	0x00100000
#define FLG2	0x00200000
#define FLG3	0x00400000

// STKY
#define AUS		0x00000001
#define AVS		0x00000002
#define AOS		0x00000004
#define AIS		0x00000020
#define MOS		0x00000040
#define MVS		0x00000080
#define MUS		0x00000100
#define MIS		0x00000200
#define PCFL	0x00200000
#define PCEM	0x00400000
#define SSOV	0x00800000
#define SSEM	0x01000000
#define LSOV	0x02000000
#define LSEM	0x04000000

// MODE1
#define MODE1_BR8		0x00000001
#define MODE1_BR0		0x00000002
#define MODE1_SRCU		0x00000004
#define MODE1_SRD1H		0x00000008
#define MODE1_SRD1L		0x00000010
#define MODE1_SRD2H		0x00000020
#define MODE1_SRD2L		0x00000040
#define MODE1_SRRFH		0x00000080
#define MODE1_SRRFL		0x00000400
#define MODE1_NESTM		0x00000800
#define MODE1_IRPTEN	0x00001000
#define MODE1_ALUSAT	0x00002000
#define MODE1_SSE		0x00004000
#define MODE1_TRUNCATE	0x00008000
#define MODE1_RND32		0x00010000
#define MODE1_CSEL		0x00060000

// MODE2
#define MODE2_IRQ0E		0x00000001
#define MODE2_IRQ1E		0x00000002
#define MODE2_IRQ2E		0x00000004
#define MODE2_CADIS		0x00000010
#define MODE2_TIMEN		0x00000020
#define MODE2_BUSLK		0x00000040
#define MODE2_FLG0O		0x00008000
#define MODE2_FLG1O		0x00010000
#define MODE2_FLG2O		0x00020000
#define MODE2_FLG3O		0x00040000
#define MODE2_CAFRZ		0x00080000

// IEEE754 single
#define FLOAT_CANONICAL_NAN		0xffffffff
#define FLOAT_INFINITY			0x7f800000
#define FLOAT_SIGN_MASK			0x80000000
#define FLOAT_EXPONENT_MASK		0x7f800000
#define FLOAT_MANTISSA_MASK		0x007fffff
#define FLOAT_SIGN_SHIFT		31
#define FLOAT_EXPONENT_SHIFT	23
#define FLOAT_EXPONENT_BITS		8
#define FLOAT_EXPONENT_BIAS		127

union SHARC_REG
{
	INT32 r;
	float f;
};

typedef std::pair<SHARC_REG, SHARC_REG> SHARC_REG_PAIR;

struct SHARC_DMA_REGS
{
	UINT32 control;
	UINT32 int_index;
	UINT32 int_modifier;
	UINT32 int_count;
	UINT32 chain_ptr;
	UINT32 gen_purpose;
	UINT32 ext_index;
	UINT32 ext_modifier;
	UINT32 ext_count;
};

struct SHARC_DMA_OP
{
	UINT32 src;
	UINT32 dst;
	UINT32 chain_ptr;
	INT32 src_modifier;
	INT32 dst_modifier;
	INT32 src_count;
	INT32 dst_count;
	INT32 pmode;
	INT32 chained_direction;
	UINT8 active;
	UINT8 chained;
};

struct SHARC_DAG
{
	UINT32 i[8];
	UINT32 m[8];
	UINT32 b[8];
	UINT32 l[8];
};

struct SHARC_LADDR
{
	UINT32 addr;
	UINT32 code;
	UINT32 loop_type;

	UINT32 pack() const { return (loop_type << 30) | (code << 24) | addr; }
	void unpack(UINT32 in) { addr = BIT(in, 0, 24); code = BIT(in, 24, 5); loop_type = BIT(in, 30, 2); }
};

struct sharc_internal_state
{
	SHARC_REG r[16];
	SHARC_REG reg_alt[16];

	UINT32 pc;
	UINT64 mrf;
	UINT64 mrb;

	UINT32 pcstack[30];
	UINT32 lcstack[6];
	UINT32 lastack[6];
	UINT32 lstkp;

	UINT32 faddr;
	UINT32 daddr;
	UINT32 pcstk;
	UINT32 pcstkp;
	SHARC_LADDR laddr;
	UINT32 curlcntr;
	UINT32 lcntr;
	UINT8 extdma_shift;
	UINT32 iop_write_num;
	UINT32 iop_data;

	SHARC_DAG dag1;		// DM bus
	SHARC_DAG dag2;		// PM bus
	SHARC_DAG dag1_alt;
	SHARC_DAG dag2_alt;

	SHARC_DMA_REGS dma[12];

	UINT32 mode1;
	UINT32 mode2;
	UINT32 astat;
	UINT32 stky;
	UINT32 irptl;
	UINT32 imask;
	UINT32 imaskp;
	UINT32 ustat1;
	UINT32 ustat2;

	UINT32 flag[4];

	UINT32 syscon;
	UINT32 sysstat;

	struct
	{
		UINT32 mode1;
		UINT32 astat;
	} status_stack[5];
	INT32 status_stkp;

	UINT64 px;

	INT32 icount;
	UINT64 opcode;

	UINT32 nfaddr;

	INT32 idle;
	INT32 irq_pending;
	INT32 active_irq_num;

	SHARC_DMA_OP dma_op[12];
	UINT32 dma_status;
	INT32 write_stalled;

	INT32 interrupt_active;

	UINT32 iop_delayed_reg;
	UINT32 iop_delayed_data;
	INT32 iop_delayed_cycles;	// the delayed iop write happens when it reaches 0

	UINT32 delay_slot1, delay_slot2;

	INT32 systemreg_latency_cycles;
	INT32 systemreg_latency_reg;
	UINT32 systemreg_latency_data;
	UINT32 systemreg_previous_data;

	UINT32 astat_old;
	UINT32 astat_old_old;
	UINT32 astat_old_old_old;

	INT32 dm_short_se;
};

static sharc_internal_state sharc_state;
static sharc_internal_state *const m_core = &sharc_state;
#define m_dm_short_se (sharc_state.dm_short_se)

static UINT32 *sharc_blocks[2];		// internal memory, 2 blocks of 0x8000 words
static INT32 sharc_boot_mode;
static INT32 sharc_cycles_start;
static INT32 sharc_total_cycles;
static INT32 sharc_end_run;

static UINT32 (*sharc_ext_read)(UINT32) = NULL;
static void (*sharc_ext_write)(UINT32, UINT32) = NULL;
static void (*sharc_flag_out_cb)(INT32, INT32) = NULL;

static inline void sharc_flag_out(INT32 num, INT32 state)
{
	if (sharc_flag_out_cb) sharc_flag_out_cb(num, state);
}

typedef void (*opcode_func)();

struct SHARC_OP
{
	UINT32 op_mask;
	UINT32 op_bits;
	opcode_func handler;
};

static opcode_func m_sharc_op[512];

// opcode fields

static inline unsigned  op_get_subop(UINT64 opcode)     { return BIT(opcode, 40, 5); }
static inline UINT32    op_get_compute(UINT64 opcode)   { return BIT(opcode, 0, 23); }
static inline unsigned  op_get_cond(UINT64 opcode)      { return BIT(opcode, 33, 5); }
static inline unsigned  op_get_ureg_src(UINT64 opcode)  { return BIT(opcode, 36, 8); }
static inline unsigned  op_get_cond_ureg(UINT64 opcode) { return BIT(opcode, 31, 5); }
static inline unsigned  op_get_ureg_dst(UINT64 opcode)  { return BIT(opcode, 23, 8); }
static inline int       op_get_reladdr(UINT64 opcode)   { return sext32((UINT32)(opcode >> 27), 6); }
static inline unsigned  op_get_dmi(UINT64 opcode)       { return BIT(opcode, 41, 3); }
static inline unsigned  op_get_dmm(UINT64 opcode)       { return BIT(opcode, 38, 3); }
static inline unsigned  op_get_pmi(UINT64 opcode)       { return BIT(opcode, 30, 3); }
static inline unsigned  op_get_pmm(UINT64 opcode)       { return BIT(opcode, 27, 3); }
static inline unsigned  op_get_jump_b(UINT64 opcode)    { return BIT(opcode, 39); }
static inline unsigned  op_get_jump_la(UINT64 opcode)   { return BIT(opcode, 38); }
static inline unsigned  op_get_jump_j(UINT64 opcode)    { return BIT(opcode, 26); }
static inline unsigned  op_get_jump_e(UINT64 opcode)    { return BIT(opcode, 25); }
static inline unsigned  op_get_jump_ci(UINT64 opcode)   { return BIT(opcode, 24); }
static inline unsigned  op_get_rs(UINT64 opcode)        { return BIT(opcode, 12, 4); }
static inline unsigned  op_get_ra(UINT64 opcode)        { return BIT(opcode, 8, 4); }

static inline int float_get_unbiased_exponent(UINT32 f)
{
	return (int)((INT32)BIT(f, FLOAT_EXPONENT_SHIFT, FLOAT_EXPONENT_BITS) - FLOAT_EXPONENT_BIAS);
}

static inline UINT32 float_make_biased_exponent(int exponent)
{
	return (UINT32)((exponent + FLOAT_EXPONENT_BIAS) & ((1 << FLOAT_EXPONENT_BITS) - 1)) << FLOAT_EXPONENT_SHIFT;
}

// -----------------------------------------------------------------------------
// memory

static void CHANGE_PC(UINT32 newpc);
static void CHANGE_PC_DELAYED(UINT32 newpc);
static void sharc_iop_delayed_w(UINT32 reg, UINT32 data, int cycles);
static UINT32 iop_r(UINT32 offset);
static void iop_w(UINT32 offset, UINT32 data);
static void external_dma_write(UINT32 address, UINT64 data);

// a pm block holds 0x5000 48-bit words in 0x7800 data words:
// 0 012 0h 0l 1h
// 1 453 2h 2l 1l
// 2 678 3h 3l 4h
// 3 ab9 5h 5l 4l
// 4 cde 6h 6l 7h
static inline UINT64 pm_r(UINT32 *block, UINT32 offset)
{
	UINT32 slot = offset >> 12;
	UINT32 base = (offset & 0xfff) + (slot >> 1) * (3 << 12);
	if (slot & 1)
		return ((UINT64)block[base + 0x2000] << 16) | (block[base + 0x1000] & 0xffff);
	else
		return ((UINT64)block[base] << 16) | (block[base + 0x1000] >> 16);
}

static inline void pm_w(UINT32 *block, UINT32 offset, UINT64 data, UINT64 mem_mask)
{
	UINT32 slot = offset >> 12;
	UINT32 base = (offset & 0xfff) + (slot >> 1) * (3 << 12);
	if (slot & 1)
	{
		if (mem_mask & 0xffff)
			block[base + 0x1000] = (block[base + 0x1000] & 0xffff0000) | (UINT32)(data & 0xffff);
		block[base + 0x2000] = (block[base + 0x2000] & ~(UINT32)(mem_mask >> 16)) | (UINT32)((data & mem_mask) >> 16);
	}
	else
	{
		block[base] = (block[base] & ~(UINT32)(mem_mask >> 16)) | (UINT32)((data & mem_mask) >> 16);
		if (mem_mask & 0xffff)
			block[base + 0x1000] = (block[base + 0x1000] & 0xffff) | (UINT32)((data & 0xffff) << 16);
	}
}

// program space: block 0 at 0x20000-0x24fff, block 1 mirrored at 0x28000, 0x30000 and 0x38000
static inline UINT32 *pm_block(UINT32 address, UINT32 *offset)
{
	if ((address & 0xfe0000) != 0x20000) return NULL;
	UINT32 o = address & 0x7fff;
	if (o > 0x4fff) return NULL;
	*offset = o;
	return sharc_blocks[(address & 0x18000) ? 1 : 0];
}

static inline UINT64 pm_read48(UINT32 address)
{
	UINT32 o;
	UINT32 *b = pm_block(address, &o);
	return b ? pm_r(b, o) : 0;
}

static inline void pm_write48(UINT32 address, UINT64 data)
{
	UINT32 o;
	UINT32 *b = pm_block(address, &o);
	if (b) pm_w(b, o, data, ~(UINT64)0);
}

// 32-bit data on the pm bus uses its upper 32 bits
static inline UINT32 pm_read32(UINT32 address)
{
	return (UINT32)(pm_read48(address) >> 16);
}

static inline void pm_write32(UINT32 address, UINT32 data)
{
	UINT32 o;
	UINT32 *b = pm_block(address, &o);
	if (b) pm_w(b, o, (UINT64)data << 16, 0x0000ffffffff0000ULL);
}

// data space: iop registers, normal words (block 0 at 0x20000, block 1 mirrored at 0x28000-0x3ffff),
// short words (block 0 at 0x40000, block 1 mirrored at 0x50000-0x7ffff), external from 0x400000
static UINT32 dm_read32(UINT32 address)
{
	if (address < 0x100) return iop_r(address);

	if ((address & 0xfe0000) == 0x20000)
		return sharc_blocks[(address & 0x18000) ? 1 : 0][address & 0x7fff];

	if ((address & 0xfc0000) == 0x40000) {
		UINT32 *b = sharc_blocks[(address & 0x30000) ? 1 : 0];
		UINT32 k = address & 0xffff;
		UINT32 v = (b[k >> 1] >> ((k & 1) * 16)) & 0xffff;
		return m_dm_short_se ? (UINT32)(INT32)(INT16)v : v;
	}

	if (address >= 0x400000 && sharc_ext_read) return sharc_ext_read(address);

	return 0;
}

static void dm_write32(UINT32 address, UINT32 data)
{
	if (address < 0x100) {
		iop_w(address, data);
		return;
	}

	if ((address & 0xfe0000) == 0x20000) {
		sharc_blocks[(address & 0x18000) ? 1 : 0][address & 0x7fff] = data;
		return;
	}

	if ((address & 0xfc0000) == 0x40000) {
		UINT32 *b = sharc_blocks[(address & 0x30000) ? 1 : 0];
		UINT32 k = address & 0xffff;
		INT32 sh = (k & 1) * 16;
		b[k >> 1] = (b[k >> 1] & ~(0xffff << sh)) | ((data & 0xffff) << sh);
		return;
	}

	if (address >= 0x400000 && sharc_ext_write) sharc_ext_write(address, data);
}

// -----------------------------------------------------------------------------

static void CHANGE_PC(UINT32 newpc)
{
	m_core->pc = newpc;
	m_core->daddr = newpc;
	m_core->faddr = newpc + 1;
	m_core->nfaddr = newpc + 2;
}

static void CHANGE_PC_DELAYED(UINT32 newpc)
{
	m_core->nfaddr = newpc;

	m_core->delay_slot1 = m_core->pc;
	m_core->delay_slot2 = m_core->daddr;
}

#include "sharc_protos.inc"
static void check_interrupts();

static void sharc_iop_delayed_write_callback()
{
	switch (m_core->iop_delayed_reg)
	{
		case 0x1c:
			if (m_core->iop_delayed_data & 0x1) sharc_dma_exec(6);
			break;

		case 0x1d:
			if (m_core->iop_delayed_data & 0x1) sharc_dma_exec(7);
			break;
	}

	m_core->iop_delayed_cycles = 0;
}

static void sharc_iop_delayed_w(UINT32 reg, UINT32 data, int cycles)
{
	m_core->iop_delayed_reg = reg;
	m_core->iop_delayed_data = data;
	m_core->iop_delayed_cycles = cycles;
}

static UINT32 iop_r(UINT32 offset)
{
	switch (offset)
	{
		case 0x00: return 0;					// system configuration
		case 0x37: return m_core->dma_status;	// dma status
	}

	return 0;
}

static void iop_w(UINT32 offset, UINT32 data)
{
	switch (offset)
	{
		case 0x00: m_core->syscon = data; break;
		case 0x02: break;		// external memory wait state configuration
		case 0x04:				// external port dma buffer 0
			external_dma_write(m_core->extdma_shift, data);
			m_core->extdma_shift++;
			if (m_core->extdma_shift == 3) m_core->extdma_shift = 0;
			break;

		case 0x08: case 0x09: case 0x0a: case 0x0b:		// message registers
		case 0x0c: case 0x0d: case 0x0e: case 0x0f:
		case 0x14: case 0x17:
		case 0x20:
			break;

		// dma 6
		case 0x1c:
			m_core->dma[6].control = data;
			if (data & 0x1) sharc_iop_delayed_w(0x1c, data, 1);
			break;

		case 0x40: m_core->dma[6].int_index = data; return;
		case 0x41: m_core->dma[6].int_modifier = data; return;
		case 0x42: m_core->dma[6].int_count = data; return;
		case 0x43: m_core->dma[6].chain_ptr = data; return;
		case 0x44: m_core->dma[6].gen_purpose = data; return;
		case 0x45: m_core->dma[6].ext_index = data; return;
		case 0x46: m_core->dma[6].ext_modifier = data; return;
		case 0x47: m_core->dma[6].ext_count = data; return;

		// dma 7
		case 0x1d:
			m_core->dma[7].control = data;
			if (data & 0x1) sharc_iop_delayed_w(0x1d, data, 30);
			break;

		case 0x48: m_core->dma[7].int_index = data; return;
		case 0x49: m_core->dma[7].int_modifier = data; return;
		case 0x4a: m_core->dma[7].int_count = data; return;
		case 0x4b: m_core->dma[7].chain_ptr = data; return;
		case 0x4c: m_core->dma[7].gen_purpose = data; return;
		case 0x4d: m_core->dma[7].ext_index = data; return;
		case 0x4e: m_core->dma[7].ext_modifier = data; return;
		case 0x4f: m_core->dma[7].ext_count = data; return;
	}
}

static void external_dma_write(UINT32 address, UINT64 data)
{
	// the 17-bit index registers are offset by 0x20000, the first internal ram location
	UINT32 index = (m_core->dma[6].int_index & 0x1ffff) | 0x20000;
	unsigned mswf = BIT(m_core->dma[6].control, 8);
	unsigned pmode = BIT(m_core->dma[6].control, 6, 2);
	unsigned dtype = BIT(m_core->dma[6].control, 5);

	switch (pmode)
	{
		case 0:		// no packing
			if (dtype)
				pm_write32(index, (UINT32)data);
			else
				dm_write32(index, (UINT32)data);

			m_core->dma[6].int_index += m_core->dma[6].int_modifier;
			break;

		case 2:		// 16/48 packing
		{
			unsigned word = address % 3;
			unsigned shift = (mswf ? (2 - word) : word) * 16;

			UINT64 r = pm_read48(index);
			r &= ~((UINT64)0xffff << shift);
			r |= (data & 0xffff) << shift;

			pm_write48(index, r);

			if (word == 2) m_core->dma[6].int_index += m_core->dma[6].int_modifier;
			break;
		}
	}
}

#include "sharc_core.inc"

#include "sharc_table.inc"

static void build_opcode_table()
{
	INT32 num_ops = sizeof(s_sharc_opcode_table) / sizeof(s_sharc_opcode_table[0]);

	for (INT32 i = 0; i < 512; i++)
	{
		m_sharc_op[i] = sharcop_unimplemented;

		UINT16 op = i << 7;

		for (INT32 j = 0; j < num_ops; j++)
		{
			if ((s_sharc_opcode_table[j].op_mask & op) == s_sharc_opcode_table[j].op_bits)
			{
				m_sharc_op[i] = s_sharc_opcode_table[j].handler;
				break;
			}
		}
	}
}

// -----------------------------------------------------------------------------
// interface

void sharcSetReadHandler(UINT32 (*read)(UINT32)) { sharc_ext_read = read; }
void sharcSetWriteHandler(void (*write)(UINT32, UINT32)) { sharc_ext_write = write; }
void sharcSetFlagOutHandler(void (*flag)(INT32, INT32)) { sharc_flag_out_cb = flag; }

void sharcInit(INT32 boot_mode)
{
	sharc_boot_mode = boot_mode;

	memset(m_core, 0, sizeof(sharc_internal_state));
	sharc_blocks[0] = (UINT32*)BurnMalloc(0x8000 * sizeof(UINT32));
	sharc_blocks[1] = (UINT32*)BurnMalloc(0x8000 * sizeof(UINT32));

	build_opcode_table();

	sharc_ext_read = NULL;
	sharc_ext_write = NULL;
	sharc_flag_out_cb = NULL;
	sharc_total_cycles = 0;
}

void sharcExit()
{
	BurnFree(sharc_blocks[0]);
	BurnFree(sharc_blocks[1]);
	sharc_ext_read = NULL;
	sharc_ext_write = NULL;
	sharc_flag_out_cb = NULL;
}

void sharcReset()
{
	memset(sharc_blocks[0], 0, 0x8000 * sizeof(UINT32));
	memset(sharc_blocks[1], 0, 0x8000 * sizeof(UINT32));

	for (INT32 i = 0; i < 12; i++) memset(&m_core->dma_op[i], 0, sizeof(SHARC_DMA_OP));
	m_core->dma_status = 0;
	m_core->iop_delayed_cycles = 0;
	m_core->systemreg_latency_cycles = 0;
	m_core->dm_short_se = 0;

	// host boot: the host writes the boot program through the external port
	m_core->dma[6].int_index	= 0x20000;
	m_core->dma[6].int_modifier	= 1;
	m_core->dma[6].int_count	= 0x100;
	m_core->dma[6].ext_index	= 0x400000;
	m_core->dma[6].ext_modifier	= 1;
	m_core->dma[6].ext_count	= 0x600;
	m_core->dma[6].control		= 0xa1;

	m_core->pc = 0x20004;
	m_core->extdma_shift = 0;
	m_core->daddr = m_core->pc + 1;
	m_core->faddr = m_core->daddr + 1;
	m_core->nfaddr = m_core->faddr + 1;

	m_core->idle = 0;
	m_core->mode1 = 0x00000000;
	m_core->mode2 &= 0xf0000000;
	m_core->astat &= FLG0 | FLG1 | FLG2 | FLG3;
	m_core->stky = PCEM | SSEM | LSEM;
	m_core->irptl = 0x0000;
	m_core->imask = 0x0003;
	m_core->ustat1 = 0x0000;
	m_core->ustat2 = 0x0000;

	m_core->pcstkp = 0;
	m_core->lstkp = 0;
	m_core->pcstk = 0x00ffffff;
	m_core->curlcntr = 0xffffffff;
	m_core->lcntr = m_core->lcstack[0];
	m_core->laddr.unpack(0xffffffff);
	m_core->status_stkp = 0;
	m_core->interrupt_active = 0;

	m_core->syscon = 0x00000010;
	m_core->sysstat &= 0x00000ff0;
	m_core->iop_write_num = 0;
	m_core->iop_data = 0;
}

void sharcSetIRQLine(INT32 line, INT32 state)
{
	if (line >= 0 && line <= 2) {
		if (state)
			m_core->irq_pending |= 1 << (8 - line);
		else
			m_core->irq_pending &= ~(1 << (8 - line));
	}
}

void sharcSetFlagInput(INT32 num, INT32 state)
{
	if (num < 0 || num > 3) return;
	m_core->flag[num] = state ? 1 : 0;
}

void sharcExternalIopWrite(UINT32 address, UINT32 data)
{
	// host packing mode sets the external bus width (16/32), the dma buffer handles its own packing
	if ((m_core->syscon & 0x10) && address != 0x04) {
		if ((m_core->iop_write_num++ & 1) == 0) {
			m_core->iop_data = data & 0xffff;
			return;
		}
		m_core->iop_data |= (data & 0xffff) << 16;
	} else {
		m_core->iop_data = data;
	}

	if (address == 0x1c) {
		m_core->dma[6].control = m_core->iop_data;
	} else {
		dm_write32(address, m_core->iop_data);
	}
}

void sharcExternalDmaWrite(UINT32 address, UINT64 data)
{
	external_dma_write(address, data);
}

static void check_interrupts()
{
	if ((m_core->imask & m_core->irq_pending) && (m_core->mode1 & MODE1_IRPTEN) && !m_core->interrupt_active &&
		m_core->pc != m_core->delay_slot1 && m_core->pc != m_core->delay_slot2)
	{
		int which = 0;
		for (int i = 0; i < 32; i++)
		{
			if (BIT(m_core->irq_pending, i))
				break;
			which++;
		}

		PUSH_PC();
		if (m_core->idle)
			m_core->pcstk = m_core->pc + 1;
		else
			m_core->pcstk = m_core->daddr;

		m_core->irptl |= 1 << which;

		if (which >= 6 && which <= 8)
			PUSH_STATUS_STACK();

		CHANGE_PC(0x20000 + (which * 0x4));

		m_core->active_irq_num = which;
		m_core->irq_pending &= ~(1 << which);

		m_core->interrupt_active = 1;
	}
}

static inline void sharc_tick_timers()
{
	if (m_core->iop_delayed_cycles > 0 && --m_core->iop_delayed_cycles == 0)
		sharc_iop_delayed_write_callback();
}

// The copro programs wait for the fifos in a loop on a flag input: a one nop "do until" loop or
// a jump to itself. Only an outside write changes a flag input, never during a run: the rest of
// the run is spent in the loop, it's skipped when nothing else ticks
static inline INT32 sharc_flag_cond(UINT32 cond)
{
	cond &= 0x0f;
	return cond >= 0x09 && cond <= 0x0c;
}

static INT32 sharc_spinning()
{
	if (m_core->daddr != m_core->pc) return 0;
	if ((m_core->dma_status & ((1 << 6) | (1 << 7))) || m_core->iop_delayed_cycles > 0 || m_core->systemreg_latency_cycles > 0 || m_core->irq_pending) return 0;

	UINT64 op = m_core->opcode;

	if (op == 0) {
		return (m_core->pc == m_core->laddr.addr) && (m_core->laddr.loop_type == 0) && !(m_core->stky & LSEM) &&
			(TOP_PC() == m_core->pc) && sharc_flag_cond(m_core->laddr.code);
	}

	// relative jump to itself, no delay, no loop abort, no interrupt clear
	return ((op & ~((UINT64)0x1f << 33)) == ((UINT64)0x0700 << 32)) && sharc_flag_cond(op_get_cond(op));
}

INT32 sharcRun(INT32 cycles)
{
	m_core->icount = cycles;
	sharc_cycles_start = cycles;
	sharc_end_run = 0;

	if (m_core->write_stalled) m_core->icount = 0;

	if (m_core->idle && m_core->irq_pending == 0)
	{
		// run active dmas even while idling
		INT32 dma_count = m_core->icount;
		while ((dma_count > 0) && (m_core->dma_status & ((1 << 6) | (1 << 7))))
		{
			dma_run_cycle(6);
			dma_run_cycle(7);
			dma_count--;
		}

		while (m_core->icount > 0 && m_core->iop_delayed_cycles > 0) {
			sharc_tick_timers();
			m_core->icount--;
		}

		m_core->icount = 0;
	}

	if (m_core->irq_pending != 0)
	{
		check_interrupts();
		m_core->idle = 0;
	}

	while (m_core->icount > 0 && !m_core->idle && !m_core->write_stalled)
	{
		m_core->pc = m_core->daddr;
		m_core->daddr = m_core->faddr;
		m_core->faddr = m_core->nfaddr;
		m_core->nfaddr++;

		m_core->astat_old_old_old = m_core->astat_old_old;
		m_core->astat_old_old = m_core->astat_old;
		m_core->astat_old = m_core->astat;

		m_core->opcode = pm_read48(m_core->pc);

		// handle looping
		if (!(m_core->stky & LSEM) && (m_core->pc == m_core->laddr.addr))
		{
			switch (m_core->laddr.loop_type)
			{
				case 0:		// arithmetic condition-based
				{
					if ((m_core->pc - TOP_PC()) > 2)
						m_core->astat = m_core->astat_old_old_old;

					if (DO_CONDITION_CODE(m_core->laddr.code))
					{
						POP_LOOP();
						POP_PC();
					}
					else
					{
						CHANGE_PC(TOP_PC());
					}

					m_core->astat = m_core->astat_old;
					break;
				}
				case 1:		// counter-based, length 1
				case 2:		// counter-based, length 2
				case 3:		// counter-based, length >2
				{
					--m_core->curlcntr;
					if (m_core->curlcntr == 0)
					{
						POP_LOOP();
						POP_PC();
					}
					else
					{
						CHANGE_PC(TOP_PC());
					}
				}
			}
		}

		m_sharc_op[(m_core->opcode >> 39) & 0x1ff]();

		// system register latency effect
		if (m_core->systemreg_latency_cycles > 0)
		{
			--m_core->systemreg_latency_cycles;
			if (m_core->systemreg_latency_cycles <= 0)
				systemreg_write_latency_effect();
		}

		if (!m_core->write_stalled)
		{
			dma_run_cycle(6);
			dma_run_cycle(7);
		}

		sharc_tick_timers();

		--m_core->icount;

		if (sharc_end_run) break;

		if (m_core->icount > 0 && sharc_spinning()) m_core->icount = 0;
	}

	INT32 ran = sharc_cycles_start - ((m_core->icount > 0) ? m_core->icount : 0);
	if (m_core->idle || m_core->write_stalled) ran = sharc_cycles_start;	// the rest of the slice is spent idle
	if (sharc_end_run && !m_core->idle) ran = sharc_cycles_start - m_core->icount;

	sharc_total_cycles += ran;
	m_core->icount = 0;
	sharc_cycles_start = 0;

	return ran;
}

void sharcRunEnd()
{
	sharc_end_run = 1;
}

void sharcIdle(INT32 cycles)
{
	sharc_total_cycles += cycles;
}

INT32 sharcTotalCycles()
{
	return sharc_total_cycles + (sharc_cycles_start - m_core->icount);
}

void sharcNewFrame()
{
	sharc_total_cycles = 0;
}

UINT32 sharcGetPC()
{
	return m_core->pc;
}

INT32 sharcScan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		struct BurnArea ba;

		ba.Data		= m_core;
		ba.nLen		= sizeof(sharc_internal_state);
		ba.nAddress	= 0;
		ba.szName	= (char*)"sharc regs";
		BurnAcb(&ba);

		ba.Data		= sharc_blocks[0];
		ba.nLen		= 0x8000 * sizeof(UINT32);
		ba.nAddress	= 0;
		ba.szName	= (char*)"sharc block 0";
		BurnAcb(&ba);

		ba.Data		= sharc_blocks[1];
		ba.nLen		= 0x8000 * sizeof(UINT32);
		ba.nAddress	= 0;
		ba.szName	= (char*)"sharc block 1";
		BurnAcb(&ba);

		SCAN_VAR(sharc_total_cycles);
	}

	return 0;
}
