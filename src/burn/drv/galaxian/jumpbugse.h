// Jump Bug sample handlers adapted from the user-supplied modified MAME 0.281
// galaxian.cpp / galaxian.h (jumpbug_se1_w, jumpbug_se2_w, jumpbug_engine_se_w).
// Original headers: copyright-holders: Aaron Giles, Couriersud,
// Stephane Humbert, Robbbert. The sample modification's author is not identified.
// SPDX-License-Identifier: BSD-3-Clause
//
// Copyright (c) Aaron Giles, Couriersud, Stephane Humbert, Robbbert
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
// 1. Redistributions of source code must retain the above copyright notice,
//    this list of conditions and the following disclaimer.
// 2. Redistributions in binary form must reproduce the above copyright notice,
//    this list of conditions and the following disclaimer in the documentation
//    and/or other materials provided with the distribution.
// 3. Neither the name of the copyright holder nor the names of its contributors
//    may be used to endorse or promote products derived from this software
//    without specific prior written permission.
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.

// Included after JumpbugInit; all hooks and state belong only to jumpbugse.
extern void __fastcall JumpbugZ80Write(UINT16 address, UINT8 data);

static struct BurnSampleInfo JumpbugseSampleDesc[] = {
	{ "0x7800", SAMPLE_NOLOOP },
	{ "0x6803", SAMPLE_NOLOOP },
	{ "0x6805", SAMPLE_NOLOOP },
	{ "0x6000a", SAMPLE_NOLOOP }, // declared but never triggered by MAME
	{ "0x6001", SAMPLE_NOLOOP },
	{ "0x6000b", SAMPLE_NOLOOP },
	{ "", 0 }
};
STD_SAMPLE_PICK(Jumpbugse)
STD_SAMPLE_FN(Jumpbugse)

static struct {
	bool se04_common_vol;
	INT32 se04_common_fleq;
	INT32 se03_test;
	bool se03_use;
	float se03_vol;
	INT32 se04_use;
	INT32 se04_test;
	float se04_vol;
	INT32 se01_use, se02_use, se00_use;
} JumpbugseState;

static const INT32 JumpbugseChannelSample[] = { 0, 1, 2, 5, 4 };

static void JumpbugseVolume(INT32 channel, float volume)
{
	// Mono source to both outputs, only once (two BOTH routes double mono gain).
	BurnSampleSetRouteExact(JumpbugseChannelSample[channel], 0, double(volume) * 0.3, BURN_SND_ROUTE_BOTH);
	BurnSampleSetRouteExact(JumpbugseChannelSample[channel], 1, 0.0, BURN_SND_ROUTE_BOTH);
}

static void JumpbugseStart(INT32 channel)
{
	INT32 sample = JumpbugseChannelSample[channel];
	// MAME start() restarts immediately, restores native pitch, retains volume.
	// Stop first to bypass FBNeo's default click-suppressed deferred retrigger.
	BurnSampleStop(sample);
	BurnSampleSetPlaybackRate(sample, 100);
	BurnSampleChannelPlay(channel, sample, 0);
}

static void JumpbugseFrequency(INT32 channel, UINT32 frequency)
{
	// Direct sample mapping also covers set_frequency before the first start().
	BurnSampleSetPlaybackFrequency(JumpbugseChannelSample[channel], frequency);
}

static void JumpbugseSE1Write(INT32 offset, UINT8 data)
{
	BurnSampleSync();
	switch (offset) {
		case 0:
			if (data && JumpbugseState.se03_use == 0) {
				JumpbugseState.se03_use = 1;
				JumpbugseState.se04_common_vol = 0;
				JumpbugseState.se03_vol = 1.0;
				JumpbugseStart(3);
			} else if (data && JumpbugseState.se03_use == 1) {
				JumpbugseState.se03_test = 0;
			} else if (data == 0) {
				JumpbugseState.se03_test++;
				JumpbugseState.se03_use = 0;
				if (JumpbugseState.se03_test > 1) {
					if (JumpbugseState.se03_vol > 1.0) JumpbugseState.se03_vol = 1.0;
					else JumpbugseState.se03_vol -= 0.2;
					if (JumpbugseState.se03_vol < 0) JumpbugseState.se03_vol = 0;
				}
				// Preserve the original float/double comparisons, even their quirks.
				if (JumpbugseState.se03_vol == 1.0) JumpbugseState.se04_common_vol = 1;
				if (JumpbugseState.se03_vol == 0.6) {
					JumpbugseState.se04_common_fleq = 0x9000;
					JumpbugseFrequency(4, JumpbugseState.se04_common_fleq);
				} else if (JumpbugseState.se03_vol == 0.2) {
					JumpbugseState.se04_common_fleq = 0xa000;
					JumpbugseFrequency(4, JumpbugseState.se04_common_fleq);
				}
			}
			JumpbugseVolume(3, JumpbugseState.se03_vol);
			break;
		case 1:
			if (data && JumpbugseState.se04_use == 0) {
				JumpbugseState.se04_use = 1;
				JumpbugseStart(4);
				JumpbugseState.se04_vol = 1.0;
				if (JumpbugseState.se04_common_vol) {
					JumpbugseState.se04_vol = 1.0 - 0.2;
					JumpbugseState.se04_common_vol = 0;
				}
			} else if (data && JumpbugseState.se04_use == 1) {
				JumpbugseState.se04_test = 0;
				JumpbugseState.se04_vol -= 0.1;
			} else if (data == 0) {
				JumpbugseState.se04_use = 0;
				JumpbugseState.se04_test++;
				if (JumpbugseState.se04_vol < 0) JumpbugseState.se04_vol = 0;
			}
			JumpbugseVolume(4, JumpbugseState.se04_vol);
			break;
	}
}

static void JumpbugseSE2Write(INT32 offset, UINT8 data)
{
	if (offset == 0) {
		if (data && JumpbugseState.se01_use == 0) {
			JumpbugseState.se01_use = 1;
			JumpbugseStart(1);
		} else if (data == 0) JumpbugseState.se01_use = 0;
	} else if (offset == 2) {
		if (data && JumpbugseState.se02_use == 0) {
			JumpbugseState.se02_use = 1;
			JumpbugseStart(2);
		} else if (data == 0) JumpbugseState.se02_use = 0;
	}
}

static void JumpbugseEngineWrite(UINT8 data)
{
	if (data) {
		if (data != 0xff && JumpbugseState.se00_use == 0) {
			JumpbugseState.se00_use = 1;
			JumpbugseStart(0);
			JumpbugseFrequency(0, 0x8000 + data * 0x0180);
		} else if (data == 0xff) JumpbugseState.se00_use = 0;
	}
}

static void __fastcall JumpbugseZ80Write(UINT16 address, UINT8 data)
{
	if (address >= 0x6000 && address <= 0x6001) {
		JumpbugseSE1Write(address - 0x6000, data);
	} else if (address >= 0x6803 && address <= 0x6805) {
		// 0x6804 is swallowed by MAME's installed range too.
		JumpbugseSE2Write(address - 0x6803, data);
	} else if (address == 0x7800) {
		JumpbugseEngineWrite(data);
	} else {
		JumpbugZ80Write(address, data);
	}
}

static void JumpbugseMap()
{
	MapJumpbug();
	ZetOpen(0);
	ZetSetWriteHandler(JumpbugseZ80Write);
	ZetClose();
}

static void JumpbugseReset()
{
	BurnSampleReset();
	memset(&JumpbugseState, 0, sizeof(JumpbugseState));
	JumpbugseState.se03_vol = JumpbugseState.se04_vol = 1.0;
	for (INT32 channel = 0; channel < 5; channel++) JumpbugseVolume(channel, 1.0);
}

static void JumpbugseRender(INT16 *buffer, INT32 length)
{
	BurnSampleRender(buffer, length);
}

static void JumpbugseScan(INT32 action, INT32 *minimum)
{
	BurnSampleScan(action, minimum);
	if (action & ACB_DRIVER_DATA) {
		SCAN_VAR(JumpbugseState.se04_common_vol);
		SCAN_VAR(JumpbugseState.se04_common_fleq);
		SCAN_VAR(JumpbugseState.se03_test);
		SCAN_VAR(JumpbugseState.se03_use);
		SCAN_VAR(JumpbugseState.se03_vol);
		SCAN_VAR(JumpbugseState.se04_use);
		SCAN_VAR(JumpbugseState.se04_test);
		SCAN_VAR(JumpbugseState.se04_vol);
		SCAN_VAR(JumpbugseState.se01_use);
		SCAN_VAR(JumpbugseState.se02_use);
		SCAN_VAR(JumpbugseState.se00_use);
	}
}

static void JumpbugseExit()
{
	BurnSampleExit();
	GalAY8910Buffered = 0;
	memset(&JumpbugseState, 0, sizeof(JumpbugseState));
}

static INT32 JumpbugseInit()
{
	// Supplied MAME timing: scaled 18.432 MHz pixel clock, 1152 x 264 totals.
	BurnSetRefreshRate(18432000.0 / (384 * 3 * 264));
	INT32 result = JumpbugInit();
	if (result) return result;
	nGalCyclesTotal[0] = (384 * 3 * 264) / 6; // 50,688 main CPU cycles/frame
	BurnSampleInit(1);
	// Opt in to scanning absolute frequencies even before the first effect.
	BurnSampleSetPlaybackFrequency(0, 0);
	JumpbugseReset();
	BurnSampleSetBuffered(ZetTotalCycles, 18432000 / 3 / 2);
	AY8910SetBuffered(ZetTotalCycles, 18432000 / 3 / 2);
	GalAY8910Buffered = 1;
	GalPostLoadCallbackFunction = JumpbugseMap;
	JumpbugseMap();
	GalSoundBoardResetFunction = JumpbugseReset;
	GalSoundBoardRenderFunction = JumpbugseRender;
	GalSoundBoardScanFunction = JumpbugseScan;
	GalSoundBoardExitFunction = JumpbugseExit;
	// Supplied MAME config: AY 0.5 plus mono samples 0.3.
	AY8910SetAllRoutes(0, 0.5, BURN_SND_ROUTE_BOTH);
	return 0;
}
