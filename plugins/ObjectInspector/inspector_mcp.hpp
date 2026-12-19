#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace object_inspector::mcp {

using json = nlohmann::json;

constexpr const char* kProtocolVersion = "2025-06-18";

inline std::string DumpJson(const json& v) {
    return v.dump(-1, ' ', false, json::error_handler_t::replace);
}

inline json Envelope(const json& id, json result) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

inline json Failure(const json& id, int code, std::string message) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", std::move(message)}}}};
}

inline json ToolResult(std::string text, bool isError) {
    json content = json::array();
    content.push_back({{"type", "text"}, {"text", std::move(text)}});
    json res = {{"content", std::move(content)}};
    if (isError) res["isError"] = true;
    return res;
}

inline json ObjSchema(json props, json required = json::array()) {
    json s = {{"type", "object"}, {"properties", std::move(props)}, {"additionalProperties", false}};
    if (!required.empty()) s["required"] = std::move(required);
    return s;
}

inline json Vec3Schema() {
    return {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3}};
}

inline json ToolList(bool hooksAvailable = false) {
    json tools = json::array();

    tools.push_back({
        {"name", "inspector_status"},
        {"description", "Read Object Inspector state: runtime readiness, MCP allowWrite flag, edit backup count, camera/player position, active 3D gizmo target, open UI inspector tabs, latest 3D/UI pick candidates, and hook monitor availability."},
        {"inputSchema", ObjSchema(json::object())}
    });

    tools.push_back({
        {"name", "inspector_hierarchy"},
        {"description", "List loaded Unity scenes (including DontDestroyOnLoad at sceneIndex=-1) and GameObject hierarchy nodes. Pass revealObjId to auto-expand ancestors and jump to an object's scene."},
        {"inputSchema", ObjSchema({
            {"sceneIndex", {{"type", "integer"}, {"description", "Scene index (0..N) or -1 for DontDestroyOnLoad."}}},
            {"filter", {{"type", "string"}, {"description", "Case-insensitive GameObject name substring filter."}}},
            {"activeOnly", {{"type", "boolean"}}},
            {"revealObjId", {{"type", "integer"}, {"minimum", 1}}},
            {"limit", {{"type", "integer"}, {"minimum", 1}, {"maximum", 600}}}
        })}
    });

    tools.push_back({
        {"name", "inspector_search"},
        {"description", "Search live UnityEngine.Object instances via Resources.FindObjectsOfTypeAll (paginated, 50/page). When canContinueScan=true and hasNextPage=false, call again with the same page to continue scanning."},
        {"inputSchema", ObjSchema({
            {"type", {{"type", "string"}, {"description", "Full UnityEngine.Object subclass name, default UnityEngine.GameObject."}}},
            {"query", {{"type", "string"}, {"description", "Case-insensitive substring filter on object name or class."}}},
            {"activeOnly", {{"type", "boolean"}}},
            {"page", {{"type", "integer"}, {"minimum", 0}}},
            {"forceFresh", {{"type", "boolean"}, {"description", "Start a new scan from index 0 instead of resuming the cached scan."}}}
        })}
    });

    tools.push_back({
        {"name", "inspector_types"},
        {"description", "Browse loaded IL2CPP assemblies and classes by substring filter. When canContinueScan=true and hasNextPage=false, call again with the same page to continue scanning."},
        {"inputSchema", ObjSchema({
            {"assembly", {{"type", "string"}}},
            {"query", {{"type", "string"}}},
            {"page", {{"type", "integer"}, {"minimum", 0}}}
        })}
    });

    tools.push_back({
        {"name", "inspector_inspect"},
        {"description", "Inspect a live object (by objId or quick='camera'|'player'|'eventsystem') or static IL2CPP class (by staticClass full name). Returns Transform, Components, Children, Fields/Properties (with enum metadata), Constructors/Methods/Indexers (with real param names & optional defaults), and paginated Array/List/IDictionary/IEnumerable elements. When arrayCanContinue=true, call again with the same arrayPage and continuePage=true to continue enumerating without restarting."},
        {"inputSchema", ObjSchema({
            {"objId", {{"type", "integer"}, {"minimum", 1}}},
            {"quick", {{"type", "string"}, {"enum", json::array({"camera", "player", "eventsystem"})}}},
            {"staticClass", {{"type", "string"}, {"description", "Full IL2CPP class name for static inspection, e.g. UnityEngine.Time."}}},
            {"evalProperties", {{"type", "boolean"}, {"description", "Evaluate safe property getters (default false for read-only safety)."}}},
            {"includeInherited", {{"type", "boolean"}}},
            {"includeStatic", {{"type", "boolean"}}},
            {"includeNonPublic", {{"type", "boolean"}}},
            {"includeSpecialMethods", {{"type", "boolean"}}},
            {"memberFilter", {{"type", "string"}}},
            {"methodFilter", {{"type", "string"}}},
            {"arrayPage", {{"type", "integer"}, {"minimum", 0}}},
            {"continuePage", {{"type", "boolean"}, {"description", "Resume enumerating the current arrayPage when arrayCanContinue=true."}}},
            {"forceEvalMembers", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "Property names to force-evaluate even if skipped/blacklisted (e.g. ['mesh','material'] or ['*']). Requires 'Allow MCP Write/Invoke'."}}},
            {"openTab", {{"type", "boolean"}, {"description", "Also open and focus this object in the in-game UI."}}}
        })}
    });

    tools.push_back({
        {"name", "inspector_set_active"},
        {"description", "Toggle GameObject.SetActive(active) or Behaviour/Renderer/Collider.enabled on objId."},
        {"inputSchema", ObjSchema({
            {"objId", {{"type", "integer"}, {"minimum", 1}}},
            {"active", {{"type", "boolean"}}}
        }, json::array({"objId", "active"}))}
    });

    tools.push_back({
        {"name", "inspector_set_transform"},
        {"description", "Write world position, euler rotation (degrees), and/or localScale on a GameObject/Component, restore its pre-edit Transform, or bind it to the 3D gizmo."},
        {"inputSchema", ObjSchema({
            {"objId", {{"type", "integer"}, {"minimum", 1}}},
            {"position", Vec3Schema()},
            {"euler", Vec3Schema()},
            {"scale", Vec3Schema()},
            {"restore", {{"type", "boolean"}}},
            {"bindGizmo", {{"type", "boolean"}}}
        }, json::array({"objId"}))}
    });

    tools.push_back({
        {"name", "inspector_set_member"},
        {"description", "Write or restore a field/property on an object (objId) or static class (staticClass), write an Array/IList element by index ('[<index>]'), write an IDictionary entry by explicit key ('key:<key>' or keyObjId), or pass restoreAll=true to restore all backed-up edits on the target (or globally when objId/staticClass are omitted). Text-only 'key:<key>' lookup enumerates all entries and rejects ambiguous matches; pass keyObjId from inspector_inspect for exact key identity. For Array/IList '[<index>]' writes, optional optimistic guards (expectedObjId, expectedNull, expectedValue, expectedCount) verify the live slot before writing; expectedObjId, expectedNull=true, and expectedValue are mutually exclusive. Requires 'Allow MCP Write/Invoke' to be enabled in the UI."},
        {"inputSchema", ObjSchema({
            {"objId", {{"type", "integer"}, {"minimum", 1}}},
            {"staticClass", {{"type", "string"}}},
            {"memberName", {{"type", "string"}, {"description", "Field/property name, member id ('F:...'/'P:...'), '[<index>]' for Array/IList only, or 'key:<key>' for IDictionary."}}},
            {"keyObjId", {{"type", "integer"}, {"minimum", 1}, {"description", "Exact live object ID of an IDictionary key from inspector_inspect (avoids text ambiguity, e.g. string '#12' vs object #12 or float formatting)."}}},
            {"value", {{"type", "string"}}},
            {"expectedObjId", {{"type", "integer"}, {"minimum", 1}, {"description", "Array/IList '[<index>]' write guard: require the current slot object (ref, boxed value, or string valueObjId) to match this objId before writing. Mutually exclusive with expectedNull=true and expectedValue."}}},
            {"expectedNull", {{"type", "boolean"}, {"description", "Array/IList '[<index>]' write guard: when true, require the current slot to be null before writing. Mutually exclusive with expectedObjId and expectedValue."}}},
            {"expectedValue", {{"type", "string"}, {"description", "Array/IList '[<index>]' write guard: require the current slot value (exact UTF-16 match for strings, formatted value for primitives/structs) to match before writing. Mutually exclusive with expectedObjId and expectedNull=true."}}},
            {"expectedCount", {{"type", "integer"}, {"minimum", 0}, {"description", "Array/IList '[<index>]' write guard: require the live collection length/Count to equal this non-negative integer before writing."}}},
            {"restore", {{"type", "boolean"}}},
            {"restoreAll", {{"type", "boolean"}, {"description", "Restore all backed-up member edits on objId/staticClass, or all member and Transform edits globally when neither is given."}}}
        })}
    });

    tools.push_back({
        {"name", "inspector_invoke"},
        {"description", "Invoke a method, indexer, constructor ('.ctor' or 'new'), or open generic method (with genericArgs) on objId or staticClass with 0..10 string-encoded arguments (supports System.Type by name, Enum by name, '#<objId>' for refs and boxed custom structs, optional defaults when omitted/empty, and ref/out write-back)."},
        {"inputSchema", ObjSchema({
            {"objId", {{"type", "integer"}, {"minimum", 1}}},
            {"staticClass", {{"type", "string"}}},
            {"methodName", {{"type", "string"}}},
            {"args", {{"type", "array"}, {"items", {{"type", "string"}}}, {"maxItems", 10}}},
            {"paramTypes", {{"type", "array"}, {"items", {{"type", "string"}}}, {"maxItems", 10}}},
            {"genericArgs", {{"type", "array"}, {"items", {{"type", "string"}}}, {"maxItems", 6}, {"description", "Concrete type names for open generic methods, e.g. ['UnityEngine.Camera']."}}}
        }, json::array({"methodName"}))}
    });

    tools.push_back({
        {"name", "inspector_pick"},
        {"description", "Run 3D model raycast picking (all visible Renderers + optional Colliders, with optional junk/particle/trigger filtering) or UGUI picking at screen pixel coordinates (or allVisible=true to list all visible UI controls on screen with optional filter/limit)."},
        {"inputSchema", ObjSchema({
            {"mode", {{"type", "string"}, {"enum", json::array({"3d", "ui"})}}},
            {"x", {{"type", "number"}}},
            {"y", {{"type", "number"}}},
            {"includeColliders", {{"type", "boolean"}}},
            {"filterJunk", {{"type", "boolean"}, {"description", "In 3D mode, skip ParticleSystem/Trail/Line/VFX renderers and trigger colliders (default true)."}}},
            {"allVisible", {{"type", "boolean"}, {"description", "In UI mode, list all visible on-screen UGUI graphics instead of hit-testing (x, y)."}}},
            {"filter", {{"type", "string"}, {"description", "Optional case-insensitive substring filter on hit name or type detail."}}},
            {"limit", {{"type", "integer"}, {"minimum", 1}, {"maximum", 256}, {"description", "Maximum hit candidates to return (default 32, or 64 for allVisible UI mode)."}}},
            {"openTopHit", {{"type", "boolean"}}}
        })}
    });

    (void)hooksAvailable;
    return tools;
}

inline bool IsHookTool(std::string_view name) {
    return name == "inspector_hooks_list" || name == "inspector_hooks_watch" ||
           name == "inspector_hooks_remove" || name == "inspector_hooks_configure";
}

inline bool KnownTool(std::string_view name, bool hooksAvailable = false) {
    if (name == "inspector_status" || name == "inspector_hierarchy" ||
        name == "inspector_search" || name == "inspector_types" ||
        name == "inspector_inspect" || name == "inspector_set_active" ||
        name == "inspector_set_transform" || name == "inspector_set_member" ||
        name == "inspector_invoke" || name == "inspector_pick") {
        return true;
    }
    return hooksAvailable && IsHookTool(name);
}

struct ToolOutcome {
    json payload;
    bool isError{};
};

using ToolExecutor = std::function<ToolOutcome(std::string_view toolName, const json& arguments)>;

// Handle one JSON-RPC 2.0 MCP request body. Returns empty string for notifications (HTTP 202).
inline std::string HandleRequest(std::string_view body, const ToolExecutor& execute, bool hooksAvailable = false) {
    json req = json::parse(body.begin(), body.end(), nullptr, false);
    if (req.is_discarded()) return DumpJson(Failure(json(nullptr), -32700, "invalid JSON"));
    if (!req.is_object()) return DumpJson(Failure(json(nullptr), -32600, "invalid request"));

    const bool hasId = req.contains("id");
    const json id = hasId ? req["id"] : json(nullptr);
    if (!req.contains("jsonrpc") || req["jsonrpc"] != "2.0" ||
        (hasId && !id.is_string() && !id.is_number_integer()) ||
        !req.contains("method") || !req["method"].is_string()) {
        return DumpJson(Failure(json(nullptr), -32600, "invalid request"));
    }
    if (req.contains("params") && !req["params"].is_object()) {
        return hasId ? DumpJson(Failure(id, -32602, "params must be an object")) : std::string{};
    }

    const std::string method = req["method"].get<std::string>();
    if (!hasId) return {}; // JSON-RPC notification -> HTTP 202

    if (method == "initialize") {
        const json params = req.value("params", json::object());
        std::string ver = (params.is_object() && params.contains("protocolVersion") && params["protocolVersion"].is_string())
            ? params["protocolVersion"].get<std::string>()
            : std::string{};
        if (ver != "2024-11-05" && ver != "2025-03-26" && ver != "2025-06-18") ver = kProtocolVersion;
        return DumpJson(Envelope(id, {
            {"protocolVersion", ver},
            {"capabilities", {{"tools", {{"listChanged", false}}}}},
            {"serverInfo", {{"name", "cabbird.object-inspector"}, {"version", "1.0.0"}}},
            {"instructions",
             "Inspect Unity 2022.3 IL2CPP scenes, objects, fields, properties, methods, 3D model picking, and Transform gizmo state. "
             "Call inspector_status first to see open tabs, picked hits, and the current gizmo target, or use inspector_hierarchy / inspector_search / inspector_types to find objId handles."}
        }));
    }
    if (method == "ping") return DumpJson(Envelope(id, json::object()));
    if (method == "tools/list") return DumpJson(Envelope(id, {{"tools", ToolList(hooksAvailable)}}));
    if (method == "tools/call") {
        const json params = req.value("params", json::object());
        if (!params.is_object() || !params.contains("name") || !params["name"].is_string()) {
            return DumpJson(Failure(id, -32602, "tools/call requires a tool name"));
        }
        const std::string name = params["name"].get<std::string>();
        if (!KnownTool(name, hooksAvailable)) {
            if (!hooksAvailable && IsHookTool(name)) {
                return DumpJson(Envelope(id, ToolResult(
                    DumpJson({{"error", "Unity method-hook service is unavailable in this session"}, {"available", false}}),
                    true)));
            }
            return DumpJson(Failure(id, -32602, "unknown tool: " + name));
        }
        const json arguments = params.value("arguments", json::object());
        if (!arguments.is_object()) {
            return DumpJson(Failure(id, -32602, "arguments must be an object"));
        }
        const auto outcome = execute(name, arguments);
        const std::string text = outcome.payload.is_string()
            ? outcome.payload.get<std::string>()
            : DumpJson(outcome.payload);
        return DumpJson(Envelope(id, ToolResult(text, outcome.isError)));
    }
    return DumpJson(Failure(id, -32601, "method not found"));
}

// Build a ready-to-paste mcpServers JSON snippet from cabbird.web's application_url ("http://127.0.0.1:PORT/app/.../#token=...").
inline std::string BuildClientConfigJson(std::string_view applicationUrl) {
    if (applicationUrl.empty()) return {};
    std::string_view base = applicationUrl;
    std::string_view token;
    const size_t hashPos = applicationUrl.find('#');
    if (hashPos != std::string_view::npos) {
        base = applicationUrl.substr(0, hashPos);
        const std::string_view frag = applicationUrl.substr(hashPos + 1);
        const size_t tPos = frag.find("token=");
        if (tPos != std::string_view::npos) {
            token = frag.substr(tPos + 6);
            const size_t amp = token.find('&');
            if (amp != std::string_view::npos) token = token.substr(0, amp);
        }
    }
    while (!base.empty() && base.back() == '/') base.remove_suffix(1);
    const std::string endpoint = std::string(base) + "/api/mcp";
    json headers = json::object();
    if (!token.empty()) headers["X-Cabbird-Token"] = std::string(token);
    json cfg = {
        {"mcpServers", {
            {"cabbird-object-inspector", {
                {"type", "http"},
                {"url", endpoint},
                {"headers", std::move(headers)}
            }}
        }}
    };
    return cfg.dump(2);
}

} // namespace object_inspector::mcp
