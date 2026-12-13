// FinalBurn Neo - Sony PlayStation (CXD8530/CXD8661R/CXD8606) hardware core
// Internal shared declarations for the CPU, GTE, GPU and MDEC modules.
//
// GTE math and the GPU type-2 command semantics are based on the MAME
// implementation by smf (BSD-3-Clause).

#ifndef _PSX_INTERNAL_H_
#define _PSX_INTERNAL_H_

#include "burnint.h"
#include "psx_intf.h"

// ---------------------------------------------------------------------------
// GTE (COP2)

void   PsxGteReset();
UINT32 PsxGteReadData(INT32 reg);
void   PsxGteWriteData(INT32 reg, UINT32 value);
UINT32 PsxGteReadCtrl(INT32 reg);
void   PsxGteWriteCtrl(INT32 reg, UINT32 value);
void   PsxGteCommand(UINT32 op);
void   PsxGteScan(INT32 nAction);

// ---------------------------------------------------------------------------
// GPU

void   PsxGpuInit(INT32 vram_lines);
void   PsxGpuSetType(INT32 type);	// 1 = CXD8538Q register layout, 2 = the usual one
void   PsxGpuExit();
void   PsxGpuReset();
void   PsxGpuWriteGP0(UINT32 data);
void   PsxGpuWriteGP1(UINT32 data);
UINT32 PsxGpuReadData();
UINT32 PsxGpuReadStatus();
void   PsxGpuDmaWrite(UINT32 *ram, UINT32 addr, INT32 words, UINT32 ram_mask);
void   PsxGpuDmaRead(UINT32 *ram, UINT32 addr, INT32 words, UINT32 ram_mask);
void   PsxGpuVblank();
void   PsxGpuVblankEnd();
void   PsxGpuScan(INT32 nAction);
INT32  PsxGpuCurrentLine();   // supplied by the CPU module (frame position)

// ---------------------------------------------------------------------------
// MDEC

void   PsxMdecReset();
void   PsxMdecWrite(INT32 reg, UINT32 data);
UINT32 PsxMdecRead(INT32 reg);
void   PsxMdecDmaWrite(UINT32 *ram, UINT32 addr, INT32 words, UINT32 ram_mask);
void   PsxMdecDmaRead(UINT32 *ram, UINT32 addr, INT32 words, UINT32 ram_mask);
void   PsxMdecScan(INT32 nAction);

// ---------------------------------------------------------------------------
// SPU glue (CPU module)

void   PsxSetSpuHandlers(UINT16 (*r16)(UINT32), void (*w16)(UINT32, UINT16));
INT32  PsxGetCpuHz();
void   PsxSpuSetCpuHz(INT32 nCpuHz);
void   PsxSpuPoll();							// the SPU catches up (its IRQ is enabled)
void   PsxSpuSchedulePoll(INT32 nEnable);	// (core) catch-ups while the SPU IRQ is enabled

#endif
