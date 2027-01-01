// Screen Window
#include "burner.h"
#include "burn_soundtrack.h"
#include "pcecdlist.h"
#include "segacdlist.h"
#include "psxcdlist.h"
#include <process.h>
#include <shlobj.h>

#define		HORIZONTAL_ORIENTED_RES		0
#define		VERTICAL_ORIENTED_RES		1

int nActiveGame;

static bool bLoading = 0;

static void SetCDTitle()
{
	TCHAR szText[1024] = _T("");
	TCHAR* pszTitle = CDInfo_Text(DRV_FULLNAME);
	_sntprintf(szText, _countof(szText), _T(APP_TITLE) _T(" v%.20s") _T(SEPERATOR_1) _T("%s") _T(SEPERATOR_1) _T("%s"), szAppBurnVer, BurnDrvGetText(DRV_FULLNAME), pszTitle ? pszTitle : FBALoadStringEx(hAppInst, IDS_UNIDENTIFIED_CD, true));
	szText[_countof(szText) - 1] = _T('\0');
	SetWindowText(hScrnWnd, szText);
}

// ----------------------------------------------------------------------------
// disc change (multi-disc games), for every cd system whose driver handles the tray

#define CD_CHANGE_DISC_MAX	32

static TCHAR szCDChangePath[CD_CHANGE_DISC_MAX][MAX_PATH];
static TCHAR szCDChangeTitle[CD_CHANGE_DISC_MAX][CDLIST_TEXT_SIZE];
static INT32 nCDChangeCount = 0;

// discs of the group in a folder, returns the number of cd images seen
static INT32 CDChangeScanDir(const TCHAR* pszDir, const TCHAR* pszGroup)
{
	static const TCHAR* pszPattern[] = { _T("*.cue"), _T("*.ccd"), _T("*.chd") };
	INT32 nImages = 0;

	for (INT32 i = 0; i < 3; i++) {
		TCHAR szFind[MAX_PATH];
		_sntprintf(szFind, MAX_PATH, _T("%s\\%s"), pszDir, pszPattern[i]);
		szFind[MAX_PATH - 1] = _T('\0');

		WIN32_FIND_DATA fd;
		HANDLE hFind = FindFirstFile(szFind, &fd);
		if (hFind == INVALID_HANDLE_VALUE) {
			continue;
		}

		do {
			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
				continue;
			}
			nImages++;
			if (nCDChangeCount >= CD_CHANGE_DISC_MAX) {
				continue;
			}

			TCHAR szPath[MAX_PATH];
			TCHAR szGroup[CDLIST_TEXT_SIZE];
			_sntprintf(szPath, MAX_PATH, _T("%s\\%s"), pszDir, fd.cFileName);
			szPath[MAX_PATH - 1] = _T('\0');

			if (CDInfo_ImageDiscGroup(szPath, szGroup, CDLIST_TEXT_SIZE, szCDChangeTitle[nCDChangeCount], CDLIST_TEXT_SIZE) && !_tcsicmp(szGroup, pszGroup)) {
				_tcscpy(szCDChangePath[nCDChangeCount++], szPath);
			}
		} while (FindNextFile(hFind, &fd));

		FindClose(hFind);
	}

	return nImages;
}

// the folder of the running disc, and its sibling folders when each disc has its own folder (cue/bin sets)
static void CDChangeFindDiscs(const TCHAR* pszGroup)
{
	TCHAR szDir[MAX_PATH];

	nCDChangeCount = 0;

	_tcscpy(szDir, CDEmuImage);
	for (TCHAR* p = szDir; *p; p++) {
		if (*p == _T('/')) *p = _T('\\');
	}
	TCHAR* pszSep = _tcsrchr(szDir, _T('\\'));
	if (pszSep == NULL) {
		_tcscpy(szDir, _T("."));
	} else {
		*pszSep = _T('\0');
	}

	if (CDChangeScanDir(szDir, pszGroup) > 2) {
		return;
	}

	TCHAR szParent[MAX_PATH];
	_tcscpy(szParent, szDir);
	pszSep = _tcsrchr(szParent, _T('\\'));
	if (pszSep == NULL) {
		return;
	}
	*pszSep = _T('\0');
	const TCHAR* pszCurrent = pszSep + 1;

	TCHAR szFind[MAX_PATH];
	_sntprintf(szFind, MAX_PATH, _T("%s\\*"), szParent);
	szFind[MAX_PATH - 1] = _T('\0');

	WIN32_FIND_DATA fd;
	HANDLE hFind = FindFirstFile(szFind, &fd);
	if (hFind == INVALID_HANDLE_VALUE) {
		return;
	}

	do {
		if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !_tcscmp(fd.cFileName, _T(".")) || !_tcscmp(fd.cFileName, _T("..")) || !_tcsicmp(fd.cFileName, pszCurrent)) {
			continue;
		}

		TCHAR szSub[MAX_PATH];
		_sntprintf(szSub, MAX_PATH, _T("%s\\%s"), szParent, fd.cFileName);
		szSub[MAX_PATH - 1] = _T('\0');
		CDChangeScanDir(szSub, pszGroup);
	} while (nCDChangeCount < CD_CHANGE_DISC_MAX && FindNextFile(hFind, &fd));

	FindClose(hFind);
}

static void CDChangeDisc(const TCHAR* pszPath)
{
	if (CDInfo_ChangeDisc(pszPath)) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, FBALoadStringEx(hAppInst, IDS_CD_CHANGE_ERROR, true), pszPath);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return;
	}

	ScrnTitle();
}

static void CDChangeOtherImage()
{
	TCHAR szFilter[100] = { 0 };
	_stprintf(szFilter, _T("%s"), FBALoadStringEx(hAppInst, IDS_CD_SELECT_FILTER, true));
	static const TCHAR szPattern[] = _T(" (*.cue,*.ccd,*.chd)\0*.cue;*.ccd;*.chd\0");
	memcpy(szFilter + _tcslen(szFilter), szPattern, sizeof(szPattern));
	TCHAR szTitle[100] = { 0 };
	_stprintf(szTitle, _T("%s"), FBALoadStringEx(hAppInst, IDS_CD_SELECT_IMAGE_TITLE, true));

	TCHAR szDir[MAX_PATH];
	_tcscpy(szDir, CDEmuImage);
	for (TCHAR* p = szDir; *p; p++) {
		if (*p == _T('/')) *p = _T('\\');
	}
	TCHAR* pszSep = _tcsrchr(szDir, _T('\\'));
	if (pszSep) {
		*pszSep = _T('\0');
	}

	TCHAR szFile[MAX_PATH] = { 0 };
	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = hScrnWnd;
	ofn.lpstrFile = szFile;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrTitle = szTitle;
	ofn.lpstrFilter = szFilter;
	ofn.lpstrInitialDir = pszSep ? szDir : NULL;
	ofn.Flags = OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_FILEMUSTEXIST;
	ofn.lpstrDefExt = _T("cue");

	if (GetOpenFileName(&ofn)) {
		CDChangeDisc(szFile);
	}
}

// lists the other discs of the game when it has several, any image can be inserted
static void CDChangeDiscMenu()
{
	TCHAR szGroup[CDLIST_TEXT_SIZE] = { 0 };
	if (CDInfo_DiscGroup()) {
		_tcsncpy(szGroup, CDInfo_DiscGroup(), CDLIST_TEXT_SIZE - 1);
		CDChangeFindDiscs(szGroup);
	} else {
		nCDChangeCount = 0;
	}

	if (nCDChangeCount == 0) {
		CDChangeOtherImage();
		return;
	}

	TCHAR szCurrent[MAX_PATH];
	_tcscpy(szCurrent, CDEmuImage);
	for (TCHAR* p = szCurrent; *p; p++) {
		if (*p == _T('/')) *p = _T('\\');
	}

	HMENU hPopup = CreatePopupMenu();
	for (INT32 i = 0; i < nCDChangeCount; i++) {
		TCHAR szItem[CDLIST_TEXT_SIZE + MAX_PATH + 2];
		const TCHAR* pszFile = _tcsrchr(szCDChangePath[i], _T('\\'));
		_sntprintf(szItem, _countof(szItem), _T("%s\t%s"), szCDChangeTitle[i], pszFile ? pszFile + 1 : szCDChangePath[i]);
		szItem[_countof(szItem) - 1] = _T('\0');
		UINT nFlags = MF_STRING;
		if (!_tcsicmp(szCDChangePath[i], szCurrent)) {
			nFlags |= MF_CHECKED | MF_GRAYED;
		}
		AppendMenu(hPopup, nFlags, i + 1, szItem);
	}
	AppendMenu(hPopup, MF_SEPARATOR, 0, NULL);
	AppendMenu(hPopup, MF_STRING, CD_CHANGE_DISC_MAX + 1, FBALoadStringEx(hAppInst, IDS_CD_CHANGE_OTHER, true));

	POINT pt;
	GetCursorPos(&pt);
	INT32 nSelect = TrackPopupMenu(hPopup, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hScrnWnd, NULL);
	DestroyMenu(hPopup);

	if (nSelect >= 1 && nSelect <= nCDChangeCount) {
		CDChangeDisc(szCDChangePath[nSelect - 1]);
	} else if (nSelect == CD_CHANGE_DISC_MAX + 1) {
		CDChangeOtherImage();
	}
}

int OnMenuSelect(HWND, HMENU, int, HMENU, UINT);
int OnInitMenuPopup(HWND, HMENU, UINT, BOOL);
int OnUnInitMenuPopup(HWND, HMENU, UINT, BOOL);
void DisplayPopupMenu(int nMenu);

// experimental bezel, -dink 2024
// problems to overcome:
// 1: when screen is manually resized, bezel doesn't line-up properly
// 2: when screen is maximized, sometimes doesn't line-up properly
// possible fix: aspect-locking of the window size, kinda like how mame does
// it.
// 3: only compatible with "side" bezels with nothing on top/bottom.
// note: only works with "Video -> Stretch -> Correct Aspect Ratio"!
// 4: problems with the "Enhanced" blitter: not showing bezel or parts
// go missing
//
//
// on sizing of window
//~
// There are 2 ways a window can be sized
//
// ScrnSize(); autosizes the window when emulation begins, based on
// the setting: "Video -> Window Size"
//
// OnSize() is called when window is manually sized. In order to fix
// bezel line-up with OnSize, we must aspect-lock the window sizing.  This
// means if we size (pull) the window horizontally, it needs to also grow
// in the vertical position.
// Double-clicking the titlebar, or clicking the Maximize button on titlebar
// can also be problematic, sometimes creating a window that is too wide.

typedef HRESULT (WINAPI *SetWindowThemeFn)(HWND, LPCWSTR, LPCWSTR);
static HBITMAP hBezelBitmap = NULL;
static int nBezelCacheX = 0;
static int nBezelCacheY = 0;

RECT SystemWorkArea = { 0, 0, 640, 480 };				// Work area on the desktop
int nWindowPosX = -1, nWindowPosY = -1;					// Window position

int bAutoPause = 1;

bool bMenuEnabled = true;
bool bHasFocus = false;
int bKailleraServerDialogActive = 0;

int nSavestateSlot = 1;

static TCHAR* szClass = _T("FinalBurn Neo");			// Window class name
HWND hScrnWnd = NULL;									// Handle to the screen window
HWND hRebar = NULL;										// Handle to the Rebar control containing the menu

static bool bMaximized;
static int nPrevWidth, nPrevHeight;

static int bBackFromHibernation = 0;

#define ID_NETCHAT 999
HWND hwndChat = NULL;
WNDPROC pOldWndProc = NULL;

bool bRescanRoms   = false;
INT32 nQuickOpen = 0;									// 0 Disable, 1 RomData, 2 IPS, 3 NeoGeo-CD, 4 Zip / 7z

static bool bDrag  = false;
static int nDragX, nDragY;
static int nOldWindowX, nOldWindowY;
static int nLeftButtonX, nLeftButtonY;

static int OnCreate(HWND, LPCREATESTRUCT);
static void OnActivateApp(HWND, BOOL, DWORD);
static void OnPaint(HWND);
static void OnClose(HWND);
static void OnDestroy(HWND);
static void OnCommand(HWND, int, HWND, UINT);
static int OnSysCommand(HWND, UINT, int, int);
static void OnSize(HWND, UINT, int, int);
static void OnEnterSizeMove(HWND);
static void OnExitSizeMove(HWND);
static void OnEnterIdle(HWND, UINT, HWND);
static void OnEnterMenuLoop(HWND, BOOL);
static void OnExitMenuLoop(HWND, BOOL);
static int OnMouseMove(HWND, int, int, UINT);
static int OnLButtonUp(HWND, int, int, UINT);
static int OnLButtonDown(HWND, BOOL, int, int, UINT);
static int OnLButtonDblClk(HWND, BOOL, int, int, UINT);
static int OnRButtonUp(HWND, int, int, UINT);
static int OnRButtonDown(HWND, BOOL, int, int, UINT);

static int OnDisplayChange(HWND, UINT, UINT, UINT);

int OnNotify(HWND, int, NMHDR* lpnmhdr);

void DrawItemType(LPDRAWITEMSTRUCT pdis, CurrentItemInfo ItemInfo)
{
	UINT ItemStateType = ItemInfo.menuItemTypeFlag;
	switch (ItemStateType)
    {
		case MFT_SEPARATOR:
		{
			COLORREF bg = uiMenuItemColor;
			HBRUSH hbr = CreateSolidBrush(bg);
			FillRect(pdis->hDC, &pdis->rcItem, hbr);
			DeleteObject(hbr);

			int cy = (pdis->rcItem.top + pdis->rcItem.bottom) / 2;
			HPEN pen = CreatePen(PS_SOLID, 1, (COLORREF)uiTextFontColor);
			HPEN oldPen = (HPEN)SelectObject(pdis->hDC, pen);
			MoveToEx(pdis->hDC, pdis->rcItem.left + 4, cy, NULL);
			LineTo(pdis->hDC, pdis->rcItem.right - 4, cy);
			SelectObject(pdis->hDC, oldPen);
			DeleteObject(pen);
			break;
		}

		case MFT_RADIOCHECK:
		{
			int cy = (pdis->rcItem.top + pdis->rcItem.bottom) / 2;
			int cx = pdis->rcItem.left + 12;

			HBRUSH dotBrush = CreateSolidBrush((COLORREF)uiTextFontColor);
			HBRUSH oldBrush = (HBRUSH)SelectObject(pdis->hDC, dotBrush);

			HPEN pen = CreatePen(PS_SOLID, 1, (COLORREF)uiTextFontColor);
			HPEN oldPen = (HPEN)SelectObject(pdis->hDC, pen);

			Ellipse(pdis->hDC, cx - 4.75, cy - 4.75, cx + 4.75, cy + 4.75);

			SelectObject(pdis->hDC, oldPen);
			SelectObject(pdis->hDC, oldBrush);
			DeleteObject(pen);
			
			break;
		}
	}
}

void DrawItemState(LPDRAWITEMSTRUCT pdis, CurrentItemInfo ItemInfo)
{
    UINT ItemStateType = ItemInfo.menuItemStateFlag;

	switch (ItemStateType)
	{
		case MFS_CHECKED:
		{
			if(ItemInfo.itemHasCheckMark)
			{
				int cy = (pdis->rcItem.top + pdis->rcItem.bottom) / 2;
				int cx = pdis->rcItem.left + 12;

				HPEN pen = CreatePen(PS_SOLID, 2, (COLORREF)uiTextFontColor);
				HPEN oldPen = (HPEN)SelectObject(pdis->hDC, pen);

				MoveToEx(pdis->hDC, cx - 5, cy,     NULL);
				LineTo  (pdis->hDC, cx - 1, cy + 4);
				LineTo  (pdis->hDC, cx + 6, cy - 5);

				SelectObject(pdis->hDC, oldPen);
				DeleteObject(pen);
			}
			else
			{
				int cy = (pdis->rcItem.top + pdis->rcItem.bottom) / 2;
				int cx = pdis->rcItem.left + 12;
				HBRUSH dotBrush = CreateSolidBrush((COLORREF)uiTextFontColor);
				HBRUSH oldBrush = (HBRUSH)SelectObject(pdis->hDC, dotBrush);
				HPEN oldPen = (HPEN)SelectObject(pdis->hDC, GetStockObject(NULL_PEN));
				Ellipse(pdis->hDC, cx - 3, cy - 3, cx + 3, cy + 3);
				SelectObject(pdis->hDC, oldBrush);
				SelectObject(pdis->hDC, oldPen);
				DeleteObject(dotBrush);
				break;
			}
		}
	}
	
}

static bool UseDialogs()
{
	if (/*!bDrvOkay ||*/ !nVidFullscreen) {
		return true;
	}

	return false;
}

void SetPauseMode(bool bPause)
{
	bRunPause = bPause;
	bAltPause = bPause;

	if (bPause) {
		AudBlankSound();
		if (UseDialogs()) {
			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
		}
	} else {
		GameInpCheckMouse();
	}
}

char* DecorateKailleraGameName(UINT32 nBurnDrv)
{
	char szFullName[256];
	static char szKailleraName[256];
	UINT32 nOldBurnDrv = nBurnDrvActive;

	nBurnDrvActive = nBurnDrv;

	const char* s1 = "", * s2 = "";

	s1 = BurnDrvGetTextA(DRV_FULLNAME);
	s2 = BurnDrvGetTextA(DRV_NAME);

	UINT32 nLen = 127 - (strlen(" - ") + strlen(s2)) - 1;
	strncpy(szFullName, s1, nLen);
	szFullName[nLen] = '\0'; // must manually terminate string when strncpy() less characters than length of source
	s1 = szFullName;

	snprintf(szKailleraName, sizeof(szKailleraName), "%s - %s", s1, s2);

	nBurnDrvActive = nOldBurnDrv;
	return szKailleraName;
}

static char* CreateKailleraList()
{
	unsigned int nOldDrvSelect = nBurnDrvActive;
	int nSize = 256 * 1024;
	char* pList = (char*)malloc(nSize);
	char* pName = pList;

	if (pList == NULL) {
		return NULL;
	}

	// Add chat option to the gamelist
	pName += sprintf(pName, "* Chat only");
	pName++;

	// Put games in the Favorites list at the top of the list.
	{ // (don't check avOk, this should work even if romlist isn't scanned! -dink)
		LoadFavorites();

		for (nBurnDrvActive = 0; nBurnDrvActive < nBurnDrvCount; nBurnDrvActive++) {
			if (CheckFavorites(BurnDrvGetTextA(DRV_NAME)) != -1) {
				char* szDecoratedName = DecorateKailleraGameName(nBurnDrvActive);

				if (pName + strlen(szDecoratedName) >= pList + nSize) {
					char* pNewList;
					nSize <<= 1;
					pNewList = (char*)realloc(pList, nSize);
					if (pNewList == NULL) {
						return NULL;
					}
					pName -= (INT_PTR)pList;
					pList = pNewList;
					pName += (INT_PTR)pList;
				}
				pName += sprintf(pName, "%s", szDecoratedName);
				pName++;
			}
		}
	}

	if (avOk) {
		// Add all the driver names to the list
		for (nBurnDrvActive = 0; nBurnDrvActive < nBurnDrvCount; nBurnDrvActive++) {
			if(BurnDrvGetFlags() & BDF_GAME_WORKING && gameAv[nBurnDrvActive]) {
				char* szDecoratedName = DecorateKailleraGameName(nBurnDrvActive);

				if (pName + strlen(szDecoratedName) >= pList + nSize) {
					char* pNewList;
					nSize <<= 1;
					pNewList = (char*)realloc(pList, nSize);
					if (pNewList == NULL) {
						return NULL;
					}
					pName -= (INT_PTR)pList; // this pointer-math is OK, don't worry.
					pList = pNewList;
					pName += (INT_PTR)pList;
				}
				pName += sprintf(pName, "%s", szDecoratedName);
				pName++;
			}
		}
	}

	*pName = '\0';
	pName++;

	nBurnDrvActive = nOldDrvSelect;

	return pList;
}

void DeActivateChat()
{
	bEditActive = false;
	DestroyWindow(hwndChat);
	hwndChat = NULL;
}

int ActivateChat()
{
	RECT rect;
	GetClientRect(hScrnWnd, &rect);

	DeActivateChat();

	// Create an invisible edit control
	hwndChat = CreateWindow(
		_T("EDIT"), NULL,
		WS_CHILD | ES_LEFT,
		0, rect.bottom - 32, rect.right, 32,
		hScrnWnd, (HMENU)ID_NETCHAT, (HINSTANCE)GetWindowLongPtr(hScrnWnd, GWLP_HINSTANCE), NULL);                // pointer not needed

	EditText[0] = 0;
	bEditTextChanged = true;
	bEditActive = true;

	SendMessage(hwndChat, EM_LIMITTEXT, MAX_CHAT_SIZE, 0);			// Limit the amount of text

	SetFocus(hwndChat);

	return 0;
}

INT32 is_netgame_or_recording() // returns: 1 = netgame, 2 = recording/playback
{
	return (kNetGame | (movieFlags & (1<<1))); // netgame or recording from power_on
}

static int WINAPI gameCallback(char* game, int player, int numplayers)
{
#if 0
	// we can't run emu-stuffs from new thread, especially while a game might
	// be running.  or else -- trust.  explosions be lurking!
#endif

	strncpy(k_game_str, game, sizeof(k_game_str)-1);

	k_player_id = player;
	k_numplayers = numplayers;
//	bprintf(0, _T("end GameCallback() -> trigger kaillera game in main loop!\n"));
	k_bLoadNetgame = 1;

	while (kNetGame == 0) {
		// wait for message loop to pick up and initiate netplay loading
		Sleep(1);
	}

	while (kNetGame) {
		// now we wait here, to give kaillera client a thread to kill
		// or we exit if the game is dropped or ends naturally.
		Sleep(1000);
	}

	return 0;
}

static void WINAPI kChatCallback(char* nick, char* text)
{
	TCHAR szTemp[128];
	_sntprintf(szTemp, 128, _T("%.32hs "), nick);
	VidSAddChatMsg(szTemp, 0xBFBFFF, ANSIToTCHAR(text, NULL, 0), 0x7F7FFF);
}

static void WINAPI kDropCallback(char *nick, int playernb)
{
	TCHAR szTemp[128];
	_sntprintf(szTemp, 128, FBALoadStringEx(hAppInst, IDS_NETPLAY_DROP, true), playernb, nick);
	VidSAddChatMsg(szTemp, 0xFFFFFF, NULL, 0);
}

static char* kaillera_gameList = NULL;

static unsigned __stdcall DoKailleraServerSelectThread(void *arg)
{
	bKailleraServerDialogActive = 1;
	Kaillera_Select_Server_Dialog(NULL);
	bKailleraServerDialogActive = 0;

	// clean up
	if (kaillera_gameList) {
		free(kaillera_gameList);
		kaillera_gameList = NULL;
	}

	End_Network();

	k_bLoadNetgame = 2; // signal menu update

	return 0;
}

static void KailleraServerSelect()
{
	HANDLE hThread = NULL;
	unsigned ThreadID = 0;

	bKailleraServerDialogActive = 0;

	hThread = (HANDLE)_beginthreadex(NULL, 0, DoKailleraServerSelectThread, (void*)NULL, 0, &ThreadID);

	while (bKailleraServerDialogActive == 0) { // wait for thread to start :)
		Sleep(1);
	}
}


static void DoNetGame()
{
	kailleraInfos ki;
	char tmpver[128];

	if(bDrvOkay) {
		DrvExit();
		ScrnTitle();
	}
	MenuEnableItems();

#ifdef _UNICODE
	_snprintf(tmpver, 128, APP_TITLE " v%.20ls", szAppBurnVer);
#else
	_snprintf(tmpver, 128, APP_TITLE " v%.20s", szAppBurnVer);
#endif

	kaillera_gameList = CreateKailleraList();

	ki.appName = tmpver;
	ki.gameList = kaillera_gameList;
	ki.gameCallback = &gameCallback;
	ki.chatReceivedCallback = &kChatCallback;
	ki.clientDroppedCallback = &kDropCallback;
	ki.moreInfosCallback = NULL;

	Kaillera_Set_Infos(&ki);

	KailleraServerSelect();
}

static int CreateDatfileWindows(int bType)
{
	TCHAR szTitle[1024];
	TCHAR szFilter[1024];

	TCHAR szConsoleString[64];
	_sntprintf(szConsoleString, 64, _T(""));
	if (bType == DAT_NEOGEO_ONLY) _sntprintf(szConsoleString, 64, _T(", Neo Geo only"));
	if (bType == DAT_MEGADRIVE_ONLY) _sntprintf(szConsoleString, 64, _T(", Megadrive only"));
	if (bType == DAT_PCENGINE_ONLY) _sntprintf(szConsoleString, 64, _T(", PC-Engine only"));
	if (bType == DAT_TG16_ONLY) _sntprintf(szConsoleString, 64, _T(", TurboGrafx16 only"));
	if (bType == DAT_SGX_ONLY) _sntprintf(szConsoleString, 64, _T(", SuprGrafx only"));
	if (bType == DAT_SG1000_ONLY) _sntprintf(szConsoleString, 64, _T(", Sega SG-1000 only"));
	if (bType == DAT_COLECO_ONLY) _sntprintf(szConsoleString, 64, _T(", ColecoVision only"));
	if (bType == DAT_MASTERSYSTEM_ONLY) _sntprintf(szConsoleString, 64, _T(", Master System only"));
	if (bType == DAT_GAMEGEAR_ONLY) _sntprintf(szConsoleString, 64, _T(", Game Gear only"));
	if (bType == DAT_MSX_ONLY) _sntprintf(szConsoleString, 64, _T(", MSX 1 Games only"));
	if (bType == DAT_SPECTRUM_ONLY) _sntprintf(szConsoleString, 64, _T(", ZX Spectrum Games only"));
	if (bType == DAT_NES_ONLY) _sntprintf(szConsoleString, 64, _T(", NES Games only"));
	if (bType == DAT_FDS_ONLY) _sntprintf(szConsoleString, 64, _T(", FDS Games only"));
	if (bType == DAT_SNES_ONLY) _sntprintf(szConsoleString, 64, _T(", SNES Games only"));
	if (bType == DAT_GBA_ONLY) _sntprintf(szConsoleString, 64, _T(", GBA Games only"));
	if (bType == DAT_NGP_ONLY) _sntprintf(szConsoleString, 64, _T(", NeoGeo Pocket Games only"));
	if (bType == DAT_CHANNELF_ONLY) _sntprintf(szConsoleString, 64, _T(", Fairchild Channel F Games only"));
	if (bType == DAT_ASTROHOME_ONLY) _sntprintf(szConsoleString, 64, _T(", Bally Astrocade Games only"));
	if (bType == DAT_ATARI2600_ONLY) _sntprintf(szConsoleString, 64, _T(", Atari 2600 Games only"));
	if (bType == DAT_32X_ONLY) _sntprintf(szConsoleString, 64, _T(", Sega 32X Games only"));

	TCHAR szProgramString[25];
	_sntprintf(szProgramString, 25, _T("ClrMame Pro XML"));

	_sntprintf(szChoice, MAX_PATH, _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), szAppBurnVer, szProgramString, szConsoleString);
	_sntprintf(szTitle, 256, FBALoadStringEx(hAppInst, IDS_DAT_GENERATE, true), szProgramString);

	_stprintf(szFilter, FBALoadStringEx(hAppInst, IDS_DISK_ALL_DAT, true), _T(APP_TITLE));
	memcpy(szFilter + _tcslen(szFilter), _T(" (*.dat)\0*.dat\0\0"), 16 * sizeof(TCHAR));

	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = hScrnWnd;
	ofn.lpstrFilter = szFilter;
	ofn.lpstrFile = szChoice;
	ofn.nMaxFile = sizeof(szChoice) / sizeof(TCHAR);
	ofn.lpstrInitialDir = _T(".");
	ofn.Flags = OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
	ofn.lpstrDefExt = _T("dat");
	ofn.lpstrTitle = szTitle;
	ofn.Flags |= OFN_OVERWRITEPROMPT;

	if (GetSaveFileName(&ofn) == 0)
		return -1;

	return create_datfile(szChoice, bType);
}

INT32 CreateAllDatfilesWindows(bool bSilent, const TCHAR* pszSpecDir)
{
	INT32 nRet = 0;

	LPMALLOC pMalloc = NULL;
	BROWSEINFO bInfo;
	ITEMIDLIST* pItemIDList = NULL;
	TCHAR buffer[MAX_PATH] = { 0 };
	TCHAR szFilename[MAX_PATH];
	TCHAR szProgramString[25];

	_sntprintf(szProgramString, 25, _T("ClrMame Pro XML"));

	if (!bSilent) {
		SHGetMalloc(&pMalloc);

		memset(&bInfo, 0, sizeof(bInfo));
		bInfo.hwndOwner = hScrnWnd;
		bInfo.pszDisplayName = buffer;
		bInfo.lpszTitle = FBALoadStringEx(hAppInst, IDS_SELECT_DIR, true);
		bInfo.ulFlags = BIF_EDITBOX | BIF_RETURNONLYFSDIRS;

		pItemIDList = SHBrowseForFolder(&bInfo);

		if (!pItemIDList) {	// User clicked 'Cancel'
			pMalloc->Release();
			return nRet;
		}

		if (!SHGetPathFromIDList(pItemIDList, buffer)) {	// Browse dialog returned non-filesystem path
			pMalloc->Free(pItemIDList);
			pMalloc->Release();
			return nRet;
		}

		int strLen = _tcslen(buffer);
		if (strLen) {
			if (buffer[strLen - 1] != _T('\\')) {
				buffer[strLen]		= _T('\\');
				buffer[strLen + 1]	= _T('\0');
			}
		}

		pMalloc->Free(pItemIDList);
		pMalloc->Release();
	}

	if (NULL != pszSpecDir) {
		_tcscpy(buffer, pszSpecDir);
	}

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(""));
	create_datfile(szFilename, DAT_ARCADE_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Neo Geo only"));
	create_datfile(szFilename, DAT_NEOGEO_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Megadrive only"));
	create_datfile(szFilename, DAT_MEGADRIVE_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", PC-Engine only"));
	create_datfile(szFilename, DAT_PCENGINE_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", TurboGrafx16 only"));
	create_datfile(szFilename, DAT_TG16_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", SuprGrafx only"));
	create_datfile(szFilename, DAT_SGX_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Sega SG-1000 only"));
	create_datfile(szFilename, DAT_SG1000_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", ColecoVision only"));
	create_datfile(szFilename, DAT_COLECO_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Master System only"));
	create_datfile(szFilename, DAT_MASTERSYSTEM_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Game Gear only"));
	create_datfile(szFilename, DAT_GAMEGEAR_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", MSX 1 Games only"));
	create_datfile(szFilename, DAT_MSX_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", ZX Spectrum Games only"));
	create_datfile(szFilename, DAT_SPECTRUM_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", NES Games only"));
	create_datfile(szFilename, DAT_NES_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", FDS Games only"));
	create_datfile(szFilename, DAT_FDS_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", SNES Games only"));
	create_datfile(szFilename, DAT_SNES_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", GBA Games only"));
	create_datfile(szFilename, DAT_GBA_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Neo Geo Pocket Games only"));
	create_datfile(szFilename, DAT_NGP_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Fairchild Channel F Games only"));
	create_datfile(szFilename, DAT_CHANNELF_ONLY);
	
	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Bally Astrocade Games only"));
	create_datfile(szFilename, DAT_ASTROHOME_ONLY);
	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Atari 2600 Games only"));
	create_datfile(szFilename, DAT_ATARI2600_ONLY);

	_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), buffer, szAppBurnVer, szProgramString, _T(", Sega 32X Games only"));
	create_datfile(szFilename, DAT_32X_ONLY);


	return nRet;
}

// MAME artwork in auto-size mode (nBurnArtworkScale < 0) is rendered at the size
// of the window / fullscreen, so the blitter shows it 1:1 and it stays crisp.
static bool bInSizeMove = false;
static int nArtTargetW = 0, nArtTargetH = 0;

static bool ScrnGetArtworkTarget(int *pw, int *ph)
{
	if (!bDrvOkay || nBurnArtworkScale >= 0 || !BurnArtworkActive() || hScrnWnd == NULL) {
		return false;
	}

	int w, h;
	if (nVidFullscreen) {
		MONITORINFO mi;
		memset(&mi, 0, sizeof(mi));
		mi.cbSize = sizeof(mi);
		GetMonitorInfo(MonitorFromWindow(hScrnWnd, MONITOR_DEFAULTTOPRIMARY), &mi);
		w = mi.rcMonitor.right - mi.rcMonitor.left;
		h = mi.rcMonitor.bottom - mi.rcMonitor.top;
	} else {
		RECT rect;
		if (IsIconic(hScrnWnd) || !GetClientRect(hScrnWnd, &rect)) {
			return false;
		}
		w = rect.right - rect.left;
		h = rect.bottom - rect.top - nMenuHeight;
	}

	if ((BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) && (nVidRotationAdjust & 1)) {
		int t = w; w = h; h = t;	// shown sideways
	}

	if (w < 16 || h < 16) {
		return false;
	}

	*pw = w;
	*ph = h;
	return true;
}

// called by VidInit() before the blitter is initialised
void ScrnSetArtworkTarget()
{
	int w, h;
	if (ScrnGetArtworkTarget(&w, &h)) {
		nArtTargetW = w;
		nArtTargetH = h;
		BurnArtworkSetTargetSize(w, h);
	}
}

// Returns true if a VidInit is needed when the window is resized
static bool VidInitNeeded()
{
	// artwork in auto-size mode: re-render at the new size (but not while dragging)
	if (!bInSizeMove) {
		int w, h;
		if (ScrnGetArtworkTarget(&w, &h) && (w != nArtTargetW || h != nArtTargetH)) {
			return true;
		}
	}

	// D3D blitter needs to re-initialise only when auto-size RGB effects are enabled
	if (nVidSelect == 1 && (nVidBlitterOpt[nVidSelect] & 0x00030000) == 0x00030000) {
		return true;
	}
#if 0
	// why?? (seems to cause trouble) -dink june 2024
	if (nVidSelect == 3) {
		return true;
	}
#endif
	return false;
}

// Refresh the contents of the window when re-sizing it
static void RefreshWindow(bool bInitialise)
{
	if (nVidFullscreen) {
		return;
	}

	if (bInitialise && VidInitNeeded()) {
		VidInit();
		if (bVidOkay && (bRunPause || !bDrvOkay)) {
			VidRedraw();
			VidPaint(0);
		}
	}
}

static LRESULT CALLBACK ScrnProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	switch (Msg) {
		HANDLE_MSG(hWnd, WM_CREATE,			OnCreate);
		HANDLE_MSG(hWnd, WM_ACTIVATEAPP,	OnActivateApp);
		HANDLE_MSGB(hWnd,WM_PAINT,			OnPaint);
		HANDLE_MSG(hWnd, WM_CLOSE,			OnClose);
		HANDLE_MSG(hWnd, WM_DESTROY,		OnDestroy);
		HANDLE_MSG(hWnd, WM_COMMAND,		OnCommand);

		// We can't use the macro from windowsx.h macro for this one
		case WM_SYSCOMMAND: {
			if (OnSysCommand(hWnd,(UINT)wParam,(int)(short)LOWORD(lParam),(int)(short)HIWORD(lParam))) {
				return 0;
			}
			break;
		}
		// - dink - handle return from Hibernation
		case WM_POWERBROADCAST: {
			if (wParam == PBT_APMRESUMESUSPEND || wParam == PBT_APMSUSPEND) {
				bBackFromHibernation = 1;
			}
			break;
		}

		case WM_MEASUREITEM:
		{
			LPMEASUREITEMSTRUCT pmis = (LPMEASUREITEMSTRUCT)lParam;
			if (pmis->CtlType == ODT_MENU) {
				CurrentItemInfo* data = (CurrentItemInfo*) pmis->itemData;

				if (!data) { pmis->itemWidth = 20; pmis->itemHeight = 20; return TRUE; }

				HDC hdc = GetDC(hWnd);
				SIZE szLabel = { 0, 0 };
        		SIZE szAccel = { 0, 0 };

				TCHAR* rightAlignChar = _tcschr(data->sText, _T('\t'));
				if (rightAlignChar) {
					// in case a string contains the special char \t its necessary ot capture its position
					// the string of the item will have normal behavior up to the \t char
					// after \t we will align everything to the right
					GetTextExtentPoint32(hdc, data->sText, (int)(rightAlignChar - data->sText), &szLabel);
					GetTextExtentPoint32(hdc, rightAlignChar + 1, (int)_tcslen(rightAlignChar + 1), &szAccel);
				} else {
					//no \t found keep going as normal
					GetTextExtentPoint32(hdc, data->sText, (int)_tcslen(data->sText), &szLabel);
				}
				ReleaseDC(hWnd, hdc);

				int accelGap = szAccel.cx > 0 ? (szAccel.cx + 24) : 0; 
				pmis->itemWidth  = szLabel.cx + 40 + accelGap;
				pmis->itemHeight = (int)fmax(fmax(szLabel.cy, szAccel.cy), 20);
			}
			return TRUE;
		}
		
		// doing a drawItem case to control the shading of the selected item
		case WM_DRAWITEM:
		{	
			LPDRAWITEMSTRUCT pdis = (LPDRAWITEMSTRUCT)lParam;

			CurrentItemInfo* data = (CurrentItemInfo*) pdis->itemData;

			UINT uCurrentItemType = pdis->CtlType;

			switch(uCurrentItemType)
			{

				case ODT_MENU:
				{
					BOOL bSelected = (pdis->itemState & ODS_SELECTED) != 0;

					COLORREF clr;

					if(bSelected) 
					{
						clr = uiSelectedMenuItemColor;
					}
					else
					{
						clr = uiMenuItemColor;
					
					}

					HBRUSH hbr = CreateSolidBrush(clr);
					FillRect(pdis->hDC, &pdis->rcItem, hbr);
					DeleteObject(hbr);

					// if the item has flags associate draw its state, separator lines are ignored because they cant have states
					if (data->menuItemStateFlag != 0 && ((data->menuItemTypeFlag & MFT_SEPARATOR) == 0) ) 
					{
						DrawItemState(pdis, *data);
					}	

					if(data->menuItemTypeFlag != 0)
					{
						DrawItemType(pdis, *data);
					}

					SetBkMode(pdis->hDC, TRANSPARENT);
					if( (pdis->itemState & (ODS_GRAYED | ODS_DISABLED)) != 0 )
					{
						SetTextColor(pdis->hDC,  GetSysColor(COLOR_GRAYTEXT));
					}
					else
					{
						SetTextColor(pdis->hDC, (COLORREF) uiTextFontColor);    
					}        

					TCHAR* pszText;

					if(data)
					{
						pszText = data->sText;
					}
					else
					{
						pszText = nullptr;
					}

					RECT rcText = pdis->rcItem;
					rcText.left += 24; // your existing dot/checkmark margin

					TCHAR* rightAlignChar = _tcschr(pszText, _T('\t'));
					if (rightAlignChar) {
						// \t char found align the text to the right
						DrawText(pdis->hDC, pszText, (int)(rightAlignChar - pszText), &rcText,
								DT_SINGLELINE | DT_VCENTER | DT_LEFT);

						RECT rcAccel = pdis->rcItem;
						rcAccel.right -= 8; 
						DrawText(pdis->hDC, rightAlignChar + 1, -1, &rcAccel,
								DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
					} else {
						// no \t char keep goign as usual
						DrawText(pdis->hDC, pszText, -1, &rcText,
								DT_SINGLELINE | DT_VCENTER | DT_LEFT);
					}
					break;
				}
				default:
				{
					HBRUSH hbr = CreateSolidBrush(uiTextFontColor);

					FillRect(pdis->hDC, &pdis->rcItem, hbr);
					DeleteObject(hbr);
					break;
				}
			}

			return TRUE;
	 	} 
		// - dink - end
		HANDLE_MSG(hWnd, WM_SIZE,			OnSize);
		HANDLE_MSG(hWnd, WM_ENTERSIZEMOVE,	OnEnterSizeMove);
		HANDLE_MSG(hWnd, WM_EXITSIZEMOVE,	OnExitSizeMove);
		HANDLE_MSG(hWnd, WM_ENTERIDLE,		OnEnterIdle);

		HANDLE_MSG(hWnd, WM_MOUSEMOVE,		OnMouseMove);
		HANDLE_MSG(hWnd, WM_LBUTTONUP,		OnLButtonUp);
		HANDLE_MSG(hWnd, WM_LBUTTONDOWN,	OnLButtonDown);

		HANDLE_MSG(hWnd, WM_LBUTTONDBLCLK,	OnLButtonDblClk);

		HANDLE_MSG(hWnd, WM_RBUTTONUP,		OnRButtonUp);
		HANDLE_MSG(hWnd, WM_RBUTTONDBLCLK,	OnRButtonDown);
		HANDLE_MSG(hWnd, WM_RBUTTONDOWN,	OnRButtonDown);

		HANDLE_MSG(hWnd, WM_NOTIFY,			OnNotify);
		HANDLE_MSG(hWnd, WM_MENUSELECT,		OnMenuSelect);
		HANDLE_MSG(hWnd, WM_ENTERMENULOOP,	OnEnterMenuLoop);
		HANDLE_MSGB(hWnd,WM_EXITMENULOOP,	OnExitMenuLoop);
		HANDLE_MSGB(hWnd,WM_INITMENUPOPUP,	OnInitMenuPopup);
		HANDLE_MSG(hWnd, WM_UNINITMENUPOPUP,OnUnInitMenuPopup);

		HANDLE_MSG(hWnd, WM_DISPLAYCHANGE,	OnDisplayChange);
	}

	return DefWindowProc(hWnd, Msg, wParam, lParam);
}

static int OnDisplayChange(HWND, UINT, UINT, UINT)
{
	if (!nVidFullscreen) {
		POST_INITIALISE_MESSAGE;
	}

	return 0;
}

/******************************************************************************/
/*	Fixed right click mouse events, now they work properly without interfering
	with other applications in the background [CaptainCPS-X]				  */
//----------------------------------------------------------------------------//
bool bRDblClick = false;

static int OnRButtonDown(HWND hwnd, BOOL bDouble, int, int, UINT)
{
	if (hwnd != hScrnWnd && !nVidFullscreen) return 1;

	if (bDouble) {
		// Right double-click at fullcreen happened, turn this flag 'true' so
		// when right double-click ends (OnRButtonUp) it doesn't do anything else.
		bRDblClick = true;
	}
	return 1;
}

static int OnRButtonUp(HWND hwnd, int, int, UINT)
{
	// If fullscreen and right double-click
	if (hwnd == hScrnWnd && nVidFullscreen && bRDblClick)
	{
		// game running
		if (bDrvOkay)
		{
			// toggle fullscreen
			nVidFullscreen = !nVidFullscreen;
			bRDblClick = false;
			POST_INITIALISE_MESSAGE;
			return 0;
		}
	}

	// If not fullscreen and this event is not related to 'toggle fullscreen' right double-click event
	if (!nVidFullscreen && !bRDblClick) {
		bMenuEnabled = !bMenuEnabled;
		POST_INITIALISE_MESSAGE;
		return 0;
	}

	return 1;
}
/*************************************************************************/

static int mousex, mousey;

int ScrnGetMouseX()
{
	return mousex;
}

int ScrnGetMouseY()
{
	return mousey;
}

static int OnMouseMove(HWND hwnd, int x, int y, UINT keyIndicators)
{
	mousex = x;
	mousey = y;
	if (bDrag && hwnd == hScrnWnd && keyIndicators == MK_LBUTTON && !nVidFullscreen && !bMenuEnabled) {
		RECT clientRect;

		GetWindowRect(hScrnWnd, &clientRect);

		if ((nLeftButtonX - (clientRect.left + x)) < nDragX && (nLeftButtonX - (clientRect.left + x)) > -nDragX && (nLeftButtonY - (clientRect.top + y)) < nDragY && (nLeftButtonY - (clientRect.top + y)) > -nDragY) {
			SetWindowPos(hScrnWnd, NULL, nOldWindowX, nOldWindowY, 0, 0, SWP_NOREPOSITION | SWP_NOSIZE);
		} else {
			nWindowPosX = nOldWindowX - (nLeftButtonX - (clientRect.left + x));
			nWindowPosY = nOldWindowY - (nLeftButtonY - (clientRect.top + y));

			SetWindowPos(hScrnWnd, NULL, nWindowPosX, nWindowPosY, 0, 0, SWP_NOREPOSITION | SWP_NOSIZE);
		}

		return 0;
	}

	return 1;
}

static int OnLButtonDown(HWND hwnd, BOOL, int x, int y, UINT)
{
	if (hwnd == hScrnWnd && !nVidFullscreen && !bMenuEnabled) {
		RECT clientRect;

		GetWindowRect(hScrnWnd, &clientRect);

		nOldWindowX = clientRect.left;
		nOldWindowY = clientRect.top;

		nLeftButtonX = clientRect.left + x;
		nLeftButtonY = clientRect.top + y;

		bDrag = true;

		return 0;
	}

	return 1;
}

static int OnLButtonUp(HWND hwnd, int x, int y, UINT)
{
	bDrag = false;

	if (nVidFullscreen) {

		if (hwnd != hScrnWnd) {
			return 1;
		}

		if (UseDialogs()) {
			RECT clientRect;
			GetWindowRect(hScrnWnd, &clientRect);

			TrackPopupMenuEx(hMenuPopup, TPM_LEFTALIGN | TPM_TOPALIGN, clientRect.left + x, clientRect.top + y, hScrnWnd, NULL);
			return 0;
		}
	} else {
		if (!bMenuEnabled) {
			RECT clientRect;
			GetWindowRect(hScrnWnd, &clientRect);

			if ((nLeftButtonX - (clientRect.left + x)) < nDragX && (nLeftButtonX - (clientRect.left + x)) > -nDragX && (nLeftButtonY - (clientRect.top + y)) < nDragY && (nLeftButtonY - (clientRect.top + y)) > -nDragY) {
				TrackPopupMenuEx(hMenuPopup, TPM_LEFTALIGN | TPM_TOPALIGN, clientRect.left + x, clientRect.top + y, hScrnWnd, NULL);
				return 0;
			}
		}
	}

	return 1;
}

static int OnLButtonDblClk(HWND hwnd, BOOL, int, int, UINT)
{
	if (bDrvOkay) {
		nVidFullscreen = !nVidFullscreen;
		POST_INITIALISE_MESSAGE;
		return 0;
	}

	return 1;
}

static int OnCreate(HWND, LPCREATESTRUCT)	// HWND hwnd, LPCREATESTRUCT lpCreateStruct
{
	return 1;
}

static void OnActivateApp(HWND hwnd, BOOL fActivate, DWORD /* dwThreadId */)
{
	bHasFocus = fActivate;
	if (!kNetGame && bAutoPause && !bAltPause && hInpdDlg == NULL && hInpCheatDlg == NULL && hInpDIPSWDlg == NULL && hMacroRecDlg == NULL) {
		bRunPause = fActivate? 0 : 1;
	}
	if (fActivate == false && hwnd == hScrnWnd) {
		EndMenu();
	}
	if (fActivate == false && bRunPause) {
		AudBlankSound();
	}

	if (fActivate) {
		if (hInpdDlg || hInpCheatDlg || hInpDIPSWDlg || hMacroRecDlg) {
			InputSetCooperativeLevel(false, false);		// the dialog has focus, not hScrnWnd
		} else if (hDbgDlg) {
			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
		} else {
			GameInpCheckMouse();
		}
	}
}

extern HWND hSelDlg;

void PausedRedraw(void)
{
	if (bVidOkay && bRunPause && bDrvOkay && (hSelDlg == NULL)) { // Redraw the screen to show certain messages while paused. - dink
		INT16 *pBtemp = pBurnSoundOut;
		pBurnSoundOut = NULL;

		VidRedraw();
		VidPaint(0);

		pBurnSoundOut = pBtemp;
	}
}

struct t_hw_Struct {
	char system[80];
	UINT32 hw[8];
};

static t_hw_Struct scrn_gamehw_cfg[] = {
	{ "megadrive",	{ HARDWARE_SEGA_MEGADRIVE, 0 } },
	{ "pce",		{ HARDWARE_PCENGINE_PCENGINE, 0 } },
	{ "tg16",		{ HARDWARE_PCENGINE_TG16, 0 } },
	{ "sgx",		{ HARDWARE_PCENGINE_SGX, 0 } },
	{ "sg1000",		{ HARDWARE_SEGA_SG1000, 0 } },
	{ "coleco",		{ HARDWARE_COLECO, 0 } },
	{ "sms",		{ HARDWARE_SEGA_MASTER_SYSTEM, 0 } },
	{ "gamegear",	{ HARDWARE_SEGA_GAME_GEAR, 0 } },
	{ "msx",		{ HARDWARE_MSX, 0 } },
	{ "spectrum",	{ HARDWARE_SPECTRUM, 0 } },
	{ "nes",		{ HARDWARE_NES, 0 } },
	{ "fds",		{ HARDWARE_FDS, 0 } },
	{ "snes",		{ HARDWARE_SNES, 0 } },
	{ "gba",		{ HARDWARE_GBA, 0 } },
	{ "ngp",		{ HARDWARE_SNK_NGP, 0 } },
	{ "ngpc",		{ HARDWARE_SNK_NGP | 0x10000, 0 } },
	{ "channelf",	{ HARDWARE_CHANNELF, 0 } },
	{ "astrocade",	{ HARDWARE_ASTROHOME, 0 } },
	{ "atari2600",	{ HARDWARE_ATARI2600, 0 } },
	{ "32x",		{ HARDWARE_SEGA_32X, 0 } },
	{ "cps1",		{ HARDWARE_CAPCOM_CPS1, HARDWARE_CAPCOM_CPS1_QSOUND, HARDWARE_CAPCOM_CPS1_GENERIC, HARDWARE_CAPCOM_CPSCHANGER, 0 } },
	{ "cps2",		{ HARDWARE_CAPCOM_CPS2, 0 } },
	{ "cps3",		{ HARDWARE_CAPCOM_CPS3, 0 } },
	{ "pgm",		{ HARDWARE_IGS_PGM, 0 } },
	{ "pgm2",		{ HARDWARE_IGS_PGM2, 0 } },
	{ "neogeo",		{ HARDWARE_SNK_NEOGEO, HARDWARE_SNK_MVS, HARDWARE_SNK_DEDICATED_PCB, 0 } },
	{ "neogeocd",	{ HARDWARE_SNK_NEOCD, 0 } },
	{ "pcecd",		{ HARDWARE_PCENGINE_PCE_CD, 0 } },
	{ "segacd",		{ HARDWARE_SEGA_MEGACD, 0 } },
	{ "psx",		{ HARDWARE_SONY_PSX_CONSOLE, 0 } },
	{ "arcade",		{ ~0, 0 } }, // default, if not found above
	{ "\0", { 0 } } // end
};

static char *ScrnGetHWString(UINT32 nHWCode)
{
	UINT32 nHWOrig = nHWCode;
	nHWCode &= HARDWARE_PUBLIC_MASK;

	if (nHWOrig == HARDWARE_SNK_NGPC) {
		// _NGPC is not part of the public mask, (its the same as _NGP at this point)
		nHWCode = HARDWARE_SNK_NGP | 0x10000;
	}

	// See if nHWCode belongs to any systems in scrn_gamehw_cfg
	for (INT32 i = 0; scrn_gamehw_cfg[i].system[0] != '\0'; i++) {
		for (INT32 hw = 0; scrn_gamehw_cfg[i].hw[hw] != 0; hw++) {
			if (scrn_gamehw_cfg[i].hw[hw] == nHWCode || scrn_gamehw_cfg[i].hw[hw] == ~0)
			{
				return scrn_gamehw_cfg[i].system;
			}
		}
	}
	return NULL;
}

static void HandleBezelLoading(HWND hWnd, int cx, int cy)
{
	// handle bezel loading
	if (!bDrvOkay) {
		// clear cache
		hBezelBitmap = NULL;
		nBezelCacheX = 0;
		nBezelCacheY = 0;
		return;
	}
	// check cache
	if (hBezelBitmap && (nBezelCacheX == cx && nBezelCacheY == cy - nMenuHeight)) {
		// cached, nothing to do here
		return;
	}

	if (bDrvOkay && !(hScrnWnd == NULL || nVidFullscreen)) {
		char* pszName = BurnDrvGetTextA(DRV_NAME);
		char szName[MAX_PATH];

		sprintf(szName, "support/bezel/%s.png", pszName);

		FILE *fp = fopen(szName, "rb");

		if (!fp && BurnDrvGetTextA(DRV_PARENT)) {
			// File doesn't exist, so try parent name
			pszName = BurnDrvGetTextA(DRV_PARENT);
			sprintf(szName, "support/bezel/%s.png", pszName);
			fp = fopen(szName, "rb");
		}

		if (!fp) {
			// File doesn't exist, try to use system bezel
			szName[0] = 0;

			pszName = ScrnGetHWString(BurnDrvGetHardwareCode());

			if (pszName != NULL) {
				if (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
					sprintf(szName, "support/bezel/%s_v.png", pszName);
				} else {
					sprintf(szName, "support/bezel/%s.png", pszName);
				}
			}

			if (szName[0] != '\0') {
				fp = fopen(szName, "rb");
			}
		}

		bool bFromZip = false;
		size_t pngbufsize = 0;
		void *pngbuf = NULL;

		if (!fp) {
			char szImageName[MAX_PATH];
			char szZipName[MAX_PATH];
			//char *szAnsiPath = TCHARToANSI(szPath, NULL, 0);

			snprintf(szZipName, sizeof(szZipName), "support/bezel/bezel.zip");
			snprintf(szImageName, sizeof(szImageName), "bezel/%s.png", BurnDrvGetTextA(DRV_NAME));
			strcpy(szName, szImageName);

			bool bExists = unzip_file_exists(szZipName, szImageName);

			if (bExists == false && BurnDrvGetText(DRV_PARENT)) {
				// try parent
				snprintf(szImageName, sizeof(szImageName), "bezel/%s.png", BurnDrvGetTextA(DRV_PARENT));
				strcpy(szName, szImageName);
				bExists = unzip_file_exists(szZipName, szImageName);
			}
			if (bExists == false) {
				// File doesn't exist, try to use system bezel
				pszName = ScrnGetHWString(BurnDrvGetHardwareCode());

				if (pszName != NULL) {
					if (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
						snprintf(szImageName, sizeof(szImageName), "bezel/%s_v.png", pszName);
					} else {
						snprintf(szImageName, sizeof(szImageName), "bezel/%s.png", pszName);
					}
					strcpy(szName, szImageName);
				}
			}

			bFromZip = unzip(szZipName, szImageName, &pngbuf, &pngbufsize);
		}

		if (fp || bFromZip) {
			bprintf(0, _T("Loading bezel \"%S\"\n"), szName);
			if (fp) {
				hBezelBitmap = PNGLoadBitmap(hWnd, fp, cx, cy - nMenuHeight, 0);
			} else {
				hBezelBitmap = PNGLoadBitmapBuffer(hWnd, pngbuf, pngbufsize, cx, cy - nMenuHeight, 0);
				free(pngbuf);
				pngbuf = NULL;
				pngbufsize = 0;
			}
			nBezelCacheX = cx;
			nBezelCacheY = cy - nMenuHeight;
			if (fp) fclose(fp);
		}
	}
}
static void HandleBezelDraw(HWND hWnd)
{
	if (hBezelBitmap != NULL) {
		PAINTSTRUCT		ps;
		BITMAP			bitmap;

		HDC hdc = BeginPaint(hWnd, &ps);
		HDC hdcMem = CreateCompatibleDC(hdc);
		HGDIOBJ oldBitmap = SelectObject(hdcMem, hBezelBitmap);

		GetObject(hBezelBitmap, sizeof(bitmap), &bitmap);
		BitBlt(hdc, 0, nMenuHeight, bitmap.bmWidth, bitmap.bmHeight, hdcMem, 0, 0, SRCCOPY);

		SelectObject(hdcMem, oldBitmap);
		DeleteDC(hdcMem);

		EndPaint(hWnd, &ps);
		//bprintf(0, _T("we repaint the bitmap here\n"));
	}
}

static void OnPaint(HWND hWnd)
{
	if (hWnd == hScrnWnd)
	{
		VidPaint(1);

		if (bBackFromHibernation) {
			PausedRedraw(); // redraw game screen if paused and returning from hibernation - dink
			bBackFromHibernation = 0;
		}

		// draw menu, bezel
		if (!nVidFullscreen) {
			RedrawWindow(hRebar, NULL, NULL, RDW_FRAME /*| RDW_UPDATENOW*/ | RDW_ALLCHILDREN);
			HandleBezelDraw(hWnd);
		}
	}
}

static void OnClose(HWND)
{
#ifdef INCLUDE_AVI_RECORDING
	AviStop();
#endif
	PostQuitMessage(0);					// Quit the program if the window is closed
}

static void OnDestroy(HWND)
{
	VidExit();							// Stop using video with the Window
	hScrnWnd = NULL;					// Make sure handle is not used again
}

static void UpdatePreviousGameList()
{
	INT32 nRecentIdenticalTo = -1;
	TCHAR szDatFile[MAX_PATH] = { 0 };

	// check if this game is identical to any of the listed in the recent menu
	for (INT32 x = 0; x < SHOW_PREV_GAMES; x++) {
		if(!_tcscmp(BurnDrvGetText(DRV_NAME), szPrevGames[x])) {
			if (NULL != pDataRomDesc) {
				// Disables RomData games that are not in the RomData directory from being added to the list
				if (!FindZipNameFromDats(szAppRomdataPath, TCHARToANSI(szPrevGames[x], NULL, 0), szDatFile))
					return;
			}
			nRecentIdenticalTo = x;
		}
	}

	// create unshuffled (temp) list
	TCHAR szTmp[SHOW_PREV_GAMES][64];
	for (INT32 x = 0; x < SHOW_PREV_GAMES; x++) {
		_tcscpy(szTmp[x], szPrevGames[x]);
	}

	switch (nRecentIdenticalTo) {
		case -1:
			// game was not in recents list, add it to the top
			for (INT32 i = 1; i < SHOW_PREV_GAMES; i++) {
				_tcscpy(szPrevGames[i], szTmp[i - 1]);
			}
			_tcscpy(szPrevGames[0], BurnDrvGetText(DRV_NAME));
			break;
		default:
			// game was already in the recents list, move it to the top
			for (INT32 i = 0; i <= nRecentIdenticalTo; i++) {
				_tcscpy(szPrevGames[i], szTmp[(i + nRecentIdenticalTo) % (nRecentIdenticalTo + 1)]);
			}
			break;
	}

	szPrevGamesNeedsUpdate = true;
}

static bool bSramLoad = true; // always true, unless BurnerLoadDriver() is called from StartFromReset()

static void QuitGame()
{
	AudBlankSound();

	if (nVidFullscreen) {
		nVidFullscreen = 0;
		VidExit();
	}
	if (bDrvOkay) {
		StopReplay();
#ifdef INCLUDE_AVI_RECORDING
		AviStop();
#endif
		DrvExit();
		if (kNetGame) {
			kNetGame = 0;
			Kaillera_End_Game();
			DeActivateChat();
		}
		bCheatsAllowed = true;

		ScrnSize();
		ScrnTitle();
		MenuEnableItems();
		nBurnDrvActive = ~0U;

		POST_INITIALISE_MESSAGE;
	}
}

// cd systems are flagged as boardROM (bios), they are still launched (with a disc)
bool BurnerDrvIsCDSystem()
{
	const UINT32 nHardware = BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK;
	return (nHardware == HARDWARE_SNK_NEOCD || nHardware == HARDWARE_PCENGINE_PCE_CD || nHardware == HARDWARE_SEGA_MEGACD || nHardware == HARDWARE_SONY_PSX_CONSOLE);
}

static INT32 CDSystemGetDrvIndex(const TCHAR* pszDrvName)
{
	const UINT32 nOldDrvActive = nBurnDrvActive;
	INT32 nDrvIdx = BurnDrvGetIndex(_TtoA(pszDrvName));

	if (nDrvIdx >= 0) {
		nBurnDrvActive = nDrvIdx;
		if (!BurnerDrvIsCDSystem()) nDrvIdx = -1;
	}

	nBurnDrvActive = nOldDrvActive;
	return nDrvIdx;
}

// Compact driver loading module
int BurnerLoadDriver(TCHAR *pszDriverName)
{
	INT32 nDrvIdx = -1;
	bool bCurrentRD = (NULL != pDataRomDesc), bRDMode = false, bFinder = false;
	TCHAR szBackup[MAX_PATH] = { 0 }, szRDDatBackup[MAX_PATH] = { 0 };

	if (bCurrentRD) {
		_tcscpy(szBackup, szRomdataName);
		RomDataExit();
	}
	if ((bFinder = FindZipNameFromDats(szAppRomdataPath, _TtoA(pszDriverName), szRDDatBackup))) {
		if ((nDrvIdx = RomDataCheck(szRDDatBackup)) >= 0) {
			bRDMode = true;
		}
	}
	if (!bFinder || !bRDMode) {
		nDrvIdx = RomdataGetDrvIndex(pszDriverName);
	}
	if (nDrvIdx < 0)
		nDrvIdx = CDSystemGetDrvIndex(pszDriverName);
	if (nDrvIdx < 0)
		return -1;

	memset(szRomdataName, 0, sizeof(szRomdataName));
	if (bCurrentRD) {
		_tcscpy(szRomdataName, szBackup);
		RomDataInit();
	}

	QuitGame();

	if (bRDMode) {
		_tcscpy(szRomdataName, szRDDatBackup);
	}

	nDialogSelect = nOldDlgSelected = nBurnDrvActive = nDrvIdx;
	bLoading = 1;
	SplashDestroy(1);
	StopReplay();
	DrvInit(nDrvIdx, bSramLoad);	// Init the game driver
	MenuEnableItems();
	bAltPause = 0;
	AudSoundPlay();					// Restart sound
	bLoading = 0;
	UpdatePreviousGameList();
	if (bVidAutoSwitchFull) {
		nVidFullscreen = 1;
		POST_INITIALISE_MESSAGE;
	}

	return 0;
}

INT32 RomDataLoadDriver(const TCHAR* pszSelDat)
{
	bool bRDMode = (NULL != pDataRomDesc);
	TCHAR szBackup[MAX_PATH] = { 0 };

	if (bRDMode) {
		_tcscpy(szBackup, szRomdataName);
		RomDataExit();				// Before handling RomDataCheck, exit RDMode
	}

	INT32 nDrvIdx = -1;

	if ((nDrvIdx = RomDataCheck(pszSelDat)) < 0)
		return -1;
	if (bRDMode) {
		_tcscpy(szRomdataName, szBackup);
		RomDataInit();				// Restore state
	}

	QuitGame();						// Quit the game completely

	_tcscpy(szRomdataName, pszSelDat);

	nDialogSelect = nOldDlgSelected = nBurnDrvActive = nDrvIdx;
	bLoading  = 1;
	SplashDestroy(1);
	StopReplay();
	DrvInit(nDrvIdx, bSramLoad);	// Init the game driver
	MenuEnableItems();
	bAltPause = 0;
	AudSoundPlay();					// Restart sound
	bLoading  = 0;
	UpdatePreviousGameList();
	if (bVidAutoSwitchFull) {
		nVidFullscreen = 1;
		POST_INITIALISE_MESSAGE;
	}

	return 0;
}

static INT32 FileExists(const TCHAR* pszName)
{
	DWORD dwAttrib = GetFileAttributes(pszName);
	return (dwAttrib != INVALID_FILE_ATTRIBUTES &&
		!(dwAttrib & FILE_ATTRIBUTE_DIRECTORY));
}

static void QuickOpenExit()
{
	nQuickOpen = 0;
	memset(szAppQuickPath, 0, sizeof(szAppQuickPath));
}

static INT32 CDListGetPlatform(const TCHAR* pszPath)
{
	CDListResult Result;
	if (!CDListIdentify(pszPath, &Result))
		return CDLIST_PLATFORM_UNKNOWN;
	return Result.nPlatform;
}

static bool NgcdVerifyPath(const TCHAR* pszSelCue)
{
	if ((NULL == pszSelCue) || !FileExists(pszSelCue)) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_CD_IMAGE));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelCue);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	const TCHAR* pszExt = _tcsrchr(pszSelCue, _T('.'));
	if (NULL == pszExt || ((0 != _tcsicmp(_T(".cue"), pszExt)) && (0 != _tcsicmp(_T(".chd"), pszExt)) && (0 != _tcsicmp(_T(".ccd"), pszExt)))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_CD_IMAGE_FILE), pszSelCue);
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXTENSION), pszExt, _T(".cue, .chd"));
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	const TCHAR* p = pszSelCue + _tcslen(pszSelCue);
	while (p > pszSelCue) {
		if ((_T('/') == *p) || (_T('\\') == *p)) {
			TCHAR c = *(p - 1);
			if ((_T('/') == c) ||
				(_T('\\') == c)) {		// xxxx//ssss\\...
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_CD_IMAGE));
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelCue);
				FBAPopupDisplay(PUF_TYPE_ERROR);
				return false;
			}
		}
		p--;
	}

	return true;
}

static bool ArchiveSetQuickPath(const TCHAR* pszSelArc)
{
	if ((NULL == pszSelArc) || !FileExists(pszSelArc)) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("Zip / 7z:\n\n"));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelArc);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	const TCHAR* pszExt = _tcsrchr(pszSelArc, _T('.'));
	if (NULL == pszExt || ((0 != _tcsicmp(_T(".zip"), pszExt)) && (0 != _tcsicmp(_T(".7z"), pszExt)))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("Zip / 7z:\n\n"));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXTENSION), pszExt, _T(".zip / .7z"));
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	const TCHAR* p = pszSelArc + _tcslen(pszSelArc), * dir_end = NULL;
	INT32 nCount = 0;
	while (p > pszSelArc) {
		if ((_T('/') == *p) || (_T('\\') == *p)) {
			TCHAR c = *(p - 1);
			if ((_T('/') == c) ||
				(_T('\\') == c)) {		// xxxx//ssss\\...
				FBAPopupAddText(PUF_TEXT_DEFAULT, _T("Zip / 7z:\n\n"));
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelArc);
				FBAPopupDisplay(PUF_TYPE_ERROR);
				return false;
			}
			if (1 == ++nCount) {
				dir_end = p + 1;		// Intentionally add 1
			}
		}
		p--;
	}

	memset(szAppQuickPath, 0, sizeof(szAppQuickPath));
	_tcsncpy(szAppQuickPath, pszSelArc, dir_end - pszSelArc);

	return true;
}

INT32 BurnerQuickLoad(const INT32 nMode, const TCHAR* pszSelect)
{
	nQuickOpen = nMode;

	bool bRDMode = (NULL != pDataRomDesc);

	switch (nMode) {
		case 1:
			if (!RomDataSetQuickPath(pszSelect)) {
				QuickOpenExit();
				return -1;
			}
			break;

		case 3:
			if (!NgcdVerifyPath(pszSelect)) {
				return -1;
			}
			break;

		case 4:
			if (!ArchiveSetQuickPath(pszSelect)) {
				QuickOpenExit();
				return -1;
			}
			break;

		default:
			break;
	}

	TCHAR szBackup[MAX_PATH] = { 0 };

	if (bRDMode) {
		_tcscpy(szBackup, szRomdataName);
		RomDataExit();				// Before handling RomDataCheck, exit RDMode
	}

	INT32 nDrvIdx = -1;

	switch (nMode) {
		case 1:
			nDrvIdx = RomDataCheck(pszSelect);
			break;

		case 2:
			nDrvIdx = IpsGetDrvForQuickOpen(pszSelect);
			break;

		case 3: {
			INT32 nPlatform = CDListGetPlatform(pszSelect);
			const TCHAR* pszDrvName = NULL;
			switch (nPlatform) {
				case CDLIST_PLATFORM_NEOCD:
					pszDrvName = _T("neocdz");
					break;
				case CDLIST_PLATFORM_PCECD:
					pszDrvName = _T("pce_scdsys");
					break;
				case CDLIST_PLATFORM_SEGACD:
					pszDrvName = _T("md_segacd");
					break;
				case CDLIST_PLATFORM_PSX:
					pszDrvName = _T("psx");
					break;
				default:
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_CD_IMAGE_IDENTIFY), pszSelect);
					FBAPopupDisplay(PUF_TYPE_ERROR);
					return -1;
			}

			nDrvIdx = CDSystemGetDrvIndex(pszDrvName);
			break;
		}

		case 4:
			nDrvIdx = ArchiveNameFindDrv(pszSelect);

		default:
			break;
	}
	if (nDrvIdx < 0) {
		QuickOpenExit();
		return -1;
	}
	if (bRDMode) {
		_tcscpy(szRomdataName, szBackup);
		RomDataInit();				// Restore state
	}

/*
	This process may occur during gameplay.
	All of the above checks must be completed before resetting the game:
	[1] If the check fails, the current game will continue;
	[2] If the check passes, the game will quit completely (Enter a new game).
*/

	QuitGame();						// Quit the game completely

	switch (nMode) {
		case 1:
			_tcscpy(szRomdataName, pszSelect);
			break;

		case 2:
			bDoIpsPatch = true;
			IpsPatchInit();
			break;

		case 3:
			memset(CDEmuImage, 0, sizeof(CDEmuImage));
			_tcscpy(CDEmuImage, pszSelect);
			break;

		default:
			break;
	}

	nDialogSelect = nBurnDrvActive = nDrvIdx;
	bLoading = 1;
	SplashDestroy(1);
	StopReplay();
	DrvInit(nDrvIdx, bSramLoad);	// Init the game driver
	MenuEnableItems();
	bAltPause = 0;
	AudSoundPlay();					// Restart sound
	QuickOpenExit();				// No need to save variables anymore
	bLoading = 0;
	if (bVidAutoSwitchFull) {
		nVidFullscreen = 1;
		POST_INITIALISE_MESSAGE;
	}
	if (3 == nMode) {
		memset(CDEmuImage, 0, sizeof(CDEmuImage));
	}

	return 0;
}

int StartFromReset(TCHAR *szDriverName, bool bLoadSram)
{
	if (!bDrvOkay || (szDriverName && _tcscmp(szDriverName, BurnDrvGetText(DRV_NAME)))) {
		bSramLoad = bLoadSram;
		BurnerLoadDriver(szDriverName);
		bSramLoad = true;	// back to default
		return 1;
	}

	//if(nBurnDrvActive < 1) return 0;

	INT32 nOldDrvSelect = nBurnDrvActive;
	bool bRDMode = (NULL != pDataRomDesc);
	TCHAR szRDDatBackup[MAX_PATH] = { 0 };

	if (bRDMode) {
		_tcscpy(szRDDatBackup, szRomdataName);
	}

	DrvExit();
	bLoading = 1;

	if (bRDMode) {
		_tcscpy(szRomdataName, szRDDatBackup);
		nOldDrvSelect = BurnDrvGetIndex(RomdataGetDrvName());
	}

	nBurnDrvActive = nOldDrvSelect;
	nDialogSelect = nOldDlgSelected = nOldDrvSelect;
	SplashDestroy(1);
	StopReplay();

	DrvInit(nOldDrvSelect, bLoadSram);	// Init the game driver, load SRAM?
	MenuEnableItems();
	bAltPause = 0;
	AudSoundPlay();				// Restart sound
	bLoading = 0;
	UpdatePreviousGameList();
	if (bVidAutoSwitchFull) {
		nVidFullscreen = 1;
		POST_INITIALISE_MESSAGE;
	}
	return 1;
}

void scrnSSUndo() // called from the menu (shift+F8) and CheckSystemMacros() in run.cpp
{
	if (bDrvOkay) {
		TCHAR szString[256] = _T("state undo");
		TCHAR szStringFailed[256] = _T("state: nothing to undo");
		if (!StatedUNDO(nSavestateSlot)) {
			VidSNewShortMsg(szString);
		} else {
			VidSNewShortMsg(szStringFailed);
		}
		PausedRedraw();
	}
}

void ScrnInitLua() {
	if (UseDialogs()) {
		if (!LuaConsoleHWnd) {
			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
			LuaConsoleHWnd = CreateDialog(hAppInst, MAKEINTRESOURCE(IDD_LUA), NULL, (DLGPROC)DlgLuaScriptDialog);
		}
		else
		{
			SetForegroundWindow(LuaConsoleHWnd);
		}
	}
}

void ScrnExitLua() {
	if (LuaConsoleHWnd) {
		PostMessage(LuaConsoleHWnd, WM_CLOSE, 0, 0);

		LuaConsoleHWnd = NULL;
	}
}

static void OnCommand(HWND /*hDlg*/, int id, HWND /*hwndCtl*/, UINT codeNotify)
{
	//if(id >= ID_MDI_START_CHILD) {
	//	DefFrameProc(hwndCtl, hWndChildFrame, WM_COMMAND, wParam, lParam);
	//	return;
	//} else {
	//	HWND hWndCurrent = (HWND)SendMessage(hWndChildFrame, WM_MDIGETACTIVE,0,0);
	//	if(hWndCurrent) {
	//		SendMessage(hWndCurrent, WM_COMMAND, wParam, lParam);
	//		return;
	//	}
	//}

	if (bLoading) {
		return;
	}

	switch (id) {
		case MENU_LOAD: {
			int nGame;

			if(kNetGame || !UseDialogs() || bLoading) {
				break;
			}

			SplashDestroy(1);
			StopReplay();

#ifdef INCLUDE_AVI_RECORDING
			AviStop();
#endif

			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);

			bLoading = 1;
			AudSoundStop();						// Stop while the dialog is active or we're loading ROMs

			nGame = SelDialog(0, hScrnWnd);		// Bring up select dialog to pick a driver

			extern bool bDialogCancel;

			if (nGame >= 0 && bDialogCancel == false) {
#if 0
				DrvExit();						// Already present in DrvInit()
#endif
				DrvInit(nGame, true);			// Init the game driver
				MenuEnableItems();
				bAltPause = 0;
				AudSoundPlay();					// Restart sound
				bLoading = 0;
				UpdatePreviousGameList();
				if (bVidAutoSwitchFull) {
					nVidFullscreen = 1;
					POST_INITIALISE_MESSAGE;
				}

				POST_INITIALISE_MESSAGE;
				break;
			} else {
				GameInpCheckMouse();
				AudSoundPlay();					// Restart sound
				bLoading = 0;
				break;
			}
		}

		case MENU_LOAD_ROMDATA:
		case MENU_LOAD_IPSPATCH:
		case MENU_LOAD_CDIMAGE:
		case MENU_LOAD_ARCHIVE: {
			nQuickOpen = id - MENU_LOAD_ROMDATA + 1;

			const TCHAR* pszFilter = _T(" (*.dat)\0*.dat\0\0");
			INT32 nStringID = 0, nStrLen = 16;

			switch (nQuickOpen) {
				case 1:
					nStringID = IDS_DISK_FILE_ROMDATA;
					break;

				case 2:
					nStringID = IDS_DISK_FILE_IPSPATCH;
					break;

				case 3:
					pszFilter = _T(" (*.cue,*.chd)\0*.cue;*.chd\0\0");
					nStringID = IDS_DISK_FILE_CDIMAGE;
					nStrLen   = 39;
					break;

				case 4:
					pszFilter = _T(" (*.zip;*7z)\0*.zip;*7z\0\0");
					nStringID = IDS_DISK_FILE_ARCHIVE;
					nStrLen   = 24;
					break;

				default:
					break;
			}

			TCHAR szFilter[150] = { 0 };

			_stprintf(szFilter, FBALoadStringEx(hAppInst, nStringID, true), _T("FBNeo"));
			memcpy(szFilter + _tcslen(szFilter), pszFilter, nStrLen * sizeof(TCHAR));

			// '/' will result in a FNERR_INVALIDFILENAME error
			TCHAR szSelect[MAX_PATH] = { 0 };

			memset(&ofn, 0, sizeof(OPENFILENAME));
			ofn.lStructSize     = sizeof(OPENFILENAME);
			ofn.hwndOwner       = hScrnWnd;
			ofn.lpstrFilter     = szFilter;
			ofn.lpstrFile       = StrReplace(szSelect, _T('/'), _T('\\'));
			ofn.nMaxFile        = sizeof(szSelect) / sizeof(TCHAR);
			ofn.lpstrInitialDir = _T(".");
			ofn.Flags           = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;

			if (!GetOpenFileName(&ofn))
				break;

			BurnerQuickLoad(nQuickOpen, szSelect);
			break;
		}

		case MENU_ROMDATA_MANAGER: {
			RomDataManagerInit();
			break;
		}

		case MENU_PREVIOUSGAMES1:
		case MENU_PREVIOUSGAMES2:
		case MENU_PREVIOUSGAMES3:
		case MENU_PREVIOUSGAMES4:
		case MENU_PREVIOUSGAMES5:
		case MENU_PREVIOUSGAMES6:
		case MENU_PREVIOUSGAMES7:
		case MENU_PREVIOUSGAMES8:
		case MENU_PREVIOUSGAMES9:
		case MENU_PREVIOUSGAMES10: {
			BurnerLoadDriver(szPrevGames[id - MENU_PREVIOUSGAMES1]);
			break;
		}

		case MENU_START_NEOGEO_MVS: {
			BurnerLoadDriver(_T("neogeo"));
			break;
		}

		case MENU_START_NEOGEO_CD: {
			BurnerLoadDriver(_T("neocdz"));
			break;
		}

		case MENU_LOAD_NEOCD: {
			AudBlankSound();
			if (UseDialogs()) {
				NeoCDList_Init();
			}
			break;
		}

		case MENU_CD_CHANGE_DISC:
			if (bDrvOkay && CDEmuIsTraySupported() && !is_netgame_or_recording()) {
				AudBlankSound();
				CDChangeDiscMenu();
			}
			break;

		case MENU_CDIMAGE: {
			nCDEmuSelect = 0;
			TCHAR szFilter[100] = { 0 };
			_stprintf(szFilter, _T("%s"), FBALoadStringEx(hAppInst, IDS_CD_SELECT_FILTER, true));
			static const TCHAR szPattern[] = _T(" (*.cue,*.chd)\0*.cue;*.chd\0");
			memcpy(szFilter + _tcslen(szFilter), szPattern, sizeof(szPattern));
			TCHAR szTitle[100] = { 0 };
			_stprintf(szTitle, _T("%s"), FBALoadStringEx(hAppInst, IDS_CD_SELECT_IMAGE_TITLE, true));
			if (UseDialogs() && !bDrvOkay) {
				memset(&ofn, 0, sizeof(ofn));
				ofn.lStructSize = sizeof(ofn);
				ofn.hwndOwner = hScrnWnd;
				ofn.lpstrFile = StrReplace(CDEmuImage, _T('/'), _T('\\'));
				ofn.nMaxFile = MAX_PATH;
				ofn.lpstrTitle = szTitle;
				ofn.lpstrFilter = szFilter;
				ofn.lpstrInitialDir = szNeoCDGamesDir;
				ofn.Flags = OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
				ofn.lpstrDefExt = _T("cue");

				GetOpenFileName(&ofn);
			}
			break;
		}

		case MENU_STARTNET:
			if (bKailleraServerDialogActive) {
				// Kaillera server dialog already open!
				break;
			}
			if (Init_Network()) {
				MessageBox(hScrnWnd, FBALoadStringEx(hAppInst, IDS_ERR_NO_NETPLAYDLL, true), FBALoadStringEx(hAppInst, IDS_ERR_ERROR, true), MB_OK);
				break;
			}
#ifdef BUILD_A68K
			if (bBurnUseASMCPUEmulation) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, _T("Please uncheck \"Misc -> Options -> Use Assembly MC68000 Core\" before starting a netgame!"));
				FBAPopupDisplay(PUF_TYPE_ERROR);
				break;
			}
#endif
			if (!kNetGame) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				SplashDestroy(1);
				StopReplay();
#ifdef INCLUDE_AVI_RECORDING
				AviStop();
#endif
				DrvExit();
				DoNetGame();
				MenuEnableItems();
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
			}
			break;

		case MENU_STARTREPLAY:
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudSoundStop();
				SplashDestroy(1);
				StopReplay();
				StartReplay();
				GameInpCheckMouse();
				AudSoundPlay();
			}
			break;
		case MENU_STARTRECORD:
			if (UseDialogs() && nReplayStatus != 1) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				StopReplay();
				StartRecord();
				GameInpCheckMouse();
			}
			break;
		case MENU_STOPREPLAY:
			StopReplay();
			SetPauseMode(1);
			break;

		case ID_LUA_OPEN:
			ScrnInitLua();
			MenuEnableItems();
			break;
		case ID_LUA_CLOSE_ALL:
			ScrnExitLua();
			MenuEnableItems();
			break;

#ifdef INCLUDE_AVI_RECORDING
		case MENU_AVISTART:
			if (AviStart()) {
				AviStop();
			} else {
				VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_REC_AVI, true), 0x0000FF);
			}
			break;
		case MENU_AVISTOP:
			AviStop();
			VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_STOP_AVI, true), 0xFF3F3F);
			break;
#endif

		case MENU_QUIT:
			QuitGame();
			break;

		case MENU_EXIT:
			StopReplay();
#ifdef INCLUDE_AVI_RECORDING
			AviStop();
#endif
			if (kNetGame) {
				kNetGame = 0;
				Kaillera_End_Game();
				DeActivateChat();
			}
			PostQuitMessage(0);
			return;

		case MENU_PAUSE:
			if (bDrvOkay && !kNetGame) {
				SetPauseMode(!bRunPause);
			} else {
				SetPauseMode(0);
			}

			break;

		case MENU_RESET:
			if (bRunPause)
				SetPauseMode(0);

			bResetDrv = true;
			break;

		case MENU_INPUT:
			AudBlankSound();
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, false);
				InpdCreate();
			}
			break;

		case MENU_INPUT_REDETECT:
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_INPUT_MACROS:
			if (bDrvOkay && UseDialogs()) {
				MacroRecDlgCreate();
			}
			break;

		case MENU_INPUT_MACRO_RECORD:
			if (bDrvOkay) {
				MacroRecToggleRecord();
			}
			break;

		case MENU_HOTKEYS:
			AudBlankSound();
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				HotkeysCreate();
				GameInpCheckMouse();
			}
			break;

		case MENU_INPUT_RUMBLE:
			bInputRumble = !bInputRumble;
			if (!bInputRumble) {
				InputStopRumble();
			}
			break;

		case MENU_INP_PLUGIN_1:
			InputSelect(0);
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_INP_PLUGIN_2:
			InputSelect(1);
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_DIPSW:
			AudBlankSound();
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				InpDIPSWCreate();
			}
			break;

		case MENU_SETCPUCLOCK:
			AudBlankSound();
			CPUClockDialog();
			MenuEnableItems();
			GameInpCheckMouse();
			break;
		case MENU_RESETCPUCLOCK:
			nBurnCPUSpeedAdjust = 0x0100;
			MenuEnableItems();
			break;

		case MENU_MEMCARD_CREATE:
			if (bDrvOkay && UseDialogs() && !kNetGame && HasMemCard()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				MemCardEject();
				MemCardCreate();
				MemCardInsert();
				GameInpCheckMouse();
			}
			break;
		case MENU_MEMCARD_SELECT:
			if (bDrvOkay && UseDialogs() && !kNetGame && HasMemCard()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				MemCardEject();
				MemCardSelect();
				MemCardInsert();
				GameInpCheckMouse();
			}
			break;
		case MENU_MEMCARD_INSERT:
			if (!kNetGame && HasMemCard()) {
				MemCardInsert();
			}
			break;
		case MENU_MEMCARD_EJECT:
			if (!kNetGame && HasMemCard()) {
				MemCardEject();
			}
			break;

		case MENU_MEMCARD_TOGGLE:
			if (bDrvOkay && !kNetGame && HasMemCard()) {
				MemCardToggle();
			}
			break;

		case MENU_ARTWORK_RESET:
			if (bDrvOkay && BurnArtworkResetSettings()) {
				POST_INITIALISE_MESSAGE;
			}
			break;

		case MENU_ARTWORK_ENABLE:
			if (bDrvOkay) {
				if (BurnArtworkSetEnable(!bBurnArtworkEnable)) {
					POST_INITIALISE_MESSAGE;
				}
			} else {
				bBurnArtworkEnable = !bBurnArtworkEnable;
			}
			break;

		// PGM2 per-slot card operations (IDs 10040..10055)
		default:
			if (id >= MENU_SOUNDTRACK && id < MENU_SOUNDTRACK + 64) {
				if (bDrvOkay && !BurnSoundtrackSelect(id - MENU_SOUNDTRACK)) {
					VidSNewShortMsg(_T("Soundtrack changes at the next reset"));
				}
				break;
			}
			if (id >= MENU_SOUNDTRACK_VOLUME && id < MENU_SOUNDTRACK_VOLUME + 4) {
				if (bDrvOkay) BurnSoundtrackSetVolume(75 + 25 * (id - MENU_SOUNDTRACK_VOLUME));
				break;
			}

			// Artwork views / parts (the artwork's size can change: re-initialise like a window size change)
			if (id >= MENU_ARTWORK_VIEW && id < MENU_ARTWORK_VIEW + 32) {
				if (bDrvOkay && BurnArtworkSetView(id - MENU_ARTWORK_VIEW)) {
					POST_INITIALISE_MESSAGE;
				}
				break;
			}
			if (id >= MENU_ARTWORK_TOGGLE && id < MENU_ARTWORK_TOGGLE + 32) {
				int n = id - MENU_ARTWORK_TOGGLE;
				if (bDrvOkay && BurnArtworkSetToggle(n, !BurnArtworkGetToggle(n))) {
					POST_INITIALISE_MESSAGE;
				}
				break;
			}
			// Artwork defaults / size: global settings, redo the running game's artwork with them
			if ((id >= MENU_ARTWORK_DEF && id < MENU_ARTWORK_DEF + 5) || (id >= MENU_ARTWORK_DEFVIEW && id < MENU_ARTWORK_DEFVIEW + 8) ||
				(id >= MENU_ARTWORK_SCALE && id < MENU_ARTWORK_SCALE + 6) || (id >= MENU_ARTWORK_MAXH && id < MENU_ARTWORK_MAXH + 5)) {
				if (id >= MENU_ARTWORK_DEF && id < MENU_ARTWORK_DEF + 5) {
					nBurnArtworkDefaults ^= 1 << (id - MENU_ARTWORK_DEF);
				} else if (id >= MENU_ARTWORK_DEFVIEW && id < MENU_ARTWORK_DEFVIEW + 8) {
					nBurnArtworkView = id - MENU_ARTWORK_DEFVIEW;
				} else if (id >= MENU_ARTWORK_SCALE && id < MENU_ARTWORK_SCALE + 6) {
					int n = id - MENU_ARTWORK_SCALE;
					nBurnArtworkScale = (n == 0) ? -1 : ((n == 5) ? 0 : n);
				} else {
					const int nHeights[5] = { 720, 1080, 1440, 2160, 4320 };
					nBurnArtworkMaxHeight = nHeights[id - MENU_ARTWORK_MAXH];
				}
				if (bDrvOkay && BurnArtworkRefresh()) {
					POST_INITIALISE_MESSAGE;
				}
				break;
			}
#ifdef BUILD_PGM2
			if (id >= MENU_MEMCARD_PGM2_BASE && id < MENU_MEMCARD_PGM2_BASE + 16) {
				int slot = (id - MENU_MEMCARD_PGM2_BASE) / 4;
				int action = (id - MENU_MEMCARD_PGM2_BASE) % 4;
				if (bDrvOkay && !kNetGame && IsPGM2WithCards() && slot < Pgm2MaxCardSlots) {
					switch (action) {
					case 0: // Create
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						AudBlankSound();
						MemCardEjectPGM2Slot(slot);
						MemCardCreatePGM2Slot(slot);
						MemCardInsertPGM2Slot(slot);
						GameInpCheckMouse();
						break;
					case 1: // Select
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						AudBlankSound();
						MemCardEjectPGM2Slot(slot);
						MemCardSelectPGM2Slot(slot);
						MemCardInsertPGM2Slot(slot);
						GameInpCheckMouse();
						break;
					case 2: // Insert
						MemCardInsertPGM2Slot(slot);
						break;
					case 3: // Eject
						MemCardEjectPGM2Slot(slot);
						break;
					}
				}
			}
#endif
			break;

		case MENU_STATE_LOAD_DIALOG:
			if (UseDialogs() && !kNetGame) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudSoundStop();
				SplashDestroy(1);
				StatedLoad(0);
				GameInpCheckMouse();
				AudSoundPlay();
			}
			break;
		case MENU_STATE_SAVE_DIALOG:
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				StatedSave(0);
				GameInpCheckMouse();
			}
			return;
		case MENU_STATE_PREVSLOT: {
			TCHAR szString[256];

			nSavestateSlot--;
			if (nSavestateSlot < 1) {
				nSavestateSlot = 1;
			}
			_sntprintf(szString, 256, FBALoadStringEx(hAppInst, IDS_STATE_ACTIVESLOT, true), nSavestateSlot);
			VidSNewShortMsg(szString);
			PausedRedraw();
			break;
		}
		case MENU_STATE_NEXTSLOT: {
			TCHAR szString[256];

			nSavestateSlot++;
			if (nSavestateSlot > 8) {
				nSavestateSlot = 8;
			}
			_sntprintf(szString, 256, FBALoadStringEx(hAppInst, IDS_STATE_ACTIVESLOT, true), nSavestateSlot);
			VidSNewShortMsg(szString);
			PausedRedraw();
			break;
		}
		case MENU_STATE_UNDO:
			scrnSSUndo();
			break;
		case MENU_STATE_LOAD_SLOT:
			if (bDrvOkay && !kNetGame) {
				if (StatedLoad(nSavestateSlot) == 0) {
					VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_STATE_LOADED, true), 0, 40);
				} else {
					VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_STATE_LOAD_ERROR, true), 0xFF3F3F);
				}
				PausedRedraw();
			}
			break;
		case MENU_STATE_SAVE_SLOT:
			if (bDrvOkay) {
				if (StatedSave(nSavestateSlot) == 0) {
					VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_STATE_SAVED, true), 0, 40);
				} else {
					VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_STATE_SAVE_ERROR, true), 0xFF3F3F);
					SetPauseMode(1);
				}
				PausedRedraw();
			}
			break;

		case MENU_ALLRAM:
			bDrvSaveAll = !bDrvSaveAll;
			break;

		case MENU_INTSCALE:
			bVidCorrectAspect = 1;
			bVidIntegerScale = 1;
			bVidFullStretch = 0;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_NOSTRETCH:
			bVidCorrectAspect = 0;
			bVidFullStretch = 0;
			bVidIntegerScale = 0;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_STRETCH:
			bVidFullStretch = true;
			bVidCorrectAspect = 0;
			bVidIntegerScale = 0;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_ASPECT:
			bVidCorrectAspect = true;
			bVidFullStretch = 0;
			bVidIntegerScale = 0;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_TRIPLE:
			bVidTripleBuffer = !bVidTripleBuffer;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_WINFS:
			bVidDX9WinFullscreen = !bVidDX9WinFullscreen;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_DWMFIX:
			bVidDWMSync = !bVidDWMSync;
			if (bVidDWMSync && bVidVSync)
				bVidVSync = 0;
			if (bVidDWMSync)
				bVidVRR = 0;

			POST_INITIALISE_MESSAGE;
			break;

		case MENU_BLITTER_1:
			VidSelect(0);
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_BLITTER_2:
			VidSelect(1);
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_BLITTER_3:
			VidSelect(2);
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_BLITTER_4:
			VidSelect(3);
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_BLITTER_5:
			VidSelect(4);
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_BLITTER_6:
			VidSelect(5);
			POST_INITIALISE_MESSAGE;
			break;
#if 0
		case MENU_BLITTER_7:
			VidSelect(6);
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_BLITTER_8:
			VidSelect(7);
			POST_INITIALISE_MESSAGE;
			break;
#endif

		case MENU_RES_ARCADE:
			bVidArcaderesHor = !bVidArcaderesHor;
			nScreenSizeHor = 0;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
			}
			break;

		case MENU_SINGLESIZESCREEN:
			nScreenSizeHor = 1;
			bVidArcaderesHor = false;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
			}
			break;
		case MENU_DOUBLESIZESCREEN:
			nScreenSizeHor = 2;
			bVidArcaderesHor = false;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
			}
			break;
		case MENU_TRIPLESIZESCREEN:
			nScreenSizeHor = 3;
			bVidArcaderesHor = false;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
			}
			break;
		case MENU_QUADSIZESCREEN:
			nScreenSizeHor = 4;
			bVidArcaderesHor = false;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
			}
			break;

		case MENU_RES_1:
			nVidHorWidth = VidPreset[0].nWidth;
			nVidHorHeight = VidPreset[0].nHeight;
			bVidArcaderesHor = false;
			nScreenSizeHor = 0;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
				nVidWidth	= nVidHorWidth;
				nVidHeight	= nVidHorHeight;
			}
			break;
		case MENU_RES_2:
			nVidHorWidth = VidPreset[1].nWidth;
			nVidHorHeight = VidPreset[1].nHeight;
			bVidArcaderesHor = false;
			nScreenSizeHor = 0;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
				nVidWidth	= nVidHorWidth;
				nVidHeight	= nVidHorHeight;
			}
			break;
		case MENU_RES_3:
			nVidHorWidth = VidPreset[2].nWidth;
			nVidHorHeight = VidPreset[2].nHeight;
			bVidArcaderesHor = false;
			nScreenSizeHor = 0;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
				nVidWidth	= nVidHorWidth;
				nVidHeight	= nVidHorHeight;
			}
			break;
		case MENU_RES_4:
			nVidHorWidth = VidPreset[3].nWidth;
			nVidHorHeight = VidPreset[3].nHeight;
			bVidArcaderesHor = false;
			nScreenSizeHor = 0;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
				nVidWidth	= nVidHorWidth;
				nVidHeight	= nVidHorHeight;
			}
			break;


		case MENU_RES_OTHER:
			bVidArcaderesHor = false;
			nScreenSizeHor = 0;
			if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeHor;
				bVidArcaderes = bVidArcaderesHor;
			}
			AudBlankSound();
			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
			ResCreate(HORIZONTAL_ORIENTED_RES);
			GameInpCheckMouse();
			break;

		case MENU_FULLSCREEN_MONITOR:
			if (UseDialogs()) {
				AudBlankSound();
				ChooseMonitorCreate();
				GameInpCheckMouse();
			}
			break;

		// Vertical
		case MENU_RES_ARCADE_VERTICAL:
			bVidArcaderesVer = !bVidArcaderesVer;
			nScreenSizeVer = 0;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
			}
			break;

		case MENU_SINGLESIZESCREEN_VERTICAL:
			nScreenSizeVer = 1;
			bVidArcaderesVer = false;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
			}
			break;
		case MENU_DOUBLESIZESCREEN_VERTICAL:
			nScreenSizeVer = 2;
			bVidArcaderesVer = false;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
			}
			break;
		case MENU_TRIPLESIZESCREEN_VERTICAL:
			nScreenSizeVer = 3;
			bVidArcaderesVer = false;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
			}
			break;
		case MENU_QUADSIZESCREEN_VERTICAL:
			nScreenSizeVer = 4;
			bVidArcaderesVer = false;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
			}
			break;

		case MENU_RES_1_VERTICAL:
			nVidVerWidth = VidPresetVer[0].nWidth;
			nVidVerHeight = VidPresetVer[0].nHeight;
			bVidArcaderesVer = false;
			nScreenSizeVer = 0;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
				nVidWidth	= nVidVerWidth;
				nVidHeight	= nVidVerHeight;
			}
			break;
		case MENU_RES_2_VERTICAL:
			nVidVerWidth = VidPresetVer[1].nWidth;
			nVidVerHeight = VidPresetVer[1].nHeight;
			bVidArcaderesVer = false;
			nScreenSizeVer = 0;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
				nVidWidth	= nVidVerWidth;
				nVidHeight	= nVidVerHeight;
			}
			break;
		case MENU_RES_3_VERTICAL:
			nVidVerWidth = VidPresetVer[2].nWidth;
			nVidVerHeight = VidPresetVer[2].nHeight;
			bVidArcaderesVer = false;
			nScreenSizeVer = 0;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
				nVidWidth	= nVidVerWidth;
				nVidHeight	= nVidVerHeight;
			}
			break;
		case MENU_RES_4_VERTICAL:
			nVidVerWidth = VidPresetVer[3].nWidth;
			nVidVerHeight = VidPresetVer[3].nHeight;
			bVidArcaderesVer = false;
			nScreenSizeVer = 0;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
				nVidWidth	= nVidVerWidth;
				nVidHeight	= nVidVerHeight;
			}
			break;

		case MENU_RES_OTHER_VERTICAL:
			bVidArcaderesVer = false;
			nScreenSizeVer = 0;
			if ((bDrvOkay) && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
				nScreenSize = nScreenSizeVer;
				bVidArcaderes = bVidArcaderesVer;
			}
			AudBlankSound();
			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
			ResCreate(VERTICAL_ORIENTED_RES);
			GameInpCheckMouse();
			break;

		case MENU_16:
			nVidDepth = 16;
			break;

		case MENU_24:
			nVidDepth = 24;
			break;

		case MENU_32:
			nVidDepth = 32;
			break;

		case MENU_GAMMA_DO:
			bDoGamma = !bDoGamma;
			if (bDrvOkay) {
				if (nVidSelect == 1) {
					VidInit();
				}
				SetBurnHighCol(nVidImageDepth);
				if (bRunPause) {
					VidRedraw();
				}
			}
			break;

		case MENU_GAMMA_DARKER:
			nGamma = 1.25;
			ComputeGammaLUT();
			bDoGamma = 1;
			if (bDrvOkay) {
				if (nVidSelect == 1) {
					VidInit();
				}
				SetBurnHighCol(nVidImageDepth);
				if (bRunPause) {
					VidRedraw();
				}
			}
			break;

		case MENU_GAMMA_LIGHTER:
			nGamma = 0.80;
			ComputeGammaLUT();
			bDoGamma = 1;
			if (bDrvOkay) {
				if (nVidSelect == 1) {
					VidInit();
				}
				SetBurnHighCol(nVidImageDepth);
				if (bRunPause) {
					VidRedraw();
				}
			}
			break;

		case MENU_DX9_ALT_HARD_FX_SETTINGS: {
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				HardFXShaderSettingsDialog();
				GameInpCheckMouse(); //? dink?
			}
			break;
		}

		// Direct3D 11 blitter shaders
		case MENU_D3D11_SHADER_LOAD: {
			if (UseDialogs()) {
				TCHAR szFile[MAX_PATH] = _T("");
				TCHAR szDir[MAX_PATH] = _T("");

				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();

				// start in the folder of the current shader, or support/shaders
				if (szVidD3D11Shader[0]) {
					_tcsncpy(szDir, szVidD3D11Shader, MAX_PATH - 1);
					TCHAR* p = _tcsrchr(szDir, _T('\\'));
					TCHAR* q = _tcsrchr(szDir, _T('/'));
					if (q > p) p = q;
					if (p) *p = 0; else szDir[0] = 0;
				}
				if (szDir[0] == 0) {
					GetCurrentDirectory(MAX_PATH, szDir);
					_tcsncat(szDir, _T("\\support\\shaders"), MAX_PATH - 1 - _tcslen(szDir));
				}

				memset(&ofn, 0, sizeof(ofn));
				ofn.lStructSize = sizeof(ofn);
				ofn.hwndOwner = hScrnWnd;
				ofn.lpstrFilter = _T("Shaders and presets (*.cgp, *.cg, *.hlsl, *.fx)\0*.cgp;*.cg;*.hlsl;*.fx\0Cg presets (*.cgp)\0*.cgp\0All files (*.*)\0*.*\0\0");
				ofn.lpstrFile = szFile;
				ofn.nMaxFile = MAX_PATH;
				ofn.lpstrInitialDir = szDir;
				ofn.lpstrTitle = _T("Load shader");
				ofn.Flags = OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

				if (GetOpenFileName(&ofn)) {
					VidD3D11SetShader(szFile);
				}

				GameInpCheckMouse();
			}
			break;
		}

		case MENU_D3D11_SHADER_NONE:
			VidD3D11SetShader(_T(""));
			break;

		case MENU_D3D11_SHADER_PARAMS: {
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				D3D11ShaderParamsDialog(hScrnWnd);
				GameInpCheckMouse();
			}
			break;
		}

		case MENU_D3D11_SHADER_MRU_CLEAR:
			for (int i = 0; i < D3D11_SHADER_MRU_SIZE; i++) {
				szVidD3D11ShaderMRU[i][0] = 0;
			}
			break;

		case MENU_D3D11_SHADER_MRU + 0:
		case MENU_D3D11_SHADER_MRU + 1:
		case MENU_D3D11_SHADER_MRU + 2:
		case MENU_D3D11_SHADER_MRU + 3:
		case MENU_D3D11_SHADER_MRU + 4:
		case MENU_D3D11_SHADER_MRU + 5:
		case MENU_D3D11_SHADER_MRU + 6:
		case MENU_D3D11_SHADER_MRU + 7: {
			int n = id - MENU_D3D11_SHADER_MRU;
			if (n < D3D11_SHADER_MRU_SIZE && szVidD3D11ShaderMRU[n][0]) {
				TCHAR szPath[MAX_PATH];
				_tcscpy(szPath, szVidD3D11ShaderMRU[n]);
				VidD3D11SetShader(szPath);
			}
			break;
		}

		case MENU_GAMMA_OTHER: {
			if (UseDialogs()) {
				double nOldGamma = nGamma;
				INT32 bOldDoGamma = bDoGamma;
				bDoGamma = 1;
				if (bDrvOkay) {
					if (nVidSelect == 1) {
						VidInit();
					}
					SetBurnHighCol(nVidImageDepth);
				}
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				if (GammaDialog() != 1) {
					nGamma = nOldGamma;
					bDoGamma = bOldDoGamma;
					ComputeGammaLUT();
					if (nVidSelect == 1) {
						VidInit();
					}
					SetBurnHighCol(nVidImageDepth);
				} else if (nGamma > 0.999 && nGamma < 1.001) {
					nGamma = nOldGamma;
					bDoGamma = 0;
					if (nVidSelect == 1) {
						VidInit();
					}
					SetBurnHighCol(nVidImageDepth);
				} else {
					bDoGamma = 1;
					ComputeGammaLUT();
				}
				if (bDrvOkay) {
					VidRecalcPal();
				}
				GameInpCheckMouse();
			}
			break;
		}

		case MENU_GAMMA_USE_HARDWARE:
			bVidUseHardwareGamma = 1;
			bHardwareGammaOnly = 0;
			if (bDrvOkay) {
				if (nVidSelect == 1) {
					VidInit();
				}
				SetBurnHighCol(nVidImageDepth);
				VidRecalcPal();
				if (bRunPause) {
					VidRedraw();
				}
			}
			break;
		case MENU_GAMMA_HARDWARE_ONLY:
			bVidUseHardwareGamma = 1;
			bHardwareGammaOnly = 1;
			if (bDrvOkay) {
				if (nVidSelect == 1) {
					VidInit();
				}
				SetBurnHighCol(nVidImageDepth);
				VidRecalcPal();
				if (bRunPause) {
					VidRedraw();
				}
			}
			break;
		case MENU_GAMMA_SOFTWARE_ONLY:
			bVidUseHardwareGamma = 0;
			bHardwareGammaOnly = 0;
			if (bDrvOkay) {
				if (nVidSelect == 1) {
					VidInit();
				}
				SetBurnHighCol(nVidImageDepth);
				VidRecalcPal();
				if (bRunPause) {
					VidRedraw();
				}
			}
			break;

		case MENU_FULL:
			if (bDrvOkay || nVidFullscreen) {
				nVidFullscreen = !nVidFullscreen;
				POST_INITIALISE_MESSAGE;
			}
			return;

		case MENU_AUTOSWITCHFULL:
			bVidAutoSwitchFull = !bVidAutoSwitchFull;
			break;

		case MENU_BASIC_MEMAUTO:
		case MENU_SOFTFX_MEMAUTO:
			nVidTransferMethod = -1;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_BASIC_VIDEOMEM:
		case MENU_SOFTFX_VIDEOMEM:
			nVidTransferMethod = 0;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_BASIC_SYSMEM:
		case MENU_SOFTFX_SYSMEM:
			nVidTransferMethod = 1;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_AUTOSIZE:
			if (nWindowSize != 0) {
				nWindowSize = 0;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_SINGLESIZEWINDOW:
			if (nWindowSize != 1) {
				nWindowSize = 1;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_DOUBLESIZEWINDOW:
			if (nWindowSize != 2) {
				nWindowSize = 2;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_TRIPLESIZEWINDOW:
			if (nWindowSize != 3) {
				nWindowSize = 3;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_QUADSIZEWINDOW:
			if (nWindowSize != 4) {
				nWindowSize = 4;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_MAXIMUMSIZEWINDOW:
			if (nWindowSize <= 4) {
				nWindowSize = 9999;
				POST_INITIALISE_MESSAGE;
			}
			break;

		case MENU_MONITORAUTOCHECK:
			bMonitorAutoCheck = !bMonitorAutoCheck;
			if (bMonitorAutoCheck) MonitorAutoCheck();
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_ASPECTNORMAL:
			bMonitorAutoCheck = false; nVidScrnAspectX = 4; nVidScrnAspectY = 3;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTLCD:
			bMonitorAutoCheck = false; nVidScrnAspectX = 5; nVidScrnAspectY = 4;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTWIDE:
			bMonitorAutoCheck = false; nVidScrnAspectX = 16; nVidScrnAspectY = 9;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTWIDELCD:
			bMonitorAutoCheck = false; nVidScrnAspectX = 16; nVidScrnAspectY = 10;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTNORMALVERL:
			bMonitorAutoCheck = false; nVidVerScrnAspectX = 4; nVidVerScrnAspectY = 3;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTLCDVERL:
			bMonitorAutoCheck = false; nVidVerScrnAspectX = 5; nVidVerScrnAspectY = 4;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTWIDEVERL:
			bMonitorAutoCheck = false; nVidVerScrnAspectX = 16; nVidVerScrnAspectY = 9;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTWIDELCDVERL:
			bMonitorAutoCheck = false; nVidVerScrnAspectX = 16; nVidVerScrnAspectY = 10;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTNORMALVERP:
			bMonitorAutoCheck = false; nVidVerScrnAspectX = 3; nVidVerScrnAspectY = 4;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTLCDVERP:
			bMonitorAutoCheck = false; nVidVerScrnAspectX = 4; nVidVerScrnAspectY = 5;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTWIDEVERP:
			bMonitorAutoCheck = false; nVidVerScrnAspectX = 9; nVidVerScrnAspectY = 16;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_ASPECTWIDELCDVERP:
			bMonitorAutoCheck = false; nVidVerScrnAspectX = 10; nVidVerScrnAspectY = 16;
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_MONITORMIRRORVERT:
			nVidRotationAdjust ^= 2;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_ROTATEVERTICAL:
			nVidRotationAdjust ^= 1;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_FORCE60HZ:
			bForce60Hz = !bForce60Hz;
			break;

		case MENU_VIDEOVSYNC:
			bVidVSync = !bVidVSync;
			if (bVidVSync && bVidDWMSync)
				bVidDWMSync = 0;
			if (bVidVSync)
				bVidVRR = 0;

			POST_INITIALISE_MESSAGE;
			break;

		case MENU_VRR:
			bVidVRR = !bVidVRR;
			if (bVidVRR) {
				bVidVSync = 0;
				bVidDWMSync = 0;
			}

			POST_INITIALISE_MESSAGE;
			break;

		case MENU_AUTOFRAMESKIP:
			bAlwaysDrawFrames = !bAlwaysDrawFrames;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_RUNAHEAD:
			bRunAhead = !bRunAhead;
			break;

		case MENU_AUD_PLUGIN_1:
			AudSelect(0);
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_AUD_PLUGIN_2:
			AudSelect(1);
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_AUD_PLUGIN_3:
			AudSelect(2);
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_DSOUND_NOSOUND:
			if (!bDrvOkay) {
				nAudSampleRate[0] = 0;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_DSOUND_44100:
			if (!bDrvOkay) {
				nAudSampleRate[0] = 44100;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_DSOUND_48000:
			if (!bDrvOkay) {
				nAudSampleRate[0] = 48000;
				POST_INITIALISE_MESSAGE;
			}
			break;

		case MENU_XAUDIO_NOSOUND:
			if (!bDrvOkay) {
				nAudSampleRate[1] = 0;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_XAUDIO_44100:
			if (!bDrvOkay) {
				nAudSampleRate[1] = 44100;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_XAUDIO_48000:
			if (!bDrvOkay) {
				nAudSampleRate[1] = 48000;
				POST_INITIALISE_MESSAGE;
			}
			break;

		case MENU_WASAPI_NOSOUND:
			if (!bDrvOkay) {
				nAudSampleRate[2] = 0;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_WASAPI_44100:
			if (!bDrvOkay) {
				nAudSampleRate[2] = 44100;
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_WASAPI_48000:
			if (!bDrvOkay) {
				nAudSampleRate[2] = 48000;
				POST_INITIALISE_MESSAGE;
			}
			break;

		case MENU_FRAMES:
			if (UseDialogs()) {
				if (!bDrvOkay) {
//					AudBlankSound();
					NumDialCreate(0);
					POST_INITIALISE_MESSAGE;
				}
			}
			break;

		case MENU_INTERPOLATE_0:
			nInterpolation = 0;
			break;
		case MENU_INTERPOLATE_1:
			nInterpolation = 1;
			break;
		case MENU_INTERPOLATE_3:
			nInterpolation = 3;
			break;

		case MENU_INTERPOLATE_FM_0:
			nFMInterpolation = 0;
			break;
		case MENU_INTERPOLATE_FM_1:
			nFMInterpolation = 1;
			break;
		case MENU_INTERPOLATE_FM_3:
			nFMInterpolation = 3;
			break;

		case MENU_DSOUND_BASS:
			nAudDSPModule[0] = !nAudDSPModule[0];
			break;

		case MENU_XAUDIO_BASS:
			nAudDSPModule[1] ^= 1;
			break;

		case MENU_XAUDIO_REVERB:
			nAudDSPModule[1] ^= 2;
			break;

		case MENU_WASAPI_BASS:
			nAudDSPModule[2] ^= 1;
			break;

		case MENU_WLOGSTART:
			AudBlankSound();
			WaveLogStart();
			break;

		case MENU_WLOGEND:
			AudBlankSound();
			WaveLogStop();
			break;

		case MENU_AUTOPAUSE:
			bAutoPause = !bAutoPause;
			break;

		case MENU_PROCESSINPUT:
			bAlwaysProcessKeyboardInput = !bAlwaysProcessKeyboardInput;
			break;

		case MENU_DISPLAYINDICATOR:
			nVidSDisplayStatus = !nVidSDisplayStatus;
//			VidRedraw();
			VidPaint(2);
			break;

		case MENU_SHOWFRAMETIME:
			bShowFrameTime = !bShowFrameTime;
			break;

		case MENU_MODELESS:
			bModelessMenu = !bModelessMenu;
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_ADAPTIVEPOPUP:
			bAdaptivepopup = !bAdaptivepopup;
			break;

		case MENU_NOCHANGENUMLOCK:
			bNoChangeNumLock = !bNoChangeNumLock;
			break;

		case MENU_HIGHRESTIMER:
			bEnableHighResTimer = !bEnableHighResTimer;
			DisableHighResolutionTiming();  // disable if active
			EnableHighResolutionTiming();   // use new setting.
			break;

#if defined (FBNEO_DEBUG)
		case MENU_DEBUGCONSOLE:
			bDisableDebugConsole = !bDisableDebugConsole;
			break;
#endif

		case MENU_CREATEDIRS:
			bAlwaysCreateSupportFolders = !bAlwaysCreateSupportFolders;
			break;

		case MENU_AUTOLOADGAMELIST:
			bAutoLoadGameList = !bAutoLoadGameList;
			break;

		case MENU_AUTOSCANGAMELIST:
			bSkipStartupCheck = !bSkipStartupCheck;
			break;

		case MENU_SAVEHISCORES:
			EnableHiscores = !EnableHiscores;
			break;

		case MENU_USEBLEND:
			bBurnUseBlend = !bBurnUseBlend;
			break;

		case MENU_USERECOMPILER:
			// (the cores look at it before each run: it may change while a game runs)
			bBurnUseRecompiler = !bBurnUseRecompiler;
			break;

		case MENU_GEARSHIFT:
			BurnShiftEnabled = !BurnShiftEnabled;
			break;

		case MENU_LIGHTGUNRETICLES:
			bBurnGunDrawReticles = !bBurnGunDrawReticles;
			break;

		case ID_SLOMO_0:
		case ID_SLOMO_1:
		case ID_SLOMO_2:
		case ID_SLOMO_3:
		case ID_SLOMO_4:
			nSlowMo = id - ID_SLOMO_0;
			break;

#ifdef INCLUDE_AVI_RECORDING
		case MENU_AVI1X:
			nAvi3x = 1;
			break;

		case MENU_AVI2X:
			nAvi3x = 2;
			break;

		case MENU_AVI3X:
			nAvi3x = 3;
			break;
#endif

		case MENU_ROMDIRS:
			RomsDirCreate(hScrnWnd);
			break;

		case MENU_SUPPORTDIRS:
			SupportDirCreate(hScrnWnd);
			break;

		case MENU_SELECTPLACEHOLDER:
			if (UseDialogs()) {
				SelectPlaceHolder();
				POST_INITIALISE_MESSAGE;
			}
			break;

		case MENU_DISABLEPLACEHOLDER:
			ResetPlaceHolder();
			POST_INITIALISE_MESSAGE;
			uiOwnerDrawActive = TRUE;
			break;
		
		case MENU_UI_LIGHT_MODE:
 			nUiColorTheme = uiLightModeCode;
			UpdateUiColorMode(nUiColorTheme);
			POST_INITIALISE_MESSAGE;
			uiOwnerDrawActive = TRUE;
			break;

		case MENU_UI_DARK_MODE:
			nUiColorTheme = uiDarkModeCode;
			UpdateUiColorMode(nUiColorTheme);
			POST_INITIALISE_MESSAGE;
			uiOwnerDrawActive = TRUE;
			break;	

		case MENU_UI_DEFAULT_MODE:
			uiOwnerDrawActive = FALSE;
			nUiColorTheme = uiLightModeCode;
			UpdateUiColorMode(nUiColorTheme);
			POST_INITIALISE_MESSAGE;
			break;	

		case MENU_LANGUAGE_SELECT:
			if (UseDialogs()) {
				FBALocaliseLoadTemplate();
				POST_INITIALISE_MESSAGE;
			}
			break;
		case MENU_LANGUAGE_EXPORT:
			if (UseDialogs()) {
				FBALocaliseCreateTemplate();
			}
			break;
		case MENU_LANGUAGE_RESET:
			szLocalisationTemplate[0] = _T('\0');
			FBALocaliseInit(szLocalisationTemplate);
			POST_INITIALISE_MESSAGE;
			break;
		case MENU_LANGUAGE_DOWNLOAD:
			if (UseDialogs()) {
				LocaliseDownloadCreate(hScrnWnd);
			}
			break;

		case MENU_LANGUAGE_GL_SELECT:
			if (UseDialogs()) {
				FBALocaliseGamelistLoadTemplate();
			}
			break;
		case MENU_LANGUAGE_GL_EXPORT:
			if (UseDialogs()) {
				FBALocaliseGamelistCreateTemplate();
			}
			break;
		case MENU_LANGUAGE_GL_RESET:
			szGamelistLocalisationTemplate[0] = _T('\0');
			nGamelistLocalisationActive = false;
			break;

		case MENU_ENABLEICONS: {
			bEnableIcons = !bEnableIcons;
			CreateDrvIconsCache();
			break;
		}

		case MENU_ICONS_PARENTSONLY: {
			bIconsOnlyParents = !bIconsOnlyParents;
			LoadDrvIcons();
			break;
		}

		case MENU_ICONS_SIZE_16: {
			nIconsSize = ICON_16x16;
			CreateDrvIconsCache();
			break;
		}

		case MENU_ICONS_SIZE_24: {
			nIconsSize = ICON_24x24;
			CreateDrvIconsCache();
			break;
		}

		case MENU_ICONS_SIZE_32: {
			nIconsSize = ICON_32x32;
			CreateDrvIconsCache();
			break;
		}

		case MENU_ICONS_BY_GAME: {
			bIconsByHardwares = 0;
			LoadDrvIcons();
			break;
		}

		case MENU_ICONS_BY_HARDWARE: {
			bIconsByHardwares = 1;
			LoadDrvIcons();
			break;
		}

		case MENU_ICONS_REFRESH: {
			CreateDrvIconsCache();
			break;
		}

		case MENU_AUDIO_VOLUME_0:
		case MENU_AUDIO_VOLUME_10:
		case MENU_AUDIO_VOLUME_20:
		case MENU_AUDIO_VOLUME_30:
		case MENU_AUDIO_VOLUME_40:
		case MENU_AUDIO_VOLUME_50:
		case MENU_AUDIO_VOLUME_60:
		case MENU_AUDIO_VOLUME_70:
		case MENU_AUDIO_VOLUME_80:
		case MENU_AUDIO_VOLUME_90:
		case MENU_AUDIO_VOLUME_100:
		case MENU_AUDIO_VOLUME_150:
		case MENU_AUDIO_VOLUME_200:
			nAudVolume = (id - MENU_AUDIO_VOLUME_0) * 1000;
			AudSoundSetVolume();
			break;

		case MENU_INPUT_AUTOFIRE_RATE_1: nAutoFireRate = 24; break;
		case MENU_INPUT_AUTOFIRE_RATE_2: nAutoFireRate = 12; break;
		case MENU_INPUT_AUTOFIRE_RATE_3: nAutoFireRate =  8; break;
		case MENU_INPUT_AUTOFIRE_RATE_4: nAutoFireRate =  6; break;
		case MENU_INPUT_AUTOFIRE_RATE_5: nAutoFireRate =  4; break;
		case MENU_INPUT_AUTOFIRE_RATE_6: nAutoFireRate =  2; break;

		case MENU_INPUT_KEYBOARD_GRAB:
			RunSetKeyboardGrab(!bKeyboardGrab);
			break;

		case MENU_INPUT_REWIND_ENABLED:
			bRewindEnabled = !bRewindEnabled;
			StateRewindReInit();
			break;
		case MENU_INPUT_REWIND_128MB: nRewindMemory =  128; StateRewindReInit(); break;
		case MENU_INPUT_REWIND_256MB: nRewindMemory =  256; StateRewindReInit(); break;
		case MENU_INPUT_REWIND_512MB: nRewindMemory =  512; StateRewindReInit(); break;
		case MENU_INPUT_REWIND_768MB: nRewindMemory =  768; StateRewindReInit(); break;
		case MENU_INPUT_REWIND_1GB:   nRewindMemory = 1024; StateRewindReInit(); break;

		case MENU_PRIORITY_REALTIME: // bad idea, this will freeze the entire system.
			break;
		case MENU_PRIORITY_HIGH:
			nAppProcessPriority = HIGH_PRIORITY_CLASS;
			SetPriorityClass(GetCurrentProcess(), nAppProcessPriority);
			break;
		case MENU_PRIORITY_ABOVE_NORMAL:
			nAppProcessPriority = ABOVE_NORMAL_PRIORITY_CLASS;
			SetPriorityClass(GetCurrentProcess(), nAppProcessPriority);
			break;
		case MENU_PRIORITY_NORMAL:
			nAppProcessPriority = NORMAL_PRIORITY_CLASS;
			SetPriorityClass(GetCurrentProcess(), nAppProcessPriority);
			break;
		case MENU_PRIORITY_BELOW_NORMAL:
			nAppProcessPriority = BELOW_NORMAL_PRIORITY_CLASS;
			SetPriorityClass(GetCurrentProcess(), nAppProcessPriority);
			break;
		case MENU_PRIORITY_LOW:
			nAppProcessPriority = IDLE_PRIORITY_CLASS;
			SetPriorityClass(GetCurrentProcess(), nAppProcessPriority);
			break;

		case MENU_INPUT_P1_DISABLE:
		case MENU_INPUT_P1_SOCDN:
		case MENU_INPUT_P1_SOCDLF:
		case MENU_INPUT_P1_SOCDLE:
		case MENU_INPUT_P1_SOCDF:
		case MENU_INPUT_P1_SOCDU:
		case MENU_INPUT_P1_SOCDDL:
		case MENU_INPUT_P2_DISABLE:
		case MENU_INPUT_P2_SOCDN:
		case MENU_INPUT_P2_SOCDLF:
		case MENU_INPUT_P2_SOCDLE:
		case MENU_INPUT_P2_SOCDF:
		case MENU_INPUT_P2_SOCDU:
		case MENU_INPUT_P2_SOCDDL:
		case MENU_INPUT_P3_DISABLE:
		case MENU_INPUT_P3_SOCDN:
		case MENU_INPUT_P3_SOCDLF:
		case MENU_INPUT_P3_SOCDLE:
		case MENU_INPUT_P3_SOCDF:
		case MENU_INPUT_P3_SOCDU:
		case MENU_INPUT_P3_SOCDDL:
		case MENU_INPUT_P4_DISABLE:
		case MENU_INPUT_P4_SOCDN:
		case MENU_INPUT_P4_SOCDLF:
		case MENU_INPUT_P4_SOCDLE:
		case MENU_INPUT_P4_SOCDF:
		case MENU_INPUT_P4_SOCDU:
		case MENU_INPUT_P4_SOCDDL:
		case MENU_INPUT_P5_DISABLE:
		case MENU_INPUT_P5_SOCDN:
		case MENU_INPUT_P5_SOCDLF:
		case MENU_INPUT_P5_SOCDLE:
		case MENU_INPUT_P5_SOCDF:
		case MENU_INPUT_P5_SOCDU:
		case MENU_INPUT_P5_SOCDDL:
		case MENU_INPUT_P6_DISABLE:
		case MENU_INPUT_P6_SOCDN:
		case MENU_INPUT_P6_SOCDLF:
		case MENU_INPUT_P6_SOCDLE:
		case MENU_INPUT_P6_SOCDF:
		case MENU_INPUT_P6_SOCDU:
		case MENU_INPUT_P6_SOCDDL: {
			const INT32 nOffset = id - MENU_INPUT_P1_DISABLE, nCount = (MENU_INPUT_P6_SOCDDL - MENU_INPUT_P1_DISABLE + 1) / (sizeof(nSocd) / sizeof(nSocd[0]));
			nSocd[nOffset / nCount] = nOffset % nCount;
			break;
		}

		case MENU_INPUT_ALL_DEFAULT: {
			const INT32 nCount = sizeof(nSocd) / sizeof(nSocd[0]);
			for (INT32 i = 0; i < nCount; i++) {
				nSocd[i] = 3;
			}
			break;
		}

		case MENU_CLRMAME_PRO_XML:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_ARCADE_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_NEOGEO_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_NEOGEO_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_MD_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_MEGADRIVE_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_PCE_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_PCENGINE_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_TG16_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_TG16_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_SGX_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_SGX_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_SG1000_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_SG1000_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_COLECO_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_COLECO_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_SMS_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_MASTERSYSTEM_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_GG_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_GAMEGEAR_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_MSX_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_MSX_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_SPECTRUM_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_SPECTRUM_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_NES_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_NES_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_FDS_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_FDS_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_SNES_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_SNES_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_GBA_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_GBA_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_NGP_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_NGP_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_CHANNELF_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_CHANNELF_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_ASTROHOME_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_ASTROHOME_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_ATARI2600_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_ATARI2600_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_XML_32X_ONLY:
			if (UseDialogs()) {
				CreateDatfileWindows(DAT_32X_ONLY);
			}
			break;

		case MENU_CLRMAME_PRO_ALL_DATS:
			if (UseDialogs()) {
				CreateAllDatfilesWindows();
			}
			break;

		case MENU_ENABLECHEAT:
			AudBlankSound();
			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
			InpCheatCreate();
			break;

		case MENU_DEBUG:
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				DebugCreate();
			}
			break;

		case MENU_PALETTEVIEWER: {
			AudBlankSound();
			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
			PaletteViewerDialogCreate(hScrnWnd);
			break;
		}

#ifdef BUILD_A68K
		case MENU_ASSEMBLYCORE:
			bBurnUseASMCPUEmulation = !bBurnUseASMCPUEmulation;
			break;
#endif

		case MENU_SAVESNAP: {
			if (bDrvOkay) {
				int status = MakeScreenShot(0);

				if (!status) {
					VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SSHOT_SAVED, true));
				} else {
					TCHAR tmpmsg[256];

					_sntprintf(tmpmsg, 256, FBALoadStringEx(hAppInst, IDS_SSHOT_ERROR, true), status);
					VidSNewShortMsg(tmpmsg, 0xFF3F3F);
				}
			}
			break;
		}

		case MENU_SAVETITLESNAP: {
			if (bDrvOkay) {
				int status = MakeScreenShot(1);

				if (!status) {
					VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_STSHOT_SAVED, true));
				} else {
					TCHAR tmpmsg[256];

					_sntprintf(tmpmsg, 256, FBALoadStringEx(hAppInst, IDS_SSHOT_ERROR, true), status);
					VidSNewShortMsg(tmpmsg, 0xFF3F3F);
				}
			}
			break;
		}

		case MENU_SAVEPREVIEWSNAP: {
			if (bDrvOkay) {
				int status = MakeScreenShot(2);

				if (!status) {
					VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SPSHOT_SAVED, true));
				} else {
					TCHAR tmpmsg[256];

					_sntprintf(tmpmsg, 256, FBALoadStringEx(hAppInst, IDS_SSHOT_ERROR, true), status);
					VidSNewShortMsg(tmpmsg, 0xFF3F3F);
				}
			}
			break;
		}

		case MENU_SNAPFACT:
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				SFactdCreate();
			}
			break;

		case MENU_CHEATSEARCH_START: {
			if (CheatSearchStart() == 0) {
				TCHAR szText[100];
				_stprintf(szText, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_NEW, true));
				VidSAddChatMsg(NULL, 0xFFFFFF, szText, 0xFFBFBF);

				EnableMenuItem(hMenu, MENU_CHEATSEARCH_NOCHANGE, MF_ENABLED | MF_BYCOMMAND);
				EnableMenuItem(hMenu, MENU_CHEATSEARCH_CHANGE,   MF_ENABLED | MF_BYCOMMAND);
				EnableMenuItem(hMenu, MENU_CHEATSEARCH_DECREASE, MF_ENABLED | MF_BYCOMMAND);
				EnableMenuItem(hMenu, MENU_CHEATSEARCH_INCREASE, MF_ENABLED | MF_BYCOMMAND);
				EnableMenuItem(hMenu, MENU_CHEATSEARCH_DUMPFILE, MF_ENABLED | MF_BYCOMMAND);
				EnableMenuItem(hMenu, MENU_CHEATSEARCH_EXIT,     MF_ENABLED | MF_BYCOMMAND);
			}
			break;
		}

		case MENU_CHEATSEARCH_NOCHANGE: {
			TCHAR tmpmsg[256];
			unsigned int nValues = CheatSearchValueNoChange();

			_stprintf(tmpmsg, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_ADD_MATCH, true), nValues);
			VidSAddChatMsg(NULL, 0xFFFFFF, tmpmsg, 0xFFBFBF);

			if (nValues <= CHEATSEARCH_SHOWRESULTS) {
				for (unsigned int i = 0; i < nValues; i++) {
					_stprintf(tmpmsg, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_RESULTS, true), CheatSearchShowResultAddresses[i], CheatSearchShowResultValues[i]);
					VidSAddChatMsg(NULL, 0xFFFFFF, tmpmsg, 0xFFBFBF);
				}
			}
			break;
		}

		case MENU_CHEATSEARCH_CHANGE: {
			TCHAR tmpmsg[256];
			unsigned int nValues = CheatSearchValueChange();

			_stprintf(tmpmsg, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_ADD_MATCH, true), nValues);
			VidSAddChatMsg(NULL, 0xFFFFFF, tmpmsg, 0xFFBFBF);

			if (nValues <= CHEATSEARCH_SHOWRESULTS) {
				for (unsigned int i = 0; i < nValues; i++) {
					_stprintf(tmpmsg, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_RESULTS, true), CheatSearchShowResultAddresses[i], CheatSearchShowResultValues[i]);
					VidSAddChatMsg(NULL, 0xFFFFFF, tmpmsg, 0xFFBFBF);
				}
			}
			break;
		}

		case MENU_CHEATSEARCH_DECREASE: {
			TCHAR tmpmsg[256];
			unsigned int nValues = CheatSearchValueDecreased();

			_stprintf(tmpmsg, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_ADD_MATCH, true), nValues);
			VidSAddChatMsg(NULL, 0xFFFFFF, tmpmsg, 0xFFBFBF);

			if (nValues <= CHEATSEARCH_SHOWRESULTS) {
				for (unsigned int i = 0; i < nValues; i++) {
					_stprintf(tmpmsg, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_RESULTS, true), CheatSearchShowResultAddresses[i], CheatSearchShowResultValues[i]);
					VidSAddChatMsg(NULL, 0xFFFFFF, tmpmsg, 0xFFBFBF);
				}
			}
			break;
		}

		case MENU_CHEATSEARCH_INCREASE: {
			TCHAR tmpmsg[256];

			unsigned int nValues = CheatSearchValueIncreased();

			_stprintf(tmpmsg, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_ADD_MATCH, true), nValues);
			VidSAddChatMsg(NULL, 0xFFFFFF, tmpmsg, 0xFFBFBF);

			if (nValues <= CHEATSEARCH_SHOWRESULTS) {
				for (unsigned int i = 0; i < nValues; i++) {
					_stprintf(tmpmsg, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_RESULTS, true), CheatSearchShowResultAddresses[i], CheatSearchShowResultValues[i]);
					VidSAddChatMsg(NULL, 0xFFFFFF, tmpmsg, 0xFFBFBF);
				}
			}
			break;
		}

		case MENU_CHEATSEARCH_DUMPFILE: {
			CheatSearchDumptoFile();
			break;
		}

		case MENU_CHEATSEARCH_EXIT: {
			CheatSearchExit();

			TCHAR szText[100];
			_stprintf(szText, FBALoadStringEx(hAppInst, IDS_CHEAT_SEARCH_EXIT, true));
			VidSAddChatMsg(NULL, 0xFFFFFF, szText, 0xFFBFBF);

			EnableMenuItem(hMenu, MENU_CHEATSEARCH_NOCHANGE, MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_CHEATSEARCH_CHANGE,   MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_CHEATSEARCH_DECREASE, MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_CHEATSEARCH_INCREASE, MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_CHEATSEARCH_DUMPFILE, MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_CHEATSEARCH_EXIT,     MF_GRAYED | MF_BYCOMMAND);
			break;
		}

		case MENU_ASSOCIATE:
			RegisterExtensions(true);
			break;
		case MENU_DISASSOCIATE:
			RegisterExtensions(false);
			break;

		case MENU_SAVEGAMEINPUTNOW:
			ConfigGameSave(true);
			break;

		case MENU_SAVEGAMEINPUT:
			bSaveInputs = !bSaveInputs;
			break;

		case MENU_SAVESET:
			ConfigAppSave();
			break;

		case MENU_LOADSET:
			ConfigAppLoad();
			POST_INITIALISE_MESSAGE;
			break;

		case MENU_ABOUT:
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				AboutCreate();
				GameInpCheckMouse();
			}
			break;
		case MENU_SYSINFO:
			if (UseDialogs()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				SystemInfoCreate();
				GameInpCheckMouse();
			}
			break;

		case MENU_CONTENTS: {
			if (!nVidFullscreen) {
				FILE* fp = _tfopen(_T("fbneo.chm"), _T("r"));
				if (fp) {
					fclose(fp);
					ShellExecute(NULL, _T("open"), _T("fbneo.chm"), NULL, NULL, SW_SHOWNORMAL);
				}
			}
			break;
		}

		case MENU_WHATSNEW: {
			if (!nVidFullscreen) {
				FILE* fp = _tfopen(_T("whatsnew.html"), _T("r"));
				if (fp) {
					fclose(fp);
					ShellExecute(NULL, _T("open"), _T("whatsnew.html"), NULL, NULL, SW_SHOWNORMAL);
				}
			}
			break;
		}

		case MENU_WWW_HOME:
			if (!nVidFullscreen) {
				ShellExecute(NULL, _T("open"), _T("https://neo-source.com/"), NULL, NULL, SW_SHOWNORMAL);
			}
			break;

		case MENU_WWW_NSFORUM:
			if (!nVidFullscreen) {
				ShellExecute(NULL, _T("open"), _T("https://neo-source.com/"), NULL, NULL, SW_SHOWNORMAL);
			}
			break;

		case MENU_WWW_GITHUB:
			if (!nVidFullscreen) {
				ShellExecute(NULL, _T("open"), _T("https://github.com/finalburnneo/FBNeo"), NULL, NULL, SW_SHOWNORMAL);
			}
			break;

//		default:
//			printf("  * Command %i sent.\n");

	}

	switch (nVidSelect) {
		case 0: {
			switch (id) {
				// Options for the Default DirectDraw blitter
				case MENU_BASIC_NORMAL:
					bVidScanlines = 0;
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_BASIC_SCAN:
					bVidScanlines = 1;
					bVidScanHalf = 0;
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_SCAN50:
					bVidScanlines = 1;
					bVidScanHalf = 1;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_BASIC_ROTSCAN:
					bVidScanRotate = !bVidScanRotate;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_FORCE_FLIP:
					bVidForceFlip = !bVidForceFlip;
					POST_INITIALISE_MESSAGE;
					break;
			}
			break;
		}
		case 1: {
			switch (id) {
				//	Options for the Direct3D blitter
				case MENU_DISABLEFX:
					bVidBilinear = 0;
					bVidScanlines = 0;
					nVidBlitterOpt[nVidSelect] &= 0xF40200FF;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_BILINEAR:
					bVidBilinear = !bVidBilinear;
					if (bVidOkay && (bRunPause || !bDrvOkay)) {
						VidRedraw();
					}
					break;

				case MENU_PHOSPHOR:
					bVidScanDelay = !bVidScanDelay;
					break;

				case MENU_ENHANCED_NORMAL:
					nVidBlitterOpt[nVidSelect] &= ~0x00110000;
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_ENHANCED_SCAN:
					bVidScanlines = !bVidScanlines;
					nVidBlitterOpt[nVidSelect] &= ~0x00010000;
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_RGBEFFECTS:
					//nVidBlitterOpt[nVidSelect] &= ~0x00100000;
					nVidBlitterOpt[nVidSelect] |= 0x00010000;
					//bVidScanlines = 0;
					ScrnSize();
					VidInit();
					if (bVidScanlines) {
						ScrnSize();
						VidInit();
					}
					if (bVidOkay && (bRunPause || !bDrvOkay)) {
						VidRedraw();
					}
					break;
				case MENU_3DPROJECTION:
					//nVidBlitterOpt[nVidSelect] &= ~0x00010000;
					nVidBlitterOpt[nVidSelect] |= 0x00100000;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_EFFECT_AUTO:
					nVidBlitterOpt[nVidSelect] &= ~0x001000000;
					nVidBlitterOpt[nVidSelect] |= 0x00030000;
					POST_INITIALISE_MESSAGE;
					if (bVidOkay && (bRunPause || !bDrvOkay)) {
						VidRedraw();
					}
					break;
				case MENU_EFFECT_01:
				case MENU_EFFECT_02:
				case MENU_EFFECT_03:
				case MENU_EFFECT_04:
				case MENU_EFFECT_05:
				case MENU_EFFECT_06:
				case MENU_EFFECT_07:
				case MENU_EFFECT_08:
				case MENU_EFFECT_09:
				case MENU_EFFECT_0A:
				case MENU_EFFECT_0B:
				case MENU_EFFECT_0C:
				case MENU_EFFECT_0D:
				case MENU_EFFECT_0E:
				case MENU_EFFECT_0F:
				case MENU_EFFECT_10:
					nVidBlitterOpt[nVidSelect] &= ~0x001300FF;
					nVidBlitterOpt[nVidSelect] |= 0x00010008 + id - MENU_EFFECT_01;
					POST_INITIALISE_MESSAGE;
					if (bVidOkay && (bRunPause || !bDrvOkay)) {
						VidRedraw();
					}
					break;

				case MENU_ENHANCED_ROTSCAN:
					bVidScanRotate = !bVidScanRotate;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_PRESCALE:
					nVidBlitterOpt[nVidSelect] ^= 0x01000000;
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_SOFTFX:
					nVidBlitterOpt[nVidSelect] ^= 0x02000000;
					nVidBlitterOpt[nVidSelect] |= 0x01000000;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_ENHANCED_SOFT_STRETCH:
				case MENU_ENHANCED_SOFT_SCALE2X:
				case MENU_ENHANCED_SOFT_SCALE3X:
				case MENU_ENHANCED_SOFT_2XPM_LQ:
				case MENU_ENHANCED_SOFT_2XPM_HQ:
				case MENU_ENHANCED_SOFT_EAGLE:
				case MENU_ENHANCED_SOFT_SUPEREAGLE:
				case MENU_ENHANCED_SOFT_2XSAI:
				case MENU_ENHANCED_SOFT_SUPER2XSAI:
				case MENU_ENHANCED_SOFT_SUPEREAGLE_VBA:
				case MENU_ENHANCED_SOFT_2XSAI_VBA:
				case MENU_ENHANCED_SOFT_SUPER2XSAI_VBA:
				case MENU_ENHANCED_SOFT_SUPERSCALE:
				case MENU_ENHANCED_SOFT_SUPERSCALE75:
				case MENU_ENHANCED_SOFT_HQ2X:
				case MENU_ENHANCED_SOFT_HQ3X:
				case MENU_ENHANCED_SOFT_HQ4X:
				case MENU_ENHANCED_SOFT_HQ2XS_VBA:
				case MENU_ENHANCED_SOFT_HQ3XS_VBA:
				case MENU_ENHANCED_SOFT_HQ2XS_SNES9X:
				case MENU_ENHANCED_SOFT_HQ3XS_SNES9X:
				case MENU_ENHANCED_SOFT_HQ2XBOLD:
				case MENU_ENHANCED_SOFT_HQ3XBOLD:
				case MENU_ENHANCED_SOFT_EPXB:
				case MENU_ENHANCED_SOFT_EPXC:
				case MENU_ENHANCED_SOFT_2XBR_A:
				case MENU_ENHANCED_SOFT_2XBR_B:
				case MENU_ENHANCED_SOFT_2XBR_C:
				case MENU_ENHANCED_SOFT_3XBR_A:
				case MENU_ENHANCED_SOFT_3XBR_B:
				case MENU_ENHANCED_SOFT_3XBR_C:
				case MENU_ENHANCED_SOFT_4XBR_A:
				case MENU_ENHANCED_SOFT_4XBR_B:
				case MENU_ENHANCED_SOFT_4XBR_C:
				case MENU_ENHANCED_SOFT_DDT3X:
				case MENU_ENHANCED_SOFT_CRTx22:
				case MENU_ENHANCED_SOFT_CRTx33:
				case MENU_ENHANCED_SOFT_CRTx44: {
					nVidBlitterOpt[nVidSelect] &= 0x0FFFFFFF;
					nVidBlitterOpt[nVidSelect] |= 0x03000000 + ((long long)(id - MENU_ENHANCED_SOFT_STRETCH) << 32);
					POST_INITIALISE_MESSAGE;
					break;
				}
				case MENU_ENHANCED_SOFT_AUTOSIZE:
					nVidBlitterOpt[nVidSelect] ^= 0x04000000;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_ENHANCED_SCANINTENSITY:
					if (UseDialogs()) {
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						AudBlankSound();
						if (!bVidScanlines) {
							bVidScanlines = 1;
							ScrnSize();
							VidInit();
							VidRedraw();
						}
						if (nVidBlitterOpt[nVidSelect] & 0x00010000) {
							nVidBlitterOpt[nVidSelect] &= ~0x00010000;

							ScrnSize();
							VidInit();
							VidRedraw();
						}
						ScanlineDialog();
						GameInpCheckMouse();
					}
					break;

				case MENU_PHOSPHORINTENSITY:
					if (UseDialogs()) {
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						AudBlankSound();
						PhosphorDialog();
						bVidScanDelay = 1;
					}
					break;

				case MENU_3DSCREENANGLE:
					if (UseDialogs()) {
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						AudBlankSound();
						if ((nVidBlitterOpt[nVidSelect] & 0x00100000) == 0) {
							nVidBlitterOpt[nVidSelect] &= ~0x00010000;
							nVidBlitterOpt[nVidSelect] |= 0x00100000;
							ScrnSize();
							VidInit();
							VidRedraw();
						}
						ScreenAngleDialog();
						if (!bRunPause) {
							GameInpCheckMouse();
						}
					}
					break;

				case MENU_FORCE_16BIT:
					bVidForce16bit = !bVidForce16bit;
					VidInit();
					if (bVidOkay && (bRunPause || !bDrvOkay)) {
						VidRedraw();
					}
					break;
				case MENU_TEXTUREMANAGE:
					if (nVidTransferMethod != 0) {
						nVidTransferMethod = 0;
					} else {
						nVidTransferMethod = 1;
					}
					VidInit();
					if (bVidOkay && (bRunPause || !bDrvOkay)) {
						VidRedraw();
					}
					break;
			}
			break;
		}
		case 2: {
			switch (id) {
				// Options for the DirectDraw Software Effects blitter
				case MENU_SOFTFX_SOFT_STRETCH:
				case MENU_SOFTFX_SOFT_SCALE2X:
				case MENU_SOFTFX_SOFT_SCALE3X:
				case MENU_SOFTFX_SOFT_2XPM_LQ:
				case MENU_SOFTFX_SOFT_2XPM_HQ:
				case MENU_SOFTFX_SOFT_EAGLE:
				case MENU_SOFTFX_SOFT_SUPEREAGLE:
				case MENU_SOFTFX_SOFT_2XSAI:
				case MENU_SOFTFX_SOFT_SUPER2XSAI:
				case MENU_SOFTFX_SOFT_SUPEREAGLE_VBA:
				case MENU_SOFTFX_SOFT_2XSAI_VBA:
				case MENU_SOFTFX_SOFT_SUPER2XSAI_VBA:
				case MENU_SOFTFX_SOFT_SUPERSCALE:
				case MENU_SOFTFX_SOFT_SUPERSCALE75:
				case MENU_SOFTFX_SOFT_HQ2X:
				case MENU_SOFTFX_SOFT_HQ3X:
				case MENU_SOFTFX_SOFT_HQ4X:
				case MENU_SOFTFX_SOFT_HQ2XS_VBA:
				case MENU_SOFTFX_SOFT_HQ3XS_VBA:
				case MENU_SOFTFX_SOFT_HQ2XS_SNES9X:
				case MENU_SOFTFX_SOFT_HQ3XS_SNES9X:
				case MENU_SOFTFX_SOFT_HQ2XBOLD:
				case MENU_SOFTFX_SOFT_HQ3XBOLD:
				case MENU_SOFTFX_SOFT_EPXB:
				case MENU_SOFTFX_SOFT_EPXC:
				case MENU_SOFTFX_SOFT_2XBR_A:
				case MENU_SOFTFX_SOFT_2XBR_B:
				case MENU_SOFTFX_SOFT_2XBR_C:
				case MENU_SOFTFX_SOFT_3XBR_A:
				case MENU_SOFTFX_SOFT_3XBR_B:
				case MENU_SOFTFX_SOFT_3XBR_C:
				case MENU_SOFTFX_SOFT_4XBR_A:
				case MENU_SOFTFX_SOFT_4XBR_B:
				case MENU_SOFTFX_SOFT_4XBR_C:
				case MENU_SOFTFX_SOFT_DDT3X:
				case MENU_SOFTFX_SOFT_CRTx22:
				case MENU_SOFTFX_SOFT_CRTx33:
				case MENU_SOFTFX_SOFT_CRTx44:
					nVidBlitterOpt[nVidSelect] &= ~0xFF;
					nVidBlitterOpt[nVidSelect] |= id - MENU_SOFTFX_SOFT_STRETCH;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_SOFTFX_SOFT_AUTOSIZE:
					nVidBlitterOpt[nVidSelect] ^= 0x0100;
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_SOFT_DIRECTACCESS:
					nVidBlitterOpt[nVidSelect] ^= 0x0200;
					POST_INITIALISE_MESSAGE;
					break;
			}
			break;
		}
		case 3:
			switch (id) {
				// Options for the DirectX Graphics 9 blitter
				case MENU_DX9_POINT:
					nVidBlitterOpt[nVidSelect] &= ~(3 << 24);
					nVidBlitterOpt[nVidSelect] |=  (0 << 24);
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_DX9_LINEAR:
					nVidBlitterOpt[nVidSelect] &= ~(3 << 24);
					nVidBlitterOpt[nVidSelect] |=  (1 << 24);
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_DX9_CUBIC:
					nVidBlitterOpt[nVidSelect] &= ~(3 << 24);
					nVidBlitterOpt[nVidSelect] |=  (2 << 24);
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_CUBIC_LIGHT:
					dVidCubicB = 0.0;
					dVidCubicC = 0.0;
					VidRedraw();
					break;
				case MENU_DX9_CUBIC_BSPLINE:
					dVidCubicB = 1.0;
					dVidCubicC = 0.0;
					VidRedraw();
					break;
				case MENU_DX9_CUBIC_NOTCH:
					dVidCubicB =  3.0 / 2.0;
					dVidCubicC = -0.25;
					VidRedraw();
					break;
				case MENU_DX9_CUBIC_OPTIMAL:
					dVidCubicB = 1.0 / 3.0;
					dVidCubicC = 1.0 / 3.0;
					VidRedraw();
					break;
				case MENU_DX9_CUBIC_CATMULL:
					dVidCubicB = 0.0;
					dVidCubicC = 0.5;
					VidRedraw();
					break;
				case MENU_DX9_CUBIC_SHARP:
					dVidCubicB = 0.0;
					dVidCubicC = 1.0;
					VidRedraw();
					break;

/*
					if (UseDialogs()) {
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						AudBlankSound();
						if ((nVidBlitterOpt[nVidSelect] & (3 << 24)) !=  (2 << 24)) {
							nVidBlitterOpt[nVidSelect] &= ~(3 << 24);
							nVidBlitterOpt[nVidSelect] |=  (2 << 24);
							ScrnSize();
							VidInit();
							VidRedraw();
						}
						CubicSharpnessDialog();
						GameInpCheckMouse();
					}
					break;
*/

				case MENU_EXP_SCAN:
					bVidScanlines = !bVidScanlines;
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_EXP_SCANINTENSITY:
					if (UseDialogs()) {
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						AudBlankSound();
						if (!bVidScanlines) {
							bVidScanlines = 1;
							ScrnSize();
							VidInit();
							VidRedraw();
						}
						ScanlineDialog();
						GameInpCheckMouse();
					}
					break;

				case MENU_DX9_FPTERXTURES:
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_FORCE_PS14:
					nVidBlitterOpt[nVidSelect] ^=  (1 <<  9);
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_CUBIC0:
					nVidBlitterOpt[nVidSelect] &= ~(7 << 28);
					nVidBlitterOpt[nVidSelect] |=  (0 << 28);

					nVidBlitterOpt[nVidSelect] |=  (1 <<  8);
					nVidBlitterOpt[nVidSelect] |=  (1 <<  9);
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_DX9_CUBIC1:
					nVidBlitterOpt[nVidSelect] &= ~(7 << 28);
					nVidBlitterOpt[nVidSelect] |=  (1 << 28);

					nVidBlitterOpt[nVidSelect] |=  (1 <<  8);
					nVidBlitterOpt[nVidSelect] |=  (1 <<  9);
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_DX9_CUBIC2:
					nVidBlitterOpt[nVidSelect] &= ~(7 << 28);
					nVidBlitterOpt[nVidSelect] |=  (2 << 28);

					nVidBlitterOpt[nVidSelect] |=  (1 <<  8);
					nVidBlitterOpt[nVidSelect] |=  (1 <<  9);
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_DX9_CUBIC3:
					nVidBlitterOpt[nVidSelect] &= ~(7 << 28);
					nVidBlitterOpt[nVidSelect] |=  (3 << 28);

					nVidBlitterOpt[nVidSelect] |=  (1 <<  8);
					nVidBlitterOpt[nVidSelect] |=  (1 <<  9);
					POST_INITIALISE_MESSAGE;
					break;
				case MENU_DX9_CUBIC4:
					nVidBlitterOpt[nVidSelect] &= ~(7 << 28);
					nVidBlitterOpt[nVidSelect] |=  (4 << 28);

					nVidBlitterOpt[nVidSelect] &= ~(1 <<  8);
					nVidBlitterOpt[nVidSelect] &= ~(1 <<  9);
					POST_INITIALISE_MESSAGE;
					break;

			}
			break;
		case 4:
		case 5:
			switch (id) {
				// Options for the DirectX Graphics 9 Alternate blitter and the Direct3D 11 blitter (shared menu IDs)
				case MENU_DX9_ALT_POINT:
					bVidDX9Bilinear = 0;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_ALT_LINEAR:
					bVidDX9Bilinear = 1;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_ALT_SOFT_STRETCH:
				case MENU_DX9_ALT_SOFT_SCALE2X:
				case MENU_DX9_ALT_SOFT_SCALE3X:
				case MENU_DX9_ALT_SOFT_2XPM_LQ:
				case MENU_DX9_ALT_SOFT_2XPM_HQ:
				case MENU_DX9_ALT_SOFT_EAGLE:
				case MENU_DX9_ALT_SOFT_SUPEREAGLE:
				case MENU_DX9_ALT_SOFT_2XSAI:
				case MENU_DX9_ALT_SOFT_SUPER2XSAI:
				case MENU_DX9_ALT_SOFT_SUPEREAGLE_VBA:
				case MENU_DX9_ALT_SOFT_2XSAI_VBA:
				case MENU_DX9_ALT_SOFT_SUPER2XSAI_VBA:
				case MENU_DX9_ALT_SOFT_SUPERSCALE:
				case MENU_DX9_ALT_SOFT_SUPERSCALE75:
				case MENU_DX9_ALT_SOFT_HQ2X:
				case MENU_DX9_ALT_SOFT_HQ3X:
				case MENU_DX9_ALT_SOFT_HQ4X:
				case MENU_DX9_ALT_SOFT_HQ2XS_VBA:
				case MENU_DX9_ALT_SOFT_HQ3XS_VBA:
				case MENU_DX9_ALT_SOFT_HQ2XS_SNES9X:
				case MENU_DX9_ALT_SOFT_HQ3XS_SNES9X:
				case MENU_DX9_ALT_SOFT_HQ2XBOLD:
				case MENU_DX9_ALT_SOFT_HQ3XBOLD:
				case MENU_DX9_ALT_SOFT_EPXB:
				case MENU_DX9_ALT_SOFT_EPXC:
				case MENU_DX9_ALT_SOFT_2XBR_A:
				case MENU_DX9_ALT_SOFT_2XBR_B:
				case MENU_DX9_ALT_SOFT_2XBR_C:
				case MENU_DX9_ALT_SOFT_3XBR_A:
				case MENU_DX9_ALT_SOFT_3XBR_B:
				case MENU_DX9_ALT_SOFT_3XBR_C:
				case MENU_DX9_ALT_SOFT_4XBR_A:
				case MENU_DX9_ALT_SOFT_4XBR_B:
				case MENU_DX9_ALT_SOFT_4XBR_C:
				case MENU_DX9_ALT_SOFT_DDT3X:
				case MENU_DX9_ALT_SOFT_CRTx22:
				case MENU_DX9_ALT_SOFT_CRTx33:
				case MENU_DX9_ALT_SOFT_CRTx44:
					nVidBlitterOpt[nVidSelect] &= ~0xFF;
					nVidBlitterOpt[nVidSelect] |= id - MENU_DX9_ALT_SOFT_STRETCH;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_ALT_SOFT_AUTOSIZE:
					nVidBlitterOpt[nVidSelect] ^= 0x0100;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_ALT_HARDWAREVERTEX:
					bVidHardwareVertex = !bVidHardwareVertex;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_ALT_MOTIONBLUR:
					bVidMotionBlur = !bVidMotionBlur;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_ALT_HARD_FX_NONE:
				case MENU_DX9_ALT_HARD_FX_CRT_APERTURE:
				case MENU_DX9_ALT_HARD_FX_CRT_CALIGARI:
				case MENU_DX9_ALT_HARD_FX_CRT_CGWG_FAST:
				case MENU_DX9_ALT_HARD_FX_CRT_EASY_MODE:
				case MENU_DX9_ALT_HARD_FX_CRT_STANDARD:
				case MENU_DX9_ALT_HARD_FX_CRT_BICUBIC:
				case MENU_DX9_ALT_HARD_FX_CRT_RETROSL:
				case MENU_DX9_ALT_HARD_FX_CRT_CGA:
					nVidDX9HardFX = id - MENU_DX9_ALT_HARD_FX_NONE;
					POST_INITIALISE_MESSAGE;
					break;

				case MENU_DX9_ALT_FORCE_16BIT:
					bVidForce16bitDx9Alt = !bVidForce16bitDx9Alt;
					POST_INITIALISE_MESSAGE;
					break;
			}
			break;
	}

	if (hwndChat) {
		switch (codeNotify) {
			case EN_CHANGE: {
				bEditTextChanged = true;
				SendMessage(hwndChat, WM_GETTEXT, (WPARAM)MAX_CHAT_SIZE + 1, (LPARAM)EditText);
				break;
			}
			case EN_KILLFOCUS: {
				SetFocus(hwndChat);
				break;
			}
			case EN_MAXTEXT: {
				VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_NETPLAY_TOOMUCH, true), 0xFF3F3F);
				break;
			}
		}
	}

	MenuUpdate();
}

// Block screensaver and windows menu if needed
static int OnSysCommand(HWND, UINT sysCommand, int, int)
{
	switch (sysCommand) {
		case SC_MONITORPOWER:
		case SC_SCREENSAVE: {
			if (!bRunPause && bDrvOkay) {
				return 1;
			}
			break;
		}
		case SC_KEYMENU:
		case SC_MOUSEMENU: {
			if (kNetGame && !bModelessMenu) {
				return 1;
			}
			break;
		}
	}

	return 0;
}

static void OnSize(HWND hWnd, UINT state, int cx, int cy)
{
	if (state == SIZE_MINIMIZED) {
		bMaximized = false;
	} else {
		bool bSizeChanged = false;

		MoveWindow(hRebar, 0, 0, cx, nMenuHeight, TRUE);

		if (hwndChat) {
			MoveWindow(hwndChat, 0, cy - 32, cx, 32, FALSE);
		}

		if (state == SIZE_MAXIMIZED) {
			if (!bMaximized) {
				bSizeChanged = true;
			}
			bMaximized = true;
		}
		if (state == SIZE_RESTORED) {
			if (VidInitNeeded() || bMaximized) { // experimental blitter must have re-init when going from maximized to restored.
				bSizeChanged = true;
			}
			bMaximized = false;
		}

		HandleBezelLoading(hWnd, cx, cy);

		if (bSizeChanged) {
			RefreshWindow(true);
		} else {
			RefreshWindow(false);
		}
	}
}

static void OnEnterSizeMove(HWND)
{
	RECT rect;

	AudBlankSound();

	bInSizeMove = true;

	GetClientRect(hScrnWnd, &rect);
	nPrevWidth = rect.right;
	nPrevHeight = rect.bottom;
}

static void OnExitSizeMove(HWND)
{
	RECT rect;

	bInSizeMove = false;

	GetClientRect(hScrnWnd, &rect);
	if (rect.right != nPrevWidth || rect.bottom != nPrevHeight) {
		RefreshWindow(true);
	}

	GetWindowRect(hScrnWnd, &rect);
	nWindowPosX = rect.left;
	nWindowPosY = rect.top;
}

static void OnEnterIdle(HWND /*hwnd*/, UINT /*source*/, HWND /*hwndSource*/)
{
	MSG Message;

	// Modeless dialog is idle
	while (kNetGame && !PeekMessage(&Message, NULL, 0, 0, PM_NOREMOVE)) {
		RunIdle();
	}
}

static void OnEnterMenuLoop(HWND, BOOL)
{
	if (!bModelessMenu) {
		InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
		AudBlankSound();
	} else {
		if (!kNetGame && bAutoPause) {
			bRunPause = 1;
		}
	}
}

static void OnExitMenuLoop(HWND, BOOL)
{
	if (!bModelessMenu) {
		GameInpCheckMouse();
	}
}

static int ScrnRegister()
{
	WNDCLASSEX WndClassEx;
	ATOM Atom = 0;

	// Register the window class
	memset(&WndClassEx, 0, sizeof(WndClassEx)); 		// Init structure to all zeros
	WndClassEx.cbSize			= sizeof(WndClassEx);
	WndClassEx.style			= CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS | CS_CLASSDC;// These cause flicker in the toolbar
	WndClassEx.lpfnWndProc		= ScrnProc;
	WndClassEx.hInstance		= hAppInst;
	WndClassEx.hIcon			= LoadIcon(hAppInst, MAKEINTRESOURCE(IDI_APP));
	WndClassEx.hCursor			= LoadCursor(NULL, IDC_ARROW);
	WndClassEx.hbrBackground	= static_cast<HBRUSH>( GetStockObject ( BLACK_BRUSH ));
	WndClassEx.lpszClassName	= szClass;

	// Register the window class with the above information:
	Atom = RegisterClassEx(&WndClassEx);
	if (Atom) {
		return 0;
	} else {
		return 1;
	}
}

int ScrnSize()
{
	int x, y, w, h, ew, eh;
	int nScrnWidth, nScrnHeight;
	int nWorkWidth, nWorkHeight;
	int nBmapWidth = nVidImageWidth, nBmapHeight = nVidImageHeight;
	int nGameAspectX = 4, nGameAspectY = 3;
	int nMaxSize;

	if (hScrnWnd == NULL || nVidFullscreen) {
		return 1;
	}

	// SystemWorkArea = resolution of desktop
	// RealWorkArea = resolution of desktop - taskbar (if avail)
	RECT RealWorkArea;
	SystemParametersInfo(SPI_GETWORKAREA, 0, &RealWorkArea, 0);	// Find the size of the visible WorkArea

	HMONITOR monitor = MonitorFromRect(&RealWorkArea, MONITOR_DEFAULTTOPRIMARY);
	MONITORINFO mi;

	memset(&mi, 0, sizeof(mi));
	mi.cbSize = sizeof(mi);
	GetMonitorInfo(monitor, &mi);
	SystemWorkArea = mi.rcMonitor; // needs to be set to monitor's resolution for proper aspect calculation

	if (bDrvOkay) {
		if ((BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) && (nVidRotationAdjust & 1)) {
			BurnDrvGetVisibleSize(&nBmapHeight, &nBmapWidth);
			BurnDrvGetAspect(&nGameAspectY, &nGameAspectX);
			BurnArtworkGetBaseSize(&nBmapHeight, &nBmapWidth);	// artwork: size the window from the 1x artwork, not the window
		} else {
			BurnDrvGetVisibleSize(&nBmapWidth, &nBmapHeight);
			BurnDrvGetAspect(&nGameAspectX, &nGameAspectY);
			BurnArtworkGetBaseSize(&nBmapWidth, &nBmapHeight);
		}

		if (nBmapWidth <= 0 || nBmapHeight <= 0) {
			return 1;
		}
	}

	nDragX = GetSystemMetrics(SM_CXDRAG) / 2;
	nDragY = GetSystemMetrics(SM_CYDRAG) / 2;

	nScrnWidth = SystemWorkArea.right - SystemWorkArea.left;
	nScrnHeight = SystemWorkArea.bottom - SystemWorkArea.top;

	nWorkWidth = RealWorkArea.right - RealWorkArea.left;
	nWorkHeight = RealWorkArea.bottom - RealWorkArea.top;

	if (nVidSelect == 2 && nVidBlitterOpt[2] & 0x0100) {								// The Software effects blitter uses a fixed size
		nMaxSize = 9;
	} else {
		if (nWindowSize) {
			nMaxSize = nWindowSize;
			if (BurnArtworkActive() == false) {
				// AKA the hires-hack - keeps hires games relatively the same
				// size as average games (256x224, .. etc)
				if (bDrvOkay && nWindowSize > 1 && nBmapWidth >= 400 && nBmapHeight >= 400) {
					// For Popeye, Hole Land and Syvalion, MCR..etc. when running Windowed: Double Size
					bprintf(PRINT_NORMAL, _T("  * Game is double-sized to begin with.\n"));
					nMaxSize--;
				}
			}
		} else {
			if (nBmapWidth < nBmapHeight) {
				if (nWorkHeight <= 600) {
					nMaxSize = 1;
				} else {
					if (nWorkHeight <= 960) {
						nMaxSize = 2;
					} else {
						if (nWorkHeight <= 1280) {
							nMaxSize = 3;
						} else {
							nMaxSize = 4;
						}
					}
				}
			} else {
				if (nWorkWidth <= 640) {
					nMaxSize = 1;
				} else {
					if (nWorkWidth <= 1152) {
						nMaxSize = 2;
					} else {
						if (nWorkWidth <= 1600) {
							nMaxSize = 3;
						} else {
							nMaxSize = 4;
						}
					}
				}
			}
		}
	}

	// Find the width and height
	w = nWorkWidth;
	h = nWorkHeight;

	// Find out how much space is taken up by the borders
	ew = GetSystemMetrics(SM_CXSIZEFRAME) << 1;
	eh = GetSystemMetrics(SM_CYSIZEFRAME) << 1;

	if (bMenuEnabled) {
		eh += GetSystemMetrics(SM_CYCAPTION);
		eh += nMenuHeight;
	} else {
		eh += 1 << 1;
		ew += 1 << 1;
	}

	if (bMenuEnabled || !bVidScanlines || nVidSelect == 2) {
		// Subtract the border space
		w -= ew;
		h -= eh;
	}

	if ((bVidCorrectAspect || bVidFullStretch) && !(nVidSelect == 2 && (nVidBlitterOpt[2] & 0x0100) == 0)) {

		int ww = w;
		int hh = h;

		do {
			if (nBmapWidth < nBmapHeight && bVidScanRotate) {
				if (ww > nBmapWidth * nMaxSize) {
					ww = nBmapWidth * nMaxSize;
				}
				if (hh > (INT64)ww * nVidScrnAspectX * nGameAspectY * nScrnHeight / (nScrnWidth * nVidScrnAspectY * nGameAspectX)) {
					hh = (INT64)ww * nVidScrnAspectX * nGameAspectY * nScrnHeight / (nScrnWidth * nVidScrnAspectY * nGameAspectX);
				}
			} else {
				if (hh > nBmapHeight * nMaxSize) {
					hh = nBmapHeight * nMaxSize;
				}
				if (ww > (INT64)hh * nVidScrnAspectY * nGameAspectX * nScrnWidth / (nScrnHeight * nVidScrnAspectX * nGameAspectY)) {
					ww = (INT64)hh * nVidScrnAspectY * nGameAspectX * nScrnWidth / (nScrnHeight * nVidScrnAspectX * nGameAspectY);
				}
			}
		} while ((ww > w || hh > h) && nMaxSize-- > 1);
		w =	ww;
		h = hh;
	} else {
		while ((nBmapWidth * nMaxSize > w || nBmapHeight * nMaxSize > h) && nMaxSize > 1) {
			nMaxSize--;
		}

		if (w > nBmapWidth * nMaxSize || h > nBmapHeight * nMaxSize) {
			w = nBmapWidth * nMaxSize;
			h = nBmapHeight * nMaxSize;
		}
	}

	if (!bDrvOkay) {
		if (w < 304) w = 304;
		if (h < 224) h = 224;
	}

	RECT rect = { 0, 0, w, h };
	VidImageSize(&rect, nBmapWidth, nBmapHeight);
	w = rect.right - rect.left + ew;
	h = rect.bottom - rect.top + eh;

	x = nWindowPosX; y = nWindowPosY;
	if (x + w > SystemWorkArea.right || y + h > SystemWorkArea.bottom) {
		// Find the midpoint for the window
		x = SystemWorkArea.left + SystemWorkArea.right;
		x /= 2;
		y = SystemWorkArea.bottom + SystemWorkArea.top;
		y /= 2;

		x -= w / 2;
		y -= h / 2;
	}

	MenuUpdate();

	if (bMaximized) {
		// At this point: game window is maximized
		// different game is selected
		// usually the game window would be re-created using the "Window Size" selection
		// -but- since the game window was maximized, it should stay that way.
		PostMessage(hScrnWnd, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
	}
	if (hBezelBitmap && bDrvOkay) {
		//bprintf(0, _T("We have bezel bitmap in ScrnSize()!  x/y/w/h %d,%d  %d,%d\n"),x,y,w,h);

#if 0
		// get dx video window positi
		RECT derp = { 0, 0, 0, 0 };
		GetClientScreenRect(hVidWnd, &derp);
		derp.top += nMenuHeight;
		VidImageSize(&derp, nVidImageWidth, nVidImageHeight);
		POINT c = { 0, 0 };
		ClientToScreen(hVidWnd, &c);
		RECT dst = { derp.left - c.x, derp.top - c.y, derp.right - c.x, derp.bottom - c.y };
		bprintf(0, _T("ScrnSize dst.left / right:  %d  %d    w h  %d  %d\n"), dst.left, dst.right, w, h);
#endif

		if (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
			// vertical game
			w = w + (w * 1.069);
		} else {
			// horiz game
			w = w + (w / 3);
		}
	}
	MoveWindow(hScrnWnd, x, y, w, h, true);

//	SetWindowPos(hScrnWnd, NULL, x, y, w, h, SWP_NOREDRAW | SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_NOZORDER);

	nWindowPosX = x; nWindowPosY = y;

	return 0;
}

#include "neocdlist.h" // IsNeoGeoCD()

int ScrnTitle()
{
	TCHAR szText[1024] = _T("");

	// Create window title
	if (bDrvOkay) {

		int nGetTextFlags = 0;
		if ((pDataRomDesc == NULL) && (nLoadMenuShowY & (1<<31))) { // (1<<31) ASCIIONLY from sel.cpp...
			nGetTextFlags = DRV_ASCIIONLY;
		}

		TCHAR* pszPosition = szText;
		TCHAR* pszName = BurnDrvGetText(DRV_FULLNAME | nGetTextFlags);

		pszPosition += _sntprintf(szText, 1024, _T(APP_TITLE) _T( " v%.20s") _T(SEPERATOR_1) _T("%s"), szAppBurnVer, pszName);
		while ((pszName = BurnDrvGetText(DRV_NEXTNAME | DRV_FULLNAME | nGetTextFlags)) != NULL) {
			if (pszPosition + _tcslen(pszName) - 1024 > szText) {
				break;
			}
			pszPosition += _stprintf(pszPosition, _T(SEPERATOR_2) _T("%s"), pszName);
		}

		if (IsCDGame()) {
			SetCDTitle();
			return 0;
		}
	} else {
		_stprintf(szText, _T(APP_TITLE) _T( " v%.20s") _T(SEPERATOR_1) _T("[%s]"), szAppBurnVer, FBALoadStringEx(hAppInst, IDS_SCRN_NOGAME, true));
	}

	SetWindowText(hScrnWnd, szText);
	return 0;
}


// Init the screen window (create it)
int ScrnInit()
{

	REBARINFO rebarInfo;
	REBARBANDINFO rebarBandInfo;
	RECT rect;
	int nWindowStyles, nWindowExStyles;

	ScrnExit();

	if (ScrnRegister() != 0) {
		return 1;
	}

	if (nVidFullscreen) {
		nWindowStyles = WS_POPUP;
		nWindowExStyles = 0;
	} else {
		if (bMenuEnabled) {
			nWindowStyles = WS_OVERLAPPEDWINDOW;
			nWindowExStyles = 0;
		} else {
			nWindowStyles = WS_MINIMIZEBOX | WS_POPUP | WS_SYSMENU | WS_THICKFRAME;
			nWindowExStyles = WS_EX_CLIENTEDGE;
		}
	}

	hScrnWnd = CreateWindowEx(nWindowExStyles, szClass, _T(APP_TITLE), nWindowStyles,
		0, 0, 0, 0,									   			// size of window
		NULL, NULL, hAppInst, NULL);


	if (hScrnWnd == NULL) {
		ScrnExit();
		return 1;
	}

	nMenuHeight = 0;
	if (!nVidFullscreen) {

		// Create the menu toolbar itself
		MenuCreate();

		// Create the toolbar
		if (bMenuEnabled) {
			// Create the Rebar control that will contain the menu toolbar
			hRebar = CreateWindowEx(WS_EX_TOOLWINDOW,
				REBARCLASSNAME, NULL,
				RBS_BANDBORDERS | CCS_NOPARENTALIGN | CCS_NODIVIDER | WS_BORDER | WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_VISIBLE,
				0, 0, 0, 0,
				hScrnWnd, NULL, hAppInst, NULL);

			HMODULE hUxTheme = LoadLibrary(L"uxtheme.dll");
			if (hUxTheme) {
				SetWindowThemeFn pSetWindowTheme = 
					(SetWindowThemeFn)GetProcAddress(hUxTheme, "SetWindowTheme");
				if (pSetWindowTheme) {
					pSetWindowTheme(hRebar, L"", L"");
				}
				FreeLibrary(hUxTheme);
			}


			rebarInfo.cbSize = sizeof(REBARINFO);
			rebarInfo.fMask = 0;
			rebarInfo.himl = NULL;

			SendMessage(hRebar, RB_SETBARINFO, 0, (LPARAM)&rebarInfo);

			//SendMessage(hRebar, RB_SETBKCOLOR, 0, (LPARAM)RGB(0, 255, 0));

			//Add the menu toolbar to the rebar
			GetWindowRect(hMenubar, &rect);

			rebarBandInfo.cbSize		= sizeof(REBARBANDINFO);
			rebarBandInfo.fMask			= RBBIM_CHILD | RBBIM_CHILDSIZE | RBBIM_SIZE | RBBIM_STYLE | RBBIM_COLORS;// | RBBIM_BACKGROUND;
			rebarBandInfo.fStyle		= 0;//RBBS_GRIPPERALWAYS;// | RBBS_FIXEDBMP;
			rebarBandInfo.hwndChild		= hMenubar;
			rebarBandInfo.cxMinChild	= 100;
			rebarBandInfo.cyMinChild	= ((SendMessage(hMenubar, TB_GETBUTTONSIZE, 0, 0)) >> 16) + 1;
			rebarBandInfo.cx			= rect.right - rect.left;
    		rebarBandInfo.clrBack    = uiBackGroundColor;

			SendMessage(hRebar, RB_INSERTBAND, (WPARAM)-1, (LPARAM)&rebarBandInfo);

			GetWindowRect(hRebar, &rect);
			nMenuHeight = rect.bottom - rect.top;

		}

		ScrnTitle();
		ScrnSize();
	}

	return 0;
}

// Exit the screen window (destroy it)
int ScrnExit()
{
	// Ensure the window is destroyed
	DeActivateChat();

	if (hRebar) {
		DestroyWindow(hRebar);
		hRebar = NULL;
	}

	if (hScrnWnd) {
		DestroyWindow(hScrnWnd);
		hScrnWnd = NULL;
	}

	UnregisterClass(szClass, hAppInst);		// Unregister the scrn class

	MenuDestroy();

	return 0;
}

void Reinitialise()
{
	POST_INITIALISE_MESSAGE;
	VidReInitialise();
}

// Reinit's video with new resolution and/or aspect ratio.
// Note: doesn't re-create window like Reinitialise()
void ReinitialiseVideo()
{
	VidReInitialise();
	VidInit();
	ScrnSize();
}
