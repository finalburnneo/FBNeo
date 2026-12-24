#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QScrollBar>
#include <QBoxLayout>
#include <QFileDialog>
#include <QMessageBox>
#include <QDesktopServices>
#include <QUrl>
#include <QDir>
#include <QFileInfo>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QCloseEvent>
#include <QWindow>
#include <QGuiApplication>
#include <QMenuBar>
#include <QMenu>
#include <QFontDialog>

#include "burner.h"
#include "scrn_qt.h"

namespace {

class LuaConsoleDialog : public QDialog
{
public:
	QLineEdit* pPath;
	QPushButton* pBrowse;
	QPushButton* pEdit;
	QPushButton* pStop;
	QPushButton* pRun;
	QPlainTextEdit* pConsole;
	bool bClosing = false;

	LuaConsoleDialog();

	void Run()
	{
		FBA_LoadLuaCode(pPath->text().toUtf8().constData());
	}

	void Stop()
	{
		FBA_LuaStop();
	}

	void Browse()
	{
		if (!pBrowse->isEnabled()) {
			return;
		}
		AudBlankSound();
		const QString szFile = QFileDialog::getOpenFileName(this, QStringLiteral("Open"), QDir(QStringLiteral("support/lua")).absolutePath(),
			QStringLiteral("Lua scripts (*.lua);;All files (*)"));
		if (!szFile.isEmpty()) {
			pPath->setText(szFile);
		}
	}

	void Print(const char* pszText)
	{
		QString szText = QString::fromUtf8(pszText);
		szText.remove(QLatin1Char('\r'));

		QTextCursor Cursor(pConsole->document());
		if (pConsole->document()->characterCount() >= 250000) {
			Cursor.setPosition(0);
			Cursor.setPosition(pConsole->document()->characterCount() / 2, QTextCursor::KeepAnchor);
			Cursor.removeSelectedText();
		}
		Cursor.movePosition(QTextCursor::End);
		Cursor.insertText(szText);
		pConsole->verticalScrollBar()->setValue(pConsole->verticalScrollBar()->maximum());
	}

	void OnStart()
	{
		pBrowse->setEnabled(false);
		pStop->setEnabled(true);
		pRun->setText(QStringLiteral("Restart"));
		pConsole->clear();
	}

	void OnStop()
	{
		raise();
		pBrowse->setEnabled(true);
		pStop->setEnabled(false);
		pRun->setText(QStringLiteral("Run"));
	}

	void CloseConsole();

protected:
	void closeEvent(QCloseEvent* pEvent) override
	{
		CloseConsole();
		pEvent->accept();
	}

	void reject() override
	{
		CloseConsole();
	}

	void dragEnterEvent(QDragEnterEvent* pEvent) override
	{
		if (pEvent->mimeData()->hasUrls()) {
			pEvent->acceptProposedAction();
		}
	}

	void dropEvent(QDropEvent* pEvent) override
	{
		const QList<QUrl> Urls = pEvent->mimeData()->urls();
		if (!Urls.isEmpty() && Urls.first().isLocalFile()) {
			pPath->setText(Urls.first().toLocalFile());
			pEvent->acceptProposedAction();
		}
	}
};

LuaConsoleDialog* pLuaConsole = NULL;

LuaConsoleDialog::LuaConsoleDialog() : QDialog(NULL)
{
	setWindowTitle(QStringLiteral("Lua Script"));
	setAcceptDrops(true);

	pPath = new QLineEdit(this);
	pBrowse = new QPushButton(QStringLiteral("Browse..."), this);
	pEdit = new QPushButton(QStringLiteral("Edit"), this);
	pStop = new QPushButton(QStringLiteral("Stop"), this);
	pRun = new QPushButton(QStringLiteral("Run"), this);
	pConsole = new QPlainTextEdit(this);
	pConsole->setReadOnly(true);
	pConsole->setMaximumBlockCount(0);
	for (QPushButton* pButton : { pBrowse, pEdit, pStop, pRun }) {
		pButton->setAutoDefault(false);
	}

	QVBoxLayout* pMain = new QVBoxLayout(this);
	QMenuBar* pMenuBar = new QMenuBar(this);
	QMenu* pConsoleMenu = pMenuBar->addMenu(QStringLiteral("Console"));
	pConsoleMenu->addAction(QStringLiteral("&Font..."), this, [this] {
		bool bOk = false;
		const QFont Font = QFontDialog::getFont(&bOk, pConsole->font(), this);
		if (bOk) {
			pConsole->setFont(Font);
		}
	});
	pConsoleMenu->addAction(QStringLiteral("Clear"), this, [this] { pConsole->clear(); });
	pMain->setMenuBar(pMenuBar);
	pMain->addWidget(new QLabel(QStringLiteral("Script File"), this));
	pMain->addWidget(pPath);
	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addWidget(pBrowse);
	pButtons->addWidget(pEdit);
	pButtons->addStretch(1);
	pButtons->addWidget(pStop);
	pButtons->addWidget(pRun);
	pMain->addLayout(pButtons);
	pMain->addWidget(new QLabel(QStringLiteral("Output Console"), this));
	pMain->addWidget(pConsole, 1);

	if (const char* pszName = FBA_GetLuaScriptName()) {
		pPath->setText(QString::fromUtf8(pszName));
	}

	connect(pRun, &QPushButton::clicked, this, [this] { Run(); });
	connect(pStop, &QPushButton::clicked, this, [this] { Stop(); });
	connect(pBrowse, &QPushButton::clicked, this, [this] { Browse(); });
	connect(pEdit, &QPushButton::clicked, this, [this] {
		const QString szFile = pPath->text();
		if (!szFile.isEmpty()) {
			QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(szFile).absoluteFilePath()));
		}
	});

	resize(540, 320);
}

void LuaConsoleDialog::CloseConsole()
{
	if (bClosing) {
		return;
	}
	bClosing = true;
	FBA_LuaStop();
	if (pLuaConsole == this) {
		pLuaConsole = NULL;
	}
	hide();
	deleteLater();
}

}

void QtLuaMessage(const char* pszText, const char* pszTitle)
{
	AudBlankSound();
	QMessageBox::critical(pLuaConsole ? static_cast<QWidget*>(pLuaConsole) : NULL, QString::fromUtf8(pszTitle), QString::fromUtf8(pszText ? pszText : ""));
}

const char* QtLuaPopup(const char* pszText, const char* pszTitle, int nType, int nIcon)
{
	static const QMessageBox::Icon Icons[] = { QMessageBox::Information, QMessageBox::Question, QMessageBox::Warning, QMessageBox::Critical };
	static const QMessageBox::StandardButtons Buttons[] = {
		QMessageBox::Ok,
		QMessageBox::Yes | QMessageBox::No,
		QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
		QMessageBox::Ok | QMessageBox::Cancel,
		QMessageBox::Abort | QMessageBox::Retry | QMessageBox::Ignore,
	};
	if (nType < 0 || nType > 4) nType = 0;
	if (nIcon < 0 || nIcon > 3) nIcon = 0;

	AudBlankSound();
	QMessageBox Box(Icons[nIcon], QString::fromUtf8(pszTitle), QString::fromUtf8(pszText ? pszText : ""), Buttons[nType], pLuaConsole);
	switch (Box.exec()) {
		case QMessageBox::Cancel:	return "cancel";
		case QMessageBox::Abort:	return "abort";
		case QMessageBox::Retry:	return "retry";
		case QMessageBox::Ignore:	return "ignore";
		case QMessageBox::Yes:		return "yes";
		case QMessageBox::No:		return "no";
		default:					return nType == 0 || nType == 3 ? "ok" : "cancel";
	}
}

bool QtLuaAskKill()
{
	AudBlankSound();
	return QMessageBox::question(pLuaConsole, QStringLiteral("Lua Script Gone Nuts?"),
		QStringLiteral("The Lua script running has been running a long time. It may have gone crazy. Kill it?\n\n(No = don't check anymore either)"),
		QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes;
}

void QtLuaConsolePrint(INT64, const char* pszText)
{
	if (pLuaConsole && pszText) {
		pLuaConsole->Print(pszText);
	}
}

void QtLuaOnStart(INT64)
{
	if (pLuaConsole) {
		pLuaConsole->OnStart();
	}
}

void QtLuaOnStop(INT64)
{
	if (pLuaConsole && !pLuaConsole->bClosing) {
		pLuaConsole->OnStop();
	}
}

bool QtLuaConsoleIsOpen()
{
	return pLuaConsole != NULL;
}

bool LuaConsoleIsOpen()
{
	return pLuaConsole != NULL;
}

void ScrnInitLua()
{
	if (pLuaConsole == NULL) {
		InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
		pLuaConsole = new LuaConsoleDialog();
		ScrnPrepareDialog(pLuaConsole);
		if (pLuaConsole->windowHandle() && ScrnGetWindow()) {
			pLuaConsole->windowHandle()->setTransientParent(ScrnGetTopWindow());
		}
		pLuaConsole->show();
	} else {
		pLuaConsole->raise();
		pLuaConsole->activateWindow();
	}
}

void ScrnExitLua()
{
	if (pLuaConsole) {
		pLuaConsole->CloseConsole();
	}
	pLuaConsole = NULL;
}

void LuaConsoleCommand(INT32 nAction)
{
	if (pLuaConsole == NULL) {
		return;
	}
	switch (nAction) {
		case HOTKEY_ACT_LUA_CLOSE:	pLuaConsole->CloseConsole();	break;
		case HOTKEY_ACT_LUA_RUN:	pLuaConsole->Run();				break;
		case HOTKEY_ACT_LUA_STOP:	pLuaConsole->Stop();			break;
		case HOTKEY_ACT_LUA_BROWSE:	pLuaConsole->Browse();			break;
	}
}
