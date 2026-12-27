// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::TDMBuiltin
{
	void Install();
	void TryBindExternalTDM();
	void RegisterInput();
	void OnDataLoaded();
	void Update(float dt);
	bool BeginSneakTurn(RE::PlayerCharacter* pc, float dt);
	void OnPlayerGraphEvent(const char* tag);

	RE::ActorHandle GetCurrentTargetLock();
	bool SpellGuidancePoint(RE::NiPoint3& point);
	bool IsDirectionalActive();

	bool LockTakesWheel(RE::ButtonEvent* ev);
	float HoldForView(RE::ButtonEvent* ev);

	bool LockTurnsCamera(float& heading);
	void GetAnalogMoveVector(float& outX, float& outY);
	void ResetInputState();
	bool TurnsFreely();
	bool TurnsToInput();

	bool CorrectAttackMotion(const RE::bhkCharacterController& controller, float& x, float& y);

	bool IsPlayerAIControlled(RE::PlayerCharacter* a_pc);

	bool GetLockMarker(float& x, float& y);
}
