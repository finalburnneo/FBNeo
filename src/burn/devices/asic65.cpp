// Atari ASIC65 math coprocessor
// Based on MAME device by Aaron Giles

// The chip is a mask programmed TMS320C15. The ones without a dumped internal rom are simulated.

#include "burnint.h"
#include "m68000_intf.h"
#include "tms32010.h"
#include "asic65.h"
#include <math.h>

#define DSP_CLOCK		(20000000 / 4)

enum {
	OP_UNKNOWN = 0, OP_REFLECT, OP_CHECKSUM, OP_VERSION, OP_RAMTEST, OP_RESET, OP_SIN, OP_COS, OP_ATAN,
	OP_TMATRIXMULT, OP_MATRIXMULT, OP_TRANSFORM, OP_YORIGIN, OP_INITBANKS, OP_SETBANK, OP_VERIFYBANK
};

static INT32 asic65_type;
static INT32 main_clock;

// simulation
static INT32 command;
static UINT16 param[32];
static UINT16 yorigin;
static UINT8 param_index;
static UINT8 result_index;
static UINT8 reset_state;
static UINT8 last_bank;

// rom based
static UINT16 *dsp_ram;
static UINT8 tfull;
static UINT8 m68full;
static UINT8 cmd_flag;
static UINT8 xflg;
static UINT16 m68data;
static UINT16 tdata;
static INT32 dsp_extra_cycles;

static UINT16 dsp_read_port(INT32 port)
{
	if (port == TMS32010_BIO) {
		return tfull ? CPU_IRQSTATUS_NONE : CPU_IRQSTATUS_ACK;
	}

	if (port & 1) {
		// bit 12 is a jumper
		return (m68full << 15) | (tfull << 14) | (cmd_flag << 13) | 0x1000;
	}

	tfull = 0;
	tms32010_set_irq_line(0, CPU_IRQSTATUS_NONE);

	return tdata;
}

static void dsp_write_port(INT32 port, UINT16 data)
{
	if (port & 1) {
		xflg = data & 1;
	} else {
		m68full = 1;
		m68data = data;
	}
}

static void dsp_run_to(INT32 cpu_cycles)
{
	const INT32 cycles = (INT32)((INT64)cpu_cycles * DSP_CLOCK / main_clock) - (INT32)tms32010TotalCycles();

	if (cycles <= 0) return;

	if (reset_state) {
		tms32010Idle(cycles);
	} else {
		tms32010Run(cycles);
	}
}

static void dsp_sync()
{
	dsp_run_to(SekTotalCycles());
}

// resetting the cpu clears the cycle counter
static void dsp_reset()
{
	const INT32 cycles = tms32010TotalCycles();
	tms32010_reset();
	tms32010Idle(cycles);
}

void asic65NewFrame()
{
	if (asic65_type != ASIC65_ROMBASED) return;

	tms32010NewFrame();
	tms32010Idle(dsp_extra_cycles);
}

void asic65EndFrame(INT32 cpu_cycles)
{
	if (asic65_type != ASIC65_ROMBASED) return;

	dsp_run_to(cpu_cycles);
	dsp_extra_cycles = (INT32)tms32010TotalCycles() - (INT32)((INT64)cpu_cycles * DSP_CLOCK / main_clock);
}

void asic65Reset()
{
	command = -1;
	memset(param, 0, sizeof(param));
	yorigin = 0x1800;
	param_index = 0;
	result_index = 0;
	reset_state = 0;
	last_bank = 0;

	tfull = 0;
	m68full = 0;
	cmd_flag = 0;
	xflg = 0;
	m68data = 0;
	tdata = 0;
	dsp_extra_cycles = 0;

	if (asic65_type == ASIC65_ROMBASED) {
		memset(dsp_ram, 0, 0x100 * sizeof(UINT16));
		tms32010_reset();
	}
}

void asic65Init(INT32 type, UINT8 *rom, INT32 cpu_clock)
{
	asic65_type = type;
	main_clock = cpu_clock;

	if (asic65_type == ASIC65_ROMBASED) {
		dsp_ram = (UINT16*)BurnMalloc(0x100 * sizeof(UINT16));
		tms32010_rom = (UINT16*)rom;
		tms32010_ram = dsp_ram;
		tms32010_init();
		tms32010_set_read_port_handler(dsp_read_port);
		tms32010_set_write_port_handler(dsp_write_port);
	}
}

void asic65Exit()
{
	if (asic65_type == ASIC65_ROMBASED) {
		tms32010_exit();
		tms32010_rom = NULL;
		tms32010_ram = NULL;
	}

	BurnFree(dsp_ram);
}

INT32 asic65Scan(INT32 nAction, INT32 *)
{
	if (nAction & ACB_DRIVER_DATA) {
		SCAN_VAR(command);
		SCAN_VAR(param);
		SCAN_VAR(yorigin);
		SCAN_VAR(param_index);
		SCAN_VAR(result_index);
		SCAN_VAR(reset_state);
		SCAN_VAR(last_bank);

		if (asic65_type == ASIC65_ROMBASED) {
			ScanVar(dsp_ram, 0x100 * sizeof(UINT16), "ASIC65 Ram");
			tms32010_scan(nAction);
			SCAN_VAR(tfull);
			SCAN_VAR(m68full);
			SCAN_VAR(cmd_flag);
			SCAN_VAR(xflg);
			SCAN_VAR(m68data);
			SCAN_VAR(tdata);
			SCAN_VAR(dsp_extra_cycles);
		}
	}

	return 0;
}

static INT32 get_operation()
{
	switch (command)
	{
		case 0x01: return OP_REFLECT;
		case 0x02: return OP_CHECKSUM;
		case 0x03: return OP_VERSION;
		case 0x04: return OP_RAMTEST;
		case 0x07: return OP_RESET;
	}

	if (asic65_type == ASIC65_STANDARD) {
		switch (command)
		{
			case 0x0e: return OP_TMATRIXMULT;
			case 0x10: return OP_MATRIXMULT;
			case 0x14: return OP_SIN;
			case 0x15: return OP_COS;
			case 0x16: return OP_YORIGIN;
			case 0x17: return OP_TRANSFORM;
		}
	}

	if (asic65_type == ASIC65_STEELTAL) {
		switch (command)
		{
			case 0x14: return OP_TMATRIXMULT;
			case 0x16: return OP_MATRIXMULT;
			case 0x1e: return OP_SIN;
			case 0x1f: return OP_COS;
			case 0x20: return OP_ATAN;
		}
	}

	if (asic65_type == ASIC65_GUARDIANS) {
		switch (command)
		{
			case 0x0e: return OP_INITBANKS;
			case 0x0f: return OP_SETBANK;
			case 0x10: return OP_VERIFYBANK;
		}
	}

	return OP_UNKNOWN;
}

void asic65_reset_line(INT32 state)
{
	state = state ? 1 : 0;

	if (asic65_type == ASIC65_ROMBASED)
	{
		dsp_sync();
		if (state && !reset_state) dsp_reset();
	}
	else
	{
		if (state && !reset_state) {
			command = -1;
		} else if (!state && reset_state && command != -1) {
			asic65_data_w(1, command); // written while in reset
		}
	}

	reset_state = state;
}

void asic65_data_w(INT32 offset, UINT16 data)
{
	if (asic65_type == ASIC65_ROMBASED) {
		dsp_sync();
		tfull = 1;
		cmd_flag = offset & 1;
		tdata = data;
		tms32010_set_irq_line(0, CPU_IRQSTATUS_ACK);
		return;
	}

	if (offset & 1) {
		command = data;
		result_index = param_index = 0;
	} else {
		if (param_index < 32) param[param_index++] = data;
	}
}

static UINT16 matrix_multiply(INT32 transpose)
{
	if (param_index < 9 + 6 || result_index >= 6) return 0;

	const INT32 n = result_index / 2;
	INT64 result = 0;

	for (INT32 i = 0; i < 3; i++) {
		const INT32 v = (INT32)(((UINT32)param[9 + i * 2] << 16) | param[10 + i * 2]);
		result += (INT64)v * (INT16)param[transpose ? (i * 3 + n) : (n * 3 + i)];
	}

	result >>= 14;

	return (result_index++ & 1) ? (result & 0xffff) : ((result >> 16) & 0xffff);
}

// params are 1/z, height, x and y
static UINT16 transform_3d()
{
	const INT32 scale = (INT16)param[0];
	INT32 result = 0;

	switch (param_index)
	{
		case 2: // scale factor
			result = ((scale * (INT16)param[1]) >> 8) - 1;
			if (result > 0x3fff) result = 0;
		break;

		case 3: // transformed x
			result = ((scale * (INT16)param[2]) >> 15) + 0xa8;
		break;

		case 4: // transformed y, taking height into account
			result = (INT16)yorigin - (INT16)((scale * (INT16)param[3]) >> 10) * 3;
		break;
	}

	return result & 0xffff;
}

// returns the rom addresses that the 68k has to read to select a bank (see d_atarig42.cpp)
static UINT16 set_bank()
{
	static const UINT8 banklist[34] = {
		1, 4, 0, 4, 4, 3, 4, 2, 4, 4, 4, 4, 4, 4, 4, 4,
		3, 3, 4, 4, 1, 1, 0, 0, 4, 4, 4, 4, 2, 2, 4, 4,
		4, 4
	};
	static const UINT8 bankaddr[8] = { 0x0, 0xe, 0x2, 0xc, 0x4, 0xa, 0x6, 0x8 };

	if (param_index < 1) return 0;

	if (param[0] < sizeof(banklist) && banklist[param[0]] < 4) {
		last_bank = banklist[param[0]];
	}

	const UINT16 result = 0x77c0 + (last_bank * 0x10) + bankaddr[(result_index < 8) ? result_index : 7];
	if (result_index < 8) result_index++;

	return result;
}

UINT16 asic65_read()
{
	if (asic65_type == ASIC65_ROMBASED) {
		dsp_sync();
		m68full = 0;
		return m68data;
	}

	switch (get_operation())
	{
		case OP_REFLECT:
			if (param_index >= 1) return param[--param_index];
		return 0;

		case OP_CHECKSUM: // xx27
		return 0x0027;

		case OP_VERSION: // 1.3
		return 0x0013;

		case OP_RAMTEST: // 0 is good
		return 0;

		case OP_RESET:
			result_index = param_index = 0;
		return 0;

		case OP_SIN:
			if (param_index >= 1) return (INT32)(16384.0 * sin(M_PI * (double)(INT16)param[0] / 32768.0));
		return 0;

		case OP_COS:
			if (param_index >= 1) return (INT32)(16384.0 * cos(M_PI * (double)(INT16)param[0] / 32768.0));
		return 0;

		case OP_ATAN:
			if (param_index >= 4) {
				const INT32 x = (INT32)(((UINT32)param[0] << 16) | param[1]);
				const INT32 y = (INT32)(((UINT32)param[2] << 16) | param[3]);
				return (INT32)(atan2((double)y, (double)x) * 32768.0 / M_PI);
			}
		return 0;

		case OP_TMATRIXMULT:
		return matrix_multiply(1);

		case OP_MATRIXMULT:
		return matrix_multiply(0);

		case OP_YORIGIN:
			if (param_index >= 1) yorigin = param[param_index - 1];
		return 0;

		case OP_TRANSFORM:
		return transform_3d();

		case OP_INITBANKS:
			last_bank = 0;
		return 0;

		case OP_SETBANK:
		return set_bank();

		case OP_VERIFYBANK:
		{
			static const UINT16 bankverify[4] = { 0x0eb2, 0x1000, 0x171b, 0x3d28 };
			return bankverify[last_bank];
		}
	}

	bprintf(0, _T("ASIC65: unknown command %2.2x\n"), command);

	return 0;
}

UINT16 asic65_io_r()
{
	if (asic65_type == ASIC65_ROMBASED) {
		// bit 12 is a jumper
		dsp_sync();
		return (tfull << 15) | (m68full << 14) | (xflg << 13);
	}

	return 0x4000; // always ready
}
