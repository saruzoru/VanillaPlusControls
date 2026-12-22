// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "afterimage.h"

#include "config.h"
#include "player_step.h"

namespace VPC::Afterimage
{
	namespace
	{
		constexpr float kGap = 26.0f;
		constexpr float kFrom = 0.02f, kTill = 0.40f;
		constexpr float kFade = 0.42f;
		constexpr float kRise = 0.03f;
		constexpr float kBetween = 0.4f;
		constexpr std::size_t kMost = 48;
		constexpr float kClose = 6.0f;
		constexpr float kSpread = 0.6f;
		constexpr int kKeepFrames = 120;

		struct Copy
		{
			RE::NiPointer<RE::BSFadeNode> root;
			RE::NiPointer<RE::NiNode> parent;
			float age{ 0.0f };
			float drawn{ 0.0f };
			float share{ 1.0f };
		};
		struct Gone
		{
			RE::NiPointer<RE::BSFadeNode> root;
			int frames{ 0 };
		};
		struct Trail
		{
			std::vector<Copy> copies;
			std::vector<Gone> gone;
			std::uint32_t token{ 0 };
			bool any{ false };
			RE::NiPoint3 last{};
			float way{ 0.0f };
			float cost{ 0.0f };
			int refused{ 0 };

			int made{ 0 }, shapes{ 0 }, bones{ 0 };
			std::uint32_t verts{ 0 };
			float slowest{ 0.0f }, strongest{ 0.0f };
		};

		Trail& Get()
		{
			static auto* t = new Trail();
			return *t;
		}

		float Smooth(float from, float to, float x)
		{
			x = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
			return x * x * (3.0f - 2.0f * x);
		}

		void SetFade(RE::BSFadeNode* node, float alpha)
		{
			auto& rt = node->GetRuntimeData();
			node->GetFadeAmount() = alpha;
			rt.currentFade = alpha;
			rt.unk140 = alpha;
			node->GetFlags().set(RE::NiAVObject::Flag::kTopFadeNode);
		}

		float Share(float way, float step, float blur)
		{
			const float width = std::max(blur * kSpread * kGap, step * 0.5f);
			const auto near_ = [&](float d) { return std::exp(-0.5f * (d / width) * (d / width)); };
			constexpr int kParts = 16;
			float all = 0.0f;
			for (int i = 0; i < kParts; ++i) all += near_(((static_cast<float>(i) + 0.5f) / kParts - 0.5f) * kGap) * kGap / kParts;
			return std::min(1.0f, near_(std::min(way, kGap - way)) * step / std::max(all, step));
		}

		RE::NiPointer<RE::NiAlphaProperty> MakeBlending()
		{
			auto* p = RE::malloc_runtime<RE::NiAlphaProperty>(sizeof(RE::NiAlphaProperty), sizeof(RE::NiAlphaProperty));
			if (!p || !SKSE::stl::emplace_vtable<RE::NiAlphaProperty>(p)) return nullptr;
			using F = RE::NiAlphaProperty::AlphaFunction;
			p->SetAlphaBlending(true);
			p->SetSrcBlendMode(F::kSrcAlpha);
			p->SetDestBlendMode(F::kInvSrcAlpha);
			return RE::NiPointer<RE::NiAlphaProperty>(p);
		}

		RE::BSFadeNode* MakeFadeNode(RE::BSFadeNode* like)
		{
			auto* node = RE::malloc_runtime<RE::BSFadeNode>(0x158, 0x180);
			if (!node) return nullptr;
			static REL::Relocation<RE::NiNode* (*)(RE::NiNode*, std::uint16_t)> ctor{ RELOCATION_ID(68936, 70287) };
			ctor(node, 0);
			if (!SKSE::stl::emplace_vtable<RE::BSFadeNode>(node)) return nullptr;
			auto& rt = node->GetRuntimeData();
			rt.unk128 = rt.unk12C = std::numeric_limits<float>::max();
			rt.currentFade = 1.0f;
			rt.unk134 = rt.unk138 = rt.unk13C = 0;
			rt.unk140 = 1.0f;
			rt.unk144 = rt.unk148 = 0;
			rt.unk14C = 1.0f;
			rt.unk152 = 0xF3;
			rt.unk153 = 0x20;
			rt.unk154 = 0;
			if (like) {
				auto& of = like->GetRuntimeData();
				rt.unk128 = of.unk128;
				rt.unk12C = of.unk12C;
				rt.unk153 = static_cast<std::uint8_t>(rt.unk153 | (of.unk153 & 0x0F));
			}
			auto& flags02 = node->GetFlags02();
			flags02 = static_cast<std::uint8_t>((flags02 & 0xEA) | 2);
			using Flag = RE::NiAVObject::Flag;
			node->GetFlags().reset(Flag::kTopFadeNode, Flag::kIgnoreFade, Flag::kNoAnimSyncY);
			return node;
		}

		bool Wanted(RE::BSGeometry* g)
		{
			using Type = RE::BSGeometry::Type;
			const auto type = g->GetType().get();
			if (type != Type::kTriShape && type != Type::kDynamicTriShape && type != Type::kSubIndexTriShape) return false;
			auto* prop = netimmerse_cast<RE::BSLightingShaderProperty*>(g->GetGeometryRuntimeData().shaderProperty.get());
			if (!prop || !prop->material) return false;
			if (const auto* a = g->GetGeometryRuntimeData().alphaProperty.get(); a && a->GetAlphaBlending()) {
				using F = RE::NiAlphaProperty::AlphaFunction;
				if (a->GetSrcBlendMode() != F::kSrcAlpha || a->GetDestBlendMode() != F::kInvSrcAlpha) return false;
			}
			using Shader = RE::BSShaderProperty::EShaderPropertyFlag;
			return !prop->flags.any(Shader::kDecal, Shader::kDynamicDecal, Shader::kRefraction, Shader::kTempRefraction);
		}

		void Collect(RE::NiAVObject* o, std::vector<RE::BSGeometry*>& out, int depth = 0)
		{
			if (!o || depth > 64 || o->GetAppCulled()) return;
			if (auto* g = o->AsGeometry()) {
				if (Wanted(g)) out.push_back(g);
				return;
			}
			auto* n = o->AsNode();
			if (!n) return;
			auto& children = n->GetChildren();
			if (auto* sw = netimmerse_cast<RE::NiSwitchNode*>(n)) {
				const auto index = REL::RelocateMember<std::int32_t>(sw, 0x12C, 0x154);
				if (index >= 0 && index < static_cast<std::int32_t>(children.size())) Collect(children[static_cast<std::uint16_t>(index)].get(), out, depth + 1);
				return;
			}
			for (auto& c : children) Collect(c.get(), out, depth + 1);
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
			explicit Maker(RE::BSFadeNode* root) :
				_root(root), _back(root->world.Invert()), _blending(MakeBlending()) {}

			RE::NiNode* Frozen(const RE::NiTransform* at, const RE::BSFixedString& name)
			{
				if (auto it = _nodes.find(at); it != _nodes.end()) return it->second;
				auto* n = RE::NiNode::Create(0);
				if (!n) return nullptr;
				n->name = name;
				n->local = _back * *at;
				_root->AttachChild(n, true);
				_nodes.emplace(at, n);
				return n;
			}

			RE::NiPointer<RE::NiSkinInstance> Skin(RE::NiSkinInstance* from)
			{
				if (!from->skinData || !from->skinPartition || !from->bones || !from->boneWorldTransforms) return nullptr;
				const auto count = from->skinData->GetBoneCount();
				if (count == 0 || count > 512) return nullptr;
				auto* parts = netimmerse_cast<RE::BSDismemberSkinInstance*>(from);
				RE::NiPointer<RE::NiSkinInstance> skin(parts ? RE::BSDismemberSkinInstance::Create() : RE::NiSkinInstance::Create());
				if (!skin) return nullptr;
				skin->skinData = from->skinData;
				skin->skinPartition = from->skinPartition;
				skin->bones = RE::calloc<RE::NiAVObject*>(count);
				skin->boneWorldTransforms = static_cast<const RE::NiTransform**>(RE::calloc(count, sizeof(RE::NiTransform*)));
				if (!skin->bones || !skin->boneWorldTransforms) return nullptr;
				for (std::uint32_t b = 0; b < count; ++b) {
					const auto* at = from->boneWorldTransforms[b] ? from->boneWorldTransforms[b] : (from->bones[b] ? &from->bones[b]->world : nullptr);
					auto* node = at ? Frozen(at, from->bones[b] ? from->bones[b]->name : RE::BSFixedString()) : nullptr;
					if (!node) return nullptr;
					skin->bones[b] = node;
					skin->boneWorldTransforms[b] = &node->world;
				}
				skin->rootParent = from->rootParent ? Frozen(&from->rootParent->world, from->rootParent->name) : _root;
				if (!skin->rootParent) return nullptr;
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

			bool Add(RE::BSGeometry* from)
			{
				auto& of = from->GetGeometryRuntimeData();
				RE::NiPointer<RE::NiSkinInstance> skin;
				if (of.skinInstance) {
					skin = Skin(of.skinInstance.get());
					if (!skin) return false;
				}
				RE::NiPointer<RE::NiObject> object(from->Clone());
				auto* g = object ? object->AsGeometry() : nullptr;
				if (!g || g == from) return false;
				auto& to = g->GetGeometryRuntimeData();
				if (skin) to.skinInstance = skin;
				if (!to.shaderProperty || to.shaderProperty == of.shaderProperty) {
					RE::NiPointer<RE::NiObject> own(of.shaderProperty->Clone());
					auto* p = netimmerse_cast<RE::BSShaderProperty*>(own.get());
					if (!p || p == of.shaderProperty.get()) return false;
					to.shaderProperty = RE::NiPointer<RE::BSShaderProperty>(p);
				}
				auto* prop = to.shaderProperty.get();
				using Shader = RE::BSShaderProperty::EShaderPropertyFlag;
				prop->flags.reset(Shader::kCastShadows, Shader::kZBufferWrite);
				if (!_blending) return false;
				to.alphaProperty = _blending;
				prop->effectData.reset();
				StripSmp(g);
				g->SetUserData(nullptr);
				g->GetFlags().set(RE::NiAVObject::Flag::kNoDecals);
				g->local = _back * from->world;
				if (g->parent) g->parent->DetachChild(g);
				_root->AttachChild(g, true);
				_props.push_back(prop);
				return true;
			}

			void Own()
			{
				for (auto* p : _props) p->fadeNode = _root;
			}

			std::size_t Shapes() const { return _props.size(); }
			std::size_t Nodes() const { return _nodes.size(); }

		private:
			RE::BSFadeNode* _root;
			RE::NiTransform _back;
			RE::NiPointer<RE::NiAlphaProperty> _blending;
			std::unordered_map<const RE::NiTransform*, RE::NiNode*> _nodes;
			std::vector<RE::BSShaderProperty*> _props;
		};

		bool Make(Trail& t, RE::NiAVObject* body, float share, const RE::NiPoint3& back)
		{
			auto* parent = body->parent;
			if (!parent) return false;
			const auto from = std::chrono::steady_clock::now();
			std::vector<RE::BSGeometry*> meshes;
			Collect(body, meshes);
			if (meshes.empty()) return false;
			RE::NiPointer<RE::BSFadeNode> root(MakeFadeNode(body->AsFadeNode()));
			if (!root) return false;
			RE::NiTransform at{};
			at.translate = body->world.translate;
			root->name = "VPC Afterimage";
			root->local = parent->world.Invert() * at;
			root->world = at;
			Maker make(root.get());
			std::uint32_t verts = 0;
			for (auto* g : meshes) {
				if (!make.Add(g)) continue;
				if (auto* tri = g->AsTriShape()) verts += tri->GetTrishapeRuntimeData().vertexCount;
			}
			if (make.Shapes() == 0) return false;
			SetFade(root.get(), 0.0f);
			at.translate = at.translate - back;
			root->local = parent->world.Invert() * at;
			parent->AttachChild(root.get(), true);
			RE::NiUpdateData ud{};
			root->Update(ud);
			root->Update(ud);
			make.Own();
			Copy c;
			c.root = root;
			c.parent = RE::NiPointer<RE::NiNode>(parent);
			c.share = share;
			t.copies.push_back(std::move(c));
			++t.made;
			t.shapes = static_cast<int>(make.Shapes());
			t.bones = static_cast<int>(make.Nodes());
			t.verts = verts;
			const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - from).count();
			t.cost = t.cost > 0.0f ? std::lerp(t.cost, ms, 0.2f) : ms;
			t.slowest = std::max(t.slowest, ms);
			return true;
		}

		void TakeAway(Trail& t, Copy& c)
		{
			if (c.root && c.root->parent) c.root->parent->DetachChild(c.root.get());
			t.gone.push_back({ c.root, 0 });
		}

		void LogTrail(Trail& t)
		{
			if (t.made > 0 && GetConfig().logDiagnostics) {
				logger::info("Afterimage: {} copies, each {} meshes, {} vertices, {} bones; the slowest took {:.2f} ms; strength {:.2f}, blur {:.2f}, one copy drawn at up to {:.3f}", t.made, t.shapes, t.verts, t.bones, t.slowest,
					GetConfig().dodgeAfterimageStrength, GetConfig().dodgeAfterimageBlur, t.strongest);
			}
			t.made = 0;
			t.slowest = t.strongest = 0.0f;
		}
	}

	void Update(float dt)
	{
		auto& t = Get();
		std::erase_if(t.gone, [](Gone& g) { return ++g.frames > kKeepFrames; });

		const auto& cfg = GetConfig();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* camera = RE::PlayerCamera::GetSingleton();
		auto* body = pc ? pc->Get3D(false) : nullptr;
		std::uint32_t token = 0;
		float when = 0.0f;
		if (cfg.enabled && cfg.dodgeAfterimage && body && camera && !camera->IsInFirstPerson() && PlayerStep::Running(token, when)) {
			if (token != t.token) {
				t.token = token;
				t.any = false;
				t.refused = 0;
			}
			const auto& here = body->world.translate;
			const float blur = std::clamp(cfg.dodgeAfterimageBlur, 0.0f, 1.0f);

			const float apart = blur < 0.02f ? kGap : std::clamp(kClose * std::max(t.cost / 0.5f, static_cast<float>(t.shapes) / 24.0f), kClose, kGap);
			const auto moved = here - t.last;
			const float way = t.any ? moved.Length() : 0.0f;
			if (when >= kFrom && when <= kTill && t.refused < 3 && body->GetFadeAmount() > 0.9f && (!t.any || way >= (blur < 0.02f ? kGap : apart * 0.75f))) {
				const int n = blur < 0.02f || !t.any ? 1 : std::clamp(static_cast<int>(std::lround(way / apart)), 1, 3);
				const float step = t.any ? way / static_cast<float>(n) : apart;
				if (!t.any) t.way = 0.0f;
				for (int i = n - 1; i >= 0; --i) {
					if (t.any) t.way = std::fmod(t.way + step, kGap);
					const float share = blur < 0.02f ? 1.0f : Share(t.way, step, blur);
					if (share < 0.03f || t.copies.size() >= kMost) continue;
					if (!Make(t, body, share, moved * (t.any ? static_cast<float>(i) / static_cast<float>(n) : 0.0f))) {
						if (++t.refused == 1) logger::warn("Afterimage: no copy could be made");
						break;
					}
				}
				t.any = true;
				t.last = here;
			}
		}
		if (t.copies.empty()) return;

		const auto* eyeNode = camera ? camera->cameraRoot.get() : nullptr;
		for (auto& c : t.copies) {
			if (!c.root->GetChildren().empty()) {
				for (auto& child : c.root->GetChildren()) {
					auto* g = child ? child->AsGeometry() : nullptr;
					if (!g) continue;
					if (auto* p = g->GetGeometryRuntimeData().shaderProperty.get(); p && p->renderPassList.head) t.strongest = std::max(t.strongest, p->alpha);
					break;
				}
			}
			const float in = std::min(1.0f, c.age / kRise);
			c.age += dt;
			if (c.age >= kFade || !cfg.dodgeAfterimage || !c.root->parent) {
				c.age = kFade;
				TakeAway(t, c);
				continue;
			}
			float see = 1.0f;
			if (eyeNode && body) {
				const auto eye = eyeNode->world.translate;
				const RE::NiPoint3 chest{ 0.0f, 0.0f, 70.0f };
				auto way = body->world.translate + chest - eye;
				const float far_ = way.Unitize();
				const auto to = c.root->world.translate + chest - eye;
				const float along = to.Dot(way), side = (to - way * along).Length();
				see = 1.0f - (1.0f - kBetween) * Smooth(8.0f, 34.0f, far_ - along) * (1.0f - Smooth(25.0f, 60.0f, side));
			}
			const float whole = std::clamp(cfg.dodgeAfterimageStrength, 0.0f, 0.95f) * std::pow(1.0f - c.age / kFade, 1.1f) * in * see;
			c.drawn = 1.0f - std::pow(1.0f - whole, c.share);
			SetFade(c.root.get(), c.drawn);
		}
		std::erase_if(t.copies, [](const Copy& c) { return c.age >= kFade; });
		if (t.copies.empty()) LogTrail(t);
	}

	void Reset()
	{
		auto& t = Get();
		for (auto& c : t.copies) TakeAway(t, c);
		t.copies.clear();
		t.any = false;
		LogTrail(t);
	}
}
