// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "plain_jumps.h"

#include "anim_packs.h"
#include "config.h"
#include "inject/behavior_inject.h"
#include "pack_order.h"
#include "offsets.h"
#include "path_text.h"

#include <map>

namespace VPC::PlainJumps
{
	namespace
	{
		std::atomic_bool g_animations{ true };
		std::atomic_bool g_paragliding{ false };
		std::atomic_bool g_glideWatch{ false }, g_glideRequested{ false };
		std::atomic<std::uint32_t> g_glideSerial{ 0 };
		std::atomic_bool g_foreignJump{ false };
		std::atomic<std::int64_t> g_jumpClipAt{ 0 };
		std::atomic<std::int64_t> g_landClipAt{ 0 };

		constexpr const char* kList = "Data/SKSE/Plugins/VanillaPlusControls_JumpPacks.txt";
		constexpr const char* kLanding = "meshes\\actors\\character\\animations\\mt_jumpland.hkx";
		constexpr const char* kOwnLanding = "meshes\\actors\\character\\animations\\OpenAnimationReplacer\\VPC-Land\\Land\\mt_jumpland.hkx";

		std::string Lower(std::string s)
		{
			std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return s;
		}

		std::string Generic(const std::filesystem::path& path)
		{
			auto s = PathText::Utf8(path);
			std::ranges::replace(s, '\\', '/');
			return s;
		}

		std::vector<std::string> ReadList()
		{
			std::vector<std::string> out;
			std::ifstream f(kList);
			for (std::string line; std::getline(f, line);) {
				if (!line.empty() && line.back() == '\r') line.pop_back();
				if (!line.empty()) out.push_back(line);
			}
			return out;
		}

		bool WriteList(const std::vector<std::string>& list)
		{
			std::error_code ec;
			if (list.empty()) {
				std::filesystem::remove(kList, ec);
				return !std::filesystem::exists(kList, ec);
			}
			std::ofstream f(kList, std::ios::trunc);
			for (const auto& dir : list) f << dir << '\n';
			f.close();
			return f.good();
		}

		void SwitchPacks(bool on)
		{
			std::error_code ec;
			auto list = ReadList();
			if (on) {
				if (list.empty()) {
					if (!GetConfig().logDiagnostics) return;
					for (const auto& pack : AnimPacks::List()) {
						for (const auto& dir : pack.submods) {
							if (AnimPacks::SubmodDisabled(dir) && IsJumpPack(dir)) logger::info("Jump animations: the pack {} is off (F1, Animation packs)", PathText::Utf8(dir));
						}
					}
					return;
				}
				std::vector<std::string> left;
				for (const auto& dir : list) {
					const auto path = PathText::FromUtf8(dir);
					if (std::filesystem::is_directory(path, ec) && !AnimPacks::RestoreSubmod(path)) left.push_back(dir);
				}
				WriteList(left);
				logger::info("Jump animations: on again, {} of {} animation packs turned back on", list.size() - left.size(), list.size());
				for (const auto& dir : left) logger::warn("Jump animations: {} could NOT be turned on (user.json not writable), next start tries again", dir);
				return;
			}
			if (!std::filesystem::exists("Data/SKSE/Plugins/OpenAnimationReplacer.dll", ec)) return;
			std::vector<std::string> now;
			for (const auto& pack : AnimPacks::List()) {
				for (const auto& dir : pack.submods) {
					if (IsJumpPack(dir) && !AnimPacks::SubmodDisabled(dir)) now.push_back(Generic(dir));
				}
			}
			if (now.empty()) {
				logger::info("Jump animations: no jump pack left to turn off for Open Animation Replacer, {} turned off before", list.size());
				return;
			}

			auto all = list;
			for (const auto& dir : now) {
				if (std::ranges::find(all, dir) == all.end()) all.push_back(dir);
			}
			if (!WriteList(all)) {
				WriteList(list);
				logger::warn("Jump animations: {} could not be written, the animation packs stay on (turn them off on the Animation packs page)", kList);
				return;
			}
			std::size_t failed = 0;
			for (const auto& dir : now) {
				if (AnimPacks::SetSubmodDisabled(PathText::FromUtf8(dir), true)) continue;
				++failed;
				if (std::ranges::find(list, dir) == list.end()) std::erase(all, dir);
			}
			if (failed) WriteList(all);
			logger::info("Jump animations: {} jump packs turned off for Open Animation Replacer now, {} in all{}", now.size() - failed, all.size(),
				failed ? fmt::format(", {} could NOT be written (turn them off on the Animation packs page)", failed) : std::string());
		}

		bool Lz4Block(const std::uint8_t* in, std::size_t n, std::vector<std::uint8_t>& out, std::size_t most)
		{
			std::size_t p = 0;
			const auto length = [&](std::size_t v) {
				if (v != 15) return v;
				for (std::uint8_t b = 255; b == 255 && p < n;) v += b = in[p++];
				return v;
			};
			while (p < n) {
				const auto token = in[p++];
				const auto literals = length(token >> 4);
				if (literals > n - p || out.size() + literals > most) return false;
				out.insert(out.end(), in + p, in + p + literals);
				p += literals;
				if (p >= n) return p == n;
				if (n - p < 2) return false;
				const std::size_t back = in[p] | in[p + 1] << 8;
				p += 2;
				const auto count = length(token & 15) + 4;
				if (back == 0 || back > out.size() || out.size() + count > most) return false;
				for (std::size_t i = 0, from = out.size() - back; i < count; ++i) out.push_back(out[from + i]);
			}
			return true;
		}

		bool Lz4Frame(const std::vector<std::uint8_t>& in, std::vector<std::uint8_t>& out)
		{
			const auto u32 = [&](std::size_t at) {
				std::uint32_t v = 0;
				std::memcpy(&v, in.data() + at, 4);
				return v;
			};
			if (in.size() < 15) return false;
			const std::size_t size = u32(0);
			if (size == 0 || size > 0x1000000 || u32(4) != 0x184D2204) return false;
			const auto flags = in[8];
			std::size_t p = 4 + 7 + (flags & 0x08 ? 8 : 0) + (flags & 0x01 ? 4 : 0);
			while (p + 4 <= in.size()) {
				const auto head = u32(p);
				p += 4;
				if (head == 0) break;
				const std::size_t n = head & 0x7FFFFFFF;
				if (n > in.size() - p) return false;
				if (head & 0x80000000) out.insert(out.end(), in.begin() + p, in.begin() + p + n);
				else if (!Lz4Block(in.data() + p, n, out, size)) return false;
				p += n + (flags & 0x10 ? 4 : 0);
			}
			return out.size() == size;
		}

		struct BsaFile
		{
			std::string name;
			std::uint32_t nameIndex, size, offset;
		};

		std::uint64_t FolderHash(std::string_view s)
		{
			if (s.empty()) return 0;
			const auto n = s.size();
			const auto at = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(s[i])); };
			std::uint32_t low = at(n - 1) | (n > 2 ? at(n - 2) << 8 : 0) | static_cast<std::uint32_t>(n) << 16 | at(0) << 24, high = 0;
			for (std::size_t i = 1; i + 2 < n; ++i) high = high * 0x1003F + at(i);
			return static_cast<std::uint64_t>(high) << 32 | low;
		}

		bool ReadBsaFolders(std::ifstream& f, std::uint32_t (&h)[9], const std::vector<std::string>& folders, std::vector<std::vector<BsaFile>>& files)
		{
			files.assign(folders.size(), {});
			if (!f.read(reinterpret_cast<char*>(h), sizeof(h)) || h[0] != 0x00415342 || h[1] != 105 || (h[3] & 3) != 3 || h[4] > 100000 || h[5] > 1000000) return false;
			std::vector<std::uint32_t> rec(static_cast<std::size_t>(h[4]) * 6);
			if (rec.empty() || !f.read(reinterpret_cast<char*>(rec.data()), static_cast<std::streamsize>(rec.size() * 4))) return false;
			std::vector<std::uint64_t> want;
			for (const auto& folder : folders) want.push_back(FolderHash(folder));
			bool there = false;
			for (std::size_t i = 0; i < rec.size() && !there; i += 6) {
				there = std::ranges::find(want, static_cast<std::uint64_t>(rec[i + 1]) << 32 | rec[i]) != want.end();
			}
			if (!there) return false;
			std::uint32_t index = 0;
			std::vector<std::pair<std::size_t, std::size_t>> order;
			for (std::size_t i = 0; i < rec.size(); i += 6) {
				const int len = f.get();
				if (len <= 0) return false;
				std::string dir(static_cast<std::size_t>(len), '\0');
				if (!f.read(dir.data(), len)) return false;
				dir.pop_back();
				const auto here = static_cast<std::size_t>(std::ranges::find(folders, Lower(dir)) - folders.begin());
				const std::uint32_t count = rec[i + 2];
				if (here == folders.size()) {
					if (count > h[5] || !f.seekg(static_cast<std::streamoff>(count) * 16, std::ios::cur)) return false;
					index += count;
					continue;
				}
				for (std::uint32_t k = 0; k < count; ++k, ++index) {
					std::uint32_t one[4]{};
					if (!f.read(reinterpret_cast<char*>(one), sizeof(one))) return false;
					order.emplace_back(here, files[here].size());
					files[here].push_back({ {}, index, one[2], one[3] });
				}
			}
			std::uint32_t at = 0;
			std::string text;
			for (const auto& [folder, file] : order) {
				for (; at <= files[folder][file].nameIndex; ++at) {
					if (!std::getline(f, text, '\0')) return false;
				}
				files[folder][file].name = Lower(text);
			}
			return true;
		}

		struct BsaList
		{
			std::uint32_t archiveFlags{ 0 };
			std::vector<BsaFile> files;
		};
		std::map<std::string, BsaList> g_bsa;

		const BsaList* ListOf(const std::filesystem::path& bsa, std::string_view folder)
		{
			const auto key = PathText::Utf8(bsa) + "|" + std::string(folder);
			auto known = g_bsa.find(key);
			if (known == g_bsa.end()) {
				std::ifstream f(bsa, std::ios::binary);
				std::uint32_t h[9]{};
				std::vector<std::vector<BsaFile>> list;
				if (!ReadBsaFolders(f, h, { std::string(folder) }, list)) list.assign(1, {});
				known = g_bsa.emplace(key, BsaList{ h[3], std::move(list[0]) }).first;
			}
			return &known->second;
		}

		std::uint32_t ReadBsaFile(const std::filesystem::path& bsa, std::string_view folder, std::string_view name, std::vector<std::uint8_t>* out)
		{
			const auto* list = ListOf(bsa, folder);
			const auto known = std::ranges::find(list->files, name, &BsaFile::name);
			if (known == list->files.end()) return 0;
			std::size_t size = known->size & 0x3FFFFFFF;
			const bool packed = ((list->archiveFlags & 4) != 0) != ((known->size & 0x40000000) != 0);
			if (size == 0 || size > 0x1000000) return 0;
			std::ifstream f(bsa, std::ios::binary);
			f.seekg(known->offset);
			if (list->archiveFlags & 0x100) {
				const int len = f.get();
				if (len < 0 || !f.seekg(len, std::ios::cur) || size <= static_cast<std::size_t>(len) + 1) return 0;
				size -= static_cast<std::size_t>(len) + 1;
			}
			if (!out) {
				auto whole = static_cast<std::uint32_t>(size);
				return !packed || f.read(reinterpret_cast<char*>(&whole), 4) ? whole : 0;
			}
			std::vector<std::uint8_t> raw(size);
			if (!f.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(size))) return 0;
			if (packed) {
				out->clear();
				if (!Lz4Frame(raw, *out)) return 0;
			} else {
				*out = std::move(raw);
			}
			return static_cast<std::uint32_t>(out->size());
		}

		const std::filesystem::path kGameArchive = "Data/Skyrim - Animations.bsa";
	}

	bool Animations()
	{
		return g_animations.load(std::memory_order_relaxed);
	}

	bool Paragliding()
	{
		return g_paragliding.load(std::memory_order_relaxed);
	}

	std::uint32_t GlideSerial()
	{
		return g_glideSerial.load(std::memory_order_relaxed);
	}

	void EndGlide()
	{
		g_glideWatch.store(false);
		g_glideRequested.store(false);
		g_paragliding.store(false);
	}

	void NoteParagliderEvent(const char* event, bool accepted)
	{
		if (!accepted || !event) return;
		if (_stricmp(event, "StartPara") == 0) {
			g_glideRequested.store(true);
			g_glideWatch.store(true);
		} else if (_stricmp(event, "EndPara") == 0) {
			g_glideRequested.store(false);
		}
	}

	void UpdateGlide()
	{
		if (!g_glideWatch.load()) return;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !Offsets::InMidair(pc)) {
			EndGlide();
			return;
		}
		bool active = false;
		if (!pc->GetGraphVariableBool("bParaGliding", active)) active = g_glideRequested.load();
		const bool was = g_paragliding.exchange(active);
		if (active && !was) g_glideSerial.fetch_add(1);
	}

	bool Shown()
	{
		return Animations() && !g_foreignJump.load(std::memory_order_relaxed) && !Paragliding();
	}

	bool NoteClip(std::string_view clip, bool foreign)
	{
		const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
		const bool land = clip.find("jumpland") != std::string_view::npos;
		if (land) g_landClipAt = now;
		else if (clip.find("jumpfall") != std::string_view::npos && std::chrono::steady_clock::duration(now - g_landClipAt.load()) < std::chrono::milliseconds(100)) return false;
		const auto before = g_jumpClipAt.exchange(now);
		const auto gap = std::chrono::steady_clock::duration(now - before);
		const bool takeOff = !land && clip.find("jumpfall") == std::string_view::npos;
		const bool fresh = land || gap > std::chrono::milliseconds(takeOff ? 100 : 1500);
		const bool value = foreign || (!fresh && g_foreignJump.load());
		return g_foreignJump.exchange(value) != value && Animations() && (value || !land);
	}

	bool GameFile(std::string_view folder, std::string_view name, std::vector<std::uint8_t>& out)
	{
		return ReadBsaFile(kGameArchive, folder, name, &out) != 0;
	}

	std::uint32_t GameFileSize(std::string_view folder, std::string_view name)
	{
		return ReadBsaFile(kGameArchive, folder, name, nullptr);
	}

	bool ArchiveFile(const std::filesystem::path& bsa, std::string_view folder, std::string_view name, std::vector<std::uint8_t>& out)
	{
		return ReadBsaFile(bsa, folder, name, &out) != 0;
	}

	std::uint32_t ArchiveFileSize(const std::filesystem::path& bsa, std::string_view folder, std::string_view name)
	{
		return ReadBsaFile(bsa, folder, name, nullptr);
	}

	bool ArchiveFiles(const std::filesystem::path& bsa, const std::vector<std::string>& folders, std::vector<std::vector<std::string>>& out)
	{
		out.assign(folders.size(), {});
		std::ifstream f(bsa, std::ios::binary);
		std::uint32_t h[9]{};
		std::vector<std::vector<BsaFile>> files;
		if (!ReadBsaFolders(f, h, folders, files)) return false;
		for (std::size_t i = 0; i < folders.size(); ++i) {
			for (const auto& file : files[i]) out[i].push_back(file.name);
			g_bsa[PathText::Utf8(bsa) + "|" + folders[i]] = { h[3], std::move(files[i]) };
		}
		return true;
	}

	bool IsJumpPack(const std::filesystem::path& submod)
	{
		std::error_code ec, ignore;
		bool any = false;
		for (std::filesystem::recursive_directory_iterator it(submod, ec), end; !ec && it != end; it.increment(ec)) {
			if (!it->is_regular_file(ignore)) continue;
			const auto name = Lower(PathText::Utf8(it->path().filename()));
			if (!name.ends_with(".hkx")) continue;
			if (!name.starts_with("mt_jump")) return false;
			any = true;
		}
		return any;
	}

	void Latch()
	{
		const auto& cfg = GetConfig();
		const auto& other = PackOrder::JumpPack();
		g_animations = (cfg.jumpAnimations && other.empty()) || !cfg.enabled;
		if (!Animations()) {
			logger::info("Jump animations: off, jumps, falls and landings are left to {}", cfg.jumpAnimations ? other + " (F1, Animation packs: \"This mod first\" and a restart bring VPC's back)" : "the game or another mod");
		}
		try {
			SwitchPacks(Animations());
		} catch (const std::exception& e) {
			logger::error("Jump animations: the animation packs could not be switched ({})", e.what());
		}
	}

	void OnDataLoaded()
	{
		if (Animations()) return;
		try {
			std::vector<std::uint8_t> now, own, game;
			if (PackOrder::Served(kLanding)) return;
			if (!Inject::ReadFile(kLanding, now) || !Inject::ReadFile(kOwnLanding, own)) {
				logger::info("Jump animations: landing clip left as it is (VPC's landing pack not found)");
			} else if (now != own) {
				logger::info("Jump animations: the landing clip in use is not VPC's, left alone");
			} else if (!GameFile("meshes\\actors\\character\\animations", "mt_jumpland.hkx", game)) {
				logger::warn("Jump animations: the game's landing clip could not be read, VPC's stays where no other mod has one");
			} else {
				const bool ok = Inject::ServeFile(kLanding, std::move(game));
				logger::info("Jump animations: landing clip {}", ok ? "of the game in place of VPC's" : "of VPC stays where no other mod has one (behavior injection is off)");
			}
		} catch (const std::exception& e) {
			logger::error("Jump animations: landing clip left as it is ({})", e.what());
		}
	}
}
