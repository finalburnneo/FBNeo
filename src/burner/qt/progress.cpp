#include <QDialog>
#include <QLabel>
#include <QProgressBar>
#include <QBoxLayout>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"

static QDialog* pProgressDlg = NULL;
static QProgressBar* pProgressBar = NULL;
static QLabel* pLabelB2 = NULL;
static QElapsedTimer ProgressTimer;

int nProgressPosBurn, nProgressPosBurner;
int nProgressMin, nProgressMax;

static void ProgressRefresh(bool bForce)
{
	if (pProgressDlg && (bForce || !ProgressTimer.isValid() || ProgressTimer.elapsed() >= 30)) {
		ProgressTimer.restart();
		QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
	}
}

static void ProgressText(const TCHAR* pszText)
{
	if (pszText) {
		pLabelB2->setText(QString::fromUtf8(pszText));
		if (ScrnGetTopWindow()) ScrnGetTopWindow()->setTitle(QString::fromUtf8(pszText));
	}
}


static int ProgressSetRangeBurn(double dProgressRange)
{
	if (pProgressDlg == NULL) {
		return 1;
	}

	nProgressMin = -(int)((double)nProgressMax * dProgressRange);
	pProgressBar->setRange(nProgressMin, nProgressMax);

	return 0;
}

static int ProgressUpdateBurn(double dProgress, const TCHAR* pszText, bool bAbs)
{
	if (pProgressDlg == NULL) {
		return 1;
	}

	ProgressText(pszText);

	if (bAbs) {
		nProgressPosBurn = (int)((double)(-nProgressMin) * dProgress);
		if (nProgressPosBurn > -nProgressMin) {
			nProgressPosBurn = -nProgressMin;
		}
		pProgressBar->setValue(nProgressMin + nProgressPosBurn + nProgressPosBurner);
	} else {
		if (dProgress) {
			nProgressPosBurn += (int)((double)(-nProgressMin) * dProgress);
			if (nProgressPosBurn > -nProgressMin) {
				nProgressPosBurn = -nProgressMin;
			}
			pProgressBar->setValue(nProgressMin + nProgressPosBurn + nProgressPosBurner);
		}
	}

	ProgressRefresh(false);
	return 0;
}


int ProgressUpdateBurner(double dProgress, const TCHAR* pszText, bool bAbs)
{
	if (pProgressDlg == NULL) {
		return 1;
	}

	ProgressText(pszText);

	if (bAbs) {
		nProgressPosBurner = (int)((double)nProgressMax * dProgress);
		if (nProgressPosBurner > nProgressMax) {
			nProgressPosBurner = nProgressMax;
		}
		pProgressBar->setValue(nProgressMin + nProgressPosBurn + nProgressPosBurner);
	} else {
		if (dProgress) {
			if (nProgressPosBurner > nProgressMax) {
				nProgressPosBurner = nProgressMax;
			}
			nProgressPosBurner += (int)((double)nProgressMax * dProgress);
			pProgressBar->setValue(nProgressMin + nProgressPosBurn + nProgressPosBurner);
		}
	}

	ProgressRefresh(false);
	return 0;
}


int ProgressCreate()
{
	if (pProgressDlg) {
		return 1;
	}

	nProgressMin = 0;
	nProgressMax = 1 << 30;
	nProgressPosBurn = 0;
	nProgressPosBurner = 0;

	BurnExtProgressRangeCallback = ProgressSetRangeBurn;
	BurnExtProgressUpdateCallback = ProgressUpdateBurn;

	pProgressDlg = new QDialog(NULL, Qt::Tool | Qt::FramelessWindowHint);
	pProgressDlg->setWindowTitle(QStringLiteral(APP_TITLE));
	pProgressDlg->setAttribute(Qt::WA_ShowWithoutActivating);
	ScrnPrepareDialog(pProgressDlg);
	if (pProgressDlg->windowHandle() && ScrnGetWindow()) {
		pProgressDlg->windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
	QFrame* pFrame = new QFrame(pProgressDlg);
	pFrame->setFrameStyle(QFrame::Panel | QFrame::Raised);
	pProgressBar = new QProgressBar(pFrame);
	pProgressBar->setRange(nProgressMin, nProgressMax);
	pProgressBar->setValue(nProgressMin);
	pProgressBar->setTextVisible(false);
	TCHAR szText[128] = _T("");
	_stprintf(szText, FBALoadStringEx(hAppInst, IDS_PROGRESS_LOADING, true), BurnDrvGetText(DRV_NAME));
	QLabel* pLabelB1 = new QLabel(QString::fromUtf8(szText), pFrame);
	pLabelB2 = new QLabel(pFrame);
	QVBoxLayout* pInner = new QVBoxLayout(pFrame);
	pInner->addWidget(pProgressBar);
	pInner->addWidget(pLabelB1);
	pInner->addWidget(pLabelB2);
	QVBoxLayout* pLayout = new QVBoxLayout(pProgressDlg);
	pLayout->setContentsMargins(0, 0, 0, 0);
	pLayout->addWidget(pFrame);
	pProgressDlg->setMinimumWidth(420);
	pProgressDlg->show();

	ProgressTimer.invalidate();
	ProgressRefresh(true);

	return 0;
}

int ProgressDestroy()
{
	if (pProgressDlg) {
		BurnExtProgressRangeCallback = NULL;
		BurnExtProgressUpdateCallback = NULL;

		pProgressDlg->hide();
		delete pProgressDlg;
		pProgressDlg = NULL;
		pProgressBar = NULL;
		pLabelB2 = NULL;
	}

	return 0;
}
