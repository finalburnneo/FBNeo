#include "burner.h"

extern TCHAR szPlaceHolder[MAX_PATH];
extern bool uiOwnerDrawActive;
extern UINT32 nUiColorTheme;

#include <dirent.h>
#include <sys/stat.h>
#include <set>
#include <thread>
#include <utility>

INT32 nIniVersion = 0;
bool bMonitorAutoCheck = true;
INT32 nAudSDLDeviceFrames = 0;

static void CreateConfigName(TCHAR* szConfig)
{
	_stprintf(szConfig, _T("config/%s.ini"), _T("fbneo"));
	return;
}


SubDirInfo _SubDirInfo[DIRS_MAX];
static std::thread LSDThreads[DIRS_MAX];

static int ends_with_slash(const TCHAR* dirPath)
{
	UINT32 len = _tcslen(dirPath);
	if (0 == len) return 0;

	return (dirPath[len - 1] == _T('/'));
}

static void TraverseDirectory(const TCHAR* dirPath, TCHAR*** pszArray, UINT32* pnCount, std::set<std::pair<dev_t, ino_t>>* pVisited)
{
	if (NULL == dirPath || _T('\0') == dirPath[0]) return;

	struct stat st;
	if (stat(dirPath, &st) != 0 || !S_ISDIR(st.st_mode)) return;
	if (!pVisited->insert({ st.st_dev, st.st_ino }).second) return;

	DIR* pDir = opendir(dirPath);
	if (NULL == pDir) return;

	const TCHAR* szFormatB = ends_with_slash(dirPath) ? _T("%s%s") : _T("%s/%s");

	struct dirent* pEntry;
	while ((pEntry = readdir(pDir)) != NULL) {
		if (0 == _tcscmp(pEntry->d_name, _T(".")) || 0 == _tcscmp(pEntry->d_name, _T("..")))
			continue;

		if ((_tcslen(dirPath) + _tcslen(pEntry->d_name)) > (MAX_PATH - 8))
			continue;

		TCHAR subDirPath[MAX_PATH] = { 0 };
		_stprintf(subDirPath, szFormatB, dirPath, pEntry->d_name);

		if (pEntry->d_type != DT_DIR) {
			if (pEntry->d_type != DT_LNK && pEntry->d_type != DT_UNKNOWN) continue;
			struct stat sub;
			if (stat(subDirPath, &sub) != 0 || !S_ISDIR(sub.st_mode)) continue;
		}

		TCHAR szCmp[MAX_PATH] = { 0 };
		_stprintf(szCmp, _T("%s/"), subDirPath);

		bool bSkip = false;
		for (INT32 i = 0; i < DIRS_MAX; i++) {
			if (0 == _tcscmp(szCmp, szAppRomPaths[i])) {
				bSkip = true; break;
			}
		}
		if (!bSkip) {
			TCHAR** newArray = (TCHAR**)realloc(*pszArray, (*pnCount + 1) * sizeof(TCHAR*));
			*pszArray = newArray;
			(*pszArray)[*pnCount] = (TCHAR*)malloc(MAX_PATH * sizeof(TCHAR));
			_tcscpy((*pszArray)[(*pnCount)++], szCmp);
		}

		TraverseDirectory(subDirPath, pszArray, pnCount, pVisited);
	}

	closedir(pDir);
}

static void TraverseDirsProc(SubDirInfo* pSubDirInfo)
{
	std::set<std::pair<dev_t, ino_t>> Visited;
	TraverseDirectory(pSubDirInfo->BaseDir, &(pSubDirInfo->SubDirs), &(pSubDirInfo->nCount), &Visited);
}

void SubDirThreadExit()
{
	for (INT32 i = 0; i < DIRS_MAX; i++) {
		if (LSDThreads[i].joinable()) LSDThreads[i].join();
	}
}

static void FreeSubDirsInfo()
{
	for (INT32 i = 0; i < DIRS_MAX; i++) {
		if (NULL != _SubDirInfo[i].SubDirs) {
			for (UINT32 j = 0; j < _SubDirInfo[i].nCount; j++) {
				if (NULL != _SubDirInfo[i].SubDirs[j]) {
					free(_SubDirInfo[i].SubDirs[j]);
					_SubDirInfo[i].SubDirs[j] = NULL;
				}
			}
			free(_SubDirInfo[i].SubDirs);
			_SubDirInfo[i].SubDirs = NULL;
			_SubDirInfo[i].nCount = 0;
		}
	}
}

void DestroySubDir()
{
	SubDirThreadExit();
	FreeSubDirsInfo();
}

INT32 LookupSubDirThreads()
{
	DestroySubDir();

	if (!(nLoadMenuShowY & (1 << 26)))
		return 1;

	for (INT32 i = 0; i < DIRS_MAX; i++) {
		memset(&(_SubDirInfo[i]), 0, sizeof(SubDirInfo));
		_tcscpy(_SubDirInfo[i].BaseDir, szAppRomPaths[i]);
		if (_SubDirInfo[i].BaseDir[0]) {
			LSDThreads[i] = std::thread(TraverseDirsProc, &_SubDirInfo[i]);
		}
	}

	return 0;
}

INT32 ConfigAppLoad()
{
	TCHAR szConfig[MAX_PATH];
	TCHAR szLine[1024];
	FILE* h;

	CreateConfigName(szConfig);

	if ((h = _tfopen(szConfig, _T("rt"))) == NULL) {
		return 1;
	}

	while (_fgetts(szLine, 1024, h)) {
		INT32 nLen = _tcslen(szLine);

		while (nLen > 0 && (szLine[nLen - 1] == 10 || szLine[nLen - 1] == 13)) {
			szLine[nLen - 1] = 0;
			nLen--;
		}

#define VAR(x) { TCHAR* szValue = LabelCheck(szLine,_T(#x));			\
  if (szValue) x = _tcstol(szValue, NULL, 0); }
#define VARI64(x) { TCHAR* szValue = LabelCheck(szLine,_T(#x));			\
  if (szValue) x = (INT64)strtoll(szValue, NULL, 0); }
#define FLT(x) { TCHAR* szValue = LabelCheck(szLine,_T(#x));			\
  if (szValue) x = _tcstod(szValue, NULL); }
#define STR(x) { TCHAR* szValue = LabelCheck(szLine,_T(#x) _T(" "));	\
  if (szValue) { _tcsncpy(x, szValue, sizeof(x) / sizeof(TCHAR) - 1); x[sizeof(x) / sizeof(TCHAR) - 1] = 0; } }
#define STRKEY(k, x) { TCHAR* szValue = LabelCheck(szLine,_T(#k) _T(" "));	\
  if (szValue) { _tcsncpy(x, szValue, sizeof(x) / sizeof(TCHAR) - 1); x[sizeof(x) / sizeof(TCHAR) - 1] = 0; } }
#define DRV(x) { TCHAR* szValue = LabelCheck(szLine,_T(#x) _T(" "));	\
  if (szValue) x = NameToDriver(szValue); }

		VAR(nIniVersion);

		VAR(nVidRotationAdjust);

		VAR(nVidScrnAspectX);
		VAR(nVidScrnAspectY);
		VAR(bVidArcaderesHor);
		VAR(nScreenSizeHor);

		VAR(nVidVerScrnAspectX);
		VAR(nVidVerScrnAspectY);
		VAR(bVidArcaderesVer);
		VAR(nScreenSizeVer);

		VAR(nWindowSize);
		VAR(bVidIntegerScale);
		VAR(bDoGamma);
		VAR(bHardwareGammaOnly);
		FLT(nGamma);
		VAR(bVidFullStretch);
		VAR(bVidCorrectAspect);

		VAR(bVidVSync);
		VAR(bVidVRR);

		VAR(bVidScanRotate);
		VAR(bMonitorAutoCheck);
		VAR(bForce60Hz);
		VAR(bAlwaysDrawFrames);
		VAR(bRunAhead);

		VAR(nVidSelect);
		VARI64(nVidBlitterOpt[0]);

		VAR(bVidDX9Bilinear);
		VAR(bVidMotionBlur);
		STR(szVidLibrashaderPreset);
		STR(szVidLibrashaderPresetMRU[0]);
		STR(szVidLibrashaderPresetMRU[1]);
		STR(szVidLibrashaderPresetMRU[2]);
		STR(szVidLibrashaderPresetMRU[3]);
		STR(szVidLibrashaderPresetMRU[4]);
		STR(szVidLibrashaderPresetMRU[5]);
		STR(szVidLibrashaderPresetMRU[6]);
		STR(szVidLibrashaderPresetMRU[7]);

		VAR(nInputSelect);
		VAR(bInputRumble);

		VAR(nAudSelect);
		VAR(nAudVolume);
		VAR(nAudSegCount);
		VAR(nInterpolation);
		VAR(nFMInterpolation);
		VAR(nAudSampleRate[0]);
		VAR(nAudDSPModule[0]);
		VAR(nAudSDLDeviceFrames);

		VAR(bDrvSaveAll);
		VAR(bAlwaysProcessKeyboardInput);
		VAR(bSaveInputs);
		VAR(bAlwaysCreateSupportFolders);
		VAR(bAutoPause);
		VAR(nVidSDisplayStatus);
		VAR(bShowFrameTime);
		VAR(bAutoLoadGameList);
		VAR(bModelessMenu);
		VAR(bAdaptivepopup);
#if defined (FBNEO_DEBUG)
		VAR(bDisableDebugConsole);
#endif
		STR(szPlaceHolder);
		VAR(uiOwnerDrawActive);
		VAR(nUiColorTheme);

		VAR(nCDEmuSelect);
		STR(CDEmuImage);

		VAR(nRomsDlgWidth);
		VAR(nRomsDlgHeight);

		VAR(nSupportDlgWidth);
		VAR(nSupportDlgHeight);

		VAR(nSelDlgWidth);
		VAR(nSelDlgHeight);
		VARI64(nLoadMenuShowX);
		VARI64(nLoadMenuHwButton[0]);
		VARI64(nLoadMenuHwButton[1]);
		VARI64(nLoadMenuHwButton[2]);
		VARI64(nLoadMenuHwButton[3]);
		STR(szLoadMenuHwButtonName[0]);
		STR(szLoadMenuHwButtonName[1]);
		STR(szLoadMenuHwButtonName[2]);
		STR(szLoadMenuHwButtonName[3]);
		VAR(nLoadMenuHwActiveBtn);
		VAR(nLoadMenuShowY);
		VAR(nLoadMenuExpand);
		VAR(nLoadMenuBoardTypeFilter);
		VAR(nLoadMenuGenreFilter);
		VAR(nLoadMenuFavoritesFilter);
		VAR(nLoadMenuFamilyFilter);

		VAR(bSkipStartupCheck);
		VAR(bEnableIcons);
		VAR(bIconsOnlyParents);
		VAR(nIconsSize);
		VAR(bIconsByHardwares);

		STR(szAppRomPaths[0]);
		STR(szAppRomPaths[1]);
		STR(szAppRomPaths[2]);
		STR(szAppRomPaths[3]);
		STR(szAppRomPaths[4]);
		STR(szAppRomPaths[5]);
		STR(szAppRomPaths[6]);
		STR(szAppRomPaths[7]);
		STR(szAppRomPaths[8]);
		STR(szAppRomPaths[9]);
		STR(szAppRomPaths[10]);
		STR(szAppRomPaths[11]);
		STR(szAppRomPaths[12]);
		STR(szAppRomPaths[13]);
		STR(szAppRomPaths[14]);
		STR(szAppRomPaths[15]);
		STR(szAppRomPaths[16]);
		STR(szAppRomPaths[17]);
		STR(szAppRomPaths[18]);
		STR(szAppRomPaths[19]);
		STR(szAppRomPaths[20]);
		STR(szAppRomPaths[21]);

		STR(szNeoCDGamesDir);

		STR(szAppPreviewsPath);
		STR(szAppTitlesPath);
		STR(szAppCheatsPath);
		STR(szAppHiscorePath);
		STR(szAppSamplesPath);
		STR(szAppSnesMsu1Path);
		STR(szAppOstPath);
		STR(szAppArtworkPath);
		STR(szAppHDDPath);
		STR(szAppIpsPath);
		STR(szAppRomdataPath);
		STR(szAppIconsPath);
		VAR(bNeoCDListScanSub);
		VAR(bRDListScanSub);
		STR(szNeoCDCoverDir);
		STR(szNeoCDPreviewDir);
		STR(szAppBlendPath);
		STR(szAppSelectPath);
		STR(szAppVersusPath);
		STR(szAppHowtoPath);
		STR(szAppScoresPath);
		STR(szAppBossesPath);
		STR(szAppGameoverPath);
		STR(szAppFlyersPath);
		STR(szAppMarqueesPath);
		STR(szAppControlsPath);
		STR(szAppCabinetsPath);
		STR(szAppPCBsPath);
		STR(szAppHistoryPath);
		STR(szAppCommandPath);
		STR(szAppEEPROMPath);

		DRV(nBurnDrvSelect[0]);
		DRV(nBurnDrvSelect[1]);
		DRV(nBurnDrvSelect[2]);
		DRV(nBurnDrvSelect[3]);
		DRV(nBurnDrvSelect[4]);
		DRV(nBurnDrvSelect[5]);

		VAR(nAutoFireRate);

		VAR(bRewindEnabled);
		VARI64(nRewindMemory);

		VAR(EnableHiscores);
		VAR(bBurnUseBlend);
		VAR(bBurnUseRecompiler);
		VAR(bBurnArtworkEnable);
		VAR(nBurnArtworkView);
		VAR(nBurnArtworkMaxHeight);
		VAR(nBurnArtworkScale);
		VAR(nBurnArtworkDefaults);
		VAR(bBurnArtworkLayered);
		VAR(BurnShiftEnabled);
		VAR(bBurnGunDrawReticles);
		VAR(bBurnGunPositionalMode);

		VAR(nSlowMo);

		VAR(bVidAutoSwitchFull);
		VAR(nAvi3x);
		VAR(nIpsSelectedLanguage);
		STRKEY(HorScreen, szQtHorScreen);
		STRKEY(VerScreen, szQtVerScreen);

		STR(szGamelistLocalisationTemplate);
		VAR(nGamelistLocalisationActive);

		STR(szPrevGames[0]);
		STR(szPrevGames[1]);
		STR(szPrevGames[2]);
		STR(szPrevGames[3]);
		STR(szPrevGames[4]);
		STR(szPrevGames[5]);
		STR(szPrevGames[6]);
		STR(szPrevGames[7]);
		STR(szPrevGames[8]);
		STR(szPrevGames[9]);

		VAR(nPlayerDefaultControls[0]);
		STR(szPlayerDefaultIni[0]);
		VAR(nPlayerDefaultControls[1]);
		STR(szPlayerDefaultIni[1]);
		VAR(nPlayerDefaultControls[2]);
		STR(szPlayerDefaultIni[2]);
		VAR(nPlayerDefaultControls[3]);
		STR(szPlayerDefaultIni[3]);

		VAR(nSocd[0]);
		VAR(nSocd[1]);
		VAR(nSocd[2]);
		VAR(nSocd[3]);
		VAR(nSocd[4]);
		VAR(nSocd[5]);

		HotkeysConfigLoadLine(szLine);

#undef STR
#undef STRKEY
#undef DRV
#undef FLT
#undef VARI64
#undef VAR
	}

	fclose(h);

	return 0;
}

INT32 ConfigAppSave()
{
	TCHAR szConfig[MAX_PATH];
	FILE *h;

	if (nCmdOptUsed & 1) {
		return 1;
	}

	CreateConfigName(szConfig);

	if ((h = _tfopen(szConfig, _T("wt"))) == NULL) {
		return 1;
	}

	QtRomPathsForSave(true);

	_ftprintf(h, _T("// ") _T(APP_TITLE) _T(" v%s --- Main Config File\n\n"), szAppBurnVer);
	_ftprintf(h, _T("// Don't edit this file manually unless you know what you're doing\n"));
	_ftprintf(h, _T("// ") _T(APP_TITLE) _T(" will restore default settings when this file is deleted\n"));

#define VAR(x) _ftprintf(h, _T(#x) _T(" %d\n"),  (INT32)(x))
#define VARI64(x) _ftprintf(h, _T(#x) _T(" %lld\n"),  (long long)(x))
#define FLT(x) _ftprintf(h, _T(#x) _T(" %lf\n"), (double)(x))
#define STR(x) _ftprintf(h, _T(#x) _T(" %s\n"),  x)
#define STRKEY(k, x) _ftprintf(h, _T(#k) _T(" %s\n"),  x)
#define DRV(x) _ftprintf(h, _T(#x) _T(" %s\n"),  DriverToName(x))

	_ftprintf(h, _T("\n// The application version this file was saved from\n"));
	_ftprintf(h, _T("nIniVersion 0x%06X"), nBurnVer);

	_ftprintf(h, _T("\n\n\n"));
	_ftprintf(h, _T("// --- Video ------------------------------------------------------------------\n"));

	_ftprintf(h, _T("\n// The aspect ratio of the (Horizontal Oriented) monitor\n"));
	VAR(nVidScrnAspectX);
	VAR(nVidScrnAspectY);
	_ftprintf(h, _T("\n// (Horizontal Oriented) If non-zero, use the same fullscreen resolution as the original arcade game\n"));
	_ftprintf(h, _T("// (Wayland: no mode switching - rendered at the game's resolution, scaled to fill the screen)\n"));
	VAR(bVidArcaderesHor);
	_ftprintf(h, _T("\n// (Horizontal Oriented) Full-screen resolution (0 = the screen's own, 1-4 = game size x N, scaled to fill the screen)\n"));
	VAR(nScreenSizeHor);
	_ftprintf(h, _T("\n// The aspect ratio of the (Vertical Oriented) monitor\n"));
	VAR(nVidVerScrnAspectX);
	VAR(nVidVerScrnAspectY);
	_ftprintf(h, _T("\n// (Vertical Oriented) If non-zero, use the same fullscreen resolution as the original arcade game\n"));
	VAR(bVidArcaderesVer);
	_ftprintf(h, _T("\n// (Vertical Oriented) Full-screen resolution (0 = the screen's own, 1-4 = game size x N, scaled to fill the screen)\n"));
	VAR(nScreenSizeVer);

	_ftprintf(h, _T("\n// If non-zero, do not rotate the graphics for vertical games\n"));
	VAR(nVidRotationAdjust);
	_ftprintf(h, _T("\n// Initial window size (0 = autosize)\n"));
	VAR(nWindowSize);
	_ftprintf(h, _T("\n// Use integer scaling? (1 on, 0 off)\n"));
	VAR(bVidIntegerScale);
	_ftprintf(h, _T("\n// If non-zero, perform gamma correction\n"));
	VAR(bDoGamma);
	_ftprintf(h, _T("\n// If non-zero, don't fall back on software gamma correction\n"));
	VAR(bHardwareGammaOnly);
	_ftprintf(h, _T("\n// Gamma to correct with\n"));
	FLT(nGamma);
	_ftprintf(h, _T("\n// If non-zero, allow stretching of the image to any size\n"));
	VAR(bVidFullStretch);
	_ftprintf(h, _T("\n// If non-zero, stretch the image to the largest size preserving aspect ratio\n"));
	VAR(bVidCorrectAspect);
	_ftprintf(h, _T("\n// If non-zero, try to synchronise blits with the display\n"));
	VAR(bVidVSync);
	_ftprintf(h, _T("\n// If non-zero, use variable refresh rate (G-Sync/FreeSync): present without vsync, paced by the emulation\n"));
	_ftprintf(h, _T("// (Wayland: the compositor drives VRR - enable it in the desktop's display settings)\n"));
	VAR(bVidVRR);
	_ftprintf(h, _T("\n// If non-zero, rotate scanlines and RGB effects for rotated games\n"));
	VAR(bVidScanRotate);
	_ftprintf(h, _T("\n// The selected blitter module\n"));
	VAR(nVidSelect);
	_ftprintf(h, _T("// Renderer options (Win32 nVidBlitterOpt): low byte = SoftFX algorithm, 0x0100 = force the image to the SoftFX size\n"));
	VARI64(nVidBlitterOpt[0]);
	_ftprintf(h, _T("\n// If non-zero, attempt to auto-detect the monitor resolution and aspect ratio\n"));
	VAR(bMonitorAutoCheck);
	_ftprintf(h, _T("\n// If non-zero, force all games to use a 60Hz refresh rate\n"));
	VAR(bForce60Hz);
	_ftprintf(h, _T("\n// If zero, skip frames when needed to keep the emulation running at full speed\n"));
	VAR(bAlwaysDrawFrames);
	_ftprintf(h, _T("\n// If non-zero, enable run-ahead mode for the reduction of input lag\n"));
	VAR(bRunAhead);
	_ftprintf(h, _T("\n// If non-zero, use bi-linear filtering to display the image\n"));
	VAR(bVidDX9Bilinear);
	_ftprintf(h, _T("\n// If non-zero, use motion blur to display the image\n"));
	VAR(bVidMotionBlur);
	_ftprintf(h, _T("\n// RetroArch slang shader preset (.slangp) used through librashader, empty = none\n"));
	_ftprintf(h, _T("// (needs librashader.so - see docs/QT6_LIBRASHADER.md; parameters in config/shaders/<preset>.ini)\n"));
	STR(szVidLibrashaderPreset);
	_ftprintf(h, _T("\n// Recently used shader presets\n"));
	STR(szVidLibrashaderPresetMRU[0]);
	STR(szVidLibrashaderPresetMRU[1]);
	STR(szVidLibrashaderPresetMRU[2]);
	STR(szVidLibrashaderPresetMRU[3]);
	STR(szVidLibrashaderPresetMRU[4]);
	STR(szVidLibrashaderPresetMRU[5]);
	STR(szVidLibrashaderPresetMRU[6]);
	STR(szVidLibrashaderPresetMRU[7]);

	_ftprintf(h, _T("\n\n\n"));
	_ftprintf(h, _T("// --- Sound ------------------------------------------------------------------\n"));

	_ftprintf(h, _T("\n// The selected audio plugin (0 = SDL3)\n"));
	VAR(nAudSelect);
	_ftprintf(h, _T("\n// Audio Volume\n"));
	VAR(nAudVolume);
	_ftprintf(h, _T("\n// Number of frames in sound buffer (= sound lag)\n"));
	VAR(nAudSegCount);
	_ftprintf(h, _T("\n// The order of PCM/ADPCM interpolation\n"));
	VAR(nInterpolation);
	_ftprintf(h, _T("\n// The order of FM interpolation\n"));
	VAR(nFMInterpolation);
	_ftprintf(h, _T("\n// Sample rate\n"));
	VAR(nAudSampleRate[0]);
	_ftprintf(h, _T("\n// DSP module to use for sound enhancement: 0 = none, 1 = low-pass filter\n"));
	VAR(nAudDSPModule[0]);
	_ftprintf(h, _T("\n// (Qt/SDL3) Audio device buffer in samples, on top of the sound buffer (0 = chosen by SDL / the audio server)\n"));
	VAR(nAudSDLDeviceFrames);

	_ftprintf(h, _T("\n\n\n"));
	_ftprintf(h, _T("// --- UI ---------------------------------------------------------------------\n"));
	_ftprintf(h, _T("\n// The filename of the placeholder image to use (empty filename = use built-in)\n"));
	STR(szPlaceHolder);
	_ftprintf(h, _T("\n// The reference to determine which ui Mode is being used True (1) activates the Owner Draw menus False (0) lets Windows handle them\n"));
	_ftprintf(h, _T("// (Qt: 1 = the Light / Dark mode colours below on the menu bar and menus, 0 = the desktop theme)\n"));
	VAR(uiOwnerDrawActive);
	_ftprintf(h, _T("\n// The reference to determine which ui color mode is to be used 0 - Light Mode and 1 - Dark Mode\n"));
	VAR(nUiColorTheme);

	_ftprintf(h, _T("\n\n\n"));
	_ftprintf(h, _T("// --- Input ------------------------------------------------------------------\n"));

	_ftprintf(h, _T("\n// The selected input plugin (0 = Qt keyboard + SDL3 gamepads)\n"));
	VAR(nInputSelect);
	_ftprintf(h, _T("\n// If non-zero, allow games to use gamepad rumble\n"));
	VAR(bInputRumble);

	_ftprintf(h, _T("\n\n\n"));
	_ftprintf(h, _T("// --- Other --------------------------------------------------------------------\n"));

	_ftprintf(h, _T("\n// If non-zero, load and save all ram (the state)\n"));
	VAR(bDrvSaveAll);
	_ftprintf(h, _T("\n// If non-zero, process keyboard input even when the application loses focus\n"));
	VAR(bAlwaysProcessKeyboardInput);
	_ftprintf(h, _T("\n// If non-zero, save the inputs for each game\n"));
	VAR(bSaveInputs);
	_ftprintf(h, _T("\n// If non-zero, create support folders at program start.\n"));
	VAR(bAlwaysCreateSupportFolders);
	_ftprintf(h, _T("\n// If non-zero, pause when the application loses focus\n"));
	VAR(bAutoPause);
	_ftprintf(h, _T("\n// 1 = display pause/record/replay/kaillera icons in the upper right corner of the display\n"));
	VAR(nVidSDisplayStatus);
	_ftprintf(h, _T("\n// If non-zero, show the frame time (average/worst ms) next to the fps counter\n"));
	VAR(bShowFrameTime);
	_ftprintf(h, _T("\n// If non-zero, load game selection dialog at program start.\n"));
	VAR(bAutoLoadGameList);
	_ftprintf(h, _T("\n// Make the menu modeless\n"));
	VAR(bModelessMenu);
	_ftprintf(h, _T("\n// Automatically determines the direction of the popup menu\n"));
	VAR(bAdaptivepopup);
#if defined (FBNEO_DEBUG)
	_ftprintf(h, _T("\n// Disable the text-debug console (hint: needed for debugging with gdb!)\n"));
	VAR(bDisableDebugConsole);
#endif

	_ftprintf(h, _T("\n // The selected CD emulation module\n"));
	VAR(nCDEmuSelect);
	_ftprintf(h, _T("\n // The path to the CD image to use (.cue or .iso)\n"));
	STR(CDEmuImage);

	_ftprintf(h, _T("\n\n\n"));
	_ftprintf(h, _T("// --- Edit ROMs paths Dialogs -------------------------------------------------\n"));
	_ftprintf(h, _T("\n// Edit roms path dialog dimensions\n"));
	VAR(nRomsDlgWidth);
	VAR(nRomsDlgHeight);

	_ftprintf(h, _T("\n\n\n"));
	_ftprintf(h, _T("// --- Edit support file paths Dialogs ----------------------------------------\n"));
	_ftprintf(h, _T("\n// Edit support file paths dialog dimensions\n"));
	VAR(nSupportDlgWidth);
	VAR(nSupportDlgHeight);

	_ftprintf(h, _T("\n\n\n"));
	_ftprintf(h, _T("// --- Load Game Dialogs ------------------------------------------------------\n"));
	_ftprintf(h, _T("\n// Load game dialog dimensions\n"));
	VAR(nSelDlgWidth);
	VAR(nSelDlgHeight);

	_ftprintf(h, _T("\n// Load game dialog options\n"));
	VARI64(nLoadMenuShowX);
	VARI64(nLoadMenuHwButton[0]);
	VARI64(nLoadMenuHwButton[1]);
	VARI64(nLoadMenuHwButton[2]);
	VARI64(nLoadMenuHwButton[3]);
	STR(szLoadMenuHwButtonName[0]);
	STR(szLoadMenuHwButtonName[1]);
	STR(szLoadMenuHwButtonName[2]);
	STR(szLoadMenuHwButtonName[3]);
	VAR(nLoadMenuHwActiveBtn);
	VAR(nLoadMenuShowY);
	VAR(nLoadMenuExpand);

	_ftprintf(h, _T("\n// Load game dialog board type filter options\n"));
	VAR(nLoadMenuBoardTypeFilter);

	_ftprintf(h, _T("\n// Load game dialog genre filter options\n"));
	VAR(nLoadMenuGenreFilter);

	_ftprintf(h, _T("\n// Load game dialog favorites filter options\n"));
	VAR(nLoadMenuFavoritesFilter);

	_ftprintf(h, _T("\n// Load game dialog family filter options\n"));
	VAR(nLoadMenuFamilyFilter);

	_ftprintf(h, _T("\n// If non-zero, DISABLE start-up rom scan (if needed).\n"));
	VAR(bSkipStartupCheck);

	_ftprintf(h, _T("\n// If non-zero, display drivers icons.\n"));
	VAR(bEnableIcons);
	_ftprintf(h, _T("\n// If non-zero, display drivers icons for parents only (use if all icons causes UI issues).\n"));
	VAR(bIconsOnlyParents);
	_ftprintf(h, _T("\n// Specify icons display size, 0 = 16x16 , 1 = 24x24, 2 = 32x32.\n"));
	VAR(nIconsSize);
	_ftprintf(h, _T("\n// If non-zero, display icons by hardwares.\n"));
	VAR(bIconsByHardwares);

	_ftprintf(h, _T("\n// The paths to search for rom zips (include trailing slash)\n"));
	STR(szAppRomPaths[0]);
	STR(szAppRomPaths[1]);
	STR(szAppRomPaths[2]);
	STR(szAppRomPaths[3]);
	STR(szAppRomPaths[4]);
	STR(szAppRomPaths[5]);
	STR(szAppRomPaths[6]);
	STR(szAppRomPaths[7]);
	STR(szAppRomPaths[8]);
	STR(szAppRomPaths[9]);
	STR(szAppRomPaths[10]);
	STR(szAppRomPaths[11]);
	STR(szAppRomPaths[12]);
	STR(szAppRomPaths[13]);
	STR(szAppRomPaths[14]);
	STR(szAppRomPaths[15]);
	STR(szAppRomPaths[16]);
	STR(szAppRomPaths[17]);
	STR(szAppRomPaths[18]);
	STR(szAppRomPaths[19]);
	STR(szAppRomPaths[20]);
	STR(szAppRomPaths[21]);

	_ftprintf(h, _T("\n// The path to search for Neo Geo CDZ isos\n"));
	STR(szNeoCDGamesDir);

	_ftprintf(h, _T("\n// The paths to search for support files (include trailing slash)\n"));
	STR(szAppPreviewsPath);
	STR(szAppTitlesPath);
	STR(szAppCheatsPath);
	STR(szAppHiscorePath);
	STR(szAppSamplesPath);
	STR(szAppSnesMsu1Path);
	STR(szAppOstPath);
	STR(szAppArtworkPath);
	STR(szAppHDDPath);
	STR(szAppIpsPath);
	STR(szAppRomdataPath);
	STR(szAppIconsPath);
	_ftprintf(h, _T("\n// CD Image Library: scan sub-folders of the CD games folder\n"));
	VAR(bNeoCDListScanSub);
	_ftprintf(h, _T("\n// RomData manager: scan sub-folders of the RomData folder\n"));
	VAR(bRDListScanSub);
	STR(szNeoCDCoverDir);
	STR(szNeoCDPreviewDir);
	STR(szAppBlendPath);
	STR(szAppSelectPath);
	STR(szAppVersusPath);
	STR(szAppHowtoPath);
	STR(szAppScoresPath);
	STR(szAppBossesPath);
	STR(szAppGameoverPath);
	STR(szAppFlyersPath);
	STR(szAppMarqueesPath);
	STR(szAppControlsPath);
	STR(szAppCabinetsPath);
	STR(szAppPCBsPath);
	STR(szAppHistoryPath);
	STR(szAppCommandPath);
	STR(szAppEEPROMPath);

	_ftprintf(h, _T("\n// The cartridges to use for emulation of an MVS system\n"));
	DRV(nBurnDrvSelect[0]);
	DRV(nBurnDrvSelect[1]);
	DRV(nBurnDrvSelect[2]);
	DRV(nBurnDrvSelect[3]);
	DRV(nBurnDrvSelect[4]);
	DRV(nBurnDrvSelect[5]);

	_ftprintf(h, _T("\n// Auto-Fire Rate, non-linear - use the GUI to change this setting!\n"));
	VAR(nAutoFireRate);
	_ftprintf(h, _T("\n// Rewind, If non-zero, enable rewind feature.\n"));
	VAR(bRewindEnabled);
	_ftprintf(h, _T("\n// Memory allocated to the Rewind feature, in MegaBytes\n"));
	VARI64(nRewindMemory);
	_ftprintf(h, _T("\n// If non-zero, enable high score saving support.\n"));
	VAR(EnableHiscores);
	_ftprintf(h, _T("\n// If non-zero, enable alpha blending support.\n"));
	VAR(bBurnUseBlend);
	_ftprintf(h, _T("\n// If non-zero, CPU cores with a recompiler use it (MIPS III/IV on x86-64; FBNEO_DRC=1/0 overrides it).\n"));
	VAR(bBurnUseRecompiler);
	_ftprintf(h, _T("\n// If non-zero, load MAME-style artwork packs (drvname.zip w/default.lay) from szAppArtworkPath.\n"));
	VAR(bBurnArtworkEnable);
	VAR(nBurnArtworkView);
	VAR(nBurnArtworkMaxHeight);
	VAR(nBurnArtworkScale);
	VAR(nBurnArtworkDefaults);
	VAR(bBurnArtworkLayered);
	_ftprintf(h, _T("\n// If non-zero, enable gear shifter display support.\n"));
	VAR(BurnShiftEnabled);
	_ftprintf(h, _T("\n// If non-zero, enable lightgun reticle display support.\n"));
	VAR(bBurnGunDrawReticles);
	_ftprintf(h, _T("\n// If non-zero, enable lightgun positional mode (Sinden or real lightgun HW).\n"));
	VAR(bBurnGunPositionalMode);
	_ftprintf(h, _T("\n// If non-zero, enable SlowMo T.A. [0 - 4]\n"));
	VAR(nSlowMo);

	_ftprintf(h, _T("\n// If non-zero, auto-switch to fullscreen after loading game\n"));
	VAR(bVidAutoSwitchFull);
	_ftprintf(h, _T("\n// AVI writer output size: 1 - 3 = 1x - 3x pixels\n"));
	VAR(nAvi3x);
	_ftprintf(h, _T("\n// The language index to use for the IPS Patch Manager dialog.\n"));
	VAR(nIpsSelectedLanguage);
	_ftprintf(h, _T("\n// Monitor for Horizontal Games (Qt screen name, e.g. DP-1; Win32: GDI Identifier)\n"));
	STRKEY(HorScreen, szQtHorScreen);
	_ftprintf(h, _T("\n// Monitor for Vertical Games (Qt screen name, e.g. DP-1; Win32: GDI Identifier)\n"));
	STRKEY(VerScreen, szQtVerScreen);

	_ftprintf(h, _T("\n// Filename of the active gamelist translation template\n"));
	STR(szGamelistLocalisationTemplate);

	_ftprintf(h, _T("\n// If non-zero, enable gamelist localisation\n"));
	VAR(nGamelistLocalisationActive);

	_ftprintf(h, _T("\n// Previously played games\n"));
	STR(szPrevGames[0]);
	STR(szPrevGames[1]);
	STR(szPrevGames[2]);
	STR(szPrevGames[3]);
	STR(szPrevGames[4]);
	STR(szPrevGames[5]);
	STR(szPrevGames[6]);
	STR(szPrevGames[7]);
	STR(szPrevGames[8]);
	STR(szPrevGames[9]);

	_ftprintf(h, _T("\n// Player default controls, number is the index of the configuration in the input dialog\n"));
	VAR(nPlayerDefaultControls[0]);
	STR(szPlayerDefaultIni[0]);
	VAR(nPlayerDefaultControls[1]);
	STR(szPlayerDefaultIni[1]);
	VAR(nPlayerDefaultControls[2]);
	STR(szPlayerDefaultIni[2]);
	VAR(nPlayerDefaultControls[3]);
	STR(szPlayerDefaultIni[3]);

	_ftprintf(h, _T("\n// Index of SOCD settings for each player.\n"));
	VAR(nSocd[0]);
	VAR(nSocd[1]);
	VAR(nSocd[2]);
	VAR(nSocd[3]);
	VAR(nSocd[4]);
	VAR(nSocd[5]);

	HotkeysConfigSave(h);

	_ftprintf(h, _T("\n\n\n"));

#undef STR
#undef STRKEY
#undef DRV
#undef FLT
#undef VARI64
#undef VAR

	fclose(h);

	QtRomPathsForSave(false);

	return 0;
}
