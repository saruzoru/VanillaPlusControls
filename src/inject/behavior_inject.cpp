// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "behavior_inject.h"

#include "config.h"
#include "inject/beast_graft.h"
#include "inject/graph_graft.h"
#include "offsets.h"
#include "pack_order.h"
#include "plain_jumps.h"

#include <RE/S/Stream.h>

namespace VPC::Inject
{
	namespace
	{
		using RE::BSResource::ErrorCode;
		using Bytes = std::shared_ptr<const std::vector<std::uint8_t>>;
		using RegisterPathFn = bool (*)(const char* a_path, RE::BSTSmartPointer<RE::BSResource::Stream>& a_stream);

		constexpr const char* kProbePath = "meshes\\vanillapluscontrols\\injectprobe.txt";
		constexpr std::string_view kProbeText = "VanillaPlusControls registry probe";

		class MemoryStream final : public RE::BSResource::Stream
		{
		public:
			MemoryStream(Bytes a_bytes, std::string a_name) :
				Stream(static_cast<std::uint32_t>(a_bytes->size())), _bytes(std::move(a_bytes)), _name(std::move(a_name))
			{
				if (auto* ae = GetAERuntimeData()) ae->pad0C = 0;
			}

			ErrorCode DoOpen() override
			{
				std::lock_guard lk(_lock);
				_pos = 0;
				totalSize = static_cast<std::uint32_t>(_bytes->size());
				return ErrorCode::kNone;
			}
			void DoClose() override
			{
				std::lock_guard lk(_lock);
				_pos = 0;
			}
			ErrorCode DoGetInfo(RE::BSResource::Info& a_info) override
			{
				a_info = {};
				a_info.fileSize = _bytes->size();
				return ErrorCode::kNone;
			}
			void DoClone(RE::BSTSmartPointer<RE::BSResource::Stream>& a_out) const override
			{
				a_out.reset(new MemoryStream(_bytes, _name));
			}
			ErrorCode DoRead(void* a_buffer, std::uint64_t a_toRead, std::uint64_t& a_read) const override
			{
				std::lock_guard lk(_lock);
				const std::uint64_t size = _bytes->size();
				const std::uint64_t n = (std::min)(a_toRead, size - (std::min)(_pos, size));
				if (n) std::memcpy(a_buffer, _bytes->data() + _pos, static_cast<std::size_t>(n));
				_pos += n;
				a_read = n;
				return ErrorCode::kNone;
			}
			ErrorCode DoWrite(const void*, std::uint64_t, std::uint64_t& a_written) const override
			{
				a_written = 0;
				return ErrorCode::kUnsupported;
			}
			ErrorCode DoSeek(std::uint64_t a_offset, RE::BSResource::SeekMode a_mode, std::uint64_t& a_sought) const override
			{
				std::lock_guard lk(_lock);
				const std::uint64_t size = _bytes->size();
				std::int64_t to = static_cast<std::int64_t>(a_offset);
				if (a_mode == RE::BSResource::SeekMode::kCur) to += static_cast<std::int64_t>(_pos);
				if (a_mode == RE::BSResource::SeekMode::kEnd) to += static_cast<std::int64_t>(size);
				if (to < 0) return ErrorCode::kInvalidParam;
				_pos = (std::min)(static_cast<std::uint64_t>(to), size);
				a_sought = _pos;
				return ErrorCode::kNone;
			}
			bool DoGetName(RE::BSFixedString& a_dst) const override
			{
				a_dst = _name.c_str();
				return true;
			}

			[[nodiscard]] static bool IsOurs(const RE::BSResource::Stream* a_stream)
			{
				static const MemoryStream sample(std::make_shared<const std::vector<std::uint8_t>>(1, std::uint8_t{ 0 }), {});
				return a_stream && *reinterpret_cast<void* const*>(a_stream) == *reinterpret_cast<void* const*>(&sample);
			}

		private:
			Bytes _bytes;
			std::string _name;
			mutable std::mutex _lock;
			mutable std::uint64_t _pos{ 0 };
		};

		struct Registered
		{
			RE::BSTSmartPointer<RE::BSResource::Stream> stream;
			Bytes bytes;
			std::string summary;
		};
		auto& g_registered = *new std::unordered_map<std::string, Registered>();
		bool g_installed = false;

		RegisterPathFn RegisterPath()
		{
			static const REL::Relocation<RegisterPathFn> fn{ RELOCATION_ID(68491, 69845) };
			return fn.get();
		}

		bool ReadGameFile(const char* a_path, std::vector<std::uint8_t>& a_out, bool& a_isOurs)
		{
			a_out.clear();
			a_isOurs = false;
			RE::BSResourceNiBinaryStream file(a_path);
			if (!file.good() || !file.stream) return false;
			auto* s = file.stream.get();
			a_isOurs = MemoryStream::IsOurs(s);
			const std::uint64_t total = s->totalSize;
			if (total == 0 || total > 0x4000000) return false;
			a_out.resize(static_cast<std::size_t>(total));
			std::uint64_t have = 0;
			while (have < total) {
				std::uint64_t got = 0;
				if (s->DoRead(a_out.data() + have, total - have, got) != ErrorCode::kNone || got == 0) break;
				have += got;
			}
			a_out.resize(static_cast<std::size_t>(have));
			return have == total;
		}

		void Register(const std::string& a_path, Bytes a_bytes, std::string a_summary)
		{
			Registered r;
			r.bytes = std::move(a_bytes);
			r.stream.reset(new MemoryStream(r.bytes, a_path));
			std::ignore = RegisterPath()(a_path.c_str(), r.stream);
			r.summary = std::move(a_summary);
			g_registered[a_path] = std::move(r);
		}

		bool RegisterPathLooksRight(std::string& a_why)
		{
			const auto fn = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(68491, 69845) }.address();
			const auto idGen = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(68635, 69979) }.address();
			if (!Offsets::IsInsideGameImage(fn) || !Offsets::ExecutablePage(fn, true)) {
				a_why = "the register function is not in the game's code";
				return false;
			}
			auto callsIn = [](std::uintptr_t a_from, std::size_t a_len, std::uintptr_t a_target) {
				for (std::size_t k = 0; k + 5 <= a_len; ++k) {
					if (Offsets::CallTarget(a_from + k) == a_target) return true;
				}
				return false;
			};
			if (callsIn(fn, 0x60, idGen)) return true;
			for (std::size_t k = 0; k + 5 <= 0x60; ++k) {
				const auto t = Offsets::CallTarget(fn + k);
				if (t && Offsets::IsInsideGameImage(t) && Offsets::ExecutablePage(t, true) && callsIn(t, 0x40, idGen)) return true;
			}
			a_why = "the register function does not build a resource ID from the path";
			return false;
		}

		bool ProbeRegistry(std::string& a_why)
		{
			auto bytes = std::make_shared<const std::vector<std::uint8_t>>(kProbeText.begin(), kProbeText.end());
			Register(kProbePath, bytes, "probe");
			std::vector<std::uint8_t> back;
			bool ours = false;
			if (!ReadGameFile(kProbePath, back, ours)) {
				a_why = "the probe file could not be read back";
				return false;
			}
			if (!ours || back != *bytes) {
				a_why = ours ? "the probe file came back with other bytes" : "the probe file came back from another stream";
				return false;
			}
			return true;
		}

		void InjectFile(const std::string& a_path, bool a_redo)
		{
			static std::unordered_map<std::string, std::size_t> s_seen;
			const auto t0 = std::chrono::steady_clock::now();
			std::vector<std::uint8_t> original;
			bool ours = false;
			if (!ReadGameFile(a_path.c_str(), original, ours)) {
				if (!a_redo) logger::info("Behavior injection: {} not found, left alone", a_path);
				return;
			}
			if (ours) return;
			const auto hash = std::hash<std::string_view>{}({ reinterpret_cast<const char*>(original.data()), original.size() });
			if (std::exchange(s_seen[a_path], hash) == hash && a_redo && !g_registered.contains(a_path)) return;
			GraftResult r = ApplyGrafts(a_path, original);
			const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
			if (!r.bytes) {
				logger::info("Behavior injection: {}{}: left alone - {} ({:.1f} ms)", a_path, a_redo ? " (replaced by a plugin BSA)" : "", r.summary, ms);
				g_registered.erase(a_path);
				return;
			}
			const auto before = original.size();
			const auto after = r.bytes->size();
			Register(a_path, std::make_shared<const std::vector<std::uint8_t>>(std::move(*r.bytes)), r.summary);
			{
				RE::BSResourceNiBinaryStream check(a_path.c_str());
				if (!check.good() || !MemoryStream::IsOurs(check.stream.get())) {
					logger::warn("Behavior injection: {}: the game kept its own file (registry did not take ours)", a_path);
					g_registered.erase(a_path);
					return;
				}
			}
			logger::info("Behavior injection: {}{}: {} ({} -> {} bytes, {:.1f} ms)", a_path, a_redo ? " (replaced by a plugin BSA, redone)" : "",
				r.summary, before, after, ms);
		}

		bool BeastFileFits(const std::string& a_path, bool a_say)
		{
			const auto* file = FindBeastFile(a_path);
			if (!file) return true;
			if (!file->needs.empty() && !g_registered.contains(file->needs)) {
				if (a_say) logger::info("Behavior injection: {}: left alone, the clips are not listed in {}", a_path, file->needs);
				return false;
			}
			for (const auto& clip : file->clips) {
				if (RE::BSResourceNiBinaryStream(clip.c_str()).good()) continue;
				if (a_say) logger::warn("Behavior injection: {}: left alone, {} is missing", a_path, clip);
				return false;
			}
			return true;
		}

		void EditFiles(bool a_redo)
		{
			const auto start = std::chrono::steady_clock::now();
			for (const auto& path : GraftTargets()) {
				try {
					if (BeastFileFits(path, !a_redo)) InjectFile(path, a_redo);
				} catch (const std::exception& e) {
					g_registered.erase(path);
					logger::error("Behavior injection: {}: left alone ({})", path, e.what());
				} catch (...) {
					g_registered.erase(path);
					logger::error("Behavior injection: {}: left alone (unknown error)", path);
				}
			}
			if (a_redo) return;
			logger::info("Behavior injection: {} files edited in {:.0f} ms", std::ranges::count_if(GraftTargets(), [](const auto& a_path) { return g_registered.contains(a_path); }),
				std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count());
		}

		using InitItemFn = void (*)(RE::TESIdleForm*);
		InitItemFn g_origInitItem{ nullptr };
		bool g_edited{ false };

		void HookedInitItem(RE::TESIdleForm* a_form)
		{
			if (!std::exchange(g_edited, true)) {
				EditFiles(false);
				PackOrder::OnDataLoaded();
			}
			g_origInitItem(a_form);
		}
	}

	void Install()
	{
		try {
			const auto& cfg = GetConfig();
			if (!cfg.injectBehaviors) {
				logger::info("Behavior injection: off (bInjectBehaviors=0), the behavior files load as they are");
				return;
			}
			if (REL::Module::IsVR()) {
				logger::info("Behavior injection: not on Skyrim VR (use the Graph Add-on files there)");
				return;
			}
			std::string why;
			SetGraftOptions({ .airJumps = cfg.jumpOverhaulEnabled && (cfg.maxAirJumps > 1 || GetModuleHandleW(L"BetterJumpingSE.dll")), .plainJumps = !PlainJumps::Animations(),
				.holdOverOthers = !cfg.packPowerAttacks, .plainFirstPerson = !PackOrder::JumpPack(true).empty(), .beastMoves = cfg.clawControls });
			if (!LoadGraftData(why)) {
				logger::warn("Behavior injection NOT installed: {}", why);
				return;
			}
			if (!PlainJumpsProblem().empty()) logger::warn("Jump animations: VPC's jump states stay in the graphs, the rest goes in as usual ({})", PlainJumpsProblem());
			if (!RegisterPathLooksRight(why)) {
				logger::warn("Behavior injection NOT installed: {} (this game version is not supported, use the Graph Add-on files)", why);
				return;
			}
			if (!ProbeRegistry(why)) {
				logger::warn("Behavior injection NOT installed: registry check failed ({}); the behavior files load as they are", why);
				return;
			}
			g_installed = true;
			g_origInitItem = reinterpret_cast<InitItemFn>(REL::Relocation<std::uintptr_t>{ RE::VTABLE_TESIdleForm[0] }.write_vfunc(0x13, &HookedInitItem));
			logger::info("Behavior injection: registry check passed; the behavior files are edited when the plugins are read");
		} catch (const std::exception& e) {
			logger::error("Behavior injection NOT installed: {}", e.what());
		} catch (...) {
			logger::error("Behavior injection NOT installed: unknown error");
		}
	}

	bool ReadFile(const char* a_path, std::vector<std::uint8_t>& a_out)
	{
		bool ours = false;
		return ReadGameFile(a_path, a_out, ours);
	}

	bool CanServe()
	{
		return g_installed;
	}

	bool ServeFile(const char* a_path, std::vector<std::uint8_t> a_bytes)
	{
		if (!g_installed || a_bytes.empty()) return false;
		Register(a_path, std::make_shared<const std::vector<std::uint8_t>>(std::move(a_bytes)), "served");
		RE::BSResourceNiBinaryStream check(a_path);
		if (check.good() && MemoryStream::IsOurs(check.stream.get())) return true;
		g_registered.erase(a_path);
		return false;
	}

	void OnDataLoaded()
	{
		if (!g_installed) return;
		if (!g_edited) logger::warn("Behavior injection: no idle form was set up, the files are edited now");
		EditFiles(std::exchange(g_edited, true));
	}
}
