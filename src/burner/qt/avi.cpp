#include <QDialog>
#include <QRadioButton>
#include <QLabel>
#include <QPushButton>
#include <QBoxLayout>
#include <QImage>
#include <QBuffer>
#include <QDir>
#include <QWindow>
#include <vector>
#include <time.h>

#include "burner.h"
#include "scrn_qt.h"
#include "neocdlist.h"

INT32 nAviStatus = 0;
INT32 nAviIntAudio = 1;
INT32 nAvi3x = 0;
INT32 nAviSplit;

static char szAviFileName[MAX_PATH];
static bool bAviMJPEG = false;

static struct FBAVI {
	FILE* fp;
	INT32 nWidth, nHeight;
	INT32 nOutWidth, nOutHeight;
	UINT32 nFrameNum;
	UINT32 nAudBytes;
	UINT32 nMaxVid, nMaxAud;
	long nMoviStart;
	long nAviSize;
	long nAvihPos, nVidStrhPos, nAudStrhPos;
	std::vector<UINT32> Index;
	std::vector<UINT32> Bitmap;
} FBAvi;

static void W16(UINT16 v) { UINT8 b[2] = { (UINT8)v, (UINT8)(v >> 8) }; fwrite(b, 1, 2, FBAvi.fp); }
static void W32(UINT32 v) { UINT8 b[4] = { (UINT8)v, (UINT8)(v >> 8), (UINT8)(v >> 16), (UINT8)(v >> 24) }; fwrite(b, 1, 4, FBAvi.fp); }
static void WCC(const char* c) { fwrite(c, 1, 4, FBAvi.fp); }
static void Patch32(long nPos, UINT32 v) { const long nOld = ftell(FBAvi.fp); fseek(FBAvi.fp, nPos, SEEK_SET); W32(v); fseek(FBAvi.fp, nOld, SEEK_SET); }

static INT32 MakeBitmap()
{
	if (pVidImage == NULL) {
		return 1;
	}

	const INT32 w = FBAvi.nWidth, h = FBAvi.nHeight;
	const UINT8* pSrc = pVidImage + nVidImageLeft * nVidImageBPP;
	const bool bVertical = (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) != 0;
	const bool bFlipped = (BurnDrvGetFlags() & BDF_ORIENTATION_FLIPPED) != 0;

	auto Pixel = [&](INT32 sx, INT32 sy) -> UINT32 {
		const UINT8* p = pSrc + sy * nVidImagePitch + sx * nVidImageBPP;
		if (nVidImageBPP == 4) {
			return *(const UINT32*)p | 0xFF000000;
		}
		if (nVidImageBPP == 2) {
			const UINT32 c = *(const UINT16*)p;
			UINT32 r, g, b;
			if (nVidImageDepth == 15) {
				r = (c >> 10) & 0x1F; g = (c >> 5) & 0x1F; b = c & 0x1F;
				g = (g << 3) | (g >> 2);
			} else {
				r = (c >> 11) & 0x1F; g = (c >> 5) & 0x3F; b = c & 0x1F;
				g = (g << 2) | (g >> 4);
			}
			return 0xFF000000 | (((r << 3) | (r >> 2)) << 16) | (g << 8) | ((b << 3) | (b >> 2));
		}
		return 0xFF000000 | (p[2] << 16) | (p[1] << 8) | p[0];
	};

	const INT32 z = nAvi3x;
	for (INT32 y = 0; y < h; y++) {
		for (INT32 x = 0; x < w; x++) {
			INT32 sx, sy;
			if (bVertical) {
				if (bFlipped) { sx = y; sy = w - 1 - x; } else { sx = h - 1 - y; sy = x; }
			} else if (bFlipped) {
				sx = w - 1 - x; sy = h - 1 - y;
			} else {
				sx = x; sy = y;
			}
			const UINT32 c = Pixel(sx, sy);
			for (INT32 yy = 0; yy < z; yy++) {
				UINT32* d = &FBAvi.Bitmap[(size_t)(y * z + yy) * FBAvi.nOutWidth + x * z];
				for (INT32 xx = 0; xx < z; xx++) d[xx] = c;
			}
		}
	}
	return 0;
}

static void WriteChunk(const char* szId, const void* pData, UINT32 nSize, UINT32 nFlags)
{
	const long nOffset = ftell(FBAvi.fp) - FBAvi.nMoviStart;
	WCC(szId);
	W32(nSize);
	fwrite(pData, 1, nSize, FBAvi.fp);
	if (nSize & 1) fputc(0, FBAvi.fp);
	FBAvi.Index.push_back(*(const UINT32*)szId);
	FBAvi.Index.push_back(nFlags);
	FBAvi.Index.push_back((UINT32)nOffset);
	FBAvi.Index.push_back(nSize);
	FBAvi.nAviSize += 8 + nSize + (nSize & 1);
}

static INT32 AviCreateFile()
{
	QDir().mkpath(QStringLiteral("avi"));

	if (nAviSplit == 0) {
		time_t currentTime;
		time(&currentTime);
		const tm* tmTime = localtime(&currentTime);
		snprintf(szAviFileName, sizeof(szAviFileName), "avi/%s-%.2d-%.2d-%.2d%.2d%.2d", IsCDGame() ? CDInfo_GamePrefix() : BurnDrvGetText(DRV_NAME),
			tmTime->tm_mon + 1, tmTime->tm_mday, tmTime->tm_hour, tmTime->tm_min, tmTime->tm_sec);
	}

	char szFilePath[MAX_PATH * 2];
	snprintf(szFilePath, sizeof(szFilePath), "%s_%X.avi", szAviFileName, nAviSplit);
	FBAvi.fp = fopen(szFilePath, "wb");
	if (FBAvi.fp == NULL) {
		bprintf(0, _T("    AVI Error: couldn't create %s.\n"), szFilePath);
		return 1;
	}
	bprintf(0, _T("    AVI: recording to %s\n"), szFilePath);
	return 0;
}

static void AviWriteHeaders()
{
	const UINT32 nFrameBytes = (UINT32)nBurnSoundLen << 2;
	const UINT32 nVidSize = (UINT32)FBAvi.nOutWidth * FBAvi.nOutHeight * 4;
	const bool bAudio = nAviIntAudio != 0;
	const UINT32 nStrlVid = 4 + (8 + 56) + (8 + 40);
	const UINT32 nStrlAud = 4 + (8 + 56) + (8 + 18);
	const UINT32 nHdrl = 4 + (8 + 56) + (8 + nStrlVid) + (bAudio ? (8 + nStrlAud) : 0);

	WCC("RIFF"); W32(0); WCC("AVI ");
	WCC("LIST"); W32(nHdrl); WCC("hdrl");

	WCC("avih"); W32(56);
	FBAvi.nAvihPos = ftell(FBAvi.fp);
	W32((UINT32)(100000000.0 / nBurnFPS));
	W32(0);
	W32(0);
	W32(0x10);
	W32(0);
	W32(0);
	W32(bAudio ? 2 : 1);
	W32(0);
	W32(FBAvi.nOutWidth); W32(FBAvi.nOutHeight);
	W32(0); W32(0); W32(0); W32(0);

	WCC("LIST"); W32(nStrlVid); WCC("strl");
	WCC("strh"); W32(56);
	FBAvi.nVidStrhPos = ftell(FBAvi.fp);
	WCC("vids");
	if (bAviMJPEG) WCC("MJPG"); else W32(0);
	W32(0); W16(0); W16(0); W32(0);
	W32(100);
	W32(nBurnFPS);
	W32(0);
	W32(0);
	W32(nVidSize);
	W32(0xFFFFFFFF);
	W32(0);
	W16(0); W16(0); W16(FBAvi.nOutWidth); W16(FBAvi.nOutHeight);
	WCC("strf"); W32(40);
	W32(40); W32(FBAvi.nOutWidth); W32(FBAvi.nOutHeight);
	W16(1);
	W16(bAviMJPEG ? 24 : 32);
	if (bAviMJPEG) WCC("MJPG"); else W32(0);
	W32(bAviMJPEG ? FBAvi.nOutWidth * FBAvi.nOutHeight * 3 : nVidSize);
	W32(0); W32(0); W32(0); W32(0);

	if (bAudio) {
		WCC("LIST"); W32(nStrlAud); WCC("strl");
		WCC("strh"); W32(56);
		FBAvi.nAudStrhPos = ftell(FBAvi.fp);
		WCC("auds"); W32(0);
		W32(0); W16(0); W16(0); W32(0);
		W32(4);
		W32((UINT32)(nFrameBytes * ((double)nBurnFPS / 100)));
		W32(0);
		W32(0);
		W32(nFrameBytes);
		W32(0xFFFFFFFF);
		W32(4);
		W16(0); W16(0); W16(0); W16(0);
		WCC("strf"); W32(18);
		W16(1);
		W16(2);
		W32(nBurnSoundRate);
		W32(nBurnSoundRate * 4);
		W16(4);
		W16(16);
		W16(0);
	}

	WCC("LIST"); W32(0); FBAvi.nMoviStart = ftell(FBAvi.fp); WCC("movi");
	FBAvi.nAviSize = FBAvi.nMoviStart + 4;
}

static void AviCloseFile()
{
	if (FBAvi.fp == NULL) {
		return;
	}

	const long nMoviEnd = ftell(FBAvi.fp);
	Patch32(FBAvi.nMoviStart - 4, (UINT32)(nMoviEnd - FBAvi.nMoviStart));
	WCC("idx1");
	W32((UINT32)(FBAvi.Index.size() * 4));
	for (UINT32 v : FBAvi.Index) {
		fwrite(&v, 1, 4, FBAvi.fp);
	}
	const long nEnd = ftell(FBAvi.fp);
	Patch32(4, (UINT32)(nEnd - 8));

	const double fSecs = FBAvi.nFrameNum ? FBAvi.nFrameNum * 100.0 / nBurnFPS : 1.0;
	Patch32(FBAvi.nAvihPos + 4, (UINT32)((nEnd - FBAvi.nMoviStart) / fSecs));
	Patch32(FBAvi.nAvihPos + 16, FBAvi.nFrameNum);
	Patch32(FBAvi.nAvihPos + 28, FBAvi.nMaxVid > FBAvi.nMaxAud ? FBAvi.nMaxVid : FBAvi.nMaxAud);
	Patch32(FBAvi.nVidStrhPos + 32, FBAvi.nFrameNum);
	Patch32(FBAvi.nVidStrhPos + 36, FBAvi.nMaxVid);
	if (nAviIntAudio) {
		Patch32(FBAvi.nAudStrhPos + 32, FBAvi.nAudBytes / 4);
	}

	fclose(FBAvi.fp);
	FBAvi.fp = NULL;
}

INT32 AviStart_INT();
void AviStop_INT();

static INT32 AviCheckSizeChanged()
{
	INT32 nW, nH;
	BurnDrvGetVisibleSize(&nW, &nH);
	if (nW != FBAvi.nWidth || nH != FBAvi.nHeight) {
		nAviSplit++;
		AviStop_INT();
		AviStart_INT();
		return 1;
	}
	return 0;
}

INT32 AviRecordFrame(INT32 bDraw)
{
	if (FBAvi.fp == NULL) {
		return 1;
	}

	if (AviCheckSizeChanged()) {
		return 0;
	}

	if (bDraw) {
		if (MakeBitmap()) {
			return 1;
		}

		if (bAviMJPEG) {
			const QImage Image((const uchar*)FBAvi.Bitmap.data(), FBAvi.nOutWidth, FBAvi.nOutHeight, FBAvi.nOutWidth * 4, QImage::Format_RGB32);
			QByteArray Jpeg;
			QBuffer Buffer(&Jpeg);
			Buffer.open(QIODevice::WriteOnly);
			if (!Image.save(&Buffer, "JPG", 95)) {
				return 1;
			}
			WriteChunk("00dc", Jpeg.constData(), (UINT32)Jpeg.size(), 0x10);
			if ((UINT32)Jpeg.size() > FBAvi.nMaxVid) FBAvi.nMaxVid = (UINT32)Jpeg.size();
		} else {
			const UINT32 nRow = (UINT32)FBAvi.nOutWidth * 4;
			std::vector<UINT8> Frame((size_t)nRow * FBAvi.nOutHeight);
			for (INT32 y = 0; y < FBAvi.nOutHeight; y++) {
				memcpy(&Frame[(size_t)y * nRow], &FBAvi.Bitmap[(size_t)(FBAvi.nOutHeight - 1 - y) * FBAvi.nOutWidth], nRow);
			}
			WriteChunk("00dc", Frame.data(), (UINT32)Frame.size(), 0x10);
			if ((UINT32)Frame.size() > FBAvi.nMaxVid) FBAvi.nMaxVid = (UINT32)Frame.size();
		}
	} else {
		WriteChunk("00dc", NULL, 0, 0);
	}
	FBAvi.nFrameNum++;

	if (nAviIntAudio && nAudNextSound) {
		const UINT32 nBytes = (UINT32)nBurnSoundLen << 2;
		WriteChunk("01wb", nAudNextSound, nBytes, 0x10);
		FBAvi.nAudBytes += nBytes;
		if (nBytes > FBAvi.nMaxAud) FBAvi.nMaxAud = nBytes;
	}

	if ((FBAvi.nAviSize >= 2000000000 && (FBAvi.nFrameNum % 60) == 0) || FBAvi.nAviSize >= 3900000000L - 2L * (long)FBAvi.nMaxVid) {
		nAviSplit++;
		AviStop_INT();
		AviStart_INT();
	}

	return 0;
}

void AviStop_INT()
{
	if (nAviStatus) {
		AviCloseFile();
		bprintf(0, _T(" ** AVI recording finished.\n"));
	}
	nAviStatus = 0;
	FBAvi.Index.clear();
	FBAvi.Index.shrink_to_fit();
	FBAvi.Bitmap.clear();
	FBAvi.Bitmap.shrink_to_fit();
	FBAvi.fp = NULL;
	FBAvi.nFrameNum = FBAvi.nAudBytes = FBAvi.nMaxVid = FBAvi.nMaxAud = 0;
}

void AviStop()
{
	nAviSplit = -1;
	AviStop_INT();
}

INT32 AviStart_INT()
{
	if (nAvi3x < 1 || nAvi3x > 3) {
		nAvi3x = 2;
	}

	BurnDrvGetVisibleSize(&FBAvi.nWidth, &FBAvi.nHeight);
	FBAvi.nOutWidth = FBAvi.nWidth * nAvi3x;
	FBAvi.nOutHeight = FBAvi.nHeight * nAvi3x;
	if (FBAvi.nOutWidth <= 0 || FBAvi.nOutHeight <= 0) {
		return 1;
	}
	FBAvi.Bitmap.assign((size_t)FBAvi.nOutWidth * FBAvi.nOutHeight, 0);
	FBAvi.Index.clear();
	FBAvi.nFrameNum = FBAvi.nAudBytes = FBAvi.nMaxVid = FBAvi.nMaxAud = 0;

	if (AviCreateFile()) {
		return 1;
	}
	AviWriteHeaders();

	nAviStatus = 1;
	return 0;
}

INT32 AviStart()
{
	if (!bDrvOkay) {
		return 1;
	}

	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("Video Compression"));
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
	QRadioButton* pRaw = new QRadioButton(QStringLiteral("Full Frames (Uncompressed)"), &Dlg);
	QRadioButton* pJpeg = new QRadioButton(QStringLiteral("Motion JPEG (quality 95)"), &Dlg);
	(bAviMJPEG ? pJpeg : pRaw)->setChecked(true);
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), &Dlg);
	pOk->setDefault(true);
	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addStretch(1);
	pButtons->addWidget(pCancel);
	pButtons->addWidget(pOk);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addWidget(new QLabel(QStringLiteral("Compressor:"), &Dlg));
	pLayout->addWidget(pRaw);
	pLayout->addWidget(pJpeg);
	{
		INT32 nW = 0, nH = 0;
		BurnDrvGetVisibleSize(&nW, &nH);
		const INT32 nZoom = (nAvi3x < 1 || nAvi3x > 3) ? 2 : nAvi3x;
		const double fMBs = (double)nW * nH * 4 * nZoom * nZoom * nBurnFPS / 100 / 1048576;
		pLayout->addWidget(new QLabel(QStringLiteral("Uncompressed: about %1 MB a second at %2x (a new file every 2 GB).").arg(fMBs, 0, 'f', 0).arg(nZoom), &Dlg));
	}
	pLayout->addLayout(pButtons);
	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.accept(); });
	QObject::connect(pCancel, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });

	const INT32 nOldPause = bRunPause;
	bRunPause = 1;
	const bool bOk = Dlg.exec() == QDialog::Accepted;
	bRunPause = nOldPause;
	if (!bOk) {
		return 1;
	}
	bAviMJPEG = pJpeg->isChecked();

	nAviSplit = 0;
	return AviStart_INT();
}
