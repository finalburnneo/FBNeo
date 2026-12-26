#include <QApplication>
#include <QWidget>
#include <SDL3/SDL.h>

#include "burner.h"
#include "inp_qt.h"
#include "scrn_qt.h"


static UINT8 nKeyDown[256];
static UINT8 nKeyLatch[256];
static UINT8 nKeyFrame[256];

#define MOUSE_BUTTONS	5
extern INT32 nBurnGunNumPlayers;
extern INT32 nInputIntfMouseDivider;
static float fMousePendX = 0.0f, fMousePendY = 0.0f;
static INT32 nMousePendWheel = 0;
static float fMousePosX = 0.0f, fMousePosY = 0.0f;
static bool bMousePos = false;
static float fGunLastX = 0.0f, fGunLastY = 0.0f;
static bool bGunLast = false;
static float fMouseRemX = 0.0f, fMouseRemY = 0.0f;
static INT32 nMouseFrameX = 0, nMouseFrameY = 0, nMouseFrameWheel = 0;
static INT32 nMouseFrameRawX = 0, nMouseFrameRawY = 0;
static UINT8 nMouseDown[MOUSE_BUTTONS];
static UINT8 nMouseLatch[MOUSE_BUTTONS];
static UINT8 nMouseFrame[MOUSE_BUTTONS];

static UINT8 EvdevToFBK(UINT32 nEvdev)
{
	if (nEvdev >= 1 && nEvdev <= 83) {
		return (UINT8)nEvdev;
	}

	switch (nEvdev) {
		case 86:  return FBK_OEM_102;
		case 87:  return FBK_F11;
		case 88:  return FBK_F12;
		case 89:  return FBK_ABNT_C1;
		case 92:  return FBK_CONVERT;
		case 93:  return FBK_KANA;
		case 94:  return FBK_NOCONVERT;
		case 96:  return FBK_NUMPADENTER;
		case 97:  return FBK_RCONTROL;
		case 98:  return FBK_DIVIDE;
		case 99:  return FBK_SYSRQ;
		case 100: return FBK_RALT;
		case 102: return FBK_HOME;
		case 103: return FBK_UPARROW;
		case 104: return FBK_PRIOR;
		case 105: return FBK_LEFTARROW;
		case 106: return FBK_RIGHTARROW;
		case 107: return FBK_END;
		case 108: return FBK_DOWNARROW;
		case 109: return FBK_NEXT;
		case 110: return FBK_INSERT;
		case 111: return FBK_DELETE;
		case 113: return FBK_MUTE;
		case 114: return FBK_VOLUMEDOWN;
		case 115: return FBK_VOLUMEUP;
		case 116: return FBK_POWER;
		case 117: return FBK_NUMPADEQUALS;
		case 119: return FBK_PAUSE;
		case 121: return FBK_NUMPADCOMMA;
		case 124: return FBK_YEN;
		case 125: return FBK_LWIN;
		case 126: return FBK_RWIN;
		case 127: return FBK_APPS;
		case 140: return FBK_CALCULATOR;
		case 142: return FBK_SLEEP;
		case 143: return FBK_WAKE;
		case 163: return FBK_NEXTTRACK;
		case 164: return FBK_PLAYPAUSE;
		case 165: return FBK_PREVTRACK;
		case 166: return FBK_MEDIASTOP;
		case 172: return FBK_WEBHOME;
		case 183: return FBK_F13;
		case 184: return FBK_F14;
		case 185: return FBK_F15;
	}

	return 0;
}

void QtInputKeyEvent(uint32_t nNativeScanCode, bool bDown)
{
	if (nNativeScanCode < 8) {
		return;
	}

	UINT8 nCode = EvdevToFBK(nNativeScanCode - 8);
	if (nCode == 0) {
		return;
	}

	nKeyDown[nCode] = bDown ? 1 : 0;
	if (bDown) {
		nKeyLatch[nCode] = 1;
	}
}

void QtInputReleaseAll()
{
	memset(nKeyDown, 0, sizeof(nKeyDown));
	memset(nKeyLatch, 0, sizeof(nKeyLatch));
	memset(nKeyFrame, 0, sizeof(nKeyFrame));
	memset(nMouseDown, 0, sizeof(nMouseDown));
	memset(nMouseLatch, 0, sizeof(nMouseLatch));
	memset(nMouseFrame, 0, sizeof(nMouseFrame));
	fMousePendX = fMousePendY = 0.0f;
	nMousePendWheel = 0;
}

void QtInputMouseMove(float fDeviceDX, float fDeviceDY)
{
	fMousePendX += fDeviceDX;
	fMousePendY += fDeviceDY;
}

void QtInputMouseButton(INT32 nButton, bool bDown)
{
	if (nButton < 0 || nButton >= MOUSE_BUTTONS) {
		return;
	}
	nMouseDown[nButton] = bDown ? 1 : 0;
	if (bDown) {
		nMouseLatch[nButton] = 1;
	}
}

void QtInputMouseWheel(INT32 nSteps)
{
	nMousePendWheel += nSteps;
}

void QtInputMousePos(float fDeviceX, float fDeviceY)
{
	fMousePosX = fDeviceX;
	fMousePosY = fDeviceY;
	bMousePos = true;
}

static void QtInputMouseNewFrame()
{
	nMouseFrameRawX = (INT32)fMousePendX;
	nMouseFrameRawY = (INT32)fMousePendY;
	nMouseFrameWheel = nMousePendWheel;

	RECT Pic = { 0, 0, 0, 0 };
	INT32 nPicW = 0, nPicH = 0;
	const bool bGun = (nBurnGunNumPlayers > 0 && nInputIntfMouseDivider <= 1 && bMousePos && VidQtPicture(&Pic, &nPicW, &nPicH));

	if (bGun) {
		const float fW = (float)(Pic.right - Pic.left), fH = (float)(Pic.bottom - Pic.top);
		float fX = (fMousePosX - Pic.left) * nPicW / fW;
		float fY = (fMousePosY - Pic.top) * nPicH / fH;
		fX = (fX < 0.0f) ? 0.0f : (fX > nPicW) ? (float)nPicW : fX;
		fY = (fY < 0.0f) ? 0.0f : (fY > nPicH) ? (float)nPicH : fY;
		if (!bGunLast) {
			fGunLastX = fX;
			fGunLastY = fY;
			bGunLast = true;
		}
		const float fDX = fX - fGunLastX + fMouseRemX;
		const float fDY = fY - fGunLastY + fMouseRemY;
		fGunLastX = fX;
		fGunLastY = fY;
		nMouseFrameX = (INT32)fDX;
		nMouseFrameY = (INT32)fDY;
		fMouseRemX = fDX - nMouseFrameX;
		fMouseRemY = fDY - nMouseFrameY;

		if (fMousePosX <= Pic.left + 1.0f)		{ nMouseFrameX = -nPicW; fMouseRemX = 0.0f; }
		if (fMousePosX >= Pic.right - 1.5f)		{ nMouseFrameX = nPicW;  fMouseRemX = 0.0f; }
		if (fMousePosY <= Pic.top + 1.0f)		{ nMouseFrameY = -nPicH; fMouseRemY = 0.0f; }
		if (fMousePosY >= Pic.bottom - 1.5f)	{ nMouseFrameY = nPicH;  fMouseRemY = 0.0f; }
	} else {
		bGunLast = false;
		nMouseFrameX = nMouseFrameRawX;
		nMouseFrameY = nMouseFrameRawY;
		fMouseRemX = fMouseRemY = 0.0f;
	}

	fMousePendX -= nMouseFrameRawX;
	fMousePendY -= nMouseFrameRawY;
	nMousePendWheel = 0;

	for (INT32 i = 0; i < MOUSE_BUTTONS; i++) {
		nMouseFrame[i] = nMouseDown[i] | nMouseLatch[i];
		nMouseLatch[i] = 0;
	}
}

static INT32 QtInputMouseState(UINT32 subCode)
{
	if (subCode < 0x80) {
		switch (subCode) {
			case 0x00: return nMouseFrameRawX < -1;
			case 0x01: return nMouseFrameRawX > 1;
			case 0x02: return nMouseFrameRawY < -1;
			case 0x03: return nMouseFrameRawY > 1;
			case 0x04: return nMouseFrameWheel < 0;
			case 0x05: return nMouseFrameWheel > 0;
		}
		return 0;
	}
	if (subCode < 0x80 + MOUSE_BUTTONS) {
		return nMouseFrame[subCode & 0x7F];
	}
	return 0;
}


#define SG_MAX_PADS			8
#define SG_NUM_BUTTONS		11
#define SG_DEADZONE			0x4000
#define SG_TRIGGER_THRESHOLD (30 * 32767 / 255)
#define SG_RUMBLE_MS		250

#define SG_MAX_JOYAXIS		8
#define SG_MAX_JOYBUTTONS	(0x80)

struct sgPadData {
	SDL_Gamepad* pGamepad;
	SDL_Joystick* pJoystick;
	SDL_JoystickID nInstance;
	INT32 axisBaseline[SG_MAX_JOYAXIS];
};

static sgPadData sgPads[SG_MAX_PADS];

static inline bool sgConnected(INT32 i)
{
	return i >= 0 && i < SG_MAX_PADS && (sgPads[i].pGamepad || sgPads[i].pJoystick);
}

static bool bSDLGamepadInit = false;

static const SDL_GamepadButton sgButton[SG_NUM_BUTTONS] = {
	SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
	SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
	SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START,
	SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
	SDL_GAMEPAD_BUTTON_GUIDE
};

static const TCHAR* sgButtonName[SG_NUM_BUTTONS] = {
	_T("A"), _T("B"), _T("X"), _T("Y"), _T("LB"), _T("RB"), _T("Back"), _T("Start"), _T("Left stick click"), _T("Right stick click"), _T("Guide")
};

static const TCHAR* sgAxisName[0x0C] = {
	_T("Left stick left"),  _T("Left stick right"),  _T("Left stick up"),  _T("Left stick down"),
	_T("Right stick left"), _T("Right stick right"), _T("Right stick up"), _T("Right stick down"),
	_T("Left trigger"),     _T("Left trigger"),      _T("Right trigger"),  _T("Right trigger")
};

static const TCHAR* sgDpadName[4] = { _T("D-pad left"), _T("D-pad right"), _T("D-pad up"), _T("D-pad down") };

static const char* sgName(INT32 i)
{
	if (sgPads[i].pGamepad) return SDL_GetGamepadName(sgPads[i].pGamepad);
	if (sgPads[i].pJoystick) return SDL_GetJoystickName(sgPads[i].pJoystick);
	return NULL;
}

static void sgOpenPad(SDL_JoystickID nInstance)
{
	for (INT32 i = 0; i < SG_MAX_PADS; i++) {
		if (sgConnected(i) && sgPads[i].nInstance == nInstance) {
			return;
		}
	}
	for (INT32 i = 0; i < SG_MAX_PADS; i++) {
		if (!sgConnected(i)) {
			memset(&sgPads[i], 0, sizeof(sgPads[i]));
			if (SDL_IsGamepad(nInstance)) {
				sgPads[i].pGamepad = SDL_OpenGamepad(nInstance);
			} else {
				sgPads[i].pJoystick = SDL_OpenJoystick(nInstance);
			}
			if (!sgConnected(i)) {
				bprintf(PRINT_ERROR, _T("*** Couldn't open controller: %s\n"), SDL_GetError());
				return;
			}
			sgPads[i].nInstance = nInstance;
			bprintf(PRINT_NORMAL, _T("  * Joy %i: %s (%s, plugged in)\n"), i, sgName(i), sgPads[i].pGamepad ? _T("gamepad") : _T("joystick"));
			return;
		}
	}
}

static void sgClosePad(SDL_JoystickID nInstance)
{
	for (INT32 i = 0; i < SG_MAX_PADS; i++) {
		if (sgConnected(i) && sgPads[i].nInstance == nInstance) {
			bprintf(PRINT_NORMAL, _T("  * Joy %i: unplugged\n"), i);
			if (sgPads[i].pGamepad) SDL_CloseGamepad(sgPads[i].pGamepad);
			if (sgPads[i].pJoystick) SDL_CloseJoystick(sgPads[i].pJoystick);
			memset(&sgPads[i], 0, sizeof(sgPads[i]));
			return;
		}
	}
}


static INT32 sgJoyAxisValue(sgPadData* pad, INT32 axis)
{
	if (axis < 0 || axis >= SDL_GetNumJoystickAxes(pad->pJoystick)) {
		return 0;
	}
	return SDL_GetJoystickAxis(pad->pJoystick, axis);
}

static INT32 sgJoyState(sgPadData* pad, UINT32 subCode)
{
	if (subCode < 0x10) {
		const INT32 DEADZONE = 0x4000;
		INT32 nValue = sgJoyAxisValue(pad, subCode >> 1);
		return (subCode & 1) ? (nValue > DEADZONE) : (nValue < -DEADZONE);
	}

	if (subCode < 0x10 + ((UINT32)SDL_GetNumJoystickHats(pad->pJoystick) << 2)) {
		Uint8 nHat = SDL_GetJoystickHat(pad->pJoystick, (subCode & 0x0F) >> 2);
		switch (subCode & 3) {
			case 0: return (nHat & SDL_HAT_LEFT)  ? 1 : 0;
			case 1: return (nHat & SDL_HAT_RIGHT) ? 1 : 0;
			case 2: return (nHat & SDL_HAT_UP)    ? 1 : 0;
			case 3: return (nHat & SDL_HAT_DOWN)  ? 1 : 0;
		}
		return 0;
	}
	if (subCode < 0x80) {
		return 0;
	}
	if (subCode < 0x80 + (UINT32)SDL_GetNumJoystickButtons(pad->pJoystick)) {
		return SDL_GetJoystickButton(pad->pJoystick, subCode & 0x7F) ? 1 : 0;
	}

	return 0;
}

static INT32 sgAxisValue(sgPadData* pad, INT32 axis)
{
	if (pad->pGamepad == NULL) {
		return pad->pJoystick ? sgJoyAxisValue(pad, axis) : 0;
	}

	SDL_Gamepad* g = pad->pGamepad;

	switch (axis) {
		case 0: return SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
		case 1: return SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
		case 2: return SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX);
		case 3: return SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY);
		case 4: return SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
		case 5: return SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
	}

	return 0;
}

static INT32 sgPadState(sgPadData* pad, UINT32 subCode)
{
	if (pad->pGamepad == NULL) {
		return pad->pJoystick ? sgJoyState(pad, subCode) : 0;
	}

	SDL_Gamepad* g = pad->pGamepad;

	if (subCode < 0x10) {
		switch (subCode) {
			case 0x00: return sgAxisValue(pad, 0) < -SG_DEADZONE;
			case 0x01: return sgAxisValue(pad, 0) >  SG_DEADZONE;
			case 0x02: return sgAxisValue(pad, 1) < -SG_DEADZONE;
			case 0x03: return sgAxisValue(pad, 1) >  SG_DEADZONE;
			case 0x04: return sgAxisValue(pad, 2) < -SG_DEADZONE;
			case 0x05: return sgAxisValue(pad, 2) >  SG_DEADZONE;
			case 0x06: return sgAxisValue(pad, 3) < -SG_DEADZONE;
			case 0x07: return sgAxisValue(pad, 3) >  SG_DEADZONE;
			case 0x09: return sgAxisValue(pad, 4) > SG_TRIGGER_THRESHOLD;
			case 0x0B: return sgAxisValue(pad, 5) > SG_TRIGGER_THRESHOLD;
		}
		return 0;
	}

	if (subCode < 0x14) {
		switch (subCode & 3) {
			case 0: return SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT)  ? 1 : 0;
			case 1: return SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) ? 1 : 0;
			case 2: return SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP)    ? 1 : 0;
			case 3: return SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN)  ? 1 : 0;
		}
	}

	if (subCode >= 0x80 && subCode < 0x80 + SG_NUM_BUTTONS) {
		return SDL_GetGamepadButton(g, sgButton[subCode & 0x7F]) ? 1 : 0;
	}

	return 0;
}

static INT32 sgReadAxis(INT32 i, INT32 axis)
{
	if (!sgConnected(i)) {
		return 0;
	}

	return sgAxisValue(&sgPads[i], axis);
}


static INT32 Qt6InpExit()
{
	for (INT32 i = 0; i < SG_MAX_PADS; i++) {
		if (sgPads[i].pGamepad) SDL_CloseGamepad(sgPads[i].pGamepad);
		if (sgPads[i].pJoystick) SDL_CloseJoystick(sgPads[i].pJoystick);
	}
	memset(sgPads, 0, sizeof(sgPads));

	if (bSDLGamepadInit) {
		SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
		bSDLGamepadInit = false;
	}

	QtInputReleaseAll();

	return 0;
}

static INT32 Qt6InpInit()
{
	QtInputReleaseAll();
	memset(sgPads, 0, sizeof(sgPads));

	if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
		bprintf(PRINT_ERROR, _T("*** SDL3 gamepads: %s\n"), SDL_GetError());
		return 0;
	}
	bSDLGamepadInit = true;

	INT32 nCount = 0;
	SDL_JoystickID* pIds = SDL_GetJoysticks(&nCount);
	if (pIds) {
		for (INT32 i = 0; i < nCount; i++) {
			sgOpenPad(pIds[i]);
		}
		SDL_free(pIds);
	}

	return 0;
}

static INT32 Qt6InpSetCooperativeLevel(bool bExclusive, bool )
{
	ScrnSetMouseExclusive(bExclusive);
	return 0;
}

void QtInputPollEvents()
{
	if (bSDLGamepadInit) {
		SDL_Event Event;
		while (SDL_PollEvent(&Event)) {
			switch (Event.type) {
				case SDL_EVENT_JOYSTICK_ADDED:
					sgOpenPad(Event.jdevice.which);
					break;
				case SDL_EVENT_JOYSTICK_REMOVED:
					sgClosePad(Event.jdevice.which);
					break;
				case SDL_EVENT_QUIT:
					ScrnRequestQuit();
					break;
				default:
					break;
			}
		}
	}
}

static INT32 Qt6InpNewFrame()
{
	for (INT32 i = 0; i < 256; i++) {
		nKeyFrame[i] = nKeyDown[i] | nKeyLatch[i];
		nKeyLatch[i] = 0;
	}
	QtInputMouseNewFrame();

	QtInputPollEvents();

	return 0;
}

static INT32 Qt6InpReadSwitch(INT32 nCode)
{
	if (nCode < 0) {
		return 0;
	}

	if (nCode > 1 && nCode < 256) {
		return nKeyFrame[nCode];
	}

	if (nCode < 0x4000) {
		return 0;
	}

	if (nCode < 0x8000) {
		INT32 i = (nCode - 0x4000) >> 8;
		if (!sgConnected(i)) {
			return 0;
		}

		return sgPadState(&sgPads[i], nCode & 0xFF);
	}

	if (nCode < 0xC000) {
		if (((nCode - 0x8000) >> 8) != 0) {
			return 0;
		}
		return QtInputMouseState(nCode & 0xFF);
	}
	return 0;
}

static INT32 Qt6InpReadJoyAxis(INT32 i, INT32 nAxis)
{
	return sgReadAxis(i, nAxis);
}

static INT32 Qt6InpReadMouseAxis(INT32 i, INT32 nAxis)
{
	if (i != 0) {
		return 0;
	}
	switch (nAxis) {
		case 0: return nMouseFrameX;
		case 1: return nMouseFrameY;
		case 2: return nMouseFrameWheel;
	}
	return 0;
}

static INT32 Qt6InpFind(bool CreateBaseline)
{
	INT32 nRetVal = -1;

	QtInputPollEvents();

	for (INT32 i = 2; i < 256 && nRetVal < 0; i++) {
		if (nKeyDown[i] | nKeyLatch[i] | nKeyFrame[i]) {
			nRetVal = i;
		}
	}

	for (INT32 i = 0; i < SG_MAX_PADS && nRetVal < 0; i++) {
		sgPadData* pad = &sgPads[i];
		if (!sgConnected(i)) {
			continue;
		}

		const UINT32 nAxisCodes = pad->pGamepad ? 0x0C : 0x10;
		for (UINT32 j = 0; j < nAxisCodes && nRetVal < 0; j++) {
			INT32 nAxis = (pad->pGamepad && j >= 0x08) ? (4 + ((j - 0x08) >> 1)) : (INT32)(j >> 1);
			INT32 delta = pad->axisBaseline[nAxis] - sgAxisValue(pad, nAxis);
			if (delta < -SG_DEADZONE || delta > SG_DEADZONE) {
				if (sgPadState(pad, j)) {
					nRetVal = 0x4000 | (i << 8) | j;
				}
			}
		}

		const UINT32 nHatEnd = pad->pGamepad ? 0x14 : 0x10 + ((UINT32)SDL_GetNumJoystickHats(pad->pJoystick) << 2);
		for (UINT32 j = 0x10; j < nHatEnd && j < 0x80 && nRetVal < 0; j++) {
			if (sgPadState(pad, j)) {
				nRetVal = 0x4000 | (i << 8) | j;
			}
		}

		const UINT32 nButtonEnd = 0x80 + (pad->pGamepad ? SG_NUM_BUTTONS : (UINT32)SDL_GetNumJoystickButtons(pad->pJoystick));
		for (UINT32 j = 0x80; j < nButtonEnd && j < 0x100 && nRetVal < 0; j++) {
			if (sgPadState(pad, j)) {
				nRetVal = 0x4000 | (i << 8) | j;
			}
		}
	}

	if (nRetVal < 0) {
		for (UINT32 j = 0; j < MOUSE_BUTTONS && nRetVal < 0; j++) {
			if (nMouseDown[j] | nMouseLatch[j] | nMouseFrame[j]) {
				nRetVal = 0x8080 | j;
			}
		}
	}
	if (nRetVal < 0) {
		const INT32 nDelta[3] = { nMouseFrameRawX, nMouseFrameRawY, nMouseFrameWheel };
		INT32 nMaxDelta = 0, nMaxAxis = 0;
		for (INT32 j = 0; j < 3; j++) {
			if (abs(nMaxDelta) < abs(nDelta[j])) {
				nMaxDelta = nDelta[j];
				nMaxAxis = j;
			}
		}
		if (nMaxDelta < 0) nRetVal = 0x8000 | (nMaxAxis << 1) | 0;
		if (nMaxDelta > 0) nRetVal = 0x8000 | (nMaxAxis << 1) | 1;
	}

	if (CreateBaseline) {
		for (INT32 i = 0; i < SG_MAX_PADS; i++) {
			for (INT32 j = 0; j < SG_MAX_JOYAXIS; j++) {
				sgPads[i].axisBaseline[j] = sgReadAxis(i, j);
			}
		}
	}

	return nRetVal;
}

static INT32 Qt6InpGetControlName(INT32 nCode, TCHAR* pszDeviceName, TCHAR* pszControlName)
{
	if (pszDeviceName) pszDeviceName[0] = 0;
	if (pszControlName) pszControlName[0] = 0;

	if (nCode < 0x100) {
		if (pszDeviceName) _tcscpy(pszDeviceName, _T("Keyboard"));
		if (pszControlName) _stprintf(pszControlName, _T("Key 0x%02X"), nCode);
		return 0;
	}

	if (nCode >= 0x8000 && nCode < 0xC000) {
		if (pszDeviceName) _tcscpy(pszDeviceName, _T("System mouse"));
		if (pszControlName) {
			static const TCHAR* szAxis[6] = { _T("X axis (left)"), _T("X axis (right)"), _T("Y axis (up)"), _T("Y axis (down)"), _T("Wheel (down)"), _T("Wheel (up)") };
			static const TCHAR* szButton[MOUSE_BUTTONS] = { _T("Left button"), _T("Right button"), _T("Middle button"), _T("Back button"), _T("Forward button") };
			const UINT32 subCode = nCode & 0xFF;
			if (subCode < 6) {
				_tcscpy(pszControlName, szAxis[subCode]);
			} else if (subCode >= 0x80 && subCode < 0x80 + MOUSE_BUTTONS) {
				_tcscpy(pszControlName, szButton[subCode & 0x7F]);
			}
		}
		return 0;
	}

	if (nCode >= 0x4000 && nCode < 0x8000) {
		INT32 i = (nCode - 0x4000) >> 8;
		UINT32 subCode = nCode & 0xFF;
		const TCHAR* szName = NULL;

		if (pszDeviceName) {
			const char* szPad = sgConnected(i) ? sgName(i) : NULL;
			_sntprintf(pszDeviceName, MAX_PATH, _T("Gamepad %i%s%s"), i + 1, szPad ? _T(": ") : _T(""), szPad ? szPad : _T(""));
		}

		if (sgConnected(i) && sgPads[i].pJoystick) {
			if (pszControlName) {
				static const TCHAR* szDir[4] = { _T("left"), _T("right"), _T("up"), _T("down") };
				if (subCode < 0x10) {
					_stprintf(pszControlName, _T("Axis %i %s"), subCode >> 1, (subCode & 1) ? _T("+") : _T("-"));
				} else if (subCode < 0x80) {
					_stprintf(pszControlName, _T("POV hat %i %s"), (subCode & 0x0F) >> 2, szDir[subCode & 3]);
				} else {
					_stprintf(pszControlName, _T("Button %i"), (subCode & 0x7F) + 1);
				}
			}
			return 0;
		}

		if (subCode < 0x0C) {
			szName = sgAxisName[subCode];
		} else if (subCode >= 0x10 && subCode < 0x14) {
			szName = sgDpadName[subCode & 3];
		} else if (subCode >= 0x80 && subCode < 0x80 + SG_NUM_BUTTONS) {
			szName = sgButtonName[subCode & 0x7F];
		}
		if (pszControlName && szName) {
			_tcscpy(pszControlName, szName);
		}
		return 0;
	}

	return 0;
}

static INT32 Qt6InpGetSettings(InterfaceInfo* pInfo)
{
	for (INT32 i = 0; i < SG_MAX_PADS; i++) {
		if (sgConnected(i)) {
			TCHAR szString[MAX_PATH] = _T("");
			_sntprintf(szString, MAX_PATH, _T("Gamepad %i: %s"), i + 1, sgName(i));
			IntInfoAddStringModule(pInfo, szString);
		}
	}
	return 0;
}

static INT32 Qt6InpSetRumble(INT32 nJoy, INT32 nStrong, INT32 nWeak)
{
	for (INT32 i = 0; i < SG_MAX_PADS; i++) {
		if (nJoy < 0 || nJoy == i) {
			if (sgPads[i].pGamepad) SDL_RumbleGamepad(sgPads[i].pGamepad, (Uint16)nStrong, (Uint16)nWeak, SG_RUMBLE_MS);
			if (sgPads[i].pJoystick) SDL_RumbleJoystick(sgPads[i].pJoystick, (Uint16)nStrong, (Uint16)nWeak, SG_RUMBLE_MS);
		}
	}
	return 0;
}

struct InputInOut InputInOutQt6 = { Qt6InpInit, Qt6InpExit, Qt6InpSetCooperativeLevel, Qt6InpNewFrame, Qt6InpReadSwitch, Qt6InpReadJoyAxis, Qt6InpReadMouseAxis, Qt6InpFind, Qt6InpGetControlName, Qt6InpGetSettings, _T("Qt6 keyboard + SDL3 gamepad input"), Qt6InpSetRumble };

void QtInputQuitWatch()
{
	if (!SDL_WasInit(SDL_INIT_EVENTS)) {
		return;
	}
	SDL_PumpEvents();
	if (SDL_HasEvent(SDL_EVENT_QUIT)) {
		ScrnRequestQuit();
		if (QWidget* p = QApplication::activePopupWidget()) {
			p->close();
		} else if (QWidget* p = QApplication::activeModalWidget()) {
			p->close();
		}
	}
}
