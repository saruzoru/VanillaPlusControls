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
		constexpr float kBroken = 1.3f;
		constexpr float kDrawFor = 3.5f;

		struct Data
		{
			Press press;
			Strike strike;
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			bool mine{ false }, theirs{ false };
			struct { bool down{ false }, swallow{ false }; float silent{ 0.0f }; } attack[2];
			float attackFor{ 1.0f };
			float blockSilent{ 0.0f };
			bool lapsed{ false };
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

		bool Takes(RE::PlayerCharacter* pc, RE::INPUT_DEVICE device)
		{
			if (!On() || !Rides(pc)) return false;
			const auto hands = HandsOf(pc);
			return hands.arm >= 0 && hands.button && !CustomKeys::Set(CustomKeys::Action::kBlock, device);
		}

		const char* Obstacle(RE::PlayerCharacter* pc)
		{
			if (!On()) return "off";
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
			if (!can || Drawn(pc) || !(s.key || s.press.Ours()) || (s.drawFor += dt) > kDrawFor) {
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
	}

	void Install()
	{
		if (REL::Module::IsVR()) return;
		REL::Relocation<std::uintptr_t> deal{ Offsets::ActorDealDamage };
		REL::Relocation<std::uintptr_t> populate{ Offsets::HitPopulate };
		g_origPopulate = Offsets::InstallVerifiedCall("HitPopulate", deal.address() + REL::Relocate(0x1B7, 0x1C6, 0x1B7), populate.address(), &HookedPopulate);
	}

	bool OnButton(RE::PlayerCharacter* pc, const RE::ButtonEvent* ev, bool right, bool left)
	{
		auto& s = S();
		if (!pc || !ev || right == left) return false;
		const bool up = Keys::LetGo(*ev);
		if (right) {
			const auto* names = RE::UserEvents::GetSingleton();
			auto& a = s.attack[names && ev->QUserEvent() == names->leftAttack ? 1 : 0];
			a.silent = 0.0f;
			if (ev->IsDown()) {
				a.down = true;
				a.swallow = false;
				s.attackFor = 0.0f;
				s.press.Attack();
				Lower(s, pc, "a blow");
				return false;
			}
			const bool back = !a.down && !up && !a.swallow;
			a.down = !up;
			if (up) a.swallow = false;
			if (back) s.press.Attack();
			return a.swallow;
		}

		if (std::exchange(s.blockSilent, 0.0f) > kSilent) s.lapsed = true;
		if (ev->IsDown()) {
			if (s.mine) s.press.Reset();
			s.lapsed = false;
			s.mine = Takes(pc, ev->GetDevice());
			s.theirs = !s.mine;
			if (!s.mine) return false;
			s.device = ev->GetDevice();
			s.code = ev->GetIDCode();
			s.press.Down();
			AskToDraw(s, pc);
			return true;
		}
		if (s.mine && !s.press.Ours() && !Rides(pc)) s.mine = false;
		if (s.theirs && s.lapsed && !up && Takes(pc, ev->GetDevice())) {
			DualMounted::SaddleStrike(false, ev->HeldDuration(), ev->GetDevice(), ev->GetIDCode());
			s.theirs = false;
		}
		if (s.theirs) {
			if (up) s.theirs = false;
			return false;
		}
		if (up) {
			const bool tap = s.press.Up(GetConfig().dualWieldBlockDelay);
			if (tap && !s.draw && !Obstacle(pc)) s.strike.Ask();
			return std::exchange(s.mine, false);
		}
		if (s.mine && !pc->IsOnMount()) {
			Lower(s, pc, "off the horse");
			s.press.Reset();
			s.mine = s.lapsed = false;
			s.theirs = true;
			return false;
		}
		if (!s.mine) {
			if (!Takes(pc, ev->GetDevice())) return false;
			s.mine = true;
			s.device = ev->GetDevice();
			s.code = ev->GetIDCode();
		}
		if (s.press.Ours()) s.press.Seen();
		else if (ev->HeldDuration() >= GetConfig().dualWieldBlockDelay) {
			s.press.Found();
			AskToDraw(s, pc);
			for (const auto& a : s.attack) if (a.down && !a.swallow) s.press.Attack();
		}
		return true;
	}

	bool OnKey(RE::PlayerCharacter* pc, bool down)
	{
		auto& s = S();
		const bool here = down && pc && On() && Rides(pc) && HandsOf(pc).arm >= 0;
		if (here && !s.key) AskToDraw(s, pc);
		s.key = here;
		return here;
	}

	void PassedBy(const RE::ButtonEvent& ev)
	{
		auto& s = S();
		s.mine = s.lapsed = false;
		s.theirs = !Keys::LetGo(ev);
		s.blockSilent = 0.0f;
	}

	bool HasPress() { return S().mine; }

	void Update(float dt)
	{
		auto& s = S();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		const float step = std::clamp(dt, 0.0f, 0.05f);
		if (DualMounted::BlockReleaseKept()) s.press.Seen();
		for (auto& a : s.attack) {
			if (a.down && (a.silent += step) > kSilent) a.down = a.swallow = false;
		}
		s.broken = g_broke.exchange(false) ? kBroken : std::max(0.0f, s.broken - step);
		s.upFor += dt;
		s.attackFor = std::min(1.0f, s.attackFor + step);
		s.blockSilent += step;
		const char* no = Obstacle(pc);
		if (no && !s.raised && !s.press.Ours() && !s.key && !s.strike.Busy()) {
			g_guard.store(0);
			return;
		}
		const auto hands = HandsOf(pc);
		Draw(s, pc, dt, !no && hands.arm >= 0);

		Frame f;
		f.dt = dt;
		f.delay = GetConfig().dualWieldBlockDelay;
		f.can = !no && hands.arm >= 0 && s.broken <= 0.0f && s.attackFor >= 0.1f && Drawn(pc);
		f.blow = Blow(pc);
		f.cast = MountedCasting::Casts();
		f.breaks = GetConfig().attackCancelWithBlock;
		f.key = s.key;
		for (const auto& a : s.attack) f.attack = f.attack || (a.down && !a.swallow);
		const Order order = s.press.Step(f);
		if (order.stop) DualMounted::StopSaddleBlow(pc);
		if (order.guard) {
			for (auto& a : s.attack) a.swallow = a.down;
			s.strike.Drop();
			Raise(s, pc, hands);
		} else {
			Lower(s, pc, no ? no : !f.can ? "hands not ready" : f.cast ? "a spell" : f.blow ? "a blow" : "let go");
		}
		Sprint(s, pc, !no);

		switch (s.strike.Step(dt, f.can && (!f.blow || FollowUps()) && !f.cast && !order.guard && s.attackFor >= 0.15f)) {
		case Strike::Do::kPress:
			if (DualMounted::SaddleStrike(true, 0.0f, s.device, s.code)) {
				DualMounted::SaddleStrike(true, Strike::kHeld, s.device, s.code);
				if (Logs(s)) logger::info("Mounted block: a short press, the blow to the left");
			}
			break;
		case Strike::Do::kHold:
			DualMounted::SaddleStrike(true, s.strike.Held(), s.device, s.code);
			break;
		case Strike::Do::kLetGo:
			DualMounted::SaddleStrike(false, s.strike.Held(), s.device, s.code);
			break;
		default:
			break;
		}
		if (no && std::string_view(no) != "stagger") g_guard.store(0);
		else Publish(pc, hands, order.guard, f.blow || f.cast || s.press.Yields());
	}

	void OnGamePaused()
	{
		auto& s = S();
		if (auto* pc = RE::PlayerCharacter::GetSingleton()) Lower(s, pc, "menu");
		s.press.Reset();
		s.lapsed = true;
		for (auto& a : s.attack) a.down = false;
		s.key = s.draw = false;
	}

	void Stop()
	{
		auto& s = S();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		Lower(s, pc, "switched off");
		if (s.strike.LetGo()) DualMounted::SaddleStrike(false, s.strike.Held(), s.device, s.code);
		const int logs = s.logs;
		const bool mine = s.mine, theirs = s.theirs;
		s = {};
		s.logs = logs;
		s.mine = mine;
		s.theirs = theirs;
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
