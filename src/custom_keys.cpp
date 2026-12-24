// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "custom_keys.h"
#include "config.h"
#include "dodge_sneak.h"
#include "dual_mounted.h"
#include "grip.h"
#include "keys.h"
#include "water_swimming.h"

namespace VPC::CustomKeys
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		constexpr int kActions = static_cast<int>(Action::kCount);

		struct Source
		{
			bool down{ false };
			bool pressed{ false };
			RE::INPUT_DEVICE device{};
			std::uint32_t id{ 0 };
			Clock::time_point seen{};
			int silent{ 0 };
		};
		std::mutex g_lock;
		Source g_keys[kActions][2];

		int CodeOf(const Config& cfg, int a_action, bool a_pad)
		{
			switch (static_cast<Action>(a_action)) {
			case Action::kBlock: return a_pad ? cfg.padBlock : cfg.keyBlock;
			case Action::kPowerAttack: return a_pad ? cfg.padPowerAttack : cfg.keyPowerAttack;
			case Action::kBothAttack: return a_pad ? cfg.padBothAttack : cfg.keyBothAttack;
			case Action::kGrip: return cfg.gripSwitch ? (a_pad ? cfg.padGrip : cfg.keyGrip) : 0;
			case Action::kSlide: return a_pad ? cfg.padSlide : cfg.keySlide;
			case Action::kSwimUp: return a_pad ? cfg.padSwimUp : cfg.keySwimUp;
			case Action::kSwimDown: return a_pad ? cfg.padSwimDown : cfg.keySwimDown;
			default: return 0;
			}
		}

		const char* NameOf(int a_action)
		{
			static constexpr const char* kNames[] = { "block", "power attack", "both hands", "grip", "slide", "swim up", "swim down" };
			return kNames[a_action];
		}

		void NoteForCapture(const RE::ButtonEvent& a_ev, const char* a_from);

		class KeyInput final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* head, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				const auto& cfg = GetConfig();
				for (auto* ev = head ? *head : nullptr; ev; ev = ev->next) {
					const auto* button = ev->AsButtonEvent();
					if (!button) continue;
					NoteForCapture(*button, "the game");
					if (!cfg.enabled || !cfg.customKeys) continue;
					const auto device = button->GetDevice();
					const auto id = button->GetIDCode();
					const bool pad = device == RE::INPUT_DEVICE::kGamepad;
					if (button->IsDown()) {
						const int code = Keys::KeyCode(*button);
						if (!code) continue;
						for (int i = 0; i < kActions; ++i) {
							if (CodeOf(cfg, i, pad) != code || !Gameplay()) continue;
							const std::scoped_lock lock(g_lock);
							g_keys[i][pad] = { true, true, device, id, Clock::now(), 0 };
							static std::atomic_int s_logs{ 0 };
							if (cfg.logDiagnostics && s_logs.fetch_add(1) < 400) logger::info("Own key: {} down ({} {:#x})", NameOf(i), pad ? "controller" : device == RE::INPUT_DEVICE::kMouse ? "mouse" : "keyboard", id);
						}
						continue;
					}
					const std::scoped_lock lock(g_lock);
					for (auto& sides : g_keys) {
						auto& key = sides[pad];
						if (!key.down || key.device != device || key.id != id) continue;
						key.seen = Clock::now();
						key.silent = 0;
						if (Keys::LetGo(*button)) key.down = false;
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		struct Now
		{
			bool down{ false }, pressed{ false };
			RE::INPUT_DEVICE device{};
			std::uint32_t id{ 0 };
		};

		void Read(bool a_live, Now (&a_out)[kActions])
		{
			const std::scoped_lock lock(g_lock);
			for (int i = 0; i < kActions; ++i) {
				for (auto& key : g_keys[i]) {
					if (!a_live) key = {};

					if (key.down && ++key.silent > 3 && Clock::now() - key.seen > std::chrono::milliseconds(250)) key.down = false;
					const bool pressed = std::exchange(key.pressed, false);
					if (!key.down && !pressed) continue;
					auto& out = a_out[i];
					if (!out.down) {
						out.device = key.device;
						out.id = key.id;
					}
					out.down = true;
					out.pressed |= pressed;
				}
			}
		}
	}

	void RegisterInput()
	{
		static KeyInput input;
		if (auto* manager = RE::BSInputDeviceManager::GetSingleton()) manager->AddEventSink(&input);
	}

	bool Set(Action a_action, RE::INPUT_DEVICE a_device)
	{
		const auto& cfg = GetConfig();
		return cfg.enabled && cfg.customKeys && CodeOf(cfg, static_cast<int>(a_action), a_device == RE::INPUT_DEVICE::kGamepad) > 0;
	}

	bool Is(Action a_action, const RE::ButtonEvent& a_ev)
	{
		return Set(a_action, a_ev.GetDevice()) && CodeOf(GetConfig(), static_cast<int>(a_action), a_ev.GetDevice() == RE::INPUT_DEVICE::kGamepad) == Keys::KeyCode(a_ev);
	}

	bool Gameplay()
	{
		if (auto* ui = RE::UI::GetSingleton(); ui && (ui->GameIsPaused() || ui->IsItemMenuOpen() || ui->IsMenuOpen(RE::Console::MENU_NAME) || ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME))) return false;
		if (auto* main = RE::Main::GetSingleton(); main && main->GetRuntimeData().freezeTime) return false;
		auto* map = RE::ControlMap::GetSingleton();
		return !map || (map->IsFightingControlsEnabled() && map->GetRuntimeData().textEntryCount == 0);
	}

	void Update(RE::PlayerCharacter* a_pc)
	{
		const auto& cfg = GetConfig();
		Now now[kActions];
		Read(a_pc && cfg.enabled && cfg.customKeys && !a_pc->IsDead() && Gameplay(), now);
		if (!a_pc) return;
		const auto& of = [&](Action a) -> const Now& { return now[static_cast<int>(a)]; };
		DualMounted::BlockKey(a_pc, of(Action::kBlock).down, of(Action::kBlock).device, of(Action::kBlock).id);
		DualMounted::AttackKey(a_pc, false, of(Action::kPowerAttack).down, of(Action::kPowerAttack).device, of(Action::kPowerAttack).id);
		DualMounted::AttackKey(a_pc, true, of(Action::kBothAttack).down, of(Action::kBothAttack).device, of(Action::kBothAttack).id);
		if (of(Action::kGrip).pressed) Grip::PressKey(a_pc, of(Action::kGrip).device, of(Action::kGrip).id);
		if (of(Action::kSlide).pressed) Dodge::PressSlideKey(of(Action::kSlide).device, of(Action::kSlide).id);
		Water::SwimKeys(of(Action::kSwimUp).down, of(Action::kSwimDown).down);
	}

	void LetGo()
	{
		Now gone[kActions];
		Read(false, gone);
		Water::SwimKeys(false, false);
	}

	namespace
	{
		std::mutex g_captureLock;
		Capture::State g_capture{ Capture::State::kOff };
		bool g_capturePad{ false };
		bool g_captureQuiet{ false };
		int g_captured{ 0 };
		Clock::time_point g_captureAt{}, g_captureDrawn{};
		std::array<bool, 256> g_vkWas{};

		int CodeOfVk(int a_vk)
		{
			switch (a_vk) {
			case VK_LBUTTON: return 256;
			case VK_RBUTTON: return 257;
			case VK_MBUTTON: return 258;
			case VK_XBUTTON1: return 259;
			case VK_XBUTTON2: return 260;
			case VK_LSHIFT: return 0x2A;
			case VK_RSHIFT: return 0x36;
			case VK_LCONTROL: return 0x1D;
			case VK_RCONTROL: return 0x9D;
			case VK_LMENU: return 0x38;
			case VK_RMENU: return 0xB8;
			case VK_UP: return 0xC8;
			case VK_DOWN: return 0xD0;
			case VK_LEFT: return 0xCB;
			case VK_RIGHT: return 0xCD;
			case VK_HOME: return 0xC7;
			case VK_END: return 0xCF;
			case VK_PRIOR: return 0xC9;
			case VK_NEXT: return 0xD1;
			case VK_INSERT: return 0xD2;
			case VK_DELETE: return 0xD3;
			case VK_DIVIDE: return 0xB5;
			case VK_NUMLOCK: return 0x45;
			case VK_LWIN: return 0xDB;
			case VK_RWIN: return 0xDC;
			case VK_APPS: return 0xDD;
			case VK_SHIFT:
			case VK_CONTROL:
			case VK_MENU:
			case VK_PAUSE:
			case VK_SNAPSHOT: return 0;
			default: {
				const auto scan = ::MapVirtualKeyW(static_cast<UINT>(a_vk), MAPVK_VK_TO_VSC);
				return scan > 0 && scan < 0x80 ? static_cast<int>(scan) : 0;
			}
			}
		}

		void Take(int a_code, const char* a_from)
		{
			if (g_capture != Capture::State::kWaiting || !g_captureQuiet || !a_code) return;
			if (a_code != 1 && Keys::IsPadCode(a_code) != g_capturePad) return;
			g_captured = a_code;
			g_captureAt = Clock::now();
			g_capture = a_code == 1 ? Capture::State::kCancelled : Capture::State::kTaken;
			logger::info("F1 key field: code {} taken from {}", a_code, a_from);
		}

		void NoteForCapture(const RE::ButtonEvent& a_ev, const char* a_from)
		{
			if (!a_ev.IsDown()) return;
			const std::scoped_lock lock(g_captureLock);
			Take(Keys::KeyCode(a_ev), a_from);
		}

		bool __stdcall FrameworkInput(RE::InputEvent* a_ev)
		{
			for (auto* ev = a_ev; ev; ev = ev->next) {
				if (const auto* button = ev->AsButtonEvent()) NoteForCapture(*button, "the menu framework");
			}
			return false;
		}
	}

	namespace Capture
	{
		void Begin(bool a_pad)
		{
			static bool s_asked = false;
			if (!std::exchange(s_asked, true)) {
				const auto mod = ::GetModuleHandleW(L"SKSEMenuFramework.dll");
				if (auto* add = mod ? reinterpret_cast<std::int64_t (*)(bool(__stdcall*)(RE::InputEvent*))>(::GetProcAddress(mod, "RegisterInpoutEvent")) : nullptr) add(&FrameworkInput);
			}
			const std::scoped_lock lock(g_captureLock);
			g_capture = State::kWaiting;
			g_capturePad = a_pad;
			g_captureQuiet = false;
			g_captured = 0;
			g_captureAt = g_captureDrawn = Clock::now();
			g_vkWas.fill(true);
		}

		void Stop()
		{
			const std::scoped_lock lock(g_captureLock);
			g_capture = State::kOff;
		}

		State Poll(int& a_code)
		{
			const std::scoped_lock lock(g_captureLock);
			const auto now = Clock::now();
			const bool closed = now - std::exchange(g_captureDrawn, now) > std::chrono::milliseconds(500);
			if (closed && g_capture != State::kOff) g_capture = State::kCancelled;
			if (g_capture == State::kWaiting) {
				DWORD front = 0;
				::GetWindowThreadProcessId(::GetForegroundWindow(), &front);
				const bool ours = front == ::GetCurrentProcessId();
				bool any = false;
				for (int vk = 1; vk < 256; ++vk) {
					const bool down = ours && (::GetAsyncKeyState(vk) & 0x8000) != 0;
					const bool fresh = down && !g_vkWas[vk];
					g_vkWas[vk] = down;
					any |= down;
					if (fresh) Take(vk == VK_ESCAPE ? 1 : CodeOfVk(vk), "the keyboard state");
				}

				if (now - g_captureAt > std::chrono::milliseconds(any ? 1000 : 150)) g_captureQuiet = true;
			}

			if (g_capture == State::kTaken && now - g_captureAt < std::chrono::milliseconds(120)) return State::kWaiting;
			const auto state = g_capture;
			a_code = g_captured;
			if (state == State::kTaken || state == State::kCancelled) g_capture = State::kOff;
			return state;
		}
	}
}
