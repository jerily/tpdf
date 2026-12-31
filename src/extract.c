#include "read.h"
#include <math.h>

typedef struct {
    double a, b, c, d, x, y;
} Matrix;
static const Matrix identity = {1, 0, 0, 1, 0, 0};

static Matrix concat(Matrix m, Matrix n) {
    return (Matrix){m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b,       m.a * n.c + m.c * n.d,
                    m.b * n.c + m.d * n.d, m.x + m.a * n.x + m.c * n.y, m.y + m.b * n.x + m.d * n.y};
}
static Matrix shift(Matrix m, double dx, double dy) {
    m.x += dx * m.a + dy * m.c;
    m.y += dx * m.b + dy * m.d;
    return m;
}
typedef struct {
    Matrix ctm;
    Font *font;
    double size, leading, scale, charSpace, wordSpace;
} Graphics;

typedef struct {
    Reader *reader;
    pdfio_obj_t *forms[FORM_LIMIT];
    double endX, baseline;
    bool newline, space;
} Page;

bool readStream(Reader *r, pdfio_stream_t *stream, Tcl_DString *data) {
    Job *j = r->job;
    /* PDFio reports an unsupported filter before returning a null stream.
     * Degrade only that specific open failure to a page warning. */
    if (!stream && j->filterError) {
        j->filterError = false;
        j->code = j->message = NULL;
        r->warnings |= BAD_FILTER;
        return false;
    }
    if (!stream) return fail(j, "INVALID", "Cannot open PDF stream");
    unsigned char buf[8192];
    if (++j->streams > 65536) fail(j, "LIMIT", "Too many PDF streams");
    while (!j->code) {
        ssize_t n = pdfioStreamRead(stream, buf, sizeof(buf));
        if (n < 0) fail(j, "INVALID", "Cannot read PDF stream");
        if (n <= 0) break;
        if ((j->decoded += (size_t)n) > DECODE_LIMIT) {
            fail(j, "LIMIT", "Decoded PDF streams exceed 64 MiB");
            break;
        }
        Tcl_DStringAppend(data, (const char *)buf, n);
    }
    if (!pdfioStreamClose(stream)) return fail(j, "INVALID", "Cannot close PDF stream");
    return !j->code;
}

bool appendText(Reader *r, const char *bytes, size_t n) {
    if (n > TEXT_LIMIT - r->output) return fail(r->job, "LIMIT", "Extracted text exceeds 4 MiB");
    r->output += n;
    Tcl_DStringAppend(&r->text, bytes, n);
    return true;
}

/* Preserve drawing order. Estimate gaps only between separate text runs. */
static void show(Page *page, Graphics g, Matrix *pos, Token t) {
    Reader *r = page->reader;
    if (t.kind != STRING) {
        fail(r->job, "INVALID", "Expected text string");
        return;
    }
    if (!t.len) return;
    Matrix view = concat(g.ctm, *pos);
    double em = fmax(.01, fabs(g.size) * hypot(view.c, view.d));
    Tcl_Size len = Tcl_DStringLength(&r->text);
    bool gap = false;
    if (len) {
        char prev = Tcl_DStringValue(&r->text)[len - 1];
        if (page->newline || fabs(view.y - page->baseline) > .6 * em) {
            if (prev != '\n') appendText(r, "\n", 1);
        } else if ((page->space || view.x - page->endX > .15 * em) && prev != ' ' && prev != '\n')
            gap = true;
    }
    page->newline = page->space = false;
    double delta = decode(r, g.font, t, g.size, g.charSpace, g.wordSpace, gap) * g.scale;
    *pos = shift(*pos, delta, 0);
    page->endX = view.x + view.a * delta;
    page->baseline = view.y;
}

static bool nameOf(Token t, char name[256]) {
    if (t.kind != NAME || !t.len || t.len >= 256 || memchr(t.p, 0, t.len)) return false;
    memcpy(name, t.p, t.len);
    name[t.len] = 0;
    return true;
}

static void interpret(Page *page, pdfio_dict_t *res, Graphics g, Tcl_DString *data, unsigned depth);

static void invoke(Page *page, pdfio_dict_t *res, Graphics g, Token t, unsigned depth) {
    Reader *r = page->reader;
    char name[256];
    pdfio_dict_t *objects = subdict(res, "XObject");
    pdfio_obj_t *obj = objects && nameOf(t, name) ? pdfioDictGetObj(objects, name) : NULL;
    const char *type = obj ? pdfioObjGetSubtype(obj) : NULL;
    if (type && !strcmp(type, "Image")) return;
    if (!type || strcmp(type, "Form")) {
        r->warnings |= BAD_FORM;
        return;
    }
    if (depth >= FORM_LIMIT) {
        fail(r->job, "LIMIT", "Too many nested PDF forms");
        return;
    }
    for (unsigned i = 0; i < depth; i++)
        if (page->forms[i] == obj) {
            fail(r->job, "INVALID", "Cyclic PDF form");
            return;
        }
    page->forms[depth] = obj;
    pdfio_dict_t *form = pdfioObjGetDict(obj);
    pdfio_dict_t *local = subdict(form, "Resources");
    pdfio_array_t *m = pdfioDictGetArray(form, "Matrix");
    if (pdfioArrayGetSize(m) == 6) {
        g.ctm = concat(g.ctm, (Matrix){pdfioArrayGetNumber(m, 0), pdfioArrayGetNumber(m, 1),
                                       pdfioArrayGetNumber(m, 2), pdfioArrayGetNumber(m, 3),
                                       pdfioArrayGetNumber(m, 4), pdfioArrayGetNumber(m, 5)});
    }
    Tcl_DString data;
    Tcl_DStringInit(&data);
    if (readStream(r, pdfioObjOpenStream(obj, true), &data)) {
        page->newline = true;
        interpret(page, local ? local : res, g, &data, depth + 1);
        page->newline = true;
    }
    Tcl_DStringFree(&data);
}

/* Never search binary image data for text operators. Only resume when the
 * unfiltered raster length and its terminator are both known. */
static bool skipImage(Lexer *l) {
    size_t width = 0, height = 0, bits = 0, channels = 0;
    bool mask = false;
    for (;;) {
        Token k = nextToken(l);
        if (k.kind == WORD && equals(k, "ID")) break;
        if (k.kind != NAME || equals(k, "F") || equals(k, "Filter")) return false;
        Token v = nextToken(l);
        size_t n = v.kind == NUMBER && v.number > 0 && v.number <= MIB ? (size_t)v.number : 0;
        if (equals(k, "W") || equals(k, "Width")) width = n;
        if (equals(k, "H") || equals(k, "Height")) height = n;
        if (equals(k, "BPC") || equals(k, "BitsPerComponent")) bits = n;
        if (equals(k, "IM") || equals(k, "ImageMask")) mask = equals(v, "true");
        if (equals(k, "CS") || equals(k, "ColorSpace")) {
            if (equals(v, "RGB") || equals(v, "DeviceRGB")) channels = 3;
            if (equals(v, "G") || equals(v, "DeviceGray")) channels = 1;
            if (equals(v, "CMYK") || equals(v, "DeviceCMYK")) channels = 4;
        }
    }
    if (mask) bits = channels = 1;
    if (!width || !height || !channels || !bits || bits > 16 || l->p == l->end || !white(*l->p))
        return false;
    if (*l->p++ == '\r' && l->p < l->end && *l->p == '\n') l->p++;
    size_t row = (width * bits * channels + 7) / 8;
    if (row > (size_t)(l->end - l->p) / height) return false;
    l->p += row * height;
    Token end = nextToken(l);
    return end.kind == WORD && equals(end, "EI");
}

static void interpret(Page *page, pdfio_dict_t *res, Graphics g, Tcl_DString *data, unsigned depth) {
    Reader *r = page->reader;
    Job *j = r->job;
    Lexer l = lexer(j, data);
    Graphics saved[64];
    unsigned level = 0;
    Matrix pos = identity, line = identity;
    bool text = false;
    size_t n = 0, capacity = 32;
    Token *args = (Token *)Tcl_Alloc(capacity * sizeof(Token));
    Token op;
    while ((op = nextToken(&l)).kind != END) {
        if (op.kind != WORD) {
            if (n == capacity) {
                if (n >= 65536) {
                    fail(j, "LIMIT", "Too many PDF operands");
                    break;
                }
                capacity *= 2;
                args = (Token *)Tcl_Realloc(args, capacity * sizeof(Token));
            }
            args[n++] = op;
            continue;
        }
        if (equals(op, "BI")) {
            if (!skipImage(&l)) {
                r->warnings |= SKIP_IMAGE;
                break;
            }
        } else if (equals(op, "q")) {
            if (level >= 64) {
                fail(j, "LIMIT", "PDF graphics state too deep");
                break;
            }
            saved[level++] = g;
        } else if (equals(op, "Q")) {
            if (level) g = saved[--level];
        } else if (equals(op, "BT")) {
            text = true;
            pos = line = identity;
        } else if (equals(op, "ET"))
            text = false;
        else if (equals(op, "Do") && n)
            invoke(page, res, g, args[n - 1], depth);
        else if ((equals(op, "cm") || equals(op, "Tm")) && n == 6) {
            Matrix m = {args[0].number, args[1].number, args[2].number,
                        args[3].number, args[4].number, args[5].number};
            if (equals(op, "cm"))
                g.ctm = concat(g.ctm, m);
            else
                pos = line = m;
        } else if (equals(op, "Tf") && n == 2) {
            char name[256];
            pdfio_dict_t *fonts = subdict(res, "Font");
            g.font = nameOf(args[0], name) ? loadFont(r, subdict(fonts, name)) : NULL;
            g.size = args[1].number;
        } else if (equals(op, "Tz") && n == 1)
            g.scale = args[0].number / 100.;
        else if (equals(op, "Tc") && n == 1)
            g.charSpace = args[0].number;
        else if (equals(op, "Tw") && n == 1)
            g.wordSpace = args[0].number;
        else if (equals(op, "TL") && n == 1)
            g.leading = args[0].number;
        else if (text) {
            if ((equals(op, "Td") || equals(op, "TD")) && n == 2) {
                if (equals(op, "TD")) g.leading = -args[1].number;
                pos = line = shift(line, args[0].number, args[1].number);
            } else if (equals(op, "TJ")) {
                if (n < 2 || args[0].kind != DELIM || !equals(args[0], "[") ||
                    !equals(args[n - 1], "]")) {
                    fail(j, "INVALID", "Expected a PDF text array");
                    break;
                }
                for (size_t i = 1; i + 1 < n && !j->code; i++) {
                    if (args[i].kind == NUMBER) {
                        double kern = -args[i].number / 1000.;
                        pos = shift(pos, kern * g.size * g.scale, 0);
                        if (kern > .15) page->space = true;
                    } else
                        show(page, g, &pos, args[i]);
                }
            } else if (equals(op, "T*") || equals(op, "'") || equals(op, "\"") || equals(op, "Tj")) {
                if (equals(op, "\"") && n == 3) {
                    g.wordSpace = args[0].number;
                    g.charSpace = args[1].number;
                }
                if (!equals(op, "Tj")) {
                    pos = line = shift(line, 0, -g.leading);
                    page->newline = true;
                }
                if (!equals(op, "T*")) {
                    if (!n) {
                        fail(j, "INVALID", "Missing text operand");
                        break;
                    }
                    show(page, g, &pos, args[n - 1]);
                }
            }
        }
        n = 0;
    }
    Tcl_Free(args);
}

static void readPage(Reader *r, pdfio_obj_t *obj) {
    Job *j = r->job;
    pdfio_dict_t *dict = pdfioObjGetDict(obj), *res = NULL;
    for (unsigned i = 0; dict; i++) {
        if (i >= 64) {
            fail(j, "INVALID", "Invalid PDF page ancestry");
            return;
        }
        if ((res = subdict(dict, "Resources"))) break;
        dict = subdict(dict, "Parent");
    }
    Tcl_DString data;
    Tcl_DStringInit(&data);
    size_t count = pdfioPageGetNumStreams(obj);
    for (size_t i = 0; i < count && !j->code; i++) {
        if (!readStream(r, pdfioPageOpenStream(obj, i, true), &data)) break;
    }
    if (!j->code && !(r->warnings & BAD_FILTER)) {
        Page page = {.reader = r};
        Graphics g = {.ctm = identity, .size = 12, .scale = 1};
        interpret(&page, res, g, &data, 0);
    }
    Tcl_DStringFree(&data);
}

static Tcl_Obj *pageInfo(Reader *r, size_t num) {
    static const char *const messages[] = {
        "Unmapped character code", "Missing font",           "Cannot safely skip inline image",
        "Unknown XObject",         "Incomplete Unicode map", "Unsupported stream filter"};
    Tcl_Obj *warnings = Tcl_NewListObj(0, NULL);
    for (size_t i = 0; i < sizeof(messages) / sizeof(*messages); i++)
        if (r->warnings & (1u << i))
            Tcl_ListObjAppendElement(NULL, warnings, Tcl_NewStringObj(messages[i], -1));
    Tcl_Size len = Tcl_DStringLength(&r->text);
    const char *status =
        r->warnings ? (r->decoded ? "partial" : "unsupported") : (len ? "ok" : "no_text");
    Tcl_Obj *d = Tcl_NewDictObj();
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("page", -1), Tcl_NewWideIntObj(num));
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("text", -1),
                   Tcl_NewStringObj(Tcl_DStringValue(&r->text), len));
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("status", -1), Tcl_NewStringObj(status, -1));
    Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("warnings", -1), warnings);
    return d;
}

bool extract(Job *j, pdfio_file_t *pdf, bool pages) {
    Reader r = {.job = j};
    Tcl_DStringInit(&r.text);
    Tcl_Obj *result = pages ? Tcl_NewListObj(0, NULL) : Tcl_NewObj();
    Tcl_IncrRefCount(result);
    for (size_t i = 0; i < j->pages && !j->code; i++) {
        pdfio_obj_t *obj = pdfioFileGetPage(pdf, i);
        if (!obj) {
            fail(j, "INVALID", "Missing PDF page");
            break;
        }
        Tcl_DStringSetLength(&r.text, 0);
        r.warnings = 0;
        r.decoded = false;
        readPage(&r, obj);
        if (j->code) break;
        if (!r.decoded && r.warnings) Tcl_DStringSetLength(&r.text, 0);
        if (pages)
            Tcl_ListObjAppendElement(NULL, result, pageInfo(&r, i + 1));
        else if (r.warnings)
            fail(j, "PARTIAL", "Incomplete text extraction. Use -pages for details");
        else {
            if (i) Tcl_AppendToObj(result, "\f", 1);
            Tcl_AppendToObj(result, Tcl_DStringValue(&r.text), Tcl_DStringLength(&r.text));
        }
    }
    if (!j->code) {
        if (!pages && !r.output) Tcl_SetObjLength(result, 0);
        Tcl_SetObjResult(j->ip, result);
    }
    Tcl_DecrRefCount(result);
    Tcl_DStringFree(&r.text);
    freeFonts(&r);
    return !j->code;
}
