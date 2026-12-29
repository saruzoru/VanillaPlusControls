// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "player_step.h"
#include "tdm_builtin.h"

#include "beast_first_person.h"
#include "config.h"
#include "dodge_sneak.h"
#include "dual_mounted.h"
#include "offsets.h"
#include "keys.h"
#include "movement_sprint_jump.h"

namespace VPC::TDMBuiltin
{
	namespace
	{
		struct TDM_IVTDM1_Minimal
		{
			virtual unsigned long GetTDMThreadId() const noexcept = 0;
			virtual bool GetDirectionalMovementState() const noexcept = 0;
			virtual bool GetTargetLockState() const noexcept = 0;
			virtual RE::ActorHandle GetCurrentTarget() const noexcept = 0;
		};
		TDM_IVTDM1_Minimal* g_extTDM{ nullptr };

		using FnProcessThumbstick = void (*)(RE::PlayerInputHandler*, RE::ThumbstickEvent*, RE::PlayerControlsData*);
		using FnProcessButton = void (*)(RE::PlayerInputHandler*, RE::ButtonEvent*, RE::PlayerControlsData*);
		using FnGamepadProcessInput = void (*)(RE::BSWin32GamepadDevice*, std::int32_t, std::int32_t, float, float, float&, float&);
		using FnProjectileGetLinVel = void (*)(RE::Projectile*, RE::NiPoint3&);
		using FnSetFreeRotationMode = void (*)(RE::ThirdPersonState*, bool);
		using FnActorSetRotationZ = void (*)(RE::Actor*, float);
		using FnAIProcessSetRotSpeedZ = void (*)(RE::AIProcess*, float);

		FnProcessThumbstick g_origMoveThumbstick{ nullptr };
		FnProcessButton g_origMoveButton{ nullptr };
		FnProcessThumbstick g_origLookThumbstick{ nullptr };
		using FnProcessMouseMove = void (*)(RE::PlayerInputHandler*, RE::MouseMoveEvent*, RE::PlayerControlsData*);
		FnProcessMouseMove g_origLookMouseMove{ nullptr };
		float g_mouseFlickAcc{ 0.0f };
		bool g_mouseFlickArmed{ true };
		std::atomic_bool g_zoomModHeld{ false };

		bool GameplayKeysFree()
		{
			auto* ui = RE::UI::GetSingleton();
			if (ui && (ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME))) return false;

			using FnBlocking = bool (*)();
			static const auto s_blocking = [] {
				auto* m = ::GetModuleHandleW(L"SKSEMenuFramework.dll");
				return m ? reinterpret_cast<FnBlocking>(::GetProcAddress(m, "IsAnyBlockingWindowOpened")) : nullptr;
			}();
			if (s_blocking && s_blocking()) return false;
			auto* map = RE::ControlMap::GetSingleton();
			return !map || map->IsFightingControlsEnabled();
		}
		std::chrono::steady_clock::time_point g_mouseFlickAt{};
		FnProcessButton g_origTogglePOVButton{ nullptr };
		FnProcessButton g_origThirdPersonButton{ nullptr };
		FnProcessButton g_origFirstPersonButton{ nullptr };
		FnGamepadProcessInput g_origGamepadInput{ nullptr };
		FnProjectileGetLinVel g_origArrowVel{ nullptr };
		FnProjectileGetLinVel g_origMissileVel{ nullptr };
		FnSetFreeRotationMode g_origSetFreeRotationMode{ nullptr };
		FnActorSetRotationZ g_origActorSetRotationZ1{ nullptr };
		FnActorSetRotationZ g_origActorSetRotationZ2{ nullptr };
		FnAIProcessSetRotSpeedZ g_origSetRotSpeedZ1{ nullptr };
		FnAIProcessSetRotSpeedZ g_origSetRotSpeedZ2{ nullptr };
		FnAIProcessSetRotSpeedZ g_origSetRotSpeedZ3{ nullptr };

		float g_rawMoveX{ 0.0f };
		float g_rawMoveY{ 0.0f };
		bool g_keyW{ false }, g_keyA{ false }, g_keyS{ false }, g_keyD{ false };
		std::uint32_t g_keyCodeW{ 0 }, g_keyCodeA{ 0 }, g_keyCodeS{ 0 }, g_keyCodeD{ 0 };
		float g_targetYawRad{ 0.0f };
		bool g_hasDesiredYaw{ false };
		bool g_sneakStrafe{ false };
		std::atomic<std::uint64_t> g_lastSteeringTick{ 0 };

		bool SteeringReady() noexcept
		{
			const auto last = g_lastSteeringTick.load(std::memory_order_relaxed);
			return last && ::GetTickCount64() - last < 500;
		}

		std::atomic_int g_attackPhase{ 0 };
		thread_local bool g_internalYawWrite{ false };

		RE::ActorHandle g_lockedTarget{};
		bool g_r3Tracking{ false };
		bool g_r3TriggeredLock{ false };
		float g_r3HoldSecs{ 0.0f };
		float g_rsSwitchCooldown{ 0.0f };

		float WrapPi(float a)
		{
			constexpr float kPi = 3.14159265f;
			while (a > kPi) a -= 2.0f * kPi;
			while (a < -kPi) a += 2.0f * kPi;
			return a;
		}

		float RotateTowards(float cur, float target, float maxStep)
		{
			const float diff = WrapPi(target - cur);
			if (std::abs(diff) <= maxStep) return target;
			return WrapPi(cur + (diff > 0.0f ? maxStep : -maxStep));
		}

		bool IsPlayerAIDriven(RE::PlayerCharacter* pc) noexcept
		{
			if (!pc) return false;
			const auto& pf = pc->GetPlayerFlags();
			return pf.aiControlledToPos || pf.aiControlledFromPos || pf.aiControlledPackage;
		}

		RE::ThirdPersonState* GetActiveThirdPersonState(RE::PlayerCamera* cam) noexcept
		{
			if (!cam) return nullptr;
			auto* tp = cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson) ? cam->currentState.get() : nullptr;
			if (!tp || cam->currentState.get() != tp) return nullptr;
			return skyrim_cast<RE::ThirdPersonState*>(tp);
		}

		bool CastAims(RE::PlayerCharacter* pc)
		{
			static std::chrono::steady_clock::time_point s_last{};
			static bool s_was = false;
			const auto now = std::chrono::steady_clock::now();
			auto* st = pc ? pc->AsActorState() : nullptr;
			bool drawn = st && st->IsWeaponDrawn();
			for (const bool left : { true, false }) {
				if (!drawn) break;
				const auto* held = pc->GetEquippedObject(left);
				const auto* weapon = held ? held->As<RE::TESObjectWEAP>() : nullptr;
				if (!held || !(weapon ? weapon->IsStaff() : held->As<RE::MagicItem>() != nullptr)) continue;
				const auto* caster = pc->GetMagicCaster(left ? RE::MagicSystem::CastingSource::kLeftHand : RE::MagicSystem::CastingSource::kRightHand);
				if (!caster || !caster->currentSpell || caster->state == RE::MagicCaster::State::kNone) continue;
				bool aimed = caster->currentSpell->GetDelivery() != RE::MagicSystem::Delivery::kSelf;
				for (const auto* effect : caster->currentSpell->effects) {
					aimed = aimed || (effect && effect->baseEffect && effect->baseEffect->data.primaryAV == RE::ActorValue::kWardPower);
				}
				if (aimed) s_last = now;
			}
			const bool aims = drawn && now - s_last < std::chrono::milliseconds(350);
			if (aims != s_was) {
				s_was = aims;
				static int s_logs = 0;
				auto* cam = RE::PlayerCamera::GetSingleton();
				auto* tps = cam && cam->currentState && !cam->IsInFirstPerson() ? skyrim_cast<RE::ThirdPersonState*>(cam->currentState.get()) : nullptr;
				if (GetConfig().logDiagnostics && tps && s_logs++ < 120) {
					logger::info("Cast turn: {}, {:.0f} deg off the camera{}", aims ? "on" : "off", WrapPi(tps->freeRotation.x) * 57.2958f, Offsets::InMidair(pc) ? ", in the air" : "");
				}
			}
			return aims;
		}

		bool IsBuiltinDirectionalActiveNow(RE::PlayerCharacter* pc, RE::PlayerCamera* cam, bool& outStrafeLockMode) noexcept
		{
			outStrafeLockMode = false;
			const auto& cfg = GetConfig();

			if (!cfg.enabled || !GetExternalMods().UseBuiltinTDM() || !pc || !cam || !SteeringReady()) return false;
			if (pc->IsOnMount() || cam->IsInFirstPerson()) return false;
			if (!GetActiveThirdPersonState(cam)) return false;
			if (IsPlayerAIDriven(pc)) return false;

			if (pc->IsAnimationDriven() && !Dodge::IsDodging(pc) && !DualMounted::IsHoldingAttack()) {
				auto* stA = pc->AsActorState();
				const auto atk = stA ? stA->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
				const bool meleeAttack = atk != RE::ATTACK_STATE_ENUM::kNone && atk < RE::ATTACK_STATE_ENUM::kBowDraw;
				if (!meleeAttack || pc->IsInKillMove() || !GetConfig().attackSteering) return false;
				static bool s_logged = false;
				if (!s_logged && GetConfig().logDiagnostics) {
					s_logged = true;
					logger::info("Attack turn: animation-driven attack turns too (first seen, attack state {})", static_cast<int>(atk));
				}
			}

			auto* st = pc->AsActorState();
			const bool drawn = st && st->IsWeaponDrawn();
			const int style = drawn ? cfg.directionalDrawn : cfg.directionalSheathed;

			const auto atkA = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
			const bool aiming = atkA >= RE::ATTACK_STATE_ENUM::kBowDraw && atkA <= RE::ATTACK_STATE_ENUM::kFired;
			outStrafeLockMode = static_cast<bool>(g_lockedTarget) || (pc->IsBlocking() && cfg.faceCrosshairWhileBlocking && !DualMounted::IsBlockSprinting()) ||
				(cfg.faceCrosshairWhileAiming && (aiming || CastAims(pc)));
			if (outStrafeLockMode) return true;
			if (!cfg.directionalMovement || style == 0) return false;
			if (style == 1 && pc->IsInCombat()) return false;
			return true;
		}

		std::atomic<float> g_markerX{ 0.0f }, g_markerY{ 0.0f };
		std::atomic_bool g_markerVisible{ false };

		void UpdateLockMarker(RE::PlayerCharacter* pc)
		{
			const auto& cfg = GetConfig();
			bool visible = false;
			if (cfg.enabled && cfg.targetLockMarker && g_lockedTarget && pc) {
				auto tgt = g_lockedTarget.get();
				auto* cam = RE::Main::WorldRootCamera();
				if (tgt && cam && tgt->Is3DLoaded()) {
					RE::NiPoint3 pt = tgt->GetPosition();
					bool haveNode = false;
					if (auto* root = tgt->Get3D(false)) {
						for (const char* n : { "NPC Spine2 [Spn2]", "NPC Spine1 [Spn1]" }) {
							if (auto* node = root->GetObjectByName(n)) {
								pt = node->world.translate;
								haveNode = true;
								break;
							}
						}
					}
					if (!haveNode) pt.z += tgt->GetHeight() * 0.65f;
					float x = 0.0f, y = 0.0f, z = 0.0f;
					if (cam->WorldPtToScreenPt3(pt, x, y, z, 1e-5f) && z > 0.0f && x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f) {
						g_markerX.store(x);
						g_markerY.store(1.0f - y);
						visible = true;
					}
				}
			}
			g_markerVisible.store(visible);
		}

		bool ZoomModifierHeld(const Config& cfg);

		void LogCameraChanges(RE::PlayerCharacter* pc, RE::PlayerCamera* cam)
		{
			if (!GetConfig().logDiagnostics || !pc || !cam || !cam->currentState) return;
			static int s_lines = 0;
			static int s_state = -1;
			static float s_zoom = -100.0f, s_fov = -1.0f;
			static bool s_sprint = false;
			const int state = static_cast<int>(cam->currentState->id);
			float zoom = s_zoom;
			if (auto* tps = skyrim_cast<RE::ThirdPersonState*>(cam->currentState.get())) zoom = tps->targetZoomOffset;
			const float fov = cam->GetRuntimeData2().worldFOV;
			const auto* st = pc->AsActorState();
			const bool sprint = st && st->IsSprinting();
			const bool sprintChanged = sprint != s_sprint;
			std::string what;
			if (state != s_state && s_state >= 0) what += fmt::format("view {} -> {}; ", s_state, state);
			if (s_zoom > -99.0f && std::abs(zoom - s_zoom) > 0.02f) what += fmt::format("zoom {:.2f} -> {:.2f}; ", s_zoom, zoom);
			if (s_fov > 0.0f && std::abs(fov - s_fov) > 0.3f) what += fmt::format("FOV {:.1f} -> {:.1f}; ", s_fov, fov);
			if (s_lines < 80 && (!what.empty() || (sprintChanged && s_state >= 0))) {
				++s_lines;
				logger::info("Camera: {}sprinting {}{} (sprint key {}), locked {}, zoom modifier {}", what, s_sprint ? "yes" : "no",
					sprintChanged ? (sprint ? " -> yes" : " -> no") : "", Movement::IsSprintHeld() ? "down" : "up",
					g_lockedTarget ? "yes" : "no", ZoomModifierHeld(GetConfig()) ? "held" : "up");
			}
			s_state = state;
			s_zoom = zoom;
			s_fov = fov;
			s_sprint = sprint;

			if (auto* tps = skyrim_cast<RE::ThirdPersonState*>(cam->currentState.get())) {
				static int s_offLines = 0;
				static RE::NiPoint3 s_exp{ 1e9f, 0, 0 }, s_act{ 1e9f, 0, 0 };
				const auto& e = tps->posOffsetExpected;
				const auto& a = tps->posOffsetActual;
				if (s_offLines < 120 && (e.GetDistance(s_exp) >= 2.0f || a.GetDistance(s_act) >= 2.0f)) {
					if (s_exp.x < 1e8f) {
						++s_offLines;
						logger::info("Camera offset: expected ({:.1f}, {:.1f}, {:.1f}) actual ({:.1f}, {:.1f}, {:.1f}); bow sprint {}, carry {}, sprinting {}",
							e.x, e.y, e.z, a.x, a.y, a.z, DualMounted::IsBowSprinting(), DualMounted::IsBowSprintCarry(), sprint);
					}
					s_exp = e;
					s_act = a;
				}
			}
		}

		void SetPlayerYawPreservingCamera(RE::PlayerCharacter* pc, RE::ThirdPersonState* tps, float nextYaw)
		{
			if (!pc) return;
			const float prevYaw = pc->GetAngleZ();
			const float dYaw = WrapPi(nextYaw - prevYaw);
			g_internalYawWrite = true;
			pc->SetHeading(nextYaw);
			g_internalYawWrite = false;
			if (tps && tps->freeRotationEnabled) {
				tps->freeRotation.x = WrapPi(tps->freeRotation.x - dYaw);
			}
		}

		bool IsValidLockTarget(const RE::PlayerCharacter* pc, const RE::Actor* a)
		{
			if (!pc || !a || a == pc || a->IsDead() || a->IsDisabled()) return false;
			if (!a->Is3DLoaded()) return false;
			const auto d = pc->GetPosition().GetDistance(a->GetPosition());
			if (d > GetConfig().targetLockDistance) return false;
			return const_cast<RE::Actor*>(a)->IsHostileToActor(const_cast<RE::PlayerCharacter*>(pc)) || a->IsInCombat();
		}

		struct MeleeAim
		{
			using Clock = std::chrono::steady_clock;
			RE::ActorHandle target{}, challenger{};
			Clock::time_point seen{}, since{};
			float camera{}, steering{};
			bool moving{};
			std::uint32_t swing{};
		};
		MeleeAim g_meleeAim;
		std::atomic_uint32_t g_aimSwing{ 0 };

		struct MeleeChoice
		{
			RE::ActorHandle handle{};
			RE::FormID id{};
			float yaw{}, range{};
		};

		MeleeChoice ChooseMeleeAim(RE::PlayerCharacter* pc, const RE::ActorHandle& best, const MeleeAim& previous,
			float camera, float steering, float angle, bool moving, bool windup, MeleeAim::Clock::time_point now)
		{
			auto check = [&](const RE::ActorHandle& handle, bool recheck) -> MeleeChoice {
				auto actor = handle.get();
				if (!actor || actor->IsPlayerTeammate()) return {};
				const auto dp = actor->GetPosition() - pc->GetPosition();
				const float range = std::hypot(dp.x, dp.y);
				const float yaw = std::atan2(dp.x, dp.y);
				if (!(range <= 500.0f && std::abs(WrapPi(yaw - steering)) <= angle)) return {};
				if (recheck) {
					const float dist = dp.Length();
					if (!IsValidLockTarget(pc, actor.get()) || dist < 10.0f ||
						(dp.x * std::sin(camera) + dp.y * std::cos(camera)) / dist < 0.25f) return {};
				}
				return { handle, actor->GetFormID(), yaw, range };
			};
			const auto next = check(best, false);
			if (!next.handle || !windup) return next;
			const auto swing = g_aimSwing.load(std::memory_order_relaxed);
			g_meleeAim = { best, {}, now, now, camera, steering, moving, swing };
			if (!previous.target || previous.target == best || previous.swing != swing || now - previous.seen > 160ms ||
				previous.moving != moving || std::abs(WrapPi(camera - previous.camera)) > 0.001f ||
				std::abs(WrapPi(steering - previous.steering)) > 0.001f) return next;
			const auto since = best == previous.challenger ? previous.since : now;
			if (now - since >= 120ms) return next;
			const auto old = check(previous.target, true);
			if (!old.handle) return next;
			g_meleeAim.target = old.handle;
			g_meleeAim.challenger = best;
			g_meleeAim.since = since;
			return old;
		}

		bool LockStillValid(const RE::PlayerCharacter* pc, const RE::Actor* a)
		{
			if (!pc || !a || a == pc || a->IsDead() || a->IsDisabled() || !a->Is3DLoaded()) return false;
			return pc->GetPosition().GetDistance(a->GetPosition()) <= GetConfig().targetLockDistance * 1.25f;
		}

		RE::ActorHandle FindBestLockTarget(bool favorRight, bool switchOnly, bool reachBehind = false)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* cam = RE::PlayerCamera::GetSingleton();
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!pc || !cam || !lists) return {};

			float camYaw = pc->GetAngleZ();
			if (auto* tps = skyrim_cast<RE::ThirdPersonState*>(cam->currentState.get())) {
				camYaw = pc->GetAngleZ() + tps->freeRotation.x;
			}
			const auto pcPos = pc->GetPosition();
			const float fwdX = std::sin(camYaw), fwdY = std::cos(camYaw);
			RE::NiPoint3 eye = pcPos;
			if (cam->cameraRoot) eye = cam->cameraRoot->world.translate;

			auto* nicam = RE::Main::WorldRootCamera();
			auto inView = [&](RE::Actor* a) {
				RE::NiPoint3 pt = a->GetPosition();
				pt.z += a->GetHeight() * 0.6f;
				float x = 0.0f, y = 0.0f, z = 0.0f;
				if (nicam && nicam->WorldPtToScreenPt3(pt, x, y, z, 1e-5f)) {
					return z > 0.0f && x > -0.02f && x < 1.02f;
				}
				const auto dp = a->GetPosition() - pcPos;
				return std::abs(WrapPi(std::atan2(dp.x, dp.y) - camYaw)) < 1.3f;
			};
			auto bearing = [&](RE::Actor* a) {
				const auto d = a->GetPosition() - eye;
				return std::atan2(d.x, d.y);
			};
			constexpr float kTwoPi = 6.2831853f;
			float ref = camYaw;
			if (switchOnly && g_lockedTarget) {
				if (auto cur = g_lockedTarget.get(); cur) ref = bearing(cur.get());
			}

			RE::ActorHandle best{};
			float bestScore = -1e9f;
			RE::ActorHandle nearest{};
			float nearestDist = 1e9f;
			for (auto& h : lists->highActorHandles) {
				auto a = h.get();
				if (!IsValidLockTarget(pc, a.get())) continue;
				if (switchOnly && h == g_lockedTarget) continue;
				const auto dp = a->GetPosition() - pcPos;
				const float dist = dp.Length();
				if (dist < 10.0f) continue;
				if (switchOnly) {
					if (!inView(a.get()) && !a->IsInCombat()) continue;
					float step = favorRight ? WrapPi(bearing(a.get()) - ref) : WrapPi(ref - bearing(a.get()));
					if (step < 0.0f) step += kTwoPi;
					if (step < 1e-3f) step += kTwoPi;
					const float score = -step - dist * 1e-6f;
					if (score > bestScore) {
						bestScore = score;
						best = h;
					}
					continue;
				}
				const float dot = (dp.x * fwdX + dp.y * fwdY) / dist;
				if (dot >= 0.25f) {
					const float score = dot * 1000.0f - dist * 0.2f;
					if (score > bestScore) {
						bestScore = score;
						best = h;
					}
				} else if (reachBehind && a->IsInCombat() && dist < nearestDist) {
					nearestDist = dist;
					nearest = h;
				}
			}
			if (!best && reachBehind) return nearest;
			return best;
		}

		void ToggleTargetLock()
		{
			if (!GetConfig().targetLockEnabled || !GetExternalMods().UseBuiltinTDM()) return;
			if (g_lockedTarget) {
				g_lockedTarget.reset();
				return;
			}
			g_lockedTarget = FindBestLockTarget(false, false, true);
		}

		void HookedGamepadProcessInput(
			RE::BSWin32GamepadDevice* dev, std::int32_t a_rawX, std::int32_t a_rawY,
			float a_deadzoneMin, float a_deadzoneMax, float& a_outX, float& a_outY)
		{
			g_origGamepadInput(dev, a_rawX, a_rawY, a_deadzoneMin, a_deadzoneMax, a_outX, a_outY);
			const auto& cfg = GetConfig();
			if (!cfg.enabled || !GetExternalMods().UseBuiltinTDM() || !cfg.overrideControllerDeadzone) return;

			const float x = (std::abs(a_outX) < cfg.controllerAxialDeadzone) ? 0.0f : a_outX;
			const float y = (std::abs(a_outY) < cfg.controllerAxialDeadzone) ? 0.0f : a_outY;
			const float len = std::sqrt(x * x + y * y);
			if (len <= cfg.controllerRadialDeadzone) {
				a_outX = 0.0f;
				a_outY = 0.0f;
			} else {
				const float scaled = (len - cfg.controllerRadialDeadzone) / std::max(0.05f, 1.0f - cfg.controllerRadialDeadzone);
				const float k = std::clamp(scaled, 0.0f, 1.0f) / len;
				a_outX = x * k;
				a_outY = y * k;
			}
		}

		bool ProcessDirectionalMoveInput(const RE::NiPoint2& rawVec, const RE::NiPoint2& prevVec, RE::PlayerControlsData* data)
		{
			if (!data) return false;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* cam = RE::PlayerCamera::GetSingleton();
			bool strafeMode = false;
			if (!IsBuiltinDirectionalActiveNow(pc, cam, strafeMode)) {
				g_hasDesiredYaw = false;
				return false;
			}

			auto* tps = GetActiveThirdPersonState(cam);
			if (!tps) {
				g_hasDesiredYaw = false;
				return false;
			}
			tps->freeRotationEnabled = true;

			const float rawMag = std::sqrt(rawVec.x * rawVec.x + rawVec.y * rawVec.y);
			if (rawMag < 0.01f) {
				g_hasDesiredYaw = false;
				data->prevMoveVec = prevVec;
				data->moveInputVec = { 0.0f, 0.0f };
				return true;
			}

			if (strafeMode || g_sneakStrafe) {
				g_hasDesiredYaw = false;
				const float a = -tps->freeRotation.x;
				const float c = std::cos(a);
				const float s = std::sin(a);
				data->prevMoveVec = prevVec;
				data->moveInputVec = { rawVec.x * c - rawVec.y * s, rawVec.x * s + rawVec.y * c };
				return true;
			}

			const float worldCamYaw = WrapPi(pc->GetAngleZ() + tps->freeRotation.x);
			g_targetYawRad = WrapPi(worldCamYaw + std::atan2(rawVec.x, rawVec.y));
			g_hasDesiredYaw = true;
			data->prevMoveVec = prevVec;
			data->moveInputVec = { 0.0f, std::min(1.0f, rawMag) };
			return true;
		}

		void HookedMoveThumbstick(RE::PlayerInputHandler* self, RE::ThumbstickEvent* ev, RE::PlayerControlsData* data)
		{
			const RE::NiPoint2 prevVec = data ? data->moveInputVec : RE::NiPoint2{};
			g_origMoveThumbstick(self, ev, data);
			const RE::NiPoint2 afterVec = data ? data->moveInputVec : RE::NiPoint2{};
			if (ev && ev->IsLeft()) {
				g_rawMoveX = ev->xValue;
				g_rawMoveY = ev->yValue;
				if (data) {
					data->moveInputVec = prevVec;
					if (!ProcessDirectionalMoveInput({ ev->xValue, ev->yValue }, prevVec, data)) {
						data->moveInputVec = afterVec;
					}
				}
			}
		}

		void HookedMoveButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			const RE::NiPoint2 prevVec = data ? data->moveInputVec : RE::NiPoint2{};
			g_origMoveButton(self, ev, data);
			const RE::NiPoint2 afterVec = data ? data->moveInputVec : RE::NiPoint2{};
			if (!ev) return;
			auto* us = RE::UserEvents::GetSingleton();
			if (!us) return;

			const auto& ue = ev->QUserEvent();
			const bool down = ev->IsPressed();
			const std::uint32_t code = (ev->GetDevice() == RE::INPUT_DEVICE::kKeyboard) ? ev->GetIDCode() : 0u;
			bool isMoveKey = true;
			if (ue == us->forward || code == 0xC8u) { g_keyW = down; if (code) g_keyCodeW = code; }
			else if (ue == us->back || code == 0xD0u) { g_keyS = down; if (code) g_keyCodeS = code; }
			else if (ue == us->strafeLeft || code == 0xCBu) { g_keyA = down; if (code) g_keyCodeA = code; }
			else if (ue == us->strafeRight || code == 0xCDu) { g_keyD = down; if (code) g_keyCodeD = code; }
			else isMoveKey = false;

			if (!isMoveKey) {
				if (data && (std::abs(afterVec.x) > 0.01f || std::abs(afterVec.y) > 0.01f)) {
					g_rawMoveX = afterVec.x;
					g_rawMoveY = afterVec.y;
					data->moveInputVec = prevVec;
					if (!ProcessDirectionalMoveInput(afterVec, prevVec, data)) {
						data->moveInputVec = afterVec;
					}
				}
				return;
			}

			RE::NiPoint2 dir{
				(g_keyD ? 1.0f : 0.0f) - (g_keyA ? 1.0f : 0.0f),
				(g_keyW ? 1.0f : 0.0f) - (g_keyS ? 1.0f : 0.0f)
			};
			if (const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y); len > 1.0f) {
				dir.x /= len;
				dir.y /= len;
			}
			g_rawMoveX = dir.x;
			g_rawMoveY = dir.y;
			if (data) {
				data->moveInputVec = prevVec;
				if (!ProcessDirectionalMoveInput(dir, prevVec, data)) {
					data->moveInputVec = afterVec;
				}
			}
		}

		void HookedSetFreeRotationMode(RE::ThirdPersonState* tps, bool a_weaponSheathed)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* cam = RE::PlayerCamera::GetSingleton();
			bool strafeMode = false;
			if (tps && IsBuiltinDirectionalActiveNow(pc, cam, strafeMode) && tps == GetActiveThirdPersonState(cam)) {
				tps->freeRotationEnabled = true;
				auto* st = pc ? pc->AsActorState() : nullptr;
				if (pc && st && (IsActorMoving(st) || !a_weaponSheathed)) {
					pc->data.angle.x -= tps->freeRotation.y;
					tps->freeRotation.y = 0.0f;
				}
				return;
			}
			g_origSetFreeRotationMode(tps, a_weaponSheathed);
		}

		void AdjustFreeRotationForExternalActorYaw(RE::Actor* actor, float newAngleZ)
		{
			if (!actor || !actor->IsPlayerRef() || g_internalYawWrite) return;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* cam = RE::PlayerCamera::GetSingleton();
			bool strafeMode = false;
			if (!IsBuiltinDirectionalActiveNow(pc, cam, strafeMode)) return;
			auto* tps = GetActiveThirdPersonState(cam);
			if (tps && tps->freeRotationEnabled) {
				tps->freeRotation.x = WrapPi(tps->freeRotation.x - WrapPi(newAngleZ - actor->GetAngleZ()));
			}
		}

		void HookedActorSetRotationZ1(RE::Actor* actor, float angleZ)
		{
			AdjustFreeRotationForExternalActorYaw(actor, angleZ);
			g_origActorSetRotationZ1(actor, angleZ);
		}

		void HookedActorSetRotationZ2(RE::Actor* actor, float angleZ)
		{
			AdjustFreeRotationForExternalActorYaw(actor, angleZ);
			g_origActorSetRotationZ2(actor, angleZ);
		}

		float FilterRotationSpeedZ(RE::AIProcess* proc, float rotSpeed)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* cam = RE::PlayerCamera::GetSingleton();
			bool strafeMode = false;
			if (pc && proc && proc == pc->GetActorRuntimeData().currentProcess &&
				IsBuiltinDirectionalActiveNow(pc, cam, strafeMode)) {
				return 0.0f;
			}
			return rotSpeed;
		}

		void HookedAIProcessSetRotSpeedZ1(RE::AIProcess* proc, float rotSpeed)
		{
			g_origSetRotSpeedZ1(proc, FilterRotationSpeedZ(proc, rotSpeed));
		}

		void HookedAIProcessSetRotSpeedZ2(RE::AIProcess* proc, float rotSpeed)
		{
			g_origSetRotSpeedZ2(proc, FilterRotationSpeedZ(proc, rotSpeed));
		}

		void HookedAIProcessSetRotSpeedZ3(RE::AIProcess* proc, float rotSpeed)
		{
			g_origSetRotSpeedZ3(proc, FilterRotationSpeedZ(proc, rotSpeed));
		}

		void HookedLookThumbstick(RE::PlayerInputHandler* self, RE::ThumbstickEvent* ev, RE::PlayerControlsData* data)
		{
			const auto& cfg = GetConfig();
			if (cfg.enabled && cfg.targetLockEnabled && cfg.targetLockUseRightThumbstick && g_lockedTarget && ev && ev->IsRight()) {
				if (g_rsSwitchCooldown <= 0.0f && std::abs(ev->xValue) > 0.72f) {
					auto next = FindBestLockTarget(ev->xValue > 0.0f, true);
					if (next) {
						g_lockedTarget = next;
						g_rsSwitchCooldown = 0.30f;
					}
				}
				return;
			}
			g_origLookThumbstick(self, ev, data);
		}

		void HookedLookMouseMove(RE::PlayerInputHandler* self, RE::MouseMoveEvent* ev, RE::PlayerControlsData* data)
		{
			const auto& cfg = GetConfig();
			if (cfg.enabled && cfg.targetLockEnabled && cfg.targetLockMouseSwitch && g_lockedTarget && ev && cfg.targetLockMouseMode == 1) {
				return;
			}
			if (cfg.enabled && cfg.targetLockEnabled && cfg.targetLockMouseSwitch && g_lockedTarget && ev) {
				const auto now = std::chrono::steady_clock::now();
				if (now - g_mouseFlickAt > std::chrono::milliseconds(150)) g_mouseFlickArmed = true;
				if (now - g_mouseFlickAt > std::chrono::milliseconds(100)) g_mouseFlickAcc = 0.0f;
				g_mouseFlickAt = now;
				g_mouseFlickAcc = g_mouseFlickAcc * 0.85f + static_cast<float>(ev->mouseInputX);
				if (g_mouseFlickArmed && g_rsSwitchCooldown <= 0.0f && std::abs(g_mouseFlickAcc) >= cfg.targetLockMouseFlick) {
					g_mouseFlickArmed = false;
					if (auto next = FindBestLockTarget(g_mouseFlickAcc > 0.0f, true)) {
						g_lockedTarget = next;
						g_rsSwitchCooldown = 0.35f;
						if (cfg.logDiagnostics) logger::info("Target lock: switched {} by a mouse flick", g_mouseFlickAcc > 0.0f ? "right" : "left");
					}
					g_mouseFlickAcc = 0.0f;
				}
				return;
			}
			g_origLookMouseMove(self, ev, data);
		}

		std::chrono::steady_clock::time_point g_lockLostAt{};

		bool ZoomModifierHeld(const Config& cfg)
		{
			return cfg.customKeys ? (cfg.keyZoomModifier > 0 && g_zoomModHeld.load()) : (::GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
		}

		bool WheelBelongsToLock(const Config& cfg)
		{
			if (!cfg.enabled || !cfg.targetLockEnabled || !cfg.targetLockMouseSwitch || cfg.targetLockMouseMode != 1 ||
				!GetExternalMods().UseBuiltinTDM() || ZoomModifierHeld(cfg)) return false;
			return static_cast<bool>(g_lockedTarget) || std::chrono::steady_clock::now() - g_lockLostAt < std::chrono::milliseconds(1000);
		}

		bool HandleLockWheel(RE::ButtonEvent* ev)
		{
			const auto& cfg = GetConfig();
			if (!ev || ev->GetDevice() != RE::INPUT_DEVICE::kMouse) return false;
			auto* ue = RE::UserEvents::GetSingleton();
			const auto& name = ev->QUserEvent();
			if (!ue || (name != ue->zoomIn && name != ue->zoomOut)) return false;
			if (WheelBelongsToLock(cfg)) return true;
			if (cfg.logDiagnostics && g_lockedTarget && ev->IsDown()) {
				static int s_logged = 0;
				if (s_logged++ < 20) logger::info("Target lock: wheel passed to the camera as zoom (zoom modifier held {})", ZoomModifierHeld(cfg));
			}
			return false;
		}

		bool HandleGamepadPOV(RE::ButtonEvent* ev);

		bool ViewControl(RE::ButtonEvent* ev, const RE::BSFixedString& control)
		{
			const auto& name = ev->QUserEvent();
			if (name == control) return true;
			if ((name.c_str() && *name.c_str()) || !BeastFirstPerson::HeadViewReady()) return false;
			const auto* map = RE::ControlMap::GetSingleton();
			if (!map || Keys::KeyCode(*ev) == 0) return false;
			const auto code = map->GetMappedKey(control, ev->GetDevice());
			return code != 0xFFu && code == ev->GetIDCode();
		}

		struct HeadTap
		{
			int key{ -1 };
			std::uint64_t at{};

			bool Take(int code, bool down, bool up, float held, float limit, std::uint64_t now)
			{
				if (down) {
					key = code;
					at = now;
				}
				if (!up || code != key) return false;
				key = -1;
				return held >= 0.0f && held < limit && std::abs(static_cast<float>(now - at) * 0.001f - held) < 0.4f;
			}
		};
		HeadTap g_headTap;

		bool HeadZoom(bool in, bool down, bool shown, bool nearest)
		{
			if (!shown && !(in && nearest)) return false;
			if (down && in != shown) BeastFirstPerson::ToggleHeadView();
			return true;
		}

		bool HeadButton(RE::ButtonEvent* ev)
		{
			if (!ev || !BeastFirstPerson::HeadViewReady()) return false;
			const auto* ue = RE::UserEvents::GetSingleton();
			if (!ue) return false;
			const bool pov = ViewControl(ev, ue->togglePOV);
			const bool in = !pov && ViewControl(ev, ue->zoomIn);
			if (!pov && !in && !ViewControl(ev, ue->zoomOut)) return false;
			if (GetExternalMods().hasTDM && !GetExternalMods().UseBuiltinTDM()) {
				if (pov && ev->GetDevice() == RE::INPUT_DEVICE::kGamepad) return false;
				if (!pov && (!g_extTDM || g_extTDM->GetTargetLockState())) return false;
			}
			if (!GameplayKeysFree()) {
				g_headTap = {};
				return false;
			}
			const auto setting = [](const char* key, float fallback) {
				auto* ini = RE::INISettingCollection::GetSingleton();
				auto* v = ini ? ini->GetSetting(key) : nullptr;
				const float value = v ? v->GetFloat() : fallback;
				return std::isfinite(value) ? value : fallback;
			};
			if (pov) {
				if (g_headTap.Take(Keys::KeyCode(*ev), ev->IsDown(), ev->Value() == 0.0f, ev->HeldDuration(),
					setting("f1st3rdSwitchDelay:Camera", 0.25f), ::GetTickCount64())) BeastFirstPerson::ToggleHeadView();
				return true;
			}
			const auto* map = RE::ControlMap::GetSingleton();
			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!map || !map->IsWheelZoomControlsEnabled() || !cam || !cam->currentState || !cam->IsInThirdPerson()) return false;
			if (ev->GetDevice() == RE::INPUT_DEVICE::kMouse && WheelBelongsToLock(GetConfig())) return true;
			const auto* state = static_cast<const RE::ThirdPersonState*>(cam->currentState.get());
			const bool nearest = std::min(state->targetZoomOffset, state->currentZoomOffset) <= setting("fMinCurrentZoom:Camera", -0.2f) + 0.02f;
			return HeadZoom(in, ev->IsDown(), BeastFirstPerson::HeadViewWanted(), nearest);
		}

		void HookedThirdPersonButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			if (HandleGamepadPOV(ev) || HandleLockWheel(ev) || HeadButton(ev)) return;
			g_origThirdPersonButton(self, ev, data);
		}

		void HookedFirstPersonButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			if (HandleGamepadPOV(ev) || HandleLockWheel(ev)) return;
			g_origFirstPersonButton(self, ev, data);
		}

		bool DecideGamepadPOV(RE::ButtonEvent* ev, const Config& cfg)
		{
			auto* cam = RE::PlayerCamera::GetSingleton();
			const bool povCamera = cam && (cam->IsInFirstPerson() || cam->IsInThirdPerson());
			const auto* map = RE::ControlMap::GetSingleton();
			const auto* controls = RE::PlayerControls::GetSingleton();
			const bool may = map && map->IsPOVSwitchControlsEnabled() && controls && !controls->data.povScriptMode && !controls->data.povBeastMode;
			auto switchView = [cam, may] {
				if (BeastFirstPerson::HeadViewReady()) {
					if (GameplayKeysFree()) BeastFirstPerson::ToggleHeadView();
					return;
				}
				if (!may) return;
				if (cam->IsInFirstPerson()) cam->ForceThirdPerson();
				else cam->ForceFirstPerson();
			};
			if (ev->IsDown()) {
				if (!povCamera) {
					g_r3Tracking = false;
					return false;
				}
				g_r3Tracking = true;
				g_r3TriggeredLock = false;
				g_r3HoldSecs = 0.0f;
				return true;
			}
			if (!g_r3Tracking) return false;
			if (ev->IsHeld()) {
				if (ev->HeldDuration() >= cfg.targetLockPOVHoldDuration && !g_r3TriggeredLock) {
					g_r3TriggeredLock = true;
					if (!cfg.r3TapLocks) ToggleTargetLock();
					else if (cam && (cam->IsInFirstPerson() || cam->IsInThirdPerson())) switchView();
				}
				return true;
			}
			if (ev->Value() == 0.0f) {
				g_r3Tracking = false;
				if (!g_r3TriggeredLock) {
					if (cfg.r3TapLocks) ToggleTargetLock();
					else if (cam && (cam->IsInFirstPerson() || cam->IsInThirdPerson())) switchView();
					else return false;
				}
				return true;
			}
			return true;
		}

		bool SharesPOV(RE::ButtonEvent* ev, const Config& cfg)
		{
			if (!cfg.enabled || !GetExternalMods().UseBuiltinTDM() || !cfg.targetLockEnabled || !cfg.targetLockUsePOVSwitchGamepad || !ev ||
				ev->GetDevice() != RE::INPUT_DEVICE::kGamepad) {
				return false;
			}
			if (cfg.customKeys && cfg.padLock > 0) return false;
			auto* ue = RE::UserEvents::GetSingleton();
			return ue && ViewControl(ev, ue->togglePOV);
		}

		bool HandleGamepadPOV(RE::ButtonEvent* ev)
		{
			const auto& cfg = GetConfig();
			if (!SharesPOV(ev, cfg)) return false;
			static const RE::ButtonEvent* s_ev = nullptr;
			static float s_held = -1.0f, s_value = -1.0f;
			static bool s_taken = false;
			if (ev == s_ev && ev->HeldDuration() == s_held && ev->Value() == s_value) return s_taken;
			s_ev = ev;
			s_held = ev->HeldDuration();
			s_value = ev->Value();
			s_taken = DecideGamepadPOV(ev, cfg);
			return s_taken;
		}

		void HookedTogglePOVButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			if (HandleGamepadPOV(ev) || HeadButton(ev)) return;
			g_origTogglePOVButton(self, ev, data);
		}

		void HeadOnlyPOV(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			if (!HeadButton(ev)) g_origTogglePOVButton(self, ev, data);
		}

		void HeadOnlyThird(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			if (!HeadButton(ev)) g_origThirdPersonButton(self, ev, data);
		}

		void SteerProjectileTowardLock(RE::Projectile* proj, RE::NiPoint3& vel, std::int32_t aimType)
		{
			if (!GetConfig().enabled || !GetConfig().targetLockEnabled || !GetConfig().aimAssist || aimType == 0 || !g_lockedTarget || !proj) return;
			auto* shooter = proj->GetActorCause() ? proj->GetActorCause()->actor.get().get() : nullptr;
			if (!shooter || !shooter->IsPlayerRef()) return;
			auto target = g_lockedTarget.get();
			if (!target || target->IsDead()) return;

			const float speed = vel.Length();
			if (speed < 1.0f) return;
			auto tPos = target->GetPosition();
			tPos.z += 95.0f;
			auto dir = tPos - proj->GetPosition();
			const float d = dir.Length();
			if (d > 10.0f) {
				dir /= d;
				vel = dir * speed;
			}
		}

		void HookedArrowGetLinearVelocity(RE::Projectile* proj, RE::NiPoint3& outVel)
		{
			g_origArrowVel(proj, outVel);
			SteerProjectileTowardLock(proj, outVel, GetConfig().targetLockArrowAimType);
		}

		void HookedMissileGetLinearVelocity(RE::Projectile* proj, RE::NiPoint3& outVel)
		{
			g_origMissileVel(proj, outVel);
			SteerProjectileTowardLock(proj, outVel, GetConfig().targetLockMissileAimType);
		}

		class LockKeyInputSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			static LockKeyInputSink* GetSingleton() { static LockKeyInputSink s; return &s; }
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_ev, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				if (!a_ev || !*a_ev || !GetConfig().enabled) return RE::BSEventNotifyControl::kContinue;
				const bool builtin = GetExternalMods().UseBuiltinTDM();
				const auto* controls = BeastFirstPerson::HeadViewReady() ? RE::PlayerControls::GetSingleton() : nullptr;
				const bool head = controls && (builtin || controls->data.povBeastMode);
				const bool lock = GetConfig().targetLockEnabled && builtin;
				if (!head && !lock) return RE::BSEventNotifyControl::kContinue;
				auto* ui = RE::UI::GetSingleton();
				if (ui && ui->GameIsPaused()) {
					g_headTap = {};
					g_zoomModHeld.store(false);
					return RE::BSEventNotifyControl::kContinue;
				}

				const auto& cfg = GetConfig();
				for (auto* ev = *a_ev; ev; ev = ev->next) {
					auto* btn = ev->AsButtonEvent();
					if (!btn) continue;

					if (head && !HandleGamepadPOV(btn) && !HandleLockWheel(btn)) HeadButton(btn);
					if (!lock) continue;
					const int code = Keys::KeyCode(*btn);
					if (code == 0) continue;
					if (cfg.customKeys && cfg.keyZoomModifier > 0 && code == cfg.keyZoomModifier) g_zoomModHeld.store(btn->Value() > 0.0f);
					if (!btn->IsDown()) continue;
					if (code == cfg.targetLockKey || (cfg.customKeys && cfg.padLock > 0 && code == cfg.padLock)) {
						if (GameplayKeysFree()) ToggleTargetLock();
						continue;
					}

					if ((code == 264 || code == 265) && WheelBelongsToLock(cfg) && g_lockedTarget && GameplayKeysFree()) {
						const bool right = (code == 265) != cfg.targetLockWheelReverse;
						if (auto next = FindBestLockTarget(right, true)) {
							g_lockedTarget = next;
							if (cfg.logDiagnostics) logger::info("Target lock: switched {} by the mouse wheel", right ? "right" : "left");
						} else if (cfg.logDiagnostics) {
							logger::info("Target lock: mouse wheel {}, no other target in range", right ? "right" : "left");
						}
						continue;
					}
					if (cfg.customKeys && g_lockedTarget && GameplayKeysFree()) {
						const bool left = (cfg.keyTargetLeft > 0 && code == cfg.keyTargetLeft) || (cfg.padTargetLeft > 0 && code == cfg.padTargetLeft);
						const bool right = (cfg.keyTargetRight > 0 && code == cfg.keyTargetRight) || (cfg.padTargetRight > 0 && code == cfg.padTargetRight);
						if (left != right) {
							if (auto next = FindBestLockTarget(right, true)) {
								g_lockedTarget = next;
								if (cfg.logDiagnostics) logger::info("Target lock: switched {} by a custom key", right ? "right" : "left");
							}
						}
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		std::uintptr_t BranchTarget(std::uintptr_t a_site, std::uint8_t a_opcode) noexcept
		{
			__try {
				const auto* p = reinterpret_cast<const std::uint8_t*>(a_site);
				if (!p || p[0] != a_opcode) return 0;
				std::int32_t disp{};
				std::memcpy(&disp, p + 1, sizeof(disp));
				return a_site + 5 + static_cast<std::intptr_t>(disp);
			} __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}

		struct HookSite
		{
			const char* name;
			std::uintptr_t site;
			std::uint8_t opcode;
		};

		bool SitesShareCallee(const char* a_group, std::initializer_list<HookSite> a_sites, std::uintptr_t& a_callee)
		{
			const auto base = REL::Module::get().base();
			a_callee = 0;
			const HookSite* first = nullptr;
			for (const auto& s : a_sites) {
				const auto target = BranchTarget(s.site, s.opcode);
				if (!target) {
					logger::warn("{} check: {} at RVA {:X} is not a {} rel32", a_group, s.name, s.site - base, s.opcode == 0xE9 ? "JMP" : "CALL");
					return false;
				}
				if (!Offsets::IsInsideGameImage(target)) {
					logger::warn("{} check: {} at RVA {:X} goes to {:X}, outside the game (another plugin's hook), callee unproven",
						a_group, s.name, s.site - base, target);
					return false;
				}
				if (!first) {
					first = &s;
					a_callee = target;
				} else if (target != a_callee) {
					logger::warn("{} check: {} reaches RVA {:X} but {} reaches RVA {:X}: not the same function", a_group, s.name,
						target - base, first->name, a_callee - base);
					return false;
				}
			}
			return a_callee != 0;
		}

		bool StoresStackQword(std::uintptr_t a_call, std::uint8_t a_disp) noexcept
		{
			__try {
				const auto* p = reinterpret_cast<const std::uint8_t*>(a_call);
				for (std::ptrdiff_t back = 5; back <= 0x20; ++back) {
					const auto* q = p - back;
					if ((q[0] == 0x48 || q[0] == 0x4C) && q[1] == 0x89 && (q[2] & 0xC7) == 0x44 && q[3] == 0x24 && q[4] == a_disp) return true;
				}
				return false;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}

		bool GamepadLeftStickCallProven(std::uintptr_t a_site)
		{
			const auto base = REL::Module::get().base();
			const auto target = BranchTarget(a_site, 0xE8);
			if (!target || !Offsets::IsInsideGameImage(target)) {
				logger::warn("GamepadInput check: RVA {:X} is not a CALL into the game ({})", a_site - base,
					target ? "another plugin's hook is there" : "no E8");
				return false;
			}
			if (!StoresStackQword(a_site, 0x28) || !StoresStackQword(a_site, 0x30)) {
				logger::warn("GamepadInput check: the call at RVA {:X} does not get the outX / outY pointers", a_site - base);
				return false;
			}
			for (auto s = a_site + 5; s <= a_site + 0x80; ++s) {
				if (BranchTarget(s, 0xE8) == target && StoresStackQword(s, 0x28) && StoresStackQword(s, 0x30)) {
					logger::info("GamepadInput check: left stick RVA {:X} and right stick RVA {:X} both call RVA {:X}", a_site - base,
						s - base, target - base);
					return true;
				}
			}
			logger::warn("GamepadInput check: no right-stick call to the same function (RVA {:X}) after RVA {:X}", target - base,
				a_site - base);
			return false;
		}
	}

	bool LockTakesWheel(RE::ButtonEvent* ev) { return HandleLockWheel(ev); }

	float HoldForView(RE::ButtonEvent* ev)
	{
		const auto& cfg = GetConfig();
		return cfg.r3TapLocks && SharesPOV(ev, cfg) ? cfg.targetLockPOVHoldDuration : 0.0f;
	}

	bool GetLockMarker(float& x, float& y)
	{
		if (!g_markerVisible.load() || !GetConfig().enabled || !GetExternalMods().UseBuiltinTDM()) return false;
		x = g_markerX.load();
		y = g_markerY.load();
		return true;
	}

	bool IsPlayerAIControlled(RE::PlayerCharacter* a_pc)
	{
		if (!a_pc) return false;
		if (IsPlayerAIDriven(a_pc)) return true;

		const bool byController = a_pc->GetActorRuntimeData().movementController && !a_pc->GetPlayerControls();
		if (GetConfig().logDiagnostics) {
			static int s_last = -1;
			static int s_logged = 0;
			if (s_last != (byController ? 1 : 0) && s_logged++ < 60) {
				logger::info("Player controls: movement controller {} the player", byController ? "does NOT follow" : "follows");
			}
			s_last = byController ? 1 : 0;
		}
		return byController;
	}

	void Install()
	{
		if (!GetExternalMods().UseBuiltinTDM()) {
			logger::info("Built-in TDM disabled (external TrueDirectionalMovement.dll={}): zero TDM hooks installed",
				GetExternalMods().hasTDM);
			return;
		}

		const bool isAE = REL::Module::IsAE();
		REL::Relocation<std::uintptr_t> gpSite{ Offsets::GamepadProcessInput };
		const auto gpCall = gpSite.address() + Offsets::GamepadLeftStickCallOffset;
		const bool gpProven = GamepadLeftStickCallProven(gpCall);
		if (isAE || gpProven) {
			if (isAE && !gpProven) logger::warn("GamepadInput check failed on AE: installing as before (AE site from TDM's PDB)");
			g_origGamepadInput = Offsets::InstallVerifiedOpcode5("GamepadInput", gpCall, 0xE8, &HookedGamepadProcessInput);
		} else {
			logger::warn("GamepadInput hook NOT installed: call target unproven on this runtime (controller deadzone override off)");
		}

		REL::Relocation<std::uintptr_t> moveVtbl{ RE::VTABLE_MovementHandler[0] };
		g_origMoveThumbstick = reinterpret_cast<FnProcessThumbstick>(moveVtbl.write_vfunc(InputSlot(0x02), &HookedMoveThumbstick));
		g_origMoveButton = reinterpret_cast<FnProcessButton>(moveVtbl.write_vfunc(InputSlot(0x04), &HookedMoveButton));

		REL::Relocation<std::uintptr_t> lookVtbl{ RE::VTABLE_LookHandler[0] };
		g_origLookThumbstick = reinterpret_cast<FnProcessThumbstick>(lookVtbl.write_vfunc(InputSlot(0x02), &HookedLookThumbstick));
		if (!REL::Module::IsVR()) {
			g_origLookMouseMove = reinterpret_cast<FnProcessMouseMove>(lookVtbl.write_vfunc(InputSlot(0x03), &HookedLookMouseMove));
		}

		REL::Relocation<std::uintptr_t> povVtbl{ RE::VTABLE_TogglePOVHandler[0] };
		g_origTogglePOVButton = reinterpret_cast<FnProcessButton>(povVtbl.write_vfunc(InputSlot(0x04), &HookedTogglePOVButton));
		REL::Relocation<std::uintptr_t> tpsInputVtbl{ RE::VTABLE_ThirdPersonState[1] };
		g_origThirdPersonButton = reinterpret_cast<FnProcessButton>(tpsInputVtbl.write_vfunc(InputSlot(0x04), &HookedThirdPersonButton));
		REL::Relocation<std::uintptr_t> fpsInputVtbl{ RE::VTABLE_FirstPersonState[1] };
		g_origFirstPersonButton = reinterpret_cast<FnProcessButton>(fpsInputVtbl.write_vfunc(InputSlot(0x04), &HookedFirstPersonButton));
		logger::info("Target lock: wheel / R3 hooks on the third- and first-person cameras {} / {}",
			g_origThirdPersonButton ? "installed" : "NOT installed", g_origFirstPersonButton ? "installed" : "NOT installed");

		REL::Relocation<std::uintptr_t> tpsVtbl{ RE::VTABLE_ThirdPersonState[0] };
		g_origSetFreeRotationMode = reinterpret_cast<FnSetFreeRotationMode>(tpsVtbl.write_vfunc(REL::Relocate(0x0D, 0x0D, 0x0E), &HookedSetFreeRotationMode));

		if (!REL::Module::IsVR()) {
		REL::Relocation<std::uintptr_t> rotSite1{ Offsets::ActorSetRotationCaller1 };
		REL::Relocation<std::uintptr_t> rotSite2{ Offsets::ActorSetRotationCaller2 };
		REL::Relocation<std::uintptr_t> rotSite3{ Offsets::AIProcessSetRotSpeedCaller3 };
		const auto pick = [isAE](std::ptrdiff_t a_se, std::ptrdiff_t a_ae) { return isAE ? a_ae : a_se; };
		const auto speedZ1 = rotSite1.address() + pick(Offsets::AIProcessSetRotSpeedZ1OffsetSE, Offsets::AIProcessSetRotSpeedZ1OffsetAE);
		const auto speedZ2 = rotSite1.address() + pick(Offsets::AIProcessSetRotSpeedZ2OffsetSE, Offsets::AIProcessSetRotSpeedZ2OffsetAE);
		const auto speedZ3 = rotSite3.address() + pick(Offsets::AIProcessSetRotSpeedZ3OffsetSE, Offsets::AIProcessSetRotSpeedZ3OffsetAE);
		const auto rotZ1 = rotSite1.address() + pick(Offsets::ActorSetRotationZ1OffsetSE, Offsets::ActorSetRotationZ1OffsetAE);
		const auto rotZ2 = rotSite2.address() + pick(Offsets::ActorSetRotationZ2OffsetSE, Offsets::ActorSetRotationZ2OffsetAE);
		const auto moduleBase = REL::Module::get().base();

		std::uintptr_t speedCallee = 0, rotCallee = 0;
		const bool speedProven = SitesShareCallee("SetRotationSpeedZ hooks", {
			{ "AIProcessSetRotSpeedZ1", speedZ1, 0xE8 },
			{ "AIProcessSetRotSpeedZ2", speedZ2, 0xE8 },
			{ "AIProcessSetRotSpeedZ3", speedZ3, 0xE9 } }, speedCallee);
		const bool rotProven = SitesShareCallee("SetRotationZ hooks", {
			{ "ActorSetRotationZ1", rotZ1, 0xE8 },
			{ "ActorSetRotationZ2", rotZ2, 0xE8 } }, rotCallee);
		if (speedProven) logger::info("SetRotationSpeedZ hooks check: the 3 sites reach one function (RVA {:X})", speedCallee - moduleBase);
		if (rotProven) {
			REL::Relocation<std::uintptr_t> setHeading{ RELOCATION_ID(36248, 37230) };
			logger::info("SetRotationZ hooks check: the 2 sites reach one function (RVA {:X}, Actor::SetHeading: {})",
				rotCallee - moduleBase, rotCallee == setHeading.address() ? "yes" : "no");
		}

		if (speedProven || isAE) {
			if (!speedProven) logger::warn("SetRotationSpeedZ hooks check failed on AE: installing as before (AE sites from TDM's PDB)");
			g_origSetRotSpeedZ1 = Offsets::InstallVerifiedOpcode5("AIProcessSetRotSpeedZ1", speedZ1, 0xE8, &HookedAIProcessSetRotSpeedZ1);
			g_origSetRotSpeedZ2 = Offsets::InstallVerifiedOpcode5("AIProcessSetRotSpeedZ2", speedZ2, 0xE8, &HookedAIProcessSetRotSpeedZ2);
			g_origSetRotSpeedZ3 = Offsets::InstallVerifiedOpcode5("AIProcessSetRotSpeedZ3", speedZ3, 0xE9, &HookedAIProcessSetRotSpeedZ3);
		} else {
			logger::warn("SetRotationSpeedZ hooks NOT installed: sites unproven on this runtime (the game's own turn speed is not muted while VPC steers)");
		}
		if (rotProven || isAE) {
			if (!rotProven) logger::warn("SetRotationZ hooks check failed on AE: installing as before (AE sites from TDM's PDB)");
			g_origActorSetRotationZ1 = Offsets::InstallVerifiedOpcode5("ActorSetRotationZ1", rotZ1, 0xE8, &HookedActorSetRotationZ1);
			g_origActorSetRotationZ2 = Offsets::InstallVerifiedOpcode5("ActorSetRotationZ2", rotZ2, 0xE8, &HookedActorSetRotationZ2);
		} else {
			logger::warn("SetRotationZ hooks NOT installed: sites unproven on this runtime (the camera does not follow outside heading changes)");
		}
		} else {
			logger::info("Rotation hooks not installed on VR (their functions are not in VR Address Library)");
		}

		REL::Relocation<std::uintptr_t> arrowVtbl{ RE::VTABLE_ArrowProjectile[0] };
		g_origArrowVel = reinterpret_cast<FnProjectileGetLinVel>(arrowVtbl.write_vfunc(REL::Relocate(0x86, 0x86, 0x87), &HookedArrowGetLinearVelocity));
		REL::Relocation<std::uintptr_t> missileVtbl{ RE::VTABLE_MissileProjectile[0] };
		g_origMissileVel = reinterpret_cast<FnProjectileGetLinVel>(missileVtbl.write_vfunc(REL::Relocate(0x86, 0x86, 0x87), &HookedMissileGetLinearVelocity));

		logger::info("Installed built-in CSVO TDM hooks (360 movement, freeRotation guard, deadzones 0.24/0.12, R3 target lock, homing projectiles)");
	}

	bool LockTurnsCamera(float& heading)
	{
		heading = std::numeric_limits<float>::quiet_NaN();
		if (!g_extTDM || !g_extTDM->GetTargetLockState()) return false;
		const auto target = g_extTDM->GetCurrentTarget().get();
		if (const auto* pc = RE::PlayerCharacter::GetSingleton(); pc && target) {
			const auto way = target->GetPosition() - pc->GetPosition();
			if (std::hypot(way.x, way.y) > 1.0f) heading = std::atan2(way.x, way.y);
		}
		return true;
	}

	void TryBindExternalTDM()
	{
		if (!GetExternalMods().hasTDM) return;
		auto m = GetModuleHandleW(L"TrueDirectionalMovement.dll");
		if (!m) return;
		using FnReq = void* (*)(std::uint32_t);
		if (auto fn = reinterpret_cast<FnReq>(::GetProcAddress(m, "RequestPluginAPI"))) {
			g_extTDM = static_cast<TDM_IVTDM1_Minimal*>(fn(0));
			logger::info("Bound external TrueDirectionalMovement API IVTDM1={}", g_extTDM != nullptr);
		}
	}

	void RegisterInput()
	{
		if (!GetExternalMods().UseBuiltinTDM() && REL::Module::IsVR()) return;
		if (auto* im = RE::BSInputDeviceManager::GetSingleton()) {
			im->AddEventSink(LockKeyInputSink::GetSingleton());
		}
	}

	void OnDataLoaded()
	{
		if (REL::Module::IsVR() || GetExternalMods().UseBuiltinTDM() || g_origThirdPersonButton || g_origTogglePOVButton) return;

		REL::Relocation<std::uintptr_t> pov{ RE::VTABLE_TogglePOVHandler[0] };
		REL::Relocation<std::uintptr_t> third{ RE::VTABLE_ThirdPersonState[1] };
		g_origTogglePOVButton = reinterpret_cast<FnProcessButton>(pov.write_vfunc(InputSlot(0x04), &HeadOnlyPOV));
		g_origThirdPersonButton = reinterpret_cast<FnProcessButton>(third.write_vfunc(InputSlot(0x04), &HeadOnlyThird));
	}

	namespace
	{
		std::atomic_bool g_atkActive{ false };
		std::atomic<const RE::bhkCharacterController*> g_atkCtrl{ nullptr };
		std::atomic<float> g_atkYaw0{ 0.0f }, g_atkYawNow{ 0.0f };
		std::atomic_int g_atkMode{ 0 };
		std::atomic_bool g_atkAlign{ false };
		int g_atkVotesFollow{ 0 }, g_atkVotesLock{ 0 }, g_atkLogged{ 0 };
		bool g_atkMotionStarted{ false }, g_atkVoted{ false };
		float g_atkAngFirst{ 0.0f }, g_atkYawFirst{ 0.0f };
		RE::NiPoint3 g_atkLastPos{};

		bool g_sneakSteering{ false };

		bool SteerSneakAttack(RE::PlayerCharacter* pc, RE::PlayerCamera* cam, float dt, bool builtin)
		{
			if (!pc || !cam || cam->IsInFirstPerson() ||
				pc->IsInKillMove() || IsPlayerAIDriven(pc)) return false;
			auto* tps = GetActiveThirdPersonState(cam);
			if (!tps) return false;
			const auto& cfg = GetConfig();
			if (builtin) {
				if (g_lockedTarget || !cfg.directionalMovement || cfg.directionalDrawn == 0 ||
					(cfg.directionalDrawn == 1 && pc->IsInCombat())) return false;
			} else if (!g_extTDM || !g_extTDM->GetDirectionalMovementState() ||
				g_extTDM->GetTargetLockState() || g_extTDM->GetCurrentTarget()) return false;

			float x{}, y{};
			if (!DualMounted::GetRawMoveInput(x, y)) return false;
			if (builtin) tps->freeRotationEnabled = true;
			const float yaw = pc->GetAngleZ();
			const float goal = WrapPi(yaw + tps->freeRotation.x + std::atan2(x, y));
			const int phase = g_attackPhase.load();
			const float mult = phase == 2 ? cfg.attackMidRotationSpeedMult :
				phase == 3 ? cfg.attackEndRotationSpeedMult : cfg.attackStartRotationSpeedMult;
			constexpr float rad = 3.14159265f / 180.0f;
			const float rate = (cfg.attackBaseTurnDegPerSec > 0.5f ? cfg.attackBaseTurnDegPerSec : 360.0f) *
				std::max(0.0f, mult) * rad;

			static float lastYaw{}, velocity{};
			if (!g_sneakSteering) {
				lastYaw = yaw;
				velocity = 0.0f;
			}
			const float h = std::clamp(dt, 0.0f, 0.05f);
			float error = WrapPi(goal - lastYaw);

			if (std::abs(error) > 157.5f * rad && std::abs(velocity) > 180.0f * rad && velocity * error < 0.0f)
				error -= std::copysign(360.0f * rad, error);
			float step = error;
			if (cfg.attackTurnSmoothTime > 0.005f) {
				const float omega = 2.6f / cfg.attackTurnSmoothTime;
				const float decay = std::exp(-omega * h);
				const float t = (omega * error - velocity) * h;
				step = error - (error + t) * decay;
				velocity = std::clamp((velocity + omega * t) * decay, -rate, rate);
			} else {
				velocity = 0.0f;
			}
			step = std::clamp(step, -rate * h, rate * h);
			const float next = WrapPi(lastYaw + step);
			if (std::abs(WrapPi(next - yaw)) > 1e-6f) {
				const float offset = tps->freeRotation.x;
				SetPlayerYawPreservingCamera(pc, tps, next);
				tps->freeRotation.x = WrapPi(offset - WrapPi(pc->GetAngleZ() - yaw));
			}
			static int logged = 0;
			if (cfg.logDiagnostics && logged < 120 && (!g_sneakSteering || std::abs(step) > rad)) {
				++logged;
				logger::info("Sneak melee steering: {} cap {:.0f}, input ({:.2f}, {:.2f}), dt {:.1f} ms, other {:.1f}, net {:.1f} deg",
					builtin ? "built-in" : "external TDM", rate / rad, x, y, dt * 1000.0f,
					WrapPi(yaw - lastYaw) / rad, WrapPi(pc->GetAngleZ() - lastYaw) / rad);
			}
			lastYaw = pc->GetAngleZ();
			return true;
		}

		void PublishAttackHeading(RE::PlayerCharacter* pc, float dt)
		{
			auto* st = pc ? pc->AsActorState() : nullptr;
			const auto atk = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;

			bool power = DualMounted::IsReleasingHold();
			if (!power && pc) {
				auto* proc = pc->GetActorRuntimeData().currentProcess;
				auto* high = proc ? proc->high : nullptr;
				power = high && high->attackData && high->attackData->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack);
			}
			const bool active = st && power && atk != RE::ATTACK_STATE_ENUM::kNone && atk < RE::ATTACK_STATE_ENUM::kBowDraw &&
				!DualMounted::IsHoldingAttack() && !Dodge::IsDodging(pc) && !pc->IsInKillMove() && !Offsets::InMidair(pc);
			const float yaw = pc ? pc->GetAngleZ() : 0.0f;
			const auto pos = pc ? pc->GetPosition() : RE::NiPoint3{};
			if (active && !g_atkActive.load()) {
				g_atkYaw0.store(yaw);
				g_atkMotionStarted = false;
				g_atkVoted = false;
				g_atkLastPos = pos;
			}
			if (active && dt > 0.0f) {
				const float dx = pos.x - g_atkLastPos.x, dy = pos.y - g_atkLastPos.y;
				const float speed = std::hypot(dx, dy) / dt;
				constexpr float kDeg = 3.14159265f / 180.0f;
				if (speed > 80.0f && speed < 3000.0f) {
					const float ang = std::atan2(dx, dy);
					if (!g_atkMotionStarted) {
						g_atkMotionStarted = true;
						g_atkAngFirst = ang;
						g_atkYawFirst = yaw;
					} else if (!g_atkVoted && std::abs(WrapPi(yaw - g_atkYawFirst)) > 20.0f * kDeg) {
						g_atkVoted = true;
						const float dYaw = WrapPi(yaw - g_atkYawFirst);
						const float dAng = WrapPi(ang - g_atkAngFirst);
						const float lockErr = std::abs(dAng), followErr = std::abs(WrapPi(dAng - dYaw));
						int mode = g_atkMode.load();
						if (mode == 0) {
							if (lockErr + 8.0f * kDeg < followErr) ++g_atkVotesLock;
							else if (followErr + 8.0f * kDeg < lockErr) ++g_atkVotesFollow;
						}
						if (GetConfig().logDiagnostics && g_atkLogged < 20) {
							++g_atkLogged;
							logger::info("Attack motion: heading turned {:.0f} deg after the motion began, the motion turned {:.0f} deg ({:.0f} u/s; motion {:.0f} deg off the heading at its start; heading turned {:.0f} deg since the attack began; attack state {}, animation-driven {}, correction {})",
								dYaw / kDeg, dAng / kDeg, speed, WrapPi(g_atkAngFirst - g_atkYawFirst) / kDeg, WrapPi(yaw - g_atkYaw0.load()) / kDeg,
								static_cast<int>(atk), pc->IsAnimationDriven(), g_atkAlign.load() ? "on" : "off");
						}
						if (mode == 0 && (g_atkVotesLock >= 2 || g_atkVotesFollow >= 2)) {
							mode = g_atkVotesLock >= 2 ? 2 : 1;
							g_atkMode.store(mode);
							logger::info("Attack motion: the engine {} (votes follow {} / locked {})",
								mode == 2 ? "keeps an attack's motion on its start heading"
										  : "turns an attack's motion with the character",
								g_atkVotesFollow, g_atkVotesLock);
						}
					}
				}
			}
			g_atkLastPos = pos;
			bool strafe = false;
			g_atkAlign.store(active && !g_sneakStrafe && GetConfig().attackSteering && (g_sneakSteering ||
				(IsBuiltinDirectionalActiveNow(pc, RE::PlayerCamera::GetSingleton(), strafe) && !strafe)));
			g_atkYawNow.store(yaw);
			g_atkCtrl.store(pc ? pc->GetCharController() : nullptr);
			g_atkActive.store(active);
		}
	}

	bool CorrectAttackMotion(const RE::bhkCharacterController& controller, float& x, float& y)
	{
		if (!g_atkAlign.load() || !g_atkActive.load() || g_atkCtrl.load() != &controller) return false;
		const float speed = std::hypot(x, y);
		if (speed < 1e-4f) return false;
		const float yaw = g_atkYawNow.load();
		x = std::sin(yaw) * speed;
		y = std::cos(yaw) * speed;
		return true;
	}

	bool BeginSneakTurn(RE::PlayerCharacter* pc, float dt)
	{
		const auto& cfg = GetConfig();
		const bool steer = cfg.attackSteering && cfg.sneakAttackSteering;
		const bool builtin = GetExternalMods().UseBuiltinTDM();

		g_sneakStrafe = pc && !steer && builtin;
		if (g_sneakStrafe) g_hasDesiredYaw = false;
		g_sneakSteering = pc && steer && SteerSneakAttack(pc, RE::PlayerCamera::GetSingleton(), dt, builtin);
		return g_sneakSteering;
	}

	void Update(float dt)
	{
		const auto previousAim = std::exchange(g_meleeAim, MeleeAim{});
		const bool builtin = GetExternalMods().UseBuiltinTDM();
		if ((!builtin || !GetConfig().targetLockEnabled) && g_lockedTarget) {
			g_lockedTarget.reset();
			g_r3Tracking = g_r3TriggeredLock = false;
		}
		if (builtin) g_lastSteeringTick.store(::GetTickCount64(), std::memory_order_relaxed);
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!GetConfig().enabled || (!builtin && !g_sneakSteering)) {
			g_atkActive.store(false);
			return;
		}
		PublishAttackHeading(pc, dt);
		if (!builtin) return;
		g_rsSwitchCooldown = std::max(0.0f, g_rsSwitchCooldown - dt);

		if (!pc || !cam) return;

		static float s_noMove = 0.0f;
		const auto* mover = RE::PlayerControls::GetSingleton();
		s_noMove = mover && std::hypot(mover->data.moveInputVec.x, mover->data.moveInputVec.y) < 0.01f ? s_noMove + dt : 0.0f;
		if (s_noMove > 0.1f) {
			g_rawMoveX = g_rawMoveY = 0.0f;
			g_keyW = g_keyA = g_keyS = g_keyD = false;
			g_hasDesiredYaw = false;
		}

		if (g_lockedTarget) {
			auto tgt = g_lockedTarget.get();
			if (!LockStillValid(pc, tgt.get())) {
				const bool died = tgt && tgt->IsDead();
				g_lockedTarget.reset();
				g_lockLostAt = std::chrono::steady_clock::now();
				RE::ActorHandle next{};
				if (died && GetConfig().targetLockAutoSwitch) next = FindBestLockTarget(false, false, true);
				if (next) g_lockedTarget = next;
				if (GetConfig().logDiagnostics) {
					logger::info("Target lock: target {} - {}", died ? "died" : "out of range / unloaded",
						next ? "locked onto the next enemy" : "lock released");
				}
			}
		}
		LogCameraChanges(pc, cam);
		UpdateLockMarker(pc);

		if (g_lockedTarget && cam->IsInFirstPerson() && !pc->IsOnMount() && !pc->IsInKillMove() && !IsPlayerAIControlled(pc)) {
			const auto* st1 = pc->AsActorState();
			const bool free1 = !st1 || (st1->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
				st1->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && st1->GetLifeState() == RE::ACTOR_LIFE_STATE::kAlive);
			auto tgt = g_lockedTarget.get();
			if (free1 && tgt) {
				RE::NiPoint3 eye = pc->GetPosition();
				eye.z += pc->GetHeight() * 0.92f;
				if (cam->cameraRoot) eye = cam->cameraRoot->world.translate;
				RE::NiPoint3 aim = tgt->GetPosition();
				aim.z += tgt->GetHeight() * 0.65f;
				if (auto* root = tgt->Get3D(false)) {
					if (auto* node = root->GetObjectByName("NPC Spine2 [Spn2]")) aim = node->world.translate;
				}
				const auto d = aim - eye;
				const float wantYaw = std::atan2(d.x, d.y);
				const float wantPitch = std::clamp(-std::atan2(d.z, std::max(1.0f, std::hypot(d.x, d.y))), -1.2f, 1.2f);
				static float s_fpYawVel = 0.0f, s_fpPitchVel = 0.0f;
				const float sdt = std::clamp(dt, 0.0f, 0.05f);
				constexpr float kOmega = 11.0f;
				const float yawNow = pc->GetAngleZ();
				const float dy = WrapPi(wantYaw - yawNow);
				s_fpYawVel += (kOmega * kOmega * dy - 2.0f * kOmega * s_fpYawVel) * sdt;
				const float pitchNow = pc->GetAngleX();
				const float dpitch = wantPitch - pitchNow;
				s_fpPitchVel += (kOmega * kOmega * dpitch - 2.0f * kOmega * s_fpPitchVel) * sdt;
				g_internalYawWrite = true;
				pc->SetHeading(WrapPi(yawNow + s_fpYawVel * sdt));
				g_internalYawWrite = false;
				pc->SetLooking(std::clamp(pitchNow + s_fpPitchVel * sdt, -1.4f, 1.4f));
			}
			return;
		}

		auto* tps = GetActiveThirdPersonState(cam);
		if (!tps || cam->IsInFirstPerson() || pc->IsOnMount()) return;

		if (pc->IsInKillMove() || IsPlayerAIControlled(pc)) return;
		if (const auto* stLock = pc->AsActorState(); stLock && (stLock->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal ||
			stLock->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal || stLock->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive)) return;

		if (g_lockedTarget) {
			auto tgt = g_lockedTarget.get();
			const auto dp = tgt->GetPosition() - pc->GetPosition();
			const float desiredCamYaw = std::atan2(dp.x, dp.y);

			static float s_lockVel = 0.0f;
			const float sdt = std::clamp(dt, 0.0f, 0.05f);
			auto spring = [&](float cur) {
				constexpr float kOmega = 11.0f;
				const float d = WrapPi(desiredCamYaw - cur);
				s_lockVel += (kOmega * kOmega * d - 2.0f * kOmega * s_lockVel) * sdt;
				return WrapPi(cur + s_lockVel * sdt);
			};
			if (!tps->freeRotationEnabled) {
				SetPlayerYawPreservingCamera(pc, tps, spring(pc->GetAngleZ()));
			} else {
				const float worldCamYaw = WrapPi(pc->GetAngleZ() + tps->freeRotation.x);
				tps->freeRotation.x = WrapPi(spring(worldCamYaw) - pc->GetAngleZ());
			}
		}

		const auto& cfg = GetConfig();
		bool strafeMode = false;
		if (!IsBuiltinDirectionalActiveNow(pc, cam, strafeMode)) return;

		tps->freeRotationEnabled = true;

		auto* st = pc->AsActorState();
		const float camYaw = WrapPi(pc->GetAngleZ() + tps->freeRotation.x);
		const auto attackState = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
		const bool attacking = attackState != RE::ATTACK_STATE_ENUM::kNone;
		const bool meleeAttack = attacking && attackState < RE::ATTACK_STATE_ENUM::kBowDraw;
		if (!attacking) g_attackPhase.store(0);
		const int attackPhase = g_attackPhase.load();
		bool attackRate = false;

		float rotMult = cfg.runningRotationSpeedMult;

		const bool runOut = DualMounted::IsRunAfterSwing();
		const bool releaseRun = DualMounted::IsReleaseRun() || runOut;
		if (DualMounted::HoldGait() >= 2) rotMult = releaseRun ? cfg.sprintingRotationSpeedMult : cfg.holdSprintTurnMult;
		else if (runOut) rotMult = cfg.runningRotationSpeedMult;
		else if (st && st->IsSprinting()) rotMult = cfg.sprintingRotationSpeedMult;
		else if (Offsets::InMidair(pc)) rotMult = cfg.airRotationSpeedMult;
		else if (st && st->IsSwimming()) rotMult = cfg.swimmingRotationSpeedMult;
		else if (Dodge::IsDodging(pc)) rotMult = cfg.dodgeUnlockedRotationSpeedMult;
		else if (DualMounted::IsHoldingAttack()) rotMult = cfg.runningRotationSpeedMult;
		else if (meleeAttack) {
			rotMult = attackPhase == 2 ? cfg.attackMidRotationSpeedMult
				: attackPhase == 3 ? cfg.attackEndRotationSpeedMult : cfg.attackStartRotationSpeedMult;
			attackRate = true;
		} else if (attacking) rotMult = cfg.attackStartRotationSpeedMult;

		const bool holdNow = DualMounted::IsHoldingAttack();
		const bool followCam = cfg.attackFollowCamera && (meleeAttack || holdNow) &&
			DualMounted::HoldGait() < 2 && !runOut && !Dodge::IsDodging(pc);
		if (followCam && holdNow) {
			rotMult = cfg.runningRotationSpeedMult;
		} else if (followCam && !attackRate) {
			rotMult = attackPhase == 2 ? cfg.attackMidRotationSpeedMult
				: attackPhase == 3 ? cfg.attackEndRotationSpeedMult : cfg.attackStartRotationSpeedMult;
			attackRate = true;
		}
		if (meleeAttack && !cfg.attackSteering && !runOut && !DualMounted::IsHoldingAttack()) rotMult = 0.0f;

		static bool lastHold = false;
		static bool lastAim = false;
		static bool lastSneakStrafe = false;
		static float s_attackYawVel = 0.0f;
		const bool holding = DualMounted::IsHoldingAttack();
		const auto atkNow = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
		const bool aimingNow = cfg.faceCrosshairWhileAiming && ((atkNow >= RE::ATTACK_STATE_ENUM::kBowDraw && atkNow <= RE::ATTACK_STATE_ENUM::kFired) || CastAims(pc));
		if (lastHold != holding || lastAim != aimingNow || lastSneakStrafe != g_sneakStrafe) {
			lastHold = holding;
			lastAim = aimingNow;
			if (lastSneakStrafe != g_sneakStrafe) s_attackYawVel = 0.0f;
			lastSneakStrafe = g_sneakStrafe;
			if (auto* controls = RE::PlayerControls::GetSingleton()) {
				ProcessDirectionalMoveInput({ g_rawMoveX, g_rawMoveY }, controls->data.moveInputVec, &controls->data);
			}
		}

		if (g_sneakSteering) {
			s_attackYawVel = 0.0f;
			return;
		}
		if (!strafeMode) {
			float next = 0.0f;
			const bool step = PlayerStep::Turn(pc->GetAngleZ(), g_hasDesiredYaw, g_targetYawRad, attacking, dt, next);
			if (step || (Dodge::StepPending() && !attacking && !holdNow)) {
				s_attackYawVel = 0.0f;
				if (step) SetPlayerYawPreservingCamera(pc, tps, next);
				return;
			}
		}
		if (strafeMode) {
			float aimYaw = camYaw;
			if (g_lockedTarget) {
				const auto dp = g_lockedTarget.get()->GetPosition() - pc->GetPosition();
				aimYaw = std::atan2(dp.x, dp.y);
			}

			const float strafeMult = aimingNow ? std::max(rotMult, 2.0f) : rotMult;
			const float nextYaw = RotateTowards(pc->GetAngleZ(), aimYaw, dt * 8.0f * strafeMult);
			SetPlayerYawPreservingCamera(pc, tps, nextYaw);
		} else if (g_hasDesiredYaw || followCam) {
			const float steerYaw = g_hasDesiredYaw ? g_targetYawRad : camYaw;
			float targetYaw = steerYaw;

			if (cfg.aimAssist && meleeAttack && !releaseRun && !DualMounted::IsHoldingAttack() && (!attackRate || attackPhase < 2) && cfg.meleeMagnetismAngle > 1.0f) {
				const auto aim = ChooseMeleeAim(pc, FindBestLockTarget(false, false), previousAim, camYaw, steerYaw,
					cfg.meleeMagnetismAngle * (3.14159265f / 180.0f), g_hasDesiredYaw, attackPhase < 2, MeleeAim::Clock::now());
				if (aim.handle) {
					if (cfg.logDiagnostics && std::abs(WrapPi(aim.yaw - steerYaw)) > 0.05f) {
						static RE::FormID s_last = 0;
						static int s_logged = 0;
						if (aim.id != s_last && s_logged++ < 60) {
							s_last = aim.id;
							logger::info("Aim assist: melee swing turned toward {:08X} ({:.0f} deg off the steering, {:.0f} units)",
								aim.id, std::abs(WrapPi(aim.yaw - steerYaw)) * 57.2958f, aim.range);
						}
					}
					targetYaw = aim.yaw;
				}
			}
			constexpr float kBaseTurnRadPerSec = 3.14159265f * 2.0f;
			const float baseTurn = (attackRate && cfg.attackBaseTurnDegPerSec > 0.5f)
				? cfg.attackBaseTurnDegPerSec * (3.14159265f / 180.0f) : kBaseTurnRadPerSec;
			if (attackRate && cfg.logDiagnostics) {
				static int s_lastPhase = -1;
				static int s_logged = 0;
				if (s_lastPhase != attackPhase && s_logged < 30) {
					++s_logged;
					logger::info("Attack turn: phase {} at {:.0f} deg/s", attackPhase == 2 ? "mid" : attackPhase == 3 ? "end" : "start",
						baseTurn * rotMult * (180.0f / 3.14159265f));
				}
				s_lastPhase = attackPhase;
			}

			float nextYaw = 0.0f;
			if (attacking && !releaseRun && cfg.attackTurnSmoothTime > 0.005f) {
				const float cur = pc->GetAngleZ();
				const float smooth = cfg.attackTurnSmoothTime;
				const float omega = 2.0f / smooth;
				const float x = omega * dt;
				const float decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
				const float maxChange = baseTurn * rotMult * smooth;
				const float change = std::clamp(WrapPi(cur - targetYaw), -maxChange, maxChange);
				const float temp = (s_attackYawVel + omega * change) * dt;
				s_attackYawVel = (s_attackYawVel - omega * temp) * decay;
				nextYaw = WrapPi((cur - change) + (change + temp) * decay);
			} else {
				s_attackYawVel = 0.0f;
				nextYaw = RotateTowards(pc->GetAngleZ(), targetYaw, dt * baseTurn * rotMult);
			}
			SetPlayerYawPreservingCamera(pc, tps, nextYaw);
		}
	}

	void OnPlayerGraphEvent(const char* tag)
	{
		if (!tag) return;
		if (_stricmp(tag, "preHitFrame") == 0) g_attackPhase.store(1);
		else {
			if (_stricmp(tag, "weaponSwing") == 0 || _stricmp(tag, "weaponLeftSwing") == 0) g_attackPhase.store(2);
			else if (_stricmp(tag, "HitFrame") == 0) g_attackPhase.store(3);
			else if (_stricmp(tag, "attackStop") == 0) g_attackPhase.store(0);
			else return;
			g_aimSwing.fetch_add(1, std::memory_order_relaxed);
		}
	}

	RE::ActorHandle GetCurrentTargetLock()
	{
		if (g_extTDM) return g_extTDM->GetCurrentTarget();
		return g_lockedTarget;
	}

	bool SpellGuidancePoint(RE::NiPoint3& point)
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled || !cfg.targetLockEnabled || !cfg.aimAssist || cfg.targetLockMissileAimType == 0 || !g_origMissileVel || !g_lockedTarget) return false;
		const auto target = g_lockedTarget.get();
		if (!target || target->IsDead()) return false;
		point = target->GetPosition();
		point.z += 95.0f;
		return true;
	}

	bool IsDirectionalActive()
	{
		if (g_extTDM) return g_extTDM->GetDirectionalMovementState();
		return GetConfig().enabled && GetExternalMods().UseBuiltinTDM() && GetConfig().directionalMovement && SteeringReady();
	}

	void GetAnalogMoveVector(float& outX, float& outY)
	{
		float x = g_rawMoveX;
		float y = g_rawMoveY;
		if (std::abs(x) < 0.05f && std::abs(y) < 0.05f) {
			if (g_keyD) x += 1.0f;
			if (g_keyA) x -= 1.0f;
			if (g_keyW) y += 1.0f;
			if (g_keyS) y -= 1.0f;
			const float l = std::sqrt(x * x + y * y);
			if (l > 1.0f) { x /= l; y /= l; }
		}
		outX = x;
		outY = y;
	}

	bool TurnsFreely()
	{
		bool strafe = false;
		return IsBuiltinDirectionalActiveNow(RE::PlayerCharacter::GetSingleton(), RE::PlayerCamera::GetSingleton(), strafe) && !strafe;
	}

	bool TurnsToInput()
	{
		bool strafe = false;
		return IsBuiltinDirectionalActiveNow(RE::PlayerCharacter::GetSingleton(), RE::PlayerCamera::GetSingleton(), strafe) && !strafe && g_hasDesiredYaw;
	}

	void ResetInputState()
	{
		g_meleeAim = {};
		g_lastSteeringTick.store(0, std::memory_order_relaxed);
		g_sneakSteering = false;
		g_sneakStrafe = false;
		g_rawMoveX = 0.0f;
		g_rawMoveY = 0.0f;
		g_keyW = g_keyA = g_keyS = g_keyD = false;
		g_hasDesiredYaw = false;
		g_r3Tracking = false;
		g_r3TriggeredLock = false;
	}
}
