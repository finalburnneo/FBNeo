// Entertainment Sciences Real-Time Image Processor (RIP)
// AMD AM29116 based graphics processor, with 56 bit microcode
// Based on MAME core by Philip Bennett

#include "burnint.h"
#include "esrip.h"

#define IPT_RAM_SIZE    8192

#define BIT(x, n)       (((x) >> (n)) & 1)
#define RISING_EDGE(old_val, new_val, bit)  (!(old_val & (1 << bit)) && (new_val & (1 << bit)))

#define UNHANDLED       bprintf(0, _T("esrip: unhandled instruction %4.4x, pc %3.3x\n"), inst, rip.pc | ((rip.status_out & 1) << 8))
#define UNHANDLED_OP(x) bprintf(0, _T("esrip: unhandled operation %x, pc %3.3x\n"), x, rip.pc | ((rip.status_out & 1) << 8))
#define INVALID         UNHANDLED

#define RAM_ADDR        (inst & 0x1f)
#define BYTE_MODE       (!(inst & 0x8000))
#define N               ((inst >> 9) & 0xf)
#define OPCODE          ((inst >> 5) & 0xf)
#define SRC             ((inst >> 9) & 0xf)
#define DST             (inst & 0x1f)

#define FLAG_3          (1 << 7)
#define FLAG_2          (1 << 6)
#define FLAG_1          (1 << 5)
#define L_FLAG          (1 << 4)
#define V_FLAG          (1 << 3)
#define N_FLAG          (1 << 2)
#define C_FLAG          (1 << 1)
#define Z_FLAG          (1 << 0)

#define CLEAR_FLAGS(a)  (rip.new_status &= ~(a))
#define SET_FLAGS(a)    (rip.new_status |=  (a))

struct esrip_state {
	// AM29116
	UINT16 ram[32];
	UINT16 acc;
	UINT16 d_latch;
	UINT16 i_latch;
	UINT16 result;
	UINT16 inst;
	UINT8 new_status;
	UINT8 status;
	UINT8 immflag;
	UINT8 ct;
	UINT8 t;

	// instruction latches - current and previous values
	UINT8 l1, pl1;
	UINT8 l2, pl2;
	UINT8 l3, pl3;
	UINT8 l4, pl4;
	UINT8 l5;
	UINT8 l6;
	UINT8 l7;

	UINT8 pc;
	UINT8 status_out;

	UINT8 x_scale;
	UINT8 y_scale;
	UINT8 img_bank;
	UINT8 line_latch;
	UINT8 c_latch;
	UINT8 fig;
	UINT16 fig_latch;
	UINT16 attr_latch;
	UINT16 adl_latch;
	UINT16 adr_latch;
	UINT16 iaddr_latch;
	UINT16 fig_cycles;

	UINT16 fdt_cnt;
	UINT16 ipt_cnt;

	UINT16 ipt_ram[IPT_RAM_SIZE];	// image pointer table
};

static esrip_state rip;

static UINT64 microcode[0x200];
static UINT8 optable[0x10000];
static UINT8 *lbrm;

static UINT8 status_in;
static INT32 hblank;
static INT32 reset_line;

static INT32 total_cycles;
static INT32 cycles_left;
static INT32 cycles_segment;
static INT32 end_run;

static UINT16 (*fdt_read)(UINT16 offset);
static void (*fdt_write)(UINT16 offset, UINT16 data);
static INT32 (*draw_figure)(INT32 l, INT32 r, INT32 fig, INT32 attr, INT32 addr, INT32 col, INT32 x_scale, INT32 bank);

enum ops
{
	ROTR1, TOR1, ROTR2, ROTC, ROTM, BOR2, CRCF, CRCR,
	SVSTR, PRT, SOR, TOR2, SHFTR, TEST, NOP, SETST, RSTST,
	ROTNR, BONR, BOR1, SONR, SHFTNR, PRTNR, TONR
};

static void make_ops()
{
	int inst;

	for (inst = 0; inst < 65536; ++inst)
	{
		int quad = (inst >> 13) & 3;

		if (quad == 0)
		{
			if (((inst >> 5) & 0xc) == 0xc)
				optable[inst] = ROTR1;
			else
				optable[inst] = TOR1;
		}
		else if (quad == 1)
		{
			if (OPCODE < 2)
				optable[inst] = ROTR2;
			else if (OPCODE < 6)
				optable[inst] = ROTC;
			else
				optable[inst] = ROTM;
		}
		else if (quad == 2)
		{
			if (OPCODE > 11)
				optable[inst] = BOR2;
			else
			{
				int tmp = (inst >> 5) & 0xff;

				if (tmp == 0x63)
					optable[inst] = CRCF;
				else if (tmp == 0x69)
					optable[inst] = CRCR;
				else if (tmp == 0x7a)
					optable[inst] = SVSTR;
				else
				{
					if ((SRC > 7) && (SRC < 12))
						optable[inst] = PRT;
					else if (SRC > 11)
						optable[inst] = SOR;
					else if (SRC < 6)
						optable[inst] = TOR2;
					else
						optable[inst] = SHFTR;
				}
			}
		}
		else
		{
			if (inst == 0x7140)
				optable[inst] = NOP;
			else
			{
				int x = (inst & 0xffe0);
				if (x == 0x7340)
					optable[inst] = TEST;
				else if (x == 0x7740)
					optable[inst] = SETST;
				else if (x == 0x7540)
					optable[inst] = RSTST;
				else
				{
					int op = OPCODE;
					if (op == 0xc)
					{
						if ((inst & 0x18) == 0x18)
							optable[inst] = ROTNR;
						else
							optable[inst] = BONR;
					}
					else if ((op & 0xc) == 0xc)
						optable[inst] = BOR1;
					else
					{
						int src = SRC;

						if ((src & 0xc) == 0xc)
							optable[inst] = SONR;
						else if ((src & 0x6) == 0x6)
							optable[inst] = SHFTNR;
						else if (src & 0x8)
							optable[inst] = PRTNR;
						else
							optable[inst] = TONR;
					}
				}
			}
		}
	}
}

/* Return the state of the LBRM line (Y-scaling related) */
static int get_lbrm()
{
	int addr = ((rip.y_scale & 0x3f) << 3) | ((rip.line_latch >> 3) & 7);
	int sel = (rip.line_latch & 7);

	UINT8 val = lbrm[addr];

	return (val >> sel) & 1;
}

static int check_jmp(UINT8 jmp_ctrl)
{
	int ret = 0;

	if (~jmp_ctrl & 0x10)
	{
		switch (jmp_ctrl & 7)
		{
			/* CT */      case 0: ret = rip.ct;         break;
			/* T1 */      case 4: ret = ((rip.t >> 0) & 1);  break;
			/* T2 */      case 2: ret = ((rip.t >> 1) & 1);  break;
			/* T3 */      case 6: ret = ((rip.t >> 2) & 1);  break;
			/* T4 */      case 1: ret = ((rip.t >> 3) & 1);  break;
			/* /LBRM */   case 5: ret = !get_lbrm();  break;
			/* /HBLANK */ case 3: ret = !hblank; break;
			/* JMP */     case 7: ret = 0;                    break;
		}

		ret ^= 1;
	}
	else if (~jmp_ctrl & 0x08)
	{
		switch (jmp_ctrl & 7)
		{
			/* CT */      case 0: ret = rip.ct;        break;
			/* T1 */      case 4: ret = ((rip.t >> 0) & 1); break;
			/* T2 */      case 2: ret = ((rip.t >> 1) & 1); break;
			/* T3 */      case 6: ret = ((rip.t >> 2) & 1); break;
			/* T4 */      case 1: ret = ((rip.t >> 3) & 1); break;
			/* /LBRM */   case 5: ret = !get_lbrm(); break;
			/* /FIG */    case 3: ret = !rip.fig;      break;
			/* JMP */     case 7: ret = 1;                   break;
		}
	}
	else
	{
		bprintf(0, _T("RIP: Invalid jump control\n"));
	}

	return ret;
}


static void calc_z_flag(UINT16 res)
{
	rip.new_status &= ~Z_FLAG;
	rip.new_status |= (res == 0);
}

static void calc_c_flag_add(UINT16 a, UINT16 b)
{
	rip.new_status &= ~C_FLAG;
	rip.new_status |= ((UINT16)(b) > (UINT16)(~(a))) ? 2 : 0;
}

static void calc_c_flag_sub(UINT16 a, UINT16 b)
{
	rip.new_status &= ~C_FLAG;
	rip.new_status |= ((UINT16)(b) <= (UINT16)(a)) ? 2 : 0;
}

static void calc_n_flag(UINT16 res)
{
	rip.new_status &= ~N_FLAG;
	rip.new_status |= (res & 0x8000) ? 4 : 0;
}

static void calc_v_flag_add(UINT16 a, UINT16 b, UINT32 r)
{
	rip.new_status &= ~V_FLAG;
	rip.new_status |= ((a ^ r) & (b ^ r) & 0x8000) ? 8 : 0;
}

static void calc_v_flag_sub(UINT16 a, UINT16 b, UINT32 r)
{
	rip.new_status &= ~V_FLAG;
	rip.new_status |= ((a ^ b) & (r ^ b) & 0x8000) ? 8 : 0;
}


enum
{
	ACC,
	Y_BUS,
	STATUS,
	RAM
};

// Single operand

enum
{
	MOVE = 0xc,
	COMP = 0xd,
	INC  = 0xe,
	NEG  = 0xf
};

enum
{
	SORA  = 0x0,
	SORY  = 0x2,
	SORS  = 0x3,
	SOAR  = 0x4,
	SODR  = 0x6,
	SOIR  = 0x7,
	SOZR  = 0x8,
	SOZER = 0x9,
	SOSER = 0xa,
	SORR  = 0xb
};

static UINT16 sor_op(UINT16 r, UINT16 opcode)
{
	UINT32 res = 0;

	switch (opcode)
	{
		case MOVE:
		{
			res = r;
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case COMP:
		{
			res = r ^ 0xffff;
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case INC:
		{
			res = r + 1;
			calc_v_flag_add(r, 1, res);
			calc_n_flag(res);
			calc_c_flag_add(r, 1);
			calc_z_flag(res);
			break;
		}
		case NEG:
		{
			res = (r ^ 0xffff) + 1;
			calc_v_flag_sub(0, r, res);
			calc_n_flag(res);
			calc_c_flag_sub(0, r);
			calc_z_flag(res);
			break;
		}
		default: UNHANDLED_OP(opcode);
	}

	return res & 0xffff;
}

static void sor(UINT16 inst)
{
	UINT16  r = 0;
	UINT16  dst = 0;
	UINT16  res = 0;

	if (BYTE_MODE)
	{
		UNHANDLED;
	}

	switch ((inst >> 5) & 0xf)
	{
		case SORA: r = rip.ram[RAM_ADDR];     dst = ACC;      break;
		case SORY: r = rip.ram[RAM_ADDR];     dst = Y_BUS;    break;
		case SORS: r = rip.ram[RAM_ADDR];     dst = STATUS;   break;
		case SOAR: r = rip.acc;               dst = RAM;      break;
		case SODR: r = rip.d_latch;           dst = RAM;      break;
		case SOIR:
		{
			if (rip.immflag == 0)     // Macrofiy this?
			{
				rip.i_latch = inst;
				rip.immflag = 1;
				return;
			}
			else
			{
				r = rip.inst;
				dst = RAM;
				rip.immflag = 0;
			}
			break;
		}
		case SOZR: r = 0;                       dst = RAM;      break;
		case SORR: r = rip.ram[RAM_ADDR]; dst = RAM;      break;
		default: UNHANDLED;
	}

	/* Operation */
	res = sor_op(r, (inst >> 9) & 0xf);

	switch (dst)
	{
		case Y_BUS: break;
		case ACC: rip.acc = res; break;
		case RAM: rip.ram[RAM_ADDR] = res; break;
		default: UNHANDLED;
	}

	rip.result = res;
}

enum
{
	SOA  = 0x4,
	SOD  = 0x6,
	SOI  = 0x7,
	SOZ  = 0x8,
	SOZE = 0x9,
	SOSE = 0xa
};

enum
{
	NRY  = 0,
	NRA  = 1,
	NRS  = 4,
	NRAS = 5
};

static void sonr(UINT16 inst)
{
	UINT16  r = 0;
	UINT16  res = 0;

	switch ((inst >> 5) & 0xf)
	{
		case SOA:   r = rip.acc;      break;
		case SOD:   r = rip.d_latch;  break;
		case SOI:
		{
			if (rip.immflag == 0)
			{
				rip.i_latch = inst;
				rip.immflag = 1;
				return;
			}
			else
			{
				r = rip.inst;
				rip.immflag = 0;
			}
			break;
		}
		case SOZ:   r = 0; break;
		default: INVALID;
	}

	/* Operation */
	res = sor_op(r, (inst >> 9) & 0xf);

	/* Destination */
	switch (inst & 0x1f)
	{
		case NRY: break;
		case NRA: rip.acc = res; break;
		default: UNHANDLED;
	}

	rip.result = res;
}

// Two operand

enum
{
	SUBR  = 0x0,
	SUBRC = 0x1,
	SUBS  = 0x2,
	SUBSC = 0x3,
	ADD   = 0x4,
	ADDC  = 0x5,
	AND   = 0x6,
	NAND  = 0x7,
	EXOR  = 0x8,
	NOR   = 0x9,
	OR    = 0xa,
	EXNOR = 0xb
};

static UINT16 tor_op(UINT16 r, UINT16 s, int opcode)
{
	UINT32 res = 0;

	switch (opcode)
	{
		case SUBR:
		{
			res = s - r;
			calc_v_flag_sub(s, r, res);
			calc_n_flag(res);
			calc_c_flag_sub(s, r);
			calc_z_flag(res);
			break;
		}
		case SUBRC: UNHANDLED_OP(opcode); break;
		case SUBS:
		{
			res = r - s;
			calc_v_flag_sub(r, s, res);
			calc_n_flag(res);
			calc_c_flag_sub(r, s);
			calc_z_flag(res);
			break;
		}
		case SUBSC: UNHANDLED_OP(opcode); break;
		case ADD:
		{
			res = r + s;
			calc_v_flag_add(r, s, res);
			calc_n_flag(res);
			calc_c_flag_add(r, s);
			calc_z_flag(res);
			break;
		}
		case ADDC:
		{
			// TODO TODO CHECK ME ETC
			res = r + s + ((rip.status >> 1) & 1);
			calc_v_flag_add(r, s, res);
			calc_n_flag(res);
			calc_c_flag_add(r, s);
			calc_z_flag(res);
			break;
		}
		case AND:
		{
			res = r & s;
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case NAND:
		{
			res = (r & s) ^ 0xffff;
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case EXOR:
		{
			res = r ^ s;
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case NOR:
		{
			res = (r | s) ^ 0xffff;
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case OR:
		{
			res = r | s;
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case EXNOR:
		{
			res = (r ^ s) ^ 0xffff;
			CLEAR_FLAGS(V_FLAG | N_FLAG | C_FLAG);
			calc_z_flag(res);
			break;
		}
		default: UNHANDLED_OP(opcode);
	}

	return res & 0xffff;
}

static void tor1(UINT16 inst)
{
	UINT16 r = 0;
	UINT16 s = 0;
	UINT16 dst = 0;
	UINT16  res = 0;

	enum
	{
		TORAA = 0x0,
		TORIA = 0x2,
		TODRA = 0x3,
		TORAY = 0x8,
		TORIY = 0xa,
		TODRY = 0xb,
		TORAR = 0xc,
		TORIR = 0xe,
		TODRR = 0xf
	};

	switch (SRC)
	{
		case TORAA: r = rip.ram[RAM_ADDR];    s = rip.acc;  dst = ACC;  break;
		case TORIA:
		{
			if (rip.immflag == 0)
			{
				rip.i_latch = inst;
				rip.immflag = 1;
				return;
			}
			else
			{
				r = rip.ram[RAM_ADDR];
				s = rip.inst;
				dst = ACC;
				rip.immflag = 0;
			}
			break;
		}
		case TODRA: r = rip.d_latch;      s = rip.ram[RAM_ADDR];    dst = ACC;  break;
		case TORAY: r = rip.ram[RAM_ADDR];    s = rip.acc;          dst = Y_BUS;break;
		case TORIY:
		{
			if (rip.immflag == 0)
			{
				rip.i_latch = inst;
				rip.immflag = 1;
				return;
			}
			else
			{
				r = rip.ram[RAM_ADDR];
				s = rip.inst;
				dst = Y_BUS;
				rip.immflag = 0;
			}
			break;
		}
		case TODRY: r = rip.d_latch;      s = rip.ram[RAM_ADDR];    dst = Y_BUS;break;
		case TORAR: r = rip.ram[RAM_ADDR];    s = rip.acc;          dst = RAM;  break;
		case TORIR:
		{
			if (rip.immflag == 0)
			{
				rip.i_latch = inst;
				rip.immflag = 1;
				return;
			}
			else
			{
				r = rip.ram[RAM_ADDR];
				s = rip.inst;
				dst = RAM;
				rip.immflag = 0;
			}
			break;
		}
		case TODRR: r = rip.d_latch;      s = rip.ram[RAM_ADDR];    dst = RAM;  break;
		default: INVALID;
	}

	/* Operation */
	res = tor_op(r, s, (inst >> 5) & 0xf);

	/* Destination */
	switch (dst)
	{
		case ACC:   rip.acc = res; break;
		case Y_BUS: break;
		case RAM:   rip.ram[RAM_ADDR] = res; break;
		default:    INVALID;
	}

	rip.result = res;
}

static void tor2(UINT16 inst)
{
	UINT16 r = 0;
	UINT16 s = 0;
	UINT32 res = 0;

	enum
	{
		TODAR = 0x1,
		TOAIR = 0x2,
		TODIR = 0x5
	};

	switch (SRC)
	{
		case TODAR: r = rip.d_latch;  s = rip.acc;  break;
		case TOAIR:
		{
			if (rip.immflag == 0)
			{
				rip.i_latch = inst;
				rip.immflag = 1;
				return;
			}
			else
			{
				r = rip.acc;
				s = rip.inst;
				rip.immflag = 0;
			}
			break;
		}
		case TODIR:
		{
			if (rip.immflag == 0)
			{
				rip.i_latch = inst;
				rip.immflag = 1;
				return;
			}
			else
			{
				r = rip.d_latch;
				s = rip.inst;
				rip.immflag = 0;
			}
			break;
		}
		default: INVALID;
	}

	/* Operation */
	res = tor_op(r, s, (inst >> 5) & 0xf);

	/* Destination is always RAM */
	rip.ram[RAM_ADDR] = res;

	rip.result = res;
}

static void tonr(UINT16 inst)
{
	enum
	{
		TODA  = 0x1,
		TOAI  = 0x2,
		TODI  = 0x5
	};

	UINT16 r = 0;
	UINT16 s = 0;
	UINT16  res = 0;

	switch (SRC)
	{
		case TODA:
		{
			r = rip.d_latch;
			s = rip.acc;
			break;
		}
		case TOAI:
		{
			break;
		}
		case TODI:
		{
			if (rip.immflag == 0)
			{
				rip.i_latch = inst;
				rip.immflag = 1;
				return;
			}
			else
			{
				r = rip.d_latch;
				s = rip.inst;
				rip.immflag = 0;
			}
			break;
		}
		default: INVALID;
	}

	/* Operation */
	res = tor_op(r, s, (inst >> 5) & 0xf);

	/* Destination */
	switch (DST)
	{
		case NRY:
			break;
		case NRA:
			rip.acc = res;
			break;
		case NRS:
			UNHANDLED;
			break;
		case NRAS:
			UNHANDLED;
			break;
		default:
			INVALID;
	}
	rip.result = res;
}

// Bit operation

static void bonr(UINT16 inst)
{
	enum
	{
		TSTNA  = 0x00,
		RSTNA  = 0x01,
		SETNA  = 0x02,
		A2NA   = 0x04,
		S2NA   = 0x05,
		LD2NA  = 0x06,
		LDC2NA = 0x07,
		TSTND  = 0x10,
		RSTND  = 0x11,
		SETND  = 0x12,
		A2NDY  = 0x14,
		S2NDY  = 0x15,
		LD2NY  = 0x16,
		LDC2NY = 0x17
	};

	UINT16  res = 0;

	switch (inst & 0x1f)
	{
		case TSTNA:
		{
			res = rip.acc & (1 << N);
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case RSTNA:
		{
			res = rip.acc & ~(1 << N);
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			rip.acc = res;
			break;
		}
		case SETNA:
		{
			res = rip.acc | (1 << N);
			CLEAR_FLAGS(V_FLAG | C_FLAG | Z_FLAG);
			calc_n_flag(res);
			rip.acc = res;
			break;
		}
		case A2NA:
		{
			UINT16 r = rip.acc;
			UINT16 s = 1 << N;
			res = r + s;
			calc_z_flag(res);
			calc_n_flag(res);
			calc_c_flag_add(r, s);
			calc_v_flag_add(r, s, res);
			rip.acc = res;
			break;
		}
		case S2NA:
		{
			UINT16 r = rip.acc;
			UINT16 s = 1 << N;
			res = r - s;
			calc_z_flag(res);
			calc_n_flag(res);
			calc_c_flag_sub(r, s);
			calc_v_flag_sub(r, s, res);
			rip.acc = res;
			break;
		}

		case TSTND:
		{
			res = rip.d_latch & (1 << N);
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}

		case SETND:
		{
			UINT16 r = rip.d_latch;
			res = r | (1 << N);
			rip.d_latch = res;

			CLEAR_FLAGS(V_FLAG | C_FLAG | Z_FLAG);
			calc_n_flag(res);
			break;
		}
		case LD2NY:
		{
			res = (1 << N);
			CLEAR_FLAGS(V_FLAG | C_FLAG | Z_FLAG);
			calc_n_flag(res);
			break;
		}
		case LDC2NY:
		{
			res = (1 << N) ^ 0xffff;
			CLEAR_FLAGS(Z_FLAG | C_FLAG | V_FLAG);
			calc_n_flag(res);
			break;
		}

		case A2NDY:
		{
			UINT16 r = rip.d_latch;
			UINT16 s = 1 << N;
			res = r + s;

			calc_z_flag(res);
			calc_n_flag(res);
			calc_c_flag_add(r, s);
			calc_v_flag_add(r, s, res);
			break;
		}

		default:
			UNHANDLED;
	}

	rip.result = res;
}

static void bor1(UINT16 inst)
{
	enum
	{
		SETNR  = 0xd,
		RSTNR  = 0xe,
		TSTNR  = 0xf
	};

	UINT16  res = 0;

	switch ((inst >> 5) & 0xf)
	{
		case SETNR:
		{
			res = rip.ram[RAM_ADDR] | (1 << N);
			rip.ram[RAM_ADDR] = res;
			CLEAR_FLAGS(V_FLAG | C_FLAG | Z_FLAG);
			calc_n_flag(res);
			break;
		}
		case RSTNR:
		{
			res = rip.ram[RAM_ADDR] & ~(1 << N);
			rip.ram[RAM_ADDR] = res;
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case TSTNR:
		{
			res = rip.ram[RAM_ADDR] & (1 << N);
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		default: INVALID;
	}

	rip.result = res;
}

static void bor2(UINT16 inst)
{
	enum
	{
		LD2NR  = 0xc,
		LDC2NR = 0xd,
		A2NR   = 0xe,
		S2NR   = 0xf
	};

	UINT32 res = 0;

	switch ((inst >> 5) & 0xf)
	{
		case LD2NR:
		{
			res = 1 << N;
			CLEAR_FLAGS(V_FLAG | C_FLAG | Z_FLAG);
			calc_n_flag(res);
			break;
		}
		case LDC2NR:
		{
			res = (1 << N) ^ 0xffff;
			CLEAR_FLAGS(V_FLAG | C_FLAG | Z_FLAG);
			calc_n_flag(res);
			break;
		}
		case A2NR:
		{
			UINT16 r = rip.ram[RAM_ADDR];
			UINT16 s = 1 << N;

			res = r + s;
			calc_v_flag_add(r, s, res);
			calc_n_flag(res);
			calc_c_flag_add(r, s);
			calc_z_flag(res);
			break;
		}
		case S2NR:
		{
			UINT16 r = rip.ram[RAM_ADDR];
			UINT16 s = 1 << N;

			res = r - s;
			calc_v_flag_sub(r, s, res);
			calc_n_flag(res);
			calc_c_flag_sub(r, s);
			calc_z_flag(res);
			break;
		}
		default: INVALID;
	}

	/* Destination is RAM */
	rip.ram[RAM_ADDR] = res;
	rip.result = res;
}

// Rotate

static void rotr1(UINT16 inst)
{
	enum
	{
		RTRA = 0xc,
		RTRY = 0xd,
		RTRR = 0xf
	};

	UINT16  u = 0;
	UINT16  dst = 0;
	UINT16  res = 0;
	int     n = N;

	switch ((inst >> 5) & 0xf)
	{
		case RTRA: u = rip.ram[RAM_ADDR]; dst = ACC;      break;
		case RTRY: u = rip.ram[RAM_ADDR]; dst = Y_BUS;    break;
		case RTRR: u = rip.ram[RAM_ADDR]; dst = RAM;      break;
		default: INVALID;
	}

	res = (u << n) | (u >> (16 - n));
	CLEAR_FLAGS(V_FLAG | C_FLAG);
	calc_n_flag(res);
	calc_z_flag(res);

	switch (dst)
	{
		case ACC: rip.acc = res; break;
		case RAM: rip.ram[RAM_ADDR] = res; break;
	}

	rip.result = res;
}

static void rotr2(UINT16 inst)
{
	enum
	{
		RTAR = 0,
		RTDR = 1
	};

	UINT16  u = 0;
	UINT16  res = 0;

	switch ((inst >> 5) & 0xf)
	{
		case RTAR: u = rip.acc;       break;
		case RTDR: u = rip.d_latch;   break;
		default: INVALID;
	}

	res = (u << N) | (u >> (16 - N));
	CLEAR_FLAGS(V_FLAG | C_FLAG);
	calc_n_flag(res);
	calc_z_flag(res);
	rip.ram[RAM_ADDR] = res;

	rip.result = res;
}

static void rotnr(UINT16 inst)
{
	enum
	{
		RTDY = 0x18,
		RTDA = 0x19,
		RTAY = 0x1c,
		RTAA = 0x1d
	};

	UINT16  u = 0;
	UINT16  res = 0;
	UINT16  dst = 0;

	switch (inst & 0x1f)
	{
		case RTDY: u = rip.d_latch;   dst = Y_BUS;    break;
		case RTDA: u = rip.d_latch;   dst = ACC;      break;
		case RTAY: u = rip.acc;       dst = Y_BUS;    break;
		case RTAA: u = rip.acc;       dst = ACC;      break;
		default: INVALID;
	}

	res = (u << N) | (u >> (16 - N));
	CLEAR_FLAGS(V_FLAG | C_FLAG);
	calc_n_flag(res);
	calc_z_flag(res);

	switch (dst)
	{
		case Y_BUS: break;
		case ACC: rip.acc = res; break;
		case RAM: rip.ram[RAM_ADDR] = res; break;
		default: UNHANDLED;
	}

	rip.result = res;
}

// Rotate and compare

static void rotc(UINT16 inst)
{
	UNHANDLED;
}

// Rotate and merge

static void rotm(UINT16 inst)
{
	UNHANDLED;
}

// Prioritize

static void prt(UINT16 inst)
{
	UNHANDLED;
}

static void prtnr(UINT16 inst)
{
	UNHANDLED;
}


// CRC

static void crcf(UINT16 inst)
{
	UNHANDLED;
}

static void crcr(UINT16 inst)
{
	UNHANDLED;
}

// Single bit shift

enum
{
	SHUPZ  = 0,
	SHUP1  = 1,
	SHUPL  = 2,
	SHDNZ  = 4,
	SHDN1  = 5,
	SHDNL  = 6,
	SHDNC  = 7,
	SHDNOV = 8
};

#define SET_LINK_flag(x)    (rip.new_status &= ~L_FLAG); \
							(rip.new_status |= x ? L_FLAG : 0)

static UINT16 shift_op(UINT16 u, int opcode)
{
	UINT32 res = 0;

	switch (opcode)
	{
		case SHUPZ:
		{
			res = (u << 1);
			SET_LINK_flag(u & 0x8000);
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case SHUP1:
		{
			res = (u << 1) | 1;
			SET_LINK_flag(u & 0x8000);
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}
		case SHUPL:
		{
			res = (u << 1) | ((rip.status & L_FLAG) ? 1 : 0);
			SET_LINK_flag(u & 0x8000);
			CLEAR_FLAGS(V_FLAG | C_FLAG);
			calc_n_flag(res);
			calc_z_flag(res);
			break;
		}

		case SHDNZ:
		case SHDN1:
		case SHDNL:
		case SHDNC:
		case SHDNOV:
		default: UNHANDLED_OP(opcode);
	}

	return res;
}

static void shftr(UINT16 inst)
{
	enum
	{
		SHRR = 6,
		SHDR = 7
	};

	UINT16  u = 0;
	UINT16  res = 0;

	switch ((inst >> 9) & 0xf)
	{
		case SHRR: u = rip.ram[RAM_ADDR]; break;
		case SHDR: u = rip.d_latch;           break;
		default: INVALID;
	}

	res = shift_op(u, (inst >> 5) & 0xf);

	/* Destination is always RAM */
	rip.ram[RAM_ADDR] = res;
	rip.result = res;
}

static void shftnr(UINT16 inst)
{
	enum
	{
		SHA = 6,
		SHD = 7
	};

	UINT16  u = 0;
	UINT16  res = 0;

	switch ((inst >> 9) & 0xf)
	{
		case SHA: u = rip.acc;            break;
		case SHD: u = rip.d_latch;        break;
		default: INVALID;
	}

	res = shift_op(u, (inst >> 5) & 0xf);

	switch (DST)
	{
		case NRY:   break;
		case NRA:   rip.acc = res; break;
		default:    INVALID;
	}
	rip.result = res;
}


// Status

static void svstr(UINT16 inst)
{
	UNHANDLED;
}

static void rstst(UINT16 inst)
{
	enum
	{
		RONCZ = 0x3,
		RL    = 0x5,
		RF1   = 0x6,
		RF2   = 0x9,
		RF3   = 0xa
	};

	switch (inst & 0x1f)
	{
		case RONCZ: CLEAR_FLAGS(V_FLAG | N_FLAG | C_FLAG | Z_FLAG); break;
		case RL:    CLEAR_FLAGS(L_FLAG); break;
		case RF1:   CLEAR_FLAGS(FLAG_1); break;
		case RF2:   CLEAR_FLAGS(FLAG_2); break;
		case RF3:   CLEAR_FLAGS(FLAG_3); break;
	}

	rip.result = 0;
}

static void setst(UINT16 inst)
{
	enum
	{
		SONCZ = 0x3,
		SL    = 0x5,
		SF1   = 0x6,
		SF2   = 0x9,
		SF3   = 0xa
	};

	switch (inst & 0x1f)
	{
		case SONCZ: SET_FLAGS(V_FLAG | N_FLAG | C_FLAG | Z_FLAG); break;
		case SL:    SET_FLAGS(L_FLAG); break;
		case SF1:   SET_FLAGS(FLAG_1); break;
		case SF2:   SET_FLAGS(FLAG_2); break;
		case SF3:   SET_FLAGS(FLAG_3); break;
	}

	rip.result = 0xffff;
}

static void test(UINT16 inst)
{
	enum
	{
		TNOZ = 0x00,
		TNO  = 0x02,
		TZ   = 0x04,
		TOVR = 0x06,
		TLOW = 0x08,
		TC   = 0x0a,
		TZC  = 0x0c,
		TN   = 0x0e,
		TL   = 0x10,
		TF1  = 0x12,
		TF2  = 0x14,
		TF3  = 0x16
	};

	UINT32 res = 0;

	switch (inst & 0x1f)
	{
		case TNOZ: UNHANDLED; break;
		case TNO:  UNHANDLED; break;
		case TZ:   res = rip.status & (Z_FLAG); break;
		case TOVR: res = rip.status & (V_FLAG); break;
		case TLOW: UNHANDLED; break;
		case TC:   res = rip.status & (C_FLAG); break;
		case TZC:  UNHANDLED; break;
		case TN:   res = rip.status & (N_FLAG); break;
		case TL:   res = rip.status & (L_FLAG); break;
		case TF1:  res = rip.status & (FLAG_1); break;
		case TF2:  res = rip.status & (FLAG_2); break;
		case TF3:  res = rip.status & (FLAG_3); break;
		default:   INVALID;
	}

	rip.ct = res ? 1 : 0;
}


// No operation

static void nop(UINT16 inst)
{
	rip.result = 0xff;    // Undefined
}

static void (*const opcode_table[24])(UINT16 inst) =
{
	rotr1,	tor1,	rotr2,	rotc,
	rotm,	bor2,	crcf,	crcr,
	svstr,	prt,	sor,	tor2,
	shftr,	test,	nop,	setst,
	rstst,	rotnr,	bonr,	bor1,
	sonr,	shftnr,	prtnr,	tonr
};

static inline void am29116_execute(UINT16 inst, INT32 sre)
{
	// status register shadow
	rip.new_status = rip.status;

	// needed for the instructions with an immediate source, which take two words
	rip.inst = inst;

	if (rip.immflag == 1)
		inst = rip.i_latch;

	opcode_table[optable[inst]](inst);

	if (!sre)
	{
		rip.status = rip.new_status;
		rip.t = rip.status;
	}
}

INT32 esripRun(INT32 cycles)
{
	if (reset_line) {
		total_cycles += cycles;
		return cycles;
	}

	cycles_segment = cycles_left = cycles;
	end_run = 0;

	while (cycles_left > 0 && !end_run)
	{
		UINT16 x_bus = 0;
		UINT16 ipt_bus = 0;
		UINT16 y_bus = 0;

		INT32 yoe = BIT(rip.l5, 1);
		INT32 bl46 = BIT(rip.l4, 6);
		INT32 bl44 = BIT(rip.l4, 4);

		if (rip.fig_cycles)
		{
			if (--rip.fig_cycles == 0)
				rip.fig = 0;
		}

		// /OEY = 1 : Y-bus is high impedance
		if (yoe)
		{
			// status in
			if (!BIT(rip.l2, 0))
				y_bus = status_in | (!rip.fig << 3);

			// FDT RAM: /enable, direction and /RAM OE
			else if (!bl44 && !BIT(rip.l2, 3) && bl46)
				y_bus = fdt_read(rip.fdt_cnt);

			// IPT RAM: /enable and /read
			else if (!BIT(rip.l2, 6) && !BIT(rip.l4, 5))
				y_bus = rip.ipt_ram[rip.ipt_cnt];

			// DLE - latch the value on the Y-bus into the data latch
			if (BIT(rip.l5, 0))
				rip.d_latch = y_bus;

			am29116_execute((rip.l7 << 8) | rip.l6, BIT(rip.l5, 2));
		}
		else
		{
			am29116_execute((rip.l7 << 8) | rip.l6, BIT(rip.l5, 2));

			y_bus = rip.result;

			if (BIT(rip.l5, 0))
				rip.d_latch = y_bus;
		}

		// what's on the X-bus: FDT RAM
		if (!bl44)
			x_bus = fdt_read(rip.fdt_cnt);

		// buffer is enabled - write direction
		else if (!BIT(rip.l2, 3) && !bl46)
		{
			if (!yoe)
				x_bus = y_bus;
			else if (!BIT(rip.l2, 6) && !BIT(rip.l4, 5))
				x_bus = rip.ipt_ram[rip.ipt_cnt];
		}

		// IPT bus
		if (!BIT(rip.l2, 6))
			ipt_bus = rip.ipt_ram[rip.ipt_cnt];
		else if (!BIT(rip.l4, 5))
			ipt_bus = yoe ? x_bus : y_bus;

		// write FDT RAM: /enable, direction and write
		if (!BIT(rip.l2, 3) && !bl46 && !BIT(rip.l4, 3))
			fdt_write(rip.fdt_cnt, x_bus);

		// write IPT RAM: /enable and /WR
		if (!BIT(rip.l2, 7) && !BIT(rip.l4, 5))
			rip.ipt_ram[rip.ipt_cnt] = ipt_bus;

		UINT8 next_pc = rip.pc + 1;

		if ((rip.l5 & 0xc0) != 0xc0)
		{
			if (check_jmp(rip.l5 >> 3))
				next_pc = rip.l1;
		}

		rip.pl1 = rip.l1;
		rip.pl2 = rip.l2;
		rip.pl3 = rip.l3;
		rip.pl4 = rip.l4;

		// latch the next instruction
		UINT64 inst = microcode[rip.pc | ((rip.status_out & 1) << 8)];

		rip.l1 = inst >> 8;
		rip.l2 = inst >> 16;
		rip.l3 = inst >> 24;
		rip.l4 = inst >> 32;
		rip.l5 = inst >> 40;
		rip.l6 = inst >> 48;
		rip.l7 = inst >> 56;

		UINT8 rising = ~rip.pl3 & rip.l3;

		if (rising)
		{
			// colour latch
			if (rising & 0x01)
				rip.c_latch = (x_bus >> 12) & 0xf;

			// right pixel line buffer address
			if (rising & 0x02)
				rip.adr_latch = x_bus & 0xfff;

			// left pixel line buffer address
			if (rising & 0x04)
				rip.adl_latch = x_bus & 0xfff;

			// FIGLD: start drawing
			if (rising & 0x08)
			{
				rip.attr_latch = x_bus;

				rip.fig = 1;
				rip.fig_cycles = draw_figure(rip.adl_latch, rip.adr_latch, rip.fig_latch, rip.attr_latch, rip.iaddr_latch, rip.c_latch, rip.x_scale, rip.img_bank);
			}

			// X-scale
			if (rising & 0x10)
				rip.x_scale = x_bus >> 8;
		}

		// Y-scale and image bank
		if (RISING_EDGE(rip.pl4, rip.l4, 2))
		{
			rip.y_scale = x_bus & 0xff;
			rip.img_bank = (y_bus >> 14) & 3;
		}

		if (rising)
		{
			// image ROM address
			if (rising & 0x20)
				rip.iaddr_latch = y_bus;

			// IXLLD
			if (rising & 0x40)
			{
				rip.line_latch = ipt_bus >> 10;
				rip.fig_latch  = ipt_bus & 0x3ff;
			}

			// status write
			if (rising & 0x80)
				rip.status_out = y_bus & 0xff;
		}

		// FDT address counter
		if (!BIT(rip.pl2, 1))
			rip.fdt_cnt = y_bus & 0xfff;
		else if (BIT(rip.pl2, 2))
			rip.fdt_cnt = (rip.fdt_cnt + 1) & 0xfff;

		// IPT address counter
		if (!BIT(rip.pl2, 4))
			rip.ipt_cnt = y_bus & 0x1fff;
		else if (BIT(rip.pl2, 5))
			rip.ipt_cnt = (rip.ipt_cnt + 1) & 0x1fff;

		rip.pc = next_pc;

		cycles_left--;
	}

	cycles = cycles_segment - cycles_left;
	cycles_segment = cycles_left = 0;

	total_cycles += cycles;

	return cycles;
}

INT32 esripIdle(INT32 cycles)
{
	total_cycles += cycles;

	return cycles;
}

INT32 esripTotalCycles()
{
	return total_cycles + (cycles_segment - cycles_left);
}

void esripNewFrame()
{
	total_cycles = 0;
}

void esripRunEnd()
{
	end_run = 1;
}

void esripReset()
{
	rip.pc = 0;

	rip.l1 = rip.pl1 = 0xff;
	rip.l2 = rip.pl2 = 0xff;
	rip.l3 = rip.pl3 = 0xff;
	rip.l4 = rip.pl4 = 0xff;
	rip.l5 = 0xff;
	rip.l6 = 0xff;
	rip.l7 = 0xff;

	rip.status_out = 0;
	rip.immflag = 0;
}

void esripSetRESETLine(INT32 state)
{
	if (reset_line && !state) {
		esripReset();
	}

	reset_line = state;
}

void esrip_set_status(UINT8 data)
{
	status_in = data;
}

void esrip_set_hblank(INT32 state)
{
	hblank = state;
}

UINT8 esrip_get_status()
{
	return rip.status_out;
}

void esripInit(UINT8 *prom, UINT8 *lbrm_prom, UINT16 (*fdt_r)(UINT16), void (*fdt_w)(UINT16, UINT16), INT32 (*draw)(INT32, INT32, INT32, INT32, INT32, INT32, INT32, INT32))
{
	memset(&rip, 0, sizeof(rip));

	// 7 proms, most significant byte first
	for (INT32 i = 0; i < 0x200; i++)
	{
		microcode[i] = 0;

		for (INT32 j = 0; j < 7; j++) {
			microcode[i] |= (UINT64)prom[j * 0x200 + i] << (56 - j * 8);
		}
	}

	lbrm = lbrm_prom;

	fdt_read = fdt_r;
	fdt_write = fdt_w;
	draw_figure = draw;

	status_in = 0;
	hblank = 0;
	reset_line = 0;

	total_cycles = 0;
	cycles_left = cycles_segment = 0;

	make_ops();

	esripReset();
}

void esripExit()
{
	fdt_read = NULL;
	fdt_write = NULL;
	draw_figure = NULL;
	lbrm = NULL;
}

void esripScan(INT32 nAction)
{
	if (nAction & ACB_VOLATILE) {
		SCAN_VAR(rip);
		SCAN_VAR(status_in);
		SCAN_VAR(hblank);
		SCAN_VAR(reset_line);
		SCAN_VAR(total_cycles);
	}
}
