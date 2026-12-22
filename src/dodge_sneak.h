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

	bool IsDodging(const RE::Actor* actor);
	bool HasActiveIFrames(const RE::Actor* actor);

	bool TryGetPhysicsVelocity(const RE::hkpCharacterContext& ctx, float& outVx, float& outVy, float* outGameBlend = nullptr, float* outExitSpeed = nullptr);
	void NoteBlendGameSpeed(float havokSpeed);
	void ExitPlayerSneakCleanly(RE::ButtonEvent* triggerEv, RE::PlayerControlsData* data);
	bool TriggerActorDodge(RE::Actor* actor, bool forceRoll, std::uint8_t dir8);

	void OnPlayerGraphEvent(std::string_view tag);
	void NotifyAttackIncomingOn(RE::Actor* target, RE::Actor* attacker);
}
