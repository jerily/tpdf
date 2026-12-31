# Extraction trial

On Linux x86-64 with Tcl 9.1.0 and PDFio 1.6.7, the review build recovered **100 of 100 expected passages on their correct pages** in ten synthetic two-page documents. The plain and byte input paths were compared in page mode. No LLM was involved.

## Evaluation set

Each row in [cases.txt](cases.txt) defines a factual question by its field name and the exact expected answer. For example, the invoice asks for the adjustment, with the expected passage `Adjustment −€12.50` on page 2. Each document has five questions per page. The documents were generated using independent producers after developing the extractor on the files below. The reference comes from the source text. Poppler served as a separate check on the generated documents.

| Producer | Documents | Recovered |
| --- | --- | --- |
| LibreOffice Writer/Web 26.8 | Invoice, manual, itinerary, Greek dispatch note, board minutes | 10/10 each |
| Cairo PDF | Inventory, release configuration, equipment log, schedule, account notice | 10/10 each |

`score.tcl` checks one complete label and value per line after normalizing whitespace. It requires the expected page number, an `ok` status and identical results for paths and bytes. A wrong sign, identifier, negation, value or label fails the passage. The numeric thresholds are 95/100 overall and 9/10 per document. Review every miss for a silent factual change before considering a release.

These are short, controlled documents, including aligned rows, styled runs and Unicode. They do not measure performance on arbitrary uploads, dense tables, multi-column articles, scans or complex scripts.

To regenerate the evaluation with Python 3, Pycairo, LibreOffice and an installed tpdf, run from the project root.

```sh
mkdir -p build-trial
python3 tests/trial/produce.py build-trial
soffice --headless --convert-to pdf --outdir build-trial build-trial/*.html
tclsh9.1 tests/trial/score.tcl build-trial
```

## Development set

These ten existing PDFs were used to investigate parsing and spacing issues. Status counts are diagnostics. They do not measure factual accuracy. File and byte results matched on all ten.

| PDF | Pages and status |
| --- | --- |
| foo2zjs manual | 93 ok |
| Shared MIME-info specification | 19 ok |
| fig2dev TransFig manual | 21 ok, 1 partial |
| PDFio `testfiles/testpdfio.pdf` | 4 ok |
| CUPS default printer test page | 1 ok |
| CUPS English task form, LibreOffice | 1 ok |
| CUPS Russian task form, LibreOffice | 1 ok |
| Unity assertions cheat sheet, Skia/PDF m59 | 2 ok |
| zlib `crc-doc.1.0.pdf`, pdfTeX | 25 unsupported, 4 partial |
| zlib `zlib.3.pdf` | 2 ok |

The TransFig manual had unmapped codes. The CRC document uses embedded Type 1 fonts with built-in encodings and no usable Unicode map for much of the text. Plain mode flags both documents as incomplete. The development checks also exposed word spacing errors around font changes and negative word spacing. Character widths and text spacing adjustments now inform the reader's estimates.

Separate [regression fixtures](../fixtures.py) cover obsolete revisions, invisible unused resources, images, Unicode mappings, malformed streams, limits, and repeated or cyclic forms. [The Tcl suite](../pdf.test) also checks generation, metadata, merging, cleanup, and refusal to load in a safe interpreter.
