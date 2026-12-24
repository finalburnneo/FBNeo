// Burner cheat-file loader
#include "burner.h"
#include "neocdlist.h"
#include <stddef.h>

#if defined(INCLUDE_7Z_SUPPORT)
#undef ARRAY_LENGTH
#include "un7z.h"
#include "Lzma2Dec.h"	// lib7z, also brings in its LzmaDec.h (not the CHDR_ prefixed one in dep/libs/lzma)
#define CHEAT_7Z_SUPPORT
#endif

// GameGenie stuff is handled a little differently..
#define HW_NES ( ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_NES) || ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_FDS) )
#define HW_SNES ( ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_SNES) )
#define HW_GGENIE ( HW_NES || HW_SNES )

// for older gcc compilers on windows...
#ifndef _tcstoll
 #ifdef _tcstoul
   #define _tcstoll _tcstoul
 #else
   #define _tcstoll _tcstol
 #endif
#endif

static CheatInfo* pCurrentCheat = NULL;
static CheatInfo* pPreviousCheat = NULL;

static bool SkipComma(TCHAR** s)
{
	while (**s && **s != _T(',')) {
		(*s)++;
	}

	if (**s == _T(',')) {
		(*s)++;
	}

	if (**s) {
		return true;
	}

	return false;
}

static void CheatError(TCHAR* pszFilename, INT32 nLineNumber, CheatInfo* pCheat, TCHAR* pszInfo, TCHAR* pszLine)
{
#if defined (BUILD_WIN32) || defined (BUILD_QT)
	FBAPopupAddText(PUF_TEXT_NO_TRANSLATE, _T("Cheat file %s is malformed.\nPlease remove or repair the file.\n\n"), pszFilename);
	if (pCheat) {
		FBAPopupAddText(PUF_TEXT_NO_TRANSLATE, _T("Parse error at line %i, in cheat \"%s\".\n"), nLineNumber, pCheat->szCheatName);
	} else {
		FBAPopupAddText(PUF_TEXT_NO_TRANSLATE, _T("Parse error at line %i.\n"), nLineNumber);
	}

	if (pszInfo) {
		FBAPopupAddText(PUF_TEXT_NO_TRANSLATE, _T("Problem:\t%s.\n"), pszInfo);
	}
	if (pszLine) {
		FBAPopupAddText(PUF_TEXT_NO_TRANSLATE, _T("Text:\t%s\n"), pszLine);
	}

	FBAPopupDisplay(PUF_TYPE_ERROR);
#endif

#if defined(BUILD_SDL2)
	printf("Cheat file %s is malformed.\nPlease remove or repair the file.\n\n", pszFilename);
	if (pCheat) {
		printf("Parse error at line %i, in cheat \"%s\".\n", nLineNumber, pCheat->szCheatName);
	} else {
		printf("Parse error at line %i.\n", nLineNumber);
	}

	if (pszInfo) {
		printf("Problem:\t%s.\n", pszInfo);
	}
	if (pszLine) {
		printf("Text:\t%s\n", pszLine);
	}
#endif
}

static TCHAR* getFilenameFromPath(TCHAR* path) {
	if (!path) {
		return NULL;
	}

    TCHAR* filename = path;

    for (TCHAR* p = path; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            filename = p + 1;
        }
    }
    return filename;
}

static void CheatLinkNewNode(TCHAR *szDerp)
{
	// Link new node into the list
	pPreviousCheat = pCurrentCheat;
	pCurrentCheat = (CheatInfo*)malloc(sizeof(CheatInfo));
	if (pCheatInfo == NULL) {
		pCheatInfo = pCurrentCheat;
	}

	memset(pCurrentCheat, 0, sizeof(CheatInfo));
	pCurrentCheat->pPrevious = pPreviousCheat;
	if (pPreviousCheat) {
		pPreviousCheat->pNext = pCurrentCheat;
	}

	// Fill in defaults
	pCurrentCheat->nType = 0;							    // Default to cheat type 0 (apply each frame)
	pCurrentCheat->nStatus = -1;							// Disable cheat
	pCurrentCheat->nDefault = 0;							// Set default option
	pCurrentCheat->bOneShot = 0;							// Set default option (off)
	pCurrentCheat->bWatchMode = 0;							// Set default option (off)

	_tcsncpy (pCurrentCheat->szCheatName, szDerp, QUOTE_MAX);
}

static INT32 ConfigParseFile(TCHAR* pszFilename)
{
#define INSIDE_NOTHING ((TCHAR)(0xFFFF & (1 << ((sizeof(TCHAR) * 8) - 1))))

	TCHAR szLine[8192];
	TCHAR* s;
	TCHAR* t;
	INT32 nLen;
	bool bFirst = true;

	INT32 nLine = 0;
	TCHAR nInside = INSIDE_NOTHING;

	TCHAR* pszReadMode = AdaptiveEncodingReads(pszFilename);
	if (NULL == pszReadMode) pszReadMode = _T("rt");

	FILE* h = _tfopen(pszFilename, pszReadMode);

	TCHAR* pszFileHeading = getFilenameFromPath(pszFilename);
	TCHAR szAlternative[MAX_PATH] = { 0 };

	if (h == NULL) {
		if ((BurnDrvGetFlags() & BDF_CLONE) && BurnDrvGetText(DRV_PARENT)) {
			_stprintf(szAlternative, _T("%s%s.ini"), szAppCheatsPath, BurnDrvGetText(DRV_PARENT));

			pszReadMode = AdaptiveEncodingReads(szAlternative);
			if (NULL == pszReadMode) pszReadMode = _T("rt");

			if (NULL == (h = _tfopen(szAlternative, pszReadMode)))
				return 1;
			pszFileHeading = getFilenameFromPath(szAlternative);
		} else {
			return 1;	// Parent driver
		}
	}

	while (1) {
		if (_fgetts(szLine, 8192, h) == NULL) {
			break;
		}

		nLine++;

		nLen = _tcslen(szLine);

		// Get rid of the linefeed at the end
		while ((nLen > 0) && (szLine[nLen - 1] == 0x0A || szLine[nLen - 1] == 0x0D)) {
			szLine[nLen - 1] = 0;
			nLen--;
		}

		s = szLine;													// Start parsing

		if (s[0] == _T('/') && s[1] == _T('/')) {					// Comment
			continue;
		}

		if ((t = LabelCheck(s, _T("include"))) != 0) {				// Include a file
			s = t;

			TCHAR szFilename[MAX_PATH] = _T("");

			// Read name of the cheat file
			TCHAR* szQuote = NULL;
			QuoteRead(&szQuote, NULL, s);

			_stprintf(szFilename, _T("%s%s.dat"), szAppCheatsPath, szQuote);

			if (ConfigParseFile(szFilename)) {
				_stprintf(szFilename, _T("%s%s.ini"), szAppCheatsPath, szQuote);
				if (ConfigParseFile(szFilename)) {
					CheatError(pszFilename, nLine, NULL, _T("included file doesn't exist"), szLine);
				}
			}

			continue;
		}

		if ((t = LabelCheck(s, _T("cheat"))) != 0) {				// Add new cheat
			s = t;

			// Read cheat name
			TCHAR* szQuote = NULL;
			TCHAR* szEnd = NULL;

			QuoteRead(&szQuote, &szEnd, s);

			s = szEnd;

			if ((t = LabelCheck(s, _T("advanced"))) != 0) {			// Advanced cheat
				s = t;
			}

			SKIP_WS(s);

			if (nInside == _T('{')) {
				CheatError(pszFilename, nLine, pCurrentCheat, _T("missing closing bracket"), NULL);
				break;
			}
#if 0
			if (*s != _T('\0') && *s != _T('{')) {
				CheatError(pszFilename, nLine, NULL, _T("malformed cheat declaration"), szLine);
				break;
			}
#endif
			nInside = *s;

#ifndef __LIBRETRO__
			if (bFirst) {
				TCHAR szHeading[256];
				_stprintf(szHeading, _T("[ Cheats \"%s\" ]"), pszFileHeading);
				CheatLinkNewNode(szHeading);
				bFirst = false;
			}
#endif

			CheatLinkNewNode(szQuote);

			continue;
		}

#ifdef __LIBRETRO__
		_tcsncpy (pCurrentCheat->szCheatFilename, pszFileHeading, QUOTE_MAX);
#endif

		if ((t = LabelCheck(s, _T("type"))) != 0) {					// Cheat type
			if (nInside == INSIDE_NOTHING || pCurrentCheat == NULL) {
				CheatError(pszFilename, nLine, pCurrentCheat, _T("rogue cheat type"), szLine);
				break;
			}
			s = t;

			// Set type
			pCurrentCheat->nType = _tcstol(s, NULL, 0);

			continue;
		}

		if ((t = LabelCheck(s, _T("default"))) != 0) {				// Default option
			if (nInside == INSIDE_NOTHING || pCurrentCheat == NULL) {
				CheatError(pszFilename, nLine, pCurrentCheat, _T("rogue default"), szLine);
				break;
			}
			s = t;

			// Set default option
			pCurrentCheat->nDefault = _tcstol(s, NULL, 0);

			continue;
		}

		INT32 n = _tcstol(s, &t, 0);
		if (t != s) {				   								// New option

			if (nInside == INSIDE_NOTHING || pCurrentCheat == NULL) {
				CheatError(pszFilename, nLine, pCurrentCheat, _T("rogue option"), szLine);
				break;
			}

			// Link a new Option structure to the cheat
			if (n < CHEAT_MAX_OPTIONS) {
				s = t;

				// Read option name
				TCHAR* szQuote = NULL;
				TCHAR* szEnd = NULL;
				if (QuoteRead(&szQuote, &szEnd, s)) {
					CheatError(pszFilename, nLine, pCurrentCheat, _T("option name omitted"), szLine);
					break;
				}
				s = szEnd;

				if (pCurrentCheat->pOption[n] == NULL) {
					pCurrentCheat->pOption[n] = (CheatOption*)malloc(sizeof(CheatOption));
				}
				memset(pCurrentCheat->pOption[n], 0, sizeof(CheatOption));

				memcpy(pCurrentCheat->pOption[n]->szOptionName, szQuote, QUOTE_MAX * sizeof(TCHAR));

				INT32 nCurrentAddress = 0;
				bool bOK = true;
				while (nCurrentAddress < CHEAT_MAX_ADDRESS) {
					INT32 nCPU = 0, nValue = 0;
					UINT32 nAddress = 0;

					if (SkipComma(&s)) {
						if (HW_GGENIE) {
							t = s;
							INT32 newlen = 0;
#if defined(BUILD_WIN32)
							for (INT32 z = 0; z < lstrlen(t); z++) {
#else
							for (INT32 z = 0; z < strlen(t); z++) {
#endif
								char c = toupper((char)*s);
								if ( ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c == '-' || c == ':')) && newlen < 10)
									pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].szGenieCode[newlen++] = c;
								s++;
								if (*s == _T(',')) break;
							}
							nAddress = 0xffff; // nAddress not used, but needs to be nonzero (NES/Game Genie)
						} else {
							nCPU = _tcstol(s, &t, 0);		// CPU number
							if (t == s) {
								CheatError(pszFilename, nLine, pCurrentCheat, _T("CPU number omitted"), szLine);
								bOK = false;
								break;
							}
							s = t;

							SkipComma(&s);
							nAddress = _tcstoll(s, &t, 0);	// Address
							if (t == s) {
								bOK = false;
								CheatError(pszFilename, nLine, pCurrentCheat, _T("address omitted"), szLine);
								break;
							}
							s = t;

							SkipComma(&s);
							nValue = _tcstol(s, &t, 0);		// Value
							if (t == s) {
								bOK = false;
								CheatError(pszFilename, nLine, pCurrentCheat, _T("value omitted"), szLine);
								break;
							}
						}
					} else {
						if (nCurrentAddress) {			// Only the first option is allowed no address
							break;
						}
						if (n) {
							bOK = false;
							CheatError(pszFilename, nLine, pCurrentCheat, _T("CPU / address / value omitted"), szLine);
							break;
						}
					}

					pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nCPU = nCPU;
					pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nAddress = nAddress;
					pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nValue = nValue;
					nCurrentAddress++;
				}

				if (!bOK) {
					break;
				}

			}

			continue;
		}

		SKIP_WS(s);
		if (*s == _T('}')) {
			if (nInside != _T('{')) {
				CheatError(pszFilename, nLine, pCurrentCheat, _T("missing opening bracket"), NULL);
				break;
			}

			nInside = INSIDE_NOTHING;
		}

		// Line isn't (part of) a valid cheat
#if 0
		if (*s) {
			CheatError(pszFilename, nLine, NULL, _T("rogue line"), szLine);
			break;
		}
#endif

	}

	if (h) {
		fclose(h);
	}

	return 0;
}


//TODO: make cross platform
static INT32 ConfigParseNebulaFile(TCHAR* pszFilename)
{
	TCHAR* pszReadMode = AdaptiveEncodingReads(pszFilename);
	if (NULL == pszReadMode) pszReadMode = _T("rt");

	FILE *fp = _tfopen(pszFilename, pszReadMode);
	TCHAR* pszFileHeading = getFilenameFromPath(pszFilename);
	TCHAR szAlternative[MAX_PATH] = { 0 };
	if (fp == NULL) {
		if ((BurnDrvGetFlags() & BDF_CLONE) && BurnDrvGetText(DRV_PARENT)) {
			_stprintf(szAlternative, _T("%s%s.dat"), szAppCheatsPath, BurnDrvGetText(DRV_PARENT));

			pszReadMode = AdaptiveEncodingReads(szAlternative);
			if (NULL == pszReadMode) pszReadMode = _T("rt");

			if (NULL == (fp = _tfopen(szAlternative, pszReadMode)))
				return 1;
			pszFileHeading = getFilenameFromPath(szAlternative);
		} else {
			return 1;	// Parent driver
		}
	}

	INT32 nLen;
	INT32 i, j, n = 0;
	TCHAR tmp[32];
	TCHAR szLine[1024];
	bool bFirst = true;

	while (1)
	{
		if (_fgetts(szLine, 1024, fp) == NULL)
			break;

		nLen = _tcslen(szLine);

		if (nLen < 3 || szLine[0] == '[') continue;

		if (!_tcsncmp (_T("Name="), szLine, 5))
		{
			n = 0;

#ifndef __LIBRETRO__
			if (bFirst) {
				TCHAR szHeading[256];
				_stprintf(szHeading, _T("[ Cheats \"%s\" (Nebula) ]"), pszFileHeading);
				CheatLinkNewNode(szHeading);
				bFirst = false;
			}
#endif

			CheatLinkNewNode(szLine + 5);

			pCurrentCheat->szCheatName[nLen-6] = '\0';

			continue;
		}

#ifdef __LIBRETRO__
		_tcsncpy (pCurrentCheat->szCheatFilename, pszFileHeading, QUOTE_MAX);
#endif

		if (!_tcsncmp (_T("Default="), szLine, 8) && n >= 0)
		{
			_tcsncpy (tmp, szLine + 8, nLen-9);
			tmp[nLen-9] = '\0';
#if defined(BUILD_WIN32)
			_stscanf (tmp, _T("%d"), &(pCurrentCheat->nDefault));
#else
			sscanf (tmp, _T("%d"), &(pCurrentCheat->nDefault));
#endif
			continue;
		}


		i = 0, j = 0;
		while (i < nLen)
		{
			if (szLine[i] == '=' && i < 4) j = i+1;
			if (szLine[i] == ',' || szLine[i] == '\r' || szLine[i] == '\n')
			{
				if (pCurrentCheat->pOption[n] == NULL) {
					pCurrentCheat->pOption[n] = (CheatOption*)malloc(sizeof(CheatOption));
				}
				memset(pCurrentCheat->pOption[n], 0, sizeof(CheatOption));

				_tcsncpy (pCurrentCheat->pOption[n]->szOptionName, szLine + j, QUOTE_MAX * sizeof(TCHAR));
				pCurrentCheat->pOption[n]->szOptionName[i-j] = '\0';

				i++; j = i;
				break;
			}
			i++;
		}

		INT32 nAddress = -1, nValue = 0, nCurrentAddress = 0;
		while (nCurrentAddress < CHEAT_MAX_ADDRESS)
		{
			if (i == nLen) break;

			if (szLine[i] == ',' || szLine[i] == '\r' || szLine[i] == '\n')
			{
				_tcsncpy (tmp, szLine + j, i-j);
				tmp[i-j] = '\0';

				if (nAddress == -1) {
#if defined(BUILD_WIN32)
					_stscanf (tmp, _T("%x"), &nAddress);
#else
					sscanf (tmp, _T("%x"), &nAddress);
#endif
				} else {
#if defined(BUILD_WIN32)
					_stscanf (tmp, _T("%x"), &nValue);
#else
					sscanf (tmp, _T("%x"), &nValue);
#endif

					pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nCPU = 0; 	// Always
					pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nAddress = nAddress ^ 1;
					pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nValue = nValue;
					nCurrentAddress++;

					nAddress = -1;
					nValue = 0;
				}
				j = i+1;
			}
			i++;
		}
		n++;
	}

	fclose (fp);

	return 0;
}

#define IS_MIDWAY ((BurnDrvGetHardwareCode() & HARDWARE_PREFIX_MIDWAY) == HARDWARE_PREFIX_MIDWAY)

static INT32 ConfigParseMAMEFile_internal(FILE *fz, const TCHAR *pszFileHeading, const TCHAR *name)
{
#define AddressInfo()	\
	INT32 k = (flags >> 20) & 3;	\
	INT32 cpu = (flags >> 24) & 0x1f; \
	if ((flags & 0xf0000000) == 0x80000000) cpu = (flags >> 26) & 3; \
	if (cpu > 3) cpu = 0; \
	for (INT32 i = 0; i < k+1; i++) {	\
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nCPU = cpu;	\
		if ((flags & 0xf0000000) == 0x80000000) { \
			pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].bRelAddress = 1; \
			pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nRelAddressOffset = nAttrib; \
			pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nRelAddressBits = (flags & 0x3000000) >> 24; \
		} \
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nAddress = (pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].bRelAddress) ? nAddress : nAddress + i;	\
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nExtended = nAttrib; \
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nValue = (nValue >> ((k*8)-(i*8))) & 0xff;	\
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nMask = (nAttrib >> ((k*8)-(i*8))) & 0xff;	\
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nMultiByte = i;	\
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nTotalByte = k+1;	\
		nCurrentAddress++;	\
	}	\

#define AddressInfoGameGenie() { \
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nTotalByte = 1;	\
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nAddress = 0xffff; \
		strcpy(pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].szGenieCode, szGGenie); \
		nCurrentAddress++;	\
	}

#define OptionName(a)	\
	if (pCurrentCheat->pOption[n] == NULL) {						\
		pCurrentCheat->pOption[n] = (CheatOption*)malloc(sizeof(CheatOption));		\
	}											\
	memset(pCurrentCheat->pOption[n], 0, sizeof(CheatOption));				\
	_tcsncpy (pCurrentCheat->pOption[n]->szOptionName, a, QUOTE_MAX * sizeof(TCHAR));	\

#define tmpcpy(a)	\
	_tcsncpy (tmp, szLine + c0[a] + 1, c0[a+1] - (c0[a]+1));	\
	tmp[c0[a+1] - (c0[a]+1)] = '\0';				\

	TCHAR tmp[256];
	TCHAR tmp2[256];
	TCHAR gName[64];
	TCHAR szLine[1024];
	char szGGenie[128] = { 0, };

	INT32 nLen;
	INT32 n = 0;
	INT32 menu = 0;
	INT32 nFound = 0;
	INT32 nCurrentAddress = 0;
	UINT32 flags = 0;
	UINT32 nAddress = 0;
	UINT32 nValue = 0;
	UINT32 nAttrib = 0;
	bool bFirst = true;

	_stprintf(gName, _T(":%s:"), name);

	while (1)
	{
		if (_fgetts(szLine, 1024, fz) == NULL)
			break;

		nLen = _tcslen (szLine);

		if (szLine[0] == ';') continue;

		/*
		 // find the cheat flags & 0x80000000 cheats (for debugging) -dink
		 int derpy = 0;
		 for (INT32 i = 0; i < nLen; i++) {
		 	if (szLine[i] == ':') {
		 		derpy++;
		 		if (derpy == 2 && szLine[i+1] == '8') {
					bprintf(0, _T("%s\n"), szLine);
				}
			}
		}
		*/

#if defined(BUILD_WIN32)
		if (_tcsncmp (szLine, gName, lstrlen(gName))) {
#else
		if (_tcsncmp (szLine, gName, strlen(gName))) {
#endif
			if (nFound) break;
			else continue;
		}

		if (_tcsstr(szLine, _T("----:REASON"))) {
			// reason to leave!
			break;
		}

		nFound = 1;

		INT32 c0[16], c1 = 0;					// find colons / break
		for (INT32 i = 0; i < nLen; i++)
			if (szLine[i] == ':' || szLine[i] == '\r' || szLine[i] == '\n')
				c0[c1++] = i;

		tmpcpy(1);						// control flags
#if defined(BUILD_WIN32)
		_stscanf (tmp, _T("%x"), &flags);
#else
		sscanf (tmp, _T("%x"), &flags);
#endif

		tmpcpy(2);						// cheat address
#if defined(BUILD_WIN32)
		_stscanf (tmp, _T("%x"), &nAddress);
		strcpy(szGGenie, TCHARToANSI(tmp, NULL, 0));
#else
		sscanf (tmp, _T("%x"), &nAddress);
		strcpy(szGGenie, tmp);
#endif

		tmpcpy(3);						// cheat value
#if defined(BUILD_WIN32)
		_stscanf (tmp, _T("%x"), &nValue);
#else
		sscanf (tmp, _T("%x"), &nValue);
#endif

		tmpcpy(4);						// cheat attribute
#if defined(BUILD_WIN32)
		_stscanf (tmp, _T("%x"), &nAttrib);
#else
		sscanf (tmp, _T("%x"), &nAttrib);
#endif

		tmpcpy(5);						// cheat name

		// & 0x4000 = don't add to list
		// & 0x0800 = BCD
		if (flags & 0x00004800) continue;			// skip various cheats (unhandled methods at this time)

		if ((flags & 0xff000000) == 0x39000000 && IS_MIDWAY) {
			nAddress |= 0xff800000 >> 3; // 0x39 = address is relative to system's ROM block, only midway uses this kinda cheats
		}

		if ( flags & 0x00008000 || (flags & 0x00010000 && !menu)) { // Linked cheat "(2/2) etc.."
			if (nCurrentAddress < CHEAT_MAX_ADDRESS) {
				if (HW_GGENIE) {
					AddressInfoGameGenie();
				} else {
					AddressInfo();
				}
			}

			continue;
		}

		if (~flags & 0x00010000) {
			n = 0;
			menu = 0;
			nCurrentAddress = 0;

#ifndef __LIBRETRO__
			if (bFirst) {
				TCHAR szHeading[256];
				_stprintf(szHeading, _T("[ Cheats \"%s\" ]"), pszFileHeading);
				CheatLinkNewNode(szHeading);
				bFirst = false;
			}
#endif

			CheatLinkNewNode(tmp);

#ifdef __LIBRETRO__
			_tcsncpy (pCurrentCheat->szCheatFilename, pszFileHeading, QUOTE_MAX);
#endif

#if defined(BUILD_WIN32)
			if (lstrlen(tmp) <= 0 || flags == 0x60000000) {
#else
			if (strlen(tmp) <= 0 || flags == 0x60000000) {
#endif
				n++;
				continue;
			}

			OptionName(_T("Disabled"));

			if (nAddress || HW_GGENIE) {
				if ((flags & 0x80018) == 0 && nAttrib != 0xffffffff) {
					pCurrentCheat->bWriteWithMask = 1; // nAttrib field is the mask
				}
				if (flags & 0x1) {
					pCurrentCheat->bOneShot = 1; // apply once and stop
				}
				if (flags & 0x2) {
					pCurrentCheat->bWaitForModification = 1; // wait for modification before changing
				}
				if (flags & 0x80000) {
					pCurrentCheat->bWaitForModification = 2; // check address against extended field before changing
				}
				if (flags & 0x800000) {
					pCurrentCheat->bRestoreOnDisable = 1; // restore previous value on disable
				}
				if (flags & 0x3000) {
					pCurrentCheat->nPrefillMode = (flags & 0x3000) >> 12;
				}
				if ((flags & 0x6) == 0x6) {
					pCurrentCheat->bWatchMode = 1; // display value @ address
				}
				if (flags & 0x100) { // add options
					INT32 nTotal = nValue + 1;
					INT32 nPlus1 = (flags & 0x200) ? 1 : 0; // displayed value +1?
					INT32 nStartValue = (flags & 0x400) ? 1 : 0; // starting value

					//bprintf(0, _T("adding .. %X. options\n"), nTotal);
					if (nTotal > 0xff) continue; // bad entry (roughrac has this)
					for (nValue = nStartValue; nValue < nTotal; nValue++) {
#if defined(UNICODE)
						swprintf(tmp2, L"# %d.", nValue + nPlus1);
#else
						sprintf(tmp2, _T("# %d."), nValue + nPlus1);
#endif
						n++;
						nCurrentAddress = 0;
						OptionName(tmp2);
						if (HW_GGENIE) {
							AddressInfoGameGenie();
						} else {
							AddressInfo();
						}
					}
				} else {
					n++;
					OptionName(tmp);
					if (HW_GGENIE) {
						AddressInfoGameGenie();
					} else {
						AddressInfo();
					}
				}
			} else {
				menu = 1;
			}

			continue;
		}

		if ( flags & 0x00010000 && menu) {
			n++;
			nCurrentAddress = 0;

			if ((flags & 0x80018) == 0 && nAttrib != 0xffffffff) {
				pCurrentCheat->bWriteWithMask = 1; // nAttrib field is the mask
			}
			if (flags & 0x1) {
				pCurrentCheat->bOneShot = 1; // apply once and stop
			}
			if (flags & 0x2) {
				pCurrentCheat->bWaitForModification = 1; // wait for modification before changing
			}
			if (flags & 0x80000) {
				pCurrentCheat->bWaitForModification = 2; // check address against extended field before changing
			}
			if (flags & 0x800000) {
				pCurrentCheat->bRestoreOnDisable = 1; // restore previous value on disable
			}
			if (flags & 0x3000) {
				pCurrentCheat->nPrefillMode = (flags & 0x3000) >> 12;
			}
			if ((flags & 0x6) == 0x6) {
				pCurrentCheat->bWatchMode = 1; // display value @ address
			}

			OptionName(tmp);
			if (HW_GGENIE) {
				AddressInfoGameGenie();
			} else {
				AddressInfo();
			}

			continue;
		}
	}

	// if no cheat was found, don't return success code
	if (pCurrentCheat == NULL) return 1;

	return 0;
}

static INT32 ConfigParseMAMEFile(int is_wayder)
{
	TCHAR szFileName[MAX_PATH] = _T("");

	if (is_wayder) {
		if (HW_NES || HW_SNES) return 1;
		_stprintf(szFileName, _T("%swayder_cheat.dat"), szAppCheatsPath);
	} else {
		if (HW_NES) {
			_stprintf(szFileName, _T("%scheatnes.dat"), szAppCheatsPath);
		} else if (HW_SNES) {
			_stprintf(szFileName, _T("%scheatsnes.dat"), szAppCheatsPath);
		} else {
			_stprintf(szFileName, _T("%scheat.dat"), szAppCheatsPath);
		}
	}

	TCHAR* pszReadMode = AdaptiveEncodingReads(szFileName);
	if (NULL == pszReadMode) pszReadMode = _T("rt");

	FILE *fz = _tfopen(szFileName, pszReadMode);
	TCHAR* pszFileHeading = getFilenameFromPath(szFileName);

	INT32 ret = 1;

	if (fz) {
		ret = ConfigParseMAMEFile_internal(fz, pszFileHeading, BurnDrvGetText(DRV_NAME));
		// let's try using parent entry as a fallback if no cheat was found for this romset
		if (ret && (BurnDrvGetFlags() & BDF_CLONE) && BurnDrvGetText(DRV_PARENT)) {
			fseek(fz, 0, SEEK_SET);
			ret = ConfigParseMAMEFile_internal(fz, pszFileHeading, BurnDrvGetText(DRV_PARENT));
		}

		fclose(fz);
	}

	return ret;
}

static int encodeNES(int address, int value, int compare, char *result) {
	const char ALPHABET_NES[2][16+1] = { { "APZLGITYEOXUKSVN" }, { "apzlgityeoxuksvn" } };

	bool address_lower = !(address & 0x8000);

	unsigned int genie = ((value & 0x80) >> 4) | (value & 0x7);
    unsigned int temp = ((address & 0x80) >> 4) | ((value & 0x70) >> 4);
	genie <<= 4;
	genie |= temp;

	temp = (address & 0x70) >> 4;

	if (compare != -1) {
		temp |= 0x8;
	}

	genie <<= 4;
	genie |= temp;

	temp = (address & 0x8) | ((address & 0x7000) >> 12);
	genie <<= 4;
	genie |= temp;

	temp = ((address & 0x800) >> 8) | (address & 0x7);
	genie <<= 4;
	genie |= temp;

	if (compare != -1) {

		temp = (compare & 0x8) | ((address & 0x700) >> 8);
		genie <<= 4;
		genie |= temp;

		temp = ((compare & 0x80) >> 4) | (compare & 0x7);
		genie <<= 4;
		genie |= temp;

		temp = (value & 0x8) | ((compare & 0x70) >> 4);
		genie <<= 4;
		genie |= temp;
	} else {
		temp = (value & 0x8) | ((address & 0x700) >> 8);
		genie <<= 4;
		genie |= temp;
	}

	result[6] = result[7] = result[8] = 0;

	for (int i = 0; i < ((compare != -1) ? 8 : 6); i++) {
		result[((compare != -1) ? 8 : 6) - 1 - i] = ALPHABET_NES[address_lower][(genie >> (i * 4)) & 0xF];
	}

	return 0;
}

// VirtuaNES .vct format
static INT32 ConfigParseVCT(TCHAR* pszFilename)
{
#define AddressInfoGameGenie() { \
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nTotalByte = 1;	\
		pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].nAddress = 0xffff; \
		strcpy(pCurrentCheat->pOption[n]->AddressInfo[nCurrentAddress].szGenieCode, szGGenie); \
		nCurrentAddress++;	\
	}

#define OptionName(a)	\
	if (pCurrentCheat->pOption[n] == NULL) {						\
		pCurrentCheat->pOption[n] = (CheatOption*)malloc(sizeof(CheatOption));		\
	}											\
	memset(pCurrentCheat->pOption[n], 0, sizeof(CheatOption));				\
	_tcsncpy (pCurrentCheat->pOption[n]->szOptionName, a, QUOTE_MAX * sizeof(TCHAR));	\

#define tmpcpy(a)	\
	_tcsncpy (tmp, szLine + c0[a] + 1, c0[a+1] - (c0[a]+1));	\
	tmp[c0[a+1] - (c0[a]+1)] = '\0';				\

	TCHAR tmp[256];
	TCHAR szLine[1024];
	char szGGenie[256] = { 0, };

	INT32 nLen;
	INT32 n = 0;
	INT32 nCurrentAddress = 0;

	bool bFirst = true;

	TCHAR* pszReadMode = AdaptiveEncodingReads(pszFilename);
	if (NULL == pszReadMode) pszReadMode = _T("rt");

	FILE* h = _tfopen(pszFilename, pszReadMode);
	TCHAR* pszFileHeading = getFilenameFromPath(pszFilename);
	TCHAR szAlternative[MAX_PATH] = { 0 };
	if (h == NULL) {
		if ((BurnDrvGetFlags() & BDF_CLONE) && BurnDrvGetText(DRV_PARENT)) {
			_stprintf(szAlternative, _T("%s%s.vct"), szAppCheatsPath, BurnDrvGetText(DRV_PARENT));

			pszReadMode = AdaptiveEncodingReads(szAlternative);
			if (NULL == pszReadMode) pszReadMode = _T("rt");

			if (NULL == (h = _tfopen(szAlternative, pszReadMode)))
				return 1;
			pszFileHeading = getFilenameFromPath(szAlternative);
		} else {
			return 1;	// Parent driver
		}
	}


	while (1)
	{
		if (_fgetts(szLine, 1024, h) == NULL)
			break;

		nLen = _tcslen (szLine);

		if (szLine[0] == ';') continue;

		INT32 c0[16], c1 = 0, cprev = 0; // find columns / break
		for (INT32 i = 0; i < nLen; i++)
			if ((szLine[i] == ' ' && c1 < 2) || szLine[i] == '\t' || szLine[i] == '\r' || szLine[i] == '\n')
			{
				if (cprev + 1 != i) c0[c1++] = i;
				cprev = i;
			}

		tmpcpy(0);
		strcpy(szGGenie, TCHARToANSI(tmp, NULL, 0));
		szGGenie[255] = '\0';
		tmpcpy(1);

		if (HW_GGENIE) {
			//szGGenie "0077-01-FF" or "0077-04-80808080"
			char temp2[256] = { 0, };
			UINT32 fAddr = 0;
			UINT32 fCount = 0;
			UINT32 fAttr = 0; // always = 0, oneshot = 1, greater = 2 (mem[addr] > bytes), less = 3 (mem[addr] < bytes)
			UINT32 fBytes = 0;

			strcpy(temp2, szGGenie);

			// split up "0077-01-FF" format: "address-[attribute][bytecount]-bytes_to_program"
			char *tok = strtok(temp2, "-");
			if (!tok) continue;
			sscanf(tok, "%x", &fAddr);

			tok = strtok(NULL, "-");
			if (!tok) continue;
			sscanf(tok, "%x", &fCount);
			fAttr = (fCount & 0x30) >> 4;
			fCount &= 0x07;
			if (fCount < 1 || fCount > 4) fCount = 1;

			tok = strtok(NULL, "-");
			if (!tok) continue;
			sscanf(tok, "%x", &fBytes);

			//bprintf(0, _T(".vct: addr[%x] count[%x] bytes[%x]\n"), fAddr, fCount, fBytes);

#ifndef __LIBRETRO__
			if (bFirst) {
				TCHAR szHeading[256];
				_stprintf(szHeading, _T("[ Cheats \"%s\" ]"), pszFileHeading);
				CheatLinkNewNode(szHeading);
				bFirst = false;
			}
#endif

			// -- add to cheat engine --
			n = 0;
			nCurrentAddress = 0;

			CheatLinkNewNode(tmp);

#ifdef __LIBRETRO__
			_tcsncpy (pCurrentCheat->szCheatFilename, pszFileHeading, QUOTE_MAX);
#endif

			OptionName(_T("Disabled"));
			n++;
			OptionName(_T("Enabled"));

			for (int i = 0; i < fCount; i++) {
				memset(szGGenie, 0, sizeof(szGGenie));
				encodeNES(fAddr + i, fBytes >> (i*8), -1, szGGenie);
				INT32 cLen = strlen(szGGenie);
				szGGenie[cLen] = '0' + fAttr; // append the attribute to the end of the GameGenie code (handled in drv/nes/nes.cpp)
				AddressInfoGameGenie();
			}
		}

		continue;
	}

	// if no cheat was found, don't return success code
	if (pCurrentCheat == NULL) return 1;

	return 0;
}


// MAME xml cheats (cheat.7z from https://www.mamecheat.co.uk/, or loose .xml files in the cheats folder)
//
// <mamecheat version="1">
//   <cheat desc="Infinite Time">
//     <parameter min="1" max="6" step="1"/>  or  <parameter><item value="0x00">Normal</item></parameter>
//     <script state="on|off|run|change">
//       <action condition="expr">expr</action>
//       <output format="%02X"><argument count="1">expr</argument></output>
//     </script>
//   </cheat>
// </mamecheat>
//
// The scripts are compiled and run by the cheat engine (burn/cheat.cpp), this side
// finds the file, parses the xml and builds the cheat list / options for the UI.

#define CHEAT_XML_MAX_SIZE		(16 * 1024 * 1024)

// libretro turns the cheats into core options, which hold up to 128 values
// (RETRO_NUM_CORE_OPTION_VALUES_MAX), cheats with more are left out of the list there
#ifdef __LIBRETRO__
#define CHEAT_XML_MAX_OPTIONS	127
#else
#define CHEAT_XML_MAX_OPTIONS	CHEAT_MAX_OPTIONS
#endif

struct CheatXmlAttr {
	char* pszName;
	char* pszValue;
};

struct CheatXmlNode {
	char* pszName;
	CheatXmlAttr* pAttr;
	INT32 nAttrs;
	char* pszText;
	CheatXmlNode* pChild;
	CheatXmlNode* pLastChild;
	CheatXmlNode* pNext;
};

static void CheatXmlFree(CheatXmlNode* pNode)
{
	while (pNode) {
		CheatXmlNode* pNext = pNode->pNext;

		CheatXmlFree(pNode->pChild);
		for (INT32 i = 0; i < pNode->nAttrs; i++) {
			free(pNode->pAttr[i].pszName);
			free(pNode->pAttr[i].pszValue);
		}
		free(pNode->pAttr);
		free(pNode->pszName);
		free(pNode->pszText);
		free(pNode);

		pNode = pNext;
	}
}

static void CheatXmlPutUtf8(char** pp, UINT32 c)
{
	char* p = *pp;
	if (c < 0x80) {
		*p++ = c;
	} else if (c < 0x800) {
		*p++ = 0xc0 | (c >> 6);
		*p++ = 0x80 | (c & 0x3f);
	} else if (c < 0x10000) {
		*p++ = 0xe0 | (c >> 12);
		*p++ = 0x80 | ((c >> 6) & 0x3f);
		*p++ = 0x80 | (c & 0x3f);
	} else {
		*p++ = 0xf0 | (c >> 18);
		*p++ = 0x80 | ((c >> 12) & 0x3f);
		*p++ = 0x80 | ((c >> 6) & 0x3f);
		*p++ = 0x80 | (c & 0x3f);
	}
	*pp = p;
}

// copies nLen chars, resolving entities (the result is never longer than the source)
static char* CheatXmlDecode(const char* s, INT32 nLen)
{
	char* pszOut = (char*)malloc(nLen + 1);
	if (pszOut == NULL) return NULL;

	char* d = pszOut;
	const char* e = s + nLen;

	while (s < e) {
		if (*s != '&') {
			*d++ = *s++;
			continue;
		}

		const char* pSemi = s;
		while (pSemi < e && *pSemi != ';' && pSemi - s < 12) pSemi++;

		if (pSemi >= e || *pSemi != ';') {
			*d++ = *s++;
			continue;
		}

		INT32 nEnt = (INT32)(pSemi - s - 1);
		const char* pEnt = s + 1;

		if (nEnt == 2 && strncmp(pEnt, "lt", 2) == 0) *d++ = '<';
		else if (nEnt == 2 && strncmp(pEnt, "gt", 2) == 0) *d++ = '>';
		else if (nEnt == 3 && strncmp(pEnt, "amp", 3) == 0) *d++ = '&';
		else if (nEnt == 4 && strncmp(pEnt, "quot", 4) == 0) *d++ = '"';
		else if (nEnt == 4 && strncmp(pEnt, "apos", 4) == 0) *d++ = '\'';
		else if (nEnt > 1 && pEnt[0] == '#') {
			UINT32 c = (pEnt[1] == 'x' || pEnt[1] == 'X') ? strtoul(pEnt + 2, NULL, 16) : strtoul(pEnt + 1, NULL, 10);
			if (c == 0 || c > 0x10ffff) c = '?';
			CheatXmlPutUtf8(&d, c);
		} else {
			// unknown entity, keep it as it is
			memcpy(d, s, pSemi - s + 1);
			d += pSemi - s + 1;
		}

		s = pSemi + 1;
	}

	*d = 0;
	return pszOut;
}

static void CheatXmlAppendText(CheatXmlNode* pNode, const char* s, INT32 nLen, INT32 bDecode)
{
	if (nLen <= 0) return;

	char* pszText = bDecode ? CheatXmlDecode(s, nLen) : NULL;
	if (!bDecode) {
		pszText = (char*)malloc(nLen + 1);
		if (pszText) {
			memcpy(pszText, s, nLen);
			pszText[nLen] = 0;
		}
	}
	if (pszText == NULL) return;

	if (pNode->pszText == NULL) {
		pNode->pszText = pszText;
		return;
	}

	INT32 nOld = strlen(pNode->pszText);
	char* pszNew = (char*)realloc(pNode->pszText, nOld + strlen(pszText) + 1);
	if (pszNew) {
		strcpy(pszNew + nOld, pszText);
		pNode->pszText = pszNew;
	}
	free(pszText);
}

static INT32 CheatXmlIsNameChar(char c)
{
	return isalnum((UINT8)c) || c == '_' || c == '-' || c == ':' || c == '.' || (UINT8)c >= 0x80;
}

// Small non-validating xml reader, enough for MAME cheat files
static CheatXmlNode* CheatXmlParse(const char* pszText)
{
	CheatXmlNode* pStack[64];
	INT32 nDepth = 0;

	CheatXmlNode* pRoot = (CheatXmlNode*)calloc(1, sizeof(CheatXmlNode));
	if (pRoot == NULL) return NULL;
	pStack[0] = pRoot;

	const char* p = pszText;

	// utf-8 byte order mark
	if ((UINT8)p[0] == 0xef && (UINT8)p[1] == 0xbb && (UINT8)p[2] == 0xbf) p += 3;

	while (*p) {
		if (*p != '<') {
			const char* s = p;
			while (*p && *p != '<') p++;
			CheatXmlAppendText(pStack[nDepth], s, (INT32)(p - s), 1);
			continue;
		}

		if (strncmp(p, "<!--", 4) == 0) {
			const char* e = strstr(p + 4, "-->");
			if (e == NULL) break;
			p = e + 3;
			continue;
		}

		if (strncmp(p, "<![CDATA[", 9) == 0) {
			const char* e = strstr(p + 9, "]]>");
			if (e == NULL) break;
			CheatXmlAppendText(pStack[nDepth], p + 9, (INT32)(e - (p + 9)), 0);
			p = e + 3;
			continue;
		}

		if (p[1] == '?') {
			const char* e = strstr(p + 2, "?>");
			if (e == NULL) break;
			p = e + 2;
			continue;
		}

		if (p[1] == '!') {
			const char* e = strchr(p + 2, '>');
			if (e == NULL) break;
			p = e + 1;
			continue;
		}

		if (p[1] == '/') {
			const char* e = strchr(p + 2, '>');
			if (e == NULL) break;
			if (nDepth > 0) nDepth--;
			p = e + 1;
			continue;
		}

		// start tag
		p++;
		const char* s = p;
		while (CheatXmlIsNameChar(*p)) p++;
		if (p == s) {
			// stray '<', treat it as text
			CheatXmlAppendText(pStack[nDepth], "<", 1, 0);
			continue;
		}

		CheatXmlNode* pNode = (CheatXmlNode*)calloc(1, sizeof(CheatXmlNode));
		if (pNode == NULL) break;
		pNode->pszName = CheatXmlDecode(s, (INT32)(p - s));

		CheatXmlNode* pParent = pStack[nDepth];
		if (pParent->pLastChild) {
			pParent->pLastChild->pNext = pNode;
		} else {
			pParent->pChild = pNode;
		}
		pParent->pLastChild = pNode;

		INT32 bClosed = 0;

		while (*p) {
			while (*p && isspace((UINT8)*p)) p++;

			if (*p == '>') {
				p++;
				break;
			}
			if (p[0] == '/' && p[1] == '>') {
				p += 2;
				bClosed = 1;
				break;
			}

			const char* pName = p;
			while (CheatXmlIsNameChar(*p)) p++;
			INT32 nNameLen = (INT32)(p - pName);
			if (nNameLen == 0) {
				p++; // junk inside the tag
				continue;
			}

			while (*p && isspace((UINT8)*p)) p++;
			if (*p != '=') continue; // attribute without a value

			p++;
			while (*p && isspace((UINT8)*p)) p++;

			char cQuote = *p;
			const char* pValue;
			INT32 nValueLen;
			if (cQuote == '"' || cQuote == '\'') {
				p++;
				pValue = p;
				while (*p && *p != cQuote) p++;
				nValueLen = (INT32)(p - pValue);
				if (*p) p++;
			} else {
				pValue = p;
				while (*p && !isspace((UINT8)*p) && *p != '>' && *p != '/') p++;
				nValueLen = (INT32)(p - pValue);
			}

			CheatXmlAttr* pNewAttr = (CheatXmlAttr*)realloc(pNode->pAttr, (pNode->nAttrs + 1) * sizeof(CheatXmlAttr));
			if (pNewAttr == NULL) continue;
			pNode->pAttr = pNewAttr;
			pNode->pAttr[pNode->nAttrs].pszName = CheatXmlDecode(pName, nNameLen);
			pNode->pAttr[pNode->nAttrs].pszValue = CheatXmlDecode(pValue, nValueLen);
			pNode->nAttrs++;
		}

		if (!bClosed && nDepth < 63) {
			pStack[++nDepth] = pNode;
		}
	}

	return pRoot;
}

static const char* CheatXmlAttrib(CheatXmlNode* pNode, const char* pszName)
{
	for (INT32 i = 0; i < pNode->nAttrs; i++) {
		if (pNode->pAttr[i].pszName && strcmp(pNode->pAttr[i].pszName, pszName) == 0) {
			return pNode->pAttr[i].pszValue;
		}
	}
	return NULL;
}

static CheatXmlNode* CheatXmlChild(CheatXmlNode* pNode, const char* pszName)
{
	for (CheatXmlNode* pChild = pNode->pChild; pChild; pChild = pChild->pNext) {
		if (pChild->pszName && strcmp(pChild->pszName, pszName) == 0) return pChild;
	}
	return NULL;
}

// MAME's xml integer rules: "$" or "0x" is hex, "#" or plain is decimal
static INT64 CheatXmlInt(const char* s, INT64 nDefault, INT32* pbHex)
{
	if (pbHex) *pbHex = 0;
	if (s == NULL) return nDefault;

	while (*s && isspace((UINT8)*s)) s++;

	INT32 bNegative = 0;
	if (*s == '-') {
		bNegative = 1;
		s++;
	}

	char* pEnd = NULL;
	INT64 nValue;

	if (*s == '$') {
		nValue = (INT64)strtoull(s + 1, &pEnd, 16);
		if (pbHex) *pbHex = 1;
	} else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		nValue = (INT64)strtoull(s + 2, &pEnd, 16);
		if (pbHex) *pbHex = 1;
	} else if (*s == '#') {
		nValue = (INT64)strtoull(s + 1, &pEnd, 10);
	} else {
		nValue = (INT64)strtoull(s, &pEnd, 10);
	}

	return bNegative ? -nValue : nValue;
}

// utf-8 -> TCHAR, leading and trailing spaces trimmed. With 8-bit TCHAR (linux, libretro...)
// the utf-8 is copied as it is, a character which doesn't fit is left out whole so the
// result stays valid utf-8, invalid bytes become '?'. Line breaks become spaces unless
// bMultiline is set ('\n' is kept then).
static void CheatUtf8ToTCharEx(const char* s, TCHAR* pszOut, INT32 nOutLen, INT32 bMultiline)
{
	INT32 n = 0;

	if (s) {
		while (*s && isspace((UINT8)*s)) s++;

		while (*s) {
			UINT32 c = (UINT8)*s;
			INT32 nLen = 1;

			if (c >= 0xf8 || (c >= 0x80 && c < 0xc0)) {
				c = '?';
			} else if (c >= 0xc0) {
				nLen = (c >= 0xf0) ? 4 : ((c >= 0xe0) ? 3 : 2);
				for (INT32 i = 1; i < nLen; i++) {
					if (((UINT8)s[i] & 0xc0) != 0x80) {
						c = '?';
						nLen = 1;
						break;
					}
				}
			}

			if (c == '\r' || c == '\t' || (c == '\n' && !bMultiline)) c = ' ';

#if defined(UNICODE)
			if (nLen > 1) {
				c &= (nLen == 4) ? 0x07 : ((nLen == 3) ? 0x0f : 0x1f);
				for (INT32 i = 1; i < nLen; i++) c = (c << 6) | ((UINT8)s[i] & 0x3f);
			}

			if (c >= 0x10000) {
				if (n + 2 > nOutLen - 1) break;
				c -= 0x10000;
				pszOut[n++] = (TCHAR)(0xd800 | (c >> 10));
				pszOut[n++] = (TCHAR)(0xdc00 | (c & 0x3ff));
			} else {
				if (n + 1 > nOutLen - 1) break;
				pszOut[n++] = (TCHAR)c;
			}
#else
			if (n + nLen > nOutLen - 1) break;
			if (nLen == 1) {
				pszOut[n++] = (TCHAR)c;
			} else {
				for (INT32 i = 0; i < nLen; i++) pszOut[n++] = s[i];
			}
#endif
			s += nLen;
		}
	}

	while (n > 0 && pszOut[n - 1] == _T(' ')) n--;
	pszOut[n] = 0;
}

static void CheatUtf8ToTChar(const char* s, TCHAR* pszOut, INT32 nOutLen)
{
	CheatUtf8ToTCharEx(s, pszOut, nOutLen, 0);
}

// The cheat's <comment> elements (usually one) as one string: each line trimmed, runs of
// spaces made one, empty lines at the ends dropped, lines split by '\n'. NULL when empty.
static TCHAR* CheatXmlComment(CheatXmlNode* pCheat)
{
	INT32 nSize = 1;
	for (CheatXmlNode* pNode = pCheat->pChild; pNode; pNode = pNode->pNext) {
		if (pNode->pszName && strcmp(pNode->pszName, "comment") == 0 && pNode->pszText) nSize += strlen(pNode->pszText) + 1;
	}
	if (nSize == 1) return NULL;

	char* pszText = (char*)malloc(nSize);
	if (pszText == NULL) return NULL;

	INT32 n = 0;
	INT32 nBlank = 0;	// empty lines waiting to be written (only between lines of text)

	for (CheatXmlNode* pNode = pCheat->pChild; pNode; pNode = pNode->pNext) {
		if (pNode->pszName == NULL || strcmp(pNode->pszName, "comment") != 0 || pNode->pszText == NULL) continue;

		const char* p = pNode->pszText;
		while (*p) {
			const char* pEnd = p;
			while (*pEnd && *pEnd != '\n') pEnd++;

			// one line, trimmed, inner runs of spaces / tabs / \r made one space
			INT32 nLineStart = n;
			INT32 bSpace = 0;
			for (const char* q = p; q < pEnd; q++) {
				if (*q == ' ' || *q == '\t' || *q == '\r') {
					bSpace = 1;
					continue;
				}
				if (n == nLineStart) {
					// first character of the line: separate it from the text before
					if (n > 0) {
						pszText[n++] = '\n';
						if (nBlank) pszText[n++] = '\n';
						nLineStart = n;
					}
					nBlank = 0;
				} else if (bSpace) {
					pszText[n++] = ' ';
				}
				bSpace = 0;
				pszText[n++] = *q;
			}
			if (n == nLineStart && n > 0) nBlank = 1;

			p = *pEnd ? pEnd + 1 : pEnd;
		}
	}
	pszText[n] = 0;

	TCHAR* pszComment = NULL;
	if (n > 0) {
		pszComment = (TCHAR*)malloc((n + 1) * sizeof(TCHAR));
		if (pszComment) CheatUtf8ToTCharEx(pszText, pszComment, n + 1, 1);
	}

	free(pszText);
	return pszComment;
}

static CheatOption* CheatXmlNewOption(INT32 nOption, const TCHAR* pszName)
{
	// The scripts don't use the address list, so only the name and a terminating
	// (empty) AddressInfo are allocated: a full CheatOption is ~30kb and parameter
	// cheats can have hundreds of options.
	size_t nSize = offsetof(CheatOption, AddressInfo) + sizeof(CheatAddressInfo);

	CheatOption* pOption = (CheatOption*)malloc(nSize);
	if (pOption == NULL) return NULL;

	memset(pOption, 0, nSize);
	INT32 i;
	for (i = 0; pszName[i] && i < CHEAT_MAX_NAME - 1; i++) pOption->szOptionName[i] = pszName[i];
	pOption->szOptionName[i] = 0;

	pCurrentCheat->pOption[nOption] = pOption;

	return pOption;
}

static INT32 CheatXmlAddScripts(CheatXmlNode* pCheat, CheatScript* pScript, char* pszError, INT32 nErrorLen)
{
	for (CheatXmlNode* pNode = pCheat->pChild; pNode; pNode = pNode->pNext) {
		if (pNode->pszName == NULL || strcmp(pNode->pszName, "script") != 0) continue;

		const char* pszState = CheatXmlAttrib(pNode, "state");
		INT32 nState = CHEAT_SCRIPT_RUN;

		if (pszState) {
			if (strcmp(pszState, "on") == 0) nState = CHEAT_SCRIPT_ON;
			else if (strcmp(pszState, "off") == 0) nState = CHEAT_SCRIPT_OFF;
			else if (strcmp(pszState, "run") == 0) nState = CHEAT_SCRIPT_RUN;
			else if (strcmp(pszState, "change") == 0) nState = CHEAT_SCRIPT_CHANGE;
			else {
				snprintf(pszError, nErrorLen, "unknown script state \"%s\"", pszState);
				return 1;
			}
		}

		for (CheatXmlNode* pEntry = pNode->pChild; pEntry; pEntry = pEntry->pNext) {
			if (pEntry->pszName == NULL) continue;

			if (strcmp(pEntry->pszName, "action") == 0) {
				if (CheatScriptAddAction(pScript, nState, CheatXmlAttrib(pEntry, "condition"), pEntry->pszText, pszError, nErrorLen)) {
					return 1;
				}
				continue;
			}

			if (strcmp(pEntry->pszName, "output") == 0) {
				if (CheatScriptAddOutput(pScript, nState, CheatXmlAttrib(pEntry, "condition"), CheatXmlAttrib(pEntry, "format"), pszError, nErrorLen)) {
					return 1;
				}

				for (CheatXmlNode* pArg = pEntry->pChild; pArg; pArg = pArg->pNext) {
					if (pArg->pszName == NULL || strcmp(pArg->pszName, "argument") != 0) continue;

					INT32 nCount = (INT32)CheatXmlInt(CheatXmlAttrib(pArg, "count"), 1, NULL);
					if (CheatScriptAddArgument(pScript, nState, nCount, pArg->pszText, pszError, nErrorLen)) {
						return 1;
					}
				}
			}
		}
	}

	return 0;
}

static INT32 ConfigParseMAMEXmlBuffer(char* pszText, const TCHAR* pszHeading)
{
	CheatXmlNode* pRoot = CheatXmlParse(pszText);
	if (pRoot == NULL) return 1;

	CheatXmlNode* pMameCheat = CheatXmlChild(pRoot, "mamecheat");
	if (pMameCheat == NULL) {
		bprintf(0, _T("Cheat engine: %s isn't a MAME cheat file.\n"), pszHeading);
		CheatXmlFree(pRoot);
		return 1;
	}

	CheatScriptBeginFile(pszText);

	INT32 nLoaded = 0, nDropped = 0;
#ifndef __LIBRETRO__
	bool bFirst = true;
#endif

	for (CheatXmlNode* pCheat = pMameCheat->pChild; pCheat; pCheat = pCheat->pNext) {
		if (pCheat->pszName == NULL || strcmp(pCheat->pszName, "cheat") != 0) continue;

		TCHAR szName[CHEAT_MAX_NAME];
		CheatUtf8ToTChar(CheatXmlAttrib(pCheat, "desc"), szName, CHEAT_MAX_NAME);

		char szError[256] = "";
		INT32 nTemps = (INT32)CheatXmlInt(CheatXmlAttrib(pCheat, "tempvariables"), 10, NULL);

		CheatScript* pScript = CheatScriptCreate(nTemps);
		if (pScript == NULL) break;

		if (CheatXmlAddScripts(pCheat, pScript, szError, sizeof(szError))) {
			if (nDropped < 5) {
				TCHAR szReason[256];
				CheatUtf8ToTChar(szError, szReason, 256);
				bprintf(0, _T("Cheat engine: skipped \"%s\": %s\n"), szName, szReason);
			}
			CheatScriptFree(pScript);
			nDropped++;
			continue;
		}

		CheatXmlNode* pParameter = CheatXmlChild(pCheat, "parameter");
		INT32 nMode = CheatScriptFinish(pScript, pParameter != NULL);

#ifndef __LIBRETRO__
		if (bFirst) {
			TCHAR szHeading[256];
			_stprintf(szHeading, _T("[ Cheats \"%s\" ]"), pszHeading);
			CheatLinkNewNode(szHeading);
			bFirst = false;
		}
#endif

		CheatLinkNewNode(szName);
		pCurrentCheat->pszComment = CheatXmlComment(pCheat);

#ifdef __LIBRETRO__
		_tcsncpy(pCurrentCheat->szCheatFilename, pszHeading, sizeof(pCurrentCheat->szCheatFilename) / sizeof(TCHAR) - 1);
#endif

		if (nMode == CHEAT_SCRIPT_MODE_TEXT) {
			// heading or comment line, no options
			CheatScriptFree(pScript);
			continue;
		}

		pCurrentCheat->pScript = pScript;
		CheatXmlNewOption(0, _T("Disabled"));

		INT32 nOption = 1;

		if (nMode == CHEAT_SCRIPT_MODE_ONESHOT) {
			CheatXmlNewOption(nOption++, _T("Set"));
		} else if (nMode == CHEAT_SCRIPT_MODE_ONOFF) {
			CheatXmlNewOption(nOption++, _T("Enabled"));
		} else if (CheatXmlChild(pParameter, "item")) {
			for (CheatXmlNode* pItem = pParameter->pChild; pItem && nOption < CHEAT_XML_MAX_OPTIONS; pItem = pItem->pNext) {
				if (pItem->pszName == NULL || strcmp(pItem->pszName, "item") != 0) continue;

				INT64 nValue = CheatXmlInt(CheatXmlAttrib(pItem, "value"), 0, NULL);
				TCHAR szItem[CHEAT_MAX_NAME];
				CheatUtf8ToTChar(pItem->pszText, szItem, CHEAT_MAX_NAME);
				if (szItem[0] == 0) _stprintf(szItem, _T("%d"), (INT32)nValue);

				CheatXmlNewOption(nOption, szItem);
				CheatScriptSetOptionValue(pScript, nOption, (UINT64)nValue);
				nOption++;
			}
		} else {
			INT32 bHex = 0;
			INT64 nMin = CheatXmlInt(CheatXmlAttrib(pParameter, "min"), 0, &bHex);
			INT64 nMax = CheatXmlInt(CheatXmlAttrib(pParameter, "max"), 0, NULL);
			INT64 nStep = CheatXmlInt(CheatXmlAttrib(pParameter, "step"), 1, NULL);
			if (nStep < 1) nStep = 1;
			if (nMax < nMin) nMax = nMin;

			// too many values for the option list, use a bigger step (the last value is always kept)
			INT64 nCount = (nMax - nMin) / nStep + 1;
			if (nCount > CHEAT_XML_MAX_OPTIONS - 2) {
				nStep *= (nCount + (CHEAT_XML_MAX_OPTIONS - 3)) / (CHEAT_XML_MAX_OPTIONS - 2);
			}

			for (INT64 nValue = nMin; nOption < CHEAT_XML_MAX_OPTIONS; nValue += nStep) {
				if (nValue > nMax) {
					if (nValue - nStep == nMax) break;
					nValue = nMax;
				}

				TCHAR szValue[32];
				if (bHex) {
					_stprintf(szValue, _T("0x%X"), (UINT32)nValue);
				} else {
					_stprintf(szValue, _T("%d"), (INT32)nValue);
				}

				CheatXmlNewOption(nOption, szValue);
				CheatScriptSetOptionValue(pScript, nOption, (UINT64)nValue);
				nOption++;

				if (nValue == nMax) break;
			}
		}

		nLoaded++;
	}

	CheatXmlFree(pRoot);

	bprintf(0, _T("Cheat engine: %s, %d cheats loaded, %d skipped.\n"), pszHeading, nLoaded, nDropped);

	return (nLoaded == 0) ? 1 : 0;
}

// FBNeo console drivers are prefixed, MAME keeps their cheats in software list folders
struct CheatXmlSystem {
	const char* pszPrefix;
	const char* pszFolders[3];
};

static const CheatXmlSystem CheatXmlSystems[] = {
	{ "md_",   { "megadriv", NULL } },
	{ "sms_",  { "sms", NULL } },
	{ "gg_",   { "gamegear", NULL } },
	{ "sg1k_", { "sg1000", NULL } },
	{ "pce_",  { "pce", NULL } },
	{ "tg_",   { "tg16", NULL } },
	{ "sgx_",  { "sgx", NULL } },
	{ "cv_",   { "coleco", NULL } },
	{ "nes_",  { "nes", NULL } },
	{ "fds_",  { "famicom_flop", NULL } },
	{ "snes_", { "snes", NULL } },
	{ "msx_",  { "msx1_cart", "msx2_cart", NULL } },
	{ "spec_", { "spectrum_cass", NULL } },
	{ "ngp_",  { "ngpc", "ngp", NULL } },
	{ "chf_",  { "channelf", NULL } },
	{ "gba_",  { "gba", NULL } },
	{ "a26_",  { "a2600", NULL } },
	{ "vec_",  { "vectrex", NULL } },
	{ NULL,    { NULL } }
};

#define CHEAT_XML_MAX_NAMES		8
#define CHEAT_XML_NAME_LEN		96

static INT32 CheatXmlEntryNames(const char* pszDrvName, char szNames[][CHEAT_XML_NAME_LEN], INT32 nNames)
{
	if (pszDrvName == NULL || pszDrvName[0] == 0) return nNames;

	for (INT32 i = 0; CheatXmlSystems[i].pszPrefix; i++) {
		INT32 nLen = strlen(CheatXmlSystems[i].pszPrefix);
		if (strncmp(pszDrvName, CheatXmlSystems[i].pszPrefix, nLen) != 0) continue;

		for (INT32 j = 0; CheatXmlSystems[i].pszFolders[j] && nNames < CHEAT_XML_MAX_NAMES; j++) {
			snprintf(szNames[nNames++], CHEAT_XML_NAME_LEN, "%s/%s.xml", CheatXmlSystems[i].pszFolders[j], pszDrvName + nLen);
		}
		break;
	}

	if (nNames < CHEAT_XML_MAX_NAMES) {
		snprintf(szNames[nNames++], CHEAT_XML_NAME_LEN, "%s.xml", pszDrvName);
	}

	return nNames;
}

static char* CheatXmlLoadFile(const TCHAR* pszFilename)
{
	FILE* fp = _tfopen(pszFilename, _T("rb"));
	if (fp == NULL) return NULL;

	fseek(fp, 0, SEEK_END);
	long nSize = ftell(fp);
	fseek(fp, 0, SEEK_SET);

	char* pBuffer = NULL;
	if (nSize > 0 && nSize < CHEAT_XML_MAX_SIZE) {
		pBuffer = (char*)malloc(nSize + 1);
		if (pBuffer) {
			if (fread(pBuffer, 1, nSize, fp) != (size_t)nSize) {
				free(pBuffer);
				pBuffer = NULL;
			} else {
				pBuffer[nSize] = 0;
			}
		}
	}

	fclose(fp);

	return pBuffer;
}

#ifdef CHEAT_7Z_SUPPORT

static INT32 Cheat7zNameMatch(const UInt16* pName, size_t nNameLen, const char* pszEntry)
{
	size_t nLen = strlen(pszEntry);

	// nNameLen includes the terminating 0
	if (nNameLen != nLen + 1) return 0;

	for (size_t i = 0; i < nLen; i++) {
		UINT32 a = pName[i];
		UINT32 b = (UINT8)pszEntry[i];
		if (a == '\\') a = '/';
		if (b == '\\') b = '/';
		if (a < 0x80) a = tolower(a);
		if (b < 0x80) b = tolower(b);
		if (a != b) return 0;
	}

	return 1;
}

// returns the archive index of the best match (first in szNames), *pnMatch is the name used
static INT32 Cheat7zFindEntry(CSzArEx* pDb, char szNames[][CHEAT_XML_NAME_LEN], INT32 nNames, INT32* pnMatch)
{
	UInt16* pName = NULL;
	size_t nNameAlloc = 0;
	INT32 nFound = -1;
	INT32 nBest = nNames;

	for (UInt32 i = 0; i < pDb->NumFiles && nBest > 0; i++) {
		if (SzArEx_IsDir(pDb, i)) continue;

		size_t nLen = SzArEx_GetFileNameUtf16(pDb, i, NULL);
		if (nLen > nNameAlloc) {
			free(pName);
			nNameAlloc = nLen + 64;
			pName = (UInt16*)malloc(nNameAlloc * sizeof(UInt16));
			if (pName == NULL) return -1;
		}
		SzArEx_GetFileNameUtf16(pDb, i, pName);

		for (INT32 j = 0; j < nBest; j++) {
			if (Cheat7zNameMatch(pName, nLen, szNames[j])) {
				nFound = i;
				nBest = j;
				break;
			}
		}
	}

	free(pName);

	*pnMatch = nBest;
	return nFound;
}

// Decode just enough of the (solid) folder to get the file out. cheat.7z is a single
// 144MB lzma block, extracting it the usual way would decode and hold all of it.
static INT32 Cheat7zStream(_7z_file* p7z, UInt32 nFolder, UInt32 nMethod, const Byte* pProps, UInt32 nPropsSize, UInt64 nOffset, char* pOut, UInt64 nSize)
{
	CSzArEx* pDb = &p7z->db;
	UInt32 nPackStream = pDb->db.FoStartPackStreamIndex[nFolder];
	UInt64 nPackPos = pDb->dataPos + pDb->db.PackPositions[nPackStream];
	UInt64 nPackLeft = pDb->db.PackPositions[nPackStream + 1] - pDb->db.PackPositions[nPackStream];

	FILE* fp = fopen(p7z->filename, "rb");
	if (fp == NULL) return 1;

	if (nMethod == 0) {	// stored
		INT32 nRet = 1;
		if (fseek(fp, (long)(nPackPos + nOffset), SEEK_SET) == 0 && fread(pOut, 1, (size_t)nSize, fp) == (size_t)nSize) nRet = 0;
		fclose(fp);
		return nRet;
	}

	if (fseek(fp, (long)nPackPos, SEEK_SET) != 0) {
		fclose(fp);
		return 1;
	}

	const size_t nInSize = 1 << 16;
	const size_t nOutSize = 1 << 18;
	Byte* pIn = (Byte*)malloc(nInSize);
	Byte* pBuf = (Byte*)malloc(nOutSize);

	CLzmaDec Lzma;
	CLzma2Dec Lzma2;
	LzmaDec_Construct(&Lzma);
	Lzma2Dec_Construct(&Lzma2);

	SRes res = SZ_ERROR_MEM;
	if (pIn && pBuf) {
		if (nMethod == 0x30101) {
			res = LzmaDec_Allocate(&Lzma, pProps, nPropsSize, &p7z->allocImp);
			if (res == SZ_OK) LzmaDec_Init(&Lzma);
		} else {
			res = (nPropsSize == 1) ? Lzma2Dec_Allocate(&Lzma2, pProps[0], &p7z->allocImp) : SZ_ERROR_UNSUPPORTED;
			if (res == SZ_OK) Lzma2Dec_Init(&Lzma2);
		}
	}

	UInt64 nUnpacked = 0;
	UInt64 nEnd = nOffset + nSize;
	size_t nInPos = 0, nInLen = 0;

	while (res == SZ_OK && nUnpacked < nEnd) {
		if (nInPos == nInLen && nPackLeft) {
			size_t nRead = (nPackLeft < nInSize) ? (size_t)nPackLeft : nInSize;
			nInLen = fread(pIn, 1, nRead, fp);
			nInPos = 0;
			nPackLeft -= nInLen;
			if (nInLen == 0) {
				res = SZ_ERROR_READ;
				break;
			}
		}

		SizeT nOutLen = nOutSize;
		SizeT nInProcessed = nInLen - nInPos;
		ELzmaStatus status;

		if (nMethod == 0x30101) {
			res = LzmaDec_DecodeToBuf(&Lzma, pBuf, &nOutLen, pIn + nInPos, &nInProcessed, LZMA_FINISH_ANY, &status);
		} else {
			res = Lzma2Dec_DecodeToBuf(&Lzma2, pBuf, &nOutLen, pIn + nInPos, &nInProcessed, LZMA_FINISH_ANY, &status);
		}
		nInPos += nInProcessed;

		// copy the part of this chunk which belongs to the file
		UInt64 nChunkStart = nUnpacked;
		UInt64 nChunkEnd = nUnpacked + nOutLen;
		if (nChunkEnd > nOffset && nChunkStart < nEnd) {
			UInt64 nFrom = (nChunkStart > nOffset) ? nChunkStart : nOffset;
			UInt64 nTo = (nChunkEnd < nEnd) ? nChunkEnd : nEnd;
			memcpy(pOut + (nFrom - nOffset), pBuf + (nFrom - nChunkStart), (size_t)(nTo - nFrom));
		}
		nUnpacked = nChunkEnd;

		if (nOutLen == 0 && nInProcessed == 0) {
			res = SZ_ERROR_DATA; // no progress, truncated stream
		}
	}

	LzmaDec_Free(&Lzma, &p7z->allocImp);
	Lzma2Dec_Free(&Lzma2, &p7z->allocImp);
	free(pIn);
	free(pBuf);
	fclose(fp);

	return (res == SZ_OK && nUnpacked >= nEnd) ? 0 : 1;
}

static char* Cheat7zExtract(_7z_file* p7z, UInt32 nIndex)
{
	CSzArEx* pDb = &p7z->db;
	UInt64 nSize = SzArEx_GetFileSize(pDb, nIndex);

	if (nSize == 0 || nSize >= CHEAT_XML_MAX_SIZE) return NULL;

	char* pOut = (char*)malloc((size_t)nSize + 1);
	if (pOut == NULL) return NULL;
	pOut[nSize] = 0;

	UInt32 nFolder = pDb->FileToFolder[nIndex];
	if (nFolder == (UInt32)-1) {
		free(pOut);
		return NULL;
	}

	UInt64 nOffset = pDb->UnpackPositions[nIndex] - pDb->UnpackPositions[pDb->FolderToFile[nFolder]];

	const Byte* pCoders = pDb->db.CodersData + pDb->db.FoCodersOffsets[nFolder];
	CSzData sd;
	CSzFolder Folder;
	sd.Data = pCoders;
	sd.Size = pDb->db.FoCodersOffsets[nFolder + 1] - pDb->db.FoCodersOffsets[nFolder];

	if (SzGetNextFolderItem(&Folder, &sd) == SZ_OK && Folder.NumCoders == 1 && Folder.NumPackStreams == 1) {
		CSzCoderInfo* pCoder = &Folder.Coders[0];
		if (pCoder->MethodID == 0 || pCoder->MethodID == 0x30101 || pCoder->MethodID == 0x21) {
			if (Cheat7zStream(p7z, nFolder, pCoder->MethodID, pCoders + pCoder->PropsOffset, pCoder->PropsSize, nOffset, pOut, nSize) == 0) {
				return pOut;
			}
			free(pOut);
			return NULL;
		}
	}

	// other compression methods / filters: let the 7z library decode the whole folder
	UINT32 nProcessed = 0;
	p7z->curr_file_idx = nIndex;
	_7z_error err = _7z_file_decompress(p7z, pOut, (UINT32)nSize, &nProcessed);

	// don't keep the decoded folder around in the archive cache
	if (p7z->outBuffer) {
		IAlloc_Free(&p7z->allocImp, p7z->outBuffer);
		p7z->outBuffer = NULL;
		p7z->outBufferSize = 0;
		p7z->blockIndex = 0xffffffff;
	}

	if (err != _7ZERR_NONE) {
		free(pOut);
		return NULL;
	}

	return pOut;
}

static char* CheatXmlLoad7z(char szNames[][CHEAT_XML_NAME_LEN], INT32 nNames, INT32* pnMatch)
{
	TCHAR szArchive[MAX_PATH];
	char szArchiveA[MAX_PATH];

	_stprintf(szArchive, _T("%scheat.7z"), szAppCheatsPath);

	FILE* fp = _tfopen(szArchive, _T("rb"));
	if (fp == NULL) return NULL;
	fclose(fp);

#if defined(BUILD_WIN32) && defined(UNICODE)
	TCHARToANSI(szArchive, szArchiveA, MAX_PATH);
#else
	strncpy(szArchiveA, szArchive, MAX_PATH - 1);
	szArchiveA[MAX_PATH - 1] = 0;
#endif

	_7z_file* p7z = NULL;
	if (_7z_file_open(szArchiveA, &p7z) != _7ZERR_NONE || p7z == NULL) {
		bprintf(0, _T("Cheat engine: can't open %s\n"), szArchive);
		return NULL;
	}

	char* pBuffer = NULL;
	INT32 nIndex = Cheat7zFindEntry(&p7z->db, szNames, nNames, pnMatch);
	if (nIndex >= 0) {
		pBuffer = Cheat7zExtract(p7z, (UInt32)nIndex);
		if (pBuffer == NULL) {
			bprintf(0, _T("Cheat engine: couldn't extract an entry from %s\n"), szArchive);
		}
	}

	_7z_file_close(p7z);

	return pBuffer;
}

#endif

static INT32 ConfigParseMAMEXml(const TCHAR* pszDrvName)
{
	char szNames[CHEAT_XML_MAX_NAMES][CHEAT_XML_NAME_LEN];
	char szDrvNameA[CHEAT_XML_NAME_LEN];
	INT32 nNames = 0;

	// driver names are plain ascii
	INT32 i;
	for (i = 0; pszDrvName[i] && i < CHEAT_XML_NAME_LEN - 1; i++) szDrvNameA[i] = (char)pszDrvName[i];
	szDrvNameA[i] = 0;

	nNames = CheatXmlEntryNames(szDrvNameA, szNames, nNames);

	if ((BurnDrvGetFlags() & BDF_CLONE) && BurnDrvGetText(DRV_PARENT)) {
		const TCHAR* pszParent = BurnDrvGetText(DRV_PARENT);
		char szParentA[CHEAT_XML_NAME_LEN];
		for (i = 0; pszParent[i] && i < CHEAT_XML_NAME_LEN - 1; i++) szParentA[i] = (char)pszParent[i];
		szParentA[i] = 0;
		nNames = CheatXmlEntryNames(szParentA, szNames, nNames);
	}

	char* pBuffer = NULL;
	TCHAR szHeading[MAX_PATH];
	INT32 nMatch = 0;

	// loose files first, so a single game's file can be edited / replaced
	for (nMatch = 0; nMatch < nNames && pBuffer == NULL; nMatch++) {
		TCHAR szFilename[MAX_PATH];
		TCHAR szEntry[CHEAT_XML_NAME_LEN];
		CheatUtf8ToTChar(szNames[nMatch], szEntry, CHEAT_XML_NAME_LEN);
		_stprintf(szFilename, _T("%s%s"), szAppCheatsPath, szEntry);

		pBuffer = CheatXmlLoadFile(szFilename);
		if (pBuffer) _stprintf(szHeading, _T("%s"), szEntry);
	}

#ifdef CHEAT_7Z_SUPPORT
	if (pBuffer == NULL) {
		pBuffer = CheatXmlLoad7z(szNames, nNames, &nMatch);
		if (pBuffer) {
			TCHAR szEntry[CHEAT_XML_NAME_LEN];
			CheatUtf8ToTChar(szNames[nMatch], szEntry, CHEAT_XML_NAME_LEN);
			_stprintf(szHeading, _T("cheat.7z: %s"), szEntry);
		}
	}
#endif

	if (pBuffer == NULL) return 1;

	INT32 nRet = ConfigParseMAMEXmlBuffer(pBuffer, szHeading);

	free(pBuffer);

	return nRet;
}

INT32 ConfigCheatLoad()
{
	TCHAR szFilename[MAX_PATH] = _T("");
	TCHAR szDrvName[MAX_PATH] = _T("");

#if defined(BUILD_NEOGEO) || defined(BUILD_PCE) || defined(BUILD_MEGADRIVE) || defined(BUILD_PSX)
	_stprintf(szDrvName, _T("%s"), IsCDGame() ? CDInfo_GamePrefix() : BurnDrvGetText(DRV_NAME));
#else
	_stprintf(szDrvName, _T("%s"), BurnDrvGetText(DRV_NAME));
#endif

	bprintf(0, _T("Cheat engine, game name: %s\n"), szDrvName);

	// libretro reloads the cheats whenever its core options change: undo the
	// active xml cheats and free the old list instead of leaking it
	CheatListExit(1);

	pCurrentCheat = NULL;
	pPreviousCheat = NULL;

	if (HW_NES) { // only for NES/FC!
		_stprintf(szFilename, _T("%s%s.vct"), szAppCheatsPath, szDrvName);
		ConfigParseVCT(szFilename);
	} // keep loading & adding stuff even if .vct file loads.

	// cheat.dat, cheatnes.dat, cheatsnes.dat, wayder_cheat.dat
	ConfigParseMAMEFile(0 /* cheat.dat, cheatnes.dat, cheatsnes.dat */);
	ConfigParseMAMEFile(1 /* wayder */);

	// MAME xml cheats: cheats/<game>.xml or cheat.7z ( https://www.mamecheat.co.uk/ )
	ConfigParseMAMEXml(szDrvName);

	// ini-style file
	_stprintf(szFilename, _T("%s%s.ini"), szAppCheatsPath, szDrvName);
	ConfigParseFile(szFilename);

	// nebula-format .dat file
	_stprintf(szFilename, _T("%s%s.dat"), szAppCheatsPath, szDrvName);
	ConfigParseNebulaFile(szFilename);

	if (pCheatInfo) {
		INT32 nCurrentCheat = 0;
		while (CheatEnable(nCurrentCheat, -1) == 0) {
			nCurrentCheat++;
		}

		CheatUpdate();
	}

	return 0;
}
