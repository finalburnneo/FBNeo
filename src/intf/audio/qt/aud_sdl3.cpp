#include <SDL3/SDL.h>

#include "burner.h"
#include "aud_dsp.h"

#include <math.h>
#include <string.h>
#include <time.h>

static SDL_AudioStream* pStream = NULL;
static bool bSDLAudioInit = false;
static bool bSDLAudioSubsys = false;

static SDL_AudioStream* pParked = NULL;
static INT32 nParkedRate = 0;
static SDL_AudioDeviceID nParkedDevice = 0;
static INT32 nParkedDevFrames = 0;
static INT32 nSDL3DevFrames = 0;

static SDL_AudioDeviceID nSDL3Device = 0;
static bool bSDL3Playing = false;
static Uint64 nSDL3LastRetry = 0;
static INT64 nSDL3NextFrameNs = 0;
static Uint64 nSDL3LastOpen = 0;

static INT32 nSDL3Target = 0;
static double dSDL3QueueAvg = 0.0;
static float fSDL3Ratio = 1.0f;
static INT32 nAudLogRefills = 0;

static double dSDL3DcR = 0.0;
static double dSDL3DcX[2] = { 0.0, 0.0 };
static double dSDL3DcY[2] = { 0.0, 0.0 };

static void SDL3DcReset(INT32 nRate)
{
	dSDL3DcR = 1.0 - (2.0 * M_PI * 10.0 / ((nRate > 0) ? nRate : 44100));
	dSDL3DcX[0] = dSDL3DcX[1] = dSDL3DcY[0] = dSDL3DcY[1] = 0.0;
}

static void SDL3DcBlock(INT16* pSamples, INT32 nSamples)
{
	for (INT32 i = 0; i < nSamples; i++) {
		for (INT32 c = 0; c < 2; c++) {
			const double x = pSamples[i * 2 + c];
			const double y = x - dSDL3DcX[c] + dSDL3DcR * dSDL3DcY[c];
			dSDL3DcX[c] = x;
			dSDL3DcY[c] = y;
			pSamples[i * 2 + c] = (y > 32767.0) ? 32767 : (y < -32768.0) ? -32768 : (INT16)lrint(y);
		}
	}
}
static INT32 nAudLogPeak = 0;

static INT32 (*SDL3GetNextSound)(INT32) = NULL;

static INT32 nSDL3Fps = 0;
static INT32 nSDL3Rate = 0;

static INT32 nAudLog = -1;
static Uint64 nAudLogLast = 0;
static INT32 nAudLogFrames = 0, nAudLogSleeps = 0, nAudLogChecks = 0, nAudLogEmpty = 0;
static INT32 nAudLogQMin = 0, nAudLogQMax = 0;
static INT64 nAudLogQSum = 0;

static bool AudLogOn()
{
	if (nAudLog < 0) {
		const char* p = getenv("FBNEO_AUDLOG");
		nAudLog = (p && *p && *p != '0') ? 1 : 0;
	}
	return nAudLog == 1;
}

static void AudLogEvent(const char* pszWhat)
{
	if (AudLogOn()) {
		fprintf(stderr, "AUDLOG %8.3f %s\n", SDL_GetTicksNS() / 1e9, pszWhat);
	}
}

static void AudLogCheck(INT32 nQueuedSamples)
{
	if (!AudLogOn()) {
		return;
	}
	if (nAudLogChecks == 0 || nQueuedSamples < nAudLogQMin) nAudLogQMin = nQueuedSamples;
	if (nAudLogChecks == 0 || nQueuedSamples > nAudLogQMax) nAudLogQMax = nQueuedSamples;
	if (nQueuedSamples == 0) nAudLogEmpty++;
	nAudLogQSum += nQueuedSamples;
	nAudLogChecks++;

	const Uint64 nNow = SDL_GetTicksNS();
	if (nAudLogLast == 0) {
		nAudLogLast = nNow;
	}
	if (nNow - nAudLogLast < 1000000000ULL) {
		return;
	}
	const double dSecs = (nNow - nAudLogLast) / 1e9;
	SDL_AudioSpec DevSpec;
	INT32 nDevFrames = 0;
	if (pStream) SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(pStream), &DevSpec, &nDevFrames);
	fprintf(stderr, "AUDLOG %8.3f frames %5.1f/s, sleeps %4d, queue min/avg/max %d/%d/%d samples (target %d, runs a frame below %d), empty %d of %d checks, refills %d, peak %d, ratio %.4f, device %u buffer %d, playing %d, paused %d\n",
		nNow / 1e9, nAudLogFrames / dSecs, nAudLogSleeps, nAudLogQMin, (INT32)(nAudLogQSum / nAudLogChecks), nAudLogQMax,
		nSDL3Target, (nAudSegCount - 1) * nAudSegLen, nAudLogEmpty, nAudLogChecks, nAudLogRefills, nAudLogPeak, fSDL3Ratio, (unsigned)nSDL3Device, nDevFrames, bSDL3Playing ? 1 : 0, bRunPause);
	nAudLogLast = nNow;
	nAudLogFrames = nAudLogSleeps = nAudLogChecks = nAudLogEmpty = nAudLogRefills = nAudLogPeak = 0;
	nAudLogQSum = 0;
}

static void SDL3SleepMs(INT32 nMs)
{
	struct timespec ts = { 0, nMs * 1000000L };
	clock_nanosleep(CLOCK_MONOTONIC, 0, &ts, NULL);
}

static INT64 SDL3TimeNs()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (INT64)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static SDL_AudioDeviceID SDL3DefaultDevice()
{
	const char* pszDefault = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
	if (pszDefault == NULL) {
		return 0;
	}
	char szDefault[256];
	snprintf(szDefault, sizeof(szDefault), "%s", pszDefault);

	SDL_AudioDeviceID nFound = 0;
	INT32 nMatches = 0;
	int nCount = 0;
	SDL_AudioDeviceID* pDevices = SDL_GetAudioPlaybackDevices(&nCount);
	if (pDevices) {
		for (int i = 0; i < nCount; i++) {
			const char* pszName = SDL_GetAudioDeviceName(pDevices[i]);
			if (pszName && strcmp(pszName, szDefault) == 0) {
				if (nSDL3Device && pDevices[i] == nSDL3Device) {
					SDL_free(pDevices);
					return nSDL3Device;
				}
				nFound = pDevices[i];
				nMatches++;
			}
		}
		SDL_free(pDevices);
	}

	return (nMatches == 1) ? nFound : 0;
}

static INT32 SDL3SetVolume();
static void SDL3PutSilence(INT32 nSamples);

static bool SDL3OpenStream(SDL_AudioDeviceID nDevice)
{
	if (pStream) {
		SDL_DestroyAudioStream(pStream);
		pStream = NULL;
	}
	nSDL3Device = 0;

	SDL_AudioSpec Spec;
	Spec.format = SDL_AUDIO_S16LE;
	Spec.channels = 2;
	Spec.freq = nSDL3Rate;

	pStream = SDL_OpenAudioDeviceStream(nDevice ? nDevice : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &Spec, NULL, NULL);
	if (pStream == NULL) {
		return false;
	}
	nSDL3Device = nDevice;
	nSDL3DevFrames = nAudSDLDeviceFrames;
	nSDL3LastOpen = SDL_GetTicks();
	fSDL3Ratio = 1.0f;
	dSDL3QueueAvg = 0.0;

	SDL3SetVolume();
	if (bSDL3Playing) {
		SDL3PutSilence(nSDL3Target);
		SDL_ResumeAudioStreamDevice(pStream);
	}

	return true;
}

static void SDL3RetryOpen()
{
	if (pStream) {
		return;
	}
	const Uint64 nNow = SDL_GetTicks();
	if (nSDL3LastRetry != 0 && nNow - nSDL3LastRetry < 3000) {
		return;
	}
	nSDL3LastRetry = nNow;

	const SDL_AudioDeviceID nWant = SDL3DefaultDevice();
	if (AudLogOn()) {
		char sz[300];
		snprintf(sz, sizeof(sz), "retry: no stream, opening device %u (%s)", (unsigned)nWant, nWant ? SDL_GetAudioDeviceName(nWant) : "default");
		AudLogEvent(sz);
	}
	if (SDL3OpenStream(nWant)) {
		bprintf(PRINT_NORMAL, _T("  * Audio: SDL3 output now on %s\n"), nWant ? SDL_GetAudioDeviceName(nWant) : "(default)");
	}
	nSDL3NextFrameNs = 0;
}

static INT32 SDL3QueuedSegments()
{
	if (pStream == NULL || nAudAllocSegLen <= 0) {
		return 0;
	}
	INT32 nQueued = SDL_GetAudioStreamQueued(pStream);
	if (nQueued < 0) {
		return 0;
	}
	return nQueued / nAudAllocSegLen;
}

static INT32 SDL3GetNextSoundFiller(INT32)
{
	if (nAudNextSound == NULL) {
		return 1;
	}
	AudWriteSilence();

	return 0;
}

static INT32 SDL3SetCallback(INT32 (*pCallback)(INT32))
{
	if (pCallback == NULL) {
		SDL3GetNextSound = SDL3GetNextSoundFiller;
	} else {
		SDL3GetNextSound = pCallback;
	}

	return 0;
}

static INT32 SDL3BlankSound()
{
	if (pStream) {
		SDL_ClearAudioStream(pStream);
	}
	AudLogEvent("blank: stream cleared");
	dSDL3QueueAvg = 0.0;

	if (nAudNextSound) {
		AudWriteSilence();
	}

	return 0;
}

static void SDL3PutSilence(INT32 nSamples)
{
	static INT16 Silence[2 * 512] = { 0 };
	while (nSamples > 0 && pStream) {
		const INT32 n = (nSamples > 512) ? 512 : nSamples;
		SDL_PutAudioStreamData(pStream, Silence, n * 4);
		nSamples -= n;
	}
}

static void SDL3RateControl(INT32 nQueued)
{
	if (pStream == NULL || nSDL3Target <= 0) {
		return;
	}
	if (dSDL3QueueAvg <= 0.0) {
		dSDL3QueueAvg = nQueued;
	}
	dSDL3QueueAvg += (nQueued - dSDL3QueueAvg) * 0.01;
	double dRatio = 1.0 + (dSDL3QueueAvg - nSDL3Target) / nSDL3Target * 0.01;
	if (dRatio > 1.005) dRatio = 1.005;
	if (dRatio < 0.995) dRatio = 0.995;
	if (fabs(dRatio - fSDL3Ratio) >= 0.0001) {
		fSDL3Ratio = (float)dRatio;
		SDL_SetAudioStreamFrequencyRatio(pStream, fSDL3Ratio);
	}
}

static INT32 SDL3Check()
{
	if (nAudNextSound == NULL || !bSDLAudioInit) {
		return 1;
	}

	SDL3RetryOpen();

	AudLogCheck(pStream ? SDL_GetAudioStreamQueued(pStream) / 4 : -1);

	if (pStream == NULL) {
		const INT64 nPeriod = 1000000000LL * nAudSegLen / nSDL3Rate;
		const INT64 nNow = SDL3TimeNs();
		if (nSDL3NextFrameNs == 0 || nNow - nSDL3NextFrameNs > 4 * nPeriod) {
			nSDL3NextFrameNs = nNow;
		}
		if (nNow < nSDL3NextFrameNs) {
			SDL3SleepMs(1);
			return 0;
		}
		nSDL3NextFrameNs += nPeriod;
		SDL3GetNextSound(true);
		nAudLogFrames++;
		return 0;
	}

	while (true) {
		if (SDL3QueuedSegments() < nAudSegCount - 1) {
			break;
		} else {
			if (bAlwaysDrawFrames) {
				SDL3SleepMs(1);
				nAudLogSleeps++;
			} else {
				SDL3SleepMs(2);
				nAudLogSleeps++;
				return 0;
			}
		}
	}

	SDL3GetNextSound(true);
	nAudLogFrames++;

	if (nAudDSPModule[nAudSelect] & 1) {
		if (bRunPause)
			AudWriteSilence();
		else
			DspDo(nAudNextSound, nAudSegLen);
	}

	INT32 nQueued = SDL_GetAudioStreamQueued(pStream) / 4;
	if (nQueued < nAudSegLen / 2) {
		SDL3PutSilence(nSDL3Target - nQueued);
		nQueued = nSDL3Target;
		dSDL3QueueAvg = nSDL3Target;
		nAudLogRefills++;
	}

	SDL3DcBlock(nAudNextSound, nAudSegLen);

	if (nAudLog > 0) {
		for (INT32 i = 0; i < nAudSegLen * 2; i++) {
			const INT32 v = (nAudNextSound[i] < 0) ? -nAudNextSound[i] : nAudNextSound[i];
			if (v > nAudLogPeak) nAudLogPeak = v;
		}
	}

	SDL_PutAudioStreamData(pStream, nAudNextSound, nAudAllocSegLen);

	SDL3RateControl(nQueued);

	return 0;
}

static INT32 SDL3Exit()
{
	DspExit();

	if (pStream) {
		SDL_PauseAudioStreamDevice(pStream);
		SDL_ClearAudioStream(pStream);
		if (pParked) {
			SDL_DestroyAudioStream(pParked);
		}
		pParked = pStream;
		nParkedRate = nSDL3Rate;
		nParkedDevice = nSDL3Device;
		nParkedDevFrames = nSDL3DevFrames;
		pStream = NULL;
		AudLogEvent("exit: stream parked");
	}
	nSDL3Device = 0;
	bSDL3Playing = false;
	nSDL3LastRetry = 0;
	nSDL3NextFrameNs = 0;
	fSDL3Ratio = 1.0f;
	dSDL3QueueAvg = 0.0;
	bSDLAudioInit = false;

	if (nAudNextSound) {
		free(nAudNextSound);
		nAudNextSound = NULL;
	}

	SDL3GetNextSound = NULL;

	return 0;
}

static INT32 SDL3Init()
{
	nSDL3Rate = nAudSampleRate[nAudSelect];
	if (nSDL3Rate <= 0) {
		return 0;
	}

	nSDL3Fps = nAppVirtualFps;
	SDL3DcReset(nSDL3Rate);

	nAudSegLen = (nSDL3Rate * 100 + (nSDL3Fps >> 1)) / nSDL3Fps;
	nAudAllocSegLen = nAudSegLen << 2;

	if (!bSDLAudioSubsys) {
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
			bprintf(PRINT_ERROR, _T("*** SDL3 audio: %s\n"), SDL_GetError());
			return 1;
		}
		bSDLAudioSubsys = true;
	}
	bSDLAudioInit = true;

	if (nAudSDLDeviceFrames > 0) {
		char szFrames[16];
		snprintf(szFrames, sizeof(szFrames), "%d", nAudSDLDeviceFrames);
		SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, szFrames);
	} else {
		SDL_ResetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES);
	}

	nSDL3Target = nAudSegLen * (2 * nAudSegCount - 5) / 2;
	if (nSDL3Target < nAudSegLen) nSDL3Target = nAudSegLen;

	nSDL3Device = pParked ? nParkedDevice : 0;
	const SDL_AudioDeviceID nWant = SDL3DefaultDevice();
	if (pParked && nParkedRate == nSDL3Rate && nParkedDevice == nWant && nParkedDevFrames == nAudSDLDeviceFrames) {
		pStream = pParked;
		pParked = NULL;
		nSDL3Device = nParkedDevice;
		nSDL3DevFrames = nParkedDevFrames;
		fSDL3Ratio = 1.0f;
		dSDL3QueueAvg = 0.0;
		SDL_SetAudioStreamFrequencyRatio(pStream, 1.0f);
		SDL3SetVolume();
		AudLogEvent("init: parked stream reused");
	} else if (pParked) {
		SDL_DestroyAudioStream(pParked);
		pParked = NULL;
		AudLogEvent("init: parked stream closed (rate, device or buffer changed)");
	}
	if (pStream == NULL && !SDL3OpenStream(nWant)) {
		bprintf(PRINT_ERROR, _T("*** SDL3 audio: couldn't open the playback device: %s\n"), SDL_GetError());
		SDL3Exit();
		return 1;
	}

	nAudNextSound = (INT16*)malloc(nAudAllocSegLen);
	if (nAudNextSound == NULL) {
		SDL3Exit();
		return 1;
	}

	SDL3SetCallback(NULL);

	DspInit();

	{
		SDL_AudioSpec DevSpec;
		INT32 nDevFrames = 0;
		SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(pStream), &DevSpec, &nDevFrames);
		bprintf(PRINT_NORMAL, _T("  * Audio: SDL3 (%s), %i Hz, %i samples/frame, %i segments, device buffer %i samples at %i Hz, output %s\n"), SDL_GetCurrentAudioDriver(), nSDL3Rate, nAudSegLen, nAudSegCount, nDevFrames, DevSpec.freq, nSDL3Device ? SDL_GetAudioDeviceName(nSDL3Device) : "(default)");
	}

	return 0;
}

static INT32 SDL3SetVolume()
{
	float fVol;

	if (nAudVolume == 10000) {
		fVol = 1.0f;
	} else {
		if (nAudVolume == 0) {
			fVol = 0.0f;
		} else {
			fVol = ((double)nAudVolume / 10000) * ((double)nAudVolume / 10000);
		}
	}

	if (fVol < 0.0f) {
		fVol = 0.0f;
	}

	if (!pStream) {
		return 0;
	}

	SDL_SetAudioStreamGain(pStream, fVol);

	return 1;
}

static INT32 SDL3Play()
{
	if (!bSDLAudioInit) {
		return 1;
	}

	bSDL3Playing = true;
	AudLogEvent("play");
	if (pStream == NULL) {
		return 0;
	}

	SDL3BlankSound();
	SDL3SetVolume();
	SDL3PutSilence(nSDL3Target);

	if (!SDL_ResumeAudioStreamDevice(pStream)) {
		return 1;
	}
	return 0;
}

static INT32 SDL3Stop()
{
	if (!bAudOkay) {
		return 1;
	}

	bSDL3Playing = false;
	AudLogEvent("stop");
	if (pStream) {
		SDL_PauseAudioStreamDevice(pStream);
	}

	return 0;
}

static INT32 SDL3GetSettings(InterfaceInfo* pInfo)
{
	TCHAR szString[MAX_PATH] = _T("");
	_sntprintf(szString, MAX_PATH, _T("Audio is delayed by approx. %ims"), int(100000.0 / (nSDL3Fps / (nAudSegCount - 1.0))));
	IntInfoAddStringModule(pInfo, szString);
	return 0;
}

void AudSDL3Shutdown()
{
	if (pStream) {
		SDL_DestroyAudioStream(pStream);
		pStream = NULL;
	}
	if (pParked) {
		SDL_DestroyAudioStream(pParked);
		pParked = NULL;
	}
	if (bSDLAudioSubsys) {
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		bSDLAudioSubsys = false;
	}
}

struct AudOut AudOutSDL3 = { SDL3BlankSound, SDL3Check, SDL3Init, SDL3SetCallback, SDL3Play, SDL3Stop, SDL3Exit, SDL3SetVolume, SDL3GetSettings, _T("SDL3 audio output") };
