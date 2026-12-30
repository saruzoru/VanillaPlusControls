// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "blocking_combat.h"
#include "havok_pose_engine.h"

#include "attack_compat.h"
#include "beast_first_person.h"
#include "config.h"
#include "dodge_sneak.h"
#include "esp_forms.h"
#include "mounted_block.h"
#include "offsets.h"

#include <bit>

namespace VPC::Blocking
{
	namespace
	{
		std::atomic<std::int64_t> g_playerBlockedHitMs{ 0 };
		std::atomic<std::int64_t> g_playerAttackCancelMs{ 0 };
		thread_local bool t_ownGuardBreak = false;
		std::atomic<int> g_blockReactionLogged{ 0 };
		std::atomic<std::int64_t> g_staggerCutAtMs{ 0 };

		std::int64_t NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		float StaminaSpent(RE::Actor& actor)
		{
			return std::max(0.0f, -actor.GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina));
		}

		struct StaminaSample
		{
			RE::FormID owner{};
			float previous{ -1.0f };

			void Update(RE::Actor& actor)
			{
				auto* values = actor.AsActorValueOwner();
				if (!values) {
					*this = {};
					return;
				}
				const auto id = actor.GetFormID();
				const float spent = StaminaSpent(actor);
				if (id == owner && previous >= 0.0f && spent > previous) {
					values->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, spent - previous);
					previous = StaminaSpent(actor);
				} else {
					owner = id;
					previous = spent;
				}
			}
		};

		StaminaSample g_riderStamina, g_horseStamina;
		float g_sprintSpent{ -1.0f };

		void UpdateSprintFloor(RE::PlayerCharacter& pc, float dt)
		{
			static bool s_logged = false;
			const auto& cfg = GetConfig();
			auto* values = pc.AsActorValueOwner();
			auto* st = pc.AsActorState();
			if (!cfg.enabled || cfg.sprintStaminaFloor <= 0.0f || !values || !st || !st->IsSprinting() || pc.IsOnMount() || pc.IsDead()) {
				g_sprintSpent = -1.0f;
				s_logged = false;
				return;
			}
			constexpr auto stamina = RE::ActorValue::kStamina;
			const float current = values->GetActorValue(stamina);
			const float floor = pc.GetActorValueMax(stamina) * cfg.sprintStaminaFloor / 100.0f;
			const float spent = StaminaSpent(pc);
			const float loss = spent - g_sprintSpent;
			const float back = std::min(loss, floor - current);
			if (g_sprintSpent >= 0.0f && back > 0.0f && loss <= std::max(1.5f, 90.0f * std::clamp(dt, 0.0f, 0.1f))) {
				values->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, stamina, back);
				if (!s_logged && cfg.logDiagnostics) logger::info("Sprint: free from {:.0f} stamina down (at {:.1f})", floor, current);
				s_logged = true;
				g_sprintSpent = StaminaSpent(pc);
			} else {
				g_sprintSpent = spent;
			}
		}

		bool PlayerFightingNow(RE::PlayerCharacter* pc, bool& byTarget)
		{
			byTarget = false;
			if (pc->IsInCombat()) return true;
			static std::chrono::steady_clock::time_point s_next{};
			static bool s_targeted = false;
			const auto now = std::chrono::steady_clock::now();
			if (now >= s_next) {
				s_next = now + std::chrono::milliseconds(250);
				s_targeted = false;
				if (auto* lists = RE::ProcessLists::GetSingleton()) {
					const auto me = pc->GetHandle();
					for (auto& h : lists->highActorHandles) {
						auto a = h.get();
						if (a && a.get() != pc && !a->IsDead() && a->GetActorRuntimeData().currentCombatTarget == me) {
							s_targeted = true;
							break;
						}
					}
				}
			}
			byTarget = s_targeted;
			return s_targeted;
		}

		void LogMountedStamina(RE::PlayerCharacter* pc, bool enabled, bool fighting, bool byTarget)
		{
			if (!GetConfig().logDiagnostics || !pc || !pc->IsOnMount()) return;
			static std::chrono::steady_clock::time_point s_next{};
			static int s_lines = 0;
			RE::NiPointer<RE::Actor> horse;
			if (!pc->GetMount(horse) || !horse) return;
			const auto* hst = horse->AsActorState();
			if (!hst || !hst->IsSprinting() || s_lines >= 40) return;
			const auto now = std::chrono::steady_clock::now();
			if (now < s_next) return;
			s_next = now + std::chrono::seconds(3);
			++s_lines;
			auto* av = horse->AsActorValueOwner();
			logger::info("Mounted sprint: horse stamina {:.0f} / {:.0f}, player in combat {} (game flag {}, enemy targeting {}), "
			             "free-stamina refund {}", av ? av->GetActorValue(RE::ActorValue::kStamina) : -1.0f,
				av ? horse->GetActorValueMax(RE::ActorValue::kStamina) : -1.0f, fighting ? "yes" : "no",
				pc->IsInCombat() ? "yes" : "no", byTarget ? "yes" : "no", enabled && !fighting ? "ON" : "off");
		}

		void UpdateStamina(RE::PlayerCharacter* pc, bool enabled)
		{
			bool byTarget = false;
			const bool eligible = enabled && pc && !pc->IsDead();
			const bool fighting = eligible && PlayerFightingNow(pc, byTarget);
			if (eligible) LogMountedStamina(pc, enabled, fighting, byTarget);
			if (!eligible || fighting) {
				g_riderStamina = {};
				g_horseStamina = {};
				return;
			}
			g_riderStamina.Update(*pc);

			RE::NiPointer<RE::Actor> horse;
			if (!pc->IsOnMount() || !pc->GetMount(horse) || !horse || horse->IsDead() ||
				horse->IsInCombat() || !horse->IsHorse()) {
				g_horseStamina = {};
				return;
			}
			g_horseStamina.Update(*horse);
		}

		using FnMeleeHit = void (*)(RE::Actor*, RE::HitData&);
		using FnCannotRegenStamina = bool (*)(RE::ActorState*, std::uint32_t);
		using FnMeleeCollision = void (*)(RE::Actor*, RE::Actor*, void*, bool);

		FnMeleeHit g_origMeleeHit{ nullptr };
		FnCannotRegenStamina g_origCannotRegenStamina{ nullptr };
		FnMeleeCollision g_origMeleeCollision{ nullptr };

		std::int64_t NowTicks()
		{
			return std::chrono::steady_clock::now().time_since_epoch().count();
		}
		std::int64_t ToTicks(float seconds)
		{
			return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(seconds)).count();
		}

		struct PlayerPushback
		{
			std::atomic<const RE::bhkCharacterController*> ctrl{ nullptr };
			std::atomic<std::int64_t> start{ 0 };
			std::atomic<float> dirX{ 0.0f }, dirY{ 0.0f }, v0{ 0.0f }, dur{ 0.0f };
		} g_pushback;

		void StartPlayerPushback(RE::Actor* player, RE::Actor* aggressor, const RE::HitData& hitData, float impact, bool stagger,
			float delay)
		{
			const auto& cfg = GetConfig();
			if (cfg.blockPushback <= 0.0f || !player || player->IsOnMount() || Offsets::InMidair(player)) return;
			float dx = 0.0f, dy = 0.0f;
			if (aggressor) {
				dx = player->GetPositionX() - aggressor->GetPositionX();
				dy = player->GetPositionY() - aggressor->GetPositionY();
			}
			if (std::hypot(dx, dy) < 1.0f) {
				dx = -std::sin(player->GetAngleZ());
				dy = -std::cos(player->GetAngleZ());
			}
			const float len = std::hypot(dx, dy);
			float mult = stagger ? 7.0f : 1.6f + 4.4f * std::pow(impact, 1.2f);
			if (!hitData.flags.any(RE::HitData::Flag::kBlockWithWeapon)) mult *= 0.8f;
			const float dist = std::min(cfg.blockPushback * mult, 120.0f);
			const float dur = 0.20f + 0.14f * impact;
			g_pushback.dirX.store(dx / len);
			g_pushback.dirY.store(dy / len);
			g_pushback.v0.store(3.0f * dist / dur);
			g_pushback.dur.store(dur);
			g_pushback.ctrl.store(player->GetCharController());
			g_pushback.start.store(NowTicks() + ToTicks(delay));
			if (cfg.logDiagnostics) {
				logger::info("Block pushback: {:.1f} units over {:.2f} s, starting after {:.0f} ms{}", dist, dur, delay * 1000.0f,
					hitData.flags.any(RE::HitData::Flag::kBlockWithWeapon) ? "" : " (shield)");
			}
		}

		struct FreezeEntry
		{
			RE::FormID id{ 0 };
			std::int64_t from{ 0 };
			std::int64_t to{ 0 };
		};
		constexpr float kFreezeSpeed = 0.1f;
		constexpr float kFreezeOut = 0.07f;
		std::mutex g_freezeMutex;
		std::array<FreezeEntry, 8> g_freezes{};
		std::atomic<std::int64_t> g_freezeAnyUntil{ 0 };
		std::atomic<bool> g_hasPrecision{ false };

		void AddFreeze(RE::FormID id, float delay, float length)
		{
			if (!id || length <= 0.0f) return;
			const auto now = NowTicks();
			const auto from = now + ToTicks(delay);
			const auto to = from + ToTicks(length);
			std::lock_guard lk(g_freezeMutex);
			FreezeEntry* slot = nullptr;
			for (auto& e : g_freezes) {
				if (e.id == id) { slot = &e; break; }
			}
			if (!slot) {
				for (auto& e : g_freezes) {
					if (e.to <= now) { slot = &e; break; }
				}
			}
			if (!slot) slot = &g_freezes[0];
			*slot = FreezeEntry{ id, from, to };
			if (const auto out = to + ToTicks(kFreezeOut); out > g_freezeAnyUntil.load()) g_freezeAnyUntil = out;
		}

		float FreezeScaleOf(RE::FormID id)
		{
			const auto now = NowTicks();
			if (now >= g_freezeAnyUntil.load(std::memory_order_relaxed)) return 1.0f;
			std::lock_guard lk(g_freezeMutex);
			for (const auto& e : g_freezes) {
				if (e.id != id || now < e.from) continue;
				if (now < e.to) return kFreezeSpeed;
				const float u = std::chrono::duration<float>(std::chrono::steady_clock::duration(now - e.to)).count() / kFreezeOut;
				if (u < 1.0f) return std::lerp(kFreezeSpeed, 1.0f, u * u * (3.0f - 2.0f * u));
			}
			return 1.0f;
		}

		using FnModifyAnimData = void (*)(RE::Actor*, RE::BSAnimationUpdateData&);
		FnModifyAnimData g_origModAnimPC{ nullptr };
		FnModifyAnimData g_origModAnimChar{ nullptr };

		void HookedModAnimPC(RE::Actor* a_actor, RE::BSAnimationUpdateData& a_data)
		{
			g_origModAnimPC(a_actor, a_data);
			if (a_actor) a_data.deltaTime *= FreezeScaleOf(a_actor->GetFormID());
		}

		void HookedModAnimChar(RE::Actor* a_actor, RE::BSAnimationUpdateData& a_data)
		{
			g_origModAnimChar(a_actor, a_data);
			if (a_actor) a_data.deltaTime *= FreezeScaleOf(a_actor->GetFormID());
		}

		struct ImpactRecord
		{
			std::atomic<RE::FormID> victim{ 0 };
			std::atomic<std::int64_t> at{ 0 };
			std::atomic<float> strength{ 0.5f }, snap{ 0.05f }, hold{ 0.0f };
			std::atomic<bool> stagger{ false };
		} g_lastImpact;

		float StaggerOf(const RE::HitData& h)
		{
			return std::bit_cast<float>(h.stagger);
		}

		RE::Setting* Gmst(const char* name)
		{
			auto* gsc = RE::GameSettingCollection::GetSingleton();
			return gsc ? gsc->GetSetting(name) : nullptr;
		}

		float GmstF(const char* name, float def)
		{
			auto* s = Gmst(name);
			return s ? s->GetFloat() : def;
		}

		float DiffMultToPC()
		{
			static constexpr const char* kNames[] = { "fDiffMultHPToPCVE", "fDiffMultHPToPCE", "fDiffMultHPToPCN",
				"fDiffMultHPToPCH", "fDiffMultHPToPCVH", "fDiffMultHPToPCL" };
			auto* pc = RE::PlayerCharacter::GetSingleton();
			const int d = pc ? std::clamp(static_cast<int>(pc->GetGameStatsData().difficulty), 0, 5) : 2;
			return GmstF(kNames[d], 1.0f);
		}

		float ComputeBlockImpact(RE::Actor* player, RE::Actor* aggressor, const RE::HitData& h, float& outShare, bool& outStagger, bool& outGuessed)
		{
			const auto& cfg = GetConfig();
			auto* avo = player->AsActorValueOwner();
			const float maxHP = std::max(1.0f, (avo ? avo->GetPermanentActorValue(RE::ActorValue::kHealth) : 100.0f) +
													 player->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, RE::ActorValue::kHealth));
			const float stagger = StaggerOf(h);
			const float diff = DiffMultToPC();
			const float full = std::max(0.05f, cfg.blockImpactFullDamage);
			outShare = std::max(0.0f, h.totalDamage) * diff / maxHP;
			float rawShare = std::max(0.0f, h.physicalDamage) * diff / maxHP;
			outGuessed = false;
			if (h.physicalDamage <= 0.0f && h.totalDamage <= 0.0f && aggressor) {
				float weapon = h.weapon ? static_cast<float>(h.weapon->GetAttackDamage()) : 0.0f;
				if (auto* av = aggressor->AsActorValueOwner(); av && (!h.weapon || h.weapon->IsHandToHandMelee())) {
					weapon = std::max(weapon, av->GetActorValue(RE::ActorValue::kUnarmedDamage));
				}
				float mult = h.attackData ? std::clamp(h.attackData->data.damageMult, 0.5f, 3.0f) : 1.0f;
				if (h.flags.any(RE::HitData::Flag::kPowerAttack)) mult = std::max(mult, 2.0f);
				rawShare = 1.2f * weapon * mult / std::clamp(maxHP, 100.0f, 250.0f);
				outShare = 0.5f * rawShare;
				outGuessed = weapon > 0.0f;
			}
			float impact = std::pow(std::clamp(outShare / full, 0.0f, 1.0f), 0.6f);
			impact = std::max(impact, 0.15f * std::clamp(rawShare / full, 0.0f, 1.0f));

			const float floorK = std::clamp(cfg.blockImpactMinimum, 0.0f, 1.0f);
			impact = floorK + (1.0f - floorK) * impact;
			outStagger = stagger > 0.0f;
			if (outStagger) impact = std::max(impact, 0.6f + 0.4f * std::clamp(stagger, 0.0f, 1.0f));
			if (h.attackData && h.attackData->data.knockDown > 0.0f) impact = 1.0f;
			if (h.flags.any(RE::HitData::Flag::kBash)) {
				impact = std::max(impact, h.flags.any(RE::HitData::Flag::kPowerAttack) ? 0.5f : 0.3f);
			}

			const bool knockDown = h.attackData && h.attackData->data.knockDown > 0.0f;
			if (!h.flags.any(RE::HitData::Flag::kBlockWithWeapon) && !knockDown) {
				impact *= std::clamp(cfg.blockImpactShieldMult, 0.0f, 1.0f);
			}
			return std::clamp(impact, 0.05f, 1.0f);
		}

		struct RumbleScale
		{
			RE::Setting* strength{ nullptr };
			RE::Setting* time{ nullptr };
			float origStrength{ 0.0f };
			float origTime{ 0.0f };
			bool active{ false };

			void Apply(float impact, bool stagger)
			{
				strength = Gmst("fRumbleBlockStrength");
				time = Gmst("fRumbleBlockTime");
				if (!strength || !time) return;
				origStrength = strength->GetFloat();
				origTime = time->GetFloat();
				const float k = stagger ? 1.0f : impact;
				strength->data.f = std::clamp(origStrength * (0.4f + 1.6f * k), 0.0f, 1.0f);
				time->data.f = origTime * (0.6f + 1.4f * k);
				active = true;
			}

			void Restore()
			{
				if (!active) return;
				strength->data.f = origStrength;
				time->data.f = origTime;
				active = false;
			}
		};

		float BlockHitSide(const RE::Actor* player, const RE::Actor* aggressor, const RE::NiPoint3& contact)
		{
			const auto origin = player->GetPosition();
			const float yaw = player->GetAngleZ();
			if (!std::isfinite(yaw)) return 0.0f;
			const float sx = std::sin(yaw), cy = std::cos(yaw);
			const auto sideOf = [&](const RE::NiPoint3& point, bool onGuard) {
				const float x = point.x - origin.x, y = point.y - origin.y;
				const float distance = std::hypot(x, y);
				if (!std::isfinite(distance) || distance < 6.0f) return 0.0f;
				if (onGuard && (distance > 110.0f || !(std::abs(point.z - origin.z) <= 180.0f))) return 0.0f;
				const float left = y * sx - x * cy;

				if (std::abs(left) < std::max(6.0f, 0.18f * distance) || x * sx + y * cy < -0.15f * distance) return 0.0f;
				return std::clamp(1.35f * (left / distance), -1.0f, 1.0f);
			};
			if (contact.x != 0.0f || contact.y != 0.0f || contact.z != 0.0f) {
				if (const float side = sideOf(contact, true); side != 0.0f) return side;
			}
			return aggressor ? sideOf(aggressor->GetPosition(), false) : 0.0f;
		}

		void StartPlayerBlockImpact(RE::Actor* player, RE::Actor* aggressor, const RE::HitData& hitData, bool isProj,
			RumbleScale& rumble)
		{
			const auto& cfg = GetConfig();
			float share = 0.0f;
			bool stagger = false;
			bool guessed = false;
			const float impact = ComputeBlockImpact(player, aggressor, hitData, share, stagger, guessed);
			const float snap = stagger ? 0.065f : std::lerp(0.035f, 0.060f, impact);
			const float hold = cfg.blockImpactFreeze ?
				std::max(0.0f, cfg.blockImpactFreezeTime) * (stagger ? 1.25f : std::lerp(0.375f, 1.0f, impact)) : 0.0f;

			g_lastImpact.strength = impact;
			g_lastImpact.snap = snap;
			g_lastImpact.hold = hold;
			g_lastImpact.stagger = stagger;
			g_lastImpact.victim = player->GetFormID();
			g_lastImpact.at = NowTicks();

			if (cfg.blockImpactRecoil && !cfg.noBlockStun) {
				PoseEngine::OnBlockedHit(player, impact, stagger, BlockHitSide(player, aggressor, hitData.hitPosition));
			}

			const bool freezeActors = cfg.blockImpactFreeze && hold > 0.0f && !g_hasPrecision.load();
			if (freezeActors && aggressor && !isProj) AddFreeze(aggressor->GetFormID(), 0.0f, snap + hold + 0.01f);

			float shake = 0.0f, shakeDur = 0.0f;
			if (cfg.cameraMovement && cfg.blockImpactShake && cfg.blockImpactShakeStrength > 0.0f) {
				if (stagger) {
					shake = 1.5f;
					shakeDur = 0.5f;
				} else {
					shake = 0.3f + 0.85f * std::pow(impact, 1.2f);
					shakeDur = 0.2f + 0.2f * impact;
				}
				shake *= cfg.blockImpactShakeStrength;
				if (shake > 0.01f) {
					if (auto* tasks = SKSE::GetTaskInterface()) {
						const RE::NiPoint3 at = player->GetPosition();
						tasks->AddTask([shake, shakeDur, at] { RE::ShakeCamera(shake, at, shakeDur); });
					}
				}
			}

			if (cfg.blockImpactRumble) rumble.Apply(impact, stagger);

			if (cfg.shieldBlockClang && !hitData.flags.any(RE::HitData::Flag::kBlockWithWeapon) &&
				(!hitData.weapon || hitData.weapon->IsHandToHandMelee())) {
				auto* armo = player->GetEquippedObject(true) ? player->GetEquippedObject(true)->As<RE::TESObjectARMO>() : nullptr;
				auto* dh = RE::TESDataHandler::GetSingleton();
				auto* am = RE::BSAudioManager::GetSingleton();
				if (armo && armo->IsShield() && dh && am) {
					const RE::FormID id = armo->IsHeavyArmor() ? 0x03C744 : 0x03C740;
					if (auto* sndr = dh->LookupForm<RE::BGSSoundDescriptorForm>(id, "Skyrim.esm")) {
						RE::BSSoundHandle snd;
						am->GetSoundHandle(snd, sndr->soundDescriptor);
						snd.SetPosition(player->GetPosition());
						snd.Play();
					}
				}
			}

			if (!isProj) StartPlayerPushback(player, aggressor, hitData, impact, stagger, 0.0f);

			if (cfg.logDiagnostics) {
				char rumbleTxt[48] = "game's";
				if (rumble.active) {
					std::snprintf(rumbleTxt, sizeof(rumbleTxt), "%.2f / %.2f s", rumble.strength->GetFloat(), rumble.time->GetFloat());
				}
				logger::info("Block impact: {:.1f} damage after armor+block ({:.1f}% of max health; {:.1f} before), stagger {:.2f} -> "
							 "strength {:.2f}{}{}; snap {:.0f} ms, hold {:.0f} ms ({}), shake {:.2f} / {:.2f} s, rumble {}",
					hitData.totalDamage, share * 100.0f, hitData.physicalDamage, StaggerOf(hitData), impact, stagger ? " (staggers)" : "",
					guessed ? " (no damage: taken from the attacker's weapon)" : "",
					snap * 1000.0f, hold * 1000.0f,
					freezeActors ? "attacker frozen" : (g_hasPrecision.load() ? "Precision freezes" : "no freeze"),
					shake, shakeDur, rumbleTxt);
			}
		}

		void UnarmedBashImpact(RE::Actor* attacker, RE::Actor* victim, const RE::HitData& hit)
		{
			if (!PoseEngine::OwnBash() || attacker->IsOnMount() || (hit.weapon && !hit.weapon->IsHandToHandMelee())) return;
			if (const auto* ctl = RE::MenuControls::GetSingleton(); ctl && ctl->InBeastForm()) return;
			for (bool left : { true, false }) {
				const auto* item = attacker->GetEquippedObject(left);
				const auto* weapon = item ? item->As<RE::TESObjectWEAP>() : nullptr;
				if (item && (!weapon || !weapon->IsHandToHandMelee())) return;
			}
			auto* data = RE::TESDataHandler::GetSingleton();
			auto* audio = RE::BSAudioManager::GetSingleton();
			const RE::FormID id = hit.flags.any(RE::HitData::Flag::kBlocked) ? 0x0C1AD1 : 0x0C190D;
			auto* desc = data && audio ? data->LookupForm<RE::BGSSoundDescriptorForm>(id, "Skyrim.esm") : nullptr;
			if (!desc || !desc->soundDescriptor) return;
			RE::BSSoundHandle sound;
			audio->GetSoundHandle(sound, desc->soundDescriptor);
			const auto& p = hit.hitPosition;
			const auto origin = victim->GetPosition();
			const auto delta = p - origin;
			sound.SetPosition(delta.SqrLength() < 256.0f * 256.0f ? p : origin);
			const bool played = sound.Play();
			if (GetConfig().logDiagnostics) logger::info("Unarmed bash impact: victim {:08X}, sound {:08X}, played {}", victim->GetFormID(), id, played);
		}

		using ImpactSink = RE::BSTEventSink<RE::BGSCombatImpactEvent>;
		using ImpactSource = RE::BSTEventSource<RE::BGSCombatImpactEvent>;
		using ImpactFn = RE::BSEventNotifyControl (*)(ImpactSink*, const RE::BGSCombatImpactEvent*, ImpactSource*);
		ImpactFn g_origCombatImpact{ nullptr };

		bool ImpactTarget(const RE::BGSCombatImpactEvent* event, RE::ActorHandle& target) noexcept
		{
			__try {
				const RE::HitData* hit{};
				std::memcpy(&hit, event, sizeof(hit));
				if (!hit || !hit->target) return false;
				target = hit->target;
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		RE::BSEventNotifyControl HookedCombatImpact(ImpactSink* sink, const RE::BGSCombatImpactEvent* event, ImpactSource* source)
		{
			RE::ActorHandle target;
			if (!source && event && GetConfig().enabled && ImpactTarget(event, target)) {
				const auto victim = target.get();
				if (victim && Dodge::HasActiveIFrames(victim.get())) {
					if (GetConfig().logDiagnostics) logger::info("Dodge: skipped combat impact sound for {:08X}", victim->GetFormID());
					return RE::BSEventNotifyControl::kContinue;
				}
			}
			return g_origCombatImpact(sink, event, source);
		}

		void InstallCombatImpact()
		{
			if (g_origCombatImpact) return;
			auto* sink = static_cast<ImpactSink*>(RE::BGSImpactManager::GetSingleton());
			REL::Relocation<std::uintptr_t> table{ RE::VTABLE_BGSImpactManager[1] };
			std::uintptr_t live{};
			if (sink) std::memcpy(&live, sink, sizeof(live));
			if (!g_origMeleeHit || !live || live != table.address() ||
				!Offsets::ExecutablePage(reinterpret_cast<const std::uintptr_t*>(live)[1])) {
				logger::warn("Dodge: combat impact hook NOT installed");
				return;
			}
			g_origCombatImpact = reinterpret_cast<ImpactFn>(table.write_vfunc(0x01, &HookedCombatImpact));
			logger::info("Dodge: combat impact hook installed");
		}

		void HookedMeleeHit(RE::Actor* victim, RE::HitData& hitData)
		{
			const auto& cfg = GetConfig();
			RumbleScale rumble;
			if (cfg.enabled && victim) {
				if (Dodge::HasActiveIFrames(victim)) {
					return;
				}

				RE::Actor* aggressor = hitData.aggressor.get().get();
				if (aggressor && aggressor->IsPlayerRef() && !hitData.sourceRef) {
					BeastFirstPerson::NoteHit(hitData.flags.any(RE::HitData::Flag::kPowerAttack));
					if (hitData.flags.any(RE::HitData::Flag::kBash)) UnarmedBashImpact(aggressor, victim, hitData);
				}

				const bool isBlocking = hitData.flags.any(RE::HitData::Flag::kBlocked);
				const bool isProj = static_cast<bool>(hitData.sourceRef);

				if (cfg.waterAttackDamage && aggressor && aggressor->IsPlayerRef() && !isProj && !hitData.flags.any(RE::HitData::Flag::kBash)) {
					if (const float share = PoseEngine::PlayerWaterAttackSpeed(); share < 0.999f) {
						if (cfg.logDiagnostics) logger::info("Attack in water: damage {:.1f} x {:.2f}", hitData.totalDamage, share);
						hitData.totalDamage *= share;
						hitData.physicalDamage *= share;
					}
				}
				if (isBlocking && !AttackCompat::Parrying(victim)) {
					if (victim->IsPlayerRef()) {
						g_playerBlockedHitMs = NowMs();
						StartPlayerBlockImpact(victim, aggressor, hitData, isProj, rumble);
					}
					if (cfg.shieldOfStamina && !AttackCompat::BlockStaminaAside() && (victim->IsPlayerRef() || cfg.sosNPC) && hitData.totalDamage > 0.0f) {
						if (auto* avo = victim->AsActorValueOwner()) {
							const float mult = victim->IsPlayerRef() ? cfg.sosPCStaminaMult : cfg.sosNPCStaminaMult;
							const float stamCost = hitData.totalDamage * mult;
							const float curStam = std::max(0.0f, avo->GetActorValue(RE::ActorValue::kStamina));
							if (curStam >= stamCost) {
								float gameCost = 0.0f;
								if (cfg.sosSingleStaminaCost) {
									gameCost = std::max(0.0f, hitData.percentBlocked * hitData.physicalDamage * GmstF("fStaminaBlockDmgMult", 0.25f) +
																  StaggerOf(hitData) * GmstF("fStaminaBlockStaggerMult", 5.0f) + GmstF("fStaminaBlockBase", 0.0f));
								}
								const float charge = std::max(0.0f, stamCost - gameCost);
								if (charge > 0.0f) {
									avo->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, -charge);
								}

								const bool keepStagger = cfg.blockedStaggerVanilla && StaggerOf(hitData) > 0.0f;
								hitData.totalDamage = keepStagger ? 0.001f : 0.0f;
								if (cfg.logDiagnostics && victim->IsPlayerRef()) {
									logger::info("Shield of Stamina: cost {:.1f}: {:.1f} here + {:.1f} the game's block cost{}", stamCost, charge,
										gameCost, keepStagger ? "; stagger kept (game rules)" : "");
								}
							} else {
								if (curStam > 0.0f) {
									avo->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, -curStam);
								}
								hitData.totalDamage = (stamCost - curStam) / std::max(0.1f, mult);
								if (cfg.sosGuardBreak) {
									t_ownGuardBreak = true;
									victim->NotifyAnimationGraph(victim->IsOnMount() ? "MountedStaggerStart" : "staggerStart");
									t_ownGuardBreak = false;
									if (victim->IsPlayerRef()) MountedBlock::Break();
								}
								if (cfg.logDiagnostics && victim->IsPlayerRef()) {
									logger::info("Blocked hit: stamina {:.0f} < cost {:.0f} -> {}", curStam, stamCost,
										cfg.sosGuardBreak ? "guard break (stagger)" : "damage through, no stagger (bSoSGuardBreak=0)");
								}
							}
						}
					}
				}
			}

			bool muted = false;
			if (cfg.enabled && cfg.noBlockGrunt && victim && victim->IsPlayerRef() && hitData.flags.any(RE::HitData::Flag::kBlocked) &&
				hitData.totalDamage <= 0.001f) {
				auto& flags = victim->GetActorRuntimeData().boolFlags;
				if (flags.all(RE::Actor::BOOL_FLAGS::kCanSpeak)) {
					flags.reset(RE::Actor::BOOL_FLAGS::kCanSpeak);
					muted = true;
				}
			}
			g_origMeleeHit(victim, hitData);
			if (muted) victim->GetActorRuntimeData().boolFlags.set(RE::Actor::BOOL_FLAGS::kCanSpeak);
			rumble.Restore();
		}

		bool HookedCannotRegenStamina(RE::ActorState* a_state, std::uint32_t stateMask)
		{
			if (g_origCannotRegenStamina(a_state, stateMask)) return true;
			const auto& cfg = GetConfig();
			if (cfg.enabled && cfg.shieldOfStamina && cfg.sosNoRegenOnBlock && !AttackCompat::BlockStaminaAside() && a_state && a_state->actorState2.wantBlocking) {
				return true;
			}
			return false;
		}

		void HookedMeleeCollision(RE::Actor* attacker, RE::Actor* victim, void* a3, bool a4)
		{
			const auto& cfg = GetConfig();
			if (cfg.enabled && attacker && attacker->IsPlayerRef()) {
				const auto at = g_playerAttackCancelMs.load(std::memory_order_relaxed);
				if (at != 0) {
					const auto since = NowMs() - at;
					auto* st = attacker->AsActorState();
					const bool bashing = st && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash;
					if (since >= 0 && since <= 250 && attacker->IsBlocking() && !bashing) {
						if (cfg.logDiagnostics) {
							logger::info("Attack cancel -> block: dropped stray melee hit {} ms after cancel", since);
						}
						return;
					}
				}
			}

			g_origMeleeCollision(attacker, victim, a3, a4);
		}
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> dealSite{ Offsets::ActorDealDamage };
		g_origMeleeHit = Offsets::InstallVerifiedCall("MeleeHit", dealSite.address() + REL::Relocate(0x3C0, 0x4A8, 0x3C0),
			Offsets::ProcessHit.address(), &HookedMeleeHit);

		REL::Relocation<std::uintptr_t> regenSite{ Offsets::StaminaRegen };
		g_origCannotRegenStamina = Offsets::InstallVerifiedCall("CannotRegenStamina", regenSite.address() + REL::Relocate(0x62, 0x6F, 0x62),
			Offsets::ActorStateHasFlags.address(), &HookedCannotRegenStamina);

		REL::Relocation<std::uintptr_t> meleeSite{ Offsets::MeleeCollision };
		g_origMeleeCollision = Offsets::InstallVerifiedCall("MeleeCollision", meleeSite.address() + REL::Relocate(0x38B, 0x45A, 0x38B),
			Offsets::DealDamageCallee.address(), &HookedMeleeCollision);

		REL::Relocation<std::uintptr_t> pcVtbl{ RE::VTABLE_PlayerCharacter[0] };
		g_origModAnimPC = reinterpret_cast<FnModifyAnimData>(pcVtbl.write_vfunc(0x79, &HookedModAnimPC));
		REL::Relocation<std::uintptr_t> chVtbl{ RE::VTABLE_Character[0] };
		g_origModAnimChar = reinterpret_cast<FnModifyAnimData>(chVtbl.write_vfunc(0x79, &HookedModAnimChar));
		logger::info("Block impact freeze: hooked ModifyAnimationUpdateData (PlayerCharacter, Character)");
	}

	void OnDataLoaded()
	{
		InstallCombatImpact();
		g_hasPrecision = GetModuleHandleW(L"Precision.dll") != nullptr;
		logger::info("Block impact: Precision.dll {}", g_hasPrecision.load() ? "found, its hit-stop is used instead of VPC's freeze" : "not found");
	}

	bool GetRecentBlockImpact(RE::FormID a_victim, BlockImpact& a_out)
	{
		if (!a_victim || g_lastImpact.victim.load() != a_victim) return false;
		if (NowTicks() - g_lastImpact.at.load() > ToTicks(0.4f)) return false;
		a_out.strength = g_lastImpact.strength.load();
		a_out.snap = g_lastImpact.snap.load();
		a_out.hold = g_lastImpact.hold.load();
		a_out.stagger = g_lastImpact.stagger.load();
		return true;
	}

	float GetAnimFreezeScale(RE::FormID a_actor)
	{
		return FreezeScaleOf(a_actor);
	}

	void NotifyPlayerAttackCancelled()
	{
		g_playerAttackCancelMs.store(NowMs(), std::memory_order_relaxed);
	}

	void ClearPlayerAttackCancel()
	{
		g_playerAttackCancelMs.store(0, std::memory_order_relaxed);
	}

	float SecondsSinceAttackCancel()
	{
		const auto at = g_playerAttackCancelMs.load(std::memory_order_relaxed);
		return at == 0 ? -1.0f : static_cast<float>(NowMs() - at) * 0.001f;
	}

	bool IsAttackCancelBraking()
	{
		const auto at = g_playerAttackCancelMs.load(std::memory_order_relaxed);
		if (at == 0) return false;
		const auto since = NowMs() - at;
		return since >= 0 && since <= 300;
	}

	bool GetPlayerPushback(const RE::bhkCharacterController& controller, float& addX, float& addY)
	{
		if (g_pushback.ctrl.load() != &controller) return false;
		const auto start = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_pushback.start.load()));
		const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
		const float dur = g_pushback.dur.load();
		if (t < 0.0f || t >= dur || dur <= 0.0f) return false;
		const float k = 1.0f - t / dur;
		const float v = g_pushback.v0.load() * k * k * RE::bhkWorld::GetWorldScale();
		addX = g_pushback.dirX.load() * v;
		addY = g_pushback.dirY.load() * v;
		return true;
	}

	bool ShouldDropPlayerBlockReaction(const char* a_event)
	{
		if (!a_event || t_ownGuardBreak) return false;

		const bool blockHit = _stricmp(a_event, "blockHitStart") == 0;
		const bool stagger = _stricmp(a_event, "staggerStart") == 0 || _stricmp(a_event, "MountedStaggerStart") == 0;
		if (!blockHit && !stagger) return false;
		const auto blockedAt = g_playerBlockedHitMs.load();
		if (!blockedAt) return false;
		const std::int64_t since = NowMs() - blockedAt;
		if (since < 0 || since > 300) return false;
		const auto& cfg = GetConfig();

		bool drop = false;
		const char* what = "played";
		if (cfg.enabled && blockHit && cfg.noBlockStun) {
			drop = true;
			what = "dropped (bNoBlockStun)";
		} else if (cfg.enabled && stagger && cfg.blockedStaggerTime == 0.0f) {
			drop = true;
			what = "dropped (fBlockedStaggerTime=0)";
		} else if (cfg.enabled && stagger && cfg.blockedStaggerTime > 0.0f) {
			g_staggerCutAtMs = NowMs() + static_cast<std::int64_t>(cfg.blockedStaggerTime * 1000.0f);
			what = "played, cut short (fBlockedStaggerTime)";
		}
		if (cfg.logDiagnostics && g_blockReactionLogged.fetch_add(1) < 200) {
			logger::info("Blocked hit: the game sent the player \"{}\" {} ms after the block -> {}", a_event, since, what);
		}
		return drop;
	}

	void Update(float dt)
	{
		const auto& cfg = GetConfig();

		auto* pc = RE::PlayerCharacter::GetSingleton();
		UpdateStamina(pc, cfg.enabled && cfg.noStaminaOutsideCombat);
		if (!pc) return;
		UpdateSprintFloor(*pc, dt);
		if (const auto cutAt = g_staggerCutAtMs.load(); cutAt != 0 && NowMs() >= cutAt) {
			g_staggerCutAtMs = 0;
			const char* end = pc->IsOnMount() ? "returnToDefault" : "staggerStop";
			const bool ok = pc->NotifyAnimationGraph(end);
			if (cfg.logDiagnostics) logger::info("Blocked hit: stagger ended early ({} {})", end, ok ? "accepted" : "not accepted");
		}

	}

	void ResetStamina()
	{
		g_riderStamina = {};
		g_horseStamina = {};
		g_sprintSpent = -1.0f;
	}

	void ResetState()
	{
		ResetStamina();
		g_playerAttackCancelMs.store(0, std::memory_order_relaxed);
		g_playerBlockedHitMs = 0;
		g_staggerCutAtMs = 0;
		g_lastImpact.victim = 0;
		g_lastImpact.at = 0;
		g_pushback.ctrl = nullptr;
		g_pushback.start = 0;
		std::lock_guard lk(g_freezeMutex);
		g_freezes = {};
		g_freezeAnyUntil = 0;
	}
}
