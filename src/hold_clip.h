// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::HoldClip
{
	bool AfterActivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx);

	float FitPose(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx);
}
