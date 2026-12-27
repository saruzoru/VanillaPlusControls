// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "mounted_casting.h"

#include "config.h"
#include "keys.h"
#include "mounted_first_person.h"
#include "step_core.h"
#include "tdm_builtin.h"

namespace VPC::MountedCasting
{
	namespace
	{
		using Caster = RE::ActorMagicCaster;
		using State = RE::MagicCaster::State;
		using Clock = std::chrono::steady_clock;

		constexpr State kAsked = State::kUnk01, kCharging = State::kUnk02, kGoing = State::kUnk04;
		constexpr float kThrust = 0.11f;
		constexpr float kChord = 0.06f;
		constexpr float kAfter = 0.40f;
		constexpr float kDrawFor = 3.5f;

		struct Hand
		{
			bool ours{ false };
			bool down{ false }, start{ false };
			float waited{ 0.0f }, askIn{ 0.0f };
			bool drawing{ false };
			Clock::time_point seen{};
		};
		struct Cast
		{
			bool on{ false }, both{ false }, two{ false }, flow{ false }, self{ false }, going{ false }, left{ false };
			RE::MagicItem* spell{ nullptr };
			float thrust{ 0.0f }, stuck{ 0.0f }, time{ 0.0f }, charged{ 0.0f };
			State last{};
		};

		struct Data
		{
			Hand hand[2];
			Cast cast[2];
			float after[2]{};
			bool afterBoth{ false }, afterFlow[2]{}, afterSelf[2]{};
			float artIn{ 0.0f };
			int artTries{ 0 };
			bool heading{ false };
			RE::NiPoint3 point;
			bool ready{ false };
			bool loaded{ false };
			int logs{ 0 };
		};
		Data& S()
		{
			static Data* s = new Data;
			return *s;
		}
		std::atomic<std::uint8_t> g_managed{ 0 };

		std::atomic<std::uint32_t> g_arms{ 0 };
		std::atomic<float> g_armYaw{ 0.0f }, g_armPitch{ 0.0f };
		std::atomic<std::uint32_t> g_armTick{ 0 };

		using FnCharge = bool (*)(Caster*);
		using FnStep = void (*)(Caster*);
		FnCharge g_origCharge{ nullptr };
		FnStep g_origReady{ nullptr }, g_origCast{ nullptr };

		bool Logs(Data& s) { return GetConfig().logDiagnostics && s.logs++ < 300; }
		const char* Side(int i) { return i == 0 ? "left" : "right"; }

		Caster* CasterOf(RE::PlayerCharacter* pc, int side)
		{
			return static_cast<Caster*>(pc->GetMagicCaster(side == 0 ? RE::MagicSystem::CastingSource::kLeftHand : RE::MagicSystem::CastingSource::kRightHand));
		}

		bool Managed(const Caster* c)
		{
			const auto bits = g_managed.load(std::memory_order_relaxed);
			if (!bits || !c || !c->actor || !c->actor->IsPlayerRef()) return false;
			return (c->castingSource == RE::MagicSystem::CastingSource::kLeftHand && (bits & 1)) || (c->castingSource == RE::MagicSystem::CastingSource::kRightHand && (bits & 2));
		}

		bool HookedCharge(Caster* c)
		{
			if (!Managed(c)) return g_origCharge(c);
			c->costCharged = 0.0f;
			if (c->castingTimer <= 0.0f) c->castingTimer = 1e-4f;
			return true;
		}

		void HookedReady(Caster* c)
		{
			if (!Managed(c)) {
				g_origReady(c);
				return;
			}
			if (c->currentSpell && c->currentSpell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration) {
				c->state = kGoing;
				c->projectileTimer = 0.0f;
				c->StartCastImpl();
			}
		}

		void HookedCast(Caster* c)
		{
			if (Managed(c) && c->currentSpell) {
				float strength = 1.0f;
				auto reason = RE::MagicSystem::CannotCastReason::kOK;
				if (c->CheckCast(c->currentSpell, c->GetIsDualCasting(), &strength, &reason, false)) return;
			}
			g_origCast(c);
		}

		void Handler(const REL::VariantID& vtable, RE::Actor* actor)
		{
			struct Plain
			{
				std::uintptr_t vtable;
				volatile std::uint32_t refs;
				std::uint32_t pad;
			};
			static_assert(sizeof(Plain) == sizeof(RE::AnimHandler));
			Plain h{ REL::Relocation<std::uintptr_t>{ vtable }.address(), 1, 0 };
			static const RE::BSFixedString* s_none = new RE::BSFixedString("");
			using Fn = bool (*)(Plain*, RE::Actor&, const RE::BSFixedString&);
			reinterpret_cast<Fn>((*reinterpret_cast<std::uintptr_t**>(&h))[1])(&h, *actor, *s_none);
		}

		RE::MagicItem* SpellIn(RE::PlayerCharacter* pc, int side, bool* staff = nullptr)
		{
			if (staff) *staff = false;
			auto* form = pc->GetEquippedObject(side == 0);
			if (!form) return nullptr;
			auto* spell = pc->GetActorRuntimeData().selectedSpells[side == 0 ? RE::Actor::SlotTypes::kLeftHand : RE::Actor::SlotTypes::kRightHand];
			if (const auto* weapon = form->As<RE::TESObjectWEAP>()) {
				if (!weapon->IsStaff()) return nullptr;
				if (staff) *staff = true;
				return spell && spell->GetSpellType() == RE::MagicSystem::SpellType::kStaffEnchantment ? spell : nullptr;
			}
			if (form->Is(RE::FormType::Spell) || form->Is(RE::FormType::Scroll)) return spell;
			return nullptr;
		}

		const char* Obstacle(RE::PlayerCharacter* pc)
		{
			const auto& cfg = GetConfig();
			if (!cfg.enabled || !cfg.mountedCasting || !S().ready) return "off";
			RE::NiPointer<RE::Actor> mount;
			if (!pc->IsOnMount() || !pc->GetMount(mount) || !mount || !mount->IsHorse()) return "no horse";
			const auto* st = pc->AsActorState();
			if (!st || st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kIsSitting) return "getting on or off";
			if (pc->IsDead() || mount->IsDead() || st->IsBleedingOut()) return "down";
			if (st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) return "knocked down";
			if (pc->IsInKillMove()) return "kill move";
			if (st->actorState2.staggered) return "stagger";
			return nullptr;
		}

		bool Drawn(RE::PlayerCharacter* pc)
		{
			const auto* st = pc->AsActorState();
			return st && st->GetWeaponState() == RE::WEAPON_STATE::kDrawn;
		}

		bool CanDual(RE::PlayerCharacter* pc)
		{
			auto* l = SpellIn(pc, 0);
			if (!l || l != SpellIn(pc, 1) || l->GetSpellType() != RE::MagicSystem::SpellType::kSpell || l->IsTwoHanded()) return false;
			float can = 0.0f;
			RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINT::kCanDualCastSpell, pc, static_cast<RE::TESForm*>(l), &can);
			return can != 0.0f;
		}

		bool Look(RE::PlayerCharacter* pc, RE::NiPoint3& eye, RE::NiPoint3& look, float& from)
		{
			from = 25.0f;
			if (MountedFirstPerson::LookRay(eye, look)) return true;
			auto* cam = RE::PlayerCamera::GetSingleton();
			auto* root = cam ? cam->cameraRoot.get() : nullptr;
			if (!root) return false;
			const auto& w = root->world;
			look = { w.rotate.entry[0][1], w.rotate.entry[1][1], w.rotate.entry[2][1] };
			eye = w.translate;
			const float l = look.Length();
			if (!std::isfinite(l) || l < 0.5f || !std::isfinite(eye.x + eye.y + eye.z)) return false;
			look = look / l;
			const auto to = pc->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 150.0f } - eye;
			from = std::max(25.0f, to.x * look.x + to.y * look.y + to.z * look.z + 30.0f);
			return true;
		}

		const RE::BSFixedString* AimHeading()
		{
			static const RE::BSFixedString* s_name = new RE::BSFixedString("AimHeadingCurrent");
			return s_name;
		}

		bool AimFrom(Data& s, RE::PlayerCharacter* pc, int side, float& pitch)
		{
			RE::NiPoint3 eye, look, point;
			float from = 0.0f;
			if (!Look(pc, eye, look, from)) return false;
			auto* caster = CasterOf(pc, side);
			auto* node = caster ? caster->GetMagicNode() : nullptr;
			auto at = pc->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 150.0f };
			if (node && std::isfinite(node->world.translate.x) && node->world.translate.GetDistance(pc->GetPosition()) < 400.0f) at = node->world.translate;
			if (!TDMBuiltin::SpellGuidancePoint(point)) point = MountedFirstPerson::AimPoint(pc, eye, look, from);
			const auto to = point - at;
			const float level = std::hypot(to.x, to.y);
			if (!std::isfinite(to.x + to.y + to.z) || level < 1.0f) return false;
			pitch = -std::atan2(to.z, level);
			const float off = StepCore::WrapPi(pc->GetHeading(false) - std::atan2(to.x, to.y));
			const bool taken = pc->SetGraphVariableFloat(*AimHeading(), off);
			s.heading = s.heading || taken;
			s.point = point;
			return taken;
		}
		void AimBack(Data& s, RE::PlayerCharacter* pc)
		{
			if (s.heading) pc->SetGraphVariableFloat(*AimHeading(), 0.0f);
			s.heading = false;
		}

		bool ByPlace(const RE::MagicItem* spell)
		{
			const auto by = spell->GetDelivery();
			return by == RE::MagicSystem::Delivery::kTargetActor || by == RE::MagicSystem::Delivery::kTargetLocation;
		}

		using FnOrigin = void (*)(RE::PlayerCharacter*, RE::NiPoint3&);
		FnOrigin g_origOrigin{ nullptr };
		void HookedOrigin(RE::PlayerCharacter* pc, RE::NiPoint3& origin)
		{
			constexpr float kBefore = 40.0f, kPast = 200.0f;
			g_origOrigin(pc, origin);
			const auto& s = S();
			if (!s.heading || !g_managed.load(std::memory_order_relaxed)) return;
			bool place = false;
			for (const auto& c : s.cast) {
				if (!c.on || !c.going) continue;
				if (!c.spell || !ByPlace(c.spell)) return;
				place = true;
			}
			if (!place) return;
			const auto to = s.point - origin;
			const float away = to.Length();
			if (!std::isfinite(away) || away <= kBefore) return;
			origin = origin + to * (std::min(away - kBefore, kPast) / away);
		}

		void NotOwnHorse(RE::PlayerCharacter* pc, const RE::MagicItem* spell)
		{
			auto* pick = spell && ByPlace(spell) ? RE::CrosshairPickData::GetSingleton() : nullptr;
			if (!pick) return;
			const auto who = pick->GetActiveTarget().get();
			RE::NiPointer<RE::Actor> mount;
			if (who && (who.get() == pc || (pc->GetMount(mount) && who.get() == mount.get()))) pick->target[0].reset();
		}

		void Publish(const Data& s)
		{
			g_managed.store(static_cast<std::uint8_t>((s.cast[0].on ? 1 : 0) | (s.cast[1].on ? 2 : 0)), std::memory_order_relaxed);
		}

		void Interrupt(Data& s, RE::PlayerCharacter* pc, int side, bool refund, const char* why)
		{
			auto& c = s.cast[side];
			if (!c.on) return;
			auto* caster = CasterOf(pc, side);
			if (caster && caster->currentSpell && caster->currentSpell == c.spell && caster->state != State::kNone) {
				if (Logs(s)) logger::info("Mounted casting: {} hand interrupted ({}), state {}, {:.2f} s", Side(side), why, static_cast<int>(caster->state.get()), c.time);
				caster->InterruptCast(refund);
			}
		}

		bool Begin(Data& s, RE::PlayerCharacter* pc, int side, bool both)
		{
			auto* spell = SpellIn(pc, side);
			auto* caster = CasterOf(pc, side);
			if (!spell || !caster || caster->currentSpell || caster->state != State::kNone) return false;
			for (const auto* effect : spell->effects) {
				if (effect && effect->baseEffect && (effect->baseEffect->data.flags.underlying() & (1u << 24))) return false;
			}
			auto* process = pc->GetActorRuntimeData().currentProcess;
			auto* high = process ? process->high : nullptr;
			const bool dual = both && high && !spell->GetNoDualCastModifications();
			if (high) high->isDualCasting = dual;
			caster->currentSpellCost = spell->CalculateMagickaCost(pc);
			caster->SetDualCasting(dual);
			if (caster->GetIsDualCasting()) caster->currentSpellCost = RE::MagicFormulas::CalcDualCastCost(caster->currentSpellCost);
			auto& c = s.cast[side];
			c = {};
			c.on = true;
			c.both = both;
			c.two = spell->IsTwoHanded();
			c.spell = spell;
			c.flow = spell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;
			c.self = spell->GetDelivery() == RE::MagicSystem::Delivery::kSelf;
			Publish(s);
			caster->SetCurrentSpell(spell);
			caster->desiredTarget.reset();
			caster->state = kAsked;
			caster->RequestCastImpl();
			const bool ok = caster->currentSpell == spell;
			if (ok) Handler(side == 0 ? RE::VTABLE_LeftHandSpellCastHandler[0] : RE::VTABLE_RightHandSpellCastHandler[0], pc);
			else if (high) high->isDualCasting = false;
			if (Logs(s)) {
				logger::info("Mounted casting: {} {}, {} ({}, cost {:.0f}, charge {:.2f} s), art {}", both ? "both hands" : c.two ? "two-handed" : Side(side), ok ? "begins" : "refused by the game",
					spell->GetName() ? spell->GetName() : "", c.flow ? "runs while held" : "goes off at release", caster->currentSpellCost, caster->castingTimer,
					caster->castingArt ? "in hand" : "none");
			}
			if (!ok) {
				c = {};
				Publish(s);
			}
			return ok;
		}

		void Step(Data& s, RE::PlayerCharacter* pc, int side, float dt)
		{
			auto& c = s.cast[side];
			if (!c.on) return;
			auto* caster = CasterOf(pc, side);
			const auto over = [&] {
				if (Logs(s)) logger::info("Mounted casting: {} hand done, {:.2f} s, {}", Side(side), c.time, c.left ? "the spell left" : "nothing left the hand");
				if (c.left) {
					s.after[side] = c.flow ? 0.12f : kAfter;
					s.afterFlow[side] = c.flow;
					s.afterSelf[side] = c.self;
					s.afterBoth = c.both || c.two;
				}
				c = {};
				Publish(s);
			};
			if (!caster || caster->currentSpell != c.spell || caster->state == State::kNone) {
				over();
				return;
			}
			c.time += dt;
			const bool held = c.both ? s.hand[0].down && s.hand[1].down : c.two ? s.hand[0].down || s.hand[1].down : s.hand[side].down;
			const auto state = caster->state.get();
			c.stuck = state == c.last ? c.stuck + dt : 0.0f;
			c.last = state;
			if (!c.two && !c.both && SpellIn(pc, side) != c.spell) {
				Interrupt(s, pc, side, true, "another spell in hand");
			} else if (state == kAsked) {
				if (!held || c.stuck > 0.5f) Interrupt(s, pc, side, true, held ? "the charge did not start" : "let go");
			} else if (state == kCharging) {
				if (!held) Interrupt(s, pc, side, true, "let go before it was charged");
			} else if (state == State::kReady) {
				if (!held) {
					caster->state = kGoing;
					caster->StartCastImpl();
				}
			} else if (state == kGoing) {
				c.going = true;
				c.thrust += dt;
				if (c.thrust < kThrust) return;
				if (c.stuck > 1.0f) {
					Interrupt(s, pc, side, true, "it did not go off");
					return;
				}
				float pitch = 0.0f;
				const bool aimed = AimFrom(s, pc, side, pitch);
				const float was = pc->data.angle.x;
				if (aimed) pc->data.angle.x = pitch;
				NotOwnHorse(pc, c.spell);
				Handler(side == 0 ? RE::VTABLE_LeftHandSpellFireHandler[0] : RE::VTABLE_RightHandSpellFireHandler[0], pc);
				pc->data.angle.x = was;
				const auto now = caster->state.get();
				c.left = c.left || now != kGoing;
				if (Logs(s)) {
					logger::info("Mounted casting: {} hand fires, aim {:.0f} deg up ({}), state {} -> {}", c.both ? "both on the left" : Side(side), -(aimed ? pitch : was) / StepCore::kDeg,
						aimed ? "crosshair" : "no crosshair", static_cast<int>(kGoing), static_cast<int>(now));
				}
			} else if (state == State::kCasting) {
				c.left = true;
				NotOwnHorse(pc, c.spell);
				if (c.flow && !held && c.spell->GetFixedCastDuration() <= 0.0f) Interrupt(s, pc, side, false, "let go");
			}
			if (caster->currentSpell != c.spell || caster->state == State::kNone) over();
		}

		void StopAll(Data& s, RE::PlayerCharacter* pc, const char* why)
		{
			for (int i = 0; i < 2; ++i) {
				if (!s.cast[i].on) continue;
				const auto* caster = CasterOf(pc, i);
				Interrupt(s, pc, i, !(caster && caster->state == State::kCasting), why);
				s.cast[i] = {};
			}
			for (auto& h : s.hand) h.start = h.drawing = false;
			s.after[0] = s.after[1] = 0.0f;
			Publish(s);
			AimBack(s, pc);
		}

		void Start(Data& s, RE::PlayerCharacter* pc, int side, float dt)
		{
			auto& h = s.hand[side];
			if (!h.start) return;
			h.waited += dt;
			if (!Drawn(pc)) {
				const auto* st = pc->AsActorState();
				h.drawing = true;
				if (h.waited > kDrawFor) {
					h.start = false;
				} else if ((h.askIn -= dt) <= 0.0f && st->GetWeaponState() != RE::WEAPON_STATE::kDrawing) {
					h.askIn = 0.25f;
					pc->DrawWeaponMagicHands(true);
				}
				if (!h.down && st->GetWeaponState() >= RE::WEAPON_STATE::kDrawing && st->GetWeaponState() <= RE::WEAPON_STATE::kDrawn) h.start = false;
				return;
			}
			if (h.drawing) {
				h.drawing = false;
				h.waited = 0.0f;
			}
			if (!h.down || h.waited > 1.5f) {
				h.start = false;
				return;
			}
			const auto* st = pc->AsActorState();
			if (st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) return;
			auto* spell = SpellIn(pc, side);
			if (!spell) {
				h.start = false;
				return;
			}
			auto& o = s.hand[1 - side];
			const auto busy = [&](int i) {
				const auto* c = CasterOf(pc, i);
				return s.cast[i].on || (c && c->currentSpell);
			};
			if (spell->IsTwoHanded()) {
				if (busy(0) || busy(1)) return;
				Begin(s, pc, 0, false);
				h.start = o.start = false;
				return;
			}
			if (busy(side) || (s.cast[0].on && (s.cast[0].both || s.cast[0].two))) return;
			if (!busy(1 - side) && CanDual(pc)) {
				if (o.start && o.down) {
					Begin(s, pc, 0, true);
					h.start = o.start = false;
					return;
				}
				if (h.waited < kChord) return;
			}
			Begin(s, pc, side, false);
			h.start = false;
		}

		void Art(Data& s, RE::PlayerCharacter* pc, float dt)
		{
			if (!Drawn(pc)) {
				s.artIn = 0.6f;
				s.artTries = 0;
				return;
			}
			if (s.artTries >= 4 || (s.artIn -= dt) > 0.0f) return;
			s.artIn = 1.0f;
			for (int i = 0; i < 2; ++i) {
				bool staff = false;
				auto* caster = CasterOf(pc, i);
				if (!SpellIn(pc, i, &staff) || staff || !caster || caster->castingArt || caster->currentSpell) continue;
				++s.artTries;
				caster->SelectSpellImpl();
				if (Logs(s)) logger::info("Mounted casting: {} hand had no glow, asked for it", Side(i));
			}
		}

		void PublishArms(Data& s, RE::PlayerCharacter* pc)
		{
			std::uint32_t bits = 0;
			RE::NiPoint3 eye, look;
			float from = 0.0f;
			if (Look(pc, eye, look, from)) {
				Arms a;
				const bool drawn = Drawn(pc);
				for (int i = 0; i < 2; ++i) {
					a.spell[i] = drawn && SpellIn(pc, i, &a.staff[i]) != nullptr;
					const int by = s.cast[0].on && (s.cast[0].both || s.cast[0].two) ? 0 : i;
					const auto& c = s.cast[by];
					if (c.on) {
						a.phase[i] = c.going ? c.flow ? Phase::kFlow : Phase::kRelease : Phase::kCharge;
						a.self[i] = c.self;
						a.both = a.both || c.both || c.two;
					} else if (const int last = s.afterBoth ? 0 : i; s.after[last] > 0.0f) {
						a.phase[i] = s.afterFlow[last] ? Phase::kFlow : Phase::kRelease;
						a.self[i] = s.afterSelf[last];
						a.both = s.afterBoth;
					}
				}
				if (a.spell[0] || a.spell[1]) {
					bits = 1u << 31;
					for (int i = 0; i < 2; ++i) {
						bits |= ((a.spell[i] ? 1u : 0u) | (a.staff[i] ? 2u : 0u) | (a.self[i] ? 4u : 0u) | (static_cast<std::uint32_t>(a.phase[i]) << 3)) << (i * 8);
					}
					if (a.both) bits |= 1u << 30;
					g_armYaw.store(StepCore::WrapPi(std::atan2(look.x, look.y) - pc->GetAngleZ()));
					g_armPitch.store(std::asin(std::clamp(look.z, -1.0f, 1.0f)));
					g_armTick.store(::GetTickCount());
				}
			}
			g_arms.store(bits);
		}
	}

	void Install()
	{
		auto& s = S();
		if (s.ready) return;
		if (REL::Module::IsVR()) {
			logger::info("Mounted casting: not in VR");
			return;
		}
		REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_ActorMagicCaster[0] };
		g_origCharge = reinterpret_cast<FnCharge>(vtable.write_vfunc(0x04, &HookedCharge));
		g_origReady = reinterpret_cast<FnStep>(vtable.write_vfunc(0x05, &HookedReady));
		g_origCast = reinterpret_cast<FnStep>(vtable.write_vfunc(0x06, &HookedCast));
		REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
		g_origOrigin = reinterpret_cast<FnOrigin>(player.write_vfunc(0x117, &HookedOrigin));
		s.ready = true;
		logger::info("Mounted casting: ready");
	}

	bool OnButton(RE::PlayerCharacter* pc, const RE::ButtonEvent* ev, bool right, bool left)
	{
		auto& s = S();
		if (!s.ready || !pc || !ev || right == left) return false;
		const int side = right ? 1 : 0;
		auto& h = s.hand[side];
		if (ev->IsDown()) {
			h = {};
			bool staff = false;
			const char* no = Obstacle(pc);
			const auto* spell = no && std::string_view(no) != "stagger" ? nullptr : SpellIn(pc, side, &staff);
			if (!spell && !(staff && !no)) return false;
			h.ours = true;
			h.seen = Clock::now();
			if (no || !spell) return true;
			h.down = true;
			auto& c = s.cast[side];
			const auto* caster = CasterOf(pc, side);
			if (c.on && caster && caster->state == State::kCasting) {
				Interrupt(s, pc, side, false, "pressed again");
			} else {
				h.start = true;
			}
			return true;
		}
		if (!h.ours) return false;
		h.seen = Clock::now();
		if (Keys::LetGo(*ev)) h.down = h.ours = false;
		return true;
	}

	void Update(float dt)
	{
		auto& s = S();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!s.ready || !pc) return;
		const char* no = Obstacle(pc);
		if (no) {
			if (s.cast[0].on || s.cast[1].on || s.heading || s.hand[0].start || s.hand[1].start) StopAll(s, pc, no);
			s.after[0] = s.after[1] = 0.0f;
			s.artTries = 0;
			g_arms.store(0);
			return;
		}
		if (std::exchange(s.loaded, false)) {
			for (int i = 0; i < 2; ++i) {
				auto* caster = CasterOf(pc, i);
				if (!caster || !caster->currentSpell || caster->state == State::kNone || s.cast[i].on) continue;
				if (Logs(s)) logger::info("Mounted casting: {} hand was casting in the save (state {}), ended", Side(i), static_cast<int>(caster->state.get()));
				caster->InterruptCast(false);
			}
		}
		const auto now = Clock::now();
		for (auto& h : s.hand) {
			if (h.down && now - h.seen > std::chrono::milliseconds(400)) h.down = h.ours = false;
		}
		if (const auto* st = pc->AsActorState(); (s.cast[0].on || s.cast[1].on) && st->GetWeaponState() != RE::WEAPON_STATE::kDrawn) StopAll(s, pc, "hands put away");
		Step(s, pc, 0, dt);
		Step(s, pc, 1, dt);
		Start(s, pc, 0, dt);
		Start(s, pc, 1, dt);
		for (int i = 0; i < 2; ++i) s.after[i] = std::max(0.0f, s.after[i] - dt);
		if (s.after[0] <= 0.0f && s.after[1] <= 0.0f) s.afterBoth = false;
		Art(s, pc, dt);
		float pitch = 0.0f;
		if (s.cast[0].on || s.cast[1].on) AimFrom(s, pc, s.cast[1].on ? 1 : 0, pitch);
		else AimBack(s, pc);
		PublishArms(s, pc);
	}

	void OnGamePaused()
	{
		auto& s = S();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !s.ready) return;
		if (s.cast[0].on || s.cast[1].on) StopAll(s, pc, "menu");
		for (auto& h : s.hand) h.down = h.start = false;
	}

	void Stop()
	{
		auto& s = S();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !s.ready) return;
		if (s.cast[0].on || s.cast[1].on || s.hand[0].start || s.hand[1].start) StopAll(s, pc, "switched off");
		for (auto& h : s.hand) h = {};
		AimBack(s, pc);
		g_arms.store(0);
	}

	void Release()
	{
		auto& s = S();
		if (auto* pc = RE::PlayerCharacter::GetSingleton(); pc && s.ready) AimBack(s, pc);
	}

	void ResetState()
	{
		auto& s = S();
		Release();
		const bool ready = s.ready;
		const int logs = s.logs;
		s = {};
		s.ready = ready;
		s.logs = logs;
		s.loaded = true;
		Publish(s);
		g_arms.store(0);
	}

	bool Casts()
	{
		const auto& s = S();
		return s.cast[0].on || s.cast[1].on || s.hand[0].start || s.hand[1].start;
	}

	bool GetArms(Arms& out)
	{
		const auto bits = g_arms.load();
		if (!(bits >> 31) || ::GetTickCount() - g_armTick.load() > 250) return false;
		for (int i = 0; i < 2; ++i) {
			const auto b = bits >> (i * 8);
			out.spell[i] = (b & 1) != 0;
			out.staff[i] = (b & 2) != 0;
			out.self[i] = (b & 4) != 0;
			out.phase[i] = static_cast<Phase>(b >> 3 & 3);
		}
		out.both = (bits >> 30 & 1) != 0;
		out.yaw = g_armYaw.load();
		out.pitch = g_armPitch.load();
		return true;
	}
}
