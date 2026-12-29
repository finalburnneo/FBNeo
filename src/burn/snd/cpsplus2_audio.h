// license:BSD-3-Clause
// CPS+ 2.0 desktop session: finds the packs for a set, derives its launcher,
// checks the board family, admits the slots, drives cpsplus2::Host and
// cpsplus2::Device and renders the playing recording.
//
// Feed bus events in emulated order and call frame() once per video frame.
// Render up to each event before applying it. The host receives track ends
// and failed page reads on the next frame() or deliver() call.
//
// A host with its own file layer defines CPSPLUS2_NO_FOLDER_SOURCE before
// including this header and supplies a Source; it then needs no platform
// headers from here.
#pragma once

#include "cpsplus2.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#ifndef CPSPLUS2_NO_FOLDER_SOURCE
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif
#endif

namespace cpsplus2 {

// ------------------------------------------------------------- file access --
// Where a session finds its packs. Paths are UTF-8. A host with its own file
// layer (HBMAME's search paths) supplies its own Source; FolderSource reads
// one plain folder.
struct Source
{
	virtual ~Source() { }
	// Names of the regular files ending in .cpk (any case), sorted.
	virtual std::vector<std::string> names() = 0;
	// Opens one of them for reading, or returns nullptr.
	virtual std::unique_ptr<Blob> open(const std::string &name) = 0;
};

inline bool is_pack_name(const std::string &name)
{
	if (name.size() < 5) return false;
	std::string ext = name.substr(name.size() - 4);
	for (size_t i = 0; i < ext.size(); ++i) ext[i] = char(tolower(u8(ext[i])));
	return ext == ".cpk";
}

#ifndef CPSPLUS2_NO_FOLDER_SOURCE
#ifdef _WIN32
inline std::wstring widen(const std::string &s)
{
	int const n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
	std::wstring w(n > 1 ? size_t(n - 1) : 0, L'\0');
	if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
	return w;
}
inline std::string narrow(const wchar_t *w)
{
	int const n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
	std::string s(n > 1 ? size_t(n - 1) : 0, '\0');
	if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
	return s;
}
#endif

struct FileBlob : Blob
{
	FILE *file = nullptr;
	u64 length = 0;

	explicit FileBlob(const std::string &path)
	{
#ifdef _WIN32
		file = _wfopen(widen(path).c_str(), L"rb");
#else
		file = fopen(path.c_str(), "rb");
#endif
		if (file && !fseek(file, 0, SEEK_END)) {
			long const n = ftell(file);
			length = n < 0 ? 0 : u64(n);
		}
	}
	~FileBlob() override { if (file) fclose(file); }
	FileBlob(const FileBlob &) = delete;
	FileBlob &operator=(const FileBlob &) = delete;
	bool ok() const { return file != nullptr; }
	u64 size() const override { return length; }
	size_t read(u64 offset, u8 *dst, size_t len) override
	{
		if (!file || offset >= length || offset > u64(0x7fffffff) || fseek(file, long(offset), SEEK_SET)) return 0;
		return fread(dst, 1, len, file);
	}
};

struct FolderSource : Source
{
	std::string folder;
	explicit FolderSource(const std::string &f) : folder(f) { }

	std::string path(const std::string &name) const
	{
#ifdef _WIN32
		return folder + "\\" + name;
#else
		return folder + "/" + name;
#endif
	}

	std::vector<std::string> names() override
	{
		std::vector<std::string> out;
#ifdef _WIN32
		WIN32_FIND_DATAW found;
		HANDLE h = FindFirstFileW(widen(folder + "\\*").c_str(), &found);
		if (h == INVALID_HANDLE_VALUE) return out;
		do {
			std::string const name = narrow(found.cFileName);
			if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && is_pack_name(name)) out.push_back(name);
		} while (FindNextFileW(h, &found));
		FindClose(h);
#else
		DIR *d = opendir(folder.c_str());
		if (!d) return out;
		while (struct dirent *e = readdir(d)) {
			std::string const name = e->d_name;
			struct stat st;
			if (is_pack_name(name) && !stat(path(name).c_str(), &st) && S_ISREG(st.st_mode)) out.push_back(name);
		}
		closedir(d);
#endif
		std::sort(out.begin(), out.end());
		return out;
	}

	std::unique_ptr<Blob> open(const std::string &name) override
	{
		std::unique_ptr<FileBlob> f(new FileBlob(path(name)));
		if (!f->ok()) return std::unique_ptr<Blob>();
		return std::unique_ptr<Blob>(f.release());
	}
};
#endif // CPSPLUS2_NO_FOLDER_SOURCE

// Audio pages are 16 KiB from the pack's audio start. Each page is checked
// against its CRC32 the first time it is read (R1).
struct PageReader
{
	Blob *blob = nullptr;
	const Pack *pack = nullptr;
	struct Cached { s64 page = -1; u32 age = 0; std::vector<u8> bytes; };
	Cached cache[3];
	u32 clock = 0;

	void bind(Blob *b, const Pack *p)
	{
		blob = b;
		pack = p;
		for (int i = 0; i < 3; ++i) cache[i].page = -1;
	}

	const std::vector<u8> *page(s64 p)
	{
		if (!blob || !pack || p < 0 || u64(p) >= pack->page_crcs.size()) return nullptr;
		Cached *slot = &cache[0];
		for (int i = 0; i < 3; ++i) {
			if (cache[i].page == p) { cache[i].age = ++clock; return &cache[i].bytes; }
			if (cache[i].age < slot->age) slot = &cache[i];
		}
		u64 const from = pack->audio_start + u64(p) * PAGE;
		slot->page = -1;
		slot->bytes = blob->slice(from, std::min<u64>(from + PAGE, pack->file_size));
		if (slot->bytes.empty() || crc32(&slot->bytes[0], slot->bytes.size()) != pack->page_crcs[size_t(p)]) return nullptr;
		slot->page = p;
		slot->age = ++clock;
		return &slot->bytes;
	}

	// Copy len bytes at absolute file offset `at`. False on a read or CRC failure.
	bool read(u64 at, u8 *dst, size_t len)
	{
		while (len) {
			if (at < pack->audio_start) return false;
			s64 const p = s64((at - pack->audio_start) / PAGE);
			const std::vector<u8> *b = page(p);
			if (!b) return false;
			size_t const in = size_t(at - pack->audio_start - u64(p) * PAGE);
			if (in >= b->size()) return false;
			size_t const n = std::min(len, b->size() - in);
			memcpy(dst, &(*b)[in], n);
			at += n;
			dst += n;
			len -= n;
		}
		return true;
	}
};

// ------------------------------------------------------------------ voice --
// Plays one row: ADX (mono or stereo, 18 bytes per channel per 32 samples),
// finite or endless loops with the pack's crossfade tail after the loop end,
// both pack gains, linear rate conversion to the output rate.
struct Voice
{
	// Serialized state (plain integers only).
	struct State
	{
		u32 active, slot, offset, length, loop_start, loop_end, flags, gains;
		u32 pos, sample, wraps, blending, phase;
		s32 history[4], loop[4], tail[4];
		s32 previous[2], current[2];
	} s;
	u8 encoded[36], overlap[36];
	bool have_encoded = false, have_overlap = false;
	std::vector<s32> weights;   // crossfade window

	Voice() { memset(&s, 0, sizeof(s)); }

	void start(int slot, const Row &row, unsigned xfade_window)
	{
		memset(&s, 0, sizeof(s));
		s.active = 1;
		s.slot = u32(slot);
		s.offset = row.offset;
		s.length = row.length;
		s.loop_start = row.loop_start;
		s.loop_end = row.loop_end;
		s.flags = (row.rate & 3) | (row.stereo ? 4 : 0) | (row.xfade ? 8 : 0) | (row.loops << 4) | (xfade_window << 8);
		s.gains = row.track_gain | (row.row_gain << 8);
		have_encoded = have_overlap = false;
	}
	void stop() { s.active = 0; }

	unsigned rate_code() const { return s.flags & 3; }
	bool stereo() const { return (s.flags & 4) != 0; }
	unsigned window() const { return (s.flags & 8) ? s.flags >> 8 : 0; }
	unsigned loops() const { return s.flags >> 4 & 3; }
	unsigned unit() const { return stereo() ? 36 : 18; }

	const std::vector<s32> &blend_weights()
	{
		unsigned const n = window();
		if (weights.size() != n) {
			weights.resize(n);
			for (unsigned i = 0; i < n; ++i) weights[i] = s32(32768 * std::cos((i + 0.5) / n * 1.5707963267948966) + 0.5);
		}
		return weights;
	}

	static int decode(const u8 *b, u32 pos, s32 *h, const Rate &r)
	{
		int const nibble = (b[2 + pos / 2] >> ((pos & 1) ? 0 : 4)) & 15;
		s64 const prediction = (s64(r.c1) * h[0] + s64(r.c2) * h[1]) >> 12;
		h[1] = h[0];
		h[0] = std::max<s64>(-32768, std::min<s64>(32767, prediction + s64((nibble ^ 8) - 8) * ((b[0] << 8) | b[1])));
		return h[0];
	}

	// Decode one source sample into current[]. 0 = ok, 1 = ended, 2 = read failure.
	int source(PageReader &reader)
	{
		const Rate &r = rate_of(rate_code());
		u32 const n = window();
		u32 const u = unit();
		if (s.pos >= s.length) return 1;
		if (!s.sample || !have_encoded) {
			if (!reader.read(u64(s.offset) + s.pos, encoded, u)) return 2;
			have_encoded = true;
			if (s.blending) {
				if (!reader.read(u64(s.offset) + s.loop_end + (n - s.blending) / 32 * 36, overlap, 36)) return 2;
				have_overlap = true;
			}
			if (s.pos == s.loop_start && !s.sample && s.loop_end) memcpy(s.loop, s.history, sizeof(s.loop));
		}
		const std::vector<s32> &w = blend_weights();
		for (unsigned ch = 0; ch < 2; ++ch) {
			int pcm;
			if (stereo() || ch == 0) pcm = decode(encoded + (stereo() ? ch * 18 : 0), s.sample, s.history + ch * 2, r);
			else pcm = s.current[0];
			if (s.blending && have_overlap && stereo()) {
				int const end = decode(overlap + ch * 18, s.sample, s.tail + ch * 2, r);
				pcm = int(std::max<s64>(-32768, std::min<s64>(32767,
					(s64(end) * w[n - s.blending] + s64(pcm) * w[s.blending - 1] + 16384) >> 15)));
			}
			s.previous[ch] = s.current[ch];
			s.current[ch] = pcm;
		}
		if (s.blending) --s.blending;
		if (++s.sample == 32) {
			s.sample = 0;
			have_encoded = false;
			s.pos += u;
			if (s.loop_end && s.pos == s.loop_end && (!loops() || s.wraps < loops())) {
				if (loops()) ++s.wraps;
				s.blending = n;
				memcpy(s.tail, s.history, sizeof(s.tail));
				s.pos = s.loop_start;
				memcpy(s.history, s.loop, sizeof(s.history));
			}
		}
		return 0;
	}

	// One output frame at out_rate. 0 = ok, 1 = ended, 2 = read failure.
	int next(PageReader &reader, u32 out_rate, s32 out[2])
	{
		u32 const hz = rate_of(rate_code()).hz;
		s.phase += hz;
		while (s.phase >= out_rate) {
			s.phase -= out_rate;
			int const e = source(reader);
			if (e) return e;
		}
		for (unsigned ch = 0; ch < 2; ++ch)
			out[ch] = hz == out_rate ? s.current[ch]
				: s32((s64(s.previous[ch]) * (out_rate - s.phase) + s64(s.current[ch]) * s.phase) / out_rate);
		return 0;
	}

	// Q14 product of the track and row gains; 0x7f x 0x7f is unity.
	s32 gain_q14() const { return s32((s.gains & 0xff) * (s.gains >> 8 & 0xff) * 16384 / 16129); }
};

// ---------------------------------------------------------------- session --
struct Choice { int key; u16 recording; std::string title, file; };

class Session
{
public:
	Launcher launcher;
	bool derived = false;                   // a launcher for this set and board
	std::vector<Choice> choices;            // admitted selectable slots
	std::map<int, std::string> rejected;    // slot -> rule
	std::map<std::string, std::string> rejected_files;
	std::map<int, std::string> slot_files;  // slot -> file name
	Host host;
	Device device;
	unsigned pack_volume_step = 0;          // V1: 0 100%, 1 125%, 2 150%, 3 75%

	Session() { host.init(launcher, std::map<int, Admitted>()); device.init(host); }
	Session(const Session &) = delete;
	Session &operator=(const Session &) = delete;

	// Finds the packs for `set` on a `board` (CPS1, CPS15 or CPS2) and
	// admits them. Returns whether a launcher was derived for this set and
	// board, even when no slot was admitted: the device (has_device) then
	// reports no media (D11). rejected and rejected_files say why.
	bool open(Source &source, const std::string &set, int board, u32 rate = 48000)
	{
		close();
		out_rate = rate ? rate : 48000;
		std::map<std::string, std::vector<u8> > headers;
		std::vector<std::string> const names = source.names();
		for (size_t i = 0; i < names.size(); ++i) {
			std::unique_ptr<Blob> f = source.open(names[i]);
			if (f) headers[names[i]] = f->slice(0, HEADER_SIZE);
		}
		derived = derive_launcher(set, headers, launcher, slot_files, rejected_files);
		if (derived && check_board(launcher, board)) {
			for (std::map<int, std::string>::iterator s = slot_files.begin(); s != slot_files.end(); ++s)
				rejected_files[s->second] = "B6";
			derived = false;
			slot_files.clear();
		}
		if (!derived) {
			launcher = Launcher();
			host.init(launcher, std::map<int, Admitted>());
			device.init(host);
			return false;
		}
		std::map<int, Blob *> files;
		for (std::map<int, std::string>::iterator s = slot_files.begin(); s != slot_files.end(); ++s) {
			std::unique_ptr<Blob> b = source.open(s->second);
			if (!b) continue;
			files[s->first] = b.get();
			blobs[s->first] = std::move(b);
		}
		std::map<int, Admitted> good;
		admit_all(launcher, files, set, good, rejected);
		// Bind states once at open. The last four descriptor bytes are its
		// checksum. Desktop-only entries also need their keys and identities.
		u8 desc[DESC_SIZE];
		launcher.pack(desc);
		state_id = crc32(desc, DESC_SIZE - 4);
		for (std::map<int, Admitted>::iterator g = good.begin(); g != good.end(); ++g) {
			Choice c = { g->first, u16(g->second.pack.recording), g->second.pack.title, slot_files[g->first] };
			choices.push_back(c);
			// The locator covers the index (including audio page checksums).
			// The directory covers set bindings and command rules.
			const u8 *h = headers.at(c.file).data();
			u8 slot[9] = { u8(c.key) };
			put32(slot + 1, le32(h + LOC + 56));
			put32(slot + 5, le32(h + CPMD_AT + 8));
			state_id = crc32(slot, sizeof(slot), state_id);
		}
		host.init(launcher, good);
		host.clock_ends = false;
		host.readable = [this](int slot, const Row &row) { return first_page_ok(slot, row); };
		device.init(host);
		return true;
	}

#ifndef CPSPLUS2_NO_FOLDER_SOURCE
	bool open(const std::string &folder, const std::string &set, int board, u32 rate = 48000)
	{
		FolderSource source(folder);
		return open(source, set, board, rate);
	}
#endif

	void close()
	{
		voice.stop();
		blobs.clear();
		choices.clear();
		rejected.clear();
		rejected_files.clear();
		slot_files.clear();
		derived = false;
		state_id = 0;
		generation = ~0u;
		ended = 0;
	}

	// X18: a machine reset. The host and the device start again, failed
	// slots return and media lost clears; the selection stays.
	void reset()
	{
		device.reset();
		voice.stop();
		generation = host.generation;
		ended = 0;
	}

	bool automatic() const { return launcher.automatic(); }
	// D11: the game sees the device whenever the launcher has a namespace.
	bool has_device() const { return derived && launcher.ns != 0 && (on("D11") || !host.slots.empty()); }
	int selected() const { return host.selected; }
	// The key a menu shows as selected (a host selection not yet applied counts).
	int shown_key() const { return device.shown(); }

	// Host OSD selection (key 0 = Original). Applied at the next frame (D8: the host wins).
	void select(int key) { device.host_select(key); }

	// Once per emulated video frame.
	void frame()
	{
		deliver();
		device.frame();
	}

	// Hands the host what the last render() found: the recording's end
	// (unless the host has started or stopped one since) or a failed page.
	void deliver()
	{
		if (!ended) return;
		int const e = ended, slot = ended_slot;
		ended = 0;
		if (e == 2) host.page_fail(slot);
		else if (host.generation == ended_generation) host.recording_ended();
		follow();
	}

	// Mix the recording into `out` (interleaved stereo, `frames` frames),
	// saturating to signed 16-bit. Returns false when nothing was added.
	bool render(s16 *out, int frames)
	{
		follow();
		if (!voice.s.active || host.paused || host.held) return false;
		s32 const gain = voice.gain_q14();
		s32 const target = host.target();
		for (int i = 0; i < frames; ++i) {
			s32 pcm[2];
			int const e = voice.next(reader, out_rate, pcm);
			if (e) {
				ended = e;
				ended_slot = int(voice.s.slot);
				ended_generation = host.generation;
				voice.stop();
				return true;
			}
			level = glide(level, target);   // F2
			for (int ch = 0; ch < 2; ++ch) {
				s64 v = (s64(pcm[ch]) * gain) >> 14;
				v = (v * level) >> 15;
				v = pack_volume(s32(std::max<s64>(-32768, std::min<s64>(32767, v))), pack_volume_step);
				s32 const mixed = out[2 * i + ch] + s32(v);
				out[2 * i + ch] = s16(std::max(-32768, std::min(32767, mixed)));
			}
		}
		return true;
	}

	// Save-state blob: fixed size, plain bytes. Covers the host, the device
	// and the voice; selections persist separately.
	enum { STATE_SIZE = 1024 };
	void save(u8 *out) const;
	void load(const u8 *in);

private:
	std::map<int, std::unique_ptr<Blob> > blobs;
	PageReader reader;
	Voice voice;
	u32 state_id = 0;
	u32 out_rate = 48000;
	u32 generation = ~0u;
	s32 level = 32768;
	int ended = 0, ended_slot = 0;      // 1 end, 2 failed page: delivered at the next frame
	u32 ended_generation = 0;

	// Whether a loaded state is one save() could have written: what the
	// player indexes, divides or shifts by is within its bounds.
	bool state_ok() const
	{
		Host const &h = host;
		if (h.level < 0 || h.level > UNITY || level < 0 || level > 32768) return false;
		if (h.fading && !(h.fade.total > 0 && h.fade.total <= 0x7fffffff && h.fade.left > 0 && h.fade.left <= h.fade.total
				&& h.fade.start >= 0 && h.fade.start <= UNITY && h.fade.target >= 0 && h.fade.target <= UNITY)) return false;
		if (h.pending != Host::NONE && !((h.pending == Host::PEND_REPLAY || h.pending == Host::PEND_STOP) && h.pending_cue
				&& (h.pending == Host::PEND_REPLAY || h.slots.count(h.pending_slot)))) return false;
		if (device.phase < 0 || device.phase > 4 || ended < 0 || ended > 2) return false;
		if (!voice.s.active) return true;
		if (!h.is_playing || int(voice.s.slot) != h.playing.slot) return false;
		// The row's own fields must be the pack's.
		Voice fresh;
		fresh.start(h.playing.slot, h.playing.row, h.slots.find(h.playing.slot)->second.pack.xfade);
		Voice::State const &a = voice.s, &b = fresh.s;
		if (a.active != 1 || a.offset != b.offset || a.length != b.length || a.loop_start != b.loop_start || a.loop_end != b.loop_end
			|| a.flags != b.flags || a.gains != b.gains) return false;
		if (a.pos > a.length || a.pos % voice.unit() || a.sample >= 32 || a.wraps > 3 || a.blending > voice.window() || a.phase >= out_rate) return false;
		for (int i = 0; i < 4; ++i)
			for (s32 v : { a.history[i], a.loop[i], a.tail[i], i < 2 ? a.previous[i] : a.current[i - 2] })
				if (v < -32768 || v > 32767) return false;
		return true;
	}

	bool first_page_ok(int slot, const Row &row)
	{
		std::map<int, std::unique_ptr<Blob> >::iterator b = blobs.find(slot);
		if (b == blobs.end()) return false;
		PageReader probe;
		probe.bind(b->second.get(), &host.slots[slot].pack);
		u8 first[36];
		return probe.read(row.offset, first, std::min<u32>(36, row.length));
	}

	// Start or stop the voice when the host started or stopped a recording.
	void follow()
	{
		if (generation == host.generation) return;
		generation = host.generation;
		if (!host.is_playing) {
			voice.stop();
			return;
		}
		int const slot = host.playing.slot;
		reader.bind(blobs[slot].get(), &host.slots[slot].pack);
		voice.start(slot, host.playing.row, host.slots[slot].pack.xfade);
		level = host.target();   // F2: a start sets the level
	}
};

// ------------------------------------------------------------- save state --
namespace detail {
struct Writer
{
	u8 *p; size_t n;
	void b(u8 v) { if (n < Session::STATE_SIZE) p[n] = v; ++n; }
	void w(u32 v) { b(u8(v)); b(u8(v >> 8)); b(u8(v >> 16)); b(u8(v >> 24)); }
	void q(u64 v) { w(u32(v)); w(u32(v >> 32)); }
};
struct Reader
{
	const u8 *p; size_t n;
	u8 b() { return n < Session::STATE_SIZE ? p[n++] : (++n, u8(0)); }
	u32 w() { u32 v = b(); v |= u32(b()) << 8; v |= u32(b()) << 16; v |= u32(b()) << 24; return v; }
	u64 q() { u64 v = w(); return v | (u64(w()) << 32); }
};
}

inline void Session::save(u8 *out) const
{
	memset(out, 0, STATE_SIZE);
	detail::Writer o = { out, 0 };
	Host const &h = host;
	o.w(0x32535043);  // "CPS2" + version
	o.w(2);
	o.w(state_id);
	o.w(u32(h.selected)); o.w(u32(h.applied));
	u32 failed = 0;
	for (std::set<int>::const_iterator f = h.failed.begin(); f != h.failed.end(); ++f) failed |= 1u << *f;
	o.w(failed);
	o.b(h.paused); o.b(h.held);
	for (int i = 0; i < 32; ++i) o.b(h.shadow[i]);
	o.b(u8(h.record.size()));
	for (size_t i = 0; i < 32; ++i) { o.b(i < h.record.size() ? h.record[i].first : 0); o.b(i < h.record.size() ? h.record[i].second : 0); }
	o.b(h.latch); o.b(h.presenting); o.b(h.present_value); o.w(u32(h.present_frames)); o.b(h.has_blocked); o.b(h.blocked_value);
	auto cue = [&](const CuePtr &c) {
		o.b(c ? 1 : 0);
		o.w(c ? c->command : 0); o.b(c && c->blocked); o.b(c && c->live);
		o.b(u8(c ? c->record.size() : 0));
		for (size_t i = 0; i < 32; ++i) {
			bool const has = c && i < c->record.size();
			o.b(has ? c->record[i].first : 0); o.b(has ? c->record[i].second : 0);
		}
	};
	cue(h.cue);
	o.b(h.pending && h.pending_cue == h.cue);   // the pending injection shares the current cue
	cue(h.pending_cue);
	o.b(u8(h.pending)); o.w(h.pending_stop); o.w(u32(h.pending_slot)); o.b(h.resume_due);
	o.b(h.is_playing); o.w(u32(h.playing.slot)); o.w(h.playing.command); o.w(h.playing.frames); o.w(h.playing.total);
	o.w(u32(h.level)); o.b(h.fading);
	o.w(u32(h.fade.verb)); o.q(u64(h.fade.target)); o.q(u64(h.fade.left)); o.q(u64(h.fade.start)); o.q(u64(h.fade.total));
	o.w(h.frame_no);
	// device
	Device const &d = device;
	o.b(d.armed); o.b(d.online); o.w(u32(d.phase)); o.w(d.ram); o.w(d.seq); o.b(d.failed_select); o.b(d.lost);
	o.b(d.has_request); o.w(d.request_key); o.b(d.request_host); o.w(d.query_cue); o.w(d.result);
	o.b(d.has_published); o.w(d.published.caps); o.w(d.published.avail); o.w(d.published.active);
	o.w(d.published.pending); o.w(d.published.status);
	// voice and mixer
	u32 words[sizeof(voice.s) / sizeof(u32)] = {};
	bool const synced = generation == h.generation;
	if (synced && voice.s.active) memcpy(words, &voice.s, sizeof(voice.s));
	for (u32 word : words) o.w(word);
	o.w(u32(level)); o.w(synced);
	o.b(u8(ended)); o.b(u8(ended_slot)); o.w(ended_generation == h.generation);
}

inline void Session::load(const u8 *in)
{
	detail::Reader r = { in, 0 };
	Host &h = host;
	if (r.w() != 0x32535043 || r.w() != 2 || r.w() != state_id) {
		// A state from another launcher: keep the selection, restart cleanly.
		reset();
		return;
	}
	h.selected = int(r.w()); h.applied = int(r.w());
	u32 const failed = r.w();
	h.failed.clear();
	for (int i = 0; i < 32; ++i) if (failed >> i & 1) h.failed.insert(i);
	h.paused = r.b() != 0; h.held = r.b() != 0;
	for (int i = 0; i < 32; ++i) h.shadow[i] = r.b();
	size_t const nrec = r.b();
	h.record.clear();
	for (size_t i = 0; i < 32; ++i) { u8 const a = r.b(), b = r.b(); if (i < nrec) h.record.push_back(std::make_pair(a, b)); }
	h.latch = r.b(); h.presenting = r.b() != 0; h.present_value = r.b(); h.present_frames = int(r.w());
	h.has_blocked = r.b() != 0; h.blocked_value = r.b();
	auto cue = [&]() {
		bool const has = r.b() != 0;
		u32 const command = r.w();
		bool const blocked = r.b() != 0, live = r.b() != 0;
		size_t const n = r.b();
		std::vector<std::pair<u8, u8> > rec;
		for (size_t i = 0; i < 32; ++i) { u8 const a = r.b(), b = r.b(); if (i < n) rec.push_back(std::make_pair(a, b)); }
		if (!has) return CuePtr();
		CuePtr c = std::make_shared<Cue>(command, rec, blocked);
		c->live = live;
		return c;
	};
	h.cue = cue();
	bool const shared = r.b() != 0;
	h.pending_cue = cue();
	if (shared) h.pending_cue = h.cue;
	h.pending = r.b(); h.pending_stop = u16(r.w()); h.pending_slot = int(r.w()); h.resume_due = r.b() != 0;
	h.is_playing = r.b() != 0; h.playing.slot = int(r.w()); h.playing.command = r.w(); h.playing.frames = r.w(); h.playing.total = r.w();
	if (h.is_playing && h.slots.count(h.playing.slot)) h.playing.row = h.row(h.playing.slot, h.playing.command);
	else h.is_playing = false;
	if (!h.playing.row.plays()) h.is_playing = false;
	h.level = int(r.w()); h.fading = r.b() != 0;
	h.fade.verb = int(r.w()); h.fade.target = s64(r.q()); h.fade.left = s64(r.q()); h.fade.start = s64(r.q()); h.fade.total = s64(r.q());
	h.frame_no = r.w();
	Device &d = device;
	d.armed = r.b() != 0; d.online = r.b() != 0; d.phase = int(r.w()); d.ram = u16(r.w()); d.seq = u16(r.w());
	d.failed_select = r.b() != 0; d.lost = r.b() != 0;
	d.has_request = r.b() != 0; d.request_key = u16(r.w()); d.request_host = r.b() != 0; d.query_cue = u16(r.w()); d.result = u16(r.w());
	d.has_published = r.b() != 0; d.published.caps = u16(r.w()); d.published.avail = r.w(); d.published.active = u16(r.w());
	d.published.pending = u16(r.w()); d.published.status = u16(r.w());
	u32 words[sizeof(voice.s) / sizeof(u32)];
	for (u32 &word : words) word = r.w();
	memcpy(&voice.s, words, sizeof(voice.s));
	level = s32(r.w());
	// A command may have arrived since the last render. Let follow()
	// start that voice on the next callback, just as without a reload.
	generation = r.w() ? h.generation : h.generation - 1;
	ended = r.b(); ended_slot = r.b();
	ended_generation = r.w() ? h.generation : h.generation + 1;
	voice.have_encoded = voice.have_overlap = false;
	// A damaged state restarts cleanly, like one from another launcher.
	if (!state_ok()) {
		reset();
		return;
	}
	if (voice.s.active && h.is_playing && h.slots.count(int(voice.s.slot)) && blobs.count(int(voice.s.slot))) {
		reader.bind(blobs[int(voice.s.slot)].get(), &h.slots[int(voice.s.slot)].pack);
		// A partly decoded frame needs its bytes again.
		if (voice.s.sample) {
			u32 const u = voice.unit();
			voice.have_encoded = reader.read(u64(voice.s.offset) + voice.s.pos, voice.encoded, u);
			if (voice.s.blending)
				voice.have_overlap = reader.read(u64(voice.s.offset) + voice.s.loop_end
					+ (voice.window() - voice.s.blending) / 32 * 36, voice.overlap, 36);
		}
	} else voice.stop();
}

} // namespace cpsplus2
