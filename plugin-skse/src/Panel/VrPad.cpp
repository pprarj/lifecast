// VrPad.cpp
// Lifecast - the VR controllers, while the panel has the focus (D384). See VrPad.h.
//
// Compiled only into the VR DLL (CMakeLists.txt, LIFECAST_VR).

#include "Panel/VrPad.h"

#include "Panel/Bridge.h"
#include "Panel/Panel.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>

namespace Lifecast::Panel::VrPad
{
	namespace
	{
		using json = nlohmann::json;

		// About a frame at 60 Hz. The page's ring repeats a held stick on its
		// own clock (pad.js), so this only has to see the stick move.
		constexpr auto kPoll = std::chrono::milliseconds(16);

		// A stick inside this radius is at rest; outside it its position is
		// rounded to kStickStep before it is compared with the last one sent.
		// Wider than Pad.cpp's 0.25: a shaking hand should not wander the
		// ring (D384). The page itself only takes a direction past 0.5.
		constexpr float kDeadZone = 0.30f;
		constexpr float kStickStep = 0.05f;

		// Lines of each kind that go to the log, as the input lines of VrLog.
		constexpr std::uint32_t kLogFirst = 8;

		enum Hand : std::size_t
		{
			kLeft = 0,
			kRight = 1,
		};

		struct Map
		{
			Hand            hand;
			vr::EVRButtonId button;
			const char*     name;  // the Pad.h button name the page acts on
		};

		// A / X are k_EButton_A on the right / left hand; the stick click is
		// k_EButton_Axis0 (k_EButton_SteamVR_Touchpad) on the hand's stick.
		constexpr std::array<Map, 4> kMap{ {
			{ kRight, vr::k_EButton_A, "A" },
			{ kLeft, vr::k_EButton_A, "B" },
			{ kLeft, vr::k_EButton_Axis0, "LB" },
			{ kRight, vr::k_EButton_Axis0, "RB" },
		} };

		struct Stick
		{
			float x = 0.0f;
			float y = 0.0f;
		};

		struct HandState
		{
			vr::TrackedDeviceIndex_t index = vr::k_unTrackedDeviceIndexInvalid;
			std::uint32_t            axis = 0;  // the rAxis slot of the stick
			std::uint64_t            pressed = 0;
			Stick                    stick;
			bool                     described = false;
			bool                     missingSaid = false;
		};

		std::array<HandState, 2> g_hands{};
		bool                     g_active = false;
		std::atomic<bool>        g_off{ false };
		bool                     g_systemSaid = false;
		std::uint32_t            g_sticksLogged = 0;
		std::uint32_t            g_buttonsLogged = 0;
		std::atomic<bool>        g_pending{ false };
		bool                     g_installed = false;

		const char* HandName(Hand a_hand)
		{
			return a_hand == kLeft ? "left" : "right";
		}

		vr::IVRSystem* System()
		{
			auto* openvr = RE::BSOpenVR::GetSingleton();
			return openvr ? openvr->vrSystem : nullptr;
		}

		// The one call that reads the controller, kept apart so a fault in it
		// turns the reader off instead of the game (no C++ objects here: SEH).
		bool ReadState(vr::IVRSystem* a_system, vr::TrackedDeviceIndex_t a_index, vr::VRControllerState_t* a_out,
			bool* a_faulted)
		{
			*a_faulted = false;
			__try {
				return a_system->GetControllerState(a_index, a_out, sizeof(vr::VRControllerState_t));
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				*a_faulted = true;
				return false;
			}
		}

		std::string StringProp(vr::IVRSystem* a_system, vr::TrackedDeviceIndex_t a_index,
			vr::ETrackedDeviceProperty a_prop)
		{
			char                      buffer[256]{};
			vr::ETrackedPropertyError error = vr::TrackedProp_Success;
			a_system->GetStringTrackedDeviceProperty(a_index, a_prop, buffer, sizeof(buffer), &error);
			if (error != vr::TrackedProp_Success) {
				return "(error " + std::to_string(static_cast<int>(error)) + ")";
			}
			return buffer;
		}

		// The stick is the first axis the device calls a joystick, then the
		// first track pad, then axis 0.
		void Describe(vr::IVRSystem* a_system, Hand a_hand)
		{
			auto& h = g_hands[a_hand];
			std::array<std::int32_t, vr::k_unControllerStateAxisCount> types{};
			std::int32_t                                              joystick = -1;
			std::int32_t                                              pad = -1;
			for (std::uint32_t i = 0; i < vr::k_unControllerStateAxisCount; ++i) {
				const auto prop = static_cast<vr::ETrackedDeviceProperty>(vr::Prop_Axis0Type_Int32 + i);
				types[i] = a_system->GetInt32TrackedDeviceProperty(h.index, prop);
				if (types[i] == vr::k_eControllerAxis_Joystick && joystick < 0) {
					joystick = static_cast<std::int32_t>(i);
				}
				if (types[i] == vr::k_eControllerAxis_TrackPad && pad < 0) {
					pad = static_cast<std::int32_t>(i);
				}
			}
			h.axis = static_cast<std::uint32_t>(joystick >= 0 ? joystick : (pad >= 0 ? pad : 0));
			h.described = true;
			spdlog::info("[vrpad] {} hand: device {}, system '{}', model '{}', controller type '{}', render model '{}', "
						 "axis types {} {} {} {} {} (1 pad, 2 joystick, 3 trigger); the stick is axis {}",
				HandName(a_hand), h.index, StringProp(a_system, h.index, vr::Prop_TrackingSystemName_String),
				StringProp(a_system, h.index, vr::Prop_ModelNumber_String),
				StringProp(a_system, h.index, vr::Prop_ControllerType_String),
				StringProp(a_system, h.index, vr::Prop_RenderModelName_String), types[0], types[1], types[2], types[3],
				types[4], h.axis);
		}

		float Round(float a_v)
		{
			return std::round(a_v / kStickStep) * kStickStep;
		}

		bool AnythingHeld()
		{
			for (const auto& h : g_hands) {
				if (h.stick.x != 0.0f || h.stick.y != 0.0f) {
					return true;
				}
			}
			for (const auto& m : kMap) {
				if (g_hands[m.hand].pressed & vr::ButtonMaskFromId(m.button)) {
					return true;
				}
			}
			return false;
		}

		void Clear()
		{
			for (auto& h : g_hands) {
				h.pressed = 0;
				h.stick = Stick{};
			}
		}

		void OnStick(Hand a_hand, const vr::VRControllerAxis_t& a_axis)
		{
			float x = a_axis.x;
			float y = a_axis.y;
			if (std::sqrt(x * x + y * y) < kDeadZone) {
				x = 0.0f;
				y = 0.0f;
			} else {
				x = Round(x);
				y = Round(y);
			}
			auto& last = g_hands[a_hand].stick;
			if (x == last.x && y == last.y) {
				return;
			}
			last.x = x;
			last.y = y;
			if ((x != 0.0f || y != 0.0f) && g_sticksLogged < kLogFirst) {
				g_sticksLogged += 1;
				spdlog::info("[vrpad] stick #{}: {} hand, axis {}, x {:.2f} y {:.2f} (raw {:.3f} {:.3f})", g_sticksLogged,
					HandName(a_hand), g_hands[a_hand].axis, x, y, a_axis.x, a_axis.y);
			}
			Bridge::Send("pad", json{ { "b", a_hand == kLeft ? "LStick" : "RStick" }, { "x", x }, { "y", y } });
		}

		void OnButtons(Hand a_hand, std::uint64_t a_now)
		{
			auto&      h = g_hands[a_hand];
			const auto changed = a_now ^ h.pressed;
			if (!changed) {
				return;
			}
			if (g_buttonsLogged < kLogFirst) {
				g_buttonsLogged += 1;
				spdlog::info("[vrpad] buttons #{}: {} hand, pressed 0x{:X} (was 0x{:X}); A=bit 7, stick click=bit 32, "
							 "grip=bit 2, B/Y=bit 1, trigger=bit 33",
					g_buttonsLogged, HandName(a_hand), a_now, h.pressed);
			}
			for (const auto& m : kMap) {
				if (m.hand != a_hand) {
					continue;
				}
				const auto mask = vr::ButtonMaskFromId(m.button);
				if (!(changed & mask)) {
					continue;
				}
				const bool down = (a_now & mask) != 0;
				Bridge::Send("pad", json{ { "b", m.name }, { "id", static_cast<std::uint32_t>(m.button) },
										{ "phase", down ? "down" : "up" } });
			}
			h.pressed = a_now;
		}

		void Lose()
		{
			if (g_active) {
				if (AnythingHeld()) {
					Bridge::Send("pad", json{ { "reset", true } });
				}
				Clear();
				spdlog::info("[vrpad] the panel lost the focus; the controllers are not read");
			}
			g_active = false;
		}

		void Tick()
		{
			if (g_off) {
				return;
			}
			if (!Panel::IsFocused()) {
				Lose();
				return;
			}
			auto* system = System();
			if (!system) {
				g_off = true;
				spdlog::error("[vrpad] no OpenVR system (BSOpenVR) - the controllers will not reach the panel; the "
							  "laser still works");
				return;
			}
			if (!g_systemSaid) {
				g_systemSaid = true;
				spdlog::info("[vrpad] OpenVR system found ({}); reading the hands while the panel has the focus",
					fmt::ptr(system));
			}
			if (!g_active) {
				g_active = true;
				Clear();
				spdlog::info("[vrpad] the panel has the focus; the controllers go to the page");
			}

			for (const Hand hand : { kLeft, kRight }) {
				auto&      h = g_hands[hand];
				const auto role = hand == kLeft ? vr::TrackedControllerRole_LeftHand : vr::TrackedControllerRole_RightHand;
				const auto index = system->GetTrackedDeviceIndexForControllerRole(role);
				if (index == vr::k_unTrackedDeviceIndexInvalid) {
					if (!h.missingSaid) {
						h.missingSaid = true;
						spdlog::warn("[vrpad] no {} hand controller now - its stick and buttons are not read",
							HandName(hand));
					}
					continue;
				}
				if (index != h.index) {
					h.index = index;
					h.described = false;
				}
				if (!h.described) {
					Describe(system, hand);
				}

				vr::VRControllerState_t state{};
				bool                    faulted = false;
				if (!ReadState(system, index, &state, &faulted)) {
					if (faulted) {
						g_off = true;
						spdlog::error("[vrpad] reading the {} hand faulted - the reader stops; the laser still works",
							HandName(hand));
						Lose();
						return;
					}
					continue;
				}
				OnButtons(hand, state.ulButtonPressed);
				OnStick(hand, state.rAxis[h.axis]);
			}
		}

		void Loop()
		{
			for (;;) {
				std::this_thread::sleep_for(kPoll);
				if (g_off) {
					return;
				}
				// One read in flight at a time: a busy game thread gets no pile.
				if (g_pending.exchange(true)) {
					continue;
				}
				auto* tasks = SKSE::GetTaskInterface();
				if (!tasks) {
					g_pending = false;
					continue;
				}
				tasks->AddTask([]() {
					Tick();
					g_pending = false;
				});
			}
		}
	}

	void Install()
	{
		if (g_installed) {
			return;
		}
		g_installed = true;
		std::thread(Loop).detach();
		spdlog::info("[vrpad] installed: left stick = ring, right stick = turn, A = click, X = back, stick clicks = "
					 "categories; dead zone {:.2f}, every {} ms (D384)",
			kDeadZone, kPoll.count());
	}
}
