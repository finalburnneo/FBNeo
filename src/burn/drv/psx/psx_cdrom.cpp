// FinalBurn Neo - Sony PlayStation CD-ROM controller
//
// The CXD1199 decoder and the HC05 sub-CPU that runs the drive, as seen from
// the main CPU: the four byte registers at 0x1f801800, the command set, the
// interrupts it raises (IRQ2), the sector buffer (read through the data FIFO
// or DMA channel 3), CD-DA playback and the XA-ADPCM decoder, both feeding the
// SPU's CD audio input.
//
// Behaviour and timings follow the "Nocash PSX specifications" (psx-spx).

#include <ctype.h>
#include "burnint.h"
#include "psx_intf.h"
#include "cd_interface.h"
#include "psx_cdrom.h"

// ---------------------------------------------------------------------------
// timings, in 33.8688MHz ticks

#define CD_CLOCK			33868800
#define SECTOR_TICKS_1X		(CD_CLOCK / 75)
#define SECTOR_TICKS_2X		(CD_CLOCK / 150)
#define ACK_TICKS			25000		// command -> first response
#define ACK_TICKS_INIT		80000
#define GETID_TICKS			19000		// GetID / ReadTOC second response
#define READTOC_TICKS		(CD_CLOCK / 2)
#define INIT_TICKS			120000
#define PAUSE_TICKS_1X		2200000
#define PAUSE_TICKS_2X		1100000
#define PAUSE_TICKS_IDLE	7000
#define STOP_TICKS			(CD_CLOCK / 4)
#define MOTOR_TICKS			(CD_CLOCK / 4)
#define NEXT_INT_TICKS		1500		// queued response, after the last one was acknowledged
#define TRAY_CLOSE_FRAMES	30

// stat bits
#define ST_ERROR			0x01
#define ST_MOTOR			0x02
#define ST_SEEKERROR		0x04
#define ST_IDERROR			0x08
#define ST_SHELLOPEN		0x10
#define ST_READ				0x20
#define ST_SEEK				0x40
#define ST_PLAY				0x80

// mode bits
#define MODE_CDDA			0x01
#define MODE_AUTOPAUSE		0x02
#define MODE_REPORT			0x04
#define MODE_XAFILTER		0x08
#define MODE_IGNORE			0x10
#define MODE_SIZE			0x20
#define MODE_XA				0x40
#define MODE_SPEED			0x80

enum { DRIVE_IDLE = 0, DRIVE_SEEK, DRIVE_READ, DRIVE_PLAY };
enum { AFTER_NONE = 0, AFTER_READ, AFTER_PLAY, AFTER_SEEKL };

#define AUDIO_RING			32768		// stereo samples at 44.1kHz (room for 2 sectors of 18.9kHz mono XA)
#define AUDIO_MARGIN		1024		// samples buffered beyond a sector's worth before output (re)starts
#define MAX_QUEUE			4
#define MAX_TRACKS			100

struct cd_response {
	UINT8 nInt;
	UINT8 nLen;
	UINT8 Data[16];
};

struct cd_state {
	UINT8 index;

	UINT8 param[16];
	UINT8 param_count;

	UINT8 resp[16];
	UINT8 resp_len;
	UINT8 resp_pos;

	UINT8 int_enable;
	UINT8 int_flag;

	cd_response queue[MAX_QUEUE];
	UINT8 queue_count;

	// command in progress
	UINT8 busy;
	UINT8 command;
	UINT8 cmd_param[16];
	UINT8 cmd_param_count;

	// second response of a command (INT2 / INT5)
	UINT8 second_pending;
	cd_response second;

	// drive
	UINT8 stat;
	UINT8 mode;
	UINT8 filter_file, filter_channel;
	UINT8 muted;
	UINT8 adpcm_muted;
	UINT8 drive;			// DRIVE_*
	UINT8 after_seek;		// AFTER_*
	UINT8 setloc_pending;
	UINT8 tray_open;		// shell open as the drive sees it
	UINT8 shell_latch;		// ST_SHELLOPEN stays until a Getstat once the shell is closed
	UINT8 play_track;		// track being played (1-based), 0 = none
	UINT8 report_toggle;
	INT32 setloc_lba;
	INT32 lba;				// next sector under the head
	INT32 seek_target;

	// sector buffer and data FIFO
	UINT8 sector[2352];		// last sector read (raw, sync included)
	UINT8 sector_ready;		// bit 0: sector[] holds a sector not yet loaded into the FIFO, bit 1: the FIFO has an old one again
	UINT8 header_valid;
	UINT8 last_header[8];	// GetlocL: header + subheader of the last data sector
	UINT8 fifo[2352];
	UINT32 fifo_len;
	UINT32 fifo_pos;

	// event times (absolute ticks, ~0 = none)
	UINT64 t_cmd;
	UINT64 t_second;
	UINT64 t_drive;
	UINT64 t_queue;

	// audio
	UINT8 vol_ll, vol_lr, vol_rl, vol_rr;			// applied
	UINT8 pvol_ll, pvol_lr, pvol_rl, pvol_rr;		// pending (written, not applied yet)
	INT32 xa_prev[2][2];
	INT32 xa_frac;			// resampler phase, in 1/7 input samples
	INT16 xa_last[2];		// last decoded input sample (for interpolation)
	UINT8 xa_cur_set;		// without the XA filter: the file / channel being played
	UINT8 xa_cur_file, xa_cur_channel;
	INT16 ring[AUDIO_RING * 2];
	UINT32 ring_rd;
	UINT32 ring_wr;
	UINT32 ring_priming;
	UINT32 sector_samples;	// samples the last sector gave (counted while it's decoded)
	UINT32 sector_count;
	UINT32 prime_wait;		// samples waited for the buffer to fill
	INT32 hold[2];			// last sample out, faded out when the buffer runs dry

	INT32 tray_timer;
	UINT32 tray_changes;
	INT32 tray_request;
};

static cd_state cd;

static INT32 nRegionChar = 'A';
static INT32 nTrackCount = 0;
static INT32 nTrackStart[MAX_TRACKS + 1];	// [nTrackCount] = lead-out
static INT32 nTrackIndex0[MAX_TRACKS];	// where the pregap (index 0) begins
static INT32 nTrackAudio[MAX_TRACKS];
static INT32 bDiscPresent = 0;

static const UINT64 NEVER = ~(UINT64)0;

// ---------------------------------------------------------------------------
// helpers

static inline UINT8 tobcd(INT32 v) { return ((v / 10) << 4) | (v % 10); }
static inline INT32 frombcd(UINT8 v) { return (v >> 4) * 10 + (v & 0x0f); }

static void lba_to_msf(INT32 lba, UINT8 *m, UINT8 *s, UINT8 *f)	// lba: absolute, 0 = 00:02:00
{
	lba += 150;
	if (lba < 0) lba = 0;
	*m = tobcd((lba / 4500) % 100);
	*s = tobcd((lba / 75) % 60);
	*f = tobcd(lba % 75);
}

// The sectors whose Q subchannel (position data) is damaged on purpose. Many European
// games check for them (LibCrypt) and hang or misbehave when they aren't there, and
// disc images don't have the subchannels: Crash Bash (Europe) stays at "loading" in
// adventure mode. An .sbi file lists them, in the first of these that has one:
//   <image>.sbi, next to the image
//   sbi.zip (or .7z), next to the image or in support/hdd, with either
//     ByName/<image>.sbi	(tells apart the discs that share a serial, like Spyro 3's)
//     <serial>.sbi			(SCES-02834.sbi)
#define MAX_BADQ		256
static INT32 nBadQ[MAX_BADQ];
static INT32 nBadQCount = 0;
static TCHAR szBadQImage[MAX_PATH];		// the image they are for (read once: states load every frame with run-ahead)

INT32 __cdecl ZipLoadOneFile(char* arcName, const char* fileName, void** Dest, INT32* pnWrote);
char* TCHARToANSI(const TCHAR* pszInString, char* pszOutString, INT32 nOutSize);
#define _TtoA(a)	TCHARToANSI(a, NULL, 0)

static INT32 sbi_parse(const UINT8 *d, INT32 len)
{
	if (len < 4 || memcmp(d, "SBI", 4)) return 0;

	// each: minute, second, frame (bcd), then the kind and its data
	for (INT32 p = 4; p + 4 <= len && nBadQCount < MAX_BADQ; p += 4 + ((d[p + 3] == 1) ? 10 : 3)) {
		nBadQ[nBadQCount++] = (frombcd(d[p]) * 60 + frombcd(d[p + 1])) * 75 + frombcd(d[p + 2]) - 150;
	}
	return nBadQCount;
}

static INT32 sbi_from_zip(const char *szZip, const char *szFile)
{
	void *data = NULL;
	INT32 len = 0, ret = 0;

	if (strlen(szZip) + 5 > MAX_PATH) return 0;

	if (ZipLoadOneFile((char*)szZip, szFile, &data, &len) == 0 && data) {
		ret = sbi_parse((UINT8*)data, len);
	}
	free(data);

	if (ret) bprintf(0, _T("PSX CD-ROM: %d sectors with a damaged subchannel (sbi.zip, %S)\n"), ret, szFile);
	return ret;
}

// the user data of a data track's sector, NULL when it can't be read
static const UINT8 *read_data_sector(INT32 lba, UINT8 *raw)
{
	if (CDEmuReadRawSector(lba, raw)) return NULL;
	return raw + ((raw[15] == 2) ? 24 : 16);
}

// "SCES-02834", from the name of the boot file in SYSTEM.CNF (cdrom:\SCES_028.34;1)
static INT32 disc_serial(char *szSerial)
{
	UINT8 raw[2352];
	const UINT8 *d = read_data_sector(16, raw);
	if (d == NULL || memcmp(d + 1, "CD001", 5)) return 0;

	const INT32 dir = d[158] | (d[159] << 8) | (d[160] << 16);
	const INT32 dir_sectors = (d[166] | (d[167] << 8) | (d[168] << 16)) / 2048;
	INT32 cnf = 0;

	for (INT32 i = 0; i < dir_sectors && i < 16 && cnf == 0; i++) {
		if ((d = read_data_sector(dir + i, raw)) == NULL) return 0;
		for (INT32 p = 0; p + 33 + 10 <= 2048 && d[p]; p += d[p]) {
			if (d[p + 32] >= 10 && memcmp(d + p + 33, "SYSTEM.CNF", 10) == 0) {
				cnf = d[p + 2] | (d[p + 3] << 8) | (d[p + 4] << 16);
				break;
			}
		}
	}
	if (cnf == 0 || (d = read_data_sector(cnf, raw)) == NULL) return 0;

	// four letters, a separator, three digits, a dot and two digits
	for (INT32 p = 0; p + 11 <= 2048 && d[p]; p++) {
		INT32 n = 0;
		for (INT32 i = 0; i < 11; i++) {
			const UINT8 c = d[p + i];
			if (i < 4) {
				if (!isalpha(c)) break;
				szSerial[n++] = toupper(c);
			} else if (i == 4) {
				if (c != '_' && c != '-') break;
				szSerial[n++] = '-';
			} else if (i == 8) {
				if (c != '.') break;
			} else {
				if (!isdigit(c)) break;
				szSerial[n++] = c;
			}
		}
		if (n == 10) {
			szSerial[n] = 0;
			return 1;
		}
	}
	return 0;
}

static void read_sbi()
{
	if (_tcsncmp(szBadQImage, CDEmuImage, MAX_PATH) == 0) return;
	_tcsncpy(szBadQImage, CDEmuImage, MAX_PATH);

	nBadQCount = 0;

	// the image's path and name, without the extension
	TCHAR szImage[MAX_PATH + 8];
	_tcsncpy(szImage, CDEmuImage, MAX_PATH);
	szImage[MAX_PATH - 1] = 0;

	TCHAR *pName = szImage;
	for (TCHAR *p = szImage; *p; p++) {
		if (*p == _T('/') || *p == _T('\\')) pName = p + 1;
	}
	TCHAR *pExt = _tcsrchr(pName, _T('.'));
	if (pExt == NULL) pExt = pName + _tcslen(pName);

	_tcscpy(pExt, _T(".sbi"));
	FILE *fp = _tfopen(szImage, _T("rb"));
	if (fp) {
		UINT8 d[4 + MAX_BADQ * 14];
		const INT32 ret = sbi_parse(d, fread(d, 1, sizeof(d), fp));
		fclose(fp);
		if (ret) {
			bprintf(0, _T("PSX CD-ROM: %d sectors with a damaged subchannel (%s)\n"), ret, szImage);
			return;
		}
	}

	char szByName[MAX_PATH * 2 + 16];
	char szSerial[16 + 4] = "";
	snprintf(szByName, sizeof(szByName), "ByName/%s", _TtoA(pName));
	if (disc_serial(szSerial)) strcat(szSerial, ".sbi");

	*pName = 0;
	for (INT32 i = 0; i < 2; i++) {
		char szZip[MAX_PATH * 2 + 16];
		snprintf(szZip, sizeof(szZip), "%ssbi", _TtoA(i ? szAppHDDPath : szImage));

		if (sbi_from_zip(szZip, szByName)) return;
		if (szSerial[0] && sbi_from_zip(szZip, szSerial)) return;
	}
}

static INT32 is_bad_q(INT32 lba)
{
	for (INT32 i = 0; i < nBadQCount; i++) {
		if (nBadQ[i] == lba) return 1;
	}
	return 0;
}

static void read_toc()
{
	nTrackCount = 0;
	bDiscPresent = 0;

	if (!CDEmuImage[0]) return;

	for (INT32 i = 0; i < MAX_TRACKS; i++) {
		INT32 start = 0, audio = 0, pregap = 0;
		if (CDEmuGetTrackInfo(i, &start, &audio, &pregap)) break;
		nTrackStart[i] = start;
		nTrackIndex0[i] = start - pregap;
		nTrackAudio[i] = audio;
		nTrackCount++;
	}
	nTrackStart[nTrackCount] = CDEmuGetSectorCount();

	bDiscPresent = (nTrackCount > 0);

	if (bDiscPresent) read_sbi();
}

static INT32 track_of(INT32 lba)	// 1-based
{
	for (INT32 i = nTrackCount - 1; i >= 0; i--) {
		if (lba >= nTrackIndex0[i]) return i + 1;
	}
	return 1;
}

static UINT64 now() { return PsxGetTicks(); }

static void schedule();

// ---------------------------------------------------------------------------
// interrupts and responses

static void irq_update()
{
	if (cd.int_flag & cd.int_enable & 0x1f) {
		PsxSetIRQ(PSX_IRQ_CDROM);
	}
}

static void deliver(const cd_response *r)
{
	cd.int_flag = r->nInt;
	memcpy(cd.resp, r->Data, 16);
	cd.resp_len = r->nLen;
	cd.resp_pos = 0;
	irq_update();
}

// a response with its interrupt: now if nothing is pending, else after the pending one is acknowledged
static void respond(INT32 nInt, const UINT8 *data, INT32 len)
{
	cd_response r;
	memset(&r, 0, sizeof(r));
	r.nInt = nInt;
	r.nLen = (len > 16) ? 16 : len;
	if (len) memcpy(r.Data, data, r.nLen);

	if (cd.int_flag == 0 && cd.queue_count == 0) {
		deliver(&r);
		return;
	}

	// a new data sector replaces one still waiting
	if (nInt == 1) {
		for (INT32 i = 0; i < cd.queue_count; i++) {
			if (cd.queue[i].nInt == 1) {
				cd.queue[i] = r;
				return;
			}
		}
		if (cd.int_flag == 1 && cd.queue_count == 0) {
			// the last one isn't acknowledged yet: the new sector overwrites it
			memcpy(cd.resp, r.Data, 16);
			cd.resp_len = r.nLen;
			cd.resp_pos = 0;
			return;
		}
	}

	if (cd.queue_count < MAX_QUEUE) {
		cd.queue[cd.queue_count++] = r;
	}
}

static void respond_stat(INT32 nInt)
{
	UINT8 d = cd.stat;
	respond(nInt, &d, 1);
}

static void respond_error(UINT8 code)
{
	UINT8 d[2] = { (UINT8)(cd.stat | ST_ERROR), code };
	respond(5, d, 2);
}

static void second_response(INT32 nInt, const UINT8 *data, INT32 len, UINT64 ticks)
{
	memset(&cd.second, 0, sizeof(cd.second));
	cd.second.nInt = nInt;
	cd.second.nLen = len;
	memcpy(cd.second.Data, data, len);
	cd.second_pending = 1;
	cd.t_second = now() + ticks;
}

// ---------------------------------------------------------------------------
// audio

static void ring_push(INT32 l, INT32 r)
{
	if (++cd.sector_count > cd.sector_samples) cd.sector_samples = cd.sector_count;
	UINT32 next = (cd.ring_wr + 1) % AUDIO_RING;
	if (next == cd.ring_rd) {	// full
		return;
	}
	cd.ring[cd.ring_wr * 2 + 0] = (INT16)l;
	cd.ring[cd.ring_wr * 2 + 1] = (INT16)r;
	cd.ring_wr = next;
}

// a new read or play starts: the decoder and its buffer start over, as on the
// real drive (it holds a sector at most, nothing old is heard afterwards)
static void audio_decoder_reset()
{
	memset(cd.xa_prev, 0, sizeof(cd.xa_prev));
	cd.xa_frac = 0;
	cd.xa_last[0] = cd.xa_last[1] = 0;
	cd.xa_cur_set = 0;
	cd.ring_rd = cd.ring_wr = 0;
	cd.ring_priming = 1;
	cd.prime_wait = 0;
	cd.sector_samples = 0;
	cd.hold[0] = cd.hold[1] = 0;
}

static void cd_audio(INT32 *l, INT32 *r)
{
	const UINT32 fill = (cd.ring_wr - cd.ring_rd + AUDIO_RING) % AUDIO_RING;

	// the sectors come in bursts (an XA sector is 53ms or more of sound), the SPU
	// takes a sample at a time: (re)start only with a sector's worth and a margin
	// buffered, so the next sector is always there in time. A stream that stops
	// (its last sector) plays out once a sector would have come.
	if (fill == 0) {
		if (!cd.ring_priming) cd.prime_wait = 0;
		cd.ring_priming = 1;
	}
	if (cd.ring_priming) {
		if (fill && fill < cd.sector_samples + AUDIO_MARGIN && cd.prime_wait < cd.sector_samples + AUDIO_MARGIN) {
			cd.prime_wait++;
			// what was playing fades out, not cut off
			cd.hold[0] -= cd.hold[0] / 32;
			cd.hold[1] -= cd.hold[1] / 32;
			*l = cd.muted ? 0 : (cd.hold[0] * cd.vol_ll + cd.hold[1] * cd.vol_rl) >> 7;
			*r = cd.muted ? 0 : (cd.hold[0] * cd.vol_lr + cd.hold[1] * cd.vol_rr) >> 7;
			return;
		}
		if (fill == 0) {
			cd.hold[0] -= cd.hold[0] / 32;
			cd.hold[1] -= cd.hold[1] / 32;
			*l = cd.muted ? 0 : (cd.hold[0] * cd.vol_ll + cd.hold[1] * cd.vol_rl) >> 7;
			*r = cd.muted ? 0 : (cd.hold[0] * cd.vol_lr + cd.hold[1] * cd.vol_rr) >> 7;
			return;
		}
		cd.ring_priming = 0;
		cd.prime_wait = 0;
	}

	INT32 sl = cd.ring[cd.ring_rd * 2 + 0];
	INT32 sr = cd.ring[cd.ring_rd * 2 + 1];
	cd.ring_rd = (cd.ring_rd + 1) % AUDIO_RING;
	cd.hold[0] = sl;
	cd.hold[1] = sr;

	if (cd.muted) {
		*l = *r = 0;
		return;
	}

	*l = (sl * cd.vol_ll + sr * cd.vol_rl) >> 7;
	*r = (sl * cd.vol_lr + sr * cd.vol_rr) >> 7;
}

static void cdda_sector(const UINT8 *raw)
{
	if (cd.muted) return;
	cd.sector_count = 0;

	for (INT32 i = 0; i < 588; i++) {
		INT16 l = (INT16)(raw[i * 4 + 0] | (raw[i * 4 + 1] << 8));
		INT16 r = (INT16)(raw[i * 4 + 2] | (raw[i * 4 + 3] << 8));
		ring_push(l, r);
	}
}

// XA-ADPCM

static const INT32 xa_k0[4] = { 0, 60, 115, 98 };
static const INT32 xa_k1[4] = { 0, 0, -52, -55 };

static inline INT32 clamp16(INT32 v) { return (v < -32768) ? -32768 : (v > 32767) ? 32767 : v; }

// resample 37800Hz (or 18900Hz, each sample twice) to 44100Hz: 7 out for 6 in
static void xa_output(INT32 l, INT32 r)
{
	// linear interpolation between the last input sample and this one
	while (cd.xa_frac < 7) {
		INT32 ol = cd.xa_last[0] + ((l - cd.xa_last[0]) * cd.xa_frac) / 7;
		INT32 orr = cd.xa_last[1] + ((r - cd.xa_last[1]) * cd.xa_frac) / 7;
		ring_push(ol, orr);
		cd.xa_frac += 6;
	}
	cd.xa_frac -= 7;
	cd.xa_last[0] = l;
	cd.xa_last[1] = r;
}

static void xa_sector(const UINT8 *raw)
{
	cd.sector_count = 0;
	const UINT8 coding = raw[19];
	const INT32 stereo = (coding & 0x03) == 1;
	const INT32 half = (coding & 0x0c) == 4;	// 18900Hz
	const INT32 bits8 = (coding & 0x30) == 0x10;

	INT16 out[18 * 224];
	INT32 n = 0;

	for (INT32 p = 0; p < 18; p++) {
		const UINT8 *g = raw + 24 + p * 128;
		const INT32 units = bits8 ? 4 : 8;

		for (INT32 u = 0; u < units; u++) {
			const UINT8 param = g[4 + u];
			// the sample sits at the top of 16 bits, scaled down by the range
			INT32 shift = param & 0x0f;
			INT32 filter = (param >> 4) & 3;
			INT32 ch = stereo ? (u & 1) : 0;
			INT32 *prev = cd.xa_prev[ch];

			if (shift > 12) shift = 9;	// reserved ranges act as 9

			INT16 tmp[28];
			for (INT32 j = 0; j < 28; j++) {
				INT32 s;
				if (bits8) {
					s = (INT16)(g[16 + j * 4 + u] << 8);
				} else {
					UINT8 b = g[16 + j * 4 + (u >> 1)];
					s = (INT16)(((u & 1) ? (b >> 4) : (b & 0x0f)) << 12);
				}
				s >>= shift;
				s += (prev[0] * xa_k0[filter] + prev[1] * xa_k1[filter] + 32) >> 6;
				s = clamp16(s);
				prev[1] = prev[0];
				prev[0] = s;
				tmp[j] = s;
			}

			for (INT32 j = 0; j < 28; j++) out[n++] = tmp[j];
		}
	}

	if (cd.muted || cd.adpcm_muted) return;

	// n samples: mono -> n, stereo -> units alternate L / R in blocks of 28
	if (stereo) {
		for (INT32 b = 0; b + 56 <= n; b += 56) {
			for (INT32 j = 0; j < 28; j++) {
				xa_output(out[b + j], out[b + 28 + j]);
				if (half) xa_output(out[b + j], out[b + 28 + j]);
			}
		}
	} else {
		for (INT32 i = 0; i < n; i++) {
			xa_output(out[i], out[i]);
			if (half) xa_output(out[i], out[i]);
		}
	}
}

// ---------------------------------------------------------------------------
// drive

static INT32 sector_ticks() { return (cd.mode & MODE_SPEED) ? SECTOR_TICKS_2X : SECTOR_TICKS_1X; }

static INT32 seek_ticks(INT32 from, INT32 to)
{
	INT32 dist = abs(to - from);
	INT64 t = 20000 + (INT64)dist * 15;		// ~0.6ms + up to ~0.15s across a whole disc
	if (t > CD_CLOCK / 4) t = CD_CLOCK / 4;
	return (INT32)t;
}

// the drive stops by itself (end of a track): what's buffered still plays out
static void drive_stop_quiet()
{
	cd.drive = DRIVE_IDLE;
	cd.after_seek = AFTER_NONE;
	cd.t_drive = NEVER;
	cd.stat &= ~(ST_READ | ST_SEEK | ST_PLAY);
	cd.play_track = 0;
}

// the drive is stopped by a command: its sound stops at once, nothing still
// buffered is heard later (Bokan Desuyo pauses CD-DA after its fade out, then
// sets the volume back up)
static void drive_stop_activity()
{
	audio_decoder_reset();
	drive_stop_quiet();
}

static void start_seek(INT32 target, INT32 after)
{
	audio_decoder_reset();
	cd.stat &= ~(ST_READ | ST_PLAY);
	cd.stat |= ST_SEEK | ST_MOTOR;
	cd.drive = DRIVE_SEEK;
	cd.after_seek = after;
	cd.seek_target = target;
	cd.t_drive = now() + seek_ticks(cd.lba, target);
	cd.setloc_pending = 0;
}

static void start_read()
{
	audio_decoder_reset();
	cd.stat &= ~(ST_SEEK | ST_PLAY);
	cd.stat |= ST_READ | ST_MOTOR;
	cd.drive = DRIVE_READ;
	cd.t_drive = now() + sector_ticks();
}

static void start_play()
{
	audio_decoder_reset();
	cd.stat &= ~(ST_SEEK | ST_READ);
	cd.stat |= ST_PLAY | ST_MOTOR;
	cd.drive = DRIVE_PLAY;
	cd.play_track = track_of(cd.lba);
	cd.report_toggle = 0xff;	// (the frame tens last reported)
	cd.t_drive = now() + SECTOR_TICKS_1X;
}

static void read_sector_now()
{
	UINT8 raw[2352];
	if (!bDiscPresent || CDEmuReadRawSector(cd.lba, raw)) {
		memset(raw, 0, sizeof(raw));
	}
	const INT32 lba = cd.lba;
	cd.lba++;

	const INT32 audio = nTrackAudio[track_of(lba) - 1];

	if (audio) {
		// CD-DA through ReadN/ReadS (with the CDDA mode bit) delivers the samples as data
		if (!(cd.mode & MODE_CDDA)) return;
		memcpy(cd.sector, raw, 2352);
		cd.sector_ready |= 1;
		respond_stat(1);
		return;
	}

	// mode 2 sectors: XA audio goes to the decoder instead of the CPU
	if (raw[15] == 2) {
		const UINT8 file = raw[16], channel = raw[17], submode = raw[18];

		memcpy(cd.last_header, raw + 12, 8);
		cd.header_valid = 1;

		// real-time audio sectors go to the decoder (and never to the CPU)
		if ((cd.mode & MODE_XA) && (submode & 0x44) == 0x44) {
			if (cd.mode & MODE_XAFILTER) {
				if (file != cd.filter_file || channel != cd.filter_channel) return;
			} else {
				// no filter: stay with the first file / channel heard, until its end
				if (!cd.xa_cur_set) {
					cd.xa_cur_set = 1;
					cd.xa_cur_file = file;
					cd.xa_cur_channel = channel;
				} else if (file != cd.xa_cur_file || channel != cd.xa_cur_channel) {
					return;
				}
			}
			xa_sector(raw);
			if (submode & 0x80) cd.xa_cur_set = 0;	// end of file
			return;
		}
	} else {
		memcpy(cd.last_header, raw + 12, 4);
		memset(cd.last_header + 4, 0, 4);
		cd.header_valid = 1;
	}

	memcpy(cd.sector, raw, 2352);
	cd.sector_ready |= 1;
	respond_stat(1);
}

static void play_sector_now()
{
	UINT8 raw[2352];

	// end of the track
	const INT32 t = track_of(cd.lba);
	if (cd.lba >= nTrackStart[nTrackCount] || ((cd.mode & MODE_AUTOPAUSE) && t != cd.play_track)) {
		drive_stop_quiet();
		respond_stat(4);
		return;
	}

	if (!bDiscPresent || CDEmuReadRawSector(cd.lba, raw)) memset(raw, 0, sizeof(raw));
	if (nTrackAudio[t - 1]) cdda_sector(raw);

	const INT32 lba = cd.lba;
	cd.lba++;

	UINT8 am, as, af;
	lba_to_msf(lba, &am, &as, &af);
	if ((cd.mode & MODE_REPORT) && (af >> 4) != cd.report_toggle) {
		cd.report_toggle = af >> 4;

		const INT32 right = (af >> 4) & 1;
		INT32 peak = 0;
		for (INT32 i = 0; i < 588; i++) {
			INT32 v = (INT16)(raw[i * 4 + right * 2] | (raw[i * 4 + right * 2 + 1] << 8));
			if (v < 0) v = -v;
			if (v > peak) peak = v;
		}
		if (peak > 0x7fff) peak = 0x7fff;
		if (right) peak |= 0x8000;

		UINT8 d[8];
		d[0] = cd.stat;
		d[1] = tobcd(t);
		d[2] = (lba < nTrackStart[t - 1]) ? 0x00 : 0x01;	// (index 0: the pregap)
		if (right) {
			INT32 rel = lba - nTrackStart[t - 1];
			if (rel < 0) rel = -rel;
			d[3] = tobcd((rel / 4500) % 100);
			d[4] = tobcd((rel / 75) % 60) | 0x80;
			d[5] = tobcd(rel % 75);
		} else {
			d[3] = am; d[4] = as; d[5] = af;
		}
		d[6] = peak & 0xff;
		d[7] = peak >> 8;
		respond(1, d, 8);
	}
}

static void drive_event()
{
	cd.t_drive = NEVER;

	switch (cd.drive) {
		case DRIVE_SEEK:
			cd.lba = cd.seek_target;
			cd.stat &= ~ST_SEEK;
			switch (cd.after_seek) {
				case AFTER_READ: start_read(); break;
				case AFTER_PLAY: start_play(); break;
				case AFTER_SEEKL:
					cd.drive = DRIVE_IDLE;
					respond_stat(2);
				break;
				default:
					cd.drive = DRIVE_IDLE;
				break;
			}
			cd.after_seek = AFTER_NONE;
		break;

		case DRIVE_READ:
			read_sector_now();
			if (cd.drive == DRIVE_READ) cd.t_drive = now() + sector_ticks();
		break;

		case DRIVE_PLAY:
			play_sector_now();
			if (cd.drive == DRIVE_PLAY) cd.t_drive = now() + ((cd.mode & MODE_SPEED) ? SECTOR_TICKS_2X : SECTOR_TICKS_1X);
		break;
	}
}

// ---------------------------------------------------------------------------
// commands

static INT32 need_disc()
{
	if (cd.tray_open) {
		UINT8 d[2] = { (UINT8)(cd.stat | ST_ERROR), 0x08 };
		respond(5, d, 2);
		return 0;
	}
	if (!bDiscPresent) {
		UINT8 d[2] = { (UINT8)(cd.stat | ST_ERROR), 0x80 };
		respond(5, d, 2);
		return 0;
	}
	return 1;
}

static INT32 param_check(INT32 nMin, INT32 nMax)
{
	if (cd.cmd_param_count < nMin || cd.cmd_param_count > nMax) {
		respond_error(0x20);	// wrong number of parameters
		return 0;
	}
	return 1;
}

static void execute_command()
{
	const UINT8 c = cd.command;
	const UINT8 *p = cd.cmd_param;

	cd.busy = 0;

	switch (c)
	{
		case 0x00:	// Sync (invalid)
			respond_error(0x40);
		break;

		case 0x01:	// Getstat
			if (!param_check(0, 0)) break;
			respond_stat(3);
			if (!cd.tray_open) {
				cd.stat &= ~ST_SHELLOPEN;
			}
		break;

		case 0x02:	// Setloc
			if (!param_check(3, 3)) break;
			cd.setloc_lba = frombcd(p[0]) * 4500 + frombcd(p[1]) * 75 + frombcd(p[2]) - 150;
			cd.setloc_pending = 1;
			respond_stat(3);
		break;

		case 0x03: {	// Play
			if (!param_check(0, 1)) break;
			if (!need_disc()) break;
			INT32 target = cd.lba;
			if (cd.cmd_param_count == 1 && p[0] != 0) {
				INT32 t = frombcd(p[0]);
				if (t >= 1 && t <= nTrackCount) target = nTrackStart[t - 1];
				cd.setloc_pending = 0;
			} else if (cd.setloc_pending) {
				target = cd.setloc_lba;
			}
			respond_stat(3);
			if (target != cd.lba || cd.drive != DRIVE_PLAY) {
				if (target != cd.lba) start_seek(target, AFTER_PLAY);
				else start_play();
			}
			cd.setloc_pending = 0;
		}
		break;

		case 0x04:	// Forward
		case 0x05:	// Backward
			respond_stat(3);
			if (cd.drive == DRIVE_PLAY) {
				cd.lba += (c == 0x04) ? 75 : -75;
				if (cd.lba < 0) cd.lba = 0;
			}
		break;

		case 0x06:	// ReadN
		case 0x1b:	// ReadS
			if (!param_check(0, 0)) break;
			if (!need_disc()) break;
			respond_stat(3);
			// (the sector buffer keeps what it has: a game can still be
			// fetching the last sector, CTR does that from its INT1 handler)
			if (cd.setloc_pending && (cd.setloc_lba != cd.lba || cd.drive != DRIVE_READ)) {
				start_seek(cd.setloc_lba, AFTER_READ);
			} else if (cd.drive != DRIVE_READ) {
				start_read();
			}
			cd.setloc_pending = 0;
		break;

		case 0x07:	// MotorOn
			if (!param_check(0, 0)) break;
			if (cd.stat & ST_MOTOR) {
				respond_error(0x20);
				break;
			}
			cd.stat |= ST_MOTOR;
			respond_stat(3);
			{ UINT8 d = cd.stat; second_response(2, &d, 1, MOTOR_TICKS); }
		break;

		case 0x08:	// Stop
			if (!param_check(0, 0)) break;
			{
				INT32 was = cd.stat & ST_MOTOR;
				drive_stop_activity();
				respond_stat(3);
				cd.stat &= ~ST_MOTOR;
				UINT8 d = cd.stat;
				second_response(2, &d, 1, was ? STOP_TICKS : PAUSE_TICKS_IDLE);
			}
		break;

		case 0x09: {	// Pause
			if (!param_check(0, 0)) break;
			INT32 active = cd.drive != DRIVE_IDLE;
			respond_stat(3);
			drive_stop_activity();
			UINT8 d = cd.stat;
			second_response(2, &d, 1, !active ? PAUSE_TICKS_IDLE : (cd.mode & MODE_SPEED) ? PAUSE_TICKS_2X : PAUSE_TICKS_1X);
		}
		break;

		case 0x0a:	// Init
			if (!param_check(0, 0)) break;
			drive_stop_activity();
			cd.mode = 0x20;
			cd.muted = 0;
			cd.stat |= ST_MOTOR;
			respond_stat(3);
			{ UINT8 d = cd.stat; second_response(2, &d, 1, INIT_TICKS); }
		break;

		case 0x0b:	// Mute
			if (!param_check(0, 0)) break;
			cd.muted = 1;
			respond_stat(3);
		break;

		case 0x0c:	// Demute
			if (!param_check(0, 0)) break;
			cd.muted = 0;
			respond_stat(3);
		break;

		case 0x0d:	// Setfilter
			if (!param_check(2, 2)) break;
			cd.filter_file = p[0];
			cd.filter_channel = p[1];
			respond_stat(3);
		break;

		case 0x0e:	// Setmode
			if (!param_check(1, 1)) break;
			cd.mode = p[0];
			respond_stat(3);
		break;

		case 0x0f: {	// Getparam
			if (!param_check(0, 0)) break;
			UINT8 d[5] = { cd.stat, cd.mode, 0x00, cd.filter_file, cd.filter_channel };
			respond(3, d, 5);
		}
		break;

		case 0x10:	// GetlocL
			if (!param_check(0, 0)) break;
			if (!cd.header_valid) {
				respond_error(0x80);
				break;
			}
			respond(3, cd.last_header, 8);
		break;

		case 0x11: {	// GetlocP
			if (!param_check(0, 0)) break;
			INT32 lba = cd.lba > 0 ? cd.lba - 1 : 0;
			// a damaged position is ignored: the last good one stays
			while (lba > 0 && is_bad_q(lba)) lba--;
			INT32 t = track_of(lba);
			INT32 rel = lba - nTrackStart[t - 1];
			UINT8 d[8];
			d[0] = tobcd(t);
			d[1] = (rel < 0) ? 0x00 : 0x01;
			if (rel < 0) rel = -rel;
			d[2] = tobcd((rel / 4500) % 100);
			d[3] = tobcd((rel / 75) % 60);
			d[4] = tobcd(rel % 75);
			lba_to_msf(lba, &d[5], &d[6], &d[7]);
			respond(3, d, 8);
		}
		break;

		case 0x12:	// SetSession
			if (!param_check(1, 1)) break;
			if (!need_disc()) break;
			respond_stat(3);
			if (p[0] == 1) {
				UINT8 d = cd.stat;
				second_response(2, &d, 1, GETID_TICKS);
			} else {
				UINT8 d[2] = { (UINT8)(cd.stat | ST_ERROR), 0x40 };
				second_response(5, d, 2, GETID_TICKS);
			}
		break;

		case 0x13: {	// GetTN
			if (!param_check(0, 0)) break;
			if (!need_disc()) break;
			UINT8 d[3] = { cd.stat, tobcd(1), tobcd(nTrackCount) };
			respond(3, d, 3);
		}
		break;

		case 0x14: {	// GetTD
			if (!param_check(1, 1)) break;
			if (!need_disc()) break;
			INT32 t = frombcd(p[0]);
			if (t > nTrackCount) {
				respond_error(0x10);
				break;
			}
			INT32 lba = (t == 0) ? nTrackStart[nTrackCount] : nTrackStart[t - 1];
			UINT8 m, s, f;
			lba_to_msf(lba, &m, &s, &f);
			UINT8 d[3] = { cd.stat, m, s };
			respond(3, d, 3);
		}
		break;

		case 0x15:	// SeekL
		case 0x16:	// SeekP
			if (!param_check(0, 0)) break;
			if (!need_disc()) break;
			respond_stat(3);
			drive_stop_activity();
			start_seek(cd.setloc_pending ? cd.setloc_lba : cd.lba, AFTER_SEEKL);
		break;

		case 0x19:	// Test
			if (cd.cmd_param_count < 1) {
				respond_error(0x20);
				break;
			}
			switch (p[0]) {
				case 0x04:	// start SCEx reading
					respond_stat(3);
				break;

				case 0x05: {	// stop SCEx reading: counts of SCEx strings seen
					UINT8 d[2] = { 0x00, 0x00 };
					respond(3, d, 2);
				}
				break;

				case 0x20: {	// version: 1994/09/19, controller C0 (as an early SCPH-100x)
					UINT8 d[4] = { 0x94, 0x09, 0x19, 0xc0 };
					respond(3, d, 4);
				}
				break;

				case 0x22: {	// region
					const char *r = (nRegionChar == 'E') ? "for Europe" : (nRegionChar == 'I') ? "for Japan" : "for U/C";
					respond(3, (const UINT8 *)r, strlen(r));
				}
				break;

				default:
					respond_error(0x10);
				break;
			}
		break;

		case 0x1a:	// GetID
			if (!param_check(0, 0)) break;
			if (cd.tray_open) {
				UINT8 d[2] = { (UINT8)(cd.stat | ST_ERROR), 0x08 };
				respond(5, d, 2);
				break;
			}
			respond_stat(3);
			if (!bDiscPresent) {
				UINT8 d[8] = { 0x08, 0x40, 0, 0, 0, 0, 0, 0 };
				second_response(5, d, 8, GETID_TICKS);
			} else if (nTrackAudio[0]) {
				UINT8 d[8] = { (UINT8)(cd.stat | ST_IDERROR), 0x90, 0, 0, 0, 0, 0, 0 };
				second_response(5, d, 8, GETID_TICKS);
			} else {
				// licensed PlayStation disc, of the console's own region
				UINT8 d[8] = { cd.stat, 0x00, 0x20, 0x00, 'S', 'C', 'E', (UINT8)nRegionChar };
				second_response(2, d, 8, GETID_TICKS);
			}
		break;

		case 0x1c:	// Reset
			drive_stop_activity();
			cd.mode = 0;
			cd.muted = 0;
			respond_stat(3);
		break;

		case 0x1e:	// ReadTOC
			if (!param_check(0, 0)) break;
			if (!need_disc()) break;
			respond_stat(3);
			{ UINT8 d = cd.stat; second_response(2, &d, 1, READTOC_TICKS); }
		break;

		default:
			bprintf(0, _T("PSX CD: unknown command %02x\n"), c);
			respond_error(0x40);
		break;
	}
}

// ---------------------------------------------------------------------------
// events

static void schedule()
{
	UINT64 t = NEVER;
	if (cd.t_cmd < t) t = cd.t_cmd;
	if (cd.t_second < t) t = cd.t_second;
	if (cd.t_drive < t) t = cd.t_drive;
	if (cd.t_queue < t) t = cd.t_queue;

	if (t == NEVER) {
		PsxScheduleDeviceEvent(-1);
	} else {
		UINT64 n = now();
		PsxScheduleDeviceEvent((t > n) ? (INT64)(t - n) : 0);
	}
}

static void queue_check()
{
	// the next queued response, once the last one is acknowledged
	if (cd.int_flag == 0 && cd.queue_count && cd.t_queue == NEVER) {
		cd.t_queue = now() + NEXT_INT_TICKS;
	}
}

static void cd_event()
{
	for (INT32 loops = 0; loops < 8; loops++) {
		UINT64 n = now();
		INT32 done = 1;

		if (cd.t_cmd <= n) {
			cd.t_cmd = NEVER;
			execute_command();
			done = 0;
		}
		if (cd.t_second <= n) {
			cd.t_second = NEVER;
			if (cd.second_pending) {
				cd.second_pending = 0;
				// the stat in a second response is the one at that time (for stat-only answers)
				if (cd.second.nLen == 1) cd.second.Data[0] = cd.stat;
				respond(cd.second.nInt, cd.second.Data, cd.second.nLen);
			}
			done = 0;
		}
		if (cd.t_drive <= n) {
			drive_event();
			done = 0;
		}
		if (cd.t_queue <= n) {
			cd.t_queue = NEVER;
			if (cd.int_flag == 0 && cd.queue_count) {
				cd_response r = cd.queue[0];
				memmove(cd.queue, cd.queue + 1, sizeof(cd_response) * (MAX_QUEUE - 1));
				cd.queue_count--;
				deliver(&r);
			}
			done = 0;
		}
		if (done) break;
	}

	queue_check();
	schedule();
}

// ---------------------------------------------------------------------------
// registers

static void fifo_load()
{
	// The last sector stays in the buffer, asking again gives it again. One Piece
	// Grand Battle! 2 asks for data when a seek ends (from the CD callback), with
	// no new sector, and waits in there until it gets some.
	if (cd.mode & MODE_SIZE) {
		memcpy(cd.fifo, cd.sector + 12, 0x924);
		cd.fifo_len = 0x924;
	} else {
		const INT32 offs = (cd.sector[15] == 2) ? 24 : 16;
		memcpy(cd.fifo, cd.sector + offs, 0x800);
		cd.fifo_len = 0x800;
	}
	cd.fifo_pos = 0;
	cd.sector_ready = (cd.sector_ready & 1) ? 0 : 2;
}

static UINT8 fifo_read()
{
	if (cd.fifo_pos >= cd.fifo_len) {
		// past the end: the last byte again (as the hardware's 8 byte overrun behaviour, roughly)
		return cd.fifo_len ? cd.fifo[cd.fifo_len - 1] : 0;
	}
	return cd.fifo[cd.fifo_pos++];
}

static UINT8 cd_read(INT32 reg)
{
	switch (reg) {
		case 0: {
			UINT8 st = cd.index;
			if (cd.param_count == 0) st |= 0x08;		// parameter FIFO empty
			if (cd.param_count < 16) st |= 0x10;		// parameter FIFO not full
			if (cd.resp_pos < cd.resp_len) st |= 0x20;	// response FIFO not empty
			if (cd.fifo_pos < cd.fifo_len) st |= 0x40;	// data FIFO not empty
			if (cd.busy) st |= 0x80;
			return st;
		}

		case 1: {
			UINT8 d = (cd.resp_pos < cd.resp_len) ? cd.resp[cd.resp_pos] : 0;
			cd.resp_pos++;
			if (cd.resp_pos >= 16) cd.resp_pos = 0;
			return d;
		}

		case 2:
			return fifo_read();

		case 3:
			if (cd.index & 1) return cd.int_flag | 0xe0;
			return cd.int_enable | 0xe0;
	}
	return 0;
}

static void apply_volume()
{
	cd.vol_ll = cd.pvol_ll;
	cd.vol_lr = cd.pvol_lr;
	cd.vol_rl = cd.pvol_rl;
	cd.vol_rr = cd.pvol_rr;
}

static void cd_write(INT32 reg, UINT8 data)
{
	if (reg == 0) {
		cd.index = data & 3;
		return;
	}

	switch ((reg << 2) | cd.index) {
		case (1 << 2) | 0:	// command
			cd.command = data;
			memcpy(cd.cmd_param, cd.param, 16);
			cd.cmd_param_count = cd.param_count;
			cd.param_count = 0;
			cd.busy = 1;
			cd.t_cmd = now() + ((data == 0x0a || data == 0x1c) ? ACK_TICKS_INIT : ACK_TICKS);
			schedule();
		break;

		case (1 << 2) | 1:	// sound map data out
		case (1 << 2) | 2:	// sound map coding info
		break;

		case (1 << 2) | 3:	cd.pvol_rr = data; break;
		case (2 << 2) | 0:
			if (cd.param_count < 16) cd.param[cd.param_count++] = data;
		break;
		case (2 << 2) | 1:
			cd.int_enable = data & 0x1f;
			irq_update();
		break;
		case (2 << 2) | 2:	cd.pvol_ll = data; break;
		case (2 << 2) | 3:	cd.pvol_rl = data; break;

		case (3 << 2) | 0:	// request
			if (data & 0x80) {
				// (what's left of an old sector doesn't keep a new one out)
				if (cd.fifo_pos >= cd.fifo_len || cd.sector_ready == 3) fifo_load();
			} else {
				cd.fifo_len = cd.fifo_pos = 0;
			}
		break;

		case (3 << 2) | 1:	// interrupt flags acknowledge
			cd.int_flag &= ~(data & 0x07);
			cd.int_flag &= ~(data & 0x18);
			if (data & 0x40) cd.param_count = 0;
			queue_check();
			schedule();
		break;

		case (3 << 2) | 2:	cd.pvol_lr = data; break;
		case (3 << 2) | 3:	// audio volume apply
			cd.adpcm_muted = data & 0x01;
			if (data & 0x20) apply_volume();
		break;
	}
}

// DMA channel 3: sector data to RAM
static void cd_dma_read(UINT32 *ram, UINT32 addr, INT32 words)
{
	UINT8 *mem = (UINT8 *)ram;
	const UINT32 mask = PsxGetRamSize() - 1;

	for (INT32 i = 0; i < words; i++) {
		UINT32 w = fifo_read();
		w |= fifo_read() << 8;
		w |= fifo_read() << 16;
		w |= (UINT32)fifo_read() << 24;
		UINT32 a = (addr + i * 4) & mask & ~3;
		mem[a + 0] = w; mem[a + 1] = w >> 8; mem[a + 2] = w >> 16; mem[a + 3] = w >> 24;
	}
}

// ---------------------------------------------------------------------------
// tray (disc changes from the frontend, between frames)

static void tray_set_open()
{
	drive_stop_activity();
	cd.tray_open = 1;
	cd.stat = (cd.stat & ~ST_MOTOR) | ST_SHELLOPEN;
	cd.sector_ready = 0;
	cd.header_valid = 0;
	bprintf(0, _T("PSX CD: shell opened\n"));
}

static void tray_set_closed()
{
	cd.tray_open = 0;
	read_toc();
	cd.lba = 0;
	cd.stat |= ST_MOTOR;		// ST_SHELLOPEN stays until the next Getstat
	bprintf(0, _T("PSX CD: shell closed, %d tracks\n"), nTrackCount);
}

void PsxCdromFrame()
{
	INT32 request = CDEmuIsTrayOpen();
	INT32 open = request && !cd.tray_request;

	cd.tray_request = request;

	if (cd.tray_changes != CDEmuGetDiscChanges()) {
		cd.tray_changes = CDEmuGetDiscChanges();
		open = 1;
	}

	if (open) {
		if (!cd.tray_open) tray_set_open();
		cd.tray_timer = TRAY_CLOSE_FRAMES;
		schedule();
		return;
	}

	if (cd.tray_open && !request && --cd.tray_timer <= 0) {
		tray_set_closed();
		schedule();
	}
}

// ---------------------------------------------------------------------------

void PsxCdromSetRegion(INT32 nRegion)
{
	nRegionChar = nRegion;
}

void PsxCdromReset()
{
	szBadQImage[0] = 0;		// (look for the .sbi file again)
	memset(&cd, 0, sizeof(cd));

	cd.t_cmd = cd.t_second = cd.t_drive = cd.t_queue = NEVER;
	cd.vol_ll = cd.vol_rr = cd.pvol_ll = cd.pvol_rr = 0x80;
	cd.stat = ST_MOTOR;
	cd.tray_changes = CDEmuGetDiscChanges();
	cd.tray_request = CDEmuIsTrayOpen();

	read_toc();
	if (cd.tray_request) {
		cd.tray_open = 1;
		cd.stat = ST_SHELLOPEN;
	}

	PsxScheduleDeviceEvent(-1);
}

void PsxCdromInit(INT32 nRegion)
{
	nRegionChar = nRegion;

	PsxSetCdromHandlers(cd_read, cd_write);
	PsxSetDeviceEventCallback(cd_event);
	PsxSetDmaReadCallback(3, cd_dma_read);
	PsxSpuSetCdAudioCallback(cd_audio);

	CDEmuSetTraySupported(1);

	PsxCdromReset();
}

void PsxCdromExit()
{
	CDEmuSetTraySupported(0);

	PsxSetCdromHandlers(NULL, NULL);
	PsxSetDeviceEventCallback(NULL);
	PsxSetDmaReadCallback(3, NULL);
	PsxSpuSetCdAudioCallback(NULL);
}

void PsxCdromScan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		ScanVar(&cd, sizeof(cd), "PSX CD-ROM");
	}

	if (nAction & ACB_WRITE) {
		// the frontend's disc is the one in the drive
		read_toc();
		cd.tray_changes = CDEmuGetDiscChanges();
		cd.tray_request = CDEmuIsTrayOpen();
	}
}
