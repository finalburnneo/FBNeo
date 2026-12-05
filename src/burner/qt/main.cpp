#include <QApplication>
#include <QLoggingCategory>
#include <QTimer>
#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QStringList>
#include <QStandardPaths>

#include "burner.h"
#include "inp_qt.h"
#include "scrn_qt.h"
#include "menu_qt.h"

#include <unistd.h>
#include <sys/stat.h>

INT32 nAppVirtualFps = 6000;
TCHAR szAppBurnVer[16] = _T("");
INT32 nCmdOptUsed = 0;
bool bQuietLoading = false;
bool bDontInitMedia = false;
bool bAlwaysProcessKeyboardInput = false;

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

static INT32 __cdecl AppDebugPrintf(INT32 , TCHAR* pszFormat, ...)
{
	TCHAR szFormat[1024];

	va_list vaFormat;
	va_start(vaFormat, pszFormat);
	vfprintf(stderr, AppFixFormat(pszFormat, szFormat, sizeof(szFormat)), vaFormat);
	va_end(vaFormat);

	return 0;
}

INT32 AppDprintf(const TCHAR* pszFormat, ...)
{
#if defined (FBNEO_DEBUG)
	TCHAR szFormat[1024];

	va_list vaFormat;
	va_start(vaFormat, pszFormat);
	vfprintf(stderr, AppFixFormat(pszFormat, szFormat, sizeof(szFormat)), vaFormat);
	va_end(vaFormat);
#else
	(void)pszFormat;
#endif
	return 0;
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
static bool bRomPathsAdded = false;

static void RestoreRomPaths()
{
	if (bRomPathsAdded) {
		memcpy(szAppRomPaths, szConfigRomPaths, sizeof(szConfigRomPaths));
		bRomPathsAdded = false;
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
	bRomPathsAdded = true;

	INT32 d = 0;
	for (const QString& Path : Paths) {
		if (d >= DIRS_MAX - 1) break;
		QByteArray szPath = Path.toUtf8();
		if (!szPath.endsWith('/')) szPath += '/';
		if (szPath.size() >= MAX_PATH) continue;
		_tcscpy(szAppRomPaths[d++], szPath.constData());
	}
	for (INT32 i = 0; d < DIRS_MAX && i < DIRS_MAX; i++) {
		_tcscpy(szAppRomPaths[d++], szOld[i]);
	}
	szAppRomPaths[DIRS_MAX - 1][0] = 0;
}

static INT32 AppInit()
{
	bprintf = AppDebugPrintf;

	BurnLibInit();

	ConfigAppLoad();

	if (nIniVersion < nBurnVer) {
		bprintf(PRINT_NORMAL, _T("  * First run: creating %s/config/fbneo.ini with the default settings\n"), AppBaseDirectory().toUtf8().constData());
		FirstUsageCreate();
		ConfigAppSave();
	}

	BurnerDoGameListLocalisation();

	bCheatsAllowed = true;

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
			if ((szGame.endsWith(".fs") || szGame.endsWith(".fr")) && QFileInfo::exists(Args[a])) {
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
		MediaInit();
		RunMessageLoop();
	}

	NeoCDZRateChangeback();

	RestoreRomPaths();
	ConfigAppSave();

	MenuExit();
	FreeROMInfo();
	AppExit();

	if (QtGLOverrideRestartRequested()) {
		if (szStartDir[0] && chdir(szStartDir)) {
		}
		QtGLOverrideExec(argv);
	}

	return nRet;
}
