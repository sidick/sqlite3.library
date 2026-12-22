# sfdc's inline/sqlite3.h, made to use the call macros in inline/sqlite3_macros.h (tools/genif.py, call_macros)
# in place of the toolchain's.
s/LP\([0-9]\)/SQLITE3_LP\1/
s/__INLINE_MACROS_H/SQLITE3_MACROS_H/
s/<inline\/macros\.h>/<inline\/sqlite3_macros.h>/
