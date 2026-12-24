#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QCheckBox>
#include <QPlainTextEdit>
#include <QBoxLayout>
#include <QPixmap>
#include <QSysInfo>
#include <QWindow>

#include <QImage>
#include <QIcon>
#include "burner.h"
#include "scrn_qt.h"
#include "version.h"
#include "qt_embedded_files.h"

static QString LicenseText()
{
	return QString::fromUtf8((const char*)license_txt, license_txt_size);
}

static QString VersionString()
{
	if ((nBurnVer & 0xFFFF) > 0x9990) {
		int nVer1 = ((nBurnVer >> 16) & 0xFF) + 1;
		if ((nVer1 & 0x0F) > 9) {
			nVer1 += 6;
		}
		int nVer2 = nVer1 & 0x0F;
		nVer1 >>= 4;
		return QStringLiteral(APP_TITLE " v%1 (v%2.%3 Release Candidate %4)").arg(QString::fromUtf8(szAppBurnVer)).arg(nVer1).arg(nVer2).arg(nBurnVer & 0x0F);
	}
	if (nBurnVer & 0x00FF) {
		return QStringLiteral(APP_TITLE " v%1 (alpha version)").arg(QString::fromUtf8(szAppBurnVer));
	}
	if (nBurnVer & 0xFF00) {
		return QStringLiteral(APP_TITLE " v%1 (beta version)").arg(QString::fromUtf8(szAppBurnVer));
	}
	return QStringLiteral(APP_TITLE " v%1 (release version)").arg(QString::fromUtf8(szAppBurnVer));
}

static QString BuildString()
{
#if defined(__clang__)
	const QString szComp = QStringLiteral("Clang " __clang_version__);
#elif defined(__GNUC__)
	const QString szComp = QStringLiteral("GCC " __VERSION__);
#else
	const QString szComp = QStringLiteral("unknown compiler");
#endif
	return QStringLiteral("built on " __DATE__ ", " __TIME__ " (UTF-8, %1, %2)").arg(szComp.simplified(), QSysInfo::buildCpuArchitecture());
}

static QWidget* AboutHeader(QWidget* pParent)
{
	QWidget* pHeader = new QWidget(pParent);
	QHBoxLayout* pLayout = new QHBoxLayout(pHeader);
	pLayout->setContentsMargins(0, 0, 0, 0);
	QLabel* pPicture = new QLabel(pHeader);
	QPixmap Picture;
	Picture.loadFromData(about_bmp, about_bmp_size, "BMP");
	pPicture->setPixmap(Picture);
	pPicture->setFrameStyle(QFrame::Panel | QFrame::Sunken);
	QLabel* pVersion = new QLabel(VersionString(), pHeader);
	QFont Bold = pVersion->font();
	Bold.setBold(true);
	Bold.setPointSizeF(Bold.pointSizeF() + 1);
	pVersion->setFont(Bold);
	QLabel* pBuild = new QLabel(BuildString(), pHeader);
	QVBoxLayout* pText = new QVBoxLayout();
	pText->addStretch(1);
	pText->addWidget(pVersion);
	pText->addWidget(pBuild);
	pLayout->addWidget(pPicture);
	pLayout->addLayout(pText, 1);
	return pHeader;
}

static void TransientForGame(QDialog* pDlg)
{
	ScrnPrepareDialog(pDlg);
	if (pDlg->windowHandle() && ScrnGetWindow()) {
		pDlg->windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
}

int AboutCreate()
{
	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("About " APP_TITLE));
	TransientForGame(&Dlg);

	QLabel* pCredits = new QLabel(QStringLiteral("FB Neo contains parts of MAME & Final Burn.\n© 2004-2026, Team FBNeo."), &Dlg);
	pCredits->setEnabled(false);
	QPushButton* pLicense = new QPushButton(QStringLiteral("License"), &Dlg);
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	pOk->setDefault(true);
	pLicense->setAutoDefault(false);
	QPlainTextEdit* pText = new QPlainTextEdit(&Dlg);
	pText->setReadOnly(true);
	pText->setVisible(false);
	pText->setMinimumHeight(220);

	QHBoxLayout* pBottom = new QHBoxLayout();
	pBottom->addWidget(pCredits, 1);
	pBottom->addWidget(pLicense);
	pBottom->addWidget(pOk);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addWidget(AboutHeader(&Dlg));
	pLayout->addLayout(pBottom);
	pLayout->addWidget(pText, 1);

	QObject::connect(pLicense, &QPushButton::clicked, &Dlg, [&] {
		pLicense->setEnabled(false);
		pText->setPlainText(LicenseText());
		pText->setVisible(true);
		pOk->setFocus();
		Dlg.adjustSize();
	});
	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.accept(); });

	Dlg.exec();
	return 0;
}

namespace {
class FirstDialog : public QDialog
{
public:
	bool bLicenseDisplayed = false, bLicenseAccepted = false;
	void reject() override { if (bLicenseAccepted) QDialog::reject(); }
};
}

int FirstUsageCreate()
{
	FirstDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral(APP_TITLE));
	TransientForGame(&Dlg);

	QString szWarning = QStringLiteral("This appears to be the first time you run %1 v%2.\n\n").arg(QStringLiteral(APP_TITLE), QString::fromUtf8(szAppBurnVer).left(20));
	szWarning += QStringLiteral("Please take some time to match the audio/video settings to your system capabilities and personal preferences. If you continue to use and/or distribute this software, you must agree to be bound by the terms of license agreement, which is always accessible via the about dialog.\n\n");
#if VER_ALPHA > 0 && (VER_ALPHA < 90 || VER_BETA < 99)
	szWarning += QStringLiteral("Note that this is alpha quality software. As such, it likely will exhibit problems, including audio/video options not behaving correctly, the emulation of some games misses some features, and may exhibit stability problems. CAVEAT LECTOR!");
#elif VER_BETA > 0 && VER_BETA < 99
	szWarning += QStringLiteral("Note that this is beta quality software. As such, it likely may be missing some features, or exhibit some problems with your system.");
#endif

	QPlainTextEdit* pText = new QPlainTextEdit(&Dlg);
	pText->setReadOnly(true);
	pText->setPlainText(szWarning);
	pText->setMinimumSize(560, 220);
	QCheckBox* pAccept = new QCheckBox(QStringLiteral(" I understand and agree to be bound by the terms of the above license agreement"), &Dlg);
	pAccept->setVisible(false);
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	pOk->setDefault(true);

	QHBoxLayout* pBottom = new QHBoxLayout();
	pBottom->addWidget(pAccept, 1);
	pBottom->addWidget(pOk);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addWidget(AboutHeader(&Dlg));
	pLayout->addWidget(pText, 1);
	pLayout->addLayout(pBottom);

	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&] {
		if (Dlg.bLicenseDisplayed) {
			if (Dlg.bLicenseAccepted) {
				Dlg.accept();
			}
			return;
		}
		Dlg.bLicenseDisplayed = true;
		pOk->setEnabled(false);
		pAccept->setVisible(true);
		pAccept->setFocus();
		pText->setPlainText(LicenseText());
	});
	QObject::connect(pAccept, &QCheckBox::toggled, &Dlg, [&](bool bOn) {
		Dlg.bLicenseAccepted = bOn;
		pOk->setEnabled(bOn);
	});

	Dlg.exec();
	return 0;
}

extern TCHAR szPlaceHolder[MAX_PATH];
extern bool uiOwnerDrawActive;
extern UINT32 nUiColorTheme;
unsigned int nQtSplashBorderColour = 0;
QIcon QtAppIcon()
{
	QImage Image;
	Image.loadFromData(app_ico, app_ico_size, "ICO");
	return Image.isNull() ? QIcon() : QIcon(QPixmap::fromImage(Image));
}

QPixmap QtCDImageIcon(INT32 nIcon, INT32 nSize)
{
	QImage Image;
	if (nIcon == 0) {
		Image.loadFromData(cd_cue_ico, cd_cue_ico_size, "ICO");
	} else if (nIcon == 1) {
		Image.loadFromData(cd_chd_ico, cd_chd_ico_size, "ICO");
	}
	if (Image.isNull()) {
		return QPixmap();
	}
	if (Image.width() != nSize || Image.height() != nSize) {
		Image = Image.scaled(nSize, nSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	}
	return QPixmap::fromImage(Image);
}

bool QtSplashImage(UINT8** ppRGB, INT32* pnWidth, INT32* pnHeight)
{
	QImage Image;
	if (szPlaceHolder[0]) {
		Image.load(QString::fromUtf8(szPlaceHolder));
	}
	if (Image.isNull()) {
		if (uiOwnerDrawActive && nUiColorTheme == 1) {
			Image.loadFromData(splash_dark_bmp, splash_dark_bmp_size, "BMP");
		} else {
			Image.loadFromData(splash_bmp, splash_bmp_size, "BMP");
		}
	}
	if (Image.isNull() || Image.width() <= 0 || Image.height() <= 0) {
		return false;
	}
	Image = Image.convertToFormat(QImage::Format_RGB888);
	const INT32 w = Image.width(), h = Image.height();
	UINT8* p = (UINT8*)malloc((size_t)w * h * 3);
	if (p == NULL) {
		return false;
	}
	UINT64 nSum[3] = { 0, 0, 0 };
	for (INT32 y = 0; y < h; y++) {
		const UINT8* ps = Image.constScanLine(y);
		memcpy(p + (size_t)y * w * 3, ps, (size_t)w * 3);
		for (INT32 c = 0; c < 3; c++) {
			nSum[c] += ps[c] + ps[(w - 1) * 3 + c];
		}
	}
	nQtSplashBorderColour = (UINT32)((nSum[0] / (2 * h)) << 16 | (nSum[1] / (2 * h)) << 8 | (nSum[2] / (2 * h)));
	*ppRGB = p;
	*pnWidth = w;
	*pnHeight = h;
	return true;
}
