// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "step_core.h"

#include <iterator>
#include <string_view>
#include <vector>

namespace VPC::MountedReins
{
	using namespace StepCore;

	struct Carrier
	{
		std::string_view name;
		float at;
		float along;
		float share;
		float up;
		V3 rest;
		Q4 turn;
	};
	inline constexpr Carrier kCarriers[]{
		{ "HorseNeck4", 78.0f, 0.36f, 0.00f, 4.1f, { -0.4f, 80.9f, 130.0f }, { -0.4064f, -0.0061f, -0.0009f, 0.9137f } },
		{ "HorseNeck3", 71.0f, 0.56f, 0.30f, -1.7f, { -0.3f, 72.2f, 120.1f }, { -0.3533f, -0.0053f, -0.0001f, 0.9355f } },
		{ "HorseNeck2", 67.0f, 0.59f, 0.53f, -0.1f, { -0.2f, 64.0f, 109.8f }, { -0.3283f, -0.0044f, 0.0004f, 0.9446f } },
		{ "HorseNeck1", 43.0f, 0.93f, 1.16f, 2.1f, { -0.1f, 56.8f, 98.9f }, { -0.2886f, -0.0035f, 0.0010f, 0.9575f } },
		{ "HorseSpine4", 44.0f, 0.97f, -1.18f, -4.6f, { -0.1f, 30.8f, 103.0f }, { 0.7595f, 0.0016f, 0.0007f, -0.6505f } },
	};
	inline constexpr int kCount = static_cast<int>(std::size(kCarriers));
	inline constexpr std::string_view kJaw = "HorseJaw";
	inline constexpr V3 kJawRest{ -0.6f, 99.6f, 141.0f }, kBit{ 0.0f, 109.0f, 118.3f };
	inline constexpr Q4 kJawTurn{ 0.9332f, 0.0036f, 0.0057f, -0.3592f };

	struct Strap
	{
		float wide{ 0.0f }, high{ 0.0f };
	};
	inline Strap StrapAt(float y)
	{
		constexpr float kY[]{ 34.0f, 36.3f, 40.9f, 48.8f, 59.4f, 70.6f, 79.4f, 89.8f, 99.0f, 109.0f };
		constexpr float kZ[]{ 136.4f, 136.1f, 132.2f, 129.1f, 125.2f, 122.1f, 122.0f, 121.6f, 118.4f, 118.3f };
		constexpr float kX[]{ 3.0f, 4.4f, 11.0f, 13.6f, 15.0f, 15.4f, 15.2f, 14.2f, 10.5f, 8.0f };
		constexpr int kLast = static_cast<int>(std::size(kY)) - 1;
		if (y <= kY[0]) return { kX[0], kZ[0] };
		for (int i = 0; i < kLast; ++i) {
			if (y > kY[i + 1]) continue;
			const float t = (y - kY[i]) / (kY[i + 1] - kY[i]);
			return { std::lerp(kX[i], kX[i + 1], t), std::lerp(kZ[i], kZ[i + 1], t) };
		}
		return { kX[kLast], kZ[kLast] };
	}
	inline bool OnStrap(const V3& p)
	{
		const auto s = StrapAt(p.y);
		return p.y > 26.0f && p.y < 118.0f && std::hypot(std::max(0.0f, std::abs(p.x) - s.wide), p.z - s.high) < 8.0f;
	}

	struct Line
	{
		V3 bit{}, hands{};
		float half{ 1.5f };

		V3 At(float u) const
		{
			const float v = std::min(u, 1.0f);
			V3 p = Lerp(bit, hands, u);
			p.z -= 16.0f * v * (1.0f - v);
			return p;
		}
	};
	struct Map
	{
		V3 x{ 1.0f, 0.0f, 0.0f }, y{ 0.0f, 1.0f, 0.0f }, z{ 0.0f, 0.0f, 1.0f }, t{};

		V3 Turn(const V3& p) const { return Add(Add(Scale(x, p.x), Scale(y, p.y)), Scale(z, p.z)); }
		V3 operator()(const V3& p) const { return Add(Turn(p), t); }
	};

	inline float WideAt(const Line& line, float u) { return std::lerp(8.0f, line.half, std::min(u, 1.0f)); }
	inline Map Along(const Carrier& c, const Line& line)
	{
		const V3 d = Sub(line.At(c.along + 0.01f), line.At(c.along - 0.01f));
		const float rise = StrapAt(c.at - 3.0f).high - StrapAt(c.at + 3.0f).high;
		const Q4 tilt = AxisAngle({ 1.0f, 0.0f, 0.0f }, c.share * WrapPi(std::atan2(rise, 6.0f) - std::atan2(d.z, -d.y)));
		const auto strap = StrapAt(c.at);
		Map m{ Rot(tilt, { WideAt(line, c.along) / strap.wide, 0.0f, 0.0f }), Rot(tilt, { 0.0f, 1.0f, 0.0f }), Rot(tilt, { 0.0f, 0.0f, 1.0f }), {} };
		m.t = Sub(Add(line.At(c.along), { 0.0f, 0.0f, c.up }), m.Turn({ 0.0f, c.at, strap.high }));
		return m;
	}

	class Loop
	{
	public:
		static constexpr float kAhead = 64.0f;
		struct Point
		{
			V3 at{};
			float share[5]{};
		};

		void Clear() { *this = {}; }
		void Take(const Point& p) { if (_points.size() < 4096) _points.push_back(p); }
		bool Make()
		{
			_good = false;
			if (_points.size() < 12) return false;
			double n[8][16]{};
			_all.clear();
			for (const auto& p : _points) {
				Row r{};
				r.side = p.at.x + kMiddle < 0.0f ? -1.0f : 1.0f;
				const V3 q{ (p.at.x + kMiddle) * r.side, p.at.y, p.at.z };
				for (int i = 1; i < kRings; ++i) {
					if (Len(Sub(q, kRing[i])) < Len(Sub(q, kRing[r.ring]))) r.ring = i;
				}
				if (r.ring == 0) r.side = 1.0f;
				const auto f = Frame(kRing, r.ring);
				const V3 d = Sub(r.ring == 0 ? V3{ p.at.x + kMiddle, p.at.y, p.at.z } : q, kRing[r.ring]);
				r.off = { Dot(d, f.x), Dot(d, f.y), Dot(d, f.z) };
				const V3 h = Sub(p.at, kCenter);
				const double a[8]{ p.share[3] * h.x, p.share[3] * h.y, p.share[3] * h.z, p.share[3], p.share[4] * h.x, p.share[4] * h.y, p.share[4] * h.z, p.share[4] };
				for (int i = 0; i < 8; ++i) {
					r.a[i] = a[i];
					for (int j = 0; j < 8; ++j) n[i][j] += a[i] * a[j];
				}
				_all.push_back(r);
			}
			for (int i = 0; i < 8; ++i) {
				n[i][i] += 1e-3;
				n[i][8 + i] = 1.0;
			}
			for (int c = 0; c < 8; ++c) {
				int best = c;
				for (int i = c + 1; i < 8; ++i) {
					if (std::abs(n[i][c]) > std::abs(n[best][c])) best = i;
				}
				if (std::abs(n[best][c]) < 1e-9) return false;
				if (best != c) std::swap(n[best], n[c]);
				const double by = 1.0 / n[c][c];
				for (double& x : n[c]) x *= by;
				for (int i = 0; i < 8; ++i) {
					if (i == c) continue;
					const double k = n[i][c];
					for (int j = 0; j < 16; ++j) n[i][j] -= k * n[c][j];
				}
			}
			for (int i = 0; i < 8; ++i) {
				for (int j = 0; j < 8; ++j) _inverse[i][j] = n[i][8 + j];
			}
			_good = true;
			Map m[5];
			_good = Solve({ kBit, { 0.0f, 42.0f, 150.0f }, 13.0f }, m) < 9.0f;
			return _good;
		}

		float Solve(const Line& line, Map (&m)[5]) const
		{
			for (int k = 0; k < 3; ++k) m[k] = Along(kCarriers[k], line);
			if (!_good) return 1e9f;
			const V3 g = line.At(1.0f), e = line.At(0.80f), f = line.At(0.59f);
			const V3 to[kRings + 1]{ Add(g, { 0.0f, -3.0f, -13.5f }), Add(g, { 0.45f * line.half, -3.0f, -12.0f }), Add(g, { 0.85f * line.half, -2.0f, -7.0f }),
				Add(g, { line.half, 0.0f, 0.0f }), Add(e, { WideAt(line, 0.80f), 0.0f, 0.0f }), Add(f, { WideAt(line, 0.59f), 0.0f, 0.0f }) };
			Map frame[kRings];
			for (int i = 0; i < kRings; ++i) frame[i] = Frame(to, i);
			double b[8][3]{};
			std::vector<V3> want(_points.size());
			for (std::size_t i = 0; i < _points.size(); ++i) {
				const auto& r = _all[i];
				V3 at = Add(to[r.ring], frame[r.ring].Turn(r.off));
				const float middle = r.ring == 4 ? e.x : g.x;
				at.x = middle + (at.x - middle) * r.side;
				for (int k = 0; k < 3; ++k) at = Sub(at, Scale(m[k](_points[i].at), _points[i].share[k]));
				want[i] = at;
				for (int j = 0; j < 8; ++j) {
					b[j][0] += r.a[j] * at.x;
					b[j][1] += r.a[j] * at.y;
					b[j][2] += r.a[j] * at.z;
				}
			}
			V3 z[8];
			for (int i = 0; i < 8; ++i) {
				double s[3]{};
				for (int j = 0; j < 8; ++j) {
					for (int c = 0; c < 3; ++c) s[c] += _inverse[i][j] * b[j][c];
				}
				z[i] = { static_cast<float>(s[0]), static_cast<float>(s[1]), static_cast<float>(s[2]) };
			}
			for (int k = 0; k < 2; ++k) {
				auto& o = m[3 + k];
				o = { z[4 * k], z[4 * k + 1], z[4 * k + 2], {} };
				o.t = Sub(z[4 * k + 3], o.Turn(kCenter));
			}
			float worst = 0.0f;
			for (std::size_t i = 0; i < _points.size(); ++i) {
				V3 is{};
				for (int j = 0; j < 8; ++j) is = Add(is, Scale(z[j], static_cast<float>(_all[i].a[j])));
				worst = std::max(worst, Len(Sub(is, want[i])));
			}
			return std::isfinite(worst) ? worst : 1e9f;
		}

	private:
		static constexpr int kRings = 5;
		static constexpr float kMiddle = 0.4f;

		static constexpr V3 kRing[kRings + 1]{ { 0.0f, 35.2f, 136.7f }, { 5.6f, 36.3f, 135.5f }, { 11.1f, 41.0f, 132.1f }, { 13.7f, 48.8f, 129.1f }, { 15.0f, 59.3f, 125.2f }, { 15.6f, 70.5f, 122.0f } };
		static constexpr V3 kCenter{ 0.0f, 45.0f, 131.0f };
		struct Row
		{
			int ring{ 0 };
			float side{ 1.0f };
			V3 off{};
			double a[8]{};
		};

		static Map Frame(const V3 (&c)[kRings + 1], int i)
		{
			const V3 along = i == 0 ? V3{ 1.0f, 0.0f, 0.0f } : Unit(Sub(c[i + 1], c[i - 1]));
			const V3 out = Unit(Cross(along, std::abs(along.z) < 0.9f ? V3{ 0.0f, 0.0f, 1.0f } : V3{ 0.0f, -1.0f, 0.0f }));
			return { along, Cross(out, along), out, {} };
		}

		std::vector<Point> _points;
		std::vector<Row> _all;
		double _inverse[8][8]{};
		bool _good{ false };
	};
}
