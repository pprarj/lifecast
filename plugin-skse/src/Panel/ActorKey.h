// ActorKey.h
// Lifecast
//
// The key that opens and closes the actor panel: which one it is, and how the
// player changes it in the panel's Settings (D365, revising D340). The key of
// the editor over an NPC (D391) is kept here the same way, on its own
// messages ("npc-key-*", "npc-key"), with its own default (F11, or Shift + F11
// when the actor panel has F11 alone) and never the actor panel's pair.
//
// THE PAIR. A DirectInput scan code and its modifiers (Panel/ActorProtocol.h),
// kept as ONE atomic value, so a reader on any thread sees the old pair or the
// new one and never half of each. The file keeps two settings
// ("actorPanelKey", "actorPanelModifiers"), written together; a change holds
// from the next press, with no restart. "[actor] open key now ..." is logged
// at a change and only then.
//
// THE MESSAGES (the page and the SKSE Menu Framework view send the same):
//
//   page -> dll  "actor-key-get"     {}
//   page -> dll  "actor-key-listen"  { on }    the next key pressed is the new one
//   page -> dll  "actor-key-heard"   { code }  a key the page saw while listening
//                                    { dik }   the same, from the ImGui view
//   page -> dll  "actor-key-set"     { modifiers }  the boxes
//   page -> dll  "actor-key-reset"   {}        F10 alone
//   dll -> page  "actor-key"         { key, modifiers, text, listening, why, warn, reset }
//   (the NPC editor's key: the same five messages and the answer, "npc-key")
//
// LISTENING. The page cannot always name the key it sees (on Prisma its code
// is empty), and on Magelight the game's input sees nothing while the page has
// the focus; so whichever hears first answers - the game's input sink
// (Panel/ActorPanel.cpp), the page or the ImGui view - and the rest are
// ignored, because listening ends with the first. Only while the RaceSex Menu
// is open, and for ten seconds at most. Escape ends it with nothing changed; a
// modifier is not a key and is not heard; a refused key says why and the pair
// stays.
//
// A key the game uses is a warning, never a refusal.

#pragma once

namespace Lifecast::Panel::ActorKey
{
	struct Pair
	{
		int key;        // DirectInput scan code
		int modifiers;  // ActorProtocol::kShift, kCtrl, kAlt
	};

	// The pair in force. Any thread.
	Pair Current();

	// D391: the NPC editor's pair in force. Any thread.
	Pair CurrentNpc();

	// Whether the next key pressed is the new one (either key). Any thread.
	bool Listening();

	// The same, and for a moment after a key was heard: the ears that did not
	// answer may still be about to see the same press, and nothing is to act on
	// it. Any thread.
	bool Capturing();

	// A key heard by the game's input while listening; any other time it does
	// nothing. Ends the listening at once. Any thread.
	void HeardFromGame(int a_dik);

	// Ends the listening, if it is on, with nothing changed. Game thread.
	void Cancel(const char* a_why);

	// Reads the settings and registers the messages. Call once, after
	// Core::Settings::Install(), on the thread that calls it.
	void Install();
}
