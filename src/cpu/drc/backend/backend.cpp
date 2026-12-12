// The host's backend: the one place that knows which there is.
#include "backend.h"
#include "x64/x64.h"

#include <stdlib.h>

namespace drc {

void Options::read_env()
{
	if (getenv("FBNEO_DRC_NO_SCRATCH_POOL")) scratch_pool = false;
	if (getenv("FBNEO_DRC_NO_SLOT_CACHE")) slot_cache = false;
	if (getenv("FBNEO_DRC_NO_COLD")) cold_paths = false;
	if (getenv("FBNEO_DRC_NO_FOLD_OFFSET")) fold_offsets = false;
	if (getenv("FBNEO_DRC_NO_CYCLE_REG")) cycle_reg = false;
	if (getenv("FBNEO_DRC_NO_CTX_REG")) context_reg = false;
}

Backend* create_native_backend(CodeCache& cache)
{
#if defined(DRC_X64)
	Backend* b = new x64::Backend(cache);
	b->options.read_env();
	return b;
#else
	(void)cache;
	return NULL;
#endif
}

bool has_native_backend()
{
#if defined(DRC_X64)
	return true;
#else
	return false;
#endif
}

} // namespace drc
