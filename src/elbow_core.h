// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "step_core.h"

namespace VPC::Elbow
{
	using namespace StepCore;

	struct Joints
	{
		int spine[3], neck, clav, upper, fore, wrist, otherClav, otherUpper, otherFore, pad;
		int twist[2]{ -1, -1 };
	};

	struct Key
	{
		float trunk, shoulder, lift, fold, guard;
	};

	inline Key Sample(float t, float wind)
	{
		const auto press = [t, wind](float peak, float end, float early) {
			const float advance = std::lerp(early * wind, 1.0f, Smooth01(t / peak));
			return advance * (1.0f - Smooth01((t - peak) / (end - peak)));
		};
		return {
			press(0.117f, 0.363f, 0.15f),
			press(0.123f, 0.355f, 0.15f),
			press(0.116f, 0.367f, 0.21f),
			press(0.108f, 0.375f, 0.24f),
			press(0.129f, 0.389f, 0.12f)
		};
	}

	inline bool Animate(Bone* pose, const Rig& rig, const Joints& j, bool first, const Key& k)
	{
		Xf upper{}, elbow{}, hand{}, neck{}, pad{};
		if (!Model(pose, rig, j.upper, upper) || !Model(pose, rig, j.fore, elbow) || !Model(pose, rig, j.wrist, hand)) return false;
		const V3 a = Sub(elbow.t, upper.t), b = Sub(hand.t, elbow.t);
		if (Len(a) < 4.0f || Len(b) < 4.0f || Len(a) > 60.0f || Len(b) > 60.0f) return false;
		const bool head = !first && Model(pose, rig, j.neck, neck);
		const bool armor = j.pad > 0 && j.pad < rig.n && rig.parent[j.pad] == rig.parent[j.upper] && Model(pose, rig, j.pad, pad);
		const auto turn = [&](int bone, const Q4& q) {
			Xf old{};
			if (bone > 0 && Model(pose, rig, bone, old)) SetModelTurn(pose, rig, bone, Norm(Mul(q, old.q)));
		};
		const auto roll = [](float deg) { return AxisAngle({ 0, 1, 0 }, deg * kDeg); };
		const auto tip = [](float deg) { return AxisAngle({ 1, 0, 0 }, deg * kDeg); };
		const auto yaw = [](float deg) { return Yaw(deg * kDeg); };
		const float drive = k.trunk;
		if (!first) {
			for (int i = 0; i < 3; ++i) {
				const float portion = (i == 0 ? 0.24f : i == 1 ? 0.35f : 0.41f) * drive;
				turn(j.spine[i], Mul(yaw(-23.0f * portion), Mul(tip(-6.0f * portion), roll(2.2f * portion))));
			}
			if (head) SetModelTurn(pose, rig, j.neck, Norm(Mul(yaw(-3.5f * drive), Mul(tip(-3.0f * k.guard), neck.q))));
		}
		const float lead = k.shoulder;
		turn(j.clav, Mul(yaw((first ? -32.0f : -20.0f) * lead), roll((first ? 8.0f : 5.0f) * k.lift)));
		turn(j.otherClav, yaw((first ? -5.0f : 14.0f) * k.guard));
		turn(j.otherUpper, Mul(yaw((first ? 1.0f : -3.0f) * k.guard), tip((first ? 3.0f : 5.0f) * k.guard)));
		turn(j.otherFore, Mul(yaw((first ? 0.0f : 4.0f) * k.guard), tip((first ? 1.0f : 5.0f) * k.guard)));

		const V3 strike = Unit(first ? V3{ 0.34f, 0.86f, 0.54f } : V3{ -0.38f, 1.0f, 0.32f });
		const V3 toElbow = Unit(Lerp(Unit(a), strike, k.lift));
		const Q4 across = TurnFromTo(b, Unit({ 1.0f, 0.18f, 0.0f }));
		const Q4 foreTurn = Slerp(Q4{}, across, k.fold);
		const V3 along = Unit(Rot(foreTurn, b));
		const Q4 swing = TurnFromTo(a, toElbow);
		const V3 oldAxis = Unit(Rot(swing, Cross(a, b))), newAxis = Unit(Cross(toElbow, along));
		if (Len(oldAxis) < 0.5f || Len(newAxis) < 0.5f) return false;
		const float twist = std::atan2(Dot(toElbow, Cross(oldAxis, newAxis)), Dot(oldAxis, newAxis));
		const Q4 armTurn = Norm(Mul(AxisAngle(toElbow, twist), swing));
		const Q4 straighten = TurnFromTo(Rot(hand.q, { 0, 0, 1 }), b);
		const Q4 neutral = Slerp(Q4{}, straighten, 0.90f * k.fold);

		const Q4 contact = Norm(Mul(across, Mul(Slerp(Q4{}, straighten, 0.90f), hand.q)));
		const V3 axis = Rot(contact, { 0, 0, 1 }), palmIn = Rot(contact, { 0, -1, 0 });
		const V3 down{ 0.0f, -0.788f, -0.616f };
		const float angle = k.fold * std::atan2(Dot(axis, Cross(palmIn, down)), Dot(palmIn, down));
		SetModelTurn(pose, rig, j.upper, Norm(Mul(armTurn, upper.q)));
		SetModelTurn(pose, rig, j.fore, Norm(Mul(foreTurn, elbow.q)));
		const Q4 fist = Norm(Mul(foreTurn, Mul(neutral, hand.q)));
		SetModelTurn(pose, rig, j.wrist, Norm(Mul(fist, AxisAngle({ 0, 0, 1 }, angle))));
		const V3 foreAxis = Unit(pose[j.wrist].t);
		for (int i : j.twist) {
			if (i <= 0 || i >= rig.n || rig.parent[i] != j.fore || rig.parent[j.wrist] != j.fore) continue;
			const float share = std::clamp(Dot(pose[i].t, foreAxis) / Len(b), 0.0f, 1.0f);
			pose[i].q = Norm(Mul(AxisAngle(foreAxis, share * angle), pose[i].q));
		}
		if (armor) SetModelTurn(pose, rig, j.pad, Norm(Mul(armTurn, pad.q)));

		if (first && j.clav > 0 && j.clav < rig.n) {
			Xf parent{}, shown{};
			if (!Model(pose, rig, rig.parent[j.clav], parent) || !Model(pose, rig, j.wrist, shown)) return false;
			const V3 centre{ 0.0f, 0.0f, 0.40f * Len(b) };
			const auto palm = [centre](const Xf& p) { return Add(p.t, Rot(p.q, centre)); };
			const V3 path = Scale({ 0.44f * k.fold, 0.62f * lead, -0.075f * k.lift }, Len(a));
			const auto reach = Sub(Add(palm(hand), path), palm(shown));
			pose[j.clav].t = Add(pose[j.clav].t, Rot(Conj(parent.q), reach));
		}
		return true;
	}
}
