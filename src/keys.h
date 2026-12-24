// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::Keys
{
	inline constexpr int kPadFirst = 266;
	inline constexpr int kPadLast = 281;

	inline int PadCode(std::uint32_t idCode)
	{
		switch (idCode) {
		case 0x0001: return 266;
		case 0x0002: return 267;
		case 0x0004: return 268;
		case 0x0008: return 269;
		case 0x0010: return 270;
		case 0x0020: return 271;
		case 0x0040: return 272;
		case 0x0080: return 273;
		case 0x0100: return 274;
		case 0x0200: return 275;
		case 0x1000: return 276;
		case 0x2000: return 277;
		case 0x4000: return 278;
		case 0x8000: return 279;
		case 0x0009: return 280;
		case 0x000A: return 281;
		default: return 0;
		}
	}

	inline int KeyCode(const RE::ButtonEvent& ev)
	{
		const auto id = ev.GetIDCode();
		switch (ev.GetDevice()) {
		case RE::INPUT_DEVICE::kKeyboard: return id > 0 && id < 256 ? static_cast<int>(id) : 0;
		case RE::INPUT_DEVICE::kMouse: return id < 10 ? 256 + static_cast<int>(id) : 0;
		case RE::INPUT_DEVICE::kGamepad: return PadCode(id);
		default: return 0;
		}
	}

	inline bool LetGo(const RE::ButtonEvent& a_ev) { return a_ev.Value() == 0.0f && a_ev.HeldDuration() >= 0.0f; }

	inline bool IsPadCode(int code) { return code >= kPadFirst && code <= kPadLast; }

	inline constexpr const char* kPadNames[] = { "None", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "Start", "Back",
		"Left stick (L3)", "Right stick (R3)", "LB", "RB", "A", "B", "X", "Y", "LT", "RT" };

	inline const char* KeyName(int code)
	{
		static constexpr struct { int code; const char* name; } kNames[] = {
			{ 1, "Esc" }, { 2, "1" }, { 3, "2" }, { 4, "3" }, { 5, "4" }, { 6, "5" }, { 7, "6" }, { 8, "7" }, { 9, "8" }, { 10, "9" },
			{ 11, "0" }, { 12, "-" }, { 13, "=" }, { 14, "Backspace" }, { 15, "Tab" }, { 16, "Q" }, { 17, "W" }, { 18, "E" }, { 19, "R" },
			{ 20, "T" }, { 21, "Y" }, { 22, "U" }, { 23, "I" }, { 24, "O" }, { 25, "P" }, { 26, "[" }, { 27, "]" }, { 28, "Enter" },
			{ 29, "Left Ctrl" }, { 30, "A" }, { 31, "S" }, { 32, "D" }, { 33, "F" }, { 34, "G" }, { 35, "H" }, { 36, "J" }, { 37, "K" },
			{ 38, "L" }, { 39, ";" }, { 40, "'" }, { 41, "`" }, { 42, "Left Shift" }, { 43, "\\" }, { 44, "Z" }, { 45, "X" }, { 46, "C" },
			{ 47, "V" }, { 48, "B" }, { 49, "N" }, { 50, "M" }, { 51, "," }, { 52, "." }, { 53, "/" }, { 54, "Right Shift" },
			{ 55, "Num *" }, { 56, "Left Alt" }, { 57, "Space" }, { 58, "Caps Lock" }, { 59, "F1" }, { 60, "F2" }, { 61, "F3" },
			{ 62, "F4" }, { 63, "F5" }, { 64, "F6" }, { 65, "F7" }, { 66, "F8" }, { 67, "F9" }, { 68, "F10" }, { 71, "Num 7" },
			{ 72, "Num 8" }, { 73, "Num 9" }, { 74, "Num -" }, { 75, "Num 4" }, { 76, "Num 5" }, { 77, "Num 6" }, { 78, "Num +" },
			{ 79, "Num 1" }, { 80, "Num 2" }, { 81, "Num 3" }, { 82, "Num 0" }, { 83, "Num ." }, { 87, "F11" }, { 88, "F12" },
			{ 156, "Num Enter" }, { 157, "Right Ctrl" }, { 181, "Num /" }, { 184, "Right Alt" }, { 199, "Home" }, { 200, "Up" },
			{ 201, "Page Up" }, { 203, "Left" }, { 205, "Right" }, { 207, "End" }, { 208, "Down" }, { 209, "Page Down" },
			{ 210, "Insert" }, { 211, "Delete" }, { 256, "Left mouse" }, { 257, "Right mouse" }, { 258, "Middle mouse" },
			{ 259, "Mouse 4" }, { 260, "Mouse 5" }, { 261, "Mouse 6" }, { 262, "Mouse 7" }, { 263, "Mouse 8" },
			{ 264, "Wheel up" }, { 265, "Wheel down" } };
		for (const auto& k : kNames) {
			if (k.code == code) return k.name;
		}
		return "";
	}

	inline const char* GameActionOn(int code)
	{
		auto* map = RE::ControlMap::GetSingleton();
		auto* ue = RE::UserEvents::GetSingleton();
		if (!map || !ue || code <= 0) return nullptr;
		RE::INPUT_DEVICE dev = RE::INPUT_DEVICE::kKeyboard;
		std::uint32_t raw = static_cast<std::uint32_t>(code);
		if (IsPadCode(code)) {
			dev = RE::INPUT_DEVICE::kGamepad;
			static constexpr std::uint32_t kMasks[] = { 0x0001, 0x0002, 0x0004, 0x0008, 0x0010, 0x0020, 0x0040, 0x0080, 0x0100, 0x0200,
				0x1000, 0x2000, 0x4000, 0x8000, 0x0009, 0x000A };
			raw = kMasks[code - kPadFirst];
		} else if (code >= 256) {
			dev = RE::INPUT_DEVICE::kMouse;
			raw = static_cast<std::uint32_t>(code - 256);
		}
		const struct { const RE::BSFixedString* ev; const char* name; } kEvents[] = {
			{ &ue->jump, "Jump" }, { &ue->sneak, "Sneak" }, { &ue->sprint, "Sprint" }, { &ue->activate, "Activate" },
			{ &ue->readyWeapon, "Ready Weapon" }, { &ue->togglePOV, "Toggle POV" }, { &ue->rightAttack, "Attack" },
			{ &ue->leftAttack, "Block" }, { &ue->shout, "Shout" }, { &ue->favorites, "Favorites" }, { &ue->tweenMenu, "Menu" },
			{ &ue->wait, "Wait" }, { &ue->journal, "Journal" }, { &ue->run, "Run" }, { &ue->toggleRun, "Toggle Run" },
			{ &ue->autoMove, "Auto Move" }, { &ue->forward, "Forward" }, { &ue->back, "Back" }, { &ue->strafeLeft, "Strafe Left" },
			{ &ue->strafeRight, "Strafe Right" }, { &ue->zoomIn, "Zoom In" }, { &ue->zoomOut, "Zoom Out" } };
		for (const auto& e : kEvents) {
			if (e.ev->c_str() && map->GetMappedKey(e.ev->c_str(), dev) == raw) return e.name;
		}
		return nullptr;
	}
}
