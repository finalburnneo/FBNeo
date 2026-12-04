#include <QDialog>
#include <QScrollArea>
#include <QGridLayout>
#include <QBoxLayout>
#include <QLabel>
#include <QSlider>
#include <QPushButton>
#include <QFileInfo>
#include <QWindow>
#include <vector>
#include <math.h>

#include "burner.h"
#include "scrn_qt.h"

namespace {

struct ShaderParamRow {
	QLabel* pValue;
	QSlider* pSlider;
	float fMin, fMax, fStep, fDefault, fOriginal, fValue;
	INT32 nSteps;
	INT32 nDecimals;
};

INT32 ShaderParamToPos(const ShaderParamRow& r, float fValue)
{
	if (r.nSteps <= 0) return 0;
	INT32 nPos = (INT32)floor((fValue - r.fMin) / r.fStep + 0.5f);
	return (nPos < 0) ? 0 : (nPos > r.nSteps) ? r.nSteps : nPos;
}

float ShaderParamFromPos(const ShaderParamRow& r, INT32 nPos)
{
	if (nPos >= r.nSteps) return r.fMax;
	float f = r.fMin + nPos * r.fStep;
	return (f > r.fMax) ? r.fMax : f;
}

}

INT32 ShaderParamsDialog()
{
	if (!VidQtShaderLoaded()) {
		return 1;
	}

	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("Shader parameters - ") + QFileInfo(QString::fromUtf8(szVidLibrashaderPreset)).fileName());
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}

	std::vector<ShaderParamRow> Rows;
	const INT32 nRows = VidQtShaderParamCount();
	Rows.resize(nRows);

	QWidget* pPanel = new QWidget();
	QGridLayout* pGrid = new QGridLayout(pPanel);

	auto ShaderParamSet = [&Rows](INT32 n, float fValue, bool bMoveSlider) {
		ShaderParamRow& r = Rows[n];
		r.fValue = fValue;
		r.pValue->setText(QString::number(fValue, 'f', r.nDecimals));
		if (bMoveSlider) {
			const QSignalBlocker Block(r.pSlider);
			r.pSlider->setValue(ShaderParamToPos(r, fValue));
		}
		VidQtShaderSetParam(n, fValue);
		PausedRedraw();
	};

	for (INT32 i = 0; i < nRows; i++) {
		ShaderParamRow& r = Rows[i];
		const char* szName = NULL;
		const char* szDesc = NULL;
		VidQtShaderGetParam(i, &szName, &szDesc, &r.fValue, &r.fMin, &r.fMax, &r.fStep, &r.fDefault);
		r.fOriginal = r.fValue;
		if (r.fStep <= 0.0f) r.fStep = (r.fMax - r.fMin) / 100.0f;
		if (r.fStep <= 0.0f) r.fStep = 1.0f;
		r.nSteps = (INT32)floor((r.fMax - r.fMin) / r.fStep + 0.5f);
		if (r.nSteps > 100000) r.nSteps = 100000;
		if (r.nSteps < 0) r.nSteps = 0;
		r.nDecimals = 0;
		float f = r.fStep;
		while (r.nDecimals < 4 && fabs(f - floor(f + 0.5f)) > 0.0001f) {
			f *= 10.0f;
			r.nDecimals++;
		}

		QLabel* pLabel = new QLabel(QString::fromUtf8(szDesc), pPanel);
		pLabel->setToolTip(QString::fromUtf8(szName));
		r.pSlider = new QSlider(Qt::Horizontal, pPanel);
		r.pSlider->setRange(0, r.nSteps);
		r.pSlider->setSingleStep(1);
		r.pSlider->setPageStep((r.nSteps >= 10) ? r.nSteps / 10 : 1);
		r.pSlider->setValue(ShaderParamToPos(r, r.fValue));
		r.pSlider->setMinimumWidth(200);
		r.pValue = new QLabel(QString::number(r.fValue, 'f', r.nDecimals), pPanel);
		r.pValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		r.pValue->setMinimumWidth(60);
		pGrid->addWidget(pLabel, i, 0);
		pGrid->addWidget(r.pSlider, i, 1);
		pGrid->addWidget(r.pValue, i, 2);

		QObject::connect(r.pSlider, &QSlider::valueChanged, &Dlg, [&Rows, i, ShaderParamSet](int nPos) {
			const float fValue = ShaderParamFromPos(Rows[i], nPos);
			if (fValue != Rows[i].fValue) {
				ShaderParamSet(i, fValue, false);
			}
		});
	}
	if (nRows == 0) {
		pGrid->addWidget(new QLabel(QStringLiteral("This shader has no parameters."), pPanel), 0, 0);
	}
	pGrid->setColumnStretch(1, 1);
	pGrid->setRowStretch(nRows, 1);

	QScrollArea* pScroll = new QScrollArea(&Dlg);
	pScroll->setWidget(pPanel);
	pScroll->setWidgetResizable(true);

	QPushButton* pDefaults = new QPushButton(QStringLiteral("&Defaults"), &Dlg);
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), &Dlg);
	pDefaults->setAutoDefault(false);
	pCancel->setAutoDefault(false);
	pOk->setDefault(true);
	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addWidget(pDefaults);
	pButtons->addStretch(1);
	pButtons->addWidget(pOk);
	pButtons->addWidget(pCancel);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addWidget(pScroll, 1);
	pLayout->addLayout(pButtons);

	QObject::connect(pDefaults, &QPushButton::clicked, &Dlg, [&Rows, ShaderParamSet] {
		for (INT32 i = 0; i < (INT32)Rows.size(); i++) {
			ShaderParamSet(i, Rows[i].fDefault, true);
		}
	});
	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&Dlg] {
		VidQtShaderSaveParams();
		Dlg.accept();
	});
	QObject::connect(pCancel, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });

	Dlg.resize(720, 560);
	if (!Rows.empty()) {
		Rows[0].pSlider->setFocus();
	} else {
		pOk->setFocus();
	}
	if (Dlg.exec() != QDialog::Accepted) {
		for (INT32 i = 0; i < (INT32)Rows.size(); i++) {
			if (Rows[i].fValue != Rows[i].fOriginal) {
				VidQtShaderSetParam(i, Rows[i].fOriginal);
			}
		}
		PausedRedraw();
	}
	return 0;
}
