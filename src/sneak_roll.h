// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include "step_core.h"

#include <functional>
#include <string>
#include <string_view>

namespace VPC::SneakRoll
{
	bool Applies(RE::PlayerCharacter* pc);

	void Start(RE::PlayerCharacter* pc, float dirX, float dirY);
	void Tick(RE::PlayerCharacter* pc, float dt);
	void Abort();
	void Reset();

	float Duration();
	float OpensAt();
	float Behind();
	bool SoundsLater();
	bool SoundNow();

	void Velocity(float& x, float& y, float& gameShare, float& exitSpeed);

	bool PoseActive();

	void NoteGait(const void* clip, std::string_view lowerName, const std::string& path, float length);
	void ForgetGait(const void* clip);
	bool Watches();
	void MoveGait(const void* clip, float& localTime);
	void SeeGait(const void* clip, float localTime);

	struct PoseContext
	{
		RE::hkQsTransform* pose{ nullptr };
		std::int32_t numBones{ 0 };
		StepCore::Rig rig{};
		const std::vector<std::uint8_t>* valid{ nullptr };
		const std::vector<std::uint8_t>* all{ nullptr };
		const std::vector<std::uint8_t>* grip[2]{};
		bool holds[2]{};
		std::int8_t bow{ 0 };
		std::int16_t camControl{ -1 };
		bool busy{ false };
		bool loose{ false };
		float length{ 0.0f };

		std::function<bool(const char*, float, RE::hkQsTransform*)> sample;
	};
	void ApplyPose(const PoseContext& c);
	void ApplyEye(const PoseContext& c, std::int16_t eye, std::int16_t look);
}
