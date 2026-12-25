// license:BSD-3-Clause
// CPS+ 2.0 contract for desktop hosts: launcher descriptor, pack admission,
// playback and the Audio 1.x device.
//
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace cpsplus2 {

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

// ------------------------------------------------------------------ rules --
// Mutation tests can disable individual checks. Host builds enforce every rule.
#ifdef CPSPLUS2_MUTATION
inline std::set<std::string> &disabled_rules() { static std::set<std::string> s; return s; }
inline bool on(const char *rule) { return !disabled_rules().count(rule); }
#else
inline bool on(const char *) { return true; }
#endif

// A failed check names its rule. "!" stops parsing a malformed input even in a mutation test.
#define CPSPLUS2_NEED(cond, rule) do { if (!(cond) && ::cpsplus2::on(rule)) return rule; } while (0)
#define CPSPLUS2_SAFE(cond) do { if (!(cond)) return "!"; } while (0)
#define CPSPLUS2_TRY(expr) do { const char *e_ = (expr); if (e_) return e_; } while (0)

// ---------------------------------------------------------------- helpers --
inline u16 le16(const u8 *p) { return u16(p[0] | (p[1] << 8)); }
inline u32 le32(const u8 *p) { return u32(le16(p)) | (u32(le16(p + 2)) << 16); }
inline u64 le64(const u8 *p) { return u64(le32(p)) | (u64(le32(p + 4)) << 32); }
inline void put16(u8 *p, u16 v) { p[0] = u8(v); p[1] = u8(v >> 8); }
inline void put32(u8 *p, u32 v) { put16(p, u16(v)); put16(p + 2, u16(v >> 16)); }
inline s64 floordiv(s64 a, s64 b) { s64 q = a / b; return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q; }

inline u32 crc32(const u8 *p, size_t n, u32 crc = 0)
{
	static u32 table[256];
	static bool ready = false;
	if (!ready) {
		for (u32 i = 0; i < 256; ++i) {
			u32 c = i;
			for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320U ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
		ready = true;
	}
	crc = ~crc;
	for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xff] ^ (crc >> 8);
	return ~crc;
}

inline bool all_zero(const u8 *p, size_t from, size_t to)
{
	for (size_t i = from; i < to; ++i) if (p[i]) return false;
	return true;
}

// [a-z0-9_]{1,16}, NUL padding stripped from the right, no embedded NUL.
inline bool set_name_ok(const u8 *p, size_t n, std::string *out)
{
	size_t len = n;
	while (len && !p[len - 1]) --len;
	if (!len || len > 16) return false;
	for (size_t i = 0; i < len; ++i) {
		u8 c = p[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
	}
	if (out) out->assign(reinterpret_cast<const char *>(p), len);
	return true;
}

// --------------------------------------------------------------- families --
enum { CPS1 = 1, CPS15 = 2, CPS2 = 3 };
inline u32 default_mailbox(int family) { return family == CPS1 ? 0x800180 : family == CPS15 ? 0xF18000 : 0x618000; }
inline u32 mailbox_lo(int family) { return default_mailbox(family); }
inline u32 mailbox_hi(int family) { return family == CPS1 ? 0x800180 : family == CPS15 ? 0xF19FE0 : 0x619FE0; }
inline bool family_ok(int f) { return f == CPS1 || f == CPS15 || f == CPS2; }
enum { MAX_SLOTS = 6 };

// ------------------------------------------------------ launcher descriptor --
enum { DESC_SIZE = 64, DESC_VERSION = 0x20, FLAG_AUTOMATIC = 1, FLAG_DEVICE = 2 };

struct Launcher
{
	int family = CPS2;
	std::string set_name;
	std::vector<u16> slots;          // recording IDs, up to six; 0 = empty slot
	std::vector<bool> companions;    // per slot
	u16 ns = 0;                      // PROFILE value, 0 = no device
	u32 mailbox = 0;                 // 0 = family default
	u32 image_size = 0, image_crc = 0;
	// Desktop only: a launcher derived for namespace 0, its slots in catalog
	// order (up to ORDERED_SLOTS). Never packed for MiSTer.
	bool ordered = false;
	// Desktop only: host-menu entries after the device slots (namespace-0
	// files of a set that has device files). The device never offers them,
	// and the descriptor leaves them out.
	size_t extras = 0;

	size_t device_slots() const { return slots.size() - extras; }
	bool automatic() const
	{
		size_t const n = device_slots();
		if (!n) return false;
		for (size_t i = 0; i < n; ++i) if (i >= companions.size() || !companions[i]) return false;
		return true;
	}
	u32 effective_mailbox() const { return mailbox ? mailbox : default_mailbox(family); }

	void pack(u8 out[DESC_SIZE]) const
	{
		memset(out, 0, DESC_SIZE);
		memcpy(out, "CPSM", 4);
		size_t n = device_slots();
		bool all = n > 0;
		for (size_t i = 0; i < n; ++i) if (i >= companions.size() || !companions[i]) all = false;
		out[4] = DESC_VERSION;
		out[5] = u8(family);
		out[6] = u8(n);
		out[7] = u8((all ? FLAG_AUTOMATIC : 0) | (ns ? FLAG_DEVICE : 0));
		for (size_t i = 0; i < n && i < MAX_SLOTS; ++i) {
			put16(out + 8 + 2 * i, slots[i]);
			out[0x14 + i] = (i < companions.size() && companions[i]) ? 1 : 0;
		}
		put16(out + 0x1a, ns);
		put32(out + 0x1c, mailbox);
		put32(out + 0x20, image_size);
		put32(out + 0x24, image_crc);
		memcpy(out + 0x28, set_name.data(), std::min<size_t>(16, set_name.size()));
		put32(out + 0x3c, crc32(out, 0x3c));
	}
};

// Returns nullptr (accepted) or the first failing rule. image enables L11 (MiSTer).
inline const char *parse_launcher(const u8 *raw, size_t len, Launcher &out, const u8 *image = nullptr, size_t image_len = 0)
{
	CPSPLUS2_NEED(len == DESC_SIZE && !memcmp(raw, "CPSM", 4) && raw[4] == DESC_VERSION, "L1");
	CPSPLUS2_SAFE(len == DESC_SIZE);
	CPSPLUS2_NEED(crc32(raw, 0x3c) == le32(raw + 0x3c), "L2");
	int const family = raw[5];
	unsigned const n = raw[6], flags = raw[7];
	u16 ids[6];
	u8 sflags[6];
	for (int i = 0; i < 6; ++i) { ids[i] = le16(raw + 8 + 2 * i); sflags[i] = raw[0x14 + i]; }
	u16 const ns = le16(raw + 0x1a);
	u32 const mailbox = le32(raw + 0x1c), size = le32(raw + 0x20), crc = le32(raw + 0x24);
	CPSPLUS2_NEED(family_ok(family), "L3");
	unsigned const m = std::min(n, 6u);
	{
		std::set<u16> used;
		size_t count = 0;
		for (unsigned i = 0; i < m; ++i) if (ids[i]) { used.insert(ids[i]); ++count; }
		bool rest = false;
		for (unsigned i = m; i < 6; ++i) if (ids[i]) rest = true;
		CPSPLUS2_NEED(n <= MAX_SLOTS && (n == 0 || ids[n - 1]) && used.size() == count && !rest, "L4");
	}
	{
		bool ok = true;
		for (unsigned i = 0; i < m; ++i) if (!((sflags[i] == 0 || sflags[i] == 1) && (ids[i] || !sflags[i]))) ok = false;
		for (unsigned i = m; i < 6; ++i) if (sflags[i]) ok = false;
		CPSPLUS2_NEED(ok, "L5");
	}
	{
		bool all = m > 0, any = false;
		for (unsigned i = 0; i < m; ++i) { if (!sflags[i]) all = false; else any = true; }
		CPSPLUS2_NEED(bool(flags & FLAG_AUTOMATIC) == (n > 0 && all) && (!any || n == 1), "L6");
	}
	CPSPLUS2_NEED(!(flags & ~3u) && bool(flags & FLAG_DEVICE) == bool(ns), "L7");
	if (family_ok(family))
		CPSPLUS2_NEED(mailbox == 0 || (mailbox_lo(family) <= mailbox && mailbox <= mailbox_hi(family) && !(mailbox & 1)), "L8");
	std::string name;
	{
		// Only trailing NUL padding is allowed in a set name.
		CPSPLUS2_NEED(set_name_ok(raw + 0x28, 16, &name), "L9");
	}
	CPSPLUS2_NEED(all_zero(raw, 0x38, 0x3c), "L10");
	if (image)
		CPSPLUS2_NEED(image_len == size && crc32(image, image_len) == crc, "L11");
	CPSPLUS2_SAFE(family_ok(family));
	out = Launcher();
	out.family = family;
	out.set_name = name;
	for (unsigned i = 0; i < m; ++i) { out.slots.push_back(ids[i]); out.companions.push_back(sflags[i] != 0); }
	out.ns = ns;
	out.mailbox = mailbox;
	out.image_size = size;
	out.image_crc = crc;
	return nullptr;
}

// ------------------------------------------------------------- byte source --
// Admission reads the 4 KiB header and the index pages through this
// interface. read() returns the bytes it could read.
struct Blob
{
	virtual ~Blob() { }
	virtual u64 size() const = 0;
	virtual size_t read(u64 offset, u8 *dst, size_t len) = 0;

	std::vector<u8> slice(u64 from, u64 to)
	{
		std::vector<u8> out;
		u64 const n = size();
		if (from >= n || to <= from) return out;
		to = std::min(to, n);
		out.resize(size_t(to - from));
		out.resize(read(from, out.empty() ? nullptr : &out[0], out.size()));
		return out;
	}
};

struct MemBlob : Blob
{
	const u8 *data;
	size_t length;
	MemBlob(const u8 *d, size_t n) : data(d), length(n) { }
	u64 size() const override { return length; }
	size_t read(u64 offset, u8 *dst, size_t len) override
	{
		if (offset >= length) return 0;
		size_t n = std::min<size_t>(len, size_t(length - offset));
		memcpy(dst, data + offset, n);
		return n;
	}
};

// ------------------------------------------------------- CP2A header fields --
enum { HEADER_SIZE = 4096, PAGE = 16384, LOC = 0x150, MAX_ROWS = 4608 };
enum { DIALECT_QSOUND = 0, DIALECT_CPS1_BYTE = 1 };
enum { VERB_NONE = 0, VERB_PLAY = 1, VERB_STOP = 2, VERB_FADE_OUT = 3, VERB_FADE_KEEP = 4, VERB_RESTORE = 5,
	VERB_MASTER_FADE = 6, CONTROL_RESUME = 7, CONTROL_HOLD = 15 };
enum { FADE_NONE = 0, FADE_ANTHOLOGY = 1, FADE_HSF2 = 2, FADE_NG_MAKOTO = 3, FADE_FIXED = 4 };
enum { NATIVE_SUPPRESSION = 1 };

struct Protocol
{
	u32 latch_page = 0;
	u8 off_cmd_hi = 0, off_cmd_lo = 0, off_arg_hi = 0, off_arg_lo = 0, off_arg_byte = 0, off_handshake = 0;
	u8 handshake_pending = 0, handshake_ready = 0, fade_law = 0, default_verb = 0;
	u16 control_start = 0;
	u32 c1 = 0, c2 = 0, nverbs = 0;
	std::map<u16, u8> verbs;
	u8 dialect = DIALECT_QSOUND;

	int verb(u16 command) const { std::map<u16, u8>::const_iterator i = verbs.find(command); return i == verbs.end() ? 0 : i->second; }
};

struct Header
{
	u16 version = 0;
	u32 trigger_rows = 0;
	u64 data_offset = 0, file_size = 0;
	u16 xfade = 0;
	Protocol proto;
};

inline void parse_header(const u8 *h, Header &out)
{
	out.version = le16(h + 4);
	out.trigger_rows = le32(h + 0x60);
	out.data_offset = le64(h + 0x6c);
	out.file_size = le64(h + 0x7c);
	out.xfade = le16(h + 0x128);
	Protocol &p = out.proto;
	p.latch_page = le32(h + 0x8c);
	p.off_cmd_hi = h[0x90]; p.off_cmd_lo = h[0x91]; p.off_arg_hi = h[0x92]; p.off_arg_lo = h[0x93];
	p.off_arg_byte = h[0x94]; p.off_handshake = h[0x95];
	p.handshake_pending = h[0x96]; p.handshake_ready = h[0x97];
	p.fade_law = h[0x98]; p.default_verb = h[0x99];
	p.control_start = le16(h + 0x9a);
	p.c1 = le32(h + 0x9c); p.c2 = le32(h + 0xa0); p.nverbs = le32(h + 0xa4);
	u32 const n = std::min<u32>(p.nverbs, (HEADER_SIZE - 0xa8) / 4);
	for (u32 i = 0; i < n; ++i) p.verbs[le16(h + 0xa8 + 4 * i)] = h[0xa8 + 4 * i + 2];
	p.dialect = out.version >= 2 ? h[0x12a] : u8(DIALECT_QSOUND);
}

// ------------------------------------------------------------ CPMD 3 directory --
enum { CPMD_AT = 0x200, CPMD_VERSION = 3, DIR_AT = 0x800, DIR_VERSION = 1, TARGET_SIZE = 8,
	RULE_SIZE = 8, SET_SIZE = 20, MAX_TARGETS = 16, MAX_SETS = 48, MAX_RULES = 32,
	TARGETS_AT = DIR_AT + 16, RULES_AT = TARGETS_AT + MAX_TARGETS * TARGET_SIZE,
	SETS_AT = RULES_AT + MAX_RULES * RULE_SIZE };
enum { ROLE_TABLE = 0, ROLE_LEAVE = 1, ROLE_RELEASE = 2 };
enum { REPLAY_NONE = 0, REPLAY_RECORD = 1, REPLAY_BYTE = 2 };

struct RowRule { u16 first, last; u8 role; };

struct Target
{
	int key = 1;
	u16 ns = 0;
	std::vector<std::string> sets;
	std::vector<RowRule> rules;
	bool has(const std::string &set) const { return std::find(sets.begin(), sets.end(), set) != sets.end(); }
};

struct Directory
{
	std::vector<Target> targets;
	int replay = REPLAY_RECORD, replay_frames = 0;
	u8 idle = 0, block = 0, flags = 0;
	u16 native_stop = 0, hold = 0;

	const Target *find(const std::string &set) const
	{
		for (size_t i = 0; i < targets.size(); ++i) if (targets[i].has(set)) return &targets[i];
		return nullptr;
	}
};

inline const char *parse_directory(const u8 *h, u32 rows, Directory &out)
{
	u32 const pos = CPMD_AT + 12;
	u16 const version = le16(h + CPMD_AT + 4), length = le16(h + CPMD_AT + 6);
	CPSPLUS2_NEED(!memcmp(h + CPMD_AT, "CPMD", 4) && version == CPMD_VERSION && 0 < length && length <= DIR_AT - pos
		&& crc32(h + pos, HEADER_SIZE - pos) == le32(h + CPMD_AT + 8)
		&& all_zero(h, std::min<u32>(pos + length, DIR_AT), DIR_AT), "M1");
	const u8 *d = h + DIR_AT;
	unsigned const ver = d[0], nt = d[1], ns = d[2], nr = d[3], rep = d[4];
	out = Directory();
	out.idle = d[5]; out.block = d[6]; out.flags = d[7];
	out.native_stop = le16(d + 8); out.hold = le16(d + 10);
	out.replay = rep & 15; out.replay_frames = rep >> 4;
	CPSPLUS2_NEED(ver == DIR_VERSION && 1 <= nt && nt <= MAX_TARGETS && 1 <= ns && ns <= MAX_SETS && nr <= MAX_RULES
		&& all_zero(h, DIR_AT + 12, DIR_AT + 16) && !(out.flags & ~1), "M2");
	{
		u32 const a = std::min<u32>(TARGETS_AT + nt * TARGET_SIZE, HEADER_SIZE), b = std::min<u32>(RULES_AT + nr * RULE_SIZE, HEADER_SIZE);
		u32 const c = std::min<u32>(SETS_AT + ns * SET_SIZE, HEADER_SIZE);
		CPSPLUS2_NEED(all_zero(h, a, std::max<u32>(a, RULES_AT)) && all_zero(h, b, std::max<u32>(b, SETS_AT))
			&& all_zero(h, c, HEADER_SIZE), "M2");
	}
	for (unsigned t = 0; t < nt; ++t) {
		u32 const at = TARGETS_AT + t * TARGET_SIZE;
		CPSPLUS2_SAFE(at + TARGET_SIZE <= HEADER_SIZE);
		CPSPLUS2_NEED(!h[at + 1] && all_zero(h, at + 4, at + TARGET_SIZE), "M2");
		CPSPLUS2_NEED(1 <= h[at] && h[at] <= MAX_SLOTS, "M6");
		Target tg;
		tg.key = h[at];
		tg.ns = le16(h + at + 2);
		out.targets.push_back(tg);
	}
	std::string previous;
	for (unsigned i = 0; i < ns; ++i) {
		u32 const at = SETS_AT + i * SET_SIZE;
		CPSPLUS2_SAFE(at + SET_SIZE <= HEADER_SIZE);
		std::string text;
		unsigned const t = h[at + 16];
		CPSPLUS2_NEED(set_name_ok(h + at, 16, &text) && text > previous && t < nt && all_zero(h, at + 17, at + SET_SIZE), "M3");
		CPSPLUS2_SAFE(t < nt);
		// A set name must be decodable even with M3 disabled.
		if (text.empty()) { size_t n = 16; while (n && !h[at + n - 1]) --n; text.assign(reinterpret_cast<const char *>(h + at), n); }
		previous = text;
		out.targets[t].sets.push_back(text);
	}
	for (size_t t = 0; t < out.targets.size(); ++t) CPSPLUS2_NEED(!out.targets[t].sets.empty(), "M6");
	std::map<unsigned, long> last;
	for (unsigned i = 0; i < nr; ++i) {
		u32 const at = RULES_AT + i * RULE_SIZE;
		u16 const f = le16(h + at), l = le16(h + at + 2), zero = le16(h + at + 6);
		u8 const role = h[at + 4], t = h[at + 5];
		long const prev = last.count(t) ? last[t] : -1;
		CPSPLUS2_NEED(f <= l && l < rows && (role == ROLE_LEAVE || role == ROLE_RELEASE) && t < nt && !zero && long(f) > prev, "M4");
		CPSPLUS2_SAFE(t < nt);
		last[t] = l;
		RowRule r = { f, l, role };
		out.targets[t].rules.push_back(r);
	}
	return nullptr;
}

inline const char *check_replay(const Directory &d, const Protocol &p, int family)
{
	if (family == CPS1) {
		unsigned const control = p.control_start;
		CPSPLUS2_NEED((d.replay == REPLAY_NONE || d.replay == REPLAY_BYTE) && control <= d.block && control <= d.idle
			&& d.native_stop != d.idle && (d.replay == REPLAY_NONE) == (d.replay_frames == 0)
			&& d.replay_frames <= 15 && d.native_stop <= 0xff, "M5");
	} else {
		CPSPLUS2_NEED((d.replay == REPLAY_NONE || d.replay == REPLAY_RECORD) && d.replay_frames == 0 && !d.idle && !d.block, "M5");
	}
	if (d.flags & NATIVE_SUPPRESSION)
		CPSPLUS2_NEED(d.replay == REPLAY_NONE && !d.native_stop, "M5");
	s64 const record = s64(p.latch_page) - s64(default_mailbox(family));
	CPSPLUS2_NEED(!d.hold || (family != CPS1 && (d.hold & 1) && d.hold < 0x2000 && !(record <= d.hold && d.hold < record + 0x20)), "M7");
	return nullptr;
}

// Effective role of a command for one target (rule X3).
inline int role_of(const std::vector<RowRule> &rules, u32 command, size_t rows)
{
	if (command >= rows) return ROLE_LEAVE;
	if (on("X3"))
		for (size_t i = 0; i < rules.size(); ++i)
			if (rules[i].first <= command && command <= rules[i].last) return rules[i].role;
	return ROLE_TABLE;
}

// ------------------------------------------------------------- compact rows --
struct Rate { u32 hz; s32 c1, c2; };
inline const Rate &rate_of(unsigned code)
{
	static const Rate rates[4] = { { 48000, 7400, -3343 }, { 44100, 7334, -3283 }, { 32000, 7034, -3020 }, { 37800, 7200, -3164 } };
	return rates[code & 3];
}

enum Kind { LEAVE, BLOCK, RELEASE, STOP, REPLACE, OVERLAY };
inline const char *kind_name(int k)
{
	static const char *names[] = { "leave", "block", "release", "stop", "replace", "overlay" };
	return names[k];
}

struct Row
{
	int kind = LEAVE;
	u32 offset = 0, length = 0, loop_start = 0, loop_end = 0;
	unsigned rate = 0;
	bool stereo = true, xfade = false;
	unsigned loops = 0;                   // 0 = forever, 1-3 = wraps before playing through to the end
	unsigned track_gain = 0x7f, row_gain = 0x7f;

	explicit Row(int k = LEAVE) : kind(k) { }
	bool blocks() const { return kind == BLOCK || kind == STOP || kind == REPLACE; }
	bool plays() const { return kind == REPLACE || kind == OVERLAY; }
	bool one_shot() const { return plays() && (loop_end == 0 || loops != 0); }
};

inline const char *parse_row(const u8 *raw, u64 file_size, u64 audio_start, unsigned xfade, Row &out)
{
	u32 const w0 = le32(raw), w1 = le32(raw + 4), w2 = le32(raw + 8), w3 = le32(raw + 12);
	unsigned const flags = w3 >> 24;
	u32 const hi = w3 & 0xffffff;
	unsigned const block = flags & 1, stop = flags >> 1 & 1;
	if (!(w0 || w1 || w2 || hi)) {
		CPSPLUS2_NEED(!(flags & ~3u), "P7");
		out = Row(block ? (stop ? STOP : BLOCK) : (stop ? RELEASE : LEAVE));
		return nullptr;
	}
	CPSPLUS2_NEED(!stop && w0 && !(w0 >> 28) && !(w1 >> 31) && !(w2 >> 31), "P7");
	unsigned const rate = flags >> 2 & 3, xf = flags >> 4 & 1, mono = flags >> 5 & 1, loops = flags >> 6;
	u32 const size = w1 & 0xffffff, lo = w2 & 0xffffff;
	u32 const unit = 18 * (mono ? 1 : 2);
	u32 const tail = xfade / 32 * 36;
	CPSPLUS2_NEED(w0 % 64 == 0 && audio_start <= w0 && u64(w0) + size <= file_size && size > 0
		&& !(size % unit || lo % unit || hi % unit)
		&& ((lo == 0 && hi == 0) || (lo < hi && hi <= size)) && (!loops || hi)
		&& (!xf || (!mono && xfade && s64(hi) - s64(lo) > s64(tail) && u64(hi) + tail <= size)), "P9");
	out = Row(block ? REPLACE : OVERLAY);
	out.offset = w0; out.length = size; out.loop_start = lo; out.loop_end = hi;
	out.rate = rate; out.stereo = !mono; out.xfade = xf != 0; out.loops = loops;
	out.track_gain = w1 >> 24; out.row_gain = w2 >> 24;
	return nullptr;
}

struct Pack
{
	int recording = 0;
	bool companion = false;
	std::vector<Row> rows;
	Protocol proto;
	Directory directory;
	unsigned xfade = 0;
	u64 file_size = 0, audio_start = 0;
	std::vector<u32> page_crcs;           // audio page CRCs (checked on read, rule R1)
	std::string title;

	int control(u16 command) const { return command < proto.control_start ? -1 : proto.verb(command); }
};

inline bool control_ok(const Protocol &p, int family)
{
	unsigned const limit = (family == CPS1 || p.off_cmd_hi == 0) ? 0xff : 0xffff;
	if (p.verbs.size() > 32 || p.control_start > limit || p.default_verb != 0) return false;
	for (std::map<u16, u8>::const_iterator i = p.verbs.begin(); i != p.verbs.end(); ++i) {
		if (i->first < p.control_start || i->first > limit) return false;
		unsigned const v = i->second;
		if (!(v == 0 || (v >= 2 && v <= 6) || v == CONTROL_RESUME || v == CONTROL_HOLD)) return false;
	}
	return true;
}

// Structural admission of one loose 2.0 file for launcher slot `slot` (1-based).
// Returns nullptr and fills pack/target, or the first failing rule.
inline const char *admit(Blob &data, const Launcher &launcher, int slot, const std::string &running_set,
	Pack &pack, Target &target)
{
	int const family = launcher.family;
	u8 h[HEADER_SIZE];
	memset(h, 0, sizeof(h));
	size_t const got = data.read(0, h, HEADER_SIZE);
	CPSPLUS2_NEED(data.size() >= HEADER_SIZE && got == HEADER_SIZE && !memcmp(h, "CP2A", 4) && h[6] == 0 && h[7] == 0x10
		&& (le16(h + 4) == 1 || le16(h + 4) == 2), "P1");
	CPSPLUS2_SAFE(got == HEADER_SIZE);
	Header hd;
	parse_header(h, hd);
	Protocol const &o = hd.proto;
	{
		bool ok = le32(h + 0xa4) <= 32 && control_ok(o, family);
		size_t const nv = o.verbs.size();
		ok = ok && all_zero(h, std::min<size_t>(0xa8 + 4 * nv, 0x128), 0x128);
		for (size_t i = 0; ok && i < nv; ++i) if (h[0xa8 + 4 * i + 3]) ok = false;
		size_t i = 0;
		for (std::map<u16, u8>::const_iterator v = o.verbs.begin(); ok && v != o.verbs.end(); ++v, ++i)
			if (v->first != le16(h + 0xa8 + 4 * i)) ok = false;
		CPSPLUS2_NEED(ok, "P5");
	}
	if (family == CPS1) {
		CPSPLUS2_NEED(hd.version == 1 || o.dialect == DIALECT_CPS1_BYTE, "P6");
		CPSPLUS2_NEED(o.off_cmd_hi == 0 && o.off_cmd_lo == 1 && o.off_arg_hi == 0 && o.off_arg_lo == 0
			&& o.off_arg_byte == 0 && o.off_handshake == 0 && o.fade_law == FADE_NONE, "P6");
	} else {
		std::vector<u8> fields;
		fields.push_back(o.off_cmd_lo);
		fields.push_back(o.off_handshake);
		const u8 opt[4] = { o.off_cmd_hi, o.off_arg_hi, o.off_arg_lo, o.off_arg_byte };
		for (int i = 0; i < 4; ++i) if (opt[i]) fields.push_back(opt[i]);
		bool ok = o.dialect == DIALECT_QSOUND && o.handshake_pending != o.handshake_ready
			&& o.fade_law <= FADE_FIXED && (o.fade_law != FADE_FIXED || o.c1);
		std::set<u8> distinct(fields.begin(), fields.end());
		ok = ok && distinct.size() == fields.size();
		for (size_t i = 0; i < fields.size(); ++i) if (!(fields[i] > 0 && fields[i] < 0x20 && (fields[i] & 1))) ok = false;
		CPSPLUS2_NEED(ok, "P6");
	}
	CPSPLUS2_NEED(hd.xfade == 0 || hd.xfade == 7200, "P9");
	// CPS3 locator
	unsigned const key = h[LOC + 4], role = h[LOC + 5], first = h[LOC + 6], end = h[LOC + 7];
	u32 const n = le32(h + LOC + 8), size = le32(h + LOC + 12);
	CPSPLUS2_NEED(!memcmp(h + LOC, "CPS3", 4) && crc32(h, LOC + 56) == le32(h + LOC + 56), "S1");
	u64 const length = data.size();
	{
		bool ok = u64(first) == (hd.data_offset + PAGE - 1) / PAGE && 1 <= first && end > first && end - first <= 8
			&& 1 <= n && n <= std::min<u32>(MAX_ROWS, hd.trigger_rows) && u64(size) == length && length == hd.file_size
			&& hd.file_size < (u64(1) << 28) && u64(end) * PAGE < size && role <= 1 && (family != CPS1 || n <= 256);
		ok = ok && all_zero(h, std::min<u32>(LOC + 16 + 4 * (end > first ? end - first : 0), LOC + 48), LOC + 48)
			&& all_zero(h, LOC + 48, LOC + 56);
		CPSPLUS2_NEED(ok, "S2");
	}
	std::vector<u8> index = data.slice(u64(first) * PAGE, u64(end) * PAGE);
	for (int p = 0; p < int(end) - int(first); ++p) {
		size_t const a = std::min(index.size(), size_t(p) * PAGE), b = std::min(index.size(), size_t(p + 1) * PAGE);
		CPSPLUS2_SAFE(LOC + 16 + 4 * p + 4 <= HEADER_SIZE);
		CPSPLUS2_NEED(crc32(index.empty() ? nullptr : &index[0] + a, b - a) == le32(h + LOC + 16 + 4 * p), "P4");
	}
	s64 const audio_pages = floordiv(s64(size) - s64(end) * PAGE + PAGE - 1, PAGE);
	{
		s64 const used = s64(16) * n + 4 * audio_pages;
		bool ok = used <= s64(index.size());
		if (ok) ok = all_zero(index.empty() ? nullptr : &index[0], size_t(std::max<s64>(used, 0)), index.size());
		CPSPLUS2_NEED(ok, "S2");
		CPSPLUS2_SAFE(audio_pages >= 0 && s64(16) * n + 4 * audio_pages <= s64(index.size()));
	}
	pack = Pack();
	for (s64 p = 0; p < audio_pages; ++p) pack.page_crcs.push_back(le32(&index[16 * n + 4 * p]));
	CPSPLUS2_SAFE(slot >= 1 && size_t(slot) <= launcher.slots.size());
	CPSPLUS2_NEED(key == launcher.slots[slot - 1] && bool(role) == bool(launcher.companions[slot - 1]), "S4");
	Directory dir;
	CPSPLUS2_TRY(parse_directory(h, n, dir));
	CPSPLUS2_TRY(check_replay(dir, o, family));
	pack.rows.resize(n);
	for (u32 c = 0; c < n; ++c) {
		CPSPLUS2_SAFE(16 * size_t(c) + 16 <= index.size());
		CPSPLUS2_TRY(parse_row(&index[16 * c], size, u64(end) * PAGE, hd.xfade, pack.rows[c]));
	}
	for (u32 c = 0; c < n; ++c) {
		CPSPLUS2_NEED(pack.rows[c].kind == LEAVE || c < o.control_start, "P8");
		CPSPLUS2_NEED(!((dir.flags & NATIVE_SUPPRESSION) && pack.rows[c].blocks()), "M5");
	}
	CPSPLUS2_NEED(dir.find(running_set) != nullptr, "B1");
	CPSPLUS2_NEED(o.latch_page == launcher.effective_mailbox(), "B2");
	const Target *t = dir.find(running_set);
	CPSPLUS2_SAFE(t != nullptr);
	bool const extra = size_t(slot) > launcher.device_slots();   // a host-menu entry: its own namespace-0 target
	CPSPLUS2_NEED((t->key == slot || launcher.ordered || extra) && t->ns == (extra ? 0 : launcher.ns), "B5");
	pack.recording = int(key);
	pack.companion = role != 0;
	pack.proto = o;
	pack.directory = dir;
	pack.xfade = hd.xfade;
	pack.file_size = size;
	pack.audio_start = u64(end) * PAGE;
	{
		size_t len = 64;
		while (len && !h[0x18 + len - 1]) --len;
		pack.title.assign(reinterpret_cast<const char *>(h + 0x18), len);
	}
	target = *t;
	return nullptr;
}

// B4: every admitted slot of one launcher shares the record layout.
inline bool same_mailbox(const Pack &a, const Pack &b)
{
	const Protocol &x = a.proto, &y = b.proto;
	return x.latch_page == y.latch_page && x.off_cmd_hi == y.off_cmd_hi && x.off_cmd_lo == y.off_cmd_lo
		&& x.off_arg_hi == y.off_arg_hi && x.off_arg_lo == y.off_arg_lo && x.off_arg_byte == y.off_arg_byte
		&& x.off_handshake == y.off_handshake && x.handshake_pending == y.handshake_pending
		&& x.handshake_ready == y.handshake_ready && x.dialect == y.dialect
		&& a.directory.idle == b.directory.idle && a.directory.hold == b.directory.hold
		&& (a.directory.flags & NATIVE_SUPPRESSION) == (b.directory.flags & NATIVE_SUPPRESSION);
}

struct Admitted
{
	Pack pack;
	Target target;
};

// B6: a launcher arms only on a board of its own family (CPS1, CPS15 or CPS2).
inline const char *check_board(const Launcher &launcher, int board)
{
	return (launcher.family != board && on("B6")) ? "B6" : nullptr;
}

// Admit every slot. good: slot -> pack; bad: slot -> rule. An empty slot
// (ID 0) is not a rejection; a named slot without a file is "absent".
inline void admit_all(const Launcher &launcher, std::map<int, Blob *> &files, const std::string &running_set,
	std::map<int, Admitted> &good, std::map<int, std::string> &bad)
{
	good.clear();
	bad.clear();
	for (int slot = 1; slot <= int(launcher.slots.size()); ++slot) {
		if (!launcher.slots[slot - 1]) continue;
		std::map<int, Blob *>::iterator f = files.find(slot);
		if (f == files.end() || !f->second) {
			bad[slot] = "absent";
			continue;
		}
		Admitted a;
		const char *rule = admit(*f->second, launcher, slot, running_set, a.pack, a.target);
		if (!rule && !good.empty() && !same_mailbox(good.begin()->second.pack, a.pack) && on("B4"))
			rule = "B4";
		if (rule) bad[slot] = rule;
		else good[slot] = a;
	}
}

// ------------------------------------------------------------ catalog order --
// The one field of the discovery JSON a host reads (CONTRACT_2_0.md §3): the
// top-level integer "order", 1-65535 in plain digits. The JSON must be strict
// UTF-8 JSON, nested at most ORDER_DEPTH deep, with one top-level object
// holding that key once. Anything else is no order (0), never a rejection.
enum { ORDERED_SLOTS = 31, ORDER_DEPTH = 64 };

class OrderReader
{
public:
	OrderReader(const u8 *text, size_t size) : p(text), end(text + size) {}

	// Returns the order, or 0 for none.
	unsigned read()
	{
		if (!utf8(p, end)) return 0;
		count = 0;
		order = 0;
		space();
		if (p == end || *p != '{' || !value(0)) return 0;
		space();
		return (p == end && count == 1) ? order : 0;
	}

private:
	const u8 *p, *end;
	unsigned count = 0, order = 0;

	static bool cont(const u8 *q, const u8 *e, int n)
	{
		for (int i = 0; i < n; ++i) if (q + i >= e || (q[i] & 0xc0) != 0x80) return false;
		return true;
	}
	// Strict UTF-8: no overlong forms, surrogates or code points past U+10FFFF.
	static bool utf8(const u8 *q, const u8 *e)
	{
		while (q < e) {
			u8 const c = *q;
			if (c < 0x80) { ++q; continue; }
			if (c >= 0xc2 && c <= 0xdf) { if (!cont(q + 1, e, 1)) return false; q += 2; continue; }
			if (c >= 0xe0 && c <= 0xef) {
				if (!cont(q + 1, e, 2)) return false;
				if ((c == 0xe0 && q[1] < 0xa0) || (c == 0xed && q[1] > 0x9f)) return false;
				q += 3;
				continue;
			}
			if (c >= 0xf0 && c <= 0xf4) {
				if (!cont(q + 1, e, 3)) return false;
				if ((c == 0xf0 && q[1] < 0x90) || (c == 0xf4 && q[1] > 0x8f)) return false;
				q += 4;
				continue;
			}
			return false;
		}
		return true;
	}
	void space() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
	static int hexdigit(u8 c)
	{
		return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
	}
	// A string at p ('"'). Sets key to whether it decodes to "order".
	bool string(bool &key)
	{
		static const char want[] = "order";
		size_t n = 0;
		bool same = true;
		++p;
		for (;;) {
			if (p == end || *p < 0x20) return false;
			u8 const c = *p++;
			if (c == '"') break;
			unsigned code = c;
			if (c == '\\') {
				if (p == end) return false;
				u8 const e = *p++;
				switch (e) {
				case '"': case '\\': case '/': code = e; break;
				case 'b': code = 8; break;
				case 'f': code = 12; break;
				case 'n': code = 10; break;
				case 'r': code = 13; break;
				case 't': code = 9; break;
				case 'u':
					code = 0;
					for (int i = 0; i < 4; ++i) {
						if (p == end || hexdigit(*p) < 0) return false;
						code = code * 16 + unsigned(hexdigit(*p++));
					}
					break;
				default: return false;
				}
			}
			if (n >= 5 || code != u8(want[n])) same = false;
			++n;
		}
		key = same && n == 5;
		return true;
	}
	// A number at p. Sets digits to the plain-integer text, if it is one.
	bool number(std::string &digits)
	{
		const u8 *const start = p;
		bool plain = true;
		if (*p == '-') { ++p; plain = false; }
		if (p == end || *p < '0' || *p > '9') return false;
		if (*p == '0') ++p;
		else while (p < end && *p >= '0' && *p <= '9') ++p;
		if (p < end && *p == '.') {
			++p;
			plain = false;
			if (p == end || *p < '0' || *p > '9') return false;
			while (p < end && *p >= '0' && *p <= '9') ++p;
		}
		if (p < end && (*p == 'e' || *p == 'E')) {
			++p;
			plain = false;
			if (p < end && (*p == '+' || *p == '-')) ++p;
			if (p == end || *p < '0' || *p > '9') return false;
			while (p < end && *p >= '0' && *p <= '9') ++p;
		}
		digits = plain ? std::string(reinterpret_cast<const char *>(start), size_t(p - start)) : std::string();
		return true;
	}
	bool literal(const char *word)
	{
		size_t const n = strlen(word);
		if (size_t(end - p) < n || memcmp(p, word, n)) return false;
		p += n;
		return true;
	}
	// One value at p; depth is the containers already open.
	bool value(int depth)
	{
		if (p == end) return false;
		bool key = false;
		std::string digits;
		switch (*p) {
		case '{': case '[': {
			bool const object = *p == '{';
			if (depth + 1 > ORDER_DEPTH) return false;
			++p;
			space();
			if (p < end && *p == (object ? '}' : ']')) { ++p; return true; }
			for (;;) {
				if (object) {
					if (p == end || *p != '"' || !string(key)) return false;
					space();
					if (p == end || *p != ':') return false;
					++p;
					space();
					if (depth == 0 && key) {
						++count;
						order = 0;
						if (p < end && (*p == '-' || (*p >= '0' && *p <= '9'))) {
							if (!number(digits)) return false;
							if (!digits.empty() && digits[0] != '0' && digits.size() <= 5) {
								unsigned long const v = strtoul(digits.c_str(), nullptr, 10);
								order = v <= 0xffff ? unsigned(v) : 0;
							}
						} else if (!value(depth + 1)) return false;
					} else if (!value(depth + 1)) return false;
				} else if (!value(depth + 1)) return false;
				space();
				if (p == end) return false;
				if (*p == ',') { ++p; space(); continue; }
				if (*p == (object ? '}' : ']')) { ++p; return true; }
				return false;
			}
		}
		case '"': return string(key);
		case 't': return literal("true");
		case 'f': return literal("false");
		case 'n': return literal("null");
		default: return number(digits);
		}
	}
};

// The catalog order of a pack's header, 0 for none.
inline unsigned catalog_order(const u8 *h)
{
	u32 const pos = CPMD_AT + 12;
	size_t const length = std::min<size_t>(le16(h + CPMD_AT + 6), HEADER_SIZE - pos);
	return OrderReader(h + pos, length).read();
}

// Desktop hosts: build the launcher for `set_name` from the packs found.
// headers maps a file name to its first 4 KiB. Returns true with a launcher,
// slots (slot -> file name) and rejected (file name -> rule).
//
// A device namespace keeps the MiSTer layout: slot n is the file whose target
// has key n. Without a device (namespace 0) desktop ignores the key, which
// only places a file on a MiSTer page: the files take slots in catalog order
// (catalog_order, then recording ID; files without an order follow by key,
// then recording ID). When both kinds are found, the device files keep the
// MiSTer layout and the namespace-0 files follow them as host-menu entries
// (Launcher::extras), in catalog order. An entry needs the device's mailbox,
// is no companion, follows a launcher that is not automatic and repeats no
// recording; otherwise it is rejected (B5).
inline bool derive_launcher(const std::string &set_name, const std::map<std::string, std::vector<u8> > &headers,
	Launcher &launcher, std::map<int, std::string> &slots_out, std::map<std::string, std::string> &rejected)
{
	struct Claim { std::string name; u16 rid; bool companion; int key; u16 ns; u32 latch; unsigned order; };
	std::vector<Claim> claims;  // by file name
	slots_out.clear();
	rejected.clear();
	for (std::map<std::string, std::vector<u8> >::const_iterator f = headers.begin(); f != headers.end(); ++f) {
		const std::vector<u8> &raw = f->second;
		const char *rule = nullptr;
		Directory dir;
		u8 h[HEADER_SIZE];
		memset(h, 0, sizeof(h));
		memcpy(h, raw.empty() ? h : &raw[0], std::min<size_t>(raw.size(), HEADER_SIZE));
		if (!(raw.size() >= HEADER_SIZE && !memcmp(h, "CP2A", 4)) && on("P1")) rule = "P1";
		else if (!(!memcmp(h + LOC, "CPS3", 4) && crc32(h, LOC + 56) == le32(h + LOC + 56)) && on("S1")) rule = "S1";
		else rule = parse_directory(h, le32(h + LOC + 8), dir);
		if (rule) {
			rejected[f->first] = rule;
			continue;
		}
		const Target *t = dir.find(set_name);
		if (!t) continue;
		Claim c = { f->first, h[LOC + 4], h[LOC + 5] != 0, t->key, t->ns, le32(h + 0x8c), t->ns ? 0u : catalog_order(h) };
		claims.push_back(c);
	}
	bool device = false;
	for (size_t i = 0; i < claims.size(); ++i) if (claims[i].ns) device = true;
	std::vector<Claim> extras;
	if (device) {
		std::vector<Claim> kept;
		for (size_t i = 0; i < claims.size(); ++i) {
			if (claims[i].ns) kept.push_back(claims[i]);
			else extras.push_back(claims[i]);
		}
		claims.swap(kept);
	}
	auto catalog_less = [](const Claim &a, const Claim &b) {
		if (bool(a.order) != bool(b.order)) return bool(a.order);
		if (a.order) return a.order != b.order ? a.order < b.order : a.rid < b.rid;
		return a.key != b.key ? a.key < b.key : a.rid < b.rid;
	};
	bool ordered = !claims.empty();
	for (size_t i = 0; i < claims.size(); ++i) if (claims[i].ns) ordered = false;
	std::map<int, Claim> slots;
	if (ordered) {
		std::map<u16, int> uses;
		for (size_t i = 0; i < claims.size(); ++i) ++uses[claims[i].rid];
		std::vector<Claim> kept;
		for (size_t i = 0; i < claims.size(); ++i) {
			if (uses[claims[i].rid] > 1 && on("B5")) rejected[claims[i].name] = "B5";
			else kept.push_back(claims[i]);
		}
		std::stable_sort(kept.begin(), kept.end(), catalog_less);
		if (!kept.empty() && on("B5")) {
			u32 const latch = kept[0].latch;
			std::vector<Claim> same;
			for (size_t i = 0; i < kept.size(); ++i) {
				if (kept[i].latch == latch) same.push_back(kept[i]);
				else rejected[kept[i].name] = "B5";
			}
			kept.swap(same);
		}
		for (size_t i = 0; i < kept.size(); ++i) {
			if (i >= ORDERED_SLOTS && on("B5")) rejected[kept[i].name] = "B5";
			else slots[int(i) + 1] = kept[i];
		}
	} else {
		std::vector<std::pair<int, std::vector<Claim> > > keys;  // preserve insertion order
		for (size_t i = 0; i < claims.size(); ++i) {
			size_t k = 0;
			while (k < keys.size() && keys[k].first != claims[i].key) ++k;
			if (k == keys.size()) keys.push_back(std::make_pair(claims[i].key, std::vector<Claim>()));
			keys[k].second.push_back(claims[i]);
		}
		for (size_t i = 0; i < keys.size(); ++i) {
			if (keys[i].second.size() > 1 && on("B5")) {
				for (size_t j = 0; j < keys[i].second.size(); ++j) rejected[keys[i].second[j].name] = "B5";
			} else slots[keys[i].first] = keys[i].second[0];
		}
	}
	int family = 0;
	if (!slots.empty()) {
		Claim const ref = slots.begin()->second;
		std::vector<int> keys;
		for (std::map<int, Claim>::iterator s = slots.begin(); s != slots.end(); ++s) keys.push_back(s->first);
		for (size_t i = 0; i < keys.size(); ++i) {
			const Claim &c = slots[keys[i]];
			if ((c.ns != ref.ns || c.latch != ref.latch) && on("B5")) {
				rejected[c.name] = "B5";
				slots.erase(keys[i]);
			}
		}
		for (int f = CPS1; f <= CPS2; ++f)
			if (mailbox_lo(f) <= ref.latch && ref.latch <= mailbox_hi(f)) { family = f; break; }
		if (family) {
			int const count = slots.rbegin()->first;
			launcher = Launcher();
			launcher.family = family;
			launcher.set_name = set_name;
			bool automatic = true;
			std::set<u16> taken;
			for (int k = 1; k <= count; ++k) {
				std::map<int, Claim>::iterator s = slots.find(k);
				launcher.slots.push_back(s == slots.end() ? 0 : s->second.rid);
				launcher.companions.push_back(s != slots.end() && s->second.companion);
				if (s == slots.end() || !s->second.companion) automatic = false;
				if (s != slots.end()) taken.insert(s->second.rid);
			}
			std::stable_sort(extras.begin(), extras.end(), catalog_less);
			std::map<u16, int> uses;
			for (size_t i = 0; i < extras.size(); ++i) ++uses[extras[i].rid];
			for (size_t i = 0; i < extras.size(); ++i) {
				const Claim &c = extras[i];
				if (on("B5") && (c.latch != ref.latch || c.companion || automatic || taken.count(c.rid)
						|| uses[c.rid] > 1 || launcher.slots.size() >= ORDERED_SLOTS)) {
					rejected[c.name] = "B5";
					continue;
				}
				launcher.slots.push_back(c.rid);
				launcher.companions.push_back(false);
				++launcher.extras;
				slots[int(launcher.slots.size())] = c;
			}
			launcher.ns = ref.ns;
			launcher.mailbox = ref.latch == default_mailbox(family) ? 0 : ref.latch;
			launcher.ordered = ordered;
			for (std::map<int, Claim>::iterator s = slots.begin(); s != slots.end(); ++s) slots_out[s->first] = s->second.name;
			return true;
		}
	}
	for (std::map<int, Claim>::iterator s = slots.begin(); s != slots.end(); ++s) rejected[s->second.name] = "B2";
	for (size_t i = 0; i < extras.size(); ++i) rejected[extras[i].name] = "B5";
	return false;
}

// -------------------------------------------------------------- Pack Volume --
// V1: Q8 multipliers 100, 125, 150 and 75 percent, saturated to signed 16-bit.
inline s16 pack_volume(s32 sample, unsigned step)
{
	static const s32 q8[4] = { 256, 320, 384, 192 };
	s64 v = floordiv(s64(sample) * q8[on("V1") ? (step & 3) : 0], 256);
	return s16(std::max<s64>(-32768, std::min<s64>(32767, v)));
}

// ----------------------------------------------------------------- playback --
enum { UNITY = 32, RESTORE_FRAMES = 8, FRAME_HZ = 60, GLIDE = 32 };

// F2: the Q15 level of the next output sample on its way to `target`, the
// frame level (0-32) times 1024. A full swing takes 1,024 samples. A start
// sets the level without a glide; a stop cuts the output.
inline s32 glide(s32 level, s32 target)
{
	if (!on("F2")) return target;
	return level + std::max<s32>(-GLIDE, std::min<s32>(GLIDE, target - level));
}

// Playback events.
struct Event
{
	enum Type { COMMIT, HOLD, START, STOP, FAILED, FADE, SWITCH, CANCEL, REPLAY, NATIVE_STOP, INJECT, PRESENT, CONTINUE };
	Type type;
	s64 a, b, c;
	const char *text;
	std::vector<std::pair<u32, u8> > writes;
	Event(Type t, s64 a_ = 0, s64 b_ = 0, s64 c_ = 0, const char *s = nullptr) : type(t), a(a_), b(b_), c(c_), text(s) { }
};

struct Cue
{
	u32 command;
	std::vector<std::pair<u8, u8> > record;   // (offset, value) the game wrote for this command (QSound)
	bool blocked;                             // the native driver never received it
	bool live;                                // its music is still sounding
	Cue(u32 c, const std::vector<std::pair<u8, u8> > &r, bool b) : command(c), record(r), blocked(b), live(true) { }
};
typedef std::shared_ptr<Cue> CuePtr;

struct Playing
{
	int slot;
	u32 command;
	Row row;
	u32 frames, total;   // total 0 = loops forever (or the renderer decides the end)
};

struct Fade { int verb; s64 target, left, start, total; };

inline u32 duration(const Row &row)
{
	if (!row.one_shot()) return 0;
	s64 const unit = 18 * (row.stereo ? 2 : 1);
	s64 const span = s64(row.loop_end) - s64(row.loop_start);
	s64 const consumed = s64(row.length) + (row.loop_end ? s64(row.loops) * span : 0);
	s64 const samples = floordiv(consumed, unit) * 32;
	s64 const rate = rate_of(row.rate).hz;
	return u32(std::max<s64>(1, -floordiv(-samples * FRAME_HZ, rate)));
}

class Host
{
public:
	Launcher launcher;
	std::map<int, Admitted> slots;
	std::set<int> failed;
	u32 base = 0;
	const Protocol *proto = nullptr;
	const Directory *dir = nullptr;
	bool byte = false;
	int selected = 0, applied = 0;
	bool paused = false, held = false;
	u8 shadow[32];
	std::vector<std::pair<u8, u8> > record;
	u8 latch = 0xff;
	bool presenting = false;
	u8 present_value = 0;
	int present_frames = 0;
	bool has_blocked = false;
	u8 blocked_value = 0;
	CuePtr cue;
	bool is_playing = false;
	Playing playing;
	int level = UNITY;
	bool fading = false;
	Fade fade;
	// Deferred injection: replay of a cue, or a native stop then a start.
	enum { NONE, PEND_REPLAY, PEND_STOP };
	int pending = NONE;
	CuePtr pending_cue;
	u16 pending_stop = 0;
	int pending_slot = 0;
	bool resume_due = false;
	u32 frame_no = 0;
	u32 generation = 0;      // bumps on every start and stop (renderers follow it)

	// Host bindings.
	std::vector<Event> *log = nullptr;
	std::function<bool(int, const Row &)> readable;              // R1 on the pages a row reads
	std::vector<int> fail_due;                                   // R1 at a start: slots whose first read failed
	std::function<void(u32, u8)> poke;                           // injected mailbox writes
	bool clock_ends = true;  // set false when the renderer reports the end of a one-shot

	Host() { memset(shadow, 0, sizeof(shadow)); }
	Host(const Host &) = delete;
	Host &operator=(const Host &) = delete;

	void init(const Launcher &l, const std::map<int, Admitted> &admitted)
	{
		launcher = l;
		slots = admitted;
		failed.clear();
		base = l.effective_mailbox();
		proto = slots.empty() ? nullptr : &slots.begin()->second.pack.proto;
		dir = slots.empty() ? nullptr : &slots.begin()->second.pack.directory;
		byte = l.family == CPS1;
		selected = (l.automatic() && slots.count(1) && on("D10")) ? 1 : 0;   // D10
		applied = selected;
		fail_due.clear();
		paused = held = false;
		memset(shadow, 0, sizeof(shadow));
		if (proto && !byte) shadow[proto->off_handshake & 31] = proto->handshake_ready;
		record.clear();
		latch = (byte && dir) ? dir->idle : 0xff;
		presenting = false;
		has_blocked = false;
		cue.reset();
		playing = Playing();
		fade = Fade{};
		is_playing = false;
		level = UNITY;
		fading = false;
		pending = NONE;
		pending_cue.reset();
		resume_due = false;
		frame_no = 0;
		++generation;
	}

	// ------------------------------------------------------------ helpers --
	void emit(const Event &e) { if (log) log->push_back(e); }

	int effective() const { return (slots.count(applied) && !failed.count(applied)) ? applied : 0; }

	Row row(int slot, u32 command) const
	{
		if (!slot) return Row(LEAVE);
		const Admitted &a = slots.find(slot)->second;
		int const role = role_of(a.target.rules, command, a.pack.rows.size());
		if (role == ROLE_LEAVE) return Row(LEAVE);
		if (role == ROLE_RELEASE) return Row(RELEASE);
		return a.pack.rows[command];
	}

	bool is_song(u32 command) const
	{
		for (std::map<int, Admitted>::const_iterator s = slots.begin(); s != slots.end(); ++s) {
			if (failed.count(s->first)) continue;
			int const k = row(s->first, command).kind;
			if (k == REPLACE || k == OVERLAY || k == RELEASE) return true;
		}
		return false;
	}

	bool idle() const
	{
		if (byte) return latch == dir->idle && !presenting;
		return shadow[proto->off_handshake & 31] == proto->handshake_ready && record.empty();
	}

	// R1 at a start is no special case: the row starts (its command is
	// blocked like any other) and the failed read arrives afterwards, as
	// page_fail (X17). A host learns of a bad page only by reading it.
	void start(int slot, u32 command, const Row &r)
	{
		if (readable && on("R1") && !readable(slot, r)
		    && std::find(fail_due.begin(), fail_due.end(), slot) == fail_due.end())
			fail_due.push_back(slot);
		is_playing = true;
		playing.slot = slot;
		playing.command = command;
		playing.row = r;
		playing.frames = 0;
		playing.total = clock_ends ? duration(r) : 0;
		level = UNITY;
		fading = false;
		held = false;
		++generation;
		emit(Event(Event::START, slot, command, r.offset));
	}

	// Failed first reads (R1) reach the host after the step that started them.
	void deliver()
	{
		while (!fail_due.empty()) {
			int const slot = fail_due.front();
			fail_due.erase(fail_due.begin());
			page_fail(slot);
		}
	}

	void stop(const char *why)
	{
		if (is_playing) emit(Event(Event::STOP, playing.slot, playing.command, 0, why));
		if (is_playing) ++generation;
		is_playing = false;
		fading = false;
		level = UNITY;
	}

	// -------------------------------------------------------- game events --
	// A 68000 byte write. QSound: into the mailbox window or the hold byte.
	// Byte latch: the latch value. Returns whether the write reaches the
	// native driver (QSound) or the byte the Z80 reads now (byte latch).
	int game_write(u32 address, u8 value)
	{
		if (!proto) return 1;
		if (byte) return latch_write(value);
		if (dir->hold && address == default_mailbox(launcher.family) + dir->hold) {
			if (on("X16")) {
				emit(Event(Event::HOLD, value));
				bool const was = held;
				held = value != 0;
				resume_due = was && !held;
				settle();
			}
			return 1;
		}
		s64 const offset = s64(address) - s64(base);
		if (offset < 0 || offset >= 32) return 1;
		const Protocol &p = *proto;
		if (offset != p.off_handshake) {
			shadow[offset] = value;
			for (size_t i = 0; i < record.size(); ++i)
				if (record[i].first == offset) { record.erase(record.begin() + i); break; }
			record.push_back(std::make_pair(u8(offset), value));
			return 1;
		}
		if (value != p.handshake_pending) {
			shadow[offset] = value;
			return 1;
		}
		u32 const c = (p.off_cmd_hi ? u32(shadow[p.off_cmd_hi & 31]) << 8 : 0) | shadow[p.off_cmd_lo & 31];
		std::vector<std::pair<u8, u8> > rec;
		rec.swap(record);
		bool const forward = command(c, rec);
		if (forward) shadow[offset] = value;
		emit(Event(Event::COMMIT, c, forward));
		settle();
		return forward;
	}

	// A sound-CPU write into the mailbox window (acknowledge, counter bytes).
	void sound_write(u32 address, u8 value)
	{
		if (!proto || byte) return;
		s64 const offset = s64(address) - s64(base);
		if (offset >= 0 && offset < 32) {
			shadow[offset] = value;
			try_pending();
		}
	}

	int latch_write(u8 value)
	{
		bool const changed = value != latch || !on("X13");
		latch = value;
		if (presenting && changed) presenting = false;   // a changed byte from the game wins
		if (!changed || value == dir->idle) {
			settle();
			return z80();
		}
		has_blocked = false;
		bool const forward = command(value, std::vector<std::pair<u8, u8> >());
		if (!forward) { has_blocked = true; blocked_value = value; }
		emit(Event(Event::COMMIT, value, forward));
		settle();
		// The block decision is made in the step that publishes the byte: the
		// sound CPU never sees a command that ends up blocked. A host reads the
		// result here or from z80(), never the game's raw value.
		return on("host:latch-same-step") ? z80() : value;
	}

	// Byte latch: the value the sound CPU reads.
	u8 z80() const
	{
		if (presenting) return present_value;
		if (has_blocked && blocked_value == latch && on("X13")) return dir->block;
		return latch;
	}

	// Apply one committed command; return whether the native driver receives it.
	bool command(u32 c, const std::vector<std::pair<u8, u8> > &rec)
	{
		if (pending && on("X15")) {
			emit(Event(Event::CANCEL, 0, 0, 0, pending == PEND_REPLAY ? "replay" : "stop"));
			pending = NONE;
			pending_cue.reset();
		}
		int const slot = effective();
		const Pack *pack = slot ? &slots[slot].pack : nullptr;
		// X12: a recording a fade-deferred switch left playing in another slot.
		int const left = is_playing && playing.slot != slot ? playing.slot : 0;
		if (c >= proto->control_start) {
			if (left && on("X12")) control(slots[left].pack.proto.verb(u16(c)), rec);   // X4 still reaches it
			else if (pack) control(pack->proto.verb(u16(c)), rec);
			else if (cue && on("X4")) {
				for (std::map<int, Admitted>::iterator s = slots.begin(); s != slots.end(); ++s) {
					if (failed.count(s->first)) continue;
					int const v = s->second.pack.proto.verb(u16(c));
					if (v == VERB_STOP || v == VERB_FADE_OUT || v == VERB_MASTER_FADE) { cue->live = false; break; }
				}
			}
			return true;
		}
		if (left && on("X12") && is_song(c)) stop("switch");   // X12: the deferred switch applies at the next song
		Row const r = row(slot, c);
		if (!slot) {
			if (is_song(c)) cue = std::make_shared<Cue>(c, rec, false);
			return true;
		}
		int kind = r.kind;
		if (!on("X2") && kind == RELEASE) kind = LEAVE;
		if (kind == REPLACE || kind == OVERLAY) {
			if (same_track(slot, r)) emit(Event(Event::CONTINUE, slot, c, r.offset));   // X19: the cue stays
			else {
				start(slot, c, r);
				cue = std::make_shared<Cue>(c, rec, r.blocks() && on("X1"));
			}
		} else if (kind == RELEASE || kind == STOP) {
			stop(kind_name(kind));
			if (kind == RELEASE) cue = std::make_shared<Cue>(c, rec, false);
			else cue.reset();
		} else if (on("X2") && is_song(c)) {
			cue = std::make_shared<Cue>(c, rec, r.blocks() && on("X1"));   // leave or block: still the current cue
		}
		return !(r.blocks() && on("X1"));
	}

	// X19: the row already playing in this slot, not fading and not ended.
	bool same_track(int slot, const Row &r) const
	{
		return on("X19") && is_playing && playing.slot == slot && playing.row.offset == r.offset && !fading
			&& level == UNITY && !(playing.total && playing.frames >= playing.total);
	}

	void control(int verb, const std::vector<std::pair<u8, u8> > &rec)
	{
		if (!on("X4")) return;
		if (verb == VERB_STOP) {
			stop("control");
			cue.reset();
		} else if (verb == CONTROL_HOLD) {
			held = true;
		} else if (verb == CONTROL_RESUME) {
			held = false;
			resume_due = true;
		} else if ((verb == VERB_FADE_OUT || verb == VERB_FADE_KEEP || verb == VERB_MASTER_FADE) && is_playing) {
			start_fade(verb, rec);
		} else if (verb == VERB_RESTORE && is_playing) {
			int const frames = on("F1") ? RESTORE_FRAMES : 0;
			fading = true;
			Fade f = { verb, UNITY, frames, level, frames };
			fade = f;
			emit(Event(Event::FADE, verb, UNITY, frames));
			if (frames == 0) finish_fade();
		}
	}

	void start_fade(int verb, const std::vector<std::pair<u8, u8> > &rec)
	{
		const Protocol &p = *proto;
		std::map<u8, u8> values;
		for (size_t i = 0; i < rec.size(); ++i) values[rec[i].first] = rec[i].second;
		s64 word = 0;
		if (p.off_arg_lo) word = s64(values.count(p.off_arg_hi) ? values[p.off_arg_hi] : 0) << 8 | (values.count(p.off_arg_lo) ? values[p.off_arg_lo] : 0);
		word = std::max<s64>(word, 1);             // an argument of 0 counts as 1
		s64 const c1 = p.c1, c2 = p.c2;
		s64 frames = 0;
		if (p.fade_law == FADE_ANTHOLOGY) frames = c1 / word;
		else if (p.fade_law == FADE_HSF2) frames = std::max<s64>(1, c1 / word) * c2;
		else if (p.fade_law == FADE_NG_MAKOTO) frames = c2 + c1 / word;
		else if (p.fade_law == FADE_FIXED) frames = c1;
		int target = 0;
		if (verb == VERB_FADE_KEEP && p.fade_law == FADE_ANTHOLOGY && p.off_arg_byte)
			target = std::min<int>(UNITY, values.count(p.off_arg_byte) ? values[p.off_arg_byte] : 0);
		if (!on("F1")) { frames = 0; target = 0; }
		fading = true;
		Fade f = { verb, target, frames, level, frames };
		fade = f;
		emit(Event(Event::FADE, verb, target, frames));
		if (frames == 0) finish_fade();
	}

	void finish_fade()
	{
		Fade const f = fade;
		fading = false;
		level = f.target;
		if (level == 0 && (f.verb != VERB_FADE_KEEP || !on("F1"))) {
			stop("faded");
			if (cue) cue->live = false;
		}
	}

	// X18: a machine reset. The host starts again on the same admitted slots;
	// failed slots return. Device::reset keeps the selection.
	void reset()
	{
		std::set<int> const lost = failed;
		Launcher const l = launcher;
		std::map<int, Admitted> const s = slots;
		init(l, s);
		if (!on("X18")) failed = lost;
	}

	// -------------------------------------------------------- host events --
	void select(int key)
	{
		selected = key;
		if (!(paused || held) || !on("X9")) apply();
	}

	void pause(bool value)
	{
		paused = value;
		if (!value) resumed();
	}

	void settle()
	{
		deliver();
		if (resume_due) {
			resume_due = false;
			resumed();
		} else try_pending();
	}

	void resumed()
	{
		if (is_playing && !on("X10")) { Playing p = playing; start(p.slot, p.command, p.row); }
		apply();
		try_pending();
	}

	// R1: an audio page CRC failed while reading `slot`.
	void page_fail(int slot)
	{
		if (failed.count(slot)) return;
		int const before = effective();
		failed.insert(slot);
		emit(Event(Event::FAILED, slot));
		if (before == slot && on("X17")) switch_to(slot, 0);
		else if (before == slot) stop("failed");
	}

	// A renderer reached the end of a one-shot (hosts with clock_ends off).
	void recording_ended()
	{
		if (!is_playing) return;
		u32 const command = playing.command;
		stop("end");
		if (cue && cue->command == command && on("X5")) cue->live = false;
	}

	void apply()
	{
		if (selected == applied) return;
		int const old = effective();
		applied = selected;
		switch_to(old, effective());
		deliver();
	}

	void switch_to(int old, int now)
	{
		emit(Event(Event::SWITCH, old, now));
		if (old == now) return;
		bool const busy = is_playing && (fading || level != UNITY);
		if (busy && on("X12")) return;
		CuePtr c = cue;
		if (!c || !c->live) {
			stop("switch");
			return;
		}
		Row const r = row(now, c->command);
		if (r.plays()) {
			if (!c->blocked && r.blocks()) {
				u16 const native = slots[now].pack.directory.native_stop;
				if (!native || !on("X14")) {
					stop("switch");
					return;
				}
				stop("switch");
				inject(PEND_STOP, c, native, now);
				return;
			}
			if (on("X11")) start(now, c->command, r);
			c->blocked = r.blocks();
			return;
		}
		stop("switch");
		if (c->blocked && on("X6")) {
			const Directory *d = old ? &slots[old].pack.directory : dir;
			if (d->replay != REPLAY_NONE) inject(PEND_REPLAY, c, 0, 0);
		}
	}

	void inject(int kind, const CuePtr &c, u16 native, int slot)
	{
		pending = kind;
		pending_cue = c;
		pending_stop = native;
		pending_slot = slot;
		try_pending();
	}

	void try_pending()
	{
		if (!pending) return;
		if (on("X9") && (paused || held)) return;
		if (on("X8") && !idle()) return;
		int const kind = pending;
		CuePtr const c = pending_cue;
		pending = NONE;
		pending_cue.reset();
		const Protocol &p = *proto;
		if (kind == PEND_REPLAY) {
			if (byte) show(u8(c->command));
			else {
				std::vector<std::pair<u8, u8> > writes;
				if (on("X7")) writes = c->record;
				else for (u8 o = 0; o < 32; ++o) if (o != p.off_handshake) writes.push_back(std::make_pair(o, shadow[o]));
				writes.push_back(std::make_pair(p.off_handshake, p.handshake_pending));
				write(writes);
			}
			c->blocked = false;
			emit(Event(Event::REPLAY, c->command));
		} else {
			u16 const native = pending_stop;
			int const now = pending_slot;
			if (byte) show(u8(native));
			else {
				std::vector<std::pair<u8, u8> > writes;
				if (p.off_cmd_hi) writes.push_back(std::make_pair(p.off_cmd_hi, u8(native >> 8)));
				writes.push_back(std::make_pair(p.off_cmd_lo, u8(native & 0xff)));
				writes.push_back(std::make_pair(p.off_handshake, p.handshake_pending));
				write(writes);
			}
			emit(Event(Event::NATIVE_STOP, native));
			start(now, c->command, row(now, c->command));
			c->blocked = true;
			deliver();
		}
	}

	void write(const std::vector<std::pair<u8, u8> > &writes)
	{
		Event e(Event::INJECT);
		for (size_t i = 0; i < writes.size(); ++i) {
			shadow[writes[i].first & 31] = writes[i].second;
			e.writes.push_back(std::make_pair(base + writes[i].first, writes[i].second));
		}
		emit(e);
		if (poke)
			for (size_t i = 0; i < writes.size(); ++i) poke(base + writes[i].first, writes[i].second);
	}

	void show(u8 value)
	{
		int const frames = dir->replay_frames ? dir->replay_frames : 1;
		presenting = true;
		present_value = value;
		present_frames = frames;
		emit(Event(Event::PRESENT, value, frames));
	}

	void frame()
	{
		++frame_no;
		if (presenting && --present_frames <= 0) presenting = false;
		if (paused) return;
		if (fading) {
			if (--fade.left <= 0) finish_fade();
			else {
				s64 const done = fade.total - fade.left;
				level = int(fade.start + floordiv((fade.target - fade.start) * done, fade.total));
			}
		}
		if (is_playing && !held) {
			++playing.frames;
			if (playing.total && playing.frames >= playing.total) {
				u32 const command = playing.command;
				stop("end");
				if (cue && cue->command == command && on("X5")) cue->live = false;
			}
		}
		try_pending();
	}

	// F2: the frame level as a Q15 render target.
	s32 target() const { return s32(level) * 1024; }
};

// ------------------------------------------------------------- Audio 1.x --
enum { PROBE = 0xFF0000, PORT = 0x680000, DEVICE_VERSION = 0x0101 };

class Device
{
public:
	Host *host = nullptr;
	bool armed = false, online = false;
	int phase = 0;
	u16 ram = 0, seq = 0;
	bool failed_select = false, lost = false;
	bool has_request = false;
	u16 request_key = 0;
	bool request_host = false;
	u16 query_cue = 0, result = 0;
	struct Snapshot { u16 caps; u32 avail; u16 active, pending, status; };
	bool has_published = false;
	Snapshot published;

	void init(Host &h)
	{
		host = &h;
		armed = h.launcher.ns != 0;
		online = false;
		phase = 0;
		ram = seq = 0;
		failed_select = lost = false;
		has_request = false;
		query_cue = result = 0;
		has_published = false;
		publish();
	}

	// A CPU data access to FF0000. Returns the value the CPU reads (reads only).
	// `answered` tells a host whether the device replaced the RAM word (4155,
	// 4421); otherwise the CPU reads its own RAM.
	u16 probe(bool write, u16 value = 0, int size = 2, bool *answered = nullptr)
	{
		if (answered) *answered = false;
		if (write && size == 2) ram = value;
		if (!armed) return ram;
		if (size != 2) { phase = 0; return ram; }
		static const bool want_write[4] = { true, true, false, false };
		static const u16 want_value[4] = { 0x4350, 0x2B3F, 0, 0 };
		int const p = phase < 4 ? phase : 3;
		if (write != want_write[p] || (write && value != want_value[p])) {
			phase = (write && value == 0x4350) ? 1 : 0;
			return ram;
		}
		++phase;
		if (write) return ram;
		if (answered) *answered = true;
		if (phase == 3) return 0x4155;
		online = true;
		if (on("D1")) armed = false;
		else phase = 0;
		return 0x4421;
	}

	// D13: the device offers only device slots; host-menu entries after them
	// are the host's own, and ACTIVE or PENDING read FFFE for one.
	bool offered(int slot) const { return size_t(slot) <= host->launcher.device_slots() || !on("D13"); }
	u16 host_choice(int key) const { return key == 0xFFFF || offered(key) ? u16(key) : u16(0xFFFE); }

	Snapshot snapshot() const
	{
		Host const &h = *host;
		u32 avail = 1;
		bool companion = false;
		for (std::map<int, Admitted>::const_iterator s = h.slots.begin(); s != h.slots.end(); ++s) {
			if (!offered(s->first)) continue;
			bool const healthy = !h.failed.count(s->first);
			if (healthy || !on("D5")) avail |= u32(1) << s->first;
			if (healthy && s->second.pack.companion) companion = true;
		}
		Snapshot r;
		r.caps = h.launcher.slots.empty() ? 0 : 7;
		if (companion && on("D9")) r.caps |= 8;   // D9
		if (!on("D3")) r.caps = 7;
		r.avail = avail;
		r.active = host_choice(h.effective());
		r.pending = has_request ? request_key : 0xFFFF;
		if (h.selected != h.applied) r.pending = u16(h.selected);
		r.pending = host_choice(r.pending);
		r.status = u16(1 | (r.pending != 0xFFFF ? 2 : 0) | (failed_select ? 4 : 0) | (lost ? 8 : 0) | (avail == 1 ? 16 : 0));
		if (!on("D6")) r.status &= 3;
		return r;
	}

	void publish()
	{
		Snapshot const s = snapshot();
		if (!has_published || s.caps != published.caps || s.avail != published.avail || s.active != published.active
			|| s.pending != published.pending || s.status != published.status) {
			published = s;
			has_published = true;
			seq = u16(seq + 2);
			if (!seq) seq = 2;
			if (!on("D4")) seq |= 1;
			if (on("D7")) result = 0;
		}
	}

	u16 read(u32 offset, int size = 2) const
	{
		if (size != 2) return 0xFF;
		if (!online && on("D2")) return 0xFFFF;
		Snapshot const &s = published;
		switch (offset) {
		case 0x00: return 0x4350;
		case 0x02: return on("D3") ? DEVICE_VERSION : 0x0100;
		case 0x04: return s.caps;
		case 0x06: return on("D3") ? host->launcher.ns : 0x5401;
		case 0x08: return seq;
		case 0x0A: return u16(s.avail >> 16);
		case 0x0C: return u16(s.avail & 0xFFFF);
		case 0x0E: return s.active;
		case 0x10: return s.pending;
		case 0x12: return s.status;
		case 0x18: return query_cue;
		case 0x1A: return result;
		default: return 0;
		}
	}

	void write(u32 offset, u16 value, int size = 2)
	{
		if (size != 2 || (!online && on("D2"))) return;
		if (offset == 0x14) {
			if (has_request && request_host && on("D8")) return;
			has_request = true;
			request_key = value;
			request_host = false;
		} else if (offset == 0x16) {
			query_cue = value;
			result = lookup(value);
		}
	}

	u16 lookup(u16 cue) const
	{
		Host const &h = *host;
		if (has_request || h.selected != h.applied) return 0;
		int const slot = h.effective();
		return (slot && h.row(slot, cue).plays()) ? 3 : 2;
	}

	void host_select(int key)
	{
		has_request = true;
		request_key = u16(key);
		request_host = true;
	}

	// The key a host menu shows as selected: a host selection not yet
	// applied, otherwise the selection.
	int shown() const { return (has_request && request_host) ? int(request_key) : host->selected; }

	// X18: a machine reset of the host and the device. The media-lost bit
	// clears and the detector re-arms. The selection stays: a key other than
	// the launcher's default is selected again at the first frame.
	void reset()
	{
		int const key = shown();
		bool const was_lost = lost;
		host->reset();
		init(*host);
		if (!on("X18")) {
			lost = was_lost;
			publish();
		}
		if (key != host->selected) host_select(key);
	}

	// Once per video frame: apply the queued selection, then publish.
	void frame()
	{
		Host &h = *host;
		if (has_request) {
			u16 const key = request_key;
			bool const from_host = request_host;
			has_request = false;
			bool const entry = from_host && !offered(key) && h.slots.count(key) && !h.failed.count(key);
			if (key <= 31 && (key == 0 || (published.avail >> key & 1) || entry)) {
				failed_select = false;
				if (key != h.selected) h.select(key);
			} else if (!from_host) failed_select = true;
		}
		if (!h.failed.empty() && !lost) lost = true;
		h.frame();
		publish();
	}
};

} // namespace cpsplus2
