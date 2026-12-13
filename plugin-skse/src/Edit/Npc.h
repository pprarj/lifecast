// Npc.h
// Lifecast
//
// The editor over an NPC (D389, route A of D380). The RaceSex Menu is opened
// over the player as always; for that session the edited actor
// (Edit/EditedActor) is the NPC, and the sections write its actor base. The
// face reaches the NPC's head through RaceMenu's own preset route: the base is
// saved to a preset named by the Lifecast for that NPC and loaded back, which
// maps the base to the preset and rebuilds the head - once a finished edit,
// never per slider tick. What the finished head has and its parts do not -
// shape, textures, hair tint - is carried over, so that an edit changes only
// what was edited (D392, Edit/NpcFace.h).
//
// Opened two ways, both into the same editor: the NPC key (D391; F11 by
// default, set in Settings through Panel/ActorKey.h), which takes the
// character under the crosshair, or with the console open the one selected in
// it (D440); or selecting the NPC in the console and typing "lcnpc". The
// refusals are in Edit/NpcProtocol.h. The camera is pointed at the NPC's head
// and held there until the menu closes (Panel/Stage.h, AimAtNpc, HoldNpc).
//
// On open the base's fields are copied. Cancel puts them back and erases the
// map (CharGen.ClearPreset); finish keeps the edited base until the game
// process ends (keeping it across a save is later work).
//
// Every step is logged under [npc]: the open (how, reference, base, unique or
// generic), each rebuild with its time, cancel, finish, and what changed in the
// player while the menu was open, field by field. The first edit asks the
// player nothing (D390).

#pragma once

#include "Edit/NpcBodyData.h"

namespace Lifecast::Edit::Npc
{
	// Registers the key, the console command, the menu callbacks and the page
	// messages. Call once at kDataLoaded, after Session and Settings.
	void Install();

	// Whether the editor is open (or opening) over an NPC.
	bool Active();

	// Whether a message type from the page is one the NPC mode refuses: a
	// section that only the player has (race and sex, Likeness, Compare, tints,
	// light, camera, the swap to RaceMenu). Panel/Bridge asks.
	bool Refuses(std::string_view a_type);

	// D416: says the NPC mode to the page again (a page that missed the first
	// "npc-state" gets it here), before a refusal. Not to the SMF view, which
	// draws its own and has never missed it. a_why is logged.
	void SayStateAgain(const char* a_why);

	// The rebuild of an NPC session, in place of the player's DoReset3D
	// (Edit/Session). a_why is logged.
	void Rebuild(const char* a_why);

	// The same, taking the shape of a preset and the body of its text a_text
	// (E31). To be called with the preset's parts and values already on the base.
	void TakePreset(NpcBodyData::Shape a_shape, std::string a_text, const char* a_why);
}
