// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::BeastCombat
{
	bool IsBeast(const RE::Actor* a_actor);
	bool HasClaws(RE::PlayerCharacter* a_pc);
	bool IsWolf(const RE::Actor* a_actor);

	RE::bhkCharacterController* OnAttackButton(RE::PlayerCharacter* a_pc, const RE::ButtonEvent* a_event, bool a_left, float a_chord);

	bool ShouldDropGraphEvent(const char* a_event);
	void NoteGraphEvent(const char* a_tag);
	void NoteClip(const char* a_clip);

	void NoteSwing(const RE::hkbClipGenerator* a_clip, const RE::hkbContext& a_context);
	float SwingDt(const RE::hkbClipGenerator* a_clip, float a_dt);
	void ForgetSwing(const RE::hkbClipGenerator* a_clip);

	class LeapPower
	{
	public:
		explicit LeapPower(RE::PlayerCharacter* a_pc, bool a_wanted = true);
		~LeapPower();
		LeapPower(const LeapPower&) = delete;
		LeapPower& operator=(const LeapPower&) = delete;

	private:
		float* speed_{ nullptr };
		float saved_{ 0.0f };
	};

	struct AirPose
	{
		float body{ 0.0f };
		float legs{ 0.0f };
		float land{ 0.0f };
		float landTime{ 0.0f };
		float time{ 0.0f };
		bool jumped{ true };
		bool wolf{ false };
	};
	bool GetAirPose(AirPose& a_out);

	const char* BusyWith(RE::PlayerCharacter* a_pc);
	bool GraphFlag(RE::PlayerCharacter* a_pc, const char* a_variable);
	bool LeaveForJump(RE::PlayerCharacter* a_pc);

	bool KnowsEvent(RE::PlayerCharacter* a_pc, const char* a_event);
	bool Do(RE::PlayerCharacter* a_pc, RE::DEFAULT_OBJECT a_action, bool a_power);
	bool EnterAir(RE::PlayerCharacter* a_pc);
	void TakeOver(bool a_on);

	void Update(float a_dt);
	void ResetState();
}
