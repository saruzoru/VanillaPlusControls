// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace VPC::Inject
{
	struct HkxClassName
	{
		std::uint32_t signature{ 0 };
		std::string name;
	};

	struct HkxLocalFixup
	{
		std::uint32_t src{ 0 };
		std::uint32_t dst{ 0 };
	};

	struct HkxGlobalFixup
	{
		std::uint32_t src{ 0 };
		std::uint32_t dstSection{ 2 };
		std::uint32_t dst{ 0 };
	};

	struct HkxObject
	{
		std::uint32_t offset{ 0 };
		std::uint32_t classIndex{ 0 };
	};

	class Packfile
	{
	public:
		bool Parse(std::span<const std::uint8_t> a_bytes, std::string& a_error);
		std::vector<std::uint8_t> Write() const;

		[[nodiscard]] const std::vector<HkxObject>& Objects() const noexcept { return _objects; }
		[[nodiscard]] std::string_view ClassOf(const HkxObject& a_obj) const { return _classes[a_obj.classIndex].name; }
		[[nodiscard]] std::optional<std::uint32_t> ClassIndex(std::string_view a_name) const;
		[[nodiscard]] const HkxObject* ObjectAt(std::uint32_t a_offset) const;
		[[nodiscard]] std::uint32_t RootOffset() const noexcept { return _contentsOffset; }
		[[nodiscard]] bool ObjectsAligned() const noexcept
		{
			for (const auto& o : _objects) {
				if (o.offset % 16 != 0) return false;
			}
			return true;
		}

		[[nodiscard]] std::optional<std::uint32_t> PointerAt(std::uint32_t a_src) const;
		[[nodiscard]] bool IsGlobalPointer(std::uint32_t a_src) const { return _globalBySrc.contains(a_src); }
		[[nodiscard]] std::string_view StringAt(std::uint32_t a_src) const;

		template <class T>
		[[nodiscard]] T Read(std::uint32_t a_offset) const
		{
			T v{};
			if (a_offset + sizeof(T) <= _data.size()) std::memcpy(&v, _data.data() + a_offset, sizeof(T));
			return v;
		}
		template <class T>
		void WriteValue(std::uint32_t a_offset, T a_value)
		{
			if (a_offset + sizeof(T) <= _data.size()) std::memcpy(_data.data() + a_offset, &a_value, sizeof(T));
		}

		struct ArrayView
		{
			std::uint32_t dataOffset{ 0 };
			std::int32_t size{ 0 };
			bool hasData{ false };
		};
		[[nodiscard]] ArrayView ArrayAt(std::uint32_t a_offset) const;

		std::uint32_t AppendBlock(std::span<const std::uint8_t> a_bytes);
		std::uint32_t AppendZeros(std::uint32_t a_size);
		std::uint32_t AppendString(std::string_view a_text);

		void SetPointer(std::uint32_t a_src, std::optional<std::uint32_t> a_dst, bool a_global);
		void AddObject(std::uint32_t a_offset, std::string_view a_class, std::uint32_t a_signature);
		std::uint32_t ClassSignature(std::string_view a_class) const;
		std::vector<std::uint8_t>& Data() noexcept { return _data; }
		const std::vector<std::uint8_t>& Data() const noexcept { return _data; }

	private:
		std::uint32_t InternClass(std::string_view a_name, std::uint32_t a_signature);

		Packfile Relayout() const;

		std::uint32_t _origEnd{ 0 };
		std::vector<std::pair<std::uint32_t, std::uint32_t>> _blocks;
		std::vector<std::uint8_t> _header;
		std::vector<std::uint8_t> _sectionTags[3];
		std::vector<HkxClassName> _classes;
		std::vector<std::uint8_t> _typesBody;
		std::vector<std::uint8_t> _data;
		std::vector<HkxLocalFixup> _locals;
		std::vector<HkxGlobalFixup> _globals;
		std::vector<HkxObject> _objects;
		std::unordered_map<std::uint32_t, std::size_t> _localBySrc;
		std::unordered_map<std::uint32_t, std::size_t> _globalBySrc;
		std::unordered_map<std::uint32_t, std::size_t> _objectByOffset;
		std::uint32_t _contentsOffset{ 0 };
		std::uint32_t _contentsClass{ 0 };
	};
}
