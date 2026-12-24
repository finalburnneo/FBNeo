#include <QApplication>
#include <QDialog>
#include <QTreeWidget>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QBoxLayout>
#include <QKeyEvent>
#include <QMessageBox>
#include <QTimer>
#include <QElapsedTimer>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"

#define VK_BACK			0x08
#define VK_TAB			0x09
#define VK_RETURN		0x0D
#define VK_PAUSE		0x13
#define VK_ESCAPE		0x1B
#define VK_SPACE		0x20
#define VK_PRIOR		0x21
#define VK_NEXT			0x22
#define VK_END			0x23
#define VK_HOME			0x24
#define VK_LEFT			0x25
#define VK_UP			0x26
#define VK_RIGHT		0x27
#define VK_DOWN			0x28
#define VK_SNAPSHOT		0x2C
#define VK_INSERT		0x2D
#define VK_DELETE		0x2E
#define VK_NUMPAD0		0x60
#define VK_NUMPAD9		0x69
#define VK_MULTIPLY		0x6A
#define VK_ADD			0x6B
#define VK_SUBTRACT		0x6D
#define VK_DECIMAL		0x6E
#define VK_DIVIDE		0x6F
#define VK_F1			0x70
#define VK_F4			0x73
#define VK_F5			0x74
#define VK_F6			0x75
#define VK_F7			0x76
#define VK_F8			0x77
#define VK_F9			0x78
#define VK_F10			0x79
#define VK_F11			0x7A
#define VK_F12			0x7B
#define VK_F24			0x87
#define VK_SCROLL		0x91
#define VK_OEM_1		0xBA
#define VK_OEM_PLUS		0xBB
#define VK_OEM_COMMA	0xBC
#define VK_OEM_MINUS	0xBD
#define VK_OEM_PERIOD	0xBE
#define VK_OEM_2		0xBF
#define VK_OEM_3		0xC0
#define VK_OEM_4		0xDB
#define VK_OEM_5		0xDC
#define VK_OEM_6		0xDD
#define VK_OEM_7		0xDE
#define VK_OEM_102		0xE2

struct HotkeyDef {
	const TCHAR* szName;
	const TCHAR* szCategory;
	const TCHAR* szDesc;
	bool bCommand;
	INT32 nAction;
	UINT16 nDefault[2];
};

#define S	HOTKEY_MOD_SHIFT
#define C	HOTKEY_MOD_CTRL
#define A	HOTKEY_MOD_ALT
#define HK(vk, mods)	((UINT16)((vk) | (mods)))

static const HotkeyDef HotkeyDefs[] = {
	{ _T("LoadGame"),			_T("Game"),		_T("Load game"),							true,	HOTKEY_ACT_NONE,			{ HK(VK_F6, 0),				0 } },
	{ _T("ExitGame"),			_T("Game"),		_T("Exit game"),							true,	HOTKEY_ACT_NONE,			{ HK(VK_F4, C),				HK('W', C) } },
	{ _T("Pause"),				_T("Game"),		_T("Pause game"),							true,	HOTKEY_ACT_NONE,			{ HK(VK_PAUSE, 0),			0 } },
	{ _T("FastForward"),		_T("Game"),		_T("Fast forward (hold) / frame advance when paused"), false, HOTKEY_ACT_FFWD,		{ HK(VK_F1, 0),				0 } },
	{ _T("FastForwardToggle"),	_T("Game"),		_T("Fast forward (toggle)"),				false,	HOTKEY_ACT_FFWD_TOGGLE,		{ HK(VK_F1, S),				0 } },
	{ _T("Rewind"),				_T("Game"),		_T("Rewind (hold)"),						false,	HOTKEY_ACT_REWIND,			{ HK(VK_PRIOR, 0),			0 } },
	{ _T("RomDataManager"),		_T("Game"),		_T("Open RomData manager"),					true,	HOTKEY_ACT_NONE,			{ HK('R', C),				0 } },
	{ _T("StartNeoGeoMVS"),		_T("Game"),		_T("Start Neo Geo Multi-slot"),				true,	HOTKEY_ACT_NONE,			{ HK(VK_F6, C),				0 } },
	{ _T("StartNeoGeoCD"),		_T("Game"),		_T("Start Neo Geo CDZ"),					true,	HOTKEY_ACT_NONE,			{ HK(VK_F6, C | S),			0 } },
	{ _T("CDImageLibrary"),		_T("Game"),		_T("CD image library"),						true,	HOTKEY_ACT_NONE,			{ HK(VK_F8, C),				0 } },
	{ _T("SelectCDImage"),		_T("Game"),		_T("Select CD image"),						true,	HOTKEY_ACT_NONE,			{ HK(VK_F12, C | S),		0 } },

	{ _T("MapInputs"),			_T("Input"),	_T("Map game inputs"),						true,	HOTKEY_ACT_NONE,			{ HK(VK_F5, 0),				0 } },
	{ _T("DipSwitches"),		_T("Input"),	_T("Set dipswitches"),						true,	HOTKEY_ACT_NONE,			{ HK(VK_F5, C),				0 } },
	{ _T("InputMacros"),		_T("Input"),	_T("Input macro recorder / editor"),		true,	HOTKEY_ACT_NONE,			{ HK(VK_F5, S),				0 } },
	{ _T("InputMacroRecord"),	_T("Input"),	_T("Start / stop input macro recording"),	true,	HOTKEY_ACT_NONE,			{ HK(VK_F5, C | S),			0 } },
	{ _T("KeyboardGrab"),		_T("Input"),	_T("Grab keyboard for the game, hotkeys off (toggle)"), false, HOTKEY_ACT_KEYBOARD_GRAB,	{ HK(VK_SCROLL, 0),			0 } },

	{ _T("StateLoadSlot"),		_T("States"),	_T("Load state from active slot"),			true,	HOTKEY_ACT_NONE,			{ HK(VK_F9, 0),				0 } },
	{ _T("StateSaveSlot"),		_T("States"),	_T("Save state to active slot"),			true,	HOTKEY_ACT_NONE,			{ HK(VK_F10, 0),			0 } },
	{ _T("StatePrevSlot"),		_T("States"),	_T("Activate previous slot"),				true,	HOTKEY_ACT_NONE,			{ HK(VK_F8, 0),				0 } },
	{ _T("StateNextSlot"),		_T("States"),	_T("Activate next slot"),					true,	HOTKEY_ACT_NONE,			{ HK(VK_F11, 0),			0 } },
	{ _T("StateUndo"),			_T("States"),	_T("Undo last state save"),					true,	HOTKEY_ACT_NONE,			{ HK(VK_F8, S),				0 } },
	{ _T("StateLoadDialog"),	_T("States"),	_T("Load state..."),						true,	HOTKEY_ACT_NONE,			{ HK(VK_F9, C),				0 } },
	{ _T("StateSaveDialog"),	_T("States"),	_T("Save state..."),						true,	HOTKEY_ACT_NONE,			{ HK(VK_F10, C),			0 } },

	{ _T("MemcardToggle"),		_T("Memcard"),	_T("Insert / eject memory card"),			true,	HOTKEY_ACT_NONE,			{ HK(VK_F7, 0),				0 } },
	{ _T("MemcardCreate"),		_T("Memcard"),	_T("Create new memory card"),				true,	HOTKEY_ACT_NONE,			{ HK(VK_F7, C | S),			0 } },
	{ _T("MemcardSelect"),		_T("Memcard"),	_T("Select memory card"),					true,	HOTKEY_ACT_NONE,			{ HK(VK_F7, C),				0 } },

	{ _T("FullScreen"),			_T("Video"),	_T("Toggle fullscreen mode"),				true,	HOTKEY_ACT_NONE,			{ HK(VK_RETURN, A),			0 } },
	{ _T("ExitFullScreen"),		_T("Video"),	_T("Leave fullscreen (quit if started from command line)"), false, HOTKEY_ACT_EXIT_FULLSCREEN, { HK(VK_ESCAPE, 0), 0 } },
	{ _T("ToggleMenu"),			_T("Video"),	_T("Show / hide menu"),						false,	HOTKEY_ACT_TOGGLE_MENU,		{ HK(VK_RETURN, C),			0 } },
	{ _T("ToggleFPS"),			_T("Video"),	_T("Show / hide FPS counter"),				false,	HOTKEY_ACT_TOGGLE_FPS,		{ HK(VK_BACK, 0),			0 } },
	{ _T("ToggleFrameCounter"),	_T("Video"),	_T("Show / hide replay frame counter"),		false,	HOTKEY_ACT_TOGGLE_FRAMECOUNTER, { HK(VK_BACK, S),		0 } },

	{ _T("Mute"),				_T("Sound"),	_T("Mute / unmute"),						false,	HOTKEY_ACT_MUTE,			{ HK('S', A),				0 } },
	{ _T("VolumeUp"),			_T("Sound"),	_T("Volume up"),							false,	HOTKEY_ACT_VOLUME_UP,		{ HK(VK_OEM_PLUS, A),		0 } },
	{ _T("VolumeDown"),			_T("Sound"),	_T("Volume down"),							false,	HOTKEY_ACT_VOLUME_DOWN,		{ HK(VK_OEM_MINUS, A),		0 } },
	{ _T("VolumeUpFine"),		_T("Sound"),	_T("Volume up (fine)"),						false,	HOTKEY_ACT_VOLUME_UP_FINE,	{ HK(VK_OEM_PLUS, A | C),	0 } },
	{ _T("VolumeDownFine"),		_T("Sound"),	_T("Volume down (fine)"),					false,	HOTKEY_ACT_VOLUME_DOWN_FINE, { HK(VK_OEM_MINUS, A | C),	0 } },

	{ _T("SaveSnapshot"),		_T("Snapshot"),	_T("Save snapshot"),						true,	HOTKEY_ACT_NONE,			{ HK(VK_F12, 0),			0 } },
	{ _T("SaveTitleSnapshot"),	_T("Snapshot"),	_T("Save snapshot as title"),				true,	HOTKEY_ACT_NONE,			{ HK(VK_F10, S),			0 } },
	{ _T("SavePreviewSnapshot"),_T("Snapshot"),	_T("Save snapshot as preview"),				true,	HOTKEY_ACT_NONE,			{ HK(VK_F11, S),			0 } },
	{ _T("ShotFactory"),		_T("Snapshot"),	_T("Shot factory"),							true,	HOTKEY_ACT_NONE,			{ HK(VK_F12, C),			0 } },

	{ _T("EnableCheats"),		_T("Cheats"),	_T("Enable cheats"),						true,	HOTKEY_ACT_NONE,			{ HK(VK_F1, C),				0 } },
	{ _T("CheatSearchStart"),	_T("Cheats"),	_T("Cheat search: start new search"),		true,	HOTKEY_ACT_NONE,			{ HK(VK_HOME, C),			0 } },
	{ _T("CheatSearchNoChange"),_T("Cheats"),	_T("Cheat search: value has not changed"),	true,	HOTKEY_ACT_NONE,			{ HK(VK_DIVIDE, C),			0 } },
	{ _T("CheatSearchChange"),	_T("Cheats"),	_T("Cheat search: value has changed"),		true,	HOTKEY_ACT_NONE,			{ HK(VK_MULTIPLY, C),		0 } },
	{ _T("CheatSearchDecrease"),_T("Cheats"),	_T("Cheat search: value has decreased"),	true,	HOTKEY_ACT_NONE,			{ HK(VK_SUBTRACT, C),		0 } },
	{ _T("CheatSearchIncrease"),_T("Cheats"),	_T("Cheat search: value has increased"),	true,	HOTKEY_ACT_NONE,			{ HK(VK_ADD, C),			0 } },

	{ _T("Debugger"),			_T("Tools"),	_T("Invoke 68K debugger"),					true,	HOTKEY_ACT_NONE,			{ HK(VK_F1, C | S),			0 } },
	{ _T("PaletteViewer"),		_T("Tools"),	_T("Palette viewer"),						true,	HOTKEY_ACT_NONE,			{ HK(VK_F12, S),			0 } },

	{ _T("LuaOpen"),			_T("Lua"),		_T("Open Lua script window"),				false,	HOTKEY_ACT_LUA_OPEN,		{ HK('L', A),				0 } },
	{ _T("LuaClose"),			_T("Lua"),		_T("Close Lua script window"),				false,	HOTKEY_ACT_LUA_CLOSE,		{ HK('T', A),				0 } },
	{ _T("LuaRun"),				_T("Lua"),		_T("Run Lua script"),						false,	HOTKEY_ACT_LUA_RUN,			{ HK('E', A),				0 } },
	{ _T("LuaStop"),			_T("Lua"),		_T("Stop Lua script"),						false,	HOTKEY_ACT_LUA_STOP,		{ HK('P', A),				0 } },
	{ _T("LuaBrowse"),			_T("Lua"),		_T("Browse for Lua script"),				false,	HOTKEY_ACT_LUA_BROWSE,		{ HK('B', A),				0 } },

	{ _T("NetplayChat"),		_T("Netplay"),	_T("Open chat (netplay)"),					false,	HOTKEY_ACT_NETPLAY_CHAT,	{ HK(VK_OEM_2, 0),			0 } },
};

#undef S
#undef C
#undef A

#define HOTKEY_COUNT	((INT32)(sizeof(HotkeyDefs) / sizeof(HotkeyDefs[0])))

static UINT16 nHotkeys[HOTKEY_COUNT][2];
static bool bHotkeysInit = false;

static void HotkeysInit()
{
	if (bHotkeysInit) return;

	for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
		nHotkeys[i][0] = HotkeyDefs[i].nDefault[0];
		nHotkeys[i][1] = HotkeyDefs[i].nDefault[1];
	}

	bHotkeysInit = true;
}

static bool HotkeyAvailable(INT32 i)
{
	if (HotkeyDefs[i].bCommand) {
		return MenuHasCommand(HotkeyDefs[i].szName);
	}
	return RunHotkeyActionAvailable(HotkeyDefs[i].nAction);
}


static UINT32 EvdevToVK(UINT32 nCode)
{
	static const char szRow1[] = "1234567890";
	static const char szRowQ[] = "QWERTYUIOP";
	static const char szRowA[] = "ASDFGHJKL";
	static const char szRowZ[] = "ZXCVBNM";

	if (nCode >= 2 && nCode <= 11)   return (UINT32)szRow1[nCode - 2];
	if (nCode >= 16 && nCode <= 25)  return (UINT32)szRowQ[nCode - 16];
	if (nCode >= 30 && nCode <= 38)  return (UINT32)szRowA[nCode - 30];
	if (nCode >= 44 && nCode <= 50)  return (UINT32)szRowZ[nCode - 44];
	if (nCode >= 59 && nCode <= 68)  return VK_F1 + (nCode - 59);
	if (nCode >= 183 && nCode <= 194) return VK_F1 + 12 + (nCode - 183);

	switch (nCode) {
		case 1:   return VK_ESCAPE;
		case 12:  return VK_OEM_MINUS;
		case 13:  return VK_OEM_PLUS;
		case 14:  return VK_BACK;
		case 15:  return VK_TAB;
		case 26:  return VK_OEM_4;
		case 27:  return VK_OEM_6;
		case 28:  return VK_RETURN;
		case 39:  return VK_OEM_1;
		case 40:  return VK_OEM_7;
		case 41:  return VK_OEM_3;
		case 43:  return VK_OEM_5;
		case 51:  return VK_OEM_COMMA;
		case 52:  return VK_OEM_PERIOD;
		case 53:  return VK_OEM_2;
		case 55:  return VK_MULTIPLY;
		case 57:  return VK_SPACE;
		case 70:  return VK_SCROLL;
		case 71:  return VK_NUMPAD0 + 7;
		case 72:  return VK_NUMPAD0 + 8;
		case 73:  return VK_NUMPAD0 + 9;
		case 74:  return VK_SUBTRACT;
		case 75:  return VK_NUMPAD0 + 4;
		case 76:  return VK_NUMPAD0 + 5;
		case 77:  return VK_NUMPAD0 + 6;
		case 78:  return VK_ADD;
		case 79:  return VK_NUMPAD0 + 1;
		case 80:  return VK_NUMPAD0 + 2;
		case 81:  return VK_NUMPAD0 + 3;
		case 82:  return VK_NUMPAD0 + 0;
		case 83:  return VK_DECIMAL;
		case 86:  return VK_OEM_102;
		case 87:  return VK_F11;
		case 88:  return VK_F12;
		case 96:  return VK_RETURN;
		case 98:  return VK_DIVIDE;
		case 99:  return VK_SNAPSHOT;
		case 102: return VK_HOME;
		case 103: return VK_UP;
		case 104: return VK_PRIOR;
		case 105: return VK_LEFT;
		case 106: return VK_RIGHT;
		case 107: return VK_END;
		case 108: return VK_DOWN;
		case 109: return VK_NEXT;
		case 110: return VK_INSERT;
		case 111: return VK_DELETE;
		case 119: return VK_PAUSE;
	}
	return 0;
}

UINT32 HotkeyVKFromKey(INT32 nQtKey, UINT32 nQtModifiers, UINT32 nNativeScanCode)
{
	if (nQtModifiers & Qt::KeypadModifier) {
		if (nQtKey >= Qt::Key_0 && nQtKey <= Qt::Key_9) return VK_NUMPAD0 + (nQtKey - Qt::Key_0);
		switch (nQtKey) {
			case Qt::Key_Asterisk:	return VK_MULTIPLY;
			case Qt::Key_Plus:		return VK_ADD;
			case Qt::Key_Minus:		return VK_SUBTRACT;
			case Qt::Key_Slash:		return VK_DIVIDE;
			case Qt::Key_Period:
			case Qt::Key_Comma:		return VK_DECIMAL;
			case Qt::Key_Enter:
			case Qt::Key_Return:	return VK_RETURN;
		}
	}

	if (nQtKey >= Qt::Key_F1 && nQtKey <= Qt::Key_F24) {
		return VK_F1 + (nQtKey - Qt::Key_F1);
	}
	switch (nQtKey) {
		case Qt::Key_Escape:	return VK_ESCAPE;
		case Qt::Key_Tab:
		case Qt::Key_Backtab:	return VK_TAB;
		case Qt::Key_Backspace:	return VK_BACK;
		case Qt::Key_Return:
		case Qt::Key_Enter:		return VK_RETURN;
		case Qt::Key_Insert:	return VK_INSERT;
		case Qt::Key_Delete:	return VK_DELETE;
		case Qt::Key_Pause:		return VK_PAUSE;
		case Qt::Key_Print:
		case Qt::Key_SysReq:	return VK_SNAPSHOT;
		case Qt::Key_Home:		return VK_HOME;
		case Qt::Key_End:		return VK_END;
		case Qt::Key_Left:		return VK_LEFT;
		case Qt::Key_Up:		return VK_UP;
		case Qt::Key_Right:		return VK_RIGHT;
		case Qt::Key_Down:		return VK_DOWN;
		case Qt::Key_PageUp:	return VK_PRIOR;
		case Qt::Key_PageDown:	return VK_NEXT;
		case Qt::Key_ScrollLock: return VK_SCROLL;
		case Qt::Key_Space:		return VK_SPACE;
		case Qt::Key_Shift: case Qt::Key_Control: case Qt::Key_Alt: case Qt::Key_AltGr: case Qt::Key_Meta:
		case Qt::Key_Super_L: case Qt::Key_Super_R: case Qt::Key_Menu: case Qt::Key_CapsLock: case Qt::Key_NumLock:
			return 0;
	}

	if (nQtKey >= Qt::Key_A && nQtKey <= Qt::Key_Z) {
		return 'A' + (nQtKey - Qt::Key_A);
	}
	if (nQtKey >= Qt::Key_0 && nQtKey <= Qt::Key_9) {
		return '0' + (nQtKey - Qt::Key_0);
	}
	switch (nQtKey) {
		case Qt::Key_Minus:			return VK_OEM_MINUS;
		case Qt::Key_Equal:			return VK_OEM_PLUS;
		case Qt::Key_BracketLeft:	return VK_OEM_4;
		case Qt::Key_BracketRight:	return VK_OEM_6;
		case Qt::Key_Semicolon:		return VK_OEM_1;
		case Qt::Key_Apostrophe:	return VK_OEM_7;
		case Qt::Key_QuoteLeft:		return VK_OEM_3;
		case Qt::Key_Backslash:		return VK_OEM_5;
		case Qt::Key_Comma:			return VK_OEM_COMMA;
		case Qt::Key_Period:		return VK_OEM_PERIOD;
		case Qt::Key_Slash:			return VK_OEM_2;
	}

	if (nNativeScanCode >= 8) {
		return EvdevToVK(nNativeScanCode - 8);
	}
	return 0;
}

UINT32 HotkeyModsFromQt(UINT32 nQtModifiers)
{
	UINT32 nMods = 0;
	if (nQtModifiers & Qt::ShiftModifier)   nMods |= HOTKEY_MOD_SHIFT;
	if (nQtModifiers & Qt::ControlModifier) nMods |= HOTKEY_MOD_CTRL;
	if (nQtModifiers & Qt::AltModifier)     nMods |= HOTKEY_MOD_ALT;
	return nMods;
}


static void HotkeyKeyName(UINT32 nVK, TCHAR* szName, INT32 nLen)
{
	if (nVK >= VK_F1 && nVK <= VK_F24) {
		_sntprintf(szName, nLen, _T("F%d"), nVK - VK_F1 + 1);
		return;
	}
	if ((nVK >= '0' && nVK <= '9') || (nVK >= 'A' && nVK <= 'Z')) {
		_sntprintf(szName, nLen, _T("%c"), (TCHAR)nVK);
		return;
	}
	if (nVK >= VK_NUMPAD0 && nVK <= VK_NUMPAD9) {
		_sntprintf(szName, nLen, _T("Num %d"), nVK - VK_NUMPAD0);
		return;
	}

	const TCHAR* szFixed = NULL;
	switch (nVK) {
		case VK_PAUSE:		szFixed = _T("Pause");		break;
		case VK_RETURN:		szFixed = _T("Enter");		break;
		case VK_ESCAPE:		szFixed = _T("Esc");		break;
		case VK_BACK:		szFixed = _T("Backspace");	break;
		case VK_TAB:		szFixed = _T("Tab");		break;
		case VK_SPACE:		szFixed = _T("Space");		break;
		case VK_PRIOR:		szFixed = _T("PgUp");		break;
		case VK_NEXT:		szFixed = _T("PgDn");		break;
		case VK_HOME:		szFixed = _T("Home");		break;
		case VK_END:		szFixed = _T("End");		break;
		case VK_INSERT:		szFixed = _T("Ins");		break;
		case VK_DELETE:		szFixed = _T("Del");		break;
		case VK_LEFT:		szFixed = _T("Left");		break;
		case VK_RIGHT:		szFixed = _T("Right");		break;
		case VK_UP:			szFixed = _T("Up");			break;
		case VK_DOWN:		szFixed = _T("Down");		break;
		case VK_SCROLL:		szFixed = _T("Scroll Lock");break;
		case VK_SNAPSHOT:	szFixed = _T("PrtScn");		break;
		case VK_DIVIDE:		szFixed = _T("Num /");		break;
		case VK_MULTIPLY:	szFixed = _T("Num *");		break;
		case VK_SUBTRACT:	szFixed = _T("Num -");		break;
		case VK_ADD:		szFixed = _T("Num +");		break;
		case VK_DECIMAL:	szFixed = _T("Num .");		break;
		case VK_OEM_1:		szFixed = _T(";");			break;
		case VK_OEM_PLUS:	szFixed = _T("=");			break;
		case VK_OEM_COMMA:	szFixed = _T(",");			break;
		case VK_OEM_MINUS:	szFixed = _T("-");			break;
		case VK_OEM_PERIOD:	szFixed = _T(".");			break;
		case VK_OEM_2:		szFixed = _T("/");			break;
		case VK_OEM_3:		szFixed = _T("`");			break;
		case VK_OEM_4:		szFixed = _T("[");			break;
		case VK_OEM_5:		szFixed = _T("\\");			break;
		case VK_OEM_6:		szFixed = _T("]");			break;
		case VK_OEM_7:		szFixed = _T("'");			break;
		case VK_OEM_102:	szFixed = _T("<>");			break;
	}
	if (szFixed) {
		_sntprintf(szName, nLen, _T("%s"), szFixed);
		return;
	}

	_sntprintf(szName, nLen, _T("Key 0x%02X"), nVK);
}

void HotkeyToString(UINT16 nKey, TCHAR* szString, INT32 nLen)
{
	szString[0] = 0;
	if ((nKey & 0xFF) == 0) {
		return;
	}

	TCHAR szKey[64];
	HotkeyKeyName(nKey & 0xFF, szKey, 64);

	_sntprintf(szString, nLen, _T("%s%s%s%s"),
		(nKey & HOTKEY_MOD_CTRL)  ? _T("Ctrl+")  : _T(""),
		(nKey & HOTKEY_MOD_ALT)   ? _T("Alt+")   : _T(""),
		(nKey & HOTKEY_MOD_SHIFT) ? _T("Shift+") : _T(""),
		szKey);
	szString[nLen - 1] = 0;
}


INT32 HotkeyFindAction(UINT32 nVK, UINT32 nMods)
{
	HotkeysInit();

	if (nVK == 0 || nVK > 0xFF) return HOTKEY_ACT_NONE;

	UINT16 nKey = (UINT16)(nVK | nMods);

	for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
		if (HotkeyDefs[i].nAction == HOTKEY_ACT_NONE) continue;
		if (nHotkeys[i][0] == nKey || nHotkeys[i][1] == nKey) {
			return HotkeyDefs[i].nAction;
		}
	}

	return HOTKEY_ACT_NONE;
}

const TCHAR* HotkeyFindCommand(UINT32 nVK, UINT32 nMods)
{
	HotkeysInit();

	if (nVK == 0 || nVK > 0xFF) return NULL;

	UINT16 nKey = (UINT16)(nVK | nMods);

	for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
		if (!HotkeyDefs[i].bCommand) continue;
		if (nHotkeys[i][0] == nKey || nHotkeys[i][1] == nKey) {
			return HotkeyDefs[i].szName;
		}
	}

	return NULL;
}

bool HotkeyActionUsesKey(INT32 nAction, UINT32 nVK)
{
	HotkeysInit();

	if (nVK == 0 || nVK > 0xFF) return false;

	for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
		if (HotkeyDefs[i].nAction != nAction) continue;
		for (INT32 j = 0; j < 2; j++) {
			if (nHotkeys[i][j] && (nHotkeys[i][j] & 0xFF) == nVK) {
				return true;
			}
		}
	}

	return false;
}

UINT16 HotkeyCommandKey(const TCHAR* szName)
{
	HotkeysInit();

	for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
		if (_tcsicmp(szName, HotkeyDefs[i].szName) == 0) {
			return nHotkeys[i][0] ? nHotkeys[i][0] : nHotkeys[i][1];
		}
	}
	return 0;
}


void HotkeysConfigLoadLine(TCHAR* szLine)
{
	static TCHAR szLabel[] = _T("Hotkey ");

	HotkeysInit();

	TCHAR* p = LabelCheck(szLine, szLabel);
	if (p == NULL) return;

	while (*p == _T(' ') || *p == _T('\t')) p++;

	TCHAR szName[64];
	INT32 n = 0;
	while (*p && *p != _T(' ') && *p != _T('\t') && n < 63) {
		szName[n++] = *p++;
	}
	szName[n] = 0;

	TCHAR* pEnd = NULL;
	UINT32 nKey0 = _tcstoul(p, &pEnd, 0);
	if (pEnd == p) return;
	UINT32 nKey1 = _tcstoul(pEnd, NULL, 0);

	for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
		if (_tcsicmp(szName, HotkeyDefs[i].szName) == 0) {
			nHotkeys[i][0] = (UINT16)(nKey0 & HOTKEY_KEY_MASK);
			nHotkeys[i][1] = (UINT16)(nKey1 & HOTKEY_KEY_MASK);
			break;
		}
	}
}

void HotkeysConfigSave(FILE* h)
{
	HotkeysInit();

	_ftprintf(h, _T("\n\n\n"));
	_ftprintf(h, _T("// --- Emulator hotkeys --------------------------------------------------------\n"));
	_ftprintf(h, _T("\n// Hotkey <function> <key> <alternate key>  (use Input -> Configure emulator hotkeys to change these)\n"));
	_ftprintf(h, _T("// Keys are 0xMMVV: VV = Windows virtual-key code, MM = modifiers (1 = Shift, 2 = Ctrl, 4 = Alt), 0 = not assigned\n"));

	for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
		_ftprintf(h, _T("Hotkey %-22s 0x%04X 0x%04X\n"), HotkeyDefs[i].szName, nHotkeys[i][0], nHotkeys[i][1]);
	}
}


#define HK_CAPTURE_TIMEOUT	5000

namespace {

enum { CAPTURE_IDLE = 0, CAPTURE_LISTEN, CAPTURE_GOT_KEY };

class HotkeysDialog;

class HotkeysCaptureFilter : public QObject
{
public:
	HotkeysDialog* pDlg = NULL;
	bool eventFilter(QObject* pObj, QEvent* pEvent) override;
};

class HotkeysDialog : public QDialog
{
public:
	UINT16 nEditKeys[HOTKEY_COUNT][2];

	QTreeWidget* pList = NULL;
	QLabel* pStatus = NULL;
	QPushButton* pSet = NULL;
	QPushButton* pSetAlt = NULL;
	QPushButton* pClear = NULL;
	QPushButton* pDefault = NULL;
	QPushButton* pResetAll = NULL;
	QPushButton* pOk = NULL;
	QPushButton* pCancel = NULL;

	INT32 nCaptureState = CAPTURE_IDLE;
	INT32 nCaptureRow = -1;
	INT32 nCaptureSlot = 0;
	UINT16 nCapturedKey = 0;
	QElapsedTimer CaptureClock;
	QTimer CaptureTimer;
	INT32 nCaptureSecondsShown = -1;
	HotkeysCaptureFilter Filter;

	HotkeysDialog(QWidget* pParent) : QDialog(pParent)
	{
		setWindowTitle(QStringLiteral("Configure Emulator Hotkeys"));
		memcpy(nEditKeys, nHotkeys, sizeof(nEditKeys));

		pList = new QTreeWidget(this);
		pList->setColumnCount(4);
		pList->setHeaderLabels({ QStringLiteral("Category"), QStringLiteral("Function"), QStringLiteral("Key"), QStringLiteral("Alternate") });
		pList->setRootIsDecorated(false);
		pList->setUniformRowHeights(true);
		pList->setAllColumnsShowFocus(true);
		pList->setSelectionMode(QAbstractItemView::SingleSelection);
		pList->header()->setSectionsMovable(false);
		pList->header()->setStretchLastSection(false);
		pList->header()->setSectionResizeMode(1, QHeaderView::Stretch);

		pStatus = new QLabel(this);
		pStatus->setTextFormat(Qt::PlainText);

		pSet      = new QPushButton(QStringLiteral("Set Key..."), this);
		pSetAlt   = new QPushButton(QStringLiteral("Set Alternate..."), this);
		pClear    = new QPushButton(QStringLiteral("Clear"), this);
		pDefault  = new QPushButton(QStringLiteral("Default"), this);
		pResetAll = new QPushButton(QStringLiteral("Reset All"), this);
		pCancel   = new QPushButton(QStringLiteral("Cancel"), this);
		pOk       = new QPushButton(QStringLiteral("OK"), this);
		for (QPushButton* p : { pSet, pSetAlt, pClear, pDefault, pResetAll, pCancel }) {
			p->setAutoDefault(false);
		}
		pOk->setDefault(true);

		QHBoxLayout* pRow1 = new QHBoxLayout();
		for (QPushButton* p : { pSet, pSetAlt, pClear, pDefault, pResetAll }) {
			pRow1->addWidget(p);
		}
		QHBoxLayout* pRow2 = new QHBoxLayout();
		pRow2->addStretch(1);
		pRow2->addWidget(pCancel);
		pRow2->addWidget(pOk);

		QVBoxLayout* pLayout = new QVBoxLayout(this);
		pLayout->addWidget(pList, 1);
		pLayout->addWidget(pStatus);
		pLayout->addLayout(pRow1);
		pLayout->addLayout(pRow2);

		FillList();
		resize(960, 600);

		connect(pList, &QTreeWidget::itemSelectionChanged, this, [this] { UpdateButtons(); });
		connect(pList, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* pItem, int nColumn) {
			StartCapture(pList->indexOfTopLevelItem(pItem), (nColumn == 3) ? 1 : 0);
		});
		connect(pSet, &QPushButton::clicked, this, [this] { StartCapture(SelectedRow(), 0); });
		connect(pSetAlt, &QPushButton::clicked, this, [this] { StartCapture(SelectedRow(), 1); });
		connect(pClear, &QPushButton::clicked, this, [this] { ClearRow(SelectedRow()); });
		connect(pDefault, &QPushButton::clicked, this, [this] { DefaultRow(SelectedRow()); });
		connect(pResetAll, &QPushButton::clicked, this, [this] { ResetAll(); });
		connect(pOk, &QPushButton::clicked, this, [this] {
			memcpy(nHotkeys, nEditKeys, sizeof(nHotkeys));
			accept();
		});
		connect(pCancel, &QPushButton::clicked, this, [this] { reject(); });

		Filter.pDlg = this;
		pList->installEventFilter(&Filter);

		CaptureTimer.setInterval(100);
		connect(&CaptureTimer, &QTimer::timeout, this, [this] { OnTimer(); });

		UpdateButtons();
		SetDefaultStatus();
		pList->setFocus();
	}

	~HotkeysDialog() override
	{
		if (nCaptureState != CAPTURE_IDLE) {
			qApp->removeEventFilter(&Filter);
		}
	}

	void UpdateRow(INT32 nRow)
	{
		TCHAR szKey[64];
		QTreeWidgetItem* pItem = pList->topLevelItem(nRow);
		HotkeyToString(nEditKeys[nRow][0], szKey, 64);
		pItem->setText(2, QString::fromUtf8(szKey));
		HotkeyToString(nEditKeys[nRow][1], szKey, 64);
		pItem->setText(3, QString::fromUtf8(szKey));
	}

	void FillList()
	{
		pList->clear();
		for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
			QTreeWidgetItem* pItem = new QTreeWidgetItem(pList);
			pItem->setText(0, QString::fromUtf8(HotkeyDefs[i].szCategory));
			if (HotkeyAvailable(i)) {
				pItem->setText(1, QString::fromUtf8(HotkeyDefs[i].szDesc));
			} else {
				pItem->setText(1, QString::fromUtf8(HotkeyDefs[i].szDesc) + QStringLiteral(" (not available yet)"));
				for (INT32 c = 0; c < 4; c++) {
					pItem->setForeground(c, palette().brush(QPalette::Disabled, QPalette::Text));
				}
			}
			UpdateRow(i);
		}
		pList->resizeColumnToContents(0);
		pList->setColumnWidth(2, 150);
		pList->setColumnWidth(3, 150);
	}

	INT32 SelectedRow()
	{
		QList<QTreeWidgetItem*> Sel = pList->selectedItems();
		return Sel.isEmpty() ? -1 : pList->indexOfTopLevelItem(Sel.first());
	}

	void SetStatus(const QString& szText)
	{
		pStatus->setText(szText);
	}

	void SetDefaultStatus()
	{
		SetStatus(QStringLiteral("Select a function, then click Set Key (or double-click it). Del clears the selected function."));
	}

	void UpdateButtons()
	{
		const bool bSel = (SelectedRow() >= 0);
		pSet->setEnabled(bSel);
		pSetAlt->setEnabled(bSel);
		pClear->setEnabled(bSel);
		pDefault->setEnabled(bSel);
	}

	void EnableControls(bool bEnable)
	{
		pList->setEnabled(bEnable);
		for (QPushButton* p : { pSet, pSetAlt, pClear, pDefault, pResetAll, pOk, pCancel }) {
			p->setEnabled(bEnable);
		}
		if (bEnable) {
			UpdateButtons();
		}
	}

	void ClearRow(INT32 nRow)
	{
		if (nRow >= 0) {
			nEditKeys[nRow][0] = nEditKeys[nRow][1] = 0;
			UpdateRow(nRow);
		}
	}

	void DefaultRow(INT32 nRow)
	{
		if (nRow < 0) return;

		for (INT32 d = 0; d < 2; d++) {
			UINT16 nKey = HotkeyDefs[nRow].nDefault[d];
			if (nKey == 0) continue;
			for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
				for (INT32 j = 0; j < 2; j++) {
					if (i != nRow && nEditKeys[i][j] == nKey) {
						nEditKeys[i][j] = 0;
						UpdateRow(i);
					}
				}
			}
		}
		nEditKeys[nRow][0] = HotkeyDefs[nRow].nDefault[0];
		nEditKeys[nRow][1] = HotkeyDefs[nRow].nDefault[1];
		UpdateRow(nRow);
	}

	void ResetAll()
	{
		if (QMessageBox::question(this, QStringLiteral(APP_TITLE), QStringLiteral("Reset all hotkeys to their default keys?")) == QMessageBox::Yes) {
			for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
				nEditKeys[i][0] = HotkeyDefs[i].nDefault[0];
				nEditKeys[i][1] = HotkeyDefs[i].nDefault[1];
				UpdateRow(i);
			}
		}
	}

	void ShowCaptureStatus()
	{
		INT32 nSecondsLeft = (INT32)((HK_CAPTURE_TIMEOUT - CaptureClock.elapsed() + 999) / 1000);
		if (nSecondsLeft < 0) nSecondsLeft = 0;

		if (nSecondsLeft == nCaptureSecondsShown) return;
		nCaptureSecondsShown = nSecondsLeft;

		SetStatus(QStringLiteral("Press the %1 for \"%2\" now... (cancels in %3 s)")
			.arg(nCaptureSlot ? QStringLiteral("alternate key") : QStringLiteral("key"))
			.arg(QString::fromUtf8(HotkeyDefs[nCaptureRow].szDesc)).arg(nSecondsLeft));
	}

	void StartCapture(INT32 nRow, INT32 nSlot)
	{
		if (nRow < 0 || nRow >= HOTKEY_COUNT || nCaptureState != CAPTURE_IDLE) return;

		nCaptureRow          = nRow;
		nCaptureSlot         = nSlot;
		nCapturedKey         = 0;
		nCaptureSecondsShown = -1;
		nCaptureState        = CAPTURE_LISTEN;
		CaptureClock.start();

		EnableControls(false);
		qApp->installEventFilter(&Filter);
		ShowCaptureStatus();
		CaptureTimer.start();
	}

	void EndCapture()
	{
		CaptureTimer.stop();
		qApp->removeEventFilter(&Filter);
		nCaptureState = CAPTURE_IDLE;

		EnableControls(true);
		if (nCaptureRow >= 0) {
			pList->setCurrentItem(pList->topLevelItem(nCaptureRow));
			pList->scrollToItem(pList->topLevelItem(nCaptureRow));
		}
		pList->setFocus();
		SetDefaultStatus();
	}

	void OnTimer()
	{
		if (nCaptureState == CAPTURE_LISTEN) {
			if (CaptureClock.elapsed() > HK_CAPTURE_TIMEOUT) {
				EndCapture();
				return;
			}
			ShowCaptureStatus();
		}
	}

	void CommitCapture()
	{
		INT32 nRow  = nCaptureRow;
		INT32 nSlot = nCaptureSlot;
		UINT16 nKey = nCapturedKey;

		EndCapture();

		TCHAR szKey[64];
		HotkeyToString(nKey, szKey, 64);

		if (HotkeyIsReserved(nKey)) {
			QMessageBox::warning(this, QStringLiteral(APP_TITLE), QStringLiteral("%1 is reserved by the desktop and can't be used as a hotkey.").arg(QString::fromUtf8(szKey)));
			return;
		}

		for (INT32 i = 0; i < HOTKEY_COUNT; i++) {
			for (INT32 j = 0; j < 2; j++) {
				if ((i == nRow && j == nSlot) || nEditKeys[i][j] != nKey) continue;

				if (i != nRow) {
					const QString szMsg = QStringLiteral("%1 is already assigned to \"%2\".\n\nAssign it to \"%3\" instead?")
						.arg(QString::fromUtf8(szKey)).arg(QString::fromUtf8(HotkeyDefs[i].szDesc)).arg(QString::fromUtf8(HotkeyDefs[nRow].szDesc));
					if (QMessageBox::question(this, QStringLiteral(APP_TITLE), szMsg) != QMessageBox::Yes) {
						return;
					}
				}

				nEditKeys[i][j] = 0;
				UpdateRow(i);
			}
		}

		nEditKeys[nRow][nSlot] = nKey;
		UpdateRow(nRow);
	}

	static bool HotkeyIsReserved(UINT16 nKey)
	{
		UINT32 nVK = nKey & 0xFF;
		UINT32 nMods = nKey & HOTKEY_MOD_MASK;

		if (nMods == HOTKEY_MOD_ALT  && (nVK == VK_F4 || nVK == VK_TAB || nVK == VK_ESCAPE || nVK == VK_SPACE)) return true;
		if (nMods == HOTKEY_MOD_CTRL && nVK == VK_ESCAPE) return true;

		return false;
	}

	bool CaptureEvent(QEvent* pEvent)
	{
		switch (pEvent->type()) {
			case QEvent::ShortcutOverride:
				pEvent->accept();
				return true;
			case QEvent::KeyPress: {
				QKeyEvent* pKey = static_cast<QKeyEvent*>(pEvent);
				if (nCaptureState == CAPTURE_LISTEN && !pKey->isAutoRepeat()) {
					UINT32 nVK = HotkeyVKFromKey(pKey->key(), pKey->modifiers(), pKey->nativeScanCode());
					if (nVK) {
						nCapturedKey  = (UINT16)(nVK | HotkeyModsFromQt(pKey->modifiers()));
						nCaptureState = CAPTURE_GOT_KEY;

						TCHAR szKey[64];
						HotkeyToString(nCapturedKey, szKey, 64);
						SetStatus(QStringLiteral("%1 - release the key to confirm.").arg(QString::fromUtf8(szKey)));
					}
				}
				return true;
			}
			case QEvent::KeyRelease: {
				QKeyEvent* pKey = static_cast<QKeyEvent*>(pEvent);
				if (nCaptureState == CAPTURE_GOT_KEY && !pKey->isAutoRepeat()
				    && HotkeyVKFromKey(pKey->key(), pKey->modifiers(), pKey->nativeScanCode()) == (UINT32)(nCapturedKey & 0xFF)) {
					QTimer::singleShot(0, this, [this] { CommitCapture(); });
				}
				return true;
			}
			case QEvent::MouseButtonPress:
			case QEvent::MouseButtonDblClick:
				if (nCaptureState == CAPTURE_LISTEN) {
					EndCapture();
				}
				return true;
			case QEvent::Close:
				return nCaptureState != CAPTURE_IDLE;
			default:
				return false;
		}
	}

	bool ListEvent(QEvent* pEvent)
	{
		if (pEvent->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(pEvent)->key() == Qt::Key_Delete) {
			ClearRow(SelectedRow());
			return true;
		}
		return false;
	}
};

bool HotkeysCaptureFilter::eventFilter(QObject* pObj, QEvent* pEvent)
{
	if (pDlg->nCaptureState != CAPTURE_IDLE) {
		return pDlg->CaptureEvent(pEvent);
	}
	if (pObj == pDlg->pList) {
		return pDlg->ListEvent(pEvent);
	}
	return false;
}

}

int HotkeysCreate()
{
	HotkeysInit();

	HotkeysDialog Dlg(NULL);
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
	return Dlg.exec() == QDialog::Accepted ? 1 : 0;
}
