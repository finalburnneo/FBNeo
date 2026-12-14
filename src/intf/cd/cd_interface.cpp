// CD/CD-ROM support
#include "burner.h"
#include "cd_img.h"

bool bCDEmuOkay = false;
UINT32 nCDEmuSelect = 0;

CDEmuStatusValue CDEmuStatus;

static InterfaceInfo CDEmuInfo = { NULL, NULL, NULL };

static struct CDEmuDo* pCDEmuDo[] =
{
#if defined BUILD_WIN32 ||defined BUILD_SDL2 || defined BUILD_SDL || defined BUILD_QT || defined (_XBOX)
	&cdimgDo,
#endif
};

#define CDEMU_LEN (sizeof(pCDEmuDo) / sizeof(pCDEmuDo[0]))

TCHAR CDEmuImage[MAX_PATH] = _T("");
UINT8 CDEmuImageTOCSHA1[MAX_PATH] = { 0, };

static INT32 bCDEmuTraySupported = 0;
static INT32 bCDEmuTrayOpen = 0;
static INT32 bCDEmuChanging = 0;
static UINT32 nCDEmuDiscChanges = 0;


// ----------------------------------------------------------------------------

INT32 CDEmuExit()
{
	IntInfoFree(&CDEmuInfo);

	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return 1;
	}
	bCDEmuOkay = false;

	return pCDEmuDo[nCDEmuSelect]->CDEmuExit();
}

INT32 CDEmuInit()
{
	INT32 nRet;

	// Always use cdimgDo (index 0) backend - it handles all formats:
	// .cue/.bin, .ccd/.img/.sub, and .chd files
	nCDEmuSelect = 0;

	if (nCDEmuSelect >= CDEMU_LEN) {
		return 1;
	}

	CDEmuStatus = idle;

	if (!bCDEmuChanging) {
		bCDEmuTraySupported = 0;
		bCDEmuTrayOpen = 0;
	}

	if ((nRet = pCDEmuDo[nCDEmuSelect]->CDEmuInit()) == 0) {
		bCDEmuOkay = true;
	}

	return nRet;
}

INT32 CDEmuStop()
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return 1;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuStop();
}

INT32 CDEmuPlay(UINT8 M, UINT8 S, UINT8 F)
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return 1;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuPlay(M, S, F);
}

INT32 CDEmuLoadSector(INT32 LBA, char* pBuffer)
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return 0;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuLoadSector(LBA, pBuffer);
}

INT32 CDEmuReadDataSector(INT32 nLba, UINT8* pBuffer)
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN || !pCDEmuDo[nCDEmuSelect]->CDEmuReadDataSector) {
		return 1;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuReadDataSector(nLba, pBuffer);
}

UINT8* CDEmuReadTOC(INT32 track)
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return NULL;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuReadTOC(track);
}

UINT8* CDEmuReadQChannel()
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return NULL;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuReadQChannel();
}

INT32 CDEmuGetSoundBuffer(INT16* buffer, INT32 samples)
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return 1;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuGetSoundBuffer(buffer, samples);
}

INT32 CDEmuSetVolume(double dVolume)
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return 1;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuSetVolume(dVolume);
}

INT32 CDEmuGetCurrentLBA()
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return 0;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuGetCurrentLBA();
}

INT32 CDEmuScan(INT32 nAction, INT32 *pnMin)
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN) {
		return 1;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuScan(nAction, pnMin);
}

INT32 CDEmuReadRawSector(INT32 nLba, UINT8* pBuffer)
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN || !pCDEmuDo[nCDEmuSelect]->CDEmuReadRawSector) {
		return 1;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuReadRawSector(nLba, pBuffer);
}

INT32 CDEmuGetTrackInfo(INT32 nTrack, INT32* pnStartLBA, INT32* pnAudio, INT32* pnPregap)
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN || !pCDEmuDo[nCDEmuSelect]->CDEmuGetTrackInfo) {
		return 1;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuGetTrackInfo(nTrack, pnStartLBA, pnAudio, pnPregap);
}

INT32 CDEmuGetTrackCount()
{
	INT32 nCount = 0;
	while (nCount < 99 && CDEmuGetTrackInfo(nCount, NULL, NULL) == 0) {
		nCount++;
	}

	return nCount;
}

INT32 CDEmuGetSectorCount()
{
	if (!bCDEmuOkay || nCDEmuSelect >= CDEMU_LEN || !pCDEmuDo[nCDEmuSelect]->CDEmuGetSectorCount) {
		return 0;
	}

	return pCDEmuDo[nCDEmuSelect]->CDEmuGetSectorCount();
}

// ----------------------------------------------------------------------------
// disc swapping

void CDEmuSetTraySupported(INT32 bSupported)
{
	bCDEmuTraySupported = bSupported ? 1 : 0;
}

INT32 CDEmuIsTraySupported()
{
	return bCDEmuTraySupported;
}

// replaces the image, the previous one is opened again on failure
INT32 CDEmuChangeImage(const TCHAR* pszImage)
{
	TCHAR szPrevious[MAX_PATH];

	if (pszImage == NULL || _tcslen(pszImage) >= MAX_PATH) {
		return 1;
	}

	_tcscpy(szPrevious, CDEmuImage);

	bCDEmuChanging = 1;
	CDEmuExit();
	_tcscpy(CDEmuImage, pszImage);

	if (CDEmuInit()) {
		_tcscpy(CDEmuImage, szPrevious);
		CDEmuInit();
		bCDEmuChanging = 0;
		return 1;
	}
	bCDEmuChanging = 0;

	nCDEmuDiscChanges++;

	return 0;
}

// the tray stays open until closed again, a change without opening it is seen as a quick open/close by the driver
void CDEmuSetTrayOpen(INT32 bOpen)
{
	bCDEmuTrayOpen = bOpen ? 1 : 0;
}

INT32 CDEmuIsTrayOpen()
{
	return bCDEmuTrayOpen;
}

UINT32 CDEmuGetDiscChanges()
{
	return nCDEmuDiscChanges;
}

InterfaceInfo* CDEmuGetInfo()
{
	if (IntInfoInit(&CDEmuInfo)) {
		IntInfoFree(&CDEmuInfo);
		return NULL;
	}

	if (bCDEmuOkay) {

		CDEmuInfo.pszModuleName = pCDEmuDo[nCDEmuSelect]->szModuleName;

	 	if (pCDEmuDo[nCDEmuSelect]->GetPluginSettings) {
			pCDEmuDo[nCDEmuSelect]->GetPluginSettings(&CDEmuInfo);
		}
	} else {
		IntInfoAddStringInterface(&CDEmuInfo, _T("CD/CD-ROM emulation module not initialised"));
	}

	return &CDEmuInfo;
}
