#pragma once

#include "cli/cli_app.h"
#include "cli/cli_output.h"

#include <CLI/CLI.hpp>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace castor::cli::skill {

// Identity of the generated guide; the checked-in discovery stub points agents at `castor-cli skill`.
inline constexpr const char *kName = "castor-orchestrate";
inline constexpr const char *kDescription =
    "Drive agent tasks and runtime-owned foreground terminals through the native castor-cli executable "
    "over Castor's local runtime IPC.";

namespace detail {

// Facts about one CLI11 option exactly as the guide states them.
struct OptionDoc {
    const CLI::Option *option = nullptr;
    bool positional = false;
    bool required = false;
    bool takesValue = false;
    bool unbounded = false;
    std::string name;       // "--terminal" or "task-id"
    std::string valueHint;  // "handle" or "exit|tui-idle"; empty for flags
    std::string defaultValue;
    std::string description;
    std::vector<std::string> validators;  // Validator descriptions other than enum membership.
    std::vector<const CLI::Option *> needs;
    std::vector<const CLI::Option *> excludes;
};

inline std::string join(const std::vector<std::string> &parts, std::string_view separator)
{
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += separator;
        out += parts[i];
    }
    return out;
}

inline std::vector<std::string> split(std::string_view text, char separator)
{
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (;;) {
        const std::size_t end = text.find(separator, start);
        parts.emplace_back(text.substr(start, end - start));
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return parts;
}

// CLI11 exposes the type name already joined with its validator descriptions ("TEXT:{a,b}"), so the
// bare hint is everything before the first separator.
inline std::string baseTypeHint(const CLI::Option &option)
{
    const std::string full = option.get_type_name();
    return full.substr(0, full.find(':'));
}

// `position` gives each option of the command its definition index, which orders `needs` and `excludes`.
inline OptionDoc describeOption(CLI::Option &option, const std::map<const CLI::Option *, std::size_t> &position)
{
    OptionDoc doc;
    doc.option = &option;
    doc.positional = option.get_positional();
    doc.required = option.get_required();
    // CLI11 keeps a value slot on flags and marks them with zero expected occurrences instead.
    doc.takesValue = option.get_items_expected_min() > 0;
    doc.unbounded = doc.takesValue && option.get_expected_max() == CLI::detail::expected_max_vector_size;
    doc.name = option.get_name(doc.positional);
    doc.defaultValue = option.get_default_str();
    doc.description = option.get_description();

    // IsMember validators render their accepted values as "{a,b}", which is the enum surface.
    std::vector<std::string> members;
    for (int index = 0;; ++index) {
        const CLI::Validator *validator = nullptr;
        try {
            validator = option.get_validator(index);
        } catch (const CLI::OptionNotFound &) {
            break;  // CLI11 reports the end of the validator list by throwing.
        }
        const std::string description = validator->get_description();
        if (description.size() >= 2 && description.front() == '{' && description.back() == '}') {
            members = split(std::string_view(description).substr(1, description.size() - 2), ',');
        } else if (!description.empty()) {
            doc.validators.push_back(description);
        }
    }
    if (doc.takesValue && !doc.positional) {
        doc.valueHint = members.empty() ? baseTypeHint(option) : join(members, "|");
    }
    // CLI11 keeps `needs` and `excludes` as pointer sets, so their iteration order follows heap
    // addresses. Definition order restores a rendering that is stable from run to run.
    const auto byPosition = [&position](const CLI::Option *a, const CLI::Option *b) {
        const auto foundA = position.find(a);
        const auto foundB = position.find(b);
        if (foundA == position.end() || foundB == position.end()) return a < b;
        return foundA->second < foundB->second;
    };
    for (const CLI::Option *needed : option.get_needs()) doc.needs.push_back(needed);
    std::sort(doc.needs.begin(), doc.needs.end(), byPosition);
    for (const CLI::Option *excluded : option.get_excludes()) doc.excludes.push_back(excluded);
    std::sort(doc.excludes.begin(), doc.excludes.end(), byPosition);
    return doc;
}

// Every user-facing option of a command in definition order; the help flag and hidden options stay out.
inline std::vector<OptionDoc> describeOptions(CLI::App &app)
{
    const std::vector<CLI::Option *> options = app.get_options();
    std::map<const CLI::Option *, std::size_t> position;
    for (std::size_t index = 0; index < options.size(); ++index) position.emplace(options[index], index);

    std::set<const CLI::Option *> skipped = {app.get_help_ptr(), app.get_help_all_ptr()};
    std::vector<OptionDoc> docs;
    for (CLI::Option *option : options) {
        if (skipped.count(option) != 0 || option->get_group().empty()) continue;
        docs.push_back(describeOption(*option, position));
    }
    return docs;
}

inline std::vector<CLI::App *> subcommandsOf(CLI::App &app)
{
    return app.get_subcommands([](CLI::App *) { return true; });
}

inline std::string codeSpan(std::string_view text)
{
    return "`" + std::string(text) + "`";
}

// Usage fragment without brackets, for example "--terminal <handle>" or "task-id...".
inline std::string optionFragment(const OptionDoc &doc)
{
    std::string fragment = doc.name;
    if (doc.takesValue && !doc.positional) fragment += " <" + doc.valueHint + ">";
    if (doc.unbounded) fragment += "...";
    return fragment;
}

// Options connected through `excludes` are alternatives; a subcommand that requires an option makes
// the whole alternation mandatory.
inline std::vector<std::size_t> exclusionGroup(const std::vector<OptionDoc> &docs, std::size_t start)
{
    std::vector<std::size_t> members;
    std::set<const CLI::Option *> seen;
    std::vector<std::size_t> frontier = {start};
    seen.insert(docs[start].option);
    while (!frontier.empty()) {
        const std::size_t current = frontier.back();
        frontier.pop_back();
        members.push_back(current);
        for (const CLI::Option *excluded : docs[current].excludes) {
            if (seen.count(excluded) != 0) continue;
            for (std::size_t i = 0; i < docs.size(); ++i) {
                if (docs[i].option == excluded && !docs[i].positional) {
                    seen.insert(excluded);
                    frontier.push_back(i);
                }
            }
        }
    }
    std::sort(members.begin(), members.end());
    return members;
}

// Within an alternation, options tied by `needs` are given together and render as one alternative.
inline std::vector<std::vector<std::size_t>> bundlesOf(const std::vector<OptionDoc> &docs,
                                                       const std::vector<std::size_t> &group)
{
    std::vector<std::vector<std::size_t>> bundles;
    std::set<std::size_t> assigned;
    for (const std::size_t first : group) {
        if (assigned.count(first) != 0) continue;
        std::vector<std::size_t> bundle = {first};
        assigned.insert(first);
        for (const CLI::Option *needed : docs[first].needs) {
            for (const std::size_t candidate : group) {
                if (docs[candidate].option == needed && assigned.insert(candidate).second) {
                    bundle.push_back(candidate);
                }
            }
        }
        bundles.push_back(bundle);
    }
    return bundles;
}

inline std::string alternation(const std::vector<OptionDoc> &docs,
                               const std::vector<std::size_t> &group,
                               bool mandatory)
{
    std::vector<std::string> alternatives;
    for (const auto &bundle : bundlesOf(docs, group)) {
        std::vector<std::string> fragments;
        for (const std::size_t member : bundle) fragments.push_back(optionFragment(docs[member]));
        const std::string alternative = join(fragments, " ");
        alternatives.push_back(mandatory ? alternative : "[" + alternative + "]");
    }
    return "(" + join(alternatives, " | ") + ")";
}

inline std::string usageLine(CLI::App &root, const CLI::App &sub, const std::string &path, const std::vector<OptionDoc> &docs)
{
    std::vector<std::string> parts;
    for (const OptionDoc &doc : docs) {
        if (!doc.positional) continue;
        const std::string fragment = optionFragment(doc);
        parts.push_back(doc.required ? fragment : "[" + fragment + "]");
    }

    // Supplying one member of an alternation satisfies a required-option rule, so the rule makes the
    // whole alternation mandatory.
    const bool mandatoryAlternatives = sub.get_require_option_min() > 0;
    std::set<const CLI::Option *> rendered;
    for (std::size_t i = 0; i < docs.size(); ++i) {
        const OptionDoc &doc = docs[i];
        if (doc.positional || !rendered.insert(doc.option).second) continue;
        const std::vector<std::size_t> group = exclusionGroup(docs, i);
        if (group.size() > 1) {
            for (const std::size_t member : group) rendered.insert(docs[member].option);
            parts.push_back(alternation(docs, group, mandatoryAlternatives));
            continue;
        }
        const std::string fragment = optionFragment(doc);
        parts.push_back(doc.required ? fragment : "[" + fragment + "]");
    }

    // Root flags apply to every subcommand, and fallthrough lets them follow it. Switches are repeated
    // here because they change every result; the endpoint selectors are documented once, at the root.
    for (const OptionDoc &doc : describeOptions(root)) {
        if (!doc.positional && !doc.takesValue) parts.push_back("[" + doc.name + "]");
    }
    return "castor-cli " + path + (parts.empty() ? "" : " " + join(parts, " "));
}

// `validated:` notes quote the validator description, except the CLI's own named non-empty check.
inline std::string validatorNote(const std::string &description)
{
    return "validated: " + codeSpan(description == "NONEMPTY" ? "non-empty" : description);
}

inline std::string optionNames(const std::vector<const CLI::Option *> &options)
{
    std::vector<std::string> names;
    for (const CLI::Option *option : options) names.push_back(codeSpan(option->get_name()));
    return join(names, ", ");
}

inline std::string optionBullet(const OptionDoc &doc, bool mandatoryAlternative)
{
    std::string bullet = "- " + codeSpan(optionFragment(doc));
    std::vector<std::string> notes;
    if (doc.required) {
        notes.push_back("required");
    } else if (mandatoryAlternative) {
        notes.push_back("one of the alternatives is required");
    }
    if (!doc.defaultValue.empty()) notes.push_back("default: " + codeSpan(doc.defaultValue));
    for (const auto &validator : doc.validators) notes.push_back(validatorNote(validator));
    if (!doc.needs.empty()) notes.push_back("requires " + optionNames(doc.needs));
    if (!doc.excludes.empty()) notes.push_back("excludes " + optionNames(doc.excludes));
    if (!notes.empty()) bullet += " (" + join(notes, ", ") + ")";
    if (!doc.description.empty()) bullet += ": " + doc.description;
    return bullet + "\n";
}

// A footer is rendered only where it was authored: CLI11 copies a parent's footer into subcommands
// created afterwards, so a copy equal to the parent's is not the subcommand's own.
inline std::string ownFooter(const CLI::App &sub)
{
    const std::string footer = sub.get_footer();
    const CLI::App *parent = sub.get_parent();
    if (footer.empty() || (parent != nullptr && footer == parent->get_footer())) return {};
    return footer;
}

// The children of a command as one line; empty for a command without subcommands.
inline std::string subcommandLine(CLI::App &app)
{
    std::vector<std::string> names;
    for (const CLI::App *child : subcommandsOf(app)) names.push_back(codeSpan(child->get_name()));
    return names.empty() ? std::string() : "Subcommands: " + join(names, ", ") + "\n\n";
}

inline void renderCommand(CLI::App &root, CLI::App &sub, const std::string &path, int level, std::string &out)
{
    out += std::string(static_cast<std::size_t>(level), '#') + " " + path + "\n\n";
    if (!sub.get_description().empty()) out += sub.get_description() + "\n\n";

    const std::vector<OptionDoc> docs = describeOptions(sub);
    const std::vector<CLI::App *> children = subcommandsOf(sub);
    if (children.empty()) {
        out += "Usage: " + codeSpan(usageLine(root, sub, path, docs)) + "\n\n";
    }

    std::string bullets;
    for (std::size_t i = 0; i < docs.size(); ++i) {
        bullets += optionBullet(docs[i], sub.get_require_option_min() > 0 && exclusionGroup(docs, i).size() > 1);
    }
    if (!bullets.empty()) out += bullets + "\n";

    out += subcommandLine(sub);
    const std::string footer = ownFooter(sub);
    if (!footer.empty()) out += footer + "\n\n";

    for (CLI::App *child : children) {
        renderCommand(root, *child, path + " " + child->get_name(), level + 1, out);
    }
}

} // namespace detail

// Renders the complete agent guide. Every command section and the exit codes are read from the live
// tree, so they always match the executable that produced the guide.
inline std::string renderSkillMarkdown(CLI::App &root)
{
    using detail::codeSpan;
    using detail::optionBullet;

    std::string out;
    out += std::string("---\nname: ") + kName + "\ndescription: " + kDescription + "\n---\n\n";
    out += "# Castor Orchestration CLI\n\n";
    out += "Use `castor-cli` to spawn, message, await, inspect, stop, and kill agent tasks, and to create, "
           "inspect, and control foreground terminals owned by the local `castor-runtime` process. There is "
           "no persistent MCP server; invoke the CLI only when coordinating.\n\n";
    out += "This guide is rendered from the command tree of the executable that printed it, so every "
           "subcommand, option, default, and exit code below is exact for that binary. Every subcommand also "
           "accepts `--help`.\n\n";
    out += detail::subcommandLine(root);

    out += "## Global Flags and Endpoint Resolution\n\n";
    if (!root.get_footer().empty()) out += root.get_footer() + "\n\n";
    for (const auto &doc : detail::describeOptions(root)) out += optionBullet(doc, false);
    out += "\n";

    out += "## Exit Codes\n\n";
    for (const auto &exitCode : kExitCodes) {
        out += "- " + codeSpan(std::to_string(exitCode.code)) + ": " + exitCode.meaning + "\n";
    }
    out += "\n";

    for (CLI::App *child : detail::subcommandsOf(root)) {
        detail::renderCommand(root, *child, child->get_name(), 2, out);
    }
    return out;
}

// std::filesystem::path decodes a native narrow string and re-encodes as UTF-8, so JSON never carries
// the raw argument bytes.
inline std::string pathToUtf8(const std::filesystem::path &path)
{
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char *>(utf8.data()), utf8.size());
}

// Writes the document with LF newlines in binary mode, so the file is byte-identical on every platform
// while stdout keeps the platform's own text-mode newlines.
inline bool writeFile(const std::filesystem::path &path, std::string_view content, std::string &errorOut)
{
    std::error_code ec;
    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty() && !std::filesystem::is_directory(parent, ec)) {
        std::filesystem::create_directories(parent, ec);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
    if (!out) {
        errorOut = "cannot write '" + pathToUtf8(path) + "'";
        return false;
    }
    return true;
}

inline int runSkill(CLI::App &root, const std::string &outputPath, bool jsonOutput)
{
    const std::string markdown = renderSkillMarkdown(root);
    const std::filesystem::path target(outputPath);
    if (!outputPath.empty()) {
        std::string error;
        if (!writeFile(target, markdown, error)) {
            printError(jsonOutput, "ERR_WRITE_FAILED", error);
            return kExitError;
        }
    }
    if (jsonOutput) {
        auto reply = castor::json::JsonValue::object({{"ok", true}});
        if (outputPath.empty()) {
            reply["markdown"] = markdown;
        } else {
            reply["outputPath"] = pathToUtf8(target);
        }
        fmt::print(stdout, "{}\n", reply.dump());
    } else if (outputPath.empty()) {
        fmt::print(stdout, "{}", markdown);
    }
    return kExitOk;
}

// `castor-cli skill [--output <path>]`. The guide is rendered after parsing so it reflects the final tree.
inline CLI::App *addSkillCommand(CLI::App &app, RpcPlan &plan)
{
    auto outputPath = std::make_shared<std::string>();
    auto *sub = app.add_subcommand("skill", "Print the agent guide matched to this executable")->fallthrough();
    sub->add_option("--output", *outputPath, "Write the guide to this Markdown file instead of stdout")
            ->type_name("path")
            ->check(kNonEmptyValidator);
    sub->footer(R"(Run it without `--json` to get Markdown. Pass `--output` to install the guide where an agent loader expects it; missing parent directories are created.)");
    sub->callback([&app, &plan, outputPath]() {
        plan.command = "skill";
        plan.method.clear();
        plan.local = [&app, outputPath](bool jsonOutput) { return runSkill(app, *outputPath, jsonOutput); };
    });
    return sub;
}

} // namespace castor::cli::skill
