# Stack

## The problem

A program started from the Shell has 4 KB of stack unless its user raised it, and that is what most
clients will have. SQLite uses about that much for ordinary statements and far more for deeply nested
SQL. On AmigaOS there is no memory protection, so running out of stack corrupts whatever lies below it
instead of failing cleanly. (Seen in the first test on real AmigaOS: the same binary that passed under
volamos with a 256 KB stack hung on a real machine with the default one.)

So the library does not rely on the caller's stack. Entry points that can go deep check how much the caller
has left and, if it is under the library stack's size plus 16 KB, run the call on a stack the library
provides (128 KB unless set otherwise, below), using exec's `StackSwap()` (the technique AmiSSL uses). The
switch is written in assembly: GCC 16 has been seen to optimise away the stores that C versions of it
depend on (`src/lib_stack.c`). Callbacks a program gives SQLite (SQL functions, collations, virtual tables,
hooks) run on the same stack, and a library call made from one carries on there.

## How much is needed (measured)

`research/phase0/stackprobe.c` fills the free stack with a pattern before each statement and reports the
deepest byte touched; volamos's `--stack-report` agrees. Shipped configuration (3.55.0, `-Os`, expression
depth 200, compound select 50, JSON depth 50):

| Statement | Stack |
|---|---|
| Everything a person writes: create, insert, index, analyze, group by, sort, windows, joins up to 50 tables, update, delete, vacuum, integrity check, views, triggers, recursive triggers 1,000 deep, JSON | under 5 KB |
| Nested expression, parentheses or a long chain (264 bytes per level) | about 55 KB at 199 levels |
| Nested function calls (308 bytes per level) | about 66 KB at 199 levels |
| `OR`/`AND` chain (72 bytes per level) | about 15 KB at 199 levels |
| Views on views (344 bytes per level) | **71 KB at the limit** |
| `UNION ALL` chain (508 bytes per term) | about 25 KB at 49 terms |
| Nested JSON (88 bytes per level) | about 4 KB at 49 levels |

The worst single construct is 71 KB, so 128 KB leaves about 1.8 times that. The levels of two constructs do
add up (a view nested 199 deep whose body nests functions 199 deep would need about 137 KB), so a contrived
statement can still exceed the stack. No real SQL does.

## The setting

`ENV:sqlite3/stack` sets the size of the library's stacks: a number of bytes, or with `K` or `M` after it.
From the Shell (the directory has to be there first, and OS 3.1's `SetEnv` has no `SAVE`):

    MakeDir ENV:sqlite3 ENVARC:sqlite3
    SetEnv sqlite3/stack 512K
    Copy ENV:sqlite3/stack ENVARC:sqlite3/     ; to keep it after a reboot

(`MakeDir` complains about a directory that is already there; that is harmless, but in a script it
stops the lines after it unless `FailAt` is raised.)

It is for programs whose own callbacks need more than the 128 KB SQLite leaves them. Less than 128 KB is not taken (that is what SQLite itself needs at its compiled
limits), more than 4 MB is not taken, and a value that is not a size is ignored. If a stack of the size
set cannot be allocated, that call gets a 128 KB one instead (the next tries the size set again), and a
caller whose own stack is at least as big as what the library could give stays on its own. It is read once, when the
library starts (its first `OpenLibrary()`), so a change takes effect when the library is next loaded
(after `Avail FLUSH`, or a reboot). A missing `ENV:` counts as no setting, without a requester.
`test/stack_setting.c` measures the stack free in a callback, under volamos (`make test-abi-volamos`,
several values) and on Kickstart 3.1 (`tools/test-lib-on-amigaos.sh`).

## Why expression depth is 200

At 50, 12 of 26 sqllogictest scripts fail with "Expression tree is too large": machine-generated queries
chain `OR` far beyond that. At 100, 2 fail. At 200, none (and 500 and 1,000 pass too). 200 is the smallest
round value the corpus does not trip, and the stack above is what it costs.
