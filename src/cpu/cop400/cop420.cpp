// National Semiconductor COP420 4-bit microcontroller

#include "burnint.h"
#include "cop420.h"

struct cop420_state {
	UINT8 ram[0x40];
	UINT16 pc;
	UINT16 sa, sb, sc;	// 3 level stack
	UINT8 a;			// accumulator
	UINT8 b;			// ram address, br (2 bits) and bd (4 bits)
	UINT8 c;			// carry
	UINT8 g;
	UINT8 q;
	UINT8 en;
	UINT8 sio;
	UINT8 skl;
	UINT8 t;			// timer
	UINT8 t_div;
	UINT8 skt_latch;
	UINT8 il;			// IN latches
	UINT8 in_hist[4];
	UINT8 si_hist;
	UINT8 skip;
	UINT8 last_skip;
	UINT8 skip_lbi;
	UINT8 opcode;
	UINT8 second_byte;
};

static cop420_state cop;

static UINT8 *program;

static INT32 total_cycles;
static INT32 cycles_left;
static INT32 cycles_segment;
static INT32 end_run;

static UINT8 (*read_l)();
static UINT8 (*read_g)();
static UINT8 (*read_in)();
static UINT8 (*read_si)();
static UINT8 (*read_cko)();
static void (*write_l)(UINT8);
static void (*write_g)(UINT8);
static void (*write_d)(UINT8);
static void (*write_so)(UINT8);
static void (*write_sk)(UINT8);

static UINT8 dummy_read() { return 0; }
static void dummy_write(UINT8) { }

#define RAM_B	cop.ram[cop.b & 0x3f]

static void push(UINT16 data)
{
	cop.sc = cop.sb;
	cop.sb = cop.sa;
	cop.sa = data;
}

static void pop()
{
	cop.pc = cop.sa;
	cop.sa = cop.sb;
	cop.sb = cop.sc;
}

static void set_q(UINT8 data)
{
	cop.q = data;

	if (cop.en & 0x04) write_l(cop.q);
}

static void set_g(UINT8 data)
{
	cop.g = data;

	write_g(cop.g);
}

static void update_sk()
{
	// en0 set: sk = skl, clear: sync clock (see the run loop) or 0
	write_sk((cop.en & 0x01) ? cop.skl : 0);
}

static void set_en(UINT8 data)
{
	if (cop.en == data) return;

	cop.en = data;

	write_l((cop.en & 0x04) ? cop.q : 0xff);

	update_sk();
}

static void add_with_carry(UINT8 value)
{
	cop.a = value + RAM_B + cop.c;
	cop.c = cop.a >> 4;
	cop.a &= 0x0f;

	if (cop.c) cop.skip = 1;
}

static void lbi(UINT8 data)
{
	// only the first of successive lbis is executed
	cop.skip_lbi++;
	if (cop.skip_lbi > 1) return;
	cop.skip_lbi++;

	if (data & 0x80) {
		cop.b = data & 0x3f;
	} else {
		cop.b = (data & 0x30) | ((data + 1) & 0x0f);
	}
}

static void illegal(UINT8 operand)
{
	bprintf(0, _T("cop420: illegal opcode %2.2x %2.2x, pc %3.3x\n"), cop.opcode, operand, cop.pc);
}

static void execute_23(UINT8 operand)
{
	UINT8 *ram = &cop.ram[operand & 0x3f];

	switch (operand & 0xc0)
	{
		case 0x00: // ldd
			cop.a = *ram;
		return;

		case 0x80: { // xad
			UINT8 t = cop.a;
			cop.a = *ram;
			*ram = t;
		}
		return;
	}

	illegal(operand);
}

static void execute_33(UINT8 operand)
{
	switch (operand & 0xf0)
	{
		case 0x50: // ogi
			set_g(operand & 0x0f);
		return;

		case 0x60: // lei
			set_en(operand & 0x0f);
		return;

		case 0x80:
		case 0x90:
		case 0xa0:
		case 0xb0:
			lbi(operand);
		return;
	}

	switch (operand)
	{
		case 0x01: // skgbz 0
			if (~read_g() & 0x01) cop.skip = 1;
		return;

		case 0x11: // skgbz 1
			if (~read_g() & 0x02) cop.skip = 1;
		return;

		case 0x03: // skgbz 2
			if (~read_g() & 0x04) cop.skip = 1;
		return;

		case 0x13: // skgbz 3
			if (~read_g() & 0x08) cop.skip = 1;
		return;

		case 0x21: // skgz
			if ((read_g() & 0x0f) == 0) cop.skip = 1;
		return;

		case 0x28: // inin
			cop.a = read_in() & 0x0f;
		return;

		case 0x29: // inil
			cop.a = (cop.il & 0x09) | ((read_cko() & 1) << 2);
			cop.il = 0;
		return;

		case 0x2a: // ing
			cop.a = read_g() & 0x0f;
		return;

		case 0x2c: // cqma
			RAM_B = cop.q >> 4;
			cop.a = cop.q & 0x0f;
		return;

		case 0x2e: { // inl
			UINT8 l = read_l();
			RAM_B = l >> 4;
			cop.a = l & 0x0f;
		}
		return;

		case 0x3a: // omg
			set_g(RAM_B);
		return;

		case 0x3c: // camq
			set_q((cop.a << 4) | RAM_B);
		return;

		case 0x3e: // obd
			write_d(cop.b & 0x0f);
		return;
	}

	illegal(operand);
}

static void execute_one(UINT8 operand)
{
	UINT8 op = cop.opcode;

	if (op & 0x80)
	{
		if (op == 0xff) { // jid
			cop.pc = (cop.pc & 0x300) | operand;
			return;
		}

		if (op == 0xbf) { // lqid
			set_q(operand);
			pop();
			return;
		}

		UINT8 page = cop.pc >> 6;

		if (page == 2 || page == 3) { // jp, in the subroutine pages
			cop.pc = (cop.pc & 0x380) | (op & 0x7f);
		} else if (op & 0x40) { // jp
			cop.pc = (cop.pc & 0x3c0) | (op & 0x3f);
		} else { // jsrp
			push(cop.pc);
			cop.pc = 0x80 | (op & 0x3f);
		}
		return;
	}

	switch (op & 0xf0)
	{
		case 0x50:
			if (op & 0x0f) { // aisc
				cop.a += op & 0x0f;
				if (cop.a & 0x10) cop.skip = 1;
				cop.a &= 0x0f;
			} else { // cab
				cop.b = (cop.b & 0x30) | cop.a;
			}
		return;

		case 0x60:
			if ((op & 0x07) > 3) break;
			if (op & 0x08) push(cop.pc); // jsr
			cop.pc = ((op & 0x03) << 8) | operand; // jmp
		return;

		case 0x70: // stii
			RAM_B = op & 0x0f;
			cop.b = (cop.b & 0x30) | ((cop.b + 1) & 0x0f);
		return;
	}

	if (op < 0x40)
	{
		if (op & 0x08) {
			lbi(op);
			return;
		}

		if (op & 0x04) // xis, ld, x, xds
		{
			UINT8 t = cop.a;
			cop.a = RAM_B;
			if ((op & 0x03) != 1) RAM_B = t;

			switch (op & 0x03)
			{
				case 0: // xis
					cop.b = (cop.b & 0x30) | ((cop.b + 1) & 0x0f);
					if ((cop.b & 0x0f) == 0x00) cop.skip = 1;
				break;

				case 3: // xds
					cop.b = (cop.b & 0x30) | ((cop.b - 1) & 0x0f);
					if ((cop.b & 0x0f) == 0x0f) cop.skip = 1;
				break;
			}

			cop.b ^= op & 0x30;
			return;
		}
	}

	switch (op)
	{
		case 0x00: // clra
			cop.a = 0;
		return;

		case 0x01: // skmbz 0
			if (~RAM_B & 0x01) cop.skip = 1;
		return;

		case 0x11: // skmbz 1
			if (~RAM_B & 0x02) cop.skip = 1;
		return;

		case 0x03: // skmbz 2
			if (~RAM_B & 0x04) cop.skip = 1;
		return;

		case 0x13: // skmbz 3
			if (~RAM_B & 0x08) cop.skip = 1;
		return;

		case 0x02: // xor
			cop.a ^= RAM_B;
		return;

		case 0x10: // casc
			add_with_carry(cop.a ^ 0x0f);
		return;

		case 0x12: { // xabr
			UINT8 br = cop.a & 0x03;
			cop.a = cop.b >> 4;
			cop.b = (br << 4) | (cop.b & 0x0f);
		}
		return;

		case 0x20: // skc
			if (cop.c) cop.skip = 1;
		return;

		case 0x21: // ske
			if (cop.a == RAM_B) cop.skip = 1;
		return;

		case 0x22: // sc
			cop.c = 1;
		return;

		case 0x23:
			execute_23(operand);
		return;

		case 0x30: // asc
			add_with_carry(cop.a);
		return;

		case 0x31: // add
			cop.a = (cop.a + RAM_B) & 0x0f;
		return;

		case 0x32: // rc
			cop.c = 0;
		return;

		case 0x33:
			execute_33(operand);
		return;

		case 0x40: // comp
			cop.a ^= 0x0f;
		return;

		case 0x41: // skt
			if (cop.skt_latch) {
				cop.skt_latch = 0;
				cop.skip = 1;
			}
		return;

		case 0x4c: RAM_B &= ~0x01; return; // rmb
		case 0x45: RAM_B &= ~0x02; return;
		case 0x42: RAM_B &= ~0x04; return;
		case 0x43: RAM_B &= ~0x08; return;

		case 0x4d: RAM_B |= 0x01; return; // smb
		case 0x47: RAM_B |= 0x02; return;
		case 0x46: RAM_B |= 0x04; return;
		case 0x4b: RAM_B |= 0x08; return;

		case 0x44: // nop
		return;

		case 0x48: // ret
			pop();
			cop.skip = cop.last_skip;
		return;

		case 0x49: // retsk
			pop();
			cop.skip = 1;
		return;

		case 0x4a: // adt
			cop.a = (cop.a + 10) & 0x0f;
		return;

		case 0x4e: // cba
			cop.a = cop.b & 0x0f;
		return;

		case 0x4f: { // xas
			UINT8 t = cop.sio;
			cop.sio = cop.a;
			cop.a = t;

			if (cop.skl != cop.c) {
				cop.skl = cop.c;
				update_sk();
			}
		}
		return;
	}

	illegal(operand);
}

#define BIT(x, n)	(((x) >> (n)) & 1)

static void update_serial()
{
	UINT8 si = read_si() & 1;

	if (cop.en & 0x01) // counts the low going pulses on si
	{
		write_so(BIT(cop.en, 3));

		cop.si_hist = ((cop.si_hist << 1) | si) & 0x0f;

		if (cop.si_hist == 0x0c) cop.sio = (cop.sio - 1) & 0x0f;
	}
	else // shift register
	{
		write_so((cop.en & 0x08) ? BIT(cop.sio, 3) : 0);

		cop.sio = ((cop.sio << 1) | si) & 0x0f;
	}
}

static void update_in_latches()
{
	UINT8 in = read_in();

	for (INT32 i = 0; i < 4; i++)
	{
		cop.in_hist[i] = (cop.in_hist[i] << 1) | BIT(in, i);

		if ((cop.in_hist[i] & 0x07) == 0x04) cop.il |= 1 << i; // low going pulse
	}
}

static INT32 is_transfer(UINT8 op)
{
	return ((op & 0x80) && op != 0xbf) || (op & 0xf0) == 0x60 || (op & 0xfe) == 0x48;
}

INT32 cop420Run(INT32 cycles)
{
	cycles_segment = cycles_left = cycles;
	end_run = 0;

	while (cycles_left > 0 && !end_run)
	{
		if (!(cop.en & 0x01) && cop.skl) {
			write_sk(0);
			write_sk(1);
		}

		UINT8 operand = program[cop.pc & 0x3ff];
		cop.pc = (cop.pc + 1) & 0x3ff;

		if (!cop.second_byte) cop.opcode = operand;

		UINT8 op = cop.opcode;

		if (!cop.second_byte && (cop.en & 0x02) && (cop.il & 0x02) && !is_transfer(op) && !cop.skip_lbi)
		{
			// interrupt
			cop.il &= ~0x02;
			cop.last_skip = cop.skip;
			cop.skip = 0;
			push(cop.pc);
			cop.pc = 0x0ff;
			cop.en &= ~0x02;
		}
		else if (!cop.second_byte && (op == 0x23 || op == 0x33 || (op & 0xf4) == 0x60))
		{
			cop.second_byte = 1;
		}
		else if (cop.skip)
		{
			cop.skip = 0;
			cop.second_byte = 0;
		}
		else if (!cop.second_byte && (op == 0xff || op == 0xbf))
		{
			// jid and lqid read the operand from the rom in the next cycle
			if (op == 0xbf) push(cop.pc);
			cop.pc = (cop.pc & 0x300) | (cop.a << 4) | RAM_B;
			cop.second_byte = 1;
		}
		else
		{
			execute_one(operand);

			if (cop.skip_lbi) cop.skip_lbi--;

			cop.second_byte = 0;
		}

		update_serial();
		update_in_latches();

		// the timer counts every 4th cycle
		cop.t_div = (cop.t_div + 1) & 3;
		if (cop.t_div == 0) {
			cop.t++;
			if (cop.t == 0) cop.skt_latch = 1;
		}

		cycles_left--;
	}

	cycles = cycles_segment - cycles_left;
	cycles_segment = cycles_left = 0;

	total_cycles += cycles;

	return cycles;
}

INT32 cop420Idle(INT32 cycles)
{
	total_cycles += cycles;

	return cycles;
}

INT32 cop420TotalCycles()
{
	return total_cycles + (cycles_segment - cycles_left);
}

void cop420NewFrame()
{
	total_cycles = 0;
}

void cop420RunEnd()
{
	end_run = 1;
}

void cop420Reset()
{
	memset(&cop, 0, sizeof(cop));

	cop.opcode = 0x44;
	cop.skl = 1;
	cop.skt_latch = 1;

	write_d(0);
	write_l(0xff);
	write_g(0);
	write_sk(0);
}

void cop420SetReadL(UINT8 (*handler)())			{ read_l = handler; }
void cop420SetReadG(UINT8 (*handler)())			{ read_g = handler; }
void cop420SetReadIN(UINT8 (*handler)())		{ read_in = handler; }
void cop420SetReadSI(UINT8 (*handler)())		{ read_si = handler; }
void cop420SetReadCKO(UINT8 (*handler)())		{ read_cko = handler; }
void cop420SetWriteL(void (*handler)(UINT8))	{ write_l = handler; }
void cop420SetWriteG(void (*handler)(UINT8))	{ write_g = handler; }
void cop420SetWriteD(void (*handler)(UINT8))	{ write_d = handler; }
void cop420SetWriteSO(void (*handler)(UINT8))	{ write_so = handler; }
void cop420SetWriteSK(void (*handler)(UINT8))	{ write_sk = handler; }

void cop420Init(UINT8 *rom)
{
	program = rom;

	cop420SetReadL(dummy_read);
	cop420SetReadG(dummy_read);
	cop420SetReadIN(dummy_read);
	cop420SetReadSI(dummy_read);
	cop420SetReadCKO(dummy_read);
	cop420SetWriteL(dummy_write);
	cop420SetWriteG(dummy_write);
	cop420SetWriteD(dummy_write);
	cop420SetWriteSO(dummy_write);
	cop420SetWriteSK(dummy_write);

	total_cycles = 0;
	cycles_segment = cycles_left = 0;

	memset(&cop, 0, sizeof(cop));
}

void cop420Exit()
{
	program = NULL;
}

void cop420Scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		ScanVar(&cop, sizeof(cop), "COP420 Regs");
		SCAN_VAR(total_cycles);
	}
}
