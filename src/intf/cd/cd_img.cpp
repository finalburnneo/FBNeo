// FBNeo cd-img, TruRip .ccd/.sub/.img support by Jan Klaassen
// .bin/.cue re-work by dink
// .chd support: compressed CD image backend via libchdr (MAME project, BSD-3-Clause).
// The image IS the .chd file; no CUE parsing required.  Sector layout is
// detected from CHD header hunkbytes; 2048/2352/2448 byte sectors are all
// exposed to upper layers as 2352-byte raw mode-1 sectors.

#include "burner.h"
#include "burnint.h"
#include "cd_chd.h"
#include "cd_img.h"
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#include <malloc.h>
#define cdimgFseek _fseeki64
#define cdimgFtell _ftelli64
#else
#define cdimgFseek fseeko
#define cdimgFtell ftello
#endif

// cd_img internal functions, independent from interface
#include "cd_img.inc"

static INT32 cdimgGetSettings(InterfaceInfo* pInfo)
{
	return 0;
}

// whole sector, as on the disc: CD audio comes out LE
static INT32 cdimgReadRawSectorAbs(INT32 nLba, UINT8* pBuffer)
{
	if (!cdimgImage || CDImageReadRawSector(cdimgImage, nLba, pBuffer))
		return 1;

	if (cdimgImage->pChd) { // convert BE -> LE
		INT32 nTrack = CDImageFindTrack(cdimgImage, nLba);
		if (nTrack >= 0 && cdimgImage->Tracks[nTrack].nType == CDIMAGE_TRACK_AUDIO) {
			for (INT32 i = 0; i < 2352; i += 2) {
				UINT8 t = pBuffer[i];
				pBuffer[i] = pBuffer[i + 1];
				pBuffer[i + 1] = t;
			}
		}
	}

	return 0;
}

static INT32 cdimgGetTrackInfo(INT32 nTrack, INT32* pnStartLBA, INT32* pnAudio)
{
	if (!cdimgImage || nTrack < 0 || nTrack >= CDImageGetTrackCount(cdimgImage))
		return 1;

	const CDImageTrack* pTrack = CDImageGetTrack(cdimgImage, nTrack);
	if (pnStartLBA) *pnStartLBA = pTrack->nIndex1LBA;
	if (pnAudio) *pnAudio = (pTrack->nType == CDIMAGE_TRACK_AUDIO) ? 1 : 0;

	return 0;
}

static INT32 cdimgGetSectorCountAbs()
{
	return cdimgImage ? CDImageGetSectorCount(cdimgImage) : 0;
}

struct CDEmuDo cdimgDo = { cdimgExit, cdimgInit, cdimgStop, cdimgPlay, cdimgLoadSector, cdimgReadDataSector, cdimgReadTOC, cdimgReadQChannel, cdimgSetVolume, cdimgGetCurrentLBA, cdimgGetSoundBuffer, cdimgScan, cdimgReadRawSectorAbs, cdimgGetTrackInfo, cdimgGetSectorCountAbs, cdimgGetSettings, _T("raw image CD emulation") };
