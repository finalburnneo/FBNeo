#include <QApplication>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QDialog>
#include <QTreeWidget>
#include <QHeaderView>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QCheckBox>
#include <QSlider>
#include <QBoxLayout>
#include <QGridLayout>
#include <QKeyEvent>
#include <QMessageBox>
#include <QDir>
#include <QWindow>
#include <QIntValidator>
#include <vector>

#include "burner.h"
#include "scrn_qt.h"
#include "inp_qt.h"

UINT32 nInpsInput = 0;
UINT32 nInpcInput = 0;

INT32 bClearInputIgnoreCheckboxMessage = 0;

namespace {

class InpdDialog;
class InpsDialog;
class InpcDialog;

InpdDialog* pInpd = NULL;
InpsDialog* pInps = NULL;
InpcDialog* pInpc = NULL;

class InputDialogKeyFilter : public QObject
{
public:
	bool eventFilter(QObject* pObj, QEvent* pEvent) override;
};
InputDialogKeyFilter KeyFilter;
bool bKeyFilterInstalled = false;

void KeyFilterUpdate()
{
	const bool bWant = (pInpd != NULL || pInps != NULL);
	if (bWant && !bKeyFilterInstalled) {
		qApp->installEventFilter(&KeyFilter);
		bKeyFilterInstalled = true;
	} else if (!bWant && bKeyFilterInstalled) {
		qApp->removeEventFilter(&KeyFilter);
		bKeyFilterInstalled = false;
		QtInputReleaseAll();
	}
}

void SetTransientForGame(QDialog* pDlg)
{
	ScrnPrepareDialog(pDlg);
	if (pDlg->windowHandle() && ScrnGetWindow() && pDlg->parentWidget() == NULL) {
		pDlg->windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
}

QString FromA(const char* s)
{
	return QString::fromUtf8(s ? s : "");
}


class InpdDialog : public QDialog
{
public:
	QTreeWidget* pList = NULL;
	QComboBox* pGi = NULL;
	QComboBox* pPci = NULL;
	QComboBox* pAnalog = NULL;
	QPushButton* pDefault = NULL;
	QPushButton* pUse = NULL;
	QSlider* pSlider = NULL;
	QLineEdit* pAnEdit = NULL;

	std::vector<UINT32> RowInput;
	std::vector<INT32> InputRow;
	std::vector<UINT16> LastVal;
	INT32 bLastValDefined = 0;
	INT32 bInittingCheckboxes = 0;
	bool bShutdown = false;

	InpdDialog() : QDialog(NULL)
	{
		setWindowTitle(QStringLiteral("Map Game Inputs"));
		setModal(false);

		QLabel* pHint = new QLabel(QStringLiteral("Double-click an input to change its mapping, Check the macro to auto-fire"), this);
		pHint->setAlignment(Qt::AlignCenter);
		pHint->setWordWrap(true);

		pList = new QTreeWidget(this);
		pList->setColumnCount(3);
		pList->setHeaderLabels({ QStringLiteral("Game input"), QStringLiteral("Mapped to"), QStringLiteral("State") });
		pList->setRootIsDecorated(false);
		pList->setUniformRowHeights(true);
		pList->setAllColumnsShowFocus(true);
		pList->setSelectionMode(QAbstractItemView::ExtendedSelection);
		pList->header()->setSectionsMovable(false);
		pList->header()->setStretchLastSection(false);
		pList->header()->setSectionResizeMode(1, QHeaderView::Stretch);

		QLabel* pPresetHint = new QLabel(QStringLiteral("Make selection in all three drop-down boxes, click apropriate button"), this);
		pPresetHint->setAlignment(Qt::AlignCenter);
		pGi = new QComboBox(this);
		pPci = new QComboBox(this);
		pAnalog = new QComboBox(this);
		QPushButton* pSavePreset = new QPushButton(QStringLiteral("Save preset"), this);
		pDefault = new QPushButton(QStringLiteral("Make default"), this);
		pUse = new QPushButton(QStringLiteral("Use preset"), this);

		pSlider = new QSlider(Qt::Horizontal, this);
		pAnEdit = new QLineEdit(this);
		pAnEdit->setMaximumWidth(60);
		QPushButton* pDetect = new QPushButton(QStringLiteral("Re-Detect Controllers"), this);
		pDetect->setToolTip(QStringLiteral("Re-Detect Controllers"));
		QPushButton* pOk = new QPushButton(QStringLiteral("OK"), this);

		for (QPushButton* p : { pSavePreset, pDefault, pUse, pDetect, pOk }) {
			p->setAutoDefault(false);
			p->setDefault(false);
		}

		QGridLayout* pPresets = new QGridLayout();
		pPresets->addWidget(pPresetHint, 0, 0, 1, 3);
		pPresets->addWidget(pGi, 1, 0);
		pPresets->addWidget(pPci, 1, 1);
		pPresets->addWidget(pAnalog, 1, 2);
		pPresets->addWidget(pSavePreset, 2, 0);
		pPresets->addWidget(pDefault, 2, 1);
		pPresets->addWidget(pUse, 2, 2);

		QHBoxLayout* pBottom = new QHBoxLayout();
		pBottom->addWidget(new QLabel(QStringLiteral("Analog Sensitivity"), this));
		pBottom->addWidget(pSlider, 1);
		pBottom->addWidget(pAnEdit);
		pBottom->addWidget(new QLabel(QStringLiteral("%"), this));
		pBottom->addWidget(pDetect);
		pBottom->addWidget(pOk);

		QVBoxLayout* pLayout = new QVBoxLayout(this);
		pLayout->addWidget(pHint);
		pLayout->addWidget(pList, 1);
		pLayout->addLayout(pPresets);
		pLayout->addLayout(pBottom);

		bClearInputIgnoreCheckboxMessage = 0;
		LastVal.assign(nGameInpCount, 0);
		ListMake(1);
		InitComboboxes();
		DisablePresets();
		SliderInit();

		pList->resizeColumnToContents(0);
		pList->setColumnWidth(0, pList->columnWidth(0) + 24);
		pList->setColumnWidth(2, 80);
		resize(720, 640);

		connect(pList, &QTreeWidget::itemActivated, this, [this] { ListItemActivate(); });
		connect(pList, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* pItem, int nColumn) { CheckboxChanged(pItem, nColumn); });
		pList->installEventFilter(this);
		connect(pDetect, &QPushButton::clicked, this, [] {
			InputExit();
			InputInit();
		});
		connect(pOk, &QPushButton::clicked, this, [this] { close(); });
		connect(pSavePreset, &QPushButton::clicked, this, [this] { SaveHardwarePreset(); });
		connect(pUse, &QPushButton::clicked, this, [this] { UsePreset(false); ListMake(0); });
		connect(pDefault, &QPushButton::clicked, this, [this] { UsePreset(true); ListMake(0); });
		connect(pGi, QOverload<int>::of(&QComboBox::activated), this, [this](int) { GiChanged(); });
		connect(pPci, QOverload<int>::of(&QComboBox::activated), this, [this](int) { PciChanged(); });
		connect(pAnalog, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
			if (pAnalog->currentIndex() >= 0) {
				pDefault->setEnabled(true);
				pUse->setEnabled(true);
			}
		});
		connect(pAnEdit, &QLineEdit::textEdited, this, [this] { SliderUpdate(); });
		connect(pSlider, &QSlider::valueChanged, this, [this](int nValue) {
			pAnEdit->setText(QString::number((int)((double)nValue * 100.0 / 256.0 + 0.5)));
		});
	}

	~InpdDialog() override
	{
		Shutdown();
	}

	bool eventFilter(QObject* pObj, QEvent* pEvent) override
	{
		if (pObj == pList && pEvent->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(pEvent)->key() == Qt::Key_Delete) {
			ListItemDelete();
			return true;
		}
		return QDialog::eventFilter(pObj, pEvent);
	}

	void closeEvent(QCloseEvent* pEvent) override
	{
		Shutdown();
		pEvent->accept();
		deleteLater();
	}
	void reject() override
	{
		Shutdown();
		QDialog::reject();
		deleteLater();
	}

	void Shutdown();

	void SetRowColours(INT32 nRow, UINT32 i)
	{
		QTreeWidgetItem* pItem = pList->topLevelItem(nRow);
		QColor Back;
		if (i < nGameInpCount) {
			if (GameInp[i].nType & BIT_GROUP_CONSTANT) {
				if (GameInp[i].nInput == 0) {
					Back = QColor(0xDF, 0xDF, 0xDF);
				} else if (GameInp[i].nType == BIT_DIPSWITCH) {
					Back = QColor(0xFF, 0xEF, 0xD7);
				}
			}
		} else {
			Back = GameInp[i].Macro.nMode ? QColor(0xFF, 0xCF, 0xCF) : QColor(0xFF, 0xEF, 0xEF);
		}
		for (INT32 c = 0; c < 3; c++) {
			if (Back.isValid()) {
				pItem->setBackground(c, Back);
				pItem->setForeground(c, QColor(Qt::black));
			} else {
				pItem->setData(c, Qt::BackgroundRole, QVariant());
				pItem->setData(c, Qt::ForegroundRole, QVariant());
			}
		}
	}

	void UseUpdate()
	{
		const QSignalBlocker Block(pList);
		for (size_t nRow = 0; nRow < RowInput.size(); nRow++) {
			struct GameInp* pgi = GameInp + RowInput[nRow];
			TCHAR* pszVal = (RowInput[nRow] < nGameInpCount) ? InpToDesc(pgi) : InpMacroToDesc(pgi);

			if (_tcscmp(pszVal, _T("code 0x00")) == 0)
				pszVal = (TCHAR*)_T("Unassigned (locked)");

			pList->topLevelItem((int)nRow)->setText(1, FromA(pszVal));
			SetRowColours((INT32)nRow, RowInput[nRow]);
		}
	}

	void Update()
	{
		UINT32 i;
		struct GameInp* pgi = NULL;
		UINT16 nThisVal;

		for (i = 0, pgi = GameInp; i < nGameInpCount && i < LastVal.size(); i++, pgi++) {
			UINT16* plv = &LastVal[i];
			TCHAR szVal[16];

			if (pgi->nType == 0) {
				continue;
			}

			if (pgi->nType & BIT_GROUP_ANALOG) {
				if (bRunPause) {
					nThisVal = pgi->Input.nVal;
				} else {
					nThisVal = *pgi->Input.pShortVal;
				}

				if (bLastValDefined && (pgi->nType != BIT_ANALOG_REL || nThisVal) && pgi->Input.nVal == *plv) {
					continue;
				}

				*plv = nThisVal;
			} else {
				if (bRunPause) {
					nThisVal = pgi->Input.nVal;
				} else {
					nThisVal = *pgi->Input.pVal;
				}

				if (bLastValDefined && pgi->Input.nVal == *plv) {
					continue;
				}

				*plv = nThisVal;
			}

			szVal[0] = 0;
			switch (pgi->nType) {
				case BIT_DIGITAL: {
					if (nThisVal == 0) {
						szVal[0] = 0;
					} else {
						if (nThisVal == 1) {
							_tcscpy(szVal, _T("ON"));
						} else {
							_stprintf(szVal, _T("0x%02X"), nThisVal);
						}
					}
					break;
				}
				case BIT_ANALOG_ABS: {
					_stprintf(szVal, _T("0x%02X"), nThisVal >> 8);
					break;
				}
				case BIT_ANALOG_REL: {
					if (nThisVal == 0) {
						szVal[0] = 0;
					}
					if ((INT16)nThisVal < 0) {
						_stprintf(szVal, _T("%d"), ((INT16)nThisVal) >> 8);
					}
					if ((INT16)nThisVal > 0) {
						_stprintf(szVal, _T("+%d"), ((INT16)nThisVal) >> 8);
					}
					break;
				}
				default: {
					_stprintf(szVal, _T("0x%02X"), nThisVal);
				}
			}

			const INT32 nRow = (i < InputRow.size()) ? InputRow[i] : -1;
			if (nRow >= 0) {
				const QSignalBlocker Block(pList);
				pList->topLevelItem(nRow)->setText(2, FromA(szVal));
			}
		}

		bLastValDefined = 1;
	}

	void ListMake(INT32 bBuild)
	{
		const QSignalBlocker Block(pList);
		bLastValDefined = 0;
		if (bBuild) {
			pList->clear();
			RowInput.clear();
			InputRow.assign(nGameInpCount + nMacroCount, -1);

			for (UINT32 i = 0; i < nGameInpCount; i++) {
				struct BurnInputInfo bii;

				bii.szName = NULL;
				BurnDrvGetInputInfo(&bii, i);

				if (bii.pVal == NULL) {
					continue;
				}
				QTreeWidgetItem* pItem = new QTreeWidgetItem(pList);
				pItem->setText(0, FromA(bii.szName));
				InputRow[i] = (INT32)RowInput.size();
				RowInput.push_back(i);
			}

			struct GameInp* pgi = GameInp + nGameInpCount;
			for (UINT32 i = 0; i < nMacroCount; i++, pgi++) {
				if (pgi->nInput & GIT_GROUP_MACRO) {
					QTreeWidgetItem* pItem = new QTreeWidgetItem(pList);
					pItem->setText(0, FromA(pgi->Macro.szName));
					InputRow[nGameInpCount + i] = (INT32)RowInput.size();
					RowInput.push_back(nGameInpCount + i);
				}
			}
		}

		bInittingCheckboxes = 1;
		for (size_t nRow = 0; nRow < RowInput.size(); nRow++) {
			const UINT32 i = RowInput[nRow];
			if (i < nGameInpCount) {
				continue;
			}
			struct GameInp* pgi = GameInp + i;
			QTreeWidgetItem* pItem = pList->topLevelItem((int)nRow);
			if (pgi->Macro.nSysMacro != 1 && pgi->nInput != GIT_MACRO_ANALOG) {
				pItem->setFlags(pItem->flags() | Qt::ItemIsUserCheckable);
				pItem->setCheckState(0, (pgi->Macro.nSysMacro == 15 && pgi->Input.pVal) ? Qt::Checked : Qt::Unchecked);
			}
		}
		bInittingCheckboxes = 0;

		UseUpdate();
	}

	void CheckboxChanged(QTreeWidgetItem* pItem, int nColumn)
	{
		if (nColumn != 0 || bInittingCheckboxes) {
			return;
		}
		const INT32 nRow = pList->indexOfTopLevelItem(pItem);
		if (nRow < 0 || (size_t)nRow >= RowInput.size() || RowInput[nRow] < nGameInpCount) {
			return;
		}
		struct GameInp* pgi = GameInp + RowInput[nRow];
		if (pgi->Macro.nSysMacro == 1) {
			return;
		}

		if (!pgi->Input.pVal) {
			if (pItem->checkState(0) == Qt::Checked) {
				const QSignalBlocker Block(pList);
				pItem->setCheckState(0, Qt::Unchecked);
				if (bClearInputIgnoreCheckboxMessage == 0) {
					QMessageBox::warning(this, QStringLiteral(APP_TITLE), QStringLiteral("Double-click the macro to change its mapping first"));
				}
				bClearInputIgnoreCheckboxMessage = 0;
			}
		} else {
			pgi->Macro.nSysMacro = (pItem->checkState(0) == Qt::Checked) ? 15 : 0;
		}
	}

	void DisablePresets()
	{
		pPci->setEnabled(false);
		pAnalog->setEnabled(false);
		pDefault->setEnabled(false);
		pUse->setEnabled(false);
	}

	void InitComboboxes()
	{
		for (INT32 i = 0; i < 4; i++) {
			pGi->addItem(QStringLiteral("Player %1").arg(i + 1));
		}

		pPci->addItem(QStringLiteral("Keyboard"));
		for (INT32 i = 0; i < 3; i++) {
			pPci->addItem(QStringLiteral("Joystick %1").arg(i));
		}
		pPci->addItem(QStringLiteral("X-Arcade (left side)"));
		pPci->addItem(QStringLiteral("X-Arcade (right side)"));
		pPci->addItem(QStringLiteral("Hot Rod (left side)"));
		pPci->addItem(QStringLiteral("Hot Rod (right side)"));

		const QStringList Presets = QDir(QStringLiteral("config/presets")).entryList({ QStringLiteral("*.ini") }, QDir::Files, QDir::Name);
		for (const QString& szFile : Presets) {
			pPci->addItem(szFile.left(szFile.length() - 4));
		}

		pGi->setCurrentIndex(-1);
		pPci->setCurrentIndex(-1);
		pAnalog->setCurrentIndex(-1);
	}

	void InitAnalogOptions(INT32 nGi, INT32 nPci)
	{
		INT32 nAnalog = -1;
		if (nPci == (nPlayerDefaultControls[nGi] & 0x0F)) {
			nAnalog = nPlayerDefaultControls[nGi] >> 4;
		}

		pAnalog->clear();
		if (nPci >= 1 && nPci <= 3) {
			pAnalog->addItem(QStringLiteral("Absolute"));
		} else {
			if (nAnalog > 0) {
				nAnalog--;
			}
		}
		pAnalog->addItem(QStringLiteral("Auto-center"));
		pAnalog->addItem(QStringLiteral("Normal"));

		pAnalog->setCurrentIndex(nAnalog);
	}

	void GiChanged()
	{
		INT32 nGi = pGi->currentIndex();
		if (nGi < 0) {
			pPci->setCurrentIndex(-1);
			pAnalog->setCurrentIndex(-1);
			DisablePresets();
			return;
		}
		INT32 nPci = nPlayerDefaultControls[nGi] & 0x0F;
		pPci->setCurrentIndex(nPci);
		pPci->setEnabled(true);

		if (nPci > 5) {
			pAnalog->setCurrentIndex(-1);
			pAnalog->setEnabled(false);
		} else {
			InitAnalogOptions(nGi, nPci);
			pAnalog->setEnabled(true);
		}

		pDefault->setEnabled(true);
		pUse->setEnabled(true);
	}

	void PciChanged()
	{
		INT32 nGi = pGi->currentIndex();
		if (nGi < 0) {
			return;
		}
		INT32 nPci = pPci->currentIndex();
		if (nPci < 0) {
			return;
		}

		if (nPci > 7) {
			pDefault->setEnabled(true);
			pUse->setEnabled(true);

			pAnalog->setCurrentIndex(-1);
			pAnalog->setEnabled(false);
		} else {
			pAnalog->setEnabled(true);
			InitAnalogOptions(nGi, nPci);

			const bool bOk = (pAnalog->currentIndex() >= 0);
			pDefault->setEnabled(bOk);
			pUse->setEnabled(bOk);
		}
	}

	static void GameInpConfigOne(INT32 nPlayer, INT32 nPcDev, INT32 nAnalog, struct GameInp* pgi, char* szi)
	{
		switch (nPcDev) {
			case  0:
				GamcPlayer(pgi, szi, nPlayer, -1);
				GamcAnalogKey(pgi, szi, nPlayer, nAnalog);
				GamcMisc(pgi, szi, nPlayer);
				break;
			case  1:
				GamcPlayer(pgi, szi, nPlayer, 0);
				GamcAnalogJoy(pgi, szi, nPlayer, 0, nAnalog);
				GamcMisc(pgi, szi, nPlayer);
				break;
			case  2:
				GamcPlayer(pgi, szi, nPlayer, 1);
				GamcAnalogJoy(pgi, szi, nPlayer, 1, nAnalog);
				GamcMisc(pgi, szi, nPlayer);
				break;
			case  3:
				GamcPlayer(pgi, szi, nPlayer, 2);
				GamcAnalogJoy(pgi, szi, nPlayer, 2, nAnalog);
				GamcMisc(pgi, szi, nPlayer);
				break;
			case  4:
				GamcPlayerHotRod(pgi, szi, nPlayer, 0x10, nAnalog);
				GamcMisc(pgi, szi, -1);
				break;
			case  5:
				GamcPlayerHotRod(pgi, szi, nPlayer, 0x11, nAnalog);
				GamcMisc(pgi, szi, -1);
				break;
			case  6:
				GamcPlayerHotRod(pgi, szi, nPlayer, 0x00, nAnalog);
				GamcMisc(pgi, szi, -1);
				break;
			case  7:
				GamcPlayerHotRod(pgi, szi, nPlayer, 0x01, nAnalog);
				GamcMisc(pgi, szi, -1);
				break;
		}
	}

	static void GameInpConfig(INT32 nPlayer, INT32 nPcDev, INT32 nAnalog)
	{
		struct GameInp* pgi = NULL;
		UINT32 i;

		for (i = 0, pgi = GameInp; i < nGameInpCount; i++, pgi++) {
			struct BurnInputInfo bii;

			bii.szInfo = NULL;
			BurnDrvGetInputInfo(&bii, i);
			if (bii.pVal == NULL) {
				continue;
			}
			if (bii.szInfo == NULL) {
				bii.szInfo = (char*)"";
			}
			GameInpConfigOne(nPlayer, nPcDev, nAnalog, pgi, bii.szInfo);
		}

		for (i = 0; i < nMacroCount; i++, pgi++) {
			if (pgi->nInput == GIT_MACRO_ANALOG) {
				continue;
			}
			GameInpConfigOne(nPlayer, nPcDev, nAnalog, pgi, pgi->Macro.szName);
		}

		GameInpCheckLeftAlt();
	}

	QList<UINT32> SelectedInputs()
	{
		QList<UINT32> List;
		for (QTreeWidgetItem* pItem : pList->selectedItems()) {
			const INT32 nRow = pList->indexOfTopLevelItem(pItem);
			if (nRow >= 0 && (size_t)nRow < RowInput.size()) {
				List.append(RowInput[nRow]);
			}
		}
		return List;
	}

	void ListItemActivate();

	static INT32 DeleteInput(UINT32 i)
	{
		struct BurnInputInfo bii;

		if (i >= nGameInpCount) {
			if (i < nGameInpCount + nMacroCount) {
				GameInp[i].Macro.nMode = 0;
				if (GameInpGetAnalogClone(i)) {
					GameInpGetAnalogClone(i)->nInput = 0;
					GameInpUpdateAnalogClone(i);
				}
			} else {
				return 1;
			}
		} else {
			bii.nType = BIT_DIGITAL;
			BurnDrvGetInputInfo(&bii, i);
			if (bii.pVal == NULL) {
				return 1;
			}
			if (bii.nType & BIT_GROUP_CONSTANT) {
				return 1;
			}

			GameInp[i].nInput = 0;
		}

		GameInpCheckLeftAlt();

		return 0;
	}

	void ListItemDelete()
	{
		for (UINT32 i : SelectedInputs()) {
			DeleteInput(i);
		}
		ListMake(0);
	}

	void SaveHardwarePreset()
	{
		const TCHAR* szFileName = _T("config/presets/preset.ini");
		const TCHAR* szHardwareString = _T("Generic hardware");

		INT32 nHardwareFlag = GameInputGetHWFlag();
		bool bSaveDIPs = false;

		for (INT32 i = 0; gamehw_cfg[i].ini[0] != '\0'; i++) {
			for (INT32 hw = 0; gamehw_cfg[i].hw[hw] != 0; hw++) {
				if (gamehw_cfg[i].hw[hw] == nHardwareFlag)
				{
					szFileName = gamehw_cfg[i].ini;
					szHardwareString = gamehw_cfg[i].system;
					bSaveDIPs = gamehw_cfg[i].dips_in_preset;
					break;
				}
			}
		}

		QDir().mkpath(QStringLiteral("config/presets"));
		FILE* fp = _tfopen(szFileName, _T("wt"));
		if (fp) {
			_ftprintf(fp, _T(APP_TITLE) _T(" - Hardware Default Preset\n\n"));
			_ftprintf(fp, _T("%s\n\n"), szHardwareString);
			_ftprintf(fp, _T("version 0x%06X\n\n"), nBurnVer);
			GameInpWrite(fp, bSaveDIPs);
			fclose(fp);
		}

		QString szPresetName = FromA(szFileName).mid(15);
		szPresetName.chop(4);
		if (pPci->findText(szPresetName) < 0) {
			pPci->addItem(szPresetName);
		}

		FBAPopupAddText(PUF_TEXT_DEFAULT, (TCHAR*)_T("The preset file was saved to %s."), szFileName);
		FBAPopupDisplay(PUF_TYPE_INFO);
	}

	INT32 UsePreset(bool bMakeDefault)
	{
		INT32 nGi, nPci, nAnalog = 0;
		TCHAR szFilename[MAX_PATH] = _T("config/presets/");

		nGi = pGi->currentIndex();
		if (nGi < 0) {
			return 1;
		}
		nPci = pPci->currentIndex();
		if (nPci < 0) {
			return 1;
		}
		if (nPci <= 7) {
			nAnalog = pAnalog->currentIndex();
			if (nAnalog < 0) {
				return 1;
			}

			if (nPci == 0 || nPci > 3) {
				nAnalog++;
			}

			GameInpConfig(nGi, nPci, nAnalog);
		} else {
			const QByteArray szName = pPci->currentText().toUtf8();
			_tcsncat(szFilename, szName.constData(), MAX_PATH - _tcslen(szFilename) - 5);
			_tcscat(szFilename, _T(".ini"));

			GameInputAutoIni(nGi, szFilename, true);

			for (UINT32 i = 0, j = 0; i < nGameInpCount; i++) {
				if (GameInp[i].Input.pVal == NULL) {
					continue;
				}

				if (GameInp[i].nInput == 0) {
					DeleteInput(j);
				}

				j++;
			}

			nPci = 0x0F;
		}

		pAnalog->setCurrentIndex(-1);
		pPci->setCurrentIndex(-1);
		pGi->setCurrentIndex(-1);

		DisablePresets();

		if (bMakeDefault) {
			nPlayerDefaultControls[nGi] = nPci | (nAnalog << 4);
			_tcscpy(szPlayerDefaultIni[nGi], szFilename);
		}

		GameInpCheckLeftAlt();

		return 0;
	}

	void SliderInit()
	{
		pSlider->setRange(0x01, 0x0400);
		pSlider->setSingleStep(0x05);
		pSlider->setPageStep(0x10);
		pSlider->setTickInterval(0x0100);
		pSlider->setTickPosition(QSlider::TicksBelow);

		const QSignalBlocker Block(pSlider);
		pSlider->setValue(nAnalogSpeed);

		pAnEdit->setText(QString::number(nAnalogSpeed * 100 / 256));
	}

	void SliderUpdate()
	{
		const QString szText = pAnEdit->text();
		bool bValid = !szText.isEmpty();

		for (QChar c : szText) {
			if (!c.isDigit()) {
				bValid = false;
				break;
			}
		}

		if (bValid) {
			INT32 nValue = szText.toInt();
			if (nValue < 1) {
				nValue = 1;
			} else if (nValue > 400) {
				nValue = 400;
			}

			nValue = (INT32)((double)nValue * 256.0 / 100.0 + 0.5);

			const QSignalBlocker Block(pSlider);
			pSlider->setValue(nValue);
		}
	}

	void SliderExit()
	{
		INT32 nVal = pAnEdit->text().toInt();
		if (nVal < 1) {
			nVal = 1;
		} else if (nVal > 400) {
			nVal = 400;
		}

		nAnalogSpeed = (INT32)((double)nVal * 256.0 / 100.0 + 0.5);
	}
};


class InpsDialog : public QDialog
{
public:
	QCheckBox* pGrabMouse = NULL;
	bool bGrabMouse = false;
	QPointF LastMousePos;
	bool bLastMousePos = false;
	QCheckBox* pMapDig = NULL;
	QPushButton* pPush = NULL;
	QCheckBox* pClearLock = NULL;
	QLabel* pControl = NULL;
	QLabel* pControlS1 = NULL;
	QLabel* pControlS2 = NULL;
	QLineEdit* pControlName = NULL;
	QLabel* pDigLabel = NULL;
	QSlider* pDigSlider = NULL;

	struct BurnInputInfo bii;
	INT32 nDlgState = 0;
	INT32 nInputCode = -1;
	INT32 nCounter = 0;
	struct GameInp* pgi = NULL;
	struct GameInp OldInp;
	INT32 bOldPush = 0;
	bool bClearLock = false;
	bool bDigitalAnalog = false;
	bool bOldLeftAltkeyMapped = false;
	UINT32 slider1 = 0;
	bool bShutdown = false;
	bool bOk = false;

	InpsDialog(QWidget* pParent) : QDialog(pParent)
	{
		setWindowTitle(QStringLiteral("Select control"));
		setModal(false);

		pGrabMouse = new QCheckBox(QStringLiteral("Grab mouse"), this);
		pGrabMouse->setFocusPolicy(Qt::NoFocus);
		pMapDig = new QCheckBox(QStringLiteral("Map Digital"), this);
		pPush = new QPushButton(QStringLiteral("Activate"), this);
		QPushButton* pClear = new QPushButton(QStringLiteral("Clear Input"), this);
		pClearLock = new QCheckBox(QStringLiteral("Clear Lock"), this);
		for (QPushButton* p : { pPush, pClear }) {
			p->setAutoDefault(false);
			p->setFocusPolicy(Qt::NoFocus);
		}
		pMapDig->setFocusPolicy(Qt::NoFocus);
		pClearLock->setFocusPolicy(Qt::NoFocus);

		auto MakeControl = [this] {
			QLabel* p = new QLabel(this);
			p->setAlignment(Qt::AlignCenter);
			p->setWordWrap(true);
			p->setFrameStyle(QFrame::Panel | QFrame::Sunken);
			p->setMinimumSize(120, 70);
			p->setAutoFillBackground(true);
			QPalette Pal = p->palette();
			Pal.setColor(QPalette::Window, Qt::white);
			Pal.setColor(QPalette::WindowText, Qt::black);
			p->setPalette(Pal);
			return p;
		};
		pControl = MakeControl();
		pControlS1 = MakeControl();
		pControlS2 = MakeControl();
		pControlName = new QLineEdit(this);
		pControlName->setReadOnly(true);
		pControlName->setAlignment(Qt::AlignCenter);
		pControlName->setFrame(false);
		pControlName->setFocusPolicy(Qt::NoFocus);
		pDigLabel = new QLabel(QStringLiteral("Speed: "), this);
		pDigSlider = new QSlider(Qt::Horizontal, this);
		pDigSlider->setFocusPolicy(Qt::NoFocus);

		QVBoxLayout* pLeft = new QVBoxLayout();
		pLeft->addWidget(pGrabMouse);
		pLeft->addWidget(pMapDig);
		pLeft->addWidget(pPush);
		pLeft->addWidget(pClear);
		pLeft->addWidget(pClearLock);
		pLeft->addStretch(1);
		QHBoxLayout* pTop = new QHBoxLayout();
		pTop->addLayout(pLeft);
		pTop->addWidget(pControl, 1);
		pTop->addWidget(pControlS1, 1);
		pTop->addWidget(pControlS2, 1);
		QHBoxLayout* pSpeed = new QHBoxLayout();
		pSpeed->addWidget(pDigLabel);
		pSpeed->addWidget(pDigSlider, 1);
		QVBoxLayout* pLayout = new QVBoxLayout(this);
		pLayout->addLayout(pTop);
		pLayout->addWidget(pControlName);
		pLayout->addLayout(pSpeed);

		pDigSlider->setRange(0x700, 0x2000);
		pDigSlider->setPageStep(0x400);
		pDigSlider->setTickInterval(0x300);
		pDigSlider->setTickPosition(QSlider::TicksBelow);
		pDigSlider->setValue(0x800);

		pDigLabel->hide();
		pDigSlider->hide();
		pControlS1->hide();
		pControlS2->hide();

		connect(pClear, &QPushButton::clicked, this, [this] {
			SetInput(0);
			close();
		});

		bOk = (Init() == 0);
		resize(460, 160);
	}

	~InpsDialog() override
	{
		Shutdown();
	}

	void closeEvent(QCloseEvent* pEvent) override
	{
		Shutdown();
		pEvent->accept();
		deleteLater();
	}
	void reject() override
	{
		Shutdown();
		QDialog::reject();
		deleteLater();
	}

	void Shutdown()
	{
		if (bShutdown) return;
		bShutdown = true;

		bOldPush = 0;
		if (pgi != NULL) {
			*pgi = OldInp;
			GameInpUpdateAnalogClone(nInpsInput);
		}
		memset(&OldInp, 0, sizeof(OldInp));
		pgi = NULL;
		bLeftAltkeyMapped = bOldLeftAltkeyMapped;
		nDlgState = 0;

		if (pInps == this) {
			pInps = NULL;
		}
		KeyFilterUpdate();
	}

	INT32 Init()
	{
		memset(&OldInp, 0, sizeof(OldInp));
		pgi = NULL;
		if (nInpsInput >= nGameInpCount + nMacroCount) {
			return 1;
		}
		pgi = GameInp + nInpsInput;

		memset(&bii, 0, sizeof(bii));
		if (GameInpGetAnalogClone(nInpsInput)) {
			BurnDrvGetInputInfo(&bii, pgi->Macro.nInput[0]);
			pgi = GameInpGetAnalogClone(nInpsInput);
		} else {
			BurnDrvGetInputInfo(&bii, nInpsInput);
		}

		if (bii.nType & BIT_GROUP_CONSTANT) {
			pgi = NULL;
			return 1;
		}

		OldInp = *pgi;
		bOldPush = 0;
		bClearLock = false;
		bDigitalAnalog = false;

		bOldLeftAltkeyMapped = bLeftAltkeyMapped;
		bLeftAltkeyMapped = true;

		if (nInpsInput >= nGameInpCount) {
			setWindowTitle(QStringLiteral("Move control or press key for ") + FromA(GameInp[nInpsInput].Macro.szName).left(100));
		} else {
			if (bii.szName == NULL || bii.szName[0] == '\0') {
				setWindowTitle(QStringLiteral("Move control or press key"));
			} else {
				setWindowTitle(QStringLiteral("Move control or press key for ") + FromA(bii.szName).left(100));
			}
		}

		if (bii.nType & BIT_GROUP_ANALOG) {
			pPush->hide();
		} else {
			pMapDig->hide();
		}

		InputSetCooperativeLevel(false, false);

		InputFind(2);
		nDlgState = 4;
		nInputCode = -1;
		nCounter = 0;

		return 0;
	}

	INT32 SetInput(INT32 nCode)
	{
		if (pgi == NULL) {
			return 0;
		}

		if (nDlgState & 0x0100)
		{
			UINT32 slider = (UINT32)pDigSlider->value();
			pgi->nInput = GIT_KEYSLIDER;
			pgi->Input.Slider.nSliderValue = 0x8000;
			pgi->Input.Slider.nSliderPreview = 0;
			pgi->Input.Slider.nSliderSpeed = slider;
			if (slider <= 0x1000) {
				pgi->Input.Slider.nSliderCenter = (0x1100 - slider) / 0xdf;
			} else if (slider <= 0x1800) {
				pgi->Input.Slider.nSliderCenter = 2;
			} else {
				pgi->Input.Slider.nSliderCenter = 1;
			}
			pgi->Input.Slider.SliderAxis.nSlider[1] = nCode;
			pgi->Input.Slider.SliderAxis.nSlider[0] = slider1;

			OldInp = *pgi;
			GameInpUpdateAnalogClone(nInpsInput);
			InpdListMake(0);
			return 0;
		}

		if ((bii.nType & BIT_GROUP_ANALOG) && bDigitalAnalog)
		{
			slider1 = nCode;
			return 1;
		}

		if ((pgi->nInput & GIT_GROUP_MACRO) == 0) {
			if (bii.nType & BIT_GROUP_CONSTANT) {
				close();
				return 0;
			}

			if ((bii.nType & BIT_GROUP_ANALOG) && (nCode == 0 || nCode >= 0x4000) && (nCode & 0xFF) < 0x10) {
				if (strcmp(bii.szInfo + 4, "-axis-neg") == 0 || strcmp(bii.szInfo + 4, "-axis-pos") == 0) {
					if ((nCode & 0xF000) == 0x4000) {
						if (nCode & 1) {
							pgi->nInput = GIT_JOYAXIS_POS;
						} else {
							pgi->nInput = GIT_JOYAXIS_NEG;
						}
						pgi->Input.JoyAxis.nJoy = (nCode & 0x0F00) >> 8;
						pgi->Input.JoyAxis.nAxis = (nCode & 0x0F) >> 1;
					}
				} else {
					if ((nCode & 0xF000) == 0x4000) {
						pgi->nInput = GIT_JOYAXIS_FULL;
						pgi->Input.JoyAxis.nJoy = (nCode & 0x0F00) >> 8;
						pgi->Input.JoyAxis.nAxis = (nCode & 0x0F) >> 1;
					} else {
						pgi->nInput = GIT_MOUSEAXIS;
						pgi->Input.MouseAxis.nMouse = (nCode & 0x0F00) >> 8;
						pgi->Input.MouseAxis.nAxis = (nCode & 0x0F) >> 1;
					}
				}
				if (nCode == 0) {
					pgi->nInput = 0;
					pgi->Input.JoyAxis.nJoy = 0;
					pgi->Input.JoyAxis.nAxis = 0;
					pgi->Input.MouseAxis.nMouse = 0;
					pgi->Input.MouseAxis.nAxis = 0;
					if (bClearLock) {
						pgi->nInput = GIT_SWITCH;
						pgi->Input.Switch.nCode = (UINT16)nCode;
					}
				}
			} else {
				pgi->nInput = GIT_SWITCH;
				if (nCode == 0 && !bClearLock) pgi->nInput = 0;
				pgi->Input.Switch.nCode = (UINT16)nCode;
			}
		} else {
			pgi->Macro.nMode = 0x01;
			if (nCode == 0) {
				if (!bClearLock) pgi->Macro.nMode = 0;
				if (pgi->Macro.nSysMacro == 15) pgi->Macro.nSysMacro = 0;
			}
			pgi->Macro.Switch.nCode = (UINT16)nCode;
			bClearInputIgnoreCheckboxMessage = 1;
		}

		OldInp = *pgi;
		GameInpUpdateAnalogClone(nInpsInput);

		InpdListMake(0);

		return 0;
	}

	INT32 PushUpdate()
	{
		INT32 nPushState = 0;

		if (pgi == NULL || nInpsInput >= nGameInpCount) {
			return 0;
		}

		nPushState = pPush->isVisible() && pPush->isDown() ? 1 : 0;

		if (nPushState) {
			switch (OldInp.nType) {
				case BIT_DIGITAL:
					pgi->nInput = GIT_CONSTANT;
					pgi->Input.Constant.nConst = 1;
					break;
				case BIT_DIPSWITCH:
					pgi->nInput = GIT_CONSTANT;
					pgi->Input.Constant.nConst = 0xFF;
					break;
			}
		} else {
			*pgi = OldInp;
		}
		if (nPushState != bOldPush) {
			InpdListMake(0);
		}

		bOldPush = nPushState;

		return nPushState;
	}

	void UpdateControl(INT32 nCode)
	{
		TCHAR szDevice[MAX_PATH] = _T("");
		TCHAR szControl[MAX_PATH] = _T("");

		((nDlgState & 0x0100) ? pControlS2 : pControl)->setText(FromA(InputCodeDesc(nCode)));

		InputGetControlName(nCode, szDevice, szControl);
		pControlName->setText(FromA(szDevice) + QStringLiteral(" ") + FromA(szControl));
	}

	void Update()
	{
		if (pgi == NULL || bShutdown) {
			return;
		}

		INT32 nFind = -1;

		if (nCounter < 0x100000) {
			nCounter++;
		}

		if (PushUpdate()) {
			return;
		}

		bClearLock = pClearLock->isChecked();

		if (bGrabMouse != pGrabMouse->isChecked()) {
			bGrabMouse = pGrabMouse->isChecked();
			bLastMousePos = false;
			nDlgState = (nDlgState & 0xFF00) | 4;
			return;
		}

		bool bPrevDigitalAnalog = bDigitalAnalog;
		bDigitalAnalog = pMapDig->isVisible() && pMapDig->isChecked();

		if (bDigitalAnalog != bPrevDigitalAnalog) {
			nDlgState = 4;
			pControl->setVisible(!bDigitalAnalog);
			pControlS1->setVisible(bDigitalAnalog);
			pControlS2->setVisible(bDigitalAnalog);
			pDigLabel->setVisible(bDigitalAnalog);
			pDigSlider->setVisible(bDigitalAnalog);
			if (!bDigitalAnalog) {
				pControlS1->setText(QString());
			}
		}

		nFind = InputFind(nDlgState & 0xFF, (bii.nType & BIT_GROUP_ANALOG) && !bDigitalAnalog);

		if (nDlgState & 4) {
			if (bGrabMouse ? nFind >= 0 : (nFind >= 0 && nFind < 0x8000)) {
				if (nCounter >= 60) {
					pControl->setText(QStringLiteral("Waiting for %1 to be released...").arg(FromA(InputCodeDesc(nFind)).left(80)));
					nCounter = 0;
				}
				return;
			}

			pControl->setText(QString());
			pControlName->setText(QString());
			nDlgState = (nDlgState & 0xFF00) | 8;

			return;
		}

		if (nDlgState & 8) {
			if (bGrabMouse ? nFind < 0 : (nFind < 0 || (nFind >= 0x8000 && nFind < 0xC000))) {
				return;
			}


			nInputCode = nFind;
			UpdateControl(nInputCode);

			nDlgState = (nDlgState & 0xFF00) | 16;

			return;
		}

		if (nDlgState & 16) {
			if (bGrabMouse ? nFind >= 0 : (nFind >= 0 && nFind < 0x8000)) {
				if (nInputCode != nFind) {
					nInputCode = nFind;
					UpdateControl(nInputCode);
				}
				return;
			}

			if (SetInput(nInputCode) == 0)
			{
				nDlgState = 0;
				close();
				return;
			}

			pControlS1->setText(FromA(InputCodeDesc(nInputCode)));
			nDlgState = 0x0100 | 4;
		}
	}
};


class InpcDialog : public QDialog
{
public:
	QLineEdit* pValue = NULL;
	struct GameInp* pgi = NULL;

	InpcDialog(QWidget* pParent) : QDialog(pParent)
	{
		setModal(false);

		pValue = new QLineEdit(this);
		QPushButton* pClose = new QPushButton(QStringLiteral("Close"), this);
		pClose->setAutoDefault(false);
		QHBoxLayout* pLayout = new QHBoxLayout(this);
		pLayout->addWidget(pValue);
		pLayout->addWidget(pClose);

		struct BurnInputInfo bii;
		memset(&bii, 0, sizeof(bii));
		BurnDrvGetInputInfo(&bii, nInpcInput);
		setWindowTitle(QStringLiteral(APP_TITLE " - Edit Constant ") + FromA(bii.szName));

		INT32 nCurrent = 0;
		if (nInpcInput < nGameInpCount) {
			pgi = GameInp + nInpcInput;
			if (pgi->nInput == GIT_CONSTANT) {
				nCurrent = pgi->Input.Constant.nConst;
			}
		}
		pValue->setText(QString::asprintf("0x%.2X", nCurrent));

		connect(pClose, &QPushButton::clicked, this, [this] { close(); });
		connect(pValue, &QLineEdit::textEdited, this, [this](const QString& szNew) {
			if (pgi == NULL) {
				return;
			}
			pgi->nInput = GIT_CONSTANT;
			pgi->Input.Constant.nConst = (UINT8)strtol(szNew.toUtf8().constData(), NULL, 0);
			InpdListMake(0);
		});
	}

	void Finish()
	{
		pgi = NULL;
		if (pInpc == this) {
			pInpc = NULL;
		}
	}
	void closeEvent(QCloseEvent* pEvent) override
	{
		Finish();
		pEvent->accept();
		deleteLater();
	}
	void reject() override
	{
		Finish();
		QDialog::reject();
		deleteLater();
	}
};

void InpdDialog::ListItemActivate()
{
	QTreeWidgetItem* pItem = pList->currentItem();
	if (pItem == NULL) {
		return;
	}
	const INT32 nRow = pList->indexOfTopLevelItem(pItem);
	if (nRow < 0 || (size_t)nRow >= RowInput.size()) {
		return;
	}
	const UINT32 nSel = RowInput[nRow];

	if (nSel >= nGameInpCount + nMacroCount) {
		return;
	}

	struct BurnInputInfo bii;
	memset(&bii, 0, sizeof(bii));
	bii.nType = 0;
	INT32 rc = BurnDrvGetInputInfo(&bii, nSel);
	if (bii.pVal == NULL && rc != 1) {
		return;
	}

	if (pInps) pInps->close();
	if (pInpc) pInpc->close();

	if (bii.nType & BIT_GROUP_CONSTANT) {
		nInpcInput = nSel;
		pInpc = new InpcDialog(this);
		pInpc->show();
	} else {
		if (GameInp[nSel].nInput == GIT_MACRO_CUSTOM) {
		} else {
			nInpsInput = nSel;
			InpsDialog* pDlg = new InpsDialog(this);
			if (!pDlg->bOk) {
				pDlg->Shutdown();
				pDlg->deleteLater();
			} else {
				pInps = pDlg;
				KeyFilterUpdate();
				pDlg->show();
				pDlg->activateWindow();
			}
		}
	}

	GameInpCheckLeftAlt();
}

void InpdDialog::Shutdown()
{
	if (bShutdown) return;
	bShutdown = true;

	if (InpsDialog* p = pInps) {
		p->Shutdown();
		p->hide();
		p->deleteLater();
	}
	pInps = NULL;
	if (InpcDialog* p = pInpc) {
		p->pgi = NULL;
		p->hide();
		p->deleteLater();
	}
	pInpc = NULL;

	SliderExit();

	if (pInpd == this) {
		pInpd = NULL;
	}
	KeyFilterUpdate();
	if (!bAltPause && bRunPause) {
		bRunPause = 0;
	}
	GameInpCheckMouse();
}

bool InputDialogKeyFilter::eventFilter(QObject* pObj, QEvent* pEvent)
{
	const QEvent::Type nType = pEvent->type();

	if (pInps != NULL && pInps->bGrabMouse && pInps->windowHandle() == qobject_cast<QWindow*>(pObj)) {
		QWindow* pWin = pInps->windowHandle();
		switch (nType) {
			case QEvent::Leave:
				pInps->bLastMousePos = false;
				break;
			case QEvent::MouseMove: {
				const QPointF Pos = static_cast<QMouseEvent*>(pEvent)->position() * pWin->devicePixelRatio();
				if (pInps->bLastMousePos) {
					QtInputMouseMove((float)(Pos.x() - pInps->LastMousePos.x()), (float)(Pos.y() - pInps->LastMousePos.y()));
				}
				pInps->LastMousePos = Pos;
				pInps->bLastMousePos = true;
				break;
			}
			case QEvent::MouseButtonPress:
			case QEvent::MouseButtonRelease: {
				QMouseEvent* pMouse = static_cast<QMouseEvent*>(pEvent);
				if (pInps->childAt(pMouse->position().toPoint()) == pInps->pGrabMouse) {
					break;
				}
				INT32 nButton = -1;
				switch (pMouse->button()) {
					case Qt::LeftButton:	nButton = 0; break;
					case Qt::RightButton:	nButton = 1; break;
					case Qt::MiddleButton:	nButton = 2; break;
					case Qt::BackButton:	nButton = 3; break;
					case Qt::ForwardButton:	nButton = 4; break;
					default: break;
				}
				QtInputMouseButton(nButton, nType == QEvent::MouseButtonPress);
				break;
			}
			case QEvent::Wheel: {
				const INT32 nSteps = static_cast<QWheelEvent*>(pEvent)->angleDelta().y() / 120;
				if (nSteps) QtInputMouseWheel(nSteps);
				break;
			}
			default:
				break;
		}
	}

	if (nType != QEvent::KeyPress && nType != QEvent::KeyRelease && nType != QEvent::ShortcutOverride) {
		return false;
	}

	if (QWindow* pWin = qobject_cast<QWindow*>(pObj)) {
		const bool bInps = (pInps != NULL && pInps->windowHandle() == pWin);
		const bool bInpd = (pInpd != NULL && pInpd->windowHandle() == pWin);
		if ((!bInps && !bInpd) || nType == QEvent::ShortcutOverride) {
			return false;
		}
		QKeyEvent* pKey = static_cast<QKeyEvent*>(pEvent);
		if (!pKey->isAutoRepeat()) {
			QtInputKeyEvent(pKey->nativeScanCode(), nType == QEvent::KeyPress);
		}
		return bInps;
	}

	if (nType == QEvent::ShortcutOverride && pInps != NULL) {
		QWidget* pWidget = qobject_cast<QWidget*>(pObj);
		if (pWidget && pWidget->window() == pInps) {
			pEvent->accept();
			return true;
		}
	}
	return false;
}

}


INT32 InpdCreate()
{
	if (bDrvOkay == 0) {
		return 1;
	}

	InpdDestroy();

	pInpd = new InpdDialog();
	SetTransientForGame(pInpd);
	KeyFilterUpdate();
	pInpd->show();
	pInpd->activateWindow();
	if (!kNetGame && bAutoPause) {
		bRunPause = 1;
	}

	return 0;
}

bool InpdIsOpen()
{
	return pInpd != NULL;
}

void InpdDestroy()
{
	if (pInpd) {
		InpdDialog* p = pInpd;
		p->Shutdown();
		p->hide();
		p->deleteLater();
	}
	if (InpsDialog* p = pInps) {
		p->Shutdown();
		p->hide();
		p->deleteLater();
	}
	pInps = NULL;
	pInpc = NULL;
	pInpd = NULL;
	KeyFilterUpdate();
}

INT32 InpdUpdate()
{
	if (pInpd == NULL) {
		return 1;
	}
	pInpd->Update();
	return 0;
}

INT32 InpdListMake(INT32 bBuild)
{
	if (pInpd == NULL) {
		return 1;
	}
	pInpd->ListMake(bBuild);
	return 0;
}

INT32 InpsUpdate()
{
	if (pInps == NULL) {
		return 1;
	}
	pInps->Update();
	return 0;
}
