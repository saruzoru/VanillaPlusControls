// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace VPC::Afterimage
{
	inline float StrandLayers(std::uint32_t vertices)
	{
		return std::clamp(static_cast<float>(vertices) / 4096.0f, 2.0f, 48.0f);
	}

	inline float StrandAlpha(float opacity, float layers)
	{
		return -std::expm1(std::log1p(-std::clamp(opacity, 0.0f, 0.99f)) / layers);
	}
}
