#include "burner.h"

INT32 MediaInit()
{
	if (ScrnInit()) {
		bprintf(PRINT_ERROR, _T("*** Couldn't create the game window.\n"));
		return 1;
	}

	if (!bInputOkay) {
		InputInit();
	}

	nAppVirtualFps = nBurnFPS;

	if (!bAudOkay) {
		AudSoundInit();
	}

	nBurnSoundRate = 0;
	pBurnSoundOut = NULL;
	if (bAudOkay) {
		nBurnSoundRate = nAudSampleRate[nAudSelect];
		nBurnSoundLen = nAudSegLen;
	}

	if (nBurnSoundRate == 0) {
		nBurnSoundRate = 44100;
		nBurnSoundLen = (nBurnSoundRate * 100 + (nBurnFPS >> 1)) / nBurnFPS;
	}

	if (!bVidOkay) {

		VidInit();
		if (!bVidOkay && nVidFullscreen) {

			nVidFullscreen = 0;

			MediaExit();
			return (MediaInit());
		}
		if (!nVidFullscreen) {
			ScrnSize();
		}

		if (!bVidOkay) {
			bprintf(PRINT_ERROR, _T("*** Couldn't initialise the video output (%s).\n"), VidGetModuleName());
		}

		if (bVidOkay && ((bRunPause && bAltPause) || !bDrvOkay)) {
			VidRedraw();
		}
	}

	return 0;
}

INT32 MediaExit()
{
	nBurnSoundRate = 0;
	pBurnSoundOut = NULL;

	AudSoundExit();

	VidExit();

	InputExit();

	InpdDestroy();

	ScrnExit();

	return 0;
}
