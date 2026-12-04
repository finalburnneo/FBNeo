#include <QApplication>
#include <QMessageBox>

#include "burner.h"

static TCHAR* pszBufferEnglish = NULL;
static INT32 nBufferEnglishSize = 0;

INT32 FBAPopupAddText(INT32 , TCHAR* pszFormat, ...)
{
	TCHAR szString[1024] = _T("");

	va_list vaEnglish;
	va_start(vaEnglish, pszFormat);

	INT32 nLen = _vsntprintf(szString, 1024, pszFormat, vaEnglish);
	if (nLen > 1023) nLen = 1023;
	if (nLen > 0) {
		TCHAR* pszNewBuffer = (TCHAR*)realloc(pszBufferEnglish, (nLen + nBufferEnglishSize + 1) * sizeof(TCHAR));
		if (pszNewBuffer) {
			pszBufferEnglish = pszNewBuffer;
			_tcsncpy(pszBufferEnglish + nBufferEnglishSize, szString, nLen);
			nBufferEnglishSize += nLen;
			pszBufferEnglish[nBufferEnglishSize] = 0;
		}
	}

	va_end(vaEnglish);

	return 0;
}

INT32 FBAPopupDestroyText()
{
	free(pszBufferEnglish);
	pszBufferEnglish = NULL;
	nBufferEnglishSize = 0;

	return 0;
}

INT32 FBAPopupDisplay(INT32 nFlags)
{
	if (pszBufferEnglish && nBufferEnglishSize) {
		static const TCHAR* szType[] = { _T(""), _T("Error"), _T("Warning"), _T("Information") };
		INT32 nType = nFlags & 7;
		bprintf((nType == PUF_TYPE_ERROR) ? PRINT_ERROR : PRINT_NORMAL, _T("*** %s:\n%s\n"), (nType <= PUF_TYPE_INFO) ? szType[nType] : _T(""), pszBufferEnglish);

		if (!(nFlags & PUF_TYPE_LOGONLY) && qobject_cast<QApplication*>(QCoreApplication::instance())) {
			const QString szTitle = QStringLiteral(APP_TITLE " - ") + QString::fromUtf8((nType <= PUF_TYPE_INFO) ? szType[nType] : _T(""));
			const QString szText = QString::fromUtf8(pszBufferEnglish);
			QMessageBox Box((nType == PUF_TYPE_ERROR) ? QMessageBox::Critical : (nType == PUF_TYPE_WARNING) ? QMessageBox::Warning : QMessageBox::Information,
				szTitle, szText, QMessageBox::Ok);
			Box.setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
			Box.exec();
		}
	}

	FBAPopupDestroyText();

	return 1;
}
