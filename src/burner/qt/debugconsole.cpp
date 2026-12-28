#include <QApplication>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QScrollBar>
#include <QThread>

#include "burner.h"

#include <unistd.h>
#include <stdio.h>

#if defined (FBNEO_DEBUG)

static QPlainTextEdit* pDebugConsole = NULL;
static bool bDebugConsoleTerminal = false;

static QColor DebugConsoleColour(INT32 nColour)
{
	switch (nColour) {
		case DEBUGCONSOLE_UI:		return QColor(0x80, 0x80, 0x80);
		case DEBUGCONSOLE_BRIGHT:	return QColor(0xFF, 0xFF, 0xFF);
		case DEBUGCONSOLE_ERROR:	return QColor(0xFF, 0xFF, 0x00);
		case DEBUGCONSOLE_NORMAL:	return QColor(0x00, 0xFF, 0x00);
		default:					return QColor(0xC0, 0xC0, 0xC0);
	}
}

static const char* DebugConsoleAnsi(INT32 nColour)
{
	switch (nColour) {
		case DEBUGCONSOLE_UI:		return "\033[90m";
		case DEBUGCONSOLE_BRIGHT:	return "\033[97m";
		case DEBUGCONSOLE_ERROR:	return "\033[93m";
		case DEBUGCONSOLE_NORMAL:	return "\033[92m";
		default:					return "\033[37m";
	}
}

static void DebugConsoleAppend(INT32 nColour, const QString& szText)
{
	if (pDebugConsole == NULL) {
		return;
	}
	QScrollBar* pBar = pDebugConsole->verticalScrollBar();
	const bool bAtEnd = pBar->value() == pBar->maximum();

	QTextCharFormat Format;
	Format.setForeground(DebugConsoleColour(nColour));
	QTextCursor Cursor(pDebugConsole->document());
	Cursor.movePosition(QTextCursor::End);
	Cursor.insertText(szText, Format);

	if (bAtEnd) {
		pBar->setValue(pBar->maximum());
	}
}

void QtDebugConsoleOpen()
{
	if (isatty(STDERR_FILENO)) {
		bDebugConsoleTerminal = true;
		return;
	}
	if (pDebugConsole) {
		return;
	}

	pDebugConsole = new QPlainTextEdit();
	pDebugConsole->setWindowTitle(QStringLiteral(APP_TITLE " Debug console"));
	pDebugConsole->setReadOnly(true);
	pDebugConsole->setMaximumBlockCount(1000);
	pDebugConsole->setUndoRedoEnabled(false);
	QFont Font(QStringLiteral("monospace"));
	Font.setStyleHint(QFont::TypeWriter);
	Font.setFixedPitch(true);
	pDebugConsole->setFont(Font);

	QPalette Palette = pDebugConsole->palette();
	Palette.setColor(QPalette::Base, Qt::black);
	Palette.setColor(QPalette::Text, DebugConsoleColour(DEBUGCONSOLE_TEXT));
	pDebugConsole->setPalette(Palette);

	const QFontMetrics Metrics(pDebugConsole->font());
	pDebugConsole->resize(Metrics.horizontalAdvance(QLatin1Char('M')) * 80 + pDebugConsole->verticalScrollBar()->sizeHint().width() + 8, Metrics.lineSpacing() * 25 + 8);
	pDebugConsole->show();
}

void QtDebugConsoleWrite(INT32 nColour, const char* pszText)
{
	if (bDebugConsoleTerminal) {
		fprintf(stderr, "%s%s\033[0m", DebugConsoleAnsi(nColour), pszText);
		fflush(stderr);
		return;
	}
	if (pDebugConsole == NULL || qApp == NULL) {
		return;
	}

	const QString szText = QString::fromUtf8(pszText);
	if (QThread::currentThread() != qApp->thread()) {
		QMetaObject::invokeMethod(qApp, [nColour, szText] { DebugConsoleAppend(nColour, szText); }, Qt::QueuedConnection);
		return;
	}
	DebugConsoleAppend(nColour, szText);
}

void QtDebugConsoleClose()
{
	bDebugConsoleTerminal = false;
	delete pDebugConsole;
	pDebugConsole = NULL;
}

#endif
