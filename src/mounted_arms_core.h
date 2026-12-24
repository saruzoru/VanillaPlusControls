// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "mounted_view_core.h"

namespace VPC::MountedArms
{
	using namespace MountedView;

	enum Job : std::uint8_t
	{
		kAsIs,
		kReins,
		kReady,
		kStrike,
		kShield,
		kHip,
		kWhole,
		kJobs
	};

	struct ArmPose
	{
		Xf upper{}, fore{}, hand{};
		Xf blow{};
		V3 shoulder{}, out{};
		V3 grip{};
	};
	struct Turned
	{
		Xf upper{}, fore{}, hand{};
	};
	struct ArmState
	{
		float weight[kJobs]{ 1.0f }, from[kJobs]{};
		Job target{ kJobs };
		float phase{ 1.0f };

		void Step(Job job, float dt)
		{
			if (job != target) {
				phase = target == kJobs ? 1.0f : 0.0f;
				target = job;
				for (int j = 0; j < kJobs; ++j) from[j] = weight[j];
			}
			const float time = job == kStrike ? 0.105f : job == kAsIs || job == kWhole ? 0.14f : job == kHip ? 0.21f : 0.24f;
			phase = std::min(1.0f, phase + dt / time);
			const float w = Smooth01(phase);
			for (int j = 0; j < kJobs; ++j) weight[j] = std::lerp(from[j], j == job ? 1.0f : 0.0f, w);
		}
	};
	constexpr float kHalf80 = 0.8390996f;
	struct View
	{
		float yaw{ 0.0f }, pitch{ 0.0f }, in{ 1.0f };
		float half{ kHalf80 };
		float both{ 1.0f };
		V3 sway{};
		V3 raise{};
		V3 aside{};
		V3 original{};
		float nearest{ 16.0f };
	};

	struct Sway
	{
		V3 slow{}, at{}, speed{};
		float lift{ 0.0f }, liftSpeed{ 0.0f };
		bool valid{ false };

		V3 Step(const V3& neck, float slope, float dt)
		{
			if (!valid || Len(Sub(neck, slow)) > 60.0f) {
				*this = {};
				slow = neck;
				valid = true;
			}
			slow = Lerp(slow, neck, 1.0f - std::exp(-1.5f * dt));
			const auto spring = [dt](float& x, float& v, float to, float w) {
				const float k = (v + (x - to) * w) * dt, d = std::exp(-w * dt);
				x = to + (x - to + k) * d;
				v = (v - k * w) * d;
			};
			spring(at.y, speed.y, 0.35f * (neck.y - slow.y), 9.0f);
			spring(at.z, speed.z, 0.35f * (neck.z - slow.z), 9.0f);
			spring(lift, liftSpeed, std::clamp(0.15f * (slope - 15.0f), 0.0f, 3.0f), 6.0f);
			const auto soft = [](float x) { return 1.6f * std::tanh(x / 1.6f); };
			return { 0.0f, soft(at.y), soft(at.z) + lift };
		}
	};

	inline Xf Then(const Xf& a, const Xf& b) { return { Norm(Mul(a.q, b.q)), Add(Rot(a.q, b.t), a.t) }; }
	inline Xf Undo(const Xf& a)
	{
		const Q4 q = Conj(a.q);
		return { q, Scale(Rot(q, a.t), -1.0f) };
	}
	inline V3 Off(const V3& v, const V3& unit) { return Sub(v, Scale(unit, Dot(v, unit))); }

	inline Q4 TurnFrame(const V3& a, const V3& an, const V3& b, const V3& bn)
	{
		const Q4 q = TurnFromTo(a, b);
		const V3 u = Unit(b), from = Unit(Off(Rot(q, an), u)), to = Unit(Off(bn, u));
		if (Len(from) < 0.5f || Len(to) < 0.5f) return q;
		return Norm(Mul(AxisAngle(u, std::atan2(Dot(Cross(from, to), u), Dot(from, to))), q));
	}

	constexpr Q4 kReinsTurn[2]{ { 0.058f, 0.576f, 0.813f, -0.052f }, { -0.058f, 0.576f, 0.813f, 0.052f } };
	constexpr Q4 kReadyTurn[2]{ { 0.633f, -0.528f, -0.545f, -0.154f }, { 0.587f, 0.624f, 0.449f, -0.255f } };

	inline Xf HeldAt(const V3& ahead, const V3& low, const Q4& turn, float share, const View& v)
	{
		const float p = v.pitch / kDeg, lift = 0.25f * std::clamp(p, -25.0f, 12.0f), aside = std::clamp(0.20f * v.yaw / kDeg, -10.0f, 10.0f);
		const float down = Smooth01((-p - 32.0f) / 28.0f), wide = v.half / kHalf80;
		const auto about = [](float right, float up) { return Mul(AxisAngle({ 0.0f, 0.0f, 1.0f }, -right * kDeg), AxisAngle({ 1.0f, 0.0f, 0.0f }, up * kDeg)); };
		const V3 rest{ ahead.x * std::sqrt(wide), ahead.y, ahead.z * std::pow(wide, 0.8f) };
		return { Norm(Mul(about(aside * (1.0f - down), share * (lift * (1.0f - down) - 30.0f * down)), turn)), Add(Lerp(Rot(about(aside, lift), rest), low, down), v.sway) };
	}
	inline Xf ReinsAt(int hand, const View& v)
	{
		const float side = hand == 0 ? -1.0f : 1.0f;

		const V3 rest{ side * std::lerp(11.0f, 13.0f, v.both), 23.0f, -42.0f };
		return { kReinsTurn[hand], Add(rest, v.sway) };
	}
	inline Xf ReadyAt(int hand, const View& v)
	{
		const float side = hand == 0 ? -1.0f : 1.0f;
		return HeldAt({ side * 20.0f, 28.0f, -23.0f }, { side * 20.0f, 24.0f, -37.0f }, kReadyTurn[hand], 0.6f, v);
	}

	inline V3 ShieldAt(float side, const View& v)
	{
		const float down = Smooth01((-v.pitch / kDeg - 10.0f) / 50.0f);
		return Lerp({ side * 27.0f, 24.0f, -33.0f }, { side * 24.0f, 22.0f, -42.0f }, down);
	}

	struct Cut
	{
		V3 upper{}, fore{};
		Q4 wrist{};
	};

	struct Blow
	{
		Cut last{};
		bool mirrored{ false };
		void End() { *this = {}; }
	};

	inline void Strikes(ArmPose& a, int hand, const V3& grip, Blow& blow, const View& v, const Cut* from = nullptr)
	{
		if (from) {
			blow.last = *from;
			blow.mirrored = true;
		}
		const Cut live{ Sub(a.fore.t, a.upper.t), Sub(a.hand.t, a.fore.t), a.hand.q };
		const Cut& cut = blow.mirrored ? blow.last : live;
		const V3 arm = Add(cut.upper, cut.fore);
		const float side = hand == 0 ? -1.0f : 1.0f;
		const Q4 look = Mul(Yaw(-v.yaw), Up(v.pitch)), back = Conj(look);
		const V3 eye = Sub(EyeOffset(v.yaw, v.pitch), EyeOffset(0.0f, 0.0f));

		const V3 reach = Rot(back, arm);
		const V3 axis = Rot(back, Unit(Rot(cut.wrist, grip)));
		const float depth = std::max(34.0f, v.nearest + 19.0f) + 4.0f * std::tanh(reach.y / 24.0f);
		const float wide = std::clamp(v.half / kHalf80, 0.55f, 1.3f);
		const float x = side * 8.0f + 18.5f * std::tanh(reach.x / 22.0f);
		const float z = -4.8f + 8.5f * std::tanh((reach.z + 3.0f * axis.z) / 16.0f);
		const V3 at{ x * std::sqrt(wide), depth, z * wide };

		const float ahead = 0.17f + 0.22f * (1.0f - axis.z) + 0.5f * (axis.y + std::hypot(axis.y, 0.30f));
		const V3 blade = Rot(look, Unit({ axis.x, ahead, axis.z }));
		const Q4 rest = Mul(look, kReadyTurn[hand]);
		const Q4 aimed = Norm(Mul(TurnFromTo(Rot(rest, grip), blade), rest));
		const V3 fingers{ 0.0f, 0.0f, 1.0f };
		const float roll = Dot(Cross(Rot(aimed, fingers), Rot(cut.wrist, fingers)), blade);
		a.blow = { Norm(Mul(AxisAngle(blade, 0.50f * roll), aimed)), Add(eye, Rot(look, at)) };
		a.grip = grip;

		const V3 base{ side * 8.0f + 0.40f * at.x, v.nearest - 7.0f, -v.nearest * v.half * 0.5625f - 16.0f };
		a.shoulder = Add(eye, Rot(look, base));
		const V3 bend = Off(cut.upper, Unit(arm));
		const V3 pole = Rot(TurnFromTo(arm, Sub(a.blow.t, a.shoulder)), Unit(bend));
		const V3 out = Rot(look, { side * 0.70f, -0.15f, -0.85f });
		a.out = Unit(Lerp(out, pole, 0.28f * Smooth01(Len(bend) / 4.0f)));
	}

	inline Xf HipAt(int hand)
	{
		const float side = hand == 0 ? -1.0f : 1.0f;
		const Q4 blade = Mul(AxisAngle({ 0.0f, 1.0f, 0.0f }, side * -10.0f * kDeg), AxisAngle({ 1.0f, 0.0f, 0.0f }, -110.0f * kDeg));
		return { Norm(Mul(blade, ReadyAt(hand, {}).q)), { side * 17.0f, 12.0f, -42.0f } };
	}

	inline V3 PastEyes(const ArmPose& a, const View& v, float nearest)
	{
		constexpr float kThick = 6.0f;
		const V3 look = Forward(v.yaw, v.pitch), right{ std::cos(v.yaw), -std::sin(v.yaw), 0.0f }, up = Cross(right, look), eye = Sub(EyeOffset(v.yaw, v.pitch), EyeOffset(0.0f, 0.0f));
		const auto at = [&](const V3& p) {
			const V3 d = Sub(p, eye);
			return V3{ Dot(d, right), Dot(d, look), Dot(d, up) };
		};
		const V3 line[4]{ at(Add(a.hand.t, Rot(a.hand.q, { 0.0f, 0.0f, 9.0f }))), at(a.hand.t), at(a.fore.t), at(a.upper.t) };
		for (int i = 0; i < 3; ++i) {
			if (!(line[i].y > nearest) || line[i + 1].y > nearest) continue;
			const V3 cut = Lerp(line[i], line[i + 1], (line[i].y - nearest) / (line[i].y - line[i + 1].y));
			const float wide = nearest * v.half + kThick, high = nearest * v.half * 0.5625f + kThick;
			const float way = std::min((wide - cut.x) / 0.8f, (cut.z + high) / 0.6f);
			if (way <= 0.0f) return {};
			return Add(Scale(right, 0.8f * way), Scale(up, -0.6f * way));
		}
		return {};
	}

	inline bool Solve(const ArmPose& a, const ArmState& st, const View& v, float side, Turned& out)
	{
		const V3 bone1 = Sub(a.fore.t, a.upper.t), bone2 = Sub(a.hand.t, a.fore.t), whole = Sub(a.hand.t, a.upper.t);
		const float l1 = Len(bone1), l2 = Len(bone2);
		if (!(l1 > 4.0f && l1 < 80.0f && l2 > 4.0f && l2 < 80.0f)) return false;
		float w[kJobs];
		for (int j = 0; j < kJobs; ++j) w[j] = st.weight[j] * std::clamp(v.in, 0.0f, 1.0f);
		if (w[kReins] + w[kReady] + w[kStrike] + w[kShield] + w[kHip] + w[kWhole] <= 0.001f) return false;
		const V3 raise = Add(Rot(AxisAngle({ 0.0f, 0.0f, 1.0f }, -v.yaw), v.raise), v.aside);
		if (w[kReins] + w[kReady] + w[kStrike] + w[kShield] + w[kHip] <= 0.001f) {
			out.upper = out.fore = out.hand = { {}, Add(Scale(raise, w[kWhole]), Scale(v.original, st.weight[kAsIs])) };
			return true;
		}

		const V3 hinge{ 1.0f, 0.0f, 0.0f }, poleWas = Unit(Off(Cross(Rot(a.upper.q, hinge), Unit(whole)), Unit(whole)));
		V3 shoulder = a.upper.t, hand = a.hand.t, pole = poleWas;
		const auto go = [&](float share, const V3& handTo, const V3& shoulderBy, const V3& poleTo) {
			hand = Add(hand, Scale(Sub(handTo, a.hand.t), share));
			shoulder = Add(shoulder, Scale(shoulderBy, share));
			pole = Add(pole, Scale(Sub(poleTo, poleWas), share));
		};
		const int own = side < 0.0f ? 0 : 1;
		Xf reins = ReinsAt(own, v), ready = ReadyAt(own, v), hip = HipAt(own);

		const auto follow = [&](Xf& target, V3 rest, float distance, float turn) {
			const V3 d = Sub(a.hand.t, rest);
			target.t = Add(target.t, Scale(d, distance / std::hypot(12.0f, Len(d))));
			const float aligned = Smooth01(std::abs(QDot(target.q, a.hand.q)) / 0.35f);
			target.q = Norm(Slerp(target.q, a.hand.q, turn * aligned));
		};
		if (w[kReins] > 0.0f) follow(reins, { side * 10.0f, 9.0f, -55.0f }, 1.6f, 0.0f);
		if (w[kReady] > 0.0f) follow(ready, { side * 20.0f, 11.0f, -44.0f }, 6.0f, 0.22f);
		if (w[kHip] > 0.0f) follow(hip, { side * 17.0f, 4.0f, -45.0f }, 10.0f, 0.35f);
		if (st.weight[kAsIs] > 0.0f) go(st.weight[kAsIs], Add(a.hand.t, v.original), v.original, poleWas);
		if (w[kReins] > 0.0f) go(w[kReins], reins.t, { side * 1.0f, 2.0f, 1.0f }, { side * 0.8f, -0.1f, -0.6f });
		if (w[kReady] > 0.0f) go(w[kReady], ready.t, { side * 2.0f, 6.0f, 2.0f }, { side * 0.75f, -0.1f, -0.7f });
		if (w[kShield] > 0.0f) {
			Xf shield{ {}, ShieldAt(side, v) };
			follow(shield, { side * 22.0f, 7.0f, -46.0f }, 8.0f, 0.0f);
			go(w[kShield], shield.t, { side * 2.0f, 2.0f, 0.0f }, { side * 0.75f, -0.1f, -0.7f });
		}
		if (w[kHip] > 0.0f) go(w[kHip], hip.t, { side * 2.0f, 0.0f, 0.0f }, { side * 0.6f, -0.6f, -0.1f });
		if (w[kWhole] > 0.0f) go(w[kWhole], Add(a.hand.t, raise), raise, poleWas);
		if (w[kStrike] > 0.0f) go(w[kStrike], a.blow.t, Sub(a.shoulder, a.upper.t), a.out);
		V3 to = Sub(hand, shoulder);
		float d = Len(to);
		if (!std::isfinite(d)) return false;
		const float most = (l1 + l2) * 0.985f, least = std::abs(l1 - l2) + 3.0f;
		const float wasReach = Len(whole);
		if (d > std::max(most, wasReach)) {
			shoulder = Sub(hand, Scale(to, std::max(most, wasReach) / d));
			to = Sub(hand, shoulder);
			d = Len(to);
		}
		if (d < least) {
			to = Scale(Unit(d > 1.0f ? to : whole), least);
			shoulder = Sub(hand, to);
			d = least;
		}
		const V3 u = Unit(to);
		pole = Unit(Off(pole, u));
		if (Len(pole) < 0.5f) pole = Unit(Off({ side * 0.5f, 0.0f, -1.0f }, u));
		const float along = (d * d + l1 * l1 - l2 * l2) / (2.0f * d), out2 = l1 * l1 - along * along;
		V3 elbow = Add(shoulder, Add(Scale(u, along), Scale(pole, std::sqrt(std::max(0.0f, out2)))));
		if (w[kStrike] > 0.0f) {
			const V3 look = Forward(v.yaw, v.pitch), up = Cross({ std::cos(v.yaw), -std::sin(v.yaw), 0.0f }, look);
			const V3 eye = Sub(EyeOffset(v.yaw, v.pitch), EyeOffset(0.0f, 0.0f));
			const float plane = v.nearest + 2.0f;
			const float bottom = -plane * v.half * 0.5625f - 8.0f;
			const auto over = [&](const V3& p, const V3& q) {
				const V3 a0 = Sub(p, eye), a1 = Sub(q, eye);
				const float d0 = Dot(a0, look), d1 = Dot(a1, look);
				if (plane < std::min(d0, d1) || plane > std::max(d0, d1)) return 0.0f;
				const float t = std::abs(d1 - d0) > 0.001f ? (plane - d0) / (d1 - d0) : 0.5f;
				return std::max(0.0f, Dot(Lerp(a0, a1, t), up) - bottom);
			};
			const float high = std::max({ over(shoulder, elbow), over(elbow, hand), Dot(Sub(shoulder, eye), up) - bottom });
			const V3 lower = Scale(up, high * w[kStrike]);
			shoulder = Sub(shoulder, lower);
			elbow = Sub(elbow, lower);
			hand = Sub(hand, lower);
		}
		const V3 new1 = Sub(elbow, shoulder), new2 = Sub(hand, elbow);
		const V3 sideNow = Cross(u, pole);
		const Q4 q1 = TurnFrame(bone1, Rot(a.upper.q, hinge), new1, sideNow), q2 = TurnFrame(bone2, Rot(a.fore.q, hinge), new2, sideNow);

		Q4 qh = q2;
		if (const float own2 = w[kReins] + w[kReady] + w[kStrike] + w[kHip]; own2 > 0.0f) {
			Q4 held = w[kReins] + w[kReady] > 0.0f ? Slerp(reins.q, ready.q, w[kReady] / (w[kReins] + w[kReady])) : w[kHip] > 0.0f ? hip.q : ready.q;
			if (w[kHip] > 0.0f) held = Slerp(held, hip.q, w[kHip] / (w[kReins] + w[kReady] + w[kHip]));
			held = Slerp(held, a.blow.q, w[kStrike] / own2);
			qh = Slerp(q2, Mul(held, Conj(a.hand.q)), std::min(1.0f, own2));
		}
		if (w[kStrike] > 0.0f) {
			const V3 look = Forward(v.yaw, v.pitch), up = Cross({ std::cos(v.yaw), -std::sin(v.yaw), 0.0f }, look), at = Sub(hand, Sub(EyeOffset(v.yaw, v.pitch), EyeOffset(0.0f, 0.0f)));
			const float below = -Dot(at, up) - 0.5625f * v.half * std::max(0.0f, Dot(at, look)), limit = 1.0f - Smooth01((below - 1.0f) / 7.0f);

			const auto wrist = Mul(qh, a.hand.q);
			const V3 blade = Rot(wrist, a.grip), arm = Unit(new2);
			const float roll = Dot(Cross(Rot(wrist, { 0.0f, 0.0f, 1.0f }), arm), blade);
			qh = Norm(Mul(AxisAngle(blade, roll * 0.70f * w[kStrike]), qh));
			const V3 fingers = Rot(Mul(qh, a.hand.q), { 0.0f, 0.0f, 1.0f });
			const float bend = std::acos(std::clamp(Dot(fingers, arm), -1.0f, 1.0f)) / kDeg, free = 32.0f, soft = 14.0f;
			if (bend > free) qh = Slerp(qh, Mul(TurnFromTo(fingers, arm), qh), w[kStrike] * limit * (1.0f - (free + soft * (1.0f - std::exp((free - bend) / soft))) / bend));

			const V3 edge = Unit(Rot(Mul(qh, a.hand.q), a.grip));
			const float depth = Dot(at, look), forward = Dot(edge, look);
			const float safe = std::clamp((v.nearest + 3.0f - depth) / 95.0f, -0.90f, 0.0f);
			if (forward < safe && depth > v.nearest) {
				const V3 crossing = Add(at, Scale(edge, (v.nearest - depth) / forward));
				const float width = v.nearest * v.half;
				const float margin = std::min(width - std::abs(Dot(crossing, Cross(look, up))), 0.5625f * width - std::abs(Dot(crossing, up)));
				const float weight = Smooth01((margin + 8.0f) / 5.0f) * w[kStrike];
				const V3 radial = Off(edge, look);
				const V3 away = Len(radial) > 0.06f ? Unit(radial) : Scale(Cross(look, up), side);
				const V3 clear = Add(Scale(away, std::sqrt(1.0f - safe * safe)), Scale(look, safe));
				qh = Norm(Mul(Slerp({}, TurnFromTo(edge, clear), weight), qh));
			}
		}
		const auto moved = [](const Q4& q, const V3& from, const V3& at) { return Xf{ Norm(q), Sub(at, Rot(Norm(q), from)) }; };
		out.upper = moved(q1, a.upper.t, shoulder);
		out.fore = moved(q2, a.fore.t, elbow);
		out.hand = moved(qh, a.hand.t, hand);
		for (const auto* x : { &out.upper, &out.fore, &out.hand }) {
			if (!std::isfinite(x->q.x + x->q.y + x->q.z + x->q.w + x->t.x + x->t.y + x->t.z)) return false;
		}
		return true;
	}

	inline Xf Twist(const ArmPose& a, const Turned& t, float side, float share)
	{
		const auto roll = [side](const Q4& fore, const Q4& hand) {
			const Q4 r = Mul(Conj(fore), hand);
			return WrapPi(2.0f * std::atan2(r.z, r.w) - side * 1.5f);
		};
		const Q4 fore = Mul(t.fore.q, a.fore.q);
		const float angle = roll(fore, Mul(t.hand.q, a.hand.q)) - roll(a.fore.q, a.hand.q);
		const Q4 q = Norm(Mul(AxisAngle(Rot(fore, { 0.0f, 0.0f, 1.0f }), angle * share), t.fore.q));
		const V3 elbow = Add(Rot(t.fore.q, a.fore.t), t.fore.t);
		return { q, Sub(elbow, Rot(q, a.fore.t)) };
	}
}
