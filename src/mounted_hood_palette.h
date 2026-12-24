// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include <span>

namespace VPC::MountedHoodPalette
{
	void Install();

	void In(RE::NiSkinInstance* skin, std::span<const std::uint32_t> bones);
	void Pause(bool on);
	void Out();
}
