// VrLog.h
// Lifecast - the Skyrim VR first-run trail (D383).
//
// The VR DLL has not run in the headset before. Each path whose behaviour
// there is unknown writes one line BEFORE it runs for the first time, so if
// the game falls, the last line of Lifecast.log names the step it fell on.
// The log is flushed on every line (Core/Log.cpp).
//
// Besides the trail: the runtime the DLL was loaded into, whether each film
// entry the Lifecast reads exists in the menu the VR RaceMenu opened, and
// which input devices the controller reaches the game as while the panel is
// up. The backend chosen and the SKEE interface versions already have their
// own lines (Panel/Panel.cpp Choose, Core/SkeeLink.cpp ReportInterfaces).
//
// Only the VR DLL compiles any of this (CMake option LIFECAST_VR, which also
// defines the macro). In the SE/AE DLL every macro below expands to nothing,
// so that binary does not change by a byte.

#pragma once

#ifdef LIFECAST_VR

namespace Lifecast::Core::VrLog
{
	// The runtime version the DLL was loaded into, and the build it is.
	void Runtime(const SKSE::LoadInterface* a_skse);

	// "before the first <what>", once per <what>.
	void Before(const char* a_what);

	// The Stage camera is left alone in VR: one line per <what>, the first
	// time it is skipped. Always returns true, so it reads as the guard.
	bool CameraOff(const char* a_what);

	// Once per game session, on the UI thread: each film entry the Lifecast
	// reads, found or not, and the movie's file.
	void FilmEntries();

	// The first few button events of each input device while the panel holds
	// the focus: device, id code and user event. Logs, never routes.
	void InputSeen(const RE::InputEvent* a_event);
}

#	define LIFECAST_VR_BEFORE(what) ::Lifecast::Core::VrLog::Before(what)
#	define LIFECAST_VR_FILM_ENTRIES() ::Lifecast::Core::VrLog::FilmEntries()
#	define LIFECAST_VR_INPUT_SEEN(event) ::Lifecast::Core::VrLog::InputSeen(event)

#else

#	define LIFECAST_VR_BEFORE(what) ((void)0)
#	define LIFECAST_VR_FILM_ENTRIES() ((void)0)
#	define LIFECAST_VR_INPUT_SEEN(event) ((void)0)

#endif
