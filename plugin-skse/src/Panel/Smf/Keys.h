// Keys.h
// Lifecast - the game's scan codes as ImGui's keys, from the one key table.

#pragma once

#include "Panel/KeyTable.h"

#include "SKSEMenuFramework/SKSEMenuFramework.h"

namespace Lifecast::Panel::Smf::Keys
{
	struct Row
	{
		int dik;
		int imgui;
	};

	inline constexpr Row kRows[] = {
#define LIFECAST_KEY_ROW(dik, name, code, imgui) Row{ dik, ImGuiMCP::ImGuiKey_##imgui },
		LIFECAST_KEY_TABLE(LIFECAST_KEY_ROW)
#undef LIFECAST_KEY_ROW
	};

	// The ImGui key of a scan code; 0 for one that is not in the table.
	inline constexpr int ImGuiKeyOf(std::int64_t a_dik)
	{
		for (const auto& r : kRows) {
			if (r.dik == a_dik) {
				return r.imgui;
			}
		}
		return 0;
	}

	// The scan code pressed this frame, Escape included; 0 when none. A key
	// that is not in the table is not heard.
	inline int PressedNow()
	{
		if (ImGuiMCP::IsKeyPressed(ImGuiMCP::ImGuiKey_Escape, false)) {
			return 0x01;
		}
		for (const auto& r : kRows) {
			if (ImGuiMCP::IsKeyPressed(static_cast<ImGuiMCP::ImGuiKey>(r.imgui), false)) {
				return r.dik;
			}
		}
		return 0;
	}
}
