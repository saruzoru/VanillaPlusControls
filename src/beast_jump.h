// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::BeastJump
{
	enum class Answer
	{
		kGame,
		kTaken,
		kSprint
	};

	Answer OnPress(RE::PlayerCharacter* a_pc, RE::PlayerInputHandler* a_handler, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data, bool a_sprint);

	class Open
	{
	public:
		Open(RE::PlayerCharacter* a_pc, bool a_wanted);
		~Open();
		Open(const Open&) = delete;
		Open& operator=(const Open&) = delete;

	private:
		RE::TESIdleForm* idles_[2]{};
		RE::TESConditionItem* saved_[2]{};
		RE::bhkCharacterController* ctrl_{ nullptr };
	};

	void NoteGraphEvent(const char* a_event, bool a_accepted);
	void NoteClip(const char* a_clip);
	void FrameBegins();
	void Update(float a_dt);
	void ResetState();
}
