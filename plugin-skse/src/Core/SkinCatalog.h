// SkinCatalog.h
// Lifecast
//
// The list of skins the Lifecast can put on an actor. Two sources, one list:
//
//   file      Data\SKSE\Plugins\Lifecast\skins\*.json - one file per mod that
//             brings skins; the mod manager serves it, no plugin is needed.
//   selector  the texture folders of RaceMenu Selector of Skins (slots 2-4),
//             looked for in the game's own file view at start and kept in
//             memory only. Nothing of that mod is copied or written.
//
// A file holds either an array of entries or an object with a "skins" array.
// One entry:
//
//   id      text, unique across every file ("<mod>.<skin>")
//   name    text shown in a list
//   sex     "female" | "male" - must match the actor's base when applied
//   races   optional list; "Plugin.esp|0xHEX" or "0xHEX" (Skyrim.esm). Absent
//           = any race
//   parts   object, at least one of body / hands / head / feet; each part an
//           object with at least one of diffuse, normal, specular,
//           subsurface - paths relative to Data\ (textures\...)
//   body    optional text, the name of an OBody preset to suggest
//
// An invalid entry is refused with the file, the id and the field in the log;
// a repeated id keeps the first and refuses the second.

#pragma once

namespace Lifecast::Core::SkinCatalog
{
	enum class Tex : std::size_t
	{
		kDiffuse = 0,
		kNormal,
		kSpecular,
		kSubsurface,
		kCount,
	};

	struct Part
	{
		std::uint32_t                                   slotMask{ 0 };
		std::array<std::string, static_cast<std::size_t>(Tex::kCount)> tex;  // empty = not set
	};

	struct Entry
	{
		std::string              id;
		std::string              name;
		bool                     female{ true };
		std::vector<std::string> races;  // as written; resolved when applied
		std::vector<Part>        parts;
		std::string              body;
		std::string              source;  // "file" | "selector"
	};

	// Reads every file and runs the Selector adapter. Call once, at
	// kDataLoaded. Calling it again rebuilds the list.
	void Load();

	// Parses one JSON text, adds the entries that pass and says why the others
	// did not. Public so that a probe can feed it a file of its own.
	// a_label is the file name used in the log.
	void AddFromText(const std::string& a_label, const std::string& a_text, std::size_t& a_read, std::size_t& a_refused);

	const std::vector<Entry>& Entries();
	const Entry*              Find(std::string_view a_id);

	// The SKEE slot index each texture kind is written under (SKEE's texture
	// set slots: 0 diffuse, 1 normal, 2 subsurface, 7 specular).
	std::uint8_t SkeeIndex(Tex a_kind);
}
