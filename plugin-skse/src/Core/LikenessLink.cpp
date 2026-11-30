// LikenessLink.cpp
// Lifecast

#include "Core/LikenessLink.h"

#include "Edit/Likeness.h"
#include "Edit/Session.h"
#include "Panel/Bridge.h"
#include "Panel/Panel.h"

#include <atomic>
#include <chrono>
#include <unordered_map>

#include "likeness-api/LikenessAPI.h"

namespace Lifecast::Core::LikenessLink
{
	namespace
	{
		using json = nlohmann::json;
		using Clock = std::chrono::steady_clock;
		namespace API = ::LikenessAPI;

		API::IPluginInterface* g_interface = nullptr;  // written by the Likeness
		std::atomic<bool>      g_ready{ false };
		bool                   g_requested = false;
		bool                   g_hostRegistered = false;
		Clock::time_point      g_requestedAt{};

		long long SinceRequest()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_requestedAt).count();
		}

		// Our id of a request -> the Likeness's. Refine and Cancel speak the
		// Likeness's ids; the section speaks ours. Game thread only.
		std::unordered_map<std::uint32_t, std::uint32_t> g_theirs;

		// The host the Likeness's hotkey calls. False: the Likeness opens its own
		// panel. True only when the Lifecast's page is on screen and the editor
		// is open.
		class Host : public API::IHost
		{
		public:
			bool ShowSection() override
			{
				const bool can = Panel::HasBackend() && std::string_view(Panel::BackendName()) != "smf" &&
				                 Edit::Session::MenuOpen() && Panel::IsVisible() && Panel::PageReady() && g_ready;
				spdlog::info("[likeness-link] ShowSection asked by the Likeness: {}", can ? "shown here" : "refused, the Likeness opens its own panel");
				if (can) {
					Panel::Bridge::Send("likeness-show", json::object(), true);
				}
				return can;
			}
		};
		Host g_host;

		// The Likeness answers on the game thread, later than the call (its header).
		struct Context
		{
			std::uint32_t        id;
			Edit::Likeness::Reply reply;
		};

		void OnResult(std::uint32_t a_theirId, const char* a_json, void* a_user)
		{
			std::unique_ptr<Context> ctx(static_cast<Context*>(a_user));
			spdlog::info("[likeness-link] answer to #{} (the Likeness's id {}), {} chars", ctx->id, a_theirId,
				a_json ? std::strlen(a_json) : 0);
			ctx->reply(a_json ? std::string(a_json) : std::string("{}"));
		}

		// The Likeness refused to take the request at all (id 0): the section is
		// told the same way an answer would tell it.
		void Refused(Edit::Likeness::Reply a_reply, const char* a_why)
		{
			if (auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([a_reply, why = std::string(a_why)]() {
					a_reply(json({ { "ok", false }, { "why", why } }).dump());
				});
			}
		}

		void Notify()
		{
			if (auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([]() {
					RegisterHost();
					Edit::Likeness::ReadinessChanged();
				});
			}
		}

		class Listener : public API::IReadinessListener
		{
		public:
			void LikenessIsReady() override
			{
				g_ready = true;
				spdlog::info("[likeness-link] LikenessIsReady, {} ms after the request (Likeness {})", SinceRequest(),
					g_interface ? g_interface->GetLikenessVersion() : "?");
				Notify();
			}
			void LikenessIsNoLongerReady() override
			{
				g_ready = false;
				spdlog::info("[likeness-link] LikenessIsNoLongerReady, {} ms after the request", SinceRequest());
				Notify();
			}
		};
		Listener g_listener;  // the Likeness keeps the pointer for the life of the process

		class Link : public Edit::Likeness::IProvider
		{
		public:
			bool Ready() override { return g_interface && g_ready; }

			// Only the Magelight page reads it (6b): a host registered, and what
			// KnownHotkey asks for.
			std::uint32_t Hotkey() override
			{
				if (!g_hostRegistered || std::string_view(Panel::BackendName()) != "magelight") {
					return 0;
				}
				return KnownHotkey();
			}

			// An interface of version 2 or later, and the Likeness knowing its key.
			std::uint32_t KnownHotkey() override
			{
				if (!g_interface || g_interface->GetPluginAPIVersion() < API::PluginAPIVersion::v2) {
					return 0;
				}
				std::uint32_t scancode = 0;
				std::uint32_t modifiers = 0;
				if (!g_interface->GetHotkey(&scancode, &modifiers) || modifiers != 0) {
					return 0;
				}
				return scancode;
			}

			void Generate(std::uint32_t a_id, const std::string& a_text, Edit::Likeness::Reply a_reply) override
			{
				auto* ctx = new Context{ a_id, a_reply };
				Track(a_id, g_interface->Generate(a_text.c_str(), &OnResult, ctx), ctx, std::move(a_reply));
			}

			void Refine(std::uint32_t a_id, std::uint32_t a_previousId, const std::string& a_text,
				Edit::Likeness::Reply a_reply) override
			{
				const auto prev = g_theirs.find(a_previousId);
				if (prev == g_theirs.end()) {
					Refused(std::move(a_reply), "unknown-id");
					return;
				}
				auto* ctx = new Context{ a_id, a_reply };
				Track(a_id, g_interface->Refine(prev->second, a_text.c_str(), &OnResult, ctx), ctx, std::move(a_reply));
			}

			void Random(std::uint32_t a_id, Edit::Likeness::Reply a_reply) override
			{
				auto* ctx = new Context{ a_id, a_reply };
				Track(a_id, g_interface->Random(&OnResult, ctx), ctx, std::move(a_reply));
			}

			void Cancel(std::uint32_t a_id) override
			{
				const auto it = g_theirs.find(a_id);
				const bool cancelled = it != g_theirs.end() && g_interface->Cancel(it->second);
				spdlog::info("[likeness-link] cancel of #{}: the Likeness says it was pending: {}", a_id, cancelled);
			}

			// Version 3 (header: call them only when GetPluginAPIVersion() >= v3).
			bool Full() override
			{
				return g_interface && g_interface->GetPluginAPIVersion() >= API::PluginAPIVersion::v3;
			}

			void Parse(std::uint32_t a_id, const std::string& a_text, Edit::Likeness::Reply a_reply) override
			{
				auto* ctx = new Context{ a_id, a_reply };
				Track(a_id, g_interface->Parse(a_text.c_str(), &OnResult, ctx), ctx, std::move(a_reply));
			}

			void FromSpec(std::uint32_t a_id, const std::string& a_spec, Edit::Likeness::Reply a_reply) override
			{
				auto* ctx = new Context{ a_id, a_reply };
				Track(a_id, g_interface->GenerateFromSpec(a_spec.c_str(), &OnResult, ctx), ctx, std::move(a_reply));
			}

			void Next(std::uint32_t a_id, std::uint32_t a_previousId, const std::string& a_slot,
				Edit::Likeness::Reply a_reply) override
			{
				const auto prev = g_theirs.find(a_previousId);
				if (prev == g_theirs.end()) {
					Refused(std::move(a_reply), "unknown-id");
					return;
				}
				auto* ctx = new Context{ a_id, a_reply };
				Track(a_id, g_interface->Next(prev->second, a_slot.c_str(), &OnResult, ctx), ctx, std::move(a_reply));
			}

			json SettingsSchema() override { return ParseJson(g_interface->SettingsSchema()); }
			json SettingsGet() override { return ParseJson(g_interface->SettingsGet()); }

			// The Likeness takes the value as text (its header); the secret is only
			// ever passed through, never kept or logged here.
			bool SettingsSet(const std::string& a_key, const json& a_value) override
			{
				const std::string text = a_value.is_string() ? a_value.get<std::string>() :
				                         a_value.is_boolean() ? (a_value.get<bool>() ? "true" : "false") :
				                                                a_value.dump();
				const bool ok = g_interface->SettingsSet(a_key.c_str(), text.c_str());
				if (!ok) {
					const char* why = g_interface->SettingsLastError();
					spdlog::warn("[likeness-link] the Likeness refused {}: {}", a_key, why ? why : "no reason given");
				}
				return ok;
			}

		private:
			static json ParseJson(const char* a_text) { return a_text ? json::parse(a_text, nullptr, false) : json(); }

			static void Track(std::uint32_t a_id, std::uint32_t a_theirId, Context* a_ctx, Edit::Likeness::Reply a_reply)
			{
				if (a_theirId == 0) {
					delete a_ctx;
					spdlog::warn("[likeness-link] #{} refused by the Likeness (id 0)", a_id);
					Refused(std::move(a_reply), "the Likeness did not take the request");
					return;
				}
				g_theirs[a_id] = a_theirId;
				spdlog::info("[likeness-link] #{} sent, the Likeness's id {}", a_id, a_theirId);
			}
		};
		Link g_link;
	}

	void Request()
	{
		if (g_requested) {
			return;
		}
		g_requested = true;
		g_requestedAt = Clock::now();

		if (!REX::W32::GetModuleHandleW(L"Likeness.dll")) {
			spdlog::info("[likeness-link] Likeness.dll is not loaded - not asked; the Likeness section will not be offered");
			return;
		}
		auto* messaging = SKSE::GetMessagingInterface();
		if (!messaging) {
			spdlog::warn("[likeness-link] no messaging interface - the Likeness was not asked");
			return;
		}

		// Version 3 first; a Likeness that does not know it refuses the request
		// without writing the interface or keeping the listener (its header:
		// "version not supported"), and then version 2 is asked the same way.
		const auto ask = [messaging](API::PluginAPIVersion a_version) {
			API::SKSEMessages::RequestPluginInterface request{};
			request.version = a_version;
			request.pluginInterface = &g_interface;
			request.readinessEventListener = &g_listener;
			return messaging->Dispatch(API::SKSEMessages::RequestPluginInterface::type, &request,
				static_cast<std::uint32_t>(sizeof(request)), API::kPluginName);
		};
		int  asked = 3;
		bool dispatched = ask(API::PluginAPIVersion::v3);
		if (!g_interface) {
			spdlog::info("[likeness-link] version 3 not answered (dispatch returned {}) - asking for version 2", dispatched);
			asked = 2;
			dispatched = ask(API::PluginAPIVersion::v2);
		}

		if (g_interface) {
			spdlog::info("[likeness-link] asked at kPostPostLoad as \"Lifecast\" for version {}: interface written (dispatch "
						 "returned {}, API version {}); Parse, spec and Next {}; waiting for LikenessIsReady",
				asked, dispatched, static_cast<int>(g_interface->GetPluginAPIVersion()),
				g_interface->GetPluginAPIVersion() >= API::PluginAPIVersion::v3 ? "offered" : "not offered");
			Edit::Likeness::SetProvider(&g_link);
		} else {
			spdlog::warn("[likeness-link] Likeness.dll is loaded and asked at kPostPostLoad (dispatch returned {}), but no "
						 "interface came back - it may not listen to the sender \"Lifecast\"; the section will not be offered",
				dispatched);
		}
	}

	void RegisterHost()
	{
		if (g_hostRegistered || !g_interface || !Panel::HasBackend()) {
			return;
		}
		if (std::string_view(Panel::BackendName()) == "smf") {
			spdlog::info("[likeness-link] the SMF package has no page: no host registered, the Likeness keeps its own panel");
			g_hostRegistered = true;
			return;
		}
		g_hostRegistered = g_interface->RegisterHost(&g_host);
		spdlog::info("[likeness-link] RegisterHost -> {}", g_hostRegistered);
		if (g_hostRegistered) {
			Edit::Likeness::ReadinessChanged();  // the page learns the hotkey now
		}
	}
}
