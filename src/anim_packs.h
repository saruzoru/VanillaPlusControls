// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include "path_text.h"

#include <regex>

namespace VPC::AnimPacks
{
	inline std::string ReadText(const std::filesystem::path& p)
	{
		std::ifstream f(p, std::ios::binary);
		if (!f) return {};
		return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	}

	inline std::string_view Head(std::string_view text) { return text.substr(0, text.find('[')); }

	inline bool Whole(std::string_view text)
	{
		int depth = 0;
		bool quoted = false;
		for (std::size_t i = 0; i < text.size() && text[i] != '\0'; ++i) {
			const char c = text[i];
			if (quoted) {
				if (c == '\\') ++i;
				else if (c == '"') quoted = false;
			} else if (c == '"') {
				quoted = true;
			} else if (c == '{' || c == '[') {
				++depth;
			} else if ((c == '}' || c == ']') && --depth <= 0) {
				return depth == 0;
			}
		}
		return false;
	}

	inline bool SetAside(const std::filesystem::path& dir)
	{
		std::error_code ec;
		std::filesystem::rename(dir / "user.json", dir / "user.json.bad", ec);
		if (ec) return false;
		logger::warn("Animation packs: {}/{} had a user.json that cannot be read, set aside as user.json.bad", PathText::Utf8(dir.parent_path().filename()), PathText::Utf8(dir.filename()));
		return true;
	}

	inline std::optional<bool> DisabledIn(const std::string& text)
	{
		static const std::regex re(R"re("disabled"\s*:\s*(true|false))re");
		const std::string head(Head(text));
		std::smatch m;
		if (!std::regex_search(head, m, re)) return std::nullopt;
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

	inline std::string WithDisabled(std::string text, bool disabled)
	{
		static const std::regex re(R"re("disabled"\s*:\s*(true|false))re");
		const std::string value = disabled ? "\"disabled\": true" : "\"disabled\": false";
		const std::string head(Head(text));
		if (std::regex_search(head, re)) return std::regex_replace(head, re, value, std::regex_constants::format_first_only) + text.substr(head.size());
		const auto brace = text.find('{');
		if (brace == std::string::npos) return {};
		text.insert(brace + 1, "\n    " + value + ",");
		return text;
	}

	inline bool SetSubmodDisabled(const std::filesystem::path& dir, bool disabled)
	{
		std::error_code ec;
		const auto user = dir / "user.json", backup = dir / "user.json.vpcbak";
		std::string old = ReadText(user);
		bool cutOff = false;
		if (!Whole(old)) {
			const bool broken = !old.empty();
			old = ReadText(backup);
			cutOff = Whole(old);
			if (!cutOff) {
				old.clear();
				if (broken) SetAside(dir);
			}
		}
		const std::string text = WithDisabled(old.empty() ? ReadText(dir / "config.json") : old, disabled);
		if (text.empty()) return false;
		const auto write = [](const std::filesystem::path& p, const std::string& s) {
			std::ofstream out(p, std::ios::binary | std::ios::trunc);
			out << s;
			out.close();
			return out.good();
		};
		if (!old.empty() && !cutOff && !write(backup, old)) {
			std::filesystem::remove(backup, ec);
			return false;
		}
		if (!write(user, text)) return false;
		std::filesystem::remove(backup, ec);
		return true;
	}

	inline bool RestoreSubmod(const std::filesystem::path& dir)
	{
		std::error_code ec;
		const auto config = ReadText(dir / "config.json");
		if (!config.empty() && !std::filesystem::exists(dir / "user.json.vpcbak", ec) && !DisabledIn(config).value_or(false) &&
			ReadText(dir / "user.json") == WithDisabled(config, true) && std::filesystem::remove(dir / "user.json", ec)) return true;
		return SetSubmodDisabled(dir, false);
	}

	inline std::string_view PackLabel(std::string_view dir)
	{
		static constexpr std::pair<std::string_view, std::string_view> names[]{
			{ "vpc-dw", "Dual Wield Guard" },
			{ "vpc-fall", "Fall Pose" },
			{ "vpc-land2", "Fall To Landing" },
			{ "vpc-hw", "Her Werewolf" },
			{ "vpc-land", "Landing" },
			{ "vpc-lf", "Left Fist Power Attack" },
			{ "vpc-lh", "Left Hand Block Hits" },
			{ "vpc-run", "One-Handed Sprint" },
			{ "vpc-arm", "Relaxed Free Arm" },
			{ "vpc-torch", "Torch Sprint" },
			{ "vpc-fist", "Unarmed Guard" },
			{ "vpc-ua", "Underwater Attacks" },
			{ "vpc-uc", "Underwater Creatures" },
			{ "vpc-um", "Underwater Movement" },
			{ "vpc-getup", "Get Up" },
			{ "vpc-dw1", "Dual Wield Guard First Person" },
			{ "vpc-fall1", "Fall Pose First Person" },
			{ "vpc-lf1", "Left Fist Power Attack First Person" },
			{ "vpc-fist1", "Unarmed Guard First Person" },
			{ "vpc-um1", "Underwater Movement First Person" },
		};
		if (dir.size() <= 10) {
			for (const auto& [folder, label] : names)
				if (dir.size() == folder.size() && _strnicmp(dir.data(), folder.data(), dir.size()) == 0) return label;
		}
		constexpr std::string_view prefix = "VanillaPlusControls - ";
		if (dir.size() > prefix.size() && _strnicmp(dir.data(), prefix.data(), prefix.size()) == 0) return dir.substr(prefix.size());
		return {};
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
			for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
				const auto& pack = *it;
				std::error_code ignore, ec2;
				const std::string packName = PathText::Utf8(pack.path().filename());
				const auto shortName = PackLabel(packName);
				if (shortName.empty() || shortName == "Get Up" || !pack.is_directory(ignore)) continue;
				Pack p;
				p.label = shortName;
				p.firstPerson = fp;
				for (std::filesystem::recursive_directory_iterator e(pack.path(), ec2); !ec2 && e != std::filesystem::recursive_directory_iterator(); e.increment(ec2)) {
					if (!e->is_regular_file(ignore)) continue;
					auto fn = PathText::Utf8(e->path().filename());
					std::ranges::transform(fn, fn.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
					if (fn != "config.json") continue;
					if (ReadText(e->path()).find("\"priority\"") == std::string::npos) continue;
					p.submods.push_back(e->path().parent_path());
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
