// NpcSave.h
// Lifecast
//
// E29: an NPC edited and finished keeps its face through a save, a load, the
// cell unloading and the game being closed.
//
// RaceMenu builds an edited NPC's head from a preset it maps to the base, in
// memory only: the map is not in any save, and a load in the same run of the
// game keeps it, with texts of the game that ended: BeforeLoad lets go of it,
// and what is put back after is measured on the head (D447). The
// textures a head is painted with go away whenever the game builds the head
// again. So the Lifecast's own co-save keeps, for every finished base, its
// values, the preset text and the paint, and after every load puts them back:
// the preset is loaded on the character again, the values written, and the
// head painted once it is built. Each time the character's 3D loads again the
// head is painted again. A base edited in this run of the game that the
// loaded save does not have goes back to its package.
//
// Nothing goes into the game's own save: no change flag is set on the base.
// Every step is logged as [npc-save].

#pragma once

#include "Edit/NpcSnapshot.h"

namespace Lifecast::Edit::NpcSave
{
	// The co-save record handlers, once, from SKSEPluginLoad.
	void InstallCosave();

	// The 3D loaded event and the per-frame work; once, at kDataLoaded.
	void Install();

	// A load is about to start (kPreLoadGame), with this game still whole: every
	// preset RaceMenu keeps of an edited base gives its place to one without
	// shape or body.
	void BeforeLoad(const char* a_why);

	// After a load (kPostLoadGame) or a new game (kNewGame).
	void AfterLoad(const char* a_why);

	// The first edit of a base in this run of the game: what it was before.
	void Touched(const RE::TESNPC* a_base, const NpcSnapshot& a_before, RE::FormID a_ref);

	// Whether this base's head is, for a moment after a load, the one without
	// its shape: no session opens on it.
	bool PuttingBack(const RE::TESNPC* a_base);

	// Whether the save loaded has an edit of this base.
	bool Has(const RE::TESNPC* a_base);

	// Puts the saved edit on again (a session cancelled over a base the save
	// had edited). Returns whether there was one.
	bool Reapply(RE::Actor* a_actor, RE::TESNPC* a_base, const char* a_why);
}
