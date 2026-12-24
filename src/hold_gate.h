// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::HoldGate
{
	bool Enabled();

	float PowerDelay();

	float GamePowerDelay();

	void Install();

	void OnSettings();

	bool BeforeClipActivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, float& savedStart);

	bool IsSwing(const RE::hkbClipGenerator* clip);

	bool TakeStrayPose();
}
