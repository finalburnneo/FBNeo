#pragma once

#include <stdint.h>
#include <limits.h>


#ifndef MAX_PATH
#define MAX_PATH (260)
#endif

#ifndef __cdecl
#define __cdecl
#endif

#ifndef _fastcall
#define _fastcall
#endif

typedef struct tagRECT {
	INT32 left;
	INT32 top;
	INT32 right;
	INT32 bottom;
} RECT;

typedef uint8_t  BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;

#ifndef stricmp
#define stricmp  strcasecmp
#define strnicmp strncasecmp
#endif

void QtPostInitialiseMessage();
#define POST_INITIALISE_MESSAGE QtPostInitialiseMessage()

// main.cpp
extern INT32 nAppVirtualFps;
extern TCHAR szAppBurnVer[16];
extern INT32 nCmdOptUsed;
extern bool bQuietLoading;
extern bool bDontInitMedia;
extern bool bAlwaysProcessKeyboardInput;

char* TCHARToANSI(const TCHAR* pszInString, char* pszOutString, int nOutSize);
TCHAR* ANSIToTCHAR(const char* pszInString, TCHAR* pszOutString, int nOutSize);
#define _TtoA(a)	TCHARToANSI(a, NULL, 0)
#define _AtoT(a)	ANSIToTCHAR(a, NULL, 0)

bool AppProcessKeyboardInput();

INT32 AppDprintf(const TCHAR* pszFormat, ...);
#define dprintf AppDprintf

#include "resource_qt.h"

#define PUF_TYPE_ERROR			(1)
#define PUF_TYPE_WARNING		(2)
#define PUF_TYPE_INFO			(3)
#define PUF_TYPE_LOGONLY		(8)

#define PUF_TEXT_TRANSLATE		(1 << 16)

#define PUF_TEXT_NO_TRANSLATE	(0)
#define PUF_TEXT_DEFAULT		(PUF_TEXT_TRANSLATE)

INT32 FBAPopupDisplay(INT32 nFlags);
INT32 FBAPopupAddText(INT32 nFlags, TCHAR* pszFormat, ...);
INT32 FBAPopupDestroyText();

INT32 ProgressUpdateBurner(double dProgress, const TCHAR* pszText, bool bAbs);
INT32 ProgressCreate();
INT32 ProgressDestroy();

void BzipScanBegin();
void BzipScanEnd();

// drv.cpp
extern INT32 bDrvOkay;
extern TCHAR szAppRomPaths[DIRS_MAX][MAX_PATH];
extern TCHAR szAppQuickPath[MAX_PATH];
extern INT32 nQuickOpen;
INT32 ArchiveNameFindDrv(const TCHAR* pszSelArc);
INT32 IpsGetDrvForQuickOpen(const TCHAR* pszSelDat);
INT32 DrvInit(INT32 nDrvNum, bool bRestore);
INT32 DrvInitCallback();
INT32 DrvExit();
void NeoCDZRateChangeback();

INT32 MediaInit();
INT32 MediaExit();

extern INT32 bRunPause;
extern INT32 bAltPause;
extern INT32 kNetGame;
extern INT32 bAlwaysDrawFrames;
extern INT32 nSlowMo;
INT32 RunReset();
INT32 RunFrame(INT32 bDraw, INT32 bPause);
INT32 RunIdle();
INT32 RunMessageLoop();
bool EmulatorAppIsFast();
void EmulatorAppDoFast(bool dofast);

extern INT32 bDrvSaveAll;
INT32 StatedAuto(INT32 bSave);
INT32 StatedLoad(INT32 nSlot);
INT32 StatedSave(INT32 nSlot);
INT32 StatedUNDO(INT32 nSlot);

#define SHOW_PREV_GAMES		(10)
extern INT32 nWindowSize;
extern INT32 nScreenSizeHor, nScreenSizeVer, nScreenSize;
extern TCHAR szPrevGames[SHOW_PREV_GAMES][64];
extern INT32 nSavestateSlot;
void QuitGame();
void SetPauseMode(bool bPause);
INT32 BurnerLoadDriver(TCHAR* pszDriverName);
void PausedRedraw();
INT32 ScrnInit();
INT32 ScrnExit();
INT32 ScrnSize();
INT32 ScrnTitle();
void UpdatePreviousGameList();
bool BurnerDrvIsCDSystem();

int PaletteViewerDialogCreate();
extern TCHAR szGamelistLocalisationTemplate[MAX_PATH];
extern bool nGamelistLocalisationActive;
void BurnerDoGameListLocalisation();
void BurnerExitGameListLocalisation();
const TCHAR* BurnerGameListLocalisedName();
TCHAR* BurnDrvGetFullNameLocalised(UINT32 nFlags = 0);
int FBALocaliseGamelistLoadTemplate();
int FBALocaliseGamelistCreateTemplate();
int FBALocaliseGamelistReset();
class QString;
INT32 CDSystemGetDrvIndex(const TCHAR* pszDrvName);
INT32 is_netgame_or_recording();
INT32 BurnerQuickLoad(const INT32 nMode, const TCHAR* pszSelect);
void QuickLoadDialog(INT32 nMode);
void CDSelectImage();
QString CDSelectImageText();
class QWidget;
QString QtGetSaveFileName(QWidget* pParent, const QString& szTitle, const QString& szStart, const QString& szFilter, const QString& szDefExt, bool bOverwritePrompt);
void CDChangeDiscMenu();
extern bool bNeoCDListScanSub;
INT32 NeoCDList_Init();
class QWidget;
extern bool bRDListScanSub;
INT32 RomDataCheck(const TCHAR* pszDatFile);
bool RomDataSetQuickPath(const TCHAR* pszSelDat);
TCHAR* RomdataGetZipName(const TCHAR* pszFileName);
TCHAR* RomdataGetDrvName(const TCHAR* pszFileName);
TCHAR* RomdataGetFullName(const TCHAR* pszFileName);
bool FindZipNameFromDats(const TCHAR* dirPath, const char* pszZipName, TCHAR* pszFindDat);
void RomdataListFindDats(const TCHAR* dirPath, void (*pAdd)(const TCHAR* pszDatFile, void* pUser), void* pUser);
bool RomdataListInfo(const TCHAR* pszDatFile, QString* pFullName, QString* pRomSet, QString* pDrvName, QString* pHardware);
bool RomDataExportTemplate(QWidget* pParent, const INT32 nDrvSelect);
void RomDataStateBackup();
void RomDataStateRestore();
const TCHAR* RomDataGetFullName();
INT32 RomDataManagerInit();
INT32 RomDataLoadDriver(const TCHAR* pszSelDat);
char* RomdataGetDrvName();
#define		ICON_16x16			0
#define		ICON_24x24			1
#define		ICON_32x32			2
extern bool bEnableIcons, bIconsOnlyParents, bIconsByHardwares;
extern int nIconsSize, nIconsSizeXY;
void CreateDrvIconsCache();
void DestroyDrvIconsCache();
class QPixmap;
QPixmap DrvIcon(UINT32 nDrv);
extern INT32 nAviStatus, nAvi3x;
INT32 AviStart();
void AviStop();
INT32 AviRecordFrame(INT32 bDraw);
int AboutCreate();
int FirstUsageCreate();
extern FILE* WaveLog;
int WaveLogStart();
int WaveLogStop();
int SystemInfoCreate();
extern int nMemoryCardStatus;
bool HasMemCard();
int MemCardCreate();
int MemCardSelect();
int MemCardInsert();
int MemCardEject();
int MemCardToggle();
const TCHAR* MemCardFileName();
#ifdef BUILD_PGM2
bool IsPGM2WithCards();
INT32 MemCardPGM2Slots();
extern TCHAR szPgm2CardFile[4][MAX_PATH];
extern int nPgm2CardStatus[4];
int MemCardCreatePGM2Slot(int slot);
int MemCardSelectPGM2Slot(int slot);
int MemCardInsertPGM2Slot(int slot);
int MemCardEjectPGM2Slot(int slot);
#endif
extern INT32 nReplayStatus;
extern bool bReplayReadOnly;
extern bool bReplayFrameCounterDisplay;
extern bool bReplayDontClose;
INT32 RecordInput();
INT32 ReplayInput();
INT32 StartRecord();
INT32 StartReplay(const TCHAR* szFileName = NULL);
void StopReplay();
int StartFromReset(TCHAR* szDriverName, bool bLoadSram);
extern TCHAR szQtHorScreen[32], szQtVerScreen[32];
int ChooseMonitorCreate();
void ScrnSetArtworkTarget();
bool ScrnHasFocus();
#if defined (FBNEO_DEBUG)
extern bool bDisableDebugConsole;
enum { DEBUGCONSOLE_TEXT = 0, DEBUGCONSOLE_UI, DEBUGCONSOLE_BRIGHT, DEBUGCONSOLE_ERROR, DEBUGCONSOLE_NORMAL };
void QtDebugConsoleOpen();
void QtDebugConsoleWrite(INT32 nColour, const char* pszText);
void QtDebugConsoleClose();
#endif
int DebugCreate();
int DebugExit();
bool DbgIsOpen();
INT32 MacroRecInit();
INT32 MacroRecExit();
void MacroRecFrame();
extern void (*cBurnerKeyCallback)(UINT8 code, UINT8 KeyType, UINT8 down);
void MacroRecDlgUpdate();
INT32 MacroRecDlgCreate();
void MacroRecToggleRecord();
bool MacroRecIsOpen();
void QtLuaMessage(const char* pszText, const char* pszTitle);
const char* QtLuaPopup(const char* pszText, const char* pszTitle, int nType, int nIcon);
bool QtLuaAskKill();
void QtLuaConsolePrint(INT64 nUid, const char* pszText);
void QtLuaOnStart(INT64 nUid);
void QtLuaOnStop(INT64 nUid);
bool QtLuaConsoleIsOpen();
int QtLuaKeyDown(int nVK);
void QtLuaMouse(INT32* pX, INT32* pY, INT32* pW, INT32* pH);
void ScrnInitLua();
void ScrnExitLua();
void LuaConsoleCommand(INT32 nAction);
bool LuaConsoleIsOpen();
void EmulatorAppDoFast(bool dofast);
extern bool bModelessMenu;
extern bool bAdaptivepopup;
extern INT32 bAutoPause;
bool InpdIsOpen();
extern bool bInpCheatDlgOpen;
extern bool bInpDIPSWDlgOpen;
extern bool bAutoLoadGameList;

extern INT32 nIniVersion;
extern bool bMonitorAutoCheck;
extern INT32 nAudSDLDeviceFrames;
void AudSDL3Shutdown();
INT32 ConfigAppLoad();
INT32 ConfigAppSave();
struct SubDirInfo {
	TCHAR   BaseDir[MAX_PATH];
	TCHAR** SubDirs;
	UINT32  nCount;
};
extern SubDirInfo _SubDirInfo[DIRS_MAX];
INT32 LookupSubDirThreads();
void SubDirThreadExit();
void DestroySubDir();

extern INT32 BurnShiftEnabled;
extern bool bBurnGunDrawReticles;
extern bool bBurnGunPositionalMode;

#define LIBRA_PRESET_MRU_SIZE 8
extern TCHAR szVidLibrashaderPreset[MAX_PATH];
extern TCHAR szVidLibrashaderPresetMRU[LIBRA_PRESET_MRU_SIZE][MAX_PATH];
bool VidQtSetShader(const TCHAR* szPath);
bool VidQtShaderLoaded();
void VidQtShaderRemember(const TCHAR* szPath);
bool VidQtGLBelow33();
bool VidQtPicture(RECT* pRect, INT32* pnGameWidth, INT32* pnGameHeight);
INT32 VidQtShaderParamCount();
bool VidQtShaderGetParam(INT32 n, const char** pszName, const char** pszDesc, float* pValue, float* pMin, float* pMax, float* pStep, float* pDefault);
void VidQtShaderSetParam(INT32 n, float fValue);
INT32 VidQtShaderSaveParams();

INT32 SFactdCreate();

int QtGLProbeMain();
void QtGLOverrideCheck();
bool QtGLOverrideNeedsRestart();
void QtGLOverrideRestart(const TCHAR* szPreset);
bool QtGLOverrideRestartRequested();
void QtGLOverrideExec(char** argv);

INT32 ShaderParamsDialog();

class QWidget;
extern char* gameAv;
extern bool avOk;
extern bool bSkipStartupCheck;
extern bool bRescanRoms;
extern INT32 nRomsDlgWidth, nRomsDlgHeight;
INT32 RomsDirCreate(QWidget* pParent);
extern INT32 nSupportDlgWidth, nSupportDlgHeight;
extern TCHAR szNeoCDGamesDir[MAX_PATH], szNeoCDCoverDir[MAX_PATH], szNeoCDPreviewDir[MAX_PATH];
INT32 SupportDirCreate(QWidget* pParent);
extern bool bAlwaysCreateSupportFolders;
extern bool bShowFrameTime;
INT32 CreateROMInfo(QWidget* pParent);
INT32 WriteGameAvb();
void FreeROMInfo();

extern UINT64 nLoadMenuShowX;
extern UINT64 nLoadMenuHwButton[4];
extern TCHAR szLoadMenuHwButtonName[4][MAX_PATH];
extern INT32 nLoadMenuHwActiveBtn;
extern INT32 nLoadMenuShowY;
extern INT32 nLoadMenuExpand;
extern INT32 nLoadMenuBoardTypeFilter;
extern INT32 nLoadMenuGenreFilter;
extern INT32 nLoadMenuFavoritesFilter;
extern INT32 nLoadMenuFamilyFilter;
extern INT32 nSelDlgWidth, nSelDlgHeight;
extern bool bDialogCancel;
INT32 SelDialog(INT32 nMVSCartsOnly, QWidget* pParent);
int SelMVSDialog();
void LoadFavorites();
void QtSetFavorite(bool bAdd);
class QString;
class QPixmap;
QString QtGenreInfo();
QPixmap QtLoadSupportImage(const TCHAR* szPath, const char* szPrefix);
INT32 GameInfoDialogCreate(QWidget* pParent, INT32 nDrvSel);
extern INT32 nIpsSelectedLanguage;
void QtRomPathsForSave(bool bBegin);
INT32 GetIpsNumPatches();
INT32 LoadIpsActivePatches();
INT32 IpsManagerCreate(QWidget* pParent);
void MarkGameAvScanned(UINT32 nDrv);
INT32 CheckFavorites(char* name);

INT32 InpCheatCreate();
bool CheatSearchActive();
void CheatSearchMenuStart();
void CheatSearchMenuCompare(INT32 nType);
void CheatSearchMenuDump();
void CheatSearchMenuExit();

extern UINT32 nInpsInput;
extern UINT32 nInpcInput;
INT32 InpdCreate();
void InpdDestroy();
INT32 InpdUpdate();
INT32 InpdListMake(INT32 bBuild);
INT32 InpsUpdate();

void InpDIPSWResetDIPs();
INT32 InpDIPSWCreate();

#define HOTKEY_MOD_SHIFT	0x0100
#define HOTKEY_MOD_CTRL		0x0200
#define HOTKEY_MOD_ALT		0x0400
#define HOTKEY_MOD_MASK		(HOTKEY_MOD_SHIFT | HOTKEY_MOD_CTRL | HOTKEY_MOD_ALT)
#define HOTKEY_KEY_MASK		(HOTKEY_MOD_MASK | 0xFF)
enum {
	HOTKEY_ACT_NONE = 0,
	HOTKEY_ACT_FFWD,
	HOTKEY_ACT_FFWD_TOGGLE,
	HOTKEY_ACT_REWIND,
	HOTKEY_ACT_EXIT_FULLSCREEN,
	HOTKEY_ACT_TOGGLE_MENU,
	HOTKEY_ACT_TOGGLE_FPS,
	HOTKEY_ACT_TOGGLE_FRAMECOUNTER,
	HOTKEY_ACT_MUTE,
	HOTKEY_ACT_VOLUME_UP,
	HOTKEY_ACT_VOLUME_DOWN,
	HOTKEY_ACT_VOLUME_UP_FINE,
	HOTKEY_ACT_VOLUME_DOWN_FINE,
	HOTKEY_ACT_LUA_OPEN,
	HOTKEY_ACT_LUA_CLOSE,
	HOTKEY_ACT_LUA_RUN,
	HOTKEY_ACT_LUA_STOP,
	HOTKEY_ACT_LUA_BROWSE,
	HOTKEY_ACT_NETPLAY_CHAT,
	HOTKEY_ACT_KEYBOARD_GRAB,
};
UINT32 HotkeyVKFromKey(INT32 nQtKey, UINT32 nQtModifiers, UINT32 nNativeScanCode);
UINT32 HotkeyModsFromQt(UINT32 nQtModifiers);
INT32 HotkeyFindAction(UINT32 nVK, UINT32 nMods);
const TCHAR* HotkeyFindCommand(UINT32 nVK, UINT32 nMods);
bool HotkeyActionUsesKey(INT32 nAction, UINT32 nVK);
UINT16 HotkeyCommandKey(const TCHAR* szName);
void HotkeyToString(UINT16 nKey, TCHAR* szString, INT32 nLen);
void HotkeysConfigLoadLine(TCHAR* szLine);
void HotkeysConfigSave(FILE* h);
int HotkeysCreate();

void RunHotkeyKeyDown(UINT32 nVK, UINT32 nMods, bool bRepeat);
void RunHotkeyKeyUp(UINT32 nVK);
extern bool bKeyboardGrab;
void RunSetKeyboardGrab(bool bGrab);
bool RunHotkeyActionAvailable(INT32 nAction);

bool MenuHasCommand(const TCHAR* szName);
void MenuRunCommand(const TCHAR* szName);
