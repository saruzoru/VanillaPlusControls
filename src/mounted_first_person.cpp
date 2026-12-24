// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "mounted_first_person.h"

#include "beast_arms_skin.h"
#include "config.h"
#include "mounted_arms.h"
#include "mounted_casting.h"
#include "mounted_change_core.h"
#include "mounted_hood_palette.h"
#include "mounted_view_core.h"
#include "offsets.h"
#include "tdm_builtin.h"

#include <numbers>

namespace VPC::MountedFirstPerson
{
	namespace
	{
		using namespace MountedView;
		namespace Bones = BeastArms::Model;

		constexpr REL::VariantID kRenderPlayerView{ 35560, 36559, 0 };
		constexpr REL::VariantID kShadowMaps{ 100415, 107133, 0 };

		struct SmoothCamInterface
		{
			virtual std::uint32_t GetInterfaceVersion() const noexcept = 0;
			virtual std::uint8_t RequestCameraControl(SKSE::PluginHandle) noexcept = 0;
			virtual std::uint8_t RequestCrosshairControl(SKSE::PluginHandle, bool) noexcept = 0;
			virtual std::uint8_t RequestStealthMeterControl(SKSE::PluginHandle, bool) noexcept = 0;
			virtual SKSE::PluginHandle GetCameraOwner() const noexcept = 0;
			virtual SKSE::PluginHandle GetCrosshairOwner() const noexcept = 0;
			virtual SKSE::PluginHandle GetStealthMeterOwner() const noexcept = 0;
			virtual std::uint8_t ReleaseCameraControl(SKSE::PluginHandle) noexcept = 0;
			virtual std::uint8_t ReleaseCrosshairControl(SKSE::PluginHandle) noexcept = 0;
		};
		struct SmoothCamRequest
		{
			std::uint8_t version{ 2 };
			void* instance{ nullptr };
		};
		struct SmoothCamMessage
		{
			std::uint32_t type{ 0x9007CA50 };
			bool outbound{ false };
			SmoothCamRequest* payload{ nullptr };
		};
		static_assert(sizeof(SmoothCamRequest) == 0x10 && sizeof(SmoothCamMessage) == 0x10);

		constexpr int kNeckPart = 20;
		constexpr std::string_view kNeckLine[]{ "HorseSpine4", "HorseNeck1", "HorseNeck2", "HorseNeck3", "HorseNeck4", "HorseScull" };
		constexpr int kNeckBones = static_cast<int>(std::size(kNeckLine));
		constexpr std::uint32_t kNotDrawn = 0xFFFFFFFFu;
		struct Changed
		{
			struct Bone
			{
				std::uint32_t index{ 0 };
				int part{ 0 };
			};
			RE::NiPointer<RE::NiSkinInstance> skin;
			RE::NiPointer<RE::BSGeometry> mesh;
			const void* pointers{ nullptr };
			const void* parent{ nullptr };
			std::uint64_t hangs{ 0 };
			std::vector<Bone> bones;
			int jaw{ -1 };
			std::vector<std::uint32_t> line;
			std::vector<std::uint32_t> used;
			std::vector<int> part;
			std::vector<const RE::NiTransform*> was;
			std::vector<RE::NiTransform> own;
			std::uint32_t frame{ kNotDrawn };
			std::uint32_t before{ kNotDrawn };
			bool in{ false }, whole{ false };
			bool head{ false }, arms{ false };
		};
		struct Rigid
		{
			RE::NiPointer<RE::NiAVObject> object;
			RE::NiTransform was{}, before{};
			bool in{ false };
		};

		struct Piece
		{
			RE::NiPointer<RE::NiAVObject> object;
			bool worn{ false };
			bool was{ false };
			bool away{ false };
			bool set{ false };
		};
		struct Parts
		{
			std::vector<Piece> pieces;
			std::vector<Changed> skins;
			std::vector<Rigid> rigid;
		};

		struct Seen
		{
			RE::NiPoint3 at{}, by{};
			float yaw{ 0.0f }, pitch{ 0.0f };
			std::uint64_t tick{ 0 };

			bool Fresh() const { return tick != 0 && ::GetTickCount64() - tick < 300; }
			void Take(const RE::NiPoint3& p, float y, float up, float dt)
			{
				const auto now = ::GetTickCount64();
				by = tick != 0 && now - tick < 100 && dt > 0.001f ? (p - at) / dt : RE::NiPoint3{};
				at = p;
				yaw = y;
				pitch = up;
				tick = now;
			}
		};
		enum class Leaving : std::uint8_t { kNo, kHeld, kOnFoot };

		struct State
		{
			bool want{ false };
			bool view{ false };
			float in{ 0.0f };
			bool seated{ false };
			bool changed{ false };
			bool footSeen{ false }, footFirst{ false };
			bool lastView{ false };
			int after{ 0 };
			float afterTime{ 0.0f };
			bool shot{ false };
			bool tween{ false };
			std::uint64_t cutAt{ 0 };
			bool cutLoading{ false };
			std::uint64_t keyAt{ 0 };
			bool keyDone{ false };

			RE::NiPointer<RE::NiAVObject> root, head, mount;
			EyeFilter filter;
			V3 beforeSwing{};
			float swing{ 0.0f };
			Follow slope, away;
			float bob{ 0.35f }, scale{ 1.0f };
			float yaw{ 0.0f }, pitch{ 0.0f }, slip{ 0.0f }, relBefore{ 0.0f };
			float tilt{ 0.0f }, tiltFrom{ 0.0f };
			bool turnedOver{ false }, held{ false };
			RE::NiPoint3 base{}, eye{}, set{};

			Parts parts;
			Parts whole;
			RE::NiTransform neck{};
			RE::NiTransform point{};
			const void* piecesOf{ nullptr };
			const void* piecesOfMount{ nullptr };
			const void* wholeOf{ nullptr };
			int piecesAge{ 0 }, wholeAge{ 0 };
			std::uint64_t mark{ 0 };
			bool hidden{ false }, gone{ false };
			bool rendered{ false };
			int pictures{ 0 }, armed{ 0 };

			bool decided{ false };
			bool keep{ false };
			bool entering{ false };
			float changing{ 0.0f };
			Glide glide;
			V3 rawBefore{};
			Seen foot, shown;
			float footEye{ 118.0f };
			Leaving leaving{ Leaving::kNo };
			float leftFor{ 0.0f };
			RE::NiPoint3 footBase{};
			bool footGuess{ false };
			RE::NiPointer<RE::NiAVObject> camera, arms;
			RE::NiTransform cameraWas{}, armsWas{};

			SmoothCamInterface* smoothCam{ nullptr };
			bool camHeld{ false }, crosshairHeld{ false };
			bool hideMouthEyes{ false }, talkCamera{ false };
			const char* aside{ nullptr };
			int others{ 0 };
			int apart{ 0 };
			bool ready{ false };

			int logs{ 0 }, shots{ 0 };
			RE::NiPoint3 lastLocal{};
			bool lastValid{ false };
			float most{ 0.0f }, mostRaw{ 0.0f }, time{ 0.0f }, mostGap{ 0.0f };
			RE::NiPoint3 lastRaw{};
		};
		State& S()
		{
			static State* s = new State;
			return *s;
		}

		std::atomic<float> g_poseYaw{ 0.0f }, g_posePitch{ 0.0f }, g_poseIn{ 0.0f };
		std::atomic_bool g_poseMelee{ false };
		std::atomic<std::uint32_t> g_poseTick{ 0 };

		using FnUpdate = void (*)(RE::HorseCameraState*, RE::BSTSmartPointer<RE::TESCameraState>&);
		using FnLook = void (*)(RE::HorseCameraState*, const RE::NiPoint2&);
		using FnButton = void (*)(RE::PlayerInputHandler*, RE::ButtonEvent*, RE::PlayerControlsData*);
		using FnLaunch = bool (*)(RE::PlayerCharacter*, RE::NiAVObject*, float&, float&, RE::NiPoint3&);
		using FnDraw = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
		FnUpdate g_origUpdate{ nullptr };
		FnLook g_origLook{ nullptr };
		FnButton g_origButton{ nullptr };
		FnLaunch g_origLaunch{ nullptr };
		FnDraw g_origDraw{ nullptr };
		FnDraw g_origShadow{ nullptr };

		bool Finite(const RE::NiPoint3& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
		RE::NiPoint3 ToNi(const V3& v) { return { v.x, v.y, v.z }; }
		float Blend(const State& s) { return Smooth01(s.in); }
		bool Logs(State& s) { return GetConfig().logDiagnostics && s.logs++ < 200; }
		std::string ArmsSeen(const State& s) { return s.pictures ? std::format(", arms drawn in {} of {} pictures", s.armed, s.pictures) : std::string(); }

		bool Enabled(const State& s)
		{
			const auto& cfg = GetConfig();
			return cfg.enabled && cfg.mountedFirstPerson && s.ready && !s.aside;
		}

		bool Loading()
		{
			auto* ui = RE::UI::GetSingleton();
			return ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		}

		RE::HorseCameraState* HorseState()
		{
			auto* cam = RE::PlayerCamera::GetSingleton();
			auto* st = cam ? cam->currentState.get() : nullptr;
			return st && st->id == RE::CameraState::kMount ? static_cast<RE::HorseCameraState*>(st) : nullptr;
		}

		void OnSmoothCamMessage(SKSE::MessagingInterface::Message* msg)
		{
			if (!msg || msg->type != 0 || msg->dataLen != sizeof(SmoothCamMessage) || !msg->data) return;
			const auto* reply = static_cast<const std::uint8_t*>(msg->data);
			if (reply[0] != 1) return;
			const auto* box = *reinterpret_cast<void* const* const*>(reply + 8);
			if (!box || !*box) return;
			auto& s = S();
			if (!s.smoothCam) logger::info("Mounted first person: SmoothCam's interface found");
			s.smoothCam = static_cast<SmoothCamInterface*>(*box);
		}

		void HoldSmoothCam(State& s, bool hold)
		{
			if (!s.smoothCam || (s.camHeld == hold && s.crosshairHeld == hold)) return;
			const auto me = SKSE::GetPluginHandle();
			const auto taken = [](std::uint8_t r) { return r == 0 || r == 3; };
			if (hold) {
				if (!s.camHeld) s.camHeld = taken(s.smoothCam->RequestCameraControl(me));
				if (!s.crosshairHeld) s.crosshairHeld = taken(s.smoothCam->RequestCrosshairControl(me, true));
				static bool s_logged = false;
				if (!s_logged) {
					s_logged = true;
					logger::info("Mounted first person: SmoothCam pauses (camera {}, crosshair {})", s.camHeld, s.crosshairHeld);
				}
			} else {
				if (s.camHeld) s.smoothCam->ReleaseCameraControl(me);
				if (s.crosshairHeld) s.smoothCam->ReleaseCrosshairControl(me);
				s.camHeld = s.crosshairHeld = false;
			}
		}

		void Drop(State& s, const char* why)
		{
			if (s.in > 0.0f && Logs(s)) {
				logger::info("Mounted first person: out at once ({}); {:.1f} s, eye at most {:.0f} units/s over the horse (head {:.0f}), at most {:.1f} from the head{}", why,
					s.time, s.most, s.mostRaw, s.mostGap, ArmsSeen(s));
			}
			s.pictures = s.armed = 0;
			s.cutAt = 0;
			s.in = 0.0f;
			s.view = s.shot = s.tween = false;
			s.filter = {};
			s.swing = 0.0f;
			s.slope = s.away = {};
			s.slip = s.tilt = s.tiltFrom = 0.0f;
			s.turnedOver = s.held = false;
			s.lastValid = false;
			s.most = s.mostRaw = s.time = s.mostGap = 0.0f;
			s.root = nullptr;
			s.head = nullptr;
			s.mount = nullptr;
			if (s.leaving == Leaving::kNo) s.glide = {};
			s.changing = 0.0f;
			s.entering = false;
			HoldSmoothCam(s, false);
			g_poseIn.store(0.0f);
		}

		void Cut(State& s, const char* why, bool loading)
		{
			const bool full = s.view && s.in >= 1.0f;
			Drop(s, why);
			if (!full) return;
			s.cutAt = ::GetTickCount64();
			s.cutLoading = loading;
		}

		void EndRide(State& s)
		{
			s.cutAt = 0;
			if (Enabled(s) && s.seated && (s.changed || (s.want && GetConfig().keepFirstPerson))) {
				s.after = s.want ? 1 : 2;
				s.afterTime = 0.0f;
			}
			s.seated = s.changed = s.want = s.decided = s.keep = false;
			s.parts = {};
			s.piecesOf = nullptr;
			MountedArms::Forget();
		}

		void Decide(State& s)
		{
			if (std::exchange(s.decided, true) || !GetConfig().keepFirstPerson || !s.footSeen) return;
			const char* no = nullptr;
			if (!s.foot.Fresh()) no = s.footFirst ? "the last picture was not in first person" : "he was in third person";
			else if (s.in > 0.0f) no = "the view is on its way";
			else if (s.foot.at.GetDistance(s.head->world.translate) > 600.0f) no = "too far from the horse";
			if (no) {
				if (Logs(s)) logger::info("Mounted first person: first person is not kept while he gets on ({})", no);
				return;
			}
			s.keep = s.entering = s.want = s.lastView = true;
			s.changed = false;
		}

		const char* Obstacle(State& s, RE::PlayerCharacter* pc, RE::HorseCameraState* st, bool& off)
		{
			off = false;
			if (!Enabled(s)) return "off";
			RE::NiPointer<RE::Actor> mount;
			if (!pc->GetMount(mount) || !mount || mount->IsDragon()) return "no horse";
			const bool keep = GetConfig().keepFirstPerson;
			if (pc->IsDead() || (mount->IsDead() && !(keep && s.want))) return "death";
			if (pc->IsInKillMove()) return "kill move";
			if (st->toggleAnimCam && st->animatedBoneName.c_str() && st->animatedBoneName.c_str()[0]) return "animated camera";
			if (auto* ui = RE::UI::GetSingleton(); s.talkCamera && ui && ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME)) return "Alternate Conversation Camera";
			auto* root = pc->Get3D(false);
			auto* ride = mount->Get3D(false);
			static const RE::BSFixedString* s_head = new RE::BSFixedString("NPC Head [Head]");
			auto* head = root ? root->GetObjectByName(*s_head) : nullptr;
			if (!head || !ride) return "no skeleton";
			s.root.reset(root);
			s.head.reset(head);
			s.mount.reset(ride);
			s.scale = std::clamp(head->world.scale, 0.3f, 3.0f);
			const auto* actor = pc->AsActorState();
			const auto sit = actor ? actor->GetSitSleepState() : RE::SIT_SLEEP_STATE::kNormal;
			if (sit == RE::SIT_SLEEP_STATE::kIsSitting) {
				if (!s.seated) {
					s.seated = true;
					if (!s.keep) {
						s.changed = false;
						s.want = s.footSeen ? s.footFirst && (keep || GetConfig().mountedStartFirstPerson) : s.lastView;
					}
					s.lastView = s.want;
					if (Logs(s)) logger::info("Mounted first person: ride begins in {} person ({})", s.want ? "first" : "third", !s.footSeen ? "as before the load" : s.footFirst ? "first person on foot" : "third person on foot");
				}
				return s.want ? nullptr : "third person";
			}
			off = s.seated;
			if (!s.seated) {
				Decide(s);
				return !s.keep ? "mounting" : s.want ? nullptr : "third person";
			}
			return s.want && (s.changed || s.footFirst || keep) ? nullptr : "getting off";
		}

		void Toggle(State& s, bool first, const char* by)
		{
			if (s.want == first) return;
			s.cutAt = 0;
			s.want = s.lastView = first;
			s.changed = true;
			if (Logs(s)) logger::info("Mounted first person: {} person by {}", first ? "first" : "third", by);
		}

		struct Frame
		{
			RE::NiPoint3 at{};
			float sine{ 0.0f }, cosine{ 1.0f };
			float slope{ 0.0f }, size{ 1.0f };
			bool apart{ false };

			V3 In(const RE::NiPoint3& p) const
			{
				const auto d = p - at;
				return { d.x * cosine - d.y * sine, d.x * sine + d.y * cosine, d.z };
			}
			RE::NiPoint3 Out(const V3& v) const { return { at.x + v.x * cosine + v.y * sine, at.y - v.x * sine + v.y * cosine, at.z + v.z }; }
			V3 Own(const RE::NiPoint3& p) const { return Rot(Up(-slope), In(p)); }
		};
		bool HorseFrame(const State& s, Frame& f, float& heading)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			RE::NiPointer<RE::Actor> mount;
			if (!s.mount || !s.head || !pc || !pc->GetMount(mount) || !mount || mount->Get3D(false) != s.mount.get()) return false;
			const auto& turn = s.mount->world.rotate.entry;
			heading = std::hypot(turn[0][1], turn[1][1]) > 0.1f ? std::atan2(turn[0][1], turn[1][1]) : mount->GetAngleZ();
			f.at = s.mount->world.translate;
			f.sine = std::sin(heading);
			f.cosine = std::cos(heading);
			f.slope = std::asin(std::clamp(turn[2][1], -1.0f, 1.0f));
			f.size = std::clamp(s.mount->world.scale, 0.3f, 3.0f);
			f.apart = !(f.at.GetDistance(s.head->world.translate) < 600.0f);
			return Finite(f.at) && std::isfinite(heading + f.slope) && Finite(s.head->world.translate);
		}

		V3 Carried(const State& s, const Frame& f, const V3& head)
		{
			const float sits = 1.0f - Smooth01(s.changing);
			const float ground = Ground(s.slope.at.x, f.slope);
			return Add(MountedView::Lerp(Rot(Up(ground), head), OnSlope(head, ground, f.size), sits), Scale(s.away.at, sits));
		}
		RE::NiPoint3 EyeAt(const State& s, const Frame& f, const V3& head)
		{
			const auto eye = f.Out(Add(Carried(s, f, head), s.glide.off)) + ToNi(Scale(EyeOffset(s.yaw, s.pitch), s.scale));
			if (s.changing <= 0.0f || !s.mount) return eye;
			const V3 at = f.In(eye);
			return f.Out(MountedView::Lerp(at, Scale(ClearOfHorse(Scale(at, 1.0f / f.size)), f.size), Smooth01(s.changing)));
		}

		bool NeckLine(const State& s, const Frame& f, V3 (&out)[kNeckBones]);

		RE::NiMatrix3 Turn(float yaw, float pitch)
		{
			const float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
			RE::NiMatrix3 turn{};
			turn.entry[0][0] = cy, turn.entry[1][0] = -sy, turn.entry[2][0] = 0.0f;
			turn.entry[0][1] = sy * cp, turn.entry[1][1] = cy * cp, turn.entry[2][1] = sp;
			turn.entry[0][2] = -sy * sp, turn.entry[1][2] = -cy * sp, turn.entry[2][2] = cp;
			return turn;
		}

		void PutAt(RE::NiAVObject* o, const RE::NiPoint3& at, const RE::NiMatrix3& turn)
		{
			if (auto* parent = o->parent) {
				const auto back = parent->world.rotate.Transpose();
				const float scale = std::abs(parent->world.scale) > 1e-4f ? parent->world.scale : 1.0f;
				o->local.translate = back * (at - parent->world.translate) / scale;
				o->local.rotate = back * turn;
			} else {
				o->local.translate = at;
				o->local.rotate = turn;
			}
			RE::NiUpdateData ud{};
			o->Update(ud);
		}

		void Place(State& s, RE::NiNode* root, const RE::NiPoint3& shake)
		{
			const float u = Blend(s);
			RE::NiPoint3 to = s.base + (s.eye - s.base) * u;
			to.z += 18.0f * s.scale * std::sin(std::numbers::pi_v<float> * u);
			to += shake;
			const auto turn = Turn(s.yaw, s.pitch);
			const auto write = [&](const RE::NiPoint3& at) { PutAt(root, at, turn); };
			write(to);

			if (auto* cam = RE::Main::WorldRootCamera(); cam && u > 0.0f) {
				const auto off = cam->world.translate - root->world.translate;
				const float l = off.Length();
				if (std::isfinite(l) && l > 0.5f && l < 2000.0f) write(to - off * u);
			}
			s.set = root->world.translate;
		}

		float IniFloat(const char* name, float fallback)
		{
			auto* ini = RE::INISettingCollection::GetSingleton();
			auto* v = ini ? ini->GetSetting(name) : nullptr;
			const float f = v ? v->GetFloat() : fallback;
			return std::isfinite(f) ? f : fallback;
		}

		void CollectPieces(State& s, RE::PlayerCharacter* pc);

		void HookedUpdate(RE::HorseCameraState* self, RE::BSTSmartPointer<RE::TESCameraState>& next)
		{
			auto& s = S();
			s.shot = false;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* cam = static_cast<RE::PlayerCamera*>(self->camera);
			const bool loading = Loading();
			if (loading && s.in > 0.0f) Cut(s, "loading screen", true);
			if (!pc || !cam || loading || (s.in <= 0.0f && !Enabled(s))) {
				g_origUpdate(self, next);
				return;
			}
			const float dt = std::clamp(RE::GetSecondsSinceLastFrame(), 0.0f, 0.1f);
			bool gettingOff = false;
			const char* no = Obstacle(s, pc, self, gettingOff);
			const bool view = !no;
			const bool entering = view && s.entering;
			const bool again = view && !entering && s.in <= 0.0f && s.cutAt != 0 && (s.cutLoading || ::GetTickCount64() - s.cutAt < 1000);
			if (view) s.cutAt = 0;
			if (view != s.view) {
				if (Logs(s)) {
					if (view) logger::info("Mounted first person: in, zoom {:.2f}, near plane {:.0f}, field of view {:.0f}", self->currentZoomOffset, IniFloat("fNearDistance:Display", 15.0f), cam->GetRuntimeData2().worldFOV);
					else logger::info("Mounted first person: out ({}); {:.1f} s, eye at most {:.0f} units/s over the horse (head {:.0f}), at most {:.1f} from the head{}", no, s.time, s.most, s.mostRaw, s.mostGap, ArmsSeen(s));
				}
				s.pictures = s.armed = 0;
				s.most = s.mostRaw = s.time = s.mostGap = 0.0f;
				s.view = view;
				s.turnedOver = true;
				if (s.in <= 0.0f && cam->cameraRoot) s.pitch = std::asin(std::clamp(cam->cameraRoot->world.rotate.entry[2][1], -1.0f, 1.0f));
			}
			const bool wasFull = s.in >= 1.0f, wasIn = s.in > 0.0f;
			s.in = entering || again ? 1.0f : std::clamp(s.in + (view ? dt / 0.40f : -dt / 0.35f), 0.0f, 1.0f);
			if (entering || again) {
				s.turnedOver = false;
				s.tilt = s.tiltFrom = s.slip = 0.0f;
			}
			{
				const auto* actor = pc->AsActorState();
				const bool sits = actor && actor->GetSitSleepState() == RE::SIT_SLEEP_STATE::kIsSitting;
				const bool changing = view && !sits && GetConfig().keepFirstPerson;
				s.changing = entering ? 1.0f : std::clamp(s.changing + (changing ? dt / 0.15f : -dt / 0.40f), 0.0f, 1.0f);
				s.glide.Step(dt);
			}
			const bool full = s.in >= 1.0f;
			if (view && !wasIn) {
				s.parts.pieces.clear();
				CollectPieces(s, pc);
				s.piecesAge = 20;
			}
			HoldSmoothCam(s, full && view);
			if (s.in <= 0.0f) {
				if (wasFull) self->posOffsetActual = self->posOffsetExpected;
				if (s.filter.valid) Drop(s, "third person");
				g_origUpdate(self, next);
				return;
			}
			const float want = GetConfig().cameraMovement ? std::clamp(GetConfig().mountedViewBob * 0.01f, 0.0f, 1.0f) : 0.0f;
			s.bob += ((gettingOff && !GetConfig().keepFirstPerson ? 1.0f : want) - s.bob) * (1.0f - std::exp(-dt / 0.15f));

			if (full) {
				const float least = IniFloat("fVanityModeMinDist:Camera", 155.0f), most = IniFloat("fVanityModeMaxDist:Camera", 600.0f);
				self->posOffsetActual = { 0.0f, least + (most - least) * self->currentZoomOffset + self->pitchZoomOffset, 90.0f };
			} else if (wasFull) {
				self->posOffsetActual = self->posOffsetExpected;
			}
			g_origUpdate(self, next);
			if (full) self->posOffsetActual = {};
			auto* root = cam->cameraRoot.get();
			if (cam->currentState.get() != self || !root) return;

			Frame f;
			float heading = 0.0f;
			const auto& w = root->world.rotate;
			const V3 look{ w.entry[0][1], w.entry[1][1], w.entry[2][1] };
			const bool placed = HorseFrame(s, f, heading);
			if (placed) s.apart = f.apart ? s.apart + 1 : 0;
			if (!placed || s.apart > 10 || (f.apart && !s.filter.valid) || !std::isfinite(look.x + look.y + look.z) || !Finite(root->world.translate) || Len(look) < 0.5f) {
				Cut(s, "no place for the eye", false);
				return;
			}

			const float rel = WrapPi(self->freeRotation.x);
			constexpr float kQuarter = 90.0f * kDeg;
			const bool held = std::abs(std::abs(rel) - kQuarter) < 0.002f;
			if (held && !s.held && std::abs(s.relBefore) > kQuarter + 0.01f && rel * s.relBefore > 0.0f) s.slip += s.relBefore - rel;
			s.held = held;
			s.relBefore = rel;
			s.slip *= std::exp(-dt * 5.0f);
			if (std::hypot(look.x, look.y) > 0.02f) s.yaw = WrapPi(std::atan2(look.x, look.y) + s.slip);
			else s.yaw = WrapPi(s.yaw - s.glide.yaw);
			const float up = std::asin(std::clamp(look.z / Len(look), -1.0f, 1.0f)), share = s.view ? 1.0f - Blend(s) : Blend(s);
			if (s.turnedOver) {
				s.tilt = s.pitch - up;
				s.tiltFrom = std::max(share, 0.05f);
				s.turnedOver = false;
			}
			s.pitch = up + (s.tiltFrom > 0.0f ? s.tilt * std::min(1.0f, share / s.tiltFrom) : 0.0f);
			if (entering) s.glide.Begin({}, {}, s.foot.yaw - s.yaw, s.foot.pitch - s.pitch, 3.5f);
			s.yaw = WrapPi(s.yaw + s.glide.yaw);
			s.pitch = std::clamp(s.pitch + s.glide.pitch, -1.5f, 1.5f);
			s.base = root->world.translate;
			if (!s.slope.valid) s.slope.Step({ f.slope, 0.0f, 0.0f }, 6.0f, 0.0f);
			s.eye = entering ? s.foot.at : EyeAt(s, f, s.filter.valid ? s.filter.out : f.Own(s.head->world.translate));
			Place(s, root, {});
			self->translation = s.set;
			s.shot = true;
			if (std::exchange(s.tween, false)) {
				s.piecesAge = 20;
				if (Logs(s)) logger::info("Mounted first person: back from the menu at the rider's eye");
			}

			g_poseYaw.store(WrapPi(s.yaw - heading));
			g_posePitch.store(s.pitch);
			g_poseIn.store(Blend(s));
			g_poseTick.store(::GetTickCount());

			if (const auto faded = cam->GetRuntimeData().objectFadeHandle; faded && full) {
				if (const auto who = RE::TESObjectREFR::LookupByHandle(faded); who.get() == pc) {
					RE::NiPoint3 above = s.eye + RE::NiPoint3{ 0.0f, 0.0f, 60.0f };
					cam->CheckCameraCollision(above, false);
				}
			}
		}

		void HookedLook(RE::HorseCameraState* self, const RE::NiPoint2& input)
		{
			auto& s = S();
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!s.view || !pc) {
				g_origLook(self, input);
				return;
			}
			const float before = WrapPi(self->freeRotation.x);
			g_origLook(self, input);

			constexpr float kMost = kLookSide * kDeg, kSoft = kSideSoft * kDeg;
			float turn = WrapPi(self->freeRotation.x - before);
			if (turn * before > 0.0f) turn *= 1.0f - 0.85f * Smooth01((std::abs(before) - kSoft) / (kMost - kSoft));
			float to = before + turn;
			if (std::abs(to) > kMost) {
				const float back = 360.0f * kDeg * std::clamp(RE::GetSecondsSinceLastFrame(), 0.0f, 0.1f);
				to = std::copysign(std::max(kMost, std::min(std::abs(to), std::abs(before)) - back), before);
			}
			self->freeRotation.x = s.relBefore = to;

			const float up = -pc->GetAngleX();
			const float held = std::clamp(up, -kLookDown * kDeg, kLookUp * kDeg);
			if (!std::isfinite(up)) return;
			if (std::abs(held - up) > 1e-4f) pc->SetLooking(-held);
			self->freeRotation.y = held;
			self->pitchZoomOffset = 0.0f;
		}

		void ViewKey(State& s, RE::HorseCameraState* st, RE::ButtonEvent* ev, RE::PlayerControlsData* data, bool may)
		{
			const float held = ev->HeldDuration(), hold = TDMBuiltin::HoldForView(ev);
			const auto now = ::GetTickCount64();
			if (ev->IsDown()) {
				s.keyAt = now;
				s.keyDone = false;
			}

			const bool ours = s.keyAt != 0 && std::abs(static_cast<float>(now - s.keyAt) * 0.001f - held) < 0.4f;
			const bool up = ev->Value() == 0.0f && held >= 0.0f;
			const bool first = !s.want;
			if (may && ours && !s.keyDone && (up ? held < (hold > 0.0f ? hold : IniFloat("f1st3rdSwitchDelay:Camera", 0.25f)) : hold > 0.0f && held >= hold)) {
				s.keyDone = true;
				Toggle(s, first, up ? "the view key" : "holding R3");
			}
			const auto look = st->freeRotation;
			g_origButton(static_cast<RE::PlayerInputHandler*>(st), ev, data);
			if (!up) return;
			if (ours && s.keyDone) {
				st->freeRotation = look;
			} else if (s.in > 0.0f) {
				s.slip += WrapPi(look.x - st->freeRotation.x);
				s.relBefore = WrapPi(st->freeRotation.x);
				st->freeRotation.y = look.y;
			}
			s.keyAt = 0;
			s.keyDone = false;
		}

		void HookedButton(RE::PlayerInputHandler* handler, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			auto& s = S();
			auto* st = HorseState();
			auto* ue = RE::UserEvents::GetSingleton();
			auto* map = RE::ControlMap::GetSingleton();
			if (st && ev && ue && map && Enabled(s) && static_cast<RE::PlayerInputHandler*>(st) == handler) {
				const auto& name = ev->QUserEvent();
				const auto* controls = RE::PlayerControls::GetSingleton();
				const bool may = (s.seated || s.keep) && map->IsPOVSwitchControlsEnabled() && controls && !controls->data.povScriptMode && !controls->data.povBeastMode;
				if (name == ue->togglePOV) {
					ViewKey(s, st, ev, data, may);
					return;
				}
				if (TDMBuiltin::LockTakesWheel(ev)) return;
				if (!may) {
				} else if (name == ue->zoomIn) {
					if (s.want) return;

					if (ev->IsDown() && std::min(st->targetZoomOffset, st->currentZoomOffset) <= IniFloat("fMinCurrentZoom:Camera", -0.2f) + 0.02f) {
						Toggle(s, true, "zooming in");
						return;
					}
				} else if (name == ue->zoomOut && s.want) {
					if (ev->IsDown()) Toggle(s, false, "zooming out");
					return;
				}
			}
			g_origButton(handler, ev, data);
		}

		bool OfTriangles(RE::BSGeometry* g)
		{
			const auto type = g->GetType().get();
			return type >= RE::BSGeometry::Type::kTriShape && type <= RE::BSGeometry::Type::kMultiStreamInstanceTriShape;
		}

		void CollectPieces(State& s, RE::PlayerCharacter* pc)
		{
			auto& [pieces, skins, rigid] = s.parts;
			std::vector<Piece> known;
			known.swap(pieces);
			std::vector<Changed> before;
			before.swap(skins);
			rigid.clear();
			s.piecesOf = s.root.get();
			s.piecesOfMount = s.mount.get();
			s.piecesAge = 0;
			static const RE::BSFixedString* s_face = new RE::BSFixedString("BSFaceGenNiNodeSkinned");
			auto* face = s.root->GetObjectByName(*s_face);
			const bool headAway = face && face->GetAppCulled();
			const auto add = [&](RE::NiAVObject* o, bool worn) {
				if (!o || o == s.root.get()) return;
				for (auto& p : pieces) {
					if (p.object.get() == o) return;
				}
				Piece piece{ RE::NiPointer<RE::NiAVObject>(o), worn };
				const auto old = std::ranges::find(known, o, [](const Piece& p) { return p.object.get(); });
				piece.away = old != known.end() ? old->away : o->GetAppCulled() && !headAway;
				pieces.push_back(std::move(piece));
			};
			add(face, true);
			if (const auto& biped = pc->GetBiped(false)) {
				constexpr std::uint32_t kSlots[]{ RE::BIPED_OBJECTS::kHead, RE::BIPED_OBJECTS::kHair, RE::BIPED_OBJECTS::kLongHair, RE::BIPED_OBJECTS::kCirclet,
					RE::BIPED_OBJECTS::kEars, RE::BIPED_OBJECTS::kModMouth };
				const auto ofHead = [&](std::uint32_t i) { return std::ranges::find(kSlots, i) != std::end(kSlots); };
				for (const auto i : kSlots) {
					auto* part = biped->objects[i].partClone.get();
					bool shared = false;
					for (std::uint32_t j = 0; part && !shared && j < RE::BIPED_OBJECTS::kTotal; ++j) shared = !ofHead(j) && biped->objects[j].partClone.get() == part;
					if (!shared) add(part, true);
				}
			}
			const auto underHead = [&](const RE::NiAVObject* o) {
				for (int i = 0; o && i < 64; ++i, o = o->parent) {
					if (o == s.head.get()) return true;
				}
				return false;
			};
			const auto ofHead = [&](const RE::NiAVObject* o) {
				if (underHead(o)) return true;
				for (int i = 0; o && i < 64; ++i, o = o->parent) {
					if (std::ranges::any_of(pieces, [&](const Piece& p) { return p.worn && p.object.get() == o; })) return true;
				}
				return false;
			};

			Bones::Trees trees;
			const auto bone = [&](const RE::NiSkinInstance* skin, std::uint32_t i) {
				const auto at = trees.Find(skin, i);
				if (at.node && underHead(at.node)) return kNeckPart;
				if (!at.node) {
					for (auto up = at; up && !up.node; up = Bones::Trees::Parent(up)) {
						if (Bones::Trees::Name(up) == "NPC Head [Head]"sv) return kNeckPart;
					}
				}
				return MountedArms::PartOf(at);
			};
			std::vector<RE::BSGeometry*> skinned, bridles;
			const auto look = [&](RE::BSGeometry* g, bool rider) {
				const bool head = rider && ofHead(g);
				const auto& skin = g->GetGeometryRuntimeData().skinInstance;
				const auto count = Bones::BoneCount(skin.get());
				if (!count || !skin->boneWorldTransforms) {
					if ((head || (rider && MountedArms::OnBack(g, s.root.get()))) && OfTriangles(g)) rigid.push_back({ RE::NiPointer<RE::NiAVObject>(g) });
					else if (head) add(g, false);
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (std::ranges::find(skins, skin, &Changed::skin) != skins.end()) return RE::BSVisit::BSVisitControl::kContinue;
				Changed c{};
				std::uint64_t hangs = 14695981039346656037ull;
				for (const RE::NiAVObject* o = g->parent; o && o != s.root.get() && o != s.mount.get(); o = o->parent) hangs = (hangs ^ reinterpret_cast<std::uintptr_t>(o)) * 1099511628211ull;
				const auto old = std::ranges::find(before, skin, &Changed::skin);
				if (old != before.end() && old->pointers == skin->boneWorldTransforms && old->parent == skin->rootParent && old->head == head && old->hangs == hangs) {
					c = std::move(*old);
					old->skin = nullptr;
				} else {
					c.skin = skin;
					c.pointers = skin->boneWorldTransforms;
					c.parent = skin->rootParent;
					c.hangs = hangs;
					c.head = head;
					if (rider) {
						std::uint32_t inHead = 0;
						for (std::uint32_t i = 0; i < count; ++i) {
							const int part = !skin->boneWorldTransforms[i] ? MountedArms::kNoPart : head ? kNeckPart : bone(skin.get(), i);
							inHead += part == kNeckPart;
							c.arms |= part >= 0 && part < 10;
							if (part != MountedArms::kNoPart) c.bones.push_back({ i, part });
						}
						c.whole = inHead == count;
					} else if (MountedArms::Bridle bridle; MountedArms::FindBridle(trees, skin.get(), bridle)) {
						c.jaw = bridle.jaw;
						for (int k = 0; k < MountedArms::kReinsParts; ++k) c.bones.push_back({ static_cast<std::uint32_t>(bridle.carrier[k]), MountedArms::kReinsPart + k });
					} else {
						for (const auto& name : kNeckLine) {
							for (std::uint32_t i = 0; i < count; ++i) {
								if (skin->boneWorldTransforms[i] && Bones::Trees::Name(trees.Find(skin.get(), i)) == name) {
									c.line.push_back(i);
									break;
								}
							}
						}
					}
				}
				c.mesh.reset(g);
				if (c.arms) skinned.push_back(g);
				if (!rider && !c.bones.empty()) bridles.push_back(g);
				skins.push_back(std::move(c));
				return RE::BSVisit::BSVisitControl::kContinue;
			};
			RE::BSVisit::TraverseScenegraphGeometries(s.root.get(), [&](RE::BSGeometry* g) { return look(g, true); });
			if (s.mount) RE::BSVisit::TraverseScenegraphGeometries(s.mount.get(), [&](RE::BSGeometry* g) { return look(g, false); });
			std::unordered_set<const RE::NiAVObject*> gone;
			for (const auto& r : rigid) gone.insert(r.object.get());
			for (const auto& p : pieces) gone.insert(p.object.get());
			MountedArms::Collect(s.root.get(), skinned, s.mount.get(), bridles, gone);
		}

		void CollectWhole(State& s, RE::NiAVObject* root)
		{
			auto& [pieces, skins, rigid] = s.whole;
			std::vector<Changed> before;
			before.swap(skins);
			pieces.clear();
			rigid.clear();
			s.wholeOf = root;
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
				const auto& skin = g->GetGeometryRuntimeData().skinInstance;
				const auto count = Bones::BoneCount(skin.get());
				if (!count || !skin->boneWorldTransforms) {
					if (OfTriangles(g)) rigid.push_back({ RE::NiPointer<RE::NiAVObject>(g) });
					else pieces.push_back({ RE::NiPointer<RE::NiAVObject>(g) });
				} else if (std::ranges::find(skins, skin, &Changed::skin) == skins.end()) {
					Changed c{};
					c.skin = skin;
					c.mesh.reset(g);
					c.pointers = skin->boneWorldTransforms;
					c.whole = true;
					const auto old = std::ranges::find(before, skin, &Changed::skin);
					c.frame = old != before.end() ? old->frame : skin->frameID;
					for (std::uint32_t i = 0; i < count; ++i) {
						if (skin->boneWorldTransforms[i]) c.bones.push_back({ i, kNeckPart });
					}
					skins.push_back(std::move(c));
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		bool Attached(const State& s, const RE::NiAVObject* o)
		{
			for (int i = 0; o && i < 64; ++i, o = o->parent) {
				if (o == s.root.get() || o == s.mount.get() || o == s.wholeOf) return true;
			}
			return false;
		}
		bool Culled(const RE::NiAVObject* o)
		{
			for (int i = 0; o && i < 64; ++i, o = o->parent) {
				if (o->GetAppCulled()) return true;
			}
			return false;
		}

		bool NeckLine(const State& s, const Frame& f, V3 (&out)[kNeckBones])
		{
			for (const auto& c : s.parts.skins) {
				const auto* skin = c.skin.get();
				if (c.line.size() != kNeckBones || !skin->boneWorldTransforms || skin->boneWorldTransforms != c.pointers || !Attached(s, c.mesh.get())) continue;
				bool fine = true;
				for (int i = 0; i < kNeckBones; ++i) {
					const auto* at = skin->boneWorldTransforms[c.line[i]];
					fine = fine && at && Finite(at->translate) && at->translate.GetDistance(f.at) < 400.0f * f.size;
					if (fine) out[i] = f.In(at->translate);
				}
				if (fine) return true;
			}
			return false;
		}

		std::uint64_t Mark(const State& s, RE::PlayerCharacter* pc)
		{
			std::uint64_t mark = 14695981039346656037ull;
			const auto add = [&](const void* p) { mark = (mark ^ reinterpret_cast<std::uintptr_t>(p)) * 1099511628211ull; };
			if (const auto& biped = pc->GetBiped(false)) {
				for (const auto& o : biped->objects) {
					add(o.partClone.get());
					add(o.partClone ? o.partClone->parent : nullptr);
				}
			}
			add(pc->GetFaceNodeSkinned());
			for (const auto& c : s.parts.skins) add(c.skin->boneWorldTransforms);
			return mark;
		}

		void Watch(State& s, RE::PlayerCharacter* pc, const RE::NiAVObject* root)
		{
			const auto* head = Enabled(s) && !s.view && s.in <= 0.0f && s.root && s.root.get() == pc->Get3D(false) ? s.head.get() : nullptr;
			const auto* face = head && !s.hideMouthEyes ? pc->GetFaceNodeSkinned() : nullptr;
			const bool inside = head && root->world.translate.GetDistance(head->world.translate + RE::NiPoint3{ 0.0f, 0.0f, 5.0f }) < 35.0f;
			s.others = inside && (head->world.scale < 0.2f || (face && face->GetAppCulled())) ? s.others + 1 : 0;
			if (s.others < 30) return;
			s.aside = "another first-person mod";
			logger::info("Mounted first person: another mod has the camera in his head on the horse, left to it until the game is started again");
		}

		void Again(RE::NiSkinInstance* skin)
		{
			const std::size_t size = std::min<std::size_t>(skin->allocatedSize, std::size_t{ skin->numMatrices } * 48);
			if (skin->boneMatrices && skin->prevBoneMatrices && size) std::memcpy(skin->boneMatrices, skin->prevBoneMatrices, size);
			skin->frameID = kNotDrawn;
		}
		bool Proof(const Changed& c) { return c.arms && GetConfig().logDiagnostics; }

		void DrawIn(State& s, Parts& parts, const RE::NiTransform& point)
		{
			for (auto& c : parts.skins) {
				if (c.in) continue;
				auto* skin = c.skin.get();
				c.was.clear();
				c.used.clear();
				c.part.clear();
				if (c.bones.empty() || !skin->boneWorldTransforms || skin->boneWorldTransforms != c.pointers || !Attached(s, c.mesh.get())) continue;
				c.own.resize(c.bones.size());
				const auto* jaw = c.jaw >= 0 ? skin->boneWorldTransforms[c.jaw] : nullptr;
				for (std::size_t k = 0; k < c.bones.size(); ++k) {
					const auto [i, part] = c.bones[k];
					const auto* at = skin->boneWorldTransforms[i];
					const bool strap = part >= MountedArms::kReinsPart && part < MountedArms::kReinsPart + MountedArms::kReinsParts;
					if (!at || (part != kNeckPart && (!MountedArms::Moves(part) || (strap && !jaw)))) continue;
					if (part != kNeckPart) c.own[k] = strap ? MountedArms::MovedReins(part - MountedArms::kReinsPart, *at, *jaw) : MountedArms::Moved(part, *at);
					c.used.push_back(i);
					c.part.push_back(part);
					c.was.push_back(at);
					skin->boneWorldTransforms[i] = part == kNeckPart ? &point : &c.own[k];
				}
				c.in = !c.used.empty();
				if (c.in) MountedHoodPalette::In(skin, c.used);
				else if (!Proof(c)) continue;
				if (skin->frameID != c.frame) Again(skin);
				else if (Proof(c)) skin->frameID = kNotDrawn;
			}
			for (auto& r : parts.rigid) {
				auto& o = *r.object;
				if (r.in || !Attached(s, &o)) continue;
				r.was = o.world;
				r.before = o.previousWorld;
				o.world = o.previousWorld = point;
				r.in = true;
			}
			for (auto& p : parts.pieces) {
				p.was = p.object->GetAppCulled();

				const bool culled = !p.worn || (p.was && !(s.hideMouthEyes && !p.away));
				p.set = culled != p.was;
				if (p.set) p.object->SetAppCulled(culled);
			}
		}

		void DrawOut(Parts& parts, const RE::NiTransform& point)
		{
			for (auto c = parts.skins.rbegin(); c != parts.skins.rend(); ++c) {
				c->frame = c->skin->frameID;
				if (!c->in) continue;

				if (auto** at = c->skin->boneWorldTransforms) {
					const auto* from = c->own.data();
					for (std::size_t k = 0; k < c->used.size(); ++k) {
						const auto* is = at[c->used[k]];
						if (is == &point || (is >= from && is < from + c->own.size())) at[c->used[k]] = c->was[k];
					}
				}
				c->in = false;
			}
			for (auto& r : parts.rigid) {
				if (!r.in) continue;
				r.object->world = r.was;
				r.object->previousWorld = r.before;
				r.in = false;
			}
			for (auto& p : parts.pieces) {
				if (p.set) p.object->SetAppCulled(p.was);
				p.set = false;
			}
		}

		void ForShadows(Parts& parts, const RE::NiTransform& point, bool real)
		{
			for (auto& c : parts.skins) {
				auto* skin = c.skin.get();
				if (real) c.before = skin->frameID;
				bool any = false;
				if (auto** at = skin->boneWorldTransforms; at && c.in) {
					for (std::size_t k = 0; k < c.used.size(); ++k) {
						if (c.part[k] != kNeckPart) continue;
						any = true;
						if (auto& is = at[c.used[k]]; is == (real ? &point : c.was[k])) is = real ? c.was[k] : &point;
					}
				}
				if (!real && skin->frameID != c.before && (any || Proof(c))) Again(skin);
			}
			for (auto& r : parts.rigid) {
				if (r.in) r.object->world = real ? r.was : point;
			}
		}

		void HideBody(State& s, RE::NiAVObject* body)
		{
			if (!body) return;
			if (s.wholeOf != body || ++s.wholeAge >= 10) {
				CollectWhole(s, body);
				s.wholeAge = 0;
			}
			s.point = body->world;
			s.point.scale = 0.0001f;
			DrawIn(s, s.whole, s.point);
			s.gone = true;
		}

		const char* Leave(const State& s, RE::PlayerCharacter* pc, const RE::PlayerCamera* cam)
		{
			if (!Enabled(s)) return "off";
			const auto* st = pc->AsActorState();
			if (pc->IsDead()) return "death";
			if (st && st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) return "knocked down";
			if (st && st->IsBleedingOut()) return "down";
			if (pc->IsInKillMove()) return "kill move";
			const auto id = cam->currentState ? cam->currentState->id : RE::CameraState::kTotal;
			if (id != RE::CameraState::kPCTransition && id != RE::CameraState::kThirdPerson && id != RE::CameraState::kFirstPerson) return "another camera";
			return nullptr;
		}

		void EndLeaving(State& s, const char* why)
		{
			s.leaving = Leaving::kNo;
			s.glide = {};
			if (why && Logs(s)) logger::info("Mounted first person: first person is not kept while he gets off ({})", why);
		}

		void OnFoot(State& s, RE::PlayerCharacter* pc, RE::PlayerCamera* cam, float dt)
		{
			auto* root = cam->cameraRoot.get();
			if (!root) return;
			const auto& w = root->world;
			const float yaw = std::atan2(w.rotate.entry[0][1], w.rotate.entry[1][1]), pitch = std::asin(std::clamp(w.rotate.entry[2][1], -1.0f, 1.0f));
			const bool first = cam->IsInFirstPerson();
			const auto* st = pc->AsActorState();
			const bool stands = st && st->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal;
			const bool held = s.leaving == Leaving::kHeld;
			if (s.leaving != Leaving::kNo) {
				s.leftFor += dt;
				if (!Finite(w.translate) || !Finite(s.shown.at) || !std::isfinite(yaw + pitch)) EndLeaving(s, "no place for the eye");
				else if (const char* no = Leave(s, pc, cam)) EndLeaving(s, no);
				else if (s.leaving == Leaving::kOnFoot && !first) EndLeaving(s, "another camera");
				else if (s.leftFor > 3.0f || (s.leaving == Leaving::kHeld && s.leftFor > 0.5f)) EndLeaving(s, "the game did not change to first person");
				if (held && s.leaving == Leaving::kNo && !first) s.after = 1;
			}
			if (s.leaving == Leaving::kNo) {
				if (!first) return;
				s.foot.Take(w.translate, yaw, pitch, dt);
				if (stands && st && !st->IsSneaking() && !pc->IsOnMount()) s.footEye = std::clamp(w.translate.z - pc->GetPositionZ(), 50.0f, 250.0f);
				return;
			}
			s.camera.reset(root);
			s.cameraWas = root->local;
			if (!first) {
				const auto at = s.shown.at + s.shown.by * std::min(dt, 0.05f);
				const auto by = s.shown.by;
				HideBody(s, pc->Get3D(false));
				PutAt(root, at, Turn(s.shown.yaw, s.shown.pitch));
				s.shown.Take(at, s.shown.yaw, s.shown.pitch, dt);
				s.shown.by = by;
				return;
			}

			RE::NiPoint3 base = w.translate;
			const auto stand = pc->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, s.footEye };
			const bool settled = stands && s.leftFor > 0.5f;
			const bool guess = !settled && base.GetDistance(stand) > 45.0f;
			if (Logs(s) && (held || (guess && !s.footGuess))) logger::info("Mounted first person: the game's eye on foot is {:.0f} units from where he stands{}", base.GetDistance(stand), guess ? ", not used yet" : "");
			if (guess) base = stand;
			const bool other = std::exchange(s.footGuess, guess) != guess;
			if (s.leaving == Leaving::kHeld) {
				s.leaving = Leaving::kOnFoot;
				const auto off = s.shown.at - base;
				s.glide.Begin({ off.x, off.y, off.z }, { s.shown.by.x, s.shown.by.y, s.shown.by.z }, s.shown.yaw - yaw, s.shown.pitch - pitch, 6.0f);
				s.glide.Step(dt);
				if (Logs(s)) logger::info("Mounted first person: off the horse in first person, {:.0f} units to the eye on foot, {:.0f} deg to turn", off.Length(), s.glide.yaw / kDeg);
			} else {
				const auto by = base - s.footBase;
				if (!other && by.Length() > 300.0f) {
					EndLeaving(s, nullptr);
					return;
				}
				s.glide.Step(dt);
				if (other || Stepped({ by.x, by.y, by.z }, dt)) s.glide.Jump({ by.x, by.y, by.z });
			}
			s.footBase = base;
			const auto at = base + ToNi(s.glide.off);
			const float toYaw = WrapPi(yaw + s.glide.yaw), toPitch = std::clamp(pitch + s.glide.pitch, -1.5f, 1.5f);
			const auto by = at - w.translate;
			if (auto* arms = pc->Get3D(true); arms && arms != pc->Get3D(false)) {
				s.arms.reset(arms);
				s.armsWas = arms->local;
				PutAt(arms, arms->world.translate + by, arms->world.rotate);
			}
			PutAt(root, at, std::abs(s.glide.yaw) + std::abs(s.glide.pitch) > 0.002f ? Turn(toYaw, toPitch) : w.rotate);
			s.foot.Take(at, toYaw, toPitch, dt);
			s.shown = s.foot;
			if (!s.glide.on && settled) EndLeaving(s, nullptr);
		}

		void BeforePicture(State& s)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!pc || !cam) return;
			const float dt = std::clamp(RE::GetSecondsSinceLastFrame(), 0.0f, 0.1f);
			if (Loading()) {
				if (s.in > 0.0f || s.filter.valid) Cut(s, "loading screen", true);
				return;
			}

			const auto* state = cam->currentState.get();
			const bool menu = state && state->id == RE::CameraState::kTween && s.view && s.want && s.in >= 1.0f &&
				s.seated && s.changing <= 0.0f && Enabled(s) && pc->IsOnMount() && !pc->IsDead() && !pc->IsInKillMove();
			if (!HorseState() && !menu) {
				if (!pc->IsOnMount() && s.want && (s.seated || s.keep) && GetConfig().keepFirstPerson) {
					const char* no = s.view && s.in >= 1.0f && s.shown.Fresh() ? Leave(s, pc, cam) : "the view was not with his eyes";
					if (no) EndLeaving(s, no);
					else s.leaving = Leaving::kHeld, s.leftFor = 0.0f;
				}
				if (s.in > 0.0f || s.filter.valid) {
					if (pc->IsOnMount()) Cut(s, "another camera", false);
					else Drop(s, "off the horse");
				}
				if (!pc->IsOnMount()) {
					if (s.seated || s.decided) EndRide(s);
					s.root = nullptr;
					s.head = nullptr;
					s.mount = nullptr;
				}
				OnFoot(s, pc, cam, dt);
				return;
			}
			if (s.leaving != Leaving::kNo) EndLeaving(s, "on a horse again");
			if (menu && !std::exchange(s.tween, true) && Logs(s)) logger::info("Mounted first person: holding the rider's eye through the menu");
			auto* root = cam->cameraRoot.get();
			if (root) Watch(s, pc, root);
			if (s.in <= 0.0f || (!s.shot && !s.tween) || !root || !s.root || pc->Get3D(false) != s.root.get()) return;
			Frame f;
			float heading = 0.0f;
			if (!HorseFrame(s, f, heading)) return;
			if (s.tween) {
				s.camera.reset(root);
				s.cameraWas = root->local;
			}
			if (f.apart) {
				s.eye = EyeAt(s, f, s.filter.out);
				Place(s, root, {});
				s.lastValid = false;
				HideBody(s, s.root.get());
				return;
			}

			const V3 raw = f.Own(s.head->world.translate);
			if (dt > 0.0f || !s.slope.valid) s.slope.Step({ f.slope, 0.0f, 0.0f }, 6.0f, dt);
			if (s.changing > 0.0f && s.filter.valid && !s.entering && dt > 0.0f) {
				if (const V3 by = Sub(raw, s.rawBefore); Stepped(by, dt)) {
					s.glide.Jump(Rot(Up(Ground(s.slope.at.x, f.slope)), by));
					s.filter.slow = Add(s.filter.slow, by);
				}
			}
			s.rawBefore = raw;
			if (s.entering) s.filter = {};

			V3 eyeHead = raw;
			if (!s.filter.valid || s.changing > 0.0f) {
				s.swing = 0.0f;
			} else {
				const bool swinging = g_poseMelee.load(std::memory_order_relaxed);
				if (s.swing <= 0.0f) s.beforeSwing = s.filter.slow;
				s.swing = std::clamp(s.swing + (swinging ? dt / 0.10f : -dt / 0.24f), 0.0f, 1.0f);
				const V3 travel = Sub(raw, s.beforeSwing);
				const float d = Len(travel);
				if (d > 75.0f * s.scale) s.swing = 0.0f;
				if (s.swing > 0.0f && d > 0.001f) {
					const float range = 8.0f * s.scale;
					const float keep = range * std::tanh(d / range) / d;
					eyeHead = Sub(raw, Scale(travel, Smooth01(s.swing) * (1.0f - keep)));
				}
			}
			if (dt > 0.0f || !s.filter.valid) s.filter.Step(eyeHead, s.bob, dt, std::lerp(5.0f, kChangeRate, s.changing));
			if (std::exchange(s.entering, false)) {
				s.changing = 0.0f;
				s.glide.off = {};
				const V3 from = f.In(s.foot.at), off = Sub(from, f.In(EyeAt(s, f, s.filter.out)));
				s.changing = 1.0f;
				s.glide.Begin(off, Sub(f.In(s.foot.at + s.foot.by), from), s.glide.yaw, s.glide.pitch, s.glide.turnRate);
				s.glide.Step(dt);
				if (Logs(s)) {
					logger::info("Mounted first person: he gets on in first person, from {:.0f} {:.0f} {:.0f} beside the horse, {:.0f} units to his eye there, {:.0f} deg to turn", from.x, from.y, from.z,
						Len(off), s.glide.yaw / kDeg);
				}
			}
			V3 line[kNeckBones];
			const bool neck = NeckLine(s, f, line);
			if (dt > 0.0f || !s.away.valid) {
				const V3 free = Sub(f.In(EyeAt(s, f, s.filter.out)), Scale(s.away.at, 1.0f - Smooth01(s.changing)));
				s.away.Step(neck ? FromNeck(free, line, kNeckBones, f.size) : V3{}, 18.0f, dt);
			}
			s.eye = EyeAt(s, f, s.filter.out);
			RE::NiPoint3 shake = s.tween ? RE::NiPoint3{} : root->world.translate - s.set;
			if (!Finite(shake)) shake = {};
			if (shake.Length() > 12.0f) {
				s.base = root->world.translate;
				shake = {};
			}
			const auto turned = root->local.rotate;
			const V3 now{ root->world.rotate.entry[0][1], root->world.rotate.entry[1][1], root->world.rotate.entry[2][1] };
			const bool same = Dot(now, Forward(s.yaw, s.pitch)) > 0.999999f;
			Place(s, root, shake);
			if (!same && s.in >= 1.0f && !s.tween) {
				root->local.rotate = turned;
				RE::NiUpdateData ud{};
				root->Update(ud);
			}

			if (s.view && dt > 0.001f) {
				const RE::NiPoint3 o = ToNi(Carried(s, f, s.filter.out)), r = ToNi(f.In(s.head->world.translate));
				if (s.lastValid) {
					s.most = std::max(s.most, o.GetDistance(s.lastLocal) / dt);
					s.mostRaw = std::max(s.mostRaw, r.GetDistance(s.lastRaw) / dt);
				}
				s.mostGap = std::max(s.mostGap, o.GetDistance(r));
				s.lastLocal = o;
				s.lastRaw = r;
				s.lastValid = true;
				s.time += dt;
			}

			if (s.view && s.in >= 1.0f) s.shown.Take(root->world.translate, s.yaw, s.pitch, dt);
			if (s.view && Len(s.glide.off) > 10.0f * s.scale) {
				HideBody(s, s.root.get());
				return;
			}
			const auto middle = s.head->world.translate + RE::NiPoint3{ 0.0f, 0.0f, 5.0f * s.scale };
			if (root->world.translate.GetDistance(middle) < (s.in >= 1.0f ? 60.0f : 40.0f) * s.scale) {
				if (s.piecesOf != s.root.get() || s.piecesOfMount != s.mount.get() || ++s.piecesAge >= 10 || Mark(s, pc) != s.mark) {
					CollectPieces(s, pc);
					s.mark = Mark(s, pc);
				}
				MountedArms::Frame arms;
				arms.eye = f.Out(Carried(s, f, s.filter.out)) + ToNi(Scale(EyeOffset(heading, 0.0f), s.scale));
				arms.sine = f.sine;
				arms.cosine = f.cosine;
				arms.scale = s.scale;
				arms.yaw = WrapPi(s.yaw - heading);
				arms.pitch = s.pitch;
				arms.view = Blend(s);
				arms.half = std::tan(0.5f * std::clamp(cam->GetRuntimeData2().worldFOV, 30.0f, 150.0f) * kDeg);
				arms.nearest = std::clamp(IniFloat("fNearDistance:Display", 15.0f), 1.0f, 60.0f) + 1.0f;
				arms.horse = f.at;
				arms.size = f.size;
				arms.slope = f.slope;
				arms.body = (f.Out(Carried(s, f, s.filter.out)) - s.head->world.translate) * Blend(s);
				if (const float off = arms.body.Length(); off > 45.0f * s.scale) arms.body *= 45.0f * s.scale / off;
				if (neck) arms.neck = ToNi(Scale(Rot(Up(-f.slope), line[2]), 1.0f / f.size));
				MountedArms::Step(pc, arms, dt);
				s.neck = s.head->world;
				s.neck.scale = 0.002f;
				s.neck.translate += arms.body;
				DrawIn(s, s.parts, s.neck);
				MountedArms::In();
				s.hidden = true;
				static int s_logs = 0;
				const auto has = [&](int from, int to) {
					return std::ranges::count_if(s.parts.skins, [&](const Changed& c) { return !c.whole && std::ranges::any_of(c.bones, [&](const Changed::Bone& b) { return b.part >= from && b.part <= to; }); });
				};
				static std::size_t s_said = 0;
				const std::size_t all = s.parts.skins.size() * 1000 + s.parts.pieces.size();
				if (s.piecesAge == 0 && GetConfig().logDiagnostics && all != std::exchange(s_said, all) && s_logs++ < 40) {
					logger::info("Mounted first person: {} head meshes and {} without a skin drawn in to a point, {} left out, {} meshes drawn in at the neck, {} with arms, {} with reins",
						std::ranges::count_if(s.parts.skins, &Changed::whole), s.parts.rigid.size(), std::ranges::count_if(s.parts.pieces, [](const Piece& p) { return !p.worn; }),
						has(kNeckPart, kNeckPart), has(0, 9), has(MountedArms::kReinsPart, MountedArms::kReinsPart + MountedArms::kReinsParts - 1));
				}
			}
		}

		void CountArms(State& s)
		{
			if (!GetConfig().logDiagnostics || !s.view || s.in < 1.0f || !s.rendered) return;
			int arms = 0, drawn = 0;
			for (const auto& c : s.parts.skins) {
				if (!c.arms || !Attached(s, c.mesh.get()) || Culled(c.mesh.get())) continue;
				++arms;
				drawn += c.skin->frameID != kNotDrawn;
			}
			if (!arms) return;
			++s.pictures;
			s.armed += drawn == arms;
			static int s_logs = 0;
			if (drawn != arms && s_logs++ < 20) logger::info("Mounted first person: {} of {} meshes with his arms were not drawn", arms - drawn, arms);
		}

		void AfterPicture(State& s)
		{
			RE::NiUpdateData ud{};
			for (const auto& [o, was] : { std::pair{ &s.arms, &s.armsWas }, std::pair{ &s.camera, &s.cameraWas } }) {
				if (!*o) continue;
				(*o)->local = *was;
				(*o)->Update(ud);
				*o = nullptr;
			}
			if (s.hidden) {
				CountArms(s);
				MountedArms::Done();
				DrawOut(s.parts, s.neck);
				s.hidden = false;
			}
			if (s.gone) DrawOut(s.whole, s.point);
			else if (s.wholeOf) s.whole = {}, s.wholeOf = nullptr;
			s.gone = s.rendered = false;
			MountedHoodPalette::Out();
		}

		std::uintptr_t HookedDraw(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d)
		{
			auto& s = S();
			BeforePicture(s);
			const auto r = g_origDraw(a, b, c, d);
			AfterPicture(s);
			return r;
		}

		std::uintptr_t HookedShadow(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d)
		{
			auto& s = S();
			s.rendered = true;
			if (!s.hidden && !s.gone) return g_origShadow(a, b, c, d);
			auto& parts = s.hidden ? s.parts : s.whole;
			const auto& point = s.hidden ? s.neck : s.point;
			ForShadows(parts, point, true);
			MountedHoodPalette::Pause(true);
			const auto r = g_origShadow(a, b, c, d);
			MountedHoodPalette::Pause(false);
			ForShadows(parts, point, false);
			return r;
		}

		RE::NiPoint3 PointAlong(RE::PlayerCharacter* pc, const RE::NiPoint3& eye, const RE::NiPoint3& look, float start)
		{
			constexpr float kFar = 4000.0f;
			const float nearest = start + 125.0f;
			float at = start;
			auto* cell = pc->GetParentCell();
			auto* world = cell ? cell->GetbhkWorld() : nullptr;
			RE::NiPointer<RE::Actor> mount;
			(void)pc->GetMount(mount);
			for (int i = 0; world && i < 5 && at < kFar; ++i) {
				const float scale = RE::bhkWorld::GetWorldScale();
				const auto from = (eye + look * at) * scale, to = (eye + look * kFar) * scale;
				RE::bhkPickData pick;
				pick.rayInput.from = RE::hkVector4(from.x, from.y, from.z, 0.0f);
				pick.rayInput.to = RE::hkVector4(to.x, to.y, to.z, 0.0f);
				RE::CFilter filter{};
				pc->GetCollisionFilterInfo(filter);
				pick.rayInput.filterInfo.filter = (filter.filter & 0xFFFF0000u) | static_cast<std::uint32_t>(RE::COL_LAYER::kProjectile);
				const RE::TESObjectREFR* who = nullptr;
				{
					RE::BSReadLockGuard lock(world->worldLock);
					world->PickObject(pick);
					if (pick.rayOutput.HasHit()) who = RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable);
				}
				if (!pick.rayOutput.HasHit()) break;
				at += pick.rayOutput.hitFraction * (kFar - at);
				if (who == pc || (who && who == mount.get())) {
					at += 15.0f;
					continue;
				}
				return eye + look * std::max(at, nearest);
			}
			return eye + look * kFar;
		}

		bool HookedLaunch(RE::PlayerCharacter* pc, RE::NiAVObject* node, float& pitch, float& heading, RE::NiPoint3& origin)
		{
			const bool r = g_origLaunch(pc, node, pitch, heading, origin);
			auto& s = S();
			if (!s.view || s.in < 0.5f || !pc || !pc->IsPlayerRef() || !HorseState()) return r;
			auto* form = pc->GetEquippedObject(false);
			auto* weapon = form ? form->As<RE::TESObjectWEAP>() : nullptr;
			if (!weapon || !(weapon->IsBow() || weapon->IsCrossbow())) return r;
			if (weapon->IsCrossbow()) MountedArms::NoteShot();
			RE::NiPoint3 from = node ? node->world.translate : origin;
			if (!Finite(from) || from.GetDistance(s.eye) > 200.0f) from = s.eye;
			const auto to = PointAlong(pc, s.eye, ToNi(Forward(s.yaw, s.pitch)), 25.0f) - from;
			const float level = std::hypot(to.x, to.y);
			if (!Finite(to) || level < 1.0f) return r;

			const float lift = weapon->IsCrossbow() ? IniFloat("f1PBoltTiltUpAngle:Combat", 1.0f) : IniFloat("f1PArrowTiltUpAngle:Combat", 2.0f);
			const float newPitch = -std::atan2(to.z, level) - lift * kDeg, newHeading = std::atan2(to.x, to.y);
			if (GetConfig().logDiagnostics && s.shots++ < 60) {
				logger::info("Mounted first person: shot along the crosshair ({:.0f} deg to the side of the horse, {:.0f} up, {:.0f} units off), turned by {:.1f} / {:.1f} deg",
					WrapPi(s.yaw - pc->GetAngleZ()) / kDeg, s.pitch / kDeg, to.Length(), WrapPi(newHeading - heading) / kDeg, (pitch - newPitch) / kDeg);
			}
			pitch = newPitch;
			heading = newHeading < 0.0f ? newHeading + 2.0f * kPi : newHeading;
			return r;
		}

		std::uintptr_t FindUniqueCall(std::uintptr_t from, std::uintptr_t to, std::uintptr_t target)
		{
			std::uintptr_t match = 0;
			for (auto site = from; site + 5 <= to; ++site) {
				const auto dest = Offsets::CallTarget(site);
				if (!dest || (target ? dest != target : Offsets::IsInsideGameImage(dest) || !Offsets::ExecutablePage(dest))) continue;
				if (match) return 0;
				match = site;
			}
			return match;
		}

		std::uintptr_t FindDrawCall()
		{
			const auto frame = REL::Relocation<std::uintptr_t>{ Offsets::MainUpdate }.address();
			const auto draw = REL::Relocation<std::uintptr_t>{ Offsets::MainDraw }.address();
			if (const auto site = FindUniqueCall(frame, frame + 0x1000, draw)) return site;

			if (REL::Module::IsAE()) {
				const auto site = frame + (REL::Module::get().version() >= REL::Version(1, 7, 99, 0) ? 0xAA9 : 0xA97);
				const auto dest = Offsets::CallTarget(site);
				if (dest && !Offsets::IsInsideGameImage(dest) && Offsets::ExecutablePage(dest)) return site;
			}

			const auto late = frame + REL::Relocate(0x748, 0xC26);
			return FindUniqueCall(late - 0x300, late - 5, 0);
		}
	}

	void Install()
	{
		if (REL::Module::IsVR()) return;
		auto& s = S();
		s.talkCamera = ::GetModuleHandleW(L"AlternateConversationCamera.dll") != nullptr;
		s.hideMouthEyes = ::GetModuleHandleW(L"HideMouthEyes.dll") != nullptr;

		for (const auto* file : { L"ImprovedCameraSE.dll", L"ImprovedCamera.dll", L"ImprovedCameraSE-NG.dll", L"ImprovedCameraAE.dll" }) {
			if (::GetModuleHandleW(file)) s.aside = "Improved Camera";
		}
		if (s.aside) {
			logger::info("Mounted first person: left to {}", s.aside);
			return;
		}
		if (::GetModuleHandleW(L"SmoothCam.dll")) {
			if (auto* msg = SKSE::GetMessagingInterface()) msg->RegisterListener("SmoothCam", &OnSmoothCamMessage);
		}
	}

	void OnPostPostLoad()
	{
		if (REL::Module::IsVR() || S().aside || !::GetModuleHandleW(L"SmoothCam.dll")) return;
		if (auto* msg = SKSE::GetMessagingInterface()) {
			SmoothCamRequest request{};
			SmoothCamMessage ask{};
			ask.payload = &request;
			msg->Dispatch(0, &ask, sizeof(ask), "SmoothCam");
		}
		if (!S().smoothCam) logger::warn("Mounted first person: no answer from SmoothCam yet");
	}

	void OnDataLoaded()
	{
		auto& s = S();
		if (s.ready || s.aside) return;
		if (REL::Module::IsVR()) {
			logger::info("Mounted first person: not in VR");
			return;
		}
		const auto draw = FindDrawCall();
		if (!draw) {
			logger::warn("Mounted first person: the call that draws the frame was not found, the feature is off");
			return;
		}
		auto& trampoline = SKSE::GetTrampoline();
		g_origDraw = reinterpret_cast<FnDraw>(trampoline.write_call<5>(draw, &HookedDraw));

		const auto view = REL::Relocation<std::uintptr_t>{ kRenderPlayerView }.address();
		const auto shadow = REL::Relocation<std::uintptr_t>{ kShadowMaps }.address();
		auto site = FindUniqueCall(view, view + 0x600, shadow);
		if (!site) {
			const auto dest = Offsets::CallTarget(view + 0x2EC);
			if (dest && Offsets::ExecutablePage(dest) && (REL::Module::IsSE() || !Offsets::IsInsideGameImage(dest))) site = view + 0x2EC;
		}
		if (site) g_origShadow = reinterpret_cast<FnDraw>(trampoline.write_call<5>(site, &HookedShadow));

		REL::Relocation<std::uintptr_t> state{ RE::VTABLE_HorseCameraState[0] };
		g_origUpdate = reinterpret_cast<FnUpdate>(state.write_vfunc(0x03, &HookedUpdate));
		g_origLook = reinterpret_cast<FnLook>(state.write_vfunc(0x0F, &HookedLook));
		REL::Relocation<std::uintptr_t> input{ RE::VTABLE_HorseCameraState[1] };
		g_origButton = reinterpret_cast<FnButton>(input.write_vfunc(InputSlot(0x04), &HookedButton));
		REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
		g_origLaunch = reinterpret_cast<FnLaunch>(player.write_vfunc(0xA0, &HookedLaunch));
		MountedHoodPalette::Install();
		s.ready = true;
		const auto base = REL::Module::get().base();
		logger::info("Mounted first person: ready (frame call {:X}{}, shadow call {}, SmoothCam {}, HideMouthEyes {})", draw - base,
			reinterpret_cast<std::uintptr_t>(g_origDraw) == REL::Relocation<std::uintptr_t>{ Offsets::MainDraw }.address() ? "" : ", behind another plugin's hook",
			site ? std::format("{:X}", site - base) : "not found: no shadow of the head", s.smoothCam != nullptr, s.hideMouthEyes);
	}

	void Update(float dt)
	{
		auto& s = S();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!s.ready || !pc || !cam) return;
		const auto* actor = pc->AsActorState();
		if (s.leaving == Leaving::kHeld && !pc->IsOnMount() && !cam->IsInFirstPerson() && !Leave(s, pc, cam)) {
			pc->SetHeading(s.shown.yaw < 0.0f ? s.shown.yaw + 2.0f * kPi : s.shown.yaw);
			cam->ForceFirstPerson();
			if (cam->IsInFirstPerson()) s.after = 0;
		}
		if (!pc->IsOnMount() && actor && actor->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && (cam->IsInFirstPerson() || cam->IsInThirdPerson())) {
			if (s.after != 0) {
				const bool first = s.after == 1;
				s.after = 0;
				if (Enabled(s) && first != cam->IsInFirstPerson()) {
					if (Logs(s)) logger::info("Mounted first person: off the horse, {} person as on it", first ? "first" : "third");
					if (first) cam->ForceFirstPerson();
					else cam->ForceThirdPerson();
				}
			} else {
				s.footSeen = true;
				s.footFirst = cam->IsInFirstPerson();
			}
		} else if (s.after != 0 && (s.afterTime += dt) > 15.0f) {
			s.after = 0;
		}

		const bool in = s.view && s.in > 0.5f && s.root && HorseState();
		bool ranged = false;
		if (auto* form = in ? pc->GetEquippedObject(false) : nullptr) {
			if (const auto* weapon = form->As<RE::TESObjectWEAP>()) ranged = weapon->IsBow() || weapon->IsCrossbow();
		}
		const auto attack = actor ? actor->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
		const bool melee = in && !ranged && attack >= RE::ATTACK_STATE_ENUM::kDraw && attack <= RE::ATTACK_STATE_ENUM::kFollowThrough;
		g_poseMelee.store(melee);
	}

	void ResetState()
	{
		auto& s = S();
		AfterPicture(s);
		EndLeaving(s, nullptr);
		Drop(s, "load");
		s.decided = s.keep = false;
		s.foot = s.shown = {};
		s.seated = s.changed = s.want = s.footSeen = s.footFirst = s.keyDone = false;
		s.keyAt = 0;
		s.after = 0;
		s.parts = {};
		s.piecesOf = nullptr;
		MountedArms::Forget();
		g_poseMelee.store(false);
	}

	bool GetPoseView(PoseView& out)
	{
		out.view = g_poseIn.load();
		if (out.view <= 0.0f || ::GetTickCount() - g_poseTick.load() > 250) return false;
		out.yaw = g_poseYaw.load();
		out.pitch = g_posePitch.load();
		out.melee = g_poseMelee.load();
		for (int i = 0; i < 2; ++i) out.reins[i] = MountedArms::OnReins(i);
		out.bow = MountedArms::LeftHolds() == MountedArms::Held::kBow;
		out.torch = MountedArms::LeftHolds() == MountedArms::Held::kTorch;
		return true;
	}

	bool LookRay(RE::NiPoint3& eye, RE::NiPoint3& look)
	{
		const auto& s = S();
		if (!s.ready || !s.view || s.in < 0.5f || !HorseState()) return false;
		eye = s.eye;
		look = ToNi(Forward(s.yaw, s.pitch));
		return Finite(eye);
	}

	RE::NiPoint3 AimPoint(RE::PlayerCharacter* pc, const RE::NiPoint3& eye, const RE::NiPoint3& look, float start) { return PointAlong(pc, eye, look, start); }

	const char* LeftTo() { return S().aside; }
}
