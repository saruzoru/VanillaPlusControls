// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "air_jump.h"

#include "config.h"
#include "dodge_sneak.h"
#include "dual_mounted.h"
#include "human_body.h"
#include "movement_sprint_jump.h"
#include "offsets.h"
#include "plain_jumps.h"

namespace VPC::AirJump
{
	namespace
	{
		constexpr float kSpeed = 420.0f;
		constexpr float kRising = 10.0f;

		int g_done = 0;
		bool g_air = false;
		bool g_extra = false;
		std::chrono::steady_clock::time_point g_at{};
		std::chrono::steady_clock::time_point g_passedAt{};
		float g_up = 0.0f;

		float Up(RE::bhkCharacterController* ctrl)
		{
			RE::hkVector4 v{};
			ctrl->GetLinearVelocityImpl(v);
			return v.quad.m128_f32[2] / RE::bhkWorld::GetWorldScale();
		}

		bool Jumping(const RE::bhkCharacterController* ctrl)
		{
			return ctrl && (ctrl->context.currentState == RE::hkpCharacterStateType::kJumping || ctrl->flags.any(RE::CHARACTER_FLAGS::kJumping));
		}

		bool Free(RE::PlayerCharacter* pc)
		{
			auto* st = pc->AsActorState();
			if (PlainJumps::Paragliding() || !st || pc->IsDead() || pc->IsOnMount() || pc->IsInKillMove() || st->IsSwimming() || st->IsFlying() || Dodge::IsDodging(pc)) return false;
			if (st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal || st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal ||
				st->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive) return false;
			for (const char* v : { "bAnimationDriven", "SkyParkourOngoing" }) {
				bool b = false;
				if (pc->GetGraphVariableBool(v, b) && b) return false;
			}
			return true;
		}

		const char* PlayTakeOff(RE::PlayerCharacter* pc, bool moving)
		{
			if (HasHumanBody(pc)) {
				const char* own = moving ? "VPC_AirJumpDirectional" : "VPC_AirJump";
				if (pc->NotifyAnimationGraph(own)) return own;
			}
			const char* game = moving ? "JumpDirectionalStart" : "JumpStandingStart";
			return pc->NotifyAnimationGraph(game) ? game : "none accepted";
		}

		void StartFallHere(RE::bhkCharacterController* ctrl)
		{
			ctrl->fallTime = 0.0f;
			RE::hkVector4 at{};
			ctrl->GetPositionImpl(at, true);
			ctrl->fallStartHeight = at.quad.m128_f32[2] / RE::bhkWorld::GetWorldScale();
		}

		bool TheirJump(RE::PlayerCharacter* pc, RE::bhkCharacterController* ctrl, float was)
		{
			const auto now = std::chrono::steady_clock::now();
			if (now - g_passedAt > std::chrono::milliseconds(500) || g_up - was < 150.0f || g_up < 100.0f || !Free(pc) || pc->AsActorState()->IsStaggered()) return false;
			const float timer = ctrl->fallTime;
			StartFallHere(ctrl);
			++g_done;
			g_extra = true;
			g_at = now;
			g_passedAt = {};
			RE::hkVector4 v{};
			ctrl->GetLinearVelocityImpl(v);
			float x = 0.0f, y = 0.0f;
			const char* clip = PlayTakeOff(pc, DualMounted::GetRawMoveInput(x, y) || std::hypot(v.quad.m128_f32[0], v.quad.m128_f32[1]) > 60.0f * RE::bhkWorld::GetWorldScale());
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 200) {
				logger::info("Extra jump: number {} by another mod, speed {:.0f} -> {:.0f} up, {:.2f} s on the game's air timer, take-off event {}", g_done, was, g_up, timer, clip);
			}
			return true;
		}
	}

	static int Done(RE::PlayerCharacter* pc)
	{
		if (g_air) return g_done;
		return Movement::SecondsSinceJumpAsked() < 0.35f || Jumping(pc->GetCharController()) ? 1 : 0;
	}

	bool Left(RE::PlayerCharacter* pc)
	{
		const int most = GetConfig().jumpOverhaulEnabled ? GetConfig().maxAirJumps : 1;
		return most > 1 && pc && Done(pc) < most;
	}

	bool Press(RE::PlayerCharacter* pc)
	{
		const auto& cfg = GetConfig();
		auto* ctrl = pc ? pc->GetCharController() : nullptr;
		if (!ctrl || cfg.maxAirJumps <= 1 || !Offsets::InMidair(pc) || !Left(pc) || !Free(pc)) return false;
		const int before = Done(pc);
		const float scale = RE::bhkWorld::GetWorldScale();
		RE::hkVector4 v{};
		ctrl->GetLinearVelocityImpl(v);
		const float was = v.quad.m128_f32[2] / scale, timer = ctrl->fallTime;
		v.quad.m128_f32[2] = std::max(v.quad.m128_f32[2], kSpeed * cfg.jumpHeightMult * scale);
		ctrl->SetLinearVelocityImpl(v);

		ctrl->flags.set(RE::CHARACTER_FLAGS::kJumping);
		ctrl->flags.reset(RE::CHARACTER_FLAGS::kSupport);
		StartFallHere(ctrl);
		g_up = v.quad.m128_f32[2] / scale;
		g_passedAt = {};
		g_done = before + 1;
		g_air = g_extra = true;
		g_at = std::chrono::steady_clock::now();
		float x = 0.0f, y = 0.0f;
		const bool moving = DualMounted::GetRawMoveInput(x, y) || std::hypot(v.quad.m128_f32[0], v.quad.m128_f32[1]) > 60.0f * scale;
		const char* clip = PlayTakeOff(pc, moving);
		if (cfg.logDiagnostics) {
			static int s_logs = 0;
			if (s_logs++ < 200) {
				logger::info("Extra jump: number {} of {}{}, speed {:.0f} -> {:.0f} up, {:.2f} s on the game's air timer, take-off event {}", g_done, cfg.maxAirJumps,
					before == 0 ? " (off a ledge, counts as the first)" : "", was, v.quad.m128_f32[2] / scale, timer, clip);
			}
		}
		return true;
	}

	void Passed() { g_passedAt = std::chrono::steady_clock::now(); }

	bool Update(RE::PlayerCharacter* pc, bool inAir, float airTime)
	{
		auto* ctrl = pc ? pc->GetCharController() : nullptr;
		const float was = std::exchange(g_up, ctrl ? Up(ctrl) : 0.0f);
		if (!inAir) {
			if (g_air && g_extra && GetConfig().logDiagnostics && ctrl) {
				static int s_logs = 0;
				if (s_logs++ < 200) {
					logger::info("Extra jump: landed {:.2f} s after jump {}, {}", SecondsSince(), g_done, ctrl->unk31E ? "on a made-up floor in the air" : "on the ground");
				}
			}
			g_air = g_extra = false;
			g_done = 0;
			return false;
		}
		if (!g_air) {
			g_air = true;
			g_done = Movement::SecondsSinceJumpAsked() < 0.35f ? 1 : 0;
		} else if (ctrl && TheirJump(pc, ctrl, was)) {
			return true;
		}
		if (!g_extra) {
			if (g_done == 0 && airTime < 0.15f && Jumping(ctrl)) g_done = 1;
			return false;
		}
		if (g_up > kRising) ctrl->fallTime = 0.0f;
		return false;
	}

	void Reset()
	{
		g_done = 0;
		g_air = g_extra = false;
	}

	float SecondsSince()
	{
		if (!g_extra) return kNone;
		return std::min(kNone, std::chrono::duration<float>(std::chrono::steady_clock::now() - g_at).count());
	}
}
