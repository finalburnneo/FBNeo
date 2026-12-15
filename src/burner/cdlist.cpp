#include "burner.h"
#include "cdlist.h"
#include "neocdlist.h"
#include "pcecdlist.h"
#include "segacdlist.h"
#include "psxcdlist.h"
#include "cd_img.h"
#include "neocdlist_games.h"
#include "pcecdlist_games.h"
#include "segacdlist_games.h"
#include "psxcdlist_games.h"

static NGCDGAME* pNeoGame;

// nvram name kept across disc changes, the backup memory belongs to the session
static TCHAR szCDInfoNVRAMKeep[CDLIST_TEXT_SIZE + 8];
static INT32 nCDInfoNVRAMKeepType = 0;
static INT32 bCDInfoChangingDisc = 0;

static void CopyText(TCHAR* pszDest, UINT32 nDest, const TCHAR* pszSource)
{
	if (!pszDest || !nDest)
		return;

	if (!pszSource)
		pszSource = _T("");
	_tcsncpy(pszDest, pszSource, nDest - 1);
	pszDest[nDest - 1] = 0;
}

static TCHAR* DuplicateText(const TCHAR* pszSource)
{
	if (!pszSource)
		return NULL;

	UINT32 nLength = (UINT32)_tcslen(pszSource) + 1;
	TCHAR* pszDest = (TCHAR*)malloc(nLength * sizeof(TCHAR));
	if (pszDest)
		memcpy(pszDest, pszSource, nLength * sizeof(TCHAR));
	return pszDest;
}

static INT32 FindTextI(const TCHAR* pszText, const TCHAR* pszNeedle)
{
	if (!pszText || !pszNeedle || !*pszNeedle)
		return 0;

	for (; *pszText; pszText++) {
		const TCHAR* pText   = pszText;
		const TCHAR* pNeedle = pszNeedle;
		while (*pText && *pNeedle && _totlower(*pText) == _totlower(*pNeedle)) {
			pText++; pNeedle++;
		}
		if (!*pNeedle)
			return 1;
	}
	return 0;
}

// file name part of a path (either separator)
static const TCHAR* PathBaseName(const TCHAR* pszPath)
{
	if (!pszPath)
		return _T("");

	const TCHAR* pszBase = pszPath;
	for (const TCHAR* p = pszPath; *p; p++)
		if (*p == _T('\\') || *p == _T('/'))
			pszBase = p + 1;
	return pszBase;
}

// title of an image that isn't in a game database: the image file name without its extension,
// or the folder name when the image is called "disc", "track" or "image"
static void TitleFromPath(TCHAR* pszTitle, UINT32 nTitle, const TCHAR* pszPath)
{
	TCHAR szPath[MAX_PATH];
	CopyText(szPath, MAX_PATH, pszPath);
	for (TCHAR* p = szPath; *p; p++)
		if (*p == _T('/'))
			*p = _T('\\');

	TCHAR* pszBase = _tcsrchr(szPath, _T('\\'));
	pszBase = pszBase ? pszBase + 1 : szPath;
	TCHAR* pszDot = _tcsrchr(pszBase, _T('.'));
	if (pszDot)
		*pszDot = 0;

	if (!_tcsicmp(pszBase, _T("disc")) || !_tcsicmp(pszBase, _T("track")) || !_tcsicmp(pszBase, _T("image"))) {
		if (pszBase > szPath) {
			pszBase[-1] = 0;
			TCHAR* pszParent = _tcsrchr(szPath, _T('\\'));
			if (pszParent && pszParent[1])
				pszBase = pszParent + 1;
			else if (szPath[0])
				pszBase = szPath;
		}
	}
	CopyText(pszTitle, nTitle, pszBase);
}

// short name made from a title: lower case letters and digits, up to the first '-', '(' or '['
static void ShortNameFromTitle(TCHAR* pszName, UINT32 nName, const TCHAR* pszTitle)
{
	UINT32 nLen = 0;
	for (INT32 i = 0; pszTitle[i] && nLen < 32 && nLen + 1 < nName; i++) {
		TCHAR c = _totlower(pszTitle[i]);
		if (c == _T('-') || c == _T('(') || c == _T('[')) break;
		if ((c >= _T('a') && c <= _T('z')) || (c >= _T('0') && c <= _T('9')))
			pszName[nLen++] = c;
	}
	pszName[nLen] = 0;
	if (!nLen)
		CopyText(pszName, nName, _T("unknown"));
}

// 0x5345 is shared by many homebrew games of the same author, only Blue And Red is listed
static INT32 IsBlueAndRedFile(const TCHAR* pszPath)
{
	const TCHAR* pszBase = PathBaseName(pszPath);
	return FindTextI(pszBase, _T("blue")) && FindTextI(pszBase, _T("red"));
}

static UINT32 ReadLE32(const UINT8* pData)
{
	return (UINT32)pData[0] | ((UINT32)pData[1] << 8) | ((UINT32)pData[2] << 16) | ((UINT32)pData[3] << 24);
}

static INT32 ReadSector(CDImage* pImage, INT32 nLba, UINT8* pData, INT32* pnSize)
{
	INT32 nSize = 0;
	if (CDImageReadUserSector(pImage, nLba, pData, &nSize))
		return 0;

	if (pnSize)
		*pnSize = nSize;
	return nSize > 0;
}

static const CDImageTrack* FindDataTrack(const CDImage* pImage)
{
	for (INT32 i = 0; i < CDImageGetTrackCount(pImage); i++) {
		const CDImageTrack* pTrack = CDImageGetTrack(pImage, i);
		if (pTrack && pTrack->nType != CDIMAGE_TRACK_AUDIO)
			return pTrack;
	}
	return NULL;
}

NGCDGAME* GetNeoGeoCDInfo(UINT32 nID)
{
	for (UINT32 i = 0; i < sizeof(games) / sizeof(games[0]); i++) {
		if (games[i].id == nID)
			return &games[i];
	}
	return NULL;
}

void FreeNGCDGame(NGCDGAME** ppGame)
{
	if (!ppGame || !*ppGame)
		return;

	free_s((void**)&((*ppGame)->pszName));
	free_s((void**)&((*ppGame)->pszTitle));
	free_s((void**)&((*ppGame)->pszYear));
	free_s((void**)&((*ppGame)->pszCompany));
	free(*ppGame); *ppGame = NULL;
}

INT32 GetNGCDGameTitle(const UINT32 nGameID, NGCDGAME** ppOutGame, bool bPrintLog)
{
	if (!ppOutGame)
		return 0;

	*ppOutGame = NULL;
	NGCDGAME* pSource = GetNeoGeoCDInfo(nGameID);
	if (!pSource)
		return 0;

	NGCDGAME* pGame = (NGCDGAME*)calloc(1, sizeof(NGCDGAME));
	if (!pGame)
		return 0;

	pGame->id         = pSource->id;
	pGame->pszName    = DuplicateText(pSource->pszName);
	pGame->pszTitle   = DuplicateText(pSource->pszTitle);
	pGame->pszYear    = DuplicateText(pSource->pszYear);
	pGame->pszCompany = DuplicateText(pSource->pszCompany);
	if (!pGame->pszName || !pGame->pszTitle || !pGame->pszYear || !pGame->pszCompany) {
		FreeNGCDGame(&pGame);
		return 0;
	}
	if (bPrintLog) {
		bprintf(PRINT_NORMAL, _T("    Title: %s\n"    ), pGame->pszTitle);
		bprintf(PRINT_NORMAL, _T("    Shortname: %s\n"), pGame->pszName);
		bprintf(PRINT_NORMAL, _T("    Year: %s\n"     ), pGame->pszYear);
		bprintf(PRINT_NORMAL, _T("    Company: %s\n"  ), pGame->pszCompany);
	}
	*ppOutGame = pGame;
	return 1;
}

static UINT32 ReviseNeoID(UINT32 nID, const UINT8* pDate, const UINT8* pData, INT32 bGotDDPRG, const char* pszVolume, const TCHAR* pszPath)
{
	if ((nID == 0x0016 || nID == 0x0025 || nID == 0x0076 || nID == 0x0062) && pDate[0] == 94 && pDate[1] == 12 && pDate[2] == 20) nID |= 0x1000;	// Justin Gibbons Hacks (kotm | eightman |zedblade | spinmast)
	if ( nID == 0x0059 && pDate[0] ==  95 && pDate[1] ==  6 && pDate[2] == 20) nID |= 0x1000;														// Savage Reign Rev 1
	if ( nID == 0x0066 && pDate[0] == 125 && pDate[1] ==  4 && pDate[2] == 10) nID |= 0x1200;														// Digger Man (Prototype)
	if ( nID == 0x069c && pDate[0] ==  95 && pDate[1] ==  4 && pDate[2] == 29) nID |= 0x1000;														// Fatal Fury 3 Rev 1
	if ( nID == 0x069c && pDate[0] ==  95 && pDate[1] ==  6 && pDate[2] ==  1) nID |= 0x2000;														// Fatal Fury 3 Rev 2
	if ( nID == 0x069c && pDate[0] ==  95 && pDate[1] ==  7 && pDate[2] == 10) nID |= 0x3000;														// Fatal Fury 3 Rev 3
	if ( nID == 0x0090 && pDate[0] ==  95 && pDate[1] ==  7 && pDate[2] == 21) nID |= 0x1000;														// World Heroes Perfect
	if ( nID == 0x0058 && pDate[0] ==  94 && pDate[1] == 10 && pDate[2] == 14) nID |= 0x1000;														// Fatal Fury Special Rev 1
	if ( nID == 0x0052 && pDate[0] == 123 && pDate[1] ==  7 && pDate[2] ==  1) nID |= 0x1000;														// Abyssal Infants
	if ( nID == 0x0052 && pDate[0] == 123 && pDate[1] ==  6 && pDate[2] == 20) nID |= 0x1001;														// Neo Fight
	if ( nID == 0x0082) {
		if (bGotDDPRG) nID |= 0x1000;		// Double Dragon Rev 1
		else if (FindTextI(pszPath, _T("OST")) || FindTextI(pszPath, _T("PS")) || FindTextI(pszPath, _T("PlayStation"))) nID |= 0x2000;				// Double Dragon PS1 OST
	}
	if (nID == 0x0085) {
		if (     pDate[0] == 123 && pDate[1] == 11 && pDate[2] == 29) nID |= 0x1000;																// Samurai Shodown RPG (English Translation)
		else if (pDate[0] == 124 && pDate[1] ==  1 && pDate[2] == 26) nID |= 0x3000;																// Samurai Shodown RPG (English Translation v1.1)
		else if (pDate[0] == 126 && pDate[1] ==  6 && pDate[2] ==  1) nID |= 0x4000;																// Samurai Shodown RPG (Simplified Chinese Translation v1.1)
		else if (FindTextI(pszPath, _T("FR")) || FindTextI(pszPath, _T("French"))) nID |= 0x2000;													// Samurai Shodown RPG (FR)
	}
	if (nID == 0x5345 && (!strcmp(pszVolume, "BLUEANDREDFIGHTTHEROBOTS") || (IsBlueAndRedFile(pszPath) && FindTextI(PathBaseName(pszPath), _T("NTSC"))))) nID = 0x5346;	// Blue And Red - Fight The Robots! (NTSC)
	if (nID == 0x1234 && pDate[0] == 105 && pDate[1] ==  4 && pDate[2] == 25) nID = 0x2234;															// Neo Puzzle League
	if (nID == 0x1234 && pDate[0] == 124 && pDate[1] == 12 && pDate[2] ==  2) nID = 0x2235;															// Neo Tetris
	if (nID == 0x1234 && pDate[0] == 112 && pDate[1] ==  3 && pDate[2] ==  4) nID = 0x2236;															// NGD::ARK
	if (nID == 0x1234 && pDate[0] == 112 && pDate[1] == 12 && pDate[2] ==  4) nID = 0x2237;															// Santa Ball
	if (nID == 0x2000 && !strcmp(pszVolume, "COLUMNS")) nID |= 0x1000;																				// Columns
	if (nID == 0xffff && !strcmp(pszVolume, "CODENAME BLUT ENGEL")) nID = 0xfffe;																	// Codename Blut Engel
	if (nID == 0x7777 && pDate[0] == 114 && pDate[1] ==  8 && pDate[2] == 14) nID = 0x7778;															// Puzzle de Pon! CD Collection
	if (nID == 0x2019 && !strcmp(pszVolume, "LOOPTRSP")) nID |= 0x0100;																				// Looptris Plus
	if (nID == 0x0048 && pData[0x67] == 0x08) nID |= 0x1000;																						// Treasure of Caribbean (c) 1994 / (c) 2011 NCI
	if (nID == 0x0055 && pData[0x67] == 0xdE)	/* 10-6-1994 (P1.PRG)  */	{/* ...continue*/ }														// King of Fighters '94, The (1994)(SNK)(JP)
	if (nID == 0x0055 && pData[0x67] == 0xe6)	/* 11-21-1994 (P1.PRG) */	nID |= 0x1000;															// King of Fighters '94, The (1994)(SNK)(JP-US)
	if (nID == 0x0084 && pData[0x6C] == 0xc0)	/* 9-11-1995 (P1.PRG)  */	{/* ...continue*/ }														// King of Fighters '95, The (1995)(SNK)(JP-US)[!][NGCD-084 MT B01, B03-B06, NGCD-084E MT B01]
	if (nID == 0x0084 && pData[0x6c] == 0xff)	/* 10-5-1995 (P1.PRG)  */	nID |= 0x1000;															// King of Fighters '95, The (1995)(SNK)(JP-US)[!][NGCD-084 MT B10, NGCD-084E MT B03]
	return nID;
}

static INT32 IdentifyNeo(CDImage* pImage, const TCHAR* pszPath, CDListResult* pResult)
{
	const CDImageTrack* pTrack = FindDataTrack(pImage);
	if (!pTrack)
		return 0;

	UINT8 pvd[2448] = { 0 };
	INT32 nSize = 0;
	if (!ReadSector(pImage, pTrack->nIndex1LBA + 16, pvd, &nSize) || nSize < 190 || memcmp(pvd + 1, "CD001", 5))
		return 0;

	char szVolume[33] = { 0 };
	memcpy(szVolume, pvd + 40, 32);
	for (INT32 i = 31; i >= 0 && szVolume[i] == ' '; i--)
		szVolume[i] = 0;
	UINT32 nRootLba  = ReadLE32(pvd + 158);
	UINT32 nRootSize = ReadLE32(pvd + 166);
	if (!nRootLba || !nRootSize)
		return 0;

	INT32  bGotDDPRG = 0;
	INT32  bQueued   = 0;
	UINT32 nQueuedID = 0;
	for (UINT32 nPosition = 0; nPosition < nRootSize;) {
		UINT8  sector[2448] = { 0 };
		INT32  nSectorSize  = 0;
		UINT32 nSector = nPosition / 2048;
		UINT32 nOffset = nPosition % 2048;
		if (!ReadSector(pImage, pTrack->nIndex1LBA + (INT32)nRootLba + (INT32)nSector, sector, &nSectorSize)) break;
		if (nOffset >= (UINT32)nSectorSize)
			break;
		UINT8 nLength = sector[nOffset];
		if (!nLength) {
			nPosition = (nPosition + 2048) & ~2047U;
			continue;
		}
		if (nOffset + nLength > (UINT32)nSectorSize || nLength < 34)
			break;
		const UINT8* pRecord = sector + nOffset;
		UINT8 nNameLength = pRecord[32];
		if (!(pRecord[25] & 2) && nNameLength && 33 + nNameLength <= nLength) {
			char szName[256] = { 0 };
			UINT32 nCopy = nNameLength < sizeof(szName) - 1 ? nNameLength : sizeof(szName) - 1;
			memcpy(szName, pRecord + 33, nCopy);
			char* pVersion = strchr(szName, ';');
			if (pVersion)
				*pVersion = 0;
			if (!strcmp(szName, "DDPRG.ACM"))
				bGotDDPRG = 1;
			UINT32 nFileLba   = ReadLE32(pRecord + 2);
			UINT8  data[2448] = { 0 };
			INT32  nDataSize  = 0;
			if (ReadSector(pImage, pTrack->nIndex1LBA + (INT32)nFileLba, data, &nDataSize) && nDataSize >= 0x10a && !memcmp(data + 0x100, "NEO-GEO", 7)) {
				UINT32 nID = ((UINT32)data[0x108] << 8) | data[0x109];
				nID = ReviseNeoID(nID, pRecord + 18, data, bGotDDPRG, szVolume, pszPath);
				if (nID == 0x0229) {
					pResult->nNeoID = nID;
					return 1;
				}
				if ( nID == 0x0214 ||																		// King of Fighters '96, The
					(nID == 0x0058 && !(pRecord[18] == 94 && pRecord[19] == 8 && pRecord[20] == 5))) {		// !Fatal Fury Special Rev 0
					// continue checking other files...
					bQueued = 1;
					nQueuedID = nID;
				} else {
					pResult->nNeoID = nID;
					return 1;
				}
			}
		}
		nPosition += nLength;
	}
	if (bQueued) {
		pResult->nNeoID = nQueuedID;
		return 1;
	}
	return 0;
}

static UINT32 CalculateCrc32(const UINT8* pData, UINT32 nLength)
{
	UINT32 nCrc = 0xffffffff;
	for (UINT32 i = 0; i < nLength; i++) {
		nCrc ^= pData[i];
		for (INT32 j = 0; j < 8; j++)
			nCrc = (nCrc >> 1) ^ (0xedb88320U & (0U - (nCrc & 1)));
	}
	return nCrc ^ 0xffffffff;
}

static INT32 IsGamesExpress(CDImage* pImage, const CDImageTrack* pTrack, UINT8* pSector)
{
	INT32 nSize = 0;
	if (!ReadSector(pImage, pTrack->nIndex1LBA + 0x10, pSector, &nSize) || nSize < 0x1c)	return 0;
	if (!memcmp(pSector + 8, "HACKER CD ROM SYSTEM", 20))									return 1;
	if (memcmp(pSector + 1, "CD001", 5))													return 0;
	if (!ReadSector(pImage, pTrack->nIndex1LBA + 0x14, pSector, &nSize) || nSize != 2048)	return 0;
	UINT32 nCrc = CalculateCrc32(pSector, 2048);
	return nCrc == 0xd7b47c06 || nCrc == 0x86aec522 || nCrc == 0xc8d1b5ef || nCrc == 0x0bdbde64;
}

// Sega CD / Mega-CD disc header: system id at 0x000, titles at 0x120 (domestic) / 0x150 (overseas), region at 0x1f0
static INT32 IsSegaCDHeader(const UINT8* pSector, INT32 nSize)
{
	return nSize >= 0x200 && (!memcmp(pSector, "SEGADISCSYSTEM", 14) || !memcmp(pSector, "SEGABOOTDISC", 12));
}

static void SegaCDHeaderText(TCHAR* pszDest, UINT32 nDest, const UINT8* pText, INT32 nLength)
{
	UINT32 n = 0;
	for (INT32 i = 0; i < nLength && n + 1 < nDest; i++) {
		UINT8 c = pText[i];
		if (c < 0x20 || c > 0x7e) c = ' ';
		if (c == ' ' && (n == 0 || pszDest[n - 1] == _T(' '))) continue;
		pszDest[n++] = (TCHAR)c;
	}
	while (n && pszDest[n - 1] == _T(' ')) n--;
	pszDest[n] = 0;
}

// PlayStation discs: "PLAYSTATION" as the system id of the ISO 9660 volume, the
// game's serial from the BOOT line of SYSTEM.CNF (SLUS_008.92 -> SLUS-00892)

// the 2048 bytes of user data of a sector (mode 1, or mode 2 form 1 as on a PlayStation disc; the
// "user sector" of a mode 2 track starts with the subheader, or is the whole raw sector for a .chd)
static INT32 PsxReadData(CDImage* pImage, INT32 nLba, UINT8* pData)
{
	return CDImageReadDataSector(pImage, nLba, pData) == 0;
}

static INT32 PsxIsDisc(CDImage* pImage, const CDImageTrack* pTrack, UINT8* pPvd)
{
	return PsxReadData(pImage, pTrack->nIndex1LBA + 16, pPvd) && !memcmp(pPvd + 1, "CD001", 5) && !memcmp(pPvd + 8, "PLAYSTATION", 11);
}

// serial as "SLUS-00892" (empty when there is no SYSTEM.CNF), and the volume name
static void PsxDiscSerial(CDImage* pImage, const CDImageTrack* pTrack, const UINT8* pPvd, char* pszSerial, UINT32 nSerial, char* pszVolume)
{
	pszSerial[0] = 0;

	memcpy(pszVolume, pPvd + 40, 32);
	pszVolume[32] = 0;
	for (INT32 i = 31; i >= 0 && (pszVolume[i] == ' ' || pszVolume[i] == 0); i--)
		pszVolume[i] = 0;

	UINT32 nRootLba  = ReadLE32(pPvd + 158);
	UINT32 nRootSize = ReadLE32(pPvd + 166);
	if (!nRootLba || !nRootSize || nRootSize > 0x10000)
		return;

	UINT32 nFileLba = 0;
	for (UINT32 nPosition = 0; nPosition < nRootSize && !nFileLba;) {
		UINT8  sector[2448] = { 0 };
		INT32  nSectorSize  = 2048;
		UINT32 nOffset = nPosition % 2048;
		if (!PsxReadData(pImage, pTrack->nIndex1LBA + (INT32)nRootLba + (INT32)(nPosition / 2048), sector))
			break;
		UINT8 nLength = sector[nOffset];
		if (!nLength) {
			nPosition = (nPosition + 2048) & ~2047U;
			continue;
		}
		if (nOffset + nLength > (UINT32)nSectorSize || nLength < 34)
			break;
		const UINT8* pRecord = sector + nOffset;
		if (pRecord[32] >= 10 && !memcmp(pRecord + 33, "SYSTEM.CNF", 10))
			nFileLba = ReadLE32(pRecord + 2);
		nPosition += nLength;
	}
	if (!nFileLba)
		return;

	UINT8 cnf[2448] = { 0 };
	if (!PsxReadData(pImage, pTrack->nIndex1LBA + (INT32)nFileLba, cnf))
		return;
	cnf[2047] = 0;

	// BOOT = cdrom:\SLUS_008.92;1
	char* pBoot = strstr((char*)cnf, "BOOT");
	if (!pBoot)
		return;
	char* pName = strstr(pBoot, "cdrom:");
	if (!pName)
		pName = strstr(pBoot, "CDROM:");
	if (!pName)
		return;
	pName += 6;
	while (*pName == '\\' || *pName == '/')
		pName++;
	// the last path element
	for (char* p = pName; *p && *p != ';' && *p != '\r' && *p != '\n' && *p != ' '; p++)
		if (*p == '\\' || *p == '/') pName = p + 1;

	char szLetters[8] = { 0 }, szDigits[16] = { 0 };
	INT32 nLetters = 0, nDigits = 0;
	for (char* p = pName; *p && *p != ';' && *p != '\r' && *p != '\n' && *p != ' '; p++) {
		if (isalpha((UINT8)*p) && nDigits == 0 && nLetters < 7)
			szLetters[nLetters++] = toupper(*p);
		else if (isdigit((UINT8)*p) && nDigits < 15)
			szDigits[nDigits++] = *p;
	}
	if (nLetters >= 3 && nDigits >= 3)
		snprintf(pszSerial, nSerial, "%s-%s", szLetters, szDigits);
}

static const TCHAR* PsxSerialRegion(const char* pszSerial)
{
	if (pszSerial[0] && pszSerial[1] && pszSerial[2]) {
		switch (pszSerial[2]) {
			case 'U': return _T("USA");
			case 'E': return _T("Europe");
			case 'P': return _T("Japan");
			case 'K': return _T("Korea");
			case 'A': return _T("Asia");
		}
	}
	return _T("");
}

// the game list entry of a boot id (slus00892), NULL when it isn't listed
static const psx_cd_dink* FindPsxGame(const TCHAR* pszSerial)
{
	if (!pszSerial || !pszSerial[0])
		return NULL;

	for (UINT32 i = 0; i < sizeof(psx_cd_games) / sizeof(psx_cd_games[0]); i++) {
		if (!_tcscmp(psx_cd_games[i].serial, pszSerial))
			return &psx_cd_games[i];
	}
	return NULL;
}

// the image's file name, without the folder or the extension
static void CDFileTitle(const TCHAR* pszPath, TCHAR* pszTitle, UINT32 nTitle)
{
	const TCHAR* pszBase = _tcsrchr(pszPath, _T('\\'));
	pszBase = pszBase ? pszBase + 1 : pszPath;
	const TCHAR* pszSlash = _tcsrchr(pszBase, _T('/'));
	if (pszSlash)
		pszBase = pszSlash + 1;
	CopyText(pszTitle, nTitle, pszBase);
	TCHAR* pszDot = _tcsrchr(pszTitle, _T('.'));
	if (pszDot)
		*pszDot = _T('\0');
}

// multi-disc games: the file name with its "(Disc n)" (or "Disc n", "CD n") taken out, made into a short
// lower case name; 0 when the name says nothing about a disc number
static INT32 PsxDiscGroupFromTitle(const TCHAR* pszTitle, TCHAR* pszGroup, UINT32 nGroup)
{
	TCHAR szTitle[CDLIST_TEXT_SIZE];
	CopyText(szTitle, CDLIST_TEXT_SIZE, pszTitle);

	INT32 bDisc = 0;
	TCHAR szOut[CDLIST_TEXT_SIZE];
	INT32 n = 0;
	for (INT32 i = 0; szTitle[i]; ) {
		if (!_tcsnicmp(szTitle + i, _T("disc"), 4) || !_tcsnicmp(szTitle + i, _T("disk"), 4) || !_tcsnicmp(szTitle + i, _T("cd"), 2)) {
			INT32 j = i + ((_totlower(szTitle[i]) == _T('c')) ? 2 : 4);
			while (szTitle[j] == _T(' ') || szTitle[j] == _T('_')) j++;
			if (szTitle[j] >= _T('0') && szTitle[j] <= _T('9')) {
				while (szTitle[j] >= _T('0') && szTitle[j] <= _T('9')) j++;
				// "of n"
				INT32 k = j;
				while (szTitle[k] == _T(' ')) k++;
				if (!_tcsnicmp(szTitle + k, _T("of"), 2)) {
					k += 2;
					while (szTitle[k] == _T(' ')) k++;
					while (szTitle[k] >= _T('0') && szTitle[k] <= _T('9')) k++;
					j = k;
				}
				bDisc = 1;
				i = j;
				continue;
			}
		}
		TCHAR c = _totlower(szTitle[i++]);
		if (((c >= _T('a') && c <= _T('z')) || (c >= _T('0') && c <= _T('9'))) && n < 32)
			szOut[n++] = c;
	}
	szOut[n] = 0;

	if (!bDisc || !n)
		return 0;

	CopyText(pszGroup, nGroup, szOut);
	return 1;
}

static INT32 PsxDiscGroupFromName(const TCHAR* pszPath, TCHAR* pszGroup, UINT32 nGroup)
{
	TCHAR szTitle[CDLIST_TEXT_SIZE];
	CDFileTitle(pszPath, szTitle, CDLIST_TEXT_SIZE);
	return PsxDiscGroupFromTitle(szTitle, pszGroup, nGroup);
}

// group of an image: from the game list's title when the disc is listed, else from the file name
static INT32 PsxDiscGroup(const TCHAR* pszPath, const CDListResult* pResult, TCHAR* pszGroup, UINT32 nGroup)
{
	if (pResult && pResult->nPlatform == CDLIST_PLATFORM_PSX && pResult->nSource == CDLIST_SOURCE_GAMEDB && pResult->Metadata.szTitle[0])
		return PsxDiscGroupFromTitle(pResult->Metadata.szTitle, pszGroup, nGroup);
	return PsxDiscGroupFromName(pszPath, pszGroup, nGroup);
}

static INT32 IdentifyPlatform(CDImage* pImage, CDListResult* pResult)
{
	static const UINT8 pPceMagic[32] = {
		0x82, 0xb1, 0x82, 0xcc, 0x83, 0x76, 0x83, 0x8d,
		0x83, 0x4f, 0x83, 0x89, 0x83, 0x80, 0x82, 0xcc,
		0x92, 0x98, 0x8d, 0xec, 0x8c, 0xa0, 0x82, 0xcd,
		0x8a, 0x94, 0x8e, 0xae, 0x89, 0xef, 0x8e, 0xd0
	};
	UINT8 sector[2448] = { 0 };
	for (INT32 i = 0; i < CDImageGetTrackCount(pImage); i++) {
		const CDImageTrack* pTrack = CDImageGetTrack(pImage, i);
		INT32 nSize = 0;
		if (pTrack && pTrack->nType != CDIMAGE_TRACK_AUDIO && ReadSector(pImage, pTrack->nIndex1LBA, sector, &nSize) && nSize >= 15 && !memcmp(sector, "PC-FX:Hu_CD-ROM", 15)) {
			pResult->nPlatform   = CDLIST_PLATFORM_PCFX;
			pResult->nSource     = CDLIST_SOURCE_MAGIC;
			pResult->nConfidence = CDLIST_CONFIDENCE_EXACT;
			CopyText(pResult->Metadata.szDescriptor, CDLIST_TEXT_SIZE, _T("PC-FX boot signature"));
			return 1;
		}
	}
	const CDImageTrack* pTrack = FindDataTrack(pImage);
	if (!pTrack)
		return 0;

	if (PsxIsDisc(pImage, pTrack, sector)) {
		char szSerial[32], szVolume[33];
		PsxDiscSerial(pImage, pTrack, sector, szSerial, sizeof(szSerial), szVolume);
		pResult->nPlatform   = CDLIST_PLATFORM_PSX;
		pResult->nSource     = CDLIST_SOURCE_MAGIC;
		pResult->nConfidence = CDLIST_CONFIDENCE_EXACT;
		if (szSerial[0]) {
			// short name: the serial in lower case, without the dash (slus00892)
			TCHAR szName[32];
			INT32 n = 0;
			for (INT32 i = 0; szSerial[i] && n < 31; i++)
				if (szSerial[i] != '-') szName[n++] = _totlower((TCHAR)szSerial[i]);
			szName[n] = 0;
			CopyText(pResult->Metadata.szName, CDLIST_TEXT_SIZE, szName);
			CopyText(pResult->Metadata.szRegion, 64, PsxSerialRegion(szSerial));

			// the game list knows the boot id: its title, short name, year and company
			const psx_cd_dink* pGame = FindPsxGame(szName);
			if (pGame) {
				CopyText(pResult->Metadata.szTitle,   CDLIST_TEXT_SIZE, pGame->name);
				CopyText(pResult->Metadata.szName,    CDLIST_TEXT_SIZE, pGame->id);
				CopyText(pResult->Metadata.szYear,    32,               pGame->year);
				CopyText(pResult->Metadata.szCompany, CDLIST_TEXT_SIZE, pGame->company);
				pResult->nSource = CDLIST_SOURCE_GAMEDB;
			}
		}
		CopyText(pResult->Metadata.szRequirement, CDLIST_TEXT_SIZE, _T("PlayStation BIOS"));
		CopyText(pResult->Metadata.szDescriptor,  CDLIST_TEXT_SIZE, _T("PlayStation volume (SYSTEM.CNF)"));
		return 1;
	}

	INT32 nSize = 0;
	if (ReadSector(pImage, pTrack->nIndex1LBA, sector, &nSize) && IsSegaCDHeader(sector, nSize)) {
		pResult->nPlatform   = CDLIST_PLATFORM_SEGACD;
		pResult->nSource     = CDLIST_SOURCE_MAGIC;
		pResult->nConfidence = CDLIST_CONFIDENCE_EXACT;
		SegaCDHeaderText(pResult->Metadata.szTitle, CDLIST_TEXT_SIZE, sector + 0x150, 0x30);
		if (!pResult->Metadata.szTitle[0])
			SegaCDHeaderText(pResult->Metadata.szTitle, CDLIST_TEXT_SIZE, sector + 0x120, 0x30);
		SegaCDHeaderText(pResult->Metadata.szRegion, 64, sector + 0x1f0, 0x10);
		CopyText(pResult->Metadata.szRequirement, CDLIST_TEXT_SIZE, _T("Sega CD / Mega-CD BIOS"));
		CopyText(pResult->Metadata.szDescriptor,  CDLIST_TEXT_SIZE, _T("Sega CD disc system header"));
		return 1;
	}
	if (ReadSector(pImage, pTrack->nIndex1LBA, sector, &nSize) && nSize >= 32 && !memcmp(sector, pPceMagic, sizeof(pPceMagic))) {
		pResult->nPlatform   = CDLIST_PLATFORM_PCECD;
		pResult->nSource     = CDLIST_SOURCE_MAGIC;
		pResult->nConfidence = CDLIST_CONFIDENCE_STRONG;
		CopyText(pResult->Metadata.szRequirement, CDLIST_TEXT_SIZE, _T("PC Engine CD System Card"));
		CopyText(pResult->Metadata.szDescriptor,  CDLIST_TEXT_SIZE, _T("PC Engine program copyright header"));
		return 1;
	}
	if (ReadSector(pImage, pTrack->nIndex1LBA + 1, sector, &nSize) && nSize >= 55 && !memcmp(sector + 0x20, "PC Engine CD-ROM SYSTEM", 23)) {
		pResult->nPlatform   = CDLIST_PLATFORM_PCECD;
		pResult->nSource     = CDLIST_SOURCE_MAGIC;
		pResult->nConfidence = CDLIST_CONFIDENCE_EXACT;
		CopyText(pResult->Metadata.szRequirement, CDLIST_TEXT_SIZE, _T("PC Engine CD System Card"));
		CopyText(pResult->Metadata.szDescriptor,  CDLIST_TEXT_SIZE, _T("PC Engine CD-ROM SYSTEM header"));
		return 1;
	}
	if (IsGamesExpress(pImage, pTrack, sector)) {
		pResult->nPlatform   = CDLIST_PLATFORM_PCECD;
		pResult->nSource     = CDLIST_SOURCE_MAGIC;
		pResult->nConfidence = CDLIST_CONFIDENCE_EXACT;
		CopyText(pResult->Metadata.szRequirement, CDLIST_TEXT_SIZE, _T("Games Express CD Card"));
		CopyText(pResult->Metadata.szDescriptor,  CDLIST_TEXT_SIZE, _T("Games Express disc signature"));
		return 1;
	}
	return 0;
}

// region of the disc security code, as checked by the bios (U, E or J)
static TCHAR SegaCDSecurityRegion(const UINT8* pSector)
{
	switch (pSector[0x20b]) {
		case 0x64: return _T('E');
		case 0xa1: return _T('J');
	}
	return _T('U');
}

// text field of the disc header, trailing spaces removed
static void SegaCDHeaderField(const UINT8* pSector, INT32 nOffset, INT32 nLen, char* pszText)
{
	memcpy(pszText, pSector + nOffset, nLen);
	while (nLen > 0 && (pszText[nLen - 1] == ' ' || pszText[nLen - 1] == 0)) nLen--;
	pszText[nLen] = 0;
}

static void SegaCDSerial(const UINT8* pSector, char* pszSerial)
{
	SegaCDHeaderField(pSector, 0x180, 14, pszSerial);
}

static INT32 SegaCDFieldMatch(const char* pszHeader, const TCHAR* pszEntry)
{
	INT32 i = 0;
	for (; pszEntry[i]; i++) {
		if (pszHeader[i] != (char)pszEntry[i]) return 0;
	}
	return pszHeader[i] == 0;
}

// discs can share the same toc: the product code, the date and the security code region of
// the disc header (sector 0, NULL when unreadable) tell them apart
static const sega_cd_game* FindSegaCDGame(const TCHAR* pszSha1, const UINT8* pHeader)
{
	if (!pszSha1 || !pszSha1[0])
		return NULL;

	TCHAR cRegion = pHeader ? SegaCDSecurityRegion(pHeader) : _T('U');
	char szSerial[16] = { 0 };
	char szDate[20] = { 0 };
	if (pHeader) {
		SegaCDSerial(pHeader, szSerial);
		SegaCDHeaderField(pHeader, 0x110, 16, szDate);
	}

	const sega_cd_game* pFound = NULL;
	INT32 nBest = -100;
	for (UINT32 i = 0; i < sizeof(segacd_games) / sizeof(segacd_games[0]); i++) {
		const sega_cd_game* pGame = &segacd_games[i];
		if (!pGame->sha1[0] || _tcscmp(pGame->sha1, pszSha1))
			continue;

		INT32 nScore = 0;
		if (pGame->serial) {
			nScore += (pHeader && SegaCDFieldMatch(szSerial, pGame->serial)) ? 8 : -16;
		}
		if (pGame->date) {
			nScore += (pHeader && SegaCDFieldMatch(szDate, pGame->date)) ? 4 : -8;
		}
		if (pGame->region) {
			nScore += (pGame->region[0] == cRegion) ? 2 : -1;
		}
		if (nScore > nBest) {
			nBest = nScore;
			pFound = pGame;
		}
	}
	return pFound;
}

// ids that homebrew shares with a listed game: only the revisions of ReviseNeoID() tell those
// discs apart, an id still left here belongs to an unknown disc and not to the listed game
static INT32 NeoIDAmbiguous(UINT32 nID, const TCHAR* pszPath)
{
	if (nID == 0x0000) return 1;																	// no id, "Empty Placeholder"
	if (nID == 0x1234) return !FindTextI(PathBaseName(pszPath), _T("thunder"));						// homebrew default id, Neo Thunder
	if (nID == 0x5345) return !IsBlueAndRedFile(pszPath);											// one author's id, Blue And Red (PAL)
	return 0;
}

// database entry of the disc, NULL for unrecognized discs
static NGCDGAME* FindNeoGame(UINT32 nID, const TCHAR* pszPath)
{
	return NeoIDAmbiguous(nID, pszPath) ? NULL : GetNeoGeoCDInfo(nID);
}

// returns 1 when the disc is in the database, unrecognized discs are named after the image file
static INT32 FillNeoMetadata(CDListResult* pResult, const TCHAR* pszPath)
{
	CopyText(pResult->Metadata.szDescriptor, CDLIST_TEXT_SIZE, _T("Neo Geo CD program header"));

	NGCDGAME* pGame = FindNeoGame(pResult->nNeoID, pszPath);
	if (!pGame) {
		TitleFromPath(pResult->Metadata.szTitle, CDLIST_TEXT_SIZE, pszPath);
		ShortNameFromTitle(pResult->Metadata.szName, CDLIST_TEXT_SIZE, pResult->Metadata.szTitle);
		return 0;
	}

	CopyText(pResult->Metadata.szName,       CDLIST_TEXT_SIZE, pGame->pszName);
	CopyText(pResult->Metadata.szTitle,      CDLIST_TEXT_SIZE, pGame->pszTitle);
	CopyText(pResult->Metadata.szYear,       32,               pGame->pszYear);
	CopyText(pResult->Metadata.szCompany,    CDLIST_TEXT_SIZE, pGame->pszCompany);
	return 1;
}

INT32 CDListIdentifyEx(const TCHAR* pszPath, CDListResult* pResult, UINT32 nFlags, CDListCancelCallback pCancelCallback, CDListSourceCallback pSourceCallback, void* pUser)
{
	if (!pszPath || !pResult)
		return 0;

	memset(pResult, 0, sizeof(*pResult));
	if (pCancelCallback && pCancelCallback(pUser))
		return 0;

	CDImage* pImage = CDImageOpen(pszPath);
	if (!pImage)
		return 0;

	pResult->nAudioTrackCount = CDImageGetAudioTrackCount(pImage);
	const CDImageTrack* pDataTrack = FindDataTrack(pImage);
	if (pDataTrack)
		CopyText(pResult->szFirstDataTrackPath, MAX_PATH, pDataTrack->szPath);
	for (INT32 i = 0; i < CDImageGetSourceFileCount(pImage); i++) {
		if (pSourceCallback)
			pSourceCallback(CDImageGetSourceFile(pImage, i), pUser);
	}

	INT32 bCancelled = 0;

	UINT8 sha1s[41] = { 0, };	// 40 hex digits + terminator
	if (!CDImageGetTOCSha1(pImage, sha1s)) {
		_tcscpy(pResult->szTOCSha1, _AtoT((char *)sha1s));
		//bprintf(0, _T("CDImageGetTOCSha1() res %x  sha1s[%s]  %s\n"), res, pResult->szTOCSha1, pszPath);
	}

	if (bCancelled || (pCancelCallback && pCancelCallback(pUser))) {
		CDImageClose(pImage);
		return 0;
	}

	if (IdentifyNeo(pImage, pszPath, pResult)) {
		pResult->nPlatform   = CDLIST_PLATFORM_NEOCD;
		pResult->nConfidence = CDLIST_CONFIDENCE_EXACT;
		pResult->nSource     = FillNeoMetadata(pResult, pszPath) ? CDLIST_SOURCE_GAMEDB : CDLIST_SOURCE_MAGIC;
	} else {
		IdentifyPlatform(pImage, pResult);

		for (UINT32 i = 0; i < sizeof(pcengine_cd_games) / sizeof(pce_cd_dink); i++) {
			if ((pcengine_cd_games[i].sha1[0] != '\0') && !_tcscmp(pcengine_cd_games[i].sha1, pResult->szTOCSha1)) {
				//bprintf(0, _T("->>found entry at idx %d\n"), i);

				_tcscpy(pResult->Metadata.szTitle, pcengine_cd_games[i].name);
				_tcscpy(pResult->Metadata.szName, pcengine_cd_games[i].id);
				_tcscpy(pResult->Metadata.szYear, pcengine_cd_games[i].year);
				_tcscpy(pResult->Metadata.szCompany, pcengine_cd_games[i].company);

				pResult->nPlatform   = CDLIST_PLATFORM_PCECD;
				pResult->nSource     = CDLIST_SOURCE_GAMEDB;
				pResult->nConfidence = CDLIST_CONFIDENCE_EXACT;
				break;
			}
		}

		if (pResult->nPlatform == CDLIST_PLATFORM_SEGACD) {
			UINT8 sector[2448] = { 0 };
			INT32 nSize = 0;
			const CDImageTrack* pTrack = FindDataTrack(pImage);
			INT32 bHeader = (pTrack && ReadSector(pImage, pTrack->nIndex1LBA, sector, &nSize) && nSize >= 0x200);
			const sega_cd_game* pGame = FindSegaCDGame(pResult->szTOCSha1, bHeader ? sector : NULL);
			if (pGame) {
				CopyText(pResult->Metadata.szTitle,   CDLIST_TEXT_SIZE, pGame->name);
				CopyText(pResult->Metadata.szName,    CDLIST_TEXT_SIZE, pGame->id);
				CopyText(pResult->Metadata.szYear,    32,               pGame->year);
				CopyText(pResult->Metadata.szCompany, CDLIST_TEXT_SIZE, pGame->company);
				pResult->nSource = CDLIST_SOURCE_GAMEDB;
			}
		}
	}
	CDImageClose(pImage);
	return pResult->nPlatform != CDLIST_PLATFORM_UNKNOWN;
}

INT32 CDListIdentify(const TCHAR* pszPath, CDListResult* pResult)
{
	return CDListIdentifyEx(pszPath, pResult, CDLIST_IDENTIFY_NONE, NULL, NULL, NULL);
}

INT32 NeoCDList_CheckISO(TCHAR* pszFile, void (*pfEntryCallBack)(INT32, TCHAR*))
{
	CDListResult Result;
	if (CDListIdentify(pszFile, &Result) && Result.nPlatform == CDLIST_PLATFORM_NEOCD) {
		if (pfEntryCallBack) pfEntryCallBack((INT32)Result.nNeoID, pszFile);
		return 1;
	}
	return 0;
}

INT32 GetNeoCDTitle(UINT32 nGameID)
{
	FreeNGCDGame(&pNeoGame);
	return GetNGCDGameTitle(nGameID, &pNeoGame, true);
}

INT32 GetNeoGeoCD_Identifier()
{
#ifdef BUILD_NEOGEO
	TCHAR* pszPath = GetIsoPath();
	if (!pszPath || !IsNeoGeoCD())
		return 0;

	CDListResult Result;
	if (CDListIdentify(pszPath, &Result) && Result.nPlatform == CDLIST_PLATFORM_NEOCD) {
		if (Result.nSource == CDLIST_SOURCE_GAMEDB) {
			GetNeoCDTitle(Result.nNeoID);
			return 1;
		}

		// unrecognized disc (homebrew): title and short name from the image file name
		FreeNGCDGame(&pNeoGame);
		NGCDGAME* pGame = (NGCDGAME*)calloc(1, sizeof(NGCDGAME));
		if (!pGame)
			return 0;

		pGame->id         = Result.nNeoID;
		pGame->pszName    = DuplicateText(Result.Metadata.szName);
		pGame->pszTitle   = DuplicateText(Result.Metadata.szTitle);
		pGame->pszYear    = DuplicateText(_T(""));
		pGame->pszCompany = DuplicateText(_T(""));
		if (!pGame->pszName || !pGame->pszTitle || !pGame->pszYear || !pGame->pszCompany) {
			FreeNGCDGame(&pGame);
			return 0;
		}
		bprintf(PRINT_NORMAL, _T("    Unrecognized disc, NGH id %04X\n"), pGame->id);
		bprintf(PRINT_NORMAL, _T("    Title: %s\n"    ), pGame->pszTitle);
		bprintf(PRINT_NORMAL, _T("    Shortname: %s\n"), pGame->pszName);
		pNeoGame = pGame;
		return 1;
	}
	return 0;
#else
	return 0;
#endif
}

#ifdef BUILD_NEOGEO
INT32 NeoCDInfo_Init()
{
	NeoCDInfo_Exit();
	return GetNeoGeoCD_Identifier();
}

TCHAR* NeoCDInfo_Text(INT32 nText)
{
	if (!pNeoGame || !IsNeoGeoCD())
		return NULL;

	switch (nText) {
		case DRV_NAME:         return pNeoGame->pszName;
		case DRV_FULLNAME:     return pNeoGame->pszTitle;
		case DRV_MANUFACTURER: return pNeoGame->pszCompany;
		case DRV_DATE:         return pNeoGame->pszYear;
	}
	return NULL;
}

INT32 NeoCDInfo_ID()
{
	if (!pNeoGame || !IsNeoGeoCD())
		return 0;
	return (INT32)pNeoGame->id;
}

void NeoCDInfo_Exit()
{
	FreeNGCDGame(&pNeoGame);
}
#endif

#ifdef BUILD_PCE
static CDListMetadata PceCdInfo;
static INT32 nPceCdInfoValid = 0;

static INT32 IsPceCD()
{
	return (BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_PCENGINE_PCE_CD;
}

static void PceCdInfoUseFileName(TCHAR* pszDest, UINT32 nDest, const TCHAR* pszPath)
{
	// no database title (e.g. cue/ccd identified by filename only)
	const TCHAR* pszBase = _tcsrchr(pszPath, _T('\\'));
	pszBase = pszBase ? pszBase + 1 : pszPath;
	const TCHAR* pszSlash = _tcsrchr(pszBase, _T('/'));
	if (pszSlash) {
		pszBase = pszSlash + 1;
	}
	CopyText(pszDest, nDest, pszBase);
	TCHAR* pszDot = _tcsrchr(pszDest, _T('.'));
	if (pszDot) {
		*pszDot = _T('\0');
	}
}

INT32 PceCDInfo_Init()
{
	PceCDInfo_Exit();

	if (!IsPceCD() || !CDEmuImage[0]) {
		return 0;
	}

	CDListResult Result;
	if (!CDListIdentifyEx(CDEmuImage, &Result, CDLIST_IDENTIFY_FAST, NULL, NULL, NULL)) {
		return 0;
	}

	if (Result.nPlatform == CDLIST_PLATFORM_PCECD) {
		// platform identified by SHA1 of TOC on bin/cue/etc
		// create title from bin/cue name (for fallback)
		PceCdInfoUseFileName(PceCdInfo.szTitle, CDLIST_TEXT_SIZE, CDEmuImage);

		for (UINT32 i = 0; i < sizeof(pcengine_cd_games) / sizeof(pce_cd_dink); i++) {
			if ((pcengine_cd_games[i].sha1[0] != '\0') && !_tcscmp(pcengine_cd_games[i].sha1, ANSIToTCHAR((char*)CDEmuImageTOCSHA1, NULL, 0))) {
				bprintf(0, _T("pcecdlist_games db: found entry at idx %d\n"), i);

				_tcscpy(PceCdInfo.szTitle, pcengine_cd_games[i].name);
				_tcscpy(PceCdInfo.szName, pcengine_cd_games[i].id);
				_tcscpy(PceCdInfo.szYear, pcengine_cd_games[i].year);
				_tcscpy(PceCdInfo.szCompany, pcengine_cd_games[i].company);

				nPceCdInfoValid = 1;
				break;
			}
		}
	}

	if (nPceCdInfoValid) {
		bprintf(PRINT_NORMAL, _T("    Title: %s\n"    ), PceCdInfo.szTitle);
		bprintf(PRINT_NORMAL, _T("    Shortname: %s\n"), PceCdInfo.szName);
		bprintf(PRINT_NORMAL, _T("    Year: %s\n"     ), PceCdInfo.szYear);
		bprintf(PRINT_NORMAL, _T("    Company: %s\n"  ), PceCdInfo.szCompany);
	}

	return nPceCdInfoValid;
}

TCHAR* PceCDInfo_Text(INT32 nText)
{
	if (!IsPceCD()) {
		return NULL;
	}

	if (nText == DRV_FULLNAME && PceCdInfo.szTitle[0]) {
		// best-effort title: database title, or the file name for unidentified discs
		return PceCdInfo.szTitle;
	}

	if (!nPceCdInfoValid) {  // FALLBACK: create "DRV_NAME" from cue filename....
		if (nText == DRV_NAME) {
			TCHAR c;
			int src = 0;
			int dst = 0;
			int srclen = _tcslen(PceCdInfo.szTitle);
			while (src < srclen && dst < 32) {
				bool ok_to_copy = false;

				c = _totlower(PceCdInfo.szTitle[src++]);

				ok_to_copy = ((c >= _T('a') && c <= _T('z')) ||
							  (c >= _T('0') && c <= _T('9')));

				if (c == _T('-')) break;
				if (c == _T('(')) break;
				if (c == _T('[')) break;

				if (ok_to_copy) {
					PceCdInfo.szName[dst++] = c;
					PceCdInfo.szName[dst] = _T('\0');
				}
			}
			nPceCdInfoValid = 1; // DRV_NAME is now ok -dink
			return PceCdInfo.szName;
		}
		return NULL;
	}

	switch (nText) {
		case DRV_FULLNAME:     	return PceCdInfo.szTitle;
		case DRV_NAME:			return PceCdInfo.szName;
		case DRV_MANUFACTURER:	return PceCdInfo.szCompany;
		case DRV_DATE:			return PceCdInfo.szYear;
	}
	return NULL;
}

INT32 PceCDInfo_ID()
{
	return (IsPceCD() && nPceCdInfoValid) ? 1 : 0;
}

void PceCDInfo_Exit()
{
	memset(&PceCdInfo, 0, sizeof(PceCdInfo));
	nPceCdInfoValid = 0;
}
#endif

#ifdef BUILD_MEGADRIVE
static CDListMetadata SegaCdInfo;
static TCHAR szSegaCdNVRAM[CDLIST_TEXT_SIZE];
static INT32 nSegaCdInfoValid = 0;

static INT32 IsSegaCD()
{
	return (BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_SEGA_MEGACD;
}

INT32 SegaCDInfo_Init()
{
	SegaCDInfo_Exit();

	if (!bCDInfoChangingDisc) {
		szCDInfoNVRAMKeep[0] = 0;
	}

	if (!IsSegaCD() || !CDEmuImage[0]) {
		return 0;
	}

	// the short name comes from the image file name, so that each image gets its own saves
	TCHAR szFile[CDLIST_TEXT_SIZE];
	const TCHAR* pszBase = _tcsrchr(CDEmuImage, _T('\\'));
	pszBase = pszBase ? pszBase + 1 : CDEmuImage;
	const TCHAR* pszSlash = _tcsrchr(pszBase, _T('/'));
	if (pszSlash) {
		pszBase = pszSlash + 1;
	}
	CopyText(szFile, CDLIST_TEXT_SIZE, pszBase);
	TCHAR* pszDot = _tcsrchr(szFile, _T('.'));
	if (pszDot) {
		*pszDot = _T('\0');
	}

	INT32 nLen = 0;
	for (INT32 i = 0; szFile[i] && nLen < 32; i++) {
		TCHAR c = _totlower(szFile[i]);
		if (c == _T('-') || c == _T('(') || c == _T('[')) break;
		if ((c >= _T('a') && c <= _T('z')) || (c >= _T('0') && c <= _T('9'))) {
			SegaCdInfo.szName[nLen++] = c;
		}
	}
	SegaCdInfo.szName[nLen] = _T('\0');
	if (nLen == 0) {
		_tcscpy(SegaCdInfo.szName, _T("unknown"));
	}

	UINT8 sector[2048] = { 0 };
	INT32 bHeader = (CDEmuReadDataSector(0, sector) == 0);
	if (bHeader) {
		char szSerial[16], szDate[20];
		TCHAR szSerialT[16], szDateT[20];
		SegaCDSerial(sector, szSerial);
		SegaCDHeaderField(sector, 0x110, 16, szDate);
		for (INT32 i = 0; i < 16; i++) szSerialT[i] = (UINT8)szSerial[i];
		for (INT32 i = 0; i < 20; i++) szDateT[i] = (UINT8)szDate[i];
		bprintf(0, _T("Disc Serial: %s, region %c, date %s\n"), szSerialT, SegaCDSecurityRegion(sector), szDateT);
	}
	const sega_cd_game* pGame = FindSegaCDGame(ANSIToTCHAR((char*)CDEmuImageTOCSHA1, NULL, 0), bHeader ? sector : NULL);
	if (pGame) {
		bprintf(0, _T("segacdlist_games db: found entry %s\n"), pGame->id);
		CopyText(SegaCdInfo.szTitle,   CDLIST_TEXT_SIZE, pGame->name);
		CopyText(SegaCdInfo.szName,    CDLIST_TEXT_SIZE, pGame->id);
		CopyText(SegaCdInfo.szYear,    32,               pGame->year);
		CopyText(SegaCdInfo.szCompany, CDLIST_TEXT_SIZE, pGame->company);
		if (pGame->nvram) CopyText(szSegaCdNVRAM, CDLIST_TEXT_SIZE, pGame->nvram);
	} else {
		CDListResult Result;
		if (CDListIdentifyEx(CDEmuImage, &Result, CDLIST_IDENTIFY_FAST, NULL, NULL, NULL) && Result.nPlatform == CDLIST_PLATFORM_SEGACD && Result.Metadata.szTitle[0]) {
			CopyText(SegaCdInfo.szTitle, CDLIST_TEXT_SIZE, Result.Metadata.szTitle);
		} else {
			CopyText(SegaCdInfo.szTitle, CDLIST_TEXT_SIZE, szFile);
		}
	}

	nSegaCdInfoValid = 1;

	bprintf(PRINT_NORMAL, _T("    Title: %s\n"    ), SegaCdInfo.szTitle);
	bprintf(PRINT_NORMAL, _T("    Shortname: %s\n"), SegaCdInfo.szName);
	if (SegaCdInfo.szYear[0])    bprintf(PRINT_NORMAL, _T("    Year: %s\n"   ), SegaCdInfo.szYear);
	if (SegaCdInfo.szCompany[0]) bprintf(PRINT_NORMAL, _T("    Company: %s\n"), SegaCdInfo.szCompany);

	return nSegaCdInfoValid;
}

TCHAR* SegaCDInfo_Text(INT32 nText)
{
	if (!IsSegaCD() || !nSegaCdInfoValid) {
		return NULL;
	}

	switch (nText) {
		case DRV_FULLNAME:		return SegaCdInfo.szTitle;
		case DRV_NAME:			return SegaCdInfo.szName;
		case DRV_MANUFACTURER:	return SegaCdInfo.szCompany[0] ? SegaCdInfo.szCompany : NULL;
		case DRV_DATE:			return SegaCdInfo.szYear[0] ? SegaCdInfo.szYear : NULL;
	}
	return NULL;
}

void SegaCDInfo_Exit()
{
	memset(&SegaCdInfo, 0, sizeof(SegaCdInfo));
	szSegaCdNVRAM[0] = 0;
	nSegaCdInfoValid = 0;
}
#endif

#ifdef BUILD_PSX
static CDListMetadata PsxCdInfo;
static TCHAR szPsxCdGroup[CDLIST_TEXT_SIZE];
static INT32 nPsxCdInfoValid = 0;

static INT32 IsPsxCD()
{
	return (BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_SONY_PSX_CONSOLE;
}

INT32 PsxCDInfo_Init()
{
	PsxCDInfo_Exit();

	if (!bCDInfoChangingDisc) {
		szCDInfoNVRAMKeep[0] = 0;
	}

	if (!IsPsxCD() || !CDEmuImage[0]) {
		return 0;
	}

	// title: the game list's (else the image's file name); short name: the game list's,
	// else the boot id, else made from the file name
	CDFileTitle(CDEmuImage, PsxCdInfo.szTitle, CDLIST_TEXT_SIZE);

	CDListResult Result;
	memset(&Result, 0, sizeof(Result));
	if (CDListIdentifyEx(CDEmuImage, &Result, CDLIST_IDENTIFY_FAST, NULL, NULL, NULL) && Result.nPlatform == CDLIST_PLATFORM_PSX && Result.Metadata.szName[0]) {
		CopyText(PsxCdInfo.szName, CDLIST_TEXT_SIZE, Result.Metadata.szName);
		if (Result.Metadata.szTitle[0]) {
			CopyText(PsxCdInfo.szTitle,   CDLIST_TEXT_SIZE, Result.Metadata.szTitle);
			CopyText(PsxCdInfo.szYear,    32,               Result.Metadata.szYear);
			CopyText(PsxCdInfo.szCompany, CDLIST_TEXT_SIZE, Result.Metadata.szCompany);
		}
	} else {
		INT32 n = 0;
		for (INT32 i = 0; PsxCdInfo.szTitle[i] && n < 32; i++) {
			TCHAR c = _totlower(PsxCdInfo.szTitle[i]);
			if (c == _T('(') || c == _T('[')) break;
			if ((c >= _T('a') && c <= _T('z')) || (c >= _T('0') && c <= _T('9')))
				PsxCdInfo.szName[n++] = c;
		}
		PsxCdInfo.szName[n] = 0;
		if (n == 0) {
			_tcscpy(PsxCdInfo.szName, _T("unknown"));
		}
	}

	// the discs of a multi-disc game share their memory cards: the group comes from
	// the game list's title ("... (Disc 2)"), else from the file name
	PsxDiscGroup(CDEmuImage, &Result, szPsxCdGroup, CDLIST_TEXT_SIZE);

	nPsxCdInfoValid = 1;

	bprintf(PRINT_NORMAL, _T("    Title: %s\n"    ), PsxCdInfo.szTitle);
	bprintf(PRINT_NORMAL, _T("    Shortname: %s\n"), PsxCdInfo.szName);
	if (szPsxCdGroup[0]) bprintf(PRINT_NORMAL, _T("    Disc group: %s\n"), szPsxCdGroup);

	return nPsxCdInfoValid;
}

TCHAR* PsxCDInfo_Text(INT32 nText)
{
	if (!IsPsxCD() || !nPsxCdInfoValid) {
		return NULL;
	}

	switch (nText) {
		case DRV_FULLNAME:		return PsxCdInfo.szTitle;
		case DRV_NAME:			return PsxCdInfo.szName;
	}
	return NULL;
}

void PsxCDInfo_Exit()
{
	memset(&PsxCdInfo, 0, sizeof(PsxCdInfo));
	szPsxCdGroup[0] = 0;
	nPsxCdInfoValid = 0;
}
#endif

TCHAR* CDInfo_Text(INT32 nText)
{
	static TCHAR szNone[] = _T("NOGAME");
	const INT32 g_type = CDGameType();

	switch (g_type) {
		case CDGAME_NEOGEO:
			return NeoCDInfo_Text(nText);
		case CDGAME_PCE:
			return PceCDInfo_Text(nText);
		case CDGAME_SEGACD:
			return SegaCDInfo_Text(nText);
		case CDGAME_PSX:
			return PsxCDInfo_Text(nText);
		default:
			return szNone;
	}
}

TCHAR *CDInfo_GamePrefix()
{
	static TCHAR buffer[128];

	TCHAR g_sys_prefixes[5][20] = { _T("none_"), _T("ngcd_"), _T("pcecd_"), _T("segacd_"), _T("psx_") };
	const INT32 g_type = CDGameType();

	_stprintf(buffer, _T("%s%s"), g_sys_prefixes[g_type], CDInfo_Text(DRV_NAME));

	return buffer;
}

// name of the nvram file, shared by the discs of a multi-disc game
TCHAR *CDInfo_NVRAMPrefix()
{
	if (szCDInfoNVRAMKeep[0] && nCDInfoNVRAMKeepType == CDGameType()) {
		return szCDInfoNVRAMKeep;
	}

#ifdef BUILD_MEGADRIVE
	if (CDGameType() == CDGAME_SEGACD && nSegaCdInfoValid && szSegaCdNVRAM[0]) {
		static TCHAR buffer[CDLIST_TEXT_SIZE + 8];
		_stprintf(buffer, _T("segacd_%s"), szSegaCdNVRAM);
		return buffer;
	}
#endif

#ifdef BUILD_PSX
	if (CDGameType() == CDGAME_PSX && nPsxCdInfoValid && szPsxCdGroup[0]) {
		static TCHAR buffer[CDLIST_TEXT_SIZE + 8];
		_stprintf(buffer, _T("psx_%s"), szPsxCdGroup);
		return buffer;
	}
#endif

	return CDInfo_GamePrefix();
}

// multi-disc games: discs of the same game share a group name (the nvram group for sega cd)

// group of an image, for the cd system of the running driver
INT32 CDInfo_ImageDiscGroup(const TCHAR* pszPath, TCHAR* pszGroup, UINT32 nGroupLen, TCHAR* pszTitle, UINT32 nTitleLen)
{
	if (pszGroup && nGroupLen) pszGroup[0] = 0;
	if (pszTitle && nTitleLen) pszTitle[0] = 0;

	if (!pszPath || !pszPath[0])
		return 0;

	INT32 nFound = 0;

#ifdef BUILD_MEGADRIVE
	if (CDGameType() == CDGAME_SEGACD) {
		CDImage* pImage = CDImageOpen(pszPath);
		if (!pImage)
			return 0;

		UINT8 sha1s[41] = { 0, };
		if (!CDImageGetTOCSha1(pImage, sha1s)) {
			UINT8 sector[2448] = { 0 };
			INT32 nSize = 0;
			const CDImageTrack* pTrack = FindDataTrack(pImage);
			INT32 bHeader = (pTrack && ReadSector(pImage, pTrack->nIndex1LBA, sector, &nSize) && nSize >= 0x200);
			const sega_cd_game* pGame = FindSegaCDGame(_AtoT((char*)sha1s), bHeader ? sector : NULL);
			if (pGame && pGame->nvram) {
				if (pszGroup) CopyText(pszGroup, nGroupLen, pGame->nvram);
				if (pszTitle) CopyText(pszTitle, nTitleLen, pGame->name);
				nFound = 1;
			}
		}
		CDImageClose(pImage);
	}
#endif

#ifdef BUILD_PSX
	if (CDGameType() == CDGAME_PSX) {
		CDListResult Result;
		memset(&Result, 0, sizeof(Result));
		CDListIdentifyEx(pszPath, &Result, CDLIST_IDENTIFY_FAST, NULL, NULL, NULL);
		if (PsxDiscGroup(pszPath, &Result, pszGroup, nGroupLen)) {
			if (pszTitle) {
				if (Result.nSource == CDLIST_SOURCE_GAMEDB && Result.Metadata.szTitle[0])
					CopyText(pszTitle, nTitleLen, Result.Metadata.szTitle);
				else
					CDFileTitle(pszPath, pszTitle, nTitleLen);
			}
			nFound = 1;
		}
	}
#endif

	return nFound;
}

// group of the running disc, NULL when it isn't part of a multi-disc game
const TCHAR* CDInfo_DiscGroup()
{
#ifdef BUILD_MEGADRIVE
	if (CDGameType() == CDGAME_SEGACD && nSegaCdInfoValid && szSegaCdNVRAM[0]) {
		return szSegaCdNVRAM;
	}
#endif

#ifdef BUILD_PSX
	if (CDGameType() == CDGAME_PSX && nPsxCdInfoValid && szPsxCdGroup[0]) {
		return szPsxCdGroup;
	}
#endif

	return NULL;
}

// puts another disc in the drive, the driver sees the tray being opened and closed.
// the game info follows the new disc, the nvram file stays the one of the session.
INT32 CDInfo_ChangeDisc(const TCHAR* pszPath)
{
	if (!CDEmuIsTraySupported())
		return 1;

	TCHAR szKeep[CDLIST_TEXT_SIZE + 8];
	CopyText(szKeep, CDLIST_TEXT_SIZE + 8, CDInfo_NVRAMPrefix());
	INT32 nType = CDGameType();

	if (CDEmuChangeImage(pszPath))
		return 1;

	bCDInfoChangingDisc = 1;
	switch (nType) {
		case CDGAME_NEOGEO:	NeoCDInfo_Init(); break;
		case CDGAME_PCE:	PceCDInfo_Init(); break;
		case CDGAME_SEGACD:	SegaCDInfo_Init(); break;
		case CDGAME_PSX:	PsxCDInfo_Init(); break;
	}
	bCDInfoChangingDisc = 0;

	CopyText(szCDInfoNVRAMKeep, CDLIST_TEXT_SIZE + 8, szKeep);
	nCDInfoNVRAMKeepType = nType;

	return 0;
}
