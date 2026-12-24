// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::Water
{
	void Install(void (*fallbackFrame)());
	void RegisterInput();
	void ResetDepthInput();
	void OnDataLoaded();
	void SyncWaterCombatForms();
	void ResetWeaponState();
	void SetSwimWeaponIntent(bool drawn);

	std::string DescribeBowPlace(RE::PlayerCharacter* pc);
	void Update(float dt);

	void OnCombatInputPressed();

	void OnGameLoaded();

	bool ShouldSwallowSneak();

	int SwimVerticalInput();
	void SwimKeys(bool a_up, bool a_down);

	bool GraphSwimStopped();

	bool PlayerSwimming();

	bool TryJumpOut(RE::PlayerCharacter* pc);

	bool TryStartSurfaceHop(RE::PlayerCharacter* pc);

	bool GetSurfaceHop(float& a_phase, float& a_elapsed, float& a_duration);

	float PlayerGroundDistance(float maxDist);

	bool PlayerGroundHit(const RE::NiPoint3& at, float up, float down, float& height, RE::NiPoint3& normal);
}
