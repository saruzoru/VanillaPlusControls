// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "beast_jump.h"

#include "air_jump.h"
#include "beast_combat.h"
#include "config.h"
#include "movement_sprint_jump.h"
#include "offsets.h"
#include "tdm_builtin.h"

namespace VPC::BeastJump
{
	namespace
	{
		constexpr float kTry = 0.35f;
		constexpr float kPowerWait = 2.6f;
		constexpr float kDrawWait = 1.0f;
		constexpr float kLiftOff = 0.12f;
		constexpr float kDrawStuck = 1.5f;

		struct Request
		{
			RE::PlayerInputHandler* handler{ nullptr };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			bool open{ false };
			bool wasAir{ false };
			bool early{ false };
			int leaves{ 0 };
			bool cut{ false };
			bool asked{ false };
			bool startSent{ false }, startTaken{ false };
			float age{ 0.0f };
			float limit{ kTry };
			float sinceAsk{ 0.0f };
			int frames{ 0 };
			int tries{ 0 };
			const char* why{ nullptr };
		};
		Request g_req;
		struct WolfSprint
		{
			bool pending{}, exited{};
			float wait{}, flight{}, ground{}, next{};
		};
		WolfSprint g_sprint;
		bool g_again = false;
		float g_drawing = 0.0f;
		int g_logs = 0;
		std::atomic<std::uint32_t> g_frameThread{ 0 };
		std::recursive_mutex g_lock;
		std::atomic<std::uint32_t> g_pressThread{ 0 };
		struct Pressing
		{
			Pressing() { g_pressThread.store(::GetCurrentThreadId()); }
			~Pressing() { g_pressThread.store(0); }
		};

		std::atomic_bool g_watch{ false };
		std::mutex g_clipMutex;
		std::vector<std::string> g_clips;

		bool Diag() { return GetConfig().logDiagnostics && g_logs++ < 400; }

		void Close()
		{
			g_req = {};
			g_watch.store(false);
		}

		bool Rising(RE::PlayerCharacter* pc)
		{
			if (Offsets::InMidair(pc)) return true;
			auto* ctrl = pc->GetCharController();
			return ctrl && ctrl->context.currentState == RE::hkpCharacterStateType::kJumping;
		}

		bool Attacking(RE::PlayerCharacter* pc) { return pc->AsActorState()->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone; }

		void ResumeSprint(RE::PlayerCharacter* pc, float dt)
		{
			auto& s = g_sprint;
			if (!s.pending) return;
			const auto* st = pc->AsActorState();
			const auto* map = RE::ControlMap::GetSingleton();
			if (!Movement::IsSprintHeld() || !GetConfig().allowSprintJump || !BeastCombat::IsWolf(pc) ||
				!st || !map || !map->IsMovementControlsEnabled() || TDMBuiltin::IsPlayerAIControlled(pc) ||
				Attacking(pc) || pc->IsBlocking() || st->IsSneaking() || pc->IsDead() || pc->IsInKillMove() || st->IsSwimming()) {
				s = {};
				return;
			}
			if (Rising(pc)) {
				if (s.ground > 0.0f) s = {};
				else s.flight += dt;
				return;
			}
			if (s.flight == 0.0f) {
				if ((s.wait += dt) > 0.25f) s = {};
				return;
			}
			s.ground += dt;
			auto* av = pc->AsActorValueOwner();
			const auto* controls = RE::PlayerControls::GetSingleton();
			const bool moving = IsActorMoving(st) || (controls && std::hypot(controls->data.moveInputVec.x, controls->data.moveInputVec.y) > 0.2f);
			if (s.flight < 0.10f || s.ground > 0.72f || g_req.open || !moving ||
				!av || av->GetActorValue(RE::ActorValue::kStamina) <= 0.0f || BeastCombat::BusyWith(pc) ||
				BeastCombat::GraphFlag(pc, "IsStaggering")) {
				s = {};
				return;
			}
			if (BeastCombat::GraphFlag(pc, "IsSprinting")) {
				if (Diag()) logger::info("Beast jump: wolf sprint graph active {:.3f} s after landing (actor={})", s.ground, st->IsSprinting());
				s = {};
				return;
			}
			if (s.ground < 0.08f || s.ground < s.next || BeastCombat::GraphFlag(pc, "bAnimationDriven")) return;
			const bool jumping = BeastCombat::GraphFlag(pc, "bInJumpState");
			if (!s.exited) {
				s.exited = true;
				if (!BeastCombat::KnowsEvent(pc, "sprintStart") || !BeastCombat::KnowsEvent(pc, "JumpFastEnd")) {
					s = {};
					return;
				}
				if (jumping) {
					const bool ok = pc->NotifyAnimationGraph("JumpFastEnd");
					if (Diag()) logger::info("Beast jump: wolf JumpFastEnd at {:.3f} s (accepted={})", s.ground, ok);
					return;
				}
			}

			s.next = s.ground + 0.085f;
			if (GetConfig().classicSprinting) pc->GetPlayerFlags().isSprinting = true;
			const bool ok = RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionSprintStart);
			if (Diag()) logger::info("Beast jump: wolf asked for all fours at {:.3f} s (accepted={}, jump={}, actor={})", s.ground, ok, jumping, st->IsSprinting());
		}

		void ClearAttack(RE::PlayerCharacter* pc)
		{
			auto* process = pc->GetActorRuntimeData().currentProcess;
			if (process && process->high) process->high->attackData.reset();
			pc->AsActorState()->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kNone;
		}

		int CasterState(RE::PlayerCharacter* pc, bool a_left)
		{
			const auto* caster = pc->GetMagicCaster(a_left ? RE::MagicSystem::CastingSource::kLeftHand : RE::MagicSystem::CastingSource::kRightHand);
			return caster ? static_cast<int>(caster->state.get()) : -1;
		}

		struct Block
		{
			const char* why{ nullptr };
			float keep{ kTry };
		};
		Block Blocked(RE::PlayerCharacter* pc)
		{
			auto* st = pc->AsActorState();
			if (const char* busy = BeastCombat::BusyWith(pc)) return { busy };
			if (auto* map = RE::ControlMap::GetSingleton(); map && !map->AreControlsEnabled(RE::UserEvents::USER_EVENT_FLAG::kJumping)) return { "jump controls off" };
			if (BeastCombat::GraphFlag(pc, "bAnimationDriven")) {
				if (Attacking(pc)) return { "a power attack that moves him", kPowerWait };
				return { "an animation that moves him (feeding, howl, transformation, end of a power attack)" };
			}
			for (const auto source : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand, RE::MagicSystem::CastingSource::kOther }) {
				const auto* caster = pc->GetMagicCaster(source);
				if (caster && (caster->state == RE::MagicCaster::State::kCharging || caster->state == RE::MagicCaster::State::kCasting)) return { "casting" };
			}
			const auto weapon = st->GetWeaponState();
			if (weapon != RE::WEAPON_STATE::kSheathed && weapon != RE::WEAPON_STATE::kDrawn && g_drawing < kDrawStuck) return { "claws coming out or going away", kDrawWait };
			return {};
		}

		void Refused(RE::PlayerCharacter* pc)
		{
			if (Diag()) {
				auto* st = pc->AsActorState();
				const auto* ctrl = pc->GetCharController();
				std::string clips;
				{
					std::lock_guard lk(g_clipMutex);
					for (const auto& clip : g_clips) clips += (clips.empty() ? "" : ", ") + clip;
				}
				logger::info("Beast jump: REFUSED {:.2f} s after the press: {} | {} tries, start event {}, jump state {}, attack state {}, animation driven {}, fail move {}, howling {}, claws {}, sprint {}, "
							 "controller state {}, flags {:X} | playing: {}",
					g_req.age, g_req.why ? g_req.why : "asked, but he stayed on the ground", g_req.tries, !g_req.startSent ? "not sent" : g_req.startTaken ? "accepted" : "not accepted",
					BeastCombat::GraphFlag(pc, "bInJumpState"), static_cast<int>(st->GetAttackState()), BeastCombat::GraphFlag(pc, "bAnimationDriven"), BeastCombat::GraphFlag(pc, "bFailMoveStart"),
					BeastCombat::GraphFlag(pc, "isHowling"), static_cast<int>(st->GetWeaponState()), st->IsSprinting(), ctrl ? static_cast<int>(ctrl->context.currentState) : -1,
					ctrl ? ctrl->flags.underlying() : 0u, clips.empty() ? "?" : clips);
			}
			Close();
		}
	}

	Answer OnPress(RE::PlayerCharacter* a_pc, RE::PlayerInputHandler* a_handler, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data, bool a_sprint)
	{
		std::lock_guard guard(g_lock);
		const Pressing pressing;
		const bool again = std::exchange(g_again, false);
		if (!GetConfig().beastJumpAnytime || !a_pc || !a_event || !a_pc->Get3D() || !BeastCombat::IsBeast(a_pc)) {
			Close();
			if (a_sprint && a_pc && a_event && Movement::IsSprintHeld() && BeastCombat::IsWolf(a_pc)) g_sprint = { true };
			return Answer::kGame;
		}
		auto* st = a_pc->AsActorState();
		const bool hover = BeastCombat::GraphFlag(a_pc, "isLevitating");
		if (hover || st->IsSwimming() || a_pc->IsOnMount() || a_pc->IsDead()) {
			Close();
			if (hover && Diag()) logger::info("Beast jump: hovering, the press is the game's own (attack state {}, spells {} {})", static_cast<int>(st->GetAttackState()), CasterState(a_pc, true), CasterState(a_pc, false));
			return Answer::kGame;
		}
		const bool air = Offsets::InMidair(a_pc);
		if (!again) {
			if (air && AirJump::Left(a_pc)) {
				Close();
				return Answer::kGame;
			}
			g_req = {};
			g_req.handler = a_handler;
			g_req.device = a_event->GetDevice();
			g_req.code = a_event->GetIDCode();
			g_req.open = true;
			{
				std::lock_guard lk(g_clipMutex);
				g_clips.clear();
			}
			g_watch.store(true);
		}
		if (air) {
			g_req.wasAir = g_req.early = true;
			g_req.limit = GetConfig().jumpInputBuffer;
			g_req.why = "in the air";
			static const bool s_otherJumps = ::GetModuleHandleW(L"BetterJumpingSE.dll") != nullptr;
			return s_otherJumps ? Answer::kGame : Answer::kTaken;
		}
		if (st->IsSprinting() && !a_sprint) {
			Close();
			return Answer::kGame;
		}
		if (const Block block = Blocked(a_pc); block.why) {
			if (block.keep > g_req.limit) g_req.limit = block.keep;
			g_req.why = block.why;
			return Answer::kTaken;
		}
		g_req.why = nullptr;

		if (g_req.leaves <= g_req.tries && BeastCombat::LeaveForJump(a_pc)) {
			++g_req.leaves;
			return Answer::kTaken;
		}
		if (Attacking(a_pc)) {
			g_req.cut = true;
			const bool ok = a_pc->NotifyAnimationGraph("attackStop");
			ClearAttack(a_pc);
			if (Diag()) logger::info("Beast jump: the claw ends for the jump (attackStop accepted={})", ok);
		}
		g_req.asked = true;
		g_req.startSent = g_req.startTaken = false;
		g_req.sinceAsk = 0.0f;
		g_req.frames = 0;
		++g_req.tries;
		if (a_sprint) {
			g_sprint = { Movement::IsSprintHeld() && BeastCombat::IsWolf(a_pc) };
			return Answer::kSprint;
		}
		const Open open(a_pc, true);
		Movement::DispatchJump(a_pc, a_handler, a_event, a_data);
		return Answer::kTaken;
	}

	Open::Open(RE::PlayerCharacter* a_pc, bool a_wanted)
	{
		if (!a_wanted || !a_pc) return;
		static RE::TESIdleForm* s_idles[2]{};
		static bool s_looked = false;
		if (!s_looked) {
			s_looked = true;
			s_idles[0] = RE::TESForm::LookupByID<RE::TESIdleForm>(0x000CDD9Du);
			if (auto* data = RE::TESDataHandler::GetSingleton()) s_idles[1] = data->LookupForm<RE::TESIdleForm>(0x000059BCu, "Dawnguard.esm");
			logger::info("Beast jump: jump idles werewolf {}, vampire lord {}", s_idles[0] ? "found" : "NOT found", s_idles[1] ? "found" : "NOT found");
		}
		for (int i = 0; i < 2; ++i) {
			if (!s_idles[i]) continue;
			idles_[i] = s_idles[i];
			saved_[i] = std::exchange(s_idles[i]->conditions.head, nullptr);
		}
		auto* ctrl = a_pc->GetCharController();

		if (ctrl && ctrl->flags.none(RE::CHARACTER_FLAGS::kCanJump) && ctrl->surfaceInfo.supportedState == RE::hkpSurfaceInfo::SupportedState::kSupported) {
			ctrl->flags.set(RE::CHARACTER_FLAGS::kCanJump);
			ctrl_ = ctrl;
		}
	}

	Open::~Open()
	{
		for (int i = 0; i < 2; ++i) {
			if (idles_[i]) idles_[i]->conditions.head = saved_[i];
		}
		if (ctrl_) ctrl_->flags.reset(RE::CHARACTER_FLAGS::kCanJump);
	}

	void NoteGraphEvent(const char* a_event, bool a_accepted)
	{
		if (!a_event || (a_event[0] != 'a' && a_event[0] != 'A' && a_event[0] != 'J' && a_event[0] != 'j')) return;
		if (const auto thread = ::GetCurrentThreadId(); thread != g_frameThread.load() && thread != g_pressThread.load()) return;
		std::unique_lock guard(g_lock, std::try_to_lock);
		if (!guard.owns_lock()) return;
		if (g_req.asked && (_stricmp(a_event, "JumpStandingStart") == 0 || _stricmp(a_event, "JumpDirectionalStart") == 0)) {
			g_req.startSent = true;
			g_req.startTaken = g_req.startTaken || a_accepted;
			return;
		}

		if (!a_accepted || _stricmp(a_event, "attackStop") != 0 || !GetConfig().enabled) return;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !BeastCombat::IsBeast(pc) || !Attacking(pc)) return;
		const int state = static_cast<int>(pc->AsActorState()->GetAttackState());
		ClearAttack(pc);
		if (Diag()) logger::info("Beast jump: attackStop sent, the game's attack state {} ends with it", state);
	}

	void NoteClip(const char* a_clip)
	{
		if (!a_clip || !g_watch.load(std::memory_order_relaxed)) return;
		std::string_view name(a_clip);
		if (const auto slash = name.find_last_of("\\/"); slash != std::string_view::npos) name.remove_prefix(slash + 1);
		std::lock_guard lk(g_clipMutex);
		if (std::find(g_clips.begin(), g_clips.end(), name) != g_clips.end()) return;
		if (g_clips.size() >= 5) g_clips.erase(g_clips.begin());
		g_clips.emplace_back(name);
	}

	void FrameBegins() { g_frameThread.store(::GetCurrentThreadId()); }

	void Update(float a_dt)
	{
		std::unique_lock guard(g_lock, std::try_to_lock);
		if (!guard.owns_lock()) return;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !pc->Get3D() || !BeastCombat::IsBeast(pc)) {
			Close();
			g_sprint = {};
			g_drawing = 0.0f;
			return;
		}
		const float dt = std::clamp(a_dt, 0.0f, 0.1f);
		ResumeSprint(pc, dt);
		const auto weapon = pc->AsActorState()->GetWeaponState();
		g_drawing = weapon == RE::WEAPON_STATE::kSheathed || weapon == RE::WEAPON_STATE::kDrawn ? 0.0f : g_drawing + dt;
		if (!g_req.open) return;
		g_req.age += dt;
		if (g_req.asked) {
			g_req.sinceAsk += dt;
			++g_req.frames;
			if (Rising(pc)) {
				if (Diag()) logger::info("Beast jump: off the ground {:.2f} s after the press ({} tries{}{}{}, start event {})", g_req.age, g_req.tries, g_req.cut ? ", out of a claw" : "",
					g_req.leaves > 0 ? ", out of a landing" : "", g_req.early ? ", pressed in the air" : "", !g_req.startSent ? "not sent" : g_req.startTaken ? "accepted" : "not accepted");
				Close();
				return;
			}
			if (g_req.sinceAsk < kLiftOff || g_req.frames < 4) return;
			g_req.asked = false;
			if (g_req.tries >= 3) {
				Refused(pc);
				return;
			}
			g_req.limit = std::max(g_req.limit, g_req.age + 0.10f);
		}
		const bool air = Offsets::InMidair(pc);
		if (g_req.wasAir && !air) {
			g_req.wasAir = false;
			g_req.limit = g_req.age + kTry;
		}
		if (g_req.age > g_req.limit) {
			if (air) Close();
			else Refused(pc);
			return;
		}
		if (air) return;
		g_again = true;
		Movement::PressJump(g_req.handler, g_req.device, g_req.code);
		if (std::exchange(g_again, false)) Close();
	}

	void ResetState()
	{
		std::lock_guard guard(g_lock);
		Close();
		g_sprint = {};
		g_again = false;
		g_drawing = 0.0f;
	}
}
