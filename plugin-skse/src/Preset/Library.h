// Library.h
// Lifecast
//
// The presets on disk: RaceMenu's preset folder, listed for the panel.
//
// The folder is Data\SKSE\Plugins\CharGen\Presets\, the one RaceMenu itself
// saves to and loads from, and every folder under it. Only *.jslot is listed; RaceMenu's older binary .slot format is not.
//
// The list is cheap on purpose: a directory walk, every depth, no file opened. Search and
// sort happen in the page, over the list it already has - nothing crosses
// the bridge per key typed. Whether each file actually reads as a preset is
// checked afterwards, off the game thread, and arrives as a second message:
// a bad file is marked in the list, it never costs the list.
//
// Messages (see Panel/Bridge.h for the envelope; the DLL also sends the list
// by itself when the panel comes on screen and after a save):
//
//   page -> dll  "presets-get"      {}
//   dll -> page  "presets"          { "folder": text, "ms": n,
//                                     "items": [ { "name", "time", "size", "temp" } ] }
//                                     time = last write, Unix seconds
//                                     temp = true: a result of the Likeness nobody
//                                     saved over (Edit/Likeness.h, IsTemporary). The
//                                     page counts the name and draws no row for it;
//                                     absent on every other preset
//
// A preset's name is its identity, and since D349 it is the path relative to
// the preset folder, without the extension, with '/' between folders: a file
// in the top folder is "Nord", one in a folder is "Warriors/Nord". So a
// preset in the top folder keeps the name it had, and two "Nord" in
// different folders are two presets. The pages show the name as it comes,
// folder first, and search it whole. Every message that carries a preset
// name ("preset-load", "preset-save", "presets-checked" and the answers)
// carries this one. New presets are saved in the top folder only.
//   dll -> page  "presets-checked"  { "checked": n, "ms": n,
//                                     "bad": [ { "name", "why" } ] }

#pragma once

#include <filesystem>

namespace Lifecast::Preset::Library
{
	// Relative to the game's working directory, which is the game folder.
	// Under Mod Organizer the virtual file system merges every mod's copy
	// of this folder, and new files land in its overwrite.
	inline constexpr auto kFolder = "Data\\SKSE\\Plugins\\CharGen\\Presets";
	inline constexpr auto kExtension = ".jslot";

	// The file RaceMenu writes a save preview into before an overwrite
	// (Save.h). Never listed, in any folder, and refused as a name for a
	// preset.
	inline constexpr auto kPreviewName = "zz Lifecast - save preview";

	// The separator between folders in a preset's name.
	inline constexpr char kSeparator = '/';

	std::filesystem::path Folder();

	// Walks the folder and sends "presets", then starts the check that
	// sends "presets-checked". Game thread. Also runs every time the panel
	// comes on screen: RaceMenu may have saved a preset meanwhile.
	void SendList();

	// Registers the bridge handlers. Call once, after kDataLoaded.
	void Install();
}
