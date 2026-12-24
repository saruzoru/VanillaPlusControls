// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::AirJump
{
	constexpr float kNone = 1000.0f;

	bool Press(RE::PlayerCharacter* pc);

	void Passed();

	bool Left(RE::PlayerCharacter* pc);

	bool Update(RE::PlayerCharacter* pc, bool inAir, float airTime);
	void Reset();

	float SecondsSince();
}
