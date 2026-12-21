#pragma once

#include <compare>
#include <cstdint>
#include <string>
#include <vector>

namespace castor::text {

/**
 * Stable address for a selectable transcript display unit or sub-unit (such as
 * a table cell or diff line). Ordered lexicographically by messageSeq, unitId,
 * then sub.
 */
struct UnitKey {
    std::uint64_t messageSeq = 0;
    std::uint32_t unitId = 0;
    std::uint32_t sub = 0;

    constexpr auto operator<=>(const UnitKey &) const = default;
    constexpr bool isValid() const { return messageSeq > 0; }
};

/** Character-level endpoint within a selectable unit. */
struct SelectionEndpoint {
    UnitKey key;
    std::int32_t offset = 0;

    constexpr auto operator<=>(const SelectionEndpoint &) const = default;
    constexpr bool isValid() const { return key.isValid(); }
};

/** Coverage of a single unit by a SelectionRange. */
enum class SliceKind : std::uint8_t {
    None = 0,
    Partial = 1,
    Full = 2,
};

/** Clamped character interval [start, end) selected inside a unit. */
struct UnitSlice {
    SliceKind kind = SliceKind::None;
    std::int32_t start = 0;
    std::int32_t end = 0;

    constexpr bool isEmpty() const
    {
        return kind == SliceKind::None || (kind == SliceKind::Partial && start >= end);
    }

    constexpr bool operator==(const UnitSlice &) const = default;
};

/**
 * Normalized anchor-to-focus transcript selection supporting both forward and
 * backward drags.
 */
struct SelectionRange {
    SelectionEndpoint anchor;
    SelectionEndpoint focus;

    bool isValid() const;
    bool isEmpty() const;
    SelectionEndpoint start() const;
    SelectionEndpoint end() const;
    UnitSlice sliceFor(const UnitKey &key, std::int32_t unitLength) const;
};

/** Structural kind governing how an ExportPiece is serialized. */
enum class PieceKind : std::uint8_t {
    Prose = 0,
    Code = 1,
    Diff = 2,
    TableCell = 3,
    AtomicCard = 4,
};

/** Single exported slice of transcript content ordered by key. */
struct ExportPiece {
    UnitKey key;
    PieceKind kind = PieceKind::Prose;
    bool fullUnit = true;
    std::string text;
    std::string language;
    std::int32_t tableRow = -1;
    std::int32_t tableCol = -1;
};

/**
 * Stitches ordered or unsorted ExportPieces into clean Markdown/plain-text
 * clipboard output:
 * - Table cells sharing (messageSeq, unitId) become TSV rows preserving empty cells.
 * - Diff lines sharing (messageSeq, unitId) fence as ```diff when all lines are full.
 * - Full code blocks fence with a collision-free backtick run; partial code stays raw.
 * - Distinct blocks join with "\n\n".
 */
std::string stitchTranscriptExport(const std::vector<ExportPiece> &pieces);

} // namespace castor::text
