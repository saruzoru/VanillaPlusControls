// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "beast_graft.h"

#include "hkx_packfile.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <initializer_list>

namespace VPC::Inject
{
	namespace
	{
		namespace Off
		{
			constexpr std::uint32_t kName = 0x38;
			constexpr std::uint32_t kGraphData = 0x88;
			constexpr std::uint32_t kDataEventInfos = 0x40, kDataStrings = 0x78, kStrEvents = 0x10;
			constexpr std::uint32_t kCharAnimNames = 0x30;
			constexpr std::uint32_t kSMStates = 0x90, kSMWildcards = 0xA0;
			constexpr std::uint32_t kListEvents = 0x10, kListSize = 0x10;
			constexpr std::uint32_t kStateEnter = 0x40, kStateExit = 0x48, kStateTransitions = 0x50, kStateGenerator = 0x58, kStateName = 0x60, kStateId = 0x68;
			constexpr std::uint32_t kModGenerator = 0x50;
			constexpr std::uint32_t kCyclicBlender = 0x50;
			constexpr std::uint32_t kChildren = 0x60;
			constexpr std::uint32_t kChildGenerator = 0x30;
			constexpr std::uint32_t kClipAnim = 0x48, kClipTriggers = 0x50, kClipCrop = 0x58, kClipSpeed = 0x64;
			constexpr std::uint32_t kTriggers = 0x10, kTriggerSize = 0x20, kTriggerEvent = 0x8, kTriggerPayload = 0x10, kTriggerFromEnd = 0x18;
			constexpr std::uint32_t kWays = 0x10, kWaySize = 0x48;
			constexpr std::uint32_t kExpression = 0x10;
			constexpr std::uint32_t kWayEffect = 0x20, kWayCondition = 0x28, kWayEvent = 0x30, kWayTo = 0x34, kWayToNested = 0x3C, kWayPriority = 0x40, kWayFlags = 0x42;
		}

		struct Shape
		{
			std::string_view cls;
			std::uint32_t size;
			std::uint32_t string1{ 0 }, string2{ 0 };
			std::uint32_t array{ 0 }, stride{ 0 };
			bool arrayStrings{ false };
			bool own{ false };
		};
		constexpr Shape kShapes[] = {
			{ "hkbStateMachineStateInfo", 0x78, 0x60, 0, 0x30, 8 },
			{ "hkbModifierGenerator", 0x58, 0x38 },
			{ "BSCyclicBlendTransitionGenerator", 0xB0, 0x38 },
			{ "hkbBlenderGenerator", 0xA0, 0x38, 0, 0x60, 8 },
			{ "hkbClipGenerator", 0x110, 0x38, 0x48 },
			{ "hkbBlenderGeneratorChild", 0x50, 0, 0, 0, 0, false, true },
			{ "hkbVariableBindingSet", 0x28, 0, 0, 0x10, 0x28, true, true },
			{ "hkbBoneWeightArray", 0x40, 0, 0, 0x30, 4, false, true },
			{ "hkbClipTriggerArray", 0x20, 0, 0, 0x10, 0x20, false, true },
			{ "hkbStateMachineEventPropertyArray", 0x20, 0, 0, 0x10, 0x10, false, true },
			{ "hkbStateMachineTransitionInfoArray", 0x20, 0, 0, 0x10, 0x48, false, true },
			{ "hkbExpressionCondition", 0x20, 0x10 },
		};
		const Shape* ShapeOf(std::string_view a_cls)
		{
			const auto it = std::ranges::find(kShapes, a_cls, &Shape::cls);
			return it == std::end(kShapes) ? nullptr : it;
		}

		struct Trigger
		{
			float time;
			std::string_view event;
			bool fromEnd{ false };
		};
		using Triggers = std::initializer_list<Trigger>;

		class Editor
		{
		public:
			explicit Editor(Packfile& a_pf) :
				_pf(a_pf)
			{
				for (const auto& o : _pf.Objects()) {
					const auto cls = _pf.ClassOf(o);
					if (cls == "hkbBehaviorGraph" && !_data) _data = _pf.PointerAt(o.offset + Off::kGraphData).value_or(0);
					if (cls == "hkbCharacterStringData" && !_character) _character = o.offset;
				}
				if (_data) _strings = _pf.PointerAt(_data + Off::kDataStrings).value_or(0);
			}

			std::string error;

			std::uint32_t Miss(std::string a_why)
			{
				if (error.empty()) error = std::move(a_why);
				return 0;
			}
			bool Ok() const { return error.empty(); }
			bool Character() const { return _character != 0; }

			bool ArrayOk(std::uint32_t a_at, std::uint32_t a_stride) const
			{
				const auto size = _pf.Data().size();
				if (std::uint64_t(a_at) + 16 > size) return false;
				const auto a = _pf.ArrayAt(a_at);
				if (a.size < 0 || a.size > 0x100000) return false;
				return a.size == 0 || (a.hasData && std::uint64_t(a.dataOffset) + std::uint64_t(a.size) * a_stride <= size);
			}

			int Index(std::uint32_t a_names, std::string_view a_name) const
			{
				if (!ArrayOk(a_names, 8)) return -1;
				const auto a = _pf.ArrayAt(a_names);
				for (std::int32_t i = 0; i < a.size; ++i) {
					const auto s = _pf.StringAt(a.dataOffset + i * 8);
					if (s.size() == a_name.size() && _strnicmp(s.data(), a_name.data(), s.size()) == 0) return i;
				}
				return -1;
			}
			int Event(std::string_view a_name)
			{
				const int i = _strings ? Index(_strings + Off::kStrEvents, a_name) : -1;
				if (i < 0) Miss(std::format("no event '{}'", a_name));
				return i;
			}

			std::uint32_t Object(std::uint32_t a_from, std::uint32_t a_field, std::string_view a_cls)
			{
				if (!a_from) return 0;
				const auto to = _pf.PointerAt(a_from + a_field);
				const auto* obj = to ? _pf.ObjectAt(*to) : nullptr;
				if (!obj || _pf.ClassOf(*obj) != a_cls) return Miss(std::format("'{}' has no {}", _pf.StringAt(a_from + Off::kName), a_cls));
				return *to;
			}
			std::uint32_t To(std::uint32_t a_at) const { return _pf.PointerAt(a_at).value_or(0); }
			std::uint32_t State(std::uint32_t a_sm, std::int32_t a_id, std::string_view a_name)
			{
				if (!a_sm || !ArrayOk(a_sm + Off::kSMStates, 8)) return 0;
				const auto a = _pf.ArrayAt(a_sm + Off::kSMStates);
				for (std::int32_t i = 0; i < a.size; ++i) {
					const auto s = _pf.PointerAt(a.dataOffset + i * 8);
					if (s && _pf.Read<std::int32_t>(*s + Off::kStateId) == a_id && _pf.StringAt(*s + Off::kStateName) == a_name) return *s;
				}
				return 0;
			}
			std::uint32_t NeedState(std::uint32_t a_sm, std::int32_t a_id, std::string_view a_name)
			{
				const auto s = State(a_sm, a_id, a_name);
				return s ? s : Miss(std::format("no state '{}' ({})", a_name, a_id));
			}

			std::uint32_t Machine(std::string_view a_name, std::int32_t a_id, std::string_view a_state)
			{
				for (const auto& o : _pf.Objects()) {
					if (_pf.ClassOf(o) == "hkbStateMachine" && _pf.StringAt(o.offset + Off::kName) == a_name && State(o.offset, a_id, a_state)) return o.offset;
				}
				return Miss(std::format("no state machine '{}' with '{}'", a_name, a_state));
			}
			std::uint32_t Child(std::uint32_t a_blender, std::int32_t a_index)
			{
				if (!a_blender) return 0;
				if (!ArrayOk(a_blender + Off::kChildren, 8)) return Miss("unexpected children");
				const auto a = _pf.ArrayAt(a_blender + Off::kChildren);
				const auto c = a_index < a.size ? _pf.PointerAt(a.dataOffset + a_index * 8) : std::nullopt;
				const auto* obj = c ? _pf.ObjectAt(*c) : nullptr;
				if (!obj || _pf.ClassOf(*obj) != "hkbBlenderGeneratorChild") return Miss(std::format("'{}' has no child {}", _pf.StringAt(a_blender + Off::kName), a_index));
				return *c;
			}
			std::int32_t Children(std::uint32_t a_blender) const { return ArrayOk(a_blender + Off::kChildren, 8) ? _pf.ArrayAt(a_blender + Off::kChildren).size : 0; }
			std::uint32_t Way(std::uint32_t a_ways, std::string_view a_event, std::int32_t a_to)
			{
				const int ev = Event(a_event);
				if (!a_ways || ev < 0) return 0;
				if (!ArrayOk(a_ways + Off::kWays, Off::kWaySize)) return Miss("unexpected transitions");
				const auto a = _pf.ArrayAt(a_ways + Off::kWays);
				for (std::int32_t i = 0; i < a.size; ++i) {
					const auto e = a.dataOffset + i * Off::kWaySize;
					if (_pf.Read<std::int32_t>(e + Off::kWayEvent) == ev && _pf.Read<std::int32_t>(e + Off::kWayTo) == a_to) return e;
				}
				return Miss(std::format("no way on '{}'", a_event));
			}

			std::uint32_t ClipIn(std::uint32_t a_sm, std::string_view a_file)
			{
				if (!a_sm) return 0;
				if (!ArrayOk(a_sm + Off::kSMStates, 8)) return Miss("unexpected states");
				const auto a = _pf.ArrayAt(a_sm + Off::kSMStates);
				for (std::int32_t i = 0; i < a.size; ++i) {
					const auto s = _pf.PointerAt(a.dataOffset + i * 8);
					const auto clip = s ? _pf.PointerAt(*s + Off::kStateGenerator) : std::nullopt;
					const auto* obj = clip ? _pf.ObjectAt(*clip) : nullptr;
					if (obj && _pf.ClassOf(*obj) == "hkbClipGenerator" && Plays(*clip, a_file)) return *clip;
				}
				return Miss(std::format("'{}' does not play {}", _pf.StringAt(a_sm + Off::kName), a_file));
			}
			bool Plays(std::uint32_t a_clip, std::string_view a_file) const
			{
				const auto s = _pf.StringAt(a_clip + Off::kClipAnim);
				return a_clip && s.size() == a_file.size() && _strnicmp(s.data(), a_file.data(), s.size()) == 0;
			}

			std::uint32_t Copy(std::uint32_t a_from)
			{
				if (!a_from) return 0;
				const auto* obj = _pf.ObjectAt(a_from);
				if (!obj) return Miss("nothing to copy");
				const std::string cls(_pf.ClassOf(*obj));
				const auto* shape = ShapeOf(cls);
				if (!shape || a_from + std::uint64_t(shape->size) > _pf.Data().size()) return Miss("no copy of a " + cls);
				const auto to = CopyBytes(a_from, shape->size);
				_pf.AddObject(to, cls, _pf.ClassSignature(cls));
				for (std::uint32_t k = 0; k + 8 <= shape->size; k += 8) {
					if (!_pf.PointerAt(a_from + k)) continue;
					if (_pf.IsGlobalPointer(a_from + k)) {
						Share(a_from + k, to + k);
					} else if (k && (k == shape->string1 || k == shape->string2)) {
						CopyString(a_from + k, to + k);
					} else if (k && k == shape->array) {
						const auto a = _pf.ArrayAt(a_from + k);
						const auto len = static_cast<std::uint32_t>((std::max)(a.size, 0)) * shape->stride;
						if (!ArrayOk(a_from + k, shape->stride)) return Miss("unexpected array in a " + cls);
						if (!len) {
							_pf.SetPointer(to + k, std::nullopt, false);
							continue;
						}
						const auto block = CopyBytes(a.dataOffset, len);
						for (std::uint32_t i = 0; i + 8 <= len; i += 8) {
							if (!_pf.PointerAt(a.dataOffset + i)) continue;
							if (_pf.IsGlobalPointer(a.dataOffset + i)) Share(a.dataOffset + i, block + i);
							else if (shape->arrayStrings && i % shape->stride == 0) CopyString(a.dataOffset + i, block + i);
							else return Miss("unexpected data in a " + cls);
						}
						_pf.SetPointer(to + k, block, false);
						_pf.WriteValue<std::uint32_t>(to + k + 12, static_cast<std::uint32_t>(a.size) | 0x80000000u);
					} else {
						return Miss("unexpected data in a " + cls);
					}
				}
				return to;
			}

			std::uint32_t CopyAt(std::uint32_t a_owner, std::uint32_t a_field, std::string_view a_cls)
			{
				const auto to = Copy(Object(a_owner, a_field, a_cls));
				if (to) _pf.SetPointer(a_owner + a_field, to, true);
				return to;
			}
			void Point(std::uint32_t a_owner, std::uint32_t a_field, std::uint32_t a_to)
			{
				if (a_owner && a_to) _pf.SetPointer(a_owner + a_field, a_to, true);
			}

			std::uint32_t Grow(std::uint32_t a_at, std::uint32_t a_stride, std::uint32_t a_add)
			{
				if (!ArrayOk(a_at, a_stride)) return Miss("unexpected array");
				const auto a = _pf.ArrayAt(a_at);
				const auto n = static_cast<std::uint32_t>(a.size);
				const auto block = _pf.AppendZeros((n + a_add) * a_stride);
				if (n) {
					std::memmove(_pf.Data().data() + block, _pf.Data().data() + a.dataOffset, std::size_t(n) * a_stride);
					for (std::uint32_t k = 0; k + 8 <= n * a_stride; k += 8) {
						if (const auto dst = _pf.PointerAt(a.dataOffset + k)) {
							const bool global = _pf.IsGlobalPointer(a.dataOffset + k);
							_pf.SetPointer(a.dataOffset + k, std::nullopt, false);
							_pf.SetPointer(block + k, dst, global);
						}
					}
				}
				_pf.SetPointer(a_at, block, false);
				_pf.WriteValue<std::int32_t>(a_at + 8, static_cast<std::int32_t>(n + a_add));
				_pf.WriteValue<std::uint32_t>(a_at + 12, (n + a_add) | 0x80000000u);
				return block + n * a_stride;
			}
			bool AddName(std::uint32_t a_names, std::string_view a_name)
			{
				const auto el = Grow(a_names, 8, 1);
				if (el) _pf.SetPointer(el, _pf.AppendString(a_name), false);
				return el != 0;
			}

			bool AddEvents(std::initializer_list<std::string_view> a_names)
			{
				if (!_strings || !ArrayOk(_strings + Off::kStrEvents, 8) || !ArrayOk(_data + Off::kDataEventInfos, 4) ||
					_pf.ArrayAt(_strings + Off::kStrEvents).size != _pf.ArrayAt(_data + Off::kDataEventInfos).size) {
					Miss("unexpected event tables");
					return false;
				}
				for (const auto name : a_names) {
					if (Index(_strings + Off::kStrEvents, name) >= 0) {
						Miss(std::format("'{}' is there already", name));
						return false;
					}
					if (!AddName(_strings + Off::kStrEvents, name) || !Grow(_data + Off::kDataEventInfos, 4, 1)) return false;
				}
				return true;
			}
			int AddClipNames(std::initializer_list<std::string_view> a_names)
			{
				const auto names = _character + Off::kCharAnimNames;
				if (!ArrayOk(names, 8) || _pf.ArrayAt(names).size == 0) {
					Miss("unexpected animation list");
					return 0;
				}
				int added = 0;
				for (const auto name : a_names) {
					if (Index(names, name) >= 0) continue;
					if (!AddName(names, name)) return 0;
					++added;
				}
				return added;
			}
			std::uint32_t AddState(std::uint32_t a_sm, std::uint32_t a_like, std::int32_t a_id, std::string_view a_name)
			{
				if (!a_sm || !a_like) return 0;
				const auto a = _pf.ArrayAt(a_sm + Off::kSMStates);
				for (std::int32_t i = 0; i < a.size; ++i) {
					const auto s = _pf.PointerAt(a.dataOffset + i * 8);
					if (s && _pf.Read<std::int32_t>(*s + Off::kStateId) == a_id) return Miss(std::format("the state number {} is taken", a_id));
				}
				const auto s = Copy(a_like);
				const auto el = s ? Grow(a_sm + Off::kSMStates, 8, 1) : 0;
				if (!el) return 0;
				_pf.SetPointer(el, s, true);
				_pf.WriteValue<std::int32_t>(s + Off::kStateId, a_id);
				_pf.SetPointer(s + Off::kStateName, _pf.AppendString(a_name), false);
				return s;
			}
			struct NewWay
			{
				std::string_view event;
				std::int32_t to;
				std::int32_t nested;
				std::int16_t priority, flags;
				std::uint32_t like;
				std::uint32_t effect;
				std::uint32_t condition{ 0 };
			};

			std::uint32_t Condition(std::uint32_t a_way, std::string_view a_text)
			{
				const auto own = a_way ? _pf.PointerAt(a_way + Off::kWayCondition) : std::nullopt;
				const auto* obj = own ? _pf.ObjectAt(*own) : nullptr;
				if (!obj || _pf.ClassOf(*obj) != "hkbExpressionCondition") return 0;
				if (_pf.StringAt(*own + Off::kExpression) == a_text) return *own;
				const auto to = Copy(*own);
				if (to) _pf.SetPointer(to + Off::kExpression, _pf.AppendString(a_text), false);
				return to;
			}

			std::uint32_t WaysOut(std::uint32_t a_state, std::uint32_t a_like)
			{
				if (!a_state || !a_like) return 0;
				if (_pf.PointerAt(a_state + Off::kStateTransitions)) return Object(a_state, Off::kStateTransitions, "hkbStateMachineTransitionInfoArray");
				const auto list = Copy(a_like);
				if (list) _pf.WriteValue<std::int32_t>(list + Off::kWays + 8, 0);
				Point(a_state, Off::kStateTransitions, list);
				return list;
			}
			void AddWays(std::uint32_t a_ways, const std::vector<NewWay>& a_new)
			{
				if (!a_ways || !Ok()) return;
				struct Row
				{
					std::vector<std::uint8_t> bytes;
					std::optional<std::uint32_t> effect, condition;
				};
				std::vector<Row> rows;
				for (const auto& w : a_new) {
					rows.push_back({ { _pf.Data().begin() + w.like, _pf.Data().begin() + w.like + Off::kWaySize }, _pf.PointerAt((w.effect ? w.effect : w.like) + Off::kWayEffect),
						w.condition ? std::optional(w.condition) : std::nullopt });
				}
				auto el = Grow(a_ways + Off::kWays, Off::kWaySize, static_cast<std::uint32_t>(a_new.size()));
				if (!el) return;
				for (std::size_t i = 0; i < a_new.size(); ++i, el += Off::kWaySize) {
					const auto& w = a_new[i];
					std::memcpy(_pf.Data().data() + el, rows[i].bytes.data(), Off::kWaySize);
					for (std::uint32_t k = 0; k <= 0x10; k += 0x10) {
						_pf.WriteValue<std::int32_t>(el + k, -1);
						_pf.WriteValue<std::int32_t>(el + k + 4, -1);
						_pf.WriteValue<std::uint64_t>(el + k + 8, 0);
					}
					_pf.WriteValue<std::uint64_t>(el + Off::kWayEffect, 0);
					_pf.WriteValue<std::uint64_t>(el + Off::kWayCondition, 0);
					if (rows[i].effect) _pf.SetPointer(el + Off::kWayEffect, rows[i].effect, true);
					if (rows[i].condition) _pf.SetPointer(el + Off::kWayCondition, rows[i].condition, true);
					_pf.WriteValue<std::int32_t>(el + Off::kWayEvent, Event(w.event));
					_pf.WriteValue<std::int32_t>(el + Off::kWayTo, w.to);
					_pf.WriteValue<std::int32_t>(el + Off::kWayToNested, w.nested);
					_pf.WriteValue<std::int16_t>(el + Off::kWayPriority, w.priority);
					_pf.WriteValue<std::int16_t>(el + Off::kWayFlags, w.flags);
				}
			}

			void GiveWay(std::uint32_t a_way)
			{
				if (a_way) _pf.WriteValue<std::int16_t>(a_way + Off::kWayFlags, static_cast<std::int16_t>(_pf.Read<std::int16_t>(a_way + Off::kWayFlags) & ~4));
			}

			void SetAnimation(std::uint32_t a_clip, std::string_view a_file)
			{
				if (a_clip) _pf.SetPointer(a_clip + Off::kClipAnim, _pf.AppendString(a_file), false);
			}
			void SetName(std::uint32_t a_node, std::string_view a_name)
			{
				if (a_node) _pf.SetPointer(a_node + Off::kName, _pf.AppendString(a_name), false);
			}
			void SetSpeed(std::uint32_t a_clip, float a_speed)
			{
				if (a_clip) _pf.WriteValue<float>(a_clip + Off::kClipSpeed, a_speed);
			}
			void SetCrop(std::uint32_t a_clip, float a_start)
			{
				if (a_clip) _pf.WriteValue<float>(a_clip + Off::kClipCrop, a_start);
			}

			void Quiet(std::uint32_t a_state)
			{
				if (!a_state) return;
				_pf.SetPointer(a_state + Off::kStateEnter, std::nullopt, true);
				_pf.SetPointer(a_state + Off::kStateExit, std::nullopt, true);
			}
			void NoWays(std::uint32_t a_state)
			{
				if (a_state) _pf.SetPointer(a_state + Off::kStateTransitions, std::nullopt, true);
			}

			void DropExit(std::uint32_t a_state, std::string_view a_event)
			{
				const auto list = a_state ? _pf.PointerAt(a_state + Off::kStateExit) : std::nullopt;
				if (!list || !ArrayOk(*list + Off::kListEvents, Off::kListSize)) return;
				const auto a = _pf.ArrayAt(*list + Off::kListEvents);
				for (std::int32_t i = 0; i < a.size; ++i) {
					if (_pf.PointerAt(a.dataOffset + i * Off::kListSize + 8)) return;
				}
				const auto id = Event(a_event);
				std::int32_t kept = 0;
				for (std::int32_t i = 0; i < a.size; ++i) {
					const auto ev = _pf.Read<std::int32_t>(a.dataOffset + i * Off::kListSize);
					if (ev == id) continue;
					_pf.WriteValue<std::int32_t>(a.dataOffset + kept * Off::kListSize, ev);
					++kept;
				}
				_pf.WriteValue<std::int32_t>(*list + Off::kListEvents + 8, kept);
			}

			void DropTriggers(std::uint32_t a_clip, std::string_view a_prefix)
			{
				const auto arr = Object(a_clip, Off::kClipTriggers, "hkbClipTriggerArray");
				if (!arr || !ArrayOk(arr + Off::kTriggers, Off::kTriggerSize)) return;
				const auto a = _pf.ArrayAt(arr + Off::kTriggers);
				const auto names = _pf.ArrayAt(_strings + Off::kStrEvents);
				std::int32_t kept = 0;
				for (std::int32_t i = 0; i < a.size; ++i) {
					const auto from = a.dataOffset + i * Off::kTriggerSize, to = a.dataOffset + kept * Off::kTriggerSize;
					const auto id = _pf.Read<std::int32_t>(from + Off::kTriggerEvent);
					const auto payload = _pf.PointerAt(from + Off::kTriggerPayload);
					const bool drop = id >= 0 && id < names.size && _pf.StringAt(names.dataOffset + id * 8).starts_with(a_prefix);
					if (payload && (drop || to != from)) _pf.SetPointer(from + Off::kTriggerPayload, std::nullopt, true);
					if (drop) continue;
					if (to != from) {
						std::memmove(_pf.Data().data() + to, _pf.Data().data() + from, Off::kTriggerSize);
						_pf.SetPointer(to + Off::kTriggerPayload, payload, true);
					}
					++kept;
				}
				_pf.WriteValue<std::int32_t>(arr + Off::kTriggers + 8, kept);
			}
			void SetTriggers(std::uint32_t a_clip, Triggers a_new)
			{
				const auto arr = Object(a_clip, Off::kClipTriggers, "hkbClipTriggerArray");
				if (!arr) return;
				const auto block = _pf.AppendZeros(static_cast<std::uint32_t>(a_new.size()) * Off::kTriggerSize);
				auto el = block;
				for (const auto& t : a_new) {
					_pf.WriteValue<float>(el, t.time);
					_pf.WriteValue<std::int32_t>(el + Off::kTriggerEvent, Event(t.event));
					_pf.WriteValue<std::uint8_t>(el + Off::kTriggerFromEnd, t.fromEnd ? 1 : 0);
					el += Off::kTriggerSize;
				}
				_pf.SetPointer(arr + Off::kTriggers, block, false);
				_pf.WriteValue<std::int32_t>(arr + Off::kTriggers + 8, static_cast<std::int32_t>(a_new.size()));
				_pf.WriteValue<std::uint32_t>(arr + Off::kTriggers + 12, static_cast<std::uint32_t>(a_new.size()) | 0x80000000u);
			}

		private:
			std::uint32_t CopyBytes(std::uint32_t a_from, std::uint32_t a_size)
			{
				const std::vector<std::uint8_t> bytes(_pf.Data().begin() + a_from, _pf.Data().begin() + a_from + a_size);
				return _pf.AppendBlock(bytes);
			}
			void CopyString(std::uint32_t a_from, std::uint32_t a_to)
			{
				const std::string text(_pf.StringAt(a_from));
				_pf.SetPointer(a_to, _pf.AppendString(text), false);
			}

			void Share(std::uint32_t a_from, std::uint32_t a_to)
			{
				const auto target = _pf.PointerAt(a_from);
				const auto* obj = target ? _pf.ObjectAt(*target) : nullptr;
				const auto* shape = obj ? ShapeOf(_pf.ClassOf(*obj)) : nullptr;
				const auto to = shape && shape->own ? Copy(*target) : target.value_or(0);
				_pf.SetPointer(a_to, to ? std::optional(to) : std::nullopt, true);
			}

			Packfile& _pf;
			std::uint32_t _data{ 0 }, _strings{ 0 }, _character{ 0 };
		};

		constexpr std::initializer_list<std::string_view> kEvents = { "VPC_Dual", "VPC_Dual2", "VPC_DualPower", "VPC_Shove" };
		constexpr std::initializer_list<std::string_view> kWolfClaws = { "VPC_Right", "VPC_Left" };
		constexpr std::int16_t kOwnWild = 0xD00;
		constexpr std::int16_t kOwnAgain = 0xF00;
		constexpr std::int16_t kOwnLocalWild = 0x900;
		constexpr std::int16_t kOwnNested = 0x2100;

		bool Werewolf(Editor& e)
		{
			const auto sm = e.Machine("Behavior16", 45, "AttackDualPowerComboAD");
			const auto power = e.NeedState(sm, 45, "AttackDualPowerComboAD");
			const auto ways = e.Object(sm, Off::kSMWildcards, "hkbStateMachineTransitionInfoArray");
			const auto slow = e.Way(ways, "AttackStartDual", 45), fast = e.Way(ways, "AttackStartRightRunningPower", 68);
			const auto left = e.Way(ways, "AttackStartLeft", 65), right = e.Way(ways, "AttackStartRight", 66);
			const auto hand = e.NeedState(sm, 70, "AttackBackhandBlendAD");
			const auto around = e.Machine("MovementBehavior00", 83, "IdleOrMoving");
			const auto ready = e.Object(e.NeedState(around, 83, "IdleOrMoving"), Off::kStateTransitions, "hkbStateMachineTransitionInfoArray");
			const auto leftAfter = e.Way(ready, "AttackStartLeft", 65), rightAfter = e.Way(ready, "AttackStartRight", 66);
			if (!e.Ok()) return false;

			struct Dual
			{
				std::int32_t id;
				std::string_view name, event, clip;
				Triggers triggers;
			};
			const Dual duals[] = {
				{ 170, "VPC_DualAttack", "VPC_Dual", "Animations\\WW_VPC_DualAttackSlam.hkx",
					{ { 0.0f, "InitiateEnd" }, { 0.04f, "SoundPlay.NPCWerewolfAttackA" }, { 0.36f, "weaponSwing" }, { 0.36f, "SoundPlay.NPCWerewolfAttackB" }, { 0.39f, "preHitFrame" },
						{ 0.41f, "FootBack" }, { 0.433f, "HitFrame" }, { 0.72f, "InitiateStart" }, { 0.72f, "InitiateStartLeft" }, { 0.72f, "InitiateStartRight" }, { 0.80f, "InitiateMove" },
						{ 0.95f, "AttackStop" } } },
				{ 171, "VPC_DualAttack2", "VPC_Dual2", "Animations\\WW_VPC_DualAttackRip.hkx",
					{ { 0.0f, "InitiateEnd" }, { 0.04f, "SoundPlay.NPCWerewolfAttackA" }, { 0.35f, "weaponSwing" }, { 0.35f, "SoundPlay.NPCWerewolfAttackB" }, { 0.38f, "preHitFrame" },
						{ 0.41f, "FootBack" }, { 0.433f, "HitFrame" }, { 0.72f, "InitiateStart" }, { 0.72f, "InitiateStartLeft" }, { 0.72f, "InitiateStartRight" }, { 0.80f, "InitiateMove" },
						{ 0.95f, "AttackStop" } } },
			};
			if (!e.AddEvents(kEvents) || !e.AddEvents(kWolfClaws)) return false;
			const auto blendOf = [&](std::uint32_t a_state) { return e.Object(e.Object(a_state, Off::kStateGenerator, "hkbModifierGenerator"), Off::kModGenerator, "hkbBlenderGenerator"); };
			const auto clipOf = [&](std::uint32_t a_state) { return e.Object(e.Child(blendOf(a_state), 0), Off::kChildGenerator, "hkbClipGenerator"); };
			const auto clipIn = [&](std::uint32_t a_state, std::string_view a_file) { return e.ClipIn(e.Object(e.Child(blendOf(a_state), 0), Off::kChildGenerator, "hkbStateMachine"), a_file); };

			const auto make = [&](std::uint32_t a_sm, std::uint32_t a_like, std::int32_t a_id, std::string_view a_name, std::uint32_t a_clip) {
				const auto state = e.AddState(a_sm, a_like, a_id, a_name);
				e.Quiet(state);
				e.NoWays(state);
				const auto clip = e.Copy(a_clip);
				const auto blend = e.CopyAt(e.CopyAt(state, Off::kStateGenerator, "hkbModifierGenerator"), Off::kModGenerator, "hkbBlenderGenerator");
				const auto over = e.CopyAt(e.Child(blend, 1), Off::kChildGenerator, "hkbBlenderGenerator");
				e.Point(e.Child(blend, 0), Off::kChildGenerator, clip);
				e.Point(e.Child(over, 0), Off::kChildGenerator, clip);
				e.DropTriggers(clip, "Collision_");
				return state;
			};
			std::vector<Editor::NewWay> add;
			std::array<std::uint32_t, 2> dualClips{};
			for (std::size_t i = 0; const auto& d : duals) {
				const auto clip = dualClips[i++] = clipOf(make(sm, power, d.id, d.name, clipOf(power)));
				e.SetAnimation(clip, d.clip);
				e.SetSpeed(clip, 1.0f);
				e.SetTriggers(clip, d.triggers);
				add.push_back({ d.event, d.id, 0, 1, kOwnWild, slow, 0 });
			}
			e.GiveWay(left);
			e.GiveWay(right);
			add.push_back({ "VPC_DualPower", 45, 0, 1, kOwnWild, slow, 0 });
			add.push_back({ "VPC_Shove", 70, 0, 1, kOwnWild, slow, fast });

			add.push_back({ "VPC_Left", 65, 0, 0, kOwnAgain, left, 0 });
			add.push_back({ "VPC_Right", 66, 0, 0, kOwnAgain, right, 0 });

			std::array claws{ e.NeedState(around, 65, "LeftAttackStandingBlendReset"), e.NeedState(around, 66, "RightAttackStandingBlendReset") };
			const auto own = e.To(leftAfter + Off::kWayCondition), runs = e.Condition(leftAfter, "IsAttacking");
			const bool closed = runs && runs != own;
			std::vector<Editor::NewWay> after;
			if (runs) {
				make(around, power, 170, "VPC_DualAttackAfter", dualClips[0]);
				make(around, power, 171, "VPC_DualAttack2After", dualClips[1]);
				make(around, power, 172, "VPC_DualPowerAfter", clipOf(power));
				make(around, hand, 173, "VPC_ShoveAfter", clipIn(hand, "Animations\\WW_AttackLeftBackHandR.hkx"));
				after = { { "VPC_Dual", 170, 0, 1, 0, slow, 0, runs }, { "VPC_Dual2", 171, 0, 1, 0, slow, 0, runs }, { "VPC_DualPower", 172, 0, 1, 0, slow, 0, runs },
					{ "VPC_Shove", 173, 0, 1, 0, slow, fast, runs } };
				if (closed) {
					claws[0] = make(around, power, 174, "VPC_LeftAfter", clipIn(e.NeedState(sm, 65, "LeftAttackStandingBlend"), "Animations\\WW_AttackLeftFast.hkx"));
					claws[1] = make(around, power, 175, "VPC_RightAfter", clipIn(e.NeedState(sm, 66, "RightAttackStandingBlend"), "Animations\\WW_AttackRightFast.hkx"));
				}
				for (const auto claw : claws) e.AddWays(e.WaysOut(claw, ready), after);
			}
			after.push_back({ "VPC_Left", closed ? 174 : 65, 0, 0, 0, leftAfter, 0, runs ? runs : own });
			after.push_back({ "VPC_Right", closed ? 175 : 66, 0, 0, 0, rightAfter, 0, runs ? runs : own });
			e.AddWays(ready, after);
			e.AddWays(ways, add);
			return e.Ok();
		}

		bool VampireLord(Editor& e)
		{
			const auto sm = e.Machine("H2HAttackBehavior", 1, "LocomotionCombatAttackLeft");
			const auto claw = e.NeedState(sm, 1, "LocomotionCombatAttackLeft"), power = e.NeedState(sm, 70, "MT_PowerAttackRight");
			const auto ways = e.Object(sm, Off::kSMWildcards, "hkbStateMachineTransitionInfoArray");
			const auto way = e.Way(ways, "AttackPowerStart_Right", 70);
			const auto left = e.Way(ways, "AttackStartLeft", 1), right = e.Way(ways, "AttackStartRight", 68);
			const auto combat = e.Machine("CombatBehavior", 83, "CombatReady");
			const auto ready = e.Object(e.NeedState(combat, 83, "CombatReady"), Off::kStateTransitions, "hkbStateMachineTransitionInfoArray");
			const auto in = e.Way(ready, "AttackStartRight", 2);
			if (!e.Ok() || !e.AddEvents(kEvents)) return false;

			for (const auto& [id, name, clip, kind] : { std::tuple{ 170, "VPC_DualAttack", "Animations\\MT_VPC_DualAttackPincer.hkx", "DualAttackPincer" },
					 std::tuple{ 173, "VPC_DualAttack2", "Animations\\MT_VPC_DualAttackBurst.hkx", "DualAttackBurst" } }) {
				const auto state = e.AddState(sm, claw, id, name);
				e.Quiet(state);
				const auto cyclic = e.CopyAt(e.CopyAt(state, Off::kStateGenerator, "hkbModifierGenerator"), Off::kModGenerator, "BSCyclicBlendTransitionGenerator");
				const auto directions = e.CopyAt(cyclic, Off::kCyclicBlender, "hkbBlenderGenerator");
				std::uint32_t stand = 0;
				if (e.Ok() && e.Children(directions) != 4) e.Miss("unexpected directions of the claw");
				for (std::int32_t i = 0; i < 4 && e.Ok(); ++i) {
					const auto speeds = e.CopyAt(e.Child(directions, i), Off::kChildGenerator, "hkbBlenderGenerator");
					if (!stand) {
						stand = e.CopyAt(e.Child(speeds, 0), Off::kChildGenerator, "hkbClipGenerator");
						e.SetAnimation(stand, clip);

						e.SetTriggers(stand, { { 0.009f, "InitiateEnd" }, { 0.70f, "InitiateStartRight" }, { 0.70f, "InitiateStartLeft" }, { 0.95f, "AttackStop" }, { 0.0f, "AttackStop", true } });
					} else {
						e.Point(e.Child(speeds, 0), Off::kChildGenerator, stand);
					}
					const auto run = e.CopyAt(e.Child(speeds, 1), Off::kChildGenerator, "hkbClipGenerator");
					bool found = false;
					for (const auto* where : { "RunForward", "RunRight", "RunBack", "RunLeft" }) {
						if (!e.Plays(run, std::format("Animations\\MT_{}AttackLeft.hkx", where))) continue;
						e.SetAnimation(run, std::format("Animations\\MT_VPC_{}{}.hkx", where, kind));
						e.DropTriggers(run, "Collision_");
						found = true;
						break;
					}
					if (!found) e.Miss("unexpected running claw");
				}
			}
			{
				const auto state = e.AddState(sm, power, 171, "VPC_DualPower");
				e.Quiet(state);
				const auto clip = e.CopyAt(e.CopyAt(state, Off::kStateGenerator, "hkbModifierGenerator"), Off::kModGenerator, "hkbClipGenerator");
				e.SetAnimation(clip, "Animations\\MT_VPC_DualAttackRake.hkx");
				e.SetCrop(clip, 0.30f);
				e.SetTriggers(clip, { { 0.85f, "InitiateStartRight" }, { 0.85f, "InitiateStartLeft" }, { 1.05f, "AttackStop" } });
			}
			{
				const auto state = e.AddState(sm, power, 172, "VPC_Shove");
				e.Quiet(state);
				const auto clip = e.CopyAt(e.CopyAt(state, Off::kStateGenerator, "hkbModifierGenerator"), Off::kModGenerator, "hkbClipGenerator");
				e.SetName(clip, "MT AttackRight");
				e.SetAnimation(clip, "Animations\\MT_VPC_AttackShove.hkx");
				e.SetCrop(clip, 0.0f);
				e.SetSpeed(clip, 1.0f);
				e.SetTriggers(clip, { { 0.60f, "InitiateStartRight" }, { 0.60f, "InitiateStartLeft" }, { 0.75f, "AttackStop" } });
			}

			e.DropExit(power, "AttackStop");
			e.DropExit(e.State(sm, 69, "MT_PowerAttackLeft"), "AttackStop");
			e.GiveWay(left);
			e.GiveWay(right);
			e.AddWays(ready, { { "VPC_Dual", 2, 170, 1, kOwnNested, in, 0 }, { "VPC_Dual2", 2, 173, 1, kOwnNested, in, 0 }, { "VPC_DualPower", 2, 171, 1, kOwnNested, in, 0 }, { "VPC_Shove", 2, 172, 1, kOwnNested, in, 0 } });
			e.AddWays(ways, { { "VPC_Dual", 170, 0, 0, kOwnLocalWild, way, 0 }, { "VPC_Dual2", 173, 0, 0, kOwnLocalWild, way, 0 }, { "VPC_DualPower", 171, 0, 0, kOwnLocalWild, way, 0 }, { "VPC_Shove", 172, 0, 0, kOwnLocalWild, way, 0 } });
			return e.Ok();
		}

		constexpr const char* kWolfCharacter = "meshes\\actors\\werewolfbeast\\characters\\werewolf.hkx";
		constexpr const char* kLordCharacter = "meshes\\actors\\vampirelord\\characters\\vampirelord.hkx";
		constexpr std::initializer_list<std::string_view> kWolfClips = { "Animations\\WW_VPC_DualAttackSlam.hkx", "Animations\\WW_VPC_DualAttackRip.hkx" };
		constexpr std::initializer_list<std::string_view> kLordClips = { "Animations\\MT_VPC_DualAttackPincer.hkx", "Animations\\MT_VPC_RunForwardDualAttackPincer.hkx",
			"Animations\\MT_VPC_RunRightDualAttackPincer.hkx", "Animations\\MT_VPC_RunBackDualAttackPincer.hkx", "Animations\\MT_VPC_RunLeftDualAttackPincer.hkx",
			"Animations\\MT_VPC_DualAttackBurst.hkx", "Animations\\MT_VPC_RunForwardDualAttackBurst.hkx", "Animations\\MT_VPC_RunRightDualAttackBurst.hkx",
			"Animations\\MT_VPC_RunBackDualAttackBurst.hkx", "Animations\\MT_VPC_RunLeftDualAttackBurst.hkx", "Animations\\MT_VPC_DualAttackRake.hkx", "Animations\\MT_VPC_AttackShove.hkx" };

		std::vector<std::string> Files(const char* a_folder, std::initializer_list<std::string_view> a_clips)
		{
			std::vector<std::string> out;
			for (const auto c : a_clips) out.push_back(a_folder + std::string(c));
			return out;
		}
	}

	const std::vector<BeastFile>& BeastFiles()
	{
		static const std::vector<BeastFile> files = {
			{ kWolfCharacter, "", Files("meshes\\actors\\werewolfbeast\\", kWolfClips) },
			{ "meshes\\actors\\werewolfbeast\\behaviors\\werewolfbehavior.hkx", kWolfCharacter, {} },
			{ kLordCharacter, "", Files("meshes\\actors\\vampirelord\\", kLordClips) },
			{ "meshes\\actors\\vampirelord\\behaviors\\vampirelord.hkx", kLordCharacter, {} },
		};
		return files;
	}

	const BeastFile* FindBeastFile(const std::string& a_path)
	{
		const auto& files = BeastFiles();
		const auto it = std::ranges::find_if(files, [&](const BeastFile& f) { return _stricmp(f.path.c_str(), a_path.c_str()) == 0; });
		return it == files.end() ? nullptr : &*it;
	}

	GraftResult ApplyBeastMoves(const std::string& a_path, std::span<const std::uint8_t> a_original)
	{
		Packfile pf;
		std::string err;
		if (!pf.Parse(a_original, err)) return { std::nullopt, "not readable: " + err };
		if (!pf.ObjectsAligned()) return { std::nullopt, "objects not 16-byte aligned (unusual file), left alone" };
		const bool wolf = a_path.find("werewolfbeast") != std::string::npos;
		Editor e(pf);
		std::string done;
		if (e.Character()) {
			const int n = e.AddClipNames(wolf ? kWolfClips : kLordClips);
			if (e.Ok() && n == 0) return { std::nullopt, "beast moves: the clips are listed already" };
			done = std::format("beast moves: {} clips listed", n);
		} else if (wolf ? Werewolf(e) : VampireLord(e)) {
			done = "beast moves: added";
		}
		if (!e.Ok()) return { std::nullopt, "beast moves: NOT added, " + e.error };
		auto out = pf.Write();
		Packfile check;
		if (!check.Parse(out, err)) return { std::nullopt, "the edited file does not read back (" + err + "), left alone" };
		return { std::move(out), done };
	}
}
