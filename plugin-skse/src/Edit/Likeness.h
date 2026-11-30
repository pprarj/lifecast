// Likeness.h
// Lifecast - the Likeness section: a description in words becomes a preset.
//
// The Likeness is another mod. It reads the description and writes a .jslot into
// the presets folder; the Lifecast shows what it understood, and applies the
// file through the preset load that already exists, or shows it on the twin of
// the comparison first. Nothing here parses, resolves or writes a preset, and
// nothing here depends on the Likeness being installed: without a provider
// the section is not in the page at all.
//
// WHAT THE LIFECAST NEEDS FROM THE LIKENESS is IProvider below, in the words of
// the contract (v1), not in the names of its header. A provider is whatever
// implements it: the link to the Likeness's own interface, and nothing else in
// a release. The page and this module know the provider only by that seam.
//
// A SECRET never travels the way a value does. A setting of type "secret" is
// written by its own message ("likeness-secret-set"), whose raw text the
// bridge keeps out of the log (Panel/Bridge.cpp), and it is never read back:
// the page is told "set" or "unset" and nothing else. The Lifecast keeps no
// copy of it - not in its settings file, not in a log line, not in a reply.
//
// Messages (see Panel/Bridge.h for the envelope):
//
//   page -> dll  "likeness-get"          {}
//   dll -> page  "likeness"              { "ready": bool, "refine": bool, "hotkey": scancode,
//                                          "full": bool }
//                                          refine: a result is there to refine
//                                          hotkey: the Likeness's key (DirectInput
//                                          scancode), 0 when the page is not its host
//                                          full: the provider answers Parse, spec and
//                                          Next (the Likeness's API version 3)
//   page -> dll  "likeness-generate"     { "text": text }
//   page -> dll  "likeness-refine"       { "text": text, "from": id }  on result "from"
//                                          (the one the page shows); without "from",
//                                          on the last result
//   page -> dll  "likeness-random"       {}
//   page -> dll  "likeness-parse"        { "text": text }            full only
//   page -> dll  "likeness-spec"         { "spec": text }            full only
//   page -> dll  "likeness-next"         { "from": id, "slot": text } full only
//   page -> dll  "likeness-undo"         { "id": id }  the page went back to result
//                                          "id"; the DLL logs it and refines from it
//   page -> dll  "likeness-to-save"      { "preset": text }  the page went from the
//                                          applied result to the Presets section, to
//                                          save it; the DLL only logs it
//   page -> dll  "likeness-cancel"       {}
//   dll -> page  "likeness-result"       { "id", "kind": "generate"|"refine"|"random"|
//                                          "spec"|"next",
//                                          "ok": bool, "why": text, "summary": [text],
//                                          "preset": file name without extension, ""
//                                          when there is none, "approx": [text], "ms": n,
//                                          "sections": [ { "key", "title", "tone",
//                                          "lines": [text], "parts": [ { "slot",
//                                          "editorID", "chosen", "candidates",
//                                          "hasNext" } ] } ]  [] without version 3 }
//   dll -> page  "likeness-parsed"       { "id", "ok": bool, "why": text, "mode": text,
//                                          "spec": text, "notes": [text], "ms": n }
//
// The results that have a preset are kept by id for the menu session: Refine
// and Next take one of them, and they are forgotten when the editor closes
// (the Likeness deletes those files then).
//   page -> dll  "likeness-settings-get" {}
//   dll -> page  "likeness-settings"     { "ready": bool, "schema": [ { "key", "type",
//                                          "label", "options" } ], "values": { key: value } }
//                                          a secret's value is "set" or "unset"
//   page -> dll  "likeness-settings-set" { "key": text, "value": any }  not for a secret
//   page -> dll  "likeness-secret-set"   { "key": text, "value": text }  "" clears it
//   dll -> page  "likeness-show"         {}  the Likeness's hotkey: open this section

#pragma once

#include <array>
#include <functional>
#include <nlohmann/json.hpp>
#include <string_view>

namespace Lifecast::Edit::Likeness
{
	// Settings types of the contract (item 5).
	inline constexpr std::array<std::string_view, 6> kTypes{ "bool", "int", "float", "enum", "text", "secret" };

	// The answer to a request: the contract's JSON text, delivered on the game
	// thread.
	using Reply = std::function<void(const std::string&)>;

	class IProvider
	{
	public:
		virtual ~IProvider() = default;

		// The provider says it is ready (the Likeness's own readiness event).
		virtual bool Ready() = 0;

		// The DirectInput scancode of the key that opens the Likeness, only when
		// the provider answers it and this plugin is registered as its host;
		// 0 otherwise. Read each time, never kept.
		virtual std::uint32_t Hotkey() { return 0; }

		// The same scan code whenever the provider answers it with no modifier,
		// host or not and whichever backend draws the panel; 0 otherwise. For
		// telling a key that is already taken.
		virtual std::uint32_t KnownHotkey() { return 0; }

		// Asynchronous; a_id is the Lifecast's id of the request. Each answers
		// once through a_reply, ok=false when it could not do it.
		virtual void Generate(std::uint32_t a_id, const std::string& a_text, Reply a_reply) = 0;
		virtual void Refine(std::uint32_t a_id, std::uint32_t a_previousId, const std::string& a_text, Reply a_reply) = 0;
		virtual void Random(std::uint32_t a_id, Reply a_reply) = 0;
		virtual void Cancel(std::uint32_t a_id) = 0;

		// The Likeness's API version 3: Parse (text -> spec text, nothing
		// written), a preset from a spec text, and the next candidate of one
		// head part of an earlier result. Full() false: none of them is offered,
		// and each answers ok=false at once.
		virtual bool Full() { return false; }
		virtual void Parse(std::uint32_t, const std::string&, Reply a_reply) { a_reply(R"({"ok":false,"why":"not-supported"})"); }
		virtual void FromSpec(std::uint32_t, const std::string&, Reply a_reply) { a_reply(R"({"ok":false,"why":"not-supported"})"); }
		virtual void Next(std::uint32_t, std::uint32_t, const std::string&, Reply a_reply) { a_reply(R"({"ok":false,"why":"not-supported"})"); }

		// [ { "key", "type", "label", "options" } ]
		virtual nlohmann::json SettingsSchema() = 0;
		// { key: value }; a secret comes back as "set" or "unset".
		virtual nlohmann::json SettingsGet() = 0;
		// Writes into the provider's own file. False: not written.
		virtual bool SettingsSet(const std::string& a_key, const nlohmann::json& a_value) = 0;
	};

	// The provider, or nullptr. Not owned. Game thread.
	void SetProvider(IProvider* a_provider);
	IProvider* Provider();

	// The provider's readiness changed (ready, or no longer ready). Game thread.
	void ReadinessChanged();

	// A preset name received in a result of this menu session and not saved over
	// since: a file of the Likeness, which deletes it when the editor closes. The
	// Presets section keeps it out of its list. By the name received, never by a
	// prefix. Game thread.
	bool IsTemporary(const std::string& a_name);

	// A save of the player's landed on a_name: if it was a temporary, the file is
	// the player's from now on. Game thread.
	void PresetSaved(const std::string& a_name);

	// Registers the bridge handlers. Call once, at kDataLoaded. Safe to call twice.
	void Install();
}
