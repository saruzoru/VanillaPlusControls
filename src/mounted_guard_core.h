// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "cast_aim_core.h"
#include "grip_core.h"
#include "mounted_left_swing_core.h"

namespace VPC::MountedGuard
{
	using namespace StepCore;

	enum class Held : std::uint8_t { kNothing, kShield, kWeapon, kTwoHanded, kTorch, kStaff };

	struct Set
	{
		int  arm{ -1 };
		Held held{ Held::kNothing }, other{ Held::kNothing };

		bool operator==(const Set&) const = default;
	};

	inline Set SetOf(int left, int right)
	{
		const auto one = [](int t) { return t >= 1 && t <= 4; };
		const auto two = [](int t) { return t == 5 || t == 6; };
		const auto rest = [&](int t) { return one(t) || two(t) ? Held::kWeapon : t == 8 ? Held::kStaff : Held::kNothing; };
		if (left == 10 || left == 11) return { 0, left == 10 ? Held::kShield : Held::kTorch, rest(right) };
		if (two(right)) return { 1, Held::kTwoHanded, Held::kNothing };
		if (one(right)) return { 1, Held::kWeapon, rest(left) };
		if (one(left)) return { 0, Held::kWeapon, rest(right) };
		return {};
	}

	struct Bones
	{
		CastAim::Bones body;
		int held[2]{ -1, -1 };
		int fore[2][2]{ { -1, -1 }, { -1, -1 } };
		int upper[2][2]{ { -1, -1 }, { -1, -1 } };
	};

	struct Shape
	{
		V3 at, along, face, elbow;
	};

	struct Data
	{
		Shape shield{ { -11.0f, 26.0f, -16.0f }, { -0.220f, -0.152f, 0.964f }, { -0.341f, 0.937f, 0.070f }, { -0.6f, 0.0f, -0.8f } };
		Shape weapon{ { 15.0f, 27.5f, -13.5f }, { -0.845f, 0.181f, 0.503f }, { 0.391f, 0.852f, 0.349f }, { 0.35f, 0.0f, -1.0f } };
		Shape heavy{ { 16.0f, 27.5f, -13.5f }, { -0.799f, 0.160f, 0.579f }, { 0.406f, 0.855f, 0.324f }, { 0.35f, 0.0f, -1.0f } };
		Shape torch{ { -17.0f, 28.0f, -18.0f }, { 0.050f, 0.352f, 0.935f }, { -0.627f, -0.717f, 0.304f }, { -0.6f, 0.0f, -0.8f } };
		Shape reins{ { 9.5f, 29.5f, 7.5f }, { 0.473f, 0.605f, 0.641f }, { -0.348f, 0.796f, -0.494f }, { 0.45f, -0.60f, -0.66f } };
		V3 empty{ 7.8f, 27.5f, 7.5f };
		Q4 emptyTurn{ 0.14f, 0.91f, 0.34f, -0.21f };
		float chestLeft{ 10.0f }, chestRight{ -8.0f };
		float chestShare{ 0.25f }, chestMost{ 12.0f };
		float armShare{ 0.75f }, armOut{ 55.0f }, armAcross{ 28.0f }, acrossHeld{ 12.0f };
		float girdle{ 14.0f };
		float levelMost{ 15.0f };
		float wrist{ 42.0f };
		float sway{ 0.35f };
		V3 recoil{ -1.5f, -2.4f, -3.0f };
		V3 aside{ 16.0f, 18.0f, 12.0f };
		V3 staffAside{ 20.0f, 20.0f, 12.0f };
		float asideHand{ 0.5f };
		V3 shieldOut{ -15.0f, -4.0f, 6.0f };
		float lift{ 9.0f };

		Q4 lean[2]{ { 0.31408f, -0.60840f, -0.60200f, -0.41084f }, { 0.60209f, 0.41072f, -0.31400f, 0.60843f } };
	};

	struct Guard
	{
		Set   set;
		float weight{ 0.0f }, reins{ 0.0f };
		float yaw{ 0.0f };
		float hit{ 0.0f };
		float time{ 0.0f };
		V3    up{ 0.0f, 0.0f, 1.0f };
	};

	struct State
	{
		Guard g;
		float speed[2]{};
		float lookSpeed{ 0.0f };

		bool Active() const { return g.weight > 0.0f || g.reins > 0.0f; }

		void Step(const Set& want, float yaw, const V3& up, bool quick, float dt)
		{
			constexpr float kUp = 0.18f, kDown = 0.25f, kReinsUp = 0.22f, kReinsDown = 0.27f, kChange = 0.12f, kQuick = 0.09f, kTurn = 0.025f, kLook = 30.0f, kLevel = 0.30f;
			dt = std::clamp(dt, 0.0f, 0.1f);
			if (!std::isfinite(yaw)) yaw = g.yaw;
			const bool fresh = !Active();
			if (fresh) {
				if (want.arm < 0 || quick) {
					*this = {};
					return;
				}
				*this = {};
				g.set = want;
				g.yaw = yaw;
			}
			const bool raise = want == g.set && !quick;
			const float down = quick ? kQuick : want.arm >= 0 ? kChange : 0.0f;
			const auto move = [&](float& v, float& rate, float in, float out) {
				rate += ((raise ? 1.0f / in : -1.0f / (down > 0.0f ? down : out)) - rate) * (1.0f - std::exp(-dt / kTurn));
				v += rate * dt;
				if (v <= 0.0f || v >= 1.0f) rate = 0.0f;
				v = std::clamp(v, 0.0f, 1.0f);
			};
			move(g.weight, speed[0], kUp, kDown);
			move(g.reins, speed[1], kReinsUp, kReinsDown);
			g.time += dt;
			for (float left = dt; left > 0.0f; left -= 0.008f) {
				const float h = std::min(left, 0.008f);
				lookSpeed += (kLook * kLook * WrapPi((yaw - g.yaw) * kDeg) / kDeg - 2.0f * kLook * lookSpeed) * h;
				g.yaw = WrapPi((g.yaw + lookSpeed * h) * kDeg) / kDeg;
			}
			const V3 level = Unit(Lerp(g.up, up, fresh ? 1.0f : 1.0f - std::exp(-dt / kLevel)));
			g.up = std::isfinite(Dot(level, level)) && level.z > 0.2f ? level : V3{ 0.0f, 0.0f, 1.0f };
		}
	};

	struct Result
	{
		float shortBy[2]{}, elbow[2]{}, wrist[2]{}, roll[2]{};
		float chest[2]{};
	};

	inline Q4 FromAxes(const V3& x, const V3& y, const V3& z)
	{
		const float t = x.x + y.y + z.z;
		Q4 q{};
		if (t > 0.0f) {
			const float s = std::sqrt(t + 1.0f) * 2.0f;
			q = { (y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, 0.25f * s };
		} else if (x.x > y.y && x.x > z.z) {
			const float s = std::sqrt(1.0f + x.x - y.y - z.z) * 2.0f;
			q = { 0.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s };
		} else if (y.y > z.z) {
			const float s = std::sqrt(1.0f + y.y - x.x - z.z) * 2.0f;
			q = { (y.x + x.y) / s, 0.25f * s, (z.y + y.z) / s, (z.x - x.z) / s };
		} else {
			const float s = std::sqrt(1.0f + z.z - x.x - y.y) * 2.0f;
			q = { (z.x + x.z) / s, (z.y + y.z) / s, 0.25f * s, (x.y - y.x) / s };
		}
		return Norm(q);
	}
	inline V3 Off(const V3& v, const V3& unit) { return Sub(v, Scale(unit, Dot(v, unit))); }
	inline float AngleOf(const Q4& q) { return 2.0f * std::acos(std::min(1.0f, std::abs(q.w))) / kDeg; }
	inline float Roll(const Q4& q) { return WrapPi(2.0f * std::atan2(q.z, q.w)); }

	inline Q4 HeldTurn(const V3& along, const V3& face, bool shield)
	{
		const V3 y = Unit(along), out = Scale(Unit(Off(face, y)), -1.0f);
		return shield ? FromAxes(Cross(y, out), y, out) : FromAxes(out, y, Cross(out, y));
	}

	inline Shape Mirror(Shape s)
	{
		for (V3* v : { &s.at, &s.along, &s.face, &s.elbow }) v->x = -v->x;
		return s;
	}

	inline bool Lay(Bone* pose, const CastAim::Bones& b, int side, const Xf& hand, const V3& elbow, float& shortBy)
	{
		const auto& arm = b.arm[side];
		Xf up{};
		if (!Model(pose, b.rig, arm.upper, up)) return false;
		const float l1 = Len(pose[arm.forearm].t), l2 = Len(pose[arm.hand].t);
		const V3 to = Sub(hand.t, up.t);
		const float full = Len(to);
		if (l1 < 1.0f || l2 < 1.0f || full < 1.0f) return false;
		const float reach = std::clamp(full, std::abs(l1 - l2) + 4.0f, (l1 + l2) * 0.985f);
		shortBy = full - reach;
		const V3 n = Scale(to, 1.0f / full), bend = Unit(Off(elbow, n));
		if (Len(bend) < 0.5f) return false;
		const float along = (reach * reach + l1 * l1 - l2 * l2) / (2.0f * reach);
		const V3 e = Add(Scale(n, along), Scale(bend, std::sqrt(std::max(0.0f, l1 * l1 - along * along))));
		const V3 f = Unit(Sub(Scale(n, reach), e)), z = Unit(e), y = Unit(Off(f, z));
		if (Len(y) < 0.5f) return false;
		SetModelTurn(pose, b.rig, arm.upper, FromAxes(Cross(y, z), y, z));
		pose[arm.forearm].q = AxisAngle({ 1.0f, 0.0f, 0.0f }, -std::acos(std::clamp(Dot(f, z), -1.0f, 1.0f)));
		SetModelTurn(pose, b.rig, arm.hand, hand.q);
		return true;
	}

	inline void Twist(Bone* pose, const Bone* rest, const Bones& b, int side)
	{
		const auto& arm = b.body.arm[side];
		const auto ok = [&](int i) { return i > 0 && i < b.body.rig.n; };
		const float hand = WrapPi(Roll(pose[arm.hand].q) - Roll(rest[arm.hand].q)), up = Roll(Mul(Conj(rest[arm.upper].q), pose[arm.upper].q));
		for (int k = 0; k < 2; ++k) {
			if (const int i = b.fore[side][k]; ok(i)) pose[i].q = Norm(Mul(AxisAngle({ 0.0f, 0.0f, 1.0f }, k == 0 ? hand : 0.5f * hand), rest[i].q));
			if (const int i = b.upper[side][k]; ok(i)) pose[i].q = Norm(Mul(k == 0 ? AxisAngle({ 0.0f, 0.0f, 1.0f }, -up) : AxisAngle({ 1.0f, 0.0f, 0.0f }, 0.5f * up), rest[i].q));
		}
	}

	inline bool Apply(Bone* pose, const Bone* rest, const std::int16_t* partner, const std::uint8_t* finger, const Bones& b, const Guard& g, const Data& d, std::vector<Bone>& work, Result& r)
	{
		const float w = Smooth01(g.weight), wr = Smooth01(g.reins);
		const int blocks = g.set.arm, holds = 1 - blocks;
		if (!b.body.Valid() || !rest || !partner || !finger || blocks < 0 || (w <= 0.0f && wr <= 0.0f)) return false;
		const auto& rig = b.body.rig;
		for (const int i : b.held) {
			if (i <= 0 || i >= rig.n) return false;
		}
		work.assign(static_cast<std::size_t>(rig.n) * 2, {});
		Bone* p = work.data();
		Bone* plain = p + rig.n;
		std::copy_n(pose, rig.n, p);
		for (int i = 0; i < rig.n; ++i) plain[i].q = rig.parent[i] < 0 ? rest[i].q : Mul(plain[rig.parent[i]].q, rest[i].q);

		Xf spine[3]{}, neck{}, head{}, clip{}, elbow{}, shoulder[2]{}, pad[2]{};
		for (int i = 0; i < 3; ++i) {
			if (!Model(p, rig, b.body.spine[i], spine[i])) return false;
		}
		if (!Model(p, rig, b.body.neck, neck) || !Model(p, rig, b.body.head, head) || !Model(p, rig, b.body.arm[holds].hand, clip) || !Model(p, rig, b.body.arm[holds].forearm, elbow)) return false;
		for (int s = 0; s < 2; ++s) {
			if (!Model(p, rig, b.body.arm[s].upper, shoulder[s]) || (b.body.arm[s].pauldron > 0 && !Model(p, rig, b.body.arm[s].pauldron, pad[s]))) return false;
		}

		const float look = std::clamp(g.yaw, -180.0f, 180.0f), front = 1.0f - Smooth01((std::abs(look) - 110.0f) / 60.0f);
		const float now = CastAim::StanceOf(Norm(Mul(spine[2].q, Conj(plain[b.body.spine[2]].q)))).yaw;
		const float along = CastAim::SoftBoth(-look * d.chestShare, 0.6f * d.chestMost, d.chestMost) * front;
		const float want = blocks == 0 ? std::max(d.chestLeft + along, d.chestLeft - 6.0f) : std::min(d.chestRight + along, d.chestRight + 6.0f);
		r.chest[0] = now;
		r.chest[1] = want;

		const V3 back = Unit(Sub(head.t, spine[0].t));
		for (int i = 0; i < 3; ++i) {
			const float k = static_cast<float>(i + 1) / 3.0f;
			SetModelTurn(p, rig, b.body.spine[i], Mul(Mul(AxisAngle(back, (want - now) * k * kDeg), AxisAngle({ 1.0f, 0.0f, 0.0f }, 3.0f * g.hit * k * kDeg)), spine[i].q));
		}
		SetModelTurn(p, rig, b.body.neck, Mul(AxisAngle(back, 0.5f * (want - now) * kDeg), neck.q));
		SetModelTurn(p, rig, b.body.head, head.q);
		if (!Model(p, rig, b.body.head, head)) return false;

		const auto reach = [&](int side, const Xf& hand, const V3& elbow) {
			const auto& arm = b.body.arm[side];
			Xf blade{}, joint{};
			if (Model(p, rig, arm.clavicle, blade) && Model(p, rig, arm.upper, joint)) {
				const Q4 all = TurnFromTo(Sub(joint.t, blade.t), Sub(hand.t, blade.t));
				const float angle = AngleOf(all);
				if (angle > 0.5f) SetModelTurn(p, rig, arm.clavicle, Mul(Slerp({}, all, std::min(1.0f, d.girdle / angle)), blade.q));
			}
			return Lay(p, b.body, side, hand, elbow, r.shortBy[side]);
		};
		const auto lay = [&](int side, const V3& at, const Q4& held, const V3& elbow) {
			const Bone& grip = p[b.held[side]];
			Xf hand{};
			hand.q = Norm(Mul(held, Conj(grip.q)));
			hand.t = Sub(at, Rot(hand.q, grip.t));
			return reach(side, hand, elbow);
		};

		const bool shield = blocks == 0 && g.set.held == Held::kShield, torch = blocks == 0 && g.set.held == Held::kTorch;
		Shape s = shield ? d.shield : torch ? d.torch : g.set.held == Held::kTwoHanded ? d.heavy : d.weapon;
		if (blocks == 0 && !shield && !torch) s = Mirror(s);
		const float bent = shield ? Smooth01((head.t.y - 8.0f) / 16.0f) : 0.0f;
		const float most = (look < 0.0f) == (blocks == 0) ? d.armOut : (blocks == 0 && g.set.other != Held::kNothing ? d.acrossHeld : d.armAcross) * (1.0f - 0.8f * bent);
		const float turn = CastAim::SoftBoth(-look * d.armShare, 0.6f * most, most) * front;
		const float tip = std::acos(std::clamp(g.up.z, -1.0f, 1.0f)) / kDeg;
		const Q4 level = tip > 0.1f ? AxisAngle(Unit(Cross({ 0.0f, 0.0f, 1.0f }, g.up)), CastAim::Soft(tip, 0.6f * d.levelMost, d.levelMost) * kDeg) : Q4{};
		const Q4 round = Mul(level, Yaw(turn * kDeg));
		for (V3* v : { &s.at, &s.along, &s.face }) *v = Rot(round, *v);
		s.at = Add(s.at, Scale(d.shieldOut, bent));
		s.at.z += d.sway * std::sin(1.6f * g.time);
		s.at = Add(s.at, Scale(Rot(round, { blocks == 0 ? d.recoil.x : -d.recoil.x, d.recoil.y, d.recoil.z }), g.hit));
		if (!shield && !torch) {
			p[b.held[blocks]].q = d.lean[blocks];

			const V3 joint = Sub(shoulder[blocks].t, head.t);
			s.at.y += std::max(0.0f, joint.y - Rot(level, joint).y);
		}
		if (!lay(blocks, Add(head.t, s.at), HeldTurn(s.along, s.face, shield), s.elbow)) return false;

		float stays = 1.0f;
		const auto& rein = b.body.arm[holds];
		if (holds == 0 && (g.set.other == Held::kWeapon || g.set.other == Held::kStaff)) {
			const V3& aside = g.set.other == Held::kStaff ? d.staffAside : d.aside;
			const V3 fist = Add(clip.t, Rot(clip.q, p[b.held[0]].t));
			const float room = Smooth01(std::min(1.0f, 2.0f * g.weight)) * kDeg;
			const auto turned = [&](float k) {
				return Norm(Mul(Mul(Mul(Yaw(aside.x * k), AxisAngle({ 1.0f, 0.0f, 0.0f }, aside.y * k)), AxisAngle(Unit(Sub(clip.t, elbow.t)), aside.z * k)), clip.q));
			};
			const Q4 all = turned(room), hand = turned(d.asideHand * room);
			p[b.held[0]].q = Norm(Mul(Mul(Conj(hand), all), p[b.held[0]].q));
			clip.q = hand;
			clip.t = Sub(fist, Rot(clip.q, p[b.held[0]].t));
		} else if (holds == 1 && g.set.other != Held::kStaff) {
			const float bow = head.t.y - 7.5f, onward = bow > 0.0f ? CastAim::Soft(0.7f * bow, 3.0f, 6.5f) : -CastAim::Soft(-0.4f * bow, 2.5f, 5.0f);
			if (g.set.other == Held::kNothing) {
				Xf hand{ d.emptyTurn, d.empty };
				hand.t.y += onward;
				stays = 1.0f - Smooth01((Len(Sub(clip.t, hand.t)) - 1.0f) / 11.0f);
				if (stays < 1.0f && !reach(1, { Slerp(hand.q, clip.q, stays), Lerp(hand.t, clip.t, stays) }, d.reins.elbow)) return false;
			} else {
				stays = 0.0f;
				V3 at = d.reins.at;
				at.y += onward;
				if (Xf joint{}; Model(p, rig, rein.upper, joint)) {
					const V3 to = Sub(at, joint.t);
					const float full = Len(to), arm = Len(p[rein.forearm].t) + Len(p[rein.hand].t);
					at = Add(joint.t, Scale(to, CastAim::Soft(full, 0.88f * arm, 0.98f * arm) / full));
				}
				if (!lay(1, at, HeldTurn(d.reins.along, d.reins.face, false), d.reins.elbow)) return false;
			}
		}
		if (stays >= 1.0f) r.shortBy[holds] = GripCore::Reach(p, rig, rein.upper, rein.forearm, rein.hand, clip.t, clip.q);

		for (int side = 0; side < 2; ++side) {
			const auto& arm = b.body.arm[side];
			if (side == blocks || stays < 1.0f) {
				const Q4 all = p[arm.hand].q, own = Norm({ 0.0f, 0.0f, all.z, all.w }), bend = Mul(all, Conj(own));
				const float angle = AngleOf(bend);
				if (angle > 0.6f * d.wrist) p[arm.hand].q = Norm(Mul(Slerp({}, bend, CastAim::Soft(angle, 0.6f * d.wrist, d.wrist) / angle), own));
			}
			Twist(p, rest, b, side);
			if (Xf joint{}; arm.pauldron > 0 && Model(p, rig, arm.upper, joint)) SetModelTurn(p, rig, arm.pauldron, Mul(Slerp({}, Mul(joint.q, Conj(shoulder[side].q)), 0.5f), pad[side].q));
			r.roll[side] = WrapPi(Roll(p[arm.hand].q) - Roll(rest[arm.hand].q)) / kDeg;
			r.wrist[side] = 2.0f * std::acos(std::min(1.0f, std::hypot(p[arm.hand].q.z, p[arm.hand].q.w))) / kDeg;
			r.elbow[side] = AngleOf(p[arm.forearm].q);
		}

		for (int i = 1; i < rig.n; ++i) {
			const bool left = blocks == 0 && finger[i] == 2, right = holds == 1 && finger[i] == 3 && g.set.other == Held::kNothing && stays < 1.0f;
			if (!left && !right) continue;
			const int m = partner[i], above = rig.parent[i];
			if (m <= 0 || m >= rig.n || m == i || partner[above] != rig.parent[m]) continue;
			const auto across = [&](int k) { return Mul(Conj(MountedLeftSwing::Mirrored(plain[partner[k]].q)), plain[k].q); };
			const Q4 closed = Norm(Mul(Mul(Conj(across(above)), MountedLeftSwing::Mirrored(pose[m].q)), across(i)));
			p[i].q = left ? closed : Slerp(closed, pose[i].q, stays);
		}

		const auto mix = [&](int i, float k) {
			if (i > 0 && i < rig.n && k > 0.0f) pose[i].q = Norm(Slerp(pose[i].q, p[i].q, k));
		};
		for (const int i : b.body.spine) mix(i, w);
		mix(b.body.neck, w);
		mix(b.body.head, w);
		for (int side = 0; side < 2; ++side) {
			const float k = side == blocks ? w : wr;
			const auto& arm = b.body.arm[side];
			for (const int i : { arm.clavicle, arm.pauldron, arm.upper, arm.forearm, arm.hand, b.held[side], b.fore[side][0], b.fore[side][1], b.upper[side][0], b.upper[side][1] }) mix(i, k);
		}
		for (int i = 1; i < rig.n; ++i) {
			if (finger[i] == 2 || finger[i] == 3) mix(i, finger[i] - 2 == blocks ? w : wr);
		}

		const float over = holds == 1 && g.set.other == Held::kWeapon ? 4.0f * wr * (1.0f - wr) * d.lift : 0.0f;
		if (Xf hand{}; (stays > 0.0f || over > 0.0f) && Model(pose, rig, rein.hand, hand)) {
			hand.t = Lerp(hand.t, clip.t, stays);
			hand.t.z += over;
			GripCore::Reach(pose, rig, rein.upper, rein.forearm, rein.hand, hand.t, Slerp(hand.q, clip.q, stays));
		}
		return true;
	}
}
