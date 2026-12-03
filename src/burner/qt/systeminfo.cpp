#include <QDialog>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QBoxLayout>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QScreen>
#include <QSysInfo>
#include <QFile>
#include <QDir>
#include <QThread>
#include <QDateTime>
#include <QWindow>
#include <QRegularExpression>
#include <SDL3/SDL.h>
#include <unistd.h>

#include "burner.h"
#include "scrn_qt.h"

namespace {

QStringList Lines;

void AddLine(const QString& szLine)
{
	Lines << szLine;
}

void PrintInterfaceInfo(InterfaceInfo* pInfo)
{
	if (pInfo == NULL) {
		return;
	}
	if (pInfo->pszModuleName) {
		AddLine(QStringLiteral("    Selected module:    %1").arg(QString::fromUtf8(pInfo->pszModuleName)));
	}
	for (int i = 0; pInfo->ppszInterfaceSettings[i]; i++) {
		AddLine(QStringLiteral("    %1%2").arg((i == 0) ? QStringLiteral("Interface settings: ") : QStringLiteral("                    ")).arg(QString::fromUtf8(pInfo->ppszInterfaceSettings[i])));
	}
	for (int i = 0; pInfo->ppszModuleSettings[i]; i++) {
		AddLine(QStringLiteral("    %1%2").arg((i == 0) ? QStringLiteral("Module settings:    ") : QStringLiteral("                    ")).arg(QString::fromUtf8(pInfo->ppszModuleSettings[i])));
	}
}

QString ReadKey(const QString& szFile, const QString& szKey)
{
	QFile f(szFile);
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
		return QString();
	}
	const QStringList AllLines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
	for (const QString& szRaw : AllLines) {
		const QString szLine = szRaw.trimmed();
		const qsizetype n = szLine.indexOf(QRegularExpression(QStringLiteral("[:=]")));
		if (n > 0 && szLine.left(n).trimmed().compare(szKey, Qt::CaseInsensitive) == 0) {
			QString szValue = szLine.mid(n + 1).trimmed();
			if (szValue.startsWith(QLatin1Char('"')) && szValue.endsWith(QLatin1Char('"'))) szValue = szValue.mid(1, szValue.size() - 2);
			return szValue;
		}
	}
	return QString();
}

void PrintSystemInfo()
{
	AddLine(QStringLiteral("System information:"));
	AddLine(QString());

	QString szOS = ReadKey(QStringLiteral("/etc/os-release"), QStringLiteral("PRETTY_NAME"));
	if (szOS.isEmpty()) szOS = QSysInfo::prettyProductName();
	AddLine(QStringLiteral("OS:  %1 (%2 %3, %4)").arg(szOS, QSysInfo::kernelType(), QSysInfo::kernelVersion(), QSysInfo::currentCpuArchitecture()));
	AddLine(QStringLiteral("     Qt %1, %2 platform; SDL %3.%4.%5").arg(QString::fromUtf8(qVersion()), QGuiApplication::platformName())
		.arg(SDL_VERSIONNUM_MAJOR(SDL_GetVersion())).arg(SDL_VERSIONNUM_MINOR(SDL_GetVersion())).arg(SDL_VERSIONNUM_MICRO(SDL_GetVersion())));

	QString szCPU = ReadKey(QStringLiteral("/proc/cpuinfo"), QStringLiteral("model name"));
	if (szCPU.isEmpty()) szCPU = ReadKey(QStringLiteral("/proc/cpuinfo"), QStringLiteral("Model"));
	AddLine(QStringLiteral("CPU: %1, %2 threads").arg(szCPU.isEmpty() ? QStringLiteral("unknown") : szCPU).arg(QThread::idealThreadCount()));

	const QString szTotal = ReadKey(QStringLiteral("/proc/meminfo"), QStringLiteral("MemTotal"));
	const QString szAvail = ReadKey(QStringLiteral("/proc/meminfo"), QStringLiteral("MemAvailable"));
	AddLine(QString());
	AddLine(QStringLiteral("Physical RAM: %1 total, %2 available").arg(szTotal, szAvail));

	AddLine(QString());
	const QList<QScreen*> Screens = QGuiApplication::screens();
	for (qsizetype i = 0; i < Screens.size(); i++) {
		QScreen* s = Screens[i];
		AddLine(QStringLiteral("Display %1: %2 (%3 %4), %5x%6, %7 Hz, scale %8%9").arg(i + 1).arg(s->name(), s->manufacturer(), s->model())
			.arg(s->size().width() * s->devicePixelRatio(), 0, 'f', 0).arg(s->size().height() * s->devicePixelRatio(), 0, 'f', 0)
			.arg(s->refreshRate(), 0, 'f', 2).arg(s->devicePixelRatio(), 0, 'g', 3)
			.arg((ScrnGetWindow() && ScrnGetWindow()->screen() == s) ? QStringLiteral(" (FBNeo's screen)") : QString()));
	}
}

void PrintFBAInfo()
{
	InterfaceInfo* pInfo;

	AddLine(QStringLiteral(APP_TITLE " information:"));
	AddLine(QString());

	AddLine(QStringLiteral("Built on " __DATE__ ", " __TIME__ ", using GCC/Clang " __VERSION__ "."));
	AddLine(QStringLiteral("    Built for %1 CPUs.").arg(QSysInfo::buildCpuArchitecture()));
	AddLine(QStringLiteral("    Using UTF-8 for all text."));
#if defined (FBNEO_DEBUG)
	AddLine(QStringLiteral("    Debug functionality present."));
#else
	AddLine(QStringLiteral("    Debug functionality absent."));
#endif
	AddLine(QString());

	AddLine(QStringLiteral("Musashi emulation core enabled for MC680x0 family emulation."));
	AddLine(QString());

	if (bDrvOkay) {
		QString szName = QStringLiteral("Emulating %1 (%2)").arg(QString::fromUtf8(BurnDrvGetText(DRV_NAME)), QString::fromUtf8(DecorateGameName(nBurnDrvActive)));
		if (szName.size() >= 70) {
			szName = szName.left(66) + QStringLiteral("...)");
		}
		AddLine(szName);
		AddLine(QStringLiteral("    Vertical refresh is %1 Hz.").arg((double)nBurnFPS / 100, 0, 'f', 2));
		AddLine(QStringLiteral("    CPU running at %1% of normal frequency.").arg((int)((double)nBurnCPUSpeedAdjust * 100 / 256 + 0.5)));
		AddLine(QString());
	} else {
		AddLine(QStringLiteral("Not emulating any game."));
		AddLine(QString());
	}

	if ((pInfo = VidGetInfo()) != NULL) {
		AddLine(QStringLiteral("Video settings:"));
		PrintInterfaceInfo(pInfo);
	}
	AddLine(QString());

	if ((pInfo = AudGetInfo()) != NULL) {
		AddLine(QStringLiteral("Audio settings:"));
		PrintInterfaceInfo(pInfo);
	}
	AddLine(QString());

	if ((pInfo = InputGetInfo()) != NULL) {
		AddLine(QStringLiteral("Input settings:"));
		PrintInterfaceInfo(pInfo);
	}
}

void PrintProcessInfo()
{
	AddLine(QStringLiteral("Process information:"));
	AddLine(QString());
	AddLine(QStringLiteral("    Process ID %1, %2 threads").arg(getpid()).arg(ReadKey(QStringLiteral("/proc/self/status"), QStringLiteral("Threads"))));
	AddLine(QStringLiteral("    Memory in use: %1 (peak %2)").arg(ReadKey(QStringLiteral("/proc/self/status"), QStringLiteral("VmRSS")), ReadKey(QStringLiteral("/proc/self/status"), QStringLiteral("VmHWM"))));
	AddLine(QStringLiteral("    Application directory: %1").arg(QDir::currentPath()));
}

const char* szRule = "----------------------------------------------------------------------";

}

int SystemInfoCreate()
{
	Lines.clear();
	AddLine(QStringLiteral(APP_TITLE " v%1 system information (%2).").arg(QString::fromUtf8(szAppBurnVer), QDateTime::currentDateTime().toString(QStringLiteral("ddd MMM d hh:mm:ss yyyy"))));
	AddLine(QString());
	AddLine(QString::fromUtf8(szRule));
	AddLine(QString());
	PrintSystemInfo();
	AddLine(QString());
	AddLine(QString::fromUtf8(szRule));
	AddLine(QString());
	PrintFBAInfo();
	AddLine(QString());
	AddLine(QString::fromUtf8(szRule));
	AddLine(QString());
	PrintProcessInfo();
	AddLine(QString());
	AddLine(QString::fromUtf8(szRule));
	const QString szText = Lines.join(QLatin1Char('\n'));

	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("FB Neo system information report"));
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
	QPlainTextEdit* pEdit = new QPlainTextEdit(&Dlg);
	pEdit->setReadOnly(true);
	pEdit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	pEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
	pEdit->setPlainText(szText);
	QPushButton* pSave = new QPushButton(QStringLiteral("Save..."), &Dlg);
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	pSave->setAutoDefault(false);
	pOk->setDefault(true);
	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addStretch(1);
	pButtons->addWidget(pSave);
	pButtons->addWidget(pOk);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addWidget(pEdit, 1);
	pLayout->addLayout(pButtons);

	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.accept(); });
	QObject::connect(pSave, &QPushButton::clicked, &Dlg, [&Dlg, szText] {
		const QString szFile = QFileDialog::getSaveFileName(&Dlg, QStringLiteral("Save system information"),
			QDir::current().filePath(QStringLiteral("fbneo system information.txt")), QStringLiteral("Text files (*.txt)"));
		if (!szFile.isEmpty()) {
			QFile f(szFile);
			if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
				f.write(szText.toUtf8());
				f.write("\n");
			}
		}
	});

	Dlg.resize(760, 560);
	Dlg.exec();
	return 0;
}
