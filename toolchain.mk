# Included by both makefiles.
# Lists sort the same way on every machine (interface/defined.txt, the members of libsqlite3.a).
export LC_ALL = C
# The m68k-amigaos-gcc 16.2. The second place is where the amiga-dev image
# (ghcr.io/sidick/amiga-dev) has it.
TOOLCHAIN ?= $(firstword $(wildcard /opt/m68k-amigaos-gcc-16.2 /opt/amiga-16.2) /opt/m68k-amigaos-gcc-16.2)
