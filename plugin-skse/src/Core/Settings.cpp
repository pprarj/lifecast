// Settings.cpp
// Lifecast

#include "Core/Settings.h"

#include "Panel/ActorProtocol.h"
#include "Panel/Bridge.h"
#include "Panel/CursorSpeed.h"
#ifdef LIFECAST_VR
#	include "Panel/MagelightBackend.h"
#else
#	include "Panel/Cursor.h"
#endif

#include <fstream>
#include <sstream>

namespace Lifecast::Core::Settings
{
	namespace
	{
		using json = nlohmann::json;
		namespace fs = std::filesystem;

		// The version of the file's shape, written into it. A file with a
		// newer one is still read key by key: what this version knows is
		// kept, the rest is ignored.
		constexpr int kFileVersion = 1;

		struct Key
		{
			const char* name;
			json        fallback;
			bool (*accepts)(const json&);
		};

		bool IsSortOrder(const json& a_value)
		{
			return a_value.is_string() && (a_value == "name" || a_value == "time");
		}

		// Mirrors panel.js's SCALE_MIN/SCALE_MAX (H-5). The two are not the
		// same file by construction - this side only has to reject what would
		// crash CSS math, not police the UI's own bounds - but they are the
		// same NUMBERS today, and a future change to one is a change to both.
		bool IsPanelScale(const json& a_value)
		{
			return a_value.is_number() && a_value.get<double>() >= 0.8 && a_value.get<double>() <= 2.5;
		}

		// Every value under the key has to be a bool; the key names themselves
		// are section keys from the page, which this module does not know and
		// does not validate - an unknown one is simply a bit nobody reads yet.
		bool IsSectionsOpen(const json& a_value)
		{
			if (!a_value.is_object()) {
				return false;
			}
			for (const auto& [name, v] : a_value.items()) {
				if (!v.is_boolean()) {
					return false;
				}
			}
			return true;
		}

		bool IsBackend(const json& a_value)
		{
			return a_value.is_string() && (a_value == "auto" || a_value == "prisma" || a_value == "magelight" ||
				a_value == "meridian" || a_value == "smf");
		}

		// The SKSE Menu Framework view's input form (1.6 E2): "all" - the
		// window holds every input while it is focused, the stage is driven
		// by messages - or "hybrid" - the window holds the input only from a
		// press inside it to the release. Both were measured; "hybrid" is the
		// default, the one with the smaller visible effect (D289). The key
		// stays until the verdict on it.
		bool IsSmfInput(const json& a_value)
		{
			return a_value.is_string() && (a_value == "all" || a_value == "hybrid");
		}

		// D454, D455: the page's cursor speed, times the game's own.
		bool IsCursorSpeed(const json& a_value)
		{
			return a_value.is_number() && Panel::CursorSpeed::Valid(a_value.get<double>());
		}

		// D389: the NPC editor's key, F11 by default.
		constexpr std::int64_t kDefaultNpcKey = 0x57;

		// The actor panel's open key (1.7 E9): a DirectInput scan code, F10 by
		// default, never one the editor owns.
		bool IsActorPanelKey(const json& a_value)
		{
			return a_value.is_number_integer() && Panel::ActorProtocol::ValidOpenKey(a_value.get<std::int64_t>());
		}

		// The modifiers of the open key (1.7 E20): 1 Shift, 2 Ctrl, 4 Alt.
		bool IsActorPanelModifiers(const json& a_value)
		{
			return a_value.is_number_integer() && Panel::ActorProtocol::ValidModifiers(a_value.get<std::int64_t>());
		}

		// The VR DLL has no editor over an NPC (D434), so it knows no key for one,
		// and its pointer is the laser, so it has no cursor speed.
#ifdef LIFECAST_VR
		constexpr std::size_t kKeyCount = 7;
#else
		constexpr std::size_t kKeyCount = 10;
#endif
		const std::array<Key, kKeyCount> kKeys{ {
			{ "presetsSort", "name", &IsSortOrder },
			{ "panelScale", 1.0, &IsPanelScale },
			{ "sectionsOpen", json::object(), &IsSectionsOpen },
			{ "backend", "auto", &IsBackend },
			{ "smfInput", "hybrid", &IsSmfInput },
			{ "actorPanelKey", Panel::ActorProtocol::kDefaultOpenKey, &IsActorPanelKey },
			{ "actorPanelModifiers", 0, &IsActorPanelModifiers },
#ifndef LIFECAST_VR
			{ "npcEditorKey", kDefaultNpcKey, &IsActorPanelKey },
			{ "npcEditorModifiers", 0, &IsActorPanelModifiers },
			{ "cursorSpeed", Panel::CursorSpeed::kDefault, &IsCursorSpeed },
#endif
		} };

		// The two keys that only mean something together.
		bool IsOpenKeyPart(const std::string& a_name)
		{
			return a_name == "actorPanelKey" || a_name == "actorPanelModifiers" || a_name == "npcEditorKey" ||
			       a_name == "npcEditorModifiers";
		}

		json g_values = json::object();

		fs::path Path() { return fs::path(kFolder) / kFile; }

		json Defaults()
		{
			json out = json::object();
			for (const auto& k : kKeys) {
				out[k.name] = k.fallback;
			}
			return out;
		}

		const Key* Find(const std::string& a_name)
		{
			for (const auto& k : kKeys) {
				if (a_name == k.name) {
					return &k;
				}
			}
			return nullptr;
		}

		void Load()
		{
			g_values = Defaults();

			const auto      path = Path();
			std::error_code ec;
			if (!fs::is_regular_file(path, ec)) {
				spdlog::info("[settings] no {} - every value is its default", path.string());
				return;
			}

			std::ifstream in(path, std::ios::binary);
			std::stringstream text;
			text << in.rdbuf();
			json file;
			try {
				file = json::parse(text.str());
			} catch (const std::exception& e) {
				spdlog::warn("[settings] {} is not JSON ({}) - every value is its default; the file is left "
							 "until a value changes",
					path.string(), e.what());
				return;
			}
			if (!file.is_object()) {
				spdlog::warn("[settings] {} is not a JSON object - every value is its default; the file is left "
							 "until a value changes",
					path.string());
				return;
			}

			for (const auto& k : kKeys) {
				const auto it = file.find(k.name);
				if (it == file.end()) {
					continue;
				}
				if (k.accepts(*it)) {
					g_values[k.name] = *it;
				} else {
					spdlog::warn("[settings] {} = {} is not accepted - {} is used", k.name, it->dump(), k.fallback.dump());
				}
			}
			// Each of the two may be accepted and the pair still not (Alt + Tab).
			const auto pair = Panel::ActorProtocol::JudgeKey(g_values["actorPanelKey"].get<std::int64_t>(),
				g_values["actorPanelModifiers"].get<std::int64_t>());
			if (pair != Panel::ActorProtocol::KeyRefusal::kNone) {
				spdlog::warn("[settings] actorPanelKey {} with actorPanelModifiers {} is not accepted ({}) - F10 with none is used",
					g_values["actorPanelKey"].dump(), g_values["actorPanelModifiers"].dump(), Panel::ActorProtocol::WhyKey(pair));
				g_values["actorPanelKey"] = Panel::ActorProtocol::kDefaultOpenKey;
				g_values["actorPanelModifiers"] = 0;
			}
#ifndef LIFECAST_VR
			// D389: the NPC editor's pair, judged the same way, and never the
			// actor panel's pair (one key, two panels).
			{
				const auto k = g_values["npcEditorKey"].get<std::int64_t>();
				const auto m = g_values["npcEditorModifiers"].get<std::int64_t>();
				const auto r = Panel::ActorProtocol::JudgeKey(k, m);
				const bool clash = k == g_values["actorPanelKey"].get<std::int64_t>() &&
				                   m == g_values["actorPanelModifiers"].get<std::int64_t>();
				if (r != Panel::ActorProtocol::KeyRefusal::kNone || clash) {
					spdlog::warn("[settings] npcEditorKey {} with npcEditorModifiers {} is not accepted ({}) - F11 is used", k, m,
						clash ? "the actor panel's key" : Panel::ActorProtocol::WhyKey(r));
					g_values["npcEditorKey"] = kDefaultNpcKey;
					const bool f11Taken = g_values["actorPanelKey"].get<std::int64_t>() == kDefaultNpcKey &&
					                      g_values["actorPanelModifiers"].get<std::int64_t>() == 0;
					g_values["npcEditorModifiers"] = f11Taken ? Panel::ActorProtocol::kShift : 0;
				}
			}
#endif
			for (const auto& [name, value] : file.items()) {
				if (name != "version" && !Find(name)) {
					spdlog::info("[settings] {} is not a key this version knows - ignored", name);
				}
			}
			spdlog::info("[settings] read {} (version {}): {}", path.string(), file.value("version", 0),
				g_values.dump());
		}

		bool Write()
		{
			const auto      path = Path();
			const auto      temp = fs::path(kFolder) / (std::string(kFile) + ".tmp");
			std::error_code ec;
			fs::create_directories(kFolder, ec);
			if (ec) {
				spdlog::warn("[settings] {} could not be created ({}) - the value holds for this game only", kFolder,
					ec.message());
				return false;
			}

			json file = g_values;
			file["version"] = kFileVersion;
			{
				std::ofstream out(temp, std::ios::binary | std::ios::trunc);
				out << file.dump(2) << '\n';
				out.close();
				if (!out) {
					spdlog::warn("[settings] {} could not be written - the value holds for this game only",
						temp.string());
					fs::remove(temp, ec);
					return false;
				}
			}
			fs::rename(temp, path, ec);
			if (ec) {
				spdlog::warn("[settings] {} could not replace {} ({}) - the value holds for this game only",
					temp.string(), path.string(), ec.message());
				fs::remove(temp, ec);
				return false;
			}
			// Only the path that was asked for is logged, relative to the game
			// folder. Under Mod Organizer that folder is virtual and the file
			// lands where its virtual file system puts it (its overwrite
			// folder, for a file no mod ships) - a place this code never sees.
			// Resolving the path here would print the game folder, which is
			// where the file is NOT; so no absolute path is printed at all.
			spdlog::info("[settings] wrote {} (relative to the game folder; under a mod manager the file "
						 "is wherever its virtual file system put it)",
				path.string());
			return true;
		}

		void Send() { Panel::Bridge::Send("settings", g_values); }

		void OnGet(const json&) { Send(); }

		void OnSet(const json& a_data)
		{
			const auto name = a_data.is_object() && a_data.contains("key") && a_data["key"].is_string() ?
			                      a_data["key"].get<std::string>() :
			                      std::string();
			const auto* key = Find(name);
			if (!key) {
				spdlog::warn("[settings] settings-set for an unknown key \"{}\" - refused", name);
				Send();
				return;
			}
			if (IsOpenKeyPart(name)) {
				spdlog::warn("[settings] {} is set together with its pair (actor-key-set, npc-key-set), not by settings-set - refused", name);
				Send();
				return;
			}
			const auto value = a_data.contains("value") ? a_data["value"] : json();
			if (!key->accepts(value)) {
				spdlog::warn("[settings] {} = {} is not accepted - kept {}", name, value.dump(), g_values[name].dump());
				Send();
				return;
			}
			if (g_values[name] == value) {
				Send();
				return;
			}
			spdlog::info("[settings] {}: {} -> {}", name, g_values[name].dump(), value.dump());
			const json before = g_values[name];
			g_values[name] = value;
			Write();
			Send();
#ifndef LIFECAST_VR
			if (name == "cursorSpeed") {
				Panel::Cursor::SpeedChanged(before.is_number() ? before.get<double>() : Panel::CursorSpeed::kDefault,
					value.get<double>());
			}
#else
			(void)before;
#endif
#ifdef LIFECAST_VR
			// D385: in VR the size is the overlay's width (Panel/MagelightBackend.h).
			if (name == "panelScale") {
				Panel::MagelightVrPanelScale(value.get<double>(), "settings-set");
			}
#endif
		}

		bool g_installed = false;
	}

	void Install()
	{
		if (g_installed) {
			return;
		}
		Load();
		Panel::Bridge::On("settings-get", &OnGet);
		Panel::Bridge::On("settings-set", &OnSet);
		g_installed = true;
		spdlog::info("[settings] installed - {} key(s)", kKeys.size());
	}

	std::string Backend()
	{
		const auto it = g_values.find("backend");
		return it != g_values.end() && IsBackend(*it) ? it->get<std::string>() : std::string("auto");
	}

	std::string SmfInput()
	{
		const auto it = g_values.find("smfInput");
		return it != g_values.end() && IsSmfInput(*it) ? it->get<std::string>() : std::string("all");
	}

	double PanelScale()
	{
		const auto it = g_values.find("panelScale");
		return it != g_values.end() && IsPanelScale(*it) ? it->get<double>() : 1.0;
	}

	double CursorSpeed()
	{
		const auto it = g_values.find("cursorSpeed");
		return it != g_values.end() && IsCursorSpeed(*it) ? it->get<double>() : Panel::CursorSpeed::kDefault;
	}

	int ActorPanelKey()
	{
		const auto it = g_values.find("actorPanelKey");
		return it != g_values.end() && IsActorPanelKey(*it) ? it->get<int>() :
		                                                      static_cast<int>(Panel::ActorProtocol::kDefaultOpenKey);
	}

	int ActorPanelModifiers()
	{
		const auto it = g_values.find("actorPanelModifiers");
		return it != g_values.end() && IsActorPanelModifiers(*it) ? it->get<int>() : 0;
	}

	int NpcEditorKey()
	{
		const auto it = g_values.find("npcEditorKey");
		return it != g_values.end() && IsActorPanelKey(*it) ? it->get<int>() : static_cast<int>(kDefaultNpcKey);
	}

	int NpcEditorModifiers()
	{
		const auto it = g_values.find("npcEditorModifiers");
		return it != g_values.end() && IsActorPanelModifiers(*it) ? it->get<int>() : 0;
	}

	bool SetActorPanelKey(int a_dik, int a_modifiers)
	{
		spdlog::info("[settings] actorPanelKey: {} -> {}, actorPanelModifiers: {} -> {}", ActorPanelKey(), a_dik, ActorPanelModifiers(),
			a_modifiers);
		g_values["actorPanelKey"] = a_dik;
		g_values["actorPanelModifiers"] = a_modifiers;
		const bool written = Write();
		Send();
		return written;
	}

	bool SetNpcEditorKey(int a_dik, int a_modifiers)
	{
		spdlog::info("[settings] npcEditorKey: {} -> {}, npcEditorModifiers: {} -> {}", NpcEditorKey(), a_dik, NpcEditorModifiers(),
			a_modifiers);
		g_values["npcEditorKey"] = a_dik;
		g_values["npcEditorModifiers"] = a_modifiers;
		const bool written = Write();
		Send();
		return written;
	}
}
