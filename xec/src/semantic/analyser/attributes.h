#pragma once

// semantic/analyser/attributes.h
//
// The three v0.1 attributes and their placement rules (draft: Attributes).
//   $[noreturn]         functions, methods and extern functions; no arguments
//   $[link_name("sym")] extern functions only; one non-empty string
//   $[layout("C")]      `type` declarations only; "C" is the only value
// An unknown attribute, one on a declaration it does not apply to, a wrong
// argument and a repeated attribute are all errors. Each is reported once and the
// attribute is then ignored, so one mistake does not cascade.

#include <optional>
#include <string>
#include <string_view>

#include "semantic/analyser/context.h"

namespace xenon::semantic {

enum class AttributeTarget : uint8_t { Type, Function, Method, ExternFunction, Other };

struct ParsedAttributes {
    bool noreturn = false;
    std::optional<std::string> link_name;
    bool layout_c = false;
};

inline const char* describe(AttributeTarget t) {
    switch (t) {
        case AttributeTarget::Type: return "a type";
        case AttributeTarget::Function: return "a function";
        case AttributeTarget::Method: return "a method";
        case AttributeTarget::ExternFunction: return "an extern function";
        case AttributeTarget::Other: return "this declaration";
    }
    return "this declaration";
}

inline ParsedAttributes parse_attributes(AnalysisContext& ctx, const SourceUnit& unit, const ast::AttributeLists& lists,
                                         AttributeTarget target) {
    ParsedAttributes out;
    bool seen_noreturn = false, seen_link = false, seen_layout = false;

    auto single_string = [&](const ast::Attribute& a, std::string_view attr) -> std::optional<std::string> {
        if (a.arguments.size() != 1 || !a.arguments[0] || a.arguments[0]->kind != ast::Kind::StrLit) {
            ctx.error(unit, a.span, "`$[" + std::string(attr) + "]` takes exactly one string argument");
            return std::nullopt;
        }
        const auto& lit = static_cast<const ast::StrLit&>(*a.arguments[0]);
        return string_literal_value(text_of(unit, lit.text));
    };
    auto misplaced = [&](const ast::Attribute& a, std::string_view attr, const char* applies_to) {
        ctx.error(unit, a.span, "`$[" + std::string(attr) + "]` applies to " + applies_to + ", not " + describe(target));
    };

    for (const ast::AttributeListPtr& list : lists) {
        if (!list) continue;
        for (const ast::AttributePtr& attribute : list->attributes) {
            if (!attribute) continue;
            const ast::Attribute& a = *attribute;
            std::string_view name = text_of(unit, a.name);
            // Tolerate a span that still covers the `$[` ... `]` wrapper.
            if (name.size() >= 2 && name[0] == '$' && name[1] == '[') name.remove_prefix(2);
            if (!name.empty() && name.back() == ']') name.remove_suffix(1);

            if (name == "noreturn") {
                if (target != AttributeTarget::Function && target != AttributeTarget::Method &&
                    target != AttributeTarget::ExternFunction) {
                    misplaced(a, name, "functions");
                } else if (!a.arguments.empty()) {
                    ctx.error(unit, a.span, "`$[noreturn]` takes no arguments");
                } else if (seen_noreturn) {
                    ctx.error(unit, a.span, "`$[noreturn]` appears twice on one declaration");
                } else {
                    out.noreturn = seen_noreturn = true;
                }
            } else if (name == "link_name") {
                if (target != AttributeTarget::ExternFunction) {
                    misplaced(a, name, "extern functions");
                } else if (seen_link) {
                    ctx.error(unit, a.span, "`$[link_name]` appears twice on one declaration");
                } else if (auto value = single_string(a, name)) {
                    seen_link = true;
                    if (value->empty()) ctx.error(unit, a.span, "`$[link_name]` needs a non-empty symbol");
                    else out.link_name = std::move(value);
                } else {
                    seen_link = true;
                }
            } else if (name == "layout") {
                if (target != AttributeTarget::Type) {
                    misplaced(a, name, "`type` declarations");
                } else if (seen_layout) {
                    ctx.error(unit, a.span, "`$[layout]` appears twice on one declaration");
                } else if (auto value = single_string(a, name)) {
                    seen_layout = true;
                    if (*value == "C") out.layout_c = true;
                    else ctx.error(unit, a.span, "`$[layout]` accepts only \"C\" in v0.1");
                } else {
                    seen_layout = true;
                }
            } else {
                ctx.error(unit, a.span, "unknown attribute `$[" + std::string(name) + "]`");
            }
        }
    }
    return out;
}

} // namespace xenon::semantic