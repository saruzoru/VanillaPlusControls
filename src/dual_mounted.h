// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::DualMounted
{
	void Install();
	void RegisterInput();
	void OnDataLoaded();

	void ResolveBowSprintPerks();

	bool IsLeftFistHold();
	void Update();
	void ResetHold();
	void UpdateHold(float dt);
	bool IsHoldingAttack();
	bool IsReleasingHold();

	int HoldGait();
	float HoldMoveSpeed();

	bool BowAimSprintable(RE::PlayerCharacter* a_pc);
	bool IsBowSprinting();

	void NoteSprintClipStarted();

	bool IsBowSprintCarry();

	bool BlockSprintable(RE::PlayerCharacter* a_pc);
	bool IsBlockSprinting();
	bool IsBlockSprintBash();
	bool IsReleaseSwing();
	std::int64_t GroundReleaseHit();
	bool IsGuardHeld();
	bool IsLeftSpellGuard();
	struct DualStep
	{
		int gait{ 1 };
		float angle{ 0.0f };
		float speed{ 0.0f }, full{ 0.0f };
		bool back{ false };
		bool swing{ false };
	};
	bool DualAttackStep(DualStep& out);

	bool RunAfterSwing(int& gait, int& way);
	bool IsRunAfterSwing();
	bool IsRunUnderSwing();

	bool MoveAfterBash(int& way, bool& whole);
	bool IsReleaseRun();
	bool IsSprintUnderSwing();
	bool IsSprintCover();
	void StopDrawForMove();
	int BlockSprintGuard();
	float LastGroundVelocity(float& x, float& y);
	float RunLegSpeed();
	float BlockLegSpeed();
	float BowSprintLegYaw();

	bool GetRawMoveInput(float& x, float& y);

	bool GetSneakAttackMove(std::uint8_t& outDir8, float& outSpeed, bool& outMoving);
}
