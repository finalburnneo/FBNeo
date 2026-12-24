#include "burner.h"
#include "neocdlist.h"
#include "pcecdlist.h"
#include "segacdlist.h"
#include "psxcdlist.h"

INT32 bDrvOkay = 0;

TCHAR szAppRomPaths[DIRS_MAX][MAX_PATH] = {
	{ _T("roms/")			},
	{ _T("roms/arcade/")	},
	{ _T("roms/megadrive/")	},
	{ _T("roms/pce/")		},
	{ _T("roms/sgx/")		},
	{ _T("roms/tg16/")		},
	{ _T("roms/coleco/")	},
	{ _T("roms/sg1000/")	},
	{ _T("roms/gamegear/")	},
	{ _T("roms/sms/")		},
	{ _T("roms/msx/")		},
	{ _T("roms/spectrum/")	},
	{ _T("roms/nes/")		},
	{ _T("roms/fds/")		},
	{ _T("roms/snes/")		},
	{ _T("roms/gba/")		},
	{ _T("roms/ngp/")		},
	{ _T("roms/channelf/")	},
	{ _T("roms/astrocade/")	},
	{ _T("roms/romdata/")	},
	{ _T("roms/atari2600/")	},
	{ _T("roms/32x/")		},
	{ _T("")				}
};

TCHAR szAppQuickPath[MAX_PATH] = _T("");
INT32 nQuickOpen = 0;

static bool bSaveRAM = false;

static INT32 nNeoCDZnAudSampleRateSave = 0;

static INT32 DrvBzipOpen()
{
	BzipOpen(false);

	switch (BzipStatus()) {
		case BZIP_STATUS_BADDATA: {
			FBAPopupDisplay(PUF_TYPE_WARNING);
			break;
		}
		case BZIP_STATUS_ERROR: {
			FBAPopupDisplay(PUF_TYPE_ERROR);

#if 0 || !defined FBNEO_DEBUG
			BzipClose();
			return 1;
#endif

			break;
		}
		default: {

#if 0 && defined FBNEO_DEBUG
			FBAPopupDisplay(PUF_TYPE_INFO);
#else
			FBAPopupDisplay(PUF_TYPE_INFO | PUF_TYPE_LOGONLY);
#endif

		}
	}

	return 0;
}

static INT32 DoLibInit()
{
	INT32 nRet = 0;

	RomDataInit();

	if (DrvBzipOpen()) {
		RomDataExit();
		return 1;
	}

	if ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) != HARDWARE_SNK_MVS) {
		if (!bQuietLoading) {
			ProgressCreate();
			if (BurnDrvGetTextA(DRV_SAMPLENAME) != NULL) {
				BurnSetProgressRange(0.99);
			}
		}
	}

	nRet = BurnDrvInit();

	RomDataSetFullName();

	BzipClose();

	if (!bQuietLoading) ProgressDestroy();

	IpsPatchExit();

	if (nRet) {
		return 3;
	} else {
		return 0;
	}
}

static INT32 __cdecl DrvLoadRom(UINT8* Dest, INT32* pnWrote, INT32 i)
{
	INT32 nRet;

	BzipOpen(false);

	if ((nRet = BurnExtLoadRom(Dest, pnWrote, i)) != 0) {
		char* pszFilename;

		BurnDrvGetRomName(&pszFilename, i, 0);

		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_REQUEST), pszFilename, BurnDrvGetText(DRV_NAME));
		FBAPopupDisplay(PUF_TYPE_ERROR);
	}

	BzipClose();

	BurnExtLoadRom = DrvLoadRom;

	ScrnTitle();

	return nRet;
}

INT32 __cdecl DrvCartridgeAccess(BurnCartrigeCommand nCommand)
{
	switch (nCommand) {
		case CART_INIT_START:
			if (!bQuietLoading) {
				ProgressCreate();
				if (BurnDrvGetTextA(DRV_SAMPLENAME) != NULL) {
					BurnSetProgressRange(0.99);
				}
			}
			if (DrvBzipOpen()) {
				return 1;
			}
			break;
		case CART_INIT_END:
			if (!bQuietLoading) ProgressDestroy();
			BzipClose();
			break;
		case CART_EXIT:
			break;
		default:
			return 1;
	}

	return 0;
}

void NeoCDZRateChangeback()
{
	if (nNeoCDZnAudSampleRateSave != 0) {
		bprintf(PRINT_IMPORTANT, _T("Switching sound rate back to user-selected %dhz\n"), nNeoCDZnAudSampleRateSave);
		nAudSampleRate[nAudSelect] = nNeoCDZnAudSampleRateSave;
		nNeoCDZnAudSampleRateSave = 0;
	}
}

static void NeoCDZRateChange()
{
	if (nAudSampleRate[nAudSelect] != 44100) {
		nNeoCDZnAudSampleRateSave = nAudSampleRate[nAudSelect];
		bprintf(PRINT_IMPORTANT, _T("Switching sound rate to 44100hz (from %dhz) as required by NeoGeo, PCE & Sega CD\n"), nNeoCDZnAudSampleRateSave);
		nAudSampleRate[nAudSelect] = 44100;
	}
}

INT32 DrvInit(INT32 nDrvNum, bool bRestore)
{
	INT32 nStatus;

	DrvExit();
	MediaExit();

	nBurnDrvActive = nDrvNum;

	if ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_SNK_MVS) {

		BurnExtCartridgeSetupCallback = DrvCartridgeAccess;

		if (!bQuietLoading) {
			if (SelMVSDialog()) {
				POST_INITIALISE_MESSAGE;
				return 0;
			}
		}
	}

	INT32 nHardware = BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK;
	if (nHardware == HARDWARE_SNK_NEOCD || nHardware == HARDWARE_PCENGINE_PCE_CD || nHardware == HARDWARE_SEGA_MEGACD || nHardware == HARDWARE_SONY_PSX_CONSOLE) {
		if (CDEmuInit()) {
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_CDEMU_INI_FAIL));
			FBAPopupDisplay(PUF_TYPE_ERROR);

			POST_INITIALISE_MESSAGE;
			return 0;
		}

		if (nHardware == HARDWARE_SNK_NEOCD) {
			NeoCDInfo_Init();
			NeoCDZRateChange();
		} else if (nHardware == HARDWARE_PCENGINE_PCE_CD) {
			PceCDInfo_Init();
			NeoCDZRateChange();
		} else if (nHardware == HARDWARE_SEGA_MEGACD) {
			SegaCDInfo_Init();
			NeoCDZRateChange();
		} else if (nHardware == HARDWARE_SONY_PSX_CONSOLE) {
			PsxCDInfo_Init();
		}
	}

	{
		bVidOkay = 1;
		bAudOkay = 1;
		if (bDontInitMedia == false) MediaInit();
		bVidOkay = 0;
		bAudOkay = 0;
	}

	nMaxPlayers = BurnDrvGetMaxPlayers();
	GameInpInit();

	if(ConfigGameLoad(true)) {
		ConfigGameLoadHardwareDefaults();
	}
	InputMake(true);
	GameInpDefault();

	if (kNetGame) {
		nBurnCPUSpeedAdjust = 0x0100;
	}

	nStatus = DoLibInit();

	if (nStatus) {
		if (nStatus & 2) {
			BurnDrvExit();

			ScrnTitle();

			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_BURN_INIT), BurnDrvGetFullNameLocalised());
			FBAPopupDisplay(PUF_TYPE_WARNING);

			if (NULL != pDataRomDesc) {
				RomDataExit();
			}
		}

		NeoCDZRateChangeback();
		CDEmuExit();

		POST_INITIALISE_MESSAGE;
		return 1;
	}

	BurnExtLoadRom = DrvLoadRom;

	bDrvOkay = 1;

	MacroRecInit();

	if (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
		nScreenSize = nScreenSizeVer;
		bVidArcaderes = bVidArcaderesVer;
	} else {
		nScreenSize = nScreenSizeHor;
		bVidArcaderes = bVidArcaderesHor;
	}

	bSaveRAM = false;
	if (bRestore) {
		StatedAuto(0);
		bSaveRAM = true;
	}

	if (bCheatsAllowed) ConfigCheatLoad();

	nBurnLayer = 0xFF;

	RunReset();

	VidExit();
	POST_INITIALISE_MESSAGE;
	CallRegisteredLuaFunctions(LUACALL_ONSTART);

	return 0;
}

INT32 DrvInitCallback()
{
	return DrvInit(nBurnDrvActive, false);
}

INT32 DrvExit()
{
	if (bDrvOkay) {
		ScrnExitLua();
		NeoCDZRateChangeback();
		StopReplay();
		VidExit();

		InpdDestroy();

		if (nBurnDrvActive < nBurnDrvCount) {
			{
				MemCardEject();

#ifdef BUILD_PGM2
				MemCardEjectPGM2Slot(0);
				MemCardEjectPGM2Slot(1);
				MemCardEjectPGM2Slot(2);
				MemCardEjectPGM2Slot(3);
#endif
			}

			if (bSaveRAM) {
				StatedAuto(1);
				bSaveRAM = false;
			}

			MacroRecExit();
			ConfigGameSave(bSaveInputs);
			GameInpExit();
			BurnDrvExit();
		}
	}

	BurnExtLoadRom = NULL;
	bDrvOkay       = 0;
	bRunPause      = 0;

	if (bAudOkay && pBurnSoundOut) {
		memset(nAudNextSound, 0, nAudSegLen << 2);
	}

	CDEmuExit();
	RomDataExit();

	BurnExtCartridgeSetupCallback = NULL;
	nBurnDrvActive = ~0U;

	return 0;
}
