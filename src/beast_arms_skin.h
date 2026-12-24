// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "beast_arms_core.h"

namespace VPC::BeastArms::Model
{
	constexpr V3 kAway{ 0.0f, -14.0f, -28.0f };
	constexpr float kAwayScale = 0.0001f;

	enum Role : std::int8_t
	{
		kNoRole = -1,
		kClavicle,
		kUpper,
		kFore,
		kHand,
		kForeTwist1,
		kForeTwist2,
		kUpperTwist1,
		kUpperTwist2,
		kFinger00,
		kMagic = kFinger00 + 15,
		kRoles,
	};
	struct Where
	{
		std::int8_t side{ 0 };
		std::int8_t role{ kNoRole };
		explicit operator bool() const { return role != kNoRole; }
	};
	struct Known
	{
		std::uint32_t side[2]{ ~0u, ~0u };
		bool Has(Where w) const { return w && (side[w.side] >> w.role & 1u) != 0; }
	};

	inline Where Parse(std::string_view name)
	{
		Where w;
		if (name.size() < 7 || !name.starts_with("NPC ") || (name[4] != 'L' && name[4] != 'R') || name[5] != ' ') return w;
		w.side = name[4] == 'L' ? 1 : 0;
		name.remove_prefix(6);
		name = name.substr(0, name.find(' '));
		static constexpr std::pair<std::string_view, Role> kNames[]{ { "Clavicle", kClavicle }, { "UpperArm", kUpper }, { "Forearm", kFore }, { "Hand", kHand },
			{ "ForearmTwist1", kForeTwist1 }, { "ForearmTwist2", kForeTwist2 }, { "UpperarmTwist1", kUpperTwist1 }, { "UpperarmTwist2", kUpperTwist2 }, { "MagicNode", kMagic } };
		for (const auto& [text, role] : kNames) {
			if (name == text) {
				w.role = role;
				return w;
			}
		}
		if (name.size() == 8 && name.starts_with("Finger") && name[6] >= '0' && name[6] <= '4' && name[7] >= '0' && name[7] <= '2') {
			w.role = static_cast<std::int8_t>(kFinger00 + (name[6] - '0') * 3 + (name[7] - '0'));
		}
		return w;
	}

	inline const Xf& Of(const Arm& a, int role)
	{
		switch (role) {
		case kClavicle: return a.clavicle;
		case kUpper: return a.upper;
		case kFore: return a.fore;
		case kHand: return a.hand;
		case kForeTwist1: return a.foreTwist[0];
		case kForeTwist2: return a.foreTwist[1];
		case kUpperTwist1: return a.upperTwist[0];
		case kUpperTwist2: return a.upperTwist[1];
		case kMagic: return a.magic;
		default: return a.finger[(role - kFinger00) / 3][(role - kFinger00) % 3];
		}
	}

	inline Xf& Of(Arm& a, int role) { return const_cast<Xf&>(Of(static_cast<const Arm&>(a), role)); }

	inline Xf Back(const Xf& a)
	{
		const M3 r = a.r.T();
		return { r, r * (a.t * -1.0f) };
	}
	inline Xf From(const RE::NiTransform& n)
	{
		const auto& e = n.rotate.entry;
		return { { { e[0][0], e[1][0], e[2][0] }, { e[0][1], e[1][1], e[2][1] }, { e[0][2], e[1][2], e[2][2] } }, { n.translate.x, n.translate.y, n.translate.z } };
	}
	inline RE::NiTransform To(const Xf& x, float scale = 1.0f)
	{
		RE::NiTransform n;
		const V3* c[3]{ &x.r.x, &x.r.y, &x.r.z };
		for (int i = 0; i < 3; ++i) {
			n.rotate.entry[0][i] = c[i]->x;
			n.rotate.entry[1][i] = c[i]->y;
			n.rotate.entry[2][i] = c[i]->z;
		}
		n.translate.x = x.t.x;
		n.translate.y = x.t.y;
		n.translate.z = x.t.z;
		n.scale = scale;
		return n;
	}

	inline void Stand(RE::NiAVObject* o, const Xf& eye, Arm (&out)[2], std::uint32_t (&found)[2], int depth = 0)
	{
		if (!o || depth > 64) return;
		const auto take = [&](const char* name, const RE::NiTransform& world) {
			const auto w = name ? Parse(name) : Where{};
			if (!w || (found[w.side] >> w.role & 1u)) return;
			found[w.side] |= 1u << w.role;
			Of(out[w.side], w.role) = eye * From(world);
		};
		auto* n = o->AsNode();
		if (!n) return;
		take(o->name.c_str(), o->world);
		for (auto& c : n->GetChildren()) Stand(c.get(), eye, out, found, depth + 1);
		if (const auto* tree = netimmerse_cast<RE::BSFlattenedBoneTree*>(o)) {
			const auto& rt = tree->GetRuntimeData();
			for (std::uint32_t i = 0; rt.boneEntries && rt.numBones < 4096 && i < rt.numBones; ++i) take(rt.boneEntries[i].nodeName.c_str(), rt.boneEntries[i].world);
		}
	}

	inline bool Stand(RE::NiAVObject* root, const RE::NiTransform& view, const Rig& rig, Pose (&pose)[2], Arm (&out)[2])
	{
		std::uint32_t found[2]{};
		Stand(root, Back(From(view)), out, found);
		constexpr std::uint32_t kNeeded = 1u << kClavicle | 1u << kUpper | 1u << kFore | 1u << kHand;
		for (int s = 0; s < 2; ++s) {
			if ((found[s] & kNeeded) != kNeeded) return false;
			pose[s] = Read(rig, s, out[s].hand, out[s].fore.t);
			const Arm solved = Solve(rig, s, pose[s]);
			for (int r = 0; r < kRoles; ++r) {
				if (!(found[s] >> r & 1u)) Of(out[s], r) = Of(solved, r);
			}
		}
		return true;
	}

	struct Goes
	{
		Where to{};
		Xf rest{};
		float scale{ 1.0f };
	};

	inline bool Folded(int role) { return role == kClavicle || role == kUpper || role == kUpperTwist1 || role == kUpperTwist2; }
	inline RE::NiTransform Local(const Goes& g, const Arm (&arms)[2], bool fold = false)
	{
		if (!g.to) return To(Xf{ {}, kAway }, kAwayScale);
		const Arm& a = arms[g.to.side];
		if (fold && Folded(g.to.role)) return To(Xf{ a.fore.r, a.fore.t + a.fore.r.z * 2.0f }, kAwayScale);
		return To(Of(a, g.to.role) * g.rest, g.scale);
	}

	struct BoneAt
	{
		const RE::NiAVObject* node{ nullptr };
		const RE::BSFlattenedBoneTree* tree{ nullptr };
		int entry{ -1 };
		explicit operator bool() const { return node || (tree && entry >= 0); }
	};

	class Trees
	{
	public:
		BoneAt Find(const RE::NiSkinInstance* skin, std::uint32_t b)
		{
			if (skin->bones && skin->bones[b]) return { skin->bones[b], nullptr, -1 };
			const auto at = skin->boneWorldTransforms ? reinterpret_cast<std::uintptr_t>(skin->boneWorldTransforms[b]) : 0;
			if (!at) return {};
			if (const auto hit = Entry(at)) return hit;
			const RE::NiAVObject* top = skin->rootParent;
			for (int up = 0; top && top->parent && up < 64; ++up) top = top->parent;
			if (!top || std::find(_tops.begin(), _tops.end(), top) != _tops.end()) return {};
			_tops.push_back(top);
			Look(const_cast<RE::NiAVObject*>(top), 0);
			return Entry(at);
		}

		static std::string_view Name(const BoneAt& b)
		{
			const char* text = nullptr;
			if (b.node) {
				text = b.node->name.c_str();
			} else if (b.tree) {
				text = b.tree->GetRuntimeData().boneEntries[b.entry].nodeName.c_str();
			}
			return text ? std::string_view(text) : std::string_view();
		}
		static const RE::NiTransform& World(const BoneAt& b) { return b.node ? b.node->world : b.tree->GetRuntimeData().boneEntries[b.entry].world; }
		static BoneAt Parent(const BoneAt& b)
		{
			if (b.node) return { b.node->parent, nullptr, -1 };
			const auto& rt = b.tree->GetRuntimeData();
			const int p = rt.boneEntries[b.entry].parentIndex;
			if (p >= 0 && p < static_cast<int>(rt.numBones)) return { nullptr, b.tree, p };
			return { b.tree, nullptr, -1 };
		}

	private:
		BoneAt Entry(std::uintptr_t at) const
		{
			for (const auto* tree : _trees) {
				const auto& rt = tree->GetRuntimeData();
				const auto from = reinterpret_cast<std::uintptr_t>(rt.boneEntries);
				if (at < from || at >= from + std::size_t{ rt.numBones } * sizeof(*rt.boneEntries)) continue;
				return { nullptr, tree, static_cast<int>((at - from) / sizeof(*rt.boneEntries)) };
			}
			return {};
		}
		void Look(RE::NiAVObject* o, int depth)
		{
			auto* n = o && depth < 64 ? o->AsNode() : nullptr;
			if (!n) return;
			if (const auto* tree = netimmerse_cast<RE::BSFlattenedBoneTree*>(o)) {
				const auto& rt = tree->GetRuntimeData();
				if (rt.boneEntries && rt.numBones > 0 && rt.numBones < 4096) _trees.push_back(tree);
			}
			for (auto& c : n->GetChildren()) Look(c.get(), depth + 1);
		}

		std::vector<const RE::NiAVObject*> _tops;
		std::vector<const RE::BSFlattenedBoneTree*> _trees;
	};

	inline std::uint32_t BoneCount(const RE::NiSkinInstance* skin)
	{
		const auto count = skin && skin->skinData && skin->bones ? skin->skinData->GetBoneCount() : 0;
		return count <= 512 ? count : 0;
	}

	inline bool HasArms(const RE::NiSkinInstance* skin, Trees& trees)
	{
		const auto count = BoneCount(skin);
		const auto arm = [](std::string_view name) {
			const auto w = Parse(name);
			return w.role == kFore || w.role == kHand || w.role == kForeTwist1 || w.role == kForeTwist2;
		};
		for (std::uint32_t b = 0; b < count; ++b) {
			if (skin->bones[b] && arm(Trees::Name({ skin->bones[b], nullptr, -1 }))) return true;
		}
		for (std::uint32_t b = 0; b < count; ++b) {
			if (!skin->bones[b] && arm(Trees::Name(trees.Find(skin, b)))) return true;
		}
		return false;
	}

	struct SkinPlan
	{
		std::vector<Goes> bones;
		std::vector<std::string> names;
		int fingers{ 0 };
		int unknown{ 0 };
		std::string unknownNames;
	};

	inline SkinPlan Plan(const RE::NiSkinInstance* skin, const Known& known, Trees& trees)
	{
		enum Kind : std::uint8_t { kUnknown, kBody, kArm };
		SkinPlan plan;
		const auto count = BoneCount(skin);
		plan.bones.resize(count);
		plan.names.resize(count);
		std::vector<Kind> kind(count, kUnknown);
		std::vector<BoneAt> at(count);
		const auto bind = [&](std::uint32_t b) -> const RE::NiTransform& { return skin->skinData->GetBoneDataSkinToBone(b); };

		const auto fold = [&](std::uint32_t b, std::uint32_t p) {
			const auto& sb = bind(b);
			const auto& sp = bind(p);
			const Xf xb = From(sb), xp = From(sp);
			const float k = sb.scale > 1e-6f ? sp.scale / sb.scale : 1.0f;
			Goes g;
			g.rest.r = xp.r * xb.r.T();
			g.rest.t = xp.t - g.rest.r * xb.t * k;
			g.scale = k;

			g.rest = Xf{ plan.bones[p].rest.r * g.rest.r, plan.bones[p].rest.t + plan.bones[p].rest.r * g.rest.t * plan.bones[p].scale };
			g.scale *= plan.bones[p].scale;
			g.to = plan.bones[p].to;
			return g;
		};
		const auto middle = [&](std::uint32_t b) {
			const auto& s = bind(b);
			const Xf x = From(s);
			return x.r.T() * (x.t * (-1.0f / (s.scale > 1e-6f ? s.scale : 1.0f)));
		};

		for (std::uint32_t b = 0; b < count; ++b) {
			at[b] = trees.Find(skin, b);
			plan.names[b] = std::string(Trees::Name(at[b]));
			if (const auto w = Parse(plan.names[b]); known.Has(w)) {
				plan.bones[b].to = w;
				kind[b] = kArm;
				plan.fingers += w.role >= kFinger00 && w.role < kMagic;
			}
		}
		std::vector<std::uint32_t> loose;
		for (std::uint32_t b = 0; b < count; ++b) {
			if (kind[b] == kArm) continue;

			BoneAt p = at[b];
			for (int up = 0; p && up < 64; p = Trees::Parent(p), ++up) {
				const auto name = Trees::Name(p);
				if (const auto w = up ? Parse(name) : Where{}; known.Has(w)) {
					for (std::uint32_t o = 0; o < count && kind[b] != kArm; ++o) {
						if (kind[o] != kArm || plan.names[o] != name) continue;
						plan.bones[b] = fold(b, o);
						kind[b] = kArm;
					}
					if (kind[b] != kArm) {
						const auto& wp = Trees::World(p);
						const Xf in = Back(From(wp)) * From(Trees::World(at[b]));
						plan.bones[b] = { w, { in.r, in.t * (wp.scale > 1e-6f ? 1.0f / wp.scale : 1.0f) }, 1.0f };
						kind[b] = kArm;
					}
					break;
				}
				if (name.starts_with("NPC ") && !Parse(name) && !name.starts_with("NPC Root") && !name.starts_with("NPC COM")) {
					kind[b] = kBody;
					break;
				}
			}
			if (kind[b] == kUnknown) loose.push_back(b);
		}
		for (const auto b : loose) {
			std::uint32_t best = count;
			float nearest = 0.0f;
			for (std::uint32_t o = 0; o < count; ++o) {
				if (kind[o] == kUnknown) continue;
				const float d = Len(middle(o) - middle(b));
				if (best == count || d < nearest) {
					best = o;
					nearest = d;
				}
			}
			if (best < count && kind[best] == kArm) plan.bones[b] = fold(b, best);
			++plan.unknown;
			if (plan.unknown <= 24) {
				if (!plan.unknownNames.empty()) plan.unknownNames += ", ";
				plan.unknownNames += plan.names[b].empty() ? "(no name)" : plan.names[b];
				plan.unknownNames += " -> ";
				plan.unknownNames += best < count ? plan.names[best] : "away";
			}
		}
		return plan;
	}
}
