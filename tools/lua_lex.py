#!/usr/bin/env python3
"""Splits the game's Lua 5.0 into tokens, and knows for each whether it runs when the file is
loaded or lies within a function. A search by lines gets that wrong as soon as there are
blocks in blocks, comments or long strings.
This Lua also takes `#` for a comment, and calls without parentheses: f 'x', f "x", f {t}.
"""
from __future__ import annotations

KEYWORDS = {
    "and", "break", "do", "else", "elseif", "end", "false", "for", "function",
    "if", "in", "local", "nil", "not", "or", "repeat", "return", "then",
    "true", "until", "while",
}

# What an `end` closes. Not `repeat`, which ends with `until`.
BLOCK_OPENERS = {"do", "then", "function"}


class Token:
    __slots__ = ("kind", "value", "line")

    def __init__(self, kind, value, line):
        self.kind, self.value, self.line = kind, value, line

    def __repr__(self):
        return f"Token({self.kind},{self.value!r},{self.line})"


def _long_bracket(src: str, i: int):
    """(level, where the text begins) if a long bracket begins at src[i], else None."""
    if src[i] != "[":
        return None
    j = i + 1
    level = 0
    while j < len(src) and src[j] == "=":
        level += 1
        j += 1
    if j < len(src) and src[j] == "[":
        return level, j + 1
    return None


def tokenize(src: str) -> list[Token]:
    toks: list[Token] = []
    i, line, n = 0, 1, len(src)

    while i < n:
        c = src[i]

        if c == "\n":
            line += 1
            i += 1
            continue
        if c in " \t\r":
            i += 1
            continue

        # -- a comment, or --[[ a long one ]]
        if src.startswith("--", i):
            lb = _long_bracket(src, i + 2)
            if lb:
                level, start = lb
                close = "]" + "=" * level + "]"
                end = src.find(close, start)
                end = n if end < 0 else end
                line += src.count("\n", i, end)
                i = end + len(close)
            else:
                end = src.find("\n", i)
                i = n if end < 0 else end
            continue

        # A `#` is a comment, because Lua 5.0 has no operator of that name.
        if c == "#":
            end = src.find("\n", i)
            i = n if end < 0 else end
            continue

        lb = _long_bracket(src, i)
        if lb:
            level, start = lb
            close = "]" + "=" * level + "]"
            end = src.find(close, start)
            end = n if end < 0 else end
            toks.append(Token("string", src[start:end], line))
            line += src.count("\n", i, end)
            i = end + len(close)
            continue

        if c in "'\"":
            quote = c
            j = i + 1
            buf = []
            while j < n and src[j] != quote:
                if src[j] == "\\" and j + 1 < n:
                    buf.append(src[j + 1])
                    j += 2
                    continue
                if src[j] == "\n":
                    break
                buf.append(src[j])
                j += 1
            toks.append(Token("string", "".join(buf), line))
            i = j + 1
            continue

        if c.isalpha() or c == "_":
            j = i
            while j < n and (src[j].isalnum() or src[j] == "_"):
                j += 1
            word = src[i:j]
            toks.append(Token("keyword" if word in KEYWORDS else "name",
                              word, line))
            i = j
            continue

        if c.isdigit():
            j = i
            while j < n and (src[j].isalnum() or src[j] == "." or
                             (src[j] in "+-" and src[j - 1] in "eE")):
                j += 1
            toks.append(Token("number", src[i:j], line))
            i = j
            continue

        # The longest first.
        for op in ("...", "==", "~=", "!=", "<=", ">=", "..", "::"):
            if src.startswith(op, i):
                toks.append(Token("op", op, line))
                i += len(op)
                break
        else:
            toks.append(Token("op", c, line))
            i += 1

    return toks


def block_depths(toks: list[Token]) -> list[int]:
    """For each token in how many functions it lies; 0 runs when the file is loaded. Blocks
    such as `if` and `for` are followed too, but only so that their `end` is not taken for a
    function's.
    """
    depths: list[int] = []
    func_depth = 0
    block_stack: list[str] = []   # "function" or "block"

    for t in toks:
        depths.append(func_depth)
        if t.kind != "keyword":
            continue
        if t.value == "function":
            block_stack.append("function")
            func_depth += 1
        elif t.value in ("do", "then"):
            block_stack.append("block")
        elif t.value == "end":
            if block_stack:
                what = block_stack.pop()
                if what == "function":
                    func_depth = max(0, func_depth - 1)
        elif t.value == "repeat":
            block_stack.append("repeat")
        elif t.value == "until":
            if block_stack and block_stack[-1] == "repeat":
                block_stack.pop()
        elif t.value == "elseif":
            # `elseif ... then` goes on with the same block.
            if block_stack and block_stack[-1] == "block":
                block_stack.pop()

    return depths
