#include <QFileDialog>
#include <QMenu>
#include <QDir>
#include <QFileInfo>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"
#include "cdlist.h"

#define CD_CHANGE_DISC_MAX	32

extern INT32 nDialogSelect;
extern bool bLoading;

static INT32 nCDChangeCount = 0;
static TCHAR szCDChangePath[CD_CHANGE_DISC_MAX][MAX_PATH];
static TCHAR szCDChangeTitle[CD_CHANGE_DISC_MAX][CDLIST_TEXT_SIZE];

static QString CdFilter(const TCHAR* pszName, const char* pszPatterns)
{
	return QString::fromUtf8(pszName) + QStringLiteral(" (") + QString::fromUtf8(pszPatterns) + QStringLiteral(")");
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
	if ((NULL == pszSelCue) || !QFileInfo::exists(QString::fromUtf8(pszSelCue))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_CD_IMAGE));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelCue ? pszSelCue : _T(""));
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	const TCHAR* pszExt = _tcsrchr(pszSelCue, _T('.'));
	if (NULL == pszExt || ((0 != _tcsicmp(_T(".cue"), pszExt)) && (0 != _tcsicmp(_T(".chd"), pszExt)) && (0 != _tcsicmp(_T(".ccd"), pszExt)))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_CD_IMAGE_FILE), pszSelCue);
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXTENSION), pszExt ? pszExt : _T(""), _T(".cue, .chd"));
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	if (_tcsstr(pszSelCue, _T("//"))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_CD_IMAGE));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelCue);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	return true;
}

static void QuickOpenExit()
{
	nQuickOpen = 0;
	memset(szAppQuickPath, 0, sizeof(szAppQuickPath));
}

static bool ArchiveSetQuickPath(const TCHAR* pszSelArc)
{
	if ((NULL == pszSelArc) || !QFileInfo::exists(QString::fromUtf8(pszSelArc))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("Zip / 7z:\n\n"));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelArc ? pszSelArc : _T(""));
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	const TCHAR* pszExt = _tcsrchr(pszSelArc, _T('.'));
	if (NULL == pszExt || ((0 != _tcsicmp(_T(".zip"), pszExt)) && (0 != _tcsicmp(_T(".7z"), pszExt)))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("Zip / 7z:\n\n"));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXTENSION), pszExt ? pszExt : _T(""), _T(".zip / .7z"));
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	if (_tcsstr(pszSelArc, _T("//"))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("Zip / 7z:\n\n"));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelArc);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return false;
	}

	const TCHAR* pszSep = _tcsrchr(pszSelArc, _T('/'));
	if (NULL == pszSep) {
		return false;
	}

	memset(szAppQuickPath, 0, sizeof(szAppQuickPath));
	_tcsncpy(szAppQuickPath, pszSelArc, pszSep + 1 - pszSelArc);

	return true;
}

INT32 BurnerQuickLoad(const INT32 nMode, const TCHAR* pszSelect)
{
	if (NULL == pszSelect || _tcslen(pszSelect) >= MAX_PATH) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_OPEN), pszSelect ? pszSelect : _T(""));
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return -1;
	}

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
				QuickOpenExit();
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
		RomDataExit();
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
			const TCHAR* pszDrvName = NULL;
			switch (CDListGetPlatform(pszSelect)) {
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
					break;
			}
			if (pszDrvName) {
				nDrvIdx = CDSystemGetDrvIndex(pszDrvName);
			}
			break;
		}

		case 4:
			nDrvIdx = ArchiveNameFindDrv(pszSelect);
			break;

		default:
			break;
	}
	if (nDrvIdx < 0) {
		QuickOpenExit();
		if (bRDMode) {
			_tcscpy(szRomdataName, szBackup);
			RomDataInit();
		}
		return -1;
	}
	if (bRDMode) {
		_tcscpy(szRomdataName, szBackup);
		RomDataInit();
	}

	QuitGame();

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
			_tcsncpy(CDEmuImage, pszSelect, MAX_PATH - 1);
			break;

		default:
			break;
	}

	nDialogSelect = nBurnDrvActive = nDrvIdx;
	bLoading = true;
	StopReplay();
	DrvInit(nDrvIdx, true);
	bAltPause = 0;
	AudSoundPlay();
	QuickOpenExit();
	bLoading = false;
	if (bVidAutoSwitchFull) {
		nVidFullscreen = 1;
		POST_INITIALISE_MESSAGE;
	}
	if (3 == nMode) {
		memset(CDEmuImage, 0, sizeof(CDEmuImage));
	}

	return 0;
}

void QuickLoadDialog(INT32 nMode)
{
	const TCHAR* pszFormat = FBALoadStringEx(hAppInst, IDS_DISK_FILE_ROMDATA, true);
	const char* pszPatterns = "*.dat";
	switch (nMode) {
		case 2: pszFormat = FBALoadStringEx(hAppInst, IDS_DISK_FILE_IPSPATCH, true); break;
		case 3: pszFormat = FBALoadStringEx(hAppInst, IDS_DISK_FILE_CDIMAGE, true); pszPatterns = "*.cue *.chd"; break;
		case 4: pszFormat = FBALoadStringEx(hAppInst, IDS_DISK_FILE_ARCHIVE, true); pszPatterns = "*.zip *.7z"; break;
		default: break;
	}
	TCHAR szName[150];
	_stprintf(szName, pszFormat, _T("FBNeo"));
	const QString szFile = QFileDialog::getOpenFileName(NULL, QString(), QDir::currentPath(), CdFilter(szName, pszPatterns));
	if (szFile.isEmpty()) {
		return;
	}
	BurnerQuickLoad(nMode, szFile.toUtf8().constData());
}

void CDSelectImage()
{
	nCDEmuSelect = 0;
	if (bDrvOkay) {
		return;
	}
	QString szStart = QString::fromUtf8(CDEmuImage);
	if (szStart.isEmpty()) {
		szStart = QString::fromUtf8(szNeoCDGamesDir);
	}
	const QString szFile = QFileDialog::getOpenFileName(NULL, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_CD_SELECT_IMAGE_TITLE, true)), szStart,
		CdFilter(FBALoadStringEx(hAppInst, IDS_CD_SELECT_FILTER, true), "*.cue *.chd"));
	if (!szFile.isEmpty()) {
		_tcsncpy(CDEmuImage, szFile.toUtf8().constData(), MAX_PATH - 1);
		CDEmuImage[MAX_PATH - 1] = 0;
	}
}

QString CDSelectImageText()
{
	QString szText = QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_CD_SELECT_IMAGE, true));
	if (nCDEmuSelect == 0 && CDEmuImage[0]) {
		QString szImage = QFileInfo(QString::fromUtf8(CDEmuImage)).fileName();
		if (szImage.size() > 12) {
			szImage = szImage.left(12) + QStringLiteral("...");
		}
		szText += QStringLiteral("\t") + szImage;
	}
	return szText;
}


static INT32 CDChangeScanDir(const QString& szDir, const TCHAR* pszGroup)
{
	const QStringList Files = QDir(szDir).entryList({ QStringLiteral("*.cue"), QStringLiteral("*.ccd"), QStringLiteral("*.chd") }, QDir::Files, QDir::Name | QDir::IgnoreCase);
	INT32 nImages = 0;
	for (const QString& szName : Files) {
		nImages++;
		if (nCDChangeCount >= CD_CHANGE_DISC_MAX) {
			continue;
		}
		TCHAR szPath[MAX_PATH];
		_tcsncpy(szPath, QDir(szDir).filePath(szName).toUtf8().constData(), MAX_PATH - 1);
		szPath[MAX_PATH - 1] = 0;
		TCHAR szGroup[CDLIST_TEXT_SIZE];
		if (CDInfo_ImageDiscGroup(szPath, szGroup, CDLIST_TEXT_SIZE, szCDChangeTitle[nCDChangeCount], CDLIST_TEXT_SIZE) && !_tcsicmp(szGroup, pszGroup)) {
			_tcscpy(szCDChangePath[nCDChangeCount++], szPath);
		}
	}
	return nImages;
}

static void CDChangeFindDiscs(const TCHAR* pszGroup)
{
	nCDChangeCount = 0;

	const QFileInfo Current(QString::fromUtf8(CDEmuImage));
	const QString szDir = Current.dir().path();
	if (CDChangeScanDir(szDir, pszGroup) > 2) {
		return;
	}

	QDir Parent(szDir);
	const QString szCurrent = Parent.dirName();
	if (!Parent.cdUp()) {
		return;
	}
	for (const QString& szSub : Parent.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase)) {
		if (nCDChangeCount >= CD_CHANGE_DISC_MAX) break;
		if (szSub.compare(szCurrent, Qt::CaseInsensitive) == 0) continue;
		CDChangeScanDir(Parent.filePath(szSub), pszGroup);
	}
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
	const QFileInfo Current(QString::fromUtf8(CDEmuImage));
	const QString szFile = QFileDialog::getOpenFileName(NULL, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_CD_SELECT_IMAGE_TITLE, true)),
		CDEmuImage[0] ? Current.dir().path() : QString(), CdFilter(FBALoadStringEx(hAppInst, IDS_CD_SELECT_FILTER, true), "*.cue *.ccd *.chd"));
	if (!szFile.isEmpty()) {
		CDChangeDisc(szFile.toUtf8().constData());
	}
}

void CDChangeDiscMenu()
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

	QMenu Popup;
	for (INT32 i = 0; i < nCDChangeCount; i++) {
		QAction* pAction = Popup.addAction(QString::fromUtf8(szCDChangeTitle[i]) + QStringLiteral("\t") + QFileInfo(QString::fromUtf8(szCDChangePath[i])).fileName());
		pAction->setData(i + 1);
		if (QString::fromUtf8(szCDChangePath[i]) == QString::fromUtf8(CDEmuImage)) {
			pAction->setCheckable(true);
			pAction->setChecked(true);
			pAction->setEnabled(false);
		}
	}
	Popup.addSeparator();
	Popup.addAction(QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_CD_CHANGE_OTHER, true)))->setData(CD_CHANGE_DISC_MAX + 1);

	QPoint Pos;
	QWindow* pWindow = ScrnGetWindow();
	if (pWindow) {
		ScrnPrepareDialog(&Popup);
		if (Popup.windowHandle()) Popup.windowHandle()->setTransientParent(ScrnGetTopWindow());
		Pos = pWindow->mapToGlobal(QPoint(pWindow->width() / 4, pWindow->height() / 4));
	}
	QAction* pChosen = Popup.exec(Pos);
	const INT32 nSelect = pChosen ? pChosen->data().toInt() : 0;

	if (nSelect >= 1 && nSelect <= nCDChangeCount) {
		CDChangeDisc(szCDChangePath[nSelect - 1]);
	} else if (nSelect == CD_CHANGE_DISC_MAX + 1) {
		CDChangeOtherImage();
	}
}
