#include <QFileDialog>
#include <QDir>
#include <QStandardPaths>

#include "burner.h"
#include "neocdlist.h"

FILE *WaveLog=NULL;

static void WriteLE16(FILE* Hand, UINT16 v) { UINT8 b[2] = { (UINT8)v, (UINT8)(v >> 8) }; fwrite(b, 1, 2, Hand); }
static void WriteLE32(FILE* Hand, UINT32 v) { UINT8 b[4] = { (UINT8)v, (UINT8)(v >> 8), (UINT8)(v >> 16), (UINT8)(v >> 24) }; fwrite(b, 1, 4, Hand); }

static int WaveLogHeaderStart(FILE *Hand,int nSamRate)
{
	if (Hand==NULL)
		return 1;
	fwrite("RIFF    WAVEfmt ",1,0x10,Hand);
	WriteLE32(Hand, 0x10);
	WriteLE16(Hand, 1);
	WriteLE16(Hand, 2);
	WriteLE32(Hand, nSamRate);
	WriteLE32(Hand, nSamRate * 4);
	WriteLE16(Hand, 4);
	WriteLE16(Hand, 16);
	fwrite("data    ",1,0x08,Hand);
	return 0;
}

static int WaveLogHeaderFillIn(FILE *Hand)
{
	unsigned int nLen=0;
	if (Hand==NULL)
		return 1;
	fseek(Hand,0,SEEK_END); nLen=ftell(Hand);
	fseek(Hand,0x04,SEEK_SET); nLen-=8;  WriteLE32(Hand, nLen);
	fseek(Hand,0x28,SEEK_SET); nLen-=36; WriteLE32(Hand, nLen);
	fseek(Hand,0,SEEK_END);
	return 0;
}

int WaveLogStart()
{
	TCHAR szFilter[1024];
	TCHAR szName[MAX_PATH];
	int bOldPause;

	WaveLogStop();

	_stprintf(szFilter, FBALoadStringEx(hAppInst, IDS_DISK_FILE_SOUND, true), _T(APP_TITLE));
	_stprintf(szName, _T("%s.wav"), IsCDGame() ? CDInfo_GamePrefix() : BurnDrvGetText(DRV_NAME));
	QString szDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
	if (szDir.isEmpty()) szDir = QDir::homePath();

	bOldPause = bRunPause;
	bRunPause = 1;
	QString szFile = QFileDialog::getSaveFileName(NULL, QString(), QDir(szDir).filePath(QString::fromUtf8(szName)),
		QString::fromUtf8(szFilter) + QStringLiteral(" (*.wav)"));
	bRunPause = bOldPause;
	if (szFile.isEmpty()) {
		return 1;
	}
	if (QFileInfo(szFile).suffix().isEmpty()) {
		szFile += QStringLiteral(".wav");
	}

	{
		WaveLog=_tfopen(szFile.toUtf8().constData(),_T("wb"));
		if (WaveLog==NULL)
		{
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_DISK_CREATE));
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_DISK_SOUND));
			FBAPopupDisplay(PUF_TYPE_ERROR);
			return 1;
		}
		WaveLogHeaderStart(WaveLog,nAudSampleRate[nAudSelect]);

	}
	return 0;
}

int WaveLogStop()
{
	if (WaveLog)
	{
		WaveLogHeaderFillIn(WaveLog);
		fclose(WaveLog);

		WaveLog = NULL;
	}

	return 0;
}
