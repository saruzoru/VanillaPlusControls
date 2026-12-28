// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::Movement
{
	void Install();
	void NoteSitClip(const RE::hkbClipGenerator* clip, std::string_view path);
	void ForgetSitClip(const RE::hkbClipGenerator* clip);
	void OnDataLoaded();

	void SyncSoftEndForPlayer();
	void Update(float dt);
	void UpdateRunOnDraw(RE::PlayerCharacter* pc);
	void ResetState();
	void OnGamePaused();
	bool IsUphillSlowdownActive(const RE::Actor* actor);

	bool IsSprintFree(RE::PlayerCharacter* pc);
	bool IsSprintHeld();
	bool SprintTapWaits();
	float SecondsSinceJumpAsked();

	void DispatchJump(RE::PlayerCharacter* pc, RE::PlayerInputHandler* handler, RE::ButtonEvent* ev, RE::PlayerControlsData* data);
	void PressJump(RE::PlayerInputHandler* handler, RE::INPUT_DEVICE device, std::uint32_t code);
	bool IsShouting();

	void BlockSprintUntilRelease(RE::PlayerCharacter* pc);

	void EndEngineSprintForHold(RE::PlayerCharacter* pc);

	bool GetSprintJumpCarry(const RE::hkpCharacterContext& a_ctx, float& a_targetSpeed);

	bool GetSprintJumpAge(float& a_age);

	bool GetGroundSpeedScale(const RE::hkpCharacterContext& a_ctx, float& a_scale);
}
