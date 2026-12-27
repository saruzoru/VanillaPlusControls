// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "settings_fields.h"
#include "human_body.h"
#include "attack_compat.h"
#include "config.h"
#include "hold_gate.h"
#include "blocking_combat.h"
#include "dual_mounted.h"
#include "movement_sprint_jump.h"
#include "esp_forms.h"
#include "offsets.h"
#include "water_swimming.h"

namespace VPC
{
	namespace
	{
		Config g_config{};
		ExternalMods g_external{};
		const std::filesystem::path kIniPath{ L"Data/SKSE/Plugins/VanillaPlusControls.ini" };
		using namespace Settings;

        std::string Trim(std::string_view sv)
		{
			while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
			while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
			return std::string(sv);
		}
	}

	bool ExternalMods::UseBuiltinTDM() const noexcept
	{
		return !hasTDM && GetConfig().tdmMode == 0;
	}

	bool ExternalMods::UseBuiltinSinkOrSwim() const noexcept
	{
		return !hasSinkOrSwim && GetConfig().sinkOrSwim;
	}

	Config& GetConfig() noexcept { return g_config; }
	ExternalMods& GetExternalMods() noexcept { return g_external; }

	static bool CanDodge(HMODULE a_dll)
	{
		if (!a_dll || REL::Module::get().version() < REL::Version(1, 6, 1130, 0)) return a_dll != nullptr;
		constexpr std::uint8_t old[]{ 0x41, 0x84, 0xB7, 0x18, 0x01, 0x00, 0x00, 0x0F, 0x84 };
		const auto* base = reinterpret_cast<const std::uint8_t*>(a_dll);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
		const auto* section = IMAGE_FIRST_SECTION(nt);
		for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
			if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
			const auto* code = base + section->VirtualAddress;
			const auto* end = code + section->Misc.VirtualSize;
			if (std::search(code, end, std::begin(old), std::end(old)) == end) continue;
			logger::warn("TK Dodge RE: this build cannot dodge on game version {} (it was made for versions before 1.6.1130). Sneak dodges with VPC", REL::Module::get().version().string("."));
			return false;
		}
		return true;
	}

	void DetectExternalMods()
	{
		g_external.hasTDM = GetModuleHandleW(L"TrueDirectionalMovement.dll") != nullptr;
		g_external.hasOAR = GetModuleHandleW(L"OpenAnimationReplacer.dll") != nullptr;
		g_external.hasDAR = GetModuleHandleW(L"DynamicAnimationReplacer.dll") != nullptr;
		g_external.hasSinkOrSwim = GetModuleHandleW(L"SinkOrSwim.dll") != nullptr;
		g_external.hasSvimex = GetModuleHandleW(L"Svimex.dll") != nullptr;
		g_external.hasMenuFramework = GetModuleHandleW(L"SKSEMenuFramework.dll") != nullptr;
		g_external.hasSkyParkour = GetModuleHandleW(L"SkyParkourNG.dll") != nullptr;
		g_external.hasOtherDodge = CanDodge(GetModuleHandleW(L"TK_Dodge_RE.dll"));
		logger::info("Crouch slide: {}", g_external.hasSkyParkour ? "left to SkyParkour" : "built in");

		logger::info("External modules: TDM={} (builtin={}) | OAR={} DAR={} (builtinReplacer={}) | SinkOrSwim={} | Svimex={} | MenuFramework={}",
			g_external.hasTDM, g_external.UseBuiltinTDM(),
			g_external.hasOAR, g_external.hasDAR, g_external.UseBuiltinClipReplacer(),
			g_external.hasSinkOrSwim, g_external.hasSvimex, g_external.hasMenuFramework);
	}

	void LoadConfig()
	{
		std::ifstream in(kIniPath);
		if (!in) {
			logger::warn("INI not found at {}, using built-in CSVO defaults", kIniPath.string());
			return;
		}

		std::unordered_map<std::string, const FieldDesc*> lookup;
		for (const auto& f : kFields) {
			lookup[std::string(f.section) + "|" + f.key] = &f;
			if (std::string_view(f.section) == "Leaning") {
				lookup["TDM|" + std::string(f.key)] = &f;
				lookup["JumpAndLanding|" + std::string(f.key)] = &f;
			}
		}

		std::string curSection;
		std::string line;
		auto* base = reinterpret_cast<std::uint8_t*>(&g_config);
		while (std::getline(in, line)) {
			if (line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
			auto sc = line.find(';');
			if (sc != std::string::npos) line.resize(sc);
			auto t = Trim(line);
			if (t.empty()) continue;
			if (t.front() == '[' && t.back() == ']') {
				curSection = t.substr(1, t.size() - 2);
				continue;
			}
			auto eq = t.find('=');
			if (eq == std::string::npos) continue;
			auto key = Trim(std::string_view(t).substr(0, eq));
			auto val = Trim(std::string_view(t).substr(eq + 1));
			auto it = lookup.find(curSection + "|" + key);
			if (it == lookup.end()) continue;
			const auto& fd = *it->second;
			try {
				if (fd.kind == FieldKind::kText) {
					auto* dst = reinterpret_cast<char*>(base + fd.offset);
					strncpy_s(dst, static_cast<std::size_t>(fd.maxVal), val.c_str(), _TRUNCATE);
				} else if (fd.kind == FieldKind::kBool) {
					*reinterpret_cast<bool*>(base + fd.offset) = (std::stoi(val) != 0);
				} else if (fd.kind == FieldKind::kInt) {
					int iv = std::stoi(val);
					iv = std::clamp(iv, static_cast<int>(fd.minVal), static_cast<int>(fd.maxVal));
					*reinterpret_cast<std::int32_t*>(base + fd.offset) = iv;
				} else {
					float fv = std::stof(val);
					if (!std::isfinite(fv)) continue;
					fv = std::clamp(fv, fd.minVal, fd.maxVal);
					*reinterpret_cast<float*>(base + fd.offset) = fv;
				}
			} catch (...) {
			}
		}
		logger::info("Loaded configuration from {}", kIniPath.string());
	}

	namespace
	{
		std::string SerializedValue(const Config& c, const FieldDesc& field)
		{
			const auto* data = reinterpret_cast<const std::uint8_t*>(&c) + field.offset;
			switch (field.kind) {
			case FieldKind::kBool: return *reinterpret_cast<const bool*>(data) ? "1" : "0";
			case FieldKind::kInt: return std::to_string(*reinterpret_cast<const std::int32_t*>(data));
			case FieldKind::kFloat: return fmt::format("{}", *reinterpret_cast<const float*>(data));
			case FieldKind::kText: return std::string(reinterpret_cast<const char*>(data));
			}
			return {};
		}

		std::string MergeIni(std::istream& in, const Config& c)
		{
			std::unordered_set<std::size_t> seen;
			std::string result, section, line;
			auto appendMissing = [&] {
				for (const auto& f : kFields) {
					if (section == f.section && seen.insert(f.offset).second)
						result += fmt::format("{}={}\n", f.key, SerializedValue(c, f));
				}
			};
			while (std::getline(in, line)) {
				auto comment = line.find(';');
				std::string_view code(line.data(), std::min(comment, line.size()));
				if (code.starts_with("\xEF\xBB\xBF")) code.remove_prefix(3);
				const auto s = Trim(code);
				if (s.size() >= 2 && s.front() == '[' && s.back() == ']') {
					appendMissing();
					section = s.substr(1, s.size() - 2);
				} else if (const auto eq = s.find('='); eq != std::string::npos) {
					const auto key = Trim(std::string_view(s).substr(0, eq));
					for (const auto& f : kFields) {
						if (key != f.key) continue;
						if (section != f.section && !(std::string_view(f.section) == "Leaning" &&
							(section == "TDM" || section == "JumpAndLanding"))) continue;
						seen.insert(f.offset);
						const auto begin = line.find('=') + 1;
						const auto end = std::min(comment, line.size());
						const auto first = std::min(line.find_first_not_of(" \t", begin), end);
						const auto len = Trim(std::string_view(line).substr(begin, end - begin)).size();
						line.replace(first, len, SerializedValue(c, f));
						break;
					}
				}
				result += line + "\n";
			}
			appendMissing();
			for (const auto& f : kFields) {
				if (seen.contains(f.offset)) continue;
				section = f.section;
				result += fmt::format("\n[{}]\n", section);
				appendMissing();
			}
			return result;
		}
	}

	bool SaveConfig()
	{
		std::error_code ec;
		std::filesystem::create_directories(kIniPath.parent_path(), ec);
		std::ifstream in(kIniPath);
		if (!in && (std::filesystem::exists(kIniPath, ec) || ec)) {
			g_lastSaveFailed = true;
			return false;
		}
		const auto content = MergeIni(in, g_config);
		if (in.bad()) {
			g_lastSaveFailed = true;
			return false;
		}
		in.close();

		std::ofstream out(kIniPath, std::ios::trunc);
		out << content;
		out.close();
		const bool ok = out.good();
		g_lastSaveFailed = !ok;
		if (ok) g_lastSaveTime = static_cast<std::int64_t>(std::time(nullptr));
		else logger::warn("Writing {} failed", kIniPath.string());
		return ok;
	}

	void ApplyPowerAttackSettings()
	{
		HoldGate::OnSettings();
	}

	void ApplyAutoAimSettings()
	{
		auto* gsc = RE::GameSettingCollection::GetSingleton();
		if (!gsc) return;
		static bool saved = false;
		static float defaults[2]{ 1.0f, 2.0f };
		static constexpr const char* kNames[2]{ "fAutoAimMaxDegrees", "fAutoAimMaxDegrees3rdPerson" };
		RE::Setting* s[2]{ gsc->GetSetting(kNames[0]), gsc->GetSetting(kNames[1]) };
		for (auto* x : s) {
			if (!x || x->GetType() != RE::Setting::Type::kFloat) return;
		}
		if (!saved) {
			defaults[0] = s[0]->GetFloat();
			defaults[1] = s[1]->GetFloat();
			saved = true;
		}
		const bool off = g_config.enabled && !g_config.aimAssist;
		for (int i = 0; i < 2; ++i) s[i]->SetFloat(off ? 0.0f : defaults[i]);
		logger::info("Aim assist {}: {} {:.1f}, {} {:.1f}", off ? "off" : "on", kNames[0], s[0]->GetFloat(), kNames[1], s[1]->GetFloat());
	}

	void ApplyLeaningSettings()
	{
		const auto& c = g_config;
		const bool eff = c.enabled && c.enableLeaning;
		const float fpMult = eff && c.cameraMovement ? c.leanMultiplier1stPerson : 0.0f;
		const float tpMult = eff ? c.leanMultiplier3rdPerson : 0.0f;
		const float noiseMult = (c.enabled && c.jumpOverhaulEnabled && c.cameraMovement) ? c.cameraNoiseMult1stPerson : 0.0f;

		if (auto* pc = RE::PlayerCharacter::GetSingleton()) {
			auto setAllFloat = [&](const RE::BSFixedString& varName, float val) {
				pc->SetGraphVariableFloat(varName, val);
				RE::BSAnimationGraphManagerPtr mgr;
				if (pc->GetAnimationGraphManager(mgr) && mgr) {
					auto& rt = mgr->GetRuntimeData();
					RE::BSSpinLockGuard lk(rt.updateLock);
					for (std::uint32_t i = 0; i < mgr->graphs.size(); ++i) {
						if (i != rt.activeGraph && mgr->graphs[i]) {
							Offsets::SetGraphVariableFloat(mgr->graphs[i].get(), varName, val);
						}
					}
				}
			};
			setAllFloat("fLeanMult_FirstPerson", fpMult);
			setAllFloat("fLeanMult_ThirdPerson", tpMult);
			setAllFloat("fVPC_MaxLeanAngle", c.tdmMaxLeaningStrength);
			setAllFloat("fRandomNoiseMult", noiseMult);
		}
		if (auto* lists = RE::ProcessLists::GetSingleton()) {
			const float npcMult = (eff && c.enableLeaningNPC) ? c.leanMultiplier3rdPerson : 0.0f;
			for (auto& handle : lists->highActorHandles) {
				auto actor = handle.get();
				if (!actor || actor->IsPlayerRef()) continue;
				if (HasHumanBody(actor.get())) {
					actor->SetGraphVariableFloat("fLeanMult_ThirdPerson", npcMult);
					actor->SetGraphVariableFloat("fVPC_MaxLeanAngle", c.tdmMaxLeaningStrength);
				}
			}
		}
	}

	static void SyncCombatGlobals()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) return;
		const auto& c = g_config;
		auto setGlob = [&](RE::FormID id, float val) {
			if (auto* g = dh->LookupForm<RE::TESGlobal>(id, Forms::kPluginName)) {
				g->value = val;
			}
		};
		setGlob(Forms::GLOB_H2HDB_H2HEnable, c.unarmedBlockMode == 0 ? 0.0f : 1.0f);
		setGlob(Forms::GLOB_H2HDB_H2HBack, c.unarmedBlockMode == 2 ? 1.0f : 0.0f);
		setGlob(Forms::GLOB_H2HDB_DWEnable, c.dualWieldBlockMode == 0 ? 0.0f : 1.0f);
		setGlob(Forms::GLOB_H2HDB_DWBack, c.dualWieldBlockMode == 2 ? 1.0f : 0.0f);

		setGlob(Forms::GLOB_DualWieldAddonGlobal, (c.dualWieldAddon && c.dualWieldControls && c.dualWieldAlternation != 0 && !AttackCompat::OtherAttacks()) ? 1.0f : -1.0f);

		setGlob(Forms::GLOB_DualWieldAddonVampire, 0.0f);
		setGlob(Forms::GLOB_DualWieldAddonWerewolf, 0.0f);
    }

    void SyncESPGlobals()
    {
        SyncCombatGlobals();
        Water::SyncWaterCombatForms();
	}

    void Settings::ApplySettings(const Config& updated)
    {
        const auto old = g_config;
        g_config = updated;
        spdlog::default_logger()->flush_on(updated.logDiagnostics ? spdlog::level::info : spdlog::level::warn);
        SaveConfig();
        const bool master = old.enabled != updated.enabled;
        if (master || old.noStaminaOutsideCombat != updated.noStaminaOutsideCombat)
            Blocking::ResetStamina();
        if (master || old.holdAttack != updated.holdAttack ||
            old.initialPowerAttackDelay != updated.initialPowerAttackDelay)
            ApplyPowerAttackSettings();
        if (master || old.cameraMovement != updated.cameraMovement || old.enableLeaning != updated.enableLeaning || old.enableLeaningNPC != updated.enableLeaningNPC ||
            old.leanMultiplier1stPerson != updated.leanMultiplier1stPerson || old.leanMultiplier3rdPerson != updated.leanMultiplier3rdPerson ||
            old.tdmMaxLeaningStrength != updated.tdmMaxLeaningStrength || old.jumpOverhaulEnabled != updated.jumpOverhaulEnabled ||
            old.cameraNoiseMult1stPerson != updated.cameraNoiseMult1stPerson)
            ApplyLeaningSettings();
        if (master || old.dualWieldAddon != updated.dualWieldAddon || old.dualWieldControls != updated.dualWieldControls ||
            old.dualWieldAlternation != updated.dualWieldAlternation ||
            old.dualWieldBlockMode != updated.dualWieldBlockMode || old.unarmedBlockMode != updated.unarmedBlockMode)
            SyncCombatGlobals();
        if (master || old.underwaterCombat != updated.underwaterCombat || old.autoCleanRaceSwimFlag != updated.autoCleanRaceSwimFlag)
            Water::SyncWaterCombatForms();
        if (master || old.aimAssist != updated.aimAssist)
            ApplyAutoAimSettings();
        if (std::strcmp(old.bowSprintPerks, updated.bowSprintPerks) != 0)
            DualMounted::ResolveBowSprintPerks();
        if (master || old.jumpOverhaulEnabled != updated.jumpOverhaulEnabled || old.landingFix != updated.landingFix)
            Movement::SyncSoftEndForPlayer();
    }
}
