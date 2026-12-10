# scsi.device (ROM): a CMD_WRITE that the drive fails is reported as done

Status: **draft, not filed.** Seen in an emulator only; see "Before filing" at the end.

## Summary

The Kickstart ROM's `scsi.device` returns `io_Error` 0 for a `CMD_WRITE` that the drive failed. A file
system writing through it, as FFS, PFS3 and SFS do with `CMD_WRITE` on these drivers, cannot know that
its data did not reach the disk, so it reports flushes and closes as done. Failed reads are reported
(A1200 IDE, 40.12 and 47.4).

## Versions

Each request kind is one boot of `devprobe` sending it three times to a block whose requests fail; the
drive's own counts (Copperline's `disk.fault.stats`) show each request reached it and failed there.

| ROM | Machine | `scsi.device` | `CMD_WRITE` | `TD_WRITE64`, `NSCMD_TD_WRITE64` | `HD_SCSICMD` write | `CMD_READ` |
|---|---|---|---|---|---|---|
| 3.1 (40.68) | A1200, IDE | 40.12 | 0 | not supported (-3) | 0, status 0 | 3 |
| 3.2 (47.96) | A1200, IDE | 47.4 | 0 | 0 | 0, status 0 | 3 |
| 3.1 (40.68) | A3000, SCSI | 40.12 | 0 | not supported (-3) | 45, CHECK CONDITION, sense key 3 | (1) |

The numbers are the `io_Error` the device returned. 0 means the failed request was reported done.

- **The same after a power cut.** With the drive cut (every request fails from then on), `CMD_WRITE`
  still returns 0, with 40.12 and 47.4 on the A1200 and 40.12 on the A3000. Not run with 37.64.
- **On the A3000 the drive's error reaches the driver.** The same failed write sent as `HD_SCSICMD`
  comes back with `io_Error` 45 (`HFERR_BadStatus`), CHECK CONDITION and the sense key that was injected
  (3, MEDIUM ERROR; 2, NOT READY). Through `CMD_WRITE` it comes back as success: the error is discarded.
- **On the A1200's IDE no failed write is reported by any write command tested** (40.12 and 47.4; the
  table's IDE rows). Whether the driver discards the error or never checks the drive's status after a
  write was not established. A failed `CMD_READ` is reported (`io_Error` 3) by both, after 11 tries
  (33 reads at the drive for 3 requests).
- **3.0** (`scsi.device` 37.64, A1200) gave the same for `CMD_WRITE`, `HD_SCSICMD` and `CMD_READ` in an
  earlier run that sent them all in one boot, so that its counts do not show each request arriving.
- **Writes are not retried.** Each failed write that reached the drive did so once: three requests,
  three failed writes, for each 0 and 45 in the table. (An earlier draft read a write retry into 3.2's
  counts; that run had sent four kinds of write in one boot.)
- **3.2's driver supports TD64 and NSD** (`NSCMD_DEVICEQUERY` lists commands 0x18 to 0x1C and 0xC000 to
  0xC003), and a failed write through them is reported done as well.

(1) On the A3000 the reads never reached the drive (its read count stayed 0) and returned success, so
this says nothing about failed reads there.

For comparison, Copperline's own `copperhf.device` returns an error for every one of these commands.

## How to reproduce

`upstream/devprobe.c` opens the device, unit 0, on a blank 8 MB disk with nothing mounted, sends one
kind of request three times to LBA 64 from an `AllocMem` buffer, and logs what the device returned.
`upstream/run-devprobe.sh` runs it under Copperline with that block's requests failing, and prints the
drive's counts next to it:

    upstream/run-devprobe.sh                                       # A1200, 3.1: CMD_WRITE, writes fail
    REQ=scsiwrite upstream/run-devprobe.sh                         # HD_SCSICMD WRITE(10)
    REQ=write ACTION=cut upstream/run-devprobe.sh                  # a power cut instead
    REQ=read OP=read upstream/run-devprobe.sh                      # reads fail instead
    REQ=query ROM=.../amiga-os-320-a1200.rom upstream/run-devprobe.sh     # 3.2; also with scsiwrite,
                                                                   # write64, nsdwrite64, read OP=read,
                                                                   # write ACTION=cut
    MACHINE=A3000 REQ=scsiwrite upstream/run-devprobe.sh           # A3000 SCSI (its 3.1 ROM by default)

Copperline reports a failed IDE write as ATA does: after the last data word, the status register has
ERR set, the error register `ABRT` or `UNC`, and the interrupt is raised (`src/ata.rs`,
`command_error`). The same happened with `timing = "period"`, where the drive is busy for a realistic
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
