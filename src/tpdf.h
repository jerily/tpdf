#pragma once
#include <pdfio.h>
#include <stdint.h>
#include <string.h>
#include <tcl.h>

enum {
    MIB = 1024 * 1024,
    INPUT_LIMIT = 32 * MIB,
    DECODE_LIMIT = 64 * MIB,
    TEXT_LIMIT = 4 * MIB,
    OUTPUT_LIMIT = 32 * MIB,
    PAGE_LIMIT = 512,
    FILE_LIMIT = 32,
    FORM_LIMIT = 16
};

/* One operation, including all input documents in a merge. */
typedef struct {
    Tcl_Interp *ip;
    const char *code, *message;
    size_t input, pages, decoded, streams, mappings, widths, tokens;
    Tcl_DString output;
    bool filterError;
} Job;

bool fail(Job *j, const char *code, const char *message);
pdfio_file_t *createOutput(Job *j);
bool extract(Job *j, pdfio_file_t *pdf, bool pages);
bool generate(Job *j, Tcl_Obj *source, bool markdown);
int tpdf_guard(void);
