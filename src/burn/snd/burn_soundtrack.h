// burn_soundtrack: which soundtrack the running game plays
//
// One list for every kind of soundtrack pack: the game's own music, the OST pack (burn_ost.h) and
// the CPS+ recordings (burn_cpsplus.h).  Frontends only draw the list and call BurnSoundtrackSelect().
// The choice is saved in config/games/<game>_ost.ini.

#ifndef BURN_SOUNDTRACK_H
#define BURN_SOUNDTRACK_H

#include "burn_ost.h"

// frontend ------------------------------------------------------------------

INT32 BurnSoundtrackGetCount();			// 0 = no soundtrack packs for this game, 1 = a recording that plays by itself, else 1 (Original) + packs
const char *BurnSoundtrackGetName(INT32 nIndex);	// 0 = "Original" (or that recording), UTF-8
INT32 BurnSoundtrackGetSelected();		// a game with a music menu of its own can change this
INT32 BurnSoundtrackSelect(INT32 nIndex);	// returns 1 if it is heard right away, 0 = after the game's next reset
INT32 BurnSoundtrackGetVolume();		// volume of the packs in %, not of the game's own music
void  BurnSoundtrackSetVolume(INT32 nPercent);	// 75, 100, 125 or 150

// driver --------------------------------------------------------------------

void  BurnSoundtrackInit();	// after BurnOstInit() (and CpsPlusInit())
void  BurnSoundtrackReset();	// after BurnOstReset()
void  BurnSoundtrackFrame();	// before BurnOstFrame()
void  BurnSoundtrackExit();	// before BurnOstExit()

#endif
