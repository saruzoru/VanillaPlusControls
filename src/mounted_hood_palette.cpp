// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "mounted_hood_palette.h"

#include "config.h"

#include <d3d11_1.h>

namespace VPC::MountedHoodPalette
{
	namespace
	{
		constexpr std::uint32_t kRow = 16, kBone = 48, kMostBones = 80, kSize = kBone * kMostBones;
		constexpr UINT kSlots[]{ 10, 9 };

		struct Copy
		{
			ID3D11Buffer* own{ nullptr };
			const ID3D11Buffer* from{ nullptr };
			std::uint32_t offset{ 0 };
		};
		struct Mesh
		{
			RE::NiSkinInstance* skin{ nullptr };
			std::span<const std::uint32_t> bones;
			std::uint32_t frame{ 0 };
			Copy copies[2];
			bool made{ false };
		};

		struct State
		{
			std::vector<Mesh> meshes;
			std::size_t used{ 0 };
			ID3D11DeviceContext1* context{ nullptr };
			ID3D11Buffer* work{ nullptr };
			DWORD thread{ 0 };
			bool failed{ false }, paused{ false };
			int logs{ 0 };
		};
		State& S()
		{
			static State* s = new State;
			return *s;
		}

		using FnSet = void (*)(RE::NiBoneMatrixSetterI*, RE::NiSkinInstance*, RE::NiSkinPartition::Partition*, RE::NiTransform*);

		void Fail(State& s, const char* what)
		{
			s.failed = true;
			logger::warn("Mounted first person: {}, a hood that GPU SMP draws is not drawn in", what);
		}

		ID3D11Buffer* MakeBuffer(ID3D11Device* device, UINT bind)
		{
			D3D11_BUFFER_DESC desc{};
			desc.ByteWidth = kSize;
			desc.Usage = D3D11_USAGE_DEFAULT;
			desc.BindFlags = bind;
			ID3D11Buffer* buffer = nullptr;
			return SUCCEEDED(device->CreateBuffer(&desc, nullptr, &buffer)) ? buffer : nullptr;
		}

		bool Ready(State& s)
		{
			if (s.context) return true;
			auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
			auto* context = renderer ? reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context) : nullptr;
			if (!context) return false;
			ID3D11Device* device = nullptr;
			context->GetDevice(&device);
			if (!device) return false;
			s.work = MakeBuffer(device, D3D11_BIND_VERTEX_BUFFER);
			device->Release();
			if (!s.work) {
				Fail(s, "no buffer");
				return false;
			}
			if (FAILED(context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&s.context))) || !s.context) {
				s.context = nullptr;
				Fail(s, "no Direct3D 11.1");
				return false;
			}
			return true;
		}

		bool Replace(State& s, Mesh& mesh, Copy& copy, UINT slot, const void* rows, std::uint32_t rowsSize, bool made)
		{
			ID3D11Buffer* bound = nullptr;
			UINT first = 0, count = 0;
			s.context->VSGetConstantBuffers1(slot, 1, &bound, &first, &count);
			if (!bound) return false;
			bool done = false;
			D3D11_BUFFER_DESC desc{};
			bound->GetDesc(&desc);
			const std::uint32_t offset = first * kRow;

			if (bound != copy.own && desc.Usage == D3D11_USAGE_DEFAULT && offset < desc.ByteWidth) {
				const std::uint32_t size = std::min({ kSize, count * kRow, desc.ByteWidth - offset });
				if (!copy.own) {
					ID3D11Device* device = nullptr;
					s.context->GetDevice(&device);
					if (device) {
						copy.own = MakeBuffer(device, D3D11_BIND_CONSTANT_BUFFER);
						device->Release();
					}
					if (!copy.own) Fail(s, "no buffer");
				}
				if (copy.own) {
					if (!made || copy.from != bound || copy.offset != offset) {
						const D3D11_BOX part{ offset, 0, 0, offset + size, 1, 1 };
						s.context->CopySubresourceRegion(s.work, 0, 0, 0, 0, bound, 0, &part);
						const std::uint32_t most = std::min(size, rowsSize) / kBone;
						for (std::size_t k = 0; k < mesh.bones.size();) {
							const std::uint32_t from = mesh.bones[k];
							std::uint32_t to = from;
							while (k < mesh.bones.size() && mesh.bones[k] == to) ++k, ++to;
							const std::uint32_t end = std::min(to, most);
							if (from >= end) continue;
							const D3D11_BOX box{ from * kBone, 0, 0, end * kBone, 1, 1 };
							s.context->UpdateSubresource(s.work, 0, &box, static_cast<const std::uint8_t*>(rows) + from * kBone, 0, 0);
						}
						s.context->CopyResource(copy.own, s.work);
						copy.from = bound;
						copy.offset = offset;
					}
					s.context->VSSetConstantBuffers(slot, 1, &copy.own);
					done = true;
				}
			}
			bound->Release();
			return done;
		}

		void AfterSet(RE::NiSkinInstance* skin)
		{
			auto& s = S();
			if (s.used == 0 || s.failed || s.paused || !skin || ::GetCurrentThreadId() != s.thread) return;
			const auto end = s.meshes.begin() + static_cast<std::ptrdiff_t>(s.used);
			const auto mesh = std::find_if(s.meshes.begin(), end, [&](const Mesh& m) { return m.skin == skin; });
			if (mesh == end || !skin->boneMatrices || !skin->prevBoneMatrices || !Ready(s)) return;
			const auto size = static_cast<std::uint32_t>(std::min<std::uint64_t>(skin->allocatedSize, std::uint64_t{ skin->numMatrices } * kBone));
			const bool made = mesh->made && mesh->frame == skin->frameID;
			const bool now = Replace(s, *mesh, mesh->copies[0], kSlots[0], skin->boneMatrices, size, made);
			const bool before = Replace(s, *mesh, mesh->copies[1], kSlots[1], skin->prevBoneMatrices, size, made);
			if (!mesh->made && GetConfig().logDiagnostics && s.logs < 12) {
				++s.logs;
				logger::info("Mounted first person: hood mesh of {} bones, {} drawn in, matrices {}", size / kBone, mesh->bones.size(),
					now && before ? "of GPU SMP corrected" : now || before ? "of GPU SMP corrected in part" : "are the game's own");
			}
			mesh->made = true;
			mesh->frame = skin->frameID;
		}

		template <int Shader>
		struct Hook
		{
			static inline FnSet orig{ nullptr };

			static void Set(RE::NiBoneMatrixSetterI* self, RE::NiSkinInstance* skin, RE::NiSkinPartition::Partition* partition, RE::NiTransform* transform)
			{
				orig(self, skin, partition, transform);
				AfterSet(skin);
			}
			static void Put(REL::VariantID vtable)
			{
				orig = reinterpret_cast<FnSet>(REL::Relocation<std::uintptr_t>{ vtable }.write_vfunc(0x01, &Set));
			}
		};
	}

	void Install()
	{
		static bool s_done = false;
		if (s_done || REL::Module::IsVR() || !::GetModuleHandleW(L"GPUSMPPhysicsNG.dll")) return;
		s_done = true;
		Hook<0>::Put(RE::VTABLE_BSLightingShader[1]);
		Hook<1>::Put(RE::VTABLE_BSUtilityShader[1]);
		Hook<2>::Put(RE::VTABLE_BSEffectShader[1]);
		logger::info("Mounted first person: GPU SMP found, hoods it draws are drawn in too");
	}

	void In(RE::NiSkinInstance* skin, std::span<const std::uint32_t> bones)
	{
		if (!Hook<0>::orig) return;
		auto& s = S();
		s.thread = ::GetCurrentThreadId();
		if (s.used == s.meshes.size()) s.meshes.emplace_back();
		auto& mesh = s.meshes[s.used++];
		mesh.skin = skin;
		mesh.bones = bones;
		mesh.made = false;
		for (auto& copy : mesh.copies) copy.from = nullptr;
	}

	void Pause(bool on)
	{
		if (Hook<0>::orig) S().paused = on;
	}

	void Out()
	{
		if (Hook<0>::orig) S().used = 0;
	}
}
