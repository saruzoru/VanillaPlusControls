// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::BeastAttack
{
	using Pass = void (*)(RE::PlayerInputHandler*, RE::ButtonEvent*, RE::PlayerControlsData*, RE::PlayerCharacter*);

	bool OnButton(RE::PlayerInputHandler* a_self, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data, RE::PlayerCharacter* a_pc, Pass a_pass, float a_chord);

	bool HandBack(RE::PlayerInputHandler* a_self, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data, RE::PlayerCharacter* a_pc, Pass a_pass);

	bool HoldsSprint(RE::PlayerCharacter* a_pc);

	void NoteClip(const RE::hkbClipGenerator* a_clip);
	void NoteHit();
	void NoteOpen();
	void Update(float a_dt);
	void ResetState();
}
