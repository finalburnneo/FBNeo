#include <QDialog>
#include <QTabWidget>
#include <QTreeWidget>
#include <QHeaderView>
#include <QTextBrowser>
#include <QLabel>
#include <QLineEdit>
#include <QCheckBox>
#include <QPushButton>
#include <QGridLayout>
#include <QBoxLayout>
#include <QMessageBox>
#include <QPixmap>
#include <QFileInfo>
#include <QWindow>
#include <QShortcut>

#include "burner.h"
#include "scrn_qt.h"

INT32 ZipLoadOneFile(char* arcName, const char* fileName, void** Dest, INT32* pnWrote);
void GetHistoryDatHardwareToken(char* to_string);

static const char* szCommandMacros[][2] = {
	{ "_A", " \u24B6 " },
	{ "_B", " \u24B7 " },
	{ "_C", " \u24B8 " },
	{ "_D", " \u24B9 " },
	{ "_H", " \u24BD " },
	{ "_Z", " \u24CF " },
	{ "_a", " \u2460 " },
	{ "_b", " \u2461 " },
	{ "_c", " \u2462 " },
	{ "_d", " \u2463 " },
	{ "_e", " \u2464 " },
	{ "_f", " \u2465 " },
	{ "_g", " \u2466 " },
	{ "_h", " \u2467 " },
	{ "_i", " \u2468 " },
	{ "_j", " \u2469 " },
	{ "_k", " [Half Circle Back] " },
	{ "_l", " [Half Circle Front Up] " },
	{ "_m", " [Half Circle Front] " },
	{ "_n", " [Half Circle Back Up] " },
	{ "_o", " [1/4 Circle Forward 2 Down] " },
	{ "_p", " [1/4 Circle Down 2 Back] " },
	{ "_q", " [1/4 Circle Back 2 Up] " },
	{ "_r", " [1/4 Circle Up 2 Forward] " },
	{ "_s", " [1/4 Circle Back 2 Down] " },
	{ "_t", " [1/4 Circlecle Down 2 Forward] " },
	{ "_u", " [1/4 Circle Forward 2 Up] " },
	{ "_v", " [1/4 Circle Up 2 Back] " },
	{ "_w", " [Full Clock Forward] " },
	{ "_x", " [Full Clock Back] " },
	{ "_y", " [Full Count Forward] " },
	{ "_z", " [Full Count Back] " },
	{ "_L", " [2x Forward] " },
	{ "_M", " [2x Back] " },
	{ "_Q", " [Dragon Screw Forward] " },
	{ "_R", " [Dragon Screw Back] " },
	{ "_S", "[Start]" },
	{ "_P", "[Punch]" },
	{ "_K", "[Kick]" },
	{ "_G", "[Guard]" },
	{ "^S", "[Select]" },
	{ "^s", " \u24C8 " },
	{ "@A-button", " \u24B6 " },
	{ "@B-button", " \u24B7 " },
	{ "@C-button", " \u24B8 " },
	{ "@D-button", " \u24B9 " },
	{ "@E-button", " \u24BA " },
	{ "@F-button", " \u24BB " },
	{ "@G-button", " \u24BC " },
	{ "@H-button", " \u24BD " },
	{ "@I-button", " \u24BE " },
	{ "@J-button", " \u24BF " },
	{ "@K-button", " \u24C0 " },
	{ "@L-button", " \u24C1 " },
	{ "@M-button", " \u24C2 " },
	{ "@N-button", " \u24C3 " },
	{ "@O-button", " \u24C4 " },
	{ "@P-button", " \u24C5 " },
	{ "@Q-button", " \u24C6 " },
	{ "@R-button", " \u24C7 " },
	{ "@S-button", " \u24C8 " },
	{ "@T-button", " \u24C9 " },
	{ "@U-button", " \u24CA " },
	{ "@V-button", " \u24CB " },
	{ "@W-button", " \u24CC " },
	{ "@X-button", " \u24CD " },
	{ "@Y-button", " \u24CE " },
	{ "@Z-button", " \u24CF " },
	{ "_P", "[Punch]" },
	{ "_K", "[Kick]" },
	{ "_G", "[Guard]" },
	{ "_N", "N" },
	{ "_`", "." },
	{ "_)", " \u25CB " },
	{ "_@", " \u25CE " },
	{ "_(", " \u25CF " },
	{ "_&", " \u2605 " },
	{ "_*", " \u2606 " },
	{ "_`", " \u00B7 " },
	{ "_#", " \u25A3 " },
	{ "_]", " \u25A1 " },
	{ "_[", " \u25A0 " },
	{ "_%", " \u25B3 " },
	{ "_$", " \u25B2 " },
	{ "_<", " \u25C6 " },
	{ "_>", " \u25C7 " },
	{ "_+", " + " },
	{ "_^", "[air]" },
	{ "_?", "[dir]" },
	{ "_X", "[tap]" },
	{ "_|", "[Jump]" },
	{ "_O", "[Hold]" },
	{ "_-", "[Air]" },
	{ "_=", "[Squatting]" },
	{ "_~", "[Charge]" },
	{ "_!", " \u21C9 " },
	{ "_9", " \u2197 " },
	{ "_8", " \u2191 " },
	{ "_7", " \u2196 " },
	{ "_6", " \u2192 " },
	{ "_5", " \u25CF " },
	{ "_4", " \u2190 " },
	{ "_3", " \u2198 " },
	{ "_2", " \u2193 " },
	{ "_1", " \u2199 " },
	{ "_.", " \u2026 " },
	{ "^9", " \u21D7 . " },
	{ "^8", " \u21D1 . " },
	{ "^7", " \u21D6 . " },
	{ "^6", " \u21D2 . " },
	{ "^4", " \u21D0 . " },
	{ "^3", " \u21D8 . " },
	{ "^2", " \u21D3 . " },
	{ "^1", " \u21D9 . " },
	{ "^-", " [Close] " },
	{ "^=", " [Away] " },
	{ "^*", " [Spam Button] " },
	{ "^?", " [Any Button] " },
	{ "^E", "[LP]" },
	{ "^F", "[MP]" },
	{ "^G", "[SP]" },
	{ "^H", "[LK]" },
	{ "^I", "[MK]" },
	{ "^J", "[SK]" },
	{ "^T", "[3x Kick]" },
	{ "^U", "[3x Punch]" },
	{ "^V", "[2x Kick]" },
	{ "^W", "[2x Punch]" },
	{ "^!", " \u21B3 " },
	{ "^M", " MAX " },
	{ NULL, NULL }
};

namespace {

QString FromA(const char* s)
{
	return QString::fromUtf8(s ? s : "");
}

}

QPixmap QtLoadSupportImage(const TCHAR* szPath, const char* szPrefix)
{
	const QString szBase = QString::fromUtf8(szPath);
	const char* szNames[2] = { BurnDrvGetTextA(DRV_NAME), BurnDrvGetTextA(DRV_PARENT) };
	for (const char* szName : szNames) {
		if (szName == NULL) continue;
		QPixmap Pix;
		const QString szFile = szBase + FromA(szName) + QStringLiteral(".png");
		if (QFileInfo::exists(szFile) && Pix.load(szFile)) {
			return Pix;
		}
	}
	if (szPrefix) {
		char szZip[MAX_PATH * 2];
		snprintf(szZip, sizeof(szZip), "%s%s", szPath, szPrefix);
		if (QFileInfo::exists(QString::fromUtf8(szZip) + QStringLiteral(".zip")) || QFileInfo::exists(QString::fromUtf8(szZip) + QStringLiteral(".7z"))) {
			for (const char* szName : szNames) {
				if (szName == NULL) continue;
				char szImage[MAX_PATH];
				snprintf(szImage, sizeof(szImage), "%s/%s.png", szPrefix, szName);
				void* pBuf = NULL;
				INT32 nLen = 0;
				if (ZipLoadOneFile(szZip, szImage, &pBuf, &nLen) == 0 && pBuf) {
					QPixmap Pix;
					const bool bOk = Pix.loadFromData((const uchar*)pBuf, (uint)nLen, "PNG");
					free(pBuf);
					if (bOk) return Pix;
				}
			}
		}
	}
	return QPixmap();
}

namespace {

QString HtmlLine(const QByteArray& szLine, bool* pbTitleWrote)
{
	QString s = QString::fromUtf8(szLine).trimmed().toHtmlEscaped();
	QString szOut;
	if (!*pbTitleWrote) {
		szOut = QStringLiteral("<span style=\"font-size:14pt; font-weight:bold; color:#dc0000\">") + s + QStringLiteral("</span>");
	} else {
		szOut = QStringLiteral("<br>");
		if (szLine.startsWith("- ")) {
			szOut += QStringLiteral("<b><span style=\"color:#dc0000\">") + s + QStringLiteral("</span></b>");
		} else {
			szOut += s;
		}
	}
	if (szLine != "\n" && !szLine.trimmed().isEmpty()) {
		*pbTitleWrote = true;
	}
	return szOut;
}

QString HistoryHtml()
{
	char szFileName[MAX_PATH * 2];
	snprintf(szFileName, sizeof(szFileName), "%shistory.xml", szAppHistoryPath);
	FILE* fp = fopen(szFileName, "rt");
	if (fp == NULL) {
		return QStringLiteral("<i>No history.xml in ") + QString::fromUtf8(szAppHistoryPath).toHtmlEscaped() + QStringLiteral("</i>");
	}

	char rom_token[255];
	char DRIVER_NAME[255];
	char to_find[255 * 2];
	GetHistoryDatHardwareToken(&rom_token[0]);
	strncpy(DRIVER_NAME, BurnDrvGetTextA(DRV_NAME), sizeof(DRIVER_NAME) - 1);
	DRIVER_NAME[sizeof(DRIVER_NAME) - 1] = 0;
	if (strncmp("\t\t\t<system name=\"", rom_token, 17)) {
		char* p = strchr(DRIVER_NAME, '_');
		if (p) memmove(DRIVER_NAME, p + 1, strlen(p + 1) + 1);
	}
	snprintf(to_find, sizeof(to_find), "%s%s\"", rom_token, DRIVER_NAME);

	QString szHtml;
	static char Temp[10000];
	INT32 inGame = 0;
	while (fgets(Temp, sizeof(Temp), fp)) {
		if (!strncmp(to_find, Temp, strlen(to_find))) {
			inGame = 1;
			continue;
		}
		if (inGame == 1 && strstr(Temp, "<text>")) {
			inGame = 2;
			continue;
		}
		if (inGame == 2) {
			bool bTitleWrote = false;
			while (fgets(Temp, sizeof(Temp), fp)) {
				if (strstr(Temp, "</text>")) {
					break;
				}
				QByteArray szLine(Temp);
				szLine.replace("&quot;", "\"").replace("&amp;", "&").replace("&apos;", "'").replace("&gt;", ">").replace("&lt;", "<");
				szHtml += HtmlLine(szLine, &bTitleWrote);
			}
			break;
		}
	}
	fclose(fp);
	return szHtml.isEmpty() ? QStringLiteral("<i>No history for this game.</i>") : szHtml;
}

QString CommandsHtml()
{
	char szFileName[MAX_PATH * 2];
	snprintf(szFileName, sizeof(szFileName), "%scommand.dat", szAppCommandPath);
	FILE* fp = fopen(szFileName, "rt");
	if (fp == NULL) {
		return QStringLiteral("<i>No command.dat in ") + QString::fromUtf8(szAppCommandPath).toHtmlEscaped() + QStringLiteral("</i>");
	}

	QString szHtml;
	static char Temp[10000];
	while (fgets(Temp, sizeof(Temp), fp)) {
		bool bInGame = false;
		if (!strncmp("$info=", Temp, 6)) {
			char szCopy[10000];
			strcpy(szCopy, Temp);
			for (char* Tokens = strtok(szCopy, "=,\n"); Tokens != NULL; Tokens = strtok(NULL, "=,\n")) {
				if (!strcmp(Tokens, BurnDrvGetTextA(DRV_NAME))) {
					bInGame = true;
					break;
				}
			}
		}
		if (bInGame) {
			bool bTitleWrote = false;
			while (fgets(Temp, sizeof(Temp), fp) && strncmp("$end", Temp, 4)) {
				if (Temp[0] == '$') continue;
				QByteArray szLine(Temp);
				for (INT32 i = 0; szCommandMacros[i][0]; i++) {
					szLine.replace(szCommandMacros[i][0], szCommandMacros[i][1]);
				}
				szHtml += HtmlLine(szLine, &bTitleWrote);
			}
			break;
		}
	}
	fclose(fp);
	return szHtml.isEmpty() ? QStringLiteral("<i>No move list for this game.</i>") : szHtml;
}

QString RomTypeText(UINT32 nType)
{
	QStringList Types;
	if (nType & BRF_ESS)  Types << QStringLiteral("Essential");
	if (nType & BRF_OPT)  Types << QStringLiteral("Optional");
	if (nType & BRF_PRG)  Types << QStringLiteral("Program");
	if (nType & BRF_GRA)  Types << QStringLiteral("Graphics");
	if (nType & BRF_SND)  Types << QStringLiteral("Sound");
	if (nType & BRF_BIOS) Types << QStringLiteral("BIOS");
	return Types.join(QStringLiteral(", "));
}

struct ImageTab {
	const char* szName;
	TCHAR* szPath;
	const char* szPrefix;
	bool bPreserve;
};

class GameInfoDialog : public QDialog
{
public:
	UINT32 nDrv;
	QTabWidget* pTabs = NULL;
	QTreeWidget* pRomList = NULL;
	std::vector<std::pair<QLabel*, ImageTab>> ImageTabs;
	std::vector<QPixmap> ImagePix;
	QCheckBox* pFavorite = NULL;

	GameInfoDialog(UINT32 nDrvSel, QWidget* pParent) : QDialog(pParent), nDrv(nDrvSel)
	{
		const UINT32 nOldDrv = nBurnDrvActive;
		nBurnDrvActive = nDrv;
		const INT32 nGetTextFlags = (nLoadMenuShowY & (1 << 31)) ? DRV_ASCIIONLY : 0;

		QString szFullName = FromA(BurnDrvGetFullNameLocalised(nGetTextFlags));
		TCHAR* pszName;
		while ((pszName = BurnDrvGetText(nGetTextFlags | DRV_NEXTNAME | DRV_FULLNAME)) != NULL) {
			szFullName += QStringLiteral(" • ") + FromA(pszName);
		}
		setWindowTitle(QStringLiteral("Game Information - ") + szFullName);

		QGridLayout* pInfo = new QGridLayout();
		auto AddInfo = [this, pInfo](INT32 nRow, const char* szLabel, const QString& szText) {
			pInfo->addWidget(new QLabel(QString::fromUtf8(szLabel), this), nRow, 0);
			QLineEdit* p = new QLineEdit(szText, this);
			p->setReadOnly(true);
			p->setFrame(false);
			p->setCursorPosition(0);
			pInfo->addWidget(p, nRow, 1);
		};
		AddInfo(0, "Game:", szFullName);
		{
			QString s = FromA(BurnDrvGetText(DRV_NAME));
			bool bBracket = false;
			if ((BurnDrvGetFlags() & BDF_CLONE) && BurnDrvGetTextA(DRV_PARENT)) {
				s += QStringLiteral(" (clone of %1").arg(FromA(BurnDrvGetText(DRV_PARENT)));
				const INT32 nParent = BurnDrvGetIndex(BurnDrvGetTextA(DRV_PARENT));
				if (nParent >= 0) {
					const UINT32 nKeep = nBurnDrvActive;
					nBurnDrvActive = nParent;
					if (BurnDrvGetText(DRV_PARENT)) s += QStringLiteral(", uses ROMs from %1").arg(FromA(BurnDrvGetText(DRV_PARENT)));
					nBurnDrvActive = nKeep;
				}
				bBracket = true;
			} else if (BurnDrvGetTextA(DRV_PARENT)) {
				s += QStringLiteral(" (uses ROMs from %1").arg(FromA(BurnDrvGetText(DRV_PARENT)));
				bBracket = true;
			}
			if (BurnDrvGetTextA(DRV_SAMPLENAME)) {
				s += QStringLiteral("%1uses samples from %2").arg(bBracket ? QStringLiteral(", ") : QStringLiteral(" (")).arg(FromA(BurnDrvGetText(DRV_SAMPLENAME)));
				bBracket = true;
			}
			if (bBracket) s += QStringLiteral(")");
#ifdef FBNEO_DEBUG
			s += QStringLiteral("\t(%1)").arg(QString::fromUtf8(BurnDrvGetSourcefile()));
#endif
			AddInfo(1, "ROM:", s);
		}
		{
			QStringList Parts;
			if (BurnDrvGetFlags() & BDF_PROTOTYPE) Parts << QStringLiteral("Prototype");
			if (BurnDrvGetFlags() & BDF_BOOTLEG)   Parts << QStringLiteral("Bootleg");
			if (BurnDrvGetFlags() & BDF_HACK)      Parts << QStringLiteral("Hack");
			if (BurnDrvGetFlags() & BDF_HOMEBREW)  Parts << QStringLiteral("Homebrew");
			if (BurnDrvGetFlags() & BDF_DEMO)      Parts << QStringLiteral("Demo");
			Parts << QStringLiteral("%1 Player%2").arg(BurnDrvGetMaxPlayers()).arg(BurnDrvGetMaxPlayers() != 1 ? QStringLiteral("s Max") : QString());
			if (BurnDrvGetText(DRV_BOARDROM)) Parts << QStringLiteral("uses Board-ROMs from %1").arg(FromA(BurnDrvGetText(DRV_BOARDROM)));
			AddInfo(2, "Info:", Parts.join(QStringLiteral(", ")));
		}
		{
			const bool bMVS = ((BurnDrvGetHardwareCode() & HARDWARE_SNK_MVS) == HARDWARE_SNK_MVS) && ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_SNK_NEOGEO);
			AddInfo(3, "Released:", QStringLiteral("%1 (%2, %3 Hardware)")
				.arg(BurnDrvGetTextA(DRV_MANUFACTURER) ? FromA(BurnDrvGetText(DRV_MANUFACTURER)) : QStringLiteral("Unknown"))
				.arg(FromA(BurnDrvGetText(DRV_DATE)))
				.arg(bMVS ? QStringLiteral("Neo Geo MVS Cartidge") : FromA(BurnDrvGetText(DRV_SYSTEM))));
		}
		AddInfo(4, "Genre:", QtGenreInfo());
		{
			QString s = BurnDrvGetTextA(DRV_COMMENT) ? FromA(BurnDrvGetText(DRV_COMMENT)) : QString();
			if (BurnDrvGetFlags() & BDF_HISCORE_SUPPORTED) s += (s.isEmpty() ? QString() : QStringLiteral(", ")) + QStringLiteral("high scores supported");
			AddInfo(5, "Notes:", s);
		}
		pInfo->setColumnStretch(1, 1);

		pTabs = new QTabWidget(this);

		pRomList = new QTreeWidget(this);
		pRomList->setRootIsDecorated(false);
		pRomList->setHeaderLabels({ QStringLiteral("Name"), QStringLiteral("Size (bytes)"), QStringLiteral("CRC32"), QStringLiteral("Type"), QStringLiteral("Flags") });
		AddRoms(true);
		if (BurnDrvGetTextA(DRV_BOARDROM)) {
			const INT32 nBoard = BurnDrvGetIndex(BurnDrvGetTextA(DRV_BOARDROM));
			if (nBoard >= 0) {
				const UINT32 nKeep = nBurnDrvActive;
				nBurnDrvActive = nBoard;
				AddRoms(false);
				nBurnDrvActive = nKeep;
			}
		}
		for (INT32 c = 0; c < 5; c++) pRomList->resizeColumnToContents(c);
		pTabs->addTab(pRomList, QStringLiteral("Rom Info"));

		QTreeWidget* pHdd = new QTreeWidget(this);
		pHdd->setRootIsDecorated(false);
		pHdd->setHeaderLabels({ QStringLiteral("Name"), QStringLiteral("Size (bytes)"), QStringLiteral("CRC32") });
		for (INT32 i = 0; i < 0x100; i++) {
			struct BurnHDDInfo hddi;
			char* szHDDName = NULL;
			memset(&hddi, 0, sizeof(hddi));
			BurnDrvGetHDDInfo(&hddi, i);
			BurnDrvGetHDDName(&szHDDName, i, 0);
			if (szHDDName == NULL) continue;
			new QTreeWidgetItem(pHdd, { FromA(szHDDName), QString(), QString() });
		}
		pTabs->addTab(pHdd, QStringLiteral("HDD Info"));

		QTreeWidget* pSamples = new QTreeWidget(this);
		pSamples->setRootIsDecorated(false);
		pSamples->setHeaderLabels({ QStringLiteral("Name") });
		if (BurnDrvGetTextA(DRV_SAMPLENAME) != NULL) {
			for (INT32 i = 0; i < 0x100; i++) {
				struct BurnSampleInfo si;
				char* szSampleName = NULL;
				memset(&si, 0, sizeof(si));
				BurnDrvGetSampleInfo(&si, i);
				BurnDrvGetSampleName(&szSampleName, i, 0);
				if (si.nFlags == 0) continue;
				new QTreeWidgetItem(pSamples, { FromA(szSampleName) });
			}
		}
		pTabs->addTab(pSamples, QStringLiteral("Sample Info"));

		QTextBrowser* pHistory = new QTextBrowser(this);
		pHistory->setHtml(HistoryHtml());
		pTabs->addTab(pHistory, QStringLiteral("History"));
		QTextBrowser* pCommands = new QTextBrowser(this);
		pCommands->setHtml(CommandsHtml());
		pTabs->addTab(pCommands, QStringLiteral("Commands"));

		const ImageTab Tabs[] = {
			{ "In Game", szAppPreviewsPath, "previews", false }, { "Title", szAppTitlesPath, "titles", false },
			{ "Select", szAppSelectPath, "select", false }, { "Versus", szAppVersusPath, "versus", false },
			{ "How To", szAppHowtoPath, "howto", false }, { "Scores", szAppScoresPath, "scores", false },
			{ "Bosses", szAppBossesPath, "bosses", false }, { "Game Over", szAppGameoverPath, "gameover", false },
			{ "Flyer", szAppFlyersPath, "flyers", true }, { "Cabinet", szAppCabinetsPath, "cabinets", true },
			{ "Marquee", szAppMarqueesPath, "marquees", true }, { "Controls", szAppControlsPath, "cpanel", true },
			{ "PCB", szAppPCBsPath, "pcbs", true },
		};
		for (const ImageTab& t : Tabs) {
			QLabel* pImage = new QLabel(this);
			pImage->setAlignment(Qt::AlignCenter);
			pImage->setMinimumSize(320, 240);
			pImage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
			pTabs->addTab(pImage, QString::fromUtf8(t.szName));
			ImageTabs.push_back({ pImage, t });
			ImagePix.push_back(QPixmap());
		}
		connect(pTabs, &QTabWidget::currentChanged, this, [this](int nTab) { ShowTab(nTab); });
		for (const QKeySequence& Key : { QKeySequence(Qt::CTRL | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageDown) }) {
			connect(new QShortcut(Key, this), &QShortcut::activated, this, [this] { pTabs->setCurrentIndex((pTabs->currentIndex() + 1) % pTabs->count()); });
		}
		for (const QKeySequence& Key : { QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageUp) }) {
			connect(new QShortcut(Key, this), &QShortcut::activated, this, [this] { pTabs->setCurrentIndex((pTabs->currentIndex() + pTabs->count() - 1) % pTabs->count()); });
		}

		pFavorite = new QCheckBox(QStringLiteral("Favorite"), this);
		LoadFavorites();
		pFavorite->setChecked(CheckFavorites(BurnDrvGetTextA(DRV_NAME)) != -1);
		QPushButton* pRescan = new QPushButton(QStringLiteral("Rescan Romset"), this);
		QPushButton* pClose = new QPushButton(QStringLiteral("Close"), this);
		pRescan->setAutoDefault(false);
		pClose->setDefault(true);
		QHBoxLayout* pButtons = new QHBoxLayout();
		pButtons->addWidget(pFavorite);
		pButtons->addStretch(1);
		pButtons->addWidget(pRescan);
		pButtons->addWidget(pClose);

		QVBoxLayout* pLayout = new QVBoxLayout(this);
		pLayout->addLayout(pInfo);
		pLayout->addWidget(pTabs, 1);
		pLayout->addLayout(pButtons);

		connect(pFavorite, &QCheckBox::clicked, this, [this](bool bChecked) {
			const UINT32 nKeep = nBurnDrvActive;
			nBurnDrvActive = nDrv;
			QtSetFavorite(bChecked);
			nBurnDrvActive = nKeep;
		});
		connect(pRescan, &QPushButton::clicked, this, [this] { Rescan(); });
		connect(pClose, &QPushButton::clicked, this, [this] { accept(); });

		resize(960, 720);
		nBurnDrvActive = nOldDrv;
	}

	void AddRoms(bool bMain)
	{
		for (INT32 i = 0; i < 0x100; i++) {
			struct BurnRomInfo ri;
			char* szRomName = NULL;
			memset(&ri, 0, sizeof(ri));
			BurnDrvGetRomInfo(&ri, i);
			BurnDrvGetRomName(&szRomName, i, 0);
			if (ri.nLen == 0) continue;
			if (bMain && (ri.nType & BRF_BIOS) && i >= 0x80) continue;
			new QTreeWidgetItem(pRomList, { FromA(szRomName), QString::number(ri.nLen),
				(ri.nType & BRF_NODUMP) ? QString() : QString::asprintf("%08X", ri.nCrc),
				RomTypeText(ri.nType), (ri.nType & BRF_NODUMP) ? QStringLiteral("No Dump") : QString() });
		}
	}

	void ShowTab(INT32 nTab)
	{
		const INT32 nImage = nTab - 5;
		if (nImage < 0 || nImage >= (INT32)ImageTabs.size()) return;
		if (ImagePix[nImage].isNull()) {
			const UINT32 nKeep = nBurnDrvActive;
			nBurnDrvActive = nDrv;
			ImagePix[nImage] = QtLoadSupportImage(ImageTabs[nImage].second.szPath, ImageTabs[nImage].second.szPrefix);
			nBurnDrvActive = nKeep;
		}
		ScaleImage(nImage);
	}

	void ScaleImage(INT32 nImage)
	{
		QLabel* pLabel = ImageTabs[nImage].first;
		const QPixmap& Pix = ImagePix[nImage];
		if (Pix.isNull()) {
			pLabel->setText(QStringLiteral("No image (") + QString::fromUtf8(ImageTabs[nImage].second.szPath) + QStringLiteral(")"));
			return;
		}
		const qreal fDpr = devicePixelRatioF();
		QSize Box = pLabel->size() * fDpr;
		if (!ImageTabs[nImage].second.bPreserve && Pix.width() >= Pix.height()) {
			QSize Want(Box.height() * 4 / 3, Box.height());
			if (Want.width() > Box.width()) Want = QSize(Box.width(), Box.width() * 3 / 4);
			Box = Want;
			QPixmap Scaled = Pix.scaled(Box, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
			Scaled.setDevicePixelRatio(fDpr);
			pLabel->setPixmap(Scaled);
			return;
		}
		QPixmap Scaled = Pix.scaled(Box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
		Scaled.setDevicePixelRatio(fDpr);
		pLabel->setPixmap(Scaled);
	}

	void resizeEvent(QResizeEvent* pEvent) override
	{
		QDialog::resizeEvent(pEvent);
		const INT32 nImage = pTabs->currentIndex() - 5;
		if (nImage >= 0 && nImage < (INT32)ImageTabs.size()) ScaleImage(nImage);
	}

	void Rescan()
	{
		const UINT32 nKeep = nBurnDrvActive;
		nBurnDrvActive = nDrv;
		switch (BzipOpen(1)) {
			case 0: gameAv[nDrv] = 3; break;
			case 2: gameAv[nDrv] = 1; break;
			case 1:
				gameAv[nDrv] = 0;
				BzipClose();
				BzipOpen(0);
				FBAPopupDisplay(PUF_TYPE_ERROR);
				break;
		}
		if (gameAv[nDrv] > 0) {
			if (pTabs->currentIndex() == 0 && pRomList->topLevelItemCount() > 0) {
				pRomList->topLevelItem(0)->setText(4, QStringLiteral("Romset OK!"));
			} else {
				QMessageBox::information(this, QStringLiteral("Information"), QStringLiteral("The ROMset is OK."));
			}
		}
		BzipClose();
		MarkGameAvScanned(nDrv);
		WriteGameAvb();
		nBurnDrvActive = nKeep;
	}
};

}

INT32 GameInfoDialogCreate(QWidget* pParent, INT32 nDrvSel)
{
	if (nDrvSel < 0 || (UINT32)nDrvSel >= nBurnDrvCount) {
		return 1;
	}
	if (gameAv == NULL) {
		CreateROMInfo(pParent);
	}
	GameInfoDialog Dlg(nDrvSel, pParent);
	if (pParent == NULL) {
		ScrnPrepareDialog(&Dlg);
		if (Dlg.windowHandle() && ScrnGetWindow()) {
			Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
		}
	}
	if (bDrvOkay) {
		if (!kNetGame && bAutoPause) { bRunPause = 1; PausedRedraw(); }
		AudSoundStop();
	}
	Dlg.exec();
	if (bDrvOkay) {
		if (!bAltPause && bRunPause) bRunPause = 0;
		AudSoundPlay();
	}
	return 0;
}
