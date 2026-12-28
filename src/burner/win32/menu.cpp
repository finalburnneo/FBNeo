// Menu handling

#include "burner.h"
#include "burn_soundtrack.h"
#define TBCDRF_USECDCOLORS      0x00800000 // adding constant so NM_CUSTOMDRAW doesnt get ignored
#define MFT_STRING          MF_STRING       
#define MFT_SEPARATOR       MF_SEPARATOR    

#ifdef _MSC_VER
// #include <winable.h>
#endif

#define FILTER_LAST             37 // last filter in vid_softfx.h/.cpp

int nOtherRes = 0;

HMENU hMenu = NULL;
HMENU hMenuPopup = NULL;
HWND hMenubar = NULL;			  			// Handle to the Toolbar control comprising the menu
static HMENU hBlitterMenu[8] = {NULL, };	// Handles to the blitter-specific sub-menus
static HMENU hD3D11RecentMenu = NULL;		// "Recent shaders" sub-menu of the Direct3D 11 blitter
static HMENU hArtworkMenu = NULL;			// "Video > Artwork" sub-menu
static HMENU hSoundtrackMenu = NULL;		// "Audio > Soundtrack" sub-menu

// Find the (sub) menu that contains the item nID
static HMENU MenuFindItemParent(HMENU hParent, UINT nID)
{
	if (hParent == NULL) {
		return NULL;
	}
	for (int i = 0; i < GetMenuItemCount(hParent); i++) {
		if (GetMenuItemID(hParent, i) == nID) {
			return hParent;
		}
		HMENU hFound = MenuFindItemParent(GetSubMenu(hParent, i), nID);
		if (hFound) {
			return hFound;
		}
	}
	return NULL;
}

// "Artwork" sub-menu item text from a layout name ('_' shown as ' ')
static void MenuArtworkName(TCHAR* szItem, const char* szName)
{
	_sntprintf(szItem, 127, _T("%s"), ANSIToTCHAR(szName, NULL, 0));
	szItem[127] = 0;
	for (TCHAR* p = szItem; *p; p++) if (*p == _T('_')) *p = _T(' ');
}

static const int nArtworkMaxHeights[5] = { 720, 1080, 1440, 2160, 4320 };

// Rebuild the "Artwork" sub-menu: on/off, the running game's views and parts
// (MAME layout collections: overlay, backdrop, bezel, marquee, control panel...),
// the defaults for games that haven't been set up yet, and the size options
static void MenuUpdateArtwork()
{
	if (hArtworkMenu == NULL) {
		return;
	}

	while (GetMenuItemCount(hArtworkMenu) > 0) {
		DeleteMenu(hArtworkMenu, 0, MF_BYPOSITION);		// also destroys the sub-menus
	}

	TCHAR szItem[128];

	AppendMenu(hArtworkMenu, MF_STRING | (bBurnArtworkEnable ? MF_CHECKED : MF_UNCHECKED), MENU_ARTWORK_ENABLE, _T("&Use artwork"));
	AppendMenu(hArtworkMenu, MF_SEPARATOR, 0, NULL);

	// the running game
	if (!bDrvOkay || !BurnArtworkActive()) {
		AppendMenu(hArtworkMenu, MF_STRING | MF_GRAYED, MENU_ARTWORK_NONE, (bDrvOkay && bBurnArtworkEnable) ? _T("(no artwork for this game)") : _T("(no artwork loaded)"));
	} else {
		int nViews = BurnArtworkGetViewCount();
		if (nViews > 1) {
			for (int i = 0; i < nViews && i < 32; i++) {
				MenuArtworkName(szItem, BurnArtworkGetViewName(i));
				AppendMenu(hArtworkMenu, MF_STRING, MENU_ARTWORK_VIEW + i, szItem);
			}
			CheckMenuRadioItem(hArtworkMenu, MENU_ARTWORK_VIEW, MENU_ARTWORK_VIEW + ((nViews < 32) ? nViews : 32) - 1, MENU_ARTWORK_VIEW + BurnArtworkGetView(), MF_BYCOMMAND);
			AppendMenu(hArtworkMenu, MF_SEPARATOR, 0, NULL);
		}

		int nToggles = BurnArtworkGetToggleCount();
		for (int i = 0; i < nToggles && i < 32; i++) {
			MenuArtworkName(szItem, BurnArtworkGetToggleName(i));
			AppendMenu(hArtworkMenu, MF_STRING | (BurnArtworkGetToggle(i) ? MF_CHECKED : MF_UNCHECKED), MENU_ARTWORK_TOGGLE + i, szItem);
		}
		if (nToggles == 0) {
			AppendMenu(hArtworkMenu, MF_STRING | MF_GRAYED, MENU_ARTWORK_NONE, _T("(nothing to switch in this view)"));
		}

		AppendMenu(hArtworkMenu, MF_STRING, MENU_ARTWORK_RESET, _T("&Reset this game to the defaults"));
	}
	AppendMenu(hArtworkMenu, MF_SEPARATOR, 0, NULL);

	// defaults, for games without their own config/games/<game>_art.ini
	HMENU hDefaults = CreatePopupMenu();
	const TCHAR* szParts[5] = { _T("&Marquee"), _T("&Overlay"), _T("&Backdrop"), _T("B&ezel"), _T("&Control panel") };
	for (int i = 0; i < 5; i++) {
		AppendMenu(hDefaults, MF_STRING | ((nBurnArtworkDefaults & (1 << i)) ? MF_CHECKED : MF_UNCHECKED), MENU_ARTWORK_DEF + i, szParts[i]);
	}
	AppendMenu(hDefaults, MF_SEPARATOR, 0, NULL);

	HMENU hDefView = CreatePopupMenu();
	for (int i = 0; i < 8; i++) {
		_sntprintf(szItem, 127, (i == 0) ? _T("View &%d (the layout's first)") : _T("View &%d"), i + 1);
		szItem[127] = 0;
		AppendMenu(hDefView, MF_STRING, MENU_ARTWORK_DEFVIEW + i, szItem);
	}
	CheckMenuRadioItem(hDefView, MENU_ARTWORK_DEFVIEW, MENU_ARTWORK_DEFVIEW + 7, MENU_ARTWORK_DEFVIEW + ((nBurnArtworkView >= 0 && nBurnArtworkView < 8) ? nBurnArtworkView : 0), MF_BYCOMMAND);
	AppendMenu(hDefaults, MF_POPUP, (UINT_PTR)hDefView, _T("Default &view"));

	AppendMenu(hArtworkMenu, MF_POPUP, (UINT_PTR)hDefaults, _T("&Defaults (games not set up yet)"));

	// size
	HMENU hSize = CreatePopupMenu();
	AppendMenu(hSize, MF_STRING, MENU_ARTWORK_SCALE + 0, _T("&Match the window / fullscreen (sharpest)"));
	for (int i = 1; i <= 4; i++) {
		_sntprintf(szItem, 127, _T("Game screen at &%dx"), i);
		szItem[127] = 0;
		AppendMenu(hSize, MF_STRING, MENU_ARTWORK_SCALE + i, szItem);
	}
	AppendMenu(hSize, MF_STRING, MENU_ARTWORK_SCALE + 5, _T("&Largest whole size that fits the max. height"));
	int nScaleItem = (nBurnArtworkScale < 0) ? 0 : ((nBurnArtworkScale == 0) ? 5 : ((nBurnArtworkScale > 4) ? 4 : nBurnArtworkScale));
	CheckMenuRadioItem(hSize, MENU_ARTWORK_SCALE, MENU_ARTWORK_SCALE + 5, MENU_ARTWORK_SCALE + nScaleItem, MF_BYCOMMAND);
	AppendMenu(hSize, MF_SEPARATOR, 0, NULL);

	HMENU hMaxHeight = CreatePopupMenu();
	int nMaxItem = -1;
	for (int i = 0; i < 5; i++) {
		_sntprintf(szItem, 127, _T("%d"), nArtworkMaxHeights[i]);
		szItem[127] = 0;
		AppendMenu(hMaxHeight, MF_STRING, MENU_ARTWORK_MAXH + i, szItem);
		if (nBurnArtworkMaxHeight == nArtworkMaxHeights[i]) nMaxItem = i;
	}
	if (nMaxItem >= 0) {
		CheckMenuRadioItem(hMaxHeight, MENU_ARTWORK_MAXH, MENU_ARTWORK_MAXH + 4, MENU_ARTWORK_MAXH + nMaxItem, MF_BYCOMMAND);
	} else {
		_sntprintf(szItem, 127, _T("Other (%d, set in the .ini)"), nBurnArtworkMaxHeight);
		szItem[127] = 0;
		AppendMenu(hMaxHeight, MF_STRING | MF_GRAYED | MF_CHECKED, MENU_ARTWORK_NONE, szItem);
	}
	AppendMenu(hSize, MF_POPUP, (UINT_PTR)hMaxHeight, _T("Maximum &height (lower = faster)"));

	AppendMenu(hArtworkMenu, MF_POPUP, (UINT_PTR)hSize, _T("&Size"));
}

// Rebuild the list of recently used Direct3D 11 shaders
static void MenuUpdateD3D11Shaders()
{
	if (hD3D11RecentMenu) {
		while (GetMenuItemCount(hD3D11RecentMenu) > 0) {
			DeleteMenu(hD3D11RecentMenu, 0, MF_BYPOSITION);
		}

		int nItems = 0;
		for (int i = 0; i < D3D11_SHADER_MRU_SIZE; i++) {
			const TCHAR* szPath = szVidD3D11ShaderMRU[i];
			if (szPath[0] == 0) {
				continue;
			}

			// "&1  name.cgp<tab>folder"
			const TCHAR* pName = szPath;
			for (const TCHAR* p = szPath; *p; p++) {
				if (*p == _T('\\') || *p == _T('/')) pName = p + 1;
			}
			TCHAR szFolder[MAX_PATH] = _T("");
			if (pName > szPath + 1) {
				int nLen = (int)(pName - szPath) - 1;
				const TCHAR* pFolder = szPath;
				for (int k = 0; k < nLen; k++) {
					if (szPath[k] == _T('\\') || szPath[k] == _T('/')) pFolder = szPath + k + 1;
				}
				int nFolderLen = (int)(szPath + nLen - pFolder);
				if (nFolderLen > 0 && nFolderLen < MAX_PATH) {
					_tcsncpy(szFolder, pFolder, nFolderLen);
					szFolder[nFolderLen] = 0;
				}
			}

			TCHAR szItem[MAX_PATH * 2];
			_sntprintf(szItem, MAX_PATH * 2, _T("&%d  %s\t%s"), (i + 1) % 10, pName, szFolder);
			szItem[MAX_PATH * 2 - 1] = 0;

			UINT nFlags = MF_STRING;
			if (_tcsicmp(szPath, szVidD3D11Shader) == 0) {
				nFlags |= MF_CHECKED;
			}
			AppendMenu(hD3D11RecentMenu, nFlags, MENU_D3D11_SHADER_MRU + i, szItem);
			nItems++;
		}

		if (nItems == 0) {
			AppendMenu(hD3D11RecentMenu, MF_STRING | MF_GRAYED, MENU_D3D11_SHADER_MRU, _T("(empty)"));
		} else {
			AppendMenu(hD3D11RecentMenu, MF_SEPARATOR, 0, NULL);
			AppendMenu(hD3D11RecentMenu, MF_STRING, MENU_D3D11_SHADER_MRU_CLEAR, _T("Clear this list"));
		}
	}

	CheckMenuItem(hMenu, MENU_D3D11_SHADER_NONE, szVidD3D11Shader[0] ? MF_UNCHECKED : MF_CHECKED);
	EnableMenuItem(hMenu, MENU_D3D11_SHADER_PARAMS, (VidD3D11ShaderParamCount() > 0) ? (MF_ENABLED | MF_BYCOMMAND) : (MF_GRAYED | MF_BYCOMMAND));
}
static HMENU hAudioPluginMenu[8] = {NULL, };

bool bMenuDisplayed = false;
bool bModelessMenu  = false;
bool bAdaptivepopup = false;

bool szPrevGamesNeedsUpdate = true;

int nLastMenu = 0;
static int nRecursions = -1;
static HMENU hCurrentMenu;
static int nCurrentItem;
static int nCurrentItemFlags;

int nMenuHeight = 0;
int nWindowSize = 0;
int nScreenSize = 0;
int nScreenSizeHor = 0;
int nScreenSizeVer = 0;

TCHAR szPrevGames[SHOW_PREV_GAMES][64];

static HHOOK hMenuHook;

static bool bTest = false;
static RECT PopupRect = { 0,0,0,0, };

UINT aMenuFTypeFlagsArray[]  = { MFT_STRING, MFT_SEPARATOR, MFT_RADIOCHECK, MFT_RIGHTJUSTIFY };
UINT aMenuFStateFlagsArray[] = { MFS_CHECKED, MFS_GRAYED, MFS_DEFAULT};

bool checkMenuItemFlag(UINT iMenuItemFMask, UINT iMaskTypeFlag)
{
	return (iMenuItemFMask & iMaskTypeFlag) != 0;
}

static INT32 GetCurrentMonitorHigh() {
	HMONITOR hMonitor = MonitorFromWindow(hScrnWnd, MONITOR_DEFAULTTONEAREST);
	if (NULL == hMonitor) return -1;

	MONITORINFO monitorInfo = { 0 };
	monitorInfo.cbSize = sizeof(MONITORINFO);
	if (!GetMonitorInfo(hMonitor, &monitorInfo)) return -1;

	return monitorInfo.rcMonitor.bottom;
}

//In order to properly clean up the currentMenuInfo structs created to handle owner Drawn components it is necessary to iterate over all the menus and clean 
//the mii.dwItemData variable
void CleanUpMenuInfos(HMENU hMenu)
{
	MENUINFO mi = { sizeof(MENUINFO) };
	int count = GetMenuItemCount(hMenu);
	for (int i = 0; i < count; i++) {
		HMENU hSub = GetSubMenu(hMenu, i);
		if(hSub)
		{
			CleanUpMenuInfos(hSub);
		}

		MENUITEMINFO mii = { sizeof(MENUITEMINFO) };

        mii.fMask = MIIM_FTYPE | MIIM_DATA;
        if (!GetMenuItemInfo(hMenu, i, TRUE, &mii))
            continue;

		if ((mii.fType & MFT_OWNERDRAW) && mii.dwItemData != 0)
		{
			delete (CurrentItemInfo*)mii.dwItemData;
			mii.fMask = MIIM_DATA;  
            mii.dwItemData = 0;
            SetMenuItemInfo(hMenu, i, TRUE, &mii);
		}

	}
}

void ApplyMenuBackground(HMENU hMenu, HBRUSH hbr)
{
    MENUINFO mi = { sizeof(MENUINFO) };
    mi.fMask   = MIM_BACKGROUND;
    mi.hbrBack = hbr;
    SetMenuInfo(hMenu, &mi);

    int count = GetMenuItemCount(hMenu);
	int aMenuTypeFlagsArraySize   = sizeof(aMenuFTypeFlagsArray)  / sizeof(UINT);
	int aMenuFStateFlagsArraySize = sizeof(aMenuFStateFlagsArray) / sizeof(UINT);

    for (int i = 0; i < count; i++) {
		HMENU hSub = GetSubMenu(hMenu, i);

        MENUITEMINFO mii = { sizeof(MENUITEMINFO) };
        mii.fMask = MIIM_FTYPE | MIIM_DATA;
        GetMenuItemInfo(hMenu, i, TRUE, &mii); 

		MENUITEMINFO miiState = { sizeof(MENUITEMINFO) };
		miiState.fMask = MIIM_STATE;
		GetMenuItemInfo(hMenu, i, TRUE, &miiState);

		UINT ItemTypeFlag = 0;
		UINT ItemStateFlag = 0;

		for(int currentTypeFlag = 0; currentTypeFlag < aMenuTypeFlagsArraySize; currentTypeFlag++)
		{
			if(checkMenuItemFlag(mii.fType, aMenuFTypeFlagsArray[currentTypeFlag]))
			{
				ItemTypeFlag |= aMenuFTypeFlagsArray[currentTypeFlag];
			}
		}

		for(int currentStateFlag = 0; currentStateFlag < aMenuFStateFlagsArraySize; currentStateFlag++)
		{
			if(checkMenuItemFlag(miiState.fState, aMenuFStateFlagsArray[currentStateFlag]))
			{
				ItemStateFlag |= aMenuFStateFlagsArray[currentStateFlag];
			}
		}

		//drawing checkmarks requires us to keep track of a combinantion of bitFlags
		bool isRadioCheck = (ItemTypeFlag & MFT_RADIOCHECK) != 0;
		
		//in order to make the toggle background follow the ui color we must bring responsibility to the owner 
		//to do this while still telling windows to draw the menuItem it was necessary to create a struct holding the currentMenu item info
		CurrentItemInfo* currentMenuInfo = new CurrentItemInfo();

		currentMenuInfo->menuItemTypeFlag = ItemTypeFlag;
		currentMenuInfo->menuItemStateFlag = ItemStateFlag;
		currentMenuInfo->itemHasCheckMark = !isRadioCheck;		

        TCHAR szText[256] = { 0 };
        MENUITEMINFO miiText = { sizeof(MENUITEMINFO) };
        miiText.fMask = MIIM_STRING;
        miiText.dwTypeData = szText;
        miiText.cch = 256;
        GetMenuItemInfo(hMenu, i, TRUE, &miiText);
		// _tcscpy_s() don't work on winXP
		// _tcscpy_s(currentMenuInfo->sText, _countof(currentMenuInfo->sText), szText);
		_tcsncpy(currentMenuInfo->sText, szText, _countof(currentMenuInfo->sText) - 1);
		currentMenuInfo->sText[_countof(currentMenuInfo->sText) - 1] = 0;

        mii.fType    |= MFT_OWNERDRAW;
        mii.dwItemData = (ULONG_PTR)currentMenuInfo; 
        SetMenuItemInfo(hMenu, i, TRUE, &mii);

        if (hSub) {
            ApplyMenuBackground(hSub, hbr);
        }
    }
}

static LRESULT CALLBACK MenuHook(INT32 nCode, WPARAM wParam, LPARAM lParam)
{
	switch (((MSG*)lParam)->message) {
		case WM_MOUSEMOVE: {				// Translate coordinates to menubar client coordinates
			if (bAdaptivepopup && bTest) {	// Test the actual RECT after the MENU pop-up
				HMENU hPopupMenu = GetSubMenu(hMenu, nLastMenu);
				INT32 nMenuCount = GetMenuItemCount(hPopupMenu);
				RECT itemRect    = { 0,0,0,0 };

				GetMenuItemRect(NULL, hPopupMenu, 0, &itemRect);
				PopupRect.left   = itemRect.left;
				PopupRect.top    = itemRect.top;
				GetMenuItemRect(NULL, hPopupMenu, nMenuCount - 1, &itemRect);
				PopupRect.right  = itemRect.right;
				PopupRect.bottom = itemRect.bottom;

				EndMenu();					// Close the menu immediately after the test
				return 1;
			}

			RECT rect;
			POINT point = { GET_X_LPARAM(((MSG*)lParam)->lParam), GET_Y_LPARAM(((MSG*)lParam)->lParam) };

			GetWindowRect(hMenubar, &rect);

			if (point.x >= rect.left && point.y >= rect.top && point.x < rect.right && point.y < rect.bottom) {
				RECT buttonrect;
				SendMessage(hMenubar, TB_GETITEMRECT, nLastMenu, (LPARAM)&buttonrect);

				if (!(point.x >= rect.left + buttonrect.left && point.y >= rect.top + buttonrect.top && point.x < rect.left + buttonrect.right && point.y < rect.top + buttonrect.bottom)) {

					bool bRet = false, bLoop = true;
					RECT subitemRect = { 0,0,0,0 }, submenuRect = { 0,0,0,0 };

					for (INT32 i = 0; i < 6; i++) {
						if (!bLoop) break;

						//	1st level pop-up menu
						HMENU h1stMenu = GetSubMenu(hMenu, i);
						if (NULL== h1stMenu)
							continue;

						const INT32 n1stcnt = GetMenuItemCount(h1stMenu);

						// Adaptive Orientation popup menus have collapsed attributes and have been designed to circumvent triggering
						if (!bAdaptivepopup) {
							if (!GetMenuItemRect(NULL, h1stMenu, n1stcnt - 1, &subitemRect))
								continue;

							submenuRect.right  = subitemRect.right;
							submenuRect.bottom = subitemRect.bottom;
							GetMenuItemRect(NULL, h1stMenu, 0, &subitemRect);
							submenuRect.left   = subitemRect.left;
							submenuRect.top    = subitemRect.top;

							if (PtInRect(&submenuRect, point)) {
								bRet = true;
								break;
							}
						}

						for (INT32 j = 0; j < n1stcnt; j++) {
							if (!bLoop) break;

							//	2nd level pop-up menu
							HMENU h2ndMenu = GetSubMenu(h1stMenu, j);
							if (NULL == h2ndMenu)
								continue;

							const INT32 n2ndcnt = GetMenuItemCount(h2ndMenu);

							if (!GetMenuItemRect(NULL, h2ndMenu, n2ndcnt - 1, &subitemRect))
								continue;

							submenuRect.right  = subitemRect.right;
							submenuRect.bottom = subitemRect.bottom;
							GetMenuItemRect(NULL, h2ndMenu, 0, &subitemRect);
							submenuRect.left   = subitemRect.left;
							submenuRect.top    = subitemRect.top;

							if (PtInRect(&submenuRect, point)) {
								bRet = true, bLoop = false;
								break;
							}

							for (INT32 k = 0; k < n1stcnt; k++) {
								//	3rd level pop-up menu
								HMENU h3rdMenu = GetSubMenu(h2ndMenu, k);
								if (NULL == h3rdMenu)
									continue;

								const INT32 n3rdcnt = GetMenuItemCount(h3rdMenu);

								if (!GetMenuItemRect(NULL, h3rdMenu, n3rdcnt - 1, &subitemRect))
									continue;

								submenuRect.right  = subitemRect.right;
								submenuRect.bottom = subitemRect.bottom;
								GetMenuItemRect(NULL, h3rdMenu, 0, &subitemRect);
								submenuRect.left   = subitemRect.left;
								submenuRect.top    = subitemRect.top;

								if (PtInRect(&submenuRect, point)) {
									bRet = true, bLoop = false;
									break;
								}
							}
						}
					}

					if (!bRet) {
						SendNotifyMessage(hMenubar, WM_MOUSEMOVE, wParam, MAKELONG(point.x - rect.left, point.y - rect.top));
					}
				}
			}
			break;
		}
#if 0
		// This is a troublemaker, no need.
		case WM_LBUTTONDOWN: {
			RECT rect;
			RECT buttonrect;
			POINT point = {GET_X_LPARAM(((MSG*)lParam)->lParam), GET_Y_LPARAM(((MSG*)lParam)->lParam)};

			GetWindowRect(hMenubar, &rect);
			SendMessage(hMenubar, TB_GETITEMRECT, nLastMenu, (LPARAM)&buttonrect);
			// If the button is pressed over the currently selected menu title, eat the message and close the menu
			if (point.x >= rect.left + buttonrect.left && point.y >= rect.top + buttonrect.top && point.x < rect.left + buttonrect.right && point.y < rect.top + buttonrect.bottom) {
				PostMessage(hMenubar, WM_CANCELMODE, 0, 0);
				EndMenu();
				return 1;
			}
			break;
		}
#endif
	}
	MenuHandleKeyboard((MSG*)lParam);

	return CallNextHookEx(hMenuHook, nCode, wParam, lParam);
}

void DisplayPopupMenu(int nMenu)
{
	if (bMenuDisplayed) {
		EndMenu();
		if (nLastMenu != nMenu) {
			PostMessage(hScrnWnd, UM_DISPLAYPOPUP, nMenu, 0);
		}
	} else {
		HMENU hPopupMenu = GetSubMenu(hMenu, nMenu);
		RECT clientRect;
		RECT buttonRect;

		//USER TOGGLED ON EXPERIMENTAL LIGHT AND DARK MODE
		//FOR MORE INFO CHECK EVENTS MENU_UI_LIGHT_MODE && MENU_UI_DARK_MODE
		if(uiOwnerDrawActive)
		{
			COLORREF color = uiMenuItemColor;
			HBRUSH hbrColor = CreateSolidBrush(color);

			ApplyMenuBackground(hPopupMenu, hbrColor);
		}


		nLastMenu         = nMenu;
		nRecursions       = 0;
		nCurrentItemFlags = 0;

		GetWindowRect(hMenubar, &clientRect);
		SendMessage(hMenubar, TB_GETITEMRECT, nMenu, (LPARAM)&buttonRect);

		memset(&PopupRect, 0, sizeof(RECT));

		if (!bModelessMenu) {
			hMenuHook = SetWindowsHookEx(WH_MSGFILTER, MenuHook, NULL, GetCurrentThreadId());
		}
		bTest = true;						// Test the actual RECT after the MENU pop-up
		TrackPopupMenuEx(hPopupMenu, TPM_LEFTALIGN | TPM_TOPALIGN, clientRect.left + buttonRect.left, clientRect.top + buttonRect.bottom, hScrnWnd, NULL);

		if (bAdaptivepopup) {
			RECT workArea = { 0,0,0,0 };
			SystemParametersInfo(SPI_GETWORKAREA, 0, &workArea, 0);

			const INT32 nMonitorHigh = GetCurrentMonitorHigh();
			const INT32 nTaskBar = nMonitorHigh - workArea.bottom;
			const INT32 nPopupHigh = PopupRect.bottom - PopupRect.top;
			INT32 nCy = clientRect.top + buttonRect.bottom;
			INT32 nToBottom = nMonitorHigh - nCy;
			if (workArea.bottom < nMonitorHigh)	// Taskbar at bottom
				nToBottom -= nTaskBar;

			INT32 nToTop = clientRect.top + buttonRect.top;
			if (workArea.top > 0)				// Taskbar on top
				nToTop -= nTaskBar;

			UINT32 uFlags = TPM_LEFTALIGN;
			MENUINFO mi = { sizeof(MENUINFO) };
			GetMenuInfo(hPopupMenu, &mi);
			if (!(mi.fMask & MIM_MAXHEIGHT)) {
				mi.fMask |= MIM_MAXHEIGHT;
			}
			mi.cyMax = 0;

			// The menu height is greater than the remaining height at the bottom of the workspace
			// Actual testing revealed that the automatic switching of the system occurred 6 pixels in advance
			if (nPopupHigh > (nToBottom - 6)) {
				uFlags |= TPM_BOTTOMALIGN;
				nCy = clientRect.top + buttonRect.top;

				// The menu height is greater than the remaining height of the top of the workspace
				// The maximum height of the menu when collapsed is the remaining height of the top of the workspace
				if (nPopupHigh > nToTop)
					mi.cyMax = nToTop;
			}
			else {
				uFlags |= TPM_TOPALIGN;
			}
			SetMenuInfo(hPopupMenu, &mi);
			bTest = false;						// Officially open the menu
			TrackPopupMenuEx(hPopupMenu, uFlags, clientRect.left + buttonRect.left, nCy, hScrnWnd, NULL);
		}

		if (!bModelessMenu) {
			UnhookWindowsHookEx(hMenuHook);
		}

		if (uiOwnerDrawActive) {
			CleanUpMenuInfos(hPopupMenu);
		}

	}
}

int OnNotify(HWND, int, NMHDR* lpnmhdr)		// HWND hwnd, int id, NMHDR* lpnmhdr
{
	switch (((TBNOTIFY*)lpnmhdr)->hdr.code) {

		case TBN_DROPDOWN: {
			if (!bMenuDisplayed || ((TBNOTIFY*)lpnmhdr)->iItem - MENU_MENU_0 != nLastMenu) {
				DisplayPopupMenu(((TBNOTIFY*)lpnmhdr)->iItem - MENU_MENU_0);
				nLastMenu = ((TBNOTIFY*)lpnmhdr)->iItem - MENU_MENU_0;
			}
			return TBDDRET_DEFAULT;
		}

		//adds a custom draw event to change the text font color in the button bar
		case NM_CUSTOMDRAW: {
			LPNMTBCUSTOMDRAW lpnmtbcd = (LPNMTBCUSTOMDRAW)lpnmhdr;
			switch (lpnmtbcd->nmcd.dwDrawStage) {
				case CDDS_PREPAINT:
					return CDRF_NOTIFYITEMDRAW;

				case CDDS_ITEMPREPAINT:
					lpnmtbcd->clrText = (COLORREF) uiTextFontColor; 
					return TBCDRF_USECDCOLORS;
			}
			return CDRF_DODEFAULT;
		}

		case TBN_HOTITEMCHANGE: {
			int nItem = ((NMTBHOTITEM*)lpnmhdr)->idNew;

			// If a menu is being displayed, close it and display the new one
			if (bMenuDisplayed) {
				if (nItem) {
					if (nItem - MENU_MENU_0 != nLastMenu) {
						DisplayPopupMenu(nItem - MENU_MENU_0);
						return 1;
					}
				}
			} else {
				nLastMenu = nItem - MENU_MENU_0;
				if (!nItem && !bAltPause) {
					GameInpCheckMouse();
				}
				return 0;
			}
		}
	}
	return 0;
}

int OnMenuSelect(HWND, HMENU, int nItem, HMENU, UINT nFlags)
{
//	printf("WM_MENUSELECT: %4i, %08x\n", nItem, nFlags);
	nCurrentItem = nItem;
	nCurrentItemFlags = nFlags;
	return 0;
}

// Rebuild the "Soundtrack" sub-menu: the running game's soundtracks.
// A game can have a music menu of its own, so read the selection when the menu opens.
static void MenuUpdateSoundtrack()
{
	while (GetMenuItemCount(hSoundtrackMenu) > 0) {
		DeleteMenu(hSoundtrackMenu, 0, MF_BYPOSITION);		// also destroys the sub-menu
	}

	int nCount = bDrvOkay ? BurnSoundtrackGetCount() : 0;
	if (nCount == 0) {
		AppendMenu(hSoundtrackMenu, MF_STRING | MF_GRAYED, MENU_SOUNDTRACK_NONE, bDrvOkay ? _T("(no soundtrack for this game)") : _T("(no soundtrack loaded)"));
		return;
	}

	if (nCount > 64) nCount = 64;
	for (int i = 0; i < nCount; i++) {
		WCHAR* pszName = wstring_from_utf8(BurnSoundtrackGetName(i));
		WCHAR szItem[128];
		int n = 0;
		for (int j = 0; pszName && pszName[j] && n < 126; j++) {
			if (pszName[j] == L'&') szItem[n++] = L'&';		// not a shortcut
			szItem[n++] = pszName[j];
		}
		szItem[n] = 0;
		free(pszName);
		AppendMenuW(hSoundtrackMenu, MF_STRING, MENU_SOUNDTRACK + i, szItem);
		if (i == 0 && nCount > 1) AppendMenu(hSoundtrackMenu, MF_SEPARATOR, 0, NULL);
	}
	CheckMenuRadioItem(hSoundtrackMenu, MENU_SOUNDTRACK, MENU_SOUNDTRACK + nCount - 1, MENU_SOUNDTRACK + BurnSoundtrackGetSelected(), MF_BYCOMMAND);
	AppendMenu(hSoundtrackMenu, MF_SEPARATOR, 0, NULL);

	HMENU hVolume = CreatePopupMenu();
	for (int i = 0; i < 4; i++) {
		TCHAR szItem[16];
		_stprintf(szItem, _T("%d%%"), 75 + 25 * i);
		AppendMenu(hVolume, MF_STRING, MENU_SOUNDTRACK_VOLUME + i, szItem);
	}
	CheckMenuRadioItem(hVolume, MENU_SOUNDTRACK_VOLUME, MENU_SOUNDTRACK_VOLUME + 3, MENU_SOUNDTRACK_VOLUME + (BurnSoundtrackGetVolume() - 75) / 25, MF_BYCOMMAND);
	AppendMenu(hSoundtrackMenu, MF_POPUP, (UINT_PTR)hVolume, _T("Pack &volume"));
}

int OnInitMenuPopup(HWND, HMENU hNewMenuPopup, UINT, BOOL bWindowsMenu)
{
	if (!bWindowsMenu) {
		if (hSoundtrackMenu && hNewMenuPopup == hSoundtrackMenu) MenuUpdateSoundtrack();
		if (!nRecursions) {
			bMenuDisplayed = true;
			SendMessage(hMenubar, TB_PRESSBUTTON, nLastMenu + MENU_MENU_0, MAKELONG(1, 0));
			hCurrentMenu = hNewMenuPopup;
		}
		nRecursions++;
	}
	return 0;
}

int OnUnInitMenuPopup(HWND, HMENU, UINT, BOOL)
{
	if (nRecursions <= 1) {
		bMenuDisplayed = false;
		SendMessage(hMenubar, TB_PRESSBUTTON, nLastMenu + MENU_MENU_0, MAKELONG(0, 0));
		if(!bAltPause) {
			if (bRunPause) {
				bRunPause = 0;
			}
			GameInpCheckMouse();
		}
	}
	nRecursions--;

	return 0;
}

bool MenuHandleKeyboard(MSG* Msg)
{
	static bool bProcessAltKeyUp = true;

	if (!bMenuEnabled) {
		return 0;
	}

	if (Msg->message == WM_KEYDOWN) {
		switch (Msg->wParam) {
			case VK_ESCAPE: {
				if (bMenuDisplayed) {
					if (nRecursions > 1) {
						break;
					} else {
						EndMenu();
						SendMessage(hMenubar, TB_SETHOTITEM, nLastMenu, 0);
						return 1;
					}
				} else {
					if (SendMessage(hMenubar, TB_GETHOTITEM, 0, 0) != -1) {
						SendMessage(hMenubar, TB_SETHOTITEM, (WPARAM)-1, 0);
						if (!bAltPause) {
							GameInpCheckMouse();
						}
						return 1;
					}
				}
				break;
			}
			case VK_LEFT: {
				int nItem;
				if (bMenuDisplayed) {
					if (nRecursions > 1) {
						break;
					} else {
						nItem = nLastMenu;
					}
				} else {
					nItem = SendMessage(hMenubar, TB_GETHOTITEM, 0, 0);
				}
				if (nItem != -1) {
					if (nItem) {
						nItem -= 1;
					} else {
						nItem = 5;
					}
					SendMessage(hMenubar, TB_SETHOTITEM, (WPARAM)nItem, 0);
					return 1;
				}
				break;
			}
			case VK_RIGHT: {
				int nItem;
				if (bMenuDisplayed) {
					if (nCurrentItemFlags & MF_POPUP) {
						break;
					} else {
						nItem = nLastMenu;
					}
				} else {
					nItem = SendMessage(hMenubar, TB_GETHOTITEM, 0, 0);
				}
				if (nItem != -1) {
					if (nItem != 5) {
						nItem += 1;
					} else {
						nItem = 0;
					}
					SendMessage(hMenubar, TB_SETHOTITEM, (WPARAM)nItem, 0);
					return 1;
				}
				break;
			}
			case VK_UP: {
				if (!bMenuDisplayed) {
					int nItem = SendMessage(hMenubar, TB_GETHOTITEM, 0, 0);
					if (nItem == -1) {
						break;
					} else {
						SendMessage(hMenubar, TB_SETHOTITEM, (WPARAM)-1, 0);
						DisplayPopupMenu(nItem);
						return 1;
					}
				}
				break;
			}
			case VK_DOWN: {
				if (!bMenuDisplayed) {
					int nItem = SendMessage(hMenubar, TB_GETHOTITEM, 0, 0);
					if (nItem == -1) {
						break;
					} else {
						SendMessage(hMenubar, TB_SETHOTITEM, (WPARAM)-1, 0);
						DisplayPopupMenu(nItem);
						return 1;
					}
				}
				break;
			}
		}
	} else {
		if (!bLeftAltkeyMapped || bRunPause || !bDrvOkay) {
			if (Msg->message == WM_SYSKEYDOWN && Msg->wParam == VK_MENU) {
				if (bMenuDisplayed) {
					bProcessAltKeyUp = false;
					EndMenu();
					if (!bAltPause) {
						GameInpCheckMouse();
					}
					return 1;
				}
			} else {
				if (Msg->message == WM_SYSKEYUP && Msg->wParam == VK_MENU) {
					if (bProcessAltKeyUp) {
						int nItem = SendMessage(hMenubar, TB_GETHOTITEM, 0, 0);
						if (nItem == -1) {													// Menu enabled
							SendMessage(hMenubar, TB_SETHOTITEM, 0, 0);
							InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
							return 1;
						} else {															// Menu disabled
							SendMessage(hMenubar, TB_SETHOTITEM, (WPARAM)-1, 0);
							if (!bAltPause) {
								GameInpCheckMouse();
							}
							return 1;
						}
					}
				} else {
					if (Msg->message == UM_DISPLAYPOPUP) {
						DisplayPopupMenu(Msg->wParam);
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						return 1;
					}
				}
			}
		}
	}

	bProcessAltKeyUp = true;

	return 0;
}

int MenuCreate()
{
	TBBUTTON button;
	TCHAR szButtonText[32];
	MENUITEMINFO menuItemInfo;
	MENUINFO menu;

	szPrevGamesNeedsUpdate = true;

	if (hMenu == NULL) {
		hMenu = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU));					// Main application menu
		hBlitterMenu[0] = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU_BLITTER_1));	// DirectDraw Standard blitter
		hBlitterMenu[1] = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU_BLITTER_2));	// Direct3D
		hBlitterMenu[2] = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU_BLITTER_3));	// Software effects blitter
		hBlitterMenu[3] = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU_BLITTER_4));	// DirectX 9
		hBlitterMenu[4] = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU_BLITTER_5));	// DirectX 9 Alt
		hBlitterMenu[5] = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU_BLITTER_6));	// Direct3D 11
		hD3D11RecentMenu = MenuFindItemParent(hBlitterMenu[5], MENU_D3D11_SHADER_MRU);
		hSoundtrackMenu = MenuFindItemParent(hMenu, MENU_SOUNDTRACK_NONE);	// NULL with an older translated menu
		hArtworkMenu = MenuFindItemParent(hMenu, MENU_ARTWORK_NONE);		// NULL with an older translated menu

		hAudioPluginMenu[0] = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU_AUD_PLUGIN_1));
		hAudioPluginMenu[1] = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU_AUD_PLUGIN_2));
		hAudioPluginMenu[2] = FBALoadMenu(hAppInst, MAKEINTRESOURCE(IDR_MENU_AUD_PLUGIN_3));
	}

	if (hMenuPopup == NULL) {
		hMenuPopup = CreatePopupMenu();

		menuItemInfo.cbSize = sizeof(MENUITEMINFO);
		menuItemInfo.fMask = MIIM_TYPE;
		menuItemInfo.dwTypeData = szButtonText;

		for (int i = 0; i < 6; i++) {
			menuItemInfo.cch = 32;
			GetMenuItemInfo(hMenu, i, true, &menuItemInfo);
			AppendMenu(hMenuPopup, MF_POPUP | MF_STRING, (UINT_PTR)GetSubMenu(hMenu, i), szButtonText);
		}
	}

	MenuEnableItems();
	MenuUpdate();

	bMenuDisplayed = false;
	nLastMenu = -1;

	hMenubar = CreateWindowEx(0,
		TOOLBARCLASSNAME, NULL,
		TBSTYLE_FLAT | TBSTYLE_LIST | CCS_NODIVIDER | CCS_NOPARENTALIGN | CCS_NORESIZE | WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_VISIBLE,
		0, 0, 0, 0,
		hScrnWnd, NULL, hAppInst, NULL);

	SendMessage(hMenubar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	SendMessage(hMenubar, TB_SETBITMAPSIZE, 0, 0);

	// Reset window menu to default
	GetSystemMenu(hScrnWnd, TRUE);

	if (bModelessMenu) {							// Make menu modeless

		memset(&menu, 0, sizeof(MENUINFO));
		menu.cbSize = sizeof(MENUINFO);
		menu.fMask = MIM_APPLYTOSUBMENUS | MIM_STYLE;
		menu.dwStyle = MNS_MODELESS | MNS_CHECKORBMP;

		SetMenuInfo(hMenuPopup, &menu);

		for (int i = 0; i < 6; i++) {
			SetMenuInfo(GetSubMenu(hMenu, i), &menu);
		}

		memset(&menu, 0, sizeof(MENUINFO));
		menu.cbSize = sizeof(MENUINFO);
		menu.fMask = MIM_STYLE | MIM_MAXHEIGHT;

#if 0
		// Doesn't seem to work
		{
			HMENU hWindowMenu = GetSystemMenu(hScrnWnd, FALSE);
			GetMenuInfo(hWindowMenu, &menu);
			menu.dwStyle |= MNS_MODELESS;
			SetMenuInfo(hWindowMenu, &menu);
		}
#endif
	}

	// Add buttons to the menu toolbar
	memset(&button, 0, sizeof(TBBUTTON));
	memset(&menuItemInfo, 0, sizeof(MENUITEMINFO));

	menuItemInfo.cbSize = sizeof(MENUITEMINFO);
	menuItemInfo.fMask = MIIM_TYPE;
	menuItemInfo.dwTypeData = szButtonText;

	for (int i = 0; i < 6; i++) {

		menuItemInfo.cch = 32;
		GetMenuItemInfo(hMenu, i, true, &menuItemInfo);

		button.iBitmap = 0;
		button.idCommand = MENU_MENU_0 + i;
		button.fsState = TBSTATE_ENABLED;
		button.fsStyle = TBSTYLE_DROPDOWN | TBSTYLE_AUTOSIZE;

		button.iString = (INT_PTR)szButtonText;

		SendMessage(hMenubar, TB_ADDBUTTONS, 1, (LPARAM)&button);
	}

	SendMessage(hMenubar, TB_AUTOSIZE, 0, 0);

	return 0;
}

void MenuDestroy()
{
	if (hMenubar) {
		DestroyWindow(hMenubar);
		hMenubar = NULL;
	}

	{
		MENUITEMINFO myMenuItemInfo;
		myMenuItemInfo.cbSize = sizeof(MENUITEMINFO);
		myMenuItemInfo.fMask = MIIM_SUBMENU | MIIM_STATE;
		myMenuItemInfo.fState = MFS_GRAYED;
		myMenuItemInfo.hSubMenu = NULL;
		if (hMenu) {
			SetMenuItemInfo(GetSubMenu(hMenu, 1), 1, TRUE, &myMenuItemInfo);
		}
		if (hMenuPopup) {
			SetMenuItemInfo(GetSubMenu(hMenuPopup, 1), 1, TRUE, &myMenuItemInfo);
		}

		for (int i = 0; i < 8; i++) {
			if (hBlitterMenu[i]) {
				DestroyMenu(hBlitterMenu[i]);
				hBlitterMenu[i] = 0;
			}
		}
		hSoundtrackMenu = NULL;
		hD3D11RecentMenu = NULL;

		for (int i = 0; i < 2; i++) {
			if (hAudioPluginMenu[i]) {
				DestroyMenu(hAudioPluginMenu[i]);
				hAudioPluginMenu[i] = 0;
			}
		}
	}

	if(hMenu) {
		DestroyMenu(hMenu);
		hMenu = NULL;
	}
	if (hMenuPopup) {
		DestroyMenu(hMenuPopup);
		hMenuPopup = NULL;
	}
}

// Update the arade resolution menuitem
void CreateArcaderesItem()
{
	int nGameWidth, nGameHeight;

	TCHAR szItemText[256];
	MENUITEMINFO menuItem = {sizeof(MENUITEMINFO), MIIM_TYPE, MFT_STRING, 0, 0, NULL, NULL, NULL, 0, szItemText, 0, 0, };

	// horizontal oriented
	FBALoadString(hAppInst, IDS_MENU_0, szItemText, 256);
	if ((bDrvOkay) && !(BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL)) {
		BurnDrvGetVisibleSize(&nGameWidth, &nGameHeight);
		_stprintf(szItemText + _tcslen(szItemText), _T("\t(%i x %i)"), nGameWidth, nGameHeight);
	}
	menuItem.cch = _tcslen(szItemText);
	SetMenuItemInfo(hMenu, MENU_RES_ARCADE, 0, &menuItem);

	// vertical oriented
	TCHAR szItemText2[256];
	MENUITEMINFO menuItem2 = {sizeof(MENUITEMINFO), MIIM_TYPE, MFT_STRING, 0, 0, NULL, NULL, NULL, 0, szItemText2, 0, 0, };

	FBALoadString(hAppInst, IDS_MENU_0, szItemText2, 256);
	if (bDrvOkay && BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
		BurnDrvGetVisibleSize(&nGameWidth, &nGameHeight);
		_stprintf(szItemText + _tcslen(szItemText2), _T("\t(%i x %i)"), nGameWidth, nGameHeight);
	}
	menuItem2.cch = _tcslen(szItemText2);
	SetMenuItemInfo(hMenu, MENU_RES_ARCADE_VERTICAL, 0, &menuItem2);
}

// (Horizontal oriented) Update the custom resolution menuitem
static void CreateOtherresItem(bool bOther)
{
	TCHAR szItemText[256];
	MENUITEMINFO menuItem = {sizeof(MENUITEMINFO), MIIM_TYPE, MFT_STRING, 0, 0, NULL, NULL, NULL, 0, szItemText, 0, 0 };

	FBALoadString(hAppInst, IDS_MENU_1, szItemText, 256);
	if (bOther) {
		_stprintf(szItemText + _tcslen(szItemText), _T("\t(%i x %i)"), nVidHorWidth, nVidHorHeight);
	}
	menuItem.cch = _tcslen(szItemText);
	SetMenuItemInfo(hMenu, MENU_RES_OTHER, 0, &menuItem);
}

// (Vertical oriented) Update the custom resolution menuitem
static void CreateOtherresItemVer(bool bOther)
{
	TCHAR szItemText[256];
	MENUITEMINFO menuItem = {sizeof(MENUITEMINFO), MIIM_TYPE, MFT_STRING, 0, 0, NULL, NULL, NULL, 0, szItemText, 0, 0 };

	FBALoadString(hAppInst, IDS_MENU_1, szItemText, 256);
	if (bOther) {
		_stprintf(szItemText + _tcslen(szItemText), _T("\t(%i x %i)"), nVidVerWidth, nVidVerHeight);
	}
	menuItem.cch = _tcslen(szItemText);
	SetMenuItemInfo(hMenu, MENU_RES_OTHER_VERTICAL, 0, &menuItem);
}

static void CreatepresetResItems()
{
	TCHAR szItemText[256];
	MENUITEMINFO menuItem = {sizeof(MENUITEMINFO), MIIM_TYPE, MFT_STRING, 0, 0, NULL, NULL, NULL, 0, szItemText, 0, 0 };

	// horizontal oriented
	for (int i = 0; i < 4; i++) {
		_stprintf(szItemText, _T("%i x %i"), VidPreset[i].nWidth, VidPreset[i].nHeight);
		menuItem.cch = _tcslen(szItemText);
		SetMenuItemInfo(hMenu, MENU_RES_1 + i, 0, &menuItem);
	}

	// vertical oriented
	for (int i = 0; i < 4; i++) {
		_stprintf(szItemText, _T("%i x %i"), VidPresetVer[i].nWidth, VidPresetVer[i].nHeight);
		menuItem.cch = _tcslen(szItemText);
		SetMenuItemInfo(hMenu, MENU_RES_1_VERTICAL + i, 0, &menuItem);
	}
	return;
}

// Update the other gamma menuitem
static void CreateOtherGammaItem(bool bOther)
{
	TCHAR szItemText[256];
	MENUITEMINFO menuItem = {sizeof(MENUITEMINFO), MIIM_TYPE, MFT_STRING, 0, 0, NULL, NULL, NULL, 0, szItemText, 0, 0 };

	FBALoadString(hAppInst, IDS_MENU_2, szItemText, 256);
	if (bOther) {
		_stprintf(szItemText + _tcslen(szItemText), _T("\t(%1.2f)"), nGamma);
	}
	menuItem.cch = _tcslen(szItemText);
	SetMenuItemInfo(hMenu, MENU_GAMMA_OTHER, 0, &menuItem);
}

// Update the cpu speed menuitem
static void CreateCPUSpeedItem(bool bOther)
{
	TCHAR szItemText[256];
	MENUITEMINFO menuItem = {sizeof(MENUITEMINFO), MIIM_TYPE, MFT_STRING, 0, 0, NULL, NULL, NULL, 0, szItemText, 0, 0 };

	FBALoadString(hAppInst, IDS_MENU_3, szItemText, 256);
	if (bOther) {
		_stprintf(szItemText + _tcslen(szItemText), _T("\t(%d%%)"), (int)((double)nBurnCPUSpeedAdjust * 100 / 256 + 0.5));
	}
	menuItem.cch = _tcslen(szItemText);
	SetMenuItemInfo(hMenu, MENU_SETCPUCLOCK, 0, &menuItem);
}

// Update state slot menuitmes
static void CreateStateslotItems()
{
	TCHAR szItemText[256];
	MENUITEMINFO menuItem = {sizeof(MENUITEMINFO), MIIM_TYPE, MFT_STRING, 0, 0, NULL, NULL, NULL, 0, szItemText, 0, 0 };

	_sntprintf(szItemText, 256, FBALoadStringEx(hAppInst, IDS_MENU_4, true), nSavestateSlot);
	menuItem.cch = _tcslen(szItemText);
	SetMenuItemInfo(hMenu, MENU_STATE_LOAD_SLOT, 0, &menuItem);

	_sntprintf(szItemText, 256, FBALoadStringEx(hAppInst, IDS_MENU_5, true), nSavestateSlot);
	menuItem.cch = _tcslen(szItemText);
	SetMenuItemInfo(hMenu, MENU_STATE_SAVE_SLOT, 0, &menuItem);
}
#if 0
// Update CD menu items
static void CreateCDItems()
{
	TCHAR szItemText[256];
	MENUITEMINFO menuItem = { sizeof(MENUITEMINFO), MIIM_TYPE, MFT_STRING, 0, 0, NULL, NULL, NULL, 0, szItemText, 0, NULL };

	_sntprintf(szItemText, 256, FBALoadStringEx(hAppInst, IDS_CD_SELECT_IMAGE, true));
	if (nCDEmuSelect == 0) {
		TCHAR szImage[32];
		int length = _tcslen(szItemText);

		_sntprintf(szImage, 13, _T("\t%s"), CDEmuImage);
		if (_tcslen(szImage) > 13) {
			_sntprintf(szImage + 13, 8, _T("..."));
		}

		_sntprintf(szItemText + length - 1, 256 - length, szImage);
	}
	menuItem.cch = _tcslen(szItemText);
	SetMenuItemInfo(hMenu, MENU_CDIMAGE, 0, &menuItem);
}
#endif

void MenuUpdateVolume()
{
	int var = MENU_AUDIO_VOLUME_0 + (nAudVolume / 1000);
	CheckMenuRadioItem(hMenu, MENU_AUDIO_VOLUME_0, MENU_AUDIO_VOLUME_200, var, MF_BYCOMMAND);
}

void MenuUpdateSlowMo()
{
	int var;

	// SlowMo T.A. feature radioselektor
	if (nSlowMo >= 0 && nSlowMo <= 4) {
		// verify parameter OK
		var = ID_SLOMO_0 + nSlowMo;
	} else {
		// not OK, use default
		nSlowMo = 0;
		var = ID_SLOMO_0;
	}

	CheckMenuRadioItem(hMenu, ID_SLOMO_0, ID_SLOMO_4, var, MF_BYCOMMAND);
}

// Update bullets, checkmarks, and item text
void MenuUpdate()
{
	int var;

//	if (!bMenuEnabled) {
//		return;
//	}

	CreateStateslotItems();
	MenuUpdateArtwork();

	CheckMenuItem(hMenu, MENU_PAUSE, bAltPause ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_ALLRAM, bDrvSaveAll ? MF_CHECKED : MF_UNCHECKED);

//	CreateCDItems();
//	CheckMenuRadioItem(hMenu, MENU_CDIMAGE, MENU_CDIMAGE, MENU_CDIMAGE + nCDEmuSelect, MF_BYCOMMAND);

	CheckMenuItem(hMenu, MENU_SETCPUCLOCK, nBurnCPUSpeedAdjust != 0x0100 ? MF_CHECKED : MF_UNCHECKED);
	CreateCPUSpeedItem(nBurnCPUSpeedAdjust != 0x0100);

	if (bVidIntegerScale) {
		var = MENU_INTSCALE;
	} else
	if (bVidFullStretch) {
		var = MENU_STRETCH;
	} else {
		if (bVidCorrectAspect) {
			var = MENU_ASPECT;
		} else {
			var = MENU_NOSTRETCH;
		}
	}
	CheckMenuRadioItem(hMenu, MENU_NOSTRETCH, MENU_INTSCALE, var, MF_BYCOMMAND);

	CheckMenuItem(hMenu, MENU_TRIPLE, bVidTripleBuffer ? MF_CHECKED : MF_UNCHECKED);

	CheckMenuItem(hMenu, MENU_WINFS, bVidDX9WinFullscreen ? MF_CHECKED : MF_UNCHECKED);

	CheckMenuItem(hMenu, MENU_DWMFIX, bVidDWMSync ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_VRR, bVidVRR ? MF_CHECKED : MF_UNCHECKED);

	var = nVidSelect + MENU_BLITTER_1;
	CheckMenuRadioItem(hMenu, MENU_BLITTER_1, MENU_BLITTER_8, var, MF_BYCOMMAND);

	switch (nVidSelect) {
		case 0:
			if (bVidScanlines) {
				if (bVidScanHalf) {
					var = MENU_SCAN50;
				} else {
					var = MENU_BASIC_SCAN;
				}
			} else {
				var = MENU_BASIC_NORMAL;
			}
			CheckMenuRadioItem(hMenu, MENU_BASIC_NORMAL, MENU_SCAN50, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_BASIC_ROTSCAN, bVidScanRotate ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_FORCE_FLIP, bVidForceFlip ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_RES_ARCADE, bVidArcaderes ? MF_CHECKED : MF_UNCHECKED);
			break;
		case 1:
			CheckMenuItem(hMenu, MENU_BILINEAR, bVidBilinear ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_ENHANCED_SCAN, bVidScanlines ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_PHOSPHOR, bVidScanDelay ? MF_CHECKED : MF_UNCHECKED);

			CheckMenuItem(hMenu, MENU_PRESCALE, nVidBlitterOpt[nVidSelect] & 0x01000000 ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_SOFTFX, nVidBlitterOpt[nVidSelect] & 0x02000000 ? MF_CHECKED : MF_UNCHECKED);

			var = ((unsigned long long)nVidBlitterOpt[nVidSelect] >> 32) + MENU_ENHANCED_SOFT_STRETCH;
			CheckMenuRadioItem(hMenu, MENU_ENHANCED_SOFT_STRETCH, MENU_ENHANCED_SOFT_STRETCH + FILTER_LAST, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_ENHANCED_SOFT_AUTOSIZE, (nVidBlitterOpt[nVidSelect] & 0x04000000) ? MF_CHECKED : MF_UNCHECKED);
			if (nVidBlitterOpt[nVidSelect] & 0x00100000) {
				var = MENU_3DPROJECTION;
			}
			
			if (nVidBlitterOpt[nVidSelect] & 0x00010000) {
				var = MENU_RGBEFFECTS;
			}
			else {
				var = MENU_ENHANCED_NORMAL;
			}

		
			//CheckMenuRadioItem(hMenu, MENU_ENHANCED_NORMAL, MENU_ENHANCED_NORMAL, var, MF_BYCOMMAND);
			//CheckMenuRadioItem(hMenu, MENU_RGBEFFECTS, MENU_3DPROJECTION, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_ENHANCED_NORMAL, (!(nVidBlitterOpt[nVidSelect] & 0x00010000)) ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_RGBEFFECTS, (nVidBlitterOpt[nVidSelect] & 0x00010000) ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_3DPROJECTION, (nVidBlitterOpt[nVidSelect] & 0x00100000) ? MF_CHECKED : MF_UNCHECKED);

			CheckMenuItem(hMenu, MENU_EFFECT_AUTO, (nVidBlitterOpt[nVidSelect] & 0x00020000) ? MF_CHECKED : MF_UNCHECKED);
			var = MENU_EFFECT_01 + (nVidBlitterOpt[nVidSelect] & 0x000000FF) - 8;
			CheckMenuRadioItem(hMenu, MENU_EFFECT_01, MENU_EFFECT_08, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_3DUSELIGHTING, nVidBlitterOpt[nVidSelect] & 0x00200000 ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_ENHANCED_ROTSCAN, bVidScanRotate ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_FORCE_16BIT, bVidForce16bit ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_TEXTUREMANAGE, (nVidTransferMethod & 1) ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_RES_ARCADE, bVidArcaderes ? MF_CHECKED : MF_UNCHECKED);
			break;
		case 2:
			var = (nVidBlitterOpt[nVidSelect] & 0xFF) + MENU_SOFTFX_SOFT_STRETCH;
			CheckMenuRadioItem(hMenu, MENU_SOFTFX_SOFT_STRETCH, MENU_SOFTFX_SOFT_STRETCH + FILTER_LAST, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_SOFTFX_SOFT_AUTOSIZE, (nVidBlitterOpt[nVidSelect] & 0x0100) ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_SOFT_DIRECTACCESS, !(nVidBlitterOpt[nVidSelect] & 0x0200) ? MF_CHECKED : MF_UNCHECKED);
			break;
		case 3:
			var = ((nVidBlitterOpt[nVidSelect] >> 24) & 0x03) + MENU_DX9_POINT;
			CheckMenuRadioItem(hMenu, MENU_DX9_POINT, MENU_DX9_POINT + 2, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_EXP_SCAN, bVidScanlines ? MF_CHECKED : MF_UNCHECKED);

			var = MENU_DX9_CUBIC_CUSTOM;
			if (dVidCubicB > -0.001 && dVidCubicB <  0.001 && dVidCubicC > -0.001 && dVidCubicC <  0.001) {
				var = MENU_DX9_CUBIC_LIGHT;
			}
			if (dVidCubicB >  1.499 && dVidCubicB <  1.501 && dVidCubicC > -0.251 && dVidCubicC < -0.249) {
				var = MENU_DX9_CUBIC_NOTCH;
			}
			if (dVidCubicB >  0.999 && dVidCubicB <  1.001 && dVidCubicC > -0.001 && dVidCubicC <  0.001) {
				var = MENU_DX9_CUBIC_BSPLINE;
			}
			if (dVidCubicB >  0.333 && dVidCubicB <  0.334 && dVidCubicC >  0.333 && dVidCubicC <  0.334) {
				var = MENU_DX9_CUBIC_OPTIMAL;
			}
			if (dVidCubicB > -0.001 && dVidCubicB <  0.001 && dVidCubicC >  0.499 && dVidCubicC <  0.501) {
				var = MENU_DX9_CUBIC_CATMULL;
			}
			if (dVidCubicB > -0.001 && dVidCubicB <  0.001 && dVidCubicC >  0.999 && dVidCubicC <  1.001) {
				var = MENU_DX9_CUBIC_SHARP;
			}
			CheckMenuRadioItem(hMenu, MENU_DX9_CUBIC_LIGHT, MENU_DX9_CUBIC_BSPLINE + 8, var, MF_BYCOMMAND);

			CheckMenuItem(hMenu, MENU_DX9_FORCE_PS14, !(nVidBlitterOpt[nVidSelect] & (1 <<  9)) ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_DX9_FPTERXTURES, (nVidBlitterOpt[nVidSelect] & (1 <<  8)) ? MF_CHECKED : MF_UNCHECKED);
			if (!(nVidBlitterOpt[nVidSelect] & (1 <<  9))) {
				var = MENU_DX9_CUBIC4;
			} else {
				var = ((nVidBlitterOpt[nVidSelect] >> 28) & 0x07) + MENU_DX9_CUBIC0;
			}
			CheckMenuRadioItem(hMenu, MENU_DX9_CUBIC0, MENU_DX9_CUBIC0 + 8, var, MF_BYCOMMAND);
			break;
		case 4:
		case 5:
			var = (nVidBlitterOpt[nVidSelect] & 0xFF) + MENU_DX9_ALT_SOFT_STRETCH;
			CheckMenuRadioItem(hMenu, MENU_DX9_ALT_SOFT_STRETCH, MENU_DX9_ALT_SOFT_STRETCH + FILTER_LAST, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_DX9_ALT_SOFT_AUTOSIZE, (nVidBlitterOpt[nVidSelect] & 0x0100) ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuRadioItem(hMenu, MENU_DX9_ALT_POINT, MENU_DX9_ALT_POINT + 1, MENU_DX9_ALT_POINT + bVidDX9Bilinear, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_DX9_ALT_HARDWAREVERTEX, (bVidHardwareVertex) ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_DX9_ALT_MOTIONBLUR, (bVidMotionBlur) ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuRadioItem(hMenu, MENU_DX9_ALT_HARD_FX_NONE, MENU_DX9_ALT_HARD_FX_LAST, MENU_DX9_ALT_HARD_FX_NONE + nVidDX9HardFX, MF_BYCOMMAND);

			// Enable HardFX Settings if we have options!
			bool hFXDisabled = (nVidDX9HardFX == 0) || (HardFXConfigs[nVidDX9HardFX].nOptions == 0);
			EnableMenuItem(hMenu, MENU_DX9_ALT_HARD_FX_SETTINGS, hFXDisabled ? (MF_GRAYED | MF_BYCOMMAND) : (MF_ENABLED | MF_BYCOMMAND));

			CheckMenuItem(hMenu, MENU_DX9_ALT_FORCE_16BIT, bVidForce16bitDx9Alt ? MF_CHECKED : MF_UNCHECKED);

			if (nVidSelect == 5) {
				MenuUpdateD3D11Shaders();
			}
			break;
	}

	var = 0;
	if (nScreenSizeHor) {
		var = MENU_SINGLESIZESCREEN + nScreenSizeHor - 1;
		CreateOtherresItem(0);
	} else {
		for (int n = 0; n < 4; n++) {
			if (nVidHorWidth == VidPreset[n].nWidth && nVidHorHeight == VidPreset[n].nHeight) {
				var = MENU_RES_1 + n;
				break;
			}
		}
		if (var) {
			CreateOtherresItem(0);
		} else {
			var = MENU_RES_OTHER;
			CreateOtherresItem(1);
		}
		if (bVidArcaderesHor) {
			var = MENU_RES_ARCADE;
		}
	}
	CheckMenuRadioItem(hMenu, MENU_RES_1, MENU_QUADSIZESCREEN, var, MF_BYCOMMAND);

	var = 0;
	if (nScreenSizeVer) {
		var = MENU_SINGLESIZESCREEN_VERTICAL + nScreenSizeVer - 1;
		CreateOtherresItemVer(0);
	} else {
		for (int n = 0; n < 4; n++) {
			if (nVidVerWidth == VidPresetVer[n].nWidth && nVidVerHeight == VidPresetVer[n].nHeight) {
				var = MENU_RES_1_VERTICAL + n;
				break;
			}
		}
		if (var) {
			CreateOtherresItemVer(0);
		} else {
			var = MENU_RES_OTHER_VERTICAL;
			CreateOtherresItemVer(1);
		}
		if (bVidArcaderesVer) {
			var = MENU_RES_ARCADE_VERTICAL;
		}
	}
	CheckMenuRadioItem(hMenu, MENU_RES_1_VERTICAL, MENU_QUADSIZESCREEN_VERTICAL, var, MF_BYCOMMAND);

	if (nVidDepth == 16) {
		var = MENU_16;
	} else {
		if (nVidDepth == 24) {
			var = MENU_24;
		} else {
			var = MENU_32;
		}
	}
	CheckMenuRadioItem(hMenu, MENU_16, MENU_32, var, MF_BYCOMMAND);

	if (nGamma > 1.249 && nGamma < 1.251) {
		var = MENU_GAMMA_DARKER;
	} else {
		if (nGamma > 0.799 && nGamma < 0.801) {
			var = MENU_GAMMA_LIGHTER;
		} else {
			var = MENU_GAMMA_OTHER;
		}
	}
	if (var == MENU_GAMMA_OTHER) {
		CreateOtherGammaItem(1);
	} else {
		CreateOtherGammaItem(0);
	}
	if (!bDoGamma) {
		var = MENU_GAMMA_DO;
	}
	CheckMenuRadioItem(hMenu, MENU_GAMMA_DARKER, MENU_GAMMA_OTHER, var, MF_BYCOMMAND);
	CheckMenuItem(hMenu, MENU_GAMMA_DO, bDoGamma ? MF_CHECKED : MF_UNCHECKED);

	var = MENU_GAMMA_SOFTWARE_ONLY;
	if (bVidUseHardwareGamma) {
		if (bHardwareGammaOnly) {
			var = MENU_GAMMA_HARDWARE_ONLY;
		} else {
			var = MENU_GAMMA_USE_HARDWARE;
		}
	}
	CheckMenuRadioItem(hMenu, MENU_GAMMA_USE_HARDWARE, MENU_GAMMA_SOFTWARE_ONLY, var, MF_BYCOMMAND);

	CheckMenuItem(hMenu, MENU_AUTOSWITCHFULL, bVidAutoSwitchFull ? MF_CHECKED : MF_UNCHECKED);

	if (nVidTransferMethod == 0) {
		var = MENU_BASIC_VIDEOMEM;
	} else {
		if (nVidTransferMethod == -1) {
			var = MENU_BASIC_MEMAUTO;
		} else {
			var = MENU_BASIC_SYSMEM;
		}
	}
	CheckMenuRadioItem(hMenu, MENU_BASIC_MEMAUTO, MENU_BASIC_SYSMEM, var, MF_BYCOMMAND);

	if (nVidTransferMethod == 0) {
		var = MENU_SOFTFX_VIDEOMEM;
	} else {
		if (nVidTransferMethod == -1) {
			var = MENU_SOFTFX_MEMAUTO;
		} else {
			var = MENU_SOFTFX_SYSMEM;
		}
	}
	CheckMenuRadioItem(hMenu, MENU_SOFTFX_MEMAUTO, MENU_SOFTFX_SYSMEM, var, MF_BYCOMMAND);

	if (nWindowSize <= 4) {
		var = MENU_AUTOSIZE + nWindowSize;
	} else {
		var = MENU_MAXIMUMSIZEWINDOW;
	}
	CheckMenuRadioItem(hMenu, MENU_AUTOSIZE, MENU_MAXIMUMSIZEWINDOW, var, MF_BYCOMMAND);

	CheckMenuItem(hMenu, MENU_MONITORAUTOCHECK, bMonitorAutoCheck ? MF_CHECKED : MF_UNCHECKED);

	var = -1;
	if (nVidScrnAspectX == 4 && nVidScrnAspectY == 3) {
		var = MENU_ASPECTNORMAL;
	} else {
		if (nVidScrnAspectX == 5 && nVidScrnAspectY == 4) {
			var = MENU_ASPECTLCD;
		} else {
			if (nVidScrnAspectX == 16 && nVidScrnAspectY == 9) {
				var = MENU_ASPECTWIDE;
			} else {
				if (nVidScrnAspectX == 16 && nVidScrnAspectY == 10) {
					var = MENU_ASPECTWIDELCD;
				}
			}
		}
	}
	CheckMenuRadioItem(hMenu, MENU_ASPECTNORMAL, MENU_ASPECTWIDELCD, var, MF_BYCOMMAND);
	var = -1;
	if (nVidVerScrnAspectX == 4 && nVidVerScrnAspectY == 3) {
		var = MENU_ASPECTNORMALVERL;
	} else {
		if (nVidVerScrnAspectX == 5 && nVidVerScrnAspectY == 4) {
			var = MENU_ASPECTLCDVERL;
		} else {
			if (nVidVerScrnAspectX == 16 && nVidVerScrnAspectY == 9) {
				var = MENU_ASPECTWIDEVERL;
			} else {
				if (nVidVerScrnAspectX == 16 && nVidVerScrnAspectY == 10) {
					var = MENU_ASPECTWIDELCDVERL;
				}
			}
		}
	}
	CheckMenuRadioItem(hMenu, MENU_ASPECTNORMALVERL, MENU_ASPECTWIDELCDVERL, var, MF_BYCOMMAND);
	var = -1;
	if (nVidVerScrnAspectX == 3 && nVidVerScrnAspectY == 4) {
		var = MENU_ASPECTNORMALVERP;
	} else {
		if (nVidVerScrnAspectX == 4 && nVidVerScrnAspectY == 5) {
			var = MENU_ASPECTLCDVERP;
		} else {
			if (nVidVerScrnAspectX == 9 && nVidVerScrnAspectY == 16) {
				var = MENU_ASPECTWIDEVERP;
			} else {
				if (nVidVerScrnAspectX == 10 && nVidVerScrnAspectY == 16) {
					var = MENU_ASPECTWIDELCDVERP;
				}
			}
		}
	}
	CheckMenuRadioItem(hMenu, MENU_ASPECTNORMALVERP, MENU_ASPECTWIDELCDVERP, var, MF_BYCOMMAND);
	CheckMenuItem(hMenu, MENU_MONITORMIRRORVERT, (nVidRotationAdjust & 2) ? MF_CHECKED : MF_UNCHECKED);

	CheckMenuItem(hMenu, MENU_ROTATEVERTICAL, !(nVidRotationAdjust & 1) ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_FORCE60HZ, bForce60Hz ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_VIDEOVSYNC, bVidVSync ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_AUTOFRAMESKIP, !bAlwaysDrawFrames ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_RUNAHEAD, bRunAhead ? MF_CHECKED : MF_UNCHECKED);

	CheckMenuItem(hMenu, MENU_INPUT_RUMBLE, bInputRumble ? MF_CHECKED : MF_UNCHECKED);

	var = nInputSelect + MENU_INP_PLUGIN_1;
	CheckMenuRadioItem(hMenu, MENU_INP_PLUGIN_1, MENU_INP_PLUGIN_8, var, MF_BYCOMMAND);

	var = nAudSelect + MENU_AUD_PLUGIN_1;
	CheckMenuRadioItem(hMenu, MENU_AUD_PLUGIN_1, MENU_AUD_PLUGIN_8, var, MF_BYCOMMAND);

	switch (nAudSelect) {
		case 0: {
			var = MENU_DSOUND_NOSOUND;
			if (nAudSampleRate[0] > 0) {
				if (nAudSampleRate[0] <= 44100) {
					var = MENU_DSOUND_44100;
					nAudSampleRate[0] = 44100; // sanity
				} else {
					var = MENU_DSOUND_48000;
					nAudSampleRate[0] = 48000;
				}
			}
			CheckMenuRadioItem(hMenu, MENU_DSOUND_NOSOUND, MENU_DSOUND_48000, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_DSOUND_BASS, nAudDSPModule[0] ? MF_CHECKED : MF_UNCHECKED);
			// DSound isn't able to amp volume above 0db, disable and sanity:
			if (nAudVolume > 10000) nAudVolume = 10000; // 100%
			EnableMenuItem(hMenu, MENU_AUDIO_VOLUME_150,			MF_GRAYED  | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AUDIO_VOLUME_200,			MF_GRAYED  | MF_BYCOMMAND);
			break;
		}

		case 1: {
			var = MENU_XAUDIO_NOSOUND;
			if (nAudSampleRate[1] > 0) {
				if (nAudSampleRate[1] <= 44100) {
					var = MENU_XAUDIO_44100;
					nAudSampleRate[1] = 44100; // sanity
				} else {
					var = MENU_XAUDIO_48000;
					nAudSampleRate[1] = 48000;
				}
			}
			CheckMenuRadioItem(hMenu, MENU_XAUDIO_NOSOUND, MENU_XAUDIO_48000, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_XAUDIO_BASS, (nAudDSPModule[1] & 1) ? MF_CHECKED : MF_UNCHECKED);
			CheckMenuItem(hMenu, MENU_XAUDIO_REVERB, (nAudDSPModule[1] & 2) ? MF_CHECKED : MF_UNCHECKED);
			// XAudio2 is able to amp volume above 0db, enable:
			EnableMenuItem(hMenu, MENU_AUDIO_VOLUME_150,			MF_ENABLED  | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AUDIO_VOLUME_200,			MF_ENABLED  | MF_BYCOMMAND);
			break;
		}

		case 2: {
			var = MENU_WASAPI_NOSOUND;
			if (nAudSampleRate[2] > 0) {
				if (nAudSampleRate[2] <= 44100) {
					var = MENU_WASAPI_44100;
					nAudSampleRate[2] = 44100; // sanity
				} else {
					var = MENU_WASAPI_48000;
					nAudSampleRate[2] = 48000;
				}
			}
			CheckMenuRadioItem(hMenu, MENU_WASAPI_NOSOUND, MENU_WASAPI_48000, var, MF_BYCOMMAND);
			CheckMenuItem(hMenu, MENU_WASAPI_BASS, (nAudDSPModule[2] & 1) ? MF_CHECKED : MF_UNCHECKED);
			// WASAPI is able to amp volume above 0db, enable:
			EnableMenuItem(hMenu, MENU_AUDIO_VOLUME_150,			MF_ENABLED  | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AUDIO_VOLUME_200,			MF_ENABLED  | MF_BYCOMMAND);
			break;
		}
	}

	var = MENU_INTERPOLATE_0 + nInterpolation;
	CheckMenuRadioItem(hMenu, MENU_INTERPOLATE_0, MENU_INTERPOLATE_5, var, MF_BYCOMMAND);

	var = MENU_INTERPOLATE_FM_0 + nFMInterpolation;
	CheckMenuRadioItem(hMenu, MENU_INTERPOLATE_FM_0, MENU_INTERPOLATE_FM_5, var, MF_BYCOMMAND);

	CheckMenuItem(hMenu, MENU_AUTOPAUSE, bAutoPause ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_PROCESSINPUT, !bAlwaysProcessKeyboardInput ? MF_CHECKED : MF_UNCHECKED);
	if (bAutoPause) {
		EnableMenuItem(hMenu, MENU_PROCESSINPUT, MF_GRAYED | MF_BYCOMMAND);
	} else {
		EnableMenuItem(hMenu, MENU_PROCESSINPUT, MF_ENABLED | MF_BYCOMMAND);
	}
	CheckMenuItem(hMenu, MENU_DISPLAYINDICATOR, nVidSDisplayStatus ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_SHOWFRAMETIME, bShowFrameTime ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_MODELESS, bModelessMenu ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_ADAPTIVEPOPUP, bAdaptivepopup ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_NOCHANGENUMLOCK, bNoChangeNumLock ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_HIGHRESTIMER, bEnableHighResTimer ? MF_CHECKED : MF_UNCHECKED);
#if defined (FBNEO_DEBUG)
	CheckMenuItem(hMenu, MENU_DEBUGCONSOLE, bDisableDebugConsole ? MF_UNCHECKED : MF_CHECKED);
#else
	DeleteMenu(hMenu, MENU_DEBUGCONSOLE, MF_BYCOMMAND);
#endif
	CheckMenuItem(hMenu, MENU_CREATEDIRS,        bAlwaysCreateSupportFolders ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_AUTOLOADGAMELIST,  bAutoLoadGameList           ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_AUTOSCANGAMELIST,  !bSkipStartupCheck          ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_SAVEHISCORES,      EnableHiscores              ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_USEBLEND,          bBurnUseBlend               ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_USERECOMPILER,     bBurnUseRecompiler          ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_GEARSHIFT,         BurnShiftEnabled            ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_LIGHTGUNRETICLES,  bBurnGunDrawReticles        ? MF_CHECKED : MF_UNCHECKED);

	MenuUpdateSlowMo();

#ifdef INCLUDE_AVI_RECORDING
	if (nAvi3x <= 1) {
		nAvi3x = 1;
		var = MENU_AVI1X;
	}
	if (nAvi3x == 2) {
		var = MENU_AVI2X;
	}
	if (nAvi3x >= 3) {
		nAvi3x = 3;
		var = MENU_AVI3X;
	}

	CheckMenuRadioItem(hMenu, MENU_AVI1X, MENU_AVI3X, var, MF_BYCOMMAND);
#endif

	switch (nAppProcessPriority) {
		case HIGH_PRIORITY_CLASS:
			var = MENU_PRIORITY_HIGH;
			break;
		case ABOVE_NORMAL_PRIORITY_CLASS:
			var = MENU_PRIORITY_ABOVE_NORMAL;
			break;
		case NORMAL_PRIORITY_CLASS:
			var = MENU_PRIORITY_NORMAL;
			break;
		case BELOW_NORMAL_PRIORITY_CLASS:
			var = MENU_PRIORITY_BELOW_NORMAL;
			break;
		case IDLE_PRIORITY_CLASS:
			var = MENU_PRIORITY_LOW;
			break;
		default:
			var = MENU_PRIORITY_NORMAL;
			break;
	}

	CheckMenuRadioItem(hMenu, MENU_PRIORITY_REALTIME, MENU_PRIORITY_LOW, var, MF_BYCOMMAND);
	CheckMenuItem(hMenu, MENU_SAVEGAMEINPUT, bSaveInputs ? MF_CHECKED : MF_UNCHECKED);

	// Auto-Fire
	if (nAutoFireRate == 2)  var = MENU_INPUT_AUTOFIRE_RATE_6;
	if (nAutoFireRate == 4)  var = MENU_INPUT_AUTOFIRE_RATE_5;
	if (nAutoFireRate == 6)  var = MENU_INPUT_AUTOFIRE_RATE_4;
	if (nAutoFireRate == 8)  var = MENU_INPUT_AUTOFIRE_RATE_3;
	if (nAutoFireRate == 12) var = MENU_INPUT_AUTOFIRE_RATE_2;
	if (nAutoFireRate == 24) var = MENU_INPUT_AUTOFIRE_RATE_1;
	CheckMenuRadioItem(hMenu, MENU_INPUT_AUTOFIRE_RATE_1, MENU_INPUT_AUTOFIRE_RATE_6, var, MF_BYCOMMAND);

	CheckMenuItem(hMenu, MENU_INPUT_KEYBOARD_GRAB, bKeyboardGrab ? MF_CHECKED : MF_UNCHECKED);

	// Rewind
	CheckMenuItem(hMenu, MENU_INPUT_REWIND_ENABLED, bRewindEnabled ? MF_CHECKED : MF_UNCHECKED);

	if (nRewindMemory == 128)  var = MENU_INPUT_REWIND_128MB;
	if (nRewindMemory == 256)  var = MENU_INPUT_REWIND_256MB;
	if (nRewindMemory == 512)  var = MENU_INPUT_REWIND_512MB;
	if (nRewindMemory == 768)  var = MENU_INPUT_REWIND_768MB;
	if (nRewindMemory == 1024) var = MENU_INPUT_REWIND_1GB;
	CheckMenuRadioItem(hMenu, MENU_INPUT_REWIND_128MB, MENU_INPUT_REWIND_1GB, var, MF_BYCOMMAND);

	// SOCD
	const INT32 nPlayer = sizeof(nSocd) / sizeof(nSocd[0]), nCount = (MENU_INPUT_P6_SOCDDL - MENU_INPUT_P1_DISABLE + 1) / nPlayer;
	for (INT32 i = 0; i < nPlayer; i++) {
		var = MENU_INPUT_P1_DISABLE + i * nCount + nSocd[i];
		const INT32 startId = MENU_INPUT_P1_DISABLE + i * nCount, endId = startId + nCount - 1;

		CheckMenuRadioItem(hMenu, startId, endId, var, MF_BYCOMMAND);
	}

	MenuUpdateVolume(); // also called in run.cpp by alt+ / alt-

#ifdef BUILD_A68K
	CheckMenuItem(hMenu, MENU_ASSEMBLYCORE, bBurnUseASMCPUEmulation ? MF_CHECKED : MF_UNCHECKED);
#endif

	UpdateUiColorMode(nUiColorTheme);

	var = MENU_ICONS_SIZE_16;
	switch (nIconsSize) {
		case ICON_16x16: var = MENU_ICONS_SIZE_16;	break;
		case ICON_24x24: var = MENU_ICONS_SIZE_24;	break;
		case ICON_32x32: var = MENU_ICONS_SIZE_32;	break;
	}
	CheckMenuRadioItem(hMenu, MENU_ICONS_SIZE_16, MENU_ICONS_SIZE_32, var, MF_BYCOMMAND);
	CheckMenuItem(hMenu, MENU_ENABLEICONS, bEnableIcons ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(hMenu, MENU_ICONS_PARENTSONLY, bIconsOnlyParents ? MF_CHECKED : MF_UNCHECKED);

	var = (bIconsByHardwares) ? MENU_ICONS_BY_HARDWARE : MENU_ICONS_BY_GAME;
	CheckMenuRadioItem(hMenu, MENU_ICONS_BY_GAME, MENU_ICONS_BY_HARDWARE, var, MF_BYCOMMAND);

	if (szPrevGamesNeedsUpdate) {
		szPrevGamesNeedsUpdate = false;

		// Previous games list
		for (int i = 0; i < SHOW_PREV_GAMES; i++) {
			MENUITEMINFO menuItemInfo;
			TCHAR szText[256] = _T("");
			int OldDrvSelect = nBurnDrvActive;

			memset(&menuItemInfo, 0, sizeof(MENUITEMINFO));
			menuItemInfo.cbSize = sizeof(MENUITEMINFO);
			menuItemInfo.fType = MFT_STRING;
			menuItemInfo.fMask = MIIM_TYPE;

			if (_tcslen(szPrevGames[i])) {

				// First we'll check the internal fbneo-database for szPrevGames[] resolution
				bool found = false;
				for (unsigned int j = 0; j < nBurnDrvCount; j++) {
					nBurnDrvActive = j;
					if (!_tcsicmp(szPrevGames[i], BurnDrvGetText(DRV_NAME))) {
						_stprintf(szText, _T("%s\t%s"), BurnDrvGetText(DRV_FULLNAME), BurnDrvGetText(DRV_NAME));
						found = true;
						break;
					}
				}
				nBurnDrvActive = OldDrvSelect;

				// If it's not found, attempt to resolve via RomData
				if (found == false) {
					// Find RomData directory (recursive or not depending on settings)
					TCHAR szDatFile[MAX_PATH] = { 0 };
					if (FindZipNameFromDats(szAppRomdataPath, TCHARToANSI(szPrevGames[i], NULL, 0), szDatFile)) {
						_stprintf(szText, _T("%s\t%s"), RomdataGetFullName(szDatFile), szPrevGames[i]);
					}
				}

				// Check for &s and change to &&
				TCHAR szText2[256] = _T("");
				TCHAR *Tokens = NULL;
				int NumTokens = 0;

				Tokens = _tcstok(szText, _T("&"));
				while (Tokens != NULL) {
					if (NumTokens) {
						_stprintf(szText2, _T("%s&&%s"), szText2, Tokens);
					} else {
						_stprintf(szText2, _T("%s"), Tokens);
					}

					Tokens = _tcstok(NULL, _T("&"));
					NumTokens++;
				}

				menuItemInfo.dwTypeData = szText2;
				menuItemInfo.cch = _tcslen(szText2);

				SetMenuItemInfo(hMenu, MENU_PREVIOUSGAMES1 + i, FALSE, &menuItemInfo);
				EnableMenuItem(hMenu, MENU_PREVIOUSGAMES1 + i, MF_ENABLED | MF_BYCOMMAND);
			} else {
				_tcscpy(szText, FBALoadStringEx(hAppInst, IDS_MENU_6, true));

				menuItemInfo.dwTypeData = szText;
				menuItemInfo.cch = _tcslen(szText);

				SetMenuItemInfo(hMenu, MENU_PREVIOUSGAMES1 + i, FALSE, &menuItemInfo);
				EnableMenuItem(hMenu, MENU_PREVIOUSGAMES1 + i, MF_GRAYED | MF_BYCOMMAND);
			}

			nBurnDrvActive = OldDrvSelect;
		}
	}

#if defined BUILD_X64_EXE
	EnableMenuItem(hMenu, MENU_BLITTER_2, MF_GRAYED  | MF_BYCOMMAND);
#endif

	HotkeysUpdateMenu();						// Show the user's hotkeys next to the menu items
}

void MenuEnableItems()
{
	CreateArcaderesItem();
	CreatepresetResItems();

	if (hBlitterMenu[nVidSelect]) {
		MENUITEMINFO myMenuItemInfo;
		myMenuItemInfo.cbSize = sizeof(MENUITEMINFO);
		myMenuItemInfo.fMask = MIIM_SUBMENU | MIIM_STATE;
		myMenuItemInfo.fState = MFS_ENABLED;
		myMenuItemInfo.hSubMenu = GetSubMenu(hBlitterMenu[nVidSelect], 0);
		SetMenuItemInfo(GetSubMenu(hMenu, 1), 1, TRUE, &myMenuItemInfo);
	} else {
		MENUITEMINFO myMenuItemInfo;
		myMenuItemInfo.cbSize = sizeof(MENUITEMINFO);
		myMenuItemInfo.fMask = MIIM_SUBMENU | MIIM_STATE;
		myMenuItemInfo.fState = MFS_GRAYED;
		myMenuItemInfo.hSubMenu = NULL;
		SetMenuItemInfo(GetSubMenu(hMenu, 1), 1, TRUE, &myMenuItemInfo);
	}

	if (hAudioPluginMenu[nAudSelect]) {
		MENUITEMINFO myMenuItemInfo;
		myMenuItemInfo.cbSize = sizeof(MENUITEMINFO);
		myMenuItemInfo.fMask = MIIM_SUBMENU | MIIM_STATE;
		myMenuItemInfo.fState = MFS_ENABLED;
		myMenuItemInfo.hSubMenu = GetSubMenu(hAudioPluginMenu[nAudSelect], 0);
		SetMenuItemInfo(GetSubMenu(hMenu, 2), 1, TRUE, &myMenuItemInfo);
	} else {
		MENUITEMINFO myMenuItemInfo;
		myMenuItemInfo.cbSize = sizeof(MENUITEMINFO);
		myMenuItemInfo.fMask = MIIM_SUBMENU | MIIM_STATE;
		myMenuItemInfo.fState = MFS_GRAYED;
		myMenuItemInfo.hSubMenu = NULL;
		SetMenuItemInfo(GetSubMenu(hMenu, 2), 1, TRUE, &myMenuItemInfo);
	}

	// Auto-size image when software blitter effects anre enabled
	if ((nVidSelect == 1 && (nVidBlitterOpt[1] & 0x07000000) == 0x07000000) || (nVidSelect == 2 && nVidBlitterOpt[2] & 0x0100)) {
		EnableMenuItem(GetSubMenu(hMenu, 1),  2,	MF_GRAYED | MF_BYPOSITION);
		EnableMenuItem(GetSubMenu(hMenu, 1),  7,	MF_GRAYED | MF_BYPOSITION);
		EnableMenuItem(GetSubMenu(hMenu, 1), 10,	MF_GRAYED | MF_BYPOSITION);
	} else {
		EnableMenuItem(GetSubMenu(hMenu, 1),  2,	MF_ENABLED | MF_BYPOSITION);
		EnableMenuItem(GetSubMenu(hMenu, 1),  7,	MF_ENABLED | MF_BYPOSITION);
		EnableMenuItem(GetSubMenu(hMenu, 1), 10,	MF_ENABLED | MF_BYPOSITION);
	}
	EnableMenuItem(GetSubMenu(hMenu, 1), 11,		MF_ENABLED | MF_BYPOSITION);

#if 0
	if (nVidSelect == 3 && !(nVidBlitterOpt[3] & (1 <<  9))) {
		EnableMenuItem(hMenu, MENU_DX9_CUBIC0,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC1,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC2,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC3,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC4,		MF_GRAYED  | MF_BYCOMMAND);
	} else {
		EnableMenuItem(hMenu, MENU_DX9_CUBIC0,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC1,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC2,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC3,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC4,		MF_ENABLED | MF_BYCOMMAND);
	}
#endif

	if (nVidSelect == 3 && (!(nVidBlitterOpt[3] & (1 <<  9)) || (nVidBlitterOpt[nVidSelect] & (7 << 28)) == (4 << 28))) {
		EnableMenuItem(hMenu, MENU_DX9_CUBIC_BSPLINE,	MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC_NOTCH,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC_OPTIMAL,	MF_GRAYED  | MF_BYCOMMAND);
	} else {
		EnableMenuItem(hMenu, MENU_DX9_CUBIC_BSPLINE,	MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC_NOTCH,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DX9_CUBIC_OPTIMAL,	MF_ENABLED | MF_BYCOMMAND);
	}
	if (nVidSelect == 3) {
		EnableMenuItem(hMenu, MENU_24,					MF_GRAYED  | MF_BYCOMMAND);
	}

	EnableMenuItem(hMenu, MENU_MODELESS,				MF_ENABLED | MF_BYCOMMAND);
	EnableMenuItem(hMenu, MENU_ADAPTIVEPOPUP,			MF_ENABLED | MF_BYCOMMAND);

	EnableMenuItem(hBlitterMenu[1], MENU_ENHANCED_SOFT_HQ3XS_VBA,	MF_ENABLED | MF_BYCOMMAND);
	EnableMenuItem(hBlitterMenu[2], MENU_SOFTFX_SOFT_HQ3XS_VBA,		MF_ENABLED | MF_BYCOMMAND);
	EnableMenuItem(hBlitterMenu[4], MENU_DX9_ALT_SOFT_HQ3XS_VBA,	MF_ENABLED | MF_BYCOMMAND);
	EnableMenuItem(hBlitterMenu[5], MENU_DX9_ALT_SOFT_HQ3XS_VBA,	MF_ENABLED | MF_BYCOMMAND);

	if (bDrvOkay) {
		EnableMenuItem(hMenu, MENU_QUIT,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INPUT,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INPUT_MACROS,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INPUT_MACRO_RECORD,	(kNetGame ? MF_GRAYED : MF_ENABLED) | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INPUT_KEYBOARD_GRAB,	MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_FORCE60HZ,			MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DSOUND_NOSOUND,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DSOUND_44100,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DSOUND_48000,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_XAUDIO_NOSOUND,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_XAUDIO_44100,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_XAUDIO_48000,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_WASAPI_NOSOUND,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_WASAPI_44100,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_WASAPI_48000,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INTERPOLATE_FM_0,	MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INTERPOLATE_FM_3,	MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_FRAMES,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SAVESNAP,			MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SAVETITLESNAP,			MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SAVEPREVIEWSNAP,			MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SAVEGAMEINPUTNOW,	MF_ENABLED | MF_BYCOMMAND);
#ifdef BUILD_A68K
		EnableMenuItem(hMenu, MENU_ASSEMBLYCORE,		MF_GRAYED  | MF_BYCOMMAND);
#endif
		EnableMenuItem(hMenu, MENU_SAVEHISCORES,		MF_ENABLED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_USEBLEND,			MF_GRAYED   | MF_BYCOMMAND);

		EnableMenuItem(hMenu, MENU_CDIMAGE,				MF_GRAYED   | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_CD_CHANGE_DISC,		(CDEmuIsTraySupported() ? MF_ENABLED : MF_GRAYED) | MF_BYCOMMAND);

		EnableMenuItem(hMenu, MENU_AUD_PLUGIN_1,		MF_GRAYED   | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_AUD_PLUGIN_2,		MF_GRAYED   | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_AUD_PLUGIN_3,		MF_GRAYED   | MF_BYCOMMAND);

		EnableMenuItem(hMenu, MENU_INP_PLUGIN_1,		MF_GRAYED   | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INP_PLUGIN_2,		MF_GRAYED   | MF_BYCOMMAND);

		BurnDIPInfo bdi;
		if (BurnDrvGetDIPInfo(&bdi, 0) == 0) {
			EnableMenuItem(hMenu, MENU_DIPSW,			MF_ENABLED | MF_BYCOMMAND);
		} else {
			EnableMenuItem(hMenu, MENU_DIPSW,			MF_GRAYED  | MF_BYCOMMAND);
		}

		EnableMenuItem(hMenu, MENU_INTERPOLATE_1,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INTERPOLATE_3,		MF_ENABLED | MF_BYCOMMAND);

		EnableMenuItem(hMenu, MENU_MEMCARD_CREATE,		MF_GRAYED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_MEMCARD_SELECT,		MF_GRAYED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_MEMCARD_INSERT,		MF_GRAYED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_MEMCARD_EJECT,		MF_GRAYED | MF_BYCOMMAND);

		EnableMenuItem(hMenu, ID_SLOMO_0,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_SLOMO_1,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_SLOMO_2,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_SLOMO_3,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_SLOMO_4,				MF_ENABLED | MF_BYCOMMAND);

		EnableMenuItem(hMenu, ID_LUA_OPEN,				MF_ENABLED | MF_BYCOMMAND);
		if (LuaConsoleHWnd) {
			EnableMenuItem(hMenu, ID_LUA_CLOSE_ALL,		MF_ENABLED | MF_BYCOMMAND);
		} else {
			EnableMenuItem(hMenu, ID_LUA_CLOSE_ALL,		MF_GRAYED | MF_BYCOMMAND);
		}

		if ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_SNK_NEOGEO) {
			EnableMenuItem(hMenu, MENU_INTERPOLATE_1,				MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_INTERPOLATE_3,				MF_GRAYED | MF_BYCOMMAND);
		}

		if (HasMemCard()) {
			if (!kNetGame) {
#ifdef BUILD_PGM2
				if (IsPGM2WithCards()) {
					// PGM2 per-slot: dynamically rebuild "Memory Card..." submenu
					static HMENU hPgm2CardPopup = NULL;

					// Find the Memory Card popup (first time or after menu reset)
					if (!hPgm2CardPopup || !IsMenu(hPgm2CardPopup)) {
						hPgm2CardPopup = NULL;
						HMENU hGameMenu = GetSubMenu(hMenu, 0);
						if (hGameMenu) {
							int nItems = GetMenuItemCount(hGameMenu);
							for (int i = 0; i < nItems && !hPgm2CardPopup; i++) {
								HMENU hSub = GetSubMenu(hGameMenu, i);
								if (!hSub) continue;
								int nSubItems = GetMenuItemCount(hSub);
								for (int j = 0; j < nSubItems; j++) {
									UINT nID = GetMenuItemID(hSub, j);
									if (nID == MENU_MEMCARD_CREATE || nID == MENU_MEMCARD_PGM2_ID(0, 0)) {
										hPgm2CardPopup = hSub;
										break;
									}
									// Check nested submenus
									HMENU hSub2 = GetSubMenu(hSub, j);
									if (hSub2) {
										int nSub2Items = GetMenuItemCount(hSub2);
										for (int k = 0; k < nSub2Items; k++) {
											UINT nID2 = GetMenuItemID(hSub2, k);
											if (nID2 == MENU_MEMCARD_CREATE || nID2 == MENU_MEMCARD_PGM2_ID(0, 0)) {
												hPgm2CardPopup = hSub2;
												break;
											}
										}
									}
									if (hPgm2CardPopup) break;
								}
							}
						}
					}

					if (hPgm2CardPopup) {
						// Clear existing items
						while (GetMenuItemCount(hPgm2CardPopup) > 0) {
							DeleteMenu(hPgm2CardPopup, 0, MF_BYPOSITION);
						}

						// Build per-player submenus
						TCHAR szBuf[128];
						for (int s = 0; s < Pgm2MaxCardSlots; s++) {
							HMENU hSlotMenu = CreatePopupMenu();
							AppendMenu(hSlotMenu, MF_STRING, MENU_MEMCARD_PGM2_ID(s, 0), FBALoadStringEx(hAppInst, IDS_MEMCARD_CREATE, true));
							AppendMenu(hSlotMenu, MF_STRING, MENU_MEMCARD_PGM2_ID(s, 1), FBALoadStringEx(hAppInst, IDS_MEMCARD_SELECT, true));
							AppendMenu(hSlotMenu, MF_STRING, MENU_MEMCARD_PGM2_ID(s, 2), FBALoadStringEx(hAppInst, IDS_MEMCARD_INSERT, true));
							AppendMenu(hSlotMenu, MF_STRING, MENU_MEMCARD_PGM2_ID(s, 3), FBALoadStringEx(hAppInst, IDS_MEMCARD_EJECT,  true));

							// Enable/disable based on per-slot state
							if (nPgm2CardStatus[s] & 1) {
								if (nPgm2CardStatus[s] & 2) {
									// Inserted: gray Insert, enable Eject
									EnableMenuItem(hSlotMenu, MENU_MEMCARD_PGM2_ID(s, 2), MF_GRAYED | MF_BYCOMMAND);
								} else {
									// File selected but not inserted: enable Insert, gray Eject
									EnableMenuItem(hSlotMenu, MENU_MEMCARD_PGM2_ID(s, 3), MF_GRAYED | MF_BYCOMMAND);
								}
							} else {
								// No file: gray both Insert and Eject
								EnableMenuItem(hSlotMenu, MENU_MEMCARD_PGM2_ID(s, 2), MF_GRAYED | MF_BYCOMMAND);
								EnableMenuItem(hSlotMenu, MENU_MEMCARD_PGM2_ID(s, 3), MF_GRAYED | MF_BYCOMMAND);
							}

							// Build menu title with card filename if available
							if (nPgm2CardStatus[s] & 1) {
								TCHAR* pFileName = _tcsrchr(szPgm2CardFile[s], _T('\\'));
								if (!pFileName) pFileName = _tcsrchr(szPgm2CardFile[s], _T('/'));
								if (pFileName) pFileName++; else pFileName = szPgm2CardFile[s];
								if (nPgm2CardStatus[s] & 2) {
									_stprintf(szBuf, _T("P%d %s [%s] *"), s + 1, FBALoadStringEx(hAppInst, IDS_MEMCARD, true), pFileName);
								} else {
									_stprintf(szBuf, _T("P%d %s [%s]"), s + 1, FBALoadStringEx(hAppInst, IDS_MEMCARD, true), pFileName);
								}
							} else {
								_stprintf(szBuf, _T("P%d %s"), s + 1, FBALoadStringEx(hAppInst, IDS_MEMCARD, true));
							}
							AppendMenu(hPgm2CardPopup, MF_POPUP, (UINT_PTR)hSlotMenu, szBuf);
						}
					}
				} else
#endif
				{
					EnableMenuItem(hMenu, MENU_MEMCARD_CREATE,			MF_ENABLED | MF_BYCOMMAND);
					EnableMenuItem(hMenu, MENU_MEMCARD_SELECT,			MF_ENABLED | MF_BYCOMMAND);
					if (nMemoryCardStatus & 1) {
						if (nMemoryCardStatus & 2) {
							EnableMenuItem(hMenu, MENU_MEMCARD_EJECT,	MF_ENABLED | MF_BYCOMMAND);
						} else {
							EnableMenuItem(hMenu, MENU_MEMCARD_INSERT,	MF_ENABLED | MF_BYCOMMAND);
						}
					}
				}
			}
		}

		if (kNetGame) {
			EnableMenuItem(hMenu, MENU_LOAD,			MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_LOAD_ROMDATA,	MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_LOAD_IPSPATCH,	MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_LOAD_CDIMAGE,	MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_LOAD_ARCHIVE,	MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_ROMDATA_MANAGER,	MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STARTNET,		MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_EXIT,			MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_SETCPUCLOCK,		MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_RESETCPUCLOCK,	MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_PAUSE,			MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_RESET,			MF_GRAYED | MF_BYCOMMAND);
			if (nKailleraCheatEnableHack) {
				if (pCheatInfo) {
					EnableMenuItem(hMenu, MENU_ENABLECHEAT, MF_ENABLED | MF_BYCOMMAND);
				}
			} else {
				EnableMenuItem(hMenu, MENU_ENABLECHEAT,		MF_GRAYED | MF_BYCOMMAND);
			}
			EnableMenuItem(hMenu, MENU_SNAPFACT,		MF_GRAYED | MF_BYCOMMAND);
		} else {
			EnableMenuItem(hMenu, MENU_LOAD,			MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_LOAD_ROMDATA,	MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_LOAD_IPSPATCH,	MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_LOAD_CDIMAGE,	MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_LOAD_ARCHIVE,	MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_ROMDATA_MANAGER, MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STARTNET,		MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_EXIT,			MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_SETCPUCLOCK,		MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_RESETCPUCLOCK,	(nBurnCPUSpeedAdjust != 0x0100 ? MF_ENABLED : MF_GRAYED) | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_PAUSE,			MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_RESET,			MF_ENABLED | MF_BYCOMMAND);
			if (pCheatInfo) {
				EnableMenuItem(hMenu, MENU_ENABLECHEAT, MF_ENABLED | MF_BYCOMMAND);
			}

			if (CheatSearchInit()) {
				EnableMenuItem(hMenu, MENU_CHEATSEARCH_START, MF_ENABLED | MF_BYCOMMAND);
			}

#if defined (FBNEO_DEBUG)
			extern UINT8 DebugCPU_SekInitted;
			if (DebugCPU_SekInitted) {
				EnableMenuItem(hMenu, MENU_DEBUG,		MF_ENABLED | MF_BYCOMMAND);
			} else {
				EnableMenuItem(hMenu, MENU_DEBUG,		MF_GRAYED | MF_BYCOMMAND);
			}
#else
			EnableMenuItem(hMenu, MENU_DEBUG,			MF_GRAYED  | MF_BYCOMMAND);
#endif

			if (BurnDrvGetPaletteEntries()) EnableMenuItem(hMenu, MENU_PALETTEVIEWER,	MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_SNAPFACT,		MF_ENABLED | MF_BYCOMMAND);
		}

		if (WaveLog) {
			EnableMenuItem(hMenu, MENU_WLOGEND,		MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_WLOGSTART,	MF_GRAYED  | MF_BYCOMMAND);
		} else {
			EnableMenuItem(hMenu, MENU_WLOGEND,		MF_GRAYED  | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_WLOGSTART,	MF_ENABLED | MF_BYCOMMAND);
		}

		{ // Enabled by default / selectively disabled below (nReplayStatus & kNetGame blocks)
			EnableMenuItem(hMenu, MENU_STARTRECORD,			MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STARTREPLAY,			MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STATE_SAVE_SLOT,		MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STATE_SAVE_DIALOG,	MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STATE_LOAD_SLOT,		MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STATE_LOAD_DIALOG,	MF_ENABLED | MF_BYCOMMAND);
		}

		if (nReplayStatus) {
			EnableMenuItem(hMenu, MENU_STOPREPLAY,				MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STARTRECORD,				MF_GRAYED  | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STARTREPLAY,				MF_GRAYED  | MF_BYCOMMAND);
		} else {
			EnableMenuItem(hMenu, MENU_STOPREPLAY,				MF_GRAYED  | MF_BYCOMMAND);
		}

		if (kNetGame) {
			EnableMenuItem(hMenu, MENU_STARTRECORD,			MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STARTREPLAY,			MF_GRAYED  | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STATE_SAVE_SLOT,		MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STATE_SAVE_DIALOG,	MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STATE_LOAD_SLOT,		MF_GRAYED  | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_STATE_LOAD_DIALOG,	MF_GRAYED  | MF_BYCOMMAND);
		}

#ifdef INCLUDE_AVI_RECORDING
		if (nAviStatus) {
			EnableMenuItem(hMenu, MENU_AVISTART,	        MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AVISTOP,		        MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AVI1X,		        MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AVI2X,		        MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AVI3X,		        MF_GRAYED | MF_BYCOMMAND);
		} else {
			EnableMenuItem(hMenu, MENU_AVISTART,	        MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AVISTOP,		        MF_GRAYED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AVI1X,		        MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AVI2X,		        MF_ENABLED | MF_BYCOMMAND);
			EnableMenuItem(hMenu, MENU_AVI3X,		        MF_ENABLED | MF_BYCOMMAND);
		}
#endif
	} else {
		bAltPause = 0;

		EnableMenuItem(hMenu, MENU_LOAD,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_LOAD_ROMDATA,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_LOAD_IPSPATCH,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_LOAD_CDIMAGE,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_LOAD_ARCHIVE,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_ROMDATA_MANAGER,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_SLOMO_0,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_SLOMO_1,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_SLOMO_2,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_SLOMO_3,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_SLOMO_4,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_LUA_OPEN,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, ID_LUA_CLOSE_ALL,			MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_MEMCARD_CREATE,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_MEMCARD_SELECT,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_MEMCARD_INSERT,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_MEMCARD_EJECT,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_STARTNET,			MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_STARTREPLAY,			MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_STARTRECORD,			MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_STOPREPLAY,			MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_QUIT,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_EXIT,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INPUT,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INPUT_MACROS,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INPUT_MACRO_RECORD,	MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INPUT_KEYBOARD_GRAB,	MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SETCPUCLOCK,			MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_RESETCPUCLOCK,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_PAUSE,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_RESET,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_FORCE60HZ,			MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DIPSW,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_ENABLECHEAT,			MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DEBUG,				MF_GRAYED  | MF_BYCOMMAND);
#ifdef BUILD_A68K
		EnableMenuItem(hMenu, MENU_ASSEMBLYCORE,		MF_ENABLED | MF_BYCOMMAND);
#endif
		EnableMenuItem(hMenu, MENU_SAVEHISCORES,		MF_ENABLED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_USEBLEND,			MF_ENABLED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_STATE_LOAD_SLOT,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_STATE_LOAD_DIALOG,	MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_STATE_SAVE_SLOT,		MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_STATE_SAVE_DIALOG,	MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_FRAMES,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DSOUND_NOSOUND,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DSOUND_44100,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_DSOUND_48000,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_XAUDIO_NOSOUND,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_XAUDIO_44100,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_XAUDIO_48000,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_WASAPI_NOSOUND,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_WASAPI_44100,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_WASAPI_48000,				MF_ENABLED | MF_BYCOMMAND);
//		EnableMenuItem(hMenu, MENU_INTERPOLATE_1,		MF_ENABLED | MF_BYCOMMAND);
//		EnableMenuItem(hMenu, MENU_INTERPOLATE_3,		MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_WLOGSTART,			MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INTERPOLATE_FM_0,	MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INTERPOLATE_FM_3,	MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_WLOGEND,				MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SAVESNAP,			MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SAVETITLESNAP,		MF_GRAYED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SAVEPREVIEWSNAP,		MF_GRAYED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SNAPFACT,			MF_GRAYED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_PALETTEVIEWER,		MF_GRAYED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_SAVEGAMEINPUTNOW,		MF_GRAYED  | MF_BYCOMMAND);
#ifdef INCLUDE_AVI_RECORDING
		EnableMenuItem(hMenu, MENU_AVISTART,	        MF_GRAYED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_AVISTOP,		        MF_GRAYED | MF_BYCOMMAND);
#endif
		EnableMenuItem(hMenu, MENU_CDIMAGE,				MF_ENABLED | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_CD_CHANGE_DISC,		MF_GRAYED  | MF_BYCOMMAND);

		EnableMenuItem(hMenu, MENU_AUD_PLUGIN_1, 		MF_ENABLED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_AUD_PLUGIN_2,		 MF_ENABLED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_AUD_PLUGIN_3,		 MF_ENABLED  | MF_BYCOMMAND);

		EnableMenuItem(hMenu, MENU_INP_PLUGIN_1,		MF_ENABLED  | MF_BYCOMMAND);
		EnableMenuItem(hMenu, MENU_INP_PLUGIN_2,		MF_ENABLED  | MF_BYCOMMAND);
	}
}
