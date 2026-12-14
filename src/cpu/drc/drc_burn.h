// The emulator's side of the recompilers, the same for every core that has
// one: whether a run takes the recompiler (DrcUse), the recompiler's messages
// to the log, and the development tools' trace file. Not the framework's: a
// core includes it after burnint.h, when the build has its recompiler.
// Plain C++03, functions of its own in each core (static inline).
#ifndef DRC_BURN_H
#define DRC_BURN_H

#include "drc_log.h"

// Whether a run takes the recompiler, asked before each run: the state is the
// core's either way, so the interpreter and the recompiler take turns at any
// run. The first of:
// - the fuzz test's side (DRC_DEV_TOOLS: it tests the core, not a game);
// - the driver keeps the interpreter (XxxUseRecompiler(false): a game the
//   recompiler gets wrong), whatever the rest says;
// - FBNEO_DRC=1 / 0, on or off whatever the setting says (without changing
//   it); FBNEO_DRC_ALTERNATE=n (DRC_DEV_TOOLS), the two take turns, n runs
//   each (the switch the setting makes while a game runs, often);
// - bBurnUseRecompiler, the setting.
struct DrcUse {
	const char* name;		// the core, in the log ("mips3")
	INT32 fuzz;				// the fuzz test's side: 1 / 0, -1 none (DrcUseInit)
	INT32 driver_off;		// the driver keeps the interpreter, until the core's next init
	INT32 force;			// FBNEO_DRC: 1 / 0, -1 not set
	UINT32 alternate;		// FBNEO_DRC_ALTERNATE: runs each, 0 none
	UINT32 alternate_runs;
	INT32 refusal_told;		// the log said the driver refused the recompiler
	INT32 ready;			// the recompiler set up (the core's, see DrcUseStart)
	INT32 none;				// ... asked for, and none for this host: not asked again
};

// the core's init: the environment, again, and a new game's driver (ready
// and none stay: the core's exit clears them, as it shuts its recompiler
// down)
static inline void DrcUseInit(DrcUse* u, const char* name)
{
	u->name = name;
	u->fuzz = -1;
	u->driver_off = 0;
	u->refusal_told = 0;
	const char* mode = getenv("FBNEO_DRC");
	u->force = -1;
	if (mode != NULL && mode[0] == '1') u->force = 1;
	if (mode != NULL && mode[0] == '0') u->force = 0;
	u->alternate = 0;
	u->alternate_runs = 0;
#if defined(DRC_DEV_TOOLS)
	const char* alternate = getenv("FBNEO_DRC_ALTERNATE");
	if (alternate != NULL && atoi(alternate) > 0) u->alternate = (UINT32)atoi(alternate);
#endif
}

// XxxUseRecompiler(use), after the core's init: false keeps the
// interpreter; true allows the recompiler again (it doesn't turn it on:
// the rest decides)
static inline void DrcUseDriver(DrcUse* u, INT32 use)
{
	u->driver_off = !use;
	u->refusal_told = 0;
}

// this run on the recompiler? (as far as the settings go: the core adds its
// own conditions, then DrcUseStart)
static inline INT32 DrcUseWanted(DrcUse* u)
{
	if (u->fuzz >= 0) return u->fuzz;
	INT32 wanted = (u->force >= 0) ? u->force : bBurnUseRecompiler;
	if (u->alternate) wanted = (u->alternate_runs++ / u->alternate) & 1;
	if (wanted && u->driver_off) {
		if (!u->refusal_told) {		// (once: it is asked before every run)
			bprintf(PRINT_NORMAL, _T("%hs: the driver keeps the interpreter%hs\n"), u->name, (u->force == 1) ? " (FBNEO_DRC=1 refused)" : "");
			u->refusal_told = 1;
		}
		return 0;
	}
	return wanted;
}

// the recompiler for this run, set up the first time it is wanted (setup()
// sets ready, or none when this host has no recompiler)
static inline INT32 DrcUseStart(DrcUse* u, INT32 wanted, void (*setup)())
{
	if (wanted && !u->ready && !u->none) setup();
	return wanted && u->ready;
}

// the recompiler's messages (drc_log.h): the emulator's log, a line at a time
static inline void DrcLogToBurn(int level, const char* line)
{
	const INT32 status = (level == DRC_LOG_ERROR) ? PRINT_ERROR : (level == DRC_LOG_IMPORTANT) ? PRINT_IMPORTANT : PRINT_NORMAL;
	bprintf(status, _T("%hs\n"), line);
}

#if defined(DRC_DEV_TOOLS)
// a core's trace (FBNEO_MIPS3_TRACE=file...): the state after every run, to
// compare a run of the interpreter with one of the recompiler
static inline FILE* DrcTraceOpen(const char* env)
{
	const char* path = getenv(env);
	return (path != NULL && path[0]) ? fopen(path, "w") : NULL;
}

static inline void DrcTraceClose(FILE** f)
{
	if (*f) {
		fclose(*f);
		*f = NULL;
	}
}
#endif

#endif
