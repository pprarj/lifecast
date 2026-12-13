// SmfBackend.cpp
// Lifecast

#include "Panel/SmfBackend.h"

#include "Panel/ActorKey.h"
#include "Panel/Bridge.h"
#include "Edit/Freeze.h"
#include "Panel/Panel.h"
#include "Panel/Smf/DeadKeys.h"
#include "Panel/Smf/Keys.h"
#include "Panel/Smf/Mouse.h"
#include "Panel/Smf/Theme.h"
#include "Panel/Smf/View.h"
#include "Panel/Stage.h"

#include "SKSEMenuFramework/SKSEMenuFramework.h"

#include <algorithm>
#include <atomic>
#include <chrono>

namespace Lifecast::Panel
{
	namespace
	{
		namespace IG = ImGuiMCP;
		using Clock = std::chrono::steady_clock;

		// Relative to the game folder. The SMF package has no page; it ships
		// this file so that "auto" can tell it was installed (D286).
		constexpr auto kMarker = "Data\\SKSE\\Plugins\\Lifecast\\smf-package.txt";

		// A chord key this soon after the panel took the input is the press
		// that brought it back (the same guard as on Magelight).
		constexpr long long kChordSettleMs = 250;

		// The game's input sinks are not called while the window holds the
		// input; past this, the stage's slide is ticked from the frame.
		constexpr long long kInputSilentMs = 60;

		// Frames the hybrid form waits after a change of owner before it
		// looks again (1.6 E1: SMF moves the cursor on the frame after).
		constexpr int kFlipHold = 3;

		MENU_WINDOW                g_win = nullptr;
		std::atomic_bool           g_visible = false;
		std::atomic_bool           g_wantFocus = false;
		std::atomic<std::uint32_t> g_chordDik = 0;
		std::atomic<long long>     g_focusAtMs = 0;
		std::atomic<long long>     g_inputAtMs = 0;
		std::atomic<std::uint32_t> g_chordHits = 0;

		// Render function only (the game thread).
		std::uint64_t g_frames = 0;
		std::uint32_t g_gameTid = 0;
		bool          g_saidFirst = false;
		bool          g_block = false;
		int           g_hold = 0;
		bool          g_pendingResync = false;
		float         g_rx = 0.0f;
		float         g_ry = 0.0f;
		bool          g_stageFromFrame = false;
		std::uint32_t g_flips = 0;
		Smf::Frame    g_last;
		Smf::OneCursor g_arrow;
		bool           g_saidArrowAgain = false;

		long long NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
		}

		bool Foreground()
		{
			DWORD pid = 0;
			::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
			return pid == ::GetCurrentProcessId();
		}

		void MenuCursorAt(float& a_x, float& a_y)
		{
			auto* c = RE::MenuCursor::GetSingleton();
			a_x = c ? c->GetRuntimeData().cursorPosX : -1.0f;
			a_y = c ? c->GetRuntimeData().cursorPosY : -1.0f;
		}

		// The game's cursor, brought onto the screen. It stops ON the screen
		// size (x = width, y = height), one past the last pixel, and the window
		// boxes end there exclusively: a fast throw to the bottom edge stopped
		// outside the belt and never flipped (D301).
		void GameCursorOnScreen(const IG::ImGuiIO* a_io, float& a_x, float& a_y)
		{
			MenuCursorAt(a_x, a_y);
			const float lastX = a_io->DisplaySize.x > 1.0f ? a_io->DisplaySize.x - 1.0f : 0.0f;
			const float lastY = a_io->DisplaySize.y > 1.0f ? a_io->DisplaySize.y - 1.0f : 0.0f;
			a_x = std::clamp(a_x, 0.0f, lastX);
			a_y = std::clamp(a_y, 0.0f, lastY);
		}

		// The game's arrow is drawn by the Cursor Menu's film, and follows the
		// input the window holds: one cursor on screen at a time (D448). Game
		// thread, where the render function runs too.
		void GameArrow(bool a_hold)
		{
			auto* ui = RE::UI::GetSingleton();
			auto  menu = ui ? ui->GetMenu(RE::CursorMenu::MENU_NAME) : nullptr;
			auto* film = menu ? menu->uiMovie.get() : nullptr;
			switch (g_arrow.Step(a_hold, film, [&]() { return film->GetVisible(); }, [&](bool a_on) { film->SetVisible(a_on); })) {
			case Smf::CursorStep::kHidden:
				spdlog::info("[smf] the game's cursor: hidden while the window holds the input (read back: drawn {})", film->GetVisible());
				break;
			case Smf::CursorStep::kAgain:
				if (!g_saidArrowAgain) {
					g_saidArrowAgain = true;
					spdlog::info("[smf] the game's cursor: the game drew it again - hidden again (said once)");
				}
				break;
			case Smf::CursorStep::kBack:
				spdlog::info("[smf] the game's cursor: given back (read back: drawn {})", film->GetVisible());
				break;
			case Smf::CursorStep::kGone:
				spdlog::info("[smf] the game's cursor: its menu closed meanwhile - nothing to give back");
				break;
			default:
				break;
			}
		}

		void SetBlock(bool a_block)
		{
			g_block = a_block;
			if (g_win) {
				g_win->BlockUserInput = a_block;
			}
			GameArrow(a_block);
		}

		// Any thread that heard the armed key with the panel focused. The swap
		// itself runs on a later game-thread task, never inside a frame.
		void PostExit(const char* a_from)
		{
			if (!g_wantFocus) {
				return;
			}
			const auto since = NowMs() - g_focusAtMs.load();
			if (since < kChordSettleMs) {
				spdlog::info("[smf] exit chord ({}) {} ms after the panel took the input - the press that brought it back; "
							 "nothing done",
					a_from, since);
				return;
			}
			g_wantFocus = false;
			if (g_win) {
				g_win->BlockUserInput = false;
			}
			const auto n = ++g_chordHits;
			spdlog::info("[smf] exit chord #{} ({}) - the swap goes to the Switcher", n, a_from);
			if (auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([]() { ExitChordHeard("smf"); });
			}
		}

		// The hybrid form: the window holds the input while the cursor is over
		// one of the view's windows (the small panel, the belt, the stage bar;
		// the screen between them is the game's); a press keeps the owner it
		// found until it is released, and a field being typed in keeps the
		// keyboard.
		bool HybridOwner(IG::ImGuiIO* a_io)
		{
			if (g_hold > 0) {
				--g_hold;
				return g_block;
			}
			const bool held = ((::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) |
								   ::GetAsyncKeyState(VK_MBUTTON)) &
								  0x8000) != 0;
			if (held) {
				return g_block;
			}
			if (g_block && g_last.wantText) {
				return true;
			}
			float cx = 0.0f;
			float cy = 0.0f;
			if (g_block) {
				cx = a_io->MousePos.x;  // the OS cursor, while the window holds the input
				cy = a_io->MousePos.y;
			} else {
				GameCursorOnScreen(a_io, cx, cy);  // RaceMenu's cursor, while the game does
			}
			const Smf::Box* over = g_last.drawn ? g_last.At(cx, cy) : nullptr;
			const bool      inside = over != nullptr;
			if (inside == g_block) {
				return g_block;
			}
			g_hold = kFlipHold;
			++g_flips;
			if (inside) {
				// SMF centres the OS cursor on the frame after it takes the
				// input: put it back where it was.
				g_pendingResync = true;
				g_rx = cx;
				g_ry = cy;
			} else if (auto* c = RE::MenuCursor::GetSingleton()) {
				c->GetRuntimeData().cursorPosX = cx;  // RaceMenu's cursor goes on from where the OS one was
				c->GetRuntimeData().cursorPosY = cy;
			}
			spdlog::info("[smf] input (hybrid) #{}: {} at {:.0f},{:.0f}{}", g_flips, inside ? "window" : "game", cx, cy,
				over ? fmt::format(" [{}]", over->name) : std::string());
			return inside;
		}

		void ResyncIfPending()
		{
			if (!g_pendingResync) {
				return;
			}
			g_pendingResync = false;
			if (!Foreground()) {
				return;
			}
			POINT p{ static_cast<LONG>(g_rx), static_cast<LONG>(g_ry) };
			::ClientToScreen(::GetForegroundWindow(), &p);
			::SetCursorPos(p.x, p.y);
		}

		void __stdcall Render()
		{
			++g_frames;
			auto* io = IG::GetIO();
			if (!io) {
				return;
			}
			if (!g_saidFirst) {
				g_saidFirst = true;
				spdlog::info("[smf] first frame: thread {} (game thread {}), ImGui {}, display {:.0f}x{:.0f}",
					::GetCurrentThreadId(), g_gameTid, IG::GetVersion(), io->DisplaySize.x, io->DisplaySize.y);
			}

			// The slide of the stage runs from the game's input tick; while the
			// window holds the input that tick is silent, and it runs from here.
			const bool silent = NowMs() - g_inputAtMs.load() > kInputSilentMs;
			if (silent) {
				Stage::Tick();
				Edit::Freeze::Frame();  // an NPC let loose goes on moving
			}
			if (silent != g_stageFromFrame) {
				g_stageFromFrame = silent;
				spdlog::info("[smf] the game's input tick is {} - the stage slides from {}", silent ? "silent" : "back",
					silent ? "the window's frame" : "the input tick");
			}

			ResyncIfPending();
			const bool focused = g_visible && g_wantFocus;
			const bool block = focused && (Smf::Hybrid() ? HybridOwner(io) : true);
			if (block != g_block) {
				SetBlock(block);
			} else if (block) {
				GameArrow(true);  // the menu may open, or draw it again, meanwhile
			}
			float gx = 0.0f;
			float gy = 0.0f;
			GameCursorOnScreen(io, gx, gy);
			Smf::GameCursorOver(!block && g_last.drawn && g_last.At(gx, gy) != nullptr);
			if (block) {
				Smf::DeadKeys::Frame(io);
				const int key = Smf::Keys::ImGuiKeyOf(g_chordDik.load());
				// not while Settings listens for the actor panel's key: what is pressed is for it
				if (key && !ActorKey::Capturing() && IG::IsKeyPressed(static_cast<IG::ImGuiKey>(key), false)) {
					PostExit("ImGui");
				}
			}
			Smf::Theme::FrameStart();
			g_last = Smf::Draw(block && g_wantFocus);
			Smf::Theme::FrameEnd();
			Smf::Flush();
		}

		// What the game still receives: the chord when the window does not hold
		// the input (the hybrid form, cursor away from the panel), and the
		// tick that says the game's input is being dispatched at all.
		constexpr std::uint32_t kLeftAlt = 0x38;  // DirectInput scan code, DIK_LMENU

		class ChordSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			static ChordSink* Get()
			{
				static ChordSink s_instance;
				return &s_instance;
			}

			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				g_inputAtMs = NowMs();
				// The framework closed the window by itself: its frame, which
				// gives the cursor back, does not come any more.
				if (g_arrow.Hiding() && g_win && !g_win->IsOpen) {
					SetBlock(false);
				}
				// D310: under the hybrid form a press outside the view's windows
				// reaches the game, and the stage's drag is read from here. The
				// event goes on to RaceMenu as it always did.
				if (a_event && g_visible && Smf::Hybrid()) {
					for (auto* e = *a_event; e; e = e->next) {
						if (e->GetDevice() != RE::INPUT_DEVICES::kMouse) {
							continue;
						}
						if (e->GetEventType() == RE::INPUT_EVENT_TYPE::kMouseMove) {
							if (const auto* m = e->AsMouseMoveEvent()) {
								Smf::GameMouseMove(m->mouseInputX, m->mouseInputY);
							}
						} else if (const auto* b = e->AsButtonEvent()) {
							if (b->IsDown() || b->IsUp()) {
								Smf::GameMouseButton(b->GetIDCode(), b->IsDown());
							}
						}
					}
				}
				// D318: LAlt (stage.js's far/near swap) heard on the game's input
				// under the hybrid form, handed to the view as Prisma's backend
				// hands it to the page.
				// D326: and held back from RaceMenu. Its own LAlt shortcut runs
				// the film's onZoomClicked too, so a press that reached both was
				// two swaps of the same flag and the camera stayed where it was.
				// The event is left in the chain with no press in it (value and
				// held time zero: not down, not held, not up), so the other
				// events of the same frame still reach the game. The All form
				// gets the same from the window holding the input.
				if (a_event && g_visible && Smf::Hybrid() && !Smf::Card()) {
					for (auto* e = *a_event; e; e = e->next) {
						auto* b = e->GetDevice() == RE::INPUT_DEVICES::kKeyboard ? e->AsButtonEvent() : nullptr;
						if (!b || b->GetIDCode() != kLeftAlt) {
							continue;
						}
						if (b->IsDown()) {
							if (auto* tasks = SKSE::GetTaskInterface()) {
								tasks->AddTask([]() { Bridge::Send("key-lalt"); });
							}
						}
						b->GetRuntimeData().value = 0.0f;
						b->GetRuntimeData().heldDownSecs = 0.0f;
					}
				}
				const auto dik = g_chordDik.load();
				if (!a_event || !g_visible || !g_wantFocus || dik == 0) {
					return RE::BSEventNotifyControl::kContinue;
				}
				for (auto* e = *a_event; e; e = e->next) {
					if (e->GetDevice() != RE::INPUT_DEVICES::kKeyboard) {
						continue;
					}
					const auto* b = e->AsButtonEvent();
					if (!b || b->GetIDCode() != dik) {
						continue;
					}
					if (b->IsDown()) {
						PostExit("game input");
					}
					// The chord is the panel's while it is focused: RaceMenu
					// does not see it.
					return RE::BSEventNotifyControl::kStop;
				}
				return RE::BSEventNotifyControl::kContinue;
			}

		private:
			ChordSink() = default;
		};

		class SmfPanel final : public Backend
		{
		public:
			const char* Name() const override { return "smf"; }
			const char* Framework() const override { return "SKSE Menu Framework"; }
			const char* PanelFile() const override { return kMarker; }

			bool Available() override
			{
				const HMODULE m = GetMenuFrameworkModule();
				const bool    ok = m && ::GetProcAddress(m, "AddWindow");
				static bool   s_said = false;
				if (!s_said) {
					s_said = true;
					if (m) {
						spdlog::info("[smf] SKSE Menu Framework loaded: version {} (API {}), AddWindow {}",
							SKSEMenuFramework::GetMenuFrameworkVersion(), SKSEMenuFramework::GetMenuFrameworkAPIVersion(),
							ok ? "exported" : "NOT exported");
					} else {
						spdlog::info("[smf] SKSE Menu Framework is not loaded");
					}
				}
				return ok;
			}

			bool Create() override
			{
				if (g_win) {
					return true;
				}
				if (!Available()) {
					spdlog::error("[smf] SKSE Menu Framework is not loaded - no panel");
					return false;
				}
				g_gameTid = ::GetCurrentThreadId();
				Smf::DeadKeys::Init();
				g_win = SKSEMenuFramework::AddWindow(&Render, false);
				if (!g_win) {
					spdlog::error("[smf] AddWindow refused - no panel");
					return false;
				}
				g_win->IsOpen = false;
				g_win->BlockUserInput = false;
				if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
					input->PrependEventSink(ChordSink::Get());
				} else {
					spdlog::warn("[smf] no BSInputDeviceManager - the exit chord is heard only while the window holds the input");
				}
				spdlog::info("[smf] AddWindow -> {} (game thread {})", static_cast<const void*>(g_win), g_gameTid);
				Smf::Open();
				return true;
			}

			bool Exists() const override { return g_win != nullptr; }

			void SetVisible(bool a_visible) override
			{
				if (!g_win) {
					return;
				}
				if (!a_visible) {
					g_wantFocus = false;
					SetBlock(false);
				}
				g_visible = a_visible;
				g_win->IsOpen = a_visible;
			}

			void SetFocused(bool a_focused) override
			{
				if (!g_win) {
					return;
				}
				g_wantFocus = a_focused;
				if (a_focused) {
					g_focusAtMs = NowMs();
					// "all" holds the input at once; "hybrid" decides on the
					// next frame, from where the cursor is.
					if (!Smf::Hybrid()) {
						SetBlock(true);
					}
				} else {
					SetBlock(false);
				}
			}

			bool IsFocused() override { return g_win && g_visible && g_wantFocus; }

			void ArmChord(std::uint32_t a_key1, std::uint32_t a_key2) override
			{
				if (Smf::Keys::ImGuiKeyOf(a_key1) == 0) {
					spdlog::warn("[smf] exit chord 0x{:X} is not a key the window hears - ImGui cannot hear it while the window holds the input",
						a_key1);
				}
				if (a_key2 != 0) {
					spdlog::warn("[smf] exit chord: the second key 0x{:X} is not supported here - ignored", a_key2);
				}
				g_chordDik = a_key1;
				spdlog::info("[smf] exit chord armed: 0x{:X}", a_key1);
			}

			void DisarmChord() override
			{
				g_chordDik = 0;
				spdlog::info("[smf] exit chord disarmed");
			}

			bool PageReady() override { return g_win != nullptr; }

			void Post(const char* a_text) override
			{
				if (g_win) {
					Smf::Receive(a_text);
				}
			}

			void LogState(const char* a_what) override
			{
				if (!g_win) {
					spdlog::info("[smf] {} - no window", a_what);
					return;
				}
				spdlog::info("[smf] {} - open {}, block {}, wantFocus {}, chord 0x{:X} (hits {}), frames {}, flips {}, any "
							 "blocking window {}",
					a_what, g_win->IsOpen.load(), g_win->BlockUserInput.load(), g_wantFocus.load(), g_chordDik.load(),
					g_chordHits.load(), g_frames, g_flips, SKSEMenuFramework::IsAnyBlockingWindowOpened());
				Smf::LogState(a_what);
				Smf::Theme::LogBalance(a_what);
			}
		};
	}

	Backend& SmfBackend()
	{
		static SmfPanel s_backend;
		return s_backend;
	}
}
