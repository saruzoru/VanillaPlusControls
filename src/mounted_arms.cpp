// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "mounted_arms.h"

#include "beast_arms_skin.h"
#include "config.h"
#include "mounted_arms_core.h"
#include "mounted_casting.h"
#include "mounted_left_swing.h"
#include "mounted_left_swing_core.h"
#include "mounted_reins_core.h"
#include <mutex>

namespace VPC::MountedArms
{
	namespace
	{
		namespace Skin = BeastArms::Model;

		constexpr const char* kNames[2][3]{ { "NPC L UpperArm [LUar]", "NPC L Forearm [LLar]", "NPC L Hand [LHnd]" }, { "NPC R UpperArm [RUar]", "NPC R Forearm [RLar]", "NPC R Hand [RHnd]" } };
		static_assert(MountedReins::kCount == kReinsParts);

		struct Move
		{
			RE::NiMatrix3 turn{};
			RE::NiPoint3 by{};
			bool on{ false };
		};
		struct Hanging
		{
			RE::NiPointer<RE::NiAVObject> object, bone;
			int part{ 0 };
			float trunk{ 0.0f };
			bool shield{ false };
			RE::NiTransform was{}, before{}, now{}, last{};
			std::uint32_t lastFrame{ 0 };
			bool in{ false };
		};
		struct Bound
		{
			RE::NiPointer<RE::NiAVObject> object;
			RE::NiBound was{};
		};

		struct Data
		{
			RE::NiPointer<RE::NiAVObject> root;
			RE::NiPointer<RE::NiAVObject> bone[2][3], held[2];
			std::vector<Hanging> hanging;
			std::vector<Bound> bounds;
			ArmState arm[2];
			Blow blow[2];
			Move move[10];
			float reins[2]{};
			Q4 heading{};
			RE::NiPoint3 horse{};
			float size{ 1.0f };
			V3 grip{};
			float apart{ 1.5f };
			MountedReins::Loop loop;
			MountedReins::Map strap[5]{};
			std::uint32_t strapFrame{ 0 };
			Sway sway;
			bool weapon{ false };
			bool crossbow{ false }, bow{ false };
			float loads{ 0.0f };
			float nocks{ 0.0f };
			RE::NiPoint3 middle{};
			RE::NiPoint3 body{};
			float scale{ 1.0f };
			std::uint32_t frame{ 0 };
			bool any{ false }, in{ false };
			Job job[2]{ kAsIs, kAsIs };
			int logs{ 0 };
		};
		Data& S()
		{
			static Data* s = new Data;
			return *s;
		}
		std::atomic<std::uint8_t> g_fists{ 0 }, g_held{ 0 };
		std::atomic<bool> g_shot{ false };

		std::mutex g_cutLock;
		Cut g_cut{};
		ULONGLONG g_cutAt{ 0 };
		bool g_release{ false };

		bool ReadCut(Cut& cut)
		{
			std::scoped_lock lock(g_cutLock);
			if (!g_cutAt || ::GetTickCount64() - g_cutAt > 100) return false;
			cut = g_cut;
			return true;
		}

		V3 To(const RE::NiPoint3& p) { return { p.x, p.y, p.z }; }
		RE::NiMatrix3 Matrix(const Q4& q)
		{
			const V3 c[3]{ Rot(q, { 1.0f, 0.0f, 0.0f }), Rot(q, { 0.0f, 1.0f, 0.0f }), Rot(q, { 0.0f, 0.0f, 1.0f }) };
			RE::NiMatrix3 m{};
			for (int i = 0; i < 3; ++i) {
				m.entry[0][i] = c[i].x;
				m.entry[1][i] = c[i].y;
				m.entry[2][i] = c[i].z;
			}
			return m;
		}
		Q4 Quat(const RE::NiMatrix3& m)
		{
			const auto& e = m.entry;
			const float t = e[0][0] + e[1][1] + e[2][2];
			Q4 q{};
			if (t > 0.0f) {
				const float s = std::sqrt(t + 1.0f) * 2.0f;
				q = { (e[2][1] - e[1][2]) / s, (e[0][2] - e[2][0]) / s, (e[1][0] - e[0][1]) / s, 0.25f * s };
			} else if (e[0][0] > e[1][1] && e[0][0] > e[2][2]) {
				const float s = std::sqrt(std::max(1e-8f, 1.0f + e[0][0] - e[1][1] - e[2][2])) * 2.0f;
				q = { 0.25f * s, (e[0][1] + e[1][0]) / s, (e[0][2] + e[2][0]) / s, (e[2][1] - e[1][2]) / s };
			} else if (e[1][1] > e[2][2]) {
				const float s = std::sqrt(std::max(1e-8f, 1.0f + e[1][1] - e[0][0] - e[2][2])) * 2.0f;
				q = { (e[0][1] + e[1][0]) / s, 0.25f * s, (e[1][2] + e[2][1]) / s, (e[0][2] - e[2][0]) / s };
			} else {
				const float s = std::sqrt(std::max(1e-8f, 1.0f + e[2][2] - e[0][0] - e[1][1])) * 2.0f;
				q = { (e[0][2] + e[2][0]) / s, (e[1][2] + e[2][1]) / s, 0.25f * s, (e[1][0] - e[0][1]) / s };
			}
			return Norm(q);
		}

		const char* Name(Job job)
		{
			constexpr const char* kText[]{ "as in the clip", "reins", "weapon ready", "strike", "shield", "at his side", "as in the clip, with him" };
			return kText[job];
		}

		RE::NiTransform Hangs(const Data& s, const Hanging& h, bool ours)
		{
			const auto* bone = h.part < 0 ? h.bone.get() : s.bone[h.part / 5][h.part % 5].get();
			const auto* held = h.part < 0 ? nullptr : s.held[h.part / 5].get();
			RE::NiTransform below{};
			const RE::NiAVObject* o = h.object.get();
			for (int up = 0; o && o != bone && up < 64; o = o->parent, ++up) {
				if (o == held && o->parent == bone) {
					auto at = bone->world * o->local;
					if (at.translate.GetDistance(o->world.translate) < 0.3f) at = o->world;
					if (ours && h.shield && s.weapon) at.rotate = bone->world.rotate * Matrix(MountedLeftSwing::kGrip);
					return at * below;
				}
				below = o->local * below;
			}
			return o && o == bone ? bone->world * below : h.object->world;
		}

		void Jobs(RE::PlayerCharacter* pc, Job (&job)[2], Held& held)
		{
			held = Held::kNothing;
			job[0] = job[1] = kReins;
			const auto* st = pc->AsActorState();
			if (!st) return;
			if (st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kIsSitting || st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal || pc->IsInKillMove()) {
				job[0] = job[1] = kAsIs;
				return;
			}
			const auto drawn = st->GetWeaponState();
			const auto* left = pc->GetEquippedObject(true);
			if (left && left->Is(RE::FormType::Light)) {
				job[0] = kAsIs;
				held = Held::kTorch;
			}
			if (MountedLeftSwing::Moves()) {
				job[0] = kHip;
				return;
			}
			if (drawn == RE::WEAPON_STATE::kSheathed) return;
			auto* right = pc->GetEquippedObject(false);
			const auto* weapon = right ? right->As<RE::TESObjectWEAP>() : nullptr;
			const bool ranged = weapon && (weapon->IsBow() || weapon->IsCrossbow());
			const auto* other = left ? left->As<RE::TESObjectWEAP>() : nullptr;
			const bool both = other && (other->IsTwoHandedSword() || other->IsTwoHandedAxe());
			const auto attack = st->GetAttackState();
			if (drawn != RE::WEAPON_STATE::kDrawn) {
				if (weapon && !ranged && !weapon->IsStaff() && !weapon->IsHandToHandMelee()) job[1] = kHip;
				else if (right && (right->Is(RE::FormType::Spell) || right->Is(RE::FormType::Scroll) || (weapon && weapon->IsStaff()))) job[1] = kAsIs;
				if (ranged) {
					const int own = weapon->IsCrossbow() ? 1 : 0;
					job[own] = kWhole;
					job[1 - own] = kReins;
				}
				else if (other && !both && other->IsMelee() && !other->IsHandToHandMelee()) job[0] = kHip;
				else if (left && (left->Is(RE::FormType::Spell) || left->Is(RE::FormType::Scroll) || (other && other->IsStaff()))) job[0] = kAsIs;
				else if (left && left->Is(RE::FormType::Armor)) job[0] = kShield;
				return;
			}
			if (ranged) {
				if (attack != RE::ATTACK_STATE_ENUM::kNone) {
					job[0] = job[1] = kWhole;
				} else if (weapon->IsCrossbow()) {
					job[1] = kWhole;
				} else {
					job[0] = kWhole;
					held = Held::kBow;
				}
				return;
			}
			const bool strike = attack >= RE::ATTACK_STATE_ENUM::kDraw && attack <= RE::ATTACK_STATE_ENUM::kFollowThrough;
			const bool withLeft = strike && MountedLeftSwing::Active();
			if (weapon && !weapon->IsHandToHandMelee()) job[1] = strike && !withLeft ? kStrike : kReady;
			else if (strike && !withLeft) job[1] = kStrike;
			if (left && !both) {
				if (left->Is(RE::FormType::Armor)) job[0] = kShield;
				else if (other && !other->IsHandToHandMelee()) job[0] = withLeft ? kStrike : kReady;
			}
			MountedCasting::Arms cast;
			if (MountedCasting::GetArms(cast)) {
				for (int i = 0; i < 2; ++i) {
					if (cast.spell[i] && (!cast.staff[i] || cast.phase[i] != MountedCasting::Phase::kRest)) job[i] = kAsIs;
				}
			}
		}

		RE::NiPoint3 At(const Move& m, const RE::NiPoint3& p) { return m.turn * p + m.by; }

		float Half(std::uint16_t h)
		{
			const int e = h >> 10 & 31;
			const float m = static_cast<float>(h & 1023) / 1024.0f;
			return (h & 0x8000 ? -1.0f : 1.0f) * (e == 0 ? std::ldexp(m, -14) : std::ldexp(1.0f + m, e - 15));
		}

		bool Fits(const RE::NiSkinInstance* skin, const Bridle& b)
		{
			using Vertex = RE::BSGraphics::Vertex;
			const auto* shape = skin->skinPartition.get();
			const auto* buffer = shape && shape->numPartitions > 0 ? shape->partitions[0].buffData : nullptr;
			if (!buffer || !skin->skinData || !buffer->rawVertexData || !buffer->vertexDesc.HasFlag(Vertex::VF_SKINNED) || shape->vertexCount > 65535) return false;
			auto desc = buffer->vertexDesc;
			const std::uint32_t size = desc.GetSize(), at = desc.GetAttributeOffset(Vertex::VA_SKINNING);
			if (at + 12 > size) return false;
			int on = 0, off = 0;
			MountedReins::Loop loop;
			for (std::uint32_t i = 0; i < shape->vertexCount; ++i) {
				const auto* raw = buffer->rawVertexData + std::size_t{ i } * size;
				float p[3];
				std::uint16_t w[4];
				std::memcpy(p, raw, sizeof(p));
				std::memcpy(w, raw + at, sizeof(w));
				V3 sum{};
				float whole = 0.0f, reins = 0.0f;
				MountedReins::Loop::Point point;
				for (int k = 0; k < 4; ++k) {
					const float share = Half(w[k]);
					const int bone = raw[at + 8 + k];
					const auto* c = std::ranges::find(b.carrier, bone);
					const bool strap = c != std::end(b.carrier);
					if (!(share > 0.0f) || (!strap && bone != b.jaw)) continue;
					const auto& bind = skin->skinData->GetBoneDataSkinToBone(static_cast<std::uint32_t>(bone));
					const auto in = bind.rotate * RE::NiPoint3{ p[0], p[1], p[2] } * bind.scale + bind.translate;
					const auto& rest = MountedReins::kCarriers[strap ? c - b.carrier : 0];
					sum = Add(sum, Scale(Add(Rot(strap ? rest.turn : MountedReins::kJawTurn, To(in)), strap ? rest.rest : MountedReins::kJawRest), share));
					whole += share;
					if (strap) reins += point.share[c - b.carrier] = share;
				}
				if (reins <= 0.5f) continue;
				point.at = Scale(sum, 1.0f / whole);
				MountedReins::OnStrap(point.at) ? ++on : ++off;
				if (point.at.y < MountedReins::Loop::kAhead) loop.Take(point);
			}
			const bool hangs = on > 0 && off == 0 && loop.Make();
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 12) logger::info("Mounted first person: bridle with {} vertices of reins, {} not where the game's hang{}", on + off, off, hangs ? "" : ": they stay on the neck");
			if (hangs) S().loop = std::move(loop);
			return hangs;
		}
	}

	namespace
	{
		constexpr float kTrunkShare[kTrunkParts]{ 1.0f, 0.66f, 0.33f };

		int TrunkPart(std::string_view name)
		{
			if (name == "NPC Neck [Neck]" || name == "NPC Spine2 [Spn2]") return kTrunkPart;
			return name == "NPC Spine1 [Spn1]" ? kTrunkPart + 1 : name == "NPC Spine [Spn0]" ? kTrunkPart + 2 : kNoPart;
		}
	}

	int PartOf(const Skin::BoneAt& bone)
	{
		int twist = -1;
		Skin::BoneAt p = bone;
		for (int up = 0; p && up < 64; p = Skin::Trees::Parent(p), ++up) {
			const auto name = Skin::Trees::Name(p);
			if (const int trunk = TrunkPart(name); trunk != kNoPart) return trunk;
			const auto w = Skin::Parse(name);
			if (!w) continue;
			const int side = w.side == 1 ? 0 : 5;
			switch (w.role) {
			case Skin::kForeTwist1:
				twist = twist < 0 ? 3 : twist;
				break;
			case Skin::kForeTwist2:
				twist = twist < 0 ? 4 : twist;
				break;
			case Skin::kUpper: return side;
			case Skin::kFore: return side + (twist < 0 ? 1 : twist);
			case Skin::kHand: return side + 2;
			case Skin::kClavicle: return kTrunkPart;
			default: break;
			}
		}
		return kNoPart;
	}

	bool OnBack(const RE::NiAVObject* object, const RE::NiAVObject* root)
	{
		const auto* o = object;
		for (int up = 0; o && o != root && up < 64; o = o->parent, ++up) {
			const std::string_view name = o->name.c_str() ? o->name.c_str() : "";
			if (name.contains("Magic") || name.contains("AnimObject")) return false;
			if (const auto w = Skin::Parse(name); w && (w.role == Skin::kClavicle || w.role == Skin::kUpper || w.role == Skin::kFore || w.role == Skin::kHand)) return false;
			if (const int trunk = TrunkPart(name); trunk != kNoPart) return trunk == kTrunkPart;
		}
		return false;
	}

	bool FindBridle(Skin::Trees& trees, const RE::NiSkinInstance* skin, Bridle& out)
	{
		const auto count = Skin::BoneCount(skin);
		out = {};
		for (std::uint32_t b = 0; b < count; ++b) {
			const auto name = Skin::Trees::Name(trees.Find(skin, b));
			if (!name.starts_with("Horse")) return false;
			for (const auto* other : { "Femur", "Humerus", "Scapula", "Pelvis", "Tail", "Mane", "Spine1", "Spine2" }) {
				if (name.find(other) != std::string_view::npos) return false;
			}
			for (int k = 0; k < kReinsParts; ++k) {
				if (name == MountedReins::kCarriers[k].name) out.carrier[k] = static_cast<int>(b);
			}
			if (name == MountedReins::kJaw) out.jaw = static_cast<int>(b);
		}
		return out.jaw >= 0 && std::ranges::all_of(out.carrier, [](int b) { return b >= 0; }) && Fits(skin, out);
	}

	void Collect(RE::NiAVObject* root, const std::vector<RE::BSGeometry*>& skinned, RE::NiAVObject* mount, const std::vector<RE::BSGeometry*>& bridles,
		const std::unordered_set<const RE::NiAVObject*>& head)
	{
		auto& s = S();
		if (s.in) return;
		std::vector<Hanging> old;
		old.swap(s.hanging);
		s.bounds.clear();
		if (s.root.get() != root) {
			for (auto& a : s.arm) a = {};
			for (auto& b : s.blow) b.End();
			s.sway = {};
			s.loads = s.nocks = 0.0f;
			g_shot.store(false);
			old.clear();
		}
		s.root.reset(root);
		s.held[0] = s.held[1] = nullptr;
		for (int side = 0; side < 2; ++side) {
			for (int k = 0; k < 3; ++k) s.bone[side][k].reset(root ? root->GetObjectByName(kNames[side][k]) : nullptr);
		}
		if (!root) return;
		s.held[0].reset(root->GetObjectByName("SHIELD"));
		s.held[1].reset(root->GetObjectByName("WEAPON"));
		std::unordered_set<const RE::NiAVObject*> known;
		const auto bound = [&](RE::NiAVObject* o) {
			for (int up = 0; o && up < 64 && known.insert(o).second; ++up, o = o->parent) {
				s.bounds.push_back({ RE::NiPointer<RE::NiAVObject>(o), {} });
				if (o == root || o == mount) break;
			}
		};
		const auto add = [&](Hanging h) {
			for (const auto& o : old) {
				if (o.object != h.object) continue;
				h.last = o.last;
				h.lastFrame = o.lastFrame;
			}
			s.hanging.push_back(std::move(h));
		};
		for (auto* g : skinned) bound(g);
		for (auto* g : bridles) bound(g);
		for (int side = 0; side < 2; ++side) {
			auto* upper = s.bone[side][0].get();
			if (!upper || !s.bone[side][1] || !s.bone[side][2]) continue;
			RE::BSVisit::TraverseScenegraphGeometries(upper, [&](RE::BSGeometry* g) {
				if (g->GetGeometryRuntimeData().skinInstance) return RE::BSVisit::BSVisitControl::kContinue;
				int part = side * 5;
				int up = 0;
				bool shield = false;
				for (const RE::NiAVObject* o = g; o && o != upper && up < 64; o = o->parent, ++up) {
					shield = shield || (side == 0 && o == s.held[0].get());
					if (o == s.bone[side][2].get()) {
						part += 2;
						break;
					}
					if (o == s.bone[side][1].get()) {
						part += 1;
						break;
					}
				}
				Hanging h{};
				h.object.reset(g);
				h.part = part;
				h.shield = shield;
				add(std::move(h));
				bound(g);
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		std::unordered_set<const RE::NiAVObject*> bones;
		const auto look = [&](auto&& self, RE::NiAVObject* o, int depth) -> void {
			auto* n = o && depth < 64 ? o->AsNode() : nullptr;
			if (!n) return;
			if (const auto* tree = netimmerse_cast<RE::BSFlattenedBoneTree*>(o)) {
				const auto& rt = tree->GetRuntimeData();
				for (std::uint32_t i = 0; rt.boneEntries && rt.numBones < 4096 && i < rt.numBones; ++i) {
					if (rt.boneEntries[i].node) bones.insert(rt.boneEntries[i].node);
				}
			}
			for (auto& c : n->GetChildren()) self(self, c.get(), depth + 1);
		};
		look(look, root, 0);
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
			if (g->GetGeometryRuntimeData().skinInstance || known.contains(g) || head.contains(g)) return RE::BSVisit::BSVisitControl::kContinue;
			RE::NiAVObject* o = g;
			for (int up = 0; o && o != root && up < 64 && !bones.contains(o); ++up) o = o->parent;
			if (!o || o == root || !bones.contains(o)) return RE::BSVisit::BSVisitControl::kContinue;
			Hanging h{};
			h.object.reset(g);
			h.bone.reset(o);
			h.part = -1;
			for (const RE::NiAVObject* b = o; b && b != root; b = b->parent) {
				const int trunk = TrunkPart(b->name.c_str());
				if (trunk == kNoPart) continue;
				h.trunk = kTrunkShare[trunk - kTrunkPart];
				break;
			}
			add(std::move(h));
			bound(g);
			return RE::BSVisit::BSVisitControl::kContinue;
		});
	}

	void NoteShot() { g_shot.store(true); }

	void LeftCut(const V3& upper, const V3& fore, const Q4& wrist, bool release)
	{
		const auto valid = [](const V3& v) { const float d = Len(v); return d > 4.0f && d < 80.0f; };
		if (!valid(upper) || !valid(fore) || !std::isfinite(wrist.x + wrist.y + wrist.z + wrist.w)) return;
		std::scoped_lock lock(g_cutLock);
		const auto now = ::GetTickCount64();
		if (g_release && !release && now - g_cutAt < 65) return;
		g_cut = { upper, fore, Norm(wrist) };
		g_cutAt = now;
		g_release = release;
	}

	void Step(RE::PlayerCharacter* pc, const Frame& f, float dt)
	{
		auto& s = S();
		++s.frame;
		s.any = false;
		for (auto& m : s.move) m.on = false;
		s.reins[0] = s.reins[1] = 0.0f;
		Job job[2];
		Held held{};
		Jobs(pc, job, held);
		g_held.store(static_cast<std::uint8_t>(held));
		std::uint8_t fists = 0;
		for (int i = 0; i < 2; ++i) fists |= job[i] == kReins ? 1 << i : 0;
		g_fists.store(fists);
		if ((job[0] != s.job[0] || job[1] != s.job[1]) && GetConfig().logDiagnostics && s.logs++ < 120) {
			logger::info("Mounted first person: left arm {}, right arm {}", Name(job[0]), Name(job[1]));
		}

		const float size = std::max(0.05f, f.scale);
		const Q4 heading = AxisAngle({ 0.0f, 0.0f, 1.0f }, -std::atan2(f.sine, f.cosine)), back = Conj(heading);
		s.scale = size;
		s.heading = Mul(heading, Up(f.slope));
		s.horse = f.horse;
		s.size = std::max(0.05f, f.size);
		s.body = f.body;
		{
			const auto* left = pc->GetEquippedObject(true);
			const auto* weapon = left ? left->As<RE::TESObjectWEAP>() : nullptr;
			s.weapon = weapon && weapon->IsMelee() && !weapon->IsHandToHandMelee() && !weapon->IsTwoHandedSword() && !weapon->IsTwoHandedAxe();
			const auto* right = pc->GetEquippedObject(false);
			const auto* bow = right ? right->As<RE::TESObjectWEAP>() : nullptr;
			s.crossbow = bow && bow->IsCrossbow();
			s.bow = bow && bow->IsBow();
		}
		{
			const V3 look = Rot(heading, Forward(f.yaw, f.pitch));
			s.middle = f.eye + RE::NiPoint3{ look.x, look.y, look.z } * (35.0f * size);
		}
		const auto in = [&](const RE::NiTransform& w) {
			return Xf{ Norm(Mul(back, Quat(w.rotate))), Scale(Rot(back, To(w.translate + f.body - f.eye)), 1.0f / size) };
		};
		for (int side = 0; side < 2; ++side) {
			s.job[side] = job[side];
			s.arm[side].Step(job[side], dt);
			if (s.arm[side].weight[kStrike] <= 0.0f) s.blow[side].End();
		}
		View look{ f.yaw, f.pitch, f.view, f.half };
		look.both = std::min(s.arm[0].weight[kReins], s.arm[1].weight[kReins]);
		look.nearest = f.nearest / size;
		look.original = Scale(Rot(back, To(f.body)), -1.0f / size);
		look.sway = s.sway.Step(To(f.neck), f.slope / kDeg, dt);
		if (s.crossbow) {
			const auto attack = pc->AsActorState()->GetAttackState();
			if (attack == RE::ATTACK_STATE_ENUM::kNone) g_shot.store(false);
			const bool loads = g_shot.load() || attack >= RE::ATTACK_STATE_ENUM::kBowReleased;
			s.loads = std::clamp(s.loads + (loads ? dt : -dt) / 0.35f, 0.0f, 1.0f);

			look.raise = { 0.0f, 4.0f, std::lerp(2.0f, -6.0f, Smooth01(s.loads)) };
		} else {
			s.loads = 0.0f;
			g_shot.store(false);
		}
		{
			const auto attack = pc->AsActorState()->GetAttackState();
			const bool nocks = s.bow && attack != RE::ATTACK_STATE_ENUM::kNone && attack != RE::ATTACK_STATE_ENUM::kBowDrawn;
			s.nocks = !s.bow ? 0.0f : std::clamp(s.nocks + (nocks ? dt : -dt) / 0.12f, 0.0f, 1.0f);
		}
		V3 grips[2]{};
		for (int side = 0; side < 2; ++side) {
			const auto& b = s.bone[side];
			if (!b[0] || !b[1] || !b[2]) continue;
			ArmPose a{ in(b[0]->world), in(b[1]->world), in(b[2]->world) };
			if (!(Len(a.hand.t) < 200.0f)) continue;
			if (s.arm[side].weight[kStrike] > 0.0f) {
				const auto* heldNode = s.held[side].get();
				const auto gripTurn = side == 0 && s.weapon ? MountedLeftSwing::kGrip :
					heldNode && heldNode->parent == b[2].get() ? Quat(heldNode->local.rotate) : Q4{};
				V3 blade = Rot(gripTurn, { 0.0f, 1.0f, 0.0f });
				if (std::abs(blade.x) < 0.5f) blade = { side == 0 ? -1.0f : 1.0f, 0.0f, 0.0f };
				Cut cut{};
				const bool mirrored = side == 0 && job[side] == kStrike && ReadCut(cut);
				if (mirrored && GetConfig().logDiagnostics) {
					static int s_samples = 0;
					if (s_samples++ < 120 && s_samples % 6 == 1) {
						const auto reach = Add(cut.upper, cut.fore);
						const auto edge = Rot(cut.wrist, blade);
						logger::info("Mounted left weapon: first person from the clip, reach {:.0f} {:.0f} {:.0f}, blade {:.2f} {:.2f} {:.2f}",
							reach.x, reach.y, reach.z, edge.x, edge.y, edge.z);
					}
				}
				Strikes(a, side, blade, s.blow[side], look, mirrored ? &cut : nullptr);
			}
			look.aside = side == 1 && s.nocks > 0.0f ? Scale(PastEyes(a, look, f.nearest / size), Smooth01(s.nocks)) : V3{};
			Turned t;
			if (!Solve(a, s.arm[side], look, side == 0 ? -1.0f : 1.0f, t)) continue;
			const float own = side == 0 ? -1.0f : 1.0f;
			const Xf parts[5]{ t.upper, t.fore, t.hand, Twist(a, t, own, 1.0f), Twist(a, t, own, 0.5f) };
			for (int k = 0; k < 5; ++k) {
				auto& m = s.move[side * 5 + k];
				m.turn = Matrix(Norm(Mul(heading, Mul(parts[k].q, back))));
				const V3 by = Scale(Rot(heading, parts[k].t), size);
				m.by = f.eye + RE::NiPoint3{ by.x, by.y, by.z } + m.turn * (f.body - f.eye);
				m.on = std::isfinite(m.by.x + m.by.y + m.by.z);
			}
			s.any = true;
			s.reins[side] = s.arm[side].weight[kReins] * std::clamp(f.view, 0.0f, 1.0f);
			const auto* grip = s.held[side] ? s.held[side].get() : b[2].get();
			grips[side] = Scale(Rot(Conj(s.heading), To(At(s.move[side * 5 + 2], grip->world.translate) - s.horse)), 1.0f / s.size);
		}
		if (const float all = s.reins[0] + s.reins[1]; all > 0.001f) {
			const float two = std::min(s.reins[0], s.reins[1]) / std::max(s.reins[0], s.reins[1]);
			s.grip = Scale(Add(Scale(grips[0], s.reins[0]), Scale(grips[1], s.reins[1])), 1.0f / all);
			s.grip = Add(s.grip, { 0.0f, 0.0f, 1.0f });
			s.apart = two > 0.0f ? std::lerp(1.5f, 0.5f * std::abs(grips[0].x - grips[1].x), two) : 1.5f;
		}
	}

	bool Moves(int part)
	{
		const auto& s = S();
		if (part >= kReinsPart && part < kReinsPart + kReinsParts) return s.any && s.reins[0] + s.reins[1] > 0.001f;
		if (part >= kTrunkPart && part < kTrunkPart + kTrunkParts) return s.body.Length() > 0.05f;
		return part >= 0 && part < 10 && s.move[part].on;
	}

	RE::NiTransform Moved(int part, const RE::NiTransform& world)
	{
		RE::NiTransform to = world;
		if (part >= kTrunkPart) {
			to.translate += S().body * kTrunkShare[part - kTrunkPart];
			return to;
		}
		const auto& m = S().move[part];
		to.rotate = m.turn * world.rotate;
		to.translate = At(m, world.translate);
		return to;
	}

	RE::NiTransform MovedReins(int carrier, const RE::NiTransform& world, const RE::NiTransform& jaw)
	{
		using namespace MountedReins;
		static const V3 s_bit = Rot(Conj(kJawTurn), Sub(kBit, kJawRest));
		auto& s = S();
		const float share = std::min(1.0f, s.reins[0] + s.reins[1]);
		if (carrier < 0 || carrier >= kCount || share <= 0.001f) return world;
		const auto bit = jaw.translate + jaw.rotate * RE::NiPoint3{ s_bit.x, s_bit.y, s_bit.z } * jaw.scale;
		if (std::exchange(s.strapFrame, s.frame) != s.frame) {
			s.loop.Solve({ Scale(Rot(Conj(s.heading), To(bit - s.horse)), 1.0f / s.size), s.grip, s.apart }, s.strap);
		}
		const auto& c = kCarriers[carrier];
		const auto& map = s.strap[carrier];
		const V3 at = Scale(Rot(s.heading, map(c.rest)), s.size);
		const V3 turn[3]{ Rot(s.heading, map.Turn(Rot(c.turn, { 1.0f, 0.0f, 0.0f }))), Rot(s.heading, map.Turn(Rot(c.turn, { 0.0f, 1.0f, 0.0f }))), Rot(s.heading, map.Turn(Rot(c.turn, { 0.0f, 0.0f, 1.0f }))) };
		if (!std::isfinite(at.x + at.y + at.z)) return world;
		RE::NiTransform out = world;
		out.translate = world.translate + (s.horse + RE::NiPoint3{ at.x, at.y, at.z } - world.translate) * share;
		for (int i = 0; i < 3; ++i) {
			auto& e = out.rotate.entry;
			e[0][i] = std::lerp(e[0][i], turn[i].x, share);
			e[1][i] = std::lerp(e[1][i], turn[i].y, share);
			e[2][i] = std::lerp(e[2][i], turn[i].z, share);
		}
		return out;
	}

	void In()
	{
		auto& s = S();
		if (s.in) return;
		s.in = true;
		for (auto& h : s.hanging) {
			const bool ours = h.part >= 0 && s.move[h.part].on;
			auto& o = *h.object;
			h.was = o.world;
			h.before = o.previousWorld;
			h.now = Hangs(s, h, ours);
			if (ours) h.now = Moved(h.part, h.now);
			else if (h.part < 0) h.now.translate += s.body * h.trunk;
			o.previousWorld = h.lastFrame + 1 == s.frame ? h.last : h.now;
			o.world = h.now;
			h.in = true;
		}
		for (auto& b : s.bounds) {
			auto& at = b.object->worldBound;
			b.was = at;
			const float reach = b.was.radius > 0.0f ? at.center.GetDistance(s.middle) + at.radius : 0.0f;
			at.center = s.middle;
			at.radius = std::max(60.0f * s.scale, std::isfinite(reach) ? reach : 0.0f);
		}
	}

	void Done()
	{
		auto& s = S();
		if (s.in) {
			for (auto& h : s.hanging) {
				if (!h.in) continue;
				h.in = false;
				h.object->world = h.was;
				h.object->previousWorld = h.before;
				h.last = h.now;
				h.lastFrame = s.frame;
			}
			for (auto& b : s.bounds) b.object->worldBound = b.was;
			s.in = false;
		}
		s.any = false;
		for (auto& m : s.move) m.on = false;
	}

	void Forget()
	{
		{
			std::scoped_lock lock(g_cutLock);
			g_cutAt = 0;
			g_release = false;
		}
		auto& s = S();
		Done();
		s.hanging.clear();
		s.bounds.clear();
		s.root = nullptr;
		s.held[0] = s.held[1] = nullptr;
		for (auto& side : s.bone) {
			for (auto& b : side) b = nullptr;
		}
		for (auto& a : s.arm) a = {};
		for (auto& b : s.blow) b.End();
		s.sway = {};
		s.loads = s.nocks = s.reins[0] = s.reins[1] = 0.0f;
		g_shot.store(false);
		g_fists.store(0);
		g_held.store(0);
	}

	Held LeftHolds() { return static_cast<Held>(g_held.load(std::memory_order_relaxed)); }
	bool OnReins(int side) { return (g_fists.load(std::memory_order_relaxed) >> side & 1) != 0; }
}
