// VrPad.h
// Lifecast - the VR controllers, while the panel has the focus (D384).
//
// In Skyrim VR the page is a Magelight view, and while it holds UI mode
// Magelight keeps the controllers from the game: the input sink of Pad.cpp
// hears nothing. Magelight's own gamepad layer is flat only (its API header:
// QueryCapability("gamepad") is 0 on VR). So the VR DLL reads the two hands
// itself, through the game's OpenVR system, and sends the page the same "pad"
// messages Pad.cpp sends on flat (Pad.h), so pad.js needs nothing new:
//
//   left stick          { "b": "LStick", "x", "y" }   the ring, as the D-pad
//   right stick         { "b": "RStick", "x", "y" }   turns the character
//   A (right hand)      { "b": "A", "phase" }         the click
//   X (left hand)       { "b": "B", "phase" }         back
//   left stick click    { "b": "LB", "phase" }        previous category
//   right stick click   { "b": "RB", "phase" }        next category
//   focus lost          { "reset": true }
//
// The trigger, the grip and B / Y are left to Magelight: the trigger is its
// laser's click, the grip grabs a page, and B / Y leaves UI mode.
//
// Read only while Panel::IsFocused(), on the game thread, about once a frame
// (a small thread posts the read as a task, one at a time). If OpenVR cannot
// be reached the reader writes one line and stops; the panel is not touched.
//
// Only the VR DLL compiles any of this (CMake option LIFECAST_VR). In the
// SE/AE DLL the macro below expands to nothing.

#pragma once

#ifdef LIFECAST_VR

namespace Lifecast::Panel::VrPad
{
	// Starts the reader. Call once, at kDataLoaded. Safe to call twice.
	void Install();
}

#	define LIFECAST_VR_PAD_INSTALL() ::Lifecast::Panel::VrPad::Install()

#else

#	define LIFECAST_VR_PAD_INSTALL() ((void)0)

#endif
