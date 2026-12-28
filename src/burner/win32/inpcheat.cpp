#include "burner.h"

HWND hInpCheatDlg = NULL;				// Handle to the Cheat Dialog

static HWND hInpCheatList = NULL;

static bool bOK;

static int nCurrentCheat;
static int* nPrevCheatSettings = NULL;

// balloon with the selected cheat's comment (MAME xml cheats)
static HWND hInpCheatTip = NULL;
static int nInpCheatTipItem = -1;
static TCHAR szInpCheatTip[2048];

static CheatInfo* InpCheatGet(int nItem)
{
	CheatInfo* pCheat = pCheatInfo;
	for (int i = 0; pCheat && i < nItem; i++) pCheat = pCheat->pNext;
	return (nItem >= 0) ? pCheat : NULL;
}

// the cheat's comment with \r\n line breaks for the tooltips, false when there's none
static bool InpCheatComment(int nItem, TCHAR* pszOut, int nOutLen)
{
	CheatInfo* pCheat = InpCheatGet(nItem);
	if (pCheat == NULL || pCheat->pszComment == NULL || pCheat->pszComment[0] == 0 || nOutLen < 4) return false;

	int n = 0;
	for (const TCHAR* p = pCheat->pszComment; *p && n < nOutLen - 2; p++) {
		if (*p == _T('\n')) pszOut[n++] = _T('\r');
		pszOut[n++] = *p;
	}
	pszOut[n] = 0;

	return true;
}

static void InpCheatTipHide()
{
	if (hInpCheatTip == NULL) return;

	TOOLINFO ti;
	memset(&ti, 0, sizeof(ti));
	ti.cbSize = TTTOOLINFO_V1_SIZE;
	ti.hwnd = hInpCheatDlg;
	ti.uId = 1;
	SendMessage(hInpCheatTip, TTM_TRACKACTIVATE, FALSE, (LPARAM)&ti);

	nInpCheatTipItem = -1;
}

// show the comment of the list item in a balloon pointing at it
static void InpCheatTipShow(int nItem)
{
	if (hInpCheatTip == NULL) return;

	if (!InpCheatComment(nItem, szInpCheatTip, sizeof(szInpCheatTip) / sizeof(TCHAR))) {
		InpCheatTipHide();
		return;
	}

	RECT rcItem, rcList;
	if (!ListView_GetItemRect(hInpCheatList, nItem, &rcItem, LVIR_LABEL)) {
		InpCheatTipHide();
		return;
	}

	// only while the item is in view
	GetClientRect(hInpCheatList, &rcList);
	if (rcItem.bottom <= rcList.top || rcItem.top >= rcList.bottom) {
		InpCheatTipHide();
		return;
	}

	TOOLINFO ti;
	memset(&ti, 0, sizeof(ti));
	ti.cbSize = TTTOOLINFO_V1_SIZE;
	ti.hwnd = hInpCheatDlg;
	ti.uId = 1;
	ti.lpszText = szInpCheatTip;
	SendMessage(hInpCheatTip, TTM_UPDATETIPTEXT, 0, (LPARAM)&ti);

	// cheat name as the title (titles are limited to 100 characters)
	CheatInfo* pCheat = InpCheatGet(nItem);
	TCHAR szTitle[100];
	_tcsncpy(szTitle, pCheat->szCheatName, 99);
	szTitle[99] = 0;
	SendMessage(hInpCheatTip, TTM_SETTITLE, TTI_INFO, (LPARAM)szTitle);

	POINT pt = { rcItem.left + 24, rcItem.bottom - 2 };
	ClientToScreen(hInpCheatList, &pt);
	SendMessage(hInpCheatTip, TTM_TRACKPOSITION, 0, MAKELPARAM(pt.x, pt.y));
	SendMessage(hInpCheatTip, TTM_TRACKACTIVATE, TRUE, (LPARAM)&ti);

	nInpCheatTipItem = nItem;
}

static void InpCheatTipCreate()
{
	hInpCheatTip = CreateWindowEx(WS_EX_TOPMOST, TOOLTIPS_CLASS, NULL, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP | TTS_BALLOON,
		CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hInpCheatDlg, NULL, hAppInst, NULL);
	if (hInpCheatTip == NULL) return;

	TOOLINFO ti;
	memset(&ti, 0, sizeof(ti));
	ti.cbSize = TTTOOLINFO_V1_SIZE;
	ti.uFlags = TTF_TRACK | TTF_ABSOLUTE;
	ti.hwnd = hInpCheatDlg;
	ti.uId = 1;
	ti.lpszText = (TCHAR*)_T("");
	SendMessage(hInpCheatTip, TTM_ADDTOOL, 0, (LPARAM)&ti);
	SendMessage(hInpCheatTip, TTM_SETMAXTIPWIDTH, 0, 360);

	// the list's own hover tips (LVN_GETINFOTIP): wrap long comments and keep them up
	HWND hListTip = ListView_GetToolTips(hInpCheatList);
	if (hListTip) {
		SendMessage(hListTip, TTM_SETMAXTIPWIDTH, 0, 360);
		SendMessage(hListTip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 30000);
	}

	nInpCheatTipItem = -1;
}

static int InpCheatListBegin()
{
	LVCOLUMN LvCol;
	if (hInpCheatList == NULL) {
		return 1;
	}

	// Full row select style, hover tips with the cheats' comments (LVN_GETINFOTIP):
	SendMessage(hInpCheatList, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_INFOTIP);
	// Make column headers
	memset(&LvCol, 0, sizeof(LvCol));
	LvCol.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
	LvCol.cx = 0xd4;
	LvCol.pszText = FBALoadStringEx(hAppInst, IDS_CHEAT_NAME, true);
	SendMessage(hInpCheatList, LVM_INSERTCOLUMN, 0, (LPARAM)&LvCol);
	LvCol.cx = 0xA4;
	LvCol.pszText = FBALoadStringEx(hAppInst, IDS_CHEAT_STATUS, true);
	SendMessage(hInpCheatList, LVM_INSERTCOLUMN, 1, (LPARAM)&LvCol);

	return 0;
}

// Make a list view of the Cheats
static int InpCheatListMake()
{
	// save place in the list (scroll)
	int topIndex = ListView_GetTopIndex(hInpCheatList);
	int nPageCount = ListView_GetCountPerPage(hInpCheatList);
	int bottomIndex = (topIndex + nPageCount) - 1;

	if (hInpCheatList == NULL) {
		return 1;
	}

	SendMessage(hInpCheatList, LVM_DELETEALLITEMS, 0, 0);

	int i = 0;
	CheatInfo* pCurrentCheat = pCheatInfo;

	while (pCurrentCheat) {

		LVITEM LvItem;
		memset(&LvItem, 0, sizeof(LvItem));
		LvItem.mask = LVIF_TEXT;
		LvItem.iItem = i;
		LvItem.iSubItem = 0;
		LvItem.pszText = pCurrentCheat->szCheatName;
		SendMessage(hInpCheatList, LVM_INSERTITEM, 0, (LPARAM)&LvItem);

		if (pCurrentCheat->pOption[pCurrentCheat->nCurrent] != NULL) {
			LvItem.mask = LVIF_TEXT;
			LvItem.iSubItem = 1;
			LvItem.pszText = pCurrentCheat->pOption[pCurrentCheat->nCurrent]->szOptionName;
			SendMessage(hInpCheatList, LVM_SETITEM, 0, (LPARAM)&LvItem);
		} else {
			//bprintf(0, _T("cht %d null pOption[%d]!\n"), i,pCurrentCheat->nCurrent);
		}

		pCurrentCheat = pCurrentCheat->pNext;
		i++;
	}

	// return list positsion
	ListView_EnsureVisible(hInpCheatList, topIndex, FALSE);
	ListView_EnsureVisible(hInpCheatList, bottomIndex, FALSE);

	// the list was rebuilt, put the comment balloon back on its item
	if (nInpCheatTipItem >= 0) InpCheatTipShow(nInpCheatTipItem);

	return 0;
}

static int InpCheatInit()
{
	hInpCheatList = GetDlgItem(hInpCheatDlg, IDC_INPCHEAT_LIST);
	InpCheatListBegin();
	InpCheatTipCreate();
	InpCheatListMake();

	// Save old cheat settings
	CheatInfo* pCurrentCheat = pCheatInfo;
	nCurrentCheat = 0;
	while (pCurrentCheat) {
		pCurrentCheat = pCurrentCheat->pNext;
		nCurrentCheat++;
	}

	nPrevCheatSettings = (int*)malloc(nCurrentCheat * sizeof(int));

	pCurrentCheat = pCheatInfo;
	nCurrentCheat = 0;
	while (pCurrentCheat) {
		nPrevCheatSettings[nCurrentCheat] = pCurrentCheat->nCurrent;
		pCurrentCheat = pCurrentCheat->pNext;
		nCurrentCheat++;
	}

	return 0;
}

static int InpCheatExit()
{
	if (hInpCheatTip) {
		DestroyWindow(hInpCheatTip);
		hInpCheatTip = NULL;
	}
	nInpCheatTipItem = -1;

	if (nPrevCheatSettings) {
		free(nPrevCheatSettings);
		nPrevCheatSettings = NULL;
	}

	hInpCheatList = NULL;
	hInpCheatDlg = NULL;
	if(!bAltPause && bRunPause) {
		bRunPause = 0;
	}
	GameInpCheckMouse();
	return 0;
}

static void InpCheatCancel()
{
	if (!bOK) {
		CheatInfo* pCurrentCheat = pCheatInfo;
		nCurrentCheat = 0;
		while (pCurrentCheat) {
			CheatEnable(nCurrentCheat, nPrevCheatSettings[nCurrentCheat]);
			pCurrentCheat = pCurrentCheat->pNext;
			nCurrentCheat++;
		}
	}
}

static void InpCheatSelect()
{
	SendMessage(GetDlgItem(hInpCheatDlg, IDC_INPCX1_VALUE), CB_RESETCONTENT, 0, 0);

	int nSel = SendMessage(hInpCheatList, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
	if (nSel >= 0) {
		LVITEM LvItem;
		memset(&LvItem, 0, sizeof(LvItem));
		LvItem.mask = LVIF_PARAM;
		LvItem.iItem = nSel;
		SendMessage(hInpCheatList, LVM_GETITEM, 0, (LPARAM)&LvItem);

		CheatInfo* pCurrentCheat = pCheatInfo;
		nCurrentCheat = 0;
		while (pCurrentCheat && nCurrentCheat < nSel) {
			pCurrentCheat = pCurrentCheat->pNext;
			nCurrentCheat++;
		}

		for (int i = 0; pCurrentCheat->pOption[i]; i++) {
			TCHAR szText[CHEAT_MAX_NAME * 2 + 4];
			_stprintf(szText, _T("%s: %s"), pCurrentCheat->szCheatName, pCurrentCheat->pOption[i]->szOptionName);
			SendMessage(GetDlgItem(hInpCheatDlg, IDC_INPCX1_VALUE), CB_ADDSTRING, 0, (LPARAM)szText);
		}

		SendMessage(GetDlgItem(hInpCheatDlg, IDC_INPCX1_VALUE), CB_SETCURSEL, (WPARAM)pCurrentCheat->nCurrent, 0);
	}

	InpCheatTipShow(nSel);
}

static INT_PTR CALLBACK DialogProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	if (Msg == WM_INITDIALOG) {

//		EnableWindow(hScrnWnd, FALSE);

		hInpCheatDlg = hDlg;
		InpCheatInit();
		if (!kNetGame && bAutoPause) {
			bRunPause = 1;
		}

		WndInMid(hDlg, hScrnWnd);
		SetFocus(hDlg);											// Enable Esc=close

		return TRUE;
	}

	if (Msg == WM_MOVE || (Msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE)) {
		InpCheatTipHide();										// the balloon doesn't follow the dialog
		return 0;
	}

    if (Msg == WM_CLOSE) {
		EnableWindow(hScrnWnd, TRUE);
		DestroyWindow(hInpCheatDlg);
		return 0;
	}

	if (Msg == WM_DESTROY) {
		InpCheatCancel();
		InpCheatExit();
		return 0;
	}

	if (Msg == WM_COMMAND) {
		int Id = LOWORD(wParam);
		int Notify = HIWORD(wParam);

		if (Id == IDOK && Notify == BN_CLICKED) {			// OK button
			bOK = true;
			SendMessage(hDlg, WM_CLOSE, 0, 0);
			return 0;
		}
		if (Id == IDCANCEL && Notify == BN_CLICKED) {		// cancel = close
			SendMessage(hDlg, WM_CLOSE, 0, 0);
			return 0;
		}

		if (Id == IDC_INPCX1_VALUE && Notify == CBN_DROPDOWN) {
			InpCheatTipHide();									// keep the option list clear
			return 0;
		}

		if (Id == IDC_INPCX1_VALUE && Notify == CBN_SELCHANGE) {

			int nSel = SendMessage(GetDlgItem(hInpCheatDlg, IDC_INPCX1_VALUE), CB_GETCURSEL, 0, 0);

			CheatEnable(nCurrentCheat, nSel);

			InpCheatListMake();
			return 0;
		}

		if (Id == IDC_INPC_RESET && Notify == BN_CLICKED) {

			CheatInfo* pCurrentCheat = pCheatInfo;
			nCurrentCheat = 0;
			while (pCurrentCheat) {
				CheatEnable(nCurrentCheat, -1);
				pCurrentCheat = pCurrentCheat->pNext;
				nCurrentCheat++;
			}

			InpCheatListMake();								// refresh view
			SendMessage(GetDlgItem(hInpCheatDlg, IDC_INPCX1_VALUE), CB_RESETCONTENT, 0, 0);
			return 0;
	   }

	}

	if (Msg == WM_NOTIFY && lParam) {
		int Id = LOWORD(wParam);
		NMHDR *pnm = (NMHDR*)lParam;

		if (Id == IDC_INPCHEAT_LIST && ((LPNMHDR)lParam)->code == NM_CUSTOMDRAW) {
			LPNMLVCUSTOMDRAW lplvcd = (LPNMLVCUSTOMDRAW)lParam;

			switch (lplvcd->nmcd.dwDrawStage) {
				case CDDS_PREPAINT: {
					SetWindowLongPtr(hInpCheatDlg, DWLP_MSGRESULT, CDRF_NOTIFYITEMDRAW);
					return 1;
				}

				case CDDS_ITEMPREPAINT:	{
					int nSel = lplvcd->nmcd.dwItemSpec;

					CheatInfo* pCurrentCheat = pCheatInfo;
					int nCheatNum = 0;
					while (pCurrentCheat && nCheatNum < nSel) {
						pCurrentCheat = pCurrentCheat->pNext;
						nCheatNum++;
					}

					//bprintf(0, _T("nSel is %d, nCheatNum %d\n"), nSel, nCheatNum);

					if (pCurrentCheat->szCheatName[0] && pCurrentCheat->pOption[0] == NULL) {
						// it's a heading!

						if (ListView_GetItemState(hInpCheatList, nSel, LVIS_SELECTED) & LVIS_SELECTED) {
							// if we're selected...
							// dink note: can't really do much here.. ideas?
							//lplvcd->clrTextBk = RGB(0xff, 0x00, 0x00);
						} else {
							lplvcd->clrTextBk = RGB(0x00, 0xff, 0x00);
						}


						SetWindowLongPtr(hInpCheatDlg, DWLP_MSGRESULT, CDRF_NEWFONT);
					}
					return 1;
				}
			}
		}

		if (Id == IDC_INPCHEAT_LIST && pnm->code == LVN_ITEMCHANGED) {
			if (((NM_LISTVIEW*)lParam)->uNewState & LVIS_SELECTED) {
				InpCheatSelect();
			} else if ((((NM_LISTVIEW*)lParam)->uOldState & LVIS_SELECTED) && ((NM_LISTVIEW*)lParam)->iItem == nInpCheatTipItem) {
				InpCheatTipHide();
			}
			return 0;
		}

		if (Id == IDC_INPCHEAT_LIST && pnm->code == LVN_BEGINSCROLL) {
			InpCheatTipHide();
			return 0;
		}

		if (Id == IDC_INPCHEAT_LIST && pnm->code == LVN_GETINFOTIP) {
			// hover tip with the cheat's comment, not on the item which has the balloon already
			LPNMLVGETINFOTIP pTip = (LPNMLVGETINFOTIP)lParam;
			if (pTip->pszText && pTip->cchTextMax > 0 && pTip->iItem != nInpCheatTipItem) {
				InpCheatComment(pTip->iItem, pTip->pszText, pTip->cchTextMax);
			}
			return 0;
		}

		if (Id == IDC_INPCHEAT_LIST && ((pnm->code == NM_DBLCLK) || (pnm->code == NM_RDBLCLK))) {
			// Select the next item of the currently selected one.
			int nSel_Dbl = SendMessage(GetDlgItem(hInpCheatDlg, IDC_INPCX1_VALUE), CB_GETCURSEL, 0, 0);
			int nCount = SendMessage(GetDlgItem(hInpCheatDlg, IDC_INPCX1_VALUE), CB_GETCOUNT, 0, 0);
			if ((nSel_Dbl != LB_ERR) && (nCount > 1)) {
				if (pnm->code == NM_DBLCLK) {
					if (++nSel_Dbl >= nCount) nSel_Dbl = 0;
				} else {
					if (--nSel_Dbl < 0) nSel_Dbl = nCount - 1;
				}
				SendMessage(GetDlgItem(hInpCheatDlg, IDC_INPCX1_VALUE), CB_SETCURSEL, nSel_Dbl, 0);
				CheatEnable(nCurrentCheat, nSel_Dbl);
				InpCheatListMake();
			}
			return 0;
		}
	}

	return 0;
}

int InpCheatCreate()
{
	if (bDrvOkay == 0) {									// No game is loaded
		return 1;
	}

	bOK = false;

//	DestroyWindow(hInpCheatDlg);							// Make sure exitted

//	hInpCheatDlg = FBACreateDialog(hAppInst, MAKEINTRESOURCE(IDD_INPCHEAT), hScrnWnd, DialogProc);
//	if (hInpCheatDlg == NULL) {
//		return 1;
//	}

//	WndInMid(hInpCheatDlg, hScrnWnd);
//	ShowWindow(hInpCheatDlg, SW_NORMAL);

	FBADialogBox(hAppInst, MAKEINTRESOURCE(IDD_INPCHEAT), hScrnWnd, (DLGPROC)DialogProc);

	return 0;
}

