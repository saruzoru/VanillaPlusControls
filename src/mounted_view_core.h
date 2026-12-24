// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "cast_aim_core.h"

namespace VPC::MountedView
{
	using namespace StepCore;

	constexpr float kEyeAhead = 8.0f, kEyeUp = 9.5f, kEyeSlide = 10.0f, kSlideFrom = 20.0f, kSlideTo = 55.0f;
	constexpr float kLookDown = 68.0f, kLookUp = 70.0f, kLookSide = 130.0f, kSideSoft = 95.0f;
	constexpr float kMostGap = 14.0f;

	inline V3 Forward(float yaw, float pitch) { return { std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch) }; }
	inline V3 EyeOffset(float yaw, float pitch)
	{
		const float ahead = kEyeAhead + kEyeSlide * Smooth01((-pitch / kDeg - kSlideFrom) / (kSlideTo - kSlideFrom));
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

	struct Follow
	{
		V3 at{}, speed{};
		bool valid{ false };

		void Step(const V3& to, float rate, float dt)
		{
			if (!valid) {
				at = to;
				speed = {};
				valid = true;
			}
			const V3 x = Sub(at, to), k = Scale(Add(speed, Scale(x, rate)), dt);
			const float d = std::exp(-rate * dt);
			at = Add(to, Scale(Add(x, k), d));
			speed = Scale(Sub(speed, Scale(k, rate)), d);
		}
	};

	inline float Ground(float slow, float slope)
	{
		constexpr float kMost = 10.0f * kDeg;
		const float late = slow - slope;
		return slope + std::copysign(kMost * (1.0f - std::exp(-std::abs(late) / kMost)), late);
	}

	inline Q4 Up(float angle) { return AxisAngle({ 1.0f, 0.0f, 0.0f }, angle); }

	constexpr V3 kSeat{ 0.0f, 5.0f, 134.0f };
	inline V3 OnSlope(const V3& head, float slope, float size)
	{
		const V3 seat = Scale(kSeat, size);
		V3 at = Add(Rot(Up(slope), seat), Rot(Up(0.2f * slope), Sub(head, seat)));
		at.z += 0.25f * std::max(0.0f, slope / kDeg) * size;
		return at;
	}

	inline V3 FromNeck(const V3& eye, const V3* line, int n, float size)
	{
		V3 best{};
		float d = 1e9f;
		for (int i = 0; i + 1 < n; ++i) {
			const V3 along = Sub(line[i + 1], line[i]), from = Sub(eye, line[i]);
			const V3 off = Sub(from, Scale(along, std::clamp(Dot(from, along) / std::max(1e-3f, Dot(along, along)), 0.0f, 1.0f)));
			if (const float l = Len(off); l < d) {
				d = l;
				best = off;
			}
		}
		if (!(d > 1.0f && d < 1000.0f)) return {};
		const float g = 68.0f * size - d;
		return Scale(best, 0.5f * (g + std::sqrt(g * g + 64.0f)) / d);
	}

	struct SwingInput
	{
		float yaw{ 0.0f }, pitch{ 0.0f }, view{ 0.0f }, dt{ 0.0f };
		bool melee{ false }, cast{ false };
	};
	struct SwingState
	{
		float melee{ 0.0f }, cast{ 0.0f }, lift{ 0.0f };

		bool Any() const { return melee > 0.0f || cast > 0.0f || lift > 0.05f; }
		void Step(const SwingInput& in)
		{
			const auto toward = [&](float& v, bool on, float inTime, float outTime) { v = std::clamp(v + (on ? in.dt / inTime : -in.dt / outTime), 0.0f, 1.0f); };
			toward(melee, in.melee, 0.12f, 0.25f);
			toward(cast, in.cast, 0.15f, 0.30f);
		}

		float Upright(const SwingInput& in) const
		{
			const float swing = Smooth01(melee) * (0.8f - 0.3f * Smooth01((-in.pitch / kDeg - 25.0f) / 35.0f));
			return in.view * std::max(swing, 0.8f * Smooth01(cast));
		}
	};

	constexpr float kLiftMost = 30.0f, kLiftBelow = 14.0f, kHandNear = 22.0f;

	inline bool HeadEye(const Bone* pose, const CastAim::Bones& b, const SwingInput& in, V3& eye)
	{
		Xf head{};
		if (!Model(pose, b.rig, b.head, head)) return false;
		eye = Add(head.t, EyeOffset(in.yaw, in.pitch));
		return true;
	}

	inline bool TurnUpperArm(Bone* pose, const CastAim::Bones& b, int arm, int weapon, float degrees)
	{
		Xf up{}, w{};
		if (!Model(pose, b.rig, b.arm[arm].upper, up) || !Model(pose, b.rig, weapon, w)) return false;
		const V3 a = Sub(Add(w.t, Rot(w.q, { 0.0f, 40.0f, 0.0f })), up.t);
		const float n = std::hypot(a.x, a.y);
		if (n < 5.0f || std::abs(degrees) < 0.01f) return false;
		SetModelTurn(pose, b.rig, b.arm[arm].upper, Mul(AxisAngle({ a.y / n, -a.x / n, 0.0f }, degrees * kDeg), up.q));
		return true;
	}

	inline void LiftSwing(Bone* pose, const CastAim::Bones& b, int arm, int weapon, SwingState& st, const SwingInput& in)
	{
		V3 eye{};
		Xf w{};
		float want = 0.0f;
		if (weapon > 0 && HeadEye(pose, b, in, eye) && Model(pose, b.rig, weapon, w)) {
			const V3 d = Sub(Add(w.t, Rot(w.q, { 0.0f, 40.0f, 0.0f })), eye);
			const float side = std::abs(WrapPi(std::atan2(d.x, d.y) - in.yaw)) / kDeg;
			want = std::clamp(in.pitch / kDeg - kLiftBelow - CastAim::Elevation(d), 0.0f, kLiftMost) *
				(1.0f - Smooth01((side - 60.0f) / 70.0f)) * Smooth01(st.melee) * in.view;

			const V3 look = Forward(in.yaw, in.pitch);
			const Bone keep = pose[b.arm[arm].upper];
			for (int i = 0; i < 4 && want > 0.1f; ++i) {
				TurnUpperArm(pose, b, arm, weapon, want);
				Xf hand{};
				const bool ok = Model(pose, b.rig, weapon, hand);
				pose[b.arm[arm].upper] = keep;
				if (!ok) break;
				const V3 h = Sub(hand.t, eye);
				const float deep = Dot(h, look);
				if (deep > kHandNear || deep < 6.0f || Len(Sub(h, Scale(look, deep))) > deep * 1.4f) break;
				want *= 0.6f;
			}
		}
		st.lift += (want - st.lift) * (1.0f - std::exp(-in.dt / 0.05f));
		if (weapon > 0 && st.lift > 0.05f) TurnUpperArm(pose, b, arm, weapon, st.lift);
	}

	inline void PointHeld(Bone* pose, const CastAim::Bones& b, int side, int node, const V3& want)
	{
		Xf held{}, hand{};
		if (node <= 0 || !Model(pose, b.rig, node, held) || !Model(pose, b.rig, b.arm[side].hand, hand)) return;
		V3 is = Rot(held.q, { 0.0f, 1.0f, 0.0f });
		if (Dot(is, want) < 0.0f) is = Scale(is, -1.0f);
		SetModelTurn(pose, b.rig, b.arm[side].hand, Mul(TurnFromTo(is, Unit(want)), hand.q));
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
