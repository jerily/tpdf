#define _POSIX_C_SOURCE 200809L
#include "tpdf.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#if TCL_MAJOR_VERSION != 9 || TCL_MINOR_VERSION < 1
#error tpdf requires Tcl 9.1 headers or later
#endif

bool fail(Job *j, const char *code, const char *message) {
    if (!j->code) {
        j->code = code;
        j->message = message;
    }
    return false;
}

static bool pdfError(pdfio_file_t *pdf, const char *message, void *ctx) {
    (void)pdf;
    Job *j = ctx;
    /* Do not accept xref reconstruction, which can pick up obsolete objects. */
    if (!strncmp(message, "WARNING:", 8) && !strstr(message, "rebuild")) return true;
    if (strstr(message, "password") || strstr(message, "encrypt"))
        return fail(j, "ENCRYPTED", "Encrypted PDFs are unsupported");
    if (!j->code && (strstr(message, "Unsupported stream filter") ||
                     strstr(message, "Unsupported compound stream filter")))
        j->filterError = true;
    if (strstr(message, "Unsupported")) return fail(j, "UNSUPPORTED", "Unsupported PDF feature");
    return fail(j, "INVALID", "PDFio could not process the document");
}

static const char *noPassword(void *ctx, const char *path) {
    (void)path;
    fail(ctx, "ENCRYPTED", "Encrypted PDFs are unsupported");
    return NULL;
}

static ssize_t writeBytes(void *ctx, const void *buf, size_t count) {
    Job *j = ctx;
    if (count > OUTPUT_LIMIT - (size_t)Tcl_DStringLength(&j->output)) {
        fail(j, "LIMIT", "PDF output exceeds 32 MiB");
        return -1;
    }
    Tcl_DStringAppend(&j->output, buf, (Tcl_Size)count);
    return (ssize_t)count;
}

pdfio_file_t *createOutput(Job *j) {
    pdfio_rect_t a4 = {0, 0, 595.28, 841.89};
    return pdfioFileCreateOutput(writeBytes, j, "1.7", &a4, &a4, pdfError, j);
}

static pdfio_file_t *openInput(Job *j, const char *path) {
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode) || access(path, R_OK)) {
        fail(j, "IO", "Expected a readable local PDF file");
        return NULL;
    }
    if (st.st_size < 0 || (uintmax_t)st.st_size > INPUT_LIMIT - j->input) {
        fail(j, "LIMIT", "Combined PDF input exceeds 32 MiB");
        return NULL;
    }
    j->input += st.st_size;
    pdfio_file_t *pdf = pdfioFileOpen(path, noPassword, j, pdfError, j);
    if (!pdf) {
        fail(j, "INVALID", "Could not open PDF");
        return NULL;
    }
    pdfio_encryption_t enc;
    pdfioFileGetPermissions(pdf, &enc);
    if (enc != PDFIO_ENCRYPTION_NONE) fail(j, "ENCRYPTED", "Encrypted PDFs are unsupported");
    if (pdfioFileGetNumPages(pdf) > PAGE_LIMIT - j->pages) fail(j, "LIMIT", "Too many PDF pages");
    if (j->code) {
        pdfioFileClose(pdf);
        return NULL;
    }
    j->pages += pdfioFileGetNumPages(pdf);
    return pdf;
}

static pdfio_file_t *openPath(Job *j, Tcl_Obj *name) {
    if (strstr(Tcl_GetString(name), "\xc0\x80")) {
        fail(j, "IO", "Invalid PDF path");
        return NULL;
    }
    const char *path = Tcl_FSGetNativePath(name);
    if (!path) {
        fail(j, "IO", "Expected a native PDF path");
        return NULL;
    }
    return openInput(j, path);
}

static void field(Tcl_Obj *dict, const char *key, Tcl_Obj *val) {
    Tcl_DictObjPut(NULL, dict, Tcl_NewStringObj(key, -1), val);
}
static void metadata(Job *j, pdfio_file_t *pdf) {
    Tcl_Obj *dict = Tcl_NewDictObj();
    field(dict, "pages", Tcl_NewWideIntObj(pdfioFileGetNumPages(pdf)));
    static const struct {
        const char *key;
        const char *(*get)(pdfio_file_t *);
    } fields[] = {{"version", pdfioFileGetVersion},   {"title", pdfioFileGetTitle},
                  {"author", pdfioFileGetAuthor},     {"subject", pdfioFileGetSubject},
                  {"keywords", pdfioFileGetKeywords}, {"creator", pdfioFileGetCreator},
                  {"producer", pdfioFileGetProducer}};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        const char *v = fields[i].get(pdf);
        if (v) field(dict, fields[i].key, Tcl_NewStringObj(v, -1));
    }
    time_t created = pdfioFileGetCreationDate(pdf), modified = pdfioFileGetModificationDate(pdf);
    if (created) field(dict, "created", Tcl_NewWideIntObj(created));
    if (modified) field(dict, "modified", Tcl_NewWideIntObj(modified));
    Tcl_SetObjResult(j->ip, dict);
}
static void readInput(Job *j, pdfio_file_t *pdf, bool info, bool pages) {
    if (!pdf) return;
    if (info)
        metadata(j, pdf);
    else if (!extract(j, pdf, pages))
        fail(j, "INVALID", "Failed to extract PDF text");
    if (!pdfioFileClose(pdf)) fail(j, "IO", "Cannot close PDF");
}

/* PDFio 1.6 requires a seekable filename. Use a fresh, owner-only directory. */
static void readData(Job *j, Tcl_Obj *value, bool info, bool pages) {
    Tcl_Size length;
    unsigned char *p = Tcl_GetBytesFromObj(j->ip, value, &length);
    if (!p) {
        fail(j, "INVALID", "Expected PDF bytes");
        return;
    }
    if (length > INPUT_LIMIT) {
        fail(j, "LIMIT", "PDF input exceeds 32 MiB");
        return;
    }
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    char dir[4096], path[4112];
    if (snprintf(dir, sizeof(dir), "%s/tpdf-XXXXXX", tmp) >= (int)sizeof(dir) || !mkdtemp(dir)) {
        fail(j, "IO", "Cannot create private PDF directory");
        return;
    }
    snprintf(path, sizeof(path), "%s/input.pdf", dir);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0)
        fail(j, "IO", "Cannot create temporary PDF");
    else {
        while (length > 0) {
            ssize_t n = write(fd, p, (size_t)length);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                fail(j, "IO", "Cannot write temporary PDF");
                break;
            }
            p += n;
            length -= n;
        }
        if (close(fd)) fail(j, "IO", "Cannot close temporary PDF");
        if (!j->code) readInput(j, openInput(j, path), info, pages);
        if (unlink(path)) fail(j, "IO", "Cannot remove temporary PDF");
    }
    if (rmdir(dir)) fail(j, "IO", "Cannot remove temporary PDF directory");
}

static void merge(Job *j, Tcl_Obj *list) {
    Tcl_Size count;
    Tcl_Obj **names;
    if (Tcl_ListObjGetElements(j->ip, list, &count, &names) != TCL_OK || !count) {
        fail(j, "INPUT", "Expected a nonempty list of PDF paths");
        return;
    }
    if (count > FILE_LIMIT) {
        fail(j, "LIMIT", "At most 32 source PDFs per merge");
        return;
    }
    pdfio_file_t *files[FILE_LIMIT] = {0}, *out = createOutput(j);
    if (!out) {
        fail(j, "WRITE", "Cannot create PDF");
        return;
    }
    for (Tcl_Size i = 0; i < count && !j->code; i++) {
        pdfio_file_t *src = files[i] = openPath(j, names[i]);
        if (!src) break;
        for (size_t n = 0; n < pdfioFileGetNumPages(src) && !j->code; n++) {
            pdfio_obj_t *page = pdfioFileGetPage(src, n);
            if (!page || !pdfioPageCopy(out, page)) fail(j, "WRITE", "Cannot copy PDF page");
        }
    }
    if (!pdfioFileClose(out)) fail(j, "WRITE", "Failed to finalize PDF");
    for (Tcl_Size i = 0; i < count; i++)
        if (files[i] && !pdfioFileClose(files[i])) fail(j, "IO", "Cannot close source PDF");
}

static int command(void *data, Tcl_Interp *ip, Tcl_Size objc, Tcl_Obj *const objv[]) {
    (void)data;
    static const char *const ops[] = {"to_text",   "metadata",      "merge",
                                      "from_text", "from_markdown", NULL};
    enum { TEXT, INFO, MERGE, PLAIN, MARKDOWN };
    int op;
    if (objc < 3) {
        Tcl_WrongNumArgs(ip, 1, objv, "operation ?options? value");
        return TCL_ERROR;
    }
    if (Tcl_GetIndexFromObj(ip, objv[1], ops, "operation", TCL_EXACT, &op) != TCL_OK) return TCL_ERROR;
    Job j = {.ip = ip};
    Tcl_DStringInit(&j.output);
    if (op == TEXT || op == INFO) {
        bool pages = false, bytes = false;
        for (Tcl_Size i = 2; i < objc - 1; i++) {
            const char *arg = Tcl_GetString(objv[i]);
            if (!strcmp(arg, "-pages") && op == TEXT && !pages)
                pages = true;
            else if (!strcmp(arg, "-data") && !bytes)
                bytes = true;
            else {
                fail(&j, "OPTION", "Invalid or duplicate PDF option");
                break;
            }
        }
        Tcl_Obj *input = objv[objc - 1];
        if (!j.code && !bytes && Tcl_GetString(input)[0] == '-')
            fail(&j, "OPTION", "Expected a filename or -data followed by bytes");
        if (!j.code) {
            if (bytes)
                readData(&j, input, op == INFO, pages);
            else
                readInput(&j, openPath(&j, input), op == INFO, pages);
        }
    } else if (objc != 3) {
        Tcl_WrongNumArgs(ip, 2, objv, op == MERGE ? "documents" : "text");
        return TCL_ERROR;
    } else {
        if (op == MERGE)
            merge(&j, objv[2]);
        else if (!generate(&j, objv[2], op == MARKDOWN))
            fail(&j, "WRITE", "Cannot generate PDF");
        if (!j.code)
            Tcl_SetObjResult(ip, Tcl_NewByteArrayObj((unsigned char *)Tcl_DStringValue(&j.output),
                                                     Tcl_DStringLength(&j.output)));
    }
    Tcl_DStringFree(&j.output);
    if (!j.code) return TCL_OK;
    Tcl_SetErrorCode(ip, "TPDF", j.code, NULL);
    Tcl_SetObjResult(ip, Tcl_NewStringObj(j.message, -1));
    return TCL_ERROR;
}

DLLEXPORT int Tpdf_Init(Tcl_Interp *ip) {
    if (!Tcl_InitStubs(ip, "9.1", 0)) return TCL_ERROR;
    if (Tcl_IsSafe(ip)) {
        Tcl_SetObjResult(ip, Tcl_NewStringObj("tpdf needs a trusted interpreter", -1));
        return TCL_ERROR;
    }
    if (Tcl_PkgProvide(ip, "tpdf", TPDF_VERSION) != TCL_OK) return TCL_ERROR;
    Tcl_CreateObjCommand2(ip, "::tpdf::pdf", command, NULL, NULL);
    return TCL_OK;
}

/* Only the dedicated worker loads this entry point. Never restrict the host. */
DLLEXPORT int Tpdfworker_Init(Tcl_Interp *ip) {
    if (Tpdf_Init(ip) != TCL_OK) return TCL_ERROR;
    return tpdf_guard() ? TCL_ERROR : TCL_OK;
}
