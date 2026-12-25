#include <QDialog>
#include <QTreeWidget>
#include <QHeaderView>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QBoxLayout>
#include <QMessageBox>
#include <QMouseEvent>
#include <QScrollBar>
#include <QWindow>
#include <QToolTip>
#include <QHelpEvent>
#include <QMoveEvent>
#include <functional>
#include <vector>

#include "burner.h"
#include "scrn_qt.h"

namespace {

QString FromA(const char* s)
{
	return QString::fromUtf8(s ? s : "");
}

CheatInfo* CheatAt(INT32 nIndex)
{
	CheatInfo* pCurrentCheat = pCheatInfo;
	for (INT32 i = 0; pCurrentCheat && i < nIndex; i++) {
		pCurrentCheat = pCurrentCheat->pNext;
	}
	return pCurrentCheat;
}

QString CheatComment(INT32 nItem)
{
	CheatInfo* pCheat = (nItem >= 0) ? CheatAt(nItem) : NULL;
	if (pCheat == NULL || pCheat->pszComment == NULL || pCheat->pszComment[0] == 0) {
		return QString();
	}
	return FromA(pCheat->pszComment);
}

QString CheatTipHtml(const QString& szText)
{
	return QStringLiteral("<qt>") + szText.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")) + QStringLiteral("</qt>");
}

class CheatValueCombo : public QComboBox
{
public:
	std::function<void()> OnPopup;

	explicit CheatValueCombo(QWidget* pParent) : QComboBox(pParent) {}

	void showPopup() override
	{
		if (OnPopup) {
			OnPopup();
		}
		QComboBox::showPopup();
	}
};

class CheatDialog : public QDialog
{
public:
	QTreeWidget* pList = NULL;
	CheatValueCombo* pValue = NULL;
	QLabel* pTip = NULL;
	INT32 nTipItem = -1;
	bool bListMaking = false;
	std::vector<INT32> PrevCheatSettings;
	INT32 nCurrentCheat = -1;
	bool bOK = false;

	CheatDialog() : QDialog(NULL)
	{
		setWindowTitle(QStringLiteral("Edit cheat settings"));

		QLabel* pHint = new QLabel(QStringLiteral("Select a cheat to change it."), this);
		pHint->setAlignment(Qt::AlignCenter);

		pList = new QTreeWidget(this);
		pList->setColumnCount(2);
		pList->setHeaderLabels({ QStringLiteral("Cheat name"), QStringLiteral("Status") });
		pList->setRootIsDecorated(false);
		pList->setUniformRowHeights(true);
		pList->setAllColumnsShowFocus(true);
		pList->setSelectionMode(QAbstractItemView::SingleSelection);
		pList->header()->setSectionsMovable(false);
		pList->header()->setStretchLastSection(false);
		pList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
		pList->setColumnWidth(1, 220);
		pList->viewport()->installEventFilter(this);

		pValue = new CheatValueCombo(this);
		pValue->OnPopup = [this] { TipHide(); };

		pTip = new QLabel(this, Qt::ToolTip | Qt::WindowTransparentForInput);
		pTip->setForegroundRole(QPalette::ToolTipText);
		pTip->setBackgroundRole(QPalette::ToolTipBase);
		pTip->setAutoFillBackground(true);
		pTip->setFrameStyle(QFrame::Box | QFrame::Plain);
		pTip->setTextFormat(Qt::RichText);
		pTip->setWordWrap(true);
		pTip->setMargin(6);
		pTip->setMaximumWidth(360);
		pTip->hide();
		QPushButton* pDefaults = new QPushButton(QStringLiteral("Defaults"), this);
		QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), this);
		QPushButton* pOk = new QPushButton(QStringLiteral("OK"), this);
		pDefaults->setAutoDefault(false);
		pCancel->setAutoDefault(false);
		pOk->setDefault(true);

		QHBoxLayout* pValueRow = new QHBoxLayout();
		pValueRow->addWidget(pValue, 1);
		pValueRow->addWidget(pDefaults);
		QHBoxLayout* pButtons = new QHBoxLayout();
		pButtons->addStretch(1);
		pButtons->addWidget(pCancel);
		pButtons->addWidget(pOk);
		QVBoxLayout* pLayout = new QVBoxLayout(this);
		pLayout->addWidget(pHint);
		pLayout->addWidget(pList, 1);
		pLayout->addLayout(pValueRow);
		pLayout->addLayout(pButtons);

		ListMake();
		for (CheatInfo* p = pCheatInfo; p; p = p->pNext) {
			PrevCheatSettings.push_back(p->nCurrent);
		}

		resize(640, 560);

		connect(pList, &QTreeWidget::itemSelectionChanged, this, [this] { Select(); });
		connect(pList->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
			if (!bListMaking) {
				TipHide();
			}
		});
		connect(pValue, QOverload<int>::of(&QComboBox::activated), this, [this](int nSel) {
			if (nCurrentCheat >= 0 && nSel >= 0) {
				CheatEnable(nCurrentCheat, nSel);
				ListMake();
			}
		});
		connect(pDefaults, &QPushButton::clicked, this, [this] {
			INT32 i = 0;
			for (CheatInfo* p = pCheatInfo; p; p = p->pNext, i++) {
				CheatEnable(i, -1);
			}
			ListMake();
			pValue->clear();
		});
		connect(pOk, &QPushButton::clicked, this, [this] { bOK = true; accept(); });
		connect(pCancel, &QPushButton::clicked, this, [this] { reject(); });
	}

	void TipHide()
	{
		pTip->hide();
		nTipItem = -1;
	}

	void TipShow(INT32 nItem)
	{
		const QString szComment = CheatComment(nItem);
		QTreeWidgetItem* pItem = (nItem >= 0) ? pList->topLevelItem(nItem) : NULL;
		if (szComment.isEmpty() || pItem == NULL) {
			TipHide();
			return;
		}

		const QRect Item = pList->visualItemRect(pItem);
		const QRect View = pList->viewport()->rect();
		if (Item.isEmpty() || Item.bottom() <= View.top() || Item.top() >= View.bottom()) {
			TipHide();
			return;
		}

		const QString szTitle = FromA(CheatAt(nItem)->szCheatName).left(99);
		pTip->setText(QStringLiteral("<qt><b>") + szTitle.toHtmlEscaped() + QStringLiteral("</b><br>") + szComment.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")) + QStringLiteral("</qt>"));
		pTip->adjustSize();
		pTip->move(pList->viewport()->mapToGlobal(QPoint(Item.left() + 24, Item.bottom() - 2)));
		pTip->show();
		pTip->raise();

		nTipItem = nItem;
	}

	void moveEvent(QMoveEvent* pEvent) override
	{
		TipHide();
		QDialog::moveEvent(pEvent);
	}

	void changeEvent(QEvent* pEvent) override
	{
		if (pEvent->type() == QEvent::ActivationChange && !isActiveWindow()) {
			TipHide();
		}
		QDialog::changeEvent(pEvent);
	}

	void hideEvent(QHideEvent* pEvent) override
	{
		TipHide();
		QDialog::hideEvent(pEvent);
	}

	void ListMake()
	{
		const QSignalBlocker Block(pList);
		bListMaking = true;
		const INT32 nSel = pList->currentItem() ? pList->indexOfTopLevelItem(pList->currentItem()) : -1;
		const INT32 nScroll = pList->verticalScrollBar() ? pList->verticalScrollBar()->value() : 0;

		pList->clear();
		for (CheatInfo* p = pCheatInfo; p; p = p->pNext) {
			QTreeWidgetItem* pItem = new QTreeWidgetItem(pList);
			pItem->setText(0, FromA(p->szCheatName));
			if (p->pOption[p->nCurrent] != NULL) {
				pItem->setText(1, FromA(p->pOption[p->nCurrent]->szOptionName));
			}
			if (p->szCheatName[0] && p->pOption[0] == NULL) {
				pItem->setBackground(0, QColor(0x00, 0xFF, 0x00));
				pItem->setBackground(1, QColor(0x00, 0xFF, 0x00));
				pItem->setForeground(0, QColor(Qt::black));
				pItem->setForeground(1, QColor(Qt::black));
			}
		}

		if (nSel >= 0 && nSel < pList->topLevelItemCount()) {
			pList->setCurrentItem(pList->topLevelItem(nSel));
		}
		if (pList->verticalScrollBar()) {
			pList->verticalScrollBar()->setValue(nScroll);
		}
		bListMaking = false;

		if (nTipItem >= 0) {
			TipShow(nTipItem);
		}
	}

	void Select()
	{
		const QSignalBlocker Block(pValue);
		pValue->clear();

		QTreeWidgetItem* pItem = pList->currentItem();
		if (pItem == NULL || !pItem->isSelected()) {
			nCurrentCheat = -1;
			TipHide();
			return;
		}
		nCurrentCheat = pList->indexOfTopLevelItem(pItem);
		CheatInfo* pCurrentCheat = CheatAt(nCurrentCheat);
		if (pCurrentCheat == NULL) {
			return;
		}
		for (INT32 i = 0; pCurrentCheat->pOption[i]; i++) {
			pValue->addItem(FromA(pCurrentCheat->szCheatName) + QStringLiteral(": ") + FromA(pCurrentCheat->pOption[i]->szOptionName));
		}
		pValue->setCurrentIndex(pCurrentCheat->nCurrent);

		TipShow(nCurrentCheat);
	}

	bool eventFilter(QObject* pObj, QEvent* pEvent) override
	{
		if (pObj == pList->viewport() && pEvent->type() == QEvent::ToolTip) {
			QHelpEvent* pHelp = static_cast<QHelpEvent*>(pEvent);
			QTreeWidgetItem* pItem = pList->itemAt(pHelp->pos());
			const INT32 nItem = pItem ? pList->indexOfTopLevelItem(pItem) : -1;
			const QString szComment = (nItem != nTipItem) ? CheatComment(nItem) : QString();
			if (szComment.isEmpty()) {
				QToolTip::hideText();
			} else {
				QToolTip::showText(pHelp->globalPos(), CheatTipHtml(szComment), pList->viewport(), pList->visualItemRect(pItem), 30000);
			}
			return true;
		}
		if (pObj == pList->viewport() && pEvent->type() == QEvent::MouseButtonDblClick) {
			QMouseEvent* pMouse = static_cast<QMouseEvent*>(pEvent);
			QTreeWidgetItem* pItem = pList->itemAt(pMouse->position().toPoint());
			if (pItem) {
				pList->setCurrentItem(pItem);
				INT32 nSel = pValue->currentIndex();
				const INT32 nCount = pValue->count();
				if (nSel >= 0 && nCount > 1 && nCurrentCheat >= 0) {
					if (pMouse->button() == Qt::RightButton) {
						if (--nSel < 0) nSel = nCount - 1;
					} else {
						if (++nSel >= nCount) nSel = 0;
					}
					pValue->setCurrentIndex(nSel);
					CheatEnable(nCurrentCheat, nSel);
					ListMake();
				}
			}
			return true;
		}
		return QDialog::eventFilter(pObj, pEvent);
	}

	void RestoreIfCancelled()
	{
		if (!bOK) {
			INT32 i = 0;
			for (CheatInfo* p = pCheatInfo; p && i < (INT32)PrevCheatSettings.size(); p = p->pNext, i++) {
				CheatEnable(i, PrevCheatSettings[i]);
			}
		}
	}
};

bool bCheatSearchActive = false;
UINT32 nCheatSearchDrv = ~0U;

void CheatSearchReport(UINT32 nValues)
{
	TCHAR szText[256];
	_stprintf(szText, _T("%i Addresses Matched"), nValues);
	VidSNewShortMsg(szText);
	bprintf(PRINT_NORMAL, _T("*** Cheat search: %s\n"), szText);

	if (nValues <= CHEATSEARCH_SHOWRESULTS) {
		QString szList = QString::fromUtf8(szText);
		for (UINT32 i = 0; i < nValues; i++) {
			_stprintf(szText, _T("Address %08X Value %02X"), CheatSearchShowResultAddresses[i], CheatSearchShowResultValues[i]);
			bprintf(PRINT_NORMAL, _T("    %s\n"), szText);
			szList += QStringLiteral("\n") + QString::fromUtf8(szText);
		}
		if (nValues > 0) {
			QMessageBox::information(NULL, QStringLiteral(APP_TITLE " - Cheat search"), szList);
		}
	}
	PausedRedraw();
}

}

bool bInpCheatDlgOpen = false;

INT32 InpCheatCreate()
{
	if (bDrvOkay == 0) {
		return 1;
	}

	CheatDialog Dlg;
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
	if (!kNetGame && bAutoPause) {
		bRunPause = 1;
		PausedRedraw();
	}
	bInpCheatDlgOpen = true;
	Dlg.exec();
	bInpCheatDlgOpen = false;

	Dlg.RestoreIfCancelled();
	if (!bAltPause && bRunPause) {
		bRunPause = 0;
	}
	GameInpCheckMouse();
	return 0;
}

bool CheatSearchActive()
{
	if (bCheatSearchActive && (!bDrvOkay || nBurnDrvActive != nCheatSearchDrv)) {
		bCheatSearchActive = false;
		CheatSearchExit();
	}
	return bCheatSearchActive;
}

void CheatSearchMenuStart()
{
	if (!bDrvOkay) return;
	if (CheatSearchStart() == 0) {
		bCheatSearchActive = true;
		nCheatSearchDrv = nBurnDrvActive;
		VidSNewShortMsg(_T("New cheat search started"));
		bprintf(PRINT_NORMAL, _T("*** Cheat search: new cheat search started\n"));
		PausedRedraw();
	}
}

void CheatSearchMenuCompare(INT32 nType)
{
	if (!CheatSearchActive()) return;
	UINT32 nValues = 0;
	switch (nType) {
		case 0: nValues = CheatSearchValueNoChange();	break;
		case 1: nValues = CheatSearchValueChange();		break;
		case 2: nValues = CheatSearchValueDecreased();	break;
		case 3: nValues = CheatSearchValueIncreased();	break;
	}
	CheatSearchReport(nValues);
}

void CheatSearchMenuDump()
{
	if (!CheatSearchActive()) return;
	CheatSearchDumptoFile();
	VidSNewShortMsg(_T("Dumped to cheatsearchdump.txt"));
}

void CheatSearchMenuExit()
{
	if (!CheatSearchActive()) return;
	CheatSearchExit();
	bCheatSearchActive = false;
	VidSNewShortMsg(_T("Cheat search exited"));
	PausedRedraw();
}
