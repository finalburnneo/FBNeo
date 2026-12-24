#include <QDialog>
#include <QTreeWidget>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QCheckBox>
#include <QGroupBox>
#include <QBoxLayout>
#include <QGridLayout>
#include <QFormLayout>
#include <QMessageBox>
#include <QProgressBar>
#include <QTimer>
#include <QFileInfo>
#include <QPixmap>
#include <QMouseEvent>
#include <QWindow>
#include <atomic>
#include <thread>

#include "burner.h"
#include "scrn_qt.h"
#include "cdlistcache.h"

bool bNeoCDListScanSub = false;

namespace {

CDLibrary* pCDLibrary = NULL;
INT32 nSelectedItem   = -1;
INT32 nSortColumn     = 0;
INT32 nSortDescending = 0;
INT32 nRunPlatform    = CDLIST_PLATFORM_UNKNOWN;

const CDLibraryEntry* GetLibraryEntry(INT32 nIndex)
{
	if (!pCDLibrary || nIndex < 0 || (UINT32)nIndex >= pCDLibrary->nCount)
		return NULL;

	return &pCDLibrary->pEntries[nIndex];
}

const TCHAR* GetPreviewName(const CDLibraryEntry* pEntry)
{
	if (!pEntry)
		return _T("");

	return pEntry->szShortName[0] ? pEntry->szShortName : pEntry->szTitle;
}

QPixmap LoadImage(const TCHAR* pszDirectory, const char* pszArchive, const QString& szName)
{
	QPixmap Pix;
	const QString szFile = QString::fromUtf8(pszDirectory) + szName + QStringLiteral(".png");
	if (QFileInfo::exists(szFile) && Pix.load(szFile)) {
		return Pix;
	}
	char szZip[MAX_PATH * 2];
	snprintf(szZip, sizeof(szZip), "%s%s", pszDirectory, pszArchive);
	if (QFileInfo::exists(QString::fromUtf8(szZip) + QStringLiteral(".zip")) || QFileInfo::exists(QString::fromUtf8(szZip) + QStringLiteral(".7z"))) {
		const QByteArray szImage = (QString::fromUtf8(pszArchive) + QLatin1Char('/') + szName + QStringLiteral(".png")).toUtf8();
		void* pBuf = NULL;
		INT32 nLen = 0;
		if (ZipLoadOneFile(szZip, szImage.constData(), &pBuf, &nLen) == 0 && pBuf) {
			Pix.loadFromData((const uchar*)pBuf, (uint)nLen, "PNG");
			free(pBuf);
		}
	}
	return Pix;
}

QPixmap LoadEntryPreview(const CDLibraryEntry* pEntry, INT32 nSide)
{
	if (!pEntry)
		return QPixmap();

	const QString szName = QString::fromUtf8((pEntry->nPlatform == CDLIST_PLATFORM_PCECD) ? "pcecd_" : ((pEntry->nPlatform == CDLIST_PLATFORM_SEGACD) ? "segacd_" : ((pEntry->nPlatform == CDLIST_PLATFORM_PSX) ? "psx_" : "ngcd_")))
		+ QString::fromUtf8(GetPreviewName(pEntry));

	if (!nSide) {
		return LoadImage(szNeoCDCoverDir, "cdcovers", szName);
	}

	QPixmap Pix = LoadImage(szNeoCDPreviewDir, "cdpreviews", szName);
	if (Pix.isNull()) {
		Pix = LoadImage(szAppPreviewsPath, "previews", szName);
	}
	return Pix;
}

const char* PlatformText(INT32 nPlatform)
{
	if (nPlatform == CDLIST_PLATFORM_NEOCD)
		return "Neo Geo CD";
	if (nPlatform == CDLIST_PLATFORM_PCECD)
		return "PCE CD";
	if (nPlatform == CDLIST_PLATFORM_SEGACD)
		return "Sega CD";
	if (nPlatform == CDLIST_PLATFORM_PSX)
		return "PlayStation";

	return "Unknown";
}

QString EntryIDText(const CDLibraryEntry* pEntry)
{
	if (pEntry && pEntry->nPlatform == CDLIST_PLATFORM_NEOCD && pEntry->nSource == CDLIST_SOURCE_GAMEDB)
		return QStringLiteral("%1").arg(pEntry->nNeoID, 4, 16, QLatin1Char('0')).toUpper();

	return QString::fromUtf8(pEntry ? pEntry->szShortName : "");
}

int CompareEntries(const void* pLeft, const void* pRight)
{
	const CDLibraryEntry* pA = (const CDLibraryEntry*)pLeft;
	const CDLibraryEntry* pB = (const CDLibraryEntry*)pRight;

	INT32 nResult = 0;
	switch (nSortColumn) {
		case 1:
			nResult = _tcsicmp(PlatformText(pA->nPlatform), PlatformText(pB->nPlatform));
			break;
		case 2:
			if (pA->nPlatform != pB->nPlatform)
				nResult = pA->nPlatform - pB->nPlatform;
			else if (pA->nPlatform == CDLIST_PLATFORM_NEOCD)
				nResult = pA->nNeoID < pB->nNeoID ? -1 : pA->nNeoID > pB->nNeoID;
			else
				nResult = _tcsicmp(pA->szShortName, pB->szShortName);
			break;
		case 3:
			nResult = pA->nAudioTrackCount - pB->nAudioTrackCount;
			break;
		default:
			nResult = _tcsicmp(pA->szTitle, pB->szTitle);
			break;
	}

	if (!nResult)
		nResult = _tcsicmp(pA->szPath, pB->szPath);

	return nSortDescending ? -nResult : nResult;
}

INT32 PlatformAvailable(INT32 nPlatform)
{
#ifdef BUILD_NEOGEO
	if (nPlatform == CDLIST_PLATFORM_NEOCD) return 1;
#endif
#ifdef BUILD_PCE
	if (nPlatform == CDLIST_PLATFORM_PCECD) return 1;
#endif
#ifdef BUILD_MEGADRIVE
	if (nPlatform == CDLIST_PLATFORM_SEGACD) return 1;
#endif
#ifdef BUILD_PSX
	if (nPlatform == CDLIST_PLATFORM_PSX) return 1;
#endif
	return 0;
}


struct CDScanContext {
	std::atomic<bool> bCancel { false };
	std::atomic<bool> bDone { false };
	std::atomic<UINT32> nTotal { 0 };
	std::atomic<UINT32> nCompleted { 0 };
	CDLibrary* pResult = NULL;
	INT32 nStatus = CDLIBRARY_SCAN_INVALID_ARGUMENT;
};

INT32 ScanCancelled(void* pUser)
{
	CDScanContext* pContext = (CDScanContext*)pUser;
	return !pContext || pContext->bCancel.load();
}

void ScanProgress(INT32, UINT32 nTotal, UINT32 nCompleted, void* pUser)
{
	CDScanContext* pContext = (CDScanContext*)pUser;
	if (!pContext)
		return;

	pContext->nTotal = nTotal;
	pContext->nCompleted = nCompleted;
}

class ScanWaitDialog : public QDialog
{
public:
	std::function<void()> OnReject;
	ScanWaitDialog(QWidget* pParent) : QDialog(pParent) {}
	void reject() override { if (OnReject) OnReject(); }
};

class CoverLabel : public QLabel
{
public:
	std::function<void()> OnClick;
	CoverLabel(QWidget* pParent) : QLabel(pParent) { setAlignment(Qt::AlignCenter); setMinimumSize(200, 150); }
	void mousePressEvent(QMouseEvent*) override { if (OnClick) OnClick(); }
};

class NeoCDListDialog : public QDialog
{
public:
	QTreeWidget* pList;
	QLineEdit* pShort;
	QLineEdit* pPublisher;
	QLineEdit* pImage;
	QLineEdit* pAudio;
	CoverLabel* pFront;
	CoverLabel* pBack;
	QPushButton* pPlay;
	QPixmap FrontPix, BackPix;
	QPixmap CDIcons[2];

	NeoCDListDialog()
	{
		TCHAR szTitle[200];
		_sntprintf(szTitle, 200, FBALoadStringEx(hAppInst, IDS_NGCD_DIAG_TITLE, true), _T(APP_TITLE), _T(SEPERATOR_1), _T(SEPERATOR_1));
		setWindowTitle(QString::fromUtf8(szTitle));

		pList = new QTreeWidget(this);
		pList->setRootIsDecorated(false);
		pList->setUniformRowHeights(true);
		pList->setAllColumnsShowFocus(true);
		pList->setHeaderLabels({ QStringLiteral("Title"), QStringLiteral("Platform"), QStringLiteral("ID / Short Name"), QStringLiteral("Audio") });
		const INT32 nWidths[] = { 250, 85, 115, 55 };
		for (INT32 i = 0; i < 4; i++) pList->setColumnWidth(i, nWidths[i] * logicalDpiX() / 96);
		pList->header()->setSectionsClickable(true);
		pList->header()->setSortIndicatorShown(true);
		pList->header()->setSortIndicator(nSortColumn, nSortDescending ? Qt::DescendingOrder : Qt::AscendingOrder);
		pList->setMinimumSize(560, 320);

		if (bEnableIcons) {
			switch (nIconsSize) {
				case ICON_16x16: nIconsSizeXY = 16; break;
				case ICON_24x24: nIconsSizeXY = 24; break;
				case ICON_32x32: nIconsSizeXY = 32; break;
			}
			for (INT32 i = 0; i < 2; i++) CDIcons[i] = QtCDImageIcon(i, nIconsSizeXY);
			pList->setIconSize(QSize(nIconsSizeXY, nIconsSizeXY));
		}

		auto MakeText = [this]() {
			QLineEdit* p = new QLineEdit(this);
			p->setReadOnly(true);
			p->setFrame(false);
			p->setFocusPolicy(Qt::NoFocus);
			return p;
		};
		pShort = MakeText();
		pPublisher = MakeText();
		pImage = MakeText();
		pAudio = MakeText();
		QFrame* pInfo = new QFrame(this);
		pInfo->setFrameStyle(QFrame::StyledPanel | QFrame::Sunken);
		QFormLayout* pForm = new QFormLayout(pInfo);
		pForm->addRow(QStringLiteral("Short name:"), pShort);
		pForm->addRow(QStringLiteral("Released by:"), pPublisher);
		pForm->addRow(QStringLiteral("Disc Image:"), pImage);
		pForm->addRow(QStringLiteral("Audio Tracks:"), pAudio);

		pFront = new CoverLabel(this);
		pBack = new CoverLabel(this);
		QGroupBox* pCoverBox = new QGroupBox(QStringLiteral("CD Cover"), this);
		(new QVBoxLayout(pCoverBox))->addWidget(pFront);
		QGroupBox* pPreviewBox = new QGroupBox(QStringLiteral("Game Preview"), this);
		(new QVBoxLayout(pPreviewBox))->addWidget(pBack);

		QPushButton* pScan = new QPushButton(QStringLiteral("Scan Games"), this);
		QPushButton* pDirs = new QPushButton(QStringLiteral("Directories..."), this);
		QCheckBox* pSubDirs = new QCheckBox(QStringLiteral("Scan sub-dirs"), this);
		pSubDirs->setChecked(bNeoCDListScanSub);
		QGroupBox* pOptions = new QGroupBox(QStringLiteral("Options"), this);
		QGridLayout* pOptGrid = new QGridLayout(pOptions);
		pOptGrid->addWidget(pScan, 0, 0);
		pOptGrid->addWidget(pDirs, 0, 1);
		pOptGrid->addWidget(pSubDirs, 1, 0, 1, 2);

		pPlay = new QPushButton(QStringLiteral("Play"), this);
		QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), this);
		pPlay->setDefault(true);
		for (QPushButton* p : { pScan, pDirs, pCancel }) p->setAutoDefault(false);
		QHBoxLayout* pButtons = new QHBoxLayout();
		pButtons->addStretch(1);
		pButtons->addWidget(pCancel);
		pButtons->addWidget(pPlay);

		QVBoxLayout* pLeft = new QVBoxLayout();
		pLeft->addWidget(pList, 1);
		pLeft->addWidget(pInfo);
		QVBoxLayout* pRight = new QVBoxLayout();
		pRight->addWidget(pCoverBox, 1);
		pRight->addWidget(pPreviewBox, 1);
		pRight->addWidget(pOptions);
		pRight->addLayout(pButtons);
		QHBoxLayout* pLayout = new QHBoxLayout(this);
		pLayout->addLayout(pLeft, 1);
		pLayout->addLayout(pRight);

		connect(pList, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* pItem) {
			if (pItem == NULL) { ClearSelectionUI(); return; }
			ShowEntryDetails(pItem->data(0, Qt::UserRole).toInt());
		});
		connect(pList, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem*) {
			if (SelectForPlay()) accept();
		});
		connect(pList->header(), &QHeaderView::sectionClicked, this, [this](int nColumn) {
			if (nSortColumn == nColumn)
				nSortDescending ^= 1;
			else {
				nSortColumn = nColumn;
				nSortDescending = 0;
			}
			pList->header()->setSortIndicator(nSortColumn, nSortDescending ? Qt::DescendingOrder : Qt::AscendingOrder);
			PopulateList();
		});
		pFront->OnClick = [this] { ShowZoom(FrontPix); };
		pBack->OnClick = [this] { ShowZoom(BackPix); };
		connect(pPlay, &QPushButton::clicked, this, [this] { if (SelectForPlay()) accept(); });
		connect(pCancel, &QPushButton::clicked, this, [this] { reject(); });
		connect(pScan, &QPushButton::clicked, this, [this] {
			ClearSelectionUI();
			ScanLibrary();
			pList->setFocus();
		});
		connect(pDirs, &QPushButton::clicked, this, [this] {
			TCHAR szPrevious[MAX_PATH];
			_tcsncpy(szPrevious, szNeoCDGamesDir, MAX_PATH - 1);
			szPrevious[MAX_PATH - 1] = _T('\0');
			SupportDirCreate(this);
			if (_tcsicmp(szPrevious, szNeoCDGamesDir)) {
				ClearSelectionUI();
				ScanLibrary();
			}
			pList->setFocus();
		});
		connect(pSubDirs, &QCheckBox::toggled, this, [this](bool b) { bNeoCDListScanSub = b; pList->setFocus(); });

		ClearSelectionUI();
	}

	void ShowPix(CoverLabel* pLabel, const QPixmap& Pix)
	{
		if (Pix.isNull()) {
			pLabel->clear();
			return;
		}
		pLabel->setPixmap(Pix.scaled(pLabel->contentsRect().size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
	}

	void ClearSelectionUI()
	{
		nSelectedItem = -1;
		pPlay->setEnabled(false);
		pShort->clear();
		pPublisher->clear();
		pImage->clear();
		pAudio->clear();
		FrontPix = BackPix = QPixmap();
		pFront->clear();
		pBack->clear();
	}

	void ShowEntryDetails(INT32 nIndex)
	{
		const CDLibraryEntry* pEntry = GetLibraryEntry(nIndex);
		if (!pEntry) {
			ClearSelectionUI();
			return;
		}

		QString szPublisher;
		if (pEntry->szCompany[0] && pEntry->szYear[0])
			szPublisher = QStringLiteral("%1 (%2)").arg(QString::fromUtf8(pEntry->szCompany), QString::fromUtf8(pEntry->szYear));
		else
			szPublisher = QString::fromUtf8(pEntry->szCompany) + QString::fromUtf8(pEntry->szYear);

		pShort->setText(QString::fromUtf8(pEntry->szShortName));
		pPublisher->setText(szPublisher);
		pImage->setText(QString::fromUtf8(pEntry->szDataPath[0] ? pEntry->szDataPath : pEntry->szPath));
		pImage->setCursorPosition(0);
		pAudio->setText(QString::number(pEntry->nAudioTrackCount));

		FrontPix = LoadEntryPreview(pEntry, 0);
		BackPix = LoadEntryPreview(pEntry, 1);
		ShowPix(pFront, FrontPix);
		ShowPix(pBack, BackPix);
		nSelectedItem = nIndex;
		pPlay->setEnabled(true);
	}

	void PopulateList()
	{
		ClearSelectionUI();
		pList->clear();

		if (pCDLibrary && pCDLibrary->nCount) {
			qsort(pCDLibrary->pEntries, pCDLibrary->nCount, sizeof(CDLibraryEntry), CompareEntries);
			QList<QTreeWidgetItem*> Items;
			for (UINT32 i = 0; i < pCDLibrary->nCount; i++) {
				const CDLibraryEntry* pEntry = &pCDLibrary->pEntries[i];
				QTreeWidgetItem* pItem = new QTreeWidgetItem({ QString::fromUtf8(pEntry->szTitle), QString::fromUtf8(PlatformText(pEntry->nPlatform)),
					EntryIDText(pEntry), QString::number(pEntry->nAudioTrackCount) });
				pItem->setData(0, Qt::UserRole, (INT32)i);
				if (bEnableIcons && pEntry->nIcon >= 0 && pEntry->nIcon < 2 && !CDIcons[pEntry->nIcon].isNull()) pItem->setIcon(0, CDIcons[pEntry->nIcon]);
				for (INT32 c = 0; c < 4; c++) pItem->setToolTip(c, QString::fromUtf8(pEntry->szPath));
				Items << pItem;
			}
			pList->addTopLevelItems(Items);
		}
	}

	void ScanLibrary()
	{
		CDScanContext Context;

		ScanWaitDialog Wait(this);
		Wait.setWindowTitle(QStringLiteral(APP_TITLE));
		QLabel* pLabel = new QLabel(QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_SCANNING_IMGS, true)), &Wait);
		QProgressBar* pBar = new QProgressBar(&Wait);
		pBar->setRange(0, 1);
		pBar->setValue(0);
		QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), &Wait);
		QVBoxLayout* pWaitLayout = new QVBoxLayout(&Wait);
		pWaitLayout->addWidget(pLabel);
		pWaitLayout->addWidget(pBar);
		pWaitLayout->addWidget(pCancel, 0, Qt::AlignRight);
		Wait.setMinimumWidth(360);
		auto Cancel = [&] {
			Context.bCancel = true;
			pCancel->setEnabled(false);
			pLabel->setText(QStringLiteral("Cancelling..."));
		};
		QObject::connect(pCancel, &QPushButton::clicked, &Wait, Cancel);
		Wait.OnReject = Cancel;

		std::thread Thread([&Context] {
			Context.nStatus = CDLibraryScan(szNeoCDGamesDir, bNeoCDListScanSub, ScanCancelled, ScanProgress, &Context, &Context.pResult);
			Context.bDone = true;
		});

		QTimer Timer;
		QObject::connect(&Timer, &QTimer::timeout, &Wait, [&] {
			UINT32 nTotal = Context.nTotal, nCompleted = Context.nCompleted;
			if (nTotal < 1) nTotal = 1;
			if (nCompleted > nTotal) nCompleted = nTotal;
			pBar->setRange(0, (int)nTotal);
			pBar->setValue((int)nCompleted);
			if (Context.bDone) {
				Wait.done(Context.nStatus == CDLIBRARY_SCAN_OK ? 1 : 0);
			}
		});
		Timer.start(50);
		const bool bAccepted = Wait.exec() == 1;
		Timer.stop();
		Context.bCancel = true;
		Thread.join();

		if (bAccepted && Context.nStatus == CDLIBRARY_SCAN_OK && Context.pResult) {
			CDLibraryFree(pCDLibrary);
			pCDLibrary = Context.pResult;
			Context.pResult = NULL;
			PopulateList();
		}
		CDLibraryFree(Context.pResult);
	}

	void ShowZoom(const QPixmap& Pix)
	{
		if (Pix.isNull() || nSelectedItem < 0) return;
		QDialog Zoom(this);
		Zoom.setWindowTitle(windowTitle());
		QLabel* pLabel = new QLabel(&Zoom);
		pLabel->setPixmap(Pix.scaled(QSize(580, 415) * logicalDpiX() / 96, Qt::KeepAspectRatio, Qt::SmoothTransformation));
		(new QVBoxLayout(&Zoom))->addWidget(pLabel);
		Zoom.exec();
	}

	bool SelectForPlay()
	{
		const CDLibraryEntry* pEntry = GetLibraryEntry(nSelectedItem);
		if (!pEntry) {
			QMessageBox::warning(this, QStringLiteral(APP_TITLE), QStringLiteral("Select a CD image first."));
			return false;
		}
		if (!PlatformAvailable(pEntry->nPlatform)) {
			QMessageBox::critical(this, QStringLiteral(APP_TITLE), QStringLiteral("The required CD driver is unavailable in this build."));
			return false;
		}
		const char* pszDrv = (pEntry->nPlatform == CDLIST_PLATFORM_NEOCD) ? "neocdz" : (pEntry->nPlatform == CDLIST_PLATFORM_SEGACD) ? "md_segacd" : (pEntry->nPlatform == CDLIST_PLATFORM_PSX) ? "psx" : "pce_scdsys";
		if (BurnDrvGetIndex((char*)pszDrv) < 0) {
			QMessageBox::critical(this, QStringLiteral(APP_TITLE), (pEntry->nPlatform == CDLIST_PLATFORM_NEOCD) ? QStringLiteral("The Neo Geo CD driver is unavailable.")
				: (pEntry->nPlatform == CDLIST_PLATFORM_SEGACD) ? QStringLiteral("The Sega CD driver is unavailable.")
				: (pEntry->nPlatform == CDLIST_PLATFORM_PSX) ? QStringLiteral("The PlayStation driver is unavailable.") : QStringLiteral("The PCE CD driver is unavailable."));
			return false;
		}
		const QFileInfo Info(QString::fromUtf8(pEntry->szPath));
		if (!pEntry->szPath[0] || !Info.exists() || Info.isDir()) {
			QMessageBox::critical(this, QStringLiteral(APP_TITLE), QStringLiteral("The selected CD image path is no longer valid."));
			return false;
		}
		nCDEmuSelect = 0;
		_tcsncpy(CDEmuImage, pEntry->szPath, MAX_PATH - 1);
		CDEmuImage[MAX_PATH - 1] = _T('\0');
		nRunPlatform = pEntry->nPlatform;
		return true;
	}
};

}

INT32 NeoCDList_Init()
{
	nRunPlatform = CDLIST_PLATFORM_UNKNOWN;
	{
		NeoCDListDialog Dlg;
		ScrnPrepareDialog(&Dlg);
		if (Dlg.windowHandle() && ScrnGetWindow()) {
			Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
		}
		Dlg.show();
		QTimer::singleShot(0, &Dlg, [&Dlg] { Dlg.ScanLibrary(); Dlg.pList->setFocus(); });
		Dlg.exec();
	}

	CDLibraryFree(pCDLibrary);
	pCDLibrary = NULL;
	nSelectedItem = -1;

#ifdef BUILD_NEOGEO
	if (nRunPlatform == CDLIST_PLATFORM_NEOCD) BurnerLoadDriver((TCHAR*)_T("neocdz"));
#endif
#ifdef BUILD_PCE
	if (nRunPlatform == CDLIST_PLATFORM_PCECD) BurnerLoadDriver((TCHAR*)_T("pce_scdsys"));
#endif
#ifdef BUILD_MEGADRIVE
	if (nRunPlatform == CDLIST_PLATFORM_SEGACD) BurnerLoadDriver((TCHAR*)_T("md_segacd"));
#endif
#ifdef BUILD_PSX
	if (nRunPlatform == CDLIST_PLATFORM_PSX) BurnerLoadDriver((TCHAR*)_T("psx"));
#endif

	return 0;
}
