// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include <RE/Skyrim.h>
#include <REL/Relocation.h>
#include <SKSE/SKSE.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <spdlog/sinks/basic_file_sink.h>

using namespace std::literals;

namespace logger = SKSE::log;

namespace VPC
{
	inline bool IsActorMoving(const RE::ActorState* st) noexcept
	{
		if (!st) return false;
		const auto& s = st->actorState1;
		return s.movingBack || s.movingForward || s.movingLeft || s.movingRight;
	}
}

namespace VPC {
	inline std::size_t InputSlot(std::size_t flat) {
		return REL::Module::IsVR() ? flat + 2 :
			REL::VersionShift(flat, RE::PlayerInputHandler::kAE1799AddedVFuncCount, SKSE::RUNTIME_SSE_1_7_99);
	}
}
