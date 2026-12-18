#include "burner.h"

bool BurnerDrvIsCDSystem()
{
	const UINT32 nHardware = BurnDrvGetHardwareCode() & HARDWARE_PUBLIC_MASK;
	return (nHardware == HARDWARE_SNK_NEOCD || nHardware == HARDWARE_PCENGINE_PCE_CD || nHardware == HARDWARE_SEGA_MEGACD || nHardware == HARDWARE_SONY_PSX_CONSOLE);
}

void Reinitialise()
{
	POST_INITIALISE_MESSAGE;
	VidReInitialise();
}

void ReinitialiseVideo()
{
	VidReInitialise();
	VidInit();
	ScrnSize();
}

bool AppProcessKeyboardInput()
{
	return true;
}

