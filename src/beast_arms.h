// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include "beast_arms_core.h"

namespace VPC::BeastArms::Model
{
	bool Ensure(RE::PlayerCharacter* pc, Form form);

	bool EnsureHuman(RE::PlayerCharacter* pc, bool keep);
	bool IsHuman();

	void Follow(RE::PlayerCharacter* pc);

	bool OwnPose(RE::PlayerCharacter* pc, const RE::NiTransform& view, bool drawn, Pose (&out)[2], Arm (&stand)[2]);

	bool OthersHaveArms(RE::PlayerCharacter* pc);

	bool HideHuman(RE::PlayerCharacter* pc, bool everything = false);
	void ShowHuman();

	bool Ready();
	const Rig& Worn();
	bool Fresh();

	void Place(const RE::NiTransform& view, const Arm (&arms)[2]);
	void PlaceSpellNodes(RE::PlayerCharacter* pc, const RE::NiTransform& view, const Arm (&arms)[2]);
	RE::NiAVObject* SpellNode(RE::PlayerCharacter* pc, int hand);
	void Shine(float shine, float mirror, float soft);
	void Hide();
	void Remove();

	void Tick();
}
