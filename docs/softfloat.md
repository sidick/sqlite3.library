# Floating point

`sqlite3.library` does its own double arithmetic (`src/softfloat.c`) and needs nothing from the system
for it. GCC with `-msoft-float` turns every `double` operation into a call to libgcc's names
(`__adddf3`, `__muldf3`, `__ltdf2`, `__floatdidf`, `__fixdfsi` and so on), and the toolchain's C library
answers them with calls into `mathieeedoubbas.library`. That has two problems for SQLite:

- **It has no infinity or NaN.** An overflow saturates at the largest double. SQLite's `sum()` of values
  that overflow, a comparison, or the text of a result then differ from every other machine. Measured on
  Kickstart 3.1: `1.7976931348623157e308 * 2` gave `1.797e308` where IEEE gives `inf`, and a `sum()` over
  that column gave `0` where IEEE gives `inf`.
- **It has to be opened,** by every program that uses doubles, and again by the library. Opening a disk
  library inside another library's `Open` (which runs under `Forbid`) is an invitation to trouble.

`src/softfloat.c` gives IEEE 754 binary64 results bit for bit: round to nearest even, subnormals,
infinities, NaN, signed zero. The one exception is the *payload and sign of a NaN*: an invalid operation
(`inf - inf`, `0 * inf`, `0 / 0`) gives the canonical quiet NaN `0x7FF8000000000000`, and an operation
on a NaN gives that too, where hardware differs between machines (x86 sets the sign bit and propagates an
input's payload). SQLite turns a NaN into NULL, so it cannot show.

Implemented: division, multiplication, addition, subtraction, negation, the six
comparisons and the unordered test, conversions from and to 32- and 64-bit integers (to integers:
truncating, saturating, NaN as 0), and float to double. Integers only, no operation on `double`.

## How it is tested

`make test-softfloat` is a few seconds (1 million random pairs); `make test-softfloat-full` is the 667 million
below, which is the one to run after touching the code (`make test-host` also runs the 68k check when it can).

`make test-softfloat` builds the same file on the host as `sf_adddf3` and so on and compares each result
with the host's own arithmetic, bit for bit (a NaN need only be a NaN). 667 million checks: every pair
of 30 special values (zeros, subnormals, the smallest and largest normal, ones, infinities, NaNs, halves
and ties), then random pairs chosen to reach the corners: any bit pattern, subnormals, near the smallest
and largest normal, near one, few bits set, exponents one apart or equal (cancellation and ties), and
`a` against `-a`, `a` against `a` with its low bits flipped. Changing the rounding or the exponent of the
product makes tens of millions of checks fail.

The shipped object, as built for the 68k (`-O3`, `bfffo`, no 64-bit multiply), is checked separately,
because the host build does not exercise its code generation: `make test-softfloat-68k` has the host write
vectors with its own hardware (3.4 million: every operation and conversion) and runs
`test/softfloat_68k.c` on them under volamos. Zero failures.

On the Amiga the transcript of `test/abi_client.c`, which prints every double as its bits, is identical to
the host's on real Kickstart 3.1 with no `mathieeedoubbas.library` in `LIBS:`, and the sqllogictest
corpus passes (`tools/slt-amiga.sh`).

## Speed

Measured on Kickstart 3.1, an A1200 (68EC020, 14 MHz), 20,000 operations each:

| | system `mathieeedoubbas.library` | `softfloat.c` (-O3) |
|---|---|---|
| multiply and add, per pair | 125 µs | 324 µs |
| divide | 117 µs | 285 µs |

That is about 2.5 times slower than the
system library's hand-written assembly, in exchange for correct overflow and the independence above. It
matters only for statements that are mostly floating-point arithmetic; integer, text and index work does
not touch it. The obvious next step, if it is wanted, is assembly for the 68020 and up with the 32 x 32
-> 64 multiply and 64 / 32 divide, chosen at start-up (the 68060 has neither in hardware).

## What still uses the system math library

The shell's own code (SQLite's `shell.c`) calls `strtod`, `atof`, `floor` and `ceil` through libnix, so both
shells, the one that uses the library (`build/amiga/sqlite3`) and the static one (`build/amiga/sqlite3-static`),
open `mathieeedoubbas.library`, and are linked with `-lm`. The library, its other clients, the tests and the
sqllogictest runner do not (`strings` finds no reference in them), and `tools/test-lib-on-amigaos.sh` runs
them with no math library in `LIBS:`; it gives one only to the vbcc client and the shell.
