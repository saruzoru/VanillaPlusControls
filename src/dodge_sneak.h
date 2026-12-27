// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::Dodge
{
	void Install();
	void RegisterInput();
	void OnDataLoaded();
	void Update(float dt);
	void ResetState();
	void OnGamePaused();

	bool IsDodging(const RE::Actor* actor);
	bool HasActiveIFrames(const RE::Actor* actor);
	void ReportPoseFailure(std::uint32_t generation);

	bool EndForJump(RE::Actor* actor, float& outX, float& outY);
	bool EndedForJump();

	bool TryGetPhysicsVelocity(const RE::hkpCharacterContext& ctx, float& outVx, float& outVy, float* outGameBlend = nullptr, float* outExitSpeed = nullptr);
	void NoteBlendGameSpeed(float havokSpeed);
	float BlendGameSpeed();
	void ExitPlayerSneakCleanly(RE::ButtonEvent* triggerEv, RE::PlayerControlsData* data);

	bool TriggerActorDodge(RE::Actor* actor, bool forceRoll, std::uint8_t dir8, const RE::NiPoint2* way = nullptr);

	bool SprintTapDodges(RE::PlayerCharacter* a_pc);
	void SprintTapped(RE::INPUT_DEVICE a_device, std::uint32_t a_code);
	void PressSlideKey(RE::INPUT_DEVICE a_device, std::uint32_t a_code);
	bool StepPending();

	void OnPlayerGraphEvent(std::string_view tag);
	void NotifyAttackIncomingOn(RE::Actor* target, RE::Actor* attacker);
}
