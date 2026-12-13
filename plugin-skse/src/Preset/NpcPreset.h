// NpcPreset.h
// Lifecast
//
// Presets while the editor is open over an NPC. RaceMenu's preset editor, the
// way the player's presets go (Load, Save), always acts on the player, so here
// they go through RaceMenu's preset interface with the NPC.
//
// A preset made for another race or sex is refused (D420). One that fits
// brings the shape of the face, the head parts, the hair colour, the weight
// and the body; the face's skin stays the character's own, so that it still
// matches the neck (D421).

#pragma once

namespace Lifecast::Preset::NpcPreset
{
	// Puts the preset on the NPC in the editor. a_bytes is the file. Empty when
	// it was applied, otherwise what to tell the player; a refused preset
	// changed nothing. Game thread.
	std::string Apply(const std::string& a_name, const std::string& a_bytes);

	// Writes the NPC in the editor to a_file (relative to the game's folder).
	// a_name is for the log. Empty when the file is there, otherwise what to
	// tell the player. Game thread.
	std::string Write(const std::string& a_name, const std::string& a_file);
}
