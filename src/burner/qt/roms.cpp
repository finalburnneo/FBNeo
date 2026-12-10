#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QGridLayout>
#include <QBoxLayout>
#include <QScrollArea>
#include <QFileDialog>
#include <QMessageBox>
#include <QProgressDialog>
#include <QElapsedTimer>
#include <QTimer>
#include <QDir>
#include <QFileInfo>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"

#include <stdio.h>

char* gameAv = NULL;
bool avOk    = false;

bool bSkipStartupCheck = false;
bool bRescanRoms = false;

INT32 nRomsDlgWidth  = 0x1d2;
INT32 nRomsDlgHeight = 0x2c8;

#define ROM_PATHS		22
#define SCAN_SLICE_MS	50
#define ROMDAT_HEADER	"FBNeo ROMs v2"

static const TCHAR szAppDefaultPaths[DIRS_MAX][MAX_PATH] = {
	{ _T("roms/")			},
	{ _T("roms/arcade/")	},
	{ _T("roms/megadrive/")	},
	{ _T("roms/pce/")		},
	{ _T("roms/sgx/")		},
	{ _T("roms/tg16/")		},
	{ _T("roms/coleco/")	},
	{ _T("roms/sg1000/")	},
	{ _T("roms/gamegear/")	},
	{ _T("roms/sms/")		},
	{ _T("roms/msx/")		},
	{ _T("roms/spectrum/")	},
	{ _T("roms/nes/")		},
	{ _T("roms/fds/")		},
	{ _T("roms/snes/")		},
	{ _T("roms/gba/")		},
	{ _T("roms/ngp/")		},
	{ _T("roms/channelf/")	},
	{ _T("roms/astrocade/")	},
	{ _T("roms/romdata/")	},
	{ _T("roms/atari2600/")	},
	{ _T("roms/32x/")		},
	{ _T("")				}
};

static UINT32 nOldSelect = 0;

static void CreateRomDatName(TCHAR* szRomDat)
{
	_stprintf(szRomDat, _T("config/fbneo.roms.dat"));
}


static void SetTransientForGame(QDialog* pDlg)
{
	ScrnPrepareDialog(pDlg);
	if (pDlg->windowHandle() && ScrnGetWindow() && pDlg->parentWidget() == NULL) {
		pDlg->windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
}

INT32 RomsDirCreate(QWidget* pParent)
{
	QDialog Dlg(pParent);
	Dlg.setWindowTitle(QStringLiteral(APP_TITLE " - Edit ROMs paths"));
	SetTransientForGame(&Dlg);

	QWidget* pPage = new QWidget();
	QGridLayout* pGrid = new QGridLayout(pPage);
	QLineEdit* pEdit[ROM_PATHS];
	for (INT32 i = 0; i < ROM_PATHS; i++) {
		pGrid->addWidget(new QLabel(QStringLiteral("Path #%1:").arg(i + 1), pPage), i, 0);
		pEdit[i] = new QLineEdit(QString::fromUtf8(szAppRomPaths[i]), pPage);
		pGrid->addWidget(pEdit[i], i, 1);
		QPushButton* pBrowse = new QPushButton(QStringLiteral("Browse..."), pPage);
		pBrowse->setAutoDefault(false);
		pGrid->addWidget(pBrowse, i, 2);
		QLineEdit* pThis = pEdit[i];
		QObject::connect(pBrowse, &QPushButton::clicked, &Dlg, [&Dlg, pThis] {
			QString szStart = pThis->text().isEmpty() ? QDir::currentPath() : QFileInfo(pThis->text()).absoluteFilePath();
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
	pLayout->addWidget(new QLabel(QStringLiteral("ROMs paths"), &Dlg));
	pLayout->addWidget(pScroll, 1);
	pLayout->addLayout(pButtons);

	bool chOk = false;
	QObject::connect(pDefaults, &QPushButton::clicked, &Dlg, [&] {
		if (QMessageBox::warning(&Dlg, QStringLiteral("Warning"), QStringLiteral("Confirmed to reset all paths to defaults?"), QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Ok) {
			for (INT32 x = 0; x < ROM_PATHS; x++) {
				if (_tcscmp(szAppRomPaths[x], szAppDefaultPaths[x])) chOk = true;
				_tcscpy(szAppRomPaths[x], szAppDefaultPaths[x]);
				pEdit[x]->setText(QString::fromUtf8(szAppRomPaths[x]));
			}
		}
	});
	QObject::connect(pCancel, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });
	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&] {
		for (INT32 i = 0; i < ROM_PATHS; i++) {
			QByteArray szBuffer = pEdit[i]->text().trimmed().toUtf8();
			if (!szBuffer.isEmpty() && !szBuffer.endsWith('/')) {
				szBuffer += '/';
			}
			if (szBuffer.size() >= MAX_PATH) {
				szBuffer.truncate(MAX_PATH - 1);
			}
			if (_tcscmp(szAppRomPaths[i], szBuffer.constData())) chOk = true;
			_tcscpy(szAppRomPaths[i], szBuffer.constData());
		}
		Dlg.accept();
	});

	Dlg.resize(nRomsDlgWidth > 400 ? nRomsDlgWidth : 640, nRomsDlgHeight > 300 ? nRomsDlgHeight : 640);
	Dlg.exec();

	nRomsDlgWidth  = Dlg.width();
	nRomsDlgHeight = Dlg.height();
	if (chOk) {
		LookupSubDirThreads();
	}
	if (chOk && bSkipStartupCheck == false) {
		bRescanRoms = true;
		CreateROMInfo(pParent);
	}

	return 0;
}


static char*   GameAvScanned = NULL;
static UINT32* ScanList      = NULL;
static UINT32  nScanCount    = 0;
static UINT32  nScanPos      = 0;

static void FreeScanArrays()
{
	if (GameAvScanned) { free(GameAvScanned); GameAvScanned = NULL; }
	if (ScanList)      { free(ScanList);      ScanList      = NULL; }
	nScanCount = 0;
}

static bool AllocScanArrays()
{
	FreeScanArrays();
	GameAvScanned = (char*)malloc(nBurnDrvCount);
	ScanList      = (UINT32*)malloc(nBurnDrvCount * sizeof(UINT32));
	if (GameAvScanned == NULL || ScanList == NULL) {
		FreeScanArrays();
		return false;
	}
	memset(GameAvScanned, 0, nBurnDrvCount);
	return true;
}

struct RomDatEntry {
	char   szName[64];
	char   nStatus;
};

static int RomDatEntryCmp(const void* a, const void* b)
{
	return strcmp(((const RomDatEntry*)a)->szName, ((const RomDatEntry*)b)->szName);
}

static char StatusToChar(char nStatus)
{
	if (nStatus & 2) return '*';
	if (nStatus & 1) return '+';
	return '-';
}

static bool CharToStatus(char c, char* pnStatus)
{
	switch (c) {
		case '*': *pnStatus = 3; return true;
		case '+': *pnStatus = 1; return true;
		case '-': *pnStatus = 0; return true;
	}
	return false;
}

INT32 WriteGameAvb()
{
	if (gameAv == NULL || GameAvScanned == NULL) {
		return 1;
	}

	TCHAR szRomDat[MAX_PATH];
	TCHAR szTmpDat[MAX_PATH + 8];
	FILE* h;

	CreateRomDatName(szRomDat);
	_stprintf(szTmpDat, _T("%s.tmp"), szRomDat);

	if ((h = _tfopen(szTmpDat, _T("wt"))) == NULL) {
		return 1;
	}

	fprintf(h, "%s\n", ROMDAT_HEADER);

	UINT32 nOldDrvSel = nBurnDrvActive;
	for (UINT32 i = 0; i < nBurnDrvCount; i++) {
		if (!GameAvScanned[i]) continue;
		nBurnDrvActive = i;
		fprintf(h, "%s %c\n", BurnDrvGetTextA(DRV_NAME), StatusToChar(gameAv[i]));
	}
	nBurnDrvActive = nOldDrvSel;

	fprintf(h, "END\n");

	bool bOK = (ferror(h) == 0);
	if (fclose(h) != 0) bOK = false;

	if (!bOK || rename(szTmpDat, szRomDat) != 0) {
		remove(szTmpDat);
		return 1;
	}

	return 0;
}

void MarkGameAvScanned(UINT32 nDrv)
{
	if (GameAvScanned && nDrv < nBurnDrvCount) {
		GameAvScanned[nDrv] = 1;
	}
}

static INT32 LoadGameAvb()
{
	RomDatEntry* pCache = NULL;
	UINT32 nCacheCount = 0;
	UINT32 nCacheAlloc = 0;

	if (!AllocScanArrays()) {
		return 0;
	}

	TCHAR szRomDat[MAX_PATH];
	FILE* h;

	CreateRomDatName(szRomDat);

	if ((h = _tfopen(szRomDat, _T("rt"))) != NULL) {
		char szLine[512];
		if (fgets(szLine, sizeof(szLine), h) && strncmp(szLine, ROMDAT_HEADER, strlen(ROMDAT_HEADER)) == 0) {
			while (fgets(szLine, sizeof(szLine), h)) {
				RomDatEntry e;
				char cStatus;
				memset(&e, 0, sizeof(e));
				if (sscanf(szLine, "%63s %c", e.szName, &cStatus) != 2 || !CharToStatus(cStatus, &e.nStatus)) {
					continue;
				}
				if (nCacheCount == nCacheAlloc) {
					UINT32 nNewAlloc = nCacheAlloc ? nCacheAlloc * 2 : 4096;
					RomDatEntry* pNew = (RomDatEntry*)realloc(pCache, nNewAlloc * sizeof(RomDatEntry));
					if (pNew == NULL) break;
					pCache = pNew;
					nCacheAlloc = nNewAlloc;
				}
				pCache[nCacheCount++] = e;
			}
		}
		fclose(h);
	}

	if (nCacheCount > 1) {
		qsort(pCache, nCacheCount, sizeof(RomDatEntry), RomDatEntryCmp);
	}

	nScanCount = 0;
	UINT32 nOldDrvSel = nBurnDrvActive;
	for (UINT32 i = 0; i < nBurnDrvCount; i++) {
		nBurnDrvActive = i;
		RomDatEntry* pFound = NULL;
		if (nCacheCount) {
			RomDatEntry key;
			memset(&key, 0, sizeof(key));
			strncpy(key.szName, BurnDrvGetTextA(DRV_NAME), sizeof(key.szName) - 1);
			pFound = (RomDatEntry*)bsearch(&key, pCache, nCacheCount, sizeof(RomDatEntry), RomDatEntryCmp);
		}
		if (pFound) {
			gameAv[i] = pFound->nStatus;
			GameAvScanned[i] = 1;
		} else {
			gameAv[i] = 0;
			ScanList[nScanCount++] = i;
		}
	}
	nBurnDrvActive = nOldDrvSel;

	if (pCache) {
		free(pCache);
	}

	avOk = (nScanCount == 0);

	return (INT32)nScanCount;
}

static void QuitRomsScan(bool bScanRunning)
{
	if (bScanRunning) {
		BzipClose();
		BzipScanEnd();
	}

	nBurnDrvActive = nOldSelect;
	nOldSelect = 0;
	bRescanRoms  = false;
	nScanCount = 0;
	nScanPos   = 0;

	WriteGameAvb();
}

static bool ScanSlice()
{
	QElapsedTimer Clock;
	Clock.start();

	while (nScanPos < nScanCount && Clock.elapsed() < SCAN_SLICE_MS) {
		UINT32 z = ScanList[nScanPos++];
		nBurnDrvActive = z;
		switch (BzipOpen(1))	{
			case 0:
				gameAv[z] = 3;
				break;
			case 2:
				gameAv[z] = 1;
				break;
			case 1:
				gameAv[z] = 0;
		}
		GameAvScanned[z] = 1;
		BzipClose();
	}

	nBurnDrvActive = nOldSelect;

	return nScanPos >= nScanCount;
}

static void RunScanDialog(QWidget* pParent)
{
	nOldSelect = nBurnDrvActive;
	avOk = false;
	nScanPos = 0;

	BzipScanBegin();

	QProgressDialog Progress(QStringLiteral("Scanning ROMs..."), QStringLiteral("Cancel"), 0, (int)nScanCount, pParent);
	Progress.setWindowTitle(QStringLiteral(APP_TITLE));
	Progress.setWindowModality(Qt::ApplicationModal);
	Progress.setMinimumDuration(0);
	Progress.setAutoClose(false);
	Progress.setAutoReset(false);
	Progress.setValue(0);
	if (pParent == NULL) {
		ScrnPrepareDialog(&Progress);
		if (Progress.windowHandle() && ScrnGetWindow()) {
			Progress.windowHandle()->setTransientParent(ScrnGetTopWindow());
		}
	}

	QTimer Timer;
	QEventLoop Loop;
	QObject::connect(&Timer, &QTimer::timeout, [&] {
		const bool bDone = ScanSlice();
		Progress.setValue((int)nScanPos);
		if (bDone) {
			avOk = true;
			Timer.stop();
			Loop.quit();
		}
	});
	QObject::connect(&Progress, &QProgressDialog::canceled, [&] {
		Timer.stop();
		Loop.quit();
	});
	Timer.start(0);
	Progress.show();
	Loop.exec();

	QuitRomsScan(true);
}

INT32 CreateROMInfo(QWidget* pParent)
{
	SubDirThreadExit();
	bool bStarting = false;
	if (gameAv == NULL) {
		gameAv = (char*)malloc(nBurnDrvCount);
		memset(gameAv, 0, nBurnDrvCount);
		bStarting = true;
	}

	if (gameAv) {
		INT32 nNeedScan = LoadGameAvb();

		if (bRescanRoms && ScanList != NULL) {
			for (UINT32 i = 0; i < nBurnDrvCount; i++) {
				ScanList[i] = i;
			}
			nScanCount = nBurnDrvCount;
			memset(gameAv, 0, nBurnDrvCount);
			memset(GameAvScanned, 0, nBurnDrvCount);
			avOk = false;
			nNeedScan = nBurnDrvCount;
		}

		if (nNeedScan > 0 && ((bStarting && bSkipStartupCheck == false) || bRescanRoms)) {
			RunScanDialog(pParent);
		}
		bRescanRoms = false;
	}

	return 1;
}

void FreeROMInfo()
{
	if (gameAv) {
		free(gameAv);
		gameAv = NULL;
	}
	FreeScanArrays();
}
