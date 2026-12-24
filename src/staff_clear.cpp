// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "staff_clear.h"

#include "config.h"
#include "grip.h"

namespace VPC::StaffClear
{
	namespace
	{
		using namespace StepCore;

		constexpr const char* kClip[2]{ "Animations\\StaffMagic_WalkArm.hkx", "Animations\\StaffMagicRight_WalkArm.hkx" };
		constexpr float kSample[2]{ 0.30f, 1.083f };
		constexpr float kIn = 0.12f, kOut = 0.30f;
		constexpr float kRear = -88.0f, kFront = 53.0f;
		constexpr float kThigh = 13.0f, kCalf = 11.0f, kFoot = 9.0f, kTrunk = 18.0f, kHead = 16.0f;
		constexpr float kGround = 4.0f;
		constexpr float kMost = 65.0f * kDeg;
		constexpr float kTurn = 1500.0f * kDeg;

		struct State
		{
			float w[2]{};
			std::uint32_t token[2]{};
		};
		std::mutex g_mutex;
		State g_state;

		using Clock = std::chrono::steady_clock;
		struct Melee
		{
			Clock::time_point at{};
			int held{ -1 };
			V3 raw{}, shown{};
			float raise{};
		};
		Melee g_melee[2];

		Bone Load(const RE::hkQsTransform& x)
		{
			const auto& q = x.rotation.vec.quad.m128_f32;
			const auto& t = x.translation.quad.m128_f32;
			return { Norm({ q[0], q[1], q[2], q[3] }), { t[0], t[1], t[2] } };
		}

		void Store(const Bone& b, RE::hkQsTransform& x)
		{
			auto& q = x.rotation.vec.quad.m128_f32;
			auto& t = x.translation.quad.m128_f32;
			q[0] = b.q.x, q[1] = b.q.y, q[2] = b.q.z, q[3] = b.q.w;
			t[0] = b.t.x, t[1] = b.t.y, t[2] = b.t.z;
		}

		bool Sound(const RE::hkQsTransform& x)
		{
			const auto& q = x.rotation.vec.quad.m128_f32;
			const auto& t = x.translation.quad.m128_f32;
			const float l = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
			return std::isfinite(l) && l > 0.2f && l < 2.5f && std::isfinite(t[0]) && std::isfinite(t[1]) && std::isfinite(t[2]);
		}

		void Nearest(const V3& p1, const V3& q1, const V3& p2, const V3& q2, float& s, V3& on1, V3& on2)
		{
			const V3 d1 = Sub(q1, p1), d2 = Sub(q2, p2), r = Sub(p1, p2);
			const float a = std::max(1e-6f, Dot(d1, d1)), e = std::max(1e-6f, Dot(d2, d2)), f = Dot(d2, r), c = Dot(d1, r), b = Dot(d1, d2), den = a * e - b * b;
			s = den > 1e-6f ? std::clamp((b * f - c * e) / den, 0.0f, 1.0f) : 0.0f;
			float t = (b * s + f) / e;
			if (t < 0.0f) {
				t = 0.0f;
				s = std::clamp(-c / a, 0.0f, 1.0f);
			} else if (t > 1.0f) {
				t = 1.0f;
				s = std::clamp((b - c) / a, 0.0f, 1.0f);
			}
			on1 = Add(p1, Scale(d1, s));
			on2 = Add(p2, Scale(d2, t));
		}

		float Between(const V3& a, const V3& b) { return std::atan2(Len(Cross(a, b)), Dot(a, b)); }

		V3 Toward(const V3& from, const V3& to, float most)
		{
			const V3 axis = Cross(from, to);
			const float sine = Len(axis);
			return sine > 1e-5f ? Rot(AxisAngle(Scale(axis, 1.0f / sine), std::min(most, std::atan2(sine, Dot(from, to)))), from) : from;
		}

		struct Limb
		{
			V3 a, b;
			float r;
		};

		V3 Clear(const V3& hand, V3 d, const std::vector<Limb>& limbs, bool ground, float rear = kRear, float front = kFront)
		{
			for (int pass = 0; pass < 6; ++pass) {
				for (const auto& limb : limbs) {
					float s = 0.0f;
					V3 on{}, of{};
					Nearest(Add(hand, Scale(d, rear)), Add(hand, Scale(d, front)), limb.a, limb.b, s, on, of);
					const V3 away = Sub(on, of);
					const float gap = Len(away), along = std::lerp(rear, front, s);
					if (gap >= limb.r || gap < 0.001f || std::abs(along) < 10.0f) continue;
					d = Unit(Scale(Sub(Add(on, Scale(away, (limb.r - gap) / gap)), hand), 1.0f / along));
				}
				for (const float end : { rear, front }) {
					const float rise = kGround - hand.z;
					if (!ground || hand.z + d.z * end >= kGround || std::abs(rise) > 0.95f * std::abs(end)) continue;
					const float flat = std::hypot(d.x, d.y), want = std::sqrt(end * end - rise * rise) / std::abs(end);
					if (flat < 0.01f) continue;
					d = { d.x * want / flat, d.y * want / flat, rise / end };
				}
			}
			return d;
		}
	}

	void ClearMelee(StepCore::Bone* pose, const StepCore::Rig& rig, const GripCore::Arms& arms, bool left, float grip, float weight, bool ground, bool attacking)
	{
		if (weight <= 0.001f) return;
		const int side = left ? 0 : 1, hand = arms.hand[side], held = left ? arms.shield : arms.weapon;
		const auto at = [&](int i, Xf& x) { return i > 0 && i < rig.n && Model(pose, rig, i, x); };
		Xf h{}, pivot{}, head{}, neck{}, chest{}, pelvis{};
		if (!at(hand, h) || !at(held, pivot) || !at(rig.head, head) || !at(rig.neck, neck) || !at(rig.spine[2], chest) || !at(rig.pelvis, pelvis)) return;
		const V3 from = Unit(Rot(pivot.q, { 0.0f, 1.0f, 0.0f }));
		if (!(Len(from) > 0.9f)) return;
		const float rear = std::lerp(std::clamp(grip - 46.0f, -98.0f, -35.0f), -29.0f, weight);
		thread_local std::vector<Limb> body;
		body.clear();
		body.push_back({ pelvis.t, chest.t, kTrunk });
		body.push_back({ neck.t, Add(head.t, Rot(head.q, { 0.0f, 1.5f, 8.0f })), kHead });
		float raise = 0.0f;
		for (int f = 0; f < 2; ++f) {
			Xf thigh{}, calf{}, foot{};
			if (!at(rig.thigh[f], thigh) || !at(rig.calf[f], calf) || !at(rig.foot[f], foot)) continue;
			body.push_back({ thigh.t, calf.t, kThigh });
			body.push_back({ calf.t, foot.t, kCalf });

			if (attacking) {
				float s{};
				V3 shaft{}, leg{};
				Nearest(Add(pivot.t, Scale(from, rear)), pivot.t, thigh.t, calf.t, s, shaft, leg);
				const float gap = Len(Sub(shaft, leg)) - kThigh;
				Nearest(pivot.t, pivot.t, thigh.t, calf.t, s, shaft, leg);
				raise = std::max(raise, Smooth01((36.0f - Len(Sub(shaft, leg))) / 16.0f) * Smooth01((14.0f - gap) / 19.0f));
			}
		}

		std::lock_guard lk(g_mutex);
		auto& last = g_melee[side];
		const auto now = Clock::now();
		const float elapsed = std::chrono::duration<float>(now - last.at).count();
		const bool fresh = last.held != held || elapsed > 0.15f || weight < 0.02f;
		const float dt = std::clamp(elapsed, 0.0f, 1.0f / 30.0f);
		if (!fresh) raise = std::clamp(raise, last.raise - dt * 12.0f, last.raise + dt * 16.0f);
		V3 aim = from;
		if (raise > 0.001f) {
			const auto out = Unit({ pivot.t.x - pelvis.t.x, pivot.t.y - pelvis.t.y, 0.0f });
			const auto lift = Unit({ out.x, out.y, 1.3f });
			const auto goal = Add(h.t, Scale(lift, 18.0f * raise * weight));
			GripCore::Reach(pose, rig, arms.upper[side], arms.fore[side], hand, goal, h.q);
			if (!at(held, pivot)) return;
			aim = Toward(from, Scale(out, -1.0f), 20.0f * kDeg * raise);
		}
		const V3 goal = Clear(pivot.t, aim, body, ground, rear, rear + 136.0f);
		V3 shown = Toward(from, goal, std::min(kMost, Between(from, goal)) * weight);
		if (!fresh) {
			const V3 carried = Rot(TurnFromTo(last.raw, from), last.shown);
			shown = Toward(carried, shown, 390.0f * kDeg * dt);
			shown = Toward(from, shown, kMost * weight);
		}
		if (GetConfig().logDiagnostics) {
			struct Trace { int lines{}; bool active{}; Clock::time_point start{}, stamp{}, stop{}; };
			static Trace trace[2];
			auto& t = trace[side];
			if (attacking && (!t.active || fresh)) t.start = now;
			if (t.active && !attacking) t.stop = now;
			t.active = attacking;
			if (t.lines < 96 && (attacking || now - t.stop < std::chrono::milliseconds(250))) {
				const float native = fresh ? 0.0f : Between(last.raw, from) / kDeg;
				const float actual = fresh ? 0.0f : Between(last.shown, shown) / kDeg;
				if (now - t.stamp >= std::chrono::milliseconds(35) || actual > native + 10.0f) {
					t.stamp = now;
					++t.lines;
					logger::info("Staff recovery: {} {:.0f} ms, direction {:.3f} {:.3f} {:.3f}, frame {:.1f} ms, clip {:.1f} deg, shown {:.1f} deg, lift {:.1f}",
						left ? "left" : "right", std::chrono::duration<float, std::milli>(now - t.start).count(),
						shown.x, shown.y, shown.z, fresh ? 0.0f : elapsed * 1000.0f, native, actual, 18.0f * raise * weight);
				}
			}
		}
		last = { now, held, from, shown, raise };
		if (Dot(from, shown) < 0.9999999f) SetModelTurn(pose, rig, hand, Norm(Mul(TurnFromTo(from, shown), h.q)));
	}

	void Update(const Input& in, float dt)
	{
		const auto& cfg = GetConfig();
		const bool on = cfg.enabled && cfg.staffPunchArm && cfg.poseEngine && cfg.clipReplacer;

		const bool otherGrip = Grip::IsStaffMelee();
		std::lock_guard lk(g_mutex);
		for (int side = 0; side < 2; ++side) {
			const auto staff = side == 0 ? in.left : in.right, fist = side == 0 ? in.right : in.left;
			const bool want = on && !otherGrip && in.allowed && in.punching && staff == 8 && fist == 0 && !in.casting[side];
			auto& w = g_state.w[side];
			if (want && w <= 0.0f) {
				++g_state.token[side];
				static int s_logs = 0;
				if (cfg.logDiagnostics && s_logs++ < 40) logger::info("Staff arm: a punch with the {} fist, the {} arm carries the staff", side == 0 ? "right" : "left", side == 0 ? "left" : "right");
			}
			w = want ? std::min(1.0f, w + dt / kIn) : std::max(0.0f, w - dt / kOut);
			if (!on) w = 0.0f;
		}
	}

	void Reset()
	{
		std::lock_guard lk(g_mutex);
		g_state.w[0] = g_state.w[1] = 0.0f;
		for (auto& last : g_melee) last = {};
	}

	bool PoseActive()
	{
		std::lock_guard lk(g_mutex);
		return g_state.w[0] > 0.0f || g_state.w[1] > 0.0f;
	}

	void ApplyPose(const PoseContext& c)
	{
		State st;
		{
			std::lock_guard lk(g_mutex);
			st = g_state;
		}
		static V3 s_way[2]{};
		static std::uint32_t s_token[2]{};
		static std::chrono::steady_clock::time_point s_last{};
		const auto now = std::chrono::steady_clock::now();
		const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
		s_last = now;
		for (int side = 0; side < 2; ++side) {
			const auto* arm = c.arm[side];
			const int hand = c.hand[side], held = c.held[side];
			if (st.w[side] <= 0.0f || !arm || hand <= 0 || hand >= c.numBones || held <= 0 || held >= c.numBones || !c.rig.parent) continue;
			thread_local std::vector<RE::hkQsTransform> tl_raw[2];
			bool got = true;
			for (int k = 0; k < 2 && got; ++k) {
				tl_raw[k].assign(c.pose, c.pose + c.numBones);
				got = c.sample && c.sample(kClip[side], kSample[k], 1.0f, *arm, tl_raw[k].data());
			}
			static std::atomic_int s_logs{ 0 };
			if (GetConfig().logDiagnostics && s_token[side] != st.token[side] && s_logs.fetch_add(1) < 10) logger::info("Staff arm: {} on the final pose, sampled={}", kClip[side], got);
			const bool fresh = s_token[side] != st.token[side];
			if (!got) continue;
			s_token[side] = st.token[side];
			const float w = Smooth01(st.w[side]);
			thread_local std::vector<Bone> tl_pose;
			tl_pose.resize(static_cast<std::size_t>(c.numBones));
			for (std::int32_t i = 0; i < c.numBones; ++i) {
				tl_pose[i] = Load(c.pose[i]);
				if (i == 0 || i >= std::ssize(*arm) || !(*arm)[i] || !Sound(c.pose[i]) || !Sound(tl_raw[0][i]) || !Sound(tl_raw[1][i])) continue;
				const Bone a = Load(tl_raw[0][i]), b = Load(tl_raw[1][i]);
				tl_pose[i] = { Slerp(tl_pose[i].q, Slerp(a.q, b.q, 0.5f), w), Lerp(tl_pose[i].t, Lerp(a.t, b.t, 0.5f), w) };
			}
			const auto at = [&](int bone, Xf& x) { return bone > 0 && bone < c.numBones && Model(tl_pose.data(), c.rig, bone, x); };
			Xf h{}, node{}, head{}, neck{}, chest{}, pelvis{};
			if (at(hand, h) && at(held, node) && at(c.rig.head, head) && at(c.rig.neck, neck) && at(c.rig.spine[2], chest) && at(c.rig.pelvis, pelvis)) {
				thread_local std::vector<Limb> tl_limbs;
				tl_limbs.clear();
				for (int f = 0; f < 2; ++f) {
					Xf thigh{}, calf{}, foot{}, toe{};
					if (!at(c.rig.thigh[f], thigh) || !at(c.rig.calf[f], calf) || !at(c.rig.foot[f], foot) || !at(c.rig.toe[f], toe)) continue;
					tl_limbs.push_back({ thigh.t, calf.t, kThigh });
					tl_limbs.push_back({ calf.t, foot.t, kCalf });
					tl_limbs.push_back({ foot.t, toe.t, kFoot });
				}
				tl_limbs.push_back({ pelvis.t, chest.t, kTrunk });
				tl_limbs.push_back({ neck.t, Add(head.t, Rot(head.q, { 0.0f, 1.5f, 8.0f })), kHead });
				const V3 is = Unit(Rot(node.q, { 0.0f, 1.0f, 0.0f }));

				V3 to = fresh ? Clear(node.t, is, tl_limbs, c.ground) : s_way[side];
				for (int k = 0; k < 16 && !fresh; ++k) {
					const V3 next = Clear(node.t, Toward(to, is, 6.0f * kDeg), tl_limbs, c.ground);
					const bool stands = Between(to, next) < 0.2f * kDeg;
					to = next;
					if (stands) break;
				}
				if (!fresh) to = Toward(s_way[side], to, kTurn * dt);
				to = Toward(is, to, kMost);
				s_way[side] = to;
				SetModelTurn(tl_pose.data(), c.rig, hand, Mul(TurnFromTo(is, Toward(is, to, Between(is, to) * w)), h.q));
			}
			for (std::int32_t i = 1; i < c.numBones && i < std::ssize(*arm); ++i) {
				if ((*arm)[i] && Sound(c.pose[i])) Store(tl_pose[i], c.pose[i]);
			}
		}
	}
}
