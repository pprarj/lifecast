// Common.h
// Lifecast - what the parts of the ImGui view share (defined in View.cpp).

#pragma once

#include <nlohmann/json.hpp>

namespace Lifecast::Panel::Smf::Common
{
	// D389: true while the editor is over an NPC ("npc-state"); what only the
	// player has is not drawn then.
	bool NpcMode();

	// D392: the NPC's face cannot be reshaped - its sliders and the nose, eye
	// and mouth types are greyed. Render thread, as the drawing.
	bool ShapeLocked();

	// Greys what is drawn while it lives.
	class Greyed
	{
	public:
		explicit Greyed(bool a_on);
		~Greyed();
		Greyed(const Greyed&) = delete;
		Greyed& operator=(const Greyed&) = delete;

	private:
		bool _on;
	};

	// Queues one bridge message; View's Flush hands it to the bridge.
	void Send(std::string_view a_type, nlohmann::json a_data = nlohmann::json::object());

	// Notes where the last widget was drawn, for the state line a test bench
	// clicks by. Widgets out of view are left out.
	void Rect(std::string_view a_name);

	// Inside a popup the view opened (the pose list): while it is open it is
	// one of the view's windows for the input form, as the three are, and its
	// widgets are noted for the bench whatever the clip. PopupEnd before the
	// popup ends.
	void Popup(const char* a_name);
	void PopupEnd();

	// Logs the layout line a few frames from now, once what just changed
	// (a section, a search, a rebuilt list) has been drawn.
	void LayoutSoon();

	// One row of a bar drawn centred in its window, as the page's centred
	// flex rows (1.8.0 E23): RowBegin moves the cursor by the width the row
	// had the frame before, RowEnd measures it again after its last item.
	void RowBegin(std::string_view a_id);
	void RowEnd(std::string_view a_id);

	// A row's < > or an arrow key over a slider changed a value this frame:
	// the arrow was the row's, not a move between the view's windows.
	void ArrowUsed();

	// ASCII lower case; other bytes as they are.
	std::string Lower(std::string a_s);

	// A chip of the panel's head (.region-chip): the one on is drawn in the
	// accent over the selected row colour. True when clicked.
	bool Chip(const char* a_label, bool a_on);

	// Signs a list as received (fields joined by a tab, one line per item),
	// compares it with the DLL's stamp and answers "list-sig" once per list
	// (defined in Face.cpp, which counts the answers).
	void Verify(const std::string& a_key, const std::string& a_canonical, std::size_t a_n,
		const nlohmann::json& a_stamp);
}
