// CPS+ 2.0 soundtrack packs for the CPS-1, CPS-1.5 and CPS-2 drivers.
//
// Each pack lists the sets it supports.

#ifndef BURN_CPSPLUS_H
#define BURN_CPSPLUS_H

#ifdef BUILD_WIN32
#define FBNEO_CPS_SOUNDTRACK
#endif

#ifdef FBNEO_CPS_SOUNDTRACK

#define CPSPLUS_CPS1	1	// byte latch at 800181
#define CPSPLUS_CPS15	2	// QSound shared RAM at F18000
#define CPSPLUS_CPS2	3	// QSound shared RAM at 618000

// frontend: folder of .cpk packs; empty disables packs
extern char szCpsPlusPath[512];

// driver: after sound init. Returns 1 when a launcher was derived.
// pMailbox gets the last byte of a QSound command that CPS+ sends itself, after the others
// are in shared RAM.
INT32 CpsPlusInit(const char *szSetName, INT32 nFamily, UINT8 *pSharedRam, void (*pMailbox)(UINT8));
void  CpsPlusExit();
void  CpsPlusReset();
INT32 CpsPlusActive();
INT32 CpsPlusHasDevice();		// Audio 1.x registers at 680000 and the FF0000 detector
UINT32 CpsPlusMailboxWindow();		// sound-CPU byte index of the mailbox (QSound)

// nPos: the sample in this frame the event happens at (CpsPlusPos).
INT32 CpsPlusPos(INT64 nCycles, INT64 nFrameCycles);
INT32 CpsPlusGameWrite(UINT32 nOffset, UINT8 nValue, INT32 nPos);	// QSound byte; returns 0 to withhold it
void  CpsPlusLatchWrite(UINT8 nValue, INT32 nPos);			// CPS-1 latch
UINT8 CpsPlusLatch();						// the byte the sound CPU reads
void  CpsPlusSoundWrite(UINT32 nIndex, UINT8 nValue, INT32 nPos);		// sound CPU write into shared RAM
UINT16 CpsPlusProbe(INT32 bWrite, UINT16 nValue, INT32 nSize, UINT16 nRam);
UINT16 CpsPlusPortRead(UINT32 nOffset, INT32 nSize);
void  CpsPlusPortWrite(UINT32 nOffset, UINT16 nValue, INT32 nSize);

void  CpsPlusFrame();				// once per frame, after the sound chips rendered
void  CpsPlusRender(INT16 *pSoundBuf, INT32 nLen);	// mix the frame into pSoundBuf (adds, stereo)
void  CpsPlusScan(INT32 nAction, INT32 *pnMin);

// The music the game last asked for, for BurnSoundtrack: another pack can hold
// back a command that CPS+ let through.
INT32 CpsPlusCue();				// its command, -1 when none plays
INT32 CpsPlusCueWithheld();			// 1 when the sound CPU does not have it
void  CpsPlusSetCueWithheld(INT32 bWithheld);

// for BurnSoundtrack. Index 0 is Original, then the admitted packs in menu order
// (catalog order for a game without a music menu). A saved choice is a
// recording ID (0 Original), which installing another pack does not move.
INT32 CpsPlusChoiceCount();
const char *CpsPlusChoiceName(INT32 nIndex);
INT32 CpsPlusChoiceRecording(INT32 nIndex);
INT32 CpsPlusSelectedIndex();
void  CpsPlusSelectIndex(INT32 nIndex);
INT32 CpsPlusPackVolume();			// 75, 100, 125 or 150
void  CpsPlusSetPackVolume(INT32 nPercent);

#endif
#endif
