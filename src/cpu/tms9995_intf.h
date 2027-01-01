// FinalBurn Neo TMS9995 cpu core interface

// interrupt lines (use CPU_IRQLINE_NMI for nmi)
#define TMS9995_INT1	1
#define TMS9995_INT4	4

void tms9995Init();
void tms9995Exit();
void tms9995Open(INT32 num);
void tms9995Close();
INT32 tms9995GetActive();
void tms9995Reset();
INT32 tms9995Run(INT32 cycles); // machine cycles, clock / 4
void tms9995RunEnd();
INT32 tms9995TotalCycles();
void tms9995NewFrame();
INT32 tms9995Idle(INT32 cycles);
INT32 tms9995Scan(INT32 nAction);
UINT16 tms9995GetPC();

// int1 and int4 are latched: CPU_IRQSTATUS_ACK / HOLD both request the interrupt,
// and it is requested again for as long as the line is held with ACK
void tms9995SetIRQLine(INT32 line, INT32 state);

// automatic first wait state, chosen by the level of the READY pin at reset (off by default)
void tms9995SetAutoWait(INT32 enable);

// pages are 256 bytes, f000-f0fb and fffa-ffff are inside of the chip
void tms9995MapMemory(UINT8 *ptr, UINT16 start, UINT16 end, INT32 flags);
void tms9995SetReadHandler(UINT8 (*handler)(UINT16));
void tms9995SetWriteHandler(void (*handler)(UINT16, UINT8));

// cru addresses are bit numbers shifted left by one (as on the address bus)
void tms9995SetCRUReadHandler(UINT8 (*handler)(UINT16));
void tms9995SetCRUWriteHandler(void (*handler)(UINT16, UINT8));

UINT8 tms9995ReadByte(UINT16 address);
void tms9995WriteByte(UINT16 address, UINT8 data);
void tms9995WriteROM(UINT32 address, UINT8 data);

extern struct cpu_core_config TMS9995Config;
