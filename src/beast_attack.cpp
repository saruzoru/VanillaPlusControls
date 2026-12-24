// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "beast_attack.h"

#include "beast_combat.h"
#include "beast_moves.h"
#include "config.h"
#include "dual_mounted.h"
#include "hold_gate.h"
#include "keys.h"
#include "offsets.h"

#include <mutex>

namespace VPC::BeastAttack
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Action = RE::DEFAULT_OBJECT;

		constexpr auto kLost = std::chrono::milliseconds(250);
		constexpr auto kHitWait = std::chrono::milliseconds(700);
		constexpr auto kSameClaw = std::chrono::milliseconds(600);
		constexpr auto kRecent = std::chrono::milliseconds(120);
		constexpr float kWait = 0.8f;
		constexpr float kBashTap = 1.5f;
		constexpr float kBashWait = 3.0f;
		constexpr float kTaken = 0.08f;
		constexpr float kQueued = 1.6f;
		constexpr auto kYoung = std::chrono::milliseconds(200);
		constexpr auto kPowerEnd = std::chrono::milliseconds(780);
		constexpr const char* kDual = "AttackStartDual";

		struct Button
		{
			bool down{ false };
			bool ours{ false };
			bool attack{ false };
			bool left{ false };
			bool fired{ false };
			bool taken{ false };
			bool kept{ false };
			Clock::time_point at{}, seen{};
		};
		Button g_button[2];

		struct Pair
		{
			enum class Stage : std::uint8_t
			{
				kNone,
				kWait,
				kWatch,
				kBoth,
				kPower
			};
			Stage stage{ Stage::kNone };
			Clock::time_point at{};
			bool firstLeft{ false };
			bool bash{ false };
			int second{ 0 };
			bool own{ false };
		};
		Pair g_pair;

		enum class Kind : std::uint8_t
		{
			kNone,
			kDual,
			kPower,
			kBash,
			kClaw
		};
		struct Want
		{
			Kind kind{ Kind::kNone };
			bool left{ false };
			int step{ 0 };
			std::int64_t asked{ 0 };
			std::int64_t taken{ 0 };
			bool cut{ false };
			bool yes{ false };
			float age{ 0.0f }, limit{ kWait };
			float sinceYes{ 0.0f };
			int tries{ 0 };
		};
		Want g_want;

		struct Move
		{
			Kind kind{ Kind::kNone };
			std::int64_t at{ 0 };
		};
		Move g_move;

		struct Passed
		{
			std::int64_t down{ 0 }, acted{ 0 };
			int frames{ 0 };
		};
		Passed g_passed[2];

		std::recursive_mutex g_lock;

		std::atomic<std::int64_t> g_sprintLeft{ 0 };
		std::atomic<std::int64_t> g_sprintOver{ 0 };

		int g_logs = 0;
		std::atomic<std::int64_t> g_clipAt{ 0 };
		std::atomic<std::int64_t> g_clawAt{ 0 }, g_clawStart{ 0 }, g_hitAt{ 0 };
		std::atomic<std::int64_t> g_clawSeen{ 0 };
		std::atomic_int g_clawSide{ 0 };
		std::atomic<std::int64_t> g_openAt{ 0 };

		std::atomic<const void*> g_clawClip{ nullptr };
		std::atomic<float> g_clawTime{ 0.0f };
		std::atomic<std::int64_t> g_clawTimeAt{ 0 };
		std::atomic_int g_clipLogs{ 0 }, g_hitLogs{ 0 }, g_startLogs{ 0 };

		bool Diag() { return GetConfig().logDiagnostics && g_logs++ < 500; }

		const char* Name(Kind a_kind)
		{
			return a_kind == Kind::kDual ? "dual attack" : a_kind == Kind::kPower ? "dual power attack" : a_kind == Kind::kClaw ? "next claw" : "shove";
		}
		BeastMoves::Move MoveOf(Kind a_kind)
		{
			return a_kind == Kind::kDual ? BeastMoves::Move::kDual : a_kind == Kind::kPower ? BeastMoves::Move::kPower : BeastMoves::Move::kShove;
		}

		class Shown
		{
		public:
			Shown(RE::ButtonEvent* a_event, bool a_left) :
				Shown(a_event, a_left, a_event->GetRuntimeData().value, a_event->GetRuntimeData().heldDownSecs)
			{}
			Shown(RE::ButtonEvent* a_event, bool a_left, float a_value, float a_held) :
				event_(a_event),
				saved_(a_event->AsIDEvent()->userEvent),
				value_(a_event->GetRuntimeData().value),
				held_(a_event->GetRuntimeData().heldDownSecs)
			{
				const auto* us = RE::UserEvents::GetSingleton();
				event_->AsIDEvent()->userEvent = a_left ? us->leftAttack : us->rightAttack;
				event_->GetRuntimeData().value = a_value;
				event_->GetRuntimeData().heldDownSecs = a_held;
			}
			~Shown()
			{
				event_->AsIDEvent()->userEvent = saved_;
				event_->GetRuntimeData().value = value_;
				event_->GetRuntimeData().heldDownSecs = held_;
			}
			Shown(const Shown&) = delete;
			Shown& operator=(const Shown&) = delete;

		private:
			RE::ButtonEvent* event_;
			RE::BSFixedString saved_;
			float value_, held_;
		};

		bool Attacking(RE::PlayerCharacter* pc) { return pc->AsActorState()->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone; }

		bool Ready(RE::PlayerCharacter* pc)
		{
			const auto* st = pc->AsActorState();
			return st && pc->Get3D() && st->GetWeaponState() == RE::WEAPON_STATE::kDrawn && BeastCombat::HasClaws(pc) && !BeastCombat::BusyWith(pc);
		}

		bool Fresh(const Button& a_button) { return a_button.down && Clock::now() - a_button.seen < kLost; }

		bool Exhausted(RE::PlayerCharacter* pc, bool a_own)
		{
			if (g_want.kind == Kind::kClaw) return false;
			if (a_own ? !BeastMoves::CostsStamina(pc, MoveOf(g_want.kind)) : !BeastCombat::IsWolf(pc) && g_want.kind != Kind::kPower) return false;
			auto* values = pc->AsActorValueOwner();
			return values && values->GetActorValue(RE::ActorValue::kStamina) <= 0.0f;
		}

		bool Pounces(RE::PlayerCharacter* pc) { return BeastCombat::IsWolf(pc) && pc->AsActorState()->IsSprinting() && !Offsets::InMidair(pc); }

		bool SprintOver(RE::PlayerCharacter* pc)
		{
			const auto at = g_sprintLeft.load();
			return at && g_sprintOver.load() == at && !pc->GetPlayerFlags().isSprinting && Clock::duration(Clock::now().time_since_epoch().count() - at) < std::chrono::seconds(1);
		}

		bool Sprints(RE::PlayerCharacter* pc) { return !BeastCombat::IsWolf(pc) && pc->AsActorState()->IsSprinting() && !Offsets::InMidair(pc) && !SprintOver(pc); }

		void Close()
		{
			g_want = {};
			if (g_pair.stage != Pair::Stage::kWait) BeastCombat::TakeOver(false);
		}

		void Ask(RE::PlayerCharacter* pc, Kind a_kind)
		{
			g_want = {};
			g_passed[0] = g_passed[1] = {};
			g_want.kind = a_kind;
			g_want.asked = Clock::now().time_since_epoch().count();
			if (a_kind == Kind::kBash || Pounces(pc)) g_want.limit = kBashTap;
			BeastCombat::TakeOver(true);
			if (!BeastCombat::IsWolf(pc)) {
				g_want.left = g_pair.firstLeft;
			}
			if (Diag()) logger::info("Beast attack: {} asked for", Name(a_kind));
		}

		void Lifted()
		{
			if (g_pair.stage == Pair::Stage::kNone) return;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			const bool wait = g_pair.stage == Pair::Stage::kWait;
			g_pair.stage = Pair::Stage::kNone;
			if (g_pair.own) {
				if (g_want.kind != Kind::kPower || g_want.yes) return;
				if (pc && !(g_move.kind == Kind::kDual && g_move.at >= g_pair.at.time_since_epoch().count())) Ask(pc, Kind::kDual);
				else Close();
				return;
			}
			if (wait || (g_want.kind == Kind::kPower && !g_want.yes)) Ask(pc, Kind::kDual);
		}

		bool Turn()
		{
			if (!GetConfig().clawsInTurn || g_clawSide.load() != 1) return false;
			return Clock::duration(Clock::now().time_since_epoch().count() - g_clawStart.load()) < std::chrono::milliseconds(2500);
		}

		constexpr auto kSeen = std::chrono::milliseconds(100);

		Clock::duration ClawAge()
		{
			const auto now = Clock::now().time_since_epoch().count();
			const auto real = Clock::duration(now - g_clawStart.load());
			if (Clock::duration(now - g_clawTimeAt.load()) > kSeen) return real;
			return std::min(real, std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(g_clawTime.load())));
		}

		float ClawStep(float dt)
		{
			static float s_last = 0.0f;
			const float at = g_clawTime.load(), step = at - s_last;
			s_last = at;
			return step > 0.0f && step < dt && Clock::duration(Clock::now().time_since_epoch().count() - g_clawTimeAt.load()) < kSeen ? step : dt;
		}

		bool CutClaw(RE::PlayerCharacter* pc)
		{
			if (g_want.cut || !Attacking(pc) || BeastCombat::GraphFlag(pc, "bAnimationDriven")) return false;
			const auto* process = pc->GetActorRuntimeData().currentProcess;
			const auto* data = process && process->high ? process->high->attackData.get() : nullptr;
			if (data && (data->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack) || _strnicmp(data->event.c_str(), kDual, std::strlen(kDual)) == 0)) return false;
			const auto now = Clock::now().time_since_epoch().count();
			const auto start = g_clawStart.load();
			const bool seen = Clock::duration(now - g_clawAt.load()) < std::chrono::milliseconds(100);
			if (seen && g_hitAt.load() < start && ClawAge() < kHitWait) return true;
			g_want.cut = true;
			const bool ok = pc->NotifyAnimationGraph("attackStop");
			if (Diag()) logger::info("Beast attack: the claw that had begun ends for the {} (attackStop accepted={})", Name(g_want.kind), ok);
			return true;
		}

		bool MayStart(RE::PlayerCharacter* pc, Kind kind, bool left = false)
		{
			if (Sprints(pc)) return false;
			if (!Attacking(pc)) return true;
			if (Pounces(pc)) return g_openAt.load() > std::max(g_clawStart.load(), g_move.at);
			const auto started = g_clawStart.load();
			if (g_move.kind != Kind::kNone && Clock::duration(started - g_move.at) > std::chrono::milliseconds(100)) g_move = {};
			if (kind == Kind::kPower && g_move.kind == Kind::kDual && g_pair.own && g_move.at >= g_pair.at.time_since_epoch().count()) return true;
			const auto start = std::max(started, g_move.at);
			const auto* process = pc->GetActorRuntimeData().currentProcess;
			const auto* data = process && process->high ? process->high->attackData.get() : nullptr;
			const bool power = data && data->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack);
			const auto age = ClawAge();
			if (kind == Kind::kBash && g_move.kind != Kind::kBash) return g_move.kind != Kind::kNone || !power || BeastCombat::IsWolf(pc) || age < kPowerEnd;
			if (g_move.kind != Kind::kNone || power) return g_openAt.load() > start;
			const auto hit = Clock::duration(Clock::now().time_since_epoch().count() - g_hitAt.load());
			if (kind == Kind::kClaw && g_clawSide.load() == (left ? 2 : 1) && BeastMoves::ClawsAnyTime(pc)) return age > kSameClaw;
			if (kind == Kind::kClaw) return age > kHitWait || (g_hitAt.load() >= start && hit > std::chrono::milliseconds(20));
			return age < kYoung || age > kHitWait || g_hitAt.load() >= start;
		}

		bool WindsUp(RE::PlayerCharacter* pc, bool left)
		{
			if (Sprints(pc)) return true;
			const bool seen = Clock::duration(Clock::now().time_since_epoch().count() - g_clawAt.load()) < std::chrono::milliseconds(100);
			return seen && !Offsets::InMidair(pc) && !MayStart(pc, Kind::kClaw, left);
		}

		void LeaveSprint(RE::PlayerCharacter* pc)
		{
			static int s_frames = 0;
			static std::int64_t s_logged = 0;
			auto* st = pc->AsActorState();
			const auto at = g_sprintLeft.load();
			if (!at || BeastCombat::IsWolf(pc) || !st->IsSprinting() || pc->GetPlayerFlags().isSprinting || Offsets::InMidair(pc)) {
				s_frames = 0;
				return;
			}
			const auto since = Clock::duration(Clock::now().time_since_epoch().count() - at);
			if (++s_frames < 3 || since < std::chrono::milliseconds(35)) return;
			st->actorState1.sprinting = 0;
			g_sprintOver.store(at);
			if (std::exchange(s_logged, at) != at && Diag()) logger::info("Beast attack: out of the sprint for the game too, {:.2f} s after the press", std::chrono::duration<float>(since).count());
		}

		void WatchPassed(RE::PlayerCharacter* pc)
		{
			const auto now = Clock::now().time_since_epoch().count();
			for (int side = 0; side < 2; ++side) {
				auto& p = g_passed[side];
				if (!p.down) continue;
				const bool old = Clock::duration(now - p.down) > std::chrono::seconds(2);
				if (old || g_clawSeen.load() > p.down || g_move.at > p.down) p = {};

				if (!p.acted || ++p.frames < 3 || Clock::duration(now - p.acted) < std::chrono::milliseconds(Attacking(pc) ? 200 : 70)) continue;
				p = {};
				if (g_want.kind != Kind::kNone || g_pair.stage != Pair::Stage::kNone || !Ready(pc) || Offsets::InMidair(pc)) continue;
				if (Diag()) logger::info("Beast attack: no {} claw came", side ? "left" : "right");
				Ask(pc, Kind::kClaw);
				g_want.left = side == 1;
			}
		}

		bool Try(RE::PlayerCharacter* pc, bool a_own)
		{
			auto& w = g_want;
			++w.tries;
			if (w.kind == Kind::kClaw) {
				const BeastMoves::Claw claw(pc, w.left);
				return BeastCombat::Do(pc, w.left ? Action::kActionLeftAttack : Action::kActionRightAttack, false);
			}
			if (a_own) {
				if (!BeastMoves::Try(pc, MoveOf(w.kind))) return false;
				g_move = { w.kind, Clock::now().time_since_epoch().count() };
				return true;
			}
			if (!BeastCombat::IsWolf(pc)) {
				if (w.kind == Kind::kPower) return BeastCombat::Do(pc, w.left ? Action::kActionLeftPowerAttack : Action::kActionRightPowerAttack, true);
				return BeastCombat::Do(pc, w.left ? Action::kActionLeftAttack : Action::kActionRightAttack, false);
			}
			if (w.kind == Kind::kPower) {
				if (w.tries == 1 && BeastCombat::Do(pc, Action::kActionDualPowerAttack, false)) return true;
				static const auto* s_event = new RE::BSFixedString(kDual);
				const BeastMoves::IdleEvent power(pc, *s_event);
				return BeastCombat::Do(pc, Action::kActionDualAttack, false);
			}
			return BeastCombat::Do(pc, Action::kActionDualAttack, false);
		}

		void UpdateWant(RE::PlayerCharacter* pc, float dt)
		{
			auto& w = g_want;
			if (w.kind == Kind::kNone) return;
			w.age += dt;
			const bool own = BeastMoves::Ready(pc);
			const bool air = Offsets::InMidair(pc);
			if (w.kind == Kind::kClaw && g_clawSeen.load() > w.asked) {
				if (Diag()) logger::info("Beast attack: the {} claw follows, {:.2f} s after its click ({} tries)", w.left ? "left" : "right", w.age, w.tries);
				Close();
				return;
			}
			const char* why = BeastCombat::BusyWith(pc);
			if (!why && !Ready(pc)) why = "claws away";
			if (!why && air && !GetConfig().beastJumpAttacks) why = "in the air";
			if (!why && w.yes && w.sinceYes > kQueued) why = "the claw did not come";
			if (!why && !w.yes && w.age > w.limit) {
				bool held = false;
				if (w.kind == Kind::kBash && w.age < kBashWait) {
					for (const auto& b : g_button) held = held || (b.attack && b.taken && Fresh(b));
				}
				if (!held) why = "kept being refused";
			}
			if (why) {
				if (Diag()) logger::info("Beast attack: {} over ({}), {:.2f} s, {} tries, accepted={}, attack state {}", Name(w.kind), why, w.age, w.tries, w.yes, static_cast<int>(pc->AsActorState()->GetAttackState()));
				Close();
				return;
			}
			if (w.yes) {
				w.sinceYes += dt;
				if (w.kind == Kind::kClaw) {
					if (w.sinceYes < 0.12f) return;
				} else if (Attacking(pc)) {
					const auto now = Clock::now().time_since_epoch().count();
					const bool seen = Clock::duration(now - g_clawAt.load()) < std::chrono::milliseconds(300);
					if (!own && !BeastCombat::IsWolf(pc) && w.kind == Kind::kDual && w.step == 0 && seen && g_clawStart.load() < w.taken) return;
					if (Diag()) {
						const auto clip = Clock::time_point(Clock::duration(g_clipAt.load()));
						logger::info("Beast attack: {}{} runs {:.2f} s after it was asked for ({} tries, in the air {}, clip of both arms seen {})", Name(w.kind),
							own || BeastCombat::IsWolf(pc) ? "" : w.left ? " (left claw)" : " (right claw)", w.age, w.tries, air, Clock::now() - clip < std::chrono::milliseconds(100));
					}
					if (!own && w.kind == Kind::kDual && !BeastCombat::IsWolf(pc) && w.step == 0) {
						w.step = 1;
						w.left = !w.left;
						w.yes = false;
						w.age = 0.0f;
						return;
					}
					Close();
					return;
				}
				if (w.sinceYes < kTaken) return;
				if (own && w.kind != Kind::kClaw) {
					if (Diag()) logger::info("Beast attack: {} runs, the game knows of none", Name(w.kind));
					Close();
					return;
				}
				w.yes = false;
			}
			if (BeastCombat::GraphFlag(pc, "isHowling")) return;
			if ((own || w.kind == Kind::kClaw) && !MayStart(pc, w.kind, w.left)) return;
			if (Exhausted(pc, own)) {
				if (w.tries == 0 && Try(pc, own)) {
					w.yes = true;
					w.sinceYes = 0.0f;
					return;
				}
				if (Diag()) logger::info("Beast attack: no stamina for the {}", Name(w.kind));
				Close();
				return;
			}
			if (!own && w.kind != Kind::kClaw && BeastCombat::IsWolf(pc) && CutClaw(pc)) return;
			if (air && !BeastCombat::EnterAir(pc)) return;
			w.taken = Clock::now().time_since_epoch().count();
			if (Try(pc, own)) {
				w.yes = true;
				w.sinceYes = 0.0f;
			}
		}
	}

	bool OnButton(RE::PlayerInputHandler* a_self, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data, RE::PlayerCharacter* a_pc, Pass a_pass, float a_chord)
	{
		std::lock_guard guard(g_lock);
		const auto* us = RE::UserEvents::GetSingleton();
		if (!us || !a_event || !a_pc) return false;
		const bool leftEvent = a_event->QUserEvent() == us->leftAttack;
		if (!leftEvent && a_event->QUserEvent() != us->rightAttack) return false;
		auto& me = g_button[leftEvent ? 1 : 0];
		auto& other = g_button[leftEvent ? 0 : 1];
		const auto now = Clock::now();
		const auto power = std::chrono::duration<float>(HoldGate::GamePowerDelay());
		const auto pass = [&](bool a_left) {
			const Shown shown(a_event, a_left);
			const BeastMoves::Claw claw(a_pc, a_left);
			if (SprintOver(a_pc)) a_pc->AsActorState()->actorState1.sprinting = 0;
			a_pass(a_self, a_event, a_data, a_pc);
		};
		const auto passAs = [&](bool a_left, float a_value, float a_held) {
			const Shown shown(a_event, a_left, a_value, a_held);
			const BeastMoves::Claw claw(a_pc, a_left);
			if (SprintOver(a_pc)) a_pc->AsActorState()->actorState1.sprinting = 0;
			a_pass(a_self, a_event, a_data, a_pc);
		};
		const auto acted = [&](bool a_left) {
			if (auto& p = g_passed[a_left ? 1 : 0]; p.down && !p.acted) p.acted = now.time_since_epoch().count();
		};

		const auto release = [&](Button& a_button) {
			if (!a_button.taken) passAs(a_button.left, 0.0f, std::max(0.02f, std::chrono::duration<float>(now - a_button.at).count()));
			g_passed[a_button.left ? 1 : 0] = {};
			a_button.taken = true;
			a_button.kept = false;
		};

		const auto deliver = [&](Button& a_button) {
			passAs(a_button.left, 1.0f, 0.0f);
			passAs(a_button.left, 1.0f, std::max(a_chord, 0.02f) + 0.001f);
			a_button.taken = a_button.kept = false;
			a_button.fired = true;
			const auto at = now.time_since_epoch().count();
			g_passed[a_button.left ? 1 : 0] = { at, at };
			if (Diag()) logger::info("Beast attack: now the {} claw", a_button.left ? "left" : "right");
		};

		if (a_event->IsDown()) {
			const auto& cfg = GetConfig();

			const auto lost = [&](Button& a_button) {
				if (a_button.down && a_button.ours && !a_button.taken) {
					BeastCombat::TakeOver(true);
					release(a_button);
					if (g_want.kind == Kind::kNone) BeastCombat::TakeOver(false);
				}
				a_button = {};
			};
			lost(me);
			if (other.down && now - other.seen > kLost) lost(other);
			g_pair.stage = Pair::Stage::kNone;
			if (!cfg.clawControls || !Ready(a_pc)) return false;
			me.down = me.ours = true;
			me.at = me.seen = now;
			if (Sprints(a_pc)) {
				g_sprintLeft.store(now.time_since_epoch().count());
				a_pc->GetPlayerFlags().isSprinting = false;
				if (Diag()) logger::info("Beast attack: the sprint ends for the claw");
			}
			const bool swap = DualMounted::MouseSwapped(*a_event);
			me.attack = leftEvent == swap;
			const bool both = other.down && other.ours;
			const auto gap = now - other.at;
			const bool own = both && BeastMoves::Ready(a_pc);
			const bool bash = both && me.attack && !other.attack && (own || BeastCombat::IsWolf(a_pc));
			const auto window = std::chrono::duration<float>(cfg.chordWindow);
			const bool together = both && (cfg.chordPowerAttack || DualMounted::BothHandsKey()) && gap < window;
			if (own && (together || (bash && gap >= window))) {
				me.taken = true;
				if (together) g_pair = { .stage = Pair::Stage::kBoth, .at = now, .firstLeft = other.left, .own = true };
				BeastCombat::TakeOver(true);
				release(other);
				if (Diag()) logger::info("Beast attack: {}, {} first by {} ms", together ? "both buttons" : "attack while block is held", other.attack ? "attack" : "block",
					std::chrono::duration_cast<std::chrono::milliseconds>(gap).count());
				Ask(a_pc, together ? Kind::kDual : Kind::kBash);
				return true;
			}
			if (together && !other.fired && !other.taken) {
				me.taken = true;
				g_pair = { Pair::Stage::kWait, now, other.left };
				BeastCombat::TakeOver(true);
				release(other);
				if (Diag()) logger::info("Beast attack: both buttons, {} first by {} ms", other.attack ? "attack" : "block", std::chrono::duration_cast<std::chrono::milliseconds>(gap).count());
				return true;
			}
			if (both && other.fired && !other.taken && gap < power && (together || bash)) {
				me.taken = true;
				me.left = !other.left;
				g_pair = { Pair::Stage::kWatch, now, other.left, !together, leftEvent ? 1 : 0 };
				return true;
			}
			if (bash && gap >= power) {
				me.taken = true;
				release(other);
				if (g_want.kind == Kind::kNone) Ask(a_pc, Kind::kBash);
				return true;
			}

			me.left = both && !other.taken ? !other.left : me.attack ? Turn() : true;

			me.taken = WindsUp(a_pc, me.left) || g_want.kind == Kind::kClaw;
			me.kept = me.taken && (g_want.kind == Kind::kNone || g_want.kind == Kind::kClaw);
			if (Diag()) {
				logger::info("Beast attack: {} button, {} claw{}{}", me.attack ? "attack" : "block", me.left ? "left" : "right", Offsets::InMidair(a_pc) ? ", in the air" : "",
					me.kept ? ", after the one that runs" : me.taken ? ", not taken: another attack waits already" : "");
			}
			if (!me.taken) {
				g_passed[me.left ? 1 : 0] = { now.time_since_epoch().count() };
				pass(me.left);
			}
			return true;
		}

		if (!me.ours) return false;
		me.seen = now;
		const bool watch = g_pair.stage == Pair::Stage::kWatch;
		const bool second = watch && g_pair.second == (leftEvent ? 1 : 0);
		if (Keys::LetGo(*a_event)) {
			const Button was = me;
			me = {};
			if (watch) {
				g_pair.stage = Pair::Stage::kNone;
				if (!second) {
					if (!was.taken) pass(was.left);
					if (other.down && other.taken) deliver(other);
				} else if (g_pair.bash) {
					release(other);
					if (g_want.kind == Kind::kNone) Ask(a_pc, Kind::kBash);
				} else {
					auto click = was;
					deliver(click);
					pass(click.left);
				}
				return true;
			}
			if (was.kept) {
				Ask(a_pc, Kind::kClaw);
				g_want.left = !was.attack || Turn();
				return true;
			}
			Lifted();
			if (!was.taken) {
				if (!was.fired && BeastCombat::IsWolf(a_pc) && !Offsets::InMidair(a_pc)) {
					passAs(was.left, 1.0f, std::max(a_chord, 0.02f) + 0.001f);
					if (Diag()) logger::info("Beast attack: a short click, {:.3f} s", a_event->HeldDuration());
				}
				pass(was.left);
				acted(was.left);

				if (other.down && other.ours && !other.taken && !other.fired) passAs(other.left, 1.0f, 0.0f);
			}
			return true;
		}
		if (watch && now - g_pair.at >= power && now - other.seen < kRecent) {
			release(second ? other : me);
			g_pair.stage = g_pair.bash ? Pair::Stage::kNone : Pair::Stage::kPower;
			Ask(a_pc, g_pair.bash ? Kind::kBash : Kind::kPower);
			return true;
		}
		if (me.kept && MayStart(a_pc, Kind::kClaw, !me.attack || Turn()) && !(g_want.kind == Kind::kClaw && g_want.yes)) {
			if (g_want.kind == Kind::kClaw) Close();
			me.left = !me.attack || Turn();
			deliver(me);
		}
		if (me.taken) return true;
		if (me.left != leftEvent && !BeastCombat::HasClaws(a_pc)) {
			release(me);
			return true;
		}
		if (watch && a_event->HeldDuration() >= power.count() - 0.02f) return true;
		if (a_event->HeldDuration() >= a_chord) me.fired = true;
		pass(me.left);
		if (me.fired) acted(me.left);
		return true;
	}

	bool HandBack(RE::PlayerInputHandler* a_self, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data, RE::PlayerCharacter* a_pc, Pass a_pass)
	{
		std::lock_guard guard(g_lock);
		const auto* us = RE::UserEvents::GetSingleton();
		if (!us || !a_event || !a_pc) return false;
		const bool leftEvent = a_event->QUserEvent() == us->leftAttack;
		if (!leftEvent && a_event->QUserEvent() != us->rightAttack) return false;
		const Button was = std::exchange(g_button[leftEvent ? 1 : 0], {});
		if (!was.down || !was.ours || was.taken || was.left == leftEvent) return false;
		{
			const Shown shown(a_event, was.left, 0.0f, std::max(0.02f, a_event->GetRuntimeData().heldDownSecs));
			a_pass(a_self, a_event, a_data, a_pc);
		}
		return Keys::LetGo(*a_event);
	}

	bool HoldsSprint(RE::PlayerCharacter* a_pc)
	{
		const auto at = g_sprintLeft.load();
		if (!at) return false;
		const auto since = Clock::duration(Clock::now().time_since_epoch().count() - at);
		if (BeastCombat::IsBeast(a_pc) && (since < std::chrono::milliseconds(700) || Attacking(a_pc))) return true;
		g_sprintLeft.store(0);
		return false;
	}

	void NoteClip(const RE::hkbClipGenerator* a_clip)
	{
		const char* path = a_clip ? a_clip->animationName.c_str() : nullptr;
		if (!path) return;
		char lower[96]{};
		for (std::size_t i = 0; i + 1 < sizeof(lower) && path[i]; ++i) lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(path[i])));
		const std::string_view name(lower);
		const auto has = [&](std::string_view part) { return name.find(part) != std::string_view::npos; };
		const auto now = Clock::now().time_since_epoch().count();
		if (has("attack") && !has("combatstate") && !has("handblend") && !has("recoil")) {
			g_clawAt.store(now);

			const float at = std::max(0.0f, a_clip->localTime - a_clip->cropStartAmountLocalTime) / std::max(0.1f, a_clip->playbackSpeed);
			const auto gap = Clock::duration(now - g_clawTimeAt.load());

			const bool seen = gap < kSeen || (gap < std::chrono::milliseconds(400) && g_clawClip.load() == a_clip && at > g_clawTime.load() + 0.03f);
			const bool begins = at < 0.25f && (!seen || at < g_clawTime.load() - 0.05f);
			if (begins || g_clawClip.load() == a_clip) {
				g_clawTime.store(at);
				g_clawTimeAt.store(now);
			}
			if (begins) {
				g_clawClip.store(a_clip);
				g_clawSeen.store(now);
				g_clawSide.store(has("dualattack") || has("shove") || has("backhandr") || has("backhandl") ? 0 : has("attackright") || has("attackbothright") ? 1 : has("attackleft") || has("attackbothleft") ? 2 : 0);
				g_clawStart.store(now - std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(std::max(0.0f, at - 0.05f))).count());
				if (GetConfig().logDiagnostics && g_startLogs.fetch_add(1) < 300) logger::info("Beast attack: {} begins", path);
			}
		}
		if (!has("howlexplode") && !has("dualattack") && !has("attackboth") && !has("attackshove") && (!has("backhand") || has("combo"))) return;
		const auto last = g_clipAt.exchange(now);
		if (GetConfig().logDiagnostics && Clock::duration(now - last) > std::chrono::milliseconds(200) && g_clipLogs.fetch_add(1) < 120) logger::info("Beast attack: {} plays", path);
	}

	void NoteHit()
	{
		const auto now = Clock::now().time_since_epoch().count();
		const auto last = g_hitAt.exchange(now);
		if (Clock::duration(now - last) < std::chrono::milliseconds(10)) return;
		if (GetConfig().logDiagnostics && Clock::duration(now - g_clawAt.load()) < std::chrono::seconds(2) && g_hitLogs.fetch_add(1) < 200) logger::info("Beast attack: hit {:.2f} s after its clip began", std::chrono::duration<float>(Clock::duration(now - g_clawStart.load())).count());
	}
	void NoteOpen() { g_openAt.store(Clock::now().time_since_epoch().count()); }

	void Update(float a_dt)
	{
		std::unique_lock guard(g_lock, std::try_to_lock);
		if (!guard.owns_lock()) return;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !pc->Get3D() || !BeastCombat::IsBeast(pc)) {
			ResetState();
			return;
		}
		const float dt = std::clamp(a_dt, 0.0f, 0.1f);
		if (g_move.kind != Kind::kNone && !Attacking(pc) && Clock::duration(Clock::now().time_since_epoch().count() - g_move.at) > std::chrono::milliseconds(150)) g_move = {};
		if (g_pair.stage == Pair::Stage::kWatch && (!Ready(pc) || !Fresh(g_button[0]) || !Fresh(g_button[1]))) {
			if (Diag()) logger::info("Beast attack: the second press dropped");
			g_pair.stage = Pair::Stage::kNone;
		}
		if (g_pair.stage == Pair::Stage::kWait || g_pair.stage == Pair::Stage::kBoth) {
			const char* why = !Ready(pc) ? "not possible any more" : !Fresh(g_button[0]) || !Fresh(g_button[1]) ? "a button's release was lost" : nullptr;
			if (why) {
				if (Diag()) logger::info("Beast attack: both buttons dropped ({})", why);
				const bool asked = g_pair.stage == Pair::Stage::kBoth;
				g_pair.stage = Pair::Stage::kNone;
				if (!asked) Close();
			} else {
				const auto now = Clock::now();
				const auto recent = std::chrono::duration<float>(std::max(0.05f, 2.5f * dt));
				if (now - g_pair.at >= std::chrono::duration<float>(HoldGate::GamePowerDelay()) && now - g_button[0].seen <= recent && now - g_button[1].seen <= recent) {
					const bool pounce = g_pair.own && Pounces(pc);
					g_pair.stage = pounce ? Pair::Stage::kNone : Pair::Stage::kPower;
					if (!pounce) Ask(pc, Kind::kPower);
				}
			}
		}
		LeaveSprint(pc);
		WatchPassed(pc);
		UpdateWant(pc, ClawStep(dt));
	}

	void ResetState()
	{
		std::lock_guard guard(g_lock);
		g_pair = {};
		g_want = {};
		g_move = {};
		g_passed[0] = g_passed[1] = {};
		BeastCombat::TakeOver(false);
	}
}
