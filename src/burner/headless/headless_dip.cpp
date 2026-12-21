// Headless DIP switch access for FinalBurn Neo.
// Author: Leonardo Kasperavičius
//
// Built originally to support OpenEmu-Silicon
// (https://github.com/OpenEmu-Silicon/OpenEmu-Silicon).
//
// Lists the loaded driver's DIP switch groups and options and changes them, the
// way the Windows and SDL burners' DIP dialogs do. Settings live in the DIP
// GameInp constants, which InputMake copies to the driver every frame, and are
// kept in the game's .ini (ConfigGameSave), so they survive a restart.
// Subject to the FB Neo license (see src/license.txt).

#include "burner.h"
#include "fbheadless.h"

#define HL_MAX_DIP_GROUPS  128
#define HL_MAX_DIP_OPTIONS 64

struct HLDipGroup {
	const char *name;
	int nOptions;
	int option[HL_MAX_DIP_OPTIONS]; // BurnDIPInfo index of each visible option
};

static HLDipGroup hlGroups[HL_MAX_DIP_GROUPS];
static int hlGroupCount = 0;

static int hl_dip_offset(void)
{
	BurnDIPInfo bdi;
	for (int i = 0; BurnDrvGetDIPInfo(&bdi, i) == 0; i++) {
		if (bdi.nFlags == 0xF0)
			return bdi.nInput;
	}
	return 0;
}

static int hl_matches(const BurnDIPInfo *bdi, int offset)
{
	UINT32 n = (UINT32)(bdi->nInput + offset);
	if (n >= nGameInpCount)
		return 0;
	return (GameInp[n].Input.Constant.nConst & bdi->nMask) == bdi->nSetting;
}

// An option's low nibble counts its own entry plus trailing condition entries
// (another switch's value). With 0x80 the conditions must not hold.
static int hl_conditions_hold(int index, int offset)
{
	BurnDIPInfo bdi;
	if (BurnDrvGetDIPInfo(&bdi, index))
		return 0;
	int count = bdi.nFlags & 0x0F;
	int negate = bdi.nFlags & 0x80;
	for (int j = 1; j < count; j++) {
		BurnDIPInfo cond;
		if (BurnDrvGetDIPInfo(&cond, index + j))
			return 0;
		int m = hl_matches(&cond, offset);
		if (negate ? m : !m)
			return 0;
	}
	return 1;
}

// Rebuilt on every query: cheap, and visible options depend on other switches.
static void hl_build(void)
{
	hlGroupCount = 0;
	if (!bDrvOkay || GameInp == NULL)
		return;

	int offset = hl_dip_offset();
	BurnDIPInfo bdi;
	int i = 0;
	while (BurnDrvGetDIPInfo(&bdi, i) == 0) {
		if (bdi.nFlags != 0xFE && bdi.nFlags != 0xFD) {
			i++;
			continue;
		}

		HLDipGroup group;
		group.name = bdi.szText;
		group.nOptions = 0;
		int remaining = bdi.nSetting;
		int j = i + 1;
		BurnDIPInfo opt;
		while (remaining > 0 && BurnDrvGetDIPInfo(&opt, j) == 0 && opt.nFlags < 0xF0) {
			int span = opt.nFlags & 0x0F;
			if (opt.nFlags == 0 || span == 0) { // stray continuation entry
				j++;
				continue;
			}
			if (opt.szText && group.nOptions < HL_MAX_DIP_OPTIONS && hl_conditions_hold(j, offset))
				group.option[group.nOptions++] = j;
			remaining--;
			j += span;
		}

		if (group.name && group.nOptions > 0 && hlGroupCount < HL_MAX_DIP_GROUPS)
			hlGroups[hlGroupCount++] = group;
		i = j;
	}
}

extern "C" int FBHeadlessGetDipGroupCount(void)
{
	hl_build();
	return hlGroupCount;
}

extern "C" const char *FBHeadlessGetDipGroupName(int group)
{
	if (group < 0 || group >= hlGroupCount)
		return NULL;
	return hlGroups[group].name;
}

extern "C" int FBHeadlessGetDipOptionCount(int group)
{
	if (group < 0 || group >= hlGroupCount)
		return 0;
	return hlGroups[group].nOptions;
}

extern "C" const char *FBHeadlessGetDipOptionName(int group, int option)
{
	if (group < 0 || group >= hlGroupCount || option < 0 || option >= hlGroups[group].nOptions)
		return NULL;
	BurnDIPInfo bdi;
	if (BurnDrvGetDIPInfo(&bdi, hlGroups[group].option[option]))
		return NULL;
	return bdi.szText;
}

extern "C" int FBHeadlessGetDipSelectedOption(int group)
{
	if (group < 0 || group >= hlGroupCount)
		return -1;
	int offset = hl_dip_offset();
	for (int o = 0; o < hlGroups[group].nOptions; o++) {
		BurnDIPInfo bdi;
		if (BurnDrvGetDIPInfo(&bdi, hlGroups[group].option[o]) == 0 && hl_matches(&bdi, offset))
			return o;
	}
	return -1;
}

extern "C" int FBHeadlessSetDipOption(int group, int option)
{
	hl_build();
	if (group < 0 || group >= hlGroupCount || option < 0 || option >= hlGroups[group].nOptions)
		return 1;

	BurnDIPInfo bdi;
	if (BurnDrvGetDIPInfo(&bdi, hlGroups[group].option[option]))
		return 1;
	UINT32 n = (UINT32)(bdi.nInput + hl_dip_offset());
	if (n >= nGameInpCount)
		return 1;

	struct GameInp *pgi = GameInp + n;
	pgi->Input.Constant.nConst = (pgi->Input.Constant.nConst & ~bdi.nMask) | (bdi.nSetting & bdi.nMask);
	if (pgi->Input.pVal)
		*(pgi->Input.pVal) = pgi->Input.Constant.nConst;

	// Write the .ini now rather than only at exit, so the choice survives a crash.
	// bSave=true writes the live GameInp as-is (false would reload it from disk).
	ConfigGameSave(true);
	return 0;
}
