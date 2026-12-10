# scsi.device (ROM): a CMD_WRITE that the drive fails is reported as done

Status: **draft, not filed.** Seen in an emulator only; see "Before filing" at the end.

## Summary

The Kickstart ROM's `scsi.device` returns `io_Error` 0 for a `CMD_WRITE` that the drive failed. A file
system writing through it, as FFS, PFS3 and SFS do with `CMD_WRITE` on these drivers, cannot know that
its data did not reach the disk, so it reports flushes and closes as done. Failed reads are reported.

## Versions

| ROM | Machine | `scsi.device` | Failed `CMD_WRITE` | Failed `HD_SCSICMD` write | Failed `CMD_READ` |
|---|---|---|---|---|---|
| 3.0 | A1200, IDE | 37.64 | `io_Error` 0 | `io_Error` 0, status 0 | `io_Error` 3 |
| 3.1 (40.68) | A1200, IDE | 40.12 | `io_Error` 0 | `io_Error` 0, status 0 | `io_Error` 3 |
| 3.2 | A1200, IDE | 47.4 | `io_Error` 0 | `io_Error` 0, status 0 | `io_Error` 3 |
| 3.1 (40.68) | A3000, SCSI | 40.12 | `io_Error` 0 | `io_Error` 45, CHECK CONDITION, sense key 3 | not tested (1) |

`TD_WRITE64` and `NSCMD_TD_WRITE64` are refused (-3) by all of these. In the 3.2 run the drive saw each
write twice (12 failed writes for 6 requests), as if the driver retried once, and still returned 0.

On the A3000 the drive's error clearly reaches the driver: sent as `HD_SCSICMD`, the same failed write
comes back with `io_Error` 45 (`HFERR_BadStatus`), CHECK CONDITION and the sense key that was injected
(3, MEDIUM ERROR; 2, NOT READY for "not ready"). Through `CMD_WRITE` it comes back as success. On IDE,
`HD_SCSICMD` (translated by the driver) loses it too.

(1) On the A3000 the reads did not reach the drive (its read count stayed 0) and returned success, so
this run says nothing about failed reads there.

For comparison, Copperline's own `copperhf.device` returns an error for every one of these commands.

## How to reproduce

`upstream/devprobe.c` opens the device, unit 0, on a blank 8 MB disk with nothing mounted, and writes
LBA 64 three times each with `CMD_WRITE`, `TD_WRITE64`, `NSCMD_TD_WRITE64` and `HD_SCSICMD` WRITE(10),
then reads it with `CMD_READ`, logging what the device returned. `upstream/run-devprobe.sh` runs it under
Copperline, with that block's requests failing:

    upstream/run-devprobe.sh                                                   # A1200, 3.1, writes fail
    ROM=.../amiga-os-320-a1200.rom upstream/run-devprobe.sh                    # 3.2
    MACHINE=A3000 ROM=.../amiga-os-310-a3000.rom upstream/run-devprobe.sh      # A3000 SCSI
    OP=read upstream/run-devprobe.sh                                           # reads fail instead

Copperline reports a failed IDE write as ATA does: after the last data word, the status register has
ERR set, the error register `ABRT` or `UNC`, and the interrupt is raised (`src/ata.rs`,
`command_error`). The same happens with `timing = "period"`, where the drive is busy for a realistic
time first. On SCSI the drive answers CHECK CONDITION with sense data.

## What it does to file systems

On the A1200's IDE, with every device write failing from the 31st on (`upstream/run-flushprobe.sh`,
`MODE=error`), PFS3 and SFS both report a flush done and the file closed although device writes made
during the flush failed (`upstream/pfs3-flush.md`, `upstream/sfs-flush.md`, now superseded). The same
disk on `copperhf.device` (`TARGET=copperhf`): PFS3 19.2 and 26.0 stop at the first failed write with
"Write 1 Error 4294967291 on block 21960 + 2" and Retry/Cancel; Cancel gives "Disk update failed", and
the flush is never reported done. SFS stops with its own request (errorcode -5, io_Command 3).

For a database this is the difference between a commit that fails and one that is reported done and
then lost: in this project's power-cut test (`docs/durability.md`), PFS3 and SFS lost the transaction
being committed at the cut in up to 7 of 13 runs.

## What was expected

A `CMD_WRITE` that the drive fails returns a nonzero `io_Error` (for example `HFERR_BadStatus`, as
`HD_SCSICMD` does on the A3000, or `TDERR_NotSpecified`), as a failed `CMD_READ` already does.

## Before filing

- Confirm on real hardware: an A1200 or A600 with a drive or CF card made to fail writes (a
  write-protected CF card, a drive with bad sectors), and an A3000. This finding rests on Copperline's
  drive emulation. The A3000 result argues against the emulator (the same error is reported through
  `HD_SCSICMD`), but a real machine is the proof.
- Check 3.1.4 and 3.2.x's later `scsi.device` versions, and third-party replacements (the 3.9 BoingBag
  `scsi.device`, IDEfix, the open `scsi.device` for the A600/A1200).
- 3.2 is maintained; 3.0 and 3.1 are not. File against 3.2 (Hyperion), with the older versions as
  history.
