// FinalBurn Neo Mitsubishi M37450 (M740 family) microcontroller core interface
// Based on the MAME m740 / m3745x cores by Olivier Galibert and R. Belmont

#ifndef _M37450_H
#define _M37450_H

// irq lines (external pins)
#define M37450_INT1		0
#define M37450_INT2		1
#define M37450_INT3		2

void m37450Init();
void m37450Exit();
void m37450Reset();
INT32 m37450Run(INT32 nCycles);
INT32 m37450Idle(INT32 nCycles);
void m37450NewFrame();
INT32 m37450TotalCycles();
void m37450Scan(INT32 nAction);

void m37450SetIRQLine(INT32 line, INT32 state);
void m37450SetRESETLine(INT32 state);	// 1 = held in reset, 0 = running (resets the cpu on release)
UINT16 m37450GetPC();

// external bus (everything except the internal ram and registers at 0x0000 - 0x01ff)
void m37450MapROM(UINT8 *rom, UINT16 start, UINT16 end);	// 0x100 byte granularity
void m37450SetReadHandler(UINT8 (*read)(UINT16));
void m37450SetWriteHandler(void (*write)(UINT16, UINT8));

// i/o ports 3 - 6 and the 8 channel a/d converter
void m37450SetPortReadHandler(UINT8 (*read)(INT32 port));
void m37450SetPortWriteHandler(void (*write)(INT32 port, UINT8 data));
void m37450SetAnalogHandler(UINT8 (*read)(INT32 channel));

#endif
