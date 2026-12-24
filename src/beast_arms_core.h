// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace VPC::BeastArms
{
	struct V3
	{
		float x{ 0.0f }, y{ 0.0f }, z{ 0.0f };
	};
	inline V3 operator+(const V3& a, const V3& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	inline V3 operator-(const V3& a, const V3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline V3 operator*(const V3& a, float s) { return { a.x * s, a.y * s, a.z * s }; }
	inline float Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline V3 Cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
	inline float Len(const V3& a) { return std::sqrt(Dot(a, a)); }
	inline V3 Unit(const V3& a, const V3& other = { 0.0f, 0.0f, 1.0f })
	{
		const float l = Len(a);
		return l > 1e-6f ? a * (1.0f / l) : other;
	}

	struct Quat
	{
		float x{ 0.0f }, y{ 0.0f }, z{ 0.0f }, w{ 1.0f };
	};
	inline float Dot(const Quat& a, const Quat& b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
	inline Quat Mul(const Quat& a, const Quat& b)
	{
		return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
			a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
	}
	inline Quat Conj(const Quat& q) { return { -q.x, -q.y, -q.z, q.w }; }
	inline Quat Norm(const Quat& q)
	{
		const float l = std::sqrt(Dot(q, q));
		return l > 1e-6f ? Quat{ q.x / l, q.y / l, q.z / l, q.w / l } : Quat{};
	}
	inline Quat FromVector(const V3& r)
	{
		const float a = Len(r);
		if (a < 1e-6f) return { r.x * 0.5f, r.y * 0.5f, r.z * 0.5f, 1.0f };
		const float s = std::sin(a * 0.5f) / a;
		return { r.x * s, r.y * s, r.z * s, std::cos(a * 0.5f) };
	}
	inline V3 ToVector(Quat q)
	{
		if (q.w < 0.0f) q = { -q.x, -q.y, -q.z, -q.w };
		const float s = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
		if (s < 1e-6f) return { q.x * 2.0f, q.y * 2.0f, q.z * 2.0f };
		const float a = 2.0f * std::atan2(s, q.w) / s;
		return { q.x * a, q.y * a, q.z * a };
	}

	struct M3
	{
		V3 x{ 1.0f, 0.0f, 0.0f }, y{ 0.0f, 1.0f, 0.0f }, z{ 0.0f, 0.0f, 1.0f };
		V3 operator*(const V3& v) const { return x * v.x + y * v.y + z * v.z; }
		M3 operator*(const M3& o) const { return { *this * o.x, *this * o.y, *this * o.z }; }
		M3 T() const { return { { x.x, y.x, z.x }, { x.y, y.y, z.y }, { x.z, y.z, z.z } }; }
	};
	inline M3 ToMatrix(const Quat& q)
	{
		return { { 1 - 2 * (q.y * q.y + q.z * q.z), 2 * (q.x * q.y + q.z * q.w), 2 * (q.x * q.z - q.y * q.w) },
			{ 2 * (q.x * q.y - q.z * q.w), 1 - 2 * (q.x * q.x + q.z * q.z), 2 * (q.y * q.z + q.x * q.w) },
			{ 2 * (q.x * q.z + q.y * q.w), 2 * (q.y * q.z - q.x * q.w), 1 - 2 * (q.x * q.x + q.y * q.y) } };
	}
	inline Quat ToQuat(const M3& m)
	{
		const float tr = m.x.x + m.y.y + m.z.z;
		Quat q;
		if (tr > 0.0f) {
			const float s = std::sqrt(tr + 1.0f) * 2.0f;
			q = { (m.y.z - m.z.y) / s, (m.z.x - m.x.z) / s, (m.x.y - m.y.x) / s, 0.25f * s };
		} else if (m.x.x > m.y.y && m.x.x > m.z.z) {
			const float s = std::sqrt(1.0f + m.x.x - m.y.y - m.z.z) * 2.0f;
			q = { 0.25f * s, (m.y.x + m.x.y) / s, (m.z.x + m.x.z) / s, (m.y.z - m.z.y) / s };
		} else if (m.y.y > m.z.z) {
			const float s = std::sqrt(1.0f + m.y.y - m.x.x - m.z.z) * 2.0f;
			q = { (m.y.x + m.x.y) / s, 0.25f * s, (m.z.y + m.y.z) / s, (m.z.x - m.x.z) / s };
		} else {
			const float s = std::sqrt(1.0f + m.z.z - m.x.x - m.y.y) * 2.0f;
			q = { (m.z.x + m.x.z) / s, (m.z.y + m.y.z) / s, 0.25f * s, (m.x.y - m.y.x) / s };
		}
		return Norm(q);
	}
	inline M3 RotX(float a)
	{
		const float c = std::cos(a), s = std::sin(a);
		return { { 1.0f, 0.0f, 0.0f }, { 0.0f, c, s }, { 0.0f, -s, c } };
	}
	inline M3 RotZ(float a)
	{
		const float c = std::cos(a), s = std::sin(a);
		return { { c, s, 0.0f }, { -s, c, 0.0f }, { 0.0f, 0.0f, 1.0f } };
	}
	inline M3 About(const V3& unitAxis, float a) { return ToMatrix(FromVector(unitAxis * a)); }

	struct Xf
	{
		M3 r{};
		V3 t{};
	};
	inline Xf operator*(const Xf& a, const Xf& b) { return { a.r * b.r, a.r * b.t + a.t }; }

	inline float Smooth(float from, float to, float x)
	{
		x = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
		return x * x * (3.0f - 2.0f * x);
	}
	constexpr float kPi = 3.14159265f;

	struct Rig
	{
		struct Side
		{
			Xf upper;
			Xf hand;
			Xf foreTwist[2], upperTwist[2];
			Xf finger[5][3];
			int joints[5]{ 0, 0, 0, 0, 0 };
			Xf magic;
		};
		Side side[2];
		float upper{ 32.5f }, fore{ 30.8f };
		V3 shoulder{ 24.0f, -8.0f, -20.0f };
		float Reach() const { return upper + fore; }
	};

	struct Arm
	{
		Xf clavicle, upper, fore, hand;
		Xf foreTwist[2], upperTwist[2];
		Xf finger[5][3];
		Xf magic;
		float pulled{ 0.0f };
	};

	struct Pose
	{
		V3 at{};
		Quat hand{};
		float elbow{ 0.0f };
		float curl{ 0.35f };
		float spread{ 0.5f };
	};

	inline Quat Hand(const V3& fingers, const V3& palm)
	{
		const V3 z = Unit(fingers);
		const V3 y = Unit((palm - z * Dot(palm, z)) * -1.0f, { 0.0f, 0.0f, 1.0f });
		return ToQuat({ Cross(y, z), y, z });
	}
	inline Pose Make(V3 at, V3 fingers, V3 palm, float elbow, float curl, float spread) { return { at, Hand(fingers, palm), elbow, curl, spread }; }

	inline Pose Mix(const Pose& a, const Pose& b, float s)
	{
		if (s <= 0.0f) return a;
		if (s >= 1.0f) return b;
		const V3 turn = ToVector(Mul(b.hand, Conj(a.hand)));
		return { a.at + (b.at - a.at) * s, Norm(Mul(FromVector(turn * s), a.hand)), a.elbow + (b.elbow - a.elbow) * s, a.curl + (b.curl - a.curl) * s,
			a.spread + (b.spread - a.spread) * s };
	}

	struct Key
	{
		float t{ 0.0f };
		Pose p{};
	};

	class Track
	{
	public:
		void Clear() { _n = 0; }
		void Add(float t, const Pose& p)
		{
			if (_n && t <= _k[_n - 1].t + 0.004f) {
				_k[_n - 1].p = p;
				return;
			}
			if (_n < _k.size()) _k[_n++] = { t, p };
		}
		bool Empty() const { return _n == 0; }
		float End() const { return _n ? _k[_n - 1].t : 0.0f; }
		Pose At(float t) const
		{
			if (!_n) return {};
			if (t <= _k[0].t) return _k[0].p;
			if (t >= _k[_n - 1].t) return _k[_n - 1].p;
			std::size_t i = 0;
			while (t >= _k[i + 1].t) ++i;
			const auto &a = _k[i], &b = _k[i + 1];
			const float h = b.t - a.t, s = (t - a.t) / h;
			const float h00 = (1 + 2 * s) * (1 - s) * (1 - s), h10 = s * (1 - s) * (1 - s) * h, h01 = s * s * (3 - 2 * s), h11 = s * s * (s - 1) * h;
			const auto line = [&](auto get) { return get(a.p) * h00 + Slope(i, get) * h10 + get(b.p) * h01 + Slope(i + 1, get) * h11; };
			Pose out;
			out.at = { line([](const Pose& p) { return p.at.x; }), line([](const Pose& p) { return p.at.y; }), line([](const Pose& p) { return p.at.z; }) };
			out.elbow = line([](const Pose& p) { return p.elbow; });
			out.curl = line([](const Pose& p) { return p.curl; });
			out.spread = line([](const Pose& p) { return p.spread; });
			const V3 full = ToVector(Mul(b.p.hand, Conj(a.p.hand)));
			const V3 r = full * h01 + Turn(i) * h10 + Turn(i + 1) * h11;
			out.hand = Norm(Mul(FromVector(r), a.p.hand));
			return out;
		}

	private:
		template <class F>
		float Slope(std::size_t i, F get) const
		{
			if (i == 0 || i + 1 >= _n) return 0.0f;
			const float h0 = _k[i].t - _k[i - 1].t, h1 = _k[i + 1].t - _k[i].t;
			const float d0 = (get(_k[i].p) - get(_k[i - 1].p)) / h0, d1 = (get(_k[i + 1].p) - get(_k[i].p)) / h1;
			return Joined(d0, d1, h0, h1);
		}
		V3 Turn(std::size_t i) const
		{
			if (i == 0 || i + 1 >= _n) return {};
			const float h0 = _k[i].t - _k[i - 1].t, h1 = _k[i + 1].t - _k[i].t;
			const V3 d0 = ToVector(Mul(_k[i].p.hand, Conj(_k[i - 1].p.hand))) * (1.0f / h0), d1 = ToVector(Mul(_k[i + 1].p.hand, Conj(_k[i].p.hand))) * (1.0f / h1);
			return { Joined(d0.x, d1.x, h0, h1), Joined(d0.y, d1.y, h0, h1), Joined(d0.z, d1.z, h0, h1) };
		}

		static float Joined(float d0, float d1, float h0, float h1)
		{
			if (d0 * d1 <= 0.0f) return 0.0f;
			const float w0 = 2 * h1 + h0, w1 = h1 + 2 * h0;
			return (w0 + w1) / (w0 / d0 + w1 / d1);
		}
		std::array<Key, 40> _k{};
		std::size_t _n{ 0 };
	};

	inline Arm Solve(const Rig& rig, int left, Pose p)
	{
		const auto& of = rig.side[left];
		const float reach = rig.Reach(), out = left ? -1.0f : 1.0f;
		if (left) p.hand = { p.hand.x, -p.hand.y, -p.hand.z, p.hand.w };
		V3 hand{ p.at.x * reach * out, p.at.y * reach, p.at.z * reach };
		V3 shoulder{ rig.shoulder.x * out, rig.shoulder.y, rig.shoulder.z };
		Arm a;

		V3 way = hand - shoulder;
		float d = Len(way);
		const V3 dir = Unit(way, { 0.0f, 1.0f, 0.0f });
		const float easy = reach * 0.80f;
		if (d > easy) {
			const float over = d - easy, give = 0.22f * reach;
			const float moved = give * (1.0f - std::exp(-over / give));
			shoulder = shoulder + dir * moved;
			d -= moved;
		}
		const float most = reach * 0.985f, least = std::abs(rig.upper - rig.fore) + reach * 0.12f;
		if (d > most) {
			a.pulled = d - most;
			d = most;
			hand = shoulder + dir * d;
		} else if (d < least) {
			d = least;
			hand = shoulder + dir * d;
		}

		const V3 down = Unit(V3{ 0.50f * out, -0.30f, -0.80f });
		V3 pole = Unit(down - dir * Dot(down, dir), { 0.0f, 0.0f, -1.0f });
		pole = About(dir, p.elbow * kPi / 180.0f * (left ? 1.0f : -1.0f)) * pole;
		const float along = (rig.upper * rig.upper - rig.fore * rig.fore + d * d) / (2.0f * d);
		const float off = std::sqrt(std::max(0.0f, rig.upper * rig.upper - along * along));
		const V3 elbow = shoulder + dir * along + pole * off;

		const V3 uz = Unit(elbow - shoulder), hinge = Unit(Cross(pole * -1.0f, dir));
		a.upper = { { hinge, Cross(uz, hinge), uz }, shoulder };
		const V3 fz = Unit(hand - elbow);
		a.fore = { { hinge, Cross(fz, hinge), fz }, elbow };
		a.hand = { ToMatrix(p.hand), hand };

		{
			const M3 back = of.upper.r.T();
			a.clavicle.r = a.upper.r * back;
			a.clavicle.t = shoulder - a.clavicle.r * of.upper.t;
		}

		const auto turnOf = [](const M3& m) { return std::atan2(m.x.y - m.y.x, m.x.x + m.y.y); };
		float turn = turnOf(a.fore.r.T() * a.hand.r) - turnOf(of.hand.r);
		while (turn > kPi) turn -= 2.0f * kPi;
		while (turn < -kPi) turn += 2.0f * kPi;
		const float part[2]{ 1.0f, 0.5f };
		for (int i = 0; i < 2; ++i) a.foreTwist[i] = { a.fore.r * RotZ(turn * part[i]) * of.foreTwist[i].r, a.fore.r * of.foreTwist[i].t + a.fore.t };
		a.upperTwist[0] = a.upper * of.upperTwist[0];
		a.upperTwist[1] = a.upperTwist[0] * of.upperTwist[1];
		a.magic = a.hand * of.magic;

		for (int f = 0; f < 5; ++f) {
			Xf parent = a.hand;
			const float more = (p.curl - 0.35f) * (f == 0 ? 0.7f : 1.0f);
			const float fan = f == 0 ? 0.0f : (static_cast<float>(f) - 2.4f) * (p.spread - 0.5f) * 0.26f * (left ? 1.0f : -1.0f);
			for (int j = 0; j < 3; ++j) {
				Xf rest = of.finger[f][j];
				const float bend = more * (j == 0 ? 1.05f : 1.25f);

				const V3 axis = Unit(parent.r.T() * a.hand.r.x);
				rest.r = About(axis, bend) * rest.r;
				if (j == 0 && fan != 0.0f) rest.r = About({ 0.0f, 1.0f, 0.0f }, fan) * rest.r;
				a.finger[f][j] = parent * rest;
				parent = a.finger[f][j];
			}
		}
		return a;
	}

	inline Pose Read(const Rig& rig, int left, const Xf& hand, const V3& elbow)
	{
		const float reach = rig.Reach(), out = left ? -1.0f : 1.0f;
		Pose p;
		p.at = { hand.t.x * out / reach, hand.t.y / reach, hand.t.z / reach };
		p.hand = ToQuat(hand.r);
		if (left) p.hand = { p.hand.x, -p.hand.y, -p.hand.z, p.hand.w };
		const Arm a = Solve(rig, left, p);
		const V3 dir = Unit(a.hand.t - a.upper.t, { 0.0f, 1.0f, 0.0f });
		const auto side = [&](const V3& e) {
			const V3 v = e - a.upper.t;
			return v - dir * Dot(v, dir);
		};
		const V3 is = side(a.fore.t), want = side(elbow);
		if (Len(is) > 0.5f && Len(want) > 0.5f) p.elbow = std::clamp(std::atan2(Dot(dir, Cross(is, want)), Dot(is, want)) * 180.0f / kPi * (left ? 1.0f : -1.0f), -100.0f, 100.0f);
		return p;
	}

	inline Xf Blend(const Xf& a, const Xf& b, float s)
	{
		const Quat from = ToQuat(a.r);
		return { ToMatrix(Norm(Mul(FromVector(ToVector(Mul(ToQuat(b.r), Conj(from))) * s), from))), a.t + (b.t - a.t) * s };
	}
	inline Arm Blend(const Arm& a, const Arm& b, float s)
	{
		if (s <= 0.0f) return a;
		if (s >= 1.0f) return b;
		Arm o;
		o.clavicle = Blend(a.clavicle, b.clavicle, s);
		o.upper = Blend(a.upper, b.upper, s);
		o.fore = Blend(a.fore, b.fore, s);
		o.hand = Blend(a.hand, b.hand, s);
		for (int i = 0; i < 2; ++i) {
			o.foreTwist[i] = Blend(a.foreTwist[i], b.foreTwist[i], s);
			o.upperTwist[i] = Blend(a.upperTwist[i], b.upperTwist[i], s);
		}
		for (int f = 0; f < 5; ++f) {
			for (int j = 0; j < 3; ++j) o.finger[f][j] = Blend(a.finger[f][j], b.finger[f][j], s);
		}
		o.magic = Blend(a.magic, b.magic, s);
		o.pulled = b.pulled;
		return o;
	}

	enum class Form : std::uint8_t
	{
		kWolf,
		kBear,
		kLord,
		kHuman,
	};
	enum class Swing : std::uint8_t
	{
		kSlash,
		kCross,
		kUp,
		kBack,
		kSlam,
		kLunge,
	};
	struct Hit
	{
		float t{ 0.0f };
		std::uint8_t sides{ 1 };
		Swing swing{ Swing::kSlash };
		bool power{ false };
	};
	struct Attack
	{
		int count{ 0 };
		Hit hit[6]{};
	};

	inline Pose Neutral(Form form)
	{
		if (form == Form::kHuman) return Make({ 0.46f, 0.34f, -0.98f }, { 0.0f, 0.80f, -0.60f }, { -0.80f, -0.10f, -0.30f }, 5.0f, 0.40f, 0.4f);
		if (form == Form::kLord) return Make({ 0.40f, 0.72f, -0.34f }, { -0.20f, 0.86f, 0.46f }, { -0.30f, 0.42f, -0.85f }, 16.0f, 0.30f, 0.85f);
		if (form == Form::kBear) return Make({ 0.40f, 0.70f, -0.35f }, { -0.26f, 0.90f, 0.30f }, { -0.18f, 0.28f, -0.94f }, 20.0f, 0.24f, 0.60f);
		return Make({ 0.39f, 0.70f, -0.34f }, { -0.28f, 0.87f, 0.38f }, { -0.24f, 0.32f, -0.92f }, 20.0f, 0.28f, 0.75f);
	}

	struct SwingKeys
	{
		Pose wind, strike, follow, settle;
	};
	inline SwingKeys KeysOf(Swing s)
	{
		switch (s) {
		case Swing::kCross:
			return { Make({ 0.66f, 0.50f, -0.10f }, { 0.30f, 0.78f, 0.55f }, { -0.72f, 0.60f, -0.10f }, 40.0f, 0.42f, 0.95f),
				Make({ 0.09f, 0.78f, -0.09f }, { -0.42f, 0.89f, 0.15f }, { -0.88f, -0.40f, -0.20f }, 42.0f, 0.30f, 1.0f),
				Make({ -0.36f, 0.66f, -0.17f }, { -0.88f, 0.46f, 0.02f }, { -0.40f, -0.85f, -0.28f }, 34.0f, 0.45f, 0.8f),
				Make({ -0.22f, 0.52f, -0.44f }, { -0.72f, 0.62f, 0.05f }, { -0.35f, -0.60f, -0.70f }, 14.0f, 0.45f, 0.6f) };
		case Swing::kUp:
			return { Make({ 0.44f, 0.46f, -0.56f }, { 0.05f, 0.90f, -0.35f }, { -0.45f, 0.35f, 0.80f }, 14.0f, 0.42f, 0.9f),
				Make({ 0.13f, 0.78f, -0.10f }, { -0.34f, 0.82f, 0.45f }, { -0.75f, -0.45f, 0.48f }, 18.0f, 0.34f, 1.0f),
				Make({ -0.10f, 0.72f, 0.15f }, { -0.58f, 0.34f, 0.74f }, { -0.65f, -0.72f, -0.18f }, 26.0f, 0.48f, 0.8f),
				Make({ 0.06f, 0.56f, -0.14f }, { -0.45f, 0.62f, 0.64f }, { -0.72f, -0.30f, -0.55f }, 18.0f, 0.42f, 0.6f) };
		case Swing::kBack:
			return { Make({ -0.24f, 0.54f, -0.14f }, { -0.72f, 0.52f, 0.42f }, { -0.45f, -0.85f, 0.10f }, 40.0f, 0.60f, 0.6f),
				Make({ 0.13f, 0.78f, -0.05f }, { -0.18f, 0.96f, 0.20f }, { -0.96f, -0.18f, -0.10f }, 44.0f, 0.24f, 1.0f),
				Make({ 0.62f, 0.62f, -0.02f }, { 0.62f, 0.76f, 0.20f }, { -0.70f, 0.60f, -0.25f }, 40.0f, 0.22f, 1.0f),
				Make({ 0.54f, 0.58f, -0.28f }, { 0.15f, 0.92f, 0.32f }, { -0.68f, 0.34f, -0.62f }, 20.0f, 0.34f, 0.7f) };
		case Swing::kSlam:
			return { Make({ 0.34f, 0.50f, 0.24f }, { 0.00f, 0.42f, 0.90f }, { -0.10f, 0.92f, -0.36f }, 30.0f, 0.42f, 0.95f),
				Make({ 0.25f, 0.78f, -0.07f }, { -0.16f, 0.90f, 0.36f }, { 0.12f, 0.36f, -0.92f }, 34.0f, 0.30f, 1.0f),
				Make({ 0.19f, 0.70f, -0.36f }, { -0.26f, 0.90f, -0.25f }, { 0.10f, -0.25f, -0.95f }, 30.0f, 0.48f, 0.9f),
				Make({ 0.27f, 0.58f, -0.50f }, { -0.20f, 0.95f, -0.05f }, { -0.05f, -0.05f, -0.98f }, 18.0f, 0.42f, 0.6f) };
		case Swing::kLunge:
			return { Make({ 0.40f, 0.48f, -0.20f }, { -0.02f, 0.76f, 0.62f }, { -0.15f, 0.60f, -0.75f }, 28.0f, 0.42f, 0.95f),
				Make({ 0.27f, 0.88f, -0.10f }, { -0.14f, 0.95f, 0.26f }, { 0.12f, 0.26f, -0.95f }, 30.0f, 0.22f, 1.0f),
				Make({ 0.20f, 0.72f, -0.32f }, { -0.30f, 0.90f, -0.25f }, { 0.05f, -0.28f, -0.95f }, 26.0f, 0.55f, 0.8f),
				Make({ 0.28f, 0.60f, -0.46f }, { -0.22f, 0.95f, 0.05f }, { -0.10f, 0.02f, -0.98f }, 16.0f, 0.42f, 0.6f) };
		default:
			return { Make({ 0.50f, 0.50f, 0.12f }, { -0.04f, 0.50f, 0.86f }, { -0.42f, 0.80f, -0.42f }, 34.0f, 0.44f, 0.95f),
				Make({ 0.10f, 0.77f, -0.05f }, { -0.40f, 0.85f, 0.33f }, { -0.72f, -0.05f, -0.70f }, 30.0f, 0.30f, 1.0f),
				Make({ -0.26f, 0.66f, -0.34f }, { -0.76f, 0.58f, -0.28f }, { -0.42f, -0.62f, -0.66f }, 22.0f, 0.48f, 0.8f),
				Make({ -0.10f, 0.54f, -0.50f }, { -0.60f, 0.78f, -0.02f }, { -0.42f, -0.35f, -0.84f }, 12.0f, 0.45f, 0.6f) };
		}
	}

	inline void Build(const Attack& attack, Form form, int left, Track& out)
	{
		out.Clear();
		const Pose rest = Neutral(form);
		out.Add(0.0f, rest);
		const std::uint8_t me = left ? 2 : 1;
		float busyTill = 0.0f;
		for (int i = 0; i < attack.count; ++i) {
			Hit h = attack.hit[i];
			if (!(h.sides & me)) {
				if (busyTill < h.t - 0.16f) {
					const Pose back = Mix(rest, Make({ 0.50f, 0.48f, -0.40f }, { 0.02f, 0.88f, 0.46f }, { -0.60f, 0.30f, -0.70f }, 16.0f, 0.55f, 0.5f), h.power ? 1.0f : 0.75f);
					if (h.t > 0.22f) out.Add(std::max(busyTill + 0.02f, h.t - 0.22f), rest);
					out.Add(h.t + 0.03f, back);
					busyTill = h.t + 0.03f;
					bool again = false;
					for (int n = i + 1; n < attack.count; ++n) again |= (attack.hit[n].sides & me) && attack.hit[n].t < h.t + 0.6f;
					if (!again) {
						out.Add(h.t + 0.45f, rest);
						busyTill = h.t + 0.45f;
					}
				}
				continue;
			}
			SwingKeys k = KeysOf(h.swing);
			if (h.sides == 3) {
				h.t += left ? -0.02f : 0.025f;
				if (h.swing == Swing::kBack) {
					k.wind.at = k.wind.at + (left ? V3{ 0.09f, 0.15f, 0.09f } : V3{ 0.09f, -0.04f, -0.07f });
					k.strike.at = k.strike.at + (left ? V3{ 0.10f, 0.09f, 0.09f } : V3{ 0.10f, -0.03f, -0.08f });
				} else if (left) {
					k.strike.at = k.strike.at + V3{ 0.03f, 0.0f, 0.05f }, k.wind.at.z -= 0.06f;
				}
			}
			const float room = std::max(0.02f, h.t - busyTill);

			const float back = std::clamp(room / 0.24f, 0.55f, 1.0f);
			const Pose from = i ? out.At(busyTill) : rest;
			k.wind = Mix(from, k.wind, back * (h.power ? 1.0f : 0.92f));
			const float top = h.t - std::clamp(room * 0.5f, 0.045f, h.power ? 0.13f : 0.11f);
			if (room > 0.50f) out.Add(std::max(busyTill + 0.02f, h.t - 0.46f), i ? rest : from);
			if (top - busyTill > 0.16f) out.Add(std::min(top - 0.08f, std::max(busyTill, h.t - 0.46f) + 0.13f), Mix(from, k.wind, 0.80f));
			out.Add(top, k.wind);
			out.Add(h.t, k.strike);

			float next = 99.0f;
			for (int n = i + 1; n < attack.count; ++n) {
				if (attack.hit[n].sides & me) {
					next = attack.hit[n].t - h.t;
					break;
				}
			}
			out.Add(h.t + std::min(0.10f, next * 0.25f), k.follow);
			busyTill = h.t + std::min(0.10f, next * 0.25f);
			if (next > 0.55f) {
				out.Add(h.t + 0.22f, k.settle);
				out.Add(h.t + 0.46f, rest);
				busyTill = h.t + 0.46f;
			}
		}
	}

	inline bool Has(std::string_view name, std::string_view part) { return name.find(part) != std::string_view::npos; }

	inline Attack Describe(std::string_view name, const float* times, int count, float length, int turn)
	{
		Attack a;
		const auto last = [&](std::string_view s) { const auto p = name.rfind(s); return p == std::string_view::npos ? -1 : static_cast<int>(p); };
		const bool apart = Has(name, "howlexplode");
		const bool shove = Has(name, "attackshove");
		const bool both = Has(name, "dualattack") || Has(name, "attackboth") || apart || shove;
		const bool power = Has(name, "power") || Has(name, "dualattack") || apart || Has(name, "ww_attackright.hkx") || Has(name, "ww_attackleft.hkx") || Has(name, "side.hkx");
		const bool combo = Has(name, "combo");
		bool leftFirst = false;
		if (const int p = last("attack"); p >= 0) {
			const auto rest = name.substr(static_cast<std::size_t>(p) + 6);
			leftFirst = rest.starts_with("left");
			if (!leftFirst && !rest.starts_with("right")) leftFirst = Has(name, "left");
		} else {
			leftFirst = Has(name, "left");
		}
		float known[6]{};
		int n = 0;
		for (int i = 0; i < count && n < 6; ++i) {
			if (!(times[i] > 0.0f) || (n && times[i] - known[n - 1] < 0.16f)) continue;
			known[n++] = times[i];
		}
		if (!n) {
			if (combo) {
				known[0] = 0.12f;
				known[1] = 0.65f;
				known[2] = Has(name, "backhand") ? 1.03f : 1.18f;
				n = Has(name, "comboend") || Has(name, "backhandend") ? 0 : 3;
			} else if (name.starts_with("mt_vpc_")) {
				known[n++] = shove ? 0.40f : Has(name, "rake") ? 0.733f : 0.50f;
			} else if (name.starts_with("mt_powerattackleft")) {
				known[n++] = 0.80f;
			} else if (name.starts_with("mt_powerattackright")) {
				known[n++] = 0.73f;
			} else if (name.starts_with("mt_attackleft") || name.starts_with("levitate_attackleft")) {
				known[n++] = 0.67f;
			} else if (name.starts_with("mt_attackright") || name.starts_with("levitate_attackright")) {
				known[n++] = 0.57f;
			} else if (name.starts_with("mt_run")) {
				known[n++] = 0.60f;
			} else if (name == "ww_attackright.hkx" || name == "ww_attackleft.hkx") {
				known[n++] = 0.23f;
			} else if (Has(name, "syncpower")) {
				known[n++] = 0.11f;
			} else if (Has(name, "attackboth")) {
				known[n++] = Has(name, "bothleft") ? 0.32f : Has(name, "bothright") ? 0.34f : Has(name, "bothout") ? 0.47f : 0.65f;
			} else if (Has(name, "dualattack")) {
				known[n++] = 0.43f;
			} else if (apart) {
				known[n++] = 0.71f;
			} else if (name.starts_with("ww_") && Has(name, "backhand")) {
				known[n++] = 0.47f;
			} else if (name.starts_with("ww_") && Has(name, "side.hkx")) {
				known[n++] = 0.28f;
			} else if (name.starts_with("ww_")) {
				known[n++] = 0.40f;
			} else {
				known[n++] = std::clamp(length * 0.31f, 0.15f, 0.60f);
			}
		}
		for (int i = 0; i < n; ++i) {
			Hit h;
			h.t = known[i];
			h.power = power;
			if (both) {
				h.sides = 3;
				h.swing = apart || Has(name, "dualattackburst") ? Swing::kBack : Has(name, "dualattackpincer") || Has(name, "dualattackrip") ? Swing::kCross :
				          Has(name, "dualattack") ? Swing::kSlam : Swing::kLunge;
			} else if (combo) {
				const bool backhand = Has(name, "backhand") && i == 2;
				const bool left = backhand ? !leftFirst : (leftFirst == (i % 2 == 0));
				h.sides = left ? 2 : 1;
				h.swing = backhand ? Swing::kBack : i == 0 ? Swing::kCross : i == 1 ? Swing::kSlash : Swing::kUp;
			} else if (Has(name, "backhand")) {
				h.sides = Has(name, "backhandl") ? 2 : 1;
				h.swing = Swing::kBack;
			} else {
				h.sides = (leftFirst == (i % 2 == 0)) ? 2 : 1;
				static constexpr Swing kNormal[]{ Swing::kSlash, Swing::kCross, Swing::kSlash, Swing::kUp };
				h.swing = power ? (turn % 2 ? Swing::kCross : Swing::kSlash) : kNormal[(turn / 2 + i) % 4];
			}
			a.hit[a.count++] = h;
		}
		return a;
	}

	enum class Cast : std::uint8_t
	{
		kNone,
		kReady,
		kCharge,
		kHold,
		kRelease,
	};
	enum class Body : std::uint8_t
	{
		kNormal,
		kHowl,
		kFeed,
		kStagger,
		kBatDash,
		kChange,
		kPaired,
	};

	struct Input
	{
		Form form{ Form::kWolf };
		Body body{ Body::kNormal };
		float bodyTime{ 0.0f };
		float speed{ 0.0f };
		bool sprint{ false };
		bool fours{ false };
		float foursPhase{ 0.0f };
		bool air{ false };
		float airTime{ 0.0f };
		bool rising{ false };
		float landed{ 9.0f };
		float landHard{ 0.0f };
		bool swim{ false };
		bool hover{ false };
		bool drawn{ true };
		const Attack* attack{ nullptr };
		std::uint32_t attackSerial{ 0 };
		float attackTime{ 0.0f };
		Cast cast[2]{ Cast::kNone, Cast::kNone };
		float yawRate{ 0.0f }, pitchRate{ 0.0f };
		float change{ 0.0f };
		float changeTime{ 0.0f };
		const Pose* own{ nullptr };
	};

	class Animator
	{
	public:
		void Reset() { *this = Animator{}; }

		void Step(float dt, const Input& in, Pose (&out)[2])
		{
			dt = std::clamp(dt, 0.0f, 0.1f);
			_clock += dt;
			const auto ease = [dt](float& v, float to, float rate) { v += (to - v) * (1.0f - std::exp(-dt * rate)); };
			const bool ground = !in.air && !in.swim && !in.hover;
			ease(_run, ground && !in.fours ? std::clamp((in.speed - 60.0f) / 260.0f, 0.0f, 1.0f) : 0.0f, 7.0f);
			ease(_walk, ground && !in.fours ? std::clamp(in.speed / 90.0f, 0.0f, 1.0f) : 0.0f, 7.0f);
			ease(_sprint, ground && in.sprint && !in.fours ? 1.0f : 0.0f, 8.0f);
			ease(_fours, in.fours && !in.air ? 1.0f : 0.0f, 9.0f);
			ease(_air, in.air && !in.hover ? 1.0f : 0.0f, 10.0f);
			ease(_swim, in.swim ? 1.0f : 0.0f, 6.0f);
			ease(_hover, in.hover ? 1.0f : 0.0f, 5.0f);
			ease(_glide, in.hover ? std::clamp(in.speed / 350.0f, 0.0f, 1.0f) : 0.0f, 4.0f);
			ease(_away, in.body == Body::kPaired || in.body == Body::kBatDash ? 1.0f : in.drawn ? 0.0f : 0.85f, in.body == Body::kBatDash ? 14.0f : 8.0f);
			_stride += dt * (in.sprint ? 1.70f : 0.75f + 0.62f * _run);
			_stride -= std::floor(_stride);
			_stroke += dt / 1.5f;
			_stroke -= std::floor(_stroke);
			ease(_lagX, std::clamp(-in.yawRate * 0.022f, -0.05f, 0.05f), 9.0f);
			ease(_lagZ, std::clamp(in.pitchRate * 0.020f, -0.04f, 0.04f), 9.0f);

			if (in.attack && in.attackSerial != _serial) {
				_serial = in.attackSerial;
				for (int s = 0; s < 2; ++s) Build(*in.attack, in.form, s, _attack[s]);
			}
			const int what = in.attack && in.body == Body::kNormal ? 100 + static_cast<int>(in.attackSerial % 100000) : static_cast<int>(in.body);
			for (int s = 0; s < 2; ++s) {
				Pose p = in.form == Form::kHuman && in.own ? in.own[s] : Base(in, s);
				int now = what;
				if (in.attack && in.body == Body::kNormal) {
					const Pose swing = _attack[s].At(in.attackTime);

					const float end = _attack[s].End();
					p = Mix(swing, p, Smooth(end - 0.30f, end, in.attackTime));
				} else if (in.body == Body::kHowl) {
					p = Howl(in, s);
				} else if (in.body == Body::kFeed) {
					p = Feed(in, s);
				} else if (in.body == Body::kStagger) {
					p = Stagger(in, s);
				} else if (in.body == Body::kChange) {
					p = Burst(in, s, p);
				} else if (in.form == Form::kLord && in.cast[s] != Cast::kNone) {
					p = Casting(in, s, p);
					now = 10 + static_cast<int>(in.cast[s]);
				}
				if (_away > 0.002f) p = Mix(p, Make({ 0.52f, 0.30f, -0.78f }, { 0.0f, 0.90f, -0.30f }, { -0.60f, 0.0f, -0.70f }, 5.0f, 0.4f, 0.4f), _away);
				if (in.change > 0.0f) p = Mix(p, Cramp(in, s), in.change);
				const float lag = in.form == Form::kHuman ? std::min(1.0f, in.change) : 1.0f;
				p.at.x += _lagX * (s ? -1.0f : 1.0f) * lag;
				p.at.z += _lagZ * lag;
				out[s] = Join(s, now, p, dt);
			}
		}

	private:

		Pose Join(int s, int what, const Pose& want, float dt)
		{
			auto& j = _join[s];
			if (!j.any) {
				j.any = true;
				j.what = what;
				j.shown = want;
				return want;
			}
			if (what != j.what) {
				j.what = what;
				j.at = j.shown.at - want.at;
				j.turn = ToVector(Mul(j.shown.hand, Conj(want.hand)));
				j.rest = { j.shown.elbow - want.elbow, j.shown.curl - want.curl, j.shown.spread - want.spread };
				j.atSpeed = j.speed;
				j.turnSpeed = {};
				j.restSpeed = {};
			}
			constexpr float kFast = 24.0f;
			const auto run = [dt](V3& x, V3& v) {
				const float e = std::exp(-kFast * dt);
				const V3 n = v + x * kFast;
				x = (x + n * dt) * e;
				v = (n - (x * (1.0f / e)) * kFast) * e;
			};
			run(j.at, j.atSpeed);
			run(j.turn, j.turnSpeed);
			run(j.rest, j.restSpeed);
			Pose p = want;
			p.at = p.at + j.at;
			p.hand = Norm(Mul(FromVector(j.turn), p.hand));
			p.elbow += j.rest.x;
			p.curl += j.rest.y;
			p.spread += j.rest.z;
			if (dt > 1e-4f) {
				j.speed = (p.at - j.shown.at) * (0.5f / dt);
				const float v = Len(j.speed);
				if (v > 4.0f) j.speed = j.speed * (4.0f / v);
			}
			j.shown = p;
			return p;
		}

		Pose Base(const Input& in, int s) const
		{
			const float side = s ? 0.5f : 0.0f;
			const float breath = std::sin(_clock * 2.0f * kPi / 3.6f + (s ? 0.5f : 0.0f)), slow = std::sin(_clock * 2.0f * kPi / 7.3f + (s ? 1.7f : 0.0f));
			Pose p = Neutral(in.form);

			p.at = p.at + (s ? V3{ -0.015f, 0.05f, 0.012f } : V3{ 0.015f, -0.02f, -0.006f });
			p.at.z += 0.010f * breath;
			p.at.x += 0.006f * slow;
			p.curl += 0.05f * slow;

			if (_walk > 0.002f) {
				const float a = 2.0f * kPi * (_stride + side), sw = std::sin(a), up = std::cos(a);
				const float big = 0.35f * _walk + 0.65f * _run;
				p.at.y += 0.100f * big * sw;
				p.at.z += 0.034f * big * up + 0.018f * big * std::cos(2.0f * a) - 0.02f * _run;
				p.at.x -= 0.040f * big * sw;
				p.hand = Norm(Mul(FromVector({ 0.16f * big * sw, 0.0f, 0.10f * big * sw }), p.hand));
				p.curl += 0.10f * _run;
				if (_sprint > 0.002f) {
					Pose r = Make({ 0.36f - 0.05f * sw, 0.60f + 0.19f * sw, -0.34f + 0.09f * up }, { -0.22f, 0.86f, 0.42f }, { -0.72f, 0.15f, -0.62f }, 14.0f, 0.62f, 0.4f);
					r.hand = Norm(Mul(FromVector({ 0.35f * sw, 0.0f, 0.12f * sw }), r.hand));
					p = Mix(p, r, _sprint);
				}
			}
			if (_fours > 0.002f) p = Mix(p, Leap(in.foursPhase + (s ? 0.0f : 0.06f)), _fours);
			if (_air > 0.002f) {
				const float t = in.airTime, wave = std::sin(_clock * 9.0f + (s ? 2.0f : 0.0f));
				const Pose up = Make({ 0.34f, 0.68f, -0.20f }, { -0.12f, 0.86f, 0.50f }, { -0.45f, 0.42f, -0.78f }, 22.0f, 0.40f, 0.8f);
				Pose fall = Make({ 0.52f, 0.66f, -0.17f + 0.012f * wave }, { 0.10f, 0.88f, 0.46f }, { -0.42f, 0.36f, -0.82f }, 34.0f, 0.26f, 1.0f);
				p = Mix(p, Mix(up, fall, in.rising ? Smooth(0.25f, 0.8f, t) : 1.0f), _air);
			}
			if (in.landed < 0.6f && in.landHard > 0.0f) {
				const float w = Smooth(0.0f, 0.07f, in.landed) * (1.0f - Smooth(0.14f, 0.55f, in.landed)) * in.landHard;
				p = Mix(p, Make({ 0.36f, 0.62f, -0.50f }, { -0.18f, 0.95f, -0.05f }, { -0.25f, 0.05f, -0.95f }, 24.0f, 0.22f, 1.0f), w * 0.9f);
			}
			if (_hover > 0.002f) {
				const float f = std::sin(_clock * 2.0f * kPi / 4.4f + (s ? 0.9f : 0.0f));
				Pose h = Make({ 0.45f, 0.72f, -0.32f + 0.014f * f }, { -0.16f, 0.90f, 0.38f }, { -0.70f, 0.18f, 0.12f }, 12.0f, 0.42f + 0.05f * slow, 0.85f);
				const Pose g = Make({ 0.50f, 0.58f, -0.36f + 0.012f * f }, { 0.02f, 0.96f, 0.22f }, { -0.80f, 0.12f, -0.45f }, 14.0f, 0.46f, 0.7f);
				h = Mix(h, g, _glide);
				p = Mix(p, h, _hover);
			}
			if (_swim > 0.002f) p = Mix(p, Stroke(_stroke), _swim);
			return p;
		}

		static Pose Loop(const Pose* k, const float* at, int n, float phase)
		{
			phase -= std::floor(phase);
			int i = 0;
			while (i + 1 < n && phase >= at[i + 1]) ++i;
			const auto P = [&](int q) -> const Pose& { return k[((q % n) + n) % n]; };
			const auto A = [&](int q) { return at[((q % n) + n) % n] + std::floor(static_cast<float>(q) / static_cast<float>(n)); };
			const float h = A(i + 1) - A(i), u = (phase - A(i)) / h;
			const float h00 = (1 + 2 * u) * (1 - u) * (1 - u), h10 = u * (1 - u) * (1 - u) * h, h01 = u * u * (3 - 2 * u), h11 = u * u * (u - 1) * h;
			const auto line = [&](auto get) {
				const float m0 = (get(P(i + 1)) - get(P(i - 1))) / (A(i + 1) - A(i - 1)), m1 = (get(P(i + 2)) - get(P(i))) / (A(i + 2) - A(i));
				return get(P(i)) * h00 + m0 * h10 + get(P(i + 1)) * h01 + m1 * h11;
			};
			Pose out;
			out.at = { line([](const Pose& p) { return p.at.x; }), line([](const Pose& p) { return p.at.y; }), line([](const Pose& p) { return p.at.z; }) };
			out.elbow = line([](const Pose& p) { return p.elbow; });
			out.curl = line([](const Pose& p) { return p.curl; });
			out.spread = line([](const Pose& p) { return p.spread; });
			const auto turn = [&](int q) {
				const V3 a = ToVector(Mul(P(q).hand, Conj(P(q - 1).hand))), b = ToVector(Mul(P(q + 1).hand, Conj(P(q).hand)));
				return (a + b) * (1.0f / (A(q + 1) - A(q - 1)));
			};
			const V3 full = ToVector(Mul(P(i + 1).hand, Conj(P(i).hand)));
			out.hand = Norm(Mul(FromVector(full * h01 + turn(i) * h10 + turn(i + 1) * h11), P(i).hand));
			return out;
		}

		static Pose Leap(float phase)
		{
			static const Pose k[]{
				Make({ 0.23f, 0.92f, -0.19f }, { -0.10f, 0.97f, 0.10f }, { -0.10f, 0.10f, -0.98f }, 18.0f, 0.20f, 0.9f),
				Make({ 0.26f, 0.80f, -0.44f }, { -0.08f, 0.97f, -0.12f }, { -0.08f, -0.10f, -0.98f }, 16.0f, 0.16f, 1.0f),
				Make({ 0.33f, 0.44f, -0.66f }, { -0.02f, 0.92f, -0.36f }, { -0.08f, -0.35f, -0.92f }, 14.0f, 0.35f, 0.8f),
				Make({ 0.40f, 0.20f, -0.66f }, { 0.02f, 0.62f, -0.76f }, { -0.15f, -0.72f, -0.62f }, 18.0f, 0.60f, 0.5f),
				Make({ 0.36f, 0.52f, -0.36f }, { -0.06f, 0.86f, 0.10f }, { -0.20f, -0.05f, -0.95f }, 24.0f, 0.52f, 0.5f),
			};
			static constexpr float at[]{ 0.0f, 0.22f, 0.40f, 0.56f, 0.78f };
			return Loop(k, at, 5, phase);
		}

		static Pose Stroke(float phase)
		{
			static const Pose k[]{
				Make({ 0.16f, 0.90f, -0.20f }, { -0.10f, 0.98f, 0.05f }, { 0.20f, 0.10f, -0.95f }, 20.0f, 0.18f, 0.2f),
				Make({ 0.46f, 0.74f, -0.22f }, { 0.35f, 0.90f, 0.05f }, { 0.62f, -0.25f, -0.70f }, 28.0f, 0.18f, 0.2f),
				Make({ 0.52f, 0.42f, -0.42f }, { 0.10f, 0.92f, -0.10f }, { -0.10f, -0.40f, -0.90f }, 20.0f, 0.25f, 0.2f),
				Make({ 0.24f, 0.46f, -0.44f }, { -0.18f, 0.95f, 0.10f }, { -0.30f, 0.0f, -0.92f }, 12.0f, 0.30f, 0.3f),
			};
			static constexpr float at[]{ 0.0f, 0.28f, 0.50f, 0.74f };
			return Loop(k, at, 4, phase);
		}

		Pose Howl(const Input& in, int s) const
		{
			const float t = in.bodyTime, shake = std::sin(_clock * 31.0f + (s ? 1.3f : 0.0f)) * 0.5f + std::sin(_clock * 47.0f) * 0.5f;
			const Pose in_ = Make({ 0.27f, 0.60f, -0.40f }, { -0.32f, 0.88f, 0.32f }, { -0.40f, 0.12f, -0.90f }, 14.0f, 0.80f, 0.3f);
			Pose wide = Make({ 0.50f, 0.68f, -0.21f }, { 0.02f, 0.80f, 0.60f }, { -0.82f, 0.34f, -0.36f }, 30.0f, 0.52f, 1.0f);
			const float power = Smooth(0.45f, 0.8f, t);
			wide.at.x += 0.006f * shake * power;
			wide.at.z += 0.006f * shake * power;
			wide.curl += 0.10f * shake * power;
			return Mix(Mix(Neutral(in.form), in_, Smooth(0.0f, 0.35f, t)), wide, Smooth(0.32f, 0.70f, t));
		}

		Pose Cramp(const Input& in, int s) const
		{
			const float t = in.changeTime, side = s ? 1.9f : 0.0f;
			const Pose look = Make({ 0.35f, 0.66f, -0.21f }, { -0.16f, 0.42f, 0.89f }, { -0.42f, -0.86f, 0.28f }, 14.0f, 0.42f, 1.0f);
			const Pose clench = Make({ 0.37f, 0.58f, -0.27f }, { -0.20f, 0.62f, 0.76f }, { -0.74f, -0.62f, 0.20f }, 24.0f, 0.92f, 0.5f);
			const float wave = 0.5f - 0.5f * std::cos(2.0f * kPi * t / 1.25f + (s ? 0.7f : 0.0f));
			Pose p = Mix(look, clench, Smooth(0.30f, 0.90f, wave));
			const float power = Smooth(0.15f, 1.0f, t), a = std::sin(_clock * 53.0f + side), b = std::sin(_clock * 71.0f + side * 2.3f), c = std::sin(_clock * 37.0f + side * 0.6f);
			p.at = p.at + V3{ 0.0065f * a + 0.004f * c, 0.004f * b, 0.0075f * b + 0.004f * c } * power;
			p.at.z += 0.02f * std::sin(2.0f * kPi * t / 2.1f + side);
			p.hand = Norm(Mul(FromVector(V3{ 0.050f * b, 0.030f * a, 0.045f * c } * power), p.hand));
			p.curl += 0.05f * a * power;
			return p;
		}

		Pose Burst(const Input& in, int s, const Pose& base) const
		{
			const float t = in.bodyTime, shake = std::sin(_clock * 41.0f + (s ? 1.3f : 0.0f));
			Pose wide = Make({ 0.56f, 0.66f, -0.13f }, { 0.16f, 0.66f, 0.73f }, { -0.62f, 0.72f, -0.30f }, 34.0f, 0.42f, 1.0f);
			wide.at.x += 0.005f * shake;
			wide.at.z += 0.006f * shake + (s ? 0.02f : 0.0f);
			wide.curl += 0.08f * shake;
			return Mix(base, wide, 1.0f - Smooth(0.95f, 1.80f, t));
		}

		Pose Feed(const Input&, int s) const
		{
			const float a = 2.0f * kPi * (_clock / 1.15f + (s ? 0.5f : 0.0f)), pull = std::max(0.0f, std::sin(a)), dig = std::max(0.0f, -std::sin(a));
			Pose p = Make({ 0.20f + 0.10f * pull, 0.76f - 0.20f * pull + 0.05f * dig, -0.25f + 0.09f * pull - 0.05f * dig }, { -0.20f, 0.88f, -0.30f + 0.5f * pull }, { -0.35f, -0.30f, -0.88f }, 18.0f,
				0.50f + 0.35f * pull, 0.8f - 0.4f * pull);
			return p;
		}

		Pose Stagger(const Input& in, int s) const
		{
			const float t = in.bodyTime;
			const Pose up = s ? Make({ 0.54f, 0.58f, -0.02f }, { 0.20f, 0.60f, 0.78f }, { -0.50f, 0.70f, -0.35f }, 38.0f, 0.20f, 1.0f) :
			                    Make({ 0.46f, 0.66f, -0.10f }, { 0.10f, 0.74f, 0.66f }, { -0.50f, 0.60f, -0.45f }, 32.0f, 0.24f, 1.0f);
			return Mix(Base(in, s), up, Smooth(0.0f, 0.12f, t) * (1.0f - Smooth(0.30f, 0.95f, t)));
		}

		Pose Casting(const Input& in, int s, const Pose& base) const
		{
			const float f = std::sin(_clock * 2.0f * kPi / 2.6f + (s ? 0.8f : 0.0f)), fast = std::sin(_clock * 23.0f + (s ? 1.0f : 0.0f));
			switch (in.cast[s]) {
			case Cast::kCharge:
				return Make({ 0.33f, 0.66f, -0.17f + 0.006f * f }, { -0.30f, 0.55f, 0.78f }, { -0.72f, 0.52f, -0.20f }, 24.0f, 0.52f + 0.02f * fast, 0.95f);
			case Cast::kHold:
				return Make({ 0.23f, 0.92f, -0.12f + 0.003f * fast }, { -0.16f, 0.56f, 0.80f }, { -0.22f, 0.80f, -0.56f }, 26.0f, 0.24f + 0.02f * fast, 0.95f);
			case Cast::kRelease:
				return Make({ 0.19f, 0.99f, -0.09f }, { -0.14f, 0.62f, 0.76f }, { -0.16f, 0.76f, -0.62f }, 26.0f, 0.12f, 1.0f);
			default:
				break;
			}
			Pose p = Make({ 0.38f, 0.72f, -0.27f + 0.012f * f }, { -0.20f, 0.80f, 0.55f }, { -0.72f, 0.40f, 0.10f }, 14.0f, 0.48f, 0.85f);

			p.at = p.at + (base.at - Neutral(in.form).at) * 0.4f;
			return p;
		}

		struct Joint
		{
			bool any{ false };
			int what{ 0 };
			Pose shown{};
			V3 at{}, atSpeed{}, turn{}, turnSpeed{}, rest{}, restSpeed{}, speed{};
		};
		Joint _join[2]{};
		Track _attack[2]{};
		std::uint32_t _serial{ 0 };
		float _clock{ 0.0f }, _stride{ 0.0f }, _stroke{ 0.0f };
		float _run{ 0.0f }, _walk{ 0.0f }, _sprint{ 0.0f }, _fours{ 0.0f }, _air{ 0.0f }, _swim{ 0.0f }, _hover{ 0.0f }, _glide{ 0.0f }, _away{ 0.0f };
		float _lagX{ 0.0f }, _lagZ{ 0.0f };
	};
}
