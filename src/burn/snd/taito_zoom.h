// Taito Zoom ZSG-2 sound board (MN10200 + ZOOM ZSG-2 + TMS57002)

#ifndef _TAITO_ZOOM_H_
#define _TAITO_ZOOM_H_

#define TAITO_ZOOM_CPU_CLOCK	6250000		// MN10200 cycles per second (12.5MHz / 2)

void   TaitoZoomInit(UINT8 *pCpuRom, INT32 nCpuRomLen, UINT8 *pSampleRom, INT32 nSampleRomLen);
void   TaitoZoomExit();
void   TaitoZoomReset();
void   TaitoZoomNewFrame();
// hold the sound cpu in reset (G-NET); leaving reset resets the board
void   TaitoZoomSetHalt(INT32 nHalt);
// the DSP's effects heard: 1 high level (reverb + chorus), 0 the TMS57002 (which only runs then)
void   TaitoZoomSetDspHle(INT32 nHle);
// run the sound cpu (and make the sound that goes with it) up to nCycles this frame
void   TaitoZoomRun(INT32 nCycles);
INT32  TaitoZoomTotalCycles();
// add the frame's sound to pSoundBuf (nVolume: 1.0 = as MAME)
void   TaitoZoomUpdate(INT16 *pSoundBuf, INT32 nLen, double nVolume);
void   TaitoZoomScan(INT32 nAction, INT32 *pnMin);

// main cpu side
void   TaitoZoomRegDataWrite(UINT16 data);
void   TaitoZoomRegAddressWrite(UINT16 data);
void   TaitoZoomSoundIrqWrite();
UINT16 TaitoZoomSoundIrqRead();
UINT8  TaitoZoomSharedRamRead(INT32 offset);
void   TaitoZoomSharedRamWrite(INT32 offset, UINT8 data);

#endif
