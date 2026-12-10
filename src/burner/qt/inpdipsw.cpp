#include <QDialog>
#include <QTreeWidget>
#include <QHeaderView>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QBoxLayout>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"

static INT32 nDIPOffset = 0;

static void InpDIPSWGetOffset()
{
	BurnDIPInfo bdi;

	nDIPOffset = 0;
	for (INT32 i = 0; BurnDrvGetDIPInfo(&bdi, i) == 0; i++) {
		if (bdi.nFlags == 0xF0) {
			nDIPOffset = bdi.nInput;
			break;
		}
	}
}

void InpDIPSWResetDIPs()
{
	INT32 i = 0;
	BurnDIPInfo bdi;
	struct GameInp* pgi;

	InpDIPSWGetOffset();

	while (BurnDrvGetDIPInfo(&bdi, i) == 0) {
		if (bdi.nFlags == 0xFF) {
			pgi = GameInp + bdi.nInput + nDIPOffset;
			pgi->Input.Constant.nConst = (pgi->Input.Constant.nConst & ~bdi.nMask) | (bdi.nSetting & bdi.nMask);
		}
		i++;
	}
}


static UINT8 nPrevDIPSettings[8];
static UINT32 nDIPGroup;

static bool CheckSetting(INT32 i)
{
	BurnDIPInfo bdi;
	BurnDrvGetDIPInfo(&bdi, i);
	struct GameInp* pgi = GameInp + bdi.nInput + nDIPOffset;

	if ((pgi->Input.Constant.nConst & bdi.nMask) == bdi.nSetting) {
		UINT8 nFlags = bdi.nFlags;
		if ((nFlags & 0x0F) <= 1) {
			return true;
		} else {
			for (INT32 j = 1; j < (nFlags & 0x0F); j++) {
				BurnDrvGetDIPInfo(&bdi, i + j);
				pgi = GameInp + bdi.nInput + nDIPOffset;
				if (nFlags & 0x80) {
					if ((pgi->Input.Constant.nConst & bdi.nMask) == bdi.nSetting) {
						return false;
					}
				} else {
					if ((pgi->Input.Constant.nConst & bdi.nMask) != bdi.nSetting) {
						return false;
					}
				}
			}
			return true;
		}
	}
	return false;
}

namespace {

class DIPSWDialog : public QDialog
{
public:
	QTreeWidget* pList = NULL;
	QComboBox* pValue = NULL;
	bool bOK = false;

	DIPSWDialog() : QDialog(NULL)
	{
		setWindowTitle(QStringLiteral("Edit DIPswitch settings"));

		QLabel* pHint = new QLabel(QStringLiteral("Select a setting to change it."), this);
		pHint->setAlignment(Qt::AlignCenter);

		pList = new QTreeWidget(this);
		pList->setColumnCount(2);
		pList->setHeaderLabels({ QStringLiteral("DIPSwitch group"), QStringLiteral("Setting") });
		pList->setRootIsDecorated(false);
		pList->setUniformRowHeights(true);
		pList->setAllColumnsShowFocus(true);
		pList->setSelectionMode(QAbstractItemView::SingleSelection);
		pList->header()->setSectionsMovable(false);

		pValue = new QComboBox(this);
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

		InpDIPSWGetOffset();
		ListMake();
		BurnDIPInfo bdi;
		for (INT32 i = 0, j = 0; BurnDrvGetDIPInfo(&bdi, i) == 0; i++) {
			if (bdi.nInput >= 0 && bdi.nFlags == 0xFF && j < 8) {
				struct GameInp* pgi = GameInp + bdi.nInput + nDIPOffset;
				nPrevDIPSettings[j] = pgi->Input.Constant.nConst;
				j++;
			}
		}

		pList->resizeColumnToContents(0);
		pList->setColumnWidth(0, pList->columnWidth(0) + 24);
		resize(640, 520);

		connect(pList, &QTreeWidget::itemSelectionChanged, this, [this] { Select(); });
		connect(pValue, QOverload<int>::of(&QComboBox::activated), this, [this](int nSel) { ValueChanged(nSel); });
		connect(pDefaults, &QPushButton::clicked, this, [this] {
			InpDIPSWResetDIPs();
			ListMake();
			pValue->clear();
		});
		connect(pOk, &QPushButton::clicked, this, [this] { bOK = true; accept(); });
		connect(pCancel, &QPushButton::clicked, this, [this] { reject(); });
	}

	void ListMake()
	{
		const QSignalBlocker Block(pList);
		pList->clear();

		BurnDIPInfo bdi;
		UINT32 i = 0, k = 0;
		const char* pDIPGroup = NULL;
		while (BurnDrvGetDIPInfo(&bdi, i) == 0) {
			if ((bdi.nFlags & 0xF0) == 0xF0) {
				if (bdi.nFlags == 0xFE || bdi.nFlags == 0xFD) {
					pDIPGroup = bdi.szText;
					k = i;
				}
				i++;
			} else {
				if (CheckSetting(i)) {
					QTreeWidgetItem* pItem = new QTreeWidgetItem(pList);
					pItem->setText(0, QString::fromUtf8(pDIPGroup ? pDIPGroup : ""));
					pItem->setText(1, QString::fromUtf8(bdi.szText ? bdi.szText : ""));
					pItem->setData(0, Qt::UserRole, (uint)k);
					BurnDIPInfo bdiGroup;
					BurnDrvGetDIPInfo(&bdiGroup, k);
					if (bdiGroup.nFlags == 0xFD) {
						pItem->setBackground(0, QColor(0xFF, 0xDF, 0xBB));
						pItem->setBackground(1, QColor(0xFF, 0xDF, 0xBB));
						pItem->setForeground(0, QColor(Qt::black));
						pItem->setForeground(1, QColor(Qt::black));
					}
				}
				i += (bdi.nFlags & 0x0F);
			}
		}
	}

	void Select()
	{
		const QSignalBlocker Block(pValue);
		pValue->clear();

		QList<QTreeWidgetItem*> Sel = pList->selectedItems();
		if (Sel.isEmpty()) {
			return;
		}
		nDIPGroup = Sel.first()->data(0, Qt::UserRole).toUInt();

		BurnDIPInfo bdiGroup;
		BurnDrvGetDIPInfo(&bdiGroup, nDIPGroup);

		INT32 nCurrentSetting = 0;
		for (INT32 i = 0, j = 0; i < bdiGroup.nSetting; i++) {
			BurnDIPInfo bdi;

			do {
				BurnDrvGetDIPInfo(&bdi, nDIPGroup + 1 + j++);
			} while (bdi.nFlags == 0);

			if (bdiGroup.szText) {
				pValue->addItem(QString::fromUtf8(bdiGroup.szText) + QStringLiteral(": ") + QString::fromUtf8(bdi.szText ? bdi.szText : ""));
			} else {
				pValue->addItem(QString::fromUtf8(bdi.szText ? bdi.szText : ""));
			}

			if (CheckSetting(nDIPGroup + j)) {
				nCurrentSetting = i;
			}
		}
		pValue->setCurrentIndex(nCurrentSetting);
	}

	void ValueChanged(INT32 nSel)
	{
		if (nSel < 0) {
			return;
		}
		BurnDIPInfo bdi = {0, 0, 0, 0, NULL};
		struct GameInp* pgi;
		INT32 j = 0;
		for (INT32 i = 0; i <= nSel; i++) {
			do {
				BurnDrvGetDIPInfo(&bdi, nDIPGroup + 1 + j++);
			} while (bdi.nFlags == 0);
		}
		pgi = GameInp + bdi.nInput + nDIPOffset;
		pgi->Input.Constant.nConst = (pgi->Input.Constant.nConst & ~bdi.nMask) | (bdi.nSetting & bdi.nMask);
		if (bdi.nFlags & 0x40) {
			while (BurnDrvGetDIPInfo(&bdi, nDIPGroup + 1 + j++) == 0) {
				if (bdi.nFlags == 0) {
					pgi = GameInp + bdi.nInput + nDIPOffset;
					pgi->Input.Constant.nConst = (pgi->Input.Constant.nConst & ~bdi.nMask) | (bdi.nSetting & bdi.nMask);
				} else {
					break;
				}
			}
		}

		const UINT32 nGroup = nDIPGroup;
		ListMake();
		for (INT32 r = 0; r < pList->topLevelItemCount(); r++) {
			if (pList->topLevelItem(r)->data(0, Qt::UserRole).toUInt() == nGroup) {
				const QSignalBlocker Block(pList);
				pList->setCurrentItem(pList->topLevelItem(r));
				break;
			}
		}
	}

	void RestoreIfCancelled()
	{
		if (!bOK) {
			INT32 i = 0, j = 0;
			BurnDIPInfo bdi;
			struct GameInp* pgi;
			while (BurnDrvGetDIPInfo(&bdi, i) == 0) {
				if (bdi.nInput >= 0 && bdi.nFlags == 0xFF && j < 8) {
					pgi = GameInp + bdi.nInput + nDIPOffset;
					pgi->Input.Constant.nConst = nPrevDIPSettings[j];
					j++;
				}
				i++;
			}
		}
	}
};

}

bool bInpDIPSWDlgOpen = false;

INT32 InpDIPSWCreate()
{
	if (bDrvOkay == 0) {
		return 1;
	}

	DIPSWDialog Dlg;
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
	if (!kNetGame && bAutoPause) {
		bRunPause = 1;
		PausedRedraw();
	}
	bInpDIPSWDlgOpen = true;
	Dlg.exec();
	bInpDIPSWDlgOpen = false;

	Dlg.RestoreIfCancelled();
	if (!bAltPause && bRunPause) {
		bRunPause = 0;
	}
	GameInpCheckMouse();
	return 0;
}
