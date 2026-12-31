#include "encodings.inc"
#include "read.h"

typedef struct {
    unsigned len;
    uint32_t first, last;
} Space;
typedef struct {
    unsigned first, last;
    pdfio_array_t *array;
    double width;
} WidthRange;
struct Font {
    Font *next;
    pdfio_dict_t *dict;
    Tcl_HashTable map;
    Space spaces[64];
    unsigned count;
    bool composite, identity, incomplete;
    unsigned short simple[256];
    double widths[256];
    WidthRange *ranges;
    size_t nranges;
};

pdfio_dict_t *subdict(pdfio_dict_t *d, const char *key) {
    if (!d) return NULL;
    pdfio_obj_t *obj = pdfioDictGetObj(d, key);
    return obj ? pdfioObjGetDict(obj) : pdfioDictGetDict(d, key);
}

static pdfio_array_t *array(pdfio_dict_t *d, const char *key) {
    if (!d) return NULL;
    pdfio_obj_t *obj = pdfioDictGetObj(d, key);
    return obj ? pdfioObjGetArray(obj) : pdfioDictGetArray(d, key);
}

static unsigned glyph(const char *s) {
    static const struct {
        const char *name;
        unsigned code;
    } names[] = {{"space", 32},
                 {"exclam", 33},
                 {"quotedbl", 34},
                 {"numbersign", 35},
                 {"dollar", 36},
                 {"percent", 37},
                 {"ampersand", 38},
                 {"quotesingle", 39},
                 {"parenleft", 40},
                 {"parenright", 41},
                 {"asterisk", 42},
                 {"plus", 43},
                 {"comma", 44},
                 {"hyphen", 45},
                 {"period", 46},
                 {"slash", 47},
                 {"zero", 48},
                 {"one", 49},
                 {"two", 50},
                 {"three", 51},
                 {"four", 52},
                 {"five", 53},
                 {"six", 54},
                 {"seven", 55},
                 {"eight", 56},
                 {"nine", 57},
                 {"colon", 58},
                 {"semicolon", 59},
                 {"less", 60},
                 {"equal", 61},
                 {"greater", 62},
                 {"question", 63},
                 {"at", 64},
                 {"bracketleft", 91},
                 {"backslash", 92},
                 {"bracketright", 93},
                 {"asciicircum", 94},
                 {"underscore", 95},
                 {"grave", 96},
                 {"braceleft", 123},
                 {"bar", 124},
                 {"braceright", 125},
                 {"asciitilde", 126},
                 {"minus", 0x2212},
                 {"Euro", 0x20ac},
                 {"sterling", 163},
                 {"yen", 165},
                 {"copyright", 169},
                 {"fi", 0xfb01},
                 {"fl", 0xfb02},
                 {"endash", 0x2013},
                 {"emdash", 0x2014},
                 {"bullet", 0x2022},
                 {"quoteleft", 0x2018},
                 {"quoteright", 0x2019},
                 {"quotedblleft", 0x201c},
                 {"quotedblright", 0x201d},
                 {"ellipsis", 0x2026},
                 {"eacute", 233},
                 {"Eacute", 201},
                 {"aacute", 225},
                 {"agrave", 224},
                 {"ccedilla", 231},
                 {"adieresis", 228},
                 {"odieresis", 246},
                 {"udieresis", 252},
                 {"ntilde", 241}};
    if (!s || !*s) return 0;
    if (!s[1]) return (unsigned char)s[0];
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
        if (!strcmp(names[i].name, s)) return names[i].code;
    if (*s == 'u') {
        s += !strncmp(s, "uni", 3) ? 3 : 1;
        if (strlen(s) != 4) return 0;
        unsigned n = 0;
        for (int i = 0; i < 4; i++) {
            int v = hexDigit(s[i]);
            if (v < 0) return 0;
            n = 16 * n + v;
        }
        return n;
    }
    return 0;
}

static void simpleEncoding(Font *f) {
    pdfio_dict_t *dict = f->dict, *enc = subdict(dict, "Encoding");
    const char *name = enc ? pdfioDictGetName(enc, "BaseEncoding") : pdfioDictGetName(dict, "Encoding");
    const char *base = pdfioDictGetName(dict, "BaseFont");
    if (name && !strcmp(name, "WinAnsiEncoding"))
        memcpy(f->simple, winAnsi, sizeof(f->simple));
    else if (name && !strcmp(name, "MacRomanEncoding"))
        memcpy(f->simple, macRoman, sizeof(f->simple));
    else if ((name && !strcmp(name, "StandardEncoding")) ||
             (!name && base &&
              (strstr(base, "Helvetica") || strstr(base, "Times") || strstr(base, "Courier")))) {
        for (unsigned i = 32; i <= 126; i++)
            f->simple[i] = i;
        f->simple[39] = 0x2019;
        f->simple[96] = 0x2018;
    }
    pdfio_array_t *diff = array(enc, "Differences");
    unsigned c = 256;
    for (size_t i = 0; i < pdfioArrayGetSize(diff); i++) {
        if (pdfioArrayGetType(diff, i) == PDFIO_VALTYPE_NUMBER) {
            double v = pdfioArrayGetNumber(diff, i);
            c = (v >= 0 && v < 256) ? (unsigned)v : 256;
        } else if (c < 256)
            f->simple[c++] = glyph(pdfioArrayGetName(diff, i));
    }
    double start = pdfioDictGetNumber(dict, "FirstChar");
    pdfio_array_t *widths = array(dict, "Widths");
    if (start >= 0 && start < 256) {
        for (unsigned i = (unsigned)start; i < 256; i++)
            f->widths[i] = pdfioArrayGetNumber(widths, i - (unsigned)start) / 1000.;
    }
}

static uint32_t asInt(const Byte *p, unsigned n) {
    uint32_t v = 0;
    while (n--)
        v = (v << 8) | *p++;
    return v;
}

static int scalar(unsigned u, char *buf) {
    if (!u || u > 0x10ffff || (u >= 0xd800 && u <= 0xdfff)) return 0;
    return Tcl_UniCharToUtf(u, buf);
}

/* CMap destinations can represent several characters, including surrogate pairs. */
static bool addMapping(Job *j, Font *font, unsigned len, unsigned code, Token dst) {
    j->mappings++; /* The caller checks the entire range before expansion. */
    if (dst.kind != STRING || !dst.len || dst.len % 2 || dst.len > 64) return false;
    char utf[32 * TCL_UTF_MAX + 1];
    size_t n = 0;
    for (size_t i = 0; i < dst.len; i += 2) {
        unsigned u = asInt(dst.p + i, 2);
        if (u >= 0xd800 && u <= 0xdbff && i + 3 < dst.len) {
            unsigned low = asInt(dst.p + i + 2, 2);
            if (low < 0xdc00 || low > 0xdfff) return true;
            i += 2;
            u = 0x10000 + ((u - 0xd800) << 10) + low - 0xdc00;
        }
        int bytes = scalar(u, utf + n);
        /* Some range maps start with .notdef and span surrogate slots.
         * Leave those codes unmapped, and warn if the page uses one. */
        if (!bytes) return true;
        n += bytes;
    }
    unsigned key[2] = {len, code};
    int fresh;
    Tcl_HashEntry *e = Tcl_CreateHashEntry(&font->map, (const char *)key, &fresh);
    if (!fresh) Tcl_Free(Tcl_GetHashValue(e));
    char *value = Tcl_Alloc(n + 1);
    memcpy(value, utf, n);
    value[n] = 0;
    Tcl_SetHashValue(e, value);
    return true;
}

static bool mapBlock(Lexer *l, Font *f, bool space, bool range, const char *end) {
    for (;;) {
        Token a = nextToken(l);
        if (a.kind == WORD && equals(a, end)) return true;
        Token b = range ? nextToken(l) : a;
        if (a.kind != STRING || b.kind != STRING || !a.len || a.len > 4 || a.len != b.len) return false;
        unsigned lo = asInt(a.p, a.len), hi = asInt(b.p, b.len);
        if (hi < lo) return false;
        if (space) {
            if (f->count >= 64) return fail(l->job, "LIMIT", "Too many PDF code spaces");
            f->spaces[f->count++] = (Space){a.len, lo, hi};
            continue;
        }
        if (hi - lo >= 262144 - l->job->mappings)
            return fail(l->job, "LIMIT", "PDF character map budget exceeded");
        Token dst = nextToken(l);
        bool list = range && dst.kind == DELIM && equals(dst, "[");
        for (unsigned c = lo;; c++) {
            if (list) dst = nextToken(l);
            if (!addMapping(l->job, f, a.len, c, dst)) return false;
            if (c == hi) break;
            if (!list) {
                size_t k = dst.len;
                while (k > 0) {
                    k--;
                    if (++dst.p[k] != 0) break;
                }
            }
        }
        if (list && !equals(nextToken(l), "]")) return false;
    }
}

static void readMap(Reader *r, Font *f, pdfio_obj_t *obj) {
    Tcl_DString data;
    Tcl_DStringInit(&data);
    if (readStream(r, pdfioObjOpenStream(obj, true), &data)) {
        Lexer l = lexer(r->job, &data);
        Token t;
        while ((t = nextToken(&l)).kind != END) {
            if (t.kind != WORD) continue;
            if ((equals(t, "begincodespacerange") &&
                 !mapBlock(&l, f, true, true, "endcodespacerange")) ||
                (equals(t, "beginbfchar") && !mapBlock(&l, f, false, false, "endbfchar")) ||
                (equals(t, "beginbfrange") && !mapBlock(&l, f, false, true, "endbfrange")) ||
                equals(t, "usecmap"))
                f->incomplete = true;
        }
        /* PDFio's Unicode writer emits just this named, full UCS-2 code space. */
        const char *name = pdfioDictGetName(pdfioObjGetDict(obj), "CMapName");
        f->identity = name && !strcmp(name, "Adobe-Identity-UCS2") && f->composite &&
                      !f->map.numEntries && !f->incomplete && f->count == 1 && f->spaces[0].len == 2 &&
                      !f->spaces[0].first && f->spaces[0].last == 65535;
    } else
        f->incomplete = true;
    Tcl_DStringFree(&data);
}

/* /W indexes CIDs. Only Identity-H lets us use the character code directly. */
static void compositeWidths(Reader *r, Font *f) {
    const char *encoding = pdfioDictGetName(f->dict, "Encoding");
    if (!encoding || strcmp(encoding, "Identity-H")) return;
    pdfio_array_t *fonts = array(f->dict, "DescendantFonts");
    pdfio_obj_t *obj = pdfioArrayGetObj(fonts, 0);
    pdfio_dict_t *desc = obj ? pdfioObjGetDict(obj) : pdfioArrayGetDict(fonts, 0);
    pdfio_array_t *w = array(desc, "W");
    size_t n = pdfioArrayGetSize(w);
    if (!n) return;
    if (n > 131072 || (r->job->widths += n) > 524288) {
        fail(r->job, "LIMIT", "PDF width table too large");
        return;
    }
    f->ranges = (WidthRange *)Tcl_Alloc(n * sizeof(WidthRange));
    for (size_t i = 0; i + 1 < n;) {
        double first = pdfioArrayGetNumber(w, i++);
        if (!(first >= 0 && first <= 65535)) break;
        WidthRange v = {.first = (unsigned)first, .array = pdfioArrayGetArray(w, i)};
        if (v.array) {
            size_t count = pdfioArrayGetSize(v.array);
            i++;
            if (!count) continue;
            if (count > 65536 - v.first) break;
            v.last = v.first + count - 1;
        } else {
            double last = pdfioArrayGetNumber(w, i++);
            if (!(last >= first && last <= 65535) || i >= n) break;
            v.last = (unsigned)last;
            v.width = pdfioArrayGetNumber(w, i++);
        }
        if (f->nranges && v.first <= f->ranges[f->nranges - 1].last) break;
        f->ranges[f->nranges++] = v;
    }
}

static double width(Font *f, unsigned code) {
    if (!f->composite && f->widths[code] > 0) return f->widths[code];
    size_t lo = 0, hi = f->nranges;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        WidthRange *v = f->ranges + mid;
        if (code < v->first)
            hi = mid;
        else if (code > v->last)
            lo = mid + 1;
        else
            return (v->array ? pdfioArrayGetNumber(v->array, code - v->first) : v->width) / 1000.;
    }
    return code == 32 ? .28 : .5;
}

Font *loadFont(Reader *r, pdfio_dict_t *dict) {
    if (!dict) return NULL;
    for (Font *f = r->fonts; f; f = f->next)
        if (f->dict == dict) return f;
    if (++r->fontCount > 512) {
        fail(r->job, "LIMIT", "Too many PDF fonts");
        return NULL;
    }
    Font *f = (Font *)Tcl_Alloc(sizeof(Font));
    *f = (Font){.next = r->fonts, .dict = dict};
    r->fonts = f;
    Tcl_InitHashTable(&f->map, 2);
    const char *type = pdfioDictGetName(dict, "Subtype");
    f->composite = type && !strcmp(type, "Type0");
    if (!f->composite)
        simpleEncoding(f);
    else
        compositeWidths(r, f);
    pdfio_obj_t *obj = pdfioDictGetObj(dict, "ToUnicode");
    if (obj) readMap(r, f, obj);
    return f;
}

void freeFonts(Reader *r) {
    while (r->fonts) {
        Font *f = r->fonts;
        r->fonts = f->next;
        Tcl_HashSearch s;
        for (Tcl_HashEntry *e = Tcl_FirstHashEntry(&f->map, &s); e; e = Tcl_NextHashEntry(&s))
            Tcl_Free(Tcl_GetHashValue(e));
        Tcl_DeleteHashTable(&f->map);
        if (f->ranges) Tcl_Free(f->ranges);
        Tcl_Free(f);
    }
}

static unsigned codeLength(Font *f, Byte *p, size_t left) {
    if (!f->composite) return 1;
    for (unsigned i = 0; i < f->count; i++) {
        Space *s = f->spaces + i;
        if (left < s->len) continue;
        unsigned v = asInt(p, s->len);
        if (v >= s->first && v <= s->last) return s->len;
    }
    return f->composite && left >= 2 ? 2 : 1;
}

double decode(Reader *r, Font *f, Token s, double size, double charSpace, double wordSpace, bool gap) {
    double advance = 0;
    if (!f) {
        r->warnings |= NO_FONT;
        return 0;
    }
    if (f->incomplete) r->warnings |= BAD_MAP;
    for (size_t i = 0; i < s.len && !r->job->code;) {
        unsigned n = codeLength(f, s.p + i, s.len - i), code = asInt(s.p + i, n);
        i += n;
        unsigned key[2] = {n, code};
        Tcl_HashEntry *e = Tcl_FindHashEntry(&f->map, (const char *)key);
        char buf[TCL_UTF_MAX];
        const char *value;
        size_t bytes;
        if (e) {
            value = Tcl_GetHashValue(e);
            bytes = strlen(value);
        } else {
            unsigned u = f->identity && n == 2 ? code : n == 1 ? f->simple[code] : 0;
            bytes = scalar(u, buf);
            value = buf;
        }
        if (!bytes) {
            r->warnings |= BAD_GLYPH;
            value = "\xef\xbf\xbd";
            bytes = 3;
        } else
            r->decoded = true;
        double step = width(f, code) * size + charSpace;
        if (n == 1 && code == 32) step += wordSpace;
        if (gap && *value != ' ') appendText(r, " ", 1);
        gap = charSpace > size * .2 && *value != ' ';
        /* Some typesetters use a zero-advance space solely for kerning. */
        if (*value != ' ' || bytes != 1 || step > size * .05) appendText(r, value, bytes);
        advance += step;
    }
    return advance;
}
