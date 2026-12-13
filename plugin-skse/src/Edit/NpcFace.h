// NpcFace.h
// Lifecast
//
// D392: editing one thing on an NPC changes only that thing, wherever the
// face came from. The rebuild itself is RaceMenu's preset route (D380): the
// base is saved to a preset and loaded back, and from then on RaceMenu builds
// the head from its parts instead of using the finished head the game or an
// appearance mod ships. What exists only in the finished head is carried over
// here:
//
//   - the shape: the first edit rebuilds the head once as it was, reads it,
//     and the difference per vertex to the finished one goes into the preset
//     as sculpt. Sliders add on top; a part the player swaps has no difference.
//   - the textures: the face gets a texture set made of the finished head's
//     own textures, until the player picks another complexion; another part
//     gets them when its own would differ.
//   - the hair tint, when the finished head holds another one than the base.
//   - a part whose morph file is named but missing takes the game's own, in
//     memory only, when the vertex count is the same.
//
// What this keeps per NPC lives in memory; a finished edit goes into the save
// through NpcSave (E29), which builds the head again after every load.
// Every step is logged as [npc] keep.

#pragma once

#include "Edit/NpcBodyData.h"
#include "Edit/NpcKeep.h"
#include "Edit/NpcSaveData.h"
#include "Edit/NpcSnapshot.h"

namespace Lifecast::Edit::NpcFace
{
	// A session opened over this NPC: its head is read before anything is
	// edited, unless an earlier session already did.
	void Opened(RE::Actor* a_actor, RE::TESNPC* a_base);

	// A finished edit: the head is rebuilt with the base's values. The first
	// one of an NPC takes two or three rebuilds, over a few frames.
	void Rebuild(RE::Actor* a_actor, RE::TESNPC* a_base, const NpcSnapshot& a_before, const char* a_why);

	// Whether the first edit is still being worked out. The base holds its
	// old values meanwhile.
	bool Busy();

	// Once a frame, with a session open or not: a comparison under way ends by
	// itself. Returns true when one ended and the base holds its values again.
	bool Tick();

	// Puts everything back as it was when this session opened. Returns whether
	// the preset must be erased from RaceMenu and the game's own head brought
	// back; false when the NPC keeps the face an earlier session finished.
	bool Cancel(RE::Actor* a_actor, RE::TESNPC* a_base, const NpcSnapshot& a_before);

	// The edit stays; the save keeps it (NpcSave, E29).
	void Finished(const RE::TESNPC* a_base);

	// Whether the face sliders and the nose, eye and mouth types can move this
	// NPC's face; false with the reason once a rebuild showed they cannot.
	bool ShapeMoves(const RE::TESNPC* a_base, std::string& a_why);

	// The complexion the base names: the player's choice or the one it came
	// with, never the texture set made here.
	RE::BGSTextureSet* Complexion(const RE::TESNPC* a_base);

	// A hair colour form of this NPC's own, for a free colour: RaceMenu's form
	// for that is the player's.
	RE::BGSColorForm* OwnHairColor(const RE::TESNPC* a_base);

	// ---- the save (E29) ----

	// The bases whose edit was finished in this run of the game.
	std::vector<RE::TESNPC*> FinishedBases();

	// What the save takes of a finished base: the character, the preset of
	// the last rebuild, the textures each piece was painted with, the morph
	// files lent. False when the base has no finished edit.
	bool Persisted(const RE::TESNPC* a_base, NpcSaveData::Npc& a_out);

	// Whether this base has an edit in memory (finished or not).
	bool Has(const RE::TESNPC* a_base);

	// Whether a rebuild of this base is being worked out now.
	bool Working(const RE::TESNPC* a_base);

	// A load: what this run of the game kept of the base is dropped, and the
	// lent morph files given back. The base's values are the caller's.
	void Forget(const RE::TESNPC* a_base);

	// A morph file lent to a part again, from the save.
	bool LendAgain(const RE::TESNPC* a_owner, RE::BGSHeadPart* a_part, std::uint32_t a_index, const char* a_path);

	// The tint RaceMenu gives the base's mapped head.
	std::string TintPath(const RE::TESNPC* a_base);

	// The pieces a rebuild of the base draws, each with the morph file RaceMenu
	// files its shape by.
	std::vector<std::pair<std::string, std::string>> PieceHosts(const RE::TESNPC* a_base);

	// The names of the pieces these head parts draw, those of the parts they
	// bring along too. A part with no mesh draws none.
	std::vector<std::string> PieceNames(const std::vector<RE::BGSHeadPart*>& a_parts);

	// Whether this hair colour form is the one made here for the base.
	bool IsOwnHairColor(const RE::TESNPC* a_base, const RE::BGSColorForm* a_form);

	// Paints the pieces of this head the plan names. Returns how many were
	// painted; a_named gets how many the plan named.
	int PaintPlan(RE::Actor* a_actor, const std::vector<NpcSaveData::Paint>& a_plan, const NpcKeep::Head& a_now, int& a_named);

	// Rebuilds and their time since the session opened.
	// ---- presets (E31) -----------------------------------------------------------

	// The next rebuilds give the head a_shape, in place of what the finished
	// head had beyond its race's, and the next one the body of a_text too. To
	// be called with the base already holding the preset's parts and values,
	// right before the rebuild.
	void TakePreset(RE::Actor* a_actor, RE::TESNPC* a_base, const NpcSnapshot& a_before, NpcBodyData::Shape a_shape, std::string a_text,
		const char* a_why);

	// Writes the character as she is to a preset file, through RaceMenu's
	// preset interface, with a_mark in it. False when no file came out.
	bool SavePresetFile(RE::Actor* a_actor, RE::TESNPC* a_base, const std::string& a_file, const std::string& a_mark);

	std::uint32_t Rebuilds();
	double        RebuildMs();
}
