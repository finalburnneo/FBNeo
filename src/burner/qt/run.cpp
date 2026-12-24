#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>

#include "burner.h"
#include "scrn_qt.h"
#include "inp_qt.h"
#include "menu_qt.h"

#include <time.h>

INT32 bRunPause = 0;
INT32 bAltPause = 0;

INT32 bAlwaysDrawFrames = 0;

bool bShowFPS = false;
bool bShowFrameTime = false;

static bool bMute = false;
static INT32 nOldAudVolume;

INT32 kNetGame = 0;

static UINT32 nNormalLast = 0;
static INT32 nNormalFrac = 0;

static bool bAppDoStep = 0;
static bool bAppDoFast = 0;
static bool bAppDoFasttoggled = 0;
static bool bAppDoRewind = 0;

static INT32 nFastSpeed = 6;

#define FFWD_GHOST_FRAME 0x8000

INT32 nSlowMo = 0;
static INT32 flippy = 0;

static bool bInitialiseMessage = false;

void QtPostInitialiseMessage()
{
	bInitialiseMessage = true;
}

bool EmulatorAppIsFast() {
	return bAppDoFast;
}

void EmulatorAppDoFast(bool dofast) {
	bAppDoFast = dofast;
	bAppDoFasttoggled = 0;
}


static INT64 AppTimeNs()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (INT64)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static UINT32 AppTimeMs()
{
	return (UINT32)(AppTimeNs() / 1000000LL);
}

static void AppSleepNs(INT64 nNs)
{
	struct timespec ts;
	ts.tv_sec = nNs / 1000000000LL;
	ts.tv_nsec = nNs % 1000000000LL;
	clock_nanosleep(CLOCK_MONOTONIC, 0, &ts, NULL);
}


#define FPS_NS						1000000000LL
static INT64 nFpsLast = 0;
static UINT32 nFramesPresented = 0;
static bool bFPSWindowStart = true;
static bool bFPSWindowFast = false;
static bool bFPSFirstUpdate = true;

#define FPS_FIRST_UPDATE_MS			500
#define FPS_CHANGE_FRAMES			1.5

static TCHAR szFPSLastNormal[32] = _T("");
static INT32 nFPSLastNormalColour = 0;

#define FPS_SETTLE_FRAMES	5
static INT32 nFPSSettle = 0;
static INT64 nFPSLastCall = 0;

#define FPS_HISTORY_SIZE	512
#define FPS_HISTORY_SECS	4
static INT64 nFPSHistTime[FPS_HISTORY_SIZE];
static UINT32 nFPSHistCount[FPS_HISTORY_SIZE];
static INT32 nFPSHistHead = 0;
static INT32 nFPSHistSize = 0;

static INT64 nFrameTimeSum = 0;
static INT64 nFrameTimeMax = 0;
static UINT32 nFrameTimeCount = 0;

static void FrameTimeReset()
{
	nFrameTimeSum = 0;
	nFrameTimeMax = 0;
	nFrameTimeCount = 0;
}

static void FrameTimeAdd(INT64 nNs)
{
	nFrameTimeSum += nNs;
	if (nNs > nFrameTimeMax) nFrameTimeMax = nNs;
	nFrameTimeCount++;
}

static void PrintFPS(double fps)
{
	if (bShowFPS && bDrvOkay) {
		TCHAR s[32];
		INT32 nColour = 0xDFDFFF;

		if (bShowFrameTime && nFrameTimeCount) {
			const double avg_ms = (double)nFrameTimeSum / nFrameTimeCount / 1e6;
			const double max_ms = (double)nFrameTimeMax / 1e6;
			const double budget_ms = (nBurnFPS > 0) ? (100000.0 / nBurnFPS) : (1000.0 / 60);

			_sntprintf(s, 32, _T("%2.2lf  %.1f/%.1fms"), fps, avg_ms, max_ms);

			if (!bAppDoFast && max_ms > budget_ms) nColour = 0xFF7F7F;
		} else {
			_sntprintf(s, 32, _T("%2.2lf"), fps);
		}
		s[31] = 0;

		VidSNewShortMsg(s, nColour, 480, 0);

		if (!bAppDoFast) {
			_tcscpy(szFPSLastNormal, s);
			nFPSLastNormalColour = nColour;
		}
	}
}

static void DisplayFPSRestart()
{
	FrameTimeReset();
	nFpsLast = AppTimeNs();
	bFPSWindowStart = true;
}

static void DisplayFPSInit(bool display)
{
	nFPSSettle = 0;
	szFPSLastNormal[0] = 0;
	DisplayFPSRestart();

	if (display) {
		const double fps = nBurnFPS / 100.0;
		PrintFPS(fps);
	}
}

static void DisplayFPSResync()
{
	nFPSSettle = FPS_SETTLE_FRAMES;

	if (!bAppDoFast && bFPSWindowFast && bShowFPS && bDrvOkay && szFPSLastNormal[0]) {
		VidSNewShortMsg(szFPSLastNormal, nFPSLastNormalColour, 480, 0);
	}
}

static inline INT32 FPSHistIndex(INT32 i)
{
	return (nFPSHistHead - nFPSHistSize + i + FPS_HISTORY_SIZE * 2) % FPS_HISTORY_SIZE;
}

static void FPSHistAdd(INT64 nTime, UINT32 nCount)
{
	nFPSHistTime[nFPSHistHead] = nTime;
	nFPSHistCount[nFPSHistHead] = nCount;
	nFPSHistHead = (nFPSHistHead + 1) % FPS_HISTORY_SIZE;
	if (nFPSHistSize < FPS_HISTORY_SIZE) nFPSHistSize++;
}

static void FPSHistDrop(INT32 nDrop)
{
	if (nDrop > nFPSHistSize) nDrop = nFPSHistSize;
	nFPSHistSize -= nDrop;
}

static void FPSHistSeed(INT64 nSpan)
{
	if (nBurnFPS <= 0 || nFPSHistSize == 0 || nSpan <= 0) return;

	const INT32 nOldest = FPSHistIndex(0);
	const INT64 nTime = nFPSHistTime[nOldest];
	const UINT32 nCount = nFPSHistCount[nOldest];

	INT32 nSeed = (INT32)((double)nSpan * nBurnFPS / 100 / FPS_NS);
	if (nSeed > FPS_HISTORY_SIZE - nFPSHistSize) nSeed = FPS_HISTORY_SIZE - nFPSHistSize;

	for (INT32 i = 1; i <= nSeed; i++) {
		nFPSHistSize++;
		const INT32 n = FPSHistIndex(0);
		nFPSHistTime[n] = nTime - (INT64)((double)FPS_NS * i * 100 / nBurnFPS);
		nFPSHistCount[n] = nCount - i;
	}
}

static double FPSHistRate(INT32 i, double* pdt)
{
	const INT32 a = FPSHistIndex(i);
	const INT32 b = FPSHistIndex(nFPSHistSize - 1);
	const double dt = (double)(nFPSHistTime[b] - nFPSHistTime[a]) / FPS_NS;
	if (pdt) *pdt = dt;
	return (dt > 0.0) ? (nFPSHistCount[b] - nFPSHistCount[a]) / dt : 0.0;
}

static void DisplayFPS(UINT32 nCount, bool bFast)
{
	const INT64 now = AppTimeNs();

	if (nFPSSettle > 0) return;

	const bool bNewWindow = bFPSWindowStart || bFast != bFPSWindowFast;
	if (bNewWindow) {
		bFPSWindowStart = false;
		bFPSWindowFast = bFast;
		bFPSFirstUpdate = true;
		nFPSHistHead = 0;
		nFPSHistSize = 0;
		FrameTimeReset();
		nFpsLast = now;
	}

	FPSHistAdd(now, nCount);

	if (bNewWindow && !bFast) {
		FPSHistSeed(FPS_NS * FPS_HISTORY_SECS);
	}

	const INT64 nSpan = FPS_NS * FPS_HISTORY_SECS;
	while (nFPSHistSize > 2 && (now - nFPSHistTime[FPSHistIndex(0)]) > nSpan) {
		FPSHistDrop(1);
	}

	const INT64 nFirst = FPS_NS * FPS_FIRST_UPDATE_MS / 1000;
	const INT64 nUpdate = bFPSFirstUpdate ? nFirst : FPS_NS;
	if ((now - nFpsLast) < nUpdate) return;
	if (nFPSHistSize < 2) return;

	{
		INT32 nRecent = nFPSHistSize - 1;
		while (nRecent > 0 && (now - nFPSHistTime[FPSHistIndex(nRecent - 1)]) <= FPS_NS) {
			nRecent--;
		}

		double dtRecent = 0.0;
		const double fpsRecent = FPSHistRate(nRecent, &dtRecent);

		if (nRecent > 0 && dtRecent >= 0.5) {
			const double fpsAll = FPSHistRate(0, NULL);
			const double fTolerance = FPS_CHANGE_FRAMES / dtRecent;

			if (fabs(fpsRecent - fpsAll) > fTolerance) {
				FPSHistDrop(nRecent);
				if (!bFast && nBurnFPS > 0 && fabs(fpsRecent - nBurnFPS / 100.0) <= fTolerance) {
					FPSHistSeed(nSpan - (INT64)(dtRecent * FPS_NS));
				}
			}
		}
	}

	double fps = FPSHistRate(0, NULL);

	PrintFPS(fps);
	FrameTimeReset();

	bFPSFirstUpdate = false;
	nFpsLast = now;
}

static void DisplayFPSCheckState()
{
	static int bLastFast = -1, bLastPause = -1;

	const INT64 now = AppTimeNs();

	const bool bStalled = nFPSLastCall && (now - nFPSLastCall) > FPS_NS / 10;
	nFPSLastCall = now;

	if (bStalled || bAppDoFast != bLastFast || bRunPause != bLastPause) {
		DisplayFPSResync();
		bLastFast  = bAppDoFast;
		bLastPause = bRunPause;
	}
	if (nFPSSettle > 0) {
		if (--nFPSSettle == 0) {
			DisplayFPSRestart();
		}
	}
}

extern UINT8 macroSystemSlowMo[5];
static INT32 prevPause = 0, prevFFWD = 0, prevFrame = 0, prevSState = 0, prevLState = 0, prevNState = 0, prevPState = 0, prevUState = 0;
static UINT32 prevPause_debounce = 0;

struct lua_hotkey_handler {
	UINT8* macroSystemLuaHotkey_ref;
	UINT8 macroSystemLuaHotkey_val;
	int prev_value;
};

static struct lua_hotkey_handler hotkey_debounces[] = {
	{ &macroSystemLuaHotkey1, 0, 0 },
	{ &macroSystemLuaHotkey2, 0, 0 },
	{ &macroSystemLuaHotkey3, 0, 0 },
	{ &macroSystemLuaHotkey4, 0, 0 },
	{ &macroSystemLuaHotkey5, 0, 0 },
	{ &macroSystemLuaHotkey6, 0, 0 },
	{ &macroSystemLuaHotkey7, 0, 0 },
	{ &macroSystemLuaHotkey8, 0, 0 },
	{ &macroSystemLuaHotkey9, 0, 0 },
	{ NULL, 0, 0 }
};

static void PostMenuCommand(const TCHAR* szName)
{
	QTimer::singleShot(0, [szName] { MenuRunCommand(szName); });
}

static void CheckSystemMacros()
{
	const UINT32 nNowMs = (UINT32)(AppTimeNs() / 1000000);

	if (macroSystemPause && macroSystemPause != prevPause && nNowMs > prevPause_debounce+90) {
		if (ScrnHasFocus()) {
			PostMenuCommand(_T("Pause"));
			prevPause_debounce = nNowMs;
		}
	}
	prevPause = macroSystemPause;

	if (!kNetGame) {
		int bPrevAppDoFast = bAppDoFast;
		if (macroSystemFFWD) {
			bAppDoFast = 1; prevFFWD = 1;
			if (!bPrevAppDoFast) DisplayFPSResync();
		} else if (prevFFWD) {
			bAppDoFast = 0; prevFFWD = 0;
			if (bPrevAppDoFast) DisplayFPSResync();
		}

		if (macroSystemFrame) {
			bRunPause = 1;
			if (!prevFrame) {
				bAppDoStep = 1;
				prevFrame = 1;
			}
		} else {
			prevFrame = 0;
		}

		int slow = macroSystemSlowMo[0] * 1 + macroSystemSlowMo[1] * 2 + macroSystemSlowMo[2] * 3 + macroSystemSlowMo[3] * 4 + macroSystemSlowMo[4] * 5;
		if (slow) {
			slow -= 1;
			if (slow >= 0 && slow <= 4) {
				nSlowMo = slow;
			}
		}

		for (int hotkey_num = 0; hotkey_debounces[hotkey_num].macroSystemLuaHotkey_ref != NULL; hotkey_num++) {
			hotkey_debounces[hotkey_num].macroSystemLuaHotkey_val = *hotkey_debounces[hotkey_num].macroSystemLuaHotkey_ref;
			if (
				hotkey_debounces[hotkey_num].macroSystemLuaHotkey_val &&
				hotkey_debounces[hotkey_num].macroSystemLuaHotkey_val != hotkey_debounces[hotkey_num].prev_value
			) {
				CallRegisteredLuaFunctions((LuaCallID)(LUACALL_HOTKEY_1 + hotkey_num));
			}
			hotkey_debounces[hotkey_num].prev_value = hotkey_debounces[hotkey_num].macroSystemLuaHotkey_val;
		}

	}
	if (macroSystemLoadState && macroSystemLoadState != prevLState) {
		PostMenuCommand(_T("StateLoadSlot"));
	}
	prevLState = macroSystemLoadState;
	if (macroSystemSaveState && macroSystemSaveState != prevSState) {
		PostMenuCommand(_T("StateSaveSlot"));
	}
	prevSState = macroSystemSaveState;
	if (macroSystemNextState && macroSystemNextState != prevNState) {
		PostMenuCommand(_T("StateNextSlot"));
	}
	prevNState = macroSystemNextState;
	if (macroSystemPreviousState && macroSystemPreviousState != prevPState) {
		PostMenuCommand(_T("StatePrevSlot"));
	}
	prevPState = macroSystemPreviousState;
	if (macroSystemUNDOState && macroSystemUNDOState != prevUState) {
		scrnSSUndo();
	}
	prevUState = macroSystemUNDOState;
}

void (*cBurnerKeyCallback)(UINT8 code, UINT8 KeyType, UINT8 down) = NULL;

static INT32 GetInput(bool bCopy)
{
	InputMake(bCopy);

	CheckSystemMacros();

	InpdUpdate();

	InpsUpdate();

	MacroRecDlgUpdate();
	return 0;
}

static INT64 nPaceNext = 0;

static bool RunPaceActive()
{
	if (bVidVSync) return false;
	if (bAppDoFast || kNetGame) return false;

	return true;
}

static void RunPacePresent()
{
	if (!RunPaceActive()) {
		nPaceNext = 0;
		return;
	}

	INT64 nPeriod;
	if (bAudPlaying && nBurnSoundRate > 0 && nBurnSoundLen > 0) {
		nPeriod = 1000000000LL * nBurnSoundLen / nBurnSoundRate;
	} else {
		nPeriod = 1000000000LL * 100 / nAppVirtualFps;
	}

	INT64 now = AppTimeNs();

	INT64 nLead = nPaceNext - now;
	if (nPaceNext == 0 || nLead < 0) {
		nPaceNext = now;
	} else if (nLead > nPeriod) {
		nPaceNext = now + nPeriod;
	}

	const INT64 nSleepMargin = 2000000LL;
	for (;;) {
		INT64 nRemain = nPaceNext - AppTimeNs();
		if (nRemain <= 0) break;
		if (nRemain > nSleepMargin) {
			AppSleepNs(1000000LL);
		} else {
			AppSleepNs(0);
		}
	}

	nPaceNext += nPeriod;
}

INT32 RunFrame(INT32 bDraw, INT32 bPause)
{
	static INT32 bPrevPause = 0;
	static INT32 bPrevDraw = 0;

	if (bShowFPS) DisplayFPSCheckState();

	if (bPrevDraw && !bPause) {
		RunPacePresent();
		VidPaint(0);

		if (bShowFPS && !bAppDoFast) {
			DisplayFPS(++nFramesPresented, false);
		}
	}

	flippy++;
	if (nSlowMo) {
		if (nSlowMo == 1) {	if ((flippy % 4) == 0) return 0; }
		else if ((flippy % ((nSlowMo-1) * 2)) < (((nSlowMo-1) * 2) - 1)) return 0;
	}

	if (!bDrvOkay) {
		return 1;
	}

	if (bPause) {
		GetInput(false);
		if (bPause != bPrevPause) {
			VidPaint(2);
		}
	} else {
		const bool bFrameTiming = bShowFPS && bShowFrameTime;
		const INT64 nFrameStart = bFrameTiming ? AppTimeNs() : 0;

		nFramesEmulated++;
		nCurrentFrame++;

		if (nReplayStatus == 2) {
			GetInput(false);
			if (ReplayInput()) {
				SetPauseMode(1);
				bAppDoFast = 0;
				bAppDoFasttoggled = 0;
				InputSetCooperativeLevel(false, false);
				return 0;
			}
		} else {
			GetInput(true);
			MacroRecFrame();
		}

		CallRegisteredLuaFunctions(LUACALL_BEFOREEMULATION);
		if (FBA_LuaUsingJoypad()) {
			FBA_LuaReadJoypad();
		}

		if (nReplayStatus == 1) {
			RecordInput();
		}

		if (bDraw) {
			if ((bDraw & FFWD_GHOST_FRAME) == 0)
				nFramesRendered++;

			if (!bRunAhead || (BurnDrvGetFlags() & BDF_RUNAHEAD_DISABLED) || bAppDoFast) {
				if (VidFrame()) {

					pBurnDraw = NULL;
					BurnDrvFrame();

					AudBlankSound();
				}
			} else {
				pBurnDraw = (BurnDrvGetFlags() & BDF_RUNAHEAD_DRAWSYNC) ? pVidImage : NULL;
				BurnDrvFrame();
				StateRunAheadSave();
				INT16 *pBurnSoundOut_temp = pBurnSoundOut;
				pBurnSoundOut = NULL;
				nCurrentFrame++;
				bBurnRunAheadFrame = 1;

				if (VidFrame()) {
					pBurnDraw = NULL;
					BurnDrvFrame();
				}

				bBurnRunAheadFrame = 0;
				nCurrentFrame--;
				StateRunAheadLoad();
				pBurnSoundOut = pBurnSoundOut_temp;
			}
		} else {
			pBurnDraw = NULL;
			BurnDrvFrame();
		}

		if (kNetGame == 0) {
			StateRewindDoFrame(macroSystemRewind || bAppDoRewind, macroSystemRewindCancel, bRunPause);
		}

		if (bShowFPS) {
			const INT64 nFrameEnd = AppTimeNs();
			if (bFrameTiming) FrameTimeAdd(nFrameEnd - nFrameStart);
			nFPSLastCall = nFrameEnd;
		}

		if (bShowFPS && bAppDoFast) {
			DisplayFPS(nFramesEmulated, true);
		}

		FBA_LuaFrameBoundary();
		CallRegisteredLuaFunctions(LUACALL_AFTEREMULATION);

		if (nAviStatus) {
			if (AviRecordFrame(bDraw)) {
				AviStop();
			}
		}
	}

	bPrevPause = bPause;
	if (bDraw & FFWD_GHOST_FRAME) bDraw = 0;
	bPrevDraw = bDraw;

	return 0;
}

static INT32 RunGetNextSound(INT32 bDraw)
{
	if (nAudNextSound == NULL) {
		return 1;
	}

	if (bRunPause) {
		if (bAppDoStep) {
			bAppDoStep = 0;
			RunFrame(bDraw, 0);
		} else {
			RunFrame(bDraw, 1);
		}
		memset(nAudNextSound, 0, nAudSegLen << 2);

		return 0;
	}

	INT32 bBrokeOutOfFFWD = 0;
	if (bAppDoFast) {
		for (INT32 i = 0; i < nFastSpeed; i++) {
			if (!bAppDoFast || bRunPause) {
				bBrokeOutOfFFWD = 1;
				break;
			}
			if (nAviStatus) {
				pBurnSoundOut = nAudNextSound;
				RunFrame(bDraw | FFWD_GHOST_FRAME, 0);
			} else {
				RunFrame(0, 0);
			}
		}
	}

	if (!bBrokeOutOfFFWD) {
		pBurnSoundOut = nAudNextSound;
		RunFrame(bDraw, 0);
	}

	if (WaveLog != NULL && pBurnSoundOut != NULL) {
		fwrite(pBurnSoundOut, 1, nBurnSoundLen << 2, WaveLog);
		pBurnSoundOut = NULL;
	}

	if (bAppDoStep || (bBrokeOutOfFFWD && bRunPause)) {
		memset(nAudNextSound, 0, nAudSegLen << 2);
		AudBlankSound();
	}
	bAppDoStep = 0;

	return 0;
}

INT32 RunIdle()
{
	INT32 nTime, nCount;

	if (bAudPlaying) {
		AudSoundCheck();
		return 0;
	}

	nTime = AppTimeMs() - nNormalLast;
	nCount = (nTime * nAppVirtualFps - nNormalFrac) / 100000;
	if (nCount <= 0) {
		AppSleepNs(1000000LL);
		return 0;
	}

	nNormalFrac += nCount * 100000;
	nNormalLast += nNormalFrac / nAppVirtualFps;
	nNormalFrac %= nAppVirtualFps;

	if (nCount > 100) {
		nCount = 100;
	}
	if (bRunPause) {
		if (bAppDoStep) {
			nCount = 10;
		} else {
			RunFrame(1, 1);
			return 0;
		}
	}
	bAppDoStep = 0;

	if (bAppDoFast) {
		for (INT32 i = 0; i < nFastSpeed; i++) {
			if (nAviStatus) {
				RunFrame(1, 0);
			} else {
				RunFrame(0, 0);
			}
		}
	}

	if(!bAlwaysDrawFrames) {
		for (INT32 i = nCount / 10; i > 0; i--) {
			RunFrame(0, 0);
		}
	}
	RunFrame(1, 0);

	return 0;
}

INT32 RunReset()
{
	nNormalLast = 0; nNormalFrac = 0;
	nPaceNext = 0;

	DisplayFPSInit(false);

	if (!bAudPlaying) {
		nNormalLast = AppTimeMs();
	}
	return 0;
}

static INT32 RunInit()
{
	AudSetCallback(RunGetNextSound);
	AudSoundPlay();

	RunReset();

	return 0;
}

static INT32 RunExit()
{
	nNormalLast = 0;
	AudSoundStop();

	bAppDoFast = 0;
	bAppDoFasttoggled = 0;
	bAppDoRewind = 0;

	return 0;
}


static void RunToggleMute()
{
	TCHAR buffer[60];
	bMute = !bMute;

	if (bMute) {
		nOldAudVolume = nAudVolume;
		nAudVolume = 0;
		_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_MUTE, true), nAudVolume / 100);
	} else {
		nAudVolume = nOldAudVolume;
		_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_MUTE_OFF, true), nAudVolume / 100);
	}
	if (AudSoundSetVolume() == 0) {
		VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
	} else {
		VidSNewShortMsg(buffer);
	}
}

static void RunChangeVolume(int nDelta)
{
	if (bMute) return;

	TCHAR buffer[60];
	nOldAudVolume = nAudVolume;

	nAudVolume += nDelta;
	if (nAudVolume > 10000) nAudVolume = 10000;
	if (nAudVolume < 0)     nAudVolume = 0;

	if (AudSoundSetVolume() == 0) {
		VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
	} else {
		_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_VOLUMESET, true), nAudVolume / 100);
		VidSNewShortMsg(buffer);
	}
}

bool RunHotkeyActionAvailable(INT32 nAction)
{
	switch (nAction) {
		case HOTKEY_ACT_FFWD:
		case HOTKEY_ACT_FFWD_TOGGLE:
		case HOTKEY_ACT_REWIND:
		case HOTKEY_ACT_EXIT_FULLSCREEN:
		case HOTKEY_ACT_TOGGLE_MENU:
		case HOTKEY_ACT_TOGGLE_FPS:
		case HOTKEY_ACT_TOGGLE_FRAMECOUNTER:
		case HOTKEY_ACT_MUTE:
		case HOTKEY_ACT_VOLUME_UP:
		case HOTKEY_ACT_VOLUME_DOWN:
		case HOTKEY_ACT_VOLUME_UP_FINE:
		case HOTKEY_ACT_VOLUME_DOWN_FINE:
		case HOTKEY_ACT_KEYBOARD_GRAB:
		case HOTKEY_ACT_LUA_OPEN:
		case HOTKEY_ACT_LUA_CLOSE:
		case HOTKEY_ACT_LUA_RUN:
		case HOTKEY_ACT_LUA_STOP:
		case HOTKEY_ACT_LUA_BROWSE:
			return true;
	}
	return false;
}

bool bKeyboardGrab = false;

#ifdef FBNEO_DEBUG
int counter;
#endif

void RunSetKeyboardGrab(bool bGrab)
{
	if (!bDrvOkay) bGrab = false;

	if (bGrab != bKeyboardGrab) {
		bKeyboardGrab = bGrab;

		if (bKeyboardGrab) {
			bAppDoRewind = 0;
			if (bAppDoFast && !bAppDoFasttoggled) {
				bAppDoFast = 0;
				DisplayFPSResync();
			}

			VidSNewShortMsg(_T("Keyboard grabbed"), 0xFFBF7F, 480);
		} else {
			if (bDrvOkay) VidSNewShortMsg(_T("Keyboard released"), 0x7FFF7F);
		}
	}
}

static void RunHandleHotkey(INT32 nAction)
{
	switch (nAction) {
		case HOTKEY_ACT_EXIT_FULLSCREEN: {
			if (nCmdOptUsed & 1) {
				ScrnRequestQuit();
			} else {
				if (nVidFullscreen) {
					nVidFullscreen = 0;
					POST_INITIALISE_MESSAGE;
				}
			}
			break;
		}
		case HOTKEY_ACT_TOGGLE_MENU: {
			ScrnShowMenu();
			break;
		}
		case HOTKEY_ACT_REWIND: {
			bAppDoRewind = 1;
			break;
		}
		case HOTKEY_ACT_FFWD:
		case HOTKEY_ACT_FFWD_TOGGLE: {
			bool bOldAppDoFast = bAppDoFast;

			if (kNetGame) {
				break;
			}

			if (nAction == HOTKEY_ACT_FFWD) {
				if (bRunPause) {
					bAppDoStep = 1;
				} else {
					bAppDoFast = 1;
				}
			} else {
				bAppDoFast = !bAppDoFast;
				bAppDoFasttoggled = bAppDoFast;
			}

			if (bOldAppDoFast != bAppDoFast) {
				DisplayFPSResync();
			}
			break;
		}
		case HOTKEY_ACT_TOGGLE_FRAMECOUNTER: {
			bReplayFrameCounterDisplay = !bReplayFrameCounterDisplay;
			if (!bReplayFrameCounterDisplay) {
				VidSKillTinyMsg();
			}
			break;
		}
		case HOTKEY_ACT_TOGGLE_FPS: {
			bShowFPS = !bShowFPS;
			if (bShowFPS) {
				DisplayFPSInit(true);
			} else {
				VidSKillShortMsg();
			}
			break;
		}
		case HOTKEY_ACT_MUTE:				RunToggleMute();			break;
		case HOTKEY_ACT_VOLUME_UP:			RunChangeVolume(+1000);		break;
		case HOTKEY_ACT_VOLUME_DOWN:		RunChangeVolume(-1000);		break;
		case HOTKEY_ACT_VOLUME_UP_FINE:		RunChangeVolume(+100);		break;
		case HOTKEY_ACT_VOLUME_DOWN_FINE:	RunChangeVolume(-100);		break;

		case HOTKEY_ACT_LUA_OPEN:			ScrnInitLua();							break;
		case HOTKEY_ACT_LUA_CLOSE:
		case HOTKEY_ACT_LUA_RUN:
		case HOTKEY_ACT_LUA_STOP:
		case HOTKEY_ACT_LUA_BROWSE:			LuaConsoleCommand(nAction);				break;
	}
}

static bool RunHotkeyRepeats(INT32 nAction, const TCHAR* szCommand)
{
	if (nAction == HOTKEY_ACT_VOLUME_UP || nAction == HOTKEY_ACT_VOLUME_DOWN || nAction == HOTKEY_ACT_VOLUME_UP_FINE || nAction == HOTKEY_ACT_VOLUME_DOWN_FINE) {
		return true;
	}
	if (szCommand && (_tcscmp(szCommand, _T("StatePrevSlot")) == 0 || _tcscmp(szCommand, _T("StateNextSlot")) == 0)) {
		return true;
	}
	return false;
}

void RunHotkeyKeyDown(UINT32 nVK, UINT32 nMods, bool bRepeat)
{
	if (nVK == 0) {
		return;
	}

	const INT32 nAction = HotkeyFindAction(nVK, nMods);

	if (nAction == HOTKEY_ACT_KEYBOARD_GRAB) {
		if (!bRepeat) {
			RunSetKeyboardGrab(!bKeyboardGrab);
		}
		return;
	}
	if (bKeyboardGrab) {
		return;
	}

#if defined (FBNEO_DEBUG)
	if (!(nMods & HOTKEY_MOD_ALT) && (nVK == 'N' || nVK == 'M')) {
		counter += (nVK == 'M') ? 1 : -1;
		if (counter < 0) {
			bprintf(PRINT_IMPORTANT, _T("*** New counter value: %04X (%d).\n"), counter, counter);
		} else {
			bprintf(PRINT_IMPORTANT, _T("*** New counter value: %04X.\n"), counter);
		}
	}
#endif

	if (nAction != HOTKEY_ACT_NONE && (!bRepeat || RunHotkeyRepeats(nAction, NULL))) {
		RunHandleHotkey(nAction);
	}

	const TCHAR* szCommand = HotkeyFindCommand(nVK, nMods);
	if (szCommand && (!bRepeat || RunHotkeyRepeats(HOTKEY_ACT_NONE, szCommand))) {
		MenuRunCommand(szCommand);
	}
}

void RunHotkeyKeyUp(UINT32 nVK)
{
	if (nVK == 0 || bKeyboardGrab) {
		return;
	}

	if (HotkeyActionUsesKey(HOTKEY_ACT_REWIND, nVK)) {
		bAppDoRewind = 0;
	}

	if (HotkeyActionUsesKey(HOTKEY_ACT_FFWD, nVK) || HotkeyActionUsesKey(HOTKEY_ACT_FFWD_TOGGLE, nVK)) {
		bool bOldAppDoFast = bAppDoFast;

		if (!bAppDoFasttoggled)
			bAppDoFast = 0;
		bAppDoFasttoggled = 0;
		if (bOldAppDoFast != bAppDoFast) {
			DisplayFPSResync();
		}
	}
}

INT32 RunMessageLoop()
{
	bool bRestartVideo;
	bool bQuit = false;

	do {
		bRestartVideo = false;

		bInitialiseMessage = false;

		RunInit();

		ScrnShow();

		GameInpCheckLeftAlt();
		GameInpCheckMouse();

		if (bAutoLoadGameList && !nCmdOptUsed) {
			static INT32 bLoaded = 0;

			if (bLoaded == 0)
				QTimer::singleShot(0, [] { MenuRunCommand(_T("LoadGame")); });
			bLoaded = 1;
		}

		while (1) {
			QCoreApplication::processEvents(QEventLoop::AllEvents);

			if (!bDrvOkay) {
				QtInputPollEvents();
			}

			if (bKeyboardGrab && !bDrvOkay) {
				RunSetKeyboardGrab(false);
			}

			if (ScrnQuitRequested()) {
				bQuit = true;
				break;
			}
			if (bInitialiseMessage) {
				bRestartVideo = true;
				break;
			}

			if (MenuLoopActive()) {
				if (ScrnTakeRepaintRequest() && bVidOkay) {
					VidPaint(1);
				}
				QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
				continue;
			}

			if (ScrnTakeRepaintRequest() && (bRunPause || !bDrvOkay)) {
				if (bVidOkay) {
					VidPaint(1);
				} else {
					ScrnPaintBlank();
				}
			}

			RunIdle();
		}

		RunExit();
		MediaExit();
		if (bRestartVideo) {
			MediaInit();
		}
	} while (bRestartVideo && !bQuit);

	return 0;
}
