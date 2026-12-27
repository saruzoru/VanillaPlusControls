// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "frame_cost.h"
#include "config.h"

namespace VPC::FrameCost
{
	namespace
	{
		constexpr int kSampleEvery = 4;
		constexpr float kLogSeconds = 30.0f;
		constexpr const char* kNames[kCount] = { "main frame", "clip activate", "clip update", "clip deactivate",
			"clip generate", "graph generate", "state machine generate (final pose)" };

		std::atomic_bool g_sampling{ false };
		std::array<std::atomic<std::int64_t>, kCount> g_ns{};
		std::array<std::atomic<std::int64_t>, kCount> g_calls{};
		std::atomic<std::int64_t> g_maxFrameNs{ 0 };

		int g_frame = 0;
		int g_sampledFrames = 0;
		float g_elapsed = 0.0f;
		double g_gameDtSum = 0.0;
		int g_gameFrames = 0;
		float g_worstDt = 0.0f;
		std::int64_t g_frameNsAtSampleStart = 0;

		std::int64_t SumNs() noexcept
		{
			std::int64_t s = 0;
			for (const auto& v : g_ns) s += v.load(std::memory_order_relaxed);
			return s;
		}
	}

	bool Sampling() noexcept
	{
		return g_sampling.load(std::memory_order_relaxed);
	}

	void Add(Section a_section, std::int64_t a_ns) noexcept
	{
		if (a_section < 0 || a_section >= kCount || a_ns < 0) return;
		g_ns[a_section].fetch_add(a_ns, std::memory_order_relaxed);
		g_calls[a_section].fetch_add(1, std::memory_order_relaxed);
	}

	void OnFrame(float a_dt) noexcept
	{
		if (g_sampling.exchange(false, std::memory_order_relaxed)) {
			++g_sampledFrames;
			const auto frameNs = SumNs() - g_frameNsAtSampleStart;
			if (frameNs > g_maxFrameNs.load(std::memory_order_relaxed)) g_maxFrameNs.store(frameNs, std::memory_order_relaxed);
		}

		if (!GetConfig().logDiagnostics) return;
		g_elapsed += a_dt;
		g_gameDtSum += a_dt;
		++g_gameFrames;
		g_worstDt = (std::max)(g_worstDt, a_dt);

		if (g_elapsed >= kLogSeconds && g_sampledFrames > 0) {
			const double n = g_sampledFrames;
			std::string parts;
			double total = 0.0;
			for (int i = 0; i < kCount; ++i) {
				const double ms = g_ns[i].exchange(0, std::memory_order_relaxed) / 1e6 / n;
				const double calls = g_calls[i].exchange(0, std::memory_order_relaxed) / n;
				total += ms;
				if (calls <= 0.0) continue;
				if (!parts.empty()) parts += ", ";
				parts += fmt::format("{} {:.3f} ms ({:.0f} calls)", kNames[i], ms, calls);
			}
			const double avgFrame = g_gameFrames > 0 ? g_gameDtSum / g_gameFrames * 1000.0 : 0.0;
			logger::info("Frame cost: VPC {:.3f} ms per frame (largest {:.3f} ms) over {} sampled frames - {}; game frame {:.1f} ms avg ({:.0f} fps), worst {:.1f} ms",
				total, g_maxFrameNs.exchange(0, std::memory_order_relaxed) / 1e6, g_sampledFrames, parts, avgFrame,
				avgFrame > 0.0 ? 1000.0 / avgFrame : 0.0, g_worstDt * 1000.0f);
			g_elapsed = 0.0f;
			g_sampledFrames = 0;
			g_gameDtSum = 0.0;
			g_gameFrames = 0;
			g_worstDt = 0.0f;
		}

		if (++g_frame % kSampleEvery == 0) {
			g_frameNsAtSampleStart = SumNs();
			g_sampling.store(true, std::memory_order_relaxed);
		}
	}
}
