#define CHEAT_MAX_ADDRESS (512)
#define CHEAT_MAX_OPTIONS (512)
#define CHEAT_MAX_NAME	  (256)			// QUOTE_MAX of the frontends

extern bool bCheatsAllowed;
extern bool bCheatsPretend;

struct CheatAddressInfo {
	INT32 nCPU;
	INT32 nAddress;
	INT32 nMultiByte; // byte number for this address
	INT32 nTotalByte; // total bytes for this address,  "1, 2, 3, 4"  (..or  8, 16, 24, 32bit)
	UINT32 nValue;
	UINT32 nExtended;                           // Full extended field
	UINT8 nMask;                                // Mask for this byte (based on extended field)
	UINT32 nOriginalValue;

	INT32 bRelAddress;                          // Relative address (pointer offset) cheat, see :rdft2: or :dreamwld: in cheat.dat
	INT32 nRelAddressOffset;                    // The offset
	INT32 nRelAddressBits;                      // 0, 1, 2, 3 = 8, 16, 24, 32bit
	char szGenieCode[0x10];                     // Game Genie Code (NES)
};

struct CheatOption {
	TCHAR szOptionName[CHEAT_MAX_NAME];
	struct CheatAddressInfo AddressInfo[CHEAT_MAX_ADDRESS + 1];
};

// xml cheat scripts (MAME-style), see cheat.cpp
struct CheatScript;

#define CHEAT_SCRIPT_ON			0
#define CHEAT_SCRIPT_OFF		1
#define CHEAT_SCRIPT_RUN		2
#define CHEAT_SCRIPT_CHANGE		3
#define CHEAT_SCRIPT_STATES		4

#define CHEAT_SCRIPT_MODE_TEXT			0	// heading / comment only
#define CHEAT_SCRIPT_MODE_ONESHOT		1	// "on" script runs once when set
#define CHEAT_SCRIPT_MODE_ONOFF			2	// on / run / off
#define CHEAT_SCRIPT_MODE_PARAM			3	// on / run / change / off with a parameter
#define CHEAT_SCRIPT_MODE_ONESHOT_PARAM	4	// on + change run once with the chosen parameter

struct CheatInfo {
	struct CheatInfo* pNext;
	struct CheatInfo* pPrevious;
	INT32 nType;								// Cheat type
	INT32 nStatus;								// 0 = Inactive
	INT32 nCurrent;								// Currently selected option
	INT32 nDefault;								// Default option
	INT32 bOneShot;                             // For one-shot cheats, also acts as a frame counter for them.
	INT32 bRestoreOnDisable;                    // Restore previous value on disable
	INT32 nPrefillMode;                         // Prefill data (1: 0xff, 2: 0x00, 3: 0x01)
	INT32 bWatchMode;                           // Display value on screen
	INT32 bWaitForModification;                 // Wait for Modification before changing
	INT32 bModified;                            // Wrote cheat?
	INT32 bWriteWithMask;                       // Use nExtended field as mask

	TCHAR szCheatName[CHEAT_MAX_NAME];
#ifdef __LIBRETRO__
	TCHAR szCheatFilename[CHEAT_MAX_NAME];
#endif
	struct CheatOption* pOption[CHEAT_MAX_OPTIONS];

	struct CheatScript* pScript;				// xml cheat (MAME-style), follows a different/more-advanced path.  NULL for all other formats
	TCHAR* pszComment;							// the xml cheat's <comment> (malloc'd, lines split by \n), NULL when there's none
};

extern CheatInfo* pCheatInfo;

// xml cheat stuff (called from burner/conc.cpp after the driver is initialised)
// pszFileText is the whole xml file, it's scanned for cpu tags so they can be mapped to cpu numbers
void CheatScriptBeginFile(const char* pszFileText);
struct CheatScript* CheatScriptCreate(INT32 nTempVariables);
void CheatScriptFree(struct CheatScript* pScript);
INT32 CheatScriptAddAction(struct CheatScript* pScript, INT32 nState, const char* pszCondition, const char* pszExpression, char* pszError, INT32 nErrorLen);
INT32 CheatScriptAddOutput(struct CheatScript* pScript, INT32 nState, const char* pszCondition, const char* pszFormat, char* pszError, INT32 nErrorLen);
INT32 CheatScriptAddArgument(struct CheatScript* pScript, INT32 nState, INT32 nCount, const char* pszExpression, char* pszError, INT32 nErrorLen);
INT32 CheatScriptHasState(struct CheatScript* pScript, INT32 nState);
void CheatScriptSetOptionValue(struct CheatScript* pScript, INT32 nOption, UINT64 nValue);
INT32 CheatScriptFinish(struct CheatScript* pScript, INT32 bHasParameter); // returns CHEAT_SCRIPT_MODE_*

// Text from <output> scripts, once per frame. When it isn't set the win32 build shows it with VidSNewTinyMsg()
extern void (*pCheatScriptOutputCallback)(const char* pszText);

INT32 CheatUpdate();
INT32 CheatEnable(INT32 nCheat, INT32 nOption);
INT32 CheatApply();
INT32 CheatInit();
void CheatExit();
void CheatListExit(INT32 bUndo);

#define CHEATSEARCH_SHOWRESULTS		3
extern UINT32 CheatSearchShowResultAddresses[CHEATSEARCH_SHOWRESULTS];
extern UINT32 CheatSearchShowResultValues[CHEATSEARCH_SHOWRESULTS];

INT32 CheatSearchInit();
void CheatSearchExit();
int CheatSearchStart();
UINT32 CheatSearchValueNoChange();
UINT32 CheatSearchValueChange();
UINT32 CheatSearchValueDecreased();
UINT32 CheatSearchValueIncreased();
void CheatSearchDumptoFile();

typedef void (*CheatSearchInitCallback)();
extern CheatSearchInitCallback CheatSearchInitCallbackFunction;
void CheatSearchExcludeAddressRange(UINT32 nStart, UINT32 nEnd);

typedef UINT32 HWAddressType;

unsigned int ReadValueAtHardwareAddress(HWAddressType address, unsigned int size, int isLittleEndian);
unsigned int ReadValueAtHardwareAddress_audio(HWAddressType address, unsigned int size, int isLittleEndian);

bool WriteValueAtHardwareAddress(HWAddressType address, unsigned int value, unsigned int size, int isLittleEndian);
bool WriteValueAtHardwareAddress_audio(HWAddressType address, unsigned int value, unsigned int size, int isLittleEndian);

bool IsHardwareAddressValid(HWAddressType address);

#ifdef BUILD_HEADLESS
// OpenEmu-Silicon headless helpers (see cheat.cpp).
unsigned int GetMainMemorySize();
unsigned int ReadMemoryRange(HWAddressType address, unsigned char *buffer, unsigned int length);
int GetMainMemoryBigEndian(); // multibyte order for host cheats; always 0 (little-endian), see cheat.cpp
#endif
