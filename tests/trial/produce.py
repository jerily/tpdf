"""Generate controlled source documents independently of tpdf."""
from html import escape
from pathlib import Path
import sys

import cairo

dest = Path(sys.argv[1])
dest.mkdir(exist_ok=True)
cases = Path(__file__).with_name("cases.txt").read_text(encoding="utf-8").strip().split("\n\n")
for index, case in enumerate(cases):
    header, *rows = case.splitlines()
    name, title = header[2:].split(" | ")
    assert len(rows) == 10
    if index < 5:
        html = ['<!doctype html><meta charset="utf-8">']
        family = ["Liberation Sans", "DejaVu Serif", "Liberation Serif",
                  "DejaVu Sans", "Liberation Sans"][index]
        html.append(f'<body style="font-family:{family}">')
    else:
        surface = cairo.PDFSurface(str(dest / (name + ".pdf")), 595, 842)
        ctx = cairo.Context(surface)
        family = ["Liberation Sans", "DejaVu Sans Mono", "DejaVu Serif",
                  "Liberation Serif", "DejaVu Sans"][index - 5]
    for page in [1, 2]:
        head = f"{title} ({page})"
        if index < 5:
            style = ' style="page-break-before:always"' if page == 2 else ""
            html.append(f"<h2{style}>{escape(head)}</h2>")
        else:
            ctx.select_font_face(family, cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
            ctx.set_font_size(18)
            ctx.move_to(50, 75)
            ctx.show_text(head)
        for i, row in enumerate(rows[(page-1)*5:page*5]):
            label, value = row.split(" | ")
            if index < 5:
                label, value = escape(label), escape(value)
                if index in (0, 3):
                    html.append(f"<p><strong>{label}</strong> {value}</p>")
                elif index == 2:
                    html.append(f"<p>{label} <em>{value}</em></p>")
                else:
                    html.append(f"<p>{label} {value}</p>")
            else:
                y = 130 + i * 44
                ctx.set_font_size(12)
                ctx.select_font_face(family, cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
                ctx.move_to(50, y)
                ctx.show_text(label)
                ctx.select_font_face(family, cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
                if index in (5, 7, 9):
                    ctx.move_to(225, y)
                else:
                    ctx.show_text(" ")
                ctx.show_text(value)
        if index >= 5:
            surface.show_page()
    if index < 5:
        (dest / (name + ".html")).write_text("\n".join(html), encoding="utf-8")
    else:
        surface.finish()
