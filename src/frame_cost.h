// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

namespace VPC::FrameCost
{
	enum Section : int
	{
		kMainFrame,
		kClipActivate,
		kClipUpdate,
		kClipDeactivate,
		kClipGenerate,
		kGraphGenerate,
		kStateMachineGenerate,
		kCount
	};

	bool Sampling() noexcept;
	void Add(Section a_section, std::int64_t a_ns) noexcept;

	void OnFrame(float a_dt) noexcept;

	inline std::int64_t NowNs() noexcept
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	class Scope
	{
	public:
		explicit Scope(Section a_section) noexcept :
			_section(a_section), _on(Sampling())
		{
			if (_on) _start = NowNs();
		}
		~Scope() { if (_on) Add(_section, NowNs() - _start - _excluded); }
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;

		template <class F>
		void Exclude(F&& a_fn)
		{
			if (!_on) {
				a_fn();
				return;
			}
			const auto t = NowNs();
			a_fn();
			_excluded += NowNs() - t;
		}

	private:
		Section _section;
		bool _on;
		std::int64_t _start{ 0 };
		std::int64_t _excluded{ 0 };
	};
}
