#include <QApplication>
#include <QLoggingCategory>
#include <QTimer>
#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QStringList>
#include <QStandardPaths>
#include <QIcon>
#include <QSaveFile>
#include <QBuffer>
#include <QPixmap>

#include "burner.h"
#include "inp_qt.h"
#include "scrn_qt.h"
#include "menu_qt.h"
#include "cdlist.h"

#include <unistd.h>
#include <vector>
#include <sys/stat.h>
#include <time.h>

static void WriteIfChanged(const QString& szPath, const QByteArray& Data)
{
	QFile Old(szPath);
	if (Old.open(QIODevice::ReadOnly) && Old.readAll() == Data) {
		return;
	}
	Old.close();
	QDir().mkpath(QFileInfo(szPath).absolutePath());
	QSaveFile File(szPath);
	if (File.open(QIODevice::WriteOnly)) {
		File.write(Data);
		File.commit();
	}
}

static QByteArray DesktopEntryTemplate(const QByteArray& Data)
{
	QByteArray Out;
	for (const QByteArray& szLine : Data.split('\n')) {
		if (!szLine.startsWith("Exec=") && !szLine.startsWith("Icon=")) {
			Out += szLine + '\n';
		}
	}
	return Out;
}

static void InstallDesktopEntry()
{
	const QString szData = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
	if (szData.isEmpty()) {
		return;
	}

	const QString szDesktop = szData + QStringLiteral("/applications/fbneo.desktop");
	const QString szIcon = szData + QStringLiteral("/icons/hicolor/128x128/apps/fbneo.png");
	QString szExec = QCoreApplication::applicationFilePath();
	szExec.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\"")).replace(QLatin1Char('$'), QStringLiteral("\\$")).replace(QLatin1Char('`'), QStringLiteral("\\`")).replace(QLatin1Char('%'), QStringLiteral("%%"));
	const QByteArray szEntry = QStringLiteral(
		"[Desktop Entry]\n"
		"Type=Application\n"
		"Name=FinalBurn Neo\n"
		"Comment=Arcade and console emulator\n"
		"Exec=\"%1\" %f\n"
		"Icon=%2\n"
		"Terminal=false\n"
		"Categories=Game;Emulator;\n"
		"StartupWMClass=fbneo\n").arg(szExec, szIcon).toUtf8();

	QFile Old(szDesktop);
	if (Old.open(QIODevice::ReadOnly) && DesktopEntryTemplate(Old.readAll()) != DesktopEntryTemplate(szEntry)) {
		return;
	}
	Old.close();

	const QIcon Icon = QtAppIcon();
	if (!Icon.isNull()) {
		QByteArray Png;
		QBuffer Buffer(&Png);
		Buffer.open(QIODevice::WriteOnly);
		Icon.pixmap(128, 128).save(&Buffer, "PNG");
		WriteIfChanged(szIcon, Png);
	}

	WriteIfChanged(szDesktop, szEntry);
}

static void CheatScriptOutput(const char* pszText)
{
	VidSNewTinyMsg(pszText, 0, 5, 5);
}

INT32 nAppVirtualFps = 6000;
TCHAR szAppBurnVer[16] = _T("");
INT32 nCmdOptUsed = 0;
bool bQuietLoading = false;
bool bDontInitMedia = false;
bool bAlwaysProcessKeyboardInput = false;

#if defined (FBNEO_DEBUG)
static const TCHAR* AppFixFormat(const TCHAR* pszFormat, TCHAR* pszOut, size_t nOutSize)
{
	if (pszFormat == NULL || strpbrk(pszFormat, "SC") == NULL) {
		return pszFormat;
	}

	size_t o = 0;
	for (const TCHAR* p = pszFormat; *p && o + 1 < nOutSize; p++) {
		pszOut[o++] = *p;
		if (*p != '%') continue;
		if (p[1] == '%') {
			if (o + 1 < nOutSize) pszOut[o++] = *++p;
			continue;
		}
		while (p[1] && strchr("-+ #0123456789.*hlLqjzt", p[1]) && o + 1 < nOutSize) {
			pszOut[o++] = *++p;
		}
		if (p[1] == 'S' || p[1] == 'C') {
			pszOut[o++] = (TCHAR)(p[1] + ('a' - 'A'));
			p++;
		}
	}
	pszOut[o] = 0;

	return pszOut;
}

bool bDisableDebugConsole = true;
static FILE* DebugLog = NULL;
static bool bEchoLog = true;
static INT32 nPrevConsoleStatus = -1;

static void AppDebugLogStatus(INT32 nStatus)
{
	if (DebugLog == NULL || nStatus == nPrevConsoleStatus) {
		return;
	}
	switch (nStatus) {
		case PRINT_ERROR:
			fprintf(DebugLog, "</div><div class=\"error\">");
			break;
		case PRINT_IMPORTANT:
			fprintf(DebugLog, "</div><div class=\"important\">");
			break;
		case PRINT_UI:
			fprintf(DebugLog, "</div><div class=\"ui\">");
			break;
		case PRINT_LEVEL1: case PRINT_LEVEL2: case PRINT_LEVEL3: case PRINT_LEVEL4: case PRINT_LEVEL5:
		case PRINT_LEVEL6: case PRINT_LEVEL7: case PRINT_LEVEL8: case PRINT_LEVEL9: case PRINT_LEVEL10:
			fprintf(DebugLog, "</div><div class=\"level%d\">", nStatus - PRINT_LEVEL1 + 1);
			break;
		default:
			fprintf(DebugLog, "</div><div class=\"normal\">");
	}
}

static void tcharstrreplace(TCHAR* pszSRBuffer, const TCHAR* pszFind, const TCHAR* pszReplace)
{
	if (pszSRBuffer == NULL || pszFind == NULL || pszReplace == NULL)
		return;

	int lenFind = _tcslen(pszFind);
	int lenReplace = _tcslen(pszReplace);
	int lenSRBuffer = _tcslen(pszSRBuffer) + 1;

	for (int i = 0; (lenSRBuffer > lenFind) && (i < lenSRBuffer - lenFind); i++) {
		if (!memcmp(pszFind, &pszSRBuffer[i], lenFind * sizeof(TCHAR))) {
			if (lenFind == lenReplace) {
				memcpy(&pszSRBuffer[i], pszReplace, lenReplace * sizeof(TCHAR));
				i += lenReplace - 1;
			} else if (lenFind > lenReplace) {
				memcpy(&pszSRBuffer[i], pszReplace, lenReplace * sizeof(TCHAR));
				i += lenReplace;
				int delta = lenFind - lenReplace;
				lenSRBuffer -= delta;
				memmove(&pszSRBuffer[i], &pszSRBuffer[i + delta], (lenSRBuffer - i) * sizeof(TCHAR));
				i--;
			}
		}
	}
}

static INT32 AppDebugConsoleColour(INT32 nStatus)
{
	switch (nStatus) {
		case PRINT_UI:
			return DEBUGCONSOLE_UI;
		case PRINT_IMPORTANT:
		case PRINT_LEVEL1: case PRINT_LEVEL2: case PRINT_LEVEL3: case PRINT_LEVEL4: case PRINT_LEVEL5:
		case PRINT_LEVEL6: case PRINT_LEVEL7: case PRINT_LEVEL8: case PRINT_LEVEL9: case PRINT_LEVEL10:
			return DEBUGCONSOLE_BRIGHT;
		case PRINT_ERROR:
			return DEBUGCONSOLE_ERROR;
		default:
			return DEBUGCONSOLE_NORMAL;
	}
}

static void AppDebugConsole(INT32 nStatus, const TCHAR* pszFormat, va_list vaFormat)
{
	TCHAR szConsoleBuffer[1024];
	vsnprintf(szConsoleBuffer, sizeof(szConsoleBuffer), pszFormat, vaFormat);
	tcharstrreplace(szConsoleBuffer, _T(SEPERATOR_1), _T(" * "));
	QtDebugConsoleWrite(AppDebugConsoleColour(nStatus), szConsoleBuffer);
}

static INT32 __cdecl AppDebugPrintf(INT32 nStatus, TCHAR* pszFormat, ...)
{
	TCHAR szFormat[1024];
	const TCHAR* pszFixed = AppFixFormat(pszFormat, szFormat, sizeof(szFormat));

	va_list vaFormat;
	va_start(vaFormat, pszFormat);
	if (DebugLog) {
		va_list vaLog;
		va_copy(vaLog, vaFormat);
		AppDebugLogStatus(nStatus);
		vfprintf(DebugLog, pszFixed, vaLog);
		fflush(DebugLog);
		va_end(vaLog);
	}
	if (!bDisableDebugConsole && (!DebugLog || bEchoLog)) {
		AppDebugConsole(nStatus, pszFixed, vaFormat);
	}
	nPrevConsoleStatus = nStatus;
	va_end(vaFormat);

	return 0;
}
#endif

INT32 AppDprintf(const TCHAR* pszFormat, ...)
{
#if defined (FBNEO_DEBUG)
	TCHAR szFormat[1024];
	const TCHAR* pszFixed = AppFixFormat(pszFormat, szFormat, sizeof(szFormat));

	va_list vaFormat;
	va_start(vaFormat, pszFormat);
	if (DebugLog) {
		va_list vaLog;
		va_copy(vaLog, vaFormat);
		AppDebugLogStatus(PRINT_UI);
		vfprintf(DebugLog, pszFixed, vaLog);
		fflush(DebugLog);
		va_end(vaLog);
	}
	nPrevConsoleStatus = PRINT_UI;
	if (!bDisableDebugConsole) {
		AppDebugConsole(PRINT_UI, pszFixed, vaFormat);
	}
	va_end(vaFormat);
#else
	(void)pszFormat;
#endif
	return 0;
}

static void CloseDebugLog()
{
#if defined (FBNEO_DEBUG)
	if (DebugLog) {
		fprintf(DebugLog, "</pre></body></html>");
		fclose(DebugLog);
		DebugLog = NULL;
	}
	if (!bDisableDebugConsole) {
		QtDebugConsoleClose();
	}
#endif
}

char* TCHARToANSI(const TCHAR* pszInString, char* pszOutString, int nOutSize)
{
	static char szStringBuffer[1024];
	if (pszOutString == NULL) {
		pszOutString = szStringBuffer;
		nOutSize = sizeof(szStringBuffer);
	}
	if (nOutSize > 0) {
		strncpy(pszOutString, pszInString ? pszInString : "", nOutSize - 1);
		pszOutString[nOutSize - 1] = 0;
	}
	return pszOutString;
}

TCHAR* ANSIToTCHAR(const char* pszInString, TCHAR* pszOutString, int nOutSize)
{
	static TCHAR szStringBuffer[1024];
	if (pszOutString == NULL) {
		pszOutString = szStringBuffer;
		nOutSize = sizeof(szStringBuffer);
	}
	if (nOutSize > 0) {
		strncpy(pszOutString, pszInString ? pszInString : "", nOutSize - 1);
		pszOutString[nOutSize - 1] = 0;
	}
	return pszOutString;
}

static void MakeVersionString()
{
	if (nBurnVer & 0xFF) {
		_stprintf(szAppBurnVer, _T("%x.%x.%x.%02x"), nBurnVer >> 20, (nBurnVer >> 16) & 0x0F, (nBurnVer >> 8) & 0xFF, nBurnVer & 0xFF);
	} else {
		_stprintf(szAppBurnVer, _T("%x.%x.%x"), nBurnVer >> 20, (nBurnVer >> 16) & 0x0F, (nBurnVer >> 8) & 0xFF);
	}
}

static QString AppBaseDirectory()
{
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/fbneo-qt6");
}

static void AppDirectory()
{
	const QString szBase = AppBaseDirectory();
	QDir().mkpath(szBase);
	QByteArray szDir = szBase.toUtf8();
	if (chdir(szDir.constData())) {
		bprintf(PRINT_ERROR, _T("*** Couldn't change to the application directory %s\n"), szDir.constData());
	}

	static const TCHAR* szDirs[] = {
		_T("config"),
		_T("config/games"),
		_T("config/ips"),
		_T("config/localisation"),
		_T("config/presets"),
		_T("recordings"),
		_T("roms"),
		_T("savestates"),
		_T("screenshots"),
	};
	for (const TCHAR* szName : szDirs) {
		mkdir(szName, 0755);
	}
}

static TCHAR szConfigRomPaths[DIRS_MAX][MAX_PATH];
static TCHAR szLiveRomPaths[DIRS_MAX][MAX_PATH];
static QList<QByteArray> RomPathsAdded;
static bool bRomPathsAdded = false;

void QtRomPathsForSave(bool bBegin)
{
	if (!bRomPathsAdded) {
		return;
	}

	if (!bBegin) {
		memcpy(szAppRomPaths, szLiveRomPaths, sizeof(szLiveRomPaths));
		return;
	}

	memcpy(szLiveRomPaths, szAppRomPaths, sizeof(szLiveRomPaths));
	memset(szAppRomPaths, 0, sizeof(szLiveRomPaths));

	QList<QByteArray> Skip = RomPathsAdded;
	INT32 d = 0;
	for (INT32 i = 0; i < DIRS_MAX; i++) {
		const QByteArray szPath(szLiveRomPaths[i]);
		if (!szPath.isEmpty() && Skip.removeOne(szPath)) {
			continue;
		}
		_tcscpy(szAppRomPaths[d++], szLiveRomPaths[i]);
	}
	while (d > 0 && szAppRomPaths[d - 1][0] == 0) {
		d--;
	}
	for (INT32 i = DIRS_MAX - 1 - RomPathsAdded.size(); i >= 0 && i < DIRS_MAX && d < DIRS_MAX; i++) {
		_tcscpy(szAppRomPaths[d++], szConfigRomPaths[i]);
	}
}

static void AddRomPaths(const QStringList& Paths)
{
	if (Paths.isEmpty()) {
		return;
	}

	TCHAR szOld[DIRS_MAX][MAX_PATH];
	memcpy(szOld, szAppRomPaths, sizeof(szOld));
	memcpy(szConfigRomPaths, szAppRomPaths, sizeof(szConfigRomPaths));
	RomPathsAdded.clear();
	bRomPathsAdded = true;

	INT32 d = 0;
	for (const QString& Path : Paths) {
		if (d >= DIRS_MAX - 1) break;
		QByteArray szPath = Path.toUtf8();
		if (!szPath.endsWith('/')) szPath += '/';
		if (szPath.size() >= MAX_PATH) continue;
		_tcscpy(szAppRomPaths[d++], szPath.constData());
		RomPathsAdded.append(szPath);
	}
	for (INT32 i = 0; d < DIRS_MAX && i < DIRS_MAX; i++) {
		_tcscpy(szAppRomPaths[d++], szOld[i]);
	}
	szAppRomPaths[DIRS_MAX - 1][0] = 0;
}

static void OpenDebugLog()
{
#if defined (FBNEO_DEBUG)
	time_t nTime;
	time(&nTime);
	tm* tmTime = localtime(&nTime);

	DebugLog = fopen("zzBurnDebug.html", "wt");
	if (DebugLog) {
		fprintf(DebugLog, "<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.0 Transitional//EN\">");
		fprintf(DebugLog, "<html><head><meta http-equiv=Content-Type content=\"text/html; charset=utf-8\"><script src=\"https://ajax.googleapis.com/ajax/libs/jquery/3.2.1/jquery.min.js\"></script>");
		fprintf(DebugLog, "<style>body{color:#333333;}.error,.error_chb{color:#ff3f3f;}.important,.important_chb{color:#000000;}.normal,.level1,.level2,.level3,.level4,.level5,.level6,.level7,.level8,.level9,.level10,.normal_chb,.level1_chb,.level2_chb,.level3_chb,.level4_chb,.level5_chb,.level6_chb,.level7_chb,.level8_chb,.level9_chb,.level10_chb{color:#009f00;}.ui{color:9f9f9f;}</style>");
		fprintf(DebugLog, "</head><body><pre>");

		fprintf(DebugLog, "<div style=\"font-size:16px;font-weight:bold;\">");
		fprintf(DebugLog, "Debug log created by " APP_TITLE " v%.20s on %s", szAppBurnVer, asctime(tmTime));

		fprintf(DebugLog, "</div><div style=\"margin-top:12px;\"><input type=\"checkbox\" id=\"chb_all\" onclick=\"$('input:checkbox').not(this).prop('checked', this.checked);\" checked>&nbsp;<label for=\"chb_all\">(Un)check All</label>");
		fprintf(DebugLog, "</div><div style=\"margin-top:12px;\"><input type=\"checkbox\" id=\"chb_ui\" onclick=\"if(this.checked==true){$('.ui').show();}else{$('.ui').hide();}\" checked>&nbsp;<label for=\"chb_ui\" class=\"ui_chb\">UI</label>");
		fprintf(DebugLog, "</div><div><input type=\"checkbox\" id=\"chb_normal\" onclick=\"if(this.checked==true){$('.normal').show();}else{$('.normal').hide();}\" checked>&nbsp;<label for=\"chb_normal\" class=\"normal_chb\">Normal</label>");
		fprintf(DebugLog, "</div><div><input type=\"checkbox\" id=\"chb_important\" onclick=\"if(this.checked==true){$('.important').show();}else{$('.important').hide();}\" checked>&nbsp;<label for=\"chb_important\" class=\"important_chb\">Important</label>");
		fprintf(DebugLog, "</div><div><input type=\"checkbox\" id=\"chb_error\" onclick=\"if(this.checked==true){$('.error').show();}else{$('.error').hide();}\" checked>&nbsp;<label for=\"chb_error\" class=\"error_chb\">Error</label>");
		for (INT32 i = 1; i <= 10; i++) {
			fprintf(DebugLog, "</div><div%s><input type=\"checkbox\" id=\"chb_level%d\" onclick=\"if(this.checked==true){$('.level%d').show();}else{$('.level%d').hide();}\" checked>&nbsp;<label for=\"chb_level%d\" class=\"level%d_chb\">Level %d</label>",
				(i == 10) ? " style=\"margin-bottom:20px;\"" : "", i, i, i, i, i, i);
		}
		fflush(DebugLog);
	}

	if (!bDisableDebugConsole) {
		QtDebugConsoleOpen();
		QtDebugConsoleWrite(DEBUGCONSOLE_BRIGHT, "Welcome to the " APP_TITLE " debug console.\n");
		QByteArray szText;
		if (DebugLog) {
			szText = "Debug messages are logged in " + AppBaseDirectory().toUtf8() + "/zzBurnDebug.html";
			if (!DebugLog || bEchoLog) {
				szText += ", and echod to this console";
			}
			szText += ".\n\n";
		} else {
			szText = "Debug messages are echod to this console.\n\n";
		}
		QtDebugConsoleWrite(DEBUGCONSOLE_TEXT, szText.constData());
	}

	nPrevConsoleStatus = -1;
#endif
}

static INT32 AppInit()
{
#if defined (FBNEO_DEBUG)
	bprintf = AppDebugPrintf;
#endif

	BurnLibInit();

	ConfigAppLoad();

	OpenDebugLog();

	if (nIniVersion < nBurnVer) {
		bprintf(PRINT_NORMAL, _T("  * First run: creating %s/config/fbneo.ini with the default settings\n"), AppBaseDirectory().toUtf8().constData());
		FirstUsageCreate();
		ConfigAppSave();
	}

	BurnerDoGameListLocalisation();

	bCheatsAllowed = true;
	pCheatScriptOutputCallback = CheatScriptOutput;

	ComputeGammaLUT();

	if (VidSelect(nVidSelect)) {
		nVidSelect = 0;
		VidSelect(nVidSelect);
	}

	CreateDrvIconsCache();

	return 0;
}

static INT32 AppExit()
{
	StopReplay();
	WaveLogStop();
	AviStop();
	DrvExit();
	MediaExit();
	AudSDL3Shutdown();
	ScrnDestroy();
	DestroySubDir();
	BurnerExitGameListLocalisation();
	DestroyDrvIconsCache();
	BurnLibExit();

	return 0;
}

bool bAlwaysCreateSupportFolders = true;
bool bAutoLoadGameList = false;

static void CreateSupportFolders()
{
	static const TCHAR szSupportDirs[][MAX_PATH] = {
		{_T("support/")},
		{_T("support/previews/")},
		{_T("support/titles/")},
		{_T("support/icons/")},
		{_T("support/cheats/")},
		{_T("support/hiscores/")},
		{_T("support/samples/")},
		{_T("support/hdd/")},
		{_T("support/ips/")},
		{_T("support/romdata/")},
		{_T("support/cdcovers/")},
		{_T("support/cdpreviews/")},
		{_T("support/blend/")},
		{_T("support/select/")},
		{_T("support/versus/")},
		{_T("support/howto/")},
		{_T("support/scores/")},
		{_T("support/bosses/")},
		{_T("support/gameover/")},
		{_T("support/flyers/")},
		{_T("support/marquees/")},
		{_T("support/cpanel/")},
		{_T("support/cabinets/")},
		{_T("support/commands/")},
		{_T("support/pcbs/")},
		{_T("support/history/")},
		{_T("support/lua/")},
		{_T("support/shaders/")},
		{_T("support/bezel/")},
		{_T("support/artwork/")},
		{_T("cdiso/")},
		{_T("roms/arcade/")},
		{_T("roms/megadrive/")},
		{_T("roms/pce/")},
		{_T("roms/sgx/")},
		{_T("roms/tg16/")},
		{_T("roms/sg1000/")},
		{_T("roms/coleco/")},
		{_T("roms/sms/")},
		{_T("roms/gamegear/")},
		{_T("roms/msx/")},
		{_T("roms/spectrum/")},
		{_T("roms/nes/")},
		{_T("roms/fds/")},
		{_T("roms/snes/")},
		{_T("roms/gba/")},
		{_T("roms/ngp/")},
		{_T("roms/channelf/")},
		{_T("roms/astrocade/")},
		{_T("roms/atari2600/")},
		{_T("roms/32x/")},
		{_T("roms/romdata/")},
		{_T("\0")}
	};

	for (int x = 0; szSupportDirs[x][0] != '\0'; x++) {
		mkdir(szSupportDirs[x], 0755);
	}
}

static void CmdLineIpsList(const char* szList)
{
	QStringList Dats;
	for (QString szName : QString::fromUtf8(szList).split(QLatin1Char(','))) {
		szName.remove(QLatin1Char('\"'));
		szName = szName.trimmed();
		if (szName.isEmpty()) continue;
		if (!szName.contains(QStringLiteral(".dat"))) szName += QStringLiteral(".dat");
		const QString szDat = QString::fromUtf8(szAppIpsPath) + QString::fromUtf8(BurnDrvGetText(DRV_NAME)) + QStringLiteral("/") + szName;
		if (QFileInfo(szDat).isFile()) {
			Dats << szName;
		} else {
			bprintf(PRINT_ERROR, _T("*** -ips: %s not found\n"), szDat.toUtf8().constData());
		}
	}

	if (Dats.size() > 0) {
		QDir().mkpath(QStringLiteral("config/ips"));
		TCHAR szIni[MAX_PATH] = { 0 };
		_stprintf(szIni, _T("config/ips/%s.ini"), BurnDrvGetText(DRV_NAME));
		FILE* fp = _tfopen(szIni, _T("w"));
		if (fp) {
			_ftprintf(fp, _T("// ") _T(APP_TITLE) _T(" v%s --- IPS Config File for %s (%s)\n\n"), szAppBurnVer, BurnDrvGetText(DRV_NAME), BurnDrvGetText(DRV_FULLNAME));
			for (const QString& szName : Dats) {
				_ftprintf(fp, _T("%s\n"), szName.toUtf8().constData());
			}
			fclose(fp);
		}
	}
}

static INT32 CmdLineRomData(const char* szDat, const char* szOpt2)
{
	TCHAR szDatName[MAX_PATH];
	_tcsncpy(szDatName, szDat, MAX_PATH - 1);
	szDatName[MAX_PATH - 1] = 0;
	TCHAR* szExt = _tcsstr(szDatName, _T(".dat"));
	if (NULL != szExt) {
		szExt[0] = _T('\0');
	}

	memset(szRomdataName, '\0', sizeof(szRomdataName));
	_sntprintf(szRomdataName, MAX_PATH - 1, _T("%s%s%s"), szAppRomdataPath, szDatName, _T(".dat"));

	char* szDrvName = RomdataGetDrvName();
	INT32 nGame = szDrvName ? BurnDrvGetIndex(szDrvName) : -1;

	if ((NULL == szDrvName) || (-1 == nGame)) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_NODATA));
		FBAPopupDisplay(PUF_TYPE_WARNING);

		return 1;
	}

	if (_tcscmp(szOpt2, _T("-w")) != 0) {
		nVidFullscreen = 1;
	}

	bQuietLoading = true;
	if (DrvInit(nGame, true)) {
		nVidFullscreen = 0;
	}
	bQuietLoading = false;

	return 0;
}

static INT32 ProcessCmdLine(const char* szName, const char* szOpt2, INT32 nOptX, INT32 nOptY, const char* szIps)
{
	UINT32 i;
	bool bFullscreen = 1;

	nCmdOptUsed = 1;

	if (_tcscmp(szOpt2, _T("-r")) == 0) {
		if (nOptX && nOptY) {
			bprintf(PRINT_NORMAL, _T("  * -r %ix%i ignored: no display mode changes on Wayland (borderless fullscreen at the output's size)\n"), nOptX, nOptY);
		}
	} else if (_tcscmp(szOpt2, _T("-a")) == 0) {
		bVidArcaderes = bVidArcaderesHor = bVidArcaderesVer = 1;
	} else if (_tcscmp(szOpt2, _T("-w")) == 0) {
		nCmdOptUsed = 2;
		bFullscreen = 0;
	}

	if (bFullscreen) {
		nVidFullscreen = 1;
	}

	const size_t nNameLen = _tcslen(szName);
	if (nNameLen > 3 && _tcscmp(&szName[nNameLen - 3], _T(".fs")) == 0) {
		if (BurnStateLoad((TCHAR*)szName, 1, &DrvInitCallback)) {
			return 1;
		}
		POST_INITIALISE_MESSAGE;
		return 0;
	} else if (nNameLen > 3 && _tcscmp(&szName[nNameLen - 3], _T(".fr")) == 0) {
		if (StartReplay(szName)) {
			return 1;
		}
		POST_INITIALISE_MESSAGE;
		return 0;
	} else if (nNameLen > 4 && _tcscmp(&szName[nNameLen - 4], _T(".lua")) == 0) {
		FBA_LoadLuaCode(szName);
		return 0;
	}

	TCHAR szCDName[MAX_PATH];
	if (nNameLen > 4 && ((_tcsicmp(&szName[nNameLen - 4], _T(".cue")) == 0) || (_tcsicmp(&szName[nNameLen - 4], _T(".chd")) == 0))) {
		_tcsncpy(CDEmuImage, szName, MAX_PATH - 1);
		CDEmuImage[MAX_PATH - 1] = 0;
		_tcscpy(szCDName, _T("neocdz"));
		szName = szCDName;
	}

	bQuietLoading = true;
	bDoIpsPatch   = false;

	for (i = 0; i < nBurnDrvCount; i++) {
		nBurnDrvActive = i;
		if ((_tcscmp(BurnDrvGetText(DRV_NAME), szName) == 0) && (!(BurnDrvGetFlags() & BDF_BOARDROM) || BurnerDrvIsCDSystem())) {
			if (szIps) {
				bDoIpsPatch = true;
				CmdLineIpsList(szIps);
			}

			if (bDoIpsPatch) {
				LoadIpsActivePatches();
				IpsPatchInit();
			}

			if (DrvInit(i, true)) {
				nVidFullscreen = 0;
			}

			IpsPatchExit();
			break;
		}
	}

	bQuietLoading = false;

	if (i == nBurnDrvCount) {
		bprintf(PRINT_ERROR, _T("*** \"%s\" is not supported by FinalBurn Neo.\n"), szName);
		return 1;
	}

	POST_INITIALISE_MESSAGE;

	return 0;
}

static QByteArray QtThemeFixes()
{
	QByteArray szLog;

	const QByteArray szTheme = qgetenv("QT_QPA_PLATFORMTHEME");
	if (szTheme.toLower().contains("gtk2")) {
		qunsetenv("QT_QPA_PLATFORMTHEME");
		szLog += "  * Qt platform theme \"" + szTheme + "\" (GTK2, X11 only) not used on Wayland\n";
	}

	QByteArray szStyle = qgetenv("QT_STYLE_OVERRIDE");
	QByteArray szFrom = "QT_STYLE_OVERRIDE";
	if (szStyle.isEmpty() && !qEnvironmentVariableIsEmpty("QT_QPA_PLATFORMTHEME")) {
		const QByteArray szCt = qgetenv("QT_QPA_PLATFORMTHEME").toLower();
		if (szCt.contains("qt5ct") || szCt.contains("qt6ct")) {
			QByteArray szConfigHome = qgetenv("XDG_CONFIG_HOME");
			if (szConfigHome.isEmpty()) {
				szConfigHome = qgetenv("HOME") + "/.config";
			}
			for (const char* szFile : { "/qt6ct/qt6ct.conf", "/qt5ct/qt5ct.conf" }) {
				FILE* fp = fopen((szConfigHome + szFile).constData(), "rt");
				if (fp == NULL) continue;
				char szLine[512];
				while (fgets(szLine, sizeof(szLine), fp)) {
					const QByteArray szTrim = QByteArray(szLine).trimmed();
					if (szTrim.startsWith("style=")) {
						szStyle = szTrim.mid(6);
						szFrom = szConfigHome + szFile;
						break;
					}
				}
				fclose(fp);
				break;
			}
		}
	}
	if (szStyle.toLower().contains("gtk2")) {
		qputenv("QT_STYLE_OVERRIDE", "Fusion");
		szLog += "  * Qt style \"" + szStyle + "\" (from " + szFrom + ", GTK2 = X11 only) replaced by Fusion\n";
	}

	return szLog;
}

int main(int argc, char** argv)
{
	if (argc >= 2 && strcmp(argv[1], "--gl-probe") == 0) {
		return QtGLProbeMain();
	}
	char szStartDir[MAX_PATH * 4] = "";
	if (getcwd(szStartDir, sizeof(szStartDir)) == NULL) {
		szStartDir[0] = 0;
	}

	if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) {
		qputenv("QT_QPA_PLATFORM", "wayland");
	}

	const QByteArray szThemeLog = QtThemeFixes();
	QApplication app(argc, argv);
	QLoggingCategory::setFilterRules(QStringLiteral("qt.qpa.wayland.textinput.warning=false"));

	QTimer QuitWatch;
	QObject::connect(&QuitWatch, &QTimer::timeout, [] { QtInputQuitWatch(); });
	QuitWatch.start(200);
	QApplication::setApplicationName(QStringLiteral("fbneo"));
	QGuiApplication::setDesktopFileName(QStringLiteral("fbneo"));
	QApplication::setWindowIcon(QtAppIcon());
	InstallDesktopEntry();

	QStringList RomPaths;
	QByteArray szGame, szOpt2, szIps, szRomdata;
	bool bIps = false;
	INT32 nOptX = 0, nOptY = 0;
	const QStringList Args = QCoreApplication::arguments();
	for (qsizetype a = 1; a < Args.size(); a++) {
		if (Args[a] == QStringLiteral("--rompath") && a + 1 < Args.size()) {
			RomPaths << QFileInfo(Args[++a]).absoluteFilePath();
		} else if (Args[a] == QStringLiteral("-romdata") && a + 1 < Args.size()) {
			szRomdata = Args[++a].toUtf8();
		} else if (Args[a].startsWith(QStringLiteral("-ips"))) {
			bIps = true;
			szIps = Args[a].mid(4).toUtf8();
			if (szIps.isEmpty() && a + 1 < Args.size() && !Args[a + 1].startsWith(QLatin1Char('-'))) {
				if (!szGame.isEmpty() || (a + 2 < Args.size() && !Args[a + 2].startsWith(QLatin1Char('-')))) {
					szIps = Args[++a].toUtf8();
				}
			}
		} else if (Args[a].startsWith(QLatin1Char('-'))) {
			if (!szOpt2.isEmpty()) {
				continue;
			}
			szOpt2 = Args[a].left(2).toUtf8();
			if (szOpt2 == "-r" && a + 1 < Args.size()) {
				const QStringList Mode = Args[++a].split(QLatin1Char('x'));
				if (Mode.size() >= 2) {
					nOptX = Mode[0].toInt();
					nOptY = Mode[1].toInt();
				}
			}
		} else if (szGame.isEmpty()) {
			szGame = Args[a].toUtf8();
			if ((szGame.endsWith(".fs") || szGame.endsWith(".fr") || szGame.endsWith(".lua")
				|| Args[a].endsWith(QStringLiteral(".cue"), Qt::CaseInsensitive) || Args[a].endsWith(QStringLiteral(".chd"), Qt::CaseInsensitive)) && QFileInfo::exists(Args[a])) {
				szGame = QFileInfo(Args[a]).absoluteFilePath().toUtf8();
			}
		}
	}

	MakeVersionString();

	AppDirectory();

	if (AppInit()) {
		return 1;
	}
	if (bAlwaysCreateSupportFolders) CreateSupportFolders();

	AddRomPaths(RomPaths);
	LookupSubDirThreads();

	QtGLOverrideCheck();

	bprintf(PRINT_NORMAL, _T("FinalBurn Neo v%s (Qt %s, %s), %u drivers\n"), szAppBurnVer, qVersion(), QGuiApplication::platformName().toUtf8().constData(), nBurnDrvCount);
	if (!szThemeLog.isEmpty()) {
		bprintf(PRINT_NORMAL, _T("%s"), szThemeLog.constData());
	}

	INT32 nRet = 0;
	INT32 nCmdLineDrv = -1;
	QByteArray szRestartGame, szRestartCD, szRestartRomdata;
	if (szGame.isEmpty() && !szRomdata.isEmpty()) {
		if (CmdLineRomData(szRomdata.constData(), szOpt2.constData())) {
			nRet = 1;
		}
	}
	if (nRet) {
	} else if (!szGame.isEmpty() && ProcessCmdLine(szGame.constData(), szOpt2.constData(), nOptX, nOptY, bIps ? szIps.constData() : NULL)) {
		nRet = 1;
	} else {
		if (!bDrvOkay) {
			bprintf(PRINT_NORMAL, _T("  * No game running - right-click the window (or Ctrl+Enter) for the menu. Usage: fbneo [--rompath <dir>]... <game> [-w | -a]\n"));
		}
		nCmdLineDrv = bDrvOkay ? (INT32)nBurnDrvActive : -1;
		const QByteArray szStartGame = qgetenv("FBNEO_RESTART_GAME");
		if (!bDrvOkay && !szStartGame.isEmpty()) {
			const QByteArray szStartCD = qgetenv("FBNEO_RESTART_CD"), szStartRomdata = qgetenv("FBNEO_RESTART_ROMDATA");
			QTimer::singleShot(0, [szStartGame, szStartCD, szStartRomdata] {
				if (!szStartRomdata.isEmpty()) {
					BurnerQuickLoad(1, szStartRomdata.constData());
				} else if (!szStartCD.isEmpty()) {
					BurnerQuickLoad(3, szStartCD.constData());
				} else {
					BurnerLoadDriver((TCHAR*)szStartGame.constData());
				}
			});
		}
		qunsetenv("FBNEO_RESTART_GAME");
		qunsetenv("FBNEO_RESTART_CD");
		qunsetenv("FBNEO_RESTART_ROMDATA");
		MediaInit();
		RunMessageLoop();
		if (QtGLOverrideRestartRequested() && bDrvOkay && (INT32)nBurnDrvActive != nCmdLineDrv) {
			szRestartGame = QByteArray(BurnDrvGetText(DRV_NAME));
			if (NULL != pDataRomDesc && szRomdataName[0]) {
				szRestartRomdata = QFileInfo(QString::fromUtf8(szRomdataName)).absoluteFilePath().toUtf8();
			} else if (IsCDGame() && CDEmuImage[0]) {
				szRestartCD = QFileInfo(QString::fromUtf8(CDEmuImage)).absoluteFilePath().toUtf8();
			}
		}
	}

	NeoCDZRateChangeback();

	ConfigAppSave();

	MenuExit();
	FreeROMInfo();
	AppExit();
	CloseDebugLog();

	if (QtGLOverrideRestartRequested()) {
		if (szStartDir[0] && chdir(szStartDir)) {
		}
		if (!szRestartGame.isEmpty()) {
			qputenv("FBNEO_RESTART_GAME", szRestartGame);
			qputenv("FBNEO_RESTART_CD", szRestartCD);
			qputenv("FBNEO_RESTART_ROMDATA", szRestartRomdata);
			QList<QByteArray> Keep;
			for (const QString& szPath : RomPaths) {
				Keep << QByteArray("--rompath") << szPath.toUtf8();
			}
			std::vector<char*> NewArgv;
			NewArgv.push_back(argv[0]);
			for (QByteArray& szArg : Keep) {
				NewArgv.push_back(szArg.data());
			}
			NewArgv.push_back(NULL);
			QtGLOverrideExec(NewArgv.data());
		} else {
			QtGLOverrideExec(argv);
		}
	}

	return nRet;
}
