# SFS: writes, flushes and closes report success while every device write fails

Status: **superseded, not to be filed.** The write errors were lost in the ROM's `scsi.device`, not
here: see `upstream/scsi-device-write-errors.md`. On a device that reports them (`copperhf.device`),
SFS stops at the failed write with its own Retry/Cancel requester and never reports the flush done.
The text below is kept as it was written.

## Summary

Once the disk under an SFS volume starts failing writes, SmartFilesystem keeps returning success
for `Write()`, `ACTION_FLUSH` and `Close()`. It keeps sending writes to the device, every one fails,
and it never tells the caller. A program that writes a file and flushes it cannot find out that
nothing reached the disk.

## Version and setup

- SmartFilesystem 1.279 (23.12.2007), AmigaOS m68k, the binary from the archive's
  `AmigaOS3.x/L/SmartFilesystem`. SHA-256
  `c7dd174131035a0f5845be1076fb5c55642f6aa2125d4b5d8c029b141dcc8205`.
- Kickstart 3.1 (40.68, A1200), in the Copperline emulator: 68020, an IDE drive through the ROM's
  `scsi.device`.
- An RDB disk with an SFS partition (DosType `SFS\0`), built by `research/phase0/fs-matrix.sh`.

## How to reproduce

`upstream/flushprobe.c` does this 40 times on one file, logging each result on a host directory
that the failing disk doesn't affect. Requesters are turned off for the process (`pr_WindowPtr = -1`).

1. `Open(MODE_READWRITE)`, then `Seek` to the end.
2. `Write` 2048 bytes.
3. Send `ACTION_FLUSH` to the handler (`DoPkt` on the handle's `fh_Type`).
4. `Close`.

`upstream/run-flushprobe.sh` runs it under Copperline and injects the disk fault after the
device's 30th write. It prints the device's request counts every 10 ms next to the probe's log.

    WORK=<fs-matrix dir> FS=SFS0 MODE=error upstream/run-flushprobe.sh   # every write after the 30th fails, counted
    WORK=<fs-matrix dir> FS=SFS0 upstream/run-flushprobe.sh              # a power cut: every request fails

## What happens

With `MODE=error`, every device write after the 30th fails with "not ready" (IDE `ERR_ABRT`).
Copperline still counts each failed request. Excerpt; the trailing `-1 (0)` is the DOSTRUE result
and the `IoErr()` that followed it:

    t=3.10 errored:0  flushes:30 writes:30  | 5 write 2048 (0) flushing
    t=3.12 errored:3  flushes:30 writes:33  | 5 write 2048 (0) flushing flush -1 (0) close -1 (0)
    t=3.16 errored:8  flushes:30 writes:38  | 6 write 2048 (0) flushing flush -1 (0) close -1 (0)
    ...
    at 40 s: errored:178 flushes:30 writes:208
    39 write 2048 (0) flushing flush -1 (0) close -1 (0)

What the excerpt shows:

- All 40 iterations completed, and every `Write`, flush and `Close` returned success with
  `IoErr()` 0.
- 178 device writes failed. SFS went on sending writes, and every one failed.
- No requester was shown.

The device's flush count (`flushes`) is not SFS's `CMD_UPDATE`. Before the fault it equals the
write count on PFS3 and SFS alike, and on both it stops at the first failed write. So it follows
successful writes, in the ROM's `scsi.device` or in the emulator. It says nothing about whether SFS
asked for a flush.

With a power cut (`MODE=cut`) the results are the same: all 40 iterations succeed. (After a cut,
Copperline fails every request without counting it, so the counts freeze at the cut.)

## What was expected

Once a write to the device failed, the `Write`, flush or `Close` that depended on it should fail.
At the latest, the next `ACTION_FLUSH` on the volume should, with an `IoErr()` such as
`ERROR_SEEK_ERROR` or the device error. Either way the caller would learn that its data isn't on
the disk.

## Why it matters

SQLite, like any program that needs durability, relies on the flush. A transaction counts as
committed only once the flush before the commit has succeeded. In this project's power-cut test
(`tools/test-crash-on-amigaos.sh`, `docs/durability.md`), SFS sometimes lost the transaction being
committed at the cut. SQLite had reported that transaction committed, because SFS reported the flush
done. The database itself stayed consistent: SFS's metadata journal held, and only that last
transaction was lost. This happened in 0 to 2 of 13 cuts with `synchronous=EXTRA`, and 4 to 5 of 13
with `FULL`. If the flush had failed, the commit would have failed and been reported as failed.

## Before filing

- Try the latest SFS for 68k: whatever came after 1.279 on Aminet or in the AROS tree. Also check
  its source to see how a failed `CMD_WRITE` is meant to reach the caller.
- Find out whether SFS sends `CMD_UPDATE` at all on `ACTION_FLUSH`, and what the 3.1 ROM's
  `scsi.device` does with it (the device flush count above can't tell).
- Check whether the error code matters. These runs used IDE "abort" through the 3.1 ROM's
  `scsi.device`, so retry with `media` (`ERR_UNC`) and on a SCSI target (`MODE=error` plus a
  different `"code"` and target in the script).
- If possible, confirm on real hardware with a disk that fails, or a removable drive pulled
  mid-write.
- Find where SFS is maintained now, to know where to file this.
