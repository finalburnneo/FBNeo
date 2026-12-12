# =============================================================================
# The dynamic recompiler framework (see src/cpu/drc): C++03, in its own static
# library; the cores talk to it through plain headers.
# =============================================================================

drc_sources = files(
    'core/ir.cpp',
    'core/builder.cpp',
    'core/opt.cpp',
    'backend/irinterp/irinterp.cpp',
)

# C++03 where the compiler has the mode (MSVC's oldest is C++14)
drc_options = []
if cpp.get_id() != 'msvc'
    drc_options += ['cpp_std=c++03']
endif

drc_lib = static_library(
    'drc',
    drc_sources,
    include_directories: include_directories('.'),
    override_options: drc_options,
)
