// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include <algorithm>
#include <cmath>
#include <string_view>

namespace VPC::HoldClip
{
	struct VanillaClip
	{
		std::string_view file;
		float length;
	};
	inline constexpr VanillaClip kVanillaClips[] = {
		{ "1hm_attackpower", 1.3667f }, { "1hm_attackpowerfwd", 1.5f }, { "1hm_attackpowerbwd", 1.6667f }, { "1hm_attackpowerleft", 1.3333f }, { "1hm_attackpowerright", 1.1667f },
		{ "2hm_attackpower", 2.1667f }, { "2hm_attackpowerforward", 2.3333f }, { "2hm_attackpowerbwd", 2.3333f }, { "2hm_attackpowerleft", 2.3333f }, { "2hm_attackpowerright", 2.3333f },
		{ "2hw_attackpower", 2.0f }, { "2hw_attackpowerforward", 2.3333f }, { "2hw_attackpowerbwd", 2.3333f }, { "2hw_attackpowerleft", 2.3333f }, { "2hw_attackpowerright", 2.3333f },
		{ "dw1hm1hm_specialattackpower", 1.8333f }, { "dw_attackpowerknifeslashcombo", 2.3333f }, { "h2h_attackrightpowerforward", 2.1667f },
		{ "h2h_attackpowerforwardrighthand", 1.6667f }, { "h2h_attackpowerforwardlefthand", 1.6667f },
		{ "jlha_lh_attackpower", 1.3667f }, { "jlha_lh_attackpowerfwd", 1.5f }, { "jlha_lh_attackpowerbwd", 1.6667f }, { "jlha_lh_attackpowerleft", 1.1667f }, { "jlha_lh_attackpowerright", 1.3333f },
	};

	inline float VanillaLength(std::string_view a_file, bool a_firstPerson)
	{
		if (a_firstPerson && a_file == "2hm_attackpower") return 2.0f;
		for (const auto& c : kVanillaClips) {
			if (c.file == a_file) return c.length;
		}
		return 0.0f;
	}

	inline float HoldPoint(float a_hold, float a_vanilla, float a_length, float a_mark)
	{
		float at = a_hold;
		if (a_vanilla > 0.0f && a_length < a_hold + 0.35f) at = (std::min)(at, a_hold * a_length / a_vanilla);
		if (a_mark >= 0.0f) at = (std::min)(at, a_mark - 0.05f);
		return std::clamp(at, 0.05f, (std::max)(0.05f, a_length - 0.05f));
	}
}
