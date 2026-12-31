"""Build the font resources and encoding tables without runtime file access."""
from pathlib import Path
from struct import unpack_from
import sys


def coverage(data):
    """Read the Windows BMP format 4 cmap of a bundled Liberation font."""
    def u16(p):
        return unpack_from(">H", data, p)[0]

    records = (unpack_from(">4sIII", data, 12 + i * 16) for i in range(u16(4)))
    cmap = next(offset for tag, _, offset, _ in records if tag == b"cmap")
    tables = (unpack_from(">HHI", data, cmap + 4 + i * 8) for i in range(u16(cmap + 2)))
    start = cmap + next(off for platform, encoding, off in tables if (platform, encoding) == (3, 1))
    if u16(start) != 4:
        raise ValueError("Expected a format 4 Unicode cmap")
    span = u16(start + 6)
    result = bytearray(8192)
    for end in range(start + 14, start + 14 + span, 2):
        delta = u16(end + 2 + span * 2)
        ptr = end + 2 + span * 3
        first = u16(end + 2 + span)
        offset = u16(ptr)
        for cp in range(first, u16(end) + 1):
            glyph = u16(ptr + offset + 2 * (cp - first)) if offset else cp
            if (glyph or not offset) and (glyph + delta) % 65536:
                result[cp // 8] |= 1 << (cp % 8)
    return result


def emit(f, name, data, kind="unsigned char"):
    print(f"static const {kind} {name}[] = {{", file=f)
    for i in range(0, len(data), 32):
        print(",".join(map(str, data[i:i+32])) + ",", file=f)
    print("};", file=f)


with open("fonts.inc", "w") as out:
    for i, path in enumerate(sys.argv[1:]):
        font = Path(path).read_bytes()
        emit(out, f"font{i}", font)
        emit(out, f"glyphs{i}", coverage(font))

with open("encodings.inc", "w") as out:
    for name, codec in (("winAnsi", "cp1252"), ("macRoman", "mac_roman")):
        table = []
        for i in range(256):
            c = bytes([i]).decode(codec, "ignore")
            table.append(ord(c) if c and i >= 32 and i != 127 else 0)
        if name == "winAnsi":
            table[160], table[173] = 32, 45
        emit(out, name, table, "unsigned short")
