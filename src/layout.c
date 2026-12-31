#include "layout.h"
#include "fonts.inc"
#include <pdfio-content.h>

static const struct {
    const char *name;
    const unsigned char *data, *glyphs;
    size_t size;
} faces[] = {{"F1", font0, glyphs0, sizeof(font0)},
             {"F2", font1, glyphs1, sizeof(font1)},
             {"F3", font2, glyphs2, sizeof(font2)},
             {"F4", font3, glyphs3, sizeof(font3)},
             {"F5", font4, glyphs4, sizeof(font4)}};

bool embedFonts(Layout *l, unsigned mask) {
    for (unsigned i = 0; i < FACES; i++) {
        if (!(mask & (1u << i))) continue;
        l->fonts[i] = pdfioFileCreateFontObjFromData(l->pdf, faces[i].data, faces[i].size, true);
        if (!l->fonts[i] || l->job->code) return fail(l->job, "WRITE", "Failed to embed font");
    }
    return true;
}

static bool closePage(Layout *l) {
    pdfio_stream_t *st = l->stream;
    l->stream = NULL;
    return !st || pdfioStreamClose(st);
}

static bool ensurePage(Layout *l) {
    if (l->stream && l->y - l->size >= MARGIN + 5) return true;
    if (!closePage(l)) return false;
    if (++l->job->pages > PAGE_LIMIT) return fail(l->job, "LIMIT", "PDF exceeds 512 pages");
    pdfio_dict_t *d = pdfioDictCreate(l->pdf);
    if (!d) return false;
    for (unsigned i = 0; i < FACES; i++)
        if (l->fonts[i] && !pdfioPageDictAddFont(d, faces[i].name, l->fonts[i])) return false;
    l->stream = pdfioFileCreatePage(l->pdf, d);
    l->y = TOP;
    l->x = MARGIN + l->indent;
    return l->stream != NULL;
}

void lineBreak(Layout *l) {
    l->x = MARGIN + l->indent;
    l->y -= l->size * 1.4;
}

void endBlock(Layout *l, double space) {
    if (l->x > MARGIN + l->indent) lineBreak(l);
    l->y -= space;
}

bool rule(Layout *l) {
    if (!ensurePage(l) || !pdfioContentPathMoveTo(l->stream, l->x, l->y - 6) ||
        !pdfioContentPathLineTo(l->stream, RIGHT, l->y - 6) || !pdfioContentStroke(l->stream))
        return false;
    lineBreak(l);
    return true;
}

/* Measure one scalar at a time and emit one run per face and line. Retain the
 * last word boundary so that a long word takes linear time across page breaks. */
static bool wrap(Layout *l, const char *s) {
    while (*s) {
        if (!ensurePage(l) || l->job->code) return false;
        if (*s == '\n' || *s == '\r') {
            if (*s == '\r' && s[1] == '\n') s++;
            s++;
            lineBreak(l);
            continue;
        }
        if (*s == '\t') {
            if (!wrap(l, "    ")) return false;
            s++;
            continue;
        }
        const char *p = s, *boundary = NULL;
        double width = 0, atBoundary = 0;
        while (*p && *p != '\r' && *p != '\n' && *p != '\t') {
            Tcl_UniChar cp;
            int n = Tcl_UtfToUniChar(p, &cp);
            if ((unsigned)cp >= 65536 || cp < 32 || !(faces[l->face].glyphs[cp / 8] & (1u << (cp % 8))))
                return fail(l->job, "GLYPH", "Character is unavailable in the selected PDF font");
            char ch[TCL_UTF_MAX + 1] = {0};
            memcpy(ch, p, n);
            double w = pdfioContentTextMeasure(l->fonts[l->face], ch, l->size);
            if (l->x + width + w > RIGHT) break;
            width += w;
            if (*p == ' ') {
                boundary = p + n;
                atBoundary = width;
            }
            p += n;
            if (p - s > 8192) return fail(l->job, "LIMIT", "Too many characters on a PDF line");
        }
        bool more = *p && *p != '\r' && *p != '\n' && *p != '\t';
        if (more && boundary) {
            p = boundary;
            width = atBoundary;
        } else if (more && l->x > MARGIN + l->indent) {
            lineBreak(l);
            continue;
        }
        if (p == s) return fail(l->job, "LIMIT", "PDF line is too narrow");
        char buf[8193];
        memcpy(buf, s, p - s);
        buf[p - s] = 0;
        if (!pdfioContentTextBegin(l->stream) ||
            !pdfioContentSetTextFont(l->stream, faces[l->face].name, l->size) ||
            !pdfioContentTextMoveTo(l->stream, l->x, l->y - l->size) ||
            !pdfioContentTextShow(l->stream, true, buf) || !pdfioContentTextEnd(l->stream))
            return false;
        l->x += width;
        s = p;
        if (more) {
            lineBreak(l);
            while (*s == ' ')
                s++;
        }
    }
    return true;
}

bool writeText(Layout *l, const char *s) {
    return !s || !*s || wrap(l, s);
}

bool generate(Job *j, Tcl_Obj *source, bool markdown) {
    Tcl_Size len;
    const char *s = Tcl_GetStringFromObj(source, &len);
    if (len > TEXT_LIMIT) return fail(j, "LIMIT", "Source text exceeds 4 MiB");
    Tcl_DString bytes;
    Tcl_DStringInit(&bytes);
    Tcl_Encoding enc = Tcl_GetEncoding(j->ip, "utf-8");
    bool valid = enc && Tcl_UtfToExternalDStringEx(NULL, enc, s, len, TCL_ENCODING_PROFILE_STRICT,
                                                   &bytes, NULL) == TCL_OK;
    if (enc) Tcl_FreeEncoding(enc);
    s = Tcl_DStringValue(&bytes);
    len = Tcl_DStringLength(&bytes);
    if (!valid || memchr(s, 0, len)) {
        Tcl_DStringFree(&bytes);
        return fail(j, "TEXT", "Expected Unicode text without NUL");
    }
    Layout l = {.job = j, .pdf = createOutput(j), .size = 11, .x = MARGIN, .y = TOP};
    if (l.pdf) {
        bool ok = markdown ? renderMarkdown(&l, s, len) : embedFonts(&l, 1) && writeText(&l, s);
        if (ok && !j->pages) ok = ensurePage(&l);
        if (!closePage(&l)) ok = false;
        if (!pdfioFileClose(l.pdf)) ok = false;
        if (!ok) fail(j, "WRITE", "Failed to write PDF");
    } else
        fail(j, "WRITE", "Cannot create PDF");
    Tcl_DStringFree(&bytes);
    return !j->code;
}
