// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace VPC::LightChain
{
	inline constexpr std::array<std::string_view, 6> kFiles{
		"1hm_attackleft.hkx", "1hm_attackright.hkx",
		"1hm_walkfwdattackleft.hkx", "1hm_walkfwdattackright.hkx",
		"1hm_runfwdattackleft.hkx", "1hm_runfwdattackright.hkx"
	};

	constexpr bool Ordinary(std::string_view path, std::uint32_t original)
	{
		if (!original || !path.starts_with("animations\\1hm_")) return false;
		path.remove_prefix(sizeof("animations\\") - 1);
		for (std::size_t i = 0; i < kFiles.size(); ++i) {
			if (path == kFiles[i]) return (original & (1u << i)) != 0;
		}
		return false;
	}

	constexpr bool Continuous(float dt, float previousDt, float peak, float error)
	{
		return dt >= 0.002f && dt <= 0.05f && previousDt >= 0.002f && previousDt <= 0.05f &&
			dt <= previousDt * 2.0f && previousDt <= dt * 2.0f &&
			peak >= 0.0f && peak <= 0.06f + 9.0f * dt && error >= 0.0f && error <= 0.045f + 4.0f * dt;
	}

	inline bool Forward(float dx, float dy, float heading, float dt)
	{
		const float along = dx * std::sin(heading) + dy * std::cos(heading);
		const float side = dx * std::cos(heading) - dy * std::sin(heading);
		return along > 8.0f * dt && along < 500.0f * dt && std::abs(side) <= 0.25f * along;
	}

	constexpr bool Admit(std::uint64_t id, std::uint64_t used, float blend, bool eligible, bool wasEligible, bool freshClip)
	{
		return id && id != used && eligible && wasEligible && freshClip && blend >= 0.145f && blend <= 0.155f;
	}
}
