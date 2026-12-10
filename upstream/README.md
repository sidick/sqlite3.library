# Upstream findings (not yet filed)

Bugs found in other people's software while testing `sqlite3.library`. This project does not patch
them, so each is written up here, to be investigated further and then filed with its maintainer.

| File | Software | Finding |
|---|---|---|
| `scsi-device-write-errors.md` | ROM `scsi.device` 37.64, 40.12, 47.4 | a `CMD_WRITE` the drive fails is reported as done |
| `sfs-flush.md` | SmartFilesystem 1.279 | superseded: the lost errors were the device's (above) |
| `pfs3-flush.md` | pfs3aio 19.2, 26.0 beta | superseded: the lost errors were the device's (above) |

FFS 40's flush, which doesn't wait for the disk, is known and fixed in V43 (`docs/durability.md`).
It is not written up here.

Reproduction: `devprobe.c` sends one kind of request straight to the device, and `run-devprobe.sh`
runs it under Copperline with that block failing (`REQ`, `MACHINE`, `ACTION`; see the script's header).
`flushprobe.c` goes through a file system,
and `run-flushprobe.sh` runs it under Copperline with a disk fault injected (`TARGET=copperhf` for a
device that reports write errors). It needs the disk image that `research/phase0/fs-matrix.sh` builds.
