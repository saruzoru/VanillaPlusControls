// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "beast_combat.h"

#include "air_jump.h"
#include "beast_attack.h"
#include "beast_first_person.h"
#include "config.h"
#include "dual_mounted.h"
#include "hold_gate.h"
#include "keys.h"
#include "offsets.h"

namespace VPC::BeastCombat
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		enum class Form
		{
			kNone,
			kWolf,
			kVampire
		};
		enum class Want
		{
			kNone,
			kLight,
			kPower
		};

		constexpr float kWantTime = 0.35f;
		constexpr float kReask = 0.05f;
		constexpr float kEndGrace = 0.10f;
		constexpr float kFallGrace[2] = { 0.55f, 0.30f };
		constexpr float kGroundEnd = 0.25f;
		constexpr float kReexit[2] = { 0.27f, 0.16f };
		constexpr float kFallSent[2] = { 0.12f, 0.26f };
		constexpr float kDirectional = 60.0f;

		constexpr float kSwingMin[2] = { 0.28f, 0.31f };
		constexpr float kSwingMax[2] = { 0.40f, 0.50f };
		constexpr float kStrike = 0.15f;
		constexpr float kStrikeRate = 1.25f;
		constexpr float kWindRate[2] = { 3.0f, 4.0f };
		constexpr float kSwingOut = 0.10f;
		constexpr float kLandMargin = 0.06f;
		constexpr const char* kJumpEvents[] = { "JumpStandingStart", "JumpDirectionalStart", "JumpFall", "JumpFallDirectional", "JumpLand", "JumpLandDirectional" };

		std::atomic_bool g_on{ false };
		std::atomic_bool g_airNow{ false };
		std::atomic<std::int64_t> g_airClipAt{ 0 };
		std::atomic<std::int64_t> g_upClipAt{ 0 };
		std::atomic_int g_swings{ 0 };
		std::atomic_int g_hits{ 0 };
		std::atomic_int g_dropLogs{ 0 };
		thread_local bool t_ownSend = false;
		std::atomic<float> g_timeLeft{ 0.0f };
		std::atomic_bool g_undecided{ false };
		struct Swing
		{
			float hit{ 0.0f };
			float room{ 0.0f };
			float own{ 1.0f };
			float age{ 0.0f };
			float ground{ 0.0f };
			bool power{ false };
			bool logged{ false };
		};
		std::mutex g_swingMutex;
		std::unordered_map<const RE::hkbClipGenerator*, Swing> g_swing;
		std::atomic_int g_swingCount{ 0 };
		std::atomic_bool g_runningPower{ false };
		std::mutex g_poseMutex;
		AirPose g_pose;

		struct GraphCheck
		{
			const void* behavior{ nullptr };
			bool usable{ false };
			bool warned{ false };
		};
		GraphCheck g_graph;
		bool g_pressInAir[2]{ false, false };
		bool g_pressTap[2]{ false, false };
		bool g_pressPower[2]{ false, false };
		Want g_want{ Want::kNone };
		bool g_wantLeft = false;
		float g_wantAge = 0.0f, g_wantNext = 0.0f;
		int g_wantTries = 0;
		int g_exits = 0;
		bool g_exitDue = false;
		float g_jumpState = 0.0f;
		float g_sinceExit = 9.0f;
		float g_sinceLeave = 9.0f;
		bool g_ran = false;
		bool g_taken = false;
		float g_idle = 0.0f, g_ground = 0.0f;
		float g_age = 0.0f;
		bool g_wasAir = false, g_jumped = false;
		float g_airTime = 0.0f;

		float g_upAge = 0.0f;
		float g_upFirst = 0.0f;
		float g_upLast = 0.0f;
		float g_extraAge = AirJump::kNone;
		bool g_upKnown = false;
		int g_resends = 0;
		float g_resendIn = 0.0f;
		bool g_missed = false;
		float g_land = 0.0f, g_landTime = 0.0f;
		float g_body = 0.0f, g_legs = 0.0f, g_legsOut = 0.12f, g_bodyOut = 0.10f;
		int g_logs = 0;

		bool Diag()
		{
			return GetConfig().logDiagnostics && g_logs++ < 500;
		}

		bool Has(const char* a_text, std::string_view a_lower)
		{
			if (!a_text) return false;
			const std::string_view text(a_text);
			return std::search(text.begin(), text.end(), a_lower.begin(), a_lower.end(),
					   [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; }) != text.end();
		}

		Form FormOf(const RE::Actor* a_actor)
		{
			const auto* race = a_actor ? a_actor->GetRace() : nullptr;
			if (!race) return Form::kNone;
			for (const auto& slot : race->behaviorGraphs) {
				const char* path = slot.GetModel();
				if (Has(path, "werewolfbeast")) return Form::kWolf;
				if (Has(path, "vampirelord")) return Form::kVampire;
			}
			return Form::kNone;
		}

		RE::BSTSmartPointer<RE::BShkbAnimationGraph> BeastGraph(RE::PlayerCharacter* pc)
		{
			RE::BSAnimationGraphManagerPtr manager;
			if (!pc->GetAnimationGraphManager(manager) || !manager) return nullptr;
			for (const auto& graph : manager->graphs) {
				if (graph && !Has(graph->projectName.c_str(), "firstperson")) return graph;
			}
			return nullptr;
		}

		bool GraphBool(RE::PlayerCharacter* pc, const char* a_name)
		{
			const auto graph = BeastGraph(pc);
			bool out = false;
			return graph && graph->GetGraphVariableBool(a_name, out) && out;
		}

		bool InJumpState(RE::PlayerCharacter* pc) { return GraphBool(pc, "bInJumpState"); }

		bool GraphUsable(RE::PlayerCharacter* pc, Form a_form)
		{
			const auto graph = BeastGraph(pc);
			auto* behavior = graph ? graph->characterInstance.behaviorGraph.get() : nullptr;
			if (!behavior) return false;
			if (g_graph.behavior == behavior) return g_graph.usable;
			g_graph = { behavior, false, false };
			auto* data = behavior->data.get();
			auto* strings = data ? data->stringData.get() : nullptr;
			if (!strings) return false;
			const char* need[] = { "JumpFall", "JumpFallDirectional", "JumpDirectionalStart", "JumpStandingStart", "AttackStartRight", "AttackStartLeft",
				a_form == Form::kWolf ? "idleReturnToDefault" : "JumpRunningEnd" };
			const char* missing = nullptr;
			for (const char* name : need) {
				bool found = false;
				for (const auto& event : strings->eventNames) {
					if (event.c_str() && _stricmp(event.c_str(), name) == 0) {
						found = true;
						break;
					}
				}
				if (!found) missing = name;
			}
			bool value = false;
			if (!missing && !graph->GetGraphVariableBool("bInJumpState", value)) missing = "bInJumpState";
			g_graph.usable = !missing;
			logger::info("Beast air: {} graph '{}' {}{}", a_form == Form::kWolf ? "werewolf" : "vampire lord", graph->projectName.c_str(),
				missing ? "is left alone, it has no " : "has the jump states and claws this needs", missing ? missing : "");
			return g_graph.usable;
		}

		bool Send(RE::PlayerCharacter* pc, const char* a_event)
		{
			t_ownSend = true;
			const bool ok = pc->NotifyAnimationGraph(a_event);
			t_ownSend = false;
			return ok;
		}

		void Velocity(RE::PlayerCharacter* pc, float& a_flat, float& a_up)
		{
			a_flat = a_up = 0.0f;
			if (auto* ctrl = pc->GetCharController()) {
				RE::hkVector4 v{};
				ctrl->GetLinearVelocityImpl(v);
				const float inv = 1.0f / std::max(1e-5f, RE::bhkWorld::GetWorldScale());
				a_flat = std::hypot(v.quad.m128_f32[0], v.quad.m128_f32[1]) * inv;
				a_up = v.quad.m128_f32[2] * inv;
			}
		}

		bool Attacking(RE::PlayerCharacter* pc)
		{
			auto* st = pc->AsActorState();
			return st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone;
		}

		const char* Busy(RE::PlayerCharacter* pc)
		{
			auto* st = pc->AsActorState();
			if (!GetConfig().enabled) return "VPC off";
			if (!st || !pc->Get3D()) return "no 3D";
			if (pc->IsDead()) return "dead";
			if (st->IsSwimming()) return "swimming";
			if (pc->IsOnMount()) return "mounted";
			if (pc->IsInKillMove()) return "kill move";
			if (st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) return "knocked down";
			if (st->IsStaggered()) return "staggered";
			if (st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) return "furniture";
			if (st->IsFlying()) return "flying";
			if (GraphBool(pc, "bIsSynced")) return "paired animation";
			if (GraphBool(pc, "isLevitating")) return "levitating";
			if (auto* ctrl = pc->GetCharController()) {
				const auto state = ctrl->context.currentState;
				if (state != RE::hkpCharacterStateType::kOnGround && state != RE::hkpCharacterStateType::kJumping && state != RE::hkpCharacterStateType::kInAir) {
					return "climbing, flying or swimming";
				}
			}
			return nullptr;
		}

		class Grounded
		{
		public:
			explicit Grounded(RE::bhkCharacterController* a_ctrl) :
				ctrl_(a_ctrl)
			{
				if (!ctrl_) return;
				state_ = ctrl_->context.currentState;
				support_ = ctrl_->flags.any(RE::CHARACTER_FLAGS::kSupport);
				jumping_ = ctrl_->flags.any(RE::CHARACTER_FLAGS::kJumping);
				marked_ = state_ == RE::hkpCharacterStateType::kInAir;
				if (marked_) {
					Offsets::g_airInputThread.store(::GetCurrentThreadId());
					Offsets::g_airInputSeq.fetch_add(1);
				}
				ctrl_->context.currentState = RE::hkpCharacterStateType::kOnGround;
				ctrl_->flags.set(RE::CHARACTER_FLAGS::kSupport);
				ctrl_->flags.reset(RE::CHARACTER_FLAGS::kJumping);
			}
			~Grounded()
			{
				if (!ctrl_) return;
				ctrl_->context.currentState = state_;
				if (!support_) ctrl_->flags.reset(RE::CHARACTER_FLAGS::kSupport);
				if (jumping_) ctrl_->flags.set(RE::CHARACTER_FLAGS::kJumping);
				if (marked_) Offsets::g_airInputSeq.fetch_add(1);
			}
			Grounded(const Grounded&) = delete;
			Grounded& operator=(const Grounded&) = delete;

		private:
			RE::bhkCharacterController* ctrl_;
			RE::hkpCharacterStateType state_{};
			bool support_{ false }, jumping_{ false }, marked_{ false };
		};

		RE::bhkCharacterController* AirController(RE::PlayerCharacter* pc)
		{
			auto* ctrl = pc->GetCharController();
			if (!ctrl) return nullptr;
			const auto state = ctrl->context.currentState;
			return state == RE::hkpCharacterStateType::kJumping || state == RE::hkpCharacterStateType::kInAir ? ctrl : nullptr;
		}

		bool Ask(RE::PlayerCharacter* pc, Want a_want, bool a_left)
		{
			const auto action = a_want == Want::kPower ? (a_left ? RE::DEFAULT_OBJECT::kActionLeftPowerAttack : RE::DEFAULT_OBJECT::kActionRightPowerAttack) :
			                                             (a_left ? RE::DEFAULT_OBJECT::kActionLeftAttack : RE::DEFAULT_OBJECT::kActionRightAttack);
			return Do(pc, action, a_want == Want::kPower);
		}

		void Exit(RE::PlayerCharacter* pc, const char* a_for = "the claws")
		{
			const bool wolf = FormOf(pc) == Form::kWolf;
			const bool ok = Send(pc, wolf ? "idleReturnToDefault" : "JumpRunningEnd");
			if (!wolf) Send(pc, "JumpLandEnd");
			++g_exits;
			g_sinceExit = 0.0f;
			if (Diag()) logger::info("Beast air: out of the jump state for {} ({}, accepted={}, {:.2f} s in the air)", a_for, wolf ? "idleReturnToDefault" : "JumpRunningEnd", ok, g_airTime);
		}

		void LeaveJump(RE::PlayerCharacter* pc)
		{
			g_exitDue = FormOf(pc) == Form::kVampire && g_jumpState > kFallSent[0] && g_jumpState < kFallSent[1];
			if (!g_exitDue) Exit(pc);
		}

		bool Begin(RE::PlayerCharacter* pc)
		{
			if (g_on.exchange(true)) {
				g_age = g_idle = 0.0f;
				return false;
			}
			g_age = g_idle = g_ground = 0.0f;
			g_exits = 0;
			g_sinceExit = 9.0f;
			g_ran = false;
			g_swings.store(0);
			g_hits.store(0);
			g_exitDue = false;
			if (InJumpState(pc)) LeaveJump(pc);
			else if (Diag()) logger::info("Beast air: claws in the air, the graph is not in the jump state (sprint {}, {:.2f} s in the air)", pc->AsActorState()->IsSprinting(), g_airTime);
			return true;
		}

		void SetWant(RE::PlayerCharacter* pc, Want a_want, bool a_left)
		{
			if (Attacking(pc)) {
				const bool ok = Ask(pc, a_want, a_left);
				if (Diag()) logger::info("Beast air: {} {} claw during a swing, accepted={}", a_want == Want::kPower ? "power" : "light", a_left ? "left" : "right", ok);
				return;
			}
			g_want = a_want;
			g_wantLeft = a_left;
			g_wantAge = g_wantNext = 0.0f;
			g_wantTries = 0;
		}

		void End(const char* a_why)
		{
			if (!g_on.exchange(false)) return;
			g_want = Want::kNone;
			g_exitDue = false;
			if (Diag()) logger::info("Beast air: attack done ({}), {:.2f} s after the press, swings {}, hit frames {}", a_why, g_age, g_swings.load(), g_hits.load());
		}

		void EndInFall(RE::PlayerCharacter* pc, const char* a_why)
		{
			End(a_why);
			if (InJumpState(pc) || (FormOf(pc) == Form::kWolf && GraphBool(pc, "IsSprinting"))) return;
			float flat = 0.0f, up = 0.0f;
			Velocity(pc, flat, up);
			const char* event = flat > kDirectional ? "JumpFallDirectional" : "JumpFall";
			const bool ok = Send(pc, event);
			g_legsOut = 0.45f;
			if (Diag()) logger::info("Beast air: still in the air at {:.0f} u/s -> {} (accepted={})", flat, event, ok);
		}

		void EndOnGround(RE::PlayerCharacter* pc, const char* a_why)
		{
			const bool stuck = InJumpState(pc);
			if (stuck && g_sinceExit < 0.25f) return;
			End(a_why);
			if (!stuck) return;
			float flat = 0.0f, up = 0.0f;
			Velocity(pc, flat, up);
			const bool ok = Send(pc, flat > kDirectional ? "JumpLandDirectional" : "JumpLand");
			if (Diag()) logger::info("Beast air: landed with the jump state on, landing sent (accepted={})", ok);
		}

		void UpdateAttack(RE::PlayerCharacter* pc, bool a_air, float dt)
		{
			g_age += dt;
			g_sinceExit += dt;
			const char* busy = Busy(pc);
			if (busy && (g_on.load() || g_want != Want::kNone)) {
				g_want = Want::kNone;
				End(busy);
				return;
			}
			const bool attacking = Attacking(pc);
			if (g_exitDue) {
				if (a_air && InJumpState(pc)) {
					LeaveJump(pc);
					if (g_exitDue) return;
				}
				g_exitDue = false;
			}
			if (g_want != Want::kNone) {
				g_wantAge += dt;
				g_wantNext -= dt;
				if (attacking) {
					if (Diag()) logger::info("Beast air: {} {} claw started {:.2f} s after it was asked for ({} tries, in the air {})", g_want == Want::kPower ? "power" : "light",
						g_wantLeft ? "left" : "right", g_wantAge, g_wantTries, a_air);
					g_want = Want::kNone;
				} else if (g_wantAge > kWantTime) {
					if (Diag()) logger::info("Beast air: the graph took no attack in {:.2f} s ({} tries, jump state {}, in the air {})", g_wantAge, g_wantTries, InJumpState(pc), a_air);
					g_want = Want::kNone;
				} else if (g_wantNext <= 0.0f) {
					++g_wantTries;
					g_wantNext = Ask(pc, g_want, g_wantLeft) ? kReask : 0.0f;
				}
			}
			if (!g_on.load()) return;
			if (attacking) g_ran = true;
			g_idle = attacking || g_taken || g_want != Want::kNone ? 0.0f : g_idle + dt;
			g_ground = a_air ? 0.0f : g_ground + dt;
			if (a_air && g_swings.load() == 0 && g_sinceExit > kReexit[FormOf(pc) == Form::kVampire ? 1 : 0] && g_exits > 0 && g_exits < 3 && InJumpState(pc)) {
				Exit(pc);
				if (!attacking && g_want == Want::kNone && !g_taken) SetWant(pc, Want::kLight, g_wantLeft);
			}
			bool pressed = false;
			for (const bool tap : g_pressTap) pressed = pressed || tap;
			if (g_ground > kGroundEnd) {
				EndOnGround(pc, attacking ? "landed, the swing goes on" : "landed");
			} else if (g_idle > (a_air && g_ran ? kFallGrace[FormOf(pc) == Form::kVampire ? 1 : 0] : kEndGrace) && !(pressed && g_age < 0.5f)) {
				if (a_air) EndInFall(pc, g_ran ? "swing over" : "no attack");
				else EndOnGround(pc, g_ran ? "swing over on the ground" : "no attack, landed");
			}
		}

		void UpdatePose(RE::PlayerCharacter* pc, Form a_form, bool a_air, float dt)
		{
			const auto& cfg = GetConfig();
			float flat = 0.0f, up = 0.0f;
			Velocity(pc, flat, up);
			if (a_air && !g_wasAir) {
				g_airTime = g_upAge = 0.0f;
				g_upFirst = up;
				g_upKnown = false;
				g_runningPower.store(false);
				g_jumped = false;
				g_resends = 0;
				g_resendIn = 0.0f;
				g_missed = false;
			} else if (a_air) {
				g_airTime += dt;
				g_upAge += dt;
			}
			if (a_air && g_airTime < 0.10f && up > 150.0f) g_jumped = g_upKnown = true;
			const float extra = AirJump::SecondsSince();
			if (a_air && g_wasAir && up > 150.0f && (extra < g_extraAge || up - g_upLast > 150.0f)) {
				g_upAge = 0.0f;
				g_upFirst = up;
				g_upKnown = true;
				if (Diag()) logger::info("Beast air: up again at {:.0f} u/s, {:.2f} s in the air", up, g_airTime);
			}
			g_extraAge = extra;
			g_upLast = up;
			g_wasAir = a_air;

			float left = 0.0f;
			if (a_air && g_upKnown) {
				const float lost = g_upFirst - up;
				left = g_upAge < 0.08f || lost < 40.0f ? 0.80f - g_upAge : g_upAge * std::max(0.0f, g_upFirst + up) / lost;
			}
			g_timeLeft.store(std::clamp(left, 0.0f, 2.0f));

			const auto clipAt = Clock::time_point(Clock::duration(g_airClipAt.load()));

			const auto upAt = Clock::time_point(Clock::duration(g_upClipAt.load()));
			const bool shown = g_sinceLeave < 0.40f ? Clock::now() - upAt < std::chrono::milliseconds(80) :
			                                          InJumpState(pc) || Clock::now() - clipAt < std::chrono::milliseconds(80);
			const bool free = a_air && !Busy(pc);
			const bool attack = g_on.load() || Attacking(pc);

			auto* cam = RE::PlayerCamera::GetSingleton();
			const bool peoples = cam && cam->IsInFirstPerson() && !BeastFirstPerson::Active();
			const bool usable = cfg.beastAirPose && !peoples && GraphUsable(pc, a_form);

			const bool falling = g_jumped ? g_airTime > 0.04f : (g_airTime > 0.05f && up < -150.0f) || g_airTime > 0.20f;
			const bool allFours = a_form == Form::kWolf && pc->AsActorState()->IsSprinting();
			const bool body = usable && free && falling && !shown && !attack && !allFours;
			if (body && !g_missed) {
				g_missed = true;
				if (Diag()) logger::info("Beast air: {} without a jump state at {:.2f} s ({:.0f} u/s, up {:.0f}): his own {} pose covers it", g_jumped ? "a jump" : "a fall", g_airTime, flat, up,
					g_jumped ? "jump" : "fall");
			}

			g_resendIn -= dt;
			if (body && g_jumped && g_resends < 10 && g_resendIn <= 0.0f) {
				const bool late = g_airTime > 0.30f || up < 0.0f;
				const bool moving = flat > kDirectional;
				const char* event = late ? (moving ? "JumpFallDirectional" : "JumpFall") : (moving ? "JumpDirectionalStart" : "JumpStandingStart");
				Send(pc, event);
				++g_resends;
				g_resendIn = 0.06f;
				if (Diag()) logger::info("Beast air: {} sent again at {:.2f} s in the air (try {})", event, g_airTime, g_resends);
			} else if (g_missed && g_resends > 0 && g_resends < 99 && shown) {
				if (Diag()) logger::info("Beast air: the graph is in its jump state now ({:.2f} s in the air, {} tries)", g_airTime, g_resends);
				g_resends = 99;
			}

			if (body) g_bodyOut = 0.12f;
			else if (a_air && shown) g_bodyOut = 0.45f;
			else if (!a_air) g_bodyOut = 0.10f;

			const bool legs = cfg.beastJumpAttacks && free && attack && GraphUsable(pc, a_form) && (g_jumped || falling) && !(a_form == Form::kWolf && GraphBool(pc, "IsSprinting"));

			if (legs && !g_jumped && !g_on.load() && Attacking(pc) && !InJumpState(pc)) {
				Begin(pc);
				g_ran = true;
			}
			if (legs || !a_air) g_legsOut = 0.12f;
			g_body = std::clamp(g_body + (body ? dt / 0.12f : -dt / g_bodyOut), 0.0f, 1.0f);
			g_legs = std::clamp(g_legs + (legs ? dt / 0.12f : -dt / g_legsOut), 0.0f, 1.0f);

			g_landTime = a_air ? 0.0f : g_landTime + dt;
			const bool stands = cfg.beastJumpAttacks && a_form == Form::kWolf && !a_air && flat < kDirectional && g_runningPower.load() && Attacking(pc) && !Busy(pc);
			if (!a_air && !Attacking(pc) && g_landTime > 0.15f) g_runningPower.store(false);
			g_land = a_air ? 0.0f : std::clamp(g_land + (stands ? dt / 0.10f : -dt / 0.40f), 0.0f, 1.0f);
			const auto smooth = [](float x) { return x * x * (3.0f - 2.0f * x); };
			std::lock_guard lk(g_poseMutex);
			g_pose.body = smooth(g_body);
			g_pose.legs = smooth(g_legs);
			g_pose.land = smooth(g_land);
			g_pose.landTime = g_landTime;
			if (a_air) {
				g_pose.time = g_airTime;
				g_pose.jumped = g_jumped;
			}
			g_pose.wolf = a_form == Form::kWolf;
		}

		void Clear()
		{
			g_on.store(false);
			g_airNow.store(false);
			g_want = Want::kNone;
			g_exits = 0;
			g_exitDue = false;
			g_taken = false;
			g_jumpState = 0.0f;
			g_sinceLeave = 9.0f;
			for (int i = 0; i < 2; ++i) g_pressInAir[i] = g_pressTap[i] = g_pressPower[i] = false;
			g_wasAir = g_jumped = g_missed = false;
			g_airTime = g_body = g_legs = g_land = 0.0f;
			g_runningPower.store(false);
			g_timeLeft.store(0.0f);
			g_undecided.store(false);
			g_upAge = g_upFirst = g_upLast = 0.0f;
			g_extraAge = AirJump::kNone;
			g_upKnown = false;
			{
				std::lock_guard lk(g_swingMutex);
				g_swing.clear();
				g_swingCount.store(0);
			}
			std::lock_guard lk(g_poseMutex);
			g_pose = {};
		}
	}

	bool IsBeast(const RE::Actor* a_actor)
	{
		return FormOf(a_actor) != Form::kNone;
	}

	bool HasClaws(RE::PlayerCharacter* a_pc)
	{
		if (!IsBeast(a_pc)) return false;
		for (const bool left : { false, true }) {
			const auto* item = a_pc->GetEquippedObject(left);
			const auto* weapon = item ? item->As<RE::TESObjectWEAP>() : nullptr;
			if (item && (!weapon || !weapon->IsMelee())) return false;
		}
		return true;
	}

	bool IsWolf(const RE::Actor* a_actor) { return FormOf(a_actor) == Form::kWolf; }

	const char* BusyWith(RE::PlayerCharacter* a_pc) { return Busy(a_pc); }

	bool GraphFlag(RE::PlayerCharacter* a_pc, const char* a_variable) { return GraphBool(a_pc, a_variable); }

	bool LeaveForJump(RE::PlayerCharacter* a_pc)
	{
		End("a jump from the ground");
		if (!InJumpState(a_pc)) return false;
		Exit(a_pc, "the next jump");
		g_sinceLeave = 0.0f;
		return true;
	}

	bool KnowsEvent(RE::PlayerCharacter* a_pc, const char* a_event)
	{
		const auto graph = BeastGraph(a_pc);
		auto* behavior = graph ? graph->characterInstance.behaviorGraph.get() : nullptr;
		auto* data = behavior ? behavior->data.get() : nullptr;
		auto* strings = data ? data->stringData.get() : nullptr;
		if (!strings) return false;
		for (const auto& event : strings->eventNames) {
			if (event.c_str() && _stricmp(event.c_str(), a_event) == 0) return true;
		}
		return false;
	}

	bool Do(RE::PlayerCharacter* a_pc, RE::DEFAULT_OBJECT a_action, bool a_power)
	{
		auto* st = a_pc->AsActorState();
		const bool hide = st->actorState1.sprinting && FormOf(a_pc) == Form::kWolf && !GraphBool(a_pc, "IsSprinting");
		if (hide) st->actorState1.sprinting = 0;
		const LeapPower leap(a_pc, a_power);
		const Grounded ground(AirController(a_pc));
		const bool ok = RE::SourceActionMap::DoAction(a_pc, a_action);
		if (hide) st->actorState1.sprinting = 1;
		return ok;
	}

	bool EnterAir(RE::PlayerCharacter* a_pc)
	{
		if (!GraphUsable(a_pc, FormOf(a_pc))) return false;
		if (g_on.load()) return !g_exitDue;
		Begin(a_pc);
		return false;
	}

	void TakeOver(bool a_on)
	{
		g_taken = a_on;
		if (!a_on) return;
		g_want = Want::kNone;
		for (int i = 0; i < 2; ++i) g_pressTap[i] = g_pressPower[i] = false;
		g_undecided.store(false);
	}

	RE::bhkCharacterController* OnAttackButton(RE::PlayerCharacter* a_pc, const RE::ButtonEvent* a_event, bool a_left, float a_chord)
	{
		const auto& cfg = GetConfig();
		const int side = a_left ? 1 : 0;
		if (!a_pc || !a_event) return nullptr;
		const Form form = FormOf(a_pc);
		auto* st = a_pc->AsActorState();
		const bool claws = st && st->IsWeaponDrawn() && HasClaws(a_pc) && !Busy(a_pc);
		auto* air = claws && cfg.beastJumpAttacks && GraphUsable(a_pc, form) ? AirController(a_pc) : nullptr;
		g_undecided.store(!Keys::LetGo(*a_event) && a_event->HeldDuration() < HoldGate::GamePowerDelay() + 0.08f);
		if (a_event->IsDown()) {
			g_pressInAir[side] = air != nullptr;

			g_pressTap[side] = air || (claws && form == Form::kVampire && cfg.clawControls);
			g_pressPower[side] = false;
			if (air) {
				Begin(a_pc);
				g_wantLeft = a_left;
			}
		} else if (g_pressTap[side] && (Keys::LetGo(*a_event) || a_event->HeldDuration() >= a_chord)) {
			g_pressTap[side] = false;
			if (claws && Keys::LetGo(*a_event)) SetWant(a_pc, Want::kLight, a_left);
			else if (claws && g_pressInAir[side] && !Attacking(a_pc)) SetWant(a_pc, Want::kLight, a_left);
			g_wantNext = Keys::LetGo(*a_event) ? 0.0f : 0.03f;
		} else if (claws && g_pressInAir[side] && !Keys::LetGo(*a_event) && !g_pressPower[side] && a_event->HeldDuration() >= HoldGate::GamePowerDelay() + 0.03f) {
			g_pressPower[side] = true;
			if (!Attacking(a_pc) && g_on.load() && !g_ran) SetWant(a_pc, Want::kPower, a_left);
		}
		if (Keys::LetGo(*a_event)) g_pressTap[side] = false;
		auto* ctrl = g_pressInAir[side] ? air : nullptr;
		if (Keys::LetGo(*a_event)) g_pressInAir[side] = false;
		return ctrl;
	}

	bool ShouldDropGraphEvent(const char* a_event)
	{
		if (t_ownSend || !a_event || (a_event[0] != 'J' && a_event[0] != 'j') || !g_on.load() || !GetConfig().enabled) return false;
		for (int i = 0; i < static_cast<int>(std::size(kJumpEvents)); ++i) {
			if (_stricmp(a_event, kJumpEvents[i]) != 0) continue;
			if (i < 2 && !g_airNow.load()) return false;
			if (GetConfig().logDiagnostics && g_dropLogs.fetch_add(1) < 120) logger::info("Beast air: {} dropped, the claws are out", kJumpEvents[i]);
			return true;
		}
		return false;
	}

	void NoteGraphEvent(const char* a_tag)
	{
		if (a_tag && _stricmp(a_tag, "HitFrame") == 0) BeastAttack::NoteHit();
		if (a_tag && _strnicmp(a_tag, "InitiateStart", 13) == 0) BeastAttack::NoteOpen();
		if (!g_on.load() || !a_tag) return;
		const bool swing = _stricmp(a_tag, "weaponSwing") == 0 || _stricmp(a_tag, "weaponLeftSwing") == 0;
		if (!swing && _stricmp(a_tag, "HitFrame") != 0) return;
		(swing ? g_swings : g_hits).fetch_add(1);
		static std::atomic_int s_logs{ 0 };
		if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 120) logger::info("Beast air: {} (in the air {})", a_tag, g_airNow.load());
	}

	void NoteClip(const char* a_clip)
	{
		if (!a_clip || Has(a_clip, "land") || (!Has(a_clip, "jump") && !Has(a_clip, "fall") && !Has(a_clip, "levitate"))) return;
		const auto now = Clock::now().time_since_epoch().count();
		g_airClipAt.store(now, std::memory_order_relaxed);
		if (!Has(a_clip, "fall")) g_upClipAt.store(now, std::memory_order_relaxed);
	}

	void NoteSwing(const RE::hkbClipGenerator* a_clip, const RE::hkbContext& a_context)
	{
		if (!a_clip || !g_on.load() || !g_airNow.load()) return;
		const bool dual = Has(a_clip->animationName.c_str(), "howlexplode");
		if (!dual && !Has(a_clip->animationName.c_str(), "attack")) return;
		if (Has(a_clip->animationName.c_str(), "ww_run") && Has(a_clip->animationName.c_str(), "power")) g_runningPower.store(true);
		Swing swing;
		const RE::hkaAnimationBinding* bound = a_clip->binding;
		if (!bound && a_clip->animationControl) bound = a_clip->animationControl->binding;
		const auto* anim = bound ? bound->animation.get() : nullptr;
		const float length = anim ? anim->duration - a_clip->cropStartAmountLocalTime - a_clip->cropEndAmountLocalTime : 0.0f;
		const auto take = [&swing](float a_time) {
			if (a_time > 0.01f && (swing.hit <= 0.0f || a_time < swing.hit)) swing.hit = a_time;
		};
		auto* data = a_context.behavior ? a_context.behavior->data.get() : nullptr;
		auto* strings = data ? data->stringData.get() : nullptr;
		for (const auto* list : { a_clip->triggers.get(), a_clip->originalTriggers.get() }) {
			if (!list || !strings) continue;
			for (const auto& trigger : list->triggers) {
				const auto id = static_cast<std::int32_t>(trigger.event.id);
				if (id < 0 || id >= static_cast<std::int32_t>(strings->eventNames.size())) continue;
				const char* name = strings->eventNames[id].c_str();
				if (name && _stricmp(name, "HitFrame") == 0) take(trigger.localTime + (trigger.relativeToEndOfClip ? length : 0.0f));
			}
		}
		if (swing.hit <= 0.0f && anim) {
			for (const auto& track : anim->annotationTracks) {
				for (const auto& note : track.annotations) {
					if (note.text.c_str() && _stricmp(note.text.c_str(), "HitFrame") == 0) take(note.time - a_clip->cropStartAmountLocalTime);
				}
			}
		}
		swing.power = dual || Has(a_clip->animationName.c_str(), "power") || Has(a_clip->animationName.c_str(), "dualattackrake");
		swing.own = a_clip->playbackSpeed > 0.1f ? a_clip->playbackSpeed : 1.0f;
		const float left = g_timeLeft.load(), natural = swing.hit / swing.own;
		const int kind = swing.power ? 1 : 0;
		swing.room = std::min(natural, std::clamp(left - kLandMargin, kSwingMin[kind], kSwingMax[kind]));
		static std::atomic_int s_logs{ 0 };
		if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 120) {
			logger::info("Beast air: {} starts, hit at {:.2f} s of the clip ({:.2f} s), {:.2f} s left in the air -> {}", a_clip->animationName.c_str(), swing.hit, natural, left,
				swing.hit <= 0.0f ? "no hit event in it, own speed" : swing.room >= natural - 0.005f ? "own speed" : std::format("hit after {:.2f} s", swing.room));
		}
		if (swing.hit <= 0.0f || swing.room >= natural - 0.005f) return;
		std::lock_guard lk(g_swingMutex);
		g_swing.insert_or_assign(a_clip, swing);
		g_swingCount.store(static_cast<int>(g_swing.size()));
	}

	float SwingDt(const RE::hkbClipGenerator* a_clip, float a_dt)
	{
		if (g_swingCount.load(std::memory_order_relaxed) == 0 || !a_clip || a_dt <= 0.0f) return a_dt;
		std::lock_guard lk(g_swingMutex);
		const auto it = g_swing.find(a_clip);
		if (it == g_swing.end()) return a_dt;
		auto& swing = it->second;

		const float frame = std::clamp(RE::GetSecondsSinceLastFrame(), 0.001f, 0.1f);
		if (a_dt > std::max(0.05f, 2.0f * frame)) {
			static std::atomic_int s_steps{ 0 };
			if (GetConfig().logDiagnostics && s_steps.fetch_add(1) < 20) logger::info("Beast air: {} at {:.2f} s was to go on by {:.2f} s in one frame, {:.3f} s instead", a_clip->animationName.c_str(), a_clip->localTime, a_dt, frame);
			a_dt = frame;
		}

		const float at = a_clip->localTime - a_clip->cropStartAmountLocalTime, strike = std::max(0.0f, swing.hit - kStrike);
		const float strikeTime = (swing.hit - strike) / (swing.own * kStrikeRate);
		float step = 0.0f, rest = a_dt;
		float rate = 1.0f;
		swing.ground = g_airNow.load() ? 0.0f : swing.ground + a_dt;
		const float hurry = std::clamp(1.0f - swing.ground / 0.08f, 0.0f, 1.0f);
		const float strikeRate = std::lerp(1.0f, kStrikeRate, hurry);
		if (at < strike) {
			const bool wait = !swing.power && g_undecided.load();
			if (!wait) rate = std::clamp((strike - at) / swing.own / std::max(0.02f, swing.room - strikeTime - swing.age), 1.0f, std::lerp(1.0f, kWindRate[swing.power ? 1 : 0], hurry));
			const float time = std::min(rest, (strike - at) / (swing.own * rate));
			step += time * swing.own * rate;
			rest -= time;
		}
		if (rest > 0.0f && at + step < swing.hit) {
			const float time = std::min(rest, (swing.hit - at - step) / (swing.own * strikeRate));
			step += time * swing.own * strikeRate;
			rest -= time;
		}
		if (rest > 0.0f) {
			const float past = std::clamp((at + step - swing.hit) / kSwingOut, 0.0f, 1.0f);
			step += rest * swing.own * std::lerp(strikeRate, 1.0f, past);
		}
		swing.age += a_dt;
		if (!swing.logged && at + step >= swing.hit) {
			swing.logged = true;
			static std::atomic_int s_logs{ 0 };
			if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 120) logger::info("Beast air: {} hits {:.2f} s after its start (in the air {})", a_clip->animationName.c_str(), swing.age, g_airNow.load());
		}
		return step / swing.own;
	}

	void ForgetSwing(const RE::hkbClipGenerator* a_clip)
	{
		if (g_swingCount.load(std::memory_order_relaxed) == 0) return;
		std::lock_guard lk(g_swingMutex);
		g_swing.erase(a_clip);
		g_swingCount.store(static_cast<int>(g_swing.size()));
	}

	LeapPower::LeapPower(RE::PlayerCharacter* a_pc, bool a_wanted)
	{
		const auto& cfg = GetConfig();
		if (!a_wanted || !a_pc || !cfg.enabled || !cfg.beastJumpAttacks || FormOf(a_pc) != Form::kWolf || !AirController(a_pc) || GraphBool(a_pc, "IsSprinting")) return;
		auto* process = a_pc->GetActorRuntimeData().currentProcess;
		auto* mid = process ? process->middleHigh : nullptr;
		auto* st = a_pc->AsActorState();
		if (!mid || !st || st->DoGetMovementSpeed() > 1.0f || mid->currentMovementSpeed != st->DoGetMovementSpeed()) return;
		saved_ = mid->currentMovementSpeed;
		mid->currentMovementSpeed = 100.0f;
		if (st->DoGetMovementSpeed() == 100.0f) {
			speed_ = &mid->currentMovementSpeed;
		} else {
			mid->currentMovementSpeed = saved_;
		}
	}

	LeapPower::~LeapPower()
	{
		if (speed_) *speed_ = saved_;
	}

	bool GetAirPose(AirPose& a_out)
	{
		std::lock_guard lk(g_poseMutex);
		a_out = g_pose;
		return a_out.body > 0.001f || a_out.legs > 0.001f || a_out.land > 0.001f;
	}

	void Update(float a_dt)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		const Form form = FormOf(pc);
		static Form s_form = Form::kNone;
		if (form != s_form) {
			DualMounted::ResetHold();
			Clear();
			g_graph = {};
			s_form = form;
		}
		if (form == Form::kNone || !pc || !pc->Get3D()) return;
		const float dt = std::clamp(a_dt, 0.0f, 0.1f);
		const bool air = Offsets::InMidair(pc);
		g_airNow.store(air);
		g_jumpState = InJumpState(pc) ? g_jumpState + dt : 0.0f;
		g_sinceLeave += dt;
		UpdateAttack(pc, air, dt);
		UpdatePose(pc, form, air, dt);
	}

	void ResetState()
	{
		Clear();
		g_graph = {};
	}
}
