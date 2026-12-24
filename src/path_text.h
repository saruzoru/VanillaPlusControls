// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::PathText
{
	inline std::string Utf8(const std::filesystem::path& path)
	{
		const std::wstring& w = path.native();
		std::string out;
		out.reserve(w.size());
		for (std::size_t i = 0; i < w.size(); ++i) {
			std::uint32_t c = static_cast<std::uint16_t>(w[i]);
			if (c >= 0xD800 && c < 0xE000) {
				const std::uint32_t next = i + 1 < w.size() ? static_cast<std::uint16_t>(w[i + 1]) : 0u;
				if (c < 0xDC00 && next >= 0xDC00 && next < 0xE000) {
					c = 0x10000 + ((c - 0xD800) << 10) + (next - 0xDC00);
					++i;
				} else {
					c = 0xFFFD;
				}
			}
			if (c < 0x80) {
				out.push_back(static_cast<char>(c));
			} else if (c < 0x800) {
				out.push_back(static_cast<char>(0xC0 | c >> 6));
				out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
			} else if (c < 0x10000) {
				out.push_back(static_cast<char>(0xE0 | c >> 12));
				out.push_back(static_cast<char>(0x80 | (c >> 6 & 0x3F)));
				out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
			} else {
				out.push_back(static_cast<char>(0xF0 | c >> 18));
				out.push_back(static_cast<char>(0x80 | (c >> 12 & 0x3F)));
				out.push_back(static_cast<char>(0x80 | (c >> 6 & 0x3F)));
				out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
			}
		}
		return out;
	}

	inline std::filesystem::path FromUtf8(std::string_view s)
	{
		std::wstring out;
		out.reserve(s.size());
		for (std::size_t i = 0; i < s.size();) {
			const auto b = static_cast<unsigned char>(s[i++]);
			const int more = b < 0x80 ? 0 : (b & 0xE0) == 0xC0 ? 1 : (b & 0xF0) == 0xE0 ? 2 : (b & 0xF8) == 0xF0 ? 3 : -1;
			std::uint32_t c = more == 0 ? b : more == 1 ? b & 0x1Fu : more == 2 ? b & 0x0Fu : more == 3 ? b & 0x07u : 0xFFFDu;
			for (int k = 0; k < more; ++k) {
				if (i >= s.size() || (static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
					c = 0xFFFD;
					break;
				}
				c = c << 6 | (static_cast<unsigned char>(s[i++]) & 0x3F);
			}
			if (c > 0x10FFFF) c = 0xFFFD;
			if (c >= 0x10000) {
				out.push_back(static_cast<wchar_t>(0xD800 + ((c - 0x10000) >> 10)));
				out.push_back(static_cast<wchar_t>(0xDC00 + ((c - 0x10000) & 0x3FF)));
			} else {
				out.push_back(static_cast<wchar_t>(c));
			}
		}
		return std::filesystem::path(std::move(out));
	}

	inline std::string ForGame(const std::filesystem::path& path)
	{
		try {
			return path.string();
		} catch (const std::exception&) {
			return {};
		}
	}
}
