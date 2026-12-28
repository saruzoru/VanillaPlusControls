// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "afterimage.h"

#include "config.h"
#include "strand_fade.h"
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

		struct Pair
		{
			RE::NiPointer<RE::BSFadeNode> root;
			RE::NiPointer<RE::BSFadeNode> light;
		};
		struct Copy : Pair
		{
			Pair hair;
			float layers{ 1.0f };
			RE::NiPointer<RE::NiNode> parent;
			float age{ 0.0f };
			float drawn{ 0.0f };
			float share{ 1.0f };
		};
		struct Gone
		{
			Pair body, hair;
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
			unsigned fitted{}, skipped{}, covered{}, head{}, armour{};
			float layers{ 1.0f };

			int made{ 0 }, shapes{ 0 }, bones{ 0 };
			std::uint32_t verts{ 0 };
			int lit{ 0 };
			RE::NiColor colour{};
			float tint{ 0.0f };
			float slowest{ 0.0f }, strongest{ 0.0f }, brightest{ 0.0f };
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

		float Brightness()
		{
			return std::clamp(GetConfig().dodgeAfterimageGlow, 0.0f, 1.0f);
		}
		float Override()
		{
			return std::clamp(GetConfig().dodgeAfterimageTint, 0.0f, 1.0f);
		}

		float Plain()
		{
			return Override() + Brightness() * (1.0f - Override());
		}

		RE::NiColor PlainColour(float& tint)
		{
			const float hue = std::fmod(std::clamp(GetConfig().dodgeAfterimageHue, 0.0f, 360.0f), 360.0f) / 60.0f, plain = Plain(), over = plain > 0.0f ? Override() / plain : 0.0f;
			const auto part = [&](float at) {
				const float d = std::abs(std::fmod(hue - at + 9.0f, 6.0f) - 3.0f);
				return std::lerp(1.0f, std::clamp(2.0f - d, 0.0f, 1.0f), over);
			};
			const float want[3]{ part(0.0f), part(2.0f), part(4.0f) };
			float c[3]{ want[0], want[1], want[2] };
			tint = 0.0f;
			if (auto* space = RE::ImageSpaceManager::GetSingleton()) {
				const auto& of = space->GetImageSpaceData().baseData.tint;
				const float by[3]{ of.color.red, of.color.green, of.color.blue };
				if (std::isfinite(of.amount + by[0] + by[1] + by[2]) && of.amount > 0.0f && of.amount <= 1.0f) {
					tint = std::min(of.amount, 0.9f);

					const auto lightOf = [](const float (&v)[3]) { return 0.2125f * v[0] + 0.7154f * v[1] + 0.0721f * v[2]; };
					const float light = lightOf(want) / std::max(0.05f, 1.0f - tint + tint * std::clamp(lightOf(by), 0.0f, 1.0f));
					float most = 1.0f;
					for (int n = 0; n < 3; ++n) {
						c[n] = std::max(0.0f, (want[n] - tint * light * std::clamp(by[n], 0.0f, 1.0f)) / (1.0f - tint));
						most = std::max(most, c[n]);
					}
					for (float& n : c) n /= most;
				}
			}
			return { c[0], c[1], c[2] };
		}

		constexpr float kDark = 8.0f / 255.0f;
		RE::NiSourceTexture* DarkTexture()
		{
			static auto& s_texture = *new RE::NiPointer<RE::NiTexture>();
			static bool s_asked = false;
			if (!s_asked) {
				s_asked = true;
				RE::BSShaderManager::GetTexture("textures\\VPC\\afterimage.dds", true, s_texture, false);
				auto* t = netimmerse_cast<RE::NiSourceTexture*>(s_texture.get());

				if (auto* state = RE::BSGraphics::State::GetSingleton(); t && state) {
					const auto& d = state->GetRuntimeData();
					if (t == d.defaultTextureNormalMap.get() || t == d.defaultTextureBlack.get() || t == d.defaultTextureWhite.get() || t == d.defaultTextureGrey.get()) {
						s_texture.reset();
						t = nullptr;
					}
				}
				if (!t || !t->rendererTexture) logger::warn("Afterimage: textures\\VPC\\afterimage.dds not found, sunlight will tint the copies");
			}
			auto* t = netimmerse_cast<RE::NiSourceTexture*>(s_texture.get());
			return t && t->rendererTexture ? t : nullptr;
		}

		bool TurnPlain(RE::BSShaderProperty* prop, bool cut, const RE::NiColor& colour, bool strand)
		{
			auto* p = netimmerse_cast<RE::BSLightingShaderProperty*>(prop);
			auto* state = RE::BSGraphics::State::GetSingleton();
			if (!p || !p->material || !state) return false;
			auto* worn = static_cast<RE::BSLightingShaderMaterialBase*>(p->material);
			const auto& plain = state->GetRuntimeData();
			if (!plain.defaultTextureWhite || !plain.defaultTextureBlack || !plain.defaultTextureNormalMap) return false;
			using Shader = RE::BSShaderProperty::EShaderPropertyFlag;
			auto* dark = DarkTexture();

			const auto glow = [&](float c) { return strand ? 2.0f * c * c : cut ? 80.0f * c * c * c * c : dark ? c / kDark : c; };
			const RE::NiColor lit{ glow(colour.red), glow(colour.green), glow(colour.blue) };
			if (p->flags.all(Shader::kOwnEmit) && p->emissiveColor) {
				*p->emissiveColor = lit;
			} else {
				auto* own = RE::malloc<RE::NiColor>();
				if (!own) return false;
				*own = lit;
				p->emissiveColor = own;
				p->flags.set(Shader::kOwnEmit);
			}
			p->emissiveMult = 1.0f;

			auto* heap = RE::MemoryManager::GetSingleton()->GetThreadScrapHeap();
			auto* made = RE::BSLightingShaderMaterialBase::CreateMaterial<RE::BSLightingShaderMaterial>();
			if (!made) return false;
			made->CopyBaseMembers(worn);
			if ((!cut && !strand) || !made->diffuseTexture) {
				if (dark) {
					made->diffuseTexture = RE::NiPointer<RE::NiSourceTexture>(dark);
				} else {
					made->diffuseTexture = plain.defaultTextureWhite;
				}
				p->flags.reset(Shader::kVertexColors, Shader::kVertexAlpha);
			}
			if (!made->normalTexture) made->normalTexture = plain.defaultTextureNormalMap;
			if (!made->rimSoftLightingTexture) made->rimSoftLightingTexture = plain.defaultTextureBlack;
			if (!made->specularBackLightingTexture) made->specularBackLightingTexture = plain.defaultTextureBlack;
			made->diffuseRenderTargetSourceIndex = -1;
			made->materialAlpha = 1.0f;
			made->specularColorScale = 0.0f;
			p->flags.reset(Shader::kEnvMap, Shader::kEyeReflect, Shader::kFace, Shader::kFaceGenRGBTint, Shader::kHairTint, Shader::kGlowMap,
				Shader::kParallax, Shader::kParallaxOcclusion, Shader::kMultiLayerParallax, Shader::kVertexLighting, Shader::kMenuScreen, Shader::kSoftLighting,
				Shader::kRimLighting, Shader::kBackLighting, Shader::kSnow, Shader::kProjectedUV, Shader::kAnisotropicLighting, Shader::kSpecular,
				Shader::kWeaponBlood, Shader::kCharacterLighting, Shader::kExternalEmittance);
			p->SetMaterial(made, true);
			static_cast<RE::BSLightingShaderMaterialBase*>(made)->~BSLightingShaderMaterialBase();
			heap->Deallocate(made);
			p->lastRenderPassState = (std::numeric_limits<std::int32_t>::max)();
			return p->material && p->material != worn;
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

		struct Pose
		{
			RE::NiPointer<RE::BSDynamicTriShape> source;
			const void* buffer{};
			std::vector<std::byte> data;

			bool Put(RE::BSGeometry* copy) const
			{
				auto* target = copy->AsDynamicTriShape();
				if (!target || target == source.get()) return false;
				auto& dst = target->GetDynamicTrishapeRuntimeData();
				RE::BSSpinLockGuard guard(dst.lock);
				if (!dst.dynamicData || dst.dynamicData == buffer || dst.dataSize < data.size() ||
					target->GetTrishapeRuntimeData().vertexCount * 16u != data.size()) return false;
				std::memcpy(dst.dynamicData, data.data(), data.size());
				return true;
			}
		};

		struct Poses
		{
			std::uint32_t token{};
			std::vector<Pose> list;
		};
		Poses& Latest()
		{
			static auto* p = new Poses();
			return *p;
		}

		bool DenseHair(RE::BSGeometry* g)
		{
			static const bool installed = ::GetModuleHandleW(L"HairStrands.dll") != nullptr;
			auto* shape = installed ? g->AsDynamicTriShape() : nullptr;
			if (!shape || shape->GetTrishapeRuntimeData().vertexCount < 8192) return false;
			const auto* prop = g->GetGeometryRuntimeData().shaderProperty.get();
			if (prop && prop->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kHairTint)) return true;
			const auto* name = g->name.c_str();
			if (name) for (auto* p = name; *p; ++p) if (_strnicmp(p, "hair", 4) == 0) return true;
			return false;
		}

		enum class Worn { None, Body, Circlet, Cover };

		Worn WornPart(const RE::BipedAnim* biped, RE::BSGeometry* g)
		{
			if (!biped) return Worn::None;
			using Slot = RE::BIPED_OBJECT;
			using Mask = RE::BGSBipedObjectForm::BipedObjectSlot;
			for (auto slot : { Slot::kHead, Slot::kHair, Slot::kLongHair, Slot::kCirclet, Slot::kBody }) {
				const auto& part = biped->objects[slot];
				if (!part.item || !part.partClone) continue;
				RE::NiAVObject* o = g;
				for (int depth = 0; o && depth <= 64; ++depth, o = o->parent) {
					if (o != part.partClone.get()) continue;
					if (slot == Slot::kHead || slot == Slot::kHair || slot == Slot::kLongHair) return Worn::Cover;
					const auto covers = [](auto* form) {
						return form && form->GetSlotMask().any(Mask::kHead, Mask::kHair, Mask::kLongHair);
					};
					if (covers(part.addon) || covers(part.item->As<RE::TESObjectARMO>())) return Worn::Cover;
					return slot == Slot::kBody ? Worn::Body : Worn::Circlet;
				}
			}
			return Worn::None;
		}

		bool Scalp(RE::BSGeometry* g)
		{
			const auto* name = g->name.c_str();
			if (name) {
				for (const auto* p = name; *p; ++p) {
					if (_strnicmp(p, "beard", 5) == 0 || _strnicmp(p, "brow", 4) == 0 ||
						_strnicmp(p, "facial", 6) == 0 || _strnicmp(p, "lash", 4) == 0 ||
						_strnicmp(p, "moustache", 9) == 0 || _strnicmp(p, "mustache", 8) == 0) return false;
				}
				for (const auto* p = name; *p; ++p) if (_strnicmp(p, "hair", 4) == 0) return true;
			}
			return DenseHair(g);
		}

		template <class Add>
		void CopyBody(Trail& t, const RE::BipedAnim* biped, const std::vector<RE::BSGeometry*>& meshes,
			std::vector<RE::BSGeometry*>& hair, Add add)
		{
			bool covered = false;
			std::vector<RE::BSGeometry*> scalp;
			for (auto* g : meshes) {
				const auto part = WornPart(biped, g);
				if (part == Worn::None && Scalp(g)) {
					scalp.push_back(g);
					continue;
				}
				if (!add(g)) continue;
				if (part == Worn::Cover) covered = true;
				if (part == Worn::Cover || part == Worn::Circlet) ++t.head;
				if (part == Worn::Body) ++t.armour;
			}
			for (auto* g : scalp) {
				if (covered) ++t.covered;
				else if (DenseHair(g)) hair.push_back(g);
				else add(g);
			}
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
			Maker(RE::BSFadeNode* root, RE::BSFadeNode* light) :
				_root(root), _light(light), _back(root->world.Invert()), _blending(MakeBlending()), _colour(light ? PlainColour(_tint) : RE::NiColor{ 1.0f, 1.0f, 1.0f }) {}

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

			bool Add(RE::BSGeometry* from, const Pose* pose)
			{
				auto& of = from->GetGeometryRuntimeData();
				RE::NiPointer<RE::NiSkinInstance> skin;
				if (of.skinInstance) {
					skin = Skin(of.skinInstance.get());
					if (!skin) return false;
				}
				if (!Mesh(from, skin, false, pose)) return false;
				if (_light) Mesh(from, skin, true, pose);
				return true;
			}

			bool Mesh(RE::BSGeometry* from, const RE::NiPointer<RE::NiSkinInstance>& skin, bool white, const Pose* pose)
			{
				auto& of = from->GetGeometryRuntimeData();
				RE::NiPointer<RE::NiObject> object(from->Clone());
				auto* g = object ? object->AsGeometry() : nullptr;
				if (!g || g == from || (pose && !pose->Put(g))) return false;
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
				if (white) {
					const auto* worn = of.alphaProperty.get();
					if (!TurnPlain(prop, worn && (worn->GetAlphaBlending() || worn->GetAlphaTesting()), _colour, pose != nullptr)) return false;
				}
				to.alphaProperty = _blending;
				prop->effectData.reset();
				StripSmp(g);
				g->SetUserData(nullptr);
				g->GetFlags().set(RE::NiAVObject::Flag::kNoDecals);
				g->local = _back * from->world;
				if (g->parent) g->parent->DetachChild(g);
				(white ? _light : _root)->AttachChild(g, true);
				(white ? _lights : _props).push_back(prop);
				return true;
			}

			void Own()
			{
				for (auto* p : _props) p->fadeNode = _root;
				for (auto* p : _lights) p->fadeNode = _light;
			}

			std::size_t Shapes() const { return _props.size(); }
			std::size_t Lit() const { return _lights.size(); }
			std::size_t Nodes() const { return _nodes.size(); }
			const RE::NiColor& Colour() const { return _colour; }
			float Tint() const { return _tint; }

		private:
			RE::BSFadeNode* _root;
			RE::BSFadeNode* _light;
			RE::NiTransform _back;
			RE::NiPointer<RE::NiAlphaProperty> _blending;
			float _tint{ 0.0f };
			RE::NiColor _colour;
			std::unordered_map<const RE::NiTransform*, RE::NiNode*> _nodes;
			std::vector<RE::BSShaderProperty*> _props, _lights;
		};

		bool MakeGroup(Trail& t, RE::NiAVObject* body, const RE::NiPoint3& back, Pair& pair,
			const std::vector<RE::BSGeometry*>& meshes, std::vector<RE::BSGeometry*>* pendingHair)
		{
			auto* parent = body->parent;
			if (!parent) return false;
			if (meshes.empty()) return false;
			RE::NiPointer<RE::BSFadeNode> root(MakeFadeNode(body->AsFadeNode()));
			if (!root) return false;
			RE::NiTransform at{};
			at.translate = body->world.translate;
			root->name = "VPC Afterimage";
			root->local = parent->world.Invert() * at;
			root->world = at;
			RE::NiPointer<RE::BSFadeNode> light(Plain() > 0.005f ? MakeFadeNode(body->AsFadeNode()) : nullptr);
			if (light) {
				light->name = "VPC Afterimage Light";
				light->local = root->local;
				light->world = at;
			}
			Maker make(root.get(), light.get());
			std::uint32_t verts = 0;
			const auto add = [&](RE::BSGeometry* g, const Pose* pose) {
				if (!make.Add(g, pose)) return false;
				if (auto* tri = g->AsTriShape()) verts += tri->GetTrishapeRuntimeData().vertexCount;
				return true;
			};
			if (pendingHair) {
				const auto& biped = RE::PlayerCharacter::GetSingleton()->GetBiped(false);
				CopyBody(t, biped.get(), meshes, *pendingHair, [&](auto* g) { return add(g, nullptr); });
			} else {
				const auto& poses = Latest();
				for (auto* g : meshes) {
					const Pose* pose = nullptr;
					if (poses.token == t.token) {
						for (const auto& p : poses.list) if (p.source.get() == g) { pose = &p; break; }
					}
					if (pose && add(g, pose)) ++t.fitted;
					else ++t.skipped;
				}
			}
			if (make.Shapes() == 0) return false;
			SetFade(root.get(), 0.0f);
			at.translate = at.translate - back;
			root->local = parent->world.Invert() * at;
			parent->AttachChild(root.get(), true);
			RE::NiUpdateData ud{};
			root->Update(ud);
			root->Update(ud);
			if (light && make.Lit() > 0) {
				SetFade(light.get(), 0.0f);
				light->local = root->local;
				parent->AttachChild(light.get(), true);
				light->Update(ud);
				light->Update(ud);
			}
			make.Own();
			pair.root = root;
			if (make.Lit() > 0) pair.light = light;
			t.shapes += static_cast<int>(make.Shapes() + make.Lit());
			t.lit += static_cast<int>(make.Lit());
			t.colour = make.Colour();
			t.tint = make.Tint();
			t.bones += static_cast<int>(make.Nodes());
			t.verts += verts;
			if (!pendingHair) t.layers = StrandLayers(verts);
			return true;
		}

		bool Make(Trail& t, RE::NiAVObject* body, float share, const RE::NiPoint3& back)
		{
			const auto from = std::chrono::steady_clock::now();
			std::vector<RE::BSGeometry*> meshes, hair;
			Collect(body, meshes);
			Copy c;
			t.shapes = t.lit = t.bones = 0;
			t.verts = 0;
			t.layers = 1.0f;
			if (!MakeGroup(t, body, back, c, meshes, &hair)) return false;
			if (MakeGroup(t, body, back, c.hair, hair, nullptr)) c.layers = t.layers;
			c.parent = RE::NiPointer<RE::NiNode>(body->parent);
			c.share = share;
			t.copies.push_back(std::move(c));
			++t.made;
			const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - from).count();
			t.cost = t.cost > 0.0f ? std::lerp(t.cost, ms, 0.2f) : ms;
			t.slowest = std::max(t.slowest, ms);
			return true;
		}

		void TakeAway(Trail& t, Copy& c)
		{
			for (auto* p : { &c.hair, static_cast<Pair*>(&c) }) {
				if (p->light && p->light->parent) p->light->parent->DetachChild(p->light.get());
				if (p->root && p->root->parent) p->root->parent->DetachChild(p->root.get());
			}
			t.gone.push_back({ { c.root, c.light }, c.hair, 0 });
		}

		void LogTrail(Trail& t)
		{
			if (t.made > 0 && GetConfig().logDiagnostics) {
				logger::info("Afterimage: {} copies, each {} meshes ({} of them plain), {} vertices, {} bones; the slowest took {:.2f} ms; strength {:.2f}, brightness {:.2f}, color override {:.2f} at {:.0f}, blur {:.2f}, one copy drawn at up to {:.3f}, its plain part at up to {:.3f} in {:.2f} {:.2f} {:.2f} (the scene's tint {:.2f}, texture {})", t.made, t.shapes, t.lit, t.verts, t.bones, t.slowest,
					GetConfig().dodgeAfterimageStrength, Brightness(), Override(), GetConfig().dodgeAfterimageHue, GetConfig().dodgeAfterimageBlur, t.strongest, t.brightest, t.colour.red, t.colour.green, t.colour.blue, t.tint,
					t.lit > 0 && DarkTexture() != nullptr);
				logger::info("Afterimage trail totals: {} posed hair meshes, {} omitted under headgear, {} skipped, {:.1f} estimated layers per copy, {} headgear meshes, {} body slot meshes",
					t.fitted, t.covered, t.skipped, t.layers, t.head, t.armour);
			}
			t.fitted = t.covered = t.skipped = t.head = t.armour = 0;
			t.made = 0;
			t.slowest = t.strongest = t.brightest = 0.0f;
		}
	}

	void CaptureHair(RE::PlayerCharacter* pc)
	{
		static const bool installed = ::GetModuleHandleW(L"HairStrands.dll") != nullptr;
		if (!installed) return;
		auto& poses = Latest();
		const auto& cfg = GetConfig();
		float when{};
		if (!cfg.enabled || !cfg.dodgeAfterimage || !PlayerStep::Running(poses.token, when) || when > kTill) {
			poses.list.clear();
			return;
		}
		std::vector<RE::BSGeometry*> meshes;
		Collect(pc->Get3D(false), meshes);
		std::size_t used = 0;
		for (auto* g : meshes) {
			if (!DenseHair(g)) continue;
			auto* s = g->AsDynamicTriShape();
			const auto bytes = s->GetTrishapeRuntimeData().vertexCount * 16u;
			if (used == poses.list.size()) poses.list.emplace_back();
			auto& pose = poses.list[used];
			pose.data.resize(bytes);
			pose.source = RE::NiPointer<RE::BSDynamicTriShape>(s);
			auto& src = s->GetDynamicTrishapeRuntimeData();
			RE::BSSpinLockGuard guard(src.lock);
			if (!src.dynamicData || src.dataSize < bytes) continue;
			pose.buffer = src.dynamicData;
			std::memcpy(pose.data.data(), src.dynamicData, bytes);
			++used;
		}
		poses.list.resize(used);
	}

	void Update(float dt)
	{
		auto& t = Get();
		std::erase_if(t.gone, [](Gone& g) {
			if (++g.frames <= kKeepFrames) return false;
			g.hair.light.reset();
			g.hair.root.reset();
			g.body.light.reset();
			g.body.root.reset();
			return true;
		});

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
			const auto shown = [](RE::BSFadeNode* node) {
				for (auto& child : node->GetChildren()) {
					auto* g = child ? child->AsGeometry() : nullptr;
					if (!g) continue;
					auto* p = g->GetGeometryRuntimeData().shaderProperty.get();
					return p && p->renderPassList.head ? p->alpha : 0.0f;
				}
				return 0.0f;
			};
			t.strongest = std::max(t.strongest, shown(c.root.get()));
			if (c.light) t.brightest = std::max(t.brightest, shown(c.light.get()));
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
			const float left = std::pow(1.0f - c.age / kFade, 1.1f) * in * see;
			const float whole = std::clamp(cfg.dodgeAfterimageStrength, 0.0f, 0.99f) * left;
			c.drawn = 1.0f - std::pow(1.0f - whole, c.share);

			const float plain = c.light ? Plain() : 0.0f;
			const float base = c.drawn * (1.0f - plain) / std::max(0.01f, 1.0f - c.drawn * plain);
			SetFade(c.root.get(), base);
			if (c.light) SetFade(c.light.get(), c.drawn * plain);
			if (c.hair.root) {
				SetFade(c.hair.root.get(), StrandAlpha(c.hair.light ? base : c.drawn, c.layers));
				if (c.hair.light) SetFade(c.hair.light.get(), StrandAlpha(c.drawn * plain, c.layers));
			}
		}
		std::erase_if(t.copies, [](const Copy& c) { return c.age >= kFade; });
		if (t.copies.empty()) LogTrail(t);
	}

	void Reset()
	{
		Latest().list.clear();
		auto& t = Get();
		for (auto& c : t.copies) TakeAway(t, c);
		t.copies.clear();
		t.any = false;
		LogTrail(t);
	}
}
