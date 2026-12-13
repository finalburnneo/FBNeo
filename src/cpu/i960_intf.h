// Intel 80960KA/KB interface

#ifndef I960_INTF_H
#define I960_INTF_H

void i960Init();
void i960Exit();
void i960Reset();
void i960Open(INT32 nCpu);
void i960Close();
INT32 i960GetActive();

INT32 i960Run(INT32 nCycles);
void i960RunEnd();
INT32 i960Idle(INT32 nCycles);
void i960BurnCycles(INT32 nCycles);
INT32 i960TotalCycles();
void i960NewFrame();
INT32 i960Scan(INT32 nAction);

// direct memory below 0x20000000 (4KB pages, little-endian data), handlers for the rest
void i960MapMemory(UINT8 *ptr, UINT32 start, UINT32 end, INT32 flags);
// multi-word loads/stores step through burst areas (mapped memory always is), not through fifo ports
void i960SetBurst(UINT32 start, UINT32 end, INT32 burst);
void i960SetReadByteHandler(UINT8 (*h)(UINT32));
void i960SetReadWordHandler(UINT16 (*h)(UINT32));
void i960SetReadDwordHandler(UINT32 (*h)(UINT32));
void i960SetWriteByteHandler(void (*h)(UINT32, UINT8));
void i960SetWriteWordHandler(void (*h)(UINT32, UINT16));
void i960SetWriteDwordHandler(void (*h)(UINT32, UINT32));

// lines 0-3, vectors from the ICR (synmov to 0xff000004)
void i960SetIRQLine(INT32 nLine, INT32 nState);

// called from a handler when an access can't complete (empty/full fifo)
void i960Stall();

// calls cb after nCycles of execution (one pending at a time, a new one replaces it)
void i960SetTimer(INT32 nCycles, void (*cb)());
// called from a read handler whose value can't change and which has no side effect before the
// end of the run (a status set at vblank): a polling loop on it can be skipped
void i960ReadIsStable();

UINT32 i960GetPC();

extern struct cpu_core_config i960Config;

#endif
