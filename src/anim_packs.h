// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include <regex>

namespace VPC::AnimPacks
{
	inline std::string ReadText(const std::filesystem::path& p)
	{
		std::ifstream f(p, std::ios::binary);
		if (!f) return {};
		return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	}

	inline std::optional<bool> DisabledIn(const std::string& text)
	{
		static const std::regex re(R"re("disabled"\s*:\s*(true|false))re");
		std::smatch m;
		if (!std::regex_search(text, m, re)) return std::nullopt;
		return m[1].str() == "true";
	}

	inline bool SubmodDisabled(const std::filesystem::path& dir)
	{
		std::error_code ec;
		if (std::filesystem::exists(dir / "user.json", ec)) {
			if (const auto d = DisabledIn(ReadText(dir / "user.json"))) return *d;
		}
		return DisabledIn(ReadText(dir / "config.json")).value_or(false);
	}

	inline bool SetSubmodDisabled(const std::filesystem::path& dir, bool disabled)
	{
		std::error_code ec;
		std::string text = std::filesystem::exists(dir / "user.json", ec) ? ReadText(dir / "user.json") : std::string();
		if (text.empty()) text = ReadText(dir / "config.json");
		if (text.empty()) return false;
		static const std::regex re(R"re("disabled"\s*:\s*(true|false))re");
		const std::string value = disabled ? "\"disabled\": true" : "\"disabled\": false";
		if (std::regex_search(text, re)) {
			text = std::regex_replace(text, re, value, std::regex_constants::format_first_only);
		} else {
			const auto brace = text.find('{');
			if (brace == std::string::npos) return false;
			text.insert(brace + 1, "\n    " + value + ",");
		}
		std::ofstream out(dir / "user.json", std::ios::binary | std::ios::trunc);
		if (!out) return false;
		out << text;
		return static_cast<bool>(out);
	}

	struct Pack
	{
		std::string label;
		bool firstPerson{ false };
		std::vector<std::filesystem::path> submods;
	};

	inline std::vector<Pack> List()
	{
		std::vector<Pack> out;
		const std::pair<const char*, bool> roots[] = {
			{ "Data/meshes/actors/character/animations/OpenAnimationReplacer", false },
			{ "Data/meshes/actors/character/_1stperson/animations/OpenAnimationReplacer", true } };
		for (const auto& [root, fp] : roots) {
			std::error_code ec;
			if (!std::filesystem::is_directory(root, ec)) continue;
			for (const auto& pack : std::filesystem::directory_iterator(root, ec)) {
				if (!pack.is_directory()) continue;
				const std::string packName = pack.path().filename().string();
				if (!packName.starts_with("VanillaPlusControls")) continue;
				std::string shortName = packName.substr(std::string_view("VanillaPlusControls").size());
				if (shortName.starts_with(" - ")) shortName = shortName.substr(3);
				Pack p;
				p.label = shortName;
				p.firstPerson = fp;
				for (const auto& e : std::filesystem::recursive_directory_iterator(pack.path(), ec)) {
					if (!e.is_regular_file()) continue;
					auto fn = e.path().filename().string();
					std::ranges::transform(fn, fn.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
					if (fn != "config.json") continue;
					if (ReadText(e.path()).find("\"priority\"") == std::string::npos) continue;
					p.submods.push_back(e.path().parent_path());
				}
				if (!p.submods.empty()) out.push_back(std::move(p));
			}
		}
		std::ranges::sort(out, [](const Pack& a, const Pack& b) {
			return a.firstPerson != b.firstPerson ? !a.firstPerson : a.label < b.label;
		});
		return out;
	}
}
