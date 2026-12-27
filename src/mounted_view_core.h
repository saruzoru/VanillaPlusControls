// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "cast_aim_core.h"

#include <limits>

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

	constexpr float kLookSoft = 15.0f;
	inline float LookSide(float before, float after, float most, float dt, float ride = 0.0f, float* his = nullptr)
	{
		float turn = WrapPi(after - before);
		if (his) *his = std::isfinite(turn) ? turn : 0.0f;
		if (!std::isfinite(before) || !std::isfinite(after + ride) || !(most > 1.0f * kDeg) || most > 179.5f * kDeg) return after + ride;
		const float soft = std::min(kLookSoft * kDeg, 0.5f * most);
		if (turn * before > 0.0f) turn *= 1.0f - 0.65f * Smooth01((std::abs(before) - (most - soft)) / soft);
		float to = before + turn + ride;
		if (std::abs(to) > most) {
			const float past = to * before > 0.0f ? std::max(0.0f, std::min(std::abs(to), std::abs(before)) - most) : 0.0f;
			to = std::copysign(most + std::max({ 0.0f, past * std::exp(-8.0f * dt) - 40.0f * kDeg * dt, past - 180.0f * kDeg * dt }), to);
		}
		if (his) *his = std::clamp(to - before - ride, std::min(turn, 0.0f), std::max(turn, 0.0f));
		return to;
	}

	struct Reins
	{
		static constexpr float kBack = 115.0f * kDeg, kFront = 105.0f * kDeg;
		static constexpr float kHalf = 178.0f * kDeg;
		static constexpr float kAhead = 45.0f * kDeg;
		static constexpr float kFastest = 400.0f * kDeg;
		static constexpr float kKept = 0.45f;

		bool  held{ false }, rear{ false }, back{ false };
		bool  led{ false };
		bool  came{ false };
		float key{ 0.0f }, keyed{ 0.0f };
		float rest{ 0.0f };
		float owed{ 0.0f }, quiet{ 0.0f };
		float mine{ 0.0f };
		float rate{ 0.0f }, gone{ 0.0f };
		float look{ 0.0f };

		struct Frame
		{
			float from{ 0.0f }, own{ 0.0f };
			float ride{ 0.0f }, turned{ 0.0f };
			bool  keys{ false }, may{ false };
			bool  lost{ false };
			float key{ 0.0f }, most{ 0.0f }, dt{ 0.0f };
			float off{ 0.0f };
			float lock{ std::numeric_limits<float>::quiet_NaN() };
		};

		float Step(const Frame& f)
		{
			const auto drop = [&](float part) { owed -= part, rest -= part, mine -= part; };
			if (!f.keys || !f.may || f.own * owed < 0.0f) drop(owed);
			if (!f.keys) held = rear = back = led = false;
			else {
				const bool was = rear, first = !std::exchange(held, true), freed = std::exchange(led, std::isfinite(f.lock)) && !led;
				const float change = WrapPi(f.key - std::exchange(key, f.key));
				rear = std::abs(key) > (was ? kFront : kBack) || (was && std::abs(key - keyed) < 25.0f * kDeg);
				back = f.may && rear;
				if (first || rear != was || !back) came = false, gone = mine = 0.0f;
				if (first || rear != was || (!rear && (freed || std::abs(key - keyed) > 25.0f * kDeg))) {
					keyed = key;
					rest = f.from + owed + key + (first ? f.off : 0.0f);

					if (std::abs(key) > 165.0f * kDeg || (back && std::abs(rest) > 230.0f * kDeg)) rest = WrapPi(rest);
					if (back) owed = 0.0f;

					if (back && std::abs(rest) > 165.0f * kDeg && std::abs(rest) < 195.0f * kDeg && rest * f.turned < 0.0f && std::abs(f.turned) > 45.0f * kDeg * f.dt) rest -= std::copysign(2.0f * kPi, rest);
				} else {
					rest += came ? -change : change;

					if (back && !came && std::abs(rest - mine) > (std::abs(WrapPi(key - keyed)) > 25.0f * kDeg ? 180.0f : 195.0f) * kDeg) rest = WrapPi(rest - mine) + mine, keyed = key;
				}
			}
			float own = f.own;
			const bool behind = std::isfinite(f.lock) && std::abs(f.lock) > f.most;
			if (behind) {
				const float side = std::abs(f.lock) < 165.0f * kDeg || f.from == 0.0f ? f.lock : f.from;
				own = std::clamp((std::copysign(f.most, side) - f.from) * std::min(1.0f, 8.0f * f.dt), -kFastest * f.dt, kFastest * f.dt);
			}
			const float round = rate * f.dt, fastest = kFastest * f.dt;
			const float pull = std::clamp(round + (std::abs(owed) < 0.05f * kDeg ? owed : owed * (1.0f - std::exp(-f.dt / 0.06f))), -fastest, fastest) - round;
			if (!back) {
				own += round;
				rate = std::abs(rate) < 2.0f * kDeg ? 0.0f : rate * std::exp(-f.dt / 0.06f);
			}
			const float most = back ? std::max(f.most, std::abs(f.from)) : f.most;
			float his = 0.0f;
			look = LookSide(f.from, WrapPi(f.from + std::clamp(own + pull, -3.14f, 3.14f)), most, f.dt, back ? 0.0f : f.ride, &his);
			rest += back ? -f.turned : f.ride;
			if (f.keys && f.may) {
				rest += own, mine += own;
				owed += own - his;
				quiet = f.own * owed > 0.0f ? 0.0f : quiet + f.dt;
				if (quiet > kKept) drop(owed * (1.0f - std::exp(-f.dt / 0.05f)));
				if (const float over = std::abs(rest) - kHalf; over > 0.0f && rest * owed > 0.0f) drop(std::copysign(std::min(over, std::abs(owed)), owed));
			} else {
				rest += his;
			}
			if (!back) {
				if (std::isfinite(f.lock)) rest = WrapPi((behind || std::abs(look) > f.most - 3.0f * kDeg ? f.lock : look) + key);

				else if (f.keys && f.may && std::abs(owed) < 0.1f * kDeg && std::abs(key) < f.most + kDeg && std::abs(look) < f.most - kDeg)
					rest += std::clamp(WrapPi(look + key - rest), -90.0f * kDeg * f.dt, 90.0f * kDeg * f.dt);
				return look;
			}
			const float at = f.from + his - f.turned;

			const float ahead = std::clamp(rest * at > 0.0f ? std::abs(at) : 0.0f, kAhead, std::max(kAhead, std::abs(rest)));
			const float want = f.lost ? 0.0f : std::clamp(6.0f * (std::clamp(rest, -ahead, ahead) - at), -kFastest, kFastest);
			rate += (want - rate) * (1.0f - std::exp(-f.dt / 0.04f));
			look = std::clamp(at + rate * f.dt, -most, most);
			gone += look - at;
			came = came || std::abs(gone) > 90.0f * kDeg || std::abs(rest - at) < 15.0f * kDeg;
			return look;
		}

		static bool Other(float now, float made) { return std::abs(WrapPi(now - made)) > 60.0f * kDeg || (std::abs(made) > kFront && std::abs(now) < kFront); }

		float Off() const
		{
			if (!held) return 0.0f;
			const float off = WrapPi(std::clamp(rest, -kHalf, kHalf) - key - look);
			return !back && std::abs(off) < 0.5f * kDeg ? 0.0f : off;
		}
	};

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
