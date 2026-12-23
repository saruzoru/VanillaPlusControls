// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "step_core.h"

namespace VPC::CastAim
{
	using namespace StepCore;

	struct Arm
	{
		int clavicle{ -1 }, upper{ -1 }, forearm{ -1 }, hand{ -1 }, pauldron{ -1 };
	};
	struct Bones
	{
		Rig rig;
		int spine[3]{ -1, -1, -1 }, neck{ -1 }, head{ -1 };
		Arm arm[2];
		int staff[2]{ -1, -1 };

		bool Valid() const
		{
			const int b[]{ spine[0], spine[1], spine[2], neck, head, arm[0].clavicle, arm[0].upper, arm[0].forearm, arm[0].hand,
				arm[1].clavicle, arm[1].upper, arm[1].forearm, arm[1].hand };
			for (const int i : b) {
				if (i <= 0 || i >= rig.n) return false;
			}
			return rig.parent != nullptr;
		}
	};

	constexpr float kReachUp = 165.0f, kArmUp = 62.0f, kArmDown = 50.0f, kWrist = 12.0f, kStaffWrist = 35.0f;
	constexpr float kBackUp = 28.0f, kBackDown = 10.0f, kShrug = 10.0f, kOwnMost = 28.0f, kHeadRoom = 17.0f, kBehind = 50.0f, kLowest = 58.0f;

	constexpr float kLookUp = 45.0f, kLookDown = 38.0f, kLookTurn = 50.0f, kLookAside = 35.0f, kLookRound = 70.0f, kNeckShare = 0.4f;
	constexpr float kLookSpeed = 420.0f;

	inline float Ramp(float x, float a, float b) { return Smooth01((x - a) / (b - a)); }
	inline float Soft(float x, float knee, float most)
	{
		return x <= knee ? x : knee + (most - knee) * (1.0f - std::exp((knee - x) / std::max(0.01f, most - knee)));
	}
	inline float SoftBoth(float x, float knee, float most) { return x < 0.0f ? -Soft(-x, knee, most) : Soft(x, knee, most); }
	inline float Elevation(const V3& v) { return std::atan2(v.z, std::hypot(v.x, v.y)) / kDeg; }

	inline float SegmentGap(const V3& p, const V3& a, const V3& b)
	{
		const V3 ab = Sub(b, a);
		return Len(Sub(p, Lerp(a, b, std::clamp(Dot(Sub(p, a), ab) / std::max(1e-4f, Dot(ab, ab)), 0.0f, 1.0f))));
	}

	struct Staff
	{
		bool held{ false };
		V3 dir{ 0.0f, 1.0f, 0.0f };
		float high{ 0.0f }, side{ 0.0f }, out{ 0.0f };
	};
	inline bool StaffOf(const Bone* pose, const Bones& b, int s, Staff& f)
	{
		Xf at{};
		f = {};
		if (b.staff[s] <= 0 || b.staff[s] >= b.rig.n || !Model(pose, b.rig, b.staff[s], at)) return false;
		f.held = true;
		f.dir = Unit(Rot(at.q, { 0.0f, 1.0f, 0.0f }));
		f.high = Elevation(f.dir);
		f.side = std::atan2(-f.dir.x, f.dir.y) / kDeg;
		f.out = Ramp(f.dir.y / std::max(0.05f, std::hypot(f.dir.x, f.dir.y)), 0.1f, 0.5f) * (1.0f - Ramp(std::abs(f.high), 35.0f, 65.0f));
		return true;
	}

	inline float BackTurn(float aim, float lean)
	{
		return aim > 0.0f ? Soft(aim, 45.0f, 65.0f) / 60.0f * Soft(8.0f + 0.5f * std::max(0.0f, lean), 20.0f, kBackUp)
		                  : -Soft(-aim * 0.22f, 0.7f * kBackDown, kBackDown);
	}

	struct State
	{
		float ramp[2]{};
		float dual{ 0.0f }, back{ 0.0f };
		float aim[2]{}, speed[2]{};
		float eyes{ 0.0f };
		float look[2]{}, lookSpeed[2]{};
		Q4 headShown{};
		bool headKnown{ false };
		float since{ 0.0f };

		float Weight(int s) const { return Smooth01(ramp[s]); }
		bool Active() const { return ramp[0] > 0.0f || ramp[1] > 0.0f || eyes > 0.0f; }

		void Step(const bool (&want)[2], bool wantDual, bool wantBack, const float (&target)[2], float dt, bool wantEyes = false, float aside = 0.0f, bool quick = false, bool letGo = false)
		{
			const float kOut = letGo ? 0.10f : 0.25f;
			constexpr float kIn = 0.22f, kOmega = 24.0f;
			const auto toward = [](float v, bool on, float up, float down) { return std::clamp(v + (on ? up : -down), 0.0f, 1.0f); };
			const bool fresh = !Active();
			since = dt;
			if (eyes <= 0.0f || dt >= 0.1f) headKnown = false;
			const float lookAt[2]{ want[0] ? target[0] : target[1], aside };
			for (int k = 0; k < 2; ++k) {
				constexpr float kOmegaEyes = 12.0f;
				if (eyes <= 0.0f) {
					look[k] = lookAt[k];
					lookSpeed[k] = 0.0f;
				}
				float left = std::clamp(dt, 0.0f, 0.1f);
				while (left > 0.0f) {
					const float h = std::min(left, 0.008f);
					lookSpeed[k] += (kOmegaEyes * kOmegaEyes * (lookAt[k] - look[k]) - 2.0f * kOmegaEyes * lookSpeed[k]) * h;
					look[k] += lookSpeed[k] * h;
					left -= h;
				}
			}
			eyes = toward(eyes, wantEyes && (want[0] || want[1]), dt / 0.30f, dt / (quick ? 0.10f : 0.35f));
			for (int s = 0; s < 2; ++s) {
				if (ramp[s] <= 0.0f) {
					aim[s] = target[s];
					speed[s] = 0.0f;
				} else {
					float left = std::clamp(dt, 0.0f, 0.1f);
					while (left > 0.0f) {
						const float h = std::min(left, 0.008f);
						speed[s] += (kOmega * kOmega * (target[s] - aim[s]) - 2.0f * kOmega * speed[s]) * h;
						aim[s] += speed[s] * h;
						left -= h;
					}
				}
				ramp[s] = toward(ramp[s], want[s], dt / kIn, dt / kOut);
			}
			if (fresh) {
				dual = wantDual ? 1.0f : 0.0f;
				back = wantBack ? 1.0f : 0.0f;
			} else {
				if (want[0] || want[1]) dual = toward(dual, wantDual, dt / kIn, dt / kOut);
				back = toward(back, wantBack, dt / kIn, dt / kOut);
			}
		}
	};

	inline bool Under(const Rig& rig, int bone, int top)
	{
		while (bone > top) bone = rig.parent[bone];
		return bone == top;
	}

	struct AirResult
	{
		float turn{ 0.0f }, shift{ 0.0f };
		float side[2]{};
	};

	inline bool AirCast(Bone* pose, const Bone* ground, const Bones& b, const float (&w)[2], AirResult& r)
	{
		constexpr float kChestKnee = 38.0f, kChestTurn = 55.0f, kSide = 15.0f;
		if (!b.Valid() || (w[0] <= 0.0f && w[1] <= 0.0f)) return false;
		const auto side = [](const V3& v) { return std::atan2(-v.x, v.y) / kDeg; };
		Xf chestGround{}, spine[3]{}, neck{}, head{}, upper[2]{};
		if (!Model(ground, b.rig, b.spine[2], chestGround) || !Model(pose, b.rig, b.neck, neck) || !Model(pose, b.rig, b.head, head)) return false;
		for (int i = 0; i < 3; ++i) {
			if (!Model(pose, b.rig, b.spine[i], spine[i])) return false;
		}
		float out[2]{}, sum = 0.0f, heading = 0.0f, most = 0.0f;
		for (int s = 0; s < 2; ++s) {
			Xf fore{}, hand{};
			if (!Model(ground, b.rig, b.arm[s].upper, upper[s]) || !Model(ground, b.rig, b.arm[s].forearm, fore) || !Model(ground, b.rig, b.arm[s].hand, hand)) return false;
			const V3 reach = Sub(hand.t, upper[s].t);
			const float len = Len(reach), full = Len(Sub(fore.t, upper[s].t)) + Len(Sub(hand.t, fore.t));
			if (len < 1.0f || full < 1.0f) return false;
			out[s] = Ramp(len / full, 0.72f, 0.92f) * Ramp(reach.y / len, 0.1f, 0.45f);
			float points = side(reach);
			if (Staff f; StaffOf(ground, b, s, f)) {
				out[s] = f.out;
				points = f.side;
			}
			const float share = out[s] * w[s];
			sum += share;
			heading += share * points;
			most = std::max(most, share);
		}
		if (sum > 1e-4f) {
			heading /= sum;
			r.shift = (heading - std::clamp(heading, -kSide, kSide)) * most;
		}
		const Q4 d = Norm(Mul(chestGround.q, Conj(spine[2].q)));
		const float twist = WrapPi(2.0f * std::atan2(d.z, d.w)) / kDeg;
		r.turn = SoftBoth(twist - r.shift, kChestKnee, kChestTurn) * std::max(w[0], w[1]);
		for (int i = 0; i < 3; ++i) SetModelTurn(pose, b.rig, b.spine[i], Mul(Yaw(r.turn * static_cast<float>(i + 1) / 3.0f * kDeg), spine[i].q));
		SetModelTurn(pose, b.rig, b.neck, Mul(Yaw(0.5f * r.turn * kDeg), neck.q));
		SetModelTurn(pose, b.rig, b.head, head.q);

		for (int s = 0; s < 2; ++s) {
			if (w[s] <= 0.0f) continue;
			const int top = b.arm[s].clavicle;
			for (int i = top; i < b.rig.n; ++i) {
				if (!Under(b.rig, i, top)) continue;
				pose[i].q = Slerp(pose[i].q, ground[i].q, w[s]);
				pose[i].t = Lerp(pose[i].t, ground[i].t, w[s]);
			}
			Xf now{};
			if (!Model(pose, b.rig, b.arm[s].upper, now)) return false;
			SetModelTurn(pose, b.rig, b.arm[s].upper, Slerp(now.q, Mul(Yaw(-r.shift * kDeg), upper[s].q), out[s] * w[s]));
			Xf hand{};
			if (Model(pose, b.rig, b.arm[s].upper, now) && Model(pose, b.rig, b.arm[s].hand, hand)) r.side[s] = side(Sub(hand.t, now.t));
		}
		return true;
	}

	struct AheadState
	{
		float cast{ 0.0f }, move{ 0.0f }, free{ 0.0f }, arm[2]{}, gaze{ 0.0f };
		float strength{ 1.0f };

		float Weight() const { return Smooth01(cast) * Smooth01(move) * Smooth01(free) * strength; }

		void Step(bool casts, const bool (&aims)[2], bool moves, bool air, bool mayTurn, bool quick, float dt, bool headFree = true)
		{
			const auto toward = [dt](float v, bool on, float up, float down) { return std::clamp(v + (on ? dt / up : -dt / down), 0.0f, 1.0f); };
			if (cast <= 0.0f) {
				if (!air) move = moves ? 1.0f : 0.0f;
				free = mayTurn ? 1.0f : 0.0f;
				gaze = headFree ? 1.0f : 0.0f;
			}
			cast = toward(cast, casts, 0.25f, 0.35f);
			if (!air) move = toward(move, moves, 0.30f, 0.35f);
			free = toward(free, mayTurn && !quick, 0.30f, quick ? 0.10f : 0.20f);
			gaze = toward(gaze, headFree, 0.30f, 0.30f);
			for (int s = 0; s < 2; ++s) arm[s] = toward(arm[s], aims[s], 0.22f, 0.30f);
		}
	};

	struct AheadResult
	{
		float chest[2]{}, head[2]{}, lean[2]{};
		float side[2][2]{};
		float out[2]{};
	};

	struct Stance
	{
		float yaw{ 0.0f }, forward{ 0.0f }, right{ 0.0f };
	};
	inline Stance StanceOf(const Q4& h)
	{
		const float yaw = WrapPi(2.0f * std::atan2(h.z, h.w));
		Q4 lean = Mul(h, Conj(Yaw(yaw)));
		if (lean.w < 0.0f) lean = Neg(lean);
		const float sine = std::hypot(lean.x, lean.y), angle = 2.0f * std::atan2(sine, lean.w) / kDeg;
		if (sine < 1e-6f) return { yaw / kDeg };
		return { yaw / kDeg, -lean.x / sine * angle, lean.y / sine * angle };
	}
	inline Q4 TurnOf(const Stance& s)
	{
		const float angle = std::hypot(s.forward, s.right);
		const Q4 lean = angle > 1e-4f ? AxisAngle({ -s.forward / angle, s.right / angle, 0.0f }, angle * kDeg) : Q4{};
		return Mul(lean, Yaw(s.yaw * kDeg));
	}

	inline bool CastAhead(Bone* pose, const Bone* rest, const Bones& b, const AheadState& st, AheadResult& r)
	{
		constexpr float kChestKnee = 10.0f, kChestMost = 25.0f, kLeanKnee = 5.0f, kLeanMost = 12.0f, kEyesKnee = 4.0f, kEyesMost = 8.0f;
		constexpr float kArmKnee = 1.0f, kArmMost = 3.0f, kApartKnee = 14.0f, kApartMost = 22.0f, kFreeArmLow = -34.0f;
		const float w = st.Weight();
		if (!b.Valid() || !rest || w <= 0.0f) return false;
		const auto side = [](const V3& v) { return std::atan2(-v.x, v.y) / kDeg; };
		Xf spine[3]{}, neck{}, head{}, chestRest{}, headRest{};
		if (!Model(rest, b.rig, b.spine[2], chestRest) || !Model(rest, b.rig, b.head, headRest) || !Model(pose, b.rig, b.neck, neck) || !Model(pose, b.rig, b.head, head)) return false;
		for (int i = 0; i < 3; ++i) {
			if (!Model(pose, b.rig, b.spine[i], spine[i])) return false;
		}
		struct Limb
		{
			Xf upper, hand, pauldron;
			float heading{ 0.0f };
		} a[2];
		Staff staff[2];
		for (int s = 0; s < 2; ++s) {
			if (!Model(pose, b.rig, b.arm[s].upper, a[s].upper) || !Model(pose, b.rig, b.arm[s].hand, a[s].hand)) return false;
			if (b.arm[s].pauldron > 0 && !Model(pose, b.rig, b.arm[s].pauldron, a[s].pauldron)) return false;
			a[s].heading = r.side[s][0] = side(Sub(a[s].hand.t, a[s].upper.t));
			if (StaffOf(pose, b, s, staff[s])) a[s].heading = r.side[s][0] = staff[s].side;
		}

		const Q4 chestTurn = Norm(Mul(spine[2].q, Conj(chestRest.q))), headTurn = Norm(Mul(head.q, Conj(headRest.q)));
		const Stance chest = StanceOf(chestTurn), eyes = StanceOf(headTurn);
		Stance chestTo = chest, eyesTo = eyes;
		chestTo.yaw += (SoftBoth(chest.yaw, kChestKnee, kChestMost) - chest.yaw) * w;
		chestTo.right += (SoftBoth(chest.right, kLeanKnee, kLeanMost) - chest.right) * w;
		const float look = w * Smooth01(st.gaze) * Smooth01(std::max(st.arm[0], st.arm[1]));
		eyesTo.yaw += (SoftBoth(eyes.yaw, kEyesKnee, kEyesMost) - eyes.yaw) * look;
		eyesTo.right += (SoftBoth(eyes.right, kEyesKnee, kEyesMost) - eyes.right) * look;
		const Q4 turn = Norm(Mul(TurnOf(chestTo), Conj(chestTurn))), gaze = Norm(Mul(TurnOf(eyesTo), Conj(headTurn)));
		for (int i = 0; i < 3; ++i) SetModelTurn(pose, b.rig, b.spine[i], Mul(Slerp({}, turn, static_cast<float>(i + 1) / 3.0f), spine[i].q));
		SetModelTurn(pose, b.rig, b.neck, Mul(Slerp(turn, gaze, 0.5f), neck.q));
		SetModelTurn(pose, b.rig, b.head, Mul(gaze, head.q));
		r.chest[0] = chest.yaw;
		r.chest[1] = chestTo.yaw;
		r.lean[0] = chest.right;
		r.lean[1] = chestTo.right;
		r.head[0] = eyes.yaw;
		r.head[1] = eyesTo.yaw;

		Limb now[2];
		float lead[2]{}, held[2]{};
		for (int s = 0; s < 2; ++s) {
			Xf fore{};
			if (!Model(pose, b.rig, b.arm[s].upper, now[s].upper) || !Model(pose, b.rig, b.arm[s].forearm, fore) || !Model(pose, b.rig, b.arm[s].hand, now[s].hand)) return false;
			if (b.arm[s].pauldron > 0 && !Model(pose, b.rig, b.arm[s].pauldron, now[s].pauldron)) return false;
			const V3 reach = Sub(now[s].hand.t, now[s].upper.t);
			const float len = Len(reach), full = Len(Sub(fore.t, now[s].upper.t)) + Len(Sub(now[s].hand.t, fore.t));
			if (len < 1.0f || full < 1.0f) return false;
			r.out[s] = Ramp(len / full, 0.72f, 0.92f) * Ramp(reach.y / len, 0.1f, 0.45f);
			if (staff[s].held) r.out[s] = staff[s].out;
			lead[s] = r.out[s] * Smooth01(st.arm[s]);

			const V3 before = Sub(a[s].hand.t, a[s].upper.t);
			held[s] = 0.75f * (1.0f - Smooth01(st.arm[s])) * Ramp(len / full, 0.72f, 0.92f) * Ramp(before.y / std::max(1.0f, Len(before)), 0.0f, 0.4f) * w;
		}
		const float both = staff[0].held || staff[1].held ? 0.0f : std::min(lead[0], lead[1]);
		const float middle = 0.5f * (a[0].heading + a[1].heading), apart = 0.5f * (a[0].heading - a[1].heading);
		for (int s = 0; s < 2; ++s) {
			const int upper = b.arm[s].upper, pauldron = b.arm[s].pauldron;
			const float alone = SoftBoth(a[s].heading, kArmKnee, kArmMost);
			const float pair = SoftBoth(middle, kArmKnee, kArmMost) + (s == 0 ? 1.0f : -1.0f) * SoftBoth(apart, kApartKnee, kApartMost);
			const Q4 aim = Yaw((std::lerp(alone, pair, both) - a[s].heading) * kDeg);

			const V3 reach = Sub(now[s].hand.t, now[s].upper.t);
			const float high = Elevation(reach), loose = (1.0f - Smooth01(st.arm[s])) * Ramp(-reach.y / Len(reach), -0.3f, 0.2f) * Ramp(std::abs(chestTo.yaw - chest.yaw), 8.0f, 40.0f);
			const V3 across = Unit(Cross(reach, { 0.0f, 0.0f, 1.0f }));
			const Q4 down = AxisAngle(across, -std::max(0.0f, high - kFreeArmLow) * loose * (1.0f - held[s]) * kDeg);
			const float share = lead[s] * w;
			SetModelTurn(pose, b.rig, upper, Slerp(Slerp(Mul(down, now[s].upper.q), a[s].upper.q, held[s]), Mul(aim, a[s].upper.q), share));
			if (pauldron > 0) SetModelTurn(pose, b.rig, pauldron, Slerp(Slerp(Slerp(now[s].pauldron.q, Mul(down, now[s].pauldron.q), 0.5f), a[s].pauldron.q, 0.5f * held[s]), Mul(aim, a[s].pauldron.q), 0.5f * share));
			Xf shoulder{}, hand{};
			if (Model(pose, b.rig, upper, shoulder) && Model(pose, b.rig, b.arm[s].hand, hand)) r.side[s][1] = side(Sub(hand.t, shoulder.t));
			if (Staff f; StaffOf(pose, b, s, f)) r.side[s][1] = f.side;
		}
		return true;
	}

	struct Input
	{
		float strength{ 1.0f };
		float inPose{ 0.0f };
		const Bone* rest{ nullptr };
	};
	struct Result
	{
		float before[2]{}, after[2]{};
		float out[2]{};
		float turn[2]{}, aside[2]{};
		float points[2][2]{};
		float back{ 0.0f }, lean{ 0.0f };
		float eyes[2]{}, eyesAside[2]{}, bend[2]{};
	};

	inline bool LookAlong(Bone* pose, const Bones& b, State& st, const Input& in, Result& r)
	{
		if (!in.rest) return false;
		Xf chest{}, neck{}, head{}, chestRest{}, headRest{};
		if (!Model(pose, b.rig, b.spine[2], chest) || !Model(pose, b.rig, b.neck, neck) || !Model(pose, b.rig, b.head, head) ||
			!Model(in.rest, b.rig, b.spine[2], chestRest) || !Model(in.rest, b.rig, b.head, headRest)) return false;
		const Q4 chestTurn = Mul(chest.q, Conj(chestRest.q)), headTurn = Mul(head.q, Conj(headRest.q));
		const V3 ahead = Rot(headTurn, { 0.0f, 1.0f, 0.0f }), up = Rot(chestTurn, { 0.0f, 0.0f, 1.0f });
		const float heading = std::atan2(-ahead.x, ahead.y), high = Elevation(ahead);

		const float lean = std::atan2(Dot(up, Rot(Yaw(heading), { 0.0f, 1.0f, 0.0f })), std::max(0.1f, up.z)) / kDeg;
		const float round = WrapPi(heading - 2.0f * std::atan2(chestTurn.z, chestTurn.w)) / kDeg;
		const float bend = high + lean;
		r.eyes[0] = r.eyes[1] = high;
		r.eyesAside[0] = r.eyesAside[1] = heading / kDeg;
		r.bend[0] = r.bend[1] = bend;
		const float w = Smooth01(st.eyes) * Smooth01(st.back) * in.strength;
		if (w <= 0.0f) return false;
		const auto within = [](float turn, float room) {
			room = std::max(room, 0.5f);
			return SoftBoth(turn, 0.6f * room, room);
		};
		const float range = 1.0f - 0.35f * Ramp(std::abs(round), 30.0f, 80.0f);
		const float want = st.look[0] - high;
		const float pitch = within(want, std::min(kLookTurn, want > 0.0f ? kLookUp - bend : kLookDown + bend) * range) * w;
		const float aside = SoftBoth(st.look[1], 0.6f * kLookAside, kLookAside);
		const float turn = within(aside, std::min(kLookAside, aside > 0.0f ? kLookRound - round : kLookRound + round)) * w;
		Q4 full = Mul(Yaw(turn * kDeg), AxisAngle(Rot(Yaw(heading), { 1.0f, 0.0f, 0.0f }), pitch * kDeg));

		const Q4 to = Norm(Mul(full, head.q));
		if (st.headKnown) {
			const float step = 2.0f * std::acos(std::min(1.0f, std::abs(QDot(st.headShown, to)))) / kDeg, most = kLookSpeed * st.since;
			if (step > most) full = Slerp(full, Norm(Mul(Slerp(st.headShown, to, most / step), Conj(head.q))), w);
		}
		st.headShown = Norm(Mul(full, head.q));
		st.headKnown = true;
		SetModelTurn(pose, b.rig, b.neck, Mul(Slerp({}, full, kNeckShare), neck.q));
		SetModelTurn(pose, b.rig, b.head, Mul(full, head.q));
		const V3 now = Rot(Mul(full, headTurn), { 0.0f, 1.0f, 0.0f });
		r.eyes[1] = Elevation(now);
		r.eyesAside[1] = std::atan2(-now.x, now.y) / kDeg;
		r.bend[1] = bend + r.eyes[1] - high;
		return true;
	}

	inline bool Apply(Bone* pose, const Bones& b, State& st, const Input& in, Result& r)
	{
		if (!b.Valid()) return false;
		const float w[2]{ st.Weight(0), st.Weight(1) };
		if (w[0] <= 0.0f && w[1] <= 0.0f) return LookAlong(pose, b, st, in, r);
		const V3 kX{ 1.0f, 0.0f, 0.0f };
		const auto turnX = [&](float deg) { return AxisAngle(kX, deg * kDeg); };

		Xf hip{}, neck{}, spine[3]{};
		if (!Model(pose, b.rig, b.neck, neck) || !Model(pose, b.rig, b.spine[0], hip)) return false;
		for (int i = 0; i < 3; ++i) {
			if (!Model(pose, b.rig, b.spine[i], spine[i])) return false;
		}
		const V3 trunk = Sub(neck.t, hip.t);
		r.lean = std::atan2(trunk.y, trunk.z) / kDeg;

		struct Seen
		{
			Xf clavicle, upper, forearm, hand, pauldron;
			float own{ 0.0f }, lift{ 0.0f }, drawn{ 0.0f }, side{ 0.0f };
			float behind{ 0.0f };
			Staff staff;
		} a[2];
		for (int s = 0; s < 2; ++s) {
			const auto& k = b.arm[s];
			auto& o = a[s];
			if (!Model(pose, b.rig, k.clavicle, o.clavicle) || !Model(pose, b.rig, k.upper, o.upper) ||
				!Model(pose, b.rig, k.forearm, o.forearm) || !Model(pose, b.rig, k.hand, o.hand)) return false;
			if (k.pauldron > 0 && !Model(pose, b.rig, k.pauldron, o.pauldron)) return false;
			const V3 reach = Sub(o.hand.t, o.upper.t), up = Sub(o.forearm.t, o.upper.t), fore = Sub(o.hand.t, o.forearm.t);
			const float len = Len(reach), full = Len(up) + Len(fore);
			if (len < 1.0f || full < 1.0f) return false;
			o.own = r.before[s] = Elevation(reach);
			o.lift = Elevation(up);
			r.out[s] = Ramp(len / full, 0.72f, 0.92f) * Ramp(reach.y / len, 0.35f, 0.75f);
			o.behind = Ramp(-up.z / std::max(1.0f, Len(up)), -0.3f, 0.1f) * std::atan2(-up.y, std::max(1.0f, -up.z)) / kDeg;
			o.side = std::clamp(std::atan2(-reach.x, std::max(1.0f, reach.y)) / kDeg, -50.0f, 50.0f) * r.out[s];

			o.drawn = 1.0f - Ramp(std::max(reach.y / len, fore.y / std::max(1.0f, Len(fore))), -0.3f, 0.5f);
			if (StaffOf(pose, b, s, o.staff)) {
				o.own = r.before[s] = o.staff.high;
				o.side = std::clamp(o.staff.side, -60.0f, 60.0f) * o.staff.out;
				r.out[s] = o.staff.out;
			}
		}

		const float pairOwn = 0.5f * (a[0].own + a[1].own), pairOut = std::min(r.out[0], r.out[1]);
		const float pairDrawn = std::max(a[0].drawn, a[1].drawn), pairLift = std::max(a[0].lift, a[1].lift);
		const float pairSide = 0.5f * (a[0].side + a[1].side), pairBehind = std::max(a[0].behind, a[1].behind);
		for (int s = 0; s < 2; ++s) {
			a[s].own += (pairOwn - a[s].own) * st.dual;
			r.out[s] += (pairOut - r.out[s]) * st.dual;
			a[s].drawn += (pairDrawn - a[s].drawn) * st.dual;
			a[s].lift += (pairLift - a[s].lift) * st.dual;
			a[s].side += (pairSide - a[s].side) * st.dual;
			a[s].behind += (pairBehind - a[s].behind) * st.dual;
		}

		const float share = std::max(w[0], w[1]);
		const float aim = (st.aim[0] * w[0] + st.aim[1] * w[1]) / (w[0] + w[1]);
		const float want = in.strength * BackTurn(aim, r.lean + in.inPose);
		r.back = want > 0.0f ? std::max(0.0f, want - in.inPose) : std::min(0.0f, want - in.inPose);
		r.back *= share * Smooth01(st.back);
		for (int i = 0; i < 3; ++i) SetModelTurn(pose, b.rig, b.spine[i], Mul(turnX(r.back * static_cast<float>(i + 1) / 3.0f), spine[i].q));

		LookAlong(pose, b, st, in, r);
		Q4 headTurn{};
		if (Xf headNow{}, headRest{}; in.rest && Model(pose, b.rig, b.head, headNow) && Model(in.rest, b.rig, b.head, headRest)) headTurn = Mul(headNow.q, Conj(headRest.q));

		const float leanNow = r.lean - r.back;
		for (int s = 0; s < 2; ++s) {
			if (w[s] <= 0.0f) continue;
			const auto& k = b.arm[s];
			const auto& o = a[s];
			const float out = r.out[s];
			const float own = in.inPose + std::clamp(o.own - in.inPose, -kOwnMost, kOwnMost);

			float turn = in.strength * (st.aim[s] - (1.0f - out) * in.inPose - out * own);
			const float open = turn;
			const float room = kReachUp - 90.0f - leanNow - o.lift;

			const float roomBack = std::clamp(std::min(kBehind + leanNow - o.behind, kLowest + o.own), 8.0f, kArmDown);
			const float most = turn > 0.0f ? kArmUp + (std::clamp(room, 12.0f, kArmUp + 20.0f) - kArmUp) * out
			                               : std::max(8.0f, roomBack + (kArmDown + own - roomBack) * out);
			turn = SoftBoth(turn, 0.7f * most, most) * (1.0f - 0.5f * o.drawn);
			r.turn[s] = turn;

			const float shrug = kShrug * Ramp(out * own + turn, 20.0f, 60.0f) * w[s];
			const Q4 girdle = AxisAngle({ 0.0f, 1.0f, 0.0f }, (s == 0 ? 1.0f : -1.0f) * shrug * kDeg);
			Xf now{};
			if (!Model(pose, b.rig, k.clavicle, now)) return false;
			SetModelTurn(pose, b.rig, k.clavicle, Mul(girdle, now.q));

			const V3 across = Rot(Yaw(o.side * kDeg), kX);

			const Q4 lift = AxisAngle(across, turn * kDeg), to = o.staff.held ? Mul(Yaw(-o.side * in.strength * kDeg), lift) : lift;
			const Q4 back = turnX(r.back), full = Slerp(back, to, w[s]);
			SetModelTurn(pose, b.rig, k.upper, Mul(full, o.upper.q));

			Xf fore{}, hand{}, head{};
			if (!Model(pose, b.rig, k.forearm, fore) || !Model(pose, b.rig, k.hand, hand) || !Model(pose, b.rig, b.head, head)) return false;
			const V3 face = Add(head.t, Rot(headTurn, { 0.0f, 3.0f, 6.0f })), tip = Add(hand.t, Scale(Unit(Sub(hand.t, fore.t)), 8.0f));
			const float close = (kHeadRoom - SegmentGap(face, fore.t, tip)) / 3.0f;
			r.aside[s] = 3.0f * std::log1p(std::exp(std::clamp(close, -20.0f, 5.0f))) / std::max(20.0f, Len(Sub(hand.t, o.upper.t))) / kDeg *
				Ramp(turn, 5.0f, 30.0f) * w[s] * (1.0f - st.dual);
			const Q4 aside = Yaw((s == 0 ? 1.0f : -1.0f) * r.aside[s] * kDeg);
			SetModelTurn(pose, b.rig, k.upper, Mul(aside, Mul(full, o.upper.q)));
			if (k.pauldron > 0) SetModelTurn(pose, b.rig, k.pauldron, Mul(Slerp(back, full, 0.5f), o.pauldron.q));
			const float wrist = SoftBoth((open - turn) * out, 0.6f * kWrist, kWrist) * w[s];
			if (!o.staff.held) {
				SetModelTurn(pose, b.rig, k.hand, Mul(aside, Mul(Mul(AxisAngle(across, wrist * kDeg), full), o.hand.q)));
				continue;
			}

			SetModelTurn(pose, b.rig, k.hand, Mul(aside, Mul(full, o.hand.q)));
			Staff f;
			if (!StaffOf(pose, b, s, f) || !Model(pose, b.rig, k.hand, hand)) return false;
			const Q4 rest = TurnFromTo(f.dir, { 0.0f, std::cos(st.aim[s] * kDeg), std::sin(st.aim[s] * kDeg) });
			const float left = 2.0f * std::acos(std::min(1.0f, std::abs(rest.w))) / kDeg;
			const float some = left > 0.1f ? Soft(left, 0.7f * kStaffWrist, kStaffWrist) / left : 1.0f;
			SetModelTurn(pose, b.rig, k.hand, Mul(Slerp({}, rest, some * out * w[s] * in.strength), hand.q));
		}
		for (int s = 0; s < 2; ++s) {
			Xf u{}, h{};
			if (Model(pose, b.rig, b.arm[s].upper, u) && Model(pose, b.rig, b.arm[s].hand, h)) r.after[s] = Elevation(Sub(h.t, u.t));
			if (Staff f; StaffOf(pose, b, s, f)) {
				r.after[s] = r.points[s][0] = f.high;
				r.points[s][1] = f.side;
			}
		}
		return true;
	}
}
