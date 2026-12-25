#include "core/json/markdown_style_docs.h"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <string>
#include <string_view>

template <>
struct glz::meta<castor::json::MarkdownSyntaxPaletteDoc> {
    using T = castor::json::MarkdownSyntaxPaletteDoc;
    static constexpr auto value = object(
        "text", &T::text,
        "keyword", &T::keyword,
        "type", &T::type,
        "string", &T::string,
        "number", &T::number,
        "comment", &T::comment,
        "function", &T::function,
        "operator", &T::op,
        "property", &T::property,
        "constant", &T::constant,
        "punctuation", &T::punctuation
    );
};

template <>
struct glz::meta<castor::json::MarkdownSyntaxPalettePatchDoc> {
    using T = castor::json::MarkdownSyntaxPalettePatchDoc;
    static constexpr auto value = object(
        "text", &T::text,
        "keyword", &T::keyword,
        "type", &T::type,
        "string", &T::string,
        "number", &T::number,
        "comment", &T::comment,
        "function", &T::function,
        "operator", &T::op,
        "property", &T::property,
        "constant", &T::constant,
        "punctuation", &T::punctuation
    );
};

namespace castor::json {

namespace {

constexpr glz::opts kWriteCompactOpts{
    .skip_null_members = true,
    .prettify = false,
};

constexpr glz::opts kWritePrettyOpts{
    .skip_null_members = true,
    .prettify = true,
};

constexpr glz::opts kReadLenientOpts{
    .null_terminated = false,
    .error_on_unknown_keys = false,
};

template <typename T>
std::string encodeDoc(const T &doc, bool pretty)
{
    std::string buffer;
    const glz::error_ctx ec = pretty
        ? glz::write<kWritePrettyOpts>(doc, buffer)
        : glz::write<kWriteCompactOpts>(doc, buffer);
    return ec ? std::string{} : buffer;
}

template <typename T>
JsonDecodeResult decodeDoc(std::string_view input, T &out)
{
    JsonDecodeResult res;
    out = T{};
    const glz::error_ctx ec = glz::read<kReadLenientOpts>(out, input);
    if (ec) {
        res.ok = false;
        res.error = glz::format_error(ec, input);
        return res;
    }
    res.ok = true;
    return res;
}

void applyTypographyPatch(MarkdownTypographyDoc &dst, const MarkdownTypographyPatchDoc &p)
{
    if (p.lineHeightPercent) dst.lineHeightPercent = *p.lineHeightPercent;
    if (p.headingLineHeightPercent) dst.headingLineHeightPercent = *p.headingLineHeightPercent;
    if (p.codeLineHeightPercent) dst.codeLineHeightPercent = *p.codeLineHeightPercent;
    if (p.paragraphGapDocPx) dst.paragraphGapDocPx = *p.paragraphGapDocPx;
    if (p.paragraphGapChatPx) dst.paragraphGapChatPx = *p.paragraphGapChatPx;
    if (p.listItemGapPx) dst.listItemGapPx = *p.listItemGapPx;
    if (p.listIndentStepPx) dst.listIndentStepPx = *p.listIndentStepPx;
    if (p.listHangPx) dst.listHangPx = *p.listHangPx;
    if (p.orderedHangSmallPx) dst.orderedHangSmallPx = *p.orderedHangSmallPx;
    if (p.orderedHangLargePx) dst.orderedHangLargePx = *p.orderedHangLargePx;
    if (p.taskHangPx) dst.taskHangPx = *p.taskHangPx;
    if (p.taskAnchorFontPx) dst.taskAnchorFontPx = *p.taskAnchorFontPx;
    if (p.quoteTopGapPx) dst.quoteTopGapPx = *p.quoteTopGapPx;
    if (p.quoteNestedIndentPx) dst.quoteNestedIndentPx = *p.quoteNestedIndentPx;
    if (p.ruleVerticalGapDocPx) dst.ruleVerticalGapDocPx = *p.ruleVerticalGapDocPx;
    if (p.ruleVerticalGapChatPx) dst.ruleVerticalGapChatPx = *p.ruleVerticalGapChatPx;
    if (p.headingTopGapDocPx) dst.headingTopGapDocPx = *p.headingTopGapDocPx;
    if (p.headingTopGapChatPx) dst.headingTopGapChatPx = *p.headingTopGapChatPx;
    if (p.headingBottomGapDocPx) dst.headingBottomGapDocPx = *p.headingBottomGapDocPx;
    if (p.headingBottomGapChatPx) dst.headingBottomGapChatPx = *p.headingBottomGapChatPx;
    if (p.headingScale) dst.headingScale = *p.headingScale;
    if (p.headingWeight) dst.headingWeight = *p.headingWeight;
    if (p.strongWeight) dst.strongWeight = *p.strongWeight;
    if (p.italicWeight) dst.italicWeight = *p.italicWeight;
    if (p.inlineCodeSpacerPx) dst.inlineCodeSpacerPx = *p.inlineCodeSpacerPx;
    if (p.inlineCodeCornerRadiusPx) dst.inlineCodeCornerRadiusPx = *p.inlineCodeCornerRadiusPx;
    if (p.inlineCodePadXPx) dst.inlineCodePadXPx = *p.inlineCodePadXPx;
    if (p.inlineCodePadTopPx) dst.inlineCodePadTopPx = *p.inlineCodePadTopPx;
    if (p.inlineCodePadBottomPx) dst.inlineCodePadBottomPx = *p.inlineCodePadBottomPx;
    if (p.blockSpacingDocPx) dst.blockSpacingDocPx = *p.blockSpacingDocPx;
    if (p.blockSpacingChatPx) dst.blockSpacingChatPx = *p.blockSpacingChatPx;
    if (p.docMaxWidthPx) dst.docMaxWidthPx = *p.docMaxWidthPx;
}

void clampTypography(MarkdownTypographyDoc &t)
{
    t.lineHeightPercent = std::clamp(t.lineHeightPercent, 95, 220);
    t.headingLineHeightPercent = std::clamp(t.headingLineHeightPercent, 95, 180);
    t.codeLineHeightPercent = std::clamp(t.codeLineHeightPercent, 100, 200);
    t.paragraphGapDocPx = std::clamp(t.paragraphGapDocPx, 4, 36);
    t.paragraphGapChatPx = std::clamp(t.paragraphGapChatPx, 4, 32);
    t.listItemGapPx = std::clamp(t.listItemGapPx, 0, 20);
    t.listIndentStepPx = std::clamp(t.listIndentStepPx, 10, 36);
    t.listHangPx = std::clamp(t.listHangPx, 10, 32);
    t.orderedHangSmallPx = std::clamp(t.orderedHangSmallPx, 12, 32);
    t.orderedHangLargePx = std::clamp(t.orderedHangLargePx, 16, 40);
    t.taskHangPx = std::clamp(t.taskHangPx, 16, 36);
    t.taskAnchorFontPx = std::clamp(t.taskAnchorFontPx, 10, 24);
    t.quoteTopGapPx = std::clamp(t.quoteTopGapPx, 2, 24);
    t.quoteNestedIndentPx = std::clamp(t.quoteNestedIndentPx, 6, 28);
    t.ruleVerticalGapDocPx = std::clamp(t.ruleVerticalGapDocPx, 4, 32);
    t.ruleVerticalGapChatPx = std::clamp(t.ruleVerticalGapChatPx, 4, 28);
    for (int &v : t.headingTopGapDocPx) v = std::clamp(v, 4, 48);
    for (int &v : t.headingTopGapChatPx) v = std::clamp(v, 4, 40);
    for (int &v : t.headingBottomGapDocPx) v = std::clamp(v, 0, 24);
    for (int &v : t.headingBottomGapChatPx) v = std::clamp(v, 0, 20);
    t.headingWeight = std::clamp(t.headingWeight, 400, 900);
    t.strongWeight = std::clamp(t.strongWeight, 500, 900);
    t.italicWeight = std::clamp(t.italicWeight, 300, 700);
    t.inlineCodeSpacerPx = std::clamp(t.inlineCodeSpacerPx, 0, 18);
    t.inlineCodeCornerRadiusPx = std::clamp(t.inlineCodeCornerRadiusPx, 0.0, 12.0);
    t.inlineCodePadXPx = std::clamp(t.inlineCodePadXPx, 1.0, 12.0);
    t.inlineCodePadTopPx = std::clamp(t.inlineCodePadTopPx, 0.0, 8.0);
    t.inlineCodePadBottomPx = std::clamp(t.inlineCodePadBottomPx, 0.0, 8.0);
    t.blockSpacingDocPx = std::clamp(t.blockSpacingDocPx, 4, 28);
    t.blockSpacingChatPx = std::clamp(t.blockSpacingChatPx, 2, 24);
    t.docMaxWidthPx = std::clamp(t.docMaxWidthPx, 520, 1400);
}

void applySyntaxPatch(MarkdownSyntaxPaletteDoc &dst, const MarkdownSyntaxPalettePatchDoc &p)
{
    auto assignIfNonEmpty = [](std::string &target, const std::optional<std::string> &src) {
        if (src && !src->empty()) target = *src;
    };
    assignIfNonEmpty(dst.text, p.text);
    assignIfNonEmpty(dst.keyword, p.keyword);
    assignIfNonEmpty(dst.type, p.type);
    assignIfNonEmpty(dst.string, p.string);
    assignIfNonEmpty(dst.number, p.number);
    assignIfNonEmpty(dst.comment, p.comment);
    assignIfNonEmpty(dst.function, p.function);
    assignIfNonEmpty(dst.op, p.op);
    assignIfNonEmpty(dst.property, p.property);
    assignIfNonEmpty(dst.constant, p.constant);
    assignIfNonEmpty(dst.punctuation, p.punctuation);
}

void applyPalettePatch(MarkdownPaletteDoc &dst, const MarkdownPalettePatchDoc &p)
{
    auto assignIfNonEmpty = [](std::string &target, const std::optional<std::string> &src) {
        if (src && !src->empty()) target = *src;
    };
    assignIfNonEmpty(dst.heading, p.heading);
    assignIfNonEmpty(dst.body, p.body);
    assignIfNonEmpty(dst.quote, p.quote);
    assignIfNonEmpty(dst.strong, p.strong);
    assignIfNonEmpty(dst.italic, p.italic);
    assignIfNonEmpty(dst.codeBg, p.codeBg);
    assignIfNonEmpty(dst.codeFg, p.codeFg);
    assignIfNonEmpty(dst.link, p.link);
    assignIfNonEmpty(dst.border, p.border);
    assignIfNonEmpty(dst.borderSoft, p.borderSoft);
    assignIfNonEmpty(dst.borderStrong, p.borderStrong);
    assignIfNonEmpty(dst.tableHeaderBg, p.tableHeaderBg);
    assignIfNonEmpty(dst.marker, p.marker);
    assignIfNonEmpty(dst.nestedMarker, p.nestedMarker);
    assignIfNonEmpty(dst.taskChecked, p.taskChecked);
    assignIfNonEmpty(dst.taskUnchecked, p.taskUnchecked);
    if (p.syntax) {
        applySyntaxPatch(dst.syntax, *p.syntax);
    }
}

} // namespace

std::string encodeMarkdownStyleJson(const MarkdownStyleDoc &doc, bool pretty)
{
    return encodeDoc(doc, pretty);
}

JsonDecodeResult decodeMarkdownStyleJson(std::string_view input, MarkdownStyleDoc &out)
{
    return decodeDoc(input, out);
}

std::string encodeMarkdownStyleOverrideJson(const MarkdownStyleOverrideDoc &doc, bool pretty)
{
    return encodeDoc(doc, pretty);
}

JsonDecodeResult decodeMarkdownStyleOverrideJson(std::string_view input, MarkdownStyleOverrideDoc &out)
{
    return decodeDoc(input, out);
}

MarkdownTypographyDoc resolveMarkdownTypography(const MarkdownStyleDoc &doc,
                                                const MarkdownStyleOverrideDoc *userOverride)
{
    MarkdownTypographyDoc out = doc.typography;
    const std::string activePreset =
        (userOverride && userOverride->preset && !userOverride->preset->empty())
            ? *userOverride->preset
            : doc.preset;
    const auto it = doc.presets.find(activePreset);
    if (it != doc.presets.end()) {
        applyTypographyPatch(out, it->second);
    }
    if (userOverride && userOverride->typography) {
        applyTypographyPatch(out, *userOverride->typography);
    }
    clampTypography(out);
    return out;
}

void applyMarkdownStyleOverride(MarkdownStyleDoc &base, const MarkdownStyleOverrideDoc &patch)
{
    if (patch.preset && !patch.preset->empty()) {
        base.preset = *patch.preset;
    }
    base.typography = resolveMarkdownTypography(base, &patch);
    if (patch.palettes) {
        if (patch.palettes->dark) {
            applyPalettePatch(base.palettes.dark, *patch.palettes->dark);
        }
        if (patch.palettes->light) {
            applyPalettePatch(base.palettes.light, *patch.palettes->light);
        }
    }
}

} // namespace castor::json
