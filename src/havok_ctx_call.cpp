// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "havok_ctx_call.h"

#include <cstring>

namespace VPC::HavokCtxCall
{
	namespace
	{
		constexpr std::uint8_t kCode[] = {
			0x41, 0x56,
			0x41, 0x57,
			0x48, 0x83, 0xEC, 0x28,
			0x49, 0x89, 0xD6,
			0x49, 0x89, 0xD7,
			0x41, 0xFF, 0xD0,
			0x48, 0x83, 0xC4, 0x28,
			0x41, 0x5F,
			0x41, 0x5E,
			0xC3,
		};

		constexpr std::uint8_t kPrologSize = 8;

		constexpr std::uint8_t kUnwind[] = {
			0x01,
			kPrologSize,
			0x03,
			0x00,
			0x08, 0x42,
			0x04, 0xF0,
			0x02, 0xE0,
			0x00, 0x00,
		};

		constexpr std::size_t kPageSize = 0x1000;
		constexpr std::uint32_t kUnwindOffset = 0x20;
		constexpr std::uint32_t kTableOffset = 0x30;
		static_assert(sizeof(kCode) <= kUnwindOffset);
		static_assert(kUnwindOffset + sizeof(kUnwind) <= kTableOffset);

		using StubFn = void (*)(RE::hkbClipGenerator*, const RE::hkbContext*, ClipFn);
		std::atomic<StubFn> g_stub{ nullptr };
		std::once_flag g_once;

		void Build()
		{
			constexpr unsigned long kMemCommitReserve = 0x3000;
			constexpr unsigned long kPageReadWrite = 0x04;
			constexpr unsigned long kPageExecuteRead = 0x20;

			auto* mem = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, kPageSize, kMemCommitReserve, kPageReadWrite));
			if (!mem) {
				logger::error("Havok context call stub: no memory; clip Activate / Deactivate are called directly");
				return;
			}
			std::memset(mem, 0xCC, kUnwindOffset);
			std::memcpy(mem, kCode, sizeof(kCode));
			std::memcpy(mem + kUnwindOffset, kUnwind, sizeof(kUnwind));

			const std::uint32_t runtimeFunction[3] = { 0, static_cast<std::uint32_t>(sizeof(kCode)), kUnwindOffset };
			std::memcpy(mem + kTableOffset, runtimeFunction, sizeof(runtimeFunction));

			unsigned long oldProtect = 0;
			if (!VirtualProtect(mem, kPageSize, kPageExecuteRead, &oldProtect)) {
				logger::error("Havok context call stub: could not make it executable; clip Activate / Deactivate are called directly");
				return;
			}
			FlushInstructionCache(GetCurrentProcess(), mem, sizeof(kCode));
			const bool unwind = RtlAddFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(mem + kTableOffset), 1, reinterpret_cast<std::uint64_t>(mem)) != 0;
			g_stub.store(reinterpret_cast<StubFn>(mem), std::memory_order_release);
			logger::info("Havok context call stub ready (r14 / r15 = hkbContext for inline hooks such as Animation Motion Revolution; unwind info {})",
				unwind ? "registered" : "NOT registered");
		}
	}

	bool Install()
	{
		std::call_once(g_once, Build);
		return g_stub.load(std::memory_order_acquire) != nullptr;
	}

	void Call(ClipFn fn, RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
	{
		if (!fn) return;
		std::call_once(g_once, Build);
		if (const auto stub = g_stub.load(std::memory_order_acquire)) {
			stub(clip, &ctx, fn);
		} else {
			fn(clip, ctx);
		}
	}
}
