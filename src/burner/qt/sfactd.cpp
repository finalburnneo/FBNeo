#include <QDialog>
#include <QCheckBox>
#include <QPushButton>
#include <QGroupBox>
#include <QGridLayout>
#include <QBoxLayout>
#include <QKeyEvent>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"

static bool bShotsFactory = false;

static void ToggleLayer(UINT8 thisLayer)
{
	nBurnLayer ^= thisLayer;
	VidRedraw();
	VidPaint(0);
}

static void ToggleSprite(UINT8 PriNum)
{
	nSpriteEnable ^= PriNum;
	VidRedraw();
	VidPaint(0);
}

namespace {

class SFactDialog : public QDialog
{
public:
	QCheckBox* pKeep = NULL;
	QCheckBox* pLayer[4] = {};
	QCheckBox* pSprite[8] = {};

	SFactDialog() : QDialog(NULL)
	{
		setWindowTitle(QStringLiteral("Shots Factory"));

		QGroupBox* pShow = new QGroupBox(QStringLiteral("Show"), this);
		QGridLayout* pGrid = new QGridLayout(pShow);
		for (INT32 i = 0; i < 4; i++) {
			pLayer[i] = new QCheckBox(QStringLiteral("Layer &%1").arg(i + 1), pShow);
			pGrid->addWidget(pLayer[i], i, 0);
			connect(pLayer[i], &QCheckBox::clicked, this, [this, i] { ToggleLayer(1 << i); Update(); });
		}
		for (INT32 i = 0; i < 8; i++) {
			pSprite[i] = new QCheckBox(QStringLiteral("Sprite Priority %1").arg(i + 1), pShow);
			pGrid->addWidget(pSprite[i], i & 3, 1 + (i >> 2));
			connect(pSprite[i], &QCheckBox::clicked, this, [this, i] { ToggleSprite(1 << i); Update(); });
		}

		pKeep = new QCheckBox(QStringLiteral("Keep"), this);
		QPushButton* pAdvance = new QPushButton(QStringLiteral("&Advance Frame"), this);
		QPushButton* pCapture = new QPushButton(QStringLiteral("&Capture"), this);
		QPushButton* pOk = new QPushButton(QStringLiteral("OK"), this);
		pAdvance->setAutoDefault(false);
		pOk->setAutoDefault(false);
		pCapture->setDefault(true);

		QHBoxLayout* pButtons = new QHBoxLayout();
		pButtons->addWidget(pKeep);
		pButtons->addWidget(pAdvance);
		pButtons->addWidget(pCapture);
		pButtons->addWidget(pOk);
		QVBoxLayout* pLayout = new QVBoxLayout(this);
		pLayout->addWidget(pShow);
		pLayout->addLayout(pButtons);

		connect(pKeep, &QCheckBox::clicked, this, [this] { Update(); });
		connect(pAdvance, &QPushButton::clicked, this, [] { FrameAdvance(); });
		connect(pCapture, &QPushButton::clicked, this, [this] {
			if (bDrvOkay) {
				MakeScreenShot(0);
				Update();
			}
		});
		connect(pOk, &QPushButton::clicked, this, [this] { accept(); });

		Update();
	}

	void Update()
	{
		for (INT32 i = 0; i < 4; i++) pLayer[i]->setChecked(nBurnLayer & (1 << i));
		for (INT32 i = 0; i < 8; i++) pSprite[i]->setChecked(nSpriteEnable & (1 << i));
	}

	static void FrameAdvance()
	{
		RunFrame(1, 0);
		VidPaint(0);
	}

	void keyPressEvent(QKeyEvent* pEvent) override
	{
		if (pEvent->key() == Qt::Key_F1) {
			FrameAdvance();
			return;
		}
		QDialog::keyPressEvent(pEvent);
	}
};

}

INT32 SFactdCreate()
{
	if (bShotsFactory || !bDrvOkay) {
		return 1;
	}

	bShotsFactory = true;
	const INT32 bOldPause = bRunPause;
	bRunPause = 1;
	AudBlankSound();

	{
		SFactDialog Dlg;
		ScrnPrepareDialog(&Dlg);
		if (Dlg.windowHandle() && ScrnGetWindow()) {
			Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
		}
		Dlg.exec();

		if (!Dlg.pKeep->isChecked()) {
			nBurnLayer = 0xff;
			nSpriteEnable = 0xff;
		}
	}

	bShotsFactory = false;
	bRunPause = bOldPause;
	GameInpCheckMouse();
	return 0;
}
