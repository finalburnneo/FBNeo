# =============================================================================
# The dynamic recompiler framework (see src/cpu/drc): C++03, in its own static
# library; the cores talk to it through plain headers.
# =============================================================================

drc_sources = files(
    'core/ir.cpp',
    'core/builder.cpp',
    'core/opt.cpp',
    'backend/irinterp/irinterp.cpp',
    'backend/backend.cpp',          # (this host's backend: see backend.h)
    'backend/x64/x64.cpp',          # (empty but on x86-64 hosts: see x64.h)
    'runtime/code_cache.cpp',
    'runtime/mirror.cpp',
    'runtime/fast_memory.cpp',
    'runtime/log.cpp',
    'runtime/crash_report.cpp',
    'runtime/sampler.cpp',
    'test/drc_selftest.cpp',
)
# (the frontends, src/cpu/drc/frontends, build with their cores: src/cpu/meson.build)

# C++03 where the compiler has the mode (MSVC's oldest is C++14)
drc_options = []
if cpp.get_id() != 'msvc'
    drc_options += ['cpp_std=c++03']
endif

# -Ddrc_dev_tools=true: the development tools (dumps, sampler, fuzz, trace)
drc_cpp_args = []
if get_option('drc_dev_tools')
    drc_cpp_args += ['-DDRC_DEV_TOOLS']
endif

drc_lib = static_library(
    'drc',
    drc_sources,
    include_directories: include_directories('.'),
    cpp_args: drc_cpp_args,
    override_options: drc_options,
)

# the framework's self-test, on its own: `meson test drc_selftest` (in the
# library it is built with the development tools only)
drc_selftest_sources = ['test/drc_selftest_main.cpp']
if not get_option('drc_dev_tools')
    drc_selftest_sources += ['test/drc_selftest.cpp']
endif
drc_selftest = executable(
    'drc_selftest',
    drc_selftest_sources,
    link_with: drc_lib,
    cpp_args: drc_cpp_args + ['-DDRC_SELFTEST'],
    override_options: drc_options,
    build_by_default: false,
)
test('drc_selftest', drc_selftest, args: ['1', '100000'], timeout: 300)    # (~20 s in a debug build)
