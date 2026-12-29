// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "graph_graft.h"

#include "beast_graft.h"
#include "hkx_packfile.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <format>
#include <mutex>
#include <utility>

namespace VPC::Inject
{
	namespace
	{
		namespace Off
		{
			constexpr std::uint32_t kNodeName = 0x38;
			constexpr std::uint32_t kGraphData = 0x88;
			constexpr std::uint32_t kDataVariableInfos = 0x20;
			constexpr std::uint32_t kDataPropInfos = 0x30;
			constexpr std::uint32_t kDataEventInfos = 0x40;
			constexpr std::uint32_t kDataWordMin = 0x50;
			constexpr std::uint32_t kDataWordMax = 0x60;
			constexpr std::uint32_t kDataValues = 0x70;
			constexpr std::uint32_t kDataStrings = 0x78;
			constexpr std::uint32_t kStrEvents = 0x10;
			constexpr std::uint32_t kStrVariables = 0x30;
			constexpr std::uint32_t kStrProps = 0x40;
			constexpr std::uint32_t kValuesWord = 0x10;
			constexpr std::uint32_t kCharAnimNames = 0x30;
			constexpr std::uint32_t kSMStates = 0x90;
			constexpr std::uint32_t kSMStartState = 0x68;
			constexpr std::uint32_t kSMWildcards = 0xA0;
			constexpr std::uint32_t kStateTransitions = 0x50;
			constexpr std::uint32_t kStateGenerator = 0x58;
			constexpr std::uint32_t kStateName = 0x60;
			constexpr std::uint32_t kStateId = 0x68;
			constexpr std::uint32_t kTransitions = 0x10;
			constexpr std::uint32_t kTransStride = 0x48;
			constexpr std::uint32_t kTransEffect = 0x20;
			constexpr std::uint32_t kTransCondition = 0x28;
			constexpr std::uint32_t kTransPriority = 0x40;
			constexpr std::uint32_t kEffectSelfMode = 0x48;
			constexpr std::uint32_t kTransEvent = 0x30;
			constexpr std::uint32_t kTransTo = 0x34;
			constexpr std::uint32_t kTransFromNested = 0x38;
			constexpr std::uint32_t kTransToNested = 0x3C;
			constexpr std::uint32_t kVarInfoSize = 6;
		}

		enum : std::uint8_t { kValObj = 0, kValAnchor = 1, kValNull = 2 };
		enum : std::uint8_t { kOpSetPtr = 1, kOpArrayReplace = 2, kOpArrayAppend = 3, kOpSetBytes = 4, kOpTransReplace = 5, kOpTransRemove = 6 };
		enum : std::uint8_t { kSkipEvent = 0, kSkipVar = 1, kSkipNode = 2, kSkipProp = 3 };
		enum : std::uint8_t { kRemapEvent = 0, kRemapVar = 1, kRemapProp = 2 };

		struct Value
		{
			std::uint8_t kind{ kValNull };
			std::uint32_t idx{ 0 };
		};
		struct Remap
		{
			std::uint32_t off{ 0 };
			std::uint8_t kind{ 0 };
			std::string name;
		};
		struct Anchor
		{
			std::uint8_t base{ 0 };
			std::string cls, name;
			std::int32_t stateId{ -1 };
			std::vector<std::uint32_t> derefs;
			std::string expectClass;
		};
		struct Symbol
		{
			std::string name;
			std::uint8_t type{ 0 };
			std::uint16_t role{ 0 }, roleFlags{ 0 };
			std::int32_t word{ 0 };
			std::uint32_t flags{ 0 };
		};
		struct Skip
		{
			std::uint8_t kind{ 0 };
			std::string cls, name;
		};
		struct FragObj
		{
			std::string cls;
			std::uint32_t sig{ 0 };
			std::vector<std::uint8_t> region;
			std::vector<std::pair<std::uint32_t, std::uint32_t>> locals;
			std::vector<std::pair<std::uint32_t, Value>> ptrs;
			std::vector<Remap> remaps;
		};
		struct Op
		{
			std::uint8_t kind{ 0 };
			std::uint32_t anchor{ 0 }, field{ 0 };
			Value value;
			std::uint8_t expectMode{ 0 };
			std::string expectCls, expectName;
			std::uint32_t oldAnchor{ 0 };
			std::vector<std::uint8_t> newBytes, oldBytes;
			std::string keyEvent;
			std::int32_t keyTo{ 0 }, keyFromNested{ 0 }, keyToNested{ 0 };
			std::vector<std::uint8_t> element;
			std::vector<std::pair<std::uint32_t, Value>> ptrs;
			std::vector<Remap> remaps;
			std::uint32_t sm{ 0 };
			std::string toState;
		};
		struct Feature
		{
			std::string name, requiresApplied, requiresSkipped;
			std::vector<Skip> skips;
			std::vector<Symbol> events, variables, props;
			std::vector<std::string> anims;
			std::vector<Anchor> anchors;
			std::vector<FragObj> objects;
			std::vector<Op> ops;
		};
		struct Target
		{
			std::string path;
			std::vector<Feature> features;
		};

		std::string Join(const std::vector<std::string>& a_parts)
		{
			std::string out;
			for (const auto& p : a_parts) {
				if (!out.empty()) out += "; ";
				out += p;
			}
			return out;
		}

		constexpr std::string_view kHoldFeature = "hold attack";
		constexpr std::pair<std::string_view, std::string_view> kVanillaPowerAttacks[] = {
			{ "DualWield_PowerAttackForward", "DualWield_PowerAttackForwardBehavior" },
			{ "H2H_AttackRightPowerCombo", "H2H_AttackRightPowerCombo_iStateGen" },
			{ "LeftHand_AttackPowerForward", "LeftHand_AttackPowerForwardBehavior" },
			{ "LeftHand_AttackPowerInPlace", "LeftHand_AttackPowerInPlace_Behavior" },
			{ "LeftHand_AttackPowerRight", "LeftHand_AttackPowerRightBehavior" },
			{ "LeftHand_AttackPowerLeft", "LeftHand_AttackPowerLeftBehavior" },
			{ "LeftHand_AttackPowerBack", "LeftHand_AttackPowerBackBehavior" },
			{ "H2H_AttackRightPowerForwardRightHand", "H2H_AttackRightPowerForwardRightHandBehavior" },
			{ "H2H_AttackRightPowerForwardLeftHand", "H2H_AttackRightPowerForwardLeftHandBehavior" },
			{ "Weap_DefaultAttackPower_MSG", "Weap_AttackPower_MSG" },
			{ "Weap_DefaultAttackPowerRight", "Weap_AttackPowerRight_MSG" },
			{ "Weap_DefaultAttackPowerLft_MSG", "Weap_AttackPowerLft_MSG" },
			{ "Weap_DefaultAttackPowerBwd", "Weap_AttackPowerBwd_MSG" },
			{ "Weap_DefaultAttackPowerFwd", "Weap_AttackPowerFwd_MSG" },
		};

		GraftOptions g_options;
		std::vector<Target> g_data;
		std::vector<std::string> g_targetPaths;

		class Reader
		{
		public:
			explicit Reader(const std::vector<std::uint8_t>& a_b) :
				_b(a_b) {}
			bool ok() const { return _ok; }
			template <class T>
			T get()
			{
				T v{};
				if (_p + sizeof(T) > _b.size()) {
					_ok = false;
					return v;
				}
				std::memcpy(&v, _b.data() + _p, sizeof(T));
				_p += sizeof(T);
				return v;
			}
			std::string str()
			{
				const auto n = get<std::uint16_t>();
				if (!_ok || _p + n > _b.size()) {
					_ok = false;
					return {};
				}
				std::string s(reinterpret_cast<const char*>(_b.data() + _p), n);
				_p += n;
				return s;
			}
			std::vector<std::uint8_t> bytes(std::size_t a_n)
			{
				if (_p + a_n > _b.size()) {
					_ok = false;
					return {};
				}
				std::vector<std::uint8_t> v(_b.begin() + _p, _b.begin() + _p + a_n);
				_p += a_n;
				return v;
			}
			Value value()
			{
				Value v;
				v.kind = get<std::uint8_t>();
				v.idx = get<std::uint32_t>();
				return v;
			}
			std::vector<Remap> remaps()
			{
				std::vector<Remap> out(get<std::uint32_t>());
				for (auto& r : out) {
					r.off = get<std::uint32_t>();
					r.kind = get<std::uint8_t>();
					r.name = str();
				}
				return out;
			}

		private:
			const std::vector<std::uint8_t>& _b;
			std::size_t _p{ 0 };
			bool _ok{ true };
		};

		std::vector<Symbol> ReadVars(Reader& r)
		{
			std::vector<Symbol> out(r.get<std::uint32_t>());
			for (auto& s : out) {
				s.name = r.str();
				s.type = r.get<std::uint8_t>();
				s.role = r.get<std::uint16_t>();
				s.roleFlags = r.get<std::uint16_t>();
				s.word = r.get<std::int32_t>();
			}
			return out;
		}

		bool Valid(const Feature& a_f)
		{
			const auto nA = a_f.anchors.size(), nO = a_f.objects.size();
			auto value = [&](const Value& v) { return v.kind == kValNull || (v.kind == kValObj && v.idx < nO) || (v.kind == kValAnchor && v.idx < nA); };
			for (const auto& o : a_f.objects) {
				const auto n = o.region.size();
				if (n < 16) return false;
				for (const auto& [src, dst] : o.locals) {
					if (std::uint64_t(src) + 8 > n || dst >= n) return false;
				}
				for (const auto& [src, v] : o.ptrs) {
					if (std::uint64_t(src) + 8 > n || !value(v)) return false;
				}
				for (const auto& r : o.remaps) {
					if (std::uint64_t(r.off) + 4 > n) return false;
				}
			}
			for (const auto& op : a_f.ops) {
				if (op.anchor >= nA || !value(op.value)) return false;
				if (op.kind == kOpArrayReplace && op.oldAnchor >= nA) return false;
				if (op.kind == kOpTransReplace) {
					if (op.sm >= nA || op.element.size() != Off::kTransStride) return false;
					for (const auto& [off, v] : op.ptrs) {
						if (off + 8 > Off::kTransStride || !value(v)) return false;
					}
					for (const auto& r : op.remaps) {
						if (r.off + 4 > Off::kTransStride) return false;
					}
				}
			}
			return true;
		}

		bool Parse(const std::vector<std::uint8_t>& a_b, std::string& a_why)
		{
			Reader r(a_b);
			if (a_b.size() < 8 || std::memcmp(a_b.data(), "VPCG", 4) != 0) {
				a_why = "not a VPCG file";
				return false;
			}
			r.get<std::uint32_t>();
			if (r.get<std::uint32_t>() != 1) {
				a_why = "unsupported VPCG version";
				return false;
			}
			std::vector<Target> data(r.get<std::uint32_t>());
			for (auto& t : data) {
				t.path = r.str();
				t.features.resize(r.get<std::uint32_t>());
				for (auto& f : t.features) {
					f.name = r.str();
					f.requiresApplied = r.str();
					f.requiresSkipped = r.str();
					f.skips.resize(r.get<std::uint32_t>());
					for (auto& s : f.skips) {
						s.kind = r.get<std::uint8_t>();
						s.cls = r.str();
						s.name = r.str();
					}
					f.events.resize(r.get<std::uint32_t>());
					for (auto& e : f.events) {
						e.name = r.str();
						e.flags = r.get<std::uint32_t>();
					}
					f.variables = ReadVars(r);
					f.props = ReadVars(r);
					f.anims.resize(r.get<std::uint32_t>());
					for (auto& a : f.anims) a = r.str();
					f.anchors.resize(r.get<std::uint32_t>());
					for (auto& a : f.anchors) {
						a.base = r.get<std::uint8_t>();
						a.cls = r.str();
						a.name = r.str();
						if (a.base == 1) a.stateId = r.get<std::int32_t>();
						a.derefs.resize(r.get<std::uint8_t>());
						for (auto& d : a.derefs) d = r.get<std::uint32_t>();
						a.expectClass = r.str();
					}
					f.objects.resize(r.get<std::uint32_t>());
					for (auto& o : f.objects) {
						o.cls = r.str();
						o.sig = r.get<std::uint32_t>();
						o.region = r.bytes(r.get<std::uint32_t>());
						o.locals.resize(r.get<std::uint32_t>());
						for (auto& l : o.locals) {
							l.first = r.get<std::uint32_t>();
							l.second = r.get<std::uint32_t>();
						}
						o.ptrs.resize(r.get<std::uint32_t>());
						for (auto& p : o.ptrs) {
							p.first = r.get<std::uint32_t>();
							p.second = r.value();
						}
						o.remaps = r.remaps();
					}
					f.ops.resize(r.get<std::uint32_t>());
					for (auto& op : f.ops) {
						op.kind = r.get<std::uint8_t>();
						switch (op.kind) {
						case kOpSetPtr:
							op.anchor = r.get<std::uint32_t>();
							op.field = r.get<std::uint32_t>();
							op.value = r.value();
							op.expectMode = r.get<std::uint8_t>();
							op.expectCls = r.str();
							op.expectName = r.str();
							break;
						case kOpArrayReplace:
							op.anchor = r.get<std::uint32_t>();
							op.field = r.get<std::uint32_t>();
							op.oldAnchor = r.get<std::uint32_t>();
							op.value = r.value();
							break;
						case kOpArrayAppend:
							op.anchor = r.get<std::uint32_t>();
							op.field = r.get<std::uint32_t>();
							op.value = r.value();
							break;
						case kOpSetBytes:
							{
								op.anchor = r.get<std::uint32_t>();
								op.field = r.get<std::uint32_t>();
								const auto n = r.get<std::uint32_t>();
								op.newBytes = r.bytes(n);
								op.oldBytes = r.bytes(n);
								break;
							}
						case kOpTransReplace:
						case kOpTransRemove:
							op.anchor = r.get<std::uint32_t>();
							op.keyEvent = r.str();
							op.keyTo = r.get<std::int32_t>();
							op.keyFromNested = r.get<std::int32_t>();
							op.keyToNested = r.get<std::int32_t>();
							if (op.kind == kOpTransReplace) {
								op.element = r.bytes(Off::kTransStride);
								op.ptrs.resize(r.get<std::uint32_t>());
								for (auto& p : op.ptrs) {
									p.first = r.get<std::uint32_t>();
									p.second = r.value();
								}
								op.remaps = r.remaps();
								op.sm = r.get<std::uint32_t>();
								op.toState = r.str();
							}
							break;
						default:
							a_why = "unknown operation in the graft data";
							return false;
						}
					}
				}
				if (!r.ok()) break;
				for (const auto& f : t.features) {
					if (!Valid(f)) {
						a_why = "graft data inconsistent (" + t.path + ": " + f.name + ")";
						return false;
					}
				}
			}
			if (!r.ok()) {
				a_why = "graft data truncated";
				return false;
			}
			g_data = std::move(data);
			g_targetPaths.clear();
			for (const auto& t : g_data) g_targetPaths.push_back(t.path);
			return true;
		}

		class Graft
		{
		public:
			explicit Graft(Packfile& a_pf) :
				_pf(a_pf) {}

			std::string error;
			int changes{ 0 };

			bool FindTables()
			{
				for (const auto& o : _pf.Objects()) {
					const auto cls = _pf.ClassOf(o);
					if (cls == "hkbBehaviorGraph" && !_data) {
						const auto d = _pf.PointerAt(o.offset + Off::kGraphData);
						if (!d) continue;
						_data = *d;
						_strings = _pf.PointerAt(*d + Off::kDataStrings).value_or(0);
						_values = _pf.PointerAt(*d + Off::kDataValues).value_or(0);
					} else if (cls == "hkbCharacterStringData" && !_charStrings) {
						_charStrings = o.offset;
					}
				}
				return (_data && _strings && _values) || _charStrings;
			}

			bool IsCharacterFile() const { return _charStrings != 0 && _data == 0; }

			std::vector<std::string> Names(std::uint32_t a_arrayOffset) const
			{
				std::vector<std::string> out;
				const auto a = _pf.ArrayAt(a_arrayOffset);
				for (std::int32_t i = 0; i < a.size; ++i) out.emplace_back(_pf.StringAt(a.dataOffset + i * 8));
				return out;
			}
			int IndexOf(std::uint32_t a_arrayOffset, std::string_view a_name, bool a_ignoreCase = false) const
			{
				if (!ArrayOk(a_arrayOffset, 8)) return -1;
				const auto a = _pf.ArrayAt(a_arrayOffset);
				for (std::int32_t i = 0; i < a.size; ++i) {
					const auto s = _pf.StringAt(a.dataOffset + i * 8);
					if (s == a_name || (a_ignoreCase && _stricmp(std::string(s).c_str(), std::string(a_name).c_str()) == 0)) return i;
				}
				return -1;
			}
			int EventIndex(std::string_view a_name) const { return _strings ? IndexOf(_strings + Off::kStrEvents, a_name) : -1; }
			int VariableIndex(std::string_view a_name) const { return _strings ? IndexOf(_strings + Off::kStrVariables, a_name) : -1; }
			bool HasParaglider() const
			{
				return _strings && (IndexOf(_strings + Off::kStrVariables, "hasparaglider", true) >= 0 ||
					(IndexOf(_strings + Off::kStrEvents, "StartPara", true) >= 0 && IndexOf(_strings + Off::kStrEvents, "EndPara", true) >= 0));
			}
			int PropIndex(std::string_view a_name) const { return _strings ? IndexOf(_strings + Off::kStrProps, a_name) : -1; }

			std::vector<std::uint32_t> NodesNamed(std::string_view a_cls, std::string_view a_name) const
			{
				std::vector<std::uint32_t> out;
				for (const auto& o : _pf.Objects()) {
					if (_pf.ClassOf(o) == a_cls && _pf.StringAt(o.offset + Off::kNodeName) == a_name) out.push_back(o.offset);
				}
				return out;
			}

			bool ArrayOk(std::uint32_t a_arrayOffset, std::uint32_t a_stride) const
			{
				const auto size = _pf.Data().size();
				if (std::uint64_t(a_arrayOffset) + 16 > size) return false;
				const auto a = _pf.ArrayAt(a_arrayOffset);
				if (a.size < 0 || a.size > 0x100000) return false;
				if (a.size == 0) return true;
				const auto cap = _pf.Read<std::uint32_t>(a_arrayOffset + 12) & 0x3FFFFFFFu;
				return a.hasData && cap >= static_cast<std::uint32_t>(a.size) &&
				       std::uint64_t(a.dataOffset) + std::uint64_t(a.size) * a_stride <= size;
			}

			bool InData(std::uint32_t a_offset, std::uint64_t a_len) const
			{
				return std::uint64_t(a_offset) + a_len <= _pf.Data().size();
			}

			std::uint32_t Grow(std::uint32_t a_arrayOffset, std::uint32_t a_stride, std::uint32_t a_add)
			{
				if (!ArrayOk(a_arrayOffset, a_stride)) {
					error = std::format("unexpected array at 0x{:X}", a_arrayOffset);
					return 0;
				}
				const auto a = _pf.ArrayAt(a_arrayOffset);
				const auto n = static_cast<std::uint32_t>((std::max)(a.size, 0));
				const auto block = _pf.AppendZeros((n + a_add) * a_stride);
				if (n && a.hasData) {
					std::memmove(_pf.Data().data() + block, _pf.Data().data() + a.dataOffset, static_cast<std::size_t>(n) * a_stride);
					for (std::uint32_t k = 0; k + 8 <= n * a_stride; k += 8) {
						if (const auto dst = _pf.PointerAt(a.dataOffset + k)) {
							const bool global = _pf.IsGlobalPointer(a.dataOffset + k);
							_pf.SetPointer(a.dataOffset + k, std::nullopt, false);
							_pf.SetPointer(block + k, dst, global);
						}
					}
				}
				_pf.SetPointer(a_arrayOffset, block, false);
				_pf.WriteValue<std::int32_t>(a_arrayOffset + 8, static_cast<std::int32_t>(n + a_add));
				_pf.WriteValue<std::uint32_t>(a_arrayOffset + 12, (n + a_add) | 0x80000000u);
				return block + n * a_stride;
			}

			bool AppendString(std::uint32_t a_arrayOffset, std::string_view a_text)
			{
				++changes;
				const auto el = Grow(a_arrayOffset, 8, 1);
				if (!el) return false;
				_pf.SetPointer(el, _pf.AppendString(a_text), false);
				return true;
			}

			bool TablesConsistent()
			{
				if (!_data) return true;
				if (!ArrayOk(_strings + Off::kStrEvents, 8) || !ArrayOk(_data + Off::kDataEventInfos, 4) || !ArrayOk(_strings + Off::kStrVariables, 8) ||
					!ArrayOk(_data + Off::kDataVariableInfos, Off::kVarInfoSize) || !ArrayOk(_values + Off::kValuesWord, 4) ||
					!ArrayOk(_strings + Off::kStrProps, 8) || !ArrayOk(_data + Off::kDataPropInfos, Off::kVarInfoSize)) {
					error = "unexpected symbol tables";
					return false;
				}
				const auto ev = _pf.ArrayAt(_strings + Off::kStrEvents).size, evi = _pf.ArrayAt(_data + Off::kDataEventInfos).size;
				const auto vn = _pf.ArrayAt(_strings + Off::kStrVariables).size, vi = _pf.ArrayAt(_data + Off::kDataVariableInfos).size;
				const auto vw = _pf.ArrayAt(_values + Off::kValuesWord).size;
				const auto pn = _pf.ArrayAt(_strings + Off::kStrProps).size, pi = _pf.ArrayAt(_data + Off::kDataPropInfos).size;
				if (ev != evi || vn != vi || vn != vw || pn != pi) {
					error = std::format("symbol tables out of step (events {}/{}, variables {}/{}/{}, properties {}/{})", ev, evi, vn, vi, vw, pn, pi);
					return false;
				}
				return true;
			}

			bool AddEvent(const Symbol& a_s)
			{
				if (EventIndex(a_s.name) >= 0) return true;
				if (!AppendString(_strings + Off::kStrEvents, a_s.name)) return false;
				const auto el = Grow(_data + Off::kDataEventInfos, 4, 1);
				if (!el) return false;
				_pf.WriteValue<std::uint32_t>(el, a_s.flags);
				return true;
			}

			bool AddVariable(const Symbol& a_s, bool a_prop)
			{
				if ((a_prop ? PropIndex(a_s.name) : VariableIndex(a_s.name)) >= 0) return true;
				if (!a_prop && (_pf.ArrayAt(_data + Off::kDataWordMin).size > 0 || _pf.ArrayAt(_data + Off::kDataWordMax).size > 0)) {
					error = "the graph has variable bounds (not supported)";
					return false;
				}
				if (!AppendString(_strings + (a_prop ? Off::kStrProps : Off::kStrVariables), a_s.name)) return false;
				const auto info = Grow(_data + (a_prop ? Off::kDataPropInfos : Off::kDataVariableInfos), Off::kVarInfoSize, 1);
				if (!info) return false;
				_pf.WriteValue<std::uint16_t>(info, a_s.role);
				_pf.WriteValue<std::uint16_t>(info + 2, a_s.roleFlags);
				_pf.WriteValue<std::uint8_t>(info + 4, a_s.type);
				if (!a_prop) {
					const auto word = Grow(_values + Off::kValuesWord, 4, 1);
					if (!word) return false;
					_pf.WriteValue<std::int32_t>(word, a_s.word);
				}
				return true;
			}

			bool AddParaglider()
			{
				using U = std::uint32_t;
				using I = std::int32_t;
				const auto roots = NodesNamed("hkbStateMachine", "RootBehaviorGraph");
				const auto layers = NodesNamed("hkbStateMachine", "VPC_JumpLayer");
				if (roots.size() != 1 || layers.size() != 1) return false;
				const U root = roots.front(), layer = layers.front();
				const auto event = [&](const char* name) { return IndexOf(_strings + Off::kStrEvents, name, true); };
				const I start = event("StartPara"), end = event("EndPara"), groundOut = event("Para_UnequipOut"), airOut = event("Para_Unequip_Air_Out");
				if (start < 0 || end < 0 || groundOut < 0 || airOut < 0 || IndexOf(_strings + Off::kStrVariables, "bParaGliding", true) < 0) return false;

				const auto is = [&](U at, std::string_view cls) {
					const auto* obj = _pf.ObjectAt(at);
					return obj && _pf.ClassOf(*obj) == cls;
				};
				const auto ptr = [&](U at) { return _pf.PointerAt(at).value_or(0); };
				const auto id = [&](U s) { return _pf.Read<I>(s + Off::kStateId); };
				using States = std::map<std::string, U, std::less<>>;
				const auto states = [&](U sm, States& out) {
					if (!is(sm, "hkbStateMachine") || !ArrayOk(sm + Off::kSMStates, 8)) return false;
					const auto list = _pf.ArrayAt(sm + Off::kSMStates);
					if (list.size < 1 || list.size > 1024) return false;
					std::map<I, U> ids;
					for (I i = 0; i < list.size; ++i) {
						const U s = ptr(list.dataOffset + 8 * i);
						if (!is(s, "hkbStateMachineStateInfo") || !InData(s, 0x78) || !ids.emplace(id(s), s).second) return false;
						const auto name = _pf.StringAt(s + Off::kStateName);
						if (!out.emplace(name, s).second) out.find(name)->second = 0;
					}
					return true;
				};
				States base, jump, glide;
				if (!states(root, base) || !states(layer, jump)) return false;
				const U para = base["Paraglide_State"];
				const U machine = para ? ptr(para + Off::kStateGenerator) : 0;
				if (!para || machine == layer || machine == root || !states(machine, glide) ||
					!is(ptr(para + 0x40), "hkbStateMachineEventPropertyArray") || !is(ptr(para + 0x48), "hkbStateMachineEventPropertyArray") ||
					!glide["Paraglide_Out_State"] || !glide["Paraglide_Midair_Unequip"] || !glide["Paraglide_Land_State"] ||
					!base["Default_State"] || !base["JumpFallState"] || !base["JumpFallDirectionalBlend"] ||
					!base["JumpLandState"] || !base["JumpLandDirectionalBlend"] ||
					!jump["VPC_Fall"] || !jump["VPC_Land"] || !jump["VPC_Ground"] ||
					(g_options.plainJumps && (!jump["VPC_FallDir"] || !jump["VPC_LandDir"]))) return false;

				const auto routes = [&](U s) -> Packfile::ArrayView {
					const U arr = ptr(s + Off::kStateTransitions);
					if (!is(arr, "hkbStateMachineTransitionInfoArray") || !ArrayOk(arr + Off::kTransitions, Off::kTransStride)) return {};
					return _pf.ArrayAt(arr + Off::kTransitions);
				};
				const auto route = [&](U s, I ev, I to) -> U {
					const auto a = routes(s);
					U found = 0;
					for (I i = 0; i < a.size; ++i) {
						const U e = a.dataOffset + i * Off::kTransStride;
						if (_pf.Read<I>(e + Off::kTransEvent) != ev) continue;
						if (found || _pf.Read<I>(e + Off::kTransTo) != to) return 0;
						found = e;
					}
					return found;
				};
				const U still = route(base["JumpFallState"], start, id(para));
				const U moving = route(base["JumpFallDirectionalBlend"], start, id(para));
				if (!still || !moving || !route(glide["Paraglide_Out_State"], end, id(glide["Paraglide_Midair_Unequip"]))) return false;
				const auto condition = [&](U e) { return ptr(e + Off::kTransCondition); };
				const auto effect = [&](U e) { return ptr(e + Off::kTransEffect); };
				for (U e : { still, moving }) {
					if (!is(condition(e), "hkbExpressionCondition") || !is(effect(e), "hkbBlendingTransitionEffect") ||
						_pf.Read<std::uint16_t>(e + Off::kTransPriority + 2) != 0) return false;
				}

				if (!g_options.plainJumps && (effect(still) != effect(moving) ||
					_pf.StringAt(condition(still) + 0x10) != _pf.StringAt(condition(moving) + 0x10))) return false;
				const auto exits = routes(para);
				if (exits.size != 4 || _pf.Read<I>(para + 0x38) || ptr(para + 0x10) || !_pf.Read<std::uint8_t>(para + 0x70)) return false;
				const auto list = _pf.ArrayAt(layer + Off::kSMStates);
				const I newId = list.size;
				for (I i = 0; i < list.size; ++i) if (id(ptr(list.dataOffset + 8 * i)) == newId) return false;
				const auto copyRoute = [&](U src, U dst, I to) {
					std::memcpy(_pf.Data().data() + dst, _pf.Data().data() + src, Off::kTransStride);
					_pf.SetPointer(dst + Off::kTransEffect, _pf.PointerAt(src + Off::kTransEffect), true);
					_pf.SetPointer(dst + Off::kTransCondition, _pf.PointerAt(src + Off::kTransCondition), true);
					_pf.WriteValue<I>(dst + Off::kTransTo, to);
				};
				const U out = _pf.AppendZeros(0x20);
				_pf.AddObject(out, "hkbStateMachineTransitionInfoArray", _pf.ClassSignature("hkbStateMachineTransitionInfoArray"));
				const U ways = Grow(out + Off::kTransitions, Off::kTransStride, 4);
				if (!ways) return false;
				std::map<I, U> destinations{
					{ id(base["Default_State"]), jump["VPC_Ground"] },
					{ id(base["JumpFallState"]), jump["VPC_Fall"] },
					{ id(base["JumpLandState"]), jump["VPC_Land"] },
					{ id(base["JumpLandDirectionalBlend"]), g_options.plainJumps ? jump["VPC_LandDir"] : jump["VPC_Land"] }
				};
				for (I i = 0; i < exits.size; ++i) {
					const U e = exits.dataOffset + i * Off::kTransStride;
					const auto it = destinations.find(_pf.Read<I>(e + Off::kTransTo));
					if (it == destinations.end()) return false;
					const bool ground = it->second == jump["VPC_Ground"];
					if (_pf.Read<I>(e + Off::kTransEvent) != (ground ? groundOut : airOut) ||
						!is(effect(e), "hkbBlendingTransitionEffect") || (!ground && !is(condition(e), "hkbExpressionCondition")) ||
						_pf.Read<std::uint16_t>(e + Off::kTransPriority + 2) != (ground ? 256 : 0)) return false;
					copyRoute(e, ways + i * Off::kTransStride, id(it->second));
					destinations.erase(it);
				}
				const U state = _pf.AppendZeros(0x78);
				std::memcpy(_pf.Data().data() + state, _pf.Data().data() + para, 0x78);
				_pf.AddObject(state, "hkbStateMachineStateInfo", _pf.ClassSignature("hkbStateMachineStateInfo"));
				for (U field : { 0x40u, 0x48u, Off::kStateGenerator }) _pf.SetPointer(state + field, _pf.PointerAt(para + field), true);
				_pf.SetPointer(state + Off::kStateTransitions, out, true);
				_pf.SetPointer(state + Off::kStateName, _pf.AppendString("VPC_Glide"), false);
				_pf.WriteValue<I>(state + Off::kStateId, newId);
				const U slot = Grow(layer + Off::kSMStates, 8, 1);
				if (!slot) return false;
				_pf.SetPointer(slot, state, true);

				const auto connect = [&](U from, U source) {
					const U array = ptr(from + Off::kStateTransitions);
					if (!array || routes(from).size < 1) return false;
					const U way = Grow(array + Off::kTransitions, Off::kTransStride, 1);
					if (!way) return false;
					copyRoute(source, way, newId);
					return true;
				};
				return connect(jump["VPC_Fall"], still) && (!g_options.plainJumps || connect(jump["VPC_FallDir"], moving));
			}

			int AddAirJumps()
			{
				if (!TablesConsistent()) return 0;
				std::vector<std::uint32_t> layers = NodesNamed("hkbStateMachine", "VPC_JumpLayer");
				if (layers.empty()) layers = NodesNamed("hkbStateMachine", "Root_JumpBlend");
				if (layers.size() != 1) return 0;
				const auto sm = layers[0];
				const auto wild = _pf.PointerAt(sm + Off::kSMWildcards);
				std::uint32_t ground = 0;
				if (!wild || !StateOf(sm, "?", _pf.Read<std::int32_t>(sm + Off::kSMStartState), ground)) return 0;
				struct Way
				{
					std::int32_t to{ 0 };
					std::optional<std::uint32_t> effect, condition;
					std::string_view event;
				};
				std::vector<Way> ways;
				std::optional<std::uint32_t> restarting;
				constexpr std::pair<std::string_view, std::string_view> kEvents[] = { { "JumpStandingStart", "VPC_AirJump" }, { "JumpDirectionalStart", "VPC_AirJumpDirectional" } };
				const auto restarts = [&](std::uint32_t a_effect) {
					const auto m = _pf.Read<std::uint8_t>(a_effect + Off::kEffectSelfMode);
					return m == 2 || m == 3;
				};
				for (const auto from : { wild, _pf.PointerAt(ground + Off::kStateTransitions) }) {
					if (!from || !ArrayOk(*from + Off::kTransitions, Off::kTransStride)) continue;
					const auto arr = _pf.ArrayAt(*from + Off::kTransitions);
					for (std::int32_t i = 0; i < arr.size; ++i) {
						const auto e = arr.dataOffset + i * Off::kTransStride;
						const auto effect = _pf.PointerAt(e + Off::kTransEffect);
						if (effect && !restarting && restarts(*effect)) restarting = effect;
						for (const auto& [old, own] : kEvents) {
							const int ev = EventIndex(old);
							if (ev < 0 || _pf.Read<std::int32_t>(e + Off::kTransEvent) != ev) continue;
							ways.push_back({ _pf.Read<std::int32_t>(e + Off::kTransTo), effect, _pf.PointerAt(e + Off::kTransCondition), own });
						}
					}
				}
				if (ways.empty() || !restarting) return 0;
				for (const auto& [old, own] : kEvents) {
					if (!AddEvent({ .name = std::string(own) })) return 0;
				}
				auto el = Grow(*wild + Off::kTransitions, Off::kTransStride, static_cast<std::uint32_t>(ways.size()));
				if (!el) return 0;
				for (const auto& w : ways) {
					for (std::uint32_t k = 0; k <= 0x10; k += 0x10) {
						_pf.WriteValue<std::int32_t>(el + k, -1);
						_pf.WriteValue<std::int32_t>(el + k + 4, -1);
					}
					_pf.SetPointer(el + Off::kTransEffect, w.effect && restarts(*w.effect) ? w.effect : restarting, true);
					if (w.condition) _pf.SetPointer(el + Off::kTransCondition, w.condition, true);
					_pf.WriteValue<std::int32_t>(el + Off::kTransEvent, EventIndex(w.event));
					_pf.WriteValue<std::int32_t>(el + Off::kTransTo, w.to);
					_pf.WriteValue<std::int16_t>(el + Off::kTransPriority, 20);

					_pf.WriteValue<std::int16_t>(el + Off::kTransPriority + 2, static_cast<std::int16_t>(2048 | 512 | (w.condition ? 0 : 256)));
					el += Off::kTransStride;
				}
				return static_cast<int>(ways.size());
			}

			std::uint32_t MostUsed(const std::vector<std::uint32_t>& a_nodes) const
			{
				if (a_nodes.size() == 1) return a_nodes[0];
				std::vector<int> uses(a_nodes.size(), 0);
				for (std::uint32_t at = 0; at + 8 <= _pf.Data().size(); at += 8) {
					if (!_pf.IsGlobalPointer(at)) continue;
					const auto to = _pf.PointerAt(at);
					const auto it = to ? std::ranges::find(a_nodes, *to) : a_nodes.end();
					if (it != a_nodes.end()) ++uses[static_cast<std::size_t>(it - a_nodes.begin())];
				}
				return a_nodes[static_cast<std::size_t>(std::ranges::max_element(uses) - uses.begin())];
			}

			bool ResolveAnchor(const Anchor& a_a, std::uint32_t& a_out)
			{
				std::uint32_t at = 0;
				if (a_a.base == 0) {
					const auto found = NodesNamed(a_a.cls, a_a.name);
					if (found.empty()) {
						error = std::format("{} '{}' found 0 times", a_a.cls, a_a.name);
						return false;
					}
					at = MostUsed(found);
				} else {
					const auto sms = NodesNamed("hkbStateMachine", a_a.cls);
					if (sms.empty()) {
						error = std::format("state machine '{}' found 0 times", a_a.cls);
						return false;
					}
					const auto sm = MostUsed(sms);
					if (!StateOf(sm, a_a.name, a_a.stateId, at)) return false;
				}
				for (const auto d : a_a.derefs) {
					const auto p = _pf.PointerAt(at + d);
					if (!p) {
						error = std::format("{} '{}': empty pointer at +0x{:X}", a_a.base == 0 ? a_a.cls : "state", a_a.name, d);
						return false;
					}
					at = *p;
				}
				const auto* obj = _pf.ObjectAt(at);
				if (!obj) {
					error = std::format("'{}' does not lead to an object", a_a.name);
					return false;
				}
				if (!a_a.expectClass.empty() && _pf.ClassOf(*obj) != a_a.expectClass) {
					error = std::format("'{}' leads to a {}, expected {}", a_a.name, _pf.ClassOf(*obj), a_a.expectClass);
					return false;
				}
				a_out = at;
				return true;
			}

			bool StateOf(std::uint32_t a_sm, std::string_view a_name, std::int32_t a_id, std::uint32_t& a_out)
			{
				if (!ArrayOk(a_sm + Off::kSMStates, 8)) {
					error = "unexpected state list";
					return false;
				}
				const auto states = _pf.ArrayAt(a_sm + Off::kSMStates);
				std::vector<std::uint32_t> byName, byId;
				for (std::int32_t i = 0; i < states.size; ++i) {
					const auto s = _pf.PointerAt(states.dataOffset + i * 8);
					if (!s) continue;
					if (_pf.StringAt(*s + Off::kStateName) == a_name) byName.push_back(*s);
					if (_pf.Read<std::int32_t>(*s + Off::kStateId) == a_id) byId.push_back(*s);
				}
				if (byName.size() == 1) {
					a_out = byName[0];
					return true;
				}
				if (byName.empty() && byId.size() == 1 && a_id >= 0) {
					a_out = byId[0];
					return true;
				}
				if (byName.size() > 1) {
					const auto own = std::ranges::find_if(byName, [&](std::uint32_t s) { return a_id >= 0 && _pf.Read<std::int32_t>(s + Off::kStateId) == a_id; });
					a_out = own != byName.end() ? *own : byName[0];
					return true;
				}
				error = std::format("state '{}' found {} times", a_name, byName.size());
				return false;
			}

			bool WriteRemaps(std::uint32_t a_base, const std::vector<Remap>& a_remaps)
			{
				for (const auto& r : a_remaps) {
					const int idx = r.kind == kRemapEvent ? EventIndex(r.name) : r.kind == kRemapVar ? VariableIndex(r.name) : PropIndex(r.name);
					if (idx < 0) {
						error = std::format("name '{}' missing after the table update", r.name);
						return false;
					}
					_pf.WriteValue<std::int32_t>(a_base + r.off, idx);
				}
				return true;
			}

			std::optional<std::uint32_t> ValueOffset(const Value& a_v, const std::vector<std::uint32_t>& a_bases, const std::vector<std::uint32_t>& a_anchors)
			{
				if (a_v.kind == kValObj && a_v.idx < a_bases.size()) return a_bases[a_v.idx];
				if (a_v.kind == kValAnchor && a_v.idx < a_anchors.size()) return a_anchors[a_v.idx];
				return std::nullopt;
			}

			bool FindTransition(std::uint32_t a_array, const Op& a_op, bool a_exact, std::uint32_t& a_elem, std::int32_t& a_index)
			{
				const int ev = EventIndex(a_op.keyEvent);
				if (ev < 0 || !ArrayOk(a_array + Off::kTransitions, Off::kTransStride)) return false;
				const auto arr = _pf.ArrayAt(a_array + Off::kTransitions);
				for (std::int32_t i = 0; i < arr.size; ++i) {
					const auto e = arr.dataOffset + i * Off::kTransStride;
					if (_pf.Read<std::int32_t>(e + Off::kTransEvent) == ev && _pf.Read<std::int32_t>(e + Off::kTransTo) == a_op.keyTo &&
						_pf.Read<std::int32_t>(e + Off::kTransFromNested) == a_op.keyFromNested &&
						_pf.Read<std::int32_t>(e + Off::kTransToNested) == a_op.keyToNested) {
						a_elem = e;
						a_index = i;
						return true;
					}
				}
				if (a_exact) return false;

				int found = 0;
				for (std::int32_t i = 0; i < arr.size; ++i) {
					const auto e = arr.dataOffset + i * Off::kTransStride;
					if (_pf.Read<std::int32_t>(e + Off::kTransEvent) != ev || _pf.Read<std::int32_t>(e + Off::kTransTo) != a_op.keyTo) continue;
					a_elem = e;
					a_index = i;
					++found;
				}
				return found == 1;
			}

			std::uint32_t RootSlotBelow(std::uint32_t a_from, std::uint32_t a_root) const
			{
				std::vector<std::uint32_t> starts;
				for (const auto& o : _pf.Objects()) starts.push_back(o.offset);
				std::ranges::sort(starts);
				std::vector<std::uint32_t> open{ a_from };
				for (std::size_t n = 0; n < open.size() && n < 24; ++n) {
					const auto next = std::ranges::upper_bound(starts, open[n]);
					const auto end = next == starts.end() ? static_cast<std::uint32_t>(_pf.Data().size()) : *next;
					for (std::uint32_t at = open[n]; at + 8 <= end; at += 8) {
						if (!_pf.IsGlobalPointer(at)) continue;
						const auto to = _pf.PointerAt(at);
						if (!to) continue;
						if (*to == a_root) return at;
						const auto* obj = _pf.ObjectAt(*to);
						if (obj && _pf.ClassOf(*obj) != "hkbStateMachine" && std::ranges::find(open, *to) == open.end()) open.push_back(*to);
					}
				}
				return 0;
			}

			bool HoldsLayer(std::uint32_t a_from, const Op& a_op, const std::vector<std::uint32_t>& a_bases, const std::vector<std::uint32_t>& a_anchors)
			{
				const auto layer = ValueOffset(a_op.value, a_bases, a_anchors);
				return layer && RootSlotBelow(a_from, *layer) != 0;
			}

			bool ChooseHolds(const Feature& a_f, const std::vector<std::uint32_t>& a_anchors, const std::vector<bool>& a_found,
				std::vector<bool>& a_ops, std::vector<bool>& a_objects, std::vector<std::string>& a_notes)
			{
				std::string theirs, gone;
				std::size_t kept = 0;
				a_objects.assign(a_f.objects.size(), false);
				for (std::size_t i = 0; i < a_f.ops.size(); ++i) {
					const auto& op = a_f.ops[i];
					const auto& state = a_f.anchors[op.anchor].name;
					auto leave = [&](std::string& a_list) {
						a_ops[i] = false;
						if (!a_list.empty()) a_list += ", ";
						a_list += state;
					};
					if (!a_found[op.anchor]) {
						leave(gone);
						continue;
					}
					if (op.kind == kOpSetPtr && !g_options.holdOverOthers) {
						const auto cur = _pf.PointerAt(a_anchors[op.anchor] + op.field);
						const auto* own = std::ranges::find(kVanillaPowerAttacks, std::string_view(state), &std::pair<std::string_view, std::string_view>::first);
						if (own != std::end(kVanillaPowerAttacks) && (!cur || _pf.StringAt(*cur + Off::kNodeName) != own->second)) {
							leave(theirs);
							continue;
						}
					}
					std::vector<std::uint32_t> open;
					if (op.value.kind == kValObj) open.push_back(op.value.idx);
					bool whole = true;
					for (std::size_t n = 0; n < open.size() && whole; ++n) {
						for (const auto& [src, v] : a_f.objects[open[n]].ptrs) {
							if (v.kind == kValAnchor && !a_found[v.idx]) whole = false;
							if (v.kind == kValObj && std::ranges::find(open, v.idx) == open.end()) open.push_back(v.idx);
						}
					}
					if (!whole) {
						leave(gone);
						continue;
					}
					for (const auto o : open) a_objects[o] = true;
					++kept;
				}
				if (!theirs.empty()) a_notes.push_back("another mod's power attack stays, no hold: " + theirs);
				if (!gone.empty()) a_notes.push_back("not in this file, no hold: " + gone);
				if (kept == 0) {
					error = theirs.empty() ? "none of the power attack states found" : "every power attack here is another mod's";
					return false;
				}
				return true;
			}

			void RemoveTransition(std::uint32_t a_array, std::int32_t a_index)
			{
				const auto arr = _pf.ArrayAt(a_array + Off::kTransitions);
				for (std::int32_t i = a_index; i + 1 < arr.size; ++i) {
					const auto dst = arr.dataOffset + i * Off::kTransStride, src = dst + Off::kTransStride;
					std::memmove(_pf.Data().data() + dst, _pf.Data().data() + src, Off::kTransStride);
					for (std::uint32_t k = 0; k < Off::kTransStride; k += 8) {
						const auto p = _pf.PointerAt(src + k);
						const bool global = _pf.IsGlobalPointer(src + k);
						_pf.SetPointer(dst + k, std::nullopt, false);
						if (p) _pf.SetPointer(dst + k, p, global);
					}
				}
				const auto last = arr.dataOffset + (arr.size - 1) * Off::kTransStride;
				for (std::uint32_t k = 0; k < Off::kTransStride; k += 8) _pf.SetPointer(last + k, std::nullopt, false);
				std::memset(_pf.Data().data() + last, 0, Off::kTransStride);
				_pf.WriteValue<std::int32_t>(a_array + Off::kTransitions + 8, arr.size - 1);
			}

			bool Apply(const Feature& a_f, std::vector<std::string>& a_notes)
			{
				if (!TablesConsistent()) return false;

				std::vector<std::uint32_t> anchors(a_f.anchors.size());
				std::vector<bool> found(a_f.anchors.size(), true), useOp(a_f.ops.size(), true), useObject(a_f.objects.size(), true);
				const bool holds = a_f.name == kHoldFeature;
				for (std::size_t i = 0; i < a_f.anchors.size(); ++i) {
					found[i] = ResolveAnchor(a_f.anchors[i], anchors[i]);
					if (!found[i] && !holds) return false;
				}
				if (holds && !ChooseHolds(a_f, anchors, found, useOp, useObject, a_notes)) return false;
				error.clear();

				if (IsCharacterFile()) {
					for (const auto& a : a_f.anims) {
						if (!ArrayOk(_charStrings + Off::kCharAnimNames, 8)) {
							error = "unexpected animation list";
							return false;
						}
						if (IndexOf(_charStrings + Off::kCharAnimNames, a, true) < 0 && !AppendString(_charStrings + Off::kCharAnimNames, a)) return false;
					}
				} else if (!a_f.anims.empty()) {
					error = "animation names for a behavior file";
					return false;
				}
				if (!_data && (!a_f.events.empty() || !a_f.variables.empty() || !a_f.props.empty() || !a_f.objects.empty())) {
					error = "no behavior graph in the file";
					return false;
				}
				for (const auto& e : a_f.events) {
					if (!AddEvent(e)) return false;
				}
				for (const auto& v : a_f.variables) {
					if (!AddVariable(v, false)) return false;
				}
				for (const auto& p : a_f.props) {
					if (!AddVariable(p, true)) return false;
				}

				std::vector<std::uint32_t> bases;
				bases.reserve(a_f.objects.size());
				for (std::size_t i = 0; i < a_f.objects.size(); ++i) bases.push_back(useObject[i] ? _pf.AppendBlock(a_f.objects[i].region) : 0);
				changes += static_cast<int>(a_f.objects.size());
				for (std::size_t i = 0; i < a_f.objects.size(); ++i) {
					const auto& o = a_f.objects[i];
					const auto base = bases[i];
					if (!useObject[i]) continue;
					for (const auto& [src, dst] : o.locals) _pf.SetPointer(base + src, base + dst, false);
					for (const auto& [src, v] : o.ptrs) {
						const auto to = ValueOffset(v, bases, anchors);
						if (!to) {
							error = "bad pointer in the graft data";
							return false;
						}
						_pf.SetPointer(base + src, to, true);
					}
					if (!WriteRemaps(base, o.remaps)) return false;
					_pf.AddObject(base, o.cls, _pf.ClassSignature(o.cls) ? _pf.ClassSignature(o.cls) : o.sig);
				}

				for (std::size_t n = 0; n < a_f.ops.size(); ++n) {
					if (!useOp[n]) continue;
					const auto& op = a_f.ops[n];
					const auto at = anchors[op.anchor];
					++changes;
					switch (op.kind) {
					case kOpSetPtr:
						{
							if (!InData(at + op.field, 8)) {
								error = "pointer slot outside the file";
								return false;
							}
							if (op.expectMode != 0 && !(holds && g_options.holdOverOthers)) {
								const auto cur = _pf.PointerAt(at + op.field);
								const auto* obj = cur ? _pf.ObjectAt(*cur) : nullptr;
								const bool same = obj && _pf.ClassOf(*obj) == op.expectCls && _pf.StringAt(*cur + Off::kNodeName) == op.expectName;
								if (!same) {
									if (op.expectMode == 2) {
										const auto root = NodesNamed(op.expectCls, op.expectName);
										if (const auto slot = cur && !root.empty() ? RootSlotBelow(*cur, root[0]) : 0) {
											_pf.SetPointer(slot, ValueOffset(op.value, bases, anchors), true);
											a_notes.push_back(std::format("inside another mod's node at '{}'", a_f.anchors[op.anchor].name));
											break;
										}
										if (cur && *cur != 0 && HoldsLayer(*cur, op, bases, anchors)) break;
										error = std::format("'{}' does not hold '{}' (another mod changed it)", a_f.anchors[op.anchor].name, op.expectName);
										return false;
									}
									a_notes.push_back(std::format("kept another mod's generator at '{}'", a_f.anchors[op.anchor].name));
									break;
								}
							}
							_pf.SetPointer(at + op.field, ValueOffset(op.value, bases, anchors), true);
							break;
						}
					case kOpArrayReplace:
						{
							if (!ArrayOk(at + op.field, 8)) {
								error = "unexpected pointer array";
								return false;
							}
							const auto arr = _pf.ArrayAt(at + op.field);
							bool done = false;
							for (std::int32_t i = 0; i < arr.size && !done; ++i) {
								if (_pf.PointerAt(arr.dataOffset + i * 8) == anchors[op.oldAnchor]) {
									_pf.SetPointer(arr.dataOffset + i * 8, ValueOffset(op.value, bases, anchors), true);
									done = true;
								}
							}
							for (std::int32_t i = 0; i < arr.size && !done; ++i) {
								const auto cur = _pf.PointerAt(arr.dataOffset + i * 8);
								if (!cur) continue;
								if (const auto slot = RootSlotBelow(*cur, anchors[op.oldAnchor])) {
									_pf.SetPointer(slot, ValueOffset(op.value, bases, anchors), true);
									a_notes.push_back(std::format("inside another mod's node at '{}'", a_f.anchors[op.anchor].name));
									done = true;
								} else if (HoldsLayer(*cur, op, bases, anchors)) {
									done = true;
								}
							}
							if (!done) {
								error = std::format("'{}' does not hold '{}'", a_f.anchors[op.anchor].name, a_f.anchors[op.oldAnchor].name);
								return false;
							}
							break;
						}
					case kOpArrayAppend:
						{
							const auto el = Grow(at + op.field, 8, 1);
							if (!el) return false;
							_pf.SetPointer(el, ValueOffset(op.value, bases, anchors), true);
							break;
						}
					case kOpSetBytes:
						{
							if (!InData(at + op.field, op.newBytes.size())) {
								error = "value outside the file";
								return false;
							}
							auto* p = _pf.Data().data() + at + op.field;
							if (std::memcmp(p, op.newBytes.data(), op.newBytes.size()) == 0) break;
							if (std::memcmp(p, op.oldBytes.data(), op.oldBytes.size()) != 0) {
								a_notes.push_back(std::format("kept another mod's value in '{}'", a_f.anchors[op.anchor].name));
								break;
							}
							std::memcpy(p, op.newBytes.data(), op.newBytes.size());
							break;
						}
					case kOpTransReplace:
					case kOpTransRemove:
						{
							std::uint32_t elem = 0;
							std::int32_t index = 0;
							if (!FindTransition(at, op, op.kind == kOpTransRemove, elem, index)) {
								if (op.kind == kOpTransReplace) {
									error = std::format("jump transition '{}' not found", op.keyEvent);
									return false;
								}
								a_notes.push_back(std::format("transition '{}' already gone", op.keyEvent));
								break;
							}
							if (op.kind == kOpTransRemove) {
								RemoveTransition(at, index);
								break;
							}
							std::uint32_t toState = 0;
							if (!StateOf(anchors[op.sm], op.toState, -1, toState)) return false;
							for (std::uint32_t k = 0; k < Off::kTransStride; k += 8) _pf.SetPointer(elem + k, std::nullopt, false);
							std::memcpy(_pf.Data().data() + elem, op.element.data(), Off::kTransStride);
							for (const auto& [off, v] : op.ptrs) _pf.SetPointer(elem + off, ValueOffset(v, bases, anchors), true);
							if (!WriteRemaps(elem, op.remaps)) return false;
							_pf.WriteValue<std::int32_t>(elem + Off::kTransTo, _pf.Read<std::int32_t>(toState + Off::kStateId));
							break;
						}
					default:
						error = "unknown operation";
						return false;
					}
				}
				return true;
			}

			std::string Present(const Feature& a_f) const
			{
				for (const auto& s : a_f.skips) {
					switch (s.kind) {
					case kSkipEvent:
						if (EventIndex(s.name) >= 0) return "event " + s.name;
						break;
					case kSkipVar:
						if (VariableIndex(s.name) >= 0) return "variable " + s.name;
						break;
					case kSkipProp:
						if (PropIndex(s.name) >= 0) return "property " + s.name;
						break;
					case kSkipNode:
						if (!NodesNamed(s.cls, s.name).empty()) return s.name;
						break;
					}
				}
				return {};
			}

		private:
			Packfile& _pf;
			std::uint32_t _data{ 0 }, _strings{ 0 }, _values{ 0 }, _charStrings{ 0 };
		};
	}

	namespace
	{
		int EditJumpExpressions(Packfile& a_pf, bool a_guardVars, bool a_plain)
		{
			constexpr std::string_view kGuard = "IsBlocking||IsBashing||";
			constexpr std::string_view kPrefix = "fJumpUpperBodyBlend =";
			constexpr std::string_view kOld = "IsAttackReady||";

			constexpr std::string_view kNew = "(IsAttackReady*(1 - (iRightHandType == 7)))||";
			constexpr std::string_view kOldEdit = "IsAttackReady*(1 - (iRightHandType == 7))||";
			constexpr std::uint32_t kArray = 0x10;
			constexpr std::uint32_t kStride = 0x18;
			std::vector<std::uint32_t> arrays;
			for (const auto& o : a_pf.Objects()) {
				if (a_pf.ClassOf(o) == "hkbExpressionDataArray") arrays.push_back(o.offset);
			}
			int edited = 0;
			for (const auto off : arrays) {
				const auto arr = a_pf.ArrayAt(off + kArray);
				if (!arr.hasData || arr.size <= 0 || arr.size > 256) continue;
				for (std::int32_t i = 0; i < arr.size; ++i) {
					const std::uint32_t el = arr.dataOffset + static_cast<std::uint32_t>(i) * kStride;
					std::string text{ a_pf.StringAt(el) };
					if (a_plain && text.starts_with("fJumpTwist =")) {
						constexpr std::string_view kNoTurn = "fJumpTwist = 55*fJumpUpperBodyBlend*(iRightHandType == 7)";
						if (text != kNoTurn) {
							a_pf.SetPointer(el, a_pf.AppendString(kNoTurn), false);
							++edited;
						}
						continue;
					}
					if (!text.starts_with(kPrefix)) continue;
					const std::string before = text;
					if (text.find(kNew) == std::string::npos) {
						if (const auto pe = text.find(kOldEdit); pe != std::string::npos) {
							text.replace(pe, kOldEdit.size(), kNew);
						} else if (const auto pos = text.find(kOld); pos != std::string::npos) {
							text.replace(pos, kOld.size(), kNew);
						}
					}
					if (a_guardVars && text.find("IsBashing") == std::string::npos) {
						if (const auto pos = text.find(kNew); pos != std::string::npos) text.insert(pos, kGuard);
					}
					if (const auto pos = a_plain ? text.find(kNew) : std::string::npos; pos != std::string::npos) text.erase(pos, kNew.size());
					if (text == before) continue;
					a_pf.SetPointer(el, a_pf.AppendString(text), false);
					++edited;
				}
			}
			return edited;
		}
	}

	static std::string g_plainProblem;

	const std::string& PlainJumpsProblem()
	{
		return g_plainProblem;
	}

	static bool UsePlainJumps(const std::string& a_path, std::string& a_why)
	{
		std::ifstream f(a_path, std::ios::binary);
		if (!f) {
			a_why = "graft data not found (" + a_path + ")";
			return false;
		}
		const std::vector<std::uint8_t> bytes{ std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
		auto all = std::exchange(g_data, {});
		if (!Parse(bytes, a_why)) {
			g_data = std::move(all);
			return false;
		}
		const auto plain = std::exchange(g_data, std::move(all));
		g_targetPaths.clear();
		for (auto& t : g_data) {
			g_targetPaths.push_back(t.path);
			if (!g_options.plainJumps && t.path.find("_1stperson") == std::string::npos) continue;
			for (const auto& p : plain) {
				if (p.path != t.path) continue;
				for (const auto& own : p.features) {
					for (auto& have : t.features) {
						if (have.name == own.name) have = own;
					}
				}
			}
		}
		return true;
	}

	bool LoadGraftData(std::string& a_why, const char* a_dir, const char* a_plain)
	{
		const std::string path = a_dir ? std::string(a_dir) : std::string("Data/SKSE/Plugins/VanillaPlusControls.vpcg");
		std::ifstream f(path, std::ios::binary);
		if (!f) {
			a_why = "graft data not found (" + path + ")";
			return false;
		}
		const std::vector<std::uint8_t> bytes{ std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
		if (!Parse(bytes, a_why)) return false;
		if ((g_options.plainJumps || g_options.plainFirstPerson) && !UsePlainJumps(a_plain ? a_plain : "Data/SKSE/Plugins/VanillaPlusControls_PlainJumps.vpcg", a_why)) {
			g_options.plainJumps = g_options.plainFirstPerson = false;
			g_targetPaths.clear();
			for (const auto& t : g_data) g_targetPaths.push_back(t.path);
			g_plainProblem = std::exchange(a_why, {});
		}
		if (g_options.beastMoves) {
			for (const auto& b : BeastFiles()) g_targetPaths.push_back(b.path);
		}
		return true;
	}

	void SetGraftOptions(const GraftOptions& a_options)
	{
		g_options = a_options;
	}

	const std::vector<std::string>& GraftTargets()
	{
		return g_targetPaths;
	}

	GraftResult ApplyGrafts(const std::string& a_path, std::span<const std::uint8_t> a_original)
	{
		const auto target = std::find_if(g_data.begin(), g_data.end(), [&](const Target& t) { return _stricmp(t.path.c_str(), a_path.c_str()) == 0; });
		if (target == g_data.end() && FindBeastFile(a_path)) return ApplyBeastMoves(a_path, a_original);
		if (target == g_data.end()) return { std::nullopt, "no edits for this file" };
		Packfile pf;
		std::string err;
		if (!pf.Parse(a_original, err)) return { std::nullopt, "not readable: " + err };
		Graft probe(pf);
		if (!probe.FindTables()) return { std::nullopt, "no behavior graph or character data in the file" };
		const bool thirdMaster = _stricmp(a_path.c_str(), "meshes\\actors\\character\\behaviors\\0_master.hkx") == 0;

		const bool paraglider = thirdMaster && probe.HasParaglider();
		if (!pf.ObjectsAligned()) return { std::nullopt, "objects not 16-byte aligned (unusual file), left alone" };

		std::map<std::string, bool> applied;
		std::vector<std::string> parts;
		bool changed = false;
		for (const auto& f : target->features) {
			const bool needGlide = paraglider && f.name == "jump layer";
			if (!f.requiresApplied.empty() && !applied[f.requiresApplied]) {
				applied[f.name] = false;
				continue;
			}
			if (!f.requiresSkipped.empty() && applied[f.requiresSkipped]) {
				applied[f.name] = false;
				continue;
			}
			Graft g(pf);
			g.FindTables();
			if (const auto have = g.Present(f); !have.empty()) {
				applied[f.name] = false;
				parts.push_back(std::format("{}: already there ({})", f.name, have));
				continue;
			}
			Packfile snapshot = pf;
			std::vector<std::string> notes;
			if (g.Apply(f, notes) && (!needGlide || g.AddParaglider())) {
				if (needGlide) parts.emplace_back("Paraglider: connected jump attacks to glide");
				applied[f.name] = true;
				if (g.changes == 0) {
					parts.push_back(std::format("{}: already there", f.name));
					continue;
				}
				changed = true;
				parts.push_back(notes.empty() ? std::format("{}: added", f.name) : std::format("{}: added ({})", f.name, Join(notes)));
			} else {
				pf = std::move(snapshot);
				applied[f.name] = false;
				if (needGlide) parts.emplace_back("Paraglider: kept third-person jump states (unrecognized graph)");
				if (!g.error.empty()) parts.push_back(std::format("{}: NOT added, {}", f.name, g.error));
			}
		}
		const bool jumpEdits = !paraglider || applied["jump layer"];
		if (thirdMaster && jumpEdits) {
			Graft vars(pf);
			const bool guardVars = vars.FindTables() && vars.VariableIndex("IsBlocking") >= 0 && vars.VariableIndex("IsBashing") >= 0;
			if (const int n = EditJumpExpressions(pf, guardVars, g_options.plainJumps); n > 0) {
				changed = true;
				parts.push_back(std::format("bow jump twist, guard and bash in the air ({}): {} jump blend expression(s) edited", guardVars ? "both" : "no guard variables", n));
			} else {
				parts.push_back("bow jump twist: already edited or no jump blend expression");
			}
		}
		if (jumpEdits && g_options.airJumps && a_path.ends_with("0_master.hkx") && probe.EventIndex("VPC_AirJump") < 0 && probe.EventIndex("VPC_AirJumpDirectional") < 0) {
			Packfile snapshot = pf;
			Graft g(pf);
			const int n = g.FindTables() ? g.AddAirJumps() : 0;
			if (n > 0) {
				changed = true;
				parts.push_back(std::format("extra jumps: {} ways back to the take-off", n));
			} else {
				pf = std::move(snapshot);
				parts.push_back(g.error.empty() ? "extra jumps: no jump layer, the game's own jump events are used" : "extra jumps: NOT added, " + g.error);
			}
		}
		const auto summary = Join(parts);
		if (!changed) return { std::nullopt, summary };
		auto out = pf.Write();
		if (out.size() == a_original.size() && std::equal(out.begin(), out.end(), a_original.begin())) {
			return { std::nullopt, summary + " (nothing to change)" };
		}
		Packfile check;
		if (!check.Parse(out, err)) return { std::nullopt, "the edited file does not read back (" + err + "), left alone" };
		return { std::move(out), summary };
	}
}
