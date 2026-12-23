// TMS320C31 (32-bit floating point DSP) interface

#ifndef TMS32031_INTF_H
#define TMS32031_INTF_H

#define TMS32031_IRQ0		0
#define TMS32031_IRQ1		1
#define TMS32031_IRQ2		2
#define TMS32031_IRQ3		3

// on-chip peripheral interrupts, for drivers that emulate the peripherals
#define TMS32031_XINT0		4
#define TMS32031_RINT0		5
#define TMS32031_TINT0		8
#define TMS32031_TINT1		9
#define TMS32031_DINT0		10

void tms32031Init();
void tms32031Exit();
void tms32031Reset();

// microcomputer/boot loader mode (the boot loader is run when the core comes out of reset)
// the boot table is read from 0x001000 (IRQ0 or no irq), 0x400000 (IRQ1) or 0xfff000 (IRQ2),
// depending on the irq line that is asserted at that time
void tms32031SetMCBL(INT32 nMode);

// reset line: a core held in reset only burns cycles, it is reset when released
void tms32031SetReset(INT32 nState);
INT32 tms32031GetReset();

// cycles are instruction cycles (clock / 2)
INT32 tms32031Run(INT32 nCycles);
void tms32031RunEnd();
INT32 tms32031Idle(INT32 nCycles);
INT32 tms32031TotalCycles();
void tms32031NewFrame();
INT32 tms32031IsIdling();
INT32 tms32031Scan(INT32 nAction);

void tms32031SetIRQLine(INT32 nLine, INT32 nState);

// memory is addressed in 32-bit words (24-bit address), 1k word pages,
// pMemory points to little endian 32-bit words
void tms32031MapMemory(UINT32 *pMemory, UINT32 nStart, UINT32 nEnd, INT32 nType);
void tms32031SetReadHandler(UINT32 (*pHandler)(UINT32));
void tms32031SetWriteHandler(void (*pHandler)(UINT32, UINT32));

// on-chip peripheral registers (DMA, timers, serial port: 0x808000-0x8080ff, except for
// the bus control register at 0x808064, which is always handled by the core)
void tms32031SetPeripheralHandlers(UINT32 (*pRead)(UINT32), void (*pWrite)(UINT32, UINT32));

// IOF register (XF0/XF1 pins)
UINT32 tms32031GetIOF();
void tms32031SetIOF(UINT32 nData);

// burn cycles off the current timeslice, for idle loop speedups
void tms32031EatCycles(INT32 nCycles);

void tms32031SetIackCallback(void (*pCallback)(UINT32 nAddress, INT32 nState));
void tms32031SetXFCallback(void (*pCallback)(INT32 nPin, INT32 nState));

UINT32 tms32031GetPC();
UINT32 tms32031ReadWord(UINT32 nAddress);
void tms32031WriteWord(UINT32 nAddress, UINT32 nData);

// convert a 32-bit value in the DSP floating point format to an IEEE float
float tms32031FPToFloat(UINT32 nData);

extern struct cpu_core_config tms32031Config;

#endif
