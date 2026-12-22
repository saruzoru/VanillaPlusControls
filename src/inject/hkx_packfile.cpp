// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "hkx_packfile.h"

#include <algorithm>
#include <cstring>

namespace VPC::Inject
{
	namespace
	{
		constexpr std::uint32_t kMagic0 = 0x57E0E057;
		constexpr std::uint32_t kMagic1 = 0x10C0C010;
		constexpr std::uint32_t kHeaderSize = 0x40;
		constexpr std::uint32_t kSectionHeaderSize = 0x30;
		constexpr std::uint32_t kNone = 0xFFFFFFFFu;

		template <class T>
		T Get(std::span<const std::uint8_t> a_b, std::size_t a_off)
		{
			T v{};
			std::memcpy(&v, a_b.data() + a_off, sizeof(T));
			return v;
		}

		template <class T>
		void Put(std::vector<std::uint8_t>& a_out, T a_v)
		{
			const auto* p = reinterpret_cast<const std::uint8_t*>(&a_v);
			a_out.insert(a_out.end(), p, p + sizeof(T));
		}

		template <class T>
		void PutAt(std::vector<std::uint8_t>& a_out, std::size_t a_off, T a_v)
		{
			std::memcpy(a_out.data() + a_off, &a_v, sizeof(T));
		}

		void PadTo16(std::vector<std::uint8_t>& a_out, std::size_t a_base, std::uint8_t a_fill)
		{
			while ((a_out.size() - a_base) % 16 != 0) a_out.push_back(a_fill);
		}
	}

	bool Packfile::Parse(std::span<const std::uint8_t> a_b, std::string& a_error)
	{
		*this = Packfile{};
		if (a_b.size() < kHeaderSize + 3 * kSectionHeaderSize) {
			a_error = "file too small";
			return false;
		}
		if (Get<std::uint32_t>(a_b, 0) != kMagic0 || Get<std::uint32_t>(a_b, 4) != kMagic1) {
			a_error = "not a Havok binary packfile";
			return false;
		}
		if (Get<std::int32_t>(a_b, 0x0C) != 8 || Get<std::uint32_t>(a_b, 0x10) != 0x01000108u || Get<std::int32_t>(a_b, 0x14) != 3) {
			a_error = "unsupported packfile version or layout (expected hk_2010 64-bit, 3 sections)";
			return false;
		}
		if (Get<std::int32_t>(a_b, 0x18) != 2 || Get<std::int32_t>(a_b, 0x20) != 0) {
			a_error = "unexpected contents section indices";
			return false;
		}
		_header.assign(a_b.begin(), a_b.begin() + kHeaderSize);

		struct Sec
		{
			std::uint32_t start, local, global, virt, exports, imports, end;
		} sec[3]{};
		for (int i = 0; i < 3; ++i) {
			const std::size_t o = kHeaderSize + i * kSectionHeaderSize;
			_sectionTags[i].assign(a_b.begin() + o, a_b.begin() + o + 20);
			sec[i] = { Get<std::uint32_t>(a_b, o + 20), Get<std::uint32_t>(a_b, o + 24), Get<std::uint32_t>(a_b, o + 28),
				Get<std::uint32_t>(a_b, o + 32), Get<std::uint32_t>(a_b, o + 36), Get<std::uint32_t>(a_b, o + 40),
				Get<std::uint32_t>(a_b, o + 44) };
			if (sec[i].start > a_b.size() || sec[i].start + std::uint64_t(sec[i].end) > a_b.size() || sec[i].local > sec[i].global ||
				sec[i].global > sec[i].virt || sec[i].virt > sec[i].exports || sec[i].exports > sec[i].end) {
				a_error = "section table out of range";
				return false;
			}
		}
		if (std::memcmp(_sectionTags[0].data(), "__classnames__", 14) != 0 || std::memcmp(_sectionTags[2].data(), "__data__", 8) != 0) {
			a_error = "unexpected section names";
			return false;
		}

		std::unordered_map<std::uint32_t, std::uint32_t> classByNameOffset;
		{
			const auto body = a_b.subspan(sec[0].start, sec[0].local);
			std::size_t p = 0;
			while (p + 6 <= body.size() && body[p + 4] == 0x09) {
				const auto sig = Get<std::uint32_t>(body, p);
				const auto* s = reinterpret_cast<const char*>(body.data() + p + 5);
				const std::size_t maxLen = body.size() - (p + 5);
				const std::size_t len = strnlen(s, maxLen);
				if (len == maxLen) {
					a_error = "class name not terminated";
					return false;
				}
				classByNameOffset[static_cast<std::uint32_t>(p + 5)] = static_cast<std::uint32_t>(_classes.size());
				_classes.push_back({ sig, std::string(s, len) });
				p += 5 + len + 1;
			}
		}
		if (sec[1].local != sec[1].end) {
			a_error = "__types__ section with fixups (not supported)";
			return false;
		}
		_typesBody.assign(a_b.begin() + sec[1].start, a_b.begin() + sec[1].start + sec[1].local);

		const auto ds = a_b.subspan(sec[2].start, sec[2].end);
		_data.assign(ds.begin(), ds.begin() + sec[2].local);
		const auto dataSize = static_cast<std::uint32_t>(_data.size());
		_origEnd = dataSize;
		for (std::uint32_t p = sec[2].local; p + 8 <= sec[2].global; p += 8) {
			const auto src = Get<std::uint32_t>(ds, p), dst = Get<std::uint32_t>(ds, p + 4);
			if (src == kNone) continue;
			if (std::uint64_t(src) + 8 > dataSize || dst >= dataSize || _localBySrc.contains(src)) {
				a_error = "local fixup out of range or duplicated";
				return false;
			}
			_localBySrc[src] = _locals.size();
			_locals.push_back({ src, dst });
		}
		for (std::uint32_t p = sec[2].global; p + 12 <= sec[2].virt; p += 12) {
			const auto src = Get<std::uint32_t>(ds, p), secIdx = Get<std::uint32_t>(ds, p + 4), dst = Get<std::uint32_t>(ds, p + 8);
			if (src == kNone) continue;
			if (secIdx != 2 || std::uint64_t(src) + 8 > dataSize || dst >= dataSize || _globalBySrc.contains(src) || _localBySrc.contains(src)) {
				a_error = "global fixup out of range, duplicated or into another section";
				return false;
			}
			_globalBySrc[src] = _globals.size();
			_globals.push_back({ src, secIdx, dst });
		}
		for (std::uint32_t p = sec[2].virt; p + 12 <= sec[2].exports; p += 12) {
			const auto obj = Get<std::uint32_t>(ds, p), secIdx = Get<std::uint32_t>(ds, p + 4), name = Get<std::uint32_t>(ds, p + 8);
			if (obj == kNone) continue;
			const auto it = classByNameOffset.find(name);
			if (secIdx != 0 || obj >= dataSize || it == classByNameOffset.end() || _objectByOffset.contains(obj)) {
				a_error = "virtual fixup out of range or duplicated";
				return false;
			}
			_objectByOffset[obj] = _objects.size();
			_objects.push_back({ obj, it->second });
		}
		if (sec[2].exports != sec[2].end) {
			a_error = "exports / imports present (not supported)";
			return false;
		}

		_contentsOffset = Get<std::uint32_t>(a_b, 0x1C);
		const auto contentsName = classByNameOffset.find(Get<std::uint32_t>(a_b, 0x24));
		if (contentsName == classByNameOffset.end() || !_objectByOffset.contains(_contentsOffset)) {
			a_error = "contents object not found";
			return false;
		}
		_contentsClass = contentsName->second;
		return true;
	}

	Packfile Packfile::Relayout() const
	{
		struct Chunk
		{
			std::uint32_t start, end;
			bool object;
			int owner{ -1 };
			std::vector<int> children;
			std::uint32_t newStart{ 0 };
			bool emitted{ false };
		};
		std::vector<Chunk> chunks;

		std::vector<std::uint32_t> starts;
		for (const auto& o : _objects) {
			if (o.offset < _origEnd) starts.push_back(o.offset);
		}
		std::sort(starts.begin(), starts.end());
		if (starts.empty() || starts.front() != 0) starts.insert(starts.begin(), 0);
		for (std::size_t i = 0; i < starts.size(); ++i) {
			chunks.push_back({ starts[i], i + 1 < starts.size() ? starts[i + 1] : _origEnd, true });
		}
		for (const auto& [start, size] : _blocks) {
			chunks.push_back({ start, start + size, _objectByOffset.contains(start) });
		}
		std::vector<int> order(chunks.size());
		for (std::size_t i = 0; i < chunks.size(); ++i) order[i] = static_cast<int>(i);
		std::sort(order.begin(), order.end(), [&](int a, int b) { return chunks[a].start < chunks[b].start; });
		auto chunkOf = [&](std::uint32_t a_off) -> int {
			int lo = 0, hi = static_cast<int>(order.size()) - 1, found = -1;
			while (lo <= hi) {
				const int mid = (lo + hi) / 2;
				if (chunks[order[mid]].start <= a_off) {
					found = order[mid];
					lo = mid + 1;
				} else {
					hi = mid - 1;
				}
			}
			return found >= 0 && a_off < chunks[found].end ? found : -1;
		};

		std::unordered_map<std::uint32_t, int> blockByStart;
		for (std::size_t i = 0; i < chunks.size(); ++i) {
			if (!chunks[i].object && chunks[i].start >= _origEnd) blockByStart[chunks[i].start] = static_cast<int>(i);
		}
		std::vector<std::pair<std::uint32_t, int>> edges;
		for (const auto& f : _locals) {
			if (f.src == 0xFFFFFFFFu) continue;
			const auto it = blockByStart.find(f.dst);
			if (it == blockByStart.end() || chunks[it->second].owner >= 0) continue;
			const int owner = chunkOf(f.src);
			if (owner < 0 || owner == it->second) continue;
			chunks[it->second].owner = owner;
			edges.emplace_back(f.src, it->second);
		}
		std::sort(edges.begin(), edges.end());
		for (const auto& [src, child] : edges) chunks[chunks[child].owner].children.push_back(child);

		Packfile out(*this);
		out._data.clear();
		out._blocks.clear();
		std::vector<int> stack;
		auto emit = [&](int a_root) {
			stack.push_back(a_root);
			while (!stack.empty()) {
				const int c = stack.back();
				stack.pop_back();
				if (chunks[c].emitted) continue;
				chunks[c].emitted = true;
				while (out._data.size() % 16 != 0) out._data.push_back(0);
				chunks[c].newStart = static_cast<std::uint32_t>(out._data.size());
				out._data.insert(out._data.end(), _data.begin() + chunks[c].start, _data.begin() + chunks[c].end);
				for (auto it = chunks[c].children.rbegin(); it != chunks[c].children.rend(); ++it) stack.push_back(*it);
			}
		};

		for (const int c : order) {
			if (chunks[c].object && chunks[c].start < _origEnd) emit(c);
		}
		for (std::size_t i = 0; i < chunks.size(); ++i) {
			if (chunks[i].object && chunks[i].start >= _origEnd) emit(static_cast<int>(i));
		}
		while (out._data.size() % 16 != 0) out._data.push_back(0);
		auto map = [&](std::uint32_t a_off) -> std::optional<std::uint32_t> {
			const int c = chunkOf(a_off);
			if (c < 0 || !chunks[c].emitted) return std::nullopt;
			return chunks[c].newStart + (a_off - chunks[c].start);
		};
		out._locals.clear();
		out._globals.clear();
		out._localBySrc.clear();
		out._globalBySrc.clear();
		for (const auto& f : _locals) {
			if (f.src == 0xFFFFFFFFu) continue;
			const auto s = map(f.src), d = map(f.dst);
			if (!s || !d) continue;
			out._localBySrc[*s] = out._locals.size();
			out._locals.push_back({ *s, *d });
		}
		for (const auto& f : _globals) {
			if (f.src == 0xFFFFFFFFu) continue;
			const auto s = map(f.src), d = map(f.dst);
			if (!s || !d) continue;
			out._globalBySrc[*s] = out._globals.size();
			out._globals.push_back({ *s, f.dstSection, *d });
		}
		out._objectByOffset.clear();
		for (auto& o : out._objects) {
			o.offset = map(o.offset).value_or(o.offset);
		}
		for (std::size_t i = 0; i < out._objects.size(); ++i) out._objectByOffset[out._objects[i].offset] = i;
		out._contentsOffset = map(_contentsOffset).value_or(_contentsOffset);
		out._origEnd = static_cast<std::uint32_t>(out._data.size());
		return out;
	}

	std::vector<std::uint8_t> Packfile::Write() const
	{
		if (!_blocks.empty()) return Relayout().Write();
		std::vector<std::uint8_t> out(_header);
		out.resize(kHeaderSize + 3 * kSectionHeaderSize, 0);

		const auto csStart = static_cast<std::uint32_t>(out.size());
		std::vector<std::uint32_t> nameOffset(_classes.size());
		for (std::size_t i = 0; i < _classes.size(); ++i) {
			Put(out, _classes[i].signature);
			out.push_back(0x09);
			nameOffset[i] = static_cast<std::uint32_t>(out.size() - csStart);
			out.insert(out.end(), _classes[i].name.begin(), _classes[i].name.end());
			out.push_back(0);
		}
		PadTo16(out, csStart, 0xFF);
		const auto csSize = static_cast<std::uint32_t>(out.size() - csStart);

		const auto tsStart = static_cast<std::uint32_t>(out.size());
		out.insert(out.end(), _typesBody.begin(), _typesBody.end());
		const auto tsSize = static_cast<std::uint32_t>(out.size() - tsStart);

		const auto dsStart = static_cast<std::uint32_t>(out.size());
		out.insert(out.end(), _data.begin(), _data.end());
		PadTo16(out, dsStart, 0x00);
		const auto localOff = static_cast<std::uint32_t>(out.size() - dsStart);
		for (const auto& f : _locals) {
			if (f.src == kNone) continue;
			Put(out, f.src);
			Put(out, f.dst);
		}
		PadTo16(out, dsStart, 0xFF);
		const auto globalOff = static_cast<std::uint32_t>(out.size() - dsStart);
		for (const auto& f : _globals) {
			if (f.src == kNone) continue;
			Put(out, f.src);
			Put(out, f.dstSection);
			Put(out, f.dst);
		}
		PadTo16(out, dsStart, 0xFF);
		const auto virtOff = static_cast<std::uint32_t>(out.size() - dsStart);
		for (const auto& o : _objects) {
			Put(out, o.offset);
			Put(out, std::uint32_t{ 0 });
			Put(out, nameOffset[o.classIndex]);
		}
		PadTo16(out, dsStart, 0xFF);
		const auto endOff = static_cast<std::uint32_t>(out.size() - dsStart);

		auto writeSection = [&](int i, std::uint32_t start, std::uint32_t local, std::uint32_t global, std::uint32_t virt, std::uint32_t end) {
			const std::size_t o = kHeaderSize + i * kSectionHeaderSize;
			std::memcpy(out.data() + o, _sectionTags[i].data(), 20);
			const std::uint32_t v[7]{ start, local, global, virt, end, end, end };
			std::memcpy(out.data() + o + 20, v, sizeof(v));
		};
		writeSection(0, csStart, csSize, csSize, csSize, csSize);
		writeSection(1, tsStart, tsSize, tsSize, tsSize, tsSize);
		writeSection(2, dsStart, localOff, globalOff, virtOff, endOff);
		PutAt(out, 0x1C, _contentsOffset);
		PutAt(out, 0x24, nameOffset[_contentsClass]);
		return out;
	}

	std::optional<std::uint32_t> Packfile::ClassIndex(std::string_view a_name) const
	{
		for (std::size_t i = 0; i < _classes.size(); ++i) {
			if (_classes[i].name == a_name) return static_cast<std::uint32_t>(i);
		}
		return std::nullopt;
	}

	const HkxObject* Packfile::ObjectAt(std::uint32_t a_offset) const
	{
		const auto it = _objectByOffset.find(a_offset);
		return it == _objectByOffset.end() ? nullptr : &_objects[it->second];
	}

	std::optional<std::uint32_t> Packfile::PointerAt(std::uint32_t a_src) const
	{
		if (const auto it = _localBySrc.find(a_src); it != _localBySrc.end()) return _locals[it->second].dst;
		if (const auto it = _globalBySrc.find(a_src); it != _globalBySrc.end()) return _globals[it->second].dst;
		return std::nullopt;
	}

	std::string_view Packfile::StringAt(std::uint32_t a_src) const
	{
		const auto p = PointerAt(a_src);
		if (!p || *p >= _data.size()) return {};
		const auto* s = reinterpret_cast<const char*>(_data.data() + *p);
		return std::string_view(s, strnlen(s, _data.size() - *p));
	}

	Packfile::ArrayView Packfile::ArrayAt(std::uint32_t a_offset) const
	{
		ArrayView v{};
		v.size = Read<std::int32_t>(a_offset + 8);
		if (const auto p = PointerAt(a_offset)) {
			v.dataOffset = *p;
			v.hasData = true;
		}
		return v;
	}

	std::uint32_t Packfile::AppendBlock(std::span<const std::uint8_t> a_bytes)
	{
		while (_data.size() % 16 != 0) _data.push_back(0);
		const auto at = static_cast<std::uint32_t>(_data.size());
		_data.insert(_data.end(), a_bytes.begin(), a_bytes.end());
		_blocks.emplace_back(at, static_cast<std::uint32_t>(a_bytes.size()));
		while (_data.size() % 16 != 0) _data.push_back(0);
		return at;
	}

	std::uint32_t Packfile::AppendZeros(std::uint32_t a_size)
	{
		std::vector<std::uint8_t> z(a_size, 0);
		return AppendBlock(z);
	}

	std::uint32_t Packfile::AppendString(std::string_view a_text)
	{
		std::vector<std::uint8_t> s(a_text.begin(), a_text.end());
		s.push_back(0);
		return AppendBlock(s);
	}

	void Packfile::SetPointer(std::uint32_t a_src, std::optional<std::uint32_t> a_dst, bool a_global)
	{
		bool had = false;
		if (const auto it = _localBySrc.find(a_src); it != _localBySrc.end()) {
			_locals[it->second].src = kNone;
			_localBySrc.erase(it);
			had = true;
		}
		if (const auto it = _globalBySrc.find(a_src); it != _globalBySrc.end()) {
			_globals[it->second].src = kNone;
			_globalBySrc.erase(it);
			had = true;
		}
		if (had || a_dst) WriteValue<std::uint64_t>(a_src, 0);
		if (!a_dst) return;
		if (a_global) {
			_globalBySrc[a_src] = _globals.size();
			_globals.push_back({ a_src, 2, *a_dst });
		} else {
			_localBySrc[a_src] = _locals.size();
			_locals.push_back({ a_src, *a_dst });
		}
	}

	std::uint32_t Packfile::InternClass(std::string_view a_name, std::uint32_t a_signature)
	{
		if (const auto i = ClassIndex(a_name)) return *i;
		_classes.push_back({ a_signature, std::string(a_name) });
		return static_cast<std::uint32_t>(_classes.size() - 1);
	}

	std::uint32_t Packfile::ClassSignature(std::string_view a_class) const
	{
		const auto i = ClassIndex(a_class);
		return i ? _classes[*i].signature : 0;
	}

	void Packfile::AddObject(std::uint32_t a_offset, std::string_view a_class, std::uint32_t a_signature)
	{
		const auto idx = InternClass(a_class, a_signature);
		_objectByOffset[a_offset] = _objects.size();
		_objects.push_back({ a_offset, idx });
	}
}
