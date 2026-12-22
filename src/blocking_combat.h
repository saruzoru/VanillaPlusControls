// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::Blocking
{
	void Install();
	void OnDataLoaded();
	void Update(float dt);
	void ResetStamina();
	void ResetState();

	bool ShouldDropPlayerBlockReaction(const char* a_event);

	bool GetPlayerPushback(const RE::bhkCharacterController& controller, float& addX, float& addY);

	struct BlockImpact
	{
		float strength{ 0.5f };
		float snap{ 0.05f };
		float hold{ 0.0f };
		bool stagger{ false };
	};
	bool GetRecentBlockImpact(RE::FormID a_victim, BlockImpact& a_out);

	float GetAnimFreezeScale(RE::FormID a_actor);

	void NotifyPlayerAttackCancelled();
	void ClearPlayerAttackCancel();

	float SecondsSinceAttackCancel();
	bool IsAttackCancelBraking();
}
