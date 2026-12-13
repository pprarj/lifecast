// NpcSliders.h
// Lifecast
//
// The game's 18 face sliders by RaceMenu's label, and which entries of the
// film's list the editor offers over an NPC (D389): only these, written to the
// NPC's base and read from it. RaceMenu's own sliders (SKEE, other plugins)
// act on the player.
//
// Pure: no game types, so it is tested outside the game.

#pragma once

#include <cstddef>
#include <string_view>

namespace Lifecast::Edit::NpcSliders
{
	struct Label
	{
		const char* text;
		int         index;
	};

	inline constexpr std::size_t kMorphCount = 18;

	// Against the faceData morph they show (TESNPC::FaceData::Morphs). Every
	// pair was read in game with both sides agreeing.
	inline constexpr Label kMorphs[kMorphCount] = {
		{ "Nose Length", 0 },
		{ "Nose Height", 1 },
		{ "Jaw Height", 2 },
		{ "Jaw Width", 3 },
		{ "Jaw Forward", 4 },
		{ "Cheekbone Height", 5 },
		{ "Cheekbone Width", 6 },
		{ "Eye Height", 7 },
		{ "Eye Width", 8 },
		{ "Brow Height", 9 },
		{ "Brow Width", 10 },
		{ "Brow Forward", 11 },
		{ "Mouth Height", 12 },
		{ "Mouth Forward", 13 },
		{ "Chin Width", 14 },
		{ "Chin Length", 15 },
		{ "Chin Forward", 16 },
		{ "Eye Depth", 17 },
	};

	// The same 18 sliders as the Russian game labels them (read from a
	// Russian game's film). Matched as a second table so a translated game
	// still finds them.
	inline constexpr Label kMorphsRu[kMorphCount] = {
		{ "\u0414\u043b\u0438\u043d\u0430 \u043d\u043e\u0441\u0430", 0 },
		{ "\u0412\u044b\u0441\u043e\u0442\u0430 \u043d\u043e\u0441\u0430", 1 },
		{ "\u0412\u044b\u0441\u043e\u0442\u0430 \u0447\u0435\u043b\u044e\u0441\u0442\u0438", 2 },
		{ "\u0428\u0438\u0440\u0438\u043d\u0430 \u0447\u0435\u043b\u044e\u0441\u0442\u0438", 3 },
		{ "\u0427\u0435\u043b\u044e\u0441\u0442\u044c \u0432\u043f\u0435\u0440\u0435\u0434", 4 },
		{ "\u0412\u044b\u0441\u043e\u0442\u0430 \u0441\u043a\u0443\u043b", 5 },
		{ "\u0428\u0438\u0440\u0438\u043d\u0430 \u0441\u043a\u0443\u043b", 6 },
		{ "\u0412\u044b\u0441\u043e\u0442\u0430 \u0433\u043b\u0430\u0437", 7 },
		{ "\u0420\u0430\u0441\u0441\u0442\u043e\u044f\u043d\u0438\u0435 \u043c\u0435\u0436\u0434\u0443 \u0433\u043b\u0430\u0437\u0430\u043c\u0438", 8 },
		{ "\u0412\u044b\u0441\u043e\u0442\u0430 \u0431\u0440\u043e\u0432\u0435\u0439", 9 },
		{ "\u0428\u0438\u0440\u0438\u043d\u0430 \u0431\u0440\u043e\u0432\u0435\u0439", 10 },
		{ "\u0411\u0440\u043e\u0432\u0438 \u0432\u043f\u0435\u0440\u0435\u0434", 11 },
		{ "\u0412\u044b\u0441\u043e\u0442\u0430 \u0433\u0443\u0431", 12 },
		{ "\u0413\u0443\u0431\u044b \u0432\u043f\u0435\u0440\u0435\u0434", 13 },
		{ "\u0428\u0438\u0440\u0438\u043d\u0430 \u043f\u043e\u0434\u0431\u043e\u0440\u043e\u0434\u043a\u0430", 14 },
		{ "\u0414\u043b\u0438\u043d\u0430 \u043f\u043e\u0434\u0431\u043e\u0440\u043e\u0434\u043a\u0430", 15 },
		{ "\u041f\u043e\u0434\u0431\u043e\u0440\u043e\u0434\u043e\u043a \u0432\u043f\u0435\u0440\u0435\u0434", 16 },
		{ "\u0413\u043b\u0443\u0431\u0438\u043d\u0430 \u0433\u043b\u0430\u0437\u043d\u0438\u0446", 17 },
	};

	inline int IndexIn(const Label (&a_table)[kMorphCount], std::string_view a_text)
	{
		for (const auto& l : a_table) {
			if (a_text == l.text) {
				return l.index;
			}
		}
		return -1;
	}

	// The face morph a film entry's text names, or -1.
	inline int MorphIndex(std::string_view a_text)
	{
		const int i = IndexIn(kMorphs, a_text);
		return i >= 0 ? i : IndexIn(kMorphsRu, a_text);
	}

	// D389: over an NPC an entry is offered only if it is one of the engine's
	// face morphs, and the first entry under its key (a repeat is "#n").
	inline bool Keeps(std::string_view a_kind, std::string_view a_key, std::string_view a_text)
	{
		return a_kind == "engine" && a_key.find('#') == std::string_view::npos && MorphIndex(a_text) >= 0;
	}

	// What the once-a-second look at the film's list does. RaceMenu fills the
	// list about a second after the editor opens (10 race entries at first),
	// so the list's shape is watched over an NPC too, and a new shape is a new
	// census; but the film's positions are the player's, so over an NPC they
	// are never taken as values (E28).
	enum class Look
	{
		kCensus,  // the list changed (or none was read): read it whole
		kValues,  // same list: take the positions that moved
		kNothing  // same list, over an NPC: the values are the base's
	};

	inline Look Decide(bool a_npc, std::size_t a_shapeNow, std::size_t a_shapeLast, bool a_ready)
	{
		if (!a_ready || a_shapeNow != a_shapeLast) {
			return Look::kCensus;
		}
		return a_npc ? Look::kNothing : Look::kValues;
	}
}
