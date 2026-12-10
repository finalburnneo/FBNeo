#include <SDL3/SDL.h>

#include "burner.h"
#include "aud_dsp.h"

#include <string.h>
#include <time.h>

static SDL_AudioStream* pStream = NULL;
static bool bSDLAudioInit = false;

static SDL_AudioDeviceID nSDL3Device = 0;
static bool bSDL3Playing = false;
static Uint64 nSDL3LastWatch = 0;
static INT64 nSDL3NextFrameNs = 0;

static INT32 (*SDL3GetNextSound)(INT32) = NULL;

static INT32 nSDL3Fps = 0;
static INT32 nSDL3Rate = 0;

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

	SDL3SetVolume();
	if (bSDL3Playing) {
		SDL_ResumeAudioStreamDevice(pStream);
	}

	return true;
}

static void SDL3WatchDevice()
{
	Uint64 nNow = SDL_GetTicks();
	if (nSDL3LastWatch != 0 && nNow - nSDL3LastWatch < 1000) {
		return;
	}
	nSDL3LastWatch = nNow;

	SDL_AudioDeviceID nWant = SDL3DefaultDevice();
	if (nWant == 0 || (pStream && nWant == nSDL3Device)) {
		return;
	}

	if (SDL3OpenStream(nWant)) {
		bprintf(PRINT_NORMAL, _T("  * Audio: SDL3 output now on %s\n"), SDL_GetAudioDeviceName(nWant));
	} else {
		bprintf(PRINT_ERROR, _T("*** SDL3 audio: couldn't open %s: %s\n"), SDL_GetAudioDeviceName(nWant), SDL_GetError());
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

	if (nAudNextSound) {
		AudWriteSilence();
	}

	return 0;
}

static INT32 SDL3Check()
{
	if (nAudNextSound == NULL || !bSDLAudioInit) {
		return 1;
	}

	SDL3WatchDevice();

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
		return 0;
	}

	while (true) {
		if (SDL3QueuedSegments() < nAudSegCount - 1) {
			break;
		} else {
			if (bAlwaysDrawFrames) {
				SDL3SleepMs(1);
			} else {
				SDL3SleepMs(2);
				return 0;
			}
		}
	}

	SDL3GetNextSound(true);

	if (nAudDSPModule[nAudSelect] & 1) {
		if (bRunPause)
			AudWriteSilence();
		else
			DspDo(nAudNextSound, nAudSegLen);
	}

	SDL_PutAudioStreamData(pStream, nAudNextSound, nAudAllocSegLen);

	return 0;
}

static INT32 SDL3Exit()
{
	DspExit();

	if (pStream) {
		SDL_DestroyAudioStream(pStream);
		pStream = NULL;
	}
	nSDL3Device = 0;
	bSDL3Playing = false;
	nSDL3LastWatch = 0;
	nSDL3NextFrameNs = 0;

	if (bSDLAudioInit) {
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		bSDLAudioInit = false;
	}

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

	nAudSegLen = (nSDL3Rate * 100 + (nSDL3Fps >> 1)) / nSDL3Fps;
	nAudAllocSegLen = nAudSegLen << 2;

	if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
		bprintf(PRINT_ERROR, _T("*** SDL3 audio: %s\n"), SDL_GetError());
		return 1;
	}
	bSDLAudioInit = true;

	{
		char szFrames[16];
		snprintf(szFrames, sizeof(szFrames), "%d", (nAudSDLDeviceFrames > 0) ? nAudSDLDeviceFrames : nAudSegLen);
		SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, szFrames);
	}

	if (!SDL3OpenStream(SDL3DefaultDevice())) {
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
	if (pStream == NULL) {
		return 0;
	}

	SDL3BlankSound();
	SDL3SetVolume();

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

struct AudOut AudOutSDL3 = { SDL3BlankSound, SDL3Check, SDL3Init, SDL3SetCallback, SDL3Play, SDL3Stop, SDL3Exit, SDL3SetVolume, SDL3GetSettings, _T("SDL3 audio output") };
