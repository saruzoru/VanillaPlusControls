// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru
// Hold-to-sprint handler based on Classic Sprinting Redone, Copyright (c) Vermunds (MIT, see THIRD_PARTY_NOTICES.md)

#include "movement_sprint_jump.h"

#include "config.h"
#include "dodge_sneak.h"
#include "dual_mounted.h"
#include "havok_pose_engine.h"
#include "offsets.h"
#include "tdm_builtin.h"
#include "water_swimming.h"

namespace VPC::Movement
{
	namespace
	{
		bool SprintControlsFree(RE::PlayerCharacter* pc)
		{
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
			if (Dodge::IsDodging(pc)) return false;
			if (!a_stuckNet) {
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

		int g_airJumpsUsed{ 0 };
		bool g_wasInAir{ false };
		bool g_sprintHeld{ false };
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

		float g_groundedTime{ 0.0f };
		bool g_landNudged{ false };
		bool g_sawAirInJump{ false };
		bool g_attackOnLanding{ false };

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
			return state && !state->IsSwimming() && !pc->IsOnMount() && !pc->IsInMidair() && !pc->IsDead() &&
				!pc->IsInKillMove() && state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
				state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal &&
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
		std::unordered_map<RE::FormID, UphillEntry> g_uphillState;

		std::atomic<const RE::hkpCharacterContext*> g_groundCtx{ nullptr };
		std::atomic<float> g_groundScale{ 1.0f };

		void ApplyActorSpeedPenalty(RE::Actor* actor, float wantPenalty)
		{
			if (!actor) return;
			g_uphillState[actor->GetFormID()].appliedPenalty = wantPenalty;
		}

		void ApplyPlayerAttackMoveSlowdown(RE::PlayerCharacter* pc, float dt)
		{
			if (!pc) return;
			const auto& cfg = GetConfig();
			auto* cam = RE::PlayerCamera::GetSingleton();
			auto* st = pc->AsActorState();
			const bool inThirdPerson = cam && !cam->IsInFirstPerson();
			const bool meleeSwinging = st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone &&
				!DualMounted::IsHoldingAttack();
			const bool eligible = cfg.enabled && cfg.attackMoveSlowdown && inThirdPerson &&
				!pc->IsOnMount() && !pc->IsInMidair() && (!st || !st->IsSwimming()) && !Dodge::IsDodging(pc);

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
			if (auto it = g_uphillState.find(pc->GetFormID()); it != g_uphillState.end()) {
				scale *= 1.0f - std::clamp(it->second.appliedPenalty, 0.0f, 0.75f);
			}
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

		void ClearAllUphillPenalties()
		{
			for (auto& [fid, st] : g_uphillState) st.appliedPenalty = 0.0f;
			g_groundScale.store(1.0f);
		}

		void RepairSavedSpeedMult()
		{
			const auto& cfg = GetConfig();
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!cfg.repairSpeedMult || !pc) return;
			auto* avo = pc->AsActorValueOwner();
			if (!avo) return;
			const float perm = pc->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kPermanent, RE::ActorValue::kSpeedMult);
			if (perm < -0.5f) {
				const float before = avo->GetActorValue(RE::ActorValue::kSpeedMult);
				avo->ModBaseActorValue(RE::ActorValue::kSpeedMult, -perm);
				logger::warn("Repaired player SpeedMult: removed a saved permanent modifier of {:.1f} (SpeedMult {:.1f} -> {:.1f})",
					perm, before, avo->GetActorValue(RE::ActorValue::kSpeedMult));
			} else if (cfg.logDiagnostics) {
				logger::info("Player SpeedMult {:.1f}, permanent modifier {:.1f} (no repair needed)",
					avo->GetActorValue(RE::ActorValue::kSpeedMult), perm);
			}
		}

		void HookedJumpProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			const auto& cfg = GetConfig();
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!cfg.enabled || !cfg.jumpOverhaulEnabled || !pc || !ev) {
				g_origJumpProcessButton(self, ev, data);
				return;
			}

			auto* state = pc->AsActorState();
			auto* ctrl = pc->GetCharController();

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
			if (ev->IsDown() && state && !state->IsSwimming() && !pc->IsOnMount() && !pc->IsInMidair() && !pc->IsDead() &&
				!pc->IsInKillMove() && state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
				state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal) {
				const bool holdJump = DualMounted::IsHoldingAttack() && !Dodge::IsDodging(pc);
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
						restoreMomentum();
						if (cfg.logDiagnostics) logger::info("Sprint jump dispatched: reached sprint checks={}", g_sprintCheckVisited);
						return;
					}
					const bool accepted = RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionJump);
					restoreMomentum();
					if (cfg.logDiagnostics) logger::info("Sprint jump action accepted={}", accepted);
					if (accepted) return;
				}
				if (holdJump) {
					PoseEngine::RequestGraphCrossFade(pc->GetFormID(), 0.14f);
					if (state->IsSprinting()) RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionSprintStop);
					if (cfg.classicSprinting && GetSprintFlag(pc)) SetSprintFlag(pc, false);
					pc->SetGraphVariableBool("bAnimationDriven", false);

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
					g_holdJumpVerify = 10;
					g_holdJumpAt = std::chrono::steady_clock::now();
					if (cfg.logDiagnostics) {
						logger::info("Hold jump: asked (gait {}, {}; jump state {}, controller state {}, flags {:X})", DualMounted::HoldGait(), path,
							IsInJumpState(pc), ctrl ? static_cast<int>(ctrl->context.currentState) : -1, ctrl ? ctrl->flags.underlying() : 0u);
					}
					return;
				}
			}

			if (ev->IsDown() && pc->IsInMidair() && cfg.maxAirJumps > 1 && g_airJumpsUsed + 1 < cfg.maxAirJumps) {
				if (ctrl) {
					++g_airJumpsUsed;
					RE::hkVector4 hkVel{};
					ctrl->GetLinearVelocityImpl(hkVel);
					hkVel.quad.m128_f32[2] = 420.0f * RE::bhkWorld::GetWorldScale() * cfg.jumpHeightMult;
					ctrl->SetLinearVelocityImpl(hkVel);
					pc->NotifyAnimationGraph("JumpDirectionalStart");
					return;
				}
			}

			if (ev->IsDown() && cfg.jumpInputBuffer > 0.0f && CanStartJumpNow(pc) && !IsInJumpState(pc)) {
				g_jumpBufferLeft = cfg.jumpInputBuffer;
				g_jumpBufferAge = 0.0f;
			}
			g_origJumpProcessButton(self, ev, data);
		}

		void HookedSprintProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			const auto& cfg = GetConfig();
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!cfg.enabled || !pc || !ev) {
				g_origSprintProcessButton(self, ev, data);
				return;
			}

			if (cfg.exitSneakOnSprint && ev->IsDown() && pc->AsActorState() && pc->AsActorState()->IsSneaking()) {
				Dodge::ExitPlayerSneakCleanly(ev, data);
			}

			if (g_sprintBlocked) {
				g_sprintHeld = ev->IsPressed();
				if (ev->IsUp()) g_sprintBlocked = false;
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
				if (pc->IsInMidair() && ev->IsPressed()) return;
				g_origSprintProcessButton(self, ev, data);
				return;
			}

			g_sprintHeld = ev->IsPressed();
			if (ev->IsUp()) {
				SetSprintFlag(pc, false);
				return;
			}
			if (pc->IsInMidair()) return;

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
			if (!actor || actor->IsDead() || actor->IsInMidair() || (actor->AsActorState() && actor->AsActorState()->IsSwimming())) {
				ApplyActorSpeedPenalty(actor, 0.0f);
				return;
			}

			auto& st = g_uphillState[actor->GetFormID()];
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
				ApplyActorSpeedPenalty(actor, want);
			} else if (!IsActorMoving(actor->AsActorState())) {
				ApplyActorSpeedPenalty(actor, 0.0f);
			}
		}
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> jumpVtbl{ RE::VTABLE_JumpHandler[0] };
		g_jumpHandler = reinterpret_cast<const std::uintptr_t*>(jumpVtbl.address())[InputSlot(0x04)];
		InstallSprintChecks();
		g_origJumpProcessButton = reinterpret_cast<FnProcessButton>(jumpVtbl.write_vfunc(InputSlot(0x04), &HookedJumpProcessButton));

		REL::Relocation<std::uintptr_t> sprintVtbl{ RE::VTABLE_SprintHandler[0] };
		g_origSprintProcessButton = reinterpret_cast<FnProcessButton>(sprintVtbl.write_vfunc(InputSlot(0x04), &HookedSprintProcessButton));

		logger::info("Installed JumpHandler + SprintHandler hooks (Better Jumping / Classic Sprinting / Exit Sneak On Sprint)");
	}

	namespace
	{
		RE::TESConditionItem* g_softEndNotPlayer{ nullptr };
	}

	void SyncSoftEndForPlayer()
	{
		const auto& cfg = GetConfig();
		const bool active = cfg.enabled && cfg.jumpOverhaulEnabled && cfg.landingFix && PoseEngine::LandClipTrackingActive();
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

	void Update(float dt)
	{
		const auto& cfg = GetConfig();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;

		const bool inAir = pc->IsInMidair();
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

		if (cfg.classicSprinting && g_sprintHeld && !g_sprintBlocked && !inAir && state &&
			!DualMounted::IsHoldingAttack() && !DualMounted::BowAimSprintable(pc) && !DualMounted::BlockSprintable(pc) && !GetSprintFlag(pc) && IsActorMoving(state) &&
			!state->IsSneaking() && !pc->IsOnMount() && !IsInJumpState(pc) && SprintControlsFree(pc) &&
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

		static float s_landCheck = -1.0f;
		static int s_landFrames = 0;
		if (g_wasInAir && !inAir) {
			s_landCheck = (s_airTime > 0.20f && IsInJumpState(pc) && PoseEngine::LandClipTrackingActive()) ? 0.0f : -1.0f;
			s_landFrames = 0;
		} else if (s_landCheck >= 0.0f) {
			if (inAir || !IsInJumpState(pc) || PoseEngine::SecondsSincePlayerLandClip() < 0.10f) {
				s_landCheck = -1.0f;
			} else if ((s_landCheck += dt) > 0.0f && ++s_landFrames >= 1) {
				s_landCheck = -1.0f;

				if (cfg.jumpOverhaulEnabled && cfg.landingFix && PlainLandingState(pc)) {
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
				SetCarry(&ctrl->context, g_lastSprintSpeed * mult);
				if (cfg.logDiagnostics) {
					logger::info("Sprint jump carry{}: takeoff {:.0f} u/s, air floor {:.0f} u/s", g_lastSprintWasHold ? " (held attack)" : "",
						g_lastSprintSpeed / RE::bhkWorld::GetWorldScale(), g_lastSprintSpeed * mult / RE::bhkWorld::GetWorldScale());
				}
			}
		}
		if (g_wasInAir && !inAir) {
			g_airJumpsUsed = 0;
			if (cfg.logDiagnostics && state && state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone && IsInJumpState(pc)) {
				static int s_logged = 0;
				if (s_logged++ < 40) logger::info("Sprint jump carry: cleared by a ground contact during an attack (attack state {})",
					static_cast<int>(state->GetAttackState()));
			}
			SetCarry(nullptr, 0.0f);
			if (cfg.classicSprinting && g_sprintHeld && !DualMounted::IsHoldingAttack() && !DualMounted::BowAimSprintable(pc) && !DualMounted::BlockSprintable(pc) && state && IsActorMoving(state) && !state->IsSneaking() &&
				!state->IsSwimming() && SprintControlsFree(pc) && pc->AsActorValueOwner() && pc->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina) > 0.0f) {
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
		if (!inJumpState) {
			g_sawAirInJump = false;
			g_groundedTime = 0.0f;
			g_landNudged = false;
			g_attackOnLanding = false;
		} else if (inAir) {
			g_sawAirInJump = true;
			g_groundedTime = 0.0f;
			g_attackOnLanding = false;
		} else if (g_sawAirInJump) {
			g_groundedTime += dt;
			const bool attacking = state && state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone;
			if (attacking) g_attackOnLanding = true;

			const float landDue = GetExternalMods().UseBuiltinClipReplacer() ? 0.62f : 0.8f;
			const bool due = g_groundedTime > landDue || (g_attackOnLanding && !attacking);
			if (!g_landNudged && due && cfg.jumpOverhaulEnabled && cfg.landingFix && state && !attacking && !state->IsSwimming() &&
				!pc->IsOnMount() && !pc->IsInKillMove() && !Dodge::IsDodging(pc) && PlainLandingState(pc, true)) {
				g_landNudged = true;

				const bool ended = pc->NotifyAnimationGraph("JumpLandEnd");
				const bool landed = !ended && pc->NotifyAnimationGraph("JumpLand");
				if (cfg.logDiagnostics) {
					logger::info("Stuck-fall net: grounded {:.2f}s still in jump state, sent {} (accepted={})", g_groundedTime,
						ended ? "JumpLandEnd" : "JumpLandEnd (refused), then JumpLand", ended || landed);
				}
			}
		}

		if (g_jumpBufferLeft > 0.0f) {
			g_jumpBufferAge += dt;
			g_jumpBufferLeft -= dt;
			if (inAir || IsInJumpState(pc)) {
				g_jumpBufferLeft = 0.0f;
			} else if (g_jumpBufferAge >= 0.10f) {
				const bool canJump = CanStartJumpNow(pc);
				if (canJump && RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionJump)) {
					if (cfg.logDiagnostics) logger::info("Jump buffer: press retried and accepted after {:.2f}s", g_jumpBufferAge);
					g_jumpBufferLeft = 0.0f;
				} else if (g_jumpBufferLeft <= 0.0f && cfg.logDiagnostics) {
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
			ClearAllUphillPenalties();
		}
		PublishGroundScale(pc);
	}

	void ResetState()
	{
		g_airJumpsUsed = 0;
		g_wasInAir = false;
		g_sprintHeld = false;
		g_jumpBufferLeft = 0.0f;
		g_lastSprintSpeed = 0.0f;
		g_sinceSprint = 99.0f;
		g_sprintJumpActive = false;
		g_prevJumpState = false;
		SetCarry(nullptr, 0.0f);
		ClearPlayerAttackMoveSlowdown();
		ClearAllUphillPenalties();
		RepairSavedSpeedMult();
		g_uphillState.clear();
	}

	void OnGamePaused()
	{
		g_jumpBufferLeft = 0.0f;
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
		if (!actor) return false;
		auto it = g_uphillState.find(actor->GetFormID());
		return it != g_uphillState.end() && it->second.appliedPenalty > 0.01f;
	}
}
