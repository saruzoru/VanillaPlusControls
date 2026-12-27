// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "step_core.h"

namespace VPC::GripCore
{
	using namespace StepCore;

	enum class Kind : std::uint8_t
	{
		kSword,
		kShaft,
		kStaff,
		kStaffLeft, kStaffRight, kStaffPair
	};

	struct Arms
	{
		int hand[2]{ -1, -1 }, fore[2]{ -1, -1 }, upper[2]{ -1, -1 };
		int weapon{ -1 }, shield{ -1 };

		bool Valid(int n) const
		{
			for (const int i : { hand[0], hand[1], fore[0], fore[1], upper[0], upper[1], weapon, shield }) {
				if (i <= 0 || i >= n) return false;
			}
			return true;
		}
	};

	struct Want
	{
		Kind  kind{ Kind::kSword };
		float hands{ 1.0f };
		float staffAt{ 0.0f };
		float toWeapon{ 0.0f };
		float secondAt{ 0.0f };
	};

	struct Got
	{
		float apart{ 0.0f }, wanted{ 0.0f }, shortBy{ 0.0f }, off{ 0.0f }, weight{ 0.0f };
	};

	constexpr float kFists = 7.5f;
	constexpr float kRightShare = 0.35f;
	constexpr float kArmFull = 0.93f;

	inline float Reach(Bone* pose, const Rig& rig, int a, int b, int c, const V3& goal, const Q4& endQ)
	{
		Xf xa{}, xb{}, xc{};
		if (!Model(pose, rig, a, xa) || !Model(pose, rig, b, xb) || !Model(pose, rig, c, xc)) return 0.0f;
		const float l1 = Len(Sub(xb.t, xa.t)), l2 = Len(Sub(xc.t, xb.t)), full = Len(Sub(goal, xa.t));
		if (l1 < 1.0f || l2 < 1.0f || full < 0.5f) return 0.0f;
		const V3 dir = Scale(Sub(goal, xa.t), 1.0f / full), was = Sub(xc.t, xa.t);
		V3 pole = Sub(Sub(xb.t, xa.t), Scale(was, Dot(Sub(xb.t, xa.t), was) / std::max(1.0f, Dot(was, was))));
		pole = Rot(TurnFromTo(was, dir), pole);
		pole = Sub(pole, Scale(dir, Dot(pole, dir)));
		if (Len(pole) < 0.05f) pole = Sub({ 0.0f, 0.0f, -1.0f }, Scale(dir, -dir.z));
		pole = Unit(pole);
		const float reach = std::clamp(full, std::abs(l1 - l2) + 1.0f, (l1 + l2) * 0.995f);
		const float along = (l1 * l1 - l2 * l2 + reach * reach) / (2.0f * reach), out = std::sqrt(std::max(0.0f, l1 * l1 - along * along));
		const V3 mid = Add(xa.t, Add(Scale(dir, along), Scale(pole, out))), end = Add(xa.t, Scale(dir, reach));
		SetModelTurn(pose, rig, a, Norm(Mul(TurnFromTo(Sub(xb.t, xa.t), Sub(mid, xa.t)), xa.q)));
		if (!Model(pose, rig, b, xb) || !Model(pose, rig, c, xc)) return 0.0f;
		SetModelTurn(pose, rig, b, Norm(Mul(TurnFromTo(Sub(xc.t, xb.t), Sub(end, xb.t)), xb.q)));
		SetModelTurn(pose, rig, c, endQ);
		return full - reach;
	}

	inline void SetModelPlace(Bone* pose, const Rig& rig, int bone, const Xf& want)
	{
		Xf p{};
		if (!Model(pose, rig, rig.parent[bone], p)) return;
		pose[bone].q = Norm(Mul(Conj(p.q), want.q));
		pose[bone].t = Rot(Conj(p.q), Sub(want.t, p.t));
	}

	struct Change
	{
		float main{}, support{}, fingers{}, lift{}, reach{};
	};

	inline Change ChangeAt(float progress, bool two)
	{
		const float u = two ? progress : 1.0f - progress;
		const float lead = Smooth01(u / 0.82f);
		const float follow = Smooth01((u - 0.09f) / 0.83f);
		const float close = Smooth01((u - 0.58f) / 0.41f);
		return { two ? lead : 1.0f - lead, two ? follow : 1.0f - follow, two ? close : 1.0f - close,
			4.0f * lead * (1.0f - lead), 4.0f * follow * (1.0f - follow) };
	}

	inline void Arc(Bone* pose, const Rig& rig, const Arms& arms, const Change& phase, bool first, bool left = false)
	{
		if (!rig.parent || !arms.Valid(rig.n)) return;
		for (int i = 0; i < 2; ++i) {
			const bool holds = (i == 1) != left;
			const float u = (holds ? phase.lift : phase.reach) * (first ? 0.55f : 1.0f), side = left ? -1.0f : 1.0f;
			Xf hand{};
			if (u < 0.001f || !Model(pose, rig, arms.hand[i], hand)) continue;
			const V3 via = holds ? V3{ -2.4f * side, -1.0f, 3.8f } : V3{ -3.2f * side, 3.5f, 1.2f };
			const Q4 q = Mul(AxisAngle({ 0.0f, 1.0f, 0.0f }, (holds ? -7.0f : 12.0f) * side * kDeg * u), hand.q);
			Reach(pose, rig, arms.upper[i], arms.fore[i], arms.hand[i], Add(hand.t, Scale(via, u)), Norm(q));
		}
	}

	inline float InFist(float progress, bool first) { return Smooth01(first ? progress / 0.92f : (progress - 0.32f) / 0.60f); }

	inline bool WrongGrip(bool two, float apart, float off)
	{
		if (two) return off >= 16.0f || apart < -4.0f;
		return off < 5.0f && ((apart >= 4.0f && apart <= 11.0f) || (apart >= 22.0f && apart <= 31.0f));
	}

	inline bool Measure(const Bone* pose, const Rig& rig, const Arms& arms, Got& got, Xf& weapon, Xf& left, Xf (&hand)[2])
	{
		if (!rig.parent || !arms.Valid(rig.n)) return false;
		if (!Model(pose, rig, arms.weapon, weapon) || !Model(pose, rig, arms.shield, left) || !Model(pose, rig, arms.hand[0], hand[0]) || !Model(pose, rig, arms.hand[1], hand[1])) return false;

		const V3 l = Rot(Conj(weapon.q), Sub(left.t, weapon.t)), r = Rot(Conj(weapon.q), Sub(hand[1].t, weapon.t));
		got.apart = r.y - l.y;
		got.off = std::sqrt(l.x * l.x + l.z * l.z);
		return true;
	}

	inline bool Apply(Bone* pose, const Rig& rig, const Arms& arms, const Want& want, Got& got)
	{
		Xf weapon{}, left{}, hand[2]{};
		if (!Measure(pose, rig, arms, got, weapon, left, hand)) return false;
		const V3 axis = Rot(weapon.q, { 0.0f, 1.0f, 0.0f });
		if (want.kind == Kind::kStaffLeft || want.kind == Kind::kStaffRight || want.kind == Kind::kStaffPair) {
			const auto place = [&](Xf held, int bone, float grip) {
				const auto d = Rot(held.q, { 0.0f, 1.0f, 0.0f });
				const float at = std::clamp(grip - 17.0f, -62.0f, 0.0f);
				held.t = Sub(held.t, Scale(d, at * want.hands));
				SetModelPlace(pose, rig, bone, held);
			};
			if (want.kind != Kind::kStaffLeft) place(weapon, arms.weapon, want.staffAt);
			if (want.kind != Kind::kStaffRight) place(left, arms.shield, want.kind == Kind::kStaffPair ? want.secondAt : want.staffAt);
			got.weight = want.hands;
			return true;
		}
		if (want.kind == Kind::kShaft && want.hands > 0.0f) {
			const float on = 1.0f - Smooth01((got.off - 7.0f) / 9.0f), close = std::max(0.0f, got.apart - kFists) * want.hands * on;
			got.weight = want.hands * on;
			got.wanted = got.apart - close;
			float a = close * kRightShare;
			Xf up{}, fore{};
			if (close > 0.01f && Model(pose, rig, arms.upper[0], up) && Model(pose, rig, arms.fore[0], fore)) {
				const float full = Len(Sub(fore.t, up.t)) + Len(Sub(hand[0].t, fore.t));
				const float most = std::max(full * kArmFull, Len(Sub(hand[0].t, up.t)));
				const auto tooFar = [&](float share) { return Len(Sub(Add(hand[0].t, Scale(axis, close * (1.0f - share))), up.t)) > most; };
				if (tooFar(kRightShare)) {
					float lo = kRightShare, hi = 1.0f;
					for (int i = 0; i < 10; ++i) (tooFar((lo + hi) * 0.5f) ? lo : hi) = (lo + hi) * 0.5f;
					a = close * hi;
				}
			}

			Xf held = weapon;
			held.t = Add(weapon.t, Scale(axis, Dot(axis, Sub(hand[1].t, weapon.t)) * want.hands - a));
			got.shortBy = std::max(got.shortBy, Reach(pose, rig, arms.upper[1], arms.fore[1], arms.hand[1], Sub(hand[1].t, Scale(axis, a)), hand[1].q));
			if (close > 0.01f) got.shortBy = std::max(got.shortBy, Reach(pose, rig, arms.upper[0], arms.fore[0], arms.hand[0], Add(hand[0].t, Scale(axis, close - a)), hand[0].q));
			SetModelPlace(pose, rig, arms.weapon, held);
		} else if (want.kind == Kind::kStaff && want.hands > 0.0f) {
			Xf held = weapon;
			held.t = Sub(weapon.t, Scale(axis, want.staffAt * want.hands));
			SetModelPlace(pose, rig, arms.weapon, held);
			got.wanted = got.apart;
			got.weight = want.hands;
		}
		if (want.toWeapon > 0.0f) {
			Xf to{}, from{};
			if (!Model(pose, rig, arms.weapon, to) || !Model(pose, rig, arms.shield, from)) return false;
			SetModelPlace(pose, rig, arms.shield, { Slerp(from.q, to.q, want.toWeapon), Lerp(from.t, to.t, want.toWeapon) });
		}
		return true;
	}

	inline float StaffPoint(float bottom, float top)
	{
		const float all = top - bottom;
		if (!std::isfinite(all) || all < 60.0f || all > 260.0f) return 0.0f;
		return bottom + std::min(all * 0.42f, 46.0f);
	}
}
