// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include "step_core.h"

#include <functional>

namespace VPC::PlayerStep
{
	bool Wanted();

	bool Rolls(RE::PlayerCharacter* pc, float dirX, float dirY);

	bool Start(RE::PlayerCharacter* pc, float dirX, float dirY, std::uint32_t generation);
	void Tick(RE::PlayerCharacter* pc, float dt);
	void Abort();
	void Reset();

	float Duration();
	float LandsAt();

	void Velocity(float& x, float& y, float& gameShare);

	bool Turn(float yaw, bool hasWanted, float wanted, bool attacking, float dt, float& next);

	bool EnemyHeading(RE::PlayerCharacter* pc, float& yaw);

	bool Running(std::uint32_t& token, float& when);
	bool PoseActive();

	int RunClipWay(const std::string& lowerName);
	void SetRunClip(int way, const std::string& path, float length);
	void NoteRunClip(int way, float localTime);

	struct PoseContext
	{
		RE::hkQsTransform* pose{ nullptr };
		std::int32_t numBones{ 0 };
		StepCore::Rig rig{};
		const std::vector<std::uint8_t>* valid{ nullptr };
		std::int16_t camControl{ -1 };
		const RE::hkQsTransform* shown{ nullptr };
		const RE::hkQsTransform* guard{ nullptr };
		std::int8_t right{ 0 }, left{ 0 };
		bool drawn{ false }, attacking{ false }, inAir{ false }, busy{ false };

		std::function<bool(const char*, float, RE::hkQsTransform*)> sample;
	};
	void ApplyPose(const PoseContext& c);
}
