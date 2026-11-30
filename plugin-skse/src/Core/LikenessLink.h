// LikenessLink.h
// Lifecast
//
// Whether the Likeness answers, and its plugin interface once it does - the
// same design as ObodyLink: the Likeness is never a dependency, and without it
// the Likeness section is not in the page.
//
//   when      kPostPostLoad
//   gate      a module named Likeness.dll is loaded (it only keeps the log clean;
//             the answer is the pointer the Likeness writes back)
//   question  a RequestPluginInterface message to "Likeness", version 3, and
//             version 2 when the Likeness refuses 3 (the Parse, spec and Next
//             controls are then not offered)
//   safe      only after LikenessIsReady, and until LikenessIsNoLongerReady
//
// The Likeness is expected to listen to a sender named "Lifecast" (its header
// says so). The request and the answer are both logged, so the first boot with
// both mods says whether that holds.
//
// The link is the provider (Edit/Likeness.h) the section talks to. It also
// registers the Lifecast as the Likeness's host, so the Likeness's own hotkey
// shows the section here instead of opening its panel over the editor; only in
// a package with a web page - the SMF package has no host to register.

#pragma once

namespace Lifecast::Core::LikenessLink
{
	// Asks the Likeness for its interface. Call once, at kPostPostLoad.
	void Request();

	// Registers the host, when the package draws a web page and the Likeness has
	// answered. Call at kDataLoaded after the backend is chosen; it also runs by
	// itself each time the Likeness becomes ready. Safe to call again.
	void RegisterHost();
}
