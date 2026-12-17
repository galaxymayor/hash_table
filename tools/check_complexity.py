#!/usr/bin/env python3
"""Checks that every public class and function in the ht headers documents its complexity.

Rule (docs/SPEC.md section 3): each public class, class template, function and member function must be preceded by a
comment block that contains a `Time:` line stating the cost in big-O notation (`O(...)`), for example

    // Looks up a key.
    // Time: O(1) expected  Space: O(1)

What is checked
    * struct/class/union definitions, free functions, member functions, constructors, operators, function templates;
    * only public API: namespace `detail`, anonymous namespaces, and private/protected class sections are skipped.
What is not checked
    * `= default` / `= delete` functions, concepts, aliases, variables, enums, forward declarations, data members.
A declaration can opt out with a `// complexity-lint: ignore` comment on the line directly above it.

This is a lightweight scanner, not a C++ parser. It handles the constructs used in this repository; if it
misclassifies something, restructure the declaration or add the ignore comment.

Usage: check_complexity.py [path ...]   (default: include/ht)   Exit status 1 if any declaration is missing the line.
"""

from __future__ import annotations

import re
import sys
from dataclasses import dataclass
from pathlib import Path

IGNORE_MARK = "complexity-lint: ignore"


@dataclass
class Finding:
    path: str
    line: int
    kind: str
    name: str
    problem: str

    def __str__(self) -> str:
        return f"{self.path}:{self.line}: {self.kind} '{self.name}': {self.problem}"


def blank_out(text: str) -> str:
    """Replaces comments and string/char literals by spaces (keeping newlines) so braces in them are invisible."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        two = text[i : i + 2]
        if two == "//":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
        elif two == "/*":
            end = text.find("*/", i + 2)
            end = n if end == -1 else end + 2
            out.extend("\n" if ch == "\n" else " " for ch in text[i:end])
            i = end
        elif c == '"' or c == "'":
            quote = c
            out.append(quote)
            i += 1
            while i < n and text[i] != quote:
                if text[i] == "\\" and i + 1 < n:
                    out.append(" ")
                    i += 1
                out.append(" " if text[i] != "\n" else "\n")
                i += 1
            if i < n:
                out.append(quote)
                i += 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def skip_balanced(code: str, pos: int, open_ch: str, close_ch: str) -> int:
    """pos is at open_ch; returns the index just past the matching close_ch."""
    depth = 0
    n = len(code)
    while pos < n:
        if code[pos] == open_ch:
            depth += 1
        elif code[pos] == close_ch:
            depth -= 1
            if depth == 0:
                return pos + 1
        pos += 1
    return n


def read_declaration(code: str, pos: int) -> tuple[int, str]:
    """Reads from pos up to the first ';' or '{' outside parentheses/brackets. Returns (index of terminator, text)."""
    depth = 0
    i, n = pos, len(code)
    while i < n:
        c = code[i]
        if c in "([":
            depth += 1
        elif c in ")]":
            depth -= 1
        elif depth == 0 and c in ";{}":
            break
        i += 1
    return i, code[pos:i]


def strip_prefixes(decl: str) -> str:
    """Removes the template<...> header, [[attributes]] and leading whitespace from a declaration."""
    s = decl.strip()
    while True:
        m = re.match(r"template\s*<", s)
        if m:
            depth, j = 0, m.end() - 1
            while j < len(s):
                if s[j] == "<":
                    depth += 1
                elif s[j] == ">":
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            s = s[j + 1 :].strip()
            continue
        m = re.match(r"\[\[.*?\]\]", s, re.S)
        if m:
            s = s[m.end() :].strip()
            continue
        return s


def classify(decl: str, terminator: str) -> tuple[str, str]:
    """Returns (kind, name); kind is one of namespace, class, function, other."""
    s = strip_prefixes(decl)
    m = re.match(r"(?:inline\s+)?namespace\b\s*([\w:]*)", s)
    if m:
        return "namespace", m.group(1)
    if re.match(r"(concept|using|typedef|enum|static_assert|extern)\b", s):
        return "other", ""
    m = re.match(r"(struct|class|union)\s+(?:\[\[.*?\]\]\s*)?(\w+)", s, re.S)
    if m and terminator == "{":
        return "class", m.group(2)
    if m:
        return "other", ""  # forward declaration or `struct X x;`
    probe = re.sub(r"operator\s*(\(\)|\[\]|<=>|[^\s\w(]+|\s\w+)", "operator_", s)
    paren = probe.find("(")
    eq = probe.find("=")
    if paren != -1 and (eq == -1 or paren < eq):
        before = probe[:paren]
        names = re.findall(r"[~\w]+", before)
        if names and names[-1] not in ("if", "while", "for", "switch", "return", "decltype", "sizeof", "alignas", "noexcept"):
            name = names[-1]
            om = re.search(r"operator\s*[^\s\w(]+|operator\s*\(\)", s)
            return "function", om.group(0) if om else name
    return "other", ""


def is_defaulted(decl: str) -> bool:
    return re.search(r"=\s*(default|delete)\s*$", decl.strip()) is not None


def comment_block_above(lines: list[str], line_index: int) -> list[str]:
    """The contiguous // comment lines directly above line_index (0-based), top to bottom."""
    block: list[str] = []
    i = line_index - 1
    while i >= 0 and lines[i].lstrip().startswith("//"):
        block.append(lines[i].strip())
        i -= 1
    block.reverse()
    return block


def documents_complexity(block: list[str]) -> str | None:
    """None if the block has a Time: line with O(...) notation, otherwise the problem."""
    text = "\n".join(block)
    if IGNORE_MARK in text:
        return None
    m = re.search(r"Time:(.*?)(?:\bSpace:|\n\s*//\s*\n|$)", text, re.S)
    if not m:
        return "missing a 'Time:' line in the comment above"
    if not re.search(r"O\(", m.group(1)):
        return "'Time:' line has no O(...) notation"
    return None


@dataclass
class Scope:
    kind: str  # file, namespace, class
    name: str
    public: bool  # members are part of the public API
    checked: bool  # declarations here must be documented


def check_text(text: str, path: str) -> list[Finding]:
    lines = text.split("\n")
    code = blank_out(text)
    line_starts = [0]
    for ch_index, ch in enumerate(code):
        if ch == "\n":
            line_starts.append(ch_index + 1)

    def line_of(offset: int) -> int:
        lo, hi = 0, len(line_starts) - 1
        while lo < hi:
            mid = (lo + hi + 1) // 2
            if line_starts[mid] <= offset:
                lo = mid
            else:
                hi = mid - 1
        return lo  # 0-based

    findings: list[Finding] = []
    scopes = [Scope("file", "", True, True)]
    pos, n = 0, len(code)
    while pos < n:
        if code[pos].isspace():
            pos += 1
            continue
        if code[pos] == "#":  # preprocessor line, possibly continued
            while pos < n and code[pos] != "\n":
                if code[pos] == "\\" and pos + 1 < n and code[pos + 1] == "\n":
                    pos += 1
                pos += 1
            continue
        if code[pos] == "}":
            if len(scopes) > 1:
                scopes.pop()
            pos += 1
            while pos < n and code[pos] in " \t":
                pos += 1
            if pos < n and code[pos] == ";":
                pos += 1
            continue
        if code[pos] == ";":
            pos += 1
            continue
        scope = scopes[-1]
        m = re.match(r"(public|private|protected)\s*:(?!:)", code[pos : pos + 16])
        if m:
            scope.public = m.group(1) == "public"
            pos += m.end()
            continue
        if code[pos] == "{":  # stray block (e.g. the body of a constructor after a brace initializer)
            pos = skip_balanced(code, pos, "{", "}")
            continue
        term_index, decl = read_declaration(code, pos)
        terminator = code[term_index] if term_index < n else ";"
        kind, name = classify(decl, terminator)
        start_line = line_of(pos)
        if kind == "namespace":
            if terminator == "{":
                quiet = name == "" or name == "detail" or name.endswith("::detail")
                scopes.append(Scope("namespace", name, True, scope.checked and not quiet))
                pos = term_index + 1
            else:
                pos = term_index + 1
            continue
        needs_check = scope.checked and scope.public and kind in ("class", "function")
        if kind == "function" and is_defaulted(decl):
            needs_check = False
        if needs_check:
            problem = documents_complexity(comment_block_above(lines, start_line))
            if problem:
                findings.append(Finding(path, start_line + 1, kind, name, problem))
        if kind == "class":
            struct_default_public = re.match(r"\s*(?:\[\[.*?\]\]\s*)?", "") is not None
            head = strip_prefixes(decl)
            is_struct = head.startswith(("struct", "union"))
            scopes.append(Scope("class", name, is_struct, scope.checked and scope.public))
            pos = term_index + 1
            continue
        if terminator == "{":
            pos = skip_balanced(code, term_index, "{", "}")
            while pos < n and code[pos] in " \t\n":
                pos += 1
            if pos < n and code[pos] == ";":
                pos += 1
        else:
            pos = term_index + 1
    return findings


def collect(paths: list[str]) -> list[Path]:
    files: list[Path] = []
    for p in map(Path, paths):
        if p.is_dir():
            files.extend(sorted(q for q in p.rglob("*") if q.suffix in (".hpp", ".h", ".hh", ".ipp")))
        elif p.is_file():
            files.append(p)
        else:
            print(f"check_complexity: no such path: {p}", file=sys.stderr)
            sys.exit(2)
    return files


def main(argv: list[str]) -> int:
    paths = argv[1:] or ["include/ht"]
    findings: list[Finding] = []
    for file in collect(paths):
        findings.extend(check_text(file.read_text(encoding="utf-8"), file.as_posix()))
    for f in findings:
        print(f)
    if findings:
        print(f"check_complexity: {len(findings)} undocumented public declaration(s)", file=sys.stderr)
        return 1
    print("check_complexity: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
