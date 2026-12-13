// ActorSkin.h
// Lifecast
//
// A catalog skin put on any actor, through SKEE's skin override by reference
// (Core/SkeeLink). The Lifecast keeps no state of its own for this: SKEE
// holds the override and saves it, and what an actor "has" is read back from
// SKEE and matched against the catalog. The player goes through the same
// door as any other actor.

#pragma once

#include "Core/SkinCatalog.h"

namespace Lifecast::Core::ActorSkin
{
	enum class Result
	{
		kOk,
		kNoActor,
		kNoSkee,        // SKEE's Override interface is not there
		kUnknownEntry,  // the id is not in the catalog
		kWrongSex,      // the entry is for the other sex than the actor's base
		kWrongRace,     // the entry lists races and the actor's is not one
	};
	const char* ToString(Result a_r);

	// Writes every texture of the entry. Whatever this module wrote for an
	// earlier entry is removed first, so a part the new entry lacks does not
	// keep the old texture. a_why gets the refusal's reason.
	Result Apply(RE::Actor* a_actor, std::string_view a_id, std::string& a_why);

	// Removes what Apply writes (body, hands, head, feet; the four texture
	// kinds): the actor goes back to the skin its base has. Overrides written
	// by other mods on other slots or keys are not touched.
	Result Remove(RE::Actor* a_actor, std::string& a_why);

	enum class State
	{
		kDefault,  // no override this module could have written
		kEntry,    // the overrides read back are exactly an entry's
		kCustom,   // overrides are there and match no entry
		kNoSkee,
	};
	// Whether the entry could be applied to the actor by sex and race, without
	// writing anything: the filter of the panel's list.
	bool Fits(RE::Actor* a_actor, const SkinCatalog::Entry& a_entry);

	struct Current
	{
		State       state{ State::kDefault };
		std::string id;       // the entry, with kEntry
		std::string diffuse;  // body diffuse as read back; with kCustom and no body texture, the first diffuse on any part
		std::string normal;   // body normal as read back
		std::string raw;      // every override SKEE reports for the slots and kinds this module writes
	};
	Current     Read(RE::Actor* a_actor);
	const char* ToString(State a_s);

	// SKEE's skin override of a string does not survive a second save/load
	// (its string table drops the entry when the loaded override replaces the
	// one that was alive). So the module keeps its own record - which actor
	// has which catalog entry - in the SKSE cosave, and writes the entry
	// again after every load. Only catalog entries are recorded.
	void InstallCosave();                 // once, from SKSEPluginLoad

	// Another module's record in the same co-save (one unique id per plugin).
	// The load handler returns whether the record was its own.
	using ExtraSave = void (*)(SKSE::SerializationInterface*);
	using ExtraLoad = bool (*)(SKSE::SerializationInterface*, std::uint32_t a_type, std::uint32_t a_version, std::uint32_t a_length);
	using ExtraRevert = void (*)(SKSE::SerializationInterface*);
	void AddCosaveRecord(ExtraSave a_save, ExtraLoad a_load, ExtraRevert a_revert);  // before the first save or load
	void ReapplyAll(const char* a_why);   // after a load (kPostLoadGame)
}
