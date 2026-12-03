#include "burner.h"
#include "burn_hdd.h"

#include <dirent.h>
#include <errno.h>
#include <unistd.h>

static bool BzipHDDPresent()
{
	for (INT32 i = 0; i < 0x100; i++) {
		char* szName = NULL;
		struct BurnHDDInfo hdi;
		memset(&hdi, 0, sizeof(hdi));
		if (BurnDrvGetHDDInfo(&hdi, i) || BurnDrvGetHDDName(&szName, i, 0) || szName == NULL) break;
		if (hdi.nFlags & BRF_OPT) continue;

		TCHAR szPath[MAX_PATH];
		if (BurnHDDGetPath(i, _T(".chd"), szPath) && BurnHDDGetPath(i, _T(".img"), szPath)) return false;
	}

	return true;
}

INT32 nBzipError = 0;												// non-zero if there is a problem with the opened romset

static TCHAR* szBzipName[BZIP_MAX] = { NULL, };					// Zip files to search through
struct SubDirsZip { TCHAR** pszZipName; UINT32 nCount; };
static struct SubDirsZip _SubDirsZip;

#define SEARCHSUBDIRS	(1 << 26)

static const TCHAR* BzipZipName(INT32 nZip)
{
	if (nZip < 0) return NULL;
	return (nZip < BZIP_MAX) ? szBzipName[nZip] : ((UINT32)(nZip - BZIP_MAX) < _SubDirsZip.nCount ? _SubDirsZip.pszZipName[nZip - BZIP_MAX] : NULL);
}

struct RomFind { INT32 nState; INT32 nZip; INT32 nPos; };				// State is non-zero if found. 1 = found totally okay.
static struct RomFind* RomFind = NULL;
static INT32 nRomCount = 0; static INT32 nTotalSize = 0;
static struct ZipEntry* List = NULL; static INT32 nListCount = 0;	// List of entries for current zip file
static INT32 nCurrentZip = -1;									// Zip which is currently open


struct ScanHashSlot { TCHAR* pszKey; UINT32 nHash; struct ZipEntry* pList; INT32 nCount; };
struct ScanHash     { struct ScanHashSlot* pSlots; UINT32 nSize; UINT32 nUsed; };

static struct ScanHash ScanDirs     = { NULL, 0, 0 };
static struct ScanHash ScanArchives = { NULL, 0, 0 };
static struct ScanHash ScanLists    = { NULL, 0, 0 };
static bool  bScanActive      = false;
static INT32 nScanListEntries = 0;
#define SCAN_LIST_CACHE_MAX_ENTRIES	(4 * 1024 * 1024)
static bool  bListBorrowed    = false;

static void ScanLower(TCHAR* psz, size_t nLen)
{
	for (size_t i = 0; i < nLen; i++) {
		psz[i] = (TCHAR)tolower((unsigned char)psz[i]);
	}
}

static bool ScanKey(const TCHAR* psz, TCHAR* szOut)
{
	size_t nLen = _tcslen(psz);
	if (nLen >= MAX_PATH) return false;
	memcpy(szOut, psz, (nLen + 1) * sizeof(TCHAR));
	ScanLower(szOut, nLen);
	return true;
}

static UINT32 ScanHashString(const TCHAR* psz)
{
	UINT32 h = 2166136261u;
	while (*psz) { h ^= (UINT32)(unsigned char)*psz++; h *= 16777619u; }
	return h;
}

static void ScanFreeList(struct ZipEntry* pList, INT32 nCount)
{
	if (pList == NULL) return;
	for (INT32 i = 0; i < nCount; i++) {
		if (pList[i].szName) free(pList[i].szName);
	}
	free(pList);
}

static struct ScanHashSlot* ScanHashFind(struct ScanHash* pHash, const TCHAR* pszKey)
{
	if (pHash->nSize == 0) return NULL;

	UINT32 nHash = ScanHashString(pszKey);
	UINT32 nMask = pHash->nSize - 1;

	for (UINT32 i = nHash & nMask; pHash->pSlots[i].pszKey; i = (i + 1) & nMask) {
		if (pHash->pSlots[i].nHash == nHash && _tcscmp(pHash->pSlots[i].pszKey, pszKey) == 0) {
			return &pHash->pSlots[i];
		}
	}
	return NULL;
}

static bool ScanHashGrow(struct ScanHash* pHash)
{
	UINT32 nNewSize = pHash->nSize ? pHash->nSize * 2 : 1024;
	struct ScanHashSlot* pNew = (struct ScanHashSlot*)calloc(nNewSize, sizeof(struct ScanHashSlot));
	if (pNew == NULL) return false;

	for (UINT32 i = 0; i < pHash->nSize; i++) {
		if (pHash->pSlots[i].pszKey == NULL) continue;
		UINT32 j = pHash->pSlots[i].nHash & (nNewSize - 1);
		while (pNew[j].pszKey) j = (j + 1) & (nNewSize - 1);
		pNew[j] = pHash->pSlots[i];
	}

	free(pHash->pSlots);
	pHash->pSlots = pNew;
	pHash->nSize  = nNewSize;
	return true;
}

static struct ScanHashSlot* ScanHashInsert(struct ScanHash* pHash, const TCHAR* pszKey)
{
	struct ScanHashSlot* pSlot = ScanHashFind(pHash, pszKey);
	if (pSlot) return pSlot;

	if ((pHash->nUsed + 1) * 2 > pHash->nSize && !ScanHashGrow(pHash)) return NULL;

	TCHAR* pszCopy = (TCHAR*)malloc((_tcslen(pszKey) + 1) * sizeof(TCHAR));
	if (pszCopy == NULL) return NULL;
	_tcscpy(pszCopy, pszKey);

	UINT32 nHash = ScanHashString(pszKey);
	UINT32 nMask = pHash->nSize - 1;
	UINT32 i = nHash & nMask;
	while (pHash->pSlots[i].pszKey) i = (i + 1) & nMask;

	pSlot = &pHash->pSlots[i];
	pSlot->pszKey = pszCopy;
	pSlot->nHash  = nHash;
	pSlot->pList  = NULL;
	pSlot->nCount = 0;
	pHash->nUsed++;

	return pSlot;
}

static void ScanHashFree(struct ScanHash* pHash)
{
	for (UINT32 i = 0; i < pHash->nSize; i++) {
		if (pHash->pSlots[i].pszKey) free(pHash->pSlots[i].pszKey);
		ScanFreeList(pHash->pSlots[i].pList, pHash->pSlots[i].nCount);
	}
	free(pHash->pSlots);
	pHash->pSlots = NULL;
	pHash->nSize  = 0;
	pHash->nUsed  = 0;
}

static bool ScanHasExt(const TCHAR* pszName, const TCHAR* pszExt)
{
	size_t nName = _tcslen(pszName), nExt = _tcslen(pszExt);
	return nName > nExt && _tcsicmp(pszName + nName - nExt, pszExt) == 0;
}

static void ScanIndexDir(const TCHAR* pszDir)
{
	TCHAR szDir[MAX_PATH], szKey[MAX_PATH];

	if (pszDir == NULL) return;

	size_t nLen = _tcslen(pszDir);
	if (nLen && pszDir[nLen - 1] != _T('/')) return;
	if (nLen + 2 > MAX_PATH) return;

	ScanKey(pszDir, szDir);
	if (ScanHashFind(&ScanDirs, szDir)) return;

	DIR* pDir = opendir(nLen ? pszDir : _T("."));
	if (pDir == NULL) {
		if (errno == ENOENT || errno == ENOTDIR) {
			ScanHashInsert(&ScanDirs, szDir);
		}
		return;
	}

	bool bComplete = true;

	struct dirent* pEntry;
	while ((pEntry = readdir(pDir)) != NULL) {
		const TCHAR* pszName = pEntry->d_name;
		bool bZip = ScanHasExt(pszName, _T(".zip"));
#ifdef INCLUDE_7Z_SUPPORT
		bool b7z  = !bZip && ScanHasExt(pszName, _T(".7z"));
#else
		bool b7z  = false;
#endif
		if (!bZip && !b7z) continue;

		size_t nName = _tcslen(pszName) - (bZip ? 4 : 3);
		if (nLen + nName >= MAX_PATH) continue;

		memcpy(szKey, szDir, nLen * sizeof(TCHAR));
		memcpy(szKey + nLen, pszName, nName * sizeof(TCHAR));
		szKey[nLen + nName] = _T('\0');
		ScanLower(szKey + nLen, nName);

		if (ScanHashInsert(&ScanArchives, szKey) == NULL) bComplete = false;
	}

	closedir(pDir);

	if (bComplete) {
		ScanHashInsert(&ScanDirs, szDir);
	}
}

static INT32 ScanIndexLookup(const TCHAR* szName)
{
	TCHAR szKey[MAX_PATH], szDir[MAX_PATH];

	if (!bScanActive) return -1;
	if (!ScanKey(szName, szKey)) return -1;

	const TCHAR* pSlash = _tcsrchr(szKey, _T('/'));
	size_t nDir = pSlash ? (size_t)(pSlash - szKey) + 1 : 0;

	memcpy(szDir, szKey, nDir * sizeof(TCHAR));
	szDir[nDir] = _T('\0');

	if (ScanHashFind(&ScanDirs, szDir) == NULL) return -1;

	return ScanHashFind(&ScanArchives, szKey) ? 1 : 0;
}

void BzipScanBegin()
{
	BzipScanEnd();

	for (INT32 d = 0; d < DIRS_MAX; d++) {
		ScanIndexDir(szAppRomPaths[d]);

		if (nLoadMenuShowY & SEARCHSUBDIRS) {
			for (UINT32 n = 0; n < _SubDirInfo[d].nCount; n++) {
				ScanIndexDir(_SubDirInfo[d].SubDirs[n]);
			}
		}
	}
	if (nQuickOpen > 0) {
		ScanIndexDir(szAppQuickPath);
	}

	bScanActive = true;
}

void BzipScanEnd()
{
	if (bListBorrowed) {
		List = NULL;
		nListCount = 0;
		bListBorrowed = false;
	}

	bScanActive = false;

	ScanHashFree(&ScanLists);
	ScanHashFree(&ScanArchives);
	ScanHashFree(&ScanDirs);
	nScanListEntries = 0;
}


static void BzipListFree()
{
	if (bListBorrowed) {
		List = NULL;
		nListCount = 0;
		bListBorrowed = false;
		return;
	}

	if (List) {
		for (INT32 i = 0; i < nListCount; i++) {
			if (List[i].szName) {
				free(List[i].szName);
				List[i].szName = NULL;
			}
		}
		free(List);
		List = NULL;
	}

	nListCount = 0;
}

static char* GetFilenameA(char* szFull)
{
	if (!szFull) {
		bprintf(0, _T("GetFilenameA(): passed NULL parameter.\n"));
		return szFull;
	}
	INT32 nLen = strlen(szFull);

	if (nLen <= 0) {
		return szFull;
	}
	for (INT32 i = nLen - 1; i >= 0; i--) {
		if (szFull[i] == '\\' || szFull[i] == '/') {
			return szFull + i + 1;
		}
	}

	return szFull;
}

static TCHAR* GetFilenameW(TCHAR* szFull)
{
	return GetFilenameA(szFull);
}

static INT32 FileExists(TCHAR *szName)
{
	return access(szName, F_OK) == 0;
}

static void SubDirsListFree()
{
	if (NULL != _SubDirsZip.pszZipName) {
		for (UINT32 i = 0; i < _SubDirsZip.nCount; i++) {
			if (NULL != _SubDirsZip.pszZipName[i]) {
				free(_SubDirsZip.pszZipName[i]);
				_SubDirsZip.pszZipName[i] = NULL;
			}
		}
		free(_SubDirsZip.pszZipName);
		_SubDirsZip.pszZipName = NULL;
	}
	_SubDirsZip.nCount = 0;
}

static INT32 RomArchiveExists(TCHAR *szName)
{
	TCHAR szFileName[MAX_PATH];
	INT32 ret = 0;

	if (szName == NULL || szName[0] == _T('\0')) return 0;

	ret = ScanIndexLookup(szName);
	if (ret >= 0) return ret;
	ret = 0;

	_stprintf(szFileName, _T("%s.zip"), szName);
	ret = FileExists(szFileName);

	if (ret) return ret;

#ifdef INCLUDE_7Z_SUPPORT
	_stprintf(szFileName, _T("%s.7z"), szName);
	ret = FileExists(szFileName);
#endif

	return ret;
}

static INT32 FindRomByName(TCHAR* szName)
{
	struct ZipEntry* pl;
	INT32 i;

	// Find the rom named szName in the List
	for (i = 0, pl = List; i < nListCount; i++, pl++) {
		TCHAR szCurrentName[MAX_PATH];
		if (pl->szName) {
			if (_tcsicmp(szName, GetFilenameW(ANSIToTCHAR(pl->szName, szCurrentName, MAX_PATH))) == 0) {
				return i;
			}
		}
	}
	return -1;													// couldn't find the rom
}

static INT32 FindRomByCrc(UINT32 nCrc)
{
	struct ZipEntry* pl;
	INT32 i;

	// Find the rom named szName in the List
	for (i = 0, pl = List; i< nListCount; i++, pl++)	{
		if (nCrc == pl->nCrc) {
			return i;
		}
	}

	return -1;													// couldn't find the rom
}

// Find rom number i from the pBzipDriver game
static INT32 FindRom(INT32 i)
{
	struct BurnRomInfo ri;
	INT32 nRet;

	memset(&ri, 0, sizeof(ri));

	nRet = BurnDrvGetRomInfo(&ri, i);
	if (nRet != 0) {											// Failure: no such rom
		return -2;
	}

	if (ri.nCrc) {												// Search by crc first
		nRet = FindRomByCrc(ri.nCrc);
		if (nRet >= 0) {
			return nRet;
		}
	}

	for (INT32 nAka = 0; nAka < 0x10000; nAka++) {				// Failing that, search for possible names
		char *szPossibleName = NULL;

		nRet = BurnDrvGetRomName(&szPossibleName, i, nAka);
		if (nRet) {												// No more rom names
			break;
		}
		nRet = FindRomByName(ANSIToTCHAR(szPossibleName, NULL, 0));
		if (nRet >= 0) {
			return nRet;
		}
	}

	return -1;													// Couldn't find the rom
}

static INT32 RomDescribe(struct BurnRomInfo* pri)
{
	if (nBzipError == 0) {
		nBzipError |= 0x8000;

		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_INVALID));
	}

	FBAPopupAddText(PUF_TEXT_DEFAULT, _T(" ") _T(SEPERATOR_1));
	if (pri->nType & BRF_ESS) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DET_ESS));
	}
	if (pri->nType & BRF_BIOS) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DET_BIOS));
	}
	if (pri->nType & BRF_PRG) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DET_PRG));
	}
	if (pri->nType & BRF_GRA) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DET_GRA));
	}
	if (pri->nType & BRF_SND) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DET_SND));
	}
	FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DET_ROM));

	return 0;
}

static INT32 CheckRomsBoot()
{
	INT32 nRet = 0;

	for (INT32 i = 0; i < nRomCount; i++) {
		struct BurnRomInfo ri;
		INT32 nState;

		memset(&ri, 0, sizeof(ri));
		BurnDrvGetRomInfo(&ri, i);			// Find information about the wanted rom
		nState = RomFind[i].nState;			// Get the state of the rom in the zip file

		if (nState != 1 && ri.nType && ri.nCrc) {
			if (!(ri.nType & BRF_OPT) && !(ri.nType & BRF_NODUMP)) {
				return 1;
			}
			nRet = 2;
		}
	}

	return nRet;
}

static INT32 GetBZipError(INT32 nState)
{
	switch (nState) {
		case 1:								// OK
			return 0x0000;
		case 0:								// Not present
			return 0x0001;
		case 3:								// Incomplete
			return 0x0001;
		default:							// CRC wrong or too large
			return 0x0100;
	}

	return 0x0100;
}

// Check the roms to see if they code, graphics etc are complete
static INT32 CheckRoms()
{
	for (INT32 i = 0; i < nRomCount; i++) {
		struct BurnRomInfo ri;

		memset(&ri, 0, sizeof(ri));
		BurnDrvGetRomInfo(&ri, i);							// Find information about the wanted rom
		if (  (ri.nType & BRF_OPT) == 0 && (ri.nType & BRF_NODUMP) == 0) {
			INT32 nState = RomFind[i].nState;				// Get the state of the rom in the zip file
			INT32 nError = GetBZipError(nState);

			if (nState == 0 && ri.nType) {					// (A type of 0 means empty slot - no rom)
				char* szName = (char*)"Unknown";
				RomDescribe(&ri);
				BurnDrvGetRomName(&szName, i, 0);
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_NOTFOUND), szName);
			}

			if (nError == 0) {
				nBzipError |= 0x2000;
			}

			if (ri.nType & BRF_ESS) {						// essential rom - without it the game may not run at all
				nBzipError |= nError << 0;
			}
			if (ri.nType & BRF_PRG) {
				nBzipError |= nError << 1;
			}
			if (ri.nType & BRF_GRA) {						// rom which contains graphics information
				nBzipError |= nError << 2;
			}
			if (ri.nType & BRF_SND) {						// rom which contains sound information
				nBzipError |= nError << 3;
			}
		}
	}

	if (nBzipError & 0x0F0F) {
		nBzipError |= 0x4000;
	}

	return 0;
}


static INT32 __cdecl BzipBurnLoadRom(UINT8* Dest, INT32* pnWrote, INT32 i)
{
	struct BurnRomInfo ri;
	INT32 nWantZip = 0;
	TCHAR szText[128];
	const size_t nTextSize = sizeof(szText) / sizeof(szText[0]);	// guard against buffer overflow with long rom names
	char* pszRomName = NULL;
	char szUnknownName[100];
	INT32 nRet = 0;

	if (i < 0 || i >= nRomCount) {
		return 1;
	}

	ri.nLen = 0;
	BurnDrvGetRomInfo(&ri, i);								// Get info

	// show what we're doing
	BurnDrvGetRomName(&pszRomName, i, 0);
	if (pszRomName == NULL) {
		snprintf(szUnknownName, sizeof(szUnknownName), "%s", TCHARToANSI(FBALoadStringEx(hAppInst, IDS_ERR_UNKNOWN, true), NULL, 0));
		pszRomName = szUnknownName;
	}

	TCHAR szTempLoading[100];
	_stprintf(szTempLoading, _T("%s"), FBALoadStringEx(hAppInst, IDS_PROGRESS_LOADING_ONLY, true));
	_stprintf(szText, _T("%s"), szTempLoading);

	if (ri.nType & (BRF_PRG | BRF_GRA | BRF_SND | BRF_BIOS)) {
		if (ri.nType & BRF_BIOS) {
			_sntprintf(szText + _tcslen(szText), nTextSize - _tcslen(szText) - 1, _T(" %s"), FBALoadStringEx(hAppInst, IDS_ERR_LOAD_DET_BIOS, true));
			szText[nTextSize - 1] = _T('\0');
		}
		if (ri.nType & BRF_PRG) {
			_sntprintf(szText + _tcslen(szText), nTextSize - _tcslen(szText) - 1, _T(" %s"), FBALoadStringEx(hAppInst, IDS_ERR_LOAD_DET_PRG, true));
			szText[nTextSize - 1] = _T('\0');
		}
		if (ri.nType & BRF_GRA) {
			_sntprintf(szText + _tcslen(szText), nTextSize - _tcslen(szText) - 1, _T(" %s"), FBALoadStringEx(hAppInst, IDS_ERR_LOAD_DET_GRA, true));
			szText[nTextSize - 1] = _T('\0');
		}
		if (ri.nType & BRF_SND) {
			_sntprintf(szText + _tcslen(szText), nTextSize - _tcslen(szText) - 1, _T(" %s"), FBALoadStringEx(hAppInst, IDS_ERR_LOAD_DET_SND, true));
			szText[nTextSize - 1] = _T('\0');
		}
		_sntprintf(szText + _tcslen(szText), nTextSize - _tcslen(szText) - 1, _T("(%s)..."), pszRomName);
		szText[nTextSize - 1] = _T('\0');
	} else {
		_sntprintf(szText + _tcslen(szText), nTextSize - _tcslen(szText) - 1, _T(" %s..."), pszRomName);
		szText[nTextSize - 1] = _T('\0');
	}
	ProgressUpdateBurner(ri.nLen ? 1.0 / ((double)nTotalSize / ri.nLen) : 0, szText, 0);

	if (RomFind[i].nState == 0) {							// Rom not found in zip at all

		if (nCurrentZip != -1) {
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DISK), pszRomName, GetFilenameW((TCHAR*)BzipZipName(nCurrentZip)));
			FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n\n"));
		}

		return 1;
	}

	nWantZip = RomFind[i].nZip;								// Which zip file it is in
	if (nCurrentZip != nWantZip) {							// If we haven't got the right zip file currently open
		ZipClose();
		nCurrentZip = -1;

		if (ZipOpen(TCHARToANSI(BzipZipName(nWantZip), NULL, 0))) {
			return 1;
		}
		nCurrentZip = nWantZip;
	}

	// Read in file and return how many bytes we read
	if (ZipLoadFile(Dest, ri.nLen, pnWrote, RomFind[i].nPos)) {

		// Error loading from the zip file
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(nRet == 2 ? IDS_ERR_LOAD_DISK_CRC : IDS_ERR_LOAD_DISK), pszRomName, GetFilenameW((TCHAR*)BzipZipName(nCurrentZip)));
		FBAPopupDisplay(PUF_TYPE_WARNING);

		return 1;
	}

	return 0;
}


INT32 BzipStatus()
{
	if (!(nBzipError & 0x0F0F)) {
		return BZIP_STATUS_OK;
	}
	if (nBzipError & 1) {
		return BZIP_STATUS_ERROR;
	}

	return BZIP_STATUS_BADDATA;
}

INT32 ArchiveNameFindDrv(const TCHAR* pszSelArc)
{
	const UINT32 nOldDrvSel = nBurnDrvActive, nArcNameLen = _tcslen(szAppQuickPath);
	const TCHAR* p = pszSelArc + nArcNameLen, * pszExt = _tcsrchr((TCHAR*)pszSelArc, _T('.'));
	INT32 nDrvIdx = -1;

	if (NULL == pszExt || pszExt < p || (pszExt - p) >= 64) {
		return -1;
	}

	TCHAR szArcName[64] = { 0 }, szArcNoExt[MAX_PATH] = { 0 };
	_tcsncpy(szArcName,  p,         pszExt - p);
	_tcsncpy(szArcNoExt, pszSelArc, pszExt - pszSelArc);

	for (UINT32 i = 0; (i < nBurnDrvCount) && (nDrvIdx < 0); i++) {
		nBurnDrvActive = i;
		const UINT32 nFlag = BurnDrvGetFlags();

		if (nFlag & BDF_BOARDROM)
			continue;

		for (int z = 0; z < BZIP_MAX; z++) {
			char* szName = NULL;
			if (BurnDrvGetZipName(&szName, z))
				break;

			if (0 != _tcsicmp(szArcName, szName))
				continue;

			if (nFlag & BDF_CLONE) {
				const TCHAR* pszParent = BurnDrvGetText(DRV_PARENT);
				if ((NULL != pszParent) && (0 == _tcsicmp(szArcName, pszParent)))
					continue;
			}

			if (0 != ZipOpen(szArcNoExt))
				continue;	// Make sure nothing is open

			ZipGetList(&List, &nListCount);
			for (INT32 y = 0; 0 == BurnDrvGetRomInfo(NULL, y); y++) {
				if (FindRom(y) >= 0) {
					nDrvIdx = i;
					z = BZIP_MAX;
					break;
				}
			}
			BzipListFree();
			ZipClose();
		}
	}

	nBurnDrvActive = nOldDrvSel;

	if (nDrvIdx < 0) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("Zip / 7z:\n\n"));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_FILE_CONTENT), pszSelArc);
		FBAPopupDisplay(PUF_TYPE_ERROR);
	}

	return nDrvIdx;
}

INT32 BzipOpen(bool bootApp)
{
	INT32 nMemLen;														// Zip name number

	nTotalSize = 0;
	nBzipError = 0;

	BzipClose();														// Make sure nothing is open

	// Count the number of roms needed
	for (nRomCount = 0; ; nRomCount++) {
		if (BurnDrvGetRomInfo(NULL, nRomCount)) {
			break;
		}
	}
	if (nRomCount <= 0) {
		return 1;
	}

	// Create an array for holding lookups for each rom -> zip entries
	nMemLen = nRomCount * sizeof(struct RomFind);
	RomFind = (struct RomFind*)malloc(nMemLen);
	if (RomFind == NULL) {
		return 1;
	}
	memset(RomFind, 0, nMemLen);

	for (INT32 y = 0; y < BZIP_MAX; y++) {
		if (szBzipName[y]) {
			free(szBzipName[y]);
			szBzipName[y] = NULL;
		}
	}

	SubDirsListFree();
	SubDirThreadExit();

	const char* pszDrvName = (NULL != pDataRomDesc) ? pRDI->szDrvName : NULL;
	const INT32 nAppRomPaths = (nQuickOpen > 0) ? DIRS_MAX + 1 : DIRS_MAX;

	for (INT32 y = 0, z = 0; y < BZIP_MAX && z < BZIP_MAX; y++) {
		char* szName = NULL;
		bool bFound = false;

		if (BurnDrvGetZipName(&szName, y)) {
			break;
		}

		for (INT32 d = 0; d < nAppRomPaths; d++) {
			TCHAR szFullName[MAX_PATH] = { 0 }, szDrvName[MAX_PATH] = { 0 };
			const TCHAR* pszAppRomPaths = (d < DIRS_MAX) ? szAppRomPaths[d] : szAppQuickPath;

			if ((nLoadMenuShowY & SEARCHSUBDIRS) && d < DIRS_MAX) {
				for (UINT32 nCount = 0; nCount < _SubDirInfo[d].nCount; nCount++) {
					if ((_tcslen(_SubDirInfo[d].SubDirs[nCount]) + strlen(szName)) > (MAX_PATH - 5))
						continue;
					_stprintf(szFullName, _T("%s%s"), _SubDirInfo[d].SubDirs[nCount], szName);
					if (NULL != pszDrvName) {
						_stprintf(szDrvName, _T("%s%s"), _SubDirInfo[d].SubDirs[nCount], pszDrvName);
					}

					if (RomArchiveExists(szFullName)) {
						bFound = true;

						TCHAR** newArray = (TCHAR**)realloc(_SubDirsZip.pszZipName, (_SubDirsZip.nCount + 1) * sizeof(TCHAR*));
						_SubDirsZip.pszZipName = newArray;

						_SubDirsZip.pszZipName[_SubDirsZip.nCount] = (TCHAR*)malloc(MAX_PATH * sizeof(TCHAR));
						_tcscpy(_SubDirsZip.pszZipName[_SubDirsZip.nCount], szFullName);

						if (!bootApp) {
							FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_FOUND), szName, _SubDirsZip.pszZipName[_SubDirsZip.nCount]);
						}

						_SubDirsZip.nCount++;
					}
					if (NULL != pszDrvName && RomArchiveExists(szDrvName)) {
						bFound = true;

						TCHAR** newArray = (TCHAR**)realloc(_SubDirsZip.pszZipName, (_SubDirsZip.nCount + 1) * sizeof(TCHAR*));
						_SubDirsZip.pszZipName = newArray;

						_SubDirsZip.pszZipName[_SubDirsZip.nCount] = (TCHAR*)malloc(MAX_PATH * sizeof(TCHAR));
						_tcscpy(_SubDirsZip.pszZipName[_SubDirsZip.nCount], szDrvName);

						if (!bootApp) {
							FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_FOUND), szName, _SubDirsZip.pszZipName[_SubDirsZip.nCount]);
						}

						_SubDirsZip.nCount++;
					}
				}
				memset(szDrvName, 0, sizeof(szDrvName));
			}

			_stprintf(szFullName, _T("%s%s"), pszAppRomPaths, szName);
			if (NULL != pszDrvName) {
				_stprintf(szDrvName, _T("%s%s"), pszAppRomPaths, pszDrvName);
			}

			if (RomArchiveExists(szFullName)) {
				bFound = true;

				szBzipName[z] = (TCHAR*)malloc(MAX_PATH * sizeof(TCHAR));
				_tcscpy(szBzipName[z], szFullName);

				if (!bootApp) {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_FOUND), szName, szBzipName[z]);
				}

				z++;
				if (z >= BZIP_MAX) break;
			}
			if (RomArchiveExists(szDrvName)) {
				bFound = true;

				szBzipName[z] = (TCHAR*)malloc(MAX_PATH * sizeof(TCHAR));
				_tcscpy(szBzipName[z], szDrvName);

				if (!bootApp) {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_FOUND), szName, szBzipName[z]);
				}

				z++;
				if (z >= BZIP_MAX) break;
			}
		}

		if (!bootApp && !bFound) {
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_NOTFOUND), szName);
		}
	}

	if (!bootApp) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n"));
	}

	const INT32 nAllCount = (nLoadMenuShowY & SEARCHSUBDIRS) ? BZIP_MAX + _SubDirsZip.nCount : BZIP_MAX;

	for (INT32 z = 0; z < nAllCount; z++) {
		const TCHAR* pszBzipName = BzipZipName(z);

		if (pszBzipName == NULL) {
			continue;
		}

		bool bHaveList = false;

		if (bScanActive) {
			TCHAR szKey[MAX_PATH];
			bool bKey = ScanKey(pszBzipName, szKey);
			struct ScanHashSlot* pSlot = bKey ? ScanHashFind(&ScanLists, szKey) : NULL;

			if (pSlot == NULL) {
				struct ZipEntry* pNew = NULL; INT32 nNew = 0;
				if (ZipOpen(TCHARToANSI(pszBzipName, NULL, 0)) == 0) {
					if (ZipGetList(&pNew, &nNew) != 0) { pNew = NULL; nNew = 0; }
				}
				ZipClose();

				if (bKey && nScanListEntries + nNew <= SCAN_LIST_CACHE_MAX_ENTRIES && (pSlot = ScanHashInsert(&ScanLists, szKey)) != NULL) {
					pSlot->pList  = pNew;
					pSlot->nCount = nNew;
					nScanListEntries += nNew;
				} else if (pNew) {
					List = pNew; nListCount = nNew;
					bHaveList = true;
				}
			}
			if (!bHaveList && pSlot && pSlot->pList) {
				List = pSlot->pList; nListCount = pSlot->nCount;
				bListBorrowed = true;
				bHaveList = true;
			}
		} else if (ZipOpen(TCHARToANSI(pszBzipName, NULL, 0)) == 0) {	// Open the rom zip file
			ZipGetList(&List, &nListCount);								// Get the list of entries
			bHaveList = true;
		}

		if (bHaveList) {
			nCurrentZip = z;

			for (INT32 i = 0; i < nRomCount; i++) {
				struct BurnRomInfo ri;
				INT32 nFind;

				if (RomFind[i].nState == 1) {							// Already found this and it's okay
					continue;
				}

				memset(&ri, 0, sizeof(ri));

				nFind = FindRom(i);

				if (nFind < 0) {										// Couldn't find this rom at all
					continue;
				}

				RomFind[i].nZip = z;									// Remember which zip file it is in
				RomFind[i].nPos = nFind;
				RomFind[i].nState = 1;									// Set to found okay

				BurnDrvGetRomInfo(&ri, i);								// Get info about the rom

				if ((ri.nType & BRF_OPT) == 0 && (ri.nType & BRF_NODUMP) == 0)	{
					nTotalSize += ri.nLen;
				}

				if (List[nFind].nLen == ri.nLen) {
					if (ri.nCrc) {										// If we know the CRC
						if (List[nFind].nCrc != ri.nCrc) {				// Length okay, but CRC wrong
							RomFind[i].nState = 2;
						}
					}
				} else {
					if (List[nFind].nLen < ri.nLen) {
						RomFind[i].nState = 3;							// Too small
					} else {
						RomFind[i].nState = 4;							// Too big
					}
				}

				if (!bootApp) {
					if (RomFind[i].nState != 1) {
						RomDescribe(&ri);

						if (RomFind[i].nState == 2) {
							FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_CRC), GetFilenameA(List[nFind].szName), List[nFind].nCrc, ri.nCrc);
						}
						if (RomFind[i].nState == 3) {
							FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_SMALL), GetFilenameA(List[nFind].szName), List[nFind].nLen >> 10, ri.nLen >> 10);
						}
						if (RomFind[i].nState == 4) {
							FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_LARGE), GetFilenameA(List[nFind].szName), List[nFind].nLen >> 10, ri.nLen >> 10);
						}
					}
				}
			}

			BzipListFree();
		}

		ZipClose();														// Close the last zip file if open
		nCurrentZip = -1;
	}

	if (!bootApp) {
		CheckRoms();

		if (nBzipError & 0x2000) {
			if (!(nBzipError & 0x0F0F)) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_OK));
			} else {
				FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n"));
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_PROBLEM));
			}

			if (nBzipError & 0x0101) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n ") _T(SEPERATOR_1));
				if (nBzipError & 0x0001) {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_ESS_MISS));
				} else {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_ESS_BAD));
				}
			}
			if (nBzipError & 0x0202) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n ") _T(SEPERATOR_1));
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DET_PRG));
				if (nBzipError & 0x0002) {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DATA_MISS));
				} else {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DATA_BAD));
				}
			}
			if (nBzipError & 0x0404) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n ") _T(SEPERATOR_1));
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DET_GRA));
				if (nBzipError & 0x0004) {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DATA_MISS));
				} else {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DATA_BAD));
				}
			}
			if (nBzipError & 0x0808) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n ") _T(SEPERATOR_1));
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DET_SND));
				if (nBzipError & 0x0008) {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DATA_MISS));
				} else {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DATA_BAD));
				}
			}

			if ((nBzipError & 0x0F0F) == 0) {
				if (nBzipError & 0x0010) {
					FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n ") _T(SEPERATOR_1));
					if (nBzipError & 0x1000) {
						FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DATA_MISS));
					} else {
						FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_DATA_BAD));
					}
				}
			}
		} else {
			FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n"));
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_NODATA));
		}

		if (!BzipHDDPresent()) {
			FBAPopupAddText(PUF_TEXT_DEFAULT, _T("\n"));
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_LOAD_NOHDDDATA));

			nBzipError = 1;
		}

		BurnExtLoadRom = BzipBurnLoadRom;								// Okay to call our function to load each rom

	} else {
		if (!BzipHDDPresent()) {
			return 1;
		}

		return CheckRomsBoot();
	}

	return 0;
}

INT32 BzipClose()
{
	ZipClose();
	nCurrentZip = -1;													// Close the last zip file if open

	BurnExtLoadRom = NULL;												// Can't call our function to load each rom anymore
	nBzipError = 0;														// reset romset errors

	if (RomFind) {
		free(RomFind);
		RomFind = NULL;
	}
	nRomCount = 0;

	for (INT32 z = 0; z < BZIP_MAX; z++) {
		if (szBzipName[z]) {
			free(szBzipName[z]);
			szBzipName[z] = NULL;
		}
	}

	SubDirsListFree();

	return 0;
}
