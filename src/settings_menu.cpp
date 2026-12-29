// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "settings_fields.h"
#include "tdm_builtin.h"
#include "keys.h"
#include "custom_keys.h"
#include "anim_packs.h"
#include "attack_compat.h"
#include "pack_order.h"
#include "plain_jumps.h"
#include "mounted_first_person.h"
#include "beast_first_person.h"
#include "inject/behavior_inject.h"

#include <cctype>
#include <fstream>
#include <unordered_map>
#include <mutex>

namespace VPC::Settings
{
namespace
{
    std::unordered_map<std::string, std::string> translations;

    void LoadTranslations()
    {
        std::ifstream in("Data/SKSE/Plugins/VanillaPlusControls_Translations.txt", std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            if (line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto tab = line.find('\t');
            if (!tab || tab == std::string::npos || tab + 1 == line.size() || line[0] == '#' ||
                line.size() > 8192 || line.find('\0') != std::string::npos || line.find('\t', tab + 1) != std::string::npos ||
                line.find("##", tab + 1) != std::string::npos ||
                !::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), static_cast<int>(line.size()), nullptr, 0)) continue;
            if (line.compare(0, tab, line, tab + 1, std::string::npos) != 0)
                translations.insert_or_assign(line.substr(0, tab), line.substr(tab + 1));
        }
        logger::info("F1 translations: {} overrides", translations.size());
    }

    const char* Tr(const char* source)
    {
        if (!source || translations.empty()) return source;
        const auto found = translations.find(source);
        return found == translations.end() ? source : found->second.c_str();
    }

    const char* SliderLabel(const char* source)
    {
        const auto* label = Tr(source);
        return std::strchr(label, '%') ? source : label;
    }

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
        bool (*tooltip)();
        void (*endTooltip)();
        void (*disable)(bool);
        void (*endDisable)();
        void (*scrollY)(float);
        bool (*swatch)(const char*, Vec4, int, Vec2);
        void (*headers)();
    } ui{};

    Config edit{}, startup{};
    constexpr Config defaults{};
    int page = 0;
    char search[96]{};
    bool confirming = false;
    std::size_t capturing = 0;
    int clickWait = 0;
    std::atomic_bool saving{ false };
    constexpr int kDefaultOpen = 1 << 5;
    constexpr int kNoSavedSettings = 1 << 4;
    constexpr int kHoverDisabled = 1 << 10;
    constexpr int kStretch = 1 << 3;
    constexpr int kRowBackground = 1 << 6;

    float AvailableWidth()
    {
        Vec2 size{};
        ui.available(&size);
        return size.x;
    }

    void Text(const char* text) { ui.text(Tr(text), nullptr); }
    void Line() { ui.line(0, -1); }
    void Note(const char* text)
    {
        ui.wrap(0);
        Text(text);
        ui.popWrap();
    }

    struct InputRow {
        char action[32]{};
        char outcome[96]{};
        float heldMs{};
        std::uint64_t swing{};
        bool first{};
    };
    std::array<InputRow, 6> inputHistory{};
    std::mutex inputMutex;
    bool captureInputs = false;

    void SyncInputHistory()
    {
        std::scoped_lock guard(inputMutex);
        captureInputs = edit.enabled && edit.logDiagnostics;
        if (!captureInputs) inputHistory = {};
    }

    void DrawInputHistory()
    {
        if (!edit.enabled || !edit.logDiagnostics) return;
        decltype(inputHistory) rows;
        {
            std::scoped_lock guard(inputMutex);
            rows = inputHistory;
        }
        ui.separator(Tr("Recent inputs"));
        if (!rows.front().action[0]) Note("No grip or attack inputs recorded yet.");
        for (const auto& row : rows) {
            if (!row.action[0]) break;
            std::string line = Tr(row.action);
            if (row.swing) line += fmt::format(" #{}", row.swing);
            if (row.heldMs >= 0.0f) line += fmt::format("   {:.0f} {}", row.heldMs, Tr("ms"));
            Note(fmt::format("{}   /   {}   /   {}", line, Tr(row.first ? "First person" : "Third person"), Tr(row.outcome)).c_str());
        }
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

    bool OtherDodgeInCharge() { return edit.otherDodge != 0 && AttackCompat::OtherDodge(); }

    const char* Unavailable(const FieldDesc& f)
    {
        const auto& ext = GetExternalMods();
        const auto g = f.group;

        if (ext.hasTDM && f.offset != offsetof(Config, aimAssist) && (g == Group::FacingDirection || g == Group::TurnSpeed || g == Group::Controller ||
            g == Group::LockControls || g == Group::SwitchTargets || g == Group::AimAssist || f.offset == offsetof(Config, tdmMode)))
            return "True Directional Movement handles this setting.";
        if (f.offset == offsetof(Config, otherDodge) && !AttackCompat::OtherDodge()) return "No other dodge mod found.";
        if (f.offset == offsetof(Config, packBlockStamina) && !AttackCompat::BlockStaminaMod()) return "Needs Valhalla Combat, Shield of Stamina or Elden Parry.";
        if (f.offset == offsetof(Config, femaleRunReplacer)) {
            if (REL::Module::IsVR()) return "Not available in Skyrim VR.";
            if (!Inject::CanServe()) return "Needs Add behavior steps at load (Advanced).";
        }
        if (f.offset == offsetof(Config, fastGetUp) || f.offset == offsetof(Config, npcFastGetUp)) {
            if (REL::Module::IsVR()) return "Not available in Skyrim VR.";
            if (!PackOrder::OwnGetUp()) return "Another mod's get-up animations are used.";
            if (!Inject::CanServe()) return "Needs Add behavior steps at load (Advanced).";
            if (f.offset == offsetof(Config, fastGetUp) && !ext.hasOAR && (ext.hasDAR || !edit.clipReplacer))
                return ext.hasDAR ? "Follows the NPC setting. Needs Open Animation Replacer." : "Follows the NPC setting. Needs Load custom animations (Advanced).";
        }
        if ((f.offset == offsetof(Config, jumpAttacks) && AttackCompat::NoAirAttack()) || (f.offset == offsetof(Config, holdAttack) && AttackCompat::NoHoldStates()))
            return "The animation graph in the game does not have it (see the log).";
        if (ext.hasSkyParkour && g == Group::Sliding) return "SkyParkour handles sliding.";
        if (!ext.hasSvimex && g == Group::DiveAndWeaponTransitions) return "Requires Svimex and Swimming Extensions.";
        if (ext.hasSvimex && f.offset == offsetof(Config, firstPersonSwimArms)) return "Svimex provides the swim strokes.";
        if (!ext.hasOAR && f.offset == offsetof(Config, drawnSwimAsSheathed)) return "Requires Open Animation Replacer.";
        if (ext.hasSinkOrSwim && f.offset == offsetof(Config, sinkOrSwim)) return "Sink or Swim handles wading.";

        if (ext.hasOAR && (f.offset == offsetof(Config, jumpSlideFix) || f.offset == offsetof(Config, customJumpLanding)))
            return "Open Animation Replacer handles this.";
        if (!edit.gripSwitch && f.offset != offsetof(Config, gripSwitch) &&
            (f.group == Group::GripControls || f.group == Group::StaffGrip || f.group == Group::WeaponGrip ||
             f.offset == offsetof(Config, keyGrip) || f.offset == offsetof(Config, padGrip))) return "Turn on Grip switch first.";
        const bool horse = MountedFirstPerson::LeftTo() != nullptr;
        const bool headAllowed = BeastFirstPerson::HeadStyleAllowed() && MountedFirstPerson::HeadViewAvailable();
        const bool beast = BeastFirstPerson::LeftTo() != nullptr && !(headAllowed && edit.beastHeadCamera);
        const bool formEnabled = edit.werewolfFirstPerson || edit.vampireLordFirstPerson;
        const bool horseAdjust = f.offset == offsetof(Config, mountedStartFirstPerson) || f.offset == offsetof(Config, mountedViewBob) || f.offset == offsetof(Config, mountedEyeForward) ||
            f.offset == offsetof(Config, mountedLookLimit);
        if (horse && (f.offset == offsetof(Config, mountedFirstPerson) || horseAdjust))
            return std::string_view(MountedFirstPerson::LeftTo()) == "Improved Camera" ? "Improved Camera handles this." : "Another mod handles this.";
        if (beast && (f.offset == offsetof(Config, vampireLordFirstPerson) || f.offset == offsetof(Config, werewolfFirstPerson) ||
            f.offset == offsetof(Config, beastFirstPersonDraw))) return headAllowed ? "Another mod handles this. Turn on Beast head camera to use the third-person body." : "Another mod handles this.";
        if (!edit.mountedFirstPerson && horseAdjust)
            return "Turn on first person on horseback first.";
        if (!formEnabled && f.offset == offsetof(Config, beastFirstPersonDraw)) return "Turn on first person for a beast form first.";
        if (f.offset == offsetof(Config, beastHeadCamera) && !headAllowed) return "The head camera is unavailable.";
        if (f.offset == offsetof(Config, beastFirstPersonDraw) && edit.beastHeadCamera && headAllowed) return "The head camera uses the beast's own claws.";
        if (f.offset == offsetof(Config, keepFirstPerson) && (horse || !edit.mountedFirstPerson) && (beast || !formEnabled))
            return horse && beast ? "Another mod handles this." : "Turn on first person for a horse or beast form first.";
        if (!edit.cameraMovement && (f.offset == offsetof(Config, blockImpactShake) || f.offset == offsetof(Config, blockImpactShakeStrength) ||
            f.offset == offsetof(Config, leanMultiplier1stPerson) || f.offset == offsetof(Config, cameraNoiseMult1stPerson) || f.offset == offsetof(Config, mountedViewBob)))
            return "Camera movement is off (Quick settings).";
        if (!edit.jumpAnimations || !PackOrder::JumpPack().empty()) {
            for (const auto o : { offsetof(Config, shieldArmInAir), offsetof(Config, sprintJumpArms), offsetof(Config, steadyAirTorso), offsetof(Config, fallTorsoCurl),
                     offsetof(Config, jumpSlideFix), offsetof(Config, fallLegs), offsetof(Config, customJumpLanding), offsetof(Config, earlyLedgeFall) }) {
                if (f.offset == o) return edit.jumpAnimations ? "Another mod's jump animations are used (Animation packs)." : "Jump animations are off.";
            }
        }
        if (f.group == Group::CustomKeys && f.offset != offsetof(Config, customKeys) && !edit.customKeys)
            return "Turn on Use custom keys first.";
        if (!edit.swimDepthKeys && (f.offset == offsetof(Config, keySwimUp) || f.offset == offsetof(Config, padSwimUp) ||
            f.offset == offsetof(Config, keySwimDown) || f.offset == offsetof(Config, padSwimDown)))
            return "Turn on Swim up and down first.";
        if (!edit.crouchSlide && (f.offset == offsetof(Config, keySlide) || f.offset == offsetof(Config, padSlide))) return "Turn on Sprint slide first.";
        if (!edit.twoHandGrip && !edit.staffMelee && f.offset == offsetof(Config, rememberGrip))
            return "Two-handed grip and Fight with a staff are off.";
        if (!edit.staffMelee && (f.offset == offsetof(Config, staffMeleeDamage) || f.offset == offsetof(Config, staffMeleeSpeed))) return "Turn on Fight with a staff first.";
        if (!edit.twoHandGrip && (f.offset == offsetof(Config, twoHandGripDamage) || f.offset == offsetof(Config, twoHandGripSpeed))) return "Turn on Two-handed grip first.";
        if (f.offset == offsetof(Config, dodgeOnSprint) || f.offset == offsetof(Config, sprintTapTime)) {
            if (!edit.dodgeEnabled) return "Dodging is off.";
            if (OtherDodgeInCharge()) return "Another dodge mod is used (With another dodge mod).";
        }
        if (!edit.dodgeOnSprint && f.offset == offsetof(Config, sprintTapTime)) return "Turn on Dodge with Sprint first.";
        if (edit.dodgeOnSprint && edit.dodgeEnabled && !OtherDodgeInCharge() && (f.offset == offsetof(Config, sneakStyle) || f.offset == offsetof(Config, sneakHoldTime))) return "Dodge with Sprint is on: Sneak only sneaks.";
        if (!edit.clawControls && f.offset == offsetof(Config, clawsInTurn)) return "Turn on Claw controls first.";
        if (!edit.dualWieldControls && f.offset == offsetof(Config, dualWieldButtons)) return "Turn on Dual wield controls first.";
        if (!edit.holdAttack && (f.offset == offsetof(Config, holdBlendTime) || f.offset == offsetof(Config, holdRaiseTime) ||
            f.offset == offsetof(Config, holdRun) || f.offset == offsetof(Config, holdRunSpeedMult) || f.offset == offsetof(Config, holdStride) ||
            f.offset == offsetof(Config, holdRunStaminaPerSec) || f.offset == offsetof(Config, initialPowerAttackDelay) ||
            f.offset == offsetof(Config, powerChargeSpeed)))
            return "Turn on Hold power attacks first.";
        if (!edit.jumpOverhaulEnabled && (f.offset == offsetof(Config, landingFix) || f.offset == offsetof(Config, cameraNoiseMult1stPerson)))
            return "Turn on Enable jump controls first.";
        if (!edit.bowDrawCancel && f.offset == offsetof(Config, bowCancelGrace)) return "Turn on Block cancels a bow draw first.";
        if (!edit.bowDrawnSprint && (f.offset == offsetof(Config, bowSprintLegTurn) || f.offset == offsetof(Config, bowSprintNeedsRanger) || f.offset == offsetof(Config, bowSprintPerks)))
            return "Turn on Sprint with a drawn bow first.";
        if (!edit.bowSprintNeedsRanger && f.offset == offsetof(Config, bowSprintPerks)) return "Turn on Bow sprint needs a perk first.";
        if (!edit.directionalMovement && (f.offset == offsetof(Config, directionalSheathed) || f.offset == offsetof(Config, directionalDrawn)))
            return "Directional movement is off.";
        if (f.offset == offsetof(Config, npcDodgeMinLevel) && edit.npcDodgeWho != 1) return "Only for Skilled fighters and bosses.";
        return nullptr;
    }

    template<std::size_t N>
    bool Choose(int& value, const char* const (&choices)[N], int first = 0)
    {
        int selected = value - first;
        std::array<const char*, N> display{};
        std::transform(choices, choices + N, display.begin(), Tr);
        if (!ui.combo("##value", &selected, display.data(), static_cast<int>(N), -1)) return false;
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

    bool IsPadField(const FieldDesc& f) { return f.group == Group::CustomKeys && std::string_view(f.key).starts_with("iPad"); }
    bool IsKeyField(const FieldDesc& f) { return (f.group == Group::CustomKeys && std::string_view(f.key).starts_with("iKey")) || f.offset == offsetof(Config, targetLockKey); }

    bool KeyField(const FieldDesc& f)
    {
        using namespace CustomKeys;
        auto& v = Value<int>(edit, f);
        bool changed = false;
        if (capturing == f.offset) {
            int code = 0;
            const auto state = Capture::Poll(code);
            if (state != Capture::State::kWaiting) {
                if (state == Capture::State::kTaken && code <= static_cast<int>(f.maxVal)) {
                    v = code;
                    changed = true;
                }
                capturing = 0;
                clickWait = 3;
            }
        }
        const bool waiting = capturing == f.offset;
        const char* name = v == 0 ? "None" : Keys::KeyName(v);
        const auto label = waiting ? fmt::format("{}###key", Tr("Press a key...")) : *name ? fmt::format("{}###key", Tr(name)) : fmt::format("{} {}###key", Tr("Key"), v);
        const float clear = ui.font() * 3.2f;
        if (ui.button(label.c_str(), { v && !waiting ? std::max(ui.font() * 4.0f, AvailableWidth() - clear - ui.font() * 0.6f) : -1.0f, 0.0f }) && !waiting && clickWait == 0) {
            capturing = f.offset;
            Capture::Begin(false);
        }
        if (v && !waiting) {
            Line();
            if (ui.button(Tr("Clear"), { clear, 0.0f }) && clickWait == 0) {
                v = 0;
                changed = true;
            }
        }
        return changed;
    }

    void KeyNote(const FieldDesc& f)
    {
        const int v = Value<int>(edit, f);
        if (v && capturing != f.offset && edit.customKeys) {
            for (const auto& o : kFields)
                if (o.offset != f.offset && (IsKeyField(o) || IsPadField(o)) && Value<int>(edit, o) == v) Note(fmt::format("{} {}", Tr("Also"), Tr(o.label)).c_str());
        }
        const char* game = Keys::GameActionOn(v);
        if (!game || capturing == f.offset || f.offset == offsetof(Config, targetLockKey) || f.offset == offsetof(Config, padLock)) return;
        const bool attacks = std::string_view(game) == "Attack" || std::string_view(game) == "Block";
        const bool strikes = f.offset == offsetof(Config, keyBlock) || f.offset == offsetof(Config, padBlock) || f.offset == offsetof(Config, keyPowerAttack) ||
            f.offset == offsetof(Config, padPowerAttack) || f.offset == offsetof(Config, keyBothAttack) || f.offset == offsetof(Config, padBothAttack);
        Note(fmt::format("{} {}", Tr(attacks && strikes ? "Instead of" : "Also"), Tr(game)).c_str());
    }

    bool Integer(const FieldDesc& f)
    {
        if (IsKeyField(f)) return KeyField(f);
        if (IsPadField(f)) {
            auto& pad = Value<int>(edit, f);
            int sel = Keys::IsPadCode(pad) ? pad - Keys::kPadFirst + 1 : 0;
            if (!Choose(sel, Keys::kPadNames)) return false;
            pad = sel == 0 ? 0 : Keys::kPadFirst + sel - 1;
            return true;
        }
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
        static constexpr const char* packOrder[]{ "Other packs first", "This mod first" };
        static constexpr const char* otherDodge[]{ "Both dodge", "Sneak only sneaks" };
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
        case offsetof(Config, animationPackOrder): return Choose(v, packOrder);
        case offsetof(Config, otherDodge): return Choose(v, otherDodge);
        case offsetof(Config, playerDodgeStyle): {
            static constexpr const char* playerDodge[]{ "Sidestep", "Roll", "Mixed: roll, sidestep, hop back" };
            int style = v == 1 || v == 3 ? v : 2;
            if (!Choose(style, playerDodge, 1)) return false;
            v = style;
            return true;
        }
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
        const char* format = Format(f.unit);
        if (OffAt(f, source)) format = SliderLabel("Off");
        if (f.offset == offsetof(Config, blockedStaggerTime) && source < 0.0f) format = SliderLabel("Game default");
        if (f.unit == Unit::TurnRate && source == 0.0f) format = SliderLabel("Default (360 deg/s)");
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
        static std::vector<bool> s_jump;
        static std::vector<bool> s_left;
        static bool s_scanned = false, s_changed = false, s_failed = false;
        if (!s_scanned) {
            s_scanned = true;
            s_list = AnimPacks::List();
            s_on.clear();
            for (const auto& p : s_list) {
                std::size_t off = 0;
                for (const auto& d : p.submods) off += AnimPacks::SubmodDisabled(d) || PackOrder::HeldOff(d) ? 1 : 0;
                s_on.push_back(off == 0 ? 1 : off == p.submods.size() ? 0 : 2);
                s_jump.push_back(std::ranges::any_of(p.submods, [](const auto& d) { return PlainJumps::IsJumpPack(d); }));
                s_left.push_back(std::ranges::all_of(p.submods, [](const auto& d) { return PackOrder::HeldOff(d); }));
            }
        }
        ui.separator(Tr("Vanilla Plus Controls animation packs"));
        Note("Turn a pack off to play the game's own animation (or another mod's) instead. Restart Skyrim to apply. "
             "Saved in the pack folder as OAR's user.json, the same switch as in Open Animation Replacer's menu.");
        if (s_list.empty()) {
            Note("No Vanilla Plus Controls animation packs found.");
            return;
        }
        bool firstPersonShown = false, heldAny = false, leftAny = false;
        ui.separator(Tr("Third person"));
        for (std::size_t i = 0; i < s_list.size(); ++i) {
            if (s_list[i].firstPerson && !firstPersonShown) {
                firstPersonShown = true;
                ui.separator(Tr("First person"));
            }
            const std::string id = (s_list[i].firstPerson ? "1p_" : "3p_") + s_list[i].label;
            ui.pushID(id.c_str());
            bool on = s_on[i] != 0;
            const std::string label = s_on[i] == 2 ? fmt::format("{} ({})", Tr(s_list[i].label.c_str()), Tr("some parts off")) : Tr(s_list[i].label.c_str());
            const bool held = s_left[i] || (s_jump[i] && (!edit.jumpAnimations || !PlainJumps::Animations()));
            if (held) ui.disable(true);
            const bool clicked = ui.checkbox(label.c_str(), &on);
            if (held) {
                ui.endDisable();
                (s_left[i] ? leftAny : heldAny) = true;
            }
            if (clicked && !held) {
                bool ok = true;
                for (const auto& d : s_list[i].submods) {
                    ok &= AnimPacks::SetSubmodDisabled(d, !on);
                    if (!on) PackOrder::KeepOff(d);
                }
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
        if (heldAny) {
            Note(PackOrder::JumpPack().empty() ? "Greyed out packs follow the Jump animations setting. Restart Skyrim after changing it." :
                                                 "Greyed out packs are off because another mod has jump animations.");
        }
        if (leftAny) Note("Greyed out: another mod has the same animation files. Choose \"This mod first\" above and restart Skyrim to use the pack.");
        static const std::string s_order = PackOrder::Summary();
        if (!s_order.empty()) Note(s_order.c_str());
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
            if (f.unit == Unit::TurnRate && value == 0.0f) Text("360 deg/s");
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
            changed = ui.checkbox(fmt::format("{}###value", Tr(v ? "On" : "Off")).c_str(), &v);
            break;
        }
        case FieldKind::kFloat: changed = Numeric(f); break;
        case FieldKind::kInt:
            changed = Integer(f);
            if (IsKeyField(f) || IsPadField(f)) KeyNote(f);
            break;
        case FieldKind::kText: {
            auto* buf = reinterpret_cast<char*>(reinterpret_cast<std::uint8_t*>(&edit) + f.offset);
            changed = ui.input("##value", "Plugin.esp|0xFormID", buf, static_cast<std::size_t>(f.maxVal), 0, nullptr, nullptr);
            break;
        }
        }
        const bool hint = hover || ui.hovered(kHoverDisabled);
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
        if (!translations.empty()) text += fmt::format(" {} {} {} {}", Tr(Title(cat.page)), Tr(cat.title), Tr(f.label), Tr(f.help));
        if (cat.id == Group::AttackTurning) text += " rotation steering yaw 1080";
        if (cat.id == Group::SneakButton || f.offset == offsetof(Config, sneakAttackMove) || f.offset == offsetof(Config, sneakAttackSteering)) text += " stealth crouch sneak";
        if (cat.id == Group::Controller) text += " gamepad thumbstick";
        if (cat.id == Group::Bows) text += " arrow archery cancel shot";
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
        if (ui.header(Tr(title), kDefaultOpen)) {
            ui.pushID(title);
            if (note) Note(note);
            if (ui.table("##rows", 2, kNoSavedSettings | kRowBackground, {}, 0)) {
                ui.column(Tr("Setting"), kStretch, 0.51f, 0);
                ui.column(Tr("Value"), kStretch, 0.49f, 0);
                for (const auto* f : rows) dirty |= Row(*f);
                ui.endTable();
            }
            ui.popID();
        }
        return dirty;
    }

    const FieldDesc* FieldAt(std::size_t offset)
    {
        for (const auto& f : kFields)
            if (f.offset == offset) return &f;
        return nullptr;
    }

    bool DrawKeys()
    {
        static constexpr struct { const char* action; std::size_t key, pad; } kRows[] = {
            { "Dodge", offsetof(Config, keyDodge), offsetof(Config, padDodge) }, { "Block", offsetof(Config, keyBlock), offsetof(Config, padBlock) },
            { "Power attack", offsetof(Config, keyPowerAttack), offsetof(Config, padPowerAttack) }, { "Both hands", offsetof(Config, keyBothAttack), offsetof(Config, padBothAttack) },
            { "Change grip", offsetof(Config, keyGrip), offsetof(Config, padGrip) }, { "Slide", offsetof(Config, keySlide), offsetof(Config, padSlide) },
            { "Swim up", offsetof(Config, keySwimUp), offsetof(Config, padSwimUp) }, { "Swim down", offsetof(Config, keySwimDown), offsetof(Config, padSwimDown) },
            { "Lock on", offsetof(Config, targetLockKey), offsetof(Config, padLock) }, { "Target left", offsetof(Config, keyTargetLeft), offsetof(Config, padTargetLeft) },
            { "Target right", offsetof(Config, keyTargetRight), offsetof(Config, padTargetRight) }, { "Zoom modifier", offsetof(Config, keyZoomModifier), 0 } };
        bool dirty = DrawGroup("Custom keys", { FieldAt(offsetof(Config, customKeys)) });
        Note("Click a key to change it, then press the new one. Esc cancels and closes this window.");
        if (!ui.table("##keys", 3, kNoSavedSettings | kRowBackground, {}, 0)) return dirty;
        ui.column(Tr("Action"), kStretch, 0.26f, 0);
        ui.column(Tr("Key"), kStretch, 0.40f, 0);
        ui.column(Tr("Controller"), kStretch, 0.34f, 0);
        if (ui.headers) ui.headers();
        for (const auto& row : kRows) {
            ui.pushID(row.action);
            ui.nextColumn();
            ui.align();
            Text(row.action);
            for (const auto offset : { row.key, row.pad }) {
                ui.nextColumn();
                const auto* f = offset ? FieldAt(offset) : nullptr;
                if (!f) continue;
                const char* reason = Unavailable(*f);
                ui.pushID(f->key);
                ui.disable(reason != nullptr);
                ui.width(-1);
                dirty |= Integer(*f);
                const bool hint = ui.hovered(kHoverDisabled);
                ui.endDisable();
                if (hint) Help(*f, reason);
                KeyNote(*f);
                ui.popID();
            }
            ui.popID();
        }
        ui.endTable();
        return dirty;
    }

    bool Quick(const char* title, std::initializer_list<std::size_t> members)
    {
        std::vector<const FieldDesc*> rows;
        for (const auto member : members)
            for (const auto& f : kFields)
                if (f.offset == member && !Unavailable(f)) rows.push_back(&f);
        return !rows.empty() && DrawGroup(title, rows);
    }

    const char* GroupNote(Group g)
    {
        switch (g) {
        case Group::Startup: return "Restart Skyrim after changing these settings.";
        case Group::MouseControls:
            if (!edit.dualWieldControls) return "The game's own dual wield buttons.";
            if (edit.customKeys && edit.keyBlock > 0) return "Left attacks with both hands in turn. Right attacks with the left hand. Your block key blocks.";
            switch (edit.dualWieldButtons) {
            case 1: return "Tap left to attack or hold it to block. Right attacks or bashes while blocking.";
            case 2: return "Left alternates attacks between hands. Right blocks.";
            default: return "Left attacks. Tap right for the off hand or hold it to block.";
            }
        case Group::AttackTurning:
            if (GetExternalMods().hasTDM) return "These settings apply to crouched melee. Standing turns use True Directional Movement.";
            return "Base speed applies to all three phases. Each multiplier changes one phase.";
        case Group::SneakButton:
            if (OtherDodgeInCharge()) break;
            if (edit.dodgeEnabled && edit.dodgeOnSprint) return "Tap Sprint to dodge. Hold it to sprint.";
            if (edit.dodgeEnabled && edit.sneakStyle == 1 && !(edit.customKeys && (edit.keyDodge > 0 || edit.padDodge > 0))) return "Tap Sneak to dodge. Hold it to crouch.";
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
            dirty |= Quick("Basics", { offsetof(Config, enabled), offsetof(Config, cameraMovement) });
            dirty |= Quick("First person", { offsetof(Config, mountedFirstPerson), offsetof(Config, beastHeadCamera),
                offsetof(Config, vampireLordFirstPerson), offsetof(Config, werewolfFirstPerson), offsetof(Config, keepFirstPerson) });
            Note("Hover over a setting for details. Changes save automatically.");
            dirty |= Quick("Movement and dodge", { offsetof(Config, classicSprinting), offsetof(Config, exitSneakOnSprint),
                offsetof(Config, dodgeEnabled), offsetof(Config, playerDodgeStyle), offsetof(Config, dodgeOnSprint), offsetof(Config, sneakHoldTime),
                offsetof(Config, crouchSlide), offsetof(Config, allowSprintJump) });
            dirty |= Quick("Directional movement", { offsetof(Config, directionalMovement), offsetof(Config, directionalSheathed), offsetof(Config, directionalDrawn) });
            dirty |= Quick("Combat", { offsetof(Config, gripSwitch), offsetof(Config, holdAttack), offsetof(Config, initialPowerAttackDelay),
                offsetof(Config, sneakAttackMove), offsetof(Config, attackTurnSmoothTime),
                offsetof(Config, attackCancelWithBlock), offsetof(Config, bowDrawCancel), offsetof(Config, targetLockEnabled) });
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
            if (!filtering && cat.id == Group::CustomKeys) {
                dirty |= DrawKeys();
                continue;
            }
            const char* reason = Unavailable(*rows.front());
            if (!filtering && reason && std::ranges::all_of(rows, [](const auto* f) { return Unavailable(*f) != nullptr; })) {
                if (lastReason != reason) { Note(cat.id == Group::DiveAndWeaponTransitions ? "Dive and weapon transitions need Svimex and Swimming Extensions." : reason); lastReason = reason; }
                continue;
            }
            if (cat.id == Group::AttackTurning && !filtering) {
                const auto base = std::ranges::find_if(rows, [](auto* f) { return f->unit == Unit::TurnRate; });
                if (base != rows.end()) std::rotate(rows.begin(), base, base + 1);
            }
            const auto title = filtering ? fmt::format("{} / {}", Tr(Title(cat.page)), Tr(cat.title)) : std::string(cat.title);
            dirty |= DrawGroup(title.c_str(), rows, GroupNote(cat.id));
            if (!filtering && cat.id == Group::Troubleshooting) DrawInputHistory();
            if (cat.id == Group::AttackTurning && !filtering) {
                const float base = edit.attackBaseTurnDegPerSec > 0.5f ? edit.attackBaseTurnDegPerSec : 360.0f;
                Note(fmt::format("{} {:.0f}   /   {} {:.0f}   /   {} {:.0f} {}", Tr("Windup"),
                    base * edit.attackStartRotationSpeedMult, Tr("Swing"), base * edit.attackMidRotationSpeedMult,
                    Tr("Recovery"), base * edit.attackEndRotationSpeedMult, Tr("deg/s")).c_str());
            }
        }
        if (filtering && !found) Note("No matching settings. Try a shorter search.");
        if (!filtering && selected == Page::Packs) DrawAnimationPacks();
        if (!filtering && selected == Page::Advanced) {
            ui.separator(Tr("Defaults"));
            if (!confirming) {
                if (ui.button(Tr("Reset all settings..."), {})) confirming = true;
            } else {
                Note("Replace all menu settings with their defaults? This also saves the changes.");
                if (ui.button(Tr("Restore defaults"), {})) {
                    const auto notOurs = [](const FieldDesc& f) {
                        const char* reason = Unavailable(f);
                        const std::string_view why(reason ? reason : "");
                        return reason && !why.starts_with("Turn on ") && !why.starts_with("Dodge with Sprint is on") && !why.starts_with("Only for ") && why.find(" off") == why.npos;
                    };
                    for (int pass = 0; pass < 2; ++pass) for (const auto& f : kFields) {
                        if (f.group == Group::IniOnly || notOurs(f)) continue;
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
                    dirty = true;
                    confirming = false;
                }
                Line();
                if (ui.button(Tr("Cancel"), {})) confirming = false;
            }
        }
        return dirty;
    }

    std::mutex saveMutex;
    Config pending{};
    void QueueSave()
    {
        SyncInputHistory();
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
            std::strftime(buf, sizeof buf, "%H:%M:%S", &tm);
            Text(fmt::format("{} {}", Tr("Saved"), buf).c_str());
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
        resetScroll |= ui.input("##find", Tr("Search all settings"), search, sizeof search, 0, nullptr, nullptr);
        if (*search) {
            Line();
            if (ui.button(Tr("Clear"), {})) { search[0] = 0; resetScroll = true; }
        }
        if (!compact) Line();
        if (ui.button(Tr("Save to INI"), {})) dirty = true;
        Line();
        SaveStatus();
        if (g_lastSaveFailed && !saving) Note("Could not write VanillaPlusControls.ini. Check file permissions and try Save to INI.");
        if (!edit.enabled) Note("Controls are off. Enable them in Quick settings.");
        const auto airJumps = [](const Config& c) { return c.jumpOverhaulEnabled && (c.maxAirJumps > 1 || ::GetModuleHandleW(L"BetterJumpingSE.dll")); };
        if (startup.tdmMode != edit.tdmMode || startup.npcDodgePacks != edit.npcDodgePacks || startup.clipReplacer != edit.clipReplacer ||
            startup.poseEngine != edit.poseEngine || startup.equipTrace != edit.equipTrace ||
            startup.sinkOrSwim != edit.sinkOrSwim || startup.injectBehaviors != edit.injectBehaviors || (!startup.enabled && edit.enabled) ||
            startup.femaleRunReplacer != edit.femaleRunReplacer || startup.jumpAnimations != edit.jumpAnimations || startup.animationPackOrder != edit.animationPackOrder || startup.packPowerAttacks != edit.packPowerAttacks ||
            (airJumps(edit) && !airJumps(startup)) || (startup.extendBoneLists && !edit.extendBoneLists) || (!startup.clawControls && edit.clawControls) ||
            startup.sneakAttackMove != edit.sneakAttackMove || startup.fastGetUp != edit.fastGetUp || startup.npcFastGetUp != edit.npcFastGetUp)
            Note("Restart Skyrim to finish applying startup changes.");
        ui.space();
        if (wide) {
            if (ui.beginChild("##pages", {em * 9.25f, 0}, 0, 0)) {
                for (int i = 0; i < static_cast<int>(std::size(kPages)); ++i) {
                    if (ui.select(Tr(kPages[i]), !*search && i == page, 0, {0, ui.frameHeight()})) {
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
        if (resetScroll) {
            confirming = false;
            capturing = 0;
            CustomKeys::Capture::Stop();
        }
        if (clickWait > 0 && !((::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_SPACE) | ::GetAsyncKeyState(VK_RETURN)) & 0x8000)) --clickWait;
        if (ui.beginChild("##options", {}, 0, 0)) {
            if (resetScroll) ui.scrollY(0);
            if (*search) ui.separator(Tr("Search results"));
            else if (wide) ui.separator(Tr(kPages[page]));
            dirty |= DrawPage();
        }
        ui.endChild();
        if (dirty) QueueSave();
    }
}
}

namespace VPC
{
    void RecordInput(std::string_view action, std::string_view outcome, float heldMs, std::uint64_t swing)
    {
        using namespace Settings;
        const auto& cfg = GetConfig();
        if (!cfg.logDiagnostics || !cfg.enabled) return;
        const auto* camera = RE::PlayerCamera::GetSingleton();
        InputRow row{};
        action.copy(row.action, sizeof(row.action) - 1);
        outcome.copy(row.outcome, sizeof(row.outcome) - 1);
        row.heldMs = heldMs;
        row.swing = swing;
        row.first = camera && camera->IsInFirstPerson();
        std::scoped_lock guard(inputMutex);
        if (!captureInputs) return;
        std::move_backward(inputHistory.begin(), inputHistory.end() - 1, inputHistory.end());
        inputHistory.front() = row;
    }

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
            !load(ui.tooltip, "igBeginTooltip") ||
            !load(ui.endTooltip, "igEndTooltip") ||
            !load(ui.disable, "igBeginDisabled") ||
            !load(ui.endDisable, "igEndDisabled") ||
            !load(ui.scrollY, "igSetScrollY_Float")) {
            logger::warn("F1 controls unavailable. Use VanillaPlusControls.ini");
            return;
        }
        ui.swatch = reinterpret_cast<decltype(ui.swatch)>(::GetProcAddress(m, "igColorButton"));
        ui.headers = reinterpret_cast<decltype(ui.headers)>(::GetProcAddress(m, "igTableHeadersRow"));
        edit = startup = GetConfig();
        SyncInputHistory();
        LoadTranslations();
        static const auto path = fmt::format("Vanilla Plus Controls/{}", Tr("Settings"));
        add(path.c_str(), &DrawMenuPanel);
        logger::info("Registered F1 settings menu with SKSEMenuFramework");
    }
}
