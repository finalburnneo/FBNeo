#include <QFileDialog>
#include <QDir>
#include <QStringDecoder>
#include <iconv.h>
#include <string>
#include <unordered_map>

#include "burner.h"

TCHAR szGamelistLocalisationTemplate[MAX_PATH] = _T("");
bool nGamelistLocalisationActive = false;

static std::unordered_map<std::string, std::string> LocalisedNames;

static std::string CodePageToUtf8(const std::string& szLine, INT32 nCodePage)
{
	if (nCodePage == 0 || nCodePage == 65001) {
		QStringDecoder Utf8(QStringDecoder::Utf8);
		const QString s = Utf8(QByteArray::fromStdString(szLine));
		if (!Utf8.hasError()) {
			return szLine;
		}
		if (nCodePage == 65001) {
			return s.toStdString();
		}
		nCodePage = 1252;
	}

	char szFrom[16];
	snprintf(szFrom, sizeof(szFrom), "CP%d", nCodePage);
	iconv_t cd = iconv_open("UTF-8", szFrom);
	if (cd == (iconv_t)-1) {
		return szLine;
	}
	std::string szOut(szLine.size() * 4 + 4, '\0');
	char* pIn = const_cast<char*>(szLine.data());
	size_t nIn = szLine.size();
	char* pOut = szOut.data();
	size_t nOut = szOut.size();
	while (nIn > 0) {
		if (iconv(cd, &pIn, &nIn, &pOut, &nOut) == (size_t)-1) {
			if (errno == EILSEQ || errno == EINVAL) {
				pIn++;
				nIn--;
				continue;
			}
			break;
		}
	}
	iconv_close(cd);
	szOut.resize(szOut.size() - nOut);
	return szOut;
}

void BurnerDoGameListLocalisation()
{
	LocalisedNames.clear();

	if (!nGamelistLocalisationActive) return;

	FILE* fp = _tfopen(szGamelistLocalisationTemplate, _T("rt"));
	if (fp == NULL) {
		return;
	}

	INT32 nCodePage = 0;
	char* pszLine = NULL;
	size_t nSize = 0;
	ssize_t nLen;
	while ((nLen = getline(&pszLine, &nSize, fp)) >= 0) {
		if (pszLine[0] == '/' && pszLine[1] == '/') {
			continue;
		}

		while (nLen > 0 && (pszLine[nLen - 1] == '\n' || pszLine[nLen - 1] == '\r')) {
			pszLine[--nLen] = 0;
		}

		if (!strncmp(pszLine, "codepage=", 9)) {
			nCodePage = atoi(pszLine + 9);
			continue;
		}

		std::string szShort, szLong;
		INT32 nTokenPos = 0;
		for (char* pTok = strtok(pszLine, "\t"); pTok; pTok = strtok(NULL, "\t")) {
			if (nTokenPos == 0) szShort = pTok;
			if (nTokenPos == 1) szLong = pTok;
			nTokenPos++;
		}
		if (!szShort.empty() && !szLong.empty()) {
			LocalisedNames[szShort] = CodePageToUtf8(szLong, nCodePage);
		}
	}
	free(pszLine);
	fclose(fp);

	bprintf(PRINT_NORMAL, _T("  * Gamelist language: %d titles from %s\n"), (INT32)LocalisedNames.size(), szGamelistLocalisationTemplate);
}

void BurnerExitGameListLocalisation()
{
	LocalisedNames.clear();
}

const TCHAR* BurnerGameListLocalisedName()
{
	if (LocalisedNames.empty() || nBurnDrvActive >= nBurnDrvCount) {
		return NULL;
	}
	const char* szName = BurnDrvGetTextA(DRV_NAME);
	if (szName == NULL) {
		return NULL;
	}
	auto it = LocalisedNames.find(szName);
	return (it != LocalisedNames.end()) ? it->second.c_str() : NULL;
}

TCHAR* BurnDrvGetFullNameLocalised(UINT32 nFlags)
{
	if (!(nFlags & (DRV_ASCIIONLY | DRV_NEXTNAME))) {
		const TCHAR* pszRomData = RomDataGetFullName();
		if (pszRomData) {
			return (TCHAR*)pszRomData;
		}
		const TCHAR* pszName = BurnerGameListLocalisedName();
		if (pszName) {
			return (TCHAR*)pszName;
		}
	}
	return BurnDrvGetText(nFlags | DRV_FULLNAME);
}

static void BurnerGameListCreateTemplate()
{
	unsigned int nOldDrvSelect = nBurnDrvActive;

	FILE* fp = _tfopen(szGamelistLocalisationTemplate, _T("wt"));
	if (fp) {
		_ftprintf(fp, _T("// game list translation template for FinalBurn Neo version 0x%06X\n\n"), nBurnVer);
		_ftprintf(fp, _T("// codepage=1252\n\n"));

		for (unsigned int i = 0; i < nBurnDrvCount; i++) {
			nBurnDrvActive = i;
			_ftprintf(fp, _T("%s\t%s\n"), BurnDrvGetText(DRV_NAME), BurnDrvGetText(DRV_ASCIIONLY | DRV_FULLNAME));
		}

		fclose(fp);
	}

	nBurnDrvActive = nOldDrvSelect;
}


static QString GltFilter()
{
	return QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_LOCAL_GL_FILTER, true)) + QStringLiteral(" (*.glt)");
}

static QString GltStart()
{
	return QDir(QStringLiteral("config/localisation")).absoluteFilePath(QStringLiteral("template.glt"));
}

int FBALocaliseGamelistLoadTemplate()
{
	int bOldPause = bRunPause;
	bRunPause = 1;
	QString szFile = QFileDialog::getOpenFileName(NULL, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_LOCAL_GL_SELECT, true)), GltStart(), GltFilter());
	bRunPause = bOldPause;

	if (szFile.isEmpty()) {
		return 1;
	}

	_tcsncpy(szGamelistLocalisationTemplate, szFile.toUtf8().constData(), MAX_PATH - 1);
	szGamelistLocalisationTemplate[MAX_PATH - 1] = 0;
	nGamelistLocalisationActive = true;
	BurnerDoGameListLocalisation();

	return 0;
}

int FBALocaliseGamelistCreateTemplate()
{
	int bOldPause = bRunPause;
	bRunPause = 1;
	QString szFile = QFileDialog::getSaveFileName(NULL, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_LOCAL_GL_CREATE, true)), GltStart(), GltFilter());
	bRunPause = bOldPause;

	if (szFile.isEmpty()) {
		return 1;
	}
	if (QFileInfo(szFile).suffix().isEmpty()) {
		szFile += QStringLiteral(".glt");
	}

	_tcsncpy(szGamelistLocalisationTemplate, szFile.toUtf8().constData(), MAX_PATH - 1);
	szGamelistLocalisationTemplate[MAX_PATH - 1] = 0;
	BurnerGameListCreateTemplate();

	return 0;
}

int FBALocaliseGamelistReset()
{
	szGamelistLocalisationTemplate[0] = _T('\0');
	nGamelistLocalisationActive = false;
	BurnerDoGameListLocalisation();
	return 0;
}
