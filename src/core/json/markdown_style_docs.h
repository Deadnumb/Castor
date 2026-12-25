#pragma once

#include "core/json/storage_docs.h"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace castor::json {

// Typography & spacing metrics for Markdown rendering (schema/markdown-style.schema.json).
struct MarkdownTypographyDoc {
    int lineHeightPercent = 108;
    int headingLineHeightPercent = 108;
    int codeLineHeightPercent = 136;
    int paragraphGapDocPx = 14;
    int paragraphGapChatPx = 11;
    int listItemGapPx = 5;
    int listIndentStepPx = 18;
    int listHangPx = 16;
    int orderedHangSmallPx = 18;
    int orderedHangLargePx = 24;
    int taskHangPx = 22;
    int taskAnchorFontPx = 15;
    int quoteTopGapPx = 6;
    int quoteNestedIndentPx = 12;
    int ruleVerticalGapDocPx = 16;
    int ruleVerticalGapChatPx = 12;
    std::array<int, 4> headingTopGapDocPx = {26, 20, 16, 12};
    std::array<int, 4> headingTopGapChatPx = {18, 15, 12, 9};
    std::array<int, 4> headingBottomGapDocPx = {8, 6, 5, 4};
    std::array<int, 4> headingBottomGapChatPx = {6, 5, 4, 3};
    std::array<std::string, 4> headingScale = {"x-large", "large", "medium", "small"};
    int headingWeight = 700;
    int strongWeight = 700;
    int italicWeight = 400;
    int inlineCodeSpacerPx = 6;
    double inlineCodeCornerRadiusPx = 4.5;
    double inlineCodePadXPx = 5.0;
    double inlineCodePadTopPx = 1.8;
    double inlineCodePadBottomPx = 1.6;
    int blockSpacingDocPx = 12;
    int blockSpacingChatPx = 8;
    int docMaxWidthPx = 800;
};

// Partial typography override for presets or user `<dataDir>/markdown-style.json`.
struct MarkdownTypographyPatchDoc {
    std::optional<int> lineHeightPercent;
    std::optional<int> headingLineHeightPercent;
    std::optional<int> codeLineHeightPercent;
    std::optional<int> paragraphGapDocPx;
    std::optional<int> paragraphGapChatPx;
    std::optional<int> listItemGapPx;
    std::optional<int> listIndentStepPx;
    std::optional<int> listHangPx;
    std::optional<int> orderedHangSmallPx;
    std::optional<int> orderedHangLargePx;
    std::optional<int> taskHangPx;
    std::optional<int> taskAnchorFontPx;
    std::optional<int> quoteTopGapPx;
    std::optional<int> quoteNestedIndentPx;
    std::optional<int> ruleVerticalGapDocPx;
    std::optional<int> ruleVerticalGapChatPx;
    std::optional<std::array<int, 4>> headingTopGapDocPx;
    std::optional<std::array<int, 4>> headingTopGapChatPx;
    std::optional<std::array<int, 4>> headingBottomGapDocPx;
    std::optional<std::array<int, 4>> headingBottomGapChatPx;
    std::optional<std::array<std::string, 4>> headingScale;
    std::optional<int> headingWeight;
    std::optional<int> strongWeight;
    std::optional<int> italicWeight;
    std::optional<int> inlineCodeSpacerPx;
    std::optional<double> inlineCodeCornerRadiusPx;
    std::optional<double> inlineCodePadXPx;
    std::optional<double> inlineCodePadTopPx;
    std::optional<double> inlineCodePadBottomPx;
    std::optional<int> blockSpacingDocPx;
    std::optional<int> blockSpacingChatPx;
    std::optional<int> docMaxWidthPx;
};

struct MarkdownSyntaxPaletteDoc {
    std::string text;
    std::string keyword;
    std::string type;
    std::string string;
    std::string number;
    std::string comment;
    std::string function;
    std::string op;
    std::string property;
    std::string constant;
    std::string punctuation;
};

struct MarkdownSyntaxPalettePatchDoc {
    std::optional<std::string> text;
    std::optional<std::string> keyword;
    std::optional<std::string> type;
    std::optional<std::string> string;
    std::optional<std::string> number;
    std::optional<std::string> comment;
    std::optional<std::string> function;
    std::optional<std::string> op;
    std::optional<std::string> property;
    std::optional<std::string> constant;
    std::optional<std::string> punctuation;
};

struct MarkdownPaletteDoc {
    std::string heading;
    std::string body;
    std::string quote;
    std::string strong;
    std::string italic;
    std::string codeBg;
    std::string codeFg;
    std::string link;
    std::string border;
    std::string borderSoft;
    std::string borderStrong;
    std::string tableHeaderBg;
    std::string marker;
    std::string nestedMarker;
    std::string taskChecked;
    std::string taskUnchecked;
    MarkdownSyntaxPaletteDoc syntax;
};

struct MarkdownPalettePatchDoc {
    std::optional<std::string> heading;
    std::optional<std::string> body;
    std::optional<std::string> quote;
    std::optional<std::string> strong;
    std::optional<std::string> italic;
    std::optional<std::string> codeBg;
    std::optional<std::string> codeFg;
    std::optional<std::string> link;
    std::optional<std::string> border;
    std::optional<std::string> borderSoft;
    std::optional<std::string> borderStrong;
    std::optional<std::string> tableHeaderBg;
    std::optional<std::string> marker;
    std::optional<std::string> nestedMarker;
    std::optional<std::string> taskChecked;
    std::optional<std::string> taskUnchecked;
    std::optional<MarkdownSyntaxPalettePatchDoc> syntax;
};

struct MarkdownPalettesDoc {
    MarkdownPaletteDoc dark;
    MarkdownPaletteDoc light;
};

struct MarkdownPalettesPatchDoc {
    std::optional<MarkdownPalettePatchDoc> dark;
    std::optional<MarkdownPalettePatchDoc> light;
};

// Full style sheet document for `resources/themes/markdown-style.json`.
struct MarkdownStyleDoc {
    int version = 1;
    std::string preset = "compact";
    MarkdownTypographyDoc typography;
    std::map<std::string, MarkdownTypographyPatchDoc> presets;
    MarkdownPalettesDoc palettes;
};

// Partial user override document for `<dataDir>/markdown-style.json`.
struct MarkdownStyleOverrideDoc {
    std::optional<int> version;
    std::optional<std::string> preset;
    std::optional<MarkdownTypographyPatchDoc> typography;
    std::optional<MarkdownPalettesPatchDoc> palettes;
};

std::string encodeMarkdownStyleJson(const MarkdownStyleDoc &doc, bool pretty = true);
JsonDecodeResult decodeMarkdownStyleJson(std::string_view input, MarkdownStyleDoc &out);
std::string encodeMarkdownStyleOverrideJson(const MarkdownStyleOverrideDoc &doc, bool pretty = true);
JsonDecodeResult decodeMarkdownStyleOverrideJson(std::string_view input, MarkdownStyleOverrideDoc &out);

// Applies a named preset from doc.presets onto a copy of doc.typography, then merges
// any explicit user overrides on top and clamps metrics into safe rendering ranges.
MarkdownTypographyDoc resolveMarkdownTypography(const MarkdownStyleDoc &doc,
                                                const MarkdownStyleOverrideDoc *userOverride = nullptr);
void applyMarkdownStyleOverride(MarkdownStyleDoc &base, const MarkdownStyleOverrideDoc &patch);

} // namespace castor::json
