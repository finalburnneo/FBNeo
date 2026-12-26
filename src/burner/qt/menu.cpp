#include <QApplication>
#include <QMenu>
#include <QMenuBar>
#include <QProxyStyle>
#include <QPalette>
#include <QPointer>
#include <QAction>
#include <QActionGroup>
#include <QWindow>
#include <QInputDialog>
#include <QLabel>
#include <QPushButton>
#include <QBoxLayout>
#include <QDialog>
#include <QIntValidator>
#include <QGroupBox>
#include <QLineEdit>
#include <QSlider>
#include <QMessageBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QDesktopServices>
#include <QUrl>
#include <functional>
#include <vector>

#include "burner.h"
#include "state.h"
#include "cdlist.h"
#include "scrn_qt.h"
#include "menu_qt.h"
#include "inp_qt.h"


extern TCHAR szPlaceHolder[MAX_PATH];
#if defined (FBNEO_DEBUG)
extern UINT8 DebugCPU_SekInitted;
#endif
bool uiOwnerDrawActive = true;
UINT32 nUiColorTheme = 1;
static void SetUiMode(bool bOwnerDraw, UINT32 nTheme);
static void SelectSkin();

bool bModelessMenu = false;
bool bAdaptivepopup = false;

bool bLoading = false;

namespace {

struct MenuEntry {
	QAction* pAction;
	std::function<bool()> Checked;
	std::function<bool()> Enabled;
	const TCHAR* szHotkey = NULL;
	QString szText;
	std::function<QString()> TextFn;
};

std::vector<MenuEntry> Entries;
QMenu* pMainMenu = NULL;
QMenu* pRecentMenu = NULL;
bool bPopupExec = false;
bool bPopupModeless = false;
INT32 nMenuBarOpen = 0;
bool bMenuLoopModeless = false;

QAction* Add(QMenu* pMenu, const QString& szText, std::function<void()> Fn, std::function<bool()> Checked = {}, std::function<bool()> Enabled = {})
{
	QAction* pAction = pMenu->addAction(szText);
	pAction->setCheckable((bool)Checked);
	QObject::connect(pAction, &QAction::triggered, [Fn]() { if (!bLoading) Fn(); });
	Entries.push_back({ pAction, Checked, Enabled });
	return pAction;
}

void Tag(QAction* pAction, const TCHAR* szHotkey, std::function<QString()> TextFn = {})
{
	for (MenuEntry& e : Entries) {
		if (e.pAction == pAction) {
			e.szHotkey = szHotkey;
			e.szText = pAction->text();
			e.TextFn = TextFn;
			return;
		}
	}
}

bool DrvOkay()
{
	return bDrvOkay != 0;
}


void SetWindowSize(INT32 nSize)
{
	if (nWindowSize != nSize) {
		nWindowSize = nSize;
		POST_INITIALISE_MESSAGE;
	}
}

void SetStretch(bool bFull, bool bAspect, bool bInteger)
{
	bVidFullStretch = bFull;
	bVidCorrectAspect = bAspect;
	bVidIntegerScale = bInteger;
	POST_INITIALISE_MESSAGE;
}

void GammaChanged()
{
	if (bDrvOkay) {
		SetBurnHighCol(nVidImageDepth);
		if (bRunPause) {
			VidRedraw();
		}
	}
}

void SetGamma(double fGamma)
{
	nGamma = fGamma;
	ComputeGammaLUT();
	bDoGamma = 1;
	GammaChanged();
}

static void GammaPreview()
{
	ComputeGammaLUT();
	if (bVidOkay && bDrvOkay) {
		VidRecalcPal();
		INT16* pBtemp = pBurnSoundOut;
		pBurnSoundOut = NULL;
		VidRedraw();
		VidPaint(0);
		pBurnSoundOut = pBtemp;
	}
}

static INT32 GammaToPos(double fGamma)
{
	return (fGamma > 1.0) ? (INT32)((fGamma - 1.0) * 10000.0 + 10001.0) : (INT32)(10000.0 - ((1.0 / fGamma) * 10000.0 - 10000.0));
}

static double PosToGamma(INT32 nPos)
{
	return (nPos > 10000) ? 1.0 + (nPos - 10000.0) / 10000.0 : 1.0 / (1.0 + ((10001.0 - nPos) / 10000.0));
}

void GammaOther()
{
	const double nOldGamma = nGamma;
	const INT32 bOldDoGamma = bDoGamma;
	InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
	AudBlankSound();
	bDoGamma = 1;
	if (bDrvOkay) {
		SetBurnHighCol(nVidImageDepth);
	}

	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("Select desired Gamma value"));
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	QSlider* pSlider = new QSlider(Qt::Horizontal, &Dlg);
	pSlider->setRange(1, 20000);
	pSlider->setSingleStep(200);
	pSlider->setPageStep(250);
	pSlider->setTickPosition(QSlider::TicksBelow);
	pSlider->setTickInterval(2500);
	pSlider->setMinimumWidth(320);
	QLineEdit* pEdit = new QLineEdit(&Dlg);
	pEdit->setFixedWidth(70);
	pEdit->setAlignment(Qt::AlignCenter);
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), &Dlg);
	pOk->setDefault(true);
	pCancel->setAutoDefault(false);
	QGroupBox* pBox = new QGroupBox(&Dlg);
	QHBoxLayout* pRow = new QHBoxLayout(pBox);
	pRow->addWidget(pSlider, 1);
	pRow->addWidget(pEdit);
	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addStretch(1);
	pButtons->addWidget(pCancel);
	pButtons->addWidget(pOk);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addWidget(pBox);
	pLayout->addLayout(pButtons);

	bool bUpdating = false;
	pSlider->setValue(GammaToPos(nGamma));
	pEdit->setText(QString::asprintf("%0.2f", nGamma));
	GammaPreview();
	QObject::connect(pSlider, &QSlider::valueChanged, &Dlg, [&](int nPos) {
		if (bUpdating) return;
		nGamma = PosToGamma(nPos);
		bUpdating = true;
		pEdit->setText(QString::asprintf("%0.2f", nGamma));
		bUpdating = false;
		GammaPreview();
	});
	QObject::connect(pEdit, &QLineEdit::textEdited, &Dlg, [&](const QString& szText) {
		bool bOk = false;
		const double fGamma = szText.toDouble(&bOk);
		if (!bOk || fGamma <= 0.0 || szText.contains(QLatin1Char('-'))) return;
		nGamma = fGamma;
		bUpdating = true;
		pSlider->setValue(GammaToPos(nGamma));
		bUpdating = false;
		GammaPreview();
	});
	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.accept(); });
	QObject::connect(pCancel, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });

	if (Dlg.exec() != QDialog::Accepted) {
		nGamma = nOldGamma;
		bDoGamma = bOldDoGamma;
		ComputeGammaLUT();
	} else if (nGamma > 0.999 && nGamma < 1.001) {
		nGamma = nOldGamma;
		bDoGamma = 0;
	} else {
		bDoGamma = 1;
		ComputeGammaLUT();
	}
	if (bDrvOkay) {
		SetBurnHighCol(nVidImageDepth);
		VidRecalcPal();
	}
	PausedRedraw();
	GameInpCheckMouse();
}

void SetScreenAspect(INT32* pnX, INT32* pnY, INT32 nX, INT32 nY)
{
	bMonitorAutoCheck = false;
	*pnX = nX;
	*pnY = nY;
	POST_INITIALISE_MESSAGE;
}

void CPUSpeed()
{
	AudBlankSound();

	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("Adjust speed of the emulated CPU"));
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	QSlider* pSlider = new QSlider(Qt::Horizontal, &Dlg);
	pSlider->setRange(0x80, 0x0200);
	pSlider->setSingleStep(0x05);
	pSlider->setPageStep(0x10);
	pSlider->setTickPosition(QSlider::TicksBelow);
	pSlider->setTickInterval(0x20);
	pSlider->setMinimumWidth(320);
	QLineEdit* pEdit = new QLineEdit(&Dlg);
	pEdit->setFixedWidth(60);
	pEdit->setAlignment(Qt::AlignCenter);
	pEdit->setValidator(new QIntValidator(0, 9999, pEdit));
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), &Dlg);
	pOk->setDefault(true);
	pCancel->setAutoDefault(false);
	QGroupBox* pBox = new QGroupBox(&Dlg);
	QHBoxLayout* pRow = new QHBoxLayout(pBox);
	pRow->addWidget(pSlider, 1);
	pRow->addWidget(pEdit);
	pRow->addWidget(new QLabel(QStringLiteral("%"), &Dlg));
	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addStretch(1);
	pButtons->addWidget(pCancel);
	pButtons->addWidget(pOk);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addWidget(pBox);
	pLayout->addLayout(pButtons);

	bool bUpdating = false;
	pSlider->setValue(nBurnCPUSpeedAdjust);
	pEdit->setText(QString::number((int)((double)nBurnCPUSpeedAdjust * 100 / 256 + 0.5)));
	QObject::connect(pSlider, &QSlider::valueChanged, &Dlg, [&](int nValue) {
		if (bUpdating) return;
		bUpdating = true;
		pEdit->setText(QString::number((int)((double)nValue * 100.0 / 256.0 + 0.5)));
		bUpdating = false;
	});
	QObject::connect(pEdit, &QLineEdit::textEdited, &Dlg, [&](const QString& szText) {
		bool bOk = false;
		INT32 nValue = szText.toInt(&bOk);
		if (!bOk) return;
		nValue = (nValue < 1) ? 1 : (nValue > 400) ? 400 : nValue;
		bUpdating = true;
		pSlider->setValue((int)((double)nValue * 256.0 / 100.0 + 0.5));
		bUpdating = false;
	});
	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.accept(); });
	QObject::connect(pCancel, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });

	if (Dlg.exec() == QDialog::Accepted) {
		INT32 nValue = pEdit->text().toInt();
		nValue = (nValue < 1) ? 1 : (nValue > 400) ? 400 : nValue;
		nBurnCPUSpeedAdjust = (INT32)((double)nValue * 256.0 / 100.0 + 0.5);
	}
	GameInpCheckMouse();
}

void BufferSize()
{
	bool bOk = false;
	INT32 nFrames = QInputDialog::getInt(NULL, QStringLiteral("Buffer size"), QStringLiteral("Number of frames in the sound buffer (= sound lag):"), nAudSegCount, 2, 60, 1, &bOk);
	if (bOk) {
		nAudSegCount = nFrames;
		POST_INITIALISE_MESSAGE;
	}
}

void ShaderSet(const QByteArray& szPath);
void ShaderLoad()
{
	AudBlankSound();
	QString szDir;
	if (szVidLibrashaderPreset[0]) {
		szDir = QFileInfo(QString::fromUtf8(szVidLibrashaderPreset)).absolutePath();
	}
	if (szDir.isEmpty() || !QDir(szDir).exists()) {
		szDir = QDir::currentPath() + QStringLiteral("/support/shaders");
	}
	const QString szFile = QFileDialog::getOpenFileName(NULL, QStringLiteral("Load shader"), szDir, QStringLiteral("RetroArch slang presets (*.slangp);;All files (*)"));
	if (!szFile.isEmpty()) {
		ShaderSet(szFile.toUtf8());
	}
	GameInpCheckMouse();
}

void ShaderSet(const QByteArray& szPath)
{
	if (!szPath.isEmpty() && VidQtGLBelow33() && QtGLOverrideNeedsRestart()) {
		VidQtShaderRemember(szPath.constData());
		if (QMessageBox::question(NULL, QStringLiteral(APP_TITLE),
				QStringLiteral("Shader presets need OpenGL 3.3. On this GPU FBNeo switches it on when it starts with a shader preset set.\n\nRestart FBNeo now with this shader? (the game restarts)"),
				QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) == QMessageBox::Yes) {
			QtGLOverrideRestart(szPath.constData());
		}
		return;
	}

	if (!VidQtSetShader(szPath.constData())) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, (TCHAR*)_T("Couldn't load shader \"%s\".\nSee the log for librashader's message (and docs/QT6_LIBRASHADER.md)."), szPath.constData());
		FBAPopupDisplay(PUF_TYPE_ERROR);
	}
	PausedRedraw();
}

void Snapshot(INT32 bType)
{
	if (!bDrvOkay) {
		return;
	}
	if (bType == 1) QDir().mkpath(QString::fromUtf8(szAppTitlesPath));
	if (bType == 2) QDir().mkpath(QString::fromUtf8(IsCDGame() ? szNeoCDPreviewDir : szAppPreviewsPath));

	const INT32 status = MakeScreenShot(bType);
	if (!status) {
		static const TCHAR* szSaved[3] = { _T("PNG saved"), _T("PNG saved as title"), _T("PNG saved as preview") };
		VidSNewShortMsg(szSaved[bType]);
	} else {
		TCHAR tmpmsg[256];
		_sntprintf(tmpmsg, 256, _T("PNG error %1d"), status);
		VidSNewShortMsg(tmpmsg, 0xFF3F3F);
	}
	PausedRedraw();
}

void LoadGame()
{
	if (kNetGame || bLoading) {
		return;
	}

	StopReplay();
	AviStop();

	bLoading = true;
	AudSoundStop();

	const INT32 nGame = SelDialog(0, NULL);

	if (nGame >= 0 && bDialogCancel == false) {
		DrvInit(nGame, true);
		bAltPause = 0;
		AudSoundPlay();
		bLoading = false;
		UpdatePreviousGameList();
		if (bVidAutoSwitchFull) {
			nVidFullscreen = 1;
			POST_INITIALISE_MESSAGE;
		}

		POST_INITIALISE_MESSAGE;
	} else {
		GameInpCheckMouse();
		AudSoundPlay();
		bLoading = false;
	}
}

void StateSlotChanged()
{
	TCHAR szString[256];
	_sntprintf(szString, 256, _T("State slot %i is active"), nSavestateSlot);
	VidSNewShortMsg(szString);
	PausedRedraw();
}

void About()
{
	InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
	AudBlankSound();
	AboutCreate();
	GameInpCheckMouse();
}


static void RebuildArtwork(QMenu* pMenu)
{
	pMenu->clear();
	auto Item = [](QMenu* pM, const QString& szText, bool bChecked, std::function<void()> Fn, bool bCheckable = true) {
		QAction* p = pM->addAction(szText);
		p->setCheckable(bCheckable);
		p->setChecked(bChecked);
		QObject::connect(p, &QAction::triggered, [Fn]() { Fn(); });
		return p;
	};
	auto Name = [](const char* szName) {
		return QString::fromUtf8(szName ? szName : "").replace(QLatin1Char('_'), QLatin1Char(' '));
	};

	Item(pMenu, QStringLiteral("&Use artwork"), bBurnArtworkEnable != 0, [] {
		if (bDrvOkay) {
			if (BurnArtworkSetEnable(!bBurnArtworkEnable)) {
				POST_INITIALISE_MESSAGE;
			}
		} else {
			bBurnArtworkEnable = !bBurnArtworkEnable;
		}
	});
	pMenu->addSeparator();

	if (!bDrvOkay || !BurnArtworkActive()) {
		pMenu->addAction((bDrvOkay && bBurnArtworkEnable) ? QStringLiteral("(no artwork for this game)") : QStringLiteral("(no artwork loaded)"))->setEnabled(false);
	} else {
		const INT32 nViews = BurnArtworkGetViewCount();
		if (nViews > 1) {
			for (INT32 i = 0; i < nViews && i < 32; i++) {
				Item(pMenu, Name(BurnArtworkGetViewName(i)), BurnArtworkGetView() == i, [i] {
					if (bDrvOkay && BurnArtworkSetView(i)) {
						POST_INITIALISE_MESSAGE;
					}
				});
			}
			pMenu->addSeparator();
		}

		const INT32 nToggles = BurnArtworkGetToggleCount();
		for (INT32 i = 0; i < nToggles && i < 32; i++) {
			Item(pMenu, Name(BurnArtworkGetToggleName(i)), BurnArtworkGetToggle(i) != 0, [i] {
				if (bDrvOkay && BurnArtworkSetToggle(i, !BurnArtworkGetToggle(i))) {
					POST_INITIALISE_MESSAGE;
				}
			});
		}
		if (nToggles == 0) {
			pMenu->addAction(QStringLiteral("(nothing to switch in this view)"))->setEnabled(false);
		}

		Item(pMenu, QStringLiteral("&Reset this game to the defaults"), false, [] {
			if (bDrvOkay && BurnArtworkResetSettings()) {
				POST_INITIALISE_MESSAGE;
			}
		}, false);
	}
	pMenu->addSeparator();

	auto Refresh = [] {
		if (bDrvOkay && BurnArtworkRefresh()) {
			POST_INITIALISE_MESSAGE;
		}
	};

	QMenu* pDefaults = pMenu->addMenu(QStringLiteral("&Defaults (games not set up yet)"));
	static const char* szParts[5] = { "&Marquee", "&Overlay", "&Backdrop", "B&ezel", "&Control panel" };
	for (INT32 i = 0; i < 5; i++) {
		Item(pDefaults, QString::fromUtf8(szParts[i]), (nBurnArtworkDefaults & (1 << i)) != 0, [i, Refresh] { nBurnArtworkDefaults ^= 1 << i; Refresh(); });
	}
	pDefaults->addSeparator();
	QMenu* pDefView = pDefaults->addMenu(QStringLiteral("Default &view"));
	const INT32 nCurView = (nBurnArtworkView >= 0 && nBurnArtworkView < 8) ? nBurnArtworkView : 0;
	for (INT32 i = 0; i < 8; i++) {
		Item(pDefView, (i == 0) ? QStringLiteral("View &%1 (the layout's first)").arg(i + 1) : QStringLiteral("View &%1").arg(i + 1), nCurView == i, [i, Refresh] { nBurnArtworkView = i; Refresh(); });
	}

	QMenu* pSize = pMenu->addMenu(QStringLiteral("&Size"));
	const INT32 nScaleItem = (nBurnArtworkScale < 0) ? 0 : ((nBurnArtworkScale == 0) ? 5 : ((nBurnArtworkScale > 4) ? 4 : nBurnArtworkScale));
	for (INT32 n = 0; n < 6; n++) {
		const QString szText = (n == 0) ? QStringLiteral("&Match the window / fullscreen (sharpest)") : (n == 5) ? QStringLiteral("&Largest whole size that fits the max. height") : QStringLiteral("Game screen at &%1x").arg(n);
		Item(pSize, szText, nScaleItem == n, [n, Refresh] { nBurnArtworkScale = (n == 0) ? -1 : ((n == 5) ? 0 : n); Refresh(); });
	}
	pSize->addSeparator();
	QMenu* pMaxHeight = pSize->addMenu(QStringLiteral("Maximum &height (lower = faster)"));
	static const INT32 nArtworkMaxHeights[5] = { 720, 1080, 1440, 2160, 4320 };
	bool bFound = false;
	for (INT32 i = 0; i < 5; i++) {
		const INT32 nHeight = nArtworkMaxHeights[i];
		bFound |= (nBurnArtworkMaxHeight == nHeight);
		Item(pMaxHeight, QString::number(nHeight), nBurnArtworkMaxHeight == nHeight, [nHeight, Refresh] { nBurnArtworkMaxHeight = nHeight; Refresh(); });
	}
	if (!bFound) {
		QAction* p = pMaxHeight->addAction(QStringLiteral("Other (%1, set in the .ini)").arg(nBurnArtworkMaxHeight));
		p->setCheckable(true);
		p->setChecked(true);
		p->setEnabled(false);
	}
}

void RebuildRecent()
{
	pRecentMenu->clear();
	bool bAny = false;
	for (INT32 i = 0; i < SHOW_PREV_GAMES; i++) {
		if (szPrevGames[i][0] == 0) {
			continue;
		}
		const INT32 nDrv = BurnDrvGetIndex(szPrevGames[i]);
		QString szText;
		bool bRomData = false;
		if (nDrv >= 0) {
			const UINT32 nOldDrv = nBurnDrvActive;
			nBurnDrvActive = nDrv;
			szText = QString::fromUtf8(BurnDrvGetFullNameLocalised()) + QStringLiteral("\t") + QString::fromUtf8(szPrevGames[i]);
			nBurnDrvActive = nOldDrv;
		} else {
			szText = QString::fromUtf8(szPrevGames[i]);
			TCHAR szDatFile[MAX_PATH] = { 0 };
			if (FindZipNameFromDats(szAppRomdataPath, szPrevGames[i], szDatFile)) {
				const TCHAR* pszFull = RomdataGetFullName(szDatFile);
				szText = QString::fromUtf8(pszFull ? pszFull : "") + QStringLiteral("\t") + QString::fromUtf8(szPrevGames[i]);
				bRomData = true;
			}
		}
		QAction* pAction = pRecentMenu->addAction(szText);
		pAction->setEnabled(nDrv >= 0 || bRomData);
		const QByteArray szName(szPrevGames[i]);
		QObject::connect(pAction, &QAction::triggered, [szName]() { BurnerLoadDriver((TCHAR*)szName.constData()); });
		bAny = true;
	}
	if (!bAny) {
		pRecentMenu->addAction(QStringLiteral("no game selected"))->setEnabled(false);
	}
}

void UpdateEntries()
{
	for (MenuEntry& e : Entries) {
		if (e.szHotkey) {
			QString szText = e.TextFn ? e.TextFn() : e.szText;
			const UINT16 nKey = HotkeyCommandKey(e.szHotkey);
			if (nKey) {
				TCHAR szKey[64];
				HotkeyToString(nKey, szKey, 64);
				szText += QStringLiteral("\t") + QString::fromUtf8(szKey);
			}
			e.pAction->setText(szText);
		}
		if (e.Checked) {
			e.pAction->setChecked(e.Checked());
		}
		if (e.Enabled) {
			e.pAction->setEnabled(e.Enabled());
		}
	}
	RebuildRecent();
}


struct DatItem { const char* szMenu; INT32 nType; const TCHAR* szSuffix; };
static const DatItem DatItems[] = {
	{ "Arcade",							DAT_ARCADE_ONLY,		_T("") },
	{ "Atari 2600 Games",				DAT_ATARI2600_ONLY,		_T(", Atari 2600 Games only") },
	{ "Bally Astrocade Games",			DAT_ASTROHOME_ONLY,		_T(", Bally Astrocade Games only") },
	{ "Coleco ColecoVision",			DAT_COLECO_ONLY,		_T(", ColecoVision only") },
	{ "Fairchild Channel F Games",		DAT_CHANNELF_ONLY,		_T(", Fairchild Channel F Games only") },
	{ "MSX 1 Games",					DAT_MSX_ONLY,			_T(", MSX 1 Games only") },
	{ "NEC PC-Engine",					DAT_PCENGINE_ONLY,		_T(", PC-Engine only") },
	{ "NEC SuprGrafx",					DAT_SGX_ONLY,			_T(", SuprGrafx only") },
	{ "NEC TurboGrafx16",				DAT_TG16_ONLY,			_T(", TurboGrafx16 only") },
	{ "Nintendo FDS Games",				DAT_FDS_ONLY,			_T(", FDS Games only") },
	{ "Nintendo GBA Games",				DAT_GBA_ONLY,			_T(", GBA Games only") },
	{ "Nintendo NES Games",				DAT_NES_ONLY,			_T(", NES Games only") },
	{ "Nintendo SNES Games",			DAT_SNES_ONLY,			_T(", SNES Games only") },
	{ "Sega 32X Games",					DAT_32X_ONLY,			_T(", Sega 32X Games only") },
	{ "Sega Game Gear",					DAT_GAMEGEAR_ONLY,		_T(", Game Gear only") },
	{ "Sega Master System",				DAT_MASTERSYSTEM_ONLY,	_T(", Master System only") },
	{ "Sega Megadrive",					DAT_MEGADRIVE_ONLY,		_T(", Megadrive only") },
	{ "Sega SG-1000",					DAT_SG1000_ONLY,		_T(", Sega SG-1000 only") },
	{ "Sinclair ZX Spectrum Games",		DAT_SPECTRUM_ONLY,		_T(", ZX Spectrum Games only") },
	{ "SNK Neo Geo",					DAT_NEOGEO_ONLY,		_T(", Neo Geo only") },
	{ "SNK Neo Geo Pocket Games",		DAT_NGP_ONLY,			_T(", NeoGeo Pocket Games only") },
};

static void CreateDatfileQt(INT32 nType, const TCHAR* szSuffix)
{
	TCHAR szName[MAX_PATH];
	_sntprintf(szName, MAX_PATH, _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), szAppBurnVer, _T("ClrMame Pro XML"), szSuffix);
	TCHAR szTitle[256];
	_sntprintf(szTitle, 256, FBALoadStringEx(hAppInst, IDS_DAT_GENERATE, true), _T("ClrMame Pro XML"));

	AudBlankSound();
	const QString szFile = QtGetSaveFileName(NULL, QString::fromUtf8(szTitle), QDir::current().filePath(QString::fromUtf8(szName)),
		QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_DISK_ALL_DAT, true)) + QStringLiteral(" (*.dat)"), QStringLiteral("dat"), true);
	if (szFile.isEmpty()) {
		return;
	}
	QByteArray szPath = szFile.toUtf8();
	create_datfile(szPath.data(), nType);
}

static void CreateAllDatfilesQt()
{
	AudBlankSound();
	QString szDir = QFileDialog::getExistingDirectory(NULL, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_SELECT_DIR, true)), QDir::currentPath());
	if (szDir.isEmpty()) {
		return;
	}
	if (!szDir.endsWith(QLatin1Char('/'))) szDir += QLatin1Char('/');
	const QByteArray szBase = szDir.toUtf8();

	static const struct { INT32 nType; const TCHAR* szSuffix; } All[] = {
		{ DAT_ARCADE_ONLY, _T("") }, { DAT_NEOGEO_ONLY, _T(", Neo Geo only") }, { DAT_MEGADRIVE_ONLY, _T(", Megadrive only") },
		{ DAT_PCENGINE_ONLY, _T(", PC-Engine only") }, { DAT_TG16_ONLY, _T(", TurboGrafx16 only") }, { DAT_SGX_ONLY, _T(", SuprGrafx only") },
		{ DAT_SG1000_ONLY, _T(", Sega SG-1000 only") }, { DAT_COLECO_ONLY, _T(", ColecoVision only") }, { DAT_MASTERSYSTEM_ONLY, _T(", Master System only") },
		{ DAT_GAMEGEAR_ONLY, _T(", Game Gear only") }, { DAT_MSX_ONLY, _T(", MSX 1 Games only") }, { DAT_SPECTRUM_ONLY, _T(", ZX Spectrum Games only") },
		{ DAT_NES_ONLY, _T(", NES Games only") }, { DAT_FDS_ONLY, _T(", FDS Games only") }, { DAT_SNES_ONLY, _T(", SNES Games only") },
		{ DAT_GBA_ONLY, _T(", GBA Games only") }, { DAT_NGP_ONLY, _T(", Neo Geo Pocket Games only") }, { DAT_CHANNELF_ONLY, _T(", Fairchild Channel F Games only") },
		{ DAT_ASTROHOME_ONLY, _T(", Bally Astrocade Games only") }, { DAT_ATARI2600_ONLY, _T(", Atari 2600 Games only") }, { DAT_32X_ONLY, _T(", Sega 32X Games only") },
	};
	for (const auto& d : All) {
		TCHAR szFilename[MAX_PATH];
		_sntprintf(szFilename, MAX_PATH, _T("%s") _T(APP_TITLE) _T(" v%.20s (%s%s).dat"), szBase.constData(), szAppBurnVer, _T("ClrMame Pro XML"), d.szSuffix);
		create_datfile(szFilename, d.nType);
	}
}

static void MenuLoopEnter()
{
	bMenuLoopModeless = bModelessMenu;
	if (!bMenuLoopModeless) {
		InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
		QtInputReleaseAll();
		AudBlankSound();
	} else {
		if (!kNetGame && bAutoPause) {
			bRunPause = 1;
		}
	}
}

static void MenuLoopExit()
{
	if (!bAltPause) {
		if (bRunPause) {
			bRunPause = 0;
		}
	}
	if (!bMenuLoopModeless || !bAltPause) {
		GameInpCheckMouse();
	}
	bMenuLoopModeless = false;
}

static void OpenUrl(const QString& szUrl)
{
	if (!nVidFullscreen) {
		QDesktopServices::openUrl(QUrl(szUrl));
	}
}

void BuildMenu()
{
	pMainMenu = new QMenu();

	QMenu* pGame = pMainMenu->addMenu(QStringLiteral("Game"));
	Tag(Add(pGame, QStringLiteral("Load game..."), LoadGame), _T("LoadGame"));
	pRecentMenu = pGame->addMenu(QStringLiteral("Most recent games..."));
	{
		QMenu* pQuick = pGame->addMenu(QStringLiteral("Quick load game"));
		Add(pQuick, QStringLiteral("Select RomData dat..."), [] { QuickLoadDialog(1); }, {}, [] { return !kNetGame; });
		pQuick->addSeparator();
		Add(pQuick, QStringLiteral("Select IPS patch dat..."), [] { QuickLoadDialog(2); }, {}, [] { return !kNetGame; });
		pQuick->addSeparator();
		Add(pQuick, QStringLiteral("Load CD image..."), [] { QuickLoadDialog(3); }, {}, [] { return !kNetGame; });
		pQuick->addSeparator();
		Add(pQuick, QStringLiteral("Select Archive file..."), [] { QuickLoadDialog(4); }, {}, [] { return !kNetGame; });
	}
	pGame->addSeparator();
	Tag(Add(pGame, QStringLiteral("Open RomData manager"), [] { RomDataManagerInit(); }, {}, [] { return !kNetGame; }), _T("RomDataManager"));
	pGame->addSeparator();
	Tag(Add(pGame, QStringLiteral("Start Neo Geo Multi-slot..."), [] { BurnerLoadDriver((TCHAR*)_T("neogeo")); }), _T("StartNeoGeoMVS"));
	pGame->addSeparator();
	Tag(Add(pGame, QStringLiteral("CD Image Library..."), [] { AudBlankSound(); NeoCDList_Init(); }, {}, [] { return !kNetGame; }), _T("CDImageLibrary"));
	Tag(Add(pGame, QStringLiteral("Select CD-ROM image..."), [] { CDSelectImage(); }, {}, [] { return !bDrvOkay; }), _T("SelectCDImage"), [] { return CDSelectImageText(); });
	Add(pGame, QStringLiteral("Change disc..."), [] {
		if (bDrvOkay && CDEmuIsTraySupported() && !is_netgame_or_recording()) {
			AudBlankSound();
			CDChangeDiscMenu();
		}
	}, {}, [] { return bDrvOkay && CDEmuIsTraySupported() != 0; });
	Tag(Add(pGame, QStringLiteral("Start Neo Geo CDZ..."), [] { BurnerLoadDriver((TCHAR*)_T("neocdz")); }), _T("StartNeoGeoCD"));
	pGame->addSeparator();
	Tag(Add(pGame, QStringLiteral("Exit game"), [] { QuitGame(); }, {}, DrvOkay), _T("ExitGame"));
	Add(pGame, QStringLiteral("Reset game"), [] { if (bRunPause) SetPauseMode(0); bResetDrv = true; }, {}, DrvOkay);
	Tag(Add(pGame, QStringLiteral("Pause game"), [] { if (bDrvOkay && !kNetGame) SetPauseMode(!bRunPause); else SetPauseMode(0); }, [] { return bAltPause != 0; }, DrvOkay), _T("Pause"));
	pGame->addSeparator();
	Add(pGame, QStringLiteral("Adjust CPU speed..."), CPUSpeed, [] { return nBurnCPUSpeedAdjust != 0x0100; }, DrvOkay);
	Add(pGame, QStringLiteral("Reset CPU speed to 100%"), [] { nBurnCPUSpeedAdjust = 0x0100; }, {}, DrvOkay);
	pGame->addSeparator();
	{
		QMenu* pSlowMo = pGame->addMenu(QStringLiteral("Slow-Mo"));
		static const char* szSlowMo[] = { "Normal", "Slow", "Slower", "Slowest", "Slowerest" };
		for (INT32 i = 0; i < 5; i++) {
			Add(pSlowMo, QString::fromUtf8(szSlowMo[i]), [i] { nSlowMo = i; }, [i] { return nSlowMo == i; }, DrvOkay);
		}
	}
	pGame->addSeparator();
	{
		QMenu* pLua = pGame->addMenu(QStringLiteral("Lua Scripting..."));
		Add(pLua, QStringLiteral("New Lua Script Window..."), [] { ScrnInitLua(); }, {}, DrvOkay);
		Add(pLua, QStringLiteral("Close Script Window"), [] { ScrnExitLua(); }, {}, [] { return bDrvOkay && LuaConsoleIsOpen(); });
	}
	pGame->addSeparator();
	{
		QMenu* pCard = pGame->addMenu(QStringLiteral("Memory Card..."));
		auto CardGame = [] { return bDrvOkay && !kNetGame && HasMemCard(); };
#ifdef BUILD_PGM2
		auto NeoCard = [CardGame] { return CardGame() && !IsPGM2WithCards(); };
#else
		auto NeoCard = CardGame;
#endif
		QAction* pToggle = Add(pCard, QStringLiteral("Insert / eject memory card"), [CardGame] { if (CardGame()) MemCardToggle(); }, {}, CardGame);
		pToggle->setVisible(false);
		Tag(pToggle, _T("MemcardToggle"));
		QList<QAction*> NeoItems;
		NeoItems << Add(pCard, QStringLiteral("Create new memory card..."), [CardGame] {
			if (CardGame()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				MemCardEject();
				MemCardCreate();
				MemCardInsert();
				GameInpCheckMouse();
			}
		}, {}, NeoCard);
		Tag(NeoItems.last(), _T("MemcardCreate"));
		NeoItems << Add(pCard, QStringLiteral("Select memory card..."), [CardGame] {
			if (CardGame()) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				MemCardEject();
				MemCardSelect();
				MemCardInsert();
				GameInpCheckMouse();
			}
		}, {}, NeoCard);
		Tag(NeoItems.last(), _T("MemcardSelect"));
		NeoItems << Add(pCard, QStringLiteral("Insert memory card"), [] { if (!kNetGame && HasMemCard()) MemCardInsert(); }, {},
			[NeoCard] { return NeoCard() && (nMemoryCardStatus & 1) && !(nMemoryCardStatus & 2); });
		Tag(NeoItems.last(), _T("MemcardToggle"));
		NeoItems << Add(pCard, QStringLiteral("Eject memory card"), [] { if (!kNetGame && HasMemCard()) MemCardEject(); }, {},
			[NeoCard] { return NeoCard() && (nMemoryCardStatus & 1) && (nMemoryCardStatus & 2); });
		Tag(NeoItems.last(), _T("MemcardToggle"));
#ifdef BUILD_PGM2
		QList<QMenu*> Slots;
		for (INT32 s = 0; s < 4; s++) {
			QMenu* pSlot = pCard->addMenu(QStringLiteral("P%1 Card").arg(s + 1));
			auto SlotOk = [CardGame, s] { return CardGame() && IsPGM2WithCards() && s < MemCardPGM2Slots(); };
			auto Run = [SlotOk, s](INT32 nAction) {
				if (!SlotOk()) return;
				switch (nAction) {
					case 0:
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						AudBlankSound();
						MemCardEjectPGM2Slot(s);
						MemCardCreatePGM2Slot(s);
						MemCardInsertPGM2Slot(s);
						GameInpCheckMouse();
						break;
					case 1:
						InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
						AudBlankSound();
						MemCardEjectPGM2Slot(s);
						MemCardSelectPGM2Slot(s);
						MemCardInsertPGM2Slot(s);
						GameInpCheckMouse();
						break;
					case 2:
						MemCardInsertPGM2Slot(s);
						break;
					case 3:
						MemCardEjectPGM2Slot(s);
						break;
				}
			};
			Add(pSlot, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_MEMCARD_CREATE, true)), [Run] { Run(0); }, {}, SlotOk);
			Add(pSlot, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_MEMCARD_SELECT, true)), [Run] { Run(1); }, {}, SlotOk);
			Add(pSlot, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_MEMCARD_INSERT, true)), [Run] { Run(2); }, {}, [SlotOk, s] { return SlotOk() && (nPgm2CardStatus[s] & 1) && !(nPgm2CardStatus[s] & 2); });
			Add(pSlot, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_MEMCARD_EJECT, true)), [Run] { Run(3); }, {}, [SlotOk, s] { return SlotOk() && (nPgm2CardStatus[s] & 1) && (nPgm2CardStatus[s] & 2); });
			Slots << pSlot;
		}
		QObject::connect(pCard, &QMenu::aboutToShow, [NeoItems, Slots] {
			const bool bPgm2 = bDrvOkay && IsPGM2WithCards();
			for (QAction* p : NeoItems) p->setVisible(!bPgm2);
			for (INT32 s = 0; s < Slots.size(); s++) {
				Slots[s]->menuAction()->setVisible(bPgm2 && s < MemCardPGM2Slots());
				QString szTitle = QStringLiteral("P%1 %2").arg(s + 1).arg(QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_MEMCARD, true)));
				if (nPgm2CardStatus[s] & 1) {
					szTitle += QStringLiteral(" [%1]").arg(QFileInfo(QString::fromUtf8(szPgm2CardFile[s])).fileName());
					if (nPgm2CardStatus[s] & 2) szTitle += QStringLiteral(" *");
				}
				Slots[s]->setTitle(szTitle);
			}
		});
#endif
	}
	pGame->addSeparator();
	{
		QMenu* pReplay = pGame->addMenu(QStringLiteral("Replay..."));
		Tag(Add(pReplay, QStringLiteral("Replay input..."), [] {
			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
			AudSoundStop();
			StopReplay();
			StartReplay();
			GameInpCheckMouse();
			AudSoundPlay();
		}, {}, [] { return nReplayStatus == 0; }), _T("ReplayStart"));
		Tag(Add(pReplay, QStringLiteral("Record input..."), [] {
			if (nReplayStatus != 1) {
				InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
				AudBlankSound();
				StopReplay();
				StartRecord();
				GameInpCheckMouse();
			}
		}, {}, [] { return bDrvOkay && nReplayStatus == 0; }), _T("RecordStart"));
		Tag(Add(pReplay, QStringLiteral("Stop replay/record"), [] { StopReplay(); SetPauseMode(1); }, {}, [] { return nReplayStatus != 0; }), _T("ReplayStop"));
	}
	pGame->addSeparator();
	{
		QMenu* pStates = pGame->addMenu(QStringLiteral("Save states..."));
		Tag(Add(pStates, QStringLiteral("Load state..."), [] { if (!kNetGame) { AudSoundStop(); StatedLoad(0); AudSoundPlay(); } }, {}, [] { return !kNetGame; }), _T("StateLoadDialog"));
		Tag(Add(pStates, QStringLiteral("Save state..."), [] { AudBlankSound(); StatedSave(0); }, {}, DrvOkay), _T("StateSaveDialog"));
		QMenu* pSlots = pStates->addMenu(QStringLiteral("State slots..."));
		Tag(Add(pSlots, QStringLiteral("Activate previous slot"), [] { nSavestateSlot--; if (nSavestateSlot < 1) nSavestateSlot = 1; StateSlotChanged(); }), _T("StatePrevSlot"));
		Tag(Add(pSlots, QStringLiteral("Activate next slot"), [] { nSavestateSlot++; if (nSavestateSlot > 8) nSavestateSlot = 8; StateSlotChanged(); }), _T("StateNextSlot"));
		QAction* pLoadSlot = Add(pSlots, QString(), [] {
			if (bDrvOkay && !kNetGame) {
				if (StatedLoad(nSavestateSlot) == 0) {
					VidSNewShortMsg(_T("State loaded"), 0, 40);
				} else {
					VidSNewShortMsg(_T("Error loading state"), 0xFF3F3F);
				}
				PausedRedraw();
			}
		}, {}, DrvOkay);
		QAction* pSaveSlot = Add(pSlots, QString(), [] {
			if (bDrvOkay) {
				if (StatedSave(nSavestateSlot) == 0) {
					VidSNewShortMsg(_T("State saved"), 0, 40);
				} else {
					VidSNewShortMsg(_T("Error saving state"), 0xFF3F3F);
					SetPauseMode(1);
				}
				PausedRedraw();
			}
		}, {}, DrvOkay);
		Tag(pLoadSlot, _T("StateLoadSlot"), [] { return QStringLiteral("Load state from slot %1").arg(nSavestateSlot); });
		Tag(pSaveSlot, _T("StateSaveSlot"), [] { return QStringLiteral("Save state to slot %1").arg(nSavestateSlot); });
		Tag(Add(pSlots, QStringLiteral("Undo last state save"), [] { scrnSSUndo(); }), _T("StateUndo"));
		Add(pStates, QStringLiteral("Restore full state on load"), [] { bDrvSaveAll = !bDrvSaveAll; }, [] { return bDrvSaveAll != 0; });
	}
	pGame->addSeparator();
	Add(pGame, QStringLiteral("Record AVI"), [] {
		if (AviStart()) {
			AviStop();
		} else {
			VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_REC_AVI, true), 0x0000FF);
		}
	}, {}, [] { return bDrvOkay && !nAviStatus; });
	Add(pGame, QStringLiteral("Stop recording"), [] {
		AviStop();
		VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_STOP_AVI, true), 0xFF3F3F);
	}, {}, [] { return nAviStatus != 0; });
	pGame->addSeparator();
	Add(pGame, QStringLiteral("Exit emulator"), [] { StopReplay(); ScrnRequestQuit(); });

	QMenu* pVideo = pMainMenu->addMenu(QStringLiteral("Video"));
	{
		QMenu* pStretch = pVideo->addMenu(QStringLiteral("&Stretch"));
		Add(pStretch, QStringLiteral("&Normal stretch"), [] { SetStretch(0, 0, 0); }, [] { return !bVidIntegerScale && !bVidFullStretch && !bVidCorrectAspect; });
		Add(pStretch, QStringLiteral("&Full stretch"), [] { SetStretch(1, 0, 0); }, [] { return !bVidIntegerScale && bVidFullStretch; });
		Add(pStretch, QStringLiteral("Correct &aspect ratio"), [] { SetStretch(0, 1, 0); }, [] { return !bVidIntegerScale && !bVidFullStretch && bVidCorrectAspect; });
		Add(pStretch, QStringLiteral("&Integer Scaling (Max size)"), [] { SetStretch(0, 1, 1); }, [] { return bVidIntegerScale != 0; });
	}
	pVideo->addSeparator();
	Add(pVideo, QStringLiteral("&Enable gamma correction"), [] { bDoGamma = !bDoGamma; GammaChanged(); }, [] { return bDoGamma != 0; });
	{
		QMenu* pGamma = pVideo->addMenu(QStringLiteral("&Gamma correction settings"));
		Add(pGamma, QStringLiteral("&Darken midtones\t(1.25)"), [] { SetGamma(1.25); }, [] { return nGamma > 1.249 && nGamma < 1.251; });
		Add(pGamma, QStringLiteral("&Lighten midtones\t(0.80)"), [] { SetGamma(0.80); }, [] { return nGamma > 0.799 && nGamma < 0.801; });
		QAction* pOther = Add(pGamma, QString(), GammaOther, [] { return !(nGamma > 1.249 && nGamma < 1.251) && !(nGamma > 0.799 && nGamma < 0.801); });
		QObject::connect(pGamma, &QMenu::aboutToShow, [pOther] { pOther->setText(QStringLiteral("&Other (%1)...").arg(nGamma, 0, 'f', 2)); });
	}
	pVideo->addSeparator();
	{
		QMenu* pSize = pVideo->addMenu(QStringLiteral("&Window size"));
		Add(pSize, QStringLiteral("&Auto"), [] { SetWindowSize(0); }, [] { return nWindowSize == 0; });
		pSize->addSeparator();
		static const char* szSize[] = { "&Single size", "&Double size", "&Triple size", "&Quadruple size" };
		for (INT32 i = 1; i <= 4; i++) {
			Add(pSize, QString::fromUtf8(szSize[i - 1]), [i] { SetWindowSize(i); }, [i] { return nWindowSize == i; });
		}
		Add(pSize, QStringLiteral("&Maximum size"), [] { if (nWindowSize <= 4) { nWindowSize = 9999; POST_INITIALISE_MESSAGE; } }, [] { return nWindowSize > 4; });
	}
	{
		QMenu* pArtwork = pVideo->addMenu(QStringLiteral("A&rtwork"));
		QObject::connect(pArtwork, &QMenu::aboutToShow, [pArtwork] { RebuildArtwork(pArtwork); });
		RebuildArtwork(pArtwork);
	}
	pVideo->addSeparator();
	Tag(Add(pVideo, QStringLiteral("Toggle &fullscreen mode"), [] { if (bDrvOkay || nVidFullscreen) { nVidFullscreen = !nVidFullscreen; POST_INITIALISE_MESSAGE; } }, [] { return nVidFullscreen != 0; }), _T("FullScreen"));
	Add(pVideo, QStringLiteral("Auto Switch to Fullscreen after loading"), [] { bVidAutoSwitchFull = !bVidAutoSwitchFull; }, [] { return bVidAutoSwitchFull != 0; });
	for (INT32 nVer = 0; nVer < 2; nVer++) {
		QMenu* pFull = pVideo->addMenu(nVer ? QStringLiteral("Fullscreen Resolution (Vertical)") : QStringLiteral("Fullscreen Resolution (Horizontal)"));
		INT32* pnSize = nVer ? &nScreenSizeVer : &nScreenSizeHor;
		INT32* pbArcade = nVer ? &bVidArcaderesVer : &bVidArcaderesHor;
		auto Apply = [nVer, pnSize, pbArcade] {
			if (bDrvOkay && ((BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) ? 1 : 0) == nVer) {
				nScreenSize = *pnSize;
				bVidArcaderes = *pbArcade;
			}
		};
		Add(pFull, QStringLiteral("Arcade resolution (1:1)"), [pnSize, pbArcade, Apply] { *pbArcade = !*pbArcade; *pnSize = 0; Apply(); }, [pbArcade] { return *pbArcade != 0; });
		pFull->addSeparator();
		Add(pFull, QStringLiteral("Screen resolution (native)"), [pnSize, pbArcade, Apply] { *pnSize = 0; *pbArcade = 0; Apply(); }, [pnSize, pbArcade] { return *pnSize == 0 && !*pbArcade; });
		static const char* szFullSize[] = { "&Single size", "&Double size", "&Triple size", "&Quadruple size" };
		for (INT32 i = 1; i <= 4; i++) {
			Add(pFull, QString::fromUtf8(szFullSize[i - 1]), [i, pnSize, pbArcade, Apply] { *pnSize = i; *pbArcade = 0; Apply(); }, [i, pnSize, pbArcade] { return *pnSize == i && !*pbArcade; });
		}
	}
	Add(pVideo, QStringLiteral("Choose Fullscreen Monitor"), [] { AudBlankSound(); ChooseMonitorCreate(); GameInpCheckMouse(); });
	pVideo->addSeparator();
	{
		QMenu* pMonitor = pVideo->addMenu(QStringLiteral("&Monitor properties"));
		QAction* pAuto = Add(pMonitor, QStringLiteral("Automatically detect the aspect ratio"), [] { bMonitorAutoCheck = !bMonitorAutoCheck; POST_INITIALISE_MESSAGE; }, [] { return bMonitorAutoCheck; });
		QObject::connect(pMonitor, &QMenu::aboutToShow, [pAuto] {
			pAuto->setText(bMonitorAutoCheck ? QStringLiteral("Automatically detect the aspect ratio\t(%1:%2)").arg(nVidScrnAspectX).arg(nVidScrnAspectY) : QStringLiteral("Automatically detect the aspect ratio"));
		});
		pMonitor->addSeparator();
		struct AspectItem { const char* szText; INT32 nX, nY; };
		QMenu* pHor = pMonitor->addMenu(QStringLiteral("Select aspect ratio (Horizontal)"));
		static const AspectItem Hor[] = { { "Normal CRT aspect ratio\t(4:3)", 4, 3 }, { "Normal LCD aspect ratio\t(5:4)", 5, 4 }, { "Widescreen CRT aspect ratio\t(16:9)", 16, 9 }, { "Widescreen LCD aspect ratio\t(16:10)", 16, 10 },
			{ "Ultrawide LCD aspect ratio\t(21:9)", 21, 9 }, { "Ultrawide LCD aspect ratio, 3440x1440\t(43:18)", 43, 18 } };
		for (const AspectItem& a : Hor) {
			const INT32 nX = a.nX, nY = a.nY;
			Add(pHor, QString::fromUtf8(a.szText), [nX, nY] { SetScreenAspect(&nVidScrnAspectX, &nVidScrnAspectY, nX, nY); }, [nX, nY] { return !bMonitorAutoCheck && nVidScrnAspectX == nX && nVidScrnAspectY == nY; });
		}
		QMenu* pVer = pMonitor->addMenu(QStringLiteral("Select aspect ratio (Vertical)"));
		static const AspectItem Ver[] = {
			{ "Normal CRT aspect ratio (landscape)\t(4:3)", 4, 3 }, { "Normal LCD aspect ratio (landscape)\t(5:4)", 5, 4 }, { "Widescreen CRT aspect ratio (landscape)\t(16:9)", 16, 9 }, { "Widescreen LCD aspect ratio (landscape)\t(16:10)", 16, 10 },
			{ "Ultrawide LCD aspect ratio (landscape)\t(21:9)", 21, 9 }, { "Ultrawide LCD aspect ratio, 3440x1440 (landscape)\t(43:18)", 43, 18 },
			{ "Normal CRT aspect ratio (portrait)\t(3:4)", 3, 4 }, { "Normal LCD aspect ratio (portrait)\t(4:5)", 4, 5 }, { "Widescreen CRT aspect ratio (portrait)\t(9:16)", 9, 16 }, { "Widescreen LCD aspect ratio (portrait)\t(10:16)", 10, 16 },
			{ "Ultrawide LCD aspect ratio (portrait)\t(9:21)", 9, 21 }, { "Ultrawide LCD aspect ratio, 1440x3440 (portrait)\t(18:43)", 18, 43 } };
		for (const AspectItem& a : Ver) {
			const INT32 nX = a.nX, nY = a.nY;
			Add(pVer, QString::fromUtf8(a.szText), [nX, nY] { SetScreenAspect(&nVidVerScrnAspectX, &nVidVerScrnAspectY, nX, nY); }, [nX, nY] { return !bMonitorAutoCheck && nVidVerScrnAspectX == nX && nVidVerScrnAspectY == nY; });
		}
		pMonitor->addSeparator();
		Add(pMonitor, QStringLiteral("Mirrored vertical alignment"), [] { nVidRotationAdjust ^= 2; POST_INITIALISE_MESSAGE; }, [] { return (nVidRotationAdjust & 2) != 0; });
	}
	pVideo->addSeparator();
	Add(pVideo, QStringLiteral("&Rotate vertically aligned games"), [] { nVidRotationAdjust ^= 1; POST_INITIALISE_MESSAGE; }, [] { return !(nVidRotationAdjust & 1); });
	Add(pVideo, QStringLiteral("Force 60Hz refresh rate"), [] { bForce60Hz = !bForce60Hz; }, [] { return bForce60Hz != 0; });
	Add(pVideo, QStringLiteral("Enable VSync"), [] { bVidVSync = !bVidVSync; if (bVidVSync) bVidVRR = 0; POST_INITIALISE_MESSAGE; }, [] { return bVidVSync != 0; });
	Add(pVideo, QStringLiteral("Enable Variable Refresh Rate"), [] { bVidVRR = !bVidVRR; if (bVidVRR) bVidVSync = 0; POST_INITIALISE_MESSAGE; }, [] { return bVidVRR != 0; });
	Add(pVideo, QStringLiteral("Auto Frameskip"), [] { bAlwaysDrawFrames = !bAlwaysDrawFrames; POST_INITIALISE_MESSAGE; }, [] { return !bAlwaysDrawFrames; });
	Add(pVideo, QStringLiteral("Enable RunAhead"), [] { bRunAhead = !bRunAhead; }, [] { return bRunAhead != 0; });
	pVideo->addSeparator();
	Add(pVideo, QStringLiteral("Bi-linear filtering"), [] { bVidDX9Bilinear = !bVidDX9Bilinear; POST_INITIALISE_MESSAGE; }, [] { return bVidDX9Bilinear != 0; });
	Add(pVideo, QStringLiteral("Motion blur"), [] { bVidMotionBlur = !bVidMotionBlur; POST_INITIALISE_MESSAGE; }, [] { return bVidMotionBlur != 0; });
	pVideo->addSeparator();
	{
		QMenu* pShader = pVideo->addMenu(QStringLiteral("Shader"));
		Add(pShader, QStringLiteral("&Load shader..."), ShaderLoad);
		Add(pShader, QStringLiteral("Shader &parameters..."), [] { AudBlankSound(); ShaderParamsDialog(); GameInpCheckMouse(); }, {}, [] { return VidQtShaderLoaded(); });
		Add(pShader, QStringLiteral("&No shader"), [] { ShaderSet(QByteArray()); }, [] { return szVidLibrashaderPreset[0] == 0; });
		pShader->addSeparator();
		QMenu* pRecent = pShader->addMenu(QStringLiteral("&Recent shaders"));
		QObject::connect(pRecent, &QMenu::aboutToShow, [pRecent] {
			pRecent->clear();
			INT32 nItems = 0;
			for (INT32 i = 0; i < LIBRA_PRESET_MRU_SIZE; i++) {
				if (szVidLibrashaderPresetMRU[i][0] == 0) continue;
				const QByteArray szPath(szVidLibrashaderPresetMRU[i]);
				const QFileInfo Info(QString::fromUtf8(szPath));
				QAction* pAction = pRecent->addAction(QStringLiteral("&%1  %2\t%3").arg(++nItems).arg(Info.fileName()).arg(Info.dir().dirName()));
				pAction->setCheckable(true);
				pAction->setChecked(_tcscmp(szVidLibrashaderPreset, szVidLibrashaderPresetMRU[i]) == 0);
				QObject::connect(pAction, &QAction::triggered, [szPath] { ShaderSet(szPath); });
			}
			if (nItems == 0) {
				pRecent->addAction(QStringLiteral("(empty)"))->setEnabled(false);
			} else {
				pRecent->addSeparator();
				QObject::connect(pRecent->addAction(QStringLiteral("Clear list")), &QAction::triggered, [] {
					for (INT32 i = 0; i < LIBRA_PRESET_MRU_SIZE; i++) szVidLibrashaderPresetMRU[i][0] = 0;
				});
			}
		});
	}
	{
		QMenu* pSoftFX = pVideo->addMenu(QStringLiteral("SoftFX algorithm"));
		static const char* szSoftFX[] = {
			"None (no filter)", "AdvanceMAME Scale2x", "AdvanceMAME Scale3x", "2xPM LQ", "2xPM HQ", "Eagle Graphics", "Super Eagle",
			"2xSaI", "Super 2xSaI", "Super Eagle (VBA)", "2xSaI (VBA)", "Super 2xSaI (VBA)", "SuperScale", "SuperScale (75% Scanlines)",
			"hq2x Filter", "hq3x Filter", "hq4x Filter", "hq2xS (VBA) Filter", "hq3xS (VBA) Filter", "hq2xS (SNES9X) Filter", "hq3xS (SNEX9X) Filter",
			"hq2xBold Filter", "hq3xBold Filter", "EPXB Filter", "EPXC Filter", "2xBR Squared", "2xBR Semi-Rounded", "2xBR Rounded",
			"3xBR Squared", "3xBR Semi-Rounded", "3xBR Rounded", "4xBR Squared", "4xBR Semi-Rounded", "4xBR Rounded", "DDT3x",
			"CRT 2x2 (Fast 480p)", "CRT 3x3 (720p)", "CRT 4x4 (1080p)"
		};
		for (INT32 i = 0; i < (INT32)(sizeof(szSoftFX) / sizeof(szSoftFX[0])); i++) {
			Add(pSoftFX, QString::fromUtf8(szSoftFX[i]), [i] {
				nVidBlitterOpt[nVidSelect] &= ~0xFF;
				nVidBlitterOpt[nVidSelect] |= i;
				POST_INITIALISE_MESSAGE;
			}, [i] { return (nVidBlitterOpt[nVidSelect] & 0xFF) == i; });
		}
		pSoftFX->addSeparator();
		Add(pSoftFX, QStringLiteral("Force image to SoftFX size"), [] { nVidBlitterOpt[nVidSelect] ^= 0x0100; POST_INITIALISE_MESSAGE; }, [] { return (nVidBlitterOpt[nVidSelect] & 0x0100) != 0; });
	}

	QMenu* pAudio = pMainMenu->addMenu(QStringLiteral("Audio"));
	{
		QMenu* pPlugin = pAudio->addMenu(QStringLiteral("Plugin &options"));
		Add(pPlugin, QStringLiteral("Use Low-pass filter"), [] { nAudDSPModule[nAudSelect] ^= 1; }, [] { return (nAudDSPModule[nAudSelect] & 1) != 0; });
		pPlugin->addSeparator();
		Add(pPlugin, QStringLiteral("Sound disabled"), [] { if (!bDrvOkay) { nAudSampleRate[nAudSelect] = 0; POST_INITIALISE_MESSAGE; } }, [] { return nAudSampleRate[nAudSelect] <= 0; }, [] { return !bDrvOkay; });
		Add(pPlugin, QStringLiteral("44100Hz samplerate"), [] { if (!bDrvOkay) { nAudSampleRate[nAudSelect] = 44100; POST_INITIALISE_MESSAGE; } }, [] { return nAudSampleRate[nAudSelect] > 0 && nAudSampleRate[nAudSelect] <= 44100; }, [] { return !bDrvOkay; });
		Add(pPlugin, QStringLiteral("48000Hz samplerate"), [] { if (!bDrvOkay) { nAudSampleRate[nAudSelect] = 48000; POST_INITIALISE_MESSAGE; } }, [] { return nAudSampleRate[nAudSelect] > 44100; }, [] { return !bDrvOkay; });
	}
	{
		QMenu* pVolume = pAudio->addMenu(QStringLiteral("&Audio Volume"));
		static const INT32 nVolume[] = { 200, 150, 100, 90, 80, 70, 60, 50, 40, 30, 20, 10, 0 };
		for (INT32 v : nVolume) {
			const QString szText = (v == 200 || v == 150) ? QStringLiteral("%1% (+amp)").arg(v) : (v == 100) ? QStringLiteral("100% (max)") : (v == 0) ? QStringLiteral("0% (mute)") : QStringLiteral("%1%").arg(v);
			Add(pVolume, szText, [v] { nAudVolume = v * 100; AudSoundSetVolume(); }, [v] { return nAudVolume == v * 100; });
		}
	}
	pAudio->addSeparator();
	Add(pAudio, QStringLiteral("2-point 1st order sample interpolation"), [] { nInterpolation = 1; }, [] { return nInterpolation == 1; });
	Add(pAudio, QStringLiteral("4-point 3rd order sample interpolation"), [] { nInterpolation = 3; }, [] { return nInterpolation == 3; });
	pAudio->addSeparator();
	Add(pAudio, QStringLiteral("Disable FM interpolation"), [] { nFMInterpolation = 0; }, [] { return nFMInterpolation == 0; });
	Add(pAudio, QStringLiteral("4-point 3rd order FM interpolation"), [] { nFMInterpolation = 3; }, [] { return nFMInterpolation == 3; });
	pAudio->addSeparator();
	{
		QMenu* pLog = pAudio->addMenu(QStringLiteral("&Sound logging"));
		Add(pLog, QStringLiteral("Log to file..."), [] { AudBlankSound(); WaveLogStart(); }, {}, [] { return bDrvOkay && WaveLog == NULL; });
		Add(pLog, QStringLiteral("Stop logging"), [] { AudBlankSound(); WaveLogStop(); }, {}, [] { return WaveLog != NULL; });
	}
	Add(pAudio, QStringLiteral("Buffer size..."), BufferSize, {}, [] { return !bDrvOkay; });

	QMenu* pInput = pMainMenu->addMenu(QStringLiteral("Input"));
	Add(pInput, QStringLiteral("Re-Detect Controllers"), [] { POST_INITIALISE_MESSAGE; });
	Add(pInput, QStringLiteral("Enable Rumble"), [] { bInputRumble = !bInputRumble; if (!bInputRumble) InputStopRumble(); }, [] { return bInputRumble != 0; });
	pInput->addSeparator();
	{
		QMenu* pAutoFire = pInput->addMenu(QStringLiteral("&Auto-Fire Rate"));
		struct RateItem { const char* szText; INT32 nRate; };
		static const RateItem Rates[] = { { "Slow", 24 }, { "Medium", 12 }, { "Fast", 8 }, { "Faster", 6 }, { "Very Fast", 4 }, { "Very Faster", 2 } };
		for (const RateItem& r : Rates) {
			const INT32 nRate = r.nRate;
			Add(pAutoFire, QString::fromUtf8(r.szText), [nRate] { nAutoFireRate = nRate; }, [nRate] { return nAutoFireRate == nRate; });
		}
	}
	pInput->addSeparator();
	{
		QMenu* pRewind = pInput->addMenu(QStringLiteral("&Rewind Settings"));
		Add(pRewind, QStringLiteral("Enabled"), [] { bRewindEnabled = !bRewindEnabled; StateRewindReInit(); }, [] { return bRewindEnabled != 0; });
		static const INT32 nMemory[] = { 128, 256, 512, 768, 1024 };
		for (INT32 m : nMemory) {
			Add(pRewind, (m == 1024) ? QStringLiteral("1GB") : QStringLiteral("%1MB").arg(m), [m] { nRewindMemory = m; StateRewindReInit(); }, [m] { return nRewindMemory == m; });
		}
	}
	pInput->addSeparator();
	{
		QMenu* pSocd = pInput->addMenu(QStringLiteral("SOCD Settings"));
		static const char* szSocd[] = { "Disable SOCD", "SOCD-N", "SOCD-L (4 Way)", "SOCD-L (8 Way)", "SOCD-F", "SOCD-U", "SOCD-D+L" };
		for (INT32 p = 0; p < 6; p++) {
			QMenu* pPlayer = pSocd->addMenu(QStringLiteral("Player %1").arg(p + 1));
			for (INT32 s = 0; s < 7; s++) {
				Add(pPlayer, QStringLiteral("P%1 %2").arg(p + 1).arg(QString::fromUtf8(szSocd[s])), [p, s] { nSocd[p] = s; }, [p, s] { return nSocd[p] == s; });
			}
		}
		pSocd->addSeparator();
		Add(pSocd, QStringLiteral("Restore all defaults"), [] { for (INT32 i = 0; i < (INT32)(sizeof(nSocd) / sizeof(nSocd[0])); i++) nSocd[i] = 3; });
	}
	pInput->addSeparator();
	Tag(Add(pInput, QStringLiteral("Map game inputs..."), [] { AudBlankSound(); InpdCreate(); }, {}, DrvOkay), _T("MapInputs"));
	Tag(Add(pInput, QStringLiteral("Set dipswitches..."), [] { AudBlankSound(); InpDIPSWCreate(); }, {}, DrvOkay), _T("DipSwitches"));
	Tag(Add(pInput, QStringLiteral("Input macros (record / edit)..."), [] { AudBlankSound(); MacroRecDlgCreate(); }, {}, DrvOkay), _T("InputMacros"));
	Tag(Add(pInput, QStringLiteral("Start / stop macro recording"), [] { MacroRecToggleRecord(); }, {}, [] { return bDrvOkay && !kNetGame; }), _T("InputMacroRecord"));
	Tag(Add(pInput, QStringLiteral("Grab keyboard (hotkeys off)"), [] { RunSetKeyboardGrab(!bKeyboardGrab); }, [] { return bKeyboardGrab; }, DrvOkay), _T("KeyboardGrab"));
	pInput->addSeparator();
	Add(pInput, QStringLiteral("Configure emulator hotkeys..."), [] { AudBlankSound(); HotkeysCreate(); GameInpCheckMouse(); });

	QMenu* pMisc = pMainMenu->addMenu(QStringLiteral("Misc"));
	{
		QMenu* pOptions = pMisc->addMenu(QStringLiteral("Options"));
		Add(pOptions, QStringLiteral("Auto pause"), [] { bAutoPause = !bAutoPause; }, [] { return bAutoPause != 0; });
		Add(pOptions, QStringLiteral("Always process keyboard input"), [] { bAlwaysProcessKeyboardInput = !bAlwaysProcessKeyboardInput; }, [] { return bAlwaysProcessKeyboardInput; }, [] { return !bAutoPause; });
		Add(pOptions, QStringLiteral("Display mode indicator"), [] { nVidSDisplayStatus = !nVidSDisplayStatus; PausedRedraw(); }, [] { return nVidSDisplayStatus != 0; });
		Add(pOptions, QStringLiteral("Show frame time with FPS counter"), [] { bShowFrameTime = !bShowFrameTime; }, [] { return bShowFrameTime; });
		Add(pOptions, QStringLiteral("Create support folders at runtime"), [] { bAlwaysCreateSupportFolders = !bAlwaysCreateSupportFolders; }, [] { return bAlwaysCreateSupportFolders; });
		Add(pOptions, QStringLiteral("Show Game List at start-up"), [] { bAutoLoadGameList = !bAutoLoadGameList; }, [] { return bAutoLoadGameList; });
		Add(pOptions, QStringLiteral("Scan ROMs at start-up (if needed)"), [] { bSkipStartupCheck = !bSkipStartupCheck; }, [] { return !bSkipStartupCheck; });
		pOptions->addSeparator();
		{
			QMenu* pMenuOptions = pOptions->addMenu(QStringLiteral("Menu options"));
			Add(pMenuOptions, QStringLiteral("Modeless menu"), [] { bModelessMenu = !bModelessMenu; }, [] { return bModelessMenu; });
			Add(pMenuOptions, QStringLiteral("Adaptive pop-up direction"), [] { bAdaptivepopup = !bAdaptivepopup; }, [] { return bAdaptivepopup; });
		}
#if defined (FBNEO_DEBUG)
		Add(pOptions, QStringLiteral("Show Debug console (requires restart)"), [] { bDisableDebugConsole = !bDisableDebugConsole; }, [] { return !bDisableDebugConsole; });
#endif
		pOptions->addSeparator();
		Add(pOptions, QStringLiteral("Save High Scores when supported"), [] { EnableHiscores = !EnableHiscores; }, [] { return EnableHiscores != 0; });
		Add(pOptions, QStringLiteral("Use alpha blend effects when supported"), [] { bBurnUseBlend = !bBurnUseBlend; }, [] { return bBurnUseBlend != 0; });
		Add(pOptions, QStringLiteral("Use the CPU recompiler when supported"), [] { bBurnUseRecompiler = !bBurnUseRecompiler; }, [] { return bBurnUseRecompiler != 0; });
		Add(pOptions, QStringLiteral("Display Gear-Shift Indicator when supported"), [] { BurnShiftEnabled = !BurnShiftEnabled; }, [] { return BurnShiftEnabled != 0; });
		Add(pOptions, QStringLiteral("Display Lightgun Reticles when supported"), [] { bBurnGunDrawReticles = !bBurnGunDrawReticles; }, [] { return bBurnGunDrawReticles; });
		pOptions->addSeparator();
		QMenu* pAvi = pOptions->addMenu(QStringLiteral("AVI Writer Output size"));
		for (INT32 i = 1; i <= 3; i++) {
			Add(pAvi, QStringLiteral("%1x").arg(i), [i] { nAvi3x = i; }, [i] { return (nAvi3x <= 1 ? 1 : (nAvi3x >= 3 ? 3 : nAvi3x)) == i; }, [] { return nAviStatus == 0; });
		}
	}
	pMisc->addSeparator();
	{
		QMenu* pDat = pMisc->addMenu(QStringLiteral("Generate dat file"));
		for (const DatItem& d : DatItems) {
			const DatItem* pItem = &d;
			Add(pDat, QStringLiteral("Generate dat (%1 Only)...").arg(QString::fromUtf8(d.szMenu)), [pItem] { CreateDatfileQt(pItem->nType, pItem->szSuffix); });
		}
		pDat->addSeparator();
		Add(pDat, QStringLiteral("Generate all dats..."), [] { CreateAllDatfilesQt(); });
	}
	pMisc->addSeparator();
	Add(pMisc, QStringLiteral("Configure ROM paths..."), [] { RomsDirCreate(NULL); });
	Add(pMisc, QStringLiteral("Configure support file paths..."), [] { SupportDirCreate(NULL); });
	pMisc->addSeparator();
	{
		QMenu* pSkin = pMisc->addMenu(QStringLiteral("UI skin"));
		Add(pSkin, QStringLiteral("Select skin..."), SelectSkin);
		Add(pSkin, QStringLiteral("Set skin to default"), [] { szPlaceHolder[0] = _T('\0'); POST_INITIALISE_MESSAGE; });
		Add(pSkin, QStringLiteral("Select Light Mode UI (Experimental)"), [] { SetUiMode(true, 0); }, [] { return uiOwnerDrawActive && nUiColorTheme == 0; });
		Add(pSkin, QStringLiteral("Select Dark Mode UI (Experimental)"), [] { SetUiMode(true, 1); }, [] { return uiOwnerDrawActive && nUiColorTheme == 1; });
		Add(pSkin, QStringLiteral("Select Standard Mode UI"), [] { SetUiMode(false, 0); }, [] { return !uiOwnerDrawActive; });
	}
	{
		QMenu* pLang = pMisc->addMenu(QStringLiteral("Gamelist language"));
		Add(pLang, QStringLiteral("Select gamelist language..."), [] { FBALocaliseGamelistLoadTemplate(); RebuildRecent(); ScrnTitle(); });
		Add(pLang, QStringLiteral("Export gamelist translation template..."), [] { FBALocaliseGamelistCreateTemplate(); });
		Add(pLang, QStringLiteral("Reset gamelist default language"), [] { FBALocaliseGamelistReset(); RebuildRecent(); ScrnTitle(); });
	}
	pMisc->addSeparator();
	{
		QMenu* pIcons = pMisc->addMenu(QStringLiteral("Icons"));
		Add(pIcons, QStringLiteral("Enable driver icons display"), [] { bEnableIcons = !bEnableIcons; if (bEnableIcons) CreateDrvIconsCache(); else DestroyDrvIconsCache(); }, [] { return bEnableIcons; });
		Add(pIcons, QStringLiteral("Parents only (use if you have problems)"), [] { bIconsOnlyParents = !bIconsOnlyParents; }, [] { return bIconsOnlyParents; });
		QMenu* pSize = pIcons->addMenu(QStringLiteral("Icon size"));
		static const char* szSizes[3] = { "16 x 16 pixels", "24 x 24 pixels", "32 x 32 pixels" };
		for (INT32 i = 0; i < 3; i++) {
			Add(pSize, QString::fromUtf8(szSizes[i]), [i] { nIconsSize = i; CreateDrvIconsCache(); }, [i] { return nIconsSize == i; });
		}
		QMenu* pBy = pIcons->addMenu(QStringLiteral("Display icon by..."));
		Add(pBy, QStringLiteral("By game"), [] { bIconsByHardwares = 0; }, [] { return !bIconsByHardwares; });
		Add(pBy, QStringLiteral("By hardware"), [] { bIconsByHardwares = 1; }, [] { return bIconsByHardwares; });
		pIcons->addSeparator();
		Add(pIcons, QStringLiteral("Refresh icons"), [] { CreateDrvIconsCache(); });
	}
	pMisc->addSeparator();
	Tag(Add(pMisc, QStringLiteral("Save snapshot"), [] { Snapshot(0); }, {}, DrvOkay), _T("SaveSnapshot"));
	Tag(Add(pMisc, QStringLiteral("Save snapshot as title"), [] { Snapshot(1); }, {}, DrvOkay), _T("SaveTitleSnapshot"));
	Tag(Add(pMisc, QStringLiteral("Save snapshot as preview"), [] { Snapshot(2); }, {}, DrvOkay), _T("SavePreviewSnapshot"));
	Tag(Add(pMisc, QStringLiteral("Shot factory.."), [] { SFactdCreate(); }, {}, DrvOkay), _T("ShotFactory"));
	pMisc->addSeparator();
	Tag(Add(pMisc, QStringLiteral("Enable cheats..."), [] { AudBlankSound(); InpCheatCreate(); }, {}, [] { return bDrvOkay && pCheatInfo != NULL; }), _T("EnableCheats"));
	{
		QMenu* pSearch = pMisc->addMenu(QStringLiteral("Cheat search"));
		auto Searching = [] { return bDrvOkay && CheatSearchActive(); };
		Tag(Add(pSearch, QStringLiteral("Start New Search"), [] { CheatSearchMenuStart(); }, {}, DrvOkay), _T("CheatSearchStart"));
		pSearch->addSeparator();
		Tag(Add(pSearch, QStringLiteral("Target value has not changed"), [] { CheatSearchMenuCompare(0); }, {}, Searching), _T("CheatSearchNoChange"));
		Tag(Add(pSearch, QStringLiteral("Target value has changed"), [] { CheatSearchMenuCompare(1); }, {}, Searching), _T("CheatSearchChange"));
		Tag(Add(pSearch, QStringLiteral("Target value has decreased"), [] { CheatSearchMenuCompare(2); }, {}, Searching), _T("CheatSearchDecrease"));
		Tag(Add(pSearch, QStringLiteral("Target value has increased"), [] { CheatSearchMenuCompare(3); }, {}, Searching), _T("CheatSearchIncrease"));
		pSearch->addSeparator();
		Add(pSearch, QStringLiteral("Dump search to file"), [] { CheatSearchMenuDump(); }, {}, Searching);
		pSearch->addSeparator();
		Add(pSearch, QStringLiteral("Exit Cheat Search"), [] { CheatSearchMenuExit(); }, {}, Searching);
	}
	pMisc->addSeparator();
	Tag(Add(pMisc, QStringLiteral("Invoke 68K debugger..."), [] {
		InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
		DebugCreate();
	}, {}, [] {
#if defined (FBNEO_DEBUG)
		return bDrvOkay && DebugCPU_SekInitted;
#else
		return false;
#endif
	}), _T("Debugger"));
	pMisc->addSeparator();
	Tag(Add(pMisc, QStringLiteral("Palette Viewer..."), [] {
		AudBlankSound();
		InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
		PaletteViewerDialogCreate();
		GameInpCheckMouse();
	}, {}, [] { return bDrvOkay && BurnDrvGetPaletteEntries() > 0; }), _T("PaletteViewer"));
	pMisc->addSeparator();
	Add(pMisc, QStringLiteral("Save input mapping now"), [] { ConfigGameSave(true); }, {}, DrvOkay);
	Add(pMisc, QStringLiteral("Auto-save input mapping"), [] { bSaveInputs = !bSaveInputs; }, [] { return bSaveInputs; });
	pMisc->addSeparator();
	Add(pMisc, QStringLiteral("Save settings to .ini now"), [] { ConfigAppSave(); });
	Add(pMisc, QStringLiteral("Reload settings from .ini"), [] { ConfigAppLoad(); POST_INITIALISE_MESSAGE; });

	QMenu* pHelp = pMainMenu->addMenu(QStringLiteral("Help"));
	Add(pHelp, QStringLiteral("&What's New"), [] { OpenUrl(QUrl::fromLocalFile(QDir::current().absoluteFilePath(QStringLiteral("whatsnew.html"))).toString()); }, {},
		[] { return !nVidFullscreen && QFileInfo::exists(QStringLiteral("whatsnew.html")); });
	pHelp->addSeparator();
	Add(pHelp, QStringLiteral("&FB Neo homepage"), [] { OpenUrl(QStringLiteral("https://neo-source.com/")); }, {}, [] { return !nVidFullscreen; });
	Add(pHelp, QStringLiteral("&Neo-Source forums"), [] { OpenUrl(QStringLiteral("https://neo-source.com/")); }, {}, [] { return !nVidFullscreen; });
	Add(pHelp, QStringLiteral("FB Neo &Github"), [] { OpenUrl(QStringLiteral("https://github.com/finalburnneo/FBNeo")); }, {}, [] { return !nVidFullscreen; });
	pHelp->addSeparator();
	Add(pHelp, QStringLiteral("&System information"), [] {
		InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
		AudBlankSound();
		SystemInfoCreate();
		GameInpCheckMouse();
	});
	Add(pHelp, QStringLiteral("About " APP_TITLE "..."), About);

	QObject::connect(pMainMenu, &QMenu::aboutToShow, [] { UpdateEntries(); });

	for (QAction* pAction : pMainMenu->actions()) {
		QMenu* pMenu = pAction->menu();
		if (pMenu == NULL) {
			continue;
		}
		QObject::connect(pMenu, &QMenu::aboutToShow, [] {
			if (bPopupExec) {
				return;
			}
			UpdateEntries();
			if (nMenuBarOpen++ == 0) {
				MenuLoopEnter();
			}
		});
		QObject::connect(pMenu, &QMenu::aboutToHide, [] {
			if (bPopupExec || nMenuBarOpen <= 0) {
				return;
			}
			if (--nMenuBarOpen == 0) {
				MenuLoopExit();
			}
		});
	}

	QObject::connect(pMainMenu, &QMenu::aboutToHide, [] {
		if (bPopupModeless) {
			bPopupModeless = false;
			bPopupExec = false;
			MenuLoopExit();
		}
	});
}

}

static QPalette MenuThemePalette()
{
	QPalette Palette = QGuiApplication::palette();
	if (!uiOwnerDrawActive) {
		return Palette;
	}
	const bool bDark = (nUiColorTheme == 1);
	const QColor Bar = bDark ? QColor(0x26, 0x26, 0x26) : QColor(0xf0, 0xf0, 0xf0);
	const QColor Item = bDark ? QColor(0x1a, 0x1a, 0x1a) : QColor(0xf0, 0xf0, 0xf0);
	const QColor Text = bDark ? QColor(Qt::white) : QColor(Qt::black);
	const QColor Selected(0x9f, 0xc5, 0xe8);
	const QColor Grey(0x6d, 0x6d, 0x6d);
	for (QPalette::ColorGroup nGroup : { QPalette::Active, QPalette::Inactive, QPalette::Disabled }) {
		Palette.setColor(nGroup, QPalette::Window, Bar);
		Palette.setColor(nGroup, QPalette::Base, Item);
		Palette.setColor(nGroup, QPalette::AlternateBase, Item);
		Palette.setColor(nGroup, QPalette::Button, Item);
		Palette.setColor(nGroup, QPalette::Highlight, Selected);
		Palette.setColor(nGroup, QPalette::HighlightedText, Text);
		const QColor ThisText = (nGroup == QPalette::Disabled) ? Grey : Text;
		Palette.setColor(nGroup, QPalette::WindowText, ThisText);
		Palette.setColor(nGroup, QPalette::Text, ThisText);
		Palette.setColor(nGroup, QPalette::ButtonText, ThisText);
	}
	return Palette;
}

static QPointer<QMenuBar> pThemeMenuBar;

class MenuBarPopupPlacement : public QObject
{
public:
	bool eventFilter(QObject* pObject, QEvent* pEvent) override
	{
		if (pEvent->type() != QEvent::Show) {
			return false;
		}
		QMenu* pMenu = qobject_cast<QMenu*>(pObject);
		QWindow* pPopup = pMenu ? pMenu->windowHandle() : NULL;
		if (pPopup == NULL) {
			return false;
		}
		QMenuBar* pBar = pThemeMenuBar;
		if (bAdaptivepopup && pBar && pBar->activeAction() == pMenu->menuAction()) {
			const QRect Button = pBar->actionGeometry(pMenu->menuAction());
			const QPoint Pos = pBar->mapTo(pBar->window(), Button.topLeft());
			pPopup->setProperty("_q_waylandPopupAnchorRect", QRect(Pos, Button.size()));
			pPopup->setProperty("_q_waylandPopupAnchor", QVariant::fromValue(Qt::Edges(Qt::BottomEdge | Qt::LeftEdge)));
			pPopup->setProperty("_q_waylandPopupGravity", QVariant::fromValue(Qt::Edges(Qt::BottomEdge | Qt::RightEdge)));
			pPopup->setProperty("_q_waylandPopupConstraintAdjustment", QVariant::fromValue(1u | 2u | 8u));
		} else {
			pPopup->setProperty("_q_waylandPopupAnchorRect", QVariant());
			pPopup->setProperty("_q_waylandPopupAnchor", QVariant());
			pPopup->setProperty("_q_waylandPopupGravity", QVariant());
			pPopup->setProperty("_q_waylandPopupConstraintAdjustment", QVariant());
		}
		return false;
	}
};

static void MenuSetSeeThrough(bool bSeeThrough)
{
	QList<QMenu*> Menus = pMainMenu->findChildren<QMenu*>();
	Menus.prepend(pMainMenu);
	QPalette Palette = MenuThemePalette();
	if (bSeeThrough) {
		for (QPalette::ColorRole nRole : { QPalette::Window, QPalette::Base, QPalette::Button, QPalette::AlternateBase }) {
			QColor c = Palette.color(QPalette::Active, nRole);
			c.setAlpha(SCRN_SEE_THROUGH_ALPHA);
			Palette.setColor(QPalette::All, nRole, c);
		}
	}
	for (QMenu* pMenu : Menus) {
		if (!pMenu->testAttribute(Qt::WA_TranslucentBackground) && !pMenu->testAttribute(Qt::WA_WState_Created)) {
			pMenu->setAttribute(Qt::WA_TranslucentBackground);
		}
		pMenu->setPalette(Palette);
	}
}

static void SetUiMode(bool bOwnerDraw, UINT32 nTheme)
{
	uiOwnerDrawActive = bOwnerDraw;
	nUiColorTheme = nTheme;
	MenuSetSeeThrough(false);
	if (pThemeMenuBar) {
		pThemeMenuBar->setPalette(MenuThemePalette());
	}
	POST_INITIALISE_MESSAGE;
}

static void SelectSkin()
{
	AudBlankSound();
	const QString szFile = QFileDialog::getOpenFileName(NULL, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_PLACEHOLDER_LOAD, true)),
		szPlaceHolder[0] ? QFileInfo(QString::fromUtf8(szPlaceHolder)).absolutePath() : QString(), QStringLiteral("FB Alpha skin files (*.bmp *.png)"));
	if (!szFile.isEmpty()) {
		const QByteArray szUtf8 = szFile.toUtf8();
		_sntprintf(szPlaceHolder, MAX_PATH, _T("%s"), szUtf8.constData());
		POST_INITIALISE_MESSAGE;
	}
	GameInpCheckMouse();
}

void MenuShowPopup(const QPoint& GlobalPos)
{
	if (pMainMenu == NULL) {
		BuildMenu();
	}

	MenuSetSeeThrough(nVidFullscreen != 0);

	QWindow* pTop = ScrnGetTopWindow();
	if (pTop) {
		pMainMenu->winId();
		if (pMainMenu->windowHandle()) {
			pMainMenu->windowHandle()->setTransientParent(pTop);
		}
	}

	if (bModelessMenu) {
		if (bPopupExec) {
			return;
		}
		MenuLoopEnter();
		bPopupExec = true;
		bPopupModeless = true;
		pMainMenu->popup(GlobalPos);
		return;
	}

	AudBlankSound();
	bPopupExec = true;
	pMainMenu->exec(GlobalPos);
	bPopupExec = false;
}

namespace {
class NoAltMenuStyle : public QProxyStyle
{
public:
	int styleHint(StyleHint nHint, const QStyleOption* pOption, const QWidget* pWidget, QStyleHintReturn* pReturn) const override
	{
		if (nHint == QStyle::SH_MenuBar_AltKeyNavigation) {
			return 0;
		}
		return QProxyStyle::styleHint(nHint, pOption, pWidget, pReturn);
	}
};
}

void MenuAttachBar(QMenuBar* pBar)
{
	if (pMainMenu == NULL) {
		BuildMenu();
	}
	MenuSetSeeThrough(false);
	pThemeMenuBar = pBar;
	pBar->setPalette(MenuThemePalette());
	static NoAltMenuStyle* pNoAltStyle = NULL;
	if (pNoAltStyle == NULL) {
		pNoAltStyle = new NoAltMenuStyle();
	}
	pBar->setStyle(pNoAltStyle);
	static MenuBarPopupPlacement PopupPlacement;
	for (QAction* pAction : pMainMenu->actions()) {
		pBar->addAction(pAction);
		if (pAction->menu()) {
			pAction->menu()->removeEventFilter(&PopupPlacement);
			pAction->menu()->installEventFilter(&PopupPlacement);
		}
	}
}

bool MenuLoopActive()
{
	return nMenuBarOpen > 0 && !bMenuLoopModeless;
}

static MenuEntry* MenuFindCommand(const TCHAR* szName)
{
	if (pMainMenu == NULL) {
		BuildMenu();
	}
	for (MenuEntry& e : Entries) {
		if (e.szHotkey && _tcsicmp(e.szHotkey, szName) == 0) {
			return &e;
		}
	}
	return NULL;
}

bool MenuHasCommand(const TCHAR* szName)
{
	return MenuFindCommand(szName) != NULL;
}

void MenuRunCommand(const TCHAR* szName)
{
	MenuEntry* e = MenuFindCommand(szName);
	if (e == NULL) {
		return;
	}
	if (e->Enabled && !e->Enabled()) {
		return;
	}
	if (e->Checked) {
		e->pAction->setChecked(e->Checked());
	}
	e->pAction->setEnabled(true);
	e->pAction->trigger();
}

void MenuExit()
{
	delete pMainMenu;
	pMainMenu = NULL;
	nMenuBarOpen = 0;
	bPopupExec = false;
	bPopupModeless = false;
	bMenuLoopModeless = false;
	pRecentMenu = NULL;
	Entries.clear();
}
