// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"
#include "step_core.h"

namespace VPC::BeastArms::Model
{
	class Trees;
	struct BoneAt;
}

namespace VPC::MountedArms
{
	constexpr int kNoPart = -1, kReinsPart = 10, kReinsParts = 5;
	constexpr int kTrunkPart = 15, kTrunkParts = 3;

	int PartOf(const BeastArms::Model::BoneAt& bone);
	bool OnBack(const RE::NiAVObject* object, const RE::NiAVObject* root);
	struct Bridle
	{
		int carrier[kReinsParts]{ -1, -1, -1, -1, -1 }, jaw{ -1 };
	};
	bool FindBridle(BeastArms::Model::Trees& trees, const RE::NiSkinInstance* skin, Bridle& out);

	struct Frame
	{
		RE::NiPoint3 eye{};
		float sine{ 0.0f }, cosine{ 1.0f }, scale{ 1.0f };
		float yaw{ 0.0f }, pitch{ 0.0f }, view{ 0.0f };
		float half{ 0.839f };
		float nearest{ 15.0f };
		RE::NiPoint3 horse{}, neck{};
		float size{ 1.0f }, slope{ 0.0f };
		RE::NiPoint3 body{};
	};

	void Collect(RE::NiAVObject* root, const std::vector<RE::BSGeometry*>& skinned, RE::NiAVObject* mount, const std::vector<RE::BSGeometry*>& bridles,
		const std::unordered_set<const RE::NiAVObject*>& head);
	void Step(RE::PlayerCharacter* pc, const Frame& frame, float dt);
	void NoteShot();
	void LeftCut(const StepCore::V3& upper, const StepCore::V3& fore, const StepCore::Q4& wrist, bool release);

	bool Moves(int part);
	RE::NiTransform Moved(int part, const RE::NiTransform& world);
	RE::NiTransform MovedReins(int carrier, const RE::NiTransform& world, const RE::NiTransform& jaw);

	void In();
	void Done();
	void Forget();

	enum class Held : std::uint8_t { kNothing, kBow, kTorch };
	Held LeftHolds();
	bool OnReins(int side);
}
