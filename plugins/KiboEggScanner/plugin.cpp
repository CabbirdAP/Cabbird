// SPDX-License-Identifier: AGPL-3.0-only
#include "model.hpp"
#include <chrono>
#include <utility>
namespace {
using namespace cabbird;
using namespace cabbird::plugins;
using namespace cabbird::plugins::world_hud;
using namespace eggs;
using namespace std::chrono_literals;
constexpr auto Id = "custom.kibo-egg-scanner";
constexpr auto EggTable = "Azur.Gameplay.Table.TDPetEggTable";
constexpr auto EggRow = "Azur.Gameplay.Table.TDPetEgg";
constexpr auto SpawnerTable = "Azur.Gameplay.Table.TDWorldSpawnerTable";
constexpr auto SpawnerRow = "Azur.Gameplay.Table.TDWorldSpawner";
using Time = Clock::time_point;
using Player = CabbirdUnityPlayerSnapshotV1;
struct View {
    int map{};
    bool partial{};
    std::vector<Row> rows;
};
struct Click {
    Row row;
    Time at;
};
enum class Result { None, Changed, Queued, Refused, Reading, Error };
struct Scan {
    Candidates candidates;
    std::vector<std::pair<int, unsigned>> work;
    size_t cursor{};
    View pending;
    bool active{};
};
struct Catalogue {
    std::map<int, Info> items;
    std::map<int, std::pair<std::string, Info>> spawners;
    std::vector<int> keys;
    size_t cursor{};
    bool ready{}, degraded{};
    void step(Runtime& r) {
        if (ready)
            return;
        if (keys.empty())
            keys = TableIds(r, EggTable);
        const auto deadline = Clock::now() + 350us;
        for (int n = 0; cursor < keys.size() && n < 10 && (n == 0 || Clock::now() < deadline); ++n) {
            int id = keys[cursor++];
            try {
                auto* item = TableRow(r, EggTable, EggRow, id);
                if (!item || Get<int>(r, item, "get_id") != id) {
                    degraded = true;
                    continue;
                }
                int resource = Get<int>(r, item, "get_worldItemId");
                if (resource <= 0)
                    continue;
                Info info;
                try {
                    info.name = Name(r, item);
                } catch (const std::exception&) {
                }
                try {
                    info.rarity = Get<int>(r, item, "get_rarity");
                } catch (const std::exception&) {
                }
                auto [it, added] = items.try_emplace(resource, info);
                if (!added)
                    it->second.intersect(info);
            } catch (const std::exception&) {
                degraded = true;
            }
        }
        ready = cursor == keys.size();
        if (keys.empty())
            degraded = true;
    }
    void describe(Runtime& r, Row& row) {
        if (row.key.spawn <= 0)
            return;
        if (auto it = spawners.find(row.key.spawn); it != spawners.end()) {
            row.label = it->second.first;
            row.info = it->second.second;
            return;
        }
        auto* sp = TableRow(r, SpawnerTable, SpawnerRow, row.key.spawn);
        if (!sp || Get<int>(r, sp, "get_id") != row.key.spawn)
            return;
        try {
            row.label = Name(r, sp);
        } catch (const std::exception&) {
        }
        auto found = items.find(Get<int>(r, sp, "get_resourceId"));
        if (found != items.end())
            row.info = found->second;
        if (!row.label.empty() || !row.info.name.empty())
            spawners.emplace(row.key.spawn, std::make_pair(row.label, row.info));
    }
};
struct DisplayRow {
    size_t index{};
    std::string title, rarity, source, location, action;
};
struct DisplayCache {
    std::shared_ptr<const View> view;
    std::string summary;
    std::vector<DisplayRow> rows;
};
struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    sdk::Localizer text;
    const CabbirdCoreServiceV1* core{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdUnityPlayerServiceV1* player{};
    const CabbirdUnityPlayerTeleportServiceV1* teleport{};
    const CabbirdIl2CppServiceV2* runtime{};
    CabbirdGenerationHandleV1 window{};
    native::Cache metadata;
    std::atomic<std::shared_ptr<const View>> view;
    std::atomic<std::shared_ptr<const Click>> request;
    std::atomic_bool refresh{}, visible{};
    std::atomic<Time> lastDraw{};
    std::atomic<Result> result{Result::None};
    // Render domain, transient list controls.
    DisplayCache display;
    // Update and synchronous Game callback only.
    Identity owner{};
    uint64_t epoch{};
    Catalogue catalogue;
    Scan scan;
    Time nextPlayer{}, next{}, nextRemote{}, nextClick{}, nextCheck{}, nextUnits{};
    std::vector<int> recentUnits;
    bool forceUnits{};
    std::optional<Row> move;
    std::string lastError;
    void clear() {
        view.store(nullptr);
        if (request.exchange(nullptr))
            result = Result::Changed;
        scan = {};
        owner = {};
        move.reset();
        next = {};
        nextCheck = {};
        nextUnits = {};
        recentUnits.clear();
        catalogue.spawners.clear();
        forceUnits = false;
    }
    void warn(const char* message) {
        if (lastError == message)
            return;
        lastError = message;
        if (core && core->log)
            core->log(core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(lastError));
    }
};

void bindUnits(Runtime& r, Scene& scene) {
    if (!scene.manager)
        return;
    if (auto* field =
            r.TryField(r.Api().v1.il2cpp_object_get_class(scene.manager), "m_AllWorldMapUnits",
                       "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.Units.World.WorldUnit>"))
        scene.units = r.Read<Object*>(scene.manager, field);
}
// Ask the game's normal current-map query only on a cache miss, never remove its data or callbacks.
Candidates collect(Runtime& r, Scene scene, int kind, bool includeUnits, bool ask, bool& partial) {
    Candidates out;
    for (bool reborn : {false, true}) {
        try {
            out.add(EggMapIds(r, scene, kind, reborn), Candidates::Map);
        } catch (const std::exception&) {
            partial = true;
        }
    }
    auto* cls = r.Api().v1.il2cpp_object_get_class(scene.map);
    try {
        if (auto* list = r.TryMethod(cls, "GetObjectsIdByType", kIds, {kInt, kObjectKind}))
            out.add(CopyIds(r, r.Invoke(list, scene.map, {&scene.id, &kind})), Candidates::Map);
    } catch (const std::exception&) {
        partial = true;
    }
    try {
        if (auto* getter = r.TryMethod(cls, "GetCachedRemoteDynamicObjectsIdByType", "@ref", {kInt, kObjectKind})) {
            auto* cache = r.Invoke(getter, scene.map, {&scene.id, &kind});
            auto ids = CopyIds(r, cache);
            out.add(ids, Candidates::Cache);
            if (ask && ids.empty()) {
                auto* query =
                    r.TryMethod(cls, "GetRemoteDynamicObjectsIdByType", "System.Void",
                                {kInt, kObjectKind, "System.Action<System.Collections.Generic.List<System.Int32>>"});
                if (query)
                    r.Invoke(query, scene.map, {&scene.id, &kind, nullptr});
            }
        }
    } catch (const std::exception&) {
        partial = true;
    }
    if (includeUnits) {
        try {
            if (scene.units)
                out.add(CopyIds(r, Ref(r, scene.units, "get_Keys", "@ref")), Candidates::Unit);
            else
                partial = true;
        } catch (const std::exception&) {
            partial = true;
        }
    }
    return out;
}

std::optional<WorldEgg> remoteEgg(Runtime& r, Scene scene, int id) {
    auto* server = Ref(r, scene.map, "GetRemoteServerData", "@ref", {kInt, kInt}, {&scene.id, &id});
    if (!server || r.Read<bool>(server, "complete", kBool) || !r.Read<bool>(server, "active", kBool))
        return {};
    auto* data = Ref(r, scene.map, "GetRemoteDynamicData", "@ref", {kInt, kInt}, {&scene.id, &id});
    WorldEgg egg{};
    if (data) {
        int world = r.Read<int>(data, "mapId", kInt);
        if ((world > 0 && world != scene.id) || r.Read<int>(data, "worldMapId", kInt) != id)
            return {};
        egg.spawner = r.Read<int>(data, "spawnerId", kInt);
        egg.position = r.Read<Point>(data, "pos", kVector);
    }
    if (r.Read<bool>(server, "hasBornPositionSet", kBool)) {
        auto born = r.Read<Point>(server, "bornPosition", kVector);
        if (Valid(born) && (born.x || born.y || born.z))
            egg.position = born;
    }
    return egg;
}

std::optional<Row> resolve(Runtime& r, const Scene& scene, int kind, int id, unsigned flags, const Identity& owner) {
    auto egg = ReadWorldEgg(r, scene, id, kind, (flags & Candidates::Map) != 0);
    Evidence source = Evidence::Map;
    if (!egg && (flags & Candidates::Cache)) {
        // Never resurrect a locally completed, mismatched or inactive object from stale cache.
        if (Unit(r, scene, id) || Ref(r, scene.map, "GetServerData", kObjectData, {kInt}, {&id}) ||
            Get<bool>(r, scene.map, "IsObjectComplete", kBool, {kInt}, {&id}))
            return {};
        egg = remoteEgg(r, scene, id);
        source = Evidence::Cache;
    }
    if (!egg)
        return {};
    Row row;
    row.key = owner;
    row.key.id = id;
    row.key.spawn = egg->spawner;
    row.evidence = egg->visible ? Evidence::Live : source;
    row.x = egg->position.x;
    row.y = egg->position.y;
    row.z = egg->position.z;
    if (!valid(row))
        return {};
    return row;
}

void scanStep(Context& c, Runtime& r, Scene scene, const Player& p, int kind, Time now) {
    auto& scan = c.scan;
    if (!scan.active) {
        scan.pending.map = scene.id;
        scan.pending.partial = c.catalogue.degraded;
        bool ask = now >= c.nextRemote;
        if (ask)
            c.nextRemote = now + 30s;
        const bool full = std::exchange(c.forceUnits, false) || now >= c.nextUnits;
        scan.candidates = collect(r, scene, kind, full, ask, scan.pending.partial);
        if (full)
            c.nextUnits = now + 30s;
        else
            scan.candidates.add(c.recentUnits, Candidates::Unit);
        for (auto [id, flags] : scan.candidates.ids)
            scan.work.emplace_back(id, flags);
        scan.active = true;
        if (!scan.work.empty())
            return; // Isolate collection work from row processing.
    }
    const auto deadline = Clock::now() + 350us;
    for (int n = 0; scan.cursor < scan.work.size() && n < 16 && (!n || Clock::now() < deadline); ++n) {
        auto [id, flags] = scan.work[scan.cursor++];
        try {
            auto row = resolve(r, scene, kind, id, flags, c.owner);
            if (!row)
                continue;
            try {
                c.catalogue.describe(r, *row);
            } catch (const std::exception&) {
                scan.pending.partial = true;
            }
            row->category = classify(row->label.empty() ? row->info.name : row->label);
            scan.pending.rows.push_back(std::move(*row));
        } catch (const std::exception& e) {
            if (!scan.pending.partial)
                c.warn(e.what());
            scan.pending.partial = true;
        }
    }
    if (scan.cursor < scan.work.size())
        return;
    c.recentUnits.clear();
    for (auto& row : scan.pending.rows) {
        if (row.evidence == Evidence::Live)
            c.recentUnits.push_back(row.key.id);
        row.distance = std::hypot(row.x - p.position[0], row.y - p.position[1], row.z - p.position[2]);
    }
    c.view.store(std::make_shared<View>(std::move(scan.pending)));
    scan = {};
    c.next = Clock::now() + 8s;
    c.nextCheck = Clock::now() + 1s;
}

CabbirdStatusV1 CABBIRD_CALL readScene(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        const auto now = Clock::now();
        Player p = ReadPlayer(c.player);
        if (!api || !PlayerValid(p)) {
            c.clear();
            c.refresh = false;
            c.next = now + 160ms;
            return sdk::Ok();
        }
        Runtime r(*api, &c.metadata);
        auto scene = CurrentScene(r);
        if (scene.id <= 0) {
            c.clear();
            c.refresh = false;
            c.next = now + 400ms;
            return sdk::Ok();
        }
        if (c.owner.map != scene.id || c.owner.generation != p.generation || c.owner.player != p.entity_id) {
            c.clear();
            c.owner = {scene.id, 0, 0, p.generation, p.entity_id, ++c.epoch};
            c.nextRemote = {};
        }
        if (c.refresh.exchange(false)) {
            c.next = {};
            c.forceUnits = true;
            c.scan = {};
            if (c.catalogue.degraded)
                c.catalogue = {};
        }
        if (!c.request.load() && !c.scan.active && c.next != Time{} && now < c.next) {
            c.nextCheck = now + 1s;
            return sdk::Ok();
        }
        if (!c.catalogue.ready) {
            try {
                c.catalogue.step(r);
            } catch (const std::exception& e) {
                c.catalogue.ready = c.catalogue.degraded = true;
                c.warn(e.what());
            }
            if (!c.catalogue.ready)
                return sdk::Ok();
        }
        bindUnits(r, scene);
        const int kind = r.Enum(kObjectKind, "KiboEgg");
        if (auto click = c.request.exchange(nullptr)) {
            if (now - click->at < 1500ms && now >= c.nextClick) {
                bool partial = false;
                const auto sources = collect(r, scene, kind, false, false, partial);
                int id = click->row.key.id;
                auto target = resolve(r, scene, kind, id, sources.source(id), c.owner);
                if (target && sameTarget(click->row, *target))
                    c.move = std::move(*target);
            }
            if (!c.move)
                c.result = Result::Changed;
            c.next = {};
            c.scan = {};
            return sdk::Ok();
        }
        scanStep(c, r, scene, p, kind, now);
        if (c.result == Result::Error)
            c.result = Result::None;
        return sdk::Ok();
    } catch (const std::exception& e) {
        try {
            c.warn(e.what());
        } catch (...) {
        }
    } catch (...) {
    }
    return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
}
void CABBIRD_CALL update(void* raw, double) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        auto now = Clock::now();
        if (!c.visible.load() || now - c.lastDraw.load() > 2s) {
            if (c.owner.map || c.request.load())
                c.clear();
            return;
        }
        // Keep the short-lived player snapshot current while the list is open.
        if (now >= c.nextPlayer) {
            ReadPlayer(c.player);
            c.nextPlayer = now + 160ms;
        }
        if (!c.request.load() && !c.refresh.load()) {
            if (!c.owner.map && now < c.next)
                return;
            if (c.owner.map && !c.scan.active && c.next != Time{} && now < c.next && now < c.nextCheck)
                return;
        }
        if (!Succeeded(c.runtime->with_runtime_v2(c.runtime->user, readScene, &c))) {
            c.clear();
            c.next = now + 2s;
            c.refresh = false;
            c.result = Result::Error;
            return;
        }
        if (auto row = std::exchange(c.move, {})) {
            auto p = ReadPlayer(c.player);
            if (!c.visible.load() || !PlayerValid(p) || p.generation != row->key.generation ||
                p.entity_id != row->key.player) {
                c.result = Result::Changed;
                return;
            }
            CabbirdUnityPlayerWriteRequestV1 req{sizeof(req)};
            req.entity_id = p.entity_id;
            req.position[0] = row->x;
            req.position[1] = row->y;
            req.position[2] = row->z;
            c.nextClick = Clock::now() + 1200ms;
            bool sent = Succeeded(c.teleport->teleport(c.teleport->user, &req));
            c.result = sent ? Result::Queued : Result::Refused;
        }
    } catch (...) {
        c.clear();
        c.result = Result::Error;
    }
}
void prepareDisplay(Context& c, const std::shared_ptr<const View>& view) {
    auto& d = c.display;
    if (d.view == view)
        return;
    auto& t = c.text;
    d.view.reset();
    d.rows.clear();
    auto teleport = t.Text("teleport", "Teleport"), unknown = t.Text("unknown", "Unknown");
    auto onsite = t.Text("onsite", "Live"), mapped = t.Text("map", "Map record"), cache = t.Text("cache", "Cached");
    size_t live{}, cached{};
    for (size_t i = 0; i < view->rows.size(); ++i) {
        auto& row = view->rows[i];
        bool seen = row.evidence == Evidence::Live;
        live += seen;
        cached += row.evidence == Evidence::Cache;
        auto title = row.label.empty() ? row.info.name : row.label;
        if (title.empty())
            title = unknown;
        if (!row.info.name.empty() && title.find(row.info.name) == std::string::npos)
            title += "\n" + row.info.name;
        d.rows.push_back({i, title + "\n#" + std::to_string(row.key.id),
                          row.info.rarity > 0 ? std::to_string(row.info.rarity) : unknown,
                          seen                              ? onsite
                          : row.evidence == Evidence::Cache ? cache
                                                            : mapped,
                          std::string(seen ? "" : "~") + Number(row.distance, 0) + " m\n" + Number(row.x, 1) + ", " +
                              Number(row.y, 1) + ", " + Number(row.z, 1),
                          teleport + "##egg-" + std::to_string(view->map) + "-" + std::to_string(row.key.id)});
    }
    std::sort(d.rows.begin(), d.rows.end(),
              [&](const auto& a, const auto& b) { return before(view->rows[a.index], view->rows[b.index]); });
    d.summary = Format(
        t, "summary", "Map {0}   Eggs {1}   Live {2}   Cached {3}",
        {std::to_string(view->map), std::to_string(d.rows.size()), std::to_string(live), std::to_string(cached)});
    d.view = view;
}
void render(Context& c) {
    const auto& u = *c.ui;
    auto line = [&](std::string_view s) { u.text(u.user, StringView(s)); };
    auto& t = c.text;
    if (u.button(u.user, StringView(t.Text("refresh", "Rescan")), 0, 0)) {
        c.result = Result::None;
        c.refresh = true;
    }
    auto view = c.view.load();
    auto result = c.result.load();
    if (result == Result::Changed)
        line(t.Text("expired", "Target changed or unavailable. Select again."));
    if (result == Result::Refused)
        line(t.Text("refused", "Teleport request declined"));
    if (result == Result::Queued)
        line(t.Text("queued", "Teleport requested. Check the egg before picking it up."));
    if (result == Result::Reading)
        line(t.Text("verify", "Checking egg location..."));
    if (!view) {
        line(result == Result::Error ? t.Text("error", "Map unavailable. Retrying.")
                                     : t.Text("waiting", "Return to the open world to scan"));
        return;
    }
    prepareDisplay(c, view);
    line(c.display.summary);
    if (view->partial)
        line(t.Text("partial", "Some sources are unavailable. Results may be incomplete."));
    if (c.display.rows.empty()) {
        line(t.Text("empty", "No matching eggs in the available data"));
        return;
    }
    u.separator(u.user);
    if (!u.begin_table(u.user, StringView("egg-list"), 5, CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0, 0))
        return;
    struct Finish {
        const CabbirdUiServiceV1& ui;
        ~Finish() { ui.end_table(ui.user); }
    } finish{u};
    auto cell = [&](std::string_view s) {
        u.table_next_column(u.user);
        if (u.text_wrapped)
            u.text_wrapped(u.user, StringView(s));
        else
            line(s);
    };
    u.table_next_row(u.user);
    cell(t.Text("name", "Egg / ID"));
    cell(t.Text("rarity", "Rarity"));
    cell(t.Text("source", "Evidence"));
    cell(t.Text("location", "Distance / XYZ"));
    cell(t.Text("action", "Action"));
    for (const auto& item : c.display.rows) {
        const auto& row = view->rows[item.index];
        u.table_next_row(u.user);
        cell(item.title);
        cell(item.rarity);
        cell(item.source);
        cell(item.location);
        u.table_next_column(u.user);
        if (u.button_enabled(u.user, StringView(item.action), 0, 0, c.result.load() != Result::Reading)) {
            auto click = std::make_shared<Click>(Click{row, Clock::now()});
            c.result = Result::Reading;
            c.request.store(std::move(click));
        }
    }
}
void CABBIRD_CALL draw(void* raw, const CabbirdUiServiceV1*) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        CabbirdWindowStateV1 state{sizeof(state)};
        if (!Succeeded(c.windows->state(c.windows->user, c.window, &state)) || !state.open) {
            c.visible = false;
            return;
        }
        int visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0, &visible))) {
            c.visible = false;
            return;
        }
        struct End {
            Context& c;
            ~End() { c.windows->end(c.windows->user, c.window); }
        } end{c};
        c.visible = visible != 0;
        if (visible) {
            c.lastDraw = Clock::now();
            render(c);
        }
    } catch (...) {
        c.visible = false;
    }
}
CabbirdStatusV1 CABBIRD_CALL load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output)
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        // Newer SDKs append optional UI controls. Only require the prefix read by render().
        c->ui = sdk::Host(host).Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID).get();
        constexpr auto uiBytes = offsetof(CabbirdUiServiceV1, text_wrapped) + sizeof(CabbirdUiServiceV1::text_wrapped);
        if (!c->ui || c->ui->struct_size < uiBytes)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        c->player = Query<CabbirdUnityPlayerServiceV1>(host, CABBIRD_UNITY_PLAYER_SERVICE_V1_ID);
        c->teleport = Query<CabbirdUnityPlayerTeleportServiceV1>(host, CABBIRD_UNITY_PLAYER_TELEPORT_SERVICE_V1_ID);
        c->runtime = sdk::Host(host).Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2).get();
        if (!c->runtime || c->runtime->struct_size < sizeof(*c->runtime) || !c->runtime->with_runtime_v2 ||
            !c->player || !c->player->snapshot || !c->teleport || !c->teleport->teleport || !c->windows ||
            !c->windows->state || !c->windows->begin || !c->windows->end || !c->windows->register_window ||
            !c->windows->release_window || !c->ui->button_enabled || !c->ui->begin_table ||
            !c->ui->table_next_column || !c->ui->table_next_row || !c->ui->end_table || !c->ui->text ||
            !c->ui->button || !c->ui->separator)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        *output = c.release();
        return sdk::Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}
CabbirdStatusV1 CABBIRD_CALL start(void* raw) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        const auto title = c.text.Text("window.title", "Kibo Egg Scanner");
        CabbirdWindowSpecV1 spec{};
        spec.struct_size = sizeof(spec);
        spec.id = StringView(Id);
        spec.title = StringView(title);
        spec.initial_width = 930;
        spec.initial_height = 540;
        spec.minimum_width = 520;
        spec.minimum_height = 230;
        spec.maximum_width = 1900;
        spec.maximum_height = 1200;
        spec.default_open = 1;
        return c.windows->register_window(c.windows->user, &spec, &c.window);
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}
CabbirdStatusV1 CABBIRD_CALL stop(void* raw, uint32_t) noexcept {
    auto& c = *static_cast<Context*>(raw);
    if (!c.window.id)
        return sdk::Ok();
    const auto status = c.windows->release_window(c.windows->user, c.window);
    return status.code == CABBIRD_STATUS_V1_NOT_FOUND ? sdk::Ok() : status;
}
void CABBIRD_CALL unload(void* raw) noexcept {
    delete static_cast<Context*>(raw);
}
} // namespace
CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* d) {
    if (!d || d->struct_size < sizeof(*d))
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *d = {sizeof(*d),
          CABBIRD_PLUGIN_API_V1_MAJOR,
          CABBIRD_PLUGIN_API_V1_MINOR,
          StringView(Id),
          StringView("Kibo Egg Scanner"),
          StringView("mowuwuwu"),
          StringView("1.5.1"),
          load,
          start,
          stop,
          unload,
          update,
          draw};
    return sdk::Ok();
}
