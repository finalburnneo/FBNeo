// Cheat module
// Cheat file parser @ burner/conc.cpp

#include "burnint.h"
#include <ctype.h>

#define CHEAT_MAXCPU	8 // enough?

// any system that uses Game Genie/Pro Action Replay codes can be defined as HW_NES...
#define HW_NES ( ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_SNES) || ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_NES) || ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_FDS) )

void (*nes_add_cheat)(char *, int) = NULL;
void (*nes_remove_cheat)(char *) = NULL;

void nes_init_cheat_functions(void (*add_func)(char*, int), void (*remove_func)(char*))
{
	nes_add_cheat = add_func;
	nes_remove_cheat = remove_func;
}

bool bCheatsAllowed;
bool bCheatsPretend = false;
CheatInfo* pCheatInfo = NULL;

static bool bCheatsEnabled = false;
static INT32 cheat_core_init_pointer = 0;

static struct cheat_core cpus[CHEAT_MAXCPU];
static cheat_core *cheat_ptr;
static cpu_core_config *cheat_subptr;

static void dummy_open(INT32) {}
static void dummy_close() {}
static UINT8 dummy_read(UINT32) { return 0; }
static void dummy_write(UINT32, UINT8) {}
static INT32 dummy_active() { return -1; }
static INT32 dummy_total_cycles() { return 0; }
static void dummy_newframe() {}
static INT32 dummy_idle(INT32) { return 0; }
static void dummy_irq(INT32, INT32, INT32) {}
static INT32 dummy_run(INT32) { return 0; }
static void dummy_runend() {}
static void dummy_reset() {}
static INT32 dummy_scan(INT32) { return 0; }
static void dummy_exit() {}

static cpu_core_config dummy_config  = {
	"dummy",
	dummy_open,
	dummy_close,
	dummy_read,
	dummy_write,
	dummy_active,
	dummy_total_cycles,
	dummy_newframe,
	dummy_idle,
	dummy_irq,
	dummy_run,
	dummy_runend,
	dummy_reset,
	dummy_scan,
	dummy_exit,
	~0UL,
	0
};

cheat_core *GetCpuCheatRegister(INT32 nCPU)
{
	return &cpus[nCPU];
}

cpu_core_config *GetCpuCoreConfig(INT32 nCPU)
{
	cheat_core *s_ptr = &cpus[nCPU];
	return s_ptr->cpuconfig;
}

void CpuCheatRegister(INT32 nCPU, cpu_core_config *config)
{
	cheat_core *s_ptr = &cpus[cheat_core_init_pointer];

	s_ptr->cpuconfig = config;
	s_ptr->nCPU = nCPU;
	s_ptr->read_logical = NULL;
	s_ptr->write_logical = NULL;
	s_ptr->read_physical = NULL;
	s_ptr->write_physical = NULL;
	s_ptr->read_opcode = NULL;
	s_ptr->write_opcode = NULL;
	s_ptr->read_data = NULL;
	s_ptr->write_data = NULL;

#ifndef __LIBRETRO__
	bprintf(0, _T("CPU-registry: %S cpu #%d ...\n"), s_ptr->cpuconfig->cpu_name, nCPU);
#else
	bprintf(0, _T("CPU-registry: %s cpu #%d ...\n"), s_ptr->cpuconfig->cpu_name, nCPU);
#endif

	cheat_core_init_pointer++;
}

static void CpuCheatRegisterInit()
{
	for (INT32 i = 0; i < CHEAT_MAXCPU; i++) {
		cheat_core *s_ptr = &cpus[i];
		s_ptr->cpuconfig = &dummy_config;
		s_ptr->nCPU = i;
		s_ptr->read_logical = NULL;
		s_ptr->write_logical = NULL;
		s_ptr->read_physical = NULL;
		s_ptr->write_physical = NULL;
		s_ptr->read_opcode = NULL;
		s_ptr->write_opcode = NULL;
		s_ptr->read_data = NULL;
		s_ptr->write_data = NULL;
	}
	cheat_core_init_pointer = 0;
}

static cheat_core* CpuCheatViewEntry(INT32 nCheatCpu)
{
	if (nCheatCpu == CHEAT_CPU_LAST) nCheatCpu = cheat_core_init_pointer - 1;

	if (nCheatCpu < 0 || nCheatCpu >= cheat_core_init_pointer) {
		bprintf(0, _T("CpuCheatSetLogical/Physical/Opcode/Data: no cheat cpu #%d\n"), nCheatCpu);
		return NULL;
	}

	return &cpus[nCheatCpu];
}

void CpuCheatSetLogical(INT32 nCheatCpu, UINT8 (*read)(UINT32), void (*write)(UINT32, UINT8))
{
	cheat_core* s_ptr = CpuCheatViewEntry(nCheatCpu);
	if (s_ptr == NULL) return;

	s_ptr->read_logical = read;
	s_ptr->write_logical = write;
}

void CpuCheatSetPhysical(INT32 nCheatCpu, UINT8 (*read)(UINT32), void (*write)(UINT32, UINT8))
{
	cheat_core* s_ptr = CpuCheatViewEntry(nCheatCpu);
	if (s_ptr == NULL) return;

	s_ptr->read_physical = read;
	s_ptr->write_physical = write;
}

void CpuCheatSetOpcode(INT32 nCheatCpu, UINT8 (*read)(UINT32), void (*write)(UINT32, UINT8))
{
	cheat_core* s_ptr = CpuCheatViewEntry(nCheatCpu);
	if (s_ptr == NULL) return;

	s_ptr->read_opcode = read;
	s_ptr->write_opcode = write;
}

void CpuCheatSetData(INT32 nCheatCpu, UINT8 (*read)(UINT32), void (*write)(UINT32, UINT8))
{
	cheat_core* s_ptr = CpuCheatViewEntry(nCheatCpu);
	if (s_ptr == NULL) return;

	s_ptr->read_data = read;
	s_ptr->write_data = write;
}

// MAME xml cheat scripts
//
// Each cheat holds up to four scripts (on, off, run, change). A script is a list of
// actions "<action condition="expr">expr</action>" and outputs. Expressions use the
// MAME debugger syntax: numbers are hex by default, memory is accessed with
// [tag.][l|p]<space><size>@address, e.g. maincpu.pb@ff8049=3c or temp0=maincpu.pw@(a0+param).
// "lpb@" is logical (through the cpu's banking / mmu), "ppb@" physical (bypassing it), plain
// "pb@" uses the cpu's cheat read / write as it always has (see CpuCheatSetLogical / Physical).
// On encrypted games "pb@" is the data the game reads and "ob@" the opcodes it fetches
// (see CpuCheatSetData / Opcode).
// Expressions are compiled into a node tree when the cheat file is loaded and
// evaluated every frame from CheatApply().

enum {
	EX_NUM = 0, EX_PARAM, EX_FRAME, EX_ARGINDEX, EX_TEMP, EX_MEM,
	EX_NEG, EX_LNOT, EX_BNOT, EX_TOBCD, EX_FROMBCD,
	EX_MUL, EX_DIV, EX_MOD, EX_ADD, EX_SUB, EX_SHL, EX_SHR,
	EX_LT, EX_LE, EX_GT, EX_GE, EX_EQ, EX_NE,
	EX_BAND, EX_BXOR, EX_BOR, EX_LAND, EX_LOR,
	EX_ASSIGN, EX_POSTINC, EX_POSTDEC, EX_COMMA
};

#define EXMEM_BIGENDIAN		0x01
#define EXMEM_BITADDRESS	0x02	// tms34010: MAME addresses are bit addresses
#define EXMEM_LOGICAL		0x04	// "lpb@": through the cpu's banking / mmu
#define EXMEM_PHYSICAL		0x08	// "ppb@": physical address, no banking / mmu
#define EXMEM_OPCODE		0x10	// "ob@": what the cpu fetches (decrypted opcodes)

struct CheatExpr {
	UINT8 nOp;
	UINT8 nSize;		// memory access size in bytes
	UINT8 nCpu;			// memory access cpu
	UINT8 nFlags;		// EXMEM_*
	INT32 nLeft;		// child nodes, -1 = none
	INT32 nRight;
	INT32 nAssignOp;	// EX_ASSIGN: operator for compound assignments (EX_ADD for +=), EX_ASSIGN for plain =
	UINT64 nValue;		// EX_NUM value, EX_TEMP index, EX_MEM region base
	UINT64 nLimit;		// EX_MEM region size (0 = plain cpu address)
};

#define SCRIPT_ENTRY_ACTION	0
#define SCRIPT_ENTRY_OUTPUT	1

struct CheatScriptEntry {
	INT32 nType;
	INT32 nCondition;	// node, -1 = always
	INT32 nExpression;	// action node
	char* pszFormat;	// output format
	INT32 nArgs;
	INT32* pArgExpr;
	INT32* pArgCount;
};

struct CheatScriptList {
	CheatScriptEntry* pEntry;
	INT32 nCount;
	INT32 nAlloc;
};

struct CheatScript {
	INT32 nMode;
	CheatScriptList List[CHEAT_SCRIPT_STATES];

	CheatExpr* pNodes;
	INT32 nNodes;
	INT32 nNodesAlloc;

	UINT64* pTemp;
	INT32 nTemps;

	UINT64* pOptionValue;
	INT32 nOptionValues;

	UINT64 nParam;
	INT32 bPendingOn;
	INT32 bPendingOff;
	INT32 bPendingChange;
	INT32 bPendingOneShot;
};

#define SCRIPT_MAX_TAGS		8
#define SCRIPT_TAG_LEN		64

static char szScriptCpuTag[SCRIPT_MAX_TAGS][SCRIPT_TAG_LEN];
static INT32 nScriptCpuMap[SCRIPT_MAX_TAGS];	// fbneo cheat cpu number of each tag, -1 = none fits
static INT32 nScriptCpuTags = 0;

static UINT32 nScriptFrame = 0;
static UINT64 nScriptArgIndex = 0;
static INT32 nScriptOpenCPU = -1;
static char szScriptOutput[512];

static const char* pszScriptMainTags[] = { "maincpu", "main_cpu", "mastercpu", "master_cpu", "master", NULL };

static INT32 ScriptIsMainTag(const char* pszTag)
{
	for (INT32 i = 0; pszScriptMainTags[i]; i++) {
		if (strcmp(pszTag, pszScriptMainTags[i]) == 0) return 1;
	}
	return 0;
}

// "mainpcb:maincpu" -> "maincpu", ":maincpu" -> "maincpu"
static INT32 ScriptIsCpuRegionName(const char* pszName)
{
	static const char* pszCpuNames[] = {
		"audiocpu", "soundcpu", "sub", "subcpu", "sub2", "slave", "slavecpu", "videocpu", "cpu1", "cpu2", "cpu3", NULL
	};

	for (INT32 i = 0; pszCpuNames[i]; i++) {
		if (strcmp(pszName, pszCpuNames[i]) == 0) return 1;
	}
	return 0;
}

static void ScriptCpuTagName(const char* pszTag, char* pszOut)
{
	const char* p = strrchr(pszTag, ':');
	p = p ? p + 1 : pszTag;
	INT32 i;
	for (i = 0; p[i] && i < SCRIPT_TAG_LEN - 1; i++) pszOut[i] = tolower(p[i]);
	pszOut[i] = 0;
}

// returns the cpu number for a (non-main) tag, -1 when there's none for it
static INT32 ScriptFindCpuTag(const char* pszName)
{
	for (INT32 i = 0; i < nScriptCpuTags; i++) {
		if (strcmp(szScriptCpuTag[i], pszName) == 0) return nScriptCpuMap[i];
	}
	return -1;
}

// can the cpu reach the highest address the cheats use with its tag?
static INT32 ScriptCpuFits(INT32 nCpu, UINT64 nMaxAddress)
{
	cpu_core_config* pConfig = cpus[nCpu].cpuconfig;
	if (pConfig == NULL) return 0;

	if (strcmp(pConfig->cpu_name, "TMS34010") == 0) nMaxAddress >>= 3;	// MAME uses bit addresses there

	UINT64 nSize = pConfig->nMemorySize;
	if (nSize == 0 || ((nSize + 1) & nSize) == 0) return 1;	// no size, or a mask (the core translates)

	return (nMaxAddress < nSize) ? 1 : 0;
}

// MAME tags which name a particular kind of cpu
static INT32 ScriptCpuHint(const char* pszTag, INT32 nCpu)
{
	static const char* pszHints[][2] = {
		{ "prot", "arm" },	// PGM / IGS027A protection
		{ NULL, NULL }
	};

	cpu_core_config* pConfig = cpus[nCpu].cpuconfig;
	if (pConfig == NULL) return 0;

	char szCpuName[32];
	INT32 i;
	for (i = 0; pConfig->cpu_name[i] && i < 31; i++) szCpuName[i] = tolower(pConfig->cpu_name[i]);
	szCpuName[i] = 0;

	for (i = 0; pszHints[i][0]; i++) {
		if (strcmp(pszTag, pszHints[i][0]) == 0 && strstr(szCpuName, pszHints[i][1])) return 1;
	}

	return 0;
}

static INT32 ScriptIsWordChar(char c);

// literal address after '@' (hex, MAME's default), 0 when it's an expression
static INT32 ScriptLiteralAddress(const char* p, UINT64* pnAddress)
{
	while (*p == ' ') p++;

	if (*p == '$') p++;
	else if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;

	UINT64 nAddress = 0;
	INT32 nDigits = 0;

	for (; isxdigit((UINT8)*p); p++, nDigits++) {
		nAddress = (nAddress << 4) | (isdigit((UINT8)*p) ? (*p - '0') : (tolower(*p) - 'a' + 10));
	}

	if (nDigits == 0 || nDigits > 16 || ScriptIsWordChar(*p)) return 0;

	*pnAddress = nAddress;
	return 1;
}

static INT32 ScriptIsWordChar(char c)
{
	return isalnum((UINT8)c) || c == '_' || c == ':' || c == '.';
}

// Work out which fbneo cpu each MAME cpu tag is. "maincpu" is always cpu 0 (without a
// "maincpu" tag the first tag used is cpu 0). Every other tag gets the first unused cpu,
// in the order the driver registered them, which can reach the highest address used with
// that tag: PGM registers 68k, z80, arm7 and its "prot" cheats (arm7, 0x18xxxxxx) mustn't
// end up on the z80. A tag no cpu fits is left without one and its cheats get skipped.
// Needs the driver's cpus registered, except with bCheatsPretend (libretro, before the driver's init).
void CheatScriptBeginFile(const char* pszFileText)
{
	char szFound[SCRIPT_MAX_TAGS][SCRIPT_TAG_LEN];
	UINT64 nFoundMax[SCRIPT_MAX_TAGS];
	INT32 nFound = 0;
	INT32 bHaveMain = 0;

	nScriptCpuTags = 0;
	memset(szScriptCpuTag, 0, sizeof(szScriptCpuTag));

	if (pszFileText == NULL) return;

	for (const char* p = pszFileText; *p; p++) {
		if (*p != '@') continue;

		// walk back over "tag.[l|p]xy"
		const char* e = p;
		const char* s = p;
		while (s > pszFileText && ScriptIsWordChar(s[-1])) s--;
		if (e - s < 2) continue;

		const char* pDot = NULL;
		for (const char* q = s; q < e; q++) {
			if (*q == '.') pDot = q;
		}
		if (pDot == NULL) continue; // no tag, default cpu

		const char* pSpec = pDot + 1;
		if (e - pSpec == 3 && (tolower(*pSpec) == 'l' || tolower(*pSpec) == 'p')) pSpec++;
		if (e - pSpec != 2) continue;

		char space = tolower(pSpec[0]);
		if (!strchr("pdiorm3", space) || !strchr("bwdqBWDQ", pSpec[1])) continue;

		char szTag[SCRIPT_TAG_LEN];
		INT32 nLen = (INT32)(pDot - s);
		if (nLen <= 0 || nLen >= SCRIPT_TAG_LEN) continue;
		memcpy(szTag, s, nLen);
		szTag[nLen] = 0;

		char szName[SCRIPT_TAG_LEN];
		ScriptCpuTagName(szTag, szName);
		if (szName[0] == 0) continue;

		if (ScriptIsMainTag(szName)) {
			bHaveMain = 1;
			continue;
		}

		// a rom region is only taken as a cpu when it has a usual cpu name ("sub", "audiocpu")
		if (space == 'm' && !ScriptIsCpuRegionName(szName)) continue;

		INT32 nTag = -1;
		for (INT32 i = 0; i < nFound; i++) {
			if (strcmp(szFound[i], szName) == 0) nTag = i;
		}
		if (nTag == -1) {
			if (nFound >= SCRIPT_MAX_TAGS) continue;
			nTag = nFound++;
			strcpy(szFound[nTag], szName);
			nFoundMax[nTag] = 0;
		}

		UINT64 nAddress;
		INT32 nSize = (tolower(e[-1]) == 'b') ? 1 : ((tolower(e[-1]) == 'w') ? 2 : ((tolower(e[-1]) == 'd') ? 4 : 8));
		if (ScriptLiteralAddress(p + 1, &nAddress) && nAddress + nSize - 1 > nFoundMax[nTag]) {
			nFoundMax[nTag] = nAddress + nSize - 1;
		}
	}

	INT32 bUsed[SCRIPT_MAX_TAGS + 1];
	memset(bUsed, 0, sizeof(bUsed));
	INT32 nFirst = 0;

	if (bHaveMain || nFound == 0) {
		strcpy(szScriptCpuTag[nScriptCpuTags], "maincpu");
		nScriptCpuMap[nScriptCpuTags++] = 0;
		bUsed[0] = 1;
	} else {
		// no "maincpu" tag, the first one used is the main cpu
		strcpy(szScriptCpuTag[nScriptCpuTags], szFound[0]);
		nScriptCpuMap[nScriptCpuTags++] = 0;
		bUsed[0] = 1;
		nFirst = 1;
	}

	INT32 nCpus = (cheat_core_init_pointer < SCRIPT_MAX_TAGS) ? cheat_core_init_pointer : SCRIPT_MAX_TAGS;

	for (INT32 i = nFirst; i < nFound && nScriptCpuTags < SCRIPT_MAX_TAGS; i++) {
		if (bCheatsPretend) {
			// the cpus aren't there yet, number the tags in order so no cheat gets
			// dropped (ScriptMemToken() skips the cpu checks in this mode too)
			strcpy(szScriptCpuTag[nScriptCpuTags], szFound[i]);
			nScriptCpuMap[nScriptCpuTags++] = i - nFirst + 1;
			continue;
		}

		INT32 nCpu = -1;

		for (INT32 j = 1; j < nCpus && nCpu == -1; j++) {
			if (!bUsed[j] && ScriptCpuHint(szFound[i], j) && ScriptCpuFits(j, nFoundMax[i])) nCpu = j;
		}
		for (INT32 j = 1; j < nCpus && nCpu == -1; j++) {
			if (!bUsed[j] && ScriptCpuFits(j, nFoundMax[i])) nCpu = j;
		}

		TCHAR szTag[SCRIPT_TAG_LEN];
		INT32 k;
		for (k = 0; szFound[i][k]; k++) szTag[k] = (UINT8)szFound[i][k];
		szTag[k] = 0;

		if (nCpu != -1) {
			TCHAR szCpuName[32];
			const char* pszCpuName = cpus[nCpu].cpuconfig->cpu_name;
			for (k = 0; pszCpuName[k] && k < 31; k++) szCpuName[k] = (UINT8)pszCpuName[k];
			szCpuName[k] = 0;

			bUsed[nCpu] = 1;
			bprintf(0, _T("Cheat engine: cpu tag \"%s\" is cpu #%d (%s).\n"), szTag, nCpu, szCpuName);
		} else {
			bprintf(0, _T("Cheat engine: no cpu for tag \"%s\", its cheats are skipped.\n"), szTag);
		}

		strcpy(szScriptCpuTag[nScriptCpuTags], szFound[i]);
		nScriptCpuMap[nScriptCpuTags++] = nCpu;
	}
}

static INT32 ScriptCpuIsBigEndian(cpu_core_config* pConfig)
{
	static const char* pszBigEndian[] = {
		"68k", "SH-2", "e132xs", "M6809", "HD6309", "M6800", "HD63701", "M6803", "M6801", "NSC8015",
		"konami", "m6805", "z8002", "H8/3002", "F8", "s2650", "sh3", NULL
	};

	if (pConfig->nAddressFlags & MB_CHEAT_ENDI_SWAP) return 0;
	if (pConfig->nAddressFlags & 1) return 1;

	for (INT32 i = 0; pszBigEndian[i]; i++) {
		if (strcmp(pConfig->cpu_name, pszBigEndian[i]) == 0) return 1;
	}

	return 0;
}

// Cartridge regions which sit linearly in the main cpu's address space
struct ScriptRegionMap {
	UINT32 nHardware;	// HARDWARE_PREFIX_*
	const char* pszRegion;
	UINT64 nBase;
	UINT64 nSize;
};

static const ScriptRegionMap ScriptRegions[] = {
	{ HARDWARE_PREFIX_SEGA_MEGADRIVE,		"mdslot:cart:rom",		0x00000000, 0x00400000 },
	{ HARDWARE_PREFIX_SEGA_MEGADRIVE,		"cart",					0x00000000, 0x00400000 },
	{ HARDWARE_PREFIX_SEGA_MASTER_SYSTEM,	"slot:cart:rom",		0x00000000, 0x00004000 },	// bank 0 is fixed
	{ HARDWARE_PREFIX_SEGA_MASTER_SYSTEM,	"mycard:cart:rom",		0x00000000, 0x00004000 },
	{ HARDWARE_PREFIX_SEGA_GAME_GEAR,		"slot:cart:rom",		0x00000000, 0x00004000 },
	{ HARDWARE_PREFIX_SEGA_SG1000,			"slot:cart:rom",		0x00000000, 0x0000c000 },
	{ HARDWARE_PREFIX_COLECO,				"coleco_cart:rom",		0x00008000, 0x00008000 },
	{ HARDWARE_PREFIX_PCENGINE,				"cartslot:cart:rom",	0x00000000, 0x00100000 },
	{ HARDWARE_PREFIX_GBA,					"cartslot:cart:rom",	0x08000000, 0x02000000 },
	{ 0, NULL, 0, 0 }
};

// Expression compiler

#define TOK_END		0
#define TOK_NUM		1
#define TOK_SYM		2	// param, frame, argindex, tempN
#define TOK_FUNC	3	// tobcd, frombcd
#define TOK_MEM		4
#define TOK_OP		5

struct ScriptParser {
	CheatScript* pScript;
	const char* p;
	char* pszError;
	INT32 nErrorLen;
	INT32 bError;

	INT32 nTok;
	UINT64 nTokValue;	// TOK_NUM value, TOK_SYM/TOK_FUNC/TOK_OP id
	char szTokOp[4];
	INT32 nMemCpu;		// TOK_MEM
	INT32 nMemSize;
	INT32 nMemFlags;
	UINT64 nMemBase;
	UINT64 nMemLimit;
};

static void ScriptError(ScriptParser* ps, const char* pszFormat, const char* pszArg)
{
	if (ps->bError) return;
	ps->bError = 1;
	if (ps->pszError && ps->nErrorLen > 0) {
		snprintf(ps->pszError, ps->nErrorLen, pszFormat, pszArg ? pszArg : "");
		ps->pszError[ps->nErrorLen - 1] = 0;
	}
}

static INT32 ScriptNewNode(ScriptParser* ps, INT32 nOp, INT32 nLeft, INT32 nRight)
{
	CheatScript* s = ps->pScript;

	if (s->nNodes >= s->nNodesAlloc) {
		INT32 nNewAlloc = s->nNodesAlloc ? s->nNodesAlloc * 2 : 32;
		CheatExpr* pNew = (CheatExpr*)realloc(s->pNodes, nNewAlloc * sizeof(CheatExpr));
		if (pNew == NULL) {
			ScriptError(ps, "out of memory%s", NULL);
			return -1;
		}
		s->pNodes = pNew;
		s->nNodesAlloc = nNewAlloc;
	}

	CheatExpr* e = &s->pNodes[s->nNodes];
	memset(e, 0, sizeof(CheatExpr));
	e->nOp = nOp;
	e->nLeft = nLeft;
	e->nRight = nRight;
	e->nAssignOp = EX_ASSIGN;

	return s->nNodes++;
}

static INT32 ScriptParseNumber(const char* pszWord, UINT64* pnValue)
{
	INT32 nBase = 16;
	const char* p = pszWord;

	if (*p == '$') { nBase = 16; p++; }
	else if (*p == '#') { nBase = 10; p++; }
	else if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { nBase = 16; p += 2; }
	else if (p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) { nBase = 8; p += 2; }

	if (*p == 0) return 1;

	UINT64 nValue = 0;
	for (; *p; p++) {
		INT32 d;
		if (*p >= '0' && *p <= '9') d = *p - '0';
		else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
		else if (*p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
		else return 1;
		if (d >= nBase) return 1;
		nValue = nValue * nBase + d;
	}

	*pnValue = nValue;
	return 0;
}

static void ScriptMemToken(ScriptParser* ps, const char* pszWord)
{
	// pszWord is "[tag.][l|p]xy" without the '@', x = space, y = size
	const char* pszDot = strrchr(pszWord, '.');
	const char* pszSpec = pszDot ? pszDot + 1 : pszWord;
	INT32 nSpecLen = strlen(pszSpec);
	INT32 nView = 0;
	char szTag[SCRIPT_TAG_LEN] = "maincpu";

	if (nSpecLen == 3 && (tolower(pszSpec[0]) == 'l' || tolower(pszSpec[0]) == 'p')) {
		nView = (tolower(pszSpec[0]) == 'l') ? EXMEM_LOGICAL : EXMEM_PHYSICAL;
		pszSpec++;
		nSpecLen--;
	}

	if (nSpecLen != 2) {
		ScriptError(ps, "bad memory access \"%s@\"", pszWord);
		return;
	}

	if (pszDot) {
		INT32 nTagLen = (INT32)(pszDot - pszWord);
		if (nTagLen <= 0 || nTagLen >= SCRIPT_TAG_LEN) {
			ScriptError(ps, "bad memory access \"%s@\"", pszWord);
			return;
		}
		memcpy(szTag, pszWord, nTagLen);
		szTag[nTagLen] = 0;
	}

	if (nView && !strchr("pdi3", tolower(pszSpec[0]))) {
		ScriptError(ps, "\"%s@\": logical / physical is only for cpu address spaces", pszWord);
		return;
	}

	char space = tolower(pszSpec[0]);
	switch (tolower(pszSpec[1])) {
		case 'b': ps->nMemSize = 1; break;
		case 'w': ps->nMemSize = 2; break;
		case 'd': ps->nMemSize = 4; break;
		case 'q': ps->nMemSize = 8; break;
		default:
			ScriptError(ps, "bad memory access size \"%s@\"", pszWord);
			return;
	}

	ps->nMemBase = 0;
	ps->nMemLimit = 0;
	ps->nMemCpu = -1;

	char szName[SCRIPT_TAG_LEN];
	ScriptCpuTagName(szTag[0] == ':' ? szTag + 1 : szTag, szName);

	switch (space) {
		case 'o':	// opcodes (direct)
		case '3':	// opcodes
			if (nView == 0) nView = EXMEM_OPCODE;
			// fall through
		case 'p':	// program
		case 'r':	// ram (direct)
			if (ScriptIsMainTag(szName)) {
				ps->nMemCpu = 0;
			} else {
				ps->nMemCpu = ScriptFindCpuTag(szName);
			}
			break;

		case 'm': {	// memory region
			if (ScriptIsMainTag(szName)) {
				ps->nMemCpu = 0;
			} else {
				ps->nMemCpu = ScriptFindCpuTag(szName);
			}

			if (ps->nMemCpu < 0) {
				char szRegion[SCRIPT_TAG_LEN];
				strcpy(szRegion, szTag[0] == ':' ? szTag + 1 : szTag);
				for (INT32 i = 0; szRegion[i]; i++) szRegion[i] = tolower(szRegion[i]);

				UINT32 nHardware = BurnDrvGetHardwareCode() & 0x7f000000;
				for (INT32 i = 0; ScriptRegions[i].pszRegion; i++) {
					if (ScriptRegions[i].nHardware == nHardware && strcmp(ScriptRegions[i].pszRegion, szRegion) == 0) {
						ps->nMemCpu = 0;
						ps->nMemBase = ScriptRegions[i].nBase;
						ps->nMemLimit = ScriptRegions[i].nSize;
						break;
					}
				}

				if (ps->nMemCpu < 0) {
					ScriptError(ps, "unsupported memory region \"%s\"", szTag);
					return;
				}
			}
			break;
		}

		default:
			ScriptError(ps, "unsupported address space \"%s@\"", pszWord);
			return;
	}

	if (ps->nMemCpu < 0) {
		ScriptError(ps, "no cpu for \"%s\" in this driver", szTag);
		return;
	}

	// skip cpu config stuff, useful if this needs to be called before driver init (libretro)
	if (bCheatsPretend) return;

	if (ps->nMemCpu >= cheat_core_init_pointer) {
		ScriptError(ps, "cpu \"%s\" isn't available for cheats in this driver", szTag);
		return;
	}

	cpu_core_config* pConfig = cpus[ps->nMemCpu].cpuconfig;
	ps->nMemFlags = nView;
	if (ScriptCpuIsBigEndian(pConfig)) ps->nMemFlags |= EXMEM_BIGENDIAN;
	if (strcmp(pConfig->cpu_name, "TMS34010") == 0 && ps->nMemLimit == 0) ps->nMemFlags |= EXMEM_BITADDRESS;
}

static void ScriptNextToken(ScriptParser* ps)
{
	static const char* pszOps[] = {
		"<<=", ">>=", "==", "!=", "<=", ">=", "&&", "||", "<<", ">>", "++", "--",
		"+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
		"+", "-", "*", "/", "%", "&", "|", "^", "~", "!", "<", ">", "=", ",", "(", ")", NULL
	};

	// word operators, MAME accepts these in any case
	static const char* pszWordOps[][2] = {
		{ "and", "&&" }, { "or", "||" }, { "band", "&" }, { "bor", "|" }, { "bxor", "^" },
		{ "lt", "<" }, { "le", "<=" }, { "gt", ">" }, { "ge", ">=" }, { "eq", "==" }, { "ne", "!=" },
		{ "not", "!" }, { "bnot", "~" }, { "lshift", "<<" }, { "rshift", ">>" }, { NULL, NULL }
	};

	while (*ps->p && isspace((UINT8)*ps->p)) ps->p++;

	if (*ps->p == 0) {
		ps->nTok = TOK_END;
		return;
	}

	char c = *ps->p;

	if (ScriptIsWordChar(c) || c == '$' || c == '#') {
		char szWord[128];
		INT32 n = 0;

		if (c == '$' || c == '#') szWord[n++] = *ps->p++;
		while (ScriptIsWordChar(*ps->p)) {
			if (n < 127) szWord[n++] = *ps->p;
			ps->p++;
		}
		szWord[n] = 0;

		if (*ps->p == '@') {
			ps->p++;
			ScriptMemToken(ps, szWord);
			ps->nTok = TOK_MEM;
			return;
		}

		char szLower[128];
		for (INT32 i = 0; i <= n; i++) szLower[i] = tolower(szWord[i]);

		for (INT32 i = 0; pszWordOps[i][0]; i++) {
			if (strcmp(szLower, pszWordOps[i][0]) == 0) {
				strcpy(ps->szTokOp, pszWordOps[i][1]);
				ps->nTok = TOK_OP;
				return;
			}
		}

		if (strcmp(szLower, "param") == 0)    { ps->nTok = TOK_SYM; ps->nTokValue = EX_PARAM; return; }
		if (strcmp(szLower, "frame") == 0)    { ps->nTok = TOK_SYM; ps->nTokValue = EX_FRAME; return; }
		if (strcmp(szLower, "argindex") == 0) { ps->nTok = TOK_SYM; ps->nTokValue = EX_ARGINDEX; return; }
		if (strcmp(szLower, "tobcd") == 0)    { ps->nTok = TOK_FUNC; ps->nTokValue = EX_TOBCD; return; }
		if (strcmp(szLower, "frombcd") == 0)  { ps->nTok = TOK_FUNC; ps->nTokValue = EX_FROMBCD; return; }

		if (strncmp(szLower, "temp", 4) == 0 && szLower[4] >= '0' && szLower[4] <= '9') {
			char* pEnd = NULL;
			INT32 nIndex = strtol(szLower + 4, &pEnd, 10);
			if (pEnd && *pEnd == 0) {
				if (nIndex >= ps->pScript->nTemps) {
					ScriptError(ps, "\"%s\" is beyond the cheat's temp variables", szWord);
				}
				ps->nTok = TOK_SYM;
				ps->nTokValue = 0x10000 + nIndex;
				return;
			}
		}

		if (ScriptParseNumber(szWord, &ps->nTokValue)) {
			ScriptError(ps, "unknown symbol \"%s\"", szWord);
			ps->nTok = TOK_END;
			return;
		}

		ps->nTok = TOK_NUM;
		return;
	}

	for (INT32 i = 0; pszOps[i]; i++) {
		INT32 nLen = strlen(pszOps[i]);
		if (strncmp(ps->p, pszOps[i], nLen) == 0) {
			strcpy(ps->szTokOp, pszOps[i]);
			ps->p += nLen;
			ps->nTok = TOK_OP;
			return;
		}
	}

	char szChar[2] = { c, 0 };
	ScriptError(ps, "unexpected character '%s'", szChar);
	ps->nTok = TOK_END;
}

static INT32 ScriptIsOp(ScriptParser* ps, const char* pszOp)
{
	return ps->nTok == TOK_OP && strcmp(ps->szTokOp, pszOp) == 0;
}

static INT32 ScriptParseComma(ScriptParser* ps);
static INT32 ScriptParseUnary(ScriptParser* ps);

static INT32 ScriptIsLValue(ScriptParser* ps, INT32 n)
{
	if (ps->bError) return 0;

	if (n < 0 || (ps->pScript->pNodes[n].nOp != EX_TEMP && ps->pScript->pNodes[n].nOp != EX_MEM)) {
		ScriptError(ps, "can only assign to memory or temp variables%s", NULL);
		return 0;
	}

	return 1;
}

static INT32 ScriptParsePrimary(ScriptParser* ps)
{
	if (ps->bError) return -1;

	if (ps->nTok == TOK_OP) {
		INT32 nOp = -1;
		if (ScriptIsOp(ps, "-")) nOp = EX_NEG;
		else if (ScriptIsOp(ps, "!")) nOp = EX_LNOT;
		else if (ScriptIsOp(ps, "~")) nOp = EX_BNOT;
		else if (ScriptIsOp(ps, "+")) nOp = EX_ADD;

		if (ScriptIsOp(ps, "++") || ScriptIsOp(ps, "--")) {
			INT32 nAssignOp = ScriptIsOp(ps, "++") ? EX_ADD : EX_SUB;
			ScriptNextToken(ps);
			INT32 nTarget = ScriptParseUnary(ps);
			if (!ScriptIsLValue(ps, nTarget)) return -1;
			INT32 nOne = ScriptNewNode(ps, EX_NUM, -1, -1);
			if (nOne >= 0) ps->pScript->pNodes[nOne].nValue = 1;
			INT32 n = ScriptNewNode(ps, EX_ASSIGN, nTarget, nOne);
			if (n >= 0) ps->pScript->pNodes[n].nAssignOp = nAssignOp;
			return n;
		}

		if (nOp != -1) {
			ScriptNextToken(ps);
			INT32 nChild = ScriptParseUnary(ps);
			if (nOp == EX_ADD) return nChild;
			return ScriptNewNode(ps, nOp, nChild, -1);
		}

		if (ScriptIsOp(ps, "(")) {
			ScriptNextToken(ps);
			INT32 n = ScriptParseComma(ps);
			if (!ScriptIsOp(ps, ")")) {
				ScriptError(ps, "missing ')'%s", NULL);
				return -1;
			}
			ScriptNextToken(ps);
			return n;
		}

		ScriptError(ps, "unexpected operator \"%s\"", ps->szTokOp);
		return -1;
	}

	if (ps->nTok == TOK_NUM) {
		INT32 n = ScriptNewNode(ps, EX_NUM, -1, -1);
		if (n >= 0) ps->pScript->pNodes[n].nValue = ps->nTokValue;
		ScriptNextToken(ps);
		return n;
	}

	if (ps->nTok == TOK_SYM) {
		INT32 n;
		if (ps->nTokValue >= 0x10000) {
			n = ScriptNewNode(ps, EX_TEMP, -1, -1);
			if (n >= 0) ps->pScript->pNodes[n].nValue = ps->nTokValue - 0x10000;
		} else {
			n = ScriptNewNode(ps, (INT32)ps->nTokValue, -1, -1);
		}
		ScriptNextToken(ps);
		return n;
	}

	if (ps->nTok == TOK_FUNC) {
		INT32 nOp = (INT32)ps->nTokValue;
		ScriptNextToken(ps);
		if (!ScriptIsOp(ps, "(")) {
			ScriptError(ps, "missing '(' after function%s", NULL);
			return -1;
		}
		ScriptNextToken(ps);
		INT32 nArg = ScriptParseComma(ps);
		if (!ScriptIsOp(ps, ")")) {
			ScriptError(ps, "missing ')'%s", NULL);
			return -1;
		}
		ScriptNextToken(ps);
		return ScriptNewNode(ps, nOp, nArg, -1);
	}

	if (ps->nTok == TOK_MEM) {
		INT32 nCpu = ps->nMemCpu, nSize = ps->nMemSize, nFlags = ps->nMemFlags;
		UINT64 nBase = ps->nMemBase, nLimit = ps->nMemLimit;

		ScriptNextToken(ps);
		INT32 nAddress = ScriptParseUnary(ps);
		INT32 n = ScriptNewNode(ps, EX_MEM, nAddress, -1);
		if (n >= 0) {
			CheatExpr* e = &ps->pScript->pNodes[n];
			e->nCpu = nCpu;
			e->nSize = nSize;
			e->nFlags = nFlags;
			e->nValue = nBase;
			e->nLimit = nLimit;

			// constant address outside of a cartridge region: drop the cheat now
			if (nLimit && nAddress >= 0 && ps->pScript->pNodes[nAddress].nOp == EX_NUM) {
				if (ps->pScript->pNodes[nAddress].nValue + nSize > nLimit) {
					ScriptError(ps, "cartridge address outside of the mapped rom%s", NULL);
				}
			}
		}
		return n;
	}

	if (ps->nTok == TOK_END) {
		ScriptError(ps, "unexpected end of expression%s", NULL);
	}

	return -1;
}

// postfix ++ / -- (temp0++)
static INT32 ScriptParseUnary(ScriptParser* ps)
{
	INT32 n = ScriptParsePrimary(ps);

	while (!ps->bError && (ScriptIsOp(ps, "++") || ScriptIsOp(ps, "--"))) {
		INT32 nOp = ScriptIsOp(ps, "++") ? EX_POSTINC : EX_POSTDEC;
		if (!ScriptIsLValue(ps, n)) return -1;
		ScriptNextToken(ps);
		n = ScriptNewNode(ps, nOp, n, -1);
	}

	return n;
}

struct ScriptBinaryOp {
	const char* pszOp;
	INT32 nOp;
};

// binary operator levels, lowest precedence first
static const ScriptBinaryOp ScriptLevels[][5] = {
	{ { "||", EX_LOR }, { NULL, 0 } },
	{ { "&&", EX_LAND }, { NULL, 0 } },
	{ { "|", EX_BOR }, { NULL, 0 } },
	{ { "^", EX_BXOR }, { NULL, 0 } },
	{ { "&", EX_BAND }, { NULL, 0 } },
	{ { "==", EX_EQ }, { "!=", EX_NE }, { NULL, 0 } },
	{ { "<", EX_LT }, { "<=", EX_LE }, { ">", EX_GT }, { ">=", EX_GE }, { NULL, 0 } },
	{ { "<<", EX_SHL }, { ">>", EX_SHR }, { NULL, 0 } },
	{ { "+", EX_ADD }, { "-", EX_SUB }, { NULL, 0 } },
	{ { "*", EX_MUL }, { "/", EX_DIV }, { "%", EX_MOD }, { NULL, 0 } },
};

#define SCRIPT_LEVELS	((INT32)(sizeof(ScriptLevels) / sizeof(ScriptLevels[0])))

static INT32 ScriptParseBinary(ScriptParser* ps, INT32 nLevel)
{
	if (nLevel >= SCRIPT_LEVELS) return ScriptParseUnary(ps);

	INT32 nLeft = ScriptParseBinary(ps, nLevel + 1);

	while (!ps->bError && ps->nTok == TOK_OP) {
		INT32 nOp = -1;
		for (INT32 i = 0; ScriptLevels[nLevel][i].pszOp; i++) {
			if (strcmp(ps->szTokOp, ScriptLevels[nLevel][i].pszOp) == 0) nOp = ScriptLevels[nLevel][i].nOp;
		}
		if (nOp == -1) break;

		ScriptNextToken(ps);
		INT32 nRight = ScriptParseBinary(ps, nLevel + 1);
		nLeft = ScriptNewNode(ps, nOp, nLeft, nRight);
	}

	return nLeft;
}

static INT32 ScriptParseAssign(ScriptParser* ps)
{
	static const ScriptBinaryOp AssignOps[] = {
		{ "=", EX_ASSIGN }, { "+=", EX_ADD }, { "-=", EX_SUB }, { "*=", EX_MUL }, { "/=", EX_DIV }, { "%=", EX_MOD },
		{ "<<=", EX_SHL }, { ">>=", EX_SHR }, { "&=", EX_BAND }, { "|=", EX_BOR }, { "^=", EX_BXOR }, { NULL, 0 }
	};

	INT32 nLeft = ScriptParseBinary(ps, 0);

	if (ps->bError || ps->nTok != TOK_OP) return nLeft;

	for (INT32 i = 0; AssignOps[i].pszOp; i++) {
		if (strcmp(ps->szTokOp, AssignOps[i].pszOp) == 0) {
			if (!ScriptIsLValue(ps, nLeft)) return -1;
			ScriptNextToken(ps);
			INT32 nRight = ScriptParseAssign(ps);
			INT32 n = ScriptNewNode(ps, EX_ASSIGN, nLeft, nRight);
			if (n >= 0) ps->pScript->pNodes[n].nAssignOp = AssignOps[i].nOp;
			return n;
		}
	}

	return nLeft;
}

static INT32 ScriptParseComma(ScriptParser* ps)
{
	INT32 nLeft = ScriptParseAssign(ps);

	while (!ps->bError && ScriptIsOp(ps, ",")) {
		ScriptNextToken(ps);
		INT32 nRight = ScriptParseAssign(ps);
		nLeft = ScriptNewNode(ps, EX_COMMA, nLeft, nRight);
	}

	return nLeft;
}

// returns the root node, or -1 with pszError filled in
static INT32 ScriptCompile(CheatScript* pScript, const char* pszExpression, char* pszError, INT32 nErrorLen)
{
	ScriptParser ps;
	memset(&ps, 0, sizeof(ps));
	ps.pScript = pScript;
	ps.p = pszExpression;
	ps.pszError = pszError;
	ps.nErrorLen = nErrorLen;

	ScriptNextToken(&ps);
	INT32 nRoot = ScriptParseComma(&ps);

	if (!ps.bError && ps.nTok != TOK_END) {
		ScriptError(&ps, "unexpected \"%s\"", ps.nTok == TOK_OP ? ps.szTokOp : "symbol");
	}

	if (!ps.bError && nRoot < 0) {
		ScriptError(&ps, "empty expression%s", NULL);
	}

	return ps.bError ? -1 : nRoot;
}

// Script evaluation

static void ScriptOpenCpu(INT32 nCpu)
{
	if (nCpu == nScriptOpenCPU) return;

	if (nScriptOpenCPU != -1) {
		cpus[nScriptOpenCPU].cpuconfig->close();
	}

	nScriptOpenCPU = nCpu;
	cpus[nCpu].cpuconfig->open(cpus[nCpu].nCPU);
}

static void ScriptCloseCpu()
{
	if (nScriptOpenCPU != -1) {
		cpus[nScriptOpenCPU].cpuconfig->close();
		nScriptOpenCPU = -1;
	}
}

// the cpu's read / write, or its logical / physical view for "lpb@" / "ppb@" when it has one
static void ScriptMemAccessors(CheatExpr* e, UINT8 (**ppRead)(UINT32), void (**ppWrite)(UINT32, UINT8), INT32* pbView)
{
	cheat_core* pCore = &cpus[e->nCpu];

	*ppRead = pCore->cpuconfig->read;
	*ppWrite = pCore->cpuconfig->write;
	*pbView = 0;

	if ((e->nFlags & EXMEM_LOGICAL) && pCore->read_logical && pCore->write_logical) {
		*ppRead = pCore->read_logical;
		*ppWrite = pCore->write_logical;
		*pbView = 1;
	} else if ((e->nFlags & EXMEM_PHYSICAL) && pCore->read_physical && pCore->write_physical) {
		*ppRead = pCore->read_physical;
		*ppWrite = pCore->write_physical;
		*pbView = 1;
	} else if (e->nFlags & EXMEM_OPCODE) {
		// same address space as the cpu's read / write, so the usual address mirroring applies
		if (pCore->read_opcode) *ppRead = pCore->read_opcode;
		if (pCore->write_opcode) *ppWrite = pCore->write_opcode;
	} else if ((e->nFlags & (EXMEM_LOGICAL | EXMEM_PHYSICAL)) == 0) {
		// "pb@": the data side, when the cpu keeps it apart from its opcodes
		if (pCore->read_data) *ppRead = pCore->read_data;
		if (pCore->write_data) *ppWrite = pCore->write_data;
	}
}

static INT32 ScriptMemAddress(CheatExpr* e, UINT64 nAddress, INT32 bView, UINT32* pnAddress)
{
	if (e->nLimit) {
		if (nAddress + e->nSize > e->nLimit) return 1;
		nAddress += e->nValue;
	}

	if (e->nFlags & EXMEM_BITADDRESS) nAddress >>= 3;

	// a logical / physical view handles its own address space
	UINT64 nMemSize = bView ? 0 : cpus[e->nCpu].cpuconfig->nMemorySize;

	if (nMemSize && ((nMemSize + 1) & nMemSize) == 0) {
		// all bits set (0xffffffff, mips3's 0x1fffffff): a mask, the core works out the address itself
	} else if (nMemSize && (nMemSize & (nMemSize - 1)) == 0) {
		nAddress &= nMemSize - 1;	// mirror into the address bus (68k etc.)
	} else if (nMemSize && nAddress >= nMemSize) {
		return 1;
	}

	*pnAddress = (UINT32)nAddress;
	return 0;
}

static UINT64 ScriptMemRead(CheatExpr* e, UINT64 nAddress)
{
	UINT8 (*pRead)(UINT32);
	void (*pWrite)(UINT32, UINT8);
	INT32 bView;
	ScriptMemAccessors(e, &pRead, &pWrite, &bView);

	UINT32 nAddr;
	if (ScriptMemAddress(e, nAddress, bView, &nAddr)) return 0;

	ScriptOpenCpu(e->nCpu);

	UINT64 nValue = 0;
	for (INT32 i = 0; i < e->nSize; i++) {
		UINT64 nByte = pRead(nAddr + i);
		if (e->nFlags & EXMEM_BIGENDIAN) {
			nValue = (nValue << 8) | nByte;
		} else {
			nValue |= nByte << (i * 8);
		}
	}

	return nValue;
}

static void ScriptMemWrite(CheatExpr* e, UINT64 nAddress, UINT64 nValue)
{
	UINT8 (*pRead)(UINT32);
	void (*pWrite)(UINT32, UINT8);
	INT32 bView;
	ScriptMemAccessors(e, &pRead, &pWrite, &bView);

	UINT32 nAddr;
	if (ScriptMemAddress(e, nAddress, bView, &nAddr)) return;

	ScriptOpenCpu(e->nCpu);

	for (INT32 i = 0; i < e->nSize; i++) {
		INT32 nShift = (e->nFlags & EXMEM_BIGENDIAN) ? ((e->nSize - 1 - i) * 8) : (i * 8);
		pWrite(nAddr + i, (UINT8)(nValue >> nShift));
	}
}

static UINT64 ScriptToBcd(UINT64 nValue)
{
	UINT64 nResult = 0;
	for (INT32 nShift = 0; nValue && nShift < 64; nShift += 4) {
		nResult |= (nValue % 10) << nShift;
		nValue /= 10;
	}
	return nResult;
}

static UINT64 ScriptFromBcd(UINT64 nValue)
{
	UINT64 nResult = 0, nMultiplier = 1;
	for (; nValue; nValue >>= 4) {
		nResult += (nValue & 0x0f) * nMultiplier;
		nMultiplier *= 10;
	}
	return nResult;
}

static UINT64 ScriptBinary(INT32 nOp, UINT64 a, UINT64 b)
{
	switch (nOp) {
		case EX_MUL:  return a * b;
		case EX_DIV:  return b ? a / b : 0;
		case EX_MOD:  return b ? a % b : 0;
		case EX_ADD:  return a + b;
		case EX_SUB:  return a - b;
		case EX_SHL:  return (b < 64) ? (a << b) : 0;
		case EX_SHR:  return (b < 64) ? (a >> b) : 0;
		case EX_LT:   return a < b;
		case EX_LE:   return a <= b;
		case EX_GT:   return a > b;
		case EX_GE:   return a >= b;
		case EX_EQ:   return a == b;
		case EX_NE:   return a != b;
		case EX_BAND: return a & b;
		case EX_BXOR: return a ^ b;
		case EX_BOR:  return a | b;
	}
	return 0;
}

static UINT64 ScriptEval(CheatScript* s, INT32 n)
{
	if (n < 0) return 0;

	CheatExpr* e = &s->pNodes[n];

	switch (e->nOp) {
		case EX_NUM:      return e->nValue;
		case EX_PARAM:    return s->nParam;
		case EX_FRAME:    return nScriptFrame;
		case EX_ARGINDEX: return nScriptArgIndex;
		case EX_TEMP:     return s->pTemp[e->nValue];
		case EX_MEM:      return ScriptMemRead(e, ScriptEval(s, e->nLeft));
		case EX_NEG:      return (UINT64)0 - ScriptEval(s, e->nLeft);
		case EX_LNOT:     return !ScriptEval(s, e->nLeft);
		case EX_BNOT:     return ~ScriptEval(s, e->nLeft);
		case EX_TOBCD:    return ScriptToBcd(ScriptEval(s, e->nLeft));
		case EX_FROMBCD:  return ScriptFromBcd(ScriptEval(s, e->nLeft));
		case EX_LAND:     return ScriptEval(s, e->nLeft) ? (ScriptEval(s, e->nRight) != 0) : 0;
		case EX_LOR:      return ScriptEval(s, e->nLeft) ? 1 : (ScriptEval(s, e->nRight) != 0);

		case EX_COMMA:
			ScriptEval(s, e->nLeft);
			return ScriptEval(s, e->nRight);

		case EX_POSTINC:
		case EX_POSTDEC: {
			CheatExpr* pTarget = &s->pNodes[e->nLeft];
			UINT64 nOld;

			if (pTarget->nOp == EX_MEM) {
				UINT64 nAddress = ScriptEval(s, pTarget->nLeft);
				nOld = ScriptMemRead(pTarget, nAddress);
				ScriptMemWrite(pTarget, nAddress, (e->nOp == EX_POSTINC) ? nOld + 1 : nOld - 1);
			} else {
				nOld = s->pTemp[pTarget->nValue];
				s->pTemp[pTarget->nValue] = (e->nOp == EX_POSTINC) ? nOld + 1 : nOld - 1;
			}

			return nOld;
		}

		case EX_ASSIGN: {
			CheatExpr* pTarget = &s->pNodes[e->nLeft];
			UINT64 nAddress = 0;

			// the address is evaluated once, so "pb@(temp0+1) += 1" works as expected
			if (pTarget->nOp == EX_MEM) nAddress = ScriptEval(s, pTarget->nLeft);

			UINT64 nValue = ScriptEval(s, e->nRight);

			if (e->nAssignOp != EX_ASSIGN) {
				UINT64 nOld = (pTarget->nOp == EX_MEM) ? ScriptMemRead(pTarget, nAddress) : s->pTemp[pTarget->nValue];
				nValue = ScriptBinary(e->nAssignOp, nOld, nValue);
			}

			if (pTarget->nOp == EX_MEM) {
				ScriptMemWrite(pTarget, nAddress, nValue);
			} else {
				s->pTemp[pTarget->nValue] = nValue;
			}

			return nValue;
		}
	}

	return ScriptBinary(e->nOp, ScriptEval(s, e->nLeft), ScriptEval(s, e->nRight));
}

static void ScriptOutput(CheatScript* s, CheatScriptEntry* pEntry)
{
	UINT64 nValues[64];
	INT32 nValueCount = 0;

	for (INT32 i = 0; i < pEntry->nArgs; i++) {
		for (INT32 j = 0; j < pEntry->pArgCount[i] && nValueCount < 64; j++) {
			nScriptArgIndex = j;
			nValues[nValueCount++] = ScriptEval(s, pEntry->pArgExpr[i]);
		}
	}
	nScriptArgIndex = 0;

	char szLine[256];
	INT32 nLen = 0, nValue = 0;
	const char* f = pEntry->pszFormat;

	while (*f && nLen < (INT32)sizeof(szLine) - 1) {
		if (*f != '%') {
			szLine[nLen++] = *f++;
			continue;
		}

		if (f[1] == '%') {
			szLine[nLen++] = '%';
			f += 2;
			continue;
		}

		// copy "%[flags][width][.precision]conv", drop any length modifiers
		char szSpec[32];
		INT32 nSpec = 0;
		szSpec[nSpec++] = *f++;
		while (*f && strchr("-+ #0123456789.", *f) && nSpec < 24) szSpec[nSpec++] = *f++;
		while (*f && strchr("hlLqjzt", *f)) f++;
		if (*f == 0) break;

		char cConv = *f++;
		szSpec[nSpec++] = cConv;
		szSpec[nSpec] = 0;

		UINT64 v = (nValue < nValueCount) ? nValues[nValue++] : 0;
		char szPart[64];

		switch (cConv) {
			case 'd': case 'i':
				snprintf(szPart, sizeof(szPart), szSpec, (INT32)v);
				break;
			case 'u': case 'x': case 'X': case 'o':
				snprintf(szPart, sizeof(szPart), szSpec, (UINT32)v);
				break;
			case 'c':
				snprintf(szPart, sizeof(szPart), szSpec, (v >= 0x20 && v < 0x7f) ? (INT32)v : '?');
				break;
			default:
				szPart[0] = 0;
				break;
		}

		for (INT32 i = 0; szPart[i] && nLen < (INT32)sizeof(szLine) - 1; i++) {
			szLine[nLen++] = szPart[i];
		}
	}
	szLine[nLen] = 0;

	INT32 nOutLen = strlen(szScriptOutput);
	INT32 nRoom = (INT32)sizeof(szScriptOutput) - 1 - nOutLen;

	if (nOutLen && nRoom > 3) {
		strcat(szScriptOutput, " | ");
		nRoom -= 3;
	}
	if (nRoom > 0) {
		strncat(szScriptOutput, szLine, nRoom);
	}
}

static void ScriptExecute(CheatScript* s, INT32 nState)
{
	CheatScriptList* pList = &s->List[nState];

	for (INT32 i = 0; i < pList->nCount; i++) {
		CheatScriptEntry* pEntry = &pList->pEntry[i];

		if (pEntry->nCondition >= 0 && ScriptEval(s, pEntry->nCondition) == 0) continue;

		if (pEntry->nType == SCRIPT_ENTRY_ACTION) {
			ScriptEval(s, pEntry->nExpression);
		} else {
			ScriptOutput(s, pEntry);
		}
	}
}

// Script building

CheatScript* CheatScriptCreate(INT32 nTempVariables)
{
	CheatScript* s = (CheatScript*)malloc(sizeof(CheatScript));
	if (s == NULL) return NULL;

	memset(s, 0, sizeof(CheatScript));

	if (nTempVariables < 10) nTempVariables = 10;
	if (nTempVariables > 1024) nTempVariables = 1024;

	s->nTemps = nTempVariables;
	s->pTemp = (UINT64*)calloc(nTempVariables, sizeof(UINT64));

	if (s->pTemp == NULL) {
		free(s);
		return NULL;
	}

	return s;
}

void CheatScriptFree(CheatScript* s)
{
	if (s == NULL) return;

	for (INT32 i = 0; i < CHEAT_SCRIPT_STATES; i++) {
		for (INT32 j = 0; j < s->List[i].nCount; j++) {
			CheatScriptEntry* pEntry = &s->List[i].pEntry[j];
			free(pEntry->pszFormat);
			free(pEntry->pArgExpr);
			free(pEntry->pArgCount);
		}
		free(s->List[i].pEntry);
	}

	free(s->pNodes);
	free(s->pTemp);
	free(s->pOptionValue);
	free(s);
}

static CheatScriptEntry* ScriptNewEntry(CheatScript* s, INT32 nState)
{
	if (nState < 0 || nState >= CHEAT_SCRIPT_STATES) return NULL;

	CheatScriptList* pList = &s->List[nState];

	if (pList->nCount >= pList->nAlloc) {
		INT32 nNewAlloc = pList->nAlloc ? pList->nAlloc * 2 : 4;
		CheatScriptEntry* pNew = (CheatScriptEntry*)realloc(pList->pEntry, nNewAlloc * sizeof(CheatScriptEntry));
		if (pNew == NULL) return NULL;
		pList->pEntry = pNew;
		pList->nAlloc = nNewAlloc;
	}

	CheatScriptEntry* pEntry = &pList->pEntry[pList->nCount++];
	memset(pEntry, 0, sizeof(CheatScriptEntry));
	pEntry->nCondition = -1;
	pEntry->nExpression = -1;

	return pEntry;
}

static INT32 ScriptCompileCondition(CheatScript* s, const char* pszCondition, INT32* pnNode, char* pszError, INT32 nErrorLen)
{
	*pnNode = -1;

	if (pszCondition == NULL) return 0;

	const char* p = pszCondition;
	while (*p && isspace((UINT8)*p)) p++;
	if (*p == 0) return 0;

	*pnNode = ScriptCompile(s, pszCondition, pszError, nErrorLen);

	return (*pnNode < 0) ? 1 : 0;
}

INT32 CheatScriptAddAction(CheatScript* s, INT32 nState, const char* pszCondition, const char* pszExpression, char* pszError, INT32 nErrorLen)
{
	INT32 nCondition, nExpression;

	if (ScriptCompileCondition(s, pszCondition, &nCondition, pszError, nErrorLen)) return 1;

	nExpression = ScriptCompile(s, pszExpression ? pszExpression : "", pszError, nErrorLen);
	if (nExpression < 0) return 1;

	CheatScriptEntry* pEntry = ScriptNewEntry(s, nState);
	if (pEntry == NULL) return 1;

	pEntry->nType = SCRIPT_ENTRY_ACTION;
	pEntry->nCondition = nCondition;
	pEntry->nExpression = nExpression;

	return 0;
}

INT32 CheatScriptAddOutput(CheatScript* s, INT32 nState, const char* pszCondition, const char* pszFormat, char* pszError, INT32 nErrorLen)
{
	INT32 nCondition;

	if (ScriptCompileCondition(s, pszCondition, &nCondition, pszError, nErrorLen)) return 1;

	CheatScriptEntry* pEntry = ScriptNewEntry(s, nState);
	if (pEntry == NULL) return 1;

	pEntry->nType = SCRIPT_ENTRY_OUTPUT;
	pEntry->nCondition = nCondition;
	pEntry->pszFormat = strdup(pszFormat ? pszFormat : "");

	return 0;
}

// adds an argument to the last output of the state
INT32 CheatScriptAddArgument(CheatScript* s, INT32 nState, INT32 nCount, const char* pszExpression, char* pszError, INT32 nErrorLen)
{
	if (nState < 0 || nState >= CHEAT_SCRIPT_STATES || s->List[nState].nCount == 0) return 1;

	CheatScriptEntry* pEntry = &s->List[nState].pEntry[s->List[nState].nCount - 1];
	if (pEntry->nType != SCRIPT_ENTRY_OUTPUT) return 1;

	INT32 nExpression = ScriptCompile(s, pszExpression ? pszExpression : "", pszError, nErrorLen);
	if (nExpression < 0) return 1;

	INT32* pNewExpr = (INT32*)realloc(pEntry->pArgExpr, (pEntry->nArgs + 1) * sizeof(INT32));
	if (pNewExpr == NULL) return 1;
	pEntry->pArgExpr = pNewExpr;

	INT32* pNewCount = (INT32*)realloc(pEntry->pArgCount, (pEntry->nArgs + 1) * sizeof(INT32));
	if (pNewCount == NULL) return 1;
	pEntry->pArgCount = pNewCount;

	pEntry->pArgExpr[pEntry->nArgs] = nExpression;
	pEntry->pArgCount[pEntry->nArgs] = (nCount < 1) ? 1 : ((nCount > 64) ? 64 : nCount);
	pEntry->nArgs++;

	return 0;
}

INT32 CheatScriptHasState(CheatScript* s, INT32 nState)
{
	if (nState < 0 || nState >= CHEAT_SCRIPT_STATES) return 0;

	return s->List[nState].nCount ? 1 : 0;
}

void CheatScriptSetOptionValue(CheatScript* s, INT32 nOption, UINT64 nValue)
{
	if (nOption < 0 || nOption >= CHEAT_MAX_OPTIONS) return;

	if (nOption >= s->nOptionValues) {
		INT32 nNewCount = nOption + 16;
		if (nNewCount > CHEAT_MAX_OPTIONS) nNewCount = CHEAT_MAX_OPTIONS;
		UINT64* pNew = (UINT64*)realloc(s->pOptionValue, nNewCount * sizeof(UINT64));
		if (pNew == NULL) return;
		memset(pNew + s->nOptionValues, 0, (nNewCount - s->nOptionValues) * sizeof(UINT64));
		s->pOptionValue = pNew;
		s->nOptionValues = nNewCount;
	}

	s->pOptionValue[nOption] = nValue;
}

// Works out how the cheat behaves, following MAME's rules
INT32 CheatScriptFinish(CheatScript* s, INT32 bHasParameter)
{
	INT32 bOn = CheatScriptHasState(s, CHEAT_SCRIPT_ON);
	INT32 bOff = CheatScriptHasState(s, CHEAT_SCRIPT_OFF);
	INT32 bRun = CheatScriptHasState(s, CHEAT_SCRIPT_RUN);
	INT32 bChange = CheatScriptHasState(s, CHEAT_SCRIPT_CHANGE);

	if (!bOn && !bOff && !bRun && !bChange) {
		s->nMode = CHEAT_SCRIPT_MODE_TEXT;
	} else if (bHasParameter) {
		s->nMode = (bOff || bRun) ? CHEAT_SCRIPT_MODE_PARAM : CHEAT_SCRIPT_MODE_ONESHOT_PARAM;
	} else {
		s->nMode = (bOff || bRun) ? CHEAT_SCRIPT_MODE_ONOFF : CHEAT_SCRIPT_MODE_ONESHOT;
	}

	return s->nMode;
}

static UINT64 ScriptOptionValue(CheatScript* s, INT32 nOption)
{
	return (nOption >= 0 && nOption < s->nOptionValues) ? s->pOptionValue[nOption] : 0;
}

// Called from CheatEnable(), the scripts themselves run from CheatApply() at the start of the next frame
static void ScriptSelectOption(CheatInfo* pCheat, INT32 nOption)
{
	CheatScript* s = pCheat->pScript;

	if (s->nMode == CHEAT_SCRIPT_MODE_TEXT) return;

	if (nOption <= 0) {
		if (pCheat->nCurrent > 0) {
			if (s->bPendingOn) {
				// never got to run, so there's nothing to undo
				s->bPendingOn = 0;
			} else if (s->nMode == CHEAT_SCRIPT_MODE_ONOFF || s->nMode == CHEAT_SCRIPT_MODE_PARAM) {
				s->bPendingOff = 1;
			}
		}
		s->bPendingChange = 0;
		s->bPendingOneShot = 0;
		pCheat->nCurrent = 0;
		pCheat->nStatus = 0;
		return;
	}

	if (pCheat->pOption[nOption] == NULL || nOption == pCheat->nCurrent) return;

	s->nParam = ScriptOptionValue(s, nOption);

	switch (s->nMode) {
		case CHEAT_SCRIPT_MODE_ONESHOT:
		case CHEAT_SCRIPT_MODE_ONESHOT_PARAM:
			s->bPendingOneShot = 1;
			break;

		case CHEAT_SCRIPT_MODE_ONOFF:
		case CHEAT_SCRIPT_MODE_PARAM:
			if (pCheat->nCurrent == 0) {
				s->bPendingOn = 1;
				s->bPendingChange = 0;
			} else if (!s->bPendingOn) {
				s->bPendingChange = 1;
			}
			break;
	}

	pCheat->nCurrent = nOption;
	pCheat->nStatus = 2;
}

static INT32 ScriptCheatIsBusy(CheatInfo* pCheat)
{
	CheatScript* s = pCheat->pScript;

	if (s->bPendingOn || s->bPendingOff || s->bPendingChange || s->bPendingOneShot) return 1;

	return (pCheat->nCurrent > 0 && (s->nMode == CHEAT_SCRIPT_MODE_ONOFF || s->nMode == CHEAT_SCRIPT_MODE_PARAM));
}

#if defined (BUILD_WIN32) || defined (BUILD_QT)
extern INT32 VidSNewTinyMsg(const TCHAR* pText, INT32 nRGB = 0, INT32 nDuration = 0, INT32 nPriority = 5);
#endif

void (*pCheatScriptOutputCallback)(const char* pszText) = NULL;

static void ScriptApply()
{
	INT32 bChanged = 0;

	szScriptOutput[0] = 0;

	for (CheatInfo* pCheat = pCheatInfo; pCheat; pCheat = pCheat->pNext) {
		CheatScript* s = pCheat->pScript;
		if (s == NULL) continue;

		if (s->bPendingOff) {
			s->bPendingOff = 0;
			ScriptExecute(s, CHEAT_SCRIPT_OFF);
		}

		if (s->bPendingOneShot) {
			s->bPendingOneShot = 0;
			ScriptExecute(s, CHEAT_SCRIPT_ON);
			ScriptExecute(s, CHEAT_SCRIPT_CHANGE);

			// done, back to "Disabled" so it can be set again
			pCheat->nCurrent = 0;
			pCheat->nStatus = 0;
			bChanged = 1;
			continue;
		}

		if (s->bPendingOn) {
			s->bPendingOn = 0;
			ScriptExecute(s, CHEAT_SCRIPT_ON);
		}

		if (s->bPendingChange) {
			s->bPendingChange = 0;
			ScriptExecute(s, CHEAT_SCRIPT_CHANGE);
		}

		if (pCheat->nCurrent > 0 && (s->nMode == CHEAT_SCRIPT_MODE_ONOFF || s->nMode == CHEAT_SCRIPT_MODE_PARAM)) {
			ScriptExecute(s, CHEAT_SCRIPT_RUN);
		}
	}

	ScriptCloseCpu();

	if (szScriptOutput[0] && pCheatScriptOutputCallback) {
		pCheatScriptOutputCallback(szScriptOutput);
	} else if (szScriptOutput[0]) {
#if defined (BUILD_WIN32) || defined (BUILD_QT)
		TCHAR szMessage[512];
		INT32 i;
		for (i = 0; szScriptOutput[i] && i < 511; i++) szMessage[i] = (UINT8)szScriptOutput[i];
		szMessage[i] = 0;
		VidSNewTinyMsg(szMessage, 0, 5, 5);
#endif
	}

	if (bChanged) CheatUpdate();
}

INT32 CheatUpdate()
{
	bCheatsEnabled = false;

	if (bCheatsAllowed) {
		CheatInfo* pCurrentCheat = pCheatInfo;
		CheatAddressInfo* pAddressInfo;

		while (pCurrentCheat) {
			if (pCurrentCheat->pScript) {
				if (ScriptCheatIsBusy(pCurrentCheat)) {
					bCheatsEnabled = true;
				}
			} else if (pCurrentCheat->nStatus > 1) {
				pAddressInfo = pCurrentCheat->pOption[pCurrentCheat->nCurrent]->AddressInfo;
				if (pAddressInfo->nAddress) {
					bCheatsEnabled = true;
				}
			}
			pCurrentCheat = pCurrentCheat->pNext;
		}
	}

	return 0;
}

static void NESCheatDisable(CheatInfo* pCurrentCheat, INT32 nCheat)
{
	// Deactivate old option (if any)
	CheatAddressInfo* pAddressInfo = pCurrentCheat->pOption[pCurrentCheat->nCurrent]->AddressInfo;

	while (pAddressInfo->nAddress) {
		if (HW_NES) {
			// Disable Game Genie code
			bprintf(0, _T("NES-Cheat #%d, option #%d: "), nCheat, pCurrentCheat->nCurrent);
			if (nes_remove_cheat) nes_remove_cheat(pAddressInfo->szGenieCode);
		}
		pAddressInfo++;
	}
}

INT32 CheatEnable(INT32 nCheat, INT32 nOption) // -1 / 0 - disable
{
	INT32 nCurrentCheat = 0;
	CheatInfo* pCurrentCheat = pCheatInfo;
	CheatAddressInfo* pAddressInfo;
	INT32 nOpenCPU = -1;

	if (!bCheatsAllowed) {
		return 1;
	}

	if (nOption >= CHEAT_MAX_OPTIONS) {
		return 1;
	}

	cheat_ptr = &cpus[0]; // first cpu...
	cheat_subptr = cheat_ptr->cpuconfig;

	while (pCurrentCheat && nCurrentCheat <= nCheat) {
		if (nCurrentCheat == nCheat && pCurrentCheat->pScript) { // MAME xml cheat
			ScriptSelectOption(pCurrentCheat, nOption);
			break;
		}

		if (nCurrentCheat == nCheat) { // Cheat found, let's process it.
			INT32 deactivate = 0;

			if (nOption == -1 || nOption == 0) {
				nOption = pCurrentCheat->nDefault;
				deactivate = 1;
			}

			// Return OK if the cheat is already active with the same option
			if (pCurrentCheat->nCurrent == nOption) {
				return 0;
			}

			if (HW_NES && pCurrentCheat->nCurrent != nOption) {
				// NES: going from one option to the next in a list, must deactivate
				// previous option before selecting the next, unless we're coming from default.
				NESCheatDisable(pCurrentCheat, nCheat);
			}

			if (deactivate) { // disable cheat option
				if (pCurrentCheat->nType != 1) {
					nOption = pCurrentCheat->nCurrent; // Set to the first option as there is no addressinfo associated with default (disabled) cheat entry. -dink

					// Deactivate old option (if any)
					pAddressInfo = pCurrentCheat->pOption[nOption]->AddressInfo;

					while (pAddressInfo->nAddress) {
						if (pAddressInfo->nCPU != nOpenCPU) {

							if (nOpenCPU != -1) {
								cheat_subptr->close();
							}

							nOpenCPU = pAddressInfo->nCPU;
							cheat_ptr = &cpus[nOpenCPU];
							cheat_subptr = cheat_ptr->cpuconfig;
							cheat_subptr->open(cheat_ptr->nCPU);
						}

						if (pCurrentCheat->bRestoreOnDisable && !pAddressInfo->bRelAddress) {
							// Write back original values to memory
							bprintf(0, _T("Cheat #%d, option #%d. action: "), nCheat, nOption);
							bprintf(0, _T("Undo cheat @ 0x%X -> 0x%X.\n"), pAddressInfo->nAddress, pAddressInfo->nOriginalValue);
							cheat_subptr->write(pAddressInfo->nAddress, pAddressInfo->nOriginalValue);
						}
						pAddressInfo++;
					}
					nOption = 0; // Set back to 0 (see above line: nOption = 1;)
				}
			} else { // activate cheat option
				pAddressInfo = pCurrentCheat->pOption[nOption]->AddressInfo;

				while (pAddressInfo->nAddress) {
					if (pAddressInfo->nCPU != nOpenCPU) {
						if (nOpenCPU != -1) {
							cheat_subptr->close();
						}

						nOpenCPU = pAddressInfo->nCPU;
						cheat_ptr = &cpus[nOpenCPU];
						cheat_subptr = cheat_ptr->cpuconfig;
						cheat_subptr->open(cheat_ptr->nCPU);
					}

					pCurrentCheat->bModified = 0;

					if (HW_NES) {
						bprintf(0, _T("NES-Cheat #%d, option #%d: "), nCheat, nOption);
						if (nes_add_cheat) nes_add_cheat(pAddressInfo->szGenieCode, nCheat);
					} else {
						// Prefill data
						if (pCurrentCheat->nPrefillMode) {
							UINT8 nPrefill = 0x00;
							switch (pCurrentCheat->nPrefillMode) {
								case 1: nPrefill = 0xff; break;
								case 2: nPrefill = 0x00; break;
								case 3: nPrefill = 0x01; break;
							}
							cheat_subptr->write(pAddressInfo->nAddress, nPrefill);
						}

						// Copy the original values
						pAddressInfo->nOriginalValue = cheat_subptr->read(pAddressInfo->nAddress);

						bprintf(0, _T("Cheat #%d, option #%d. action: "), nCheat, nOption);

						if (pCurrentCheat->bWatchMode) {
							bprintf(0, _T("Watch memory @ 0x%X (0x%X)\n"), pAddressInfo->nAddress, pAddressInfo->nOriginalValue);
						} else
							if (pCurrentCheat->bOneShot) {
								bprintf(0, _T("Apply cheat @ 0x%X -> 0x%X. (Before 0x%X - One-Shot mode)\n"), pAddressInfo->nAddress, pAddressInfo->nValue, pAddressInfo->nOriginalValue);
								pCurrentCheat->bOneShot = 3; // re-load the one-shot frame counter
							} else {
								if (pAddressInfo->bRelAddress) {
									const TCHAR nBits[4][8] = { { _T("8-bit") }, { _T("16-bit") }, { _T("24-bit") }, { _T("32-bit") } };
									if (pAddressInfo->nMultiByte) {
										bprintf(0, _T("Apply cheat @ %s pointer ([0x%X] + 0x%x + %x) -> 0x%X.\n"), nBits[pAddressInfo->nRelAddressBits & 3], pAddressInfo->nAddress, pAddressInfo->nRelAddressOffset, pAddressInfo->nMultiByte, pAddressInfo->nValue);
									} else {
										bprintf(0, _T("Apply cheat @ %s pointer ([0x%X] + 0x%x) -> 0x%X.\n"), nBits[pAddressInfo->nRelAddressBits & 3], pAddressInfo->nAddress, pAddressInfo->nRelAddressOffset, pAddressInfo->nValue);
									}
								} else {
									// normal cheat
									bprintf(0, _T("Apply cheat @ 0x%X -> 0x%X. (Undo 0x%X)\n"), pAddressInfo->nAddress, pAddressInfo->nValue, pAddressInfo->nOriginalValue);
								}
							}
						if (pCurrentCheat->bWaitForModification == 1)
							bprintf(0, _T(" - Triggered by: Waiting for modification!\n"));
						if (pCurrentCheat->bWaitForModification == 2)
							bprintf(0, _T(" - Triggered by: Waiting for Match memory with extended!\n"));

						if (pCurrentCheat->nType != 0) { // not cheat.dat
							if (pAddressInfo->nCPU != nOpenCPU) {
								if (nOpenCPU != -1) {
									cheat_subptr->close();
								}

								nOpenCPU = pAddressInfo->nCPU;
								cheat_ptr = &cpus[nOpenCPU];
								cheat_subptr = cheat_ptr->cpuconfig;
								cheat_subptr->open(cheat_ptr->nCPU);
							}

							if (!pCurrentCheat->bWatchMode && !pCurrentCheat->bWaitForModification && !pAddressInfo->bRelAddress) {
								// Activate the cheat
								cheat_subptr->write(pAddressInfo->nAddress, pAddressInfo->nValue);
							}
						}
					}

					pAddressInfo++;
				}
			}

			// Set cheat status and active option
			if (pCurrentCheat->nType != 1) {
				pCurrentCheat->nCurrent = nOption;
			}
			if (pCurrentCheat->nType == 0) {
				pCurrentCheat->nStatus = 2;
			}
			if (pCurrentCheat->nType == 2) {
				pCurrentCheat->nStatus = 1;
			}

			break;
		}
		pCurrentCheat = pCurrentCheat->pNext;
		nCurrentCheat++;
	}

	if (nOpenCPU != -1) {
		cheat_subptr->close();
	}

	CheatUpdate();

	if (nCurrentCheat == nCheat && pCurrentCheat) {
		return 0;
	}

	return 1;
}

INT32 CheatApply()
{
	if (bBurnRunAheadFrame) {
		return 0;
	}

	nScriptFrame++;

	if (!bCheatsEnabled) {
		return 0;
	}

	if (HW_NES) { // NES cheats use Game Genie codes, only the xml scripts run here
		ScriptApply();
		return 0;
	}

	INT32 nOpenCPU = -1;
	INT32 nCurrentCheat = 0;

	CheatInfo* pCurrentCheat = pCheatInfo;
	CheatAddressInfo* pAddressInfo;
	while (pCurrentCheat) {
		if (pCurrentCheat->nStatus > 1 && pCurrentCheat->pScript == NULL) {
			pAddressInfo = pCurrentCheat->pOption[pCurrentCheat->nCurrent]->AddressInfo;

			while (pAddressInfo->nAddress) {

				if (pAddressInfo->nCPU != nOpenCPU) {
					if (nOpenCPU != -1) {
						cheat_subptr->close();
					}

					nOpenCPU = pAddressInfo->nCPU;
					cheat_ptr = &cpus[nOpenCPU];
					cheat_subptr = cheat_ptr->cpuconfig;
					cheat_subptr->open(cheat_ptr->nCPU);
				}

				if (pCurrentCheat->bWatchMode) {
					// Watch address mode, Win32-only for now.
#if defined (BUILD_WIN32)
					pAddressInfo->nOriginalValue = cheat_subptr->read(pAddressInfo->nAddress);
					wchar_t framestring[32];
					swprintf(framestring, L"%X", pAddressInfo->nOriginalValue);
					VidSNewTinyMsg(framestring, 0, 5, 5);
#elif defined (BUILD_QT)
					pAddressInfo->nOriginalValue = cheat_subptr->read(pAddressInfo->nAddress);
					char framestring[32];
					snprintf(framestring, sizeof(framestring), "%X", pAddressInfo->nOriginalValue);
					VidSNewTinyMsg(framestring, 0, 5, 5);
#endif
				} else {
					// update the cheat
					if (pCurrentCheat->bWaitForModification == 1 && pCurrentCheat->bModified == 0) {
						UINT32 nValNow = cheat_subptr->read(pAddressInfo->nAddress);
						if (nValNow != pAddressInfo->nOriginalValue) {
							bprintf(0, _T(" - Address modified! previous = %X now = %X\n"),pAddressInfo->nOriginalValue, nValNow);
							// the write happens next iteration of CheatApply();
							pCurrentCheat->bModified = 1;
							pAddressInfo->nOriginalValue = pAddressInfo->nValue;
						}
					} else
					if (pCurrentCheat->bWaitForModification == 2 && pCurrentCheat->bModified == 0) {
						UINT32 nValNow = cheat_subptr->read(pAddressInfo->nAddress);
						if (nValNow == pAddressInfo->nExtended) {
							bprintf(0, _T(" - Address Matched! previous = %X now = %X\n"),pAddressInfo->nOriginalValue, nValNow);
							// the write happens next iteration of CheatApply();
							pCurrentCheat->bModified = 1;
							pAddressInfo->nOriginalValue = pAddressInfo->nValue;
						}
					} else {
						// Write the value.
						if (pAddressInfo->bRelAddress) {
							// Cheat with relative address (pointer @ address + offset)  see cheat.dat entries ":rdft2:" or ":dreamwld:")
							UINT32 addr = 0;

							for (INT32 i = 0; i < (pAddressInfo->nRelAddressBits + 1); i++) {
								if (cheat_subptr->nAddressFlags & 3) { // big endian
									addr |= cheat_subptr->read(pAddressInfo->nAddress + (pAddressInfo->nRelAddressBits - i)) << (i * 8);
								} else {
									addr |= cheat_subptr->read(pAddressInfo->nAddress + i) << (i * 8);
								}
							}
							//bprintf(0, _T("relative cheat write %x -> %x\n"), addr + pAddressInfo->nMultiByte + pAddressInfo->nRelAddressOffset, pAddressInfo->nValue);
							cheat_subptr->write(addr + pAddressInfo->nMultiByte + pAddressInfo->nRelAddressOffset, pAddressInfo->nValue);
						} else {
							// Normal cheat write
							INT32 addressXor = 0;
							if (cheat_subptr->nAddressFlags & MB_CHEAT_ENDI_SWAP) {
								// LE CPU's Require address swaps with multi-byte writes (tms34xxx, v60)
								// (because cheat loader (burner/conc.cpp) stores everything in BE format)
								if (pAddressInfo->nTotalByte > 1) {
									addressXor = ((cheat_subptr->nAddressFlags & 0x30) == 32) ? 3 : 1;
								}
							}

							//bprintf(0, _T("byte size %x  byte number %x.\n"), pAddressInfo->nTotalByte, pAddressInfo->nMultiByte);
							//bprintf(0, _T("address/value:  %x  %x  (xor: %x)\n"), pAddressInfo->nAddress, pAddressInfo->nValue, addressXor);

							UINT8 byteToWrite = pAddressInfo->nValue;

							if (pCurrentCheat->bWriteWithMask) {
								//bprintf(0, _T("write with mask!  %x\n"), pAddressInfo->nMask);
								byteToWrite =  (byteToWrite & pAddressInfo->nMask);
								byteToWrite |= (cheat_subptr->read(pAddressInfo->nAddress ^ addressXor) & ~pAddressInfo->nMask);
							}

							cheat_subptr->write(pAddressInfo->nAddress ^ addressXor, byteToWrite);
							//bprintf(0, _T("normal cheat write %x -> %x\n"), pAddressInfo->nAddress, pAddressInfo->nValue);
						}
						pCurrentCheat->bModified = 1;
					}
				}
				pAddressInfo++;
			}
			if (pCurrentCheat->bModified) {
				if (pCurrentCheat->bOneShot == 2) {
					if (nOpenCPU != -1) {
						cheat_subptr->close();
						nOpenCPU = -1;
					}
					bprintf(0, _T("One-Shot cheat #%d ends.\n"), nCurrentCheat);
					CheatEnable(nCurrentCheat, -1);
				}
				if (pCurrentCheat->bOneShot > 1) pCurrentCheat->bOneShot--;
			}
		}
		pCurrentCheat = pCurrentCheat->pNext;
		nCurrentCheat++;
	}

	if (nOpenCPU != -1) {
		cheat_subptr->close();
	}

	ScriptApply();

	return 0;
}

INT32 CheatInit()
{
	CpuCheatRegisterInit();

	bCheatsEnabled = false;
	nScriptFrame = 0;
	nScriptOpenCPU = -1;
	nScriptCpuTags = 0;

	bprintf(0, _T("Cheat cpu-register INIT.\n"));

	return 0;
}

// Frees the cheat list, the cpu registry is kept (for reloading the cheats while a game runs).
// With bUndo the active xml cheats run their "off" script first, so rom patches are taken out.
void CheatListExit(INT32 bUndo)
{
	if (bUndo && cheat_core_init_pointer > 0) {
		for (CheatInfo* pCheat = pCheatInfo; pCheat; pCheat = pCheat->pNext) {
			CheatScript* s = pCheat->pScript;
			if (s == NULL || pCheat->nCurrent <= 0 || s->bPendingOn) continue;

			if (s->nMode == CHEAT_SCRIPT_MODE_ONOFF || s->nMode == CHEAT_SCRIPT_MODE_PARAM) {
				ScriptExecute(s, CHEAT_SCRIPT_OFF);
			}
		}
		ScriptCloseCpu();
	}

	if (pCheatInfo) {
		CheatInfo* pCurrentCheat = pCheatInfo;
		CheatInfo* pNextCheat;

		do {
			pNextCheat = pCurrentCheat->pNext;
			for (INT32 i = 0; i < CHEAT_MAX_OPTIONS; i++) {
				free(pCurrentCheat->pOption[i]); // do not replace with BurnFree.
			}
			CheatScriptFree(pCurrentCheat->pScript);
			free(pCurrentCheat->pszComment);
			free(pCurrentCheat); // do not replace with BurnFree.
		} while ((pCurrentCheat = pNextCheat) != 0);
	}

	pCheatInfo = NULL;
	bCheatsEnabled = false;
}

void CheatExit()
{
	CheatListExit(0);

	memset (cpus, 0, sizeof(cpus));

	cheat_core_init_pointer = 0;

	pCheatInfo = NULL;
	
	CheatSearchInitCallbackFunction = NULL;

	nes_init_cheat_functions(NULL, NULL);
}

// Cheat search

static UINT8 *MemoryValues = NULL;
static UINT8 *MemoryStatus = NULL;
static UINT32 nMemorySize = 0;
CheatSearchInitCallback CheatSearchInitCallbackFunction = NULL;

#define NOT_IN_RESULTS	0
#define IN_RESULTS	1

UINT32 CheatSearchShowResultAddresses[CHEATSEARCH_SHOWRESULTS];
UINT32 CheatSearchShowResultValues[CHEATSEARCH_SHOWRESULTS];

INT32 CheatSearchInit()
{
	return 1;
}

void CheatSearchExit()
{
	BurnFree(MemoryValues);
	BurnFree(MemoryStatus);
	
	nMemorySize = 0;
	
	memset(CheatSearchShowResultAddresses, 0, sizeof(CheatSearchShowResultAddresses));
	memset(CheatSearchShowResultValues, 0, sizeof(CheatSearchShowResultValues));
}

int CheatSearchStart()
{
	UINT32 nAddress;
	
	INT32 nActiveCPU = 0;
	cheat_ptr = &cpus[nActiveCPU];
	cheat_subptr = cheat_ptr->cpuconfig;

	if (cheat_subptr->nMemorySize & 0x80000000 || cheat_subptr->nMemorySize >= 0x20000000) {
		bprintf(0, _T("*  CPU memory range too huge, can't cheat search.\n"));
		return 1; // fail
	}

	nActiveCPU = cheat_subptr->active();
	if (nActiveCPU >= 0) {
		// cpu was already open, close it.
		// note: it shouldn't be - cpu's are closed between frames. -dink
		cheat_subptr->close();
	}
	cheat_subptr->open(cheat_ptr->nCPU);
	nMemorySize = cheat_subptr->nMemorySize;

	MemoryValues = (UINT8*)BurnMalloc(nMemorySize);
	MemoryStatus = (UINT8*)BurnMalloc(nMemorySize);
	
	memset(MemoryStatus, IN_RESULTS, nMemorySize);
	
	if (CheatSearchInitCallbackFunction) CheatSearchInitCallbackFunction();

	for (nAddress = 0; nAddress < nMemorySize; nAddress++) {
		if (MemoryStatus[nAddress] == NOT_IN_RESULTS) continue;
		MemoryValues[nAddress] = cheat_subptr->read(nAddress);
	}
	
	cheat_subptr->close();

	if (nActiveCPU >= 0) {
		// re-open cpu which was open when cheatsearch started.
		cheat_subptr->open(nActiveCPU);
	}

	return 0; // success
}

static void CheatSearchGetResults()
{
	UINT32 nAddress;
	UINT32 nResultsPos = 0;
	
	memset(CheatSearchShowResultAddresses, 0, sizeof(CheatSearchShowResultAddresses));
	memset(CheatSearchShowResultValues, 0, sizeof(CheatSearchShowResultValues));

	for (nAddress = 0; nAddress < nMemorySize; nAddress++) {		
		if (MemoryStatus[nAddress] == IN_RESULTS) {
			CheatSearchShowResultAddresses[nResultsPos] = nAddress;
			CheatSearchShowResultValues[nResultsPos] = MemoryValues[nAddress];
			nResultsPos++;
		}
	}
}

UINT32 CheatSearchValueNoChange()
{
	UINT32 nMatchedAddresses = 0;
	UINT32 nAddress;
	
	INT32 nActiveCPU = 0;
	
	nActiveCPU = cheat_subptr->active();
	if (nActiveCPU >= 0) cheat_subptr->close();
	cheat_subptr->open(0);
	
	for (nAddress = 0; nAddress < nMemorySize; nAddress++) {
		if (MemoryStatus[nAddress] == NOT_IN_RESULTS) continue;
		if (cheat_subptr->read(nAddress) == MemoryValues[nAddress]) {
			MemoryValues[nAddress] = cheat_subptr->read(nAddress);
			nMatchedAddresses++;
		} else {
			MemoryStatus[nAddress] = NOT_IN_RESULTS;
		}
	}

	cheat_subptr->close();
	if (nActiveCPU >= 0) cheat_subptr->open(nActiveCPU);
	
	if (nMatchedAddresses <= CHEATSEARCH_SHOWRESULTS) CheatSearchGetResults();
	
	return nMatchedAddresses;
}

UINT32 CheatSearchValueChange()
{
	UINT32 nMatchedAddresses = 0;
	UINT32 nAddress;
	
	INT32 nActiveCPU = 0;
	
	nActiveCPU = cheat_subptr->active();
	if (nActiveCPU >= 0) cheat_subptr->close();
	cheat_subptr->open(0);
	
	for (nAddress = 0; nAddress < nMemorySize; nAddress++) {
		if (MemoryStatus[nAddress] == NOT_IN_RESULTS) continue;
		if (cheat_subptr->read(nAddress) != MemoryValues[nAddress]) {
			MemoryValues[nAddress] = cheat_subptr->read(nAddress);
			nMatchedAddresses++;
		} else {
			MemoryStatus[nAddress] = NOT_IN_RESULTS;
		}
	}
	
	cheat_subptr->close();
	if (nActiveCPU >= 0) cheat_subptr->open(nActiveCPU);
	
	if (nMatchedAddresses <= CHEATSEARCH_SHOWRESULTS) CheatSearchGetResults();
	
	return nMatchedAddresses;
}

UINT32 CheatSearchValueDecreased()
{
	UINT32 nMatchedAddresses = 0;
	UINT32 nAddress;
	
	INT32 nActiveCPU = 0;
	
	nActiveCPU = cheat_subptr->active();
	if (nActiveCPU >= 0) cheat_subptr->close();
	cheat_subptr->open(0);

	for (nAddress = 0; nAddress < nMemorySize; nAddress++) {
		if (MemoryStatus[nAddress] == NOT_IN_RESULTS) continue;
		if (cheat_subptr->read(nAddress) < MemoryValues[nAddress]) {
			MemoryValues[nAddress] = cheat_subptr->read(nAddress);
			nMatchedAddresses++;
		} else {
			MemoryStatus[nAddress] = NOT_IN_RESULTS;
		}
	}

	cheat_subptr->close();
	if (nActiveCPU >= 0) cheat_subptr->open(nActiveCPU);
	
	if (nMatchedAddresses <= CHEATSEARCH_SHOWRESULTS) CheatSearchGetResults();
	
	return nMatchedAddresses;
}

UINT32 CheatSearchValueIncreased()
{
	UINT32 nMatchedAddresses = 0;
	UINT32 nAddress;
	
	INT32 nActiveCPU = 0;
	
	nActiveCPU = cheat_subptr->active();
	if (nActiveCPU >= 0) cheat_subptr->close();
	cheat_subptr->open(0);

	for (nAddress = 0; nAddress < nMemorySize; nAddress++) {
		if (MemoryStatus[nAddress] == NOT_IN_RESULTS) continue;
		if (cheat_subptr->read(nAddress) > MemoryValues[nAddress]) {
			MemoryValues[nAddress] = cheat_subptr->read(nAddress);
			nMatchedAddresses++;
		} else {
			MemoryStatus[nAddress] = NOT_IN_RESULTS;
		}
	}
	
	cheat_subptr->close();
	if (nActiveCPU >= 0) cheat_subptr->open(nActiveCPU);
	
	if (nMatchedAddresses <= CHEATSEARCH_SHOWRESULTS) CheatSearchGetResults();
	
	return nMatchedAddresses;
}

void CheatSearchDumptoFile()
{
	FILE *fp = fopen("cheatsearchdump.txt", "wt");
	UINT32 nAddress;
	
	if (fp) {
		char Temp[256];
		
		for (nAddress = 0; nAddress < nMemorySize; nAddress++) {
			if (MemoryStatus[nAddress] == IN_RESULTS) {
				sprintf(Temp, "Address %08X Value %02X\n", nAddress, MemoryValues[nAddress]);
				fwrite(Temp, 1, strlen(Temp), fp);
			}
		}
		
		fclose(fp);
	}
}

void CheatSearchExcludeAddressRange(UINT32 nStart, UINT32 nEnd)
{
	for (UINT32 nAddress = nStart; nAddress <= nEnd; nAddress++) {
		MemoryStatus[nAddress] = NOT_IN_RESULTS;
	}
}

#undef NOT_IN_RESULTS
#undef IN_RESULTS

extern int bDrvOkay;

HWAddressType GetMemorySize()
{
	if (!bDrvOkay)
		return 0;

	cheat_ptr = &cpus[0]; // first cpu only (ok?)
	return cheat_ptr->cpuconfig->nMemorySize;
}

bool IsHardwareAddressValid(HWAddressType address)
{
	if (!bDrvOkay)
		return false;

	cheat_ptr = &cpus[0]; // first cpu only (ok?)

	if (address <= cheat_ptr->cpuconfig->nMemorySize)
		return true;
	else
		return false;
}

unsigned int ReadValueAtHardwareAddress_audio(HWAddressType address, unsigned int size, int isLittleEndian)
{
	unsigned int value = 0;

	if (!bDrvOkay)
		return 0;

	cheat_ptr = &cpus[1]; // first cpu only (ok?)

	INT32 nActiveCPU = cheat_ptr->cpuconfig->active();
	if (nActiveCPU >= 0) cheat_ptr->cpuconfig->close();
	cheat_ptr->cpuconfig->open(cheat_ptr->nCPU);

	for (unsigned int i = 0; i < size; i++)
	{
		value <<= 8;
		value |= cheat_ptr->cpuconfig->read(address);
		if (isLittleEndian)
			address--;
		else
			address++;
	}

	cheat_ptr->cpuconfig->close();
	if (nActiveCPU >= 0) cheat_ptr->cpuconfig->open(nActiveCPU);

	return value;
}

unsigned int ReadValueAtHardwareAddress(HWAddressType address, unsigned int size, int isLittleEndian)
{
	unsigned int value = 0;

	if (!bDrvOkay)
		return 0;

	cheat_ptr = &cpus[0]; // first cpu only (ok?)

	INT32 nActiveCPU = cheat_ptr->cpuconfig->active();
	if (nActiveCPU >= 0) cheat_ptr->cpuconfig->close();
	cheat_ptr->cpuconfig->open(cheat_ptr->nCPU);

	for(unsigned int i = 0; i < size; i++)
	{
		value <<= 8;
		value |= cheat_ptr->cpuconfig->read(address);
		if(isLittleEndian)
			address--;
		else
			address++;
	}

	cheat_ptr->cpuconfig->close();
	if (nActiveCPU >= 0) cheat_ptr->cpuconfig->open(nActiveCPU);

	return value;
}
bool WriteValueAtHardwareAddress_audio(HWAddressType address, unsigned int value, unsigned int size, int isLittleEndian)
{
	cheat_ptr = &cpus[1]; // first cpu only (ok?)

	INT32 nActiveCPU = cheat_ptr->cpuconfig->active();
	if (nActiveCPU >= 0) cheat_ptr->cpuconfig->close();
	cheat_ptr->cpuconfig->open(cheat_ptr->nCPU);

	for (int i = (int)size - 1; i >= 0; i--) {
		unsigned char memByte = (value >> (8 * i)) & 0xFF;
		cheat_ptr->cpuconfig->write(address, memByte);

		if (isLittleEndian)
			address--;
		else
			address++;
	}

	cheat_ptr->cpuconfig->close();
	if (nActiveCPU >= 0) cheat_ptr->cpuconfig->open(nActiveCPU);

	return value;
}

bool WriteValueAtHardwareAddress(HWAddressType address, unsigned int value, unsigned int size, int isLittleEndian)
{
	cheat_ptr = &cpus[0]; // first cpu only (ok?)

	INT32 nActiveCPU = cheat_ptr->cpuconfig->active();
	if (nActiveCPU >= 0) cheat_ptr->cpuconfig->close();
	cheat_ptr->cpuconfig->open(cheat_ptr->nCPU);

	for(int i = (int)size-1; i >= 0; i--) {
		unsigned char memByte = (value >> (8*i))&0xFF;
		cheat_ptr->cpuconfig->write(address,memByte);

		if(isLittleEndian)
			address--;
		else
			address++;
	}

	cheat_ptr->cpuconfig->close();
	if (nActiveCPU >= 0) cheat_ptr->cpuconfig->open(nActiveCPU);

	return value;
}

#ifdef BUILD_HEADLESS
// Added for OpenEmu-Silicon headless: fast helpers for cheat search / achievements.
// Author: Leonardo Kasperavičius

// Size (in bytes) of the main CPU (cpu 0) address space, 0 if no driver is loaded.
unsigned int GetMainMemorySize()
{
	if (!bDrvOkay)
		return 0;
	// cpu 0 still holds dummy_config (nMemorySize = ~0UL) when no CPU registered with
	// the cheat engine; report 0 so the host never tries to allocate a 4GB buffer.
	unsigned int size = (unsigned int)cpus[0].cpuconfig->nMemorySize;
	return (size == ~0U) ? 0 : size;
}

// Bulk-read a contiguous range from the main CPU (cpu 0) address space, opening
// the cpu once. Returns the number of bytes actually read (clamped to memory size).
unsigned int ReadMemoryRange(HWAddressType address, unsigned char *buffer, unsigned int length)
{
	if (!bDrvOkay || buffer == NULL)
		return 0;

	cheat_ptr = &cpus[0];
	cpu_core_config *cfg = cheat_ptr->cpuconfig;
	unsigned int memSize = (unsigned int)cfg->nMemorySize;

	INT32 nActiveCPU = cfg->active();
	if (nActiveCPU >= 0) cfg->close();
	cfg->open(cheat_ptr->nCPU);

	unsigned int i;
	for (i = 0; i < length; i++) {
		if (address + i >= memSize) break;
		buffer[i] = cfg->read(address + i);
	}

	cfg->close();
	if (nActiveCPU >= 0) cfg->open(nActiveCPU);

	return i;
}

// Multi-byte order hint for the host's cheat search and cheat writes. This is
// deliberately NOT derived from nAddressFlags: RetroAchievements sets and
// libretro .cht cheats (the formats the host matches) are authored
// little-endian for the 68K arcade boards -- every FBNeo libretro .cht is
// big_endian="false" -- and the CPUs that set MB_CHEAT_ENDI_SWAP (TMS34010,
// V60) are natively little-endian; the flag only exists because FBNeo's own
// cheat engine stores values big-endian. Reporting 1 for those made the host
// write "0000A260:00A1" in Mortal Kombat as bytes 00 A1, so the game read
// P1 health as 0xA100. Every board is therefore reported little-endian.
int GetMainMemoryBigEndian()
{
	return 0;
}
#endif
