// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "beast_arms.h"

#include "beast_arms_skin.h"
#include "config.h"

namespace VPC::BeastArms::Model
{
	namespace
	{
		constexpr int kKeepFrames = 120;

		struct Bone
		{
			RE::NiNode* node{ nullptr };
			Goes goes{};
		};
		struct Gloss
		{
			RE::BSLightingShaderMaterialBase* own{ nullptr };
			float shine{ 0.0f }, mirror{ 0.0f }, soft{ 0.0f };
		};
		struct ArmModel
		{
			RE::NiPointer<RE::NiNode> holder;
			std::vector<Bone> bones;
			std::vector<Gloss> gloss;
			float most[3]{ -1.0f, -1.0f, -1.0f };
			std::uint64_t made{ 0 };
			Rig rig{};
			Known known{};
			bool good{ false };
			bool human{ false };
			bool fresh{ false };
			float look{ 0.0f };
		};
		struct Gone
		{
			RE::NiPointer<RE::NiNode> holder;
			int frames{ 0 };
		};

		struct IdleCore
		{
			RE::NiPointer<RE::NiNode> art;
			RE::NiPointer<RE::NiAVObject> part[2];
			RE::NiPoint3 original[2]{};
			RE::NiPointer<RE::BSGeometry> glow;
			RE::NiTransform base{};
			static constexpr float kIdleAlpha = 0.52f;
			float alpha{};
			bool lit{}, culled{};

			void Prepare(bool idle)
			{
				if (!glow) return;
				auto* p = glow->GetGeometryRuntimeData().shaderProperty.get();
				if (!idle) {
					if (!lit) return;
					glow->local = base;
					glow->SetAppCulled(culled);
					if (p && p->material && std::abs(p->QMaterialAlpha() - kIdleAlpha) < 0.001f)
						p->SetMaterialAlpha(alpha);
					lit = false;
					return;
				}
				if (!p || !p->material) return;
				if (!lit) {
					if (p->QMaterialAlpha() > 0.01f) return;
					base = glow->local;
					alpha = p->QMaterialAlpha();
					culled = glow->GetAppCulled();
					lit = true;
				}
				glow->local.scale = base.scale * 0.48f;
				glow->local.translate = base.translate - (base.rotate * glow->GetModelData().modelBound.center) * glow->local.scale;
			}

			void Light(const RE::NiPoint3& palm)
			{
				if (!lit) return;
				auto* p = glow->GetGeometryRuntimeData().shaderProperty.get();
				if (!p || !p->material) return;
				glow->SetAppCulled(false);
				p->SetMaterialAlpha(kIdleAlpha);
				if (GetConfig().logDiagnostics) {
					static int logs{};
					if (logs < 6) {
						++logs;
						const auto center = glow->world * glow->GetModelData().modelBound.center;
						logger::info("Beast first person: casting art on magic node, idle glow alpha {:.2f} -> {:.2f}, center {:.2f} from palm",
							alpha, p->QMaterialAlpha(), (center - palm).Length());
					}
				}
			}

			void Restore()
			{
				Prepare(false);
				glow.reset();
				for (int i = 0; i < 2; ++i) {
					if (part[i] && part[i]->local.translate.Length() < 0.001f) part[i]->local.translate = original[i];
					part[i].reset();
				}
				art.reset();
			}

			void Follow(RE::NiNode* next)
			{
				if (next == art.get()) return;
				Restore();
				if (!next) return;
				art.reset(next);
				static const auto& names = *new std::array<RE::BSFixedString, 2>{ "pFireballCore04", "pFireballCore04-Emitter" };
				auto* core = next->GetObjectByName(names[0]);
				auto* emitter = next->GetObjectByName(names[1]);
				if (!core || !emitter || !core->parent || emitter->parent != next) return;
				const auto& offset = core->local.translate;
				if (std::abs(offset.z + 5.738f) > 0.2f || (offset - emitter->local.translate).Length() > 0.25f) return;
				part[0].reset(core);
				part[1].reset(emitter);
				for (int i = 0; i < 2; ++i) {
					original[i] = part[i]->local.translate;
					part[i]->local.translate = {};
				}
				static const auto& name = *new RE::BSFixedString("BrightGlowMesh:0");
				auto* obj = next->GetObjectByName(name);
				auto* mesh = obj ? obj->AsGeometry() : nullptr;
				auto* p = mesh ? mesh->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
				if (p && p->material && p->material->GetType() == RE::BSShaderMaterial::Type::kEffect &&
					std::abs(mesh->GetModelData().modelBound.center.z - 8.0f) < 0.25f)
					glow.reset(mesh);
				if (GetConfig().logDiagnostics) logger::info("Beast first person: casting art on magic node, idle glow matched {}, initial alpha {:.2f}",
					glow.get() != nullptr, p && p->material ? p->QMaterialAlpha() : -1.0f);
			}
		};
		struct State
		{
			ArmModel now;
			IdleCore core[2];
			std::vector<Gone> gone;
			std::vector<RE::NiPointer<RE::BSGeometry>> human;
			int humanWait{ 0 };
		};
		State& Get()
		{
			static auto* s = new State();
			return *s;
		}

		struct RawArray
		{
			const void* data;
			std::int32_t size;
			std::int32_t capacity;
		};
		struct SkeletonView
		{
			std::uint8_t header[0x18];
			RawArray parents, bones, pose;
		};
		static_assert(offsetof(SkeletonView, pose) == 0x38);

		bool ReadRig(RE::PlayerCharacter* pc, Form form, Rig& out, Known& known)
		{
			RE::BSAnimationGraphManagerPtr manager;
			const std::uint32_t which = form == Form::kHuman ? 1 : 0;
			if (!pc->GetAnimationGraphManager(manager) || !manager || manager->graphs.size() <= which || !manager->graphs[which]) return false;
			const auto& setup = manager->graphs[which]->characterInstance.setup;
			const auto* skeleton = setup ? reinterpret_cast<const SkeletonView*>(setup->animationSkeleton.get()) : nullptr;
			if (!skeleton) return false;
			const int n = skeleton->bones.size;
			if (n <= 0 || n > 1024 || !skeleton->bones.data || !skeleton->parents.data || !skeleton->pose.data || skeleton->parents.size < n || skeleton->pose.size < n) return false;
			const auto* parents = static_cast<const std::int16_t*>(skeleton->parents.data);
			const auto* pose = static_cast<const RE::hkQsTransform*>(skeleton->pose.data);
			std::vector<Xf> at(static_cast<std::size_t>(n));
			int found[2][kRoles];
			for (auto& side : found) std::fill(std::begin(side), std::end(side), -1);
			for (int i = 0; i < n; ++i) {
				const auto& p = pose[i];
				const float* q = p.rotation.vec.quad.m128_f32;
				const float* t = p.translation.quad.m128_f32;
				const Xf local{ ToMatrix(Norm({ q[0], q[1], q[2], q[3] })), { t[0], t[1], t[2] } };
				at[static_cast<std::size_t>(i)] = parents[i] >= 0 && parents[i] < i ? at[static_cast<std::size_t>(parents[i])] * local : local;
				const char* name = *reinterpret_cast<const char* const*>(static_cast<const std::uint8_t*>(skeleton->bones.data) + 0x10 * i);
				if (const auto w = name ? Parse(name) : Where{}; w && found[w.side][w.role] < 0) found[w.side][w.role] = i;
			}
			Rig rig;
			for (int s = 0; s < 2; ++s) {
				const auto& f = found[s];
				if (f[kClavicle] < 0 || f[kUpper] < 0 || f[kFore] < 0 || f[kHand] < 0) return false;
				const auto in = [&](int bone, int of) { return Back(at[static_cast<std::size_t>(of)]) * at[static_cast<std::size_t>(bone)]; };
				auto& side = rig.side[s];
				side.upper = in(f[kUpper], f[kClavicle]);
				side.hand = in(f[kHand], f[kFore]);
				const float fore = Len(side.hand.t), upper = Len(in(f[kFore], f[kUpper]).t);
				side.foreTwist[0] = f[kForeTwist1] >= 0 ? in(f[kForeTwist1], f[kFore]) : Xf{ {}, { 0.0f, 0.0f, fore * 0.6f } };
				side.foreTwist[1] = f[kForeTwist2] >= 0 ? in(f[kForeTwist2], f[kFore]) : Xf{ {}, { 0.0f, 0.0f, fore * 0.3f } };
				side.upperTwist[0] = f[kUpperTwist1] >= 0 ? in(f[kUpperTwist1], f[kUpper]) : Xf{};
				side.upperTwist[1] = f[kUpperTwist2] >= 0 ? in(f[kUpperTwist2], f[kUpperTwist1] >= 0 ? f[kUpperTwist1] : f[kUpper]) : Xf{};
				for (int finger = 0; finger < 5; ++finger) {
					int before = f[kHand];
					for (int joint = 0; joint < 3; ++joint) {
						const int b = f[kFinger00 + finger * 3 + joint];
						side.finger[finger][joint] = b >= 0 ? in(b, before) : Xf{};
						if (b >= 0) before = b;
					}
				}

				side.magic = Xf{ {}, { s ? 0.5f : -0.5f, -4.3f, 8.75f } };
				if (const int m = f[kMagic]; m >= 0 && parents[m] == f[kHand]) side.magic = in(m, f[kHand]);
				if (s == 0) {
					rig.upper = upper;
					rig.fore = fore;
				}
			}
			if (!(rig.upper > 4.0f && rig.upper < 200.0f && rig.fore > 4.0f && rig.fore < 200.0f)) return false;

			const bool lord = form == Form::kLord;
			const bool human = form == Form::kHuman;
			const float size = rig.Reach() / (human ? 36.4f : lord ? 38.88f : 63.3f);
			rig.shoulder = (human ? V3{ 13.0f, -5.0f, -16.5f } : lord ? V3{ 15.5f, -5.0f, -14.5f } : V3{ 24.0f, -8.0f, -20.0f }) * size;
			for (int s = 0; s < 2; ++s) {
				known.side[s] = 0;
				for (int r = 0; r < kRoles; ++r) known.side[s] |= found[s][r] >= 0 ? 1u << r : 0u;
			}
			out = rig;
			return true;
		}

		bool Wanted(RE::BSGeometry* g, Trees& trees)
		{
			using Type = RE::BSGeometry::Type;
			const auto type = g->GetType().get();
			if (type != Type::kTriShape && type != Type::kSubIndexTriShape) return false;
			auto& rt = g->GetGeometryRuntimeData();
			auto* prop = netimmerse_cast<RE::BSLightingShaderProperty*>(rt.shaderProperty.get());
			if (!prop || !prop->material) return false;
			using Shader = RE::BSShaderProperty::EShaderPropertyFlag;
			if (prop->flags.any(Shader::kDynamicDecal, Shader::kRefraction, Shader::kTempRefraction)) return false;
			return HasArms(rt.skinInstance.get(), trees);
		}

		void Collect(RE::NiAVObject* o, const RE::NiAVObject* skip, std::vector<RE::BSGeometry*>& out, Trees& trees, bool top = true, int depth = 0, const std::vector<RE::NiPointer<RE::BSGeometry>>* hidden = nullptr)
		{
			if (!o || o == skip || depth > 64) return;
			if (!top && o->GetAppCulled() && !(hidden && std::any_of(hidden->begin(), hidden->end(), [&](const auto& g) { return g.get() == o; }))) return;
			if (auto* g = o->AsGeometry()) {
				if (Wanted(g, trees)) out.push_back(g);
				return;
			}
			auto* n = o->AsNode();
			if (!n) return;
			auto& children = n->GetChildren();
			if (auto* sw = netimmerse_cast<RE::NiSwitchNode*>(n)) {
				const auto index = REL::RelocateMember<std::int32_t>(sw, 0x12C, 0x154);
				if (index >= 0 && index < static_cast<std::int32_t>(children.size())) Collect(children[static_cast<std::uint16_t>(index)].get(), skip, out, trees, false, depth + 1, hidden);
				return;
			}
			for (auto& c : children) Collect(c.get(), skip, out, trees, false, depth + 1, hidden);
		}

		void Everything(RE::NiAVObject* o, const RE::NiAVObject* skip, std::vector<RE::BSGeometry*>& out, int depth = 0)
		{
			if (!o || o == skip || depth > 64 || (depth && o->GetAppCulled())) return;
			if (auto* g = o->AsGeometry()) {
				out.push_back(g);
			} else if (auto* n = o->AsNode()) {
				for (auto& c : n->GetChildren()) Everything(c.get(), skip, out, depth + 1);
			}
		}

		std::uint64_t Mark(const RE::NiAVObject* body, const std::vector<RE::BSGeometry*>& meshes)
		{
			std::uint64_t h = 1469598103934665603ull;
			const auto add = [&](std::uint64_t v) { h = (h ^ v) * 1099511628211ull; };
			add(reinterpret_cast<std::uintptr_t>(body));
			for (auto* g : meshes) {
				auto& rt = g->GetGeometryRuntimeData();
				add(reinterpret_cast<std::uintptr_t>(g));
				add(reinterpret_cast<std::uintptr_t>(rt.skinInstance.get()));
				const auto* prop = netimmerse_cast<RE::BSLightingShaderProperty*>(rt.shaderProperty.get());
				add(prop ? reinterpret_cast<std::uintptr_t>(prop->material) : 0);
			}
			return h ? h : 1;
		}

		RE::BSFadeNode* FadeOf(RE::NiAVObject* first)
		{
			for (auto* o = first; o; o = o->parent) {
				if (auto* f = o->AsFadeNode()) return f;
			}
			return nullptr;
		}
		void SetFadeNode(RE::NiNode* holder, RE::BSFadeNode* fade)
		{
			for (auto& c : holder->GetChildren()) {
				auto* g = c ? c->AsGeometry() : nullptr;
				if (auto* p = g ? g->GetGeometryRuntimeData().shaderProperty.get() : nullptr) p->fadeNode = fade;
			}
		}
		void Attach(RE::NiNode* first, RE::NiNode* holder)
		{
			if (holder->parent) holder->parent->DetachChild(holder);
			first->AttachChild(holder, true);
			SetFadeNode(holder, FadeOf(first));
		}

		void StripSmp(RE::NiAVObject* o)
		{
			for (int i = static_cast<int>(o->GetExtraDataSize()) - 1; i >= 0; --i) {
				auto* x = o->GetExtraDataAt(static_cast<std::uint16_t>(i));
				const char* name = x ? x->name.c_str() : nullptr;
				if (name && (std::string_view(name) == "HDT Skinned Mesh Physics Object" || std::string_view(name) == "HDT Havok Path")) o->RemoveExtraDataAt(static_cast<std::uint16_t>(i));
			}
		}

		class Maker
		{
		public:
			Maker(RE::NiNode* holder, const Known& known, Trees& trees) :
				_holder(holder), _known(known), _trees(trees) {}

			RE::NiNode* NodeFor(const Goes& goes, const std::string& name, bool own)
			{
				const int key = goes.to ? goes.to.side * kRoles + goes.to.role : -1;
				if (!own) {
					if (auto it = _shared.find(key); it != _shared.end()) return it->second;
				}
				auto* node = RE::NiNode::Create(0);
				if (!node) return nullptr;

				node->name = "VPC " + (goes.to ? name : std::string("away"));
				_holder->AttachChild(node, true);
				bones.push_back({ node, goes });
				if (!own) _shared.emplace(key, node);
				return node;
			}

			RE::NiPointer<RE::NiSkinInstance> Skin(RE::NiSkinInstance* from)
			{
				if (!from->skinData || !from->skinPartition || !from->bones) return nullptr;
				const auto count = BoneCount(from);
				if (count == 0) return nullptr;
				const auto plan = Plan(from, _known, _trees);
				auto* parts = netimmerse_cast<RE::BSDismemberSkinInstance*>(from);
				RE::NiPointer<RE::NiSkinInstance> skin(parts ? RE::BSDismemberSkinInstance::Create() : RE::NiSkinInstance::Create());
				if (!skin) return nullptr;
				skin->skinData = from->skinData;
				skin->skinPartition = from->skinPartition;
				skin->bones = RE::calloc<RE::NiAVObject*>(count);
				skin->boneWorldTransforms = static_cast<const RE::NiTransform**>(RE::calloc(count, sizeof(RE::NiTransform*)));
				if (!skin->bones || !skin->boneWorldTransforms) return nullptr;
				for (std::uint32_t b = 0; b < count; ++b) {
					const auto& goes = plan.bones[b];
					const auto own = Parse(plan.names[b]);
					auto* node = NodeFor(goes, plan.names[b], goes.to && !(own.side == goes.to.side && own.role == goes.to.role));
					if (!node) return nullptr;
					skin->bones[b] = node;
					skin->boneWorldTransforms[b] = &node->world;
				}
				skin->rootParent = _holder;
				fingers += plan.fingers;
				unknown += plan.unknown;
				if (!plan.unknownNames.empty()) unknownNames += (unknownNames.empty() ? "" : "; ") + plan.unknownNames;
				verts += from->skinPartition->vertexCount;
				if (parts) {
					auto& of = parts->GetRuntimeData();
					auto& to = static_cast<RE::BSDismemberSkinInstance*>(skin.get())->GetRuntimeData();
					if (of.numPartitions > 0 && of.partitions) {
						to.partitions = RE::calloc<RE::BSDismemberSkinInstance::Data>(static_cast<std::size_t>(of.numPartitions));
						if (!to.partitions) return nullptr;
						std::memcpy(to.partitions, of.partitions, sizeof(RE::BSDismemberSkinInstance::Data) * static_cast<std::size_t>(of.numPartitions));
						to.numPartitions = of.numPartitions;
					}
					to.unk98 = of.unk98;
				}
				return skin;
			}

			bool Mesh(RE::BSGeometry* from)
			{
				auto& of = from->GetGeometryRuntimeData();
				auto skin = Skin(of.skinInstance.get());
				if (!skin) return false;
				RE::NiPointer<RE::NiObject> object(from->Clone());
				auto* g = object ? object->AsGeometry() : nullptr;
				if (!g || g == from) return false;
				auto& to = g->GetGeometryRuntimeData();
				to.skinInstance = skin;
				if (!to.shaderProperty || to.shaderProperty == of.shaderProperty) {
					RE::NiPointer<RE::NiObject> own(of.shaderProperty->Clone());
					auto* p = netimmerse_cast<RE::BSShaderProperty*>(own.get());
					if (!p || p == of.shaderProperty.get()) return false;
					to.shaderProperty = RE::NiPointer<RE::BSShaderProperty>(p);
				}
				auto* prop = to.shaderProperty.get();
				using Shader = RE::BSShaderProperty::EShaderPropertyFlag;
				prop->flags.reset(Shader::kCastShadows);
				prop->effectData.reset();
				if (!human) OwnMaterial(prop);
				StripSmp(g);
				g->SetUserData(nullptr);
				using Flag = RE::NiAVObject::Flag;
				g->GetFlags().set(Flag::kNoDecals, Flag::kAlwaysDraw);
				g->local = RE::NiTransform();
				auto& bound = g->GetModelData().modelBound;
				bound.center = { 0.0f, 40.0f, -10.0f };
				bound.radius = 120.0f;
				if (g->parent) g->parent->DetachChild(g);
				_holder->AttachChild(g, true);
				return true;
			}

			void OwnMaterial(RE::BSShaderProperty* of)
			{
				auto* prop = netimmerse_cast<RE::BSLightingShaderProperty*>(of);
				using Shader = RE::BSShaderProperty::EShaderPropertyFlag;
				if (!prop || !prop->material || prop->material->GetType() != RE::BSShaderMaterial::Type::kLighting || prop->flags.any(Shader::kMenuScreen) || !prop->flags.any(Shader::kSoftLighting)) return;
				auto* body = static_cast<RE::BSLightingShaderMaterialBase*>(prop->material);
				auto* copy = static_cast<RE::BSLightingShaderMaterialBase*>(body->Create());
				if (!copy) return;
				copy->CopyMembers(body);
				Gloss was;
				was.shine = body->specularColorScale;
				was.soft = body->subSurfaceLightRolloff;
				if (body->GetFeature() == RE::BSShaderMaterial::Feature::kEnvironmentMap) was.mirror = static_cast<RE::BSLightingShaderMaterialEnvmap*>(body)->envMapScale;
				const auto clamp = body->textureClampMode;
				prop->SetMaterial(copy, true);
				copy->~BSLightingShaderMaterialBase();
				RE::free(copy);
				auto* own = static_cast<RE::BSLightingShaderMaterialBase*>(prop->material);
				if (!own) return;
				own->textureClampMode = clamp;
				prop->lastRenderPassState = (std::numeric_limits<std::int32_t>::max)();
				was.own = own;
				gloss.push_back(was);
			}

			bool human{ false };
			std::vector<Bone> bones;
			std::vector<Gloss> gloss;
			std::uint32_t verts{ 0 };
			int fingers{ 0 };
			int unknown{ 0 };
			std::string unknownNames;

		private:
			RE::NiNode* _holder;
			const Known& _known;
			Trees& _trees;
			std::unordered_map<int, RE::NiNode*> _shared;
		};

		void Drop(State& s)
		{
			for (auto& core : s.core) core.Restore();
			auto& m = s.now;
			if (m.holder) {
				m.holder->SetAppCulled(true);
				if (m.holder->parent) m.holder->parent->DetachChild(m.holder.get());
				SetFadeNode(m.holder.get(), nullptr);
				s.gone.push_back({ m.holder, 0 });
			}
			m = ArmModel{};
		}

		bool Make(State& s, RE::PlayerCharacter* pc, Form form, RE::NiNode* first, const std::vector<RE::BSGeometry*>& meshes, Trees& trees, std::uint64_t mark)
		{
			auto& m = s.now;
			Drop(s);
			m.made = mark;
			m.human = form == Form::kHuman;
			RE::NiPointer<RE::NiNode> holder(meshes.empty() ? nullptr : RE::NiNode::Create(0));
			if (holder) {
				holder->name = "VPC Beast Arms";
				holder->GetFlags().set(RE::NiAVObject::Flag::kAlwaysDraw);
			}
			if (holder && ReadRig(pc, form, m.rig, m.known)) {
				Maker make(holder.get(), m.known, trees);
				make.human = m.human;
				int shapes = 0;
				for (auto* g : meshes) shapes += make.Mesh(g) ? 1 : 0;
				if (shapes > 0) {
					holder->SetAppCulled(true);
					m.holder = holder;
					m.bones = std::move(make.bones);
					m.gloss = std::move(make.gloss);
					m.good = m.fresh = true;
					Attach(first, holder.get());
				}
				static int s_logs = 0;
				if (s_logs++ < 40) {
					const auto arm = std::count_if(m.bones.begin(), m.bones.end(), [](const Bone& b) { return static_cast<bool>(b.goes.to); });
					logger::info("Beast first person: {}arms made from {} of {} meshes, {} vertices, {} bones ({} of the arms), {} finger bones, upper arm {:.1f}, forearm {:.1f}", m.human ? "his own " : "", shapes, meshes.size(), make.verts,
						m.bones.size(), arm, make.fingers, m.rig.upper, m.rig.fore);
					if (make.unknown > 0) logger::warn("Beast first person: {} bone(s) of these meshes are not in the skeleton, each goes with the nearest one: {}", make.unknown, make.unknownNames);
				}
			} else {
				static int s_logs = 0;
				if (s_logs++ < 10) logger::warn("Beast first person: no arms can be made ({} arm meshes on the body, skeleton {})", meshes.size(), meshes.empty() ? "not read" : "without arms");
			}
			return m.good;
		}
	}

	bool Ready() { return Get().now.good; }
	bool IsHuman() { return Get().now.good && Get().now.human; }
	const Rig& Worn() { return Get().now.rig; }
	bool Fresh() { return std::exchange(Get().now.fresh, false); }

	bool OthersHaveArms(RE::PlayerCharacter* pc)
	{
		const auto& worn = pc->GetBiped(true);
		if (!worn || worn.get() == pc->GetBiped(false).get()) return false;
		for (const auto& o : worn->objects) {
			if (!o.part || !o.partClone) continue;
			const char* path = o.part->GetModel();
			if (!path || !*path) continue;
			std::string low(path);
			for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			for (const char* word : { "wolf", "were", "bear", "vampire", "beast", "lycan" }) {
				if (low.find(word) == std::string::npos) continue;
				std::vector<RE::BSGeometry*> meshes;
				Trees trees;
				Collect(o.partClone.get(), nullptr, meshes, trees);
				if (!meshes.empty()) return true;
				break;
			}
		}
		return false;
	}

	bool HideHuman(RE::PlayerCharacter* pc, bool everything)
	{
		auto& s = Get();
		if (everything) {
			std::vector<RE::BSGeometry*> all;
			Everything(pc->Get3D(true), s.now.holder.get(), all);
			for (auto* g : all) {
				g->SetAppCulled(true);
				if (std::none_of(s.human.begin(), s.human.end(), [&](const auto& h) { return h.get() == g; })) s.human.emplace_back(g);
			}
			s.humanWait = 0;
			return true;
		}
		if (s.humanWait > 0) {
			--s.humanWait;
			return true;
		}
		s.humanWait = 10;
		if (OthersHaveArms(pc)) return false;
		std::vector<RE::BSGeometry*> meshes;
		Trees trees;
		Collect(pc->Get3D(true), s.now.holder.get(), meshes, trees);
		for (auto* g : meshes) {
			g->SetAppCulled(true);
			s.human.emplace_back(g);
		}
		static int s_logs = 0;
		if (!meshes.empty() && GetConfig().logDiagnostics && s_logs++ < 20) logger::info("Beast first person: {} mesh(es) of the human arms hidden", meshes.size());
		return true;
	}

	void ShowHuman()
	{
		auto& s = Get();
		for (auto& g : s.human) g->SetAppCulled(false);
		s.human.clear();
		s.humanWait = 0;
	}

	bool Ensure(RE::PlayerCharacter* pc, Form form)
	{
		auto& s = Get();
		auto& m = s.now;
		auto* body = pc->Get3D(false);
		auto* first = pc->Get3D(true) ? pc->Get3D(true)->AsNode() : nullptr;
		if (!body || !first || static_cast<RE::NiAVObject*>(first) == body) {
			if (m.human) return false;
			Drop(s);
			return false;
		}

		if (m.made && !m.human && m.look > 0.0f && (!m.holder || m.holder->parent == first)) {
			m.look -= 1.0f;
			return m.good;
		}
		std::vector<RE::BSGeometry*> meshes;
		Trees trees;
		Collect(body, nullptr, meshes, trees);
		const auto mark = Mark(body, meshes) ^ (static_cast<std::uint64_t>(form) << 60);
		if (m.human && meshes.empty()) return false;
		if (m.made != mark) {
			Make(s, pc, form, first, meshes, trees, mark);
		} else if (m.holder && m.holder->parent != first) {
			Attach(first, m.holder.get());
		}
		m.look = m.good ? 10.0f : 60.0f;
		return m.good;
	}

	bool EnsureHuman(RE::PlayerCharacter* pc, bool keep)
	{
		auto& s = Get();
		auto& m = s.now;
		auto* body = pc->Get3D(false);
		auto* first = pc->Get3D(true) ? pc->Get3D(true)->AsNode() : nullptr;
		if (!first || static_cast<RE::NiAVObject*>(first) == body) return false;
		if (keep && m.good && m.human) {
			if (m.holder->parent != first) Attach(first, m.holder.get());
			return true;
		}
		std::vector<RE::BSGeometry*> meshes;
		Trees trees;
		Collect(first, m.holder.get(), meshes, trees, true, 0, &s.human);
		if (!meshes.empty()) {
			const auto mark = Mark(first, meshes) ^ (static_cast<std::uint64_t>(Form::kHuman) << 60);
			if (m.made != mark) Make(s, pc, Form::kHuman, first, meshes, trees, mark);
		} else {
			static int s_none = 0;
			if (++s_none <= 12) logger::info("Beast first person: no mesh for his own arms in the first-person model yet");
		}
		if (m.holder && m.holder->parent != first) Attach(first, m.holder.get());
		return m.good && m.human;
	}

	void Follow(RE::PlayerCharacter* pc)
	{
		auto& m = Get().now;
		auto* first = pc->Get3D(true) ? pc->Get3D(true)->AsNode() : nullptr;
		if (!m.good || !m.holder || !first || first == pc->Get3D(false) || m.holder->parent == first) return;
		Attach(first, m.holder.get());
		m.fresh = true;
	}

	bool OwnPose(RE::PlayerCharacter* pc, const RE::NiTransform& view, bool drawn, Pose (&out)[2], Arm (&stand)[2])
	{
		auto& m = Get().now;
		auto* first = pc->Get3D(true);
		if (!first || !IsHuman() || !Stand(first, view, m.rig, out, stand)) return false;
		for (auto& p : out) p.curl = drawn ? 0.95f : 0.45f;
		return true;
	}

	void Place(const RE::NiTransform& view, const Arm (&arms)[2])
	{
		auto& m = Get().now;
		if (!m.good || !m.holder || !m.holder->parent) return;
		for (auto& b : m.bones) {
			b.node->local = Local(b.goes, arms, !m.human);
		}
		m.holder->local = m.holder->parent->world.Invert() * view;
		m.holder->SetAppCulled(false);
		RE::NiUpdateData ud{};
		m.holder->Update(ud);
	}

	RE::NiAVObject* SpellNode(RE::PlayerCharacter* pc, int hand)
	{
		auto* first = pc->Get3D(true);
		static const auto& s_names = *new std::array<RE::BSFixedString, 2>{ "NPC R MagicNode [RMag]", "NPC L MagicNode [LMag]" };
		return first ? first->GetObjectByName(s_names[static_cast<std::size_t>(hand)]) : nullptr;
	}

	static Xf InPalm(const Arm& arm)
	{
		Xf at = arm.magic;
		const V3 knuckles = (arm.finger[2][0].t + arm.finger[3][0].t) * 0.5f - arm.hand.t;
		const float reach = Len(knuckles);
		if (reach > 2.0f && reach < 18.0f) {
			at.t = arm.hand.t + knuckles * 0.88f - arm.hand.r.y * std::clamp(reach * 0.40f, 2.0f, 3.5f);
		}
		return at;
	}

	void PlaceSpellNodes(RE::PlayerCharacter* pc, const RE::NiTransform& view, const Arm (&arms)[2])
	{
		auto* first = pc->Get3D(true);
		if (!first || first == pc->Get3D(false)) return;
		const auto below = [](const RE::NiAVObject* child, const RE::NiAVObject* root) {
			for (int i = 0; child && i < 64; ++i, child = child->parent)
				if (child == root) return true;
			return false;
		};
		for (int s = 0; s < 2; ++s) {
			const auto side = s ? RE::MagicSystem::CastingSource::kLeftHand : RE::MagicSystem::CastingSource::kRightHand;
			auto* caster = static_cast<RE::ActorMagicCaster*>(pc->GetMagicCaster(side));
			auto* node = SpellNode(pc, s);
			auto at = view * To(InPalm(arms[s]));
			RE::NiUpdateData ud{};
			auto& core = Get().core[s];
			auto* effect = caster ? caster->castingArtData.attachedArt.get() : nullptr;
			core.Follow(effect && effect != first && node && below(effect, node) ? effect : nullptr);
			core.Prepare(caster && caster->state.get() == RE::MagicCaster::State::kNone);
			if (node && node->parent && std::abs(node->parent->world.scale) > 1e-4f) {
				at.scale = node->world.scale > 0.0f ? node->world.scale : 1.0f;
				node->local = node->parent->world.Invert() * at;
				node->Update(ud);
			}

			if (!caster) continue;
			const auto art = caster->castingArtData.attachedArt;
			if (!art || !art->parent || art.get() == first || !below(art.get(), first) || std::abs(art->parent->world.scale) < 1e-4f) continue;
			const float gap = (art->world.translate - at.translate).Length();
			if (gap > 0.5f) {
				const auto saved = art->local.translate;
				art->local.translate = (art->parent->world.Invert() * at).translate;
				art->Update(ud);
				art->local.translate = saved;
			}
			core.Light(at.translate);
			if (GetConfig().logDiagnostics) {
				static const void* s_last[2]{};
				static int s_logs = 0;
				if (s_last[s] != art.get() && s_logs < 40) {
					s_last[s] = art.get();
					++s_logs;
					logger::info("Beast first person: {} casting art on magic node {}, palm error {:.2f} -> {:.2f}",
						s ? "left" : "right", below(art.get(), node), gap, (art->world.translate - at.translate).Length());
					if (core.part[0]) logger::info("Beast first person: {} casting art on magic node, idle core {:.2f} -> {:.2f}, emitter {:.2f} from palm",
						s ? "left" : "right", core.original[0].Length(), (core.part[0]->world.translate - at.translate).Length(),
						(core.part[1]->world.translate - at.translate).Length());
				}
			}
		}
	}

	void Shine(float shine, float mirror, float soft)
	{
		auto& m = Get().now;
		if (!m.good || (m.most[0] == shine && m.most[1] == mirror && m.most[2] == soft)) return;
		m.most[0] = shine;
		m.most[1] = mirror;
		m.most[2] = soft;
		for (auto& g : m.gloss) {
			g.own->specularColorScale = std::min(g.shine, shine);
			g.own->subSurfaceLightRolloff = std::min(g.soft, soft);
			const bool env = g.own->GetFeature() == RE::BSShaderMaterial::Feature::kEnvironmentMap;
			if (env) static_cast<RE::BSLightingShaderMaterialEnvmap*>(g.own)->envMapScale = std::min(g.mirror, mirror);
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 24) {
				const auto& c = g.own->specularColor;
				logger::info("Beast first person: skin of the arms: shine {:.2f} -> {:.2f} (colour {:.2f} {:.2f} {:.2f}, gloss {:.0f}), mirror {:.2f} -> {:.2f}, soft light {:.2f} -> {:.2f}, rim {:.1f}", g.shine, g.own->specularColorScale, c.red, c.green, c.blue, g.own->specularPower,
					g.mirror, env ? std::min(g.mirror, mirror) : 0.0f, g.soft, g.own->subSurfaceLightRolloff, g.own->rimLightPower);
			}
		}
	}

	void Hide()
	{
		for (auto& core : Get().core) core.Restore();
		auto& m = Get().now;
		if (m.holder) m.holder->SetAppCulled(true);
	}

	void Remove() { Drop(Get()); }

	void Tick()
	{
		for (auto& core : Get().core) {
			if (core.art && !core.art->parent) core.Restore();
		}
		std::erase_if(Get().gone, [](Gone& g) { return ++g.frames > kKeepFrames; });
	}
}
