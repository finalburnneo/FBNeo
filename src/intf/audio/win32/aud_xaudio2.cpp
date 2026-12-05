#include "burner.h"
#include "aud_dsp.h"
#include <initguid.h>
#include <xaudio2.h>
#include <xaudio2fx.h>

static IXAudio2* pXAudio2 = NULL;
static IXAudio2MasteringVoice* pMasterVoice = NULL;
static IXAudio2SourceVoice* pSourceVoice = NULL;
static XAUDIO2_BUFFER sAudioBuffer;
static XAUDIO2_VOICE_STATE vState;
static IUnknown* pXAPO = NULL;
static bool effectEnable = false;

int (*XAudio2GetNextSound)(int);
static int XAudio2SetVolume(); // forward

BYTE* pAudioBuffers = NULL;
int currentBuffer = 0;

static int cbLoopLen = 0;					// Loop length (in bytes) calculated
static int nXAudio2Fps = 0;					// Application fps * 100
static float nXAudio2Vol = 1.0f;

struct StreamingVoiceContext : public IXAudio2VoiceCallback
{
	HANDLE hBufferEndEvent;

	StreamingVoiceContext() {
		hBufferEndEvent = NULL;
		hBufferEndEvent = CreateEvent( NULL, FALSE, FALSE, NULL);
	}
	virtual ~StreamingVoiceContext() {
		CloseHandle(hBufferEndEvent);
		hBufferEndEvent = NULL;
	}

	STDMETHOD_(void, OnBufferEnd) (void * /*pBufferContext*/) {
		SetEvent(hBufferEndEvent);
	}

	// dummies:
	STDMETHOD_(void, OnVoiceProcessingPassStart) (UINT32 /*BytesRequired*/) {}
	STDMETHOD_(void, OnVoiceProcessingPassEnd) () {}
	STDMETHOD_(void, OnStreamEnd) () {}
	STDMETHOD_(void, OnBufferStart) (void * /*pBufferContext*/) {}
	STDMETHOD_(void, OnLoopEnd) (void * /*pBufferContext*/) {}
	STDMETHOD_(void, OnVoiceError) (void * /*pBufferContext*/, HRESULT /*Error*/) {};
};
StreamingVoiceContext voiceContext;

static int XAudio2GetNextSoundFiller(int)
{
	if (nAudNextSound == NULL) {
		return 1;
	}
	AudWriteSilence();

	return 0;
}

static int XAudio2SetCallback(int (*pCallback)(int))
{
	if (pCallback == NULL) {
		XAudio2GetNextSound = XAudio2GetNextSoundFiller;
	} else {
		XAudio2GetNextSound = pCallback;
	}

	return 0;
}

static int XAudio2BlankSound()
{
	if (pAudioBuffers) {
		memset(pAudioBuffers, 0, cbLoopLen);
	}

	// Also blank the nAudNextSound buffer
	if (nAudNextSound) {
		AudWriteSilence();
	}

	return 0;
}

static int XAudio2Check()
{
	if (!pSourceVoice || !pAudioBuffers) {
		return 1;
	}

	const int nMaxQueued = nAudSegCount - 1;

	pSourceVoice->GetState(&vState);

	if ((int)vState.BuffersQueued >= nMaxQueued) {
		DWORD nTimeout = (nXAudio2Fps > 0) ? (2 * 100000 / nXAudio2Fps) : 40;
		WaitForSingleObject(voiceContext.hBufferEndEvent, nTimeout);

		pSourceVoice->GetState(&vState);
		if ((int)vState.BuffersQueued >= nMaxQueued) {
			return 0;
		}
	}

	if (nAudDSPModule[1] & 2) {
		if (!effectEnable) {
			pSourceVoice->EnableEffect(0);
			effectEnable = true;
		}
	} else {
		if (effectEnable) {
			pSourceVoice->DisableEffect(0);
			effectEnable = false;
		}
	}

	// Fill every free slot. If we fell behind (heavy game), only the last frame is
	// drawn, same as the DirectSound plugin - otherwise we can never catch up.
	int nFree = nMaxQueued - (int)vState.BuffersQueued;

	while (nFree > 0) {
		nFree--;

		XAudio2GetNextSound((nFree == 0) || bAlwaysDrawFrames);

		// dsp update
		if (nAudDSPModule[1] & 1) {
			if (bRunPause)
				AudWriteSilence();
			else
				DspDo(nAudNextSound, nAudSegLen);
		}

		// copy & protect the audio data in own memory area while playing it
		memcpy(&pAudioBuffers[currentBuffer * nAudAllocSegLen], nAudNextSound, nAudAllocSegLen);

		sAudioBuffer.AudioBytes = nAudAllocSegLen;
		sAudioBuffer.pAudioData = &pAudioBuffers[currentBuffer * nAudAllocSegLen];

		currentBuffer++;
		currentBuffer %= (nAudSegCount);

		HRESULT hr = pSourceVoice->SubmitSourceBuffer(&sAudioBuffer); // send buffer to queue
		assert(hr == S_OK);
		(void)hr;
	}

	return 0;
}

static int XAudio2EffectInit()
{
	HRESULT hr = XAudio2CreateReverb(&pXAPO);
	if (FAILED(hr)) {
		return 1;
	}

	XAUDIO2_EFFECT_DESCRIPTOR descriptor;
	descriptor.InitialState = TRUE;
	descriptor.OutputChannels = 2;
	descriptor.pEffect = pXAPO;

	XAUDIO2_EFFECT_CHAIN chain;
	chain.EffectCount = 1;
	chain.pEffectDescriptors = &descriptor;

	hr = pSourceVoice->SetEffectChain(&chain);
	if (FAILED(hr)) {
		return 1;
	}

	if (nAudDSPModule[1] & 2) {
		pSourceVoice->EnableEffect(0);
		effectEnable = true;
	} else {
		pSourceVoice->DisableEffect(0);
		effectEnable = false;
	}

	return 0;
}

static void XAudio2EffectExit()
{
	RELEASE(pXAPO);
}

static void XAudio2ExitVoices()
{
	if (pSourceVoice) {
		pSourceVoice->Stop(0);
		pSourceVoice->DestroyVoice();
		pSourceVoice = NULL;
	}
	if (pMasterVoice) {
		pMasterVoice->DestroyVoice();
		pMasterVoice = NULL;
	}
}

static int XAudio2Exit()
{
	DspExit();

	// Cleanup XAudio2
	XAudio2EffectExit();

	XAudio2ExitVoices();

	RELEASE(pXAudio2);

	if (nAudNextSound) {
		free(nAudNextSound);
		nAudNextSound = NULL;
	}

	if (pAudioBuffers) {
		free(pAudioBuffers);
		pAudioBuffers = NULL;
	}

	XAudio2GetNextSound = NULL;

	return 0;
}

static int XAudio2InitVoices()
{
	HRESULT hr;

	// Create a mastering voice
	if (FAILED(hr = pXAudio2->CreateMasteringVoice(&pMasterVoice, XAUDIO2_DEFAULT_CHANNELS, nAudSampleRate[1], 0, 0, NULL))) {
		return 1;
	}

	// Make the format of the sound
	WAVEFORMATEX wfx;
	memset(&wfx, 0, sizeof(wfx));
	wfx.cbSize = sizeof(wfx);
	wfx.wFormatTag = WAVE_FORMAT_PCM;
	wfx.nChannels = 2;											// stereo
	wfx.nSamplesPerSec = nAudSampleRate[1];						// sample rate
	wfx.wBitsPerSample = 16;									// 16-bit
	wfx.nBlockAlign = wfx.wBitsPerSample * wfx.nChannels / 8;	// bytes per sample
	wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

	// Create the source voice
	if (FAILED(hr = pXAudio2->CreateSourceVoice(&pSourceVoice, &wfx, 0, XAUDIO2_DEFAULT_FREQ_RATIO, &voiceContext, NULL, NULL))) {
		return 1;
	}

	return 0;
}

static int XAudio2Init()
{
	if (nAudSampleRate[1] <= 0) {
		return 0;
	}

	nXAudio2Fps = nAppVirtualFps;

	// Calculate the Seg Length and Loop length (round to nearest sample)
	nAudSegLen = (nAudSampleRate[1] * 100 + (nXAudio2Fps >> 1)) / nXAudio2Fps;
	nAudAllocSegLen = nAudSegLen << 2;
	cbLoopLen = (nAudSegLen * nAudSegCount) << 2;

	// Initialize XAudio2
	if (FAILED(nCOMInit)) {
		return 1;
	}

	HRESULT hr;
	// XAUDIO2_DEFAULT_PROCESSOR is Processor1 in the newer SDK headers, which pins
	// XAudio2's mixing thread to core 0 - let the scheduler place it instead.
	if (FAILED(hr = XAudio2Create(&pXAudio2, 0, XAUDIO2_ANY_PROCESSOR))) {
		return 1;
	}

	if (XAudio2InitVoices()) {
		XAudio2Exit();
		return 1;
	}

	ZeroMemory(&sAudioBuffer, sizeof(sAudioBuffer));

	nAudNextSound = (short*)malloc(nAudAllocSegLen);		// The next sound block to put in the stream
	if (nAudNextSound == NULL) {
		XAudio2Exit();
		return 1;
	}

	// create own buffers to store sound data because it must not be
	// manipulated while the voice plays from it
	pAudioBuffers = (BYTE *)malloc(cbLoopLen);
	if (pAudioBuffers == NULL) {
		XAudio2Exit();
		return 1;
	}
	currentBuffer = 0;

	XAudio2SetCallback(NULL);

	DspInit();
	
	XAudio2EffectInit();

	return 0;
}

static int XAudio2Play()
{
	if (pSourceVoice == NULL) {
		return 1;
	}

	XAudio2BlankSound();
	XAudio2SetVolume();

	if (FAILED(pSourceVoice->Start(0))) {
		return 1;
	}
	return 0;
}

static int XAudio2Stop()
{
	if (!bAudOkay) {
		return 1;
	}

	if (pSourceVoice) {
		pSourceVoice->Stop(0);
	}

	return 0;
}

static int XAudio2SetVolume()
{
	if (nAudVolume == 10000) {
		nXAudio2Vol = 1.0f;
	} else {
		if (nAudVolume == 0) {
			nXAudio2Vol = 0.0f;
		} else {
			nXAudio2Vol = ((double)nAudVolume / 10000) * ((double)nAudVolume / 10000);
		}
	}

	if (nXAudio2Vol < 0.0f) {
		nXAudio2Vol = 0.0f;
	}

	if (!pSourceVoice) {
		return 0;
	}

	pSourceVoice->SetVolume(nXAudio2Vol);

	return 1; // 1 succeeds here.
}

static int XAudio2GetSettings(InterfaceInfo* pInfo)
{
	TCHAR szString[MAX_PATH] = _T("");
	_sntprintf(szString, MAX_PATH, _T("Audio is delayed by approx. %ims"), int(100000.0 / (nXAudio2Fps / (nAudSegCount - 1.0))));
	IntInfoAddStringModule(pInfo, szString);
	return 0;
}

struct AudOut AudOutXAudio2 = { XAudio2BlankSound, XAudio2Check, XAudio2Init, XAudio2SetCallback, XAudio2Play, XAudio2Stop, XAudio2Exit, XAudio2SetVolume, XAudio2GetSettings, _T("XAudio2 audio output") };
