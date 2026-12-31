#include "read.h"

/* In-place tokenization of a private decoded stream. String lengths are
 * explicit, including embedded zeroes in two-byte character codes. */
Lexer lexer(Job *j, Tcl_DString *data) {
    Byte *p = (Byte *)Tcl_DStringValue(data);
    return (Lexer){j, p, p + Tcl_DStringLength(data)};
}
bool white(Byte c) {
    return !c || c == 9 || c == 10 || c == 12 || c == 13 || c == 32;
}
static bool delim(Byte c) {
    return white(c) || strchr("()<>[]{}/%", c);
}
int hexDigit(Byte c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
bool equals(Token t, const char *s) {
    return t.len == strlen(s) && t.len && memcmp(t.p, s, t.len) == 0;
}

static bool literal(Lexer *l, Token *t) {
    int depth = 1;
    Byte *start = l->p, *out = start;
    while (l->p < l->end) {
        Byte c = *l->p++;
        if (c == '\\') {
            if (l->p == l->end) break;
            c = *l->p++;
            if (c == '\r' || c == '\n') {
                if (c == '\r' && l->p < l->end && *l->p == '\n') l->p++;
                continue;
            }
            if (c >= '0' && c <= '7') {
                c -= '0';
                for (int i = 0; i < 2 && l->p < l->end && *l->p >= '0' && *l->p <= '7'; i++)
                    c = c * 8 + (*l->p++ - '0');
            } else if (c == 'n')
                c = '\n';
            else if (c == 'r')
                c = '\r';
            else if (c == 'f')
                c = '\f';
            else if (c == 't')
                c = '\t';
            else if (c == 'b')
                c = '\b';
        } else if (c == '(')
            depth++;
        else if (c == ')' && !--depth) {
            *t = (Token){STRING, start, (size_t)(out - start), 0};
            return true;
        } else if (c == '\r') {
            if (l->p < l->end && *l->p == '\n') l->p++;
            c = '\n';
        }
        *out++ = c;
    }
    return fail(l->job, "INVALID", "Unterminated PDF string");
}

static bool hexString(Lexer *l, Token *t) {
    Byte *start = l->p, *out = start;
    int high = -1;
    while (l->p < l->end) {
        Byte c = *l->p++;
        if (white(c)) continue;
        if (c == '>') {
            if (high >= 0) *out++ = high * 16;
            *t = (Token){STRING, start, (size_t)(out - start), 0};
            return true;
        }
        int digit = hexDigit(c);
        if (digit < 0) break;
        if (high < 0)
            high = digit;
        else {
            *out++ = high * 16 + digit;
            high = -1;
        }
    }
    return fail(l->job, "INVALID", "Malformed PDF hex string");
}

/* Decimal PDF numbers always use a dot, independent of the host locale. */
static void number(Token *t) {
    size_t i = 0;
    double n = 0, fraction = 0;
    if (t->p[0] == '-' || t->p[0] == '+') i++;
    bool digit = false;
    for (; i < t->len; i++) {
        Byte c = t->p[i];
        if (c == '.' && !fraction) {
            fraction = .1;
            continue;
        }
        if (c < '0' || c > '9') return;
        digit = true;
        if (fraction) {
            n += (c - '0') * fraction;
            fraction *= .1;
        } else
            n = n * 10 + (c - '0');
        if (n > 1e12) return;
    }
    if (digit) {
        t->kind = NUMBER;
        t->number = t->p[0] == '-' ? -n : n;
    }
}

Token nextToken(Lexer *l) {
    while (l->p < l->end && !l->job->code) {
        Byte *start = l->p;
        Byte c = *l->p++;
        if (white(c)) continue;
        if (c == '%') {
            while (l->p < l->end && *l->p != '\r' && *l->p != '\n')
                l->p++;
            continue;
        }
        if (++l->job->tokens > 8000000) {
            fail(l->job, "LIMIT", "PDF token budget exceeded");
            break;
        }
        Token t = {DELIM, start, 1, 0};
        if (c == '(') {
            if (!literal(l, &t)) break;
        } else if ((c == '<' || c == '>') && l->p < l->end && *l->p == c) {
            l->p++;
            t.len++;
        } else if (c == '<') {
            if (!hexString(l, &t)) break;
        } else if (c == '/') {
            t.kind = NAME;
            t.p = l->p;
            t.len = 0;
            while (l->p < l->end && !delim(*l->p)) {
                c = *l->p++;
                if (c == '#' && l->end - l->p >= 2) {
                    int a = hexDigit(l->p[0]), b = hexDigit(l->p[1]);
                    if (a >= 0 && b >= 0) {
                        c = a * 16 + b;
                        l->p += 2;
                    }
                }
                t.p[t.len++] = c;
            }
        } else if (!delim(c)) {
            while (l->p < l->end && !delim(*l->p))
                l->p++;
            t.len = l->p - start;
            t.kind = WORD;
            number(&t);
        }
        if (t.len > MIB) {
            fail(l->job, "LIMIT", "PDF token exceeds 1 MiB");
            break;
        }
        return t;
    }
    return (Token){0};
}
