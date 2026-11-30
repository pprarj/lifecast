// Likeness.cpp
// Lifecast

#include "Edit/Likeness.h"

#include "Edit/Session.h"
#include "Panel/Bridge.h"
#include "Preset/FileName.h"
#include "Preset/Library.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>

namespace Lifecast::Edit::Likeness
{
	namespace
	{
		using json = nlohmann::json;
		namespace fs = std::filesystem;

		constexpr std::size_t kTextMax = 1000;   // a description
		constexpr std::size_t kValueMax = 2000;  // a text setting
		constexpr std::size_t kLogText = 200;    // how much of a description the log keeps
		constexpr std::size_t kSpecMax = 32000;  // a spec, as the Likeness's Parse writes it
		constexpr std::size_t kSlotMax = 64;     // a head part's slot name

		IProvider* g_provider = nullptr;
		bool       g_installed = false;

		struct Flight
		{
			std::uint32_t id{ 0 };
			std::string   kind;
		};
		std::optional<Flight> g_flight;
		std::uint32_t         g_nextId = 0;
		std::uint32_t         g_lastOk = 0;  // the id of the last result that has a preset: what Refine builds on
		                                     // when the page names none
		// Every result of this menu session that has a preset: id -> preset name.
		// Refine and Next take one of these; the editor closing forgets them.
		std::map<std::uint32_t, std::string> g_ok;

		// The preset names of those results that nobody saved over (IsTemporary).
		// Forgotten when the editor closes, like g_ok.
		std::vector<std::string> g_temporary;

		auto FindTemporary(const std::string& a_name)
		{
			return std::find_if(g_temporary.begin(), g_temporary.end(),
				[&](const std::string& n) { return Preset::FileName::Same(n, a_name); });
		}

		bool Full() { return g_provider && g_provider->Ready() && g_provider->Full(); }

		// The schema as last read, kept for the type of each key: a value is
		// checked against it, and a secret is told from a text by it.
		struct Entry
		{
			std::string              key;
			std::string              type;
			std::string              label;
			std::vector<std::string> options;
		};
		std::vector<Entry> g_schema;

		bool Ready() { return g_provider && g_provider->Ready(); }

		std::string Str(const json& a_obj, const char* a_key)
		{
			return a_obj.is_object() && a_obj.contains(a_key) && a_obj[a_key].is_string() ?
			           a_obj[a_key].get<std::string>() :
			           std::string();
		}

		std::string Clip(const std::string& a_text, std::size_t a_n)
		{
			return a_text.size() <= a_n ? a_text : fmt::format("{}... [{} chars]", a_text.substr(0, a_n), a_text.size());
		}

		// A file name of the presets folder and nothing else.
		bool PlainName(const std::string& a_name)
		{
			if (a_name.empty() || a_name.size() > 128 || a_name == Preset::Library::kPreviewName) {
				return false;
			}
			if (a_name.find_first_of("\\/:*?\"<>|") != std::string::npos || a_name.find("..") != std::string::npos) {
				return false;
			}
			return a_name.front() != ' ' && a_name.back() != ' ' && a_name.back() != '.';
		}

		bool PresetExists(const std::string& a_name)
		{
			std::error_code ec;
			const auto      u8 = std::u8string(a_name.begin(), a_name.end());
			return fs::is_regular_file(Preset::Library::Folder() / fs::path(u8 + std::u8string(u8".jslot")), ec);
		}

		// One entry of the contract's lists as a line: a text as it is, anything
		// else as its compact JSON.
		json Lines(const json& a_value)
		{
			json out = json::array();
			if (!a_value.is_array()) {
				return out;
			}
			for (const auto& v : a_value) {
				out.push_back(v.is_string() ? v : json(v.dump()));
			}
			return out;
		}

		// The "sections" of a version 3 answer, kept only in the shape the page
		// reads: a known tone, lines as text, and the head parts with a slot.
		json Sections(const json& a_value)
		{
			static constexpr std::array<std::string_view, 5> kTones{ "normal", "warn", "bad", "dim", "good" };
			json out = json::array();
			if (!a_value.is_array()) {
				return out;
			}
			for (const auto& s : a_value) {
				if (!s.is_object()) {
					continue;
				}
				auto tone = Str(s, "tone");
				if (std::find(kTones.begin(), kTones.end(), tone) == kTones.end()) {
					tone = "normal";
				}
				json section = { { "key", Str(s, "key") }, { "title", Str(s, "title") }, { "tone", tone },
					{ "lines", s.contains("lines") ? Lines(s["lines"]) : json::array() } };
				if (s.contains("parts") && s["parts"].is_array()) {
					json parts = json::array();
					for (const auto& p : s["parts"]) {
						const auto slot = Str(p, "slot");
						if (slot.empty() || slot.size() > kSlotMax) {
							continue;
						}
						const auto num = [&p](const char* a_key) {
							return p.contains(a_key) && p[a_key].is_number_integer() ? p[a_key].get<long long>() : 0LL;
						};
						parts.push_back({ { "slot", slot }, { "editorID", Str(p, "editorID") }, { "source", Str(p, "source") },
							{ "chosen", num("chosen") }, { "candidates", num("candidates") },
							{ "hasNext", p.contains("hasNext") && p["hasNext"].is_boolean() && p["hasNext"].get<bool>() } });
					}
					section["parts"] = parts;
				}
				out.push_back(std::move(section));
			}
			return out;
		}

		void SendState()
		{
			const std::uint32_t hotkey = Ready() ? g_provider->Hotkey() : 0;
			Panel::Bridge::Send("likeness",
				{ { "ready", Ready() }, { "refine", g_lastOk != 0 }, { "hotkey", hotkey }, { "full", Full() } }, true);
		}

		void Result(std::uint32_t a_id, const std::string& a_kind, bool a_ok, const std::string& a_why,
			const json& a_summary = json::array(), const std::string& a_preset = {}, const json& a_approx = json::array(),
			long long a_ms = 0, const json& a_sections = json::array())
		{
			if (a_kind == "parse") {
				Panel::Bridge::Send("likeness-parsed",
					{ { "id", a_id }, { "ok", a_ok }, { "why", a_why }, { "mode", "" }, { "spec", "" },
						{ "notes", json::array() }, { "ms", a_ms } },
					true);
				return;
			}
			Panel::Bridge::Send("likeness-result",
				{
					{ "id", a_id },
					{ "kind", a_kind },
					{ "ok", a_ok },
					{ "why", a_why },
					{ "summary", a_summary },
					{ "preset", a_preset },
					{ "approx", a_approx },
					{ "ms", a_ms },
					{ "sections", a_sections },
				},
				true);
		}

		// The answer to Parse: a spec as text, nothing written.
		void OnParsed(std::uint32_t a_id, const json& a_answer)
		{
			const bool ok = a_answer.contains("ok") && a_answer["ok"].is_boolean() && a_answer["ok"].get<bool>();
			const auto why = Str(a_answer, "why");
			const auto mode = Str(a_answer, "mode");
			auto       spec = ok ? Str(a_answer, "spec") : std::string();
			const auto notes = a_answer.contains("notes") ? Lines(a_answer["notes"]) : json::array();
			const long long ms = a_answer.contains("ms") && a_answer["ms"].is_number() ? a_answer["ms"].get<long long>() : 0;
			spdlog::info("[likeness] #{} parse -> ok {}, preset \"\", mode \"{}\", spec {} chars, {} note(s), {} ms{}{}", a_id,
				ok, mode, spec.size(), notes.size(), ms, why.empty() ? "" : ", why: ", why);
			Panel::Bridge::Send("likeness-parsed",
				{ { "id", a_id }, { "ok", ok }, { "why", why }, { "mode", mode }, { "spec", spec }, { "notes", notes },
					{ "ms", ms } },
				true);
		}

		// The provider's answer, on the game thread.
		void OnReply(std::uint32_t a_id, const std::string& a_text)
		{
			if (!g_flight || g_flight->id != a_id) {
				spdlog::info("[likeness] #{} answered after it was settled or cancelled - ignored", a_id);
				return;
			}
			const auto kind = g_flight->kind;
			g_flight.reset();

			const auto answer = json::parse(a_text, nullptr, false);
			if (!answer.is_object()) {
				spdlog::warn("[likeness] #{} the answer is not a JSON object ({} chars)", a_id, a_text.size());
				Result(a_id, kind, false, "the Likeness answered with something this panel cannot read");
				return;
			}
			if (kind == "parse") {
				OnParsed(a_id, answer);
				return;
			}
			bool ok = answer.contains("ok") && answer["ok"].is_boolean() && answer["ok"].get<bool>();
			auto why = Str(answer, "why");
			auto preset = Str(answer, "preset");
			if (ok) {
				if (!PlainName(preset)) {
					ok = false;
					why = "the Likeness named no usable preset file";
				} else if (!PresetExists(preset)) {
					ok = false;
					why = "the preset file is not in the presets folder";
				}
			}
			if (!ok) {
				preset.clear();
			} else {
				g_lastOk = a_id;
				g_ok[a_id] = preset;
				if (FindTemporary(preset) == g_temporary.end()) {
					g_temporary.push_back(preset);
				}
			}
			const long long ms = answer.contains("ms") && answer["ms"].is_number() ? answer["ms"].get<long long>() : 0;
			const auto      summary = answer.contains("summary") ? Lines(answer["summary"]) : json::array();
			const auto      approx = answer.contains("approx") ? Lines(answer["approx"]) : json::array();
			const auto      sections = ok && answer.contains("sections") ? Sections(answer["sections"]) : json::array();
			spdlog::info("[likeness] #{} {} -> ok {}, preset \"{}\", {} summary line(s), {} approx, {} section(s), {} ms{}{}", a_id,
				kind, ok, preset, summary.size(), approx.size(), sections.size(), ms, why.empty() ? "" : ", why: ", why);
			Result(a_id, kind, ok, why, summary, preset, approx, ms, sections);
			if (ok) {
				// The file is new in the folder: the Presets section counts its name, and
				// draws no row for it while it is a temporary.
				Preset::Library::SendList();
				SendState();
			}
		}

		// Starts one request. a_start receives the id and the reply to give it.
		void Begin(const std::string& a_kind, const std::function<void(std::uint32_t, Reply)>& a_start)
		{
			if (!Ready()) {
				Result(0, a_kind, false, "the Likeness is not ready");
				return;
			}
			if (g_flight) {
				Result(0, a_kind, false, "a request is still running");
				return;
			}
			const auto id = ++g_nextId;
			g_flight = Flight{ id, a_kind };
			a_start(id, [id](const std::string& a_text) { OnReply(id, a_text); });
		}

		// The description: a text, not empty, not enormous.
		bool TakeText(const json& a_data, const std::string& a_kind, std::string& a_out)
		{
			a_out = Str(a_data, "text");
			const auto first = a_out.find_first_not_of(" \t\r\n");
			if (first == std::string::npos) {
				Result(0, a_kind, false, "there is nothing written to go on");
				return false;
			}
			if (a_out.size() > kTextMax) {
				Result(0, a_kind, false, fmt::format("the description is longer than {} characters", kTextMax));
				return false;
			}
			return true;
		}

		void OnGenerate(const json& a_data)
		{
			std::string text;
			if (!TakeText(a_data, "generate", text)) {
				return;
			}
			Begin("generate", [&text](std::uint32_t a_id, Reply a_reply) {
				spdlog::info("[likeness] #{} generate asked: \"{}\"", a_id, Clip(text, kLogText));
				g_provider->Generate(a_id, text, std::move(a_reply));
			});
		}

		// The result a request builds on: "from" when the page names one (the
		// result it shows), the last one otherwise. 0: none of this menu session.
		std::uint32_t From(const json& a_data)
		{
			if (a_data.is_object() && a_data.contains("from") && a_data["from"].is_number_unsigned()) {
				const auto from = a_data["from"].get<std::uint32_t>();
				return g_ok.contains(from) ? from : 0;
			}
			return g_lastOk;
		}

		void OnRefine(const json& a_data)
		{
			const auto from = From(a_data);
			if (from == 0) {
				Result(0, "refine", false, "there is no result to refine yet");
				return;
			}
			std::string text;
			if (!TakeText(a_data, "refine", text)) {
				return;
			}
			Begin("refine", [&text, from](std::uint32_t a_id, Reply a_reply) {
				spdlog::info("[likeness] #{} refine of #{} asked: \"{}\"", a_id, from, Clip(text, kLogText));
				g_provider->Refine(a_id, from, text, std::move(a_reply));
			});
		}

		void OnParse(const json& a_data)
		{
			if (!Full()) {
				Result(0, "parse", false, "this Likeness has no Parse");
				return;
			}
			std::string text;
			if (!TakeText(a_data, "parse", text)) {
				return;
			}
			Begin("parse", [&text](std::uint32_t a_id, Reply a_reply) {
				spdlog::info("[likeness] #{} parse asked: \"{}\"", a_id, Clip(text, kLogText));
				g_provider->Parse(a_id, text, std::move(a_reply));
			});
		}

		void OnSpec(const json& a_data)
		{
			if (!Full()) {
				Result(0, "spec", false, "this Likeness cannot generate from a spec");
				return;
			}
			const auto spec = Str(a_data, "spec");
			if (spec.find_first_not_of(" \t\r\n") == std::string::npos) {
				Result(0, "spec", false, "the spec is empty");
				return;
			}
			if (spec.size() > kSpecMax) {
				Result(0, "spec", false, fmt::format("the spec is longer than {} characters", kSpecMax));
				return;
			}
			Begin("spec", [&spec](std::uint32_t a_id, Reply a_reply) {
				spdlog::info("[likeness] #{} spec asked: {} chars", a_id, spec.size());
				g_provider->FromSpec(a_id, spec, std::move(a_reply));
			});
		}

		void OnNext(const json& a_data)
		{
			if (!Full()) {
				Result(0, "next", false, "this Likeness has no Next");
				return;
			}
			const auto from = From(a_data);
			const auto slot = Str(a_data, "slot");
			if (from == 0) {
				Result(0, "next", false, "there is no result to take the next part from");
				return;
			}
			if (slot.empty() || slot.size() > kSlotMax) {
				Result(0, "next", false, "no head part named");
				return;
			}
			Begin("next", [&slot, from](std::uint32_t a_id, Reply a_reply) {
				spdlog::info("[likeness] #{} next of #{} asked: slot \"{}\"", a_id, from, slot);
				g_provider->Next(a_id, from, slot, std::move(a_reply));
			});
		}

		// The page went back to an earlier result (its Undo). Only the log and
		// what Refine builds on by default change; the page holds the stack.
		void OnUndo(const json& a_data)
		{
			const auto id = a_data.is_object() && a_data.contains("id") && a_data["id"].is_number_unsigned() ?
			                    a_data["id"].get<std::uint32_t>() :
			                    0u;
			const auto it = g_ok.find(id);
			if (it == g_ok.end()) {
				spdlog::warn("[likeness] undo -> #{} refused: not a result of this menu session", id);
				return;
			}
			g_lastOk = id;
			spdlog::info("[likeness] undo -> #{} back, preset \"{}\"", id, it->second);
			SendState();
		}

		void OnCancel(const json&);

		// The editor closed: the Likeness deletes the files it wrote, so no
		// result of that session is anything to build on any more.
		void OnMenuClosed()
		{
			OnCancel(json::object());
			if (!g_ok.empty() || g_lastOk != 0) {
				spdlog::info("[likeness] the editor closed: {} result(s) of this menu session forgotten", g_ok.size());
			}
			g_ok.clear();
			g_temporary.clear();
			g_lastOk = 0;
			SendState();
		}

		void OnRandom(const json&)
		{
			Begin("random", [](std::uint32_t a_id, Reply a_reply) {
				spdlog::info("[likeness] #{} random asked", a_id);
				g_provider->Random(a_id, std::move(a_reply));
			});
		}

		void OnCancel(const json&)
		{
			if (!g_flight) {
				return;
			}
			const auto flight = *g_flight;
			g_flight.reset();
			spdlog::info("[likeness] #{} {} cancelled by the page", flight.id, flight.kind);
			if (g_provider) {
				g_provider->Cancel(flight.id);
			}
			Result(flight.id, flight.kind, false, "cancelled");
		}

		// ----- settings ------------------------------------------------------

		bool KnownType(const std::string& a_type)
		{
			return std::find(kTypes.begin(), kTypes.end(), a_type) != kTypes.end();
		}

		const Entry* Find(const std::string& a_key)
		{
			const auto it = std::find_if(g_schema.begin(), g_schema.end(), [&](const Entry& e) { return e.key == a_key; });
			return it == g_schema.end() ? nullptr : &*it;
		}

		// Reads the schema from the provider, keeps what is well formed, says in
		// the log what was not. A secret is never anything but "set" or "unset".
		void SendSettings()
		{
			g_schema.clear();
			if (!Ready()) {
				Panel::Bridge::Send("likeness-settings", { { "ready", false }, { "schema", json::array() }, { "values", json::object() } },
					true);
				return;
			}
			const auto raw = g_provider->SettingsSchema();
			json       schema = json::array();
			if (raw.is_array()) {
				for (const auto& e : raw) {
					Entry entry;
					entry.key = Str(e, "key");
					entry.type = Str(e, "type");
					entry.label = Str(e, "label");
					if (entry.key.empty() || !KnownType(entry.type) || Find(entry.key)) {
						spdlog::warn("[likeness] a settings entry is dropped: key \"{}\", type \"{}\"", entry.key, entry.type);
						continue;
					}
					json options = json::array();
					if (e.contains("options") && e["options"].is_array()) {
						for (const auto& o : e["options"]) {
							if (o.is_string()) {
								entry.options.push_back(o.get<std::string>());
								options.push_back(o);
							}
						}
					}
					if (entry.type == "enum" && entry.options.empty()) {
						spdlog::warn("[likeness] the enum \"{}\" has no options - dropped", entry.key);
						continue;
					}
					schema.push_back({ { "key", entry.key }, { "type", entry.type },
						{ "label", entry.label.empty() ? entry.key : entry.label }, { "options", options } });
					g_schema.push_back(std::move(entry));
				}
			} else {
				spdlog::warn("[likeness] the settings schema is not a list");
			}

			const auto got = g_provider->SettingsGet();
			json       values = json::object();
			for (const auto& e : g_schema) {
				if (!got.is_object() || !got.contains(e.key)) {
					continue;
				}
				if (e.type == "secret") {
					// Whatever the provider put there, what leaves is only whether it is set.
					const auto& v = got[e.key];
					values[e.key] = (v.is_string() && v.get<std::string>() == "unset") || v.is_null() ? "unset" : "set";
				} else {
					values[e.key] = got[e.key];
				}
			}
			Panel::Bridge::Send("likeness-settings", { { "ready", true }, { "schema", schema }, { "values", values } }, true);
		}

		bool Accepts(const Entry& a_e, const json& a_value)
		{
			if (a_e.type == "bool") {
				return a_value.is_boolean();
			}
			if (a_e.type == "int") {
				return a_value.is_number_integer();
			}
			if (a_e.type == "float") {
				return a_value.is_number();
			}
			if (a_e.type == "enum") {
				return a_value.is_string() &&
				       std::find(a_e.options.begin(), a_e.options.end(), a_value.get<std::string>()) != a_e.options.end();
			}
			if (a_e.type == "text") {
				return a_value.is_string() && a_value.get<std::string>().size() <= kValueMax;
			}
			return false;
		}

		void OnSettingsSet(const json& a_data)
		{
			const auto key = Str(a_data, "key");
			if (g_schema.empty() && Ready()) {
				SendSettings();
			}
			const auto* e = Find(key);
			if (!e || e->type == "secret") {
				spdlog::warn("[likeness] settings-set for \"{}\" refused: {}", key,
					e ? "a secret has its own message" : "no such key in the schema");
				SendSettings();
				return;
			}
			const auto value = a_data.contains("value") ? a_data["value"] : json();
			if (!Accepts(*e, value)) {
				spdlog::warn("[likeness] {} = {} is not a {} - not written", key, Clip(value.dump(), kLogText), e->type);
				SendSettings();
				return;
			}
			const bool wrote = Ready() && g_provider->SettingsSet(key, value);
			spdlog::info("[likeness] {} = {} written to the Likeness's own file: {}", key, Clip(value.dump(), kLogText), wrote);
			SendSettings();
		}

		void OnSecretSet(const json& a_data)
		{
			const auto key = Str(a_data, "key");
			if (g_schema.empty() && Ready()) {
				SendSettings();
			}
			const auto* e = Find(key);
			if (!e || e->type != "secret" || !a_data.contains("value") || !a_data["value"].is_string()) {
				spdlog::warn("[likeness] secret-set for \"{}\" refused: {}", key, e ? "not a secret, or no text" : "no such key");
				SendSettings();
				return;
			}
			auto value = a_data["value"].get<std::string>();
			if (value.size() > kValueMax) {
				spdlog::warn("[likeness] secret-set for \"{}\" refused: longer than {} characters", key, kValueMax);
				SendSettings();
				return;
			}
			// Only the length is ever said: never the value, never a part of it.
			const bool wrote = Ready() && g_provider->SettingsSet(key, json(value));
			spdlog::info("[likeness] {}: {} ({} characters) - written to the Likeness's own file: {}", key,
				value.empty() ? "cleared" : "set", value.size(), wrote);
			std::fill(value.begin(), value.end(), '\0');
			SendSettings();
		}
	}

	void SetProvider(IProvider* a_provider)
	{
		g_provider = a_provider;
		spdlog::info("[likeness] a provider is {}", a_provider ? "registered" : "withdrawn");
		ReadinessChanged();
	}

	IProvider* Provider() { return g_provider; }

	void ReadinessChanged()
	{
		if (!g_installed) {
			return;
		}
		if (!Ready() && g_flight) {
			const auto flight = *g_flight;
			g_flight.reset();
			spdlog::info("[likeness] #{} {} lost: the Likeness is no longer ready", flight.id, flight.kind);
			Result(flight.id, flight.kind, false, "the Likeness is no longer ready");
		}
		if (!Ready()) {
			g_lastOk = 0;
			g_ok.clear();
		}
		SendState();
		SendSettings();
	}

	bool IsTemporary(const std::string& a_name) { return FindTemporary(a_name) != g_temporary.end(); }

	void PresetSaved(const std::string& a_name)
	{
		const auto it = FindTemporary(a_name);
		if (it == g_temporary.end()) {
			return;
		}
		spdlog::info("[likeness] temporary preset \"{}\" saved over: it is the player's, in the list from now on", *it);
		g_temporary.erase(it);
	}

	void Install()
	{
		if (g_installed) {
			return;
		}
		// A request still out when the editor closes is cancelled: its answer would
		// have nobody to read it. The results of that menu session go with it.
		Session::OnMenuClosed([]() { OnMenuClosed(); });
		Panel::Bridge::On("likeness-get", [](const json&) { SendState(); });
		// The page saw the key the Likeness told it about (6b): the line that says it was the page,
		// not the Likeness's own sink, that opened the section.
		Panel::Bridge::On("likeness-key", [](const json& a_data) {
			spdlog::info("[likeness-link] the page saw the Likeness hotkey (code {})", Str(a_data, "code"));
		});
		Panel::Bridge::On("likeness-generate", &OnGenerate);
		Panel::Bridge::On("likeness-refine", &OnRefine);
		Panel::Bridge::On("likeness-random", &OnRandom);
		Panel::Bridge::On("likeness-parse", &OnParse);
		Panel::Bridge::On("likeness-spec", &OnSpec);
		Panel::Bridge::On("likeness-next", &OnNext);
		Panel::Bridge::On("likeness-undo", &OnUndo);
		Panel::Bridge::On("likeness-to-save", [](const json& a_data) {
			spdlog::info("[likeness] \"Save preset\" clicked after applying \"{}\": to the Presets section",
				Clip(Str(a_data, "preset"), kLogText));
		});
		Panel::Bridge::On("likeness-cancel", &OnCancel);
		Panel::Bridge::On("likeness-settings-get", [](const json&) { SendSettings(); });
		Panel::Bridge::On("likeness-settings-set", &OnSettingsSet);
		Panel::Bridge::On("likeness-secret-set", &OnSecretSet);
		g_installed = true;
		spdlog::info("[likeness] installed - provider {}", g_provider ? "present" : "none (the section stays out of the page)");
	}
}
