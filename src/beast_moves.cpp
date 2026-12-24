// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "beast_moves.h"

#include "beast_combat.h"
#include "config.h"
#include "offsets.h"

namespace VPC::BeastMoves
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Action = RE::DEFAULT_OBJECT;
		using Flag = RE::AttackData::AttackFlag;

		constexpr const char* kDual = "AttackStartDual";
		constexpr const char* kDualRunning = "AttackStartDualRunning";
		constexpr const char* kBackHand = "AttackStartBackHand";
		constexpr float kLordStrike = 60.0f;
		constexpr float kLordShoveDamage = 0.30f;
		constexpr float kLordShoveStagger = 1.0f;

		int g_logs = 0;

		constexpr auto kRowEnds = std::chrono::milliseconds(2500);
		Clock::time_point g_dualAt{};
		bool g_second = false;

		const RE::BSFixedString& Own(Move a_move)
		{
			static const auto* s_names = new std::array<RE::BSFixedString, 4>{ RE::BSFixedString("VPC_Dual"), RE::BSFixedString("VPC_DualPower"), RE::BSFixedString("VPC_Shove"),
				RE::BSFixedString("VPC_Dual2") };
			return (*s_names)[a_move == Move::kDual && g_second && Clock::now() - g_dualAt < kRowEnds ? 3 : static_cast<std::size_t>(a_move)];
		}

		const char* Name(Move a_move) { return a_move == Move::kDual ? "dual attack" : a_move == Move::kPower ? "dual power attack" : "shove"; }

		const RE::BGSAttackData* RaceData(const RE::Actor* a_actor, const char* a_event)
		{
			const auto* race = a_actor->GetRace();
			const auto* map = race ? race->attackDataMap.get() : nullptr;
			if (!map) return nullptr;
			const auto it = map->attackDataMap.find(RE::BSFixedString(a_event));
			return it != map->attackDataMap.end() ? it->second.get() : nullptr;
		}

		const RE::BGSAttackData* WolfData(const RE::Actor* a_actor, Move a_move)
		{
			if (a_move == Move::kShove) return RaceData(a_actor, kBackHand);
			const auto* one = RaceData(a_actor, kDual);
			const auto* two = RaceData(a_actor, kDualRunning);
			if (!one || !two) return one ? one : two;
			const bool oneStronger = one->data.damageMult != two->data.damageMult ? one->data.damageMult > two->data.damageMult :
			                                                                         one->data.flags.any(Flag::kPowerAttack) || !two->data.flags.any(Flag::kPowerAttack);
			return (a_move == Move::kPower) == oneStronger ? one : two;
		}

		class Scope
		{
		public:
			explicit Scope(Swap& a_swap) { t_swap = &a_swap; }
			~Scope() { t_swap = nullptr; }
			Scope(const Scope&) = delete;
			Scope& operator=(const Scope&) = delete;
		};

		class MoveFree
		{
		public:
			explicit MoveFree(RE::PlayerCharacter* a_pc) :
				pc_(BeastCombat::GraphFlag(a_pc, kFlag) ? a_pc : nullptr)
			{
				if (pc_) pc_->SetGraphVariableBool(kFlag, false);
			}
			~MoveFree()
			{
				if (pc_ && !taken) pc_->SetGraphVariableBool(kFlag, true);
			}
			MoveFree(const MoveFree&) = delete;
			MoveFree& operator=(const MoveFree&) = delete;
			bool taken{ false };

		private:
			static constexpr const char* kFlag = "bFailMoveStart";
			RE::PlayerCharacter* pc_;
		};

		void LordData(RE::PlayerCharacter* a_pc, RE::HighProcessData* a_high, Move a_move)
		{
			const auto* was = a_high->attackData.get();
			auto* own = was ? RE::BGSAttackData::Create() : nullptr;
			if (!own) return;
			own->event = was->event;
			own->data = was->data;
			auto& data = own->data;
			data.attackAngle = 0.0f;
			data.strikeAngle = std::max(data.strikeAngle, kLordStrike);
			if (a_move == Move::kShove) {
				data.damageMult = kLordShoveDamage;
				data.staggerOffset = kLordShoveStagger;
				data.attackSpell = nullptr;
			}

			if (const auto* dual = RaceData(a_pc, kDual)) own->event = dual->event;
			a_high->attackData.reset(own);
		}
	}

	IdleEvent::IdleEvent(RE::PlayerCharacter* a_pc, const RE::BSFixedString& a_event)
	{
		static RE::TESIdleForm* s_idle = [] {
			auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(0x000615A9u);
			const bool ok = idle && _stricmp(idle->animEventName.c_str(), kBackHand) == 0;
			logger::info("Beast attack: the werewolf's dual attack idle {}", ok ? "found" : idle ? "asks for another event here, left alone" : "NOT found");
			return ok ? idle : nullptr;
		}();
		if (!s_idle || !RaceData(a_pc, a_event.c_str()) || !BeastCombat::KnowsEvent(a_pc, a_event.c_str())) return;
		idle_ = s_idle;
		saved_ = idle_->animEventName;
		idle_->animEventName = a_event;
	}

	IdleEvent::~IdleEvent()
	{
		if (idle_) idle_->animEventName = saved_;
	}

	bool ClawsAnyTime(RE::PlayerCharacter* a_pc)
	{
		return BeastCombat::IsWolf(a_pc) && !Offsets::InMidair(a_pc) && BeastCombat::KnowsEvent(a_pc, "VPC_Left");
	}

	Claw::Claw(RE::PlayerCharacter* a_pc, bool a_left)
	{
		if (t_swap || !ClawsAnyTime(a_pc)) return;
		static const auto* s_names = new std::array<RE::BSFixedString, 2>{ RE::BSFixedString("VPC_Right"), RE::BSFixedString("VPC_Left") };
		swap_ = { a_left ? "AttackStartLeft" : "AttackStartRight", &(*s_names)[a_left ? 1 : 0], true };
		t_swap = &swap_;
		on_ = true;
	}

	Claw::~Claw()
	{
		if (on_) t_swap = nullptr;
	}

	bool Ready(RE::PlayerCharacter* a_pc)
	{
		return BeastCombat::KnowsEvent(a_pc, Own(Move::kDual).c_str()) && (!BeastCombat::IsWolf(a_pc) || (WolfData(a_pc, Move::kDual) && WolfData(a_pc, Move::kShove)));
	}

	bool CostsStamina(RE::PlayerCharacter* a_pc, Move a_move)
	{
		if (!BeastCombat::IsWolf(a_pc)) return a_move == Move::kPower;
		const auto* data = WolfData(a_pc, a_move);
		return data && data->data.flags.any(Flag::kPowerAttack);
	}

	bool Notify(bool (*a_game)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&), RE::IAnimationGraphManagerHolder* a_holder, const RE::BSFixedString& a_event)
	{
		auto* swap = t_swap;
		if (!swap || !a_event.c_str() || _stricmp(a_event.c_str(), swap->expected) != 0) return a_game(a_holder, a_event);
		swap->used = a_game(a_holder, *swap->own);
		return swap->used || (swap->orGame && a_game(a_holder, a_event));
	}

	bool Try(RE::PlayerCharacter* a_pc, Move a_move)
	{
		const bool wolf = BeastCombat::IsWolf(a_pc);
		const auto* data = wolf ? WolfData(a_pc, a_move) : nullptr;
		if (wolf && !data) return false;
		const RE::BSFixedString event(wolf ? data->event.c_str() : a_move == Move::kPower ? "AttackPowerStart_Right" : "attackStartRight");
		const auto& own = Own(a_move);
		Swap swap{ event.c_str(), &own };
		bool ok = false;
		{
			MoveFree free(a_pc);
			const Scope scope(swap);
			if (wolf) {
				const IdleEvent idle(a_pc, event);
				ok = BeastCombat::Do(a_pc, Action::kActionDualAttack, false);
			} else {
				ok = BeastCombat::Do(a_pc, a_move == Move::kPower ? Action::kActionRightPowerAttack : Action::kActionRightAttack, a_move == Move::kPower);
			}
			free.taken = ok;
		}
		if (!ok) return false;
		if (a_move == Move::kDual && swap.used) {
			g_second = _stricmp(own.c_str(), "VPC_Dual2") != 0;
			g_dualAt = Clock::now();
		}
		auto* process = a_pc->GetActorRuntimeData().currentProcess;
		auto* high = process ? process->high : nullptr;
		if (!wolf && swap.used && high) LordData(a_pc, high, a_move);
		if (GetConfig().logDiagnostics && g_logs++ < 200) {
			const auto* now = high ? high->attackData.get() : nullptr;
			const auto what = now ? std::format("data {} (damage {:.2f}, power {}, stagger {:.2f}, spell {:08X})", now->event.c_str(), now->data.damageMult, now->data.flags.any(Flag::kPowerAttack) ? "yes" : "no",
										now->data.staggerOffset, now->data.attackSpell ? now->data.attackSpell->GetFormID() : 0u) :
			                        std::string("no attack data");
			logger::info("Beast moves: {} -> {}, {}", Name(a_move), swap.used ? own.c_str() : "the game's own way", what);
		}
		return true;
	}
}
