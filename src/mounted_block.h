// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::MountedBlock
{
	void Install();
	bool OnButton(RE::PlayerCharacter* pc, const RE::ButtonEvent* ev, bool right, bool left);
	bool OnKey(RE::PlayerCharacter* pc, bool down);
	void PassedBy(const RE::ButtonEvent& ev);
	bool HasPress();
	void Update(float dt);
	void OnGamePaused();
	void Stop();
	void Release();
	void ResetState();
	bool IsUp();
	void Break();

	enum class Held : std::uint8_t
	{
		kNothing,
		kShield,
		kWeapon,
		kTwoHanded,
		kTorch,
		kStaff
	};
	struct Guard
	{
		bool up{ false };
		bool quick{ false };
		int  arm{ 1 };
		Held held{ Held::kNothing }, other{ Held::kNothing };
		float yaw{ 0.0f };
		float tip[2]{};
	};
	bool GetGuard(Guard& out);
}
