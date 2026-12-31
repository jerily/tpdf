#pragma once
#include "tpdf.h"

enum { MARGIN = 48, RIGHT = 547, TOP = 794 };
enum { REGULAR = 0, BOLD = 1, ITALIC = 2, BOLD_ITALIC = 3, MONO = 4, FACES = 5 };
typedef struct {
    Job *job;
    pdfio_file_t *pdf;
    pdfio_stream_t *stream;
    pdfio_obj_t *fonts[FACES];
    double x, y, indent, size;
    unsigned face;
} Layout;

bool writeText(Layout *l, const char *s);
bool embedFonts(Layout *l, unsigned mask);
bool renderMarkdown(Layout *l, const char *s, size_t len);
void lineBreak(Layout *l);
void endBlock(Layout *l, double space);
bool rule(Layout *l);
