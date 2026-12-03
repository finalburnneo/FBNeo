#include <QFileDialog>
#include <QString>

#include "burner.h"
#include "cdlist.h"

INT32 bDrvSaveAll = 0;

INT32 StatedAuto(INT32 bSave)
{
	static TCHAR szName[MAX_PATH] = _T("");
	static TCHAR szNVName[MAX_PATH] = _T("");
	INT32 nRet;

	_stprintf(szName, _T("%s%s.fs"), szAppEEPROMPath, IsCDGame() ? CDInfo_GamePrefix() : BurnDrvGetText(DRV_NAME));
	_stprintf(szNVName, _T("%s%s.fs"), szAppEEPROMPath, IsCDGame() ? CDInfo_NVRAMPrefix() : BurnDrvGetText(DRV_NAME));

	if (_tcscmp(szName, szNVName)) {
		if (bSave == 0) {
			if (bDrvSaveAll) BurnStateLoad(szName, 1, NULL);
			nRet = BurnStateLoad(szNVName, 0, NULL);
		} else {
			nRet = BurnStateSave(szNVName, 0);
			if (bDrvSaveAll) BurnStateSave(szName, 1);
		}
		return nRet;
	}

	if (bSave == 0) {
		nRet = BurnStateLoad(szName, bDrvSaveAll, NULL);
		if (nRet && bDrvSaveAll)	{
			nRet = BurnStateLoad(szName, 0, NULL);
		}
	} else {
		nRet = BurnStateSave(szName, bDrvSaveAll);
	}

	return nRet;
}

static TCHAR szChoice[MAX_PATH] = _T("");

static void CreateStateName(INT32 nSlot)
{
	_stprintf(szChoice, _T("./savestates/%s slot %02x.fs"), IsCDGame() ? CDInfo_GamePrefix() : BurnDrvGetText(DRV_NAME), nSlot);
}

static bool StatedDialog(bool bSave)
{
	const QString szFilter = QStringLiteral(APP_TITLE " states (*.fs *.fr)");
	QString szStart = QStringLiteral("savestates/") + QString::fromUtf8(bDrvOkay ? (IsCDGame() ? CDInfo_GamePrefix() : BurnDrvGetText(DRV_NAME)) : _T("savestate"));

	INT32 bOldPause = bRunPause;
	bRunPause = 1;
	const QString szFile = bSave
		? QFileDialog::getSaveFileName(NULL, QStringLiteral("Save state"), szStart + QStringLiteral(".fs"), szFilter)
		: QFileDialog::getOpenFileName(NULL, QStringLiteral("Load state"), QStringLiteral("savestates"), szFilter);
	bRunPause = bOldPause;

	if (szFile.isEmpty()) {
		return false;
	}
	QByteArray szUtf8 = szFile.toUtf8();
	if (bSave && !szUtf8.endsWith(".fs")) szUtf8 += ".fs";
	_tcsncpy(szChoice, szUtf8.constData(), MAX_PATH - 1);
	szChoice[MAX_PATH - 1] = 0;
	return true;
}

INT32 StatedUNDO(INT32 nSlot)
{
	if (nSlot) {
		CreateStateName(nSlot);
		return BurnStateUNDO(szChoice);
	}
	return 1;
}

INT32 StatedLoad(INT32 nSlot)
{
	INT32 nRet;

	if(!bReplayReadOnly && nReplayStatus == 2)
	{
		nReplayStatus = 1;
	}
	if(bReplayReadOnly && nReplayStatus == 1)
	{
		bReplayDontClose = 1;
		StopReplay();
		nReplayStatus = 2;
	}

	if (nSlot) {
		CreateStateName(nSlot);
	} else {
		if (!StatedDialog(false)) {
			return 1;
		}
	}

	nRet = BurnStateLoad(szChoice, 1, &DrvInitCallback);

	if (nSlot) {
		return nRet;
	}

	if (nRet == 3) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("This state file is for a game that isn't available.\n"));
	} else if (nRet == 4) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("This state file is from an older, incompatible version of ") _T(APP_TITLE) _T(".\n"));
	} else if (nRet == 5) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("This state file is from a newer version of ") _T(APP_TITLE) _T(".\n"));
	} else if (nRet) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("There was an error loading the state file.\n"));
	}

	if (nRet) {
		FBAPopupDisplay(PUF_TYPE_ERROR);
	}

	return nRet;
}

INT32 StatedSave(INT32 nSlot)
{
	INT32 nRet;

	if (bDrvOkay == 0) {
		return 1;
	}

	if (nSlot) {
		CreateStateName(nSlot);
	} else {
		if (!StatedDialog(true)) {
			return 1;
		}
	}

	nRet = BurnStateSave(szChoice, 1);

	if (nRet && !nSlot) {
		FBAPopupAddText(PUF_TEXT_DEFAULT, _T("There was an error creating the state file.\n"));
		FBAPopupDisplay(PUF_TYPE_ERROR);
	}

	return nRet;
}
