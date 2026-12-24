#include "cabbird/launcher/gamebanana.hpp"
#include "cabbird/launcher/mod_manager.hpp"
#include "cabbird/launcher/mod_usage_json.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace cabbird::launcher {
namespace {
using Json = nlohmann::json;
constexpr std::string_view kApi = "https://gamebanana.com/apiv11/";

std::string String(const Json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

std::string Lower(std::string value) {
    for (auto& ch : value) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return value;
}

void Replace(std::string& value, std::string_view from, std::string_view to) {
    for (std::size_t at = 0; (at = value.find(from, at)) != std::string::npos; at += to.size()) {
        value.replace(at, from.size(), to);
    }
}

std::string PlainText(std::string value) {
    value = std::regex_replace(value, std::regex("<(script|style)\\b[^>]*>[\\s\\S]*?</\\1>", std::regex::icase), "");
    value = std::regex_replace(value, std::regex("<(br\\s*/?|/p|/div|/li|/tr|/h[1-6])\\s*>", std::regex::icase), "\n");
    value = std::regex_replace(value, std::regex("</t[dh]\\s*>", std::regex::icase), "\t");
    value = std::regex_replace(value, std::regex("<[^>]*>"), "");
    for (const auto& [entity, decoded] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
            {"&nbsp;", " "}, {"&quot;", "\""}, {"&#39;", "'"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&amp;", "&"}}) {
        Replace(value, entity, decoded);
    }
    return value;
}

std::string Trim(std::string value) {
    const auto begin = value.find_first_not_of(" \r\n\t");
    if (begin == std::string::npos) return {};
    return value.substr(begin, value.find_last_not_of(" \r\n\t") - begin + 1);
}

Json ReadUsageRegistry(const std::filesystem::path& file) {
    if (file.empty()) return Json::object();
    try {
        std::error_code error;
        const auto size = std::filesystem::file_size(file, error);
        if (error || size == 0 || size > 16 * 1024 * 1024) return Json::object();
        std::ifstream input(file, std::ios::binary);
        auto registry = Json::parse(input, nullptr, false);
        if (!registry.is_object() || registry.value("schemaVersion", 0) != 1 ||
            registry.value("gameId", 0) != 26516 || !registry.contains("mods") ||
            !registry["mods"].is_object()) return Json::object();
        return std::move(registry["mods"]);
    } catch (...) { return Json::object(); }
}

const Json* UsageRecord(const Json& registry, const OnlineMod& mod, const Json& current) {
    const auto found = registry.find(std::to_string(mod.id));
    if (found == registry.end() || !found->is_object() || String(*found, "name") != mod.name) return nullptr;
    // Metadata belongs to a particular author revision. New/replaced attachments
    // must never inherit a previously inspected variant's controls.
    const auto modified = found->find("dateModified");
    const auto live_modified = current.find("_tsDateModified");
    if (modified != found->end() && live_modified != current.end() &&
        modified->is_number_integer() && live_modified->is_number_integer() &&
        *modified != *live_modified) return nullptr;
    const auto version = String(*found, "version");
    if (!version.empty() && !mod.version.empty() && version != mod.version) return nullptr;
    return &*found;
}

void AddHotkey(ModUsage& usage, std::string key, std::string description, const std::string& source) {
    key = Trim(std::move(key));
    description = Trim(std::move(description));
    if (key.empty() || key.size() > 120 || description.size() > 1500) return;
    if (std::ranges::any_of(usage.hotkeys, [&](const auto& existing) {
            return existing.key == key && existing.description == description && existing.source == source;
        })) return;
    usage.hotkeys.push_back({std::move(key), std::move(description), source});
    usage.hotkey_status = "author";
}

ModUsage AuthorUsage(const std::string& html, const std::string& source) {
    ModUsage usage;
    const auto lower = Lower(html);
    if (lower.find("reshade-launcher") != std::string::npos) {
        usage.engines.push_back("reshade-apmi");
        usage.engine_evidence = "ReShade-Launcher / built-in APMI";
    }
    if (lower.find("ssmt4") != std::string::npos || lower.find("ssmt-apmi") != std::string::npos) {
        usage.engines.push_back("ssmt-apmi");
        if (!usage.engine_evidence.empty()) usage.engine_evidence += "; ";
        usage.engine_evidence += "SSMT APMI";
    }
    if (lower.find("apmiv1") != std::string::npos || lower.find("apmi v1") != std::string::npos ||
        lower.find("apmi-v1") != std::string::npos) {
        usage.engines.push_back("apmiv1");
        if (!usage.engine_evidence.empty()) usage.engine_evidence += "; ";
        usage.engine_evidence += "APMI v1";
    }
    if (usage.engine_evidence.empty() && lower.find("azurlua") != std::string::npos) {
        usage.engine_evidence = "AzurLua";
    }
    if (usage.engine_evidence.empty() && lower.find("apmi") != std::string::npos) {
        usage.engine_evidence = "APMI (no specific engine profile stated)";
    }
    if (!usage.engine_evidence.empty()) {
        usage.engine_status = "author";
        usage.engine_evidence += " — " + source;
    }
    const auto plain = PlainText(html);
    const auto plain_lower = Lower(plain);
    if (plain_lower.find("no hotkeys required") != std::string::npos ||
        plain_lower.find("no hotkeys needed") != std::string::npos) usage.hotkey_status = "none";

    // These are author-document labels, not UI strings. Preserve the actual
    // stated controls and their wording instead of inventing a default binding.
    const std::regex labels(
        "(?:hotkeys?|keybinds?|toggle(?:[ \\t]+(?:key|panel))?|"
        "\xe5\xbf\xab\xe6\x8d\xb7\xe9\x94\xae|\xe5\x88\x87\xe6\x8d\xa2\xe9\x94\xae)"
        "[ \\t]*[:;\xef\xbc\x9a]+[ \\t]*([^\\r\\n]+)", std::regex::icase);
    const std::regex leading_key(
        R"(^\s*((?:(?:Ctrl|Control|Alt|Shift)\s*\+\s*)*(?:Numpad\s*[0-9]|Num\s*[0-9]|F(?:2[0-4]|1[0-9]|[1-9])|[A-Z0-9]|[\[\]/\\.,;]|→|←|↑|↓))(?=\s|$))",
        std::regex::icase);
    std::istringstream lines(plain);
    std::string line;
    while (std::getline(lines, line)) {
        line = Trim(std::move(line));
        if (line.empty()) continue;
        std::smatch match;
        if (std::regex_search(line, match, labels)) {
            const auto stated = Trim(match[1].str());
            std::smatch binding;
            if (std::regex_search(stated, binding, leading_key)) {
                AddHotkey(usage, binding[1].str(), line, source);
            }
        }
        // Common plain-text/table rows: "Numpad 2  Body size" or
        // "- F8 — toggle on/off". A letter on its own is not a control list.
        std::string row = line;
        if (row.starts_with("- ") || row.starts_with("* ")) row.erase(0, 2);
        if (std::regex_search(row, match, leading_key)) {
            const auto key = Trim(match[1].str());
            const auto suffix = Trim(row.substr(match[0].length()));
            const auto key_lower = Lower(key);
            if (!suffix.empty() && (key_lower.starts_with("numpad") || key_lower.starts_with("num ") ||
                    (key.size() > 1 && (key.front() == 'F' || key.front() == 'f')) ||
                    key.find('+') != std::string::npos)) AddHotkey(usage, key, suffix, source);
        }
        const std::regex press(
            R"(\bPress\s+((?:(?:Ctrl|Control|Alt|Shift)\s*\+\s*)*(?:Numpad\s*[0-9]|Num\s*[0-9]|F(?:2[0-4]|1[0-9]|[1-9])|[A-Z0-9]|[\[\]/\\.,;]))\s+(?:to\s+|for\s+))",
            std::regex::icase);
        if (std::regex_search(line, match, press)) AddHotkey(usage, match[1].str(), line, source);
    }
    return usage;
}

void FillAuthorEngine(ModUsage& usage, const ModUsage& author) {
    if (usage.engines.empty() && usage.engine_status == "unknown") {
        usage.engines = author.engines;
        usage.engine_status = author.engine_status;
        usage.engine_evidence = author.engine_evidence;
    }
}

ModUsage AggregateUsage(const std::vector<OnlineFile>& files, const ModUsage& author) {
    if (files.empty()) return author;
    ModUsage result;
    result.engines = files.front().usage.engines;
    bool all_inspected = true, all_none = true, all_verified = true, all_engines_known = true;
    for (const auto& file : files) {
        const auto& usage = file.usage;
        all_inspected = all_inspected && usage.files_inspected;
        all_none = all_none && usage.hotkey_status == "none";
        all_verified = all_verified && (usage.hotkey_status == "verified" || usage.hotkey_status == "none");
        all_engines_known = all_engines_known && !usage.engines.empty();
        std::erase_if(result.engines, [&usage](const auto& engine) {
            return std::ranges::find(usage.engines, engine) == usage.engines.end();
        });
        if ((!usage.engine_evidence.empty() && result.engine_evidence.find(usage.engine_evidence) == std::string::npos) ||
                usage.engines.empty()) {
            if (!result.engine_evidence.empty()) result.engine_evidence += "\n";
            result.engine_evidence += files.size() == 1 ? usage.engine_evidence : file.name + ": " + usage.engine_evidence;
        }
        if (usage.engine_status == "config" || result.engine_status == "unknown") result.engine_status = usage.engine_status;
        for (const auto& key : usage.hotkeys) {
            result.hotkeys.push_back({key.key,
                files.size() == 1 ? key.description : file.name + ": " + key.description, key.source});
        }
    }
    result.files_inspected = all_inspected;
    result.hotkey_status = all_none ? "none" : all_verified ? "verified" :
        result.hotkeys.empty() ? "unknown" : "partial";
    // A helper attachment cannot establish the loader for an uninspected main package.
    if (!all_engines_known || result.engines.empty()) {
        result.engines.clear();
        result.engine_status = "unknown";
    }
    if (!all_inspected && result.hotkeys.empty() && !author.hotkeys.empty()) {
        result.hotkeys = author.hotkeys;
        result.hotkey_status = "author";
    }
    return result;
}

Json Fetch(const std::string& suffix, const GameBananaTextFetch& fetch, std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("GameBanana request cancelled");
    const auto body = fetch(std::string(kApi) + suffix, stop);
    if (stop.stop_requested()) throw std::runtime_error("GameBanana request cancelled");
    const auto document = Json::parse(body, nullptr, false);
    if (!document.is_object()) throw std::runtime_error("GameBanana returned no valid JSON response");
    if (document.contains("_sErrorCode")) {
        throw std::runtime_error("GameBanana: " + String(document, "_sErrorCode"));
    }
    return document;
}

OnlineMod ReadMod(const Json& entry) {
    OnlineMod mod;
    mod.id = entry.value("_idRow", std::uint64_t{});
    mod.name = PlainText(String(entry, "_sName"));
    mod.page_url = "https://gamebanana.com/mods/" + std::to_string(mod.id);
    mod.version = String(entry, "_sVersion");
    mod.obsolete = entry.value("_bIsObsolete", false);
    if (entry.contains("_aSubmitter") && entry["_aSubmitter"].is_object()) {
        mod.author = PlainText(String(entry["_aSubmitter"], "_sName"));
    }
    for (const char* key : {"_aRootCategory", "_aSubCategory", "_aSuperCategory", "_aCategory"}) {
        if (!entry.contains(key) || !entry[key].is_object()) continue;
        const auto category = PlainText(String(entry[key], "_sName"));
        if (category.empty() || mod.category.find(category) != std::string::npos) continue;
        if (!mod.category.empty()) mod.category += " / ";
        mod.category += category;
    }
    return mod;
}

bool SupportedArchive(const std::string& name) {
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    const auto extension = Lower(name.substr(dot));
    return extension == ".zip" || extension == ".7z" || extension == ".rar";
}

bool ArchiveSignature(const std::filesystem::path& path) {
    unsigned char bytes[8]{};
    std::ifstream input(path, std::ios::binary);
    input.read(reinterpret_cast<char*>(bytes), sizeof(bytes));
    const auto count = input.gcount();
    const auto extension = Lower(path.extension().string());
    if (extension == ".zip") return count >= 4 && bytes[0] == 'P' && bytes[1] == 'K' &&
        ((bytes[2] == 3 && bytes[3] == 4) || (bytes[2] == 5 && bytes[3] == 6) || (bytes[2] == 7 && bytes[3] == 8));
    if (extension == ".7z") return count >= 6 && bytes[0] == 0x37 && bytes[1] == 0x7a &&
        bytes[2] == 0xbc && bytes[3] == 0xaf && bytes[4] == 0x27 && bytes[5] == 0x1c;
    if (extension == ".rar") return count >= 7 && bytes[0] == 'R' && bytes[1] == 'a' &&
        bytes[2] == 'r' && bytes[3] == '!' && bytes[4] == 0x1a && bytes[5] == 7;
    return false;
}

std::filesystem::path SafeFilename(const OnlineFile& file) {
    std::string name = file.name;
    for (auto& ch : name) {
        if (static_cast<unsigned char>(ch) < 32 || std::string_view("<>:\"/\\|?*").find(ch) != std::string_view::npos) ch = '_';
    }
    if (name.size() > 160) name = "mod" + name.substr(name.find_last_of('.'));
    const auto value = std::to_string(file.id) + "_" + name;
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(value.data()), value.size()));
}
} // namespace

OnlineCatalog FetchGameBananaCatalog(const GameBananaTextFetch& fetch, std::stop_token stop,
    const std::filesystem::path& usage_registry) {
    OnlineCatalog catalog;
    try {
        std::set<std::uint64_t> seen;
        const auto registry = ReadUsageRegistry(usage_registry);
        for (std::size_t page = 1; ; ++page) {
            const auto result = Fetch("Mod/Index?_aFilters[Generic_Game]=26516&_nPerpage=50&_nPage=" +
                std::to_string(page), fetch, stop);
            if (!result.contains("_aRecords") || !result["_aRecords"].is_array()) {
                throw std::runtime_error("GameBanana MOD list has no records array");
            }
            const auto previous = catalog.mods.size();
            for (const auto& record : result["_aRecords"]) {
                if (!record.is_object()) continue;
                auto mod = ReadMod(record);
                if (const auto* researched = UsageRecord(registry, mod, record)) {
                    const auto usage = researched->find("usage");
                    if (usage != researched->end()) mod.usage = ReadModUsage(*usage);
                }
                if (mod.id && seen.insert(mod.id).second) catalog.mods.push_back(std::move(mod));
            }
            const auto metadata = result.value("_aMetadata", Json::object());
            const auto total = metadata.value("_nRecordCount", catalog.mods.size());
            if (metadata.value("_bIsComplete", false) || catalog.mods.size() >= total || result["_aRecords"].empty()) break;
            if (previous == catalog.mods.size()) throw std::runtime_error("GameBanana repeated a page before the catalog was complete");
        }
    } catch (const std::exception& error) { catalog.error = error.what(); }
    return catalog;
}

OnlineDetail FetchGameBananaDetail(std::uint64_t id, const GameBananaTextFetch& fetch, std::stop_token stop,
    const std::filesystem::path& usage_registry) {
    OnlineDetail detail;
    try {
        const auto result = Fetch("Mod/" + std::to_string(id) + "/ProfilePage", fetch, stop);
        if (!result.contains("_aGame") || result["_aGame"].value("_idRow", 0) != 26516 ||
            result.value("_bIsTrashed", false) || result.value("_bIsWithheld", false) || result.value("_bIsPrivate", false)) {
            throw std::runtime_error("This submission is unavailable or does not belong to Azur Promilia");
        }
        detail.mod = ReadMod(result);
        const auto html = String(result, "_sText");
        detail.description = PlainText(html);
        const auto author = AuthorUsage(html, detail.mod.page_url);
        const auto registry = ReadUsageRegistry(usage_registry);
        const auto* researched = UsageRecord(registry, detail.mod, result);
        if (result.contains("_aFiles") && result["_aFiles"].is_array()) {
            for (const auto& entry : result["_aFiles"]) {
                if (!entry.is_object()) continue;
                OnlineFile file;
                file.id = entry.value("_idRow", std::uint64_t{});
                file.name = String(entry, "_sFile");
                file.description = PlainText(String(entry, "_sDescription"));
                file.size = entry.value("_nFilesize", std::uint64_t{});
                file.url = String(entry, "_sDownloadUrl");
                file.downloadable = file.id != 0 && SupportedArchive(file.name) &&
                    file.url == "https://gamebanana.com/dl/" + std::to_string(file.id) &&
                    !entry.value("_bIsArchived", false);
                // A page can describe controls exclusive to a different or paid
                // variant. Only this attachment's own description is a fallback.
                file.usage = AuthorUsage(String(entry, "_sDescription"), detail.mod.page_url +
                    "#FileInfo_" + std::to_string(file.id));
                if (researched != nullptr) {
                    const auto files = researched->find("files");
                    if (files != researched->end() && files->is_object()) {
                        const auto cached = files->find(std::to_string(file.id));
                        if (cached != files->end() && cached->is_object() &&
                            String(*cached, "name") == file.name && cached->contains("usage")) {
                            const auto size = cached->find("size");
                            if (size == cached->end() || (size->is_number_unsigned() && size->get<std::uint64_t>() == file.size) ||
                                (size->is_number_integer() && size->get<std::int64_t>() >= 0 &&
                                    static_cast<std::uint64_t>(size->get<std::int64_t>()) == file.size)) {
                                auto cached_usage = ReadModUsage((*cached)["usage"]);
                                FillAuthorEngine(cached_usage, file.usage);
                                if (cached_usage.hotkey_status == "unknown" && cached_usage.hotkeys.empty()) {
                                    cached_usage.hotkeys = file.usage.hotkeys;
                                    cached_usage.hotkey_status = file.usage.hotkey_status;
                                }
                                file.usage = std::move(cached_usage);
                            }
                        }
                    }
                }
                FillAuthorEngine(file.usage, author);
                detail.files.push_back(std::move(file));
            }
        }
        detail.mod.usage = AggregateUsage(detail.files, author);
        const auto text = Lower(detail.description);
        for (const auto& [needle, label] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
                {"azurlua", "AzurLua"}, {"ssmt", "SSMT4"}, {"apmittl", "APMITTL"},
                {"stabletextures", "APMIStableTextures"}, {"reshade-launcher", "ReShade-Launcher"},
                {"xxmi", "XXMI"}, {"apmi", "APMI"}}) {
            if (text.find(needle) != std::string::npos) detail.requirements.emplace_back(label);
        }
        if (result.contains("_aRequirements") && result["_aRequirements"].is_array()) {
            for (const auto& requirement : result["_aRequirements"]) {
                const auto text = requirement.is_string() ? requirement.get<std::string>() :
                    (requirement.is_object() ? String(requirement, "_sName") : std::string{});
                if (!text.empty()) detail.requirements.push_back(PlainText(text));
            }
        }
    } catch (const std::exception& error) { detail.error = error.what(); }
    return detail;
}

OnlineDownloadResult DownloadGameBananaFile(const std::filesystem::path& payload_root,
    const OnlineFile& file, const GameBananaFileDownload& download, std::stop_token stop) {
    OnlineDownloadResult result;
    std::filesystem::path partial;
    try {
        if (!file.downloadable || !SupportedArchive(file.name) || file.id == 0 ||
            file.url != "https://gamebanana.com/dl/" + std::to_string(file.id)) {
            throw std::runtime_error("This attachment cannot be imported directly; open its original page");
        }
        if (stop.stop_requested()) throw std::runtime_error("MOD download cancelled");
        result.path = ModManagerDirectory(payload_root) / L"downloads" / SafeFilename(file);
        std::filesystem::create_directories(result.path.parent_path());
        // Retain the extension on the temporary file so content validation uses
        // the requested archive format before it becomes an importable download.
        partial = result.path.parent_path() / (L"partial_" + result.path.filename().native());
        if (!download(file.url, partial, stop)) throw std::runtime_error("GameBanana download failed or was cancelled");
        if (stop.stop_requested()) throw std::runtime_error("MOD download cancelled");
        const auto size = std::filesystem::file_size(partial);
        if (size == 0 || (file.size != 0 && size != file.size)) throw std::runtime_error("The downloaded attachment is incomplete; retry the download");
        if (!ArchiveSignature(partial)) throw std::runtime_error("The server did not return the requested archive");
        if (!MoveFileExW(partial.c_str(), result.path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            throw std::runtime_error("Cannot save the downloaded MOD (Windows error " + std::to_string(GetLastError()) + ")");
        }
    } catch (const std::exception& error) {
        result.error = error.what();
        result.path.clear();
        if (!partial.empty()) { std::error_code ignored; std::filesystem::remove(partial, ignored); }
    }
    return result;
}
} // namespace cabbird::launcher
