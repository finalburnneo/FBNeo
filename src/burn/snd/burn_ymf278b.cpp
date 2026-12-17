// FBNeo YMF278B (OPL4) sound core interface

#include "ymfm_opl.h" // before burnint.h, keeps FBNeo's macros out of ymfm
#include "burnint.h"
#include "burn_ymf278b.h"

#define YMFM_BUF_LEN		4096	// per channel, includes the 4 samples of interpolation history
#define YMFM_BUF_MAX		(YMFM_BUF_LEN - 8)

class burn_ymf278b_ymfm_intf : public ymfm::ymfm_interface
{
public:
	INT32 m_timer_mode;				// 1 = BurnTimer, 0 = clocked by the sample generator
	INT32 m_timer_base;				// chip base returned by BurnTimerInit()
	double m_clock;
	INT32 m_timer_left[2];			// sample-clocked timers: input clocks remaining, -1 = stopped
	void (*m_irq_cb)(INT32, INT32);
	UINT8 *m_rom;
	UINT32 m_rom_size;

	burn_ymf278b_ymfm_intf() :
		m_timer_mode(0), m_timer_base(0), m_clock((double)YMF278B_STD_CLOCK), m_irq_cb(NULL), m_rom(NULL), m_rom_size(0)
	{
		m_timer_left[0] = m_timer_left[1] = -1;
	}

	virtual void ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks)
	{
		if (duration_in_clocks == 0) duration_in_clocks = 1;

		if (m_timer_mode) {
			if (BurnTimerCPUClockspeed == 0) return; // init/exit (no cpu attached yet / anymore)
			BurnOPMTimerCallback(m_timer_base, tnum, (duration_in_clocks < 0) ? 0.0 : ((double)duration_in_clocks / m_clock));
		} else {
			m_timer_left[tnum] = (duration_in_clocks < 0) ? -1 : duration_in_clocks;
		}
	}

	virtual void ymfm_update_irq(bool asserted)
	{
		if (m_irq_cb) m_irq_cb(0, asserted ? 1 : 0);
	}

	// wavetable memory: rom (writes to memory are ignored, no sram hooked up)
	virtual uint8_t ymfm_external_read(ymfm::access_class type, uint32_t address)
	{
		if (type == ymfm::ACCESS_PCM && m_rom && address < m_rom_size) {
			return m_rom[address];
		}

		return 0;
	}

	void timer_expired(INT32 tnum)
	{
		m_engine->engine_timer_expired(tnum);
	}

	// sample-clocked timers
	void advance_timers(INT32 clocks)
	{
		for (INT32 t = 0; t < 2; t++) {
			if (m_timer_left[t] < 0) continue;

			m_timer_left[t] -= clocks;

			if (m_timer_left[t] <= 0) {
				INT32 over = m_timer_left[t];
				m_timer_left[t] = -1;
				m_engine->engine_timer_expired(t); // re-arms the timer (via ymfm_set_timer) if it's still running
				if (m_timer_left[t] > 0) {
					m_timer_left[t] += over;
					if (m_timer_left[t] < 1) m_timer_left[t] = 1;
				}
			}
		}
	}
};

static burn_ymf278b_ymfm_intf *ymfm_intf = NULL;
static ymfm::ymf278b *ymfm_chip = NULL;
static std::vector<uint8_t> ymfm_state;

static INT32 (*BurnYMF278BStreamCallback)(INT32 nSoundRate);

static INT16* pBuffer;
static INT16* pYMF278BBuffer[2];

static INT32 bYMF278BAddSignal;

static UINT32 nSampleSize;
static INT32 nYMF278BPosition;
static INT32 nFractionalPosition;

static INT32 nBurnYMF278SoundRate;
static INT32 nClocksPerSample;

static double YMF278BVolumes[2];
static INT32 YMF278BRouteDirs[2];

static INT32 uses_timer; // when init passed w/NULL IRQHandler, BurnTimer isn't used

// Dummy functions
static INT32 YMF278BStreamCallbackDummy(INT32 /* nSoundRate */)
{
	return 0;
}

// BurnTimer: timer expired
static INT32 ymf278b_ymfm_timer_over(INT32 /*chip*/, INT32 timer)
{
	ymfm_intf->timer_expired(timer);

	return 0;
}

// Execute YMF278B for part of a frame
static void YMF278BRender(INT32 nSegmentLength)
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("YMF278BRender called without init\n"));
#endif

	if (nSegmentLength > YMFM_BUF_MAX) nSegmentLength = YMFM_BUF_MAX;

	if (nYMF278BPosition >= nSegmentLength || !pBurnSoundOut) {
		return;
	}

	nSegmentLength -= nYMF278BPosition;

	INT16 *l = pBuffer + 0 * YMFM_BUF_LEN + 4 + nYMF278BPosition;
	INT16 *r = pBuffer + 1 * YMFM_BUF_LEN + 4 + nYMF278BPosition;

	ymfm::ymf278b::output_data out;

	for (INT32 i = 0; i < nSegmentLength; i++) {
		if (!uses_timer) ymfm_intf->advance_timers(nClocksPerSample);

		ymfm_chip->generate(&out);

		// DO0: FM ch 2+3, DO1: PCM ch 2+3, DO2: FM+PCM ch 0+1 mix (each clamped to 16 bits by ymfm)
		l[i] = BURN_SND_CLIP(out.data[0] + out.data[2] + out.data[4]);
		r[i] = BURN_SND_CLIP(out.data[1] + out.data[3] + out.data[5]);
	}

	nYMF278BPosition += nSegmentLength;
}

static void YMF278BSync()
{
	YMF278BRender(BurnYMF278BStreamCallback(nBurnYMF278SoundRate));
}

// Update the sound buffer
#define INTERPOLATE_ADD_SOUND_LEFT(route, buffer)																	\
	if ((YMF278BRouteDirs[route] & BURN_SND_ROUTE_LEFT) == BURN_SND_ROUTE_LEFT) {									\
		nLeftSample[0] += (INT32)(pYMF278BBuffer[buffer][(nFractionalPosition >> 16) - 3]);	\
		nLeftSample[1] += (INT32)(pYMF278BBuffer[buffer][(nFractionalPosition >> 16) - 2]);	\
		nLeftSample[2] += (INT32)(pYMF278BBuffer[buffer][(nFractionalPosition >> 16) - 1]);	\
		nLeftSample[3] += (INT32)(pYMF278BBuffer[buffer][(nFractionalPosition >> 16) - 0]);	\
	}

#define INTERPOLATE_ADD_SOUND_RIGHT(route, buffer)																	\
	if ((YMF278BRouteDirs[route] & BURN_SND_ROUTE_RIGHT) == BURN_SND_ROUTE_RIGHT) {									\
		nRightSample[0] += (INT32)(pYMF278BBuffer[buffer][(nFractionalPosition >> 16) - 3]);	\
		nRightSample[1] += (INT32)(pYMF278BBuffer[buffer][(nFractionalPosition >> 16) - 2]);	\
		nRightSample[2] += (INT32)(pYMF278BBuffer[buffer][(nFractionalPosition >> 16) - 1]);	\
		nRightSample[3] += (INT32)(pYMF278BBuffer[buffer][(nFractionalPosition >> 16) - 0]);	\
	}

void BurnYMF278BUpdate(INT32 nSegmentEnd)
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BUpdate called without init\n"));
#endif

	INT16* pSoundBuf = pBurnSoundOut;

	if (nBurnSoundRate == 0 || pBurnSoundOut == NULL) {
		return;
	}

	INT32 nSegmentLength = nSegmentEnd;
	INT32 nSamplesNeeded = nSegmentEnd * nBurnYMF278SoundRate / nBurnSoundRate + 1;

	if (nSamplesNeeded < nYMF278BPosition) {
		nSamplesNeeded = nYMF278BPosition;
	}
	if (nSamplesNeeded > YMFM_BUF_MAX) {
		nSamplesNeeded = YMFM_BUF_MAX;
	}

	if (nSegmentLength > nBurnSoundLen) {
		nSegmentLength = nBurnSoundLen;
	}
	nSegmentLength <<= 1;

	YMF278BRender(nSamplesNeeded);

	pYMF278BBuffer[0] = pBuffer + 0 * YMFM_BUF_LEN + 4;
	pYMF278BBuffer[1] = pBuffer + 1 * YMFM_BUF_LEN + 4;

	for (INT32 i = (nFractionalPosition & 0xFFFF0000) >> 15; i < nSegmentLength; i += 2, nFractionalPosition += nSampleSize) {
		INT32 nLeftSample[4] = {0, 0, 0, 0};
		INT32 nRightSample[4] = {0, 0, 0, 0};
		INT32 nTotalLeftSample, nTotalRightSample;

		INTERPOLATE_ADD_SOUND_LEFT  (BURN_SND_YMF278B_YMF278B_ROUTE_1, 0)
		INTERPOLATE_ADD_SOUND_RIGHT (BURN_SND_YMF278B_YMF278B_ROUTE_1, 0)
		INTERPOLATE_ADD_SOUND_LEFT  (BURN_SND_YMF278B_YMF278B_ROUTE_2, 1)
		INTERPOLATE_ADD_SOUND_RIGHT (BURN_SND_YMF278B_YMF278B_ROUTE_2, 1)

		nTotalLeftSample  = INTERPOLATE4PS_16BIT((nFractionalPosition >> 4) & 0x0fff, nLeftSample[0], nLeftSample[1], nLeftSample[2], nLeftSample[3]);
		nTotalRightSample = INTERPOLATE4PS_16BIT((nFractionalPosition >> 4) & 0x0fff, nRightSample[0], nRightSample[1], nRightSample[2], nRightSample[3]);

		nTotalLeftSample  = BURN_SND_CLIP(nTotalLeftSample * YMF278BVolumes[BURN_SND_YMF278B_YMF278B_ROUTE_1]);
		nTotalRightSample = BURN_SND_CLIP(nTotalRightSample * YMF278BVolumes[BURN_SND_YMF278B_YMF278B_ROUTE_2]);

		if (bYMF278BAddSignal) {
			pSoundBuf[i + 0] = BURN_SND_CLIP(pSoundBuf[i + 0] + nTotalLeftSample);
			pSoundBuf[i + 1] = BURN_SND_CLIP(pSoundBuf[i + 1] + nTotalRightSample);
		} else {
			pSoundBuf[i + 0] = nTotalLeftSample;
			pSoundBuf[i + 1] = nTotalRightSample;
		}
	}

	if (nSegmentEnd >= nBurnSoundLen) {
		INT32 nExtraSamples = nSamplesNeeded - (nFractionalPosition >> 16);

		for (INT32 i = -4; i < nExtraSamples; i++) {
			pYMF278BBuffer[0][i] = pYMF278BBuffer[0][(nFractionalPosition >> 16) + i];
			pYMF278BBuffer[1][i] = pYMF278BBuffer[1][(nFractionalPosition >> 16) + i];
		}

		nFractionalPosition &= 0xFFFF;

		nYMF278BPosition = nExtraSamples;
	}
}

// Register access
void BurnYMF278BSelectRegister(INT32 nRegister, UINT8 nValue)
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BSelectRegister called without init\n"));
#endif

	switch (nRegister) {
		case 0: ymfm_chip->write_address(nValue); break;		// FM, low bank
		case 1: ymfm_chip->write_address_hi(nValue); break;		// FM, high bank
		case 2: ymfm_chip->write_address_pcm(nValue); break;	// PCM
	}
}

void BurnYMF278BWriteRegister(INT32 nRegister, UINT8 nValue)
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BWriteRegister called without init\n"));
#endif

	YMF278BSync();

	switch (nRegister) {
		case 0:
		case 1: ymfm_chip->write_data(nValue); break;
		case 2: ymfm_chip->write_data_pcm(nValue); break;
	}
}

void BurnYMF278BWrite(INT32 nRegister, UINT8 nValue)
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BWrite called without init\n"));
#endif

	if (nRegister & 1) YMF278BSync(); // data ports only, address writes don't change the sound

	ymfm_chip->write(nRegister, nValue);
}

UINT8 BurnYMF278BReadStatus()
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BReadStatus called without init\n"));
#endif

	YMF278BSync(); // the LD (wave-loading) flag is clocked by the sample generator

	return ymfm_chip->read_status();
}

UINT8 BurnYMF278BReadData()
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BReadData called without init\n"));
#endif

	return ymfm_chip->read_data_pcm();
}

void BurnYMF278BReset()
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BReset called without init\n"));
#endif

	if (uses_timer)
		BurnTimerReset();

	ymfm_intf->m_timer_left[0] = ymfm_intf->m_timer_left[1] = -1;
	ymfm_chip->reset();
}

void BurnYMF278BExit()
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BExit called without init\n"));
#endif

	if (!DebugSnd_YMF278BInitted) return;

	delete ymfm_chip;
	ymfm_chip = NULL;
	delete ymfm_intf;
	ymfm_intf = NULL;
	std::vector<uint8_t>().swap(ymfm_state);

	if (uses_timer)
		BurnTimerExit();

	BurnFree(pBuffer);

	DebugSnd_YMF278BInitted = 0;
}

INT32 BurnYMF278BInit(INT32 nClockFrequency, UINT8* YMF278BROM, INT32 YMF278BROMSize, void (*IRQCallback)(INT32, INT32))
{
	return BurnYMF278BInit(nClockFrequency, YMF278BROM, YMF278BROMSize, IRQCallback, BurnSynchroniseStream);
}

INT32 BurnYMF278BInit(INT32 nClockFrequency, UINT8* YMF278BROM, INT32 YMF278BROMSize, void (*IRQCallback)(INT32, INT32), INT32 (*StreamCallback)(INT32))
{
	DebugSnd_YMF278BInitted = 1;

	BurnYMF278BStreamCallback = YMF278BStreamCallbackDummy;
	if (StreamCallback) {
		BurnYMF278BStreamCallback = StreamCallback;
	}

	if (!nClockFrequency) {
		nClockFrequency = YMF278B_STD_CLOCK;
	}

	// burn_ymf278b's "force 44100hz" flag (fuukifg3): ymfm always runs at clock / 768
	nClockFrequency &= ~0x80000000;

	bYMF278BAddSignal = 0;

	uses_timer = (IRQCallback != NULL);

	INT32 timer_chipbase = 0;
	if (uses_timer)
		timer_chipbase = BurnTimerInit(&ymf278b_ymfm_timer_over, NULL);

	ymfm_intf = new burn_ymf278b_ymfm_intf;
	ymfm_intf->m_timer_mode = uses_timer;
	ymfm_intf->m_timer_base = timer_chipbase;
	ymfm_intf->m_clock = (double)nClockFrequency;
	ymfm_intf->m_irq_cb = IRQCallback;
	ymfm_intf->m_rom = YMF278BROM;
	ymfm_intf->m_rom_size = (YMF278BROM) ? YMF278BROMSize : 0;

	ymfm_chip = new ymfm::ymf278b(*ymfm_intf);
	ymfm_chip->reset();

	// native samplerate of the chip (clock / 768, 44100hz @ STD clock)
	nBurnYMF278SoundRate = ymfm_chip->sample_rate(nClockFrequency);
	nClocksPerSample = nClockFrequency / nBurnYMF278SoundRate;

	if (nBurnSoundRate) nSampleSize = (UINT32)nBurnYMF278SoundRate * (1 << 16) / nBurnSoundRate;

	pBuffer = (INT16*)BurnMalloc(YMFM_BUF_LEN * 2 * sizeof(INT16));
	memset(pBuffer, 0, YMFM_BUF_LEN * 2 * sizeof(INT16));

	nYMF278BPosition = 0;
	nFractionalPosition = 0;

	// default routes
	YMF278BVolumes[BURN_SND_YMF278B_YMF278B_ROUTE_1] = 1.00;
	YMF278BVolumes[BURN_SND_YMF278B_YMF278B_ROUTE_2] = 1.00;
	YMF278BRouteDirs[BURN_SND_YMF278B_YMF278B_ROUTE_1] = BURN_SND_ROUTE_LEFT;
	YMF278BRouteDirs[BURN_SND_YMF278B_YMF278B_ROUTE_2] = BURN_SND_ROUTE_RIGHT;

	return 0;
}

void BurnYMF278BSetRoute(INT32 nIndex, double nVolume, INT32 nRouteDir)
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BSetRoute called without init\n"));
	if (nIndex < 0 || nIndex > 1) bprintf(PRINT_ERROR, _T("BurnYMF278BSetRoute called with invalid index %i\n"), nIndex);
#endif

	YMF278BVolumes[nIndex] = nVolume;
	YMF278BRouteDirs[nIndex] = nRouteDir;
}

void BurnYMF278BScan(INT32 nAction, INT32* pnMin)
{
#if defined FBNEO_DEBUG
	if (!DebugSnd_YMF278BInitted) bprintf(PRINT_ERROR, _T("BurnYMF278BScan called without init\n"));
#endif

	if (uses_timer) {
		BurnTimerScan(nAction, pnMin);
	}

	if (nAction & ACB_DRIVER_DATA) {
		// ymfm's own save-state, serialized into a buffer of constant size
		{
			ymfm::ymfm_saved_state state(ymfm_state, true);
			ymfm_chip->save_restore(state);
		}

		ScanVar(&ymfm_state[0], ymfm_state.size(), "YMF278B ymfm");

		if (nAction & ACB_WRITE) {
			ymfm::ymfm_saved_state state(ymfm_state, false);
			ymfm_chip->save_restore(state);
			ymfm_chip->invalidate_caches();
		}

		ScanVar(ymfm_intf->m_timer_left, sizeof(ymfm_intf->m_timer_left), "YMF278B ymfm timers");

		// needed for deterministic state loads (rollback, runahead)
		SCAN_VAR(nYMF278BPosition);
		SCAN_VAR(nFractionalPosition);
		for (INT32 c = 0; c < 2; c++) {
			// past the carried samples: rendered again next frame
			INT32 used = 4 + nYMF278BPosition;
			if (used < 0) used = 0;
			if (used < 64) memset(pBuffer + c * YMFM_BUF_LEN + used, 0, (64 - used) * sizeof(INT16));
			ScanVar(pBuffer + c * YMFM_BUF_LEN, 64 * sizeof(INT16), "YMF278B ymfm carry");
		}
	}
}
