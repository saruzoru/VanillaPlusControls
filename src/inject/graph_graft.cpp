// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "graph_graft.h"

#include "hkx_packfile.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <format>
#include <mutex>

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
			constexpr std::uint32_t kStateName = 0x60;
			constexpr std::uint32_t kStateId = 0x68;
			constexpr std::uint32_t kTransitions = 0x10;
			constexpr std::uint32_t kTransStride = 0x48;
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

			bool ResolveAnchor(const Anchor& a_a, std::uint32_t& a_out)
			{
				std::uint32_t at = 0;
				if (a_a.base == 0) {
					const auto found = NodesNamed(a_a.cls, a_a.name);
					if (found.size() != 1) {
						error = std::format("{} '{}' found {} times", a_a.cls, a_a.name, found.size());
						return false;
					}
					at = found[0];
				} else {
					const auto sms = NodesNamed("hkbStateMachine", a_a.cls);
					if (sms.size() != 1) {
						error = std::format("state machine '{}' found {} times", a_a.cls, sms.size());
						return false;
					}
					if (!StateOf(sms[0], a_a.name, a_a.stateId, at)) return false;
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

			bool FindTransition(std::uint32_t a_array, const Op& a_op, std::uint32_t& a_elem, std::int32_t& a_index)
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
				return false;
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
				for (std::size_t i = 0; i < a_f.anchors.size(); ++i) {
					if (!ResolveAnchor(a_f.anchors[i], anchors[i])) return false;
				}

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
				for (const auto& o : a_f.objects) bases.push_back(_pf.AppendBlock(o.region));
				changes += static_cast<int>(a_f.objects.size());
				for (std::size_t i = 0; i < a_f.objects.size(); ++i) {
					const auto& o = a_f.objects[i];
					const auto base = bases[i];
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

				for (const auto& op : a_f.ops) {
					const auto at = anchors[op.anchor];
					++changes;
					switch (op.kind) {
					case kOpSetPtr:
						{
							if (!InData(at + op.field, 8)) {
								error = "pointer slot outside the file";
								return false;
							}
							if (op.expectMode != 0) {
								const auto cur = _pf.PointerAt(at + op.field);
								const auto* obj = cur ? _pf.ObjectAt(*cur) : nullptr;
								const bool same = obj && _pf.ClassOf(*obj) == op.expectCls && _pf.StringAt(*cur + Off::kNodeName) == op.expectName;
								if (!same) {
									if (op.expectMode == 2) {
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
							if (!FindTransition(at, op, elem, index)) {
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
		int EditJumpExpressions(Packfile& a_pf, bool a_guardVars)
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
					if (text == before) continue;
					a_pf.SetPointer(el, a_pf.AppendString(text), false);
					++edited;
				}
			}
			return edited;
		}
	}

	bool LoadGraftData(std::string& a_why, const char* a_dir)
	{
		const std::string path = a_dir ? std::string(a_dir) : std::string("Data/SKSE/Plugins/VanillaPlusControls.vpcg");
		std::ifstream f(path, std::ios::binary);
		if (!f) {
			a_why = "graft data not found (" + path + ")";
			return false;
		}
		const std::vector<std::uint8_t> bytes{ std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
		return Parse(bytes, a_why);
	}

	const std::vector<std::string>& GraftTargets()
	{
		return g_targetPaths;
	}

	GraftResult ApplyGrafts(const std::string& a_path, std::span<const std::uint8_t> a_original)
	{
		const auto target = std::find_if(g_data.begin(), g_data.end(), [&](const Target& t) { return _stricmp(t.path.c_str(), a_path.c_str()) == 0; });
		if (target == g_data.end()) return { std::nullopt, "no edits for this file" };
		Packfile pf;
		std::string err;
		if (!pf.Parse(a_original, err)) return { std::nullopt, "not readable: " + err };
		{
			Graft probe(pf);
			if (!probe.FindTables()) return { std::nullopt, "no behavior graph or character data in the file" };
		}
		if (!pf.ObjectsAligned()) return { std::nullopt, "objects not 16-byte aligned (unusual file), left alone" };

		std::map<std::string, bool> applied;
		std::vector<std::string> parts;
		bool changed = false;
		for (const auto& f : target->features) {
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
			if (g.Apply(f, notes)) {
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
				parts.push_back(std::format("{}: NOT added, {}", f.name, g.error));
			}
		}
		if (_stricmp(a_path.c_str(), "meshes\\actors\\character\\behaviors\\0_master.hkx") == 0) {
			Graft vars(pf);
			const bool guardVars = vars.FindTables() && vars.VariableIndex("IsBlocking") >= 0 && vars.VariableIndex("IsBashing") >= 0;
			if (const int n = EditJumpExpressions(pf, guardVars); n > 0) {
				changed = true;
				parts.push_back(std::format("bow jump twist, guard and bash in the air ({}): {} jump blend expression(s) edited", guardVars ? "both" : "no guard variables", n));
			} else {
				parts.push_back("bow jump twist: already edited or no jump blend expression");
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
