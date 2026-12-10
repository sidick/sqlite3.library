/* Does a write that the disk fails reach the caller of scsi.device as an error? Writes one block, a few
** times, with each command a file system may use, and logs what the device returned:
**   CMD_WRITE           io_Error
**   TD_WRITE64          io_Error (TD64; scsi.device 40 may not know it)
**   NSCMD_TD_WRITE64    io_Error (NSD)
**   HD_SCSICMD WRITE10  io_Error, scsi_Status and the sense key
** and then reads the block back with CMD_READ, to compare how a failed read is reported.
** Run it with upstream/run-devprobe.sh, on a disk with nothing mounted, with its block failing. Without the fault,
** every line should read 0. */
#include <stdio.h>
#include <string.h>
#include <exec/io.h>
#include <exec/errors.h>
#include <devices/trackdisk.h>
#include <devices/scsidisk.h>
#include <proto/exec.h>

#ifndef TD_WRITE64
#  define TD_WRITE64 25
#endif
#ifndef NSCMD_TD_WRITE64
#  define NSCMD_TD_WRITE64 0xC001
#endif

#define LBA 64                                   /* well inside a blank disk */
static UBYTE gBlock[512];
static UBYTE gSense[18];

static void io(FILE *log, struct IOStdReq *r, const char *name, UWORD cmd)
{
  int k;
  for(k=0; k<3; k++){
    if( cmd!=CMD_READ ) memset(gBlock, 0x55+k, sizeof gBlock);
    r->io_Command = cmd;
    r->io_Data = gBlock;
    r->io_Length = sizeof gBlock;
    r->io_Offset = LBA * 512;                    /* the low 32 bits; io_Actual holds the high ones for TD64 */
    r->io_Actual = 0;
    DoIO((struct IORequest *)r);
    fprintf(log, "%-18s try %d: io_Error %d io_Actual %lu\n", name, k, (int)r->io_Error, (unsigned long)r->io_Actual);
    fflush(log);
  }
}

static void scsi(FILE *log, struct IOStdReq *r)
{
  struct SCSICmd sc;
  UBYTE cdb[10];
  int k;
  for(k=0; k<3; k++){
    memset(gBlock, 0x66+k, sizeof gBlock);
    memset(cdb, 0, sizeof cdb);
    memset(gSense, 0, sizeof gSense);
    cdb[0] = 0x2a;                               /* WRITE(10) */
    cdb[5] = LBA;
    cdb[8] = 1;                                  /* one block */
    memset(&sc, 0, sizeof sc);
    sc.scsi_Data = (UWORD *)gBlock;
    sc.scsi_Length = sizeof gBlock;
    sc.scsi_Command = cdb;
    sc.scsi_CmdLength = sizeof cdb;
    sc.scsi_Flags = SCSIF_WRITE | SCSIF_AUTOSENSE;
    sc.scsi_SenseData = gSense;
    sc.scsi_SenseLength = sizeof gSense;
    r->io_Command = HD_SCSICMD;
    r->io_Data = &sc;
    r->io_Length = sizeof sc;
    DoIO((struct IORequest *)r);
    fprintf(log, "%-18s try %d: io_Error %d scsi_Status %d sense key %d (%u bytes) scsi_Actual %lu\n", "HD_SCSICMD write", k,
            (int)r->io_Error, (int)sc.scsi_Status, gSense[2] & 15, (unsigned)sc.scsi_SenseActual, (unsigned long)sc.scsi_Actual);
    fflush(log);
  }
}

int main(void)
{
  struct MsgPort *port;
  struct IOStdReq *r;
  FILE *log;
  if( !(log = fopen("RunProg:probe.log", "w")) ) return 20;
  if( !(port = CreateMsgPort()) || !(r = (struct IOStdReq *)CreateIORequest(port, sizeof(*r))) ) return 20;
  if( OpenDevice((STRPTR)"scsi.device", 0, (struct IORequest *)r, 0) ){ fprintf(log, "cannot open scsi.device 0\n"); return 20; }
  fprintf(log, "scsi.device version %d.%d\n", r->io_Device->dd_Library.lib_Version, r->io_Device->dd_Library.lib_Revision);
  io(log, r, "CMD_WRITE", CMD_WRITE);
  io(log, r, "TD_WRITE64", TD_WRITE64);
  io(log, r, "NSCMD_TD_WRITE64", NSCMD_TD_WRITE64);
  scsi(log, r);
  io(log, r, "CMD_READ", CMD_READ);
  r->io_Command = CMD_UPDATE; DoIO((struct IORequest *)r);
  fprintf(log, "%-18s        io_Error %d\ndone\n", "CMD_UPDATE", (int)r->io_Error);
  CloseDevice((struct IORequest *)r);
  DeleteIORequest((struct IORequest *)r);
  DeleteMsgPort(port);
  fclose(log);
  return 0;
}
