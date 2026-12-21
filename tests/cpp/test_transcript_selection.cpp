#include "core/text/transcript_selection.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

using castor::text::ExportPiece;
using castor::text::PieceKind;
using castor::text::SelectionEndpoint;
using castor::text::SelectionRange;
using castor::text::SliceKind;
using castor::text::UnitKey;
using castor::text::UnitSlice;
using castor::text::stitchTranscriptExport;

#define TEST_CHECK(cond)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return false;                                                      \
        }                                                                      \
    } while (0)

bool testUnitKeyOrderAndValidity()
{
    const UnitKey invalid{};
    TEST_CHECK(!invalid.isValid());

    const UnitKey a{1, 1000, 0};
    const UnitKey b{1, 1000, 1};
    const UnitKey c{1, 1001, 0};
    const UnitKey d{2, 200, 0};
    TEST_CHECK(a.isValid());
    TEST_CHECK(a < b);
    TEST_CHECK(b < c);
    TEST_CHECK(c < d);
    TEST_CHECK(d > a);
    TEST_CHECK(a == (UnitKey{1, 1000, 0}));
    return true;
}

bool testSelectionRangeNormalizationAndSlicing()
{
    // Empty and invalid ranges.
    const SelectionRange invalidRange{{}, {{1, 1000, 0}, 3}};
    TEST_CHECK(!invalidRange.isValid());
    TEST_CHECK(invalidRange.isEmpty());
    TEST_CHECK(invalidRange.sliceFor({1, 1000, 0}, 10).isEmpty());

    const SelectionRange zeroRange{{{1, 1000, 0}, 4}, {{1, 1000, 0}, 4}};
    TEST_CHECK(zeroRange.isValid());
    TEST_CHECK(zeroRange.isEmpty());
    TEST_CHECK(zeroRange.sliceFor({1, 1000, 0}, 10) == (UnitSlice{SliceKind::None, 0, 0}));

    // Single-unit partial slice (backward drag normalized).
    const SelectionRange singleBackward{{{1, 1000, 0}, 8}, {{1, 1000, 0}, 2}};
    TEST_CHECK(!singleBackward.isEmpty());
    TEST_CHECK(singleBackward.start() == (SelectionEndpoint{{1, 1000, 0}, 2}));
    TEST_CHECK(singleBackward.end() == (SelectionEndpoint{{1, 1000, 0}, 8}));
    TEST_CHECK(singleBackward.sliceFor({1, 1000, 0}, 10) == (UnitSlice{SliceKind::Partial, 2, 8}));
    TEST_CHECK(singleBackward.sliceFor({1, 1000, 0}, 0) == (UnitSlice{SliceKind::None, 0, 0}));

    // Multi-unit range spanning start, middle, and end (clamping out-of-range offsets).
    const SelectionRange multi{{{2, 1002, 0}, 4}, {{1, 1000, 0}, 3}};
    TEST_CHECK(multi.start() == (SelectionEndpoint{{1, 1000, 0}, 3}));
    TEST_CHECK(multi.end() == (SelectionEndpoint{{2, 1002, 0}, 4}));
    TEST_CHECK(multi.sliceFor({1, 999, 0}, 10) == (UnitSlice{SliceKind::None, 0, 0}));
    TEST_CHECK(multi.sliceFor({1, 1000, 0}, 10) == (UnitSlice{SliceKind::Partial, 3, 10}));
    TEST_CHECK(multi.sliceFor({1, 1001, 0}, 20) == (UnitSlice{SliceKind::Full, 0, 20}));
    TEST_CHECK(multi.sliceFor({2, 200, 0}, 1) == (UnitSlice{SliceKind::Full, 0, 1}));
    TEST_CHECK(multi.sliceFor({2, 1002, 0}, 10) == (UnitSlice{SliceKind::Partial, 0, 4}));
    TEST_CHECK(multi.sliceFor({2, 1002, 0}, 3) == (UnitSlice{SliceKind::Full, 0, 3}));
    TEST_CHECK(multi.sliceFor({2, 1003, 0}, 5) == (UnitSlice{SliceKind::None, 0, 0}));

    // Atomic card (unitLength = 1) slicing.
    const SelectionRange cardRange{{{3, 300, 0}, 0}, {{3, 300, 0}, 1}};
    const UnitSlice fullCard = cardRange.sliceFor({3, 300, 0}, 1);
    TEST_CHECK(fullCard == (UnitSlice{SliceKind::Full, 0, 1}));
    TEST_CHECK(!fullCard.isEmpty());
    return true;
}

bool testStitchProseCodeAndBackticks()
{
    // Empty input.
    TEST_CHECK(stitchTranscriptExport({}).empty());

    // Single prose piece.
    TEST_CHECK(stitchTranscriptExport({
                   {{1, 1000, 0}, PieceKind::Prose, true, "Hello world", "", -1, -1},
               })
               == "Hello world");

    // Partial code stays raw without fences.
    TEST_CHECK(stitchTranscriptExport({
                   {{1, 1001, 0}, PieceKind::Code, false, "int x = 1;", "cpp", -1, -1},
               })
               == "int x = 1;");

    // Full code with language gets fenced.
    TEST_CHECK(stitchTranscriptExport({
                   {{1, 1001, 0}, PieceKind::Code, true, "int x = 1;", "cpp", -1, -1},
               })
               == "```cpp\nint x = 1;\n```");

    // Full code with "text" or empty language uses a bare fence.
    TEST_CHECK(stitchTranscriptExport({
                   {{1, 1001, 0}, PieceKind::Code, true, "plain", "text", -1, -1},
               })
               == "```\nplain\n```");
    TEST_CHECK(stitchTranscriptExport({
                   {{1, 1001, 0}, PieceKind::Code, true, "plain", "", -1, -1},
               })
               == "```\nplain\n```");

    // Backtick collision escaping bumps fence length above longest run inside body.
    const std::string mdBody = "Example:\n```cpp\nint y = 2;\n```";
    TEST_CHECK(stitchTranscriptExport({
                   {{1, 1002, 0}, PieceKind::Code, true, mdBody, "markdown", -1, -1},
               })
               == "````markdown\n" + mdBody + "\n````");
    return true;
}

bool testStitchTableDiffAtomicAndSorting()
{
    // GFM table TSV preserving empty cells inside selected rows.
    const std::vector<ExportPiece> tablePieces = {
        {{1, 1005, 5}, PieceKind::TableCell, true, "v2", "", 1, 2},
        {{1, 1005, 0}, PieceKind::TableCell, true, "Name", "", 0, 0},
        {{1, 1005, 2}, PieceKind::TableCell, true, "Value", "", 0, 2},
        {{1, 1005, 1}, PieceKind::TableCell, true, "Note", "", 0, 1},
        {{1, 1005, 4}, PieceKind::TableCell, true, "", "", 1, 1},
        {{1, 1005, 3}, PieceKind::TableCell, true, "row1", "", 1, 0},
    };
    TEST_CHECK(stitchTranscriptExport(tablePieces) == "Name\tNote\tValue\nrow1\t\tv2");

    // Multi-line diff: partial stays raw, full gets fenced as diff.
    const std::vector<ExportPiece> partialDiff = {
        {{2, 1001, 0}, PieceKind::Diff, false, "-old", "diff", -1, -1},
        {{2, 1001, 1}, PieceKind::Diff, true, "+new", "diff", -1, -1},
    };
    TEST_CHECK(stitchTranscriptExport(partialDiff) == "-old\n+new");

    const std::vector<ExportPiece> fullDiff = {
        {{2, 1001, 1}, PieceKind::Diff, true, "+new", "patch", -1, -1},
        {{2, 1001, 0}, PieceKind::Diff, true, "-old", "patch", -1, -1},
    };
    TEST_CHECK(stitchTranscriptExport(fullDiff) == "```diff\n-old\n+new\n```");

    // Combined unsorted multi-message export with atomic card and empty skipped prose.
    const std::vector<ExportPiece> combined = {
        {{2, 1000, 0}, PieceKind::Code, true, "puts(\"ok\");", "c", -1, -1},
        {{1, 1000, 0}, PieceKind::Prose, true, "Intro", "", -1, -1},
        {{1, 1001, 0}, PieceKind::Prose, true, "", "", -1, -1},
        {{2, 300, 0}, PieceKind::AtomicCard, true, "run_command: xmake", "", -1, -1},
    };
    TEST_CHECK(stitchTranscriptExport(combined)
               == "Intro\n\nrun_command: xmake\n\n```c\nputs(\"ok\");\n```");
    return true;
}

} // namespace

int runTranscriptSelectionTests()
{
    if (!testUnitKeyOrderAndValidity()) return 1;
    if (!testSelectionRangeNormalizationAndSlicing()) return 1;
    if (!testStitchProseCodeAndBackticks()) return 1;
    if (!testStitchTableDiffAtomicAndSorting()) return 1;
    std::fprintf(stdout, "PASS test_transcript_selection (UnitKey + SelectionRange + stitchTranscriptExport)\n");
    return 0;
}
