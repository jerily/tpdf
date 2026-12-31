#pragma once
#include "tpdf.h"

typedef unsigned char Byte;
typedef struct {
    Job *job;
    Byte *p, *end;
} Lexer;
typedef enum { END, WORD, NUMBER, STRING, NAME, DELIM } Kind;
typedef struct {
    Kind kind;
    Byte *p;
    size_t len;
    double number;
} Token;

Lexer lexer(Job *j, Tcl_DString *data);
Token nextToken(Lexer *l);
bool equals(Token t, const char *s);
bool white(Byte c);
int hexDigit(Byte c);

typedef struct Font Font;
typedef struct {
    Job *job;
    Font *fonts;
    unsigned fontCount;
    size_t output;
    Tcl_DString text;
    unsigned warnings;
    bool decoded;
} Reader;

enum { BAD_GLYPH = 1, NO_FONT = 2, SKIP_IMAGE = 4, BAD_FORM = 8, BAD_MAP = 16, BAD_FILTER = 32 };
pdfio_dict_t *subdict(pdfio_dict_t *d, const char *key);
Font *loadFont(Reader *r, pdfio_dict_t *dict);
void freeFonts(Reader *r);
bool appendText(Reader *r, const char *bytes, size_t n);
double decode(Reader *r, Font *font, Token s, double size, double charSpace, double wordSpace,
              bool gap);
bool readStream(Reader *r, pdfio_stream_t *stream, Tcl_DString *data);
