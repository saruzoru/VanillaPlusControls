// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "attack_compat.h"

#include "attack_scan.h"
#include "beast_combat.h"
#include "config.h"
#include "inject/behavior_inject.h"
#include "plain_jumps.h"

#include <Psapi.h>

namespace VPC::AttackCompat
{
	namespace
	{
		struct Mods
		{
			bool valhalla{ false };
			bool shieldOfStamina{ false };
			bool parryForAll{ false };
			bool eldenParry{ false };
			bool precision{ false };
			bool timedBlock{ false };
			bool oneClick{ false };
			int oneClickKey{ 0 };
		};
		Mods g_mods;

		struct View
		{
			bool known{ false };
			bool holds{ false };
			bool layer{ false };
			bool ownLayer{ false };
			bool attacks{ false };
			bool airAttack{ false };
			bool dodge{ false };
		};
		View g_views[2];
		bool g_sameHolds{ true };
		std::atomic_bool g_first{ false };
		std::atomic<unsigned long> g_inputThread{ 0 };

		bool Theirs(const View& a_view) { return (a_view.attacks || g_mods.oneClick) && GetConfig().packPowerAttacks; }
		bool NoHolds(const View& a_view) { return a_view.known && !a_view.holds; }

		View Look(bool a_first, std::set<std::string>& a_holds)
		{
			const std::string dir = a_first ? "meshes\\actors\\character\\_1stperson\\behaviors\\" : "meshes\\actors\\character\\behaviors\\";
			View view;
			std::vector<std::uint8_t> bytes;
			AttackScan::Found attacks, master;
			if (Inject::ReadFile((dir + "1hm_behavior.hkx").c_str(), bytes)) {
				attacks = AttackScan::Scan(bytes);
				view.known = true;
			}
			if (Inject::ReadFile((dir + "0_master.hkx").c_str(), bytes)) master = AttackScan::Scan(bytes);
			view.holds = !attacks.holds.empty();
			a_holds = std::move(attacks.holds);
			view.layer = master.jumpLayer;
			view.ownLayer = master.ownLayer;
			view.attacks = attacks.attacks || master.attacks;
			view.airAttack = attacks.airAttack || master.airAttack;
			view.dodge = attacks.dodge || master.dodge;
			const auto& name = attacks.example.empty() ? master.example : attacks.example;
			const char* where = a_first ? "first person" : "third person";
			if (!view.known) {
				logger::info("Attack graph, {}: 1hm_behavior.hkx could not be read, taken as it is", where);
			} else {
				logger::info("Attack graph, {}: held power attacks {}, jump layer {}, another mod's attacks {}", where, view.holds ? "yes" : "no", view.layer ? "yes" : "no",
					view.attacks ? "yes (" + name + ")" : "no");
			}
			return view;
		}

		void Report(bool a_first)
		{
			const auto& view = g_views[a_first ? 1 : 0];
			const char* where = a_first ? "first person" : "third person";
			if (Theirs(view)) {
				logger::info("Attacks, {}: left to {}. No held power attacks, no alternating hands{}", where, view.attacks ? "the other mod" : "One Click Power Attack", view.airAttack ? ", its own attacks in jumps" : "");
			} else if (view.attacks) {
				logger::info("Attacks, {}: another mod's attacks are there, VPC's hold is used anyway (bPackPowerAttacks=0)", where);
			} else if (g_mods.oneClick) {
				logger::info("Attacks, {}: One Click Power Attack keeps held presses for itself, VPC's hold is used anyway (bPackPowerAttacks=0) and may start only when the button is up", where);
			} else if (view.airAttack && GetConfig().packPowerAttacks) {
				logger::info("Attacks, {}: another mod has only attacks in jumps or while swimming there, the others stay VPC's", where);
			}
			if (NoHolds(view)) logger::warn("Attacks, {}: the graph has no held power attacks, the game's own are used", where);
			if (view.known && !view.layer) {
				logger::warn("Attacks, {}: the graph has no jump layer{}{}", where, view.airAttack ? "" : ", a press in a jump does nothing, as in the base game",
					!a_first && PlainJumps::Animations() ? ". If jumps look wrong as well: bJumpAnimations=0 leaves them to the other mod" : "");
			}
		}
	}

	static bool LoadedAs(const wchar_t* a_start)
	{
		std::vector<HMODULE> all(2048);
		DWORD size = 0;
		if (!K32EnumProcessModules(GetCurrentProcess(), all.data(), static_cast<DWORD>(all.size() * sizeof(HMODULE)), &size)) return false;
		all.resize((std::min)(all.size(), size / sizeof(HMODULE)));
		return std::ranges::any_of(all, [&](HMODULE a_module) {
			wchar_t name[MAX_PATH]{};
			return K32GetModuleBaseNameW(GetCurrentProcess(), a_module, name, MAX_PATH) != 0 && _wcsnicmp(name, a_start, std::wcslen(a_start)) == 0;
		});
	}

	static bool KeepsHeldPresses()
	{
		if (!GetModuleHandleW(L"OneClickPowerAttack.dll")) return false;
		int mode = 2;
		int key = 257;
		for (const char* path : { "Data/MCM/Config/OCPA/settings.ini", "Data/MCM/Settings/OCPA.ini" }) {
			std::ifstream in(path);
			bool general = false;
			for (std::string line; std::getline(in, line);) {
				if (const auto open = line.find('['); open != std::string::npos && open <= 3) general = line.find("[General]") != std::string::npos;
				const auto cut = line.find('=');
				if (cut == std::string::npos) continue;
				if (line.compare(0, 14, "iLongPressMode") == 0) mode = std::atoi(line.c_str() + cut + 1);
				else if (general && line.compare(0, 8, "iKeycode") == 0) key = std::atoi(line.c_str() + cut + 1);
			}
		}
		g_mods.oneClickKey = key;
		logger::info("One Click Power Attack: key {}, iLongPressMode {}, {}", key, mode, mode == 0 ? "held presses reach VPC" : "it keeps held presses for itself");
		return mode != 0;
	}

	bool PairTaken()
	{
		const int key = g_mods.oneClickKey;
		if (key <= 0 || key >= 266) return false;
		auto* map = RE::ControlMap::GetSingleton();
		auto* us = RE::UserEvents::GetSingleton();
		if (!map || !us) return false;
		const auto device = key < 256 ? RE::INPUT_DEVICE::kKeyboard : RE::INPUT_DEVICE::kMouse;
		return map->GetMappedKey(us->leftAttack, device) == static_cast<std::uint32_t>(key < 256 ? key : key - 256);
	}

	void Detect()
	{
		const auto has = [](const wchar_t* a_dll) { return GetModuleHandleW(a_dll) != nullptr; };
		g_mods.oneClick = KeepsHeldPresses();
		g_mods.valhalla = has(L"ValhallaCombat.dll") || LoadedAs(L"ValhallaCombat");
		g_mods.shieldOfStamina = has(L"ShieldOfStamina.dll");
		g_mods.parryForAll = has(L"ParryAll.dll");
		g_mods.eldenParry = has(L"EldenParry.dll");
		g_mods.precision = has(L"Precision.dll");
		g_mods.timedBlock = has(L"HellbladeTimedBlock.dll");
		logger::info("Combat mods: ValhallaCombat={} ShieldOfStamina={} ParryAll={} EldenParry={} Precision={} HellbladeTimedBlock={}", g_mods.valhalla, g_mods.shieldOfStamina,
			g_mods.parryForAll, g_mods.eldenParry, g_mods.precision, g_mods.timedBlock);
		if (BlockStaminaMod()) {
			logger::info("Stamina for blocked hits: {}", !BlockStaminaAside() ? "VPC's (bPackBlockStamina=0)" : g_mods.valhalla ? "left to Valhalla Combat" : g_mods.shieldOfStamina ? "left to Shield of Stamina" : "the game's own (Elden Parry)");
		}
	}

	static void ReportInput()
	{
		const auto slot = *reinterpret_cast<const std::uintptr_t*>(REL::Relocation<std::uintptr_t>{ RE::VTABLE_AttackBlockHandler[0] }.address() + InputSlot(0x04) * sizeof(void*));
		HMODULE module = nullptr;
		char path[MAX_PATH]{};
		if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(slot), &module)) {
			GetModuleFileNameA(module, path, MAX_PATH);
		}
		const std::string_view text{ path };
		const auto cut = text.find_last_of('\\');
		logger::info("Attack buttons: first handled by {}", text.empty() ? "a plugin's code outside its DLL" : text.substr(cut == std::string_view::npos ? 0 : cut + 1));
	}

	void OnDataLoaded()
	{
		ReportInput();
		std::set<std::string> holds[2];
		for (const bool first : { false, true }) {
			try {
				g_views[first ? 1 : 0] = Look(first, holds[first ? 1 : 0]);
			} catch (const std::exception& e) {
				logger::error("Attack graph: not read ({})", e.what());
			}
			Report(first);
		}
		g_sameHolds = !g_views[0].known || !g_views[1].known || holds[0] == holds[1];
		if (!g_sameHolds) logger::info("Attacks: the two views do not have the same held power attacks ({} and {}), the view on screen decides", holds[0].size(), holds[1].size());
	}

	static void CheckGraph(bool a_first)
	{
		static int s_frames[2]{};
		auto& frames = s_frames[a_first ? 1 : 0];
		auto& view = g_views[a_first ? 1 : 0];
		if (frames < 0) return;
		const auto* pc = RE::PlayerCharacter::GetSingleton();
		RE::BSAnimationGraphManagerPtr manager;
		if (!pc || !pc->Is3DLoaded() || BeastCombat::IsBeast(pc) || !pc->GetAnimationGraphManager(manager) || !manager || manager->graphs.size() != 2 ||
			manager->GetRuntimeData().activeGraph != (a_first ? 1u : 0u) || ++frames < 60) return;
		frames = -1;
		const auto has = [&](const char* a_name) {
			float value = 0.0f;
			return pc->GetGraphVariableFloat(a_name, value);
		};
		const bool layer = has("fJumpUpperBodyBlend") || (view.layer && !view.ownLayer);
		const bool holds = has("fJLHA_MoveInput");
		const char* where = a_first ? "first person" : "third person";
		logger::info("Attack graph in the game, {}: held power attacks {}, jump layer {}, lean {}", where, holds ? "yes" : "no", layer ? "yes" : "no", has(a_first ? "fLeanMult_FirstPerson" : "fLeanMult_ThirdPerson") ? "yes" : "no");
		if ((!view.layer || layer) && (!view.holds || holds)) return;
		logger::warn("Attack graph, {}: loaded before VPC's edits. Without them: no attacks in jumps, the game's own power attacks, no lean. "
					 "If Open Animation Replacer is installed: bLoadDefaultBehaviorsInMainMenu = false in OpenAnimationReplacer.ini", where);
		view.layer = view.layer && layer;
		view.holds = view.holds && holds;
		if (g_views[0].known && g_views[1].known && g_views[0].holds != g_views[1].holds) g_sameHolds = false;
		Report(a_first);
	}

	void Update(bool firstPerson)
	{
		CheckGraph(firstPerson);
		g_first.store(firstPerson, std::memory_order_relaxed);
		static bool s_setting = GetConfig().packPowerAttacks;
		if (std::exchange(s_setting, GetConfig().packPowerAttacks) != GetConfig().packPowerAttacks) {
			Report(false);
			Report(true);
		}
	}

	bool OtherAttacks(bool firstPerson) { return Theirs(g_views[firstPerson ? 1 : 0]); }
	bool OtherAttacks() { return OtherAttacks(g_first.load(std::memory_order_relaxed)); }

	bool HoldAside(bool firstPerson)
	{
		const auto& view = g_views[firstPerson ? 1 : 0];
		return Theirs(view) || NoHolds(view);
	}
	bool HoldAside() { return HoldAside(g_first.load(std::memory_order_relaxed)); }

	bool SameHolds() { return g_sameHolds && !OtherAttacks(false) && !OtherAttacks(true); }

	bool PairForAll()
	{
		if (!OtherAttacks()) return false;
		static const auto* dual = RE::TESForm::LookupByID<RE::TESIdleForm>(0x02E901);
		return (dual && !dual->conditions.head) || PairTapForAll();
	}

	bool PairTapForAll()
	{
		if (!OtherAttacks()) return false;
		static const auto settings = [] {
			std::array<const RE::TESGlobal*, 3> out{};
			auto* data = RE::TESDataHandler::GetSingleton();
			constexpr RE::FormID ids[] = { 0x813, 0x95E, 0x95F };
			for (std::size_t i = 0; data && i < out.size(); ++i) out[i] = data->LookupForm<RE::TESGlobal>(ids[i], "SCSI-ACTbfco-Main.esp");
			return out;
		}();
		return std::ranges::all_of(settings, [](const auto* g) { return g && std::lround(g->value) == 1; });
	}

	bool AirAttackAside() { return GetConfig().packPowerAttacks && g_views[g_first.load(std::memory_order_relaxed) ? 1 : 0].airAttack; }

	bool NoAirAttack()
	{
		const auto& view = g_views[g_first.load(std::memory_order_relaxed) ? 1 : 0];
		return view.known && !view.layer && !view.airAttack;
	}

	bool NoHoldStates() { return NoHolds(g_views[g_first.load(std::memory_order_relaxed) ? 1 : 0]); }

	bool OtherDodge() { return GetExternalMods().hasOtherDodge || g_views[0].dodge; }

	bool BlockStaminaMod() { return g_mods.valhalla || g_mods.shieldOfStamina || g_mods.eldenParry; }
	bool BlockStaminaAside() { return BlockStaminaMod() && GetConfig().packBlockStamina; }

	bool Parrying(RE::Actor* actor)
	{
		if (!g_mods.parryForAll || !actor) return false;
		bool parry = false, perfect = false;
		actor->GetGraphVariableBool("isParryingCMF", parry);
		actor->GetGraphVariableBool("isPerfParryingCMF", perfect);
		return parry || perfect;
	}

	void NoteInputThread() { g_inputThread.store(::GetCurrentThreadId(), std::memory_order_relaxed); }

	bool ForeignThread()
	{
		const auto thread = g_inputThread.load(std::memory_order_relaxed);
		return thread != 0 && thread != ::GetCurrentThreadId();
	}
}
