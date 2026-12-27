// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::MountedCasting
{
	void Install();
	bool OnButton(RE::PlayerCharacter* pc, const RE::ButtonEvent* ev, bool right, bool left);
	void Update(float dt);
	void OnGamePaused();
	void Stop();
	void Release();
	void ResetState();

	enum class Phase : std::uint8_t
	{
		kRest,
		kCharge,
		kRelease,
		kFlow
	};
	struct Arms
	{
		bool spell[2]{};
		bool staff[2]{}, self[2]{};
		Phase phase[2]{};
		bool both{ false };
		float yaw{ 0.0f }, pitch{ 0.0f };
	};
	bool GetArms(Arms& out);
	bool Casts();
}
