// FinalBurn Neo - Sony PlayStation CD-ROM controller (CXD1199 / CXD1815 + HC05 sub-CPU)

#ifndef _PSX_CDROM_H_
#define _PSX_CDROM_H_

// region letters for GetID: 'A' (SCEA), 'E' (SCEE), 'I' (SCEI)
void PsxCdromInit(INT32 nRegion);
void PsxCdromExit();
void PsxCdromReset();
void PsxCdromFrame();			// once per frame: tray / disc changes from the frontend
void PsxCdromScan(INT32 nAction);
void PsxCdromSetRegion(INT32 nRegion);

#endif
