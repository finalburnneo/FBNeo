// Executable memory for generated code: one region, allocated near the
// program's image so that code reaches the cores' variables and the helpers
// with 32-bit displacements, filled by bumping a pointer, emptied all at once.
// Its second half holds the cold code (the paths that seldom run), filled
// the same way: the code that runs stays dense in the instruction cache.
#pragma once

#include "../core/ir.h"

namespace drc {

class CodeCache {
public:
	explicit CodeCache(size_t size);
	~CodeCache();

	bool ok() const { return base_ != NULL; }
	u8* base() const { return base_; }
	u8* cursor() const { return base_ + used_; }
	// the room left: the less of the two halves'
	size_t free_bytes() const { return hot_free() < cold_free() ? hot_free() : cold_free(); }
	size_t hot_free() const { return half_ - used_; }
	void commit(size_t bytes);		// the code at cursor() is done
	u8* cold_cursor() const { return base_ + half_ + cold_used_; }
	size_t cold_free() const { return size_ - half_ - cold_used_; }
	void commit_cold(size_t bytes);	// the code at cold_cursor() is done
	void reset() { used_ = 0; cold_used_ = 0; }
	bool near_image() const { return near_; }

private:
	CodeCache(const CodeCache&);				// (not copied)
	CodeCache& operator=(const CodeCache&);

	u8* base_;
	size_t size_;
	size_t half_;
	size_t used_;
	size_t cold_used_;
	bool near_;
};

} // namespace drc
