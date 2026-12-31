#include "layout.h"
#include <cmark-gfm.h>

/* Discover required faces before PDFio opens the first page stream. */
static bool prepare(Layout *l, cmark_node *doc) {
    unsigned mask = 1, events = 0;
    cmark_iter *it = cmark_iter_new(doc);
    if (!it) return false;
    while (cmark_iter_next(it) != CMARK_EVENT_DONE) {
        if (++events > 500000) {
            fail(l->job, "LIMIT", "Markdown tree too large");
            break;
        }
        switch (cmark_node_get_type(cmark_iter_get_node(it))) {
        case CMARK_NODE_HEADING:
        case CMARK_NODE_STRONG:
            mask |= 1u << BOLD;
            break;
        case CMARK_NODE_EMPH:
            mask |= 1u << ITALIC;
            break;
        case CMARK_NODE_CODE:
        case CMARK_NODE_CODE_BLOCK:
            mask |= 1u << MONO;
            break;
        default:
            break;
        }
    }
    cmark_iter_free(it);
    if ((mask & (1u << BOLD)) && (mask & (1u << ITALIC))) mask |= 1u << BOLD_ITALIC;
    return !l->job->code && embedFonts(l, mask);
}

static void indent(Layout *l, double delta) {
    l->indent += delta;
    l->x += delta;
}

static bool walk(Layout *l, cmark_iter *it) {
    unsigned bold = 0, italic = 0, depth = 0, images = 0;
    int ordinal[16];
    cmark_event_type event;
    while ((event = cmark_iter_next(it)) != CMARK_EVENT_DONE) {
        cmark_node *node = cmark_iter_get_node(it);
        bool in = event == CMARK_EVENT_ENTER;
        l->face = (bold ? BOLD : 0) | (italic ? ITALIC : 0);
        switch (cmark_node_get_type(node)) {
        case CMARK_NODE_HEADING:
            if (in) {
                bold++;
                l->size = 24 - 2 * cmark_node_get_heading_level(node);
            } else {
                endBlock(l, 6);
                l->size = 11;
                bold--;
            }
            break;
        case CMARK_NODE_STRONG:
            if (in)
                bold++;
            else
                bold--;
            break;
        case CMARK_NODE_EMPH:
            if (in)
                italic++;
            else
                italic--;
            break;
        case CMARK_NODE_PARAGRAPH:
            if (!in) endBlock(l, depth ? 2 : 6);
            break;
        case CMARK_NODE_TEXT:
        case CMARK_NODE_HTML_INLINE:
        case CMARK_NODE_HTML_BLOCK:
        case CMARK_NODE_CODE:
        case CMARK_NODE_CODE_BLOCK: {
            cmark_node_type t = cmark_node_get_type(node);
            if (t == CMARK_NODE_CODE || t == CMARK_NODE_CODE_BLOCK) l->face = MONO;
            if (!writeText(l, cmark_node_get_literal(node))) return false;
            if (t == CMARK_NODE_CODE_BLOCK || t == CMARK_NODE_HTML_BLOCK) endBlock(l, 6);
            break;
        }
        case CMARK_NODE_LIST:
            if (in) {
                if (depth == 16) return fail(l->job, "LIMIT", "Markdown list nesting exceeds 16");
                ordinal[depth++] = cmark_node_get_list_type(node) == CMARK_ORDERED_LIST
                                       ? cmark_node_get_list_start(node)
                                       : -1;
            } else {
                depth--;
                endBlock(l, 4);
            }
            break;
        case CMARK_NODE_ITEM:
            if (in) {
                char marker[32] = "• ";
                if (ordinal[depth - 1] >= 0)
                    snprintf(marker, sizeof(marker), "%d. ", ordinal[depth - 1]++);
                if (!writeText(l, marker)) return false;
                l->indent += 20;
                if (l->x < MARGIN + l->indent) l->x = MARGIN + l->indent;
            } else {
                endBlock(l, 0);
                indent(l, -20);
            }
            break;
        case CMARK_NODE_BLOCK_QUOTE:
            if (!in) endBlock(l, 4);
            indent(l, in ? 18 : -18);
            break;
        case CMARK_NODE_THEMATIC_BREAK:
            if (!rule(l)) return false;
            break;
        case CMARK_NODE_SOFTBREAK:
            if (!writeText(l, " ")) return false;
            break;
        case CMARK_NODE_LINEBREAK:
            lineBreak(l);
            break;
        case CMARK_NODE_IMAGE:
            if (in)
                images++;
            else
                images--;
            break;
        case CMARK_NODE_LINK:
            if (!in && !images) {
                const char *url = cmark_node_get_url(node);
                if (url && *url && (!writeText(l, " (") || !writeText(l, url) || !writeText(l, ")")))
                    return false;
            }
            break;
        default:
            break;
        }
        if (l->indent > 360) return fail(l->job, "LIMIT", "Markdown indentation too deep");
    }
    return true;
}

bool renderMarkdown(Layout *l, const char *s, size_t len) {
    cmark_node *doc = cmark_parse_document(s, len, CMARK_OPT_DEFAULT);
    if (!doc) return fail(l->job, "TEXT", "Failed to parse Markdown");
    bool ok = prepare(l, doc);
    if (ok) {
        cmark_iter *it = cmark_iter_new(doc);
        ok = it && walk(l, it);
        if (it) cmark_iter_free(it);
    }
    cmark_node_free(doc);
    return ok;
}
