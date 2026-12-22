// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#undef GetObject

#include "beast_hands.h"

#include "config.h"
#include "offsets.h"

namespace VPC::BeastHands
{
	namespace
	{
		RE::FormID g_right = 0;
		RE::FormID g_left = 0;
		bool g_wasBeast = false;
		bool g_pending = false;
		float g_wait = 0.0f;
		float g_timeout = 0.0f;
		int g_sheatheAsks = 0;
		float g_askCooldown = 0.0f;
		bool g_redraw = false;
		bool g_raceWasBeast = false;
		bool g_flagLinger = false;

		using UnequipInnerFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*, std::uint64_t);
		UnequipInnerFn g_prevUnequip = nullptr;
		std::atomic<bool> g_strayDropped{ false };
		std::atomic<int> g_strayLogged{ 0 };
		bool g_loadCheck = true;
		float g_loadDelay = 3.0f;

		constexpr RE::FormID kUnarmed = 0x000001F4;

		bool IsPlayableRace(RE::Actor* a_actor)
		{
			auto* race = a_actor->GetRace();
			return race && race->data.flags.any(RE::RACE_DATA::Flag::kPlayable);
		}

		bool IsTwoHanded(const RE::TESObjectWEAP* a_weap)
		{
			return a_weap && (a_weap->IsTwoHandedSword() || a_weap->IsTwoHandedAxe() || a_weap->IsBow() || a_weap->IsCrossbow());
		}

		RE::FormID Restorable(RE::TESForm* a_form)
		{
			if (!a_form || a_form->GetFormID() == kUnarmed) return 0;
			if (const auto* weap = a_form->As<RE::TESObjectWEAP>()) {
				return weap->IsBound() ? 0 : a_form->GetFormID();
			}
			if (const auto* armo = a_form->As<RE::TESObjectARMO>()) {
				return armo->IsShield() ? a_form->GetFormID() : 0;
			}
			return a_form->Is(RE::FormType::Light) ? a_form->GetFormID() : 0;
		}

		std::string Name(const RE::TESForm* a_form)
		{
			if (!a_form) return "nothing";
			const char* n = a_form->GetName();
			return std::format("{} [{:08X}]", (n && n[0]) ? n : "(no name)", a_form->GetFormID());
		}

		std::string Name(RE::FormID a_id) { return a_id ? Name(RE::TESForm::LookupByID(a_id)) : "nothing"; }

		std::int32_t CountOf(RE::PlayerCharacter* a_pc, RE::TESBoundObject* a_obj)
		{
			const auto inv = a_pc->GetInventory([a_obj](RE::TESBoundObject& o) { return &o == a_obj; });
			const auto it = inv.find(a_obj);
			return it != inv.end() ? it->second.first : 0;
		}

		const RE::BGSEquipSlot* HandSlot(bool a_left)
		{
			auto* dom = RE::BGSDefaultObjectManager::GetSingleton();
			return dom ? dom->GetObject<RE::BGSEquipSlot>(a_left ? RE::DEFAULT_OBJECT::kLeftHandEquip : RE::DEFAULT_OBJECT::kRightHandEquip) : nullptr;
		}

		int ClearStaleWornMarks(RE::PlayerCharacter* a_pc, const char* a_when)
		{
			auto* changes = a_pc->GetInventoryChanges();
			if (!changes || !changes->entryList) return 0;
			const auto* right = a_pc->GetEquippedObject(false);
			const auto* left = a_pc->GetEquippedObject(true);
			int cleared = 0;
			for (auto* entry : *changes->entryList) {
				if (!entry || !entry->object || !entry->extraLists || !entry->object->Is(RE::FormType::Weapon)) continue;
				for (auto* xList : *entry->extraLists) {
					if (!xList) continue;
					if (left != entry->object && xList->HasType(RE::ExtraDataType::kWornLeft)) {
						xList->RemoveByType(RE::ExtraDataType::kWornLeft);
						++cleared;
						logger::info("Beast form hands: {}: {} was marked worn in the left hand, the hand holds {}. Mark cleared", a_when,
							Name(entry->object), Name(left));
					}
					if (right != entry->object && xList->HasType(RE::ExtraDataType::kWorn)) {
						xList->RemoveByType(RE::ExtraDataType::kWorn);
						++cleared;
						logger::info("Beast form hands: {}: {} was marked worn in the right hand, the hand holds {}. Mark cleared", a_when,
							Name(entry->object), Name(right));
					}
				}
			}
			return cleared;
		}

		bool IsStrayHandUnequip(RE::Actor* a_actor, RE::TESBoundObject* a_object)
		{
			const auto* weap = a_object->As<RE::TESObjectWEAP>();
			if (!weap || weap->IsBound() || a_object->GetFormID() == kUnarmed) return false;
			const auto* st = a_actor->AsActorState();
			if (!st || st->GetWeaponState() == RE::WEAPON_STATE::kSheathed) return false;
			if (!IsPlayableRace(a_actor)) return false;
			return a_actor->GetEquippedObject(false) != a_object && a_actor->GetEquippedObject(true) != a_object;
		}

		void GuardedUnequip(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, RE::TESBoundObject* a_object, std::uint64_t a_unk)
		{
			const auto& cfg = GetConfig();
			if (a_actor && a_object && cfg.enabled && cfg.restoreHandsAfterBeastForm && a_actor->IsPlayerRef() && IsStrayHandUnequip(a_actor, a_object)) {
				g_strayDropped = true;
				if (g_strayLogged.fetch_add(1) < 40) {
					logger::info("Beast form hands: dropped an unequip request for {} (in neither hand: R={} L={}, weapon out)", Name(a_object),
						Name(a_actor->GetEquippedObject(false)), Name(a_actor->GetEquippedObject(true)));
				}
				return;
			}
			g_prevUnequip(a_mgr, a_actor, a_object, a_unk);
		}

		void Restore(RE::PlayerCharacter* a_pc)
		{
			auto* mgr = RE::ActorEquipManager::GetSingleton();
			auto* wantR = g_right ? RE::TESForm::LookupByID<RE::TESBoundObject>(g_right) : nullptr;
			auto* wantL = g_left ? RE::TESForm::LookupByID<RE::TESBoundObject>(g_left) : nullptr;
			if (!mgr) return;
			const auto* weapR = wantR ? wantR->As<RE::TESObjectWEAP>() : nullptr;
			if (wantR && wantL == wantR && IsTwoHanded(weapR)) wantL = nullptr;
			const bool pair = wantR && wantL == wantR;

			const int stale = ClearStaleWornMarks(a_pc, "after the change back");
			const std::string before = std::format("R={} L={}", Name(a_pc->GetEquippedObject(false)), Name(a_pc->GetEquippedObject(true)));

			if (wantR && CountOf(a_pc, wantR) >= 1 && a_pc->GetEquippedObject(false) != wantR) {
				mgr->EquipObject(a_pc, wantR, nullptr, 1, IsTwoHanded(weapR) ? nullptr : HandSlot(false), false, false, false, false);
			}
			if (wantL && CountOf(a_pc, wantL) >= (pair ? 2 : 1) && a_pc->GetEquippedObject(true) != wantL) {
				const RE::BGSEquipSlot* slot = HandSlot(true);
				if (const auto* armo = wantL->As<RE::TESObjectARMO>()) {
					slot = armo->GetEquipSlot();
				} else if (const auto* light = wantL->As<RE::TESObjectLIGH>()) {
					slot = light->GetEquipSlot();
				}
				mgr->EquipObject(a_pc, wantL, nullptr, 1, slot, false, false, false, false);
			}
			logger::info("Beast form hands: restored after the change back. Wanted R={} L={}; before {}; now R={} L={}; stale worn marks cleared {}",
				Name(g_right), Name(g_left), before, Name(a_pc->GetEquippedObject(false)), Name(a_pc->GetEquippedObject(true)), stale);
		}
	}

	void ResetState()
	{
		g_right = g_left = 0;
		g_wasBeast = g_pending = g_redraw = g_raceWasBeast = g_flagLinger = false;
		g_wait = g_timeout = g_askCooldown = 0.0f;
		g_sheatheAsks = 0;
		g_loadCheck = true;
		g_loadDelay = 3.0f;
	}

	void Update(float dt)
	{
		const auto& cfg = GetConfig();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* controls = RE::MenuControls::GetSingleton();
		auto* st = pc ? pc->AsActorState() : nullptr;
		if (!cfg.enabled || !cfg.restoreHandsAfterBeastForm || !pc || !controls || !st || pc->IsDead() || !pc->Is3DLoaded()) {
			return;
		}

		const bool raceBeast = !IsPlayableRace(pc);
		const bool flag = controls->InBeastForm();
		if (g_raceWasBeast && !raceBeast) g_flagLinger = true;
		g_raceWasBeast = raceBeast;
		if (!flag) g_flagLinger = false;
		if (raceBeast || (flag && !g_flagLinger)) {
			if (!g_wasBeast) {
				logger::info("Beast form hands: beast form entered, remembered R={} L={}", Name(g_right), Name(g_left));
			}
			g_wasBeast = true;
			g_pending = false;
			return;
		}
		if (g_wasBeast) {
			g_wasBeast = false;
			if (g_right || g_left) {
				g_pending = true;
				g_wait = 0.4f;
				g_timeout = 60.0f;
				g_sheatheAsks = 0;
				g_askCooldown = 0.0f;
				g_redraw = false;
				logger::info("Beast form hands: human again (R={} L={}, weapon state {})", Name(pc->GetEquippedObject(false)),
					Name(pc->GetEquippedObject(true)), static_cast<int>(st->GetWeaponState()));
			}
		}
		if (g_pending) {
			g_wait -= dt;
			g_timeout -= dt;
			g_askCooldown -= dt;
			if (g_wait > 0.0f) return;
			const auto ws = st->GetWeaponState();
			if (ws != RE::WEAPON_STATE::kSheathed) {
				if (ws == RE::WEAPON_STATE::kDrawn && g_askCooldown <= 0.0f && g_sheatheAsks < 3 && !pc->IsAttacking()) {
					++g_sheatheAsks;
					g_askCooldown = 3.0f;
					g_redraw = true;
					pc->DrawWeaponMagicHands(false);
					logger::info("Beast form hands: weapon out after the change back, sheathing first (try {})", g_sheatheAsks);
				}
				if (g_timeout <= 0.0f) {
					g_pending = false;
					logger::info("Beast form hands: the weapon was never sheathed within 60 s, hands left as they are (R={} L={})",
						Name(pc->GetEquippedObject(false)), Name(pc->GetEquippedObject(true)));
				}
				return;
			}
			Restore(pc);
			if (g_redraw) pc->DrawWeaponMagicHands(true);
			g_pending = false;
			return;
		}
		if (g_strayDropped && st->GetWeaponState() == RE::WEAPON_STATE::kSheathed) {
			g_strayDropped = false;
			ClearStaleWornMarks(pc, "after a dropped unequip request");
		}
		if (g_loadCheck && (g_loadDelay -= dt) <= 0.0f && st->GetWeaponState() == RE::WEAPON_STATE::kSheathed) {
			g_loadCheck = false;
			const int n = ClearStaleWornMarks(pc, "after loading");
			if (n == 0 && cfg.logDiagnostics) logger::info("Beast form hands: after loading: no stale worn marks");
		}
		g_right = Restorable(pc->GetEquippedObject(false));
		g_left = Restorable(pc->GetEquippedObject(true));
	}

	void OnDataLoaded()
	{
		if (!GetConfig().restoreHandsAfterBeastForm) return;

		const std::uintptr_t site = RELOCATION_ID(37945, 38901).address() + REL::Relocate(0x138, 0x1B9);
		const auto* code = reinterpret_cast<const std::uint8_t*>(site);
		if (code[0] != 0xE8) {
			logger::info("Beast form hands: unequip guard NOT installed (no CALL at the site)");
			return;
		}
		const std::uintptr_t target = site + 5 + *reinterpret_cast<const std::int32_t*>(code + 1);
		if (Offsets::IsInsideGameImage(target)) {
			logger::info("Beast form hands: unequip guard not needed (no other plugin on the unequip call)");
			return;
		}
		g_prevUnequip = reinterpret_cast<UnequipInnerFn>(SKSE::GetTrampoline().write_call<5>(site, &GuardedUnequip));
		logger::info("Beast form hands: unequip guard installed at {:X} (previous target {:X})", site, target);
	}
}
