// NpcHead.h
// Lifecast
//
// Reads the head an actor shows: per piece, the morphed vertices ("FOD"), the
// bones it is skinned to, the textures and the hair tint (D392). Read only.

#pragma once

#include "Edit/NpcKeep.h"

namespace Lifecast::Edit::NpcHead
{
	// Empty when the actor has no 3D or no face. Main thread.
	NpcKeep::Head Read(RE::Actor* a_actor);

	// The same geometries with the same content.
	bool Same(const NpcKeep::Head& a_a, const NpcKeep::Head& a_b);
}
