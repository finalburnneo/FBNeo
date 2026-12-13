#ifndef PSXCDLIST_H_
#define PSXCDLIST_H_

#include "cdlist.h"

#ifdef BUILD_PSX
INT32  PsxCDInfo_Init();
TCHAR* PsxCDInfo_Text(INT32 nText);
void   PsxCDInfo_Exit();
#else
static inline INT32  PsxCDInfo_Init()      { return 0; }
static inline TCHAR* PsxCDInfo_Text(INT32) { return NULL; }
static inline void   PsxCDInfo_Exit()      { }
#endif

#endif
