// NpcBody.h
// Lifecast
//
// The body of the NPC in the editor: overlays (RaceMenu's node overrides),
// skin overrides, node transforms, body morphs and the OBody preset. All of it
// is kept by RaceMenu and OBody per character, not on the base, so the base's
// copy (NpcSnapshot) does not cover it.
//
// The body is read when the session opens, through the preset RaceMenu writes
// for the character. Cancel puts back what is no longer as it was, and only
// that; the close compares the two and says so in the log.

#pragma once

namespace Lifecast::Edit::NpcBody
{
	// The character's body as it is, kept until Closed.
	void Opened(RE::Actor* a_actor, RE::TESNPC* a_base);

	// Cancel, first half: every section that changed goes back. To be called
	// before the face is put back, since the presets that go with the face
	// carry the body the character has at that moment.
	void PutBack(RE::Actor* a_actor, RE::TESNPC* a_base);

	// Cancel, second half: RaceMenu gives overlay nodes to every character a
	// preset is loaded on. One that had none when the session opened loses them
	// again, now and after the tasks that load has queued.
	void DropNewOverlays(RE::Actor* a_actor);

	// Compares the body with the one kept, writes the line, and forgets it.
	void Closed(RE::Actor* a_actor, RE::TESNPC* a_base, const char* a_state);

	// The preset RaceMenu writes for the character now, as text. Empty when it
	// could not be written or read.
	std::string PresetText(RE::Actor* a_actor, RE::TESNPC* a_base);

	// The RaceMenu sliders the character had when the session opened
	// ("morphs.custom" of that preset), as JSON text: "[]" when there were none
	// or nothing is kept.
	std::string OpenedCustomMorphs();

	// ---- one slider of the body (D427) ----

	// Node or morph name -> value, all of one key.
	using Values = std::map<std::string, float, std::less<>>;

	// Whether the character's body, as it is loaded, has the node.
	bool HasNode(RE::Actor* a_actor, const char* a_node);

	// The node scales the character has under a_key.
	Values Scales(RE::Actor* a_actor, RE::TESNPC* a_base, const char* a_key);

	// One node's scale, third and first person. 1 takes the entry off. The body
	// is drawn with it in a game task (Redraw); a_final ends the gesture and
	// writes the line. False when RaceMenu's interface is not there.
	bool SetScale(RE::Actor* a_actor, RE::TESNPC* a_base, const char* a_node, const char* a_key, float a_value, bool a_final);

	// Draws the scales the body has now (D436). RaceMenu moves the one node, and
	// the bones below it wait for the actor's own update, which does not run
	// while the editor is open; so the whole skeleton is updated here, and the
	// camera goes with the head. Game thread.
	void Redraw(RE::Actor* a_actor, const char* a_why);

	// The body morphs the character has under a_key; a_others counts the rest.
	Values Morphs(RE::Actor* a_actor, const char* a_key, std::size_t* a_others = nullptr);
}
