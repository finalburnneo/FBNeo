// FinalBurn Neo TMS320C25 / Namco C71 DSP core
// Ported from the MAME tms320c2x core
// license:BSD-3-Clause
// copyright-holders:Tony La Porta

/**************************************************************************\
* Texas Instruments TMS320C2x DSP Emulator
*
* Copyright Tony La Porta
* Written for the MAME project.
*
*  Note: This is a word based microcontroller, with addressing
*        architecture based on the Harvard addressing scheme.
*
*  Only the TMS320C25 variant is supported here (8 level stack, 8 ARs,
*  4K word internal ROM, B0 configurable as program memory at 0xff00)
\**************************************************************************/

#include "burnint.h"
#include "tms32025.h"

#define CLK 4	/* 1 cycle equals 4 clock ticks */

union tms_pair {
	struct { UINT8 l, h, h2, h3; } b;
	struct { UINT16 l, h; } w;
	UINT32 d;
	INT32 sd;
};

struct tms32025_state
{
	// registers (start of scanned area)
	UINT16	PREVPC;
	UINT16	PC;
	UINT16	PFC;
	UINT16	STR0, STR1;
	UINT8	IFR;
	UINT8	RPTC;
	tms_pair ACC;
	tms_pair Preg;
	UINT16	Treg;
	UINT16	AR[8];
	UINT16	STACK[8];
	tms_pair ALU;
	UINT16	drr, dxr, tim, prd, imr, greg;
	UINT16	timerover;
	tms_pair opcode;
	INT32	idle;
	INT32	hold;
	INT32	external_mem_access;
	INT32	init_load_addr;
	INT32	dec_cycles;
	tms_pair oldacc;
	UINT32	memaccess;
	INT32	waiting_for_serial_frame;
	INT32	reset_line;

	UINT16	b0[0x100];
	UINT16	b1[0x100];
	UINT16	b2[0x20];

	INT32	icount;
	INT32	cycles_start;
	INT64	total_cycles;
	INT32	end_run;
	// end of scanned area
	UINT8	scan_end;

	UINT16 *internal_rom;

	UINT16 *prg_r[0x100];
	UINT16 *prg_w[0x100];
	UINT16 *data_r[0x100];
	UINT16 *data_w[0x100];

	UINT16 (*prg_read)(UINT32);
	void   (*prg_write)(UINT32, UINT16);
	UINT16 (*data_read)(UINT32);
	void   (*data_write)(UINT32, UINT16);
	UINT16 (*io_read)(UINT32);
	void   (*io_write)(UINT32, UINT16);

	UINT16 (*bio_in)();
	UINT16 (*hold_in)();
	void   (*hold_ack_out)(UINT16);
	void   (*xf_out)(UINT16);
	UINT16 (*dr_in)();
	void   (*dx_out)(UINT16);
};

static tms32025_state *cpus[TMS32025_MAX_CPU] = { NULL, NULL };
static tms32025_state *T = NULL;
static INT32 nActive = -1;

static const UINT16 fixed_STR1 = 0x0180;
static const UINT32 stack_limit = 7;

/****************************************************************************
 *******  The following is the Status (Flag) register 0 definition.  ********
| 15 | 14 | 13 | 12 |  11 | 10 |   9  | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
| <----ARP---> | OV | OVM |  1 | INTM | <--------------DP---------------> | */

#define ARP_REG     0xe000
#define OV_FLAG     0x1000
#define OVM_FLAG    0x0800
#define INTM_FLAG   0x0200
#define DP_REG      0x01ff

/*** Status (Flag) register 1 definition for TMS320C25. *********************
| 15 | 14 | 13 |  12  | 11 |  10 | 9 | 8 | 7 |  6 |  5  |  4 |  3 |  2  | 1 | 0  |
| <----ARB---> | CNF0 | TC | SXM | C | 1 | 1 | HM | FSM | XF | FO | TXM | <-PM-> | */

#define ARB_REG     0xe000
#define CNF0_REG    0x1000
#define TC_FLAG     0x0800
#define SXM_FLAG    0x0400
#define C_FLAG      0x0200
#define HM_FLAG     0x0040
#define FSM_FLAG    0x0020
#define XF_FLAG     0x0010
#define FO_FLAG     0x0008
#define TXM_FLAG    0x0004
#define PM_REG      0x0003

#define OV      ( T->STR0 & OV_FLAG)
#define OVM     ( T->STR0 & OVM_FLAG)
#define INTM    ( T->STR0 & INTM_FLAG)
#define ARP     ((T->STR0 & ARP_REG) >> 13)
#define DP      ((T->STR0 & DP_REG) << 7)
#define ARB     ( T->STR1 & ARB_REG)
#define CNF0    ( T->STR1 & CNF0_REG)
#define TC      ( T->STR1 & TC_FLAG)
#define SXM     ( T->STR1 & SXM_FLAG)
#define CARRY   ( T->STR1 & C_FLAG)
#define HM      ( T->STR1 & HM_FLAG)
#define FSM     ( T->STR1 & FSM_FLAG)
#define XF      ( T->STR1 & FSM_FLAG)
#define FO      ( T->STR1 & FO_FLAG)
#define TXM     ( T->STR1 & TXM_FLAG)
#define PM      ( T->STR1 & PM_REG)

#define DMA     (DP | (T->opcode.b.l & 0x7f))
#define DMApg0  (T->opcode.b.l & 0x7f)
#define IND     T->AR[ARP]

/****************************************************************************
 *  Memory access
 ****************************************************************************/

static inline UINT16 prg_read_word(UINT32 a)
{
	a &= 0xffff;
	UINT16 *p = T->prg_r[a >> 8];
	if (p) return p[a & 0xff];
	if (T->prg_read) return T->prg_read(a);
	return 0;
}

static inline void prg_write_word(UINT32 a, UINT16 d)
{
	a &= 0xffff;
	UINT16 *p = T->prg_w[a >> 8];
	if (p) { p[a & 0xff] = d; return; }
	if (T->prg_write) T->prg_write(a, d);
}

#define M_RDOP(a)	prg_read_word(a)

static UINT16 internal_page0_r(UINT32 a)
{
	switch (a)
	{
		case 0: return T->drr;
		case 1: return T->dxr;
		case 2: return T->tim;
		case 3: return T->prd;
		case 4: return T->imr;
		case 5: return T->greg;
	}
	if (a >= 0x60 && a < 0x80) return T->b2[a - 0x60];
	return 0;
}

static void internal_page0_w(UINT32 a, UINT16 d)
{
	switch (a)
	{
		case 0: T->drr = d; return;
		case 1:
			T->dxr = d;
			if (TXM) {
				if (FSM)
					T->waiting_for_serial_frame = 1;
				else
					T->IFR |= 0x20;
			}
			return;
		case 2: T->tim = d; return;
		case 3: T->prd = d; return;
		case 4: T->imr = d; return;
		case 5: T->greg = d; return;
	}
	if (a >= 0x60 && a < 0x80) T->b2[a - 0x60] = d;
}

static inline UINT16 data_read_word(UINT32 a)
{
	a &= 0xffff;
	UINT16 *p = T->data_r[a >> 8];
	if (p) return p[a & 0xff];
	if (a < 0x100) return internal_page0_r(a);
	if (a < 0x400) return 0; // B0 when configured as program memory
	if (T->data_read) return T->data_read(a);
	return 0;
}

static inline void data_write_word(UINT32 a, UINT16 d)
{
	a &= 0xffff;
	UINT16 *p = T->data_w[a >> 8];
	if (p) { p[a & 0xff] = d; return; }
	if (a < 0x100) { internal_page0_w(a, d); return; }
	if (a < 0x400) return;
	if (T->data_write) T->data_write(a, d);
}

static inline UINT16 io_read_word(UINT32 a)
{
	if (T->io_read) return T->io_read(a & 0xf);
	return 0;
}

static inline void io_write_word(UINT32 a, UINT16 d)
{
	if (T->io_write) T->io_write(a & 0xf, d);
}

static void config_b0(INT32 as_program)
{
	if (as_program) {
		T->prg_r[0xff] = T->b0;
		T->prg_w[0xff] = T->b0;
		T->data_r[0x02] = NULL;
		T->data_w[0x02] = NULL;
	} else {
		T->prg_r[0xff] = NULL;
		T->prg_w[0xff] = NULL;
		T->data_r[0x02] = T->b0;
		T->data_w[0x02] = T->b0;
	}
}

/****************************************************************************
 *  Helpers
 ****************************************************************************/

static inline void CLR0(UINT16 flag) { T->STR0 &= ~flag; T->STR0 |= 0x0400; }
static inline void SET0(UINT16 flag) { T->STR0 |=  flag; T->STR0 |= 0x0400; }
static inline void CLR1(UINT16 flag) { T->STR1 &= ~flag; T->STR1 |= fixed_STR1; }
static inline void SET1(UINT16 flag) { T->STR1 |=  flag; T->STR1 |= fixed_STR1; }

static inline void MODIFY_DP(int data)
{
	T->STR0 &= ~DP_REG;
	T->STR0 |= (data & DP_REG);
	T->STR0 |= 0x0400;
}

static inline void MODIFY_PM(int data)
{
	T->STR1 &= ~PM_REG;
	T->STR1 |= (data & PM_REG);
	T->STR1 |= fixed_STR1;
}

static inline void MODIFY_ARP(int data)
{
	T->STR1 &= ~ARB_REG;
	T->STR1 |= (T->STR0 & ARP_REG);
	T->STR1 |= fixed_STR1;
	T->STR0 &= ~ARP_REG;
	T->STR0 |= ((data << 13) & ARP_REG);
	T->STR0 |= 0x0400;
}

static UINT16 reverse_carry_add(UINT16 arg0, UINT16 arg1)
{
	UINT16 result = 0;
	int carry = 0;
	for (int count = 0; count < 16; count++)
	{
		int sum = (arg0 >> 15) + (arg1 >> 15) + carry;
		result = (result << 1) | (sum & 1);
		carry = sum >> 1;
		arg0 <<= 1;
		arg1 <<= 1;
	}
	return result;
}

static inline void MODIFY_AR_ARP_EX(INT32 ignore_arp)
{
	switch (T->opcode.b.l & 0x70)
	{
		case 0x00: break;
		case 0x10: T->AR[ARP]--; break;
		case 0x20: T->AR[ARP]++; break;
		case 0x30: break;
		case 0x40: T->AR[ARP] = reverse_carry_add(T->AR[ARP], -T->AR[0]); break;
		case 0x50: T->AR[ARP] -= T->AR[0]; break;
		case 0x60: T->AR[ARP] += T->AR[0]; break;
		case 0x70: T->AR[ARP] += reverse_carry_add(T->AR[ARP], T->AR[0]); break;
	}

	if (!ignore_arp)
	{
		if (T->opcode.b.l & 8)
		{
			MODIFY_ARP((T->opcode.b.l & 7));
		}
	}
}

#define MODIFY_AR_ARP()	MODIFY_AR_ARP_EX(0)

static inline void CALCULATE_ADD_CARRY()
{
	if ((UINT32)T->oldacc.d > (UINT32)T->ACC.d) SET1(C_FLAG);
	else CLR1(C_FLAG);
}

static inline void CALCULATE_SUB_CARRY()
{
	if ((UINT32)T->oldacc.d < (UINT32)T->ACC.d) CLR1(C_FLAG);
	else SET1(C_FLAG);
}

static inline void CALCULATE_ADD_OVERFLOW(INT32 addval)
{
	if ((INT32)((T->ACC.d ^ addval) & (T->oldacc.d ^ T->ACC.d)) < 0)
	{
		SET0(OV_FLAG);
		if (OVM)
		{
			T->ACC.d = ((INT32)T->oldacc.d < 0) ? 0x80000000 : 0x7fffffff;
		}
	}
}

static inline void CALCULATE_SUB_OVERFLOW(INT32 subval)
{
	if ((INT32)((T->oldacc.d ^ subval) & (T->oldacc.d ^ T->ACC.d)) < 0)
	{
		SET0(OV_FLAG);
		if (OVM)
		{
			T->ACC.d = ((INT32)T->oldacc.d < 0) ? 0x80000000 : 0x7fffffff;
		}
	}
}

static inline UINT16 POP_STACK()
{
	UINT16 const data = T->STACK[stack_limit];
	for (UINT32 i = stack_limit; 0 < i; --i)
		T->STACK[i] = T->STACK[i - 1];
	return data;
}

static inline void PUSH_STACK(UINT16 data)
{
	for (UINT32 i = 0; stack_limit > i; ++i)
		T->STACK[i] = T->STACK[i + 1];
	T->STACK[stack_limit] = data;
}

static inline void SHIFT_Preg_TO_ALU()
{
	switch (PM)
	{
		case 0: T->ALU.d = T->Preg.d; break;
		case 1: T->ALU.d = (T->Preg.d << 1); break;
		case 2: T->ALU.d = (T->Preg.d << 4); break;
		case 3: T->ALU.d = (T->Preg.d >> 6); if (T->Preg.d & 0x80000000) T->ALU.d |= 0xfc000000; break;
		default: break;
	}
}

static inline void GETDATA_EX(int shift, int signext, INT32 ignore_arp)
{
	if (T->opcode.b.l & 0x80)
		T->memaccess = IND;
	else
		T->memaccess = DMA;

	T->external_mem_access = (T->memaccess >= 0x800) ? 1 : 0;

	T->ALU.d = (UINT16)data_read_word(T->memaccess);
	if (signext) T->ALU.sd = (INT16)(UINT16)T->ALU.d;
	T->ALU.d <<= shift;

	if (T->opcode.b.l & 0x80) MODIFY_AR_ARP_EX(ignore_arp);
}

#define GETDATA(s, e)	GETDATA_EX(s, e, 0)

static inline void PUTDATA(UINT16 data)
{
	if (T->opcode.b.l & 0x80)
	{
		T->external_mem_access = (T->memaccess >= 0x800) ? 1 : 0;
		data_write_word(IND, data);
		MODIFY_AR_ARP();
	}
	else
	{
		T->external_mem_access = (T->memaccess >= 0x800) ? 1 : 0;
		data_write_word(DMA, data);
	}
}

static inline void PUTDATA_SST(UINT16 data)
{
	if (T->opcode.b.l & 0x80) T->memaccess = IND;
	else T->memaccess = DMApg0;

	T->external_mem_access = (T->memaccess >= 0x800) ? 1 : 0;

	if (T->opcode.b.l & 0x80) {
		T->opcode.b.l &= 0xf7;
		MODIFY_AR_ARP();
	}
	data_write_word(T->memaccess, data);
}

/****************************************************************************
 *  Instructions
 ****************************************************************************/

static void illegal()
{
//	bprintf(0, _T("TMS32025: PC = %04x, Illegal opcode = %04x\n"), (T->PC-1), T->opcode.w.l);
}

static void abst()
{
	if ((INT32)T->ACC.d < 0) {
		T->ACC.d = -T->ACC.d;
		if (T->ACC.d == 0x80000000) {
			SET0(OV_FLAG);
			if (OVM) T->ACC.d--;
		}
	}
	CLR1(C_FLAG);
}
static void add()
{
	T->oldacc.d = T->ACC.d;
	GETDATA((T->opcode.b.h & 0xf), SXM);
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
}
static void addc()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	if (CARRY) T->ACC.d++;
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	if (T->ACC.d == T->oldacc.d) {}
	else CALCULATE_ADD_CARRY();
}
static void addh()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	T->ACC.w.h += T->ALU.w.l;
	if ((UINT16)T->oldacc.w.h > (UINT16)T->ACC.w.h) {
		SET1(C_FLAG);
	}
	if ((INT16)((T->ACC.w.h ^ T->ALU.w.l) & (T->oldacc.w.h ^ T->ACC.w.h)) < 0) {
		SET0(OV_FLAG);
		if (OVM) T->ACC.w.h = ((INT16)T->oldacc.w.h < 0) ? 0x8000 : 0x7fff;
	}
}
static void addk()
{
	T->oldacc.d = T->ACC.d;
	T->ALU.d = (UINT8)T->opcode.b.l;
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
}
static void adds()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
}
static void addt()
{
	T->oldacc.d = T->ACC.d;
	GETDATA((T->Treg & 0xf), SXM);
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
}
static void adlk()
{
	T->oldacc.d = T->ACC.d;
	if (SXM) T->ALU.d =  (INT16)M_RDOP(T->PC);
	else     T->ALU.d = (UINT16)M_RDOP(T->PC);
	T->PC++;
	T->ALU.d <<= (T->opcode.b.h & 0xf);
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
}
static void adrk()
{
	T->AR[ARP] += T->opcode.b.l;
}
static void and_()
{
	GETDATA(0, 0);
	T->ACC.d &= T->ALU.d;
}
static void andk()
{
	T->oldacc.d = T->ACC.d;
	T->ALU.d = (UINT16)M_RDOP(T->PC);
	T->PC++;
	T->ALU.d <<= (T->opcode.b.h & 0xf);
	T->ACC.d &= T->ALU.d;
}
static void apac()
{
	T->oldacc.d = T->ACC.d;
	SHIFT_Preg_TO_ALU();
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
}
static void br()
{
	T->PC = M_RDOP(T->PC);
	MODIFY_AR_ARP();
}
static void bacc()
{
	T->PC = T->ACC.w.l;
}
static void banz()
{
	if (T->AR[ARP]) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bbnz()
{
	if (TC) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bbz()
{
	if (TC == 0) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bc()
{
	if (CARRY) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bgez()
{
	if (T->ACC.sd >= 0) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bgz()
{
	if (T->ACC.sd > 0) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bioz()
{
	UINT16 bio = (T->bio_in) ? T->bio_in() : 0xffff;
	if (bio != 0) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bit()
{
	GETDATA(0, 0);
	if (T->ALU.d & (0x8000 >> (T->opcode.b.h & 0xf))) SET1(TC_FLAG);
	else CLR1(TC_FLAG);
}
static void bitt()
{
	GETDATA(0, 0);
	if (T->ALU.d & (0x8000 >> (T->Treg & 0xf))) SET1(TC_FLAG);
	else CLR1(TC_FLAG);
}
static void blez()
{
	if (T->ACC.sd <= 0) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void blkd()
{
	if (T->init_load_addr) {
		T->PFC = M_RDOP(T->PC);
		T->PC++;
	}
	T->ALU.d = data_read_word(T->PFC);
	PUTDATA(T->ALU.d);
	T->PFC++;
	T->dec_cycles += (1*CLK);
}
static void blkp()
{
	if (T->init_load_addr) {
		T->PFC = M_RDOP(T->PC);
		T->PC++;
	}
	T->ALU.d = M_RDOP(T->PFC);
	PUTDATA(T->ALU.d);
	T->PFC++;
	T->dec_cycles += (2*CLK);
}
static void blz()
{
	if (T->ACC.sd < 0) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bnc()
{
	if (CARRY == 0) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bnv()
{
	if (OV == 0) T->PC = M_RDOP(T->PC);
	else {
		T->PC++;
		CLR0(OV_FLAG);
	}
	MODIFY_AR_ARP();
}
static void bnz()
{
	if (T->ACC.d != 0) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bv()
{
	if (OV) {
		T->PC = M_RDOP(T->PC);
		CLR0(OV_FLAG);
	}
	else T->PC++;
	MODIFY_AR_ARP();
}
static void bz()
{
	if (T->ACC.d == 0) T->PC = M_RDOP(T->PC);
	else T->PC++;
	MODIFY_AR_ARP();
}
static void cala()
{
	PUSH_STACK(T->PC);
	T->PC = T->ACC.w.l;
}
static void call()
{
	T->PC++;
	PUSH_STACK(T->PC);
	T->PC = M_RDOP(T->PC - 1);
	MODIFY_AR_ARP();
}
static void cmpl()
{
	T->ACC.d = (~T->ACC.d);
}
static void cmpr()
{
	switch (T->opcode.b.l & 3)
	{
		case 0:
			if ((UINT16)T->AR[ARP] == (UINT16)T->AR[0]) SET1(TC_FLAG);
			else CLR1(TC_FLAG);
			break;
		case 1:
			if ((UINT16)T->AR[ARP] <  (UINT16)T->AR[0]) SET1(TC_FLAG);
			else CLR1(TC_FLAG);
			break;
		case 2:
			if ((UINT16)T->AR[ARP]  > (UINT16)T->AR[0]) SET1(TC_FLAG);
			else CLR1(TC_FLAG);
			break;
		case 3:
			if ((UINT16)T->AR[ARP] != (UINT16)T->AR[0]) SET1(TC_FLAG);
			else CLR1(TC_FLAG);
			break;
	}
}
static void cnfd()
{
	if (T->STR1 & CNF0_REG) {
		config_b0(0);
		CLR1(CNF0_REG);
	}
}
static void cnfp()
{
	if (!(T->STR1 & CNF0_REG)) {
		config_b0(1);
		SET1(CNF0_REG);
	}
}
static void conf()
{
	// Disabled on TMS320C25
}
static void dint()
{
	SET0(INTM_FLAG);
}
static void dmov()
{
	GETDATA(0, 0);
	data_write_word(T->memaccess + 1, T->ALU.w.l);
}
static void eint()
{
	CLR0(INTM_FLAG);
}
static void fort()
{
	if (T->opcode.b.l & 1) SET1(FO_FLAG);
	else CLR1(FO_FLAG);
}
static void idle()
{
	CLR0(INTM_FLAG);
	T->idle = 1;
}
static void in()
{
	T->ALU.w.l = io_read_word(T->opcode.b.h & 0xf);
	PUTDATA(T->ALU.w.l);
}
static void lac()
{
	GETDATA((T->opcode.b.h & 0xf), SXM);
	T->ACC.d = T->ALU.d;
}
static void lack()
{
	T->ACC.d = (UINT8)T->opcode.b.l;
}
static void lact()
{
	GETDATA((T->Treg & 0xf), SXM);
	T->ACC.d = T->ALU.d;
}
static void lalk()
{
	if (SXM) T->ALU.d =  (INT16)M_RDOP(T->PC);
	else     T->ALU.d = (UINT16)M_RDOP(T->PC);
	T->PC++;
	T->ALU.d <<= (T->opcode.b.h & 0xf);
	T->ACC.d = T->ALU.d;
}
static void lar_ar()  { GETDATA(0, 0); T->AR[T->opcode.b.h & 7] = T->ALU.w.l; }
static void lark_ar() { T->AR[T->opcode.b.h & 7] = T->opcode.b.l; }
static void ldp()
{
	GETDATA(0, 0);
	MODIFY_DP(T->ALU.d & 0x1ff);
}
static void ldpk()
{
	MODIFY_DP(T->opcode.w.l & 0x1ff);
}
static void lph()
{
	GETDATA(0, 0);
	T->Preg.w.h = T->ALU.w.l;
}
static void lrlk()
{
	T->ALU.d = (UINT16)M_RDOP(T->PC);
	T->PC++;
	T->AR[T->opcode.b.h & 7] = T->ALU.w.l;
}
static void lst()
{
	GETDATA_EX(0, 0, 1);

	T->ALU.w.l &= (~INTM_FLAG);
	T->STR0 &= INTM_FLAG;
	T->STR0 |= T->ALU.w.l;
	T->STR0 |= 0x0400;
}
static void lst1()
{
	GETDATA_EX(0, 0, 1);

	T->STR1 = T->ALU.w.l | fixed_STR1;
	T->STR0 &= (~ARP_REG);
	T->STR0 |= (T->STR1 & ARB_REG);
}
static void lt()
{
	GETDATA(0, 0);
	T->Treg = T->ALU.w.l;
}
static void lta()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	T->Treg = T->ALU.w.l;
	SHIFT_Preg_TO_ALU();
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
}
static void ltd()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	T->Treg = T->ALU.w.l;
	data_write_word(T->memaccess+1, T->ALU.w.l);
	SHIFT_Preg_TO_ALU();
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
}
static void ltp()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	T->Treg = T->ALU.w.l;
	SHIFT_Preg_TO_ALU();
	T->ACC.d = T->ALU.d;
}
static void lts()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	T->Treg = T->ALU.w.l;
	SHIFT_Preg_TO_ALU();
	T->ACC.d -= T->ALU.d;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	CALCULATE_SUB_CARRY();
}
static void mac()
{
	T->oldacc.d = T->ACC.d;
	if (T->init_load_addr) {
		T->PFC = M_RDOP(T->PC);
		T->PC++;
	}
	SHIFT_Preg_TO_ALU();
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
	GETDATA(0, 0);
	T->Treg = T->ALU.w.l;
	T->Preg.d = (INT16)T->ALU.w.l * (INT16)M_RDOP(T->PFC);
	T->PFC++;
	T->dec_cycles += (2*CLK);
}
static void macd()
{
	T->oldacc.d = T->ACC.d;
	if (T->init_load_addr) {
		T->PFC = M_RDOP(T->PC);
		T->PC++;
	}
	SHIFT_Preg_TO_ALU();
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
	GETDATA(0, 0);
	if ((T->opcode.b.l & 0x80) || T->init_load_addr) {
		data_write_word(T->memaccess+1, T->ALU.w.l);
	}
	T->Treg = T->ALU.w.l;
	T->Preg.d = (INT16)T->ALU.w.l * (INT16)M_RDOP(T->PFC);
	T->PFC++;
	T->dec_cycles += (2*CLK);
}
static void mar()
{
	if (T->opcode.b.l & 0x80) MODIFY_AR_ARP();
}
static void mpy()
{
	GETDATA(0, 0);
	T->Preg.d = (INT16)T->ALU.w.l * (INT16)T->Treg;
}
static void mpya()
{
	T->oldacc.d = T->ACC.d;
	SHIFT_Preg_TO_ALU();
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
	GETDATA(0, 0);
	T->Preg.d = (INT16)T->ALU.w.l * (INT16)T->Treg;
}
static void mpyk()
{
	T->Preg.d = (INT16)T->Treg * ((INT16)(T->opcode.w.l << 3) >> 3);
}
static void mpys()
{
	T->oldacc.d = T->ACC.d;
	SHIFT_Preg_TO_ALU();
	T->ACC.d -= T->ALU.d;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	CALCULATE_SUB_CARRY();
	GETDATA(0, 0);
	T->Preg.d = (INT16)T->ALU.w.l * (INT16)T->Treg;
}
static void mpyu()
{
	GETDATA(0, 0);
	T->Preg.d = (UINT32)(UINT16)T->ALU.w.l * (UINT32)(UINT16)T->Treg;
}
static void neg()
{
	if (T->ACC.d == 0x80000000) {
		SET0(OV_FLAG);
		if (OVM) T->ACC.d = 0x7fffffff;
	}
	else T->ACC.d = -T->ACC.d;
	if (T->ACC.d) CLR1(C_FLAG);
	else SET1(C_FLAG);
}
static void norm()
{
	if (T->ACC.d != 0 && (INT32)(T->ACC.d ^ (T->ACC.d << 1)) >= 0)
	{
		CLR1(TC_FLAG);
		T->ACC.d <<= 1;
		MODIFY_AR_ARP();
	}
	else SET1(TC_FLAG);
}
static void or_()
{
	GETDATA(0, 0);
	T->ACC.w.l |= T->ALU.w.l;
}
static void ork()
{
	T->ALU.d = (UINT16)M_RDOP(T->PC);
	T->PC++;
	T->ALU.d <<= (T->opcode.b.h & 0xf);
	T->ACC.d |= (T->ALU.d);
}
static void out()
{
	GETDATA(0, 0);
	io_write_word(T->opcode.b.h & 0xf, T->ALU.w.l);
}
static void pac()
{
	SHIFT_Preg_TO_ALU();
	T->ACC.d = T->ALU.d;
}
static void pop()
{
	T->ACC.d = (UINT16)POP_STACK();
}
static void popd()
{
	T->ALU.d = (UINT16)POP_STACK();
	PUTDATA(T->ALU.w.l);
}
static void pshd()
{
	GETDATA(0, 0);
	PUSH_STACK(T->ALU.w.l);
}
static void push()
{
	PUSH_STACK(T->ACC.w.l);
}
static void rc()
{
	CLR1(C_FLAG);
}
static void ret()
{
	T->PC = POP_STACK();
}
static void rfsm()
{
	CLR1(FSM_FLAG);
}
static void rhm()
{
	CLR1(HM_FLAG);
}
static void rol()
{
	T->ALU.d = T->ACC.d;
	T->ACC.d <<= 1;
	if (CARRY) T->ACC.d |= 1;
	if (T->ALU.d & 0x80000000) SET1(C_FLAG);
	else CLR1(C_FLAG);
}
static void ror()
{
	T->ALU.d = T->ACC.d;
	T->ACC.d >>= 1;
	if (CARRY) T->ACC.d |= 0x80000000;
	if (T->ALU.d & 1) SET1(C_FLAG);
	else CLR1(C_FLAG);
}
static void rovm()
{
	CLR0(OVM_FLAG);
}
static void rpt()
{
	GETDATA(0, 0);
	T->RPTC = T->ALU.b.l;
	T->init_load_addr = 2;
}
static void rptk()
{
	T->RPTC = T->opcode.b.l;
	T->init_load_addr = 2;
}
static void rsxm()
{
	CLR1(SXM_FLAG);
}
static void rtc()
{
	CLR1(TC_FLAG);
}
static void rtxm()
{
	CLR1(TXM_FLAG);
}
static void rxf()
{
	CLR1(XF_FLAG);
	if (T->xf_out) T->xf_out(0);
}
static void sach()
{
	T->ALU.d = (T->ACC.d << (T->opcode.b.h & 7));
	PUTDATA(T->ALU.w.h);
}
static void sacl()
{
	T->ALU.d = (T->ACC.d << (T->opcode.b.h & 7));
	PUTDATA(T->ALU.w.l);
}
static void sar_ar() { PUTDATA(T->AR[T->opcode.b.h & 7]); }
static void sblk()
{
	T->oldacc.d = T->ACC.d;
	if (SXM) T->ALU.d =  (INT16)M_RDOP(T->PC);
	else     T->ALU.d = (UINT16)M_RDOP(T->PC);
	T->PC++;
	T->ALU.d <<= (T->opcode.b.h & 0xf);
	T->ACC.d -= T->ALU.d;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	CALCULATE_SUB_CARRY();
}
static void sbrk_ar()
{
	T->AR[ARP] -= T->opcode.b.l;
}
static void sc()
{
	SET1(C_FLAG);
}
static void sfl()
{
	T->ALU.d = T->ACC.d;
	T->ACC.d <<= 1;
	if (T->ALU.d & 0x80000000) SET1(C_FLAG);
	else CLR1(C_FLAG);
}
static void sfr()
{
	T->ALU.d = T->ACC.d;
	T->ACC.d >>= 1;
	if (SXM) {
		if (T->ALU.d & 0x80000000) T->ACC.d |= 0x80000000;
	}
	if (T->ALU.d & 1) SET1(C_FLAG);
	else CLR1(C_FLAG);
}
static void sfsm()
{
	SET1(FSM_FLAG);
}
static void shm()
{
	SET1(HM_FLAG);
}
static void sovm()
{
	SET0(OVM_FLAG);
}
static void spac()
{
	T->oldacc.d = T->ACC.d;
	SHIFT_Preg_TO_ALU();
	T->ACC.d -= T->ALU.d;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	CALCULATE_SUB_CARRY();
}
static void sph()
{
	SHIFT_Preg_TO_ALU();
	PUTDATA(T->ALU.w.h);
}
static void spl()
{
	SHIFT_Preg_TO_ALU();
	PUTDATA(T->ALU.w.l);
}
static void spm()
{
	MODIFY_PM((T->opcode.b.l & 3));
}
static void sqra()
{
	T->oldacc.d = T->ACC.d;
	SHIFT_Preg_TO_ALU();
	T->ACC.d += T->ALU.d;
	CALCULATE_ADD_OVERFLOW(T->ALU.d);
	CALCULATE_ADD_CARRY();
	GETDATA(0, 0);
	T->Treg = T->ALU.w.l;
	T->Preg.d = (INT16)T->ALU.w.l * (INT16)T->ALU.w.l;
}
static void sqrs()
{
	T->oldacc.d = T->ACC.d;
	SHIFT_Preg_TO_ALU();
	T->ACC.d -= T->ALU.d;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	CALCULATE_SUB_CARRY();
	GETDATA(0, 0);
	T->Treg = T->ALU.w.l;
	T->Preg.d = (INT16)T->ALU.w.l * (INT16)T->ALU.w.l;
}
static void sst()
{
	PUTDATA_SST(T->STR0);
}
static void sst1()
{
	PUTDATA_SST(T->STR1);
}
static void ssxm()
{
	SET1(SXM_FLAG);
}
static void stc()
{
	SET1(TC_FLAG);
}
static void stxm()
{
	SET1(TXM_FLAG);
}
static void sub()
{
	T->oldacc.d = T->ACC.d;
	GETDATA((T->opcode.b.h & 0xf), SXM);
	T->ACC.d -= T->ALU.d;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	CALCULATE_SUB_CARRY();
}
static void subb()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	if (CARRY == 0) T->ACC.d--;
	T->ACC.d -= T->ALU.d;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	if (T->ACC.d == T->oldacc.d) {}
	else CALCULATE_SUB_CARRY();
}
static void subc()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(15, SXM);
	T->ACC.d -= T->ALU.d;
	if ((INT32)((T->oldacc.d ^ T->ALU.d) & (T->oldacc.d ^ T->ACC.d)) < 0) {
		SET0(OV_FLAG);
	}
	CALCULATE_SUB_CARRY();
	if (T->oldacc.d >= T->ALU.d) {
		T->ALU.d = T->ACC.d;
		T->ACC.d = T->ACC.d << 1 | 1;
	}
	else {
		T->ALU.d = T->ACC.d;
		T->ACC.d = T->oldacc.d << 1;
	}
}
static void subh()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	T->ACC.w.h -= T->ALU.w.l;
	if ((UINT16)T->oldacc.w.h < (UINT16)T->ACC.w.h) {
		CLR1(C_FLAG);
	}
	if ((INT16)((T->oldacc.w.h ^ T->ALU.w.l) & (T->oldacc.w.h ^ T->ACC.w.h)) < 0) {
		SET0(OV_FLAG);
		if (OVM) T->ACC.w.h = ((INT16)T->oldacc.w.h < 0) ? 0x8000 : 0x7fff;
	}
}
static void subk()
{
	T->oldacc.d = T->ACC.d;
	T->ALU.d = (UINT8)T->opcode.b.l;
	T->ACC.d -= T->ALU.b.l;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	CALCULATE_SUB_CARRY();
}
static void subs()
{
	T->oldacc.d = T->ACC.d;
	GETDATA(0, 0);
	T->ACC.d -= T->ALU.w.l;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	CALCULATE_SUB_CARRY();
}
static void subt()
{
	T->oldacc.d = T->ACC.d;
	GETDATA((T->Treg & 0xf), SXM);
	T->ACC.d -= T->ALU.d;
	CALCULATE_SUB_OVERFLOW(T->ALU.d);
	CALCULATE_SUB_CARRY();
}
static void sxf()
{
	SET1(XF_FLAG);
	if (T->xf_out) T->xf_out(1);
}
static void tblr()
{
	if (T->init_load_addr) {
		T->PFC = T->ACC.w.l;
	}
	T->ALU.w.l = M_RDOP(T->PFC);
	if (CNF0 && ((UINT16)T->PFC >= 0xff00)) {}
	else T->dec_cycles += (1*CLK);
	PUTDATA(T->ALU.w.l);
	T->PFC++;
}
static void tblw()
{
	if (T->init_load_addr) {
		T->PFC = T->ACC.w.l;
	}
	T->dec_cycles += (1*CLK);
	GETDATA(0, 0);
	if (T->external_mem_access) T->dec_cycles += (1*CLK);
	prg_write_word(T->PFC, T->ALU.w.l);
	T->PFC++;
}
static void trap()
{
	PUSH_STACK(T->PC);
	T->PC = 0x001E;
}
static void xor_()
{
	GETDATA(0, 0);
	T->ACC.w.l ^= T->ALU.w.l;
}
static void xork()
{
	T->ALU.d = M_RDOP(T->PC);
	T->PC++;
	T->ALU.d <<= (T->opcode.b.h & 0xf);
	T->ACC.d ^= T->ALU.d;
}
static void zalh()
{
	GETDATA(0, 0);
	T->ACC.w.h = T->ALU.w.l;
	T->ACC.w.l = 0x0000;
}
static void zalr()
{
	GETDATA(0, 0);
	T->ACC.w.h = T->ALU.w.l;
	T->ACC.w.l = 0x8000;
}
static void zals()
{
	GETDATA(0, 0);
	T->ACC.w.l = T->ALU.w.l;
	T->ACC.w.h = 0x0000;
}

static void opcodes_CE() { }
static void opcodes_Dx() { }

/***********************************************************************
 *  Opcode Table (Cycles, Instruction)
 ***********************************************************************/

struct tms_opcode
{
	UINT8 cycles;
	void (*function)();
};

static const tms_opcode s_opcode_main[256] =
{
/*00*/ {1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },
/*08*/ {1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },{1*CLK, add   },
/*10*/ {1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },
/*18*/ {1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },{1*CLK, sub   },
/*20*/ {1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },
/*28*/ {1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },{1*CLK, lac   },
/*30*/ {1*CLK, lar_ar},{1*CLK, lar_ar},{1*CLK, lar_ar},{1*CLK, lar_ar},{1*CLK, lar_ar},{1*CLK, lar_ar},{1*CLK, lar_ar},{1*CLK, lar_ar},
/*38*/ {1*CLK, mpy   },{1*CLK, sqra  },{1*CLK, mpya  },{1*CLK, mpys  },{1*CLK, lt    },{1*CLK, lta   },{1*CLK, ltp   },{1*CLK, ltd   },
/*40*/ {1*CLK, zalh  },{1*CLK, zals  },{1*CLK, lact  },{1*CLK, addc  },{1*CLK, subh  },{1*CLK, subs  },{1*CLK, subt  },{1*CLK, subc  },
/*48*/ {1*CLK, addh  },{1*CLK, adds  },{1*CLK, addt  },{1*CLK, rpt   },{1*CLK, xor_  },{1*CLK, or_   },{1*CLK, and_  },{1*CLK, subb  },
/*50*/ {1*CLK, lst   },{1*CLK, lst1  },{1*CLK, ldp   },{1*CLK, lph   },{1*CLK, pshd  },{1*CLK, mar   },{1*CLK, dmov  },{1*CLK, bitt  },
/*58*/ {3*CLK, tblr  },{2*CLK, tblw  },{1*CLK, sqrs  },{1*CLK, lts   },{2*CLK, macd  },{2*CLK, mac   },{2*CLK, bc    },{2*CLK, bnc   },
/*60*/ {1*CLK, sacl  },{1*CLK, sacl  },{1*CLK, sacl  },{1*CLK, sacl  },{1*CLK, sacl  },{1*CLK, sacl  },{1*CLK, sacl  },{1*CLK, sacl  },
/*68*/ {1*CLK, sach  },{1*CLK, sach  },{1*CLK, sach  },{1*CLK, sach  },{1*CLK, sach  },{1*CLK, sach  },{1*CLK, sach  },{1*CLK, sach  },
/*70*/ {1*CLK, sar_ar},{1*CLK, sar_ar},{1*CLK, sar_ar},{1*CLK, sar_ar},{1*CLK, sar_ar},{1*CLK, sar_ar},{1*CLK, sar_ar},{1*CLK, sar_ar},
/*78*/ {1*CLK, sst   },{1*CLK, sst1  },{1*CLK, popd  },{1*CLK, zalr  },{1*CLK, spl   },{1*CLK, sph   },{1*CLK, adrk  },{1*CLK, sbrk_ar},
/*80*/ {2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },
/*88*/ {2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },{2*CLK, in    },
/*90*/ {1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },
/*98*/ {1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },{1*CLK, bit   },
/*A0*/ {1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },
/*A8*/ {1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },
/*B0*/ {1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },
/*B8*/ {1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },{1*CLK, mpyk  },
/*C0*/ {1*CLK, lark_ar},{1*CLK, lark_ar},{1*CLK, lark_ar},{1*CLK, lark_ar},{1*CLK, lark_ar},{1*CLK, lark_ar},{1*CLK, lark_ar},{1*CLK, lark_ar},
/*C8*/ {1*CLK, ldpk  },{1*CLK, ldpk  },{1*CLK, lack  },{1*CLK, rptk  },{1*CLK, addk  },{1*CLK, subk  },{1*CLK, opcodes_CE},{1*CLK, mpyu},
/*D0*/ {1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{0*CLK, opcodes_Dx},
/*D8*/ {1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},{1*CLK, opcodes_Dx},
/*E0*/ {2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },
/*E8*/ {2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },{2*CLK, out   },
/*F0*/ {2*CLK, bv    },{2*CLK, bgz   },{2*CLK, blez  },{2*CLK, blz   },{2*CLK, bgez  },{2*CLK, bnz   },{2*CLK, bz    },{2*CLK, bnv   },
/*F8*/ {2*CLK, bbz   },{2*CLK, bbnz  },{2*CLK, bioz  },{2*CLK, banz  },{2*CLK, blkp  },{2*CLK, blkd  },{2*CLK, call  },{2*CLK, br    }
};

#define ILL {0*CLK, illegal}
#define NRM {1*CLK, norm}

static const tms_opcode s_opcode_CE_subset[256] =
{
/*00*/ {1*CLK, eint  },{1*CLK, dint  },{1*CLK, rovm  },{1*CLK, sovm  },{1*CLK, cnfd  },{1*CLK, cnfp  },{1*CLK, rsxm  },{1*CLK, ssxm  },
/*08*/ {1*CLK, spm   },{1*CLK, spm   },{1*CLK, spm   },{1*CLK, spm   },{1*CLK, rxf   },{1*CLK, sxf   },{1*CLK, fort  },{1*CLK, fort  },
/*10*/ ILL,ILL,ILL,ILL,{1*CLK, pac   },{1*CLK, apac  },{1*CLK, spac  },ILL,
/*18*/ {1*CLK, sfl   },{1*CLK, sfr   },ILL,{1*CLK, abst  },{1*CLK, push  },{1*CLK, pop   },{2*CLK, trap  },{3*CLK, idle  },
/*20*/ {1*CLK, rtxm  },{1*CLK, stxm  },ILL,{1*CLK, neg   },{2*CLK, cala  },{2*CLK, bacc  },{2*CLK, ret   },{1*CLK, cmpl  },
/*28*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*30*/ {1*CLK, rc    },{1*CLK, sc    },{1*CLK, rtc   },{1*CLK, stc   },{1*CLK, rol   },{1*CLK, ror   },{1*CLK, rfsm  },{1*CLK, sfsm  },
/*38*/ {1*CLK, rhm   },{1*CLK, shm   },ILL,ILL,{1*CLK, conf  },{1*CLK, conf  },{1*CLK, conf  },{1*CLK, conf  },
/*40*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*48*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*50*/ {1*CLK, cmpr  },{1*CLK, cmpr  },{1*CLK, cmpr  },{1*CLK, cmpr  },ILL,ILL,ILL,ILL,
/*58*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*60*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*68*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*70*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*78*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*80*/ ILL,ILL,NRM,ILL,ILL,ILL,ILL,ILL,
/*88*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*90*/ ILL,ILL,NRM,ILL,ILL,ILL,ILL,ILL,
/*98*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*A0*/ ILL,ILL,NRM,ILL,ILL,ILL,ILL,ILL,
/*A8*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*B0*/ ILL,ILL,NRM,ILL,ILL,ILL,ILL,ILL,
/*B8*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*C0*/ ILL,ILL,NRM,ILL,ILL,ILL,ILL,ILL,
/*C8*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*D0*/ ILL,ILL,NRM,ILL,ILL,ILL,ILL,ILL,
/*D8*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*E0*/ ILL,ILL,NRM,ILL,ILL,ILL,ILL,ILL,
/*E8*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL,
/*F0*/ ILL,ILL,NRM,ILL,ILL,ILL,ILL,ILL,
/*F8*/ ILL,ILL,ILL,ILL,ILL,ILL,ILL,ILL
};

#undef ILL
#undef NRM

static const tms_opcode s_opcode_Dx_subset[8] =
{
/*00*/ {2*CLK, lrlk  },{2*CLK, lalk  },{2*CLK, adlk  },{2*CLK, sblk  },{2*CLK, andk  },{2*CLK, ork   },{2*CLK, xork  },{0*CLK, illegal}
};

/****************************************************************************
 *  Interrupts / timer
 ****************************************************************************/

static inline int process_IRQs()
{
	/********** Interrupt Flag Register (IFR) **********
	    |  5  |  4  |  3  |  2  |  1  |  0  |
	    | XINT| RINT| TINT| INT2| INT1| INT0|
	*/

	int irq_cycles = 0;

	if ((INTM == 0) && (T->opcode.w.l != 0xce00) && (T->IFR & T->imr))
	{
		irq_cycles = (3*CLK);
		PUSH_STACK(T->PC);

		if ((T->IFR & 0x01) && (T->imr & 0x01)) {
			T->PC = 0x0002;
			T->idle = 0;
			T->IFR &= (~0x01);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((T->IFR & 0x02) && (T->imr & 0x02)) {
			T->PC = 0x0004;
			T->idle = 0;
			T->IFR &= (~0x02);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((T->IFR & 0x04) && (T->imr & 0x04)) {
			T->PC = 0x0006;
			T->idle = 0;
			T->IFR &= (~0x04);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((T->IFR & 0x08) && (T->imr & 0x08)) {
			T->PC = 0x0018;
			T->idle = 0;
			T->IFR &= (~0x08);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((T->IFR & 0x10) && (T->imr & 0x10)) {
			T->drr = (T->dr_in) ? T->dr_in() : 0xffff;
			T->PC = 0x001A;
			T->idle = 0;
			T->IFR &= (~0x10);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
		if ((T->IFR & 0x20) && (T->imr & 0x20)) {
			if (T->dx_out) T->dx_out(T->dxr);
			T->PC = 0x001C;
			T->idle = 0;
			T->IFR &= (~0x20);
			SET0(INTM_FLAG);
			return irq_cycles;
		}
	}
	return irq_cycles;
}

static inline void process_timer(int clocks)
{
	while (1)
	{
		int const preclocks = CLK - T->timerover;
		if (clocks < preclocks)
		{
			T->timerover += clocks;
			T->icount -= clocks;
			break;
		}

		int const ticks = 1 + (clocks - preclocks) / CLK;
		if (ticks <= T->tim)
		{
			T->icount -= clocks;
			T->timerover = clocks - (ticks - 1) * CLK - preclocks;
			T->tim -= ticks;
			break;
		}

		T->icount -= preclocks + CLK * T->tim;
		T->timerover = 0;
		T->tim = T->prd;

		T->IFR |= 0x08;
		clocks = process_IRQs();
	}
}

/****************************************************************************
 *  Execute
 ****************************************************************************/

static void common_reset()
{
	T->PC = 0;
	T->STR0 |= 0x0600;
	T->STR0 &= 0xefff;
	T->STR1 |= 0x0670 | fixed_STR1;
	T->STR1 &= 0xeff0;
	T->RPTC = 0;
	T->IFR = 0;

	if (T->xf_out) T->xf_out(1);

	T->greg = 0;
	T->tim  = 0xffff;
	T->prd  = 0xffff;
	T->imr  = 0xffc0;

	T->idle = 0;
	T->hold = 0;
	T->dec_cycles = 0;
	T->init_load_addr = 1;
}

void tms32025Reset()
{
	config_b0(0);
	common_reset();
}

INT32 tms32025Run(INT32 nCycles)
{
	if (T->reset_line) {
		T->total_cycles += nCycles;
		return nCycles;
	}

	T->icount = nCycles;
	T->cycles_start = nCycles;
	T->end_run = 0;

	/**** Respond to external hold signal */
	if (T->hold_in) {
		if (T->hold_in()) {
			if (!T->hold) {
				if (T->hold_ack_out) T->hold_ack_out(1);
				T->hold = 1;
			}

			if (HM || T->external_mem_access) {
				T->icount = 0;
			}
		}
		else if (T->hold) {
			if (T->hold_ack_out) T->hold_ack_out(0);
			process_timer(3);
			T->hold = 0;
		}
	}

	/**** If idling, update timer and/or exit execution, but test for irqs first */
	if (T->idle && T->IFR && T->icount > 0)
		T->icount -= process_IRQs();

	while (T->idle && T->icount > 0)
		process_timer(T->icount);

	while (T->icount > 0 && !T->end_run)
	{
		T->dec_cycles = 0;

		if (T->IFR) {
			T->dec_cycles += process_IRQs();
		}

		T->PREVPC = T->PC;

		T->opcode.d = M_RDOP(T->PC);
		T->PC++;

		if (T->opcode.b.h == 0xCE)
		{
			T->dec_cycles += s_opcode_CE_subset[T->opcode.b.l].cycles;
			s_opcode_CE_subset[T->opcode.b.l].function();
		}
		else if ((T->opcode.w.l & 0xf0f8) == 0xd000)
		{
			T->dec_cycles += s_opcode_Dx_subset[T->opcode.b.l].cycles;
			s_opcode_Dx_subset[T->opcode.b.l].function();
		}
		else
		{
			T->dec_cycles += s_opcode_main[T->opcode.b.h].cycles;
			s_opcode_main[T->opcode.b.h].function();
		}

		if (T->init_load_addr == 2) {
			T->PREVPC = T->PC;

			T->opcode.d = M_RDOP(T->PC);
			T->PC++;
			T->dec_cycles += (1*CLK);

			do {
				if (T->opcode.b.h == 0xCE)
				{
					T->dec_cycles += (1*CLK);
					s_opcode_CE_subset[T->opcode.b.l].function();
				}
				else
				{
					T->dec_cycles += (1*CLK);
					s_opcode_main[T->opcode.b.h].function();
				}
				T->init_load_addr = 0;
				T->RPTC--;
			} while ((INT8)T->RPTC != -1);
			T->RPTC = 0;
			T->PFC = T->PC;
			T->init_load_addr = 1;
		}

		process_timer(T->dec_cycles);

		while (T->idle && T->icount > 0)
			process_timer(T->icount);

		if (T->hold) {
			if (T->external_mem_access || HM) {
				if (T->icount > 0) {
					T->icount = 0;
				}
			}
		}
	}

	INT32 ran = T->cycles_start - T->icount;
	T->total_cycles += ran;
	T->icount = 0;
	T->cycles_start = 0;

	return ran;
}

INT32 tms32025Idle(INT32 nCycles)
{
	T->total_cycles += nCycles;
	return nCycles;
}

void tms32025RunEnd()
{
	T->end_run = 1;
}

INT32 tms32025TotalCycles()
{
	return (INT32)(T->total_cycles + (T->cycles_start - T->icount));
}

void tms32025NewFrame()
{
	for (INT32 i = 0; i < TMS32025_MAX_CPU; i++) {
		if (cpus[i]) cpus[i]->total_cycles = 0;
	}
}

void tms32025SetIRQLine(INT32 irqline, INT32 state)
{
	if (irqline == TMS32025_FSX) {
		if (state && T->waiting_for_serial_frame)
		{
			T->waiting_for_serial_frame = 0;
			T->IFR = 0x20;
		}
	}
	else
	{
		/* Pending IRQs cannot be cleared */
		if (state)
		{
			T->IFR |= (1 << irqline);
		}
	}
}

void tms32025SetRESETLine(INT32 state)
{
	state = state ? 1 : 0;

	if (state == 0 && T->reset_line) {
		tms32025Reset();
	}
	T->reset_line = state;
}

void tms32025SetIRQLineCpu(INT32 nCpu, INT32 line, INT32 state)
{
	tms32025_state *save = T;
	T = cpus[nCpu];
	tms32025SetIRQLine(line, state);
	T = save;
}

void tms32025SetRESETLineCpu(INT32 nCpu, INT32 state)
{
	tms32025_state *save = T;
	T = cpus[nCpu];
	tms32025SetRESETLine(state);
	T = save;
}

INT32 tms32025GetRESETLine()
{
	return T->reset_line;
}

UINT16 tms32025GetPC()
{
	return T->PC;
}

/****************************************************************************
 *  Init / config
 ****************************************************************************/

void tms32025Init(INT32 nCpu)
{
	if (nCpu < 0 || nCpu >= TMS32025_MAX_CPU) return;

	cpus[nCpu] = (tms32025_state*)BurnMalloc(sizeof(tms32025_state));
	memset(cpus[nCpu], 0, sizeof(tms32025_state));

	tms32025_state *t = cpus[nCpu];
	t->STR1 = fixed_STR1;
	t->data_r[0x03] = t->b1;
	t->data_w[0x03] = t->b1;
	t->data_r[0x02] = t->b0;
	t->data_w[0x02] = t->b0;
}

void tms32025Exit()
{
	for (INT32 i = 0; i < TMS32025_MAX_CPU; i++) {
		if (cpus[i]) {
			BurnFree(cpus[i]);
			cpus[i] = NULL;
		}
	}
	T = NULL;
	nActive = -1;
}

void tms32025Open(INT32 nCpu)
{
	nActive = nCpu;
	T = cpus[nCpu];
}

void tms32025Close()
{
	nActive = -1;
}

INT32 tms32025GetActive()
{
	return nActive;
}

void tms32025SetInternalROM(UINT16 *rom)
{
	T->internal_rom = rom;
	for (INT32 i = 0; i < 0x10; i++) {
		T->prg_r[i] = rom + i * 0x100;
	}
}

void tms32025MapMemory(UINT16 *ptr, UINT32 start, UINT32 end, INT32 flags)
{
	for (UINT32 i = start >> 8; i <= (end >> 8) && i < 0x100; i++)
	{
		UINT16 *p = (ptr) ? (ptr + ((i - (start >> 8)) << 8)) : NULL;
		if (flags & TMS32025_PRG_READ)   T->prg_r[i] = p;
		if (flags & TMS32025_PRG_WRITE)  T->prg_w[i] = p;
		if (flags & TMS32025_DATA_READ)  T->data_r[i] = p;
		if (flags & TMS32025_DATA_WRITE) T->data_w[i] = p;
	}
}

void tms32025SetProgramReadHandler(UINT16 (*read)(UINT32))		{ T->prg_read = read; }
void tms32025SetProgramWriteHandler(void (*write)(UINT32, UINT16))	{ T->prg_write = write; }
void tms32025SetDataReadHandler(UINT16 (*read)(UINT32))			{ T->data_read = read; }
void tms32025SetDataWriteHandler(void (*write)(UINT32, UINT16))		{ T->data_write = write; }
void tms32025SetPortReadHandler(UINT16 (*read)(UINT32))			{ T->io_read = read; }
void tms32025SetPortWriteHandler(void (*write)(UINT32, UINT16))		{ T->io_write = write; }
void tms32025SetBioHandler(UINT16 (*read)())			{ T->bio_in = read; }
void tms32025SetHoldHandler(UINT16 (*read)())			{ T->hold_in = read; }
void tms32025SetHoldAckHandler(void (*write)(UINT16))	{ T->hold_ack_out = write; }
void tms32025SetXFHandler(void (*write)(UINT16))		{ T->xf_out = write; }
void tms32025SetDRHandler(UINT16 (*read)())				{ T->dr_in = read; }
void tms32025SetDXHandler(void (*write)(UINT16))		{ T->dx_out = write; }

INT32 tms32025Scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		for (INT32 i = 0; i < TMS32025_MAX_CPU; i++) {
			if (cpus[i] == NULL) continue;

			struct BurnArea ba;
			memset(&ba, 0, sizeof(ba));
			ba.Data	  = (UINT8*)cpus[i];
			ba.nLen	  = (UINT8*)&cpus[i]->scan_end - (UINT8*)cpus[i];
			ba.szName = (i == 0) ? (char*)"TMS32025 #0 Regs" : (char*)"TMS32025 #1 Regs";
			BurnAcb(&ba);

			if (nAction & ACB_WRITE) {
				tms32025_state *save = T;
				T = cpus[i];
				config_b0((T->STR1 & CNF0_REG) ? 1 : 0);
				T = save;
			}
		}
	}

	return 0;
}
