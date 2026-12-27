// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "cast_aim_core.h"

namespace VPC::MountedView
{
	using namespace StepCore;

	constexpr float kEyeAhead = 8.0f, kEyeUp = 9.5f, kEyeSlide = 10.0f, kSlideFrom = 20.0f, kSlideTo = 55.0f;
	constexpr float kMostGap = 2.0f;

	inline V3 Forward(float yaw, float pitch) { return { std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch) }; }
	inline V3 EyeOffset(float yaw, float pitch)
	{
		const float ahead = kEyeAhead + kEyeSlide * Smooth01((-pitch / kDeg - kSlideFrom) / (kSlideTo - kSlideFrom));
		return { std::sin(yaw) * ahead, std::cos(yaw) * ahead, kEyeUp };
	}

	inline V3 RiderEyeOffset(float yaw, float pitch, float forward)
	{
		const float level = std::isfinite(forward) ? std::clamp(forward, 0.0f, 12.0f) : 5.0f;
		const float down = Smooth01((-pitch / kDeg - kSlideFrom) / (kSlideTo - kSlideFrom));
		const float ahead = std::lerp(level, std::max(level, kEyeAhead), down);
		return { std::sin(yaw) * ahead, std::cos(yaw) * ahead, kEyeUp };
	}

	struct EyeFilter
	{
		V3 slow{}, speed{}, out{};
		bool valid{ false };

		void Step(const V3& raw, float bob, float dt, float rate = 5.0f)
		{
			if (!valid || Len(Sub(raw, slow)) > 120.0f) {
				slow = raw;
				speed = {};
				valid = true;
			}
			const float kOmega = rate;
			const V3 x = Sub(slow, raw);
			const V3 k = Scale(Add(speed, Scale(x, kOmega)), dt);
			const float d = std::exp(-kOmega * dt);
			slow = Add(raw, Scale(Add(x, k), d));
			speed = Scale(Sub(speed, Scale(k, kOmega)), d);
			V3 gap = Scale(Sub(slow, raw), 1.0f - std::clamp(bob, 0.0f, 1.0f));
			const float l = Len(gap);
			if (l > 1e-3f) gap = Scale(gap, kMostGap * (1.0f - std::exp(-l / kMostGap)) / l);
			out = Add(raw, gap);
		}
	};

	struct SwingInput
	{
		float yaw{ 0.0f }, pitch{ 0.0f };
	};

	inline bool HeadEye(const Bone* pose, const CastAim::Bones& b, const SwingInput& in, V3& eye)
	{
		Xf head{};
		if (!Model(pose, b.rig, b.head, head)) return false;
		eye = Add(head.t, EyeOffset(in.yaw, in.pitch));
		return true;
	}

	struct CastPose
	{
		float weight{ 0.0f };
		float raise{ 1.0f };
		float thrust{ 0.0f };
		float close{ 0.0f };
		V3 rest{ 16.0f, 28.0f, -20.0f };
	};

	inline void CastArm(Bone* pose, const Bone* clip, const CastAim::Bones& b, int side, const CastPose& c, const SwingInput& in)
	{
		const float w = Smooth01(c.weight);
		const auto& arm = b.arm[side];
		if (w <= 0.0f) return;
		const float s = side == 0 ? -1.0f : 1.0f;
		SwingInput look = in;
		const float across = -75.0f * kDeg, out = 100.0f * kDeg;
		look.yaw = s * std::clamp(s * in.yaw, across, out) * c.raise;
		look.pitch = std::clamp(in.pitch, -60.0f * kDeg, 55.0f * kDeg);
		V3 eye{};
		Xf up{}, fore{}, hand{}, shown{};
		const Bone was[4]{ pose[arm.clavicle], pose[arm.upper], pose[arm.forearm], pose[arm.hand] };
		if (!HeadEye(pose, b, look, eye) || !Model(pose, b.rig, arm.upper, up) || !Model(pose, b.rig, arm.forearm, fore) ||
			!Model(pose, b.rig, arm.hand, hand) || !Model(clip, b.rig, arm.hand, shown)) return;
		const V3 f = Forward(look.yaw, look.pitch), r{ std::cos(look.yaw), -std::sin(look.yaw), 0.0f }, u = Cross(r, f);
		const float ahead = std::lerp(c.rest.y, std::lerp(27.0f, 42.0f, c.thrust), c.raise);
		const float beside = std::lerp(c.rest.x, std::lerp(12.5f, 9.0f, c.thrust) - 4.0f * c.close, c.raise);
		const float below = std::lerp(-c.rest.z, std::lerp(13.0f, 10.5f, c.thrust), c.raise);
		const V3 at = Add(eye, Add(Scale(f, ahead), Add(Scale(r, s * beside), Scale(u, -below))));

		Xf blade{};
		if (Model(pose, b.rig, arm.clavicle, blade)) {
			const Q4 all = TurnFromTo(Sub(up.t, blade.t), Sub(at, blade.t));
			const float angle = 2.0f * std::acos(std::min(1.0f, std::abs(all.w)));
			if (angle > 0.01f) SetModelTurn(pose, b.rig, arm.clavicle, Mul(Slerp({}, all, std::min(1.0f, 14.0f * kDeg / angle)), blade.q));
			if (!Model(pose, b.rig, arm.upper, up) || !Model(pose, b.rig, arm.forearm, fore) || !Model(pose, b.rig, arm.hand, hand)) return;
		}
		const V3 a = Sub(fore.t, up.t), d = Sub(hand.t, fore.t), whole = Sub(hand.t, up.t);
		const float l1 = Len(a), l2 = Len(d);
		V3 to = Sub(at, up.t);
		if (l1 < 1.0f || l2 < 1.0f || Len(to) < 1.0f || Len(whole) < 1.0f) return;
		const float reach = std::clamp(Len(to), std::abs(l1 - l2) + 4.0f, (l1 + l2) * 0.97f);
		const V3 n = Unit(to), old = Unit(whole);
		const auto off = [](const V3& v, const V3& unit) { return Sub(v, Scale(unit, Dot(v, unit))); };
		const V3 bendWas = Unit(off(a, old)), bend = Unit(off({ s * 0.55f, -0.25f, -0.8f }, n));
		if (Len(bend) < 0.5f) return;
		const float along = (reach * reach + l1 * l1 - l2 * l2) / (2.0f * reach);
		const V3 e = Add(Scale(n, along), Scale(bend, std::sqrt(std::max(0.0f, l1 * l1 - along * along))));
		const V3 rest = Sub(Scale(n, reach), e);
		const auto turn = [&](const V3& from, const V3& dir) {
			const Q4 q = TurnFromTo(from, dir);
			const V3 unit = Unit(dir), sideWas = Unit(off(Rot(q, Cross(old, bendWas)), unit)), sideNow = Unit(off(Cross(n, bend), unit));
			if (Len(sideWas) < 0.5f || Len(sideNow) < 0.5f) return q;
			return Norm(Mul(AxisAngle(unit, std::atan2(Dot(Cross(sideWas, sideNow), unit), Dot(sideWas, sideNow))), q));
		};
		SetModelTurn(pose, b.rig, arm.upper, Mul(turn(a, e), up.q));
		SetModelTurn(pose, b.rig, arm.forearm, Mul(turn(d, rest), fore.q));

		const Q4 aim = Mul(AxisAngle({ 0.0f, 0.0f, 1.0f }, -look.yaw), AxisAngle({ 1.0f, 0.0f, 0.0f }, look.pitch));
		if (Xf now{}; Model(pose, b.rig, arm.hand, now)) {
			const Q4 all = Mul(Mul(aim, shown.q), Conj(now.q));
			const float angle = 2.0f * std::acos(std::min(1.0f, std::abs(all.w)));
			if (angle > 0.01f) SetModelTurn(pose, b.rig, arm.hand, Mul(Slerp({}, all, std::min(1.0f, 60.0f * kDeg / angle)), now.q));
		}
		const int part[4]{ arm.clavicle, arm.upper, arm.forearm, arm.hand };
		for (int i = 0; i < 4; ++i) pose[part[i]].q = Norm(Slerp(was[i].q, pose[part[i]].q, w));
	}
}
