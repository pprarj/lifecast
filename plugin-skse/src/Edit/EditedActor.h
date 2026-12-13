// EditedActor.h
// Lifecast
//
// The actor the editor edits (D375). Every edit that should follow the actor
// the RaceSex Menu shows asks here instead of reading the player itself, so
// that following another actor is a change in this one file.
//
// It is the player, except while the editor is open over an NPC (D389,
// Edit/Npc): the menu is still opened over the player (Panel/Switcher), and
// the edits go to the NPC. What stays on the player on purpose, and so does not ask
// here: the new-game check of the finish button (Edit/Finish), the command
// that opens the editor (Panel/Switcher), the comparison copy (Edit/Compare),
// the actor panel (Panel/ActorPanel) and the stage camera (Panel/Stage).

#pragma once

namespace Lifecast::Edit::EditedActor
{
	namespace detail
	{
		// D389: the NPC the editor was opened over, while that session lasts.
		inline RE::ActorHandle g_npc;
		inline bool            g_npcSet = false;
	}

	// D389: from the open of an NPC session to its close, every edit goes to
	// this actor instead of the player (Edit/Npc). Game thread.
	inline void SetNpc(RE::Actor* a_npc)
	{
		detail::g_npc = a_npc ? a_npc->GetHandle() : RE::ActorHandle{};
		detail::g_npcSet = a_npc != nullptr;
	}

	inline void ClearNpc()
	{
		detail::g_npc = RE::ActorHandle{};
		detail::g_npcSet = false;
	}

	// Whether the edited actor is an NPC (D389).
	inline bool IsNpc()
	{
		return detail::g_npcSet;
	}

	// The edited actor, or null before there is a player. In an NPC session
	// it is that NPC, and null if the NPC is gone: an edit then lands
	// nowhere, never on the player.
	inline RE::Actor* Get()
	{
		if (detail::g_npcSet) {
			auto npc = detail::g_npc.get();
			return npc.get();
		}
		return RE::PlayerCharacter::GetSingleton();
	}

	// Its actor base, or null.
	inline RE::TESNPC* Base()
	{
		auto* actor = Get();
		return actor ? actor->GetActorBase() : nullptr;
	}

	// `0001A66E "Hulda"`, or `the player`: who an edit went to, for the log.
	inline std::string Who(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return "nobody";
		}
		if (a_actor->IsPlayerRef()) {
			return "the player";
		}
		const char* name = a_actor->GetDisplayFullName();
		return std::format("{:08X} \"{}\"", a_actor->GetFormID(), name ? name : "");
	}

	inline std::string Who() { return Who(Get()); }

	// The edited actor as the player, or null when it is someone else. Only
	// for what the player alone has: the running game's tint mask list
	// (Edit/Tints). Another actor's tints are its base's tint layers.
	inline RE::PlayerCharacter* AsPlayer()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		return player && Get() == player ? player : nullptr;
	}
}
