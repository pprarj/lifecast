// ObodyLink.h
// Lifecast
//
// Whether OBody NG answers, and its plugin interface once it does.
//
// OBody is never a dependency: without it the body section of the panel
// simply does not exist - no error, no warning, no requirement. So the
// question asked here is not "is OBody installed" but "does OBody answer",
// and the only thing that answers it is OBody's own plugin interface:
//
//   when      kPostPostLoad, the moment OBody's header documents
//   question  a RequestPluginInterface message dispatched to "OBody"
//   answer    the pointer OBody writes back - never the Dispatch return
//             value, whose meaning for a missing receiver is not documented
//   safe      only after the OBodyIsReady event, and until
//             OBodyIsNoLongerReady. The pointer can arrive minutes before
//             the event (measured: 63 s in one boot, 3min50s in another), so
//             the wait is an event and never a timer.
//
// Before dispatching, the module checks that a module named OBody.dll is
// loaded. That check is not the answer: it only keeps the player's log clean.
// Dispatching to a receiver that is not there makes CommonLib write a
// "Failed to dispatch" warning into this plugin's log, under this plugin's
// name, for the normal case of a player who never installed OBody. The answer
// is still the pointer.
//
// The files OBody ships are also looked at, once the data is loaded, and the
// result only goes to the log: it separates "not installed" from "installed
// and did not answer", two causes of the same null. It never decides what
// the panel shows.

#pragma once

namespace OBody::API
{
	class IPluginInterface;
}

namespace Lifecast::Core::ObodyLink
{
	// Asks OBody for its interface. Call once, at kPostPostLoad. Safe to call
	// twice (the second call does nothing).
	void Request();

	// Logs which of OBody's files are present - diagnostic only. Call once,
	// at kDataLoaded.
	void ReportFiles();

	// The interface while OBody says it is ready; nullptr before the
	// OBodyIsReady event, after OBodyIsNoLongerReady, and when OBody never
	// answered. Call on the game thread.
	OBody::API::IPluginInterface* Ready();

	// Runs on the game thread each time the answer of Ready() changes.
	using Callback = void (*)();
	void OnReadinessChanged(Callback a_fn);

	// ---- a body preset on any actor (1.7) ------------------------------
	//
	// Through OBody's own plugin interface. Nothing is queued: while OBody is
	// not ready the call answers kNotReady and assigns nothing. The Lifecast
	// keeps no state of its own - OBody holds the assignment and saves it.
	enum class BodyResult
	{
		kOk,
		kNotReady,       // OBody does not answer yet, or never did (also: not installed)
		kNoActor,
		kUnknownPreset,  // OBody does not know the name
	};
	const char* ToString(BodyResult a_r);

	// Assigns a_preset to a_actor and applies it at once.
	BodyResult AssignToActor(RE::Actor* a_actor, std::string_view a_preset);

	// Undoes the assignment (an empty preset name, OBody's own way).
	BodyResult UndoOnActor(RE::Actor* a_actor);

	// The names of OBody's presets for one sex, copied; empty when OBody is
	// not ready.
	std::vector<std::string> PresetNames(bool a_female);

	struct ActorBody
	{
		bool        ready{ false };  // false: OBody did not answer, the rest is empty
		std::string preset;          // what OBody holds for the actor, "" when none
		bool        female{ false }; // OBody's own IsFemale
	};
	ActorBody CurrentOnActor(RE::Actor* a_actor);
}
