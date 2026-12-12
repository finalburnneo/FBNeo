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
  displacements), and fast memory (`mirror.h`, `fast_memory.h`, below).
- `test/`: a self-test of the framework with no cpu core (below).

No cpu core uses it yet: it builds on every target so that the first one
that does can rely on it.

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
and faults sent on by the handler (code made to fault on purpose).

The report ends with a checksum of the final states: builds of one seed on
one kind of host give the same one (hosts differ in which NaN an operation
on two NaNs gives). Then, for each configuration of the backend, the
blocks compiled, the spills, the slots kept in host registers and the cold
code written; and what the mirror test covered ("none on this host": no
mirrors there, or a Windows older than 10 1803).

What the toy does not reach yet: vector operations, host memory, 64-bit
slots, double floats and the conversions, indirect exits, sync records,
exposed slots and the page tables; natively, also guards, links between
blocks, the jump table, the cycle register, the default slot cache (which
keeps slots in registers only in blocks that loop to themselves), and the
backend's accesses through a mirror (they need a page cache).

`drc::selftest(out, seed, programs)` returns the number of failures; the
program `test/drc_selftest_main.cpp` runs it (`meson test drc_selftest`, or
any build of the framework's sources with that file). A core calls it before
it sets its mirror's fault handler: the test sets its own, then clears it.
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
