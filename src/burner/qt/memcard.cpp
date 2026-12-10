#include <QFileDialog>
#include <QFileInfo>
#include <QDir>

#include "burner.h"

static TCHAR szMemoryCardFile[MAX_PATH];

int nMemoryCardStatus = 0;
int nMemoryCardSize;

static int nMinVersion;
static bool bMemCardFC1Format;

bool HasMemCard()
{
	UINT32 hw = BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK;

#ifdef BUILD_NEOGEO
	if (hw == HARDWARE_SNK_NEOGEO)
		return true;
#endif

#ifdef BUILD_PGM2
	if (hw == HARDWARE_IGS_PGM2)
		return true;
#endif

	return false;
}

static int MemCardRead(TCHAR* szFilename, unsigned char* pData, int nSize)
{
	const char* szHeader  = "FB1 FC1 ";
	char szReadHeader[8] = "";

	bMemCardFC1Format = false;

	FILE* fp = _tfopen(szFilename, _T("rb"));
	if (fp == NULL) {
		return 1;
	}

	fread(szReadHeader, 1, 8, fp);
	if (memcmp(szReadHeader, szHeader, 8) == 0) {


		int nChunkSize = 0;
		int nVersion = 0;

		bMemCardFC1Format = true;

		fread(&nChunkSize, 1, 4, fp);
		if (nSize < nChunkSize - 32) {
			fclose(fp);
			return 1;
		}

		fread(&nVersion, 1, 4, fp);
		if (nVersion < nMinVersion) {
			fclose(fp);
			return 1;
		}
		fread(&nVersion, 1, 4, fp);

		fseek(fp, 0x0C, SEEK_CUR);

		fread(pData, 1, nChunkSize - 32, fp);
	} else {

		fseek(fp, 0, SEEK_END);
		long nFileSize = ftell(fp);
		fseek(fp, 0x00, SEEK_SET);

		if (nFileSize == 0x108 || nFileSize == 0x100) {
			bMemCardFC1Format = false;
			memset(pData, 0xFF, nSize);
			int nReadSize = (nFileSize <= nSize) ? (int)nFileSize : nSize;
			fread(pData, 1, nReadSize, fp);
			if (nFileSize == 0x100 && nSize >= 0x108) {
				memset(pData + 0x100, 0xFF, 4);
				pData[0x104] = 0x07;
				pData[0x105] = 0xFF;
				pData[0x106] = 0xFF;
				pData[0x107] = 0xFF;
			}
		} else {
			unsigned char* pTemp = (unsigned char*)malloc(nSize >> 1);

			memset(pData, 0, nSize);

			if (pTemp) {
				fread(pTemp, 1, nSize >> 1, fp);

				for (int i = 1; i < nSize; i += 2) {
					pData[i] = pTemp[i >> 1];
				}

				free(pTemp);
				pTemp = NULL;
			}
		}
	}

	fclose(fp);

	return 0;
}

static int MemCardWrite(TCHAR* szFilename, unsigned char* pData, int nSize)
{
	FILE* fp = _tfopen(szFilename, _T("wb"));
	if (fp == NULL) {
		return 1;
	}

	bool bRawBin = false;
	if (szFilename) {
		int len = (int)_tcslen(szFilename);
		if (len >= 4 && _tcsicmp(szFilename + len - 4, _T(".bin")) == 0) {
			bRawBin = true;
		}
	}

	if (bRawBin) {
		fwrite(pData, 1, nSize, fp);
	} else if (bMemCardFC1Format) {


		const char* szFileHeader  = "FB1 ";
		const char* szChunkHeader = "FC1 ";
		const int nZero = 0;

		int nChunkSize = nSize + 32;

		fwrite(szFileHeader, 1, 4, fp);
		fwrite(szChunkHeader, 1, 4, fp);

		fwrite(&nChunkSize, 1, 4, fp);

		fwrite(&nBurnVer, 1, 4, fp);
		fwrite(&nMinVersion, 1, 4, fp);

		fwrite(&nZero, 1, 4, fp);
		fwrite(&nZero, 1, 4, fp);
		fwrite(&nZero, 1, 4, fp);

		fwrite(pData, 1, nSize, fp);
	} else {


		unsigned char* pTemp = (unsigned char*)malloc(nSize >> 1);
		if (pTemp) {
			for (int i = 1; i < nSize; i += 2) {
				pTemp[i >> 1] = pData[i];
			}

			fwrite(pTemp, 1, nSize >> 1, fp);

			free(pTemp);
			pTemp = NULL;
		}
	}

	fclose(fp);

	return 0;
}

static int MemCardDoGetSize(struct BurnArea* pba)
{
	nMemoryCardSize = pba->nLen;

	return 0;
}

static int MemCardGetSize()
{
	BurnAcb = MemCardDoGetSize;
	BurnAreaScan(ACB_MEMCARD | ACB_MEMCARD_ACTION, &nMinVersion);

	return 0;
}

static bool MemCardFileDialog(bool bSave, const TCHAR* szTitle, const QString& szFilter, const QString& szStartDir, const QString& szDefault, TCHAR* szFile)
{
	int bOldPause = bRunPause;
	bRunPause = 1;
	const QString szStart = szDefault.isEmpty() ? szStartDir : QDir(szStartDir).filePath(szDefault);
	QString szChoice = bSave
		? QFileDialog::getSaveFileName(NULL, QString::fromUtf8(szTitle), szStart, szFilter)
		: QFileDialog::getOpenFileName(NULL, QString::fromUtf8(szTitle), szStart, szFilter);
	bRunPause = bOldPause;

	if (szChoice.isEmpty()) {
		return false;
	}
	if (bSave && QFileInfo(szChoice).suffix().isEmpty()) {
		szChoice += QStringLiteral(".fc");
	}
	_tcsncpy(szFile, szChoice.toUtf8().constData(), MAX_PATH - 1);
	szFile[MAX_PATH - 1] = 0;
	return true;
}

static QString CardFilter(const TCHAR* szWho)
{
	return QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_DISK_FILE_CARD, true)).replace(QStringLiteral("%s"), QString::fromUtf8(szWho));
}

int	MemCardCreate()
{
	_stprintf(szMemoryCardFile, _T("memorycard"));
	if (!MemCardFileDialog(true, FBALoadStringEx(hAppInst, IDS_MEMCARD_CREATE, true), CardFilter(_T(APP_TITLE)) + QStringLiteral(" (*.fc)"), QDir::currentPath(), QStringLiteral("memorycard.fc"), szMemoryCardFile)) {
		return 1;
	}

	{
		unsigned char* pCard;

		MemCardGetSize();

		pCard = (unsigned char*)malloc(nMemoryCardSize);
		memset(pCard, 0, nMemoryCardSize);

		bMemCardFC1Format = true;

		if (MemCardWrite(szMemoryCardFile, pCard, nMemoryCardSize)) {
			free(pCard);
			return 1;
		}

		if (pCard) {
			free(pCard);
			pCard = NULL;
		}
	}

	nMemoryCardStatus = 1;

	return 0;
}

int	MemCardSelect()
{
	const QString szFilter = QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_DISK_ALL_CARD, true)) + QStringLiteral(" (*.fc MEMCARD.\?\?\?)")
		+ QStringLiteral(";;") + CardFilter(_T(APP_TITLE)) + QStringLiteral(" (*.fc)")
		+ QStringLiteral(";;") + CardFilter(_T("MAME")) + QStringLiteral(" (MEMCARD.\?\?\?)");
	if (!MemCardFileDialog(false, FBALoadStringEx(hAppInst, IDS_MEMCARD_SELECT, true), szFilter, QDir::currentPath(), QString(), szMemoryCardFile)) {
		return 1;
	}

	MemCardGetSize();

	if (nMemoryCardSize <= 0) {
		return 1;
	}

	nMemoryCardStatus = 1;

	return 0;
}

static int MemCardDoInsert(struct BurnArea* pba)
{
	if (MemCardRead(szMemoryCardFile, (unsigned char*)pba->Data, pba->nLen)) {
		return 1;
	}

	nMemoryCardStatus |= 2;

	return 0;
}

int	MemCardInsert()
{
	if ((nMemoryCardStatus & 1) && (nMemoryCardStatus & 2) == 0) {
		BurnAcb = MemCardDoInsert;
		BurnAreaScan(ACB_WRITE | ACB_MEMCARD | ACB_MEMCARD_ACTION, &nMinVersion);
	}

	return 0;
}

static int MemCardDoEject(struct BurnArea* pba)
{
	if (MemCardWrite(szMemoryCardFile, (unsigned char*)pba->Data, pba->nLen) == 0) {
		nMemoryCardStatus &= ~2;

		return 0;
	}

	return 1;
}

int	MemCardEject()
{
	if ((nMemoryCardStatus & 1) && (nMemoryCardStatus & 2)) {
		BurnAcb = MemCardDoEject;
		nMinVersion = 0;
		BurnAreaScan(ACB_READ | ACB_MEMCARD | ACB_MEMCARD_ACTION, &nMinVersion);
	}

	return 0;
}

int	MemCardToggle()
{
	if (nMemoryCardStatus & 1) {
		if (nMemoryCardStatus & 2) {
			return MemCardEject();
		} else {
			return MemCardInsert();
		}
	}

	return 1;
}

const TCHAR* MemCardFileName()
{
	return szMemoryCardFile;
}

#ifdef BUILD_PGM2
extern INT32 Pgm2MaxCardSlots;
extern INT32 Pgm2ActiveCardSlot;
extern INT32 pgm2GetCardRomTemplate(UINT8* buffer, INT32 maxSize);

bool IsPGM2WithCards()
{
	UINT32 hw = BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK;
	return (hw == HARDWARE_IGS_PGM2 && Pgm2MaxCardSlots > 0);
}

INT32 MemCardPGM2Slots()
{
	return Pgm2MaxCardSlots;
}

TCHAR szPgm2CardFile[4][MAX_PATH];
int nPgm2CardStatus[4] = {0, 0, 0, 0};


int MemCardCreatePGM2Slot(int slot)
{
	if (slot < 0 || slot >= 4) return 1;

	TCHAR* gameName = BurnDrvGetText(DRV_NAME);
	if (!gameName) return 1;

	QDir().mkpath(QStringLiteral("config/memcards"));

	_stprintf(szPgm2CardFile[slot], _T("config/memcards/%s_card_p%d.bin"), gameName, slot + 1);

	unsigned char cardData[0x108];
	int cardLen = pgm2GetCardRomTemplate(cardData, sizeof(cardData));
	if (cardLen <= 0) {
		memset(cardData, 0xFF, sizeof(cardData));
		cardData[0x104] = 0x07;
		cardLen = 0x108;
	}

	FILE* fp = _tfopen(szPgm2CardFile[slot], _T("wb"));
	if (!fp) return 1;
	fwrite(cardData, 1, cardLen, fp);
	fclose(fp);

	nPgm2CardStatus[slot] |= 1;
	return 0;
}

int MemCardSelectPGM2Slot(int slot)
{
	if (slot < 0 || slot >= 4) return 1;

	const QString szFilter = QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_DISK_ALL_CARD, true)) + QStringLiteral(" (*.fc *.bin)");

	_tcscpy(szPgm2CardFile[slot], _T(""));
	QDir().mkpath(QStringLiteral("config/memcards"));
	if (!MemCardFileDialog(false, FBALoadStringEx(hAppInst, IDS_MEMCARD_SELECT, true), szFilter, QDir(QStringLiteral("config/memcards")).absolutePath(), QString(), szPgm2CardFile[slot])) {
		return 1;
	}

	Pgm2ActiveCardSlot = slot;
	MemCardGetSize();
	if (nMemoryCardSize <= 0) {
		szPgm2CardFile[slot][0] = _T('\0');
		return 1;
	}

	nPgm2CardStatus[slot] |= 1;
	return 0;
}

static int MemCardDoInsertSlot(struct BurnArea* pba)
{
	int slot = Pgm2ActiveCardSlot;
	if (slot < 0 || slot >= 4) return 1;

	if (MemCardRead(szPgm2CardFile[slot], (unsigned char*)pba->Data, pba->nLen)) {
		return 1;
	}

	nPgm2CardStatus[slot] |= 2;
	return 0;
}

int MemCardInsertPGM2Slot(int slot)
{
	if (slot < 0 || slot >= 4) return 1;
	if (!(nPgm2CardStatus[slot] & 1)) return 1;
	if (nPgm2CardStatus[slot] & 2) return 1;

	Pgm2ActiveCardSlot = slot;
	BurnAcb = MemCardDoInsertSlot;
	nMinVersion = 0;
	BurnAreaScan(ACB_WRITE | ACB_MEMCARD | ACB_MEMCARD_ACTION, &nMinVersion);

	return 0;
}

static int MemCardDoEjectSlot(struct BurnArea* pba)
{
	int slot = Pgm2ActiveCardSlot;
	if (slot < 0 || slot >= 4) return 1;

	if (MemCardWrite(szPgm2CardFile[slot], (unsigned char*)pba->Data, pba->nLen) == 0) {
		nPgm2CardStatus[slot] &= ~2;
	}
	return 0;
}

int MemCardEjectPGM2Slot(int slot)
{
	if (slot < 0 || slot >= 4) return 1;
	if (!(nPgm2CardStatus[slot] & 1)) return 1;
	if (!(nPgm2CardStatus[slot] & 2)) return 1;

	Pgm2ActiveCardSlot = slot;
	BurnAcb = MemCardDoEjectSlot;
	nMinVersion = 0;
	BurnAreaScan(ACB_READ | ACB_MEMCARD | ACB_MEMCARD_ACTION, &nMinVersion);

	return 0;
}
#endif
