#include <QDialog>
#include <QAbstractScrollArea>
#include <QScrollBar>
#include <QPainter>
#include <QPolygon>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QCloseEvent>
#include <QComboBox>
#include <QLineEdit>
#include <QSpinBox>
#include <QCheckBox>
#include <QPushButton>
#include <QLabel>
#include <QBoxLayout>
#include <QMessageBox>
#include <QRegularExpressionValidator>
#include <QApplication>
#include <QWindow>
#include <QDir>
#include <QFile>

#include <string>
#include <vector>
#include <strings.h>

#include "burner.h"
#include "cdlist.h"
#include "scrn_qt.h"
#include "inp_qt.h"

#define MACRO_MAX_FRAMES		(60 * 60 * 10)
#define MACRO_UNDO_LEVELS		64

enum {
	TRIG_ONCE = 0,
	TRIG_HOLD_REPEAT,
	TRIG_HOLD_ONCE,
	TRIG_TOGGLE_LOOP,
	TRIG_COUNT
};

static const char* szTriggerName[TRIG_COUNT] = {
	"Press: play once", "Hold: repeat while held", "Hold: play once, release stops", "Press: toggle loop"
};
static const char* szTriggerKey[TRIG_COUNT] = { "once", "hold", "holdonce", "toggle" };

struct MacroTrack {
	INT32 nInput;
	std::vector<UINT16> v;
};

struct InpMacro {
	std::string Name;
	INT32 nHotkey;
	INT32 nMirrorKey;
	INT32 nTrigger;
	INT32 nPlayer;
	INT32 bMerge;
	INT32 nFrames;
	std::vector<MacroTrack> tracks;

	INT32 nPos;
	INT32 nShowPos;
	INT32 bMirrorRun;
	INT32 bLoopRun;
	INT32 bManual;
	INT32 bPrevKey, bPrevMirror;
	INT32 bWaitRelease;
};

struct MacroInp {
	char szName[64];
	UINT8 nType;
	union {
		UINT8* pVal;
		UINT16* pShortVal;
	};
	bool bValid;
	bool bAutoRec;
	INT32 nMirror;
	INT32 nPlayer;
};

static std::vector<InpMacro> Macros;
static std::vector<MacroInp> Inp;
static bool bMacrosDirty = false;
static bool bMacroOkay = false;

static bool bRecording = false;
static InpMacro RecMacro;
static std::vector<char> RecActive;
static INT32 nRecTarget = -1;

static INT32 nCur = -1;

static bool IsAnalog(INT32 nType) { return (nType & BIT_GROUP_ANALOG) != 0; }

static INT32 InpFindByName(const char* szName)
{
	for (INT32 i = 0; i < (INT32)Inp.size(); i++) {
		if (Inp[i].bValid && strcmp(Inp[i].szName, szName) == 0) return i;
	}
	return -1;
}

static bool EndsWithNoCase(const char* s, const char* e, INT32* pnPrefix)
{
	INT32 ls = strlen(s), le = strlen(e);
	if (ls < le) return false;
	if (strcasecmp(s + ls - le, e)) return false;
	*pnPrefix = ls - le;
	return true;
}

static void InpBuild()
{
	Inp.clear();

	struct BurnInputInfo bii;
	for (UINT32 i = 0; i < 0x1000; i++) {
		memset(&bii, 0, sizeof(bii));
		if (BurnDrvGetInputInfo(&bii, i)) break;

		MacroInp mi;
		memset(&mi, 0, sizeof(mi));
		strncpy(mi.szName, bii.szName ? bii.szName : "", 63);
		mi.nType = bii.nType;
		mi.pVal = bii.pVal;
		mi.bValid = (bii.pVal != NULL) && mi.szName[0] && (bii.nType == BIT_DIGITAL || IsAnalog(bii.nType));
		mi.bAutoRec = mi.bValid && (strstr(mi.szName, "Reset") == NULL) && (strstr(mi.szName, "reset") == NULL);
		mi.nMirror = i;
		INT32 nLen = 0;
		if (mi.szName[0] == 'P' && InputNameToPlayer(mi.szName, &nLen) && mi.szName[nLen] == ' ') {
			mi.nPlayer = InputNameToPlayer(mi.szName);
		}
		Inp.push_back(mi);
	}

	for (INT32 i = 0; i < (INT32)Inp.size(); i++) {
		INT32 nPre;
		if (!Inp[i].bValid) continue;
		if (EndsWithNoCase(Inp[i].szName, "Left", &nPre)) {
			char szOther[80];
			snprintf(szOther, sizeof(szOther), "%.*sRight", nPre, Inp[i].szName);
			for (INT32 j = 0; j < (INT32)Inp.size(); j++) {
				if (Inp[j].bValid && strcasecmp(Inp[j].szName, szOther) == 0 && IsAnalog(Inp[j].nType) == IsAnalog(Inp[i].nType)) {
					Inp[i].nMirror = j;
					Inp[j].nMirror = i;
					break;
				}
			}
		}
	}
}

static INT32 InpRemapPlayer(INT32 nInput, INT32 nPlayer)
{
	if (nPlayer <= 0 || Inp[nInput].nPlayer == 0 || Inp[nInput].nPlayer == nPlayer) return nInput;

	char szName[80];
	INT32 nLen = 0;
	InputNameToPlayer(Inp[nInput].szName, &nLen);
	sprintf(szName, "P%d%s", nPlayer, Inp[nInput].szName + nLen);
	INT32 j = InpFindByName(szName);
	if (j < 0 || IsAnalog(Inp[j].nType) != IsAnalog(Inp[nInput].nType)) return nInput;
	return j;
}

static UINT16 InpRead(INT32 i)
{
	return IsAnalog(Inp[i].nType) ? *Inp[i].pShortVal : *Inp[i].pVal;
}

static bool InpIsMapped(INT32 i)
{
	if (i >= (INT32)nGameInpCount || GameInp == NULL) return false;
	return GameInp[i].nInput != 0 && GameInp[i].Input.pVal != NULL;
}

static void MacroDefaults(InpMacro* m)
{
	m->Name.clear();
	m->nHotkey = 0;
	m->nMirrorKey = 0;
	m->nTrigger = TRIG_ONCE;
	m->nPlayer = 0;
	m->bMerge = 0;
	m->nFrames = 0;
	m->tracks.clear();
	m->nPos = -1;
	m->nShowPos = -1;
	m->bMirrorRun = 0;
	m->bLoopRun = 0;
	m->bManual = 0;
	m->bPrevKey = 0;
	m->bPrevMirror = 0;
	m->bWaitRelease = 0;
}

static INT32 MacroFindTrack(InpMacro* m, INT32 nInput)
{
	for (INT32 t = 0; t < (INT32)m->tracks.size(); t++) {
		if (m->tracks[t].nInput == nInput) return t;
	}
	return -1;
}

static INT32 MacroAddTrack(InpMacro* m, INT32 nInput)
{
	INT32 t = MacroFindTrack(m, nInput);
	if (t >= 0) return t;

	MacroTrack tr;
	tr.nInput = nInput;
	tr.v.assign(m->nFrames, IsAnalog(Inp[nInput].nType) ? InpRead(nInput) : 0);
	m->tracks.push_back(tr);
	return m->tracks.size() - 1;
}

static bool MacroFrameHasInput(InpMacro* m, INT32 f, INT32 nRef)
{
	for (UINT32 t = 0; t < m->tracks.size(); t++) {
		MacroTrack& tr = m->tracks[t];
		if (IsAnalog(Inp[tr.nInput].nType)) {
			if (tr.v[f] != tr.v[nRef]) return true;
		} else {
			if (tr.v[f]) return true;
		}
	}
	return false;
}

static void MacroDeleteFrames(InpMacro* m, INT32 nStart, INT32 nCount)
{
	if (nStart < 0) { nCount += nStart; nStart = 0; }
	if (nStart + nCount > m->nFrames) nCount = m->nFrames - nStart;
	if (nCount <= 0) return;

	for (UINT32 t = 0; t < m->tracks.size(); t++) {
		m->tracks[t].v.erase(m->tracks[t].v.begin() + nStart, m->tracks[t].v.begin() + nStart + nCount);
	}
	m->nFrames -= nCount;
}

static void MacroInsertFrames(InpMacro* m, INT32 nAt, INT32 nCount, INT32 nCopyFrom)
{
	if (nAt < 0) nAt = 0;
	if (nAt > m->nFrames) nAt = m->nFrames;
	if (m->nFrames + nCount > MACRO_MAX_FRAMES) nCount = MACRO_MAX_FRAMES - m->nFrames;
	if (nCount <= 0) return;

	for (UINT32 t = 0; t < m->tracks.size(); t++) {
		MacroTrack& tr = m->tracks[t];
		UINT16 nVal = 0;
		if (nCopyFrom >= 0 && nCopyFrom < m->nFrames) {
			nVal = tr.v[nCopyFrom];
		} else if (IsAnalog(Inp[tr.nInput].nType) && m->nFrames) {
			nVal = tr.v[(nAt < m->nFrames) ? nAt : nAt - 1];
		}
		tr.v.insert(tr.v.begin() + nAt, nCount, nVal);
	}
	m->nFrames += nCount;
}

static INT32 MacroTrimStart(InpMacro* m)
{
	INT32 f = 0;
	while (f < m->nFrames && !MacroFrameHasInput(m, f, 0)) f++;
	if (f >= m->nFrames) return 0;
	MacroDeleteFrames(m, 0, f);
	return f;
}

static INT32 MacroTrimEnd(InpMacro* m)
{
	if (m->nFrames == 0) return 0;
	INT32 nLast = m->nFrames - 1;
	INT32 f = nLast;
	while (f >= 0 && !MacroFrameHasInput(m, f, nLast)) f--;
	if (f < 0) return 0;
	INT32 nCut = nLast - f;
	MacroDeleteFrames(m, f + 1, nCut);
	return nCut;
}

struct MacroUndo {
	INT32 nMacro;
	INT32 nFrames;
	std::vector<MacroTrack> tracks;
};

static std::vector<MacroUndo> UndoStack, RedoStack;

static MacroUndo UndoMake(INT32 n)
{
	MacroUndo u;
	u.nMacro = n;
	u.nFrames = Macros[n].nFrames;
	u.tracks = Macros[n].tracks;
	return u;
}

static void UndoPush()
{
	if (nCur < 0 || nCur >= (INT32)Macros.size()) return;
	UndoStack.push_back(UndoMake(nCur));
	if (UndoStack.size() > MACRO_UNDO_LEVELS) UndoStack.erase(UndoStack.begin());
	RedoStack.clear();
	bMacrosDirty = true;
}

static void UndoClear()
{
	UndoStack.clear();
	RedoStack.clear();
}

static bool UndoApply(std::vector<MacroUndo>& from, std::vector<MacroUndo>& to)
{
	if (from.empty()) return false;
	MacroUndo u = from.back();
	from.pop_back();
	if (u.nMacro < 0 || u.nMacro >= (INT32)Macros.size()) return false;
	to.push_back(UndoMake(u.nMacro));
	Macros[u.nMacro].nFrames = u.nFrames;
	Macros[u.nMacro].tracks = u.tracks;
	bMacrosDirty = true;
	return true;
}

static QString MacroFileName()
{
	return QStringLiteral("config/macros/") + QString::fromUtf8(IsCDGame() ? CDInfo_GamePrefix() : BurnDrvGetText(DRV_NAME)) + QStringLiteral(".ini");
}

static char* NextToken(char** pp, char* szOut, INT32 nMax)
{
	char* p = *pp;
	while (*p == ' ' || *p == '\t') p++;
	if (*p == 0 || *p == '\r' || *p == '\n') { *pp = p; return NULL; }

	INT32 n = 0;
	if (*p == '"') {
		p++;
		while (*p && *p != '"' && n < nMax - 1) szOut[n++] = *p++;
		if (*p == '"') p++;
	} else {
		while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && n < nMax - 1) szOut[n++] = *p++;
	}
	szOut[n] = 0;
	*pp = p;
	return szOut;
}

static INT32 MacroLoad()
{
	FILE* h = fopen(MacroFileName().toUtf8().constData(), "rt");
	if (h == NULL) return 1;

	static char szLine[8192];
	char szTok[256];
	InpMacro m;
	bool bIn = false;
	std::vector<INT32> TrackMap;

	while (fgets(szLine, sizeof(szLine), h)) {
		char* p = szLine;
		if (NextToken(&p, szTok, sizeof(szTok)) == NULL) continue;
		if (szTok[0] == '/' && szTok[1] == '/') continue;

		if (strcmp(szTok, "macro") == 0) {
			MacroDefaults(&m);
			TrackMap.clear();
			if (NextToken(&p, szTok, sizeof(szTok))) {
				m.Name = QString::fromUtf8(szTok).left(63).toStdString();
			}
			bIn = true;
			continue;
		}
		if (!bIn) continue;

		if (strcmp(szTok, "end") == 0) {
			for (UINT32 t = 0; t < m.tracks.size(); t++) m.tracks[t].v.resize(m.nFrames, 0);
			Macros.push_back(m);
			bIn = false;
			continue;
		}
		if (strcmp(szTok, "hotkey") == 0 && NextToken(&p, szTok, sizeof(szTok)))    { m.nHotkey = strtol(szTok, NULL, 0); continue; }
		if (strcmp(szTok, "mirrorkey") == 0 && NextToken(&p, szTok, sizeof(szTok))) { m.nMirrorKey = strtol(szTok, NULL, 0); continue; }
		if (strcmp(szTok, "player") == 0 && NextToken(&p, szTok, sizeof(szTok)))    { m.nPlayer = strtol(szTok, NULL, 0) & 0xf; if (m.nPlayer > MAX_INPUT_PLAYERS) m.nPlayer = 0; continue; }
		if (strcmp(szTok, "merge") == 0 && NextToken(&p, szTok, sizeof(szTok)))     { m.bMerge = strtol(szTok, NULL, 0) ? 1 : 0; continue; }
		if (strcmp(szTok, "trigger") == 0 && NextToken(&p, szTok, sizeof(szTok))) {
			for (INT32 i = 0; i < TRIG_COUNT; i++) {
				if (strcmp(szTok, szTriggerKey[i]) == 0) m.nTrigger = i;
			}
			continue;
		}
		if (strcmp(szTok, "track") == 0 && NextToken(&p, szTok, sizeof(szTok))) {
			INT32 i = InpFindByName(szTok);
			if (i < 0 || MacroFindTrack(&m, i) >= 0) {
				bprintf(0, _T("Macros: input \"%s\" not found, track ignored.\n"), szTok);
				TrackMap.push_back(-1);
			} else {
				MacroTrack tr;
				tr.nInput = i;
				m.tracks.push_back(tr);
				TrackMap.push_back(m.tracks.size() - 1);
			}
			continue;
		}
		if (strcmp(szTok, "frame") == 0) {
			UINT16 nVal[256];
			INT32 nCols = 0, nRepeat = 1;
			while (NextToken(&p, szTok, sizeof(szTok))) {
				if (szTok[0] == '*') { nRepeat = strtol(szTok + 1, NULL, 0); continue; }
				if (nCols < 256) nVal[nCols++] = (UINT16)strtol(szTok, NULL, 0);
			}
			if (nRepeat < 1) nRepeat = 1;
			if (m.nFrames + nRepeat > MACRO_MAX_FRAMES) nRepeat = MACRO_MAX_FRAMES - m.nFrames;
			for (INT32 r = 0; r < nRepeat; r++) {
				for (UINT32 t = 0; t < m.tracks.size(); t++) m.tracks[t].v.push_back(0);
				for (INT32 c = 0; c < nCols && c < (INT32)TrackMap.size(); c++) {
					if (TrackMap[c] >= 0) m.tracks[TrackMap[c]].v.back() = nVal[c];
				}
				m.nFrames++;
			}
			continue;
		}
	}
	fclose(h);

	return 0;
}

static INT32 MacroSave()
{
	if (!bMacroOkay) return 1;

	const QString szFile = MacroFileName();

	if (Macros.empty()) {
		if (bMacrosDirty) QFile::remove(szFile);
		bMacrosDirty = false;
		return 0;
	}

	QDir().mkpath(QStringLiteral("config/macros"));

	FILE* h = fopen(szFile.toUtf8().constData(), "wt");
	if (h == NULL) return 1;

	fprintf(h, "// FinalBurn Neo input macros for %s\n", BurnDrvGetTextA(DRV_NAME));
	fprintf(h, "// \"frame\" lists one value per track, \"*N\" repeats the frame N times\n\n");
	fprintf(h, "version 1\n\n");

	for (UINT32 n = 0; n < Macros.size(); n++) {
		InpMacro& m = Macros[n];
		std::string szName = m.Name;
		for (char& c : szName) if (c == '"') c = '\'';

		fprintf(h, "macro \"%s\"\n", szName.c_str());
		fprintf(h, "hotkey 0x%04X\n", m.nHotkey);
		fprintf(h, "mirrorkey 0x%04X\n", m.nMirrorKey);
		fprintf(h, "trigger %s\n", szTriggerKey[m.nTrigger]);
		fprintf(h, "player %d\n", m.nPlayer);
		fprintf(h, "merge %d\n", m.bMerge);
		for (UINT32 t = 0; t < m.tracks.size(); t++) {
			fprintf(h, "track \"%s\"\n", Inp[m.tracks[t].nInput].szName);
		}
		for (INT32 f = 0; f < m.nFrames; ) {
			INT32 nRun = 1;
			while (f + nRun < m.nFrames) {
				bool bSame = true;
				for (UINT32 t = 0; t < m.tracks.size(); t++) {
					if (m.tracks[t].v[f + nRun] != m.tracks[t].v[f]) { bSame = false; break; }
				}
				if (!bSame) break;
				nRun++;
			}
			fprintf(h, "frame");
			for (UINT32 t = 0; t < m.tracks.size(); t++) {
				if (IsAnalog(Inp[m.tracks[t].nInput].nType)) {
					fprintf(h, " 0x%04X", m.tracks[t].v[f]);
				} else {
					fprintf(h, " %d", m.tracks[t].v[f]);
				}
			}
			if (nRun > 1) fprintf(h, " *%d", nRun);
			fprintf(h, "\n");
			f += nRun;
		}
		fprintf(h, "end\n\n");
	}
	fclose(h);

	bMacrosDirty = false;
	return 0;
}

static void MacroPlayStop(InpMacro* m)
{
	if (m->nPos < 0) return;

	for (UINT32 t = 0; t < m->tracks.size(); t++) {
		INT32 i = InpRemapPlayer(m->tracks[t].nInput, m->nPlayer);
		if (m->bMirrorRun) i = Inp[i].nMirror;
		if (!IsAnalog(Inp[i].nType) && !InpIsMapped(i)) *Inp[i].pVal = 0;
	}

	m->nPos = -1;
	m->nShowPos = -1;
}

static void MacroPlayStart(InpMacro* m, INT32 nFrom, bool bMirror, bool bLoop, bool bManual = false)
{
	if (m->nFrames <= 0 || m->tracks.empty()) return;
	if (m->nPos >= 0) MacroPlayStop(m);

	m->nPos = (nFrom >= 0 && nFrom < m->nFrames) ? nFrom : 0;
	m->bMirrorRun = bMirror ? 1 : 0;
	m->bLoopRun = bLoop ? 1 : 0;
	m->bManual = bManual ? 1 : 0;
}

static void MacroPlayStopAll()
{
	for (UINT32 n = 0; n < Macros.size(); n++) MacroPlayStop(&Macros[n]);
}

static void MacroApplyFrame(InpMacro* m)
{
	if (m->nPos >= m->nFrames) {
		if (m->bLoopRun && m->nFrames > 0) {
			m->nPos = 0;
		} else {
			MacroPlayStop(m);
			return;
		}
	}

	for (UINT32 t = 0; t < m->tracks.size(); t++) {
		MacroTrack& tr = m->tracks[t];
		INT32 i = InpRemapPlayer(tr.nInput, m->nPlayer);
		if (m->bMirrorRun) i = Inp[i].nMirror;

		UINT16 nVal = tr.v[m->nPos];
		if (IsAnalog(Inp[i].nType)) {
			if (!m->bMerge || nVal) *Inp[i].pShortVal = nVal;
		} else {
			if (m->bMerge) {
				if (nVal) *Inp[i].pVal = (UINT8)nVal;
			} else {
				*Inp[i].pVal = (UINT8)nVal;
			}
		}
	}

	m->nShowPos = m->nPos;
	m->nPos++;
}

static void MacroRecStart()
{
	MacroDefaults(&RecMacro);
	RecActive.assign(Inp.size(), 0);
	for (UINT32 i = 0; i < Inp.size(); i++) {
		MacroTrack tr;
		tr.nInput = i;
		RecMacro.tracks.push_back(tr);
	}
	bRecording = true;
	VidSNewShortMsg(_T("Macro: recording..."), 0xFF4040);
}

static void MacroRecFrameCapture()
{
	if (RecMacro.nFrames >= MACRO_MAX_FRAMES) return;

	for (UINT32 i = 0; i < Inp.size(); i++) {
		if (!Inp[i].bAutoRec) {
			RecMacro.tracks[i].v.push_back(0);
			continue;
		}
		UINT16 nVal = InpRead(i);
		std::vector<UINT16>& v = RecMacro.tracks[i].v;
		if (!RecActive[i]) {
			if (IsAnalog(Inp[i].nType) ? (!v.empty() && nVal != v[0]) : (nVal != 0)) RecActive[i] = 1;
		}
		v.push_back(nVal);
	}
	RecMacro.nFrames++;
}

static void MacroRecFinish(bool bTrim);

static void MacroRecStop(bool bKeep, bool bTrim)
{
	if (!bRecording) return;
	bRecording = false;

	if (bKeep) {
		MacroRecFinish(bTrim);
	} else {
		VidSNewShortMsg(_T("Macro: recording cancelled"));
	}
	MacroDefaults(&RecMacro);
	RecActive.clear();
}

static void MacroRecDlgDestroy();

INT32 MacroRecExit()
{
	MacroRecDlgDestroy();

	if (!bMacroOkay) return 0;

	if (bRecording) MacroRecStop(true, true);
	MacroPlayStopAll();
	if (bMacrosDirty) MacroSave();

	Macros.clear();
	Inp.clear();
	UndoClear();
	nCur = -1;
	nRecTarget = -1;
	bMacroOkay = false;

	return 0;
}

INT32 MacroRecInit()
{
	MacroRecExit();

	InpBuild();
	Macros.clear();
	UndoClear();
	nCur = -1;
	bMacroOkay = true;
	MacroLoad();
	bMacrosDirty = false;
	if (!Macros.empty()) nCur = 0;

	return 0;
}

void MacroRecFrame()
{
	if (!bMacroOkay || kNetGame || nReplayStatus == 2) return;

	for (UINT32 n = 0; n < Macros.size(); n++) {
		InpMacro& m = Macros[n];
		INT32 bKey = m.nHotkey ? InputGetSwitchState(m.nHotkey) : 0;
		INT32 bMir = m.nMirrorKey ? InputGetSwitchState(m.nMirrorKey) : 0;
		bool bEdge = bKey && !m.bPrevKey;
		bool bMirEdge = bMir && !m.bPrevMirror;
		m.bPrevKey = bKey;
		m.bPrevMirror = bMir;

		if (m.bWaitRelease) {
			if (bKey || bMir) {
				if (m.nPos >= 0) MacroApplyFrame(&m);
				continue;
			}
			m.bWaitRelease = 0;
		}

		switch (m.nTrigger) {
			case TRIG_ONCE:
				if (bEdge || bMirEdge) MacroPlayStart(&m, 0, bMirEdge && !bEdge, false);
				break;
			case TRIG_HOLD_REPEAT:
				if ((bKey || bMir) && m.nPos < 0) MacroPlayStart(&m, 0, bMir && !bKey, true);
				if (!bKey && !bMir && m.nPos >= 0 && !m.bManual) MacroPlayStop(&m);
				break;
			case TRIG_HOLD_ONCE:
				if (bEdge || bMirEdge) MacroPlayStart(&m, 0, bMirEdge && !bEdge, false);
				if (!bKey && !bMir && m.nPos >= 0 && !m.bManual) MacroPlayStop(&m);
				break;
			case TRIG_TOGGLE_LOOP:
				if (bEdge || bMirEdge) {
					if (m.nPos >= 0) MacroPlayStop(&m);
					else MacroPlayStart(&m, 0, bMirEdge && !bEdge, true);
				}
				break;
		}

		if (m.nPos >= 0) MacroApplyFrame(&m);
	}

	if (bRecording) MacroRecFrameCapture();
}

static INT32 nCellW = 12;
static INT32 nRowH = 18;
static INT32 nRulerH = 18;
static INT32 nLabelW = 140;
static INT32 nScrollX = 0;
static INT32 nScrollY = 0;
static INT32 nCursor = 0;
static INT32 nCurRow = 0;
static INT32 nSelA = -1, nSelB = -1;
static bool bFollow = true;
static bool bTrimAfterRec = true;
static bool bPreviewLoop = false;
static UINT16 nAnalogPaint = 0xFFFF;

static INT32 nKeyCapture = 0;
static INT32 nCaptureState = 0;
static INT32 nCaptureCode = -1;
static INT32 nCaptureStuck = -1;
static INT32 nCaptureCount = 0;

static std::vector<MacroTrack> ClipTracks;
static INT32 nClipFrames = 0;

static INT32 nDrag = 0;
static INT32 nDragRow = -1, nDragLast = -1;
static UINT16 nDragVal = 0;

static INT32 nLastShowPos = -2;
static UINT32 nLastLive = 0xFFFFFFFF;
static QString szLastStatus;

namespace {

class MacroGrid;
class MacroDialog;

MacroDialog* pMacroDlg = NULL;
MacroGrid* pGrid = NULL;

}

static InpMacro* EdMacro()
{
	if (bRecording) return &RecMacro;
	if (nCur < 0 || nCur >= (INT32)Macros.size()) return NULL;
	return &Macros[nCur];
}

static void EdRows(std::vector<INT32>& rows)
{
	rows.clear();
	InpMacro* m = EdMacro();
	if (m == NULL) return;
	for (UINT32 t = 0; t < m->tracks.size(); t++) {
		if (bRecording && !RecActive[t]) continue;
		rows.push_back(t);
	}
}

static void EdSelRange(INT32* pA, INT32* pB)
{
	if (nSelA < 0) { *pA = *pB = -1; return; }
	*pA = (nSelA < nSelB) ? nSelA : nSelB;
	*pB = (nSelA < nSelB) ? nSelB : nSelA;
}

static QString EdKeyText(INT32 nCode)
{
	if (nCode == 0) {
		return QStringLiteral("(none)");
	}
	QString szText = QString::fromUtf8(InputCodeDesc(nCode));
	for (UINT32 i = 0; i < nGameInpCount; i++) {
		if (GameInp[i].nInput == GIT_SWITCH && GameInp[i].Input.Switch.nCode == nCode) {
			struct BurnInputInfo bii;
			if (BurnDrvGetInputInfo(&bii, i) == 0 && bii.szName) {
				szText += QStringLiteral("  (also %1!)").arg(QString::fromUtf8(bii.szName));
			}
			break;
		}
	}
	return szText;
}

static void EdRefresh();
static void EdEnable();
static void EdGridScrollUpdate();
static void EdGridRedraw();
static INT32 EdVisFrames();

static void EdEnsureVisible(INT32 f)
{
	INT32 nVis = EdVisFrames();
	if (f < nScrollX) nScrollX = f;
	else if (f >= nScrollX + nVis) nScrollX = f - nVis + 1;
	EdGridScrollUpdate();
}

static void EdSelectMacro(INT32 n)
{
	if (n != nCur) UndoClear();
	nCur = n;
	nCursor = 0;
	nCurRow = 0;
	nScrollX = 0;
	nScrollY = 0;
	nSelA = nSelB = -1;
	EdRefresh();
}

static void EdNewMacro(const char* szBaseName)
{
	InpMacro m;
	MacroDefaults(&m);
	m.Name = QStringLiteral("%1 %2").arg(QString::fromUtf8(szBaseName)).arg((INT32)Macros.size() + 1).toStdString();
	Macros.push_back(m);
	bMacrosDirty = true;
	EdSelectMacro(Macros.size() - 1);
}

static void MacroRecFinish(bool bTrim)
{
	InpMacro& r = RecMacro;
	std::vector<char> bKeep(r.tracks.size(), 0);

	for (UINT32 t = 0; t < r.tracks.size(); t++) {
		if (RecActive[t]) {
			bKeep[t] = 1;
			bKeep[Inp[t].nMirror] = 1;
		}
	}

	INT32 nKept = 0;
	for (UINT32 t = 0; t < r.tracks.size(); t++) nKept += bKeep[t];

	if (nKept == 0 || r.nFrames == 0) {
		VidSNewShortMsg(_T("Macro: nothing recorded"));
		nRecTarget = -1;
		return;
	}

	if (nRecTarget < 0 || nRecTarget >= (INT32)Macros.size()) {
		InpMacro m;
		MacroDefaults(&m);
		m.Name = QStringLiteral("Macro %1").arg((INT32)Macros.size() + 1).toStdString();
		Macros.push_back(m);
		nRecTarget = Macros.size() - 1;
	}

	if (nRecTarget == nCur) {
		UndoPush();
	} else {
		UndoClear();
		nCur = nRecTarget;
	}

	InpMacro& m = Macros[nRecTarget];
	MacroPlayStop(&m);
	m.tracks.clear();
	m.nFrames = r.nFrames;
	for (UINT32 t = 0; t < r.tracks.size(); t++) {
		if (bKeep[t]) m.tracks.push_back(r.tracks[t]);
	}

	if (bTrim) {
		MacroTrimStart(&m);
		MacroTrimEnd(&m);
	}

	TCHAR szMsg[128];
	_stprintf(szMsg, _T("Macro: recorded %d frames"), m.nFrames);
	VidSNewShortMsg(szMsg);

	bMacrosDirty = true;
	MacroSave();

	nRecTarget = -1;
	nCursor = 0;
	nScrollX = 0;
	nSelA = nSelB = -1;
	EdRefresh();
}

void MacroRecToggleRecord()
{
	if (!bMacroOkay || !bDrvOkay) return;

	if (bRecording) {
		MacroRecStop(true, bTrimAfterRec);
	} else {
		if (kNetGame || nReplayStatus == 2) return;
		MacroPlayStopAll();
		nRecTarget = (pMacroDlg && nCur >= 0) ? nCur : -1;
		MacroRecStart();
		nScrollX = 0;
		EdRefresh();
	}
	if (pMacroDlg) EdEnable();
}

static void EdPaintCell(INT32 nRow, INT32 f, UINT16 nVal)
{
	InpMacro* m = EdMacro();
	std::vector<INT32> rows;
	EdRows(rows);
	if (m == NULL || bRecording || nRow < 0 || nRow >= (INT32)rows.size() || f < 0 || f >= m->nFrames) return;
	m->tracks[rows[nRow]].v[f] = nVal;
	bMacrosDirty = true;
}

static void EdSetCursor(INT32 f, bool bExtend)
{
	InpMacro* m = EdMacro();
	INT32 nMax = m ? m->nFrames : 0;
	if (f < 0) f = 0;
	if (f > nMax) f = nMax;
	if (bExtend && nMax > 0) {
		INT32 g = (f < nMax) ? f : nMax - 1;
		if (nSelA < 0) nSelA = (nCursor < nMax) ? nCursor : nMax - 1;
		nSelB = g;
	} else if (!bExtend) {
		nSelA = nSelB = -1;
	}
	nCursor = f;
	EdEnsureVisible(f);
	EdGridRedraw();
}

static void EdCopy()
{
	InpMacro* m = EdMacro();
	if (m == NULL || bRecording) return;
	INT32 a, b;
	EdSelRange(&a, &b);
	if (a < 0) { a = b = nCursor; }
	if (a >= m->nFrames) return;
	if (b >= m->nFrames) b = m->nFrames - 1;

	ClipTracks.clear();
	for (UINT32 t = 0; t < m->tracks.size(); t++) {
		MacroTrack tr;
		tr.nInput = m->tracks[t].nInput;
		tr.v.assign(m->tracks[t].v.begin() + a, m->tracks[t].v.begin() + b + 1);
		ClipTracks.push_back(tr);
	}
	nClipFrames = b - a + 1;
}

static void EdPaste()
{
	InpMacro* m = EdMacro();
	if (m == NULL || bRecording || nClipFrames <= 0) return;
	UndoPush();
	INT32 nAt = nCursor;
	for (UINT32 c = 0; c < ClipTracks.size(); c++) MacroAddTrack(m, ClipTracks[c].nInput);
	MacroInsertFrames(m, nAt, nClipFrames, -1);
	INT32 nCount = nClipFrames;
	if (nAt + nCount > m->nFrames) nCount = m->nFrames - nAt;
	for (UINT32 c = 0; c < ClipTracks.size(); c++) {
		INT32 t = MacroFindTrack(m, ClipTracks[c].nInput);
		for (INT32 f = 0; f < nCount; f++) m->tracks[t].v[nAt + f] = ClipTracks[c].v[f];
	}
	nSelA = nAt;
	nSelB = nAt + nCount - 1;
	EdRefresh();
}

static void EdDeleteSel()
{
	InpMacro* m = EdMacro();
	if (m == NULL || bRecording || m->nFrames == 0) return;
	INT32 a, b;
	EdSelRange(&a, &b);
	if (a < 0) { a = b = nCursor; }
	if (a >= m->nFrames) return;
	UndoPush();
	MacroDeleteFrames(m, a, b - a + 1);
	nSelA = nSelB = -1;
	nCursor = a;
	EdRefresh();
}

static void EdClearSel()
{
	InpMacro* m = EdMacro();
	if (m == NULL || bRecording) return;
	INT32 a, b;
	EdSelRange(&a, &b);
	if (a < 0) { a = b = nCursor; }
	if (a >= m->nFrames) return;
	if (b >= m->nFrames) b = m->nFrames - 1;
	UndoPush();
	for (UINT32 t = 0; t < m->tracks.size(); t++) {
		bool bAn = IsAnalog(Inp[m->tracks[t].nInput].nType);
		UINT16 nRest = bAn ? ((a > 0) ? m->tracks[t].v[a - 1] : m->tracks[t].v[b]) : 0;
		for (INT32 f = a; f <= b; f++) m->tracks[t].v[f] = nRest;
	}
	EdRefresh();
}

static void EdDupSel()
{
	InpMacro* m = EdMacro();
	if (m == NULL || bRecording || m->nFrames == 0) return;
	INT32 a, b;
	EdSelRange(&a, &b);
	if (a < 0) { a = b = (nCursor < m->nFrames) ? nCursor : m->nFrames - 1; }
	if (b >= m->nFrames) b = m->nFrames - 1;
	UndoPush();
	INT32 n = b - a + 1;
	if (m->nFrames + n > MACRO_MAX_FRAMES) n = MACRO_MAX_FRAMES - m->nFrames;
	for (UINT32 t = 0; t < m->tracks.size(); t++) {
		std::vector<UINT16> part(m->tracks[t].v.begin() + a, m->tracks[t].v.begin() + a + n);
		m->tracks[t].v.insert(m->tracks[t].v.begin() + b + 1, part.begin(), part.end());
	}
	m->nFrames += n;
	nSelA = b + 1;
	nSelB = b + n;
	EdRefresh();
}

static void EdInsert(INT32 nCount, bool bCopyCursor)
{
	InpMacro* m = EdMacro();
	if (m == NULL || bRecording || nCount <= 0) return;
	UndoPush();
	INT32 nFrom = -1;
	if (bCopyCursor && m->nFrames) nFrom = (nCursor < m->nFrames) ? nCursor : m->nFrames - 1;
	MacroInsertFrames(m, nCursor, nCount, nFrom);
	EdRefresh();
}

static void EdUndo(bool bRedo)
{
	if (bRecording) return;
	if (bRedo ? UndoApply(RedoStack, UndoStack) : UndoApply(UndoStack, RedoStack)) {
		EdRefresh();
	}
}

namespace {

class MacroGrid : public QAbstractScrollArea
{
public:
	explicit MacroGrid(QWidget* pParent) : QAbstractScrollArea(pParent)
	{
		setFocusPolicy(Qt::StrongFocus);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
		setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
		horizontalScrollBar()->setSingleStep(4);
		verticalScrollBar()->setSingleStep(1);
		connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this](int nValue) { nScrollX = nValue; viewport()->update(); });
		connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int nValue) { nScrollY = nValue; viewport()->update(); });
	}

	INT32 VisFrames() const
	{
		INT32 n = (viewport()->width() - nLabelW) / nCellW;
		return n > 1 ? n : 1;
	}

	INT32 VisRows() const
	{
		INT32 n = (viewport()->height() - nRulerH) / nRowH;
		return n > 1 ? n : 1;
	}

	void UpdateScroll()
	{
		InpMacro* m = EdMacro();
		std::vector<INT32> rows;
		EdRows(rows);

		const INT32 nFrames = m ? m->nFrames : 0;
		INT32 nMax = nFrames + 30;
		INT32 nPage = VisFrames();
		INT32 nTop = nMax - nPage + 1;
		if (nScrollX > nTop) nScrollX = nTop;
		if (nScrollX < 0) nScrollX = 0;
		{
			const QSignalBlocker Block(horizontalScrollBar());
			horizontalScrollBar()->setRange(0, nTop > 0 ? nTop : 0);
			horizontalScrollBar()->setPageStep(nPage);
			horizontalScrollBar()->setValue(nScrollX);
		}

		nMax = rows.size() ? rows.size() - 1 : 0;
		nPage = VisRows();
		nTop = nMax - nPage + 1;
		if (nScrollY > nTop) nScrollY = nTop;
		if (nScrollY < 0) nScrollY = 0;
		{
			const QSignalBlocker Block(verticalScrollBar());
			verticalScrollBar()->setRange(0, nTop > 0 ? nTop : 0);
			verticalScrollBar()->setPageStep(nPage);
			verticalScrollBar()->setValue(nScrollY);
		}
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(viewport());
		Paint(p);
	}

	void resizeEvent(QResizeEvent*) override
	{
		UpdateScroll();
		viewport()->update();
	}

	void wheelEvent(QWheelEvent* pEvent) override
	{
		const QPoint Delta = pEvent->angleDelta();
		const INT32 nDelta = (Delta.y() ? Delta.y() : Delta.x()) / 120;
		if (pEvent->modifiers() & Qt::ControlModifier) {
			nCellW += nDelta * 2;
			if (nCellW < 3) nCellW = 3;
			if (nCellW > 32) nCellW = 32;
		} else if (pEvent->modifiers() & Qt::ShiftModifier) {
			nScrollY -= nDelta;
		} else {
			nScrollX -= nDelta * 6;
		}
		UpdateScroll();
		viewport()->update();
		pEvent->accept();
	}

	void mousePressEvent(QMouseEvent* pEvent) override { Press(pEvent, false); }
	void mouseDoubleClickEvent(QMouseEvent* pEvent) override { Press(pEvent, true); }

	void mouseMoveEvent(QMouseEvent* pEvent) override
	{
		if (nDrag == 0) return;
		INT32 x = pEvent->position().toPoint().x();
		INT32 f = HitFrame(x < nLabelW ? nLabelW : x);
		InpMacro* m = EdMacro();
		if (m == NULL) return;
		if (nDrag == 1) {
			if (m->nFrames && nSelA >= 0) {
				nSelB = (f < m->nFrames) ? f : m->nFrames - 1;
				nCursor = f;
			}
		} else {
			if (f >= m->nFrames) f = m->nFrames - 1;
			INT32 a = (nDragLast < f) ? nDragLast : f, b = (nDragLast < f) ? f : nDragLast;
			for (INT32 g = a; g <= b; g++) EdPaintCell(nDragRow, g, nDragVal);
			nDragLast = f;
		}
		if (f >= 0) EdEnsureVisible(f);
		viewport()->update();
	}

	void mouseReleaseEvent(QMouseEvent*) override
	{
		if (nDrag) {
			nDrag = 0;
			szLastStatus.clear();
		}
	}

	void keyPressEvent(QKeyEvent* pEvent) override
	{
		const bool bCtrl = pEvent->modifiers() & Qt::ControlModifier;
		const bool bShift = pEvent->modifiers() & Qt::ShiftModifier;
		InpMacro* m = EdMacro();
		if (m == NULL || bRecording) return;
		std::vector<INT32> rows;
		EdRows(rows);
		switch (pEvent->key()) {
			case Qt::Key_Left:		EdSetCursor(nCursor - (bCtrl ? 10 : 1), bShift); break;
			case Qt::Key_Right:		EdSetCursor(nCursor + (bCtrl ? 10 : 1), bShift); break;
			case Qt::Key_Home:		EdSetCursor(0, bShift); break;
			case Qt::Key_End:		EdSetCursor(m->nFrames, bShift); break;
			case Qt::Key_Up:
				if (nCurRow > 0) nCurRow--;
				if (nCurRow < nScrollY) nScrollY = nCurRow;
				UpdateScroll();
				break;
			case Qt::Key_Down:
				if (nCurRow + 1 < (INT32)rows.size()) nCurRow++;
				if (nCurRow >= nScrollY + VisRows()) nScrollY = nCurRow - VisRows() + 1;
				UpdateScroll();
				break;
			case Qt::Key_Delete:	EdDeleteSel(); break;
			case Qt::Key_Insert:	EdInsert(1, bShift); break;
			case Qt::Key_Space:
				if (nCurRow < (INT32)rows.size() && nCursor < m->nFrames) {
					MacroTrack& tr = m->tracks[rows[nCurRow]];
					UndoPush();
					if (IsAnalog(Inp[tr.nInput].nType)) tr.v[nCursor] = (tr.v[nCursor] == nAnalogPaint) ? 0 : nAnalogPaint;
					else tr.v[nCursor] = tr.v[nCursor] ? 0 : 1;
					EdSetCursor(nCursor + 1, false);
				}
				break;
			case Qt::Key_C:			if (bCtrl) EdCopy(); break;
			case Qt::Key_X:			if (bCtrl) { EdCopy(); EdDeleteSel(); } break;
			case Qt::Key_V:			if (bCtrl) EdPaste(); break;
			case Qt::Key_Z:			if (bCtrl) EdUndo(bShift); break;
			case Qt::Key_Y:			if (bCtrl) EdUndo(true); break;
			case Qt::Key_A:			if (bCtrl && m->nFrames) { nSelA = 0; nSelB = m->nFrames - 1; } break;
			default:
				QAbstractScrollArea::keyPressEvent(pEvent);
				return;
		}
		EdEnable();
		viewport()->update();
	}

private:
	INT32 HitFrame(INT32 x) const
	{
		if (x < nLabelW) return -1;
		return nScrollX + (x - nLabelW) / nCellW;
	}

	INT32 HitRow(INT32 y) const
	{
		if (y < nRulerH) return -1;
		return nScrollY + (y - nRulerH) / nRowH;
	}

	void Press(QMouseEvent* pEvent, bool bDouble)
	{
		setFocus();
		const QPoint Pos = pEvent->position().toPoint();
		const bool bRight = pEvent->button() == Qt::RightButton;
		const bool bShift = pEvent->modifiers() & Qt::ShiftModifier;
		INT32 f = HitFrame(Pos.x()), r = HitRow(Pos.y());
		InpMacro* m = EdMacro();
		if (m == NULL || bRecording) return;
		std::vector<INT32> rows;
		EdRows(rows);

		if (Pos.y() < nRulerH) {
			if (f < 0) return;
			if (bDouble && !bRight && f < m->nFrames) {
				MacroPlayStart(m, f, false, bPreviewLoop, true);
				return;
			}
			EdSetCursor(f, bShift);
			if (!bShift && f < m->nFrames) { nSelA = nSelB = f; }
			nDrag = 1;
			viewport()->update();
			return;
		}

		if (r >= 0 && r < (INT32)rows.size()) {
			nCurRow = r;
			MacroTrack& tr = m->tracks[rows[r]];
			if (f >= 0 && f < m->nFrames) {
				bool bAn = IsAnalog(Inp[tr.nInput].nType);
				UndoPush();
				if (bRight) {
					nDragVal = bAn ? ((f > 0) ? tr.v[f - 1] : 0) : 0;
					nDrag = 3;
				} else {
					if (bAn) nDragVal = (tr.v[f] == nAnalogPaint) ? 0 : nAnalogPaint;
					else nDragVal = tr.v[f] ? 0 : 1;
					nDrag = 2;
				}
				nDragRow = r;
				nDragLast = f;
				EdPaintCell(r, f, nDragVal);
				nCursor = f;
			}
			EdEnable();
			viewport()->update();
		}
	}

	void Paint(QPainter& p)
	{
		const INT32 w = viewport()->width();
		const INT32 h = viewport()->height();
		if (w <= 0 || h <= 0) return;

		const QColor cWhite(0xff, 0xff, 0xff);
		p.fillRect(0, 0, w, h, cWhite);

		InpMacro* m = EdMacro();
		std::vector<INT32> rows;
		EdRows(rows);

		const QColor cOn = bRecording ? QColor(0xd0, 0x30, 0x30) : QColor(0x30, 0x60, 0xd0);
		const QColor cOnPlay(0x10, 0xa0, 0x30);
		const QColor cPast(0xe4, 0xe4, 0xe4);
		const QColor cSel(0xff, 0xf0, 0xa0);
		const QColor cPlay(0xb8, 0xf0, 0xb8);
		const QColor cLabel(0xf0, 0xf0, 0xf0);
		const QColor cLabelSel(0xcc, 0xdd, 0xff);
		const QColor cLive(0x60, 0xe0, 0x60);
		const QColor cRuler(0xe8, 0xe8, 0xf0);
		const QColor cGrid(0xe0, 0xe0, 0xe0);
		const QColor cTen(0xa8, 0xa8, 0xa8);
		const QColor cSec(0x50, 0x50, 0x50);

		const INT32 nFrames = m ? m->nFrames : 0;
		const INT32 nVisF = VisFrames() + 1;
		INT32 nSA, nSB;
		EdSelRange(&nSA, &nSB);
		const INT32 nShow = (m && !bRecording) ? m->nShowPos : -1;

		for (INT32 c = 0; c < nVisF; c++) {
			INT32 f = nScrollX + c;
			const QRect rcc(nLabelW + c * nCellW, nRulerH, nCellW, h - nRulerH);
			if (f >= nFrames) p.fillRect(rcc, cPast);
			else if (f == nShow) p.fillRect(rcc, cPlay);
			else if (nSA >= 0 && f >= nSA && f <= nSB) p.fillRect(rcc, cSel);
		}

		if (m) {
			for (INT32 r = 0; r + nScrollY < (INT32)rows.size(); r++) {
				INT32 y = nRulerH + r * nRowH;
				if (y > h) break;
				MacroTrack& tr = m->tracks[rows[r + nScrollY]];
				bool bAn = IsAnalog(Inp[tr.nInput].nType);
				bool bRel = Inp[tr.nInput].nType == BIT_ANALOG_REL;
				for (INT32 c = 0; c < nVisF; c++) {
					INT32 f = nScrollX + c;
					if (f >= nFrames) break;
					UINT16 v = tr.v[f];
					INT32 x = nLabelW + c * nCellW;
					const QColor& cCell = (f == nShow) ? cOnPlay : cOn;
					if (!bAn) {
						if (v) {
							p.fillRect(x + 1, y + 3, nCellW - 1, nRowH - 5, cCell);
						}
					} else {
						INT32 nH = nRowH - 5;
						INT32 nTop, nBottom;
						if (bRel) {
							INT32 s = (INT16)v;
							INT32 nMid = y + 2 + nH / 2;
							INT32 d = s * (nH / 2) / 32768;
							if (d == 0 && s) d = (s > 0) ? 1 : -1;
							nTop = (d > 0) ? nMid - d : nMid;
							nBottom = (d > 0) ? nMid : nMid - d;
						} else {
							INT32 d = (INT32)v * nH / 65535;
							nTop = y + 2 + nH - d;
							nBottom = y + 2 + nH;
						}
						if (nBottom > nTop) p.fillRect(x + 1, nTop, nCellW - 1, nBottom - nTop, cCell);
					}
				}
				p.setPen(cGrid);
				p.drawLine(nLabelW, y + nRowH - 1, w, y + nRowH - 1);
			}
		}

		for (INT32 c = 0; c <= nVisF; c++) {
			INT32 f = nScrollX + c;
			INT32 x = nLabelW + c * nCellW;
			if (f % 60 == 0) p.setPen(cSec);
			else if (f % 10 == 0) p.setPen(cTen);
			else if (nCellW >= 6) p.setPen(cGrid);
			else continue;
			p.drawLine(x, nRulerH, x, h);
		}

		p.fillRect(nLabelW, 0, w - nLabelW, nRulerH, cRuler);
		INT32 nStep = 10;
		while (nStep * nCellW < 34) nStep = (nStep == 10) ? 30 : (nStep == 30) ? 60 : nStep * 2;
		for (INT32 c = 0; c < nVisF; c++) {
			INT32 f = nScrollX + c;
			INT32 x = nLabelW + c * nCellW;
			if (nSA >= 0 && f >= nSA && f <= nSB) {
				p.fillRect(x, nRulerH - 5, nCellW, 5, cOn);
			}
			if (f % nStep == 0) {
				p.setPen(cSec);
				p.drawLine(x, nRulerH - 6, x, nRulerH);
				p.setPen(QColor(0x20, 0x20, 0x20));
				p.drawText(QRect(x + 2, 0, nStep * nCellW, nRulerH - 4), Qt::AlignLeft | Qt::AlignVCenter, QString::number(f));
			}
		}
		if (nShow >= nScrollX && nShow < nScrollX + nVisF) {
			INT32 x = nLabelW + (nShow - nScrollX) * nCellW + nCellW / 2;
			QPolygon Tri;
			Tri << QPoint(x - 5, nRulerH - 9) << QPoint(x + 5, nRulerH - 9) << QPoint(x, nRulerH - 1);
			p.setPen(Qt::NoPen);
			p.setBrush(cOnPlay);
			p.drawPolygon(Tri);
			p.setBrush(Qt::NoBrush);
		}

		if (!bRecording && nCursor >= nScrollX && nCursor <= nScrollX + nVisF) {
			INT32 x = nLabelW + (nCursor - nScrollX) * nCellW;
			p.setPen(QPen(QColor(0xe0, 0x00, 0x00), 2));
			p.drawLine(x, 0, x, h);
		}

		p.fillRect(0, 0, nLabelW, h, cLabel);
		{
			const QString szHead = bRecording ? QStringLiteral("REC  %1 frames").arg(m ? m->nFrames : 0) : QStringLiteral("Track / frame");
			p.setPen(bRecording ? QColor(0xd0, 0, 0) : QColor(0x40, 0x40, 0x40));
			p.drawText(QRect(4, 0, nLabelW - 6, nRulerH), Qt::AlignLeft | Qt::AlignVCenter, szHead);
		}
		const QFontMetrics Metrics(font());
		if (m) {
			for (INT32 r = 0; r + nScrollY < (INT32)rows.size(); r++) {
				INT32 y = nRulerH + r * nRowH;
				if (y > h) break;
				INT32 t = rows[r + nScrollY];
				INT32 i = m->tracks[t].nInput;
				if (!bRecording && r + nScrollY == nCurRow) p.fillRect(0, y, nLabelW, nRowH, cLabelSel);

				UINT16 nLive = InpRead(i);
				bool bLiveOn = IsAnalog(Inp[i].nType) ? false : (nLive != 0);
				const QRect rcd(3, y + 4, 10, nRowH - 8);
				p.fillRect(rcd, bLiveOn ? cLive : cWhite);
				p.setPen(Qt::gray);
				p.drawRect(rcd.adjusted(0, 0, -1, -1));

				QString szLbl = QString::fromUtf8(Inp[i].szName);
				if (IsAnalog(Inp[i].nType)) szLbl += QString::asprintf("  %04X", nLive);
				const QRect rct(17, y, nLabelW - 19, nRowH);
				p.setPen(Qt::black);
				p.drawText(rct, Qt::AlignLeft | Qt::AlignVCenter, Metrics.elidedText(szLbl, Qt::ElideRight, rct.width()));

				p.setPen(cGrid);
				p.drawLine(0, y + nRowH - 1, nLabelW, y + nRowH - 1);
			}
			if (rows.empty()) {
				p.setPen(QColor(0x60, 0x60, 0x60));
				p.drawText(QRect(nLabelW + 8, nRulerH + 8, w - nLabelW - 16, h - nRulerH - 16), Qt::TextWordWrap,
					bRecording ? QStringLiteral("Recording - play the game, the inputs you use appear here.")
							   : QStringLiteral("Empty macro - press Record and play, or add a track and some frames."));
			}
		} else {
			p.setPen(QColor(0x60, 0x60, 0x60));
			p.drawText(QRect(nLabelW + 8, nRulerH + 8, w - nLabelW - 16, h - nRulerH - 16), Qt::TextWordWrap, QStringLiteral("No macro - press New or Record."));
		}
		p.setPen(cTen);
		p.drawLine(nLabelW - 1, 0, nLabelW - 1, h);
		p.drawLine(0, nRulerH - 1, w, nRulerH - 1);
	}
};

class MacroKeyFilter : public QObject
{
public:
	bool eventFilter(QObject* pObj, QEvent* pEvent) override;
};
MacroKeyFilter KeyFilter;

class MacroDialog : public QDialog
{
public:
	QComboBox* pList;
	QPushButton* pNew;
	QPushButton* pDup;
	QPushButton* pDel;
	QLineEdit* pName;
	QLineEdit* pKey;
	QPushButton* pKeySet;
	QPushButton* pKeyClr;
	QLineEdit* pMKey;
	QPushButton* pMKeySet;
	QPushButton* pMKeyClr;
	QComboBox* pTrigger;
	QComboBox* pPlayer;
	QCheckBox* pMerge;
	QPushButton* pRec;
	QPushButton* pPlay;
	QPushButton* pPlayCur;
	QPushButton* pStop;
	QCheckBox* pLoop;
	QCheckBox* pTrim;
	QCheckBox* pFollow;
	QLabel* pStatus;
	QPushButton* pIns;
	QSpinBox* pInsN;
	QPushButton* pDelSel;
	QPushButton* pDupSel;
	QPushButton* pClrSel;
	QPushButton* pTrimStart;
	QPushButton* pTrimEnd;
	QPushButton* pUndo;
	QPushButton* pRedo;
	QComboBox* pAddInp;
	QPushButton* pAddTrk;
	QPushButton* pDelTrk;
	QLineEdit* pAnVal;
	MacroGrid* pGridWidget;
	QString szStatusText;
	bool bClosing = false;

	MacroDialog() : QDialog(NULL)
	{
		setWindowTitle(QStringLiteral("Input macros - record / play / edit"));
		setAttribute(Qt::WA_DeleteOnClose, false);

		auto Button = [this](const QString& szText) {
			QPushButton* pButton = new QPushButton(szText, this);
			pButton->setAutoDefault(false);
			return pButton;
		};
		auto Label = [this](const QString& szText) { return new QLabel(szText, this); };

		pList = new QComboBox(this);
		pList->setMinimumContentsLength(20);
		pNew = Button(QStringLiteral("New"));
		pDup = Button(QStringLiteral("Duplicate"));
		pDel = Button(QStringLiteral("Delete"));
		pName = new QLineEdit(this);
		pName->setMaxLength(60);

		pKey = new QLineEdit(this);
		pKey->setReadOnly(true);
		pKeySet = Button(QStringLiteral("Set..."));
		pKeyClr = Button(QStringLiteral("Clear"));
		pMKey = new QLineEdit(this);
		pMKey->setReadOnly(true);
		pMKeySet = Button(QStringLiteral("Set..."));
		pMKeyClr = Button(QStringLiteral("Clear"));

		pTrigger = new QComboBox(this);
		pPlayer = new QComboBox(this);
		pMerge = new QCheckBox(QStringLiteral("Merge with live input (don't override it)"), this);

		pRec = Button(QStringLiteral("Record"));
		pPlay = Button(QStringLiteral("Play"));
		pPlayCur = Button(QStringLiteral("Play from cursor"));
		pStop = Button(QStringLiteral("Stop"));
		pLoop = new QCheckBox(QStringLiteral("Loop"), this);
		pTrim = new QCheckBox(QStringLiteral("Trim after rec."), this);
		pFollow = new QCheckBox(QStringLiteral("Follow playhead"), this);
		pStatus = new QLabel(this);
		pStatus->setMinimumWidth(160);
		pStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

		pIns = Button(QStringLiteral("Insert"));
		pInsN = new QSpinBox(this);
		pInsN->setRange(1, MACRO_MAX_FRAMES);
		pInsN->setValue(1);
		pDelSel = Button(QStringLiteral("Delete sel."));
		pDupSel = Button(QStringLiteral("Duplicate sel."));
		pClrSel = Button(QStringLiteral("Clear sel."));
		pTrimStart = Button(QStringLiteral("Trim start"));
		pTrimEnd = Button(QStringLiteral("Trim end"));
		pUndo = Button(QStringLiteral("Undo"));
		pRedo = Button(QStringLiteral("Redo"));

		pAddInp = new QComboBox(this);
		pAddInp->setMinimumContentsLength(20);
		pAddTrk = Button(QStringLiteral("Add track"));
		pDelTrk = Button(QStringLiteral("Remove track"));
		pAnVal = new QLineEdit(this);
		pAnVal->setMaxLength(4);
		pAnVal->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9A-Fa-f]{0,4}")), pAnVal));
		pAnVal->setMaximumWidth(QFontMetrics(font()).horizontalAdvance(QStringLiteral("FFFFFF")) + 12);

		pGridWidget = new MacroGrid(this);
		pGrid = pGridWidget;

		QLabel* pHelp = Label(QStringLiteral("Grid: click/drag paints, right-drag erases, Space toggles, ruler drag selects frames, double-click ruler plays from there.  "
			"Wheel scrolls, Shift+wheel rows, Ctrl+wheel zooms.  Del deletes, Ins inserts (Shift: copy), Ctrl+C/X/V, Ctrl+Z/Y undo/redo."));
		pHelp->setWordWrap(true);
		QPushButton* pSave = Button(QStringLiteral("Save"));
		QPushButton* pClose = new QPushButton(QStringLiteral("Close"), this);
		pClose->setDefault(true);

		QVBoxLayout* pMain = new QVBoxLayout(this);
		auto Row = [pMain]() { QHBoxLayout* pRow = new QHBoxLayout(); pMain->addLayout(pRow); return pRow; };

		QHBoxLayout* r1 = Row();
		r1->addWidget(Label(QStringLiteral("Macro:")));
		r1->addWidget(pList, 1);
		r1->addWidget(pNew);
		r1->addWidget(pDup);
		r1->addWidget(pDel);
		r1->addSpacing(8);
		r1->addWidget(Label(QStringLiteral("Name:")));
		r1->addWidget(pName, 1);

		QHBoxLayout* r2 = Row();
		r2->addWidget(Label(QStringLiteral("Hotkey:")));
		r2->addWidget(pKey, 1);
		r2->addWidget(pKeySet);
		r2->addWidget(pKeyClr);
		r2->addSpacing(8);
		r2->addWidget(Label(QStringLiteral("Mirrored key:")));
		r2->addWidget(pMKey, 1);
		r2->addWidget(pMKeySet);
		r2->addWidget(pMKeyClr);

		QHBoxLayout* r3 = Row();
		r3->addWidget(Label(QStringLiteral("Trigger:")));
		r3->addWidget(pTrigger);
		r3->addSpacing(8);
		r3->addWidget(Label(QStringLiteral("Play as:")));
		r3->addWidget(pPlayer);
		r3->addSpacing(8);
		r3->addWidget(pMerge);
		r3->addStretch(1);

		QHBoxLayout* r4 = Row();
		r4->addWidget(pRec);
		r4->addWidget(pPlay);
		r4->addWidget(pPlayCur);
		r4->addWidget(pStop);
		r4->addSpacing(8);
		r4->addWidget(pLoop);
		r4->addWidget(pTrim);
		r4->addWidget(pFollow);
		r4->addSpacing(8);
		r4->addWidget(pStatus, 1);

		QHBoxLayout* r5 = Row();
		r5->addWidget(pIns);
		r5->addWidget(pInsN);
		r5->addWidget(Label(QStringLiteral("frames")));
		r5->addSpacing(8);
		r5->addWidget(pDelSel);
		r5->addWidget(pDupSel);
		r5->addWidget(pClrSel);
		r5->addSpacing(8);
		r5->addWidget(pTrimStart);
		r5->addWidget(pTrimEnd);
		r5->addSpacing(8);
		r5->addWidget(pUndo);
		r5->addWidget(pRedo);
		r5->addStretch(1);

		QHBoxLayout* r6 = Row();
		r6->addWidget(Label(QStringLiteral("Track:")));
		r6->addWidget(pAddInp, 1);
		r6->addWidget(pAddTrk);
		r6->addWidget(pDelTrk);
		r6->addSpacing(8);
		r6->addWidget(Label(QStringLiteral("Analog paint value (hex):")));
		r6->addWidget(pAnVal);
		r6->addStretch(1);

		pMain->addWidget(pGridWidget, 1);

		QHBoxLayout* r7 = Row();
		r7->addWidget(pHelp, 1);
		r7->addWidget(pSave, 0, Qt::AlignBottom);
		r7->addWidget(pClose, 0, Qt::AlignBottom);

		const QFontMetrics Metrics(font());
		nRowH = Metrics.height() + 5;
		if (nRowH < 18) nRowH = 18;
		nRulerH = nRowH;
		nLabelW = 100;
		for (UINT32 i = 0; i < Inp.size(); i++) {
			INT32 nW = Metrics.horizontalAdvance(QString::fromUtf8(Inp[i].szName)) + (IsAnalog(Inp[i].nType) ? 60 : 30);
			if (nW > nLabelW) nLabelW = nW;
		}
		if (nLabelW > 220) nLabelW = 220;
		pGridWidget->setMinimumHeight(nRulerH + nRowH * 4 + 24);

		FillCombos();
		pFollow->setChecked(bFollow);
		pTrim->setChecked(bTrimAfterRec);
		pLoop->setChecked(bPreviewLoop);

		Connect(pClose, pSave);

		resize(sizeHint().width() > 760 ? sizeHint().width() : 760, 540);
	}

	void FillCombos()
	{
		for (INT32 i = 0; i < TRIG_COUNT; i++) pTrigger->addItem(QString::fromUtf8(szTriggerName[i]));

		pPlayer->addItem(QStringLiteral("As recorded"));
		for (INT32 i = 1; i <= MAX_INPUT_PLAYERS; i++) pPlayer->addItem(QStringLiteral("Player %1").arg(i));

		for (UINT32 i = 0; i < Inp.size(); i++) {
			if (!Inp[i].bValid) continue;
			pAddInp->addItem(QString::fromUtf8(Inp[i].szName) + (IsAnalog(Inp[i].nType) ? QStringLiteral(" (analog)") : QString()), (int)i);
		}
		pAddInp->setCurrentIndex(0);

		pAnVal->setText(QString::asprintf("%04X", nAnalogPaint));
	}

	InpMacro* Current() const
	{
		return (nCur >= 0 && nCur < (INT32)Macros.size()) ? &Macros[nCur] : NULL;
	}

	void Connect(QPushButton* pClose, QPushButton* pSave)
	{
		connect(pClose, &QPushButton::clicked, this, [this] { close(); });
		connect(pSave, &QPushButton::clicked, this, [] { MacroSave(); szLastStatus.clear(); });

		connect(pList, QOverload<int>::of(&QComboBox::activated), this, [](int n) { if (n >= 0) EdSelectMacro(n); });
		connect(pNew, &QPushButton::clicked, this, [] { EdNewMacro("Macro"); });
		connect(pDup, &QPushButton::clicked, this, [this] {
			InpMacro* m = Current();
			if (m == NULL) return;
			InpMacro c = *m;
			c.nPos = c.nShowPos = -1;
			c.nHotkey = c.nMirrorKey = 0;
			c.Name = QString::fromUtf8((m->Name + " copy").c_str()).left(63).toStdString();
			Macros.push_back(c);
			bMacrosDirty = true;
			EdSelectMacro(Macros.size() - 1);
		});
		connect(pDel, &QPushButton::clicked, this, [this] {
			InpMacro* m = Current();
			if (m == NULL) return;
			if (QMessageBox::question(this, QStringLiteral("Input macros"), QStringLiteral("Delete macro \"%1\"?").arg(QString::fromUtf8(m->Name.c_str()))) == QMessageBox::Yes) {
				MacroPlayStop(m);
				Macros.erase(Macros.begin() + nCur);
				bMacrosDirty = true;
				UndoClear();
				EdSelectMacro(Macros.empty() ? -1 : (nCur > 0 ? nCur - 1 : 0));
			}
		});
		connect(pName, &QLineEdit::textEdited, this, [this](const QString& szText) {
			InpMacro* m = Current();
			if (m == NULL) return;
			m->Name = szText.toStdString();
			bMacrosDirty = true;
		});
		connect(pName, &QLineEdit::editingFinished, this, [this] { MacroListFill(); });

		auto KeySet = [this](INT32 nWhich) {
			if (Current() == NULL) return;
			if (nKeyCapture) CaptureCancel();
			else CaptureStart(nWhich);
		};
		connect(pKeySet, &QPushButton::clicked, this, [KeySet] { KeySet(1); });
		connect(pMKeySet, &QPushButton::clicked, this, [KeySet] { KeySet(2); });
		connect(pKeyClr, &QPushButton::clicked, this, [this] { if (InpMacro* m = Current()) { m->nHotkey = 0; bMacrosDirty = true; EdRefresh(); } });
		connect(pMKeyClr, &QPushButton::clicked, this, [this] { if (InpMacro* m = Current()) { m->nMirrorKey = 0; bMacrosDirty = true; EdRefresh(); } });

		connect(pTrigger, QOverload<int>::of(&QComboBox::activated), this, [this](int n) {
			InpMacro* m = Current();
			if (m == NULL) return;
			MacroPlayStop(m);
			m->nTrigger = (n < 0 || n >= TRIG_COUNT) ? 0 : n;
			bMacrosDirty = true;
		});
		connect(pPlayer, QOverload<int>::of(&QComboBox::activated), this, [this](int n) {
			InpMacro* m = Current();
			if (m == NULL) return;
			MacroPlayStop(m);
			m->nPlayer = (n < 0 || n > MAX_INPUT_PLAYERS) ? 0 : n;
			bMacrosDirty = true;
		});
		connect(pMerge, &QCheckBox::clicked, this, [this](bool bChecked) { if (InpMacro* m = Current()) { m->bMerge = bChecked ? 1 : 0; bMacrosDirty = true; } });

		connect(pFollow, &QCheckBox::clicked, this, [](bool bChecked) { bFollow = bChecked; });
		connect(pTrim, &QCheckBox::clicked, this, [](bool bChecked) { bTrimAfterRec = bChecked; });
		connect(pLoop, &QCheckBox::clicked, this, [](bool bChecked) { bPreviewLoop = bChecked; });

		connect(pRec, &QPushButton::clicked, this, [] { MacroRecToggleRecord(); });
		connect(pPlay, &QPushButton::clicked, this, [this] { if (InpMacro* m = Current()) MacroPlayStart(m, 0, false, bPreviewLoop, true); });
		connect(pPlayCur, &QPushButton::clicked, this, [this] { if (InpMacro* m = Current()) MacroPlayStart(m, nCursor, false, bPreviewLoop, true); });
		connect(pStop, &QPushButton::clicked, this, [] {
			if (bRecording) MacroRecStop(true, bTrimAfterRec);
			MacroPlayStopAll();
			EdRefresh();
		});

		connect(pIns, &QPushButton::clicked, this, [this] { EdInsert(pInsN->value() > 0 ? pInsN->value() : 1, false); });
		connect(pDelSel, &QPushButton::clicked, this, [] { EdDeleteSel(); });
		connect(pDupSel, &QPushButton::clicked, this, [] { EdDupSel(); });
		connect(pClrSel, &QPushButton::clicked, this, [] { EdClearSel(); });
		connect(pUndo, &QPushButton::clicked, this, [] { EdUndo(false); });
		connect(pRedo, &QPushButton::clicked, this, [] { EdUndo(true); });

		auto Trim = [this](bool bStart) {
			InpMacro* m = Current();
			if (m == NULL) return;
			UndoPush();
			INT32 n = bStart ? MacroTrimStart(m) : MacroTrimEnd(m);
			if (n == 0) UndoStack.pop_back();
			if (bStart && n) nCursor = (nCursor > n) ? nCursor - n : 0;
			nSelA = nSelB = -1;
			EdRefresh();
		};
		connect(pTrimStart, &QPushButton::clicked, this, [Trim] { Trim(true); });
		connect(pTrimEnd, &QPushButton::clicked, this, [Trim] { Trim(false); });

		connect(pAddTrk, &QPushButton::clicked, this, [this] {
			InpMacro* m = Current();
			if (m == NULL || pAddInp->currentIndex() < 0) return;
			INT32 i = pAddInp->currentData().toInt();
			if (MacroFindTrack(m, i) >= 0) return;
			UndoPush();
			MacroAddTrack(m, i);
			if (m->nFrames == 0) MacroInsertFrames(m, 0, 30, -1);
			nCurRow = m->tracks.size() - 1;
			EdRefresh();
		});
		connect(pDelTrk, &QPushButton::clicked, this, [this] {
			InpMacro* m = Current();
			if (m == NULL || nCurRow < 0 || nCurRow >= (INT32)m->tracks.size()) return;
			UndoPush();
			m->tracks.erase(m->tracks.begin() + nCurRow);
			EdRefresh();
		});
		connect(pAnVal, &QLineEdit::textEdited, this, [](const QString& szText) { nAnalogPaint = (UINT16)szText.toUInt(NULL, 16); });
	}

	void MacroListFill()
	{
		const QSignalBlocker Block(pList);
		pList->clear();
		for (UINT32 n = 0; n < Macros.size(); n++) {
			QString szText = QString::fromUtf8(Macros[n].Name.c_str());
			if (Macros[n].nHotkey) {
				szText += QStringLiteral("  [%1]").arg(QString::fromUtf8(InputCodeDesc(Macros[n].nHotkey)));
			}
			pList->addItem(szText);
		}
		pList->setCurrentIndex(nCur);
	}

	void EnableControls()
	{
		const bool bHave = (nCur >= 0 && nCur < (INT32)Macros.size());
		const bool bEdit = bHave && !bRecording;
		QWidget* pEditWidgets[] = {
			pDup, pDel, pName, pKeySet, pKeyClr, pMKeySet, pMKeyClr,
			pTrigger, pPlayer, pMerge, pPlay, pPlayCur, pIns, pInsN,
			pDelSel, pDupSel, pClrSel, pTrimStart, pTrimEnd, pAddInp,
			pAddTrk, pDelTrk
		};
		for (QWidget* pWidget : pEditWidgets) pWidget->setEnabled(bEdit);
		pList->setEnabled(!bRecording);
		pNew->setEnabled(!bRecording);
		pUndo->setEnabled(!bRecording && !UndoStack.empty());
		pRedo->setEnabled(!bRecording && !RedoStack.empty());
		pRec->setEnabled(bDrvOkay && !kNetGame && nReplayStatus != 2);
		pRec->setText(bRecording ? QStringLiteral("Stop rec.") : QStringLiteral("Record"));
	}

	void Refresh()
	{
		MacroListFill();

		InpMacro* m = Current();
		if (!pName->hasFocus() || m == NULL) pName->setText(m ? QString::fromUtf8(m->Name.c_str()) : QString());
		pKey->setText(EdKeyText(m ? m->nHotkey : 0));
		pMKey->setText(EdKeyText(m ? m->nMirrorKey : 0));
		pTrigger->setCurrentIndex(m ? m->nTrigger : 0);
		pPlayer->setCurrentIndex(m ? m->nPlayer : 0);
		pMerge->setChecked(m && m->bMerge);

		InpMacro* e = EdMacro();
		if (e) {
			if (nCursor > e->nFrames) nCursor = e->nFrames;
			INT32 nRows = bRecording ? 0 : e->tracks.size();
			if (!bRecording && nCurRow >= nRows) nCurRow = nRows ? nRows - 1 : 0;
		}
		if (e && nSelA >= 0 && (nSelA >= e->nFrames || nSelB >= e->nFrames)) nSelA = nSelB = -1;

		EnableControls();
		pGridWidget->UpdateScroll();
		pGridWidget->viewport()->update();
		szLastStatus.clear();
	}

	void SetStatus(const QString& szText)
	{
		szStatusText = szText;
		pStatus->setText(QFontMetrics(pStatus->font()).elidedText(szText, Qt::ElideRight, pStatus->width()));
	}

	void CaptureStart(INT32 nWhich)
	{
		nKeyCapture = nWhich;
		nCaptureState = 4;
		nCaptureCode = -1;
		nCaptureStuck = -1;
		nCaptureCount = 0;
		InputFind(2);
		szLastStatus.clear();
		(nWhich == 1 ? pKey : pMKey)->setFocus();
	}

	void CaptureCancel()
	{
		nKeyCapture = 0;
		nCaptureState = 0;
		szLastStatus.clear();
	}

	void CaptureFinish(INT32 nCode)
	{
		if (nCode <= 0) return;

		if (nCode == 0x01) {
			CaptureCancel();
			return;
		}

		if (InpMacro* m = Current()) {
			if (nKeyCapture == 1) m->nHotkey = nCode;
			else m->nMirrorKey = nCode;
			m->bWaitRelease = 1;
			bMacrosDirty = true;
		}
		nKeyCapture = 0;
		nCaptureState = 0;
		EdRefresh();
	}

	void CaptureUpdate()
	{
		INT32 nFind = InputFind(nCaptureState);

		bool bMouseButton = (nFind & 0xC000) == 0x8000 && (nFind & 0xFF) >= 0x80;
		bool bPressed = (nFind >= 0 && nFind < 0x8000) || bMouseButton;

		if (nCaptureState == 4) {
			if (bPressed) {
				if (++nCaptureCount >= 45) {
					nCaptureStuck = nFind;
					nCaptureState = 8;
					szLastStatus.clear();
				}
				return;
			}
			nCaptureState = 8;
			szLastStatus.clear();
			return;
		}

		if (nCaptureState == 8) {
			if (!bPressed || nFind == nCaptureStuck) return;
			nCaptureCode = nFind;
			nCaptureState = 16;
			return;
		}

		if (nCaptureState == 16) {
			if (bPressed && nFind != nCaptureStuck) {
				nCaptureCode = nFind;
				return;
			}
			CaptureFinish(nCaptureCode);
		}
	}

	void Status()
	{
		InpMacro* m = EdMacro();
		QString szText;
		if (m == NULL) {
		} else if (bRecording) {
			szText = QString::asprintf("REC  %d frames (%.2fs)", m->nFrames, m->nFrames / 60.0);
		} else {
			INT32 a, b;
			EdSelRange(&a, &b);
			szText = QString::asprintf("%d frames (%.2fs)  cursor %d", m->nFrames, m->nFrames / 60.0, nCursor);
			if (a >= 0) szText += QString::asprintf("  sel %d-%d (%d)", a, b, b - a + 1);
			if (m->nShowPos >= 0) szText += QString::asprintf("  PLAY %d%s", m->nShowPos, m->bMirrorRun ? " (mirrored)" : "");
			if (bMacrosDirty) szText += QStringLiteral("  *");
		}
		if (nKeyCapture) {
			if (nCaptureState == 4 && nCaptureCount >= 10) {
				szText = QStringLiteral("Waiting for %1 to be released...").arg(QString::fromUtf8(InputCodeDesc(InputFind(4))));
			} else if (nCaptureState == 16 && nCaptureCode > 0) {
				szText = QStringLiteral("%1 - release to assign").arg(QString::fromUtf8(InputCodeDesc(nCaptureCode)));
			} else {
				szText = QStringLiteral("Press a key, pad or mouse button (Esc cancels)...");
			}
		}

		if (szText != szLastStatus || szText != szStatusText) {
			szLastStatus = szText;
			SetStatus(szText);
		}
	}

	void Update()
	{
		if (nKeyCapture) CaptureUpdate();
		if (pMacroDlg != this) return;

		InpMacro* m = EdMacro();
		bool bRedraw = false;

		if (m) {
			INT32 nPos = bRecording ? m->nFrames : m->nShowPos;
			if (nPos != nLastShowPos) {
				nLastShowPos = nPos;
				bRedraw = true;
				if (bFollow && nPos >= 0 && nDrag == 0) {
					INT32 nVis = pGridWidget->VisFrames();
					if (nPos < nScrollX || nPos >= nScrollX + nVis - 2) {
						nScrollX = nPos - nVis / 4;
						if (bRecording) nScrollX = nPos - nVis + 4;
						pGridWidget->UpdateScroll();
					}
				} else if (bRecording) {
					pGridWidget->UpdateScroll();
				}
			}

			UINT32 nLive = 0;
			for (UINT32 t = 0; t < m->tracks.size() && t < 32; t++) {
				if (InpRead(m->tracks[t].nInput)) nLive |= 1 << t;
			}
			if (bRecording) {
				UINT32 nActive = 0;
				for (UINT32 t = 0; t < RecActive.size(); t++) nActive += RecActive[t];
				nLive ^= nActive << 24;
			}
			if (nLive != nLastLive) {
				nLastLive = nLive;
				bRedraw = true;
			}
		}

		if (bRedraw) pGridWidget->viewport()->update();

		Status();
	}

	void Shutdown()
	{
		if (pMacroDlg == this) {
			pMacroDlg = NULL;
			pGrid = NULL;
		}
		nKeyCapture = 0;
		qApp->removeEventFilter(&KeyFilter);
		QtInputReleaseAll();
		GameInpCheckMouse();
	}

	void CloseAndSave()
	{
		if (bClosing) return;
		bClosing = true;
		if (bRecording) MacroRecStop(true, bTrimAfterRec);
		if (bMacrosDirty) MacroSave();
		Shutdown();
		hide();
		deleteLater();
	}

protected:
	void closeEvent(QCloseEvent* pEvent) override
	{
		CloseAndSave();
		pEvent->accept();
	}

	void reject() override
	{
		CloseAndSave();
	}

	void resizeEvent(QResizeEvent* pEvent) override
	{
		QDialog::resizeEvent(pEvent);
		SetStatus(szStatusText);
	}
};

bool MacroKeyFilter::eventFilter(QObject* pObj, QEvent* pEvent)
{
	if (pMacroDlg == NULL) {
		return false;
	}

	const QEvent::Type nType = pEvent->type();

	if (QWindow* pWin = qobject_cast<QWindow*>(pObj)) {
		if (pWin != pMacroDlg->windowHandle()) {
			return false;
		}
		if (nType == QEvent::KeyPress || nType == QEvent::KeyRelease) {
			QKeyEvent* pKey = static_cast<QKeyEvent*>(pEvent);
			if (!pKey->isAutoRepeat()) {
				QtInputKeyEvent(pKey->nativeScanCode(), nType == QEvent::KeyPress);
			}
			return nKeyCapture != 0;
		}
		if (nKeyCapture && (nType == QEvent::MouseButtonPress || nType == QEvent::MouseButtonRelease || nType == QEvent::MouseButtonDblClick)) {
			INT32 nButton = -1;
			switch (static_cast<QMouseEvent*>(pEvent)->button()) {
				case Qt::LeftButton:	nButton = 0; break;
				case Qt::RightButton:	nButton = 1; break;
				case Qt::MiddleButton:	nButton = 2; break;
				case Qt::BackButton:	nButton = 3; break;
				case Qt::ForwardButton:	nButton = 4; break;
				default: break;
			}
			QtInputMouseButton(nButton, nType != QEvent::MouseButtonRelease);
			return true;
		}
		return false;
	}

	if (nKeyCapture && nType == QEvent::ShortcutOverride) {
		QWidget* pWidget = qobject_cast<QWidget*>(pObj);
		if (pWidget && pWidget->window() == pMacroDlg) {
			pEvent->accept();
			return true;
		}
	}
	return false;
}

}

static void EdRefresh()
{
	if (pMacroDlg) pMacroDlg->Refresh();
}

static void EdEnable()
{
	if (pMacroDlg) pMacroDlg->EnableControls();
}

static void EdGridScrollUpdate()
{
	if (pGrid) pGrid->UpdateScroll();
}

static void EdGridRedraw()
{
	if (pGrid) pGrid->viewport()->update();
}

static INT32 EdVisFrames()
{
	return pGrid ? pGrid->VisFrames() : 1;
}

void MacroRecDlgUpdate()
{
	if (pMacroDlg) pMacroDlg->Update();
}

bool MacroRecIsOpen()
{
	return pMacroDlg != NULL;
}

static void MacroRecDlgDestroy()
{
	if (MacroDialog* p = pMacroDlg) {
		p->bClosing = true;
		p->Shutdown();
		p->hide();
		p->deleteLater();
	}
}

INT32 MacroRecDlgCreate()
{
	if (bDrvOkay == 0 || !bMacroOkay) return 1;

	if (pMacroDlg) {
		pMacroDlg->raise();
		pMacroDlg->activateWindow();
		return 0;
	}

	nKeyCapture = 0;
	nLastShowPos = -2;
	nLastLive = 0xFFFFFFFF;
	szLastStatus.clear();
	if (nCur < 0 && !Macros.empty()) nCur = 0;

	pMacroDlg = new MacroDialog();
	ScrnPrepareDialog(pMacroDlg);
	if (pMacroDlg->windowHandle() && ScrnGetWindow()) {
		pMacroDlg->windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
	qApp->installEventFilter(&KeyFilter);
	EdRefresh();
	pMacroDlg->show();
	pMacroDlg->activateWindow();

	InputSetCooperativeLevel(false, false);

	return 0;
}
