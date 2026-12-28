// CPS+ 2.0 soundtrack packs for the CPS-1, CPS-1.5 and CPS-2 drivers.

#include "burnint.h"

#include "burn_cpsplus.h"

#ifdef FBNEO_CPS_SOUNDTRACK
#include "burn_ost.h"
#include "cpsplus2_audio.h"

char szCpsPlusPath[512] = "";

namespace {

cpsplus2::Session *session = NULL;
INT32 family = 0;
UINT8 *shared = NULL;
std::vector<INT16> frame;		// this frame's recording samples
INT32 cursor = 0, frame_len = 0;
UINT8 state[cpsplus2::Session::STATE_SIZE];
INT32 volume_step = 0;			// the frontend's Pack Volume for the game being started

const INT32 percent[4] = { 100, 125, 150, 75 };

INT32 FrameLength()
{
	if (nBurnSoundLen > 0) return nBurnSoundLen;
	return nBurnFPS > 0 ? INT32(INT64(48000) * 100 / nBurnFPS) : 800;
}

// Render the recording up to sample nPos of this frame.
void Advance(INT32 nPos)
{
	if (!session) return;
	if (frame_len != FrameLength()) {
		frame_len = FrameLength();
		frame.assign(size_t(frame_len) * 2, 0);
		if (cursor > frame_len) cursor = frame_len;
	}
	if (nPos > frame_len) nPos = frame_len;
	if (nPos <= cursor) return;
	session->render(&frame[size_t(cursor) * 2], nPos - cursor);
	cursor = nPos;
}

}

INT32 CpsPlusInit(const char *szSetName, INT32 nFamily, UINT8 *pSharedRam, void (*pMailbox)(UINT8))
{
	CpsPlusExit();
	// Like OST packs: off when the frontend says so (netplay).
	if (!bBurnOstEnable || !szCpsPlusPath[0] || (nFamily != CPSPLUS_CPS1 && !pSharedRam)) return 0;
	std::string folder = szCpsPlusPath;
	while (folder.size() > 1 && (folder[folder.size() - 1] == '/' || folder[folder.size() - 1] == '\\'))
		folder.erase(folder.size() - 1);
	cpsplus2::Session *s = new cpsplus2::Session;
	UINT32 const rate = nBurnSoundRate > 0 ? UINT32(nBurnSoundRate) : 48000;
	// The board family check (B6) is part of the contract.
	bool const derived = s->open(folder, szSetName, nFamily, rate);
	for (std::map<std::string, std::string>::const_iterator r = s->rejected_files.begin(); r != s->rejected_files.end(); ++r)
		bprintf(PRINT_IMPORTANT, _T("CPS+ rejected %S (%S)\n"), r->first.c_str(), r->second.c_str());
	for (std::map<int, std::string>::const_iterator r = s->rejected.begin(); r != s->rejected.end(); ++r)
		bprintf(PRINT_IMPORTANT, _T("CPS+ rejected slot %d (%S)\n"), r->first, r->second.c_str());
	if (!derived) {
		delete s;
		return 0;
	}
	// A derived launcher keeps the device even with no admitted slot (D11).
	session = s;
	family = nFamily;
	shared = pSharedRam;
	if (family != CPSPLUS_CPS1) {
		UINT32 const home = cpsplus2::default_mailbox(family);
		s->host.poke = [home, pMailbox](UINT32 address, UINT8 value) {
			if (pMailbox && address - home == 0x1f) pMailbox(value);
			else shared[(address - home) >> 1] = value;
		};
	}
	s->pack_volume_step = volume_step;
	cursor = 0;
	frame_len = 0;
	for (size_t i = 0; i < s->choices.size(); ++i)
		bprintf(0, _T("CPS+ slot %d: %S (%S)\n"), s->choices[i].key, s->choices[i].title.c_str(), s->choices[i].file.c_str());
	return 1;
}

void CpsPlusExit()
{
	delete session;
	session = NULL;
	family = 0;
	shared = NULL;
	frame.clear();
	cursor = frame_len = 0;
	memset(state, 0, sizeof(state));
}

void CpsPlusReset()
{
	if (!session) return;
	session->reset();
	std::fill(frame.begin(), frame.end(), 0);
	cursor = 0;
}

// Music: an admitted slot serves the set. The device alone needs no music.
INT32 CpsPlusActive() { return session && !session->choices.empty(); }
INT32 CpsPlusHasDevice() { return session && session->has_device(); }

UINT32 CpsPlusMailboxWindow()
{
	return CpsPlusActive() ? (session->launcher.effective_mailbox() - cpsplus2::default_mailbox(family)) >> 1 : 0;
}

INT32 CpsPlusPos(INT64 nCycles, INT64 nFrameCycles)
{
	if (nFrameCycles <= 0 || nCycles <= 0) return 0;
	INT64 const pos = nCycles * FrameLength() / nFrameCycles;
	return pos > FrameLength() ? FrameLength() : INT32(pos);
}

INT32 CpsPlusGameWrite(UINT32 nOffset, UINT8 nValue, INT32 nPos)
{
	if (!session) return 1;
	Advance(nPos);
	return session->host.game_write(cpsplus2::default_mailbox(family) + nOffset, nValue) != 0;
}

void CpsPlusLatchWrite(UINT8 nValue, INT32 nPos)
{
	if (!session) return;
	Advance(nPos);
	session->host.game_write(cpsplus2::default_mailbox(family) + 1, nValue);
}

UINT8 CpsPlusLatch() { return session->host.z80(); }

void CpsPlusSoundWrite(UINT32 nIndex, UINT8 nValue, INT32 nPos)
{
	if (!session) return;
	Advance(nPos);
	session->host.sound_write(cpsplus2::default_mailbox(family) + 2 * nIndex + 1, nValue);
}

UINT16 CpsPlusProbe(INT32 bWrite, UINT16 nValue, INT32 nSize, UINT16 nRam)
{
	if (!session) return nRam;
	bool answered = false;
	UINT16 const v = session->device.probe(bWrite != 0, nValue, nSize, &answered);
	return answered ? v : nRam;
}

UINT16 CpsPlusPortRead(UINT32 nOffset, INT32 nSize) { return session ? session->device.read(nOffset, nSize) : 0xffff; }
void CpsPlusPortWrite(UINT32 nOffset, UINT16 nValue, INT32 nSize) { if (session) session->device.write(nOffset, nValue, nSize); }

void CpsPlusFrame()
{
	if (session) session->frame();
}

void CpsPlusRender(INT16 *pSoundBuf, INT32 nLen)
{
	if (!session) return;
	Advance(frame_len ? frame_len : FrameLength());
	if (pSoundBuf && nLen > 0) {
		INT32 const n = std::min(nLen, frame_len);
		for (INT32 i = 0; i < n * 2; ++i) {
			INT32 const v = pSoundBuf[i] + frame[i];
			pSoundBuf[i] = INT16(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
		}
	}
	std::fill(frame.begin(), frame.end(), 0);
	cursor = 0;
}

void CpsPlusScan(INT32 nAction, INT32 *pnMin)
{
	if (!(nAction & ACB_DRIVER_DATA)) return;
	// One layout with or without packs, so states load across both.
	// An older standalone state can omit this named block.
	if (nAction & ACB_WRITE) memset(state, 0, sizeof(state));
	if (session && (nAction & ACB_READ)) session->save(state);
	struct BurnArea ba;
	memset(&ba, 0, sizeof(ba));
	ba.Data = state;
	ba.nLen = sizeof(state);
	ba.szName = "CPS+ soundtrack";
	BurnAcb(&ba);
	if (session && (nAction & ACB_WRITE)) {
		session->load(state);
		cursor = 0;
		std::fill(frame.begin(), frame.end(), 0);
	}
}

INT32 CpsPlusCue()
{
	return (session && session->host.cue && session->host.cue->live) ? INT32(session->host.cue->command) : -1;
}

INT32 CpsPlusCueWithheld() { return CpsPlusCue() >= 0 && session->host.cue->blocked; }
void CpsPlusSetCueWithheld(INT32 bWithheld) { if (CpsPlusCue() >= 0) session->host.cue->blocked = bWithheld != 0; }

INT32 CpsPlusChoiceCount()
{
	// A companion recording plays by itself and has no menu.
	return (CpsPlusActive() && !session->automatic()) ? INT32(session->choices.size()) + 1 : 0;
}

const char *CpsPlusChoiceName(INT32 nIndex)
{
	if (!session || nIndex <= 0 || nIndex > INT32(session->choices.size())) return "Original";
	return session->choices[nIndex - 1].title.c_str();
}

INT32 CpsPlusChoiceRecording(INT32 nIndex)
{
	if (!session || nIndex <= 0 || nIndex > INT32(session->choices.size())) return 0;
	return session->choices[nIndex - 1].recording;
}

INT32 CpsPlusSelectedIndex()
{
	if (!session) return 0;
	int const key = session->shown_key();
	for (size_t i = 0; i < session->choices.size(); ++i)
		if (session->choices[i].key == key) return INT32(i) + 1;
	return 0;
}

void CpsPlusSelectIndex(INT32 nIndex)
{
	if (!session || session->automatic()) return;
	if (nIndex <= 0 || nIndex > INT32(session->choices.size())) session->select(0);
	else session->select(session->choices[nIndex - 1].key);
}

INT32 CpsPlusPackVolume() { return percent[volume_step & 3]; }

void CpsPlusSetPackVolume(INT32 nPercent)
{
	for (INT32 i = 0; i < 4; ++i)
		if (percent[i] == nPercent) {
			volume_step = i;
			if (session) session->pack_volume_step = i;
		}
}

#endif
