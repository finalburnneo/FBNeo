#ifndef CD_INTERFACE_H_
#define CD_INTERFACE_H_

// ----------------------------------------------------------------------------
// CD emulation module

enum CDEmuStatusValue { idle = 0, reading, playing, paused, seeking, fastforward, fastreverse };
// CDEmuTOC_TRACKEND is or'ed with a bcd track number: msf where the track ends (start of the next track's pregap)
enum CDEmuReadTOCFlags { CDEmuTOC_FIRSTLAST = 0x1000, CDEmuTOC_LASTMSF, CDEmuTOC_FIRSTINDEX, CDEmuTOC_ENDOFDISC, CDEmuTOC_TRACKEND = 0x2000 };

extern TCHAR CDEmuImage[MAX_PATH];
extern UINT8 CDEmuImageTOCSHA1[MAX_PATH];

INT32 CDEmuInit();
INT32 CDEmuExit();
INT32 CDEmuStop();
INT32 CDEmuPlay(UINT8 M, UINT8 S, UINT8 F);
INT32 CDEmuLoadSector(INT32 LBA, char* pBuffer);
INT32 CDEmuReadDataSector(INT32 nLba, UINT8* pBuffer);
UINT8* CDEmuReadTOC(INT32 track);
UINT8* CDEmuReadQChannel();
INT32 CDEmuSetVolume(double dVolume);
INT32 CDEmuGetCurrentLBA();
INT32 CDEmuGetSoundBuffer(INT16* buffer, INT32 samples);
INT32 CDEmuScan(INT32 nAction, INT32 *pnMin);

// whole disc access (PlayStation): absolute sectors, LBA 0 is 00:02:00
INT32 CDEmuReadRawSector(INT32 nLba, UINT8* pBuffer);	// 2352 bytes, sync and header included
INT32 CDEmuGetTrackCount();
INT32 CDEmuGetTrackInfo(INT32 nTrack, INT32* pnStartLBA, INT32* pnAudio, INT32* pnPregap = NULL);	// nTrack 0-based, start = index 1, pregap: index 0 - 1 sectors
INT32 CDEmuGetSectorCount();		// LBA of the lead-out

// disc swapping (multi-disc games), drivers poll the tray state and the change counter once per frame
// and tell the frontend they do with CDEmuSetTraySupported() (after CDEmuInit)
void CDEmuSetTraySupported(INT32 bSupported);
INT32 CDEmuIsTraySupported();
INT32 CDEmuChangeImage(const TCHAR* pszImage);
void CDEmuSetTrayOpen(INT32 bOpen);
INT32 CDEmuIsTrayOpen();
UINT32 CDEmuGetDiscChanges();

static inline CDEmuStatusValue CDEmuGetStatus()
{
	extern CDEmuStatusValue CDEmuStatus;

	return CDEmuStatus;
}

static inline void CDEmuStartRead()
{
	extern CDEmuStatusValue CDEmuStatus;

	CDEmuStatus = seeking;
}

static inline void CDEmuPause()
{
	extern CDEmuStatusValue CDEmuStatus;

	CDEmuStatus = paused;
}

static inline void CDEmuResume()
{
	extern CDEmuStatusValue CDEmuStatus;

	if (CDEmuStatus == paused) {
		CDEmuStatus = playing;
	}
}

#endif /*CD_INTERFACE_H_*/
