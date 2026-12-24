// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::BeastMoves
{
	enum class Move : std::uint8_t
	{
		kDual,
		kPower,
		kShove
	};

	struct Swap
	{
		const char* expected{ nullptr };
		const RE::BSFixedString* own{ nullptr };
		bool orGame{ false };
		bool used{ false };
	};
	inline thread_local Swap* t_swap{ nullptr };

	class IdleEvent
	{
	public:
		IdleEvent(RE::PlayerCharacter* a_pc, const RE::BSFixedString& a_event);
		~IdleEvent();
		IdleEvent(const IdleEvent&) = delete;
		IdleEvent& operator=(const IdleEvent&) = delete;

	private:
		RE::TESIdleForm* idle_{ nullptr };
		RE::BSFixedString saved_;
	};

	class Claw
	{
	public:
		Claw(RE::PlayerCharacter* a_pc, bool a_left);
		~Claw();
		Claw(const Claw&) = delete;
		Claw& operator=(const Claw&) = delete;

	private:
		Swap swap_;
		bool on_{ false };
	};
	bool ClawsAnyTime(RE::PlayerCharacter* a_pc);

	bool Ready(RE::PlayerCharacter* a_pc);
	bool CostsStamina(RE::PlayerCharacter* a_pc, Move a_move);
	bool Try(RE::PlayerCharacter* a_pc, Move a_move);
	bool Notify(bool (*a_game)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&), RE::IAnimationGraphManagerHolder* a_holder, const RE::BSFixedString& a_event);
}
