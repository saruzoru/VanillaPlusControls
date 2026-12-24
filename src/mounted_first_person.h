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
	void ResetState();

	struct PoseView
	{
		float yaw{ 0.0f }, pitch{ 0.0f }, view{ 0.0f };
		bool melee{ false };
		bool reins[2]{};
		bool bow{ false }, torch{ false };
	};
	bool GetPoseView(PoseView& out);

	bool LookRay(RE::NiPoint3& eye, RE::NiPoint3& look);

	RE::NiPoint3 AimPoint(RE::PlayerCharacter* pc, const RE::NiPoint3& eye, const RE::NiPoint3& look, float start);

	const char* LeftTo();
}
