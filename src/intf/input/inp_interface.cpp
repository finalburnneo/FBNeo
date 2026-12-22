// Burner Input module
#include "burner.h"

#if defined(__APPLE__)
#include <vector>
#endif

UINT32 nInputSelect = 0;
bool bInputRumble = true; // enabled via interface (user-option)
bool bInputOkay = false;
INT32 nInputIntfMouseDivider = 1;

static bool bCinpOkay;

#if defined (BUILD_WIN32)
	extern struct InputInOut InputInOutDInput;
	extern struct InputInOut InputInOutXInput;
#elif defined (BUILD_MACOS)
	extern struct InputInOut InputInOutMacOS;
#elif defined (BUILD_HEADLESS)
	extern struct InputInOut InputInOutHeadless;
#elif defined (BUILD_SDL)
	extern struct InputInOut InputInOutSDL;
#elif defined (BUILD_SDL2)
		extern struct InputInOut InputInOutSDL2;
#elif defined (_XBOX)
	extern struct InputInOut InputInOutXInput2;
#elif defined (BUILD_QT)
	extern struct InputInOut InputInOutQt6;
#endif

static struct InputInOut *pInputInOut[]=
{
#if defined (BUILD_WIN32)
	&InputInOutDInput,
	&InputInOutXInput,
#elif defined (BUILD_MACOS)
	&InputInOutMacOS,
#elif defined (BUILD_HEADLESS)
	&InputInOutHeadless,
#elif defined (BUILD_SDL2)
		&InputInOutSDL2,
#elif defined (BUILD_SDL)
	&InputInOutSDL,
#elif defined (_XBOX)
	&InputInOutXInput2,
#elif defined (BUILD_QT)
	&InputInOutQt6,
#endif
};

#define INPUT_LEN (sizeof(pInputInOut) / sizeof(pInputInOut[0]))

#if defined(__APPLE__)
std::vector<const InputInOut *> InputGetInterfaces()
{
	std::vector<const InputInOut *> list;
	for (unsigned int i = 0; i < INPUT_LEN; i++)
		list.push_back(pInputInOut[i]);
	return list;
}
#endif

static InterfaceInfo InpInfo = { NULL, NULL, NULL };

inline INT32 CinpState(const INT32 nCode)
{
	// Return off for keyboard inputs if current input is turned off
	if (nCode < 0x4000 && !bCinpOkay) {
		return 0;
	}

	// Read from Direct Input
	return pInputInOut[nInputSelect]->ReadSwitch(nCode);
}

// Read a switch (key / button / axis direction) by input code, for frontend use (macro hotkeys)
INT32 InputGetSwitchState(INT32 nCode)
{
	if (!bInputOkay || nInputSelect >= INPUT_LEN || nCode <= 0) {
		return 0;
	}

	return CinpState(nCode) ? 1 : 0;
}

// Read an axis of a joystick
inline INT32 CinpJoyAxis(const INT32 i, const INT32 nAxis)
{
	// Read from Direct Input
	return pInputInOut[nInputSelect]->ReadJoyAxis(i, nAxis);
}

// Read an axis of a mouse
inline INT32 CinpMouseAxis(const INT32 i, const INT32 nAxis)
{
	// Read from Direct Input
	return pInputInOut[nInputSelect]->ReadMouseAxis(i, nAxis);
}

// Do one frames worth of keyboard input sliders
static INT32 InputTick()
{
	struct GameInp *pgi;
	UINT32 i;

	for (i = 0, pgi = GameInp; i < nGameInpCount; i++, pgi++) {
		INT32 nAdd = 0;
		INT32 bGotKey = 0;

		if ((pgi->nInput &  GIT_GROUP_SLIDER) == 0) {				// not a slider
			continue;
		}

		if (pgi->nInput == GIT_KEYSLIDER) {
			// Get states of the two keys
			if (CinpState(pgi->Input.Slider.SliderAxis.nSlider[0]))	{
				bGotKey = 1;
				nAdd -= 0x100;
			}
			if (CinpState(pgi->Input.Slider.SliderAxis.nSlider[1]))	{
				bGotKey = 1;
				nAdd += 0x100;
			}
		}

		if (pgi->nInput == GIT_JOYSLIDER) {
			// Get state of the axis
			nAdd = CinpJoyAxis(pgi->Input.Slider.JoyAxis.nJoy, pgi->Input.Slider.JoyAxis.nAxis);

			if (nAdd != 0) bGotKey = 1;

			nAdd /= 0x80;
				// May 30, 2019 -dink
				// Was "nAdd /= 0x100;" - Current gamepads w/ thumbsticks
				// register 0x3f <- 0x80  -> 0xbe, so we must account for that
				// to be able to get the same range as GIT_KEYSLIDER.
		}

		// nAdd is now -0x100 to +0x100

		// Change to slider speed
		nAdd *= pgi->Input.Slider.nSliderSpeed;
		nAdd /= 0x100;

		//		if (pgi->Input.Slider.nSliderCenter && !bGotKey) {						// Attact to center
		// checking !bGotKey here causes the slider to lag -dink jan, 2023
		if (pgi->Input.Slider.nSliderCenter) {						// Attact to center
			if (pgi->Input.Slider.nSliderCenter == 1) {
				// Fastest Auto-Center speed, center immediately when key/button is released
				pgi->Input.Slider.nSliderValue = 0x8000;
			} else {
				INT32 v = pgi->Input.Slider.nSliderValue - 0x8000;
				v *= (pgi->Input.Slider.nSliderCenter - 1);
				v /= pgi->Input.Slider.nSliderCenter;
				v += 0x8000;
				pgi->Input.Slider.nSliderValue = v;
			}
		}

		pgi->Input.Slider.nSliderValue += nAdd;
		// Limit slider
		if (pgi->Input.Slider.nSliderValue < 0x0100) {
			pgi->Input.Slider.nSliderValue = 0x0100;
		}
		if (pgi->Input.Slider.nSliderValue > 0xFF00) {
			pgi->Input.Slider.nSliderValue = 0xFF00;
		}
	}
	return 0;
}

INT32 InputInit()
{
	INT32 nRet;

	bInputOkay = false;

	if (nInputSelect >= INPUT_LEN) {
		nInputSelect = 0;		// e.g. invalid value from the config file
	}

	if ((nRet = pInputInOut[nInputSelect]->Init()) == 0) {
		bInputOkay = true;
	}

	BurnExtRumbleCallback = InputSetRumble;

	return nRet;
}

INT32 InputExit()
{
	IntInfoFree(&InpInfo);

	if (nInputSelect >= INPUT_LEN) {
		return 1;
	}

	InputStopRumble();
	BurnExtRumbleCallback = NULL;

	bInputOkay = false;

	return pInputInOut[nInputSelect]->Exit();
}

// Select an input plugin, re-initialising input if it was active
INT32 InputSelect(UINT32 nPlugIn)
{
	if (nPlugIn >= INPUT_LEN) {
		return 1;
	}

	if (nPlugIn == nInputSelect) {
		return 0;
	}

	bool bWasOkay = bInputOkay;

	if (bWasOkay) {
		InputExit();
	}

	nInputSelect = nPlugIn;

	if (bWasOkay) {
		return InputInit();
	}

	return 0;
}

// ---------------------------------------------------------------------------
// Rumble

// Which player (1-based) an input belongs to, 0 if none.
// nIdent only carries the player when szInfo is "pN ..."; inputs like "mouse x-axis"
// (light guns, trackballs, ...) only have it in the name ("P1 Gun X"), so check that too.
static UINT32 InputGetPlayer(struct GameInp* pgi, UINT32 i)
{
	UINT32 nPlayer = (pgi->nIdent >> 28) & 0x0f;

	if (nPlayer == 0) {
		struct BurnInputInfo bii;
		memset(&bii, 0, sizeof(bii));

		if (BurnDrvGetInputInfo(&bii, i) == 0 && bii.szName && bii.szName[0] == 'P' && bii.szName[1] >= '1' && bii.szName[1] <= '8') {
			nPlayer = bii.szName[1] - '0';
		}
	}

	return nPlayer;
}

// Find which joystick a player (0-based) is using, from the current input mapping.
// Coin / start inputs are ignored. Returns -1 if the player isn't on a joystick.
static INT32 InputPlayerToJoy(INT32 nPlayer)
{
	struct GameInp* pgi;
	UINT32 i;

	if (GameInp == NULL || nPlayer < 0 || nPlayer > 7) {
		return -1;
	}

	for (i = 0, pgi = GameInp; i < nGameInpCount; i++, pgi++) {
		switch (pgi->nInput) {							// only input types that can be on a joystick
			case GIT_SWITCH:
			case GIT_JOYSLIDER:
			case GIT_JOYAXIS_FULL:
			case GIT_JOYAXIS_NEG:
			case GIT_JOYAXIS_POS:
				break;
			default:
				continue;
		}
		if (pgi->nIdent & (GK_COIN | GK_START)) {
			continue;
		}
		if (InputGetPlayer(pgi, i) != (UINT32)(nPlayer + 1)) {
			continue;
		}

		switch (pgi->nInput) {
			case GIT_SWITCH:
				if ((pgi->Input.Switch.nCode & 0xC000) == 0x4000) {
					return (pgi->Input.Switch.nCode >> 8) & 0x3F;
				}
				break;
			case GIT_JOYSLIDER:
				return pgi->Input.Slider.JoyAxis.nJoy;
			case GIT_JOYAXIS_FULL:
			case GIT_JOYAXIS_NEG:
			case GIT_JOYAXIS_POS:
				return pgi->Input.JoyAxis.nJoy;
		}
	}

	return -1;
}

// Called by drivers through BurnRumble() / BurnExtRumbleCallback
INT32 InputSetRumble(INT32 nPlayer, INT32 nStrong, INT32 nWeak)
{
	if (!bInputOkay || nInputSelect >= INPUT_LEN || pInputInOut[nInputSelect]->SetRumble == NULL) {
		return 1;
	}

	if (nPlayer < 0) {									// all players
		return pInputInOut[nInputSelect]->SetRumble(-1, 0, 0);
	}

	if (!bInputRumble) {
		nStrong = nWeak = 0;
	}

	INT32 nJoy = InputPlayerToJoy(nPlayer);
	if (nJoy < 0) {
		return 1;
	}

	return pInputInOut[nInputSelect]->SetRumble(nJoy, nStrong, nWeak);
}

void InputStopRumble()
{
	if (!bInputOkay || nInputSelect >= INPUT_LEN || pInputInOut[nInputSelect]->SetRumble == NULL) {
		return;
	}

	pInputInOut[nInputSelect]->SetRumble(-1, 0, 0);
}

// This will request exclusive access for mouse and/or request input processing if the application is in the foreground only
//  - bExcusive = 1   - Request exclusive access to inputs (this may apply to only the mouse or all input, depending on the API)
//                      This function will show or hide the mouse cursor as appropriate
//  - bForeground = 1 - Request input processing only if application is in foreground (this may not be supported by all APIs)
INT32 InputSetCooperativeLevel(const bool bExclusive, const bool bForeground)
{
	if (!bInputOkay || nInputSelect >= INPUT_LEN) {
		return 1;
	}
	if (pInputInOut[nInputSelect]->SetCooperativeLevel == NULL) {
		return 0;
	}

	return pInputInOut[nInputSelect]->SetCooperativeLevel(bExclusive, bForeground);
}

// Auto-Fire!  git 'r dun!!
static INT32 AF[1000] = { 0, };
INT32 nAutoFireRate = 12;

static inline INT32 AutofirePick(INT32 buttonOffset)
{
	INT32 onTime = nAutoFireRate - ((nAutoFireRate < 4) ? nAutoFireRate : 4);

	return ((nCurrentFrame - AF[buttonOffset] + onTime) % nAutoFireRate) > onTime;
}

static inline void AutofireOff(INT32 buttonOffset)
{
	AF[buttonOffset] = nCurrentFrame;
}

// This will process all PC-side inputs and optionally update the emulated game side.
INT32 InputMake(bool bCopy)
{
	struct GameInp* pgi;
	UINT32 i;

	if (!bInputOkay || nInputSelect >= INPUT_LEN) {
		return 1;
	}

	pInputInOut[nInputSelect]->NewFrame();			// Poll joysticks etc

	bCinpOkay = AppProcessKeyboardInput();

	InputTick();

	for (i = 0, pgi = GameInp; i < nGameInpCount; i++, pgi++) {
		if (pgi->Input.pVal == NULL) {
			continue;
		}

		if (pgi->nIdent == GK_RESET) {
			if (bResetDrv && bCopy) {
				// Click the reset key (from UI)
				*(pgi->Input.pVal) = 1;
				bResetDrv = false;
				break;
			}
		}

		switch (pgi->nInput) {
			case 0:									// Undefined
				pgi->Input.nVal = 0;
				break;
			case GIT_CONSTANT:						// Constant value
				pgi->Input.nVal = pgi->Input.Constant.nConst;
				if (bCopy) {
					*(pgi->Input.pVal) = pgi->Input.nVal;
				}
				break;
			case GIT_SWITCH: {						// Digital input
				INT32 s = CinpState(pgi->Input.Switch.nCode);

				if (pgi->nType & BIT_GROUP_ANALOG) {
					// Set analog controls to full
					if (s) {
						pgi->Input.nVal = 0xFFFF;
					} else {
						pgi->Input.nVal = 0x0001;
					}
					if (bCopy) {
						*(pgi->Input.pShortVal) = pgi->Input.nVal;
					}
				} else {
					// Binary controls
					if (s) {
						pgi->Input.nVal = 1;
					} else {
						pgi->Input.nVal = 0;
					}
					if (bCopy) {
						*(pgi->Input.pVal) = pgi->Input.nVal;
					}
				}

				break;
			}
			case GIT_KEYSLIDER:						// Keyboard slider
			case GIT_JOYSLIDER:	{					// Joystick slider
				INT32 nSlider = pgi->Input.Slider.nSliderValue;
				if (pgi->nType == BIT_ANALOG_REL) {
					nSlider -= 0x8000;
					nSlider >>= 4;
				}

				nSlider *= nAnalogSpeed;
				nSlider >>= 8;

				// Clip axis to 16 bits (signed)
				if (nSlider < -32768) {
					nSlider = -32768;
				}
				if (nSlider >  32767) {
					nSlider =  32767;
				}

				pgi->Input.nVal = (UINT16)nSlider;
				if (bCopy) {
					*(pgi->Input.pShortVal) = pgi->Input.nVal;
				}
				break;
			}
			case GIT_MOUSEAXIS:	{					// Mouse axis
				INT32 nMouse = CinpMouseAxis(pgi->Input.MouseAxis.nMouse, pgi->Input.MouseAxis.nAxis) * nAnalogSpeed;

				if (pgi->Input.MouseAxis.nAxis != 2) { // X/Y axis only, exclude wheel
					nMouse /= nInputIntfMouseDivider;
				}

				// Clip axis to 16 bits (signed)
				if (nMouse < -32768) {
					nMouse = -32768;
				}
				if (nMouse >  32767) {
					nMouse =  32767;
				}
				pgi->Input.nVal = (UINT16)nMouse;
				if (bCopy) {
					*(pgi->Input.pShortVal) = pgi->Input.nVal;
				}
				break;
			}
			case GIT_JOYAXIS_FULL:	{				// Joystick axis
				INT32 nJoy = CinpJoyAxis(pgi->Input.JoyAxis.nJoy, pgi->Input.JoyAxis.nAxis);

				if (pgi->nType == BIT_ANALOG_REL) {
					nJoy *= nAnalogSpeed;
					nJoy >>= 13;

					// -- Deadzone handling --
					// Scale Deadzone to the Speed.  200 seems perfect for thumbsticks @ default speed
					const INT32 nDeadZone = 200 * nAnalogSpeed / 256;
					nJoy = AnalogDeadZone(nJoy, nDeadZone);

					// dinkNOTE: at 0x100 analog speed, it returns +-824,
					// but some axis return +-820.

					const INT32 scale_to = (32767 * nAnalogSpeed) >> 13;
					const INT32 scale_from = scale_to - nDeadZone;

					// note: negative numbers are 1 more than their positive counterpart
					nJoy = scalerangei(nJoy, -(scale_from + 1), scale_from, -(scale_to + 1), scale_to);

					// Clip axis to 16 bits (signed)
					if (nJoy < -32768) {
						nJoy = -32768;
					}
					if (nJoy >  32767) {
						nJoy =  32767;
					}
				} else {
					nJoy >>= 1;
					nJoy += 0x8000;

					// Clip axis to 16 bits
					if (nJoy < 0x0001) {
						nJoy = 0x0001;
					}
					if (nJoy > 0xFFFF) {
						nJoy = 0xFFFF;
					}
				}

				pgi->Input.nVal = (UINT16)nJoy;
				if (bCopy) {
					*(pgi->Input.pShortVal) = pgi->Input.nVal;
				}

				break;
			}
			case GIT_JOYAXIS_NEG:	{				// Joystick axis Lo
				INT32 nJoy = CinpJoyAxis(pgi->Input.JoyAxis.nJoy, pgi->Input.JoyAxis.nAxis);
				if (nJoy < 32767) {
					nJoy = -nJoy;

					if (nJoy < 0x0000) {
						nJoy = 0x0000;
					}
					if (nJoy > 0xFFFF) {
						nJoy = 0xFFFF;
					}

					pgi->Input.nVal = (UINT16)nJoy;
				} else {
					pgi->Input.nVal = 0;
				}

				if (bCopy) {
					*(pgi->Input.pShortVal) = pgi->Input.nVal;
				}
				break;
			}
			case GIT_JOYAXIS_POS:	{				// Joystick axis Hi
				INT32 nJoy = CinpJoyAxis(pgi->Input.JoyAxis.nJoy, pgi->Input.JoyAxis.nAxis);
				if (nJoy > 32767) {

					if (nJoy < 0x0000) {
						nJoy = 0x0000;
					}
					if (nJoy > 0xFFFF) {
						nJoy = 0xFFFF;
					}

					pgi->Input.nVal = (UINT16)nJoy;
				} else {
					pgi->Input.nVal = 0;
				}

				if (bCopy) {
					*(pgi->Input.pShortVal) = pgi->Input.nVal;
				}
				break;
			}
		}
	}

	for (i = 0; i < nMacroCount; i++, pgi++) {
		if (pgi->Macro.nMode == 1 && pgi->Macro.nSysMacro == 0) { // Macro is defined
			if (bCopy && CinpState(pgi->Macro.Switch.nCode)) {
				for (INT32 j = 0; j < 4; j++) {
					if (pgi->Macro.pVal[j]) {
						*(pgi->Macro.pVal[j]) = pgi->Macro.nVal[j];
					}
				}
			}
		}
		if (pgi->Macro.nSysMacro) { // System-Macro is defined -dink
			if (CinpState(pgi->Macro.Switch.nCode)) {
				if (pgi->Macro.pVal[0]) {
					*(pgi->Macro.pVal[0]) = pgi->Macro.nVal[0];
					if (pgi->Macro.nSysMacro == 15) { //Auto-Fire mode!
						if (AutofirePick(i)) {
							for (INT32 j = 0; j < 4; j++) {
								if (pgi->Macro.pVal[j]) {
									*(pgi->Macro.pVal[j]) = pgi->Macro.nVal[j];
								}
							}
						}
						else
							*(pgi->Macro.pVal[0]) = 0;
					}
				}
			}
			else { // Disable System-Macro when key up
				if (pgi->Macro.pVal[0] && pgi->Macro.nSysMacro == 1) {
					*(pgi->Macro.pVal[0]) = 0;
				}
				else {
					if (pgi->Macro.nSysMacro == 15)
						AutofireOff(i);
				}
			}
		}
	}

	return 0;
}

// Use this function as follows:
//  - First call with nFlags =  2
//  -  Then call with nFlags =  4 until all controls are released
//  -  Then call with nFlags =  8 until a control is activated
//  -  Then call with nFlags = 16 until all controls are released again
//     It will continue to return a control (reflecting the direction an axis is moved in)
//     Use this to handle analog controls correctly
//
// Call with nFlags & 1 to indicate that controls need to be polled (when normal input processing is disabled)
INT32 InputFind(const INT32 nFlags)
{
	static INT32 nInputCode, nDelay, nJoyPrevPos;

	INT32 nFind;

	if (nInputSelect >= INPUT_LEN) {
		return 1;
	}

	if (nFlags & 1) {
		pInputInOut[nInputSelect]->NewFrame();
	}

	nFind = pInputInOut[nInputSelect]->Find(nFlags & 2);

	switch (nFlags) {
		case  4: {
			return nFind;
		}
		case  8: {
			if (nFind >= 0) {
				nInputCode = nFind;
				if ((nInputCode & 0x4000) && (nInputCode & 0xFF) < 0x10) {
					nJoyPrevPos = CinpJoyAxis((nInputCode >> 8) & 0x3F, (nInputCode >> 1) & 0x07);
				}
				nDelay = 0;
			}

			return nFind;
		}
		case 16: {

			// Treat joystick axes specially
			// Wait until the axis reports no movement for some time
			if ((nInputCode & 0x4000) && (nInputCode & 0xFF) < 0x10) {
				INT32 nJoyPos = CinpJoyAxis((nInputCode >> 8) & 0x3F, (nInputCode >> 1) & 0x07);
				INT32 nJoyDelta = nJoyPrevPos - nJoyPos;

				nJoyPrevPos = nJoyPos;

				if (nFind != -1) {
					nInputCode = nFind;
				}

				// While the movement is within the threshold, treat it as no movement
				if (nJoyDelta > -0x0100 && nJoyDelta < 0x0100) {
					nDelay++;
					if (nDelay > 64) {
						return -1;
					}
				} else {
					nDelay = 0;
				}

				return nInputCode;
			}

			// Treat mouse axes specially
			// Wait until the axis reports no movement/movement in the same direction for some time
			if ((nInputCode & 0x8000) && (nInputCode & 0xFF) < 0x06) {
				INT32 nMouseDelta = CinpMouseAxis((nInputCode >> 8) & 0x3F, (nInputCode >> 1) & 0x07);
				if (nFind == -1 || ((nInputCode & 1) ? nMouseDelta > 0 : nMouseDelta < 0)) {
					nDelay++;
					if (nDelay > 64) {
						return -1;
					}
				} else {
					nDelay = 0;
					nInputCode = nFind;
				}

				return nInputCode;
			}

			return nFind;
		}
	}

	return -1;
}

// Get the name of a control and/or the device it's on (not all API's may support this)
// Either parameter can be passed as NULL
INT32 InputGetControlName(INT32 nCode, TCHAR* pszDeviceName, TCHAR* pszControlName)
{
	if (!bInputOkay || nInputSelect >= INPUT_LEN) {
		return 1;
	}
	if (pInputInOut[nInputSelect]->GetControlName == NULL) {
		return 1;
	}

	return pInputInOut[nInputSelect]->GetControlName(nCode, pszDeviceName, pszControlName);
}

InterfaceInfo* InputGetInfo()
{
	if (IntInfoInit(&InpInfo)) {
		IntInfoFree(&InpInfo);
		return NULL;
	}

	if (bInputOkay) {
		InpInfo.pszModuleName = pInputInOut[nInputSelect]->szModuleName;

		if (pInputInOut[nInputSelect]->GetPluginSettings) {
			pInputInOut[nInputSelect]->GetPluginSettings(&InpInfo);
		}

		for (INT32 nType = 0; nType < 3; nType++) {
			INT32 nDeviceTypes[] = { 0x0000, 0x8000, 0x4000 };
			TCHAR nDeviceTypeNames[][16] = { _T("keyboard"), _T("mouse   "), _T("joystick") };
			TCHAR nDeviceName[MAX_PATH] = _T("");
			INT32 nActiveDevice = 0;

			while (nActiveDevice < 16 && pInputInOut[nInputSelect]->GetControlName(nDeviceTypes[nType] | (nActiveDevice << 8), nDeviceName, NULL) == 0 && nDeviceName[0]) {
				TCHAR szString[MAX_PATH] = _T("");

				_sntprintf(szString, MAX_PATH, _T("%s %d %s"), nDeviceTypeNames[nType], nActiveDevice, nDeviceName);

				if (IntInfoAddStringInterface(&InpInfo, szString)) {
					break;
				}

				nActiveDevice++;
			}
		}
	} else {
		IntInfoAddStringInterface(&InpInfo, _T("Input plugin not initialised"));
	}

	return &InpInfo;
}
