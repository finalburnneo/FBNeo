// Analog Devices ADSP-21062 SHARC (interpreter), one instance

#ifndef SHARC_INTF_H
#define SHARC_INTF_H

#define SHARC_BOOT_HOST		1

void sharcInit(INT32 boot_mode);
void sharcExit();
void sharcReset();
INT32 sharcRun(INT32 cycles);
void sharcRunEnd();
void sharcIdle(INT32 cycles);
INT32 sharcTotalCycles();
void sharcNewFrame();
UINT32 sharcGetPC();

// external data space (0x400000 and up), 32-bit words
void sharcSetReadHandler(UINT32 (*read)(UINT32 address));
void sharcSetWriteHandler(void (*write)(UINT32 address, UINT32 data));
void sharcSetFlagOutHandler(void (*flag)(INT32 num, INT32 state));

void sharcSetFlagInput(INT32 num, INT32 state);
void sharcSetIRQLine(INT32 line, INT32 state);
void sharcExternalIopWrite(UINT32 address, UINT32 data);
void sharcExternalDmaWrite(UINT32 address, UINT64 data);

INT32 sharcScan(INT32 nAction);

#endif
