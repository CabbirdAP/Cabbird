// plugin.cpp -- No Skill Cooldown for Azur Promilia (Cabbird built-in).
//
// Clears skill cooldowns and charge for the controlled character (E/R) and the pet
// (Q).  Enabled/disabled by the host via on_start / on_stop; no UI.
//
// The targets are the data objects of the character, the heroes and the pets, and they
// are found in the game's own list of the entities.  The host publishes a list of them
// too, but it refuses to publish it once the game's list has grown past a bound that
// has nothing to do with the entities, so the game is asked directly and the plugin
// works with any host.  Classes, methods and fields are looked up by name and
// checked by type; no RVA and no offset is hard-coded.
//
// DOMAIN: every IL2CPP call below runs inside on_update's with_runtime callback
// (Game domain).  on_draw is a no-op.

#include "cabbird/sdk/cabbird_sdk.h"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/il2cpp.hpp"
#include "cabbird/sdk/localization.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <vector>
#include <string>
#include <string_view>

namespace {

using cabbird::sdk::StringView;
using cabbird::sdk::Ok;

// Verified symbols, namespace Lens.Gameplay.Modules.BigWorld (AzurPromilia dump.cs):
//   SkillCDManager.ClearAllSkillCoolDown(AliveData)   static, argc=1   dump.cs:361631
//   SkillProperty.get_skills()                        argc=0           dump.cs:271695
//   Skill.get_coolDown()                              argc=0           dump.cs:271241
//   CoolDown.set_currentChargeCount(Int32)            argc=1           dump.cs:271024
//   CoolDown.chargeMaxCount (field)                                    dump.cs:270999
constexpr const char* kNs = "Lens.Gameplay.Modules.BigWorld";
constexpr const char* kClsSkillCDManager = "SkillCDManager";
constexpr const char* kClsSkillProperty  = "SkillProperty";
constexpr const char* kClsCoolDown       = "CoolDown";
constexpr const char* kMClearAll         = "ClearAllSkillCoolDown"; // static (AliveData)
constexpr const char* kMGetSkillProperty = "get_skillProperty";
constexpr const char* kMGetSkills        = "get_skills";
constexpr const char* kMGetCoolDown      = "get_coolDown";
constexpr const char* kMSetCurrentCharge = "set_currentChargeCount"; // (Int32)
constexpr const char* kFChargeMax        = "chargeMaxCount";
constexpr const char* kClsAliveProperty  = "AliveProperty";
constexpr const char* kMGetAliveProperty = "get_aliveProperty";
constexpr const char* kMGetMaxSp         = "get_maxSp";
constexpr const char* kMSetSp            = "SetSp"; // (MyFloat, Boolean)
// The entities, namespace Lens.Gameplay.Modules.BigWorld (AzurPromilia dump.cs):
//   EntityManager.m_entityList          List<EntityHandle>              dump.cs:331382
//   Singleton<T>.p_instance            static, on the base of the manager
//   Entity.data                         BaseData                        dump.cs:230248
//   EntityHandle.IsValid()              Boolean, argc=0                 dump.cs:338593
//   EntityHandle.get_entity()           Entity, argc=0                  dump.cs:338586
constexpr const char* kTypeList        = "System.Collections.Generic.List<Lens.Gameplay.Modules.BigWorld.EntityHandle>";
constexpr const char* kTypeEntity      = "Lens.Gameplay.Modules.BigWorld.Entity";
constexpr const char* kTypeEntityData  = "Lens.Gameplay.Modules.BigWorld.BaseData";
constexpr const char* kTypeHandle      = "Lens.Gameplay.Modules.BigWorld.EntityHandle";
// The bit of the flags of a field that says that the field is static.
constexpr std::uint32_t kFieldStatic = 0x10;

// How often the entities are filled, in milliseconds.
constexpr uint32_t kFillIntervalMilliseconds = 100;
// How often the fill says what it saw, in seconds.
constexpr uint32_t kReportIntervalSeconds = 30;
// The number of the living entities of the game that are read at most. The
// list of the game holds a few hundred of them, and the number is a bound
// on the work of one fill and not on the game.
constexpr std::int32_t kMaximumLiving = 4096;

// The name of the class of an object.
//
// The read of the metadata is the one read that can fault on an object that
// is not the one it was meant for, so it is done in a function of its own: a
// function that needs no unwinding can be guarded.
const char* RawClassName(const CabbirdIl2CppApiV1* api, CabbirdIl2CppObjectV1* object) noexcept {
    if (!api || !object) return nullptr;
    CabbirdIl2CppClassV1* klass = nullptr;
    __try {
        klass = api->il2cpp_object_get_class(object);
        if (!klass) return nullptr;
        const auto* type = api->il2cpp_class_get_type(klass);
        if (!type) return nullptr;
        return api->il2cpp_type_get_name(type);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

// The name of the class of an object, without the namespace.
//
// The name the runtime gives has the namespace in front of it, and the
// namespace is the same for every class of the game, so the tail is what
// says which class it is.
//
// The name is a string of the runtime's own, and it has to be given back to
// it, so it is copied here and the original is released. Leaving it behind
// would leak a string for every entity of the world, ten times a second.
std::string ClassNameOf(const CabbirdIl2CppApiV1* api, CabbirdIl2CppObjectV1* object) {
    if (!api || !api->il2cpp_free) return {};
    const char* name = RawClassName(api, object);
    if (!name) return {};
    std::string owned;
    owned.assign(name);
    api->il2cpp_free(const_cast<char*>(name));
    const char* dot = std::strrchr(owned.c_str(), '.');
    return dot ? std::string(dot + 1) : owned;
}

// A method that gives a value back.
bool InvokeBool(const CabbirdIl2CppApiV1* api, const CabbirdMethodInfoV1* method, void* instance,
                bool& value) {
    if (!api || !method) return false;
    CabbirdIl2CppObjectV1* exception = nullptr;
    CabbirdIl2CppObjectV1* boxed = api->il2cpp_runtime_invoke(method, instance, nullptr, &exception);
    if (exception || !boxed) return false;
    const auto* storage = static_cast<const bool*>(api->il2cpp_object_unbox(boxed));
    if (!storage) return false;
    value = *storage;
    return true;
}

// A method without parameters whose value is of the type named.
const CabbirdMethodInfoV1* MethodReturning(const cabbird::sdk::il2cpp::Context& runtime,
                                          CabbirdIl2CppClassV1* klass, const char* name,
                                          const char* result) {
    const auto& api = runtime.Functions();
    const auto* method = runtime.FindMethodBySignature(klass, name, {});
    if (!method) return nullptr;
    return runtime.TypeName(api.il2cpp_method_get_return_type(method)) == result ? method : nullptr;
}

// An instance field that holds a reference to the type named.  The value is
// read at the size of a pointer, so the type is what says that it is a
// reference and not a number or a struct that is shorter.
CabbirdFieldInfoV1* ReferenceField(const cabbird::sdk::il2cpp::Context& runtime,
                                   CabbirdIl2CppClassV1* klass, const char* name,
                                   const char* type) {
    const auto& api = runtime.Functions();
    auto* field = runtime.FindField(klass, name);
    if (!field || (api.il2cpp_field_get_flags(field) & kFieldStatic)) return nullptr;
    return runtime.TypeName(api.il2cpp_field_get_type(field)) == type ? field : nullptr;
}

// Never trust a pointer: only dereference values in a sane user-mode range.
inline bool ptr_ok(uintptr_t p) {
    return p > 0x10000 && p < 0x00007FFFFFFFFFFFull;
}

struct Ctx {
    explicit Ctx(const CabbirdHostApiV1* host) : text(host) {}
    cabbird::sdk::Localizer text;
    const CabbirdCoreServiceV1* core = nullptr;
    const CabbirdIl2CppServiceV1* il2cpp = nullptr;

    // Written in on_start/on_stop, read in Game.
    std::atomic<bool> enabled{false};

    // Game-domain cached metadata (runtime-owned; safe across frames).
    CabbirdIl2CppClassV1* cls_skill_cd_mgr = nullptr;
    CabbirdIl2CppClassV1* cls_alive_property = nullptr;
    CabbirdIl2CppClassV1* cls_skill_property = nullptr;
    CabbirdIl2CppClassV1* cls_cool_down = nullptr;
    const CabbirdMethodInfoV1* m_clear_all = nullptr;
    const CabbirdMethodInfoV1* m_get_alive_property = nullptr;
    const CabbirdMethodInfoV1* m_get_max_sp = nullptr;
    const CabbirdMethodInfoV1* m_set_sp = nullptr;
    const CabbirdMethodInfoV1* m_get_skill_property = nullptr;
    const CabbirdMethodInfoV1* m_get_skills = nullptr;
    const CabbirdMethodInfoV1* m_set_current_charge = nullptr;
    const CabbirdMethodInfoV1* m_get_cool_down = nullptr; // resolved on first skill
    CabbirdFieldInfoV1* f_charge_max = nullptr;
    std::atomic<bool> metadata_ok{false};

    int32_t logged_error = -1;
    // When the entities were filled the last time. The fill walks the whole
    // entity set of the game, and a cooldown is measured in seconds, so ten
    // times a second is far more than a player can notice and a frame is a
    // waste.
    std::chrono::steady_clock::time_point last_fill{};
    // When the last report about the fill was said.
    std::chrono::steady_clock::time_point last_report{};
    // What the last fill saw, so that the report can say it.
    uint32_t living = 0;
    uint32_t filled = 0;
    uint32_t cleared = 0;

    // The methods of the game's own list of the living entities. They are
    // resolved apart from the rest, for the classes of the world are not
    // loaded when the plugin starts, and a long time in the menu is enough
    // for that.
    const CabbirdMethodInfoV1* m_handle_valid = nullptr;
    const CabbirdMethodInfoV1* m_handle_entity = nullptr;
    CabbirdIl2CppClassV1* cls_entity_manager = nullptr;
    CabbirdFieldInfoV1* f_manager_instance = nullptr;
    CabbirdFieldInfoV1* f_entity_list = nullptr;
    CabbirdFieldInfoV1* f_entity_data = nullptr;
    bool entities_ok = false;
    // What the last lookup of the entities did not find, so that the log says
    // it once and not ten times a second.
    const char* entities_missing = nullptr;
    // The data objects of the character, the heroes and the pets.
    std::vector<std::uint64_t> targets;
};

// A line in the log of the host.
//
// The key and the English fallback are given here, and the text is made of
// them by the localizer, so the Chinese of the catalog and the English of
// the source are two views of one message.
void Log(Ctx& ctx, uint32_t level, std::string_view text) noexcept {
    try {
        if (ctx.core && ctx.core->log)
            ctx.core->log(ctx.core->user, level, StringView(text));
    } catch (...) {}
}

// What the fill saw, said every half minute. This plugin has no window of
// its own, so this line is the only thing that says whether it is doing
// anything at all, and what it saw when it did nothing.
void report(Ctx& ctx) {
    const auto now = std::chrono::steady_clock::now();
    if (now - ctx.last_report < std::chrono::seconds(kReportIntervalSeconds)) return;
    ctx.last_report = now;
    const std::string counts[]{std::to_string(ctx.living), std::to_string(ctx.filled),
                               std::to_string(ctx.cleared)};
    const std::string_view arguments[]{counts[0], counts[1], counts[2]};
    Log(ctx, 1, ctx.text.Format("log.filled",
        "No Skill Cooldown: {0} living things, {1} of them the player's, {2} cleared",
        arguments));
}

bool resolve_metadata(const CabbirdIl2CppApiV1* api, Ctx* ctx) {
    if (!api || !api->il2cpp_class_get_method_from_name || !api->il2cpp_runtime_invoke) {
        if (ctx->logged_error != 1) {
            Log(*ctx, 2, ctx->text.Text("log.api_missing",
                "No Skill Cooldown: IL2CPP metadata APIs unavailable"));
            ctx->logged_error = 1;
        }
        return false;
    }
    cabbird::sdk::il2cpp::Context runtime(*api);
    ctx->cls_skill_cd_mgr = runtime.FindClassAnyImage(kNs, kClsSkillCDManager);
    ctx->m_clear_all = ctx->cls_skill_cd_mgr
        ? api->il2cpp_class_get_method_from_name(ctx->cls_skill_cd_mgr, kMClearAll, 1)
        : nullptr;
    if (!ctx->m_clear_all) {
        if (ctx->logged_error != 3) {
            Log(*ctx, 2, ctx->text.Text("log.method_missing",
                "No Skill Cooldown: cooldown reset method not found"));
            ctx->logged_error = 3;
        }
        return false;
    }
    // SP fill (AliveProperty) and charge fill (SkillProperty -> Skill -> CoolDown).
    ctx->cls_alive_property = runtime.FindClassAnyImage(kNs, kClsAliveProperty);
    ctx->cls_skill_property = runtime.FindClassAnyImage(kNs, kClsSkillProperty);
    ctx->cls_cool_down = runtime.FindClassAnyImage(kNs, kClsCoolDown);
    if (ctx->cls_alive_property) {
        ctx->m_get_max_sp = api->il2cpp_class_get_method_from_name(ctx->cls_alive_property, kMGetMaxSp, 0);
        ctx->m_set_sp = api->il2cpp_class_get_method_from_name(ctx->cls_alive_property, kMSetSp, 2);
    }
    if (ctx->cls_skill_property) {
        ctx->m_get_skill_property = nullptr; // resolved lazily on the entity's runtime class
        ctx->m_get_skills = api->il2cpp_class_get_method_from_name(ctx->cls_skill_property, kMGetSkills, 0);
    }
    if (ctx->cls_cool_down) {
        ctx->m_set_current_charge = api->il2cpp_class_get_method_from_name(ctx->cls_cool_down, kMSetCurrentCharge, 1);
        ctx->f_charge_max = api->il2cpp_class_get_field_from_name(ctx->cls_cool_down, kFChargeMax);
        if (ctx->f_charge_max && runtime.TypeName(
                api->il2cpp_field_get_type(ctx->f_charge_max)) != "System.Int32")
            ctx->f_charge_max = nullptr;
    }
    ctx->metadata_ok.store(true, std::memory_order_relaxed);
    if (ctx->logged_error != 0) {
        Log(*ctx, 1, ctx->text.Text("log.ready", "No Skill Cooldown: metadata ready"));
        ctx->logged_error = 0;
    }
    return true;
}

// Resolve an instance method on the object's own runtime class.
const CabbirdMethodInfoV1* resolve_instance_method(
    const CabbirdIl2CppApiV1* api, uint64_t obj, const char* name) {
    if (!api || !obj || !api->il2cpp_object_get_class || !api->il2cpp_class_get_method_from_name) return nullptr;
    CabbirdIl2CppClassV1* klass = api->il2cpp_object_get_class(reinterpret_cast<CabbirdIl2CppObjectV1*>(obj));
    if (!klass) return nullptr;
    return api->il2cpp_class_get_method_from_name(klass, name, 0);
}

// Fill SP on the entity's AliveProperty (R needs it in addition to the charge fill).
void fill_energy(const CabbirdIl2CppApiV1* api, Ctx* ctx, uint64_t aliveData) {
    if (!ctx->m_get_max_sp || !ctx->m_set_sp) return;
    if (!ctx->m_get_alive_property) {
        ctx->m_get_alive_property = resolve_instance_method(api, aliveData, kMGetAliveProperty);
    }
    if (!ctx->m_get_alive_property) return;
    CabbirdIl2CppObjectV1* exc = nullptr;
    CabbirdIl2CppObjectV1* prop = api->il2cpp_runtime_invoke(
        ctx->m_get_alive_property, reinterpret_cast<CabbirdIl2CppObjectV1*>(aliveData), nullptr, &exc);
    if (exc || !prop) return;
    float max_sp = 0.0f;
    CabbirdIl2CppObjectV1* boxed = api->il2cpp_runtime_invoke(ctx->m_get_max_sp, prop, nullptr, &exc);
    if (!exc && boxed) {
        void* unboxed = api->il2cpp_object_unbox(boxed);
        if (unboxed) max_sp = *reinterpret_cast<float*>(unboxed);
    }
    float sp = max_sp;
    uint8_t flag = 1;
    void* args[2] = {&sp, &flag};
    api->il2cpp_runtime_invoke(ctx->m_set_sp, prop, args, &exc);
}

// Clear one entity's skill cooldown via the game's own static helper.
bool clear_one(const CabbirdIl2CppApiV1* api, Ctx* ctx, uint64_t data) {
    if (!ptr_ok(data)) return false;
    void* args[1] = {reinterpret_cast<void*>(data)};
    CabbirdIl2CppObjectV1* exception = nullptr;
    api->il2cpp_runtime_invoke(ctx->m_clear_all, nullptr, args, &exception);
    fill_energy(api, ctx, data);
    return exception == nullptr;
}

// Fill the entity's skill charge (set_currentChargeCount = chargeMaxCount per skill).
void fill_charge(const CabbirdIl2CppApiV1* api, Ctx* ctx, uint64_t aliveData) {
    if (!ctx->m_get_skills || !ctx->m_set_current_charge || !ctx->f_charge_max) return;
    if (!ctx->m_get_skill_property) {
        ctx->m_get_skill_property = resolve_instance_method(api, aliveData, kMGetSkillProperty);
    }
    if (!ctx->m_get_skill_property) return;
    CabbirdIl2CppObjectV1* exc = nullptr;
    CabbirdIl2CppObjectV1* skillProp = api->il2cpp_runtime_invoke(
        ctx->m_get_skill_property, reinterpret_cast<CabbirdIl2CppObjectV1*>(aliveData), nullptr, &exc);
    if (exc || !skillProp) return;
    CabbirdIl2CppObjectV1* skills = api->il2cpp_runtime_invoke(ctx->m_get_skills, skillProp, nullptr, &exc);
    if (exc || !skills) return;
    // Use the managed collection contract instead of assuming List<T>/array offsets.
    cabbird::sdk::il2cpp::Context runtime(*api);
    auto* listClass = api->il2cpp_object_get_class(skills);
    const auto* getCount = runtime.FindMethodBySignature(listClass, "get_Count", {});
    const auto* getItem = runtime.FindMethodBySignature(listClass, "get_Item", {"System.Int32"});
    if (!getCount || !getItem ||
        runtime.TypeName(api->il2cpp_method_get_return_type(getCount)) != "System.Int32") return;
    auto itemType = runtime.TypeName(api->il2cpp_method_get_return_type(getItem));
    std::replace(itemType.begin(), itemType.end(), '/', '.');
    if (itemType != "Lens.Gameplay.Modules.BigWorld.SkillProperty.Skill") return;
    CabbirdIl2CppObjectV1* boxedCount = nullptr;
    if (!runtime.Invoke(getCount, skills, nullptr, &boxedCount) || !boxedCount) return;
    const auto* count = static_cast<const int32_t*>(api->il2cpp_object_unbox(boxedCount));
    if (!count || *count <= 0 || *count > 64) return;
    const int32_t size = *count;
    for (int32_t i = 0; i < size; ++i) {
        CabbirdIl2CppObjectV1* skill = nullptr;
        void* itemArgs[]{&i};
        if (!runtime.Invoke(getItem, skills, itemArgs, &skill) || !skill) continue;
        if (!ctx->m_get_cool_down) {
            CabbirdIl2CppClassV1* skill_klass = api->il2cpp_object_get_class(
                skill);
            if (skill_klass) {
                ctx->m_get_cool_down = api->il2cpp_class_get_method_from_name(skill_klass, kMGetCoolDown, 0);
            }
        }
        if (!ctx->m_get_cool_down) continue;
        CabbirdIl2CppObjectV1* coolDown = api->il2cpp_runtime_invoke(
            ctx->m_get_cool_down, skill, nullptr, &exc);
        if (exc || !coolDown) { exc = nullptr; continue; }
        int32_t cmax = 0;
        api->il2cpp_field_get_value(coolDown, ctx->f_charge_max, &cmax);
        int32_t value = cmax;
        void* args[1] = {&value};
        api->il2cpp_runtime_invoke(ctx->m_set_current_charge, coolDown, args, &exc);
        exc = nullptr;
    }
}

// Enumerate the entity source and fill the controlled character, heroes and the pet.
// Each target is identified by its data-class name, and the managed object address is
// the address of that data object.
// The entities the plugin works on.
//
// THE GAME'S OWN LIST OF THE LIVING CREATURES, NOT THE HOST'S LIST.
//
// The host publishes a list of the entities of the world, and it refuses to
// publish it once the game's own list has grown past a bound that has
// nothing to do with the entities: a List<T> keeps the array it grew to
// and never gives the space back, so a long session passes the bound and
// never comes back from it. The game keeps a list of the living entities of
// its own, and it is read here, so the plugin works with any host.
//
// The methods are resolved apart from the rest of the metadata, for the
// classes of the world are not loaded when the plugin starts.
bool ResolveEntities(const CabbirdIl2CppApiV1* api, Ctx* ctx) {
    cabbird::sdk::il2cpp::Context runtime(*api);
    // The first thing that is not there or is of another type is what the
    // log names, for a lookup that says nothing is a plugin that silently
    // clears nothing.
    const char* missing = nullptr;
    const auto found = [&missing](bool ok, const char* what) {
        if (!ok) missing = what;
        return ok;
    };
    auto* manager = runtime.FindClassAnyImage(kNs, "EntityManager");
    auto* handle = runtime.FindClassAnyImage(kNs, "EntityHandle");
    auto* entity = runtime.FindClassAnyImage(kNs, "Entity");
    if (found(manager && handle && entity, "EntityManager, EntityHandle or Entity")) {
        ctx->cls_entity_manager = manager;
        ctx->m_handle_valid = MethodReturning(runtime, handle, "IsValid", "System.Boolean");
        ctx->m_handle_entity = MethodReturning(runtime, handle, "get_entity", kTypeEntity);
        // The manager is a singleton and keeps itself in a static field of its
        // base.  The field is declared on the generic base, where its type is
        // the parameter of the base and not the manager, so what is checked
        // here is that the field is static; the value is checked against the
        // class of the manager when it is read.  The list of the entities is a
        // field of the manager itself.
        auto* instance = runtime.FindField(manager, "p_instance");
        ctx->f_manager_instance = instance && (api->il2cpp_field_get_flags(instance) & kFieldStatic)
            ? instance : nullptr;
        ctx->f_entity_list = ReferenceField(runtime, manager, "m_entityList", kTypeList);
        ctx->f_entity_data = ReferenceField(runtime, entity, "data", kTypeEntityData);
        found(ctx->m_handle_valid, "EntityHandle.IsValid");
        found(ctx->m_handle_entity, "EntityHandle.get_entity");
        found(ctx->f_manager_instance, "EntityManager.p_instance");
        found(ctx->f_entity_list, "EntityManager.m_entityList");
        found(ctx->f_entity_data, "Entity.data");
    }
    // The lookup is done again until it has found everything, so the fault is
    // said when it is not the one that was said the last time, and not ten
    // times a second.
    if (missing != ctx->entities_missing) {
        ctx->entities_missing = missing;
        if (missing) {
            const std::string_view arguments[]{missing};
            Log(*ctx, 2, ctx->text.Format("log.entities_missing",
                "No Skill Cooldown: the entity list of the game is not usable, {0} is missing or of another type",
                arguments));
        }
    }
    // The lookup walks every loaded image of the game, and it is done on the
    // thread of the game, so it is done once and not on every fill.  The
    // classes of the world are not loaded when the plugin starts, so the
    // lookup is done again until it has found them.
    if (missing) return false;
    ctx->entities_ok = true;
    return true;
}

// The data objects of the character, the heroes and the pets.
//
// The list of the manager holds every entity of the world, and the three
// classes that are the player's own are the ones the plugin works on.
void FindTargets(const CabbirdIl2CppApiV1* api, Ctx& ctx) {
    ctx.targets.clear();
    ctx.living = 0;
    if (!ctx.f_manager_instance || !ctx.f_entity_list) return;
    // The manager is torn down and made again on a change of the scene, so
    // the value of the slot is read every time and never kept.
    std::uintptr_t instance = 0;
    api->il2cpp_field_static_get_value(ctx.f_manager_instance, &instance);
    if (!instance) return;
    // The field is checked for what the lookup could not check: the value
    // is an object of the manager.  A value of another class would be read
    // as if its list of entities were at the place of the manager's.
    auto* instance_object = reinterpret_cast<CabbirdIl2CppObjectV1*>(instance);
    auto* instance_class = api->il2cpp_object_get_class(instance_object);
    if (!instance_class || !ctx.cls_entity_manager ||
        !api->il2cpp_class_is_assignable_from(ctx.cls_entity_manager, instance_class)) return;
    void* list = nullptr;
    api->il2cpp_field_get_value(instance_object, ctx.f_entity_list, &list);
    if (!list) return;
    cabbird::sdk::il2cpp::Context runtime(*api);
    auto* list_class = api->il2cpp_object_get_class(static_cast<CabbirdIl2CppObjectV1*>(list));
    if (!list_class) return;
    const auto* get_count = runtime.FindMethodBySignature(list_class, "get_Count", {});
    const auto* get_item = runtime.FindMethodBySignature(list_class, "get_Item", {"System.Int32"});
    if (!get_count || !get_item ||
        runtime.TypeName(api->il2cpp_method_get_return_type(get_count)) != "System.Int32" ||
        runtime.TypeName(api->il2cpp_method_get_return_type(get_item)) != kTypeHandle) return;
    CabbirdIl2CppObjectV1* boxed_count = nullptr;
    if (!runtime.Invoke(get_count, static_cast<CabbirdIl2CppObjectV1*>(list), nullptr, &boxed_count) ||
        !boxed_count) return;
    const auto* count = static_cast<const std::int32_t*>(api->il2cpp_object_unbox(boxed_count));
    if (!count || *count <= 0) return;
    ctx.living = static_cast<std::uint32_t>(*count);
    const std::int32_t size = *count > kMaximumLiving ? kMaximumLiving : *count;
    for (std::int32_t index = 0; index < size; ++index) {
        std::int32_t item_index = index;
        void* item_args[]{&item_index};
        CabbirdIl2CppObjectV1* handle = nullptr;
        if (!runtime.Invoke(get_item, static_cast<CabbirdIl2CppObjectV1*>(list), item_args, &handle) ||
            !handle) continue;
        // A handle that is not valid any more stands for a thing that is
        // gone, and its data is not there any more.
        bool valid{};
        if (!InvokeBool(api, ctx.m_handle_valid, handle, valid) || !valid) continue;
        CabbirdIl2CppObjectV1* entity = nullptr;
        if (!runtime.Invoke(ctx.m_handle_entity, handle, nullptr, &entity) || !entity) continue;
        void* data = nullptr;
        api->il2cpp_field_get_value(entity, ctx.f_entity_data, &data);
        if (!data) continue;
        const std::string name = ClassNameOf(api, static_cast<CabbirdIl2CppObjectV1*>(data));
        if (name != "PlayerData" && name != "HeroData" && name != "PetData") continue;
        ctx.targets.push_back(reinterpret_cast<std::uint64_t>(data));
    }
}

void fill_all_entities(const CabbirdIl2CppApiV1* api, Ctx* ctx) {
    ctx->filled = 0;
    ctx->cleared = 0;
    if (!ctx->entities_ok && !ResolveEntities(api, ctx)) {
        report(*ctx);
        return;
    }
    FindTargets(api, *ctx);
    for (const auto data : ctx->targets) {
        if (!ptr_ok(data)) continue;
        ++ctx->filled;
        if (clear_one(api, ctx, data)) ++ctx->cleared;
        fill_charge(api, ctx, data);
    }
    report(*ctx);
}

CabbirdStatusV1 CABBIRD_CALL runtime_tick(void* user, const CabbirdIl2CppApiV1* api) noexcept {
    try {
        Ctx* ctx = static_cast<Ctx*>(user);
        if (!ctx || !api) return Ok();
        if (api->struct_size < sizeof(*api) || api->api_version != 1 ||
            !api->il2cpp_class_get_methods || !api->il2cpp_method_get_name ||
            !api->il2cpp_method_get_param_count || !api->il2cpp_method_get_param ||
            !api->il2cpp_method_get_return_type || !api->il2cpp_class_get_parent ||
            !api->il2cpp_type_get_name || !api->il2cpp_free || !api->il2cpp_object_unbox ||
            !api->il2cpp_field_get_type || !api->il2cpp_field_get_flags ||
            !api->il2cpp_class_is_assignable_from)
            return {CABBIRD_STATUS_V1_UNAVAILABLE, 0, {}};

        if (!ctx->metadata_ok.load(std::memory_order_relaxed)) {
            if (!resolve_metadata(api, ctx)) return Ok();
        }
        if (ctx->enabled.load(std::memory_order_relaxed)) {
            // The fill walks every entity of the game, so it is done on an
            // interval and not on every frame.
            const auto now = std::chrono::steady_clock::now();
            if (now - ctx->last_fill >= std::chrono::milliseconds(kFillIntervalMilliseconds)) {
                ctx->last_fill = now;
                fill_all_entities(api, ctx);
            }
        }
        return Ok();
    } catch (...) { return {CABBIRD_STATUS_V1_FAILED, 0, {}}; }
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** context) {
    if (!host || !context) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {nullptr, 0}};
    Ctx* ctx = new (std::nothrow) Ctx(host);
    if (!ctx) return {CABBIRD_STATUS_V1_FAILED, 0, {nullptr, 0}};
    *context = ctx;

    const cabbird::sdk::Host services(host);
    ctx->core = services.Query<CabbirdCoreServiceV1>(CABBIRD_CORE_SERVICE_V1_ID,
                                                      CABBIRD_CORE_SERVICE_V1_VERSION).get();
    ctx->il2cpp = services.Query<CabbirdIl2CppServiceV1>(CABBIRD_IL2CPP_SERVICE_V1_ID,
                                                         CABBIRD_IL2CPP_SERVICE_V1_VERSION).get();
    return Ok();
}

CabbirdStatusV1 CABBIRD_CALL Start(void* context) {
    Ctx* ctx = static_cast<Ctx*>(context);
    if (ctx) ctx->enabled.store(true, std::memory_order_relaxed);
    return Ok();
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* context, uint32_t) {
    Ctx* ctx = static_cast<Ctx*>(context);
    if (ctx) ctx->enabled.store(false, std::memory_order_relaxed);
    return Ok();
}

void CABBIRD_CALL Unload(void* context) {
    delete static_cast<Ctx*>(context);
}

void CABBIRD_CALL Update(void* context, double /*delta_seconds*/) {
    try {
        Ctx* ctx = static_cast<Ctx*>(context);
        if (!ctx || !ctx->il2cpp || !ctx->il2cpp->with_runtime) return;

        const CabbirdStatusV1 st = ctx->il2cpp->with_runtime(ctx->il2cpp->user, runtime_tick, ctx);
        if (st.code != CABBIRD_STATUS_V1_OK) {
            if (ctx->logged_error != 100 + (int)st.code) {
                const std::string status = std::to_string(st.code);
                const std::string_view arguments[]{status};
                Log(*ctx, 2, ctx->text.Format("log.runtime_failed",
                    "No Skill Cooldown: runtime access failed ({0})", arguments));
                ctx->logged_error = 100 + (int)st.code;
            }
        }
    } catch (...) {}
}

void CABBIRD_CALL Draw(void* /*context*/, const CabbirdUiServiceV1* /*ui*/) {
    // No UI window: the effect follows the host's enable/disable of this plugin.
}

}  // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(
    CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor) ||
        descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR) {
        return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {nullptr, 0}};
    }
    *descriptor = {
        sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
        StringView("nekohiko.no-skill-cd"),
        StringView("No Skill Cooldown"),
        StringView("NEKONIKO"),
        StringView("1.0.1"),
        Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
