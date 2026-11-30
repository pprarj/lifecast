// ActorView.h
// Lifecast - the actor panel (skin and body of the player or a follower,
// Panel/ActorPanel.h) drawn with Dear ImGui, for the SKSE Menu Framework
// backend: the same "actor-*" messages the web page (panel/actor.js) trades,
// nothing here calls Edit/ or Core/.
//
// While the DLL says the panel is open ("actor", open true) this view is the
// only thing drawn, in place of the editor's; it ends on "actor-closed".
// Every function is called from View.cpp with the view's lock held, on the
// game thread, except Active().

#pragma once

#include "Panel/Smf/View.h"

#include <nlohmann/json.hpp>

namespace Lifecast::Panel::Smf::ActorView
{
	// One message from the DLL. True when it belongs to the actor panel.
	bool Receive(const std::string& a_type, const nlohmann::json& a_data);

	// The actor panel is the one on screen. Any thread.
	bool Active();

	// Draws the window and returns it as the view's frame (for the input form).
	Frame Draw(bool a_holds);

	// One line with the view's state, for the backend's LogState.
	void LogState(const char* a_what);
}
