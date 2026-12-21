#include "core/text/transcript_selection.h"

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace castor::text {

namespace {

std::size_t chooseFenceLength(std::string_view text)
{
    std::size_t maxRun = 0;
    std::size_t curRun = 0;
    for (const char ch : text) {
        if (ch == '`') {
            ++curRun;
            if (curRun > maxRun) {
                maxRun = curRun;
            }
        } else {
            curRun = 0;
        }
    }
    return std::max<std::size_t>(3, maxRun + 1);
}

std::string formatFencedBlock(std::string_view body, std::string_view language)
{
    const std::string fence(chooseFenceLength(body), '`');
    std::string out;
    out.reserve(fence.size() * 2 + language.size() + body.size() + 3);
    out.append(fence);
    if (!language.empty() && language != "text") {
        out.append(language);
    }
    out.push_back('\n');
    out.append(body);
    if (body.empty() || body.back() != '\n') {
        out.push_back('\n');
    }
    out.append(fence);
    return out;
}

bool sameBlockGroup(const ExportPiece &a, const ExportPiece &b)
{
    return a.key.messageSeq == b.key.messageSeq && a.key.unitId == b.key.unitId;
}

std::string formatTableGroup(const std::vector<const ExportPiece *> &group)
{
    std::string out;
    std::size_t i = 0;
    bool firstRow = true;
    while (i < group.size()) {
        const std::int32_t rowId = group[i]->tableRow;
        std::size_t j = i + 1;
        while (j < group.size() && group[j]->tableRow == rowId) {
            ++j;
        }

        std::vector<const ExportPiece *> rowCells(group.begin() + static_cast<std::ptrdiff_t>(i),
                                                  group.begin() + static_cast<std::ptrdiff_t>(j));
        std::stable_sort(rowCells.begin(), rowCells.end(), [](const ExportPiece *a, const ExportPiece *b) {
            if (a->tableCol != b->tableCol) {
                return a->tableCol < b->tableCol;
            }
            return a->key < b->key;
        });

        if (!firstRow) {
            out.push_back('\n');
        }
        firstRow = false;

        for (std::size_t c = 0; c < rowCells.size(); ++c) {
            if (c > 0) {
                out.push_back('\t');
            }
            out.append(rowCells[c]->text);
        }
        i = j;
    }
    return out;
}

std::string formatDiffGroup(const std::vector<const ExportPiece *> &group)
{
    std::string body;
    bool allFull = !group.empty();
    for (std::size_t i = 0; i < group.size(); ++i) {
        if (i > 0) {
            body.push_back('\n');
        }
        body.append(group[i]->text);
        if (!group[i]->fullUnit) {
            allFull = false;
        }
    }
    if (body.empty()) {
        return {};
    }
    if (allFull) {
        return formatFencedBlock(body, "diff");
    }
    return body;
}

void appendBlock(std::string &out, std::string_view block)
{
    if (!out.empty()) {
        out.append("\n\n");
    }
    out.append(block);
}

} // namespace

bool SelectionRange::isValid() const
{
    return anchor.isValid() && focus.isValid();
}

bool SelectionRange::isEmpty() const
{
    return !isValid() || anchor == focus;
}

SelectionEndpoint SelectionRange::start() const
{
    return std::min(anchor, focus);
}

SelectionEndpoint SelectionRange::end() const
{
    return std::max(anchor, focus);
}

UnitSlice SelectionRange::sliceFor(const UnitKey &key, std::int32_t unitLength) const
{
    if (isEmpty() || unitLength <= 0) {
        return {SliceKind::None, 0, 0};
    }
    const SelectionEndpoint s = start();
    const SelectionEndpoint e = end();
    if (key < s.key || key > e.key) {
        return {SliceKind::None, 0, 0};
    }
    if (key > s.key && key < e.key) {
        return {SliceKind::Full, 0, unitLength};
    }
    const std::int32_t lo = (key == s.key) ? std::clamp(s.offset, 0, unitLength) : 0;
    const std::int32_t hi = (key == e.key) ? std::clamp(e.offset, 0, unitLength) : unitLength;
    if (lo >= hi) {
        return {SliceKind::None, 0, 0};
    }
    if (lo == 0 && hi == unitLength) {
        return {SliceKind::Full, 0, unitLength};
    }
    return {SliceKind::Partial, lo, hi};
}

std::string stitchTranscriptExport(const std::vector<ExportPiece> &pieces)
{
    if (pieces.empty()) {
        return {};
    }

    std::vector<const ExportPiece *> ordered;
    ordered.reserve(pieces.size());
    for (const ExportPiece &p : pieces) {
        ordered.push_back(&p);
    }
    std::stable_sort(ordered.begin(), ordered.end(), [](const ExportPiece *a, const ExportPiece *b) {
        return a->key < b->key;
    });

    std::string out;
    std::size_t i = 0;
    while (i < ordered.size()) {
        const ExportPiece *cur = ordered[i];
        if (cur->kind == PieceKind::TableCell) {
            std::vector<const ExportPiece *> group;
            group.push_back(cur);
            std::size_t j = i + 1;
            while (j < ordered.size()
                   && ordered[j]->kind == PieceKind::TableCell
                   && sameBlockGroup(*cur, *ordered[j])) {
                group.push_back(ordered[j]);
                ++j;
            }
            const std::string rendered = formatTableGroup(group);
            if (!rendered.empty()) {
                appendBlock(out, rendered);
            }
            i = j;
            continue;
        }

        if (cur->kind == PieceKind::Diff) {
            std::vector<const ExportPiece *> group;
            group.push_back(cur);
            std::size_t j = i + 1;
            while (j < ordered.size()
                   && ordered[j]->kind == PieceKind::Diff
                   && sameBlockGroup(*cur, *ordered[j])) {
                group.push_back(ordered[j]);
                ++j;
            }
            const std::string rendered = formatDiffGroup(group);
            if (!rendered.empty()) {
                appendBlock(out, rendered);
            }
            i = j;
            continue;
        }

        if (cur->kind == PieceKind::Code) {
            if (!cur->text.empty()) {
                if (cur->fullUnit) {
                    appendBlock(out, formatFencedBlock(cur->text, cur->language));
                } else {
                    appendBlock(out, cur->text);
                }
            }
            ++i;
            continue;
        }

        if (!cur->text.empty()) {
            appendBlock(out, cur->text);
        }
        ++i;
    }

    return out;
}

} // namespace castor::text
