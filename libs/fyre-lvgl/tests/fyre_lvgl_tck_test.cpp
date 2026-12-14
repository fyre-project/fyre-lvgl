#include "fyre/lvgl/runtime.h"
#include "fyre/location/location_capability.h"
#include "fyre/motion/motion_capability.h"
#include "fyre/notifications/notifications_capability.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using namespace fyre::lvgl;
namespace bridge = fyre::bridge;
namespace fs = std::filesystem;

int g_failures = 0;

void fail(const std::string& msg) {
    ++g_failures;
    std::cerr << "[TCK FAIL] " << msg << "\n";
}

#define TCK_EXPECT(cond, msg)                                  \
    do {                                                       \
        if (!(cond)) {                                         \
            fail(std::string(msg) + " (" #cond ")");           \
        }                                                      \
    } while (false)

// ---------------------------------------------------------------------------
// Minimal self-contained JSON parser for loading fyre-tck fixtures
// ---------------------------------------------------------------------------

struct JsonVal;
using JsonObj = std::map<std::string, JsonVal>;
using JsonArr = std::vector<JsonVal>;

struct JsonVal {
    std::variant<std::nullptr_t, bool, double, std::string, JsonArr, JsonObj> data = nullptr;

    [[nodiscard]] bool isNull() const { return std::holds_alternative<std::nullptr_t>(data); }
    [[nodiscard]] bool isBool() const { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool isNumber() const { return std::holds_alternative<double>(data); }
    [[nodiscard]] bool isString() const { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool isArray() const { return std::holds_alternative<JsonArr>(data); }
    [[nodiscard]] bool isObject() const { return std::holds_alternative<JsonObj>(data); }

    [[nodiscard]] bool asBool() const { return std::get<bool>(data); }
    [[nodiscard]] double asDouble() const { return std::get<double>(data); }
    [[nodiscard]] int64_t asInt64() const { return static_cast<int64_t>(std::get<double>(data)); }
    [[nodiscard]] uint64_t asUint64() const { return static_cast<uint64_t>(std::get<double>(data)); }
    [[nodiscard]] const std::string& asString() const { return std::get<std::string>(data); }
    [[nodiscard]] const JsonArr& asArray() const { return std::get<JsonArr>(data); }
    [[nodiscard]] const JsonObj& asObject() const { return std::get<JsonObj>(data); }

    [[nodiscard]] const JsonVal* find(const std::string& key) const {
        if (!isObject()) {
            return nullptr;
        }
        const auto& obj = asObject();
        const auto it = obj.find(key);
        return it != obj.end() ? &it->second : nullptr;
    }

    [[nodiscard]] const JsonVal& at(const std::string& key) const {
        return asObject().at(key);
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view src) : m_src(src) {}

    [[nodiscard]] std::optional<JsonVal> parse() {
        skipWs();
        auto val = parseValue();
        skipWs();
        if (!val || m_pos != m_src.size()) {
            return std::nullopt;
        }
        return val;
    }

private:
    void skipWs() {
        while (m_pos < m_src.size()) {
            const char c = m_src[m_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++m_pos;
            } else {
                break;
            }
        }
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    [[nodiscard]] std::optional<uint16_t> parseHex4() {
        if (m_pos + 4 > m_src.size()) {
            return std::nullopt;
        }
        uint16_t val = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = m_src[m_pos++];
            uint16_t d = 0;
            if (c >= '0' && c <= '9') d = static_cast<uint16_t>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<uint16_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') d = static_cast<uint16_t>(10 + (c - 'A'));
            else return std::nullopt;
            val = static_cast<uint16_t>((val << 4) | d);
        }
        return val;
    }

    [[nodiscard]] std::optional<std::string> parseString() {
        if (m_pos >= m_src.size() || m_src[m_pos] != '"') {
            return std::nullopt;
        }
        ++m_pos;
        std::string out;
        while (m_pos < m_src.size()) {
            const char c = m_src[m_pos++];
            if (c == '"') {
                return out;
            }
            if (c == '\\') {
                if (m_pos >= m_src.size()) {
                    return std::nullopt;
                }
                const char esc = m_src[m_pos++];
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    auto u1 = parseHex4();
                    if (!u1) return std::nullopt;
                    uint32_t cp = *u1;
                    if (cp >= 0xD800u && cp <= 0xDBFFu &&
                        m_pos + 2 <= m_src.size() &&
                        m_src[m_pos] == '\\' && m_src[m_pos + 1] == 'u') {
                        m_pos += 2;
                        auto u2 = parseHex4();
                        if (!u2 || *u2 < 0xDC00u || *u2 > 0xDFFFu) return std::nullopt;
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (*u2 - 0xDC00u));
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default:
                    return std::nullopt;
                }
            } else {
                out.push_back(c);
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<JsonVal> parseValue() {
        skipWs();
        if (m_pos >= m_src.size()) {
            return std::nullopt;
        }
        const char c = m_src[m_pos];
        if (c == '"') {
            auto s = parseString();
            if (!s) return std::nullopt;
            return JsonVal{*s};
        }
        if (c == '{') {
            ++m_pos;
            JsonObj obj;
            skipWs();
            if (m_pos < m_src.size() && m_src[m_pos] == '}') {
                ++m_pos;
                return JsonVal{std::move(obj)};
            }
            while (m_pos < m_src.size()) {
                skipWs();
                auto key = parseString();
                if (!key) return std::nullopt;
                skipWs();
                if (m_pos >= m_src.size() || m_src[m_pos] != ':') return std::nullopt;
                ++m_pos;
                auto val = parseValue();
                if (!val) return std::nullopt;
                obj.emplace(std::move(*key), std::move(*val));
                skipWs();
                if (m_pos < m_src.size() && m_src[m_pos] == ',') {
                    ++m_pos;
                    continue;
                }
                if (m_pos < m_src.size() && m_src[m_pos] == '}') {
                    ++m_pos;
                    return JsonVal{std::move(obj)};
                }
                return std::nullopt;
            }
            return std::nullopt;
        }
        if (c == '[') {
            ++m_pos;
            JsonArr arr;
            skipWs();
            if (m_pos < m_src.size() && m_src[m_pos] == ']') {
                ++m_pos;
                return JsonVal{std::move(arr)};
            }
            while (m_pos < m_src.size()) {
                auto val = parseValue();
                if (!val) return std::nullopt;
                arr.push_back(std::move(*val));
                skipWs();
                if (m_pos < m_src.size() && m_src[m_pos] == ',') {
                    ++m_pos;
                    continue;
                }
                if (m_pos < m_src.size() && m_src[m_pos] == ']') {
                    ++m_pos;
                    return JsonVal{std::move(arr)};
                }
                return std::nullopt;
            }
            return std::nullopt;
        }
        if (m_src.substr(m_pos, 4) == "true") {
            m_pos += 4;
            return JsonVal{true};
        }
        if (m_src.substr(m_pos, 5) == "false") {
            m_pos += 5;
            return JsonVal{false};
        }
        if (m_src.substr(m_pos, 4) == "null") {
            m_pos += 4;
            return JsonVal{nullptr};
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const size_t start = m_pos;
            if (m_src[m_pos] == '-') ++m_pos;
            while (m_pos < m_src.size() && m_src[m_pos] >= '0' && m_src[m_pos] <= '9') ++m_pos;
            if (m_pos < m_src.size() && m_src[m_pos] == '.') {
                ++m_pos;
                while (m_pos < m_src.size() && m_src[m_pos] >= '0' && m_src[m_pos] <= '9') ++m_pos;
            }
            if (m_pos < m_src.size() && (m_src[m_pos] == 'e' || m_src[m_pos] == 'E')) {
                ++m_pos;
                if (m_pos < m_src.size() && (m_src[m_pos] == '+' || m_src[m_pos] == '-')) ++m_pos;
                while (m_pos < m_src.size() && m_src[m_pos] >= '0' && m_src[m_pos] <= '9') ++m_pos;
            }
            const std::string token(m_src.substr(start, m_pos - start));
            char* endPtr = nullptr;
            const double num = std::strtod(token.c_str(), &endPtr);
            if (endPtr == token.c_str()) return std::nullopt;
            return JsonVal{num};
        }
        return std::nullopt;
    }

    std::string_view m_src;
    size_t m_pos = 0;
};

[[nodiscard]] std::optional<std::vector<uint8_t>> readBinaryFile(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        return std::nullopt;
    }
    const auto size = ifs.tellg();
    if (size < 0) {
        return std::nullopt;
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (size > 0) {
        ifs.read(reinterpret_cast<char*>(bytes.data()), size);
        if (!ifs) {
            return std::nullopt;
        }
    }
    return bytes;
}

[[nodiscard]] std::optional<JsonVal> readJsonFile(const fs::path& p) {
    auto raw = readBinaryFile(p);
    if (!raw) {
        return std::nullopt;
    }
    const std::string_view text(reinterpret_cast<const char*>(raw->data()), raw->size());
    return JsonParser(text).parse();
}

[[nodiscard]] std::vector<uint8_t> decodeHex(std::string_view hex) {
    std::vector<uint8_t> out;
    out.reserve(hex.size() / 2);
    auto nib = [](char c) -> uint8_t {
        if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
        if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(10 + (c - 'a'));
        if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(10 + (c - 'A'));
        return 0;
    };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<uint8_t>((nib(hex[i]) << 4) | nib(hex[i + 1])));
    }
    return out;
}

[[nodiscard]] uint64_t parseU64Field(const JsonVal& obj, const std::string& key) {
    if (const auto* s = obj.find(key + "_str"); s != nullptr && s->isString()) {
        return std::stoull(s->asString());
    }
    return obj.at(key).asUint64();
}

[[nodiscard]] bridge::SubtreeNode jsonToSubtreeNode(const JsonVal& j) {
    bridge::SubtreeNode node;
    node.id = j.at("id").asUint64();
    node.kind = static_cast<bridge::NodeKind>(j.at("kind").asUint64());
    if (const auto* t = j.find("tag_name"); t != nullptr && t->isString()) {
        node.tagName = t->asString();
    }
    if (const auto* tv = j.find("text_value"); tv != nullptr && tv->isString()) {
        node.textValue = tv->asString();
    }
    if (const auto* attrs = j.find("attributes"); attrs != nullptr && attrs->isArray()) {
        for (const auto& kv : attrs->asArray()) {
            node.attributes.push_back(bridge::KeyValue{
                kv.at("key").asString(),
                kv.at("value").asString(),
            });
        }
    }
    if (const auto* children = j.find("children"); children != nullptr && children->isArray()) {
        for (const auto& ch : children->asArray()) {
            node.children.push_back(jsonToSubtreeNode(ch));
        }
    }
    return node;
}

[[nodiscard]] bridge::ControlState jsonToControlState(const JsonVal& j) {
    const std::string& kind = j.at("kind").asString();
    if (kind == "text") {
        std::optional<int32_t> s;
        std::optional<int32_t> e;
        if (const auto* ss = j.find("selection_start"); ss != nullptr && ss->isNumber()) {
            s = static_cast<int32_t>(ss->asInt64());
        }
        if (const auto* se = j.find("selection_end"); se != nullptr && se->isNumber()) {
            e = static_cast<int32_t>(se->asInt64());
        }
        return bridge::ControlState::text(j.at("value").asString(), s, e);
    }
    if (kind == "checked") {
        return bridge::ControlState::checked(j.at("value").asBool());
    }
    return bridge::ControlState::none();
}

[[nodiscard]] bridge::RenderOp jsonToRenderOp(const JsonVal& j) {
    const std::string& op = j.at("op").asString();
    if (op == "reset_document") {
        return bridge::RenderOp::resetDocument(jsonToSubtreeNode(j.at("root")));
    }
    if (op == "insert_subtree") {
        std::optional<bridge::NodeId> prevSib;
        if (const auto* ps = j.find("previous_sibling_id"); ps != nullptr && ps->isNumber()) {
            prevSib = ps->asUint64();
        }
        return bridge::RenderOp::insertSubtree(
            j.at("parent_id").asUint64(),
            prevSib,
            jsonToSubtreeNode(j.at("node")));
    }
    if (op == "set_attribute") {
        return bridge::RenderOp::setAttribute(
            j.at("node_id").asUint64(),
            j.at("name").asString(),
            j.at("value").asString());
    }
    if (op == "set_control_state") {
        return bridge::RenderOp::setControlState(
            j.at("node_id").asUint64(),
            jsonToControlState(j.at("state")),
            j.at("acknowledged_edit_revision").asUint64());
    }
    fail("Unsupported store fixture op: " + op);
    return bridge::RenderOp::removeNode(0);
}

[[nodiscard]] bridge::RenderCommit jsonToRenderCommit(const JsonVal& j, bridge::TabId tabId = 1) {
    bridge::RenderCommit commit;
    commit.tabId = tabId;
    commit.sequence = parseU64Field(j, "sequence");
    for (const auto& opVal : j.at("ops").asArray()) {
        commit.ops.push_back(jsonToRenderOp(opVal));
    }
    return commit;
}

[[nodiscard]] fs::path resolveTckRoot() {
    if (const char* envDir = std::getenv("FYRE_TCK_DIR"); envDir != nullptr && envDir[0] != '\0') {
        return fs::path(envDir);
    }
#ifdef FYRE_TCK_DEFAULT_DIR
    return fs::path(FYRE_TCK_DEFAULT_DIR);
#else
    return fs::current_path() / ".." / "fyre-tck";
#endif
}

[[nodiscard]] std::optional<bridge::UrlContext> parseUrlContext(std::string_view name) {
    if (name == "navigation") return bridge::UrlContext::Navigation;
    if (name == "link") return bridge::UrlContext::Link;
    if (name == "share") return bridge::UrlContext::Share;
    if (name == "image") return bridge::UrlContext::Image;
    if (name == "font") return bridge::UrlContext::Font;
    if (name == "deep_link") return bridge::UrlContext::DeepLink;
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Suite 1: Golden Wire Fixtures (7 valid + 8 invalid .bin files)
// ---------------------------------------------------------------------------

void runWireSuite(const fs::path& fixturesDir) {
    const fs::path wireDir = fixturesDir / "wire";
    auto manifestOpt = readJsonFile(wireDir / "manifest.json");
    TCK_EXPECT(manifestOpt.has_value(), "wire/manifest.json must parse");
    if (!manifestOpt) return;

    const auto& validList = manifestOpt->at("valid").asArray();
    TCK_EXPECT(validList.size() == 7, "Expected 7 valid wire fixtures");
    for (const auto& entry : validList) {
        const std::string& name = entry.at("name").asString();
        const std::string& kind = entry.at("record_kind").asString();
        auto rawOpt = readBinaryFile(wireDir / entry.at("bin").asString());
        auto expOpt = readJsonFile(wireDir / entry.at("json").asString());
        TCK_EXPECT(rawOpt.has_value() && expOpt.has_value(), "Fixture files readable: " + name);
        if (!rawOpt || !expOpt) continue;

        const std::string actualSha = bridge::sha256Hex(
            std::string_view(reinterpret_cast<const char*>(rawOpt->data()), rawOpt->size()));
        TCK_EXPECT(actualSha == entry.at("sha256").asString(), "SHA-256 mismatch for " + name);

        if (kind == "RenderCommit") {
            auto res = bridge::decodeRenderCommit(*rawOpt);
            TCK_EXPECT(res.ok(), "Valid RenderCommit failed decode: " + name + " -> " + std::string(bridge::wireErrorName(res.error)));
            if (!res.ok()) continue;
            const auto& commit = *res.value;
            TCK_EXPECT(commit.tabId == parseU64Field(*expOpt, "tab_id"), name + ": tab_id mismatch");
            TCK_EXPECT(commit.sequence == parseU64Field(*expOpt, "sequence"), name + ": sequence mismatch");

            if (name == "deep_tree_2000") {
                TCK_EXPECT(commit.ops.size() == 1, "deep_tree_2000 ops len");
                const bridge::SubtreeNode* cur = &commit.ops[0].subtree;
                size_t depth = 0;
                while (!cur->children.empty()) {
                    cur = &cur->children[0];
                    ++depth;
                }
                TCK_EXPECT(depth == expOpt->at("depth").asUint64(), "deep_tree_2000 depth");
                TCK_EXPECT(cur->id == expOpt->at("leaf_id").asUint64(), "deep_tree_2000 leaf_id");
                TCK_EXPECT(cur->textValue == expOpt->at("leaf_text").asString(), "deep_tree_2000 leaf_text");
            } else {
                TCK_EXPECT(commit.styleTable.size() == expOpt->at("style_table").asArray().size(), name + ": style_table len");
                TCK_EXPECT(commit.ops.size() == expOpt->at("ops").asArray().size(), name + ": ops len");
                if (name == "render_commit_basic") {
                    TCK_EXPECT(commit.ops[2].acknowledgedEditRevision == 42, "render_commit_basic ack rev 42");
                    TCK_EXPECT(commit.ops[3].acknowledgedEditRevision == 0, "render_commit_basic ack rev 0");
                } else if (name == "render_commit_u64_max") {
                    TCK_EXPECT(commit.sequence == std::numeric_limits<uint64_t>::max(), "u64_max sequence");
                    TCK_EXPECT(commit.ops[0].subtree.id == std::numeric_limits<uint64_t>::max(), "u64_max root id");
                    TCK_EXPECT(commit.ops[1].acknowledgedEditRevision == std::numeric_limits<uint64_t>::max(), "u64_max ack rev");
                }
            }

            // Round-trip re-encode & decode check
            bridge::WireEncoder enc;
            TCK_EXPECT(enc.writeRenderCommit(commit), name + ": re-encode failed");
            auto rt = bridge::decodeRenderCommit(enc.span());
            TCK_EXPECT(rt.ok() && rt.value->sequence == commit.sequence && rt.value->ops.size() == commit.ops.size(),
                       name + ": round-trip mismatch");
        } else if (kind == "InputEventBundle") {
            auto res = bridge::decodeInputEventBundle(*rawOpt);
            TCK_EXPECT(res.ok(), "Valid InputEventBundle failed decode");
            if (!res.ok()) continue;
            const auto& events = *res.value;
            const auto& expEvents = expOpt->at("events").asArray();
            TCK_EXPECT(events.size() == expEvents.size() && events.size() == 7, "InputEventBundle must have 7 events (tags 0..6)");
            for (size_t i = 0; i < events.size(); ++i) {
                TCK_EXPECT(static_cast<uint8_t>(events[i].tag) == expEvents[i].at("tag").asUint64(),
                           "InputEventBundle tag mismatch at index " + std::to_string(i));
            }
            TCK_EXPECT(events[1].editRevision == 7, "EditControl editRevision == 7");
            TCK_EXPECT(events[2].optionalNodeId == 4, "Key optionalNodeId == 4");
            TCK_EXPECT(events[6].name == "dismiss", "CustomEvent name == dismiss");
        } else if (kind == "FontFacePayload") {
            auto res = bridge::decodeFontFacePayload(*rawOpt);
            TCK_EXPECT(res.ok(), "Valid FontFacePayload failed decode");
            if (!res.ok()) continue;
            const auto& ff = *res.value;
            TCK_EXPECT(ff.nodeId == expOpt->at("node_id").asUint64(), "FontFacePayload nodeId");
            TCK_EXPECT(ff.family == expOpt->at("family").asString(), "FontFacePayload family");
            TCK_EXPECT(ff.weight == expOpt->at("weight").asUint64(), "FontFacePayload weight");
            TCK_EXPECT(ff.fontBytes.has_value(), "FontFacePayload fontBytes present");
            if (ff.fontBytes.has_value()) {
                const auto expectedBytes = decodeHex(expOpt->at("font_bytes_hex").asString());
                TCK_EXPECT(*ff.fontBytes == expectedBytes, "FontFacePayload binary bytes exact match");
            }
        } else if (kind == "CSSEnv") {
            auto res = bridge::decodeCssEnv(*rawOpt);
            TCK_EXPECT(res.ok(), "Valid CSSEnv failed decode");
            if (!res.ok()) continue;
            const auto& env = *res.value;
            TCK_EXPECT(env.safeAreaTop == expOpt->at("safe_area_top").asDouble(), "CSSEnv safe_area_top");
            TCK_EXPECT(env.safeAreaRight == expOpt->at("safe_area_right").asDouble(), "CSSEnv safe_area_right");
            TCK_EXPECT(env.safeAreaBottom == expOpt->at("safe_area_bottom").asDouble(), "CSSEnv safe_area_bottom");
            TCK_EXPECT(env.safeAreaLeft == expOpt->at("safe_area_left").asDouble(), "CSSEnv safe_area_left");
            TCK_EXPECT(env.keyboardHeight == expOpt->at("keyboard_height").asDouble(), "CSSEnv keyboard_height");
        } else if (kind == "DialectManifest") {
            auto res = bridge::decodeDialectManifest(*rawOpt);
            TCK_EXPECT(res.ok(), "Valid DialectManifest failed decode");
            if (!res.ok()) continue;
            TCK_EXPECT(res.value->dialect == expOpt->at("dialect").asString(), "DialectManifest dialect");
            TCK_EXPECT(res.value->elements.size() == expOpt->at("elements").asArray().size(), "DialectManifest element count");
        } else {
            fail("Unknown valid wire record_kind: " + kind);
        }
    }

    const auto& invalidList = manifestOpt->at("invalid").asArray();
    TCK_EXPECT(invalidList.size() == 8, "Expected 8 invalid wire fixtures");
    for (const auto& entry : invalidList) {
        const std::string& name = entry.at("name").asString();
        const std::string& kind = entry.at("record_kind").asString();
        auto rawOpt = readBinaryFile(wireDir / entry.at("bin").asString());
        TCK_EXPECT(rawOpt.has_value(), "Invalid fixture readable: " + name);
        if (!rawOpt) continue;

        std::set<std::string> expectedErrs;
        for (const auto& e : entry.at("expected_errors").asArray()) {
            expectedErrs.insert(e.asString());
        }

        bridge::WireError gotErr = bridge::WireError::Ok;
        bool decodedOk = false;
        if (kind == "RenderCommit") {
            auto res = bridge::decodeRenderCommit(*rawOpt);
            decodedOk = res.ok();
            gotErr = res.error;
        } else if (kind == "InputEvent") {
            auto res = bridge::decodeInputEvent(*rawOpt);
            decodedOk = res.ok();
            gotErr = res.error;
        } else {
            fail("Unknown invalid wire record_kind: " + kind);
            continue;
        }

        TCK_EXPECT(!decodedOk, "Invalid fixture MUST be rejected: " + name);
        const std::string gotName(bridge::wireErrorName(gotErr));
        TCK_EXPECT(expectedErrs.count(gotName) > 0,
                   "Invalid fixture " + name + " returned unexpected error: " + gotName);
    }

    std::cout << "[TCK PASS] wire suite (7 valid + 8 invalid golden frames)\n";
}

// ---------------------------------------------------------------------------
// Suite 2: NodeStore Sequence, Wraparound, Atomic Rollback & Unidirectional
// ---------------------------------------------------------------------------

void runStoreSuite(const fs::path& fixturesDir) {
    auto docOpt = readJsonFile(fixturesDir / "store" / "sequence_and_atomicity.json");
    TCK_EXPECT(docOpt.has_value(), "store/sequence_and_atomicity.json must parse");
    if (!docOpt) return;

    for (const auto& c : docOpt->at("cases").asArray()) {
        const std::string& id = c.at("id").asString();
        if (id == "seq_zero_rejected") {
            FyreNodeStore store;
            const auto commit = jsonToRenderCommit(c.at("commits").asArray()[0]);
            const auto res = store.applyCommit(commit);
            TCK_EXPECT(!res.applied, "seq_zero_rejected: must reject");
            TCK_EXPECT(res.needsResync, "seq_zero_rejected: must request resync");
            TCK_EXPECT(res.diagnosticCode == "FYRE-BRIDGE-001", "seq_zero_rejected: diagnostic");
            TCK_EXPECT(store.lastAppliedSequence() == 0, "seq_zero_rejected: sequence remains 0");
            TCK_EXPECT(!store.rootId().has_value() && store.nodeCount() == 0, "seq_zero_rejected: store untouched");
        } else if (id == "seq_duplicate_ignored") {
            FyreNodeStore store;
            const auto r1 = store.applyCommit(jsonToRenderCommit(c.at("commits").asArray()[0]));
            const auto r2 = store.applyCommit(jsonToRenderCommit(c.at("commits").asArray()[1]));
            TCK_EXPECT(r1.applied && !r1.ignoredDuplicate, "seq_duplicate_ignored: first accepted");
            TCK_EXPECT(r2.ignoredDuplicate && !r2.applied && !r2.needsResync, "seq_duplicate_ignored: second ignored");
            TCK_EXPECT(store.lastAppliedSequence() == 1, "seq_duplicate_ignored: seq stays 1");
            const auto* n1 = store.findNode(1);
            TCK_EXPECT(n1 != nullptr && n1->attribute("title") == std::string_view("first"),
                       "seq_duplicate_ignored: attr untouched");
        } else if (id == "seq_gap_rejected_no_mutation") {
            FyreNodeStore store;
            const auto r1 = store.applyCommit(jsonToRenderCommit(c.at("commits").asArray()[0]));
            const auto r2 = store.applyCommit(jsonToRenderCommit(c.at("commits").asArray()[1]));
            TCK_EXPECT(r1.applied, "seq_gap: first accepted");
            TCK_EXPECT(!r2.applied && r2.needsResync && r2.diagnosticCode == "FYRE-BRIDGE-001",
                       "seq_gap: second rejected with resync");
            TCK_EXPECT(store.lastAppliedSequence() == 1, "seq_gap: seq stays 1");
            const auto* n1 = store.findNode(1);
            TCK_EXPECT(n1 != nullptr && n1->attribute("state") == std::string_view("clean"),
                       "seq_gap: attr untouched");
        } else if (id == "seq_u64_max_wraps_to_1") {
            FyreNodeStore store;
            bridge::RenderCommit initCommit;
            initCommit.tabId = 1;
            initCommit.sequence = std::numeric_limits<uint64_t>::max();
            initCommit.ops.push_back(bridge::RenderOp::resetDocument(jsonToSubtreeNode(c.at("initial_tree"))));
            const auto rInit = store.applyCommit(initCommit);
            TCK_EXPECT(rInit.applied && store.lastAppliedSequence() == std::numeric_limits<uint64_t>::max(),
                       "u64_max: initial commit accepted");

            const auto& steps = c.at("steps").asArray();
            const auto rZero = store.applyCommit(jsonToRenderCommit(steps[0].at("commit")));
            TCK_EXPECT(!rZero.applied && rZero.diagnosticCode == "FYRE-BRIDGE-001",
                       "u64_max: wrap to 0 rejected");
            TCK_EXPECT(store.lastAppliedSequence() == std::numeric_limits<uint64_t>::max(),
                       "u64_max: seq unchanged after 0 rejection");
            TCK_EXPECT(store.findNode(1)->attribute("step") == std::string_view("max"),
                       "u64_max: attr unchanged after 0 rejection");

            const auto rOne = store.applyCommit(jsonToRenderCommit(steps[1].at("commit")));
            TCK_EXPECT(rOne.applied && store.lastAppliedSequence() == 1, "u64_max: wrap to 1 accepted");
            TCK_EXPECT(store.findNode(1)->attribute("step") == std::string_view("wrapped-1"),
                       "u64_max: attr updated after wrap to 1");
        } else if (id == "atomic_batch_rollback_duplicate_id") {
            FyreNodeStore store;
            TCK_EXPECT(store.applyCommit(jsonToRenderCommit(c.at("setup_commit"))).applied, "dup_id: setup");
            const auto rFail = store.applyCommit(jsonToRenderCommit(c.at("failing_commit")));
            TCK_EXPECT(!rFail.applied && rFail.needsResync && rFail.diagnosticCode == "FYRE-BRIDGE-001",
                       "dup_id: failing batch rejected");
            TCK_EXPECT(store.lastAppliedSequence() == 1, "dup_id: seq rolled back");
            const auto* n1 = store.findNode(1);
            TCK_EXPECT(n1 != nullptr && !n1->hasAttribute("k") && n1->childIds.empty(),
                       "dup_id: attr 'k' rolled back and no child inserted");
        } else if (id == "atomic_batch_rollback_cycle") {
            for (const auto& sub : c.at("subcases").asArray()) {
                const std::string& subName = sub.at("name").asString();
                FyreNodeStore store;
                TCK_EXPECT(store.applyCommit(jsonToRenderCommit(c.at("setup_commit"))).applied, subName + ": setup");
                const auto rFail = store.applyCommit(jsonToRenderCommit(sub.at("failing_commit")));
                TCK_EXPECT(!rFail.applied && rFail.diagnosticCode == "FYRE-BRIDGE-001",
                           subName + ": rejected");
                TCK_EXPECT(store.lastAppliedSequence() == 1, subName + ": seq stays 1");
                const auto* n2 = store.findNode(2);
                TCK_EXPECT(n2 != nullptr && !n2->hasAttribute("mutated"), subName + ": attr rolled back");
                if (subName == "ancestor_reference_cycle") {
                    TCK_EXPECT(store.findNode(3) == nullptr, "ancestor_reference_cycle: node 3 rolled back");
                } else {
                    TCK_EXPECT(store.findNode(10) == nullptr, "intra_subtree_duplicate_id: node 10 rolled back");
                }
            }
        } else if (id == "unidirectional_no_local_attr_mutation") {
            FyreNodeStore store;
            bridge::SubtreeNode root;
            root.id = 1;
            root.kind = bridge::NodeKind::Element;
            root.tagName = "VStack";
            bridge::SubtreeNode input;
            input.id = c.at("node_id").asUint64();
            input.kind = bridge::NodeKind::Element;
            input.tagName = "TextField";
            for (const auto& [k, v] : c.at("initial_attributes").asObject()) {
                input.attributes.push_back(bridge::KeyValue{k, v.asString()});
            }
            input.controlState = bridge::ControlState::text("initial", 7, 7);
            root.children.push_back(std::move(input));

            bridge::RenderCommit setup;
            setup.tabId = 1;
            setup.sequence = 1;
            setup.ops.push_back(bridge::RenderOp::resetDocument(std::move(root)));
            TCK_EXPECT(store.applyCommit(setup).applied, "unidirectional: setup");

            const bridge::NodeId nid = c.at("node_id").asUint64();
            for (const auto& edit : c.at("local_edits").asArray()) {
                const auto& sel = edit.at("selection_utf16").asArray();
                const uint64_t rev = store.recordLocalControlEdit(
                    nid,
                    bridge::ControlState::text(
                        edit.at("text").asString(),
                        static_cast<int32_t>(sel[0].asInt64()),
                        static_cast<int32_t>(sel[1].asInt64())));
                TCK_EXPECT(rev == edit.at("edit_revision").asUint64(), "unidirectional: monotonic edit_revision");
            }

            // DOM attributes MUST remain untouched after local edits
            const auto* node = store.findNode(nid);
            TCK_EXPECT(node != nullptr, "unidirectional: node exists");
            if (node != nullptr) {
                for (const auto& [k, v] : c.at("invariants_after_local_edits").at("dom_attributes_unchanged").asObject()) {
                    TCK_EXPECT(node->attribute(k) == std::string_view(v.asString()),
                               "unidirectional: DOM attr mutated locally for key " + k);
                }
            }

            uint64_t seq = 2;
            for (const auto& step : c.at("reconciliation_steps").asArray()) {
                bridge::RenderCommit rc;
                rc.tabId = 1;
                rc.sequence = seq++;
                rc.ops.push_back(jsonToRenderOp(step.at("incoming_op")));
                TCK_EXPECT(store.applyCommit(rc).applied, "unidirectional: apply " + step.at("name").asString());
                const auto* cur = store.findNode(nid);
                const auto& cs = cur->displayedControlState();
                const auto& expSel = step.at("expected_selection_utf16").asArray();
                TCK_EXPECT(cs.textValue == step.at("expected_displayed_text").asString(),
                           "unidirectional: text mismatch in " + step.at("name").asString());
                TCK_EXPECT(cs.selectionStart == static_cast<int32_t>(expSel[0].asInt64()) &&
                           cs.selectionEnd == static_cast<int32_t>(expSel[1].asInt64()),
                           "unidirectional: selection mismatch in " + step.at("name").asString());
            }
        } else {
            fail("Unhandled store conformance case: " + id);
        }
    }

    std::cout << "[TCK PASS] store suite (7 sequence/wraparound/rollback/unidirectional cases)\n";
}

// ---------------------------------------------------------------------------
// Suite 3: URL Sanitization Matrix & Font Extension Allowlist
// ---------------------------------------------------------------------------

void runSecuritySuite(const fs::path& fixturesDir) {
    auto docOpt = readJsonFile(fixturesDir / "security" / "url_and_injection.json");
    TCK_EXPECT(docOpt.has_value(), "security/url_and_injection.json must parse");
    if (!docOpt) return;

    const auto& vectors = docOpt->at("url_vectors").asArray();
    size_t checks = 0;
    for (const auto& vec : vectors) {
        const std::string& url = vec.at("url").asString();
        const std::string& cat = vec.at("category").asString();

        for (const auto& ctxVal : vec.at("allowed_contexts").asArray()) {
            auto ctx = parseUrlContext(ctxVal.asString());
            TCK_EXPECT(ctx.has_value(), "Unknown URL context: " + ctxVal.asString());
            if (!ctx) continue;
            const auto out = SafeAttributes::sanitizeUrl(url, *ctx);
            TCK_EXPECT(out.has_value(), "URL MUST be allowed [" + cat + " / " + ctxVal.asString() + "]: " + url);
            ++checks;
        }
        for (const auto& ctxVal : vec.at("denied_contexts").asArray()) {
            auto ctx = parseUrlContext(ctxVal.asString());
            TCK_EXPECT(ctx.has_value(), "Unknown URL context: " + ctxVal.asString());
            if (!ctx) continue;
            const auto out = SafeAttributes::sanitizeUrl(url, *ctx);
            TCK_EXPECT(!out.has_value(), "URL MUST be denied [" + cat + " / " + ctxVal.asString() + "]: " + url);
            ++checks;
        }
    }

    // Extra audit guard: dot-segment authority traversal `fyre://../admin`
    TCK_EXPECT(!SafeAttributes::sanitizeUrl("fyre://../admin", bridge::UrlContext::DeepLink).has_value(),
               "fyre://../admin MUST be denied in DeepLink");
    TCK_EXPECT(!SafeAttributes::sanitizeUrl("fyre://../admin", bridge::UrlContext::Navigation).has_value(),
               "fyre://../admin MUST be denied in Navigation");
    {
        FyreDeepLinkConfiguration cfg;
        cfg.allowedHosts = {"showcase.fyre.local"};
        cfg.customSchemeToOrigin["fyre"] = "https://showcase.fyre.local";
        FyreDeepLinkRouter router(cfg);
        TCK_EXPECT(!router.route("fyre://../admin").has_value(),
                   "FyreDeepLinkRouter MUST reject fyre://../admin");
        TCK_EXPECT(router.route("fyre://showcase/vss") == std::string("https://showcase.fyre.local/showcase/vss"),
                   "FyreDeepLinkRouter MUST resolve valid fyre://showcase/vss");
    }

    const auto& fontExt = docOpt->at("font_extension_allowlist");
    for (const auto& allowed : fontExt.at("allowed").asArray()) {
        TCK_EXPECT(bridge::isSafeFontExtension(allowed.asString()),
                   "Font extension MUST be allowed: " + allowed.asString());
        ++checks;
    }
    for (const auto& denied : fontExt.at("denied").asArray()) {
        TCK_EXPECT(!bridge::isSafeFontExtension(denied.asString()),
                   "Font extension MUST be denied: " + denied.asString());
        ++checks;
    }

    std::cout << "[TCK PASS] security suite (" << checks << " URL + font extension checks)\n";
}

// ---------------------------------------------------------------------------
// Suite 4: Canonical Capabilities JSON Contract (all 7 fyre.* IDs)
// ---------------------------------------------------------------------------

void runCapabilitiesSuite(const fs::path& fixturesDir) {
    auto docOpt = readJsonFile(fixturesDir / "capabilities" / "schemas.json");
    TCK_EXPECT(docOpt.has_value(), "capabilities/schemas.json must parse");
    if (!docOpt) return;

    FyreElementRegistry registry;
    registry.registerCapability(std::make_shared<LvglClipboardCapability>());
    registry.registerCapability(std::make_shared<LvglFilePickerCapability>());
    registry.registerCapability(std::make_shared<LvglShareCapability>());
    registry.registerCapability(std::make_shared<LvglHapticsCapability>());
    registry.registerCapability(std::make_shared<fyre::location::FyreLocationCapability>());
    registry.registerCapability(std::make_shared<fyre::motion::FyreMotionCapability>());
    registry.registerCapability(std::make_shared<fyre::notifications::FyreNotificationsCapability>());

    // 1. Canonical IDs & zero forbidden aliases
    const auto registered = registry.registeredCapabilityIds();
    const std::set<std::string> regSet(registered.begin(), registered.end());
    for (const auto& cid : docOpt->at("canonical_ids").asArray()) {
        TCK_EXPECT(regSet.count(cid.asString()) == 1, "Missing canonical capability ID: " + cid.asString());
    }
    for (const auto& alias : docOpt->at("forbidden_alias_ids").asArray()) {
        TCK_EXPECT(regSet.count(alias.asString()) == 0, "Forbidden alias ID registered: " + alias.asString());
    }
    const auto manifest = registry.buildDialectManifest();
    for (const auto& cid : manifest.capabilityIds) {
        for (const auto& alias : docOpt->at("forbidden_alias_ids").asArray()) {
            TCK_EXPECT(cid != alias.asString(), "Forbidden alias ID in DialectManifest: " + cid);
        }
    }

    auto parseResp = [](const std::string& raw, const std::string& ctx) -> std::optional<JsonVal> {
        auto parsed = JsonParser(raw).parse();
        TCK_EXPECT(parsed.has_value() && parsed->isObject(), "Capability response must be JSON object: " + ctx + " => " + raw);
        return parsed;
    };

    // 2. fyre.clipboard
    {
        auto w = parseResp(registry.invokeCapability("fyre.clipboard", "write", R"({"text":"tck-clip"})"), "clipboard.write");
        TCK_EXPECT(w && w->find("ok") && w->at("ok").isBool() && w->at("ok").asBool(), "clipboard.write ok:true");
        auto r = parseResp(registry.invokeCapability("fyre.clipboard", "read", "{}"), "clipboard.read");
        TCK_EXPECT(r && r->find("text") && r->at("text").isString() && r->at("text").asString() == "tck-clip",
                   "clipboard.read returns text");
    }

    // 3. fyre.filePicker (pick + forbidden methods rejected)
    {
        const auto& fpSpec = docOpt->at("capabilities").at("fyre.filePicker");
        for (const auto& forbidden : fpSpec.at("forbidden_methods").asArray()) {
            auto resp = parseResp(
                registry.invokeCapability("fyre.filePicker", forbidden.asString(), "{}"),
                "filePicker." + forbidden.asString());
            TCK_EXPECT(resp && resp->find("error") != nullptr,
                       "filePicker forbidden method must return JSON error: " + forbidden.asString());
        }
        auto pickUnavail = parseResp(registry.invokeCapability("fyre.filePicker", "pick", "{}"), "filePicker.pick(default)");
        TCK_EXPECT(pickUnavail && pickUnavail->find("files") && pickUnavail->at("files").isArray() &&
                   pickUnavail->find("cancelled") && pickUnavail->at("cancelled").asBool(),
                   "filePicker.pick default returns files[] & cancelled:true");
    }

    // 4. fyre.share (URL scheme allow/deny + unavailable default)
    {
        const auto& shareSpec = docOpt->at("capabilities").at("fyre.share");
        for (const auto& badScheme : shareSpec.at("url_forbidden_schemes").asArray()) {
            const std::string payload = std::string(R"({"url":")") + badScheme.asString() + R"(://blocked/path"})";
            auto resp = parseResp(registry.invokeCapability("fyre.share", "share", payload), "share." + badScheme.asString());
            TCK_EXPECT(resp && resp->find("error") != nullptr && resp->find("shared") && !resp->at("shared").asBool(),
                       "fyre.share must reject forbidden scheme: " + badScheme.asString());
        }
        auto okResp = parseResp(
            registry.invokeCapability("fyre.share", "share", R"({"title":"Fyre","url":"https://fyre.dev/app"})"),
            "share.https(no-transport)");
        TCK_EXPECT(okResp && okResp->find("shared") && !okResp->at("shared").asBool() &&
                   okResp->find("error") && okResp->at("error").asString() == "unavailable",
                   "fyre.share without transport returns shared:false + error:unavailable");
    }

    // 5. fyre.haptics (all 7 allowed styles + invalid style rejected)
    {
        const auto& hapSpec = docOpt->at("capabilities").at("fyre.haptics").at("methods").at("trigger");
        for (const auto& style : hapSpec.at("allowed_styles").asArray()) {
            const std::string payload = std::string(R"({"style":")") + style.asString() + R"("})";
            auto resp = parseResp(registry.invokeCapability("fyre.haptics", "trigger", payload), "haptics." + style.asString());
            TCK_EXPECT(resp && resp->find("ok") && resp->at("ok").asBool(),
                       "fyre.haptics allowed style must return ok:true: " + style.asString());
        }
        auto bad = parseResp(registry.invokeCapability("fyre.haptics", "trigger", R"({"style":"invalid_boom"})"), "haptics.invalid");
        TCK_EXPECT(bad && bad->find("error") != nullptr, "fyre.haptics invalid style rejected");
    }

    // 6. fyre.geolocation (default unavailable, finite + bounds checks, zero fake stubs)
    {
        auto unavail = parseResp(registry.invokeCapability("fyre.geolocation", "getCurrentPosition", "{}"), "geo.default");
        TCK_EXPECT(unavail && unavail->find("error") && unavail->at("error").asString() == "unavailable",
                   "fyre.geolocation default MUST return unavailable (no fake coords)");

        fyre::location::FyreLocationCapability geoBad([]() -> std::optional<fyre::location::GeoPosition> {
            return fyre::location::GeoPosition{std::numeric_limits<double>::quiet_NaN(), 0.0, 5.0, 1700000000.0, std::nullopt, std::nullopt, std::nullopt, std::nullopt};
        });
        auto nanResp = parseResp(geoBad.invoke("getCurrentPosition", "{}"), "geo.nan");
        TCK_EXPECT(nanResp && nanResp->find("error") != nullptr, "fyre.geolocation must reject NaN");

        fyre::location::FyreLocationCapability geoOob([]() -> std::optional<fyre::location::GeoPosition> {
            return fyre::location::GeoPosition{120.0, 10.0, 5.0, 1700000000.0, std::nullopt, std::nullopt, std::nullopt, std::nullopt};
        });
        auto oobResp = parseResp(geoOob.invoke("getCurrentPosition", "{}"), "geo.oob");
        TCK_EXPECT(oobResp && oobResp->find("error") != nullptr, "fyre.geolocation must reject out-of-bounds latitude");

        fyre::location::FyreLocationCapability geoOk([]() -> std::optional<fyre::location::GeoPosition> {
            return fyre::location::GeoPosition{42.3601, -71.0589, 8.5, 1700000000.0, std::nullopt, std::nullopt, std::nullopt, std::nullopt};
        });
        auto okResp = parseResp(geoOk.invoke("getCurrentPosition", "{}"), "geo.ok");
        TCK_EXPECT(okResp && okResp->find("latitude") && okResp->find("longitude") &&
                   okResp->find("accuracy") && okResp->find("timestamp"),
                   "fyre.geolocation valid response includes latitude/longitude/accuracy/timestamp");
    }

    // 7. fyre.motion (default unavailable, finite checks)
    {
        auto unavail = parseResp(registry.invokeCapability("fyre.motion", "requestCurrentMotion", "{}"), "motion.default");
        TCK_EXPECT(unavail && unavail->find("error") && unavail->at("error").asString() == "unavailable",
                   "fyre.motion default MUST return unavailable");

        fyre::motion::FyreMotionCapability motInf([]() -> std::optional<fyre::motion::MotionSample> {
            return fyre::motion::MotionSample{std::numeric_limits<double>::infinity(), 0.0, 9.8, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1700000000.0};
        });
        auto infResp = parseResp(motInf.invoke("requestCurrentMotion", "{}"), "motion.inf");
        TCK_EXPECT(infResp && infResp->find("error") != nullptr, "fyre.motion must reject Inf");

        fyre::motion::FyreMotionCapability motOk([]() -> std::optional<fyre::motion::MotionSample> {
            return fyre::motion::MotionSample{0.1, 0.2, 9.81, 0.01, 0.02, 0.03, 0.0, 0.0, 0.0, 1700000000.0};
        });
        auto okResp = parseResp(motOk.invoke("requestCurrentMotion", "{}"), "motion.ok");
        TCK_EXPECT(okResp && okResp->find("acceleration") && okResp->find("rotationRate") && okResp->find("timestamp"),
                   "fyre.motion valid response includes acceleration/rotationRate/timestamp");
    }

    // 8. fyre.notifications (permission gating + status + post)
    {
        auto permDenied = parseResp(registry.invokeCapability("fyre.notifications", "requestPermission", "{}"), "notif.perm.default");
        TCK_EXPECT(permDenied && permDenied->find("status") && permDenied->at("status").asString() == "denied",
                   "fyre.notifications default permission must be denied");

        auto postDenied = parseResp(
            registry.invokeCapability("fyre.notifications", "post", R"({"title":"Hi","body":"Test"})"),
            "notif.post.denied");
        TCK_EXPECT(postDenied && postDenied->find("delivered") && !postDenied->at("delivered").asBool() &&
                   postDenied->find("error") && postDenied->at("error").asString() == "permission_denied",
                   "fyre.notifications post without permission must return delivered:false + permission_denied");

        fyre::notifications::FyreNotificationsCapability grantedNotif;
        grantedNotif.setPermissionHandler([]() { return std::string("granted"); });
        auto permGranted = parseResp(grantedNotif.invoke("requestPermission", "{}"), "notif.perm.granted");
        TCK_EXPECT(permGranted && permGranted->find("status") && permGranted->at("status").asString() == "granted",
                   "fyre.notifications granted status");
        auto postOk = parseResp(
            grantedNotif.invoke("post", R"({"id":"n-1","title":"Alert","body":"Ready"})"),
            "notif.post.granted");
        TCK_EXPECT(postOk && postOk->find("delivered") && postOk->at("delivered").asBool() &&
                   postOk->find("id") && postOk->at("id").asString() == "n-1",
                   "fyre.notifications post when granted returns delivered:true + id");
    }

    std::cout << "[TCK PASS] capabilities suite (all 7 canonical fyre.* contracts)\n";
}

} // namespace

int main() {
    const fs::path tckRoot = resolveTckRoot();
    const fs::path fixturesDir = tckRoot / "fixtures";
    if (!fs::is_directory(fixturesDir)) {
        std::cerr << "[TCK FAIL] FYRE_TCK_DIR fixtures directory not found: " << fixturesDir << "\n";
        return 1;
    }

    std::cout << "Running fyre-lvgl TCK conformance suite against: " << fixturesDir << "\n";
    runWireSuite(fixturesDir);
    runStoreSuite(fixturesDir);
    runSecuritySuite(fixturesDir);
    runCapabilitiesSuite(fixturesDir);

    if (g_failures > 0) {
        std::cerr << "fyre_lvgl_tck_test FAILED with " << g_failures << " failure(s).\n";
        return 1;
    }
    std::cout << "ALL fyre-lvgl TCK conformance suites PASSED!\n";
    return 0;
}
