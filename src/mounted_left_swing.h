// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::MountedLeftSwing
{
	void Update();
	bool Moves();
	bool Active();

	bool PutAway(RE::PlayerCharacter* pc);
	void AfterDraw(RE::PlayerCharacter* pc, bool a_draw);
}
