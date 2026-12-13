// NpcProtocol.h
// Lifecast
//
// The pure rules of the editor over an NPC (D389, D380, D390, D391): which
// actor may be edited, where the key looks for it, which NPC is generic,
// which key may open the editor, and whether every address the mode needs is
// known. The first edit asks nothing (D390): there is no head comparison. No game type is used here, so the rules are tested offline;
// Edit/Npc.cpp gathers the facts from the game and asks.

#pragma once

#include <cstdint>
#include <string_view>

namespace Lifecast::Edit::NpcProtocol
{
	// D434: the Skyrim VR DLL is built without the editor over an NPC. Who
	// installs, registers or draws any of it asks this first.
#ifdef LIFECAST_VR
	inline constexpr bool kInThisDll = false;
#else
	inline constexpr bool kInThisDll = true;
#endif

	// What is known about the actor the player asked to edit.
	struct Facts
	{
		bool exists{ false };     // a reference that is an actor
		bool isPlayer{ false };
		bool isChild{ false };
		bool has3D{ false };
		bool isDead{ false };
		bool inCombat{ false };
		bool hasBase{ false };    // an actor base with face data
		bool sessionOpen{ false };  // the editor is open already (over anyone)
		bool menuBusy{ false };   // a menu that pauses the game is open
	};

	enum class Refusal
	{
		kNone,
		kNoActor,
		kPlayer,
		kChild,
		kNo3D,
		kDead,
		kInCombat,
		kNoBase,
		kSessionOpen,
		kMenuBusy,
		kModeOff,
	};

	// The first refusal that applies, in this order: the order is the order a
	// player would want to hear them (no target before anything about it).
	inline constexpr Refusal Judge(const Facts& a_f, bool a_modeOn)
	{
		if (!a_modeOn) {
			return Refusal::kModeOff;
		}
		if (a_f.sessionOpen) {
			return Refusal::kSessionOpen;
		}
		if (a_f.menuBusy) {
			return Refusal::kMenuBusy;
		}
		if (!a_f.exists) {
			return Refusal::kNoActor;
		}
		if (a_f.isPlayer) {
			return Refusal::kPlayer;
		}
		if (a_f.isChild) {
			return Refusal::kChild;
		}
		if (a_f.isDead) {
			return Refusal::kDead;
		}
		if (a_f.inCombat) {
			return Refusal::kInCombat;
		}
		if (!a_f.has3D) {
			return Refusal::kNo3D;
		}
		if (!a_f.hasBase) {
			return Refusal::kNoBase;
		}
		return Refusal::kNone;
	}

	// Short text for the corner notification and the log. English, like the
	// rest of the game-facing text.
	inline constexpr const char* Why(Refusal a_r)
	{
		switch (a_r) {
		case Refusal::kNone:
			return "";
		case Refusal::kNoActor:
			return "Lifecast: no character selected";
		case Refusal::kPlayer:
			return "Lifecast: that is you - open the editor as usual";
		case Refusal::kChild:
			return "Lifecast: children cannot be edited";
		case Refusal::kNo3D:
			return "Lifecast: that character is not loaded";
		case Refusal::kDead:
			return "Lifecast: that character is dead";
		case Refusal::kInCombat:
			return "Lifecast: that character is in combat";
		case Refusal::kNoBase:
			return "Lifecast: that character has no face to edit";
		case Refusal::kSessionOpen:
			return "Lifecast: the editor is already open";
		case Refusal::kMenuBusy:
			return "Lifecast: close the open menu first";
		case Refusal::kModeOff:
			return "Lifecast: editing characters needs RaceMenu with the preset interface (the v0-5-0-0 beta)";
		}
		return "Lifecast: cannot edit that character";
	}

	// What is known about the actor base (D389).
	struct BaseFacts
	{
		bool          unique{ false };        // the base's unique flag
		bool          dynamic{ false };       // a base made at runtime (FF......)
		bool          hasTemplate{ false };   // a template form (TPLT)
		bool          templateIsLeveled{ false };  // that template is a leveled list
		bool          sharedFace{ false };    // faceNPC points at another base
		std::uint32_t refsOfBase{ 0 };        // not used yet: kept so the log can say it
	};

	enum class Kind
	{
		kUnique,   // its own base: the edit stays on this NPC
		kGeneric,  // the edit goes with the base, and is lost when it respawns
	};

	// A base is generic when it is not unique, is made at runtime, or comes
	// from a leveled-list template: then the actor is one of many and the
	// edit does not stay with it (D389).
	inline constexpr Kind KindOf(const BaseFacts& a_b)
	{
		if (!a_b.unique || a_b.dynamic || (a_b.hasTemplate && a_b.templateIsLeveled)) {
			return Kind::kGeneric;
		}
		return Kind::kUnique;
	}

	inline constexpr const char* KindName(Kind a_k)
	{
		return a_k == Kind::kUnique ? "unique" : "generic";
	}

	// The runtime gate (A11): the mode exists only when every address it
	// needs is known to this game's Address Library. a_known holds one bit
	// per address, a_needed the bits that must be set.
	inline constexpr bool ModeOn(std::uint32_t a_known, std::uint32_t a_needed)
	{
		return (a_known & a_needed) == a_needed;
	}

	// How the editor was asked for, for the log.
	inline constexpr std::string_view kByCrosshair = "crosshair";
	inline constexpr std::string_view kByConsole = "console";
	inline constexpr std::string_view kByConsoleSelection = "console selection";

	// D391, D440: where the NPC key looks. With the console closed, the
	// crosshair and nothing else: the console keeps its selection after it
	// closes, and the player no longer sees it. With the console open, the
	// character selected in it. A selected actor the editor refuses (a child,
	// the player, one not loaded) is refused as it is: the key does not fall
	// back to the crosshair behind the player's back, the refusal says why.
	enum class Source
	{
		kConsoleSelection,
		kCrosshair,
	};

	inline constexpr Source PickSource(bool a_consoleOpen, bool a_hasSelection, bool a_selectionIsActor)
	{
		return a_consoleOpen && a_hasSelection && a_selectionIsActor ? Source::kConsoleSelection : Source::kCrosshair;
	}

	inline constexpr std::string_view SourceName(Source a_s)
	{
		return a_s == Source::kConsoleSelection ? kByConsoleSelection : kByCrosshair;
	}

	// Whether the key may act while a_consoleOpen and a_otherMenu (any other
	// menu that has the keyboard, or the game paused for another reason). The
	// console is the one menu the key reads through: with it open the key
	// acts only on a selection, since the crosshair means nothing behind it.
	inline constexpr bool KeyMayAct(bool a_consoleOpen, bool a_otherMenu, Source a_source)
	{
		if (a_otherMenu) {
			return false;
		}
		if (a_consoleOpen) {
			return a_source == Source::kConsoleSelection;
		}
		return true;
	}

	// What is said on the screen when the key was heard and may not act.
	inline constexpr const char* WhyKeyIgnored(bool a_otherMenu)
	{
		return a_otherMenu ? "Lifecast: close the open menu first, then press the key" :
		                     "Lifecast: select a character in the console first, then press the key";
	}

	// D391: the NPC key and its modifiers, set in Settings. On top of the
	// actor panel key's own rules (Panel/ActorProtocol.h JudgeKey, a_base),
	// the pair may not be the actor panel's pair: one press, two panels.
	enum class KeyRefusal
	{
		kNone,
		kBase,        // refused by the actor panel key's rules: a_base says why
		kActorPanel,  // the actor panel's pair
	};

	inline constexpr KeyRefusal JudgeKey(bool a_baseRefused, std::int64_t a_key, std::int64_t a_modifiers, std::int64_t a_actorKey,
		std::int64_t a_actorModifiers)
	{
		if (a_baseRefused) {
			return KeyRefusal::kBase;
		}
		if (a_key == a_actorKey && a_modifiers == a_actorModifiers) {
			return KeyRefusal::kActorPanel;
		}
		return KeyRefusal::kNone;
	}

	inline constexpr const char* WhyActorPanel()
	{
		return "This key opens the actor panel. Add Shift, Ctrl or Alt to it, or choose another.";
	}

	// The default: F11 alone, or Shift + F11 when the actor panel has F11.
	inline constexpr std::int64_t kDefaultKey = 0x57;
}
