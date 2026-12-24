// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <string_view>

namespace VPC::AttackScan
{
	struct Mod
	{
		std::string_view prefix;
		bool attacksOnly;
	};
	inline constexpr Mod kMods[] = { { "mco", false }, { "adxp", false }, { "bfco", false }, { "skysa", true }, { "abr", true } };

	struct Found
	{
		std::set<std::string> holds;
		bool jumpLayer{ false };
		bool ownLayer{ false };
		bool attacks{ false };
		bool airAttack{ false };
		bool dodge{ false };
		std::string example;
	};

	inline Found Scan(std::span<const std::uint8_t> a_bytes)
	{
		Found out;
		const std::string_view text{ reinterpret_cast<const char*>(a_bytes.data()), a_bytes.size() };
		const auto same = [&](std::size_t a_at, std::string_view a_word) {
			return a_at + a_word.size() <= text.size() && std::equal(a_word.begin(), a_word.end(), text.begin() + static_cast<std::ptrdiff_t>(a_at),
				[](char a, char b) { return a == static_cast<char>(std::tolower(static_cast<unsigned char>(b))); });
		};
		for (auto at = text.find('_'); at != std::string_view::npos; at = text.find('_', at + 1)) {
			if (at >= 4 && same(at - 4, "jlha_")) {
				const auto name = text.substr(at, (std::min)(text.find('\0', at), text.size()) - at);
				if (name.ends_with("Hold_SM")) out.holds.emplace(name);
			}
			if (!out.ownLayer) out.ownLayer = at >= 3 && same(at - 3, "vpc_jumplayer");
			if (!out.jumpLayer) out.jumpLayer = out.ownLayer || (at >= 4 && same(at - 4, "root_jumpblend"));
			for (const auto& mod : kMods) {
				if (at < mod.prefix.size() || !same(at - mod.prefix.size(), mod.prefix)) continue;
				const auto start = at - mod.prefix.size();
				if (start > 0 && std::isalnum(static_cast<unsigned char>(text[start - 1]))) continue;
				auto end = at;
				while (end < text.size() && end - start < 80 && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_' || text[end] == '-' || text[end] == ' ')) ++end;
				if (!same(end, ".hkx")) continue;
				std::string name{ text.substr(start, end - start) };
				std::ranges::transform(name, name.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
				const auto has = [&](const char* a_word) { return name.find(a_word) != std::string::npos; };
				out.dodge |= has("dodge") && !has("attack");
				if (mod.attacksOnly ? has("dodge") : !has("attack")) continue;
				out.airAttack |= has("jumpattack");
				if (has("jumpattack") || has("swimattack")) continue;
				out.attacks = true;
				if (out.example.empty()) out.example = text.substr(start, end - start);
			}
		}
		return out;
	}
}
