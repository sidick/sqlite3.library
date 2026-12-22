# Host build and tests. The Amiga build is in Makefile.amiga.
SQLITE  = third_party/sqlite
CFLAGS  = -O2 -g -std=c99 -D_GNU_SOURCE -Wall -Wno-unused-parameter -Wno-missing-field-initializers -Isrc -I$(SQLITE) \
          -DSQLITE_CUSTOM_INCLUDE=amiga_sqlite_config.h
B       = build/host
include toolchain.mk
$(shell mkdir -p $(B))

.PHONY: test-abi-volamos test-link-client test-shell-volamos test-softfloat-68k test-host test-lockmgr test-localtime test-softfloat test-softfloat-full test-tsan test-asan clean
test-host: test-lockmgr test-localtime test-softfloat $(B)/vfs_test
	$(B)/vfs_test
	@if [ -x $(TOOLCHAIN)/bin/m68k-amigaos-nm ] && command -v volamos >/dev/null; then $(MAKE) test-softfloat-68k; else echo 'test-softfloat-68k skipped: needs the 68k toolchain and volamos'; fi
	@if [ -x $(TOOLCHAIN)/bin/m68k-amigaos-nm ] && [ -x $(TOOLCHAIN)/bin/vc ] && command -v volamos >/dev/null; then $(MAKE) test-abi-volamos; else echo 'test-abi-volamos skipped: needs the 68k toolchain, vbcc and volamos'; fi
	@if [ -x $(TOOLCHAIN)/bin/m68k-amigaos-nm ] && command -v volamos >/dev/null; then $(MAKE) test-shell-volamos; else echo 'test-shell-volamos skipped: needs the 68k toolchain and volamos'; fi
	@if [ -x $(TOOLCHAIN)/bin/m68k-amigaos-nm ]; then $(MAKE) test-abi; else echo 'test-abi skipped: no 68k toolchain at $(TOOLCHAIN)'; fi

test-localtime: test/localtime_test.c src/os_time.c
	$(CC) -O2 -DAMI_LOCALTIME=ami_localtime -o $(B)/localtime_test test/localtime_test.c src/os_time.c
	$(B)/localtime_test

# Our own double arithmetic against the host's, bit for bit. The default is a few seconds; the full run
# (667 million checks, minutes) is test-softfloat-full and is what to run after touching src/softfloat.c.
test-softfloat: test/softfloat_test.c src/softfloat.c
	$(CC) -O2 -std=c99 -DSF_PREFIX=sf_ -DN_ITER=1000000 -o $(B)/softfloat_test test/softfloat_test.c src/softfloat.c -lm
	$(B)/softfloat_test
test-softfloat-full: test/softfloat_test.c src/softfloat.c
	$(CC) -O2 -std=c99 -DSF_PREFIX=sf_ -DN_ITER=20000000 -o $(B)/softfloat_test_full test/softfloat_test.c src/softfloat.c -lm
	$(B)/softfloat_test_full

# The same arithmetic as built for the 68k (-O3, bfffo, 68060-safe code), run under volamos on vectors from the host.
# VEC_N iterations, about 12 vectors each (28 bytes): the default is a minute under volamos; VEC_N=300000 for the full set.
VEC_N ?= 40000
test-softfloat-68k: test/softfloat_golden.c
	$(CC) -O2 -o $(B)/softfloat_golden test/softfloat_golden.c -lm
	$(B)/softfloat_golden $(B)/softfloat.vec $(VEC_N)
	$(MAKE) -f Makefile.amiga build/amiga/softfloat_68k
	volamos -V 'VEC:$(CURDIR)/$(B)' --cpu 68020 --stack 64K build/amiga/softfloat_68k VEC:softfloat.vec

test-lockmgr: $(B)/lockmgr_test
	$(B)/lockmgr_test

$(B)/lockmgr_test: test/lockmgr_test.c src/lockmgr.c src/lockmgr.h
	$(CC) -O2 -Wall -Wextra -o $@ test/lockmgr_test.c src/lockmgr.c

# SQLite itself is compiled once; it only changes with the pinned version or the options header
$(B)/sqlite3.o: $(SQLITE)/sqlite3.c src/amiga_sqlite_config.h
	$(CC) $(CFLAGS) -w -c -o $@ $(SQLITE)/sqlite3.c

$(B)/vfs_test: test/vfs_test.c test/os_posix.c src/amivfs.c src/lockmgr.c src/os_init.c $(B)/sqlite3.o src/*.h
	$(CC) $(CFLAGS) -o $@ test/vfs_test.c test/os_posix.c src/amivfs.c src/lockmgr.c src/os_init.c $(B)/sqlite3.o -lpthread

# The same tests under the sanitizers. SQLite is rebuilt with them, which takes a minute.
SAN = -O1 -g -fno-omit-frame-pointer -std=c99 -D_GNU_SOURCE -Isrc -I$(SQLITE) -DSQLITE_CUSTOM_INCLUDE=amiga_sqlite_config.h -w
define SANRULE
build/$(1)/vfs_test: test/vfs_test.c test/os_posix.c src/amivfs.c src/lockmgr.c src/os_init.c src/*.h $(SQLITE)/sqlite3.c
	mkdir -p build/$(1)
	$$(CC) $$(SAN) -fsanitize=$(2) -c -o build/$(1)/sqlite3.o $(SQLITE)/sqlite3.c
	$$(CC) $$(SAN) -fsanitize=$(2) -o $$@ test/vfs_test.c test/os_posix.c src/amivfs.c src/lockmgr.c src/os_init.c build/$(1)/sqlite3.o -lpthread
endef
$(eval $(call SANRULE,tsan,thread))
$(eval $(call SANRULE,asan,address))
test-tsan: build/tsan/vfs_test
	build/tsan/vfs_test
test-asan: build/asan/vfs_test
	build/asan/vfs_test

clean:
	rm -rf build
	mkdir -p $(B)       # as above: a goal after clean needs it

# ---- sqllogictest differential: the same scripts through stock SQLite and through ours -------------
# The corpus is fetched sparsely into third_party/sqllogictest (tools/fetch-slt.sh).
SLT     = third_party/sqllogictest
SLTB    = build/slt
SLTCF   = -O2 -g -std=gnu99 -w -DOMIT_ODBC=1 -DSQLITE_NO_SYNC=1 -I$(SQLITE) -I$(SLTB) -D_GNU_SOURCE

$(SLTB)/runner-src: $(SLT)/src/sqllogictest.c
	mkdir -p $(SLTB)
	cp $(SLT)/src/sqllogictest.c $(SLT)/src/sqllogictest.h $(SLT)/src/slt_sqlite.c $(SLT)/src/slt_odbc3.c $(SLT)/src/md5.c $(SLTB)/
	touch $@

$(SLTB)/sqlite3-stock.o: $(SQLITE)/sqlite3.c
	mkdir -p $(SLTB)
	$(CC) -O2 -w -DSQLITE_NO_SYNC=1 -DSQLITE_THREADSAFE=0 -I$(SQLITE) -c -o $@ $<

$(SLTB)/sqlite3-amiga.o: $(SQLITE)/sqlite3.c src/amiga_sqlite_config.h
	mkdir -p $(SLTB)
	$(CC) -O2 -w -DSQLITE_NO_SYNC=1 -D_GNU_SOURCE -Isrc -I$(SQLITE) -DSQLITE_CUSTOM_INCLUDE=amiga_sqlite_config.h -c -o $@ $<

$(SLTB)/runner-stock: $(SLTB)/runner-src $(SLTB)/sqlite3-stock.o
	$(CC) $(SLTCF) -o $@ $(SLTB)/sqllogictest.c $(SLTB)/md5.c $(SLTB)/sqlite3-stock.o -lpthread

$(SLTB)/slt-renamed.o: $(SLTB)/runner-src
	$(CC) $(SLTCF) -Dmain=slt_main -c -o $@ $(SLTB)/sqllogictest.c

$(SLTB)/runner-amiga: $(SLTB)/slt-renamed.o $(SLTB)/sqlite3-amiga.o test/slt_main.c test/os_posix.c src/amivfs.c src/lockmgr.c src/os_init.c src/*.h
	$(CC) $(SLTCF) -Isrc -DSQLITE_CUSTOM_INCLUDE=amiga_sqlite_config.h -o $@ \
	  $(SLTB)/slt-renamed.o $(SLTB)/md5.c test/slt_main.c test/os_posix.c src/amivfs.c src/lockmgr.c src/os_init.c $(SLTB)/sqlite3-amiga.o -lpthread

.PHONY: slt-host
slt-host: $(SLTB)/runner-stock $(SLTB)/runner-amiga
	tools/slt-compare.sh $(SLTB) $(SLT)/test

# ---- the shell on the host, with our SQLite options and VFS (handy for reproducing a failure) -------
# It is also the reference for the 68k shell that uses sqlite3.library: test-shell-volamos runs
# test/shell_test.sql through both. AmigaOS has one output stream, so the 68k shell's error lines are
# told from the rest by how they start and compared with the host's stderr.
$(B)/shell.o: $(SQLITE)/shell.c src/amiga_sqlite_config.h
	$(CC) $(CFLAGS) -w -include amiga_sqlite_config.h -Dmain=sqlite_shell_main -c -o $@ $<
$(B)/sqlite3-ours: $(B)/shell.o shell/shell_main.c test/os_posix.c src/amivfs.c src/lockmgr.c src/os_init.c $(B)/sqlite3.o src/*.h
	$(CC) $(CFLAGS) -o $@ $(B)/shell.o shell/shell_main.c test/os_posix.c src/amivfs.c src/lockmgr.c src/os_init.c $(B)/sqlite3.o -lpthread

# ---- the library boundary (docs/interface.md) ---------------------------------
# One client program, built against upstream's header and against the generated
# one; the generated one calls the library entries with 64-bit values and doubles
# split into halves. The transcripts must be identical.
GEN     = build/gen
GENIF   = python3 tools/genif.py --header $(SQLITE)/sqlite3.h --entries interface/entries.txt \
          --excluded interface/excluded.txt --sfd $(GEN)/sqlite3.sfd --defined interface/defined.txt
VFSOBJS = test/os_posix.c src/amivfs.c src/lockmgr.c src/os_init.c

.PHONY: test-abi check-interface autodoc
# What the generator writes. One that is missing makes it run again (by existence, not time). The generator
# writes a file only when its content changes, so after a run that changed nothing the files keep their times.
GENOUT = $(GEN)/sqlite3.h $(GEN)/sqlite3.sfd $(GEN)/lib_entries.c $(GEN)/lib_entries.h $(GEN)/lib_table.inc \
         $(GEN)/inline/sqlite3_macros.h $(GEN)/proto/sqlite3.h $(GEN)/not-exported.txt $(GEN)/host_calls.h
gen: $(GEN)/.stamp
$(GEN)/.stamp: $(SQLITE)/sqlite3.h interface/entries.txt interface/excluded.txt tools/genif.py interface/defined.txt \
  $(if $(filter-out $(wildcard $(GENOUT)),$(GENOUT)),FORCE)
	@rm -f $@          # first: a run that is interrupted leaves no stamp, and the next one starts again
	$(GENIF) --out $(GEN)
	@touch $@
$(GENOUT): $(GEN)/.stamp
	@:                 # a recipe, so that make looks at their times again after genif has run

# The autodocs. genautodoc.py stops if a function has no entry in interface/autodoc.txt, or one that does not fit it.
autodoc: $(GEN)/sqlite3.doc
$(GEN)/sqlite3.doc: $(SQLITE)/sqlite3.h interface/entries.txt interface/excluded.txt interface/autodoc.txt tools/genif.py tools/genautodoc.py
	@mkdir -p $(GEN)
	python3 -B tools/genautodoc.py --header $(SQLITE)/sqlite3.h --entries interface/entries.txt \
	  --excluded interface/excluded.txt --text interface/autodoc.txt --out $@
	@touch $@          # it is written only when its content changes

$(B)/abi_ref: test/abi_client.c test/abi_host_init.c $(B)/sqlite3.o $(VFSOBJS) src/*.h
	$(CC) $(CFLAGS) -o $@ test/abi_client.c test/abi_host_init.c $(VFSOBJS) $(B)/sqlite3.o -lpthread

$(B)/lib_entries.o: $(GEN)/.stamp src/*.h
	$(CC) $(CFLAGS) -I$(GEN) -DSQLITE3_HOST_ABI -c -o $@ $(GEN)/lib_entries.c
$(B)/lib_overrides.o: src/lib_overrides.c src/*.h
	$(CC) $(CFLAGS) -c -o $@ src/lib_overrides.c
$(B)/lib_track.o: src/lib_track.c src/*.h
	$(CC) $(CFLAGS) -c -o $@ src/lib_track.c
$(B)/lib_stack.o: src/lib_stack.c src/*.h
	$(CC) $(CFLAGS) -c -o $@ src/lib_stack.c

$(B)/abi_lowered: $(GEN)/.stamp test/abi_client.c test/abi_host_init.c $(B)/lib_entries.o $(B)/lib_overrides.o $(B)/lib_track.o $(B)/lib_stack.o $(B)/sqlite3.o $(VFSOBJS) src/*.h
	$(CC) -I$(GEN) $(CFLAGS) -DSQLITE3_HOST_ABI -c -o $(B)/abi_client_lowered.o test/abi_client.c
	$(CC) $(CFLAGS) -o $@ $(B)/abi_client_lowered.o test/abi_host_init.c $(B)/lib_entries.o $(B)/lib_overrides.o $(B)/lib_track.o $(B)/lib_stack.o $(VFSOBJS) $(B)/sqlite3.o -lpthread

$(B)/abi_policy: src/*.h test/abi_policy.c test/abi_host_init.c $(B)/lib_entries.o $(B)/lib_overrides.o $(B)/lib_track.o $(B)/lib_stack.o $(B)/sqlite3.o $(VFSOBJS) $(GEN)/.stamp
	$(CC) -I$(GEN) $(CFLAGS) -DSQLITE3_HOST_ABI -c -o $(B)/abi_policy.o test/abi_policy.c
	$(CC) $(CFLAGS) -o $@ $(B)/abi_policy.o test/abi_host_init.c $(B)/lib_entries.o $(B)/lib_overrides.o $(B)/lib_track.o $(B)/lib_stack.o $(VFSOBJS) $(B)/sqlite3.o -lpthread

$(B)/track_test: test/track_test.c src/lib_track.c src/amilib.h $(B)/sqlite3.o $(VFSOBJS)
	$(CC) $(CFLAGS) -o $@ test/track_test.c src/lib_track.c $(VFSOBJS) $(B)/sqlite3.o -lpthread

test-abi: $(B)/track_test $(B)/abi_ref $(B)/abi_lowered $(B)/abi_policy
	$(B)/abi_policy
	$(B)/track_test
	@printf '#include "sqlite3.h"\nvoid f(void){ sqlite3 *db; sqlite3_open(0, &db); }\n' > $(B)/pos.c
	@printf '#include "sqlite3.h"\nvoid f(void){ sqlite3_auto_extension(0); }\n' > $(B)/neg.c
	@$(CC) -I$(GEN) -Isrc -DSQLITE3_HOST_ABI -Werror=implicit-function-declaration -fsyntax-only $(B)/pos.c || { echo "abi: the control file does not compile"; exit 1; }
	@if $(CC) -I$(GEN) -Isrc -DSQLITE3_HOST_ABI -Werror=implicit-function-declaration -fsyntax-only $(B)/neg.c 2>$(B)/neg.err; then \
	  echo "abi: a function that is not a vector is still declared in the client header"; exit 1; \
	elif grep -q "sqlite3_auto_extension" $(B)/neg.err && grep -q "implicit" $(B)/neg.err; then echo "abi: functions that are not vectors are not declared"; \
	else echo "abi: the negative test failed for another reason:"; cat $(B)/neg.err; exit 1; fi
	$(B)/abi_ref > $(B)/abi_ref.out
	$(B)/abi_lowered > $(B)/abi_lowered.out
	diff $(B)/abi_ref.out $(B)/abi_lowered.out && echo "abi: transcripts identical ($$(wc -l < $(B)/abi_ref.out) lines)"
	AMILIB_FORCE_SWITCH=1 $(B)/abi_lowered > $(B)/abi_forced.out
	diff $(B)/abi_ref.out $(B)/abi_forced.out && echo "abi: identical with every deep call through the stack thunks"
	@grep -q '^done' $(B)/abi_ref.out

# The committed SFD is the contract: it must be what the generator makes today.
check-interface: gen autodoc
	python3 tools/genif.py --header $(SQLITE)/sqlite3.h --entries interface/entries.txt --excluded interface/excluded.txt \
	  --sfd $(GEN)/check.sfd --defined interface/defined.txt --strict
	diff -u interface/sqlite3.sfd $(GEN)/check.sfd && echo "interface: the committed SFD is what the lists generate"
	@for n in $$(sed -n 's/^#define \(SQLITE_DBCONFIG_[A-Z0-9_]*\) .*/\1/p' $(SQLITE)/sqlite3.h | grep -v '_MAX$$'); do \
	  grep -q "case $$n:" src/lib_overrides.c || { echo "interface: $$n has no case in src/lib_overrides.c (handle it, or refuse it there on purpose)"; exit 1; }; done
	@if [ -x $(TOOLCHAIN)/bin/m68k-amigaos-nm ]; then $(MAKE) -s check-defined; fi

# After changing entries.txt or the generator: accept the new SFD as the contract.
.PHONY: update-interface
update-interface: gen
	cp $(GEN)/sqlite3.sfd interface/sqlite3.sfd

# The compiler-specific files come from the SFD with the toolchain's sfdc. The
# client header is compiled for the 68k to prove the inline stubs accept it.
SFDCBIN = $(TOOLCHAIN)/bin/sfdc
SFDC    = $(SFDCBIN) --target=m68k-amigaos -q
SFDCVBCC = $(SFDCBIN) -q --target=m68kvbcc-unknown-amigaos
SFDCOUT = $(GEN)/inline/sqlite3.h $(GEN)/clib/sqlite3_protos.h $(GEN)/lvo/sqlite3_lib.i \
          $(GEN)/inline/sqlite3_vbcc.h
.PHONY: gen gen-sfdc test-abi-68k
# The client headers sfdc makes from the SFD. The stamp is the one thing that says "the headers a client
# includes have changed": it is remade when what gen makes for clients has changed, when an sfdc output is missing, when
# sfdc is newer, or the toolchain is another (Makefile.amiga's stamp), or when the sfdc commands are others (the stamp holds them).
SFDCFORCE = $(if $(filter-out $(wildcard $(SFDCOUT)),$(SFDCOUT)),FORCE)
ifneq ($(shell cat $(GEN)/.sfdc-stamp 2>/dev/null),$(strip $(SFDC) / $(SFDCVBCC)))
SFDCFORCE = FORCE
endif
# What a client includes of the generator's output (the library's own files are tracked by its objects, and
# host_calls.h is for the host tests). Each depends on gen's stamp, so gen runs first.
GENCLIENT = $(GEN)/sqlite3.h $(GEN)/sqlite3.sfd $(GEN)/inline/sqlite3_macros.h $(GEN)/proto/sqlite3.h
gen-sfdc: $(GEN)/.sfdc-stamp
$(GEN)/.sfdc-stamp: $(GENCLIENT) tools/sfdc-macros.sed $(SFDCBIN) $(wildcard build/amiga/.toolchain) $(SFDCFORCE)
	@rm -f $@          # first, as for gen's stamp
	@mkdir -p $(GEN)/inline $(GEN)/clib $(GEN)/lvo
	$(SFDC) --mode=macros -o $@.tmp $(GEN)/sqlite3.sfd
	@sed -f tools/sfdc-macros.sed $@.tmp > $(GEN)/inline/sqlite3.h
	@grep -q '^#ifndef SQLITE3_MACROS_H' $(GEN)/inline/sqlite3.h && grep -q '<inline/sqlite3_macros.h>' $(GEN)/inline/sqlite3.h && \
	  ! grep -En 'inline/macros.h|[^_]LP[0-9]' $(GEN)/inline/sqlite3.h && \
	  for m in $$(grep -o 'SQLITE3_LP[0-9A-Z]*' $(GEN)/inline/sqlite3.h | sort -u); do \
	    grep -q "^#define $$m(" $(GEN)/inline/sqlite3_macros.h || { echo "$$m is not in inline/sqlite3_macros.h (call_macros() in tools/genif.py)"; exit 1; }; done || \
	  { echo "tools/sfdc-macros.sed does not match this sfdc's output ($@.tmp)"; exit 1; }
	@rm $@.tmp
	$(SFDC) --mode=clib   -o $(GEN)/clib/sqlite3_protos.h $(GEN)/sqlite3.sfd
	$(SFDC) --mode=lvo    -o $(GEN)/lvo/sqlite3_lib.i $(GEN)/sqlite3.sfd
	$(SFDCVBCC) --mode=macros -o $(GEN)/inline/sqlite3_vbcc.h $(GEN)/sqlite3.sfd
	@echo '$(strip $(SFDC) / $(SFDCVBCC))' > $@

test-abi-68k: gen gen-sfdc
	$(TOOLCHAIN)/bin/m68k-amigaos-gcc -noixemul -m68020-60 -msoft-float -Os -Wall -Wno-unused-parameter -I$(GEN) -I$(SQLITE) -Isrc \
	  -c -o $(B)/abi_client_68k.o test/abi_client.c
	@echo "abi: the client compiles against the generated header with the sfdc inline stubs"

# interface/defined.txt is the list of functions the 68k sqlite3.o really contains (the
# generator exports those). It is committed so the host tests need no cross toolchain;
# check-defined proves it still matches the object.
build/amiga/sqlite3.o: FORCE
	@$(MAKE) -s -f Makefile.amiga build/amiga/sqlite3.o
FORCE:
# The release archive and its Aminet .readme, from a fresh checkout: build/dist/sqlite3_library.{lha,readme}.
.PHONY: dist
dist:
	tools/fetch-sqlite.sh
	$(MAKE) -f Makefile.amiga dist
build/amiga/defined.txt: build/amiga/sqlite3.o FORCE
	@$(TOOLCHAIN)/bin/m68k-amigaos-nm --defined-only $< > $@.nm
	@awk '$$2~/[TDBR]/{print $$3}' $@.nm | sed 's/^_//' | sort > $@.new
	@mv $@.new $@
.PHONY: check-defined update-defined
check-defined: build/amiga/defined.txt
	diff $< interface/defined.txt && echo "defined.txt matches the 68k object"
# After a new SQLite, or a change to its options: accept what the object has now.
update-defined: build/amiga/defined.txt
	cp $< interface/defined.txt

# The boundary client built with gcc and with vbcc, run against the real 68k library under volamos with a 4 KB
# stack, and compared with the host reference. (tools/test-lib-on-amigaos.sh does the same on Kickstart 3.1.)
test-abi-volamos: gen-sfdc $(B)/abi_ref
	$(B)/abi_ref > $(B)/abi_ref.out
	$(MAKE) -f Makefile.amiga build/amiga/sqlite3.library build/amiga/abi_client build/amiga/abi_client_vbcc build/amiga/link_client build/amiga/stack_setting
	@$(MAKE) -s test-link-client
	@for c in abi_client abi_client_vbcc; do \
	  (cd build && volamos --cpu 68020 --stack 4096 --libs-dir vlib amiga/$$c) > $(B)/$$c.out 2>&1; rc=$$?; \
	  diff $(B)/abi_ref.out $(B)/$$c.out > /dev/null && [ $$rc -eq 0 ] && echo "abi: $$c (68k, volamos, 4 KB stack) identical to the host reference" \
	    || { echo "abi: $$c differs from the host reference or failed (exit $$rc)"; diff $(B)/abi_ref.out $(B)/$$c.out | head; exit 1; }; done
	@# ENV:sqlite3/stack: callbacks run on the library's stack, whose size it sets (less than the default is not taken)
	@rm -rf build/venv && mkdir -p build/venv/sqlite3
	@for t in ":100:128" "512K:480:512" "1048576:1000:1024" "64K:100:128" "junk:100:128"; do \
	  v=$${t%%:*}; r=$${t#*:}; rm -f build/venv/sqlite3/stack; [ -z "$$v" ] || printf '%s' "$$v" > build/venv/sqlite3/stack; \
	  out=$$(cd build && volamos --cpu 68020 --stack 4096 --libs-dir vlib -V ENV:venv amiga/stack_setting $${r%%:*} $${r#*:}) \
	    && echo "abi: stack setting '$$v': $$out" || { echo "abi: stack setting '$$v': $$out"; exit 1; }; done
	@printf 4M > build/venv/sqlite3/stack; out=$$(cd build && volamos --cpu 68020 --ram 3M --stack 4096 --libs-dir vlib -V ENV:venv amiga/stack_setting 100 128) \
	  && echo "abi: stack setting '4M' with 3 MB of memory falls back to the default: $$out" || { echo "abi: stack setting fallback: $$out"; exit 1; }
	@out=$$(cd build && volamos --cpu 68020 --ram 3M --stack 1M --libs-dir vlib -V ENV:venv amiga/stack_setting 900 1024) \
	  && echo "abi: ... and a caller with 1 MB of its own stays on it: $$out" || { echo "abi: stack setting fallback, big caller: $$out"; exit 1; }

# LIB68K, SHELL68K and LINK68K: the files under test, relative to here (make -f Makefile.amiga test-dist gives those of the release archive).
LIB68K   = build/amiga/sqlite3.library
SHELL68K = build/amiga/sqlite3
LINK68K  = build/amiga/link_client
# Runs a link_client that is already built.
test-link-client:
	@mkdir -p build/vlib && cp $(LIB68K) build/vlib/sqlite3.library
	@(cd build && volamos --cpu 68020 --stack 4096 --libs-dir vlib ../$(LINK68K)) > $(B)/link_client.out 2>&1 \
	  && [ "$$(cat $(B)/link_client.out)" = 'step 101: text-42 81985529216486895 5' ] \
	  && echo 'abi: link_client (libsqlite3.a: auto-open, bare sqlite3_free as a destructor) as expected' \
	  || { echo 'abi: link_client failed or gave the wrong answer:'; cat $(B)/link_client.out; exit 1; }
test-shell-volamos: $(B)/sqlite3-ours
	$(MAKE) -f Makefile.amiga build/amiga/sqlite3.library build/amiga/sqlite3
	@mkdir -p build/vlib && cp $(LIB68K) build/vlib/sqlite3.library
	@# both exit with 1: the script has errors in it on purpose (and ends with a line each must reach)
	@cd test && ../$(B)/sqlite3-ours -batch :memory: ".read shell_test.sql" > ../$(B)/shell_ref.out 2> ../$(B)/shell_ref.err; [ $$? -eq 1 ]
	@(cd build && volamos --cpu 68020 --stack 4096 --libs-dir vlib -V T1:../test --cwd T1: ../$(SHELL68K) -batch :memory: ".read shell_test.sql") \
	  > $(B)/shell_lib.all 2>&1; rc=$$?; [ $$rc -eq 1 ] || { echo "shell: the 68k shell exited with $$rc"; tail -5 $(B)/shell_lib.all; exit 1; }
	@grep -aEv '^(Parse error|Runtime error|Error) ' $(B)/shell_lib.all | diff -a $(B)/shell_ref.out - > $(B)/shell.diff \
	  && grep -aE '^(Parse error|Runtime error|Error) ' $(B)/shell_lib.all | diff $(B)/shell_ref.err - >> $(B)/shell.diff \
	  && echo "shell: the 68k shell over sqlite3.library (volamos, 4 KB stack) prints what the host shell does ($$(wc -l < $(B)/shell_ref.out | tr -d ' ') lines)" \
	  || { echo "shell: differs from the host shell:"; head -20 $(B)/shell.diff; exit 1; }
