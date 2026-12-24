// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::AttackCompat
{
	void Detect();

	void OnDataLoaded();

	void Update(bool firstPerson);

	bool OtherAttacks(bool firstPerson);
	bool OtherAttacks();

	bool HoldAside(bool firstPerson);
	bool HoldAside();

	bool SameHolds();

	bool PairTaken();

	bool PairForAll();

	bool PairTapForAll();

	bool AirAttackAside();

	bool NoAirAttack();

	bool NoHoldStates();

	bool OtherDodge();

	bool BlockStaminaMod();
	bool BlockStaminaAside();

	bool Parrying(RE::Actor* actor);

	bool ForeignThread();
	void NoteInputThread();
}
