// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "dual_mounted.h"

#include "beast_attack.h"
#include "attack_compat.h"
#include "beast_combat.h"
#include "beast_first_person.h"
#include "config.h"
#include "dodge_sneak.h"
#include "blocking_combat.h"
#include "custom_keys.h"
#include "esp_forms.h"
#include "grip.h"
#include "havok_pose_engine.h"
#include "hold_gate.h"
#include "hold_views.h"
#include "keys.h"
#include "anim_packs.h"
#include "mounted_block.h"
#include "mounted_casting.h"
#include "movement_sprint_jump.h"
#include "offsets.h"
#include "plain_jumps.h"
#include "tdm_builtin.h"
#include "water_swimming.h"
#include <RE/H/hkpSimplexSolver.h>

namespace VPC::DualMounted
{
	namespace
	{
		using FnProcessButton = void (*)(RE::PlayerInputHandler*, RE::ButtonEvent*, RE::PlayerControlsData*);
		using FnCanProcess = bool (*)(RE::PlayerInputHandler*, RE::InputEvent*);
		FnProcessButton g_origAttackBlockProcess{ nullptr };
		FnCanProcess g_origAttackBlockCanProcess{ nullptr };
		FnProcessButton g_origReadyWeaponProcess{ nullptr };
		FnCanProcess g_origReadyWeaponCanProcess{ nullptr };

		std::unordered_set<const RE::BShkbAnimationGraph*> g_boundAnimGraphs;

		bool g_dualBlockingActive{ false };
		std::chrono::steady_clock::time_point g_dualBlockStopT{};
		std::atomic_bool g_holdStarted{ false };
		HoldViews g_holdViews;

		std::atomic<std::uint8_t> g_holdAtPause{ 0 };
		std::atomic_int g_holdGait{ 0 };
		std::atomic<float> g_holdMoveSpeed{ 165.0f };
		std::atomic<float> g_holdWay{ 0.0f };
		std::atomic_bool g_holdWalks{ false };
		std::atomic<std::uint8_t> g_sneakAtkLegsMode{ 0 };
		std::atomic<std::uint8_t> g_sneakAtkDir8{ 0 };
		std::atomic<float> g_sneakAtkSpeed{ 160.0f };
		std::atomic_bool g_releasing{};
		float g_releaseElapsed{};
		float g_retryIn{};
		std::uint8_t g_attackButtons{};
		struct { RE::INPUT_DEVICE device{}; std::uint32_t code{ 0 }; float held{ 0.0f }; int quiet{ 0 }; std::chrono::steady_clock::time_point seen{}; } g_attackBehind[2];
		std::uint8_t g_moveButtons{};
		std::uint8_t g_arrowButtons{};
		bool g_stickMoving{};
		RE::NiPoint2 g_stick{};
		struct HeldMovement
		{
			RE::bhkCharacterController* controller{};
			bool active{ false };
			bool hasInput{ false };
			bool blendFloor{ false };
			float x{}, y{};
			float along{ 0.0f };
		};
		std::shared_mutex g_moveMutex;
		HeldMovement g_heldMove;

		struct MotionKey { float t, d; };
		constexpr MotionKey kRightFist3P[] = { { 0.0f, 0.0f }, { 0.233333f, 7.27776f }, { 0.4f, 19.6684f }, { 0.733333f, 63.3814f },
			{ 1.06667f, 83.8651f }, { 1.33333f, 94.9043f }, { 1.66667f, 118.96f } };
		constexpr MotionKey kLeftFist3P[] = { { 0.0f, 0.0f }, { 0.266667f, 8.41611f }, { 0.433333f, 25.326f }, { 0.8f, 83.127f },
			{ 0.966667f, 97.421f }, { 1.26667f, 100.076f }, { 1.46667f, 92.804f }, { 1.66667f, 80.05f } };
		constexpr MotionKey kRightFist1P[] = { { 0.0f, 0.0f }, { 1.66667f, 118.812f } };
		constexpr MotionKey kLeftFist1P[] = { { 0.0f, 0.0f }, { 1.66667f, 80.183f } };
		std::atomic_bool g_leftFistPack{ false };

		template <std::size_t N>
		float MotionSlope(const MotionKey (&keys)[N], float t)
		{
			for (std::size_t i = 1; i < N; ++i) {
				if (t < keys[i].t) return (keys[i].d - keys[i - 1].d) / std::max(1e-4f, keys[i].t - keys[i - 1].t);
			}
			return 0.0f;
		}

		constexpr MotionKey kRightFwd3P[] = { { 0.0f, 0.0f }, { 0.166667f, 56.4126f }, { 0.3f, 87.7596f }, { 0.366667f, 111.99f },
			{ 0.5f, 143.82f }, { 0.533333f, 158.28f }, { 0.666667f, 238.906f }, { 0.733333f, 263.531f }, { 0.8f, 295.603f },
			{ 0.866667f, 316.953f }, { 1.0f, 349.674f }, { 1.23333f, 411.129f }, { 1.4f, 467.656f }, { 1.46667f, 484.079f }, { 1.5f, 484.528f } };
		constexpr MotionKey kLeftFwd3P[] = { { 0.0f, 0.0f }, { 1.5f, 297.117f } };
		constexpr MotionKey kRightFwd1P[] = { { 0.0f, 0.0f }, { 0.0666667f, 17.9387f }, { 0.3f, 87.8684f }, { 0.333333f, 108.914f },
			{ 0.4f, 164.923f }, { 0.5f, 233.257f }, { 0.566667f, 292.242f }, { 0.6f, 309.751f }, { 0.666667f, 331.572f }, { 0.8f, 392.495f },
			{ 0.833333f, 409.448f }, { 0.866667f, 416.494f }, { 0.9f, 429.358f }, { 0.966667f, 444.498f }, { 1.2f, 452.654f },
			{ 1.3f, 455.209f }, { 1.43333f, 477.299f }, { 1.5f, 489.082f } };
		constexpr MotionKey kLeftFwd1P[] = { { 0.0f, 0.0f }, { 0.166667f, 37.7937f }, { 0.3f, 67.8302f }, { 0.433333f, 105.372f },
			{ 0.533333f, 143.166f }, { 0.633333f, 165.972f }, { 0.766667f, 192.746f }, { 0.9f, 208.054f }, { 1.06667f, 224.305f },
			{ 1.46667f, 290.986f }, { 1.5f, 297.117f } };

		bool LeftFistMotionMatch(const RE::bhkCharacterController& controller, float& x, float& y)
		{
			float t = 0.0f, rate = 1.0f;
			bool fp = false;
			const bool weapon = PoseEngine::GetLeftWeaponPowerClip(t, rate, fp);
			if (!weapon && (!g_leftFistPack.load(std::memory_order_relaxed) || !PoseEngine::GetLeftFistPowerClip(t, rate, fp))) return false;
			if (t < 0.0f) return false;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc || pc->GetCharController() != &controller) return false;
			const float extra = weapon ? (fp ? MotionSlope(kRightFwd1P, t) - MotionSlope(kLeftFwd1P, t) : MotionSlope(kRightFwd3P, t) - MotionSlope(kLeftFwd3P, t)) :
			                    fp     ? MotionSlope(kRightFist1P, t) - MotionSlope(kLeftFist1P, t) :
			                             MotionSlope(kRightFist3P, t) - MotionSlope(kLeftFist3P, t);
			if (std::abs(extra) < 1e-3f) return false;
			const float yaw = pc->GetAngleZ();
			const float v = extra * std::clamp(rate, 0.25f, 4.0f) * RE::bhkWorld::GetWorldScale();
			x += std::sin(yaw) * v;
			y += std::cos(yaw) * v;
			return true;
		}

		struct CancelGlide
		{
			std::atomic<const RE::bhkCharacterController*> player{ nullptr };
			std::atomic<const RE::bhkCharacterController*> controller{ nullptr };
			std::atomic<float> velX{ 0.0f }, velY{ 0.0f };
			std::atomic<float> gameX{ 0.0f }, gameY{ 0.0f }, gameSpeed{ 0.0f };
			std::atomic<float> legSpeed{ -1.0f };
		};
		CancelGlide g_cancelGlide;

		struct MoveBlend
		{
			std::atomic<float> fromX{ 0.0f }, fromY{ 0.0f }, w{ 1.0f };
			std::atomic<float> appliedX{ 0.0f }, appliedY{ 0.0f };
			std::atomic<std::int64_t> appliedAt{ 0 };
			std::atomic<float> turn{ 0.0f };
			std::atomic_bool turned{ false };
			float t{ 0.0f }, dur{ 0.3f };
		};
		MoveBlend g_moveBlend;

		struct MoveTrace
		{
			const char* why{ nullptr };
			float t{ 0.0f }, from{ 0.0f };
			int n{ 0 }, lines{ 0 };
			std::string shown, game;
		};
		MoveTrace g_moveTrace;

		struct SpeedBridge
		{
			std::atomic<float> x{ 0.0f }, y{ 0.0f };
			std::atomic<std::int64_t> until{ 0 };
		};
		SpeedBridge g_bridge;
		std::atomic<float> g_airVelX{ 0.0f }, g_airVelY{ 0.0f };
		std::atomic<std::int64_t> g_airVelAt{ 0 };

		bool Within(std::int64_t at, int ms)
		{
			return std::chrono::steady_clock::now() - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(at)) < std::chrono::milliseconds(ms);
		}

		void StartBridge(float x, float y, int ms)
		{
			g_bridge.x.store(x);
			g_bridge.y.store(y);
			g_bridge.until.store((std::chrono::steady_clock::now() + std::chrono::milliseconds(ms)).time_since_epoch().count());
		}

		bool BridgeOn()
		{
			return std::chrono::steady_clock::now().time_since_epoch().count() < g_bridge.until.load();
		}

		float AppliedSpeed(float& x, float& y)
		{
			if (Within(g_airVelAt.load(), 100)) {
				x = g_airVelX.load();
				y = g_airVelY.load();
				return std::hypot(x, y);
			}
			const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_moveBlend.appliedAt.load()));
			if (std::chrono::steady_clock::now() - at < std::chrono::milliseconds(120)) {
				x = g_moveBlend.appliedX.load();
				y = g_moveBlend.appliedY.load();
			} else {
				x = g_cancelGlide.gameX.load();
				y = g_cancelGlide.gameY.load();
			}
			const float s = std::hypot(x, y);
			if (s > 700.0f) {
				x *= 700.0f / s;
				y *= 700.0f / s;
			}
			return std::min(s, 700.0f);
		}

		void StartMoveTrace(const char* why, float from)
		{
			if (!GetConfig().logDiagnostics || g_moveTrace.lines >= 120) return;
			if (g_moveTrace.why && g_moveTrace.n >= 3) {
				++g_moveTrace.lines;
				logger::info("Speed after '{}' (from {:.0f}), every 0.05 s until '{}':{} | the game's own:{}", g_moveTrace.why, g_moveTrace.from, why, g_moveTrace.shown, g_moveTrace.game);
			}
			g_moveTrace.why = why;
			g_moveTrace.from = from;
			g_moveTrace.t = 0.0f;
			g_moveTrace.n = 0;
			g_moveTrace.shown.clear();
			g_moveTrace.game.clear();
		}

		void StartMoveBlend(float dur, const char* why)
		{
			float x = 0.0f, y = 0.0f;
			const float s = AppliedSpeed(x, y);
			g_moveBlend.fromX.store(x);
			g_moveBlend.fromY.store(y);
			g_moveBlend.t = 0.0f;
			g_moveBlend.dur = dur;
			g_moveBlend.turned.store(false);
			g_moveBlend.w.store(0.0f);
			StartMoveTrace(why, s);
		}

		void UpdateMoveBlend(RE::PlayerCharacter* pc, float dt)
		{
			if (g_moveBlend.w.load() < 1.0f) {
				g_moveBlend.t += dt;
				const float u = std::clamp(g_moveBlend.t / std::max(0.05f, g_moveBlend.dur), 0.0f, 1.0f);
				const bool end = !pc || Offsets::InMidair(pc) || Dodge::IsDodging(pc) || pc->IsOnMount() || pc->IsInKillMove();
				g_moveBlend.w.store(end ? 1.0f : u * u * (3.0f - 2.0f * u));
			}
			auto& tr = g_moveTrace;
			if (!tr.why) return;
			tr.t += dt;
			if (tr.t >= 0.05f * tr.n) {
				++tr.n;
				tr.shown += std::format(" {:.0f}", std::hypot(g_moveBlend.appliedX.load(), g_moveBlend.appliedY.load()));
				tr.game += std::format(" {:.0f}", g_cancelGlide.gameSpeed.load());
			}
			if (tr.n >= 16) {
				++tr.lines;
				logger::info("Speed after '{}' (from {:.0f}), every 0.05 s:{} | the game's own:{}", tr.why, tr.from, tr.shown, tr.game);
				tr.why = nullptr;
			}
		}

		std::atomic<std::int64_t> g_releaseHitAt{ 0 };
		std::atomic_bool g_releaseArmed{ false };
		std::atomic_bool g_releaseSwing{ false };
		std::atomic_bool g_releaseRun{ false };
		std::atomic_bool g_releaseMove{ false };
		std::atomic<std::int64_t> g_releaseLastHitAt{ 0 };
		std::atomic<std::int64_t> g_attackWinAt{ 0 };
		std::atomic_bool g_releaseGround{ false };

		struct RunOut
		{
			enum class Part { kNone, kSwing, kCover, kCarry, kTail };
			Part part{ Part::kNone };
			std::atomic_bool watch{ false };
			std::atomic<std::int64_t> hitAt{ 0 };
			std::atomic_int hits{ 0 };
			std::atomic<std::int64_t> anyHitAt{ 0 };
			std::atomic_bool under{ false };
			std::atomic_bool pose{ false }, move{ false };
			std::atomic_int gait{ 1 }, way{ 0 };
			std::atomic<float> speed{ 0.0f };
			std::atomic<float> legs{ -1.0f };
			void Reset()
			{
				part = Part::kNone;
				watch = pose = move = under = false;
				hitAt = 0;
				legs = -1.0f;
			}
		};
		RunOut g_runOut;

		struct BashOut
		{
			enum class Part { kNone, kBash, kCarry, kTail };
			Part part{ Part::kNone };
			std::atomic<const RE::bhkCharacterController*> controller{ nullptr };
			std::atomic<float> velX{ 0.0f }, velY{ 0.0f };
			std::atomic<std::int64_t> hitAt{ 0 };
			std::atomic_bool move{ false }, pose{ false }, whole{ false };
			std::atomic_int way{ 0 }, gait{ 0 };
		};
		BashOut g_bashOut;
		float g_moveSpeeds[2][3]{};

		struct DualMove
		{
			enum class Part { kNone, kSwing, kCarry, kTail };
			Part part{ Part::kNone };
			std::chrono::steady_clock::time_point sentAt{};
			float x{ 0.0f }, y{ 0.0f }, ax{ 0.0f }, ay{ 0.0f };
			std::atomic_bool move{ false }, pose{ false }, back{ false };
			std::atomic_bool swing{ false };
			std::atomic_int gait{ 1 };
			std::atomic<float> legs{ -1.0f };
			std::atomic<float> angle{ 0.0f }, speed{ 0.0f }, full{ 0.0f };
			void Reset()
			{
				part = Part::kNone;
				x = y = ax = ay = 0.0f;
				move = pose = back = swing = false;
				legs = -1.0f;
			}
		};
		DualMove g_dualMove;

		std::atomic_bool g_sprintCover{ false };
		std::atomic_bool g_sprintUnder{ false };
		std::atomic<std::int64_t> g_sprintCoverAt{ 0 };

		void StopBashOut()
		{
			g_bashOut.part = BashOut::Part::kNone;
			g_bashOut.controller.store(nullptr);
			g_bashOut.move = g_bashOut.pose = g_bashOut.whole = false;
		}

		bool OwnVelocity(const RE::bhkCharacterController& controller, float& x, float& y);
		bool GetHeldOrDodgeVelocity(const RE::bhkCharacterController& controller, float& x, float& y)
		{
			if (!GetConfig().enabled) return false;
			bool changed = OwnVelocity(controller, x, y);
			if (g_cancelGlide.player.load() != &controller || controller.context.currentState != RE::hkpCharacterStateType::kOnGround) return changed;
			const float ws = std::max(1e-6f, RE::bhkWorld::GetWorldScale());
			if (BridgeOn()) {
				std::shared_lock lock(g_moveMutex);
				if (!g_heldMove.active || g_heldMove.controller != &controller) {
					x = g_bridge.x.load() * ws;
					y = g_bridge.y.load() * ws;
					changed = true;
				}
			}

			if (const float w = g_moveBlend.w.load(); w < 1.0f && g_cancelGlide.controller.load() != &controller) {
				const float fx = g_moveBlend.fromX.load() * ws, fy = g_moveBlend.fromY.load() * ws, from = std::hypot(fx, fy), to = std::hypot(x, y);
				const bool both = g_releaseMove.load() && from > 100.0f * ws && to > 100.0f * ws;
				if (both && !g_moveBlend.turned.exchange(true)) g_moveBlend.turn.store(std::remainder(std::atan2(fy, fx) - std::atan2(y, x), 6.2831853f));
				if (both && std::abs(g_moveBlend.turn.load()) < 1.75f) {
					const float dir = std::atan2(y, x) + g_moveBlend.turn.load() * (1.0f - w), speed = std::lerp(from, to, w);
					x = std::cos(dir) * speed;
					y = std::sin(dir) * speed;
				} else {
					x = std::lerp(fx, x, w);
					y = std::lerp(fy, y, w);
				}
				changed = true;
			}
			g_moveBlend.appliedX.store(x / ws);
			g_moveBlend.appliedY.store(y / ws);
			g_moveBlend.appliedAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
			return changed;
		}

		bool OwnVelocity(const RE::bhkCharacterController& controller, float& x, float& y)
		{
			float dx = 0.0f, dy = 0.0f, gameBlend = -1.0f, exitSpeed = -1.0f;
			if (Dodge::TryGetPhysicsVelocity(controller.context, dx, dy, &gameBlend, &exitSpeed)) {
				if (gameBlend >= 0.0f) {
					Dodge::NoteBlendGameSpeed(std::hypot(x, y));
					if (exitSpeed >= 0.0f) {
						const float gs = std::hypot(x, y);
						const float ts = std::max(gs, exitSpeed);
						if (gs > 1e-4f && gs >= 0.05f * ts) {
							x = x / gs * ts;
							y = y / gs * ts;
						} else if (const float ds = std::hypot(dx, dy); ds > 1e-4f) {
							x = dx / ds * ts;
							y = dy / ds * ts;
						}
					}
					x = std::lerp(dx, x, gameBlend);
					y = std::lerp(dy, y, gameBlend);
				} else {
					if (gameBlend < -1.5f) Dodge::NoteBlendGameSpeed(std::hypot(x, y));
					x = dx;
					y = dy;
				}
				return true;
			}
			const auto state = controller.context.currentState;
			if (state == RE::hkpCharacterStateType::kOnGround && g_cancelGlide.player.load() == &controller) {
				const float ws = std::max(1e-6f, RE::bhkWorld::GetWorldScale());
				g_cancelGlide.gameX.store(x / ws);
				g_cancelGlide.gameY.store(y / ws);
				g_cancelGlide.gameSpeed.store(std::hypot(x, y) / ws);
			}
			if (state == RE::hkpCharacterStateType::kOnGround && g_bashOut.controller.load() == &controller) {
				const float ws = std::max(1e-6f, RE::bhkWorld::GetWorldScale());
				x = g_bashOut.velX.load() * ws;
				y = g_bashOut.velY.load() * ws;
				float px = 0.0f, py = 0.0f;
				if (Blocking::GetPlayerPushback(controller, px, py)) {
					x += px;
					y += py;
				}
				return true;
			}
			if (state == RE::hkpCharacterStateType::kOnGround && g_cancelGlide.controller.load() == &controller) {
				const float ws = std::max(1e-6f, RE::bhkWorld::GetWorldScale());
				x = g_cancelGlide.velX.load() * ws;
				y = g_cancelGlide.velY.load() * ws;
				float px = 0.0f, py = 0.0f;
				if (Blocking::GetPlayerPushback(controller, px, py)) {
					x += px;
					y += py;
				}
				return true;
			}
			bool leftFistMatched = state == RE::hkpCharacterStateType::kOnGround && LeftFistMotionMatch(controller, x, y);

			if (state == RE::hkpCharacterStateType::kOnGround && TDMBuiltin::CorrectAttackMotion(controller, x, y)) {
				if (!g_releaseRun.load() && !g_runOut.move.load() && !g_dualMove.move.load()) return true;
				leftFistMatched = true;
			}
			if (state == RE::hkpCharacterStateType::kOnGround) {
				float px = 0.0f, py = 0.0f;
				if (Blocking::GetPlayerPushback(controller, px, py)) {
					x += px;
					y += py;
					return true;
				}
			}
			if (state != RE::hkpCharacterStateType::kOnGround &&
				state != RE::hkpCharacterStateType::kJumping &&
				state != RE::hkpCharacterStateType::kInAir) {
				return leftFistMatched;
			}
			std::shared_lock lock(g_moveMutex);
			if (!g_heldMove.active || g_heldMove.controller != &controller) return leftFistMatched;
			if (state == RE::hkpCharacterStateType::kOnGround) {
				if (g_heldMove.blendFloor) {
					const float gs = std::hypot(x, y);
					const float ts = std::hypot(g_heldMove.x, g_heldMove.y);
					if (g_heldMove.along > 0.0f && ts > 1e-4f) {
						const float held = std::atan2(g_heldMove.y, g_heldMove.x);
						const float off = gs > 0.5f * ts ? std::remainder(std::atan2(y, x) - held, 6.2831853f) * (1.0f - g_heldMove.along) : 0.0f;
						const float speed = std::max(gs, ts);
						x = std::cos(held + off) * speed;
						y = std::sin(held + off) * speed;
						return true;
					}
					if (ts <= 1e-4f || gs >= ts * 0.92f) return leftFistMatched;
					if (gs > 0.15f * ts) {
						x = x / gs * ts;
						y = y / gs * ts;
					} else {
						x = g_heldMove.x;
						y = g_heldMove.y;
					}
					return true;
				}
				x = g_heldMove.x;
				y = g_heldMove.y;
				return true;
			}
			if (!g_heldMove.hasInput) return leftFistMatched;

			float floorSpeed = 0.0f;
			if (Movement::GetSprintJumpCarry(controller.context, floorSpeed) && floorSpeed > std::hypot(g_heldMove.x, g_heldMove.y)) {
				static float s_x = 0.0f, s_y = 0.0f, s_stuck = 0.0f;
				static std::chrono::steady_clock::time_point s_at{};
				const auto now = std::chrono::steady_clock::now();
				const float held = std::max(1e-4f, std::hypot(g_heldMove.x, g_heldMove.y)), dx = g_heldMove.x / held, dy = g_heldMove.y / held;
				const float since = std::chrono::duration<float>(now - s_at).count(), dt = std::min(since, 0.05f);
				s_at = now;
				if (const float speed = std::hypot(x, y); speed >= 0.95f * floorSpeed) {
					s_x = x;
					s_y = y;
					s_stuck = 0.0f;
					return leftFistMatched;
				}
				if (since > 0.1f) {
					const float vx = g_airVelX.load(), vy = g_airVelY.load(), v = std::hypot(vx, vy);
					s_x = (v > 50.0f ? vx / v : dx) * floorSpeed;
					s_y = (v > 50.0f ? vy / v : dy) * floorSpeed;
					s_stuck = 0.0f;
				}

				RE::hkVector4 real{};
				controller.GetLinearVelocityImpl(real);
				s_stuck = std::hypot(real.quad.m128_f32[0], real.quad.m128_f32[1]) < 0.35f * floorSpeed ? s_stuck + dt : 0.0f;
				if (s_stuck < 0.12f) {
					const float k = std::min(1.0f, dt * 14.0f);
					s_x += (dx * floorSpeed - s_x) * k;
					s_y += (dy * floorSpeed - s_y) * k;
					const float len = std::hypot(s_x, s_y), up = len > 1e-4f ? floorSpeed / len : 0.0f;
					if (len > 0.3f * floorSpeed) {
						s_x *= up;
						s_y *= up;
					}
					x = s_x;
					y = s_y;
					return true;
				}
			}

			if (std::hypot(x, y) >= std::hypot(g_heldMove.x, g_heldMove.y)) return leftFistMatched;
			x = g_heldMove.x;
			y = g_heldMove.y;
			return true;
		}

		using ProxyConstraints = void (*)(RE::bhkCharProxyController*, const RE::hkpCharacterProxy*,
			const RE::hkArray<RE::hkpRootCdPoint>&, RE::hkpSimplexSolverInput&);
		ProxyConstraints g_nativeConstraints{};
		void ApplyProxyMovement(RE::bhkCharProxyController* self, const RE::hkpCharacterProxy* proxy,
			const RE::hkArray<RE::hkpRootCdPoint>& contacts, RE::hkpSimplexSolverInput& input)
		{
			g_nativeConstraints(self, proxy, contacts, input);
			GetHeldOrDodgeVelocity(*self, input.velocity.quad.m128_f32[0], input.velocity.quad.m128_f32[1]);
		}

		using RigidVelocity = void (*)(RE::bhkCharacterController*, const RE::hkVector4&);
		RigidVelocity g_nativeRigidVelocity{};
		void ApplyRigidMovement(RE::bhkCharacterController* self, const RE::hkVector4& velocity)
		{
			RE::hkVector4 requested = velocity;
			GetHeldOrDodgeVelocity(*self, requested.quad.m128_f32[0], requested.quad.m128_f32[1]);
			g_nativeRigidVelocity(self, requested);
		}

		template <int State>
		struct HeldPhysics
		{
			using UpdateFn = void (*)(void*, RE::hkpCharacterContext&, const RE::hkpCharacterInput&, RE::hkpCharacterOutput&);
			static inline UpdateFn original{};

			static void Update(void* state, RE::hkpCharacterContext& ctx, const RE::hkpCharacterInput& input, RE::hkpCharacterOutput& out)
			{
				original(state, ctx, input, out);
				if (!GetConfig().enabled) return;
				if constexpr (State == 0) {
					float dvx = 0.0f, dvy = 0.0f, gameBlend = -1.0f;
					if (Dodge::TryGetPhysicsVelocity(ctx, dvx, dvy, &gameBlend)) {
						auto& v = out.velocity.quad.m128_f32;
						if (gameBlend >= 0.0f) {
							dvx = std::lerp(dvx, v[0], gameBlend);
							dvy = std::lerp(dvy, v[1], gameBlend);
						} else {
							v[0] = dvx;
							v[1] = dvy;
						}

						const auto& n = input.surfaceInfo.surfaceNormal.quad.m128_f32;
						const float nLen2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
						if (ctx.currentState == RE::hkpCharacterStateType::kOnGround && !input.wantJump &&
							input.surfaceInfo.supportedState.get() != RE::hkpSurfaceInfo::SupportedState::kUnsupported &&
							n[2] > 0.5f && nLen2 > 0.8f && nLen2 < 1.25f) {
							const float speed = std::hypot(dvx, dvy);
							const float follow = std::clamp(-(n[0] * dvx + n[1] * dvy) / n[2], -speed, speed);
							v[2] = std::min(v[2], follow - 0.02f * speed);
						}
						return;
					}
					float groundScale = 1.0f;
					if (Movement::GetGroundSpeedScale(ctx, groundScale)) {
						out.velocity.quad.m128_f32[0] *= groundScale;
						out.velocity.quad.m128_f32[1] *= groundScale;
					}
				}
				if constexpr (State != 0) {
					float floorSpeed = 0.0f;
					if (Movement::GetSprintJumpCarry(ctx, floorSpeed)) {
						auto& v = out.velocity.quad.m128_f32;
						const float speed = std::hypot(v[0], v[1]);
						if (speed > 1e-3f && speed < floorSpeed) {
							const float s = floorSpeed / speed;
							v[0] *= s;
							v[1] *= s;
						}
					}
				}
				std::shared_lock lock(g_moveMutex);
				const auto& move = g_heldMove;
				if (!move.active || !move.controller || &move.controller->context != &ctx) return;
				auto& v = out.velocity.quad.m128_f32;
				if constexpr (State == 0) {
					float vx = move.x, vy = move.y;
					if (move.blendFloor) {
						const float gs = std::hypot(v[0], v[1]);
						const float ts = std::hypot(move.x, move.y);
						if (ts <= 1e-4f || gs >= ts * 0.92f) return;
						if (gs > 0.15f * ts) {
							vx = v[0] / gs * ts;
							vy = v[1] / gs * ts;
						}
					}
					v[0] = vx;
					v[1] = vy;

					const auto& n = input.surfaceInfo.surfaceNormal.quad.m128_f32;
					const float nLen2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
					if (ctx.currentState == RE::hkpCharacterStateType::kOnGround && !input.wantJump &&
						input.surfaceInfo.supportedState.get() != RE::hkpSurfaceInfo::SupportedState::kUnsupported &&
						n[2] > 0.5f && nLen2 > 0.8f && nLen2 < 1.25f) {
						const float speed = std::hypot(vx, vy);
						if (speed > 1e-3f) {
							const float follow = std::clamp(-(n[0] * vx + n[1] * vy) / n[2], -speed, speed);
							v[2] = std::min(v[2], follow - 0.02f * speed);
						}
					}
				} else {
					if (!move.hasInput) return;
					const float desiredSpeed = std::hypot(move.x, move.y);
					if (desiredSpeed <= 1e-4f) return;
					const float dx = move.x / desiredSpeed, dy = move.y / desiredSpeed;
					const float curProj = v[0] * dx + v[1] * dy;
					const float tgtProj = std::max(desiredSpeed, curProj);
					const float rate = std::min(1.0f, std::clamp(input.stepInfo.deltaTime, 0.0f, 0.1f) * 14.0f);
					v[0] += (dx * tgtProj - v[0]) * rate;
					v[1] += (dy * tgtProj - v[1]) * rate;
				}
			}

			static void Install(REL::VariantID id)
			{
				REL::Relocation<std::uintptr_t> table{ id };
				original = reinterpret_cast<UpdateFn>(table.write_vfunc(0x06, &Update));
			}
		};

		void GetUnifiedMoveInput(float& outX, float& outY, bool& outHasInput)
		{
			const auto keys = g_moveButtons | g_arrowButtons;
			float x = float(bool(keys & 8)) - float(bool(keys & 4));
			float y = float(bool(keys & 1)) - float(bool(keys & 2));
			if (!keys && g_stickMoving) {
				x = g_stick.x;
				y = g_stick.y;
			}
			if (!keys && !g_stickMoving) {
				float tx = 0.0f, ty = 0.0f;
				TDMBuiltin::GetAnalogMoveVector(tx, ty);
				if (std::hypot(tx, ty) >= 0.15f) {
					x = tx;
					y = ty;
				}
			}
			const float len = std::hypot(x, y);
			outHasInput = (len >= 0.15f);
			if (outHasInput && len > 1.0f) {
				x /= len;
				y /= len;
			}
			outX = x;
			outY = y;
		}

		float g_takeoffGroundSpeed{ 275.0f };

		std::atomic_bool g_bowSprint{ false };
		std::atomic_bool g_blockSprintBash{ false };
		std::atomic_int g_blockSprintGuard{ 0 };
		std::atomic_bool g_blockSprint{ false };

		std::atomic<float> g_bowLegYaw{ 0.0f };
		constexpr float kBowSprintForward = 0.30f;
		std::atomic<std::int64_t> g_sprintClipAt{ 0 };
		std::atomic_bool g_bowCarry{ false };
		std::atomic_bool g_bowShotOver{ false };
		bool BowAttackDown();
		std::atomic<float> g_gameSprintSpeed{ 0.0f };

		bool IsBowAimState(RE::ATTACK_STATE_ENUM a_state)
		{
			return a_state != RE::ATTACK_STATE_ENUM::kNone && a_state != RE::ATTACK_STATE_ENUM::kBash;
		}

		bool BowSprintAhead(float ix, float iy)
		{
			const float maxDeg = std::clamp(GetConfig().bowSprintLegTurn, 0.0f, 60.0f);
			if (maxDeg <= 0.0f) return iy > kBowSprintForward * std::max(1e-4f, std::hypot(ix, iy));

			return std::abs(std::atan2(ix, iy)) < (g_bowSprint.load() ? 80.0f : 68.0f) * 0.0174533f;
		}

		RE::TESObjectWEAP* RightRangedWeapon(RE::PlayerCharacter* a_pc)
		{
			auto* obj = a_pc ? a_pc->GetEquippedObject(false) : nullptr;
			auto* weapon = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
			return weapon && (weapon->IsBow() || weapon->IsCrossbow()) ? weapon : nullptr;
		}

		std::mutex g_bowPerkMutex;
		std::vector<RE::BGSPerk*> g_bowPerks;

		bool HasRangerPerk(RE::PlayerCharacter* a_pc)
		{
			std::lock_guard lk(g_bowPerkMutex);
			for (auto* p : g_bowPerks) {
				if (p && a_pc->HasPerk(p)) return true;
			}
			return false;
		}

		const char* BowSprintRefusal(RE::PlayerCharacter* a_pc, bool a_holding)
		{
			const auto& cfg = GetConfig();
			auto* st = a_pc->AsActorState();
			if (!cfg.bowDrawnSprint) return "bBowDrawnSprint is off";
			if (st->IsSneaking()) return "sneaking";
			if (st->IsSwimming()) return "swimming";
			if (a_pc->IsOnMount()) return "mounted";
			if (Dodge::IsDodging(a_pc)) return "dodging";
			if (cfg.bowSprintNeedsRanger && !HasRangerPerk(a_pc)) return "no perk from sBowSprintPerks (Needs a perk is on)";
			if (a_holding) return "an attack is held";
			if (!Movement::IsSprintHeld()) return "Sprint not held";
			if (Offsets::InMidair(a_pc)) return "in the air";
			return nullptr;
		}

		void BowSwitchTrace(RE::PlayerCharacter* pc, bool bowSprint, bool carry, float speed, float dt)
		{
			struct Row
			{
				float t, speed, rx, ry, rz, yaw, pitch, cc;
			};
			static std::array<Row, 12> s_ring{};
			static int s_ringN = 0, s_after = 0, s_switches = 0;
			static float s_t = 0.0f;
			static bool s_prevBow = false, s_prevCarry = false;
			if (!GetConfig().logDiagnostics || !pc) return;
			s_t += dt;
			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!cam || !cam->cameraRoot) return;
			const auto& cw = cam->cameraRoot->world;
			const auto pp = pc->GetPosition();
			const float h = pc->GetAngleZ();
			const float dx = cw.translate.x - pp.x, dy = cw.translate.y - pp.y;
			const float fx = cw.rotate.entry[0][1], fy = cw.rotate.entry[1][1], fz = cw.rotate.entry[2][1];
			float cc = 0.0f;
			if (auto* root = pc->Get3D(false)) {
				if (auto* n = root->GetObjectByName("Camera Control")) cc = n->local.translate.z;
			}
			float yaw = std::atan2(fx, fy) - h;
			while (yaw > 3.14159265f) yaw -= 6.2831853f;
			while (yaw < -3.14159265f) yaw += 6.2831853f;
			const Row row{ s_t, speed, dx * std::cos(h) - dy * std::sin(h), dx * std::sin(h) + dy * std::cos(h), cw.translate.z - pp.z,
				yaw * 57.29578f, std::asin(std::clamp(fz, -1.0f, 1.0f)) * 57.29578f, cc };
			const char* why = nullptr;
			if (bowSprint && !s_prevBow && !carry) why = "draw while sprinting";
			else if (carry && !s_prevCarry) why = "shot ended (carry)";
			else if (!bowSprint && s_prevBow) why = "hand-over to the game's sprint";
			s_prevBow = bowSprint;
			s_prevCarry = carry;
			auto line = [](const char* tag, const Row& r) {
				logger::info("Bow switch trace {} t={:.3f} speed {:.0f} cam right {:.1f} fwd {:.1f} up {:.1f} heading {:.1f} pitch {:.1f} camctl z {:.2f}",
					tag, r.t, r.speed, r.rx, r.ry, r.rz, r.yaw, r.pitch, r.cc);
			};
			if (why && s_switches < 4) {
				++s_switches;
				logger::info("Bow switch trace: {} (switch {} of 4 traced)", why, s_switches);
				const int n = std::min(s_ringN, static_cast<int>(s_ring.size()));
				for (int i = n; i > 0; --i) line("before", s_ring[(s_ringN - i) % s_ring.size()]);
				s_after = 48;
			}
			if (s_after > 0) {
				--s_after;
				line("after", row);
			}
			s_ring[s_ringN % s_ring.size()] = row;
			++s_ringN;
		}

		std::string_view CurrentAttackName(RE::PlayerCharacter* pc)
		{
			auto* process = pc ? pc->GetActorRuntimeData().currentProcess : nullptr;
			const auto* attack = process && process->high ? process->high->attackData.get() : nullptr;
			const char* name = attack ? attack->event.c_str() : nullptr;
			return name ? std::string_view(name) : std::string_view{};
		}

		bool MultiHitAttack(RE::PlayerCharacter* pc)
		{
			return CurrentAttackName(pc).find("Dual") != std::string_view::npos;
		}

		bool LastHitOver(RE::PlayerCharacter* pc, std::int64_t lastHit)
		{
			using Clock = std::chrono::steady_clock;
			return !MultiHitAttack(pc) || g_attackWinAt.load() > lastHit || Clock::now() - Clock::time_point(Clock::duration(lastHit)) > std::chrono::milliseconds(600);
		}

		bool LastHitThrough(std::int64_t lastHit)
		{
			using Clock = std::chrono::steady_clock;
			return g_runOut.hits.load() >= 3 && (PoseEngine::SwingTwist() < 62.0f || Clock::now() - Clock::time_point(Clock::duration(lastHit)) > std::chrono::milliseconds(450));
		}

		void PublishHeldMovement(RE::PlayerCharacter* pc, bool airborneAttack, float dt)
		{
			float actualVx = 0.0f, actualVy = 0.0f, actualSpeed = 0.0f;
			static RE::NiPoint3 s_prevPlayerPos{};
			static std::chrono::steady_clock::time_point s_prevPosT{};
			static bool s_hasPrevPos = false;
			static float s_attackUp = 0.0f;
			if (!airborneAttack) s_attackUp = 0.0f;
			if (pc && !Offsets::InMidair(pc)) {
				if (auto* c = pc->GetCharController()) {
					RE::hkVector4 v{};
					c->GetLinearVelocityImpl(v);
					const float invWs = 1.0f / std::max(1e-5f, RE::bhkWorld::GetWorldScale());
					actualVx = v.quad.m128_f32[0] * invWs;
					actualVy = v.quad.m128_f32[1] * invWs;
					actualSpeed = std::hypot(actualVx, actualVy);
					g_takeoffGroundSpeed = actualSpeed;
				}
				const auto posNow = pc->GetPosition();
				const auto tPos = std::chrono::steady_clock::now();
				if (s_hasPrevPos) {
					const float dtPos = std::chrono::duration<float>(tPos - s_prevPosT).count();
					if (dtPos > 0.002f && dtPos < 0.25f) {
						const float pvx = (posNow.x - s_prevPlayerPos.x) / dtPos;
						const float pvy = (posNow.y - s_prevPlayerPos.y) / dtPos;
						const float pspd = std::hypot(pvx, pvy);
						if (pspd < 800.0f && pspd > actualSpeed) {
							actualVx = pvx;
							actualVy = pvy;
							actualSpeed = pspd;
						}
					}
				}
				s_prevPlayerPos = posNow;
				s_prevPosT = tPos;

				static float s_gameSprintFor = 0.0f;
				const auto* stSp = pc->AsActorState();
				if (stSp && stSp->IsSprinting() && !g_bowSprint.load() && g_holdGait.load() == 0 && actualSpeed > 150.0f) {
					s_gameSprintFor += dt;
					if (s_gameSprintFor > 0.5f) {
						const float cur = g_gameSprintSpeed.load(), own = g_takeoffGroundSpeed;
						if (own > 150.0f) g_gameSprintSpeed.store(cur > 0.0f ? cur + (own - cur) * 0.1f : own);
					}
				} else {
					s_gameSprintFor = 0.0f;
				}
				s_hasPrevPos = true;
			} else {
				s_hasPrevPos = false;
				if (auto* c = pc ? pc->GetCharController() : nullptr) {
					RE::hkVector4 v{};
					c->GetLinearVelocityImpl(v);
					const float invWs = 1.0f / std::max(1e-5f, RE::bhkWorld::GetWorldScale());
					const float vx = v.quad.m128_f32[0] * invWs, vy = v.quad.m128_f32[1] * invWs, k = std::min(1.0f, 700.0f / std::max(1.0f, std::hypot(vx, vy)));

					const float vz = v.quad.m128_f32[2] * invWs;
					bool contact = false;
					if (airborneAttack && s_attackUp < -150.0f && std::abs(vx) < 1.0f && std::abs(vy) < 1.0f && std::abs(vz) < 1.0f &&
						Within(g_airVelAt.load(), 60) && GetConfig().holdRunSprint && Movement::IsSprintHeld() && !AttackCompat::AirAttackAside()) {
						const auto* item = pc->GetEquippedObject(false);
						const auto* weapon = item ? item->As<RE::TESObjectWEAP>() : nullptr;
						float ix = 0.0f, iy = 0.0f;
						bool moving = false;
						GetUnifiedMoveInput(ix, iy, moving);
						const float yaw = pc->GetAngleZ();
						contact = moving && iy > 0.64f * std::hypot(ix, iy) && weapon && (weapon->IsTwoHandedSword() || weapon->IsTwoHandedAxe()) &&
							g_airVelX.load() * std::sin(yaw) + g_airVelY.load() * std::cos(yaw) > 150.0f;
					}
					s_attackUp = airborneAttack ? vz : 0.0f;
					if (!contact) {
						g_airVelX.store(vx * k);
						g_airVelY.store(vy * k);
						g_airVelAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
					}
				}
			}
			if (!pc || Dodge::IsDodging(pc) || pc->IsOnMount() || pc->IsInKillMove()) g_bridge.until.store(0);
			HeldMovement move{};
			auto* map = RE::ControlMap::GetSingleton();
			const auto& mcfg = GetConfig();
			auto* stMove = pc ? pc->AsActorState() : nullptr;
			const bool holding = IsHoldingAttack();
			const bool airWithAttackHeld = pc && Offsets::InMidair(pc) && (g_attackButtons != 0);
			const auto atkState = stMove ? stMove->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
			const bool meleeAtkNow = atkState == RE::ATTACK_STATE_ENUM::kDraw ||
				atkState == RE::ATTACK_STATE_ENUM::kSwing ||
				atkState == RE::ATTACK_STATE_ENUM::kHit ||
				atkState == RE::ATTACK_STATE_ENUM::kNextAttack ||
				atkState == RE::ATTACK_STATE_ENUM::kFollowThrough;
			bool graphAttacking = false;
			if (pc) pc->GetGraphVariableBool("IsAttacking", graphAttacking);
			bool isRangedWeapon = false;
			if (pc) {
				if (auto* obj = pc->GetEquippedObject(false)) {
					if (auto* w = obj->As<RE::TESObjectWEAP>(); w && (w->IsBow() || w->IsCrossbow())) {
						isRangedWeapon = true;
					}
				}
			}
			const bool sneakingOnGround = mcfg.enabled && mcfg.sneakAttackMove && !airborneAttack &&
				pc && stMove && stMove->IsSneaking() && !Offsets::InMidair(pc) && !stMove->IsSwimming() &&
				!pc->IsBlocking() && !Dodge::IsDodging(pc) && !isRangedWeapon;
			static std::chrono::steady_clock::time_point s_lastSneakAtkT{};
			static std::chrono::steady_clock::time_point s_lastSneakHoldT{};
			static bool s_hadSneakAtk = false;
			static bool s_sneakHoldActive = false;
			const auto now = std::chrono::steady_clock::now();
			const bool sneakHolding = sneakingOnGround && holding;
			const float sinceHold = s_sneakHoldActive ? std::chrono::duration<float>(now - s_lastSneakHoldT).count() : 10.0f;

			const bool holdReleaseBridge = s_sneakHoldActive && sinceHold < 0.25f;
			const bool sneakAttack = sneakingOnGround && !holding && atkState != RE::ATTACK_STATE_ENUM::kBash &&
				(meleeAtkNow || graphAttacking || IsReleasingHold() || holdReleaseBridge);
			if (sneakHolding) {
				s_sneakHoldActive = true;
				s_lastSneakHoldT = now;
			} else if (!sneakAttack || !sneakingOnGround) {
				s_sneakHoldActive = false;
			}
			if (sneakAttack || sneakHolding) {
				s_lastSneakAtkT = now;
				s_hadSneakAtk = true;
			}
			const float carryEl = s_hadSneakAtk ? std::chrono::duration<float>(now - s_lastSneakAtkT).count() : 10.0f;
			const bool sneakCarry = !sneakAttack && !sneakHolding && sneakingOnGround && s_hadSneakAtk && carryEl < 0.38f;
			if (!sneakAttack && !sneakHolding && !sneakCarry) {
				s_hadSneakAtk = false;
			}
			std::uint8_t sneakLegsMode = 0;
			bool bowSprint = false;
			const char* bowWhy = nullptr;

			static std::chrono::steady_clock::time_point s_loosedAt{};

			static std::chrono::steady_clock::time_point s_bowClock = std::chrono::steady_clock::now();
			s_bowClock += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(std::clamp(dt, 0.0f, 0.1f) * std::clamp(RE::BSTimer::QGlobalTimeMultiplier(), 0.05f, 2.0f)));
			const auto bowNow = s_bowClock;
			const auto shot = stMove ? stMove->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
			const bool loosed = shot >= RE::ATTACK_STATE_ENUM::kBowReleasing && shot <= RE::ATTACK_STATE_ENUM::kBowFollowThrough;
			if (!loosed) s_loosedAt = {};
			else if (s_loosedAt == std::chrono::steady_clock::time_point{}) s_loosedAt = bowNow;
			const auto* bowCam = RE::PlayerCamera::GetSingleton();
			const bool bowLand = mcfg.enabled && mcfg.bowLandingTurn && !REL::Module::IsVR();
			const bool shotOut = loosed && bowLand && !(bowCam && bowCam->IsInFirstPerson()) && !BowAttackDown();
			const bool gone = shotOut && bowNow - s_loosedAt >= std::chrono::milliseconds(280);
			const bool turnsFree = TDMBuiltin::IsDirectionalActive() && !(bowCam && bowCam->IsInFirstPerson()) && !static_cast<bool>(TDMBuiltin::GetCurrentTargetLock());
			static bool s_bowSpent = false;
			if (pc && stMove && !holding && BowAimSprintable(pc) && Movement::IsSprintHeld() && !Offsets::InMidair(pc)) {
				float bx = 0.0f, by = 0.0f;
				bool bowInput = false;
				GetUnifiedMoveInput(bx, by, bowInput);
				auto* avo = pc->AsActorValueOwner();
				const float stamina = avo ? avo->GetActorValue(RE::ActorValue::kStamina) : 0.0f;
				const float maxStamina = avo ? std::max(1.0f, pc->GetActorValueMax(RE::ActorValue::kStamina)) : 100.0f;
				if (stamina <= 1.0f) {
					if (!s_bowSpent) Offsets::FlashHUDMeter(RE::ActorValue::kStamina);
					s_bowSpent = true;
				} else if (stamina >= std::max(10.0f, 0.10f * maxStamina)) {
					s_bowSpent = false;
				}

				bowSprint = bowInput && !s_bowSpent && BowSprintAhead(bx, by);
				if (!bowSprint) bowWhy = !bowInput ? "no move input" : (s_bowSpent ? "out of stamina" : "not moving forward");
			} else if (mcfg.logDiagnostics && pc && stMove && mcfg.enabled) {
				auto* bow = RightRangedWeapon(pc);
				if (bow && bow->IsBow() && IsBowAimState(stMove->GetAttackState())) bowWhy = BowSprintRefusal(pc, holding);
			}

			static bool s_prevBowSprint = false;
			static bool s_carry = false;
			static std::chrono::steady_clock::time_point s_carryStart{};

			const bool early = bowSprint && gone;
			const float carryMost = bowLand ? 1.0f : 0.6f;
			if (bowSprint && !early) {
				s_carry = false;
			} else if (pc && stMove && !holding && mcfg.enabled && mcfg.bowDrawnSprint) {
				const bool leftAim = early || shot == RE::ATTACK_STATE_ENUM::kNone;
				if ((s_prevBowSprint || early) && leftAim && !s_carry) {
					s_carry = true;
					s_carryStart = now;
				}
				if (s_carry && early) s_carryStart = now;
				if (s_carry) {
					const float el = std::chrono::duration<float>(now - s_carryStart).count();
					const bool clipStarted = g_sprintClipAt.load() >= s_carryStart.time_since_epoch().count();
					float bx = 0.0f, by = 0.0f;
					bool bowInput = false;
					GetUnifiedMoveInput(bx, by, bowInput);
					auto* avo = pc->AsActorValueOwner();
					const bool stamina = avo && avo->GetActorValue(RE::ActorValue::kStamina) > 1.0f;
					const bool keep = !clipStarted && el < carryMost && leftAim && Movement::IsSprintHeld() && !Offsets::InMidair(pc) &&
						stamina && bowInput && BowSprintAhead(bx, by) && !stMove->IsSneaking() &&
						!stMove->IsSwimming() && !pc->IsOnMount() && !Dodge::IsDodging(pc);
					if (keep) {
						bowSprint = true;
					} else {
						s_carry = false;
						if (mcfg.logDiagnostics) {
							logger::info("Bow sprint: carried {:.2f} s past the shot ({})", el, clipStarted ? "the game's sprint clip started" :
								el >= carryMost ? "time limit" : "sprint input or conditions ended");
						}
					}
				}
			} else {
				s_carry = false;
			}

			static std::chrono::steady_clock::time_point s_floorUntil{};

			static bool s_airBow = false, s_wasMidair = false;
			static float s_airSpeed = 0.0f;
			static std::chrono::steady_clock::time_point s_landedAt{}, s_landUntil{};
			const bool midair = pc && Offsets::InMidair(pc);
			const auto* bowOut = pc && stMove && bowLand ? RightRangedWeapon(pc) : nullptr;
			const bool onFoot = bowOut && bowOut->IsBow() && !stMove->IsSneaking() && !stMove->IsSwimming() && !pc->IsOnMount() && !pc->IsDead() && !Dodge::IsDodging(pc);
			if (!onFoot) {
				s_airBow = false;
				s_landUntil = {};
			} else if (midair) {
				const float speed = std::hypot(g_airVelX.load(), g_airVelY.load());
				s_airSpeed = s_wasMidair ? std::max(speed, s_airSpeed - 1000.0f * std::clamp(dt, 0.0f, 0.1f)) : speed;
				s_airBow = s_airBow || s_prevBowSprint || IsBowAimState(shot);
				s_landUntil = {};
				for (const char* v : { "bAnimationDriven", "SkyParkourOngoing" }) {
					bool driven = false;
					if (s_airBow && shot == RE::ATTACK_STATE_ENUM::kNone && pc->GetGraphVariableBool(v, driven) && driven) s_airBow = false;
				}
			} else if (s_airBow) {
				s_airBow = false;
				s_landedAt = bowNow;
				s_landUntil = bowNow + std::chrono::milliseconds(600);
			}
			s_wasMidair = midair;
			if (shot != RE::ATTACK_STATE_ENUM::kNone && !shotOut) s_landUntil = {};
			else if (shotOut && bowNow < s_landUntil) s_landUntil = bowNow + std::chrono::milliseconds(600);
			if (s_prevBowSprint && !bowSprint) s_floorUntil = bowNow + std::chrono::milliseconds(450);
			const bool bowFloor = !bowSprint && pc && stMove && bowNow < s_floorUntil && Movement::IsSprintHeld() && !Offsets::InMidair(pc) &&
				!holding && !stMove->IsSneaking() && !stMove->IsSwimming() &&
				!(bowLand && pc->AsActorValueOwner() && pc->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina) <= 1.0f);
			const bool landRun = bowNow < s_landUntil && !midair && !bowSprint && !bowFloor && !holding;
			s_prevBowSprint = bowSprint;
			g_bowCarry.store(s_carry && bowSprint);

			static bool s_over = false;
			static std::chrono::steady_clock::time_point s_overAt{}, s_endAsked{};
			bool over = s_carry && bowSprint && early, runsOn = false;
			if (gone && pc && !holding && (midair || landRun)) {
				float bx = 0.0f, by = 0.0f;
				bool bowInput = false;
				GetUnifiedMoveInput(bx, by, bowInput);
				auto* avo = pc->AsActorValueOwner();

				const bool ahead = bowInput && BowSprintAhead(bx, by);

				runsOn = onFoot && bowInput && (landRun || (bx < 0.0f && turnsFree));
				over = over || (midair && onFoot && ahead && BowAimSprintable(pc) && Movement::IsSprintHeld() && !s_bowSpent && avo && avo->GetActorValue(RE::ActorValue::kStamina) > 1.0f);
			}
			if (over) s_overAt = now;
			s_over = gone && (s_over || over || runsOn);
			if (s_over && !over && pc && !midair && now - s_overAt > std::chrono::milliseconds(50) && now - s_endAsked > std::chrono::milliseconds(200)) {
				s_endAsked = now;
				const bool ok = pc->NotifyAnimationGraph("attackStop");
				if (mcfg.logDiagnostics) {
					logger::info("Bow shot over without the sprint: attackStop {:.2f} s after the release, accepted={}", std::chrono::duration<float>(bowNow - s_loosedAt).count(), ok);
				}
			}
			g_bowShotOver.store(s_over);
			BowSwitchTrace(pc, bowSprint, s_carry && bowSprint, actualSpeed, dt);
			static const char* s_lastBowWhy = nullptr;
			if (mcfg.logDiagnostics && bowWhy != s_lastBowWhy) {
				if (bowWhy) logger::info("Bow sprint: off while aiming ({})", bowWhy);
				s_lastBowWhy = bowWhy;
			}
			if (g_bowSprint.exchange(bowSprint) != bowSprint && mcfg.logDiagnostics) {
				logger::info("Bow sprint: {} (attack state {})", bowSprint ? "on (aiming a bow with Sprint held)" : "off",
					stMove ? static_cast<int>(stMove->GetAttackState()) : -1);
			}

			const bool blockSprint = g_blockSprint.load() && pc && !holding && !bowSprint;
			static bool s_prevBlockSprint = false;
			static std::chrono::steady_clock::time_point s_blockFloorUntil{};
			if (s_prevBlockSprint && !blockSprint) {
				const bool on = pc && Movement::IsSprintHeld() && !pc->IsBlocking() && !Offsets::InMidair(pc);
				s_blockFloorUntil = now + std::chrono::milliseconds(on ? 450 : 0);
			}
			s_prevBlockSprint = blockSprint;
			const bool blockFloor = !blockSprint && !holding && !bowSprint && pc && stMove && now < s_blockFloorUntil && Movement::IsSprintHeld() &&
				!pc->IsBlocking() && !Offsets::InMidair(pc) && !stMove->IsSneaking() && !stMove->IsSwimming() &&
				atkState == RE::ATTACK_STATE_ENUM::kNone;

			const bool runOut = g_runOut.move.load() && pc && !holding && !bowSprint && !blockSprint;
			static bool s_prevRunOut = false;
			static std::chrono::steady_clock::time_point s_runFloorUntil{};
			if (s_prevRunOut && !runOut) s_runFloorUntil = now + std::chrono::milliseconds(g_runOut.part == RunOut::Part::kTail ? 450 : 0);
			s_prevRunOut = runOut;
			const bool runFloor = !runOut && !blockSprint && !blockFloor && !bowFloor && !holding && !bowSprint && pc && stMove && now < s_runFloorUntil &&
				!pc->IsBlocking() && !Offsets::InMidair(pc) && !stMove->IsSneaking() && !stMove->IsSwimming() && atkState == RE::ATTACK_STATE_ENUM::kNone;
			const bool dualMove = g_dualMove.move.load() && pc && !holding && !bowSprint && !blockSprint && !runOut && !Offsets::InMidair(pc);
			const bool canMove = pc && (holding || airborneAttack || airWithAttackHeld || sneakAttack || sneakCarry || bowSprint || bowFloor || blockSprint || blockFloor || runOut || runFloor || dualMove || (midair && s_airBow) || landRun) &&
				map && map->IsMovementControlsEnabled() && !pc->IsDead() && !pc->IsOnMount() && !pc->IsInKillMove() &&
				!TDMBuiltin::IsPlayerAIControlled(pc) &&
				(!stMove || (!stMove->IsSwimming() && stMove->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
								stMove->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal)) &&
				!Dodge::IsDodging(pc);
			const bool melee = canMove && (sneakAttack || sneakHolding) && (holding || atkState < RE::ATTACK_STATE_ENUM::kBowDraw);
			const bool steer = TDMBuiltin::BeginSneakTurn(melee ? pc : nullptr, dt);
			if (canMove) {
				float ix = 0.0f, iy = 0.0f;
				bool hasInput = false;
				GetUnifiedMoveInput(ix, iy, hasInput);
				if (sneakCarry && !hasInput) {
					s_hadSneakAtk = false;
				}

				float yaw = pc->GetAngleZ();
				auto* cam = RE::PlayerCamera::GetSingleton();
				if (cam && cam->currentState && cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson)) {
					yaw += static_cast<RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.x;
				}
				const float worldFwdX = std::sin(yaw), worldFwdY = std::cos(yaw);
				const float worldRgtX = std::cos(yaw), worldRgtY = -std::sin(yaw);
				float wx = worldRgtX * ix + worldFwdX * iy;
				float wy = worldRgtY * ix + worldFwdY * iy;
				if (steer && hasInput) {
					const float sx = std::sin(pc->GetAngleZ()), sy = std::cos(pc->GetAngleZ());
					const float magnitude = std::hypot(ix, iy);
					const float alignment = (sx * wx + sy * wy) / magnitude;
					const float speed = magnitude * std::clamp(1.0f + alignment, 0.0f, 1.0f);
					wx = sx * speed;
					wy = sy * speed;
				}
				if (bowSprint || bowFloor) {
					const bool ahead = hasInput && BowSprintAhead(ix, iy);
					const float maxTurn = std::clamp(mcfg.bowSprintLegTurn, 0.0f, 60.0f) * 0.0174533f;
					static float s_leg = 0.0f;
					static bool s_legBow = false;
					const float want = ahead && maxTurn > 0.0f ? std::clamp(std::atan2(ix, iy), -maxTurn, maxTurn) : 0.0f;
					if (bowSprint) {
						s_leg = s_legBow ? s_leg + (want - s_leg) * (1.0f - std::exp(-std::clamp(dt, 0.0f, 0.1f) / 0.10f)) : want;
						g_bowLegYaw.store(s_leg);
						const float dir = pc->GetAngleZ() + s_leg;
						wx = ahead ? std::sin(dir) : 0.0f;
						wy = ahead ? std::cos(dir) : 0.0f;
					} else if (maxTurn > 0.0f) {
						const float len = std::max(1e-4f, std::hypot(wx, wy));
						wx = ahead ? wx / len : 0.0f;
						wy = ahead ? wy / len : 0.0f;
					} else {
						wx = ahead ? std::sin(pc->GetAngleZ()) : 0.0f;
						wy = ahead ? std::cos(pc->GetAngleZ()) : 0.0f;
					}
					s_legBow = bowSprint;
				}
				float baseSpeed = Offsets::InMidair(pc) ? 275.0f : 165.0f;
				if (sneakHolding || sneakAttack || sneakCarry) {
					auto* ctl = RE::PlayerControls::GetSingleton();
					auto* avo = pc->AsActorValueOwner();
					const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
					const bool running = !ctl || ctl->data.running;
					const float atkMult = ((sneakAttack || sneakHolding) && mcfg.attackMoveSlowdown)
						? std::clamp(1.0f - mcfg.attackMoveSpeedReduction / 200.0f, 0.6f, 1.0f)
						: 1.0f;
					baseSpeed = (running ? 210.0f : 80.0f) * sm * atkMult;
					auto dir8FromWorld = [&](float vx, float vy) -> std::uint8_t {
						const float faceYaw = pc->GetAngleZ();
						const float localX = vx * std::cos(faceYaw) - vy * std::sin(faceYaw);
						const float localY = vx * std::sin(faceYaw) + vy * std::cos(faceYaw);
						float deg = std::atan2(localX, localY) * (180.0f / 3.14159265f);
						if (deg < 0.0f) deg += 360.0f;
						return static_cast<std::uint8_t>(static_cast<int>(std::round(deg / 45.0f)) % 8);
					};
					if (hasInput) {
						g_sneakAtkDir8.store(steer ? 0 : dir8FromWorld(wx, wy), std::memory_order_relaxed);
						g_sneakAtkSpeed.store(std::max(baseSpeed, actualSpeed), std::memory_order_relaxed);
						float graphSpeed = 0.0f;
						pc->GetGraphVariableFloat("Speed", graphSpeed);

						if (sneakHolding || sneakAttack || (carryEl < 0.28f && graphSpeed < 0.65f * baseSpeed)) {
							sneakLegsMode = 2;
						}
					} else if ((sneakAttack || sneakHolding) && actualSpeed > 25.0f) {
						g_sneakAtkDir8.store(dir8FromWorld(actualVx, actualVy), std::memory_order_relaxed);
						g_sneakAtkSpeed.store(std::clamp(actualSpeed, 70.0f, 260.0f), std::memory_order_relaxed);
						sneakLegsMode = 2;
					} else if (sneakHolding || sneakAttack) {
						sneakLegsMode = 1;
					}
				}

				if (Offsets::InMidair(pc)) {
					auto* obj = pc->GetEquippedObject(false);
					auto* weap = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
					if (weap && (weap->IsBow() || weap->IsCrossbow())) {
						baseSpeed = std::max(100.0f, g_takeoffGroundSpeed);
					}
				}

				int gait = 0;
				const auto& hcfg = GetConfig();
				if (holding && hcfg.holdRunSprint && hasInput && !Offsets::InMidair(pc) && !pc->IsSneaking()) {
					auto* ctl = RE::PlayerControls::GetSingleton();
					auto* avo = pc->AsActorValueOwner();
					const float stamina = avo ? avo->GetActorValue(RE::ActorValue::kStamina) : 0.0f;
					const float maxStamina = avo ? std::max(1.0f, pc->GetActorValueMax(RE::ActorValue::kStamina)) : 100.0f;
					const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;

					static bool s_spent = false;
					static bool s_spentLogged = false;
					const float backAt = std::max(10.0f, 0.10f * maxStamina);
					if (stamina <= 1.0f) {
						s_spent = true;
					} else if (stamina >= backAt) {
						s_spent = false;
						s_spentLogged = false;
					}

					const auto* cam2 = RE::PlayerCamera::GetSingleton();
					const bool freeDir = !(cam2 && cam2->IsInFirstPerson()) && TDMBuiltin::IsDirectionalActive() &&
						!static_cast<bool>(TDMBuiltin::GetCurrentTargetLock());
					const float faceYaw = pc->GetAngleZ();
					const bool alongFacing = freeDir || (std::sin(faceYaw) * wx + std::cos(faceYaw) * wy) > 0.64f * std::max(1e-4f, std::hypot(wx, wy));
					if (Movement::IsSprintHeld() && !s_spent && alongFacing) {
						gait = 2;
						baseSpeed = std::max(baseSpeed, 500.0f * sm * hcfg.holdSprintSpeedMult);
					} else if (hcfg.holdRun && ctl && ctl->data.running && (stamina > 1.0f || hcfg.holdRunStaminaPerSec <= 0.0f)) {
						gait = 1;
						baseSpeed = std::max(baseSpeed, 370.0f * sm * hcfg.holdRunSpeedMult);
					}

					if (hcfg.logDiagnostics) {
						static int s_lastReason = -1;
						static int s_reasonLogs = 0;
						const int reason = !Movement::IsSprintHeld() ? 0 : s_spent ? 1 : !alongFacing ? 2 : 3;
						if (Movement::IsSprintHeld() && reason != s_lastReason && reason != 3 && s_reasonLogs < 100) {
							++s_reasonLogs;
							logger::info("Hold Attack: Sprint held but no sprint: {} (stamina {:.0f}, free directional {}, move vs facing {:.0f} deg)",
								reason == 1 ? "stamina spent" : "moving away from the facing", stamina, freeDir,
								std::acos(std::clamp((std::sin(faceYaw) * wx + std::cos(faceYaw) * wy) / std::max(1e-4f, std::hypot(wx, wy)), -1.0f, 1.0f)) *
									57.29578f);
						}
						s_lastReason = reason;
					}
					if (Movement::IsSprintHeld() && s_spent && !s_spentLogged) {
						s_spentLogged = true;
						Offsets::FlashHUDMeter(RE::ActorValue::kStamina);
						if (hcfg.logDiagnostics) {
							logger::info("Hold Attack: no sprint, stamina {:.1f} / {:.0f} (back at {:.0f}; in combat {})", stamina, maxStamina,
								backAt, pc->IsInCombat());
						}
					}
				}

				const float s_gameSprintSpeed = g_gameSprintSpeed.load();
				if (bowSprint) {
					auto* avo = pc->AsActorValueOwner();
					const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
					gait = 2;
					baseSpeed = s_gameSprintSpeed > 0.0f ? s_gameSprintSpeed : 500.0f * sm;
					static float s_loggedSpeed = -1.0f;
					if (hcfg.logDiagnostics && std::fabs(baseSpeed - s_loggedSpeed) > 15.0f) {
						s_loggedSpeed = baseSpeed;
						logger::info("Bow sprint: speed {:.0f} u/s ({})", baseSpeed, s_gameSprintSpeed > 0.0f ? "the game's measured sprint" : "500 x speed mult, no game sprint measured yet");
					}
				}
				if (blockSprint) {
					auto* avo = pc->AsActorValueOwner();
					const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
					gait = 2;
					baseSpeed = 500.0f * sm * hcfg.holdSprintSpeedMult;
					if (g_sprintCover.load()) {
						const float t = std::clamp(std::chrono::duration<float>(now - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_sprintCoverAt.load()))).count() / 0.5f, 0.0f, 1.0f);
						baseSpeed = std::lerp(baseSpeed, std::max(baseSpeed, s_gameSprintSpeed > 440.0f * sm ? s_gameSprintSpeed : 500.0f * sm), t * t * (3.0f - 2.0f * t));
					}
				}
				if (bowFloor || blockFloor) {
					auto* avo = pc->AsActorValueOwner();
					const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
					baseSpeed = g_gameSprintSpeed.load() > 440.0f * sm ? g_gameSprintSpeed.load() : 500.0f * sm;
				}
				if (landRun) {
					auto* avo = pc->AsActorValueOwner();
					const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
					const auto* ctl = RE::PlayerControls::GetSingleton();
					const bool ahead = hasInput && BowSprintAhead(ix, iy), run = !ctl || ctl->data.running;
					const bool sprint = ahead && Movement::IsSprintHeld() && avo && avo->GetActorValue(RE::ActorValue::kStamina) > 1.0f;
					float own = g_moveSpeeds[run ? 1 : 0][0] > 0.0f ? g_moveSpeeds[run ? 1 : 0][0] : (run ? 370.0f : 85.0f) * sm;
					if (run) own = std::max(own, std::min(s_airSpeed, 380.0f * sm));
					if (sprint) own = g_gameSprintSpeed.load() > 440.0f * sm ? g_gameSprintSpeed.load() : 500.0f * sm;
					const float t = std::clamp(std::chrono::duration<float>(bowNow - s_landedAt).count() / 0.3f, 0.0f, 1.0f);
					baseSpeed = own < s_airSpeed ? std::lerp(s_airSpeed, own, t * t * (3.0f - 2.0f * t)) : s_airSpeed;
					const float len = std::max(1e-4f, std::hypot(wx, wy)), vx = g_airVelX.load(), vy = g_airVelY.load();
					if ((!ahead && !turnsFree) || wx * vx + wy * vy < 0.5f * len * std::hypot(vx, vy)) {
						wx = wy = 0.0f;
					} else if (sprint) {
						wx /= len;
						wy /= len;
					}
				}

				if (runOut || runFloor) baseSpeed = g_runOut.speed.load();
				const bool releaseMove = (g_releaseRun.load() && blockSprint) || (g_releaseMove.load() && blockFloor) || runOut || runFloor;
				g_releaseMove.store(releaseMove);
				if (releaseMove && hasInput && !Offsets::InMidair(pc) && TDMBuiltin::TurnsToInput()) {
					const float len = std::hypot(wx, wy), face = pc->GetAngleZ();
					wx = std::sin(face) * len;
					wy = std::cos(face) * len;
				}
				g_holdGait = gait;
				g_holdMoveSpeed = baseSpeed;
				const float scale = baseSpeed * RE::bhkWorld::GetWorldScale();

				move.controller = pc->GetCharController();
				move.active = (move.controller != nullptr) && (!(sneakAttack || sneakCarry) || hasInput);
				move.hasInput = hasInput;
				move.blendFloor = (sneakCarry && !holding && !airborneAttack && !airWithAttackHeld) || bowFloor || blockFloor || runFloor || landRun ||
					(midair && bowOut);
				move.along = releaseMove && (blockFloor || runFloor) ? std::clamp(std::chrono::duration<float>((runFloor ? s_runFloorUntil : s_blockFloorUntil) - now).count() / 0.15f, 0.0f, 1.0f) : 0.0f;
				move.x = hasInput ? wx * scale : 0.0f;
				move.y = hasInput ? wy * scale : 0.0f;
				if (dualMove) {
					const float ws = RE::bhkWorld::GetWorldScale();
					move.active = move.controller != nullptr;
					move.hasInput = true;
					move.blendFloor = false;
					move.along = 0.0f;
					move.x = g_dualMove.x * ws;
					move.y = g_dualMove.y * ws;
				}
			} else {
				g_releaseMove.store(false);
			}
			g_sneakAtkLegsMode.store(sneakLegsMode, std::memory_order_relaxed);

			if (!canMove || (!holding && !bowSprint && !blockSprint)) g_holdGait = 0;

			{
				static int s_owner = 0;
				static float s_speed = 0.0f;
				const bool free = pc && !Offsets::InMidair(pc) && !Dodge::IsDodging(pc) && !pc->IsOnMount();
				const int owner = !canMove || !free ? 0 : (holding && !sneakHolding) ? 1 : blockSprint ? 2 : runOut ? 3 : dualMove ? 4 : 0;
				const float speed = owner != 0 && move.hasInput ? g_holdMoveSpeed.load() : 0.0f;
				if (free) {
					if (owner == 2 && s_owner != 2) StartMoveBlend(0.35f, "block sprint starts");
					else if (owner == 1 && s_owner != 1) StartMoveBlend(0.20f, "attack held");
					else if (owner == 1 && std::abs(speed - s_speed) > 60.0f) StartMoveBlend(0.25f, "held attack changes speed");
					else if (owner == 0 && s_owner == 1 && !sneakAttack && !sneakHolding) StartMoveBlend(0.40f, "held attack released");
					else if (owner == 0 && s_owner == 2) StartMoveBlend(0.35f, "block sprint ends");
					else if (owner == 3 && s_owner != 3) StartMoveBlend(0.35f, "run after a power attack");
					else if (owner == 0 && s_owner == 3) StartMoveBlend(0.25f, "the game's run after a power attack");
					else if (owner == 4 && s_owner != 4) StartMoveBlend(0.10f, "dual attack on the move");
					else if (owner == 0 && s_owner == 4) StartMoveBlend(0.25f, "the game's own after a dual attack");
				}
				s_owner = owner;
				s_speed = speed;
			}
			std::unique_lock lock(g_moveMutex);
			g_heldMove = move;
		}

		thread_local bool g_emittingStep{ false };
		std::atomic<std::int64_t> g_lastRealStep{ 0 };
		std::atomic_int g_stepLogs{ 0 };

		void EmitPlayerGraphEvent(RE::PlayerCharacter* pc, const char* tag)
		{
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
			if (!pc || !pc->GetAnimationGraphManager(manager) || !manager || manager->graphs.empty()) return;
			const auto index = manager->GetRuntimeData().activeGraph;
			auto& graph = manager->graphs[index < manager->graphs.size() ? index : 0];
			if (!graph) return;
			RE::BSAnimationGraphEvent ev{ RE::BSFixedString(tag), pc, RE::BSFixedString() };
			g_emittingStep = true;
			static_cast<RE::BSTEventSource<RE::BSAnimationGraphEvent>*>(graph.get())->SendEvent(&ev);
			g_emittingStep = false;
		}

		void SendFootstep(RE::PlayerCharacter* pc, const char* tag)
		{
			auto* manager = RE::BGSFootstepManager::GetSingleton();
			if (!manager || !pc) return;
			RE::BGSFootstepEvent ev{};
			ev.actor = pc->GetHandle();
			ev.tag = tag;
			manager->SendEvent(&ev);
		}

		std::atomic_bool g_holdStepsOwned{ false };

		bool PlayHoldFootstep(RE::PlayerCharacter* pc, bool left, int gait, std::uint32_t& outMaterial, std::uint32_t& outSound)
		{
			outMaterial = outSound = 0;
			auto* ctrl = pc ? pc->GetCharController() : nullptr;
			const auto& biped = pc ? pc->GetBiped(false) : RE::BSTSmartPointer<RE::BipedAnim>{};
			auto* impactMgr = RE::BGSImpactManager::GetSingleton();
			if (!ctrl || !biped || !impactMgr) return false;
			RE::NiPoint3 pos = pc->GetPosition();
			auto* cell = pc->GetParentCell();
			auto mat = ctrl->surfaceMaterial;
			if (cell && pc->GetSubmergedLevel(pos.z, cell) > 0.0f) {
				mat = RE::MATERIAL_ID::kWater;
			} else if (mat == RE::MATERIAL_ID::kNone) {
				if (!cell || cell->IsInteriorCell()) return false;
				auto* tes = RE::TES::GetSingleton();
				if (!tes) return false;
				mat = tes->GetLandMaterialType(pos);
			}
			auto* mt = RE::BGSMaterialType::GetMaterialType(mat);
			if (!mt) return false;
			outMaterial = mt->GetFormID();

			std::vector<RE::BGSFootstepSet*> sets;
			for (auto& o : biped->objects) {
				if (o.addon && o.addon->footstepSet && std::ranges::find(sets, o.addon->footstepSet) == sets.end()) sets.push_back(o.addon->footstepSet);
			}
			if (sets.empty()) {
				if (auto* dom = RE::BGSDefaultObjectManager::GetSingleton()) {
#pragma push_macro("GetObject")
#undef GetObject
					auto* def = dom->GetObject<RE::BGSFootstepSet>(RE::DEFAULT_OBJECT::kFootstepSet);
#pragma pop_macro("GetObject")
					if (def) sets.push_back(def);
				}
			}
			const RE::BSFixedString sprintTag(left ? "FootSprintLeft" : "FootSprintRight");
			const RE::BSFixedString footTag(left ? "FootLeft" : "FootRight");
			bool played = false;
			for (auto* set : sets) {
				RE::BGSFootstep* step = nullptr;
				auto find = [&](std::uint32_t type, const RE::BSFixedString& tag) {
					for (auto* f : set->entries[type]) {
						if (f && f->impactSet && f->tag == tag) return f;
					}
					return static_cast<RE::BGSFootstep*>(nullptr);
				};
				if (gait == 0) step = find(0, footTag);
				if (gait == 2) step = find(2, sprintTag);
				if (!step && gait == 2) step = find(2, footTag);
				if (!step) step = find(1, footTag);
				if (!step) continue;
				auto it = step->impactSet->impactMap.find(mt);
				if (it == step->impactSet->impactMap.end() || !it->second) continue;
				auto* data = it->second;
				const bool p2 = data->sound2 != nullptr;
				RE::BGSImpactManager::ImpactSoundData sd{ data, &pos, p2 ? pc->Get3D2() : nullptr, nullptr, nullptr, !p2, p2, false, nullptr };
				if (impactMgr->PlayImpactDataSounds(sd)) {
					played = true;
					if (!outSound) outSound = p2 ? data->sound2->GetFormID() : (data->sound1 ? data->sound1->GetFormID() : 0);
				}
			}
			return played;
		}

		using FootstepSinkFn = RE::BSEventNotifyControl (*)(RE::BSTEventSink<RE::BGSFootstepEvent>*, const RE::BGSFootstepEvent*, RE::BSTEventSource<RE::BGSFootstepEvent>*);
		FootstepSinkFn g_origFootstepSink{ nullptr };

		RE::BSEventNotifyControl HookedFootstepSink(RE::BSTEventSink<RE::BGSFootstepEvent>* sink, const RE::BGSFootstepEvent* ev, RE::BSTEventSource<RE::BGSFootstepEvent>* source)
		{
			if (ev && g_holdStepsOwned.load(std::memory_order_relaxed)) {
				auto* pc = RE::PlayerCharacter::GetSingleton();
				if (pc && ev->actor.native_handle() == pc->GetHandle().native_handle()) {
					const std::string_view tag = ev->tag.c_str() ? ev->tag.c_str() : "";
					if (tag == "FootLeft" || tag == "FootRight" || tag == "FootSprintLeft" || tag == "FootSprintRight") {
						return RE::BSEventNotifyControl::kContinue;
					}
				}
			}
			return g_origFootstepSink(sink, ev, source);
		}

		void UpdateHoldFootsteps(RE::PlayerCharacter* pc, bool holding, float dt)
		{
			static float s_clock = 0.0f, s_lastPhase = -1.0f;
			{
				static float s_runPhase = -1.0f;
				float phase = 0.0f, down[2]{};
				const bool dual = g_dualMove.move.load(), afterSwing = g_runOut.move.load();
				bool stride = PoseEngine::GetRunCoverStride(phase, down[0], down[1]);
				if (auto* cam = RE::PlayerCamera::GetSingleton(); dual && !stride && cam && cam->IsInFirstPerson()) {
					static float s_own = 0.0f;
					const bool runs = g_dualMove.gait.load() == 1;
					s_own = std::fmod(s_own + dt * std::sqrt(std::clamp(g_dualMove.speed.load() / (runs ? 303.0f : 54.0f), 0.0f, 3.0f)) / (runs ? 0.633f : 1.567f), 1.0f);
					phase = s_own;
					down[1] = 0.53f;
					stride = true;
				}
				if (pc && !holding && (((afterSwing || dual) && stride) || (g_bashOut.move.load() && PoseEngine::GetBashStride(phase, down[0], down[1])))) {
					g_holdStepsOwned.store(g_origFootstepSink != nullptr, std::memory_order_relaxed);
					const float went = std::fmod(phase - s_runPhase + 1.0f, 1.0f);
					for (int foot = 0; foot < 2 && s_runPhase >= 0.0f && went < 0.5f; ++foot) {
						const float to = std::fmod(down[foot] - s_runPhase + 1.0f, 1.0f);
						if (to <= 0.0f || to > went) continue;
						std::uint32_t matId = 0, soundId = 0;
						if (!PlayHoldFootstep(pc, foot == 0, dual ? g_dualMove.gait.load() : afterSwing ? g_runOut.gait.load() : g_bashOut.gait.load(), matId, soundId)) SendFootstep(pc, foot == 0 ? "FootLeft" : "FootRight");
					}
					s_runPhase = phase;
					s_lastPhase = -1.0f;
					return;
				}
				s_runPhase = -1.0f;
			}
			const int gait = g_holdGait.load();
			if (!pc || !holding || gait < 1 || Offsets::InMidair(pc) || (pc->AsActorState() && pc->AsActorState()->IsSwimming())) {
				s_lastPhase = -1.0f;
				g_holdStepsOwned.store(false, std::memory_order_relaxed);
				return;
			}
			g_holdStepsOwned.store(g_origFootstepSink != nullptr, std::memory_order_relaxed);
			float phase = 0.0f;
			const float speedRate = std::clamp(g_holdMoveSpeed.load() / (gait == 2 ? 500.0f : 370.0f), 0.6f, 1.3f);
			if (!(gait == 2 && PoseEngine::GetHoldSprintPhase(phase))) {
				const float cycle = gait == 2 ? 0.6f : 0.633f;
				s_clock = std::fmod(s_clock + dt * speedRate / cycle, 1.0f);
				phase = s_clock;
			}
			const float left = gait == 2 ? 0.0556f : 0.0526f;
			const float right = gait == 2 ? 0.611f : 0.579f;
			auto crossed = [&](float x) {
				return phase >= s_lastPhase ? (x > s_lastPhase && x <= phase) : (x > s_lastPhase || x <= phase);
			};
			if (s_lastPhase >= 0.0f) {
				const auto now = std::chrono::steady_clock::now();
				const auto lastReal = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_lastRealStep.load()));
				const bool realRecently = now - lastReal < std::chrono::milliseconds(150);
				for (int foot = 0; foot < 2; ++foot) {
					if (!crossed(foot == 0 ? left : right)) continue;
					(void)realRecently;
					std::uint32_t matId = 0, soundId = 0;
					const bool played = PlayHoldFootstep(pc, foot == 0, gait, matId, soundId);
					if (!played) {
						SendFootstep(pc, foot == 0 ? "FootLeft" : "FootRight");
					}
					if (GetConfig().logDiagnostics && g_stepLogs.fetch_add(1) < 12) {
						logger::info("Hold footsteps: {} step (gait {}, {}), material {:08X}, sound {:08X}{}", foot == 0 ? "left" : "right",
							gait, gait == 2 ? "sprint" : "run", matId, soundId, played ? "" : " - none played, sent the game's event");
					}
				}
			}
			s_lastPhase = phase;
		}

		bool g_releaseRequested{};
		void RequestHoldRelease();

		enum class Made : std::uint8_t { kNo, kKey, kTap };
		Made g_made{ Made::kNo };
		bool g_keyBoth{ false };
		bool g_pairTheirs{ false };
		int g_pressOwner{ -1 };

		std::atomic<std::uint32_t> g_lastGlide{};
		bool GlideOwnsHands()
		{
			return GetConfig().enabled && (PlainJumps::Paragliding() || PlainJumps::GlideSerial() != g_lastGlide.load());
		}

		int PhysSource(RE::INPUT_DEVICE d);
		std::array<std::array<bool, 2>, 3> g_waitForPress{};
		bool IgnoreGlidePress(const RE::ButtonEvent& ev, bool left)
		{
			if (GlideOwnsHands()) return true;
			const auto dev = PhysSource(ev.GetDevice());
			if (dev < 0 || g_made != Made::kNo || !GetConfig().enabled) return false;
			auto& wait = g_waitForPress[dev][left];
			if (ev.IsDown()) wait = false;
			return wait;
		}

		bool EndsHold(unsigned a_left)
		{
			return !(a_left & 0x30) && !(g_pressOwner >= 0 && (a_left & (g_pressOwner == 1 ? 2u : 1u)));
		}
		float g_smoothedMove{ 0.0f };
		float g_lastSentMove{ -1.0f };
		std::chrono::steady_clock::time_point g_lastHitFrameTime{};

		class HoldInput final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* head, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				auto* events = RE::UserEvents::GetSingleton();
				auto* cm = RE::ControlMap::GetSingleton();

				if (GetConfig().logDiagnostics) {
					static int s_padLogged = 0;
					for (auto* e = head ? *head : nullptr; e && s_padLogged < 30; e = e->next) {
						if (e->GetDevice() != RE::INPUT_DEVICE::kGamepad) continue;
						++s_padLogged;
						const auto* b = e->AsButtonEvent();
						logger::info("Controller: event type {} code {:#x} user event '{}' value {:.2f}", static_cast<int>(e->GetEventType()),
							e->AsIDEvent() ? e->AsIDEvent()->GetIDCode() : 0u, e->QUserEvent().c_str() ? e->QUserEvent().c_str() : "",
							b ? b->Value() : 0.0f);
					}
				}
				for (auto* ev = head ? *head : nullptr; ev && events; ev = ev->next) {
					if (ev->GetEventType() == RE::INPUT_EVENT_TYPE::kThumbstick) {
						const auto* stick = static_cast<RE::ThumbstickEvent*>(ev);
						if (stick->IsLeft()) {
							g_stick = { stick->xValue, stick->yValue };
							const float magnitude = std::hypot(stick->xValue, stick->yValue);
							g_stickMoving = magnitude > (g_stickMoving ? 0.16f : 0.24f);
						}
						continue;
					}
					auto* button = ev->AsButtonEvent();
					if (!button) continue;
					const auto dev = button->GetDevice();
					const auto code = button->GetIDCode();
					if (dev == RE::INPUT_DEVICE::kKeyboard) {
						const unsigned arrow = code == 0xC8 ? 1u : code == 0xD0 ? 2u :
							code == 0xCB ? 4u : code == 0xCD ? 8u : 0u;
						if (button->IsPressed()) g_arrowButtons |= arrow;
						else g_arrowButtons &= ~arrow;
					}
					const auto& action = button->QUserEvent();
					auto matches = [&](const RE::BSFixedString& ue) -> bool {
						if (action == ue) return true;
						if (!cm) return false;
						if (dev == RE::INPUT_DEVICE::kKeyboard || dev == RE::INPUT_DEVICE::kMouse || dev == RE::INPUT_DEVICE::kGamepad) {
							const auto mapped = cm->GetMappedKey(ue, dev);
							return mapped != 0xFFu && mapped == code;
						}
						return false;
					};
					const unsigned move = matches(events->forward) ? 1u : matches(events->back) ? 2u :
						matches(events->strafeLeft) ? 4u : matches(events->strafeRight) ? 8u : 0u;
					if (move) {
						if (button->IsPressed()) g_moveButtons |= move;
						else g_moveButtons &= ~move;
					}
					const unsigned mask = matches(events->rightAttack) ? 1u : (matches(events->leftAttack) ? 2u : 0u);
					if (!mask || IgnoreGlidePress(*button, mask == 2)) continue;
					if (button->IsPressed()) {
						g_attackButtons |= mask;
						g_attackBehind[mask - 1] = { dev, code, button->HeldDuration(), 0, std::chrono::steady_clock::now() };
					}
					else if (Keys::LetGo(*button)) {
						g_attackButtons &= ~mask;
						if (EndsHold(g_attackButtons)) RequestHoldRelease();
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		bool IsHandWeaponOrH2H(RE::TESForm* item, bool& isMeleeWeapon, bool& isSpell)
		{
			isMeleeWeapon = false;
			isSpell = false;
			if (!item) return true;
			if (auto* weap = item->As<RE::TESObjectWEAP>()) {
				isMeleeWeapon = weap->IsOneHandedSword() || weap->IsOneHandedDagger() ||
					weap->IsOneHandedAxe() || weap->IsOneHandedMace();
				return isMeleeWeapon;
			}
			if (item->Is(RE::FormType::Spell)) {
				isSpell = true;
			}
			return false;
		}

		bool CanDualOrH2HBlockNow(RE::PlayerCharacter* pc, std::int32_t dwMode, std::int32_t h2hMode)
		{
			if (!pc || pc->IsOnMount() || !pc->AsActorState() || !pc->AsActorState()->IsWeaponDrawn()) return false;

			if (Grip::IsTwoHandStaff()) return pc->AsActorState()->GetWeaponState() == RE::WEAPON_STATE::kDrawn && !pc->AsActorState()->IsSwimming();
			bool rMe = false, rSp = false, lMe = false, lSp = false;
			auto* rObj = pc->GetEquippedObject(false);
			auto* lObj = pc->GetEquippedObject(true);
			const bool rUnarmed = (rObj == nullptr);
			const bool lUnarmed = (lObj == nullptr);
			IsHandWeaponOrH2H(rObj, rMe, rSp);
			IsHandWeaponOrH2H(lObj, lMe, lSp);

			std::int32_t mode = 0;
			if (rUnarmed && lUnarmed) {
				mode = h2hMode;
			} else if (rMe && lMe) {
				mode = dwMode;
			} else {
				return false;
			}

			if (mode == 0) return false;
			if (mode == 2) {
				return pc->AsActorState()->actorState1.movingBack != 0;
			}
			return true;
		}

		bool g_parryPending{ false };
		float g_parryAge{ 0.0f };

		struct BashPress
		{
			bool ranged{ false };
			bool during{ false };
			bool swing{ false };
			bool struck{ false }, over{ false };
			float upFor{ 0.0f }, wait{ 0.0f };
			int tries{ 0 };
			bool clean{ false };
			bool begun{ false };
			float since{ 0.0f };
			std::uint32_t strikes{ 0 };
			const char* why{ "the game did not start it" };
		};
		BashPress g_bashPress;
		std::chrono::steady_clock::time_point g_bashSeenAt{};

		std::array<bool, 2> g_mouseSwapLatch{};
		bool g_tapRight{ true };
		bool g_holdRight{ true };
		bool g_pressIsPower{ false };
		bool g_lmbHoldBlock{ false };

		bool g_atkPending{ false };
		bool g_atkPower{ false };
		bool g_blkPending{ false };

		void SetVPCGlobal(RE::FormID id, float value)
		{
			if (auto* dh = RE::TESDataHandler::GetSingleton()) {
				if (auto* glob = dh->LookupForm<RE::TESGlobal>(id, Forms::kPluginName)) glob->value = value;
			}
		}

		bool CanDualWieldWeaponsNow(RE::PlayerCharacter* pc)
		{
			if (!GetConfig().dualWieldControls) return false;
			if (!pc || pc->IsOnMount() || !pc->AsActorState() || !pc->AsActorState()->IsWeaponDrawn()) return false;
			bool rMe = false, lMe = false, rSp = false, lSp = false;
			IsHandWeaponOrH2H(pc->GetEquippedObject(false), rMe, rSp);
			IsHandWeaponOrH2H(pc->GetEquippedObject(true), lMe, lSp);
			return rMe && lMe;
		}

		bool FistBlockLingers(RE::PlayerCharacter* pc)
		{
			return pc && !g_dualBlockingActive && !pc->GetEquippedObject(false) && !pc->GetEquippedObject(true) &&
			       std::chrono::steady_clock::now() - g_dualBlockStopT < std::chrono::milliseconds(350);
		}

		bool HeavyJumpWeapon(RE::PlayerCharacter* pc)
		{
			const auto* item = pc ? pc->GetEquippedObject(false) : nullptr;
			const auto* weapon = item ? item->As<RE::TESObjectWEAP>() : nullptr;
			return weapon && weapon->IsTwoHandedAxe() && !Grip::IsStaffMelee() &&
				GetConfig().jumpAttacks && HoldGate::Enabled() && !AttackCompat::NoHoldStates() &&
				!AttackCompat::NoAirAttack() && !AttackCompat::AirAttackAside() && !AttackCompat::OtherAttacks();
		}

		bool TwoOneHanded(RE::PlayerCharacter* pc)
		{
			bool rMe = false, rSp = false, lMe = false, lSp = false;
			IsHandWeaponOrH2H(pc->GetEquippedObject(false), rMe, rSp);
			IsHandWeaponOrH2H(pc->GetEquippedObject(true), lMe, lSp);
			return rMe && lMe;
		}

		bool SwimmingMelee(RE::PlayerCharacter* pc, bool dualOnly = false)
		{
			auto* st = pc ? pc->AsActorState() : nullptr;
			if (!st || !st->IsSwimming() || !GetConfig().enabled || !GetConfig().underwaterCombat ||
				pc->IsOnMount() || pc->IsDead() || AttackCompat::OtherAttacks()) return false;
			if (GetExternalMods().hasSvimex && !Water::GraphSwimStopped()) return false;
			if (TwoOneHanded(pc)) return true;
			if (dualOnly || Grip::IsStaffMelee()) return false;
			auto* right = pc->GetEquippedObject(false);
			const auto* weapon = right ? right->As<RE::TESObjectWEAP>() : nullptr;
			return weapon && (weapon->IsOneHandedSword() || weapon->IsOneHandedAxe() || weapon->IsOneHandedMace() ||
				weapon->IsOneHandedDagger() || weapon->IsTwoHandedSword() || weapon->IsTwoHandedAxe());
		}

		bool VpcDecidesHold(RE::PlayerCharacter* pc, bool leftButton)
		{
			const auto& cfg = GetConfig();
			auto* st = pc ? pc->AsActorState() : nullptr;

			const bool staff = !leftButton && Grip::IsTwoHandStaff() && !AttackCompat::OtherAttacks();
			if ((!staff && (!cfg.holdAttack || AttackCompat::HoldAside())) || !st || (!st->IsWeaponDrawn() && !Grip::DrawingMelee(st->GetWeaponState())) || (st->IsSwimming() && !SwimmingMelee(pc)) || pc->IsOnMount() ||
				(Offsets::InMidair(pc) && (leftButton || !HeavyJumpWeapon(pc))) || (pc->IsBlocking() && !FistBlockLingers(pc)) || g_dualBlockingActive) return false;

			if (auto* obj = pc->GetEquippedObject(false)) {
				if (auto* weap = obj->As<RE::TESObjectWEAP>(); weap && (weap->IsTwoHandedSword() || weap->IsTwoHandedAxe())) return !leftButton;
			}
			bool rMe = false, rSp = false, lMe = false, lSp = false;
			const bool rOk = IsHandWeaponOrH2H(pc->GetEquippedObject(false), rMe, rSp);
			IsHandWeaponOrH2H(pc->GetEquippedObject(true), lMe, lSp);
			if (rMe && lMe) return false;
			return leftButton ? (lMe && !rMe) : rOk;
		}

		bool LeftWeaponOnly(RE::PlayerCharacter* pc)
		{
			if (!GetConfig().leftWeaponOnAttack) return false;
			auto* st = pc ? pc->AsActorState() : nullptr;
			if (!st || (!st->IsWeaponDrawn() && !Grip::DrawingMelee(st->GetWeaponState())) || pc->IsOnMount() || pc->GetEquippedObject(false) != nullptr) return false;
			bool lMe = false, lSp = false;
			IsHandWeaponOrH2H(pc->GetEquippedObject(true), lMe, lSp);
			return lMe;
		}

		bool ChordPowerAllowed(RE::PlayerCharacter* pc)
		{
			auto* st = pc ? pc->AsActorState() : nullptr;
			if (!st || (st->GetWeaponState() != RE::WEAPON_STATE::kDrawn && !Grip::DrawingMelee(st->GetWeaponState())) || (st->IsSwimming() && !SwimmingMelee(pc, true)) || pc->IsOnMount() || Offsets::InMidair(pc)) {
				return false;
			}
			auto melee = [](RE::TESForm* f) {
				auto* w = f ? f->As<RE::TESObjectWEAP>() : nullptr;
				return w && (w->IsOneHandedSword() || w->IsOneHandedDagger() || w->IsOneHandedAxe() || w->IsOneHandedMace() ||
								w->IsTwoHandedSword() || w->IsTwoHandedAxe() || w->IsHandToHandMelee());
			};
			auto* r = pc->GetEquippedObject(false);
			auto* l = pc->GetEquippedObject(true);
			const bool rOk = !r || melee(r);
			const bool lOk = !l || melee(l) || l->Is(RE::FormType::Armor);
			return rOk && lOk;
		}

		float DWEnableConfigured() { return GetConfig().dualWieldBlockMode == 0 ? 0.0f : 1.0f; }

		float H2HEnableConfigured() { return GetConfig().unarmedBlockMode == 0 ? 0.0f : 1.0f; }

		constexpr RE::FormID kIdleH2HRightPower = 0x0E3F3D;
		constexpr RE::FormID kIdleH2HLeftPower = 0x0E3F3B;

		constexpr RE::FormID kIdleLHPowerInPlace = 0x02E900;
		constexpr RE::FormID kIdleLHPowerForward = 0x02E902;
		constexpr RE::FormID kIdleLHPowerRight = 0x0E3F38;
		constexpr RE::FormID kIdleLHPowerLeft = 0x0E3F39;
		constexpr RE::FormID kIdleLHPowerBack = 0x0E3F3A;

		bool PlayIdleForm(RE::PlayerCharacter* pc, RE::FormID id)
		{
			auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(id);
			auto* proc = pc ? pc->GetActorRuntimeData().currentProcess : nullptr;
			return idle && proc && proc->PlayIdle(pc, idle, nullptr);
		}

		bool TryMeleeAction(RE::PlayerCharacter* pc, RE::DEFAULT_OBJECT action)
		{
			const bool left = action == RE::DEFAULT_OBJECT::kActionLeftAttack;
			const bool dual = action == RE::DEFAULT_OBJECT::kActionDualAttack;
			if ((!dual && !left && action != RE::DEFAULT_OBJECT::kActionRightAttack) || !Grip::IsStaffMelee() || AttackCompat::OtherAttacks()) {
				return RE::SourceActionMap::DoAction(pc, action);
			}
			if ((dual || left) && Grip::IsTwoHandStaff()) return false;

			auto* held = pc->GetEquippedObject(left);
			if (!dual && Grip::Original(held) == held && RE::SourceActionMap::DoAction(pc, action)) return true;
			const auto* st = pc->AsActorState();
			if (!st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn ||
				st->IsStaggered() || st->IsSwimming() || st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal ||
				pc->IsDead() || pc->IsInKillMove() || pc->IsOnMount() || pc->IsBlocking() || Dodge::IsDodging(pc)) return false;

			const auto state = st->GetAttackState();
			if (state != RE::ATTACK_STATE_ENUM::kNone && state != RE::ATTACK_STATE_ENUM::kNextAttack) return false;
			const bool idle = PlayIdleForm(pc, dual ? 0x000BCF31 : left ? 0x000BACC3 : 0x00013215);
			const bool sent = idle || pc->NotifyAnimationGraph(dual ? "attackStartDualWield" : left ? "attackStartLeftHand" : "attackStart");
			if (GetConfig().logDiagnostics && sent) logger::info("Grip: staff tap {}, {}, state {}", dual ? "both" : left ? "left" : "right", idle ? "melee idle" : "graph", static_cast<int>(state));
			return sent;
		}

		int g_lhHoldStage{ 0 };
		std::chrono::steady_clock::time_point g_lhHoldT0{};
		std::atomic_bool g_fistHoldLeft{ false };
		bool g_fistDirect{ false };

		constexpr auto kLeftFistStep2Delay = std::chrono::milliseconds(170);
		constexpr auto kRightFistStep2Delay = std::chrono::milliseconds(30);
		bool g_rUseLeft{ false };
		std::uint8_t g_chordButtons{ 0 };
		std::uint8_t g_chordHeldOnly{ 0 };
		std::chrono::steady_clock::time_point g_rawAtkDownT{};
		std::chrono::steady_clock::time_point g_rawBlkDownT{};
		bool g_rawAtkHeld{ false };
		bool g_rawBlkHeld{ false };
		std::chrono::steady_clock::time_point g_rawBlkSeenT{};
		std::atomic<std::int64_t> g_graphReadyAt{ 0 };
		float g_chordRetry{ 0.0f };
		RE::DEFAULT_OBJECT g_chordAction{ RE::DEFAULT_OBJECT::kActionRightPowerAttack };

		using SwingID = std::uint64_t;
		SwingID NewSwing()
		{
			static SwingID next{};
			return ++next;
		}

		struct DualChord
		{
			SwingID id{};
			std::array<RE::FormID, 2> hands{};
			enum class Stage : std::uint8_t { kNone, kWait, kPower, kSent };
			using Clock = std::chrono::steady_clock;

			Stage stage{ Stage::kNone };
			Clock::time_point at{};
			Clock::time_point seen[2]{};
			bool lifted{ false };
		};
		DualChord g_dualChord;

		struct SpellGuard
		{
			using Clock = std::chrono::steady_clock;

			bool wait{ false };
			bool late{ false };
			bool up{ false };
			bool left{ false };
			bool keep[2]{};
			bool native[2]{};
			Clock::time_point at{};
			Clock::time_point seen[2]{};
			float unseen{ 0.0f };
			float magicka{ -1.0f };
			float retry{ 0.0f };
			int tries{ 0 };
			bool checked{ false };
			bool key{ false };
		};
		SpellGuard g_spellGuard;
		std::atomic_bool g_leftSpellGuard{ false };
		bool g_fistPair{ false };

		constexpr float kChordBuffer = 0.05f;
		bool g_blkDeferred{ false };
		bool g_atkNative{ false };
		bool g_blkNative{ false };
		struct GuardKey
		{
			enum class Way : std::uint8_t { kNone, kButton, kGuard, kSpell };
			Way way{ Way::kNone };
			bool down{ false };
			bool spent{ false };
			bool beast{ false };
			bool early{ false };
			bool refused{ false };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			std::chrono::steady_clock::time_point at{};
		};
		GuardKey g_guardKey;

		struct GripDelay
		{
			using Clock = std::chrono::steady_clock;
			Clock::time_point last{};
			Clock::duration used{};

			Clock::duration Count(Clock::time_point now)
			{
				const auto prev = std::exchange(last, now);
				if (prev != Clock::time_point{} && Grip::BeforeNextAttack()) {
					constexpr Clock::duration limit = std::chrono::milliseconds(600);
					used = std::min(limit, used + (now - prev));
				}
				return used;
			}
		};
		struct StrikeKey
		{
			GripDelay grip{};
			bool on{ false };
			bool mute{ false };
			bool sent{ false }, left{ false };
			bool up{ false };
			float lead{ 0.0f };
			float least{ 0.0f };
			bool given{ false };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			std::chrono::steady_clock::time_point at{}, upAt{};
		};
		StrikeKey g_strikeKey[2];
		struct RealButton
		{
			bool down{ false };
			bool kept{ false };
			bool spent{ false };
			bool late{ false };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			std::chrono::steady_clock::time_point seen{};
		};
		RealButton g_real[2];
		bool RealDown(int a_side) { return g_real[a_side].down && std::chrono::steady_clock::now() - g_real[a_side].seen < std::chrono::milliseconds(150); }
		bool g_offHand{ false };
		bool g_offBash{ false };
		bool g_offHeld{ false };
		std::chrono::steady_clock::time_point g_offDownT{};
		bool g_lmbDown{ false };
		std::chrono::steady_clock::time_point g_lmbDownT{};
		std::chrono::steady_clock::time_point g_lmbSeenT{};
		std::chrono::steady_clock::time_point g_blkDownT0{};
		bool g_rDecide{ false };
		bool g_lDecide{ false };
		bool g_latkPending{ false };
		bool g_latkPower{ false };
		bool g_powerRejectLogged{ false };
		float g_tapRetry{ 0.0f };
		bool g_tapStaff{ false };

		struct SwingEvents
		{
			struct Event
			{
				SwingID id{}, count{};
				bool left{}, bash{};
			};
			struct Action
			{
				SwingID id{};
				bool power{}, dual{}, next{}, swung{}, hit{}, raised{};
				RE::FormID takeoff{};
			};
			std::mutex mutex;
			Action active{};
			Event last{};
			SwingID armed{};

			void Arm(SwingID id, bool power, bool dual, bool next, RE::FormID takeoff = 0)
			{
				std::lock_guard lock(mutex);
				if (id != active.id) active = { id, power, dual, next };
				if (!active.raised) active.takeoff = takeoff;
				armed = id;
			}
			void Reset()
			{
				std::lock_guard lock(mutex);
				active = {};
				armed = 0;
			}
			Event Last()
			{
				std::lock_guard lock(mutex);
				return last;
			}
			Action Current()
			{
				std::lock_guard lock(mutex);
				return active;
			}
			bool Progress(SwingID id, bool entered)
			{
				std::lock_guard lock(mutex);
				if (!id || active.id != id) return false;
				if (entered) active.next = false;
				return active.swung;
			}
			bool Raise(RE::FormID* takeoff = nullptr)
			{
				std::lock_guard lock(mutex);
				if (takeoff) *takeoff = active.takeoff;
				return !active.power || !std::exchange(active.raised, true);
			}

			void Swing(bool left, bool bash, bool next)
			{
				std::lock_guard lock(mutex);
				if (active.id && !bash && !active.dual) {
					if (active.swung || (active.next && next)) return;
					active.next = false;
					active.swung = true;
				}
				last = { bash ? 0 : active.id, last.count + 1, left, bash };
			}
			bool Hit(bool next, std::chrono::steady_clock::time_point now)
			{
				std::lock_guard lock(mutex);
				if (active.id && !active.dual) {
					if (active.hit || (active.next && next)) return false;
					active.next = false;
					active.hit = true;
				} else if (now - g_lastHitFrameTime < std::chrono::milliseconds(125)) return false;
				g_lastHitFrameTime = now;
				return true;
			}
		};
		SwingEvents g_swings;

		struct LightCombo
		{
			using State = RE::ATTACK_STATE_ENUM;
			SwingID id{};
			bool singleLight{}, linked{};
			float blend{};
			std::chrono::steady_clock::time_point acceptedAt{};
			bool sent{ false };
			float idle{ 0.0f };

			void Accepted(SwingID swing = 0)
			{
				id = swing;
				singleLight = linked = false;
				blend = 0.0f;
				sent = true;
				idle = 0.0f;
			}

			void Observe(State state, float dt)
			{
				if (!sent) return;

				const bool entered = state == State::kDraw || state == State::kSwing || state == State::kHit;
				if (entered || state == State::kNextAttack) {
					const bool swung = g_swings.Progress(id, entered);
					if (entered || swung) sent = false;
				}
				if (state != State::kNone) idle = 0.0f;
				else if ((idle += dt) >= 0.25f) sent = false;
			}

			bool Ready(State state, bool attacking) const
			{
				return !sent && (state == State::kNextAttack || (state == State::kNone && !attacking));
			}
		};
		LightCombo g_lightCombo;
		bool g_lightRetry{ false };
		bool g_repeatTap{ false };
		std::array<RE::FormID, 2> g_lightHands{};

		std::array<RE::FormID, 2> TapHands(RE::PlayerCharacter* pc)
		{
			const auto* right = pc->GetEquippedObject(false);
			const auto* left = pc->GetEquippedObject(true);
			return { right ? right->GetFormID() : 0, left ? left->GetFormID() : 0 };
		}

		bool SingleMeleeTap(RE::PlayerCharacter* pc)
		{
			auto* st = pc->AsActorState();
			if (!st || st->IsSwimming() || st->IsSprinting() || pc->IsOnMount() || Offsets::InMidair(pc) ||
				Grip::IsStaffMelee() || AttackCompat::OtherAttacks() || CanDualWieldWeaponsNow(pc)) return false;
			auto* right = pc->GetEquippedObject(false);
			auto* w = right ? right->As<RE::TESObjectWEAP>() : nullptr;
			return w && (w->IsOneHandedSword() || w->IsOneHandedAxe() || w->IsOneHandedMace() ||
				w->IsOneHandedDagger() || w->IsTwoHandedSword() || w->IsTwoHandedAxe());
		}

		bool LightWindow(RE::PlayerCharacter* pc)
		{
			const auto* st = pc->AsActorState();
			if (!st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn || pc->IsBlocking() || pc->IsDead() || pc->IsInKillMove()) return false;
			const auto state = st->GetAttackState();
			bool attacking = false;
			if (state == RE::ATTACK_STATE_ENUM::kNone) pc->GetGraphVariableBool("IsAttacking", attacking);
			if (!g_lightCombo.Ready(state, attacking) || IsHoldingAttack() || IsReleasingHold() || PoseEngine::HoldReleaseActive()) return false;
			bool busy = false;
			if (pc->GetGraphVariableBool("IsEquipping", busy) && busy) return false;
			return !(pc->GetGraphVariableBool("IsUnequipping", busy) && busy);
		}

		bool g_tapRetryFlips{ false };

		struct PowerPress
		{
			SwingID id{};
			using Clock = std::chrono::steady_clock;
			Clock::time_point firstTry{}, up{};
			GripDelay grip{};
			Clock::duration gripAtUp{};
			bool gripMain{};
			std::array<RE::FormID, 2> hands{};
			bool ground{}, left{}, qualified{}, tried{}, recovery{}, released{};
			bool chainAlt{}, offHand{}, alternateHold{}, alternate{}, dwVanillaSides{}, unarmedBoth{}, useLeft{};

			bool Live(Clock::time_point now)
			{
				const auto credit = grip.Count(now);
				return !released || (now - up < std::chrono::milliseconds(600) + (credit - gripAtUp) &&
					now - firstTry < std::chrono::milliseconds(1600) + credit);
			}
		};
		PowerPress g_powerPress;
		struct PowerReceipt
		{
			SwingID id{};
			using Clock = std::chrono::steady_clock;
			Clock::time_point until{};
			bool released{};
			bool Pending(Clock::time_point now) const { return now < until; }
			void Sent(SwingID swing, bool up)
			{
				id = swing;
				until = Clock::now() + std::chrono::milliseconds(500);
				released = up;
			}
			void Update(SwingID started, bool& release)
			{
				if (!Pending(Clock::now())) { *this = {}; return; }
				released |= release;
				if (started == id) {
					release |= released;
					*this = {};
				}
			}
		};
		PowerReceipt g_powerReceipt;
		SwingID g_retrySwing{};
		SwingID g_releaseFor{};
		std::array<RE::FormID, 2> g_retryHands{};
		bool g_retryForeign{};
		float g_retryGripTime{};
		bool g_chordReleased{};
		bool g_lostNow{};

		void RequestHoldRelease()
		{
			g_releaseRequested = true;
			g_releaseFor = g_chordRetry > 0.0f ? g_retrySwing : g_swings.Current().id;
		}

		void MatchPowerRelease()
		{
			if (!g_powerReceipt.id) return;
			const auto active = g_swings.Current();

			if (g_releaseRequested && g_releaseFor && g_powerReceipt.id != g_releaseFor) g_releaseRequested = false;
			g_powerReceipt.Update(g_holdStarted.load() && active.raised ? active.id : 0, g_releaseRequested);
		}

		void DropReleasedPower()
		{
			if (!g_powerPress.released) return;
			g_powerPress = {};
			g_lhHoldStage = 0;
		}

		void StopQueuedSwings()
		{
			DropReleasedPower();
			g_tapRetry = g_chordRetry = 0.0f;
			g_tapRetryFlips = g_fistPair = false;
			g_chordReleased = false;
		}

		bool GroundAttackValid(RE::PlayerCharacter* pc)
		{
			auto* st = pc->AsActorState();
			auto* map = RE::ControlMap::GetSingleton();
			return GetConfig().enabled && st && (st->GetWeaponState() == RE::WEAPON_STATE::kDrawn || Grip::DrawingMelee(st->GetWeaponState())) &&
				!pc->IsDead() && !pc->IsInKillMove() && !st->IsStaggered() && (!st->IsSwimming() || SwimmingMelee(pc)) &&
				st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal && !pc->IsOnMount() &&
				!Offsets::InMidair(pc) && !Dodge::IsDodging(pc) && !g_dualBlockingActive &&
				(!map || map->IsFightingControlsEnabled());
		}

		void QueueTap(RE::PlayerCharacter* pc, float seconds, bool light = false, bool followUp = true, SwingID id = 0)
		{
			DropReleasedPower();
			g_retrySwing = id ? id : NewSwing();
			g_chordRetry = 0.0f;
			g_retryHands = TapHands(pc);
			g_retryForeign = AttackCompat::OtherAttacks();

			g_retryGripTime = 0.0f;
			g_tapRetry = g_retryForeign || !followUp ? seconds : 1.6f;
			g_tapStaff = Grip::IsStaffMelee();
			g_lightRetry = light;
			if (GetConfig().logDiagnostics) RecordInput("Tap", "Queued", -1.0f, g_retrySwing);
		}

		void QueueChord(RE::PlayerCharacter* pc, float seconds, bool released = false, SwingID id = 0)
		{
			StopQueuedSwings();
			g_retrySwing = id ? id : NewSwing();
			g_chordReleased = released;
			g_retryHands = TapHands(pc);
			g_retryForeign = AttackCompat::OtherAttacks();
			g_retryGripTime = 0.0f;
			g_chordRetry = !g_retryForeign && g_chordAction == RE::DEFAULT_OBJECT::kActionDualAttack ? 1.6f : seconds;
			if (GetConfig().logDiagnostics) RecordInput("Both buttons", "Queued", -1.0f, g_retrySwing);
		}

		float RetryTime(float dt)
		{
			if (g_retryForeign || !Grip::BeforeNextAttack()) return dt;
			const float pause = std::min(dt, 0.60f - g_retryGripTime);
			g_retryGripTime += pause;
			return dt - pause;
		}

		bool FollowUpWindow(RE::PlayerCharacter* pc, bool power)
		{
			if (AttackCompat::OtherAttacks()) return true;
			if (Grip::BeforeNextAttack()) return false;
			if (g_powerReceipt.Pending(PowerPress::Clock::now()) || g_releasing.load() || !LightWindow(pc)) return false;
			if (power && pc->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNextAttack) {
				bool active = false;
				if (pc->GetGraphVariableBool("IsPowerAttacking", active) && active) return false;
			}
			return true;
		}

		void RecordAttack(RE::PlayerCharacter* pc, SwingID id, bool power, bool released = false)
		{
			if (AttackCompat::OtherAttacks()) return;
			g_lightHands = TapHands(pc);
			g_lightCombo.Accepted(id);
			if (power && HoldGate::Enabled()) g_powerReceipt.Sent(id, released);
			if (GetConfig().logDiagnostics) RecordInput(power ? "Power attack" : "Tap", "Accepted", -1.0f, id);
			if (GetConfig().logDiagnostics) logger::info("Hold decide: swing {} accepted ({})", id, power ? "power" : "tap");
		}

		RE::FormID HeavyTakeoff(RE::PlayerCharacter* pc)
		{
			if (!HeavyJumpWeapon(pc)) return 0;
			bool jumping = false;
			if (Movement::SecondsSinceJumpAsked() > 0.20f && !(pc->GetGraphVariableBool("bInJumpState", jumping) && jumping)) return 0;
			const auto* item = pc->GetEquippedObject(false);
			return item ? item->GetFormID() : 0;
		}

		bool SendGroundAttack(RE::PlayerCharacter* pc, RE::DEFAULT_OBJECT action, SwingID id, bool power = false, bool released = false)
		{
			if (AttackCompat::OtherAttacks()) return TryMeleeAction(pc, action);
			if (id && g_lightCombo.id == id) return true;
			const auto before = g_swings.Current();
			const bool send = before.id != id || !(before.swung || before.raised);
			if (send && !FollowUpWindow(pc, power)) return false;
			const auto& cfg = GetConfig();
			const bool single = !power && id && action == RE::DEFAULT_OBJECT::kActionRightAttack &&
				cfg.smoothTransitions && cfg.smoothLightChains && !REL::Module::IsVR() && SingleMeleeTap(pc);
			const bool follow = single && g_lightCombo.singleLight && before.id == g_lightCombo.id && before.swung &&
				!before.power && !before.dual && g_lightHands == TapHands(pc) && pc->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNextAttack;
			if (send) {
				const bool dual = action == RE::DEFAULT_OBJECT::kActionDualAttack || action == RE::DEFAULT_OBJECT::kActionDualPowerAttack;
				g_swings.Arm(id, power, dual, pc->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNextAttack,
					power ? HeavyTakeoff(pc) : 0);

				const void* resume = nullptr;
				if (!power && !dual && id && action == RE::DEFAULT_OBJECT::kActionRightAttack && cfg.smoothTransitions &&
					!REL::Module::IsVR() &&
					!pc->IsSneaking() && !pc->AsActorState()->IsStaggered() && !pc->AsActorState()->IsSprinting() &&
					!Grip::IsStaffMelee() && !pc->IsOnMount() && !Offsets::InMidair(pc)) {
					auto* item = pc->GetEquippedObject(false);
					const auto* w = item ? item->As<RE::TESObjectWEAP>() : nullptr;
					const auto* cam = RE::PlayerCamera::GetSingleton();
					if (w && (w->IsTwoHandedSword() || w->IsTwoHandedAxe()) && cam && !cam->IsInFirstPerson())
						resume = PoseEngine::HeavyReturnGraph(w->GetFormID());
				}
				const auto* outer = std::exchange(PoseEngine::heavyReturnGraph, resume);
				const bool sent = TryMeleeAction(pc, action);
				PoseEngine::heavyReturnGraph = outer;
				if (!sent) return false;
			}
			RecordAttack(pc, id, power, released);
			g_lightCombo.singleLight = single;
			g_lightCombo.linked = follow;
			if (follow) {
				g_lightCombo.acceptedAt = std::chrono::steady_clock::now();
				pc->GetGraphVariableFloat("blendAttackCombo", g_lightCombo.blend);
			}
			return true;
		}

		std::chrono::steady_clock::time_point g_lastDwAttack{};

		SwingID g_seenSwings{};

		bool g_sideAltLatch{ false };
		std::chrono::steady_clock::time_point g_attackBusyAt{};
		bool g_tapPending{ false };
		bool g_tapPendingLeft{ false };
		bool g_tapPendingTrusted{ false };
		SwingID g_tapPendingSwings{}, g_tapPendingId{};
		std::chrono::steady_clock::time_point g_tapPendingAt{};

		bool SwingSideKnown()
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* st = pc ? pc->AsActorState() : nullptr;
			auto* ctl = RE::MenuControls::GetSingleton();
			return g_sideAltLatch && st && !st->IsSneaking() && !(ctl && ctl->InBeastForm()) && CanDualWieldWeaponsNow(pc);
		}

		bool TapStillPending()
		{
			const auto swing = g_swings.Last();
			const bool afterTap = g_tapPending && !swing.bash &&
				(g_tapPendingId ? swing.id == g_tapPendingId : swing.count != g_tapPendingSwings);
			if (swing.count != g_seenSwings) {
				g_seenSwings = swing.count;
				if (!swing.bash && (!g_tapPending || afterTap || !g_tapPendingId) && SwingSideKnown()) {
					const bool left = swing.left;
					if (GetConfig().logDiagnostics) {
						static std::atomic_int s_logs{ 0 };
						if (s_logs.fetch_add(1) < 400) {
							logger::info("Hold decide: {} swing, {} hand next (tap waiting: {})", left ? "left" : "right", left ? "right" : "left",
								!g_tapPending ? "none" : !afterTap ? "sent after this swing" : g_tapPendingLeft == left ? "this one" : "other hand, dropped by the graph");
						}
					}
					g_holdRight = left;
					if (afterTap) g_tapPending = false;
					if (!g_tapPending) return false;
				}
			}
			if (!g_tapPending) return false;
			if (afterTap) {
				g_holdRight = g_tapPendingLeft;
				g_tapPending = false;
				return false;
			}
			const auto now = std::chrono::steady_clock::now();
			const auto age = now - g_tapPendingAt;

			const bool expired = g_tapPendingTrusted ? age > std::chrono::milliseconds(600) :
				(age > std::chrono::milliseconds(1500) || (age > std::chrono::milliseconds(250) && now - g_attackBusyAt > std::chrono::milliseconds(150)));
			if (expired) {
				g_tapPending = false;

				if (g_tapPendingTrusted && !SwingSideKnown()) g_holdRight = g_tapPendingLeft;
				else if (GetConfig().logDiagnostics) {
					logger::info("Hold decide: an accepted tap ({}) never swung after {:.0f} ms, the same hand is due again", g_tapPendingLeft ? "left" : "right",
						std::chrono::duration<float, std::milli>(age).count());
				}
			}
			return g_tapPending;
		}
		void MarkTapPending(bool left, SwingID id = 0)
		{
			g_tapPending = true;
			g_tapPendingLeft = left;
			auto* pcNow = RE::PlayerCharacter::GetSingleton();
			auto* stNow = pcNow ? pcNow->AsActorState() : nullptr;
			auto* ctlNow = RE::MenuControls::GetSingleton();
			g_tapPendingTrusted = (stNow && stNow->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone) || (ctlNow && ctlNow->InBeastForm());
			g_tapPendingId = id;
			g_tapPendingSwings = g_swings.Last().count;
			g_tapPendingAt = std::chrono::steady_clock::now();
			g_lastDwAttack = g_tapPendingAt;
		}
		RE::DEFAULT_OBJECT g_tapRetryAction{ RE::DEFAULT_OBJECT::kActionRightAttack };
		std::chrono::steady_clock::time_point g_pressT0{};
		std::chrono::steady_clock::time_point g_holdStartTime{};
		std::atomic_bool g_heavyJump{ false };
		std::atomic_bool g_holdReleaseSent{ false };
		std::atomic<RE::FormID> g_jumpHoldWeapon{ 0 };
		std::atomic_bool g_holdUnwanted{ false };

		bool g_nativeAsLeft{ false };
		bool g_nativeDecided{ false };
		bool g_nativeFist{ false };

		float MsSincePress()
		{
			return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - g_pressT0).count();
		}

		bool WaitForPreviousHold(bool& pending, bool& power, bool tried)
		{
			if (!HoldGate::Enabled()) return false;
			const auto active = g_swings.Current();
			const bool own = g_powerPress.ground ?
				active.id == g_powerPress.id && (active.raised || (active.swung && !g_lhHoldStage)) :
				g_holdStarted.load() && !g_releasing.load() && !g_releaseRequested && g_holdStartTime >= g_pressT0;
			if (tried && own) {
				pending = false;
				power = true;
				g_lhHoldStage = 0;
				return true;
			}
			if (!g_holdStarted.load() && !g_releasing.load() && !PoseEngine::HoldReleaseActive()) return false;
			if (GetConfig().logDiagnostics && !std::exchange(g_powerRejectLogged, true))
				logger::info("Hold decide: waiting for the previous power attack to end");
			return true;
		}

		const char* HandItemName(RE::TESForm* f)
		{
			if (!f) return "H2H";
			if (auto* w = f->As<RE::TESObjectWEAP>()) return w->GetName();
			return f->GetName();
		}

		void SetDWAGlobal(float value)
		{
			if (AttackCompat::OtherAttacks()) value = -1.0f;
			if (auto* dh = RE::TESDataHandler::GetSingleton()) {
				if (auto* glob = dh->LookupForm<RE::TESGlobal>(Forms::GLOB_DualWieldAddonGlobal, Forms::kPluginName)) {
					glob->value = value;
				}
			}
		}

		class ScopedAttackSwap
		{
		public:
			ScopedAttackSwap(RE::ButtonEvent* ev, const RE::BSFixedString& to) : ev_(ev), saved_(ev->AsIDEvent()->userEvent) { ev_->AsIDEvent()->userEvent = to; }
			~ScopedAttackSwap() { ev_->AsIDEvent()->userEvent = saved_; }
			ScopedAttackSwap(const ScopedAttackSwap&) = delete;
			ScopedAttackSwap& operator=(const ScopedAttackSwap&) = delete;

		private:
			RE::ButtonEvent* ev_;
			RE::BSFixedString saved_;
		};

		float g_blockCheckIn{ -1.0f };
		bool g_nativeBlockCancelActive{ false };
		float g_nativeBlockCheckIn{ -1.0f };
		bool g_swallowAtkUntilUp{ false };
		bool g_swallowAtkPassUp{ false };

		bool SetAllGraphsInt(RE::PlayerCharacter* pc, const RE::BSFixedString& name, std::int32_t val)
		{
			if (!pc) return false;
			bool ok = pc->SetGraphVariableInt(name, val);
			RE::BSAnimationGraphManagerPtr manager;
			if (pc->GetAnimationGraphManager(manager) && manager) {
				auto& rt = manager->GetRuntimeData();
				RE::BSSpinLockGuard lk(rt.updateLock);
				for (std::uint32_t i = 0; i < manager->graphs.size(); ++i) {
					if (i != rt.activeGraph && manager->graphs[i]) {
						ok = Offsets::SetGraphVariableInt(manager->graphs[i].get(), name, val) || ok;
					}
				}
			}
			return ok;
		}

		bool SetAllGraphsBool(RE::PlayerCharacter* pc, const RE::BSFixedString& name, bool val)
		{
			if (!pc) return false;
			bool ok = pc->SetGraphVariableBool(name, val);
			RE::BSAnimationGraphManagerPtr manager;
			if (pc->GetAnimationGraphManager(manager) && manager) {
				auto& rt = manager->GetRuntimeData();
				RE::BSSpinLockGuard lk(rt.updateLock);
				for (std::uint32_t i = 0; i < manager->graphs.size(); ++i) {
					if (i != rt.activeGraph && manager->graphs[i]) {
						ok = Offsets::SetGraphVariableBool(manager->graphs[i].get(), name, val) || ok;
					}
				}
			}
			return ok;
		}

		bool IsPlayerMeleeAttacking(RE::PlayerCharacter* pc)
		{
			auto* st = pc ? pc->AsActorState() : nullptr;
			if (!st) return false;
			const auto atk = st->GetAttackState();
			if (atk == RE::ATTACK_STATE_ENUM::kBash) return false;
			const bool meleeState =
				atk == RE::ATTACK_STATE_ENUM::kDraw ||
				atk == RE::ATTACK_STATE_ENUM::kSwing ||
				atk == RE::ATTACK_STATE_ENUM::kHit ||
				atk == RE::ATTACK_STATE_ENUM::kNextAttack ||
				atk == RE::ATTACK_STATE_ENUM::kFollowThrough;
			bool graphAttacking = false;
			pc->GetGraphVariableBool("IsAttacking", graphAttacking);
			return meleeState || graphAttacking || IsHoldingAttack() || IsReleasingHold() || g_lhHoldStage > 0;
		}

		bool CanNativeBlockNow(RE::PlayerCharacter* pc);

		bool BlockButtonHeld()
		{
			return g_rawBlkHeld && std::chrono::steady_clock::now() - g_rawBlkSeenT < std::chrono::milliseconds(150) &&
				((g_chordButtons | g_chordHeldOnly) & 2) == 0;
		}

		bool CanNativeBlockNow(RE::PlayerCharacter* pc)
		{
			auto* st = pc ? pc->AsActorState() : nullptr;
			if (!st || !st->IsWeaponDrawn() || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn ||
				pc->IsDead() || pc->IsOnMount() || pc->IsInKillMove() || Dodge::IsDodging(pc) ||
				st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal ||
				st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) {
				return false;
			}
			if (auto* mc = RE::MenuControls::GetSingleton(); mc && mc->InBeastForm()) return false;
			auto* rObj = pc->GetEquippedObject(false);
			auto* lObj = pc->GetEquippedObject(true);
			auto* rWeap = rObj ? rObj->As<RE::TESObjectWEAP>() : nullptr;
			auto* lWeap = lObj ? lObj->As<RE::TESObjectWEAP>() : nullptr;
			if (rWeap && (rWeap->IsBow() || rWeap->IsCrossbow() || rWeap->IsStaff())) return false;
			if (rObj && (rObj->Is(RE::FormType::Spell) || rObj->Is(RE::FormType::Scroll))) return false;
			if (lObj && (lObj->Is(RE::FormType::Spell) || lObj->Is(RE::FormType::Scroll))) return false;
			if (lWeap && lWeap->IsStaff()) return false;
			if (rWeap && (rWeap->IsTwoHandedSword() || rWeap->IsTwoHandedAxe())) return true;
			bool rMe = false, rSp = false;
			IsHandWeaponOrH2H(rObj, rMe, rSp);
			const bool lShieldOrTorch = lObj && (lObj->Is(RE::FormType::Armor) || lObj->Is(RE::FormType::Light));
			if (rMe && (!lObj || lShieldOrTorch)) return true;
			if (!rObj && lShieldOrTorch) return true;
			return false;
		}

		bool CancelAttackIntoBlock(RE::PlayerCharacter* pc, bool isDual, bool nativeSawAtkDown)
		{
			if (!pc) return false;
			const auto& cfg = GetConfig();
			auto* st = pc->AsActorState();
			const auto prevAtk = st ? static_cast<int>(st->GetAttackState()) : -1;
			const bool wasHold = g_holdStarted.load();

			if (wasHold) {
				PoseEngine::DropHoldRaise();
				g_holdStarted.store(false);
				g_releasing.store(false);
			}
			g_releaseRequested = false;
			g_atkPending = g_atkPower = g_rDecide = g_rUseLeft = false;
			g_latkPending = g_latkPower = g_lDecide = false;
			g_tapRetry = 0.0f;
			g_tapRetryFlips = false;
			g_chordRetry = 0.0f;
			g_lhHoldStage = 0;

			if (g_rawAtkHeld) {
				g_swallowAtkUntilUp = true;
				g_swallowAtkPassUp = nativeSawAtkDown;
			}

			if (st) st->actorState2.wantBlocking = 1;
			SetAllGraphsInt(pc, "iWantBlock", 1);

			Blocking::NotifyPlayerAttackCancelled();

			bool animDriven = false;
			pc->GetGraphVariableBool("bAnimationDriven", animDriven);
			bool stopped = false;
			const char* sent = "attackStop";
			if (animDriven || wasHold) {
				stopped = pc->NotifyAnimationGraph("PowerAttackStop");
				bool blockingNow = false;
				pc->GetGraphVariableBool("IsBlocking", blockingNow);
				if (stopped && blockingNow) {
					sent = "PowerAttackStop";
				} else {
					stopped = false;
				}
			}
			if (!stopped) stopped = pc->NotifyAnimationGraph("attackStop");
			if (st) st->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kNone;
			EmitPlayerGraphEvent(pc, "attackStop");

			if (cfg.logDiagnostics) {
				bool graphBlocking = false;
				pc->GetGraphVariableBool("IsBlocking", graphBlocking);
				logger::info("Attack cancel -> block ({}): attackState={} hold={} animDriven={} {}={} graphBlocking={}",
					isDual ? "dual/unarmed" : "native", prevAtk, wasHold, animDriven, sent, stopped, graphBlocking);
			}
			return stopped;
		}

		void SetLeftSpellBlock(RE::PlayerCharacter* pc, bool enable)
		{
			auto* st = pc->AsActorState();
			if (enable) {
				if (IsPlayerMeleeAttacking(pc)) {
					const bool wasHold = g_holdStarted.exchange(false);
					g_releasing.store(false);
					g_releaseRequested = false;
					PoseEngine::RequestHoldLower(0.20f);
					bool animDriven = false;
					pc->GetGraphVariableBool("bAnimationDriven", animDriven);
					const bool power = (animDriven || wasHold) && pc->NotifyAnimationGraph("PowerAttackStop");
					const bool stop = pc->NotifyAnimationGraph("attackStop");
					if (st) st->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kNone;
					EmitPlayerGraphEvent(pc, "attackStop");
					if (GetConfig().logDiagnostics) logger::info("Spell and weapon: the left swing is stopped (hold={}, PowerAttackStop={}, attackStop={})", wasHold, power, stop);
				}
				g_atkPending = g_atkPower = g_rDecide = g_rUseLeft = false;
				g_latkPending = g_latkPower = g_lDecide = false;
				g_tapRetry = g_chordRetry = 0.0f;
				g_tapRetryFlips = false;
				g_lhHoldStage = 0;
			} else {
				g_dualBlockStopT = std::chrono::steady_clock::now();
				g_leftSpellGuard.store(false);
			}
			g_blockCheckIn = -1.0f;
			if (st) st->actorState2.wantBlocking = enable ? 1 : 0;
			SetAllGraphsInt(pc, "iWantBlock", enable ? 1 : 0);
			SetAllGraphsBool(pc, "IsBlocking", enable);
		}

		void SetDualBlockState(RE::PlayerCharacter* pc, bool enable)
		{
			if (!pc || g_dualBlockingActive == enable) return;
			g_dualBlockingActive = enable;
			if (g_leftSpellGuard.load()) {
				SetLeftSpellBlock(pc, enable);
				return;
			}

			const auto& cfg = GetConfig();
			auto* st = pc->AsActorState();
			if (enable) {
				const bool nativeSawAtkDown = !g_rDecide;
				if (cfg.attackCancelWithBlock && !pc->IsOnMount() && !pc->IsDead() && !pc->IsInKillMove() &&
					!Dodge::IsDodging(pc) && IsPlayerMeleeAttacking(pc)) {
					const bool stopped = CancelAttackIntoBlock(pc,  true, nativeSawAtkDown);
					if (!stopped) {
						pc->NotifyAnimationGraph("blockStart");
					}
					g_blockCheckIn = 0.06f;
					return;
				}
				g_atkPending = g_atkPower = g_rDecide = false;
				g_latkPending = g_latkPower = g_lDecide = false;
				g_tapRetry = 0.0f; g_tapRetryFlips = false;
				g_lhHoldStage = 0;
				if (st) st->actorState2.wantBlocking = 0;
				const bool viaEvent = pc->NotifyAnimationGraph("blockStart");

				const bool idleHands = CanDualWieldWeaponsNow(pc) || (!pc->GetEquippedObject(false) && !pc->GetEquippedObject(true));
				const bool idleSafe = idleHands && st && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone && !Offsets::InMidair(pc);
				const bool viaIdle = (viaEvent || !idleSafe) ? false : RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionLeftAttack);
				if (st) st->actorState2.wantBlocking = 1;
				g_blockCheckIn = 0.25f;
				if (cfg.logDiagnostics) logger::info("Dual block start: blockStart accepted={} idle fallback={}", viaEvent, viaIdle);
			} else {
				Blocking::ClearPlayerAttackCancel();
				if (st) st->actorState2.wantBlocking = 0;
				SetAllGraphsInt(pc, "iWantBlock", 0);
				const bool ok = pc->NotifyAnimationGraph("blockStop");
				g_blockCheckIn = -1.0f;
				g_dualBlockStopT = std::chrono::steady_clock::now();
				if (cfg.logDiagnostics) logger::info("Dual block stop: blockStop accepted={}", ok);
			}
		}

		bool IsDualAction(RE::DEFAULT_OBJECT a_action)
		{
			return a_action == RE::DEFAULT_OBJECT::kActionDualAttack || a_action == RE::DEFAULT_OBJECT::kActionDualPowerAttack;
		}

		bool BothHandsEmpty(RE::PlayerCharacter* pc)
		{
			return !pc->GetEquippedObject(false) && !pc->GetEquippedObject(true);
		}

		bool SpecialPair(RE::PlayerCharacter* pc)
		{
			const auto melee = [&](bool left) {
				const auto* item = pc->GetEquippedObject(left);
				const auto* w = item ? item->As<RE::TESObjectWEAP>() : nullptr;
				return !item || (w && w->GetWeaponType() <= RE::WEAPON_TYPE::kTwoHandAxe);
			};
			return AttackCompat::PairForAll() && melee(false) && melee(true);
		}

		bool DualChordPair(RE::PlayerCharacter* pc)
		{
			return TwoOneHanded(pc) || BothHandsEmpty(pc) || SpecialPair(pc);
		}

		bool DualChordBeatsBlock(RE::PlayerCharacter* pc)
		{
			if (!GetConfig().attackCancelWithBlock || !IsPlayerMeleeAttacking(pc)) return true;
			const bool waits = g_atkPending || (g_atkNative && AttackCompat::OtherAttacks());
			return waits && g_lhHoldStage == 0 && std::chrono::steady_clock::now() - g_rawAtkDownT <= std::chrono::milliseconds(60);
		}

		void StartDualChord(RE::PlayerCharacter* pc, bool a_attackSecond, bool a_firstNative)
		{
			const auto now = DualChord::Clock::now();
			const bool guard = g_dualBlockingActive;
			if (guard) SetDualBlockState(pc, false);
			else if (pc->IsBlocking() && SpecialPair(pc)) {
				if (auto* st = pc->AsActorState()) st->actorState2.wantBlocking = 0;
				pc->NotifyAnimationGraph("blockStop");
			}
			g_pressOwner = -1;
			g_atkPending = g_atkPower = g_rDecide = g_rUseLeft = false;
			g_blkPending = g_blkDeferred = false;
			g_latkPending = g_latkPower = g_lDecide = false;
			g_lmbHoldBlock = false;
			g_lhHoldStage = 0;
			g_tapRetry = 0.0f;
			g_tapRetryFlips = false;
			g_fistPair = false;
			g_chordRetry = 0.0f;
			g_parryPending = false;
			const std::uint8_t me = a_attackSecond ? 1 : 2;
			const std::uint8_t other = a_attackSecond ? 2 : 1;
			g_chordButtons |= me;
			if (a_firstNative) g_chordHeldOnly |= other;
			else g_chordButtons |= other;
			g_dualChord = {};
			g_dualChord.id = NewSwing();
			g_dualChord.stage = DualChord::Stage::kWait;
			g_dualChord.hands = TapHands(pc);
			g_dualChord.at = g_dualChord.seen[0] = g_dualChord.seen[1] = now;
			g_pressT0 = now;
			if (GetConfig().logDiagnostics) {
				logger::info("Both buttons: down together ({} first, {}{}), tap or hold decides", a_attackSecond ? "block" : "attack",
					a_firstNative ? "the game saw that press" : "decided by VPC", guard ? ", guard dropped" : "");
			}
		}

		void DualChordLifted(RE::PlayerCharacter* pc)
		{
			auto& c = g_dualChord;
			if (c.stage == DualChord::Stage::kSent) c.lifted = true;
			if (c.stage != DualChord::Stage::kWait && c.stage != DualChord::Stage::kPower) return;
			if (g_lostNow || c.hands != TapHands(pc) || g_dualBlockingActive || Dodge::IsDodging(pc)) {
				c.stage = DualChord::Stage::kNone;
				g_chordRetry = 0.0f;
				return;
			}
			const bool late = c.stage == DualChord::Stage::kPower ||
				DualChord::Clock::now() - c.at >= std::chrono::duration<float>(std::max(HoldGate::PowerDelay(), 0.25f));
			c.stage = DualChord::Stage::kNone;
			if (late && !AttackCompat::OtherAttacks()) {
				g_chordAction = RE::DEFAULT_OBJECT::kActionDualPowerAttack;
				QueueChord(pc, 0.60f, true, c.id);
				return;
			}
			const auto& cfg = GetConfig();
			g_tapPending = false;
			const bool theirTap = AttackCompat::PairTapForAll() && SpecialPair(pc);
			if (BothHandsEmpty(pc) && !theirTap) {
				g_chordRetry = 0.0f;
				if (cfg.dualWieldAlternation != 2 || std::chrono::steady_clock::now() - g_lastDwAttack > std::chrono::milliseconds(2500)) g_holdRight = true;
				QueueTap(pc, 0.8f, false, true, c.id);
				g_tapRetryFlips = true;
				g_fistPair = true;
			} else if (!theirTap && SpecialPair(pc) && !TwoOneHanded(pc)) {
				g_chordAction = LeftWeaponOnly(pc) ? RE::DEFAULT_OBJECT::kActionLeftPowerAttack : RE::DEFAULT_OBJECT::kActionRightPowerAttack;
				QueueChord(pc, 0.60f, false, c.id);
			} else {
				g_chordAction = RE::DEFAULT_OBJECT::kActionDualAttack;
				QueueChord(pc, 0.8f, false, c.id);
			}
			if (cfg.logDiagnostics) {
				logger::info("Both buttons: {} at {:.0f} ms -> {}", late ? "let go before the power attack was accepted" : "tap", MsSincePress(),
					g_fistPair ? "two punches" : IsDualAction(g_chordAction) ? "dual attack" : "power attack");
			}
		}

		bool HeldEventFresh(std::chrono::steady_clock::time_point a_seen, float a_dt)
		{
			return std::chrono::steady_clock::now() - a_seen <= std::chrono::duration<float>(std::max(0.05f, 2.5f * a_dt));
		}

		void UpdateDualChord(RE::PlayerCharacter* pc, float dt)
		{
			auto& c = g_dualChord;
			using Stage = DualChord::Stage;
			if (c.stage == Stage::kNone) return;
			const auto& cfg = GetConfig();
			const auto now = DualChord::Clock::now();
			if (c.stage == Stage::kSent) {
				if (g_holdStarted.load() && (AttackCompat::OtherAttacks() || g_swings.Current().id == c.id)) {
					if (c.lifted) RequestHoldRelease();
					c.stage = Stage::kNone;
				} else if (now - c.at > std::chrono::milliseconds(500)) {
					c.stage = Stage::kNone;
				}
				return;
			}
			const auto lost = std::chrono::milliseconds(250);
			const char* why = !cfg.enabled || !ChordPowerAllowed(pc) || Dodge::IsDodging(pc) ? "not possible any more" :
				(!DualChordPair(pc) || c.hands != TapHands(pc)) ? "other weapons in hand" :
				now - c.seen[0] > lost || now - c.seen[1] > lost ? "a button's release was lost" : nullptr;
			if (!why && g_pairTheirs && IsPlayerMeleeAttacking(pc)) why = "One Click Power Attack has answered the Block button";
			if (why) {
				if (g_chordRetry > 0.0f && IsDualAction(g_chordAction)) g_chordRetry = 0.0f;
				c.stage = Stage::kNone;
				if (cfg.logDiagnostics) logger::info("Both buttons: dropped ({})", why);
				return;
			}

			if (!HeldEventFresh(c.seen[0], dt) || !HeldEventFresh(c.seen[1], dt)) return;
			if (c.stage == Stage::kWait) {
				if (now - c.at < std::chrono::duration<float>(std::max(HoldGate::PowerDelay(), 0.25f))) return;
				c.stage = Stage::kPower;
				if (cfg.logDiagnostics) logger::info("Both buttons: held {:.0f} ms -> dual power attack", MsSincePress());
			}
			g_chordAction = RE::DEFAULT_OBJECT::kActionDualPowerAttack;
			QueueChord(pc, 0.60f, false, c.id);
		}

		class DualMountedAnimSink final : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
		{
		public:
			static DualMountedAnimSink* GetSingleton() { static DualMountedAnimSink s; return &s; }
			RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* ev, RE::BSTEventSource<RE::BSAnimationGraphEvent>* source) override
			{
				const auto& cfg = GetConfig();
				if (!ev) return RE::BSEventNotifyControl::kContinue;
				if (ev->holder && ev->holder->IsPlayerRef() && ev->tag == "RollStop") Dodge::OnPlayerGraphEvent("RollStop");
				if (ev->holder && ev->holder->IsPlayerRef() && !g_emittingStep && ev->tag.size() >= 4 && std::strncmp(ev->tag.c_str(), "Foot", 4) == 0) {
					g_lastRealStep.store(std::chrono::steady_clock::now().time_since_epoch().count());
					if (cfg.logDiagnostics && HoldGait() > 0 && g_stepLogs.fetch_add(1) < 12) {
						logger::info("Hold footsteps: the graph sent {} (gait {})", ev->tag.c_str(), HoldGait());
					}
				}
				if (ev->holder && ev->holder->IsPlayerRef()) TDMBuiltin::OnPlayerGraphEvent(ev->tag.c_str());
				if (ev->holder && ev->holder->IsPlayerRef() && GlideOwnsHands()) return RE::BSEventNotifyControl::kContinue;
				if (ev->holder && ev->holder->IsPlayerRef() && ev->tag == "tailCombatState") {
					g_graphReadyAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
				}

				if (cfg.logDiagnostics && ev->holder && ev->holder->IsPlayerRef() &&
					(ev->tag == "weaponSwing" || ev->tag == "weaponLeftSwing" || ev->tag == "HitFrame" || ev->tag == "attackStop")) {
					static std::atomic_int s_timingLogs{ 0 };
					static std::atomic<std::uint64_t> s_lastKey{ 0 };
					const float ms = MsSincePress();
					auto* pcT = RE::PlayerCharacter::GetSingleton();
					auto* cam = RE::PlayerCamera::GetSingleton();
					const auto key = (static_cast<std::uint64_t>(std::hash<std::string_view>{}(ev->tag.c_str())) << 20) ^
						static_cast<std::uint64_t>(ms * 0.1f);
					if (ms < 3000.0f && pcT && s_lastKey.exchange(key) != key && s_timingLogs.fetch_add(1) < 120) {
						logger::info("Attack timing: {} at {:.0f} ms after the press (sneaking={}, view={})", ev->tag.c_str(), ms,
							pcT->IsSneaking(), cam && cam->IsInFirstPerson() ? "first person" : "third person");
					}
				}
				if (ev->tag == "HitFrame" && ev->holder && ev->holder->IsPlayerRef() && g_releaseArmed.load()) {
					std::int64_t none = 0;
					const auto hitNow = std::chrono::steady_clock::now().time_since_epoch().count();
					g_releaseHitAt.compare_exchange_strong(none, hitNow);
					g_releaseLastHitAt.store(hitNow);
				}
				if (ev->tag == "HitFrame" && ev->holder && ev->holder->IsPlayerRef() && g_runOut.watch.load()) {
					g_runOut.hitAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
				}
				if (ev->tag == "HitFrame" && ev->holder && ev->holder->IsPlayerRef()) {
					const auto hitNow = std::chrono::steady_clock::now().time_since_epoch().count();
					const auto before = g_runOut.anyHitAt.exchange(hitNow);
					if (std::chrono::steady_clock::duration(hitNow - before) > std::chrono::milliseconds(80)) g_runOut.hits.fetch_add(1);
				}
				if (ev->tag == "HitFrame" && ev->holder && ev->holder->IsPlayerRef()) {
					g_bashOut.hitAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
				}
				if (ev->holder && ev->holder->IsPlayerRef() && (ev->tag == "AttackWinStart" || ev->tag == "AttackWinStartLeft")) {
					g_attackWinAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
				}

				const bool keepCharge = g_heavyJump.load() && !g_holdReleaseSent.load() && g_holdStarted.load() &&
					ev->holder && ev->holder->IsPlayerRef() && ev->tag == "JLHA_HoldEnd";
				if (keepCharge && cfg.logDiagnostics) logger::info("Heavy air: held through takeoff");
				if (ev->tag == "JLHA_HoldStart" && !g_holdViews.Start(source)) {
					static std::atomic_int s_unseen{ 0 };
					if (cfg.logDiagnostics && s_unseen.fetch_add(1) < 40) logger::info("Hold Attack: JLHA_HoldStart from the graph that is not on screen");
				} else if (ev->tag == "JLHA_HoldStart") {
					const bool unwanted = !HoldGate::Enabled();
					const bool resumed = !unwanted && ev->holder && ev->holder->IsPlayerRef() && g_jumpHoldWeapon.load() != 0;
					if (!resumed && !unwanted && ev->holder && ev->holder->IsPlayerRef()) {
						RE::FormID takeoff{};
						if (!g_swings.Raise(&takeoff)) {
							g_holdStarted.store(true);
							return RE::BSEventNotifyControl::kContinue;
						}
						if (takeoff) {
							g_jumpHoldWeapon.store(takeoff);
							g_heavyJump.store(true);
						}
					}
					if (!resumed) {
						g_holdReleaseSent.store(false);
						if (!g_holdStarted.load()) g_releasing.store(false);
						g_releaseArmed.store(false);
						g_holdStartTime = std::chrono::steady_clock::now();
					}
					g_holdUnwanted.store(unwanted);
					g_holdStarted.store(true);
					g_holdAtPause.store(0);
					if (unwanted) {
						static std::atomic_int s_unwanted{ 0 };
						if (s_unwanted.fetch_add(1) < 20) logger::warn("Hold power attacks off: a hold state began anyway, let go at once");
					}
					if (ev->holder && !unwanted && !resumed) {
						if (cfg.holdBlendTime > 0.0f) PoseEngine::RequestGraphCrossFade(ev->holder->GetFormID(), std::clamp(cfg.holdBlendTime, 0.02f, 0.8f));
						if (cfg.holdRaiseTime > 0.01f && ev->holder->IsPlayerRef()) PoseEngine::RequestHoldRaise(ev->holder->GetFormID(), cfg.holdRaiseTime);
					}
					if (cfg.logDiagnostics && ev->holder && ev->holder->IsPlayerRef()) {
						static std::atomic_int s_holds{ 0 };
						if (s_holds.fetch_add(1) < 300) logger::info("Hold Attack: JLHA_HoldStart at {:.0f} ms after the press{}", MsSincePress(), resumed ? " (same hold after the jump)" : "");
					}
				} else if (!keepCharge && (ev->tag == "JLHA_HoldEnd" || ev->tag == "attackStop" || ev->tag == "PairEnd") && g_holdViews.End(source)) {
					if (ev->holder && ev->holder->IsPlayerRef() && g_heavyJump.load()) {
						if (cfg.logDiagnostics) logger::info("Heavy air: {} releasing={}", ev->tag.c_str(), g_releasing.load());
						if (ev->tag != "JLHA_HoldEnd") {
							g_jumpHoldWeapon.store(0);
							g_heavyJump.store(false);
						}
					}
					if (ev->holder && ev->holder->IsPlayerRef() && g_holdStarted.load()) PoseEngine::CancelHoldRaise(ev->holder->GetFormID());
					g_holdStarted.store(false);
					g_holdAtPause.store(0);
				}
				if (ev->holder && ev->holder->IsPlayerRef() && ev->tag == "bashStart") {
					Blocking::ClearPlayerAttackCancel();
				}
				if (ev->holder && ev->holder->IsPlayerRef() && (ev->tag == "bashStop" || ev->tag == "bashExit")) PoseEngine::NoteBashOver();
				if (cfg.enabled && cfg.smoothTransitions && ev->holder && ev->holder->IsPlayerRef() && ev->tag == "attackStop")
					PoseEngine::NoteMeleeStop();
				if (ev->holder && ev->holder->IsPlayerRef() && (ev->tag == "weaponSwing" || ev->tag == "weaponLeftSwing")) {
					auto* pcS = RE::PlayerCharacter::GetSingleton();
					auto* stS = pcS ? pcS->AsActorState() : nullptr;
					const auto state = stS ? stS->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
					if (cfg.enabled && cfg.smoothTransitions && !g_dualBlockingActive && state != RE::ATTACK_STATE_ENUM::kBash)
						PoseEngine::NoteMeleeSwing();
					g_swings.Swing(ev->tag == "weaponLeftSwing", g_dualBlockingActive || state == RE::ATTACK_STATE_ENUM::kBash,
						state == RE::ATTACK_STATE_ENUM::kNextAttack);
				}
				if (ev->holder && ev->holder->IsPlayerRef()) BeastCombat::NoteGraphEvent(ev->tag.c_str());

				if (cfg.logDiagnostics && ev->holder && ev->holder->IsPlayerRef() &&
					(g_atkPending || g_atkPower || g_latkPending || g_latkPower)) {
					const std::string_view tag = ev->tag.c_str();
					if (tag.starts_with("attackStart") || tag.starts_with("attackPowerStart") || tag == "weaponSwing" ||
						tag == "weaponLeftSwing" || tag == "PowerAttack_Start_end") {
						static std::atomic_int s_tags{ 0 };
						if (s_tags.fetch_add(1) < 300) logger::info("Hold decide: graph event {} at {:.0f} ms", tag, MsSincePress());
					}
				}
				if (!cfg.enabled) return RE::BSEventNotifyControl::kContinue;

				if (cfg.logDiagnostics && ev->holder && ev->holder->IsPlayerRef()) {
					auto* pc = RE::PlayerCharacter::GetSingleton();
					auto* obj = pc ? pc->GetEquippedObject(false) : nullptr;
					auto* weap = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
					if (weap && (weap->IsBow() || weap->IsCrossbow()) && Offsets::InMidair(pc)) {
						static int s_bowLogged = 0;
						if (s_bowLogged < 200) {
							++s_bowLogged;
							auto* st = pc->AsActorState();
							logger::info("Bow in air: graph event '{}' attackState={}", ev->tag.c_str(),
								st ? static_cast<int>(st->GetAttackState()) : -1);
						}
					}
				}

				if (cfg.dualWieldAddon && cfg.dualWieldAlternation == 1 && ev->tag == "HitFrame" && !AttackCompat::OtherAttacks() && ev->holder && ev->holder->IsPlayerRef()) {
					auto* player = RE::PlayerCharacter::GetSingleton();
					const auto* state = player ? player->AsActorState() : nullptr;
					if (g_swings.Hit(state && state->GetAttackState() == RE::ATTACK_STATE_ENUM::kNextAttack, std::chrono::steady_clock::now())) {
						if (auto* dh = RE::TESDataHandler::GetSingleton()) {
							if (auto* glob = dh->LookupForm<RE::TESGlobal>(Forms::GLOB_DualWieldAddonGlobal, Forms::kPluginName)) {
								glob->value = (glob->value < 0.5f) ? 1.0f : 0.0f;
							}
						}
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		void EnsureAllPlayerGraphsBound(RE::PlayerCharacter* pc)
		{
			if (!pc) return;
			RE::BSAnimationGraphManagerPtr manager;
			if (pc->GetAnimationGraphManager(manager) && manager) {
				for (const auto& graph : manager->graphs) {
					if (graph && g_boundAnimGraphs.insert(graph.get()).second) {
						graph->AddEventSink<RE::BSAnimationGraphEvent>(DualMountedAnimSink::GetSingleton());
					}
				}
				const auto from = [&](std::uint32_t i) -> const void* {
					return manager->graphs.size() == 2 && manager->graphs[i] ? static_cast<RE::BSTEventSource<RE::BSAnimationGraphEvent>*>(manager->graphs[i].get()) : nullptr;
				};
				g_holdViews.Graphs(from(0), AttackCompat::SameHolds() ? nullptr : from(1));
			}
		}

		RE::bhkCharacterController* GetAirborneMeleeController(const RE::ButtonEvent* button)
		{
			const auto& cfg = GetConfig();
			if (!cfg.enabled || !cfg.jumpAttacks || !button || GlideOwnsHands() || (AttackCompat::AirAttackAside() && !BeastCombat::IsBeast(RE::PlayerCharacter::GetSingleton()))) return nullptr;
			auto* events = RE::UserEvents::GetSingleton();
			if (!events) return nullptr;
			const auto& action = button->QUserEvent();
			if (action != events->rightAttack && action != events->leftAttack) return nullptr;

			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* state = pc ? pc->AsActorState() : nullptr;
			if (!state || !state->IsWeaponDrawn() || state->IsSwimming() || pc->IsOnMount() ||
				pc->IsDead() || pc->IsInKillMove() || Dodge::IsDodging(pc) ||
				state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal ||
				state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) return nullptr;
			auto* controller = pc->GetCharController();
			const bool airNow = controller && (controller->context.currentState == RE::hkpCharacterStateType::kJumping ||
				controller->context.currentState == RE::hkpCharacterStateType::kInAir);

			static bool s_pressInAir[2]{ false, false };
			const int side = action == events->leftAttack ? 1 : 0;
			if (button->IsDown()) s_pressInAir[side] = airNow;
			if (!airNow || !s_pressInAir[side]) return nullptr;

			auto* equipped = pc->GetEquippedObject(action == events->leftAttack);
			if (!equipped) return controller;
			auto* weapon = equipped->As<RE::TESObjectWEAP>();
			if (!weapon || weapon->IsStaff()) return nullptr;
			if (weapon->IsBow() || weapon->IsCrossbow()) {
				auto* st = pc->AsActorState();
				if (!button->IsDown() || !st || st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) return nullptr;
			}
			return controller;
		}

		class ScopedMeleeInput
		{
		public:
			explicit ScopedMeleeInput(RE::bhkCharacterController& controller) :
				controller_(controller), state_(controller.context.currentState),
				supported_(controller.flags.any(RE::CHARACTER_FLAGS::kSupport)),
				jumping_(controller.flags.any(RE::CHARACTER_FLAGS::kJumping)), marked_(state_ == RE::hkpCharacterStateType::kInAir)
			{
				if (marked_) {
					Offsets::g_airInputThread.store(::GetCurrentThreadId());
					Offsets::g_airInputSeq.fetch_add(1);
				}
				controller_.context.currentState = RE::hkpCharacterStateType::kOnGround;
				controller_.flags.set(RE::CHARACTER_FLAGS::kSupport);
				controller_.flags.reset(RE::CHARACTER_FLAGS::kJumping);
			}

			~ScopedMeleeInput()
			{
				controller_.context.currentState = state_;
				if (!supported_) controller_.flags.reset(RE::CHARACTER_FLAGS::kSupport);
				if (jumping_) controller_.flags.set(RE::CHARACTER_FLAGS::kJumping);
				if (marked_) Offsets::g_airInputSeq.fetch_add(1);
			}
			ScopedMeleeInput(const ScopedMeleeInput&) = delete;
			ScopedMeleeInput& operator=(const ScopedMeleeInput&) = delete;

		private:
			RE::bhkCharacterController& controller_;
			RE::hkpCharacterStateType state_;
			bool supported_;
			bool jumping_;
			bool marked_;
		};

		struct AirTap
		{
			bool armed{ false };
			bool passedChord{ false };
			bool ground{ false };
		};
		AirTap g_airTap[2];

		float DualChordTime()
		{
			static RE::Setting* setting = [] {
				auto* ini = RE::INISettingCollection::GetSingleton();
				return ini ? ini->GetSetting("fDualCastChordTime:Controls") : nullptr;
			}();
			return (setting && setting->GetType() == RE::Setting::Type::kFloat) ? setting->GetFloat() : 0.05f;
		}

		bool ChordBufferedHand(const RE::TESForm* a_item)
		{
			const auto* weapon = a_item ? a_item->As<RE::TESObjectWEAP>() : nullptr;
			return !weapon || !(weapon->IsBow() || weapon->IsCrossbow() || weapon->IsStaff());
		}

		bool BashNow(const RE::ActorState* a_st)
		{
			return a_st && (a_st->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash || PoseEngine::BashRuns());
		}

		bool BashHands(RE::PlayerCharacter* a_pc)
		{
			auto* right = a_pc->GetEquippedObject(false);
			const auto* weapon = right ? right->As<RE::TESObjectWEAP>() : nullptr;
			return !g_leftSpellGuard.load() && (!right || (weapon && !weapon->IsBow() && !weapon->IsCrossbow() && !weapon->IsStaff()));
		}

		bool NativeGuardUp(RE::PlayerCharacter* a_pc)
		{
			const auto* st = a_pc->AsActorState();
			return st && st->actorState2.wantBlocking && a_pc->IsBlocking() && BlockButtonHeld() && CanNativeBlockNow(a_pc);
		}

		bool NextNativeBash(RE::PlayerCharacter* a_pc)
		{
			const auto* st = a_pc->AsActorState();
			return st && !g_dualBlockingActive && st->actorState2.wantBlocking && BlockButtonHeld() && CanNativeBlockNow(a_pc) && BashHands(a_pc) &&
				(BashNow(st) || std::chrono::steady_clock::now() - g_bashSeenAt < std::chrono::milliseconds(250));
		}

		void AskForBash(RE::PlayerCharacter* a_pc, bool a_ranged)
		{
			const auto* st = a_pc->AsActorState();
			g_bashPress = {};
			PoseEngine::NoteBashPressed();
			g_bashPress.ranged = a_ranged;
			g_bashPress.during = BashNow(st);
			g_bashPress.over = !g_bashPress.during;
			if (g_bashPress.over) PoseEngine::NoteBashAsked();
			g_bashPress.swing = !a_ranged && !g_dualBlockingActive && !a_pc->IsBlocking();
			g_parryPending = true;
			g_parryAge = 0.0f;
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 200) {
				logger::info("Parry: a press for a bash (R={} L={}, {}, attack state {}, engine blocking {}, a bash runs {})", HandItemName(a_pc->GetEquippedObject(false)), HandItemName(a_pc->GetEquippedObject(true)),
					Offsets::InMidair(a_pc) ? "in the air" : "on the ground", st ? static_cast<int>(st->GetAttackState()) : -1, a_pc->IsBlocking(), g_bashPress.during);
			}
		}

		bool DoBashAction(RE::PlayerCharacter* a_pc, RE::DEFAULT_OBJECT a_action)
		{
			auto* controller = a_pc->GetCharController();
			if (controller && (controller->context.currentState == RE::hkpCharacterStateType::kJumping || controller->context.currentState == RE::hkpCharacterStateType::kInAir)) {
				const ScopedMeleeInput air(*controller);
				return RE::SourceActionMap::DoAction(a_pc, a_action);
			}
			return RE::SourceActionMap::DoAction(a_pc, a_action);
		}

		void UpdateBashPress(RE::PlayerCharacter* pc, RE::ActorState* st, float dt)
		{
			const auto& cfg = GetConfig();
			const bool bashing = BashNow(st);
			const auto state = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
			static int s_logs = 0;
			const auto log = [&] { return cfg.logDiagnostics && s_logs++ < 400; };
			if (bashing) g_bashSeenAt = std::chrono::steady_clock::now();

			static float s_windUp = 0.0f;

			const bool clicked = !RightRangedWeapon(pc) && std::chrono::steady_clock::now() - g_rawAtkDownT < std::chrono::milliseconds(1500);

			static bool s_fell = false;
			s_fell = st && state == RE::ATTACK_STATE_ENUM::kNone && PoseEngine::BashWindsUp() && (s_fell || Offsets::InMidair(pc)) && !RightRangedWeapon(pc) && !st->IsStaggered() &&
				st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal && !Dodge::IsDodging(pc);

			static bool s_swung = false;
			s_swung = st && (g_dualBlockingActive || clicked) && state >= RE::ATTACK_STATE_ENUM::kDraw && state <= RE::ATTACK_STATE_ENUM::kFollowThrough && PoseEngine::BashWindsUp() &&
				(s_swung || PoseEngine::BashWindUpAge() < 0.1f);
			const bool swung = s_swung;
			if ((s_fell || swung || ((g_dualBlockingActive || clicked) && state == RE::ATTACK_STATE_ENUM::kBash)) && !g_rawAtkHeld && PoseEngine::BashWindsUp()) {
				s_windUp += dt;
				if (s_windUp > (s_fell ? 0.03f : 0.06f)) {
					if (s_fell || swung) st->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kBash;
					const bool action = DoBashAction(pc, RE::DEFAULT_OBJECT::kActionRightRelease);
					const bool event = !action && pc->NotifyAnimationGraph("bashRelease");
					if ((s_fell || swung) && !action && !event) st->actorState1.meleeAttackState = state;
					s_windUp = -0.10f;
					if (log()) logger::info("Parry: the button is up in the wind-up, strike released (action {}, event {}){}", action, event, s_fell ? ", the fall had taken the attack state" : swung ? ", the attack state was a swing" : "");
				}
			} else {
				s_windUp = 0.0f;
			}

			static float s_left = 0.0f;
			const bool left = st && state >= RE::ATTACK_STATE_ENUM::kDraw && state <= RE::ATTACK_STATE_ENUM::kFollowThrough && !bashing && !PoseEngine::BashWindsUp() && g_swings.Last().bash &&
				g_dualBlockingActive && pc->IsBlocking();
			s_left = left ? s_left + dt : 0.0f;
			if (s_left > 0.35f) {
				st->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kNone;
				s_left = 0.0f;
				if (log()) logger::info("Parry: attack state {} was left over from the last bash, cleared", static_cast<int>(state));
			}

			if (!g_parryPending) return;
			auto& p = g_bashPress;
			g_parryAge += dt;
			p.wait -= dt;
			p.upFor = (p.ranged ? g_rawBlkHeld : g_rawAtkHeld) ? 0.0f : p.upFor + dt;
			if (p.begun) {
				p.since += dt;
				const bool blow = PoseEngine::BashStrikes() != p.strikes;

				if (blow || bashing || PoseEngine::BashWindsUp() || p.since >= 0.2f) {
					if (blow || p.since >= 0.2f) g_parryPending = false;
					return;
				}
				p.begun = false;
				p.wait = 0.0f;
				if (log()) logger::info("Parry: the graph left the bash {:.2f} s after its start, before the blow", p.since);
			}

			if (p.during && p.tries == 0 && PoseEngine::BashAfterPress()) {
				if (log()) logger::info("Parry: bash started after {:.2f}s (by the game, right behind the one before)", g_parryAge);
				g_parryPending = false;
				return;
			}

			if (!PoseEngine::BashWindsUp()) p.struck = true;
			else if (p.struck) p.over = true;
			if (!bashing) p.over = true;
			if (p.over && bashing) {
				if (log()) logger::info("Parry: bash started after {:.2f}s ({})", g_parryAge, p.tries == 0 ? "by the game" : p.during ? "it waited for the bash before it" : "asked for again");
				p.begun = true;
				p.since = 0.0f;
				p.strikes = PoseEngine::BashStrikes();
				return;
			}
			const bool air = Offsets::InMidair(pc);
			const char* dropped = nullptr;
			if (!cfg.enabled || !st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn || st->IsSwimming() || st->IsStaggered() || st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal ||
				pc->IsOnMount() || pc->IsDead() || pc->IsInKillMove() || Dodge::IsDodging(pc) || (p.ranged ? !RightRangedWeapon(pc) : !BashHands(pc))) {
				dropped = "a stagger, dodge, water or other hands came first";
			} else if (auto* map = RE::ControlMap::GetSingleton(); !map || !map->IsFightingControlsEnabled()) {
				dropped = "controls off";
			} else if (!p.ranged && !g_dualBlockingActive && !BlockButtonHeld()) {
				if (p.swing && p.upFor <= 0.0f) {
					p.why = "Block was let go, the button is held";
				} else {
					dropped = "Block was let go";
					if (p.swing && (bashing || state == RE::ATTACK_STATE_ENUM::kNone) && VpcDecidesHold(pc, false)) {
						dropped = "Block was let go, it is a swing now";
						QueueTap(pc, 0.35f, false, false);
						g_tapRetryFlips = false;
						g_tapRetryAction = RE::DEFAULT_OBJECT::kActionRightAttack;
					}
				}
			} else if (air && !cfg.jumpAttacks) {
				p.why = "attacks in jumps are off";
			} else if (bashing) {
				p.why = "the bash before it still ran";
			} else if (st->IsSprinting()) {
				p.why = "he sprinted";
			} else if (p.ranged && state >= RE::ATTACK_STATE_ENUM::kBowDraw) {
				dropped = "a shot began";
			} else if (p.ranged && state != RE::ATTACK_STATE_ENUM::kNone) {
				p.why = "the last bash was not over";
			} else if (!p.ranged && !(st->actorState2.wantBlocking && pc->IsBlocking())) {
				p.why = "the graph did not block";
			} else if (auto* avo = pc->AsActorValueOwner(); !p.ranged && avo && avo->GetActorValue(RE::ActorValue::kStamina) <= 0.0f) {
				dropped = "no stamina (the game's failed bash)";
			} else if (p.wait <= 0.0f && p.clean && state >= RE::ATTACK_STATE_ENUM::kDraw && state <= RE::ATTACK_STATE_ENUM::kFollowThrough) {
				dropped = "the ask started an attack that is not one of the game's bashes (another mod's)";
			} else if (p.wait <= 0.0f && (g_parryAge >= 0.12f || p.upFor > 0.06f)) {
				++p.tries;
				const bool ok = DoBashAction(pc, p.ranged ? RE::DEFAULT_OBJECT::kActionLeftAttack : RE::DEFAULT_OBJECT::kActionRightAttack);
				if (ok) PoseEngine::NoteBashAsked();
				p.wait = ok ? 0.15f : 0.0f;
				p.clean = ok && state == RE::ATTACK_STATE_ENUM::kNone;
				p.why = ok ? "accepted, but no bash came" : "the game refused it";
				if (ok && log()) logger::info("Parry: bash asked for {:.2f} s after the press, accepted at try {} ({})", g_parryAge, p.tries, air ? "in the air" : "on the ground");
			}

			if (!dropped && g_parryAge > (p.during ? 0.8f : 0.5f)) dropped = p.why;
			if (!dropped) return;
			g_parryPending = false;
			if (log()) {
				logger::info("Parry: NO bash from this press, {:.2f} s: {} ({}, attack state {}, wantBlocking {}, engine blocking {}, {} tries)", g_parryAge, dropped, air ? "in the air" : "on the ground",
					static_cast<int>(state), st ? static_cast<int>(st->actorState2.wantBlocking) : -1, pc->IsBlocking(), p.tries);
			}
		}

		std::optional<RE::DEFAULT_OBJECT> AirTapAction(RE::PlayerCharacter* a_pc, int a_side)
		{
			auto* right = a_pc->GetEquippedObject(false);
			auto* left = a_pc->GetEquippedObject(true);
			if (!ChordBufferedHand(right) || !ChordBufferedHand(left)) return std::nullopt;
			auto isMelee = [](const RE::TESForm* a_item) {
				const auto* w = a_item ? a_item->As<RE::TESObjectWEAP>() : nullptr;
				return w && w->GetWeaponType() != RE::WEAPON_TYPE::kHandToHandMelee;
			};
			if (a_side == 0) {
				if (right && !right->As<RE::TESObjectWEAP>()) return std::nullopt;
				return RE::DEFAULT_OBJECT::kActionRightAttack;
			}
			if (isMelee(left) || (!right && !left)) return RE::DEFAULT_OBJECT::kActionLeftAttack;
			return std::nullopt;
		}

		bool g_bowWaterSwallow{ false };
		bool g_bowWaterStopped{ false };

		bool KeepBowPressFromGame(RE::PlayerCharacter* a_pc, const RE::ButtonEvent* a_ev)
		{
			auto* us = RE::UserEvents::GetSingleton();
			if (!us || !a_ev || a_ev->QUserEvent() != us->rightAttack) return false;
			if (a_ev->IsDown()) {
				const auto& cfg = GetConfig();
				g_bowWaterSwallow = cfg.enabled && cfg.noBowUnderwater && RightRangedWeapon(a_pc) && Water::PlayerSwimming();
				if (g_bowWaterSwallow && cfg.logDiagnostics) logger::info("No bows while swimming: attack press kept from the game");
				return g_bowWaterSwallow;
			}
			if (!g_bowWaterSwallow) return false;
			if (Keys::LetGo(*a_ev)) g_bowWaterSwallow = false;
			return true;
		}

		int AirTapSide(const RE::ButtonEvent* a_ev)
		{
			auto* us = RE::UserEvents::GetSingleton();
			if (!us || !a_ev) return -1;
			const auto& ue = a_ev->QUserEvent();
			return ue == us->rightAttack ? 0 : ue == us->leftAttack ? 1 : -1;
		}

		class ScopedUnderwaterInput
		{
		public:
			ScopedUnderwaterInput(RE::ActorState& state, RE::bhkCharacterController* controller) :
				actorState_(state),
				swimming_(state.actorState1.swimming),
				controller_(controller),
				ctrlState_(controller ? controller->context.currentState : RE::hkpCharacterStateType::kOnGround),
				supported_(controller && controller->flags.any(RE::CHARACTER_FLAGS::kSupport)),
				jumping_(controller && controller->flags.any(RE::CHARACTER_FLAGS::kJumping)),
				swimSurface_(controller && controller->flags.any(RE::CHARACTER_FLAGS::kSwimAtWaterSurface))
			{
				actorState_.actorState1.swimming = 0;
				if (controller_) {
					controller_->context.currentState = RE::hkpCharacterStateType::kOnGround;
					controller_->flags.set(RE::CHARACTER_FLAGS::kSupport);
					controller_->flags.reset(RE::CHARACTER_FLAGS::kJumping);
					controller_->flags.reset(RE::CHARACTER_FLAGS::kSwimAtWaterSurface);
				}
			}

			~ScopedUnderwaterInput()
			{
				actorState_.actorState1.swimming = swimming_;
				if (controller_) {
					controller_->context.currentState = ctrlState_;
					if (!supported_) controller_->flags.reset(RE::CHARACTER_FLAGS::kSupport);
					if (jumping_) controller_->flags.set(RE::CHARACTER_FLAGS::kJumping);
					if (swimSurface_) controller_->flags.set(RE::CHARACTER_FLAGS::kSwimAtWaterSurface);
				}
			}
			ScopedUnderwaterInput(const ScopedUnderwaterInput&) = delete;
			ScopedUnderwaterInput& operator=(const ScopedUnderwaterInput&) = delete;

		private:
			RE::ActorState& actorState_;
			std::uint32_t swimming_;
			RE::bhkCharacterController* controller_;
			RE::hkpCharacterStateType ctrlState_;
			bool supported_;
			bool jumping_;
			bool swimSurface_;
		};

		bool IsUnderwaterCombatActiveForPlayer(RE::PlayerCharacter* pc)
		{
			const auto& cfg = GetConfig();
			if (!cfg.enabled || !cfg.underwaterCombat || GetExternalMods().hasSvimex || !pc || pc->IsDead() || pc->IsOnMount()) {
				return false;
			}
			auto* st = pc->AsActorState();
			return st && st->IsSwimming();
		}

		bool HookedReadyWeaponCanProcess(RE::PlayerInputHandler* self, RE::InputEvent* ev)
		{
			if (auto* pc = RE::PlayerCharacter::GetSingleton(); IsUnderwaterCombatActiveForPlayer(pc)) {
				const ScopedUnderwaterInput uwInput(*pc->AsActorState(), pc->GetCharController());
				return g_origReadyWeaponCanProcess(self, ev);
			}
			return g_origReadyWeaponCanProcess(self, ev);
		}

		bool SheatheKeyInput(RE::PlayerCharacter* a_pc, RE::PlayerInputHandler* a_self, RE::ButtonEvent* a_ev);

		void PassReadyWeapon(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			if (ev && ev->IsDown()) Water::OnCombatInputPressed();
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (ev && IsUnderwaterCombatActiveForPlayer(pc)) {
				const auto state = pc->AsActorState()->GetWeaponState();
				const bool draw = state == RE::WEAPON_STATE::kSheathed || state == RE::WEAPON_STATE::kSheathing ||
					state == RE::WEAPON_STATE::kWantToSheathe;
				if (ev->IsDown()) Water::SetSwimWeaponIntent(draw);
				const ScopedUnderwaterInput uwInput(*pc->AsActorState(), pc->GetCharController());
				g_origReadyWeaponProcess(self, ev, data);
				if (ev->IsDown() && pc->AsActorState()->GetWeaponState() == state) pc->DrawWeaponMagicHands(draw);
				return;
			}
			g_origReadyWeaponProcess(self, ev, data);
		}

		void HookedReadyWeaponProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (SheatheKeyInput(pc, self, ev)) return;
			if (Grip::KeyInput(pc, self, ev)) return;
			PassReadyWeapon(self, ev, data);
		}

		bool HookedAttackBlockCanProcess(RE::PlayerInputHandler* self, RE::InputEvent* ev)
		{
			AttackCompat::NoteInputThread();
			if (auto* pc = RE::PlayerCharacter::GetSingleton(); IsUnderwaterCombatActiveForPlayer(pc)) {
				const ScopedUnderwaterInput uwInput(*pc->AsActorState(), pc->GetCharController());
				return g_origAttackBlockCanProcess(self, ev);
			}
			if (auto* controller = GetAirborneMeleeController(ev ? ev->AsButtonEvent() : nullptr)) {
				const ScopedMeleeInput airborneInput(*controller);
				return g_origAttackBlockCanProcess(self, ev);
			}
			return g_origAttackBlockCanProcess(self, ev);
		}

		struct BlockRelease
		{
			RE::PlayerInputHandler* handler{ nullptr };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			float held{ 0.0f };
			bool downSeen{ false }, pending{ false }, logged{ false };
			std::chrono::steady_clock::time_point at{};
		};
		BlockRelease g_blkRelease;
		bool g_blkReleaseNow{ false };
		std::array<bool, 3> g_physUpProven{ true };
		void HookedAttackBlockProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data);

		int PhysSource(RE::INPUT_DEVICE d)
		{
			return d == RE::INPUT_DEVICE::kKeyboard ? 0 : d == RE::INPUT_DEVICE::kMouse ? 1 : d == RE::INPUT_DEVICE::kGamepad ? 2 : -1;
		}

		std::optional<bool> PhysicalDown(RE::INPUT_DEVICE d, std::uint32_t code)
		{
			if (d == RE::INPUT_DEVICE::kMouse) {
				constexpr int kVk[] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
				if (code >= std::size(kVk)) return std::nullopt;
				return (::GetAsyncKeyState(kVk[code]) & 0x8000) != 0;
			}
			if (d == RE::INPUT_DEVICE::kKeyboard) {
				const UINT scan = (code & 0x80) ? (0xE000u | (code & 0x7F)) : code;
				const UINT vk = ::MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX);
				if (!vk) return std::nullopt;
				return (::GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
			}
			if (d == RE::INPUT_DEVICE::kGamepad) {
				struct Pad { DWORD packet; WORD buttons; BYTE lt, rt; SHORT axes[4]; };
				using GetState = DWORD(WINAPI*)(DWORD, Pad*);
				static const GetState s_get = [] {
					for (const wchar_t* n : { L"xinput1_3.dll", L"xinput1_4.dll", L"xinput9_1_0.dll" }) {
						if (HMODULE m = ::GetModuleHandleW(n)) {
							if (auto* f = ::GetProcAddress(m, "XInputGetState")) return reinterpret_cast<GetState>(f);
						}
					}
					return GetState{};
				}();
				Pad pad{};
				if (!s_get || s_get(0, &pad) != 0) return std::nullopt;
				if (code == 9) return pad.lt > 30;
				if (code == 10) return pad.rt > 30;
				return (pad.buttons & code) != 0;
			}
			return std::nullopt;
		}

		bool GameInFront()
		{
			DWORD pid = 0;
			::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
			return pid == ::GetCurrentProcessId();
		}

		void HandOverBlockRelease(const char* why)
		{
			auto& r = g_blkRelease;
			if (!r.pending) return;
			r.pending = false;
			const float late = std::chrono::duration<float>(std::chrono::steady_clock::now() - r.at).count();
			if (r.logged && GetConfig().logDiagnostics) logger::info("Block release handed over {:.2f} s after the game's ({})", late, why);
			auto* us = RE::UserEvents::GetSingleton();
			auto* controls = RE::PlayerControls::GetSingleton();
			if (!us || !controls || !r.handler) return;
			auto* up = RE::ButtonEvent::Create(r.device, us->leftAttack, r.code, 0.0f, std::max(0.02f, r.held + late));
			if (!up) return;
			g_blkReleaseNow = true;
			HookedAttackBlockProcessButton(r.handler, up, &controls->data);
			g_blkReleaseNow = false;
			up->AsIDEvent()->userEvent = RE::BSFixedString{};
			RE::free(up);
		}

		bool KeepBlockRelease(RE::PlayerCharacter* pc, RE::PlayerInputHandler* self, RE::ButtonEvent* ev)
		{
			auto& r = g_blkRelease;
			if (g_blkReleaseNow) return false;
			if (ev->IsDown()) {
				HandOverBlockRelease("pressed again");
				r = BlockRelease{};
				r.handler = self;
				r.device = ev->GetDevice();
				r.code = ev->GetIDCode();
				return false;
			}
			if (ev->GetDevice() != r.device || ev->GetIDCode() != r.code) return false;
			const auto phys = PhysicalDown(r.device, r.code);
			if (ev->IsHeld()) {
				if (phys.value_or(false)) r.downSeen = true;
				return false;
			}
			if (!Keys::LetGo(*ev)) return false;
			const int src = PhysSource(r.device);
			const bool blocking = g_nativeBlockCancelActive || g_dualBlockingActive || pc->IsBlocking();
			if (GetConfig().logDiagnostics && blocking) {
				logger::info("Block release from the game: held {:.2f} s, device {} button {}, the button itself is {} (down seen={}, source proven={})",
					ev->HeldDuration(), static_cast<int>(r.device), r.code, !phys ? "unknown" : *phys ? "DOWN" : "up", r.downSeen,
					src >= 0 && g_physUpProven[src]);
			}
			if (!blocking || !r.downSeen || !phys.value_or(false) || src < 0 || !g_physUpProven[src] || !GameInFront()) return false;
			r.pending = true;
			r.logged = false;
			r.held = ev->HeldDuration();
			r.at = std::chrono::steady_clock::now();
			return true;
		}

		void PollBlockRelease(RE::PlayerCharacter* pc)
		{
			auto& r = g_blkRelease;
			{
				static bool s_leftWas = false;
				const bool left = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
				if (s_leftWas && !left) g_physUpProven[1] = true;
				s_leftWas = left;
			}
			if (r.device == RE::INPUT_DEVICE::kGamepad && !r.pending && !g_rawBlkHeld) return;
			const auto phys = r.handler ? PhysicalDown(r.device, r.code) : std::optional<bool>{};
			static bool s_was = false;
			static RE::INPUT_DEVICE s_dev{};
			static std::uint32_t s_code = 0;
			const bool now = phys.value_or(false);
			if (s_dev == r.device && s_code == r.code && s_was && phys && !now) {
				if (const int src = PhysSource(r.device); src >= 0) g_physUpProven[src] = true;
			}
			s_was = now;
			s_dev = r.device;
			s_code = r.code;
			if (!r.pending) return;
			auto* st = pc->AsActorState();
			if (!now || !GameInFront() || !st || !st->IsWeaponDrawn() || pc->IsDead()) {
				HandOverBlockRelease(!now ? "the button came up" : "block not possible any more");
				return;
			}
			g_rawBlkSeenT = std::chrono::steady_clock::now();
			g_spellGuard.seen[1] = g_rawBlkSeenT;
			const bool guardOver = (g_spellGuard.keep[1] && !g_spellGuard.up) || MountedBlock::HasPress();
			if (!guardOver && !st->actorState2.wantBlocking && !st->IsStaggered() && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone) st->actorState2.wantBlocking = 1;
			if (!r.logged && g_rawBlkSeenT - r.at > std::chrono::milliseconds(60)) {
				r.logged = true;
				if (GetConfig().logDiagnostics) logger::info("Block release ignored: the button is still down, the block goes on");
			}
		}

		struct BowCancel
		{
			enum class Block : std::uint8_t { kGame, kZoom, kOurs };
			using Clock = std::chrono::steady_clock;

			RE::PlayerInputHandler* handler{ nullptr };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			float held{ 0.0f };
			bool attackDown{ false };

			Block block{ Block::kGame };
			bool wanted{ false };

			bool active{ false };
			bool keptUp{ false };
			bool arrow{ false };
			bool string{ false };
			bool nock{ false };
			bool crossbow{ false };
			bool noRedraw{ false };
			bool swallow{ false };
			int redraws{ 0 };
			int stops{ 0 };
			float next{ 0.0f };
			Clock::time_point at{};
			PoseEngine::BowLowerTimes times{};
		};
		BowCancel g_bowCancel;
		bool BowAttackDown()
		{
			return g_bowCancel.attackDown;
		}

		constexpr float kBowCancelQuiet = 0.30f;
		bool g_bowCancelSending{ false };

		RE::TESObjectWEAP* HeldBow(RE::PlayerCharacter* a_pc)
		{
			auto* w = RightRangedWeapon(a_pc);
			return w && w->IsBow() ? w : nullptr;
		}

		bool InBowDraw(RE::PlayerCharacter* a_pc)
		{
			auto* st = a_pc ? a_pc->AsActorState() : nullptr;
			if (!st || !st->IsWeaponDrawn() || a_pc->IsDead() || !HeldBow(a_pc)) return false;
			const auto s = st->GetAttackState();
			return s >= RE::ATTACK_STATE_ENUM::kBowDraw && s <= RE::ATTACK_STATE_ENUM::kBowDrawn;
		}

		bool InCrossbowAim(RE::PlayerCharacter* a_pc)
		{
			auto* st = a_pc ? a_pc->AsActorState() : nullptr;
			auto* w = RightRangedWeapon(a_pc);
			if (!st || !w || !w->IsCrossbow() || !st->IsWeaponDrawn() || a_pc->IsDead()) return false;
			const auto s = st->GetAttackState();
			return s >= RE::ATTACK_STATE_ENUM::kBowDraw && s <= RE::ATTACK_STATE_ENUM::kBowDrawn;
		}

		bool StillDrawing(RE::PlayerCharacter* a_pc)
		{
			return g_bowCancel.active && g_bowCancel.crossbow ? InCrossbowAim(a_pc) : InBowDraw(a_pc);
		}

		float BowZoomValue(RE::PlayerCharacter* a_pc)
		{
			float v = 0.0f;
			if (auto* bow = HeldBow(a_pc)) RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINT::kModBowZoom, a_pc, bow, &v);
			return v;
		}

		bool ResetBowString(RE::PlayerCharacter* a_pc)
		{
			bool any = false;
			for (const bool first : { false, true }) {
				const auto& biped = a_pc->GetBiped(first);
				if (!biped) continue;
				for (auto& o : biped->objects) {
					if (o.weaponManager && o.item && o.item->Is(RE::FormType::Weapon)) any |= o.weaponManager->NotifyAnimationGraph("bowReset");
				}
			}
			return any;
		}

		std::atomic_bool g_keepArrow{ false };
		using FnDetachArrow = void (*)(RE::PlayerCharacter*, const RE::BSTSmartPointer<RE::BipedAnim>&);
		FnDetachArrow g_origDetachArrow{ nullptr };

		void HookedDetachArrow(RE::PlayerCharacter* a_pc, const RE::BSTSmartPointer<RE::BipedAnim>& a_biped)
		{
			if (!g_keepArrow.load()) return g_origDetachArrow(a_pc, a_biped);
			static std::atomic_int s_logged{ 0 };
			if (GetConfig().logDiagnostics && s_logged.fetch_add(1) < 20) logger::info("Bow draw cancel: the arrow stays in the hand until it is in the quiver");
		}

		void TakeArrowAway(RE::PlayerCharacter* a_pc)
		{
			g_keepArrow = false;
			if (const auto& biped = a_pc->GetBiped()) a_pc->DetachArrow(biped);
		}

		void TrackBowString(RE::PlayerCharacter* a_pc, bool a_on)
		{
			const RE::BShkbAnimationGraph* graphs[2]{};
			for (const bool first : { false, true }) {
				if (!a_on) break;
				const auto& biped = a_pc->GetBiped(first);
				if (!biped) continue;
				for (auto& o : biped->objects) {
					auto* w = o.weaponManager && o.item ? o.item->As<RE::TESObjectWEAP>() : nullptr;
					auto* m = w && w->IsBow() ? o.weaponManager->animationGraphManager.get() : nullptr;
					if (m && !m->graphs.empty()) graphs[first ? 1 : 0] = m->graphs[0].get();
				}
			}
			PoseEngine::TrackBowString(graphs[0], graphs[1]);
		}

		void PlayBowNock(RE::PlayerCharacter* a_pc)
		{
			auto* dh = RE::TESDataHandler::GetSingleton();
			auto* am = RE::BSAudioManager::GetSingleton();
			auto* sndr = dh && am ? dh->LookupForm<RE::BGSSoundDescriptorForm>(0x03E7B4, "Skyrim.esm") : nullptr;
			if (!sndr) return;
			RE::BSSoundHandle snd;
			am->GetSoundHandle(snd, sndr->soundDescriptor);
			snd.SetPosition(a_pc->GetPosition());
			snd.Play();
		}

		void SendAttackButton(bool a_down)
		{
			auto& b = g_bowCancel;
			auto* us = RE::UserEvents::GetSingleton();
			auto* controls = RE::PlayerControls::GetSingleton();
			if (!us || !controls || !b.handler) return;
			auto* ev = RE::ButtonEvent::Create(b.device, us->rightAttack, b.code, a_down ? 1.0f : 0.0f, a_down ? 0.0f : std::max(0.02f, b.held));
			if (!ev) return;
			g_bowCancelSending = true;
			HookedAttackBlockProcessButton(b.handler, ev, &controls->data);
			g_bowCancelSending = false;
			ev->AsIDEvent()->userEvent = RE::BSFixedString{};
			RE::free(ev);
		}

		bool SendButton(bool a_left, bool a_down, float a_held, RE::INPUT_DEVICE a_device, std::uint32_t a_code, Made a_made, bool a_game = false)
		{
			auto* us = RE::UserEvents::GetSingleton();
			auto* controls = RE::PlayerControls::GetSingleton();
			auto* handler = controls ? reinterpret_cast<RE::PlayerInputHandler*>(controls->attackBlockHandler) : nullptr;
			if (!us || !handler) return false;
			auto* ev = RE::ButtonEvent::Create(a_device, a_left ? us->leftAttack : us->rightAttack, a_code, a_down ? 1.0f : 0.0f, a_down ? a_held : std::max(0.02f, a_held));
			if (!ev) return false;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			const auto* st = pc ? pc->AsActorState() : nullptr;

			const bool ask = a_down && a_held == 0.0f && st && !st->IsSwimming() && !Offsets::InMidair(pc);
			const bool ok = !ask || g_origAttackBlockCanProcess(handler, ev);
			if (ok) {
				const auto was = std::exchange(g_made, a_made);
				if (a_game) g_origAttackBlockProcess(handler, ev, &controls->data);
				else HookedAttackBlockProcessButton(handler, ev, &controls->data);
				g_made = was;
			}
			ev->AsIDEvent()->userEvent = RE::BSFixedString{};
			RE::free(ev);
			return ok;
		}

		void EndLostButtons(RE::PlayerCharacter* pc)
		{
			for (int i = 0; i < 2; ++i) {
				const auto bit = static_cast<std::uint8_t>(1u << i);
				auto& b = g_attackBehind[i];
				if (!(g_attackButtons & bit)) {
					b.quiet = 0;
					continue;
				}
				if (++b.quiet <= 3 || std::chrono::steady_clock::now() - b.seen < std::chrono::milliseconds(150)) continue;
				if (GameInFront() && PhysicalDown(b.device, b.code).value_or(false)) continue;
				g_attackButtons &= ~bit;
				if (EndsHold(g_attackButtons)) RequestHoldRelease();
				const auto* item = pc->GetEquippedObject(i == 1);
				const auto* weapon = item ? item->As<RE::TESObjectWEAP>() : nullptr;
				const bool guard = i == 1 && (g_dualBlockingActive || pc->IsBlocking() || g_spellGuard.up);
				const bool theirs = !guard && (RightRangedWeapon(pc) || (weapon && weapon->IsStaff()) || (item && (item->Is(RE::FormType::Spell) || item->Is(RE::FormType::Scroll))));
				if (GetConfig().logDiagnostics) logger::info("{} button: no report for {} pictures and not down any more, {}", i ? "Block" : "Attack", b.quiet, theirs ? "left to the game" : "let go");
				if (theirs) {
					(i ? g_rawBlkHeld : g_rawAtkHeld) = false;
				} else {
					g_lostNow = true;
					SendButton(i == 1, false, b.held, b.device, b.code, Made::kNo);
					g_lostNow = false;
				}
			}
		}

		void LogBowPlace(RE::PlayerCharacter* a_pc, const char* a_when)
		{
			static int s_logged = 0;
			if (!GetConfig().logDiagnostics || s_logged >= 120) return;
			++s_logged;
			const auto* st = a_pc->AsActorState();
			logger::info("Bow draw cancel, {}: bow {}; swimming {}, sprinting {}, weapon state {}", a_when, Water::DescribeBowPlace(a_pc),
				st && st->IsSwimming(), st && st->IsSprinting(), st ? static_cast<int>(st->GetWeaponState()) : -1);
		}

		void StartBowCancel(RE::PlayerCharacter* a_pc)
		{
			auto& b = g_bowCancel;
			auto* st = a_pc->AsActorState();
			const auto state = st->GetAttackState();
			g_parryPending = false;
			b.active = true;
			b.wanted = false;
			b.crossbow = b.noRedraw = b.swallow = false;
			b.arrow = state >= RE::ATTACK_STATE_ENUM::kBowAttached;
			g_keepArrow = b.arrow;
			b.string = true;
			b.nock = false;
			b.redraws = b.stops = 0;
			b.next = 0.0f;
			b.at = BowCancel::Clock::now();
			b.times = PoseEngine::StartBowLower(state == RE::ATTACK_STATE_ENUM::kBowDrawn, st->IsSneaking(), a_pc->IsOnMount());
			const bool ok = a_pc->NotifyAnimationGraph("attackStop");
			LogBowPlace(a_pc, "start");
			if (GetConfig().logDiagnostics) {
				logger::info("Bow draw cancelled: attack state {}, draw at {:.2f} s, attackStop accepted={}, Attack {}; string back at {:.2f} s, arrow away at {:.2f} s, lowered at {:.2f} s",
					static_cast<int>(state), b.times.drawnTo, ok, b.attackDown ? "still held" : "not held", b.times.string, b.times.arrow, b.times.length);
			}
		}

		void StartCrossbowLower(RE::PlayerCharacter* a_pc)
		{
			auto& b = g_bowCancel;
			const auto state = a_pc->AsActorState()->GetAttackState();
			b.active = b.crossbow = true;
			b.wanted = b.swallow = false;
			b.arrow = b.string = b.nock = false;
			g_keepArrow = false;
			b.redraws = b.stops = 0;
			b.next = 0.0f;
			b.at = BowCancel::Clock::now();
			b.times = {};
			b.times.length = 0.30f;
			PoseEngine::RequestHoldLower(b.times.length);
			const bool ok = a_pc->NotifyAnimationGraph("attackStop");
			if (GetConfig().logDiagnostics) {
				logger::info("Crossbow lowered: attack state {}, attackStop accepted={}, Attack {}", static_cast<int>(state), ok, b.attackDown ? "still held" : "not held");
			}
		}

		void FinishBowCancelProps(RE::PlayerCharacter* a_pc)
		{
			auto& b = g_bowCancel;
			if (b.string) ResetBowString(a_pc);
			if (b.arrow) TakeArrowAway(a_pc);
			g_keepArrow = false;
			b.string = b.arrow = false;
		}

		void AfterDrawStopped(RE::PlayerCharacter* a_pc, bool a_wasDrawing)
		{
			if (!a_wasDrawing || !a_pc) return;
			const bool string = ResetBowString(a_pc);
			TakeArrowAway(a_pc);
			if (GetConfig().logDiagnostics) logger::info("Bow draw ended by another move: arrow taken away, string reset accepted={}", string);
		}

		bool BowCancelInput(RE::PlayerCharacter* a_pc, RE::PlayerInputHandler* a_self, RE::ButtonEvent* a_ev)
		{
			auto* us = RE::UserEvents::GetSingleton();
			if (!us || g_bowCancelSending) return false;
			auto& b = g_bowCancel;
			const auto& ue = a_ev->QUserEvent();
			if (ue == us->rightAttack) {
				if (a_ev->IsDown()) {
					b.handler = a_self;
					b.device = a_ev->GetDevice();
					b.code = a_ev->GetIDCode();
					b.held = 0.0f;
					b.attackDown = true;
					b.swallow = false;
					if (!b.active) return false;
					b.keptUp = false;
					b.noRedraw = false;
					if (StillDrawing(a_pc)) return true;

					FinishBowCancelProps(a_pc);
					b.nock = !b.crossbow && PoseEngine::EndBowLower(true) > 0.02f;
					b.active = false;
					if (GetConfig().logDiagnostics) logger::info("Bow draw cancel: Attack pressed again, new draw");
					return false;
				}
				b.handler = a_self;
				b.device = a_ev->GetDevice();
				b.code = a_ev->GetIDCode();
				b.held = a_ev->HeldDuration();
				b.attackDown = !Keys::LetGo(*a_ev);
				if (b.swallow) {
					if (Keys::LetGo(*a_ev)) b.swallow = false;
					return true;
				}
				if (!b.active) return false;
				if (Keys::LetGo(*a_ev)) {
					b.keptUp = true;
					g_rawAtkHeld = false;
					if (b.redraws > 0 && InBowDraw(a_pc)) StartBowCancel(a_pc);
				}
				return true;
			}
			if (ue != us->leftAttack) return false;
			if (a_ev->IsDown()) {
				b.block = BowCancel::Block::kGame;
				const auto& cfg = GetConfig();
				if (!cfg.bowDrawCancel) return false;
				if (b.active && !(b.redraws > 0 && InBowDraw(a_pc))) {
					b.block = BowCancel::Block::kOurs;
					return true;
				}
				if (!InBowDraw(a_pc)) return false;
				if (const float zoom = BowZoomValue(a_pc); zoom > 0.0f) {
					b.block = BowCancel::Block::kZoom;
					return false;
				}
				b.block = BowCancel::Block::kOurs;
				StartBowCancel(a_pc);
				return true;
			}
			if (b.block == BowCancel::Block::kZoom) {
				if (Keys::LetGo(*a_ev)) {
					b.block = BowCancel::Block::kGame;
					b.wanted = a_ev->HeldDuration() < 0.25f;
				}
				return false;
			}
			if (b.block != BowCancel::Block::kOurs) return false;
			if (Keys::LetGo(*a_ev)) b.block = BowCancel::Block::kGame;
			return true;
		}

		void UpdateBowCancel(RE::PlayerCharacter* a_pc)
		{
			auto& b = g_bowCancel;
			if (b.wanted) {
				b.wanted = false;
				if (GetConfig().enabled && GetConfig().bowDrawCancel && (!b.active || b.redraws > 0) && InBowDraw(a_pc)) StartBowCancel(a_pc);
			}
			bool drawing = StillDrawing(a_pc);
			TrackBowString(a_pc, drawing || b.active);
			const float since = std::chrono::duration<float>(BowCancel::Clock::now() - b.at).count();
			if (b.nock && drawing && (!b.active || b.redraws > 0)) {
				b.nock = false;
				PlayBowNock(a_pc);
			} else if (since > 3.0f) {
				b.nock = false;
			}
			if (!b.active) return;
			auto* st = a_pc->AsActorState();
			const float el = since;
			const auto state = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
			const bool log = GetConfig().logDiagnostics;

			if (b.redraws == 0 && drawing && el > 0.05f && el >= b.next) {
				b.next = el + 0.05f;
				const bool ok = a_pc->NotifyAnimationGraph("attackStop");
				if (++b.stops >= 4) {
					st->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kNone;
					EmitPlayerGraphEvent(a_pc, "attackStop");
				}
				drawing = StillDrawing(a_pc);
				if (log) logger::info("Bow draw cancel: attack state still {} after {:.2f} s, attackStop again (accepted={})", static_cast<int>(state), el, ok);
			}
			if (b.string && el >= b.times.string) {
				b.string = false;
				const bool ok = ResetBowString(a_pc);
				if (log) logger::info("Bow draw cancel: string reset accepted={}", ok);
			}
			if (b.arrow && el >= b.times.arrow) {
				b.arrow = false;
				TakeArrowAway(a_pc);
				LogBowPlace(a_pc, "arrow away");
			}
			if (b.keptUp && !drawing && el > kBowCancelQuiet) {
				b.keptUp = false;
				SendAttackButton(false);
			}
			auto* ranged = RightRangedWeapon(a_pc);
			const bool usable = GetConfig().enabled && st && st->IsWeaponDrawn() && ranged && ranged->IsCrossbow() == b.crossbow && !a_pc->IsDead();
			const auto finish = [&](const char* why) {
				FinishBowCancelProps(a_pc);
				const bool stillHeld = b.noRedraw && b.attackDown;
				if (b.keptUp || stillHeld) SendAttackButton(false);
				if (stillHeld) b.swallow = true;
				b.keptUp = false;
				if (!b.crossbow) LogBowPlace(a_pc, "over");
				b.active = b.noRedraw = b.crossbow = false;
				if (log) logger::info("Bow draw cancel over after {:.2f} s: {}", el, why);
			};
			if (!usable) {
				if (!b.crossbow) PoseEngine::EndBowLower();
				finish("no bow in hand any more");
				return;
			}
			if (!b.attackDown || b.noRedraw) {
				if (el >= std::max(b.times.length, kBowCancelQuiet + 0.05f) && !(b.noRedraw && b.attackDown && drawing)) finish("stays lowered");
				return;
			}
			const float grace = std::max({ GetConfig().bowCancelGrace, b.times.arrow + 0.02f, kBowCancelQuiet });
			if (b.redraws > 0) {
				if (drawing) {
					if (state != RE::ATTACK_STATE_ENUM::kBowDraw) finish("Attack was still held, next arrow in the hand");
				} else if (el >= b.next) {
					if (b.redraws >= 12) {
						finish("Attack was still held, but the game refused the next draw");
					} else {
						b.next = el + 0.10f;
						++b.redraws;
						SendAttackButton(true);
					}
				}
				return;
			}
			if (el < grace || drawing || b.block == BowCancel::Block::kOurs) return;
			FinishBowCancelProps(a_pc);
			b.nock = PoseEngine::EndBowLower(true) > 0.02f;
			b.redraws = 1;
			b.next = el + 0.15f;
			SendAttackButton(false);
			SendAttackButton(true);
		}

		void ResetBowCancel()
		{
			auto& b = g_bowCancel;
			if (b.active) {
				if (auto* pc = RE::PlayerCharacter::GetSingleton(); pc && pc->Get3D()) FinishBowCancelProps(pc);
				if (!b.crossbow) PoseEngine::EndBowLower();
			}
			g_keepArrow = false;
			const bool swallow = b.swallow || (b.active && b.noRedraw && b.attackDown);
			b = {};
			b.swallow = swallow;
		}

		constexpr float kSheatheHold = 0.30f;
		constexpr float kHoldLower = 0.30f;
		struct SheatheKey
		{
			using Clock = std::chrono::steady_clock;

			bool active{ false };
			bool ranged{ false };
			bool settled{ false };
			int stops{ 0 };
			RE::PlayerInputHandler* handler{ nullptr };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			Clock::time_point at{}, seen{};
		};
		SheatheKey g_sheathe;
		bool g_holdLowered{ false };

		bool MeleeHoldRunning(RE::PlayerCharacter* a_pc)
		{
			auto* st = a_pc ? a_pc->AsActorState() : nullptr;
			if (!st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn || a_pc->IsDead() || a_pc->IsInKillMove() || g_dualBlockingActive || IsReleasingHold()) return false;
			if (IsHoldingAttack()) return true;
			if (g_lhHoldStage > 0) return true;
			const auto c = g_dualChord.stage;
			const bool pending = (g_atkPending && g_rawAtkHeld) || (g_latkPending && g_rawBlkHeld) || c == DualChord::Stage::kWait || c == DualChord::Stage::kPower;
			return pending && !IsPlayerMeleeAttacking(a_pc);
		}

		void LowerHeldAttack(RE::PlayerCharacter* a_pc)
		{
			const auto& cfg = GetConfig();
			auto* st = a_pc->AsActorState();
			const bool wasHold = g_holdStarted.load();
			const bool running = wasHold || IsPlayerMeleeAttacking(a_pc);
			const auto keep = [](bool a_held, bool a_native, std::uint8_t a_bit) {
				if (!a_held || ((g_chordButtons | g_chordHeldOnly) & a_bit)) return;
				(a_native ? g_chordHeldOnly : g_chordButtons) |= a_bit;
			};
			keep(g_rawAtkHeld, g_atkNative, 1);
			keep(g_rawBlkHeld, g_blkNative, 2);
			g_holdStarted.store(false);
			g_releasing.store(false);
			g_releaseRequested = false;
			g_atkPending = g_atkPower = g_rDecide = g_rUseLeft = false;
			g_latkPending = g_latkPower = g_lDecide = false;
			g_blkPending = g_blkDeferred = false;
			g_tapRetry = g_chordRetry = 0.0f;
			g_tapRetryFlips = g_fistPair = g_tapPending = g_parryPending = false;
			g_powerPress = {};
			g_powerReceipt = {};
			g_swings.Reset();
			g_lhHoldStage = 0;
			g_dualChord.stage = DualChord::Stage::kNone;
			if (!running) {
				if (cfg.logDiagnostics) logger::info("Sheathe key: the attack press is dropped before anything started");
				return;
			}
			g_holdLowered = true;
			st->actorState2.wantBlocking = 0;
			SetAllGraphsInt(a_pc, "iWantBlock", 0);
			PoseEngine::RequestHoldLower(kHoldLower);

			bool animDriven = false;
			a_pc->GetGraphVariableBool("bAnimationDriven", animDriven);
			const int prev = static_cast<int>(st->GetAttackState());
			const bool power = (animDriven || wasHold) && a_pc->NotifyAnimationGraph("PowerAttackStop");
			const bool stop = a_pc->NotifyAnimationGraph("attackStop");
			st->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kNone;
			EmitPlayerGraphEvent(a_pc, "attackStop");
			if (cfg.logDiagnostics) {
				logger::info("Sheathe key: held attack lowered (attack state {}, hold={}, animDriven={}, PowerAttackStop={}, attackStop={}, buttons kept back {:#x})",
					prev, wasHold, animDriven, power, stop, static_cast<unsigned>(g_chordButtons | g_chordHeldOnly));
			}
		}

		bool SheatheKeyInput(RE::PlayerCharacter* a_pc, RE::PlayerInputHandler* a_self, RE::ButtonEvent* a_ev)
		{
			auto& s = g_sheathe;
			if (!a_pc || !a_ev) return false;
			const auto now = SheatheKey::Clock::now();
			if (a_ev->IsDown()) {
				s = {};
				if (!GetConfig().enabled || !GetConfig().sheatheCancelsHold) return false;
				const bool bow = InBowDraw(a_pc), crossbow = InCrossbowAim(a_pc);
				if (!bow && !crossbow && !MeleeHoldRunning(a_pc)) return false;
				if (bow) {
					StartBowCancel(a_pc);
				} else if (crossbow) {
					StartCrossbowLower(a_pc);
				} else if (Grip::KeyInput(a_pc, a_self, a_ev, true)) {
					s.at = now;
					return true;
				} else {
					LowerHeldAttack(a_pc);
				}
				if (bow || crossbow) g_bowCancel.noRedraw = true;
				s.active = true;
				s.ranged = bow || crossbow;
				s.handler = a_self;
				s.device = a_ev->GetDevice();
				s.code = a_ev->GetIDCode();
				s.at = s.seen = now;
				if (GetConfig().logDiagnostics) logger::info("Sheathe key: press taken, it ends the held attack or the drawn bow");
				return true;
			}
			if (!s.active || a_ev->GetDevice() != s.device || a_ev->GetIDCode() != s.code) return false;
			s.seen = now;
			if (Keys::LetGo(*a_ev)) {
				if (!s.settled && GetConfig().logDiagnostics) logger::info("Sheathe key: up after {:.2f} s, the weapon stays out", std::chrono::duration<float>(now - s.at).count());
				s.settled = true;
				if (s.ranged) s.active = false;
			}
			return true;
		}

		void SendReadyWeaponPress(RE::PlayerInputHandler* a_handler, RE::INPUT_DEVICE a_device, std::uint32_t a_code)
		{
			auto* us = RE::UserEvents::GetSingleton();
			auto* controls = RE::PlayerControls::GetSingleton();
			if (!us || !controls || !a_handler) return;
			for (const bool down : { true, false }) {
				auto* ev = RE::ButtonEvent::Create(a_device, us->readyWeapon, a_code, down ? 1.0f : 0.0f, down ? 0.0f : 0.02f);
				if (!ev) break;
				PassReadyWeapon(a_handler, ev, &controls->data);
				ev->AsIDEvent()->userEvent = RE::BSFixedString{};
				RE::free(ev);
			}
		}

		void SendReadyWeapon(RE::PlayerCharacter* a_pc)
		{
			auto& s = g_sheathe;
			if (!RE::UserEvents::GetSingleton() || !RE::PlayerControls::GetSingleton() || !s.handler) return;
			SendReadyWeaponPress(s.handler, s.device, s.code);
			const bool direct = a_pc->AsActorState()->GetWeaponState() == RE::WEAPON_STATE::kDrawn;
			if (direct) a_pc->DrawWeaponMagicHands(false);
			if (GetConfig().logDiagnostics) {
				logger::info("Sheathe key: still down after {:.2f} s, weapon sheathed{}", std::chrono::duration<float>(SheatheKey::Clock::now() - s.at).count(),
					direct ? " (the game's handler did nothing, asked directly)" : "");
			}
		}

		void UpdateSheatheKey(RE::PlayerCharacter* a_pc, float a_dt)
		{
			auto& s = g_sheathe;
			if (!s.active) return;
			const auto now = SheatheKey::Clock::now();
			const float el = std::chrono::duration<float>(now - s.at).count();
			auto* st = a_pc->AsActorState();
			const bool pressedAgain = s.ranged ? (g_bowCancel.active && !g_bowCancel.noRedraw) || (!g_bowCancel.active && StillDrawing(a_pc)) :
				g_rawAtkDownT > s.at || g_rawBlkDownT > s.at || g_lmbDownT > s.at;
			bool attacking = false;
			a_pc->GetGraphVariableBool("IsAttacking", attacking);

			if (!s.ranged && !pressedAgain && attacking && s.stops < 3 && el > 0.35f + 0.10f * static_cast<float>(s.stops)) {
				++s.stops;
				const bool ok = a_pc->NotifyAnimationGraph("attackStop");
				if (GetConfig().logDiagnostics) logger::info("Sheathe key: graph still attacking after {:.2f} s, attackStop again (accepted={})", el, ok);
			}
			if (now - s.seen > std::chrono::milliseconds(250) && !s.settled) s.settled = true;
			if (pressedAgain || !st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn || a_pc->IsDead()) s.settled = true;
			if (s.settled) {
				if (el > 0.8f && now - s.seen > std::chrono::milliseconds(250)) s.active = false;
				return;
			}
			if (!HeldEventFresh(s.seen, a_dt)) return;
			if (el < kSheatheHold || (s.ranged ? g_bowCancel.active : el < kHoldLower || (attacking && el < 0.8f))) return;
			auto* cmap = RE::ControlMap::GetSingleton();
			if (!cmap || !cmap->IsFightingControlsEnabled()) return;
			s.settled = true;
			SendReadyWeapon(a_pc);
		}

		int SpellGuardHands(RE::PlayerCharacter* pc)
		{
			bool rMe = false, rSp = false, lMe = false, lSp = false;
			IsHandWeaponOrH2H(pc->GetEquippedObject(false), rMe, rSp);
			IsHandWeaponOrH2H(pc->GetEquippedObject(true), lMe, lSp);
			return rMe && lSp ? 1 : rSp && lMe ? 2 : 0;
		}

		bool MagicHand(const RE::TESForm* a_item)
		{
			const auto* weapon = a_item ? a_item->As<RE::TESObjectWEAP>() : nullptr;
			return a_item && (a_item->Is(RE::FormType::Spell, RE::FormType::Scroll) || (weapon && weapon->IsStaff()));
		}

		bool LeftWeaponBesideMagic(RE::PlayerCharacter* pc)
		{
			bool me = false, sp = false;
			IsHandWeaponOrH2H(pc->GetEquippedObject(true), me, sp);
			return me && MagicHand(pc->GetEquippedObject(false));
		}

		const char* SpellGuardStop(RE::PlayerCharacter* pc, bool a_start)
		{
			const auto& cfg = GetConfig();
			auto* st = pc->AsActorState();
			if (!cfg.enabled || (!cfg.spellBlock && !g_spellGuard.key)) return "turned off";
			if (!st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn) return "not drawn";
			if (pc->IsOnMount()) return "riding";
			if (st->IsSwimming()) return "swimming";
			if (pc->IsDead() || pc->IsInKillMove() || st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal || st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) return "down or busy";
			if (auto* mc = RE::MenuControls::GetSingleton(); mc && mc->InBeastForm()) return "beast form";
			if (auto* map = RE::ControlMap::GetSingleton(); !map || !map->IsFightingControlsEnabled()) return "controls off";
			if (a_start && (Offsets::InMidair(pc) || Dodge::IsDodging(pc) || st->IsStaggered())) return "in the air, dodging or staggered";
			return nullptr;
		}

		bool ConcentrationInHand(RE::PlayerCharacter* pc, bool a_left)
		{
			auto* obj = pc->GetEquippedObject(a_left);
			auto* spell = obj ? obj->As<RE::SpellItem>() : nullptr;
			return spell && spell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;
		}

		void RaiseSpellGuard(RE::PlayerCharacter* pc, int a_hands)
		{
			auto& s = g_spellGuard;
			const auto now = SpellGuard::Clock::now();
			const float held = std::chrono::duration<float>(now - s.at).count();
			s.left = a_hands == 2;
			s.wait = false;
			s.native[0] = g_atkNative;
			s.native[1] = g_blkNative;
			s.keep[0] = !s.key || g_rawAtkHeld;
			s.keep[1] = !s.key || g_rawBlkHeld;

			auto* caster = pc->GetMagicCaster(s.left ? RE::MagicSystem::CastingSource::kRightHand : RE::MagicSystem::CastingSource::kLeftHand);
			const auto was = caster ? caster->state.get() : RE::MagicCaster::State::kNone;
			if (caster && was != RE::MagicCaster::State::kNone) caster->InterruptCast(false);
			for (const bool left : { false, true }) {
				if (s.key && RealDown(left) && std::exchange(s.native[left], false)) SendButton(left, false, 0.1f, g_real[left].device, g_real[left].code, Made::kKey, true);
			}

			float back = 0.0f;
			if (auto* avo = pc->AsActorValueOwner(); avo && !s.late && s.magicka >= 0.0f && ConcentrationInHand(pc, !s.left)) {
				back = std::max(0.0f, s.magicka - avo->GetActorValue(RE::ActorValue::kMagicka));
				if (back > 0.0f) avo->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kMagicka, back);
			}
			auto* st = pc->AsActorState();
			const int attack = st ? static_cast<int>(st->GetAttackState()) : -1;
			const bool hold = g_holdStarted.load();
			s.up = true;
			s.at = now;
			s.unseen = 0.0f;
			s.retry = 0.05f;
			s.tries = 0;
			s.checked = false;
			g_leftSpellGuard.store(s.left);
			if (s.left && st && st->IsSprinting()) RE::SourceActionMap::DoAction(pc, RE::DEFAULT_OBJECT::kActionSprintStop);
			SetDualBlockState(pc, true);
			g_swallowAtkUntilUp = g_swallowAtkPassUp = false;
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 100) {
				logger::info("Spell and weapon: guard up, weapon {} ({}), both held {:.2f} s, second press {}; {} hand cast dropped from state {}, magicka given back {:.1f}; attack state {}, held attack {}",
					s.left ? "left" : "right", HandItemName(pc->GetEquippedObject(s.left)), held, s.late ? "later" : "together", s.left ? "right" : "left",
					static_cast<int>(was), back, attack, hold);
			}
		}

		void LowerSpellGuard(RE::PlayerCharacter* pc, const char* a_why)
		{
			auto& s = g_spellGuard;
			if (!s.up) return;
			s.up = false;
			SetDualBlockState(pc, false);
			g_leftSpellGuard.store(false);
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 100) {
				logger::info("Spell and weapon: guard down after {:.2f} s ({})", std::chrono::duration<float>(SpellGuard::Clock::now() - s.at).count(), a_why);
			}
		}

		bool SpellGuardInput(RE::PlayerCharacter* pc, const RE::ButtonEvent* ev, bool a_attack, bool a_block, bool a_together)
		{
			if (!a_attack && !a_block) return false;
			auto& s = g_spellGuard;
			const int me = a_attack ? 0 : 1, other = 1 - me;
			const auto now = SpellGuard::Clock::now();
			s.seen[me] = now;
			if (s.key && s.up) {
				if (ev->IsDown()) {
					s.keep[me] = !a_attack || s.left;
					s.native[me] = false;
				} else if (Keys::LetGo(*ev)) {
					return std::exchange(s.keep[me], false) && !s.native[me];
				}
				return s.keep[me];
			}
			if (ev->IsDown()) {
				s.keep[me] = false;
				if (s.up) LowerSpellGuard(pc, "a button came up unseen");
				s.wait = false;
				const int hands = GetConfig().spellBlock && !CustomKeys::Set(CustomKeys::Action::kBlock, ev->GetDevice()) ? SpellGuardHands(pc) : 0;
				if (!hands) return false;
				if (me == (hands == 1 ? 1 : 0)) {
					auto* avo = pc->AsActorValueOwner();
					s.magicka = avo ? avo->GetActorValue(RE::ActorValue::kMagicka) : -1.0f;
				}
				if (a_attack ? g_rawBlkHeld : g_rawAtkHeld) {
					s.wait = true;
					s.late = !a_together && !s.keep[other];
					s.at = now;
				}
				return false;
			}
			if (Keys::LetGo(*ev)) {
				const bool kept = std::exchange(s.keep[me], false);
				s.wait = false;
				if (s.up) LowerSpellGuard(pc, a_attack ? "Attack let go" : "Block let go");
				return kept && !s.native[me];
			}
			if (s.keep[me]) return true;
			if (!s.wait || !g_rawAtkHeld || !g_rawBlkHeld || now - s.seen[other] > std::chrono::milliseconds(150)) return false;
			const int hands = SpellGuardHands(pc);
			if (!hands || SpellGuardStop(pc, true)) return false;
			if (!GetConfig().attackCancelWithBlock && IsPlayerMeleeAttacking(pc)) return false;

			const float hold = HoldGate::Enabled() ? HoldGate::PowerDelay() : std::min(0.15f, HoldGate::PowerDelay());
			const float need = s.late ? std::max(0.30f, hold) : ConcentrationInHand(pc, hands == 1) ? std::min(0.10f, hold) : hold;
			if (now - s.at < std::chrono::duration<float>(need)) return me == hands - 1 && ev->HeldDuration() >= hold;
			RaiseSpellGuard(pc, hands);
			return true;
		}

		void UpdateSpellGuard(RE::PlayerCharacter* pc, float dt)
		{
			auto& s = g_spellGuard;
			if (!s.up) return;
			if (!g_dualBlockingActive) {
				s.up = false;
				g_leftSpellGuard.store(false);
				return;
			}
			const auto now = SpellGuard::Clock::now();
			const char* why = SpellGuardStop(pc, false);
			if (!why && SpellGuardHands(pc) != (s.left ? 2 : 1)) why = "another weapon or spell";
			s.unseen = s.key || (HeldEventFresh(s.seen[0], dt) && HeldEventFresh(s.seen[1], dt)) ? 0.0f : s.unseen + std::min(dt, 0.05f);
			if (!why && s.unseen > 0.25f) {
				why = "a button came up unseen";
				s.keep[0] = s.keep[1] = false;
			}
			if (why) {
				LowerSpellGuard(pc, why);
				return;
			}
			auto* st = pc->AsActorState();
			const bool staggered = st->IsStaggered();
			if (!st->actorState2.wantBlocking && !staggered) st->actorState2.wantBlocking = 1;
			bool blocking = false;
			pc->GetGraphVariableBool("IsBlocking", blocking);
			const float el = std::chrono::duration<float>(now - s.at).count();
			if (s.left && blocking == staggered) {
				SetAllGraphsBool(pc, "IsBlocking", !staggered);
				static int s_logs = 0;
				if (GetConfig().logDiagnostics && s_logs++ < 20) logger::info("Spell and weapon: IsBlocking set to {} {:.2f} s into the left guard (staggered={})", !staggered, el, staggered);
			} else if (s.left) {
			} else if (!blocking && (s.retry -= dt) <= 0.0f && s.tries < 10 && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone && !staggered) {
				s.retry = 0.05f;
				++s.tries;
				SetAllGraphsInt(pc, "iWantBlock", 1);
				const bool ok = pc->NotifyAnimationGraph("blockStart");
				if (GetConfig().logDiagnostics && (ok || s.tries == 10)) logger::info("Spell and weapon: blockStart again after {:.2f} s, try {}, accepted={}", el, s.tries, ok);
			}
			if (!s.checked && el > 0.30f) {
				s.checked = true;
				auto* caster = pc->GetMagicCaster(s.left ? RE::MagicSystem::CastingSource::kRightHand : RE::MagicSystem::CastingSource::kLeftHand);
				static int s_logs = 0;
				if (GetConfig().logDiagnostics && s_logs++ < 60) {
					logger::info("Spell and weapon: 0.3 s in, engine blocking={} (weapon {}), cast state {}, attack state {}, speed {:.0f} u/s", pc->IsBlocking(), s.left ? "left" : "right",
						caster ? static_cast<int>(caster->state.get()) : -1, static_cast<int>(st->GetAttackState()), g_takeoffGroundSpeed);
				}
			}
		}

		bool KeepAirAttack(RE::PlayerCharacter* pc, const RE::ButtonEvent* ev)
		{
			static bool s_kept[2]{};
			const auto* us = RE::UserEvents::GetSingleton();
			const bool left = us && ev->QUserEvent() == us->leftAttack;
			if (!left && !(us && ev->QUserEvent() == us->rightAttack)) return false;
			if (ev->IsDown()) {
				const auto* st = pc->AsActorState();
				const auto *form = pc->GetEquippedObject(left), *right = pc->GetEquippedObject(false);
				const auto* weapon = form ? form->As<RE::TESObjectWEAP>() : nullptr;
				bool jump = false;
				s_kept[left] = AttackCompat::NoAirAttack() && !BeastCombat::IsBeast(pc) && st && st->IsWeaponDrawn() && !st->IsSwimming() && !pc->IsOnMount() && !pc->IsBlocking() && !g_dualBlockingActive &&
					(form ? weapon && !weapon->IsStaff() && (!left || weapon->GetWeaponType() <= RE::WEAPON_TYPE::kOneHandMace) : !left || !right) &&
					pc->GetGraphVariableBool("bInJumpState", jump) && jump;
				static int s_logs = 0;
				if (s_kept[left] && s_logs++ < 5) logger::info("Attack in a jump: not possible with the graph on screen, the press is left out");
			}
			return s_kept[left];
		}

		void BeastAttackButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data, RE::PlayerCharacter* pc)
		{
			const auto* us = RE::UserEvents::GetSingleton();
			const bool left = us && ev->QUserEvent() == us->leftAttack, right = us && ev->QUserEvent() == us->rightAttack;
			auto* air = left || right ? BeastCombat::OnAttackButton(pc, ev, left, DualChordTime()) : nullptr;
			if (!air && !GetConfig().beastJumpAttacks) air = GetAirborneMeleeController(ev);
			if (air) {
				const BeastCombat::LeapPower leap(pc, ev->HeldDuration() >= HoldGate::GamePowerDelay() - 0.02f);
				const ScopedMeleeInput grounded(*air);
				g_origAttackBlockProcess(self, ev, data);
			} else {
				g_origAttackBlockProcess(self, ev, data);
			}
		}

		bool OffHandAttacks(RE::PlayerCharacter* pc)
		{
			const auto* st = pc->AsActorState();
			return st && st->GetWeaponState() == RE::WEAPON_STATE::kDrawn && !pc->IsOnMount() && DualChordPair(pc);
		}

		bool BesideKey(RE::PlayerCharacter* pc, const RE::ButtonEvent* ev)
		{
			const auto* us = RE::UserEvents::GetSingleton();
			const bool left = us && ev->QUserEvent() == us->leftAttack;
			if (!left && !(us && ev->QUserEvent() == us->rightAttack)) return false;
			using CustomKeys::Action;
			if (CustomKeys::Is(Action::kBlock, *ev) || CustomKeys::Is(Action::kPowerAttack, *ev) || CustomKeys::Is(Action::kBothAttack, *ev)) return true;
			auto& b = g_real[left];
			const bool up = Keys::LetGo(*ev);
			const bool offHand = left && CustomKeys::Set(Action::kBlock, ev->GetDevice()) && DualChordPair(pc);
			b.down = !up;
			b.seen = std::chrono::steady_clock::now();
			b.device = ev->GetDevice();
			b.code = ev->GetIDCode();
			if (ev->IsDown()) b.kept = g_strikeKey[1].on || (g_strikeKey[0].on && (!left || offHand));
			if (b.kept) {
				if (up) b.kept = false;
				return true;
			}
			return left && (g_guardKey.way == GuardKey::Way::kButton || (g_guardKey.way == GuardKey::Way::kGuard && !offHand));
		}

		bool OneAtATime(RE::PlayerCharacter* pc, const RE::ButtonEvent* ev, bool a_off)
		{
			if (g_made != Made::kNo) return false;
			auto &me = g_real[a_off], &other = g_real[!a_off];
			if (ev->IsDown()) {
				me.spent = me.late = false;
				if (g_pressOwner == (a_off ? 0 : 1) && RealDown(!a_off)) {
					if (g_atkPower || (g_atkPending && g_powerPress.qualified)) {
						me.late = true;
						return true;
					}
					if (g_atkPending) {
						if (GetConfig().logDiagnostics) logger::info("Two attack buttons: {} pressed while {} was open, that one was a tap", a_off ? "Block" : "Attack", a_off ? "Attack" : "Block");
						SendButton(!a_off, false, 0.1f, other.device, other.code, Made::kTap);
						other.spent = true;
					}
				}
				g_pressOwner = a_off ? 1 : 0;
				return false;
			}
			const bool up = Keys::LetGo(*ev);
			if (a_off && g_dualBlockingActive) {
				if (up) me.spent = me.late = false;
				else me.spent = true;
				return !up || !g_blkNative;
			}
			if (!me.spent && !me.late) return false;
			if (!up) return true;
			if (std::exchange(me.late, false) && ev->HeldDuration() < 0.4f && !g_dualBlockingActive && !pc->IsBlocking()) {
				QueueTap(pc, 0.8f);
				g_tapRetryFlips = false;
				g_tapRetryAction = a_off ? RE::DEFAULT_OBJECT::kActionLeftAttack : RE::DEFAULT_OBJECT::kActionRightAttack;
			}
			me.spent = false;
			return true;
		}

		struct LeftBlockIdlesOff
		{
			explicit LeftBlockIdlesOff(bool a_on) : on(a_on)
			{
				if (!on) return;
				SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
				SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, 0.0f);
			}
			~LeftBlockIdlesOff()
			{
				if (!on) return;
				SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
				SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, H2HEnableConfigured());
			}
			const bool on;
		};

		void BeginPowerPress(RE::PlayerCharacter* pc, bool left, bool airborne)
		{
			if (left) g_atkPending = false;
			else g_latkPending = false;
			g_lhHoldStage = 0;
			g_powerPress = {};
			auto& q = g_powerPress;
			q.id = NewSwing();
			q.hands = TapHands(pc);
			q.left = left;
			q.ground = !airborne && !pc->IsOnMount() && !Offsets::InMidair(pc) && !AttackCompat::OtherAttacks();
			q.recovery = q.ground && (g_holdStarted.load() || g_releasing.load() ||
				g_powerReceipt.Pending(PowerPress::Clock::now()) || PoseEngine::HoldReleaseActive());
		}

		bool CanKeepPower(RE::PlayerCharacter* pc, const PowerPress& q)
		{
			return q.ground && GetConfig().holdAttack && !AttackCompat::OtherAttacks() && !AttackCompat::HoldAside() &&
				GroundAttackValid(pc) && (!pc->IsBlocking() || FistBlockLingers(pc)) && q.hands == TapHands(pc);
		}

		bool KeepPowerOnUp(RE::PlayerCharacter* pc, bool left, float held, float threshold)
		{
			auto& q = g_powerPress;
			if (q.left != left || q.released || !q.ground || !HoldGate::Enabled()) return false;
			if (!q.qualified && (held < threshold || g_made != Made::kNo || !HoldGate::Enabled())) return false;
			if (g_lostNow || g_made != Made::kNo || !CanKeepPower(pc, q)) {
				if (GetConfig().logDiagnostics) RecordInput(left ? "Left power" : "Main power", "Canceled on release", held * 1000.0f, q.id);
				g_lhHoldStage = 0;
				q = {};
				return true;
			}
			StopQueuedSwings();
			q.released = true;
			q.up = PowerPress::Clock::now();
			q.gripAtUp = q.grip.Count(q.up);
			if (!q.qualified) {
				q.firstTry = q.up;
				q.qualified = true;
			}
			if (GetConfig().logDiagnostics) {
				RecordInput(left ? "Left power" : "Main power", "Released and queued", held * 1000.0f, q.id);
				logger::info("Hold decide: queued released {} power attack", left ? "left" : "main");
			}
			return true;
		}

		void AttemptPower(RE::PlayerCharacter* pc, RE::bhkCharacterController* airCtrl, bool& pending, bool& power)
		{
			auto& q = g_powerPress;
			const auto& cfg = GetConfig();
			if (!q.qualified) {
				StopQueuedSwings();
				q.firstTry = PowerPress::Clock::now();
				q.qualified = true;
			}
			if (!q.released) q.grip.Count(PowerPress::Clock::now());
			const bool ground = q.ground && !airCtrl && !Offsets::InMidair(pc);
			if (ground && (!GroundAttackValid(pc) || q.hands != TapHands(pc) || AttackCompat::OtherAttacks())) {
				if (cfg.logDiagnostics) RecordInput(q.left ? "Left power" : "Main power",
					q.hands != TapHands(pc) ? "Equipment changed" : "Attack unavailable", -1.0f, q.id);
				g_lhHoldStage = 0;
				pending = false;
				return;
			}
			if (g_lhHoldStage == 0 && ground && !q.tried && (g_holdStarted.load() || g_releasing.load() ||
				g_powerReceipt.Pending(PowerPress::Clock::now()) || PoseEngine::HoldReleaseActive())) q.recovery = true;
			if (WaitForPreviousHold(pending, power, q.tried)) return;
			if (ground && g_lhHoldStage == 0 && (!FollowUpWindow(pc, true) ||
				(q.recovery && pc->AsActorState()->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone))) return;
			const auto armPower = [&] {
				if (!q.tried && !ground && (airCtrl || Offsets::InMidair(pc))) {
					q.ground = false;
					if (g_swings.armed && g_swings.armed != q.id) g_swings.Reset();
				}
				q.tried = true;
				if (ground) g_swings.Arm(q.id, true, false, pc->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNextAttack,
					HeavyTakeoff(pc));
			};
			const bool chainAlt = q.chainAlt, offHand = q.offHand, alternateHold = q.alternateHold;
			const bool alternate = q.alternate, dwVanillaSides = q.dwVanillaSides, unarmedBoth = q.unarmedBoth;
			const bool useLeft = q.useLeft;
			auto doAct = [&](RE::DEFAULT_OBJECT a_action) {
				armPower();
				if (airCtrl) {
					const ScopedMeleeInput air(*airCtrl);
					return TryMeleeAction(pc, a_action);
				}
				return TryMeleeAction(pc, a_action);
			};
			if (q.left && !q.gripMain) {
				if (LeftWeaponBesideMagic(pc)) {
					const auto nowL = std::chrono::steady_clock::now();
					const bool ok = doAct(RE::DEFAULT_OBJECT::kActionLeftPowerAttack);
					if (!ok && g_lhHoldStage == 0) {
						const auto* stL = pc->AsActorState();
						const auto* avoL = pc->AsActorValueOwner();
						if (!stL || stL->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone || (avoL && avoL->GetActorValue(RE::ActorValue::kStamina) <= 0.0f)) return;
						if (!doAct(RE::DEFAULT_OBJECT::kActionLeftAttack)) return;
						g_lhHoldStage = 1;
						g_lhHoldT0 = nowL;
						if (cfg.logDiagnostics) logger::info("Hold decide: left weapon beside magic, its swing starts at {:.0f} ms", MsSincePress());
						return;
					}
					if (!ok && nowL - g_lhHoldT0 < std::chrono::milliseconds(400)) return;
					g_lhHoldStage = 0;
					pending = false;
					power = ok;
					if (cfg.logDiagnostics) logger::info("Hold decide: power (left weapon beside magic) at {:.0f} ms accepted={}{}", MsSincePress(), ok, ok ? "" : ", the swing stays a normal attack");
					return;
				}
				const bool ok = doAct(RE::DEFAULT_OBJECT::kActionLeftPowerAttack);
				if (cfg.logDiagnostics && (ok || !g_powerRejectLogged)) {
					logger::info("Hold decide: power (left button) at {:.0f} ms accepted={}", MsSincePress(), ok);
					g_powerRejectLogged = !ok;
				}
				if (ok) {
					pending = false;
					power = true;
				}
				return;
			}

			if (chainAlt && g_lhHoldStage == 0 &&
				std::chrono::steady_clock::now() - g_lastDwAttack > std::chrono::milliseconds(2500)) {
				g_holdRight = true;
			}
			const bool leftTurn = offHand || (alternateHold && !g_holdRight);
			bool ok = false;

			const bool rightEmpty = !pc->GetEquippedObject(false);
			if (rightEmpty && (useLeft || unarmedBoth)) {
				auto* stA = pc->AsActorState();
				auto* avo = pc->AsActorValueOwner();
				const bool free = stA && stA->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone;
				const bool stamina = !avo || avo->GetActorValue(RE::ActorValue::kStamina) > 0.0f;
				if (g_lhHoldStage == 0 && free && stamina) {
					g_fistHoldLeft = leftTurn && unarmedBoth;
					bool started = false;
					g_fistDirect = false;
					if (g_fistHoldLeft && cfg.holdRaiseTime > 0.01f) {
						started = true;
						g_fistDirect = true;
					} else if (g_fistHoldLeft) {
						SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
						SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, 0.0f);
						started = doAct(RE::DEFAULT_OBJECT::kActionLeftAttack);
						SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
						SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, H2HEnableConfigured());
					} else {
						started = doAct(RE::DEFAULT_OBJECT::kActionRightAttack);
					}
					if (started) {
						g_lhHoldStage = 1;
						g_lhHoldT0 = std::chrono::steady_clock::now() - (g_fistDirect ? kLeftFistStep2Delay : std::chrono::steady_clock::duration::zero());
						g_tapRetry = 0.0f; g_tapRetryFlips = false;
					}
					if (cfg.logDiagnostics && (started || !g_powerRejectLogged)) {
						logger::info("Hold decide: fist hold step 1 ({} punch) at {:.0f} ms accepted={}",
							g_fistHoldLeft ? "left" : "right", MsSincePress(), started);
					}
				} else if (g_lhHoldStage == 1) {
					const auto age = std::chrono::steady_clock::now() - g_lhHoldT0;
					const auto wait = g_fistHoldLeft ? kLeftFistStep2Delay : kRightFistStep2Delay;
					if (age >= wait) {
						armPower();
						const auto idle = g_fistHoldLeft ? kIdleH2HLeftPower : kIdleH2HRightPower;
						const char* idleEvent = g_fistHoldLeft ? "attackPowerStartForwardH2HLeftHand" : "attackPowerStartForwardH2HRightHand";
						if (airCtrl) {
							const ScopedMeleeInput air(*airCtrl);
							ok = PlayIdleForm(pc, idle);
						} else {
							ok = PlayIdleForm(pc, idle);
						}
						if (!ok && age >= wait + std::chrono::milliseconds(120)) {
							ok = pc->NotifyAnimationGraph(idleEvent);
							if (cfg.logDiagnostics) logger::info("Hold decide: fist power idle refused, sent {} directly accepted={}", idleEvent, ok);
						}
						if (ok || age >= wait + std::chrono::milliseconds(400)) {
							if (!ok && g_fistDirect) {
								SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
								SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, 0.0f);
								const bool punched = doAct(RE::DEFAULT_OBJECT::kActionLeftAttack);
								SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
								SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, H2HEnableConfigured());
								if (cfg.logDiagnostics) logger::info("Hold decide: left fist power idle refused, plain left punch instead accepted={}", punched);
							}
							if (!ok) {
								if (cfg.logDiagnostics) logger::info("Hold decide: fist hold step 2 failed, the punch stays a normal attack");
								pending = false;
								if (alternateHold) g_holdRight = offHand || !g_holdRight;
								g_lastDwAttack = std::chrono::steady_clock::now();
							}
							g_lhHoldStage = 0;
						}
					}
				}
			} else if (leftTurn && dwVanillaSides) {
				SetDWAGlobal(1.0f);

				auto* stA = pc->AsActorState();
				auto* avo = pc->AsActorValueOwner();
				const bool free = stA && stA->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone;
				const bool stamina = !avo || avo->GetActorValue(RE::ActorValue::kStamina) > 0.0f;
				if (g_lhHoldStage == 0 && free && stamina) {
					SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
					const bool started = doAct(RE::DEFAULT_OBJECT::kActionLeftAttack);
					SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
					if (started) {
						g_lhHoldStage = 1;
						g_fistDirect = false;
						g_lhHoldT0 = std::chrono::steady_clock::now();
					}
					if (cfg.logDiagnostics) logger::info("Hold decide: left hold step 1 (left swing) at {:.0f} ms accepted={}", MsSincePress(), started);
				} else if (g_lhHoldStage == 1) {
					armPower();
					RE::FormID idle = kIdleLHPowerInPlace;
					const char* idleEvent = "attackPowerStartInPlaceLeftHand";
					if (auto* c = pc->GetCharController()) {
						RE::hkVector4 v{};
						c->GetLinearVelocityImpl(v);
						const float ws = RE::bhkWorld::GetWorldScale();
						const float vx = v.quad.m128_f32[0] / ws, vy = v.quad.m128_f32[1] / ws;
						if (std::hypot(vx, vy) > 60.0f) {
							const float yaw = pc->GetAngleZ();
							const float fwd = vx * std::sin(yaw) + vy * std::cos(yaw);
							const float rgt = vx * std::cos(yaw) - vy * std::sin(yaw);
							if (std::abs(fwd) >= std::abs(rgt)) {
								idle = fwd > 0.0f ? kIdleLHPowerForward : kIdleLHPowerBack;
								idleEvent = fwd > 0.0f ? "attackPowerStartForwardLeftHand" : "attackPowerStartBackLeftHand";
							} else {
								idle = rgt > 0.0f ? kIdleLHPowerRight : kIdleLHPowerLeft;
								idleEvent = rgt > 0.0f ? "attackPowerStartRightLeftHand" : "attackPowerStartLeftLeftHand";
							}
						}
					}
					SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
					if (airCtrl) {
						const ScopedMeleeInput air(*airCtrl);
						ok = PlayIdleForm(pc, idle);
					} else {
						ok = PlayIdleForm(pc, idle);
					}
					SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
					const auto age = std::chrono::steady_clock::now() - g_lhHoldT0;
					if (!ok && age >= std::chrono::milliseconds(120)) {
						ok = pc->NotifyAnimationGraph(idleEvent);
						if (cfg.logDiagnostics) logger::info("Hold decide: left power idle refused, sent {} directly accepted={}", idleEvent, ok);
					}
					if (ok || age >= std::chrono::milliseconds(400)) {
						if (!ok) {
							if (cfg.logDiagnostics) logger::info("Hold decide: left hold step 2 failed, the left swing stays a normal attack");
							pending = false;
							if (!SwingSideKnown()) g_holdRight = offHand || !g_holdRight;
							g_lastDwAttack = std::chrono::steady_clock::now();
						}
						g_lhHoldStage = 0;
					}
				}
			} else if (leftTurn) {
				if (alternate) SetDWAGlobal(1.0f);

				SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
				SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, 0.0f);
				ok = doAct(RE::DEFAULT_OBJECT::kActionLeftPowerAttack);
				SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
				SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, cfg.unarmedBlockMode == 0 ? 0.0f : 1.0f);
			} else {
				if (alternate) SetDWAGlobal(1.0f);
				ok = doAct(RE::DEFAULT_OBJECT::kActionRightPowerAttack);
			}
			if (cfg.logDiagnostics && (ok || !g_powerRejectLogged)) {
				logger::info("Hold decide: power ({}) at {:.0f} ms accepted={}",
					dwVanillaSides ? (leftTurn ? "dual, left" : "dual, right") : unarmedBoth ? (g_fistHoldLeft ? "unarmed, left fist" : "unarmed, right fist")
					: useLeft ? "right fist, left weapon" : "right hand",
					MsSincePress(), ok);
				g_powerRejectLogged = !ok;
			}
			if (ok) {
				pending = false;
				power = true;
				if (alternateHold) g_holdRight = offHand || !g_holdRight;
				g_lastDwAttack = std::chrono::steady_clock::now();
				g_tapRetry = 0.0f; g_tapRetryFlips = false;
			}
		}

		void ProcessPower(RE::PlayerCharacter* pc, RE::bhkCharacterController* airCtrl, bool& pending, bool& power)
		{
			const auto& q = g_powerPress;
			AttemptPower(pc, airCtrl, pending, power);
			if (power && q.ground && !airCtrl) RecordAttack(pc, q.id, true, q.released);
		}

		void UpdateReleasedPower(RE::PlayerCharacter* pc)
		{
			auto& q = g_powerPress;
			if (!q.released) return;
			const bool live = q.Live(PowerPress::Clock::now());
			if (!live || !CanKeepPower(pc, q)) {
				if (GetConfig().logDiagnostics) RecordInput(q.left ? "Left power" : "Main power",
					!live ? "Expired" : q.hands != TapHands(pc) ? "Equipment changed" : "Attack unavailable", -1.0f, q.id);
				DropReleasedPower();
				return;
			}
			bool pending = true, power = false;
			ProcessPower(pc, nullptr, pending, power);
			if (!pending) DropReleasedPower();
		}

		void HookedAttackBlockProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			if (!g_blkReleaseNow && !g_bowCancelSending && !g_lostNow && g_made == Made::kNo && AttackCompat::ForeignThread()) {
				if (ev && GlideOwnsHands() && !Keys::LetGo(*ev)) return;
				g_origAttackBlockProcess(self, ev, data);
				return;
			}
			if (const auto* events = RE::UserEvents::GetSingleton(); events && ev) {
				const bool left = ev->QUserEvent() == events->leftAttack;
				if ((left || ev->QUserEvent() == events->rightAttack) && IgnoreGlidePress(*ev, left)) {
					if (Keys::LetGo(*ev) && std::exchange(left ? g_blkNative : g_atkNative, false)) g_origAttackBlockProcess(self, ev, data);
					return;
				}
			}
			if (KeepBowPressFromGame(RE::PlayerCharacter::GetSingleton(), ev)) return;
			if (ev && ev->IsDown()) Water::OnCombatInputPressed();
			const auto& cfg = GetConfig();
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!cfg.enabled || !pc || !ev) {
				if (!cfg.enabled && BeastAttack::HandBack(self, ev, data, pc, [](RE::PlayerInputHandler* s, RE::ButtonEvent* e, RE::PlayerControlsData* d, RE::PlayerCharacter*) { g_origAttackBlockProcess(s, e, d); })) return;
				g_origAttackBlockProcess(self, ev, data);
				return;
			}

			if (BowCancelInput(pc, self, ev)) return;
			auto* us = RE::UserEvents::GetSingleton();
			if (g_made == Made::kNo && us && ev->QUserEvent() == us->leftAttack && KeepBlockRelease(pc, self, ev)) return;
			if (g_made == Made::kNo && !g_bowCancelSending && BesideKey(pc, ev)) return;
			if (KeepAirAttack(pc, ev)) return;

			std::optional<ScopedAttackSwap> swap;

			const bool keyGuards = g_made != Made::kKey && CustomKeys::Set(CustomKeys::Action::kBlock, ev->GetDevice());
			if (us && g_made == Made::kNo && ev->GetDevice() == RE::INPUT_DEVICE::kMouse && ev->GetIDCode() < 2 &&
				(ev->QUserEvent() == us->leftAttack || ev->QUserEvent() == us->rightAttack)) {
				const auto id = ev->GetIDCode();
				if (ev->IsDown()) g_mouseSwapLatch[id] = (cfg.dualWieldButtons == 1) && !keyGuards && CanDualWieldWeaponsNow(pc);
				if (g_mouseSwapLatch[id]) {
					if (id == 0) {
						const auto now = std::chrono::steady_clock::now();
						g_lmbDown = !Keys::LetGo(*ev);
						g_lmbSeenT = now;
						if (ev->IsDown()) {
							StopQueuedSwings();
							g_lmbDownT = now;
							g_lmbHoldBlock = false;
							g_chordButtons &= ~std::uint8_t{ 2 };
							g_dualChord.stage = DualChord::Stage::kNone;
							if (IsDualAction(g_chordAction)) g_chordRetry = 0.0f;
							if (cfg.chordPowerAttack && g_rawAtkHeld && !(g_chordButtons & 1) && now - g_rawAtkDownT < std::chrono::duration<float>(cfg.chordWindow) &&
								!GetAirborneMeleeController(ev) && ChordPowerAllowed(pc)) {
								g_pairTheirs = AttackCompat::PairTaken();
								StartDualChord(pc, false, g_atkNative);
							}
							return;
						}
						if (g_chordButtons & 2) {
							g_dualChord.seen[1] = now;
							if (Keys::LetGo(*ev)) {
								g_chordButtons &= ~std::uint8_t{ 2 };
								g_mouseSwapLatch[id] = false;
								DualChordLifted(pc);
							}
							return;
						}
						if (ev->IsHeld()) {
							if (!g_dualBlockingActive && ev->HeldDuration() >= cfg.dualWieldBlockDelay && CanDualOrH2HBlockNow(pc, cfg.dualWieldBlockMode, cfg.unarmedBlockMode)) {
								g_lmbHoldBlock = true;
								SetDualBlockState(pc, true);
							} else if (g_dualBlockingActive) {
								if (auto* st = pc->AsActorState(); st && !st->actorState2.wantBlocking) st->actorState2.wantBlocking = 1;
							}
						} else if (Keys::LetGo(*ev)) {
							g_mouseSwapLatch[id] = false;
							if (g_lmbHoldBlock) {
								SetDualBlockState(pc, false);
							} else {
								if (cfg.dualWieldAddon && cfg.dualWieldAlternation == 2) {
									SetDWAGlobal(1.0f);
								}
								const bool ground = !Offsets::InMidair(pc) && !pc->IsOnMount() && !AttackCompat::OtherAttacks();
							const auto swing = NewSwing();
							const auto action = RE::DEFAULT_OBJECT::kActionRightAttack;
							const bool ok = ground ? SendGroundAttack(pc, action, swing) : TryMeleeAction(pc, action);
							if (!ok && ground) {
								QueueTap(pc, 0.8f, false, true, swing);
									g_tapRetryAction = RE::DEFAULT_OBJECT::kActionRightAttack;
									g_tapRetryFlips = false;
								}
							}
							g_lmbHoldBlock = false;
						}
						return;
					}
					swap.emplace(ev, us->rightAttack);
				}
				if (Keys::LetGo(*ev)) g_mouseSwapLatch[id] = false;
			}

			if (!swap && BeastAttack::OnButton(self, ev, data, pc, &BeastAttackButton, DualChordTime())) return;
			if (BeastCombat::IsBeast(pc)) {
				BeastAttackButton(self, ev, data, pc);
				return;
			}
			TapStillPending();

			if (us && g_made != Made::kKey && ev->QUserEvent() == us->leftAttack) {
				if (ev->IsDown()) {
					const bool attacks = keyGuards && OffHandAttacks(pc);
					g_offBash = attacks && g_dualBlockingActive;
					g_offHand = attacks && !g_offBash;
				} else if (keyGuards && !g_offHand && !g_offBash && OffHandAttacks(pc) && !(Keys::LetGo(*ev) && g_blkNative)) {
					return;
				}
				if (g_offBash && !swap) swap.emplace(ev, us->rightAttack);
			}
			const auto& ue = ev->QUserEvent();
			bool isLeftAtk = us && ue == us->leftAttack;
			bool isRightAtk = us && ue == us->rightAttack;
			const bool offHand = isLeftAtk && g_offHand && g_made != Made::kKey;
			if ((isRightAtk || isLeftAtk) && MountedCasting::OnButton(pc, ev, isRightAtk, isLeftAtk)) return;
			if ((isRightAtk || isLeftAtk) && MountedBlock::OnButton(pc, ev, isLeftAtk)) return;

			const bool dwVanillaSides = (cfg.dualWieldButtons == 0 || cfg.dualWieldButtons == 2 || keyGuards || g_made == Made::kKey) && CanDualWieldWeaponsNow(pc);

			const bool dwLmbOnly = dwVanillaSides && cfg.dualWieldButtons != 0 &&
				(ev->GetDevice() == RE::INPUT_DEVICE::kMouse || (g_made == Made::kKey && ev->GetDevice() == RE::INPUT_DEVICE::kKeyboard));

			const bool unarmedBoth = !pc->GetEquippedObject(false) && !pc->GetEquippedObject(true);
			const bool theirs = AttackCompat::OtherAttacks();
			const bool unarmedAlt = unarmedBoth && cfg.dualWieldAlternation == 2 && !theirs;
			const bool chainAlt = (dwLmbOnly && !theirs) || unarmedAlt;
			if ((isRightAtk || isLeftAtk) && ev->IsDown()) g_sideAltLatch = dwLmbOnly;

			const float holdDelay = HoldGate::PowerDelay();

			const auto heldFor = [&] { return std::min(ev->HeldDuration(), MsSincePress() * 0.001f + 0.02f); };

			auto* airCtrl = GetAirborneMeleeController(ev);
			auto doAct = [&](RE::DEFAULT_OBJECT a_action) {
				if (airCtrl) {
					const ScopedMeleeInput air(*airCtrl);
					return TryMeleeAction(pc, a_action);
				}
				return TryMeleeAction(pc, a_action);
			};

			if ((isRightAtk || isLeftAtk) && ev->IsDown()) {
				DropReleasedPower();
				g_chordRetry = 0.0f;
				g_repeatTap = isRightAtk && g_tapRetry > 0.0f && g_retryHands == TapHands(pc) &&
					((g_lightRetry && SingleMeleeTap(pc)) || (chainAlt && g_tapRetryFlips && !offHand));
			}
			if ((isRightAtk || isLeftAtk) && ev->IsDown() && !(isRightAtk && g_repeatTap) && !(chainAlt && (isRightAtk || offHand) && g_tapRetryFlips)) {
				g_tapRetry = 0.0f;
				g_tapRetryFlips = false;
			}
			if (isRightAtk && ev->IsDown()) g_nativeAsLeft = g_nativeFist = g_nativeDecided = false;
			if ((isRightAtk || isLeftAtk) && ev->IsDown()) {
				g_dualChord.stage = DualChord::Stage::kNone;
				if (IsDualAction(g_chordAction)) g_chordRetry = 0.0f;
			}

			if (isRightAtk && Keys::LetGo(*ev) && g_dualBlockingActive) {
				g_atkPending = g_atkPower = g_rDecide = false;
			}

			const bool leftOnly = LeftWeaponOnly(pc);
			bool chordNow = false, chordPower = false;
			bool lmb = false;
			if (isRightAtk || isLeftAtk) {
				bool& heldMe = isRightAtk ? g_rawAtkHeld : offHand ? g_offHeld : g_rawBlkHeld;
				auto& downMe = isRightAtk ? g_rawAtkDownT : offHand ? g_offDownT : g_rawBlkDownT;
				if (isLeftAtk && !offHand && !Keys::LetGo(*ev)) {
					g_rawBlkSeenT = std::chrono::steady_clock::now();
					g_rawBlkHeld = true;
				}
				if (isRightAtk && Keys::LetGo(*ev) && cfg.logDiagnostics && g_rawBlkHeld) {
					logger::info("Attack button up with Block down ({} ms after the block press)",
						std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_rawBlkDownT).count());
				}
				if (isLeftAtk && Keys::LetGo(*ev) && cfg.logDiagnostics && g_rawBlkHeld) {
					logger::info("Block button up: held {} ms", std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_rawBlkDownT).count());
				}
				if (ev->IsDown()) {
					const auto now = std::chrono::steady_clock::now();

					lmb = isRightAtk && g_mouseSwapLatch[0] && g_lmbDown && now - g_lmbSeenT < std::chrono::milliseconds(150);
					const bool otherHeld = lmb || (isRightAtk ? g_rawBlkHeld || g_offHeld : g_rawAtkHeld);
					const auto otherDown = lmb ? g_lmbDownT : isRightAtk ? (g_offHeld ? g_offDownT : g_rawBlkDownT) : g_rawAtkDownT;
					chordNow = otherHeld && now - otherDown < std::chrono::milliseconds(150);

					chordPower = chordNow && cfg.chordPowerAttack && now - otherDown < std::chrono::duration<float>(cfg.chordWindow);
					if (chordNow) g_pairTheirs = g_made == Made::kNo && ev->GetDevice() != RE::INPUT_DEVICE::kGamepad && AttackCompat::PairTaken();
					(isRightAtk ? g_atkNative : g_blkNative) = false;
					heldMe = true;
					downMe = now;
				} else if (Keys::LetGo(*ev)) {
					heldMe = false;
				}
			}
			if (g_keyBoth) chordPower = chordNow;
			else if (g_made == Made::kKey || g_guardKey.way != GuardKey::Way::kNone) chordNow = chordPower = false;
			if (SpellGuardInput(pc, ev, isRightAtk, isLeftAtk, chordNow)) return;
			if (isRightAtk && g_swallowAtkUntilUp) {
				if (ev->IsDown()) {
					g_swallowAtkUntilUp = false;
					g_swallowAtkPassUp = false;
				} else if (Keys::LetGo(*ev)) {
					const bool passUp = g_swallowAtkPassUp;
					g_swallowAtkUntilUp = false;
					g_swallowAtkPassUp = false;
					if (!passUp) return;
				} else {
					return;
				}
			}
			if ((isRightAtk || isLeftAtk) && (g_chordButtons || g_chordHeldOnly)) {
				const std::uint8_t bit = isRightAtk ? 1 : 2;
				g_dualChord.seen[bit - 1] = std::chrono::steady_clock::now();
				if (g_chordButtons & bit) {
					if (ev->IsDown()) {
						g_chordButtons &= ~bit;
					} else {
						if (Keys::LetGo(*ev)) {
							g_chordButtons &= ~bit;
							DualChordLifted(pc);
						}
						return;
					}
				} else if (g_chordHeldOnly & bit) {
					if (ev->IsDown() || Keys::LetGo(*ev)) {
						g_chordHeldOnly &= ~bit;
						if (Keys::LetGo(*ev)) DualChordLifted(pc);
					} else {
						return;
					}
				}
			}
			const bool dualPair = DualChordPair(pc);
			if (chordPower && dualPair && (airCtrl || ChordPowerAllowed(pc)) && (isRightAtk || g_keyBoth || DualChordBeatsBlock(pc)) &&
				((g_chordButtons | g_chordHeldOnly) & (isRightAtk ? 2 : 1)) == 0) {
				StartDualChord(pc, isRightAtk, isRightAtk ? g_blkNative && !lmb : g_atkNative);
				if (airCtrl) {
					g_dualChord.stage = DualChord::Stage::kNone;
					const bool fists = BothHandsEmpty(pc);
					const bool ok = doAct(fists ? RE::DEFAULT_OBJECT::kActionRightAttack : RE::DEFAULT_OBJECT::kActionDualAttack);
					if (ok) {
						g_tapPending = false;
						g_lastDwAttack = std::chrono::steady_clock::now();
					}
					if (cfg.logDiagnostics) logger::info("Both buttons: {} in the air accepted={}", fists ? "punch" : "dual attack", ok);
				}
				return;
			}
			if (g_keyBoth && isLeftAtk && dualPair) return;
			const bool blockCancelOverChord = cfg.attackCancelWithBlock && isLeftAtk && !g_keyBoth && IsPlayerMeleeAttacking(pc);
			if (chordPower && !dualPair && !blockCancelOverChord && !airCtrl && ChordPowerAllowed(pc)) {
				const auto action = leftOnly ? RE::DEFAULT_OBJECT::kActionLeftPowerAttack : RE::DEFAULT_OBJECT::kActionRightPowerAttack;

				const bool firstVpc = isLeftAtk ? (g_atkPending || g_atkPower)
				                                : (g_blkPending || g_dualBlockingActive || g_latkPending || g_latkPower);
				if (g_dualBlockingActive) SetDualBlockState(pc, false);
				const bool wasBlocking = pc->IsBlocking();
				if (wasBlocking) {
					if (auto* st = pc->AsActorState()) st->actorState2.wantBlocking = 0;
					pc->NotifyAnimationGraph("blockStop");
				}
				const bool owned = !airCtrl && !theirs;
				const auto swing = NewSwing();
				const bool ok = !wasBlocking && (owned ? SendGroundAttack(pc, action, swing, true) : doAct(action));
				if (!ok) {
					QueueChord(pc, 0.60f, false, swing);
					g_chordAction = action;
				}
				if (cfg.logDiagnostics) logger::info("Both buttons: power attack ({}, first press {} by {}) accepted={}{}",
					leftOnly ? "left" : "right",
					isRightAtk ? "block button" : "attack button", firstVpc ? "VPC" : "native", ok,
					ok ? "" : wasBlocking ? " (block dropped, retrying)" : " (retrying)");
				g_atkPending = g_atkPower = g_rDecide = g_rUseLeft = false;
				g_blkPending = false;
				g_latkPending = g_latkPower = g_lDecide = false;
				g_lhHoldStage = 0;
				g_tapRetry = 0.0f; g_tapRetryFlips = false;
				g_parryPending = false;
				const std::uint8_t me = isRightAtk ? 1 : 2;
				const std::uint8_t other = isRightAtk ? 2 : 1;
				g_chordButtons |= me;
				if (firstVpc) g_chordButtons |= other;
				else g_chordHeldOnly |= other;
				return;
			}
			if (offHand) {
				isRightAtk = true;
				isLeftAtk = false;
			}
			if (isRightAtk && keyGuards && !swap && OffHandAttacks(pc)) {
				if (OneAtATime(pc, ev, offHand)) return;
			} else if (isRightAtk && ev->IsDown()) {
				g_pressOwner = -1;
			}
			if (isLeftAtk && ev->IsDown()) {
				g_blkDownT0 = std::chrono::steady_clock::now();
				g_blkPending = false;
			}

			if (isRightAtk && ev->IsDown()) {
				Blocking::ClearPlayerAttackCancel();

				if (airCtrl && Grip::IsTwoHandStaff() && !theirs && !g_dualBlockingActive && !pc->IsBlocking() && !NextNativeBash(pc)) {
					g_atkPending = g_atkPower = g_rDecide = g_rUseLeft = false;
					g_swallowAtkUntilUp = true;
					g_swallowAtkPassUp = false;
					g_pressT0 = std::chrono::steady_clock::now();
					const bool ok = doAct(RE::DEFAULT_OBJECT::kActionRightAttack);
					if (cfg.logDiagnostics) logger::info("Grip: staff jump attack accepted={}", ok);
					return;
				}

				g_rDecide = !g_dualBlockingActive && !NextNativeBash(pc) && ((dwVanillaSides && !theirs) || VpcDecidesHold(pc, false)) &&
					!(AttackCompat::AirAttackAside() && Offsets::InMidair(pc));
				g_rUseLeft = g_rDecide && leftOnly;
				if (!g_rDecide) g_atkPending = g_atkPower = false;
				g_jumpHoldWeapon.store(0);
				g_heavyJump.store(false);
				g_pressT0 = std::chrono::steady_clock::now();
				g_powerRejectLogged = false;
				if (cfg.logDiagnostics) {
					auto* st = pc->AsActorState();
					logger::info("Attack button down: R={} L={} decide={} dual={} attackState={} sprint={} air={} blocking={}",
						HandItemName(pc->GetEquippedObject(false)), HandItemName(pc->GetEquippedObject(true)),
						g_rDecide ? "VPC" : "native", dwVanillaSides, st ? static_cast<int>(st->GetAttackState()) : -1,
						st && st->IsSprinting(), Offsets::InMidair(pc), pc->IsBlocking() || g_dualBlockingActive);
				}
			}
			if (isRightAtk && !g_dualBlockingActive && (g_rDecide || g_atkPending || g_atkPower)) {
				const bool alternate = !theirs && (dwLmbOnly || (dwVanillaSides && cfg.dualWieldAddon && cfg.dualWieldAlternation == 2));

				const bool alternateHold = alternate || unarmedAlt;
				if (ev->IsDown()) {
					g_atkPending = true;
					g_atkPower = false;
					BeginPowerPress(pc, false, airCtrl != nullptr);
					auto& q = g_powerPress;
					q.chainAlt = chainAlt;
					q.offHand = offHand;
					q.alternateHold = alternateHold;
					q.alternate = alternate;
					q.dwVanillaSides = dwVanillaSides;
					q.unarmedBoth = unarmedBoth;
					q.useLeft = g_rUseLeft;
					g_lhHoldStage = 0;
					return;
				} else if (ev->IsHeld()) {
					if (g_atkPending && (g_lhHoldStage == 1 || heldFor() >= holdDelay)) {
						ProcessPower(pc, airCtrl, g_atkPending, g_atkPower);
					}
					return;
				} else if (Keys::LetGo(*ev)) {
					if (g_atkPending && KeepPowerOnUp(pc, false, heldFor(), holdDelay)) g_atkPending = false;
					if (g_atkPending && g_lhHoldStage == 1 && !g_fistDirect) {
						if (alternateHold && !SwingSideKnown()) g_holdRight = offHand || !g_holdRight;
						g_lastDwAttack = std::chrono::steady_clock::now();
						g_atkPending = false;
						if (cfg.logDiagnostics) logger::info("Hold decide: released during the hold start, the swing / punch stays a tap at {:.0f} ms", MsSincePress());
					}
					if (!g_powerPress.released) g_lhHoldStage = 0;
					if (g_atkPending && g_repeatTap && !offHand) {
						if (cfg.logDiagnostics) logger::info("Hold decide: merged repeated tap");
					} else if (g_atkPending && chainAlt && g_tapRetry > 0.0f) {
						if (cfg.logDiagnostics) logger::info("Hold decide: tap at {:.0f} ms dropped (a queued tap is waiting)", MsSincePress());
					} else if (g_atkPending && chainAlt && !g_rUseLeft && !offHand && TapStillPending()) {
						QueueTap(pc, 0.8f, false, true, g_powerPress.id);
						g_tapRetryAction = RE::DEFAULT_OBJECT::kActionRightAttack;
						g_tapRetryFlips = true;
						if (cfg.logDiagnostics) logger::info("Hold decide: tap at {:.0f} ms queued behind a tap that has not swung yet", MsSincePress());
					} else if (g_atkPending) {
						if (alternate) SetDWAGlobal(1.0f);
						if (chainAlt && std::chrono::steady_clock::now() - g_lastDwAttack > std::chrono::milliseconds(2500)) {
							g_holdRight = true;
						}
						const bool tapLeft = offHand || g_rUseLeft || (chainAlt && !g_holdRight);
						const auto tapAction = tapLeft ? RE::DEFAULT_OBJECT::kActionLeftAttack : RE::DEFAULT_OBJECT::kActionRightAttack;

						const bool idlesOff = tapLeft && (chainAlt || offHand);
						if (idlesOff) {
							SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
							SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, 0.0f);
						}
						const bool light = !tapLeft && !chainAlt && !airCtrl && SingleMeleeTap(pc);
						if (light) {
							const auto hands = TapHands(pc);
							if (g_lightHands != hands) g_lightCombo = {};
							g_lightHands = hands;
						}
						const bool owned = !airCtrl && !theirs && !pc->IsOnMount() && !Offsets::InMidair(pc);
						const auto swing = g_powerPress.id;
						const bool ok = owned ? SendGroundAttack(pc, tapAction, swing) : doAct(tapAction);
						if (idlesOff) {
							SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
							SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, H2HEnableConfigured());
						}

						if (chainAlt && ok) MarkTapPending(tapLeft, owned ? swing : 0);
						const float retryWindow = Grip::IsTwoHandStaff() ? 1.25f : 0.8f;
						if (!ok && !airCtrl) {
							QueueTap(pc, light ? 1.6f : retryWindow, light, true, swing);
							g_tapRetryAction = tapAction;
							g_tapRetryFlips = chainAlt && !offHand;
						}
						if (cfg.logDiagnostics) logger::info("Hold decide: tap ({}) at {:.0f} ms accepted={}{}", tapLeft ? "left" : "right",
							MsSincePress(), ok, ok ? "" : " (queued)");
					}
					g_atkPending = false;
					g_atkPower = false;
					g_rDecide = false;
					g_rUseLeft = false;
					return;
				}
			}

			if (isRightAtk && !offHand && ev->IsDown() && !g_rDecide && !g_dualBlockingActive && !swap && us) {
				g_nativeAsLeft = leftOnly;
				g_nativeDecided = true;

				auto* stF = pc->AsActorState();
				auto* ctlF = RE::MenuControls::GetSingleton();
				if (!HoldGate::Enabled() && unarmedAlt && !airCtrl && stF && stF->GetWeaponState() == RE::WEAPON_STATE::kDrawn && !stF->IsSwimming() &&
					!pc->IsOnMount() && !Offsets::InMidair(pc) && !pc->IsBlocking() && !NextNativeBash(pc) && !(ctlF && ctlF->InBeastForm())) {
					const bool waiting = TapStillPending();
					if (!waiting && std::chrono::steady_clock::now() - g_lastDwAttack > std::chrono::milliseconds(2500)) g_holdRight = true;
					g_nativeAsLeft = g_nativeFist = waiting ? g_tapPendingLeft : !g_holdRight;
					if (!waiting) MarkTapPending(g_nativeFist);
					if (cfg.logDiagnostics) logger::info("Hold power attacks off: {} fist", g_nativeFist ? "left" : "right");
				}
			}
			if (isRightAtk && !offHand && !swap && us && (g_nativeDecided ? g_nativeAsLeft : leftOnly && !g_rDecide && !g_dualBlockingActive)) swap.emplace(ev, us->leftAttack);

			if (isLeftAtk && ev->IsDown()) {
				g_lDecide = !g_dualBlockingActive && !dwVanillaSides && !(leftOnly && cfg.dualWieldBlockMode == 1) && VpcDecidesHold(pc, true);
				if (!g_lDecide) g_latkPending = g_latkPower = false;
				if (g_lDecide) {
					g_pressT0 = std::chrono::steady_clock::now();
					g_powerRejectLogged = false;
				}
				if (cfg.logDiagnostics && g_lDecide) {
					logger::info("Block button down: left weapon {} -> decide=VPC", HandItemName(pc->GetEquippedObject(true)));
				}
			}
			if (isLeftAtk && (g_lDecide || g_latkPending || g_latkPower)) {
				if (ev->IsDown()) {
					g_latkPending = true;
					g_latkPower = false;
					BeginPowerPress(pc, true, airCtrl != nullptr);
					return;
				} else if (ev->IsHeld()) {
					if (g_latkPending && (g_lhHoldStage == 1 || heldFor() >= holdDelay)) {
						ProcessPower(pc, airCtrl, g_latkPending, g_latkPower);
					}
					return;
				} else if (Keys::LetGo(*ev)) {
					if (g_latkPending && KeepPowerOnUp(pc, true, heldFor(), holdDelay)) g_latkPending = false;
					if (g_latkPending && g_lhHoldStage == 1) {
						g_lhHoldStage = 0;
						g_latkPending = false;
					}
					if (g_latkPending) {
						const bool owned = !airCtrl && !theirs && !pc->IsOnMount() && !Offsets::InMidair(pc);
						const auto action = g_powerPress.gripMain ? RE::DEFAULT_OBJECT::kActionRightAttack : RE::DEFAULT_OBJECT::kActionLeftAttack;
						const auto swing = g_powerPress.id;
						const bool ok = owned ? SendGroundAttack(pc, action, swing) : doAct(action);
						if (!ok && !airCtrl) {
							QueueTap(pc, 0.35f, false, true, swing); g_tapRetryFlips = false;
							g_tapRetryAction = action;
						}
						if (cfg.logDiagnostics) logger::info("Hold decide: left tap at {:.0f} ms accepted={}{}", MsSincePress(), ok, ok ? "" : " (retrying 0.35 s)");
					}
					g_latkPending = false;
					g_latkPower = false;
					g_lDecide = false;
					return;
				}
			}

			if (isLeftAtk && Keys::LetGo(*ev) && g_dualBlockingActive) {
				SetDualBlockState(pc, false);
				return;
			}

			if (isRightAtk && ev->IsDown()) {
				if (std::exchange(g_parryPending, false) && !g_bashPress.begun && cfg.logDiagnostics) logger::info("Parry: NO bash from the last press, {:.2f} s: a new press took its place ({})", g_parryAge, g_bashPress.why);
				if (BashHands(pc) && (g_dualBlockingActive ? cfg.dualBlockParry || Grip::IsTwoHandStaff() : (NativeGuardUp(pc) || NextNativeBash(pc)))) {
					AskForBash(pc, false);

					if (Grip::IsStaffMelee() || (!pc->GetEquippedObject(false) && !pc->IsBlocking())) {
						g_swallowAtkUntilUp = true;
						g_swallowAtkPassUp = false;
						return;
					}
				}
			}

			if (isLeftAtk && ev->IsDown() && cfg.logDiagnostics) {
				logger::info("Block button down: dual={} blockMode={} mounted={} dualBlocking={} R={} L={}", dwVanillaSides,
					cfg.dualWieldBlockMode, pc->IsOnMount(), g_dualBlockingActive, HandItemName(pc->GetEquippedObject(false)),
					HandItemName(pc->GetEquippedObject(true)));
			}

			auto guardWaits = [&]() {
				if (ev->IsDown()) {
					g_blkDeferred = cfg.chordPowerAttack && dualPair && !g_dualBlockingActive && !g_rawAtkHeld && (airCtrl || ChordPowerAllowed(pc));
				} else if (g_blkDeferred && ev->HeldDuration() >= kChordBuffer) {
					g_blkDeferred = false;
				}
				return g_blkDeferred;
			};

			auto guardTapped = [&]() {
				if (std::exchange(g_blkDeferred, false) && cfg.attackCancelWithBlock && IsPlayerMeleeAttacking(pc)) SetDualBlockState(pc, true);
			};
			if (isLeftAtk && dwLmbOnly && !pc->IsOnMount() && !g_blkPending && cfg.dualWieldBlockMode == 1) {
				if (ev->IsDown() || ev->IsHeld()) {
					if (guardWaits()) return;
					if (!g_dualBlockingActive) SetDualBlockState(pc, true);
					else if (auto* st = pc->AsActorState(); st && !st->actorState2.wantBlocking) st->actorState2.wantBlocking = 1;
				} else if (Keys::LetGo(*ev)) {
					guardTapped();
					SetDualBlockState(pc, false);
				}
				return;
			}
			if (isLeftAtk && !pc->IsOnMount() && (g_blkPending || ((dwVanillaSides || leftOnly) && cfg.dualWieldBlockMode == 1))) {
				if (ev->IsDown()) {
					g_blkPending = true;
					return;
				}
				if (ev->IsHeld()) {
					if ((g_blkPending || !g_dualBlockingActive) && ev->HeldDuration() >= cfg.dualWieldBlockDelay) {
						if (cfg.logDiagnostics) logger::info("Dual block: held {:.2f}s -> block", ev->HeldDuration());
						g_blkPending = false;
						SetDualBlockState(pc, true);
					} else if (g_dualBlockingActive) {
						if (auto* st = pc->AsActorState(); st && !st->actorState2.wantBlocking) st->actorState2.wantBlocking = 1;
					}
					return;
				}
				if (Keys::LetGo(*ev)) {
					if (g_blkPending) {
						SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
						const bool owned = !airCtrl && !theirs && !pc->IsOnMount() && !Offsets::InMidair(pc);
						const auto action = RE::DEFAULT_OBJECT::kActionLeftAttack;
						const auto swing = NewSwing();
						const bool ok = owned ? SendGroundAttack(pc, action, swing) : doAct(action);
						SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
						if (!ok && !airCtrl) {
							QueueTap(pc, 0.35f, false, true, swing); g_tapRetryFlips = false;
							g_tapRetryAction = RE::DEFAULT_OBJECT::kActionLeftAttack;
						}
						if (cfg.logDiagnostics) logger::info("Block button tap: left attack accepted={}", ok);
					} else if (g_dualBlockingActive) {
						SetDualBlockState(pc, false);
					}
					g_blkPending = false;
					return;
				}
			}

			if (isLeftAtk) {
				if (CanDualOrH2HBlockNow(pc, cfg.dualWieldBlockMode, cfg.unarmedBlockMode)) {
					if (ev->IsDown() || ev->IsHeld()) {
						if (guardWaits()) return;
						SetDualBlockState(pc, true);

						if (auto* st = pc->AsActorState(); st && !st->actorState2.wantBlocking) st->actorState2.wantBlocking = 1;
						return;
					} else if (Keys::LetGo(*ev)) {
						guardTapped();
						SetDualBlockState(pc, false);
						return;
					}
				}
			}

			if (isRightAtk && ev->IsDown()) (offHand ? g_blkNative : g_atkNative) = true;
			const LeftBlockIdlesOff offIdles(offHand);
			if (isLeftAtk && ev->IsDown()) g_blkNative = true;
			if (isLeftAtk && ev->IsDown() && RightRangedWeapon(pc) && !pc->IsOnMount()) {
				const auto* stB = pc->AsActorState();
				if (stB && stB->GetWeaponState() == RE::WEAPON_STATE::kDrawn && !stB->IsSwimming() && (stB->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone || BashNow(stB))) AskForBash(pc, true);
			}

			const bool nativeSawAtkDown = !g_rDecide;
			const bool nativeCanCancel = isLeftAtk && cfg.attackCancelWithBlock && !g_dualBlockingActive &&
				!pc->IsBlocking() && (ev->IsDown() || (ev->IsHeld() && !g_nativeBlockCancelActive)) &&
				CanNativeBlockNow(pc) && IsPlayerMeleeAttacking(pc);
			auto finishNativeBlockCancel = [&]() {
				if (nativeCanCancel && IsPlayerMeleeAttacking(pc)) {
					CancelAttackIntoBlock(pc,  false, nativeSawAtkDown);
					g_nativeBlockCancelActive = true;
					g_nativeBlockCheckIn = 0.06f;
				} else if (isLeftAtk && Keys::LetGo(*ev) && g_nativeBlockCancelActive) {
					g_nativeBlockCancelActive = false;
					g_nativeBlockCheckIn = -1.0f;
					Blocking::ClearPlayerAttackCancel();
					auto* stNow = pc->AsActorState();
					if ((stNow && stNow->actorState2.wantBlocking) || pc->IsBlocking()) {
						if (stNow) stNow->actorState2.wantBlocking = 0;
						SetAllGraphsInt(pc, "iWantBlock", 0);
						pc->NotifyAnimationGraph("blockStop");
					}
				}
			};

			const int tapSide = AirTapSide(ev);
			auto groundTap = [&]() {
				const auto* stT = pc->AsActorState();
				return stT && stT->GetWeaponState() == RE::WEAPON_STATE::kDrawn && !pc->IsOnMount() &&
					(stT->IsSwimming() ? SwimmingMelee(pc) : !HoldGate::Enabled()) &&
					!stT->actorState2.wantBlocking && !pc->IsBlocking() && !g_dualBlockingActive && !g_parryPending && !(isRightAtk ? g_rawBlkHeld : g_rawAtkHeld);
			};
			auto airTapBeforeNative = [&](RE::bhkCharacterController* a_airCtrl) {
				if (tapSide < 0) return;
				auto& tap = g_airTap[tapSide];
				if (ev->IsDown()) {
					tap.ground = !a_airCtrl && groundTap();
					tap.armed = (a_airCtrl || tap.ground) && AirTapAction(pc, tapSide).has_value();
					tap.passedChord = false;
					return;
				}
				if (!tap.armed) return;
				if (ev->IsHeld()) {
					if (ev->HeldDuration() >= DualChordTime()) tap.passedChord = true;
					return;
				}
				if (!Keys::LetGo(*ev)) return;
				tap.armed = false;
				if (tap.ground && !groundTap()) return;
				auto* st = pc->AsActorState();
				const auto action = AirTapAction(pc, tapSide);
				if (tap.passedChord || !action || !st || !st->IsWeaponDrawn()) return;
				if (tap.ground && !a_airCtrl && !unarmedBoth && !AttackCompat::OtherAttacks() && !Offsets::InMidair(pc) && !g_lostNow) {
					const auto swing = NewSwing();
					if (!SendGroundAttack(pc, *action, swing)) {
						QueueTap(pc, 0.8f, false, true, swing);
						g_tapRetryAction = *action;
						g_tapRetryFlips = false;
					}
					return;
				}
				if (st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) {
					return;
				}
				bool ok = false;
				if (a_airCtrl) {
					const ScopedMeleeInput air(*a_airCtrl);
					ok = RE::SourceActionMap::DoAction(pc, *action);
				} else {
					ok = RE::SourceActionMap::DoAction(pc, *action);
				}
				if (cfg.logDiagnostics) {
					logger::info("{} click: released after {:.3f} s, inside the game's dual-attack window ({:.3f} s) that drops it; "
								 "VPC asked for the {} attack{}, accepted={}",
						tap.ground ? "Ground" : "Airborne", ev->HeldDuration(), DualChordTime(), tapSide == 1 ? "left" : "right", a_airCtrl ? " in the air" : tap.ground ? "" : " (landed)", ok);
				}
			};

			if (IsUnderwaterCombatActiveForPlayer(pc)) {
				const bool wasDrawn = pc->AsActorState()->IsWeaponDrawn();
				if (ev->IsDown()) {
					pc->NotifyAnimationGraph("SwimStop");
				}

				airTapBeforeNative(nullptr);
				{
					const ScopedUnderwaterInput uwInput(*pc->AsActorState(), pc->GetCharController());
					g_origAttackBlockProcess(self, ev, data);
				}
				finishNativeBlockCancel();
				if (ev->IsDown() && !wasDrawn) Water::SetSwimWeaponIntent(true);
				return;
			}

			if (auto* controller = GetAirborneMeleeController(ev)) {
				airTapBeforeNative(controller);
				{
					const ScopedMeleeInput airborneInput(*controller);
					g_origAttackBlockProcess(self, ev, data);
				}
				finishNativeBlockCancel();
				if (ev->IsDown() && cfg.logDiagnostics) logger::info("Airborne melee input passed to the native attack handler");
				return;
			}

			const bool fistIdles = isRightAtk && g_nativeFist;
			if (fistIdles) {
				SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
				SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, 0.0f);
			}
			airTapBeforeNative(nullptr);
			g_origAttackBlockProcess(self, ev, data);
			if (fistIdles) {
				SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
				SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, H2HEnableConfigured());
			}
			finishNativeBlockCancel();
		}

		bool SetAllGraphsFloat(RE::PlayerCharacter* pc, const RE::BSFixedString& name, float val)
		{
			if (!pc) return false;
			bool ok = pc->SetGraphVariableFloat(name, val);
			RE::BSAnimationGraphManagerPtr manager;
			if (pc->GetAnimationGraphManager(manager) && manager) {
				auto& rt = manager->GetRuntimeData();
				RE::BSSpinLockGuard lk(rt.updateLock);
				for (std::uint32_t i = 0; i < manager->graphs.size(); ++i) {
					if (i != rt.activeGraph && manager->graphs[i]) {
						ok = Offsets::SetGraphVariableFloat(manager->graphs[i].get(), name, val) || ok;
					}
				}
			}
			return ok;
		}
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> proxy{ RE::VTABLE_bhkCharProxyController[0] };
		g_nativeConstraints = reinterpret_cast<ProxyConstraints>(proxy.write_vfunc(0x01, &ApplyProxyMovement));
		REL::Relocation<std::uintptr_t> rigid{ RE::VTABLE_bhkCharRigidBodyController[0] };
		g_nativeRigidVelocity = reinterpret_cast<RigidVelocity>(rigid.write_vfunc(0x07, &ApplyRigidMovement));
		HeldPhysics<0>::Install(RE::VTABLE_bhkCharacterStateOnGround[0]);
		HeldPhysics<1>::Install(RE::VTABLE_bhkCharacterStateJumping[0]);
		HeldPhysics<2>::Install(RE::VTABLE_bhkCharacterStateInAir[0]);
		REL::Relocation<std::uintptr_t> atkVtbl{ RE::VTABLE_AttackBlockHandler[0] };
		g_origAttackBlockCanProcess = reinterpret_cast<FnCanProcess>(atkVtbl.write_vfunc(0x01, &HookedAttackBlockCanProcess));
		g_origAttackBlockProcess = reinterpret_cast<FnProcessButton>(atkVtbl.write_vfunc(InputSlot(0x04), &HookedAttackBlockProcessButton));

		REL::Relocation<std::uintptr_t> rdyVtbl{ RE::VTABLE_ReadyWeaponHandler[0] };
		g_origReadyWeaponCanProcess = reinterpret_cast<FnCanProcess>(rdyVtbl.write_vfunc(0x01, &HookedReadyWeaponCanProcess));
		g_origReadyWeaponProcess = reinterpret_cast<FnProcessButton>(rdyVtbl.write_vfunc(InputSlot(0x04), &HookedReadyWeaponProcessButton));

		REL::Relocation<std::uintptr_t> impactVtbl{ RE::VTABLE_BGSImpactManager[0] };
		g_origFootstepSink = reinterpret_cast<FootstepSinkFn>(impactVtbl.write_vfunc(0x01, &HookedFootstepSink));
		logger::info("Hold footsteps: footstep sink hook {}", g_origFootstepSink ? "installed" : "NOT installed");

		REL::Relocation<std::uintptr_t> playerVtbl{ RE::VTABLE_PlayerCharacter[0] };
		g_origDetachArrow = reinterpret_cast<FnDetachArrow>(playerVtbl.write_vfunc(REL::Relocate(0xCE, 0xCE, 0xD0), &HookedDetachArrow));

		logger::info("Installed AttackBlockHandler + ReadyWeaponHandler hooks (Airborne Melee, Dual Wield/H2H Block, Mounted Casting, Underwater Combat)");
	}

	void RegisterInput()
	{
		static HoldInput input;
		if (auto* manager = RE::BSInputDeviceManager::GetSingleton()) manager->AddEventSink(&input);
	}

	void AfterFreeze(RE::PlayerCharacter* a_pc)
	{
		StopQueuedSwings();
		bool cameUp = false, guard = false;
		for (std::size_t i = 0; i < 2; ++i) {
			const auto bit = static_cast<std::uint8_t>(1u << i);
			if (!(g_attackButtons & bit) || PhysicalDown(g_attackBehind[i].device, g_attackBehind[i].code).value_or(true)) continue;
			g_attackButtons &= ~bit;
			cameUp = true;
			guard |= i == 1;
		}
		if (!cameUp) return;
		if (GetConfig().logDiagnostics) logger::info("After a stop in time: an attack button came up meanwhile");
		if (!g_attackButtons) ResetHold();
		else if (EndsHold(g_attackButtons)) RequestHoldRelease();
		if (guard && a_pc && a_pc->IsBlocking() && g_blkRelease.handler && !g_blkRelease.pending) {
			g_blkRelease.pending = true;
			g_blkRelease.logged = false;
			g_blkRelease.at = std::chrono::steady_clock::now();
		}
	}

	static void ClearHold(bool glide)
	{
		if (g_holdStarted.load()) g_holdAtPause.store(static_cast<std::uint8_t>(g_releasing ? 2 : 1));
		g_jumpHoldWeapon.store(0);
		g_heavyJump.store(false);
		g_nativeDecided = false;
		g_holdStarted.store(false);
		g_releaseArmed.store(false);
		g_releaseSwing.store(false);
		g_releaseRun.store(false);
		g_releaseMove.store(false);
		g_releaseGround.store(false);
		g_sprintCover.store(false);
		g_sprintUnder.store(false);
		g_runOut.Reset();
		StopBashOut();
		g_dualMove.Reset();
		PublishHeldMovement(nullptr, false, 0.0f);
		g_attackButtons = 0;
		if (!glide) {
			g_moveButtons = 0;
			g_arrowButtons = 0;
			g_stickMoving = false;
		}
		g_releaseRequested = false;
		g_releasing = false;
		g_releaseElapsed = g_retryIn = 0.0f;
		g_smoothedMove = 0.0f;
		g_lastSentMove = -1.0f;
		if (!glide) g_boundAnimGraphs.clear();
		g_parryPending = false;
		g_pressIsPower = false;
		g_atkPending = false;
		g_atkPower = false;
		g_blkPending = false;
		g_rDecide = g_lDecide = false;
		g_latkPending = g_latkPower = false;
		g_tapRetry = 0.0f; g_tapRetryFlips = false;
		g_lightCombo = {};
		g_lightRetry = g_repeatTap = false;
		g_swings.Reset();
		g_releaseFor = g_retrySwing = 0;
		g_tapPending = false;
		g_seenSwings = g_swings.Last().count;
		g_powerPress = {};
		g_powerReceipt = {};
		g_chordReleased = false;
		g_lightHands = {};
		g_rUseLeft = false;
		g_lhHoldStage = 0;
		g_chordButtons = 0;
		g_chordHeldOnly = 0;
		g_dualChord = {};
		g_fistPair = false;
		g_blkDeferred = false;
		g_lmbDown = false;
		g_sheathe = {};
		g_holdLowered = false;
		g_rawAtkHeld = g_rawBlkHeld = false;
		g_chordRetry = 0.0f;
		g_nativeBlockCancelActive = false;
		g_nativeBlockCheckIn = -1.0f;
		g_swallowAtkUntilUp = false;
		g_swallowAtkPassUp = false;
		g_offHeld = false;
		g_pressOwner = -1;
		for (auto& b : g_real) {
			b.down = false;
			b.spent |= std::exchange(b.late, false);
		}
		ResetBowCancel();
		Blocking::ClearPlayerAttackCancel();
		if (g_dualBlockingActive) SetDualBlockState(RE::PlayerCharacter::GetSingleton(), false);
		{
			SpellGuard fresh{};
			for (int i = 0; i < 2; ++i) {
				fresh.keep[i] = g_spellGuard.keep[i];
				fresh.native[i] = g_spellGuard.native[i];
			}
			g_spellGuard = fresh;
		}
		g_leftSpellGuard.store(false);
	}

	void ResetHold()
	{
		ClearHold(false);
	}

	static void BeginGlide(RE::PlayerCharacter* pc)
	{
		auto* st = pc->AsActorState();
		const bool held = g_holdStarted.load() || g_holdAtPause.load() != 0;
		const bool active = st && !pc->IsDead() && !pc->IsInKillMove();
		const bool draw = active && (InBowDraw(pc) || InCrossbowAim(pc));
		const bool melee = active && !draw && (held || BashNow(st) || IsPlayerMeleeAttacking(pc));
		const bool block = active && !g_dualBlockingActive && (pc->IsBlocking() || st->actorState2.wantBlocking);
		g_atkNative = g_atkNative && g_rawAtkHeld;
		g_blkNative = g_blkNative && (g_rawBlkHeld || g_offHeld || g_blkRelease.pending);
		ClearHold(true);
		g_holdAtPause.store(0);
		g_holdViews.Reset();
		g_holdUnwanted.store(false);
		g_holdReleaseSent.store(false);
		g_bashPress = {};
		g_airTap[0] = g_airTap[1] = {};
		g_mouseSwapLatch = {};
		g_lmbHoldBlock = g_offHand = g_offBash = false;
		g_blkRelease = {};
		g_spellGuard = {};
		for (auto& buttons : g_waitForPress) buttons[0] = buttons[1] = true;
		for (auto& key : g_strikeKey) {
			const bool mute = key.on || key.mute;
			key = {};
			key.mute = mute;
		}
		if (block) {
			st->actorState2.wantBlocking = 0;
			SetAllGraphsInt(pc, "iWantBlock", 0);
			pc->NotifyAnimationGraph("blockStop");
		}
		if (melee || draw) {
			PoseEngine::DropHoldRaise();
			bool driven = false;
			if (melee && (held || (pc->GetGraphVariableBool("bAnimationDriven", driven) && driven))) pc->NotifyAnimationGraph("PowerAttackStop");
			if (draw) StopDrawForMove();
			else pc->NotifyAnimationGraph("attackStop");
			st->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kNone;
			EmitPlayerGraphEvent(pc, "attackStop");
		}
		if (GetConfig().logDiagnostics) logger::info("Paraglider: cleared attack input (melee={}, held={}, draw={}, guard={})", melee, held, draw, block);
	}

	static GuardKey::Way WayToBlock(RE::PlayerCharacter* a_pc)
	{
		using Way = GuardKey::Way;
		const auto* st = a_pc->AsActorState();
		if (BeastCombat::IsBeast(a_pc) || a_pc->IsOnMount() || !st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn) return Way::kButton;
		bool weapon = false, spell = false;
		IsHandWeaponOrH2H(a_pc->GetEquippedObject(true), weapon, spell);
		if (DualChordPair(a_pc) || (weapon && !a_pc->GetEquippedObject(false))) return Way::kGuard;
		return SpellGuardHands(a_pc) ? Way::kSpell : Way::kButton;
	}

	void SaddleGuard(RE::PlayerCharacter* a_pc, bool a_up)
	{
		if (auto* st = a_pc->AsActorState()) st->actorState2.wantBlocking = a_up ? 1 : 0;
		SetAllGraphsInt(a_pc, "iWantBlock", a_up ? 1 : 0);
		SetAllGraphsBool(a_pc, "IsBlocking", a_up);
	}

	void StopSaddleBlow(RE::PlayerCharacter* a_pc)
	{
		auto* st = a_pc->AsActorState();
		const int was = st ? static_cast<int>(st->GetAttackState()) : -1;
		Blocking::NotifyPlayerAttackCancelled();
		const bool stop = a_pc->NotifyAnimationGraph("attackStop");
		if (st) st->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kNone;
		EmitPlayerGraphEvent(a_pc, "attackStop");
		static int s_logs = 0;
		if (GetConfig().logDiagnostics && s_logs++ < 60) logger::info("Mounted block: a blow ends for the guard (attack state {}, attackStop accepted={})", was, stop);
	}

	bool SaddleStrike(bool a_left, bool a_down, float a_held, RE::INPUT_DEVICE a_device, std::uint32_t a_code)
	{
		return SendButton(a_left, a_down, a_held, a_device, a_code, Made::kTap, true);
	}

	bool BlockReleaseKept() { return g_blkRelease.pending; }

	void BlockKey(RE::PlayerCharacter* a_pc, bool a_down, RE::INPUT_DEVICE a_device, std::uint32_t a_code)
	{
		using Way = GuardKey::Way;
		auto& k = g_guardKey;
		if (GlideOwnsHands()) {
			k = {};
			k.down = k.spent = a_down;
			return;
		}
		if (MountedBlock::OnKey(a_pc, a_down)) a_down = false;
		if (!a_down && k.down && g_blkRelease.pending && g_blkRelease.device == k.device && g_blkRelease.code == k.code) a_down = true;
		if (!a_down && k.way == Way::kNone) {
			k.down = k.spent = false;
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		const auto* st = a_pc->AsActorState();
		const bool beast = BeastCombat::IsBeast(a_pc);
		const bool fresh = a_down && !k.down;
		if (fresh && k.way == Way::kNone) {
			k.device = a_device;
			k.code = a_code;
			k.beast = beast;
			k.spent = k.refused = false;
			k.early = !st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn;
		}
		k.down = a_down;
		if (a_down && beast != k.beast) k.spent = true;
		Way want = a_down && !k.spent ? WayToBlock(a_pc) : Way::kNone;

		if (want == Way::kButton && k.way != Way::kButton && !fresh && !CanNativeBlockNow(a_pc)) want = Way::kNone;

		if (want == Way::kButton && !beast && !Grip::IsStaffMelee() && st && st->GetWeaponState() == RE::WEAPON_STATE::kDrawn && (MagicHand(a_pc->GetEquippedObject(true)) || LeftWeaponBesideMagic(a_pc) || (MagicHand(a_pc->GetEquippedObject(false)) && !a_pc->GetEquippedObject(true)))) want = Way::kNone;
		const float held = std::chrono::duration<float>(now - k.at).count();
		if (want != k.way) {
			const auto was = std::exchange(k.way, want);
			const bool handOver = !a_down && was != Way::kSpell && RealDown(1) && !g_offHand && !g_offBash;
			if (was == Way::kButton && !handOver) {
				SendButton(true, false, held, k.device, k.code, Made::kKey, a_down);
				g_rawBlkHeld = false;
			} else if (was == Way::kGuard && !handOver) {
				g_rawBlkHeld = false;
				SetDualBlockState(a_pc, false);
			} else if (was == Way::kSpell) {
				LowerSpellGuard(a_pc, "key let go");
				g_spellGuard.key = false;
			}
			const bool again = std::exchange(k.refused, false);
			k.at = now;
			if (want == Way::kButton && !RealDown(1) && !SendButton(true, true, 0.0f, k.device, k.code, Made::kKey)) {
				k.way = Way::kNone;
				k.refused = true;
			} else if (want == Way::kGuard) {
				g_rawBlkDownT = now;
			}
			if (GetConfig().logDiagnostics && !(again && k.refused)) {
				static constexpr const char* kWays[] = { "nothing", "the game's block", "guard with both hands", "guard with weapon and spell" };
				static int s_logs = 0;
				if (s_logs++ < 300) logger::info("Block key: {} -> {}{} (R={} L={})", kWays[static_cast<int>(was)], kWays[static_cast<int>(want)], handOver ? ", the game's button goes on" : k.refused ? ", not possible now" : "",
					HandItemName(a_pc->GetEquippedObject(false)), HandItemName(a_pc->GetEquippedObject(true)));
			}
			if (want == Way::kButton) return;
		}
		if (k.way == Way::kButton) {
			if (k.early && CanNativeBlockNow(a_pc)) {
				k.early = false;
				if (!a_pc->IsBlocking() && held > 0.05f) {
					SendButton(true, false, held, k.device, k.code, Made::kKey, true);
					k.at = now;
					SendButton(true, true, 0.0f, k.device, k.code, Made::kKey);
					return;
				}
			}
			SendButton(true, true, std::max(0.001f, held), k.device, k.code, Made::kKey);
		} else if (k.way == Way::kGuard) {
			g_rawBlkHeld = true;
			g_rawBlkSeenT = now;
			auto* state = a_pc->AsActorState();
			if (g_dualBlockingActive) {
				if (state && !state->actorState2.wantBlocking) state->actorState2.wantBlocking = 1;
			} else if (state && !a_pc->IsInKillMove() && state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal) {
				SetDualBlockState(a_pc, true);
			}
		} else if (k.way == Way::kSpell && !g_spellGuard.up) {
			g_spellGuard.key = true;
			if (!SpellGuardStop(a_pc, true) && (GetConfig().attackCancelWithBlock || !IsPlayerMeleeAttacking(a_pc))) {
				g_spellGuard.late = true;
				g_spellGuard.at = k.at;
				RaiseSpellGuard(a_pc, SpellGuardHands(a_pc));
			}
		}
	}

	bool MouseSwapped(const RE::ButtonEvent& a_ev)
	{
		const auto& cfg = GetConfig();
		return cfg.dualWieldControls && cfg.dualWieldButtons == 1 && g_made == Made::kNo && a_ev.GetDevice() == RE::INPUT_DEVICE::kMouse && a_ev.GetIDCode() < 2 &&
			!CustomKeys::Set(CustomKeys::Action::kBlock, RE::INPUT_DEVICE::kMouse);
	}

	bool BothHandsKey() { return g_keyBoth; }

	void AttackKey(RE::PlayerCharacter* a_pc, bool a_both, bool a_down, RE::INPUT_DEVICE a_device, std::uint32_t a_code)
	{
		auto& k = g_strikeKey[a_both];
		if (GlideOwnsHands()) {
			k = {};
			k.mute = a_down;
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		const unsigned bit = a_both ? 0x20u : 0x10u;
		const char* name = a_both ? "Both hands key" : "Power attack key";
		const bool logs = GetConfig().logDiagnostics;
		const auto send = [&](bool a_left, bool a_press, float a_held) {
			g_keyBoth = a_both;
			const bool ok = SendButton(a_left, a_press, a_held, k.device, k.code, Made::kKey);
			g_keyBoth = false;
			return ok;
		};
		if (!k.on) {
			if (!a_down) k.mute = false;
			if (!a_down || k.mute) return;
			if (RealDown(0) || (g_offHand && RealDown(1)) || g_strikeKey[!a_both].on) {
				k.mute = true;
				if (logs) logger::info("{}: another attack button is down already", name);
				return;
			}
			k = {};
			k.on = true;
			k.device = a_device;
			k.code = a_code;
			k.at = now;
			g_attackButtons |= bit;
			const bool guard = g_dualBlockingActive || a_pc->IsBlocking() || g_guardKey.way != GuardKey::Way::kNone;
			const bool ground = !BeastCombat::IsBeast(a_pc) && ChordPowerAllowed(a_pc);
			if (!a_both && ground && !guard && !(CanDualWieldWeaponsNow(a_pc) ? !AttackCompat::OtherAttacks() : VpcDecidesHold(a_pc, false))) {
				g_chordAction = LeftWeaponOnly(a_pc) ? RE::DEFAULT_OBJECT::kActionLeftPowerAttack : RE::DEFAULT_OBJECT::kActionRightPowerAttack;
				QueueChord(a_pc, 0.8f);
				g_pairTheirs = false;
				g_pressT0 = now;
			} else {
				g_rDecide = g_atkPending = g_atkPower = false;

				const auto* st = a_pc->AsActorState();
				const bool offHand = !a_both && !guard && st && st->IsWeaponDrawn() && !BeastCombat::IsBeast(a_pc) && LeftWeaponBesideMagic(a_pc);
				if (offHand && !RealDown(1)) {
					g_lDecide = g_latkPending = g_latkPower = false;
					k.left = send(true, true, 0.0f);
				}
				if (!offHand) k.sent = send(false, true, 0.0f);
				if (a_both) {
					const bool saddle = a_pc->IsOnMount() && !MagicHand(a_pc->GetEquippedObject(false)) && !MagicHand(a_pc->GetEquippedObject(true));
					k.left = k.sent && !guard && !saddle && !Offsets::InMidair(a_pc) && (BeastCombat::IsBeast(a_pc) || !RightRangedWeapon(a_pc)) && send(true, true, 0.0f);
					if (saddle) k.least = 0.08f;
				} else if (offHand ? k.left && g_lDecide && g_latkPending : k.sent && g_rDecide && g_atkPending) {
					k.lead = HoldGate::PowerDelay() + 0.01f;
					g_pressT0 -= std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(k.lead));
					send(offHand, true, k.lead);
				} else {
					k.least = HoldGate::GamePowerDelay() + 0.05f;
				}
			}
			if (logs) {
				static int s_logs = 0;
				if (s_logs++ < 300) logger::info("{}: {} (R={} L={}, guard={}, in the air={})", name,
					!k.sent && !k.left ? (g_chordRetry > 0.0f ? "power attack asked for at once" : "not possible now") : k.sent && k.left ? "both buttons" : k.lead > 0.0f ? (k.left ? "left weapon, past the hold time" : "past the hold time") : k.left ? "as the block button" : "as the attack button",
					HandItemName(a_pc->GetEquippedObject(false)), HandItemName(a_pc->GetEquippedObject(true)), guard, Offsets::InMidair(a_pc));
			}
			return;
		}
		if (a_down) k.up = false;
		else if (!std::exchange(k.up, true)) {
			k.upAt = now;
			k.grip.last = now;
		}
		const float held = std::chrono::duration<float>(now - k.at).count();

		bool& pending = k.sent ? g_atkPending : g_latkPending;
		const bool waits = k.up && k.lead > 0.0f && pending && !g_dualBlockingActive &&
			now - k.upAt < std::chrono::milliseconds(800) + k.grip.Count(now);
		if (a_down || waits || held < k.least || (k.least > 0.0f && !k.given)) {
			k.given = held >= k.least;
			if (k.sent) send(false, true, k.lead + std::max(0.001f, held));
			if (k.left) send(true, true, k.lead + std::max(0.001f, held));
			return;
		}
		if (k.lead > 0.0f && pending) {
			pending = false;
			g_lhHoldStage = 0;
			if (logs) logger::info("{}: let go, the game did not take the power attack", name);
		}
		if (k.sent) send(false, false, k.lead + held);
		if (k.left) send(true, false, k.lead + held);
		g_attackButtons &= ~bit;
		if (EndsHold(g_attackButtons)) RequestHoldRelease();
		k = {};
	}

	bool GetRawMoveInput(float& x, float& y)
	{
		bool has = false;
		GetUnifiedMoveInput(x, y, has);
		return has;
	}

	bool GetSneakAttackMove(std::uint8_t& outDir8, float& outSpeed, bool& outMoving)
	{
		const auto mode = g_sneakAtkLegsMode.load(std::memory_order_relaxed);
		if (mode == 0) return false;
		outMoving = (mode >= 2);
		outDir8 = g_sneakAtkDir8.load(std::memory_order_relaxed);
		outSpeed = g_sneakAtkSpeed.load(std::memory_order_relaxed);
		return true;
	}

	void StopDrawForMove()
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		const bool drawing = InBowDraw(pc);
		pc->NotifyAnimationGraph("attackStop");
		AfterDrawStopped(pc, drawing);
	}

	int HoldGait()
	{
		return (IsHoldingAttack() || g_bowSprint.load() || g_blockSprint.load()) ? g_holdGait.load() : 0;
	}

	bool BowAimSprintable(RE::PlayerCharacter* a_pc)
	{
		const auto& cfg = GetConfig();
		auto* st = a_pc ? a_pc->AsActorState() : nullptr;
		auto* weapon = RightRangedWeapon(a_pc);
		if (!cfg.enabled || !cfg.bowDrawnSprint || !st || !weapon || !weapon->IsBow() || !IsBowAimState(st->GetAttackState())) {
			return false;
		}
		if (st->IsSneaking() || st->IsSwimming() || a_pc->IsOnMount() || a_pc->IsDead() || Dodge::IsDodging(a_pc)) return false;
		return !cfg.bowSprintNeedsRanger || HasRangerPerk(a_pc);
	}

	bool IsBlockSprinting()
	{
		return g_blockSprint.load();
	}

	int BlockSprintGuard()
	{
		return g_blockSprintGuard.load();
	}

	bool IsReleaseSwing()
	{
		return g_releaseSwing.load();
	}

	std::int64_t GroundReleaseHit()
	{
		return g_releaseGround.load() ? g_releaseLastHitAt.load() : g_runOut.watch.load() ? g_runOut.hitAt.load() : 0;
	}

	std::uint64_t ChainedLight(RE::PlayerCharacter* pc, float& blend)
	{
		if (!g_lightCombo.linked || !pc) return 0;
		if (std::chrono::steady_clock::now() - g_lightCombo.acceptedAt > std::chrono::milliseconds(95) ||
			g_lightHands != TapHands(pc) || !g_swings.armed || g_swings.armed != g_lightCombo.id) {
			g_lightCombo.linked = false;
			return 0;
		}
		blend = g_lightCombo.blend;
		return g_lightCombo.id;
	}

	bool IsGuardHeld()
	{
		return g_dualBlockingActive || BlockButtonHeld();
	}

	bool IsLeftSpellGuard()
	{
		return g_leftSpellGuard.load(std::memory_order_relaxed);
	}

	bool RunAfterSwing(int& gait, int& way)
	{
		gait = g_runOut.gait.load();
		way = g_runOut.way.load();
		return g_runOut.pose.load();
	}

	bool DualAttackStep(DualStep& out)
	{
		out.gait = g_dualMove.gait.load();
		out.angle = g_dualMove.angle.load();
		out.speed = g_dualMove.speed.load();
		out.full = g_dualMove.full.load();
		out.back = g_dualMove.back.load();
		out.swing = g_dualMove.swing.load();
		return g_dualMove.pose.load();
	}

	bool IsRunAfterSwing()
	{
		return g_runOut.move.load();
	}

	bool IsRunUnderSwing()
	{
		return g_runOut.under.load();
	}

	bool MoveAfterBash(int& way, bool& whole)
	{
		way = g_bashOut.way.load();
		whole = g_bashOut.whole.load();
		return g_bashOut.pose.load();
	}

	bool IsReleaseRun()
	{
		return g_releaseRun.load();
	}

	bool IsSprintUnderSwing()
	{
		return g_sprintUnder.load();
	}

	bool IsSprintCover()
	{
		return g_sprintCover.load();
	}

	bool IsBlockSprintBash()
	{
		return g_blockSprintBash.load();
	}

	bool BlockSprintable(RE::PlayerCharacter* a_pc)
	{
		const auto& cfg = GetConfig();
		auto* st = a_pc ? a_pc->AsActorState() : nullptr;
		if (g_leftSpellGuard.load()) return false;
		if (!cfg.enabled || !cfg.blockSprint || !st || !(g_dualBlockingActive || (BlockButtonHeld() && CanNativeBlockNow(a_pc)))) return false;
		if (st->IsSneaking() || st->IsSwimming() || a_pc->IsOnMount() || a_pc->IsDead() || Dodge::IsDodging(a_pc)) return false;

		if (st->IsSprinting() && !g_blockSprint.load()) {
			auto* left = a_pc->GetEquippedObject(true);
			auto* armor = left ? left->As<RE::TESObjectARMO>() : nullptr;
			static auto* s_perk = RE::TESForm::LookupByID<RE::BGSPerk>(0x00058F6A);
			if (armor && armor->IsShield() && s_perk && a_pc->HasPerk(s_perk)) return false;
		}
		return true;
	}

	float LastGroundVelocity(float& x, float& y)
	{
		return AppliedSpeed(x, y);
	}

	float RunLegSpeed()
	{
		if (const float legs = g_runOut.legs.load(); legs >= 0.0f) return legs;
		return g_dualMove.legs.load();
	}

	float BlockLegSpeed()
	{
		return g_cancelGlide.legSpeed.load();
	}

	float BowSprintLegYaw()
	{
		return g_bowLegYaw.load();
	}

	bool IsBowSprintCarry()
	{
		return g_bowCarry.load();
	}

	bool IsBowShotOver()
	{
		return g_bowShotOver.load();
	}

	void NoteSprintClipStarted()
	{
		g_sprintClipAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
	}

	bool IsBowSprinting()
	{
		return g_bowSprint.load();
	}

	float HoldMoveSpeed()
	{
		return g_holdMoveSpeed.load();
	}

	bool HoldWalk(float& way)
	{
		way = g_holdWay.load();
		return g_holdWalks.load() && IsHoldingAttack();
	}

	namespace
	{
		struct RunOutInput
		{
			float ix, iy, dt;
			bool hasInput, body, attack, sprint, taken;
		};

		bool UpdateRunOut(RE::PlayerCharacter* pc, const RE::ActorState* st, const RunOutInput& in)
		{
			using Clock = std::chrono::steady_clock;
			using Part = RunOut::Part;
			using std::chrono::milliseconds;
			static Clock::time_point s_armedAt{}, s_seen{}, s_coverAt{}, s_endAt{}, s_tailAt{}, s_wayAt{};
			static bool s_up = false, s_press = false, s_low = false, s_air = false, s_had = false, s_under = false, s_multi = false;
			static int s_way = 0;
			auto& s_speeds = g_moveSpeeds;
			static float s_steady = 0.0f, s_lastSpeed = 0.0f;
			auto& run = g_runOut;
			const bool log = GetConfig().logDiagnostics;
			const auto now = Clock::now();
			const auto ms = [](Clock::duration d) { return std::chrono::duration_cast<milliseconds>(d).count(); };
			const auto atk = st->GetAttackState();
			const bool melee = atk >= RE::ATTACK_STATE_ENUM::kDraw && atk <= RE::ATTACK_STATE_ENUM::kFollowThrough;
			const auto* process = pc->GetActorRuntimeData().currentProcess;
			const auto* attack = process && process->high ? process->high->attackData.get() : nullptr;
			const bool power = melee && attack && attack->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack);
			if (atk != RE::ATTACK_STATE_ENUM::kNone) s_seen = now;
			else s_air = false;
			if (melee && Offsets::InMidair(pc)) s_air = true;

			float yaw = 0.0f;
			if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->currentState && cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson)) {
				yaw = static_cast<RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.x;
			}
			const int way = !in.hasInput || TDMBuiltin::TurnsToInput() ? 0 : (static_cast<int>(std::lround((yaw + std::atan2(in.ix, in.iy)) / 0.7853982f)) % 8 + 8) % 8;
			const auto side = [](int w) { return w == 0 || w == 1 || w == 7 ? 0 : w == 2 || w == 6 ? 1 : 2; };
			const auto* ctl = RE::PlayerControls::GetSingleton();
			const float push = std::min(1.0f, std::hypot(in.ix, in.iy)), game = g_cancelGlide.gameSpeed.load();
			const int gait = (!ctl || ctl->data.running) && push > 0.6f && !pc->IsOverEncumbered() ? 1 : 0;
			auto* avo = pc->AsActorValueOwner();
			const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
			if (run.part == Part::kNone && in.body && !in.taken && in.hasInput && push > 0.95f && !st->IsSprinting() && HoldGait() == 0 && now - s_seen > milliseconds(400) && game > 30.0f) {
				s_steady = std::abs(game - s_lastSpeed) < 4.0f ? s_steady + in.dt : 0.0f;
				if (s_steady > 0.35f && game < 600.0f) {
					auto& known = s_speeds[gait][side(way)];
					known = known > 0.0f ? known + (game - known) * 0.1f : game;
				}
			} else {
				s_steady = 0.0f;
			}
			s_lastSpeed = game;
			const auto speed = [&](int g, int w) {
				static constexpr float kDefault[2][3]{ { 85.0f, 80.0f, 70.0f }, { 325.0f, 320.0f, 205.0f } };
				const float known = s_speeds[g][side(w)];
				return known > 0.0f ? known : kDefault[g][side(w)] * sm;
			};
			const auto stop = [&](const char* why) {
				if (log && run.part != Part::kNone && run.part != Part::kSwing) {
					static int s_logs = 0;
					if (s_logs++ < 60) logger::info("Run after a power attack: {} {} ms after the pose came in", why, ms(now - s_coverAt));
				}
				run.part = Part::kNone;
			};
			const auto endSwing = [&] {
				const bool ok = pc->NotifyAnimationGraph("attackStop");
				pc->SetGraphVariableBool("bAnimationDriven", false);
				return ok;
			};
			bool toSprint = false;
			if (!in.body || in.taken) stop("something else has him,");
			if (atk == RE::ATTACK_STATE_ENUM::kNone || atk == RE::ATTACK_STATE_ENUM::kDraw) run.hits.store(0);
			if (!in.body || in.taken || atk == RE::ATTACK_STATE_ENUM::kNone || atk == RE::ATTACK_STATE_ENUM::kDraw) s_had = false;

			const bool multi = power && MultiHitAttack(pc);
			const bool early = atk <= RE::ATTACK_STATE_ENUM::kSwing && (run.part == Part::kNone || (run.part == Part::kSwing && atk == RE::ATTACK_STATE_ENUM::kDraw && run.hitAt.load() != 0));
			if (in.body && !in.taken && !s_air && power && (early || (multi && !s_had && run.part == Part::kNone))) {
				run.part = Part::kSwing;
				if (early && !multi) run.hits.store(0);
				run.hitAt.store(run.hits.load() > 0 ? run.anyHitAt.load() : 0);
				s_armedAt = now;
				s_up = s_press = s_under = false;
				s_multi = multi;
				static int s_logs = 0;
				if (log && multi && s_logs++ < 40) logger::info("Run after a power attack: '{}' is watched from attack state {} on, {} hits so far", CurrentAttackName(pc), static_cast<int>(atk), run.hits.load());
			}
			if (run.part != Part::kNone) s_had = true;
			const bool over = now - s_seen > milliseconds(100);
			if (run.part == Part::kSwing) {
				if (!in.attack) s_up = true;
				else if (s_up) s_press = true;
				const auto hit = run.hitAt.load();
				const auto sinceHit = now - Clock::time_point(Clock::duration(hit));
				const bool legsBack = hit != 0 && LastHitOver(pc, hit) && (PoseEngine::SwingBackAt() > hit || sinceHit > milliseconds(900));

				const bool lastHit = hit != 0 && multi && LastHitThrough(hit);
				if (!over && !power && !(s_multi && atk == RE::ATTACK_STATE_ENUM::kNone)) {
					run.part = Part::kNone;
				} else if (hit != 0 && (legsBack || lastHit || over) && in.hasInput && !in.attack && !s_press) {
					if (in.sprint) {
						run.part = Part::kNone;
						toSprint = true;
					} else {
						run.part = over ? Part::kCarry : Part::kCover;
						s_under = lastHit && !legsBack && !over;
						run.gait.store(gait);
						run.way.store(way);
						s_way = way;
						s_wayAt = s_coverAt = s_endAt = now;
						s_low = false;
					}
					static int s_logs = 0;
					if (log && s_logs++ < 60) {
						logger::info("Run after a power attack: {} comes in {} ms after the hit ({}; '{}', way {}, {:.0f} u/s, he moves at {:.0f})", toSprint ? "the sprint" : gait == 1 ? "the run" : "the walk", ms(sinceHit),
							legsBack ? "his legs are back" : over ? "the swing ended by itself" : "the last hit is through", CurrentAttackName(pc), way, speed(gait, way) * push, game);
					}
				} else if (over) {
					run.part = Part::kNone;
					static int s_logs = 0;
					if (log && s_multi && s_logs++ < 40) {
						logger::info("Run after a power attack: none after both weapons ({}; {} hits)", hit == 0 ? "no hit seen" : !in.hasInput ? "no direction held" : "an attack button was pressed", run.hits.load());
					}
				}
			} else if (run.part != Part::kNone) {
				if (way != s_way) {
					s_way = way;
					s_wayAt = now;
				} else if (way != run.way.load() && now - s_wayAt > milliseconds(60)) {
					run.way.store(way);
				}
				if (in.attack) {
					stop("the next attack,");
				} else if (!in.hasInput) {
					if (run.part == Part::kCover && s_under && !over && g_attackWinAt.load() < run.hitAt.load()) {
						stop("no more input, the swing goes on,");
						run.part = Part::kSwing;
					} else {
						if (run.part == Part::kCover && !over && now - s_coverAt > milliseconds(120)) endSwing();
						stop("no more input,");
					}
				} else if (run.part == Part::kCover) {
					const auto since = now - s_coverAt;
					const bool shown = !s_under ? since > milliseconds(430) : (since > milliseconds(800) && now - Clock::time_point(Clock::duration(run.hitAt.load())) > milliseconds(800)) || (since > milliseconds(520) && g_attackWinAt.load() > run.hitAt.load());
					if (over || shown) {
						const bool ok = !over && endSwing();
						run.part = Part::kCarry;
						s_endAt = over ? s_seen : now;
						s_low = false;
						static int s_logs = 0;
						if (log && s_logs++ < 60) logger::info("Run after a power attack: the swing ended {} ms after the pose came in ({}, attackStop accepted={})", ms(now - s_coverAt), over ? "by itself" : "under it", ok);
					}
				} else if (run.part == Part::kCarry) {
					const auto since = now - s_endAt;
					const float target = speed(run.gait.load(), run.way.load()) * push;
					if (game < 0.5f * target) s_low = true;
					const bool caught = since > milliseconds(120) && game >= 0.75f * target && (s_low || since > milliseconds(350));
					if (atk != RE::ATTACK_STATE_ENUM::kNone && since > milliseconds(120)) {
						stop("another attack,");
					} else if (caught || since > milliseconds(900)) {
						run.part = Part::kTail;
						s_tailAt = now;
						static int s_logs = 0;
						if (log && s_logs++ < 60) logger::info("Run after a power attack: the game's own has him {} ms after the swing ({:.0f} of {:.0f} u/s{})", ms(since), game, target, caught ? "" : ", time limit");
					}
				} else if (atk != RE::ATTACK_STATE_ENUM::kNone || now - s_tailAt > milliseconds(600) ||
						   (now - s_tailAt > milliseconds(250) && (PoseEngine::RunCoverInStep() || st->IsSprinting() || gait != run.gait.load()))) {
					run.part = Part::kNone;
				}
			}
			run.speed.store(speed(run.gait.load(), run.way.load()));
			run.watch.store(run.part == Part::kSwing);
			run.under.store(s_under && run.part != Part::kNone);
			run.move.store(run.part == Part::kCover || run.part == Part::kCarry);
			run.pose.store(run.part == Part::kCover || run.part == Part::kCarry || run.part == Part::kTail);
			run.legs.store(run.pose.load() && in.hasInput ? run.speed.load() * push : -1.0f);
			return toSprint;
		}

		struct BashOutInput
		{
			float ix, iy, dt;
			bool hasInput, body, guard, graphBlocking;
		};

		void UpdateBashOut(RE::PlayerCharacter* pc, const RE::ActorState* st, const BashOutInput& in)
		{
			using Clock = std::chrono::steady_clock;
			using Part = BashOut::Part;
			using std::chrono::milliseconds;
			static Clock::time_point s_bashAt{}, s_seen{}, s_endAt{}, s_tailAt{}, s_wayAt{}, s_startAt{}, s_groundAt{}, s_airAt{}, s_attackAt{};
			static std::uint32_t s_starts = 0;
			static bool s_wasBash = false, s_low = false, s_landed = false;
			static int s_way = 0, s_logs = 0;
			static float s_x = 0.0f, s_y = 0.0f, s_ax = 0.0f, s_ay = 0.0f, s_from = 0.0f;
			static float s_speeds[2][3]{};
			static float s_steady = 0.0f, s_lastSpeed = 0.0f;
			auto& b = g_bashOut;
			const auto now = Clock::now();
			const auto ms = [](Clock::duration d) { return std::chrono::duration_cast<milliseconds>(d).count(); };
			const bool log = GetConfig().logDiagnostics;
			const auto atk = st->GetAttackState();
			const bool strike = PoseEngine::BashRuns();
			const bool bashing = strike || atk == RE::ATTACK_STATE_ENUM::kBash;

			static bool s_rest = false;
			if (bashing) s_rest = true;
			else if (atk == RE::ATTACK_STATE_ENUM::kNone || atk == RE::ATTACK_STATE_ENUM::kDraw || atk >= RE::ATTACK_STATE_ENUM::kBowDraw || now - s_seen > milliseconds(600)) s_rest = false;
			const bool otherAttack = !bashing && !s_rest && atk != RE::ATTACK_STATE_ENUM::kNone;
			const bool air = Offsets::InMidair(pc);
			const auto stop = [&](const char* why, float blend) {
				if (b.part != Part::kNone) {
					if (log && s_logs++ < 120) logger::info("Bash on the move: {} {} ms after he was taken over ({:.0f} u/s, the game's own {:.0f})", why, ms(now - s_startAt), std::hypot(s_x, s_y), g_cancelGlide.gameSpeed.load());
					if (blend > 0.0f && b.move.load()) StartMoveBlend(blend, "bash on the move ends");
				}
				StopBashOut();
			};
			if (atk != RE::ATTACK_STATE_ENUM::kNone) s_attackAt = now;
			if (bashing) s_seen = now;
			const std::uint32_t starts = PoseEngine::BashStarts();
			if ((bashing && !s_wasBash) || starts != s_starts) {
				s_bashAt = now;
				s_from = std::hypot(s_x, s_y);
				if (b.part == Part::kCarry || b.part == Part::kTail) {
					if (b.part == Part::kTail) AppliedSpeed(s_x, s_y);
					s_from = std::hypot(s_x, s_y);
					b.part = Part::kBash;
					s_landed = s_landed && now - s_airAt < milliseconds(100);
				}
			}
			s_starts = starts;
			s_wasBash = bashing;

			float yaw = 0.0f;
			const auto* cam = RE::PlayerCamera::GetSingleton();
			const bool third = cam && cam->currentState && cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson);
			if (third) yaw = static_cast<const RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.x;
			const float turn = !in.hasInput || (!in.guard && TDMBuiltin::TurnsToInput()) ? 0.0f : yaw + std::atan2(in.ix, in.iy);
			const int way = (static_cast<int>(std::lround(turn / 0.7853982f)) % 8 + 8) % 8;
			const int side = way == 0 || way == 1 || way == 7 ? 0 : way == 2 || way == 6 ? 1 : 2;
			const float push = std::min(1.0f, std::hypot(in.ix, in.iy)), game = g_cancelGlide.gameSpeed.load();
			const auto* ctl = RE::PlayerControls::GetSingleton();
			const int gait = (!ctl || ctl->data.running) && push > 0.6f && !pc->IsOverEncumbered() ? 1 : 0;
			auto* avo = pc->AsActorValueOwner();
			const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
			if (b.part == Part::kNone && in.body && !air && !in.guard && !in.graphBlocking && in.hasInput && push > 0.95f && !st->IsSprinting() && HoldGait() == 0 && now - s_attackAt > milliseconds(400) && game > 30.0f) {
				s_steady = std::abs(game - s_lastSpeed) < 4.0f ? s_steady + in.dt : 0.0f;
				if (s_steady > 0.35f && game < 600.0f) {
					auto& known = s_speeds[gait][side];
					known = known > 0.0f ? known + (game - known) * 0.1f : game;
				}
			} else {
				s_steady = 0.0f;
			}
			s_lastSpeed = game;
			static constexpr float kDefault[2][3]{ { 85.0f, 80.0f, 70.0f }, { 325.0f, 320.0f, 205.0f } };
			constexpr float kGuardWalk = 88.0f;
			const float measured = s_speeds[gait][side], own = (in.guard ? kGuardWalk * sm : measured > 0.0f ? measured : kDefault[gait][side] * sm) * push;

			static float s_runX = 0.0f, s_runY = 0.0f;
			static Clock::time_point s_runAt{};
			if (!bashing && !air && b.part == Part::kNone) {
				float x = 0.0f, y = 0.0f;
				if (AppliedSpeed(x, y) > 40.0f) {
					s_runX = x;
					s_runY = y;
					s_runAt = now;
				}
			}

			if (const bool theirs = !PoseEngine::OwnBash(); !in.body || otherAttack || theirs) {
				stop(otherAttack ? "another attack," : in.body ? "the bash is another mod's," : "something else has him,", in.body ? 0.20f : 0.0f);
				if (!in.body || theirs) s_airAt = s_seen = {};
				return;
			}
			if (air) {
				s_airAt = now;
				if (b.part != Part::kNone && now - s_groundAt > milliseconds(120)) stop("off the ground", 0.0f);
				if (b.part == Part::kNone) {
					const bool ready = bashing && in.hasInput;
					b.velX.store(g_airVelX.load());
					b.velY.store(g_airVelY.load());
					b.controller.store(ready ? pc->GetCharController() : nullptr);
					b.way.store(way);
					b.whole.store(false);
					b.pose.store(ready && third);
					return;
				}
			} else {
				s_groundAt = now;
			}
			if (b.part == Part::kNone) {
				if (!in.hasInput || !(bashing || now - s_seen < milliseconds(250))) {
					StopBashOut();
					return;
				}
				s_landed = now - s_airAt < milliseconds(100);
				s_from = AppliedSpeed(s_x, s_y);
				if (!s_landed && s_from < 40.0f && now - s_runAt < milliseconds(150)) {
					s_x = s_runX;
					s_y = s_runY;
					s_from = std::hypot(s_x, s_y);
				}
				s_ax = s_ay = 0.0f;
				b.part = bashing ? Part::kBash : Part::kCarry;
				s_startAt = s_wayAt = now;
				if (!bashing) s_endAt = s_seen;
				s_way = way;
				s_low = false;
				b.way.store(way);
				g_moveBlend.w.store(1.0f);
				StartMoveTrace(s_landed ? "bash landed on the move" : "bash on the move", s_from);
				if (log && s_logs++ < 120) {
					bool driven = false;
					pc->GetGraphVariableBool("bAnimationDriven", driven);
					logger::info("Bash on the move: {} at {:.0f} u/s, way {}, goes on at {:.0f} ({}; attack state {}, bash clip {}, animation driven {}, turns to the input {})", s_landed ? "landed" : "starts", s_from, way, own,
						in.guard ? "guard" : gait == 1 ? "run" : "walk", static_cast<int>(atk), strike, driven, TDMBuiltin::TurnsToInput());
				}
			}

			if (way != s_way) {
				s_way = way;
				s_wayAt = now;
			} else if (way != b.way.load() && now - s_wayAt > milliseconds(60)) {
				b.way.store(way);
			}
			const auto hitAt = Clock::time_point(Clock::duration(b.hitAt.load()));
			const bool hit = b.hitAt.load() != 0 && hitAt >= s_bashAt;
			const bool blown = !bashing || (hit && now - hitAt > milliseconds(60)) || now - s_bashAt > milliseconds(700);
			if (b.part == Part::kBash && !bashing) {
				b.part = Part::kCarry;
				s_endAt = now;
				s_low = false;
				if (log && s_logs++ < 120) logger::info("Bash on the move: the bash is over {} ms after its start (hit seen {}), he moves at {:.0f} u/s, the game's own {:.0f}", ms(now - s_bashAt), hit, std::hypot(s_x, s_y), game);
			}
			if (b.part != Part::kTail) {
				float to = !in.hasInput ? 0.0f : in.guard ? own : blown ? own : own * 0.6f;
				if (!blown) to = std::min(to, s_from);
				const float dir = pc->GetAngleZ() + turn, tx = std::sin(dir) * to, ty = std::cos(dir) * to;

				const float slow = s_landed && in.hasInput ? 0.34f : 0.13f;
				const float w = 2.0f / (to < std::hypot(s_x, s_y) ? slow : 0.17f), dt = std::clamp(in.dt, 0.0f, 0.05f), e = std::exp(-w * dt);
				const auto ease = [&](float& v, float& a, float goal) {
					const float d = v - goal, k = a + w * d;
					v = goal + (d + k * dt) * e;
					a = (a - w * k * dt) * e;
				};
				ease(s_x, s_ax, tx);
				ease(s_y, s_ay, ty);
			}
			const float speed = std::hypot(s_x, s_y);
			if (!in.hasInput && speed < 8.0f) {
				stop("no more input,", 0.0f);
				return;
			}
			if (b.part == Part::kCarry) {
				const auto since = now - s_endAt;
				if (game < 0.5f * own) s_low = true;
				const bool caught = in.hasInput && since > milliseconds(120) && game >= 0.88f * own && (s_low || since > milliseconds(350)) && (!in.guard || in.graphBlocking);
				if (caught || since > milliseconds(1100)) {
					b.part = Part::kTail;
					s_tailAt = now;
					StartMoveBlend(0.25f, "the game's own after a bash");
					if (log && s_logs++ < 120) logger::info("Bash on the move: the game's own has him {} ms after the bash ({:.0f} of {:.0f} u/s{})", ms(since), game, own, caught ? "" : ", time limit");
				}
			} else if (b.part == Part::kTail && now - s_tailAt > milliseconds(250)) {
				StopBashOut();
				return;
			}
			const bool move = b.part != Part::kTail;
			b.velX.store(s_x);
			b.velY.store(s_y);
			b.gait.store(speed > 160.0f * sm ? 1 : 0);
			b.controller.store(move ? pc->GetCharController() : nullptr);
			b.move.store(move);
			b.pose.store(third && in.hasInput && speed > 15.0f);

			b.whole.store(!in.guard && (b.part != Part::kBash || (hit && now - hitAt > milliseconds(350))));
		}

		void UpdateDualMove(RE::PlayerCharacter* pc, const RE::ActorState* st, float dt)
		{
			using Clock = std::chrono::steady_clock;
			using Part = DualMove::Part;
			using std::chrono::milliseconds;
			static Clock::time_point s_startAt{}, s_seen{}, s_overAt{}, s_tailAt{};
			static bool s_hadKeys = false;
			static float s_turn = 0.0f;
			auto& d = g_dualMove;
			const auto& cfg = GetConfig();
			const auto now = Clock::now();
			static int s_logs = 0;
			const bool log = cfg.logDiagnostics && s_logs < 160;
			const auto say = [&](std::string_view what) {
				if (!log) return;
				++s_logs;
				logger::info("Dual attack on the move: {} ({} ms in, {:.0f} u/s, {:.0f} deg off his facing, the game's own {:.0f})", what, std::chrono::duration_cast<milliseconds>(now - s_startAt).count(),
					std::hypot(d.x, d.y), d.angle.load() * 57.29578f, g_cancelGlide.gameSpeed.load());
			};
			const auto oneHanded = [&](bool left) {
				auto* obj = pc->GetEquippedObject(left);
				const auto* w = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
				return w && w->GetWeaponType() >= RE::WEAPON_TYPE::kOneHandSword && w->GetWeaponType() <= RE::WEAPON_TYPE::kOneHandMace;
			};
			auto* controls = RE::PlayerControls::GetSingleton();
			auto* map = RE::ControlMap::GetSingleton();
			const bool body = pc && st && cfg.dualAttackMove && !PoseEngine::OtherDual() && !AttackCompat::OtherAttacks() && map && map->IsMovementControlsEnabled() && st->IsWeaponDrawn() && !st->IsStaggered() &&
				st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal && st->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && !st->IsSneaking() && !st->IsSwimming() &&
				!Offsets::InMidair(pc) && !pc->IsOnMount() && !pc->IsDead() && !pc->IsInKillMove() && !Dodge::IsDodging(pc) && !pc->IsBlocking() && !g_dualBlockingActive &&
				!IsHoldingAttack() && !g_blockSprint.load() && !g_runOut.move.load() && !TDMBuiltin::IsPlayerAIControlled(pc);
			if (!body || (d.part != Part::kNone && !(oneHanded(false) && oneHanded(true)))) {
				if (d.part != Part::kNone) say("something else has him");
				d.Reset();
				return;
			}
			const auto atk = st->GetAttackState();
			const bool melee = atk >= RE::ATTACK_STATE_ENUM::kDraw && atk <= RE::ATTACK_STATE_ENUM::kFollowThrough;
			const std::string_view name = melee ? CurrentAttackName(pc) : std::string_view{};
			const bool sent = atk == RE::ATTACK_STATE_ENUM::kNone && now - d.sentAt < milliseconds(120);
			const bool swing = (sent || (melee && _stricmp(name.empty() ? "" : name.data(), "attackStartDualWield") == 0)) && oneHanded(false) && oneHanded(true);
			if (d.part == Part::kNone && !swing) return;

			float ix = 0.0f, iy = 0.0f;
			bool keys = false;
			GetUnifiedMoveInput(ix, iy, keys);
			auto* cam = RE::PlayerCamera::GetSingleton();
			float yaw = pc->GetAngleZ();
			if (cam && cam->currentState && cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson)) {
				yaw += static_cast<RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.x;
			}
			const float push = std::min(1.0f, std::hypot(ix, iy)), to = yaw + std::atan2(ix, iy);
			const auto off = [&](float dir) { return std::remainder(dir - pc->GetAngleZ(), 6.2831853f); };
			const int gait = (!controls || controls->data.running) && push > 0.6f && !pc->IsOverEncumbered() ? 1 : 0;

			if (swing && d.part != Part::kSwing) {
				const bool on = d.part != Part::kNone;
				s_startAt = s_seen = now;
				s_hadKeys = false;
				if (!on) {
					d.ax = d.ay = 0.0f;
					AppliedSpeed(d.x, d.y);
				}
				d.part = Part::kSwing;
			}
			static auto s_atk = RE::ATTACK_STATE_ENUM::kNone;
			const bool again = d.part == Part::kSwing && swing && now - s_startAt > milliseconds(200) &&
				(d.sentAt > s_startAt + milliseconds(100) || (atk <= RE::ATTACK_STATE_ENUM::kSwing && s_atk >= RE::ATTACK_STATE_ENUM::kHit));
			s_atk = atk;
			if (again) s_startAt = now;
			if (d.part == Part::kSwing) {
				if (swing) {
					s_seen = now;
				} else if (atk != RE::ATTACK_STATE_ENUM::kNone) {
					say(std::format("'{}' follows", name));
					d.Reset();
					return;
				} else if (now - s_seen > milliseconds(60)) {
					if (!d.move.load() && !keys) {
						d.Reset();
						return;
					}
					d.part = Part::kCarry;
					s_overAt = s_seen;
					say("the swing is over, he goes on");
				}
			}

			const float rel = std::abs(off(to)) * 57.29578f;
			const int side = rel < 67.5f ? 0 : rel < 112.5f ? 1 : 2;
			static constexpr float kDefault[2][3]{ { 85.0f, 80.0f, 70.0f }, { 325.0f, 320.0f, 205.0f } };
			auto* avo = pc->AsActorValueOwner();
			const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
			const float full = (g_moveSpeeds[gait][side] > 0.0f ? g_moveSpeeds[gait][side] : kDefault[gait][side] * sm) * push;
			float scale = 1.0f;
			if (auto* c = pc->GetCharController(); !c || !Movement::GetGroundSpeedScale(c->context, scale)) scale = 1.0f;
			const float wish = keys ? full * scale : 0.0f;

			const float speedNow = std::hypot(d.x, d.y);
			const bool moving = keys || speedNow > 12.0f;
			if (d.part == Part::kSwing || d.part == Part::kCarry) {
				if (moving && !d.move.load() && (keys || now - s_startAt < milliseconds(100))) d.move.store(true);
				else if (!moving && d.move.load()) d.move.store(false);
				if (d.move.load()) {
					constexpr float kPull = 14.0f;
					for (float left = std::clamp(dt, 0.0f, 0.1f); left > 0.0f; left -= 0.01f) {
						const float h = std::min(left, 0.01f);
						d.ax += (kPull * kPull * (std::sin(to) * wish - d.x) - 2.0f * kPull * d.ax) * h;
						d.ay += (kPull * kPull * (std::cos(to) * wish - d.y) - 2.0f * kPull * d.ay) * h;
						d.x += d.ax * h;
						d.y += d.ay * h;
					}
				} else {
					d.x = d.y = d.ax = d.ay = 0.0f;
				}
			}
			if (d.move.load() && std::hypot(d.x, d.y) > 20.0f) s_turn = off(std::atan2(d.x, d.y));
			else if (keys) s_turn = off(to);
			d.angle.store(s_turn);
			d.speed.store(std::hypot(d.x, d.y));
			d.full.store(d.part == Part::kSwing ? full * scale : full);
			if (keys || d.part == Part::kNone) d.gait.store(gait);

			if (d.part == Part::kSwing && keys != s_hadKeys) {
				say(keys ? (gait == 1 ? "he runs" : "he walks") : "the move keys are let go");
				s_hadKeys = keys;
			}
			if (d.part == Part::kCarry) {
				const float game = g_cancelGlide.gameSpeed.load();
				const auto since = now - s_overAt;
				if (atk != RE::ATTACK_STATE_ENUM::kNone) {
					say(std::format("the next attack '{}'", name));
					d.Reset();
					return;
				}
				if (!moving) {
					say("he stands");
					d.Reset();
					return;
				}

				const bool caught = keys && since > milliseconds(150) && game >= 0.85f * full;
				if (caught || since > milliseconds(900)) {
					say(caught ? "the game's own has him" : "time limit, the game has him");
					d.part = Part::kTail;
					s_tailAt = now;
					d.move.store(false);
				}
			} else if (d.part == Part::kTail) {
				if (atk != RE::ATTACK_STATE_ENUM::kNone || !keys || now - s_tailAt > milliseconds(600) || (now - s_tailAt > milliseconds(200) && (PoseEngine::RunCoverInStep() || st->IsSprinting()))) {
					d.Reset();
					return;
				}
				float x = 0.0f, y = 0.0f;
				d.speed.store(AppliedSpeed(x, y));
				if (d.speed.load() > 20.0f) d.angle.store(off(std::atan2(x, y)));
			}

			const bool recovered = g_attackWinAt.load() > s_startAt.time_since_epoch().count() && now - Clock::time_point(Clock::duration(g_attackWinAt.load())) > milliseconds(200);
			d.swing.store(d.part == Part::kSwing);
			d.legs.store(d.part != Part::kSwing && keys ? full : -1.0f);
			d.back.store(d.part != Part::kSwing || (recovered && keys && g_attackButtons == 0));
			d.pose.store(d.part == Part::kTail || (d.move.load() && (keys || std::hypot(d.x, d.y) > 45.0f)));
		}

		void WatchFirstPerson(RE::PlayerCharacter* pc, RE::ActorState* st, float dt)
		{
			static bool s_known = false, s_first = false, s_vecWorks = false;
			static float s_busy = 0.0f, s_wrong = 0.0f, s_noAttack = 0.0f, s_retry = 0.0f, s_keys = 0.0f, s_nextLog = 0.0f;
			static int s_tries = 0;
			const bool log = GetConfig().logDiagnostics;
			auto* cam = RE::PlayerCamera::GetSingleton();
			auto* controls = RE::PlayerControls::GetSingleton();
			auto* map = RE::ControlMap::GetSingleton();
			if (!cam || !controls || !map || !st) return;
			const bool first = cam->IsInFirstPerson() && !BeastFirstPerson::Active() && !BeastFirstPerson::Changing();
			const bool changed = s_known && first != s_first;
			s_known = true;
			s_first = first;
			if (changed) {
				g_lastSentMove = -1.0f;
				s_busy = s_wrong = s_retry = s_keys = 0.0f;
				s_tries = 0;
			}
			const auto& in = controls->data.moveInputVec;
			const float input = std::hypot(in.x, in.y);

			const bool keys = g_moveButtons || g_arrowButtons || g_stickMoving;
			if (keys && input > 0.05f) s_vecWorks = true;
			s_keys = keys && input < 0.01f && s_vecWorks && map->IsMovementControlsEnabled() ? s_keys + dt : 0.0f;
			if (s_keys > 0.25f) {
				s_keys = 0.0f;
				const bool arrowDown = ((::GetAsyncKeyState(VK_UP) | ::GetAsyncKeyState(VK_DOWN) | ::GetAsyncKeyState(VK_LEFT) | ::GetAsyncKeyState(VK_RIGHT)) & 0x8000) != 0;
				if (g_moveButtons || g_stickMoving || !arrowDown) {
					static int s_keyLogs = 0;
					if (log && s_keyLogs++ < 20) logger::info("Move keys {:X} still set without any input, cleared", g_moveButtons | g_arrowButtons);
					g_moveButtons = 0;
					g_stickMoving = false;
					if (!arrowDown) g_arrowButtons = 0;
				}
			}

			if (!first && !changed) return;

			bool attacking = false, driven = false;
			pc->GetGraphVariableBool("IsAttacking", attacking);
			pc->GetGraphVariableBool("bAnimationDriven", driven);
			const auto atk = st->GetAttackState();
			const float speed = g_takeoffGroundSpeed;
			const auto describe = [&] {
				bool rotation = false, moves = false;
				float walk = 0.0f;
				int locomotion = -1;
				pc->GetGraphVariableBool("bAllowRotation", rotation);
				pc->GetGraphVariableFloat("fJLHA_MoveInput", walk);
				pc->GetGraphVariableInt("iSyncIdleLocomotion", locomotion);
				{
					std::shared_lock lock(g_moveMutex);
					moves = g_heldMove.active;
				}
				return std::format("attack state {}, weapon state {}, graph: attacking {}, animation-driven {}, rotation {}, locomotion {}, hold walk {:.2f}; hold {}, releasing {}, attack buttons {}, VPC moves him {}, input {:.2f} {:.2f}, move keys {:X}, speed {:.0f} u/s",
					static_cast<int>(atk), static_cast<int>(st->GetWeaponState()), attacking, driven, rotation, locomotion, walk, g_holdStarted.load(), g_releasing.load(),
					g_attackButtons, moves, in.x, in.y, g_moveButtons | g_arrowButtons, speed);
			};
			if (changed && log) {
				static int s_viewLogs = 0;
				if (s_viewLogs++ < 60) logger::info("View change to {} person: {}", first ? "first" : "third", describe());
			}
			if (!first) return;

			const bool attackInput = g_attackButtons || g_atkPending || g_atkPower || g_latkPending || g_latkPower || g_tapRetry > 0.0f || g_chordRetry > 0.0f;
			s_noAttack = attackInput ? 0.0f : s_noAttack + dt;
			bool otherState = false;
			for (const char* v : { "IsStaggering", "IsRecoiling", "SkyParkourOngoing" }) {
				bool b = false;
				if (pc->GetGraphVariableBool(v, b) && b) otherState = true;
			}
			for (const auto source : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand }) {
				if (auto* caster = pc->GetMagicCaster(source); caster && caster->state != RE::MagicCaster::State::kNone) otherState = true;
			}
			const bool plain = !otherState && !attackInput && !g_holdStarted.load() && !g_releasing.load() && st->GetWeaponState() == RE::WEAPON_STATE::kDrawn &&
				!st->IsStaggered() && st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal && st->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal &&
				!st->IsSwimming() && !Offsets::InMidair(pc) && !pc->IsOnMount() && !pc->IsDead() && !pc->IsInKillMove() && !Dodge::IsDodging(pc) &&
				!pc->IsBlocking() && !g_dualBlockingActive && map->IsMovementControlsEnabled() && !TDMBuiltin::IsPlayerAIControlled(pc);
			if (!plain) {
				s_busy = s_wrong = s_retry = 0.0f;
				s_tries = 0;
				return;
			}

			const bool wrong = (input > 0.3f && speed < 12.0f) || (input < 0.05f && !controls->data.autoMove && speed > 40.0f);
			s_wrong = wrong ? s_wrong + dt : 0.0f;
			s_busy = attacking || driven ? s_busy + dt : 0.0f;
			s_retry -= dt;
			s_nextLog -= dt;
			if (!attacking && !driven) s_tries = 0;
			const bool idle = atk == RE::ATTACK_STATE_ENUM::kNone;
			const bool melee = atk >= RE::ATTACK_STATE_ENUM::kDraw && atk <= RE::ATTACK_STATE_ENUM::kFollowThrough;
			const bool stuck = idle ?
				(attacking && ((s_busy > 0.4f && s_wrong > 0.3f) || s_busy > 1.5f)) || (driven && s_wrong > 3.0f) :
				melee && s_noAttack > 5.0f && s_wrong > 0.5f;
			if (stuck && s_retry <= 0.0f && s_tries < 6) {
				++s_tries;
				s_retry = 0.5f;
				const std::string before = log ? describe() : std::string{};
				const bool ok = pc->NotifyAnimationGraph("attackStop");
				pc->SetGraphVariableBool("bAnimationDriven", false);
				SetAllGraphsFloat(pc, "fJLHA_MoveInput", 0.0f);
				g_smoothedMove = 0.0f;
				g_lastSentMove = 0.0f;
				static int s_logs = 0;
				if (log && s_logs++ < 60) {
					logger::info("First person: the graph was left in {} with no attack behind it for {:.1f} s, ended (try {}, attackStop accepted={}); {}",
						attacking ? "an attack" : driven ? "an animation-driven state" : "a swing", std::max(s_busy, s_wrong), s_tries, ok, before);
				}
			} else if (log && !stuck && s_wrong > 1.5f && s_nextLog <= 0.0f) {
				s_nextLog = 5.0f;
				static int s_otherLogs = 0;
				if (s_otherLogs++ < 20) logger::info("First person: {} for {:.1f} s and no attack is left over; {}", input > 0.3f ? "move input without moving" : "moving without input", s_wrong, describe());
			}
		}
	}

	void PressReadyWeapon(RE::PlayerInputHandler* a_handler, RE::INPUT_DEVICE a_device, std::uint32_t a_code)
	{
		SendReadyWeaponPress(a_handler, a_device, a_code);
	}

	bool IsReleasingHold()
	{
		return g_holdStarted.load() && g_releasing.load();
	}

	bool IsHoldingAttack()
	{
		return g_holdStarted.load() && !g_releasing && !g_holdUnwanted.load() && GetConfig().holdAttack;
	}

	bool IsChargingMelee(RE::PlayerCharacter* a_pc)
	{
		return g_lhHoldStage > 0 || (!Grip::BeforeNextAttack() && (MeleeHoldRunning(a_pc) || g_powerPress.released)) ||
			g_powerReceipt.Pending(PowerPress::Clock::now()) ||
			(g_lightCombo.sent && a_pc && g_lightHands == TapHands(a_pc));
	}

	void RebindGrip(const std::array<RE::FormID, 2>& before, const std::array<RE::FormID, 2>& after, bool left)
	{
		if (AttackCompat::OtherAttacks() || before == after) return;
		using Action = RE::DEFAULT_OBJECT;
		if (!g_retryForeign && g_retryHands == before) {
			if (g_tapRetry > 0.0f && !g_tapRetryFlips && !g_tapStaff) {
				g_retryHands = after;
				g_tapRetryAction = left ? Action::kActionLeftAttack : Action::kActionRightAttack;
				if (left) g_lightRetry = false;
			} else if (g_chordRetry > 0.0f && !IsDualAction(g_chordAction)) {
				g_retryHands = after;
				g_chordAction = left ? Action::kActionLeftPowerAttack : Action::kActionRightPowerAttack;
			}
		}
		auto& q = g_powerPress;
		if (q.ground && q.hands == before && !g_lhHoldStage && (g_atkPending || g_latkPending || q.released)) {
			q.hands = after;
			q.gripMain = q.left && !left;
			q.useLeft = left && GetConfig().leftWeaponOnAttack;
			if (g_atkPending) g_rUseLeft = left;
		}
	}

	void CancelMeleeTap(RE::PlayerCharacter* a_pc)
	{
		auto& s = g_sheathe;
		if (s.active || s.at == SheatheKey::Clock::time_point{} || !GetConfig().sheatheCancelsHold ||
			g_rawAtkDownT > s.at || g_rawBlkDownT > s.at || g_offDownT > s.at || g_lmbDownT > s.at || !MeleeHoldRunning(a_pc)) return;
		LowerHeldAttack(a_pc);

		s.active = s.settled = true;
		s.at = s.seen = SheatheKey::Clock::now();
	}

	bool BeginHeavyJump(RE::PlayerCharacter* a_pc)
	{
		if (!IsHoldingAttack() || !HeavyJumpWeapon(a_pc)) return false;
		const auto* item = a_pc->GetEquippedObject(false);
		if (!item) return false;
		g_jumpHoldWeapon.store(item->GetFormID());
		g_heavyJump.store(true);
		return true;
	}

	void UpdateHold(float dt)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !pc->Get3D()) { StopQueuedSwings(); g_swings.Reset(); PublishHeldMovement(nullptr, false, dt); return; }
		const auto* viewCam = RE::PlayerCamera::GetSingleton();
		const bool firstView = viewCam && viewCam->IsInFirstPerson() && !BeastFirstPerson::Active() && !BeastFirstPerson::Changing();
		AttackCompat::Update(firstView);
		EnsureAllPlayerGraphsBound(pc);
		const auto& cfg = GetConfig();
		const auto glide = PlainJumps::GlideSerial();
		if (glide != g_lastGlide.load()) {
			if (cfg.enabled) BeginGlide(pc);
			g_lastGlide.store(glide);
		}
		if (GlideOwnsHands()) return;
		static bool s_theirs = false;
		if (std::exchange(s_theirs, AttackCompat::OtherAttacks()) != AttackCompat::OtherAttacks()) SetDWAGlobal(cfg.dualWieldAddon && cfg.dualWieldControls && cfg.dualWieldAlternation != 0 ? 1.0f : -1.0f);
		auto* st = pc->AsActorState();
		if (!cfg.enabled || Dodge::IsDodging(pc)) {
			if (g_powerPress.released) DropReleasedPower();
			g_powerReceipt = {};
		}
		if (g_powerReceipt.Pending(PowerPress::Clock::now()) && (!st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn ||
			g_lightHands != TapHands(pc) || pc->IsDead())) g_powerReceipt = {};
		if (g_lightCombo.sent && st) {
			if (g_lightHands != TapHands(pc)) g_lightCombo = {};
			else g_lightCombo.Observe(st->GetAttackState(), dt);
		}
		if (cfg.logDiagnostics) {
			static SwingID reported{};
			const auto event = g_swings.Last();
			if (std::exchange(reported, event.count) != event.count && event.id)
				RecordInput(event.left ? "Left attack" : "Right attack", "Swing started", -1.0f, event.id);
		}
		if (const auto id = g_swings.armed) {
			const bool accepted = id == g_lightCombo.id;
			const bool queued = (id == g_retrySwing && (g_tapRetry > 0.0f || g_chordRetry > 0.0f)) ||
				(id == g_powerPress.id && (g_atkPending || g_latkPending || g_powerPress.released));
			const bool idle = st && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone && !g_lightCombo.sent &&
				!g_holdStarted.load() && !g_releasing.load() && !g_powerReceipt.id;
			if (!st || !cfg.enabled || AttackCompat::OtherAttacks() || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn ||
				(accepted ? idle || g_lightHands != TapHands(pc) : !queued)) g_swings.Reset();
		}
		if (st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) g_attackBusyAt = std::chrono::steady_clock::now();

		EndLostButtons(pc);
		PollBlockRelease(pc);
		UpdateBowCancel(pc);
		UpdateSheatheKey(pc, dt);
		UpdateSpellGuard(pc, dt);

		if (g_dualBlockingActive && (!st || !st->IsWeaponDrawn() || pc->IsOnMount() || pc->IsDead() || !cfg.enabled || BeastCombat::IsBeast(pc))) {
			SetDualBlockState(pc, false);
		}
		if (g_nativeBlockCancelActive && (!st || !st->IsWeaponDrawn() || pc->IsOnMount() || pc->IsDead() || !cfg.enabled)) {
			g_nativeBlockCancelActive = false;
			g_nativeBlockCheckIn = -1.0f;
			Blocking::ClearPlayerAttackCancel();
		}
		if (g_nativeBlockCheckIn > 0.0f && (g_nativeBlockCheckIn -= dt) <= 0.0f && g_nativeBlockCancelActive && g_rawBlkHeld) {
			bool graphBlocking = false;
			pc->GetGraphVariableBool("IsBlocking", graphBlocking);
			if (!graphBlocking) {
				if (st) st->actorState2.wantBlocking = 1;
				SetAllGraphsInt(pc, "iWantBlock", 1);
				const bool ok = pc->NotifyAnimationGraph("blockStart");
				if (cfg.logDiagnostics) logger::info("Attack cancel -> block (native) retry: blockStart accepted={}", ok);
			}
		}
		if (g_blockCheckIn > 0.0f && (g_blockCheckIn -= dt) <= 0.0f && g_dualBlockingActive) {
			bool graphBlocking = false;
			std::int32_t iWantBlock = -1, iBlockState = -1;
			pc->GetGraphVariableBool("IsBlocking", graphBlocking);
			pc->GetGraphVariableInt("iWantBlock", iWantBlock);
			pc->GetGraphVariableInt("iBlockState", iBlockState);
			if (cfg.logDiagnostics) {
				logger::info("Dual block check: graph IsBlocking={} iWantBlock={} iBlockState={} Actor::IsBlocking={}", graphBlocking,
					iWantBlock, iBlockState, pc->IsBlocking());
			}
			if (!graphBlocking) {
				const bool ok = pc->NotifyAnimationGraph("blockStart");
				if (cfg.logDiagnostics) logger::info("Dual block retry: blockStart accepted={}", ok);
			}
		}

		{
			using Clock = std::chrono::steady_clock;
			static Clock::time_point s_press{}, s_engagedAt{};
			static bool s_engaged = false, s_gaveUp = false;
			static float s_next = 0.0f;
			static int s_tries = 0, s_restarts = 0;
			const auto now = Clock::now();
			const auto ms = [](Clock::duration d) { return std::chrono::duration_cast<std::chrono::milliseconds>(d).count(); };
			const bool held = (g_rawBlkHeld && now - g_rawBlkSeenT < std::chrono::milliseconds(150) && !(g_spellGuard.keep[1] && !g_spellGuard.up)) ||
				(g_spellGuard.key && g_leftSpellGuard.load());
			if (g_rawBlkHeld && g_rawBlkDownT != s_press) {
				s_press = g_rawBlkDownT;
				s_engaged = s_gaveUp = false;
				s_next = 0.03f;
				s_tries = s_restarts = 0;
			}
			s_next -= dt;
			bool graphBlocking = false, graphAttacking = false;
			pc->GetGraphVariableBool("IsBlocking", graphBlocking);
			pc->GetGraphVariableBool("IsAttacking", graphAttacking);
			const auto readyAt = g_graphReadyAt.load();

			const bool readyLong = now.time_since_epoch().count() - readyAt > Clock::duration(std::chrono::milliseconds(250)).count();
			if (held && graphBlocking && !s_engaged && (readyLong || s_tries > 0 || readyAt <= s_press.time_since_epoch().count())) {
				s_engaged = true;
				s_engagedAt = now;
				if (s_tries > 0 && cfg.logDiagnostics) {
					logger::info("Block press: the graph blocks after {} retries, {} ms after the press", s_tries, ms(now - s_press));
				}
			}

			{
				static bool s_carry = false, s_spent = false;
				static Clock::time_point s_carryAt{};
				float ix = 0.0f, iy = 0.0f;
				bool hasInput = false;
				GetUnifiedMoveInput(ix, iy, hasInput);
				auto* controls = RE::ControlMap::GetSingleton();
				auto* avo = pc->AsActorValueOwner();
				const float stamina = avo ? avo->GetActorValue(RE::ActorValue::kStamina) : 0.0f;
				const float maxStamina = avo ? std::max(1.0f, pc->GetActorValueMax(RE::ActorValue::kStamina)) : 100.0f;
				const bool was = g_blockSprint.load();

				const bool bashNow = st && (st->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash || (st->GetAttackState() < RE::ATTACK_STATE_ENUM::kBowDraw && PoseEngine::BashRuns()));
				static Clock::time_point s_bashSeen{};
				if (bashNow) s_bashSeen = now;
				const bool bash = bashNow || (was && st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kDraw && st->GetAttackState() < RE::ATTACK_STATE_ENUM::kBowDraw && now - s_bashSeen < std::chrono::milliseconds(300));
				const bool body = cfg.enabled && cfg.blockSprint && hasInput && Movement::IsSprintHeld() && st && !st->IsStaggered() &&
					(bash || st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone) && st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
					!st->IsSneaking() && !st->IsSwimming() && !Offsets::InMidair(pc) && !pc->IsOnMount() && !pc->IsDead() && !pc->IsInKillMove() &&
					!Dodge::IsDodging(pc) && !IsHoldingAttack() && !g_bowSprint.load() && controls && controls->IsMovementControlsEnabled() &&
					!TDMBuiltin::IsPlayerAIControlled(pc);
				bool along = true;
				const auto* cam = RE::PlayerCamera::GetSingleton();
				const bool freeDir = !(cam && cam->IsInFirstPerson()) && TDMBuiltin::IsDirectionalActive() && !static_cast<bool>(TDMBuiltin::GetCurrentTargetLock());
				if (hasInput && !freeDir) {
					float yaw = pc->GetAngleZ();
					if (cam && cam->currentState && cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson)) {
						yaw += static_cast<RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.x;
					}
					const float turn = yaw + std::atan2(ix, iy) - pc->GetAngleZ();
					along = std::cos(turn) > (was ? 0.50f : 0.64f);
				}
				const bool wanted = body && along && (graphBlocking || (bash && (was || g_bashOut.part != BashOut::Part::kNone))) && BlockSprintable(pc);
				if (stamina <= 1.0f) {
					if (!s_spent && wanted) Offsets::FlashHUDMeter(RE::ActorValue::kStamina);
					s_spent = true;
				} else if (stamina >= std::max(10.0f, 0.10f * maxStamina)) {
					s_spent = false;
				}
				bool on = wanted && !s_spent;

				static bool s_releaseCarry = false, s_swing = false;
				static bool s_ground = false;
				static bool s_wasHolding = false;
				static bool s_buttonsUp = false, s_pressed = false;
				static int s_heldGait = 0;
				static std::string s_swingName;
				static Clock::time_point s_releasedAt{}, s_releaseCarryAt{}, s_attackSeen{};
				static float s_airFor = 0.0f;
				static bool s_airSwing = false;
				static Clock::time_point s_airSeen{};
				if (st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) s_attackSeen = now;
				const bool noAttackInput = !g_attackButtons && !g_atkPending && !g_atkPower && !g_latkPending && !g_latkPower && g_tapRetry <= 0.0f;

				if (g_powerReceipt.id && !g_heavyJump.load() && g_holdStarted.load() && HeavyTakeoff(pc)) BeginHeavyJump(pc);
				if (const auto id = g_jumpHoldWeapon.load()) {
					const auto* item = pc->GetEquippedObject(false);
					const bool heavy = g_heavyJump.load();
					const bool expired = !Offsets::InMidair(pc) && now - s_airSeen > std::chrono::milliseconds(115) &&
						Movement::SecondsSinceJumpAsked() > 0.20f;
					const bool invalid = !item || item->GetFormID() != id || g_pressT0 > g_holdStartTime || !cfg.enabled ||
						(!heavy && (!cfg.holdRunSprint || !Movement::IsSprintHeld() || firstView)) ||
						(heavy && (!HeavyJumpWeapon(pc) || !st || !st->IsWeaponDrawn() || st->IsStaggered() ||
							st->IsSwimming() || pc->IsOnMount() || pc->IsDead() || pc->IsBlocking() || Dodge::IsDodging(pc))) ||
						AttackCompat::HoldAside() || AttackCompat::AirAttackAside();

					if (!invalid && expired && heavy && !g_holdStarted.load() && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kDraw &&
						AttackCompat::SameHolds() && !PoseEngine::HoldReleaseActive()) {
						const auto active = g_swings.Current();
						if (active.id && active.id == g_lightCombo.id && active.raised && !active.swung) {
							g_holdStarted.store(true);
							if (cfg.logDiagnostics) logger::info("Heavy air: restored held swing {} at touchdown", active.id);
						}
					}
					if (invalid || expired) {
						g_jumpHoldWeapon.store(0);
						g_heavyJump.store(false);
					}
				}
				const bool holdNow = IsHoldingAttack() && !(g_jumpHoldWeapon.load() && noAttackInput);
				const bool bodyOn = cfg.enabled && hasInput && along && !s_spent && !held && !graphBlocking && !g_dualBlockingActive &&
					Movement::IsSprintHeld() && st && !st->IsStaggered() && st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal && !st->IsSneaking() &&
					!st->IsSwimming() && !Offsets::InMidair(pc) && !pc->IsOnMount() && !pc->IsDead() && !pc->IsInKillMove() && !Dodge::IsDodging(pc) &&
					!holdNow && !g_bowSprint.load() && controls && controls->IsMovementControlsEnabled() && !TDMBuiltin::IsPlayerAIControlled(pc);
				const bool runOn = bodyOn && noAttackInput;

				static bool s_cover = false;
				static bool s_coverUnder = false;
				static Clock::time_point s_coverAt{};
				const auto startCover = [&](const char* why) {
					s_cover = true;
					s_coverUnder = false;
					s_coverAt = now;
					g_sprintCoverAt.store(now.time_since_epoch().count());
					if (cfg.logDiagnostics) {
						static int s_covLogs = 0;
						if (s_covLogs++ < 60) logger::info("Sprint through a power attack: sprint pose comes in {} ms after the release ({})", ms(now - s_releasedAt), why);
					}
				};
				if (holdNow) s_heldGait = g_holdGait.load();
				const bool lowered = std::exchange(g_holdLowered, false);
				const bool leftHold = s_wasHolding && !holdNow && !lowered && s_heldGait == 2 && cfg.enabled && cfg.holdRunSprint &&
					!(cam && cam->IsInFirstPerson());
				if (leftHold && cfg.jumpAttacks && Movement::SecondsSinceJumpAsked() < 0.15f && Movement::IsSprintHeld() &&
					!AttackCompat::HoldAside() && !AttackCompat::AirAttackAside()) {
					const auto* item = pc->GetEquippedObject(false);
					const auto* weapon = item ? item->As<RE::TESObjectWEAP>() : nullptr;
					if (weapon && (weapon->IsTwoHandedSword() || weapon->IsTwoHandedAxe())) g_jumpHoldWeapon.store(weapon->GetFormID());
				}
				if (leftHold && !Offsets::InMidair(pc)) {
					g_releaseHitAt.store(0);
					g_releaseLastHitAt.store(0);
					g_releaseArmed.store(true);
					s_releasedAt = s_attackSeen = now;
					s_swing = s_ground = true;
					s_cover = s_releaseCarry = s_buttonsUp = s_pressed = false;
					s_swingName.clear();
				}
				s_wasHolding = holdNow;
				if (noAttackInput) s_buttonsUp = true;
				else if (s_buttonsUp) s_pressed = true;

				if (Offsets::InMidair(pc)) {
					const auto atk = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
					s_airFor = now - s_airSeen < std::chrono::milliseconds(150) ? s_airFor + dt : 0.0f;
					s_airSeen = now;
					s_airSwing = !holdNow && atk >= RE::ATTACK_STATE_ENUM::kDraw && atk <= RE::ATTACK_STATE_ENUM::kFollowThrough;
				} else if (s_airSwing) {
					s_airSwing = false;
					if (s_airFor > 0.15f && now - s_airSeen < std::chrono::milliseconds(150) && bodyOn && cfg.holdRunSprint && !AttackCompat::AirAttackAside()) {
						g_releaseHitAt.store(st->GetAttackState() >= RE::ATTACK_STATE_ENUM::kHit ? now.time_since_epoch().count() : 0);
						g_releaseLastHitAt.store(g_releaseHitAt.load());
						g_releaseArmed.store(true);
						s_releasedAt = s_attackSeen = now;
						s_swing = true;
						s_ground = false;
						s_releaseCarry = false;
						s_swingName.clear();
						StartBridge(g_airVelX.load(), g_airVelY.load(), 60);
						static int s_landLogs = 0;
						if (cfg.logDiagnostics && s_landLogs++ < 40) logger::info("Sprint through a power attack: an air attack landed, the run goes on at {:.0f} u/s (attack state {})",
							std::hypot(g_airVelX.load(), g_airVelY.load()), static_cast<int>(st->GetAttackState()));
					}
				}
				if (st) {
					const bool free = cfg.enabled && cfg.smoothTransitions && !BeastCombat::IsBeast(pc) && !AttackCompat::OtherAttacks() && st->IsWeaponDrawn() && !st->IsStaggered() && st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
						!st->IsSneaking() && !st->IsSwimming() && !Offsets::InMidair(pc) && !pc->IsOnMount() && !pc->IsDead() && !pc->IsInKillMove() && !Dodge::IsDodging(pc) &&
						!holdNow && !held && !graphBlocking && !g_dualBlockingActive && !g_bowSprint.load() && controls && controls->IsMovementControlsEnabled() &&
						!TDMBuiltin::IsPlayerAIControlled(pc) && cam && cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson);
					if (UpdateRunOut(pc, st, { ix, iy, dt, hasInput, free, !noAttackInput, runOn && cfg.holdRunSprint, s_swing || s_releaseCarry || s_cover || was })) {
						g_releaseHitAt.store(g_runOut.hitAt.load());
						g_releaseLastHitAt.store(g_runOut.hitAt.load());
						g_releaseArmed.store(true);
						s_releasedAt = s_attackSeen = now;
						s_swing = s_ground = true;
						s_cover = s_releaseCarry = s_buttonsUp = s_pressed = false;
						s_swingName.clear();
					}
				}
				if (s_swing) {
					const std::string attackName{ CurrentAttackName(pc) };
					if (s_swingName.empty()) s_swingName = attackName;
					const bool attackOver = now - s_attackSeen > std::chrono::milliseconds(100);
					const bool otherAttack = !attackName.empty() && attackName != s_swingName;
					const auto hitAt = g_releaseHitAt.load();
					const auto sinceHit = now - Clock::time_point(Clock::duration(hitAt));
					const auto sinceLastHit = now - Clock::time_point(Clock::duration(g_releaseLastHitAt.load()));

					const bool legsBack = LastHitOver(pc, g_releaseLastHitAt.load()) &&
						(PoseEngine::SwingBackAt() > g_releaseLastHitAt.load() || sinceLastHit > std::chrono::milliseconds(900));

					const bool lastHit = s_ground && hitAt != 0 && MultiHitAttack(pc) && LastHitThrough(g_releaseLastHitAt.load());
					const bool hitDone = hitAt != 0 && (s_ground ? legsBack || lastHit : MultiHitAttack(pc) ? sinceLastHit > std::chrono::milliseconds(300) : sinceHit > std::chrono::milliseconds(100));
					if (!s_cover && runOn && hitDone && !(s_ground && s_pressed)) {
						startCover(!s_ground ? "after the hit" : legsBack ? "his legs are back" : "the last hit is through");
						const bool heavyLanding = !s_ground && HeavyJumpWeapon(pc) &&
							std::string_view(attackName).starts_with("attackPower");
						s_coverUnder = (lastHit && !legsBack) || heavyLanding;
					}

					const bool through = !s_coverUnder || g_attackWinAt.load() > g_releaseLastHitAt.load();
					if (s_cover && !through && !runOn && noAttackInput && !attackOver) {
						s_swing = false;
						if (cfg.logDiagnostics) {
							static int s_handLogs = 0;
							if (s_handLogs++ < 40) logger::info("Sprint after a power attack: sprint let go {} ms after the pose came in, the swing goes on", ms(now - s_coverAt));
						}
					}

					const bool letGo = s_swing && s_ground && s_cover && !runOn && noAttackInput && !held && !graphBlocking && !holdNow && !attackOver && !otherAttack &&
						now - s_coverAt > std::chrono::milliseconds(120) && st && !st->IsStaggered() && !Offsets::InMidair(pc) && !Dodge::IsDodging(pc);
					if (letGo) {
						const bool ok = pc->NotifyAnimationGraph("attackStop");
						pc->SetGraphVariableBool("bAnimationDriven", false);
						s_swing = false;
						if (cfg.logDiagnostics) {
							static int s_goLogs = 0;
							if (s_goLogs++ < 40) logger::info("Sprint after a power attack: sprint let go, the swing ends {} ms after the release (attackStop accepted={})", ms(now - s_releasedAt), ok);
						}
					}
					if (s_cover && !runOn) s_cover = false;
					const auto shown = now - s_coverAt;
					const bool covered = s_cover && (s_coverUnder ? (shown > std::chrono::milliseconds(800) && sinceLastHit > std::chrono::milliseconds(800)) || (shown > std::chrono::milliseconds(520) && through) : shown > std::chrono::milliseconds(s_ground ? 430 : 470));

					const bool gone = s_ground ? holdNow || held || graphBlocking || Offsets::InMidair(pc) || Dodge::IsDodging(pc) : !bodyOn;
					if (!s_swing) {
					} else if ((covered && !attackOver) || (runOn && attackOver)) {
						const bool ok = !attackOver && pc->NotifyAnimationGraph("attackStop");
						if (!attackOver) pc->SetGraphVariableBool("bAnimationDriven", false);
						if (!s_cover) startCover("the swing ended by itself");
						s_swing = false;
						s_releaseCarry = true;
						s_releaseCarryAt = now;
						if (cfg.logDiagnostics) {
							static int s_relLogs = 0;
							if (s_relLogs++ < 60) logger::info("Sprint through a power attack: swing '{}' ended {} ms after the release ({}, attackStop accepted={})", s_swingName,
								ms(now - s_releasedAt), attackOver ? "by itself" : "under the sprint pose", ok);
						}
					} else if (gone || otherAttack || attackOver || now - s_releasedAt > std::chrono::milliseconds(3000)) {
						s_swing = false;
						s_cover = false;
						if (cfg.logDiagnostics) {
							static int s_dropLogs = 0;
							if (s_dropLogs++ < 60) logger::info("Sprint through a power attack: let go {} ms after the release ({})", ms(now - s_releasedAt),
								holdNow ? "the next hold" : gone ? "input or conditions ended" : otherAttack ? "another attack" : "attack over");
						}
					}
				}
				if (!s_swing) {
					g_releaseArmed.store(false);
					s_ground = false;
				}
				g_releaseSwing.store(s_swing && !s_ground);
				g_releaseGround.store(s_swing && s_ground);
				bool releaseEnded = false;
				if (s_releaseCarry) {
					const auto since = now - s_releaseCarryAt;
					const bool clip = g_sprintClipAt.load() >= s_releaseCarryAt.time_since_epoch().count();
					s_releaseCarry = runOn && !clip && since < std::chrono::milliseconds(900) &&
						(st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone || since < std::chrono::milliseconds(120));
					releaseEnded = !s_releaseCarry;
					if (releaseEnded && cfg.logDiagnostics) {
						static int s_endLogs = 0;
						if (s_endLogs++ < 60) logger::info("Sprint through a power attack: carried {} ms ({})", ms(since), clip ? "the game's sprint clip started" : !runOn ? "input or conditions ended" : "limit or a new attack");
					}
				}
				if (s_cover && !s_swing && !s_releaseCarry) {
					const auto clipAt = Clock::time_point(Clock::duration(g_sprintClipAt.load()));
					if (!runOn || clipAt < s_releaseCarryAt || now - clipAt > std::chrono::milliseconds(320) || st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) s_cover = false;
				}
				g_sprintUnder.store(s_cover && s_coverUnder);
				g_sprintCover.store(s_cover);
				const bool releaseRun = (s_swing && (!s_ground || s_cover)) || s_releaseCarry;
				g_releaseRun.store(releaseRun);
				if (on) {
					s_carry = false;
				} else if (releaseRun) {
					s_carry = false;
					on = true;
				} else if (releaseEnded) {
					s_carry = false;
				} else if (was && body && along && !s_spent && !held && !g_dualBlockingActive) {
					if (!s_carry) {
						s_carry = true;
						s_carryAt = now;
					}
					on = g_sprintClipAt.load() < s_carryAt.time_since_epoch().count() && now - s_carryAt < std::chrono::milliseconds(600);
				}
				if (g_blockSprintBash.exchange(on && bashNow) != (on && bashNow) && cfg.logDiagnostics) {
					static int s_bashLogs = 0;
					if (s_bashLogs++ < 60) logger::info("Block sprint: bash {} (graph blocking {}, sprinting {})", on && bashNow ? "starts" : "ends", graphBlocking, on);
					if (on && bashNow) StartMoveTrace("bash in a block sprint", std::hypot(g_moveBlend.appliedX.load(), g_moveBlend.appliedY.load()));
				}
				{
					const auto* left = pc->GetEquippedObject(true);
					const auto* armor = left ? left->As<RE::TESObjectARMO>() : nullptr;
					g_blockSprintGuard.store(!on || !(graphBlocking || bash) ? 0 : armor && armor->IsShield() ? 2 : 1);
				}
				if (g_blockSprint.exchange(on) != on && cfg.logDiagnostics) {
					static int s_logged = 0;
					if (s_logged++ < 100) {
						logger::info("Block sprint: {} (block held {}, graph blocking {}, stamina {:.0f}, input {:.2f} {:.2f}, forward enough {}, sprint key {}, block allows it {}, attack state {}, staggered {}{})", on ? "on" : "off",
							held, graphBlocking, stamina, ix, iy, along, Movement::IsSprintHeld() ? "down" : "up", BlockSprintable(pc), st ? static_cast<int>(st->GetAttackState()) : -1, st && st->IsStaggered(), !on && s_carry ? ", after the hand-over to the game's sprint" : "");
					}
				}
				if (st) {
					const bool free = cfg.enabled && cfg.smoothTransitions && !on && !PoseEngine::ShieldChargeRuns() && st->IsWeaponDrawn() && !st->IsStaggered() && st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
						st->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && !st->IsSneaking() && !st->IsSwimming() && !pc->IsOnMount() && !pc->IsDead() && !pc->IsInKillMove() && !Dodge::IsDodging(pc) &&
						!holdNow && !g_bowSprint.load() && controls && controls->IsMovementControlsEnabled() && !TDMBuiltin::IsPlayerAIControlled(pc);
					UpdateBashOut(pc, st, { ix, iy, dt, hasInput, free, IsGuardHeld() && !RightRangedWeapon(pc), graphBlocking });
					if (g_bashOut.part != BashOut::Part::kNone) g_runOut.Reset();
				}
			}
			auto* cmap = RE::ControlMap::GetSingleton();
			const bool chordTook = ((g_chordButtons | g_chordHeldOnly) & 2) != 0;
			const bool allowed = held && !chordTook && cfg.enabled && cfg.attackCancelWithBlock && st && !st->IsStaggered() &&
				!st->IsSprinting() && !st->IsSwimming() && !Offsets::InMidair(pc) && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kBash &&
				cmap && cmap->IsFightingControlsEnabled() && (g_dualBlockingActive || CanNativeBlockNow(pc)) && !g_leftSpellGuard.load();
			if (allowed && !s_engaged && !graphBlocking && g_rawAtkDownT <= s_press && s_next <= 0.0f &&
				now - s_press < std::chrono::milliseconds(1500) &&
				(graphAttacking || s_tries > 0 || s_press - g_attackBusyAt < std::chrono::milliseconds(700) ||
					(cfg.blockSprint && Movement::IsSprintHeld() && now - s_press > std::chrono::milliseconds(80)))) {
				s_next = 0.05f;
				const bool dual = g_dualBlockingActive;
				if (s_tries++ == 0) {
					CancelAttackIntoBlock(pc, dual, !g_rDecide);
					if (!dual) g_nativeBlockCancelActive = true;
				} else {
					st->actorState2.wantBlocking = 1;
					SetAllGraphsInt(pc, "iWantBlock", 1);
					pc->NotifyAnimationGraph("attackStop");
				}
				pc->GetGraphVariableBool("IsBlocking", graphBlocking);
				if (!graphBlocking) pc->NotifyAnimationGraph("blockStart");
			} else if (s_engaged && !s_gaveUp && readyAt > s_engagedAt.time_since_epoch().count() && allowed &&
				st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone && now - g_rawAtkDownT > std::chrono::milliseconds(250) &&
				!Dodge::IsDodging(pc) && s_next <= 0.0f) {
				st->actorState2.wantBlocking = 1;
				SetAllGraphsInt(pc, "iWantBlock", 1);
				const bool ok = pc->NotifyAnimationGraph("blockStart");
				if (cfg.logDiagnostics) {
					logger::info("Block held: the graph left the block {} ms after the press with the button still down; started again, accepted={}",
						ms(now - s_press), ok);
				}
				s_engagedAt = Clock::now();
				s_next = 0.05f;
				if (!g_dualBlockingActive) g_nativeBlockCancelActive = true;
				if (++s_restarts >= 12) s_gaveUp = true;
			}

			static int s_step = 99, s_traces = 0;
			static float s_lastSince = -1.0f;
			static RE::NiPoint3 s_from{};
			static int s_cleared = 0;
			const float since = Blocking::SecondsSinceAttackCancel();
			if (since >= 0.0f && (s_lastSince < 0.0f || since < s_lastSince)) {
				s_step = 1;
				s_from = pc->GetPosition();
				s_cleared = 0;
			}
			s_lastSince = since;
			if (since >= 0.0f && since < 0.35f && graphBlocking && st && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone && !st->IsStaggered()) {
				bool driven = false;
				if (pc->GetGraphVariableBool("bAnimationDriven", driven) && driven) {
					pc->SetGraphVariableBool("bAnimationDriven", false);
					++s_cleared;
				}
			}
			{
				enum class Walk { kOff, kSlowing };
				static Walk s_walk = Walk::kOff;
				static Clock::time_point s_forPress{};
				static float s_t = 0.0f, s_dur = 0.2f, s_vx = 0.0f, s_vy = 0.0f, s_probeT = 0.0f, s_px = 0.0f, s_py = 0.0f;
				static float s_fx = 0.0f, s_fy = 0.0f, s_gx = 0.0f, s_gy = 0.0f;
				static float s_stand = 0.0f, s_sinceStop = 10.0f;
				g_cancelGlide.player.store(pc->GetCharController());
				auto* controls = RE::ControlMap::GetSingleton();
				const bool ground = st && !st->IsStaggered() && !st->IsSprinting() && !st->IsSwimming() &&
					st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone && !Offsets::InMidair(pc) && !Dodge::IsDodging(pc) &&
					!pc->IsInKillMove() && !pc->IsOnMount() && controls && controls->IsMovementControlsEnabled();
				const bool on = ground && held && graphBlocking && !g_blockSprint.load() && !g_bashOut.move.load();
				const bool allTheWay = on && g_leftSpellGuard.load();
				if (g_blockSprint.load()) {
					s_walk = Walk::kOff;
					s_forPress = {};
				}
				float ix = 0.0f, iy = 0.0f;
				bool hasInput = false;
				GetUnifiedMoveInput(ix, iy, hasInput);
				float yaw = pc->GetAngleZ();
				if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->currentState &&
					cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson)) {
					yaw += static_cast<RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.x;
				}
				auto* avo = pc->AsActorValueOwner();
				const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
				constexpr float kBlockWalk = 88.0f;
				const float len = std::max(1.0f, std::hypot(ix, iy));
				const float walk = hasInput ? kBlockWalk * sm / len : 0.0f;
				const float tx = walk * (std::cos(yaw) * ix + std::sin(yaw) * iy), ty = walk * (std::cos(yaw) * iy - std::sin(yaw) * ix);
				const float gx = g_cancelGlide.gameX.load(), gy = g_cancelGlide.gameY.load(), game = g_cancelGlide.gameSpeed.load();
				s_sinceStop += dt;
				if (on && (s_forPress != s_press || (allTheWay && hasInput && s_walk == Walk::kOff))) {
					s_forPress = s_press;
					s_walk = Walk::kSlowing;
					s_t = s_probeT = s_stand = 0.0f;
					const float from = AppliedSpeed(s_fx, s_fy);
					s_vx = s_fx;
					s_vy = s_fy;
					s_gx = tx;
					s_gy = ty;
					s_px = gx;
					s_py = gy;
					s_dur = std::clamp(std::hypot(tx - s_fx, ty - s_fy) / 1400.0f, 0.18f, 0.32f);
					StartMoveTrace("block", from);
				}
				if (s_walk == Walk::kSlowing) {
					s_t += dt;
					const float dx = tx - s_gx, dy = ty - s_gy, d = std::hypot(dx, dy), step = 900.0f * dt;
					const float k = d > step ? step / d : 1.0f;
					s_gx += dx * k;
					s_gy += dy * k;
					const float u = std::clamp(s_t / s_dur, 0.0f, 1.0f), w = u * u * (3.0f - 2.0f * u);
					s_vx = std::lerp(s_fx, s_gx, w);
					s_vy = std::lerp(s_fy, s_gy, w);
					bool settled = false;
					if ((s_probeT += dt) >= 0.2f) {
						settled = s_t > 0.8f && hasInput && game > 20.0f && std::hypot(gx - s_px, gy - s_py) < 4.0f;
						s_px = gx;
						s_py = gy;
						s_probeT = 0.0f;
					}
					if (!ground) {
						s_walk = Walk::kOff;
					} else if (allTheWay) {
						if (!hasInput && s_stand > 0.3f) s_walk = Walk::kOff;
					} else if (s_t > 0.25f && std::hypot(gx - tx, gy - ty) < 14.0f) {
						s_walk = Walk::kOff;
					} else if (!on || settled || s_t > 2.5f) {
						s_walk = Walk::kOff;
						if (!g_blockSprint.load()) StartMoveBlend(0.35f, on ? "block walk settled" : "block let go");
					}
				}
				g_cancelGlide.velX.store(s_vx);
				g_cancelGlide.velY.store(s_vy);
				const float shown = std::hypot(s_vx, s_vy);
				g_cancelGlide.legSpeed.store(s_walk != Walk::kOff ? shown : -1.0f);
				g_cancelGlide.controller.store(s_walk != Walk::kOff ? pc->GetCharController() : nullptr);

				int moving = 0;
				pc->GetGraphVariableInt("iSyncIdleLocomotion", moving);
				s_stand = s_walk == Walk::kSlowing && !hasInput && shown < 1.0f ? s_stand + dt : 0.0f;
				if (s_stand > 0.03f && moving == 1 && s_sinceStop > 0.3f) {
					s_sinceStop = 0.0f;
					const bool ok = pc->NotifyAnimationGraph("moveStop");
					static int s_logged = 0;
					if (cfg.logDiagnostics && s_logged++ < 40) logger::info("Block: stands still (moveStop accepted={}), the game still wanted {:.0f} u/s", ok, game);
				} else if (s_sinceStop < 1.5f && hasInput && moving == 0 && graphBlocking && ground && game > 30.0f) {
					s_sinceStop = 10.0f;
					pc->NotifyAnimationGraph("moveStart");
				}
			}
			if (since < 0.0f) s_step = 99;
			if (cfg.logDiagnostics && s_step <= 5 && since >= 0.1f * s_step && s_traces < 200) {
				++s_step;
				++s_traces;
				float ix = 0.0f, iy = 0.0f;
				bool hasInput = false;
				GetUnifiedMoveInput(ix, iy, hasInput);
				const auto d = pc->GetPosition() - s_from;
				const float h = pc->GetAngleZ();
				logger::info("Block cancel trace {:.2f} s: moved {:.0f} forward {:.0f} right, input {:.2f} {:.2f} ({}), graph blocking={} attacking={}, animation-driven cleared {}x, the game wanted {:.0f} u/s",
					since, d.x * std::sin(h) + d.y * std::cos(h), d.x * std::cos(h) - d.y * std::sin(h), ix, iy, hasInput, graphBlocking,
					graphAttacking, s_cleared, g_cancelGlide.gameSpeed.load());
			}
		}

		if (cfg.logDiagnostics && st) {
			static constexpr std::array<float, 14> kAt{ 0.03f, 0.08f, 0.12f, 0.16f, 0.2f, 0.25f, 0.3f, 0.4f, 0.5f, 0.7f, 1.0f, 1.5f, 2.0f, 3.0f };
			static std::chrono::steady_clock::time_point s_press{};
			static std::size_t s_i = kAt.size();
			static int s_lines = 0;
			if (g_rawBlkHeld && g_rawBlkDownT != s_press) {
				s_press = g_rawBlkDownT;
				s_i = 0;
			}
			if (!g_rawBlkHeld) s_i = kAt.size();
			const float el = std::chrono::duration<float>(std::chrono::steady_clock::now() - s_press).count();
			if (s_i < kAt.size() && el >= kAt[s_i] && s_lines < 500) {
				while (s_i < kAt.size() && el >= kAt[s_i]) ++s_i;
				++s_lines;
				std::array<std::array<float, 4>, 8> clip{};
				const bool have = PoseEngine::GuardClipPose(clip);
				std::array<float, 8> deg{};
				if (auto* root = pc->Get3D(false); root && have) {
					for (std::size_t k = 0; k < clip.size(); ++k) {
						deg[k] = -1.0f;
						auto* n = root->GetObjectByName(PoseEngine::kGuardBones[k]);
						if (!n) continue;
						const auto [x, y, z, w] = clip[k];
						const float q[3][3] = { { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w) },
							{ 2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w) },
							{ 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) } };
						float a = 0.0f, b = 0.0f;
						for (int r = 0; r < 3; ++r) {
							for (int c = 0; c < 3; ++c) {
								a += n->local.rotate.entry[r][c] * q[r][c];
								b += n->local.rotate.entry[r][c] * q[c][r];
							}
						}
						deg[k] = std::acos(std::clamp((std::max(a, b) - 1.0f) * 0.5f, -1.0f, 1.0f)) * 57.29578f;
					}
				}
				logger::info("Guard on screen {:.2f} s ({}): off the guard clip by R arm {:.0f} {:.0f} {:.0f}, L arm {:.0f} {:.0f}, spine {:.0f} {:.0f} {:.0f} deg; guard clip={} engine blocking={} attack state {}",
					el, Blocking::SecondsSinceAttackCancel() >= 0.0f ? "after a cancel" : "plain", deg[0], deg[1], deg[2], deg[3], deg[4], deg[5], deg[6], deg[7],
					have, pc->IsBlocking(), static_cast<int>(st->GetAttackState()));
			}
		}

		{
			static bool s_wasBash = false;
			const bool bash = st && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash;

			const bool strike = !bash && st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone && Offsets::InMidair(pc);
			const bool runs = !PoseEngine::OwnBash() && PoseEngine::BashRuns();
			if (s_wasBash && !bash && !strike && !runs && g_dualBlockingActive && !PoseEngine::WeaponBashIsOne()) {
				PoseEngine::RequestGraphCrossFade(pc->GetFormID(), 0.12f);
				if (cfg.logDiagnostics) logger::info("Parry: bash ended, blending back into the block (0.12 s)");
			}
			s_wasBash = bash;
		}
		UpdateBashPress(pc, st, dt);

		UpdateReleasedPower(pc);
		UpdateDualChord(pc, dt);
		if ((g_tapRetry > 0.0f || g_chordRetry > 0.0f) && (!GroundAttackValid(pc) ||
			g_retryHands != TapHands(pc) || g_retryForeign != AttackCompat::OtherAttacks())) {
			if (cfg.logDiagnostics) RecordInput(g_tapRetry > 0.0f ? "Tap" : "Both buttons",
				g_retryHands != TapHands(pc) ? "Equipment changed" : "Attack unavailable", -1.0f, g_retrySwing);
			StopQueuedSwings();
		}

		if (g_chordRetry > 0.0f && g_pairTheirs && IsPlayerMeleeAttacking(pc)) {
			g_chordRetry = 0.0f;
			if (cfg.logDiagnostics) logger::info("Both buttons: left to One Click Power Attack, its attack runs");
		}
		if (g_chordRetry > 0.0f) {
			if (g_releaseRequested && (!g_releaseFor || g_releaseFor == g_retrySwing) && !IsDualAction(g_chordAction)) g_chordReleased = true;
			g_chordRetry -= RetryTime(dt);
			if (st && st->actorState2.wantBlocking) st->actorState2.wantBlocking = 0;
			const bool dual = IsDualAction(g_chordAction);
			const char* what = g_chordAction == RE::DEFAULT_OBJECT::kActionDualAttack ? "dual attack" : dual ? "dual power attack" : "power attack";
			if (dual && !BothHandsEmpty(pc)) SetDWAGlobal(1.0f);

			static int s_refused = 0;
			const bool wasTap = g_chordAction == RE::DEFAULT_OBJECT::kActionDualAttack;
			const bool free = !pc->IsBlocking() && !g_dualBlockingActive;
			const bool theirs = free && dual && AttackCompat::OtherAttacks() && !IsPlayerMeleeAttacking(pc) && (wasTap || SpecialPair(pc));
			if (!theirs) s_refused = 0;
			else if (++s_refused > 3) {
				s_refused = 0;
				g_chordAction = wasTap ? RE::DEFAULT_OBJECT::kActionDualPowerAttack : RE::DEFAULT_OBJECT::kActionDualAttack;
				what = wasTap ? "dual power attack (the other mod refuses the dual attack)" : "dual attack (the other mod refuses the dual power attack)";
			}
			if (g_chordRetry > 0.0f && free && SendGroundAttack(pc, g_chordAction, g_retrySwing, !wasTap, g_chordReleased)) {
				s_refused = 0;
				if (cfg.logDiagnostics) logger::info("Both buttons: {} accepted{} at {:.0f} ms", what, dual ? "" : " on retry", MsSincePress());
				g_chordRetry = 0.0f;
				if (g_chordAction == RE::DEFAULT_OBJECT::kActionDualAttack) g_dualMove.sentAt = std::chrono::steady_clock::now();
				if (dual) {
					g_tapPending = false;
					g_lastDwAttack = std::chrono::steady_clock::now();
				}
				if (g_dualChord.stage == DualChord::Stage::kPower) {
					g_dualChord.stage = DualChord::Stage::kSent;
					g_dualChord.at = std::chrono::steady_clock::now();
					g_dualChord.lifted = false;
				}
			} else if (g_chordRetry <= 0.0f && cfg.logDiagnostics) {
				RecordInput("Both buttons", "Expired", -1.0f, g_retrySwing);
				logger::info("Both buttons: {} dropped (kept being refused, blocking={})", what, pc->IsBlocking());
			}
		}

		if (g_tapRetry > 0.0f && (g_tapStaff != Grip::IsStaffMelee() || (pc->IsBlocking() && !FistBlockLingers(pc)))) {
			if (cfg.logDiagnostics) RecordInput("Tap", pc->IsBlocking() ? "Blocking" : "Equipment changed", -1.0f, g_retrySwing);
			g_tapRetry = 0.0f; g_tapRetryFlips = false;
		}
		if (g_tapRetry > 0.0f && g_lightRetry && !SingleMeleeTap(pc)) g_tapRetry = 0.0f;
		if (g_tapRetry <= 0.0f || !g_tapRetryFlips) g_fistPair = false;
		if (g_tapRetry > 0.0f) {
			const bool waitForSwing = g_tapRetryFlips && TapStillPending();
			g_tapRetry -= RetryTime(dt);
			if (g_tapRetryFlips && !waitForSwing) {
				g_tapRetryAction = g_holdRight ? RE::DEFAULT_OBJECT::kActionRightAttack : RE::DEFAULT_OBJECT::kActionLeftAttack;
			}
			const bool leftRetry = g_tapRetryAction == RE::DEFAULT_OBJECT::kActionLeftAttack;
			if (leftRetry) {
				SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, 0.0f);
				SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, 0.0f);
			}
			const bool retried = g_tapRetry > 0.0f && !waitForSwing && SendGroundAttack(pc, g_tapRetryAction, g_retrySwing);
			if (leftRetry) {
				SetVPCGlobal(Forms::GLOB_H2HDB_DWEnable, DWEnableConfigured());
				SetVPCGlobal(Forms::GLOB_H2HDB_H2HEnable, H2HEnableConfigured());
			}
			if (retried) {
				if (cfg.logDiagnostics) logger::info("Hold decide: queued tap ({}) accepted at {:.0f} ms", leftRetry ? "left" : "right", MsSincePress());
				g_tapRetry = 0.0f;
				if (g_tapRetryFlips) MarkTapPending(leftRetry, g_retryForeign ? 0 : g_retrySwing);
				g_tapRetryFlips = false;
				if (std::exchange(g_fistPair, false)) {
					QueueTap(pc, 0.8f);
					g_tapRetryFlips = true;
				}
			} else if (g_tapRetry <= 0.0f) {
				if (cfg.logDiagnostics) RecordInput("Tap", "Expired", -1.0f, g_retrySwing);
				g_tapRetryFlips = false;
				g_repeatTap = false;
				if (cfg.logDiagnostics) logger::info("Hold decide: queued tap dropped (the engine kept refusing it)");
			}
		}

		if (const auto paused = g_holdAtPause.exchange(0); paused != 0) {
			bool graphAttacking = false;
			pc->GetGraphVariableBool("IsAttacking", graphAttacking);
			const bool attackUp = !pc->IsDead() && ((st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) || graphAttacking);
			if (attackUp) {
				g_holdStarted.store(true);
				if (paused == 2) g_releasing = true;
			}
			if (cfg.logDiagnostics) {
				logger::info("Hold Attack: game paused during the {}; after the menu: {}", paused == 2 ? "release" : "hold",
					!attackUp ? "attack over, nothing to release" : paused == 2 ? "release resumed" :
					g_attackButtons ? "attack button down, hold goes on" : "no attack button down, releasing");
			}
		}

		{
			static float s_strayFor = 0.0f;
			if (HoldGate::TakeStrayPose()) s_strayFor = 1.0f;
			if (s_strayFor > 0.0f) {
				s_strayFor -= dt;
				const bool left = pc->NotifyAnimationGraph("JLHA_ReleaseLeft");
				const bool right = pc->NotifyAnimationGraph("JLHA_ReleaseRight");
				if (left || right) s_strayFor = 0.0f;
				if (cfg.logDiagnostics && (left || right || s_strayFor <= 0.0f)) logger::info("Hold power attacks off: left-over held pose, release accepted={}", left || right);
			}
		}

		if (const int side = g_holdViews.View(firstView); side != 0) {
			g_holdStarted.store(side > 0);
			g_holdUnwanted.store(false);
			if (cfg.logDiagnostics) logger::info("Hold Attack: view change, {}", side > 0 ? "the hold is on screen again" : "no hold in this view, the raised pose of the other one ends");
		}
		if (const auto let = g_holdViews.Update(dt, 0.4f / std::clamp(cfg.powerChargeSpeed, 1.0f, 3.0f)); let == HoldViews::Let::kRelease) {
			pc->NotifyAnimationGraph("JLHA_ReleaseLeft");
			pc->NotifyAnimationGraph("JLHA_ReleaseRight");
		} else if (let == HoldViews::Let::kStop) {
			pc->NotifyAnimationGraph("attackStop");
		}

		MatchPowerRelease();
		static SwingID s_released{};
		if (g_releaseRequested && g_releaseFor == g_swings.armed) s_released = g_releaseFor;
		if (s_released && s_released == g_swings.armed && g_holdStarted.load()) g_releaseRequested = true;
		const bool inHoldState = g_holdStarted.load();
		if (!inHoldState) {
			g_releasing = false;
		} else if (!g_releasing && (g_releaseRequested || g_holdUnwanted.load() || !g_attackButtons || !cfg.enabled || !cfg.holdAttack || Dodge::IsDodging(pc))) {
			g_releasing = true;
			s_released = g_swings.armed;
			g_releaseElapsed = g_retryIn = 0.0f;
			if (!g_holdUnwanted.load()) PoseEngine::RequestGraphCrossFade(pc->GetFormID(), 0.12f);
		}
		g_releaseRequested = false;
		if (g_releasing) {
			g_releaseElapsed += dt;
			g_retryIn -= dt;
			if (g_releaseElapsed > 3.5f) {
				pc->NotifyAnimationGraph("attackStop");
				g_holdStarted.store(false);
				g_releasing = false;
			} else if (g_retryIn <= 0.0f && (g_holdUnwanted.load() ||
					   std::chrono::steady_clock::now() - g_holdStartTime >= std::chrono::milliseconds(
						   static_cast<int>(400.0f / std::clamp(cfg.powerChargeSpeed, 1.0f, 3.0f))))) {
				g_holdReleaseSent.store(true);
				const bool left = pc->NotifyAnimationGraph("JLHA_ReleaseLeft");
				const bool right = pc->NotifyAnimationGraph("JLHA_ReleaseRight");
				if (!left && !right) g_holdReleaseSent.store(false);
				if (cfg.logDiagnostics && g_heavyJump.load()) logger::info("Heavy air: release in air={} accepted={}", Offsets::InMidair(pc), left || right);
				g_retryIn = 0.10f;
			}
		}

		const bool holding = IsHoldingAttack();
		const bool airborneAttack = cfg.enabled && (cfg.jumpAttacks || (cfg.beastJumpAttacks && BeastCombat::IsBeast(pc))) && Offsets::InMidair(pc) && st &&
			st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone;

		if (cfg.enabled && cfg.noBowUnderwater && st && RightRangedWeapon(pc) && Water::PlayerSwimming() &&
			st->GetAttackState() >= RE::ATTACK_STATE_ENUM::kBowDraw) {
			if (!g_bowWaterStopped) {
				g_bowWaterStopped = true;
				const bool drawing = InBowDraw(pc);
				const bool stopped = pc->NotifyAnimationGraph("attackStop");
				AfterDrawStopped(pc, drawing);
				if (cfg.logDiagnostics) {
					logger::info("No bows while swimming: draw running at the swim start (attack state {}), attackStop accepted={}",
						static_cast<int>(st->GetAttackState()), stopped);
				}
			}
		} else {
			g_bowWaterStopped = false;
		}

		if (cfg.enabled) WatchFirstPerson(pc, st, dt);
		UpdateDualMove(cfg.enabled ? pc : nullptr, st, dt);
		PublishHeldMovement(cfg.enabled ? pc : nullptr, airborneAttack, dt);
		const bool bowSprint = g_bowSprint.load();
		const bool blockSprint = g_blockSprint.load();
		UpdateMoveBlend(pc, dt);
		UpdateHoldFootsteps(cfg.enabled ? pc : nullptr, (holding && cfg.holdRunSprint) || bowSprint || blockSprint, dt);
		if ((holding && cfg.holdRunSprint) || BowAimSprintable(pc) || BlockSprintable(pc)) Movement::EndEngineSprintForHold(pc);
		if (const int gait = g_holdGait.load(); gait > 0 && (holding || bowSprint || blockSprint)) {
			const float perSec = gait == 2 ? 7.0f * cfg.holdSprintStaminaMult : cfg.holdRunStaminaPerSec;
			if (perSec > 0.0f && !(gait == 2 && Movement::IsSprintFree(pc))) {
				if (auto* avo = pc->AsActorValueOwner()) {
					avo->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, -perSec * std::clamp(dt, 0.0f, 0.1f));
				}
			}
			static int s_lastGait = 0;
			if (cfg.logDiagnostics && gait != s_lastGait) logger::info("Hold Attack: moving at {} ({:.0f} u/s)", gait == 2 ? "sprint" : "run", g_holdMoveSpeed.load());
			s_lastGait = gait;
		}

		if (!cfg.enabled || !cfg.holdAttack) {
			if (g_lastSentMove != 0.0f) {
				g_smoothedMove = 0.0f;
				if (SetAllGraphsFloat(pc, "fJLHA_MoveInput", 0.0f)) g_lastSentMove = 0.0f;
			}
			return;
		}

		float ix = 0.0f, iy = 0.0f;
		bool hasInput = false;
		GetUnifiedMoveInput(ix, iy, hasInput);

		if (holding && hasInput) {
			auto* cam = RE::PlayerCamera::GetSingleton();
			const bool isFirstPerson = cam && cam->IsInFirstPerson();
			const bool isTargetLocked = static_cast<bool>(TDMBuiltin::GetCurrentTargetLock());
			if (!isFirstPerson && TDMBuiltin::IsDirectionalActive() && !isTargetLocked) {
				SetAllGraphsFloat(pc, "fVPC_HoldDirection", 0.0f);
				g_holdWay = 0.0f;
			} else {
				float camYaw = pc->GetAngleZ();
				if (cam && cam->currentState && cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson)) {
					camYaw += static_cast<RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.x;
				}
				const float wx = std::cos(camYaw) * ix + std::sin(camYaw) * iy;
				const float wy = std::cos(camYaw) * iy - std::sin(camYaw) * ix;
				const float actorYaw = pc->GetAngleZ();
				const float localX = wx * std::cos(actorYaw) - wy * std::sin(actorYaw);
				const float localY = wx * std::sin(actorYaw) + wy * std::cos(actorYaw);
				float dir01 = std::atan2(localX, localY) / (2.0f * 3.14159265f);
				if (dir01 < 0.0f) dir01 += 1.0f;
				SetAllGraphsFloat(pc, "fVPC_HoldDirection", dir01);
				g_holdWay = dir01 * 2.0f * 3.14159265f;
			}
		}

		const float targetMove = holding && hasInput ? 1.0f : 0.0f;
		g_holdWalks = holding && hasInput && g_holdGait.load() <= 0 && !pc->IsSneaking();
		const float step = std::clamp(dt * (hasInput ? 10.0f : 12.0f), 0.0f, 1.0f);
		g_smoothedMove += (targetMove - g_smoothedMove) * step;
		if (holding || airborneAttack || std::abs(g_smoothedMove - g_lastSentMove) > 0.005f || (!hasInput && g_lastSentMove > 0.001f)) {
			if (SetAllGraphsFloat(pc, "fJLHA_MoveInput", g_smoothedMove)) {
				g_lastSentMove = g_smoothedMove;
			}
		}
	}

	bool IsLeftFistHold()
	{
		return g_fistHoldLeft.load() && IsHoldingAttack();
	}

	void ResolveBowSprintPerks()
	{
		std::vector<RE::BGSPerk*> found;
		std::string list = GetConfig().bowSprintPerks;
		auto* dh = RE::TESDataHandler::GetSingleton();
		std::size_t pos = 0;
		while (dh && pos <= list.size()) {
			const auto comma = list.find(',', pos);
			std::string entry = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
			pos = comma == std::string::npos ? list.size() + 1 : comma + 1;
			const auto trim = [](std::string s) {
				const auto a = s.find_first_not_of(" \t");
				const auto b = s.find_last_not_of(" \t");
				return a == std::string::npos ? std::string{} : s.substr(a, b - a + 1);
			};
			entry = trim(entry);
			const auto bar = entry.find('|');
			if (entry.empty() || bar == std::string::npos) continue;
			const std::string plugin = trim(entry.substr(0, bar));
			std::string hex = trim(entry.substr(bar + 1));
			if (hex.starts_with("0x") || hex.starts_with("0X")) hex.erase(0, 2);
			RE::FormID id = 0;
			try {
				id = static_cast<RE::FormID>(std::stoul(hex, nullptr, 16));
			} catch (...) {
				logger::warn("Bow sprint perks: '{}' is not Plugin|0xFormID", entry);
				continue;
			}
			const auto* file = dh->LookupModByName(plugin);
			if (!file) {
				logger::info("Bow sprint perks: {} is not loaded, '{}' skipped", plugin, entry);
				continue;
			}
			id &= file->IsLight() ? 0xFFFu : 0xFFFFFFu;
			if (auto* perk = dh->LookupForm<RE::BGSPerk>(id, plugin)) {
				found.push_back(perk);
				logger::info("Bow sprint perks: {} ({:08X}) from '{}'", perk->GetName(), perk->GetFormID(), entry);
			} else {
				logger::warn("Bow sprint perks: no perk {:06X} in {}", id, plugin);
			}
		}
		if (found.empty()) {
			if (auto* ranger = RE::TESForm::LookupByID<RE::BGSPerk>(0x00058F63)) found.push_back(ranger);
			logger::warn("Bow sprint perks: none of '{}' resolved, using Ranger", list);
		}
		std::lock_guard lk(g_bowPerkMutex);
		g_bowPerks = std::move(found);
	}

	void OnDataLoaded()
	{
		{
			bool pack = false;
			for (const auto& p : AnimPacks::List()) {
				if (p.firstPerson) continue;
				for (const auto& sub : p.submods) {
					std::error_code ec;
					if (std::filesystem::exists(sub / "H2H_AttackPowerForwardLeftHand.hkx", ec) && !AnimPacks::SubmodDisabled(sub)) pack = true;
				}
			}
			g_leftFistPack.store(pack);
			logger::info("Left fist power punch: mirrored clip pack {}, travel matched to the right punch{}", pack ? "found" : "not found",
				pack ? "" : " - off");
		}
		ResolveBowSprintPerks();

		g_lastGlide.store(PlainJumps::GlideSerial());
		g_waitForPress = {};
		g_holdAtPause.store(0);
		g_holdViews.Reset();
		if (auto* pc = RE::PlayerCharacter::GetSingleton()) {
			EnsureAllPlayerGraphsBound(pc);
		}
	}

	namespace
	{
		void BowSprintCameraSmooth(RE::PlayerCharacter* pc)
		{
			static bool s_inWindow = false, s_havePrev = false, s_fading = false;
			static float s_prev[3]{}, s_smooth[3]{}, s_applied[3]{}, s_fadeFrom[3]{};
			static std::chrono::steady_clock::time_point s_last{}, s_windowEnd{}, s_fadeStart{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			const bool gap = now - s_last > std::chrono::milliseconds(200);
			s_last = now;
			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!pc || !cam || !cam->cameraRoot || !cam->currentState || !GetConfig().enabled ||
				!cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson) || gap) {
				s_inWindow = s_havePrev = s_fading = false;
				return;
			}
			auto* root = cam->cameraRoot.get();
			const auto& R3 = root->world.rotate;

			auto* tpsA = static_cast<RE::ThirdPersonState*>(cam->currentState.get());
			const auto pp = tpsA && tpsA->thirdPersonCameraObj ? tpsA->thirdPersonCameraObj->world.translate : pc->GetPosition();
			const RE::NiPoint3 rel = root->world.translate - pp;
			const float relv[3] = { rel.x, rel.y, rel.z };
			float cur[3]{};
			for (int k = 0; k < 3; ++k) cur[k] = R3.entry[0][k] * relv[0] + R3.entry[1][k] * relv[1] + R3.entry[2][k] * relv[2];
			if (g_bowSprint.load() || g_bowCarry.load()) s_windowEnd = now + std::chrono::milliseconds(500);
			const bool window = now < s_windowEnd;
			float apply[3]{};
			if (window) {
				if (!s_inWindow) {
					for (int k = 0; k < 3; ++k) s_smooth[k] = s_havePrev ? s_prev[k] : cur[k];
					s_inWindow = true;
					s_fading = false;
				}
				const float a = 1.0f - std::exp(-dt / 0.15f);
				for (int k = 0; k < 3; ++k) {
					s_smooth[k] += (cur[k] - s_smooth[k]) * a;
					apply[k] = s_smooth[k] - cur[k];
				}
				const float len = std::sqrt(apply[0] * apply[0] + apply[1] * apply[1] + apply[2] * apply[2]);
				if (len > 80.0f) {
					for (int k = 0; k < 3; ++k) { s_smooth[k] = cur[k]; apply[k] = 0.0f; }
				}
				for (int k = 0; k < 3; ++k) s_applied[k] = apply[k];
			} else if (s_inWindow) {
				s_inWindow = false;
				s_fading = true;
				s_fadeStart = now;
				for (int k = 0; k < 3; ++k) s_fadeFrom[k] = s_applied[k];
			}
			if (s_fading) {
				const float t = std::chrono::duration<float>(now - s_fadeStart).count() / 0.30f;
				if (t >= 1.0f) {
					s_fading = false;
				} else {
					const float keep = 1.0f - t * t * (3.0f - 2.0f * t);
					for (int k = 0; k < 3; ++k) apply[k] = s_fadeFrom[k] * keep;
				}
			}
			for (int k = 0; k < 3; ++k) s_prev[k] = cur[k] + apply[k];
			s_havePrev = true;

			static bool s_fInit = false;
			static RE::NiPoint3 s_fPos{}, s_fVel{};
			static float s_fWeight = 0.0f;
			const auto* stF = pc->AsActorState();
			const bool sprinting = (stF && stF->IsSprinting()) || g_bowSprint.load() || g_bowCarry.load() || window;
			s_fWeight = std::clamp(s_fWeight + (sprinting ? dt : -dt) / 0.30f, 0.0f, 1.0f);
			RE::NiPoint3 strideFix{};
			if (s_fWeight > 0.0f && dt > 0.0f) {
				const RE::NiPoint3 p = pp;
				if (!s_fInit || (p - s_fPos).Length() > 100.0f) {
					s_fPos = p;
					s_fVel = {};
					s_fInit = true;
				} else {
					const float al = 1.0f - std::exp(-dt / 0.08f);
					const float be = al * al / (2.0f - al);
					const RE::NiPoint3 pred = s_fPos + s_fVel * dt;
					const RE::NiPoint3 res = p - pred;
					s_fPos = pred + res * al;
					s_fVel = s_fVel + res * (be / dt);
				}
				strideFix = s_fPos - p;
				const float len = strideFix.Length();
				if (len > 15.0f) strideFix = strideFix * (15.0f / len);
				const float w = s_fWeight * s_fWeight * (3.0f - 2.0f * s_fWeight);
				strideFix = strideFix * w;
			} else {
				s_fInit = false;
			}
			if (apply[0] == 0.0f && apply[1] == 0.0f && apply[2] == 0.0f && strideFix.Length() < 1e-3f) return;

			root->local.translate.x += R3.entry[0][0] * apply[0] + R3.entry[0][1] * apply[1] + R3.entry[0][2] * apply[2] + strideFix.x;
			root->local.translate.y += R3.entry[1][0] * apply[0] + R3.entry[1][1] * apply[1] + R3.entry[1][2] * apply[2] + strideFix.y;
			root->local.translate.z += R3.entry[2][0] * apply[0] + R3.entry[2][1] * apply[1] + R3.entry[2][2] * apply[2] + strideFix.z;
			RE::NiUpdateData ud{};
			root->Update(ud);
		}
	}

	void Update()
	{
		const auto& cfg = GetConfig();

		if (cfg.logDiagnostics) {
			static int s_lastPad = -1;
			if (auto* dm = RE::BSInputDeviceManager::GetSingleton()) {
				const int pad = (dm->IsGamepadConnected() ? 1 : 0) | (dm->IsGamepadEnabled() ? 2 : 0) | (dm->GetGamepad() ? 4 : 0);
				if (pad != s_lastPad) {
					s_lastPad = pad;
					logger::info("Controller: input manager says connected={} enabled={} device={}", (pad & 1) != 0, (pad & 2) != 0, (pad & 4) != 0);
				}
			}
		}
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!cfg.enabled || !pc) return;
		BowSprintCameraSmooth(pc);

		if (g_dualBlockingActive && !CanDualOrH2HBlockNow(pc, cfg.dualWieldBlockMode, cfg.unarmedBlockMode) &&
			!(LeftWeaponOnly(pc) && cfg.dualWieldBlockMode == 1) && !g_spellGuard.up && g_guardKey.way != GuardKey::Way::kGuard) {
			SetDualBlockState(pc, false);
		}
	}
}
