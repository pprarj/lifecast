// Panel.cpp
// Lifecast

#include "Panel/Panel.h"

#include "Core/Settings.h"
#include "Panel/Backend.h"
#include "Panel/ActorKey.h"
#include "Panel/Bridge.h"
#include "Panel/MagelightBackend.h"
#include "Panel/MeridianBackend.h"
#include "Panel/PrismaBackend.h"
#include "Panel/SmfBackend.h"
#include "Version.h"

#include <atomic>
#include <chrono>
#include <thread>

namespace Lifecast::Panel
{
	namespace
	{
		// The order is the choice under "auto": the first whose page is
		// installed and whose framework answered.
		// A new backend is a row here and a file of its own.
		struct Row
		{
			const char* name;
			Backend& (*get)();
		};

		constexpr std::array<Row, 4> kTable{ {
			{ "magelight", &MagelightBackend },
			{ "prisma", &PrismaBackend },
			{ "meridian", &MeridianBackend },
			{ "smf", &SmfBackend },
		} };

		Backend* g_backend = nullptr;
		bool     g_chosen = false;
		bool     g_visible = false;
		bool     g_card = false;

		// Every way out of the card. The page is told even when it was the
		// backend that drew it: it then has nothing to take off.
		void EndCard(Backend& a_backend)
		{
			if (!g_card) {
				return;
			}
			g_card = false;
			a_backend.HideCard();
			Bridge::Send("card", { { "on", false } });
		}

		// What the player is told on screen when there is no backend, and
		// whether it was said this game session.
		std::string g_notice;
		bool        g_noticed = false;

		// A HUD message sent while the load's Loading or Fader Menu is still up
		// is lost: sent at kPostLoadGame, or when the Loading Menu closed, it
		// never showed; sent half a second after the Fader Menu closed, it did
		// (1.5 E2b conserto, D280). So the notice waits for the fade, and goes
		// out a moment after the last of the two menus has closed.
		//
		// A new game is the other case (1.5 E5, D283): the RaceSex Menu opens
		// while the Fader Menu is still listed open, and no close of it comes
		// for as long as the character is being made. So the notice is looked
		// at again every second, not only on a close; and with the RaceSex
		// Menu up it goes out as a message box over it - the editor the
		// notice is about, and the one place the player is looking.
		std::atomic_bool          g_noticePending = false;
		std::atomic_bool          g_noticeScheduled = false;
		int                       g_noticeTries = 0;
		constexpr auto            kNoticeDelay = std::chrono::milliseconds(1000);
		constexpr int             kNoticeMaxTries = 600;  // ten minutes of loading screens

		void ShowNoticeSoon();

		void ShowNotice()
		{
			if (g_noticed || !g_noticePending) {
				return;
			}
			auto*      ui = RE::UI::GetSingleton();
			const bool loading = ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
			const bool fader = ui && ui->IsMenuOpen(RE::FaderMenu::MENU_NAME);
			const bool chargen = ui && ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME);
			++g_noticeTries;
			if (loading || (fader && !chargen)) {
				if (g_noticeTries == 1) {
					spdlog::info("[panel] on-screen notice not yet: Loading Menu {}, Fader Menu {} - looked at again "
								 "every second",
						loading, fader);
				}
				if (g_noticeTries >= kNoticeMaxTries) {
					g_noticePending = false;
					spdlog::warn("[panel] on-screen notice dropped: the load never finished fading ({} looks)",
						g_noticeTries);
					return;
				}
				ShowNoticeSoon();
				return;
			}
			g_noticePending = false;
			g_noticed = true;
			if (chargen) {
				RE::DebugMessageBox(g_notice.c_str());
				spdlog::info("[panel] on-screen notice, once this game session, as a message box over the RaceSex "
							 "Menu (Fader Menu {}, look {}): \"{}\"",
					fader, g_noticeTries, g_notice);
				return;
			}
			RE::SendHUDMessage::ShowHUDMessage(g_notice.c_str());
			spdlog::info("[panel] on-screen notice, once this game session, after the load's fade (look {}): \"{}\"",
				g_noticeTries, g_notice);
		}

		// Any thread. The notice is looked at from the game thread, a moment
		// later; one look in flight at a time.
		void ShowNoticeSoon()
		{
			if (g_noticeScheduled.exchange(true)) {
				return;
			}
			std::thread([]() {
				std::this_thread::sleep_for(kNoticeDelay);
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([]() {
						g_noticeScheduled = false;
						ShowNotice();
					});
				} else {
					g_noticeScheduled = false;
				}
			}).detach();
		}

		class FadeSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			static FadeSink* GetSingleton()
			{
				static FadeSink s_instance;
				return &s_instance;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event,
				RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (a_event && !a_event->opening && g_noticePending &&
					(a_event->menuName == RE::LoadingMenu::MENU_NAME || a_event->menuName == RE::FaderMenu::MENU_NAME)) {
					ShowNoticeSoon();
				}
				return RE::BSEventNotifyControl::kContinue;
			}

		private:
			FadeSink() = default;
		};

		// The Switcher's swap to RaceMenu, for a backend whose page hears the
		// exit chord itself (Magelight).
		void (*g_exitHandler)() = nullptr;

		// The backend's page is in this install: the package was made for it.
		bool PagePresent(Backend& a_backend)
		{
			std::error_code ec;
			return std::filesystem::exists(a_backend.PanelFile(), ec);
		}

		Backend* Live()
		{
			return g_backend && g_backend->Exists() ? g_backend : nullptr;
		}

		// The page says hello when its script starts, and the answer tells it
		// which DLL it is talking to and whether they speak the same
		// protocol. A page that gets no answer at all knows the bridge is
		// down; a page that gets compatible = false knows it is out of date.
		void OnHello(const nlohmann::json& a_data)
		{
			std::uint32_t pageProtocol = 0;
			if (a_data.contains("protocol") && a_data["protocol"].is_number_unsigned()) {
				pageProtocol = a_data["protocol"].get<std::uint32_t>();
			}

			std::string pageVersion = "?";
			if (a_data.contains("page") && a_data["page"].is_string()) {
				pageVersion = a_data["page"].get<std::string>();
			}

			const bool compatible = pageProtocol == Bridge::kProtocolVersion;
			spdlog::info("[panel] hello from page {} speaking protocol v{} - {}", pageVersion, pageProtocol,
				compatible ? "compatible" : "INCOMPATIBLE");

			Bridge::Send("hello", {
				{ "dll", Version::kString },
				{ "protocol", Bridge::kProtocolVersion },
				{ "compatible", compatible },
				{ "visible", g_visible },
				{ "backend", BackendName() },
#ifdef LIFECAST_VR
				// D385: the page hides the controls that only move the camera.
				{ "vr", true },
#endif
			});
		}

#ifdef LIFECAST_VR
		// D385: where the first laser presses landed on the page (panel.js
		// sends the first 40, in VR only). Logged, never acted on.
		void OnVrClick(const nlohmann::json& a_data)
		{
			spdlog::info("[vrclick] {}", a_data.dump());
		}
#endif

		// The page says what it drew for the card, read from its own DOM: the
		// backend's state in the log is the backend's, this is the page's.
		void OnCardState(const nlohmann::json& a_data)
		{
			spdlog::info("[panel] card state from the page: {}", a_data.dump());
			if (auto* b = Live()) {
				b->LogState("card state read");
			}
		}

		// A backend applies hide and unfocus late (Prisma), so the read in the
		// same call as the hide does not say where the focus ended up. This
		// one is taken off the game thread's clock and logged on it.
		constexpr auto kLateRead = std::chrono::milliseconds(500);

		void LogState(const char* a_what);

		void LogStateLater(const char* a_what)
		{
			std::thread([a_what]() {
				std::this_thread::sleep_for(kLateRead);
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([a_what]() { LogState(a_what); });
				}
			}).detach();
		}

		void LogState(const char* a_what)
		{
			if (auto* b = Live()) {
				b->LogState(a_what);
			} else {
				spdlog::info("[panel] {} - no page", a_what);
			}
		}
	}

	void Init()
	{
		Bridge::On("hello", &OnHello);
#ifdef LIFECAST_VR
		Bridge::On("vr-click", &OnVrClick);
#endif
		Bridge::On("card-state", &OnCardState);
		// undokeys.js: one line per Ctrl+Z / Ctrl+Y the page received, with
		// what it did with it (1.5 E5, D283). The bridge already logs every
		// page message raw; this only keeps the type from being "unknown".
		Bridge::On("undo-key", [](const nlohmann::json&) {});
		// pad.js: one line per arrow key or Enter the page received, with what
		// it did with it (1.8.0 E17). Logged raw by the bridge, as above.
		Bridge::On("nav-key", [](const nlohmann::json&) {});
	}

	void OnInputLoaded()
	{
		PrismaStart();
		MagelightStart("kInputLoaded");
	}

	void Choose()
	{
		if (g_chosen) {
			return;
		}
		g_chosen = true;

		// The second chance Magelight's registration gets, for an install
		// where it was not ready at kInputLoaded.
		MagelightStart("kDataLoaded");

		const auto setting = Core::Settings::Backend();

		std::string answered;
		for (const auto& row : kTable) {
			auto&      b = row.get();
			const bool page = PagePresent(b);
			const bool ok = b.Available();
			answered += fmt::format("{}{} {}/{}", answered.empty() ? "" : ", ", row.name, page ? "page" : "no page",
				ok ? "answered" : "absent");
		}

		const Row* forced = nullptr;
		if (setting != "auto") {
			for (const auto& row : kTable) {
				if (setting == row.name) {
					forced = &row;
				}
			}
		}

		// The one that is missing, when nothing is chosen: the forced one, or
		// under "auto" the first backend whose page this install has.
		Backend* missing = nullptr;
		if (forced) {
			auto& b = forced->get();
			if (b.Available()) {
				g_backend = &b;
			} else {
				missing = &b;
			}
		} else {
			for (const auto& row : kTable) {
				auto& b = row.get();
				if (!PagePresent(b)) {
					continue;
				}
				if (!missing) {
					missing = &b;
				}
				if (b.Available()) {
					g_backend = &b;
					missing = nullptr;
					break;
				}
			}
		}

		for (const auto& row : kTable) {
			if (&row.get() != g_backend) {
				row.get().StandDown();
			}
		}

		if (g_backend) {
			spdlog::info("[panel] backend: setting \"{}\" ({}) -> {}", setting, answered, g_backend->Name());
			if (!PagePresent(*g_backend)) {
				spdlog::warn("[panel] the chosen backend's page is not installed ({}) - the panel will be empty",
					g_backend->PanelFile());
			}
			return;
		}

		// No backend. Never another framework than the one the package is
		// for: its page is the only one installed. The modules stay off
		// (HasBackend()), and the player is told once per game session.
		const std::string why = missing ? fmt::format("{} is not loaded", missing->Framework()) :
		                                  std::string("no backend's page is installed");
		g_notice = missing ? fmt::format("Lifecast: {} is not installed - RaceMenu opens as usual", missing->Framework()) :
		                     std::string("Lifecast: its panel files are not installed - RaceMenu opens as usual");
		const auto line = fmt::format(
			"[panel] backend: setting \"{}\" ({}) -> none - {}; no other backend is tried, the Lifecast stays out of the "
			"way and RaceMenu opens as it always does",
			setting, answered, why);
		if (forced && std::string_view(forced->name) == "meridian") {
			// The one case the Meridian log line stays an error: the setting
			// asks for it by name.
			spdlog::error("{}", line);
		} else {
			spdlog::warn("{}", line);
		}

		// The notice waits for the load's fade (ShowNotice).
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(FadeSink::GetSingleton());
		}
	}

	bool HasBackend()
	{
		return g_backend != nullptr;
	}

	void OnGameLoaded()
	{
		if (!g_chosen || g_backend || g_noticed || g_notice.empty() || g_noticePending) {
			return;
		}
		// Not now: the load is still fading in (see ShowNotice). A close of
		// the Loading or Fader Menu brings it, and so does this, if neither
		// is up any more.
		g_noticePending = true;
		spdlog::info("[panel] on-screen notice waits for the load's fade: \"{}\"", g_notice);
		ShowNoticeSoon();
	}

	void SetExitHandler(void (*a_handler)())
	{
		g_exitHandler = a_handler;
	}

	void ExitChordHeard(const char* a_backend)
	{
		spdlog::info("[panel] the page heard the exit chord ({}) - the swap goes to the Switcher", a_backend);
		if (g_exitHandler) {
			g_exitHandler();
		}
	}

	const char* BackendName()
	{
		return g_backend ? g_backend->Name() : "none";
	}

	const char* PackageName()
	{
		const std::string_view name = BackendName();
		if (name == "prisma") {
			return "Prisma UI";
		}
		if (name == "magelight") {
			return "Magelight UI";
		}
		if (name == "smf") {
			return "SKSE Menu Framework";
		}
		if (name == "meridian") {
			return "Meridian UI";
		}
		return "no backend";
	}

	bool Ensure()
	{
		if (!g_chosen) {
			Choose();
		}
		if (!g_backend) {
			return false;
		}
		if (g_backend->Exists()) {
			return true;
		}
		LIFECAST_VR_BEFORE("view create (the backend's browser)");
		if (!g_backend->Create()) {
			return false;
		}
		g_visible = false;
		return true;
	}

	bool Exists()
	{
		return Live() != nullptr;
	}

	void SetVisible(bool a_visible)
	{
		auto* b = Live();
		if (!b) {
			return;
		}

		EndCard(*b);

		if (a_visible) {
			LIFECAST_VR_BEFORE("view shown");
			LIFECAST_VR_FILM_ENTRIES();
		}
		b->SetVisible(a_visible);
		g_visible = a_visible;
		LogState(a_visible ? "shown" : "hidden");
		if (!a_visible) {
			LogStateLater("hidden, read 500 ms later");
		}

		Bridge::Send("visibility", { { "visible", a_visible } });
		if (!a_visible) {
			ActorKey::Cancel("the panel was hidden");
		}
	}

	void SetVisibleQuiet(bool a_visible)
	{
		auto* b = Live();
		if (!b) {
			return;
		}
		EndCard(*b);
		b->SetVisible(a_visible);
		g_visible = a_visible;
		LogState(a_visible ? "shown (actor panel)" : "hidden (actor panel)");
		if (!a_visible) {
			LogStateLater("hidden (actor panel), read 500 ms later");
		}
	}

	void SetWorldPause(bool a_pause)
	{
		if (auto* b = Live()) {
			b->SetWorldPause(a_pause);
		}
	}

	bool IsVisible()
	{
		return Live() && g_visible;
	}

	void LogHiddenState(const char* a_what)
	{
		if (Live() && !g_visible && !g_card) {
			LogState(a_what);
		}
	}

	void ShowCard(const char* a_key)
	{
		auto* b = Live();
		if (!b) {
			return;
		}

		b->SetFocused(false);
		const bool pageDraws = b->ShowCard(a_key);
		g_visible = false;
		g_card = true;
		LogState("card shown");

		Bridge::Send("visibility", { { "visible", false } });
		ActorKey::Cancel("the panel was hidden");
		if (pageDraws) {
			Bridge::Send("card", { { "on", true }, { "key", a_key } });
		}
	}

	void ArmFocusChord(std::uint32_t a_key1, std::uint32_t a_key2)
	{
		if (auto* b = Live()) {
			b->ArmChord(a_key1, a_key2);
		}
	}

	void DisarmFocusChord()
	{
		if (auto* b = Live()) {
			b->DisarmChord();
		}
	}

	void RequestFocus()
	{
		if (auto* b = Live()) {
			b->SetFocused(true);
			LogState("focus requested");
		}
	}

	void ReleaseFocus()
	{
		if (auto* b = Live()) {
			b->SetFocused(false);
			LogState("focus released");
		}
	}

	bool IsFocused()
	{
		auto* b = Live();
		return b && b->IsFocused();
	}

	bool PageReady()
	{
		auto* b = Live();
		return b && b->PageReady();
	}

	void Post(const std::string& a_text)
	{
		if (auto* b = Live()) {
			b->Post(a_text.c_str());
		}
	}
}
