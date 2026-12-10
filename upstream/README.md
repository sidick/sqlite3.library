# Upstream findings (not yet filed)

Bugs found in other people's software while testing `sqlite3.library`. This project does not patch
them, so each is written up here, to be investigated further and then filed with its maintainer.

| File | Software | Finding |
|---|---|---|
| `sfs-flush.md` | SmartFilesystem 1.279 | `Write`, `ACTION_FLUSH` and `Close` report success while every device write fails |
| `pfs3-flush.md` | pfs3aio 19.2, 26.0 beta | `ACTION_FLUSH` reports success although device writes made during it failed |

FFS 40's flush, which doesn't wait for the disk, is known and fixed in V43 (`docs/durability.md`).
It is not written up here.

Reproduction: `flushprobe.c` is the guest program, and `run-flushprobe.sh` runs it under Copperline
with a disk fault injected. It needs the disk image that `research/phase0/fs-matrix.sh` builds.
