// FBNeo input macro recorder / player / editor                      - dink '26
//
// Macros are stored in config/macros/<game>.ini

#include <vector>
#include "burner.h"
#include "cdlist.h"

#define MACRO_MAX_FRAMES		(60 * 60 * 10)		// 10 minutes @ 60fps
#define MACRO_UNDO_LEVELS		64

// trigger modes
enum {
	TRIG_ONCE = 0,			// play once
	TRIG_HOLD_REPEAT,		// hold: play and loop while held
	TRIG_HOLD_ONCE,			// hold: play once, release stops early
	TRIG_TOGGLE_LOOP,		// toggle looping on/off
	TRIG_COUNT
};

static const TCHAR* szTriggerName[TRIG_COUNT] = {
	_T("Press: play once"), _T("Hold: repeat while held"), _T("Hold: play once, release stops"), _T("Press: toggle loop")
};
static const char* szTriggerKey[TRIG_COUNT] = { "once", "hold", "holdonce", "toggle" };

struct MacroTrack {
	INT32 nInput;					// BurnInputInfo index
	std::vector<UINT16> v;			// value per frame
};

struct InpMacro {
	TCHAR szName[64];
	INT32 nHotkey;					// PC input code (0 = none)
	INT32 nMirrorKey;				// PC input code, plays with Left/Right swapped (0 = none)
	INT32 nTrigger;
	INT32 nPlayer;					// 0 = as recorded, 1-10 = remap "Px ..." inputs to this player
	INT32 bMerge;					// 1 = OR with the live input instead of overriding it
	INT32 nFrames;
	std::vector<MacroTrack> tracks;

	// run-time
	INT32 nPos;						// next frame to play, -1 = stopped
	INT32 nShowPos;					// frame played last (for the editor), -1 = none
	INT32 bMirrorRun;
	INT32 bLoopRun;
	INT32 bManual;					// started from the editor (ignores hold / release)
	INT32 bPrevKey, bPrevMirror;
	INT32 bWaitRelease;				// key(s) just assigned: ignore until released
};

struct MacroInp {
	char szName[64];
	UINT8 nType;
	union {
		UINT8* pVal;
		UINT16* pShortVal;
	};
	bool bValid;					// may be used in a macro
	bool bAutoRec;					// picked up by recording automatically
	INT32 nMirror;					// Left <-> Right counterpart (or itself)
	INT32 nPlayer;					// 1-10 for "Px ..." inputs, else 0
};

static std::vector<InpMacro> Macros;
static std::vector<MacroInp> Inp;
static bool bMacrosDirty = false;
static bool bMacroOkay = false;

// recording
static bool bRecording = false;
static InpMacro RecMacro;					// one track per valid input
static std::vector<char> RecActive;			// track had activity so far
static INT32 nRecTarget = -1;				// macro that receives the recording

// editor
HWND hMacroRecDlg = NULL;
static HWND hGrid = NULL;
static INT32 nCur = -1;						// macro shown in the editor

static bool IsAnalog(INT32 nType) { return (nType & BIT_GROUP_ANALOG) != 0; }

// Input table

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
	if (_stricmp(s + ls - le, e)) return false;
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

	// Left <-> Right pairs ("P1 Left" / "P1 Right", same prefix and type)
	for (INT32 i = 0; i < (INT32)Inp.size(); i++) {
		INT32 nPre;
		if (!Inp[i].bValid) continue;
		if (EndsWithNoCase(Inp[i].szName, "Left", &nPre)) {
			char szOther[80];
			sprintf(szOther, "%.*sRight", nPre, Inp[i].szName);
			for (INT32 j = 0; j < (INT32)Inp.size(); j++) {
				if (Inp[j].bValid && _stricmp(Inp[j].szName, szOther) == 0 && IsAnalog(Inp[j].nType) == IsAnalog(Inp[i].nType)) {
					Inp[i].nMirror = j;
					Inp[j].nMirror = i;
					break;
				}
			}
		}
	}
}

// "P1 Button 1" -> "P2 Button 1" (or the input itself, if there is no such input)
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

// Macro helpers

static void MacroDefaults(InpMacro* m)
{
	memset(m->szName, 0, sizeof(m->szName));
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
	// a new analog track starts at the input's current value (centre for most sticks)
	tr.v.assign(m->nFrames, IsAnalog(Inp[nInput].nType) ? InpRead(nInput) : 0);
	m->tracks.push_back(tr);
	return m->tracks.size() - 1;
}

// does frame f hold any input? analog tracks compare with their value at frame nRef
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

// insert nCount frames at nAt, copied from frame nCopyFrom (or blank if -1)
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
			// blank analog frames hold the neighbouring value (no jump to 0)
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
	if (f >= m->nFrames) return 0;		// nothing but idle - leave it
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

// Undo / redo (editor)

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

// File

static void MacroFileName(TCHAR* szName)
{
	_stprintf(szName, _T("config/macros/%s.ini"), IsCDGame() ? CDInfo_GamePrefix() : BurnDrvGetText(DRV_NAME));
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
	TCHAR szFile[MAX_PATH];
	MacroFileName(szFile);

	FILE* h = _tfopen(szFile, _T("rt"));
	if (h == NULL) return 1;

	static char szLine[8192];
	char szTok[256];
	InpMacro m;
	bool bIn = false;
	std::vector<INT32> TrackMap;			// file column -> track (-1 = unknown input, skipped)

	while (fgets(szLine, sizeof(szLine), h)) {
		char* p = szLine;
		if (NextToken(&p, szTok, sizeof(szTok)) == NULL) continue;
		if (szTok[0] == '/' && szTok[1] == '/') continue;

		if (strcmp(szTok, "macro") == 0) {
			MacroDefaults(&m);
			TrackMap.clear();
			if (NextToken(&p, szTok, sizeof(szTok))) {
				MultiByteToWideChar(CP_UTF8, 0, szTok, -1, m.szName, 63);
			}
			bIn = true;
			continue;
		}
		if (!bIn) continue;

		if (strcmp(szTok, "end") == 0) {
			// all tracks are the same length (frames lines may have been missing)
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
				bprintf(0, _T("Macros: input \"%S\" not found, track ignored.\n"), szTok);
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

	TCHAR szFile[MAX_PATH];
	MacroFileName(szFile);

	if (Macros.empty()) {
		// nothing to keep - remove an old file
		if (bMacrosDirty) _tremove(szFile);
		bMacrosDirty = false;
		return 0;
	}

	CreateDirectory(_T("config"), NULL);
	CreateDirectory(_T("config/macros"), NULL);

	FILE* h = _tfopen(szFile, _T("wt"));
	if (h == NULL) return 1;

	fprintf(h, "// FinalBurn Neo input macros for %s\n", BurnDrvGetTextA(DRV_NAME));
	fprintf(h, "// \"frame\" lists one value per track, \"*N\" repeats the frame N times\n\n");
	fprintf(h, "version 1\n\n");

	for (UINT32 n = 0; n < Macros.size(); n++) {
		InpMacro& m = Macros[n];
		char szName[200];
		WideCharToMultiByte(CP_UTF8, 0, m.szName, -1, szName, sizeof(szName), NULL, NULL);
		for (char* c = szName; *c; c++) if (*c == '"') *c = '\'';

		fprintf(h, "macro \"%s\"\n", szName);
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

// Playback

static void MacroPlayStop(InpMacro* m)
{
	if (m->nPos < 0) return;

	// inputs without a PC mapping are never refreshed by InputMake(): release them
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

// Recording

static void MacroRecStart()
{
	MacroDefaults(&RecMacro);
	RecActive.assign(Inp.size(), 0);
	for (UINT32 i = 0; i < Inp.size(); i++) {
		MacroTrack tr;
		tr.nInput = i;
		RecMacro.tracks.push_back(tr);		// keep the 1:1 input <-> track mapping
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

// Engine entry points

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

void MacroRecDlgDestroy();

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

// called once per emulated frame, after InputMake(true)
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
				if (!bKey && !bMir && m.nPos >= 0 && !m.bManual) MacroPlayStop(&m);		// released
				break;
			case TRIG_HOLD_ONCE:
				if (bEdge || bMirEdge) MacroPlayStart(&m, 0, bMirEdge && !bEdge, false);
				if (!bKey && !bMir && m.nPos >= 0 && !m.bManual) MacroPlayStop(&m);		// released early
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

// Editor

static INT32 nCellW = 12;					// pixels per frame
static const INT32 nRowH = 18;
static const INT32 nRulerH = 18;
static INT32 nLabelW = 140;
static INT32 nScrollX = 0;					// first visible frame
static INT32 nScrollY = 0;					// first visible row
static INT32 nCursor = 0;					// cursor frame
static INT32 nCurRow = 0;
static INT32 nSelA = -1, nSelB = -1;		// selected frame range (inclusive, unordered)
static bool bFollow = true;
static bool bTrimAfterRec = true;
static bool bPreviewLoop = false;
static UINT16 nAnalogPaint = 0xFFFF;

static INT32 nKeyCapture = 0;				// 0 = no, 1 = hotkey, 2 = mirror key
static INT32 nCaptureState = 0;
static INT32 nCaptureCode = -1;
static INT32 nCaptureStuck = -1;			// control held when capture started: ignored
static INT32 nCaptureCount = 0;

static std::vector<MacroTrack> ClipTracks;	// copied frames
static INT32 nClipFrames = 0;

// drag state
static INT32 nDrag = 0;						// 1 = ruler select, 2 = paint, 3 = erase
static INT32 nDragRow = -1, nDragLast = -1;
static UINT16 nDragVal = 0;

static INT32 nLastShowPos = -2;
static UINT32 nLastLive = 0xFFFFFFFF;
static TCHAR szLastStatus[256];

static InpMacro* EdMacro()
{
	if (bRecording) return &RecMacro;
	if (nCur < 0 || nCur >= (INT32)Macros.size()) return NULL;
	return &Macros[nCur];
}

// rows shown in the grid -> track index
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

static void EdKeyText(INT32 nCode, INT32 nId)
{
	TCHAR szText[256];
	if (nCode == 0) {
		_tcscpy(szText, _T("(none)"));
	} else {
		_stprintf(szText, _T("%s"), InputCodeDesc(nCode));
		// warn when the same control also drives a game input
		for (UINT32 i = 0; i < nGameInpCount; i++) {
			if (GameInp[i].nInput == GIT_SWITCH && GameInp[i].Input.Switch.nCode == nCode) {
				struct BurnInputInfo bii;
				if (BurnDrvGetInputInfo(&bii, i) == 0 && bii.szName) {
					TCHAR szAlso[96];
					_stprintf(szAlso, _T("  (also %hs!)"), bii.szName);
					_tcscat(szText, szAlso);
				}
				break;
			}
		}
	}
	SetDlgItemText(hMacroRecDlg, nId, szText);
}

static void EdMacroListFill()
{
	HWND hList = GetDlgItem(hMacroRecDlg, IDC_MACRO_LIST);
	SendMessage(hList, CB_RESETCONTENT, 0, 0);
	for (UINT32 n = 0; n < Macros.size(); n++) {
		TCHAR szText[200];
		if (Macros[n].nHotkey) {
			_stprintf(szText, _T("%s  [%s]"), Macros[n].szName, InputCodeDesc(Macros[n].nHotkey));
		} else {
			_stprintf(szText, _T("%s"), Macros[n].szName);
		}
		SendMessage(hList, CB_ADDSTRING, 0, (LPARAM)szText);
	}
	SendMessage(hList, CB_SETCURSEL, nCur, 0);
}

static void EdGridScrollUpdate();

static void EdEnable()
{
	bool bHave = (nCur >= 0 && nCur < (INT32)Macros.size());
	bool bEdit = bHave && !bRecording;
	static const INT32 nIds[] = {
		IDC_MACRO_DUP, IDC_MACRO_DEL, IDC_MACRO_NAME, IDC_MACRO_KEYSET, IDC_MACRO_KEYCLR, IDC_MACRO_MKEYSET, IDC_MACRO_MKEYCLR,
		IDC_MACRO_TRIGGER, IDC_MACRO_PLAYER, IDC_MACRO_MERGE, IDC_MACRO_PLAY, IDC_MACRO_PLAYCUR, IDC_MACRO_INS, IDC_MACRO_INSN,
		IDC_MACRO_DELSEL, IDC_MACRO_DUPSEL, IDC_MACRO_CLRSEL, IDC_MACRO_TRIMSTART, IDC_MACRO_TRIMEND, IDC_MACRO_ADDINP,
		IDC_MACRO_ADDTRK, IDC_MACRO_DELTRK, 0
	};
	for (INT32 i = 0; nIds[i]; i++) EnableWindow(GetDlgItem(hMacroRecDlg, nIds[i]), bEdit);
	EnableWindow(GetDlgItem(hMacroRecDlg, IDC_MACRO_LIST), !bRecording);
	EnableWindow(GetDlgItem(hMacroRecDlg, IDC_MACRO_NEW), !bRecording);
	EnableWindow(GetDlgItem(hMacroRecDlg, IDC_MACRO_UNDO), !bRecording && !UndoStack.empty());
	EnableWindow(GetDlgItem(hMacroRecDlg, IDC_MACRO_REDO), !bRecording && !RedoStack.empty());
	EnableWindow(GetDlgItem(hMacroRecDlg, IDC_MACRO_REC), bDrvOkay && !kNetGame && nReplayStatus != 2);
	SetDlgItemText(hMacroRecDlg, IDC_MACRO_REC, bRecording ? _T("Stop rec.") : _T("Record"));
}

// refresh every control from the current macro
static void EdRefresh()
{
	if (hMacroRecDlg == NULL) return;

	EdMacroListFill();

	InpMacro* m = (nCur >= 0 && nCur < (INT32)Macros.size()) ? &Macros[nCur] : NULL;
	SetDlgItemText(hMacroRecDlg, IDC_MACRO_NAME, m ? m->szName : _T(""));
	EdKeyText(m ? m->nHotkey : 0, IDC_MACRO_KEY);
	EdKeyText(m ? m->nMirrorKey : 0, IDC_MACRO_MKEY);
	SendDlgItemMessage(hMacroRecDlg, IDC_MACRO_TRIGGER, CB_SETCURSEL, m ? m->nTrigger : 0, 0);
	SendDlgItemMessage(hMacroRecDlg, IDC_MACRO_PLAYER, CB_SETCURSEL, m ? m->nPlayer : 0, 0);
	CheckDlgButton(hMacroRecDlg, IDC_MACRO_MERGE, (m && m->bMerge) ? BST_CHECKED : BST_UNCHECKED);

	InpMacro* e = EdMacro();
	if (e) {
		if (nCursor > e->nFrames) nCursor = e->nFrames;
		INT32 nRows = bRecording ? 0 : e->tracks.size();
		if (!bRecording && nCurRow >= nRows) nCurRow = nRows ? nRows - 1 : 0;
	}
	if (e && nSelA >= 0 && (nSelA >= e->nFrames || nSelB >= e->nFrames)) nSelA = nSelB = -1;

	EdEnable();
	EdGridScrollUpdate();
	if (hGrid) InvalidateRect(hGrid, NULL, FALSE);
	szLastStatus[0] = 0;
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

static void EdNewMacro(const TCHAR* szBaseName)
{
	InpMacro m;
	MacroDefaults(&m);
	_stprintf(m.szName, _T("%s %d"), szBaseName, (INT32)Macros.size() + 1);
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
			bKeep[Inp[t].nMirror] = 1;		// keep both directions, so mirrored playback overrides both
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
		_stprintf(m.szName, _T("Macro %d"), (INT32)Macros.size() + 1);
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

	INT32 nCut = 0;
	if (bTrim) {
		nCut += MacroTrimStart(&m);
		nCut += MacroTrimEnd(&m);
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

// start / stop recording (editor button and the emulator hotkey)
void MacroRecToggleRecord()
{
	if (!bMacroOkay || !bDrvOkay) return;

	if (bRecording) {
		MacroRecStop(true, bTrimAfterRec);
	} else {
		if (kNetGame || nReplayStatus == 2) return;
		MacroPlayStopAll();
		nRecTarget = (hMacroRecDlg && nCur >= 0) ? nCur : -1;	// without the editor: always a new macro
		MacroRecStart();
		nScrollX = 0;
		EdRefresh();
	}
	if (hMacroRecDlg) EdEnable();
}

// grid

static void EdGridClient(INT32* pnW, INT32* pnH)
{
	RECT rc;
	GetClientRect(hGrid, &rc);
	*pnW = rc.right;
	*pnH = rc.bottom;
}

static INT32 EdVisFrames()
{
	INT32 w, h;
	EdGridClient(&w, &h);
	INT32 n = (w - nLabelW) / nCellW;
	return n > 1 ? n : 1;
}

static INT32 EdVisRows()
{
	INT32 w, h;
	EdGridClient(&w, &h);
	INT32 n = (h - nRulerH) / nRowH;
	return n > 1 ? n : 1;
}

static void EdGridScrollUpdate()
{
	if (hGrid == NULL) return;
	InpMacro* m = EdMacro();
	std::vector<INT32> rows;
	EdRows(rows);

	INT32 nFrames = m ? m->nFrames : 0;
	SCROLLINFO si;
	memset(&si, 0, sizeof(si));
	si.cbSize = sizeof(si);
	si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;

	si.nMin = 0;
	si.nMax = nFrames + 30;
	si.nPage = EdVisFrames();
	if (nScrollX > si.nMax - (INT32)si.nPage + 1) nScrollX = si.nMax - si.nPage + 1;
	if (nScrollX < 0) nScrollX = 0;
	si.nPos = nScrollX;
	SetScrollInfo(hGrid, SB_HORZ, &si, TRUE);

	si.nMax = rows.size() ? rows.size() - 1 : 0;
	si.nPage = EdVisRows();
	if (nScrollY > si.nMax - (INT32)si.nPage + 1) nScrollY = si.nMax - si.nPage + 1;
	if (nScrollY < 0) nScrollY = 0;
	si.nPos = nScrollY;
	SetScrollInfo(hGrid, SB_VERT, &si, TRUE);
}

static void EdEnsureVisible(INT32 f)
{
	INT32 nVis = EdVisFrames();
	if (f < nScrollX) nScrollX = f;
	else if (f >= nScrollX + nVis) nScrollX = f - nVis + 1;
	EdGridScrollUpdate();
}

static void EdGridPaint(HDC hdcWin)
{
	INT32 w, h;
	EdGridClient(&w, &h);
	if (w <= 0 || h <= 0) return;

	HDC hdc = CreateCompatibleDC(hdcWin);
	HBITMAP hbm = CreateCompatibleBitmap(hdcWin, w, h);
	HGDIOBJ hOldBm = SelectObject(hdc, hbm);
	HGDIOBJ hOldFont = SelectObject(hdc, (HFONT)SendMessage(hMacroRecDlg, WM_GETFONT, 0, 0));
	SetBkMode(hdc, TRANSPARENT);

	RECT rc = { 0, 0, w, h };
	HBRUSH hbWhite = CreateSolidBrush(RGB(0xff, 0xff, 0xff));
	FillRect(hdc, &rc, hbWhite);

	InpMacro* m = EdMacro();
	std::vector<INT32> rows;
	EdRows(rows);

	HBRUSH hbOn      = CreateSolidBrush(bRecording ? RGB(0xd0, 0x30, 0x30) : RGB(0x30, 0x60, 0xd0));
	HBRUSH hbOnPlay  = CreateSolidBrush(RGB(0x10, 0xa0, 0x30));
	HBRUSH hbPast    = CreateSolidBrush(RGB(0xe4, 0xe4, 0xe4));
	HBRUSH hbSel     = CreateSolidBrush(RGB(0xff, 0xf0, 0xa0));
	HBRUSH hbPlay    = CreateSolidBrush(RGB(0xb8, 0xf0, 0xb8));
	HBRUSH hbLabel   = CreateSolidBrush(RGB(0xf0, 0xf0, 0xf0));
	HBRUSH hbLabelSel= CreateSolidBrush(RGB(0xcc, 0xdd, 0xff));
	HBRUSH hbLive    = CreateSolidBrush(RGB(0x60, 0xe0, 0x60));
	HBRUSH hbRuler   = CreateSolidBrush(RGB(0xe8, 0xe8, 0xf0));
	HPEN hpGrid  = CreatePen(PS_SOLID, 1, RGB(0xe0, 0xe0, 0xe0));
	HPEN hpTen   = CreatePen(PS_SOLID, 1, RGB(0xa8, 0xa8, 0xa8));
	HPEN hpSec   = CreatePen(PS_SOLID, 1, RGB(0x50, 0x50, 0x50));
	HPEN hpCur   = CreatePen(PS_SOLID, 2, RGB(0xe0, 0x00, 0x00));
	HGDIOBJ hOldPen = SelectObject(hdc, hpGrid);

	INT32 nFrames = m ? m->nFrames : 0;
	INT32 nVisF = EdVisFrames() + 1;
	INT32 nSA, nSB;
	EdSelRange(&nSA, &nSB);
	INT32 nShow = (m && !bRecording) ? m->nShowPos : -1;

	// column backgrounds
	for (INT32 c = 0; c < nVisF; c++) {
		INT32 f = nScrollX + c;
		RECT rcc = { nLabelW + c * nCellW, nRulerH, nLabelW + (c + 1) * nCellW, h };
		if (f >= nFrames) FillRect(hdc, &rcc, hbPast);
		else if (f == nShow) FillRect(hdc, &rcc, hbPlay);
		else if (nSA >= 0 && f >= nSA && f <= nSB) FillRect(hdc, &rcc, hbSel);
	}

	// cells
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
				HBRUSH hb = (f == nShow) ? hbOnPlay : hbOn;
				if (!bAn) {
					if (v) {
						RECT rcv = { x + 1, y + 3, x + nCellW, y + nRowH - 2 };
						FillRect(hdc, &rcv, hb);
					}
				} else {
					INT32 nH = nRowH - 5;
					RECT rcv;
					if (bRel) {
						INT32 s = (INT16)v;
						INT32 nMid = y + 2 + nH / 2;
						INT32 d = s * (nH / 2) / 32768;
						if (d == 0 && s) d = (s > 0) ? 1 : -1;
						rcv.left = x + 1; rcv.right = x + nCellW;
						rcv.top = (d > 0) ? nMid - d : nMid;
						rcv.bottom = (d > 0) ? nMid : nMid - d;
					} else {
						INT32 d = (INT32)v * nH / 65535;
						rcv.left = x + 1; rcv.right = x + nCellW;
						rcv.top = y + 2 + nH - d; rcv.bottom = y + 2 + nH;
					}
					if (rcv.bottom > rcv.top) FillRect(hdc, &rcv, hb);
				}
			}
			// row separator
			SelectObject(hdc, hpGrid);
			MoveToEx(hdc, nLabelW, y + nRowH - 1, NULL);
			LineTo(hdc, w, y + nRowH - 1);
		}
	}

	// vertical lines: every frame (if wide enough), every 10 frames, every second
	for (INT32 c = 0; c <= nVisF; c++) {
		INT32 f = nScrollX + c;
		INT32 x = nLabelW + c * nCellW;
		if (f % 60 == 0) SelectObject(hdc, hpSec);
		else if (f % 10 == 0) SelectObject(hdc, hpTen);
		else if (nCellW >= 6) SelectObject(hdc, hpGrid);
		else continue;
		MoveToEx(hdc, x, nRulerH, NULL);
		LineTo(hdc, x, h);
	}

	// ruler
	RECT rcr = { nLabelW, 0, w, nRulerH };
	FillRect(hdc, &rcr, hbRuler);
	INT32 nStep = 10;
	while (nStep * nCellW < 34) nStep = (nStep == 10) ? 30 : (nStep == 30) ? 60 : nStep * 2;
	SetTextColor(hdc, RGB(0x20, 0x20, 0x20));
	for (INT32 c = 0; c < nVisF; c++) {
		INT32 f = nScrollX + c;
		INT32 x = nLabelW + c * nCellW;
		if (nSA >= 0 && f >= nSA && f <= nSB) {
			RECT rcs = { x, nRulerH - 5, x + nCellW, nRulerH };
			FillRect(hdc, &rcs, hbOn);
		}
		if (f % nStep == 0) {
			TCHAR szNum[16];
			_stprintf(szNum, _T("%d"), f);
			SelectObject(hdc, hpSec);
			MoveToEx(hdc, x, nRulerH - 6, NULL);
			LineTo(hdc, x, nRulerH);
			TextOut(hdc, x + 2, 1, szNum, _tcslen(szNum));
		}
	}
	if (nShow >= nScrollX && nShow < nScrollX + nVisF) {
		INT32 x = nLabelW + (nShow - nScrollX) * nCellW + nCellW / 2;
		POINT pt[3] = { { x - 5, nRulerH - 9 }, { x + 5, nRulerH - 9 }, { x, nRulerH - 1 } };
		HGDIOBJ hob = SelectObject(hdc, hbOnPlay);
		SelectObject(hdc, GetStockObject(NULL_PEN));
		Polygon(hdc, pt, 3);
		SelectObject(hdc, hob);
	}

	// cursor
	if (!bRecording && nCursor >= nScrollX && nCursor <= nScrollX + nVisF) {
		INT32 x = nLabelW + (nCursor - nScrollX) * nCellW;
		SelectObject(hdc, hpCur);
		MoveToEx(hdc, x, 0, NULL);
		LineTo(hdc, x, h);
	}

	// labels (with live game input)
	RECT rcl = { 0, 0, nLabelW, h };
	FillRect(hdc, &rcl, hbLabel);
	SetTextColor(hdc, RGB(0, 0, 0));
	{
		TCHAR szHead[64];
		if (bRecording) _stprintf(szHead, _T("REC  %d frames"), m ? m->nFrames : 0);
		else _stprintf(szHead, _T("Track / frame"));
		RECT rch = { 4, 0, nLabelW - 2, nRulerH };
		SetTextColor(hdc, bRecording ? RGB(0xd0, 0, 0) : RGB(0x40, 0x40, 0x40));
		DrawText(hdc, szHead, -1, &rch, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
		SetTextColor(hdc, RGB(0, 0, 0));
	}
	if (m) {
		for (INT32 r = 0; r + nScrollY < (INT32)rows.size(); r++) {
			INT32 y = nRulerH + r * nRowH;
			if (y > h) break;
			INT32 t = rows[r + nScrollY];
			INT32 i = m->tracks[t].nInput;
			RECT rcrow = { 0, y, nLabelW, y + nRowH };
			if (!bRecording && r + nScrollY == nCurRow) FillRect(hdc, &rcrow, hbLabelSel);

			// live indicator
			UINT16 nLive = InpRead(i);
			bool bLiveOn = IsAnalog(Inp[i].nType) ? false : (nLive != 0);
			RECT rcd = { 3, y + 4, 13, y + nRowH - 4 };
			FillRect(hdc, &rcd, bLiveOn ? hbLive : hbWhite);
			FrameRect(hdc, &rcd, (HBRUSH)GetStockObject(GRAY_BRUSH));

			char szLbl[96];
			if (IsAnalog(Inp[i].nType)) sprintf(szLbl, "%s  %04X", Inp[i].szName, nLive);
			else sprintf(szLbl, "%s", Inp[i].szName);
			RECT rct = { 17, y, nLabelW - 2, y + nRowH };
			DrawTextA(hdc, szLbl, -1, &rct, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);

			SelectObject(hdc, hpGrid);
			MoveToEx(hdc, 0, y + nRowH - 1, NULL);
			LineTo(hdc, nLabelW, y + nRowH - 1);
		}
		if (rows.empty()) {
			RECT rct = { nLabelW + 8, nRulerH + 8, w - 8, h - 8 };
			SetTextColor(hdc, RGB(0x60, 0x60, 0x60));
			DrawText(hdc, bRecording ? _T("Recording - play the game, the inputs you use appear here.")
									 : _T("Empty macro - press Record and play, or add a track and some frames."),
					 -1, &rct, DT_WORDBREAK);
		}
	} else {
		RECT rct = { nLabelW + 8, nRulerH + 8, w - 8, h - 8 };
		SetTextColor(hdc, RGB(0x60, 0x60, 0x60));
		DrawText(hdc, _T("No macro - press New or Record."), -1, &rct, DT_WORDBREAK);
	}
	SelectObject(hdc, hpTen);
	MoveToEx(hdc, nLabelW - 1, 0, NULL);
	LineTo(hdc, nLabelW - 1, h);
	MoveToEx(hdc, 0, nRulerH - 1, NULL);
	LineTo(hdc, w, nRulerH - 1);

	BitBlt(hdcWin, 0, 0, w, h, hdc, 0, 0, SRCCOPY);

	SelectObject(hdc, hOldPen);
	SelectObject(hdc, hOldFont);
	SelectObject(hdc, hOldBm);
	DeleteObject(hbm);
	DeleteDC(hdc);

	DeleteObject(hbWhite); DeleteObject(hbOn); DeleteObject(hbOnPlay); DeleteObject(hbPast); DeleteObject(hbSel);
	DeleteObject(hbPlay); DeleteObject(hbLabel); DeleteObject(hbLabelSel); DeleteObject(hbLive); DeleteObject(hbRuler);
	DeleteObject(hpGrid); DeleteObject(hpTen); DeleteObject(hpSec); DeleteObject(hpCur);
}

static INT32 EdHitFrame(INT32 x)
{
	if (x < nLabelW) return -1;
	return nScrollX + (x - nLabelW) / nCellW;
}

static INT32 EdHitRow(INT32 y)
{
	if (y < nRulerH) return -1;
	return nScrollY + (y - nRulerH) / nRowH;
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
	InvalidateRect(hGrid, NULL, FALSE);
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
		// analog: hold the value from before the selection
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

static LRESULT CALLBACK GridProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	switch (Msg) {
		case WM_ERASEBKGND:
			return 1;

		case WM_PAINT: {
			PAINTSTRUCT ps;
			HDC hdc = BeginPaint(hWnd, &ps);
			EdGridPaint(hdc);
			EndPaint(hWnd, &ps);
			return 0;
		}

		case WM_SIZE:
			EdGridScrollUpdate();
			InvalidateRect(hWnd, NULL, FALSE);
			return 0;

		case WM_GETDLGCODE:
			return DLGC_WANTARROWS | DLGC_WANTCHARS;

		case WM_SETFOCUS:
		case WM_KILLFOCUS:
			InvalidateRect(hWnd, NULL, FALSE);
			return 0;

		case WM_HSCROLL:
		case WM_VSCROLL: {
			bool bH = (Msg == WM_HSCROLL);
			INT32* pPos = bH ? &nScrollX : &nScrollY;
			INT32 nPage = bH ? EdVisFrames() : EdVisRows();
			SCROLLINFO si;
			memset(&si, 0, sizeof(si));
			si.cbSize = sizeof(si);
			si.fMask = SIF_ALL;
			GetScrollInfo(hWnd, bH ? SB_HORZ : SB_VERT, &si);
			switch (LOWORD(wParam)) {
				case SB_LINELEFT:		*pPos -= bH ? 4 : 1; break;
				case SB_LINERIGHT:		*pPos += bH ? 4 : 1; break;
				case SB_PAGELEFT:		*pPos -= nPage; break;
				case SB_PAGERIGHT:		*pPos += nPage; break;
				case SB_THUMBTRACK:
				case SB_THUMBPOSITION:	*pPos = si.nTrackPos; break;
				case SB_LEFT:			*pPos = 0; break;
				case SB_RIGHT:			*pPos = si.nMax; break;
			}
			EdGridScrollUpdate();
			InvalidateRect(hWnd, NULL, FALSE);
			return 0;
		}

		case WM_MOUSEWHEEL: {
			INT32 nDelta = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
			if (LOWORD(wParam) & MK_CONTROL) {
				nCellW += nDelta * 2;
				if (nCellW < 3) nCellW = 3;
				if (nCellW > 32) nCellW = 32;
			} else if (LOWORD(wParam) & MK_SHIFT) {
				nScrollY -= nDelta;
			} else {
				nScrollX -= nDelta * 6;
			}
			EdGridScrollUpdate();
			InvalidateRect(hWnd, NULL, FALSE);
			return 0;
		}

		case WM_LBUTTONDOWN:
		case WM_RBUTTONDOWN:
		case WM_LBUTTONDBLCLK: {
			SetFocus(hWnd);
			INT32 x = (INT16)LOWORD(lParam), y = (INT16)HIWORD(lParam);
			INT32 f = EdHitFrame(x), r = EdHitRow(y);
			InpMacro* m = EdMacro();
			if (m == NULL || bRecording) return 0;
			std::vector<INT32> rows;
			EdRows(rows);

			if (y < nRulerH) {
				if (f < 0) return 0;
				if (Msg == WM_LBUTTONDBLCLK && f < m->nFrames) {
					// double-click the ruler: play from there
					MacroPlayStart(m, f, false, bPreviewLoop, true);
					return 0;
				}
				EdSetCursor(f, (wParam & MK_SHIFT) != 0);
				if (!(wParam & MK_SHIFT) && f < m->nFrames) { nSelA = nSelB = f; }
				nDrag = 1;
				SetCapture(hWnd);
				InvalidateRect(hWnd, NULL, FALSE);
				return 0;
			}

			if (r >= 0 && r < (INT32)rows.size()) {
				nCurRow = r;
				MacroTrack& tr = m->tracks[rows[r]];
				if (f >= 0 && f < m->nFrames) {
					bool bAn = IsAnalog(Inp[tr.nInput].nType);
					UndoPush();
					if (Msg == WM_RBUTTONDOWN) {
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
					SetCapture(hWnd);
				}
				EdEnable();
				InvalidateRect(hWnd, NULL, FALSE);
			}
			return 0;
		}

		case WM_MOUSEMOVE: {
			if (nDrag == 0) return 0;
			INT32 x = (INT16)LOWORD(lParam);
			INT32 f = EdHitFrame(x < nLabelW ? nLabelW : x);
			InpMacro* m = EdMacro();
			if (m == NULL) return 0;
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
			InvalidateRect(hWnd, NULL, FALSE);
			return 0;
		}

		case WM_LBUTTONUP:
		case WM_RBUTTONUP:
			if (nDrag) {
				nDrag = 0;
				ReleaseCapture();
				szLastStatus[0] = 0;
			}
			return 0;

		case WM_CAPTURECHANGED:
			nDrag = 0;
			return 0;

		case WM_KEYDOWN: {
			bool bCtrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
			bool bShift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
			InpMacro* m = EdMacro();
			if (m == NULL || bRecording) return 0;
			std::vector<INT32> rows;
			EdRows(rows);
			switch (wParam) {
				case VK_LEFT:	EdSetCursor(nCursor - (bCtrl ? 10 : 1), bShift); break;
				case VK_RIGHT:	EdSetCursor(nCursor + (bCtrl ? 10 : 1), bShift); break;
				case VK_HOME:	EdSetCursor(0, bShift); break;
				case VK_END:	EdSetCursor(m->nFrames, bShift); break;
				case VK_UP:		if (nCurRow > 0) nCurRow--; if (nCurRow < nScrollY) nScrollY = nCurRow; EdGridScrollUpdate(); break;
				case VK_DOWN:	if (nCurRow + 1 < (INT32)rows.size()) nCurRow++; if (nCurRow >= nScrollY + EdVisRows()) nScrollY = nCurRow - EdVisRows() + 1; EdGridScrollUpdate(); break;
				case VK_DELETE:	EdDeleteSel(); break;
				case VK_INSERT:	EdInsert(1, bShift); break;
				case VK_SPACE:
					if (nCurRow < (INT32)rows.size() && nCursor < m->nFrames) {
						MacroTrack& tr = m->tracks[rows[nCurRow]];
						UndoPush();
						if (IsAnalog(Inp[tr.nInput].nType)) tr.v[nCursor] = (tr.v[nCursor] == nAnalogPaint) ? 0 : nAnalogPaint;
						else tr.v[nCursor] = tr.v[nCursor] ? 0 : 1;
						EdSetCursor(nCursor + 1, false);
					}
					break;
				case 'C':		if (bCtrl) EdCopy(); break;
				case 'X':		if (bCtrl) { EdCopy(); EdDeleteSel(); } break;
				case 'V':		if (bCtrl) EdPaste(); break;
				case 'Z':		if (bCtrl) EdUndo(bShift); break;
				case 'Y':		if (bCtrl) EdUndo(true); break;
				case 'A':		if (bCtrl && m->nFrames) { nSelA = 0; nSelB = m->nFrames - 1; } break;
			}
			EdEnable();
			InvalidateRect(hWnd, NULL, FALSE);
			return 0;
		}
	}

	return DefWindowProc(hWnd, Msg, wParam, lParam);
}

static void GridRegister()
{
	static bool bDone = false;
	if (bDone) return;

	WNDCLASSEX wc;
	memset(&wc, 0, sizeof(wc));
	wc.cbSize = sizeof(wc);
	wc.style = CS_DBLCLKS;
	wc.lpfnWndProc = GridProc;
	wc.hInstance = hAppInst;
	wc.hCursor = LoadCursor(NULL, IDC_ARROW);
	wc.lpszClassName = _T("FBNeoMacroGrid");
	if (RegisterClassEx(&wc)) bDone = true;
}

// status / per-frame update

static void EdStatus()
{
	InpMacro* m = EdMacro();
	TCHAR szText[256];
	if (m == NULL) {
		_tcscpy(szText, _T(""));
	} else if (bRecording) {
		_stprintf(szText, _T("REC  %d frames (%.2fs)"), m->nFrames, m->nFrames / 60.0);
	} else {
		INT32 a, b;
		EdSelRange(&a, &b);
		INT32 n = _stprintf(szText, _T("%d frames (%.2fs)  cursor %d"), m->nFrames, m->nFrames / 60.0, nCursor);
		if (a >= 0) n += _stprintf(szText + n, _T("  sel %d-%d (%d)"), a, b, b - a + 1);
		if (m->nShowPos >= 0) n += _stprintf(szText + n, _T("  PLAY %d%s"), m->nShowPos, m->bMirrorRun ? _T(" (mirrored)") : _T(""));
		if (bMacrosDirty) n += _stprintf(szText + n, _T("  *"));
	}
	if (nKeyCapture) {
		if (nCaptureState == 4 && nCaptureCount >= 10) {
			_stprintf(szText, _T("Waiting for %s to be released..."), InputCodeDesc(InputFind(4)));
		} else if (nCaptureState == 16 && nCaptureCode > 0) {
			_stprintf(szText, _T("%s - release to assign"), InputCodeDesc(nCaptureCode));
		} else {
			_tcscpy(szText, _T("Press a key, pad or mouse button (Esc cancels)..."));
		}
	}

	if (_tcscmp(szText, szLastStatus)) {
		_tcscpy(szLastStatus, szText);
		SetDlgItemText(hMacroRecDlg, IDC_MACRO_STATUS, szText);
	}
}

static void EdCaptureStart(INT32 nWhich)
{
	nKeyCapture = nWhich;
	nCaptureState = 4;
	nCaptureCode = -1;
	nCaptureStuck = -1;
	nCaptureCount = 0;
	InputFind(2);
	szLastStatus[0] = 0;

	// keep focus off the Set button: Space / Enter there would click it (or Close) again
	SetFocus(GetDlgItem(hMacroRecDlg, nWhich == 1 ? IDC_MACRO_KEY : IDC_MACRO_MKEY));
}

static void EdCaptureCancel()
{
	nKeyCapture = 0;
	nCaptureState = 0;
	szLastStatus[0] = 0;
}

static void EdCaptureFinish(INT32 nCode)
{
	if (nCode <= 0) return;

	if (nCode == 0x01) {									// Escape: cancel
		EdCaptureCancel();
		return;
	}

	if (nCur >= 0 && nCur < (INT32)Macros.size()) {
		if (nKeyCapture == 1) Macros[nCur].nHotkey = nCode;
		else Macros[nCur].nMirrorKey = nCode;
		Macros[nCur].bWaitRelease = 1;					// don't fire on the press that assigned it
		bMacrosDirty = true;
	}
	nKeyCapture = 0;
	nCaptureState = 0;
	EdRefresh();
}

// Keyboard capture through window messages - doesn't depend on DirectInput having
// the keyboard while the editor has focus.  Called first thing for every message
// in the main loop; returns true when the message was used (swallowed).
bool MacroRecCaptureMessage(const MSG* pMsg)
{
	if (hMacroRecDlg == NULL || nKeyCapture == 0) return false;
	if (pMsg->message < WM_KEYFIRST || pMsg->message > WM_KEYLAST) return false;

	if ((pMsg->message == WM_KEYDOWN || pMsg->message == WM_SYSKEYDOWN) && (pMsg->lParam & 0x40000000) == 0) {
		INT32 nCode = (pMsg->lParam >> 16) & 0x7F;			// scan code == DIK code
		if (pMsg->lParam & 0x01000000) nCode |= 0x80;		// extended keys (arrows, right Ctrl, keypad Enter...)
		if (pMsg->wParam == VK_NUMLOCK) nCode = 0x45;		// DIK_NUMLOCK (arrives flagged extended)
		if (pMsg->wParam == VK_PAUSE) nCode = 0xC5;			// DIK_PAUSE
		if (nCode == 0) nCode = MapVirtualKey((UINT)pMsg->wParam, 0 /* MAPVK_VK_TO_VSC */) & 0x7F;
		EdCaptureFinish(nCode);
	}

	return true;												// eat all keyboard messages while capturing
}

// Pads / joysticks (and keyboard, as a backup) through InputFind(), like the input mapping dialog
static void EdCaptureUpdate()
{
	INT32 nFind = InputFind(nCaptureState);

	// anything a game input can be mapped to: keys, pad buttons / axes / hats, all mouse buttons
	// (the click on "Set..." is already released when the capture starts; mouse movement never counts)
	bool bMouseButton = (nFind & 0xC000) == 0x8000 && (nFind & 0xFF) >= 0x80;
	bool bPressed = (nFind >= 0 && nFind < 0x8000) || bMouseButton;

	if (nCaptureState == 4) {								// wait for everything to be released
		if (bPressed) {
			// something reads as held (a drifting axis, a stuck hat...): after a moment, ignore it
			if (++nCaptureCount >= 45) {
				nCaptureStuck = nFind;
				nCaptureState = 8;
				szLastStatus[0] = 0;
			}
			return;
		}
		nCaptureState = 8;
		szLastStatus[0] = 0;
		return;
	}

	if (nCaptureState == 8) {								// wait for a control
		if (!bPressed || nFind == nCaptureStuck) return;
		nCaptureCode = nFind;
		nCaptureState = 16;
		return;
	}

	if (nCaptureState == 16) {								// wait for release
		if (bPressed && nFind != nCaptureStuck) {
			nCaptureCode = nFind;
			return;
		}
		EdCaptureFinish(nCaptureCode);
	}
}

// called from GetInput() (every frame, also when paused)
void MacroRecDlgUpdate()
{
	if (hMacroRecDlg == NULL) return;

	if (nKeyCapture) EdCaptureUpdate();

	InpMacro* m = EdMacro();
	bool bRedraw = false;

	if (m) {
		INT32 nPos = bRecording ? m->nFrames : m->nShowPos;
		if (nPos != nLastShowPos) {
			nLastShowPos = nPos;
			bRedraw = true;
			if (bFollow && nPos >= 0 && nDrag == 0) {
				INT32 nVis = EdVisFrames();
				if (nPos < nScrollX || nPos >= nScrollX + nVis - 2) {
					nScrollX = nPos - nVis / 4;
					if (bRecording) nScrollX = nPos - nVis + 4;
					EdGridScrollUpdate();
				}
			} else if (bRecording) {
				EdGridScrollUpdate();
			}
		}

		// live input on the track labels
		UINT32 nLive = 0;
		for (UINT32 t = 0; t < m->tracks.size() && t < 32; t++) {
			if (InpRead(m->tracks[t].nInput)) nLive |= 1 << t;
		}
		if (bRecording) {
			UINT32 nActive = 0;
			for (UINT32 t = 0; t < RecActive.size(); t++) nActive += RecActive[t];
			nLive ^= nActive << 24;			// new track appeared: redraw
		}
		if (nLive != nLastLive) {
			nLastLive = nLive;
			bRedraw = true;
		}
	}

	if (bRedraw && hGrid) InvalidateRect(hGrid, NULL, FALSE);

	EdStatus();
}

// dialog

#define ANCHOR_MOVE_X	1
#define ANCHOR_MOVE_Y	2
#define ANCHOR_SIZE_W	4
#define ANCHOR_SIZE_H	8

struct EdAnchor { INT32 nId; INT32 nFlags; RECT rc; };
static EdAnchor Anchors[] = {
	{ IDC_MACRO_GRID,		ANCHOR_SIZE_W | ANCHOR_SIZE_H, { 0, 0, 0, 0 } },
	{ IDC_MACRO_HELP,		ANCHOR_MOVE_Y | ANCHOR_SIZE_W, { 0, 0, 0, 0 } },
	{ IDC_MACRO_SAVE,		ANCHOR_MOVE_X | ANCHOR_MOVE_Y, { 0, 0, 0, 0 } },
	{ IDCANCEL,				ANCHOR_MOVE_X | ANCHOR_MOVE_Y, { 0, 0, 0, 0 } },
	{ IDC_MACRO_STATUS,		ANCHOR_SIZE_W, { 0, 0, 0, 0 } },
	{ 0, 0, { 0, 0, 0, 0 } }
};
static SIZE szDlgInit;
static SIZE szDlgMinTrack;

static void EdAnchorInit(HWND hDlg)
{
	RECT rc;
	GetClientRect(hDlg, &rc);
	szDlgInit.cx = rc.right;
	szDlgInit.cy = rc.bottom;
	GetWindowRect(hDlg, &rc);
	szDlgMinTrack.cx = rc.right - rc.left;
	szDlgMinTrack.cy = (rc.bottom - rc.top) * 3 / 4;

	for (INT32 i = 0; Anchors[i].nId; i++) {
		HWND hCtl = GetDlgItem(hDlg, Anchors[i].nId);
		GetWindowRect(hCtl, &Anchors[i].rc);
		MapWindowPoints(NULL, hDlg, (POINT*)&Anchors[i].rc, 2);
	}
}

static void EdAnchorSize(HWND hDlg, INT32 cx, INT32 cy)
{
	INT32 dx = cx - szDlgInit.cx, dy = cy - szDlgInit.cy;
	for (INT32 i = 0; Anchors[i].nId; i++) {
		RECT rc = Anchors[i].rc;
		if (Anchors[i].nFlags & ANCHOR_MOVE_X) { rc.left += dx; rc.right += dx; }
		if (Anchors[i].nFlags & ANCHOR_MOVE_Y) { rc.top += dy; rc.bottom += dy; }
		if (Anchors[i].nFlags & ANCHOR_SIZE_W) rc.right += dx;
		if (Anchors[i].nFlags & ANCHOR_SIZE_H) rc.bottom += dy;
		SetWindowPos(GetDlgItem(hDlg, Anchors[i].nId), NULL, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_NOZORDER | SWP_NOACTIVATE);
	}
	InvalidateRect(hDlg, NULL, TRUE);
}

static void EdFillCombos(HWND hDlg)
{
	HWND hTrig = GetDlgItem(hDlg, IDC_MACRO_TRIGGER);
	for (INT32 i = 0; i < TRIG_COUNT; i++) SendMessage(hTrig, CB_ADDSTRING, 0, (LPARAM)szTriggerName[i]);

	HWND hPl = GetDlgItem(hDlg, IDC_MACRO_PLAYER);
	SendMessage(hPl, CB_ADDSTRING, 0, (LPARAM)_T("As recorded"));
	for (INT32 i = 1; i <= MAX_INPUT_PLAYERS; i++) {
		TCHAR szText[32];
		_stprintf(szText, _T("Player %d"), i);
		SendMessage(hPl, CB_ADDSTRING, 0, (LPARAM)szText);
	}

	HWND hInp = GetDlgItem(hDlg, IDC_MACRO_ADDINP);
	for (UINT32 i = 0; i < Inp.size(); i++) {
		if (!Inp[i].bValid) continue;
		TCHAR szText[96];
		_stprintf(szText, _T("%hs%s"), Inp[i].szName, IsAnalog(Inp[i].nType) ? _T(" (analog)") : _T(""));
		INT32 nIdx = SendMessage(hInp, CB_ADDSTRING, 0, (LPARAM)szText);
		SendMessage(hInp, CB_SETITEMDATA, nIdx, i);
	}
	SendMessage(hInp, CB_SETCURSEL, 0, 0);

	SetDlgItemText(hDlg, IDC_MACRO_INSN, _T("1"));
	TCHAR szAn[16];
	_stprintf(szAn, _T("%04X"), nAnalogPaint);
	SetDlgItemText(hDlg, IDC_MACRO_ANVAL, szAn);
	SendDlgItemMessage(hDlg, IDC_MACRO_NAME, EM_LIMITTEXT, 60, 0);
}

static INT_PTR CALLBACK MacroDlgProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	switch (Msg) {
		case WM_INITDIALOG: {
			hMacroRecDlg = hDlg;
			hGrid = GetDlgItem(hDlg, IDC_MACRO_GRID);

			// label column width: widest input name
			{
				HDC hdc = GetDC(hGrid);
				HGDIOBJ hOld = SelectObject(hdc, (HFONT)SendMessage(hDlg, WM_GETFONT, 0, 0));
				nLabelW = 100;
				for (UINT32 i = 0; i < Inp.size(); i++) {
					SIZE sz;
					GetTextExtentPoint32A(hdc, Inp[i].szName, strlen(Inp[i].szName), &sz);
					INT32 nW = sz.cx + (IsAnalog(Inp[i].nType) ? 60 : 30);
					if (nW > nLabelW) nLabelW = nW;
				}
				if (nLabelW > 220) nLabelW = 220;
				SelectObject(hdc, hOld);
				ReleaseDC(hGrid, hdc);
			}

			EdFillCombos(hDlg);
			CheckDlgButton(hDlg, IDC_MACRO_FOLLOW, bFollow ? BST_CHECKED : BST_UNCHECKED);
			CheckDlgButton(hDlg, IDC_MACRO_TRIM, bTrimAfterRec ? BST_CHECKED : BST_UNCHECKED);
			CheckDlgButton(hDlg, IDC_MACRO_LOOP, bPreviewLoop ? BST_CHECKED : BST_UNCHECKED);
			SetDlgItemText(hDlg, IDC_MACRO_HELP,
				_T("Grid: click/drag paints, right-drag erases, Space toggles, ruler drag selects frames, double-click ruler plays from there.  ")
				_T("Wheel scrolls, Shift+wheel rows, Ctrl+wheel zooms.  Del deletes, Ins inserts (Shift: copy), Ctrl+C/X/V, Ctrl+Z/Y undo/redo."));

			nKeyCapture = 0;
			nLastShowPos = -2;
			nLastLive = 0xFFFFFFFF;
			szLastStatus[0] = 0;
			if (nCur < 0 && !Macros.empty()) nCur = 0;

			EdAnchorInit(hDlg);
			EdRefresh();

			// keep the game running, and its input alive, while the editor has focus
			InputSetCooperativeLevel(false, false);	// background: same as the Map Game Inputs dialog
			return TRUE;
		}

		case WM_GETMINMAXINFO: {
			MINMAXINFO* mmi = (MINMAXINFO*)lParam;
			if (szDlgMinTrack.cx) {
				mmi->ptMinTrackSize.x = szDlgMinTrack.cx;
				mmi->ptMinTrackSize.y = szDlgMinTrack.cy;
			}
			return 0;
		}

		case WM_SIZE:
			if (szDlgInit.cx && wParam != SIZE_MINIMIZED) EdAnchorSize(hDlg, LOWORD(lParam), HIWORD(lParam));
			return 0;

		case WM_CLOSE:
			if (bRecording) MacroRecStop(true, bTrimAfterRec);
			if (bMacrosDirty) MacroSave();
			DestroyWindow(hDlg);
			return 0;

		case WM_DESTROY:
			nKeyCapture = 0;
			hGrid = NULL;
			hMacroRecDlg = NULL;
			GameInpCheckMouse();
			return 0;

		case WM_COMMAND: {
			INT32 nId = LOWORD(wParam);
			INT32 nNotify = HIWORD(wParam);
			InpMacro* m = (nCur >= 0 && nCur < (INT32)Macros.size()) ? &Macros[nCur] : NULL;

			switch (nId) {
				case IDCANCEL:
					if (nNotify == BN_CLICKED) SendMessage(hDlg, WM_CLOSE, 0, 0);
					return 0;

				case IDC_MACRO_LIST:
					if (nNotify == CBN_SELCHANGE) {
						INT32 n = SendDlgItemMessage(hDlg, IDC_MACRO_LIST, CB_GETCURSEL, 0, 0);
						if (n >= 0) EdSelectMacro(n);
					}
					return 0;

				case IDC_MACRO_NEW:
					if (nNotify == BN_CLICKED) EdNewMacro(_T("Macro"));
					return 0;

				case IDC_MACRO_DUP:
					if (nNotify == BN_CLICKED && m) {
						InpMacro c = *m;
						c.nPos = c.nShowPos = -1;
						c.nHotkey = c.nMirrorKey = 0;		// one key, one macro
						_sntprintf(c.szName, 63, _T("%s copy"), m->szName);
						c.szName[63] = 0;
						Macros.push_back(c);
						bMacrosDirty = true;
						EdSelectMacro(Macros.size() - 1);
					}
					return 0;

				case IDC_MACRO_DEL:
					if (nNotify == BN_CLICKED && m) {
						TCHAR szMsg[128];
						_stprintf(szMsg, _T("Delete macro \"%s\"?"), m->szName);
						if (MessageBox(hDlg, szMsg, _T("Input macros"), MB_YESNO | MB_ICONQUESTION) == IDYES) {
							MacroPlayStop(m);
							Macros.erase(Macros.begin() + nCur);
							bMacrosDirty = true;
							UndoClear();
							EdSelectMacro(Macros.empty() ? -1 : (nCur > 0 ? nCur - 1 : 0));
						}
					}
					return 0;

				case IDC_MACRO_NAME:
					if (nNotify == EN_CHANGE && m && GetFocus() == GetDlgItem(hDlg, IDC_MACRO_NAME)) {
						GetDlgItemText(hDlg, IDC_MACRO_NAME, m->szName, 63);
						bMacrosDirty = true;
					}
					if (nNotify == EN_KILLFOCUS) EdMacroListFill();
					return 0;

				case IDC_MACRO_KEYSET:
				case IDC_MACRO_MKEYSET:
					if (nNotify == BN_CLICKED && m) {
						if (nKeyCapture) EdCaptureCancel();
						else EdCaptureStart(nId == IDC_MACRO_KEYSET ? 1 : 2);
					}
					return 0;
				case IDC_MACRO_KEYCLR:		if (nNotify == BN_CLICKED && m) { m->nHotkey = 0; bMacrosDirty = true; EdRefresh(); } return 0;
				case IDC_MACRO_MKEYCLR:		if (nNotify == BN_CLICKED && m) { m->nMirrorKey = 0; bMacrosDirty = true; EdRefresh(); } return 0;

				case IDC_MACRO_TRIGGER:
					if (nNotify == CBN_SELCHANGE && m) {
						MacroPlayStop(m);
						m->nTrigger = SendDlgItemMessage(hDlg, IDC_MACRO_TRIGGER, CB_GETCURSEL, 0, 0);
						if (m->nTrigger < 0 || m->nTrigger >= TRIG_COUNT) m->nTrigger = 0;
						bMacrosDirty = true;
					}
					return 0;

				case IDC_MACRO_PLAYER:
					if (nNotify == CBN_SELCHANGE && m) {
						MacroPlayStop(m);
						m->nPlayer = SendDlgItemMessage(hDlg, IDC_MACRO_PLAYER, CB_GETCURSEL, 0, 0);
						if (m->nPlayer < 0 || m->nPlayer > MAX_INPUT_PLAYERS) m->nPlayer = 0;
						bMacrosDirty = true;
					}
					return 0;

				case IDC_MACRO_MERGE:
					if (nNotify == BN_CLICKED && m) { m->bMerge = IsDlgButtonChecked(hDlg, IDC_MACRO_MERGE) == BST_CHECKED; bMacrosDirty = true; }
					return 0;

				case IDC_MACRO_FOLLOW:	if (nNotify == BN_CLICKED) bFollow = IsDlgButtonChecked(hDlg, nId) == BST_CHECKED; return 0;
				case IDC_MACRO_TRIM:	if (nNotify == BN_CLICKED) bTrimAfterRec = IsDlgButtonChecked(hDlg, nId) == BST_CHECKED; return 0;
				case IDC_MACRO_LOOP:	if (nNotify == BN_CLICKED) bPreviewLoop = IsDlgButtonChecked(hDlg, nId) == BST_CHECKED; return 0;

				case IDC_MACRO_REC:
					if (nNotify == BN_CLICKED) MacroRecToggleRecord();
					return 0;

				case IDC_MACRO_PLAY:		if (nNotify == BN_CLICKED && m) MacroPlayStart(m, 0, false, bPreviewLoop, true); return 0;
				case IDC_MACRO_PLAYCUR:		if (nNotify == BN_CLICKED && m) MacroPlayStart(m, nCursor, false, bPreviewLoop, true); return 0;
				case IDC_MACRO_STOP:		if (nNotify == BN_CLICKED) { if (bRecording) MacroRecStop(true, bTrimAfterRec); MacroPlayStopAll(); EdRefresh(); } return 0;

				case IDC_MACRO_INS:
					if (nNotify == BN_CLICKED) {
						INT32 n = GetDlgItemInt(hDlg, IDC_MACRO_INSN, NULL, FALSE);
						EdInsert(n > 0 ? n : 1, false);
					}
					return 0;
				case IDC_MACRO_DELSEL:		if (nNotify == BN_CLICKED) EdDeleteSel(); return 0;
				case IDC_MACRO_DUPSEL:		if (nNotify == BN_CLICKED) EdDupSel(); return 0;
				case IDC_MACRO_CLRSEL:		if (nNotify == BN_CLICKED) EdClearSel(); return 0;
				case IDC_MACRO_UNDO:		if (nNotify == BN_CLICKED) EdUndo(false); return 0;
				case IDC_MACRO_REDO:		if (nNotify == BN_CLICKED) EdUndo(true); return 0;

				case IDC_MACRO_TRIMSTART:
				case IDC_MACRO_TRIMEND:
					if (nNotify == BN_CLICKED && m) {
						UndoPush();
						INT32 n = (nId == IDC_MACRO_TRIMSTART) ? MacroTrimStart(m) : MacroTrimEnd(m);
						if (n == 0) UndoStack.pop_back();		// nothing changed: drop the undo step
						if (nId == IDC_MACRO_TRIMSTART && n) nCursor = (nCursor > n) ? nCursor - n : 0;
						nSelA = nSelB = -1;
						EdRefresh();
					}
					return 0;

				case IDC_MACRO_ADDTRK:
					if (nNotify == BN_CLICKED && m) {
						INT32 nSel = SendDlgItemMessage(hDlg, IDC_MACRO_ADDINP, CB_GETCURSEL, 0, 0);
						if (nSel < 0) return 0;
						INT32 i = SendDlgItemMessage(hDlg, IDC_MACRO_ADDINP, CB_GETITEMDATA, nSel, 0);
						if (MacroFindTrack(m, i) >= 0) return 0;
						UndoPush();
						MacroAddTrack(m, i);
						if (m->nFrames == 0) MacroInsertFrames(m, 0, 30, -1);	// something to paint on
						nCurRow = m->tracks.size() - 1;
						EdRefresh();
					}
					return 0;

				case IDC_MACRO_DELTRK:
					if (nNotify == BN_CLICKED && m && nCurRow >= 0 && nCurRow < (INT32)m->tracks.size()) {
						UndoPush();
						m->tracks.erase(m->tracks.begin() + nCurRow);
						EdRefresh();
					}
					return 0;

				case IDC_MACRO_ANVAL:
					if (nNotify == EN_CHANGE) {
						TCHAR szVal[16];
						GetDlgItemText(hDlg, IDC_MACRO_ANVAL, szVal, 15);
						nAnalogPaint = (UINT16)_tcstol(szVal, NULL, 16);
					}
					return 0;

				case IDC_MACRO_SAVE:
					if (nNotify == BN_CLICKED) {
						MacroSave();
						szLastStatus[0] = 0;
					}
					return 0;
			}
			break;
		}
	}

	return 0;
}

int MacroRecDlgCreate()
{
	if (bDrvOkay == 0 || !bMacroOkay) return 1;

	if (hMacroRecDlg) {
		SetForegroundWindow(hMacroRecDlg);
		return 0;
	}

	GridRegister();

	hMacroRecDlg = FBACreateDialog(hAppInst, MAKEINTRESOURCE(IDD_MACROREC), hScrnWnd, (DLGPROC)MacroDlgProc);
	if (hMacroRecDlg == NULL) return 1;

	WndInMid(hMacroRecDlg, hScrnWnd);
	ShowWindow(hMacroRecDlg, SW_NORMAL);

	return 0;
}

void MacroRecDlgDestroy()
{
	if (hMacroRecDlg) DestroyWindow(hMacroRecDlg);
	hMacroRecDlg = NULL;
	hGrid = NULL;
}
