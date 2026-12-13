// ActorProtocol.h
// Lifecast
//
// The part of the actor panel (Panel/ActorPanel.h) that is only decisions and
// text, with no game type in it: which actor is allowed, why one is refused,
// what a page message means. It is header-only and depends on nlohmann alone,
// so a plain compiler can run it without the game.
//
// Messages (see Panel/Bridge.h for the envelope):
//
//   page -> dll  "actor-get"          {}
//   page -> dll  "actor-pick"         { "id": "player" | "0xHEX" }   the actor to edit
//   page -> dll  "actor-skin-set"     { "id": text }                 a catalog entry
//   page -> dll  "actor-skin-remove"  {}
//   page -> dll  "actor-body-set"     { "name": text }               an OBody preset
//   page -> dll  "actor-body-undo"    {}
//   page -> dll  "actor-close"        {}
//
//   dll -> page  "actor"        the whole state, after every change:
//                { "open": true, "backend": text, "pause": text,
//                  "target": { "id", "name", "female", "race" },
//                  "actors": [ { "id", "name", "player", "ok", "why" } ],
//                  "refusal": text,          what was refused on opening, "" if nothing
//                  "skin": { "state": "default"|"entry"|"custom"|"no-skee", "id": text,
//                            "list": [ { "id", "name" } ] },
//                  "body": { "ready": bool, "female": bool, "current": text, "presets": [ text ] } }
//   dll -> page  "actor-result" { "op": text, "ok": bool, "why": text }
//   dll -> page  "actor-closed" { "why": text }

#pragma once

#include "Panel/KeyTable.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace Lifecast::Panel::ActorProtocol
{
	enum class Op
	{
		kBad,
		kGet,
		kPick,
		kSkinSet,
		kSkinRemove,
		kBodySet,
		kBodyUndo,
		kClose,
	};

	struct Command
	{
		Op            op{ Op::kBad };
		bool          player{ false };  // kPick: the player
		std::uint32_t formId{ 0 };      // kPick: a runtime FormID
		std::string   text;             // kSkinSet: the id; kBodySet: the preset
		std::string   why;              // kBad: what was wrong with it
	};

	inline Command Bad(std::string a_why)
	{
		Command c;
		c.why = std::move(a_why);
		return c;
	}

	// "0x1A2B" or "1A2B", 1 to 8 hex digits, not zero.
	inline bool ParseFormId(std::string_view a_text, std::uint32_t& a_out)
	{
		if (a_text.size() > 2 && a_text[0] == '0' && (a_text[1] == 'x' || a_text[1] == 'X')) {
			a_text.remove_prefix(2);
		}
		if (a_text.empty() || a_text.size() > 8) {
			return false;
		}
		std::uint64_t v = 0;
		for (const char ch : a_text) {
			int d = -1;
			if (ch >= '0' && ch <= '9') {
				d = ch - '0';
			} else if (ch >= 'a' && ch <= 'f') {
				d = ch - 'a' + 10;
			} else if (ch >= 'A' && ch <= 'F') {
				d = ch - 'A' + 10;
			}
			if (d < 0) {
				return false;
			}
			v = v * 16 + static_cast<std::uint64_t>(d);
		}
		if (v == 0) {
			return false;
		}
		a_out = static_cast<std::uint32_t>(v);
		return true;
	}

	inline bool StringField(const nlohmann::json& a_data, const char* a_key, std::string& a_out)
	{
		if (!a_data.is_object() || !a_data.contains(a_key) || !a_data[a_key].is_string()) {
			return false;
		}
		a_out = a_data[a_key].get<std::string>();
		return true;
	}

	// What a page message asks for. A message that is not well formed is
	// kBad, with the reason: the handler logs it and does nothing.
	inline Command Parse(std::string_view a_type, const nlohmann::json& a_data)
	{
		Command c;
		if (a_type == "actor-get") {
			c.op = Op::kGet;
		} else if (a_type == "actor-close") {
			c.op = Op::kClose;
		} else if (a_type == "actor-skin-remove") {
			c.op = Op::kSkinRemove;
		} else if (a_type == "actor-body-undo") {
			c.op = Op::kBodyUndo;
		} else if (a_type == "actor-pick") {
			std::string id;
			if (!StringField(a_data, "id", id)) {
				return Bad("actor-pick without a text \"id\"");
			}
			if (id == "player") {
				c.op = Op::kPick;
				c.player = true;
			} else if (ParseFormId(id, c.formId)) {
				c.op = Op::kPick;
			} else {
				return Bad("actor-pick: \"id\" is neither \"player\" nor a hex FormID");
			}
		} else if (a_type == "actor-skin-set") {
			if (!StringField(a_data, "id", c.text) || c.text.empty()) {
				return Bad("actor-skin-set without a text \"id\"");
			}
			c.op = Op::kSkinSet;
		} else if (a_type == "actor-body-set") {
			if (!StringField(a_data, "name", c.text) || c.text.empty()) {
				return Bad("actor-body-set without a text \"name\"");
			}
			c.op = Op::kBodySet;
		} else {
			return Bad("not an actor message");
		}
		return c;
	}

	enum class Refusal
	{
		kNone,
		kNotLoaded,    // no 3D: not near enough to be edited
		kDead,
		kNotFollower,  // not a teammate and not in the follower faction
		kNotUnique,    // a generic NPC
		kNoName,
	};

	// Whether an actor may be edited from the panel (D336): the player always;
	// anyone else only a follower, unique and with a name. The first reason
	// that applies, in the order a player would fix them.
	inline Refusal Judge(bool a_isPlayer, bool a_teammate, bool a_inFollowerFaction, bool a_unique, bool a_hasName,
		bool a_dead, bool a_loaded)
	{
		if (!a_loaded) {
			return Refusal::kNotLoaded;
		}
		if (a_dead) {
			return Refusal::kDead;
		}
		if (a_isPlayer) {
			return Refusal::kNone;
		}
		if (!a_teammate && !a_inFollowerFaction) {
			return Refusal::kNotFollower;
		}
		if (!a_unique) {
			return Refusal::kNotUnique;
		}
		if (!a_hasName) {
			return Refusal::kNoName;
		}
		return Refusal::kNone;
	}

	inline const char* Why(Refusal a_r)
	{
		switch (a_r) {
		case Refusal::kNone: return "";
		case Refusal::kNotLoaded: return "This character is not close enough to be edited.";
		case Refusal::kDead: return "This character is dead.";
		case Refusal::kNotFollower: return "Only the player and followers can be edited here; this one is not a follower.";
		case Refusal::kNotUnique: return "Only unique characters can be edited here; this one is a generic NPC.";
		case Refusal::kNoName: return "This character has no name.";
		}
		return "";
	}

	// ---- the open key (D340, revised by D365) -------------------------

	// The modifiers of the open key, as the setting keeps them.
	inline constexpr int kShift = 1;
	inline constexpr int kCtrl = 2;
	inline constexpr int kAlt = 4;

	// The modifier keys as the game's input names them, one bit a key; left
	// and right are the same modifier.
	inline constexpr int kModifierDiks[6] = { 0x2A, 0x36, 0x1D, 0x9D, 0x38, 0xB8 };

	// The bit of a modifier key, or 0 for any other key.
	inline constexpr int ModifierBit(std::int64_t a_dik)
	{
		for (int i = 0; i < 6; ++i) {
			if (kModifierDiks[i] == a_dik) {
				return 1 << i;
			}
		}
		return 0;
	}

	// The six bits above as kShift, kCtrl and kAlt.
	inline constexpr int Modifiers(int a_bits)
	{
		return ((a_bits & 3) ? kShift : 0) | ((a_bits & 12) ? kCtrl : 0) | ((a_bits & 48) ? kAlt : 0);
	}

	// Whether the key acts: what is held is exactly what was chosen, one more
	// or one less is another combination and belongs to the game.
	inline constexpr bool ModifiersMatch(int a_held, int a_chosen)
	{
		return a_held == a_chosen;
	}

	// What of the mask to believe. A bit that was a real key when it went down
	// (a_physical) and is not held by the system any more (a_held) lost its
	// release - Alt+Tab: the release went to the other window. A bit that was
	// never a real key (sent by another mod) only has its events.
	inline constexpr int HeldBits(int a_mask, int a_physical, int a_held)
	{
		return a_mask & ~(a_physical & ~a_held);
	}

	// The modifiers held, for a key that is judged when it goes down: counted
	// from the game's events, and checked against the system at that moment.
	struct ModifierHold
	{
		int mask{ 0 };
		int physical{ 0 };

		// a_system: the bits the system says are held now.
		constexpr void Track(int a_bit, bool a_pressed, int a_system)
		{
			if (!a_pressed) {
				mask &= ~a_bit;
				physical &= ~a_bit;
			} else if (!(mask & a_bit)) {
				mask |= a_bit;
				physical = (physical & ~a_bit) | (a_system & a_bit);
			}
		}

		// kShift, kCtrl and kAlt held now; a bit that lost its release goes.
		constexpr int Held(int a_system)
		{
			mask = HeldBits(mask, physical, a_system);
			physical &= mask;
			return Modifiers(mask);
		}
	};

	inline constexpr bool ValidModifiers(std::int64_t a_modifiers)
	{
		return a_modifiers >= 0 && a_modifiers <= (kShift | kCtrl | kAlt);
	}

	enum class KeyRefusal
	{
		kNone,
		kEscape,     // the panel closes with it, not opens
		kModifier,   // a modifier is not a key
		kEditor,     // O, N (Shift+N) and F4 are the editor's
		kUnknown,    // not in Panel/KeyTable.h: one of the backends would not know it
		kModifiers,  // not 0 to 7
		kAltTab,     // Windows takes it
		kLikeness,   // the key that opens the Likeness
	};

	// Whether a key and its modifiers may open the actor panel: the only place
	// that decides it. a_likeness is the Likeness's own key when it is known,
	// 0 when it is not; only a key with no modifier is the same as it.
	inline constexpr KeyRefusal JudgeKey(std::int64_t a_dik, std::int64_t a_modifiers, std::int64_t a_likeness = 0)
	{
		if (a_dik == 0x01) {
			return KeyRefusal::kEscape;
		}
		if (ModifierBit(a_dik)) {
			return KeyRefusal::kModifier;
		}
		if (a_dik == 0x18 || a_dik == 0x31 || a_dik == 0x3E) {
			return KeyRefusal::kEditor;
		}
		if (!KeyTable::Find(a_dik)) {
			return KeyRefusal::kUnknown;
		}
		if (!ValidModifiers(a_modifiers)) {
			return KeyRefusal::kModifiers;
		}
		if (a_dik == 0x0F && (a_modifiers & kAlt)) {
			return KeyRefusal::kAltTab;
		}
		if (a_likeness != 0 && a_modifiers == 0 && a_dik == a_likeness) {
			return KeyRefusal::kLikeness;
		}
		return KeyRefusal::kNone;
	}

	// The same, as the player reads it.
	inline constexpr const char* WhyKey(KeyRefusal a_r)
	{
		switch (a_r) {
		case KeyRefusal::kNone: return "";
		case KeyRefusal::kEscape: return "Esc cannot open the actor panel.";
		case KeyRefusal::kModifier: return "Shift, Ctrl and Alt are set with the boxes, not as the key.";
		case KeyRefusal::kEditor: return "O, N and F4 are used by the editor.";
		case KeyRefusal::kUnknown: return "This key cannot be used.";
		case KeyRefusal::kModifiers: return "These modifiers are not valid.";
		case KeyRefusal::kAltTab: return "Alt + Tab belongs to Windows.";
		case KeyRefusal::kLikeness: return "This key opens Likeness. Add Shift, Ctrl or Alt to it, or choose another.";
		}
		return "";
	}

	// The key alone, whatever the modifiers.
	inline constexpr bool ValidOpenKey(std::int64_t a_dik)
	{
		return JudgeKey(a_dik, 0) == KeyRefusal::kNone;
	}

	// "Ctrl + Shift + F10".
	inline std::string KeyText(std::int64_t a_dik, std::int64_t a_modifiers)
	{
		std::string out;
		if (a_modifiers & kCtrl) {
			out += "Ctrl + ";
		}
		if (a_modifiers & kShift) {
			out += "Shift + ";
		}
		if (a_modifiers & kAlt) {
			out += "Alt + ";
		}
		const auto* key = KeyTable::Find(a_dik);
		out += key ? key->name : std::string_view("?");
		return out;
	}

	// F10 (D340).
	inline constexpr std::int64_t kDefaultOpenKey = 0x44;

	// "id" as the page sees an actor: "player" or the FormID in hex.
	inline std::string IdOf(bool a_isPlayer, std::uint32_t a_formId)
	{
		if (a_isPlayer) {
			return "player";
		}
		static constexpr char hex[] = "0123456789ABCDEF";
		std::string           out = "0x";
		bool                  started = false;
		for (int shift = 28; shift >= 0; shift -= 4) {
			const auto d = (a_formId >> shift) & 0xF;
			if (d || started || shift == 0) {
				out.push_back(hex[d]);
				started = true;
			}
		}
		return out;
	}
}
