// VrLog.cpp
// Lifecast - the Skyrim VR first-run trail (D383). See VrLog.h.
//
// Compiled only into the VR DLL (CMakeLists.txt, LIFECAST_VR).

#include "Core/VrLog.h"

#include "Version.h"

#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>

namespace Lifecast::Core::VrLog
{
	namespace
	{
		std::mutex            g_lock;
		std::set<std::string> g_before;
		std::set<std::string> g_cameraOff;
		std::atomic<bool>     g_filmAsked{ false };

		// Every film entry the Lifecast reads, by the path it reads it at.
		// The modules that read each one are in the comment next to it.
		constexpr std::array kFilmPaths{
			"_root.RaceSexMenuBaseInstance",                                            // Stage
			"_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance",                      // RaceMenuTabs, FilmSliders, FilmPaint
			"_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance.itemList",             // RaceMenuFilm, FilmSliders
			"_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance.itemList._entryList",  // RaceMenuFilm
			"_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance.racePanel.itemList",   // RaceMenuFilm (race list)
			"_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance.makeupList",           // Overlays
			"_root.RaceSexMenuBaseInstance.RaceSexPanelsInstance.presetEditor",         // Switcher, Preset Load and Save
			"_global.gfx.io.GameDelegate",                                              // FilmSliders, RaceMenuFilm callbacks
			"_global.skse",                                                             // FilmSliders
			"_global.skse.plugins.CharGen",                                             // Stage
			"_global.skyui.util.Translator",                                            // FilmSliders
		};

		// The CharGen calls the Stage needs (Stage.cpp kCalls).
		constexpr std::array kCharGenCalls{ "GetRaceSexCameraPos", "SetRaceSexCameraPos", "GetPlayerPosition",
			"GetPlayerRotation", "SetPlayerRotation" };

		const char* TypeName(const RE::GFxValue& a_v)
		{
			if (a_v.IsUndefined()) {
				return "undefined";
			}
			if (a_v.IsNull()) {
				return "null";
			}
			if (a_v.IsDisplayObject()) {
				return "display object";
			}
			if (a_v.IsArray()) {
				return "array";
			}
			if (a_v.IsObject()) {
				return "object";
			}
			return "value";
		}

		void FilmEntriesNow()
		{
			auto* ui = RE::UI::GetSingleton();
			auto  menu = ui ? ui->GetMenu<RE::RaceSexMenu>() : RE::GPtr<RE::RaceSexMenu>();
			auto* movie = menu ? menu->uiMovie.get() : nullptr;
			if (!movie) {
				spdlog::warn("[vr] film entries: no RaceSex Menu movie (menu {}) - nothing checked", menu != nullptr);
				return;
			}
			const auto* def = movie->GetMovieDef();
			const char* url = def ? def->GetFileURL() : nullptr;
			spdlog::info("[vr] film entries: the RaceSex Menu movie is '{}'", url ? url : "?");

			std::size_t found = 0;
			for (const auto* path : kFilmPaths) {
				RE::GFxValue v;
				const bool   got = movie->GetVariable(&v, path);
				const bool   ok = got && !v.IsUndefined() && !v.IsNull();
				if (ok) {
					++found;
				}
				spdlog::info("[vr] film entry {}: {} ({})", path, ok ? "FOUND" : "MISSING", got ? TypeName(v) : "not read");
				if (ok && v.IsArray()) {
					spdlog::info("[vr] film entry {}: {} elements", path, v.GetArraySize());
				}
			}
			spdlog::info("[vr] film entries: {} of {} found", found, kFilmPaths.size());

			RE::GFxValue cg;
			if (movie->GetVariable(&cg, "_global.skse.plugins.CharGen") && cg.IsObject()) {
				std::size_t calls = 0;
				for (const auto* fn : kCharGenCalls) {
					const bool has = cg.HasMember(fn);
					calls += has ? 1 : 0;
					spdlog::info("[vr] CharGen.{}: {}", fn, has ? "FOUND" : "MISSING");
				}
				spdlog::info("[vr] CharGen calls: {} of {} found", calls, kCharGenCalls.size());
			}
		}
	}

	void Runtime(const SKSE::LoadInterface* a_skse)
	{
		const auto runtime = a_skse ? a_skse->RuntimeVersion().string(".") : std::string("?");
		const auto module = REL::Module::get().version().string(".");
		spdlog::info("[vr] runtime {} (module {}), IsVR {} - this is the Skyrim VR DLL of {} v{} (D383)", runtime, module,
			REL::Module::IsVR(), Lifecast::Version::kProjectName, Lifecast::Version::kString);
	}

	void Before(const char* a_what)
	{
		{
			std::scoped_lock l{ g_lock };
			if (!g_before.emplace(a_what).second) {
				return;
			}
		}
		spdlog::info("[vr] before the first {}", a_what);
	}

	bool CameraOff(const char* a_what)
	{
		bool first = false;
		{
			std::scoped_lock l{ g_lock };
			first = g_cameraOff.emplace(a_what).second;
		}
		if (first) {
			spdlog::info("[vr] Stage: {} skipped - the menu camera is not touched in VR (D383); the body turn still runs",
				a_what);
		}
		return true;
	}

	void FilmEntries()
	{
		if (g_filmAsked.exchange(true)) {
			return;
		}
		if (auto* tasks = SKSE::GetTaskInterface()) {
			tasks->AddUITask([]() { FilmEntriesNow(); });
		} else {
			spdlog::warn("[vr] film entries: no task interface - not checked");
		}
	}

	void InputSeen(const RE::InputEvent* a_event)
	{
		if (!a_event) {
			return;
		}
		const auto* button = a_event->AsButtonEvent();
		if (!button || !button->IsDown()) {
			return;
		}
		// Eight presses per device: enough to see what the direction pad is.
		static std::mutex                               lock;
		static std::map<std::uint32_t, std::uint32_t>   seen;
		const auto                                      device = static_cast<std::uint32_t>(a_event->GetDevice());
		std::uint32_t                                   n = 0;
		{
			std::scoped_lock l{ lock };
			n = ++seen[device];
		}
		if (n > 8) {
			return;
		}
		const auto& user = button->GetUserEvent();
		spdlog::info("[vr] input with the panel focused: device {} id 0x{:X} user event '{}' (#{} of this device; the "
					 "page hears only the keyboard through the framework and the gamepad through the pad sink)",
			device, button->GetIDCode(), user.c_str() ? user.c_str() : "", n);
	}
}
