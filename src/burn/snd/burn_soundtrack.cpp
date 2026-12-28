// burn_soundtrack: which soundtrack the running game plays, see burn_soundtrack.h

#include "burnint.h"
#include "burn_cpsplus.h"
#include "burn_soundtrack.h"

static INT32 bRunning = 0;
static INT32 nVolume = 100;
static INT32 nCurrent = 0;		// what the player (or the game's own music menu) picked last
static INT32 nWanted = -1;		// picked, but not switched to yet
static INT32 bAtReset = 0;		// ... and only the next reset can switch to it
static char szSaved[64] = "";		// the saved choice as written in the .ini, "" = the player never picked

// ---------------------------------------------------------------------------
// the list: Original, the OST pack, CPS+ recordings

#ifdef FBNEO_CPS_SOUNDTRACK
static INT32 PlusCount()	{ INT32 n = CpsPlusChoiceCount(); return (n > 0) ? n - 1 : 0; }
static INT32 PlusSelected()	{ return CpsPlusSelectedIndex(); }
static INT32 PlusOnly()		{ return CpsPlusActive() && CpsPlusChoiceCount() == 0; }	// a companion recording, not a choice
#else
static INT32 PlusCount()	{ return 0; }
static INT32 PlusSelected()	{ return 0; }
static INT32 PlusOnly()		{ return 0; }
#endif

static INT32 OstIndex()		{ return BurnOstHasTracks() ? 1 : 0; }		// 0 = no OST pack
static INT32 PlusIndex(INT32 i)	{ return (i > OstIndex()) ? i - OstIndex() : 0; }	// 0 = not a CPS+ recording

INT32 BurnSoundtrackGetCount()
{
	if (!bRunning) return 0;
	if (PlusOnly()) return 1;		// nothing to choose, only its volume

	INT32 nPacks = OstIndex() + PlusCount();
	return nPacks ? nPacks + 1 : 0;
}

const char *BurnSoundtrackGetName(INT32 nIndex)
{
#ifdef FBNEO_CPS_SOUNDTRACK
	if (PlusOnly()) return CpsPlusChoiceName(1);
#endif
	if (nIndex > 0 && nIndex == OstIndex()) return BurnOstTitle();
#ifdef FBNEO_CPS_SOUNDTRACK
	if (nIndex > 0) return CpsPlusChoiceName(PlusIndex(nIndex));
#endif
	return "Original";
}

INT32 BurnSoundtrackGetSelected()
{
	if (PlusOnly()) return 0;
	if (nWanted >= 0) return nWanted;
	if (PlusSelected() > 0) return OstIndex() + PlusSelected();

	return BurnOstOn() ? OstIndex() : 0;
}

// ---------------------------------------------------------------------------
// config/games/<game>_ost.ini

static void settings_path(TCHAR *path)
{
	_stprintf(path, _T("%s%s_ost.ini"), szAppEEPROMPath, BurnDrvGetText(DRV_NAME));
}

// returns the saved choice, -1 = none (or its pack is gone)
static INT32 settings_load()
{
	INT32 nIndex = -1;
	nVolume = 100;
	szSaved[0] = 0;

#ifndef __LIBRETRO__
	TCHAR path[MAX_PATH];
	settings_path(path);
	FILE *f = _tfopen(path, _T("rt"));
	if (f == NULL) return -1;

	char line[256];
	while (fgets(line, sizeof(line), f)) {
		INT32 n;
		if (sscanf(line, "volume=%d", &n) == 1 && (n == 75 || n == 100 || n == 125 || n == 150)) nVolume = n;
		if (sscanf(line, "soundtrack=%63s", szSaved) != 1) continue;
		if (!strncmp(line, "soundtrack=original", 19)) nIndex = 0;
		if (!strncmp(line, "soundtrack=ost", 14) && OstIndex()) nIndex = OstIndex();
#ifdef FBNEO_CPS_SOUNDTRACK
		// the recording ID, so another pack doesn't move the choice
		if (sscanf(line, "soundtrack=cps+:%d", &n) == 1) {
			for (INT32 i = 1; i <= PlusCount(); i++) {
				if (CpsPlusChoiceRecording(i) == n) nIndex = OstIndex() + i;
			}
		}
#endif
	}
	fclose(f);
#endif

	return nIndex;
}

static void settings_save()
{
#ifndef __LIBRETRO__
	TCHAR path[MAX_PATH];
	settings_path(path);
	FILE *f = _tfopen(path, _T("wt"));
	if (f == NULL) return;

	fprintf(f, "// soundtrack: original, ost (support/ost/<game>.ost) or cps+:<recording id>\n");
	if (szSaved[0]) fprintf(f, "soundtrack=%s\n", szSaved);
	fprintf(f, "volume=%d\n", nVolume);
	fclose(f);
#endif
}

static void settings_choose(INT32 nIndex)
{
	strcpy(szSaved, nIndex ? "ost" : "original");
#ifdef FBNEO_CPS_SOUNDTRACK
	if (PlusIndex(nIndex) > 0) sprintf(szSaved, "cps+:%d", CpsPlusChoiceRecording(PlusIndex(nIndex)));
#endif
	settings_save();
}

// nothing picked yet: an installed pack plays by itself, the OST pack first, then the first CPS+
// recording.  A game with a music menu of its own starts with what that menu shows.
static INT32 default_choice()
{
	if (OstIndex()) return OstIndex();
#ifdef FBNEO_CPS_SOUNDTRACK
	if (CpsPlusHasDevice()) return PlusSelected();
#endif
	return PlusCount() ? 1 : 0;
}

// ---------------------------------------------------------------------------
// switching

static void apply_volume()
{
	BurnOstSetVolume(nVolume);
#ifdef FBNEO_CPS_SOUNDTRACK
	CpsPlusSetPackVolume(nVolume);
#endif
}

static void apply(INT32 nIndex)
{
	nCurrent = nIndex;
	INT32 bOst = (nIndex > 0 && nIndex == OstIndex());

#ifdef FBNEO_CPS_SOUNDTRACK
	INT32 nPlus = PlusIndex(nIndex);

	if (PlusSelected() > 0 && nPlus == 0) {
		// CPS+ hands a command it held back to the sound cpu, which the OST pack sees like any
		// other.  Only music it had let through is the OST pack's to take over.
		if (CpsPlusCue() < 0 || CpsPlusCueWithheld()) BurnOstForgetCue();
	}
	if (nPlus > 0 && CpsPlusCue() >= 0) {
		BurnOstForgetCue();		// CPS+ takes over, don't hand the music back to the game
	}

	BurnOstSwitch(bOst);
	if (nPlus != PlusSelected()) CpsPlusSelectIndex(nPlus);
#else
	BurnOstSwitch(bOst);
#endif
}

INT32 BurnSoundtrackSelect(INT32 nIndex)
{
	if (nIndex < 0 || nIndex >= BurnSoundtrackGetCount() || PlusOnly()) return 1;

	// a pack that can't stop the game's own music would play on top of it
	bAtReset = (nIndex > 0 && nIndex == OstIndex() && !BurnOstOn() && !BurnOstCanSwitch());
	nWanted = nIndex;
	settings_choose(nIndex);

	return !bAtReset;
}

INT32 BurnSoundtrackGetVolume() { return nVolume; }

void BurnSoundtrackSetVolume(INT32 nPercent)
{
	nVolume = nPercent;
	apply_volume();
	if (BurnSoundtrackGetCount()) settings_save();	// not a pick: the choice stays as it was, also when none was made
}

void BurnSoundtrackInit()
{
	bRunning = 1;
	nWanted = -1;
	bAtReset = 0;

	INT32 nIndex = settings_load();
	apply_volume();

	if (PlusOnly()) {
		BurnOstSwitch(0);
	} else {
		apply((nIndex >= 0) ? nIndex : default_choice());
	}
}

void BurnSoundtrackExit()
{
	bRunning = 0;
	nWanted = -1;
}

void BurnSoundtrackReset()
{
	if (nWanted < 0) return;

	apply(nWanted);
	nWanted = -1;
	bAtReset = 0;
}

void BurnSoundtrackFrame()
{
#ifdef FBNEO_CPS_SOUNDTRACK
	if (BurnSoundtrackGetCount() > 1 && nWanted < 0 && BurnSoundtrackGetSelected() != nCurrent) {
		if (CpsPlusHasDevice()) apply(BurnSoundtrackGetSelected());	// picked in the game's own music menu
		else nWanted = nCurrent;	// a state brought its own soundtrack along: the player's choice stays
	}

	if (CpsPlusActive() && BurnOstActive()) {
		if (PlusSelected() > 0) {
			if (!BurnOstCueNative()) BurnOstForgetCue();
		} else if (CpsPlusCue() >= 0 && CpsPlusCue() == BurnOstCue()) {
			CpsPlusSetCueWithheld(!BurnOstCueNative());
		}
	}
#endif

	if (nWanted >= 0 && !bAtReset) {
		apply(nWanted);
		nWanted = -1;
	}
}
