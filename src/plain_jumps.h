// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include <filesystem>

namespace VPC::PlainJumps
{
	void Latch();
	bool Animations();

	bool Shown();
	void NoteParagliderEvent(const char* event, bool accepted);
	bool Paragliding();
	void UpdateGlide();
	std::uint32_t GlideSerial();
	void EndGlide();
	bool NoteClip(std::string_view clip, bool foreign);
	void OnDataLoaded();

	bool IsJumpPack(const std::filesystem::path& submod);

	bool GameFile(std::string_view folder, std::string_view name, std::vector<std::uint8_t>& out);
	bool ArchiveFile(const std::filesystem::path& bsa, std::string_view folder, std::string_view name, std::vector<std::uint8_t>& out);
	bool ArchiveFiles(const std::filesystem::path& bsa, const std::vector<std::string>& folders, std::vector<std::vector<std::string>>& out);
	std::uint32_t GameFileSize(std::string_view folder, std::string_view name);
	std::uint32_t ArchiveFileSize(const std::filesystem::path& bsa, std::string_view folder, std::string_view name);
}
