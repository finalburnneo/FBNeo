#include <QDialog>
#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QGridLayout>
#include <QBoxLayout>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QWindow>

#include "burner.h"
#include "scrn_qt.h"
#include "inputbuf.h"
#include "cdlist.h"

#include <unistd.h>
#include <strings.h>
#include <time.h>

#define MAX_METADATA 1024
static QString szMetadata;
static QString szStartupGame;
static QString szAuthorInfo;

INT32 nReplayStatus = 0;
bool bReplayStartPaused = false;
bool bReplayReadOnly = false;
bool bReplayShowMovement = false;
bool bReplayDontClose = false;
INT32 nReplayUndoCount = 0;
bool bReplayFrameCounterDisplay = 1;
INT32 movieFlags = 0;

INT32 is_netgame_or_recording()
{
	return (kNetGame | (movieFlags & (1<<1)));
}
bool bStartFromReset = true;
bool bWithNVRAM = false;
extern bool bWithEEPROM;
TCHAR szCurrentMovieFilename[MAX_PATH] = _T("");
UINT32 nTotalFrames = 0;
UINT32 nReplayCurrentFrame;

extern INT32 nReplayExternalDataCount;
extern UINT8 *ReplayExternalData;

#define MOVIE_FLAG_FROM_POWERON			(1<<1)
#define MOVIE_FLAG_WITH_NVRAM			(1<<2)

const UINT32 nMovieVersion = 0x0404;
const UINT32 nMinimumMovieVersion = 0x0404;
UINT32 nThisMovieVersion = 0;
UINT32 nThisFBVersion = 0;

UINT32 nStartFrame = 0;
static UINT32 nEndFrame;

static FILE* fp = NULL;
static INT32 nSizeOffset;

static short nPrevInputs[0x0100];

static INT32 nPrintInputsActive[2] = { 0, 0 };

static TCHAR szChoice[MAX_PATH] = _T("");

struct MovieExtInfo
{
	UINT32 year, month;
	UINT16 day, dayofweek;
	UINT32 hour, minute, second;
};

struct MovieExtInfo MovieInfo = { 0, 0, 0, 0, 0, 0, 0 };

static char *ReplayDecodeDateTime()
{
	static char ttime[64];
	int fixhour = (MovieInfo.hour>12) ? MovieInfo.hour-12 : MovieInfo.hour;
	if (fixhour == 0) fixhour = 12;
	sprintf(ttime, "%02d/%02d/%04d @ %02d:%02d:%02d%s", MovieInfo.month+1, MovieInfo.day, 2000 + (MovieInfo.year%100), fixhour, MovieInfo.minute, MovieInfo.second, (MovieInfo.hour>12) ? "pm" : "am");

	return &ttime[0];
}

static INT32 ReplayDialog();
static INT32 RecordDialog();
static INT32 DisplayReplayProperties(const TCHAR* szFile, void* pDialog);

INT32 RecordInput()
{
	struct BurnInputInfo bii;
	memset(&bii, 0, sizeof(bii));

	for (UINT32 i = 0; i < nGameInpCount; i++) {
		BurnDrvGetInputInfo(&bii, i);
		if (bii.pVal) {
			if (bii.nType & BIT_GROUP_ANALOG) {
				if (*bii.pShortVal != nPrevInputs[i]) {
					inputbuf_addbuffer(i);
					inputbuf_addbuffer(*bii.pShortVal >> 8);
					inputbuf_addbuffer(*bii.pShortVal & 0xFF);
					nPrevInputs[i] = *bii.pShortVal;
				}
			} else {
				if (*bii.pVal != nPrevInputs[i]) {
					inputbuf_addbuffer(i);
					inputbuf_addbuffer(*bii.pVal);
					nPrevInputs[i] = *bii.pVal;
				}
			}
		}
	}
	inputbuf_addbuffer(0xFF);

	if (nReplayExternalDataCount && ReplayExternalData) {
		for (INT32 i = 0; i < nReplayExternalDataCount; i++) {
			inputbuf_addbuffer(ReplayExternalData[i]);
		}
	}

	if (bReplayFrameCounterDisplay) {
		TCHAR framestring[15];
		_stprintf(framestring, _T("%d"), GetCurrentFrame() - nStartFrame);
		VidSNewTinyMsg(framestring);
	}

	return 0;
}

static void CheckRedraw()
{
	if (bRunPause) {
		VidRedraw();
		VidPaint(0);
	}
}

static void PrintInputsReset()
{
	nPrintInputsActive[0] = nPrintInputsActive[1] = -(60 * 5 * 2);
}

static inline void PrintInputsSetActive(UINT8 plyrnum)
{
	nPrintInputsActive[plyrnum] = GetCurrentFrame();
}

static void PrintInputs()
{
	struct BurnInputInfo bii;

	UINT8 UDLR[2][4];
	UINT8 BUTTONS[2][8];
	UINT8 OFFBUTTONS[2][8];
	TCHAR lines[3][64];

	memset(&lines, 0, sizeof(lines));
	memset(UDLR, 0, sizeof(UDLR));
	memset(BUTTONS, ' ', sizeof(BUTTONS));
	memset(OFFBUTTONS, ' ', sizeof(OFFBUTTONS));

	for (UINT32 i = 0; i < nGameInpCount; i++) {
		memset(&bii, 0, sizeof(bii));
		BurnDrvGetInputInfo(&bii, i);
		if (bii.pVal && bii.szInfo && bii.szInfo[0]) {
			if ((bii.nType & BIT_GROUP_ANALOG) && bii.pShortVal && *bii.pShortVal) {
				if (strcasecmp(bii.szInfo+2, " x-axis")==0 && bii.nType == BIT_GROUP_ANALOG) {
					if (bii.szInfo[1] == '1' || bii.szInfo[1] == '2') {
						if ((INT16)*bii.pShortVal > 0x80)
							UDLR[(bii.szInfo[1] - '1')][3] = 1;
						if ((INT16)*bii.pShortVal < -0x80)
							UDLR[(bii.szInfo[1] - '1')][2] = 1;
						PrintInputsSetActive(bii.szInfo[1] - '1');
					}
				}
				if (strcasecmp(bii.szInfo+2, " y-axis")==0 && bii.nType == BIT_GROUP_ANALOG) {
					if (bii.szInfo[1] == '1' || bii.szInfo[1] == '2') {
						if ((INT16)*bii.pShortVal > 0x80)
							UDLR[(bii.szInfo[1] - '1')][1] = 1;
						if ((INT16)*bii.pShortVal < -0x80)
							UDLR[(bii.szInfo[1] - '1')][0] = 1;
						PrintInputsSetActive(bii.szInfo[1] - '1');
					}
				}
			}
			if (*bii.pVal) {
				if (strcasecmp(bii.szInfo+2, " Up")==0) {
					if (bii.szInfo[1] == '1' || bii.szInfo[1] == '2') {
						UDLR[(bii.szInfo[1] - '1')][0] = 1;
						PrintInputsSetActive(bii.szInfo[1] - '1');
					}
				}
				if (strcasecmp(bii.szInfo+2, " Down")==0) {
					if (bii.szInfo[1] == '1' || bii.szInfo[1] == '2') {
						UDLR[(bii.szInfo[1] - '1')][1] = 1;
						PrintInputsSetActive(bii.szInfo[1] - '1');
					}
				}
				if (strcasecmp(bii.szInfo+2, " Left")==0) {
					if (bii.szInfo[1] == '1' || bii.szInfo[1] == '2') {
						UDLR[(bii.szInfo[1] - '1')][2] = 1;
						PrintInputsSetActive(bii.szInfo[1] - '1');
					}
				}
				if (strcasecmp(bii.szInfo+2, " Right")==0) {
					if (bii.szInfo[1] == '1' || bii.szInfo[1] == '2')  {
						UDLR[(bii.szInfo[1] - '1')][3] = 1;
						PrintInputsSetActive(bii.szInfo[1] - '1');
					}
				}
				if (strncasecmp(bii.szInfo+2, " fire ", 6)==0) {
					if (bii.szInfo[1] == '1' || bii.szInfo[1] == '2') {
						if (bii.szInfo[8] - '1' < 6) {
							BUTTONS[(bii.szInfo[1] - '1')][bii.szInfo[8] - '1'] = bii.szInfo[8];
							PrintInputsSetActive(bii.szInfo[1] - '1');
						}
					}
				}
			} else {
				if (strncasecmp(bii.szInfo+2, " fire ", 6)==0) {
					if (bii.szInfo[1] == '1' || bii.szInfo[1] == '2') {
						if (bii.szInfo[8] - '1' < 6)
							OFFBUTTONS[(bii.szInfo[1] - '1')][bii.szInfo[8] - '1'] = bii.szInfo[8];
					}
				}
			}
		}
	}

	VidSNewJoystickMsg(NULL);

	int got_shadow = 0;
	for (INT32 player = 0; player < 2; player++) {
		if (GetCurrentFrame() < nPrintInputsActive[player] + (60*5)) {
			INT32 nLen = (player == 1) ? _tcslen(lines[0]) : 0;
			_stprintf(lines[0] + nLen, _T("  ^  %c%c%c  "), OFFBUTTONS[player][0], OFFBUTTONS[player][1], OFFBUTTONS[player][2]);
			_stprintf(lines[1] + nLen, _T(" < >      "));
			_stprintf(lines[2] + nLen, _T("  v  %c%c%c  "), OFFBUTTONS[player][3], OFFBUTTONS[player][4], OFFBUTTONS[player][5]);
			got_shadow |= 1 << (4 + player);
		}
	}

	if (got_shadow) {
		VidSNewJoystickMsg(lines[0], 0x404040, 20, 0 | 4 | got_shadow);
		VidSNewJoystickMsg(lines[1], 0x404040, 20, 1 | 4 | got_shadow);
		VidSNewJoystickMsg(lines[2], 0x404040, 20, 2 | 4 | got_shadow);
	}

	INT32 nLen = 0;
	for (INT32 player = 0; player < 2; player++) {
		if (player == 1) nLen = _tcslen(lines[0]);
		_stprintf(lines[0] + nLen, _T("  %c  %c%c%c  "), UDLR[player][0] ? '^' : ' ', BUTTONS[player][0], BUTTONS[player][1], BUTTONS[player][2]);
		_stprintf(lines[1] + nLen, _T(" %c %c      "), UDLR[player][2] ? '<' : ' ', UDLR[player][3] ? '>' : ' ');
		_stprintf(lines[2] + nLen, _T("  %c  %c%c%c  "), UDLR[player][1] ? 'v' : ' ', BUTTONS[player][3], BUTTONS[player][4], BUTTONS[player][5]);
	}

	if (got_shadow) {
		VidSNewJoystickMsg(lines[0], 0xffffff, 20, 0 | got_shadow);
		VidSNewJoystickMsg(lines[1], 0xffffff, 20, 1 | got_shadow);
		VidSNewJoystickMsg(lines[2], 0xffffff, 20, 2 | got_shadow);
	}
}

static void DisplayPlayingFrame()
{
	TCHAR framestring[32];
	_stprintf(framestring, _T("%d / %d"), GetCurrentFrame() - nStartFrame, nTotalFrames);
	VidSNewTinyMsg(framestring);
}

INT32 ReplayInput()
{
	UINT8 n;
	struct BurnInputInfo bii;
	memset(&bii, 0, sizeof(bii));

	if (inputbuf_eof()) {
		bprintf(0, _T("eof at beginning of ReplayInput()!\n"));
		StopReplay();
		return 1;
	}

	for (UINT32 i = 0; i < nGameInpCount; i++) {
		BurnDrvGetInputInfo(&bii, i);
		if (bii.pVal) {
			if (bii.nType & BIT_GROUP_ANALOG) {
				*bii.pShortVal = nPrevInputs[i];
			} else {
				*bii.pVal = nPrevInputs[i];
			}
		}
	}

	while ((n = inputbuf_getbuffer()) != 0xFF) {
		BurnDrvGetInputInfo(&bii, n);
		if (bii.pVal) {
			if (bii.nType & BIT_GROUP_ANALOG) {
				const UINT16 nHi = inputbuf_getbuffer();
				const UINT16 nLo = inputbuf_getbuffer();
				*bii.pShortVal = nPrevInputs[n] = (nHi << 8) | nLo;
			} else {
				*bii.pVal = nPrevInputs[n] = inputbuf_getbuffer();
			}
		} else {
			inputbuf_getbuffer();
		}
	}

	if (nReplayExternalDataCount && ReplayExternalData) {
		for (INT32 i = 0; i < nReplayExternalDataCount; i++) {
			ReplayExternalData[i] = inputbuf_getbuffer();
		}
	}

	if (bReplayFrameCounterDisplay) {
		DisplayPlayingFrame();
	}

	if (bReplayShowMovement) {
		PrintInputs();
	}

	if ( (GetCurrentFrame()-nStartFrame) == (nTotalFrames-1) ) {
		bprintf(0, _T("*** Replay: pausing before end of video!  Input-eof?: %x\n"), inputbuf_eof());
		SetPauseMode(1);
	}

	if (inputbuf_eof()) {
		StopReplay();
		return 1;
	} else {
		return 0;
	}
}

INT32 StartRecord()
{
	INT32 nRet;
	INT32 bOldPause;

	fp = NULL;
	movieFlags = 0;

	bOldPause = bRunPause;
	bRunPause = 1;
	nRet = RecordDialog();
	bRunPause = bOldPause;

	if (nRet == 0) {
		return 1;
	}

	bReplayReadOnly = false;
	bReplayShowMovement = false;

	{
		memset(&MovieInfo, 0, sizeof(MovieInfo));
		time_t nLocalTime = time(NULL);
		tm* tmLocalTime = localtime(&nLocalTime);

		MovieInfo.hour		= tmLocalTime->tm_hour;
		MovieInfo.minute	= tmLocalTime->tm_min;
		MovieInfo.second	= tmLocalTime->tm_sec;
		MovieInfo.month		= tmLocalTime->tm_mon;
		MovieInfo.day		= tmLocalTime->tm_mday;
		MovieInfo.dayofweek	= tmLocalTime->tm_wday;
		MovieInfo.year		= tmLocalTime->tm_year;
	}

	if (bStartFromReset) {
		movieFlags |= MOVIE_FLAG_FROM_POWERON;
		if (bWithNVRAM) {
			movieFlags |= MOVIE_FLAG_WITH_NVRAM;
		}

		if(!StartFromReset(NULL, bWithNVRAM)) {
			bprintf(0, _T("*** Replay(record): error starting game.\n"));
			movieFlags = 0;
			return 1;
		}
	} else {
		StateRewindReset();
	}

	{
		const char szFileHeader[] = "FB1 ";
		fp = _tfopen(szChoice, _T("w+b"));
		_tcscpy(szCurrentMovieFilename, szChoice);

		nRet = 0;
		if (fp == NULL) {
			nRet = 1;
		} else {
			fwrite(&szFileHeader, 1, 4, fp);
			INT32 flags_offset = ftell(fp);
			fwrite(&movieFlags, 1, 4, fp);
			if (bStartFromReset) {
				if (movieFlags & MOVIE_FLAG_WITH_NVRAM) {
					bWithEEPROM = true;
					nRet = BurnStateSaveEmbed(fp, -1, 0);
					bWithEEPROM = false;
					if (nRet == -1) {
						fseek(fp, flags_offset, SEEK_SET);
						movieFlags &= ~MOVIE_FLAG_WITH_NVRAM;
						fwrite(&movieFlags, 1, 4, fp);
					}
					nRet = 1;
				} else {
					nRet = 1;
				}
			}
			else
			{
				bWithEEPROM = true;
				nRet = BurnStateSaveEmbed(fp, -1, 1);
				bWithEEPROM = false;
			}
			if (nRet >= 0) {
				const char szChunkHeader[] = "FR1 ";
				INT32 nZero = 0;

				fwrite(&szChunkHeader, 1, 4, fp);

				nSizeOffset = ftell(fp);

				fwrite(&nZero, 1, 4, fp);

				fwrite(&nZero, 1, 4, fp);

				fwrite(&nZero, 1, 4, fp);
				fwrite(&nMovieVersion, 1, 4, fp);

				fwrite(&MovieInfo, 1, sizeof(MovieInfo), fp);

				fwrite(&nBurnVer, 1, 4, fp);

				INT32 derp = ftell(fp);
				bprintf(0, _T("embedding inputbuf at %d\n"), derp);

				nRet = inputbuf_embed(fp);
			}
		}
	}

	if (nRet) {
		if (fp) {
			fclose(fp);
			fp = NULL;
		}

		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_DISK_CREATE));
		FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_DISK_REPLAY));
		FBAPopupDisplay(PUF_TYPE_ERROR);
		movieFlags = 0;

		return 1;
	} else {
		struct BurnInputInfo bii;
		memset(&bii, 0, sizeof(bii));

		nReplayStatus = 1;
		CheckRedraw();

		nStartFrame = GetCurrentFrame();
		nReplayUndoCount = 0;

		for (UINT32 i = 0; i < nGameInpCount; i++) {
			BurnDrvGetInputInfo(&bii, i);
			if (bii.pVal) {
				if (bii.nType & BIT_GROUP_ANALOG) {
					inputbuf_addbuffer(*bii.pShortVal >> 8);
					inputbuf_addbuffer(*bii.pShortVal & 0xFF);
					nPrevInputs[i] = *bii.pShortVal;
				} else {
					inputbuf_addbuffer(*bii.pVal);
					nPrevInputs[i] = *bii.pVal;
				}
			} else {
				inputbuf_addbuffer(0);
			}
		}

		bprintf(PRINT_NORMAL, _T("*** Recording of file %s started.\n"), szChoice);

		return 0;
	}
}

INT32 StartReplay(const TCHAR* szFileName)
{
	INT32 nRet;
	INT32 bOldPause;

	PrintInputsReset();

	fp = NULL;

	if (szFileName) {
		_tcsncpy(szChoice, szFileName, MAX_PATH - 1);
		szChoice[MAX_PATH - 1] = 0;
		if (!bReplayDontClose) {
			DisplayReplayProperties(szChoice, NULL);
		}
	} else {
		bOldPause = bRunPause;
		bRunPause = 1;
		nRet = ReplayDialog();
		bRunPause = bOldPause;

		if (nRet == 0) {
			return 1;
		}

	}
	_tcscpy(szCurrentMovieFilename, szChoice);

	szMetadata.clear();
	{
		const char szFileHeader[] = "FB1 ";
		char ReadHeader[] = "    ";
		fp = _tfopen(szChoice, _T("r+b"));
		if (!fp) {
			fp = _tfopen(szChoice, _T("rb"));
		}
		if (!fp) return 1;
		memset(ReadHeader, 0, 4);
		fread(ReadHeader, 1, 4, fp);
		if (memcmp(ReadHeader, szFileHeader, 4)) {
			fclose(fp);
			fp = NULL;
			nRet = 2;
		} else {
			memset(ReadHeader, 0, 4);
			fread(&movieFlags, 1, 4, fp);
			if (movieFlags&MOVIE_FLAG_FROM_POWERON) {
				bStartFromReset = 1;
				if (!bReplayDontClose) {
					QByteArray szGame = szStartupGame.toUtf8();
					if(!StartFromReset(szGame.data(), (movieFlags & MOVIE_FLAG_WITH_NVRAM))) {
						bprintf(0, _T("*** Replay(playback): error starting game.\n"));
						movieFlags = 0;
						return 0;
					}
					if (!bDrvOkay) {
						fclose(fp);
						fp = NULL;
						movieFlags = 0;
						return 1;
					}
				}
				if (movieFlags & MOVIE_FLAG_WITH_NVRAM) {
					bWithEEPROM = true;
					nRet = BurnStateLoadEmbed(fp, -1, 0, &DrvInitCallback);
					bWithEEPROM = false;
				} else {
					nRet = 0;
				}
			}
			else {
				bStartFromReset = 0;
				bWithEEPROM = true;
				nRet = BurnStateLoadEmbed(fp, -1, 1, &DrvInitCallback);
				bWithEEPROM = false;
			}
			if (nRet == 0) {
				const char szChunkHeader[] = "FR1 ";
				fread(ReadHeader, 1, 4, fp);
				if (memcmp(ReadHeader, szChunkHeader, 4)) {
					fclose(fp);
					fp = NULL;
					nRet = 2;
				} else {
					INT32 nChunkSize = 0;
					nSizeOffset = ftell(fp);
					fread(&nChunkSize, 1, 0x04, fp);
					INT32 nChunkPosition = ftell(fp);
					fread(&nEndFrame, 1, 4, fp);
					nTotalFrames = nEndFrame;

					nStartFrame = GetCurrentFrame();
					bReplayDontClose = 0;
					nEndFrame += nStartFrame;
					fread(&nReplayUndoCount, 1, 4, fp);
					fread(&nThisMovieVersion, 1, 4, fp);

					memset(&MovieInfo, 0, sizeof(MovieInfo));

					fread(&MovieInfo, 1, sizeof(MovieInfo), fp);
					bprintf(0, _T("Ext Info: %s\n"), ReplayDecodeDateTime());

					fread(&nThisFBVersion, 1, 4, fp);
					INT32 nEmbedPosition = ftell(fp);

					const char szMetadataHeader[] = "FRM1";
					fseek(fp, nChunkPosition + nChunkSize, SEEK_SET);
					memset(ReadHeader, 0, 4);
					fread(ReadHeader, 1, 4, fp);
					if(memcmp(ReadHeader, szMetadataHeader, 4) == 0) {
						INT32 nMetaSize;
						fread(&nMetaSize, 1, 4, fp);
						INT32 nMetaLen = nMetaSize >> 1;
						if(nMetaLen >= MAX_METADATA) {
							nMetaLen = MAX_METADATA-1;
						}
						QList<char16_t> Meta;
						for(INT32 i=0; i<nMetaLen; ++i) {
							char16_t c = 0;
							c |= fgetc(fp) & 0xff;
							c |= (fgetc(fp) & 0xff) << 8;
							Meta.append(c);
						}
						szMetadata = QString::fromUtf16(Meta.constData(), Meta.size());
					}

					fseek(fp, nEmbedPosition, SEEK_SET);
					nRet = inputbuf_embed(fp);
				}
			}
		}

		if (nRet == 3) {
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_DISK_THIS_REPLAY));
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_DISK_UNAVAIL));
		} else {
			if (nRet == 4) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_DISK_THIS_REPLAY));
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_DISK_TOOOLD), _T(APP_TITLE));
			} else {
				if (nRet == 5) {
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_DISK_THIS_REPLAY));
					FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_DISK_TOONEW), _T(APP_TITLE));
				} else {
					if (nRet) {
						FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_DISK_LOAD));
						FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_DISK_REPLAY));
					}
				}
			}
		}

		if (nRet) {
			if (fp) {
				fclose(fp);
				fp = NULL;
			}

			FBAPopupDisplay(PUF_TYPE_ERROR);
			movieFlags = 0;

			return 1;
		}
	}

	nReplayStatus = 2;

	SetPauseMode(bReplayStartPaused);

	DisplayPlayingFrame();

	CheckRedraw();

	{
		struct BurnInputInfo bii;
		memset(&bii, 0, sizeof(bii));

		inputbuf_load();

		for (UINT32 i = 0; i < nGameInpCount; i++) {
			BurnDrvGetInputInfo(&bii, i);
			if (bii.pVal) {
				if (bii.nType & BIT_GROUP_ANALOG) {
					const UINT16 nHi = inputbuf_getbuffer();
					const UINT16 nLo = inputbuf_getbuffer();
					*bii.pShortVal = nPrevInputs[i] = (nHi << 8) | nLo;

				} else {
					*bii.pVal = nPrevInputs[i] = inputbuf_getbuffer();
				}
			} else {
				inputbuf_getbuffer();
			}
		}
	}

	bprintf(PRINT_NORMAL, _T("*** Replay of file %s started (%d frames).\n"), szChoice, nTotalFrames);

	return 0;
}

static void CloseRecord()
{
	INT32 nFrames = GetCurrentFrame() - nStartFrame;

	inputbuf_save();

	INT32 nMetadataOffset = ftell(fp);
	INT32 nChunkSize = ftell(fp) - 4 - nSizeOffset;
	fseek(fp, nSizeOffset, SEEK_SET);
	fwrite(&nChunkSize, 1, 4, fp);
	fwrite(&nFrames, 1, 4, fp);
	fwrite(&nReplayUndoCount, 1, 4, fp);


	const std::u16string Meta = szMetadata.left(MAX_METADATA - 1).toStdU16String();
	INT32 nMetaLen = (INT32)Meta.size();
	if(nMetaLen > 0) {
		fseek(fp, nMetadataOffset, SEEK_SET);
		const char szChunkHeader[] = "FRM1";
		fwrite(szChunkHeader, 1, 4, fp);
		INT32 nMetaSize = nMetaLen * 2;
		fwrite(&nMetaSize, 1, 4, fp);
		UINT8* metabuf = (UINT8*)malloc(nMetaSize);
		INT32 i;
		for(i=0; i<nMetaLen; ++i) {
			metabuf[i*2 + 0] = Meta[i] & 0xff;
			metabuf[i*2 + 1] = (Meta[i] >> 8) & 0xff;
		}
		fwrite(metabuf, 1, nMetaSize, fp);
		free(metabuf);
	}

	fclose(fp);
	fp = NULL;
	bprintf(PRINT_NORMAL, _T("*** Recording stopped, recorded %d frames.\n"), nFrames);
	if (bReplayDontClose) {
		if(!StartReplay(szCurrentMovieFilename)) return;
	}
}

static void CloseReplay()
{
	if(fp) {
		fclose(fp);
		fp = NULL;
	}
}

void StopReplay()
{
	PrintInputsReset();

	if (nReplayStatus) {
		if (nReplayStatus == 1) {
			CloseRecord();
		} else {
			bprintf(PRINT_NORMAL, _T("*** Replay stopped, replayed %d frames.\n"), GetCurrentFrame() - nStartFrame);
			CloseReplay();
		}

		inputbuf_exit();

		nReplayStatus = 0;
		nStartFrame = 0;
		memset(&MovieInfo, 0, sizeof(MovieInfo));
		CheckRedraw();
	}
}



static inline void Write32(UINT8*& ptr, const unsigned long v)
{
	*ptr++ = (UINT8)(v&0xff);
	*ptr++ = (UINT8)((v>>8)&0xff);
	*ptr++ = (UINT8)((v>>16)&0xff);
	*ptr++ = (UINT8)((v>>24)&0xff);
}

static inline UINT32 Read32(const UINT8*& ptr)
{
	UINT32 v;
	v = (UINT32)(*ptr++);
	v |= (UINT32)((*ptr++)<<8);
	v |= (UINT32)((*ptr++)<<16);
	v |= (UINT32)((*ptr++)<<24);
	return v;
}

static inline void Write16(UINT8*& ptr, const UINT16 v)
{
	*ptr++ = (UINT8)(v&0xff);
	*ptr++ = (UINT8)((v>>8)&0xff);
}

static inline UINT16 Read16(const UINT8*& ptr)
{
	UINT16 v;
	v = (UINT16)(*ptr++);
	v |= (UINT16)((*ptr++)<<8);
	return v;
}

INT32 FreezeInputSize()
{
	return 4 + 2*nGameInpCount;
}

INT32 FreezeInput(UINT8** buf, INT32* size)
{
	*size = 4 + 2*nGameInpCount;
	*buf = (UINT8*)malloc(*size);
	if(!*buf)
	{
		bprintf(0, _T("error in FreezeInput()\n"));
		return -1;
	}

	UINT8* ptr=*buf;
	Write32(ptr, nGameInpCount);
	for (UINT32 i = 0; i < nGameInpCount; i++)
	{
		Write16(ptr, nPrevInputs[i]);
	}

	return 0;
}

INT32 UnfreezeInput(const UINT8* buf, INT32 size)
{
	UINT32 n=Read32(buf);
	if(n>0x100 || (unsigned)size < (4 + 2*n))
	{
		bprintf(0, _T("error in UnfreezeInput()\n"));
		return -1;
	}

	for (UINT32 i = 0; i < n; i++)
	{
		nPrevInputs[i]=Read16(buf);
	}

	return 0;
}


static void GetRecordingPath(TCHAR* szPath)
{
	if (_tcschr(szPath, _T('/')) == NULL) {
		TCHAR szTmpPath[MAX_PATH];
		_tcscpy(szTmpPath, _T("recordings/"));
		_tcsncpy(szTmpPath + _tcslen(szTmpPath), szPath, MAX_PATH - _tcslen(szTmpPath));
		szTmpPath[MAX_PATH-1] = '\0';
		_tcscpy(szPath, szTmpPath);
	}
}

static TCHAR *GetDrvName()
{
	static TCHAR szName[MAX_PATH] = _T("");

	_stprintf(szName, _T("%s"), IsCDGame() ? CDInfo_GamePrefix() : BurnDrvGetText(DRV_NAME));

	return szName;
}

static void SetTransientForGame(QDialog* pDlg)
{
	ScrnPrepareDialog(pDlg);
	if (pDlg->windowHandle() && ScrnGetWindow()) {
		pDlg->windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
}

static QString RecordingsFilter()
{
	return QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_DISK_FILE_REPLAY, true)).replace(QStringLiteral("%s"), QStringLiteral(APP_TITLE)) + QStringLiteral(" (*.fr)");
}

namespace {

class ReplayDlg : public QDialog
{
public:
	QComboBox* pList;
	QCheckBox* pReadOnly;
	QCheckBox* pShowMovement;
	QCheckBox* pStartPaused;
	QLabel* pLength;
	QLabel* pFrames;
	QLabel* pUndo;
	QLabel* pMetadata;
	QLabel* pReplayReset;
	QLabel* pReplayTime;
	QLabel* pNgcdWarn;
	QPushButton* pOk;
	bool bReadOnlyStatus = true;

	ReplayDlg() : QDialog(NULL)
	{
		setWindowTitle(QStringLiteral("Replay input"));
		pList = new QComboBox(this);
		pReadOnly = new QCheckBox(QStringLiteral("Open Read-Only"), this);
		pShowMovement = new QCheckBox(QStringLiteral("Show Joystick Movement"), this);
		pStartPaused = new QCheckBox(QStringLiteral("Start Paused"), this);
		pLength = new QLabel(QStringLiteral("00:00:00"), this);
		pFrames = new QLabel(QStringLiteral("0"), this);
		pUndo = new QLabel(QStringLiteral("0"), this);
		pMetadata = new QLabel(this);
		pMetadata->setWordWrap(true);
		pMetadata->setTextFormat(Qt::PlainText);
		pReplayReset = new QLabel(this);
		pReplayTime = new QLabel(this);
		pNgcdWarn = new QLabel(QStringLiteral("WARNING: Start CD game before loading replay file!!!"), this);
		pOk = new QPushButton(QStringLiteral("OK"), this);
		QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), this);
		pOk->setDefault(true);
		pCancel->setAutoDefault(false);

		QGridLayout* pGrid = new QGridLayout();
		pGrid->addWidget(new QLabel(QStringLiteral("File:"), this), 0, 0, Qt::AlignRight);
		pGrid->addWidget(pList, 0, 1, 1, 3);
		pGrid->addWidget(pReadOnly, 1, 1);
		pGrid->addWidget(pShowMovement, 1, 2);
		pGrid->addWidget(pStartPaused, 1, 3);
		const char* szLabels[] = { "Length:", "Frames:", "Undo Count:", "Author Info:", "Recorded From:", "Recorded On:" };
		QLabel* pValues[] = { pLength, pFrames, pUndo, pMetadata, pReplayReset, pReplayTime };
		for (INT32 i = 0; i < 6; i++) {
			pGrid->addWidget(new QLabel(QString::fromUtf8(szLabels[i]), this), 2 + i, 0, Qt::AlignRight | Qt::AlignTop);
			pGrid->addWidget(pValues[i], 2 + i, 1, 1, 3);
		}
		pGrid->addWidget(pNgcdWarn, 8, 0, 1, 4);
		pGrid->setColumnStretch(3, 1);
		QHBoxLayout* pButtons = new QHBoxLayout();
		pButtons->addStretch(1);
		pButtons->addWidget(pCancel);
		pButtons->addWidget(pOk);
		QVBoxLayout* pLayout = new QVBoxLayout(this);
		pLayout->addLayout(pGrid);
		pLayout->addLayout(pButtons);

		pReadOnly->setChecked(true);
		const QString szMask = bDrvOkay ? QString::fromUtf8(GetDrvName()) + QStringLiteral("*.fr") : QStringLiteral("*.fr");
		for (const QString& szName : QDir(QStringLiteral("recordings")).entryList({ szMask }, QDir::Files, QDir::Name)) {
			pList->addItem(szName, QStringLiteral("recordings/") + szName);
		}
		pList->addItem(QStringLiteral("Browse..."));
		pList->setCurrentIndex(pList->count() - 1);
		pNgcdWarn->hide();
		Clear();
		pOk->setEnabled(true);

		connect(pList, QOverload<int>::of(&QComboBox::activated), this, [this](int nIndex) {
			if (nIndex == pList->count() - 1) {
				Clear();
				pOk->setEnabled(true);
				Browse();
			} else {
				Show();
			}
		});
		connect(pOk, &QPushButton::clicked, this, [this] { Ok(); });
		connect(pCancel, &QPushButton::clicked, this, [this] { szChoice[0] = '\0'; reject(); });

		pList->setFocus();
		resize(560, sizeHint().height());
	}

	void Clear()
	{
		if (pReadOnly->isEnabled()) {
			bReadOnlyStatus = pReadOnly->isChecked();
		}
		if (pShowMovement->isEnabled() && pShowMovement->isChecked()) {
			bReplayShowMovement = true;
		}
		bReplayReadOnly = bReadOnlyStatus;

		for (QLabel* p : { pLength, pFrames, pUndo, pMetadata, pReplayReset, pReplayTime }) {
			p->clear();
		}
		pReadOnly->setEnabled(false);
		pReadOnly->setChecked(false);
		pShowMovement->setEnabled(false);
		pShowMovement->setChecked(false);
		pStartPaused->setEnabled(false);
		pStartPaused->setChecked(false);
		pOk->setEnabled(false);
		pNgcdWarn->hide();
	}

	void Show()
	{
		Clear();
		const INT32 nIndex = pList->currentIndex();
		if (nIndex < 0 || nIndex == pList->count() - 1) {
			return;
		}
		const QByteArray szPath = pList->itemData(nIndex).toString().toUtf8();
		_tcsncpy(szChoice, szPath.constData(), MAX_PATH - 1);
		szChoice[MAX_PATH - 1] = 0;
		DisplayReplayProperties(szChoice, this);
	}

	void Browse()
	{
		const QString szFile = QFileDialog::getOpenFileName(this, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_REPLAY_REPLAY, true)), QDir(QStringLiteral("recordings")).absolutePath(), RecordingsFilter());
		if (szFile.isEmpty()) {
			return;
		}
		INT32 nOther = pList->findData(szFile);
		if (nOther < 0) {
			pList->insertItem(pList->count() - 1, szFile, szFile);
			nOther = pList->count() - 2;
		}
		pList->setCurrentIndex(nOther);
		pList->setFocus();
		Show();
		pReadOnly->setChecked(bReplayReadOnly || !pReadOnly->isEnabled());
	}

	void Ok()
	{
		if (pList->currentIndex() == pList->count() - 1) {
			Browse();
			return;
		}
		bReplayReadOnly = pReadOnly->isChecked();
		bReplayShowMovement = pShowMovement->isChecked();
		bReplayStartPaused = pStartPaused->isChecked();
		accept();
	}

	void reject() override
	{
		szChoice[0] = '\0';
		QDialog::reject();
	}
};

}

static INT32 DisplayReplayProperties(const TCHAR* szFile, void* pDialog)
{
	ReplayDlg* pDlg = (ReplayDlg*)pDialog;

	const char szFileHeader[] = "FB1 ";
	const char szSavestateHeader[] = "FS1 ";
	const char szRecordingHeader[] = "FR1 ";
	const char szMetadataHeader[] = "FRM1";
	char ReadHeader[4];
	INT32 nChunkSize = 0;
	INT32 nChunkDataPosition = 0;
	INT32 nFileVer = 0;
	INT32 t1 = 0, t2 = 0;
	INT32 nFrames = 0;
	INT32 nUndoCount = 0;

	szStartupGame.clear();
	szAuthorInfo.clear();

	auto Error = [pDlg](INT32 nErrType) {
		if (pDlg) {
			static const char* szErrors[] = {
				"ERROR: Not a FBNeo input recording file.",
				"ERROR: Incompatible file-type.  Try playback with an earlier version of FBNeo.",
				"ERROR: Recording is corrupt :("
			};
			pDlg->pMetadata->setText(QString::fromUtf8(szErrors[nErrType]));
		}
		return 1;
	};

	FILE* fd = _tfopen(szFile, _T("rb"));
	if (!fd) {
		return 1;
	}

	if (pDlg) {
		if (access(szFile, W_OK)) {
			pDlg->pReadOnly->setChecked(true);
		} else {
			pDlg->pReadOnly->setEnabled(true);
			pDlg->pReadOnly->setChecked(bReplayReadOnly);
		}

		pDlg->pShowMovement->setEnabled(true);
		pDlg->pShowMovement->setChecked(bReplayShowMovement);

		pDlg->pStartPaused->setEnabled(true);
		pDlg->pStartPaused->setChecked(bReplayStartPaused);
	}

	memset(ReadHeader, 0, 4);
	fread(ReadHeader, 1, 4, fd);
	if (memcmp(ReadHeader, szFileHeader, 4)) {
		fclose(fd);
		return Error(0 );
	}
	INT32 movieFlagsTemp = 0;
	fread(&movieFlagsTemp, 1, 4, fd);

	bStartFromReset = (movieFlagsTemp&MOVIE_FLAG_FROM_POWERON) ? 1 : 0;

	if (!bStartFromReset || (bStartFromReset && movieFlagsTemp & MOVIE_FLAG_WITH_NVRAM)) {
		memset(ReadHeader, 0, 4);
		fread(ReadHeader, 1, 4, fd);
		if (memcmp(ReadHeader, szSavestateHeader, 4)) {
			fclose(fd);
			return Error(1 );
		}

		fread(&nChunkSize, 1, 4, fd);
		if (nChunkSize <= 0x40) {
			fclose(fd);
			return Error(2 );
		}

		nChunkDataPosition = ftell(fd);

		fread(&nFileVer, 1, 4, fd);

		fread(&t1, 1, 4, fd);
		fread(&t2, 1, 4, fd);

		fseek(fd, nChunkDataPosition + nChunkSize, SEEK_SET);
	}

	memset(ReadHeader, 0, 4);
	fread(ReadHeader, 1, 4, fd);
	if (memcmp(ReadHeader, szRecordingHeader, 4)) {
		fclose(fd);
		return Error(1 );
	}

	nChunkSize = 0;
	fread(&nChunkSize, 1, 4, fd);
	if (nChunkSize <= 0x10) {
		fclose(fd);
		return Error(2 );
	}

	nChunkDataPosition = ftell(fd);
	fread(&nFrames, 1, 4, fd);
	fread(&nUndoCount, 1, 4, fd);

	fread(&nThisMovieVersion, 1, 4, fd);

	memset(&MovieInfo, 0, sizeof(MovieInfo));

	fread(&MovieInfo, 1, sizeof(MovieInfo), fd);
	bprintf(0, _T("Movie Version %X\n"), nThisMovieVersion);
	bprintf(0, _T("Ext Info: %s\n"), ReplayDecodeDateTime());

	if (nThisMovieVersion < nMinimumMovieVersion) {
		fclose(fd);
		return Error(1 );
	}
	fread(&nThisFBVersion, 1, 4, fd);

	fseek(fd, nChunkDataPosition + nChunkSize, SEEK_SET);
	memset(ReadHeader, 0, 4);
	fread(ReadHeader, 1, 4, fd);
	if (memcmp(ReadHeader, szMetadataHeader, 4) == 0) {
		nChunkSize = 0;
		fread(&nChunkSize, 1, 4, fd);
		INT32 nMetaLen = nChunkSize >> 1;
		if(nMetaLen >= MAX_METADATA) {
			nMetaLen = MAX_METADATA-1;
		}

		QList<char16_t> Meta;
		for(INT32 i=0; i<nMetaLen; ++i) {
			char16_t c = 0;
			c |= fgetc(fd) & 0xff;
			c |= (fgetc(fd) & 0xff) << 8;
			Meta.append(c);
		}
		const QString szLocalMetadata = QString::fromUtf16(Meta.constData(), Meta.size());

		if (bStartFromReset) {
			const qsizetype nComma = szLocalMetadata.indexOf(QLatin1Char(','));
			szStartupGame = (nComma >= 0) ? szLocalMetadata.left(nComma) : szLocalMetadata;
			szAuthorInfo = (nComma >= 0) ? szLocalMetadata.mid(nComma + 1).left(MAX_METADATA - 64 - 1) : QString();
			bprintf(0, _T("startup game: %s.\n"), szStartupGame.toUtf8().constData());
			bprintf(0, _T("author info: %s.\n"), szAuthorInfo.toUtf8().constData());
		} else {
			szAuthorInfo = szLocalMetadata.left(MAX_METADATA - 64 - 1);
		}
	}

	fclose(fd);

	if (pDlg) {
		pDlg->pOk->setEnabled(true);

		INT32 nSeconds = (nFrames * 100 + (nBurnFPS>>1)) / nBurnFPS;
		INT32 nMinutes = nSeconds / 60;
		INT32 nHours = nSeconds / 3600;

		char szFramesString[32];
		char szLengthString[32];
		char szUndoCountString[32];
		char szRecordedFrom[256];
		char szStartType[32];

		sprintf(szFramesString, "%d", nFrames);
		sprintf(szLengthString, "%02d:%02d:%02d", nHours, nMinutes % 60, nSeconds % 60);
		sprintf(szUndoCountString, "%d", nUndoCount);
		if (nThisFBVersion && !nFileVer) nFileVer = nThisFBVersion;

		sprintf(szStartType, "%s %s", (bStartFromReset) ? "Power-On" : "Savestate", (bStartFromReset && movieFlagsTemp & MOVIE_FLAG_WITH_NVRAM) ? "w/NVRAM" : "");

		if (nFileVer)
			sprintf(szRecordedFrom, "%s, v%x.%x.%x.%02x", szStartType, nFileVer >> 20, (nFileVer >> 16) & 0x0F, (nFileVer >> 8) & 0xFF, nFileVer & 0xFF);
		else
			sprintf(szRecordedFrom, "%s", szStartType);

		pDlg->pLength->setText(QString::fromUtf8(szLengthString));
		pDlg->pFrames->setText(QString::fromUtf8(szFramesString));
		pDlg->pUndo->setText(QString::fromUtf8(szUndoCountString));
		pDlg->pMetadata->setText(szAuthorInfo);
		pDlg->pReplayReset->setText(QString::fromUtf8(szRecordedFrom));
		pDlg->pReplayTime->setText(QString::fromUtf8(ReplayDecodeDateTime()));

		if (szStartupGame.startsWith(QStringLiteral("neocdz")) || szStartupGame.startsWith(QStringLiteral("ngcd_")) ||
			szStartupGame.startsWith(QStringLiteral("pcecd_")) ||
			_tcsstr(szFile, _T("ngcd_")) || _tcsstr(szFile, _T("pcecd_"))) {
			pDlg->pNgcdWarn->show();
		}
	}

	return 0;
}

static INT32 ReplayDialog()
{
	ReplayDlg Dlg;
	SetTransientForGame(&Dlg);
	return (Dlg.exec() == QDialog::Accepted) ? 1 : 0;
}

static INT32 VerifyRecordingAccessMode(TCHAR* szFilename, INT32 mode)
{
	GetRecordingPath(szFilename);
	if(access(szFilename, mode)) {
		return 0;
	}

	return 1;
}

static INT32 RecordDialog()
{
	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("Record input"));
	SetTransientForGame(&Dlg);

	QLineEdit* pFilename = new QLineEdit(&Dlg);
	QPushButton* pBrowse = new QPushButton(QStringLiteral("..."), &Dlg);
	QLineEdit* pMetadataEdit = new QLineEdit(&Dlg);
	QCheckBox* pReset = new QCheckBox(QStringLiteral("Record From Power-On"), &Dlg);
	QCheckBox* pNvram = new QCheckBox(QStringLiteral("w/NVRAM"), &Dlg);
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), &Dlg);
	pBrowse->setAutoDefault(false);
	pCancel->setAutoDefault(false);
	pOk->setDefault(true);
	pMetadataEdit->setMaxLength(MAX_METADATA - 64 - 1);

	QGridLayout* pGrid = new QGridLayout();
	pGrid->addWidget(new QLabel(QStringLiteral("File:"), &Dlg), 0, 0, Qt::AlignRight);
	pGrid->addWidget(pFilename, 0, 1);
	pGrid->addWidget(pBrowse, 0, 2);
	pGrid->addWidget(new QLabel(QStringLiteral("Author Info:"), &Dlg), 1, 0, Qt::AlignRight);
	pGrid->addWidget(pMetadataEdit, 1, 1, 1, 2);
	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addWidget(pReset);
	pButtons->addWidget(pNvram);
	pButtons->addStretch(1);
	pButtons->addWidget(pCancel);
	pButtons->addWidget(pOk);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addLayout(pGrid);
	pLayout->addLayout(pButtons);

	{
		TCHAR szPath[MAX_PATH];
		TCHAR szFilename[MAX_PATH];

		INT32 i = 0;
		_stprintf(szFilename, _T("%s.fr"), GetDrvName());
		_tcscpy(szPath, szFilename);
		while(VerifyRecordingAccessMode(szPath, F_OK) == 1) {
			_stprintf(szFilename, _T("%s-%d.fr"), GetDrvName(), ++i);
			_tcscpy(szPath, szFilename);
		}
		pFilename->setText(QString::fromUtf8(szFilename));
	}
	pReset->setChecked(false);
	pNvram->setChecked(true);
	pNvram->setEnabled(false);

	auto VerifyRecordingFilename = [&] {
		TCHAR szFilename[MAX_PATH];
		_tcsncpy(szFilename, pFilename->text().toUtf8().constData(), MAX_PATH - 1);
		szFilename[MAX_PATH - 1] = 0;

		TCHAR szCheck[MAX_PATH];
		_tcscpy(szCheck, szFilename);
		const bool bExists = (szFilename[0] != '\0') && VerifyRecordingAccessMode(szCheck, F_OK) != 0;
		_tcscpy(szCheck, szFilename);
		if (szFilename[0] == '\0' || (bExists && VerifyRecordingAccessMode(szCheck, W_OK) == 0)) {
			pOk->setEnabled(false);
			pMetadataEdit->setEnabled(false);
		} else {
			pOk->setEnabled(true);
			pMetadataEdit->setEnabled(true);
		}
	};
	VerifyRecordingFilename();

	QObject::connect(pFilename, &QLineEdit::textChanged, &Dlg, [&] { VerifyRecordingFilename(); });
	QObject::connect(pReset, &QCheckBox::toggled, &Dlg, [pNvram](bool bOn) { pNvram->setEnabled(bOn); });
	QObject::connect(pBrowse, &QPushButton::clicked, &Dlg, [&] {
		const QString szStart = QDir(QStringLiteral("recordings")).absoluteFilePath(QString::fromUtf8(GetDrvName()) + QStringLiteral(".fr"));
		QString szFile = QFileDialog::getSaveFileName(&Dlg, QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_REPLAY_RECORD, true)), szStart, RecordingsFilter());
		if (!szFile.isEmpty()) {
			if (QFileInfo(szFile).suffix().isEmpty()) szFile += QStringLiteral(".fr");
			pFilename->setText(szFile);
		}
	});
	QObject::connect(pCancel, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });
	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&] {
		_tcsncpy(szChoice, pFilename->text().toUtf8().constData(), MAX_PATH - 1);
		szChoice[MAX_PATH - 1] = 0;
		const QString szAuthInfo = pMetadataEdit->text();
		bStartFromReset = false;
		bWithNVRAM = false;
		if (pReset->isChecked()) {
			bStartFromReset = true;

			if (pNvram->isChecked()) {
				bWithNVRAM = true;
			}

			szMetadata = QString::fromUtf8(BurnDrvGetText(DRV_NAME)) + QLatin1Char(',') + szAuthInfo;
		} else {
			szMetadata = szAuthInfo;
		}
		szMetadata = szMetadata.left(MAX_METADATA - 1);

		GetRecordingPath(szChoice);
		Dlg.accept();
	});

	pMetadataEdit->setFocus();
	Dlg.resize(560, Dlg.sizeHint().height());
	if (Dlg.exec() != QDialog::Accepted) {
		szChoice[0] = '\0';
		return 0;
	}
	return 1;
}
