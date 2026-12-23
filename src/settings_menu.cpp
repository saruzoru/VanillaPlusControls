// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "settings_fields.h"
#include "tdm_builtin.h"
#include "keys.h"
#include "anim_packs.h"

#include <cctype>
#include <mutex>

namespace VPC::Settings
{
namespace
{
    struct Vec2 { float x, y; };
    struct Vec4 { float x, y, z, w; };
    struct Api {
        void* (*context)();
        void (*available)(Vec2*);
        float (*font)();
        float (*frameHeight)();
        void (*width)(float);
        void (*line)(float, float);
        void (*text)(const char*, const char*);
        void (*separator)(const char*);
        void (*space)();
        void (*wrap)(float);
        void (*popWrap)();
        void (*pushID)(const char*);
        void (*popID)();
        void (*align)();
        bool (*input)(const char*, const char*, char*, std::size_t, int, int (*)(void*), void*);
        bool (*checkbox)(const char*, bool*);
        bool (*slider)(const char*, float*, float, float, const char*, int);
        bool (*number)(const char*, int*, int, int, int);
        bool (*decimal)(const char*, float*, float, float, const char*, int);
        bool (*combo)(const char*, int*, const char* const*, int, int);
        bool (*button)(const char*, Vec2);
        bool (*select)(const char*, bool, int, Vec2);
        bool (*beginChild)(const char*, Vec2, int, int);
        void (*endChild)();
        bool (*header)(const char*, int);
        bool (*table)(const char*, int, int, Vec2, float);
        void (*column)(const char*, int, float, unsigned);
        bool (*nextColumn)();
        void (*endTable)();
        bool (*hovered)(int);
        bool (*focused)();
        bool (*tooltip)();
        void (*endTooltip)();
        void (*disable)(bool);
        void (*endDisable)();
        void (*scrollY)(float);
        bool (*swatch)(const char*, Vec4, int, Vec2);
    } ui{};

    Config edit{}, startup{};
    constexpr Config defaults{};
    int page = 0;
    char search[96]{};
    bool confirming = false, customKey = false;
    std::atomic_bool saving{ false };
    constexpr int kDefaultOpen = 1 << 5;
    constexpr int kNoSavedSettings = 1 << 4;
    constexpr int kStretch = 1 << 3;
    constexpr int kRowBackground = 1 << 6;

    float AvailableWidth()
    {
        Vec2 size{};
        ui.available(&size);
        return size.x;
    }

    void Text(const char* text) { ui.text(text, nullptr); }
    void Line() { ui.line(0, -1); }
    void Note(const char* text)
    {
        ui.wrap(0);
        Text(text);
        ui.popWrap();
    }

    template<class T>
    T& Value(Config& config, const FieldDesc& f)
    {
        return *reinterpret_cast<T*>(reinterpret_cast<std::uint8_t*>(&config) + f.offset);
    }
    template<class T>
    T Value(const Config& config, const FieldDesc& f)
    {
        return *reinterpret_cast<const T*>(reinterpret_cast<const std::uint8_t*>(&config) + f.offset);
    }

    const char* Unavailable(const FieldDesc& f)
    {
        const auto& ext = GetExternalMods();
        const auto g = f.group;

        if (ext.hasTDM && f.offset != offsetof(Config, aimAssist) && (g == Group::FacingDirection || g == Group::TurnSpeed || g == Group::Controller ||
            g == Group::LockControls || g == Group::SwitchTargets || g == Group::AimAssist || f.offset == offsetof(Config, tdmMode)))
            return "True Directional Movement handles this setting.";
        if (ext.hasSkyParkour && g == Group::Sliding) return "SkyParkour handles sliding.";
        if (!ext.hasSvimex && g == Group::DiveAndWeaponTransitions) return "Requires Svimex and Swimming Extensions.";
        if (ext.hasSvimex && f.offset == offsetof(Config, firstPersonSwimArms)) return "Svimex provides the swim strokes.";
        if (!ext.hasOAR && f.offset == offsetof(Config, drawnSwimAsSheathed)) return "Requires Open Animation Replacer.";
        if (ext.hasSinkOrSwim && f.offset == offsetof(Config, sinkOrSwim)) return "Sink or Swim handles wading.";

        if (ext.hasOAR && (f.offset == offsetof(Config, jumpSlideFix) || f.offset == offsetof(Config, customJumpLanding)))
            return "Open Animation Replacer handles this.";
        if (f.group == Group::CustomKeys && f.offset != offsetof(Config, customKeys) && !edit.customKeys)
            return "Turn on Use custom keys first.";
        if (f.offset == offsetof(Config, npcDodgeMinLevel) && edit.npcDodgeWho != 1) return "Only for Skilled fighters and bosses.";
        return nullptr;
    }

    template<std::size_t N>
    bool Choose(int& value, const char* const (&choices)[N], int first = 0)
    {
        int selected = value - first;
        if (!ui.combo("##value", &selected, choices, static_cast<int>(N), -1)) return false;
        value = first + selected;
        return true;
    }

    bool OffAt(const FieldDesc& f, float value)
    {
        static constexpr struct { std::size_t offset; float off; } kOff[] = {
            { offsetof(Config, blockPushback), 0.0f }, { offsetof(Config, dodgeLandingBuffer), 0.0f },
            { offsetof(Config, jumpInputBuffer), 0.0f }, { offsetof(Config, meleeMagnetismAngle), 0.0f },
            { offsetof(Config, swimTiltDegrees), 0.0f }, { offsetof(Config, holdBlendTime), 0.0f },
            { offsetof(Config, holdRaiseTime), 0.0f }, { offsetof(Config, bowRunArmSwing), 1.0f } };
        for (const auto& o : kOff) {
            if (o.offset == f.offset && std::abs(value - o.off) < 1e-4f) return true;
        }
        return false;
    }

    bool Integer(const FieldDesc& f)
    {
        auto& v = Value<int>(edit, f);
        static constexpr const char* modes[]{ "Automatic", "Off" };
        static constexpr const char* facing[]{ "Off", "Outside combat", "Always" };
        static constexpr const char* sneak[]{ "Tap to sneak", "Tap dodge, hold sneak" };
        static constexpr const char* slide[]{ "Never", "While held", "Always" };
        static constexpr const char* block[]{ "Off", "Always", "Moving backward" };
        static constexpr const char* mouse[]{ "Hold right to block", "Hold left to block", "Right only blocks" };
        static constexpr const char* attacks[]{ "Right hand only", "Every swing", "Power attacks only" };
        static constexpr const char* dodge[]{ "Sidestep", "Roll" };
        static constexpr const char* dodgers[]{ "Everyone", "Skilled fighters and bosses", "Bosses only" };
        static constexpr const char* aim[]{ "Off", "Homing" };
        static constexpr const char* jumps[]{ "Single", "Double", "Triple", "Four", "Five" };
        static constexpr const char* shapes[]{ "Dot", "Ring", "Triangle", "Diamond", "Brackets" };
        static constexpr const char* mouseSwitch[]{ "Flick", "Wheel" };
        switch (f.offset) {
        case offsetof(Config, tdmMode): return Choose(v, modes);
        case offsetof(Config, directionalDrawn):
        case offsetof(Config, directionalSheathed): return Choose(v, facing);
        case offsetof(Config, sneakStyle): return Choose(v, sneak);
        case offsetof(Config, npcDodgeWho): return Choose(v, dodgers);
        case offsetof(Config, npcDodgeMinLevel):
            ui.width(ui.font() * 6.0f);
            if (!ui.number("##level", &v, 1, 5, 0)) return false;
            v = std::clamp(v, static_cast<int>(f.minVal), static_cast<int>(f.maxVal));
            return true;
        case offsetof(Config, crouchSlideSneak): return Choose(v, slide);
        case offsetof(Config, dualWieldBlockMode):
        case offsetof(Config, unarmedBlockMode): return Choose(v, block);
        case offsetof(Config, dualWieldButtons): return Choose(v, mouse);
        case offsetof(Config, dualWieldAlternation): return Choose(v, attacks);
        case offsetof(Config, maxAirJumps): return Choose(v, jumps, 1);
        case offsetof(Config, targetLockMarkerShape): return Choose(v, shapes);
        case offsetof(Config, targetLockMouseMode): return Choose(v, mouseSwitch);
        case offsetof(Config, playerDodgeStyle):
        case offsetof(Config, npcDodgeStyle): {
            int style = v == 1 ? 1 : 2;
            if (!Choose(style, dodge, 1)) return false;
            v = style;
            return true;
        }
        case offsetof(Config, targetLockArrowAimType):
        case offsetof(Config, targetLockMissileAimType): {
            int type = v ? 1 : 0;
            if (!Choose(type, aim)) return false;
            v = type;
            return true;
        }
        case offsetof(Config, padDodge):
        case offsetof(Config, padLock):
        case offsetof(Config, padTargetLeft):
        case offsetof(Config, padTargetRight): {
            int sel = Keys::IsPadCode(v) ? v - Keys::kPadFirst + 1 : 0;
            if (!Choose(sel, Keys::kPadNames)) return false;
            v = sel == 0 ? 0 : Keys::kPadFirst + sel - 1;
            return true;
        }
        case offsetof(Config, keyDodge):
        case offsetof(Config, keyTargetLeft):
        case offsetof(Config, keyTargetRight):
        case offsetof(Config, keyZoomModifier): {
            ui.width(ui.font() * 6.0f);
            bool changed = false;
            if (ui.number("##code", &v, 1, 10, 0)) {
                v = std::clamp(v, 0, 265);
                changed = true;
            }
            Line();
            const char* name = v == 0 ? "None" : Keys::KeyName(v);
            Text(*name ? name : "Scan code");
            return changed;
        }
        case offsetof(Config, targetLockKey): {
            static constexpr const char* keys[]{ "Middle mouse", "Mouse 4", "Mouse 5", "Custom code" };
            int key = v >= 258 && v <= 260 ? v - 258 : 3;

            if (customKey) key = 3;
            bool changed = false;
            if (Choose(key, keys)) {
                customKey = key == 3;
                if (!customKey) { v = key + 258; changed = true; }
            }
            if (key == 3) {
                ui.width(-1);
                if (ui.number("##code", &v, 1, 10, 0)) {
                    v = std::clamp(v, 0, 512);
                    changed = true;
                }
            }
            return changed;
        }
        default: return false;
        }
    }

    const char* Format(Unit unit)
    {
        switch (unit) {
        case Unit::Multiplier: return "%.2fx";
        case Unit::Fraction: case Unit::Percent: return "%.0f%%";
        case Unit::Seconds: return "%.2f s";
        case Unit::Whole: return "%.0f";
        case Unit::Degrees: return "%.1f deg";
        case Unit::Speed: return "%.0f units/s";
        case Unit::Units: return "%.1f units";
        case Unit::TurnRate: return "%.0f deg/s";
        case Unit::PerSecond: return "%.1f /s";
        default: return "%.2f";
        }
    }

    bool Numeric(const FieldDesc& f)
    {
        auto& source = Value<float>(edit, f);
        const float scale = f.unit == Unit::Fraction ? 100.0f : 1.0f;
        auto v = source * scale;
        if (f.offset == offsetof(Config, subsequentPowerAttackDelay)) {
            bool repeat = source < f.maxVal;
            static float previous = 0.5f;
            if (ui.checkbox(repeat ? "On###repeat" : "Off###repeat", &repeat)) {
                if (!repeat) previous = source;
                source = repeat ? previous : f.maxVal;
                return true;
            }
            if (!repeat) return false;
            ui.width(-1);
            if (!ui.decimal("##value", &v, 0.1f, 1.0f, "%.2f s", 0) || !std::isfinite(v)) return false;
            source = std::clamp(v, f.minVal, f.maxVal);
            return true;
        }
        const char* format = Format(f.unit);
        if (OffAt(f, source)) format = "Off";
        if (f.offset == offsetof(Config, blockedStaggerTime) && source < 0.0f) format = "Game default";
        if (f.unit == Unit::TurnRate && source == 0.0f) format = "Default (360 deg/s)";
        if (f.offset == offsetof(Config, dodgeAfterimageHue) && ui.swatch) {
            const auto part = [&](float at) { return std::clamp(2.0f - std::abs(std::fmod(v / 60.0f - at + 9.0f, 6.0f) - 3.0f), 0.0f, 1.0f); };
            const float size = ui.frameHeight();
            ui.swatch("##color", Vec4{ part(0.0f), part(2.0f), part(4.0f), 1.0f }, 1 << 6 | 1 << 9, Vec2{ size * 1.5f, size });
            ui.line(0, -1);
            ui.width(-1);
        }
        const bool changed = ui.slider("##value", &v, f.minVal * scale, f.maxVal * scale, format, 0);
        if (!changed || !std::isfinite(v)) return false;
        source = std::clamp(v / scale, f.minVal, f.maxVal);
        return true;
    }

    void DrawAnimationPacks()
    {
        static std::vector<AnimPacks::Pack> s_list;
        static std::vector<int> s_on;
        static bool s_scanned = false, s_changed = false, s_failed = false;
        if (!s_scanned) {
            s_scanned = true;
            s_list = AnimPacks::List();
            s_on.clear();
            for (const auto& p : s_list) {
                std::size_t off = 0;
                for (const auto& d : p.submods) off += AnimPacks::SubmodDisabled(d) ? 1 : 0;
                s_on.push_back(off == 0 ? 1 : off == p.submods.size() ? 0 : 2);
            }
        }
        ui.separator("Vanilla Plus Controls animation packs");
        Note("Turn a pack off to play the game's own animation (or another mod's) instead. Restart Skyrim to apply. "
             "Saved in the pack folder as OAR's user.json, the same switch as in Open Animation Replacer's menu.");
        if (s_list.empty()) {
            Note("No Vanilla Plus Controls animation packs found.");
            return;
        }
        bool firstPersonShown = false;
        ui.separator("Third person");
        for (std::size_t i = 0; i < s_list.size(); ++i) {
            if (s_list[i].firstPerson && !firstPersonShown) {
                firstPersonShown = true;
                ui.separator("First person");
            }
            const std::string id = (s_list[i].firstPerson ? "1p_" : "3p_") + s_list[i].label;
            ui.pushID(id.c_str());
            bool on = s_on[i] != 0;
            const std::string label = s_on[i] == 2 ? s_list[i].label + " (some parts off)" : s_list[i].label;
            if (ui.checkbox(label.c_str(), &on)) {
                bool ok = true;
                for (const auto& d : s_list[i].submods) ok &= AnimPacks::SetSubmodDisabled(d, !on);
                if (ok) {
                    s_on[i] = on ? 1 : 0;
                    s_changed = true;
                    logger::info("Animation packs: {}{} turned {}", s_list[i].label, s_list[i].firstPerson ? " (1st person)" : "", on ? "on" : "off");
                } else {
                    s_failed = true;
                }
            }
            ui.popID();
        }
        if (s_failed) Note("Could not write user.json. Check file permissions.");
        if (s_changed) Note("Restart Skyrim to apply pack changes.");
    }

    void Help(const FieldDesc& f, const char* reason)
    {
        if (!ui.tooltip()) return;
        ui.wrap(ui.font() * 22.0f);
        Text(f.help);
        if (reason) Text(reason);
        if (f.kind == FieldKind::kFloat) {
            char buf[64]{};
            const float value = Value<float>(defaults, f) * (f.unit == Unit::Fraction ? 100.0f : 1.0f);
            std::snprintf(buf, sizeof buf, Format(f.unit), value);
            Text("Default"); Line();
            if (f.offset == offsetof(Config, subsequentPowerAttackDelay) && value == f.maxVal) Text("Off");
            else if (f.unit == Unit::TurnRate && value == 0.0f) Text("360 deg/s");
            else if (f.offset == offsetof(Config, blockedStaggerTime) && value < 0.0f) Text("Game duration");
            else Text(buf);
        }
        ui.popWrap();
        ui.endTooltip();
    }

    bool Row(const FieldDesc& f)
    {
        const char* reason = Unavailable(f);
        ui.pushID(f.key);
        ui.nextColumn();
        ui.align();
        Note(f.label);
        const bool hover = ui.hovered(0);
        ui.nextColumn();
        ui.disable(reason != nullptr);
        ui.width(-1);
        bool changed = false;
        switch (f.kind) {
        case FieldKind::kBool: {
            auto& v = Value<bool>(edit, f);
            changed = ui.checkbox(v ? "On###value" : "Off###value", &v);
            break;
        }
        case FieldKind::kFloat: changed = Numeric(f); break;
        case FieldKind::kInt: changed = Integer(f); break;
        case FieldKind::kText: {
            auto* buf = reinterpret_cast<char*>(reinterpret_cast<std::uint8_t*>(&edit) + f.offset);
            changed = ui.input("##value", "Plugin.esp|0xFormID", buf, static_cast<std::size_t>(f.maxVal), 0, nullptr, nullptr);
            break;
        }
        }
        const bool hint = hover || ui.hovered(0) || ui.focused();
        ui.endDisable();
        if (hint) Help(f, reason);
        ui.popID();
        return changed;
    }

    std::string Lower(std::string text)
    {
        for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }

    const char* Title(Page p) { return kPages[static_cast<int>(p)]; }
    std::string SearchText(const Category& cat, const FieldDesc& f)
    {
        std::string text = fmt::format("{} {} {} {} {}", Title(cat.page), cat.title, f.label, f.help, f.key);
        if (cat.id == Group::AttackTurning) text += " rotation steering yaw 1080";
        if (cat.id == Group::SneakButton || f.offset == offsetof(Config, sneakAttackMove)) text += " stealth crouch sneak";
        if (cat.id == Group::Controller) text += " gamepad thumbstick";
        if (cat.id == Group::CostAndProtection) text += " iframes i-frames";
        return Lower(std::move(text));
    }

    bool Matches(std::string_view text, std::string_view query)
    {
        while (!query.empty()) {
            const auto space = query.find(' ');
            if (!text.contains(query.substr(0, space))) return false;
            if (space == std::string_view::npos) break;
            query.remove_prefix(space + 1);
        }
        return true;
    }

    bool DrawGroup(const char* title, const std::vector<const FieldDesc*>& rows, const char* note = nullptr)
    {
        bool dirty = false;
        ui.space();
        if (ui.header(title, kDefaultOpen)) {
            ui.pushID(title);
            if (note) Note(note);
            if (ui.table("##rows", 2, kNoSavedSettings | kRowBackground, {}, 0)) {
                ui.column("Setting", kStretch, 0.51f, 0);
                ui.column("Value", kStretch, 0.49f, 0);
                for (const auto* f : rows) dirty |= Row(*f);
                ui.endTable();
            }
            ui.popID();
        }
        return dirty;
    }

    bool Quick(const char* title, std::initializer_list<std::size_t> members)
    {
        std::vector<const FieldDesc*> rows;
        for (const auto member : members)
            for (const auto& f : kFields)
                if (f.offset == member && !Unavailable(f)) rows.push_back(&f);
        return DrawGroup(title, rows);
    }

    const char* GroupNote(Group g)
    {
        switch (g) {
        case Group::Startup: return "Restart Skyrim after changing these settings.";
        case Group::MouseControls:
            switch (edit.dualWieldButtons) {
            case 1: return "Tap left to attack or hold it to block. Right attacks or bashes while blocking.";
            case 2: return "Left alternates attacks between hands. Right blocks.";
            default: return "Left attacks. Tap right for the off hand or hold it to block.";
            }
        case Group::AttackTurning:
            if (GetExternalMods().hasTDM) return "These settings apply to crouched melee. Standing turns use True Directional Movement.";
            return "Base speed applies to all three phases. Each multiplier changes one phase.";
        case Group::SneakButton:
            if (edit.dodgeEnabled && edit.sneakStyle == 1) return "Tap Sneak to dodge. Hold it to crouch.";
            break;
        default: break;
        }
        return nullptr;
    }

    struct Section {
        Category category;
        std::vector<std::pair<const FieldDesc*, std::string>> fields;
    };
    const auto& Sections()
    {
        static const auto sections = [] {
            std::vector<Section> result;
            for (const auto& cat : kCategories) {
                Section group{cat, {}};
                for (const auto& f : kFields)
                    if (cat.id == f.group) group.fields.emplace_back(&f, SearchText(cat, f));
                result.push_back(std::move(group));
            }
            return result;
        }();
        return sections;
    }

    bool DrawPage()
    {
        const auto selected = static_cast<Page>(page);
        auto query = Lower(search);
        if (query.find_first_not_of(' ') == std::string::npos) query.clear();
        const bool filtering = !query.empty();
        bool dirty = false;
        if (!filtering && selected == Page::QuickSettings) {
            dirty |= Quick("Basics", { offsetof(Config, enabled) });
            Note("Hover over a setting for details. Changes save automatically.");
            dirty |= Quick("Movement and dodge", { offsetof(Config, classicSprinting), offsetof(Config, exitSneakOnSprint),
                offsetof(Config, dodgeEnabled), offsetof(Config, playerDodgeStyle), offsetof(Config, sneakHoldTime),
                offsetof(Config, crouchSlide), offsetof(Config, allowSprintJump) });
            dirty |= Quick("Combat", { offsetof(Config, holdAttack), offsetof(Config, initialPowerAttackDelay),
                offsetof(Config, sneakAttackMove), offsetof(Config, attackTurnSmoothTime),
                offsetof(Config, attackCancelWithBlock), offsetof(Config, targetLockEnabled) });
        }
        bool found = false;
        std::string lastReason;
        for (const auto& group : Sections()) {
            const auto& cat = group.category;
            if (!filtering && (cat.page != selected || cat.id == Group::Basics)) continue;
            std::vector<const FieldDesc*> rows;
            for (const auto& [f, words] : group.fields)
                if (!filtering || Matches(words, query)) rows.push_back(f);
            if (rows.empty()) continue;
            found = true;
            const char* reason = Unavailable(*rows.front());
            if (!filtering && reason && std::ranges::all_of(rows, [](const auto* f) { return Unavailable(*f) != nullptr; })) {
                if (lastReason != reason) { Note(reason); lastReason = reason; }
                continue;
            }
            if (cat.id == Group::AttackTurning && !filtering) {
                const auto base = std::ranges::find_if(rows, [](auto* f) { return f->unit == Unit::TurnRate; });
                if (base != rows.end()) std::rotate(rows.begin(), base, base + 1);
            }
            const auto title = filtering ? fmt::format("{} / {}", Title(cat.page), cat.title) : std::string(cat.title);
            dirty |= DrawGroup(title.c_str(), rows, GroupNote(cat.id));
            if (cat.id == Group::AttackTurning && !filtering) {
                const float base = edit.attackBaseTurnDegPerSec > 0.5f ? edit.attackBaseTurnDegPerSec : 360.0f;
                Note(fmt::format("Windup {:.0f}   /   Swing {:.0f}   /   Recovery {:.0f} deg/s",
                    base * edit.attackStartRotationSpeedMult, base * edit.attackMidRotationSpeedMult,
                    base * edit.attackEndRotationSpeedMult).c_str());
            }
        }
        if (filtering && !found) Note("No matching settings. Try a shorter search.");
        if (!filtering && selected == Page::Packs) DrawAnimationPacks();
        if (!filtering && selected == Page::Advanced) {
            ui.separator("Defaults");
            if (!confirming) {
                if (ui.button("Reset all settings...", {})) confirming = true;
            } else {
                Note("Replace all menu settings with their defaults? This also saves the changes.");
                if (ui.button("Restore defaults", {})) {
                    for (const auto& f : kFields) {
                        if (f.group == Group::IniOnly || Unavailable(f)) continue;
                        switch (f.kind) {
                        case FieldKind::kBool: Value<bool>(edit, f) = Value<bool>(defaults, f); break;
                        case FieldKind::kInt: Value<int>(edit, f) = Value<int>(defaults, f); break;
                        case FieldKind::kFloat: Value<float>(edit, f) = Value<float>(defaults, f); break;
                        case FieldKind::kText:
                            std::memcpy(reinterpret_cast<std::uint8_t*>(&edit) + f.offset, reinterpret_cast<const std::uint8_t*>(&defaults) + f.offset,
                                static_cast<std::size_t>(f.maxVal));
                            break;
                        }
                    }
                    customKey = false;
                    dirty = true;
                    confirming = false;
                }
                Line();
                if (ui.button("Cancel", {})) confirming = false;
            }
        }
        return dirty;
    }

    std::mutex saveMutex;
    Config pending{};
    void QueueSave()
    {
        auto* tasks = SKSE::GetTaskInterface();
        if (!tasks) { g_lastSaveFailed = true; return; }
        {
            std::scoped_lock lock(saveMutex);
            pending = edit;
            if (saving.exchange(true)) return;
        }
        tasks->AddTask([] {
            Config snapshot;
            {
                std::scoped_lock lock(saveMutex);
                snapshot = pending;
                saving = false;
            }
            ApplySettings(snapshot);
        });
    }

    void SaveStatus()
    {
        if (saving) Text("Saving...");
        else if (g_lastSaveFailed) Text("Save failed");
        else if (const auto when = static_cast<std::time_t>(g_lastSaveTime.load())) {
            std::tm tm{};
            localtime_s(&tm, &when);
            char buf[24]{};
            std::strftime(buf, sizeof buf, "Saved %H:%M:%S", &tm);
            Text(buf);
        } else Text("Autosave on");
    }

    void __stdcall DrawMenuPanel()
    {
        if (!ui.context()) return;
        const auto em = ui.font();
        const auto width = AvailableWidth();
        const bool wide = width >= 36.0f * em;
        const bool compact = width < 26.0f * em;
        bool dirty = false;
        bool resetScroll = false;
        ui.separator("Vanilla Plus Controls");
        ui.width(std::max(em * 4, width - em * (compact ? 4.5f : 17.0f)));
        resetScroll |= ui.input("##find", "Search all settings", search, sizeof search, 0, nullptr, nullptr);
        if (*search) {
            Line();
            if (ui.button("Clear", {})) { search[0] = 0; resetScroll = true; }
        }
        if (!compact) Line();
        if (ui.button("Save to INI", {})) dirty = true;
        Line();
        SaveStatus();
        if (g_lastSaveFailed && !saving) Note("Could not write VanillaPlusControls.ini. Check file permissions and try Save to INI.");
        if (!edit.enabled) Note("Controls are off. Enable them in Quick settings.");
        if (startup.tdmMode != edit.tdmMode || startup.clipReplacer != edit.clipReplacer ||
            startup.poseEngine != edit.poseEngine || startup.equipTrace != edit.equipTrace ||
            startup.sinkOrSwim != edit.sinkOrSwim || startup.injectBehaviors != edit.injectBehaviors || (!startup.enabled && edit.enabled))
            Note("Restart Skyrim to finish applying startup changes.");
        ui.space();
        if (wide) {
            if (ui.beginChild("##pages", {em * 9.25f, 0}, 0, 0)) {
                for (int i = 0; i < static_cast<int>(std::size(kPages)); ++i) {
                    if (ui.select(kPages[i], !*search && i == page, 0, {0, ui.frameHeight()})) {
                        page = i;
                        search[0] = 0;
                        resetScroll = true;
                    }
                }
            }
            ui.endChild();
            Line();
        } else if (!*search) {
            ui.width(-1);
            resetScroll |= Choose(page, kPages);
        }
        if (resetScroll) { confirming = false; customKey = false; }
        if (ui.beginChild("##options", {}, 0, 0)) {
            if (resetScroll) ui.scrollY(0);
            if (*search) ui.separator("Search results");
            else if (wide) ui.separator(kPages[page]);
            dirty |= DrawPage();
        }
        ui.endChild();
        if (dirty) QueueSave();
    }
}
}

namespace VPC
{
    namespace
    {
        struct MarkerVec2 { float x, y; };
        using FnForeground = void* (*)();
        using FnCircleFilled = void (*)(void*, MarkerVec2, float, std::uint32_t, int);
        using FnCircle = void (*)(void*, MarkerVec2, float, std::uint32_t, int, float);
        using FnGetIO = std::uint8_t* (*)();
        using FnTriFilled = void (*)(void*, MarkerVec2, MarkerVec2, MarkerVec2, std::uint32_t);
        using FnTri = void (*)(void*, MarkerVec2, MarkerVec2, MarkerVec2, std::uint32_t, float);
        using FnQuadFilled = void (*)(void*, MarkerVec2, MarkerVec2, MarkerVec2, MarkerVec2, std::uint32_t);
        using FnQuad = void (*)(void*, MarkerVec2, MarkerVec2, MarkerVec2, MarkerVec2, std::uint32_t, float);
        using FnLine = void (*)(void*, MarkerVec2, MarkerVec2, std::uint32_t, float);
        FnForeground g_fg{ nullptr };
        FnCircleFilled g_circleFilled{ nullptr };
        FnCircle g_circle{ nullptr };
        FnGetIO g_getIO{ nullptr };
        FnTriFilled g_triFilled{ nullptr };
        FnTri g_tri{ nullptr };
        FnQuadFilled g_quadFilled{ nullptr };
        FnQuad g_quad{ nullptr };
        FnLine g_lineFn{ nullptr };

        constexpr std::uint32_t Rgba(std::uint32_t r, std::uint32_t g, std::uint32_t b, std::uint32_t a)
        {
            return (a << 24) | (b << 16) | (g << 8) | r;
        }

        void __stdcall DrawLockMarker()
        {
            float x = 0.0f, y = 0.0f;
            if (!g_fg || !g_circleFilled || !g_circle || !g_getIO || !TDMBuiltin::GetLockMarker(x, y)) return;
            if (auto* ui = RE::UI::GetSingleton(); !ui || ui->GameIsPaused()) return;
            const auto* io = g_getIO();
            auto* dl = g_fg();
            if (!io || !dl) return;
            const MarkerVec2 size = *reinterpret_cast<const MarkerVec2*>(io + 8);
            if (size.x <= 0.0f || size.y <= 0.0f) return;
            const auto& cfg = GetConfig();
            const float s = std::clamp(cfg.targetLockMarkerSize, 0.5f, 2.0f) * size.y / 1080.0f;
            const float op = std::clamp(cfg.targetLockMarkerOpacity, 0.1f, 1.0f);
            auto col = [op](std::uint32_t r, std::uint32_t g, std::uint32_t b, float a) {
                return Rgba(r, g, b, static_cast<std::uint32_t>(std::clamp(a * op, 0.0f, 255.0f)));
            };
            const MarkerVec2 c{ x * size.x, y * size.y };
            auto at = [&](float dx, float dy) { return MarkerVec2{ c.x + dx * s, c.y + dy * s }; };
            switch (cfg.targetLockMarkerShape) {
            case 1:
                g_circleFilled(dl, c, 9.0f * s, col(255, 255, 255, 30.0f), 24);
                g_circle(dl, c, 9.0f * s, col(255, 250, 235, 230.0f), 32, 2.0f * s);
                break;
            case 2:
                if (!g_triFilled || !g_tri) return;
                g_triFilled(dl, at(-7.0f, -5.0f), at(7.0f, -5.0f), at(0.0f, 7.0f), col(255, 255, 255, 220.0f));
                g_tri(dl, at(-9.5f, -6.5f), at(9.5f, -6.5f), at(0.0f, 9.5f), col(255, 250, 235, 110.0f), 1.5f * s);
                break;
            case 3:
                if (!g_quadFilled || !g_quad) return;
                g_quadFilled(dl, at(0.0f, -7.0f), at(7.0f, 0.0f), at(0.0f, 7.0f), at(-7.0f, 0.0f), col(255, 255, 255, 220.0f));
                g_quad(dl, at(0.0f, -10.0f), at(10.0f, 0.0f), at(0.0f, 10.0f), at(-10.0f, 0.0f), col(255, 250, 235, 110.0f), 1.5f * s);
                break;
            case 4:
                if (!g_lineFn) return;
                for (const float sx : { -1.0f, 1.0f }) {
                    for (const float sy : { -1.0f, 1.0f }) {
                        g_lineFn(dl, at(12.0f * sx, 12.0f * sy), at(6.0f * sx, 12.0f * sy), col(255, 250, 235, 230.0f), 2.0f * s);
                        g_lineFn(dl, at(12.0f * sx, 12.0f * sy), at(12.0f * sx, 6.0f * sy), col(255, 250, 235, 230.0f), 2.0f * s);
                    }
                }
                g_circleFilled(dl, c, 2.0f * s, col(255, 255, 255, 200.0f), 12);
                break;
            default:
                g_circleFilled(dl, c, 9.0f * s, col(255, 255, 255, 40.0f), 24);
                g_circle(dl, c, 11.0f * s, col(255, 250, 235, 150.0f), 32, 1.5f * s);
                g_circleFilled(dl, c, 4.0f * s, col(255, 255, 255, 235.0f), 16);
                break;
            }
        }

        void InstallLockMarker(HMODULE m)
        {
            using FnRegisterHud = std::int64_t (*)(void (__stdcall*)());
            auto reg = reinterpret_cast<FnRegisterHud>(::GetProcAddress(m, "RegisterHudElement"));
            g_fg = reinterpret_cast<FnForeground>(::GetProcAddress(m, "igGetForegroundDrawList_Nil"));
            g_circleFilled = reinterpret_cast<FnCircleFilled>(::GetProcAddress(m, "ImDrawList_AddCircleFilled"));
            g_circle = reinterpret_cast<FnCircle>(::GetProcAddress(m, "ImDrawList_AddCircle"));
            g_getIO = reinterpret_cast<FnGetIO>(::GetProcAddress(m, "igGetIO"));
            g_triFilled = reinterpret_cast<FnTriFilled>(::GetProcAddress(m, "ImDrawList_AddTriangleFilled"));
            g_tri = reinterpret_cast<FnTri>(::GetProcAddress(m, "ImDrawList_AddTriangle"));
            g_quadFilled = reinterpret_cast<FnQuadFilled>(::GetProcAddress(m, "ImDrawList_AddQuadFilled"));
            g_quad = reinterpret_cast<FnQuad>(::GetProcAddress(m, "ImDrawList_AddQuad"));
            g_lineFn = reinterpret_cast<FnLine>(::GetProcAddress(m, "ImDrawList_AddLine"));
            if (!reg || !g_fg || !g_circleFilled || !g_circle || !g_getIO) {
                logger::warn("Lock-on marker unavailable: SKSE Menu Framework has no HUD element / draw-list exports");
                return;
            }
            reg(&DrawLockMarker);
            logger::info("Lock-on marker registered as an SKSE Menu Framework HUD element");
        }
    }

    void InstallMenu()
    {
        using namespace Settings;
        auto m = ::GetModuleHandleW(L"SKSEMenuFramework.dll");
        if (!m) return;
        if (GetExternalMods().UseBuiltinTDM()) InstallLockMarker(m);
        using AddSection = void (*)(const char*, void (__stdcall*)());
        auto add = reinterpret_cast<AddSection>(::GetProcAddress(m, "AddSectionItem"));
        auto load = [&]<typename T>(T& fn, const char* name) {
            fn = reinterpret_cast<T>(::GetProcAddress(m, name));
            if (!fn) logger::warn("Missing settings menu export {}", name);
            return fn != nullptr;
        };
        if (!add ||
            !load(ui.context, "igGetCurrentContext") ||
            !load(ui.available, "igGetContentRegionAvail") ||
            !load(ui.font, "igGetFontSize") ||
            !load(ui.frameHeight, "igGetFrameHeight") ||
            !load(ui.width, "igSetNextItemWidth") ||
            !load(ui.line, "igSameLine") ||
            !load(ui.text, "igTextUnformatted") ||
            !load(ui.separator, "igSeparatorText") ||
            !load(ui.space, "igSpacing") ||
            !load(ui.wrap, "igPushTextWrapPos") ||
            !load(ui.popWrap, "igPopTextWrapPos") ||
            !load(ui.pushID, "igPushID_Str") ||
            !load(ui.popID, "igPopID") ||
            !load(ui.align, "igAlignTextToFramePadding") ||
            !load(ui.input, "igInputTextWithHint") ||
            !load(ui.checkbox, "igCheckbox") ||
            !load(ui.slider, "igSliderFloat") ||
            !load(ui.number, "igInputInt") ||
            !load(ui.decimal, "igInputFloat") ||
            !load(ui.combo, "igCombo_Str_arr") ||
            !load(ui.button, "igButton") ||
            !load(ui.select, "igSelectable_Bool") ||
            !load(ui.beginChild, "igBeginChild_Str") ||
            !load(ui.endChild, "igEndChild") ||
            !load(ui.header, "igCollapsingHeader_TreeNodeFlags") ||
            !load(ui.table, "igBeginTable") ||
            !load(ui.column, "igTableSetupColumn") ||
            !load(ui.nextColumn, "igTableNextColumn") ||
            !load(ui.endTable, "igEndTable") ||
            !load(ui.hovered, "igIsItemHovered") ||
            !load(ui.focused, "igIsItemFocused") ||
            !load(ui.tooltip, "igBeginTooltip") ||
            !load(ui.endTooltip, "igEndTooltip") ||
            !load(ui.disable, "igBeginDisabled") ||
            !load(ui.endDisable, "igEndDisabled") ||
            !load(ui.scrollY, "igSetScrollY_Float")) {
            logger::warn("F1 controls unavailable. Use VanillaPlusControls.ini");
            return;
        }
        ui.swatch = reinterpret_cast<decltype(ui.swatch)>(::GetProcAddress(m, "igColorButton"));
        edit = startup = GetConfig();
        add("Vanilla Plus Controls/Settings", &DrawMenuPanel);
        logger::info("Registered F1 settings menu with SKSEMenuFramework");
    }
}
