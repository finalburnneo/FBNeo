// Instruction decoding from bit patterns.
//
// A pattern lists the opcode bits from the most significant down, with spaces
// ignored: '0' and '1' are fixed bits, 'x' is a bit the decoder ignores, and
// any other lowercase letter is a field (its bits need not be contiguous).
//
//     "0011 nnnn mmmm 1100"   ADD Rm,Rn: n = bits 11..8, m = bits 7..4
//     "0000 xxxx x000 1000"   CLRT: bits 11..7 are ignored
//
// The table is checked when the decoder is built (width, characters, no two
// patterns matching the same opcode: a bad table stops the program there),
// and turned into a direct lookup table.
#pragma once

#include "../core/ir.h"
#include "../runtime/log.h"

#include <cstdlib>
#include <vector>

namespace drc {
namespace dsl {

struct Pattern {
	u32  fixed_mask;		// bits that must match
	u32  fixed_bits;
	u32  field[26];			// per letter a..z: the bits of that field
	int  width;
	bool valid;

	Pattern() : fixed_mask(0), fixed_bits(0), width(0), valid(true)
	{
		for (int i = 0; i < 26; i++) field[i] = 0;
	}
};

inline Pattern parse_pattern(const char* text)
{
	Pattern p;
	int width = 0;
	for (const char* s = text; *s; s++)
		if (*s != ' ' && *s != '_')
			width++;
	p.width = width;
	if (width == 0 || width > 32) {
		p.valid = false;
		return p;
	}

	int bit = width - 1;
	for (const char* s = text; *s; s++) {
		const char ch = *s;
		if (ch == ' ' || ch == '_')
			continue;
		const u32 b = u32(1) << bit;
		if (ch == '0' || ch == '1') {
			p.fixed_mask |= b;
			if (ch == '1')
				p.fixed_bits |= b;
		} else if (ch == 'x') {
			// ignored bit
		} else if (ch >= 'a' && ch <= 'z') {
			p.field[ch - 'a'] |= b;
		} else {
			p.valid = false;
		}
		bit--;
	}
	return p;
}

// Two patterns overlap when an opcode exists that both match.
inline bool patterns_overlap(const Pattern& a, const Pattern& b)
{
	return ((a.fixed_bits ^ b.fixed_bits) & a.fixed_mask & b.fixed_mask) == 0;
}

template <typename F>
struct Insn {
	const char* pattern;
	const char* syntax;			// disassembly: "{n}" prints a field
	void (F::*semantics)();
	u32 flags;
};

// -1 when the table is sound, otherwise the index of the first bad entry.
template <typename F, size_t N>
int check_isa(const Insn<F> (&isa)[N], int width)
{
	std::vector<u32> masks(N), bits(N);
	for (size_t i = 0; i < N; i++) {
		const Pattern p = parse_pattern(isa[i].pattern);
		if (!p.valid || p.width != width || isa[i].semantics == NULL)
			return int(i);
		masks[i] = p.fixed_mask;
		bits[i] = p.fixed_bits;
	}
	for (size_t i = 0; i < N; i++)
		for (size_t j = i + 1; j < N; j++)
			if (((bits[i] ^ bits[j]) & masks[i] & masks[j]) == 0)
				return int(j);
	return -1;
}

// a table that is not sound is a mistake in the frontend: it stops here
template <typename F, size_t N>
void require_isa(const Insn<F> (&isa)[N], int width)
{
	const int bad = check_isa(isa, width);
	if (bad >= 0) {
		drc::log(DRC_LOG_ERROR, "drc: ISA table entry %d (\"%s\"): a bad pattern, or two patterns match the same opcode", bad, isa[bad].pattern);
		abort();
	}
}

// pext: gathers the bits of mask from value, keeping their order
inline u32 extract_bits(u32 value, u32 mask)
{
	u32 out = 0;
	int k = 0;
	for (int bit = 0; bit < 32; bit++) {
		if (mask & (u32(1) << bit)) {
			if (value & (u32(1) << bit))
				out |= u32(1) << k;
			k++;
		}
	}
	return out;
}

// A field's bits, as the decoders extract them: a contiguous field (most of
// them) with a shift and a mask, any other bit by bit.
struct FieldExtract {
	u32 mask;			// in the opcode
	int shift;			// contiguous: opcode & mask >> shift; -1: extract_bits
	FieldExtract() : mask(0), shift(-1) {}
};

inline FieldExtract field_extract(u32 mask)
{
	FieldExtract f;
	f.mask = mask;
	if (mask == 0) {
		f.shift = 0;
		return f;
	}
	int s = 0;
	while (!(mask & (u32(1) << s)))
		s++;
	const u32 m = mask >> s;
	if ((m & (m + 1)) == 0)
		f.shift = s;
	return f;
}

inline u32 extract(const FieldExtract& f, u32 opcode)
{
	return f.shift >= 0 ? (opcode & f.mask) >> f.shift : extract_bits(opcode, f.mask);
}

// A decoded field is written to a member of the frontend.
template <typename F>
struct FieldBinding {
	char letter;
	int F::*member;
};

// Direct lookup for 16-bit instruction sets: one entry per opcode.
template <typename F>
class Decoder16 {
public:
	template <size_t N>
	void build(const Insn<F> (&isa)[N])
	{
		require_isa(isa, 16);
		entries_.clear();
		patterns_.clear();
		fields_.clear();
		table_.assign(0x10000, 0);
		for (size_t i = 0; i < N; i++) {
			const Pattern p = parse_pattern(isa[i].pattern);
			entries_.push_back(&isa[i]);
			patterns_.push_back(p);
			add_fields(p);
			// enumerate every opcode with the fixed bits set: walk the free bits
			const u32 free = ~p.fixed_mask & 0xffff;
			u32 sub = 0;
			do {
				table_[p.fixed_bits | sub] = u16(i + 1);
				sub = (sub - free) & free;
			} while (sub != 0);
		}
	}

	// the entry index, or -1
	int lookup(u16 opcode) const { return int(table_[opcode]) - 1; }

	const Insn<F>& entry(int index) const { return *entries_[index]; }

	template <size_t K>
	void bind_fields(F& frontend, int index, u16 opcode, const FieldBinding<F> (&fields)[K]) const
	{
		const FieldExtract* f = &fields_[size_t(index) * 26];
		for (size_t k = 0; k < K; k++)
			frontend.*(fields[k].member) = int(extract(f[fields[k].letter - 'a'], opcode));
	}

private:
	void add_fields(const Pattern& p)
	{
		for (int l = 0; l < 26; l++)
			fields_.push_back(field_extract(p.field[l]));
	}

	std::vector<FieldExtract> fields_;		// per pattern, per letter
	std::vector<u16> table_;
	std::vector<const Insn<F>*> entries_;
	std::vector<Pattern> patterns_;
};

// 32-bit instruction sets: the patterns by their top 6 bits (the primary
// opcode, on MIPS), then the first that matches (no two can: check_isa).
// Lookups happen while translating only.
template <typename F>
class Decoder32 {
public:
	template <size_t N>
	void build(const Insn<F> (&isa)[N])
	{
		require_isa(isa, 32);
		entries_.clear();
		patterns_.clear();
		fields_.clear();
		for (int t = 0; t < 64; t++)
			buckets_[t].clear();
		for (size_t i = 0; i < N; i++) {
			const Pattern p = parse_pattern(isa[i].pattern);
			entries_.push_back(&isa[i]);
			patterns_.push_back(p);
			for (int l = 0; l < 26; l++)
				fields_.push_back(field_extract(p.field[l]));
			// every value of the top bits the pattern lets through
			const u32 fixed = p.fixed_mask >> 26, bits = p.fixed_bits >> 26;
			for (u32 top = 0; top < 64; top++)
				if ((top & fixed) == bits)
					buckets_[top].push_back(int(i));
		}
	}

	int lookup(u32 opcode) const
	{
		const std::vector<int>& bucket = buckets_[opcode >> 26];
		for (size_t k = 0; k < bucket.size(); k++) {
			const int i = bucket[k];
			if ((opcode & patterns_[i].fixed_mask) == patterns_[i].fixed_bits)
				return i;
		}
		return -1;
	}

	const Insn<F>& entry(int index) const { return *entries_[index]; }

	template <size_t K>
	void bind_fields(F& frontend, int index, u32 opcode, const FieldBinding<F> (&fields)[K]) const
	{
		const FieldExtract* f = &fields_[size_t(index) * 26];
		for (size_t k = 0; k < K; k++)
			frontend.*(fields[k].member) = int(extract(f[fields[k].letter - 'a'], opcode));
	}

private:
	std::vector<FieldExtract> fields_;		// per pattern, per letter
	std::vector<int> buckets_[64];
	std::vector<const Insn<F>*> entries_;
	std::vector<Pattern> patterns_;
};

} // namespace dsl
} // namespace drc
