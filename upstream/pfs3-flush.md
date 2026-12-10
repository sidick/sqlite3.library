# PFS3 (pfs3aio): ACTION_FLUSH reports success although device writes made during it failed

Status: **superseded, not to be filed.** The write errors were lost in the ROM's `scsi.device`, not
here: see `upstream/scsi-device-write-errors.md`. On a device that reports them (`copperhf.device`),
PFS3 (19.2 and 26.0) stops at the failed write with its own Retry/Cancel requester and never reports the flush done.
The text below is kept as it was written.

## Summary

`ACTION_FLUSH` on a pfs3aio volume returns DOSTRUE even when device writes it made failed. The caller
is told the data is on the disk when it is not. Afterwards the handler finds that the disk doesn't
match its view of it, and waits on its own error requester.

## Version and setup

- pfs3aio `$VER: Professional-File-System-III 19.2 PFS3AIO-VERSION (2.10.2018)`. SHA-256
  `185fae785d0f6e15a1936ecb44e4cb18a21b6f701094c57edbd331e5f9a16047`.
- pfs3aio `$VER: Professional-File-System-III 26.0 beta PFS3AIO-VERSION (10.12.2026)`, from
  `pfs3aio_26_beta.lha`, a pre-release build identified here only by its SHA-256
  `62919d5feee1be108fff5876a3aff36c7618c7b6778787313bb24d3a6bb021e2`. Results under "Still present in
  26.0 beta".
- Kickstart 3.1 (40.68, A1200), in the Copperline emulator: 68020, an IDE drive through the ROM's
  `scsi.device`.
- An RDB disk with a PFS3 partition (DosType `PFS\3`), built by `research/phase0/fs-matrix.sh`.

## How to reproduce

`upstream/flushprobe.c` does this repeatedly on one file, logging each result on a host directory
that the failing disk doesn't affect. Requesters are turned off for the process (`pr_WindowPtr = -1`).

1. `Open(MODE_READWRITE)`, then `Seek` to the end.
2. `Write` 2048 bytes.
3. Send `ACTION_FLUSH` to the handler.
4. `Close`.

`upstream/run-flushprobe.sh` runs it under Copperline and injects the disk fault after the
device's 30th write:

    WORK=<fs-matrix dir> FS=PFS0 MODE=error upstream/run-flushprobe.sh   # every write after the 30th fails, counted
    WORK=<fs-matrix dir> FS=PFS0 upstream/run-flushprobe.sh              # a power cut: every request fails

## What happens (19.2)

**Writes fail (`MODE=error`).** The 4th iteration's flush made device writes 31 and 32. Both failed
with "not ready" (IDE `ERR_ABRT`), yet the flush returned DOSTRUE. The trailing `-1 (0)` is DOSTRUE
and `IoErr()` 0:

    t=2.99 errored:0 flushes:28 writes:28 | 3 write 2048 (0) flushing
    t=3.00 errored:2 flushes:30 writes:32 | 3 write 2048 (0) flushing flush -1 (0)
    t=3.01 errored:2 flushes:30 writes:32 | 3 write 2048 (0) flushing flush -1 (0) close -1 (0)

`Close` also returned success. The next `Open` never returned. The screen showed PFS3's own
requester:

    PFS-III Error Requester
    Device PFS0:
    ALERT:
    Wrong index block id 00004442, expected 00004D49, block 758, ...

The blocks the flush had reported written were not on the disk.

**A power cut (`MODE=cut`).** The device's 31st write is cut during the 4th iteration's flush. From
then on every request fails. The flush still returned DOSTRUE:

    t=2.99 cut:false flushes:28 writes:28 | 3 write 2048 (0) flushing
    t=3.00 cut:true  flushes:30 writes:31 | 3 write 2048 (0) flushing flush -1 (0)

`Close` then never returned. The screen showed
`PFS-III Error Requester: Read 1 Error 4294967293 on block 22830 + 2` with Retry and Cancel. The
handler, and everything waiting on it, waits for someone to answer.

## Still present in 26.0 beta

The 26.0 beta (see "Version and setup"), with the same disk layout and runs as above. The readme in its
archive says a failed write now keeps the cached data and a failed root block write is checked. The flush
still reports success. The probe logs "flushing" just before it sends `ACTION_FLUSH`, and the first line
below is the last one before the device's writes 26 to 32, so those writes are the flush's:

    MODE=error  t=3.05 errored:0 flushes:25 writes:25 | 3 write 2048 (0) flushing
                t=3.06 errored:2 flushes:30 writes:32 | 3 write 2048 (0) flushing
                t=3.07 errored:2 flushes:30 writes:32 | 3 write 2048 (0) flushing flush -1 (0)
                t=3.08 errored:2 flushes:30 writes:32 | ... flush -1 (0) close -1 (0)
    MODE=cut    t=3.05 cut:false flushes:25 writes:25 | 3 write 2048 (0) flushing
                t=3.06 cut:true  flushes:30 writes:31 | 3 write 2048 (0) flushing
                t=3.07 cut:true  flushes:30 writes:31 | 3 write 2048 (0) flushing flush -1 (0)

With writes failing, the next `Open` again never returns, and the screen shows

    PFS-III Error Requester
    Device PFS0:
    ALERT:
    Wrong index block id 00000000, expected 00004D49, block 104, ...

where 19.2 read `00004442` at block 758. After the power cut, `Close` again never returns, and the screen
shows `Read 1 Error 4294967293 on block 21952 + 2` with Retry and Cancel: the same requester as 19.2's,
which named block 22830.

The rest of `research/phase0/fs-matrix.sh` gives the same results on PFS0 for 19.2 and 26.0, apart from
the volume size `Info` reports (`id_NumBlocks`) for the same partition: 19303 blocks for 19.2, 18999 for
26.0. That difference was not looked into; it is not part of this report.

## What was expected

- The flush should have failed, with an `IoErr()` such as the device error. Its writes failed, so
  the data it was meant to make durable was not on the disk.
- The requester itself is probably normal: a handler's requesters go by its own process, not the
  caller's `pr_WindowPtr` (see "Before filing").

## Why it matters

SQLite, like any program that needs durability, relies on the flush. A transaction counts as
committed only once the flush before the commit has succeeded. In this project's power-cut test
(`tools/test-crash-on-amigaos.sh`, `docs/durability.md`), PFS3 lost the transaction being committed
at the cut in 4 to 5 of 13 cuts with `synchronous=EXTRA` (7 of 13 with `FULL`). SQLite had reported
each of those transactions committed, because PFS3 reported the flush done. The database stayed
consistent; only that last transaction was lost.

## Before filing

- 26.0 beta still has it (above). Check later versions too (github.com/tonioni/pfs3aio, and wherever
  the 26.0 beta is published), and name the 26.0 build in a form its maintainer can fetch. Read how
  `ACTION_FLUSH` (`UpdateDisk` and the cache write-back) handles an error from the device.
- The error in the requester, from the power-cut run, is 4294967293, which is -3, exec's
  `IOERR_NOCMD` ("command not supported"). In both runs the emulator fails the request as "not
  ready", which IDE has no status bit for and reports as an abort (`ERR_ABRT`). So -3 is likely what
  the 3.1 ROM's `scsi.device` makes of an aborted command. Find out, and retry with `media` (`ERR_UNC`) and on a SCSI
  target, in case PFS3 handles some error codes differently.
- Settle whether showing the requester despite the caller's `pr_WindowPtr = -1` is a bug. A handler's
  own requesters normally go by its own process's `pr_WindowPtr`, not the caller's, so this is
  probably normal, though it leaves an unattended machine stuck. File it separately only if the DOS
  conventions say otherwise.
- If possible, confirm on real hardware.
