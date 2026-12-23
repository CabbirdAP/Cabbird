// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "cabbird/plugin_support/world_hud.hpp"
#include <atomic>
#include <cstdint>
#include <map>

namespace egg_hud {
struct Choices {
    std::map<int, std::string> species;
};

class Options {
    using Json = cabbird::plugins::Json;
    using Localizer = cabbird::sdk::Localizer;
    struct Label { const char* key; const char* english; };
    static constexpr Label names[]{
        {"egg.bloom", "Bloom Egg"}, {"egg.blaze", "Blaze Egg"}, {"egg.sapphire", "Sapphire Egg"},
        {"egg.snow", "Snow Egg"}, {"egg.wind", "Windwing Egg"}, {"egg.thunder", "Thunder Egg"},
    };
    static constexpr Label filters[]{
        {"filter.bloom", "Bloom · Fox Cub"}, {"filter.blaze", "Blaze · Fire Whelp"},
        {"filter.sapphire", "Sapphire · Whelp"}, {"filter.snow", "Snow · Snowball"},
        {"filter.wind", "Windwing · Hippogriff"}, {"filter.thunder", "Thunder · Mantis"},
    };
    static constexpr Label elements[]{
        {"element.fire", "Fire"}, {"element.water", "Water"}, {"element.ice", "Ice"},
        {"element.wind", "Wind"}, {"element.wood", "Wood"}, {"element.earth", "Earth"},
        {"element.thunder", "Thunder"}, {"element.light", "Light"}, {"element.dark", "Dark"},
    };
    static constexpr Label regions[]{
        {"region.enzan", "Ordinary Enzan Egg"}, {"region.enzan_rare", "Rare Enzan Egg"},
        {"region.fertile", "Ordinary Fertile Egg"}, {"region.fertile_rare", "Rare Fertile Egg"},
    };
    static constexpr int rareRegion = 1 << 1;

    // Text is fixed during Load. Only the Render thread updates the measured widths.
    struct Control {
        std::string text;
        float scale{-1}, width{};
        operator std::string_view() const noexcept { return text; }
    };
    struct Group { std::string title; Control all; };
    Control range_, font_, icons_, iconsShort_, names_, namesShort_, debug_, debugShort_;
    Control advanced_, advancedShort_, lock_, lockShort_, nextEgg_, all_, clear_, high_;
    Group specialGroup_, elementGroup_, regionGroup_, speciesGroup_;
    std::array<std::string, std::size(names)> eggNames_;
    std::array<std::string, std::size(elements)> elementNames_;
    std::array<std::string, std::size(regions)> regionNames_;
    std::array<Control, std::size(filters)> specialButtons_;
    std::array<Control, std::size(elements)> elementButtons_;
    std::array<Control, 2> regionButtons_;

    // The SDK exposes the outer width. Estimate margins and control sizes from the UI font.
    struct Layout {
        const CabbirdUiServiceV1& ui;
        float width{430}, scale{}, room{}, gap{};
        bool buttons{};

        explicit Layout(const CabbirdUiServiceV1& service) : ui(service) {
            float height{}, tw{}, th{};
            if (ui.get_window_size) ui.get_window_size(ui.user, &width, &height);
            ui.overlay_measure_text(ui.user, cabbird::sdk::StringView("M"), 0, &tw, &th);
            scale = th / 13.f;
            room = width - 24.f - std::ceil(10.f * scale);
            gap = std::round(8.f * scale / 3.f);
            buttons = ui.struct_size >= offsetof(CabbirdUiServiceV1, button_selected) + sizeof(ui.button_selected)
                && ui.button_selected;
        }
        float Measure(std::string_view label) const {
            float tw{}, th{};
            ui.overlay_measure_text(ui.user, cabbird::sdk::StringView(label.substr(0, label.find("##"))), 0, &tw, &th);
            return std::ceil(tw);
        }
        float Measure(Control& label) const {
            if (label.scale != scale) {
                label.width = Measure(label.text);
                label.scale = scale;
            }
            return label.width;
        }
        float ToggleWidth(Control& label) const { return Measure(label) + std::ceil(48.f * scale); }
        float ButtonWidth(auto& label) const { return Measure(label) + std::ceil(20.f * scale); }
    };

public:
    static constexpr int allRare = (1 << std::size(filters)) - 1;
    static constexpr int allElement = (1 << std::size(elements)) - 1;
    static constexpr int allRegion = 3;
    static constexpr float maxRange = 50000.f;
    // Species bits follow the item IDs, with the unused 551125 slot excluded.
    static constexpr std::uint64_t allSpecies = ((1ULL << 37) - 1) & ~(1ULL << 25);

    struct Settings {
        int advanced{}, lock{};
        int rare{allRare}, element{allElement}, region{allRegion};
        std::uint64_t species{allSpecies};
        bool operator==(const Settings&) const = default;
    };

    std::string_view Name(int index) const { return eggNames_[index]; }
    std::string_view ElementName(int index) const { return elementNames_[index]; }
    std::string_view RegionName(int index) const { return regionNames_[index]; }

    void PrepareLabels(const Localizer& text) {
        using cabbird::plugins::Format;
        range_ = {text.Text("range.label", "Range (m)")};
        font_ = {text.Text("font.label", "Label size (%)")};
        icons_ = {text.Text("icons.label", "Show portraits and egg icons")};
        iconsShort_ = {text.Text("icons.short", "Icons")};
        names_ = {text.Text("names.label", "Show egg names")};
        namesShort_ = {text.Text("names.short", "Names")};
        debug_ = {text.Text("debug.label", "Log scan results")};
        debugShort_ = {text.Text("debug.short", "Log")};
        advanced_ = {text.Text("settings.advanced", "Advanced filters")};
        advancedShort_ = {text.Text("settings.advanced_short", "Filter")};
        lock_ = {text.Text("settings.lock", "Show nearest only")};
        lockShort_ = {text.Text("settings.lock_short", "Near")};
        nextEgg_ = {text.Text("action.next", "Next egg")};
        all_ = {text.Text("action.all", "Select all")};
        clear_ = {text.Text("action.clear", "Clear")};
        high_ = {text.Text("action.rare", "High rarity")};
        const auto all = text.Text("action.group", "All");
        specialGroup_ = {text.Text("filter.rare", "Special eggs"), {all + "##rare"}};
        elementGroup_ = {text.Text("filter.common", "Common eggs"), {all + "##element"}};
        regionGroup_ = {text.Text("filter.region", "Regional eggs"), {all + "##region"}};
        speciesGroup_ = {text.Text("filter.species", "Species eggs"), {all + "##species"}};
        for (std::size_t i{}; i < std::size(names); ++i) {
            eggNames_[i] = text.Text(names[i].key, names[i].english);
            specialButtons_[i] = {text.Text(filters[i].key, filters[i].english)};
        }
        for (std::size_t i{}; i < std::size(elements); ++i) {
            elementButtons_[i] = {text.Text(elements[i].key, elements[i].english)};
            elementNames_[i] = Format(text, "egg.element", "Common Egg · {0}", {elementButtons_[i].text});
        }
        for (std::size_t i{}; i < std::size(regions); ++i)
            regionNames_[i] = text.Text(regions[i].key, regions[i].english);
        regionButtons_[0] = {text.Text("region.normal", "Normal")};
        regionButtons_[1] = {text.Text("region.rare", "Rare")};
    }
    static std::string SpeciesName(const Localizer& text, std::string_view name) {
        // Inventory names already include these in-game suffixes. Some spawners supply just a species.
        if (name.empty() || name.ends_with("\u86cb") || name.ends_with("\u30bf\u30de\u30b4") ||
            name.ends_with("\u5375") || name.ends_with(" Egg")) return std::string(name);
        return cabbird::plugins::Format(text, "egg.species", "{0} Egg", {name});
    }

    static void ExtendSchema(Json& schema) {
        auto& fields = schema["properties"];
        for (const auto key : {"advanced", "lock_nearest", "special_only"})
            fields[key] = cabbird::plugins::ToggleSchema();
        const auto mask = [](std::uint64_t maximum) {
            return Json{{"type", "integer"}, {"minimum", 0}, {"maximum", maximum}};
        };
        fields["egg_mask"] = mask(127);
        fields["egg_mask_v2"] = mask(511);
        fields["rare_mask"] = mask(allRare);
        fields["element_mask"] = mask(allElement);
        fields["region_mask"] = mask(7);
        fields["region_mask_v2"] = mask(15);
        fields["species_mask"] = mask(allSpecies);
    }
    void LoadSettings(const Json& value) {
        using cabbird::plugins::Toggle;
        // Packed selections used bit 6 for every non-special egg before the two groups split out.
        const int legacy = value.value("egg_mask", 127);
        const int mask = value.value("egg_mask_v2", legacy & 64 ? legacy | 384 : legacy);
        // Either region can contribute each of the two shared selections.
        int region = value.value("region_mask", mask & 64 ? allRegion : 0);
        if (const auto it = value.find("region_mask_v2"); it != value.end()) {
            region = it->get<int>();
            region |= region >> 2;
        }
        Settings settings{value.value("advanced", 0), value.value("lock_nearest", 0),
                          value.value("rare_mask", mask & allRare),
                          value.value("element_mask", mask & (1 << 7) ? allElement : 0),
                          region & allRegion,
                          value.value("species_mask", mask & (1 << 8) ? allSpecies : std::uint64_t{})};
        if (value.value("special_only", 0) == 1) {
            settings.element = 0;
            settings.region &= rareRegion;
            settings.species = 0;
        }
        if (Toggle(settings.advanced) && Toggle(settings.lock) &&
            !(settings.rare & ~allRare) && !(settings.element & ~allElement) &&
            !(settings.region & ~allRegion) && !(settings.species & ~allSpecies)) settings_.store(settings);
    }
    void SaveSettings(Json& value) const {
        const auto settings = Snapshot();
        value["advanced"] = settings.advanced;
        value["lock_nearest"] = settings.lock;
        value.erase("special_only");
        value.erase("egg_mask");
        value.erase("egg_mask_v2");
        value.erase("region_mask_v2");
        value["rare_mask"] = settings.rare;
        value["element_mask"] = settings.element;
        value["region_mask"] = settings.region;
        value["species_mask"] = settings.species;
    }

    Settings Snapshot() const noexcept { return settings_.load(); }
    bool TakeNext() noexcept { return next_.exchange(false); }

    bool DrawControls(const CabbirdUiServiceV1& ui, const Localizer&, bool hasIcons, float& range, float& font,
                      int& icons, int& showNames, int& debug, bool canAdvance, const Choices& choices) {
        using cabbird::sdk::StringView;
        const Layout layout(ui);
        const auto slider = [&](Control& label, std::string_view id, float& value, float low, float high) {
            // Sliders consume 65% of the body. Move long labels onto their own line.
            const bool separate = ui.text_wrapped && ui.set_next_item_width &&
                layout.Measure(label) + std::ceil(18.f * layout.scale) > (layout.width - 24.f) * 0.35f;
            if (separate) {
                ui.text_wrapped(ui.user, StringView(label));
                ui.set_next_item_width(ui.user, -1.f);
            }
            return ui.slider_float(ui.user, separate ? StringView(id) : StringView(label), &value, low, high) != 0;
        };
        bool changed = slider(range_, "##egg-range", range, 50.f, maxRange);
        changed |= slider(font_, "##egg-font", font, 75.f, 220.f);
        const auto fits = [&](Control& icon, Control& name) {
            return layout.ToggleWidth(name) + (hasIcons ? layout.ToggleWidth(icon) + 8 * layout.scale : 0) <= layout.room;
        };
        const bool full = fits(icons_, names_);
        auto& icon = full ? icons_ : iconsShort_;
        auto& name = full ? names_ : namesShort_;
        const bool pair = hasIcons && ui.same_line;
        const bool inlinePair = pair && (full || fits(icon, name));
        if (pair && !inlinePair && layout.buttons) {
            const float half = std::floor((layout.room - layout.gap) / 2);
            if (ui.button_selected(ui.user, StringView(icon), half, 0, icons, 1)) { icons ^= 1; changed = true; }
            ui.same_line(ui.user, 0, layout.gap);
            if (ui.button_selected(ui.user, StringView(name), half, 0, showNames, 1)) { showNames ^= 1; changed = true; }
        } else {
            if (hasIcons) changed |= ui.checkbox(ui.user, StringView(icon), &icons) != 0;
            if (inlinePair) ui.same_line(ui.user, 0, -1);
            changed |= ui.checkbox(ui.user, StringView(name), &showNames) != 0;
        }
        const auto fit = [&](Control& label, Control& compact) -> Control& {
            return layout.ToggleWidth(label) > layout.room ? compact : label;
        };
        changed |= ui.checkbox(ui.user, StringView(fit(debug_, debugShort_)), &debug) != 0;
        const auto before = Snapshot();
        auto settings = before;
        if (ui.separator) ui.separator(ui.user);
        ui.checkbox(ui.user, StringView(fit(advanced_, advancedShort_)), &settings.advanced);
        if (settings.advanced) {
            auto& lock = fit(lock_, lockShort_);
            ui.checkbox(ui.user, StringView(lock), &settings.lock);
            if (settings.lock && (ui.button_enabled || (canAdvance && ui.button))) {
                if (ui.same_line && layout.ToggleWidth(lock) + 8 * layout.scale + layout.ButtonWidth(nextEgg_) <= layout.room)
                    ui.same_line(ui.user, 0, -1);
                if (ui.button_enabled ? ui.button_enabled(ui.user, StringView(nextEgg_), 0, 0, canAdvance)
                                      : ui.button(ui.user, StringView(nextEgg_), 0, 0)) next_.store(true);
            }
            DrawGroups(layout, choices, settings);
        }
        if (settings == before) return changed;
        settings_.store(settings);
        return true;
    }

private:
    void DrawGroups(const Layout& layout, const Choices& choices, Settings& settings) {
        using cabbird::sdk::StringView;
        const auto& ui = layout.ui;
        float used{};
        const auto item = [&](auto& label, int selected = -1) {
            if (selected >= 0 && !layout.buttons) return ui.checkbox(ui.user, StringView(label), &selected);
            const float button = layout.ButtonWidth(label);
            if (used > 0 && ui.same_line && used + layout.gap + button <= layout.room) {
                ui.same_line(ui.user, 0, layout.gap);
                used += layout.gap;
            } else used = 0;
            used += button;
            const float size = button > layout.room ? -1.f : 0.f;
            if (selected < 0) return ui.button(ui.user, StringView(label), size, 0);
            return ui.button_selected(ui.user, StringView(label), size, 0, selected, 1);
        };
        if (ui.button) {
            if (item(all_)) settings = {settings.advanced, settings.lock};
            if (item(clear_)) settings = {settings.advanced, settings.lock, 0, 0, 0, 0};
            if (item(high_)) settings = {settings.advanced, settings.lock, allRare, 0, rareRegion, 0};
        }
        const auto group = [&](Group& labels, auto& mask, auto full, auto visible) {
            if (ui.text_wrapped) ui.text_wrapped(ui.user, StringView(labels.title));
            else if (ui.text) ui.text(ui.user, StringView(labels.title));
            used = 0;
            // Select all includes species not present on this map.
            const bool checked = visible ? (mask & visible) == visible : mask == full;
            if (item(labels.all, checked)) mask = checked ? 0 : full;
        };
        const auto fixed = [&](Group& labels, auto& buttons, int& mask, int full) {
            group(labels, mask, full, full);
            int bit = 1;
            for (auto& label : buttons) {
                if (item(label, (mask & bit) != 0)) mask ^= bit;
                bit <<= 1;
            }
        };
        fixed(specialGroup_, specialButtons_, settings.rare, allRare);
        fixed(elementGroup_, elementButtons_, settings.element, allElement);
        fixed(regionGroup_, regionButtons_, settings.region, allRegion);
        std::uint64_t visible{};
        for (const auto& entry : choices.species) visible |= 1ULL << entry.first;
        group(speciesGroup_, settings.species, allSpecies, visible);
        for (const auto& [index, label] : choices.species) {
            const auto bit = 1ULL << index;
            if (item(label, (settings.species & bit) != 0)) settings.species ^= bit;
        }
    }

    std::atomic<Settings> settings_{Settings{}};
    std::atomic_bool next_{};
};
} // namespace egg_hud
