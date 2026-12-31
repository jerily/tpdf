# tpdf

A Tcl 9.1 extension for extracting text from digital PDFs, inspecting document properties, concatenating pages and creating PDFs from text or Markdown. Use tpdf in a trusted Tcl interpreter. See [the extraction trial](tests/trial/README.md) for measured results and failure cases.

## Install

With the public ttrek registry configured, run the following command in your project.

```sh
ttrek install tpdf@0.1.2
```

## Build and test

The development build uses C11, POSIX file APIs, CMake 3.22+, pkg-config, Tcl 9.1 headers and stubs, [PDFio 1.6.7](https://github.com/michaelrsweet/pdfio/releases/tag/v1.6.7), and [cmark-gfm](https://github.com/github/cmark-gfm) 0.29.0-gfm.13. Python 3.8 or later generates encoding tables, font data and test fixtures at build or test time. The extension requires no Python runtime or installed fonts.

With the sibling `ttrek-registry` checkout containing `pdfio/1.6.7/ttrek.json`, run these commands from the `tpdf` source directory.

```sh
ttrek gen-script -registry ../ttrek-registry > build-tpdf.sh
bash build-tpdf.sh
LD_LIBRARY_PATH="$PWD/build/install/lib" build/install/bin/tclsh9.1 tests/pdf.test
```

For an existing dependency prefix, configure directly. CTest runs the Tcl suite against the built module. Ghostscript and the Poppler tools enable additional encryption and interoperability checks.

```sh
cmake -S . -B build-local -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_BUILD_TYPE=Release
cmake --build build-local --parallel
ctest --test-dir build-local --output-on-failure
cmake --install build-local --prefix "$prefix"
```

## Extract text

```tcl
package require tpdf
set text [::tpdf::pdf to_text document.pdf]
set pages [::tpdf::pdf to_text -pages document.pdf]

set f [open document.pdf rb]
try {
    set bytes [read $f]
} finally {
    close $f
}
set text [::tpdf::pdf to_text -data $bytes]
foreach page [::tpdf::pdf to_text -pages -data $bytes] {
    puts [list [dict get $page page] [dict get $page status] [dict get $page warnings]]
    puts [dict get $page text]
}
```

Pass a native local path or use `-data` with a Tcl byte array. Prefix filenames beginning with a dash with `./`. PDFio opens a seekable filename, so `-data` stages the bytes in an owner-only file in a private directory under `TMPDIR` or `/tmp`. The command removes both on return, including error paths. A terminated process can leave scratch data behind.

Plain text uses LF between lines and form feed between pages, including blank pages. An entirely textless PDF returns an empty string. Plain mode raises `TPDF PARTIAL` for known gaps. For LLM input, prefer `-pages` and retain the page number and warnings with each excerpt.

| Page status | Meaning |
| --- | --- |
| `ok` | Text was recovered without a known decoding gap. |
| `no_text` | No text was found. A blank page and an image-only scan look alike. |
| `partial` | Some text was recovered. Inspect `warnings` and replacement characters. |
| `unsupported` | No text was reliably decoded. |

The reader follows the active page tree and invoked forms. It uses Unicode maps, selected simple encodings and common glyph names. It estimates spacing and line breaks in drawing order. Multiple columns, tables, unusual fonts and rotated text can give incorrect order or spacing even with `ok`. An ambiguous inline image stops extraction of that stream. There is no OCR. Hidden or covered text can be returned.

## Generate PDFs

```tcl
set bytes [::tpdf::pdf from_text "Receipt\nΑθήνα −€12.50"]
set report [::tpdf::pdf from_markdown {# Receipt

**Balance** is not paid. See [details](https://example.org).}]
set f [open report.pdf wb]
try {
    puts -nonewline $f $report
} finally {
    close $f
}
```

Both commands return byte arrays. Pages use A4 paper, 48-point margins and 11-point body text. The writer wraps long lines, preserves explicit line breaks in plain text, expands tabs to four spaces and paginates automatically. Empty input creates a blank page. Liberation Sans and Mono cover Latin and Greek. The writer embeds complete font faces, which adds several hundred kilobytes per face. Missing glyphs raise `TPDF GLYPH`. Complex shaping, bidirectional layout and emoji are outside the current scope.

`from_markdown` walks the cmark-gfm CommonMark tree directly. It supports headings, paragraphs, emphasis, strong text, inline and fenced code, lists, indented quotes and rules. Links print their labels and destinations. Images contribute alt text and raw HTML appears literally. The writer never fetches URLs or reads linked files. There is no CSS, table layout, interactive task list or clickable link support.

## Inspect and merge

```tcl
set info [::tpdf::pdf metadata document.pdf]
set info [::tpdf::pdf metadata -data $bytes]
set combined [::tpdf::pdf merge [list cover.pdf report.pdf report.pdf]]
```

Metadata includes `pages` and `version`. Optional keys are `title`, `author`, `subject`, `keywords`, `creator`, `producer`, `created` and `modified`. Dates are Unix seconds when PDFio provides a nonzero timestamp.

`merge` takes a nonempty list of filenames and returns a PDF byte array. It preserves page order and duplicates. Its scope is page content. Bookmarks, forms, signatures, attachments and cross-document links may be lost. Merging does not sanitize a document.

## Limits and failure handling

Inspect `-errorcode` from Tcl `catch` or use `try ... trap {TPDF PARTIAL}`. Document failures use `TPDF` followed by `IO`, `INVALID`, `ENCRYPTED`, `UNSUPPORTED`, `PARTIAL` or `LIMIT`. Generation can also report `TEXT`, `GLYPH` or `WRITE`. Encrypted documents are rejected without requesting a password.

| Resource per call | Limit |
| --- | --- |
| PDF input, combined across a merge | 32 MiB |
| Output PDF | 32 MiB |
| Source or extracted text | 4 MiB |
| Decoded streams read by the extractor | 64 MiB |
| Pages | 512 |
| Source files per merge | 32 |
| Nested form invocations | 16 |
| One decoded token | 1 MiB |
| Unicode mappings | 262,144 |

PDFio can allocate memory while opening the file, before the extension can enforce its limits. Use the worker below for untrusted uploads. Treat extracted content as untrusted document data.

## Safe interpreter API

In a trusted Tcl 9.1 shell, load the dispatcher and alias only its byte-oriented command. The native `::tpdf::pdf` command stays out of the child.

```tcl
package require tpdf::safe 0.1.2
set child [interp create -safe]
try {
    interp alias $child pdf {} ::tpdf::safe::pdf
    puts [$child eval {
        set bytes [pdf from_markdown {# Weekly report}]
        pdf to_text -data $bytes
    }]
} finally {
    interp delete $child
}
```

The alias accepts `pdf from_text $text`, `pdf from_markdown $markdown`, `pdf metadata -data $bytes` and `pdf to_text ?-pages? -data $bytes`. Filenames and merging are unavailable. The embedding application controls how many calls a client can make.

Each call uses a separate process. The dispatcher launches the current Tcl shell, using the matching `bin` launcher for a `libexec` installation. It sends input through a pipe after the worker applies its restrictions. The worker needs Linux on x86-64 or arm64, Linux headers with Landlock support at build time, Landlock, seccomp, `close_range` and writable scratch space under `/tmp`. The process limits are 256 MiB of address space, four CPU seconds, six seconds of elapsed time, 8 MiB per scratch file and 16 open file descriptors. At most four workers run concurrently per user ID.

The safe API accepts up to 128 pages, 8 MiB of PDF bytes in either direction and 512 KiB of UTF-8 source. Extracted text and metadata are limited to 1 MiB, with up to 2 MiB for the serialized page list. Catch `TPDF LIMIT` for exceeded data limits, `TPDF INVALID` for invalid or unsupported input, `TPDF BUSY` for full worker slots and `TPDF UNAVAILABLE` if isolation fails or the worker exits unexpectedly. There is no in-process fallback.

## License

The tpdf source code is available under the [MIT License](LICENSE).

## Third-party files

`fonts/` contains unmodified Liberation 2.1.5 faces and their [SIL Open Font License](fonts/OFL.txt). The [cmark-gfm notices](CMARK-GFM-LICENSE.txt) and font license are installed next to the module.
