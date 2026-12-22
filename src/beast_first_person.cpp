// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "beast_first_person.h"

#include "config.h"

namespace VPC::BeastFirstPerson
{
	namespace
	{
		constexpr float kSettleTime = 0.15f;
		constexpr float kRetryTime = 0.25f;
		constexpr int kMaxTries = 6;

		const void* g_doneGraph{ nullptr };
		const void* g_pendingGraph{ nullptr };
		const void* g_race{ nullptr };
		float g_timer{ 0.0f };
		int g_tries{ 0 };

		bool ContainsNoCase(std::string_view a_hay, std::string_view a_needle)
		{
			if (a_needle.size() > a_hay.size()) return false;
			for (std::size_t i = 0; i + a_needle.size() <= a_hay.size(); ++i) {
				bool eq = true;
				for (std::size_t j = 0; j < a_needle.size() && eq; ++j) {
					eq = std::tolower(static_cast<unsigned char>(a_hay[i + j])) == std::tolower(static_cast<unsigned char>(a_needle[j]));
				}
				if (eq) return true;
			}
			return false;
		}

		const RE::BShkbAnimationGraph* ActiveFirstPersonGraph(RE::PlayerCharacter* a_pc)
		{
			RE::BSAnimationGraphManagerPtr manager;
			if (!a_pc->GetAnimationGraphManager(manager) || !manager) return nullptr;
			auto& rt = manager->GetRuntimeData();
			RE::BSSpinLockGuard lk(rt.updateLock);
			if (rt.activeGraph >= manager->graphs.size()) return nullptr;
			const auto* graph = manager->graphs[rt.activeGraph].get();
			if (!graph || !graph->projectName.c_str()) return nullptr;
			return ContainsNoCase(graph->projectName.c_str(), "firstperson") ? graph : nullptr;
		}

		bool SpellInHand(RE::PlayerCharacter* a_pc)
		{
			for (const bool left : { false, true }) {
				const auto* obj = a_pc->GetEquippedObject(left);
				if (obj && (obj->Is(RE::FormType::Spell) || obj->Is(RE::FormType::Scroll))) return true;
			}
			return false;
		}

		void LogGraphState(RE::PlayerCharacter* a_pc, const char* a_when)
		{
			std::int32_t itemState = -99, right = -99, left = -99;
			bool equipOk = false, attackReady = false, equipping = false;
			a_pc->GetGraphVariableInt("iEquippedItemState", itemState);
			a_pc->GetGraphVariableInt("iRightHandEquipped", right);
			a_pc->GetGraphVariableInt("iLeftHandEquipped", left);
			a_pc->GetGraphVariableBool("bEquipOK", equipOk);
			a_pc->GetGraphVariableBool("IsAttackReady", attackReady);
			a_pc->GetGraphVariableBool("IsEquipping", equipping);
			logger::info("Beast form first person: graph {} - iEquippedItemState={} iRightHandEquipped={} iLeftHandEquipped={} "
						 "bEquipOK={} IsAttackReady={} IsEquipping={}",
				a_when, itemState, right, left, equipOk, attackReady, equipping);
		}

		const void* g_checkGraph{ nullptr };
		float g_checkTimer{ -1.0f };
	}

	void ResetState()
	{
		g_doneGraph = nullptr;
		g_pendingGraph = nullptr;
		g_race = nullptr;
		g_timer = 0.0f;
		g_tries = 0;
		g_checkGraph = nullptr;
		g_checkTimer = -1.0f;
	}

	void Update(float dt)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* controls = RE::MenuControls::GetSingleton();
		auto* cam = RE::PlayerCamera::GetSingleton();
		auto* st = pc ? pc->AsActorState() : nullptr;
		if (!GetConfig().beastFirstPersonDraw || !pc || !controls || !cam || !st || !controls->InBeastForm() || !cam->IsInFirstPerson() || pc->IsDead()) {
			ResetState();
			return;
		}
		const auto* graph = ActiveFirstPersonGraph(pc);
		if (!graph) return;
		const void* race = pc->GetRace();
		if (g_checkTimer > 0.0f) {
			g_checkTimer -= dt;
			if (g_checkTimer <= 0.0f && graph == g_checkGraph) LogGraphState(pc, "0.6 s after WeapEquip");
		}
		if (graph == g_doneGraph && race == g_race) return;
		if (graph != g_pendingGraph || race != g_race) {
			g_pendingGraph = graph;
			g_race = race;
			g_doneGraph = nullptr;
			g_timer = kSettleTime;
			g_tries = 0;
			return;
		}
		g_timer -= dt;
		if (g_timer > 0.0f) return;

		const auto state = st->GetWeaponState();
		if (state == RE::WEAPON_STATE::kSheathed) {
			g_doneGraph = graph;
			logger::info("Beast form first person: weapon sheathed, first-person graph left as it is");
			return;
		}
		if (state != RE::WEAPON_STATE::kDrawn) {
			g_timer = kRetryTime;
			return;
		}
		if (SpellInHand(pc)) {
			g_doneGraph = graph;
			logger::info("Beast form first person: spell in hand, draw sync skipped");
			return;
		}
		if (g_tries == 0) LogGraphState(pc, "before WeapEquip");
		++g_tries;
		const bool taken = pc->NotifyAnimationGraph("WeapEquip");
		if (taken || g_tries >= kMaxTries) {
			g_doneGraph = graph;
			g_checkGraph = graph;
			g_checkTimer = 0.6f;
			logger::info("Beast form first person: WeapEquip sent to the first-person graph (try {}), {}", g_tries,
				taken ? "taken" : "not taken, giving up");
		} else {
			g_timer = kRetryTime;
		}
	}
}
