// FinalBurn Neo Panasonic MN10200 CPU core (MN1020012A, as on the Taito Zoom sound board)

#ifndef _MN10200_INTF_H_
#define _MN10200_INTF_H_

#define MN10200_READ	1
#define MN10200_WRITE	2
#define MN10200_ROM		(MN10200_READ)
#define MN10200_RAM		(MN10200_READ | MN10200_WRITE)

#define MN10200_IRQ0	0
#define MN10200_IRQ1	1
#define MN10200_IRQ2	2
#define MN10200_IRQ3	3

void   Mn10200Init();
void   Mn10200Exit();
void   Mn10200Reset();
// map 4KB pages straight to memory (pass NULL to unmap); the internal i/o
// area (0xfc00-0xffff) always goes to the cpu's own peripherals
void   Mn10200MapMemory(UINT8 *pMem, UINT32 nStart, UINT32 nEnd, INT32 nType);
void   Mn10200SetReadHandlers(UINT8 (*r8)(UINT32), UINT16 (*r16)(UINT32));
void   Mn10200SetWriteHandlers(void (*w8)(UINT32, UINT8), void (*w16)(UINT32, UINT16));
// ports 0-3: read(port), write(port, data)
void   Mn10200SetPortHandlers(UINT8 (*r)(INT32), void (*w)(INT32, UINT8));
// external interrupt pins (state: 1 = asserted, the pin is low)
void   Mn10200SetIRQLine(int irqnum, int state);
// cycles here are the cpu's (input clock / 2)
INT32  Mn10200Run(INT32 nCycles);
void   Mn10200RunEnd();
INT32  Mn10200Idle(INT32 nCycles);
UINT64 Mn10200TotalCycles();
void   Mn10200NewFrame();
void   Mn10200Scan(INT32 nAction);

#endif
