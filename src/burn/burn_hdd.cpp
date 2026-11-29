// Burn - hard disk image module (CHD via libchdr, or raw dumps)

#include "burnint.h"
#include "burn_hdd.h"
#include "chd.h"
#include <map>
#include <vector>

#ifdef __LIBRETRO__
#include <streams/file_stream_transforms.h>
#define hddFseek	fseek
#define hddFtell	ftell
#else
#ifdef _MSC_VER
#define hddFseek	_fseeki64
#define hddFtell	_ftelli64
#else
#define hddFseek	fseeko
#define hddFtell	ftello
#endif
#endif

#ifdef _UNICODE
#define HDD_NARROW_FMT	_T("%hs")
#else
#define HDD_NARROW_FMT	_T("%s")
#endif

#define HDD_CACHE_HUNKS		8
#define HDD_DIFF_MAGIC		"FBNHDIFF"
#define HDD_DIFF_VERSION	1

struct BurnHDD {
	FILE* pFile;
	chd_file* pChd;					// NULL for raw dumps

	UINT32 nSectorSize;
	UINT32 nSectorCount;
	INT32 nCylinders, nHeads, nSectors;	// 0 when unknown

	// CHD hunk cache (direct mapped)
	UINT32 nHunkBytes;
	UINT32 nTotalHunks;
	UINT8* pCache;
	INT32 nCacheTag[HDD_CACHE_HUNKS];

	std::map<UINT32, std::vector<UINT8> > Diff;
	bool bDiffDirty;
	TCHAR szDiffPath[MAX_PATH];
};

static void Put32(UINT8* p, UINT32 v)
{
	p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static UINT32 Get32(const UINT8* p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((UINT32)p[3] << 24);
}

// the driver gives the disk name without extension
static FILE* OpenInDir(const char* szDir, const char* szName, const TCHAR* szExt, TCHAR* szPathOut)
{
	if (szDir == NULL || szDir[0] == 0) return NULL;

	_stprintf(szPathOut, _T("%s") HDD_NARROW_FMT _T("/") HDD_NARROW_FMT _T("%s"), szAppHDDPath, szDir, szName, szExt);
	return _tfopen(szPathOut, _T("rb"));
}

static INT32 OpenChd(BurnHDD* pDisk)
{
	if (chd_open_file(pDisk->pFile, CHD_OPEN_READ, NULL, &pDisk->pChd) != CHDERR_NONE) {
		pDisk->pChd = NULL;
		return 1;
	}

	const chd_header* pHeader = chd_get_header(pDisk->pChd);
	if (pHeader == NULL || pHeader->hunkbytes == 0) return 1;

	char szMeta[256];
	UINT32 nMetaLen = 0;
	INT32 nCyls = 0, nHeads = 0, nSecs = 0, nBps = 0;

	if (chd_get_metadata(pDisk->pChd, HARD_DISK_METADATA_TAG, 0, szMeta, sizeof(szMeta) - 1, &nMetaLen, NULL, NULL) == CHDERR_NONE) {
		szMeta[nMetaLen < sizeof(szMeta) ? nMetaLen : sizeof(szMeta) - 1] = 0;
		if (sscanf(szMeta, HARD_DISK_METADATA_FORMAT, &nCyls, &nHeads, &nSecs, &nBps) != 4 || nBps <= 0 || pHeader->hunkbytes % nBps) {
			bprintf(PRINT_ERROR, _T("HDD: bad CHD geometry\n"));
			return 1;
		}
	} else {
		// raw CHD (chdman createraw, e.g. NAND dumps): its unit is the sector, no geometry
		if (pHeader->version < 5 || pHeader->unitbytes == 0 || pHeader->hunkbytes % pHeader->unitbytes) {
			bprintf(PRINT_ERROR, _T("HDD: the CHD is neither a hard disk image nor a raw image\n"));
			return 1;
		}
		nBps = pHeader->unitbytes;
	}

	pDisk->nCylinders = nCyls;
	pDisk->nHeads = nHeads;
	pDisk->nSectors = nSecs;
	pDisk->nSectorSize = nBps;
	pDisk->nSectorCount = (UINT32)(pHeader->logicalbytes / nBps);
	pDisk->nHunkBytes = pHeader->hunkbytes;
	pDisk->nTotalHunks = pHeader->totalhunks;

	pDisk->pCache = (UINT8*)malloc((size_t)pDisk->nHunkBytes * HDD_CACHE_HUNKS);
	if (pDisk->pCache == NULL) return 1;
	for (INT32 i = 0; i < HDD_CACHE_HUNKS; i++) pDisk->nCacheTag[i] = -1;

	return 0;
}

static INT32 OpenRaw(BurnHDD* pDisk)
{
	hddFseek(pDisk->pFile, 0, SEEK_END);
	INT64 nSize = (INT64)hddFtell(pDisk->pFile);
	hddFseek(pDisk->pFile, 0, SEEK_SET);

	pDisk->nSectorSize = 512;
	pDisk->nSectorCount = (UINT32)(nSize / 512);
	return (pDisk->nSectorCount == 0);
}

static void LoadDiff(BurnHDD* pDisk)
{
	FILE* fp = _tfopen(pDisk->szDiffPath, _T("rb"));
	if (fp == NULL) return;

	UINT8 hdr[20];
	if (fread(hdr, sizeof(hdr), 1, fp) == 1 && memcmp(hdr, HDD_DIFF_MAGIC, 8) == 0 &&
		Get32(hdr + 8) == HDD_DIFF_VERSION && Get32(hdr + 12) == pDisk->nSectorSize) {
		UINT32 nEntries = Get32(hdr + 16);
		std::vector<UINT8> entry(4 + pDisk->nSectorSize);

		for (UINT32 i = 0; i < nEntries; i++) {
			if (fread(&entry[0], entry.size(), 1, fp) != 1) break;
			UINT32 nLba = Get32(&entry[0]);
			if (nLba >= pDisk->nSectorCount) continue;
			pDisk->Diff[nLba].assign(entry.begin() + 4, entry.end());
		}

		bprintf(PRINT_NORMAL, _T("HDD: %d modified sectors loaded from %s\n"), (INT32)pDisk->Diff.size(), pDisk->szDiffPath);
	} else {
		bprintf(PRINT_ERROR, _T("HDD: %s ignored (not made for this disk)\n"), pDisk->szDiffPath);
	}

	fclose(fp);
}

INT32 BurnHDDGetPath(INT32 nIndex, const TCHAR* pszExt, TCHAR* pszPath)
{
	char* szName = NULL;
	if (BurnDrvGetHDDName(&szName, nIndex, 0) || szName == NULL) return 1;

	FILE* fp = NULL;
	// rom managers are using zip names, not driver names (they don't even know about them)
	for (INT32 i = 0; i < 2 && fp == NULL; i++) {
		char *szZipName;
		if (BurnDrvGetZipName(&szZipName, i))
			continue;
		fp = OpenInDir(szZipName, szName, pszExt, pszPath);
	}
	// fallback to driver name
	if (fp == NULL) fp = OpenInDir(BurnDrvGetTextA(DRV_NAME), szName, pszExt, pszPath);
	// fallback to parent name
	if (fp == NULL) fp = OpenInDir(BurnDrvGetTextA(DRV_PARENT), szName, pszExt, pszPath);
	// a single disk may also be named after the romset (<romset>/<romset>.chd)
	if (fp == NULL) fp = OpenInDir(BurnDrvGetTextA(DRV_NAME), BurnDrvGetTextA(DRV_NAME), pszExt, pszPath);
	if (fp == NULL) return 1;

	fclose(fp);
	return 0;
}

BurnHDD* BurnHDDOpen(INT32 nIndex)
{
	char* szName = NULL;
	if (BurnDrvGetHDDName(&szName, nIndex, 0) || szName == NULL) return NULL;

	static const TCHAR* szExts[] = { _T(".chd"), _T(".img") };

	TCHAR szPath[MAX_PATH];
	FILE* fp = NULL;
	// rom managers are using zip names, not driver names (they don't even know about them)
	for (INT32 i = 0; i < 2 && fp == NULL; i++) {
		for (INT32 j = 0; j < 2 && fp == NULL; j++) {
			char *szZipName;
			if (BurnDrvGetZipName(&szZipName, i))
				continue;
			fp = OpenInDir(szZipName, szName, szExts[j], szPath);
		}
	}
	// fallback to driver name and parent name
	for (INT32 i = 0; i < 2 && fp == NULL; i++) {
		fp = OpenInDir(BurnDrvGetTextA(DRV_NAME), szName, szExts[i], szPath);
		if (fp == NULL) fp = OpenInDir(BurnDrvGetTextA(DRV_PARENT), szName, szExts[i], szPath);
	}
	// a single disk may also be named after the romset (<romset>/<romset>.chd)
	for (INT32 i = 0; i < 2 && fp == NULL && nIndex == 0 && BurnDrvGetTextA(DRV_NAME); i++) {
		fp = OpenInDir(BurnDrvGetTextA(DRV_NAME), BurnDrvGetTextA(DRV_NAME), szExts[i], szPath);
	}
	if (fp == NULL) {
		bprintf(PRINT_ERROR, _T("HDD: ") HDD_NARROW_FMT _T(".chd not found\n"), szName);
		return NULL;
	}

	BurnHDD* pDisk = new BurnHDD;
	pDisk->pFile = fp;
	pDisk->pChd = NULL;
	pDisk->nCylinders = pDisk->nHeads = pDisk->nSectors = 0;
	pDisk->nHunkBytes = pDisk->nTotalHunks = 0;
	pDisk->pCache = NULL;
	pDisk->bDiffDirty = false;

	// a CHD is recognised by its signature, whatever the file extension
	char sig[8] = { 0 };
	bool bChd = (fread(sig, 8, 1, fp) == 1 && memcmp(sig, "MComprHD", 8) == 0);
	hddFseek(fp, 0, SEEK_SET);

	if (bChd ? OpenChd(pDisk) : OpenRaw(pDisk)) {
		bprintf(PRINT_ERROR, _T("HDD: can't use %s\n"), szPath);
		if (pDisk->pChd) chd_close(pDisk->pChd);
		fclose(fp);
		free(pDisk->pCache);
		delete pDisk;
		return NULL;
	}

	if (nIndex == 0) {
		_stprintf(pDisk->szDiffPath, _T("%s%s.diff"), szAppEEPROMPath, BurnDrvGetText(DRV_NAME));
	} else {
		_stprintf(pDisk->szDiffPath, _T("%s%s_%d.diff"), szAppEEPROMPath, BurnDrvGetText(DRV_NAME), nIndex);
	}
	LoadDiff(pDisk);

	bprintf(PRINT_NORMAL, _T("HDD: %s, %s, %d sectors of %d bytes\n"), szPath, bChd ? _T("CHD") : _T("raw"),
		pDisk->nSectorCount, pDisk->nSectorSize);

	return pDisk;
}

INT32 BurnHDDFlush(BurnHDD* pDisk)
{
	if (pDisk == NULL) return 1;
	if (!pDisk->bDiffDirty) return 0;

	FILE* fp = _tfopen(pDisk->szDiffPath, _T("wb"));
	if (fp == NULL) {
		bprintf(PRINT_ERROR, _T("HDD: can't write %s\n"), pDisk->szDiffPath);
		return 1;
	}

	UINT8 hdr[20];
	memcpy(hdr, HDD_DIFF_MAGIC, 8);
	Put32(hdr + 8, HDD_DIFF_VERSION);
	Put32(hdr + 12, pDisk->nSectorSize);
	Put32(hdr + 16, (UINT32)pDisk->Diff.size());
	INT32 nRet = (fwrite(hdr, sizeof(hdr), 1, fp) != 1);

	UINT8 lba[4];
	for (std::map<UINT32, std::vector<UINT8> >::iterator it = pDisk->Diff.begin(); it != pDisk->Diff.end() && !nRet; ++it) {
		Put32(lba, it->first);
		nRet |= (fwrite(lba, 4, 1, fp) != 1);
		nRet |= (fwrite(&it->second[0], pDisk->nSectorSize, 1, fp) != 1);
	}

	fclose(fp);
	if (nRet == 0) pDisk->bDiffDirty = false;
	return nRet;
}

void BurnHDDClose(BurnHDD* pDisk)
{
	if (pDisk == NULL) return;

	BurnHDDFlush(pDisk);

	if (pDisk->pChd) chd_close(pDisk->pChd);
	if (pDisk->pFile) fclose(pDisk->pFile);		// libchdr does not close a FILE* it was given
	free(pDisk->pCache);
	delete pDisk;
}

UINT32 BurnHDDGetSectorSize(BurnHDD* pDisk)
{
	return pDisk ? pDisk->nSectorSize : 0;
}

UINT64 BurnHDDGetSize(BurnHDD* pDisk)
{
	return pDisk ? (UINT64)pDisk->nSectorCount * pDisk->nSectorSize : 0;
}

UINT32 BurnHDDGetSectorCount(BurnHDD* pDisk)
{
	return pDisk ? pDisk->nSectorCount : 0;
}

INT32 BurnHDDGetGeometry(BurnHDD* pDisk, INT32* pnCylinders, INT32* pnHeads, INT32* pnSectors)
{
	if (pDisk == NULL || pDisk->nCylinders == 0) return 1;

	if (pnCylinders) *pnCylinders = pDisk->nCylinders;
	if (pnHeads) *pnHeads = pDisk->nHeads;
	if (pnSectors) *pnSectors = pDisk->nSectors;
	return 0;
}

static INT32 ReadImageSector(BurnHDD* pDisk, UINT32 nLba, UINT8* pDest)
{
	if (pDisk->pChd == NULL) {
		if (hddFseek(pDisk->pFile, (INT64)nLba * pDisk->nSectorSize, SEEK_SET) != 0) return 1;
		return (fread(pDest, pDisk->nSectorSize, 1, pDisk->pFile) != 1);
	}

	UINT64 nOffset = (UINT64)nLba * pDisk->nSectorSize;
	UINT32 nHunk = (UINT32)(nOffset / pDisk->nHunkBytes);
	if (nHunk >= pDisk->nTotalHunks) return 1;

	INT32 nSlot = nHunk % HDD_CACHE_HUNKS;
	UINT8* pHunk = pDisk->pCache + (size_t)nSlot * pDisk->nHunkBytes;

	if (pDisk->nCacheTag[nSlot] != (INT32)nHunk) {
		if (chd_read(pDisk->pChd, nHunk, pHunk) != CHDERR_NONE) {
			pDisk->nCacheTag[nSlot] = -1;
			return 1;
		}
		pDisk->nCacheTag[nSlot] = nHunk;
	}

	memcpy(pDest, pHunk + (nOffset % pDisk->nHunkBytes), pDisk->nSectorSize);
	return 0;
}

INT32 BurnHDDRead(BurnHDD* pDisk, UINT32 nLba, UINT32 nCount, void* pDest)
{
	if (pDisk == NULL || pDest == NULL) return 1;

	UINT8* pDst = (UINT8*)pDest;
	INT32 nRet = 0;

	for (UINT32 i = 0; i < nCount; i++, nLba++, pDst += pDisk->nSectorSize) {
		std::map<UINT32, std::vector<UINT8> >::iterator it = pDisk->Diff.find(nLba);
		if (it != pDisk->Diff.end()) {
			memcpy(pDst, &it->second[0], pDisk->nSectorSize);
			continue;
		}

		if (nLba >= pDisk->nSectorCount || ReadImageSector(pDisk, nLba, pDst)) {
			memset(pDst, 0, pDisk->nSectorSize);
			nRet = 1;
		}
	}

	return nRet;
}

INT32 BurnHDDReadBytes(BurnHDD* pDisk, UINT64 nOffset, UINT32 nSize, void* pDest)
{
	if (pDisk == NULL || pDest == NULL) return 1;

	UINT8* pDst = (UINT8*)pDest;
	UINT64 nDiskSize = (UINT64)pDisk->nSectorCount * pDisk->nSectorSize;
	INT32 nRet = 0;

	if (nOffset >= nDiskSize) {
		memset(pDst, 0, nSize);
		return 1;
	}
	if (nSize > nDiskSize - nOffset) {
		UINT32 nInside = (UINT32)(nDiskSize - nOffset);
		memset(pDst + nInside, 0, nSize - nInside);
		nSize = nInside;
		nRet = 1;
	}

	// raw dump with nothing written: one read, whatever the alignment
	if (pDisk->pChd == NULL && pDisk->Diff.empty()) {
		if (hddFseek(pDisk->pFile, (INT64)nOffset, SEEK_SET) == 0 && fread(pDst, nSize, 1, pDisk->pFile) == 1) return nRet;
		memset(pDst, 0, nSize);
		return 1;
	}

	std::vector<UINT8> sector(pDisk->nSectorSize);

	while (nSize) {
		UINT32 nLba = (UINT32)(nOffset / pDisk->nSectorSize);
		UINT32 nPos = (UINT32)(nOffset % pDisk->nSectorSize);
		UINT32 nLen = pDisk->nSectorSize - nPos;
		if (nLen > nSize) nLen = nSize;

		if (nLen == pDisk->nSectorSize) {
			nRet |= BurnHDDRead(pDisk, nLba, 1, pDst);
		} else {
			nRet |= BurnHDDRead(pDisk, nLba, 1, &sector[0]);
			memcpy(pDst, &sector[nPos], nLen);
		}

		pDst += nLen;
		nOffset += nLen;
		nSize -= nLen;
	}

	return nRet;
}

INT32 BurnHDDWrite(BurnHDD* pDisk, UINT32 nLba, UINT32 nCount, const void* pSrc)
{
	if (pDisk == NULL || pSrc == NULL) return 1;

	const UINT8* pS = (const UINT8*)pSrc;
	INT32 nRet = 0;

	for (UINT32 i = 0; i < nCount; i++, nLba++, pS += pDisk->nSectorSize) {
		if (nLba >= pDisk->nSectorCount) {
			nRet = 1;
			continue;
		}
		pDisk->Diff[nLba].assign(pS, pS + pDisk->nSectorSize);
		pDisk->bDiffDirty = true;
	}

	return nRet;
}

void BurnHDDDiscardWrites(BurnHDD* pDisk)
{
	if (pDisk == NULL) return;

	pDisk->Diff.clear();
	pDisk->bDiffDirty = true;	// an empty diff file replaces the old one
	BurnHDDFlush(pDisk);
}

INT32 BurnHDDGetMetadata(BurnHDD* pDisk, UINT32 nTag, UINT32 nIndex, void* pDest, UINT32 nLen, UINT32* pnResultLen)
{
	if (pnResultLen) *pnResultLen = 0;
	if (pDisk == NULL || pDisk->pChd == NULL) return 1;

	UINT32 nResultLen = 0;
	if (chd_get_metadata(pDisk->pChd, nTag, nIndex, pDest, nLen, &nResultLen, NULL, NULL) != CHDERR_NONE) return 1;

	if (pnResultLen) *pnResultLen = nResultLen;
	return 0;
}
