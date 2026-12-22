// FinalBurn Neo TMS9900 / TMS9980A cpu core interface

#define TMS9900_TYPE_9900		0
#define TMS9900_TYPE_9980A		1

// tms9980a interrupt codes on IC0-IC2 (use as the line for tms9900SetIRQLine)
#define TMS9980A_INT_RESET		0
#define TMS9980A_INT_LOAD		2
#define TMS9980A_INT_LEVEL1		3
#define TMS9980A_INT_LEVEL2		4
#define TMS9980A_INT_LEVEL3		5
#define TMS9980A_INT_LEVEL4		6
#define TMS9980A_INT_CLEAR		7

void tms9900Init(INT32 type);
void tms9900Exit();
void tms9900Open(INT32 num);
void tms9900Close();
void tms9900Reset();
INT32 tms9900Run(INT32 cycles);
void tms9900RunEnd();
INT32 tms9900TotalCycles();
void tms9900NewFrame();
INT32 tms9900Idle(INT32 cycles);
INT32 tms9900Scan(INT32 nAction);
UINT16 tms9900GetPC();

// tms9980a: any line with CPU_IRQSTATUS_NONE clears all interrupts (the chip can't drop single levels)
void tms9900SetIRQLine(INT32 line, INT32 state);

// memory is byte wide on the tms9980a, pages are 256 bytes
void tms9900MapMemory(UINT8 *ptr, UINT16 start, UINT16 end, INT32 flags);
void tms9900SetReadHandler(UINT8 (*handler)(UINT16));
void tms9900SetWriteHandler(void (*handler)(UINT16, UINT8));

// cru addresses are bit numbers shifted left by one (as on the address bus)
void tms9900SetCRUReadHandler(UINT8 (*handler)(UINT16));
void tms9900SetCRUWriteHandler(void (*handler)(UINT16, UINT8));
