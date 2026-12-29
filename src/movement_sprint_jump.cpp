// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru
// Hold-to-sprint handler based on Classic Sprinting Redone, Copyright (c) Vermunds (MIT, see THIRD_PARTY_NOTICES.md)

#include "movement_sprint_jump.h"

#include "air_jump.h"
#include "beast_attack.h"
#include "beast_combat.h"
#include "beast_jump.h"
#include "config.h"
#include "dodge_sneak.h"
#include "dual_mounted.h"
#include "havok_pose_engine.h"
#include "keys.h"
#include "offsets.h"
#include "plain_jumps.h"
#include "tdm_builtin.h"
#include "water_swimming.h"

namespace VPC::Movement
{
	namespace
	{
		std::atomic<const RE::hkbClipGenerator*> g_sitClip{};
		bool g_sitJumpConsumed{};

		bool PlayingIdle(RE::PlayerCharacter* pc)
		{
			bool playing = false;
			return g_sitClip.load(std::memory_order_relaxed) ||
				(pc->GetGraphVariableBool("bIdlePlaying", playing) && playing);
		}

		std::chrono::steady_clock::time_point g_walkLeftAt{};
		std::optional<RE::WEAPON_STATE> g_previousWeaponState;
		bool SprintControlsFree(RE::PlayerCharacter* pc)
		{
			if (std::chrono::steady_clock::now() - g_walkLeftAt < std::chrono::milliseconds(180)) return false;
			auto* cm = RE::ControlMap::GetSingleton();
			return cm && cm->IsMovementControlsEnabled() && !TDMBuiltin::IsPlayerAIControlled(pc);
		}

		bool PlainLandingState(RE::PlayerCharacter* pc, bool a_stuckNet = false)
		{
			auto* st = pc ? pc->AsActorState() : nullptr;
			if (!st || pc->IsDead() || pc->IsInKillMove() || pc->IsOnMount() || st->IsSwimming() || st->IsFlying()) return false;
			if (st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal || st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal ||
				st->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive) {
				return false;
			}
			for (const char* v : { "bAnimationDriven", "IsStaggering", "IsRecoiling", "SkyParkourOngoing" }) {
				bool b = false;
				if (pc->GetGraphVariableBool(v, b) && b) return false;
			}
			if (Dodge::IsDodging(pc) || PlayingIdle(pc)) return false;
			if (!a_stuckNet) {
				if (BeastCombat::IsBeast(pc)) return false;
				if (st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone || st->IsSneaking() || pc->IsBlocking()) return false;
				for (auto src : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand }) {
					if (auto* mc = pc->GetMagicCaster(src); mc && mc->state != RE::MagicCaster::State::kNone) return false;
				}
			}
			return true;
		}

		using FnProcessButton = void (*)(RE::PlayerInputHandler*, RE::ButtonEvent*, RE::PlayerControlsData*);
		FnProcessButton g_origJumpProcessButton{ nullptr };
		FnProcessButton g_origSprintProcessButton{ nullptr };

		bool g_wasInAir{ false };
		bool g_sprintHeld{ false };
		std::atomic<std::int64_t> g_sprintSeenAt{ 0 };
		bool g_sprintBlocked{ false };
		float g_appliedAttackSlowdown{ 0.0f };
		float g_attackSlowdownHoldTimer{ 0.0f };
		using PlayerCheck = bool (*)(RE::PlayerCharacter*);
		using StateCheck = bool (*)(RE::ActorState*, std::uint32_t);
		PlayerCheck g_playerCheck{};
		StateCheck g_stateCheck{};
		thread_local bool g_dispatchingSprintJump{};
		thread_local bool g_sprintCheckVisited{};
		bool g_externalJump{};

		std::uint8_t* g_chainSkipChecks{};

		float g_jumpBufferLeft{ 0.0f };
		std::chrono::steady_clock::time_point g_holdJumpAt{};
		int g_holdJumpVerify{ 0 };
		float g_jumpBufferAge{ 0.0f };
		int g_jumpBufferTries{ 0 };
		RE::PlayerInputHandler* g_jumpBufferHandler{ nullptr };
		RE::INPUT_DEVICE g_jumpBufferDevice{};
		std::uint32_t g_jumpBufferCode{ 0 };

		struct DodgeJump
		{
			RE::PlayerInputHandler* handler{ nullptr };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			bool queued{ false }, ending{ false };
			float age{ 0.0f };
			float dirX{ 0.0f }, dirY{ 0.0f };
		};
		DodgeJump g_dodgeJump;

		bool g_airSwing{ false };
		float g_airSwingGround{ 0.0f };
		struct LandJump
		{
			RE::PlayerInputHandler* handler{ nullptr };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			std::chrono::steady_clock::time_point airPress{};
			float verify{ 0.0f };
			bool retried{ false };
			RE::FormID heldWeapon{ 0 };
		};
		LandJump g_landJump;
		void ClearQueuedJumps()
		{
			g_jumpBufferLeft = 0.0f;
			g_holdJumpVerify = 0;
			g_landJump = {};
			g_dodgeJump = {};
			g_airSwing = false;
		}

		bool LeaveGroundSit(RE::PlayerCharacter* pc, RE::ActorState* state)
		{
			if (!state || pc->IsOnMount() || pc->GetOccupiedFurniture() ||
				(state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal && state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kIsSitting) ||
				state->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive || state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal ||
				state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone || pc->IsInKillMove() || TDMBuiltin::IsPlayerAIControlled(pc)) return false;
			auto* map = RE::ControlMap::GetSingleton();
			if (!map || !map->AreControlsEnabled(RE::UserEvents::USER_EVENT_FLAG::kJumping)) return false;
			if (!g_sitClip.load(std::memory_order_relaxed)) {
				auto* proc = pc->GetActorRuntimeData().currentProcess;
				auto* idle = proc && proc->high ? proc->high->currentProcessIdle : nullptr;
				if (!idle || !(idle->animEventName == "IdleSit_CrossLegged" || idle->animEventName == "IdleSitCrossLeggedEnter" ||
					idle->animEventName == "IdleSitCrossLeggedEnterInstant")) return false;
			}

			const bool stopped = pc->NotifyAnimationGraph("IdleChairExitStart") || pc->NotifyAnimationGraph("IdleForceDefaultState");
			if (GetConfig().logDiagnostics) logger::info("Jump while sitting cross-legged: idle exit accepted={}", stopped);
			return stopped;
		}
		bool AirSwingOnGround(const RE::ActorState* a_state)
		{
			return g_airSwing && a_state && a_state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone;
		}
		float g_dodgeJumpCarry{ 0.0f };
		std::chrono::steady_clock::time_point g_dodgeJumpAt{};

		float g_groundedTime{ 0.0f };
		bool g_landNudged{ false };
		bool g_sawAirInJump{ false };
		bool g_attackOnLanding{ false };
		bool g_moveOnLanding{ false };

		std::chrono::steady_clock::time_point g_jumpAskedAt{};
		std::chrono::steady_clock::time_point g_lastAirAt{};

		bool JumpJustAsked()
		{
			return std::chrono::steady_clock::now() - g_jumpAskedAt < std::chrono::milliseconds(250) && !(g_lastAirAt > g_jumpAskedAt && g_groundedTime > 0.06f);
		}

		std::atomic_bool g_sprintJumpActive{ false };
		std::atomic<float> g_sprintJumpAge{ 0.0f };
		bool g_sprintJumpSawAir{ false };
		bool g_prevJumpState{ false };

		std::mutex g_carryMutex;
		const RE::hkpCharacterContext* g_carryCtx{ nullptr };
		float g_carryTarget{ 0.0f };
		float g_lastSprintSpeed{ 0.0f };
		float g_sinceSprint{ 99.0f };
		bool g_lastSprintWasHold{ false };

		void SetSprintFlag(RE::PlayerCharacter* pc, bool on) { pc->GetPlayerFlags().isSprinting = on; }
		bool GetSprintFlag(RE::PlayerCharacter* pc) { return pc->GetPlayerFlags().isSprinting; }

		bool IsInJumpState(RE::PlayerCharacter* pc)
		{
			bool inJump = false;
			return pc && pc->GetGraphVariableBool("bInJumpState", inJump) && inJump;
		}

		bool CanStartJumpNow(RE::PlayerCharacter* pc)
		{
			auto* state = pc ? pc->AsActorState() : nullptr;
			auto* map = RE::ControlMap::GetSingleton();
			return state && !state->IsSwimming() && !pc->IsOnMount() && !Offsets::InMidair(pc) && !pc->IsDead() &&
				!pc->IsInKillMove() && state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
				state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && !PlayingIdle(pc) && !TDMBuiltin::IsPlayerAIControlled(pc) &&
				(!map || map->AreControlsEnabled(RE::UserEvents::USER_EVENT_FLAG::kJumping));
		}

		void SetCarry(const RE::hkpCharacterContext* ctx, float target)
		{
			std::lock_guard lk(g_carryMutex);
			g_carryCtx = ctx;
			g_carryTarget = target;
		}

		std::uintptr_t g_jumpHandler{};
		std::size_t FindJumpChecks(std::uintptr_t handler) noexcept
		{
			__try {
				auto* code = reinterpret_cast<const std::uint8_t*>(handler);
				for (std::size_t i = 0x80; i < 0x160; ++i) {
					if (!Offsets::CallTarget(handler + i) || !Offsets::CallTarget(handler + i + 0x1C)) continue;
					if (code[i+5] != 0x84 || code[i+6] != 0xC0 || code[i+7] != 0x75 ||
						code[i+33] != 0x84 || code[i+34] != 0xC0 || code[i+35] != 0x75) continue;
					if (int(std::int8_t(code[i+8])) == 28 + int(std::int8_t(code[i+36]))) return i;
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {}
			return 0;
		}

		bool CheckPlayer(RE::PlayerCharacter* player)
		{
			if (!g_dispatchingSprintJump) return g_playerCheck(player);
			g_sprintCheckVisited = true;
			return false;
		}

		bool CheckState(RE::ActorState* state, std::uint32_t flags)
		{
			return !g_dispatchingSprintJump && g_stateCheck(state, flags);
		}

		void InstallSprintChecks(bool lastTry = false)
		{
			if (g_stateCheck || g_chainSkipChecks) return;
			g_externalJump = GetModuleHandleW(L"BetterJumpingSE.dll") != nullptr;
			if (!g_jumpHandler || !Offsets::IsInsideGameImage(g_jumpHandler)) return;
			const auto* code = reinterpret_cast<const std::uint8_t*>(g_jumpHandler);
			const auto checks = FindJumpChecks(g_jumpHandler);
			if (!checks || (g_externalJump && checks != 0xE1)) {
				logger::info("Sprint jump uses the native Jump action (predicate layout differs)");
				return;
			}
			auto& trampoline = SKSE::GetTrampoline();
			if (g_externalJump) {
				const auto site = g_jumpHandler + 0xDA;
				if (code[0xDA] != 0xFF || code[0xDB] != 0x25) {
					if (!lastTry) return;
					logger::info("Hold jump: Better Jumping chain NOT installed (bytes {:02X} {:02X} at JumpHandler+DA); the hold jump uses the handler's own checks",
						code[0xDA], code[0xDB]);
					return;
				}
				std::int32_t disp = 0;
				std::memcpy(&disp, code + 0xDC, sizeof(disp));
				const auto slot = site + 6 + disp;
				const auto previous = *reinterpret_cast<const std::uint64_t*>(slot);
				const std::uint64_t cont = g_jumpHandler + 0x106;
				auto* stub = static_cast<std::uint8_t*>(trampoline.allocate(48));
				const std::uint8_t head[] = {
					0x80, 0x3D, 0x21, 0x00, 0x00, 0x00, 0x00,
					0x75, 0x0E,
					0xFF, 0x25, 0x00, 0x00, 0x00, 0x00
				};
				const std::uint8_t skip[] = {
					0x33, 0xC0,
					0xFF, 0x25, 0x00, 0x00, 0x00, 0x00
				};
				std::memcpy(stub, head, sizeof(head));
				std::memcpy(stub + 0x0F, &previous, 8);
				std::memcpy(stub + 0x17, skip, sizeof(skip));
				std::memcpy(stub + 0x1F, &cont, 8);
				stub[0x27] = 0x90;
				stub[0x28] = 0;
				g_chainSkipChecks = stub + 0x28;
				REL::safe_write(slot, reinterpret_cast<std::uint64_t>(stub));
				logger::info("Hold jump: chained onto Better Jumping SE at JumpHandler+DA (previous target {:X})", previous);
				return;
			}
			g_playerCheck = reinterpret_cast<PlayerCheck>(trampoline.write_call<5>(g_jumpHandler + checks, &CheckPlayer));
			g_stateCheck = reinterpret_cast<StateCheck>(trampoline.write_call<5>(g_jumpHandler + checks + 0x1C, &CheckState));
			logger::info("Installed native sprint-jump predicates");
		}

		struct UphillEntry
		{
			float lastX{ 0.0f };
			float lastY{ 0.0f };
			float lastZ{ 0.0f };
			float appliedPenalty{ 0.0f };
			bool hasPos{ false };
		};
		UphillEntry g_uphillState;

		std::atomic<const RE::hkpCharacterContext*> g_groundCtx{ nullptr };
		std::atomic<float> g_groundScale{ 1.0f };

		void ApplyPlayerAttackMoveSlowdown(RE::PlayerCharacter* pc, float dt)
		{
			if (!pc) return;
			const auto& cfg = GetConfig();
			auto* cam = RE::PlayerCamera::GetSingleton();
			auto* st = pc->AsActorState();
			const bool inThirdPerson = cam && !cam->IsInFirstPerson();

			const auto attack = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
			const bool bow = attack >= RE::ATTACK_STATE_ENUM::kBowDraw && attack <= RE::ATTACK_STATE_ENUM::kBowFollowThrough;
			const bool meleeSwinging = attack != RE::ATTACK_STATE_ENUM::kNone && !bow && !DualMounted::IsHoldingAttack();
			const bool eligible = cfg.enabled && cfg.attackMoveSlowdown && inThirdPerson &&
				!pc->IsOnMount() && !Offsets::InMidair(pc) && (!st || !st->IsSwimming()) && !Dodge::IsDodging(pc);

			if (eligible && meleeSwinging) {
				g_attackSlowdownHoldTimer = 0.085f;
			} else {
				g_attackSlowdownHoldTimer = std::max(0.0f, g_attackSlowdownHoldTimer - std::clamp(dt, 0.0f, 0.1f));
			}
			g_appliedAttackSlowdown = (eligible && (meleeSwinging || g_attackSlowdownHoldTimer > 0.0f))
				? std::clamp(cfg.attackMoveSpeedReduction, 0.0f, 90.0f)
				: 0.0f;
		}

		void PublishGroundScale(RE::PlayerCharacter* pc)
		{
			float scale = 1.0f - g_appliedAttackSlowdown / 100.0f;
			scale *= 1.0f - std::clamp(g_uphillState.appliedPenalty, 0.0f, 0.75f);
			auto* ctrl = pc->GetCharController();
			g_groundScale.store(std::clamp(scale, 0.1f, 1.0f));
			g_groundCtx.store(ctrl ? &ctrl->context : nullptr);
		}

		void ClearPlayerAttackMoveSlowdown()
		{
			g_appliedAttackSlowdown = 0.0f;
			g_attackSlowdownHoldTimer = 0.0f;
			g_groundScale.store(1.0f);
		}

		void HookedJumpProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			const auto& cfg = GetConfig();
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc || !ev) {
				g_origJumpProcessButton(self, ev, data);
				return;
			}

			auto* state = pc->AsActorState();
			if (ev->IsDown()) {
				g_sitJumpConsumed = false;
				const bool seated = state && state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kIsSitting;
				if ((cfg.enabled || cfg.injectBehaviors) && (seated || PlayingIdle(pc))) {
					if (cfg.logDiagnostics && seated) logger::info("Jump during sit: ground clip {}, furniture {}, mounted {}, controlled {}",
						g_sitClip.load(std::memory_order_relaxed) != nullptr, static_cast<bool>(pc->GetOccupiedFurniture()), pc->IsOnMount(), TDMBuiltin::IsPlayerAIControlled(pc));
					ClearQueuedJumps();
					g_sitJumpConsumed = LeaveGroundSit(pc, state);
					if (!g_sitJumpConsumed) g_origJumpProcessButton(self, ev, data);
					return;
				}
			} else if (g_sitJumpConsumed) {
				if (Keys::LetGo(*ev)) g_sitJumpConsumed = false;
				return;
			}
			if (!cfg.enabled || !state || state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal ||
				(ev->IsDown() && TDMBuiltin::IsPlayerAIControlled(pc))) {
				g_origJumpProcessButton(self, ev, data);
				return;
			}
			if (!cfg.jumpOverhaulEnabled) {
				const bool taken = ev->IsDown() && state && (Water::TryStartSurfaceHop(pc) || (state->IsSwimming() && Water::TryJumpOut(pc)) ||
					BeastJump::OnPress(pc, self, ev, data, false) == BeastJump::Answer::kTaken);
				if (!taken) g_origJumpProcessButton(self, ev, data);
				return;
			}
			auto* ctrl = pc->GetCharController();
			if (ev->IsDown() && Dodge::IsDodging(pc) && !Offsets::InMidair(pc) && !(state && state->IsSwimming())) {
				g_dodgeJump = DodgeJump{ self, ev->GetDevice(), ev->GetIDCode(), true };
				g_jumpBufferLeft = 0.0f;
				return;
			}

			if (ev->IsDown() && (Water::TryStartSurfaceHop(pc) || (state && state->IsSwimming() && Water::TryJumpOut(pc)))) {
				return;
			}

			if (ev->IsDown() && GetExternalMods().hasSvimex) {
				float subNow = 0.0f;
				if (auto* cell = pc->GetParentCell()) {
					using FnGetSub = float (*)(RE::Actor*, float, RE::TESObjectCELL*);
					static REL::Relocation<FnGetSub> getSub{ Offsets::GetSubmergeLevel };
					subNow = getSub(pc, pc->GetPosition().z, cell);
				}

				const bool supported = ctrl && (ctrl->flags.any(RE::CHARACTER_FLAGS::kSupport) ||
					ctrl->surfaceInfo.supportedState != RE::hkpSurfaceInfo::SupportedState::kUnsupported);
				if (subNow > 0.30f && subNow < 0.85f && !supported) {
					if (cfg.logDiagnostics) logger::info("Jump in water swallowed (submerge {:.2f}, no ground support)", subNow);
					return;
				}
			}
			if (state && state->IsSwimming() && !GetExternalMods().hasSvimex) {
				float subLvl = 1.0f;
				if (auto* cell = pc->GetParentCell()) {
					using FnGetSub = float (*)(RE::Actor*, float, RE::TESObjectCELL*);
					static REL::Relocation<FnGetSub> getSub{ Offsets::GetSubmergeLevel };
					subLvl = getSub(pc, pc->GetPosition().z, cell);
				}
				const bool hasSupport = ctrl && (ctrl->flags.any(RE::CHARACTER_FLAGS::kSupport) ||
					ctrl->surfaceInfo.supportedState != RE::hkpSurfaceInfo::SupportedState::kUnsupported);
				if (!(ev->IsDown() && subLvl < 0.75f && hasSupport)) {
					return;
				}
			}

			const auto beast = ev->IsDown() && state ? BeastJump::OnPress(pc, self, ev, data, cfg.allowSprintJump && !g_externalJump && g_stateCheck && state->IsSprinting()) :
			                                           BeastJump::Answer::kGame;
			if (beast == BeastJump::Answer::kTaken) return;
			const BeastJump::Open beastOpen(pc, beast == BeastJump::Answer::kSprint);
			if (ev->IsDown() && state && !state->IsSwimming() && !pc->IsOnMount() && !Offsets::InMidair(pc) && !pc->IsDead() &&
				!pc->IsInKillMove() && state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
				state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal) {
				const bool holdJump = beast != BeastJump::Answer::kSprint && (DualMounted::IsHoldingAttack() || AirSwingOnGround(state)) && !Dodge::IsDodging(pc);
				if (cfg.allowSprintJump && !g_externalJump && state->IsSprinting() && !holdJump) {
					float preVx = 0.0f, preVy = 0.0f;
					if (ctrl) {
						RE::hkVector4 preVel{};
						ctrl->GetLinearVelocityImpl(preVel);
						preVx = preVel.quad.m128_f32[0];
						preVy = preVel.quad.m128_f32[1];
					}
					RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionSprintStop);
					PoseEngine::RequestGraphCrossFade(pc->GetFormID(), 0.16f);

					auto restoreMomentum = [&]() {
						if (!ctrl) return;
						RE::hkVector4 postVel{};
						ctrl->GetLinearVelocityImpl(postVel);
						if (std::hypot(preVx, preVy) > std::hypot(postVel.quad.m128_f32[0], postVel.quad.m128_f32[1])) {
							postVel.quad.m128_f32[0] = preVx;
							postVel.quad.m128_f32[1] = preVy;
							ctrl->SetLinearVelocityImpl(postVel);
						}
					};

					if (g_stateCheck) {
						g_sprintCheckVisited = false;
						g_dispatchingSprintJump = true;
						g_origJumpProcessButton(self, ev, data);
						g_dispatchingSprintJump = false;
						g_jumpAskedAt = std::chrono::steady_clock::now();
						restoreMomentum();
						if (cfg.logDiagnostics) logger::info("Sprint jump dispatched: reached sprint checks={}", g_sprintCheckVisited);
						return;
					}
					const bool accepted = RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionJump);
					restoreMomentum();
					if (accepted) g_jumpAskedAt = std::chrono::steady_clock::now();
					if (cfg.logDiagnostics) logger::info("Sprint jump action accepted={}", accepted);
					if (accepted) return;
				}
				g_jumpAskedAt = std::chrono::steady_clock::now();
				if (holdJump) {
					PoseEngine::RequestGraphCrossFade(pc->GetFormID(), 0.14f);
					if (state->IsSprinting()) RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionSprintStop);
					if (cfg.classicSprinting && GetSprintFlag(pc)) SetSprintFlag(pc, false);
					pc->SetGraphVariableBool("bAnimationDriven", false);

					const bool heavy = DualMounted::BeginHeavyJump(pc);
					const bool grant = heavy && ctrl && ctrl->context.currentState == RE::hkpCharacterStateType::kOnGround &&
						ctrl->surfaceInfo.supportedState == RE::hkpSurfaceInfo::SupportedState::kSupported &&
						ctrl->flags.none(RE::CHARACTER_FLAGS::kCanJump);
					if (grant) ctrl->flags.set(RE::CHARACTER_FLAGS::kCanJump);
					const char* path = "handler, its own checks";
					if (g_stateCheck) {
						g_dispatchingSprintJump = true;
						g_origJumpProcessButton(self, ev, data);
						g_dispatchingSprintJump = false;
						path = "handler, checks skipped";
					} else if (g_chainSkipChecks) {
						*g_chainSkipChecks = 1;
						g_origJumpProcessButton(self, ev, data);
						*g_chainSkipChecks = 0;
						path = "handler, checks skipped through the Better Jumping chain";
					} else {
						g_origJumpProcessButton(self, ev, data);
					}
					if (grant) ctrl->flags.reset(RE::CHARACTER_FLAGS::kCanJump);
					const auto* held = heavy ? pc->GetEquippedObject(false) : nullptr;
					g_landJump.heldWeapon = held && !g_landJump.retried ? held->GetFormID() : 0;
					g_landJump.verify = g_landJump.retried ? 0.0f : heavy ? 0.18f : !DualMounted::IsHoldingAttack() ? 0.10f : 0.0f;
					g_landJump.handler = self;
					g_landJump.device = ev->GetDevice();
					g_landJump.code = ev->GetIDCode();
					g_holdJumpVerify = 10;
					g_holdJumpAt = std::chrono::steady_clock::now();
					if (cfg.logDiagnostics) {
						logger::info("{}: asked (gait {}, {}; jump state {}, controller state {}, flags {:X})", DualMounted::IsHoldingAttack() ? "Hold jump" : "Jump after an air attack", DualMounted::HoldGait(), path,
							IsInJumpState(pc), ctrl ? static_cast<int>(ctrl->context.currentState) : -1, ctrl ? ctrl->flags.underlying() : 0u);
					}
					return;
				}
			}

			if (ev->IsDown() && Offsets::InMidair(pc) && !AirJump::Left(pc) && cfg.jumpInputBuffer > 0.0f && g_airSwing) {
				g_landJump = LandJump{ self, ev->GetDevice(), ev->GetIDCode(), std::chrono::steady_clock::now() };
			}

			if (ev->IsDown() && AirJump::Press(pc)) {
				g_jumpAskedAt = std::chrono::steady_clock::now();
				if (IsInJumpState(pc)) {
					g_sprintJumpActive = true;
					g_sprintJumpAge = 0.0f;
					g_sprintJumpSawAir = true;
				}
				return;
			}

			if (ev->IsDown() && cfg.jumpInputBuffer > 0.0f && CanStartJumpNow(pc) && !IsInJumpState(pc)) {
				g_jumpBufferLeft = cfg.jumpInputBuffer;
				g_jumpBufferAge = 0.0f;
				g_jumpBufferTries = 0;
				g_jumpBufferHandler = self;
				g_jumpBufferDevice = ev->GetDevice();
				g_jumpBufferCode = ev->GetIDCode();
			}
			if (ev->IsDown() && Offsets::InMidair(pc)) AirJump::Passed();
			g_origJumpProcessButton(self, ev, data);
		}

		void LeaveWalk(RE::PlayerCharacter* pc)
		{
			auto* controls = RE::PlayerControls::GetSingleton();
			if (!controls || controls->data.running) return;
			if (const auto* run = reinterpret_cast<const RE::HeldStateHandler*>(controls->runHandler); run && run->heldStateActive) return;
			if (std::hypot(controls->data.moveInputVec.x, controls->data.moveInputVec.y) < 0.01f || !SprintControlsFree(pc)) return;
			controls->data.running = true;
			if (!Offsets::InMidair(pc)) g_walkLeftAt = std::chrono::steady_clock::now();
			if (GetConfig().logDiagnostics) logger::info("Sprint pressed while walking: running again");
		}

		struct SprintTap
		{
			bool waits{ false };
			bool sending{ false };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			std::chrono::steady_clock::time_point at{}, seen{};
		};
		SprintTap g_sprintTap;
		void HookedSprintProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data);

		bool WaitsForTap(RE::PlayerCharacter* pc, RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			auto& t = g_sprintTap;
			if (t.sending) return false;
			if (ev->IsDown()) {
				t.waits = Dodge::SprintTapDodges(pc);
				t.device = ev->GetDevice();
				t.code = ev->GetIDCode();
				t.at = std::chrono::steady_clock::now();
			}
			if (!t.waits || ev->GetDevice() != t.device || ev->GetIDCode() != t.code) return false;
			t.seen = std::chrono::steady_clock::now();
			if (Keys::LetGo(*ev)) {
				t.waits = false;
				Dodge::SprintTapped(t.device, t.code);
				return true;
			}
			if (t.seen - t.at < std::chrono::duration<float>(GetConfig().sprintTapTime) && Dodge::SprintTapDodges(pc)) return true;
			t.waits = false;

			if (auto* down = RE::ButtonEvent::Create(t.device, ev->QUserEvent(), t.code, 1.0f, 0.0f)) {
				t.sending = true;
				HookedSprintProcessButton(self, down, data);
				t.sending = false;
				down->AsIDEvent()->userEvent = RE::BSFixedString{};
				RE::free(down);
			}
			return false;
		}

		void HookedSprintProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			const auto& cfg = GetConfig();
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!cfg.enabled || !pc || !ev) {
				g_origSprintProcessButton(self, ev, data);
				return;
			}
			if (cfg.dodgeOnSprint && WaitsForTap(pc, self, ev, data)) return;
			if (ev->IsPressed()) g_sprintSeenAt.store(std::chrono::steady_clock::now().time_since_epoch().count());

			if (cfg.sprintEndsWalk && ev->IsPressed()) LeaveWalk(pc);

			if (cfg.exitSneakOnSprint && ev->IsDown() && pc->AsActorState() && pc->AsActorState()->IsSneaking()) {
				Dodge::ExitPlayerSneakCleanly(ev, data);
			}

			if (ev->IsDown()) g_sprintBlocked = false;
			if (g_sprintBlocked) {
				g_sprintHeld = ev->IsPressed();
				if (!ev->IsPressed()) g_sprintBlocked = false;
				if (GetSprintFlag(pc)) SetSprintFlag(pc, false);
				return;
			}
			if (BeastAttack::HoldsSprint(pc)) {
				g_sprintHeld = ev->IsPressed();
				if (GetSprintFlag(pc)) SetSprintFlag(pc, false);
				return;
			}

			if (DualMounted::BowAimSprintable(pc) || DualMounted::BlockSprintable(pc)) {
				g_sprintHeld = ev->IsPressed();
				if (GetSprintFlag(pc)) SetSprintFlag(pc, false);
				return;
			}
			if (!cfg.classicSprinting) {
				g_sprintHeld = ev->IsPressed();
				if (Offsets::InMidair(pc) && ev->IsPressed()) return;
				g_origSprintProcessButton(self, ev, data);
				return;
			}

			g_sprintHeld = ev->IsPressed();
			if (!ev->IsPressed()) {
				SetSprintFlag(pc, false);
				return;
			}
			if (Offsets::InMidair(pc)) return;

			if (IsInJumpState(pc) || std::chrono::steady_clock::now() - g_holdJumpAt < std::chrono::milliseconds(400)) return;
			if (cfg.holdRunSprint && DualMounted::IsHoldingAttack()) {
				if (GetSprintFlag(pc)) SetSprintFlag(pc, false);
				return;
			}
			auto* avo = pc->AsActorValueOwner();
			const float stamina = avo ? avo->GetActorValue(RE::ActorValue::kStamina) : 1.0f;
			if (stamina > 0.0f) {
				if (!GetSprintFlag(pc) && SprintControlsFree(pc)) SetSprintFlag(pc, true);
			} else if (ev->IsDown()) {
				Offsets::FlashHUDMeter(RE::ActorValue::kStamina);
			}
		}

		void UpdateActorUphill(RE::Actor* actor, float dt)
		{
			const auto& cfg = GetConfig();
			if (!actor || actor->IsDead() || Offsets::InMidair(actor) || (actor->AsActorState() && actor->AsActorState()->IsSwimming())) {
				g_uphillState = {};
				return;
			}

			auto& st = g_uphillState;
			const auto pos = actor->GetPosition();
			if (!st.hasPos) {
				st.lastX = pos.x; st.lastY = pos.y; st.lastZ = pos.z; st.hasPos = true;
				return;
			}

			const float dx = pos.x - st.lastX;
			const float dy = pos.y - st.lastY;
			const float dz = pos.z - st.lastZ;
			const float horiz = std::sqrt(dx * dx + dy * dy);
			if (horiz > 2.0f) {
				st.lastX = pos.x; st.lastY = pos.y; st.lastZ = pos.z;
				const float slope = dz / horiz;
				const bool uphill = (slope > 0.22f && dz > 0.0f && dt > 0.0f);
				float want = 0.0f;
				if (uphill) {
					want = actor->IsInCombat() ? cfg.uphillSlowdownCombat : cfg.uphillSlowdownOOC;
				}
				st.appliedPenalty = want;
			} else if (!IsActorMoving(actor->AsActorState())) {
				st.appliedPenalty = 0.0f;
			}
		}
	}

	void NoteSitClip(const RE::hkbClipGenerator* clip, std::string_view path)
	{
		if (path.ends_with("idlesit_crosslegged.hkx") || path.ends_with("idlesit_crosslegged_enter.hkx")) {
			g_sitClip.store(clip, std::memory_order_relaxed);
		} else {
			ForgetSitClip(clip);
		}
	}

	void ForgetSitClip(const RE::hkbClipGenerator* clip)
	{
		if (g_sitClip.load(std::memory_order_relaxed) == clip) {
			g_sitClip.compare_exchange_strong(clip, nullptr, std::memory_order_relaxed);
		}
	}

	void DispatchJump(RE::PlayerCharacter* pc, RE::PlayerInputHandler* handler, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
	{
		g_jumpAskedAt = g_holdJumpAt = std::chrono::steady_clock::now();
		g_jumpBufferLeft = 0.0f;
		if (auto* st = pc->AsActorState(); st && st->IsSprinting()) RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionSprintStop);
		if (GetConfig().classicSprinting && GetSprintFlag(pc)) SetSprintFlag(pc, false);
		g_dispatchingSprintJump = g_stateCheck != nullptr;
		if (g_chainSkipChecks) *g_chainSkipChecks = 1;
		g_origJumpProcessButton(handler, ev, data);
		if (g_chainSkipChecks) *g_chainSkipChecks = 0;
		g_dispatchingSprintJump = false;
	}

	void PressJump(RE::PlayerInputHandler* handler, RE::INPUT_DEVICE device, std::uint32_t code)
	{
		auto* us = RE::UserEvents::GetSingleton();
		auto* controls = RE::PlayerControls::GetSingleton();
		auto* ev = us && controls && handler ? RE::ButtonEvent::Create(device, us->jump, code, 1.0f, 0.0f) : nullptr;
		if (!ev) return;
		HookedJumpProcessButton(handler, ev, &controls->data);
		ev->AsIDEvent()->userEvent = RE::BSFixedString{};
		RE::free(ev);
	}

	void InstallShoutHook();

	void Install()
	{
		REL::Relocation<std::uintptr_t> jumpVtbl{ RE::VTABLE_JumpHandler[0] };
		g_jumpHandler = reinterpret_cast<const std::uintptr_t*>(jumpVtbl.address())[InputSlot(0x04)];
		InstallSprintChecks();
		g_origJumpProcessButton = reinterpret_cast<FnProcessButton>(jumpVtbl.write_vfunc(InputSlot(0x04), &HookedJumpProcessButton));

		REL::Relocation<std::uintptr_t> sprintVtbl{ RE::VTABLE_SprintHandler[0] };
		g_origSprintProcessButton = reinterpret_cast<FnProcessButton>(sprintVtbl.write_vfunc(InputSlot(0x04), &HookedSprintProcessButton));

		InstallShoutHook();
		logger::info("Installed JumpHandler + SprintHandler hooks (Better Jumping / Classic Sprinting / Exit Sneak On Sprint)");
	}

	namespace
	{
		RE::TESConditionItem* g_softEndNotPlayer{ nullptr };

		RE::TESConditionItem* g_landForPlayer[2]{};
	}

	void AddPlayerLanding(RE::TESObjectREFR* a_player)
	{
		constexpr RE::FormID kIdles[2]{ 0x000A7912u, 0x000A8524u };
		for (int i = 0; i < 2; ++i) {
			if (g_landForPlayer[i]) continue;
			auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(kIdles[i]);
			auto* first = idle ? idle->conditions.head : nullptr;
			if (!first || first->data.functionData.function != RE::FUNCTION_DATA::FunctionID::kGetGraphVariableFloat) {
				logger::warn("Landing: idle {:06X} is changed by a mod or missing; its landings stay the game's", kIdles[i]);
				continue;
			}
			auto* item = new RE::TESConditionItem();
			item->data.functionData.function = RE::FUNCTION_DATA::FunctionID::kGetIsReference;
			item->data.functionData.params[0] = a_player;
			item->data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kEqualTo;
			item->data.flags.isOR = true;
			item->data.comparisonValue.f = 2.0f;
			item->next = first;
			idle->conditions.head = item;
			g_landForPlayer[i] = item;
		}
	}

	void SetPlayerLanding(bool a_real)
	{
		for (auto* item : g_landForPlayer) {
			if (item) item->data.comparisonValue.f = a_real ? 1.0f : 2.0f;
		}
	}

	void SyncSoftEndForPlayer()
	{
		const auto& cfg = GetConfig();
		const bool active = cfg.enabled && cfg.jumpOverhaulEnabled && cfg.landingFix && PlainJumps::Animations() && PoseEngine::LandClipTrackingActive();
		if (!g_softEndNotPlayer) {
			if (!active) return;
			auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(0x000A87BDu);
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!idle || !player) {
				logger::warn("Landing: JumpSoftEnd (0A87BD) or the player not found; uphill landings keep the soft end");
				return;
			}
			auto* item = new RE::TESConditionItem();
			item->data.functionData.function = RE::FUNCTION_DATA::FunctionID::kGetIsReference;
			item->data.functionData.params[0] = static_cast<RE::TESObjectREFR*>(player);
			item->next = idle->conditions.head;
			idle->conditions.head = item;
			g_softEndNotPlayer = item;
			AddPlayerLanding(player);
		}

		g_softEndNotPlayer->data.flags.opCode = active ? RE::CONDITION_ITEM_DATA::OpCode::kEqualTo : RE::CONDITION_ITEM_DATA::OpCode::kLessThanOrEqualTo;
		g_softEndNotPlayer->data.comparisonValue.f = active ? 0.0f : 1.0f;
		logger::info("Landing: JumpSoftEnd {} for the player", active ? "off (the landing net plays the landing)" : "as in the game");
	}

	void OnDataLoaded()
	{
		if (g_externalJump) InstallSprintChecks(true);
		SyncSoftEndForPlayer();
	}

	namespace
	{
		using FnShoutButton = void (*)(RE::PlayerInputHandler*, RE::ButtonEvent*, RE::PlayerControlsData*);
		FnShoutButton g_origShoutProcessButton{};
		struct AirShout
		{
			RE::PlayerInputHandler* handler{ nullptr };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			bool pending{ false }, up{ false }, sent{ false };
			float age{ 0.0f }, held{ 0.0f };
		};
		AirShout g_airShout;
		float g_airShoutLayer{ 0.0f };
		std::atomic<std::int64_t> g_voiceBusyAt{ 0 };

		constexpr const char* kJumpUpper = "fJumpUpperBodyBlend";

		void HookedShoutProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (ev && pc && GetConfig().enabled) {
				if (g_airShout.pending) {
					if (Keys::LetGo(*ev)) {
						g_airShout.up = true;
						g_airShout.held = ev->HeldDuration();
					}
					return;
				}
				float blend = 1.0f;
				if (ev->IsDown() && Offsets::InMidair(pc) && !pc->IsOnMount() && IsInJumpState(pc) && pc->GetGraphVariableFloat(kJumpUpper, blend) && blend < 0.5f) {
					g_airShout = AirShout{ self, ev->GetDevice(), ev->GetIDCode(), true };
					return;
				}
			}
			g_origShoutProcessButton(self, ev, data);
		}

		void SendShoutButton(const AirShout& a_shout, float value, float held)
		{
			auto* us = RE::UserEvents::GetSingleton();
			auto* controls = RE::PlayerControls::GetSingleton();
			if (!us || !controls || !a_shout.handler) return;
			auto* ev = RE::ButtonEvent::Create(a_shout.device, us->shout, a_shout.code, value, held);
			if (!ev) return;
			g_origShoutProcessButton(a_shout.handler, ev, &controls->data);
			ev->AsIDEvent()->userEvent = RE::BSFixedString{};
			RE::free(ev);
		}

		void UpdateAirShout(RE::PlayerCharacter* pc, float dt)
		{
			const auto nowT = std::chrono::steady_clock::now();
			if (auto* mc = pc->GetMagicCaster(RE::MagicSystem::CastingSource::kOther); mc && mc->state != RE::MagicCaster::State::kNone) {
				g_voiceBusyAt.store(nowT.time_since_epoch().count());
			}
			auto& s = g_airShout;
			float blend = 1.0f;
			const bool layer = GetConfig().enabled && IsInJumpState(pc) && pc->GetGraphVariableFloat(kJumpUpper, blend);
			const auto* st = pc->AsActorState();
			const bool guard = pc->IsBlocking() || (st && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash);
			if (layer && (s.pending || guard || IsShouting())) {
				g_airShoutLayer = std::min(1.0f, std::max(g_airShoutLayer, blend) + dt / 0.08f);
				if (blend < g_airShoutLayer) pc->SetGraphVariableFloat(kJumpUpper, g_airShoutLayer);
			} else {
				g_airShoutLayer = 0.0f;
			}
			if (!s.pending) return;
			s.age += dt;
			if (s.sent) {
				const AirShout tap = s;
				s = AirShout{};
				SendShoutButton(tap, 0.0f, std::max(0.05f, tap.held));
				return;
			}
			if (layer && g_airShoutLayer < 0.6f && s.age < 0.15f) return;
			SendShoutButton(s, 1.0f, 0.0f);
			if (GetConfig().logDiagnostics) {
				auto* mc = pc->GetMagicCaster(RE::MagicSystem::CastingSource::kOther);
				logger::info("Shout in the air: sent {:.2f} s after the press, jump layer upper body {:.2f}, voice state {}", s.age, g_airShoutLayer, mc ? static_cast<int>(mc->state.get()) : -1);
			}
			if (s.up) s.sent = true;
			else s = AirShout{};
		}
	}

	void InstallShoutHook()
	{
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_ShoutHandler[0] };
		g_origShoutProcessButton = reinterpret_cast<FnShoutButton>(vtbl.write_vfunc(InputSlot(0x04), &HookedShoutProcessButton));
	}

	bool IsShouting()
	{
		const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_voiceBusyAt.load()));
		return g_voiceBusyAt.load() != 0 && std::chrono::steady_clock::now() - at < std::chrono::milliseconds(350);
	}

	void UpdateLandJump(RE::PlayerCharacter* pc, float dt, bool a_inAir, bool a_landed)
	{
		auto& j = g_landJump;
		const auto press = [&](const char* a_why) {
			auto* us = RE::UserEvents::GetSingleton();
			auto* controls = RE::PlayerControls::GetSingleton();
			auto* ev = us && controls && j.handler && CanStartJumpNow(pc) ? RE::ButtonEvent::Create(j.device, us->jump, j.code, 1.0f, 0.0f) : nullptr;
			if (!ev) return;
			if (GetConfig().logDiagnostics) logger::info("Jump after an air attack: {}", a_why);
			HookedJumpProcessButton(j.handler, ev, &controls->data);
			ev->AsIDEvent()->userEvent = RE::BSFixedString{};
			RE::free(ev);
		};
		if (a_landed && j.airPress.time_since_epoch().count() != 0) {
			const bool soon = std::chrono::steady_clock::now() - j.airPress < std::chrono::milliseconds(150);
			j.airPress = {};
			if (soon) press("pressed just before the landing");
			return;
		}
		if (j.heldWeapon) {
			const auto* item = pc->GetEquippedObject(false);
			const auto* ctrl = pc->GetCharController();
			if (a_inAir || a_landed || !item || item->GetFormID() != j.heldWeapon || !DualMounted::IsHoldingAttack() ||
				!CanStartJumpNow(pc) || Dodge::IsDodging(pc) || !ctrl || (j.verify -= dt) <= 0.0f) {
				j.heldWeapon = 0;
				j.verify = 0.0f;
			} else if (j.verify <= 0.115f && !IsInJumpState(pc) &&
				ctrl->context.currentState == RE::hkpCharacterStateType::kOnGround &&
				ctrl->surfaceInfo.supportedState == RE::hkpSurfaceInfo::SupportedState::kSupported) {
				j.heldWeapon = 0;
				j.verify = 0.0f;
				j.retried = true;
				press("retry on supported ground with the same charged weapon");
			}
			return;
		}
		if (j.verify <= 0.0f) {
			j.retried = false;
			return;
		}
		if (a_inAir) {
			j.verify = 0.0f;
		} else if ((j.verify -= dt) <= 0.0f) {
			j.retried = true;
			const bool stopped = pc->NotifyAnimationGraph("attackStop");
			pc->SetGraphVariableBool("bAnimationDriven", false);
			press(stopped ? "the swing kept it on the ground: swing ended, asked again" : "the swing kept it on the ground: asked again");
		}
	}

	void UpdateDodgeJump(RE::PlayerCharacter* pc, float dt)
	{
		auto& j = g_dodgeJump;
		if (!j.queued) return;
		j.age += dt;
		const auto& cfg = GetConfig();
		auto* us = RE::UserEvents::GetSingleton();
		auto* controls = RE::PlayerControls::GetSingleton();
		if (!cfg.enabled || !cfg.jumpOverhaulEnabled || (j.age > 1.5f && !j.ending && !Dodge::IsDodging(pc)) || !us || !controls || !j.handler ||
			Offsets::InMidair(pc) ||
			(!Dodge::IsDodging(pc) && !CanStartJumpNow(pc))) {
			if (cfg.logDiagnostics) logger::info("Jump during a dodge: dropped after {:.2f} s", j.age);
			j = DodgeJump{};
			return;
		}
		if (Dodge::IsDodging(pc)) {
			if (!j.ending && Dodge::EndForJump(pc, j.dirX, j.dirY)) {
				j.ending = true;

				if (IsInJumpState(pc)) pc->NotifyAnimationGraph("JumpLandEnd");
			}
			return;
		}
		const DodgeJump now = j;
		j = DodgeJump{};
		auto* ev = RE::ButtonEvent::Create(now.device, us->jump, now.code, 1.0f, 0.0f);
		if (!ev) return;
		float ix = 0.0f, iy = 0.0f;
		DualMounted::GetRawMoveInput(ix, iy);
		auto* avo = pc->AsActorValueOwner();
		const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
		const float least = std::hypot(ix, iy) > 0.22f ? (IsSprintHeld() ? 450.0f : 320.0f) * sm * RE::bhkWorld::GetWorldScale() : 0.0f;
		g_dodgeJumpCarry = least;
		g_dodgeJumpAt = std::chrono::steady_clock::now();
		PoseEngine::RequestGraphCrossFade(pc->GetFormID(), 0.20f);
		HookedJumpProcessButton(now.handler, ev, &controls->data);
		ev->AsIDEvent()->userEvent = RE::BSFixedString{};
		RE::free(ev);

		if (auto* ctrl = pc->GetCharController(); ctrl && least > 0.0f && std::hypot(now.dirX, now.dirY) > 0.5f) {
			RE::hkVector4 v{};
			ctrl->GetLinearVelocityImpl(v);
			if (std::hypot(v.quad.m128_f32[0], v.quad.m128_f32[1]) < least) {
				v.quad.m128_f32[0] = now.dirX * least;
				v.quad.m128_f32[1] = now.dirY * least;
				ctrl->SetLinearVelocityImpl(v);
			}
		}
		if (cfg.logDiagnostics) {
			logger::info("Jump during a dodge: started {:.2f} s after the press (jump state {}, least speed {:.0f} u/s)", now.age, IsInJumpState(pc),
				least / std::max(1e-5f, RE::bhkWorld::GetWorldScale()));
		}
	}

	void UpdateRunOnDraw(RE::PlayerCharacter* pc)
	{
		const auto& cfg = GetConfig();
		const auto* state = pc ? pc->AsActorState() : nullptr;
		if (!cfg.enabled || !cfg.runOnDraw || !state) {
			g_previousWeaponState.reset();
			return;
		}

		using W = RE::WEAPON_STATE;
		const auto now = state->GetWeaponState();
		const auto before = std::exchange(g_previousWeaponState, now);
		if (!before || (now != W::kDrawing && now != W::kDrawn)) return;
		if (*before != W::kSheathed && *before != W::kWantToDraw &&
			!(*before == W::kSheathing && now == W::kDrawing)) return;

		auto* controls = RE::PlayerControls::GetSingleton();
		if (!controls || controls->data.running) return;

		if (const auto* run = reinterpret_cast<const RE::HeldStateHandler*>(controls->runHandler); run && run->heldStateActive) return;
		const auto* map = RE::ControlMap::GetSingleton();
		if (!map || !map->IsMovementControlsEnabled() || TDMBuiltin::IsPlayerAIControlled(pc) || pc->IsInKillMove() || pc->IsDead()) return;
		controls->data.running = true;
		if (cfg.logDiagnostics) logger::info("Run on draw: switched from walk to run");
	}

	void Update(float dt)
	{
		const auto& cfg = GetConfig();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		if (g_jumpBufferLeft > 0.0f || g_holdJumpVerify || g_landJump.verify > 0.0f || g_dodgeJump.queued || g_landJump.airPress.time_since_epoch().count()) {
			auto* body = pc->AsActorState();
			if (!body || body->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal || PlayingIdle(pc) || TDMBuiltin::IsPlayerAIControlled(pc)) ClearQueuedJumps();
		}
		UpdateDodgeJump(pc, dt);
		UpdateAirShout(pc, dt);

		const bool inAir = Offsets::InMidair(pc);
		if (!inAir && PlainJumps::Paragliding()) PlainJumps::EndGlide();
		auto* state = pc->AsActorState();
		auto* ctrl = pc->GetCharController();

		if (g_holdJumpVerify > 0) {
			if (inAir) {
				if (cfg.logDiagnostics) logger::info("Hold jump: off the ground");
				g_holdJumpVerify = 0;
			} else {
				pc->SetGraphVariableBool("bAnimationDriven", false);

				if (--g_holdJumpVerify == 0 && cfg.logDiagnostics) {
					bool animDriven = false;
					pc->GetGraphVariableBool("bAnimationDriven", animDriven);
					logger::info("Hold jump: NOT off the ground after 10 frames (jump state {}, controller state {}, flags {:X}, attack state {}, sprinting {}, animation driven {})",
						IsInJumpState(pc), ctrl ? static_cast<int>(ctrl->context.currentState) : -1, ctrl ? ctrl->flags.underlying() : 0u,
						state ? static_cast<int>(state->GetAttackState()) : -1, state && state->IsSprinting(), animDriven);
				}
			}
		}

		static std::int64_t s_seen = 0;
		static int s_silent = 0;
		const auto seen = g_sprintSeenAt.load();
		s_silent = seen == s_seen ? s_silent + 1 : 0;
		s_seen = seen;
		if (g_sprintHeld && s_silent >= 3 && std::chrono::steady_clock::now().time_since_epoch() - std::chrono::steady_clock::duration(seen) > std::chrono::milliseconds(250)) {
			g_sprintHeld = g_sprintBlocked = false;
			if (cfg.classicSprinting && GetSprintFlag(pc)) SetSprintFlag(pc, false);
		}

		if (cfg.classicSprinting && g_sprintHeld && !g_sprintBlocked && !inAir && state &&
			!DualMounted::IsHoldingAttack() && !DualMounted::BowAimSprintable(pc) && !DualMounted::BlockSprintable(pc) && !GetSprintFlag(pc) && IsActorMoving(state) &&
			!state->IsSneaking() && !pc->IsOnMount() && !IsInJumpState(pc) && SprintControlsFree(pc) && !BeastAttack::HoldsSprint(pc) &&
			std::chrono::steady_clock::now() - g_holdJumpAt >= std::chrono::milliseconds(400)) {
			if (auto* av = pc->AsActorValueOwner(); av && av->GetActorValue(RE::ActorValue::kStamina) > 0.0f)
				SetSprintFlag(pc, true);
		}

		if (!inAir) {
			const bool holdSprint = (DualMounted::IsHoldingAttack() || DualMounted::IsBlockSprinting()) && DualMounted::HoldGait() >= 2;
			const bool sprinting = (state && state->IsSprinting()) || holdSprint;
			if (sprinting && ctrl) {
				g_lastSprintWasHold = holdSprint;
				RE::hkVector4 vel{};
				ctrl->GetLinearVelocityImpl(vel);
				g_lastSprintSpeed = std::hypot(vel.quad.m128_f32[0], vel.quad.m128_f32[1]);
				g_sinceSprint = 0.0f;
			} else {
				g_sinceSprint += dt;
			}
		}
		const bool tookOff = !g_wasInAir && inAir;
		if (inAir) g_lastAirAt = std::chrono::steady_clock::now();

		static RE::NiPoint3 s_takeoffPos{};
		static float s_airTime = 0.0f;
		static bool s_takeoffHold = false;
		static bool s_attackInAir = false;
		if (tookOff) {
			s_takeoffPos = pc->GetPosition();
			s_airTime = 0.0f;
			s_takeoffHold = DualMounted::IsHoldingAttack();
			s_attackInAir = false;
		} else if (inAir) {
			s_airTime += dt;
			if (state && state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) s_attackInAir = true;
		}
		if (AirJump::Update(pc, inAir, s_airTime)) {
			g_jumpAskedAt = std::chrono::steady_clock::now();
			if (IsInJumpState(pc)) {
				g_sprintJumpActive = g_sprintJumpSawAir = true;
				g_sprintJumpAge = 0.0f;
			}
		}
		if (g_wasInAir && !inAir && cfg.logDiagnostics && s_airTime > 0.25f) {
			static int s_jumpLogged = 0;
			if (s_jumpLogged++ < 300) {
				const auto p = pc->GetPosition();
				const float dist = std::hypot(p.x - s_takeoffPos.x, p.y - s_takeoffPos.y);
				auto handType = [](RE::TESForm* f) -> int {
					auto* w = f ? f->As<RE::TESObjectWEAP>() : nullptr;
					return w ? static_cast<int>(w->GetWeaponType()) : (f ? 99 : 0);
				};
				logger::info("Jump landed: {:.0f} units in {:.2f} s ({:.0f} u/s), drop {:.0f}; weapons {} R={} L={}; held attack at takeoff {}, attack in the air {}",
					dist, s_airTime, dist / std::max(0.05f, s_airTime), s_takeoffPos.z - p.z, state && state->IsWeaponDrawn() ? "out" : "sheathed",
					handType(pc->GetEquippedObject(false)), handType(pc->GetEquippedObject(true)), s_takeoffHold, s_attackInAir);
			}
		}

		static bool s_jumped = false;
		if (tookOff) s_jumped = false;
		if (inAir && s_airTime < 0.15f && ctrl && (ctrl->context.currentState == RE::hkpCharacterStateType::kJumping || ctrl->flags.any(RE::CHARACTER_FLAGS::kJumping))) s_jumped = true;

		static float s_realLanding = 0.0f;
		const bool jumpLook = PlainJumps::Animations();
		const bool landingOn = cfg.enabled && cfg.jumpOverhaulEnabled && cfg.landingFix && jumpLook;
		if (landingOn && inAir && IsInJumpState(pc) && s_airTime > (s_jumped ? 0.05f : 0.20f)) s_realLanding = 0.10f;
		else if (inAir || !landingOn) s_realLanding = 0.0f;
		else s_realLanding = std::max(0.0f, s_realLanding - dt);
		SetPlayerLanding(s_realLanding > 0.0f);

		static float s_landCheck = -1.0f;
		static int s_landFrames = 0;

		{
			const auto atk = state ? state->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
			const bool swinging = atk != RE::ATTACK_STATE_ENUM::kNone && atk < RE::ATTACK_STATE_ENUM::kBowDraw;
			if (!swinging) g_airSwing = false;
			else if (inAir) g_airSwing = true;
			g_airSwingGround = g_airSwing && !inAir ? g_airSwingGround + dt : 0.0f;
			if (g_airSwingGround > 1.5f) g_airSwing = false;
		}
		UpdateLandJump(pc, dt, inAir, g_wasInAir && !inAir);
		if (g_wasInAir && !inAir) {
			s_landCheck = (s_airTime > 0.20f && IsInJumpState(pc) && PoseEngine::LandClipTrackingActive()) ? 0.0f : -1.0f;
			s_landFrames = 0;
		} else if (s_landCheck >= 0.0f) {
			if (inAir || !IsInJumpState(pc) || g_jumpAskedAt > g_lastAirAt || PoseEngine::SecondsSincePlayerLandClip() < 0.10f) {
				s_landCheck = -1.0f;
			} else if ((s_landCheck += dt) > 0.0f && ++s_landFrames >= 1) {
				s_landCheck = -1.0f;

				if (landingOn && PlainLandingState(pc)) {
					const bool sent = pc->NotifyAnimationGraph("JumpLand");
					const bool ended = !sent && pc->NotifyAnimationGraph("JumpLandEnd");
					if (cfg.logDiagnostics) {
						static int s_logged = 0;
						if (s_logged++ < 100) logger::info("Landing net: no landing clip 0.05 s after touchdown, sent JumpLand (accepted={}){}", sent,
							sent ? "" : (ended ? ", then JumpLandEnd (accepted)" : ", then JumpLandEnd (refused)"));
					}
				}
			}
		}
		if (tookOff) {
			const float mult = g_lastSprintWasHold ? cfg.holdSprintJumpAirSpeedMult : cfg.sprintJumpAirSpeedMult;
			if (cfg.enabled && mult > 1.001f && ctrl && g_sinceSprint < 0.25f && IsInJumpState(pc) && g_lastSprintSpeed > 0.0f) {
				const float carry = g_lastSprintWasHold ? std::min(g_lastSprintSpeed * mult, std::max(g_lastSprintSpeed, 540.0f * RE::bhkWorld::GetWorldScale())) : g_lastSprintSpeed * mult;
				SetCarry(&ctrl->context, carry);
				if (cfg.logDiagnostics) {
					logger::info("Sprint jump carry{}: takeoff {:.0f} u/s, air floor {:.0f} u/s", g_lastSprintWasHold ? " (held attack)" : "",
						g_lastSprintSpeed / RE::bhkWorld::GetWorldScale(), carry / RE::bhkWorld::GetWorldScale());
				}
			}
		}
		if (tookOff && ctrl && g_dodgeJumpCarry > 0.0f) {
			float carry = 0.0f;
			if (std::chrono::steady_clock::now() - g_dodgeJumpAt < std::chrono::milliseconds(500) && !GetSprintJumpCarry(ctrl->context, carry)) {
				SetCarry(&ctrl->context, g_dodgeJumpCarry);
			}
			g_dodgeJumpCarry = 0.0f;
		}
		if (g_wasInAir && !inAir) {
			if (cfg.logDiagnostics && state && state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone && IsInJumpState(pc)) {
				static int s_logged = 0;
				if (s_logged++ < 40) logger::info("Sprint jump carry: cleared by a ground contact during an attack (attack state {})",
					static_cast<int>(state->GetAttackState()));
			}
			SetCarry(nullptr, 0.0f);
			if (cfg.classicSprinting && g_sprintHeld && !DualMounted::IsHoldingAttack() && !DualMounted::BowAimSprintable(pc) && !DualMounted::BlockSprintable(pc) && state && IsActorMoving(state) && !state->IsSneaking() &&
				!state->IsSwimming() && SprintControlsFree(pc) && !BeastAttack::HoldsSprint(pc) && pc->AsActorValueOwner() && pc->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina) > 0.0f) {
				SetSprintFlag(pc, true);
			}
		}
		g_wasInAir = inAir;

		const bool inJumpState = IsInJumpState(pc);

		const bool newJump = inJumpState && (!g_prevJumpState || (tookOff && !g_sprintJumpActive));
		if (newJump && state && !state->IsSwimming() && !pc->IsOnMount()) {
			g_sprintJumpActive = true;
			g_sprintJumpAge = 0.0f;
			g_sprintJumpSawAir = inAir;
			if (cfg.logDiagnostics) {
				logger::info("Jump arms: {} {:.2f} s after sprinting", g_prevJumpState ? "takeoff (jump state kept from the last jump)" : "jump state entered",
					g_sinceSprint);
			}
		}
		g_prevJumpState = inJumpState;
		if (g_sprintJumpActive) {
			const float age = g_sprintJumpAge.load() + dt;
			g_sprintJumpAge = age;
			if (inAir) g_sprintJumpSawAir = true;
			if ((g_sprintJumpSawAir && !inAir) || (!g_sprintJumpSawAir && age > 0.5f) || !inJumpState ||
				(state && state->IsSwimming())) {
				g_sprintJumpActive = false;
			}
		}

		static float s_noLift = 0.0f;
		static int s_noLiftFrames = 0;
		static bool s_noLiftDone = false;
		if (!inJumpState || inAir || g_sawAirInJump) {
			s_noLift = 0.0f;
			s_noLiftFrames = 0;
			s_noLiftDone = false;
		} else if (!s_noLiftDone && ++s_noLiftFrames >= 8 && s_noLift > (jumpLook ? 0.20f : 1.0f) && std::chrono::steady_clock::now() - g_jumpAskedAt > std::chrono::milliseconds(200) &&
			cfg.enabled && cfg.jumpOverhaulEnabled && cfg.landingFix && state && state->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone && PlainLandingState(pc, true)) {
			const bool ended = pc->NotifyAnimationGraph("JumpLandEnd");
			if (ended) PoseEngine::RequestGroundPose();
			if (cfg.logDiagnostics) {
				static int s_logged = 0;
				if (s_logged++ < 60) logger::info("Jump never left the ground: {:.2f} s in the jump state, controller state {}, sent JumpLandEnd (accepted={})", s_noLift,
					ctrl ? static_cast<int>(ctrl->context.currentState) : -1, ended);
			}
			s_noLiftDone = true;
		} else {
			s_noLift += dt;
		}
		if (tookOff) g_landNudged = false;
		if (!inJumpState) {
			g_sawAirInJump = false;
			g_groundedTime = 0.0f;
			g_landNudged = false;
			g_attackOnLanding = false;
			g_moveOnLanding = false;
		} else if (inAir) {
			g_sawAirInJump = true;
			g_groundedTime = 0.0f;
			g_attackOnLanding = false;
			g_moveOnLanding = false;
		} else if (g_sawAirInJump) {
			g_groundedTime += dt;
			const bool attacking = state && state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone;
			if (attacking) g_attackOnLanding = true;
			if (Dodge::IsDodging(pc) || (state && state->IsSneaking())) g_moveOnLanding = true;

			const float landDue = GetExternalMods().UseBuiltinClipReplacer() ? 0.62f : 0.8f;

			const float softDue = PoseEngine::PlayerLandDue();
			const bool soft = softDue < 1.0f && g_groundedTime > softDue && (PoseEngine::SecondsSincePlayerLandClip() < 0.60f || g_groundedTime > 0.05f);

			const bool lands = !jumpLook && PoseEngine::LandClipTrackingActive() && PoseEngine::SecondsSincePlayerLandClip() < g_groundedTime + 0.30f;
			const bool due = jumpLook ? soft || g_groundedTime > landDue || (g_attackOnLanding && !attacking) :
				(g_attackOnLanding && !attacking) || g_groundedTime > (g_moveOnLanding ? 1.5f : lands ? 6.0f : PoseEngine::LandClipTrackingActive() ? 1.5f : 4.0f);

			const bool jumpAsked = JumpJustAsked() && g_groundedTime < 1.5f;
			if (jumpAsked && due && !g_landNudged && !attacking && cfg.logDiagnostics) {
				static std::chrono::steady_clock::time_point s_for{};
				static int s_logged = 0;
				if (std::exchange(s_for, g_jumpAskedAt) != g_jumpAskedAt && s_logged++ < 60) {
					logger::info("Stuck-fall net: waits, a new jump was asked for {} ms ago (grounded {:.2f}s)",
						std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_jumpAskedAt).count(), g_groundedTime);
				}
			}

			static std::chrono::steady_clock::time_point s_againFor{};
			if (g_landNudged && g_jumpAskedAt > g_lastAirAt && s_againFor != g_jumpAskedAt && std::chrono::steady_clock::now() - g_jumpAskedAt > std::chrono::milliseconds(300) &&
				g_groundedTime > 0.30f && cfg.jumpOverhaulEnabled && cfg.landingFix && !attacking && PlainLandingState(pc, true)) {
				s_againFor = g_jumpAskedAt;
				const bool ended = pc->NotifyAnimationGraph("JumpLandEnd");
				if (cfg.logDiagnostics) logger::info("Jump never left the ground, asked for in the last landing: sent JumpLandEnd again (accepted={})", ended);
			}
			if (!g_landNudged && due && !jumpAsked && cfg.jumpOverhaulEnabled && cfg.landingFix && state && !attacking && !state->IsSwimming() &&
				!pc->IsOnMount() && !pc->IsInKillMove() && !Dodge::IsDodging(pc) && PlainLandingState(pc, true)) {
				g_landNudged = true;

				const bool ended = pc->NotifyAnimationGraph("JumpLandEnd");
				const bool landed = !ended && pc->NotifyAnimationGraph("JumpLand");
				if (cfg.logDiagnostics) {
					logger::info("{}: grounded {:.2f}s still in jump state, sent {} (accepted={})", soft ? "Soft landing" : "Stuck-fall net", g_groundedTime,
						ended ? "JumpLandEnd" : "JumpLandEnd (refused), then JumpLand", ended || landed);
				}
			}
		}

		if (g_jumpBufferLeft > 0.0f && Dodge::IsDodging(pc)) g_jumpBufferLeft = 0.0f;
		if (g_jumpBufferLeft > 0.0f) {
			g_jumpBufferAge += dt;
			g_jumpBufferLeft -= dt;
			if (inAir || IsInJumpState(pc)) {
				g_jumpBufferLeft = 0.0f;
			} else if (g_jumpBufferAge >= 0.10f + 0.05f * static_cast<float>(g_jumpBufferTries)) {
				const bool canJump = CanStartJumpNow(pc);
				auto* us = RE::UserEvents::GetSingleton();
				auto* controls = RE::PlayerControls::GetSingleton();
				if (auto* ev = canJump && us && controls && g_jumpBufferHandler ? RE::ButtonEvent::Create(g_jumpBufferDevice, us->jump, g_jumpBufferCode, 1.0f, 0.0f) : nullptr) {
					const float left = g_jumpBufferLeft, age = g_jumpBufferAge;
					const int tries = g_jumpBufferTries + 1;
					HookedJumpProcessButton(g_jumpBufferHandler, ev, &controls->data);
					ev->AsIDEvent()->userEvent = RE::BSFixedString{};
					RE::free(ev);
					g_jumpBufferLeft = left;
					g_jumpBufferAge = age;
					g_jumpBufferTries = tries;
					if (IsInJumpState(pc)) g_jumpBufferLeft = 0.0f;
					if (cfg.logDiagnostics) logger::info("Jump buffer: press handed to the game again after {:.2f}s (jump state {}, attack state {}, sprinting {})", age,
						IsInJumpState(pc), state ? static_cast<int>(state->GetAttackState()) : -1, state && state->IsSprinting());
				}
				if (!inAir && !IsInJumpState(pc) && g_jumpBufferLeft <= 0.0f && cfg.logDiagnostics) {
					auto* map = RE::ControlMap::GetSingleton();
					logger::info("Jump buffer: press refused for {:.2f}s (canJump={} attackState={} sprinting={} weaponState={} knock={} jumpControls={})",
						g_jumpBufferAge, canJump, state ? static_cast<int>(state->GetAttackState()) : -1,
						state && state->IsSprinting(), state ? static_cast<int>(state->GetWeaponState()) : -1,
						state ? static_cast<int>(state->GetKnockState()) : -1,
						map && map->AreControlsEnabled(RE::UserEvents::USER_EVENT_FLAG::kJumping));
				}
			}
		}

		ApplyPlayerAttackMoveSlowdown(pc, dt);

		if (cfg.slowerUphill) {
			UpdateActorUphill(pc, dt);
		} else {
			g_uphillState = {};
		}
		PublishGroundScale(pc);
	}

	void ResetState()
	{
		PlainJumps::EndGlide();
		g_previousWeaponState.reset();
		AirJump::Reset();
		g_wasInAir = false;
		g_sprintTap.waits = false;
		g_sprintHeld = false;
		g_sprintBlocked = false;
		g_walkLeftAt = {};
		ClearQueuedJumps();
		g_sitClip.store(nullptr, std::memory_order_relaxed);
		g_sitJumpConsumed = false;
		g_airShout = AirShout{};
		g_dodgeJumpCarry = 0.0f;
		g_lastSprintSpeed = 0.0f;
		g_sinceSprint = 99.0f;
		g_sprintJumpActive = false;
		g_prevJumpState = false;
		SetCarry(nullptr, 0.0f);
		ClearPlayerAttackMoveSlowdown();
		g_uphillState = {};
		g_groundCtx = nullptr;
	}

	void OnGamePaused()
	{
		ClearQueuedJumps();
		g_sitJumpConsumed = false;
		g_airShout = AirShout{};
		g_sprintTap.waits = false;
		if (!g_sprintHeld) return;
		g_sprintHeld = false;
		if (GetConfig().classicSprinting) {
			if (auto* pc = RE::PlayerCharacter::GetSingleton()) SetSprintFlag(pc, false);
		}
	}

	bool GetSprintJumpAge(float& a_age)
	{
		a_age = g_sprintJumpAge.load();
		return g_sprintJumpActive.load();
	}

	bool GetSprintJumpCarry(const RE::hkpCharacterContext& a_ctx, float& a_targetSpeed)
	{
		std::lock_guard lk(g_carryMutex);
		if (!g_carryCtx || g_carryCtx != &a_ctx || g_carryTarget <= 0.0f) return false;
		a_targetSpeed = g_carryTarget;
		return true;
	}

	bool GetGroundSpeedScale(const RE::hkpCharacterContext& a_ctx, float& a_scale)
	{
		if (g_groundCtx.load() != &a_ctx) return false;
		a_scale = g_groundScale.load();
		return a_scale < 0.999f;
	}

	void EndEngineSprintForHold(RE::PlayerCharacter* pc)
	{
		if (pc && GetSprintFlag(pc)) SetSprintFlag(pc, false);
	}

	bool IsSprintFree(RE::PlayerCharacter* pc)
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled || cfg.sprintStaminaFloor <= 0.0f || !pc) return false;
		auto* values = pc->AsActorValueOwner();
		constexpr auto stamina = RE::ActorValue::kStamina;
		return values && values->GetActorValue(stamina) <= pc->GetActorValueMax(stamina) * cfg.sprintStaminaFloor / 100.0f;
	}

	float SecondsSinceJumpAsked()
	{
		return std::min(1000.0f, std::chrono::duration<float>(std::chrono::steady_clock::now() - g_jumpAskedAt).count());
	}

	bool SprintTapWaits()
	{
		return g_sprintTap.waits && std::chrono::steady_clock::now() - g_sprintTap.seen < std::chrono::milliseconds(150);
	}

	bool IsSprintHeld()
	{
		return g_sprintHeld && !g_sprintBlocked;
	}

	void BlockSprintUntilRelease(RE::PlayerCharacter* pc)
	{
		g_sprintBlocked = g_sprintHeld;
		if (pc && GetSprintFlag(pc)) SetSprintFlag(pc, false);
		if (pc && pc->AsActorState() && pc->AsActorState()->IsSprinting()) {
			RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionSprintStop);
		}
	}

	bool IsUphillSlowdownActive(const RE::Actor* actor)
	{
		return actor && actor->IsPlayerRef() && g_uphillState.appliedPenalty > 0.01f;
	}
}
