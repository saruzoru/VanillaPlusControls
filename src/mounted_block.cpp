// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "mounted_block.h"

#include "config.h"
#include "custom_keys.h"
#include "dual_mounted.h"
#include "keys.h"
#include "mounted_block_core.h"
#include "mounted_casting.h"
#include "mounted_first_person.h"
#include "mounted_left_swing.h"
#include "offsets.h"
#include "step_core.h"

namespace VPC::MountedBlock
{
	namespace
	{
		constexpr float kSilent = 0.25f;
		constexpr float kTogether = 0.12f;
		constexpr float kRolled = 0.12f;
		constexpr float kBrushed = 0.10f;
		constexpr float kFound = 0.20f;
		constexpr float kBroken = 1.3f;
		constexpr float kDrawFor = 3.5f;

		struct Button
		{
			bool down{ false };
			bool seen{ false };
			bool found{ false };
			bool game{ true };
			bool keep{ false };
			bool struck{ false };
			bool refused{ false };
			bool late{ false };
			float age{ 0.0f }, held{ 0.0f }, silent{ 0.0f }, wait{ 0.0f };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
		};
		struct Data
		{
			Press press;
			Strike strike;
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			Button button[2];
			bool both{ false };
			bool fresh{ false };
			bool ended{ false };
			float bothFor{ 0.0f };
			int rolls{ 0 };
			float rollFor{ 0.0f };
			float attackFor{ 1.0f };
			float owed{ 0.0f };
			bool blow{ false }, winds{ false };
			float calm{ 1.0f };
			int calmFrames{ 9 };
			bool key{ false };
			bool draw{ false };
			float drawFor{ 0.0f }, askIn{ 0.0f };
			bool raised{ false };
			bool sprint{ false };
			float broken{ 0.0f }, upFor{ 0.0f };
			int logs{ 0 };
		};
		Data& S()
		{
			static Data* s = new Data;
			return *s;
		}

		std::atomic<std::uint32_t> g_guard{ 0 };
		std::atomic<float> g_yaw{ 0.0f }, g_heading{ 0.0f }, g_tip[2]{};
		std::atomic<std::uint32_t> g_tick{ 0 };
		std::atomic_bool g_broke{ false };

		bool Logs(Data& s) { return GetConfig().logDiagnostics && s.logs++ < 300; }

		struct Hands
		{
			int  arm{ -1 };
			Held held{ Held::kNothing }, other{ Held::kNothing };
			bool button{ true };
		};
		const char* Name(Held held)
		{
			static constexpr const char* kNames[] = { "nothing", "shield", "weapon", "two-handed weapon", "torch", "staff" };
			return kNames[static_cast<int>(held)];
		}
		Held What(const RE::TESForm* form)
		{
			if (!form) return Held::kNothing;
			if (const auto* armor = form->As<RE::TESObjectARMO>()) return armor->IsShield() ? Held::kShield : Held::kNothing;
			if (form->Is(RE::FormType::Light)) return Held::kTorch;
			const auto* weapon = form->As<RE::TESObjectWEAP>();
			if (!weapon || weapon->IsHandToHandMelee() || weapon->IsBow() || weapon->IsCrossbow()) return Held::kNothing;
			if (weapon->IsStaff()) return Held::kStaff;
			return weapon->IsTwoHandedSword() || weapon->IsTwoHandedAxe() ? Held::kTwoHanded : Held::kWeapon;
		}

		Hands HandsOf(const RE::PlayerCharacter* pc)
		{
			const auto *left = pc->GetEquippedObject(true), *right = pc->GetEquippedObject(false);
			if (const auto* weapon = right ? right->As<RE::TESObjectWEAP>() : nullptr; weapon && (weapon->IsBow() || weapon->IsCrossbow())) return {};
			const Held r = What(right), l = r == Held::kTwoHanded ? Held::kNothing : What(left);
			const bool button = l != Held::kStaff && !(left && (left->Is(RE::FormType::Spell) || left->Is(RE::FormType::Scroll)));
			if (l == Held::kShield || l == Held::kTorch) return { 0, l, r, button };
			if (r == Held::kWeapon || r == Held::kTwoHanded) return { 1, r, l, button };
			if (l == Held::kWeapon) return { 0, l, r, button };
			return {};
		}

		bool On()
		{
			const auto& cfg = GetConfig();
			return cfg.enabled && cfg.mountedBlock && cfg.poseEngine && !REL::Module::IsVR();
		}

		bool Rides(RE::PlayerCharacter* pc)
		{
			RE::NiPointer<RE::Actor> mount;
			if (!pc->IsOnMount() || !pc->GetMount(mount) || !mount || !mount->IsHorse() || mount->IsDead() || pc->IsDead()) return false;
			const auto* st = pc->AsActorState();
			return st && st->GetSitSleepState() == RE::SIT_SLEEP_STATE::kIsSitting;
		}

		bool Takes(RE::PlayerCharacter* pc)
		{
			if (!On() || !Rides(pc)) return false;
			const auto hands = HandsOf(pc);
			return hands.arm >= 0 && hands.button;
		}

		const char* Obstacle(RE::PlayerCharacter* pc)
		{
			if (!Rides(pc)) return "no horse";
			const auto* st = pc->AsActorState();
			if (st->IsBleedingOut() || st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) return "down";
			if (pc->IsInKillMove()) return "kill move";
			if (st->actorState2.staggered) return "stagger";
			if (const auto* map = RE::ControlMap::GetSingleton(); map && !map->IsFightingControlsEnabled()) return "controls off";
			if (!CustomKeys::Gameplay()) return "menu";
			return nullptr;
		}

		bool Drawn(const RE::PlayerCharacter* pc)
		{
			const auto* st = pc->AsActorState();
			return st && st->GetWeaponState() == RE::WEAPON_STATE::kDrawn && !MountedLeftSwing::Moves();
		}

		bool FollowUps()
		{
			static const bool s_has = ::GetModuleHandleW(L"HorsePower.dll") != nullptr;
			return s_has;
		}

		bool Blow(RE::PlayerCharacter* pc)
		{
			bool attacking = false;
			pc->GetGraphVariableBool("IsAttacking", attacking);
			return attacking || pc->AsActorState()->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone;
		}

		bool Keeps(const RE::PlayerCharacter* pc)
		{
			const auto* right = pc->GetEquippedObject(false);
			const auto* weapon = right ? right->As<RE::TESObjectWEAP>() : nullptr;
			return GetConfig().holdAttack && !(weapon && (weapon->IsBow() || weapon->IsCrossbow()));
		}

		void Raise(Data& s, RE::PlayerCharacter* pc, const Hands& hands)
		{
			bool blocking = false;
			pc->GetGraphVariableBool("IsBlocking", blocking);
			if (!s.raised || !blocking || !pc->AsActorState()->actorState2.wantBlocking) DualMounted::SaddleGuard(pc, true);
			if (std::exchange(s.raised, true)) return;
			s.upFor = 0.0f;
			if (Logs(s)) logger::info("Mounted block: guard up, {} arm ({}; other hand: {}){}", hands.arm == 0 ? "left" : "right", Name(hands.held), Name(hands.other), s.key ? ", own key" : "");
		}

		void Lower(Data& s, RE::PlayerCharacter* pc, const char* why)
		{
			if (!std::exchange(s.raised, false)) return;
			DualMounted::SaddleGuard(pc, false);
			if (Logs(s)) logger::info("Mounted block: guard down after {:.2f} s ({})", s.upFor, why);
		}

		void Publish(RE::PlayerCharacter* pc, const Hands& hands, bool up, bool quick)
		{
			RE::NiPoint3 eye, look{};
			bool seen = MountedFirstPerson::LookRay(eye, look);
			if (const auto* cam = RE::PlayerCamera::GetSingleton(); !seen && cam && cam->cameraRoot) {
				const auto& turn = cam->cameraRoot->world.rotate;
				look = { turn.entry[0][1], turn.entry[1][1], turn.entry[2][1] };
				seen = true;
			}
			const float length = look.Length();
			if (!seen || !std::isfinite(length) || length < 0.5f || hands.arm < 0) {
				g_guard.store(0);
				return;
			}
			float heading = pc->GetAngleZ();
			if (const auto* body = pc->Get3D(false)) {
				const auto& turn = body->world.rotate.entry;
				if (std::hypot(turn[0][1], turn[1][1]) > 0.1f) heading = std::atan2(turn[0][1], turn[1][1]);
				g_tip[0].store(turn[2][0]);
				g_tip[1].store(turn[2][1]);
			}
			g_heading.store(heading);
			g_yaw.store(StepCore::WrapPi(std::atan2(look.x, look.y) - heading));
			g_tick.store(::GetTickCount());
			g_guard.store(1u << 31 | (up ? 1u : 0u) | static_cast<std::uint32_t>(hands.arm) << 1 | static_cast<std::uint32_t>(hands.held) << 2 | static_cast<std::uint32_t>(hands.other) << 5 | (quick ? 1u << 8 : 0u));
		}

		void Sprint(Data& s, RE::PlayerCharacter* pc, bool rides)
		{
			RE::NiPointer<RE::Actor> mount;
			const bool sprint = rides && pc->GetMount(mount) && mount && mount->AsActorState()->IsSprinting();
			if (sprint && !s.sprint && s.raised) {
				DualMounted::SaddleGuard(pc, false);
				RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionSprintStart);
				DualMounted::SaddleGuard(pc, true);
			}
			s.sprint = sprint;
		}

		using FnPopulate = void (*)(RE::HitData*, RE::Actor*, RE::Actor*, RE::InventoryEntryData*, bool);
		FnPopulate g_origPopulate{ nullptr };
		void HookedPopulate(RE::HitData* hit, RE::Actor* attacker, RE::Actor* target, RE::InventoryEntryData* weapon, bool left)
		{
			if (const auto bits = g_guard.load(); (bits & 1u) && hit && attacker && target && target->IsPlayerRef()) {
				const auto from = attacker->GetPosition(), at = target->GetPosition();
				if (Covers(std::atan2(from.x - at.x, from.y - at.y) - g_heading.load(), g_yaw.load(), static_cast<int>(bits >> 1 & 1u))) {
					hit->flags.set(RE::HitData::Flag::kBlockCandidate);
				}
			}
			g_origPopulate(hit, attacker, target, weapon, left);
		}

		void Draw(Data& s, RE::PlayerCharacter* pc, float dt, bool can)
		{
			if (!s.draw) return;
			if (!can || Drawn(pc) || !(s.key || s.both) || (s.drawFor += dt) > kDrawFor) {
				s.draw = false;
				return;
			}
			const auto state = pc->AsActorState()->GetWeaponState();
			if ((s.askIn -= dt) > 0.0f || state == RE::WEAPON_STATE::kDrawing) return;
			s.askIn = 0.25f;
			pc->DrawWeaponMagicHands(true);
		}
		void AskToDraw(Data& s, const RE::PlayerCharacter* pc)
		{
			s.draw = !Drawn(pc);
			s.drawFor = s.askIn = 0.0f;
		}

		void Together(Data& s, const RE::PlayerCharacter* pc, bool fresh)
		{
			s.both = true;
			s.fresh = fresh;
			s.ended = false;
			s.bothFor = 0.0f;
			s.rolls = 0;
			for (auto& b : s.button) b.keep = true;
			AskToDraw(s, pc);
		}

		void EndStrike(Data& s)
		{
			const int side = s.strike.Side();
			if (s.strike.LetGo()) DualMounted::SaddleStrike(side == 1, false, s.strike.Held(), s.device, s.code);
			for (auto& b : s.button) {
				if (!std::exchange(b.late, false)) continue;
				b.struck = false;
				b.refused = true;
				b.wait = 0.1f;
			}
		}

		void Late(Data& s, float dt, bool free, bool strikes)
		{
			if (!s.strike.Busy() && free && strikes) {
				for (int i = 0; i < 2; ++i) {
					auto& b = s.button[i];
					if (!b.down || !b.seen || b.keep || b.struck || s.button[1 - i].down || (b.wait -= dt) > 0.0f) continue;
					if (!b.refused && (b.age < 0.25f || s.calm < 0.2f)) continue;
					if (b.game) DualMounted::SaddleStrike(i == 1, false, b.age, b.device, b.code);
					b.game = b.refused = false;
					b.late = true;
					s.device = b.device;
					s.code = b.code;
					s.strike.Ask(i);
					break;
				}
			}
			const int side = s.strike.Side();
			auto& mine = s.button[side];
			const bool held = mine.late && mine.down;
			if (held && s.strike.Down() && !mine.struck && s.strike.Time() > 0.4f) {
				s.strike.LetGo();
				DualMounted::SaddleStrike(side == 1, false, s.strike.Held(), s.device, s.code);
				mine.late = false;
				mine.wait = 0.2f;
				return;
			}
			switch (s.strike.Step(dt, free, held)) {
			case Strike::Do::kPress:
				if (DualMounted::SaddleStrike(side == 1, true, 0.0f, s.device, s.code)) {
					DualMounted::SaddleStrike(side == 1, true, Strike::kHeld, s.device, s.code);
					if (Logs(s)) logger::info("Mounted attack: {} button, {}, the blow after the last one", side ? "Block" : "Attack", held ? "still held" : "a short press");
				}
				break;
			case Strike::Do::kHold:
				DualMounted::SaddleStrike(side == 1, true, s.strike.Held(), s.device, s.code);
				break;
			case Strike::Do::kLetGo:
				DualMounted::SaddleStrike(side == 1, false, s.strike.Held(), s.device, s.code);
				break;
			default:
				break;
			}
		}
	}

	void Install()
	{
		if (REL::Module::IsVR()) return;
		REL::Relocation<std::uintptr_t> deal{ Offsets::ActorDealDamage };
		REL::Relocation<std::uintptr_t> populate{ Offsets::HitPopulate };
		g_origPopulate = Offsets::InstallVerifiedCall("HitPopulate", deal.address() + REL::Relocate(0x1B7, 0x1C6, 0x1B7), populate.address(), &HookedPopulate);
	}

	bool OnButton(RE::PlayerCharacter* pc, const RE::ButtonEvent* ev, bool left)
	{
		auto& s = S();
		if (!pc || !ev || REL::Module::IsVR()) return false;
		const int i = left ? 1 : 0;
		auto &a = s.button[i], &other = s.button[1 - i];
		if (ev->IsDown()) {
			if (a.late) EndStrike(s);
			if (s.rolls) s.rolls = 0;
			a = {};
			if (!Rides(pc)) return false;
			a.down = a.seen = true;
			a.device = ev->GetDevice();
			a.code = ev->GetIDCode();
			if (other.down && other.seen && Takes(pc)) {
				a.game = false;
				a.refused = true;
				if (other.keep || other.age <= kTogether) {
					Together(s, pc, !other.keep);
				} else {
					s.rolls = 1 + i;
					s.rollFor = 0.0f;
				}
				return true;
			}
			if (s.strike.Down()) {
				a.game = false;
				a.refused = true;
				return true;
			}
			s.strike.Drop();
			a.refused = Blow(pc);
			s.attackFor = 0.0f;
			s.press.Attack();
			Lower(s, pc, "a blow");
			return false;
		}
		a.silent = 0.0f;
		if (Keys::LetGo(*ev)) {
			const auto was = std::exchange(a, Button{});
			s.rolls = 0;
			if (s.both || was.game) Lower(s, pc, "let go");
			if (std::exchange(s.both, false)) {
				if ((s.fresh || other.age < was.age) && s.bothFor < kBrushed && other.down) {
					other.keep = false;
					if (s.ended || !other.struck) {
						other.struck = false;
						other.refused = true;
					}
				}
			}
			if (was.late) return true;
			if (was.down && was.game && !was.keep && !was.struck && !was.refused) {
				const auto held = HandsOf(pc).held;
				if (was.held >= 0.05f || held == Held::kShield || held == Held::kTorch) s.owed = 0.15f;
			}
			const bool follows = was.game && left && FollowUps();
			const bool lost = was.down && !was.keep && !was.struck && was.refused && !follows;
			if (follows && was.down && !was.keep && !was.struck && was.refused) s.owed = 1.5f;
			if (lost && Rides(pc) && Keeps(pc)) {
				s.device = was.device;
				s.code = was.code;
				s.strike.Ask(i);
			}
			return !was.game;
		}
		if (!Rides(pc)) return !a.game || a.keep;
		if (a.down && !a.seen && ev->HeldDuration() + 0.1f < a.age) {
			if (a.late) EndStrike(s);
			a = {};
		}
		if (!a.down) {
			const bool game = a.game, keep = a.keep;
			a = {};
			a.game = game;
			a.keep = keep;
			a.down = a.struck = true;
			a.device = ev->GetDevice();
			a.code = ev->GetIDCode();
		}
		if (!std::exchange(a.seen, true)) a.found = true;
		a.held = ev->HeldDuration();
		if (a.found && other.found && other.down && other.seen && !s.both && !s.rolls && std::min(a.held, other.held) >= kFound && Takes(pc)) {
			if (a.late || other.late) EndStrike(s);
			Together(s, pc, false);
		}
		return !a.game || a.keep;
	}

	bool OnKey(RE::PlayerCharacter* pc, bool down)
	{
		auto& s = S();
		const bool here = down && pc && On() && Rides(pc) && HandsOf(pc).arm >= 0;
		if (here && !s.key) AskToDraw(s, pc);
		s.key = here;
		return here;
	}

	bool HasPress() { return S().button[1].down; }

	void Update(float dt)
	{
		auto& s = S();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		const float step = std::clamp(dt, 0.0f, 0.05f);
		if (DualMounted::BlockReleaseKept()) s.button[1].silent = 0.0f;
		for (auto& b : s.button) {
			if (!b.down) continue;
			b.age += dt;
			if ((b.silent += step) <= kSilent) continue;
			if (b.late) {
				EndStrike(s);
			} else if (std::exchange(b.game, false)) {
				Lower(s, pc, "let go");
				DualMounted::SaddleStrike(&b == &s.button[1], false, b.held, b.device, b.code);
			}
			b.down = s.both = false;
			s.rolls = 0;
		}
		s.broken = g_broke.exchange(false) ? kBroken : std::max(0.0f, s.broken - step);
		s.upFor += dt;
		s.attackFor = std::min(1.0f, s.attackFor + step);
		const char* no = Obstacle(pc);
		if (no && !s.raised && !s.both && !s.key && !s.strike.Busy()) {
			s.blow = s.winds = false;
			g_guard.store(0);
			return;
		}
		const auto hands = HandsOf(pc);
		if (s.rolls && (s.rollFor += step) >= kRolled) {
			if (Takes(pc)) Together(s, pc, false);
			s.rolls = 0;
		}
		if (s.both && !Rides(pc)) s.both = false;
		s.bothFor += step;
		Draw(s, pc, dt, !no && hands.arm >= 0);

		Frame f;
		f.dt = dt;
		f.can = !no && On() && hands.arm >= 0 && s.broken <= 0.0f && s.attackFor >= 0.1f && Drawn(pc);
		f.blow = Blow(pc);
		const bool winds = pc->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kDraw;
		f.started = (f.blow && !std::exchange(s.blow, f.blow)) || (winds && !s.winds);
		s.blow = f.blow;
		s.winds = winds;
		if (!f.blow && s.calm <= 0.0f) {
			for (auto& b : s.button) {
				if (!b.down || b.keep || !b.struck || !(b.game || b.late)) continue;
				b.struck = false;
				b.refused = true;
				b.wait = 0.1f;
			}
		}
		s.calm = f.blow ? 0.0f : std::min(1.0f, s.calm + step);
		s.calmFrames = f.blow ? 0 : std::min(9, s.calmFrames + 1);
		if (f.started) {
			s.strike.Drop();
			const bool theirs = std::exchange(s.owed, 0.0f) > 0.0f && !s.strike.Down();
			for (auto& b : s.button) {
				if (!b.down || b.keep || b.struck || !(b.game || b.late)) continue;
				(theirs ? b.refused : b.struck) = true;
			}
		}
		s.owed = std::max(0.0f, (s.calm < 0.2f ? s.owed : std::min(s.owed, 0.15f)) - step);
		f.cast = MountedCasting::Casts();
		f.breaks = GetConfig().attackCancelWithBlock || (s.both && winds);
		f.key = s.key;
		f.both = s.both;
		for (const auto& b : s.button) f.attack = f.attack || (b.down && !b.keep && (b.game || b.late));
		const Order order = s.press.Step(f);
		if (order.stop) {
			DualMounted::StopSaddleBlow(pc);
			s.ended = true;
		}
		if (order.guard) {
			if (s.strike.Down()) EndStrike(s);
			s.strike.Drop();
			for (auto& b : s.button) b.keep = b.keep || b.down;
			Raise(s, pc, hands);
		} else {
			Lower(s, pc, no ? no : !f.can ? "hands not ready" : f.cast ? "a spell" : f.blow ? "a blow" : "let go");
		}
		Sprint(s, pc, !no);

		if (no && s.strike.Busy()) EndStrike(s);
		const bool free = !no && Drawn(pc) && !f.blow && !f.cast && !order.guard && !s.both && s.broken <= 0.0f && s.calm >= 0.05f && s.calmFrames >= 2;
		Late(s, step, free, Keeps(pc));
		if (no && std::string_view(no) != "stagger") g_guard.store(0);
		else Publish(pc, hands, order.guard, f.blow || f.cast || s.press.Yields());
	}

	void OnGamePaused()
	{
		auto& s = S();
		if (auto* pc = RE::PlayerCharacter::GetSingleton()) Lower(s, pc, "menu");
		s.press.Reset();
		s.both = s.key = s.draw = false;
		s.rolls = 0;
		for (auto& b : s.button) {
			b.seen = false;
			b.silent = 0.0f;
		}
	}

	void Stop()
	{
		auto& s = S();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		Lower(s, pc, "switched off");
		EndStrike(s);
		const int logs = s.logs;
		s = {};
		s.logs = logs;
		g_guard.store(0);
	}

	void Release()
	{
		auto& s = S();
		if (auto* pc = RE::PlayerCharacter::GetSingleton()) Lower(s, pc, "a save is written");
	}

	void ResetState()
	{
		auto& s = S();
		Release();
		const int logs = s.logs;
		s = {};
		s.logs = logs;
		g_guard.store(0);
	}

	bool IsUp() { return (g_guard.load(std::memory_order_relaxed) & 1u) != 0; }

	void Break() { g_broke.store(true); }

	bool GetGuard(Guard& out)
	{
		const auto bits = g_guard.load();
		if (!(bits >> 31) || ::GetTickCount() - g_tick.load() > 250) return false;
		out.up = (bits & 1u) != 0;
		out.quick = (bits >> 8 & 1u) != 0;
		out.arm = static_cast<int>(bits >> 1 & 1u);
		out.held = static_cast<Held>(bits >> 2 & 7u);
		out.other = static_cast<Held>(bits >> 5 & 7u);
		out.yaw = g_yaw.load();
		out.tip[0] = g_tip[0].load();
		out.tip[1] = g_tip[1].load();
		return true;
	}
}
