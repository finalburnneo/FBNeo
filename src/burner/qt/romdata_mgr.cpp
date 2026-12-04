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
#include <QFileInfo>
#include <QPixmap>
#include <QMouseEvent>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"

namespace {

class ImageLabel : public QLabel
{
public:
	std::function<void()> OnClick;
	ImageLabel(QWidget* pParent) : QLabel(pParent) { setAlignment(Qt::AlignCenter); setMinimumSize(200, 150); }
	void mousePressEvent(QMouseEvent*) override { if (OnClick) OnClick(); }
};

QString CoverFile(const TCHAR* pszPath, const QString& szRomSet, const QString& szDrvName)
{
	QString szFile = QString::fromUtf8(pszPath) + szRomSet + QStringLiteral(".png");
	if (!QFileInfo::exists(szFile)) {
		szFile = QString::fromUtf8(pszPath) + szDrvName + QStringLiteral(".png");
	}
	return QFileInfo::exists(szFile) ? szFile : QString();
}

class RomDataManagerDialog : public QDialog
{
public:
	QTreeWidget* pList;
	QLineEdit* pDatPath;
	QLineEdit* pDriver;
	QLineEdit* pHardware;
	ImageLabel* pTitle;
	ImageLabel* pPreview;
	QPixmap TitlePix, PreviewPix;
	QString szPlay;

	RomDataManagerDialog()
	{
		TCHAR szDialogTitle[200] = { 0 };
		_sntprintf(szDialogTitle, 200, FBALoadStringEx(hAppInst, IDS_ROMDATAMANAGER_TITLE, true), _T(APP_TITLE), _T(SEPERATOR_1), _T(SEPERATOR_1));
		setWindowTitle(QString::fromUtf8(szDialogTitle));

		pList = new QTreeWidget(this);
		pList->setRootIsDecorated(false);
		pList->setUniformRowHeights(true);
		pList->setAllColumnsShowFocus(true);
		pList->setHeaderLabels({ QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_ROMDATA_FULLNAME, true)), QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_ROMDATA_ROMSET, true)),
			QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_ROMDATA_DRIVER, true)), QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_ROMDATA_DATPATH, true)) });
		pList->setColumnWidth(0, 317 * logicalDpiX() / 96);
		pList->setColumnWidth(1, 100 * logicalDpiX() / 96);
		pList->setColumnWidth(2, 100 * logicalDpiX() / 96);
		pList->setColumnHidden(3, true);
		pList->setSortingEnabled(true);
		pList->sortByColumn(0, Qt::AscendingOrder);
		pList->setMinimumSize(560, 320);

		auto MakeText = [this]() {
			QLineEdit* p = new QLineEdit(this);
			p->setReadOnly(true);
			p->setFrame(false);
			p->setFocusPolicy(Qt::NoFocus);
			return p;
		};
		pDatPath = MakeText();
		pDriver = MakeText();
		pHardware = MakeText();
		QFrame* pInfo = new QFrame(this);
		pInfo->setFrameStyle(QFrame::StyledPanel | QFrame::Sunken);
		QFormLayout* pForm = new QFormLayout(pInfo);
		pForm->addRow(QStringLiteral("Dat path:"), pDatPath);
		pForm->addRow(QStringLiteral("Driver:"), pDriver);
		pForm->addRow(QStringLiteral("Hardware:"), pHardware);
		QGroupBox* pSelect = new QGroupBox(QStringLiteral("Select Game"), this);
		QVBoxLayout* pSelLayout = new QVBoxLayout(pSelect);
		pSelLayout->addWidget(pList, 1);
		pSelLayout->addWidget(pInfo);

		pTitle = new ImageLabel(this);
		pPreview = new ImageLabel(this);
		QGroupBox* pTitleBox = new QGroupBox(QStringLiteral("Title"), this);
		(new QVBoxLayout(pTitleBox))->addWidget(pTitle);
		QGroupBox* pPreviewBox = new QGroupBox(QStringLiteral("Preview"), this);
		(new QVBoxLayout(pPreviewBox))->addWidget(pPreview);

		QPushButton* pScan = new QPushButton(QStringLiteral("Scan Dats"), this);
		QPushButton* pDirs = new QPushButton(QStringLiteral("Directories..."), this);
		QCheckBox* pSubDirs = new QCheckBox(QStringLiteral("Scan sub-dirs"), this);
		pSubDirs->setChecked(bRDListScanSub);
		QGroupBox* pOptions = new QGroupBox(QStringLiteral("Options"), this);
		QGridLayout* pOptGrid = new QGridLayout(pOptions);
		pOptGrid->addWidget(pScan, 0, 0);
		pOptGrid->addWidget(pDirs, 0, 1);
		pOptGrid->addWidget(pSubDirs, 1, 0, 1, 2);

		QPushButton* pPlay = new QPushButton(QStringLiteral("Play"), this);
		QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), this);
		pPlay->setDefault(true);
		for (QPushButton* p : { pScan, pDirs, pCancel }) p->setAutoDefault(false);
		QHBoxLayout* pButtons = new QHBoxLayout();
		pButtons->addStretch(1);
		pButtons->addWidget(pCancel);
		pButtons->addWidget(pPlay);

		QVBoxLayout* pRight = new QVBoxLayout();
		pRight->addWidget(pTitleBox, 1);
		pRight->addWidget(pPreviewBox, 1);
		pRight->addWidget(pOptions);
		pRight->addLayout(pButtons);
		QHBoxLayout* pLayout = new QHBoxLayout(this);
		pLayout->addWidget(pSelect, 1);
		pLayout->addLayout(pRight);

		connect(pList, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* pItem) { ShowSelection(pItem); });
		connect(pList, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem*) { Play(); });
		connect(pPlay, &QPushButton::clicked, this, [this] { Play(); });
		connect(pCancel, &QPushButton::clicked, this, [this] { reject(); });
		connect(pScan, &QPushButton::clicked, this, [this] { FillList(); pList->setFocus(); });
		connect(pDirs, &QPushButton::clicked, this, [this] { SupportDirCreate(this); FillList(); pList->setFocus(); });
		connect(pSubDirs, &QCheckBox::toggled, this, [this](bool b) { bRDListScanSub = b; FillList(); pList->setFocus(); });
		pTitle->OnClick = [this] { Zoom(TitlePix); };
		pPreview->OnClick = [this] { Zoom(PreviewPix); };

		FillList();
	}

	static void AddItem(const TCHAR* pszDatFile, void* pUser)
	{
		QTreeWidget* pList = (QTreeWidget*)pUser;
		QString szFullName, szRomSet, szDrvName, szHardware;
		if (!RomdataListInfo(pszDatFile, &szFullName, &szRomSet, &szDrvName, &szHardware)) {
			return;
		}
		QTreeWidgetItem* pItem = new QTreeWidgetItem({ szFullName, szRomSet, szDrvName, QString::fromUtf8(pszDatFile) });
		for (INT32 c = 0; c < 3; c++) pItem->setToolTip(c, QString::fromUtf8(pszDatFile));
		pList->addTopLevelItem(pItem);
	}

	void FillList()
	{
		ClearSelection();
		pList->setSortingEnabled(false);
		pList->clear();
		RomdataListFindDats(szAppRomdataPath, AddItem, pList);
		pList->setSortingEnabled(true);
	}

	void ClearSelection()
	{
		pDatPath->clear();
		pDriver->clear();
		pHardware->clear();
		TitlePix = PreviewPix = QPixmap();
		pTitle->clear();
		pPreview->clear();
	}

	void ShowPix(ImageLabel* pLabel, const QPixmap& Pix)
	{
		if (Pix.isNull()) {
			pLabel->clear();
			return;
		}
		pLabel->setPixmap(Pix.scaled(pLabel->contentsRect().size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
	}

	void ShowSelection(QTreeWidgetItem* pItem)
	{
		ClearSelection();
		if (pItem == NULL) return;
		const QByteArray szSelDat = pItem->text(3).toUtf8();
		QString szFullName, szRomSet, szDrvName, szHardware;
		if (!RomdataListInfo(szSelDat.constData(), &szFullName, &szRomSet, &szDrvName, &szHardware)) {
			return;
		}
		pDatPath->setText(pItem->text(3));
		pDatPath->setCursorPosition(0);
		pDriver->setText(szDrvName);
		pHardware->setText(szHardware);
		const QString szTitle = CoverFile(szAppTitlesPath, szRomSet, szDrvName);
		const QString szPreview = CoverFile(szAppPreviewsPath, szRomSet, szDrvName);
		if (!szTitle.isEmpty()) TitlePix.load(szTitle);
		if (!szPreview.isEmpty()) PreviewPix.load(szPreview);
		ShowPix(pTitle, TitlePix);
		ShowPix(pPreview, PreviewPix);
	}

	void Zoom(const QPixmap& Pix)
	{
		if (Pix.isNull()) return;
		QDialog Dlg(this);
		Dlg.setWindowTitle(windowTitle());
		QLabel* pLabel = new QLabel(&Dlg);
		pLabel->setPixmap(Pix.scaled(QSize(580, 415) * logicalDpiX() / 96, Qt::KeepAspectRatio, Qt::SmoothTransformation));
		(new QVBoxLayout(&Dlg))->addWidget(pLabel);
		Dlg.exec();
	}

	void Play()
	{
		QTreeWidgetItem* pItem = pList->currentItem();
		if (pItem == NULL) return;
		szPlay = pItem->text(3);
		accept();
	}
};

}

INT32 RomDataManagerInit()
{
	RomDataStateBackup();

	QString szPlay;
	{
		RomDataManagerDialog Dlg;
		ScrnPrepareDialog(&Dlg);
		if (Dlg.windowHandle() && ScrnGetWindow()) {
			Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
		}
		Dlg.pList->setFocus();
		Dlg.exec();
		szPlay = Dlg.szPlay;
	}

	RomDataStateRestore();
	if (!szPlay.isEmpty()) {
		RomDataLoadDriver(szPlay.toUtf8().constData());
	}

	return 0;
}
