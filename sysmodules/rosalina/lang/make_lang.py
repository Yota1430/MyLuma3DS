import re
import sys
from pathlib import Path

from ja import NAMES, TEXTS

ROOT = Path(__file__).resolve().parent.parent
LEADS = [1, 2, 3, 4, 5, 6, 7]
TRAILS = 128
MAX_CELLS = 51


def fnv(text):
    value = 0x811C9DC5
    for byte in text.encode("latin-1"):
        value = ((value ^ byte) * 0x01000193) & 0xFFFFFFFF
    return value


def cells(text):
    return sum(1 if ord(c) < 0x80 else 2 for c in text)


def specs(text):
    return re.findall(r"%[-+ 0#]*(?:\d+|\*)?(?:\.\d+)?(?:hh|h|ll|l)?[a-zA-Z%]", text)


def read_font(path):
    glyphs = {}
    for block in Path(path).read_text(encoding="latin-1").split("STARTCHAR")[1:]:
        code = int(re.search(r"ENCODING (\d+)", block)[1])
        rows = re.search(r"BITMAP\n(.*?)ENDCHAR", block, re.S)[1].split()
        glyphs[code] = [int(row, 16) for row in rows]
    return glyphs


def glyph_of(font, char):
    raw = char.encode("euc_jp")
    return font[(raw[0] & 0x7F) << 8 | raw[1] & 0x7F]


def pad(source, text):
    lines, targets = source.split("\n"), text.split("\n")
    if len(lines) != len(targets):
        return text
    for i, line in enumerate(lines):
        if line.endswith(" "):
            targets[i] += " " * max(0, cells(line) - cells(targets[i]))
    return "\n".join(targets)


def check(source, text):
    if specs(source) != specs(text):
        sys.exit(f"format mismatch: {source!r}")
    if any(c in text for c in "（）～"):
        sys.exit(f"wide sign: {text!r}")
    for line in text.split("\n"):
        if cells(line) > MAX_CELLS:
            sys.exit(f"too long ({cells(line)}): {line!r}")


def quote(text, codes):
    out = []
    for char in text:
        if ord(char) >= 0x80:
            index = codes[char]
            out.append(f"\\{LEADS[index // TRAILS]:03o}\\{0x80 + index % TRAILS:03o}")
        elif char == "\n":
            out.append("\\n")
        elif char in '"\\':
            out.append("\\" + char)
        else:
            out.append(char)
    return '"' + "".join(out) + '"'


def main():
    font = read_font(sys.argv[1])
    entries = {}
    for source, text in TEXTS.items():
        text = pad(source, text)
        check(source, text)
        if source != text:
            entries[source] = text
    chars = sorted({c for text in [*entries.values(), *NAMES.values()] for c in text if ord(c) >= 0x80})
    codes = {c: i for i, c in enumerate(chars)}
    if len(chars) > len(LEADS) * TRAILS:
        sys.exit("too many characters")
    table = sorted((fnv(source), text) for source, text in entries.items())
    if len({value for value, _ in table}) != len(table):
        sys.exit("hash collision")

    out = ['#include "lang.h"', "", "const LangEntry langJapanese[] =", "{"]
    out += [f"    {{ 0x{value:08X}, {quote(text, codes)} }}," for value, text in table]
    out += ["};", "", "const u32 langJapaneseCount = sizeof(langJapanese) / sizeof(langJapanese[0]);", ""]
    out += [f"const char {name}[] = {quote(text, codes)};" for name, text in NAMES.items()]
    out += ["", "const u16 langGlyphs[][LANG_GLYPH_HEIGHT] =", "{"]
    out += ["    { " + ", ".join(f"0x{row:04X}" for row in glyph_of(font, c)) + " }," for c in chars]
    out += ["};", "", "const u32 langGlyphCount = sizeof(langGlyphs) / sizeof(langGlyphs[0]);", ""]
    (ROOT / "source" / "lang_ja.c").write_text("\n".join(out), encoding="ascii", newline="\n")
    print(f"{len(table)} texts, {len(chars)} characters")


main()
