#!/usr/bin/env python3
"""genautodoc.py - makes sqlite3.library's autodocs (sqlite3.doc).

The function descriptions come from the comments of upstream's sqlite3.h, the
registers and offsets from genif.py's rules and the entry list, and everything
else (argument names, purposes, inputs, results, Amiga notes, --background--)
from interface/autodoc.txt.

Every function a program can call is listed under its C name. One whose library
vector has another shape (64-bit values, doubles, "...") shows both.

It stops, and writes nothing, if a function has no entry in autodoc.txt or the
entry does not fit the function, and if the text it made has markup left in it,
characters that are not ASCII, or lines that are too long.

Usage: genautodoc.py --header H --entries E --excluded X --text T --out FILE
"""
import argparse
import re
import sys
import textwrap

import genif

LIB = "sqlite3.library"
WIDTH = 77
SECTION, BODY = "   ", " " * 8

CALLBACK_NOTE = ("Callbacks are called with the standard C convention, arguments on the stack, and run on the stack SQLite is "
                 "using. Declare them __saveds in a program compiled for small data. See --background--.")

CALLBACK_STRUCTS = re.compile(r"\bsqlite3_(module|vfs|io_methods|mutex_methods|mem_methods|pcache_methods2?)\b")

errors = []


def error(fmt, *args):
    errors.append(fmt % args)


# ---- interface/autodoc.txt ----------------------------------------------------------------

class Doc:
    """What autodoc.txt says about one function."""

    def __init__(self, name, args, result):
        self.name, self.args, self.result = name, args, result
        self.purpose, self.items, self.notes = "", {}, []


def read_text(path):
    glossary, background, docs, doc, mode, item = {}, [], {}, None, None, None
    for n, line in enumerate(open(path), 1):
        line = line.rstrip()
        if mode == "background" and not line.startswith(("@", "%")):
            background.append(line)
            continue
        if line.startswith("#") or not line:
            item = None
            continue
        if line.startswith("%"):
            mode, doc, item = line[1:], None, None
            if mode not in ("glossary", "background"):
                error("%s:%d: unknown section %s", path, n, line)
            continue
        if line.startswith("@"):
            m = re.match(r"^@(\w+)\((.*?)\)(?: = (\w+))?$", line)
            if not m:
                sys.exit("genautodoc: %s:%d: not @function(arguments) = result" % (path, n))
            if m.group(1) in docs:
                error("%s:%d: a second entry for %s", path, n, m.group(1))
            args = [a.strip() for a in m.group(2).split(",")] if m.group(2) else []
            doc = docs[m.group(1)] = Doc(m.group(1), args, m.group(3))
            mode, item = "function", None
            continue
        if line.startswith(" ") and item:
            where, key = item
            where[key] += " " + line.strip()
            continue
        m = re.match(r"^(\w+) -- (.*)$", line)
        if m:
            where = doc.items if doc else glossary
            if m.group(1) in where:
                error("%s:%d: %s is described twice", path, n, m.group(1))
            where[m.group(1)] = m.group(2)
            item = (where, m.group(1))
        elif doc and line.startswith("NOTE "):
            doc.notes.append(line[5:])
            item = (doc.notes, len(doc.notes) - 1)
        elif doc and not doc.purpose:
            doc.purpose, item = line, None
        else:
            error("%s:%d: cannot tell what this line is", path, n)
    for d in docs.values():
        if not d.purpose:
            error("%s: %s has no line that says what it is for", path, d.name)
    return glossary, background, docs


# ---- upstream's comments ------------------------------------------------------------------

ENTITIES = {"nbsp": " ", "gt": ">", "lt": "<", "amp": "&", "rarr": "->", "times": "x", "#91": "[", "#93": "]", "quot": '"',
            "le": "<=", "ge": ">=", "mdash": "--", "ndash": "-"}
INLINE = {"b", "i", "em", "u", "a", "tt", "code", "span", "strong", "center"}
BLOCK = {"p", "br", "ul", "ol", "li", "dl", "dt", "dd", "table", "tr", "th", "td", "pre", "blockquote", "h1", "h2", "h3", "h4"}
TAG = re.compile(r"<(/?)(%s)\b([^<>]*)>" % "|".join(sorted(INLINE | BLOCK, key=len, reverse=True)), re.I)


def comment_of(raw, func):
    """The CAPI3REF comment that describes func: its title and its text."""
    start = raw.rfind("/*\n** CAPI3REF: ", 0, func.span[0])
    text = raw[start:raw.index("*/", start)]
    lines = [re.sub(r"^\*\* ?", "", l) for l in text.split("\n")[1:]]
    title, lines = lines[0][len("CAPI3REF: "):].strip(), lines[1:]
    if lines and re.match(r"^ {1,}\S", lines[0]) and title.endswith(("And", "Of", "The", "A")):
        title, lines = title + " " + lines[0].strip(), lines[1:]
    title = title.rstrip(".")
    out, skip = [], False
    for l in lines:
        if re.match(r"^\s*(METHOD|KEYWORDS|CONSTRUCTOR|DESTRUCTOR):", l):
            skip = True
            continue
        if skip and l.startswith("  "):
            continue       # a long KEYWORDS line goes on
        skip = False
        out.append(l)
    return start, title, "\n".join(out)


def unlink(text, links):
    """[target|text], [name] and [[anchor]] as plain text; the targets go to links."""
    text = re.sub(r"\[\[[^\[\]]*\]\]", "", text)
    text = re.sub(r"\s*\(\[dateof:[^\[\]]*\]\)", "", text)      # their web pages put a date here

    def one(m):
        target, _, shown = m.group(1).partition("|")
        links.extend(re.findall(r"\bsqlite3_\w+", target))
        return (shown or target).strip()
    # A link is a name or a phrase, never the empty or numeric index of an array.
    text = re.sub(r"(?<![\w\]])\[((?![\d\s\]])[^\[\]]+)\]", one, text)
    return re.sub(r"\[(?=sqlite3_\w)", "", text)      # upstream forgot to close one


def entities(text):
    return re.sub(r"&(#?\w+);", lambda m: ENTITIES.get(m.group(1), m.group(0)), text)


class Render:
    """The comment's HTML as indented plain text lines."""

    def __init__(self, width):
        self.width, self.out, self.text = width, [], ""
        self.indent, self.stack, self.lead = 0, [], ""
        self.table = None

    def blank(self):
        if self.out and self.out[-1]:
            self.out.append("")

    def flush(self):
        text, self.text = " ".join(entities(self.text).split()), ""
        if not text:
            return
        pad = " " * self.indent
        first = pad[:len(pad) - len(self.lead)] + self.lead if self.lead else pad
        self.lead = ""
        self.out += textwrap.wrap(text, self.width, initial_indent=first, subsequent_indent=pad, break_long_words=False,
                                  break_on_hyphens=False)

    def para(self):
        self.flush()
        if not self.lead:
            self.blank()

    def open_tag(self, tag, attr):
        if tag in ("p", "h1", "h2", "h3", "h4"):
            self.para()
        elif tag == "br":
            if self.table is None:
                self.flush()
            else:
                self.text += " "
        elif tag in ("ul", "ol", "dl", "blockquote"):
            self.para()
            self.stack.append([tag, self.indent, 0])
            self.indent += {"ul": 2, "ol": 4, "dl": 0, "blockquote": 4}[tag]
        elif tag == "li":
            self.flush()       # an empty line between items comes from the source
            top = self.stack[-1] if self.stack else ["ul", 0, 0]
            if top[0] == "ol":
                m = re.search(r'value\s*=\s*"?(\d+)', attr)
                top[2] = int(m.group(1)) if m else top[2] + 1
                self.lead = ("%d." % top[2]).ljust(4)
            else:
                self.lead = "* "
        elif tag in ("dt", "dd"):
            top = self.stack[-1]
            if tag == "dt":
                self.para()
                self.indent = top[1]
            else:
                self.flush()
                self.lead = ""
                self.indent = top[1] + 4
        elif tag == "table":
            self.para()
            self.table = []
        elif tag == "tr":
            self.cell()        # a row or a cell need not be closed
            self.table.append([])
        elif tag in ("td", "th"):
            self.cell()
            self.table[-1].append(None)

    def cell(self):
        """The text since a <td> belongs to that cell."""
        if self.table and self.table[-1] and self.table[-1][-1] is None:
            self.table[-1][-1] = " ".join(entities(self.text).split())
        self.text = ""

    def close_tag(self, tag):
        if tag in ("ul", "ol", "dl", "blockquote"):
            self.para()
            if self.stack:
                self.indent = self.stack.pop()[1]
        elif tag == "li":
            self.flush()
        elif tag in ("p", "h1", "h2", "h3", "h4", "dd"):
            self.para()
        elif tag == "dt":
            self.flush()
        elif tag in ("td", "th", "tr"):
            self.cell()
        elif tag == "table":
            self.cell()
            self.draw_table()

    def draw_table(self):
        rows, self.table = [r for r in self.table if any(r)], None
        cols = max(len(r) for r in rows)
        rows = [r + [""] * (cols - len(r)) for r in rows]
        # The last column with text takes the width that is left, and wraps in it.
        while cols > 1 and not any(r[cols - 1] for r in rows):
            cols -= 1
        w = [max(len(r[c]) for r in rows) for c in range(cols)]
        room = self.width - self.indent - 2 * (cols - 1)
        word = [max((len(x) for r in rows for x in r[c].split()), default=0) for c in range(cols)]
        while sum(w) > room:       # the widest that still holds its longest word, or failing that the widest
            c = max(range(cols), key=lambda i: (w[i] > word[i], w[i]))
            w[c] -= 1
        for r in rows:
            cells = [textwrap.wrap(r[c], w[c], break_on_hyphens=False) or [""] for c in range(cols)]
            for k in range(max(len(c) for c in cells)):
                line = "  ".join((c[k] if k < len(c) else "").ljust(w[i]) for i, c in enumerate(cells))
                self.out.append((" " * self.indent + line).rstrip())
        self.blank()

    def pre(self, text):
        self.flush()
        self.blank()
        lines = [l.rstrip() for l in entities(TAG.sub("", text)).expandtabs().split("\n")]
        while lines and not lines[0]:
            lines.pop(0)
        while lines and not lines[-1]:
            lines.pop()
        cut = min([len(l) - len(l.lstrip()) for l in lines if l] or [0])
        self.out += [(" " * (self.indent + 2) + l[cut:]).rstrip() for l in lines]
        self.blank()

    def plain(self, text):
        """Text between tags: an empty line in it ends a paragraph."""
        if self.table is not None:
            self.text += text
            return
        parts = re.split(r"\n[ \t]*\n", text)
        for i, p in enumerate(parts):
            if i:
                self.para()
            self.text += p

    def run(self, html):
        at = 0
        while True:
            m = TAG.search(html, at)
            if not m:
                break
            self.plain(html[at:m.start()])
            tag, at = m.group(2).lower(), m.end()
            if tag == "pre" and not m.group(1):
                end = html.lower().index("</pre>", at)
                self.pre(html[at:end])
                at = end + len("</pre>")
            elif tag in BLOCK:
                self.close_tag(tag) if m.group(1) else self.open_tag(tag, m.group(3))
        self.plain(html[at:])
        self.flush()
        while self.out and not self.out[-1]:
            self.out.pop()
        return self.out


def render(text, links, name):
    # ^ marks a statement that upstream's tests cover; ^( ... )^ marks several.
    text = re.sub(r"\)\^", "", text)
    text = re.sub(r"\^\(", "", text).replace("^", "")
    text = unlink(text, links)
    # Upstream writes a "less than" as an entity, so any other < is a tag nobody taught Render.
    for m in re.finditer(r"<[/!A-Za-z][^\n]{0,30}", TAG.sub("", text)):
        error("%s: unknown tag in upstream's comment: %s", name, m.group(0))
    return Render(WIDTH - len(BODY)).run(text)


# ---- one autodoc --------------------------------------------------------------------------

def fold(text, first=BODY, rest=BODY):
    return textwrap.wrap(text, WIDTH, initial_indent=first, subsequent_indent=rest, break_long_words=False,
                         break_on_hyphens=False)


def call_lines(result, name, args, regs, tail=""):
    """result = name(args); with each register under its argument. Long calls go on in the next pair of lines."""
    head = ("%s = " % result if result else "") + name + "("
    pad = BODY + " " * min(len(head), 24)
    text, under = BODY + head, BODY + ("d0" if result else "")
    out = []
    cells = list(zip(args, regs)) + ([(tail, "")] if tail else [])
    for i, (a, r) in enumerate(cells):
        a = a + (", " if i < len(cells) - 1 else ");")
        if len(text) + len(a.rstrip()) > WIDTH and text.strip():
            out += [text.rstrip(), under.rstrip()]
            text = under = pad
        text, under = text + a, under.ljust(len(text)) + r
    if not cells:
        text += ");"
    out += [text, under.rstrip()]
    return [l for l in out if l.strip()]


def proto_lines(ret, name, params):
    head = ret + ("" if ret.endswith("*") else " ") + name + "("
    text = head + (", ".join(params) if params else "void") + ");"
    if len(BODY + text) <= WIDTH:
        return [BODY + text]
    out, line = [], BODY + head
    for i, p in enumerate(params):
        p += ", " if i < len(params) - 1 else ");"
        if len(line + p.rstrip()) > WIDTH:
            out.append(line.rstrip())
            line = BODY + "    "
        if len(line + p.rstrip()) > WIDTH:     # a callback with many arguments
            whole = re.sub(r"(?<!,) ", "\0", p)     # break it after a comma only
            *lines, line = [l.replace("\0", " ") for l in
                            textwrap.wrap(whole, WIDTH, initial_indent=line, subsequent_indent=line + "    ")]
            out += lines
            p = " "
        line += p
    return out + [line.rstrip()]


def rename(param, name):
    """The header's parameter under the name autodoc.txt gives it."""
    ctype = param.ctype
    if param.fnptr:
        ctype = ctype.replace("(*%s)" % param.name, "(*%s)" % name, 1)
        ctype = " ".join(ctype.split()).replace(" (*", "(*").replace("(*", " (*", 1).replace("* (*", "*(*")
        ctype = re.sub(r"\s*,\s*", ", ", ctype)
    return genif.Param(ctype, name, param.fnptr)


class Page:
    """One function: what the header, the entry list and autodoc.txt know about it."""

    def __init__(self, func, doc, bias):
        self.func, self.doc, self.name = func, doc, func.name
        args = [a for a in doc.args if a != "..."]
        if len(args) != len(func.params) or func.variadic != ("..." in doc.args):
            error("%s: autodoc.txt gives (%s), the header has %d arguments%s", func.name, ", ".join(doc.args),
                  len(func.params), " and ..." if func.variadic else "")
            self.entry = None
            return
        func.params = [rename(p, a) for p, a in zip(func.params, args)]
        if (func.ret == "void") != (doc.result is None):
            error("%s: it returns %s, but autodoc.txt gives %s", func.name, func.ret, doc.result or "no result")
        self.entry = genif.make_entry(func)
        self.vector = self.entry.name if self.entry else genif.VARARGS_FORM[func.name]
        self.callbacks = any(p.fnptr or CALLBACK_STRUCTS.search(p.ctype) for p in func.params)
        self.offset = bias.get(self.vector)
        if self.offset is None:
            error("%s: its vector %s is not in the entry list", func.name, self.vector)

    def synopsis(self, pages):
        f, d = self.func, self.doc
        args = [p.name for p in f.params]
        cproto = [p.decl() for p in f.params] + (["..."] if f.variadic else [])
        same = self.entry and self.vector == self.name
        # The library's own form of the call.
        entry = self.entry or pages[self.vector].entry
        regs = genif.assign_regs(entry.params, entry.name)
        names = [p.name for p in entry.params]
        if f.variadic:
            names[len(args):] = ["args"]
            names[:len(args)] = args
        vresult = d.result if entry.ret != "void" else None
        vector = call_lines(vresult, self.vector, names, regs)
        out = []
        if same:
            out += vector + [""] + proto_lines(f.ret, f.name, cproto)
        else:
            out += [l for l in call_lines(d.result, f.name, args, [""] * len(args), "..." if f.variadic else "")
                    if l.strip() != "d0"]
            out += [""] + proto_lines(f.ret, f.name, cproto)
            vparams = [genif.Param(p.ctype, n, p.fnptr).decl() for p, n in zip(entry.params, names)]
            out += ["", BODY + "The header makes this a call of the library's", ""]
            out += vector + [""] + proto_lines(entry.ret, self.vector, vparams)
        return out + ["", BODY + "Library offset -%d (-$%x)" % (self.offset, self.offset)]


def items(names, page, glossary, used):
    out = []
    for n in names:
        text = page.doc.items.get(n)
        if not text:
            text = glossary.get(n)
            used.add(n)
        if not text:
            error("%s: nothing says what %s is", page.name, n)
            continue
        out += fold("%s - %s" % (n, text), BODY, BODY + "    ")
    return out


def heading(name):
    title = "%s/%s" % (LIB, name)
    return title + title.rjust(max(WIDTH + 1 - len(title), len(title) + 2))


def section(out, name, lines):
    if lines:
        out += [SECTION + name] + lines + [""]


def make_background(lines):
    """Paragraphs are filled; a line that starts with a space is kept."""
    out, para = [], []
    for l in lines + [""]:
        if l and not l.startswith(" "):
            para.append(l)
            continue
        if para:
            text = " ".join(para)
            out += [SECTION + text] if len(para) == 1 and text.isupper() else fold(text)
            para = []
        out.append((BODY + l[4:]).rstrip() if l else "")
    while out and not out[0]:
        out.pop(0)
    return [l for i, l in enumerate(out) if l or (i and out[i - 1])]


def main():
    ap = argparse.ArgumentParser()
    for o in ("header", "entries", "excluded", "text", "out"):
        ap.add_argument("--" + o, required=True)
    a = ap.parse_args()

    raw, funcs = genif.parse_header(a.header)
    entries, excluded = genif.read_list(a.entries), set(genif.read_list(a.excluded))
    bias = {n: 30 + 6 * i for i, n in enumerate(entries)}
    glossary, background, docs = read_text(a.text)

    # The C names of what is in the library. The va_list forms this project added (sqlite3_vconfig and
    # so on) are not SQLite's: they are shown under the function they stand for.
    exported = {n[:-3] if n.endswith("_hl") else n for n in entries} | set(genif.VARARGS)
    exported = {n for n in exported if n in funcs and n not in excluded}
    for n in sorted(exported - set(docs)):
        error("%s has no entry in %s", n, a.text)
    for n in sorted(set(docs) - exported):
        error("%s is in %s, but not a function of the library", n, a.text)
    pages = {n: Page(funcs[n], docs[n], bias) for n in sorted(exported & set(docs))}
    if errors:
        return finish()

    # Upstream describes related functions together. The whole text goes with the first (in the
    # header's order), and the others refer to it.
    blocks = {}
    for p in sorted(pages.values(), key=lambda p: p.func.span):
        start, title, text = comment_of(raw, p.func)
        if start not in blocks:
            links = []
            title = " ".join(render(title, [], p.name))
            blocks[start] = (title, render(text, links, p.name), links, [])
        blocks[start][3].append(p)
    group = {p.name: b for b in blocks.values() for p in b[3]}

    toc = ["TABLE OF CONTENTS", "", LIB + "/--background--"] + ["%s/%s" % (LIB, n) for n in pages]
    out = ["\n".join(toc) + "\n"]
    out.append("\n".join([heading("--background--"), ""] + make_background(background)).rstrip() + "\n")
    used = set()
    for n, p in pages.items():
        f, d = p.func, p.doc
        title, body, links, mates = group[n]
        first = mates[0] is p
        page = [heading(n), ""]
        section(page, "NAME", fold("%s -- %s" % (n, d.purpose), BODY, BODY + "    "))
        section(page, "SYNOPSIS", p.synopsis(pages))
        if first:
            section(page, "FUNCTION", [(BODY + l).rstrip() for l in [title, ""] + body])
        else:
            section(page, "FUNCTION", fold("See %s(), which describes this function too (\"%s\")." % (mates[0].name, title)))
        section(page, "INPUTS", items(d.args[:len(f.params)], p, glossary, used) +
                (fold("... - the arguments that go with %s." % d.args[-2]) if f.variadic else []))
        if d.result:
            section(page, "RESULT", items([d.result], p, glossary, used))
        for i in set(d.items) - set(d.args) - {d.result}:
            error("%s: %s is described, but not an argument or the result", n, i)
        notes = list(d.notes)
        if first:
            # What is particular to the others belongs beside the text that describes them.
            for t in dict.fromkeys(t for m in mates for t in m.doc.notes):
                others = ", ".join(m.name + "()" for m in mates[1:] if t in m.doc.notes)
                if t in d.notes and others:
                    notes[notes.index(t)] += " This goes for %s too." % others
                elif others and t not in ("See %s()." % n, "See %s() for the rest." % n):
                    notes.append("%s: %s" % (others, t))
        if p.callbacks or (first and any(m.callbacks for m in mates)):
            notes.append(CALLBACK_NOTE)
        if first:
            gone = [l for l in dict.fromkeys(links) if l in funcs and l not in exported]
            if gone:
                notes.append("Mentioned above, but not in this library: %s." % ", ".join(g + "()" for g in gone))
        lines = []
        for t in notes:
            lines += ([""] if lines else []) + fold(t)
        section(page, "NOTES", lines)
        see = [m.name for m in mates] + links
        see = [s for s in dict.fromkeys(see) if s in exported and s != n]
        section(page, "SEE ALSO", fold(", ".join(s + "()" for s in see)))
        out.append("\n".join(page).rstrip() + "\n")
    for g in sorted(set(glossary) - used):
        error("the glossary's %s is not used", g)

    # The result, as its readers see it.
    for sheet in out[1:]:
        name = sheet.split("\n", 1)[0].split()[0]
        for k, l in enumerate(sheet.split("\n")):
            if k and len(l) > WIDTH + 1:
                error("%s: a line of %d characters: %s", name, len(l), l.strip())
            if re.search(r"[^\x20-\x7e]", l):
                error("%s: not plain ASCII: %s", name, l.strip())
            if TAG.search(re.sub(r"<\w+ [^=>]*>", "", l)) or re.search(r"\^|dateof:|&#?\w+;|\[\[|\]\]|\[[a-z][^\]]*\|", l) or re.search(r"\[(sqlite3_|SQLITE_)", l):
                error("%s: markup is left: %s", name, l.strip())
    if errors:
        return finish()
    genif.write_file(a.out, "\f\n".join(out))
    print("genautodoc: %d functions, %d lines" % (len(pages), sum(o.count("\n") for o in out)))
    return 0


def finish():
    for e in errors:
        print("genautodoc: " + e, file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
