// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "water_swimming.h"
#include "human_body.h"

#include "blocking_combat.h"
#include "beast_combat.h"
#include "beast_jump.h"
#include "beast_moves.h"
#include "config.h"
#include "custom_keys.h"
#include "dodge_sneak.h"
#include "havok_pose_engine.h"
#include "offsets.h"
#include "plain_jumps.h"

namespace VPC::Water
{
	namespace
	{
		bool g_svimexPresent{ false };

		enum class SwitchMode
		{
			kUnknown,
			kSwim,
			kGround
		};

		struct SwitchState
		{
			SwitchMode mode{ SwitchMode::kUnknown };
			float swimTime{ 0.0f };
			float dryTime{ 0.0f };
			bool combatLatch{ false };
			bool sawDrawn{ false };
			float latchAge{ 0.0f };
			float sheathedTime{ 0.0f };
			bool lastFirstPerson{ false };
			bool diveQueued{ false };
			float diveAge{ 0.0f };
			float diveLastSend{ -1.0f };
			int diveSends{ 0 };
			bool lastEngineSwim{ false };
			int swimFlips{ 0 };
			float landTime{ 0.0f };
		};

		SwitchState g_switch;
		bool g_landHold{ false };
		bool g_shoreHold{ false };

		struct DepthEval
		{
			bool active{ false };
			float startZ{ 0.0f };
			float expected{ 0.0f };
			float elapsed{ 0.0f };
			bool evaluated{ false };
			bool nudge{ false };
		};

		DepthEval g_depthEval;

		using SwimUpdate = void (*)(RE::bhkCharacterStateSwimming*, RE::hkpCharacterContext&,
			const RE::hkpCharacterInput&, RE::hkpCharacterOutput&);
		using FnPlayerUpdate = void (*)(RE::PlayerCharacter*, float);
		using FnSetWeaponBonesDrawn = void (*)(RE::PlayerCharacter*, RE::TESObjectWEAP*, bool, bool);
		SwimUpdate g_originalSwimUpdate{};
		FnPlayerUpdate g_origPlayerUpdate{ nullptr };
		void (*g_fallbackFrame)() = nullptr;
		FnSetWeaponBonesDrawn g_origSetWeaponBonesDrawn{ nullptr };
		bool g_swimUpHeld{ false };
		bool g_swimDownHeld{ false };
		bool g_swimUpKey{ false }, g_swimDownKey{ false };
		std::atomic<RE::bhkCharacterController*> g_depthController{};
		std::atomic<float> g_depthSpeed{};
		std::atomic<bool> g_depthFloorBlocked{ false };
		std::atomic<unsigned> g_depthSteps{};
		int g_lastLoggedSwimDir{ 0 };
		std::chrono::steady_clock::time_point g_armedSwimGraceUntil{};
		std::chrono::steady_clock::time_point g_lastSwimAttachRetry{};
		std::optional<bool> g_swimWeaponIntent;
		bool g_drawnBeforeSwimming{};
		bool g_wasSwimDrawnOrDrawing{};

		std::atomic<const void*> g_jumpOutCtrl{ nullptr };
		std::atomic<float> g_jumpOutLeft{ 0.0f };
		constexpr float kJumpOutSpeed = 300.0f;
		constexpr float kJumpOutAirSpeed = 220.0f;
		constexpr float kJumpOutWindow = 0.35f;

		FnPlayerUpdate g_origPlayerUpdateLate{ nullptr };
		FnPlayerUpdate g_origPlayerUpdateLate2{ nullptr };
		std::atomic<float> g_lateTargetZ{ std::numeric_limits<float>::quiet_NaN() };
		std::atomic<float> g_lateBaseZ{ 0.0f };
		thread_local int t_lateDepth = 0;

		struct SurfaceHop
		{
			bool active{ false };
			float t{ 0.0f };
			float baseZ{ 0.0f };
			float height{ 0.0f };
			float duration{ 0.55f };
			int frame{ 0 };
			std::chrono::steady_clock::time_point started{};
			std::chrono::steady_clock::time_point lastAdvance{};
		};
		SurfaceHop g_hop;
		float g_hopCooldown{ 0.0f };
		std::atomic<float> g_hopBaseZ{ std::numeric_limits<float>::quiet_NaN() };
		using FnSwimDecisionSub = float (*)(RE::Actor*, float, RE::TESObjectCELL*);
		FnSwimDecisionSub g_origSwimDecisionSub{ nullptr };

		float HookedSwimDecisionSubmerge(RE::Actor* a_actor, float a_z, RE::TESObjectCELL* a_cell)
		{
			const float base = g_hopBaseZ.load(std::memory_order_relaxed);
			if (!std::isnan(base)) {
				auto* pc = RE::PlayerCharacter::GetSingleton();
				if (pc && a_actor == pc) {
					const float lift = pc->GetPositionZ() - base;
					if (lift > 0.0f) a_z -= lift;
				}
			}
			return g_origSwimDecisionSub(a_actor, a_z, a_cell);
		}

		void SwimPhysicsUpdate(RE::bhkCharacterStateSwimming* state, RE::hkpCharacterContext& context,
			const RE::hkpCharacterInput& input, RE::hkpCharacterOutput& output)
		{
			if (const void* jo = g_jumpOutCtrl.load(); jo && g_jumpOutLeft.load() > 0.0f &&
				reinterpret_cast<std::uintptr_t>(jo) + offsetof(RE::bhkCharacterController, context) == reinterpret_cast<std::uintptr_t>(&context)) {
				g_originalSwimUpdate(state, context, input, output);
				output.velocity.quad.m128_f32[2] = kJumpOutSpeed * RE::bhkWorld::GetWorldScale();
				return;
			}
			auto* ctrl = g_depthController.load();
			const float speed = g_depthSpeed.load();
			const bool active = ctrl && reinterpret_cast<std::uintptr_t>(ctrl) +
				offsetof(RE::bhkCharacterController, context) == reinterpret_cast<std::uintptr_t>(&context);
			if (active && speed < 0.0f && !g_depthFloorBlocked.load()) {
				ctrl->flags.reset(RE::CHARACTER_FLAGS::kSwimAtWaterSurface);
			}
			g_originalSwimUpdate(state, context, input, output);
			if (active) {
				if (speed < 0.0f && g_depthFloorBlocked.load()) {
					output.velocity.quad.m128_f32[2] = std::max(0.0f, output.velocity.quad.m128_f32[2]);
				} else {
					output.velocity.quad.m128_f32[2] = speed;
				}
				g_depthSteps.fetch_add(1, std::memory_order_relaxed);
			}
		}

		float Submerge(RE::Actor* a_actor, float a_noCell = 0.0f)
		{
			auto* cell = a_actor ? a_actor->GetParentCell() : nullptr;
			if (!cell) return a_noCell;
			using FnGetSub = float (*)(RE::Actor*, float, RE::TESObjectCELL*);
			static REL::Relocation<FnGetSub> getSub{ Offsets::GetSubmergeLevel };
			return getSub(a_actor, a_actor->GetPosition().z, cell);
		}

		bool GraphBool(RE::Actor* a_actor, const char* a_name)
		{
			bool v = false;
			a_actor->GetGraphVariableBool(a_name, v);
			return v;
		}

		bool SwitchActive()
		{
			const auto& cfg = GetConfig();
			return g_svimexPresent && cfg.enabled && cfg.svimexCombatSwitch && GetExternalMods().hasSvimex;
		}

		bool SvimexDriving()
		{
			return SwitchActive() && g_switch.mode == SwitchMode::kSwim;
		}

		bool DirectDiveOn()
		{
			const auto& c = GetConfig();
			return c.enabled && c.swimDepthKeys && c.svimexDirectDive && GetExternalMods().hasSvimex;
		}

		using FnNotifyGraph = bool (*)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&);
		FnNotifyGraph g_origNotifyGraph{ nullptr };
		std::atomic<unsigned> g_droppedSubmerge{ 0 };

		bool HookedNotifyGraph(RE::IAnimationGraphManagerHolder* a_this, const RE::BSFixedString& a_event)
		{
			static const auto* kSubmerge = new RE::BSFixedString("Svimex_Submerge");
			if (a_event == *kSubmerge && DirectDiveOn()) {
				g_droppedSubmerge.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			if (Blocking::ShouldDropPlayerBlockReaction(a_event.c_str())) return false;
			if (BeastCombat::ShouldDropGraphEvent(a_event.c_str())) return false;
			const bool accepted = BeastMoves::Notify(g_origNotifyGraph, a_this, a_event);
			BeastJump::NoteGraphEvent(a_event.c_str(), accepted);
			return accepted;
		}

		const char* SwitchModeName(SwitchMode a_mode)
		{
			switch (a_mode) {
			case SwitchMode::kSwim:
				return "svimex-swim";
			case SwitchMode::kGround:
				return "ground";
			default:
				return "none";
			}
		}

		void SwitchReset(const char* a_why)
		{
			const bool fp = g_switch.lastFirstPerson;
			const int flips = g_switch.swimFlips;
			g_switch = SwitchState{};
			g_switch.lastFirstPerson = fp;
			g_switch.swimFlips = flips;
			if (GetConfig().logDiagnostics) {
				logger::info("Svimex switch: state reset ({})", a_why);
			}
		}

		void SwitchSend(RE::PlayerCharacter* a_player, const char* a_event, const char* a_why)
		{
			const bool ok = a_player->NotifyAnimationGraph(a_event);
			if (GetConfig().logDiagnostics) {
				logger::info("Svimex switch: {} -> {} ({})", a_event, ok ? "accepted" : "not accepted", a_why);
			}
		}

		bool CanEnterSwim(RE::PlayerCharacter* a_player)
		{
			auto* st = a_player->AsActorState();
			if (!st || a_player->IsDead()) return false;
			if (st->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive) return false;
			if (st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) return false;
			if (st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) return false;
			if (a_player->IsOnMount() || a_player->IsInKillMove()) return false;
			return HasHumanBody(a_player);
		}

		void OnSneakPressedInWater()
		{
			if (!SwitchActive()) return;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* st = player ? player->AsActorState() : nullptr;
			if (!st || !player->Get3D()) return;
			const float sub = Submerge(player);
			if (sub <= 0.0f) return;

			const auto& cfg = GetConfig();
			const bool engineSwim = st->IsSwimming();
			const bool sheathed = st->GetWeaponState() == RE::WEAPON_STATE::kSheathed;
			if (cfg.logDiagnostics) {
				auto* ctrl = player->GetCharController();
				logger::info(
					"Svimex switch: Sneak pressed in water: engineSwim={} mode={} swimTime={:.2f} dryTime={:.2f} submerge={:.2f} "
					"sheathed={} combatLatch={} ctrlState={} inEnterState={} wantSubmerge={} swimFlips={}",
					engineSwim, SwitchModeName(g_switch.mode), g_switch.swimTime, g_switch.dryTime, sub, sheathed,
					g_switch.combatLatch, ctrl ? static_cast<int>(ctrl->context.currentState) : -1,
					GraphBool(player, "bSvimex_InEnterState"), GraphBool(player, "bSvimex_WantSubmerge"), g_switch.swimFlips);
			}
			if (DirectDiveOn() && g_origNotifyGraph) {
				if (cfg.logDiagnostics) logger::info("  -> direct dive (Svimex_Submerge dropped, no SwimStart)");
				return;
			}
			if (!cfg.svimexDiveAssist) return;
			if (!engineSwim) {
				if (cfg.logDiagnostics) {
					logger::info("  -> no dive: the game says you are standing, not swimming (water shallower than swim depth here)");
				}
				return;
			}
			if (!sheathed || g_switch.combatLatch) return;
			if (sub >= 0.95f) return;
			if (g_switch.mode != SwitchMode::kSwim) {
				if (!CanEnterSwim(player)) return;
				SwitchSend(player, "SwimStart", "Sneak pressed in water (dive)");
				g_switch.mode = SwitchMode::kSwim;
			}
			g_switch.diveQueued = true;
			g_switch.diveAge = 0.0f;
			g_switch.diveLastSend = -1.0f;
			g_switch.diveSends = 0;
		}

		void UpdateQueuedDive(RE::PlayerCharacter* a_player, bool a_engineSwim, float a_dt)
		{
			if (!g_switch.diveQueued) return;
			const auto& cfg = GetConfig();
			g_switch.diveAge += a_dt;
			const bool want = GraphBool(a_player, "bSvimex_WantSubmerge");
			const float sub = Submerge(a_player);
			if (want || sub >= 0.95f) {
				if (cfg.logDiagnostics) {
					logger::info("  -> dive started after {:.2f} s ({} resend(s), submerge {:.2f})", g_switch.diveAge, g_switch.diveSends, sub);
				}
				g_switch.diveQueued = false;
				return;
			}
			const char* drop = nullptr;
			if (g_switch.mode != SwitchMode::kSwim) {
				drop = "swim state was stopped";
			} else if (!a_engineSwim) {
				drop = "the game stopped swimming (touched bottom?)";
			} else if (g_switch.diveAge > cfg.svimexDiveWindow) {
				drop = "the graph never took the dive event";
			}
			if (drop) {
				if (cfg.logDiagnostics) {
					logger::info("  -> dive dropped after {:.2f} s: {} (submerge {:.2f}, inEnterState={})", g_switch.diveAge, drop, sub,
						GraphBool(a_player, "bSvimex_InEnterState"));
				}
				g_switch.diveQueued = false;
				return;
			}

			if (g_switch.diveAge >= 0.05f && !GraphBool(a_player, "bSvimex_InEnterState") &&
				(g_switch.diveLastSend < 0.0f || g_switch.diveAge - g_switch.diveLastSend >= 0.2f)) {
				g_switch.diveLastSend = g_switch.diveAge;
				++g_switch.diveSends;
				SwitchSend(a_player, "Svimex_Submerge", "queued Sneak press");
			}
		}

		float SwimFloorDistance(RE::PlayerCharacter* player, float maxDist);

		float ShoreRiseAhead(RE::PlayerCharacter* player, float aheadDist, float& outDist)
		{
			outDist = 0.0f;
			auto* cell = player ? player->GetParentCell() : nullptr;
			auto* world = cell ? cell->GetbhkWorld() : nullptr;
			auto* ctrl = player ? player->GetCharController() : nullptr;
			if (!world || !ctrl) return -1.0f;
			const float scale = RE::bhkWorld::GetWorldScale();
			RE::hkVector4 v{};
			ctrl->GetLinearVelocityImpl(v);
			float dx = v.quad.m128_f32[0] / scale, dy = v.quad.m128_f32[1] / scale;
			const float speed = std::hypot(dx, dy);
			if (speed < 30.0f) return -1.0f;
			dx /= speed;
			dy /= speed;
			constexpr float kTop = 130.0f;
			constexpr float kBottom = 20.0f;
			const auto pos = player->GetPosition();
			const float ax = pos.x + dx * aheadDist, ay = pos.y + dy * aheadDist;
			RE::bhkPickData pick;
			pick.rayInput.from = RE::hkVector4(ax * scale, ay * scale, (pos.z + kTop) * scale, 0.0f);
			pick.rayInput.to = RE::hkVector4(ax * scale, ay * scale, (pos.z - kBottom) * scale, 0.0f);
			RE::CFilter filter{};
			player->GetCollisionFilterInfo(filter);
			pick.rayInput.filterInfo.filter = (filter.filter & 0xFFFF0000u) | static_cast<std::uint32_t>(RE::COL_LAYER::kBiped);
			{
				RE::BSReadLockGuard lock(world->worldLock);
				world->PickObject(pick);
			}
			if (!pick.rayOutput.HasHit()) return -1.0f;
			outDist = aheadDist;
			return kTop - pick.rayOutput.hitFraction * (kTop + kBottom);
		}

		void UpdateSwitch(RE::PlayerCharacter* a_player, float a_delta)
		{
			if (!SwitchActive()) {
				if (g_switch.mode == SwitchMode::kSwim && a_player) {
					SwitchSend(a_player, "SwimStop", "switch turned off");
				}
				if (g_switch.mode != SwitchMode::kUnknown || g_switch.combatLatch || g_switch.diveQueued) {
					SwitchReset("switch turned off");
				}
				return;
			}
			auto* st = a_player ? a_player->AsActorState() : nullptr;
			if (!st) return;
			const auto& cfg = GetConfig();
			const float dt = std::clamp(a_delta, 0.0f, 0.25f);

			const bool engineSwim = st->IsSwimming();
			if (engineSwim != g_switch.lastEngineSwim) {
				g_switch.lastEngineSwim = engineSwim;
				if (g_switch.mode != SwitchMode::kUnknown) {
					++g_switch.swimFlips;
					if (cfg.logDiagnostics && g_switch.swimFlips <= 30) {
						logger::info("Svimex switch: engine swim flag -> {} (submerge {:.2f}, mode {}, flip #{})", engineSwim,
							Submerge(a_player), SwitchModeName(g_switch.mode), g_switch.swimFlips);
					}
				}
			}
			if (engineSwim) {
				g_switch.swimTime += dt;
				g_switch.dryTime = 0.0f;
			} else {
				g_switch.dryTime += dt;
				g_switch.swimTime = 0.0f;
			}

			{
				const float subNow = Submerge(a_player);
				auto* ctrl = a_player->GetCharController();
				const bool support = ctrl && ctrl->flags.any(RE::CHARACTER_FLAGS::kSupport);
				float shoreDist = 0.0f;
				const bool hopping = g_hop.active;
				const bool probeShore = !hopping && (g_switch.mode == SwitchMode::kSwim || g_shoreHold) && subNow < 0.85f && !g_switch.diveQueued;
				const float rise = probeShore ? ShoreRiseAhead(a_player, 64.0f, shoreDist) : -1.0f;

				const float floorBelow = rise >= 60.0f ? SwimFloorDistance(a_player, 120.0f) : -1.0f;
				const bool shoreAhead = rise >= 60.0f && floorBelow >= 0.0f && floorBelow <= 90.0f;
				const bool stood = !engineSwim && g_switch.mode == SwitchMode::kSwim;
				const bool onLand = !hopping && (subNow <= 0.05f || (subNow < 0.30f && support) || stood || shoreAhead);
				g_switch.landTime = onLand ? g_switch.landTime + dt : 0.0f;
				if (g_switch.landTime >= 0.06f && g_switch.mode == SwitchMode::kSwim) {
					const char* why = shoreAhead ? "shore slope ahead" : stood ? "the game stood the player up" : "on land";
					if (cfg.logDiagnostics) {
						logger::info("Svimex switch: swim exit ({}): submerge {:.2f}, ground ahead {:.0f} over the feet at {:.0f} units, "
									 "floor below {:.0f}, support={} engineSwim={}", why, subNow, rise, shoreDist, floorBelow, support, engineSwim);
					}
					SwitchSend(a_player, "SwimStop", why);
					SwitchReset(why);
					g_landHold = true;
					g_shoreHold = shoreAhead && engineSwim;
					return;
				}
				if (subNow >= 0.55f) g_landHold = false;

				static float s_floatTime = 0.0f;
				s_floatTime = (engineSwim && !support) ? s_floatTime + dt : 0.0f;
				if (s_floatTime >= 0.3f) g_landHold = false;

				static float s_clearTime = 0.0f;
				s_clearTime = (g_shoreHold && engineSwim && !shoreAhead) ? s_clearTime + dt : 0.0f;
				if (s_clearTime >= 0.4f || !engineSwim || subNow <= 0.05f) g_shoreHold = false;
			}

			if (g_switch.dryTime >= cfg.svimexExitDelay) {
				if (g_switch.mode == SwitchMode::kSwim) {
					SwitchSend(a_player, "SwimStop", "left the water");
				}
				if (g_switch.mode != SwitchMode::kUnknown || g_switch.combatLatch || g_switch.diveQueued) {
					SwitchReset(Submerge(a_player) > 0.0f ? "game stopped swimming, still in water" : "out of water");
				}
				if (g_switch.swimFlips != 0 && Submerge(a_player) <= 0.0f) {
					g_switch.swimFlips = 0;
				}
				return;
			}
			UpdateQueuedDive(a_player, engineSwim, dt);
			if (g_switch.swimTime < cfg.svimexEnterDelay) {
				return;
			}

			const bool sheathed = st->GetWeaponState() == RE::WEAPON_STATE::kSheathed;

			if (g_switch.combatLatch) {
				g_switch.latchAge += dt;
				if (!sheathed) {
					g_switch.sawDrawn = true;
					g_switch.sheathedTime = 0.0f;
				} else {
					g_switch.sheathedTime += dt;
				}
				const bool resheathed = g_switch.sawDrawn && sheathed && g_switch.sheathedTime >= 0.3f;
				const bool drawNeverHappened = !g_switch.sawDrawn && g_switch.latchAge >= 2.0f;
				if (resheathed || drawNeverHappened) {
					g_switch.combatLatch = false;
					if (cfg.logDiagnostics) {
						logger::info("Svimex switch: combat latch released ({})", resheathed ? "weapon sheathed" : "no draw followed the press");
					}
				}
			} else if (!sheathed) {
				g_switch.combatLatch = true;
				g_switch.sawDrawn = true;
				g_switch.latchAge = 0.0f;
				g_switch.sheathedTime = 0.0f;
			}

			auto* camera = RE::PlayerCamera::GetSingleton();
			const bool firstPerson = camera && camera->IsInFirstPerson();
			const bool povChanged = firstPerson != g_switch.lastFirstPerson;
			g_switch.lastFirstPerson = firstPerson;

			const bool wantSwim = !g_switch.combatLatch && sheathed;
			if (wantSwim) {
				if ((g_switch.mode != SwitchMode::kSwim || povChanged) && CanEnterSwim(a_player) &&
					(g_switch.mode == SwitchMode::kSwim || (!g_landHold && !g_shoreHold && Submerge(a_player) >= 0.45f))) {
					SwitchSend(a_player, "SwimStart", g_switch.mode == SwitchMode::kSwim ? "camera view changed" : "swimming with weapons sheathed");
					g_switch.mode = SwitchMode::kSwim;
				}
			} else if (g_switch.mode == SwitchMode::kSwim) {
				SwitchSend(a_player, "SwimStop", "weapon out");
				g_switch.mode = SwitchMode::kGround;
			} else if (g_switch.mode == SwitchMode::kUnknown) {
				g_switch.mode = SwitchMode::kGround;
			}
		}

		void ExecuteNativeRightHandWeaponDraw(RE::PlayerCharacter* pc)
		{
			if (!pc) return;
			REL::Relocation<std::uintptr_t*> vtbl{ RE::VTABLE_RightHandWeaponDrawHandler[0] };
			const std::uintptr_t* vptr = vtbl.get();
			if (!vptr || !vptr[1]) return;
			using FnExecute = bool (*)(const void*, RE::Actor*, const RE::BSFixedString&);
			const auto execute = reinterpret_cast<FnExecute>(vptr[1]);
			const void* fakeHandler = &vptr;
			const RE::BSFixedString emptyParam{};
			execute(fakeHandler, pc, emptyParam);
		}

		const char* GetRightHandSheathNodeName(const RE::TESObjectWEAP* weap)
		{
			if (!weap) return nullptr;
			if (weap->IsOneHandedSword()) return "WeaponSword";
			if (weap->IsOneHandedDagger()) return "WeaponDagger";
			if (weap->IsOneHandedAxe()) return "WeaponAxe";
			if (weap->IsOneHandedMace()) return "WeaponMace";
			if (weap->IsTwoHandedSword() || weap->IsTwoHandedAxe()) return "WeaponBack";
			if (weap->IsBow() || weap->IsCrossbow()) return "WeaponBow";
			return nullptr;
		}

		void SetSubtreeCulled(RE::NiAVObject* obj, bool culled)
		{
			if (!obj) return;
			obj->SetAppCulled(culled);
			if (auto* node = obj->AsNode()) {
				for (auto& child : node->GetChildren()) {
					if (child) SetSubtreeCulled(child.get(), culled);
				}
			}
		}

		bool IsInSubtree(const RE::NiAVObject* obj, const RE::NiNode* ancestor)
		{
			if (!obj || !ancestor) return false;
			for (const RE::NiAVObject* cur = obj; cur; cur = cur->parent) {
				if (cur == ancestor) return true;
			}
			return false;
		}

		bool IsHandSlot(unsigned slot, bool leftHand)
		{
			return leftHand ? slot < RE::BIPED_OBJECTS::kEditorTotal : slot >= RE::BIPED_OBJECTS::kEditorTotal;
		}

		RE::NiPointer<RE::NiAVObject> FindHandClone(RE::BipedAnim* biped, const RE::TESForm* item, bool leftHand)
		{
			if (!biped || !item) return nullptr;
			for (unsigned slot = 0; slot < RE::BIPED_OBJECTS::kTotal; ++slot) {
				auto& part = biped->objects[slot];
				if (part.item == item && part.partClone && IsHandSlot(slot, leftHand)) return part.partClone;
			}
			return nullptr;
		}

		RE::NiNode* FindNode(RE::NiNode* root, const RE::BSFixedString& name)
		{
			auto* obj = root ? root->GetObjectByName(name) : nullptr;
			return obj ? obj->AsNode() : nullptr;
		}

		RE::NiNode* PlayerRootNode(RE::PlayerCharacter* pc, bool firstPerson)
		{
			RE::NiAVObject* obj = pc->Get3D1(firstPerson);
			const auto& biped = pc->GetBiped(firstPerson);
			if (!obj && biped) obj = biped->root;
			return obj ? obj->AsNode() : nullptr;
		}

		bool IsScabbard(const RE::NiAVObject* obj)
		{
			static const auto& s_scb = *new RE::BSFixedString("Scb");
			return obj && obj->name == s_scb;
		}

		bool ReturnScabbard(RE::NiNode* weaponNode, RE::NiNode* sheathNode, RE::NiAVObject* weaponClone, bool firstPerson)
		{
			if (!weaponNode || !weaponClone || (!firstPerson && !sheathNode)) return false;
			std::vector<RE::NiPointer<RE::NiAVObject>> stray;
			for (auto& ch : weaponNode->GetChildren()) {
				if (ch && ch.get() != weaponClone && IsScabbard(ch.get())) stray.push_back(ch);
			}
			if (stray.empty()) return false;
			const RE::NiPointer<RE::NiAVObject> weapon{ weaponClone };
			const bool out = !firstPerson && weapon->parent == weaponNode;
			if (!firstPerson && !out && weapon->parent != sheathNode) return false;
			if (out) sheathNode->AttachChild(weapon.get(), true);
			for (auto& scabbard : stray) {
				bool have = firstPerson;
				if (!firstPerson) {
					for (auto& ch : sheathNode->GetChildren()) {
						if (IsScabbard(ch.get())) have = true;
					}
				}
				if (have) weaponNode->DetachChild(scabbard.get());
				else sheathNode->AttachChild(scabbard.get(), true);
			}
			if (out) weaponNode->AttachChild(weapon.get(), true);
			RE::NiUpdateData ud{};
			weaponNode->Update(ud);
			if (sheathNode) sheathNode->Update(ud);
			if (GetConfig().logDiagnostics) {
				static std::atomic_int s_lines{ 0 };
				if (s_lines.fetch_add(1) < 40) {
					logger::info("Swim weapon: scabbard found in the {} hand, {} (weapon {}, sheath node {})", firstPerson ? "first-person" : "third-person",
						firstPerson ? "removed" : "put back on the sheath node", out ? "stays in the hand" : "in its sheath",
						sheathNode ? sheathNode->name.c_str() : "none");
				}
			}
			return true;
		}

		RE::NiNode* DrawnWeaponNode(const RE::TESObjectWEAP* weap, RE::NiNode* weaponNode, RE::NiNode* shieldNode)
		{
			return weap && weap->IsBow() ? shieldNode : weaponNode;
		}

		void SyncSwimWeaponNodes(RE::PlayerCharacter* pc, RE::TESForm* right, RE::TESForm* left, bool wantInHands)
		{
			if (!pc) return;
			auto* names = RE::FixedStrings::GetSingleton();
			if (!names) return;
			auto* rightWeap = right ? right->As<RE::TESObjectWEAP>() : nullptr;
			auto* leftWeap = left ? left->As<RE::TESObjectWEAP>() : nullptr;

			if (leftWeap && (leftWeap->IsBow() || leftWeap->IsCrossbow())) leftWeap = nullptr;
			auto* leftShield = (left && left->As<RE::TESObjectARMO>() && left->As<RE::TESObjectARMO>()->IsShield())
				? left->As<RE::TESObjectARMO>()
				: nullptr;
			const char* rightSheathName = GetRightHandSheathNodeName(rightWeap);

			for (const bool firstPerson : { false, true }) {
				auto* root = PlayerRootNode(pc, firstPerson);
				if (!root) continue;
				const auto biped = pc->GetBiped(firstPerson);
				auto* weaponNode = FindNode(root, names->weapon);
				auto* shieldNode = FindNode(root, names->shield);
				auto* sheathNode = rightSheathName ? FindNode(root, rightSheathName) : nullptr;
				auto* handNode = DrawnWeaponNode(rightWeap, weaponNode, shieldNode);
				const auto rightClone = rightWeap ? FindHandClone(biped.get(), right, false) : nullptr;
				const auto leftClone = (leftWeap || leftShield) ? FindHandClone(biped.get(), left, true) : nullptr;

				bool changed = false;
				if (wantInHands) {
					if (rightWeap && handNode) {
						ReturnScabbard(handNode, sheathNode, rightClone.get(), firstPerson);
						if (rightClone) {
							if (!IsInSubtree(rightClone.get(), handNode)) {
								handNode->AttachChild(rightClone.get(), true);
								changed = true;
							}
						} else if (sheathNode && !sheathNode->GetChildren().empty()) {
							const RE::NiPointer<RE::NiAVObject> first = *sheathNode->GetChildren().begin();
							if (first && !IsScabbard(first.get())) {
								handNode->AttachChild(first.get(), true);
								changed = true;
							}
						}
						SetSubtreeCulled(handNode, false);
						if (weaponNode && weaponNode != handNode) weaponNode->SetAppCulled(false);
					}

					if ((leftWeap || leftShield) && shieldNode) {
						if (leftClone && !IsInSubtree(leftClone.get(), shieldNode)) {
							shieldNode->AttachChild(leftClone.get(), true);
							changed = true;
						}
						SetSubtreeCulled(shieldNode, false);
					}

					if (changed) {
						RE::NiUpdateData ud{};
						if (weaponNode) weaponNode->Update(ud);
						if (shieldNode) shieldNode->Update(ud);
						if (sheathNode) sheathNode->Update(ud);
						if (!firstPerson && GetConfig().logDiagnostics) {
							static std::atomic_bool s_loggedSwimAttach{ false };
							if (!s_loggedSwimAttach.exchange(true)) {
								logger::info("Attached 3rd-person weapon to hand bone while swimming (sheath={}, hand node {})",
									rightSheathName ? rightSheathName : "none", handNode ? handNode->name.c_str() : "none");
							}
						}
					}
				} else {
					if (rightWeap && !rightWeap->IsStaff() && handNode && sheathNode) {
						ReturnScabbard(handNode, sheathNode, rightClone.get(), firstPerson);
						if (rightClone && IsInSubtree(rightClone.get(), handNode)) {
							sheathNode->AttachChild(rightClone.get(), true);
							changed = true;
						}
					} else if (rightWeap && rightWeap->IsStaff() && rightClone) {
						rightClone->SetAppCulled(true);
					}
					if ((leftWeap || leftShield) && shieldNode) {
						for (auto& ch : shieldNode->GetChildren()) {
							if (ch) ch->SetAppCulled(true);
						}
					}
					if (changed) {
						RE::NiUpdateData ud{};
						if (handNode) handNode->Update(ud);
						if (sheathNode) sheathNode->Update(ud);
					}
				}
			}
		}

		const char* BowPlace(const RE::NiAVObject* clone, const RE::FixedStrings& names)
		{
			if (!clone->parent) return "attached to nothing";
			for (const RE::NiNode* cur = clone->parent; cur; cur = cur->parent) {
				if (cur->name == names.shield) return "left hand";
				if (cur->name == names.weapon) return "right hand";
				if (cur->name == names.weaponBow) return "on the back";
			}
			return "elsewhere";
		}

		std::string DescribeBow(const RE::NiAVObject* clone, const RE::FixedStrings& names)
		{
			int hidden = 0;
			for (const RE::NiAVObject* cur = clone; cur; cur = cur->parent) hidden += cur->GetAppCulled() ? 1 : 0;
			return fmt::format("{} (hidden nodes {}, scale {:.2f})", BowPlace(clone, names), hidden, clone->world.scale);
		}

		void KeepBowInHand(RE::PlayerCharacter* pc)
		{
			struct Watch
			{
				const RE::NiAVObject* clone{ nullptr };
				std::chrono::steady_clock::time_point ok{}, fixed{}, seen{};
				bool toldHidden{ false };
			};
			static Watch s_watch[2];
			auto* names = RE::FixedStrings::GetSingleton();
			auto* st = pc->AsActorState();
			auto* obj = pc->GetEquippedObject(false);
			auto* bow = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
			if (!names || !st || !bow || !bow->IsBow() || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn || pc->IsDead()) {
				s_watch[0] = s_watch[1] = {};
				return;
			}
			const auto now = std::chrono::steady_clock::now();
			for (const bool firstPerson : { false, true }) {
				auto& w = s_watch[firstPerson ? 1 : 0];
				const auto biped = pc->GetBiped(firstPerson);
				const auto clone = FindHandClone(biped.get(), obj, false);
				if (!clone || clone.get() != w.clone) {
					w = {};
					w.clone = clone.get();
					w.ok = w.seen = now;
					continue;
				}
				const std::string_view place = BowPlace(clone.get(), *names);
				const bool lost = place == "attached to nothing" || place == "right hand";
				if (!lost) {
					w.ok = now;
					bool hidden = clone->world.scale < 0.1f;
					for (const RE::NiAVObject* cur = clone.get(); cur && !hidden; cur = cur->parent) hidden = cur->GetAppCulled();
					if (!hidden) {
						w.seen = now;
						w.toldHidden = false;
					} else if (!firstPerson && !w.toldHidden && now - w.seen > 300ms && GetConfig().logDiagnostics && pc->Is3DLoaded()) {
						w.toldHidden = true;
						const auto* cam = RE::PlayerCamera::GetSingleton();
						static int s_logs = 0;
						if (!(cam && cam->IsInFirstPerson()) && s_logs++ < 20) logger::info("Bow watch: drawn but not shown for 0.3 s: {}", DescribeBow(clone.get(), *names));
					}
					continue;
				}
				if (now - w.ok < 100ms || now - w.fixed < 1s) continue;
				auto* root = PlayerRootNode(pc, firstPerson);
				auto* shieldNode = FindNode(root, names->shield);
				if (!shieldNode) continue;
				if (GetConfig().logDiagnostics) {
					static int s_logs = 0;
					if (s_logs++ < 40) logger::info("Bow watch: the drawn bow was {} in {} person, back in the left hand", DescribeBow(clone.get(), *names), firstPerson ? "first" : "third");
				}
				shieldNode->AttachChild(clone.get(), true);
				RE::NiUpdateData ud{};
				shieldNode->Update(ud);
				w.ok = w.fixed = w.seen = now;
			}
		}

		void RestoreWeaponOnLand(RE::PlayerCharacter* pc, bool a_left)
		{
			static std::chrono::steady_clock::time_point s_next{};
			const auto now = std::chrono::steady_clock::now();
			if (!a_left && now < s_next) return;
			s_next = now + 1s;
			auto* names = RE::FixedStrings::GetSingleton();
			auto* st = pc->AsActorState();
			auto* right = pc->GetEquippedObject(false);
			auto* left = pc->GetEquippedObject(true);
			auto* rightWeap = right ? right->As<RE::TESObjectWEAP>() : nullptr;
			auto* leftArmor = left ? left->As<RE::TESObjectARMO>() : nullptr;
			const char* sheathName = GetRightHandSheathNodeName(rightWeap);
			if (!names || !st || (!sheathName && !leftArmor)) return;
			const bool sheathed = st->GetWeaponState() == RE::WEAPON_STATE::kSheathed;
			for (const bool firstPerson : { false, true }) {
				auto* root = PlayerRootNode(pc, firstPerson);
				if (!root) continue;
				const auto biped = pc->GetBiped(firstPerson);
				if (sheathName) {
					auto* weaponNode = DrawnWeaponNode(rightWeap, FindNode(root, names->weapon), FindNode(root, names->shield));
					auto* sheathNode = FindNode(root, sheathName);
					const auto clone = FindHandClone(biped.get(), right, false);
					ReturnScabbard(weaponNode, sheathNode, clone.get(), firstPerson);
					if (a_left && sheathed && clone && sheathNode && weaponNode && clone->parent == weaponNode) {
						sheathNode->AttachChild(clone.get(), true);
						RE::NiUpdateData ud{};
						weaponNode->Update(ud);
						sheathNode->Update(ud);
						if (GetConfig().logDiagnostics) logger::info("Swim weapon: out of the water with nothing drawn, weapon back in its sheath");
					}
				}
				if (a_left && leftArmor && leftArmor->IsShield()) {
					if (const auto shield = FindHandClone(biped.get(), left, true)) shield->SetAppCulled(false);
				}
			}
		}

		void LogSwimWeaponState(RE::PlayerCharacter* pc, const char* where)
		{
			if (!GetConfig().logDiagnostics || !pc) return;
			static auto s_next = std::chrono::steady_clock::time_point{};
			static int s_count = 0;
			const auto now = std::chrono::steady_clock::now();
			if (now < s_next || s_count >= 240) return;
			s_next = now + std::chrono::seconds(1);
			++s_count;
			auto* right = pc->GetEquippedObject(false);
			auto* st = pc->AsActorState();
			const auto biped = pc->GetBiped(false);
			std::string clones;
			if (biped && right) {
				for (unsigned slot = 0; slot < RE::BIPED_OBJECTS::kTotal; ++slot) {
					auto& part = biped->objects[slot];
					if (part.item != right) continue;
					std::string chain;
					int hiddenUp = 0;
					for (const RE::NiAVObject* cur = part.partClone.get(); cur && chain.size() < 120; cur = cur->parent) {
						if (cur->GetAppCulled()) ++hiddenUp;
						if (cur != part.partClone.get()) chain += std::string(cur->name.c_str() ? cur->name.c_str() : "?") + "<";
						if (chain.size() > 60) break;
					}
					clones += fmt::format("[slot {} clone={} parent chain {} hiddenUp={}] ", slot, part.partClone ? "yes" : "NONE", chain, hiddenUp);
				}
			}
			logger::info("Swim weapon ({}): state={} sprint={} intent={} right={} {}", where,
				st ? static_cast<int>(st->GetWeaponState()) : -1, st && st->IsSprinting(), g_swimWeaponIntent.value_or(false),
				right ? right->GetName() : "none", clones.empty() ? "no biped part for it" : clones);
		}

		void UpdateSwimWeapon(RE::PlayerCharacter* pc, bool swimming)
		{
			auto* actorState = pc ? pc->AsActorState() : nullptr;
			if (!actorState) return;
			if (swimming) LogSwimWeaponState(pc, "update");
			else KeepBowInHand(pc);
			const auto state = actorState->GetWeaponState();
			const bool drawing = state == RE::WEAPON_STATE::kDrawing || state == RE::WEAPON_STATE::kWantToDraw;
			const bool drawn = state == RE::WEAPON_STATE::kDrawn;
			if (!swimming) {
				RestoreWeaponOnLand(pc, g_swimWeaponIntent.has_value());
				g_drawnBeforeSwimming = drawing || drawn;
				g_wasSwimDrawnOrDrawing = drawing || drawn;
				g_swimWeaponIntent.reset();
				return;
			}

			if ((drawn || drawing) && !g_wasSwimDrawnOrDrawing) {
				g_swimWeaponIntent = true;
			}
			g_wasSwimDrawnOrDrawing = (drawn || drawing);
			if (!g_swimWeaponIntent) {
				g_swimWeaponIntent = g_drawnBeforeSwimming || drawn || drawing;
			}

			auto* avo = pc->AsActorValueOwner();
			if (avo && avo->GetActorValue(RE::ActorValue::kInvisibility) > 0.0f) return;

			auto* right = pc->GetEquippedObject(false);
			auto* left = pc->GetEquippedObject(true);
			const bool hasRightWeap = right && right->As<RE::TESObjectWEAP>();
			const bool hasLeftWeap = left && (left->As<RE::TESObjectWEAP>() || (left->As<RE::TESObjectARMO>() && left->As<RE::TESObjectARMO>()->IsShield()));
			if (!hasRightWeap && !hasLeftWeap) return;

			if (!*g_swimWeaponIntent) {
				if (!drawn && !drawing) {
					SyncSwimWeaponNodes(pc, right, left, false);
				}
				return;
			}

			const auto now = std::chrono::steady_clock::now();
			const auto savedSwim = actorState->actorState1.swimming;
			auto* ctrl = pc->GetCharController();
			const auto savedCtrlState = ctrl ? ctrl->context.currentState : RE::hkpCharacterStateType::kOnGround;

			if (!drawn && now >= g_lastSwimAttachRetry) {
				actorState->actorState1.swimming = 0;
				if (ctrl) ctrl->context.currentState = RE::hkpCharacterStateType::kOnGround;
				if (!drawing) {
					pc->DrawWeaponMagicHands(true);
				}
				ExecuteNativeRightHandWeaponDraw(pc);
				if (ctrl) ctrl->context.currentState = savedCtrlState;
				actorState->actorState1.swimming = savedSwim;
				g_lastSwimAttachRetry = now + 150ms;
			}

			SyncSwimWeaponNodes(pc, right, left, true);
		}

		std::mutex g_waterFormMutex;

		std::vector<RE::TESRace*> g_modifiedRaces;

		struct SavedIdleSuppression
		{
			RE::TESIdleForm* idle{ nullptr };
			RE::BSFixedString origEvent;
			std::vector<std::pair<RE::TESConditionItem*, float>> swimConds;
		};

		struct SavedIdleUnlock
		{
			RE::TESConditionItem* item{ nullptr };
			RE::CONDITION_ITEM_DATA::OpCode origOp{};
			float origVal{ 0.0f };
		};

		auto& g_suppressedIdles = *new std::vector<SavedIdleSuppression>();
		std::vector<SavedIdleUnlock> g_unlockedIdleConds;

		std::vector<RE::TESConditionItem*> g_addedNotSwimming;

		std::vector<RE::TESRace*> g_swimsRaces;
		bool g_idleRecordsCaptured{ false };

		RE::TESConditionItem* PrependNotSwimming(RE::TESCondition& a_cond)
		{
			auto* item = new RE::TESConditionItem();
			item->data.functionData.function = RE::FUNCTION_DATA::FunctionID::kIsSwimming;
			item->data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kLessThanOrEqualTo;
			item->data.comparisonValue.f = 1.0f;
			item->next = a_cond.head;
			a_cond.head = item;
			return item;
		}

		void CaptureWaterIdleRecordsOnce()
		{
			if (g_idleRecordsCaptured) return;
			g_idleRecordsCaptured = true;

			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) return;

			constexpr RE::FormID kSuppressBaseIds[] = {
				0x00052B8Bu,
				0x000FF09Au,
				0x0010E835u,
				0x00028AADu,
				0x00054B21u,
				0x00060034u,
				0x000C18EDu,
				0x000C2EE0u,
				0x000C2EE5u,
				0x000D23B3u,
				0x0010E3BCu,
			};
			for (const auto fid : kSuppressBaseIds) {
				if (auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(fid)) {
					SavedIdleSuppression s;
					s.idle = idle;
					s.origEvent = idle->animEventName;
					for (auto* item = idle->conditions.head; item; item = item->next) {
						if (item->data.functionData.function == RE::FUNCTION_DATA::FunctionID::kIsSwimming && !item->data.flags.global) {
							s.swimConds.emplace_back(item, item->data.comparisonValue.f);
						}
					}
					g_suppressedIdles.push_back(std::move(s));
				}
			}

			auto collectUnlock = [&](RE::TESIdleForm* idle) {
				if (!idle) return;
				for (auto* item = idle->conditions.head; item; item = item->next) {
					if (item->data.functionData.function == RE::FUNCTION_DATA::FunctionID::kIsSwimming &&
						!item->data.flags.global &&
						item->data.flags.opCode == RE::CONDITION_ITEM_DATA::OpCode::kEqualTo &&
						std::abs(item->data.comparisonValue.f) < 0.001f) {
						g_unlockedIdleConds.push_back({ item, item->data.flags.opCode, item->data.comparisonValue.f });
					}
				}
			};
			collectUnlock(RE::TESForm::LookupByID<RE::TESIdleForm>(0x00013211u));
			collectUnlock(RE::TESForm::LookupByID<RE::TESIdleForm>(0x00013216u));
			collectUnlock(dh->LookupForm<RE::TESIdleForm>(0x989u, "Update.esm"));
			collectUnlock(dh->LookupForm<RE::TESIdleForm>(0x98Eu, "Update.esm"));
			collectUnlock(dh->LookupForm<RE::TESIdleForm>(0x990u, "Update.esm"));
			collectUnlock(RE::TESForm::LookupByID<RE::TESIdleForm>(0x000C1975u));
			collectUnlock(RE::TESForm::LookupByID<RE::TESIdleForm>(0x000C1977u));
			collectUnlock(RE::TESForm::LookupByID<RE::TESIdleForm>(0x000CDD8Fu));
			collectUnlock(RE::TESForm::LookupByID<RE::TESIdleForm>(0x000CDD95u));
			collectUnlock(RE::TESForm::LookupByID<RE::TESIdleForm>(0x000CDD99u));

			for (const auto fid : { 0x000296E8u  , 0x0002F3F7u   }) {
				if (auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(fid)) {
					g_addedNotSwimming.push_back(PrependNotSwimming(idle->conditions));
				}
			}
			auto guardSpell = [&](RE::SpellItem* a_spell) {
				if (!a_spell) return;
				for (auto* effect : a_spell->effects) {
					if (effect) g_addedNotSwimming.push_back(PrependNotSwimming(effect->conditions));
				}
			};
			guardSpell(RE::TESForm::LookupByID<RE::SpellItem>(0x00013F3Au));
			guardSpell(RE::TESForm::LookupByID<RE::SpellItem>(0x000F3F0Au));
			guardSpell(RE::TESForm::LookupByID<RE::SpellItem>(0x0010CAAFu));
			guardSpell(dh->LookupForm<RE::SpellItem>(0x0200BCu, "Dragonborn.esm"));
			guardSpell(dh->LookupForm<RE::SpellItem>(0x0200BEu, "Dragonborn.esm"));
			guardSpell(dh->LookupForm<RE::SpellItem>(0x0200C1u, "Dragonborn.esm"));
		}

		struct RaceRef
		{
			RE::FormID id;
			const char* plugin;
		};
		constexpr RaceRef kSwimmingRaces[] = {
			{ 0x000D53u, "Skyrim.esm" },
			{ 0x0131EBu, "Skyrim.esm" },
			{ 0x0131F6u, "Skyrim.esm" },
			{ 0x0131F8u, "Skyrim.esm" },
			{ 0x0131FFu, "Skyrim.esm" },
			{ 0x013204u, "Skyrim.esm" },
			{ 0x013205u, "Skyrim.esm" },
			{ 0x013206u, "Skyrim.esm" },
			{ 0x013208u, "Skyrim.esm" },
			{ 0x04E507u, "Skyrim.esm" },
			{ 0x053477u, "Skyrim.esm" },
			{ 0x0A5601u, "Skyrim.esm" },
			{ 0x0B7998u, "Skyrim.esm" },
			{ 0x0B9FD7u, "Skyrim.esm" },
			{ 0x0F1182u, "Skyrim.esm" },
			{ 0x0F3903u, "Skyrim.esm" },
			{ 0x0F71DCu, "Skyrim.esm" },
			{ 0x014449u, "Dragonborn.esm" },
			{ 0x01B637u, "Dragonborn.esm" },
			{ 0x01FEB8u, "Dragonborn.esm" },
			{ 0x027483u, "Dragonborn.esm" },
			{ 0x027BFCu, "Dragonborn.esm" },
			{ 0x028580u, "Dragonborn.esm" },
			{ 0x02A6FDu, "Dragonborn.esm" },
			{ 0x03CECBu, "Dragonborn.esm" },
		};

		struct LedgeFallState
		{
			float airTime{ 0.0f };
			float groundTime{ 0.0f };
			float lastRay{ -1.0f };
			bool jumped{ false };
			bool sentFall{ false };
			bool watchLanding{ false };
			bool prevInJump{ false };
		} g_ledgeFall;

		float LedgeGroundDistance(RE::PlayerCharacter* player, float maxDist)
		{
			auto* cell = player ? player->GetParentCell() : nullptr;
			auto* world = cell ? cell->GetbhkWorld() : nullptr;
			if (!world) return -1.0f;

			constexpr float kStartAbove = 10.0f;
			const float scale = RE::bhkWorld::GetWorldScale();
			const auto pos = player->GetPosition();
			RE::bhkPickData pick;
			pick.rayInput.from = RE::hkVector4(pos.x * scale, pos.y * scale, (pos.z + kStartAbove) * scale, 0.0f);
			pick.rayInput.to = RE::hkVector4(pos.x * scale, pos.y * scale, (pos.z - maxDist) * scale, 0.0f);
			RE::CFilter filter{};
			player->GetCollisionFilterInfo(filter);
			pick.rayInput.filterInfo.filter = (filter.filter & 0xFFFF0000u) | static_cast<std::uint32_t>(RE::COL_LAYER::kLOS);
			{
				RE::BSReadLockGuard lock(world->worldLock);
				world->PickObject(pick);
			}
			if (!pick.rayOutput.HasHit()) return -1.0f;
			return pick.rayOutput.hitFraction * (maxDist + kStartAbove) - kStartAbove;
		}

		void UpdateEarlyLedgeFall(RE::PlayerCharacter* pc, float dt)
		{
			const auto& cfg = GetConfig();
			auto* st = pc ? pc->AsActorState() : nullptr;
			auto* ctrl = pc ? pc->GetCharController() : nullptr;
			const bool eligible = pc && st && ctrl && HasHumanBody(pc) &&
				!pc->IsDead() && pc->Get3D() && !pc->IsOnMount() && !pc->IsInKillMove() && !pc->IsAnimationDriven() &&
				!st->IsSwimming() && !st->IsFlying() && !SvimexDriving() &&
				st->GetLifeState() == RE::ACTOR_LIFE_STATE::kAlive &&
				st->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal &&
				st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal;
			if (!cfg.enabled || !cfg.earlyLedgeFall || !PlainJumps::Animations() || !eligible) {
				g_ledgeFall = LedgeFallState{};
				return;
			}

			const float step = std::clamp(dt, 0.0f, 0.25f);
			const auto cstate = ctrl->context.currentState;
			const bool supported = ctrl->flags.any(RE::CHARACTER_FLAGS::kSupport);
			const bool airborne = !supported && (cstate == RE::hkpCharacterStateType::kInAir || cstate == RE::hkpCharacterStateType::kJumping);

			if (!airborne) {
				{
					bool inJumpNow = false;
					pc->GetGraphVariableBool("bInJumpState", inJumpNow);
					g_ledgeFall.prevInJump = inJumpNow;
				}
				if (g_ledgeFall.airTime > 0.0f) {
					g_ledgeFall.watchLanding = g_ledgeFall.sentFall;
					g_ledgeFall.groundTime = 0.0f;
					g_ledgeFall.airTime = 0.0f;
					g_ledgeFall.lastRay = -1.0f;
					g_ledgeFall.jumped = false;
					g_ledgeFall.sentFall = false;
				}
				if (g_ledgeFall.watchLanding) {
					g_ledgeFall.groundTime += step;
					if (g_ledgeFall.groundTime >= 0.70f) {
						g_ledgeFall.watchLanding = false;
						bool inJump = false;
						pc->GetGraphVariableBool("bInJumpState", inJump);
						if (inJump) {
							pc->NotifyAnimationGraph("JumpLand");
						}
					}
				}
				return;
			}

			g_ledgeFall.airTime += step;
			g_ledgeFall.watchLanding = false;
			if (cstate == RE::hkpCharacterStateType::kJumping || ctrl->flags.any(RE::CHARACTER_FLAGS::kJumping)) {
				g_ledgeFall.jumped = true;
			}
			bool inJump = false;
			pc->GetGraphVariableBool("bInJumpState", inJump);

			const bool jumpStateEnded = g_ledgeFall.prevInJump && !inJump;
			g_ledgeFall.prevInJump = inJump;
			bool staggerOrRecoil = false;
			for (const char* v : { "IsStaggering", "IsRecoiling" }) {
				bool b = false;
				if (pc->GetGraphVariableBool(v, b) && b) staggerOrRecoil = true;
			}

			if (jumpStateEnded && !g_ledgeFall.sentFall && !staggerOrRecoil && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone) {
				RE::hkVector4 v{};
				ctrl->GetLinearVelocityImpl(v);
				if (v.quad.m128_f32[2] <= 0.0f) {
					const float d = LedgeGroundDistance(pc, 1000.0f);
					if (d < 0.0f || d >= 48.0f) {
						g_ledgeFall.sentFall = true;
						const bool ok = pc->NotifyAnimationGraph("JumpFall");
						if (cfg.logDiagnostics) {
							static int s_logged = 0;
							if (s_logged++ < 60) logger::info("Ledge fall: jump state ended in mid-air {:.2f} s in, ground {:.0f} units below, sent JumpFall (accepted={})",
								g_ledgeFall.airTime, d, ok);
						}
						return;
					}
				}
			}
			if (g_ledgeFall.jumped || g_ledgeFall.sentFall) return;
			if (inJump) return;

			if (g_ledgeFall.airTime < 0.08f || g_ledgeFall.airTime > 0.45f) return;

			RE::hkVector4 vel{};
			ctrl->GetLinearVelocityImpl(vel);
			if (vel.quad.m128_f32[2] > 0.0f) return;

			if (g_ledgeFall.lastRay >= 0.0f && g_ledgeFall.airTime - g_ledgeFall.lastRay < 0.05f) return;
			g_ledgeFall.lastRay = g_ledgeFall.airTime;

			const float drop = LedgeGroundDistance(pc, 1000.0f);
			if (drop >= 0.0f && drop < 48.0f) return;

			g_ledgeFall.sentFall = true;
			pc->NotifyAnimationGraph("JumpFall");
		}

		bool FirstHitAlongZ(RE::PlayerCharacter* player, float start, float end, const char* what, float& height)
		{
			auto* cell = player ? player->GetParentCell() : nullptr;
			auto* world = cell ? cell->GetbhkWorld() : nullptr;
			if (!world) return false;

			const float scale = RE::bhkWorld::GetWorldScale();
			const auto pos = player->GetPosition();
			const float way = end < start ? -1.0f : 1.0f;
			for (int i = 0; i < 8 && (end - start) * way > 0.0f; ++i) {
				RE::bhkPickData pick;
				pick.rayInput.from = RE::hkVector4(pos.x * scale, pos.y * scale, start * scale, 0.0f);
				pick.rayInput.to = RE::hkVector4(pos.x * scale, pos.y * scale, end * scale, 0.0f);
				RE::CFilter filter{};
				player->GetCollisionFilterInfo(filter);
				pick.rayInput.filterInfo.filter = (filter.filter & 0xFFFF0000u) | static_cast<std::uint32_t>(RE::COL_LAYER::kBiped);
				const RE::TESObjectREFR* who = nullptr;
				{
					RE::BSReadLockGuard lock(world->worldLock);
					world->PickObject(pick);
					if (pick.rayOutput.HasHit()) who = RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable);
				}
				if (!pick.rayOutput.HasHit()) return false;
				height = start + (end - start) * pick.rayOutput.hitFraction;
				static int s_logs = 0;
				if (GetConfig().logDiagnostics && s_logs < 60 && (i || who == player)) {
					++s_logs;
					logger::info("Swim {}: {} at {:.0f} units from his feet ({:08X})", what, who == player ? "his own body" : "found", height - pos.z, who ? who->GetFormID() : 0);
				}
				if (who != player) return true;
				start = height + 3.0f * way;
			}
			return false;
		}

		float SwimFloorDistance(RE::PlayerCharacter* player, float maxDist)
		{
			if (!player) return -1.0f;
			constexpr float kStartAbove = 32.0f;
			const float z = player->GetPositionZ();
			float height = 0.0f;
			return FirstHitAlongZ(player, z + kStartAbove, z - maxDist, "floor", height) ? z - height : -1.0f;
		}

		float SwimCeilingDistance(RE::PlayerCharacter* player, float maxDist)
		{
			if (!player) return -1.0f;
			constexpr float kHeadHeight = 120.0f;
			const float from = player->GetPositionZ() + kHeadHeight;
			float height = 0.0f;
			return FirstHitAlongZ(player, from, from + maxDist, "ceiling", height) ? height - from : -1.0f;
		}

		void HookedSetWeaponBonesDrawn(RE::PlayerCharacter* pc, RE::TESObjectWEAP* weap, bool a_draw, bool a_leftHand)
		{
			const auto& cfg = GetConfig();
			if (!a_draw && cfg.enabled && cfg.underwaterCombat && !GetExternalMods().hasSvimex &&
				pc && pc == RE::PlayerCharacter::GetSingleton() && weap) {
				auto* st = pc->AsActorState();
				auto* ctrl = pc->GetCharController();
				const bool swimming = (st && st->IsSwimming()) ||
					(ctrl && ctrl->context.currentState == RE::hkpCharacterStateType::kSwimming);
				if (swimming && g_swimWeaponIntent.value_or(false) && pc->GetEquippedObject(a_leftHand) == weap) {
					g_origSetWeaponBonesDrawn(pc, weap, true, a_leftHand);
					return;
				}
			}
			g_origSetWeaponBonesDrawn(pc, weap, a_draw, a_leftHand);
		}

		void ClearDepthControl()
		{
			g_depthSpeed.store(0.0f);
			g_depthController.store(nullptr);
			g_depthFloorBlocked.store(false);
			g_depthEval = DepthEval{};
		}

		void EndSurfaceHop(const char* a_why)
		{
			if (!g_hop.active) return;
			g_hop.active = false;
			g_hopCooldown = 0.15f;
			g_hopBaseZ.store(std::numeric_limits<float>::quiet_NaN());
			ClearDepthControl();
			if (GetConfig().logDiagnostics) logger::info("Surface hop end ({}) after {:.2f}s, {} frames", a_why, g_hop.t, g_hop.frame);
		}

		void UpdateDepthControl(RE::PlayerCharacter* pc, RE::bhkCharacterController* ctrl, float a_delta, bool upOnly)
		{
			const auto& cfg = GetConfig();
			const float subLvl = Submerge(pc, 1.0f);
			if (subLvl > 0.75f) {
				ctrl->flags.reset(RE::CHARACTER_FLAGS::kSwimAtWaterSurface);
			}

			auto* map = RE::ControlMap::GetSingleton();
			const bool canMove = map && map->IsMovementControlsEnabled();
			int direction = canMove ? (int(g_swimUpHeld || g_swimUpKey) - int(g_swimDownHeld || g_swimDownKey)) : 0;

			(void)upOnly;
			static float s_downTime = 0.0f;
			s_downTime = direction < 0 ? s_downTime + std::clamp(a_delta, 0.0f, 0.05f) : 0.0f;

			float dt = a_delta;
			if (dt <= 0.0f) {
				dt = RE::GetSecondsSinceLastFrame();
			}
			dt = std::clamp(dt, 0.0f, 0.05f);

			float unitsPerSec = 0.0f;
			float maxDownStep = -1.0f;
			bool floorBlocked = false;
			if (direction < 0) {
				constexpr float kMinFloorClearance = 10.0f;
				const float drop = SwimFloorDistance(pc, 64.0f);
				floorBlocked = drop >= 0.0f && drop <= kMinFloorClearance;
				if (!floorBlocked) {
					ctrl->flags.reset(RE::CHARACTER_FLAGS::kSwimAtWaterSurface);
					unitsPerSec = -260.0f * std::clamp(s_downTime / 0.12f, 0.35f, 1.0f);
					if (drop >= 0.0f) {
						maxDownStep = std::max(0.0f, drop - kMinFloorClearance);
					}
				}
			} else if (direction > 0 && subLvl > 0.86f) {
				ctrl->flags.reset(RE::CHARACTER_FLAGS::kSwimAtWaterSurface);
				const float scale = std::clamp((subLvl - 0.84f) / 0.12f, 0.25f, 1.0f);
				unitsPerSec = 200.0f * scale;
			}

			const float worldScale = RE::bhkWorld::GetWorldScale();
			g_depthFloorBlocked.store(floorBlocked);

			(void)worldScale;
			g_depthSpeed.store(0.0f);
			g_depthController.store(direction != 0 ? ctrl : nullptr);

			static float s_pressZ = 0.0f;
			static float s_pressTime = 0.0f;
			if (direction != 0) s_pressTime += dt;
			if (g_lastLoggedSwimDir != direction) {
				if (g_lastLoggedSwimDir != 0 && cfg.logDiagnostics) {
					logger::info("Swim depth: key {} held {:.2f}s, moved {:.1f} units, Svimex_Submerge dropped {}x", g_lastLoggedSwimDir > 0 ? "up" : "down",
						s_pressTime, pc->GetPositionZ() - s_pressZ, g_droppedSubmerge.exchange(0));
				}
				s_pressZ = pc->GetPositionZ();
				s_pressTime = 0.0f;
				g_lastLoggedSwimDir = direction;
				if (cfg.logDiagnostics) {
					logger::info("Swim depth input={} submerge={:.2f} speed={:.1f} floorBlocked={} svimexMode={} player Z={:.1f}",
						direction, subLvl, unitsPerSec, floorBlocked, SwitchModeName(g_switch.mode), pc->GetPositionZ());
				}
			}
			if (direction == 0 || unitsPerSec == 0.0f || dt <= 0.0f) return;

			float step = unitsPerSec * dt;

			const float zNow = pc->GetPositionZ();
			if (step < 0.0f && maxDownStep >= 0.0f) {
				step = -std::min(-step, maxDownStep);
			}
			if (step > 0.0f) {
				const float ceiling = SwimCeilingDistance(pc, 48.0f);
				if (ceiling >= 0.0f) step = std::min(step, std::max(0.0f, ceiling - 8.0f));
			}
			if (std::abs(step) > 0.01f) {
				g_lateBaseZ.store(zNow);
				g_lateTargetZ.store(zNow + step);
			}
		}

		float CtrlFootZ(RE::bhkCharacterController* ctrl)
		{
			RE::hkVector4 p{};
			ctrl->GetPositionImpl(p, true);
			return p.quad.m128_f32[2] / RE::bhkWorld::GetWorldScale();
		}

		void SetZBoth(RE::PlayerCharacter* pc, RE::bhkCharacterController* ctrl, float z)
		{
			const float ref = pc->GetPositionZ();
			z = std::clamp(z, ref - 40.0f, ref + 40.0f);
			RE::hkVector4 p{};
			ctrl->GetPositionImpl(p, true);
			p.quad.m128_f32[2] = z * RE::bhkWorld::GetWorldScale();
			ctrl->SetPositionImpl(p, true, false);
			pc->data.location.z = z;
		}

		void ApplyLateVertical(RE::PlayerCharacter* pc, float a_delta)
		{
			const auto& cfg = GetConfig();
			auto* ctrl = pc->GetCharController();
			auto* st = pc->AsActorState();
			const float target = g_lateTargetZ.exchange(std::numeric_limits<float>::quiet_NaN());
			if (!ctrl || !st || !cfg.enabled) {
				if (g_hop.active) EndSurfaceHop("VPC off or no controller");
				return;
			}
			const float dt = std::clamp(a_delta, 0.0f, 0.05f);
			const float ws = RE::bhkWorld::GetWorldScale();

			if (g_hop.active) {
				const bool swimNow = st->IsSwimming() || ctrl->context.currentState == RE::hkpCharacterStateType::kSwimming;
				const char* stop = !swimNow ? "the game stopped swimming"
				                   : (pc->IsDead() || pc->IsOnMount() || pc->IsInKillMove() ||
										 st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) ? "actor state"
				                   : GraphBool(pc, "SkyParkourOngoing") ? "SkyParkour"
				                                                         : nullptr;
				if (stop) {
					EndSurfaceHop(stop);
					return;
				}
				g_hop.t += dt;
				g_hop.lastAdvance = std::chrono::steady_clock::now();
				const float u = std::clamp(g_hop.t / g_hop.duration, 0.0f, 1.0f);
				float z = g_hop.baseZ + 4.0f * g_hop.height * u * (1.0f - u);
				float vz = 4.0f * g_hop.height * (1.0f - 2.0f * u) / g_hop.duration;
				const float zNow = pc->GetPositionZ();
				const float drop = SwimFloorDistance(pc, 64.0f);
				const bool floorStop = drop >= 0.0f && u > 0.5f && z < zNow - drop + 2.0f;
				if (floorStop) {
					z = zNow - drop + 2.0f;
					vz = 0.0f;
				}
				if (u >= 1.0f) vz = 0.0f;
				SetZBoth(pc, ctrl, z);
				RE::hkVector4 v{};
				ctrl->GetLinearVelocityImpl(v);
				v.quad.m128_f32[2] = vz * ws;
				ctrl->SetLinearVelocityImpl(v);

				g_depthFloorBlocked.store(false);
				g_depthSpeed.store(vz * ws);
				g_depthController.store(ctrl);
				if (cfg.logDiagnostics && g_hop.frame < 12) {
					logger::info("Surface hop f{}: z {:.1f} (+{:.1f}) vz {:.0f} sub {:.2f} engineSwim={} ctrlState={} mode={}", g_hop.frame, z,
						z - g_hop.baseZ, vz, Submerge(pc, 1.0f), st->IsSwimming(), static_cast<int>(ctrl->context.currentState),
						SwitchModeName(g_switch.mode));
				}
				++g_hop.frame;
				if (floorStop) {
					EndSurfaceHop("came down on the bottom");
				} else if (u >= 1.0f) {
					EndSurfaceHop("back at the float level");
				}
				return;
			}

			static int s_joFrame = 0;
			if (g_jumpOutCtrl.load() == ctrl && g_jumpOutLeft.load() > 0.0f) {
				const bool swimNow = st->IsSwimming() || ctrl->context.currentState == RE::hkpCharacterStateType::kSwimming;
				RE::hkVector4 v{};
				ctrl->GetLinearVelocityImpl(v);
				const float ctrlZ = CtrlFootZ(ctrl);
				const float left = g_jumpOutLeft.load() - dt;
				g_jumpOutLeft.store(std::max(0.0f, left));
				if (swimNow) {
					float rise = kJumpOutSpeed * dt;
					const float ceiling = SwimCeilingDistance(pc, 48.0f);
					if (ceiling >= 0.0f) rise = std::min(rise, std::max(0.0f, ceiling - 8.0f));
					if (rise <= 0.01f || left <= 0.0f) {
						if (cfg.logDiagnostics) {
							logger::info("Jump out f{}: ended while still swimming ({}), sub {:.2f}", s_joFrame,
								rise <= 0.01f ? "ceiling" : "window over", Submerge(pc, 1.0f));
						}
						g_jumpOutLeft.store(0.0f);
						g_jumpOutCtrl.store(nullptr);
						return;
					}
					ctrl->flags.reset(RE::CHARACTER_FLAGS::kSwimAtWaterSurface);
					SetZBoth(pc, ctrl, pc->GetPositionZ() + rise);
					v.quad.m128_f32[2] = kJumpOutSpeed * ws;
					ctrl->SetLinearVelocityImpl(v);
				} else {
					v.quad.m128_f32[2] = kJumpOutAirSpeed * ws;
					ctrl->SetLinearVelocityImpl(v);
					const bool jumpAnim = pc->NotifyAnimationGraph("JumpStandingStart");
					if (cfg.logDiagnostics) logger::info("Jump out f{}: out of the swim state, vz {:.0f}, jump anim accepted={}", s_joFrame, kJumpOutAirSpeed, jumpAnim);
					g_jumpOutLeft.store(0.0f);
					g_jumpOutCtrl.store(nullptr);
				}
				if (cfg.logDiagnostics && s_joFrame < 16 && swimNow) {
					logger::info("Jump out f{}: ref z {:.1f} ctrl foot z after Svimex {:.1f} -> {:.1f} sub {:.2f} ctrlState {}", s_joFrame,
						pc->GetPositionZ() - kJumpOutSpeed * dt, ctrlZ, pc->GetPositionZ(), Submerge(pc, 1.0f),
						static_cast<int>(ctrl->context.currentState));
				}
				++s_joFrame;
				return;
			}
			s_joFrame = 0;

			static int s_diveFrame = 0;
			if (std::isnan(target)) {
				s_diveFrame = 0;
				return;
			}
			const float before = CtrlFootZ(ctrl);
			const float refBefore = pc->GetPositionZ();

			const bool down = target < g_lateBaseZ.load();
			if (down ? (refBefore <= target) : (refBefore >= target)) {
				++s_diveFrame;
				return;
			}
			SetZBoth(pc, ctrl, target);
			if (cfg.logDiagnostics && s_diveFrame < 8) {
				logger::info("Swim depth late f{}: ref z {:.1f} ctrl foot z after Svimex {:.1f} -> {:.1f} (target {:.1f}) sub {:.2f} swimming={}",
					s_diveFrame, refBefore, before, pc->GetPositionZ(), target, Submerge(pc, 1.0f), st->IsSwimming());
			}
			++s_diveFrame;
		}

		void HookedPlayerUpdateLate(RE::PlayerCharacter* pc, float a_delta)
		{
			++t_lateDepth;
			g_origPlayerUpdateLate(pc, a_delta);
			--t_lateDepth;
			if (t_lateDepth == 0 && pc && pc == RE::PlayerCharacter::GetSingleton()) {
				ApplyLateVertical(pc, a_delta);
			}
		}

		void HookedPlayerUpdateLate2(RE::PlayerCharacter* pc, float a_delta)
		{
			++t_lateDepth;
			g_origPlayerUpdateLate2(pc, a_delta);
			--t_lateDepth;
			if (t_lateDepth == 0 && pc && pc == RE::PlayerCharacter::GetSingleton()) {
				ApplyLateVertical(pc, a_delta);
			}
		}

		bool InModule(std::uintptr_t addr, const wchar_t* name)
		{
			const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(name));
			if (!base) return false;

			const auto ntOff = *reinterpret_cast<const std::int32_t*>(base + 0x3C);
			const auto size = *reinterpret_cast<const std::uint32_t*>(base + ntOff + 0x50);
			return addr >= base && addr < base + size;
		}

		std::string ModuleOf(std::uintptr_t addr)
		{
			if (InModule(addr, nullptr)) return "game";
			for (const auto* n : { L"Svimex.dll", L"VanillaPlusControls.dll", L"SinkOrSwim.dll", L"OpenAnimationReplacer.dll" }) {
				if (InModule(addr, n)) return std::filesystem::path(n).string();
			}
			return "another module";
		}

		std::uintptr_t PlayerUpdateSlot()
		{
			REL::Relocation<std::uintptr_t> vt{ RE::VTABLE_PlayerCharacter[0] };
			return reinterpret_cast<const std::uintptr_t*>(vt.address())[REL::Relocate(0xAD, 0xAD, 0xAF)];
		}

		void HookedPlayerUpdate(RE::PlayerCharacter* pc, float a_delta)
		{
			g_origPlayerUpdate(pc, a_delta);
			if (!pc || pc != RE::PlayerCharacter::GetSingleton()) return;
			if (g_fallbackFrame) g_fallbackFrame();

			UpdateSwitch(pc, a_delta);
			if (g_hopCooldown > 0.0f) g_hopCooldown = std::max(0.0f, g_hopCooldown - std::clamp(a_delta, 0.0f, 0.25f));
			if (g_hop.active) return;
			if (g_jumpOutLeft.load() > 0.0f) {
				ClearDepthControl();
				return;
			}

			const auto& cfg = GetConfig();
			if (!cfg.enabled) {
				ClearDepthControl();
				return;
			}
			auto* st = pc->AsActorState();
			auto* ctrl = pc->GetCharController();
			if (!st || !ctrl || pc->IsDead() || pc->IsOnMount()) {
				ClearDepthControl();
				return;
			}

			const bool swimming = st->IsSwimming() || (ctrl->context.currentState == RE::hkpCharacterStateType::kSwimming);
			if (cfg.underwaterCombat && !GetExternalMods().hasSvimex) {
				UpdateSwimWeapon(pc, swimming);
			}
			if (!swimming || !cfg.swimDepthKeys) {
				ClearDepthControl();
				return;
			}
			UpdateDepthControl(pc, ctrl, a_delta, SvimexDriving());
		}

		using FnGetSubmerge = float (*)(RE::Actor*, float, RE::TESObjectCELL*);
		FnGetSubmerge g_origGetSubmerge{ nullptr };

		float HookedGetSubmergeLevel(RE::Actor* actor, float a_z, RE::TESObjectCELL* cell)
		{
			float lvl = g_origGetSubmerge(actor, a_z, cell);
			if (!GetConfig().enabled || !GetExternalMods().UseBuiltinSinkOrSwim() || !actor) {
				return lvl;
			}

			if (GetConfig().underwaterCombat && actor->AsActorState() && actor->AsActorState()->IsWeaponDrawn()) {
				if (lvl > 0.65f && lvl < 0.85f) {
					return std::min(lvl, 0.72f);
				}
			}
			return lvl;
		}

		using FnCheckCast = bool (*)(RE::ActorMagicCaster*, RE::MagicItem*, bool, float*, RE::MagicSystem::CannotCastReason*, bool);
		FnCheckCast g_origCheckCast{ nullptr };

		bool IsFireCast(const RE::MagicItem* a_spell)
		{
			if (!a_spell) return false;
			const auto type = a_spell->GetSpellType();
			if (type == RE::MagicSystem::SpellType::kEnchantment || type == RE::MagicSystem::SpellType::kVoicePower) return false;
			for (const auto* effect : a_spell->effects) {
				const auto* base = effect ? effect->baseEffect : nullptr;
				if (base && (base->data.resistVariable == RE::ActorValue::kResistFire || base->HasKeywordID(0x0001CEAD))) return true;
			}
			return false;
		}

		bool HookedCheckCast(RE::ActorMagicCaster* self, RE::MagicItem* a_spell, bool a_dual, float* a_strength,
			RE::MagicSystem::CannotCastReason* a_reason, bool a_baseCost)
		{
			const auto& cfg = GetConfig();
			if (cfg.enabled && cfg.noFireUnderwater && self && self->actor) {
				const auto source = self->GetCastingSource();
				auto* st = self->actor->AsActorState();

				const bool swims = self->actor->IsPlayerRef() ? PlayerSwimming() : st && st->IsSwimming();
				if (swims && (source == RE::MagicSystem::CastingSource::kLeftHand || source == RE::MagicSystem::CastingSource::kRightHand) && IsFireCast(a_spell)) {
					if (a_reason) *a_reason = RE::MagicSystem::CannotCastReason::kRangedUnderWater;
					return false;
				}
			}
			return g_origCheckCast(self, a_spell, a_dual, a_strength, a_reason, a_baseCost);
		}

		void StopFireInWater(RE::PlayerCharacter* pc)
		{
			if (!GetConfig().noFireUnderwater || !PlayerSwimming()) return;
			for (const auto source : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand }) {
				auto* caster = pc->GetMagicCaster(source);
				if (!caster || caster->state == RE::MagicCaster::State::kNone || !IsFireCast(caster->currentSpell)) continue;
				caster->InterruptCast(false);
				if (GetConfig().logDiagnostics) logger::info("No fire spells while swimming: {} hand cast ended", source == RE::MagicSystem::CastingSource::kLeftHand ? "left" : "right");
			}
		}

		class WaterInputSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			static WaterInputSink* GetSingleton()
			{
				static WaterInputSink inst;
				return &inst;
			}

			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				if (!a_event || !*a_event) return RE::BSEventNotifyControl::kContinue;
				auto* ui = RE::UI::GetSingleton();
				if (ui && ui->GameIsPaused()) return RE::BSEventNotifyControl::kContinue;

				auto* pc = RE::PlayerCharacter::GetSingleton();
				if (!pc) return RE::BSEventNotifyControl::kContinue;

				const auto& cfg = GetConfig();
				if (!cfg.enabled) return RE::BSEventNotifyControl::kContinue;

				auto* st = pc->AsActorState();
				auto* us = RE::UserEvents::GetSingleton();
				auto* cm = RE::ControlMap::GetSingleton();
				const bool isSwimming = st && st->IsSwimming();
				for (auto* ev = *a_event; ev; ev = ev->next) {
					auto* btn = ev->AsButtonEvent();
					if (!btn) continue;

					const auto& ue = btn->QUserEvent();
					const auto dev = btn->GetDevice();
					const auto code = btn->GetIDCode();
					bool isJumpBtn = us && (ue == us->jump ||
						(cm && (dev == RE::INPUT_DEVICE::kKeyboard || dev == RE::INPUT_DEVICE::kGamepad) &&
						 cm->GetMappedKey(us->jump, dev) == code));
					bool isSneakBtn = us && (ue == us->sneak ||
						(cm && (dev == RE::INPUT_DEVICE::kKeyboard || dev == RE::INPUT_DEVICE::kGamepad) &&
						 cm->GetMappedKey(us->sneak, dev) == code));

					if (isJumpBtn && CustomKeys::Set(CustomKeys::Action::kSwimUp, dev)) isJumpBtn = false;
					if (isSneakBtn && CustomKeys::Set(CustomKeys::Action::kSwimDown, dev)) isSneakBtn = false;

					if (isJumpBtn) g_swimUpHeld = btn->IsPressed();
					if (isSneakBtn) g_swimDownHeld = btn->IsPressed();

					if (isSneakBtn && btn->IsDown()) {
						OnSneakPressedInWater();
					}

					if (!isSwimming || !btn->IsDown()) continue;

					const bool isAttackOrReady = us && (
						ue == us->rightAttack || ue == us->leftAttack ||
						ue == us->readyWeapon);

					if (isAttackOrReady && cfg.underwaterCombat) {
						g_armedSwimGraceUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(900);
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	void Install(void (*fallbackFrame)())
	{
		g_fallbackFrame = fallbackFrame;

		{
			REL::Relocation<std::uintptr_t> table{ RE::VTABLE_bhkCharacterStateSwimming[0] };
			g_originalSwimUpdate = reinterpret_cast<SwimUpdate>(table.write_vfunc(0x06, &SwimPhysicsUpdate));
			REL::Relocation<std::uintptr_t> pcVtbl{ RE::VTABLE_PlayerCharacter[0] };
			g_origPlayerUpdate = reinterpret_cast<FnPlayerUpdate>(pcVtbl.write_vfunc(REL::Relocate(0xAD, 0xAD, 0xAF), &HookedPlayerUpdate));
			logger::info("Installed bhkCharacterStateSwimming (vfunc 0x06, previous {:X}) + PlayerCharacter::Update (vfunc 0xAD, previous {:X}) hooks",
				reinterpret_cast<std::uintptr_t>(g_originalSwimUpdate), reinterpret_cast<std::uintptr_t>(g_origPlayerUpdate));
		}
		{
			REL::Relocation<std::uintptr_t> site{ RELOCATION_ID(36357, 37348), REL::VariantOffset(0x6D3, REL::Module::get().version() >= REL::Version(1, 7, 99, 0) ? 0x683 : 0x674, 0x6D3) };
			const auto fn = REL::Relocation<std::uintptr_t>{ Offsets::GetSubmergeLevel }.address();
			std::array<std::uint8_t, 5> call{ 0xE8, 0, 0, 0, 0 };
			const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(fn) - static_cast<std::int64_t>(site.address() + 5));
			std::memcpy(call.data() + 1, &rel, sizeof(rel));

			bool chainOk = true;
			const auto* ins = reinterpret_cast<const std::uint8_t*>(site.address());
			if (ins[0] == 0xE8 && std::memcmp(ins, call.data(), call.size()) != 0) {
				std::int32_t disp{};
				std::memcpy(&disp, ins + 1, sizeof(disp));
				const auto target = site.address() + 5 + static_cast<std::intptr_t>(disp);
				std::uintptr_t dest = target;
				if (!InModule(target, nullptr)) {
					const auto* t = reinterpret_cast<const std::uint8_t*>(target);
					std::int32_t ripDisp{};
					std::memcpy(&ripDisp, t + 2, sizeof(ripDisp));
					if (t[0] == 0xFF && t[1] == 0x25 && ripDisp == 0) std::memcpy(&dest, t + 6, sizeof(dest));
					chainOk = InModule(dest, L"SinkOrSwim.dll");
				}
				if (!chainOk) {
					logger::warn("Skipping SwimDecisionSubmerge hook at {:X}: the call there leads to {:X} in {}, not Sink Or Swim; surface hop off",
						site.address(), dest, ModuleOf(dest));
				}
			}
			if (chainOk) {
				g_origSwimDecisionSub = Offsets::InstallVerifiedCall("SwimDecisionSubmerge", site.address(), fn, &HookedSwimDecisionSubmerge);
			}
		}
		{
			REL::Relocation<std::uintptr_t> casterVtbl{ RE::VTABLE_ActorMagicCaster[0] };
			g_origCheckCast = reinterpret_cast<FnCheckCast>(casterVtbl.write_vfunc(0x0A, &HookedCheckCast));
		}
		if (!GetExternalMods().hasSvimex) {
			REL::Relocation<std::uintptr_t> pcVtbl{ RE::VTABLE_PlayerCharacter[0] };
			g_origSetWeaponBonesDrawn = reinterpret_cast<FnSetWeaponBonesDrawn>(pcVtbl.write_vfunc(REL::Relocate(0xB4, 0xB4, 0xB6), &HookedSetWeaponBonesDrawn));
			logger::info("Installed PlayerCharacter::SetWeaponBonesDrawn hook (underwater combat without Svimex)");
		} else {
			logger::info("Svimex.dll loaded: SetWeaponBonesDrawn hook not installed; Svimex Combat Switch decides at kDataLoaded");
		}
		if (!GetConfig().enabled) return;

		if (GetExternalMods().UseBuiltinSinkOrSwim()) {
			logger::info("Built-in SinkOrSwim logic ready (deferred=false)");
			(void)&HookedGetSubmergeLevel;
		} else {
			logger::info("SinkOrSwim.dll detected: built-in buoyancy hook disabled");
		}
	}

	void SetSwimWeaponIntent(bool drawn)
	{
		g_swimWeaponIntent = drawn;
		g_lastSwimAttachRetry = {};
	}

	void ResetDepthInput()
	{
		g_swimUpHeld = false;
		g_swimDownHeld = false;
		g_swimUpKey = g_swimDownKey = false;
		g_depthSpeed.store(0.0f);
		g_depthController.store(nullptr);
		g_depthFloorBlocked.store(false);
		g_depthEval = DepthEval{};
	}

	void OnCombatInputPressed()
	{
		if (!SwitchActive() || g_switch.mode != SwitchMode::kSwim) return;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) return;
		g_switch.combatLatch = true;
		g_switch.sawDrawn = false;
		g_switch.latchAge = 0.0f;
		g_switch.sheathedTime = 0.0f;
		SwitchSend(player, "SwimStop", "draw / attack pressed");
		g_switch.mode = SwitchMode::kGround;
	}

	void OnGameLoaded()
	{
		SwitchReset("game loaded");
		ResetDepthInput();
		g_lateTargetZ.store(std::numeric_limits<float>::quiet_NaN());
		g_hop = SurfaceHop{};
		g_hopCooldown = 0.0f;
		g_hopBaseZ.store(std::numeric_limits<float>::quiet_NaN());

		static bool s_loggedOutermost = false;
		if (g_origPlayerUpdateLate && !g_origPlayerUpdateLate2) {
			const auto slot = PlayerUpdateSlot();
			if (slot != reinterpret_cast<std::uintptr_t>(&HookedPlayerUpdateLate)) {
				REL::Relocation<std::uintptr_t> pcVtbl{ RE::VTABLE_PlayerCharacter[0] };
				g_origPlayerUpdateLate2 = reinterpret_cast<FnPlayerUpdate>(pcVtbl.write_vfunc(REL::Relocate(0xAD, 0xAD, 0xAF), &HookedPlayerUpdateLate2));
				logger::info("Late PlayerCharacter::Update hook re-wrapped: {} hooked it after kDataLoaded", ModuleOf(slot));
			} else if (!s_loggedOutermost) {
				s_loggedOutermost = true;
				logger::info("Late PlayerCharacter::Update hook is outermost");
			}
		}
	}

	bool TryJumpOut(RE::PlayerCharacter* pc)
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled || !cfg.swimJumpOut || !pc || pc->IsOnMount()) return false;
		auto* st = pc->AsActorState();
		auto* ctrl = pc->GetCharController();
		if (!st || !ctrl) return false;
		const bool swimming = st->IsSwimming() || ctrl->context.currentState == RE::hkpCharacterStateType::kSwimming;
		if (!swimming) return false;
		const float subLvl = Submerge(pc, 1.0f);
		if (subLvl > 0.85f) return false;
		ctrl->flags.reset(RE::CHARACTER_FLAGS::kSwimAtWaterSurface);
		pc->NotifyAnimationGraph("SwimStop");
		g_jumpOutCtrl.store(ctrl);
		g_jumpOutLeft.store(kJumpOutWindow);
		ClearDepthControl();
		if (cfg.logDiagnostics) logger::info("Jump out of water: submerge {:.2f}, kick {:.0f} u/s for {:.2f}s", subLvl, kJumpOutSpeed, kJumpOutWindow);
		return true;
	}

	bool TryStartSurfaceHop(RE::PlayerCharacter* pc)
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled || !cfg.swimHop || !pc || pc->IsDead() || pc->IsOnMount()) return false;
		auto* st = pc->AsActorState();
		auto* ctrl = pc->GetCharController();
		if (!st || !ctrl) return false;
		const bool swimming = st->IsSwimming() || ctrl->context.currentState == RE::hkpCharacterStateType::kSwimming;
		if (!swimming) return false;
		const float sub = Submerge(pc, 1.0f);
		if (sub > 0.86f) return false;

		if (ctrl->flags.any(RE::CHARACTER_FLAGS::kSupport) ||
			ctrl->surfaceInfo.supportedState != RE::hkpSurfaceInfo::SupportedState::kUnsupported) {
			return false;
		}
		if (!g_origSwimDecisionSub) {
			if (cfg.logDiagnostics) logger::info("Surface hop refused: the swim decision hook is not installed");
			return false;
		}
		if (pc->IsInKillMove() || st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal || GraphBool(pc, "SkyParkourOngoing")) return false;
		if (g_hop.active || g_hopCooldown > 0.0f) return true;
		float h = std::clamp(cfg.swimHopHeight, 10.0f, 120.0f);
		const float ceiling = SwimCeilingDistance(pc, h + 16.0f);
		if (ceiling >= 0.0f) h = std::min(h, ceiling - 8.0f);
		if (h < 8.0f) {
			if (cfg.logDiagnostics) logger::info("Surface hop: no room above (ceiling {:.0f})", ceiling);
			return true;
		}
		g_hop = SurfaceHop{};
		g_hop.active = true;
		g_hop.baseZ = pc->GetPositionZ();
		g_hop.height = h;
		g_hop.duration = std::clamp(cfg.swimHopTime, 0.30f, 1.50f);
		g_hop.started = std::chrono::steady_clock::now();
		g_hop.lastAdvance = g_hop.started;
		g_hopBaseZ.store(g_hop.baseZ);
		ClearDepthControl();
		g_lateTargetZ.store(std::numeric_limits<float>::quiet_NaN());
		if (cfg.logDiagnostics) {
			logger::info("Surface hop: submerge {:.2f}, height {:.0f}, time {:.2f}s, mode {}, ctrlState {}, support {}", sub, h, g_hop.duration,
				SwitchModeName(g_switch.mode), static_cast<int>(ctrl->context.currentState), ctrl->flags.any(RE::CHARACTER_FLAGS::kSupport));
		}
		return true;
	}

	bool PlayerGroundHit(const RE::NiPoint3& at, float up, float down, float& height, RE::NiPoint3& normal)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* cell = player ? player->GetParentCell() : nullptr;
		auto* world = cell ? cell->GetbhkWorld() : nullptr;
		if (!world) return false;
		const float scale = RE::bhkWorld::GetWorldScale();
		RE::bhkPickData pick;
		pick.rayInput.from = RE::hkVector4(at.x * scale, at.y * scale, (at.z + up) * scale, 0.0f);
		pick.rayInput.to = RE::hkVector4(at.x * scale, at.y * scale, (at.z - down) * scale, 0.0f);
		RE::CFilter filter{};
		player->GetCollisionFilterInfo(filter);
		pick.rayInput.filterInfo.filter = (filter.filter & 0xFFFF0000u) | static_cast<std::uint32_t>(RE::COL_LAYER::kLOS);
		{
			RE::BSReadLockGuard lock(world->worldLock);
			world->PickObject(pick);
		}
		if (!pick.rayOutput.HasHit()) return false;
		height = at.z + up - pick.rayOutput.hitFraction * (up + down);
		const auto& n = pick.rayOutput.normal.quad.m128_f32;
		const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		if (len > 0.5f && len < 1.5f && n[2] > 0.3f * len) normal = { n[0] / len, n[1] / len, n[2] / len };
		return true;
	}

	float PlayerGroundDistance(float maxDist)
	{
		return LedgeGroundDistance(RE::PlayerCharacter::GetSingleton(), maxDist);
	}

	bool GetSurfaceHop(float& a_phase, float& a_elapsed, float& a_duration)
	{
		if (!g_hop.active || g_hop.duration <= 0.0f) return false;
		a_elapsed = g_hop.t;
		a_duration = g_hop.duration;
		a_phase = std::clamp(g_hop.t / g_hop.duration, 0.0f, 1.0f);
		return true;
	}

	bool GraphSwimStopped()
	{
		return SwitchActive() && g_switch.mode == SwitchMode::kGround && g_switch.lastEngineSwim;
	}

	bool PlayerSwimming()
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* st = pc ? pc->AsActorState() : nullptr;
		if (!st || pc->IsOnMount()) return false;
		auto* ctrl = pc->GetCharController();
		return st->IsSwimming() || (ctrl && ctrl->context.currentState == RE::hkpCharacterStateType::kSwimming) || GraphSwimStopped();
	}

	int SwimVerticalInput()
	{
		return g_swimUpHeld || g_swimUpKey ? 1 : g_swimDownHeld || g_swimDownKey ? -1 : 0;
	}

	void SwimKeys(bool a_up, bool a_down)
	{
		g_swimUpKey = a_up;
		if (!std::exchange(g_swimDownKey, a_down) && a_down) OnSneakPressedInWater();
	}

	bool ShouldSwallowSneak()
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled || !cfg.swimDepthKeys) return false;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* st = pc ? pc->AsActorState() : nullptr;
		if (!st || pc->IsOnMount()) return false;
		auto* ctrl = pc->GetCharController();
		const bool swimming = st->IsSwimming() || (ctrl && ctrl->context.currentState == RE::hkpCharacterStateType::kSwimming);

		return swimming;
	}

	std::string DescribeBowPlace(RE::PlayerCharacter* pc)
	{
		auto* names = RE::FixedStrings::GetSingleton();
		auto* obj = pc ? pc->GetEquippedObject(false) : nullptr;
		auto* bow = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
		if (!names || !bow || !bow->IsBow()) return {};
		std::string out;
		for (const bool firstPerson : { false, true }) {
			const auto biped = pc->GetBiped(firstPerson);
			const auto clone = FindHandClone(biped.get(), obj, false);
			out += fmt::format("{}{} person {}", firstPerson ? ", " : "", firstPerson ? "first" : "third", clone ? DescribeBow(clone.get(), *names) : "no model");
		}
		return out;
	}

	void ResetWeaponState()
	{
		g_swimWeaponIntent.reset();
		g_drawnBeforeSwimming = false;
		g_wasSwimDrawnOrDrawing = false;
		g_lastSwimAttachRetry = {};
	}

	void RegisterInput()
	{
		if (auto* im = RE::BSInputDeviceManager::GetSingleton()) {
			im->AddEventSink(WaterInputSink::GetSingleton());
		}
	}

	void SyncWaterCombatForms()
	{
		std::lock_guard lk(g_waterFormMutex);
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) return;

		CaptureWaterIdleRecordsOnce();

		const auto& cfg = GetConfig();
		const bool wantWaterCombat = cfg.enabled && cfg.underwaterCombat;
		const bool wantRaceClear = wantWaterCombat && cfg.autoCleanRaceSwimFlag;

		std::size_t raceCleared = 0;
		if (wantRaceClear) {
			for (auto* race : dh->GetFormArray<RE::TESRace>()) {
				if (!race) continue;
				if (race->data.flags.any(RE::RACE_DATA::Flag::kNoCombatInWater)) {
					race->data.flags.reset(RE::RACE_DATA::Flag::kNoCombatInWater);
					g_modifiedRaces.push_back(race);
					++raceCleared;
				}
			}
		} else if (!g_modifiedRaces.empty()) {
			for (auto* race : g_modifiedRaces) {
				if (race) race->data.flags.set(RE::RACE_DATA::Flag::kNoCombatInWater);
			}
			g_modifiedRaces.clear();
		}
		std::size_t racesSwim = 0;
		if (wantRaceClear) {
			if (g_swimsRaces.empty()) {
				for (const auto& r : kSwimmingRaces) {
					auto* race = dh->LookupForm<RE::TESRace>(r.id, r.plugin);
					if (race && !race->data.flags.any(RE::RACE_DATA::Flag::kSwims)) {
						race->data.flags.set(RE::RACE_DATA::Flag::kSwims);
						g_swimsRaces.push_back(race);
					}
				}
				racesSwim = g_swimsRaces.size();
			}
		} else if (!g_swimsRaces.empty()) {
			for (auto* race : g_swimsRaces) {
				if (race) race->data.flags.reset(RE::RACE_DATA::Flag::kSwims);
			}
			g_swimsRaces.clear();
		}

		const bool suppressSwimEntry = wantWaterCombat;
		for (auto& s : g_suppressedIdles) {
			if (!s.idle) continue;
			if (suppressSwimEntry) {
				s.idle->animEventName = "";
				for (auto& [item, origComp] : s.swimConds) {
					item->data.comparisonValue.f = 2.0f;
				}
			} else {
				s.idle->animEventName = s.origEvent;
				for (auto& [item, origComp] : s.swimConds) {
					item->data.comparisonValue.f = origComp;
				}
			}
		}

		for (auto& u : g_unlockedIdleConds) {
			if (!u.item) continue;
			if (wantWaterCombat) {
				u.item->data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kLessThanOrEqualTo;
				u.item->data.comparisonValue.f = 1.0f;
			} else {
				u.item->data.flags.opCode = u.origOp;
				u.item->data.comparisonValue.f = u.origVal;
			}
		}

		for (auto* item : g_addedNotSwimming) {
			if (!item) continue;
			if (wantWaterCombat) {
				item->data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kEqualTo;
				item->data.comparisonValue.f = 0.0f;
			} else {
				item->data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kLessThanOrEqualTo;
				item->data.comparisonValue.f = 1.0f;
			}
		}

		static bool s_loggedOnce = false;
		if (!s_loggedOnce || raceCleared > 0 || racesSwim > 0) {
			s_loggedOnce = true;
			logger::info("Synced water combat forms: wantWaterCombat={}, racesCleared={}, racesSwim={}, suppressedIdles={}, "
						 "unlockedAttackConds={}, notSwimmingConds={}",
				wantWaterCombat, raceCleared, racesSwim, g_suppressedIdles.size(), g_unlockedIdleConds.size(),
				g_addedNotSwimming.size());
		}
	}

	void OnDataLoaded()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		g_svimexPresent = GetExternalMods().hasSvimex && dh && dh->LookupModByName("SwimmingExtensions.esp");
		if (g_svimexPresent && GetModuleHandleW(L"SvimexCombatSwitch.dll")) {
			g_svimexPresent = false;
			logger::warn("SvimexCombatSwitch.dll is loaded: VPC's built-in Svimex Combat Switch stays off (turn one of them off)");
		}
		if (g_svimexPresent) {
			logger::info("Svimex Combat Switch available (Svimex.dll + SwimmingExtensions.esp), bSvimexCombatSwitch={} enterDelay={:.2f} "
						 "exitDelay={:.2f} diveAssist={} diveWindow={:.2f} swimDepthKeys={}",
				GetConfig().svimexCombatSwitch, GetConfig().svimexEnterDelay, GetConfig().svimexExitDelay,
				GetConfig().svimexDiveAssist, GetConfig().svimexDiveWindow, GetConfig().swimDepthKeys);
		} else {
			logger::info("Svimex Combat Switch dormant (Svimex.dll={}, SwimmingExtensions.esp missing or not loaded)",
				GetExternalMods().hasSvimex);
		}
		SwitchReset("data loaded");

		SyncWaterCombatForms();

		if (!g_origPlayerUpdateLate) {
			REL::Relocation<std::uintptr_t> pcVtbl{ RE::VTABLE_PlayerCharacter[0] };
			g_origPlayerUpdateLate = reinterpret_cast<FnPlayerUpdate>(pcVtbl.write_vfunc(REL::Relocate(0xAD, 0xAD, 0xAF), &HookedPlayerUpdateLate));
			const auto prev = reinterpret_cast<std::uintptr_t>(g_origPlayerUpdateLate);
			logger::info("Late PlayerCharacter::Update hook installed (previous {:X} in {})", prev, ModuleOf(prev));
		}

		if (!g_origNotifyGraph) {
			REL::Relocation<std::uintptr_t> vt{ RE::VTABLE_PlayerCharacter[3] };
			auto* pc = RE::PlayerCharacter::GetSingleton();
			std::uintptr_t objVtbl = 0;
			if (pc) std::memcpy(&objVtbl, static_cast<RE::IAnimationGraphManagerHolder*>(pc), sizeof(objVtbl));
			if (objVtbl == vt.address()) {
				g_origNotifyGraph = reinterpret_cast<FnNotifyGraph>(vt.write_vfunc(0x01, &HookedNotifyGraph));
				const auto prevNg = reinterpret_cast<std::uintptr_t>(g_origNotifyGraph);
				logger::info("Player NotifyAnimationGraph hook installed (previous {:X} in {}), direct dive={}", prevNg, ModuleOf(prevNg),
					GetConfig().svimexDirectDive);
			} else {
				logger::warn("Player NotifyAnimationGraph hook NOT installed (vtable {:X} != expected {:X}): Svimex's dive stays", objVtbl, vt.address());
			}
		}
	}

	void Update(float dt)
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled) return;

		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !pc->AsActorState()) {
			ResetDepthInput();
			return;
		}
		auto* st = pc->AsActorState();

		UpdateEarlyLedgeFall(pc, dt);
		StopFireInWater(pc);
		if (g_hop.active) {
			const auto now = std::chrono::steady_clock::now();
			auto* ui = RE::UI::GetSingleton();
			if (ui && ui->GameIsPaused()) {
				g_hop.lastAdvance = now;
			} else if (now - g_hop.lastAdvance > std::chrono::milliseconds(1000)) {
				EndSurfaceHop("watchdog: the late player update stopped");
			}
		}
		auto* ctrl = pc->GetCharController();
		const bool swimming = st->IsSwimming() || (ctrl && ctrl->context.currentState == RE::hkpCharacterStateType::kSwimming);
		const bool canSwim = swimming && !pc->IsDead() && !pc->IsOnMount();

		{
			static float s_restTime = 0.0f;
			static float s_restMin = 1.0f;
			static float s_restMax = 0.0f;
			static double s_restSum = 0.0;
			static int s_restN = 0;
			static bool s_restLogged = false;
			if (!swimming) s_restLogged = false;
			const float sub = (swimming && cfg.logDiagnostics && !s_restLogged) ? Submerge(pc, 1.0f) : 0.0f;
			const bool resting = canSwim && !g_hop.active && g_lastLoggedSwimDir == 0 && sub > 0.3f && sub < 0.9f;
			if (!resting || s_restLogged || !cfg.logDiagnostics) {
				s_restTime = 0.0f;
				s_restMin = 1.0f;
				s_restMax = 0.0f;
				s_restSum = 0.0;
				s_restN = 0;
			} else {
				s_restTime += std::clamp(dt, 0.0f, 0.1f);
				s_restMin = std::min(s_restMin, sub);
				s_restMax = std::max(s_restMax, sub);
				s_restSum += sub;
				++s_restN;
				if (s_restTime >= 3.0f && s_restN > 0) {
					s_restLogged = true;
					logger::info("Swim surface: resting submerge {:.3f} (min {:.3f}, max {:.3f}) over {:.1f}s, mode {}, weapon {}",
						s_restSum / s_restN, s_restMin, s_restMax, s_restTime, SwitchModeName(g_switch.mode),
						st->GetWeaponState() == RE::WEAPON_STATE::kSheathed ? "sheathed" : "out");
				}
			}
		}

		if (cfg.underwaterCombat && !GetExternalMods().hasSvimex) {
			UpdateSwimWeapon(pc, canSwim);
		} else {
			if (g_swimWeaponIntent) RestoreWeaponOnLand(pc, true);
			g_swimWeaponIntent.reset();
			g_drawnBeforeSwimming = false;
		}

		if (!GetExternalMods().hasSvimex && cfg.underwaterCombat && st->IsSwimming()) {
			if (st->IsSneaking()) {
				Dodge::ExitPlayerSneakCleanly(nullptr, nullptr);
			}
			bool inSwimState = false;
			pc->GetGraphVariableBool("bInSwimState", inSwimState);
			if (inSwimState) {
				pc->NotifyAnimationGraph("SwimStop");
			}
		}
	}
}
