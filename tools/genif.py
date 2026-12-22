#!/usr/bin/env python3
"""genif.py - interface generator for sqlite3.library.

Reads the pinned upstream sqlite3.h and produces everything that depends on
the shape of the API, so that the library boundary rules are applied by a
program and not by hand:

  interface/entries.txt     the frozen, append-only order of library entries
  interface/excluded.txt    public functions deliberately not exported, with why
  interface/sqlite3.sfd     the library description (the shipped contract)
  <out>/sqlite3.h           client header: upstream's, with the boundary rules
                            applied (inline wrappers for 64-bit, double and
                            variable-argument calls)
  <out>/lib_entries.c       library side: one register-argument entry per
                            vector, calling the real function
  <out>/lib_table.inc       the vector table, in manifest order
  <out>/host_calls.h        host-only mapping of the macros the SFD would make
                            onto the entries, for the ABI test

The boundary rules (docs/interface.md):
  * Entries take and return only 32-bit values and pointers.
  * A 64-bit integer or a double argument crosses as two ULONGs, high then low.
  * A 64-bit integer or double result comes back through a ULONG[2] (high, low)
    that the caller passes as the last argument. Such an entry is named
    NAME_hl and returns nothing.
  * "..." entries are exported in their va_list form.
  * No structure crosses by value (the generator refuses one).

Usage: genif.py --header H --entries E --excluded X --sfd S [--defined NM]
                [--out DIR] [--update]
"""
import argparse
import contextlib
import io
import os
import re
import sys

LOWER64 = {"sqlite3_int64", "sqlite_int64", "sqlite3_uint64", "sqlite_uint64"}
INT32_TYPEDEFS = {"uint32_t", "int32_t"}   # exactly 32 bits on every target (not size_t: 64 on a host)
POINTER_TYPEDEFS = {"sqlite3_filename"}   # typedefs of pointers: they take address registers
BUILTIN = {"unsigned", "signed", "long", "short", "int", "char", "double", "float", "void"}
QUALIFIERS = {"const", "struct", "unsigned", "signed", "long", "short", "volatile"}

# "..." functions: the library exports a va_list form under these names. The
# implementations are written by hand (src/lib_overrides.c): they must read the
# arguments the way each option demands, which no generator can know.
VARARGS = {
    "sqlite3_mprintf":      None,                  # already has sqlite3_vmprintf
    "sqlite3_snprintf":     None,                  # already has sqlite3_vsnprintf
    "sqlite3_str_appendf":  None,                  # already has sqlite3_str_vappendf
    "sqlite3_config":       "sqlite3_vconfig",
    "sqlite3_db_config":    "sqlite3_db_vconfig",
    "sqlite3_log":          "sqlite3_vlog",
    "sqlite3_vtab_config":  "sqlite3_vtab_vconfig",
}
VARARGS_FORM = {
    "sqlite3_mprintf":     "sqlite3_vmprintf",
    "sqlite3_snprintf":    "sqlite3_vsnprintf",
    "sqlite3_str_appendf": "sqlite3_str_vappendf",
}

# Library entries whose implementation is written by hand (src/lib_overrides.c)
# in place of a plain call to the SQLite function of the same name.
OVERRIDE = {
    "sqlite3_shutdown": "amilib_shutdown",   # the library owns SQLite's lifetime
    "sqlite3_vconfig":  "amilib_vconfig",    # global configuration is the library's
    # Connections are recorded against the opener that made them, so that ones left
    # open when it goes away can be closed (src/lib_track.c).
    "sqlite3_open":     "amilib_open",
    "sqlite3_open16":   "amilib_open16",
    "sqlite3_open_v2":  "amilib_open_v2",
    "sqlite3_close":    "amilib_close",
    "sqlite3_close_v2": "amilib_close_v2",
}

# Entries that need almost no stack and cannot allocate, convert text or call back
# into the client: the stack-switch check is skipped for these. Everything else is
# "deep" (src/lib_stack.c, to come). Listed by name so a new upstream function is
# deep until someone decides otherwise; the accessors that may convert or allocate
# (column_text, value_text, bind_*, result_*, malloc) are deliberately not here.
SHALLOW = {
    "sqlite3_libversion", "sqlite3_libversion_number", "sqlite3_sourceid",
    "sqlite3_threadsafe", "sqlite3_errcode", "sqlite3_extended_errcode",
    "sqlite3_changes", "sqlite3_total_changes", "sqlite3_column_count",
    "sqlite3_data_count", "sqlite3_column_type", "sqlite3_get_autocommit",
    "sqlite3_db_handle", "sqlite3_user_data", "sqlite3_context_db_handle",
    "sqlite3_value_type", "sqlite3_value_numeric_type", "sqlite3_stricmp",
    "sqlite3_strnicmp", "sqlite3_bind_parameter_count",
}


class Param:
    def __init__(self, ctype, name, fnptr=False):
        self.ctype, self.name, self.fnptr = ctype, name, fnptr

    def decl(self):
        if self.fnptr:
            return self.ctype
        return self.ctype + ("" if self.ctype.endswith("*") else " ") + self.name


class Func:
    def __init__(self, name, ret, params, variadic, span):
        self.name, self.ret, self.params = name, ret, params
        self.variadic, self.span = variadic, span


def strip_comments(t):
    def blank(m):  # keep the length, so spans in the stripped text stay valid
        return re.sub(r"[^\n]", " ", m.group(0))
    t = re.sub(r"/\*.*?\*/", blank, t, flags=re.S)
    return re.sub(r"//[^\n]*", blank, t)


def split_top(a):
    out, d, cur = [], 0, ""
    for c in a:
        if c in "([":
            d += 1
        if c in ")]":
            d -= 1
        if c == "," and d == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += c
    out.append(cur.strip())
    return out


NAME_FOR = [  # unnamed parameters get a name from their type
    (r"^sqlite3 \*$", "db"), (r"^sqlite3 \*\*$", "ppDb"), (r"^sqlite3_stmt \*$", "stmt"),
    (r"^sqlite3_stmt \*\*$", "ppStmt"), (r"^sqlite3_value \*$", "value"),
    (r"^sqlite3_value \*\*$", "argv"), (r"^sqlite3_context \*$", "ctx"),
    (r"^sqlite3_blob \*$", "blob"), (r"^sqlite3_str \*$", "str"), (r"^sqlite3_backup \*$", "backup"),
    (r"^sqlite3_vfs \*$", "vfs"), (r"^sqlite3_mutex \*$", "mutex"), (r"^sqlite3_file \*$", "file"),
    (r"^sqlite3_filename$", "filename"), (r"^sqlite3_index_info \*$", "info"),
    (r"^const sqlite3_module \*$", "module"), (r"^(const )?char \*$", "z"),
    (r"^(const )?char \*\*$", "pz"), (r"^(const )?void \*$", "p"), (r"^int$", "n"),
    (r"^int \*$", "pn"), (r"^unsigned int$", "flags"), (r"^va_list$", "ap"),
]


def synth_name(ctype, idx, used):
    base = "a%d" % idx
    for pat, nm in NAME_FOR:
        if re.match(pat, ctype):
            base = nm
            break
    name, k = base, 1
    while name in used:
        k += 1
        name = "%s%d" % (base, k)
    return name


def stars(text):
    """char**x and char * *x as char **x."""
    return re.sub(r"\s*((?:\*\s*)+)", lambda m: " " + "".join(m.group(1).split()), text).strip()


def parse_param(text, idx):
    text = " ".join(text.split())
    m = re.match(r"^(.*?)\(\s*\*\s*(\w*)\s*\)\s*\((.*)\)$", text)
    if m:  # function pointer
        name = m.group(2) or "xCallback%d" % idx
        return Param("%s(*%s)(%s)" % (m.group(1), name, m.group(3)), name, True)
    text = stars(text)
    toks = [t for t in re.findall(r"\w+", text) if t not in ("const", "volatile", "struct")]
    if set(toks) <= BUILTIN or len(toks) <= 1:  # unnamed in the header: a name is chosen after the whole list is known
        return Param(text, None)
    name = toks[-1]
    ctype = re.sub(r"\b%s\b\s*$" % name, "", text).strip()
    return Param(ctype, name)


def parse_header(path):
    raw = open(path).read()
    t = strip_comments(raw)
    pat = re.compile(
        r"SQLITE_API\s+(?:SQLITE_DEPRECATED\s+|SQLITE_EXPERIMENTAL\s+)*"
        r"((?:[\w\*\s]*?)\b(sqlite3\w*))\s*\(([^;{}]*?)\)\s*"
        r"(?:SQLITE_[A-Z_]+\([^)]*\)\s*)*;", re.S)
    funcs = {}
    for m in pat.finditer(t):
        name = m.group(2)
        ret = " ".join(m.group(1)[: -len(name)].split())
        ret = stars(ret)
        args = " ".join(m.group(3).split())
        params, variadic = [], False
        if args != "void" and args != "":
            for i, p in enumerate(split_top(args)):
                if p == "...":
                    variadic = True
                else:
                    params.append(parse_param(p, i + 1))
            used = {p.name for p in params if p.name}
            for i, p in enumerate(params):
                if p.name is None:
                    p.name = synth_name(p.ctype, i + 1, used)
                    used.add(p.name)
        funcs[name] = Func(name, ret, params, variadic, (m.start(), m.end()))
    return raw, funcs


def base_type(ctype):
    toks = [t for t in re.findall(r"\w+", ctype) if t not in QUALIFIERS - {"unsigned"}]
    return " ".join(toks)


def is_wide(ctype):
    """True for a 64-bit integer or double passed or returned by value."""
    if "*" in ctype:
        return False
    return base_type(ctype) in LOWER64 or base_type(ctype) == "double"


def check_by_value(f):
    """Every by-value parameter must be a type whose size and register class we know.
    An unknown typedef could be a structure, or a pointer that belongs in an address
    register; either would put a wrong, permanent entry in the SFD."""
    for p in f.params:
        if p.fnptr or "*" in p.ctype:
            continue
        toks = set(re.findall(r"\w+", p.ctype)) - {"const", "volatile"}
        known = BUILTIN | LOWER64 | POINTER_TYPEDEFS | INT32_TYPEDEFS | {"va_list"}
        if not toks <= known:
            sys.exit("genif: %s takes %s by value; add it to POINTER_TYPEDEFS (a pointer), LOWER64 (a 64-bit integer) or "
                     "INT32_TYPEDEFS (exactly 32 bits); otherwise the boundary cannot carry it"
                     % (f.name, p.ctype))


class Entry:
    """One library vector, in the form that crosses the boundary."""

    def __init__(self, f, sfd_name, params, ret, lowered, deep):
        self.f, self.name, self.params, self.ret = f, sfd_name, params, ret
        self.lowered, self.deep = lowered, deep


def make_entry(f):
    check_by_value(f)
    if f.variadic:
        if f.name not in VARARGS:
            sys.exit("genif: %s is a variable-argument function with no va_list form" % f.name)
        if VARARGS[f.name] is None:
            return None  # exported through its existing va_list sibling
        # The va_list form: the fixed parameters then a va_list.
        params = list(f.params) + [Param("va_list", "ap")]
        return Entry(f, VARARGS[f.name], params, f.ret, False, True)
    lowered = any(is_wide(p.ctype) for p in f.params) or is_wide(f.ret)
    params = []
    for p in f.params:
        if is_wide(p.ctype):
            params += [Param("ULONG", p.name + "_hi"), Param("ULONG", p.name + "_lo")]
        else:
            params.append(p)
    ret = f.ret
    if is_wide(f.ret):
        params.append(Param("ULONG *", "pResult"))
        ret = "void"
    name = f.name + "_hl" if lowered else f.name
    return Entry(f, name, params, ret, lowered, f.name not in SHALLOW)


def assign_regs(params, who):
    regs, ai, di = [], 0, 0
    for p in params:
        ptr = ("*" in p.ctype or p.fnptr or p.ctype == "va_list"
               or base_type(p.ctype) in POINTER_TYPEDEFS)
        if ptr and ai < 4:
            regs.append("a%d" % ai)
            ai += 1
        elif di < 8:
            regs.append("d%d" % di)
            di += 1
        elif ai < 4:
            regs.append("a%d" % ai)
            ai += 1
        else:
            sys.exit("genif: %s needs more than 12 register arguments" % who)
    return regs


def read_list(path):
    out = []
    if os.path.exists(path):
        for line in open(path):
            line = line.split("#")[0].strip()
            if line:
                out.append(line.split()[0])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--header", required=True)
    ap.add_argument("--entries", required=True)
    ap.add_argument("--excluded", required=True)
    ap.add_argument("--sfd", required=True)
    ap.add_argument("--defined")
    ap.add_argument("--out")
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--strict", action="store_true", help="warnings are errors")
    a = ap.parse_args()

    raw, funcs = parse_header(a.header)
    manifest = read_list(a.entries)
    excluded = set(read_list(a.excluded))
    defined = None
    if a.defined:
        defined = {l.split()[-1].lstrip("_") for l in open(a.defined) if l.strip()}

    # The names that are entries in manifest form: a function's own name, its
    # _hl form, or the va_list name that stands for a "..." function.
    manifest_funcs = set(manifest) | {n[:-3] for n in manifest if n.endswith("_hl")}
    entry_of = {}
    for f in funcs.values():
        if f.name in excluded and f.name not in manifest_funcs:
            continue
        e = make_entry(f)
        if e:
            entry_of[e.name] = e
    sibling = {v: k for k, v in VARARGS_FORM.items()}

    bad = False
    for n in manifest:
        if n in excluded or n.rsplit("_hl", 1)[0] in excluded:
            print("genif: %s is in both entries.txt and excluded.txt" % n, file=sys.stderr)
            bad = True
        if defined is not None and n in entry_of and entry_of[n].f.name not in defined:
            if a.strict:
                bad = True
            print("genif: warning: %s is a frozen vector but this build does not compile it in; "
                  "the library will not link until it is provided" % n, file=sys.stderr)
    for n in manifest:
        if n not in entry_of:
            print("genif: manifest entry %s is not in the header" % n, file=sys.stderr)
            bad = True
    if len(set(manifest)) != len(manifest):
        print("genif: duplicate manifest entries", file=sys.stderr)
        bad = True

    # Functions not yet in the manifest: new upstream, or never classified.
    new = []
    for n, e in entry_of.items():
        if n in manifest or e.f.name in excluded or n in excluded:
            continue
        if n in manifest_funcs:
            continue
        if defined is not None and e.f.name not in defined:
            continue  # not compiled into this build
        new.append(n)
    # Entries whose upstream va_list function must still be exported.
    for k, v in VARARGS_FORM.items():
        if v in funcs and v not in manifest and v not in excluded and v not in new:
            if defined is None or v in defined:
                new.append(v)
    if new:
        if a.update:
            with open(a.entries, "a") as fh:
                for n in sorted(new, key=lambda n: list(funcs).index(entry_of[n].f.name) if n in entry_of else 1 << 30):
                    fh.write(n + "\n")
            print("genif: appended %d entries to %s" % (len(new), a.entries))
            manifest = read_list(a.entries)
        else:
            print("genif: %d functions are in neither entries.txt nor excluded.txt:" % len(new), file=sys.stderr)
            for n in new:
                print("  " + n, file=sys.stderr)
            print("run with --update to append them (the order is permanent once released, and a release that adds any needs a new LIB_VERSION: docs/interface.md)", file=sys.stderr)
            bad = True
    if bad:
        return 1

    ents = []
    for n in manifest:
        e = entry_of.get(n)
        if e is None:  # a plain function listed by its own name
            e = make_entry(funcs[n]) if n in funcs else None
        if e is None:
            sys.exit("genif: cannot build entry %s" % n)
        e.regs = assign_regs(e.params, n)
        ents.append(e)

    write_sfd(a.sfd, ents)
    if a.out:
        os.makedirs(a.out, exist_ok=True)
        write_header(os.path.join(a.out, "sqlite3.h"), raw, funcs, ents)
        write_lib(a.out, ents)
        write_missing(os.path.join(a.out, "not-exported.txt"), a.excluded, excluded, funcs, ents)
        os.makedirs(os.path.join(a.out, "inline"), exist_ok=True)
        os.makedirs(os.path.join(a.out, "proto"), exist_ok=True)
        with output(os.path.join(a.out, "proto", "sqlite3.h")) as fh:
            fh.write(PROTO)
        with output(os.path.join(a.out, "inline", "sqlite3_macros.h")) as fh:
            fh.write(call_macros(ents))
    return 0


def write_file(path, text):
    """Write path through a temporary file, and only if its content changes: an interrupted run leaves the
    old file or the new one, and a run that changes nothing leaves every time alone, so make rebuilds nothing."""
    try:
        with open(path) as fh:
            if fh.read() == text:
                return
    except FileNotFoundError:
        pass
    tmp = path + ".tmp"
    try:
        with open(tmp, "w") as fh:
            fh.write(text)
        os.replace(tmp, path)
    except BaseException:
        if os.path.exists(tmp):
            os.remove(tmp)
        raise


@contextlib.contextmanager
def output(path):
    """open(path, "w") for a generated file: what is written is put in place by write_file at the end."""
    buf = io.StringIO()
    yield buf
    write_file(path, buf.getvalue())


def sfd_line(e):
    args = ", ".join(p.decl() for p in e.params)
    return "%s %s(%s) (%s)" % (e.ret, e.name, args, ",".join(e.regs))


def write_sfd(path, ents):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with output(path) as fh:
        fh.write("==id $Id: sqlite3.sfd $\n==base _SQLite3Base\n==basetype struct Library *\n")
        fh.write("==libname sqlite3.library\n==include <sqlite3.h>\n==bias 30\n")
        fh.write("* Generated by tools/genif.py from interface/entries.txt: do not edit.\n")
        fh.write("* 64-bit and double values cross as ULONG high, ULONG low; results through ULONG[2].\n")
        for e in ents:
            fh.write(sfd_line(e) + "\n")
        fh.write("==end\n")


def wrapper_code(e, funcs):
    """The client-side inline for a lowered or variable-argument function."""
    f = e.f
    if f.variadic:
        fixed = ", ".join(p.decl() for p in f.params)
        names = ", ".join(p.name for p in f.params)
        last = f.params[-1].name
        body = ("  va_list ap; %s rc; va_start(ap, %s);\n  rc = %s(%s, ap);\n  va_end(ap);\n  return rc;"
                % (f.ret, last, e.name, names)) if f.ret != "void" else \
               ("  va_list ap; va_start(ap, %s);\n  %s(%s, ap);\n  va_end(ap);" % (last, e.name, names))
        return "%s %s(%s, ...){\n%s\n}" % (f.ret, f.name, fixed, body)
    args = ", ".join(p.decl() for p in f.params) or "void"
    pre, call = [], []
    for p in f.params:
        if is_wide(p.ctype):
            if base_type(p.ctype) == "double":
                call += ["SQLITE3_DHI(%s)" % p.name, "SQLITE3_DLO(%s)" % p.name]
            else:
                call += ["(ULONG)((sqlite3_uint64)(%s) >> 32)" % p.name,
                         "(ULONG)((sqlite3_uint64)(%s) & 0xffffffffUL)" % p.name]
        else:
            call.append(p.name)
    if is_wide(f.ret):
        call.append("r")
        if base_type(f.ret) == "double":
            join = "return SQLITE3_DJOIN(r[0], r[1]);"
        else:
            join = "return (%s)(((sqlite3_uint64)r[0] << 32) | r[1]);" % f.ret
        return ("%s %s(%s){\n  ULONG r[2];\n  %s(%s);\n  %s\n}"
                % (f.ret, f.name, args, e.name, ", ".join(call), join))
    ret = "return " if f.ret != "void" else ""
    return "%s %s(%s){\n  %s%s(%s);\n}" % (f.ret, f.name, args, ret, e.name, ", ".join(call))


HEADER_PRE = """\
/* Client header for sqlite3.library: upstream's sqlite3.h with the library
** boundary rules applied. Generated by tools/genif.py: do not edit.
**
** The declarations upstream gives for functions whose arguments or results
** are 64-bit integers, doubles or "...", and the three data exports, are
** replaced by the forms below. Calls look exactly like upstream's.
*/
"""

HEADER_POST = """

/* ---- Amiga library boundary --------------------------------------------- */
#ifndef SQLITE3_AMIGA_BOUNDARY
#define SQLITE3_AMIGA_BOUNDARY

#ifdef SQLITE3_HOST_ABI
typedef unsigned int ULONG;      /* the ABI test runs on a 64-bit host */
#else
#include <exec/types.h>
#endif
#include <string.h>

#define sqlite3_version (sqlite3_libversion())

/* The calls, and the inline functions below, use SQLite3Base. It is declared here unless __NOLIBBASE__ is defined:
** then declare it (or define it as a macro) before including this, so that it can be used at file scope.
** A macro must not use a name that is also a parameter or variable here, such as ctx, db or r: use an unusual one. */

#ifdef __GNUC__
#  define SQLITE3_INLINE static __inline
#else
#  define SQLITE3_INLINE static inline        /* vbcc */
#endif

/* A double or 64-bit integer crosses as two ULONGs, high then low. */
SQLITE3_INLINE ULONG sqlite3__dhi(double d){ sqlite3_uint64 b; memcpy(&b, &d, 8); return (ULONG)(b >> 32); }
SQLITE3_INLINE ULONG sqlite3__dlo(double d){ sqlite3_uint64 b; memcpy(&b, &d, 8); return (ULONG)(b & 0xffffffffUL); }
SQLITE3_INLINE double sqlite3__djoin(ULONG hi, ULONG lo){
  sqlite3_uint64 b = ((sqlite3_uint64)hi << 32) | lo; double d; memcpy(&d, &b, 8); return d; }
#define SQLITE3_DHI(d) sqlite3__dhi(d)
#define SQLITE3_DLO(d) sqlite3__dlo(d)
#define SQLITE3_DJOIN(h, l) sqlite3__djoin((h), (l))

/* Wrappers are inline in client code; the link library compiles them once. */
#ifdef SQLITE3_BUILD_STUBS
#  define SQLITE3_WRAP
#else
#  define SQLITE3_WRAP SQLITE3_INLINE
#endif

#if defined(SQLITE3_HOST_ABI)
#  include "host_calls.h"            /* the ABI test: entries called directly */
#elif defined(SQLITE3_BUILD_STUBS)
#  include <clib/sqlite3_protos.h>   /* sfdc --mode=clib: the entries as functions */
#elif defined(__VBCC__)
#  ifndef __NOLIBBASE__
struct Library;
extern struct Library *SQLite3Base;  /* set by OpenLibrary("sqlite3.library", ...) */
#  endif
#  include <proto/exec.h>
#  include <inline/sqlite3_vbcc.h>   /* sfdc --target=m68kvbcc-unknown-amigaos --mode=macros */
#else
#  ifndef __NOLIBBASE__
struct Library;
extern struct Library *SQLite3Base;  /* set by OpenLibrary("sqlite3.library", ...) */
#  endif
#  include <proto/exec.h>
#  include <inline/sqlite3.h>        /* sfdc --mode=macros output */
#endif

#ifdef __cplusplus
extern "C" {
#endif
"""

# sfdc's own proto header brings in prototypes that sqlite3.h's macros clash with.
PROTO = """\
/* Generated by tools/genif.py: do not edit. sqlite3.h has the calls, and declares SQLite3Base
** unless __NOLIBBASE__ is defined. */
#include <sqlite3.h>
"""

HEADER_END = """
#ifdef __cplusplus
}
#endif
#endif /* SQLITE3_AMIGA_BOUNDARY */
"""


def write_header(path, raw, funcs, ents):
    # Cut the declarations of lowered and variable-argument functions, the data
    # exports, and every function that is not a vector (so using one is a compile
    # error and not a link error), from upstream's text.
    t = strip_comments(raw)
    cuts = []
    wrapped = {e.f.name: e for e in ents if e.lowered or e.f.variadic}
    exported = {e.f.name for e in ents}
    # "..." functions that use upstream's own va_list function get their inline too.
    for name, sib in VARARGS_FORM.items():
        if sib in funcs and any(e.name == sib for e in ents):
            f = funcs[name]
            wrapped[name] = Entry(f, sib, list(f.params) + [Param("va_list", "ap")], f.ret, False, True)
    ents = ents + [w for w in wrapped.values() if w not in ents]
    for n, f in funcs.items():
        if n in wrapped or n not in exported:
            cuts.append(f.span)
    for m in re.finditer(r"SQLITE_API\s+SQLITE_EXTERN\s+[^;]*sqlite3_(?:version|temp_directory|data_directory)\b[^;]*;", t):
        cuts.append((m.start(), m.end()))
    if sum(1 for m in re.finditer(r"SQLITE_EXTERN\s+[^;]*sqlite3_(?:version|temp_directory|data_directory)\b", t)) < 3:
        sys.exit("genif: upstream no longer declares the three data exports as expected")
    out, pos = [], 0
    for s, e in sorted(cuts):
        out.append(raw[pos:s])
        pos = e
    out.append(raw[pos:])
    body = "".join(out)
    with output(path) as fh:
        fh.write(HEADER_PRE)
        # sqlite3.h ends with its #endif; the boundary section goes inside it.
        idx = body.rstrip().rfind("#endif")
        fh.write(body[:idx])
        fh.write(HEADER_POST)
        # The link library's stubs include this header too; only one object (src/stub_wrappers.c) defines the wrappers.
        fh.write("#if !defined(SQLITE3_BUILD_STUBS) || defined(SQLITE3_DEFINE_WRAPPERS)\n\n")
        for e in ents:
            if e.lowered or e.f.variadic:
                fh.write(wrapper_code_static(e, funcs) + "\n\n")
        fh.write("#endif /* wrappers */\n")
        fh.write(HEADER_END)
        fh.write(body[idx:])


def wrapper_code_static(e, funcs):
    code = wrapper_code(e, funcs)
    return "SQLITE3_WRAP " + code


def write_missing(path, excluded_path, excluded, funcs, ents):
    """What a client may miss: the names and reasons in excluded.txt, then the functions this build does not compile in."""
    have = {e.f.name for e in ents} | {n for n, sib in VARARGS_FORM.items() if any(e.name == sib for e in ents)}
    text = open(excluded_path).read()
    m = re.match(r"(#.*\n)+\n", text)  # its opening comment, which is for maintainers
    if not m:
        sys.exit("genif: %s must start with a comment and a blank line" % excluded_path)
    text = text[m.end():]
    with output(path) as fh:
        fh.write("# SQLite functions that sqlite3.library does not have, with the reason.\n\n")
        fh.write(text.rstrip() + "\n\n")
        fh.write("# Not compiled into this build of SQLite.\n")
        for n in funcs:
            if n not in have and n not in excluded:
                fh.write(n + "\n")
        fh.write("\n# Variables, which a library cannot export. (sqlite3_version is a macro in the client header.)\n"
                 "sqlite3_temp_directory\nsqlite3_data_directory\n")


def write_lib(out, ents):
    with output(os.path.join(out, "lib_entries.c")) as fh:
        fh.write("/* Generated by tools/genif.py: do not edit. One register-argument entry per\n"
                 "** vector; each calls the real function through the boundary rules. */\n")
        fh.write('#include "amilib.h"\n#include "lib_entries.h"\n\n')
        for e in ents:
            fh.write(entry_code(e) + "\n\n")
    with output(os.path.join(out, "lib_table.inc")) as fh:
        for e in ents:
            fh.write("  (APTR)ent_%s,\n" % e.name)
    with output(os.path.join(out, "lib_entries.h")) as fh:
        fh.write("/* Generated by tools/genif.py: do not edit. The library entries, for the vector table; lib_entries.c\n"
                 "** includes it, so that the compiler checks each definition against its declaration. */\n"
                 "#ifndef REG\n#  ifdef __mc68000__\n#    error \"include amilib.h before lib_entries.h: it defines REG\"\n"
                 "#  else\n#    define REG(r)             /* the host ABI test has no registers */\n#  endif\n#endif\n")
        for e in ents:
            fh.write("%s ent_%s(%s);\n" % (e.ret, e.name, entry_sig(e)))
    with output(os.path.join(out, "host_calls.h")) as fh:
        fh.write("/* Generated: host-only, maps the library calls onto the entries. */\n")
        for e in ents:
            names = ", ".join("a%d" % i for i in range(len(e.params)))
            if names:
                fh.write("#define %s(%s) ent_%s(0, %s)\n" % (e.name, names, e.name, names))
            else:
                fh.write("#define %s() ent_%s(0)\n" % (e.name, e.name))
        fh.write('#include "lib_entries.h"\n')


def call_macros(ents):
    """sfdc's output calls the library through macros named for the shape of the call:
    LP<args>[NR][FP[<function pointers>]]. The toolchain's inline/macros.h lacks some shapes
    (create_function_v2 is LP9FP4), and some of its macros (LP6, LP8, LP9 and those with
    function pointers) work out the library base after loading the arguments into registers,
    so a base that is a function call destroys them. These, one for each shape in use, work
    it out first. They have names of their own (SQLITE3_LP...), which tools/sfdc-macros.sed
    puts into sfdc's output."""
    shapes = set()
    for e in ents:
        shapes.add((len(e.params), e.ret == "void", sum(1 for p in e.params if p.fnptr)))
    out = ["/* Generated by tools/genif.py: do not edit. The call macros inline/sqlite3.h uses,\n"
           "** in place of the toolchain's inline/macros.h: these work out the library base before the arguments are in\n"
           "** their registers. */\n"
           "#ifndef SQLITE3_MACROS_H\n#define SQLITE3_MACROS_H\n"]
    for n, nr, k in sorted(shapes):
        name = "SQLITE3_LP%d%s%s" % (n, "NR" if nr else "", "FP%d" % k if k > 1 else "FP" if k else "")
        args = "".join(", t%d, v%d, r%d" % (i, i, i) for i in range(1, n + 1))
        fpts = "".join(", fpt%d" % i for i in range(1, k + 1)) if k > 1 else ", fpt" if k else ""
        typedefs = "".join("   typedef fpt%d __attribute__((unused)); \\\n" % i for i in range(1, k + 1)) if k > 1 else \
                   "   typedef fpt __attribute__((unused)); \\\n" if k else ""
        L = ["#define %s(offs, %s%s, bt, bn%s) \\\n({ \\\n%s" % (
            name, "name" if nr else "rt, name", args, fpts, typedefs)]
        for i in range(1, n + 1):
            L.append("   t%d _##name##_v%d = (v%d); \\\n" % (i, i, i))
        L.append("   void *const _##name##_bv = (bn); \\\n")
        if nr:
            L.append("   { \\\n      register int _d0 __asm(\"d0\"); \\\n      register int _d1 __asm(\"d1\"); \\\n")
        else:
            L.append("   rt _##name##_re2 = \\\n   ({ \\\n      register int _d1 __asm(\"d1\"); \\\n")
        L.append("      register int _a0 __asm(\"a0\"); \\\n      register int _a1 __asm(\"a1\"); \\\n")
        if not nr:
            L.append("      register rt _##name##_re __asm(\"d0\"); \\\n")
        for i in range(1, n + 1):
            L.append("      register t%d _n%d __asm(#r%d) = _##name##_v%d; \\\n" % (i, i, i, i))
        L.append("      register void *const _##name##_bn __asm(\"a6\") = _##name##_bv; \\\n")
        ins = "".join(', "rf"(_n%d)' % i for i in range(1, n + 1))
        if nr:
            L.append("      __asm volatile (\"jsr a6@(-\"#offs\":W)\" \\\n"
                     "      : \"=r\" (_d0), \"=r\" (_d1), \"=r\" (_a0), \"=r\" (_a1) \\\n"
                     "      : \"r\" (_##name##_bn)%s \\\n"
                     "      : \"fp0\", \"fp1\", \"cc\", \"memory\"); \\\n   } \\\n})\n" % ins)
        else:
            L.append("      __asm volatile (\"jsr a6@(-\"#offs\":W)\" \\\n"
                     "      : \"=r\" (_##name##_re), \"=r\" (_d1), \"=r\" (_a0), \"=r\" (_a1) \\\n"
                     "      : \"r\" (_##name##_bn)%s \\\n"
                     "      : \"fp0\", \"fp1\", \"cc\", \"memory\"); \\\n"
                     "      _##name##_re; \\\n   }); \\\n   _##name##_re2; \\\n})\n" % ins)
        out.append("".join(L))
    out.append("#endif\n")
    return "\n".join(out)


def real_call(e, pfx=""):
    """The expression that calls the real function with the original types. pfx names where
    the arguments live: nothing for the entry's own parameters, "f->" inside a stack thunk."""
    f = e.f
    args = []
    it = iter(e.params)
    for p in f.params:
        if is_wide(p.ctype):
            hi, lo = next(it), next(it)
            if base_type(p.ctype) == "double":
                args.append("amilib_dbl(%s%s, %s%s)" % (pfx, hi.name, pfx, lo.name))
            else:
                args.append("(%s)(((sqlite3_uint64)%s%s << 32) | %s%s)" % (p.ctype, pfx, hi.name, pfx, lo.name))
        else:
            q = next(it)
            args.append(("*" + pfx + q.name) if (pfx and q.ctype == "va_list") else pfx + q.name)
    if f.name in OVERRIDE:  # hand-written: it also gets the caller's library base
        args.insert(0, pfx + "base")
    return "%s(%s)" % (OVERRIDE.get(f.name, f.name), ", ".join(args))


def call_expr(e, pfx=""):
    f = e.f
    if f.variadic:
        names = [("*" + pfx + p.name) if (pfx and p.ctype == "va_list") else pfx + p.name for p in e.params]
        if e.name in OVERRIDE:
            names.insert(0, pfx + "base")
        return "%s(%s)" % (OVERRIDE.get(e.name, "amilib_" + e.name), ", ".join(names))
    return real_call(e, pfx)


def body(e, pfx="", store=None):
    """The statements of an entry. store names where a plain result goes (a stack thunk's
    frame); None returns it."""
    call = call_expr(e, pfx)
    f = e.f
    if is_wide(f.ret):
        if base_type(f.ret) == "double":
            return ("  double v = %s;\n  %spResult[0] = amilib_dhi(v);\n  %spResult[1] = amilib_dlo(v);"
                    % (call, pfx, pfx))
        return ("  sqlite3_uint64 v = (sqlite3_uint64)%s;\n  %spResult[0] = (ULONG)(v >> 32);\n"
                "  %spResult[1] = (ULONG)(v & 0xffffffffUL);" % (call, pfx, pfx))
    if e.ret == "void":
        return "  %s;" % call
    return "  %s = %s;" % (store, call) if store else "  return %s;" % call



def entry_sig(e):
    """The parameters of an entry, with the registers they arrive in. The definition and the declaration in
    lib_entries.h use this one string: with this compiler the registers are part of the function's type."""
    return ", ".join(["void *base REG(a6)"] + ["%s REG(%s)" % (p.decl(), r) for p, r in zip(e.params, e.regs)])


def entry_code(e):
    sig = entry_sig(e)
    if not e.deep:
        return "/* shallow */\n%s ent_%s(%s)\n{\n  (void)base;\n%s\n}" % (e.ret, e.name, sig, body(e))
    # Deep: if the caller's stack is short, run on a stack of the library's. The arguments are
    # packed into a frame on the caller's stack and the thunk reads them from there.
    # A va_list is an array type on some hosts and cannot be copied into a frame; the frame
    # holds a pointer to the entry's own (which lives as long as the call).
    fields = ["  void *base;"] + [("  va_list *%s;" % p.name) if p.ctype == "va_list" else "  %s;" % p.decl()
                                   for p in e.params]
    if e.ret != "void" and not is_wide(e.f.ret):
        fields.append("  %s r;" % e.ret)
    sets = ["  f.base = base;"] + [("  f.%s = &%s;" % (p.name, p.name)) if p.ctype == "va_list"
                                 else "  f.%s = %s;" % (p.name, p.name) for p in e.params]
    direct = body(e).replace("\n", "\n  ").lstrip()
    if e.ret == "void" or is_wide(e.f.ret):
        direct += "\n    return;"          # the frame path below must not run as well
    out = ["/* deep */", "struct F_%s {\n%s\n};" % (e.name, "\n".join(fields)),
           "static void th_%s(void *vf)\n{\n  struct F_%s *f = (struct F_%s *)vf;\n%s\n}"
           % (e.name, e.name, e.name, body(e, "f->", "f->r")),
           "%s ent_%s(%s)\n{\n  struct F_%s f;\n  if( !amilib_switch() ){\n  %s\n  }\n%s\n  amilib_run(th_%s, &f);\n%s\n}"
           % (e.ret, e.name, sig, e.name, direct, "\n".join(sets), e.name,
              "  return f.r;" if (e.ret != "void" and not is_wide(e.f.ret)) else "")]
    return "\n".join(out)


if __name__ == "__main__":
    sys.exit(main())
