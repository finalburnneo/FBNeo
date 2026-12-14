# src/cpu/drc: a dynamic recompiler framework

A small framework for recompiling guest CPU code into host code, with no
external dependencies:

- `core/`: the IR (linear SSA, 16-byte instructions), the `Builder` that emits
  it while folding constants and numbering values, the optimizer (dead guest
  stores and values), and `eval.h`, the meaning of every pure operation.
- `dsl/`: the DSL frontends are written in: typed IR values (`V32`, `V64`,
  `Bool`...) whose operators emit IR, guest registers bound to the core's own
  variables, memory spaces, helpers (C functions callable from a block), and
  a decoder built from bit patterns.
- `backend/backend.h`: what a runtime sees of the native code generator,
  whatever the host: `drc::Backend` (compile a block, run it, link its exits,
  answer the mirror's faults), its options and counters, and
  `create_native_backend()`, which gives this host's backend, or NULL where
  there is none. A runtime declares what its guest's state is (`Roles`: the
  cycle count and limit, the state used the most, a memory base, the
  mirror); where each lives in the generated code, and the code generation
  switches (`Options`, from the `FBNEO_DRC_NO_*` variables), are the
  backend's. Only `backend/backend.cpp` knows which backends exist; no
  frontend includes one.
- `backend/x64/`: the x86-64 code generator (register allocation, inline
  memory paths through the core's page tables or caches, block chaining, the
  slow paths in cold code). It compiles to nothing on other hosts.
- `backend/irinterp/`: an interpreter of the IR, for hosts without a native
  backend.
- `runtime/`: the code cache (executable memory near the program's image, so
  that generated code reaches the cores' variables with 32-bit
  displacements), fast memory (`mirror.h`, `fast_memory.h`, below), the
  messages (`log.h`, below), and, built with `DRC_DEV_TOOLS` only, tools
  for finding bugs and slow code: a crash report, a sampling profiler, the
  pieces the cores' fuzz tests share (below). `drc_sample.h` samples a whole
  run from anywhere (plain C++03, for the cores and the frontends).
- `test/`: a self-test of the framework with no cpu core (below); in the
  emulator, with `DRC_DEV_TOOLS` only.
- `frontends/mips3/`: MIPS III and MIPS IV (R4600, VR5500). It translates the
  blocks of the MIPS3 core's cached interpreter (`src/cpu/mips3/mips3.cpp`),
  which it is given through `src/cpu/mips3/mips3_drc.h`, so blocks, cycle
  counts and idle skipping stay the interpreter's. A frontend belongs to its
  core: it builds with it (in meson, in the cpu library, not the framework's)
  and speaks the emulator's types (`UINT32`, `UINT64`: `burnint.h`) to it.
  The rest of the framework builds on its own, without the emulator's
  headers, and has its own (`u32`, `u64`: the same types).
- `drc_burn.h`: the emulator's side, the same for every core with a
  recompiler (after `burnint.h`): whether a run takes the recompiler
  (`DrcUse`, below), the sink that sends the messages to `bprintf()`, and
  the development tools' trace file.

It builds on every target. The MIPS3 core uses it when the build defines
`MIPS3_FBDRC` for it (the makefiles, meson and the VS2026 project do), and
`bBurnUseRecompiler` asks for it (in the win32 frontend: Misc > Options >
"Use the CPU recompiler when supported", off by default): the core checks
before each run, so it may change while a game runs. `FBNEO_DRC=1` / `0`
overrides it, without changing the setting. A driver whose game the
recompiler gets wrong keeps the interpreter with `Mips3UseRecompiler(false)`,
whatever the setting and `FBNEO_DRC` say (`DrcUse` in `drc_burn.h` decides,
in that order). Without the setting or `FBNEO_DRC=1`, the core is
its plain interpreter, with the same results as before. On a host without
a backend (elsewhere than on x86-64) `Mips3DrcInit()` says so and sets up
nothing: the interpreter runs.

## Messages

The framework opens no files and writes nothing on the console itself. Its
messages (`drc::log()`, `runtime/log.h`) go, a line at a time, to the
sink a core installs with `DrcSetLogSink()` (`drc_log.h`); with none they
are dropped. The MIPS3 core's sink is `bprintf()`: the messages show in the
log of a debug build (win32) and on the console (SDL), and a release win32
build drops them. `test/drc_selftest_main.cpp` prints them on stdout.

## Development tools

The tools that write files or take over the process (the crash report, the
sampler, the fuzz tests, the MIPS3 dumps and trace: below) are built only
when `DRC_DEV_TOOLS` is defined, which no build does by default. With
make, `DRC_DEV_TOOLS=1` (make does not track the flag: touch
`src/cpu/drc` and `src/cpu/mips3` when it changes); with meson,
`-Ddrc_dev_tools=true`; in the VS2026 project, `DRC_DEV_TOOLS` in the
preprocessor definitions of `mips3.cpp` and of the files of `src/cpu/drc`.
Without it the `FBNEO_...` variables of those tools do nothing.

## Self-test

`test/drc_selftest.cpp` writes a toy guest in the DSL (eight registers, a
flag, byte-addressed memory, helpers, branches, single floats), and runs
random programs of it on a plain C++ reference and on the framework, from
the same state, comparing everything after: the block as built and
optimized, on the IR interpreter and, on a host with a backend, natively in three
configurations of the backend's options (the defaults; the context
register with every slot in a host register; all off). The reference does
floating point through `eval.h`, as the framework does, so a few results
known beforehand (1 + 2 = 3, an overflow to infinity, a signed
overflow...) check `eval.h` itself. It also checks the decoders against a
linear search of their tables, that `check_isa` refuses bad tables, and
the system's side of fast memory: shared memory, views of it in a mirror,
and faults sent on by the handler (code made to fault on purpose). And,
with `DRC_DEV_TOOLS`, the sampler: its own thread sampled while it spins (on x86-64, in code of its
own, where nearly every sample must land), then the report.

The report ends with a checksum of the final states: builds of one seed on
one kind of host give the same one (hosts differ in which NaN an operation
on two NaNs gives). Then, for each configuration of the backend, the
blocks compiled, the spills, the slots kept in host registers and the cold
code written; and what the mirror and sampler tests covered ("none on this
host": no mirrors there, or a Windows older than 10 1803; no sampler but on
Windows, or without `DRC_DEV_TOOLS`).

What the toy does not reach yet: vector operations, host memory, 64-bit
slots, double floats and the conversions, indirect exits, sync records,
exposed slots and the page tables; natively, also guards, links between
blocks, the jump table, the cycle register, the default slot cache (which
keeps slots in registers only in blocks that loop to themselves), and the
backend's accesses through a mirror (they need a page cache). The crash
report is not tested: once installed it stays for the whole process.

`drc::selftest(sink, seed, programs)` returns the number of failures and
hands its report to the sink, a line at a time (NULL: none); the
program `test/drc_selftest_main.cpp` runs it (`meson test drc_selftest`, or
any build of the framework's sources with that file and `DRC_SELFTEST`
defined). A development tool: the emulator has it with `DRC_DEV_TOOLS`
only. A core calls it before it sets its mirror's fault handler: the test
sets its own, then clears it. In the emulator, with `DRC_DEV_TOOLS`,
`FBNEO_DRC_SELFTEST=seed[,programs]` (or `1`) runs it when the MIPS3
recompiler starts (the defaults: seed 1, 100000 programs), with the report
in the core's messages (above).
Under a debugger, its faults made on purpose show as first-chance access
violations.

## Fast memory

On 64-bit Windows 10 (1803) and later, on x86-64, a guest's 4GB address
space can have a mirror in the host's (`runtime/mirror.h`): a reserved range
whose 4KB pages each show a page of the guest's plain memory, read-only or
read-write, or nothing, with guard bytes on each side. Only memory from
`shared_alloc()` can show there (a section, which may be mapped more than
once), so a core allocates the memory it wants seen with it. Elsewhere
`shared_alloc()` gives NULL and `Mirror::init()` fails: the core keeps its
own memory and the page caches.

A runtime uses it through `runtime/fast_memory.h`: `FastMemory::start()`
reserves the mirror with the guard the backend's accesses need
(`Backend::mirror_guard()`), hands its base to the backend (`Roles::mirror`,
`Roles::memory_base`: in a register, R15 on x86-64) and installs the fault
handler. An access through a space's page cache then tests its alignment and
is made at `[base + address]`. A page the mirror doesn't show faults; the
handler gets the faulting address and pc (Rip, or Pc on ARM64), finds the
access with `Backend::fault_site()` and sends the code to its slow path,
which may show the page. An access that keeps faulting on one page (a
device) is patched with `Backend::patch_site()` to go through the page cache
from then on. What shows, and when it is taken back or made read-only
(translation changes, code on a page, write tracking), is the core's to
decide (`FastMemory::mirror()`). `FBNEO_DRC_NO_MIRROR=1` turns it off, for
any runtime.

The MIPS3 core shows a virtual page as its page caches fill for it (16
pages at once, as one view, when they can), and the translation (TLB), the
map (`mips3_page_mapped`), code on a page and the write tracking take back
or lower what no longer holds, page by page. Only the memory a driver
allocates with `Mips3AllocRam()` can show (the main RAM of kinst and of the
Sega Y2 board); with none, the mirror stays off
and native code goes through the page caches.

## Tools

Built with `DRC_DEV_TOOLS` only (above).

- `runtime/crash_report.h`: on an access violation or an illegal
  instruction, the host registers, the image offsets of the faulting address
  and of what looks like return addresses on the stack, then what each
  recompiler that registered (`DrcCrashReportAdd`) knows of the address.
  `FBNEO_DRC_CRASH_REPORT=1` installs it (`DrcCrashReportCheckEnv`, from a
  runtime's init); `FBNEO_DRC_CRASH_DUMP=path` also writes the block's IR
  and native code (`DrcCrashDump`). The faults of fast memory are not
  crashes. Windows; full registers on x86-64.
- `runtime/sampler.h`: a thread stops the profiled one every few hundred
  microseconds and notes where it was; the report counts the samples by
  range named by the caller (the blocks of generated code), else by function
  of the program (from the linker's map file, MSVC `/MAP`), else by module.
  `drc_sample.h` (`DrcSampleStart`, `DrcSampleStop`) does it for a whole run.
  Windows only.
- `runtime/fuzz_core.h`: what a core's fuzz test (its recompiler against its
  interpreter on random code) shares with the others: the
  `FBNEO_DRC_FUZZ...` switches, random values, the log of the handlers'
  accesses, the comparisons, crash guards and the summary. Header only.

## C++03

Everything here builds as C++03 (and as any later standard), so that the
oldest compilers FBNeo supports can build it. What C++11 and later would have
given is spelled out instead (`core/c03.h`):

- Scoped enumerations are a struct holding a byte, with the enum `E` inside:
  `Type::I32`, `Op::Add` read as before and convert to and from `E`. A
  template parameter, or a cast from an integer, names the enum itself
  (`template <Type::E T>`, `Type::E(n)`).
- `static_assert` is `DRC_STATIC_ASSERT`; `[[nodiscard]]` is `DRC_NODISCARD`
  (a warning on GCC and Clang); `thread_local` is `DRC_THREAD_LOCAL` on a
  pointer to the object (C++03 thread locals are plain data).
- The DSL's operators choose their operands with `meta::enable_if` in the
  result type; what differs between a DSL operand and a C++ integer is a
  partial specialization on `traits<X>::dsl`.
- Helpers take 0 to 6 arguments: `helper.h` and `Frontend::call()` have one
  overload per count, generated by macros.
- Function objects passed to templates (`for_each_operand`) are types at
  namespace scope.
- An ISA table is checked when its decoder is built (at init, not at compile
  time): a table with a bad pattern, or two patterns matching one opcode,
  stops the program there with the entry named.

`g++ -std=c++03 -pedantic` builds every file without a warning (but
`-Wlong-long`: `long long` is everywhere in FBNeo).

## Testing the MIPS3 recompiler

With `DRC_DEV_TOOLS` only: `FBNEO_MIPS3_TRACE`, `FBNEO_DRC_ALTERNATE`,
`FBNEO_DRC_FUZZ`, `FBNEO_DRC_DUMP`, `FBNEO_DRC_CODE_DUMP` and
`FBNEO_DRC_SAMPLE`.

- `FBNEO_MIPS3_TRACE=file`: the core's state after every `mips3_run()`
  slice. A run with the interpreter (`FBNEO_DRC=0`) and one with the
  recompiler (`FBNEO_DRC=1`) must give the same file, from the same saved
  state (NVRAM and the rest in `config/games`, which a clean exit writes).
  `FBNEO_DRC_ALTERNATE=n`: the two take turns, n slices each (the switch
  the setting makes while a game runs); the same file again.
- `FBNEO_DRC_FUZZ=seed[,cases[,length[,branch%]]]`, with a MIPS3 driver
  (kinst): random code run by the interpreter and by the recompiler from the
  same state, compared; `FBNEO_DRC_FUZZ_VR5500=1` tests the cpu as a VR5500
  (`src/cpu/mips3/mips3_drc_fuzz.inc`, `runtime/fuzz_core.h`).
- `FBNEO_DRC_PROFILE`: at exit, in the core's messages, where the blocks
  ran and why the others did not, the instructions left to the interpreter's handlers, the busiest
  blocks. `FBNEO_DRC_DUMP=file` writes the IR of each block,
  `FBNEO_DRC_CODE_DUMP=file` its native code, `FBNEO_DRC_SAMPLE=file`
  where the time goes (Windows), `FBNEO_DRC_HOT=n` translates a block at its
  n-th run (4).
- Switches that take a feature away, to find which one a bug is in (the
  backend's own are read by `create_native_backend()`, for any runtime):
  `FBNEO_DRC_NO_LINK`, `FBNEO_DRC_NO_DIRECT_LINK`, `FBNEO_DRC_NO_MIRROR`,
  `FBNEO_DRC_NO_COLD`, `FBNEO_DRC_NO_CYCLE_REG` (the cycle count in memory,
  not in R14), `FBNEO_DRC_NO_CTX_REG` (the guest registers RIP-relative, not
  from R13), `FBNEO_DRC_NO_FOLD_OFFSET`, `FBNEO_DRC_NO_SLOT_CACHE`,
  `FBNEO_DRC_NO_SCRATCH_POOL`; `FBNEO_DRC_STRESS_FLUSH=n` empties the code
  cache every n translations.