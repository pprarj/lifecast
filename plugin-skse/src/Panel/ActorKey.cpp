// ActorKey.cpp
// Lifecast

#include "Panel/ActorKey.h"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include "Core/Settings.h"
#include "Edit/Likeness.h"
#include "Edit/NpcProtocol.h"
#include "Panel/ActorPanel.h"
#include "Panel/ActorProtocol.h"
#include "Panel/Bridge.h"

namespace Lifecast::Panel::ActorKey
{
	namespace
	{
		namespace Proto = ActorProtocol;
		namespace NpcProto = Edit::NpcProtocol;
		using json = nlohmann::json;

		constexpr auto kListenFor = std::chrono::seconds(10);

		// The key in the low byte, the modifiers in the next.
		constexpr int Pack(int a_key, int a_modifiers) { return (a_key & 0xFF) | (a_modifiers << 8); }

		// One key the player sets in Settings: the actor panel's (D365) or the
		// NPC editor's (D391). Same rules, same messages under its own prefix.
		struct Slot
		{
			const char*      log;     // "[actor] open key" / "[npc] editor key"
			const char*      prefix;  // "actor-key" / "npc-key": the messages
			std::atomic<int> pair{ 0 };
			std::string      why;     // the last refusal, until the next act. Game thread
		};

		Slot g_actor{ "[actor] open key", "actor-key" };
		Slot g_npc{ "[npc] editor key", "npc-key" };

		std::atomic_bool g_listening = false;
		std::atomic<Slot*> g_listener{ nullptr };  // which slot listens
		std::atomic<int> g_generation = 0;
		// When the last listening ended by a key, steady clock, ms.
		std::atomic<long long> g_heardAtMs{ -1000000 };
		constexpr long long    kAfterHeardMs = 300;

		Pair Unpack(int a_v) { return { a_v & 0xFF, a_v >> 8 }; }

		Slot& Other(const Slot& a_s) { return &a_s == &g_actor ? g_npc : g_actor; }

		long long NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// Ends the listening for the one that heard; nullptr for the ones after it.
		Slot* TakeListening()
		{
			if (!g_listening) {
				return nullptr;
			}
			g_heardAtMs = NowMs();
			return g_listening.exchange(false) ? g_listener.load() : nullptr;
		}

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

		// The default of a slot: F10 alone for the actor panel; F11 alone for the
		// NPC editor, or Shift + F11 when the actor panel has F11 alone.
		Pair Default(const Slot& a_s)
		{
			if (&a_s == &g_actor) {
				return { static_cast<int>(Proto::kDefaultOpenKey), 0 };
			}
			const auto actor = Unpack(g_actor.pair.load());
			const int  f11 = static_cast<int>(NpcProto::kDefaultKey);
			return { f11, actor.key == f11 && actor.modifiers == 0 ? Proto::kShift : 0 };
		}

		json State(const Slot& a_s)
		{
			const auto  p = Unpack(a_s.pair.load());
			const auto  use = GameUse(p.key);
			std::string warn;
			if (!use.empty()) {
				const auto* k = KeyTable::Find(p.key);
				warn = "The game uses " + std::string(k ? k->name : "this key") + " for \"" + use + "\".";
			}
			const auto d = Default(a_s);
			return { { "key", p.key }, { "modifiers", p.modifiers }, { "text", Proto::KeyText(p.key, p.modifiers) },
				{ "listening", g_listening.load() && g_listener.load() == &a_s }, { "why", a_s.why }, { "warn", warn },
				{ "reset", Proto::KeyText(d.key, d.modifiers) } };
		}

		void Say(const Slot& a_s)
		{
			Bridge::Send(a_s.prefix, State(a_s));
		}

		// Why a_key with a_modifiers may not be this slot's pair; "" when it may.
		std::string Judge(const Slot& a_s, int a_key, int a_modifiers)
		{
			const auto r = Proto::JudgeKey(a_key, a_modifiers, LikenessKey());
			const auto other = Unpack(Other(a_s).pair.load());
			if (&a_s == &g_npc) {
				const auto n = NpcProto::JudgeKey(r != Proto::KeyRefusal::kNone, a_key, a_modifiers, other.key, other.modifiers);
				if (n == NpcProto::KeyRefusal::kActorPanel) {
					return NpcProto::WhyActorPanel();
				}
				if (n == NpcProto::KeyRefusal::kBase) {
					return r == Proto::KeyRefusal::kEscape ? "Esc cannot open the character editor." : Proto::WhyKey(r);
				}
				return {};
			}
			if (r != Proto::KeyRefusal::kNone) {
				return Proto::WhyKey(r);
			}
			if (NpcProto::kInThisDll && a_key == other.key && a_modifiers == other.modifiers) {
				return "This key opens the character editor. Add Shift, Ctrl or Alt to it, or choose another.";
			}
			return {};
		}

		void Apply(Slot& a_s, int a_key, int a_modifiers, const char* a_from)
		{
			const auto  was = Unpack(a_s.pair.load());
			const auto  why = Judge(a_s, a_key, a_modifiers);
			if (!why.empty()) {
				a_s.why = why;
				spdlog::info("{} refused ({}): 0x{:X} with modifiers {} - {} - stays {}", a_s.log, a_from, a_key, a_modifiers, a_s.why,
					Proto::KeyText(was.key, was.modifiers));
				Say(a_s);
				return;
			}
			a_s.why.clear();
			if (a_key == was.key && a_modifiers == was.modifiers) {
				Say(a_s);
				return;
			}
			a_s.pair = Pack(a_key, a_modifiers);
			spdlog::info("{} now {} (0x{:X}, modifiers {}) from {}, was {} (0x{:X}, modifiers {})", a_s.log,
				Proto::KeyText(a_key, a_modifiers), a_key, a_modifiers, a_from, Proto::KeyText(was.key, was.modifiers), was.key,
				was.modifiers);
			const bool saved = &a_s == &g_actor ? Core::Settings::SetActorPanelKey(a_key, a_modifiers) :
			                                      Core::Settings::SetNpcEditorKey(a_key, a_modifiers);
			if (!saved) {
				a_s.why = "It could not be saved: it holds until the game is closed.";
			}
			Say(a_s);
		}

		// A key heard, with the listening already ended. Game thread.
		void Heard(Slot& a_s, int a_dik, const char* a_from)
		{
			if (a_dik == 0x01) {
				spdlog::info("{}: listening ended by Esc ({})", a_s.log, a_from);
				Say(a_s);
				return;
			}
			Apply(a_s, a_dik, Unpack(a_s.pair.load()).modifiers, a_from);
		}

		void OnListen(Slot& a_s, const json& a_data)
		{
			const auto it = a_data.is_object() ? a_data.find("on") : a_data.end();
			const bool on = it != a_data.end() && it->is_boolean() && it->get<bool>();
			if (!on) {
				if (g_listener.load() == &a_s) {
					Cancel("the panel asked");
				} else {
					Say(a_s);
				}
				return;
			}
			auto* ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME)) {
				spdlog::warn("{}: not listening - the editor is not open", a_s.log);
				Say(a_s);
				return;
			}
			if (g_listening) {
				if (g_listener.load() != &a_s) {
					// One key is listened for at a time: the other one stops.
					Cancel("the other key asked");
				} else {
					Say(a_s);
					return;
				}
			}
			a_s.why.clear();
			// The sink that hears the key has to be the first, so nothing else
			// acts on it.
			ActorPanel::EnsureInputSinkFirst("key capture");
			const int generation = ++g_generation;
			g_listener = &a_s;
			g_listening = true;
			spdlog::info("{}: listening for the next key", a_s.log);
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
			Say(a_s);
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
			auto* s = TakeListening();
			if (!s) {
				return;  // another ear was first
			}
			// 0: a key with a name this DLL does not have - refused as any other.
			Heard(*s, dik, "the panel");
		}

		void OnSet(Slot& a_s, const json& a_data)
		{
			const auto it = a_data.is_object() ? a_data.find("modifiers") : a_data.end();
			if (it == a_data.end() || !it->is_number_integer()) {
				spdlog::warn("{}: {}-set without modifiers - ignored", a_s.log, a_s.prefix);
				Say(a_s);
				return;
			}
			if (g_listener.load() == &a_s) {
				g_listening = false;
			}
			const auto m = it->get<std::int64_t>();
			Apply(a_s, Unpack(a_s.pair.load()).key, Proto::ValidModifiers(m) ? static_cast<int>(m) : -1, "the boxes");
		}

		void OnReset(Slot& a_s)
		{
			if (g_listener.load() == &a_s) {
				g_listening = false;
			}
			const auto d = Default(a_s);
			Apply(a_s, d.key, d.modifiers, "Reset");
		}

		// The bridge takes plain function pointers: one set per slot.
		template <Slot* S>
		void Register()
		{
			const std::string p = S->prefix;
			Bridge::On(p + "-get", [](const json&) { Say(*S); });
			Bridge::On(p + "-listen", [](const json& d) { OnListen(*S, d); });
			Bridge::On(p + "-heard", [](const json& d) { OnHeard(d); });
			Bridge::On(p + "-set", [](const json& d) { OnSet(*S, d); });
			Bridge::On(p + "-reset", [](const json&) { OnReset(*S); });
		}
	}

	Pair Current()
	{
		return Unpack(g_actor.pair.load());
	}

	Pair CurrentNpc()
	{
		return Unpack(g_npc.pair.load());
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
		if (Proto::ModifierBit(a_dik)) {
			return;
		}
		auto* s = TakeListening();
		if (!s) {
			return;
		}
		if (auto* tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask([s, a_dik]() { Heard(*s, a_dik, "the game's input"); });
		}
	}

	void Cancel(const char* a_why)
	{
		auto* s = g_listener.load();
		if (!g_listening.exchange(false)) {
			return;
		}
		if (!s) {
			s = &g_actor;
		}
		spdlog::info("{}: listening ended ({})", s->log, a_why);
		Say(*s);
	}

	void Install()
	{
		g_actor.pair = Pack(Core::Settings::ActorPanelKey(), Core::Settings::ActorPanelModifiers());
		Register<&g_actor>();
		if constexpr (NpcProto::kInThisDll) {
			g_npc.pair = Pack(Core::Settings::NpcEditorKey(), Core::Settings::NpcEditorModifiers());
			Register<&g_npc>();
		}
	}
}
