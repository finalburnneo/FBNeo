#include <QApplication>
#include <QDialog>
#include <QTreeWidget>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QCheckBox>
#include <QGroupBox>
#include <QBoxLayout>
#include <QGridLayout>
#include <QMessageBox>
#include <QInputDialog>
#include <QMenu>
#include <QDesktopServices>
#include <QUrl>
#include <QTimer>
#include <QStyle>
#include <QPixmap>
#include <QPainter>
#include <QFileInfo>
#include <QWindow>
#include <QMouseEvent>
#include <QScreen>
#include <QHash>
#include <functional>
#include <vector>
#include <algorithm>

#include "burner.h"
#include "scrn_qt.h"

INT32 nDialogSelect					= -1;
INT32 nOldDlgSelected				= -1;
bool bDialogCancel					= false;

TCHAR szSearchString[256]			= _T("");

INT32 nSelDlgWidth					= 750;
INT32 nSelDlgHeight					= 588;

#define SEARCHSUBDIRS			(1 << 26)
#define UNAVAILABLE				(1 << 27)
#define AVAILABLE				(1 << 28)
#define AUTOEXPAND				(1 << 29)
#define SHOWSHORT				(1 << 30)
#define ASCIIONLY				(1 << 31)

#define MASKBOARDTYPEGENUINE	(1)
#define MASKFAMILYOTHER			0x10000000

#define MASKALLGENRE			(GBF_HORSHOOT | GBF_VERSHOOT | GBF_SCRFIGHT | GBF_VSFIGHT | GBF_BIOS | GBF_BREAKOUT | GBF_CASINO | GBF_BALLPADDLE | GBF_MAZE | GBF_MINIGAMES | GBF_PINBALL | GBF_PLATFORM | GBF_PUZZLE | GBF_QUIZ | GBF_SPORTSMISC | GBF_SPORTSFOOTBALL | GBF_MISC | GBF_MAHJONG | GBF_RACING | GBF_SHOOT | GBF_MULTISHOOT | GBF_ACTION | GBF_RUNGUN | GBF_STRATEGY | GBF_RPG | GBF_SIM | GBF_ADV | GBF_CARD | GBF_BOARD)
#define MASKALLFAMILY			(MASKFAMILYOTHER | FBF_MSLUG | FBF_SF | FBF_KOF | FBF_DSTLK | FBF_FATFURY | FBF_SAMSHO | FBF_19XX | FBF_SONICWI | FBF_PWRINST | FBF_SONIC | FBF_DONPACHI | FBF_MAHOU)
#define MASKALLBOARD			(MASKBOARDTYPEGENUINE | BDF_BOOTLEG | BDF_DEMO | BDF_HACK | BDF_HOMEBREW | BDF_PROTOTYPE)

#define HWBIT(p)				((UINT64)1 << (((UINT32)(p) >> 24) & 0x3f))
static const UINT64 MASKCAPMISC		= HWBIT(HARDWARE_PREFIX_CAPCOM_MISC);
static const UINT64 MASKCAVE		= HWBIT(HARDWARE_PREFIX_CAVE);
static const UINT64 MASKCPS			= HWBIT(HARDWARE_PREFIX_CAPCOM);
static const UINT64 MASKCPS2		= HWBIT(HARDWARE_PREFIX_CPS2);
static const UINT64 MASKCPS3		= HWBIT(HARDWARE_PREFIX_CPS3);
static const UINT64 MASKDATAEAST	= HWBIT(HARDWARE_PREFIX_DATAEAST);
static const UINT64 MASKGALAXIAN	= HWBIT(HARDWARE_PREFIX_GALAXIAN);
static const UINT64 MASKIREM		= HWBIT(HARDWARE_PREFIX_IREM);
static const UINT64 MASKKANEKO		= HWBIT(HARDWARE_PREFIX_KANEKO);
static const UINT64 MASKKONAMI		= HWBIT(HARDWARE_PREFIX_KONAMI);
static const UINT64 MASKNEOGEO		= HWBIT(HARDWARE_PREFIX_SNK);
static const UINT64 MASKPACMAN		= HWBIT(HARDWARE_PREFIX_PACMAN);
static const UINT64 MASKPGM			= HWBIT(HARDWARE_PREFIX_IGS_PGM);
static const UINT64 MASKPGM2		= HWBIT(HARDWARE_PREFIX_IGS_PGM2);
static const UINT64 MASKPSIKYO		= HWBIT(HARDWARE_PREFIX_PSIKYO);
static const UINT64 MASKSEGA		= HWBIT(HARDWARE_PREFIX_SEGA);
static const UINT64 MASKSETA		= HWBIT(HARDWARE_PREFIX_SETA);
static const UINT64 MASKTAITO		= HWBIT(HARDWARE_PREFIX_TAITO);
static const UINT64 MASKTECHNOS		= HWBIT(HARDWARE_PREFIX_TECHNOS);
static const UINT64 MASKTOAPLAN		= HWBIT(HARDWARE_PREFIX_TOAPLAN);
static const UINT64 MASKMISCPRE90S	= HWBIT(HARDWARE_PREFIX_MISC_PRE90S);
static const UINT64 MASKMISCPOST90S	= HWBIT(HARDWARE_PREFIX_MISC_POST90S);
static const UINT64 MASKMEGADRIVE	= HWBIT(HARDWARE_PREFIX_SEGA_MEGADRIVE);
static const UINT64 MASKPCENGINE	= HWBIT(HARDWARE_PREFIX_PCENGINE);
static const UINT64 MASKSMS			= HWBIT(HARDWARE_PREFIX_SEGA_MASTER_SYSTEM);
static const UINT64 MASKGG			= HWBIT(HARDWARE_PREFIX_SEGA_GAME_GEAR);
static const UINT64 MASKSG1000		= HWBIT(HARDWARE_PREFIX_SEGA_SG1000);
static const UINT64 MASKCOLECO		= HWBIT(HARDWARE_PREFIX_COLECO);
static const UINT64 MASKMSX			= HWBIT(HARDWARE_PREFIX_MSX);
static const UINT64 MASKSPECTRUM	= HWBIT(HARDWARE_PREFIX_SPECTRUM);
static const UINT64 MASKMIDWAY		= HWBIT(HARDWARE_PREFIX_MIDWAY);
static const UINT64 MASKNES			= HWBIT(HARDWARE_PREFIX_NES);
static const UINT64 MASKFDS			= HWBIT(HARDWARE_PREFIX_FDS);
static const UINT64 MASKSNES		= HWBIT(HARDWARE_PREFIX_SNES);
static const UINT64 MASKGBA			= HWBIT(HARDWARE_GBA);
static const UINT64 MASKNGP			= HWBIT(HARDWARE_PREFIX_NGP);
static const UINT64 MASKCHANNELF	= HWBIT(HARDWARE_PREFIX_CHANNELF);
static const UINT64 MASKASTROHOME	= HWBIT(HARDWARE_ASTROHOME);
static const UINT64 MASKATARI2600	= HWBIT(HARDWARE_ATARI2600);
static const UINT64 MASKPSX		= HWBIT(HARDWARE_SONY_PSX_ARCADE);

static const UINT64 MASKALL = (MASKCAPMISC | MASKCAVE | MASKCPS | MASKCPS2 | MASKCPS3 | MASKDATAEAST | MASKGALAXIAN | MASKIREM | MASKKANEKO | MASKKONAMI | MASKNEOGEO | MASKPACMAN | MASKPGM | MASKPGM2 | MASKPSIKYO | MASKSEGA | MASKSETA | MASKTAITO | MASKTECHNOS | MASKTOAPLAN | MASKMISCPRE90S | MASKMISCPOST90S | MASKMEGADRIVE | MASKPCENGINE | MASKSMS | MASKGG | MASKSG1000 | MASKCOLECO | MASKMSX | MASKSPECTRUM | MASKMIDWAY | MASKNES | MASKFDS | MASKSNES | MASKNGP | MASKCHANNELF | MASKASTROHOME | MASKGBA | MASKATARI2600 | MASKPSX);

#define MASKCAPGRP				(MASKCAPMISC | MASKCPS | MASKCPS2 | MASKCPS3)
#define MASKSEGAGRP				(MASKSEGA | MASKSG1000 | MASKSMS | MASKMEGADRIVE | MASKGG)

#define MASKARCADE				(MASKCAPGRP | MASKCAVE | MASKDATAEAST | MASKGALAXIAN | MASKIREM | MASKKANEKO | MASKKONAMI | MASKMIDWAY | MASKNEOGEO | MASKPACMAN | MASKPGM | MASKPGM2 | MASKPSIKYO | MASKSEGA | MASKSETA | MASKTAITO | MASKTECHNOS | MASKTOAPLAN | MASKMISCPRE90S | MASKMISCPOST90S | MASKPSX)
#define MASKCONSOLE				(MASKMEGADRIVE | MASKPCENGINE | MASKSMS | MASKGG | MASKSG1000 | MASKCOLECO | MASKMSX | MASKSPECTRUM | MASKNES | MASKFDS | MASKSNES | MASKGBA | MASKNGP | MASKCHANNELF | MASKASTROHOME | MASKATARI2600)

UINT64 nLoadMenuShowX			= 0;
#define HWBTN_DEFAULT			((UINT64)1 << 62)
UINT64 nLoadMenuHwButton[4]		= { HWBTN_DEFAULT, HWBTN_DEFAULT, HWBTN_DEFAULT, HWBTN_DEFAULT };
TCHAR szLoadMenuHwButtonName[4][MAX_PATH] = { _T(""), _T(""), _T(""), _T("") };
INT32 nLoadMenuHwActiveBtn		= -1;
INT32 nLoadMenuShowY			= AVAILABLE;
INT32 nLoadMenuBoardTypeFilter	= 0;
INT32 nLoadMenuGenreFilter		= 0;
INT32 nLoadMenuFavoritesFilter	= 0;
INT32 nLoadMenuFamilyFilter		= 0;

INT32 nLoadMenuExpand			= 0x10 | 0x01;

#define HWPRESET_NAME_MAXLEN	16
#define HWBTN_COUNT				4


#define MAXFAVORITES 2000
static char szFavorites[MAXFAVORITES][68];
static INT32 nFavorites = 0;

void LoadFavorites()
{
	char szTemp[255];

	nFavorites = 0;
	memset(szFavorites, 0, sizeof(szFavorites));

	FILE* fp = fopen("config/favorites.dat", "rb");
	if (fp) {
		while (!feof(fp) && nFavorites < MAXFAVORITES) {
			memset(szTemp, 0, sizeof(szTemp));
			if (fgets(szTemp, 255, fp) == NULL) break;

			INT32 nLen = strlen(szTemp);
			while (nLen > 0 && (szTemp[nLen - 1] == 0x0A || szTemp[nLen - 1] == 0x0D)) {
				szTemp[nLen - 1] = 0;
				nLen--;
			}

			if (strlen(szTemp) < 65 && strlen(szTemp) > 1) {
				strncpy(szFavorites[nFavorites++], szTemp, 65);
			}
		}
		fclose(fp);
	}
}

static void SaveFavorites()
{
	FILE* fp = fopen("config/favorites.dat", "wb");
	if (fp) {
		for (INT32 i = 0; i < nFavorites; i++) {
			if (strlen(szFavorites[i]) > 0) {
				fprintf(fp, "%s\n", szFavorites[i]);
			}
		}
		fclose(fp);
	}
}

INT32 CheckFavorites(char* name)
{
	for (INT32 i = 0; i < nFavorites; i++) {
		if (!strcmp(name, szFavorites[i])) {
			return i;
		}
	}
	return -1;
}

void QtSetFavorite(bool bAdd)
{
	LoadFavorites();
	char* szName = BurnDrvGetTextA(DRV_NAME);
	INT32 nIndex = CheckFavorites(szName);
	if (!bAdd && nIndex >= 0) {
		szFavorites[nIndex][0] = 0;
	} else if (bAdd && nIndex < 0 && nFavorites < MAXFAVORITES) {
		strncpy(szFavorites[nFavorites++], szName, 65);
	}
	SaveFavorites();
	LoadFavorites();
}

static void ToggleFavorite()
{
	LoadFavorites();
	char* szName = BurnDrvGetTextA(DRV_NAME);
	INT32 nIndex = CheckFavorites(szName);
	if (nIndex >= 0) {
		szFavorites[nIndex][0] = 0;
	} else if (nFavorites < MAXFAVORITES) {
		strncpy(szFavorites[nFavorites++], szName, 65);
	}
	SaveFavorites();
	LoadFavorites();
}


static bool CheckWorkingStatus(INT32 nDriver)
{
	INT32 nOldnBurnDrvActive = nBurnDrvActive;
	nBurnDrvActive = nDriver;
	bool bStatus = BurnDrvIsWorking();
	nBurnDrvActive = nOldnBurnDrvActive;

	return bStatus;
}

static INT32 nShowMVSCartsOnly = 0;

static INT32 DoExtraFilters()
{
	if (nLoadMenuFavoritesFilter) {
		return (CheckFavorites(BurnDrvGetTextA(DRV_NAME)) != -1) ? 0 : 1;
	}

	if (nShowMVSCartsOnly && ((BurnDrvGetHardwareCode() & HARDWARE_PREFIX_CARTRIDGE) != HARDWARE_PREFIX_CARTRIDGE)) return 1;
	if (nShowMVSCartsOnly && ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) != (nShowMVSCartsOnly & HARDWARE_PUBLIC_MASK))) return 1;

	if ((nLoadMenuBoardTypeFilter & BDF_BOOTLEG)			&& (BurnDrvGetFlags() & BDF_BOOTLEG))				return 1;
	if ((nLoadMenuBoardTypeFilter & BDF_DEMO)				&& (BurnDrvGetFlags() & BDF_DEMO))					return 1;
	if ((nLoadMenuBoardTypeFilter & BDF_HACK)				&& (BurnDrvGetFlags() & BDF_HACK))					return 1;
	if ((nLoadMenuBoardTypeFilter & BDF_HOMEBREW)			&& (BurnDrvGetFlags() & BDF_HOMEBREW))				return 1;
	if ((nLoadMenuBoardTypeFilter & BDF_PROTOTYPE)			&& (BurnDrvGetFlags() & BDF_PROTOTYPE))				return 1;

	if ((nLoadMenuBoardTypeFilter & MASKBOARDTYPEGENUINE)	&& (!(BurnDrvGetFlags() & BDF_BOOTLEG))
															&& (!(BurnDrvGetFlags() & BDF_DEMO))
															&& (!(BurnDrvGetFlags() & BDF_HACK))
															&& (!(BurnDrvGetFlags() & BDF_HOMEBREW))
															&& (!(BurnDrvGetFlags() & BDF_PROTOTYPE)))	return 1;

	static const UINT32 nFamilies[] = { FBF_MSLUG, FBF_SF, FBF_KOF, FBF_DSTLK, FBF_FATFURY, FBF_SAMSHO, FBF_19XX, FBF_SONICWI, FBF_PWRINST, FBF_SONIC, FBF_DONPACHI, FBF_MAHOU };
	UINT32 nAnyFamily = 0;
	for (UINT32 f : nFamilies) {
		if ((nLoadMenuFamilyFilter & f) && (BurnDrvGetFamilyFlags() & f)) return 1;
		nAnyFamily |= f;
	}
	if ((nLoadMenuFamilyFilter & MASKFAMILYOTHER) && !(BurnDrvGetFamilyFlags() & nAnyFamily)) return 1;

	if ((~nLoadMenuGenreFilter & MASKALLGENRE & BurnDrvGetGenreFlags()) == 0) return 1;

	return 0;
}

static TCHAR* RemoveSpace(const TCHAR* szOldName)
{
	static TCHAR szName[256];
	INT32 j = 0;
	if (szOldName) {
		for (INT32 i = 0; szOldName[i] && j < 255; i++) {
			if (szOldName[i] != ' ' || j > 0) {
				szName[j++] = szOldName[i];
			}
		}
	}
	szName[j] = 0;
	return szName;
}

QString QtGenreInfo()
{
	static const struct { UINT32 nFlag; const char* szText; } Genres[] = {
		{ GBF_HORSHOOT, "Shooter / Horizontal / Sh'mup" }, { GBF_VERSHOOT, "Shooter / Vertical / Sh'mup" }, { GBF_SCRFIGHT, "Fighting / Beat 'em Up" },
		{ GBF_VSFIGHT, "Fighting / Versus" }, { GBF_BIOS, "BIOS" }, { GBF_BREAKOUT, "Breakout" }, { GBF_CASINO, "Casino" }, { GBF_BALLPADDLE, "Ball & Paddle" },
		{ GBF_MAZE, "Maze" }, { GBF_MINIGAMES, "Mini-Games" }, { GBF_PINBALL, "Pinball" }, { GBF_PLATFORM, "Platformer" }, { GBF_PUZZLE, "Puzzle" },
		{ GBF_QUIZ, "Quiz" }, { GBF_SPORTSMISC, "Sports" }, { GBF_SPORTSFOOTBALL, "Sports / Football" }, { GBF_MISC, "Misc" }, { GBF_MAHJONG, "Mahjong" },
		{ GBF_RACING, "Racing" }, { GBF_SHOOT, "Shooter" }, { GBF_MULTISHOOT, "Shooter / Multi-direction / Sh'mup" }, { GBF_ACTION, "Action (Classic)" },
		{ GBF_RUNGUN, "Run 'n Gun (Shooter)" }, { GBF_STRATEGY, "Strategy" }, { GBF_RPG, "RPG" }, { GBF_SIM, "Simulator" }, { GBF_ADV, "Adventure" },
		{ GBF_CARD, "Card Game" }, { GBF_BOARD, "Board Game" },
	};
	static const struct { UINT32 nFlag; const char* szText; } Families[] = {
		{ FBF_MSLUG, "Metal Slug" }, { FBF_SF, "Street Fighter" }, { FBF_KOF, "The King of Fighters" }, { FBF_DSTLK, "Darkstalkers" },
		{ FBF_FATFURY, "Fatal Fury" }, { FBF_SAMSHO, "Samurai Shodown" }, { FBF_19XX, "19XX" }, { FBF_SONICWI, "Aero Fighters" },
		{ FBF_PWRINST, "Power Instinct" }, { FBF_SONIC, "Sonic the Hedgehog" }, { FBF_DONPACHI, "DonPachi" }, { FBF_MAHOU, "Mahou Daisakusen" },
	};
	QStringList GenreList, FamilyList;
	for (const auto& g : Genres) if (BurnDrvGetGenreFlags() & g.nFlag) GenreList << QString::fromUtf8(g.szText);
	for (const auto& f : Families) if (BurnDrvGetFamilyFlags() & f.nFlag) FamilyList << QString::fromUtf8(f.szText);
	QString s = GenreList.join(QStringLiteral(", "));
	if (!FamilyList.isEmpty()) {
		s += QStringLiteral(" (") + FamilyList.join(QStringLiteral(", ")) + QStringLiteral(")");
	}
	return s;
}

struct game_replace_entry {
	TCHAR fb_name[80];
	TCHAR mame_name[80];
};

static game_replace_entry replace_table[] = {
	{ _T("vsraidbbay"),			_T("bnglngby")		},
	{ _T("vsrbibbal"),			_T("rbibb")			},
	{ _T("vsbattlecity"),		_T("btlecity")		},
	{ _T("vscastlevania"),		_T("cstlevna")		},
	{ _T("vsclucluland"),		_T("cluclu")		},
	{ _T("vsdrmario"),			_T("drmario")		},
	{ _T("vsduckhunt"),			_T("duckhunt")		},
	{ _T("vsexcitebike"),		_T("excitebk")		},
	{ _T("vsfreedomforce"),		_T("vsfdf")			},
	{ _T("vsgoonies"),			_T("goonies")		},
	{ _T("vsgradius"),			_T("vsgradus")		},
	{ _T("vsgumshoe"),			_T("vsgshoe")		},
	{ _T("vshogansalley"),		_T("hogalley")		},
	{ _T("vsiceclimber"),		_T("iceclimb")		},
	{ _T("vsmachrider"),		_T("nvs_machrider")	},
	{ _T("vsmightybomjack"),	_T("nvs_mightybj")	},
	{ _T("vsninjajkun"),		_T("jajamaru")		},
	{ _T("vspinball"),			_T("vspinbal")		},
	{ _T("vsplatoon"),			_T("nvs_platoon")	},
	{ _T("vsslalom"),			_T("vsslalom")		},
	{ _T("vssoccer"),			_T("vssoccer")		},
	{ _T("vsstarluster"),		_T("starlstr")		},
	{ _T("vssmgolf"),			_T("smgolf")		},
	{ _T("vssmgolfla"),			_T("ladygolf")		},
	{ _T("vssmb"),				_T("suprmrio")		},
	{ _T("vssuperskykid"),		_T("vsskykid")		},
	{ _T("vssuperxevious"),		_T("supxevs")		},
	{ _T("vstetris"),			_T("vstetris")		},
	{ _T("vstkoboxing"),		_T("tkoboxng")		},
	{ _T("vstopgun"),			_T("topgun")		},
	{ _T("\0"), 				_T("\0")			}
};

static const TCHAR *fbn_to_mame(const TCHAR *name)
{
	const TCHAR *game = name;

	for (INT32 i = 0; replace_table[i].fb_name[0] != '\0'; i++) {
		if (!_tcscmp(replace_table[i].fb_name, name)) {
			game = replace_table[i].mame_name;
			break;
		}
	}

	return game;
}

namespace {

QString FromA(const char* s)
{
	return QString::fromUtf8(s ? s : "");
}


enum { FK_NONE = 0, FK_FAVORITES, FK_BOARD, FK_FAMILY, FK_GENRE, FK_HARDWARE };

struct FilterDef {
	const char* szText;
	INT32 nKind;
	UINT64 nMask;
	INT32 nExpandBit;
	std::vector<FilterDef> Children;
};

std::vector<FilterDef> FilterTree()
{
	return {
		{ "Favorites", FK_FAVORITES, 1, 0, {} },
		{ "Filters", FK_NONE, 0, 1 << 0, {
			{ "Board Type", FK_NONE, 0, 1 << 1, {
				{ "Genuine", FK_BOARD, MASKBOARDTYPEGENUINE, 0, {} },
				{ "Bootleg", FK_BOARD, BDF_BOOTLEG, 0, {} },
				{ "Demo", FK_BOARD, BDF_DEMO, 0, {} },
				{ "Hack", FK_BOARD, BDF_HACK, 0, {} },
				{ "Homebrew", FK_BOARD, BDF_HOMEBREW, 0, {} },
				{ "Prototype", FK_BOARD, BDF_PROTOTYPE, 0, {} },
			} },
			{ "Family", FK_NONE, 0, 1 << 2, {
				{ "19XX", FK_FAMILY, FBF_19XX, 0, {} },
				{ "DonPachi", FK_FAMILY, FBF_DONPACHI, 0, {} },
				{ "Aero Fighters", FK_FAMILY, FBF_SONICWI, 0, {} },
				{ "Darkstalkers", FK_FAMILY, FBF_DSTLK, 0, {} },
				{ "Fatal Fury", FK_FAMILY, FBF_FATFURY, 0, {} },
				{ "The King of Fighters", FK_FAMILY, FBF_KOF, 0, {} },
				{ "Metal Slug", FK_FAMILY, FBF_MSLUG, 0, {} },
				{ "Mahou Daisakusen", FK_FAMILY, FBF_MAHOU, 0, {} },
				{ "Power Instinct", FK_FAMILY, FBF_PWRINST, 0, {} },
				{ "Samurai Shodown", FK_FAMILY, FBF_SAMSHO, 0, {} },
				{ "Sonic the Hedgehog", FK_FAMILY, FBF_SONIC, 0, {} },
				{ "Street Fighter", FK_FAMILY, FBF_SF, 0, {} },
				{ "Other", FK_FAMILY, MASKFAMILYOTHER, 0, {} },
			} },
			{ "Genre", FK_NONE, 0, 1 << 3, {
				{ "Action (Classic)", FK_GENRE, GBF_ACTION, 0, {} },
				{ "Ball & Paddle", FK_GENRE, GBF_BALLPADDLE, 0, {} },
				{ "Breakout", FK_GENRE, GBF_BREAKOUT, 0, {} },
				{ "Casino", FK_GENRE, GBF_CASINO, 0, {} },
				{ "Fighting / Beat 'em Up", FK_GENRE, GBF_SCRFIGHT, 0, {} },
				{ "Fighting / Versus", FK_GENRE, GBF_VSFIGHT, 0, {} },
				{ "Mahjong", FK_GENRE, GBF_MAHJONG, 0, {} },
				{ "Maze", FK_GENRE, GBF_MAZE, 0, {} },
				{ "Mini-Games", FK_GENRE, GBF_MINIGAMES, 0, {} },
				{ "Misc", FK_GENRE, GBF_MISC, 0, {} },
				{ "Pinball", FK_GENRE, GBF_PINBALL, 0, {} },
				{ "Platformer", FK_GENRE, GBF_PLATFORM, 0, {} },
				{ "Puzzle", FK_GENRE, GBF_PUZZLE, 0, {} },
				{ "Quiz", FK_GENRE, GBF_QUIZ, 0, {} },
				{ "Racing", FK_GENRE, GBF_RACING, 0, {} },
				{ "Run 'n Gun (Shooter)", FK_GENRE, GBF_RUNGUN, 0, {} },
				{ "Shooter", FK_GENRE, GBF_SHOOT, 0, {} },
				{ "Shooter / Multi-direction / Sh'mup", FK_GENRE, GBF_MULTISHOOT, 0, {} },
				{ "Shooter / Horizontal / Sh'mup", FK_GENRE, GBF_HORSHOOT, 0, {} },
				{ "Shooter / Vertical / Sh'mup", FK_GENRE, GBF_VERSHOOT, 0, {} },
				{ "Sports", FK_GENRE, GBF_SPORTSMISC, 0, {} },
				{ "Sports / Football", FK_GENRE, GBF_SPORTSFOOTBALL, 0, {} },
				{ "Strategy", FK_GENRE, GBF_STRATEGY, 0, {} },
				{ "RPG", FK_GENRE, GBF_RPG, 0, {} },
				{ "Simulator", FK_GENRE, GBF_SIM, 0, {} },
				{ "Adventure", FK_GENRE, GBF_ADV, 0, {} },
				{ "Card Game", FK_GENRE, GBF_CARD, 0, {} },
				{ "Board Game", FK_GENRE, GBF_BOARD, 0, {} },
				{ "BIOS", FK_GENRE, GBF_BIOS, 0, {} },
			} },
			{ "Hardware", FK_NONE, 0, 1 << 4, {
				{ "Capcom", FK_NONE, 0, 1 << 5, {
					{ "CPS-1", FK_HARDWARE, MASKCPS, 0, {} },
					{ "CPS-2", FK_HARDWARE, MASKCPS2, 0, {} },
					{ "CPS-3", FK_HARDWARE, MASKCPS3, 0, {} },
					{ "Capcom (Other)", FK_HARDWARE, MASKCAPMISC, 0, {} },
				} },
				{ "Cave", FK_HARDWARE, MASKCAVE, 0, {} },
				{ "Data East", FK_HARDWARE, MASKDATAEAST, 0, {} },
				{ "Galaxian", FK_HARDWARE, MASKGALAXIAN, 0, {} },
				{ "Irem", FK_HARDWARE, MASKIREM, 0, {} },
				{ "Kaneko", FK_HARDWARE, MASKKANEKO, 0, {} },
				{ "Konami", FK_HARDWARE, MASKKONAMI, 0, {} },
				{ "Midway", FK_HARDWARE, MASKMIDWAY, 0, {} },
				{ "Neo Geo", FK_HARDWARE, MASKNEOGEO, 0, {} },
				{ "Pacman", FK_HARDWARE, MASKPACMAN, 0, {} },
				{ "PGM", FK_HARDWARE, MASKPGM, 0, {} },
				{ "PGM2", FK_HARDWARE, MASKPGM2, 0, {} },
				{ "Psikyo", FK_HARDWARE, MASKPSIKYO, 0, {} },
				{ "Sony PSX-based", FK_HARDWARE, MASKPSX, 0, {} },
				{ "Sega", FK_NONE, 0, 1 << 6, {
					{ "SG-1000", FK_HARDWARE, MASKSG1000, 0, {} },
					{ "Master System", FK_HARDWARE, MASKSMS, 0, {} },
					{ "Megadrive", FK_HARDWARE, MASKMEGADRIVE, 0, {} },
					{ "Game Gear", FK_HARDWARE, MASKGG, 0, {} },
					{ "Sega Arcade", FK_HARDWARE, MASKSEGA, 0, {} },
				} },
				{ "Seta", FK_HARDWARE, MASKSETA, 0, {} },
				{ "Taito", FK_HARDWARE, MASKTAITO, 0, {} },
				{ "Technos", FK_HARDWARE, MASKTECHNOS, 0, {} },
				{ "Toaplan", FK_HARDWARE, MASKTOAPLAN, 0, {} },
				{ "PC-Engine", FK_HARDWARE, MASKPCENGINE, 0, {} },
				{ "ColecoVision", FK_HARDWARE, MASKCOLECO, 0, {} },
				{ "MSX", FK_HARDWARE, MASKMSX, 0, {} },
				{ "ZX Spectrum", FK_HARDWARE, MASKSPECTRUM, 0, {} },
				{ "NES", FK_HARDWARE, MASKNES, 0, {} },
				{ "FDS", FK_HARDWARE, MASKFDS, 0, {} },
				{ "SNES", FK_HARDWARE, MASKSNES, 0, {} },
				{ "GBA", FK_HARDWARE, MASKGBA, 0, {} },
				{ "Neo Geo Pocket", FK_HARDWARE, MASKNGP, 0, {} },
				{ "Fairchild Channel F", FK_HARDWARE, MASKCHANNELF, 0, {} },
				{ "Bally Astrocade", FK_HARDWARE, MASKASTROHOME, 0, {} },
				{ "Atari 2600", FK_HARDWARE, MASKATARI2600, 0, {} },
				{ "Misc (Pre-90s)", FK_HARDWARE, MASKMISCPRE90S, 0, {} },
				{ "Misc (Post-90s)", FK_HARDWARE, MASKMISCPOST90S, 0, {} },
			} },
		} },
	};
}

enum { ROLE_KIND = Qt::UserRole + 1, ROLE_MASK, ROLE_EXPANDBIT, ROLE_DRV };

class SelectDialog : public QDialog
{
public:
	QTreeWidget* pList = NULL;
	QTreeWidget* pFilters = NULL;
	QLabel* pPreview = NULL;
	QLabel* pTitle = NULL;
	QLabel* pInfoLabel[6] = {};
	QLineEdit* pInfoText[6] = {};
	QLabel* pDrvCount = NULL;
	QCheckBox* pAvailable = NULL;
	QCheckBox* pUnavailable = NULL;
	QCheckBox* pAutoExpand = NULL;
	QCheckBox* pShortName = NULL;
	QCheckBox* pAsciiOnly = NULL;
	QCheckBox* pSubDirs = NULL;
	QLineEdit* pSearch = NULL;
	QPushButton* pHwBtn[HWBTN_COUNT] = {};
	QPushButton* pPlay = NULL;
	QCheckBox* pApplyIps = NULL;
	QPushButton* pIpsManager = NULL;
	QTimer SearchTimer;
	QTimer RebuildTimer;
	QList<QTreeWidgetItem*> TopItems;
	QIcon StatusMissing, StatusWarning;
	bool bBuilding = false;
	bool bFilterSync = false;
	QPixmap PreviewPix, TitlePix;
	QTimer PreviewTimer;
	INT32 nPreviewIndex = 1;
	bool bPreviewTryParent = false;

	SelectDialog() : QDialog(NULL)
	{
		setWindowTitle(QStringLiteral(APP_TITLE " - Select Game"));
		setSizeGripEnabled(true);

		pTitle = MakeImageLabel();
		pPreview = MakeImageLabel();
		QGroupBox* pTitleBox = new QGroupBox(QStringLiteral("Title"), this);
		(new QVBoxLayout(pTitleBox))->addWidget(pTitle);
		QGroupBox* pPreviewBox = new QGroupBox(QStringLiteral("Preview"), this);
		(new QVBoxLayout(pPreviewBox))->addWidget(pPreview);

		pList = new QTreeWidget(this);
		pList->setColumnCount(2);
		pList->setHeaderLabels({ QStringLiteral("Game"), QStringLiteral("ROM") });
		pList->setUniformRowHeights(true);
		pList->setAllColumnsShowFocus(true);
		pList->setSelectionMode(QAbstractItemView::SingleSelection);
		pList->header()->setStretchLastSection(false);
		pList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
		pList->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
		pList->setContextMenuPolicy(Qt::CustomContextMenu);

		static const char* szLabels[6] = { "ROM:", "Info:", "Released:", "Game:", "Notes:", "Genre:" };
		static const INT32 nOrder[6] = { 3, 0, 1, 2, 5, 4 };
		QGridLayout* pInfo = new QGridLayout();
		for (INT32 r = 0; r < 6; r++) {
			const INT32 i = nOrder[r];
			pInfoLabel[i] = new QLabel(QString::fromUtf8(szLabels[i]), this);
			pInfoText[i] = new QLineEdit(this);
			pInfoText[i]->setReadOnly(true);
			pInfoText[i]->setFrame(false);
			pInfoText[i]->setFocusPolicy(Qt::ClickFocus);
			pInfo->addWidget(pInfoLabel[i], r, 0);
			pInfo->addWidget(pInfoText[i], r, 1);
		}
		pInfo->setColumnStretch(1, 1);
		pDrvCount = new QLabel(this);

		QGroupBox* pSelectBox = new QGroupBox(QStringLiteral("Select Game"), this);
		QVBoxLayout* pSelectLayout = new QVBoxLayout(pSelectBox);
		pSelectLayout->addWidget(pList, 1);
		pSelectLayout->addLayout(pInfo);
		{
			QHBoxLayout* pStatus = new QHBoxLayout();
			pStatus->addWidget(pDrvCount, 1);
			QPushButton* pGameInfo = new QPushButton(QStringLiteral("Game Info"), this);
			pGameInfo->setAutoDefault(false);
			connect(pGameInfo, &QPushButton::clicked, this, [this] {
				const INT32 nDrv = CurrentDriver();
				if (nDrv >= 0) {
					GameInfoDialogCreate(this, nDrv);
					RebuildEverything();
				} else {
					QMessageBox::critical(this, QStringLiteral("Error"), QStringLiteral("No driver selected"));
				}
			});
			pStatus->addWidget(pGameInfo);
			pSelectLayout->addLayout(pStatus);
		}

		QGroupBox* pOptions = new QGroupBox(QStringLiteral("Options"), this);
		pAvailable = new QCheckBox(QStringLiteral("Show available"), pOptions);
		pUnavailable = new QCheckBox(QStringLiteral("Show unavailable"), pOptions);
		pAutoExpand = new QCheckBox(QStringLiteral("Always show clones"), pOptions);
		pShortName = new QCheckBox(QStringLiteral("Use zipnames"), pOptions);
		pAsciiOnly = new QCheckBox(QStringLiteral("Latin text only"), pOptions);
		pSubDirs = new QCheckBox(QStringLiteral("Search subdirectories"), pOptions);
		QPushButton* pRomDirs = new QPushButton(QStringLiteral("ROMs Dirs..."), pOptions);
		QPushButton* pRescan = new QPushButton(QStringLiteral("Scan ROMs"), pOptions);
		QGridLayout* pOptLayout = new QGridLayout(pOptions);
		INT32 nRow = 0;
		for (QCheckBox* p : { pAvailable, pUnavailable, pAutoExpand, pShortName, pAsciiOnly, pSubDirs }) {
			pOptLayout->addWidget(p, nRow++, 0, 1, 2);
		}
		pOptLayout->addWidget(pRomDirs, nRow, 0);
		pOptLayout->addWidget(pRescan, nRow, 1);

		QHBoxLayout* pHwRow = new QHBoxLayout();
		for (INT32 i = 0; i < HWBTN_COUNT; i++) {
			pHwBtn[i] = new QPushButton(this);
			pHwBtn[i]->setAutoDefault(false);
			pHwBtn[i]->setToolTip(QStringLiteral("Hold Shift and press this button to lock in your current Hardware filter selection for this button!\nRight-click for more options."));
			pHwBtn[i]->setContextMenuPolicy(Qt::CustomContextMenu);
			pHwRow->addWidget(pHwBtn[i]);
		}

		QGroupBox* pFilterBox = new QGroupBox(QStringLiteral("Filters"), this);
		pFilters = new QTreeWidget(pFilterBox);
		pFilters->setHeaderHidden(true);
		pFilters->setUniformRowHeights(true);
		(new QVBoxLayout(pFilterBox))->addWidget(pFilters);

		QGroupBox* pSearchBox = new QGroupBox(QStringLiteral("Search"), this);
		pSearch = new QLineEdit(pSearchBox);
		pSearch->setClearButtonEnabled(true);
		(new QVBoxLayout(pSearchBox))->addWidget(pSearch);

		QGroupBox* pIpsBox = new QGroupBox(QStringLiteral("IPS"), this);
		pApplyIps = new QCheckBox(QStringLiteral("Apply Patches"), pIpsBox);
		pIpsManager = new QPushButton(QStringLiteral("IPS Manager"), pIpsBox);
		pIpsManager->setAutoDefault(false);
		QHBoxLayout* pIpsLayout = new QHBoxLayout(pIpsBox);
		pIpsLayout->addWidget(pApplyIps);
		pIpsLayout->addWidget(pIpsManager);
		pApplyIps->setEnabled(false);
		pIpsManager->setEnabled(false);

		QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), this);
		pPlay = new QPushButton(QStringLiteral("Play"), this);
		pCancel->setAutoDefault(false);
		pPlay->setAutoDefault(false);
		pRomDirs->setAutoDefault(false);
		pRescan->setAutoDefault(false);

		QHBoxLayout* pImages = new QHBoxLayout();
		pImages->addWidget(pTitleBox);
		pImages->addWidget(pPreviewBox);
		QVBoxLayout* pLeft = new QVBoxLayout();
		pLeft->addLayout(pImages, 0);
		pLeft->addWidget(pSelectBox, 1);
		QHBoxLayout* pButtons = new QHBoxLayout();
		pButtons->addStretch(1);
		pButtons->addWidget(pCancel);
		pButtons->addWidget(pPlay);
		QVBoxLayout* pRight = new QVBoxLayout();
		pRight->addWidget(pOptions);
		pRight->addLayout(pHwRow);
		pRight->addWidget(pFilterBox, 1);
		pRight->addWidget(pSearchBox);
		pRight->addWidget(pIpsBox);
		pRight->addLayout(pButtons);
		QHBoxLayout* pLayout = new QHBoxLayout(this);
		pLayout->addLayout(pLeft, 2);
		pLayout->addLayout(pRight, 1);

		IpsPatchExit();
		pSearch->setText(QString::fromUtf8(szSearchString));
		RefreshPanel();
		CreateFilters();
		HwPresetUpdateButtonText();
		HwPresetValidateActive();

		SearchTimer.setSingleShot(true);
		SearchTimer.setInterval(500);
		connect(&SearchTimer, &QTimer::timeout, this, [this] { RebuildEverything(); });
		PreviewTimer.setInterval(2500);
		connect(&PreviewTimer, &QTimer::timeout, this, [this] { UpdatePreview(false); });
		RebuildTimer.setSingleShot(true);
		RebuildTimer.setInterval(0);
		connect(&RebuildTimer, &QTimer::timeout, this, [this] { RebuildEverything(); });
		connect(pSearch, &QLineEdit::textEdited, this, [this] { SearchTimer.start(); });

		auto Toggle = [this](QCheckBox* p, INT32 nFlag) {
			connect(p, &QCheckBox::clicked, this, [this, nFlag] { nLoadMenuShowY ^= nFlag; RebuildEverything(); });
		};
		Toggle(pAvailable, AVAILABLE);
		Toggle(pUnavailable, UNAVAILABLE);
		Toggle(pAutoExpand, AUTOEXPAND);
		Toggle(pShortName, SHOWSHORT);
		Toggle(pAsciiOnly, ASCIIONLY);
		connect(pRomDirs, &QPushButton::clicked, this, [this] { RomsDirCreate(this); RebuildEverything(); });
		connect(pRescan, &QPushButton::clicked, this, [this] { LookupSubDirThreads(); bRescanRoms = true; CreateROMInfo(this); RebuildEverything(); });
		connect(pSubDirs, &QCheckBox::clicked, this, [] {
			nLoadMenuShowY ^= SEARCHSUBDIRS;
			LookupSubDirThreads();
		});
		connect(pCancel, &QPushButton::clicked, this, [this] { bDialogCancel = true; reject(); });
		connect(pPlay, &QPushButton::clicked, this, [this] { SelOkay(); });
		connect(pApplyIps, &QCheckBox::clicked, this, [](bool bChecked) { bDoIpsPatch = bChecked; });
		connect(pIpsManager, &QPushButton::clicked, this, [this] {
			const INT32 nDrv = CurrentDriver();
			if (nDrv < 0) return;
			nBurnDrvActive = nDrv;
			IpsManagerCreate(this);
			nBurnDrvActive = nDrv;
			pApplyIps->setEnabled(LoadIpsActivePatches() > 0);
			if (!pApplyIps->isEnabled()) { pApplyIps->setChecked(false); bDoIpsPatch = false; }
		});
		for (INT32 i = 0; i < HWBTN_COUNT; i++) {
			connect(pHwBtn[i], &QPushButton::clicked, this, [this, i] { HwPresetButton(i); });
			connect(pHwBtn[i], &QPushButton::customContextMenuRequested, this, [this, i](const QPoint& Pos) { HwPresetContextMenu(i, pHwBtn[i]->mapToGlobal(Pos)); });
		}
		connect(pList, &QTreeWidget::itemActivated, this, [this] { SelOkay(); });
		connect(pList, &QTreeWidget::currentItemChanged, this, [this] { SelectionChanged(); });
		connect(pList, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& Pos) { ListContextMenu(pList->viewport()->mapToGlobal(Pos)); });
		connect(pFilters, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem*, int) { FiltersChanged(); });
		connect(pFilters, &QTreeWidget::itemExpanded, this, [](QTreeWidgetItem* p) { nLoadMenuExpand |= p->data(0, ROLE_EXPANDBIT).toInt(); });
		connect(pFilters, &QTreeWidget::itemCollapsed, this, [](QTreeWidgetItem* p) { nLoadMenuExpand &= ~p->data(0, ROLE_EXPANDBIT).toInt(); });

		bool bFoundROMs = false;
		for (UINT32 i = 0; gameAv && i < nBurnDrvCount; i++) {
			if (gameAv[i]) {
				bFoundROMs = true;
				break;
			}
		}

		{
			QSize Want(qMax(nSelDlgWidth, 1000), qMax(nSelDlgHeight, 760));
			if (ScrnGetWindow() && ScrnGetWindow()->screen()) {
				Want = Want.boundedTo(ScrnGetWindow()->screen()->availableGeometry().size() - QSize(40, 80));
			}
			resize(Want);
		}

		RebuildEverything();

		if (nDialogSelect == -1) nDialogSelect = nOldDlgSelected;
		if (nDialogSelect > -1) {
			SelectDriver(nDialogSelect);
		}
		if (pList->currentItem() == NULL && pList->topLevelItemCount() > 0) {
			pList->setCurrentItem(pList->topLevelItem(0));
		}
		pList->setFocus();

		if (!bFoundROMs && bSkipStartupCheck == false) {
			QTimer::singleShot(0, this, [this] { RomsDirCreate(this); RebuildEverything(); });
		}
	}

	QLabel* MakeImageLabel()
	{
		QLabel* p = new QLabel(this);
		p->setAlignment(Qt::AlignCenter);
		p->setMinimumSize(213, 160);
		p->setMaximumHeight(200);
		p->setFrameStyle(QFrame::Panel | QFrame::Sunken);
		p->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		return p;
	}

	void resizeEvent(QResizeEvent* pEvent) override
	{
		QDialog::resizeEvent(pEvent);
		ShowImage(pPreview, PreviewPix);
		ShowImage(pTitle, TitlePix);
	}

	void done(int r) override
	{
		nSelDlgWidth = width();
		nSelDlgHeight = height();
		_tcsncpy(szSearchString, pSearch->text().toUtf8().constData(), 255);
		szSearchString[255] = 0;
		QDialog::done(r);
	}

	void RefreshPanel()
	{
		PreviewTimer.stop();
		PreviewPix = QPixmap();
		TitlePix = QPixmap();
		pPreview->clear();
		pTitle->clear();
		for (INT32 i = 0; i < 6; i++) {
			pInfoText[i]->clear();
			pInfoLabel[i]->setEnabled(false);
		}

		pAutoExpand->setChecked(nLoadMenuShowY & AUTOEXPAND);
		pAvailable->setChecked(nLoadMenuShowY & AVAILABLE);
		pUnavailable->setChecked(nLoadMenuShowY & UNAVAILABLE);
		pShortName->setChecked(nLoadMenuShowY & SHOWSHORT);
		pAsciiOnly->setChecked(nLoadMenuShowY & ASCIIONLY);
		pSubDirs->setChecked(nLoadMenuShowY & SEARCHSUBDIRS);
	}

	void RebuildEverything()
	{
		RefreshPanel();

		bBuilding = true;
		const INT32 nKeep = nDialogSelect;
		SelListMake();
		bBuilding = false;

		if (nKeep >= 0) {
			SelectDriver(nKeep);
		}
		if (pList->currentItem() == NULL && pList->topLevelItemCount() > 0) {
			pList->setCurrentItem(pList->topLevelItem(0));
		}
	}

	bool MatchesSearch(const QString& szSearch)
	{
		if (szSearch.isEmpty()) {
			return true;
		}
		const QString szFull = FromA(BurnDrvGetFullNameLocalised()).toLower();
		const QString szFullA = FromA(BurnDrvGetTextA(DRV_FULLNAME)).toLower();
		const QString szName = FromA(BurnDrvGetText(DRV_NAME));
		const QString szManufacturer = (FromA(BurnDrvGetText(DRV_MANUFACTURER)) + QStringLiteral(" ") + FromA(BurnDrvGetText(DRV_SYSTEM))).toLower();
		return szFull.contains(szSearch) || szFullA.contains(szSearch) || szName.contains(szSearch) || szManufacturer.contains(szSearch);
	}

	QTreeWidgetItem* MakeItem(QTreeWidgetItem* pParent, UINT32 nDrv, bool bIsParent)
	{
		const UINT32 nOld = nBurnDrvActive;
		nBurnDrvActive = nDrv;
		QTreeWidgetItem* pItem = pParent ? new QTreeWidgetItem(pParent) : new QTreeWidgetItem();
		if (pParent == NULL) {
			TopItems.append(pItem);
		}
		const QString szFull = FromA(RemoveSpace(BurnDrvGetFullNameLocalised((nLoadMenuShowY & ASCIIONLY) ? DRV_ASCIIONLY : 0)));
		const QString szZip = FromA(BurnDrvGetText(DRV_NAME));
		pItem->setText(0, (nLoadMenuShowY & SHOWSHORT) ? szZip : szFull);
		pItem->setText(1, (nLoadMenuShowY & SHOWSHORT) ? szFull : szZip);
		pItem->setData(0, ROLE_DRV, nDrv);
		if (bEnableIcons) {
			pItem->setSizeHint(0, QSize(1, nIconsSizeXY + 2));
		}

		QColor Back, Text;
		if (!bIsParent) {
			Back = QColor(0xD7, 0xD7, 0xD7);
			Text = QColor(0x3F, 0x3F, 0x3F);
		}
		if (!CheckWorkingStatus(nDrv)) {
			Text = QColor(0x7F, 0x7F, 0x7F);
		}
		if (CheckFavorites(BurnDrvGetTextA(DRV_NAME)) != -1) {
			Back = bIsParent ? QColor(0xE6, 0xFF, 0xE6) : QColor(0xD7, 0xE7, 0xD7);
		}
		for (INT32 c = 0; c < 2; c++) {
			if (Back.isValid()) {
				pItem->setBackground(c, Back);
				if (!Text.isValid()) pItem->setForeground(c, QColor(Qt::black));
			}
			if (Text.isValid()) pItem->setForeground(c, Text);
		}
		QIcon Status;
		if (gameAv && avOk) {
			if (gameAv[nDrv] == 0) {
				Status = StatusMissing;
			} else if (!(gameAv[nDrv] & 2)) {
				Status = StatusWarning;
			}
		}
		const QPixmap Drv = DrvIcon(nDrv);
		if (!Drv.isNull()) {
			const INT32 nSize = nIconsSizeXY;
			QPixmap Both(Status.isNull() ? nSize : nSize * 2 + 4, nSize);
			Both.fill(Qt::transparent);
			QPainter Painter(&Both);
			INT32 x = 0;
			if (!Status.isNull()) {
				Painter.drawPixmap(0, 0, Status.pixmap(nSize, nSize));
				x = nSize + 4;
			}
			Painter.drawPixmap(x, 0, Drv);
			Painter.end();
			pItem->setIcon(0, QIcon(Both));
		} else if (!Status.isNull()) {
			pItem->setIcon(0, Status);
		}
		if (!CheckWorkingStatus(nDrv)) {
			pItem->setToolTip(0, QStringLiteral("Not working"));
		}

		nBurnDrvActive = nOld;
		return pItem;
	}

	void SelListMake()
	{
		const QSignalBlocker Block(pList);
		pList->setUpdatesEnabled(false);
		pList->clear();
		TopItems.clear();
		StatusMissing = style()->standardIcon(QStyle::SP_MessageBoxCritical);
		StatusWarning = style()->standardIcon(QStyle::SP_MessageBoxWarning);
		pList->setIconSize(bEnableIcons ? QSize(nIconsSizeXY * 2 + 4, nIconsSizeXY) : QSize(16, 16));
		pList->setUniformRowHeights(false);
		pList->setUniformRowHeights(true);

		UINT32 nMissingDrvCount = 0;
		UINT32 nBoardROMCount = 0;
		UINT32 nShown = 0;

		LoadFavorites();

		const QString szSearch = pSearch->text().trimmed().toLower();

		std::vector<UINT32> Order(nBurnDrvCount);
		for (UINT32 i = 0; i < nBurnDrvCount; i++) Order[i] = i;
		if (nLoadMenuShowY & SHOWSHORT) {
			std::vector<QByteArray> Names(nBurnDrvCount);
			const UINT32 nOld = nBurnDrvActive;
			for (UINT32 i = 0; i < nBurnDrvCount; i++) {
				nBurnDrvActive = i;
				Names[i] = QByteArray(BurnDrvGetTextA(DRV_NAME)).toLower();
			}
			nBurnDrvActive = nOld;
			std::stable_sort(Order.begin(), Order.end(), [&Names](UINT32 a, UINT32 b) { return Names[a] < Names[b]; });
		}

		auto Filtered = [this, &szSearch, &nMissingDrvCount]() -> bool {
			if (gameAv && !gameAv[nBurnDrvActive]) nMissingDrvCount++;

			UINT64 nHardware = (UINT64)1 << (((UINT32)BurnDrvGetHardwareCode() >> 24) & 0x3f);
			if ((nHardware & MASKALL) && ((nHardware & nLoadMenuShowX) || (nHardware & MASKALL) == 0)) {
				return true;
			}
			if (gameAv && avOk && (!(nLoadMenuShowY & UNAVAILABLE)) && !gameAv[nBurnDrvActive]) {
				return true;
			}
			if (gameAv && avOk && (!(nLoadMenuShowY & AVAILABLE)) && gameAv[nBurnDrvActive]) {
				return true;
			}
			if (DoExtraFilters()) return true;
			if (!MatchesSearch(szSearch)) return true;
			return false;
		};

		QHash<QByteArray, QTreeWidgetItem*> Parents;
		const UINT32 nOldDrv = nBurnDrvActive;
		bool bMissingParents = false;

		for (UINT32 i : Order) {
			nBurnDrvActive = i;
			if (BurnDrvGetFlags() & BDF_BOARDROM) {
				nBoardROMCount++;
				continue;
			}
			if (BurnDrvGetText(DRV_PARENT) != NULL && (BurnDrvGetFlags() & BDF_CLONE)) {
				continue;
			}
			if (Filtered()) continue;
			Parents.insert(QByteArray(BurnDrvGetTextA(DRV_NAME)), MakeItem(NULL, i, true));
			nShown++;
		}

		for (UINT32 i : Order) {
			nBurnDrvActive = i;
			if (BurnDrvGetFlags() & BDF_BOARDROM) {
				continue;
			}
			if (BurnDrvGetTextA(DRV_PARENT) == NULL || !(BurnDrvGetFlags() & BDF_CLONE)) {
				continue;
			}
			if (Filtered()) continue;

			const QByteArray szParent(BurnDrvGetTextA(DRV_PARENT));
			QTreeWidgetItem* pParent = Parents.value(szParent, NULL);
			if (pParent == NULL) {
				const INT32 nParentDrv = BurnDrvGetIndex((char*)szParent.constData());
				if (nParentDrv >= 0) {
					pParent = MakeItem(NULL, nParentDrv, true);
					Parents.insert(szParent, pParent);
					bMissingParents = true;
					nShown++;
				}
				nBurnDrvActive = i;
			}
			MakeItem(pParent, i, false);
			nShown++;
		}

		if (bMissingParents) {
			std::vector<UINT32> Rank(nBurnDrvCount);
			for (UINT32 r = 0; r < Order.size(); r++) Rank[Order[r]] = r;
			std::stable_sort(TopItems.begin(), TopItems.end(), [&Rank](QTreeWidgetItem* a, QTreeWidgetItem* b) {
				return Rank[a->data(0, ROLE_DRV).toUInt()] < Rank[b->data(0, ROLE_DRV).toUInt()];
			});
		}
		pList->addTopLevelItems(TopItems);
		TopItems.clear();
		for (int t = 0; t < pList->topLevelItemCount(); t++) {
			QTreeWidgetItem* pParent = pList->topLevelItem(t);
			const UINT32 nParent = pParent->data(0, ROLE_DRV).toUInt();
			if (pParent->childCount() == 0) continue;
			if ((nLoadMenuShowY & AUTOEXPAND) || (gameAv && !gameAv[nParent]) || !CheckWorkingStatus(nParent)) {
				for (int c = 0; c < pParent->childCount(); c++) {
					const UINT32 nClone = pParent->child(c)->data(0, ROLE_DRV).toUInt();
					if ((gameAv && gameAv[nClone]) || (bSkipStartupCheck && (nLoadMenuShowY & AUTOEXPAND))) {
						pParent->setExpanded(true);
						break;
					}
				}
			}
		}
		nBurnDrvActive = nOldDrv;

		pList->setUpdatesEnabled(true);

		pDrvCount->setText(QStringLiteral("Showing %1 of %2 sets [%3 Unavailable sets]").arg(nShown).arg(nBurnDrvCount - nBoardROMCount).arg(nMissingDrvCount));
	}

	void SelectDriver(INT32 nDrv)
	{
		QTreeWidgetItemIterator It(pList);
		while (*It) {
			if ((*It)->data(0, ROLE_DRV).toInt() == nDrv) {
				pList->setCurrentItem(*It);
				pList->scrollToItem(*It, QAbstractItemView::PositionAtCenter);
				return;
			}
			++It;
		}
	}

	void AddFilters(QTreeWidgetItem* pParent, const std::vector<FilterDef>& Defs)
	{
		for (const FilterDef& d : Defs) {
			QTreeWidgetItem* pItem = pParent ? new QTreeWidgetItem(pParent) : new QTreeWidgetItem(pFilters);
			pItem->setText(0, QString::fromUtf8(d.szText));
			pItem->setData(0, ROLE_KIND, d.nKind);
			pItem->setData(0, ROLE_MASK, (qulonglong)d.nMask);
			pItem->setData(0, ROLE_EXPANDBIT, d.nExpandBit);
			if (!d.Children.empty()) {
				AddFilters(pItem, d.Children);
				if (pParent != NULL) {
					pItem->setFlags(pItem->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
				}
			} else if (d.nKind != FK_NONE) {
				pItem->setFlags(pItem->flags() | Qt::ItemIsUserCheckable);
				pItem->setCheckState(0, LeafShown(d.nKind, d.nMask) ? Qt::Checked : Qt::Unchecked);
			}
			if (d.nExpandBit && (nLoadMenuExpand & d.nExpandBit)) {
				pItem->setExpanded(true);
			}
		}
	}

	static bool LeafShown(INT32 nKind, UINT64 nMask)
	{
		switch (nKind) {
			case FK_FAVORITES:	return nLoadMenuFavoritesFilter != 0;
			case FK_BOARD:		return (nLoadMenuBoardTypeFilter & nMask) == 0;
			case FK_FAMILY:		return (nLoadMenuFamilyFilter & nMask) == 0;
			case FK_GENRE:		return (nLoadMenuGenreFilter & nMask) == 0;
			case FK_HARDWARE:	return (nLoadMenuShowX & nMask) == 0;
		}
		return true;
	}

	void CreateFilters()
	{
		const QSignalBlocker Block(pFilters);
		bFilterSync = true;
		pFilters->clear();
		AddFilters(NULL, FilterTree());
		bFilterSync = false;
	}

	void SyncFilterChecks()
	{
		const QSignalBlocker Block(pFilters);
		bFilterSync = true;
		QTreeWidgetItemIterator It(pFilters);
		while (*It) {
			const INT32 nKind = (*It)->data(0, ROLE_KIND).toInt();
			if (nKind != FK_NONE) {
				(*It)->setCheckState(0, LeafShown(nKind, (*It)->data(0, ROLE_MASK).toULongLong()) ? Qt::Checked : Qt::Unchecked);
			}
			++It;
		}
		bFilterSync = false;
	}

	void FiltersChanged()
	{
		if (bFilterSync) {
			return;
		}
		QTreeWidgetItemIterator It(pFilters);
		while (*It) {
			const INT32 nKind = (*It)->data(0, ROLE_KIND).toInt();
			const UINT64 nMask = (*It)->data(0, ROLE_MASK).toULongLong();
			const bool bShown = ((*It)->checkState(0) == Qt::Checked);
			switch (nKind) {
				case FK_FAVORITES:	nLoadMenuFavoritesFilter = bShown ? 1 : 0; break;
				case FK_BOARD:		nLoadMenuBoardTypeFilter = bShown ? (nLoadMenuBoardTypeFilter & ~(INT32)nMask) : (nLoadMenuBoardTypeFilter | (INT32)nMask); break;
				case FK_FAMILY:		nLoadMenuFamilyFilter = bShown ? (nLoadMenuFamilyFilter & ~(INT32)nMask) : (nLoadMenuFamilyFilter | (INT32)nMask); break;
				case FK_GENRE:		nLoadMenuGenreFilter = bShown ? (nLoadMenuGenreFilter & ~(INT32)nMask) : (nLoadMenuGenreFilter | (INT32)nMask); break;
				case FK_HARDWARE:	nLoadMenuShowX = bShown ? (nLoadMenuShowX & ~nMask) : (nLoadMenuShowX | nMask); break;
			}
			++It;
		}
		HwPresetSetActive(-1);
		RebuildTimer.start();
	}


	QString HwPresetGetName(INT32 nBtn)
	{
		if (szLoadMenuHwButtonName[nBtn][0]) {
			return QString::fromUtf8(szLoadMenuHwButtonName[nBtn]).left(HWPRESET_NAME_MAXLEN);
		}
		switch (nBtn) {
			case 0:  return QStringLiteral("Arcade");
			case 1:  return QStringLiteral("Console");
			default: return QStringLiteral("Preset %1").arg(nBtn - 1);
		}
	}

	void HwPresetUpdateButtonText()
	{
		for (INT32 i = 0; i < HWBTN_COUNT; i++) {
			pHwBtn[i]->setText(HwPresetGetName(i));
			pHwBtn[i]->setStyleSheet(i == nLoadMenuHwActiveBtn ? QStringLiteral("QPushButton { background: #cce4f7; border: 1px solid #0078d7; color: black; padding: 3px; }") : QString());
		}
	}

	static UINT64 HwPresetGetMask(INT32 nBtn)
	{
		if (nLoadMenuHwButton[nBtn] & HWBTN_DEFAULT) {
			switch (nBtn) {
				case 0:  return MASKALL & ~MASKARCADE;
				case 1:  return MASKALL & ~MASKCONSOLE;
				default: return 0;
			}
		}
		return nLoadMenuHwButton[nBtn] & MASKALL;
	}

	void HwPresetSetActive(INT32 nBtn)
	{
		if (nBtn == nLoadMenuHwActiveBtn) return;
		nLoadMenuHwActiveBtn = nBtn;
		HwPresetUpdateButtonText();
	}

	void HwPresetValidateActive()
	{
		if (nLoadMenuHwActiveBtn < 0 || nLoadMenuHwActiveBtn >= HWBTN_COUNT || HwPresetGetMask(nLoadMenuHwActiveBtn) != (nLoadMenuShowX & MASKALL)) {
			HwPresetSetActive(-1);
		}
	}

	void SetHardwareFilter(UINT64 nHidden)
	{
		nLoadMenuShowX = (nLoadMenuShowX & ~MASKALL) | (nHidden & MASKALL);
		SyncFilterChecks();
		RebuildEverything();
	}

	bool HwPresetConfirm(INT32 nBtn, const QString& szFormat)
	{
		return QMessageBox::question(this, QStringLiteral("Hardware Filter Button"), szFormat.arg(HwPresetGetName(nBtn)), QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Ok;
	}

	void HwPresetSave(INT32 nBtn)
	{
		if (!HwPresetConfirm(nBtn, QStringLiteral("Overwrite \"%1\" with the current Hardware filter selection?"))) return;
		nLoadMenuHwButton[nBtn] = nLoadMenuShowX & MASKALL;
		HwPresetSetActive(nBtn);
		HwPresetUpdateButtonText();
	}

	void HwPresetReset(INT32 nBtn)
	{
		if (!HwPresetConfirm(nBtn, QStringLiteral("Reset \"%1\" back to its default name and selection?"))) return;
		nLoadMenuHwButton[nBtn] = HWBTN_DEFAULT;
		szLoadMenuHwButtonName[nBtn][0] = 0;
		HwPresetUpdateButtonText();
		HwPresetValidateActive();
	}

	void HwPresetButton(INT32 nBtn)
	{
		if (QApplication::keyboardModifiers() & Qt::ShiftModifier) {
			HwPresetSave(nBtn);
			return;
		}
		SetHardwareFilter(HwPresetGetMask(nBtn));
		HwPresetSetActive(nBtn);

		pList->setFocus(Qt::OtherFocusReason);
	}

	void HwPresetRename(INT32 nBtn)
	{
		bool bOk = false;
		const QString szName = QInputDialog::getText(this, QStringLiteral("Rename Preset Button"), QStringLiteral("Button text:"), QLineEdit::Normal, HwPresetGetName(nBtn), &bOk);
		if (bOk) {
			const QByteArray szUtf8 = szName.left(HWPRESET_NAME_MAXLEN).toUtf8();
			_tcsncpy(szLoadMenuHwButtonName[nBtn], szUtf8.constData(), MAX_PATH - 1);
			szLoadMenuHwButtonName[nBtn][MAX_PATH - 1] = 0;
			HwPresetUpdateButtonText();
		}
	}

	void HwPresetContextMenu(INT32 nBtn, const QPoint& GlobalPos)
	{
		QMenu Menu(this);
		QAction* pSet = Menu.addAction(QStringLiteral("Set preset"));
		QAction* pRename = Menu.addAction(QStringLiteral("Rename button..."));
		Menu.addSeparator();
		QAction* pReset = Menu.addAction(QStringLiteral("Reset to default"));
		QAction* pChosen = Menu.exec(GlobalPos);
		if (pChosen == pSet) HwPresetSave(nBtn);
		else if (pChosen == pRename) HwPresetRename(nBtn);
		else if (pChosen == pReset) HwPresetReset(nBtn);
	}


	INT32 CurrentDriver()
	{
		QTreeWidgetItem* pItem = pList->currentItem();
		return pItem ? pItem->data(0, ROLE_DRV).toInt() : -1;
	}

	void ListContextMenu(const QPoint& GlobalPos)
	{
		const INT32 nDrv = CurrentDriver();
		if (nDrv < 0) return;
		const UINT32 nOld = nBurnDrvActive;
		nBurnDrvActive = nDrv;
		const bool bFav = CheckFavorites(BurnDrvGetTextA(DRV_NAME)) != -1;
		nBurnDrvActive = nOld;

		QMenu Menu(this);
		QAction* pPlayAct = Menu.addAction(QStringLiteral("Play"));
		QAction* pInfoAct = Menu.addAction(QStringLiteral("View Game Information"));
		QAction* pEmmaAct = Menu.addAction(QStringLiteral("View in Arcade Database"));
		pEmmaAct->setEnabled(!nVidFullscreen);
		QAction* pFav = Menu.addAction(QStringLiteral("Favorite"));
		pFav->setCheckable(true);
		pFav->setChecked(bFav);
		Menu.addSeparator();
		QAction* pRomDataAct = Menu.addAction(QStringLiteral("Export to RomData template"));
		QAction* pChosen = Menu.exec(GlobalPos);
		if (pChosen == pPlayAct) {
			SelOkay();
		} else if (pChosen == pInfoAct) {
			GameInfoDialogCreate(this, nDrv);
			RebuildEverything();
		} else if (pChosen == pEmmaAct) {
			nBurnDrvActive = nDrv;
			const QString szUrl = QStringLiteral("http://adb.arcadeitalia.net/dettaglio_mame.php?game_name=") + QString::fromUtf8(fbn_to_mame(BurnDrvGetText(DRV_NAME)));
			nBurnDrvActive = nOld;
			QDesktopServices::openUrl(QUrl(szUrl));
		} else if (pChosen == pFav) {
			nBurnDrvActive = nDrv;
			ToggleFavorite();
			nBurnDrvActive = nOld;
			RebuildEverything();
		} else if (pChosen == pRomDataAct) {
			RomDataExportTemplate(this, nDrv);
		}
	}

	QString OpenPreview(INT32 nIndex, const TCHAR* szPath)
	{
		const QString szBase = QString::fromUtf8(szPath);
		auto Find = [&](const char* szName) -> QString {
			const QString szGame = szBase + FromA(szName);
			if (nIndex <= 1 && QFileInfo::exists(szGame + QStringLiteral(".png"))) {
				return szGame + QStringLiteral(".png");
			}
			const QString szFile = szGame + QString::asprintf(" [%02i].png", nIndex);
			return QFileInfo::exists(szFile) ? szFile : QString();
		};
		QString szFile = Find(BurnDrvGetTextA(DRV_NAME));
		if (nIndex <= 1) {
			bPreviewTryParent = szFile.isEmpty();
		}
		if (szFile.isEmpty() && BurnDrvGetTextA(DRV_PARENT) && bPreviewTryParent) {
			szFile = Find(BurnDrvGetTextA(DRV_PARENT));
		}
		return szFile;
	}

	QPixmap LoadImage(INT32 nIndex, const TCHAR* szPath, const char* szPrefix)
	{
		const QString szFile = OpenPreview(nIndex, szPath);
		QPixmap Pix;
		if (!szFile.isEmpty() && Pix.load(szFile)) {
			return Pix;
		}
		return QtLoadSupportImage(szPath, szPrefix);
	}

	void UpdatePreview(bool bReset)
	{
		const INT32 nOldIndex = bReset ? -1 : nPreviewIndex;
		nPreviewIndex = bReset ? 1 : nPreviewIndex + 1;
		if (bReset) {
			PreviewTimer.stop();
		}
		if (nDialogSelect < 0) {
			return;
		}
		nBurnDrvActive = nDialogSelect;
		if (nPreviewIndex == nOldIndex) {
			return;
		}

		QString szFile = OpenPreview(nPreviewIndex, szAppPreviewsPath);
		if (szFile.isEmpty() && nPreviewIndex > 1) {
			if (nPreviewIndex == 2) {
				PreviewTimer.stop();
				return;
			}
			nPreviewIndex = 1;
			szFile = OpenPreview(nPreviewIndex, szAppPreviewsPath);
		}

		QPixmap Pix;
		if (szFile.isEmpty() || !Pix.load(szFile)) {
			Pix = QtLoadSupportImage(szAppPreviewsPath, "previews");
		}
		if (Pix.isNull()) {
			PreviewTimer.stop();
			PreviewPix = QPixmap();
			ShowImage(pPreview, PreviewPix);
			return;
		}
		PreviewPix = Pix;
		ShowImage(pPreview, PreviewPix);
		PreviewTimer.start();
	}

	void ShowImage(QLabel* pLabel, const QPixmap& Pix)
	{
		if (Pix.isNull()) {
			pLabel->clear();
			return;
		}
		const qreal fDpr = devicePixelRatioF();
		QPixmap Scaled = Pix.scaled(pLabel->contentsRect().size() * fDpr, Qt::KeepAspectRatio, Qt::SmoothTransformation);
		Scaled.setDevicePixelRatio(fDpr);
		pLabel->setPixmap(Scaled);
	}

	void SelectionChanged()
	{
		if (bBuilding) return;
		const INT32 nDrv = CurrentDriver();
		if (nDrv < 0) return;

		nBurnDrvActive = nDrv;
		nDialogSelect = nDrv;

		pApplyIps->setChecked(false);
		bDoIpsPatch = false;
		if (GetIpsNumPatches() && !nShowMVSCartsOnly) {
			pIpsManager->setEnabled(true);
			pApplyIps->setEnabled(LoadIpsActivePatches() > 0);
		} else {
			pIpsManager->setEnabled(false);
			pApplyIps->setEnabled(false);
		}

		UpdatePreview(true);
		TitlePix = LoadImage(0, szAppTitlesPath, "titles");
		ShowImage(pTitle, TitlePix);

		const INT32 nGetTextFlags = (nLoadMenuShowY & ASCIIONLY) ? DRV_ASCIIONLY : 0;

		{
			QString s = FromA(BurnDrvGetText(DRV_NAME));
			bool bBracket = false;
			if ((BurnDrvGetFlags() & BDF_CLONE) && BurnDrvGetTextA(DRV_PARENT)) {
				s += QStringLiteral(" (Clone of %1").arg(FromA(BurnDrvGetText(DRV_PARENT)));
				const INT32 nParent = BurnDrvGetIndex(BurnDrvGetTextA(DRV_PARENT));
				if (nParent >= 0) {
					const UINT32 nOld = nBurnDrvActive;
					nBurnDrvActive = nParent;
					if (BurnDrvGetText(DRV_PARENT)) {
						s += QStringLiteral(", uses ROMs from %1").arg(FromA(BurnDrvGetText(DRV_PARENT)));
					}
					nBurnDrvActive = nOld;
				}
				bBracket = true;
			} else if (BurnDrvGetTextA(DRV_PARENT)) {
				s += QStringLiteral("%1uses ROMs from %2").arg(bBracket ? QStringLiteral(", ") : QStringLiteral(" (")).arg(FromA(BurnDrvGetText(DRV_PARENT)));
				bBracket = true;
			}
			if (BurnDrvGetTextA(DRV_SAMPLENAME)) {
				s += QStringLiteral("%1uses samples from %2").arg(bBracket ? QStringLiteral(", ") : QStringLiteral(" (")).arg(FromA(BurnDrvGetText(DRV_SAMPLENAME)));
				bBracket = true;
			}
			if (bBracket) s += QStringLiteral(")");
			SetInfo(0, s, true);
		}
		{
			QStringList Parts;
			if (BurnDrvGetFlags() & BDF_PROTOTYPE) Parts << QStringLiteral("Prototype");
			if (BurnDrvGetFlags() & BDF_BOOTLEG)   Parts << QStringLiteral("Bootleg");
			if (BurnDrvGetFlags() & BDF_HACK)      Parts << QStringLiteral("Hack");
			if (BurnDrvGetFlags() & BDF_HOMEBREW)  Parts << QStringLiteral("Homebrew");
			if (BurnDrvGetFlags() & BDF_DEMO)      Parts << QStringLiteral("Demo");
			Parts << QStringLiteral("%1 Player%2").arg(BurnDrvGetMaxPlayers()).arg(BurnDrvGetMaxPlayers() != 1 ? QStringLiteral("s Max") : QString());
			if (BurnDrvGetText(DRV_BOARDROM)) Parts << QStringLiteral("uses Board-ROMs from %1").arg(FromA(BurnDrvGetText(DRV_BOARDROM)));
			if (!BurnDrvIsWorking()) Parts << QStringLiteral("not working");
			SetInfo(1, Parts.join(QStringLiteral(", ")), true);
		}
		{
			const bool bMVS = ((BurnDrvGetHardwareCode() & HARDWARE_SNK_MVS) == HARDWARE_SNK_MVS) && ((BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK) == HARDWARE_SNK_NEOGEO);
			SetInfo(2, QStringLiteral("%1 (%2, %3 Hardware)")
				.arg(BurnDrvGetTextA(DRV_MANUFACTURER) ? FromA(BurnDrvGetText(nGetTextFlags | DRV_MANUFACTURER)) : QStringLiteral("Unknown"))
				.arg(FromA(BurnDrvGetText(DRV_DATE)))
				.arg(bMVS ? QStringLiteral("Neo Geo MVS Cartidge") : FromA(BurnDrvGetText(nGetTextFlags | DRV_SYSTEM))), true);
		}
		{
			QString s = FromA(BurnDrvGetFullNameLocalised(nGetTextFlags));
			TCHAR* pszName;
			while ((pszName = BurnDrvGetText(nGetTextFlags | DRV_NEXTNAME | DRV_FULLNAME)) != NULL) {
				s += QStringLiteral(" • ") + FromA(pszName);
			}
			SetInfo(3, s, !s.isEmpty());
		}
		{
			QString s = BurnDrvGetTextA(DRV_COMMENT) ? FromA(BurnDrvGetText(nGetTextFlags | DRV_COMMENT)) : QString();
			if (BurnDrvGetFlags() & BDF_HISCORE_SUPPORTED) {
				s += (s.isEmpty() ? QString() : QStringLiteral(", ")) + QStringLiteral("High Scores Supported");
			}
			SetInfo(4, s, true);
		}
		SetInfo(5, QtGenreInfo(), true);
	}

	void SetInfo(INT32 i, const QString& s, bool bEnable)
	{
		pInfoText[i]->setText(s);
		pInfoText[i]->setCursorPosition(0);
		pInfoLabel[i]->setEnabled(bEnable);
	}

	void SelOkay()
	{
		const INT32 nSelect = CurrentDriver();
		if (nSelect < 0) {
			return;
		}

		if (!CheckWorkingStatus(nSelect)) {
			if (QMessageBox::warning(this, QStringLiteral("Warning"), QStringLiteral("This game isn't working. Load it anyway?"), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::No) {
				return;
			}
		}
		nDialogSelect = nSelect;
		nBurnDrvActive = nSelect;
		IpsPatchInit();
		bDialogCancel = false;
		accept();
	}
};

}

INT32 SelDialog(INT32 nMVSCartsOnly, QWidget* pParent)
{
	const UINT32 nOldSelect = nBurnDrvActive;
	nShowMVSCartsOnly = nMVSCartsOnly;
	RomDataStateBackup();

	if (bDrvOkay) {
		nOldDlgSelected = nBurnDrvActive;
	}

	CreateROMInfo(pParent);

	bDialogCancel = true;
	{
		SelectDialog Dlg;
		ScrnPrepareDialog(&Dlg);
		if (Dlg.windowHandle() && ScrnGetWindow()) {
			Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
		}
		Dlg.exec();
	}

	nBurnDrvActive = nOldSelect;
	nShowMVSCartsOnly = 0;
	if (bDialogCancel) {
		RomDataStateRestore();
	}

	return bDialogCancel ? -1 : nDialogSelect;
}


namespace {

QString MvsRomText()
{
	QString s = QString::fromUtf8(BurnDrvGetText(DRV_NAME));
	bool bBracket = false;
	if ((BurnDrvGetFlags() & BDF_CLONE) && BurnDrvGetTextA(DRV_PARENT)) {
		s += QStringLiteral(" (Clone of %1").arg(QString::fromUtf8(BurnDrvGetText(DRV_PARENT)));
		const INT32 nParent = BurnDrvGetIndex(BurnDrvGetTextA(DRV_PARENT));
		if (nParent >= 0) {
			const UINT32 nOld = nBurnDrvActive;
			nBurnDrvActive = nParent;
			if (BurnDrvGetText(DRV_PARENT)) {
				s += QStringLiteral(", uses ROMs from %1").arg(QString::fromUtf8(BurnDrvGetText(DRV_PARENT)));
			}
			nBurnDrvActive = nOld;
		}
		bBracket = true;
	} else if (BurnDrvGetTextA(DRV_PARENT)) {
		s += QStringLiteral("%1uses ROMs from %2").arg(bBracket ? QStringLiteral(", ") : QStringLiteral(" (")).arg(QString::fromUtf8(BurnDrvGetText(DRV_PARENT)));
		bBracket = true;
	}
	if (BurnDrvGetText(DRV_BOARDROM)) {
		s += QStringLiteral("%1uses Board-ROMs from %2").arg(bBracket ? QStringLiteral(", ") : QStringLiteral(" (")).arg(QString::fromUtf8(BurnDrvGetText(DRV_BOARDROM)));
		bBracket = true;
	}
	if (bBracket) s += QStringLiteral(")");
	return s;
}

QString MvsReleaseText()
{
	const INT32 nGetTextFlags = (nLoadMenuShowY & ASCIIONLY) ? DRV_ASCIIONLY : 0;
	return QStringLiteral("%1 (%2, %3 %4)")
		.arg(BurnDrvGetTextA(DRV_MANUFACTURER) ? QString::fromUtf8(BurnDrvGetText(nGetTextFlags | DRV_MANUFACTURER)) : QStringLiteral("Unknown"))
		.arg(QString::fromUtf8(BurnDrvGetText(DRV_DATE)))
		.arg(QString::fromUtf8(BurnDrvGetText(nGetTextFlags | DRV_SYSTEM)))
		.arg((BurnDrvGetHardwareCode() & HARDWARE_PREFIX_CARTRIDGE) ? QStringLiteral("Cartridge") : QStringLiteral("Hardware"));
}

QString MvsGameText()
{
	const INT32 nGetTextFlags = (nLoadMenuShowY & ASCIIONLY) ? DRV_ASCIIONLY : 0;
	QString s = QString::fromUtf8(BurnDrvGetFullNameLocalised(nGetTextFlags));
	TCHAR* pszName;
	while ((pszName = BurnDrvGetText(nGetTextFlags | DRV_NEXTNAME | DRV_FULLNAME)) != NULL) {
		s += QStringLiteral(SEPERATOR_2) + QString::fromUtf8(pszName);
	}
	if (BurnDrvGetText(nGetTextFlags | DRV_COMMENT)) {
		s += QStringLiteral(SEPERATOR_1) + QString::fromUtf8(BurnDrvGetText(nGetTextFlags | DRV_COMMENT));
	}
	return s;
}

}

int SelMVSDialog()
{
	UINT32 nPrevDrvSelect[6];
	for (INT32 i = 0; i < 6; i++) {
		nPrevDrvSelect[i] = nBurnDrvSelect[i];
	}

	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("Select cartridges to load..."));
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && ScrnGetWindow()) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}

	QLabel* pCart[6];
	QLineEdit* pRomName[6];
	QLineEdit* pComment[6];
	QLineEdit* pSystem[6];
	QGridLayout* pGrid = new QGridLayout();
	QGroupBox* pBox = new QGroupBox(&Dlg);
	pBox->setLayout(pGrid);

	auto MakeText = [&Dlg]() {
		QLineEdit* p = new QLineEdit(&Dlg);
		p->setReadOnly(true);
		p->setFrame(false);
		p->setFocusPolicy(Qt::NoFocus);
		p->setStyleSheet(QStringLiteral("background: transparent;"));
		return p;
	};

	auto UpdateSlot = [&](INT32 nSlot) {
		const UINT32 nOldSelect = nBurnDrvActive;
		pRomName[nSlot]->clear();
		pComment[nSlot]->clear();
		pSystem[nSlot]->clear();
		QPixmap Pix;
		nBurnDrvActive = nPrevDrvSelect[nSlot];
		if (nBurnDrvActive < nBurnDrvCount) {
			Pix = QtLoadSupportImage(szAppTitlesPath, "titles");
			pRomName[nSlot]->setText(MvsRomText());
			pSystem[nSlot]->setText(MvsReleaseText());
			pComment[nSlot]->setText(MvsGameText());
			for (QLineEdit* p : { pRomName[nSlot], pSystem[nSlot], pComment[nSlot] }) p->setCursorPosition(0);
		} else {
			pRomName[nSlot]->setText(QStringLiteral("Empty"));
		}
		if (Pix.isNull()) {
			pCart[nSlot]->clear();
		} else {
			pCart[nSlot]->setPixmap(Pix.scaled(pCart[nSlot]->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
		}
		nBurnDrvActive = nOldSelect;
	};

	const INT32 nLine = Dlg.fontMetrics().height();
	std::vector<QWidget*> TabOrder;
	for (INT32 i = 0; i < 6; i++) {
		pCart[i] = new QLabel(&Dlg);
		pCart[i]->setFixedSize(nLine * 4, nLine * 3);
		pCart[i]->setFrameStyle(QFrame::Panel | QFrame::Sunken);
		pCart[i]->setAlignment(Qt::AlignCenter);
		pRomName[i] = MakeText();
		pComment[i] = MakeText();
		pSystem[i] = MakeText();
		QPushButton* pClear = new QPushButton(QStringLiteral("Clear"), &Dlg);
		QPushButton* pSelect = new QPushButton(QStringLiteral("Select..."), &Dlg);
		pClear->setAutoDefault(false);
		pSelect->setAutoDefault(false);
		TabOrder.push_back(pClear);
		TabOrder.push_back(pSelect);

		QHBoxLayout* pTop = new QHBoxLayout();
		pTop->addWidget(new QLabel(QStringLiteral("Slot %1").arg(i + 1), &Dlg));
		pTop->addWidget(pRomName[i], 1);
		QVBoxLayout* pText = new QVBoxLayout();
		pText->setSpacing(0);
		pText->addLayout(pTop);
		pText->addWidget(pComment[i]);
		pText->addWidget(pSystem[i]);
		QVBoxLayout* pButtons = new QVBoxLayout();
		pButtons->addWidget(pClear);
		pButtons->addWidget(pSelect);

		pGrid->addWidget(pCart[i], i, 0);
		pGrid->addLayout(pText, i, 1);
		pGrid->addLayout(pButtons, i, 2);
		pGrid->setColumnStretch(1, 1);
		pGrid->setColumnMinimumWidth(1, nLine * 26);

		QObject::connect(pClear, &QPushButton::clicked, &Dlg, [&, i] {
			nBurnDrvSelect[i] = ~0U;
			nPrevDrvSelect[i] = ~0U;
			UpdateSlot(i);
		});
		QObject::connect(pSelect, &QPushButton::clicked, &Dlg, [&, i] {
			const INT32 nDrv = SelDialog(HARDWARE_PREFIX_CARTRIDGE | HARDWARE_SNK_NEOGEO, &Dlg);
			if (nDrv >= 0) {
				nBurnDrvSelect[i] = nDrv;
				nPrevDrvSelect[i] = nDrv;
			}
			UpdateSlot(i);
		});
	}

	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), &Dlg);
	pOk->setDefault(true);
	pCancel->setAutoDefault(false);
	QHBoxLayout* pBottom = new QHBoxLayout();
	pBottom->addStretch(1);
	pBottom->addWidget(pCancel);
	pBottom->addWidget(pOk);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addWidget(pBox);
	pLayout->addLayout(pBottom);

	TabOrder.insert(TabOrder.begin(), { pOk, pCancel });
	for (size_t i = 1; i < TabOrder.size(); i++) {
		QWidget::setTabOrder(TabOrder[i - 1], TabOrder[i]);
	}
	pOk->setFocus();

	for (INT32 i = 0; i < 6; i++) {
		UpdateSlot(i);
	}

	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&] {
		if (nPrevDrvSelect[0] == ~0U) {
			QMessageBox::critical(&Dlg, QStringLiteral("Error"), QStringLiteral("No driver has been selected for slot 1."));
			return;
		}
		Dlg.accept();
	});
	QObject::connect(pCancel, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });

	const bool bOk = (Dlg.exec() == QDialog::Accepted);
	for (INT32 i = 0; i < 6; i++) {
		nBurnDrvSelect[i] = nPrevDrvSelect[i];
	}
	return bOk ? 0 : 1;
}
