// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "havok_clip_replacer.h"
#include "havok_pose_engine.h"

#include "config.h"
#include "offsets.h"
#include "tdm_builtin.h"

namespace RE
{
	class BSSynchronizedClipGenerator;
}

#include <cctype>
#include <cstring>

namespace VPC::ClipReplacer
{
	namespace
	{
		struct JsonVal
		{
			enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };
			Type type{ Type::kNull };
			bool b{ false };
			double num{ 0.0 };
			std::string str;
			std::vector<JsonVal> arr;
			std::unordered_map<std::string, JsonVal> obj;

			const JsonVal* Get(std::string_view k) const
			{
				if (type != Type::kObject) return nullptr;
				auto it = obj.find(std::string(k));
				return it != obj.end() ? &it->second : nullptr;
			}
			std::string Str(std::string_view k, std::string_view def = "") const
			{
				if (auto* v = Get(k); v && v->type == Type::kString) return v->str;
				return std::string(def);
			}
			bool Bool(std::string_view k, bool def = false) const
			{
				if (auto* v = Get(k); v && v->type == Type::kBool) return v->b;
				return def;
			}
			double Num(std::string_view k, double def = 0.0) const
			{
				if (auto* v = Get(k); v && v->type == Type::kNumber) return v->num;
				return def;
			}
		};

		struct JsonCursor
		{
			const char* p;
			const char* end;

			void SkipWS()
			{
				while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
			}
			bool Match(char c)
			{
				SkipWS();
				if (p < end && *p == c) { ++p; return true; }
				return false;
			}
			std::string ParseString()
			{
				SkipWS();
				if (p >= end || *p != '"') return {};
				++p;
				std::string out;
				while (p < end && *p != '"') {
					char c = *p++;
					if (c == '\\' && p < end) {
						char e = *p++;
						switch (e) {
						case 'n': out.push_back('\n'); break;
						case 'r': out.push_back('\r'); break;
						case 't': out.push_back('\t'); break;
						case '\\': out.push_back('\\'); break;
						case '"': out.push_back('"'); break;
						case '/': out.push_back('/'); break;
						default: out.push_back(e); break;
						}
					} else {
						out.push_back(c);
					}
				}
				if (p < end && *p == '"') ++p;
				return out;
			}
			JsonVal Parse()
			{
				SkipWS();
				if (p >= end) return {};
				char c = *p;
				if (c == '"') {
					JsonVal v; v.type = JsonVal::Type::kString; v.str = ParseString(); return v;
				}
				if (c == '{') {
					++p;
					JsonVal v; v.type = JsonVal::Type::kObject;
					if (Match('}')) return v;
					while (p < end) {
						auto key = ParseString();
						Match(':');
						v.obj.emplace(std::move(key), Parse());
						if (Match(',')) continue;
						Match('}');
						break;
					}
					return v;
				}
				if (c == '[') {
					++p;
					JsonVal v; v.type = JsonVal::Type::kArray;
					if (Match(']')) return v;
					while (p < end) {
						v.arr.push_back(Parse());
						if (Match(',')) continue;
						Match(']');
						break;
					}
					return v;
				}
				if (std::strncmp(p, "true", 4) == 0) { p += 4; JsonVal v; v.type = JsonVal::Type::kBool; v.b = true; return v; }
				if (std::strncmp(p, "false", 5) == 0) { p += 5; JsonVal v; v.type = JsonVal::Type::kBool; v.b = false; return v; }
				if (std::strncmp(p, "null", 4) == 0) { p += 4; return {}; }
				char* next = nullptr;
				double d = std::strtod(p, &next);
				if (next != p) {
					p = next;
					JsonVal v; v.type = JsonVal::Type::kNumber; v.num = d; return v;
				}
				++p;
				return {};
			}
		};

		struct OarRule
		{
			std::string name;
			std::int64_t priority{ 0 };
			bool isFirstPerson{ false };
			bool isUnderwater{ false };

			bool ownPack{ true };
			JsonVal conditions;
			std::unordered_map<std::string, std::string> clipMap;
		};

		struct ActiveClipEpoch
		{
			const char* animNamePtr{ nullptr };
			std::uint32_t lastEpoch{ 0 };
			std::uint32_t lastLoadGen{ 0 };
		};

		std::atomic<std::uint32_t> g_loadGeneration{ 0 };

		struct ProjectClipRegistry
		{
			std::uint16_t vanillaCount{ 0 };
			std::unordered_map<std::string, std::uint16_t> vanillaByRelPath;
			std::unordered_map<std::string, std::uint16_t> vanillaBySubPath;
			std::unordered_map<std::string, std::uint16_t> vanillaByFileName;
			std::unordered_map<std::string, std::uint16_t> allByRelPath;

			const RE::hkStringPtr* namesData{ nullptr };
			std::int32_t namesSize{ 0 };
			std::string projectName;
			std::string firstName;
			std::string lastName;

			bool characterProject{ false };
		};

		std::vector<OarRule> g_rules3P;
		std::vector<OarRule> g_rules1P;
		std::vector<std::string> g_extraClips3P;
		std::vector<std::string> g_extraClips1P;

		std::vector<std::pair<std::string, std::string>> g_replacements3P;
		std::vector<std::pair<std::string, std::string>> g_replacements1P;

		std::shared_mutex g_bindMutex;
		std::mutex g_clipStateMutex;
		std::unordered_map<const RE::hkbCharacterStringData*, ProjectClipRegistry> g_projectRegistries;

		std::unordered_set<const char*> g_ownAnimationNames;
		std::unordered_map<const RE::hkbClipGenerator*, ActiveClipEpoch> g_activeEpochs;
		std::atomic<std::uint32_t> g_swapLogCount{ 0 };

		std::unordered_set<const RE::hkbBehaviorGraph*> g_preloadedGraphs;

		std::unordered_map<const RE::hkbAnimationBindingSet*, std::unordered_set<std::uint16_t>> g_queuedMissingBindings;

		struct PersistentClipLoader
		{
			alignas(16) std::array<std::byte, 0x130> clipBuf{};
			RE::BSTSmartPointer<RE::BShkbAnimationGraph> graph;
			const RE::hkbBehaviorGraph* root{ nullptr };
			const RE::hkbCharacterStringData* sd{ nullptr };
			const RE::hkbAnimationBindingSet* set{ nullptr };
			std::uint16_t index{ 0 };
			bool loaded{ false };

			std::chrono::steady_clock::time_point firstPoll{};
			bool polled{ false };
			bool stuckLogged{ false };
			bool loadedLogged{ false };
			std::uint8_t stage{ 0 };
			std::uint64_t lastUserData{ 0 };
			std::uint32_t loadCalls{ 0 };
			bool loose{ false };
			std::uint32_t unheld{ 0 };
		};
		std::mutex g_loaderMutex;

		auto& g_persistentLoaders = *new std::vector<std::unique_ptr<PersistentClipLoader>>();
		std::unordered_set<const RE::hkbBehaviorGraph*> g_loggedLoadedGraphs;

		std::vector<std::unique_ptr<char[]>> g_stringArena;

		RE::BShkbAnimationGraph* GetAnimGraphFromContext(const RE::hkbContext& ctx)
		{
			if (!ctx.character) return nullptr;
			auto* graph = reinterpret_cast<RE::BShkbAnimationGraph*>(
				reinterpret_cast<std::uintptr_t>(ctx.character) - offsetof(RE::BShkbAnimationGraph, characterInstance));
			static const auto graphVtable = RE::VTABLE_BShkbAnimationGraph[0].address();
			std::uintptr_t vtable{};
			std::memcpy(&vtable, graph, sizeof(vtable));
			return vtable == graphVtable ? graph : nullptr;
		}

		std::string ToLowerBackslash(std::string_view sv)
		{
			std::string s(sv);
			for (char& ch : s) {
				if (ch == '/') ch = '\\';
				else ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			}
			return s;
		}

		std::string_view StripAnimationsPrefix(std::string_view rel) noexcept
		{
			constexpr std::string_view kPrefix = "animations\\";
			if (rel.size() > kPrefix.size() && rel.substr(0, kPrefix.size()) == kPrefix) {
				return rel.substr(kPrefix.size());
			}
			return rel;
		}

		std::string_view BaseFileName(std::string_view rel) noexcept
		{
			if (auto pos = rel.find_last_of('\\'); pos != std::string_view::npos) {
				return rel.substr(pos + 1);
			}
			return rel;
		}

		const char* AllocArenaString(std::string_view s)
		{
			auto buf = std::make_unique<char[]>(s.size() + 1);
			std::memcpy(buf.get(), s.data(), s.size());
			buf[s.size()] = '\0';
			const char* raw = buf.get();
			g_stringArena.push_back(std::move(buf));
			return raw;
		}

		struct AnimationNames
		{
			RE::hkStringPtr* data;
			std::int32_t size;
			std::uint32_t capacityAndFlags;
		};
		static_assert(sizeof(AnimationNames) == sizeof(RE::hkbCharacterStringData::animationNames));
		static_assert(offsetof(RE::hkbCharacterStringData, animationNames) == 0x30);
		static_assert(sizeof(RE::hkStringPtr) == sizeof(const char*));

		AnimationNames ReadAnimationNames(const RE::hkbCharacterStringData& stringData)
		{
			AnimationNames names{};
			std::memcpy(&names, &stringData.animationNames, sizeof(names));
			return names;
		}

		bool AppendAnimationPath(RE::hkbCharacterStringData& stringData, std::string_view path)
		{
			auto* alloc = RE::hkContainerHeapAllocator::GetSingleton();
			if (!alloc) return false;

			auto names = ReadAnimationNames(stringData);
			constexpr std::uint32_t capacityMask = 0x3FFFFFFFu;
			constexpr std::uint32_t dontDealloc = 0x80000000u;
			constexpr auto elementSize = static_cast<std::int32_t>(sizeof(RE::hkStringPtr));
			const auto oldCap = static_cast<std::int32_t>(names.capacityAndFlags & capacityMask);

			if (names.size < 0 || names.size >= std::numeric_limits<std::int16_t>::max() ||
				names.size > oldCap || (oldCap > 0 && !names.data)) return false;
			const char* str = AllocArenaString(path);
			if (names.size == oldCap) {
				const auto newCap = std::max(oldCap * 2, names.size + 64);
				auto bytes = newCap * elementSize;
				auto* newMem = static_cast<RE::hkStringPtr*>(alloc->BufAlloc(bytes));
				if (!newMem) return false;
				if (names.data) {
					std::memcpy(newMem, names.data, static_cast<std::size_t>(names.size) * elementSize);

					if ((names.capacityAndFlags & dontDealloc) == 0) {
						alloc->BufFree(names.data, oldCap * elementSize);
					}
				}
				names.data = newMem;
				names.capacityAndFlags = static_cast<std::uint32_t>(bytes / elementSize);
			}

			std::memcpy(&names.data[names.size++], &str, sizeof(str));
			std::memcpy(&stringData.animationNames, &names, sizeof(names));
			g_ownAnimationNames.insert(str);
			return true;
		}

		const ProjectClipRegistry* CurrentRegistry(const RE::hkbCharacterStringData* sd)
		{
			if (!sd) return nullptr;
			const auto it = g_projectRegistries.find(sd);
			if (it == g_projectRegistries.end()) return nullptr;
			const auto& reg = it->second;
			const auto names = ReadAnimationNames(*sd);
			if (names.data == reg.namesData && names.size == reg.namesSize) return &reg;
			auto same = [](const char* s, const std::string& want) { return s ? want == s : want.empty(); };
			if (reg.namesSize > 0 && names.data && names.size >= reg.namesSize && same(sd->name.c_str(), reg.projectName) &&
				same(names.data[0].c_str(), reg.firstName) && same(names.data[reg.namesSize - 1].c_str(), reg.lastName)) {
				return &reg;
			}
			static std::mutex s_logMutex;
			static std::unordered_set<const RE::hkbCharacterStringData*> s_logged;
			std::lock_guard logLock(s_logMutex);
			if (s_logged.size() < 64 && s_logged.insert(sd).second) {
				logger::warn("Clip registry for project {} at {:X} no longer matches its animation list (size {} -> {}); ignored "
							 "until the project is loaded again", reg.projectName, reinterpret_cast<std::uintptr_t>(sd), reg.namesSize, names.size);
			}
			return nullptr;
		}

		bool IsOwnCustomBinding(const RE::hkbCharacterStringData* sd, std::uint16_t index)
		{
			if (!sd) return false;
			std::shared_lock lk(g_bindMutex);
			const auto names = ReadAnimationNames(*sd);
			if (static_cast<std::int32_t>(index) >= names.size || !names.data) return false;
			const char* s = names.data[index].c_str();
			return s && g_ownAnimationNames.contains(s);
		}

		bool EvalCompare(double a, std::string_view op, double b)
		{
			if (op == ">=") return a >= b;
			if (op == ">") return a > b;
			if (op == "<=") return a <= b;
			if (op == "<") return a < b;
			if (op == "!=") return std::abs(a - b) > 1e-4;
			return std::abs(a - b) <= 1e-4;
		}

		bool EvalCondition(const JsonVal& cond, RE::Actor* actor, bool isFirstPerson);

		RE::TESForm* LookupOarForm(const JsonVal* ref)
		{
			if (!ref) return nullptr;
			const std::string plugin = ref->Str("pluginName");
			const std::string id = ref->Str("formID");
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh || plugin.empty() || id.empty()) return nullptr;
			char* end = nullptr;
			const auto local = std::strtoul(id.c_str(), &end, 16);
			if (!end || *end != '\0') return nullptr;
			return dh->LookupForm(static_cast<RE::FormID>(local & 0xFFFFFF), plugin);
		}

		bool ConditionSupported(const JsonVal& cond, std::string& firstUnsupported)
		{
			static const std::unordered_set<std::string> kKnown = { "AND", "OR", "XOR", "IsFirstPerson", "IsActorBase", "IsRace",
				"IsSneaking", "IsSprinting", "IsBlocking", "IsAttacking", "IsWeaponDrawn", "IsInCombat", "IsFemale", "IsInAir",
				"IsSwimming", "SubmergeLevel", "HasMagicEffect", "IsEquippedType", "IsMovementDirection" };
			const std::string type = cond.Str("condition");
			if (!kKnown.contains(type)) {
				firstUnsupported = type.empty() ? "<no condition name>" : type;
				return false;
			}
			if (type == "AND" || type == "OR" || type == "XOR") {
				if (auto* sub = cond.Get("Conditions"); sub && sub->type == JsonVal::Type::kArray) {
					for (const auto& c : sub->arr) {
						if (!ConditionSupported(c, firstUnsupported)) return false;
					}
				}
			}
			return true;
		}

		bool EvalConditionList(const JsonVal& arr, RE::Actor* actor, bool isFirstPerson, bool isOr)
		{
			if (arr.type != JsonVal::Type::kArray || arr.arr.empty()) return true;
			for (const auto& c : arr.arr) {
				bool ok = EvalCondition(c, actor, isFirstPerson);
				if (isOr && ok) return true;
				if (!isOr && !ok) return false;
			}
			return !isOr;
		}

		int MapEquippedType(RE::TESForm* item)
		{
			if (!item) return 0;
			if (auto* weap = item->As<RE::TESObjectWEAP>()) {
				switch (weap->GetWeaponType()) {
				case RE::WEAPON_TYPE::kHandToHandMelee: return 0;
				case RE::WEAPON_TYPE::kOneHandSword: return 1;
				case RE::WEAPON_TYPE::kOneHandDagger: return 2;
				case RE::WEAPON_TYPE::kOneHandAxe: return 3;
				case RE::WEAPON_TYPE::kOneHandMace: return 4;
				case RE::WEAPON_TYPE::kTwoHandSword: return 5;
				case RE::WEAPON_TYPE::kTwoHandAxe: return weap->HasKeywordString("WeapTypeWarhammer") ? 10 : 6;
				case RE::WEAPON_TYPE::kBow: return 7;
				case RE::WEAPON_TYPE::kStaff: return 8;
				case RE::WEAPON_TYPE::kCrossbow: return 9;
				default: return -1;
				}
			}
			if (item->Is(RE::FormType::Armor)) {
				auto* arm = item->As<RE::TESObjectARMO>();
				return (arm && arm->IsShield()) ? 11 : -1;
			}
			if (item->Is(RE::FormType::Scroll)) return 17;
			if (auto* spell = item->As<RE::SpellItem>()) {
				switch (spell->GetAssociatedSkill()) {
				case RE::ActorValue::kAlteration: return 12;
				case RE::ActorValue::kIllusion: return 13;
				case RE::ActorValue::kDestruction: return 14;
				case RE::ActorValue::kConjuration: return 15;
				case RE::ActorValue::kRestoration: return 16;
				default: return -1;
				}
			}
			if (item->Is(RE::FormType::Light)) return 18;
			return -1;
		}

		bool EvalCondition(const JsonVal& cond, RE::Actor* actor, bool isFirstPerson)
		{
			const bool neg = cond.Bool("negated", false);
			const auto type = cond.Str("condition");
			bool res = false;

			if (type == "OR") {
				if (auto* sub = cond.Get("Conditions")) res = EvalConditionList(*sub, actor, isFirstPerson, true);
			} else if (type == "AND") {
				if (auto* sub = cond.Get("Conditions")) res = EvalConditionList(*sub, actor, isFirstPerson, false);
			} else if (type == "XOR") {
				if (auto* sub = cond.Get("Conditions"); sub && sub->type == JsonVal::Type::kArray) {
					int trueCnt = 0;
					for (const auto& c : sub->arr) {
						if (EvalCondition(c, actor, isFirstPerson)) ++trueCnt;
					}
					res = (trueCnt == 1);
				}
			} else if (type == "IsFirstPerson") {
				auto* cam = RE::PlayerCamera::GetSingleton();
				res = isFirstPerson || (actor && actor->IsPlayerRef() && cam && cam->IsInFirstPerson());
			} else if (!actor) {
				res = false;
			} else if (type == "IsActorBase") {
				if (auto* ab = cond.Get("Actor base")) {
					if (ab->Str("formID") == "7" && ab->Str("pluginName") == "Skyrim.esm") {
						res = actor->IsPlayerRef();
					} else if (auto* f = LookupOarForm(ab)) {
						res = f == actor->GetActorBase();
					}
				}
			} else if (type == "IsRace") {
				auto* f = LookupOarForm(cond.Get("Race"));
				res = f && f == actor->GetRace();
			} else if (type == "IsSneaking") {
				res = actor->IsSneaking();
			} else if (type == "IsSprinting") {
				res = actor->AsActorState() && actor->AsActorState()->IsSprinting();
			} else if (type == "IsBlocking") {
				res = actor->IsBlocking();
			} else if (type == "IsAttacking") {
				res = actor->IsAttacking();
			} else if (type == "IsWeaponDrawn") {
				res = actor->AsActorState() && actor->AsActorState()->IsWeaponDrawn();
			} else if (type == "IsInCombat") {
				res = actor->IsInCombat();
			} else if (type == "IsFemale") {
				auto* npc = actor->GetActorBase();
				res = npc && npc->IsFemale();
			} else if (type == "IsInAir") {
				res = Offsets::InMidair(actor);
			} else if (type == "IsSwimming") {
				const bool engine = actor->AsActorState() && actor->AsActorState()->IsSwimming();
				res = actor->IsPlayerRef() ? PoseEngine::PlayerSwimLook(engine) : engine;
			} else if (type == "SubmergeLevel") {
				float lvl = 0.0f;
				if (auto* cell = actor->GetParentCell()) {
					using FnGetSub = float (*)(RE::Actor*, float, RE::TESObjectCELL*);
					static REL::Relocation<FnGetSub> getSub{ Offsets::GetSubmergeLevel };
					lvl = getSub(actor, actor->GetPosition().z, cell);
				}
				const bool swimming = actor->AsActorState() && actor->AsActorState()->IsSwimming();
				if (actor->IsPlayerRef() ? PoseEngine::PlayerSwimLook(swimming) : swimming) {
					lvl = std::max(lvl, 0.70f);
				}
				double rhs = 0.0;
				if (auto* nv = cond.Get("Numeric value")) rhs = nv->Num("value", 0.0);
				res = EvalCompare(lvl, cond.Str("Comparison", ">="), rhs);
			} else if (type == "HasMagicEffect") {
				if (auto* me = cond.Get("Magic effect")) {
					if (me->Str("pluginName") == "TrueDirectionalMovement.esp" && me->Str("formID") == "804") {
						res = static_cast<bool>(TDMBuiltin::GetCurrentTargetLock());
					} else if (auto* f = LookupOarForm(me); f && f->Is(RE::FormType::MagicEffect)) {
						auto* mt = actor->AsMagicTarget();
						res = mt && mt->HasMagicEffect(static_cast<RE::EffectSetting*>(f));
					}
				}
			} else if (type == "IsEquippedType") {
				bool left = cond.Bool("Left hand", false);
				int want = 0;
				if (auto* tv = cond.Get("Type")) want = static_cast<int>(tv->Num("value", 0.0));
				res = (MapEquippedType(actor->GetEquippedObject(left)) == want);
			} else if (type == "IsMovementDirection") {
				int wantDir = 0;
				if (auto* dv = cond.Get("Direction")) wantDir = static_cast<int>(dv->Num("value", 0.0));
				auto* st = actor->AsActorState();
				switch (wantDir) {
				case 0: res = !IsActorMoving(st); break;
				case 1: res = st && st->actorState1.movingForward != 0; break;
				case 2: res = st && st->actorState1.movingRight != 0; break;
				case 3: res = st && st->actorState1.movingBack != 0; break;
				case 4: res = st && st->actorState1.movingLeft != 0; break;
				default: res = IsActorMoving(st); break;
				}
			} else if (type == "Random") {
				res = true;
			}

			return neg ? !res : res;
		}

		using FnLoadClips = void (*)(
			RE::hkbCharacterStringData*, RE::hkbAnimationBindingSet*, void*,
			RE::hkbBehaviorGraph*, const char*, void*, std::uintptr_t);
		FnLoadClips g_origLoadClips{ nullptr };

		void ScanFolderClips(const std::filesystem::path& rootDir, const std::filesystem::path& animRoot, std::vector<std::string>& outList)
		{
			if (!std::filesystem::exists(rootDir)) return;
			for (const auto& entry : std::filesystem::recursive_directory_iterator(rootDir)) {
				if (!entry.is_regular_file()) continue;
				auto ext = ToLowerBackslash(entry.path().extension().string());
				if (ext != ".hkx") continue;
				if (entry.file_size() == 0) continue;

				auto rel = entry.path().lexically_relative(animRoot).string();
				std::string fullRel = "Animations\\" + rel;
				for (char& ch : fullRel) if (ch == '/') ch = '\\';
				outList.push_back(fullRel);
			}
		}

		JsonVal ReadJsonFile(const std::filesystem::path& p, bool& ok)
		{
			ok = false;
			std::ifstream in(p, std::ios::binary);
			if (!in) return {};
			std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			JsonCursor cur{ raw.data(), raw.data() + raw.size() };
			ok = true;
			return cur.Parse();
		}

		void ParseOarDirectory(const std::filesystem::path& oarDir, const std::filesystem::path& animRoot, bool isFirstPerson,
			std::vector<OarRule>& outRules, bool ownPack = true, std::vector<std::string>* clipsOut = nullptr)
		{
			if (!std::filesystem::exists(oarDir)) return;
			for (const auto& entry : std::filesystem::recursive_directory_iterator(oarDir)) {
				if (!entry.is_regular_file()) continue;
				if (ToLowerBackslash(entry.path().filename().string()) != "config.json") continue;
				bool ok = false;
				JsonVal root = ReadJsonFile(entry.path(), ok);
				if (!ok) continue;
				auto* conds = root.Get("conditions");

				if (!root.Get("priority") || !conds) continue;
				double priority = root.Num("priority", 0.0);
				bool disabled = root.Bool("disabled", false);
				{
					bool userOk = false;
					const JsonVal user = ReadJsonFile(entry.path().parent_path() / "user.json", userOk);
					if (userOk) {
						if (user.Get("priority")) priority = user.Num("priority", priority);
						if (user.Get("disabled")) disabled = user.Bool("disabled", disabled);
					}
				}
				if (!ownPack) {
					const std::string subName = root.Str("name", entry.path().parent_path().filename().string());
					if (disabled) {
						logger::info("OAR-format pack {}: disabled, skipped", subName);
						continue;
					}
					std::string unsupported;
					bool supported = true;
					if (conds->type == JsonVal::Type::kArray) {
						for (const auto& c : conds->arr) {
							if (!ConditionSupported(c, unsupported)) {
								supported = false;
								break;
							}
						}
					}
					if (!supported) {
						logger::warn("OAR-format pack {}: skipped, condition {} is not supported by the built-in replacer (install "
									 "Open Animation Replacer for it)", subName, unsupported);
						continue;
					}
				} else if (disabled) {
					logger::info("VPC animation pack {}: off (user.json)", root.Str("name", entry.path().parent_path().filename().string()));
					continue;
				}

				OarRule rule;
				rule.priority = static_cast<std::int64_t>(priority);
				rule.isFirstPerson = isFirstPerson;
				rule.ownPack = ownPack;
				rule.conditions = *conds;

				auto subDir = entry.path().parent_path();
				const auto loDir = ToLowerBackslash(subDir.string());
				rule.name = root.Str("name", subDir.filename().string());

				rule.isUnderwater = (loDir.find("underwater movement") != std::string::npos || loDir.find("underwater attacks") != std::string::npos ||
					loDir.find("underwaterlocomotion") != std::string::npos || loDir.find("underwaterswimattacks") != std::string::npos);

				for (std::filesystem::recursive_directory_iterator it(subDir), end; it != end; ++it) {
					if (it->is_directory()) {
						if (std::filesystem::exists(it->path() / "config.json")) {
							it.disable_recursion_pending();
						}
						continue;
					}
					if (!it->is_regular_file()) continue;
					if (ToLowerBackslash(it->path().extension().string()) != ".hkx") continue;
					if (it->file_size() == 0) continue;
					auto relToSub = ToLowerBackslash(it->path().lexically_relative(subDir).string());
					auto animRel = ToLowerBackslash("Animations\\" + it->path().lexically_relative(animRoot).string());
					rule.clipMap.emplace(relToSub, animRel);
					if (clipsOut) {
						std::string fullRel = "Animations\\" + it->path().lexically_relative(animRoot).string();
						for (char& ch : fullRel) if (ch == '/') ch = '\\';
						clipsOut->push_back(std::move(fullRel));
					}
				}
				if (!rule.clipMap.empty()) {
					if (!ownPack) logger::info("OAR-format pack {}: {} clips, priority {}", rule.name, rule.clipMap.size(), rule.priority);
					outRules.push_back(std::move(rule));
				}
			}
			std::sort(outRules.begin(), outRules.end(), [](const OarRule& a, const OarRule& b) {
				return a.priority > b.priority;
			});
		}

		void HookedLoadClips(
			RE::hkbCharacterStringData* a_stringData,
			RE::hkbAnimationBindingSet* a_bindingSet,
			void* a_arg3,
			RE::hkbBehaviorGraph* a_behaviorGraph,
			const char* a_projectName,
			void* a_scatterTable,
			std::uintptr_t a_arg7)
		{
			std::int32_t vanillaCount = 0;
			if (a_stringData) {
				vanillaCount = ReadAnimationNames(*a_stringData).size;
			}

			bool characterProject = false;
			if (a_stringData && a_projectName) {
				const auto path = ToLowerBackslash(a_projectName);
				const auto* name = a_stringData->name.c_str();
				const auto project = name ? ToLowerBackslash(name) : std::string{};
				const bool is1P = path.find("_1stperson") != std::string::npos || project.find("firstperson") != std::string::npos;
				const bool isHuman3P = !is1P && (project.find("defaultmale") != std::string::npos ||
					project.find("defaultfemale") != std::string::npos || path.find("defaultmale") != std::string::npos ||
					path.find("defaultfemale") != std::string::npos);
				characterProject = isHuman3P || is1P;

				if (isHuman3P || is1P) {
					std::unique_lock lk(g_bindMutex);
					std::unordered_set<std::string> existing;
					const auto names = ReadAnimationNames(*a_stringData);
					for (std::int32_t i = 0; i < names.size; ++i) {
						if (auto* cs = names.data[i].c_str()) {
							existing.insert(ToLowerBackslash(cs));
						}
					}
					const auto& extras = is1P ? g_extraClips1P : g_extraClips3P;
					std::int32_t added = 0;
					for (const auto& p : extras) {
						std::string lo = ToLowerBackslash(p);
						if (!existing.contains(lo) && AppendAnimationPath(*a_stringData, p)) {
							existing.insert(lo);
							++added;
						}
					}
					if (added > 0) {
						logger::info("LoadClips ({}): vanilla={} registered {} custom animations (total={})",
							name ? name : a_projectName, vanillaCount, added, ReadAnimationNames(*a_stringData).size);
					}
				}
			}

			g_origLoadClips(a_stringData, a_bindingSet, a_arg3, a_behaviorGraph, a_projectName, a_scatterTable, a_arg7);

			if (a_stringData) {
				std::unique_lock lk(g_bindMutex);
				if (a_bindingSet) {
					g_queuedMissingBindings.erase(a_bindingSet);
				}
				auto& reg = g_projectRegistries[a_stringData];
				reg.vanillaCount = static_cast<std::uint16_t>(std::clamp<std::int32_t>(
					vanillaCount, 0, std::numeric_limits<std::int16_t>::max()));
				reg.vanillaByRelPath.clear();
				reg.vanillaBySubPath.clear();
				reg.vanillaByFileName.clear();
				reg.allByRelPath.clear();

				const auto names = ReadAnimationNames(*a_stringData);

				auto copyName = [](const RE::hkStringPtr& s) { return s.c_str() ? std::string(s.c_str()) : std::string{}; };
				reg.namesData = names.data;
				reg.namesSize = names.size;
				reg.projectName = a_stringData->name.c_str() ? a_stringData->name.c_str() : "";
				reg.firstName = names.size > 0 && names.data ? copyName(names.data[0]) : std::string{};
				reg.lastName = names.size > 0 && names.data ? copyName(names.data[names.size - 1]) : std::string{};
				reg.characterProject = characterProject;
				for (std::int32_t i = 0; i < names.size && i < std::numeric_limits<std::int16_t>::max(); ++i) {
					if (auto* cs = names.data[i].c_str()) {
						const std::uint16_t idx = static_cast<std::uint16_t>(i);
						const std::string rel = ToLowerBackslash(cs);
						reg.allByRelPath[rel] = idx;
						if (i < vanillaCount) {
							reg.vanillaByRelPath.try_emplace(rel, idx);
							reg.vanillaBySubPath.try_emplace(std::string(StripAnimationsPrefix(rel)), idx);
							reg.vanillaByFileName.try_emplace(std::string(BaseFileName(rel)), idx);
						}
					}
				}

				const auto* projName = a_stringData->name.c_str();
				const std::string projLower = projName ? ToLowerBackslash(projName) : std::string{};
				const bool proj1P = projLower.find("firstperson") != std::string::npos ||
					(a_projectName && ToLowerBackslash(a_projectName).find("_1stperson") != std::string::npos);
				int aliased = 0;
				for (const auto& [orig, repl] : proj1P ? g_replacements1P : g_replacements3P) {
					const auto r = reg.allByRelPath.find(ToLowerBackslash(repl));
					const auto o = reg.allByRelPath.find(orig);
					if (r == reg.allByRelPath.end() || o == reg.allByRelPath.end() || o->second < reg.vanillaCount) continue;
					o->second = r->second;
					++aliased;
				}
				if (aliased > 0) {
					logger::info("VPC Replacements ({}): {} of VPC's own animations replaced", projName ? projName : "?", aliased);
				}
			}
		}

		RE::hkaAnimationBinding* GetLoadedBinding(const RE::hkbAnimationBindingSet& set, std::uint16_t index)
		{
			if (index >= set.bindings.size()) return nullptr;
			auto* entry = reinterpret_cast<const std::uint8_t*>(set.bindings[index]);
			return entry ? *reinterpret_cast<RE::hkaAnimationBinding* const*>(entry + 0x10) : nullptr;
		}

		RE::hkbAnimationBindingSet* GetBindingSet(const RE::hkbCharacter& character)
		{
			if (auto* activeSet = character.animationBindingSet.get()) {
				return static_cast<RE::hkbAnimationBindingSet*>(activeSet);
			}
			return character.setup ? character.setup->animationBindingSet.get() : nullptr;
		}

		RE::AnimationFileManagerSingleton* GetAnimFileManager()
		{
			REL::Relocation<RE::AnimationFileManagerSingleton**> singleton{ Offsets::AnimationFileManagerSingleton };
			return *singleton.get();
		}

		void InitClipBuffer(PersistentClipLoader& entry)
		{
			entry.clipBuf.fill(std::byte{ 0 });
			const float speed = 1.0f;
			const std::uint8_t mode = 1;
			std::memcpy(entry.clipBuf.data() + offsetof(RE::hkbClipGenerator, playbackSpeed), &speed, sizeof(speed));
			std::memcpy(entry.clipBuf.data() + offsetof(RE::hkbClipGenerator, animationBindingIndex), &entry.index, sizeof(entry.index));
			std::memcpy(entry.clipBuf.data() + offsetof(RE::hkbClipGenerator, mode), &mode, sizeof(mode));

			if (entry.graph) {
				auto* bgRef = *reinterpret_cast<RE::hkReferencedObject* const*>(
					reinterpret_cast<const std::uint8_t*>(&entry.graph->characterInstance) + 0x58);
				if (bgRef) {
					bgRef->AddReference();
					std::memcpy(entry.clipBuf.data() + 0x108, &bgRef, sizeof(bgRef));
				}
			}
		}

		void EnqueueOnMainThread(PersistentClipLoader& entry)
		{
			auto* manager = GetAnimFileManager();
			if (!manager || !entry.graph) return;
			std::uint64_t userData = 0;
			std::memcpy(&userData, entry.clipBuf.data() + 0x30, sizeof(userData));
			if (userData != 0) return;

			using QueueFn = std::int32_t (*)(RE::AnimationFileManagerSingleton*, const RE::hkbContext&,
				RE::hkbClipGenerator*, RE::BSSynchronizedClipGenerator*);
			const auto queue = reinterpret_cast<QueueFn>((*reinterpret_cast<const std::uintptr_t* const*>(manager))[1]);
			alignas(RE::hkbContext) std::array<std::byte, sizeof(RE::hkbContext)> context{};
			auto* characterPtr = &entry.graph->characterInstance;
			std::memcpy(context.data(), &characterPtr, sizeof(characterPtr));
			const auto& ctx = *reinterpret_cast<const RE::hkbContext*>(context.data());
			queue(manager, ctx, reinterpret_cast<RE::hkbClipGenerator*>(entry.clipBuf.data()), nullptr);
		}

		bool PollEntryOnMainThread(PersistentClipLoader& entry)
		{
			if (entry.loaded && (!entry.loose || ++entry.unheld % 30 != 0)) return true;
			if (!entry.polled) {
				entry.polled = true;
				entry.firstPoll = std::chrono::steady_clock::now();
			}
			if (!entry.graph) { entry.stage = 1; return false; }
			auto& character = entry.graph->characterInstance;
			auto* data = character.setup ? character.setup->data.get() : nullptr;
			if (character.behaviorGraph.get() != entry.root || !data || data->stringData.get() != entry.sd) {
				entry.stage = 2;
				return false;
			}
			auto* set = GetBindingSet(character);
			if (!set || entry.index >= set->bindings.size()) { entry.stage = 3; return false; }

			constexpr std::uint64_t kHeld = 0xC;
			const auto stateOf = [&entry] {
				std::uint64_t v = 0;
				std::memcpy(&v, entry.clipBuf.data() + 0x30, sizeof(v));
				return v;
			};
			if (entry.loose && !GetLoadedBinding(*set, entry.index)) {
				entry.loaded = entry.loose = false;
				entry.unheld = 0;
			}
			if (stateOf() == kHeld && GetLoadedBinding(*set, entry.index)) {
				if (entry.loose) {
					entry.loose = false;
					return true;
				}
				std::unique_lock lk(g_bindMutex);
				if (auto qIt = g_queuedMissingBindings.find(set); qIt != g_queuedMissingBindings.end()) {
					qIt->second.erase(entry.index);
				}
				entry.loaded = true;
				g_loadGeneration.fetch_add(1);
				return true;
			}

			std::uint64_t userData = 0;
			std::memcpy(&userData, entry.clipBuf.data() + 0x30, sizeof(userData));
			if (userData == 0) {
				EnqueueOnMainThread(entry);
				std::memcpy(&userData, entry.clipBuf.data() + 0x30, sizeof(userData));
			}

			entry.lastUserData = userData;
			if (userData != 8) entry.stage = 4;
			if (userData == 8) {
				if (auto* manager = GetAnimFileManager()) {
					using LoadFn = bool (*)(RE::AnimationFileManagerSingleton*, const RE::hkbContext&,
						RE::hkbClipGenerator*, RE::BSSynchronizedClipGenerator*);
					const auto load = reinterpret_cast<LoadFn>((*reinterpret_cast<const std::uintptr_t* const*>(manager))[2]);
					alignas(RE::hkbContext) std::array<std::byte, sizeof(RE::hkbContext)> context{};
					auto* characterPtr = &character;
					std::memcpy(context.data(), &characterPtr, sizeof(characterPtr));
					const auto& ctx = *reinterpret_cast<const RE::hkbContext*>(context.data());
					++entry.loadCalls;
					entry.stage = load(manager, ctx, reinterpret_cast<RE::hkbClipGenerator*>(entry.clipBuf.data()), nullptr) ? 6 : 5;
				}
			}

			if (entry.loose) {
				entry.loose = stateOf() != kHeld;
				return true;
			}
			if (GetLoadedBinding(*set, entry.index) && (stateOf() == kHeld || ++entry.unheld > 120)) {
				entry.lastUserData = stateOf();
				entry.loose = entry.lastUserData != kHeld;
				if (static int s_logs = 0; entry.loose && s_logs++ < 20) {
					logger::warn("Overlay clip [{}] is there but not held (state {}, {} loads)", entry.index, entry.lastUserData, entry.loadCalls);
				}
				std::unique_lock lk(g_bindMutex);
				if (auto qIt = g_queuedMissingBindings.find(set); qIt != g_queuedMissingBindings.end()) {
					qIt->second.erase(entry.index);
				}
				entry.loaded = true;
				g_loadGeneration.fetch_add(1);
				return true;
			}
			return false;
		}

		void CleanupLoader(PersistentClipLoader& entry)
		{
			std::uint64_t userData = 0;
			std::memcpy(&userData, entry.clipBuf.data() + 0x30, sizeof(userData));
			RE::hkReferencedObject* bgRef = nullptr;
			std::memcpy(&bgRef, entry.clipBuf.data() + 0x108, sizeof(bgRef));
			if (userData != 0 && bgRef != nullptr) {
				if (auto* manager = GetAnimFileManager()) {
					using UnloadFn = void (*)(RE::AnimationFileManagerSingleton*, const RE::hkbContext&,
						RE::hkbClipGenerator*, RE::BSSynchronizedClipGenerator*);
					const auto unload = reinterpret_cast<UnloadFn>((*reinterpret_cast<const std::uintptr_t* const*>(manager))[3]);
					alignas(RE::hkbCharacter) std::array<std::byte, sizeof(RE::hkbCharacter)> charStub{};
					std::memcpy(charStub.data() + 0x58, &bgRef, sizeof(bgRef));
					alignas(RE::hkbContext) std::array<std::byte, sizeof(RE::hkbContext)> context{};
					auto* characterPtr = reinterpret_cast<RE::hkbCharacter*>(charStub.data());
					std::memcpy(context.data(), &characterPtr, sizeof(characterPtr));
					const auto& ctx = *reinterpret_cast<const RE::hkbContext*>(context.data());
					unload(manager, ctx, reinterpret_cast<RE::hkbClipGenerator*>(entry.clipBuf.data()), nullptr);
				}
			}
			for (const std::size_t off : { std::size_t{ 0x108 }, std::size_t{ 0x88 }, std::size_t{ 0x50 } }) {
				RE::hkReferencedObject* ref = nullptr;
				std::memcpy(&ref, entry.clipBuf.data() + off, sizeof(ref));
				if (ref) {
					RE::hkReferencedObject* zero = nullptr;
					std::memcpy(entry.clipBuf.data() + off, &zero, sizeof(zero));
					ref->RemoveReference();
				}
			}
		}

		void RegisterCustomClipLoadersOnMainThread(
			const RE::BSTSmartPointer<RE::BShkbAnimationGraph>& graph,
			const RE::hkbBehaviorGraph* root,
			const RE::hkbCharacterStringData* sd,
			const std::vector<std::uint16_t>& indices)
		{
			if (!graph || !root || !sd) return;
			auto& current = graph->characterInstance;
			auto* data = current.setup ? current.setup->data.get() : nullptr;
			if (current.behaviorGraph.get() != root || !data || data->stringData.get() != sd) return;
			auto* set = GetBindingSet(current);
			if (!set) return;

			std::size_t newlyAdded = 0;
			{
				std::lock_guard lk(g_loaderMutex);
				for (const auto index : indices) {
					if (index >= set->bindings.size()) continue;
					bool exists = false;
					for (const auto& existing : g_persistentLoaders) {
						if (existing && existing->root == root && existing->sd == sd && existing->index == index) {
							exists = true;
							break;
						}
					}
					if (exists) continue;
					auto loader = std::make_unique<PersistentClipLoader>();
					loader->graph = graph;
					loader->root = root;
					loader->sd = sd;
					loader->set = set;
					loader->index = index;
					InitClipBuffer(*loader);
					EnqueueOnMainThread(*loader);
					g_persistentLoaders.push_back(std::move(loader));
					++newlyAdded;
				}
			}
			if (const auto& cfg = GetConfig(); cfg.logDiagnostics && newlyAdded > 0) {
				logger::info("Queued {} overlay animations from the active Havok binding set", newlyAdded);
			}
		}

		std::uint16_t LookupBindingIndexNoLoad(const RE::hkbContext& ctx, std::string_view relHkxPath)
		{
			if (!ctx.character || !ctx.character->setup) return static_cast<std::uint16_t>(-1);
			auto* data = ctx.character->setup->data.get();
			auto* sd = data ? data->stringData.get() : nullptr;
			if (!sd) return static_cast<std::uint16_t>(-1);

			const std::string key = ToLowerBackslash(relHkxPath);
			std::shared_lock lk(g_bindMutex);
			if (const auto* reg = CurrentRegistry(sd)) {
				auto jt = reg->allByRelPath.find(key);
				if (jt != reg->allByRelPath.end()) return jt->second;
			}
			return static_cast<std::uint16_t>(-1);
		}
	}

	void Install()
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled || !cfg.clipReplacer) {
			logger::info("ClipReplacer disabled via INI (bEnabled={}, bClipReplacer={})", cfg.enabled, cfg.clipReplacer);
			return;
		}

		const std::filesystem::path root3P{ L"Data/meshes/actors/character/animations" };
		const std::filesystem::path root1P{ L"Data/meshes/actors/character/_1stperson/animations" };

		if (cfg.poseEngine) {
			ScanFolderClips(root3P / "VPC/Dodge", root3P, g_extraClips3P);
			ScanFolderClips(root3P / "VPC/Slide", root3P, g_extraClips3P);
			ScanFolderClips(root1P / "VPC/Slide", root1P, g_extraClips1P);
			ScanFolderClips(root3P / "VPC/Swim", root3P, g_extraClips3P);
			ScanFolderClips(root3P / "VPC/Jump", root3P, g_extraClips3P);
			ScanFolderClips(root3P / "VPC/LeftCombo", root3P, g_extraClips3P);
			ScanFolderClips(root1P / "VPC/Dodge", root1P, g_extraClips1P);
			ScanFolderClips(root1P / "VPC/Swim", root1P, g_extraClips1P);
			ScanFolderClips(root3P / "JLHA", root3P, g_extraClips3P);
			ScanFolderClips(root1P / "JLHA", root1P, g_extraClips1P);

			auto scanReplacements = [](const std::filesystem::path& animRoot, std::vector<std::string>& clips,
										std::vector<std::pair<std::string, std::string>>& out) {
				const auto replRoot = animRoot / "VPC Replacements";
				std::error_code ec;
				if (!std::filesystem::is_directory(replRoot, ec)) return;
				for (std::filesystem::recursive_directory_iterator it(replRoot, ec), end; !ec && it != end; it.increment(ec)) {
					if (!it->is_regular_file(ec) || ToLowerBackslash(it->path().extension().string()) != ".hkx" ||
						it->file_size(ec) == 0) continue;
					std::string below = it->path().lexically_relative(replRoot).string();
					for (char& ch : below) if (ch == '/') ch = '\\';
					const std::string belowLower = ToLowerBackslash(below);
					const std::string orig = "animations\\" + belowLower;
					const bool known = std::filesystem::exists(animRoot / below, ec);
					if (!belowLower.starts_with("vpc\\") || !known) {
						logger::warn("VPC Replacements: {} ignored ({})", below,
							belowLower.starts_with("vpc\\") ? "no VPC animation at that path" : "only animations under VPC\\ can be replaced here; use an OAR-format pack");
						continue;
					}
					const std::string repl = "Animations\\VPC Replacements\\" + below;
					clips.push_back(repl);
					out.emplace_back(orig, repl);
					logger::info("VPC Replacements: Animations\\{} -> {}", below, repl);
				}
			};
			scanReplacements(root3P, g_extraClips3P, g_replacements3P);
			scanReplacements(root1P, g_extraClips1P, g_replacements1P);
		}

		if (GetExternalMods().UseBuiltinClipReplacer()) {
			auto scanPacks = [](const std::filesystem::path& animRoot, bool firstPerson, std::vector<std::string>& clips, std::vector<OarRule>& rules) {
				const auto oarRoot = animRoot / "OpenAnimationReplacer";
				std::error_code ec;
				if (!std::filesystem::is_directory(oarRoot, ec)) return;
				for (const auto& dir : std::filesystem::directory_iterator(oarRoot, ec)) {
					if (!dir.is_directory()) continue;
					if (dir.path().filename().string().starts_with("VanillaPlusControls")) {
						ScanFolderClips(dir.path(), animRoot, clips);
						ParseOarDirectory(dir.path(), animRoot, firstPerson, rules);
					} else {
						ParseOarDirectory(dir.path(), animRoot, firstPerson, rules, false, &clips);
					}
				}
				std::sort(rules.begin(), rules.end(), [](const OarRule& a, const OarRule& b) { return a.priority > b.priority; });
			};
			scanPacks(root3P, false, g_extraClips3P, g_rules3P);
			scanPacks(root1P, true, g_extraClips1P, g_rules1P);
			logger::info("Built-in ClipReplacer active (no OAR DLL): 3P clips={} rules={} | 1P clips={} rules={}",
				g_extraClips3P.size(), g_rules3P.size(), g_extraClips1P.size(), g_rules1P.size());
		} else {
			const auto& mods = GetExternalMods();
			logger::info("External {} detected: built-in clip replacer off; keeping {} internal 3P + {} 1P clips registered",
				mods.hasOAR ? "OpenAnimationReplacer.dll" : "DynamicAnimationReplacer.dll", g_extraClips3P.size(), g_extraClips1P.size());
			if (!mods.hasOAR) {
				logger::warn("DynamicAnimationReplacer.dll without Open Animation Replacer: VPC's OAR-format animation packs (jump, "
							 "landing, calm arm, 1H sprint ...) are not played; install Open Animation Replacer for them");
			}
		}

		REL::Relocation<std::uintptr_t> target{ Offsets::LoadClipsCaller };
		g_origLoadClips = Offsets::InstallVerifiedCall("LoadClips", target.address() + Offsets::LoadClipsCallOffset(),
			Offsets::LoadClipsCallee.address(), &HookedLoadClips, !REL::Module::IsAE());
	}

	void OnDataLoaded()
	{
	}

	void ResetState()
	{
		std::vector<std::unique_ptr<PersistentClipLoader>> oldLoaders;
		{
			std::lock_guard lk(g_loaderMutex);
			oldLoaders = std::move(g_persistentLoaders);
			g_loggedLoadedGraphs.clear();
		}
		for (auto& entry : oldLoaders) {
			if (entry) CleanupLoader(*entry);
		}
		oldLoaders.clear();
		{
			std::unique_lock lk(g_bindMutex);
			g_preloadedGraphs.clear();
			g_queuedMissingBindings.clear();
		}
		{
			std::lock_guard lk(g_clipStateMutex);
			g_activeEpochs.clear();
		}
		g_swapLogCount = 0;
	}

	void ScheduleCustomClipPreload(RE::BShkbAnimationGraph& graph)
	{
		if (!g_origLoadClips) return;
		auto* tasks = SKSE::GetTaskInterface();
		auto& character = graph.characterInstance;
		auto* root = character.behaviorGraph.get();
		auto* data = character.setup ? character.setup->data.get() : nullptr;
		auto* sd = data ? data->stringData.get() : nullptr;
		if (!tasks || !root || !sd) return;

		std::vector<std::uint16_t> toLoad;

		{
			std::shared_lock lk(g_bindMutex);
			if (g_preloadedGraphs.contains(root)) return;
			const auto* reg = CurrentRegistry(sd);
			if (!reg || !reg->characterProject) return;
		}
		{
			std::unique_lock lk(g_bindMutex);
			if (g_preloadedGraphs.contains(root)) return;
			const auto* reg = CurrentRegistry(sd);
			if (!reg || !reg->characterProject) return;
			g_preloadedGraphs.insert(root);
			for (const auto& [relPath, idx] : reg->allByRelPath) {
				if (relPath.find("\\vpc\\dodge\\") != std::string::npos ||
					relPath.find("\\vpc\\swim\\") != std::string::npos ||
					relPath.find("\\vpc\\jump\\") != std::string::npos ||
					relPath.find("\\vpc\\leftcombo\\") != std::string::npos ||

					relPath.find("\\openanimationreplacer\\vanillapluscontrols - one-handed sprint") != std::string::npos ||
					relPath.find("\\openanimationreplacer\\vanillapluscontrols - unarmed guard") != std::string::npos ||
					relPath.find("\\openanimationreplacer\\vanillapluscontrols - dual wield guard") != std::string::npos ||
					relPath.find("\\openanimationreplacer\\vanillapluscontrols - sprint1h\\") != std::string::npos ||
					relPath.find("\\openanimationreplacer\\vanillapluscontrols - unarmedblock\\") != std::string::npos ||
					relPath.find("\\openanimationreplacer\\vanillapluscontrols - dualwieldblock\\") != std::string::npos ||
					relPath == "animations\\sneak1hm_idle.hkx" ||
					relPath == "animations\\sneakrun_forward.hkx" ||
					relPath.find("\\jlha\\") != std::string::npos ||
					relPath == "animations\\mt_jumpfall.hkx" ||
					relPath == "animations\\mt_runforward.hkx" ||
					relPath == "animations\\female\\mt_sprintforward.hkx" ||
					relPath == "animations\\male\\mt_sprintforward.hkx" ||

					relPath == "animations\\mt_sprintforwardsword.hkx" || relPath == "animations\\2hm_sprintforwardsword.hkx" ||
					relPath == "animations\\dw_sprintforwardsword.hkx" ||
					relPath == "animations\\mt_sprintforward.hkx" || relPath == "animations\\bow_sprint.hkx" ||
					relPath == "animations\\tor_blockidle.hkx" ||
					relPath == "animations\\torch_sprintforward.hkx" ||
					relPath == "animations\\mt_idle.hkx" ||
					relPath == "animations\\male\\mt_idle.hkx" ||
					relPath == "animations\\female\\mt_idle.hkx" ||
					relPath == "animations\\1hm_idle.hkx" ||
					relPath == "animations\\1hm_walkforward.hkx" ||
					relPath == "animations\\1hm_runforward.hkx" ||
					relPath.ends_with("\\player, weapon drawn\\1hm_idle.hkx") ||
					relPath.ends_with("\\player, weapon drawn\\1hm_walkforward.hkx") ||
					relPath.ends_with("\\player, weapon drawn\\1hm_runforward.hkx") ||
					relPath.ends_with("\\uc_2100001010\\1hm_idle.hkx") ||
					relPath.ends_with("\\uc_2100001010\\1hm_walkforward.hkx") ||
					relPath.ends_with("\\uc_2100001010\\1hm_runforward.hkx") ||

					((relPath.starts_with("animations\\mag_walk") || relPath.starts_with("animations\\mag_run")) &&
						relPath.find('\\', 11) == std::string::npos)) {
					toLoad.push_back(idx);
				}
			}
		}

		if (toLoad.empty()) return;
		tasks->AddTask([graph = RE::BSTSmartPointer<RE::BShkbAnimationGraph>{ &graph },
		                 root, sd, indices = std::move(toLoad)] {
			RegisterCustomClipLoadersOnMainThread(graph, root, sd, indices);
		});
	}

	void PollPendingLoads()
	{
		if (!g_origLoadClips) return;
		std::unique_lock lk(g_loaderMutex);
		if (g_persistentLoaders.empty()) return;

		std::unordered_map<const RE::hkbBehaviorGraph*, std::pair<std::size_t, std::size_t>> graphProgress;
		for (auto& entry : g_persistentLoaders) {
			if (!entry) continue;
			if (!entry->loaded || entry->loose) {
				PollEntryOnMainThread(*entry);
			}
			auto& prog = graphProgress[entry->root];
			++prog.first;
			if (entry->loaded) ++prog.second;

			if (GetConfig().logDiagnostics && entry->polled && entry->sd) {
				auto nameOf = [&]() -> std::string {
					if (!entry->loaded && entry->stage <= 2) return "?";
					const auto names = ReadAnimationNames(*entry->sd);
					if (static_cast<std::int32_t>(entry->index) < names.size && names.data && names.data[entry->index].c_str()) {
						return names.data[entry->index].c_str();
					}
					return "?";
				};
				if (entry->loaded && !entry->loadedLogged) {
					entry->loadedLogged = true;
					logger::info("Overlay clip loaded: [{}] {}", entry->index, nameOf());
				} else if (!entry->loaded && !entry->stuckLogged &&
						   std::chrono::steady_clock::now() - entry->firstPoll > std::chrono::seconds(2)) {
					entry->stuckLogged = true;
					logger::warn("Overlay clip NOT loaded after 2s: [{}] {} stage={} userData={} loadCalls={}",
						entry->index, nameOf(), entry->stage, entry->lastUserData, entry->loadCalls);
				}
			}
		}

		if (GetConfig().logDiagnostics) {
			for (const auto& [root, prog] : graphProgress) {
				if (prog.first > 0 && prog.second == prog.first && g_loggedLoadedGraphs.insert(root).second) {
					logger::info("Loaded and pinned {} custom overlay bindings", prog.second);
				}
			}
		}

		std::vector<std::unique_ptr<PersistentClipLoader>> released;
		std::vector<const RE::hkbBehaviorGraph*> forgottenRoots;
		static std::uint32_t s_pruneTick = 0;
		if ((++s_pruneTick & 31) == 0) {
			std::unordered_map<const RE::BShkbAnimationGraph*, std::uint32_t> ourRefs;
			for (const auto& entry : g_persistentLoaders) {
				if (entry && entry->graph) ++ourRefs[entry->graph.get()];
			}
			const auto now = std::chrono::steady_clock::now();
			auto done = [&](const PersistentClipLoader& e) {
				if (!e.graph) return true;
				const RE::BSIntrusiveRefCounted& counted = *e.graph;
				if (*reinterpret_cast<const volatile std::uint32_t*>(&counted) <= ourRefs[e.graph.get()]) return true;
				return !e.loaded && (e.stage == 1 || e.stage == 2) && e.polled && now - e.firstPoll > std::chrono::seconds(2);
			};
			if (std::any_of(g_persistentLoaders.begin(), g_persistentLoaders.end(), [&](const auto& e) { return !e || done(*e); })) {
				std::vector<std::unique_ptr<PersistentClipLoader>> kept;
				kept.reserve(g_persistentLoaders.size());
				for (auto& entry : g_persistentLoaders) {
					if (!entry) continue;
					(done(*entry) ? released : kept).push_back(std::move(entry));
				}
				g_persistentLoaders = std::move(kept);
				for (const auto& e : released) {
					const bool rootInUse = std::any_of(g_persistentLoaders.begin(), g_persistentLoaders.end(),
						[&](const auto& k) { return k->root == e->root; });
					if (!rootInUse && std::find(forgottenRoots.begin(), forgottenRoots.end(), e->root) == forgottenRoots.end()) {
						forgottenRoots.push_back(e->root);
						g_loggedLoadedGraphs.erase(e->root);
					}
				}
			}
		}
		lk.unlock();

		if (released.empty()) return;
		{
			std::unique_lock bindLock(g_bindMutex);
			for (const auto* r : forgottenRoots) g_preloadedGraphs.erase(r);
			for (const auto& e : released) {
				if (e->loaded) continue;
				if (auto q = g_queuedMissingBindings.find(e->set); q != g_queuedMissingBindings.end()) q->second.erase(e->index);
			}
		}
		for (auto& e : released) CleanupLoader(*e);
		if (GetConfig().logDiagnostics) {
			logger::info("Released {} custom clip loaders ({} behaviour graphs gone or rebuilt)", released.size(), forgottenRoots.size());
		}
		released.clear();
	}

	RE::hkaAnimationBinding* FindLoadedAnimation(const RE::hkbContext& ctx, std::string_view relHkxPath)
	{
		if (!ctx.character || !ctx.character->setup) return nullptr;
		auto* set = GetBindingSet(*ctx.character);
		if (!set) return nullptr;
		const auto idx = LookupBindingIndexNoLoad(ctx, relHkxPath);
		if (idx == static_cast<std::uint16_t>(-1)) return nullptr;

		if (auto* loaded = GetLoadedBinding(*set, idx)) {
			bool queued = false;
			{
				std::shared_lock lk(g_bindMutex);
				auto it = g_queuedMissingBindings.find(set);
				queued = it != g_queuedMissingBindings.end() && it->second.contains(idx);
			}
			if (queued) {
				std::unique_lock lk(g_bindMutex);
				if (auto it = g_queuedMissingBindings.find(set); it != g_queuedMissingBindings.end()) it->second.erase(idx);
			}
			return loaded;
		}

		bool shouldQueue = false;
		{
			std::unique_lock lk(g_bindMutex);
			shouldQueue = g_queuedMissingBindings[set].insert(idx).second;
		}
		if (shouldQueue) {
			if (auto* ag = GetAnimGraphFromContext(ctx)) {
				auto* root = ag->characterInstance.behaviorGraph.get();
				auto* data = ag->characterInstance.setup ? ag->characterInstance.setup->data.get() : nullptr;
				auto* sd = data ? data->stringData.get() : nullptr;
				if (auto* tasks = SKSE::GetTaskInterface(); tasks && root && sd) {
					tasks->AddTask([graph = RE::BSTSmartPointer<RE::BShkbAnimationGraph>{ ag }, root, sd, set, idx] {
						RegisterCustomClipLoadersOnMainThread(graph, root, sd, { idx });
						bool there = false;
						{
							std::lock_guard lk(g_loaderMutex);
							there = std::ranges::any_of(g_persistentLoaders, [&](const auto& e) { return e && e->root == root && e->sd == sd && e->index == idx; });
						}
						if (there) return;

						std::unique_lock lk(g_bindMutex);
						if (auto it = g_queuedMissingBindings.find(set); it != g_queuedMissingBindings.end()) it->second.erase(idx);
					});
				}
			}
		}
		return nullptr;
	}

	namespace
	{
		std::uint16_t ResolveVanillaBindingIndex(const RE::hkbClipGenerator* clip, const RE::hkbCharacterStringData* sd, std::string_view origRel)
		{
			if (!clip || !sd) return static_cast<std::uint16_t>(-1);

			std::shared_lock lk(g_bindMutex);
			const auto* current = CurrentRegistry(sd);
			if (!current) {
				return clip->animationBindingIndex;
			}
			const auto& reg = *current;
			if (auto jt = reg.vanillaByRelPath.find(std::string(origRel)); jt != reg.vanillaByRelPath.end()) {
				return jt->second;
			}
			const std::string sub(StripAnimationsPrefix(origRel));
			if (auto jt = reg.vanillaBySubPath.find(sub); jt != reg.vanillaBySubPath.end()) {
				return jt->second;
			}
			const std::string fname(BaseFileName(origRel));
			if (auto jt = reg.vanillaByFileName.find(fname); jt != reg.vanillaByFileName.end()) {
				return jt->second;
			}

			return (clip->animationBindingIndex < reg.vanillaCount)
				? clip->animationBindingIndex
				: static_cast<std::uint16_t>(-1);
		}

		std::uint16_t ComputeTargetBinding(
			RE::hkbClipGenerator* clip,
			const RE::hkbContext& ctx,
			RE::Actor* actor,
			std::uint16_t origIdx,
			std::string& outRuleName)
		{
			outRuleName.clear();
			const auto& cfg = GetConfig();
			if (!cfg.enabled || !cfg.clipReplacer || !GetExternalMods().UseBuiltinClipReplacer() || !clip || !clip->animationName.c_str() || !actor) {
				return origIdx;
			}
			if (!ctx.character || !ctx.character->setup || !ctx.character->setup->data || !ctx.character->setup->data->stringData) {
				return origIdx;
			}

			auto* sd = ctx.character->setup->data->stringData.get();
			std::string proj = sd->name.c_str() ? ToLowerBackslash(sd->name.c_str()) : "";
			const bool is1P = (proj.find("firstperson") != std::string::npos);

			const std::string origRel = ToLowerBackslash(clip->animationName.c_str());
			const std::string origSub(StripAnimationsPrefix(origRel));
			const std::string origName(BaseFileName(origRel));

			const auto* npc = actor->GetActorBase();
			const bool isFemale = npc && npc->IsFemale();
			const std::string sexPrefix = isFemale ? "female\\" : "male\\";
			const std::string oppPrefix = isFemale ? "male\\" : "female\\";
			const bool hasOppPrefix = origSub.size() > oppPrefix.size() && origSub.substr(0, oppPrefix.size()) == oppPrefix;

			std::string projSub;
			bool projSubRead = false;
			const auto& rules = is1P ? g_rules1P : g_rules3P;
			for (const auto& r : rules) {
				if (r.isUnderwater && !cfg.underwaterCombat) continue;

				auto it = r.clipMap.end();
				if (!r.ownPack) {
					it = r.clipMap.find(origSub);
					if (it == r.clipMap.end()) {
						if (!projSubRead) {
							projSubRead = true;
							const auto names = ReadAnimationNames(*sd);
							if (static_cast<std::int32_t>(origIdx) < names.size && names.data && names.data[origIdx].c_str()) {
								const std::string projRel = ToLowerBackslash(names.data[origIdx].c_str());
								projSub = std::string(StripAnimationsPrefix(projRel));
							}
						}
						if (!projSub.empty() && projSub != origSub) it = r.clipMap.find(projSub);
					}
				} else {
					it = r.clipMap.find(sexPrefix + origName);
				}
				if (r.ownPack && it == r.clipMap.end() && !hasOppPrefix) it = r.clipMap.find(origSub);
				if (r.ownPack && it == r.clipMap.end()) it = r.clipMap.find(origName);
				if (r.ownPack && it == r.clipMap.end() && r.isUnderwater) {
					if (origName.starts_with("2hw_") && origName != "2hw_idle.hkx") {
						it = r.clipMap.find("2hm_" + origName.substr(4));
					} else if (origName == "mag_idle.hkx" || origName == "mlh_idle.hkx" || origName == "mrh_idle.hkx") {
						it = r.clipMap.find("mrh_idle.hkx");
					} else if (origName == "dw_idle.hkx" || origName == "dw1hm1hm_idle.hkx") {
						it = r.clipMap.find("dw1hm1hmidle.hkx");
					} else if (origName.ends_with("_idle.hkx") && origName.find("sneak") == std::string::npos) {
						it = r.clipMap.find("1hm_idle.hkx");
					}
					if (it == r.clipMap.end() && origName.ends_with("idle.hkx")) {
						it = r.clipMap.find(sexPrefix + "mt_idle.hkx");
						if (it == r.clipMap.end()) it = r.clipMap.find("mt_idle.hkx");
					}
				}
				if (it == r.clipMap.end()) continue;

				if (EvalConditionList(r.conditions, actor, is1P, false)) {
					const std::uint16_t newIdx = LookupBindingIndexNoLoad(ctx, it->second);
					if (newIdx != static_cast<std::uint16_t>(-1)) {
						auto* set = GetBindingSet(*ctx.character);
						std::uint16_t vanillaCnt = 0;
						{
							std::shared_lock lk(g_bindMutex);
							if (const auto* reg = CurrentRegistry(sd)) vanillaCnt = reg->vanillaCount;
						}

						if (newIdx >= vanillaCnt && (!set || !GetLoadedBinding(*set, newIdx))) {
							(void)FindLoadedAnimation(ctx, it->second);
							return origIdx;
						}
						outRuleName = r.name;
						return newIdx;
					}
					return origIdx;
				}
			}
			return origIdx;
		}
	}

	namespace
	{
		constexpr std::uint16_t kNoBinding = 0xFFFF;

		bool EqualsNoCase(const char* a, std::string_view b) noexcept
		{
			if (!a) return false;
			std::size_t i = 0;
			for (; a[i] != '\0' && i < b.size(); ++i) {
				if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
			}
			return a[i] == '\0' && i == b.size();
		}

		const RE::hkbCharacterStringData* ThirdPersonProject(const RE::hkbContext& ctx)
		{
			if (!ctx.character || !ctx.character->setup || !ctx.character->setup->data || !ctx.character->setup->data->stringData) return nullptr;
			const auto* sd = ctx.character->setup->data->stringData.get();
			const char* name = sd->name.c_str();
			return (name && ToLowerBackslash(name).find("firstperson") != std::string::npos) ? nullptr : sd;
		}

		std::uint16_t VanillaIndexOf(const RE::hkbCharacterStringData* sd, const std::string& lowerRel)
		{
			std::shared_lock lk(g_bindMutex);
			const auto* reg = CurrentRegistry(sd);
			if (!reg) return kNoBinding;
			const auto jt = reg->vanillaByRelPath.find(lowerRel);
			return jt != reg->vanillaByRelPath.end() ? jt->second : kNoBinding;
		}

		bool EmptyOrSpellHand(RE::TESForm* f)
		{
			if (!f || f->Is(RE::FormType::Spell) || f->Is(RE::FormType::Scroll)) return true;
			const auto* w = f->As<RE::TESObjectWEAP>();
			return w && w->GetWeaponType() == RE::WEAPON_TYPE::kHandToHandMelee;
		}
	}

	SheathedSprint FindSheathedSprint(const RE::hkbContext& ctx, RE::Actor* actor)
	{
		const auto* sd = ThirdPersonProject(ctx);
		if (!sd) return {};
		const auto* npc = actor ? actor->GetActorBase() : nullptr;
		const bool female = npc && npc->IsFemale();
		static constexpr const char* kF = "Animations\\female\\mt_sprintforward.hkx";
		static constexpr const char* kM = "Animations\\male\\mt_sprintforward.hkx";
		for (const char* p : { female ? kF : kM, female ? kM : kF }) {
			if (const auto idx = VanillaIndexOf(sd, ToLowerBackslash(p)); idx != kNoBinding) return { idx, p };
		}
		return {};
	}

	std::uint16_t DrawnSprintBinding(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor, std::uint16_t curIdx)
	{
		if (!clip || !actor || !actor->IsPlayerRef() || !EqualsNoCase(clip->animationName.c_str(), "Animations\\Magic_SprintForward.hkx")) return curIdx;
		const auto* sd = ThirdPersonProject(ctx);
		if (!sd) return curIdx;
		const auto& cfg = GetConfig();
		const auto magicIdx = VanillaIndexOf(sd, "animations\\magic_sprintforward.hkx");
		const auto sheathed = FindSheathedSprint(ctx, actor);
		if (magicIdx == kNoBinding || sheathed.index == kNoBinding || magicIdx == sheathed.index) {
			static std::atomic_bool s_warned{ false };
			if (cfg.logDiagnostics && !s_warned.exchange(true)) {
				logger::warn("Drawn sprint as sheathed: clips not found in project {} (magic={} sheathed={}); option inactive",
					sd->name.c_str() ? sd->name.c_str() : "?", magicIdx, sheathed.index);
			}
			return curIdx;
		}
		const bool want = cfg.enabled && cfg.drawnSprintAsSheathed &&
			EmptyOrSpellHand(actor->GetEquippedObject(false)) && EmptyOrSpellHand(actor->GetEquippedObject(true));

		std::uint16_t out = curIdx;
		if (want && curIdx == magicIdx) {
			out = sheathed.index;
		} else if (!want && curIdx == sheathed.index) {
			out = magicIdx;
		}
		if (out != curIdx && cfg.logDiagnostics) {
			static std::atomic_int s_logged{ 0 };
			if (s_logged.fetch_add(1) < 40) {
				logger::info("Drawn sprint as sheathed: Magic_SprintForward binding {} -> {} ({})", curIdx, out,
					want ? sheathed.path : "restored Animations\\Magic_SprintForward.hkx");
			}
		}
		return out;
	}

	static const RE::hkbCharacterStringData* HumanProject(const RE::hkbContext& ctx, bool* firstPerson = nullptr)
	{
		if (!ctx.character || !ctx.character->setup || !ctx.character->setup->data || !ctx.character->setup->data->stringData) return nullptr;
		const auto* sd = ctx.character->setup->data->stringData.get();
		const std::string nm = sd->name.c_str() ? ToLowerBackslash(sd->name.c_str()) : std::string{};
		const bool fp = nm.find("firstperson") != std::string::npos;
		if (!fp && nm.find("defaultmale") == std::string::npos && nm.find("defaultfemale") == std::string::npos) return nullptr;
		if (firstPerson) *firstPerson = fp;
		return sd;
	}

	bool IsFirstPersonProject(const RE::hkbContext& ctx)
	{
		bool fp = false;
		return HumanProject(ctx, &fp) && fp;
	}

	std::uint16_t ProjectBinding(const RE::hkbContext& ctx, std::string_view rel)
	{
		const auto* sd = HumanProject(ctx);
		return sd ? VanillaIndexOf(sd, ToLowerBackslash(rel)) : kNoBinding;
	}

	SwimSlot SwimSlotOf(const char* animationName, bool firstPerson)
	{
		if (!animationName) return SwimSlot::kNone;
		std::string_view full{ animationName };
		const auto slash = full.find_last_of("\\/");
		if (slash != std::string_view::npos) full.remove_prefix(slash + 1);
		std::string base{ full };
		for (auto& c : base) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if (base.ends_with(".hkx")) base.resize(base.size() - 4);

		if (firstPerson) {
			for (const std::string_view tok : { "_1stp_", "1stp_", "_1stp", "1stp" }) {
				for (auto pos = base.find(tok); pos != std::string::npos; pos = base.find(tok)) base.replace(pos, tok.size(), tok.front() == '_' && tok.back() == '_' ? "_" : "");
			}
		}

		static constexpr std::string_view kFamilies[] = {
			"staffmagicright", "staffrightleft", "combatidle", "staffmagic", "staffright", "sneakwalk", "staffleft",
			"sneakrun", "sneak1hm", "sneakh2h", "beasth2h", "dw1hm1hm", "crossbow", "sneakmt", "magcast", "staff", "torch",
			"magic", "sneak", "1hm", "2hm", "2hw", "bow", "mag", "mlh", "mrh", "shd", "h2h", "tor", "npc", "mt", "dw"
		};
		std::string_view fam;
		for (const auto f : kFamilies) {
			if (base.starts_with(f)) {
				fam = f;
				break;
			}
		}
		if (fam.empty()) return SwimSlot::kNone;
		std::string_view rest{ base };
		rest.remove_prefix(fam.size());
		while (!rest.empty() && rest.front() == '_') rest.remove_prefix(1);

		static constexpr std::string_view kExclude[] = { "attack", "bash", "block", "equip", "aim", "draw", "release", "kill",
			"jump", "fall", "land", "dodge", "roll", "shout", "stagger", "recoil", "bleed", "death", "whirlwind", "pose",
			"drunk", "camera", "sneakto", "tosneak", "1stp" };
		for (const auto t : kExclude) {
			if (rest.find(t) != std::string_view::npos) return SwimSlot::kNone;
		}
		if (fam == "combatidle") return SwimSlot::kIdle;
		if (rest == "idle" || rest.starts_with("idle_")) return SwimSlot::kIdle;
		if (rest.starts_with("turn") || rest.starts_with("npcturn")) return SwimSlot::kIdle;
		const auto has = [&](std::string_view t) { return rest.find(t) != std::string_view::npos; };
		if (!(has("walk") || has("run") || has("jog") || has("sprint") || has("strafe"))) return SwimSlot::kNone;
		if (has("sprint")) return SwimSlot::kSprint;
		if (has("back") || has("bckw") || has("bwd")) return SwimSlot::kBackward;
		if (has("forw") || has("frwrd") || has("fwrwrd") || has("fwd")) return SwimSlot::kForward;
		if (has("left")) return SwimSlot::kLeft;
		if (has("right") || has("rht")) return SwimSlot::kRight;
		return SwimSlot::kForward;
	}

	std::uint16_t SwimSlotBinding(const RE::hkbContext& ctx, SwimSlot slot)
	{
		bool fp = false;
		const auto* sd = HumanProject(ctx, &fp);
		if (!sd) return kNoBinding;
		if (fp) {
			const auto idle = VanillaIndexOf(sd, "animations\\swimidle.hkx");
			const char* own = nullptr;
			switch (slot) {
			case SwimSlot::kForward: own = "animations\\swimforward.hkx"; break;
			case SwimSlot::kBackward: own = "animations\\swimbackward.hkx"; break;
			case SwimSlot::kLeft: own = "animations\\swimleft.hkx"; break;
			case SwimSlot::kRight: own = "animations\\swimright.hkx"; break;
			case SwimSlot::kSprint: own = "animations\\swimforward_sprint.hkx"; break;
			case SwimSlot::kIdle: return idle;
			default: return kNoBinding;
			}
			if (const auto o = VanillaIndexOf(sd, own); o != kNoBinding) return o;
			if (slot == SwimSlot::kSprint) {
				if (const auto f = VanillaIndexOf(sd, "animations\\swimforward.hkx"); f != kNoBinding) return f;
			}
			return idle;
		}
		switch (slot) {
		case SwimSlot::kForward:
			return VanillaIndexOf(sd, "animations\\swimforward.hkx");
		case SwimSlot::kBackward:
			return VanillaIndexOf(sd, "animations\\swimbackward.hkx");
		case SwimSlot::kLeft:
			return VanillaIndexOf(sd, "animations\\swimleft.hkx");
		case SwimSlot::kRight:
			return VanillaIndexOf(sd, "animations\\swimright.hkx");
		case SwimSlot::kIdle:
			return VanillaIndexOf(sd, "animations\\swimidle.hkx");
		case SwimSlot::kSprint:
			if (const auto s = VanillaIndexOf(sd, "animations\\swimforward_sprint.hkx"); s != kNoBinding) return s;

			{
				static constexpr std::string_view kVpcSprint = "Animations\\VPC\\Swim\\swim_sprint.hkx";
				if (const auto c = LookupBindingIndexNoLoad(ctx, kVpcSprint); c != kNoBinding && FindLoadedAnimation(ctx, kVpcSprint)) {
					return c;
				}
			}
			return VanillaIndexOf(sd, "animations\\swimforward.hkx");
		default:
			return kNoBinding;
		}
	}

	bool IsSwimSlotBinding(const RE::hkbContext& ctx, std::uint16_t bindingIndex)
	{
		if (bindingIndex == kNoBinding) return false;
		for (const auto s : { SwimSlot::kForward, SwimSlot::kBackward, SwimSlot::kLeft, SwimSlot::kRight, SwimSlot::kIdle, SwimSlot::kSprint }) {
			if (SwimSlotBinding(ctx, s) == bindingIndex) return true;
		}
		return false;
	}

	bool IsSprintSwimBinding(const RE::hkbContext& ctx, std::uint16_t bindingIndex)
	{
		const auto* sd = HumanProject(ctx);
		return sd && bindingIndex != kNoBinding && VanillaIndexOf(sd, "animations\\swimforward_sprint.hkx") == bindingIndex;
	}

	std::uint16_t HomeBinding(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
	{
		if (!clip || !clip->animationName.c_str()) return kNoBinding;
		const auto* sd = HumanProject(ctx);
		if (!sd) return kNoBinding;
		const std::string rel = ToLowerBackslash(clip->animationName.c_str());
		if (const auto idx = VanillaIndexOf(sd, rel); idx != kNoBinding) return idx;

		static constexpr std::pair<std::string_view, std::string_view> kSwap[] = { { "\\male\\", "\\female\\" }, { "\\female\\", "\\male\\" } };
		for (const auto& [from, to] : kSwap) {
			if (const auto pos = rel.find(from); pos != std::string::npos) {
				std::string alt = rel;
				alt.replace(pos, from.size(), to);
				if (const auto idx = VanillaIndexOf(sd, alt); idx != kNoBinding) return idx;
			}
		}
		return kNoBinding;
	}

	std::uint16_t CustomBindingIfLoaded(const RE::hkbContext& ctx, std::string_view relHkxPath)
	{
		const auto idx = LookupBindingIndexNoLoad(ctx, relHkxPath);
		if (idx == kNoBinding) return kNoBinding;
		return FindLoadedAnimation(ctx, relHkxPath) ? idx : kNoBinding;
	}

	std::string GetBoundAnimationName(const RE::hkbContext& ctx, std::uint16_t bindingIndex)
	{
		if (!ctx.character || !ctx.character->setup || !ctx.character->setup->data || !ctx.character->setup->data->stringData) return {};
		const auto names = ReadAnimationNames(*ctx.character->setup->data->stringData);
		if (static_cast<std::int32_t>(bindingIndex) >= names.size || !names.data) return {};
		const char* s = names.data[bindingIndex].c_str();
		return s ? std::string(s) : std::string{};
	}

	void EvaluateClipReplacement(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor)
	{
		if (!GetExternalMods().UseBuiltinClipReplacer()) return;

		if (actor && !actor->Is(RE::FormType::ActorCharacter)) actor = nullptr;
		if (!actor) return;
		if (!clip || !clip->animationName.c_str()) return;
		if (!ctx.character || !ctx.character->setup || !ctx.character->setup->data || !ctx.character->setup->data->stringData) return;

		auto* sd = ctx.character->setup->data->stringData.get();
		{
			std::lock_guard lk(g_clipStateMutex);
			g_activeEpochs.erase(clip);
		}

		const std::string origRel = ToLowerBackslash(clip->animationName.c_str());

		const auto slash = origRel.find_last_of('\\');
		const std::string_view base = slash == std::string::npos ? std::string_view(origRel) : std::string_view(origRel).substr(slash + 1);
		if (base.find("paired") != std::string_view::npos || origRel.find("sharedkillmoves\\") != std::string::npos ||
			origRel.find("killmove") != std::string::npos) {
			if (GetConfig().logDiagnostics && actor->IsPlayerRef()) {
				static std::atomic_int s_logged{ 0 };
				if (s_logged.fetch_add(1) < 60) {
					logger::info("Paired clip left to the game: {} actor={:08X} binding={}", origRel, actor->GetFormID(), clip->animationBindingIndex);
				}
			}
			return;
		}

		const std::uint16_t curIdx = clip->animationBindingIndex;
		std::uint16_t origIdx = curIdx;
		if (IsOwnCustomBinding(sd, curIdx)) {
			origIdx = ResolveVanillaBindingIndex(clip, sd, origRel);
			if (origIdx == static_cast<std::uint16_t>(-1)) return;
		}

		std::string ruleName;
		std::uint16_t targetIdx = ComputeTargetBinding(clip, ctx, actor, origIdx, ruleName);

		if (const auto ds = DrawnSprintBinding(clip, ctx, actor, targetIdx); ds != targetIdx) {
			targetIdx = ds;
			ruleName = "drawn sprint option";
		}
		if (targetIdx != clip->animationBindingIndex) {
			const std::uint16_t prevIdx = clip->animationBindingIndex;
			clip->animationBindingIndex = targetIdx;
			if (GetConfig().logDiagnostics && actor && actor->IsPlayerRef() && g_swapLogCount.fetch_add(1) < 3000) {
				logger::info("ClipActivate swap: {} idx {} -> {} (orig={}, rule={})",
					clip->animationName.c_str(), prevIdx, targetIdx, origIdx,
					ruleName.empty() ? "<restored>" : ruleName);
			}
		}
	}

	void OnClipDeactivate(const RE::hkbClipGenerator* clip)
	{
		if (!clip) return;
		std::lock_guard lk(g_clipStateMutex);
		g_activeEpochs.erase(clip);
	}

	void RefreshActiveClipOnStateChange(
		RE::hkbClipGenerator* clip,
		const RE::hkbContext& ctx,
		RE::Actor* actor,
		std::uint32_t curEpoch,
		void (*origDeactivate)(RE::hkbClipGenerator*, const RE::hkbContext&),
		void (*origActivate)(RE::hkbClipGenerator*, const RE::hkbContext&))
	{
		if (!clip || !clip->animationName.c_str() || !actor || !origDeactivate || !origActivate) return;
		if (!GetExternalMods().UseBuiltinClipReplacer()) return;
		if (!actor->Is(RE::FormType::ActorCharacter)) return;
		if (!ctx.character || !ctx.character->setup || !ctx.character->setup->data || !ctx.character->setup->data->stringData) return;

		auto* sd = ctx.character->setup->data->stringData.get();
		const char* animPtr = clip->animationName.c_str();
		{
			std::lock_guard lk(g_clipStateMutex);
			auto& st = g_activeEpochs[clip];
			const std::uint32_t loadGen = g_loadGeneration.load();
			if (st.animNamePtr == animPtr && st.lastEpoch == curEpoch && st.lastLoadGen == loadGen) {
				return;
			}
			st.animNamePtr = animPtr;
			st.lastEpoch = curEpoch;
			st.lastLoadGen = loadGen;
		}

		const std::string origRel = ToLowerBackslash(animPtr);

		if (clip->mode != RE::hkbClipGenerator::PlaybackMode::kModeLooping &&
			origRel.find("jumpfall") == std::string::npos) {
			return;
		}
		if (origRel.find("attack") != std::string::npos ||
			origRel.find("equip") != std::string::npos ||
			origRel.find("paired") != std::string::npos ||
			origRel.find("killmove") != std::string::npos ||
			origRel.find("bash") != std::string::npos) {
			return;
		}

		std::uint16_t origIdx = clip->animationBindingIndex;
		if (IsOwnCustomBinding(sd, origIdx)) {
			origIdx = ResolveVanillaBindingIndex(clip, sd, origRel);
			if (origIdx == static_cast<std::uint16_t>(-1)) return;
		}

		std::string ruleName;
		std::uint16_t targetIdx = ComputeTargetBinding(clip, ctx, actor, origIdx, ruleName);

		if (const auto ds = DrawnSprintBinding(clip, ctx, actor, targetIdx); ds != targetIdx) {
			targetIdx = ds;
			ruleName = "drawn sprint option";
		}
		if (targetIdx != clip->animationBindingIndex) {
			const std::uint16_t prevIdx = clip->animationBindingIndex;
			PoseEngine::RequestGraphCrossFade(actor->GetFormID(), 0.16f);
			origDeactivate(clip, ctx);
			clip->animationBindingIndex = targetIdx;
			origActivate(clip, ctx);
			if (GetConfig().logDiagnostics && actor->IsPlayerRef() && g_swapLogCount.fetch_add(1) < 3000) {
				logger::info("ClipRefresh swap (epoch {}): {} idx {} -> {} (orig={}, rule={})",
					curEpoch, clip->animationName.c_str(), prevIdx, targetIdx, origIdx,
					ruleName.empty() ? "<restored>" : ruleName);
			}
		}
	}
}
