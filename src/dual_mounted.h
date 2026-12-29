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
	void AfterFreeze(RE::PlayerCharacter* a_pc);
	void UpdateHold(float dt);
	std::uint64_t ChainedLight(RE::PlayerCharacter* pc, float& blend);

	void BlockKey(RE::PlayerCharacter* a_pc, bool a_down, RE::INPUT_DEVICE a_device, std::uint32_t a_code);
	void AttackKey(RE::PlayerCharacter* a_pc, bool a_both, bool a_down, RE::INPUT_DEVICE a_device, std::uint32_t a_code);

	bool MouseSwapped(const RE::ButtonEvent& a_ev);
	bool BothHandsKey();

	void SaddleGuard(RE::PlayerCharacter* a_pc, bool a_up);
	void StopSaddleBlow(RE::PlayerCharacter* a_pc);
	bool SaddleStrike(bool a_left, bool a_down, float a_held, RE::INPUT_DEVICE a_device, std::uint32_t a_code);
	bool BlockReleaseKept();
	bool IsHoldingAttack();
	bool IsChargingMelee(RE::PlayerCharacter* a_pc);
	void RebindGrip(const std::array<RE::FormID, 2>& before, const std::array<RE::FormID, 2>& after, bool left);
	void CancelMeleeTap(RE::PlayerCharacter* a_pc);
	bool BeginHeavyJump(RE::PlayerCharacter* a_pc);
	void PressReadyWeapon(RE::PlayerInputHandler* a_handler, RE::INPUT_DEVICE a_device, std::uint32_t a_code);
	bool IsReleasingHold();

	int HoldGait();
	float HoldMoveSpeed();
	bool HoldWalk(float& way);

	bool BowAimSprintable(RE::PlayerCharacter* a_pc);
	bool IsBowSprinting();

	void NoteSprintClipStarted();

	bool IsBowSprintCarry();

	bool IsBowShotOver();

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
