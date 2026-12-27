// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::MountedFirstPerson
{
	void Install();
	void OnPostPostLoad();
	void OnDataLoaded();
	void Update(float dt);
	bool HeadViewAvailable();
	void ResetState();

	bool LookRay(RE::NiPoint3& eye, RE::NiPoint3& look);

	RE::NiPoint3 AimPoint(RE::PlayerCharacter* pc, const RE::NiPoint3& eye, const RE::NiPoint3& look, float start);

	const char* LeftTo();
}
