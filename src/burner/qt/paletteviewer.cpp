#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QBoxLayout>
#include <QPainter>
#include <QMouseEvent>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"

namespace {

int nPalettePosition;
int nPaletteEntries;

int is_CapcomCPS1or2()
{
	UINT32 cap =
		((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_CAPCOM_CPS1) ||
		((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_CAPCOM_CPS1_QSOUND) ||
		((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_CAPCOM_CPS1_GENERIC) ||
		((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_CAPCOM_CPSCHANGER) ||
		((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_CAPCOM_CPS2);

	return cap != 0;
}

QColor PaletteColour(int nIndex)
{
	int Colour, r, g, b;

	if (is_CapcomCPS1or2()) {
		Colour = pBurnDrvPalette[nIndex ^ 0xf];
	} else {
		Colour = pBurnDrvPalette[nIndex];
	}

	if (nVidImageDepth < 16 || (BurnDrvGetFlags() & BDF_16BIT_ONLY)) {
		r = (Colour & 0x7c00) >> 7;
		g = (Colour & 0x03e0) >> 2;
		b = (Colour & 0x001f) << 3;
	} else
	if (nVidImageDepth == 16) {
		r = (Colour & 0xf800) >> 8;
		g = (Colour & 0x07e0) >> 3;
		b = (Colour & 0x001f) << 3;
	} else {
		r = (Colour & 0xff0000) >> 16;
		g = (Colour & 0x00ff00) >> 8;
		b = (Colour & 0x0000ff);
	}

	return QColor(r, g, b);
}

class PaletteGrid : public QWidget
{
public:
	std::function<void(int)> OnClick;

	PaletteGrid(QWidget* pParent) : QWidget(pParent)
	{
		setMinimumSize(Cell() * 16 + Left() + 4, Cell() * 17 + 4);
	}

	int Cell() const { return fontMetrics().height() + 8; }
	int Left() const { return fontMetrics().horizontalAdvance(QStringLiteral("00000")) + 8; }

	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		const int c = Cell(), l = Left();
		p.setPen(palette().color(QPalette::WindowText));
		for (int i = 0; i < 16; i++) {
			p.drawText(QRect(l + i * c, 0, c, c), Qt::AlignCenter, QString::number(i, 16).toUpper());
			p.drawText(QRect(0, c + i * c, l - 4, c), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("%1").arg(nPalettePosition + i * 16, 5, 16, QLatin1Char('0')).toUpper());
		}
		for (int y = 0; y < 16; y++) {
			for (int x = 0; x < 16; x++) {
				const int n = nPalettePosition + y * 16 + x;
				if (n >= nPaletteEntries) continue;
				p.fillRect(QRect(l + x * c + 1, c + y * c + 1, c - 2, c - 2), PaletteColour(n));
			}
		}
	}

	void mousePressEvent(QMouseEvent* pEvent) override
	{
		const int c = Cell(), l = Left();
		const int x = (int)(pEvent->position().x() - l) / c, y = (int)(pEvent->position().y() - c) / c;
		if (pEvent->position().x() < l || pEvent->position().y() < c || x < 0 || x > 15 || y < 0 || y > 15) return;
		const int n = nPalettePosition + y * 16 + x;
		if (n < nPaletteEntries && OnClick) OnClick(n);
	}
};

}

int PaletteViewerDialogCreate()
{
	if (pBurnDrvPalette == NULL) {
		bprintf(PRINT_IMPORTANT, _T("No DrvPalette associated with this game.\n"));
		return 1;
	}

	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("Palette Viewer"));
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}

	nPaletteEntries = BurnDrvGetPaletteEntries();
	nPalettePosition = 0x0000;

	PaletteGrid* pGrid = new PaletteGrid(&Dlg);
	QLabel* pSelected = new QLabel(QStringLiteral("Selected color: "), &Dlg);
	QPushButton* pPrev = new QPushButton(QStringLiteral("Previous..."), &Dlg);
	QPushButton* pNext = new QPushButton(QStringLiteral("Next..."), &Dlg);
	QPushButton* pClose = new QPushButton(QStringLiteral("Close"), &Dlg);
	pPrev->setAutoDefault(false);
	pNext->setAutoDefault(false);
	pClose->setDefault(true);

	QVBoxLayout* pSide = new QVBoxLayout();
	pSide->addWidget(pPrev);
	pSide->addWidget(pNext);
	pSide->addStretch(1);
	pSide->addWidget(pClose);
	QHBoxLayout* pTop = new QHBoxLayout();
	pTop->addWidget(pGrid, 1);
	pTop->addLayout(pSide);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addLayout(pTop);
	pLayout->addWidget(pSelected);

	pGrid->OnClick = [pSelected](int n) {
		const QColor c = PaletteColour(n);
		pSelected->setText(QStringLiteral("Selected colour: #%1  RGB #%2%3%4").arg(n, 0, 16).toUpper()
			.arg(c.red(), 2, 16, QLatin1Char('0')).arg(c.green(), 2, 16, QLatin1Char('0')).arg(c.blue(), 2, 16, QLatin1Char('0')));
	};
	QObject::connect(pPrev, &QPushButton::clicked, &Dlg, [pGrid] {
		nPalettePosition -= 0x100;
		if (nPalettePosition < 0) nPalettePosition = nPaletteEntries - 0x100;
		if (nPalettePosition < 0) nPalettePosition = 0x0000;
		pGrid->update();
	});
	QObject::connect(pNext, &QPushButton::clicked, &Dlg, [pGrid] {
		nPalettePosition += 0x100;
		if (nPalettePosition >= nPaletteEntries) nPalettePosition = 0x0000;
		pGrid->update();
	});
	QObject::connect(pClose, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });

	if (bDrvOkay) {
		if (!kNetGame && bAutoPause) { bRunPause = 1; PausedRedraw(); }
		AudSoundStop();
	}
	Dlg.exec();
	nPalettePosition = 0;
	nPaletteEntries = 0;
	if (bDrvOkay) {
		if(!bAltPause && bRunPause) bRunPause = 0;
		AudSoundPlay();
	}

	return 0;
}
