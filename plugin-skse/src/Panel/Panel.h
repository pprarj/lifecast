// Panel.h
// Lifecast
//
// The panel's page, on whichever web UI framework this install has. The
// frameworks are backends (Panel/Backend.h); this module picks one, once, and
// every caller talks to it through the functions below - no framework type
// crosses this header.
//
// WHICH BACKEND. A table, in order: Magelight UI, Prisma UI, Meridian UI,
// SKSE Menu Framework. Each web backend has its own page folder, and a
// release package carries only the folder of the backend it was made for -
// so the page installed says which backend the player chose:
//
//   Magelight UI  Data\Magelight\Lifecast\views\index.html
//   Prisma UI     Data\PrismaUI\views\Lifecast\index.html
//   Meridian UI   Data\MeridianUI\Lifecast\index.html
//
// The setting "backend" in Data\SKSE\Plugins\Lifecast\settings.json
// (Core/Settings.h) decides:
//
//   "auto"       the first of the table whose page is installed and whose
//                framework answered (the default)
//   "prisma", "magelight", "meridian"
//                that backend, whatever pages are installed
//
// NO FALLBACK. A forced backend that did not answer, or under "auto" no
// installed page whose framework answered, means no backend: another
// framework would open a page that is not there. The Lifecast then stays out
// of the way - one log line, one on-screen notice per game session naming the
// framework that is missing, no module installed - and RaceMenu opens as it
// always did.
//
// Lifetime: the page is created once, on first use, and then shown and hidden -
// never released and re-created while the game runs. The state of what the
// player has already edited lives in the page.

#pragma once

namespace Lifecast::Panel
{
	// Registers the panel's own bridge handlers. Call once from
	// SKSEPluginLoad; creates nothing.
	void Init();

	// Starts what a backend has to start before kDataLoaded (Prisma's API and
	// its exit-chord sink, Magelight's registration). Call once, from
	// kInputLoaded.
	void OnInputLoaded();

	// Picks the backend from the table and the "backend" setting, and logs the
	// choice. Call once, at kDataLoaded, after Core::Settings::Install().
	void Choose();

	// "prisma", "magelight", "meridian", or "none".
	const char* BackendName();

	// The framework's display name, as the packages are called: "Prisma UI",
	// "Magelight UI", "SKSE Menu Framework", "Meridian UI", or "no backend".
	const char* PackageName();

	// A backend was chosen. Without one the editing modules are not
	// installed: there is no page for them to talk to.
	bool HasBackend();

	// A game was loaded or started: with no backend, the on-screen notice is
	// shown, the first time only, once the load has faded in (a HUD message
	// sent while the Loading or Fader Menu is up is lost). Call on the game
	// thread.
	void OnGameLoaded();

	// What the Switcher does when the page itself heard the exit chord
	// (Magelight: the game hears no key while the page holds the keyboard).
	void SetExitHandler(void (*a_handler)());

	// Called by a backend, on the game thread, when its page heard the chord.
	void ExitChordHeard(const char* a_backend);

	// Creates the page if it does not exist yet, hidden. Returns false when
	// there is no backend, or it refused. Call on the game thread.
	bool Ensure();

	// Created and usable.
	bool Exists();

	// Shows or hides the page. Hiding also releases focus. Does nothing
	// without a page.
	void SetVisible(bool a_visible);
	bool IsVisible();

	// The actor panel's way to put the page on screen: the backend shows or
	// hides it, but the editor's "visibility" message is not sent, so the
	// editor part of the page stays as it is. Hiding also releases focus.
	void SetVisibleQuiet(bool a_visible);

	// Before RequestFocus(): the focus about to be taken pauses the world, or
	// not (Backend::SetWorldPause). Reset to false by the caller on closing.
	void SetWorldPause(bool a_pause);

	// One line with the backend's focus state, logged only while the page
	// exists and is hidden. For the moments after the editor, when the panel
	// is gone from the screen and another menu wants the keyboard.
	void LogHiddenState(const char* a_what);

	// RaceMenu's film is in front: the page stays on screen but without focus,
	// so the keyboard and the mouse belong to the film, and the page draws only a
	// small card saying which key brings the panel back. Not "visible" in the
	// sense of IsVisible(): the panel itself is not on screen. SetVisible() ends
	// the card, either way.
	void ShowCard(const char* a_key);

	// The way out of a focused panel: up to two DirectInput scan codes, the
	// second one 0 for a single key. Pressed while the panel is focused, focus
	// goes back to the game and the key reaches neither the page nor the game.
	// Called again every time the panel is shown rather than once.
	void ArmFocusChord(std::uint32_t a_key1, std::uint32_t a_key2);

	// Removes the chord, so the keys reach the game again.
	void DisarmFocusChord();

	// Asks for focus. Applied later than the call - at page load, or on the
	// next frame - so IsFocused() right after it may still say false. Only call
	// this with a way out already armed.
	void RequestFocus();

	// Gives the focus up, so the keyboard and the mouse reach the game again.
	// Also applied late: the read-back right after the call may still say focused.
	void ReleaseFocus();

	// Whether the page holds the focus now, as the backend reports it.
	bool IsFocused();

	// The page can receive a message now.
	bool PageReady();

	// Delivers one DLL-to-page message as JSON text. Only with PageReady().
	void Post(const std::string& a_text);
}
