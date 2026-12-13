// VrStage.h
// Lifecast - the body turn and the panel size in Skyrim VR (D385, D386).
//
// THE TURN. On flat the Stage turns the body with CharGen.SetPlayerRotation,
// which writes the local rotation of the player's root node once and lets the
// engine carry it to every node below on its next update. In VR that write
// does not last: the native race menu update rewrites the root every frame.
//
// E21 asked RaceMenu VR 2's own avatar rotation (slider "avatarYaw") for the
// turn. That turned the body, but hands and feet came apart from it at large
// angles (D386): RaceMenu VR 2 applies that slider in a preview mode that
// copies each node's world transform turned, with no engine update of the
// nodes (no skin, collision or bounds pass).
//
// E22 (D386) turns the body itself, the flat way, every frame: right after
// the native race menu update (a wrapper on the menu's ProcessMessage, put on
// top of whatever is already there, RaceMenu VR 2's own wrapper included),
// it turns the root's local rotation about the vertical axis and runs the
// engine's own update of the whole subtree (NiAVObject::Update), the pass that
// recomputes every node from its parent. Before the next native update the
// root gets its own rotation back, so the native update starts from the pose
// it wrote. RaceMenu VR 2's slider stays at 0 and its preview never runs.
// Closing the menu gives the root its rotation back and updates the subtree
// once more.
//
// THE PROOF, in the log under [vrturn]: every turned frame compares where the
// hands, forearms, feet, calves and the upper spine are relative to the root
// right after the turn with where they are at the next menu update (after
// whatever ran in between, the drawing of the frame included). Each arrival
// of a turn logs the worst of that since the previous arrival, and whether
// the root kept the turn. Once per opening, the skinned shapes of the body
// are checked for bones that are not under the root or whose skin does not
// read the bone's own world transform.
//
// THE SIZE. On flat the panel's size is the page's CSS (--panel-scale). In
// VR the page is a Magelight overlay of a fixed width in metres, so the VR
// DLL sets that width (Panel/MagelightBackend.h, MagelightVrPanelScale) and
// the page leaves its CSS at 1 there.
//
// Only the VR DLL compiles any of this (CMake option LIFECAST_VR). In the
// SE/AE DLL the macro below expands to nothing.

#pragma once

#ifdef LIFECAST_VR

#	include <functional>

namespace Lifecast::Panel::VrStage
{
	// Asks for the turn (degrees from the opening pose, -180 to 180). The
	// angle is applied from the next native race menu update on. Returns
	// false only when the menu's update could not be wrapped; then a_flat (the
	// flat write) is called and its result returned.
	bool Turn(RE::GFxValue& a_cg, double a_deg, const std::function<bool()>& a_flat);

	// The Stage's turn arrived at a_deg: the proof line since the last one.
	void Arrived(RE::GFxValue& a_cg, double a_deg);
}

#	define LIFECAST_VR_STAGE_ARRIVED(cg, deg) ::Lifecast::Panel::VrStage::Arrived(cg, deg)

#else

#	define LIFECAST_VR_STAGE_ARRIVED(cg, deg) ((void)0)

#endif
