// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "step_core.h"

#include <string>
#include <string_view>

namespace VPC::MountedLeftSwing
{
	using namespace StepCore;

	inline Q4 Mirrored(const Q4& q) { return { q.x, -q.y, -q.z, q.w }; }

	inline std::string Partner(std::string_view name)
	{
		std::string out(name);
		for (std::size_t i = 0; i + 1 < out.size(); ++i) {
			const char before = out[i], side = out[i + 1], after = i + 2 < out.size() ? out[i + 2] : ' ';
			if (side != 'L' && side != 'R') continue;
			if (before == '[' || ((before == ' ' || before == '_') && (after == ' ' || after == '_' || after == ']'))) out[++i] = side == 'L' ? 'R' : 'L';
		}
		for (const auto& [a, b] : { std::pair<std::string_view, std::string_view>{ "Left", "Right" }, { "Right", "Left" } }) {
			if (const auto at = name.find(a); at != std::string_view::npos && out.compare(at, a.size(), a) == 0) {
				out.replace(at, a.size(), b);
				break;
			}
		}
		return out;
	}

	inline float OtherTime(bool left, float t)
	{
		constexpr float kLeft = 0.267f, kRight = 0.333f, kEnd = 0.933f;
		const float own = left ? kLeft : kRight, other = left ? kRight : kLeft;
		return t <= own ? t * other / own : std::min(kEnd, other + (t - own) * (kEnd - other) / (kEnd - own));
	}

	constexpr Q4 kGrip{ -0.404851f, 0.406233f, 0.579642f, 0.578866f };

	inline bool Swing(Bone* pose, const Bone* other, const Bone* rest, const std::int16_t* parent, const std::int16_t* partner, const std::uint8_t* upper, int n, int shield, int weapon,
		std::vector<Q4>& work)
	{
		work.resize(static_cast<std::size_t>(n) * 3);
		auto* theirs = work.data();
		auto* plain = theirs + n;
		auto* now = plain + n;
		for (int i = 0; i < n; ++i) {
			const int p = parent[i];
			if (p >= i) return false;
			theirs[i] = p < 0 ? other[i].q : Mul(theirs[p], other[i].q);
			plain[i] = p < 0 ? rest[i].q : Mul(plain[p], rest[i].q);
		}
		for (int i = 0; i < n; ++i) {
			const int p = parent[i], m = partner[i];
			if (p >= 0 && i == shield) {
				pose[i].q = kGrip;
			} else if (p >= 0 && upper[i] && i != weapon) {
				const Q4 to = Mul(Mul(Mirrored(theirs[m]), Conj(Mirrored(plain[m]))), plain[i]);
				pose[i].q = Norm(Mul(Conj(now[p]), to));
			}
			now[i] = p < 0 ? pose[i].q : Norm(Mul(now[p], pose[i].q));
		}
		return true;
	}
}
