// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::CustomKeys
{
	enum class Action : std::uint8_t { kBlock, kPowerAttack, kBothAttack, kGrip, kSlide, kSwimUp, kSwimDown, kCount };

	void RegisterInput();

	bool Set(Action a_action, RE::INPUT_DEVICE a_device);

	bool Is(Action a_action, const RE::ButtonEvent& a_ev);

	bool Gameplay();
	void Update(RE::PlayerCharacter* a_pc);
	void LetGo();

	namespace Capture
	{
		enum class State : std::uint8_t { kOff, kWaiting, kTaken, kCancelled };
		void Begin(bool a_pad);
		void Stop();

		State Poll(int& a_code);
	}
}
