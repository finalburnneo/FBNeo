#include <QDialog>
#include <QTreeWidget>
#include <QHeaderView>
#include <QComboBox>
#include <QLabel>
#include <QTextEdit>
#include <QPushButton>
#include <QGridLayout>
#include <QBoxLayout>
#include <QPixmap>
#include <QDir>
#include <QFileInfo>
#include <QWindow>
#include <sys/stat.h>

#include "burner.h"
#include "scrn_qt.h"

#define NUM_LANGUAGES		12
#define MAX_NODES			1024
#define MAX_ACTIVE_PATCHES	1024

INT32 nIpsSelectedLanguage	= 0;
UINT32 nIpsDrvDefine		= 0, nIpsMemExpLen[SND2_ROM + 1] = { 0 };

static TCHAR szDriverName[64];
static INT32 nRomOffset		= 0;
static TCHAR szIpsActivePatches[MAX_ACTIVE_PATCHES][MAX_PATH];

struct IpsExtraPatch {
	TCHAR** pszDat;
	UINT32 nCount;
};
static IpsExtraPatch _IpsEarly = { 0, 0 }, _IpsLast = { 0, 0 };

static const char* szLanguages[NUM_LANGUAGES] = { "English (US)", "Simplified Chinese", "Traditional Chinese", "Japanese", "Korean", "French", "Spanish", "Italian", "German", "Portuguese", "Polish", "Hungarian" };
static const char* szLanguageCodes[NUM_LANGUAGES] = { "en_US", "zh_CN", "zh_TW", "ja_JP", "ko_KR", "fr_FR", "es_ES", "it_IT", "de_DE", "pt_BR", "pl_PL", "hu_HU" };

static INT32 FileExists(const TCHAR* pszName)
{
	struct stat st;
	return stat(pszName, &st) == 0 && !S_ISDIR(st.st_mode);
}

static TCHAR* _strqtoken(TCHAR* s, const TCHAR* delims)
{
	static TCHAR* prev_str = NULL;
	TCHAR* token = NULL;

	if (!s) {
		if (!prev_str) return NULL;

		s = prev_str;
	}

	s += _tcsspn(s, delims);

	if (s[0] == _T('\0')) {
		prev_str = NULL;
		return NULL;
	}

	if (s[0] == _T('\"')) {
		token = ++s;
		if ((s = _tcspbrk(token, _T("\"")))) {
			*(s++) = '\0';
		}
		if (!s) {
			prev_str = NULL;
			return NULL;
		}
	} else {
		token = s;
	}

	if ((s = _tcspbrk(s, delims))) {
		*(s++) = _T('\0');
		prev_str = s;
	} else {
		prev_str = (char*)memchr((void*)token, '\0', MAX_PATH);
	}

	return token;
}

static TCHAR* GameIpsConfigName()
{
	static TCHAR szName[100];
	_stprintf(szName, _T("config/ips/%s.ini"), szDriverName);
	return szName;
}

static QStringList IpsDatFiles(const TCHAR* szDrv)
{
	const QString szDir = QString::fromUtf8(szAppIpsPath) + QString::fromUtf8(szDrv) + QStringLiteral("/");
	QStringList Files;
	for (const QString& szName : QDir(szDir).entryList({ QStringLiteral("*.dat") }, QDir::Files, QDir::Name | QDir::IgnoreCase)) {
		Files << szDir + szName;
	}
	return Files;
}

INT32 GetIpsNumPatches()
{
	return (INT32)IpsDatFiles(BurnDrvGetText(DRV_NAME)).size();
}

static TCHAR* GetPatchDescByLangcode(FILE* fp, INT32 nLang)
{
	TCHAR* desc = NULL, langtag[10] = { 0 };

	_stprintf(langtag, _T("[%s]"), szLanguageCodes[nLang]);

	fseek(fp, 0, SEEK_SET);

	while (!feof(fp)) {
		TCHAR s[4096];

		if (_fgetts(s, sizeof(s), fp) != NULL) {
			if (_tcsncmp(langtag, s, _tcslen(langtag)) != 0)
				continue;

			while (_fgetts(s, sizeof(s), fp) != NULL) {
				TCHAR* p;

				if (*s == _T('['))
					return desc;

				for (p = s; *p; p++) {
					if (*p == _T('\r') || *p == _T('\n')) {
						*p = _T('\0');
						break;
					}
				}

				if (desc) {
					INT32 len = _tcslen(desc) + _tcslen(s) + 2;
					TCHAR* p1 = (TCHAR*)malloc((len + 1) * sizeof(TCHAR));
					_stprintf(p1, _T("%s\n%s"), desc, s);
					free(desc);
					desc = p1;
				} else {
					desc = (TCHAR*)malloc((_tcslen(s) + 1) * sizeof(TCHAR));
					if (desc != NULL)
						_tcscpy(desc, s);
				}
			}
		}
	}

	return desc;
}

static QString IpsPatchDesc(const QString& szFile)
{
	const QByteArray szPath = szFile.toUtf8();
	const TCHAR* pszReadMode = AdaptiveEncodingReads(szPath.constData());
	QString szDesc;
	if (pszReadMode) {
		FILE* fp = _tfopen(szPath.constData(), pszReadMode);
		if (fp) {
			TCHAR* pDesc = GetPatchDescByLangcode(fp, nIpsSelectedLanguage);
			if (pDesc == NULL) pDesc = GetPatchDescByLangcode(fp, 0);
			if (pDesc == NULL) pDesc = GetPatchDescByLangcode(fp, 1);
			if (pDesc) {
				szDesc = QString::fromUtf8(pDesc);
				free(pDesc);
			}
			fclose(fp);
		}
	}
	return szDesc.isEmpty() ? QFileInfo(szFile).fileName() : szDesc;
}

static INT32 GetIpsNumActivePatches()
{
	INT32 nActivePatches = 0;

	for (INT32 i = 0; i < MAX_ACTIVE_PATCHES; i++) {
		if (_tcsicmp(szIpsActivePatches[i], _T(""))) nActivePatches++;
	}

	return nActivePatches;
}

INT32 LoadIpsActivePatches()
{
	_tcscpy(szDriverName, BurnDrvGetText(DRV_NAME));

	for (INT32 i = 0; i < MAX_ACTIVE_PATCHES; i++) {
		_stprintf(szIpsActivePatches[i], _T(""));
	}

	FILE* fp = _tfopen(GameIpsConfigName(), _T("rt"));
	TCHAR szLine[MAX_PATH];
	INT32 nActivePatches = 0;

	if (fp) {
		while (_fgetts(szLine, MAX_PATH, fp) && nActivePatches < MAX_ACTIVE_PATCHES) {
			INT32 nLen = _tcslen(szLine);

			while (nLen > 0 && (szLine[nLen - 1] == 10 || szLine[nLen - 1] == 13)) {
				szLine[nLen - 1] = 0;
				nLen--;
			}

			if (!_tcsnicmp(szLine, _T("//"), 2)) continue;
			if (!_tcsicmp(szLine, _T("")))       continue;

			_sntprintf(szIpsActivePatches[nActivePatches], MAX_PATH, _T("%s%s/%s"), szAppIpsPath, szDriverName, szLine);
			nActivePatches++;
		}

		fclose(fp);
	}

	return nActivePatches;
}


namespace {

enum { ROLE_FILE = Qt::UserRole + 1 };

class IpsDialog : public QDialog
{
public:
	QTreeWidget* pTree = NULL;
	QComboBox* pLanguage = NULL;
	QTextEdit* pDesc = NULL;
	QLabel* pPreview = NULL;
	QString szFullName;

	IpsDialog(QWidget* pParent) : QDialog(pParent)
	{
		szFullName = QString::fromUtf8(BurnDrvGetFullNameLocalised());
		TCHAR* pszName;
		while ((pszName = BurnDrvGetText(DRV_NEXTNAME | DRV_FULLNAME)) != NULL) {
			szFullName += QStringLiteral(" • ") + QString::fromUtf8(pszName);
		}
		setWindowTitle(QStringLiteral("IPS Patch Manager - ") + szFullName);
		_tcscpy(szDriverName, BurnDrvGetText(DRV_NAME));

		pTree = new QTreeWidget(this);
		pTree->setHeaderHidden(true);
		pPreview = new QLabel(this);
		pPreview->setAlignment(Qt::AlignCenter);
		pPreview->setFrameStyle(QFrame::Panel | QFrame::Sunken);
		pPreview->setMinimumSize(304, 228);
		pLanguage = new QComboBox(this);
		for (INT32 i = 0; i < NUM_LANGUAGES; i++) {
			pLanguage->addItem(QString::fromUtf8(szLanguages[i]));
		}
		pLanguage->setCurrentIndex(nIpsSelectedLanguage);
		QPushButton* pDeselect = new QPushButton(QStringLiteral("Deselect All"), this);
		pDesc = new QTextEdit(this);
		pDesc->setReadOnly(true);
		QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), this);
		QPushButton* pOk = new QPushButton(QStringLiteral("OK"), this);
		pDeselect->setAutoDefault(false);
		pCancel->setAutoDefault(false);
		pOk->setDefault(true);

		QHBoxLayout* pTop = new QHBoxLayout();
		pTop->addWidget(pTree, 3);
		pTop->addWidget(pPreview, 2);
		QHBoxLayout* pLang = new QHBoxLayout();
		pLang->addWidget(new QLabel(QStringLiteral("Language:"), this));
		pLang->addWidget(pLanguage);
		pLang->addWidget(pDeselect);
		pLang->addStretch(1);
		QHBoxLayout* pButtons = new QHBoxLayout();
		pButtons->addStretch(1);
		pButtons->addWidget(pCancel);
		pButtons->addWidget(pOk);
		QVBoxLayout* pLayout = new QVBoxLayout(this);
		pLayout->addLayout(pTop, 3);
		pLayout->addLayout(pLang);
		pLayout->addWidget(pDesc, 2);
		pLayout->addLayout(pButtons);

		FillListBox();
		CheckActivePatches();

		connect(pTree, &QTreeWidget::currentItemChanged, this, [this] { RefreshPatch(); });
		connect(pLanguage, QOverload<int>::of(&QComboBox::activated), this, [this](int nLang) {
			nIpsSelectedLanguage = nLang;
			const QStringList Checked = CheckedFiles();
			FillListBox();
			SetChecked(Checked);
			RefreshPatch();
		});
		connect(pDeselect, &QPushButton::clicked, this, [this] { SetChecked(QStringList()); });
		connect(pOk, &QPushButton::clicked, this, [this] { SavePatches(); accept(); });
		connect(pCancel, &QPushButton::clicked, this, [this] { reject(); });

		resize(820, 640);
	}

	void FillListBox()
	{
		pTree->clear();
		for (const QString& szFile : IpsDatFiles(szDriverName)) {
			QString szName = IpsPatchDesc(szFile).section(QLatin1Char('\n'), 0, 0).trimmed();
			if (szName.isEmpty()) szName = QFileInfo(szFile).fileName();
			const qsizetype nSlash = szName.indexOf(QLatin1Char('/'));
			QTreeWidgetItem* pParentItem = NULL;
			if (nSlash > 0) {
				const QString szCategory = szName.left(nSlash);
				for (int i = 0; i < pTree->topLevelItemCount(); i++) {
					if (pTree->topLevelItem(i)->text(0).compare(szCategory, Qt::CaseInsensitive) == 0 && pTree->topLevelItem(i)->data(0, ROLE_FILE).isNull()) {
						pParentItem = pTree->topLevelItem(i);
						break;
					}
				}
				if (pParentItem == NULL) {
					pParentItem = new QTreeWidgetItem(pTree, { szCategory });
				}
				szName = szName.mid(nSlash + 1);
			}
			QTreeWidgetItem* pItem = pParentItem ? new QTreeWidgetItem(pParentItem, { szName }) : new QTreeWidgetItem(pTree, { szName });
			pItem->setData(0, ROLE_FILE, szFile);
			pItem->setFlags(pItem->flags() | Qt::ItemIsUserCheckable);
			pItem->setCheckState(0, Qt::Unchecked);
		}
		pTree->expandAll();
	}

	QList<QTreeWidgetItem*> PatchItems()
	{
		QList<QTreeWidgetItem*> Items;
		QTreeWidgetItemIterator It(pTree);
		while (*It) {
			if (!(*It)->data(0, ROLE_FILE).isNull()) Items << *It;
			++It;
		}
		return Items;
	}

	QStringList CheckedFiles()
	{
		QStringList Files;
		for (QTreeWidgetItem* p : PatchItems()) {
			if (p->checkState(0) == Qt::Checked) Files << p->data(0, ROLE_FILE).toString();
		}
		return Files;
	}

	void SetChecked(const QStringList& Files)
	{
		for (QTreeWidgetItem* p : PatchItems()) {
			p->setCheckState(0, Files.contains(p->data(0, ROLE_FILE).toString(), Qt::CaseInsensitive) ? Qt::Checked : Qt::Unchecked);
		}
	}

	void CheckActivePatches()
	{
		const INT32 nActivePatches = LoadIpsActivePatches();
		QStringList Active;
		for (INT32 i = 0; i < nActivePatches; i++) Active << QString::fromUtf8(szIpsActivePatches[i]);
		SetChecked(Active);
	}

	void RefreshPatch()
	{
		pDesc->clear();
		pPreview->clear();
		QTreeWidgetItem* pItem = pTree->currentItem();
		if (pItem == NULL || pItem->data(0, ROLE_FILE).isNull()) return;
		const QString szFile = pItem->data(0, ROLE_FILE).toString();
		pDesc->setPlainText(IpsPatchDesc(szFile));
		QString szPng = szFile;
		szPng.chop(3);
		szPng += QStringLiteral("png");
		QPixmap Pix;
		if (QFileInfo::exists(szPng) && Pix.load(szPng)) {
			pPreview->setPixmap(Pix.scaled(pPreview->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
		}
	}

	void SavePatches()
	{
		for (INT32 i = 0; i < MAX_ACTIVE_PATCHES; i++) {
			_stprintf(szIpsActivePatches[i], _T(""));
		}
		const QStringList Files = CheckedFiles();
		INT32 nActivePatches = 0;
		for (const QString& szFile : Files) {
			if (nActivePatches >= MAX_ACTIVE_PATCHES) break;
			_tcsncpy(szIpsActivePatches[nActivePatches++], szFile.toUtf8().constData(), MAX_PATH - 1);
		}

		QDir().mkpath(QStringLiteral("config/ips"));
		FILE* fp = _tfopen(GameIpsConfigName(), _T("wt"));
		if (fp) {
			_ftprintf(fp, _T("// ") _T(APP_TITLE) _T(" v%s --- IPS Config File for %s (%s)\n\n"), szAppBurnVer, szDriverName, szFullName.toUtf8().constData());
			for (const QString& szFile : Files) {
				_ftprintf(fp, _T("%s\n"), QFileInfo(szFile).fileName().toUtf8().constData());
			}
			fclose(fp);
		}
	}
};

}

INT32 IpsManagerCreate(QWidget* pParent)
{
	IpsDialog Dlg(pParent);
	Dlg.exec();
	return 1;
}


#define IPS_SIGNATURE  "PATCH"
#define IPS_TAG_EOF    "EOF"
#define IPS_EXT        _T(".ips")

#define BYTE3_TO_UINT(bp)						\
	 (((UINT32)(bp)[0] << 16) & 0x00FF0000) |	\
	 (((UINT32)(bp)[1] <<  8) & 0x0000FF00) |	\
	 (( UINT32)(bp)[2]        & 0x000000FF)

#define BYTE2_TO_UINT(bp)						\
	(((UINT32)(bp)[0] << 8) & 0xFF00) |			\
	(( UINT32)(bp)[1]       & 0x00FF)

bool bDoIpsPatch = false;

static void PatchFile(const char* ips_path, UINT8* base, bool readonly)
{
	char buf[6];
	FILE* f      = NULL;
	INT32 Offset = 0, Size = 0;
	UINT8* mem8  = NULL;

	if (NULL == (f = fopen(ips_path, "rb"))) {
		bprintf(0, _T("IPS - Can't open file %S!  Aborting.\n"), ips_path);
		return;
	}

	memset(buf, 0, sizeof(buf));
	fread(buf, 1, 5, f);
	if (strcmp(buf, IPS_SIGNATURE)) {
		bprintf(0, _T("IPS - Bad IPS-Signature in: %S.\n"), ips_path);
		if (f)
		{
			fclose(f);
		}
		return;
	} else {
		bprintf(0, _T("IPS - Patching with: %S. (%S)\n"), ips_path, (readonly) ? "Read-Only" : "Write");
		UINT8 ch   = 0;
		INT32 bRLE = 0;
		while (!feof(f)) {
			fread(buf, 1, 3, f);
			buf[3] = 0;
			if (strcmp(buf, IPS_TAG_EOF) == 0)
				break;

			Offset = BYTE3_TO_UINT(buf);

			fread(buf, 1, 2, f);
			Size = BYTE2_TO_UINT(buf);

			bRLE = (Size == 0);
			if (bRLE) {
				fread(buf, 1, 2, f);
				Size = BYTE2_TO_UINT(buf);
				ch   = fgetc(f);
			}

			while (Size--) {
				if (!readonly) mem8 = base + Offset + nRomOffset;
				Offset++;
				if (readonly) {
					if (!bRLE) fgetc(f);
				} else {
					*mem8 = bRLE ? ch : fgetc(f);
				}
			}
		}
	}

	if (readonly && (0 == nIpsMemExpLen[EXP_FLAG])) {
		nIpsMemExpLen[LOAD_ROM] = Offset;
	}

	fclose(f);
}

static char* stristr_int(const char* str1, const char* str2)
{
	const char* p1 = str1;
	const char* p2 = str2;
	const char* r = (!*p2) ? str1 : NULL;

	while (*p1 && *p2) {
		if (tolower((UINT8)*p1) == tolower((UINT8)*p2)) {
			if (!r) {
				r = p1;
			}

			p2++;
		} else {
			p2 = str2;
			if (r) {
				p1 = r + 1;
			}

			if (tolower((UINT8)*p1) == tolower((UINT8)*p2)) {
				r = p1;
				p2++;
			} else {
				r = NULL;
			}
		}

		p1++;
	}

	return (*p2) ? NULL : (char*)r;
}

static UINT32 hexto32(const char *s)
{
	UINT32 val = 0;
	char c;

	while ((c = *s++)) {
		UINT8 v = ((c & 0xf) + (c >> 6)) | ((c >> 3) & 0x8);
		val = (val << 4) | (UINT32)v;
	}

	return val;
}

static char *strqtoken(char *s, const char *delims)
{
	static char *prev_str = NULL;
	char *token = NULL;

	if (!s) s = prev_str;

	s += strspn(s, delims);
	if (s[0] == '\0') {
		prev_str = s;
		return NULL;
	}

	if (s[0] == '\"') {
		token = ++s;
		if ((s = strpbrk(token, "\""))) {
			*(s++) = '\0';
		}
	} else {
		token = s;
	}

	if ((s = strpbrk(s, delims))) {
		*(s++) = '\0';
		prev_str = s;
	} else {
		prev_str = (char*)memchr((void *)token, '\0', MAX_PATH);
	}

	return token;
}

static inline const TCHAR* GetPathSeparator(const TCHAR* path)
{
	if (!path || !*path)
		return _T("");

	UINT32 len = _tcslen(path);
	TCHAR last = path[len - 1];
	if (last != _T('\\') && last != _T('/'))
		return _T("/");

	return _T("");
}

static void DoPatchGame(const TCHAR* patch_name, const TCHAR* game_name, const UINT32 crc, UINT8* base, bool readonly)
{
	TCHAR s[MAX_PATH] = { 0 };
	TCHAR* p          = NULL;
	TCHAR* rom_name   = NULL;
	TCHAR* ips_name   = NULL;
	TCHAR* ips_offs   = NULL;
	TCHAR* ips_crc    = NULL;
	UINT32 nIps_crc   = 0;
	FILE* fp          = NULL;


	const TCHAR* pszReadMode = AdaptiveEncodingReads(patch_name);
	if (!pszReadMode)
		return;

	const TCHAR* pszAppRomPaths = (2 == nQuickOpen) ? szAppQuickPath : szAppIpsPath;
	const TCHAR* pszDriverName  = (2 == nQuickOpen) ? szDriverName   : BurnDrvGetText(DRV_NAME);

	if ((fp = _tfopen(patch_name, pszReadMode)) != NULL) {
		bool bTarget = false;

		while (!feof(fp)) {
			if (_fgetts(s, sizeof(s), fp) != NULL) {
				p = s;
#if 0
				if (strncmp(p, UTF8_SIGNATURE, strlen(UTF8_SIGNATURE)) == 0)
					p += strlen(UTF8_SIGNATURE);
#endif
				if (p[0] == _T('['))
					break;

#define DELIM_TOKENS_NAME _T(" \t\r\n")
#define DELIM_TOKENS      _T(" \t\r\n()")

				rom_name = _strqtoken(p, DELIM_TOKENS_NAME);

				if (!rom_name)
					continue;
				if (*rom_name == _T('#'))
					continue;

				ips_name = _strqtoken(NULL, DELIM_TOKENS_NAME);
				if (!ips_name)
					continue;

				nIps_crc = 0;
				nRomOffset = 0;
				if (NULL != (ips_offs = _strqtoken(NULL, DELIM_TOKENS))) {
					if (     0 == _tcscmp(ips_offs, _T("IPS_OFFSET_016"))) nRomOffset = 0x1000000;
					else if (0 == _tcscmp(ips_offs, _T("IPS_OFFSET_032"))) nRomOffset = 0x2000000;
					else if (0 == _tcscmp(ips_offs, _T("IPS_OFFSET_048"))) nRomOffset = 0x3000000;
					else if (0 == _tcscmp(ips_offs, _T("IPS_OFFSET_064"))) nRomOffset = 0x4000000;
					else if (0 == _tcscmp(ips_offs, _T("IPS_OFFSET_080"))) nRomOffset = 0x5000000;
					else if (0 == _tcscmp(ips_offs, _T("IPS_OFFSET_096"))) nRomOffset = 0x6000000;
					else if (0 == _tcscmp(ips_offs, _T("IPS_OFFSET_112"))) nRomOffset = 0x7000000;
					else if (0 == _tcscmp(ips_offs, _T("IPS_OFFSET_128"))) nRomOffset = 0x8000000;
					else if (0 == _tcscmp(ips_offs, _T("IPS_OFFSET_144"))) nRomOffset = 0x9000000;

					if (nRomOffset != 0) {
						ips_offs = _strqtoken(NULL, DELIM_TOKENS);
					}
				}

				if (ips_offs && stristr_int(_TtoA(ips_offs), "crc")) {
					ips_crc = _strqtoken(NULL, DELIM_TOKENS);
					if (ips_crc) {
						nIps_crc = hexto32(_TtoA(ips_crc));
					}
				}

#undef DELIM_TOKENS_NAME
#undef DELIM_TOKENS

				char* has_ext = stristr_int(_TtoA(ips_name), ".ips");

				if (_tcsicmp(rom_name, game_name))
					if (nIps_crc != crc)
						continue;

				bTarget = true;

				if (!readonly) {
					bprintf(0, _T("ips name:[%S]\n"), ips_name);
					bprintf(0, _T("rom name:[%S]\n"), rom_name);
					bprintf(0, _T("rom crc :[%x]\n"), nIps_crc);
				}
#if 0
				bool bHasDir = false;
				TCHAR* str = ips_name;

				while (_T('\0') != *str) {
					if ((_T('\\') == *str) || (_T('/') == *str)) {
						bHasDir = true;
						str = NULL;
						break;
					}
					str++;
				}
#endif

				TCHAR ips_path[MAX_PATH] = { 0 };
				bool bIsAbsolutePath = false;
				bool bHasDir = false;

				for (const TCHAR* str = ips_name; *str; str++) {
					if (*str == _T('\\') || *str == _T('/')) {
						bHasDir = true;
						break;
					}
				}

				if ((ips_name[0] == _T('\\') && ips_name[1] == _T('\\')) ||
					(ips_name[0] == _T('/') && ips_name[1] == _T('/'))) {
					bIsAbsolutePath = true;
				} else if (ips_name[0] != _T('\0') && ips_name[1] == _T(':')) {
					if (ips_name[2] == _T('\\') || ips_name[2] == _T('/'))
						bIsAbsolutePath = true;
				} else if (ips_name[0] == _T('\\') || ips_name[0] == _T('/')) {
					bIsAbsolutePath = true;
				}

				if (bIsAbsolutePath) {
					_sntprintf(ips_path, MAX_PATH, _T("%s%s"),
						ips_name, has_ext ? _T("") : IPS_EXT);
				}
				else if ((ips_name[0] == _T('.') && ips_name[1] == _T('.') &&
					(ips_name[2] == _T('/') || ips_name[2] == _T('\\')))) {
					const TCHAR* sep = GetPathSeparator(pszAppRomPaths);
					_sntprintf(ips_path, MAX_PATH, _T("%s%s%s%s"),
						pszAppRomPaths, sep,
						ips_name + 3,
						has_ext ? _T("") : IPS_EXT);
				}
				else if ((ips_name[0] == _T('.') &&
					(ips_name[1] == _T('/') || ips_name[1] == _T('\\')))) {
					const TCHAR* sep1 = GetPathSeparator(pszAppRomPaths);
					const TCHAR* sep2 = GetPathSeparator(pszDriverName);
					_sntprintf(ips_path, MAX_PATH, _T("%s%s%s%s%s%s"),
						pszAppRomPaths, sep1,
						pszDriverName,  sep2,
						ips_name + 2,
						has_ext ? _T("") : IPS_EXT);
				}
				else if (bHasDir) {
					const TCHAR* sep = GetPathSeparator(pszAppRomPaths);
					_sntprintf(ips_path, MAX_PATH, _T("%s%s%s%s"),
						pszAppRomPaths, sep,
						ips_name,
						has_ext ? _T("") : IPS_EXT);
				}
				else {
					const TCHAR* sep1 = GetPathSeparator(pszAppRomPaths);
					const TCHAR* sep2 = GetPathSeparator(pszDriverName);
					_sntprintf(ips_path, MAX_PATH, _T("%s%s%s%s%s%s"),
						pszAppRomPaths, sep1,
						pszDriverName,  sep2,
						ips_name,
						has_ext ? _T("") : IPS_EXT);
				}

				PatchFile(_TtoA(ips_path), base, readonly);
			}
		}
		fclose(fp);

		if (!bTarget && (0 == nIpsMemExpLen[EXP_FLAG])) {
			nIpsMemExpLen[LOAD_ROM] = 0;
		}
	}
}

#undef IPS_EXT
#undef IPS_TAG_EOF
#undef IPS_SIGNATURE

static UINT32 GetIpsDefineExpValue(TCHAR* pszTmp)
{
	if (NULL == (pszTmp = _strqtoken(NULL, _T(" \t\r\n"))))
		return 0U;

	INT32 nRet = 0;

	if      (0 == _tcscmp(pszTmp, _T("EXP_VALUE_001"))) nRet = 0x0010000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_002"))) nRet = 0x0020000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_003"))) nRet = 0x0030000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_004"))) nRet = 0x0040000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_005"))) nRet = 0x0050000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_006"))) nRet = 0x0060000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_007"))) nRet = 0x0070000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_008"))) nRet = 0x0080000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_010"))) nRet = 0x0100000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_020"))) nRet = 0x0200000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_030"))) nRet = 0x0300000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_040"))) nRet = 0x0400000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_050"))) nRet = 0x0500000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_060"))) nRet = 0x0600000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_070"))) nRet = 0x0700000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_080"))) nRet = 0x0800000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_100"))) nRet = 0x1000000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_200"))) nRet = 0x2000000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_300"))) nRet = 0x3000000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_400"))) nRet = 0x4000000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_500"))) nRet = 0x5000000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_600"))) nRet = 0x6000000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_700"))) nRet = 0x7000000;
	else if (0 == _tcscmp(pszTmp, _T("EXP_VALUE_800"))) nRet = 0x8000000;
	else if (EOF != (_stscanf(pszTmp, _T("%x"), &nRet))) return nRet;

	return nRet;
}

static void ExtraPatchesExit()
{
	if (_IpsEarly.nCount > 0) {
		for (UINT32 i = 0; i < _IpsEarly.nCount; i++) {
			if (NULL != _IpsEarly.pszDat[i]) {
				free(_IpsEarly.pszDat[i]);
				_IpsEarly.pszDat[i] = NULL;
			}
		}
	}
	free(_IpsEarly.pszDat);
	_IpsEarly.pszDat = NULL;
	_IpsEarly.nCount = 0;

	if (_IpsLast.nCount > 0) {
		for (UINT32 i = 0; i < _IpsLast.nCount; i++) {
			if (NULL != _IpsLast.pszDat[i]) {
				free(_IpsLast.pszDat[i]);
				_IpsLast.pszDat[i] = NULL;
			}
		}
	}
	free(_IpsLast.pszDat);
	_IpsLast.pszDat = NULL;
	_IpsLast.nCount = 0;
}

static void ExtraPatchesInit(const INT32 nActivePatches)
{
	ExtraPatchesExit();

	const TCHAR* pszAppRomPaths = (2 == nQuickOpen) ? szAppQuickPath : szAppIpsPath;
	const TCHAR* pszDriverName  = (2 == nQuickOpen) ? szDriverName   : BurnDrvGetText(DRV_NAME);

	for (INT32 i = 0; i < nActivePatches; i++) {
		TCHAR str[MAX_PATH] = { 0 }, * ptr = NULL, * tmp = NULL;
		FILE* fp = NULL;
		INT32 nNumbers = 0;

		const TCHAR* pszReadMode = AdaptiveEncodingReads(szIpsActivePatches[i]);
		if (NULL == pszReadMode) continue;

		if (NULL != (fp = _tfopen(szIpsActivePatches[i], pszReadMode))) {
			while (!feof(fp)) {
				if (NULL != _fgetts(str, sizeof(str), fp)) {
					ptr = str;

					if (NULL == (tmp = _strqtoken(ptr, _T(" \t\r\n"))))
						continue;
					if (_T('[') == tmp[0])
						break;
					if ((_T('/') == tmp[0]) && (_T('/') == tmp[1]))
						continue;
					if ((0 != _tcscmp(tmp, _T("#define"))) && (0 != _tcscmp(tmp, _T("#include")))) {
						nNumbers++;
						continue;
					} else {
						if (0 == _tcscmp(tmp, _T("#define"))) {
							continue;
						}
						if (0 == _tcscmp(tmp, _T("#include"))) {
							if (NULL == (tmp = _strqtoken(NULL, _T(" \t\r\n"))))
								continue;
							if ((NULL != _tcsrchr(tmp, _T('/'))) || (NULL != _tcsrchr(tmp, _T('\\'))))
								continue;

							TCHAR szInclde[MAX_PATH] = { 0 };
							const TCHAR* pszFormat = (NULL == _tcsrchr(tmp, _T('.'))) ? _T("%s%s/%s.dat") : _T("%s%s/%s");
							_stprintf(szInclde, pszFormat, pszAppRomPaths, pszDriverName, tmp);

							if (!FileExists(szInclde))
								continue;

							TCHAR** newArray = (TCHAR**)realloc((nNumbers > 0) ? _IpsLast.pszDat : _IpsEarly.pszDat, (((nNumbers > 0) ? _IpsLast.nCount : _IpsEarly.nCount) + 1) * sizeof(TCHAR*));
							((nNumbers > 0) ? _IpsLast.pszDat : _IpsEarly.pszDat) = newArray;

							((nNumbers > 0) ? _IpsLast.pszDat : _IpsEarly.pszDat)[(nNumbers > 0) ? _IpsLast.nCount : _IpsEarly.nCount] = (TCHAR*)malloc(MAX_PATH * sizeof(TCHAR));
							_tcscpy(((nNumbers > 0) ? _IpsLast.pszDat : _IpsEarly.pszDat)[(nNumbers > 0) ? _IpsLast.nCount : _IpsEarly.nCount], szInclde);
							((nNumbers > 0) ? _IpsLast.nCount : _IpsEarly.nCount)++;
						}
					}
				}
			}
			fclose(fp);
		}
	}
}

static void GetIpsDrvDefine()
{
	if (!bDoIpsPatch)
		return;

	nIpsDrvDefine = 0;
	memset(nIpsMemExpLen, 0, sizeof(nIpsMemExpLen));

	INT32 nActivePatches = GetIpsNumActivePatches();
	ExtraPatchesInit(nActivePatches);

	INT32 nCount = _IpsEarly.nCount + nActivePatches + _IpsLast.nCount;

	for (INT32 i = 0; i < nCount; i++) {
		TCHAR str[MAX_PATH] = { 0 }, * ptr = NULL, * tmp = NULL, * pszDatName = szIpsActivePatches[i];
		FILE* fp = NULL;

		if ((_IpsEarly.nCount) > 0 || (_IpsLast.nCount > 0)) {
			if ((i >= 0) && (i < _IpsEarly.nCount)) {
				pszDatName = _IpsEarly.pszDat[i];
			}
			if ((i >= _IpsEarly.nCount) && (i < (_IpsEarly.nCount + nActivePatches))) {
				pszDatName = szIpsActivePatches[i - _IpsEarly.nCount];
			}
			if (i >= (_IpsEarly.nCount + nActivePatches)) {
				pszDatName = _IpsLast.pszDat[i - (_IpsEarly.nCount + nActivePatches)];
			}
		}

		const TCHAR* pszReadMode = AdaptiveEncodingReads(pszDatName);
		if (NULL == pszReadMode) continue;

		if (NULL != (fp = _tfopen(pszDatName, pszReadMode))) {
			while (!feof(fp)) {
				if (NULL != _fgetts(str, sizeof(str), fp)) {
					ptr = str;
#if 0
					if (0 == strncmp(ptr, UTF8_SIGNATURE, strlen(UTF8_SIGNATURE)))
						ptr += strlen(UTF8_SIGNATURE);
#endif
					if (NULL == (tmp = _strqtoken(ptr,  _T(" \t\r\n"))))
						continue;
					if (_T('[') == tmp[0])
						break;
					if ((_T('/') == tmp[0]) && (_T('/') == tmp[1]))
						continue;
					if (0 == _tcscmp(tmp, _T("#define"))) {
						if (NULL == (tmp = _strqtoken(NULL, _T(" \t\r\n"))))
							continue;

						UINT32 nNewValue = 0;

						if (0 == _tcscmp(tmp, _T("IPS_NOT_PROTECT"))) {
							nIpsDrvDefine |= IPS_NOT_PROTECT;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_PGM_SPRHACK"))) {
							nIpsDrvDefine |= IPS_PGM_SPRHACK;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_PGM_MAPHACK"))) {
							nIpsDrvDefine |= IPS_PGM_MAPHACK;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_PGM_SNDOFFS"))) {
							nIpsDrvDefine |= IPS_PGM_SNDOFFS;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_SNES_VRAMHK"))) {
							nIpsDrvDefine |= IPS_SNES_VRAMHK;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_NEO_RAMHACK"))) {
							nIpsDrvDefine |= IPS_NEO_RAMHACK;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_LOAD_EXPAND"))) {
							nIpsDrvDefine |= IPS_LOAD_EXPAND;
							nIpsMemExpLen[EXP_FLAG] = 1;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[LOAD_ROM])
								nIpsMemExpLen[LOAD_ROM] = nNewValue;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_EXTROM_INCL"))) {
							nIpsDrvDefine |= IPS_EXTROM_INCL;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[EXTR_ROM])
								nIpsMemExpLen[EXTR_ROM] = nNewValue;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_PRG1_EXPAND"))) {
							nIpsDrvDefine |= IPS_PRG1_EXPAND;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[PRG1_ROM])
								nIpsMemExpLen[PRG1_ROM] = nNewValue;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_PRG2_EXPAND"))) {
							nIpsDrvDefine |= IPS_PRG2_EXPAND;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[PRG2_ROM])
								nIpsMemExpLen[PRG2_ROM] = nNewValue;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_GRA1_EXPAND"))) {
							nIpsDrvDefine |= IPS_GRA1_EXPAND;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[GRA1_ROM])
								nIpsMemExpLen[GRA1_ROM] = nNewValue;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_GRA2_EXPAND"))) {
							nIpsDrvDefine |= IPS_GRA2_EXPAND;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[GRA2_ROM])
								nIpsMemExpLen[GRA2_ROM] = nNewValue;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_GRA3_EXPAND"))) {
							nIpsDrvDefine |= IPS_GRA3_EXPAND;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[GRA3_ROM])
								nIpsMemExpLen[GRA3_ROM] = nNewValue;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_ACPU_EXPAND"))) {
							nIpsDrvDefine |= IPS_ACPU_EXPAND;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[ACPU_ROM])
								nIpsMemExpLen[ACPU_ROM] = nNewValue;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_SND1_EXPAND"))) {
							nIpsDrvDefine |= IPS_SND1_EXPAND;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[SND1_ROM])
								nIpsMemExpLen[SND1_ROM] = nNewValue;
							continue;
						}
						if (0 == _tcscmp(tmp, _T("IPS_SND2_EXPAND"))) {
							nIpsDrvDefine |= IPS_SND2_EXPAND;
							if ((nNewValue = GetIpsDefineExpValue(tmp)) > nIpsMemExpLen[SND2_ROM])
								nIpsMemExpLen[SND2_ROM] = nNewValue;
							continue;
						}
					}
				}
			}
			fclose(fp);
		}
	}
}

void IpsApplyPatches(UINT8* base, char* rom_name, UINT32 crc, bool readonly)
{
	if (!bDoIpsPatch)
		return;

	INT32 nActivePatches = GetIpsNumActivePatches();
	INT32 nCount = _IpsEarly.nCount + nActivePatches + _IpsLast.nCount;

	for (INT32 i = 0; i < nCount; i++) {
		TCHAR* pszDatName = szIpsActivePatches[i];
		if ((_IpsEarly.nCount) > 0 || (_IpsLast.nCount > 0)) {
			if ((i >= 0) && (i < _IpsEarly.nCount)) {
				pszDatName = _IpsEarly.pszDat[i];
			}
			if ((i >= _IpsEarly.nCount) && (i < (_IpsEarly.nCount + nActivePatches))) {
				pszDatName = szIpsActivePatches[i - _IpsEarly.nCount];
			}
			if (i >= (_IpsEarly.nCount + nActivePatches)) {
				pszDatName = _IpsLast.pszDat[i - (_IpsEarly.nCount + nActivePatches)];
			}
		}
		DoPatchGame(pszDatName, _AtoT(rom_name), crc, base, readonly);
	}
}

void IpsPatchInit()
{
	GetIpsDrvDefine();
}

void IpsPatchExit()
{
	ExtraPatchesExit();
	memset(nIpsMemExpLen, 0, sizeof(nIpsMemExpLen));

	nIpsDrvDefine = 0;
	bDoIpsPatch   = false;
}



#ifndef IPS_EXT
#define IPS_EXT        _T(".ips")
#endif

static INT32 IpsVerifyDat(const TCHAR* pszDatFile)
{
	TCHAR s[MAX_PATH] = { 0 }, * p = NULL, * rom_name = NULL, * ips_name = NULL;
	FILE* fp = NULL;

	const TCHAR* pszReadMode = AdaptiveEncodingReads(pszDatFile);
	if (NULL == pszReadMode) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS: %s\n\n"), pszDatFile);
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_ENCODING), pszDatFile);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return -1;
	}
	if (NULL== (fp = _tfopen(pszDatFile, pszReadMode))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS: %s\n\n"), pszDatFile);
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_OPEN), pszDatFile);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return -2;
	}

	const TCHAR* pszAppRomPaths = (2 == nQuickOpen) ? szAppQuickPath : szAppIpsPath;
	const TCHAR* pszDriverName  = (2 == nQuickOpen) ? szDriverName   : BurnDrvGetText(DRV_NAME);
	INT32 nLoop = 0, nError = 0, nFind = 0;

	while (!feof(fp)) {
		if (_fgetts(s, sizeof(s), fp) != NULL) {
			p = s;

			if (p[0] == _T('[')) {
				if (0 == nLoop) {
					nError++;
					FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS: %s\n\n"), pszDatFile);
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_CONTENT), pszDatFile);
				}
				break;
			}

#define DELIM_TOKENS_NAME _T(" \t\r\n")
#define DELIM_TOKENS      _T(" \t\r\n()")

			rom_name = _strqtoken(p, DELIM_TOKENS_NAME);
			if (!rom_name)
				continue;
			if (*rom_name == _T('#'))
				continue;

			ips_name = _strqtoken(NULL, DELIM_TOKENS_NAME);
			if (!ips_name)
				continue;

#undef DELIM_TOKENS_NAME
#undef DELIM_TOKENS

			char* has_ext = stristr_int(_TtoA(ips_name), ".ips");
			TCHAR ips_path[MAX_PATH] = { 0 };
			_stprintf(ips_path, _T("%s%s"), ips_name, (has_ext) ? _T("") : IPS_EXT);

			if (!FileExists(ips_path)) {
				_stprintf(ips_path, _T(""));

				if ((_T('\\') == ips_name[0]) || (_T('/') == ips_name[0])) {
					_stprintf(ips_path, _T("%s%s%s"), pszAppRomPaths, ips_name + 1, (has_ext) ? _T("") : IPS_EXT);
				} else {
					_stprintf(ips_path, _T("%s%s/%s%s"), pszAppRomPaths, pszDriverName, ips_name, (has_ext) ? _T("") : IPS_EXT);
				}
				if (!FileExists(ips_path)) {
					nError++;
					if (1 == nError) {
						FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS: %s\n\n"), pszDatFile);
					}
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), ips_path);
				} else {
					nFind++;
				}
			} else {
				nFind++;
			}
		}
		nLoop++;
	}
	fclose(fp);

	if (nError > 0) {
		FBAPopupDisplay(PUF_TYPE_ERROR);
	}

	return (nFind > 0) ? 0 : -3;
}

static INT32 IpsDatPathGetInfo(const TCHAR* pszSelDat, TCHAR** pszDrvName, TCHAR** pszIpsPath)
{
	*pszDrvName = *pszIpsPath = NULL;

	if ((NULL == pszSelDat) || !FileExists(pszSelDat)) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS %s:\n\n"), pszSelDat);
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelDat);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return -2;
	}

	const TCHAR* pszExt = _tcsrchr(pszSelDat, _T('.'));
	if (NULL == pszExt || (0 != _tcsicmp(_T(".dat"), pszExt))) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS %s:\n\n"), pszSelDat);
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXTENSION), pszSelDat, _T(".dat"));
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return -5;
	}

	const TCHAR* p = pszSelDat + _tcslen(pszSelDat), * drv_start = NULL, * drv_end = NULL, * dir_end = NULL;
	INT32 nCount = 0;
	while (p > pszSelDat) {
		if ((_T('/') == *p) || (_T('\\') == *p)) {
			TCHAR c = *(p - 1);
			if ((_T('/') == c) ||
				(_T('\\') == c)) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS %s:\n\n"), pszSelDat);
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_EXIST), pszSelDat);
				FBAPopupDisplay(PUF_TYPE_ERROR);
				return -2;
			}

			nCount++;
			if (1 == nCount) {
				drv_end = p;
			}
			if (2 == nCount) {
				dir_end = drv_start = p + 1;
			}
		}
		p--;
	}

	TCHAR szDrvName[64] = { 0 }, szIpsPath[MAX_PATH] = { 0 };
	switch (nCount) {
		case 0:
			FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS %s:\n\n"), pszSelDat);
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_DRIVER_NOT_EXIST), pszSelDat);
			FBAPopupDisplay(PUF_TYPE_ERROR);
			return -4;
		case 1:
			drv_start = dir_end = p;
			_tcscpy(szIpsPath, _T(""));
			break;
		default:
			_tcsncpy(szIpsPath, pszSelDat, dir_end - pszSelDat);
			break;
	}

	const UINT32 nDrvLen = drv_end - drv_start;
	if (0 == nDrvLen || nDrvLen >= sizeof(szDrvName) / sizeof(TCHAR)) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS %s:\n\n"), pszSelDat);
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_DRIVER_NOT_EXIST), pszSelDat);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return -4;
	}

	_tcsncpy(szDrvName, drv_start, nDrvLen);

	const INT32 nDrvIdx = BurnDrvGetIndex(_TtoA(szDrvName));
	if (nDrvIdx < 0) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("IPS %s:\n\n"), pszSelDat);
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_DRIVER_NOT_EXIST), pszSelDat);
		FBAPopupDisplay(PUF_TYPE_ERROR);
		return -4;
	}

	*pszDrvName = _tcsdup(szDrvName);
	*pszIpsPath = _tcsdup(szIpsPath);

	return nDrvIdx;
}

INT32 IpsGetDrvForQuickOpen(const TCHAR* pszSelDat)
{
	TCHAR* pszDrv, * pszPath;
	const INT32 nDrvIdx = IpsDatPathGetInfo(pszSelDat, &pszDrv, &pszPath);
	if (nDrvIdx < 0)
		return nDrvIdx;

	_tcscpy(szDriverName,   pszDrv);  free(pszDrv);
	_tcscpy(szAppQuickPath, pszPath); free(pszPath);

	INT32 nVerify = IpsVerifyDat(pszSelDat);
	if (0 != nVerify) {
		memset(szDriverName, 0, sizeof(szDriverName));
		return nVerify;
	}

	_tcscpy(szIpsActivePatches[0], pszSelDat);

	for (INT32 i = 1; i < MAX_ACTIVE_PATCHES; i++) {
		_stprintf(szIpsActivePatches[i], _T(""));
	}

	return nDrvIdx;
}
