#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fyre::bridge {

inline constexpr std::string_view kDialectName = "lvgl";
inline constexpr std::string_view kVmlMediaType = "text/lvgl+vml";
inline constexpr std::string_view kLegacyVmlMediaType = "application/lvgl+vml";
inline constexpr std::string_view kVssMediaType = "text/lvgl+vss";
inline constexpr std::string_view kSharedVssMediaType = "text/vss";
inline constexpr std::string_view kVmlDoctype = "lvgl+vml";

using TabId = uint64_t;
using NodeId = uint64_t;

inline constexpr NodeId kInvalidNodeId = 0;
inline constexpr uint32_t kWireMagic = 0x46595201u;
inline constexpr uint32_t kMaxWireTreeNodes = 500000u;
inline constexpr uint32_t kMaxWireListItems = 500000u;
inline constexpr uint32_t kMaxWireStringBytes = 32u * 1024u * 1024u;

enum class Status : int32_t {
    Ok = 0,
    InvalidArgument = 1,
    NoSuchTab = 2,
    OutOfMemory = 3,
    ParseFailed = 4,
    NavigationFailed = 5,
    Shutdown = 6,
    Internal = 7,
};

enum class WireKind : uint32_t {
    SubtreeNode = 1,
    RenderCommit = 2,
    InputEvent = 3,
    NavigationEvent = 4,
    ClientProfile = 5,
    DialectManifest = 6,
};

struct KeyValue {
    std::string key;
    std::string value;

    bool operator==(const KeyValue&) const = default;
};

enum class NodeKind : uint8_t {
    Document = 0,
    Element = 1,
    Text = 2,
    Comment = 3,
    DocumentType = 4,
    DocumentFragment = 5,
    Template = 6,
};

namespace InteractionBits {
inline constexpr uint32_t kNone = 0u;
inline constexpr uint32_t kHover = 1u << 0u;
inline constexpr uint32_t kActive = 1u << 1u;
inline constexpr uint32_t kFocus = 1u << 2u;
inline constexpr uint32_t kFocusVisible = 1u << 3u;
inline constexpr uint32_t kDisabled = 1u << 4u;
inline constexpr uint32_t kChecked = 1u << 5u;
} // namespace InteractionBits

enum class ScrollAnchor : uint8_t {
    Top = 0,
    Center = 1,
    Bottom = 2,
    Leading = 3,
    Trailing = 4,
    Nearest = 5,
};

enum class ControlStateSchema : uint8_t {
    None = 0,
    Text = 1,
    Checked = 2,
    Selection = 3,
    Numeric = 4,
    Date = 5,
    MultiDate = 6,
    Color = 7,
};

struct ControlState {
    ControlStateSchema schema = ControlStateSchema::None;
    std::string textValue;
    std::optional<int32_t> selectionStart;
    std::optional<int32_t> selectionEnd;
    bool checkedValue = false;
    std::vector<std::string> listValues;
    double numericValue = 0.0;
    std::optional<double> numericMin;
    std::optional<double> numericMax;
    std::optional<double> numericStep;

    static ControlState none() { return {}; }

    static ControlState text(
        std::string value,
        std::optional<int32_t> selStart = std::nullopt,
        std::optional<int32_t> selEnd = std::nullopt) {
        ControlState s;
        s.schema = ControlStateSchema::Text;
        s.textValue = std::move(value);
        s.selectionStart = selStart;
        s.selectionEnd = selEnd;
        return s;
    }

    static ControlState checked(bool v) {
        ControlState s;
        s.schema = ControlStateSchema::Checked;
        s.checkedValue = v;
        return s;
    }

    static ControlState selection(std::vector<std::string> values) {
        ControlState s;
        s.schema = ControlStateSchema::Selection;
        s.listValues = std::move(values);
        return s;
    }

    static ControlState numeric(
        double v,
        std::optional<double> minVal = std::nullopt,
        std::optional<double> maxVal = std::nullopt,
        std::optional<double> stepVal = std::nullopt) {
        ControlState s;
        s.schema = ControlStateSchema::Numeric;
        s.numericValue = v;
        s.numericMin = minVal;
        s.numericMax = maxVal;
        s.numericStep = stepVal;
        return s;
    }

    static ControlState date(std::string iso8601) {
        ControlState s;
        s.schema = ControlStateSchema::Date;
        s.textValue = std::move(iso8601);
        return s;
    }

    static ControlState multiDate(std::vector<std::string> iso8601Values) {
        ControlState s;
        s.schema = ControlStateSchema::MultiDate;
        s.listValues = std::move(iso8601Values);
        return s;
    }

    static ControlState color(std::string cssValue) {
        ControlState s;
        s.schema = ControlStateSchema::Color;
        s.textValue = std::move(cssValue);
        return s;
    }

    bool operator==(const ControlState&) const = default;
};

struct SubtreeNode {
    NodeId id = kInvalidNodeId;
    NodeKind kind = NodeKind::Element;
    std::string tagName;
    std::string textValue;
    std::vector<KeyValue> attributes;
    ControlState controlState;
    uint32_t interactionStates = InteractionBits::kNone;
    std::optional<std::vector<std::string>> resolvedStyleStatements;
    std::vector<SubtreeNode> children;

    SubtreeNode() = default;
    ~SubtreeNode();
    SubtreeNode(const SubtreeNode& other);
    SubtreeNode& operator=(const SubtreeNode& other);
    SubtreeNode(SubtreeNode&& other) noexcept = default;
    SubtreeNode& operator=(SubtreeNode&& other) noexcept;

    [[nodiscard]] std::optional<std::string_view> attribute(std::string_view name) const;
    void setAttribute(std::string name, std::string value);
    [[nodiscard]] const SubtreeNode* findById(NodeId targetId) const;
    [[nodiscard]] SubtreeNode* findById(NodeId targetId);
    [[nodiscard]] bool hasDuplicateOrInvalidIds() const;
    [[nodiscard]] size_t nodeCount() const;
    [[nodiscard]] size_t maxDepth() const;
    [[nodiscard]] SubtreeNode cloneIterative() const;
};

struct RenderOp {
    enum class Tag : uint8_t {
        ResetDocument = 0,
        InsertSubtree = 1,
        RemoveNode = 2,
        SetAttribute = 3,
        RemoveAttribute = 4,
        SetText = 5,
        SetControlState = 6,
        SetFocus = 7,
        SetInteractionStates = 8,
        ScrollTo = 9,
        ScrollIntoView = 10,
        SetResolvedStyles = 11,
        SetInternedStyles = 12,
    };

    Tag tag = Tag::ResetDocument;
    NodeId nodeId = kInvalidNodeId;
    NodeId parentId = kInvalidNodeId;
    std::optional<NodeId> optionalNodeId;
    std::string name;
    std::string value;
    SubtreeNode subtree;
    ControlState controlState;
    uint32_t interactionStates = InteractionBits::kNone;
    double scrollX = 0.0;
    double scrollY = 0.0;
    ScrollAnchor scrollAnchor = ScrollAnchor::Nearest;
    bool animated = false;
    std::optional<std::vector<std::string>> styleStatements;
    std::vector<uint32_t> styleIndices;

    static RenderOp resetDocument(SubtreeNode root) {
        RenderOp op;
        op.tag = Tag::ResetDocument;
        op.subtree = std::move(root);
        return op;
    }

    static RenderOp insertSubtree(NodeId parent, std::optional<NodeId> prevSib, SubtreeNode node) {
        RenderOp op;
        op.tag = Tag::InsertSubtree;
        op.parentId = parent;
        op.optionalNodeId = prevSib;
        op.subtree = std::move(node);
        return op;
    }

    static RenderOp removeNode(NodeId id) {
        RenderOp op;
        op.tag = Tag::RemoveNode;
        op.nodeId = id;
        return op;
    }

    static RenderOp setAttribute(NodeId id, std::string attrName, std::string attrVal) {
        RenderOp op;
        op.tag = Tag::SetAttribute;
        op.nodeId = id;
        op.name = std::move(attrName);
        op.value = std::move(attrVal);
        return op;
    }

    static RenderOp removeAttribute(NodeId id, std::string attrName) {
        RenderOp op;
        op.tag = Tag::RemoveAttribute;
        op.nodeId = id;
        op.name = std::move(attrName);
        return op;
    }

    static RenderOp setText(NodeId id, std::string text) {
        RenderOp op;
        op.tag = Tag::SetText;
        op.nodeId = id;
        op.value = std::move(text);
        return op;
    }

    static RenderOp setControlState(NodeId id, ControlState state) {
        RenderOp op;
        op.tag = Tag::SetControlState;
        op.nodeId = id;
        op.controlState = std::move(state);
        return op;
    }

    static RenderOp setFocus(std::optional<NodeId> id) {
        RenderOp op;
        op.tag = Tag::SetFocus;
        op.optionalNodeId = id;
        return op;
    }

    static RenderOp setInteractionStates(NodeId id, uint32_t states) {
        RenderOp op;
        op.tag = Tag::SetInteractionStates;
        op.nodeId = id;
        op.interactionStates = states;
        return op;
    }

    static RenderOp scrollTo(NodeId id, double x, double y, bool anim) {
        RenderOp op;
        op.tag = Tag::ScrollTo;
        op.nodeId = id;
        op.scrollX = x;
        op.scrollY = y;
        op.animated = anim;
        return op;
    }

    static RenderOp scrollIntoView(NodeId id, ScrollAnchor anchor, bool anim) {
        RenderOp op;
        op.tag = Tag::ScrollIntoView;
        op.nodeId = id;
        op.scrollAnchor = anchor;
        op.animated = anim;
        return op;
    }

    static RenderOp setResolvedStyles(NodeId id, std::optional<std::vector<std::string>> stmts) {
        RenderOp op;
        op.tag = Tag::SetResolvedStyles;
        op.nodeId = id;
        op.styleStatements = std::move(stmts);
        return op;
    }

    static RenderOp setInternedStyles(NodeId id, std::vector<uint32_t> indices) {
        RenderOp op;
        op.tag = Tag::SetInternedStyles;
        op.nodeId = id;
        op.styleIndices = std::move(indices);
        return op;
    }
};

struct RenderCommit {
    TabId tabId = 0;
    uint64_t sequence = 0;
    uint64_t timestampNs = 0;
    std::vector<std::string> styleTable;
    std::vector<RenderOp> ops;
};

enum class ImePhase : uint8_t {
    Start = 0,
    Update = 1,
    End = 2,
};

struct InputEvent {
    enum class Tag : uint8_t {
        Activate = 0,
        EditControl = 1,
        Key = 2,
        Ime = 3,
        Focus = 4,
        Hover = 5,
        CustomEvent = 6,
        AttributeMutation = 7,
    };

    Tag tag = Tag::Activate;
    NodeId nodeId = kInvalidNodeId;
    std::optional<NodeId> optionalNodeId;
    ControlState controlState;
    std::string key;
    std::string code;
    bool flag = false; // isDown (Key) or isHovering (Hover)
    uint32_t modifiers = 0;
    ImePhase imePhase = ImePhase::Update;
    std::string name; // text (Ime), event name (CustomEvent), attr name (AttributeMutation)
    std::optional<std::string> value;
    std::string eventName;
    std::optional<std::string> detailJson;

    static InputEvent activate(NodeId id) {
        InputEvent e;
        e.tag = Tag::Activate;
        e.nodeId = id;
        return e;
    }

    static InputEvent editControl(NodeId id, ControlState state) {
        InputEvent e;
        e.tag = Tag::EditControl;
        e.nodeId = id;
        e.controlState = std::move(state);
        return e;
    }

    static InputEvent keyEvent(
        std::optional<NodeId> id,
        std::string keyStr,
        std::string codeStr,
        bool isDown,
        uint32_t mods = 0) {
        InputEvent e;
        e.tag = Tag::Key;
        e.optionalNodeId = id;
        e.key = std::move(keyStr);
        e.code = std::move(codeStr);
        e.flag = isDown;
        e.modifiers = mods;
        return e;
    }

    static InputEvent ime(NodeId id, ImePhase phase, std::string text) {
        InputEvent e;
        e.tag = Tag::Ime;
        e.nodeId = id;
        e.imePhase = phase;
        e.name = std::move(text);
        return e;
    }

    static InputEvent focus(std::optional<NodeId> id) {
        InputEvent e;
        e.tag = Tag::Focus;
        e.optionalNodeId = id;
        return e;
    }

    static InputEvent hover(NodeId id, bool isHovering) {
        InputEvent e;
        e.tag = Tag::Hover;
        e.nodeId = id;
        e.flag = isHovering;
        return e;
    }

    static InputEvent customEvent(
        NodeId id,
        std::string evName,
        std::optional<std::string> detail = std::nullopt) {
        InputEvent e;
        e.tag = Tag::CustomEvent;
        e.nodeId = id;
        e.name = std::move(evName);
        e.detailJson = std::move(detail);
        return e;
    }

    static InputEvent attributeMutation(
        NodeId id,
        std::string attrName,
        std::optional<std::string> attrVal,
        std::string evName,
        std::optional<std::string> detail = std::nullopt) {
        InputEvent e;
        e.tag = Tag::AttributeMutation;
        e.nodeId = id;
        e.name = std::move(attrName);
        e.value = std::move(attrVal);
        e.eventName = std::move(evName);
        e.detailJson = std::move(detail);
        return e;
    }

    bool operator==(const InputEvent&) const = default;
};

enum class NavigationKind : uint8_t {
    Committed = 0,
    SameDocumentPush = 1,
    SameDocumentReplace = 2,
    SameDocumentTraverse = 3,
};

enum class PresentationHint : uint8_t {
    None = 0,
    Push = 1,
    Replace = 2,
    Sheet = 3,
    FullScreenCover = 4,
    PopToRoot = 5,
};

struct NavigationEvent {
    TabId tabId = 0;
    NavigationKind kind = NavigationKind::Committed;
    std::string url;
    std::optional<std::string> title;
    int32_t entryIndex = 0;
    std::string entryKey;
    PresentationHint presentationHint = PresentationHint::None;

    bool operator==(const NavigationEvent&) const = default;
};

struct NavigationFailure {
    TabId tabId = 0;
    std::string url;
    std::string message;
    std::optional<int32_t> statusCode;
    bool isOffline = false;

    bool operator==(const NavigationFailure&) const = default;
};

enum class ConnectionStateKind : uint8_t {
    Launch = 0,
    Connecting = 1,
    Connected = 2,
    Disconnected = 3,
    Error = 4,
};

struct ConnectionState {
    ConnectionStateKind kind = ConnectionStateKind::Launch;
    std::optional<std::string> reason;
    NavigationFailure failure;

    static ConnectionState launch() { return {ConnectionStateKind::Launch, std::nullopt, {}}; }
    static ConnectionState connecting() { return {ConnectionStateKind::Connecting, std::nullopt, {}}; }
    static ConnectionState connected() { return {ConnectionStateKind::Connected, std::nullopt, {}}; }
    static ConnectionState disconnected(std::optional<std::string> r = std::nullopt) {
        return {ConnectionStateKind::Disconnected, std::move(r), {}};
    }
    static ConnectionState error(NavigationFailure f) {
        return {ConnectionStateKind::Error, std::nullopt, std::move(f)};
    }

    bool operator==(const ConnectionState&) const = default;
};

enum class DialogKind : uint8_t {
    Alert = 0,
    Confirm = 1,
    Prompt = 2,
};

struct DialogRequest {
    uint64_t id = 0;
    TabId tabId = 0;
    DialogKind kind = DialogKind::Alert;
    std::string message;
    std::string defaultText;

    bool operator==(const DialogRequest&) const = default;
};

struct DialogResponse {
    bool accepted = false;
    std::optional<std::string> text;

    bool operator==(const DialogResponse&) const = default;
};

enum class ConsoleLevel : uint8_t {
    Debug = 0,
    Log = 1,
    Info = 2,
    Warning = 3,
    Error = 4,
};

struct ConsoleMessage {
    ConsoleLevel level = ConsoleLevel::Log;
    std::string message;

    bool operator==(const ConsoleMessage&) const = default;
};

enum class FontStyle : uint8_t {
    Normal = 0,
    Italic = 1,
    Oblique = 2,
};

enum class FontDisplay : uint8_t {
    Auto = 0,
    Block = 1,
    Swap = 2,
    Fallback = 3,
    Optional = 4,
};

struct FontFacePayload {
    std::string family;
    std::optional<std::string> sourceUrl;
    uint16_t weight = 400;
    FontStyle style = FontStyle::Normal;
    FontDisplay display = FontDisplay::Swap;
    std::optional<std::string> data;
    std::optional<std::string> fileExtension;

    bool operator==(const FontFacePayload&) const = default;
};

struct ElementDefinitionSpec {
    std::string tagName;
    std::vector<std::string> observedAttributes;
    bool formAssociated = false;
    ControlStateSchema controlStateSchema = ControlStateSchema::None;
    std::string defaultAriaRole;
    std::vector<std::string> templateSlots;
    bool contextSpecificModifiers = false;
    std::vector<std::string> jsProperties;
    std::vector<std::string> jsMethods;
    std::vector<std::string> dispatchedEvents;

    bool operator==(const ElementDefinitionSpec&) const = default;
};

struct DialectManifest {
    std::string dialect = std::string(kDialectName);
    std::string contentType = std::string(kVmlMediaType);
    std::string vssMediaType = std::string(kVssMediaType);
    std::vector<ElementDefinitionSpec> elements;
    std::vector<std::string> modifiers;
    std::vector<std::string> nativeFunctions;
    std::vector<std::string> capabilityIds;

    bool operator==(const DialectManifest&) const = default;
};

struct DialectCapabilities {
    std::string dialect = std::string(kDialectName);
    std::vector<std::string> supportedElements;
    std::vector<std::string> supportedModifiers;
    bool hasSignatureProbe = true;

    bool operator==(const DialectCapabilities&) const = default;
};

struct DevToolsOptions {
    bool enabled = true;
    std::string host = "127.0.0.1";
    uint16_t port = 9222;
    bool enableMcp = true;
    uint16_t mcpPort = 0;

    bool operator==(const DevToolsOptions&) const = default;
};

struct DevToolsInfo {
    bool active = false;
    std::string inspectorUrl;
    std::string frontendUrl;
    std::string mcpUrl;
    uint16_t port = 0;

    bool operator==(const DevToolsInfo&) const = default;
};

struct CssEnv {
    double safeAreaTop = 0.0;
    double safeAreaBottom = 0.0;
    double safeAreaLeading = 0.0;
    double safeAreaTrailing = 0.0;
    double keyboardInsetBottom = 0.0;
    double preferredTextScale = 1.0;

    bool operator==(const CssEnv&) const = default;
};

enum class ColorScheme : uint8_t {
    Light = 0,
    Dark = 1,
    System = 2,
};

struct UserPreferences {
    ColorScheme colorScheme = ColorScheme::Dark;
    bool reducedMotion = false;
    bool highContrast = false;

    bool operator==(const UserPreferences&) const = default;
};

struct ReachabilityState {
    bool isConnected = true;
    bool isExpensive = false;
    bool isConstrained = false;
    std::string interfaceKind = "ethernet";

    bool operator==(const ReachabilityState&) const = default;
};

enum class LifecycleTemplateKind : uint8_t {
    Launch = 0,
    Connecting = 1,
    Disconnected = 2,
    Error = 3,
};

enum class LifecyclePresentation : uint8_t {
    Automatic = 0,
    Overlay = 1,
    Replace = 2,
};

struct StylesheetLink {
    std::string href;
    std::optional<std::string> mediaType;
    std::optional<std::string> mediaQuery;
};

struct InlineStyleBlock {
    std::optional<std::string> mediaType;
    std::string body;
};

struct LifecycleTemplate {
    LifecycleTemplateKind kind = LifecycleTemplateKind::Launch;
    LifecyclePresentation presentation = LifecyclePresentation::Automatic;
    SubtreeNode root;
};

struct VmlEnvelopeResult {
    SubtreeNode root;
    std::optional<std::string> title;
    std::vector<StylesheetLink> stylesheetLinks;
    std::vector<InlineStyleBlock> inlineStyles;
    std::vector<FontFacePayload> fontFaces;
    std::vector<LifecycleTemplate> lifecycleTemplates;
};

struct VssDiagnostic {
    uint8_t severity = 0; // 0 = warning, 1 = error
    std::string message;
};

struct VssParsedStylesheet {
    uint32_t itemCount = 0;
    uint32_t totalRules = 0;
    std::vector<FontFacePayload> fontFaces;
    std::vector<VssDiagnostic> diagnostics;
};

struct VssInlineStyleStatement {
    bool isReset = false;
    std::string statement;
};

struct VssInlineStyle {
    std::vector<KeyValue> customProperties;
    std::vector<VssInlineStyleStatement> statements;
    std::vector<VssDiagnostic> diagnostics;
};

struct VssStylesheetSource {
    std::string url;
    std::optional<std::string> contentType;
    std::string body;
};

struct ClientProfile {
    std::string dialect = std::string(kDialectName);
    std::string mediaType = std::string(kVmlMediaType);
    std::vector<KeyValue> params;

    [[nodiscard]] std::optional<std::string_view> param(std::string_view key) const;
    void setParam(std::string key, std::string value);

    bool operator==(const ClientProfile&) const = default;
};

struct VssResolveRequest {
    SubtreeNode root;
    std::vector<VssStylesheetSource> stylesheets;
    std::vector<std::pair<std::string, VssStylesheetSource>> registry;
    std::vector<InlineStyleBlock> inlineBlocks;
    double viewportWidth = 1024.0;
    double viewportHeight = 600.0;
    double scaleFactor = 1.0;
    ColorScheme colorScheme = ColorScheme::Dark;
    bool reducedMotion = false;
    bool highContrast = false;
    std::optional<ClientProfile> profile;
    DialectCapabilities capabilities;
};

struct VssResolveResult {
    std::vector<std::string> styleTable;
    std::unordered_map<NodeId, std::vector<uint32_t>> nodeStyleIndices;
    std::vector<FontFacePayload> fontFaces;
    std::vector<VssDiagnostic> diagnostics;
};

struct HostSummary {
    bool isStarted = false;
    bool isShutdown = false;
    bool isOffline = false;
    uint32_t openTabCount = 0;
    uint32_t recordedInputs = 0;
    uint32_t recordedNavs = 0;
    uint32_t recordedDialogs = 0;
    uint32_t recordedProfiles = 0;
    uint32_t recordedReachability = 0;
    uint32_t recordedPrefs = 0;
    uint32_t recordedMemory = 0;
    uint32_t capabilityCount = 0;
    uint64_t layoutUpdateCount = 0;
    uint64_t flushStorageCount = 0;
    uint64_t resyncRequestCount = 0;
};

struct TabHistory {
    int32_t currentIndex = -1;
    int32_t baseIndex = 0;
    std::vector<std::string> urls;
};

struct RecordedInput {
    TabId tabId = 0;
    InputEvent event;
};

[[nodiscard]] std::string craneMockVersion();

} // namespace fyre::bridge
