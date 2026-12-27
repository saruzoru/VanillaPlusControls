// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include "grip_core.h"

namespace VPC::Grip
{
	void OnDataLoaded();
	void OnPreLoadGame();
	void OnSaveGame();
	void ResetState();
	void ResetKey();
	void Update(float a_dt);

	bool KeyInput(RE::PlayerCharacter* a_pc, RE::PlayerInputHandler* a_handler, RE::ButtonEvent* a_ev, bool a_meleeTap = false);

	void PressKey(RE::PlayerCharacter* a_pc, RE::INPUT_DEVICE a_device, std::uint32_t a_code);
	bool BeforeNextAttack();
	bool DrawingMelee(RE::WEAPON_STATE state);

	struct HandMove
	{
		std::uint64_t id{ 0 };
		bool left{ false };
		bool waits{ false };
		bool sprint{ false };
	};
	HandMove MeleeChange(const RE::PlayerCharacter* pc, bool drawn);
	bool ChangeWaits();

	bool IsTwoHanded();
	bool IsStaffMelee();
	bool IsTwoHandStaff();
	bool ChangesInSprint();
	const RE::TESForm* Original(const RE::TESForm* a_form);
	RE::TESForm* Original(RE::TESForm* a_form);

	struct PoseWant
	{
		GripCore::Want want{};
		bool on{ false };
	};
	PoseWant WantedPose(bool a_firstPerson);
	void NotePose(const GripCore::Got& a_got, bool a_firstPerson);
}
