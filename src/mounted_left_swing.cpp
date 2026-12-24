// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "mounted_left_swing.h"

#include "config.h"

namespace VPC::MountedLeftSwing
{
	namespace
	{
		std::atomic_bool g_active{ false };
		const RE::BGSAttackData* g_ours{ nullptr };

		void NameForPrecision(RE::PlayerCharacter* pc, RE::BGSAttackData& data)
		{
			static const bool s_loaded = REX::W32::GetModuleHandleW(L"Precision.dll") != nullptr;
			if (!s_loaded) return;
			static const auto* s_light = new RE::BSFixedString("attackStartLeftHand");
			static const auto* s_power = new RE::BSFixedString("attackPowerStartInPlaceLeftHand");
			const auto& name = data.data.flags.any(RE::AttackData::AttackFlag::kPowerAttack) ? *s_power : *s_light;
			const auto* race = pc->GetRace();
			const auto* map = race ? race->attackDataMap.get() : nullptr;
			if (map && map->attackDataMap.find(name) != map->attackDataMap.end()) data.event = name;
		}

		bool Melee(const RE::TESForm* form)
		{
			const auto* weapon = form ? form->As<RE::TESObjectWEAP>() : nullptr;
			return weapon && !weapon->IsHandToHandMelee() && !weapon->IsBow() && !weapon->IsCrossbow() && !weapon->IsStaff();
		}

		bool Alone(RE::PlayerCharacter* pc)
		{
			if (!GetConfig().enabled || !GetConfig().poseEngine || !GetConfig().mountedLeftHand || !pc->IsOnMount() || !Melee(pc->GetEquippedObject(true)) || Melee(pc->GetEquippedObject(false))) return false;
			const auto* st = pc->AsActorState();
			RE::NiPointer<RE::Actor> mount;
			return st && st->GetSitSleepState() == RE::SIT_SLEEP_STATE::kIsSitting && pc->GetMount(mount) && mount && mount->IsHorse();
		}

		bool Armed(RE::PlayerCharacter* pc) { return Alone(pc) && pc->AsActorState()->IsWeaponDrawn(); }
	}

	namespace
	{
		int g_asked{ -1 };
		ULONGLONG g_next{ 0 }, g_until{ 0 }, g_moves{ 0 };
		bool g_draws{ false };

		void Ask(RE::PlayerCharacter* pc)
		{
			const auto now = ::GetTickCount64();
			if (g_asked < 0 || now < g_next) return;
			const bool draw = g_asked == 1;
			const bool still = !pc->GetEquippedObject(false) && Alone(pc) && pc->AsActorState()->GetWeaponState() == (draw ? RE::WEAPON_STATE::kSheathed : RE::WEAPON_STATE::kDrawn);
			const bool taken = still && pc->NotifyAnimationGraph(draw ? "WeapEquip" : "Unequip");
			g_next = now + 100;
			if (taken) {
				g_moves = now + 1200;
				g_draws = draw;
			}
			if (still && !taken && now < g_until) return;
			g_asked = -1;
			static int s_logs = 0;
			if (still && GetConfig().logDiagnostics && s_logs++ < 20) logger::info("Mounted left weapon: {} by the riding graph, the game does not ({})", draw ? "drawn" : "put away", taken ? "taken" : "refused");
		}

		void Lead(RE::PlayerCharacter* pc)
		{
			static ULONGLONG s_next = 0;
			static bool s_back = false;
			const auto now = ::GetTickCount64();
			if (g_asked == 1 || g_moves != 0 || now < s_next) return;
			s_next = now + 100;
			int at = 1;
			if (!pc->GetGraphVariableInt("currentDefaultState", at)) return;
			static int s_was = -1, s_logs = 0;
			if (at != std::exchange(s_was, at) && GetConfig().logDiagnostics && s_logs++ < 40) logger::info("Mounted left weapon: the riding graph is in state {}{}", at, at == 0 ? ", led back" : "");
			if (at == 0) s_back = pc->NotifyAnimationGraph("WeapEquip");
			else if (at == 10 && s_back) pc->NotifyAnimationGraph("WeapEquip_Out");
			else if (at == 1) s_back = false;
		}

		void Show(RE::PlayerCharacter* pc)
		{
			const auto* item = pc->GetEquippedObject(true);
			for (const bool first : { false, true }) {
				const auto& biped = pc->GetBiped(first);
				for (unsigned slot = 0; biped && slot < RE::BIPED_OBJECTS::kEditorTotal; ++slot) {
					const auto& part = biped->objects[slot];
					if (part.item != item || !part.partClone || !part.partClone->GetAppCulled()) continue;
					part.partClone->SetAppCulled(false);
					static int s_logs = 0;
					if (GetConfig().logDiagnostics && s_logs++ < 20) logger::info("Mounted left weapon: drawn, but hidden in {} person: shown", first ? "first" : "third");
				}
			}
		}
	}

	bool Active() { return g_active.load(std::memory_order_relaxed); }
	bool Moves() { return g_moves != 0; }

	void AfterDraw(RE::PlayerCharacter* pc, bool a_draw)
	{
		if (!pc || REL::Module::IsVR() || pc->GetEquippedObject(false) || !Alone(pc)) return;

		if (pc->AsActorState()->GetWeaponState() != (a_draw ? RE::WEAPON_STATE::kSheathed : RE::WEAPON_STATE::kDrawn)) return;
		static ULONGLONG s_next[2]{};
		const auto now = ::GetTickCount64();
		if (now < s_next[a_draw]) return;
		s_next[a_draw] = now + 1200;
		s_next[!a_draw] = 0;
		g_asked = a_draw;
		g_next = 0;
		g_until = now + 2500;
		Ask(pc);
	}

	bool PutAway(RE::PlayerCharacter* pc)
	{
		if (!pc || REL::Module::IsVR() || pc->GetEquippedObject(false) || !Alone(pc) || pc->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kDrawn) return false;
		AfterDraw(pc, false);
		return true;
	}

	void Update()
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (pc && g_asked >= 0) Ask(pc);
		if (g_moves != 0 && (!pc || !Alone(pc) || ::GetTickCount64() > g_moves || pc->AsActorState()->GetWeaponState() == (g_draws ? RE::WEAPON_STATE::kDrawn : RE::WEAPON_STATE::kSheathed))) g_moves = 0;
		auto* process = pc ? pc->GetActorRuntimeData().currentProcess : nullptr;
		auto* high = process ? process->high : nullptr;
		const auto* was = high ? high->attackData.get() : nullptr;

		const bool runs = was && was == g_ours && pc->IsOnMount() && pc->AsActorState()->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone;
		if (!runs) g_ours = nullptr;
		const bool armed = pc && !REL::Module::IsVR() && Armed(pc), active = armed || (pc && runs && !REL::Module::IsVR());
		g_active.store(active, std::memory_order_relaxed);
		if (pc && !REL::Module::IsVR() && pc->IsOnMount() && pc->AsActorState()->GetWeaponState() == RE::WEAPON_STATE::kDrawn) {
			if (Melee(pc->GetEquippedObject(true))) Show(pc);
			if (armed && pc->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone) Lead(pc);
		}
		if (!active || runs) return;
		if (!was || was->IsLeftAttack() || !was->event.c_str() || !std::string_view(was->event).contains("_MC_")) return;
		auto* own = RE::BGSAttackData::Create();
		if (!own) return;
		own->event = was->event;
		own->data = was->data;
		own->data.flags.set(RE::AttackData::AttackFlag::kChargeAttack);
		NameForPrecision(pc, *own);
		static int s_logs = 0;
		if (GetConfig().logDiagnostics && s_logs++ < 40) logger::info("Mounted left weapon: {} strikes with the left hand (as {})", was->event.c_str(), own->event.c_str());
		high->attackData.reset(own);
		g_ours = own;
	}
}
