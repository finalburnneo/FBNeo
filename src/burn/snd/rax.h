// Acclaim RAX sound board (ADSP-2181)

#ifndef _RAX_H_
#define _RAX_H_

#define RAX_CPU_CLOCK	16670000

void   RaxInit(UINT8 *pRom, INT32 nRomLen);
void   RaxExit();
void   RaxReset();
void   RaxNewFrame();
void   RaxRun(INT32 nCycles);
INT32  RaxTotalCycles();
void   RaxUpdate(INT16 *pSoundBuf, INT32 nLen);
void   RaxScan(INT32 nAction, INT32 *pnMin);

void   RaxDataWrite(UINT16 data);
UINT16 RaxDataRead();

#endif
