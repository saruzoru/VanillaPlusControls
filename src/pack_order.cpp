// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "pack_order.h"

#include "anim_packs.h"
#include "config.h"
#include "havok_clip_replacer.h"
#include "inject/behavior_inject.h"
#include "light_chain.h"
#include "path_text.h"
#include "plain_jumps.h"

#include <chrono>
#include <map>
#include <sstream>

namespace VPC::PackOrder
{
	namespace
	{
		namespace fs = std::filesystem;

		struct Own
		{
			std::string_view submod;
			std::int32_t first, others;
		};
		constexpr Own kOwn[] = {
#include "pack_order_table.inc"
		};
		struct OwnFile
		{
			std::string_view name;
			std::uint32_t size;
			std::uint64_t hash;
		};
		constexpr OwnFile kOwnLoose[] = {
#include "pack_order_files.inc"
		};
		constexpr OwnFile kRepaired[] = {
#include "pack_order_fixes.inc"
		};

		constexpr std::int32_t kUnderwater = 2099990000;
		constexpr std::int32_t Lowered(const Own& own) { return own.others - kUnderwater - 2147483600; }

		constexpr const char* kActors = "Data/meshes/actors";
		constexpr std::string_view kGetUpPack = "character/animations/openanimationreplacer/vpc-getup/player";
		constexpr const char* kGetUps[] = { "mt_getupfromback.hkx", "mt_getupfromfront.hkx" };
		constexpr const char* kList = "Data/SKSE/Plugins/VanillaPlusControls_AnimationPacks.txt";

		std::atomic_bool g_others{ false };
		std::atomic_uint32_t g_lightClips{ 0 };
		std::string g_jump[2];
		std::unordered_map<std::string, std::uint8_t> g_names;
		std::vector<std::string> g_ground;
		std::unordered_set<std::string> g_swim;
		std::unordered_set<std::string> g_swimLow;
		std::vector<std::string> g_lowered;
		std::map<std::string, fs::path> g_archived;
		std::unordered_set<std::string> g_served;
		std::atomic_bool g_ownGetUp{ false };
		std::atomic_bool g_playerGetUp{ false };
		std::unordered_set<std::string> g_loose;
		std::unordered_set<std::string> g_looseFirst;
		std::vector<std::string> g_heldOff;
		std::size_t g_playerSet{ 0 };

		std::string Lower(std::string_view s)
		{
			std::string out(s);
			for (auto& c : out) c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return out;
		}

		struct Json
		{
			char kind{ 0 };
			std::string text;
			std::vector<std::pair<std::string, Json>> items;

			const Json* Get(std::string_view key) const
			{
				for (const auto& [k, v] : items) {
					if (k == key) return &v;
				}
				return nullptr;
			}
			std::string Text(std::string_view key) const
			{
				const auto* v = Get(key);
				return v && v->kind == 's' ? v->text : std::string();
			}
			bool True(std::string_view key) const
			{
				const auto* v = Get(key);
				return v && v->kind == 't';
			}
		};

		struct Reader
		{
			std::string_view s;
			std::size_t p{ 0 };
			bool bad{ false };

			char Next()
			{
				while (p < s.size() && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
				return p < s.size() ? s[p] : '\0';
			}
			std::string String()
			{
				std::string out;
				if (Next() != '"') {
					bad = true;
					return out;
				}
				for (++p; p < s.size() && s[p] != '"'; ++p) {
					if (s[p] == '\\' && p + 1 < s.size()) ++p;
					out.push_back(s[p]);
				}
				if (p >= s.size()) bad = true;
				else ++p;
				return out;
			}
			Json Value(int depth = 0)
			{
				Json v;
				const char c = Next();
				if (depth > 64 || c == '\0') {
					bad = true;
				} else if (c == '"') {
					v.kind = 's';
					v.text = String();
				} else if (c == '{' || c == '[') {
					const char close = c == '{' ? '}' : ']';
					v.kind = c == '{' ? 'o' : 'a';
					++p;
					while (!bad && Next() != close) {
						std::string key;
						if (c == '{') {
							key = String();
							if (Next() != ':') bad = true;
							++p;
						}
						if (bad) break;
						auto item = Value(depth + 1);
						v.items.emplace_back(std::move(key), std::move(item));
						if (Next() == ',') ++p;
						else if (Next() != close) bad = true;
					}
					++p;
				} else if (s.substr(p, 4) == "true" || s.substr(p, 4) == "null") {
					v.kind = c == 't' ? 't' : 0;
					p += 4;
				} else if (s.substr(p, 5) == "false") {
					v.kind = 'f';
					p += 5;
				} else {
					v.kind = 'n';
					const auto from = p;
					while (p < s.size() && (std::isalnum(static_cast<unsigned char>(s[p])) || s[p] == '-' || s[p] == '+' || s[p] == '.')) ++p;
					if (p == from) bad = true;
					v.text = std::string(s.substr(from, p - from));
				}
				return v;
			}
		};

		bool ReadJson(const fs::path& path, Json& out)
		{
			const auto text = AnimPacks::ReadText(path);
			Reader r{ text };
			if (text.starts_with("\xEF\xBB\xBF")) r.p = 3;
			out = r.Value();
			return !r.bad && out.kind == 'o';
		}

		std::string Name(const fs::path& path)
		{
			return PathText::Utf8(path.filename());
		}

		using Fit = std::array<std::uint8_t, 4>;
		constexpr Fit kNever{ 0, 0, 0, 0 }, kState{ 1, 1, 1, 1 }, kPlain{ 2, 2, 2, 2 };

		Fit Both(Fit a, const Fit& b)
		{
			for (std::size_t i = 0; i < a.size(); ++i) a[i] = std::min(a[i], b[i]);
			return a;
		}
		Fit Either(Fit a, const Fit& b)
		{
			for (std::size_t i = 0; i < a.size(); ++i) a[i] = std::max(a[i], b[i]);
			return a;
		}

		Fit JudgeName(std::string_view name, bool negated)
		{
			static const std::unordered_set<std::string_view> kMoves = { "ismovementdirection", "isinair", "isrunning", "issprinting", "currentmovementspeed",
				"movementspeed", "currentrotationspeed", "hasgraphvariable" };
			static const std::unordered_set<std::string_view> kNpc = { "ischild", "isplayerteammate", "isclass", "isvoicetype", "isgreetingplayer",
				"currenttargetrelationship", "istalking", "iscurrentpackage", "currentpackageproceduretype", "isinscene", "isguard", "issummoned" };
			if (name == "isfemale") return negated ? Fit{ 2, 0, 2, 0 } : Fit{ 0, 2, 0, 2 };
			if (name == "isweapondrawn") return negated ? Fit{ 2, 2, 0, 0 } : Fit{ 0, 0, 2, 2 };
			if (name.starts_with("isworn") || name == "random") return kState;
			if (kMoves.contains(name)) return kPlain;
			if (negated) return kPlain;
			return kNpc.contains(name) ? kNever : kState;
		}

		bool ComparesState(const Json& c)
		{
			return std::ranges::any_of(c.items, [](const auto& i) {
				return i.second.kind == 'o' && (i.second.Get("actorValue") || i.second.Get("actorValueType") || i.second.Get("form") || i.second.Get("formID"));
			});
		}

		bool Skyrim(const Json* form, std::initializer_list<unsigned long> ids)
		{
			return form && Lower(form->Text("pluginName")) == "skyrim.esm" && std::ranges::find(ids, std::strtoul(form->Text("formID").c_str(), nullptr, 16)) != ids.end();
		}

		struct Shared
		{
			fs::path dir;
			mutable std::optional<Json> json;

			const Json* Presets() const
			{
				if (!json) {
					json.emplace();
					if (!dir.empty() && !ReadJson(dir / "user.json", *json)) ReadJson(dir / "config.json", *json);
				}
				return json->Get("conditionPresets");
			}
		};

		Fit JudgeList(const Json* list, const Shared& mod, bool any, bool negated, int depth);

		Fit JudgeOne(const Json& c, const Shared& mod, bool negated, int depth)
		{
			const auto type = c.Text("condition");
			if (c.True("negated")) negated = !negated;
			if (depth > 16) return kState;
			if (type == "AND" || type == "OR") return JudgeList(c.Get("Conditions"), mod, (type == "OR") != negated, negated, depth + 1);
			if (type == "XOR") return Both(kState, JudgeList(c.Get("Conditions"), mod, true, false, depth + 1));
			if (type == "PRESET") {
				if (const auto* presets = mod.Presets()) {
					for (const auto& [none, preset] : presets->items) {
						if (preset.Text("name") == c.Text("Preset")) return JudgeList(preset.Get("conditions"), mod, negated, negated, depth + 1);
					}
				}
				return kState;
			}
			if (type == "IsActorBase" || type == "IsForm") return Skyrim(c.Get(type == "IsForm" ? "Form" : "Actor base"), { 0x7ul, 0x14ul }) != negated ? kPlain : kNever;
			if (type == "HasKeyword" && Skyrim(c.Get("Keyword"), { 0x13794ul })) return negated ? kNever : kPlain;
			if (type == "CompareValues") return ComparesState(c) ? kState : kPlain;
			if (type == "SubmergeLevel" && !negated && c.Text("Comparison").starts_with('<')) return kPlain;
			return JudgeName(Lower(type), negated);
		}

		Fit JudgeList(const Json* list, const Shared& mod, bool any, bool negated, int depth)
		{
			Fit out = any ? kNever : kPlain;
			bool some = false;
			if (list) {
				for (const auto& [none, c] : list->items) {
					if (c.True("disabled")) continue;
					some = true;
					const auto one = JudgeOne(c, mod, negated, depth);
					out = any ? Either(out, one) : Both(out, one);
				}
			}
			return some ? out : kPlain;
		}

		struct DarLine
		{
			std::string name, rest;
			bool negated;
		};

		std::vector<std::vector<DarLine>> DarGroups(const std::string& text)
		{
			std::vector<std::vector<DarLine>> out;
			std::istringstream in(text);
			bool more = false;
			for (std::string line; std::getline(in, line);) {
				line = Lower(line);
				const auto from = line.find_first_not_of(" \t\r");
				if (from == std::string::npos || line[from] == ';') continue;
				line = line.substr(from, line.find_last_not_of(" \t\r") + 1 - from);
				if (!more) out.emplace_back();
				more = line.ends_with(" or") || line.ends_with(")or");
				const bool negated = line.starts_with("not ");
				if (negated) line.erase(0, line.find_first_not_of(' ', 4) == std::string::npos ? 4 : line.find_first_not_of(' ', 4));
				const auto open = std::min(line.find_first_of("( "), line.size());
				out.back().push_back({ line.substr(0, open), line.substr(open), negated });
			}
			return out;
		}

		Fit JudgeDar(const std::vector<std::vector<DarLine>>& groups)
		{
			Fit out = kPlain;
			for (const auto& group : groups) {
				Fit any = kNever;
				for (const auto& [name, rest, negated] : group) {
					if (name == "isactorbase") {
						const auto bar = rest.find('|');
						const bool player = rest.find("skyrim.esm") != std::string::npos && bar != std::string::npos && std::strtoul(rest.c_str() + bar + 1, nullptr, 16) == 7;
						any = Either(any, player != negated ? kPlain : kNever);
					} else {
						any = Either(any, name.starts_with("isactorvalue") ? kState : JudgeName(name, negated));
					}
				}
				out = Both(out, any);
			}
			return out;
		}

		bool OnlyOnGround(const Json* list, int depth = 0)
		{
			return list && depth < 8 && std::ranges::any_of(list->items, [&](const auto& i) {
				const auto& c = i.second;
				if (c.True("disabled")) return false;
				const auto type = c.Text("condition");
				return (type == "IsInAir" && c.True("negated")) || (type == "AND" && !c.True("negated") && OnlyOnGround(c.Get("Conditions"), depth + 1));
			});
		}

		bool AsksForSwimming(const Json& v)
		{
			if (v.Text("condition") == "IsSwimming" && !v.True("negated") && !v.True("disabled")) return true;
			return std::ranges::any_of(v.items, [](const auto& i) { return AsksForSwimming(i.second); });
		}

		template <std::size_t N>
		bool Known(const OwnFile (&list)[N], std::string_view name, std::string_view bytes)
		{
			std::uint64_t hash = 0xCBF29CE484222325;
			for (const unsigned char c : bytes) hash = (hash ^ c) * 0x100000001B3;
			return std::ranges::any_of(list, [&](const auto& o) { return o.name == name && o.size == bytes.size() && o.hash == hash; });
		}

		bool JumpFile(std::string_view name)
		{
			return name.starts_with("mt_jump");
		}

		bool Matters(std::string_view name)
		{
			static constexpr std::string_view kAny[] = { "mt_jump", "sprint", "1hm_run", "1hm_walk", "bow_run", "bow_walk", "block", "attackpower", "_attackright", "1hm_attackleft.hkx", "sneak", "swim", "bash", "powerattack" };
			return name.ends_with(".hkx") && std::ranges::any_of(kAny, [&](auto k) { return name.find(k) != std::string_view::npos; });
		}
		bool MattersFirst(std::string_view name)
		{
			return name.ends_with(".hkx") && (JumpFile(name) || name.find("bash") != std::string_view::npos);
		}

		bool MattersInWater(std::string_view name)
		{
			static constexpr std::string_view kAny[] = { "run", "walk", "idle", "turn", "jog", "strafe", "attack", "equip" };
			return std::ranges::any_of(kAny, [&](auto k) { return name.find(k) != std::string_view::npos; });
		}

		struct File
		{
			std::string name;
			std::uint8_t sexes;
			std::uint8_t where;
			bool empty;
		};
		struct Folder
		{
			std::vector<File> files;
			bool user{ false }, config{ false }, dar{ false };
		};

		Folder ReadFolder(const fs::path& dir, bool variants)
		{
			Folder out;
			const auto read = [&](const fs::path& from, std::uint8_t where, const auto& self) -> void {
				std::error_code ec, ignore;
				for (fs::directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
					auto name = Lower(Name(it->path()));
					if (name.ends_with(".hkx")) {
						if (!it->is_directory(ignore)) out.files.push_back({ std::move(name), where, where, it->file_size(ignore) == 0 });
					} else if (name.starts_with("_variants_")) {
						if (variants && it->is_directory(ignore)) out.files.push_back({ name.substr(10) + ".hkx", where, where, false });
					} else if (where == 3) {
						if (name == "user.json") out.user = true;
						else if (name == "config.json") out.config = true;
						else if (name == "_conditions.txt") out.dar = true;
						else if (name == "male") self(it->path(), 1, self);
						else if (name == "female") self(it->path(), 2, self);
					}
				}
			};
			read(dir, 3, read);
			return out;
		}

		void DropSwitchedOff(const Json& json, std::vector<File>& files)
		{
			const auto* list = json.Get("replacementAnimDatas");
			if (!list) return;
			for (const auto& [none, one] : list->items) {
				const auto* variants = one.Get("variants");
				if (!one.True("disabled") && !(variants && !variants->items.empty() && std::ranges::all_of(variants->items, [](const auto& v) { return v.second.True("disabled"); }))) continue;
				const auto path = Lower(one.Text("path")), project = Lower(one.Text("projectName"));
				const auto slash = path.rfind('\\');
				auto name = path.substr(slash == std::string::npos ? 0 : slash + 1);
				if (name.starts_with("_variants_")) name = name.substr(10) + ".hkx";
				const auto folder = slash == std::string::npos ? std::string_view() : std::string_view(path).substr(0, slash);
				const std::uint8_t where = folder.ends_with("\\female") ? 2 : folder.ends_with("\\male") ? 1 : 3;
				const std::uint8_t sexes = where != 3 ? where : project == "defaultmale" ? 1 : project == "defaultfemale" ? 2 : 3;
				for (auto& f : files) {
					if (f.name == name && f.where == where) f.sexes &= static_cast<std::uint8_t>(~sexes);
				}
			}
			std::erase_if(files, [](const auto& f) { return f.sexes == 0; });
		}

		bool For(const File& f, std::size_t kind) { return (f.sexes & (kind & 1 ? 2 : 1)) != 0; }

		struct Jump
		{
			std::array<std::uint8_t, 4> has{};
			bool any{ false };

			void Add(const std::vector<File>& files, const Fit& fit, bool onGround)
			{
				for (const auto& f : files) {
					if (!JumpFile(f.name) || f.empty) continue;
					const bool fall = f.name.starts_with("mt_jumpfall");
					const std::uint8_t part = f.name == "mt_jump.hkx" || f.name == "mt_jumpfast.hkx" ? 1 : f.name.starts_with("mt_jumpland") || (fall && !onGround) ? 2 : 0;
					for (std::size_t k = 0; k < has.size(); ++k) {
						if (!For(f, k) || !fit[k]) continue;
						any = true;
						if (fit[k] == 2) has[k] |= part;
					}
				}
			}
			bool Whole() const { return std::ranges::all_of(has, [](auto h) { return h == 3; }); }
			void Take(const std::string& label, bool firstPerson) const
			{
				if (!any) return;
				if (Whole() && g_jump[firstPerson].empty()) g_jump[firstPerson] = label;
				logger::info("Animation packs: {} has jump animations{}{}", label, firstPerson ? " (first person)" : "",
					Whole() ? "" : ", not a whole jump for every player in every state: they play beside VPC's");
			}
		};

		void TakeNames(const Folder& folder, const Fit& fit)
		{
			for (const auto& f : folder.files) {
				if (f.empty) continue;
				std::uint8_t kinds = 0;
				for (std::size_t k = 0; k < fit.size(); ++k) {
					if (fit[k] && For(f, k)) kinds |= static_cast<std::uint8_t>(1 << k);
				}
				if (kinds) g_names[f.name] |= kinds;
			}
		}

		void TakeSwim(const Folder& folder, bool low)
		{
			for (const auto& f : folder.files) {
				if (f.empty) continue;
				g_swim.insert(f.name);
				if (low) g_swimLow.insert(f.name);
			}
		}

		void TakeGround(const Folder& folder, std::string below)
		{
			if (std::ranges::any_of(folder.files, [](const auto& f) { return f.name.starts_with("mt_jumpfall"); })) g_ground.push_back(Lower(below) + "\\");
		}

		void ScanSubmod(const fs::path& dir, const fs::path& rest, const std::string& modName, const Shared& mod, bool firstPerson, bool hasOAR, Jump& jump, std::size_t& count)
		{
			auto folder = ReadFolder(dir, hasOAR);
			if (!folder.user && !folder.config) return;
			if (std::error_code ec; !rest.empty() && !fs::is_directory(dir / rest, ec)) return;
			if (!rest.empty()) folder.files = ReadFolder(dir / rest, hasOAR).files;
			++count;
			const auto of = [&](bool (*wanted)(std::string_view)) { return std::ranges::any_of(folder.files, [&](const auto& f) { return wanted(f.name); }); };

			if (!folder.files.empty() && !of(firstPerson ? JumpFile : Matters) && (firstPerson || !of(MattersInWater))) return;
			Json json;
			if (!(folder.user && ReadJson(dir / "user.json", json)) && !(folder.config && ReadJson(dir / "config.json", json))) return;
			if (json.True("disabled")) return;
			const auto* conditions = json.Get("conditions");
			const auto fit = JudgeList(conditions, mod, false, false, 0);
			if (fit == kNever) return;
			if (std::string why; !hasOAR && !ClipReplacer::CanPlayPack(dir, why)) return;
			std::string used = Name(dir);
			if (const auto other = json.Text("overrideAnimationsFolder"); !other.empty()) {
				used = other;
				folder = ReadFolder(rest.empty() ? dir.parent_path() / PathText::FromUtf8(other) : dir.parent_path() / PathText::FromUtf8(other) / rest, hasOAR);
			}
			if (hasOAR) DropSwitchedOff(json, folder.files);
			const bool ground = OnlyOnGround(conditions);
			if (!firstPerson) {
				TakeNames(folder, fit);
				if (AsksForSwimming(json)) {
					const auto* p = json.Get("priority");
					TakeSwim(folder, p && std::strtoll(p->text.c_str(), nullptr, 10) < kUnderwater);
				}
				if (ground) TakeGround(folder, "openanimationreplacer\\" + modName + "\\" + used);
			}
			jump.Add(folder.files, fit, ground);
		}

		template <class F>
		void Guarded(const fs::path& what, F&& step)
		{
			try {
				step();
			} catch (const std::exception& e) {
				logger::error("Animation packs: {} not looked at ({})", PathText::Utf8(what), e.what());
			}
		}

		std::size_t ScanPacks(const fs::path& root, const fs::path& rest, bool firstPerson, bool hasOAR)
		{
			std::error_code ec, ignore;
			std::size_t count = 0;
			for (fs::directory_iterator mod(root / "OpenAnimationReplacer", ec), end; !ec && mod != end; mod.increment(ec)) Guarded(mod->path(), [&] {
				const auto modName = Name(mod->path());
				if (!AnimPacks::PackLabel(modName).empty() || !mod->is_directory(ignore)) return;
				const Shared shared{ mod->path(), {} };
				Jump jump;
				std::error_code ec2;
				for (fs::directory_iterator sub(mod->path(), ec2); !ec2 && sub != end; sub.increment(ec2)) Guarded(sub->path(), [&] {
					if (sub->is_directory(ignore)) ScanSubmod(sub->path(), rest, modName, shared, firstPerson, hasOAR, jump, count);
				});
				jump.Take(modName, firstPerson);
			});
			return count;
		}

		std::size_t ScanDar(const fs::path& anims, bool firstPerson, bool hasOAR)
		{
			struct One
			{
				std::int64_t priority;
				fs::path dir;
			};
			std::vector<One> found;
			std::error_code ec, ignore;
			const auto root = anims / "DynamicAnimationReplacer";
			for (fs::directory_iterator sub(root / "_CustomConditions", ec), end; !ec && sub != end; sub.increment(ec)) {
				const auto name = Name(sub->path());
				if (name.empty() || name.find_first_not_of("-0123456789") != std::string::npos || !sub->is_directory(ignore)) continue;
				found.push_back({ std::strtoll(name.c_str(), nullptr, 10), sub->path() });
			}
			std::ranges::sort(found, {}, &One::priority);
			std::size_t count = 0;
			Jump jump;
			for (std::size_t i = 0; i < found.size(); ++i) {
				if (i && found[i].priority - found[i - 1].priority > 10) {
					jump.Take("DynamicAnimationReplacer / " + Name(found[i - 1].dir), firstPerson);
					jump = {};
				}
				Guarded(found[i].dir, [&] {
					const auto& dir = found[i].dir;
					auto folder = ReadFolder(dir, hasOAR);
					Json json;
					Fit fit = kPlain;
					bool swims = false, ground = false;
					if (hasOAR && folder.user && ReadJson(dir / "user.json", json)) {
						if (json.True("disabled")) return;
						fit = JudgeList(json.Get("conditions"), {}, false, false, 0);
						swims = AsksForSwimming(json);
						ground = OnlyOnGround(json.Get("conditions"));
						DropSwitchedOff(json, folder.files);
					} else {
						const auto text = folder.dar ? AnimPacks::ReadText(dir / "_conditions.txt") : std::string();
						if (text.empty()) return;
						const auto groups = DarGroups(text);
						fit = JudgeDar(groups);
						for (const auto& g : groups) {
							swims = swims || std::ranges::any_of(g, [](const auto& c) { return c.name == "isswimming" && !c.negated; });
							ground = ground || (g.size() == 1 && g[0].name == "isinair" && g[0].negated);
						}
					}
					++count;
					if (fit == kNever) return;
					if (!firstPerson) {
						TakeNames(folder, fit);
						if (swims) TakeSwim(folder, true);
						if (ground) TakeGround(folder, "dynamicanimationreplacer\\_customconditions\\" + Name(dir));
					}
					jump.Add(folder.files, fit, ground);
				});
			}
			if (!found.empty()) jump.Take("DynamicAnimationReplacer / " + Name(found.back().dir), firstPerson);
			Guarded(root, [&] {
				const auto folder = ReadFolder(root / "Skyrim.esm" / "00000007", hasOAR);
				if (folder.files.empty()) return;
				Json json;
				Fit fit = kPlain;
				if (hasOAR && folder.user && ReadJson(root / "Skyrim.esm" / "00000007" / "user.json", json)) {
					if (json.True("disabled")) return;
					fit = JudgeList(json.Get("conditions"), {}, false, false, 0);
				}
				++count;
				if (!firstPerson) TakeNames(folder, fit);
				Jump own;
				own.Add(folder.files, fit, false);
				own.Take("DynamicAnimationReplacer / Skyrim.esm / 00000007", firstPerson);
			});
			return count;
		}

		constexpr const char* kSubs[] = { "", "male", "female" };

		std::string GameFolder(bool firstPerson, const char* sub)
		{
			return std::string(firstPerson ? "meshes\\actors\\character\\_1stperson\\animations" : "meshes\\actors\\character\\animations") + (*sub ? "\\" : "") + sub;
		}

		struct Plain
		{
			std::vector<std::string> jumps, others;
			Jump jump;

			void Add(int sub, const std::string& name)
			{
				const auto below = (sub ? std::string(kSubs[sub]) + "\\" : std::string()) + name;
				(JumpFile(name) ? jumps : others).push_back(below);
				jump.Add({ File{ name, static_cast<std::uint8_t>(sub ? sub : 3), 3, false } }, kPlain, false);
			}
			void Take(const std::string& label, bool firstPerson)
			{
				(firstPerson ? g_looseFirst : g_loose).insert(others.begin(), others.end());
				if (jumps.empty()) return;
				const bool whole = jump.Whole();
				if (whole && !firstPerson) g_loose.insert(jumps.begin(), jumps.end());
				if (whole && g_jump[firstPerson].empty()) g_jump[firstPerson] = label;
				logger::info("Animation packs: {} jump animations of another mod in {}{}, such as {}{}", jumps.size(), label, firstPerson ? " (first person)" : "", jumps.front(),
					whole ? "" : ": not a whole jump, VPC's jumps stay");
			}
		};

		void ScanLoose(const fs::path& anims, bool firstPerson)
		{
			Plain plain;
			std::size_t repaired = 0;
			std::error_code ignore;
			for (int sub = 0; sub < 3; ++sub) {
				std::error_code ec;
				for (fs::directory_iterator it(sub ? anims / kSubs[sub] : anims, ec), end; !ec && it != end; it.increment(ec)) {
					const auto name = Lower(Name(it->path()));
					if (!(firstPerson ? MattersFirst(name) : Matters(name))) continue;
					if (!it->is_regular_file(ignore)) continue;
					const auto size = it->file_size(ignore);
					if (size == 0 || size > 0x1000000) continue;

					const auto same = [&](const OwnFile& o) { return o.name == name && o.size == size; };
					std::string bytes;
					if (std::ranges::any_of(kOwnLoose, same) || std::ranges::any_of(kRepaired, same)) {
						bytes = AnimPacks::ReadText(it->path());
						if (Known(kOwnLoose, name, bytes)) continue;
						if (Known(kRepaired, name, bytes)) {
							++repaired;
							continue;
						}
					}
					if (const auto folder = GameFolder(firstPerson, kSubs[sub]); PlainJumps::GameFileSize(folder, name) == size) {
						if (bytes.empty()) bytes = AnimPacks::ReadText(it->path());
						std::vector<std::uint8_t> theirs;
						if (PlainJumps::GameFile(folder, name, theirs) && theirs.size() == bytes.size() && std::memcmp(theirs.data(), bytes.data(), bytes.size()) == 0) continue;
					}
					plain.Add(sub, name);
				}
			}
			if (repaired) logger::info("Animation packs: {} plain files are the game's own jumps repaired (Bowlegged jump animation fix), VPC's jumps stay", repaired);
			plain.Take("plain animation files", firstPerson);
		}

		std::unordered_map<std::string, std::size_t> ActivePlugins()
		{
			std::unordered_map<std::string, std::size_t> out;
			wchar_t* local = nullptr;
			std::size_t size = 0;
			if (_wdupenv_s(&local, &size, L"LOCALAPPDATA") != 0 || !local) return out;
			const fs::path base(local);
			std::free(local);
			std::error_code ec;
			const char* game = fs::exists("SkyrimVR.exe", ec) ? "Skyrim VR" : fs::exists("Galaxy64.dll", ec) ? "Skyrim Special Edition GOG" :
				fs::exists("EOSSDK-Win64-Shipping.dll", ec) ? "Skyrim Special Edition EPIC" : "Skyrim Special Edition";
			std::istringstream in(AnimPacks::ReadText(base / game / "plugins.txt"));
			for (std::string line; std::getline(in, line);) {
				while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
				if (line.size() > 1 && line[0] == '*') out.emplace(Lower(std::string_view(line).substr(1)), out.size());
			}
			return out;
		}

		bool Master(const fs::path& plugin)
		{
			if (!Lower(Name(plugin)).ends_with(".esp")) return true;
			std::uint32_t head[3]{};
			std::ifstream f(plugin, std::ios::binary);
			return f.read(reinterpret_cast<char*>(head), sizeof(head)) && (head[2] & 1) != 0;
		}

		void ScanArchives()
		{
			const auto active = ActivePlugins();
			if (active.empty()) {
				logger::info("Animation packs: archives of other mods are not looked at, no active plugins found in plugins.txt");
				return;
			}
			struct Hit
			{
				std::string name;
				fs::path path;
				std::size_t order;
				std::vector<std::vector<std::string>> files;
			};
			std::vector<std::string> folders;
			for (const bool first : { false, true }) {
				for (const char* sub : kSubs) folders.push_back(GameFolder(first, sub));
			}
			std::vector<Hit> hits;
			std::error_code ec;
			for (fs::directory_iterator it("Data", ec), end; !ec && it != end; it.increment(ec)) {
				const auto name = Name(it->path()), lower = Lower(name);
				if (!lower.ends_with(".bsa") || lower.starts_with("skyrim - ")) continue;
				Guarded(it->path(), [&] {
					for (const char* ext : { ".esm", ".esl", ".esp" }) {
						const auto plugin = active.find(lower.substr(0, lower.size() - 4) + ext);
						if (plugin == active.end()) continue;
						Hit hit{ name, it->path(), plugin->second, {} };
						if (!PlainJumps::ArchiveFiles(it->path(), folders, hit.files)) return;
						if (!Master(fs::path(it->path()).replace_extension(ext))) hit.order += 100000;
						hits.push_back(std::move(hit));
						return;
					}
				});
			}
			std::ranges::sort(hits, {}, &Hit::order);
			for (const auto& hit : hits) Guarded(hit.path, [&] {
				for (const bool first : { false, true }) {
					Plain plain;
					std::vector<std::string> own;
					for (int sub = 0; sub < 3; ++sub) {
						const auto folder = GameFolder(first, kSubs[sub]);
						for (const auto& f : hit.files[(first ? 3 : 0) + sub]) {
							const bool ours = std::ranges::find(kOwnLoose, std::string_view(f), &OwnFile::name) != std::end(kOwnLoose);
							const bool wanted = first ? MattersFirst(f) : Matters(f);
							if (!ours && !wanted) continue;
							std::vector<std::uint8_t> theirs, game;
							if (const auto size = PlainJumps::ArchiveFileSize(hit.path, folder, f); size == 0 || (size == PlainJumps::GameFileSize(folder, f) &&
								PlainJumps::ArchiveFile(hit.path, folder, f, theirs) && PlainJumps::GameFile(folder, f, game) && theirs == game)) continue;
							if (ours) own.push_back(folder + "\\" + f);
							if (wanted) plain.Add(sub, f);
						}
					}
					for (const auto& path : own) {
						if (!JumpFile(std::string_view(path).substr(path.rfind('\\') + 1)) || plain.jump.Whole()) g_archived[path] = hit.path;
					}
					plain.Take(hit.name, first);
				}
			});
		}

		std::string Key(const fs::path& submod)
		{
			auto s = Lower(PathText::Utf8(submod));
			std::ranges::replace(s, '\\', '/');
			const auto at = s.find("meshes/actors/");
			return at == std::string::npos ? s : s.substr(at + 14);
		}

		void FindHeldOff()
		{
			if (g_loose.empty()) return;
			for (const auto& own : kOwn) {
				if (own.others >= 0 || !own.submod.starts_with("character/animations/")) continue;
				const auto dir = fs::path(kActors) / own.submod;
				std::error_code ec;
				if (!fs::is_directory(dir, ec) || PlainJumps::IsJumpPack(dir)) continue;
				for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
					const auto below = Lower(PathText::Utf8(it->path().lexically_relative(dir)));
					if (!g_loose.contains(below)) continue;
					g_heldOff.emplace_back(own.submod);
					logger::info("Animation packs: {} left out, another mod has {}", own.submod, below);
					break;
				}
			}
		}

		void FindLowered()
		{
			if (g_swimLow.empty()) return;
			for (const auto& own : kOwn) {
				if (own.others < kUnderwater || !own.submod.starts_with("character/animations/")) continue;
				const auto files = ReadFolder(fs::path(kActors) / own.submod, true).files;
				const auto same = std::ranges::find_if(files, [](const auto& f) { return !f.empty && g_swimLow.contains(f.name); });
				if (same == files.end()) continue;
				g_lowered.emplace_back(own.submod);
				logger::info("Animation packs: {} below all others, another mod's swimming pack has {}", own.submod, same->name);
			}
		}

		std::int32_t Wanted(const Own& own)
		{
			if (!g_others) return own.first;
			return std::ranges::find(g_lowered, own.submod) != g_lowered.end() ? Lowered(own) : own.others;
		}

		std::optional<std::int64_t> PriorityIn(const std::string& text)
		{
			static const std::regex re(R"re("priority"\s*:\s*(-?\d+))re");
			std::smatch m;
			if (!std::regex_search(text, m, re)) return std::nullopt;
			return std::strtoll(m[1].str().c_str(), nullptr, 10);
		}

		std::string WithPriority(const std::string& text, std::int64_t priority)
		{
			static const std::regex re(R"re("priority"\s*:\s*-?\d+)re");
			return std::regex_replace(text, re, fmt::format("\"priority\": {}", priority), std::regex_constants::format_first_only);
		}

		std::string Bare(const std::string& text)
		{
			static const std::regex off(R"re("disabled"\s*:\s*(true|false)\s*,?)re");
			const auto whole = WithPriority(text, 0);
			const std::string head(AnimPacks::Head(whole));
			auto s = std::regex_replace(head, off, "", std::regex_constants::format_first_only) + whole.substr(head.size());
			std::erase_if(s, [](unsigned char c) { return std::isspace(c) != 0; });
			return s;
		}

		std::uint64_t Hash(std::string_view s)
		{
			std::uint64_t h = 0xCBF29CE484222325;
			for (const unsigned char c : s) h = (h ^ c) * 0x100000001B3;
			return h;
		}

		bool Write(const fs::path& path, const std::string& text)
		{
			{
				std::ofstream out(path, std::ios::binary | std::ios::trunc);
				out << text;
			}
			if (AnimPacks::ReadText(path) == text) return true;
			std::error_code ec;
			fs::remove(path, ec);
			return false;
		}

		struct Note
		{
			std::uint64_t written{ 0 };
			bool heldOff{ false };
		};

		std::map<std::string, Note> ReadNotes()
		{
			std::map<std::string, Note> out;
			std::ifstream f(kList);
			for (std::string line; std::getline(f, line);) {
				if (!line.empty() && line.back() == '\r') line.pop_back();
				if (line.size() < 20 || line[16] != ' ' || line[18] != ' ') continue;
				out[line.substr(19)] = { std::strtoull(line.substr(0, 16).c_str(), nullptr, 16), line[17] == 'o' };
			}
			return out;
		}

		bool WriteNotes(const std::map<std::string, Note>& notes)
		{
			std::error_code ec;
			std::string text;
			for (const auto& [dir, n] : notes) {
				if (n.written || n.heldOff) text += fmt::format("{:016X} {} {}\n", n.written, n.heldOff ? 'o' : '-', dir);
			}
			if (!text.empty()) return AnimPacks::ReadText(kList) == text || Write(kList, text);
			fs::remove(kList, ec);
			return !fs::exists(kList, ec);
		}
	}

	bool OthersFirst()
	{
		return g_others.load(std::memory_order_relaxed);
	}

	const std::string& JumpPack(bool firstPerson)
	{
		return g_jump[firstPerson];
	}

	std::int64_t Priority(const std::filesystem::path& submod, std::int64_t fromFiles)
	{
		const auto key = Key(submod);
		const auto own = std::ranges::find(kOwn, std::string_view(key), &Own::submod);
		if (own == std::end(kOwn) || (fromFiles != own->first && fromFiles != own->others && (own->others < kUnderwater || fromFiles != Lowered(*own)))) return fromFiles;
		return Wanted(*own);
	}

	bool HeldOff(const std::filesystem::path& submod)
	{
		return std::ranges::find(g_heldOff, Key(submod)) != g_heldOff.end();
	}

	bool Has(std::string_view fileName, bool female, bool weaponOut)
	{
		if (!OthersFirst()) return false;
		const auto it = g_names.find(std::string(fileName));
		return it != g_names.end() && (it->second >> ((female ? 1 : 0) + (weaponOut ? 2 : 0)) & 1) != 0;
	}

	bool Swims(std::string_view fileName)
	{
		return OthersFirst() && g_swim.contains(std::string(fileName));
	}

	bool Served(std::string_view path)
	{
		return g_served.contains(std::string(path));
	}

	bool OwnGetUp()
	{
		return g_ownGetUp.load(std::memory_order_relaxed);
	}

	bool PlayerGetUp()
	{
		return g_playerGetUp.load(std::memory_order_relaxed);
	}

	bool IsGetUpPack(const std::filesystem::path& submod)
	{
		return Key(submod) == kGetUpPack;
	}

	namespace
	{
		void FemaleRuns()
		{
			const auto& cfg = GetConfig();
			if (cfg.femaleRunReplacer || !cfg.enabled) return;
			if (REL::Module::IsVR() || !Inject::CanServe()) {
				logger::warn("Female runs: the resource registry is unavailable. Loose files stay in use.");
				return;
			}
			const auto folder = GameFolder(false, "female");
			unsigned restored = 0;
			for (const std::string name : { "mt_runforward.hkx", "mt_runforwardleft.hkx", "mt_runforwardright.hkx",
				"mt_runleft.hkx", "mt_runright.hkx", "mt_runbackward.hkx", "mt_runbackwardleft.hkx", "mt_runbackwardright.hkx" }) {
				Guarded(name, [&] {
					const auto path = folder + "\\" + name;
					std::vector<std::uint8_t> current, original;
					if (g_served.contains(path) || !Inject::ReadFile(path.c_str(), current) ||
						!Known(kOwnLoose, name, { reinterpret_cast<const char*>(current.data()), current.size() })) return;
					if (!PlainJumps::GameFile(folder, name, original) || original.empty() || !Inject::ServeFile(path.c_str(), std::move(original))) {
						logger::warn("Female runs: could not restore {}", name);
						return;
					}
					++restored;
				});
			}
			logger::info("Female runs: restored {} of 8 from Skyrim - Animations.bsa", restored);
		}

		void GetUps()
		{
			if (REL::Module::IsVR()) return;
			const auto& cfg = GetConfig();
			const auto folder = GameFolder(false, "");
			for (const std::string name : kGetUps) Guarded(name, [&] {
				const auto path = folder + "\\" + name;
				std::vector<std::uint8_t> bytes;
				if (g_served.contains(path) || !Inject::ReadFile(path.c_str(), bytes) || !Known(kOwnLoose, name, { reinterpret_cast<const char*>(bytes.data()), bytes.size() })) {
					if (!cfg.fastGetUp || !cfg.npcFastGetUp) logger::info("Get-up: {} is another mod's, left alone", name);
					return;
				}
				g_ownGetUp = true;
				const auto put = [&](const std::string& where, const char* whose) {
					const bool ok = PlainJumps::GameFile(folder, name, bytes) && Inject::ServeFile(where.c_str(), std::move(bytes));
					logger::info("Get-up: {} {} for {}", name, ok ? "of the game in place of VPC's" : "of VPC stays, the game's could not be put in its place,", whose);
				};
				if (!cfg.npcFastGetUp) put(path, PlayerGetUp() ? "NPCs" : "everyone");
				else if (!cfg.fastGetUp && PlayerGetUp()) put(folder + "\\openanimationreplacer\\vpc-getup\\player\\" + name, "the player");
			});
		}
	}

	void OnDataLoaded()
	{
		static bool s_done = false;
		if (std::exchange(s_done, true)) return;
		for (const auto& [path, archive] : g_archived) Guarded(archive, [&] {
			const auto at = path.rfind('\\');
			std::vector<std::uint8_t> now, theirs;
			if (!Inject::ReadFile(path.c_str(), now) || !Known(kOwnLoose, std::string_view(path).substr(at + 1), { reinterpret_cast<const char*>(now.data()), now.size() })) return;
			const bool ok = PlainJumps::ArchiveFile(archive, path.substr(0, at), path.substr(at + 1), theirs) && Inject::ServeFile(path.c_str(), std::move(theirs));
			if (ok) g_served.insert(path);
			logger::info("Animation packs: {} {}", path, (ok ? "in place of VPC's, from " : "of VPC stays in front of the one in ") + Name(archive));
		});
		FemaleRuns();
		GetUps();
	}

	void CheckLightClips()
	{
		if (!GetConfig().enabled || REL::Module::IsVR()) return;
		const auto folder = GameFolder(false, "");
		std::uint32_t original = 0;
		for (std::size_t i = 0; i < LightChain::kFiles.size(); ++i) {
			const std::string name{ LightChain::kFiles[i] };
			Guarded(name, [&] {
				std::vector<std::uint8_t> now, game;
				const auto path = folder + "\\" + name;
				if (Inject::ReadFile(path.c_str(), now) && PlainJumps::GameFile(folder, name, game) && !game.empty() && now == game) {
					original |= 1u << i;
				} else if (GetConfig().logDiagnostics) {
					logger::info("Light chains: keeping the arm fade for {}", name);
				}
			});
		}
		g_lightClips.store(original, std::memory_order_relaxed);
		if (GetConfig().logDiagnostics) logger::info("Light chains: original clips {:#04x}", original);
	}

	bool OriginalLight(std::string_view path)
	{
		return LightChain::Ordinary(path, g_lightClips.load(std::memory_order_relaxed));
	}

	bool Foreign(std::string_view bound, bool firstPerson)
	{
		if (!OthersFirst() || bound.empty() || bound.size() > 512) return false;
		const auto low = Lower(bound);
		if (low.find("mt_jumpfall") != std::string::npos && std::ranges::any_of(g_ground, [&](const auto& g) { return low.find(g) != std::string::npos; })) return false;
		if (low.find("dynamicanimationreplacer\\") != std::string::npos) return true;
		if (const auto at = low.find("openanimationreplacer\\"); at != std::string::npos) {
			const auto pack = std::string_view(low).substr(at + 22);
			return AnimPacks::PackLabel(pack.substr(0, pack.find('\\'))).empty();
		}
		const auto& loose = firstPerson ? g_looseFirst : g_loose;
		return !loose.empty() && loose.contains(low.substr(low.starts_with("animations\\") ? 11 : 0));
	}

	std::string Summary()
	{
		std::string out;
		if (!g_jump[0].empty()) out += "Jump animations come from: " + g_jump[0] + "\n";
		for (const auto& d : g_heldOff) {
			const auto at = d.find(" - ");
			out += "Off, another mod has the same animation files: " + d.substr(at == std::string::npos ? d.rfind('/') + 1 : at + 3) + "\n";
		}
		if (g_playerSet) out += fmt::format("{} packs keep the priority saved in Open Animation Replacer.\n", g_playerSet);
		if (!out.empty()) out.pop_back();
		return out;
	}

	void Latch()
	{
		const auto& cfg = GetConfig();
		g_others = cfg.animationPackOrder == 0;
		logger::info("Animation packs: {} (iAnimationPackOrder {})", OthersFirst() ? "other mods' packs first" : "this mod's packs first", cfg.animationPackOrder);
		if (!OthersFirst() || !cfg.enabled) return;
		const auto start = std::chrono::steady_clock::now();
		std::size_t packs = 0;
		std::error_code ec;
		const bool hasOAR = fs::exists("Data/SKSE/Plugins/OpenAnimationReplacer.dll", ec), hasDAR = fs::exists("Data/SKSE/Plugins/DynamicAnimationReplacer.dll", ec);
		const fs::path third = "Data/meshes/actors/character/animations", first = "Data/meshes/actors/character/_1stperson/animations";
		for (const bool fp : { false, true }) {
			const auto& anims = fp ? first : third;

			if (hasOAR || (!hasDAR && cfg.clipReplacer)) Guarded(anims / "OpenAnimationReplacer", [&] { packs += ScanPacks(anims, {}, fp, hasOAR); });

			for (auto root = anims.parent_path(); hasOAR && root != "Data"; root = root.parent_path()) {
				Guarded(root / "OpenAnimationReplacer", [&] { packs += ScanPacks(root, anims.lexically_relative(root), fp, hasOAR); });
			}
			if (hasOAR || hasDAR) Guarded(anims / "DynamicAnimationReplacer", [&] { packs += ScanDar(anims, fp, hasOAR); });
			Guarded(anims, [&] { ScanLoose(anims, fp); });
		}
		Guarded("Data", [] { ScanArchives(); });
		Guarded(kActors, [] {
			FindHeldOff();
			FindLowered();
		});
		const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		logger::info("Animation packs: {} packs of other mods read, {} plain animation files of other mods, {:.0f} ms. Jumps: {}{}", packs, g_loose.size(), ms,
			g_jump[0].empty() ? std::string("this mod's") : "left to " + g_jump[0], g_jump[1].empty() ? std::string() : ", first person left to " + g_jump[1]);
	}

	namespace
	{
		struct Counts
		{
			std::size_t written{ 0 }, removed{ 0 }, failed{ 0 };
		};

		bool SplitFromOff(const Own& own)
		{
			constexpr std::string_view kStrokes = "-s";
			static const std::regex f1(R"re(^\s*\{\s*"disabled")re");
			if (!own.submod.ends_with(kStrokes)) return false;
			const auto from = AnimPacks::ReadText(fs::path(kActors) / own.submod.substr(0, own.submod.size() - kStrokes.size()) / "user.json");
			return AnimPacks::DisabledIn(from).value_or(false) && (PriorityIn(from) == own.first || std::regex_search(from, f1));
		}

		void LatchGetUp()
		{
			g_playerGetUp = false;
			const auto& cfg = GetConfig();
			if (cfg.fastGetUp == cfg.npcFastGetUp || REL::Module::IsVR()) return;
			std::error_code ec;
			const auto dir = fs::path(kActors) / kGetUpPack;
			for (const std::string name : kGetUps) {
				if (g_archived.contains(GameFolder(false, "") + "\\" + name) || !fs::exists(dir / name, ec) ||
					!Known(kOwnLoose, name, AnimPacks::ReadText(fs::path(kActors) / "character" / "animations" / name))) return;
			}
			g_playerGetUp = true;
		}

		void ApplyOne(const Own& own, std::map<std::string, Note>& notes, Counts& n)
		{
			std::error_code ec;
			const auto dir = fs::path(kActors) / own.submod;
			const auto config = AnimPacks::ReadText(dir / "config.json");
			const auto shipped = PriorityIn(config);
			if (!shipped) return;
			const std::string key(own.submod);
			auto& note = notes[key];
			const std::int64_t want = Wanted(own);
			const auto file = dir / "user.json", backup = dir / "user.json.vpcbak";
			const auto reads = [](const fs::path& p) {
				Json json;
				return ReadJson(p, json);
			};
			if (fs::exists(backup, ec)) {
				const bool copy = !reads(file) && reads(backup);
				if (!copy || Write(file, AnimPacks::ReadText(backup))) fs::remove(backup, ec);
			}
			auto user = AnimPacks::ReadText(file);
			std::optional<bool> off;
			if (!user.empty() && !reads(file)) {
				off = AnimPacks::DisabledIn(user);
				if (AnimPacks::SetAside(dir)) user.clear();
			}
			const auto has = user.empty() ? shipped : PriorityIn(user);
			const bool ours = user.empty() || (note.written && note.written == Hash(user)) ||
				(has && (*has == own.first || *has == own.others || (own.others >= kUnderwater && *has == Lowered(own)) || *has == *shipped) && Bare(user) == Bare(config));
			const bool hold = HeldOff(dir);
			const bool getUp = own.submod == kGetUpPack;
			if (!ours) {
				note.written = 0;
				if (getUp && AnimPacks::DisabledIn(user).value_or(false) == PlayerGetUp() && !AnimPacks::SetSubmodDisabled(dir, !PlayerGetUp())) ++n.failed;
				if (hold && !AnimPacks::DisabledIn(user).value_or(false)) std::erase(g_heldOff, key);
				if (has && *has != want) {
					++g_playerSet;
					logger::info("Animation packs: {} keeps the user.json saved in Open Animation Replacer (priority {}, by this setting {})", key, *has, want);
				}

				if (!note.heldOff || (hold && AnimPacks::DisabledIn(user).value_or(false))) return;
				if (hold || !AnimPacks::DisabledIn(user).value_or(false) || AnimPacks::SetSubmodDisabled(dir, false)) {
					note.heldOff = false;
					logger::info("Animation packs: {} is on again", key);
				} else {
					++n.failed;
				}
				return;
			}
			bool disabled = AnimPacks::DisabledIn(user).value_or(off.value_or(AnimPacks::DisabledIn(config).value_or(false)));
			const bool back = note.heldOff && !hold;
			if (hold && !disabled) {
				if (!note.heldOff) {
					note.heldOff = true;
					if (!WriteNotes(notes)) {
						note.heldOff = false;
						logger::warn("Animation packs: {} stays on, {} could not be written", key, kList);
					}
				}
				disabled = note.heldOff;
			} else if (back) {
				disabled = false;
			}
			if (getUp) disabled = !PlayerGetUp();
			auto text = WithPriority(config, want);

			if (disabled != AnimPacks::DisabledIn(config).value_or(false) || SplitFromOff(own)) text = AnimPacks::WithDisabled(text, disabled);
			bool ok = true;
			note.written = 0;
			if (text == config) {
				if (!user.empty() || fs::exists(file, ec)) {
					ok = fs::remove(file, ec);
					++(ok ? n.removed : n.failed);
				}
			} else if (text == user) {
				note.written = Hash(user);
			} else if (Write(file, text)) {
				note.written = Hash(text);
				++n.written;
			} else {
				ok = false;
				++n.failed;
			}
			if (back && ok) note.heldOff = false;
		}

		void KeepSplitOff()
		{
			std::error_code ec;
			for (const auto& own : kOwn) {
				const auto dir = fs::path(kActors) / own.submod;
				if (SplitFromOff(own) && fs::exists(dir / "config.json", ec) && !fs::exists(dir / "user.json", ec) && AnimPacks::SetSubmodDisabled(dir, true))
					logger::info("Animation packs: {} stays off, as the folder it was split from", own.submod);
			}
		}
	}

	void KeepOff(const std::filesystem::path& submod)
	{
		Guarded(submod, [&] {
			auto notes = ReadNotes();
			const auto note = notes.find(Key(submod));
			if (note == notes.end() || !note->second.heldOff) return;
			note->second.heldOff = false;
			WriteNotes(notes);
		});
	}

	void Apply()
	{
		std::error_code ec;
		Guarded(kActors, [] { KeepSplitOff(); });
		Guarded(kActors, [] { LatchGetUp(); });
		if (!fs::exists("Data/SKSE/Plugins/OpenAnimationReplacer.dll", ec)) {
			if (fs::exists(kList, ec)) Guarded(kList, [] {
				auto notes = ReadNotes();
				for (auto& [dir, note] : notes) {
					if (note.heldOff && AnimPacks::RestoreSubmod(fs::path(kActors) / dir)) note.heldOff = false;
				}
				WriteNotes(notes);
			});
			return;
		}
		Counts n;
		Guarded(kActors, [&] {
			auto notes = ReadNotes();
			for (const auto& own : kOwn) Guarded(own.submod, [&] { ApplyOne(own, notes, n); });
			if (!WriteNotes(notes)) logger::warn("Animation packs: {} could not be written", kList);
		});
		logger::info("Animation packs: user.json for {}: {} written, {} removed, {} left as the player saved them{}", OthersFirst() ? "other packs first" : "this mod first",
			n.written, n.removed, g_playerSet, n.failed ? fmt::format(", {} could NOT be changed (the pack folder is not writable)", n.failed) : std::string());
	}
}
