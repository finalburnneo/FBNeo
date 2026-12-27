#include <QDialog>
#include <QGridLayout>
#include <QBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QMessageBox>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"

TCHAR szAppPreviewsPath[MAX_PATH]	= _T("support/previews/");
TCHAR szAppTitlesPath[MAX_PATH]		= _T("support/titles/");
TCHAR szAppCheatsPath[MAX_PATH]		= _T("support/cheats/");
TCHAR szAppHiscorePath[MAX_PATH]	= _T("support/hiscores/");
TCHAR szAppSamplesPath[MAX_PATH]	= _T("support/samples/");
TCHAR szAppSnesMsu1Path[MAX_PATH]	= _T("support/snesmsu1/");
TCHAR szAppOstPath[MAX_PATH]		= _T("support/ost/");
TCHAR szAppArtworkPath[MAX_PATH]	= _T("support/artwork/");
TCHAR szAppHDDPath[MAX_PATH]		= _T("support/hdd/");
TCHAR szAppIpsPath[MAX_PATH]		= _T("support/ips/");
TCHAR szAppRomdataPath[MAX_PATH]	= _T("support/romdata/");
TCHAR szAppIconsPath[MAX_PATH]		= _T("support/icons/");
TCHAR szAppBlendPath[MAX_PATH]		= _T("support/blend/");
TCHAR szAppSelectPath[MAX_PATH]		= _T("support/select/");
TCHAR szAppVersusPath[MAX_PATH]		= _T("support/versus/");
TCHAR szAppHowtoPath[MAX_PATH]		= _T("support/howto/");
TCHAR szAppScoresPath[MAX_PATH]		= _T("support/scores/");
TCHAR szAppBossesPath[MAX_PATH]		= _T("support/bosses/");
TCHAR szAppGameoverPath[MAX_PATH]	= _T("support/gameover/");
TCHAR szAppFlyersPath[MAX_PATH]		= _T("support/flyers/");
TCHAR szAppMarqueesPath[MAX_PATH]	= _T("support/marquees/");
TCHAR szAppControlsPath[MAX_PATH]	= _T("support/cpanel/");
TCHAR szAppCabinetsPath[MAX_PATH]	= _T("support/cabinets/");
TCHAR szAppPCBsPath[MAX_PATH]		= _T("support/pcbs/");
TCHAR szAppHistoryPath[MAX_PATH]	= _T("support/history/");
TCHAR szAppCommandPath[MAX_PATH]	= _T("support/commands/");
TCHAR szAppEEPROMPath[MAX_PATH]		= _T("config/games/");

TCHAR szNeoCDCoverDir[MAX_PATH]   = _T("support/cdcovers/");
TCHAR szNeoCDPreviewDir[MAX_PATH] = _T("support/cdpreviews/");
TCHAR szNeoCDGamesDir[MAX_PATH]   = _T("cdiso/");

#define NUM_ENTRIES 26

static TCHAR* pszSupportPath[][2] = {
	{ szAppPreviewsPath, (TCHAR*)_T("support/previews/") },
	{ szAppTitlesPath,   (TCHAR*)_T("support/titles/")   },
	{ szAppIconsPath,    (TCHAR*)_T("support/icons/")    },
	{ szAppCheatsPath,   (TCHAR*)_T("support/cheats/")   },
	{ szAppHiscorePath,  (TCHAR*)_T("support/hiscores/") },
	{ szAppSamplesPath,  (TCHAR*)_T("support/samples/")  },
	{ szAppIpsPath,      (TCHAR*)_T("support/ips/")      },
	{ szAppRomdataPath,  (TCHAR*)_T("support/romdata/")  },
	{ szNeoCDGamesDir,   (TCHAR*)_T("cdiso/")            },
	{ szNeoCDCoverDir,   (TCHAR*)_T("support/cdcovers/") },
	{ szNeoCDPreviewDir, (TCHAR*)_T("support/cdpreviews/")},
	{ szAppBlendPath,    (TCHAR*)_T("support/blend/")    },
	{ szAppSelectPath,   (TCHAR*)_T("support/select/")   },
	{ szAppVersusPath,   (TCHAR*)_T("support/versus/")   },
	{ szAppHowtoPath,    (TCHAR*)_T("support/howto/")    },
	{ szAppScoresPath,   (TCHAR*)_T("support/scores/")   },
	{ szAppBossesPath,   (TCHAR*)_T("support/bosses/")   },
	{ szAppGameoverPath, (TCHAR*)_T("support/gameover/") },
	{ szAppFlyersPath,   (TCHAR*)_T("support/flyers/")   },
	{ szAppMarqueesPath, (TCHAR*)_T("support/marquees/") },
	{ szAppControlsPath, (TCHAR*)_T("support/cpanel/")   },
	{ szAppCabinetsPath, (TCHAR*)_T("support/cabinets/") },
	{ szAppPCBsPath,     (TCHAR*)_T("support/pcbs/")     },
	{ szAppHistoryPath,  (TCHAR*)_T("support/history/")  },
	{ szAppEEPROMPath,   (TCHAR*)_T("config/games/")     },
	{ szAppHDDPath,      (TCHAR*)_T("support/hdd/")      },
	{ NULL, NULL }
};

static const char* szSupportLabels[NUM_ENTRIES] = {
	"Previews:", "Titles:", "Icons:", "Cheats:", "High Scores:", "Samples:", "IPS:", "RomData:",
	"CD Game Media:", "CD Game Covers:", "CD Game Previews:", "Blend Files:", "Select Previews:",
	"Versus Previews:", "HowTo Previews:", "Scores Previews:", "Bosses Previews:", "Game Over Previews:",
	"Flyers:", "Marquees:", "Control Panels:", "Cabinets:", "PCBs:", "History.dat:", "EEPROM Saves:",
	"HDD Images:"
};

INT32 nSupportDlgWidth  = 0;
INT32 nSupportDlgHeight = 0;

INT32 SupportDirCreate(QWidget* pParent)
{
	QDialog Dlg(pParent);
	Dlg.setWindowTitle(QStringLiteral(APP_TITLE " - Edit support file paths"));
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow() && pParent == NULL) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}

	QWidget* pPage = new QWidget();
	QGridLayout* pGrid = new QGridLayout(pPage);
	QLineEdit* pEdit[NUM_ENTRIES];
	for (INT32 i = 0; i < NUM_ENTRIES; i++) {
		pGrid->addWidget(new QLabel(QString::fromUtf8(szSupportLabels[i]), pPage), i, 0);
		pEdit[i] = new QLineEdit(QString::fromUtf8(pszSupportPath[i][0]), pPage);
		pGrid->addWidget(pEdit[i], i, 1);
		QPushButton* pBrowse = new QPushButton(QStringLiteral("Browse..."), pPage);
		pBrowse->setAutoDefault(false);
		pGrid->addWidget(pBrowse, i, 2);
		QLineEdit* pThis = pEdit[i];
		QObject::connect(pBrowse, &QPushButton::clicked, &Dlg, [&Dlg, pThis] {
			const QString szStart = pThis->text().isEmpty() ? QDir::currentPath() : QFileInfo(pThis->text()).absoluteFilePath();
			QString szDir = QFileDialog::getExistingDirectory(&Dlg, QStringLiteral("Select Directory:"), szStart);
			if (!szDir.isEmpty()) {
				if (!szDir.endsWith(QLatin1Char('/'))) {
					szDir += QLatin1Char('/');
				}
				pThis->setText(szDir);
			}
		});
	}
	pGrid->setColumnStretch(1, 1);

	QScrollArea* pScroll = new QScrollArea(&Dlg);
	pScroll->setWidget(pPage);
	pScroll->setWidgetResizable(true);

	QPushButton* pDefaults = new QPushButton(QStringLiteral("Defaults"), &Dlg);
	QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), &Dlg);
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	pDefaults->setAutoDefault(false);
	pCancel->setAutoDefault(false);
	pOk->setDefault(true);
	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addWidget(pDefaults);
	pButtons->addStretch(1);
	pButtons->addWidget(pCancel);
	pButtons->addWidget(pOk);

	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addWidget(new QLabel(QStringLiteral("Support paths"), &Dlg));
	pLayout->addWidget(pScroll, 1);
	pLayout->addLayout(pButtons);

	QObject::connect(pDefaults, &QPushButton::clicked, &Dlg, [&] {
		if (QMessageBox::warning(&Dlg, QStringLiteral("Warning"), QStringLiteral("Confirmed to reset all paths to defaults?"), QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Ok) {
			for (INT32 x = 0; x < NUM_ENTRIES; x++) {
				if (_tcscmp(pszSupportPath[x][0], pszSupportPath[x][1])) {
					_tcscpy(pszSupportPath[x][0], pszSupportPath[x][1]);
					pEdit[x]->setText(QString::fromUtf8(pszSupportPath[x][0]));
				}
			}
		}
	});
	QObject::connect(pCancel, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });
	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&] {
		for (INT32 i = 0; i < NUM_ENTRIES; i++) {
			QByteArray szBuffer = pEdit[i]->text().trimmed().toUtf8();
			if (!szBuffer.isEmpty() && !szBuffer.endsWith('/')) {
				szBuffer += '/';
			}
			if (szBuffer.size() >= MAX_PATH) {
				szBuffer.truncate(MAX_PATH - 1);
			}
			_tcscpy(pszSupportPath[i][0], szBuffer.constData());
		}
		Dlg.accept();
	});

	Dlg.resize(nSupportDlgWidth > 400 ? nSupportDlgWidth : 640, nSupportDlgHeight > 300 ? nSupportDlgHeight : 720);
	const QByteArray szCheckIconsPath(szAppIconsPath);
	Dlg.exec();

	nSupportDlgWidth  = Dlg.width();
	nSupportDlgHeight = Dlg.height();

	if (szCheckIconsPath != QByteArray(szAppIconsPath)) {
		CreateDrvIconsCache();
	}

	return 0;
}
