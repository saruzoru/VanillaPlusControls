// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace VPC::StepCore
{
	constexpr float kPi = 3.14159265358979f;
	constexpr float kDeg = kPi / 180.0f;

	struct V3
	{
		float x{ 0.0f }, y{ 0.0f }, z{ 0.0f };
	};
	struct Q4
	{
		float x{ 0.0f }, y{ 0.0f }, z{ 0.0f }, w{ 1.0f };
	};
	struct Bone
	{
		Q4 q{};
		V3 t{};
	};
	using Xf = Bone;

	inline V3 Add(const V3& a, const V3& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	inline V3 Sub(const V3& a, const V3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline V3 Scale(const V3& a, float s) { return { a.x * s, a.y * s, a.z * s }; }
	inline V3 Lerp(const V3& a, const V3& b, float t) { return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t }; }
	inline float Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline V3 Cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
	inline float Len(const V3& a) { return std::sqrt(Dot(a, a)); }
	inline V3 Unit(const V3& a)
	{
		const float l = Len(a);
		return l > 1e-8f ? Scale(a, 1.0f / l) : V3{};
	}
	inline Q4 Mul(const Q4& a, const Q4& b)
	{
		return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
			a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
	}
	inline Q4 Conj(const Q4& q) { return { -q.x, -q.y, -q.z, q.w }; }
	inline float QDot(const Q4& a, const Q4& b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
	inline Q4 Norm(const Q4& q)
	{
		const float l2 = QDot(q, q);
		if (!(l2 > 1e-12f) || !std::isfinite(l2)) return {};
		const float inv = 1.0f / std::sqrt(l2);
		return { q.x * inv, q.y * inv, q.z * inv, q.w * inv };
	}
	inline V3 Rot(const Q4& q, const V3& v)
	{
		const V3 u{ q.x, q.y, q.z };
		const V3 t = Scale(Cross(u, v), 2.0f);
		return Add(Add(v, Scale(t, q.w)), Cross(u, t));
	}
	inline Q4 AxisAngle(const V3& unitAxis, float angle)
	{
		const float s = std::sin(angle * 0.5f);
		return { unitAxis.x * s, unitAxis.y * s, unitAxis.z * s, std::cos(angle * 0.5f) };
	}
	inline Q4 Yaw(float angle) { return AxisAngle({ 0.0f, 0.0f, 1.0f }, angle); }
	inline Q4 Neg(const Q4& q) { return { -q.x, -q.y, -q.z, -q.w }; }
	inline Q4 SlerpAs(const Q4& a, const Q4& b, float t)
	{
		const float d = std::max(QDot(a, b), -0.9995f);
		if (!std::isfinite(d)) return a;
		if (d > 0.9995f) return Norm({ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t });
		const float th = std::acos(std::min(d, 1.0f)), s = std::sin(th), wa = std::sin((1.0f - t) * th) / s, wb = std::sin(t * th) / s;
		return Norm({ wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z, wa * a.w + wb * b.w });
	}
	inline Q4 Slerp(const Q4& a, const Q4& b, float t) { return SlerpAs(a, QDot(a, b) < 0.0f ? Neg(b) : b, t); }
	inline float WrapPi(float a)
	{
		if (!std::isfinite(a)) return 0.0f;
		while (a > kPi) a -= 2.0f * kPi;
		while (a < -kPi) a += 2.0f * kPi;
		return a;
	}
	inline float Smooth01(float u)
	{
		u = std::clamp(u, 0.0f, 1.0f);
		return u * u * (3.0f - 2.0f * u);
	}
	inline Q4 TurnFromTo(const V3& a, const V3& b)
	{
		const V3 ua = Unit(a), ub = Unit(b), n = Cross(ua, ub);
		const float l = Len(n);
		return l < 1e-5f ? Q4{} : AxisAngle(Scale(n, 1.0f / l), std::atan2(l, Dot(ua, ub)));
	}
	struct Rig
	{
		int n{ 0 };
		const std::int16_t* parent{ nullptr };
		int com{ -1 }, pelvis{ -1 }, spine[3]{ -1, -1, -1 }, neck{ -1 }, head{ -1 };
		int thigh[2]{ -1, -1 }, calf[2]{ -1, -1 }, foot[2]{ -1, -1 }, toe[2]{ -1, -1 };
		int upperArm[2]{ -1, -1 };

		bool Valid() const
		{
			const int b[]{ com, pelvis, spine[0], spine[1], spine[2], neck, head, thigh[0], thigh[1], calf[0], calf[1], foot[0], foot[1], toe[0], toe[1], upperArm[0], upperArm[1] };
			for (const int i : b) {
				if (i <= 0 || i >= n) return false;
			}
			return parent != nullptr;
		}
	};

	inline bool Model(const Bone* pose, const Rig& rig, int bone, Xf& out)
	{
		int chain[48], depth = 0;
		for (int b = bone; b >= 0; b = rig.parent[b]) {
			if (b >= rig.n || depth >= 48) return false;
			chain[depth++] = b;
		}
		if (!depth) return false;
		Xf x{};
		for (int i = depth - 1; i >= 0; --i) {
			const auto& l = pose[chain[i]];
			x.t = Add(x.t, Rot(x.q, l.t));
			x.q = Norm(Mul(x.q, l.q));
		}
		out = x;
		return true;
	}

	inline void SetModelTurn(Bone* pose, const Rig& rig, int bone, const Q4& q)
	{
		Xf p{};
		if (Model(pose, rig, rig.parent[bone], p)) pose[bone].q = Norm(Mul(Conj(p.q), q));
	}
}
