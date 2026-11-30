// ActorKey.cpp
// Lifecast

#include "Panel/ActorKey.h"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include "Core/Settings.h"
#include "Edit/Likeness.h"
#include "Panel/ActorPanel.h"
#include "Panel/ActorProtocol.h"
#include "Panel/Bridge.h"

namespace Lifecast::Panel::ActorKey
{
	namespace
	{
		namespace Proto = ActorProtocol;
		using json = nlohmann::json;

		constexpr auto kListenFor = std::chrono::seconds(10);

		// The key in the low byte, the modifiers in the next.
		constexpr int Pack(int a_key, int a_modifiers) { return (a_key & 0xFF) | (a_modifiers << 8); }

		std::atomic<int> g_pair{ Pack(static_cast<int>(Proto::kDefaultOpenKey), 0) };
		std::atomic_bool g_listening = false;
		std::atomic<int> g_generation = 0;
		// When the last listening ended by a key, steady clock, ms.
		std::atomic<long long> g_heardAtMs{ -1000000 };
		constexpr long long    kAfterHeardMs = 300;

		long long NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// Ends the listening for the one that heard; false for the ones after it.
		bool TakeListening()
		{
			if (!g_listening) {
				return false;
			}
			g_heardAtMs = NowMs();
			return g_listening.exchange(false);
		}

		std::string g_why;  // the last refusal, until the next act. Game thread

		// The Likeness's key when it is known, 0 when it is not.
		int LikenessKey()
		{
			auto* p = Edit::Likeness::Provider();
			return p ? static_cast<int>(p->KnownHotkey()) : 0;
		}

		// What the game itself does with the key, whatever the modifiers: the
		// game's own controls have none. "" when it has no use for it - or more
		// than one, which the CommonLib does not answer.
		std::string GameUse(int a_key)
		{
			const auto* map = RE::ControlMap::GetSingleton();
			if (!map) {
				return {};
			}
			return std::string(map->GetUserEventName(static_cast<std::uint32_t>(a_key), RE::INPUT_DEVICE::kKeyboard));
		}

		json State()
		{
			const auto  p = Current();
			const auto  use = GameUse(p.key);
			std::string warn;
			if (!use.empty()) {
				const auto* k = KeyTable::Find(p.key);
				warn = "The game uses " + std::string(k ? k->name : "this key") + " for \"" + use + "\".";
			}
			return { { "key", p.key }, { "modifiers", p.modifiers }, { "text", Proto::KeyText(p.key, p.modifiers) },
				{ "listening", g_listening.load() }, { "why", g_why }, { "warn", warn } };
		}

		void Say()
		{
			Bridge::Send("actor-key", State());
		}

		void Apply(int a_key, int a_modifiers, const char* a_from)
		{
			const auto was = Current();
			const auto r = Proto::JudgeKey(a_key, a_modifiers, LikenessKey());
			if (r != Proto::KeyRefusal::kNone) {
				g_why = Proto::WhyKey(r);
				spdlog::info("[actor] open key refused ({}): 0x{:X} with modifiers {} - {} - stays {}", a_from, a_key, a_modifiers, g_why,
					Proto::KeyText(was.key, was.modifiers));
				Say();
				return;
			}
			g_why.clear();
			if (a_key == was.key && a_modifiers == was.modifiers) {
				Say();
				return;
			}
			g_pair = Pack(a_key, a_modifiers);
			spdlog::info("[actor] open key now {} (0x{:X}, modifiers {}) from {}, was {} (0x{:X}, modifiers {})",
				Proto::KeyText(a_key, a_modifiers), a_key, a_modifiers, a_from, Proto::KeyText(was.key, was.modifiers), was.key,
				was.modifiers);
			if (!Core::Settings::SetActorPanelKey(a_key, a_modifiers)) {
				g_why = "It could not be saved: it holds until the game is closed.";
			}
			Say();
		}

		// A key heard, with the listening already ended. Game thread.
		void Heard(int a_dik, const char* a_from)
		{
			if (a_dik == 0x01) {
				spdlog::info("[actor] open key: listening ended by Esc ({})", a_from);
				Say();
				return;
			}
			Apply(a_dik, Current().modifiers, a_from);
		}

		void OnListen(const json& a_data)
		{
			const auto it = a_data.is_object() ? a_data.find("on") : a_data.end();
			const bool on = it != a_data.end() && it->is_boolean() && it->get<bool>();
			if (!on) {
				Cancel("the panel asked");
				return;
			}
			auto* ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME)) {
				spdlog::warn("[actor] open key: not listening - the editor is not open");
				Say();
				return;
			}
			if (g_listening) {
				Say();
				return;
			}
			g_why.clear();
			// The sink that hears the key has to be the first, so nothing else
			// acts on it.
			ActorPanel::EnsureInputSinkFirst("key capture");
			const int generation = ++g_generation;
			g_listening = true;
			spdlog::info("[actor] open key: listening for the next key");
			std::thread([generation]() {
				std::this_thread::sleep_for(kListenFor);
				if (auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([generation]() {
						if (generation == g_generation.load()) {
							Cancel("no key in ten seconds");
						}
					});
				}
			}).detach();
			Say();
		}

		void OnHeard(const json& a_data)
		{
			int dik = 0;
			if (a_data.is_object()) {
				if (const auto it = a_data.find("code"); it != a_data.end() && it->is_string()) {
					dik = KeyTable::FromCode(it->get<std::string>());
				} else if (const auto d = a_data.find("dik"); d != a_data.end() && d->is_number_integer()) {
					dik = d->get<int>();
				}
			}
			if (Proto::ModifierBit(dik)) {
				return;
			}
			if (!TakeListening()) {
				return;  // another ear was first
			}
			// 0: a key with a name this DLL does not have - refused as any other.
			Heard(dik, "the panel");
		}

		void OnSet(const json& a_data)
		{
			const auto it = a_data.is_object() ? a_data.find("modifiers") : a_data.end();
			if (it == a_data.end() || !it->is_number_integer()) {
				spdlog::warn("[actor] actor-key-set without modifiers - ignored");
				Say();
				return;
			}
			g_listening = false;
			const auto m = it->get<std::int64_t>();
			Apply(Current().key, Proto::ValidModifiers(m) ? static_cast<int>(m) : -1, "the boxes");
		}

		void OnReset(const json&)
		{
			g_listening = false;
			Apply(static_cast<int>(Proto::kDefaultOpenKey), 0, "Reset");
		}
	}

	Pair Current()
	{
		const int v = g_pair.load();
		return { v & 0xFF, v >> 8 };
	}

	bool Listening()
	{
		return g_listening;
	}

	bool Capturing()
	{
		return g_listening || NowMs() - g_heardAtMs.load() < kAfterHeardMs;
	}

	void HeardFromGame(int a_dik)
	{
		if (Proto::ModifierBit(a_dik) || !TakeListening()) {
			return;
		}
		if (auto* tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask([a_dik]() { Heard(a_dik, "the game's input"); });
		}
	}

	void Cancel(const char* a_why)
	{
		if (!g_listening.exchange(false)) {
			return;
		}
		spdlog::info("[actor] open key: listening ended ({})", a_why);
		Say();
	}

	void Install()
	{
		g_pair = Pack(Core::Settings::ActorPanelKey(), Core::Settings::ActorPanelModifiers());
		Bridge::On("actor-key-get", [](const json&) { Say(); });
		Bridge::On("actor-key-listen", [](const json& d) { OnListen(d); });
		Bridge::On("actor-key-heard", [](const json& d) { OnHeard(d); });
		Bridge::On("actor-key-set", [](const json& d) { OnSet(d); });
		Bridge::On("actor-key-reset", [](const json& d) { OnReset(d); });
	}
}
