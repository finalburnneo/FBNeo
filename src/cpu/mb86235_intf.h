// Fujitsu MB86235 (TGPx4) interface, one instance

#ifndef MB86235_INTF_H
#define MB86235_INTF_H

#define MB86235_FIFO_IFF	0	// input fifo full
#define MB86235_FIFO_IFE	1	// input fifo empty
#define MB86235_FIFO_OFF	2	// output fifo full
#define MB86235_FIFO_OFE	3	// output fifo empty

#define MB86235_FIFO_IN		1
#define MB86235_FIFO_OUT	2

void mb86235Init();
void mb86235Exit();
void mb86235Reset();
INT32 mb86235Run(INT32 nCycles);
void mb86235RunEnd();
INT32 mb86235Idle(INT32 nCycles);
INT32 mb86235TotalCycles();
void mb86235NewFrame();
INT32 mb86235Scan(INT32 nAction);
UINT32 mb86235GetPC();

// program: 0x1000 64-bit words in host endianness
void mb86235SetProgram(UINT64 *pProgram);

// external data space, 24-bit word addresses
void mb86235SetExternalHandlers(UINT32 (*read)(UINT32), void (*write)(UINT32, UINT32));

// fifo_read may call mb86235Stall() when the input fifo is empty, the instruction is then retried
void mb86235SetFifoHandlers(UINT32 (*fifo_read)(), void (*fifo_write)(UINT32), INT32 (*fifo_status)(INT32), void (*fifo_clear)(INT32));

void mb86235Stall();

// a halted core only burns cycles
void mb86235SetHalt(INT32 nState);
INT32 mb86235GetHalt();

#endif
