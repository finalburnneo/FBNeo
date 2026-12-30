// FinalBurn Neo TMS320C25 / Namco C71 DSP core interface
// Based on the MAME tms320c2x core by Tony La Porta

#ifndef _TMS32025_H
#define _TMS32025_H

#define TMS32025_MAX_CPU		2

// irq lines
#define TMS32025_INT0			0
#define TMS32025_INT1			1
#define TMS32025_INT2			2
#define TMS32025_TINT			3
#define TMS32025_RINT			4
#define TMS32025_XINT			5
#define TMS32025_TRAP			6
#define TMS32025_FSX			7

// TMS32025MapMemory() flags
#define TMS32025_PRG_READ		0x01
#define TMS32025_PRG_WRITE		0x02
#define TMS32025_DATA_READ		0x04
#define TMS32025_DATA_WRITE		0x08
#define TMS32025_PRG_RW			(TMS32025_PRG_READ | TMS32025_PRG_WRITE)
#define TMS32025_DATA_RW		(TMS32025_DATA_READ | TMS32025_DATA_WRITE)

void tms32025Init(INT32 nCpu);
void tms32025Exit();
void tms32025Open(INT32 nCpu);
void tms32025Close();
INT32 tms32025GetActive();
void tms32025Reset();
INT32 tms32025Run(INT32 nCycles);	// cycles are input clock ticks (4 ticks per instruction cycle)
INT32 tms32025Idle(INT32 nCycles);
void tms32025RunEnd();
void tms32025EatCycles();	// from a handler: idle for the rest of the timeslice (when polling for something that can't change until then)
INT32 tms32025SkipCountLoop(INT32 count, INT32 limit);	// see tms32025.cpp
void tms32025SetFastMode(INT32 enable);	// faster run loop, which also skips to the end of the timeslice in loops that wait for memory to change or for an interrupt
void tms32025NewFrame();
INT32 tms32025TotalCycles();
INT32 tms32025Scan(INT32 nAction);

void tms32025SetIRQLine(INT32 line, INT32 state);
void tms32025SetRESETLine(INT32 state);	// 1 = held in reset, 0 = running (resets cpu on release)
INT32 tms32025GetRESETLine();

// these work on a cpu that is not open (f.ex. from another cpu's handlers)
void tms32025SetIRQLineCpu(INT32 nCpu, INT32 line, INT32 state);
void tms32025SetRESETLineCpu(INT32 nCpu, INT32 state);
UINT16 tms32025GetPC();
UINT16 tms32025GetAR(INT32 n);	// auxiliary register

// internal rom, 0x1000 words, native endian (only used when installed)
void tms32025SetInternalROM(UINT16 *rom);

// map memory, 0x100 word granularity (start/end are word addresses)
void tms32025MapMemory(UINT16 *ptr, UINT32 start, UINT32 end, INT32 flags);

// handlers for unmapped memory
void tms32025SetProgramReadHandler(UINT16 (*read)(UINT32));
void tms32025SetProgramWriteHandler(void (*write)(UINT32, UINT16));
void tms32025SetDataReadHandler(UINT16 (*read)(UINT32));
void tms32025SetDataWriteHandler(void (*write)(UINT32, UINT16));
void tms32025SetPortReadHandler(UINT16 (*read)(UINT32));
void tms32025SetPortWriteHandler(void (*write)(UINT32, UINT16));

// pin callbacks
void tms32025SetBioHandler(UINT16 (*read)());			// BIO pin (non-zero = asserted)
void tms32025SetHoldHandler(UINT16 (*read)());			// HOLD pin
void tms32025SetHoldAckHandler(void (*write)(UINT16));
void tms32025SetXFHandler(void (*write)(UINT16));
void tms32025SetDRHandler(UINT16 (*read)());			// serial data receive
void tms32025SetDXHandler(void (*write)(UINT16));		// serial data transmit

#endif
