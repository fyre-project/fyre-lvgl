#include "fyre/lvgl/modifier_parser.h"

#include "fyre/lvgl/safe_attributes.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <unordered_set>

namespace fyre::lvgl {

namespace {

std::string_view trimView(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

bool isIdentStart(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool isIdentChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
}

bool isDisallowedHostKeyword(std::string_view word) {
    static const std::unordered_set<std::string_view> kForbidden = {
        "struct", "func", "function", "class", "let", "var", "const",
        "if", "else", "for", "while", "switch", "case", "return", "import",
    };
    return kForbidden.find(word) != kForbidden.end();
}

const std::unordered_map<std::string_view, ModifierContext>& builtInRegistry() {
    static const std::unordered_map<std::string_view, ModifierContext> kBuiltIns = {
        // Generic LVGL View / Box / Flex / Visual modifiers
        {"bg_color", ModifierContext::Generic},
        {"background", ModifierContext::Generic},
        {"bg_opa", ModifierContext::Generic},
        {"bg_grad_color", ModifierContext::Generic},
        {"bg_grad_dir", ModifierContext::Generic},
        {"pad_all", ModifierContext::Generic},
        {"padding", ModifierContext::Generic},
        {"pad_hor", ModifierContext::Generic},
        {"pad_ver", ModifierContext::Generic},
        {"pad_top", ModifierContext::Generic},
        {"pad_bottom", ModifierContext::Generic},
        {"pad_left", ModifierContext::Generic},
        {"pad_right", ModifierContext::Generic},
        {"pad_row", ModifierContext::Generic},
        {"pad_column", ModifierContext::Generic},
        {"radius", ModifierContext::Generic},
        {"corner_radius", ModifierContext::Generic},
        {"border_width", ModifierContext::Generic},
        {"border_color", ModifierContext::Generic},
        {"border_opa", ModifierContext::Generic},
        {"outline_width", ModifierContext::Generic},
        {"outline_color", ModifierContext::Generic},
        {"outline_pad", ModifierContext::Generic},
        {"shadow_width", ModifierContext::Generic},
        {"shadow_color", ModifierContext::Generic},
        {"shadow_opa", ModifierContext::Generic},
        {"shadow_ofs_x", ModifierContext::Generic},
        {"shadow_ofs_y", ModifierContext::Generic},
        {"opa", ModifierContext::Generic},
        {"opacity", ModifierContext::Generic},
        {"width", ModifierContext::Generic},
        {"height", ModifierContext::Generic},
        {"size", ModifierContext::Generic},
        {"min_width", ModifierContext::Generic},
        {"max_width", ModifierContext::Generic},
        {"min_height", ModifierContext::Generic},
        {"max_height", ModifierContext::Generic},
        {"flex_grow", ModifierContext::Generic},
        {"flex_flow", ModifierContext::Generic},
        {"flex_align", ModifierContext::Generic},
        {"align", ModifierContext::Generic},
        {"indicator_color", ModifierContext::Generic},
        {"knob_color", ModifierContext::Generic},
        {"anim_time", ModifierContext::Generic},
        {"clip_corner", ModifierContext::Generic},
        {"scrollable", ModifierContext::Generic},
        {"hidden", ModifierContext::Generic},
        {"on_click", ModifierContext::Generic},
        {"sheet", ModifierContext::Generic},
        {"overlay", ModifierContext::Generic},
        {"translate_x", ModifierContext::Generic},
        {"translate_y", ModifierContext::Generic},
        {"transform_scale", ModifierContext::Generic},

        // Text context-specific modifiers (VSS §11)
        {"text_color", ModifierContext::Text},
        {"text_font", ModifierContext::Text},
        {"text_align", ModifierContext::Text},
        {"text_decor", ModifierContext::Text},
        {"text_letter_space", ModifierContext::Text},
        {"text_line_space", ModifierContext::Text},
        {"text_opa", ModifierContext::Text},
        {"bold", ModifierContext::Text},
        {"italic", ModifierContext::Text},

        // Arc context-specific modifiers (VSS §11)
        {"arc_color", ModifierContext::Arc},
        {"arc_width", ModifierContext::Arc},
        {"arc_rounded", ModifierContext::Arc},
        {"arc_opa", ModifierContext::Arc},

        // Line / Shape context-specific modifiers (VSS §11)
        {"line_color", ModifierContext::Shape},
        {"line_width", ModifierContext::Shape},
        {"line_rounded", ModifierContext::Shape},
        {"line_dash_width", ModifierContext::Shape},
        {"line_dash_gap", ModifierContext::Shape},
        {"fill", ModifierContext::Shape},
        {"stroke", ModifierContext::Shape},

        // Image context-specific modifiers (VSS §11)
        {"img_recolor", ModifierContext::Image},
        {"img_recolor_opa", ModifierContext::Image},
        {"img_opa", ModifierContext::Image},
        {"resizable", ModifierContext::Image},
    };
    return kBuiltIns;
}

bool parseDoubleToken(std::string_view s, double& out) {
    if (s.empty()) return false;
    std::string buf(s);
    char* endPtr = nullptr;
    const double v = std::strtod(buf.c_str(), &endPtr);
    if (endPtr != buf.c_str() + buf.size() || !std::isfinite(v)) {
        return false;
    }
    out = v;
    return true;
}

ModifierArg parseSingleArg(std::string_view rawArg, bool& outHasAttr) {
    ModifierArg arg;
    std::string_view s = trimView(rawArg);

    // Optional label: `label: value` (not inside quotes/parens and not `http:` / `:slot`)
    if (!s.empty() && isIdentStart(s.front())) {
        size_t i = 0;
        while (i < s.size() && isIdentChar(s[i])) {
            ++i;
        }
        size_t ws = i;
        while (ws < s.size() && std::isspace(static_cast<unsigned char>(s[ws]))) {
            ++ws;
        }
        if (ws < s.size() && s[ws] == ':' && (ws + 1 >= s.size() || s[ws + 1] != '/')) {
            arg.label = std::string(s.substr(0, i));
            s = trimView(s.substr(ws + 1));
        }
    }

    arg.rawText = std::string(s);
    if (s.empty()) {
        arg.kind = ModifierArg::Kind::Identifier;
        return arg;
    }

    // Quoted string
    if ((s.front() == '"' && s.back() == '"' && s.size() >= 2)
        || (s.front() == '\'' && s.back() == '\'' && s.size() >= 2)) {
        arg.kind = ModifierArg::Kind::String;
        arg.rawText = std::string(s.substr(1, s.size() - 2));
        return arg;
    }

    // $binding
    if (s.front() == '$' && s.size() > 1) {
        arg.kind = ModifierArg::Kind::Binding;
        arg.rawText = std::string(s.substr(1));
        return arg;
    }

    // :slot reference
    if (s.front() == ':' && s.size() > 1) {
        arg.kind = ModifierArg::Kind::Slot;
        arg.rawText = std::string(s.substr(1));
        return arg;
    }

    // attr(name [, fallback])
    if (s.size() > 5
        && (s.starts_with("attr(") || s.starts_with("ATTR("))
        && s.back() == ')') {
        outHasAttr = true;
        arg.kind = ModifierArg::Kind::AttrRef;
        std::string_view inner = trimView(s.substr(5, s.size() - 6));
        const size_t comma = inner.find(',');
        if (comma != std::string_view::npos) {
            std::string_view namePart = trimView(inner.substr(0, comma));
            // Strip optional `type(...)` suffix from `attr(data-accent type(*), #fff)`
            const size_t spacePos = namePart.find(' ');
            if (spacePos != std::string_view::npos) {
                namePart = namePart.substr(0, spacePos);
            }
            arg.rawText = std::string(namePart);
            arg.fallbackText = std::string(trimView(inner.substr(comma + 1)));
        } else {
            const size_t spacePos = inner.find(' ');
            if (spacePos != std::string_view::npos) {
                inner = inner.substr(0, spacePos);
            }
            arg.rawText = std::string(inner);
        }
        return arg;
    }

    // Booleans
    if (s == "true" || s == "false") {
        arg.kind = ModifierArg::Kind::Bool;
        arg.boolValue = (s == "true");
        return arg;
    }

    // lv_color_hex(0xRRGGBB) shorthand
    if (s.starts_with("lv_color_hex(") && s.back() == ')') {
        std::string_view inner = trimView(s.substr(13, s.size() - 14));
        if (inner.starts_with("0x") || inner.starts_with("0X")) {
            inner.remove_prefix(2);
            const auto color = SafeAttributes::parseColorArgb("#" + std::string(inner));
            if (color.has_value()) {
                arg.kind = ModifierArg::Kind::Color;
                arg.colorArgb = *color;
                return arg;
            }
        }
    }

    // Percentage
    if (s.back() == '%') {
        double v = 0.0;
        if (parseDoubleToken(s.substr(0, s.size() - 1), v)) {
            arg.kind = ModifierArg::Kind::Percent;
            arg.numberValue = v;
            return arg;
        }
    }

    // Number (with optional px / ms / deg unit)
    std::string_view numPart = s;
    if (numPart.ends_with("px") || numPart.ends_with("ms")) {
        numPart.remove_suffix(2);
    } else if (numPart.ends_with("deg")) {
        numPart.remove_suffix(3);
    }
    double numVal = 0.0;
    if (parseDoubleToken(numPart, numVal)) {
        arg.kind = ModifierArg::Kind::Number;
        arg.numberValue = numVal;
        return arg;
    }

    // Color literal (#RGB, #RRGGBB, #RRGGBBAA, rgb(), rgba(), hsl(), named)
    if (const auto color = SafeAttributes::parseColorArgb(s); color.has_value()) {
        arg.kind = ModifierArg::Kind::Color;
        arg.colorArgb = *color;
        return arg;
    }

    arg.kind = ModifierArg::Kind::Identifier;
    return arg;
}

} // namespace

ModifierParser::ModifierParser() = default;

bool ModifierParser::isBuiltInModifier(std::string_view name) noexcept {
    const auto& reg = builtInRegistry();
    return reg.find(name) != reg.end();
}

ModifierContext ModifierParser::modifierContextFor(std::string_view name) noexcept {
    const auto& reg = builtInRegistry();
    if (const auto it = reg.find(name); it != reg.end()) {
        return it->second;
    }
    return ModifierContext::Generic;
}

bool ModifierParser::isTagCompatibleWithContext(std::string_view tagName, ModifierContext ctx) noexcept {
    switch (ctx) {
    case ModifierContext::Generic:
        return true;
    case ModifierContext::Text:
        return tagName == "Label" || tagName == "Text" || tagName == "Heading"
            || tagName == "Title" || tagName == "Button" || tagName == "Badge"
            || tagName == "Link" || tagName == "NavigationLink" || tagName == "Checkbox"
            || tagName == "TextArea" || tagName == "TextField" || tagName == "Dropdown"
            || tagName == "Roller" || tagName == "Spinbox" || tagName == "Tab"
            || tagName == "ListItem" || tagName == "ContentUnavailableView"
            || tagName == "Card" || tagName == "Section" || tagName == "GroupBox";
    case ModifierContext::Arc:
        return tagName == "Arc" || tagName == "Spinner" || tagName == "Scale";
    case ModifierContext::Shape:
        return tagName == "Line" || tagName == "Divider" || tagName == "Rectangle"
            || tagName == "RoundedRectangle" || tagName == "Circle" || tagName == "Capsule"
            || tagName == "Chart" || tagName == "Scale" || tagName == "Canvas";
    case ModifierContext::Image:
        return tagName == "Image" || tagName == "AsyncImage" || tagName == "ImageButton";
    }
    return true;
}

std::vector<std::string> ModifierParser::builtInModifierNames() {
    const auto& reg = builtInRegistry();
    std::vector<std::string> out;
    out.reserve(reg.size());
    for (const auto& [name, ctx] : reg) {
        (void)ctx;
        out.emplace_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

ModifierParseResult ModifierParser::parse(
    std::string_view styleText,
    uint64_t modifierGeneration,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    // Hard 32 KiB DoS budget BEFORE lexing and bypassing LRU cache!
    if (styleText.size() > kMaxInputBytes) {
        ModifierParseResult res;
        res.hadBudgetOrSyntaxError = true;
        res.issues.push_back("Style length exceeds 32 KiB DoS budget");
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Modifier,
                DiagCode::kModSyntaxOrBudget,
                "Style input exceeded 32,768-byte limit; rejected before parsing",
                nodeSummary);
        }
        return res;
    }

    const bool maybeDynamic = (styleText.find("attr(") != std::string_view::npos
                               || styleText.find("ATTR(") != std::string_view::npos);

    std::string cacheKey;
    if (!maybeDynamic) {
        cacheKey.reserve(styleText.size() + 24);
        cacheKey.append(std::to_string(modifierGeneration));
        cacheKey.push_back('\x1f');
        cacheKey.append(styleText);

        std::lock_guard<std::mutex> lock(m_cacheMutex);
        if (const auto it = m_lruIndex.find(cacheKey); it != m_lruIndex.end()) {
            m_lruList.splice(m_lruList.begin(), m_lruList, it->second);
            ModifierParseResult hit = it->second->result;
            hit.fromCache = true;
            if (hit.hadBudgetOrSyntaxError && diag != nullptr && !hit.issues.empty()) {
                diag->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Modifier,
                    DiagCode::kModSyntaxOrBudget,
                    hit.issues.front(),
                    nodeSummary);
            }
            return hit;
        }
    }

    ModifierParseResult parsed = parseUncached(styleText, diag, nodeSummary);

    if (!maybeDynamic && !parsed.hasDynamicAttr) {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        if (m_lruIndex.find(cacheKey) == m_lruIndex.end()) {
            if (m_lruList.size() >= kLruCapacity) {
                const std::string& victimKey = m_lruList.back().key;
                m_lruIndex.erase(victimKey);
                m_lruList.pop_back();
            }
            m_lruList.push_front(CacheEntry{cacheKey, modifierGeneration, parsed});
            m_lruIndex.emplace(cacheKey, m_lruList.begin());
        }
    }

    return parsed;
}

ModifierParseResult ModifierParser::parseUncached(
    std::string_view styleText,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) const {
    ModifierParseResult res;
    size_t astNodes = 0;

    auto recordIssue = [&](std::string msg) {
        res.hadBudgetOrSyntaxError = true;
        if (res.issues.size() < kMaxIssues) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Modifier,
                    DiagCode::kModSyntaxOrBudget,
                    msg,
                    nodeSummary);
            }
            res.issues.push_back(std::move(msg));
        }
    };

    size_t pos = 0;
    const size_t n = styleText.size();

    while (pos < n) {
        // Skip whitespace, semicolons, leading dots
        while (pos < n && (std::isspace(static_cast<unsigned char>(styleText[pos]))
                           || styleText[pos] == ';' || styleText[pos] == '.')) {
            ++pos;
        }
        if (pos >= n) {
            break;
        }

        // Disallow trailing closures / raw blocks `{ ... }`
        if (styleText[pos] == '{' || styleText[pos] == '}') {
            recordIssue("Disallowed brace/closure construct in modifier expression");
            break;
        }

        if (!isIdentStart(styleText[pos])) {
            recordIssue(std::string("Unexpected character '") + styleText[pos] + "' in modifier expression");
            // Advance to next separator to recover cleanly
            while (pos < n && styleText[pos] != ';' && styleText[pos] != '\n') {
                ++pos;
            }
            continue;
        }

        const size_t nameStart = pos;
        while (pos < n && isIdentChar(styleText[pos])) {
            ++pos;
        }
        const std::string_view name = styleText.substr(nameStart, pos - nameStart);

        if (isDisallowedHostKeyword(name)) {
            recordIssue("Disallowed host-language keyword '" + std::string(name) + "' in modifier style");
            break;
        }

        if (res.calls.size() >= kMaxModifiersPerStyle) {
            recordIssue("Exceeded maximum of 128 modifiers per style");
            break;
        }

        if (++astNodes > kMaxAstNodes) {
            recordIssue("Exceeded maximum of 1,024 AST nodes per style");
            break;
        }

        while (pos < n && std::isspace(static_cast<unsigned char>(styleText[pos]))) {
            ++pos;
        }

        ParsedModifierCall call;
        call.name = std::string(name);
        call.context = modifierContextFor(name);

        if (pos < n && styleText[pos] == '(') {
            ++pos; // consume '('
            size_t depth = 1;
            size_t maxDepthSeen = 1;
            char quote = '\0';
            bool escaped = false;
            size_t argStart = pos;
            bool closed = false;
            bool budgetExceeded = false;

            while (pos < n) {
                const char ch = styleText[pos];
                if (escaped) {
                    escaped = false;
                    ++pos;
                    continue;
                }
                if (quote != '\0') {
                    if (ch == '\\') {
                        escaped = true;
                    } else if (ch == quote) {
                        quote = '\0';
                    }
                    ++pos;
                    continue;
                }
                if (ch == '"' || ch == '\'') {
                    quote = ch;
                    ++pos;
                    continue;
                }
                if (ch == '{' || ch == '}') {
                    recordIssue("Disallowed closure block inside modifier arguments");
                    budgetExceeded = true;
                    break;
                }
                if (ch == '(') {
                    ++depth;
                    maxDepthSeen = std::max(maxDepthSeen, depth);
                    if (++astNodes > kMaxAstNodes) {
                        recordIssue("Exceeded maximum of 1,024 AST nodes inside modifier arguments");
                        budgetExceeded = true;
                        break;
                    }
                    if (depth > kMaxNestingDepth) {
                        recordIssue("Exceeded maximum expression nesting depth of 64");
                        budgetExceeded = true;
                        break;
                    }
                    ++pos;
                    continue;
                }
                if (ch == ')') {
                    --depth;
                    if (depth == 0) {
                        const std::string_view slice = trimView(styleText.substr(argStart, pos - argStart));
                        if (!slice.empty()) {
                            if (++astNodes > kMaxAstNodes) {
                                recordIssue("Exceeded maximum of 1,024 AST nodes");
                                budgetExceeded = true;
                                break;
                            }
                            call.args.push_back(parseSingleArg(slice, res.hasDynamicAttr));
                        }
                        ++pos; // consume ')'
                        closed = true;
                        break;
                    }
                    ++pos;
                    continue;
                }
                if (ch == ',' && depth == 1) {
                    const std::string_view slice = trimView(styleText.substr(argStart, pos - argStart));
                    if (!slice.empty()) {
                        if (++astNodes > kMaxAstNodes) {
                            recordIssue("Exceeded maximum of 1,024 AST nodes");
                            budgetExceeded = true;
                            break;
                        }
                        call.args.push_back(parseSingleArg(slice, res.hasDynamicAttr));
                    }
                    ++pos;
                    argStart = pos;
                    continue;
                }
                ++pos;
            }

            if (budgetExceeded) {
                break;
            }
            if (quote != '\0') {
                recordIssue("Unclosed string literal in modifier '" + call.name + "'");
                break;
            }
            if (!closed) {
                recordIssue("Unclosed '(' in modifier '" + call.name + "'");
                break;
            }
            (void)maxDepthSeen;
        }

        // Check for trailing closure after call, e.g. `on_click() { ... }`
        size_t look = pos;
        while (look < n && std::isspace(static_cast<unsigned char>(styleText[look]))) {
            ++look;
        }
        if (look < n && styleText[look] == '{') {
            recordIssue("Trailing closures are forbidden in modifier '" + call.name + "'");
            break;
        }

        res.calls.push_back(std::move(call));
    }

    return res;
}

std::vector<ParsedModifierCall> ModifierParser::parseAndPartitionStatements(
    const std::vector<std::string>& statements,
    std::string_view targetTagName,
    const std::vector<bridge::KeyValue>& nodeAttributes,
    uint64_t modifierGeneration,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    std::vector<ParsedModifierCall> contextBucket;
    std::vector<ParsedModifierCall> genericBucket;

    auto resolveAttrArgs = [&](ParsedModifierCall& call) {
        for (ModifierArg& arg : call.args) {
            if (arg.kind != ModifierArg::Kind::AttrRef) {
                continue;
            }
            std::optional<std::string_view> attrVal;
            for (const auto& kv : nodeAttributes) {
                if (kv.key == arg.rawText) {
                    attrVal = kv.value;
                    break;
                }
            }
            std::string_view resolvedStr = attrVal.has_value()
                ? *attrVal
                : std::string_view(arg.fallbackText);
            bool dummyAttr = false;
            ModifierArg expanded = parseSingleArg(resolvedStr, dummyAttr);
            expanded.label = std::move(arg.label);
            arg = std::move(expanded);
        }
    };

    for (const std::string& stmt : statements) {
        ModifierParseResult parsed = parse(stmt, modifierGeneration, diag, nodeSummary);
        bool seenGenericInStmt = false;

        for (ParsedModifierCall& call : parsed.calls) {
            resolveAttrArgs(call);
            if (call.context != ModifierContext::Generic) {
                if (!isTagCompatibleWithContext(targetTagName, call.context)) {
                    if (diag != nullptr) {
                        diag->emit(
                            DiagnosticSeverity::Warning,
                            DiagnosticCategory::Modifier,
                            DiagCode::kModContextViolation,
                            "Context-specific modifier '" + call.name + "' is incompatible with <"
                                + std::string(targetTagName) + ">",
                            nodeSummary);
                    }
                    continue;
                }
                // VSS §11 intra-statement barrier check
                if (seenGenericInStmt) {
                    if (diag != nullptr) {
                        diag->emit(
                            DiagnosticSeverity::Warning,
                            DiagnosticCategory::Modifier,
                            DiagCode::kModContextViolation,
                            "Context-specific modifier '" + call.name
                                + "' appears after a generic View modifier within a single statement",
                            nodeSummary);
                    }
                    continue;
                }
                contextBucket.push_back(std::move(call));
            } else {
                seenGenericInStmt = true;
                genericBucket.push_back(std::move(call));
            }
        }
    }

    contextBucket.insert(
        contextBucket.end(),
        std::make_move_iterator(genericBucket.begin()),
        std::make_move_iterator(genericBucket.end()));
    return contextBucket;
}

bool ModifierParser::probeSignature(
    std::string_view statement,
    const std::function<bool(std::string_view)>& hasCustomModifier) const {
    if (statement.empty() || statement.size() > kMaxInputBytes) {
        return false;
    }
    // Pure, lock-free parse with zero diagnostics
    const ModifierParseResult parsed = parseUncached(statement, nullptr, {});
    if (parsed.hadBudgetOrSyntaxError || parsed.calls.empty()) {
        return false;
    }
    for (const ParsedModifierCall& call : parsed.calls) {
        const bool isBuiltIn = isBuiltInModifier(call.name);
        const bool isCustom = hasCustomModifier && hasCustomModifier(call.name);
        if (!isBuiltIn && !isCustom) {
            return false;
        }
        // Signature sanity check for built-in modifiers requiring arguments
        if (isBuiltIn) {
            const bool zeroArgAllowed = (call.name == "bold" || call.name == "italic"
                                         || call.name == "resizable" || call.name == "clip_corner"
                                         || call.name == "hidden" || call.name == "scrollable");
            if (!zeroArgAllowed && call.args.empty()) {
                return false;
            }
            if ((call.name == "bg_color" || call.name == "text_color" || call.name == "border_color"
                 || call.name == "arc_color" || call.name == "indicator_color"
                 || call.name == "shadow_color" || call.name == "line_color")
                && !call.args.empty()
                && call.args[0].kind != ModifierArg::Kind::Color
                && call.args[0].kind != ModifierArg::Kind::AttrRef) {
                return false;
            }
        }
    }
    return true;
}

void ModifierParser::clearCache() {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    m_lruList.clear();
    m_lruIndex.clear();
}

size_t ModifierParser::cacheSize() const {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    return m_lruList.size();
}

} // namespace fyre::lvgl
