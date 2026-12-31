"""Small independent PDF fixtures, including an incremental page replacement."""
from pathlib import Path
import sys
import zlib

out = Path(sys.argv[1])
out.mkdir(exist_ok=True)
font = b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>"


def stream(data, attrs=b"", compress=True):
    if compress:
        attrs += b" /Filter /FlateDecode"
        data = zlib.compress(data)
    return b"<< /Length %d %s >>\nstream\n" % (len(data), attrs) + data + b"\nendstream"


def pdf(name, contents, face=font, extra=(), resources=b"", info=None, rotate=0, revision=None):
    """Object 3 is the font. Additional objects start at number 4."""
    objects = [b"<< /Type /Catalog /Pages 2 0 R >>", None, face, *extra]
    kids = []
    for page in contents:
        refs = []
        for obj in page if isinstance(page, list) else [page]:
            objects.append(stream(obj))
            refs.append(b"%d 0 R" % len(objects))
        ref = refs[0] if len(refs) == 1 else b"[" + b" ".join(refs) + b"]"
        objects.append(b"<< /Type /Page /Parent 2 0 R /Rotate %d /Contents %s >>" % (rotate, ref))
        kids.append(b"%d 0 R" % len(objects))
    objects[1] = (b"<< /Type /Pages /MediaBox [0 0 432 600] /Resources "
                  b"<< /Font << /F 3 0 R >> %s >> /Kids [%s] /Count %d >>" %
                  (resources, b" ".join(kids), len(kids)))
    trailer = b"/Root 1 0 R"
    if info:
        objects.append(info)
        trailer += b" /Info %d 0 R" % len(objects)
    data = bytearray(b"%PDF-1.6\n%\xce\xbe\n")
    offsets = []
    for i, body in enumerate(objects, 1):
        offsets.append(len(data))
        data += b"%d 0 obj\n%s\nendobj\n" % (i, body)
    size = len(objects) + 1
    xref = len(data)
    data += b"xref\n0 %d\n0000000000 65535 f \n" % size
    for offset in offsets:
        data += b"%010d 00000 n \n" % offset
    data += b"trailer\n<< /Size %d %s >>\nstartxref\n%d\n%%%%EOF\n" % (size, trailer, xref)
    if revision:
        offset = len(data)
        data += b"4 0 obj\n%s\nendobj\n" % stream(revision)
        start = len(data)
        data += b"xref\n4 1\n%010d 00000 n \n" % offset
        data += b"trailer\n<< /Size %d /Prev %d %s >>\nstartxref\n%d\n%%%%EOF\n" % (
            size, xref, trailer, start)
    (out / (name + ".pdf")).write_bytes(data)


def line(data):
    return b"BT /F 11 Tf 40 400 Td (" + data + b") Tj ET"


pdf("ops", [[b"BT /F 11 Tf 20 430 Td 14 TL ", br"""[(No) -260 (change, \(ref\) ) 10 <412D3132>] TJ
(Amount \20012.50) ' 0 0 (Line (three)\041) " T* (con\
tinued) Tj ET"""]], info=b"<< /Author (Test) /Title <FEFF039103B8> /CreationDate (D:20240102030405Z) "
    b"/ModDate (bad) /Subject (Report) /Keywords (cost) /Creator (fixtures) >>", rotate=90)
pdf("blank", [b" ", b" "])
pdf("partial", [line(b"OK\\001"), b"BI /F /Fl ID arbitrary BT (fake) Tj ET EI"])
pdf("inline", [b"BI /W 11 /H 1 /BPC 8 /CS /G ID (secret) Tj EI " + line(b"Visible")])
pdf("bad", [b"BT (unfinished"])
pdf("revision", [line(b"Obsolete")], revision=line(b"Effective"))
pdf("huge", [b"%" + b"." * (1024**2) + b"\n"] * 64)
pdf("token", [line(b"x" * (1024**2 + 1))])
pdf("long", [line(b"a" * 32768 + b",done")])
pdf("overflow", [line(b"x" * 900000)] * 5)
pdf("pages", [b" "] * 513)
pdf("differences", [line(b"!$%")], font.replace(b"/WinAnsiEncoding",
    b"<< /BaseEncoding /WinAnsiEncoding /Differences [33 /comma 36 /minus /uni03A9] >>"))
cmap = b"""begincmap
2 begincodespacerange <10> <7f> <0000> <00ff> endcodespacerange
3 beginbfchar <0001> <00660069> <0002> <d83dde00> <11> <002c> endbfchar
2 beginbfrange <0003> <0005> <0041> <20> <21> [<0391> <03b2>] endbfrange
endcmap"""
composite = b"<< /Type /Font /Subtype /Type0 /Encoding /Identity-H /ToUnicode 4 0 R >>"
pdf("cmap", [br"BT /F 12 Tf (\000\001\000\002\021) Tj <0003000400052021> Tj ET"],
    composite, [stream(cmap)])
pdf("map-limit", [line(b"x")], composite, [stream(
    b"1 beginbfrange <00000000> <fffffffe> <0041> endbfrange")])
pdf("nomap", [line(b"AB")], composite.replace(b"/ToUnicode 4 0 R", b""))
image = stream(b"\0\xff\0", b"/Type /XObject /Subtype /Image /Width 1 /Height 1 "
               b"/ColorSpace /DeviceRGB /BitsPerComponent 8")
pdf("mixed", [b"q 50 0 0 50 20 20 cm /I Do Q", line(b"Middle"), b" "], extra=[image],
    resources=b"/XObject << /I 4 0 R >>")
form = b"/Type /XObject /Subtype /Form /BBox [0 0 432 600]"
pdf("form", [b"/A Do /A Do"], extra=[stream(b"/B Do", form), stream(line(b"Nested"), form),
    stream(line(b"Hidden"), form)], resources=b"/XObject << /A 4 0 R /B 5 0 R /C 6 0 R >>")
pdf("cycle", [b"/A Do"], extra=[stream(b"/A Do", form)], resources=b"/XObject << /A 4 0 R >>")
pdf("depth", [b"/A0 Do"], extra=[stream(b"/A%d Do" % (i + 1), form) for i in range(17)],
    resources=b"/XObject << " + b" ".join(b"/A%d %d 0 R" % (i, i+4) for i in range(17)) + b" >>")

# Replace one filter without moving the xref or the other page.
pdf("filter", [line(b"Hidden"), line(b"Second")])
path = out / "filter.pdf"
path.write_bytes(path.read_bytes().replace(b"FlateDecode", b"LZWDecode  ", 1))

# Fill a one-megabyte input almost to its limit. Copying these pages into
# a new PDF adds per-page objects, pushing the output over 32 MiB.
def large_image(n):
    image = stream(bytes(n), b"/Subtype /Image /Width 1 /Height %d " % n +
                   b"/ColorSpace /DeviceGray /BitsPerComponent 8", compress=False)
    pdf("almost", [b"/I Do"] * 10, extra=[image], resources=b"/XObject << /I 4 0 R >>")


large_image(1000)
large_image(1024**2 - (out / "almost.pdf").stat().st_size + 970)

pdf("identity-range", [b"BT /F 12 Tf <004100420043> Tj ET"], composite,
    [stream(b"1 beginbfrange <0000> <007f> <0000> endbfrange")])
