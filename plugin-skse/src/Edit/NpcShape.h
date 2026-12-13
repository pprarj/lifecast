// NpcShape.h
// Lifecast
//
// Height, scales and body sliders over an NPC (D427): which rows there are,
// what each one writes, and what a value means. RaceMenu's own rows can not be
// used there: the scripts behind them write to the player. The DLL writes the
// same thing to the NPC, under the same key, so the mod that owns the slider
// finds its own value.
//
// Pure: no game types, so it is tested outside the game.

#pragma once

#include "Edit/NpcShapeTables.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Lifecast::Edit::NpcShape
{
	// ---- RaceMenu's "Body Scales" ----------------------------------------------------

	enum class Who
	{
		kAlways,  // every character
		kNode,    // whoever has the node
		kFemale   // a woman who has the node
	};

	struct Scale
	{
		const char* text;  // RaceMenu's label, translated by its film
		const char* callback;
		const char* node;
		float       min;
		float       max;
		Who         who;
	};

	inline constexpr const char* kScaleTab = "rsm_body_scale";
	inline constexpr const char* kScaleKey = "RSMPlugin";
	inline constexpr float       kScaleStep = 0.01f;

	inline constexpr Scale kScales[] = {
		{ "$Height", "ChangeHeight", "NPC", 0.25f, 2.0f, Who::kAlways },
		{ "$Head", "ChangeHeadSize", "NPC Head [Head]", 0.01f, 3.0f, Who::kNode },
		{ "$Left Breast", "ChangeLeftBreast", "NPC L Breast", 0.1f, 3.0f, Who::kFemale },
		{ "$Right Breast", "ChangeRightBreast", "NPC R Breast", 0.1f, 3.0f, Who::kFemale },
		{ "$Left Breast Curve", "ChangeLeftBreastCurve", "NPC L Breast01", 0.1f, 3.0f, Who::kFemale },
		{ "$Right Breast Curve", "ChangeRightBreastCurve", "NPC R Breast01", 0.1f, 3.0f, Who::kFemale },
		{ "$Left Glute", "ChangeLeftButt", "NPC L Butt", 0.1f, 3.0f, Who::kFemale },
		{ "$Right Glute", "ChangeRightButt", "NPC R Butt", 0.1f, 3.0f, Who::kFemale },
		{ "$Left Biceps", "ChangeLeftBiceps", "NPC L UpperarmTwist1 [LUt1]", 0.1f, 2.0f, Who::kNode },
		{ "$Right Biceps", "ChangeRightBiceps", "NPC R UpperarmTwist1 [RUt1]", 0.1f, 2.0f, Who::kNode },
		{ "$Left Biceps 2", "ChangeLeftBiceps2", "NPC L UpperarmTwist2 [LUt2]", 0.1f, 2.0f, Who::kNode },
		{ "$Right Biceps 2", "ChangeRightBiceps2", "NPC R UpperarmTwist2 [RUt2]", 0.1f, 2.0f, Who::kNode },
		{ "$Quiver Scale", "ChangeQuiverScale", "QUIVER", 0.1f, 3.0f, Who::kNode },
		{ "$Bow Scale", "ChangeBowScale", "WeaponBow", 0.1f, 3.0f, Who::kNode },
		{ "$Axe Scale", "ChangeAxeScale", "WeaponAxe", 0.1f, 3.0f, Who::kNode },
		{ "$Sword Scale", "ChangeSwordScale", "WeaponSword", 0.1f, 3.0f, Who::kNode },
		{ "$Mace Scale", "ChangeMaceScale", "WeaponMace", 0.1f, 3.0f, Who::kNode },
		{ "$Shield Scale", "ChangeShieldScale", "SHIELD", 0.1f, 3.0f, Who::kNode },
		{ "$Weapon Back Scale", "ChangeWeaponBackScale", "WeaponBack", 0.1f, 3.0f, Who::kNode },
		{ "$Weapon Scale", "ChangeWeaponScale", "WEAPON", 0.1f, 3.0f, Who::kNode },
	};

	inline bool Appears(const Scale& a_s, bool a_female, bool a_hasNode)
	{
		switch (a_s.who) {
		case Who::kAlways:
			return true;
		case Who::kNode:
			return a_hasNode;
		case Who::kFemale:
			return a_female && a_hasNode;
		}
		return false;
	}

	// ---- what a row writes -----------------------------------------------------------

	enum class To
	{
		kFace,   // a morph of the base's face (NpcSliders)
		kScale,  // the scale of a node
		kMorph,  // a body morph
		kReset   // the mod's own "Reset": clears the morphs under its key
	};

	struct Route
	{
		To          to = To::kFace;
		const char* name = "";  // the node, or the morph
		const char* key = "";   // what it is written under
	};

	struct Row
	{
		std::string text;
		std::string callback;
		const char* tab = "";
		float       min = 0.0f;
		float       max = 0.0f;
		float       step = 0.0f;
		float       value = 0.0f;
		Route       route;
	};

	// The value that says "as the character is": it is not written, the entry
	// is taken off. So an edit undone leaves nothing behind.
	inline float Neutral(To a_to) { return a_to == To::kScale ? 1.0f : 0.0f; }

	inline bool IsNeutral(To a_to, float a_v) { return std::abs(a_v - Neutral(a_to)) < 0.0005f; }

	// A value held to the row's range.
	inline float Held(float a_v, float a_min, float a_max)
	{
		return std::isfinite(a_v) ? (std::clamp)(a_v, a_min, a_max) : a_min;
	}

	// a_hasNode(node) -> bool, a_value(node) -> float.
	template <class HasNode, class ValueOf>
	void AddScales(std::vector<Row>& a_out, bool a_female, HasNode&& a_hasNode, ValueOf&& a_value)
	{
		for (const auto& s : kScales) {
			if (Appears(s, a_female, a_hasNode(s.node))) {
				a_out.push_back({ s.text, s.callback, kScaleTab, s.min, s.max, kScaleStep, a_value(s.node),
					{ To::kScale, s.node, kScaleKey } });
			}
		}
	}

	// The table of a mod's tab, or null when it is not one of kMorphTabs.
	inline const MorphTab* TabOf(std::string_view a_key, std::string_view a_title)
	{
		for (const auto& t : kMorphTabs) {
			if (a_key == t.key && a_title.find(t.mark) != std::string_view::npos) {
				return &t;
			}
		}
		return nullptr;
	}

	inline constexpr float kResetAt = 2.0f;  // "Reset" runs 0 to 2 by 1, and acts there

	// The mod's "Load Preset" and "Save Preset" are not rows here: they open a
	// menu of the mod's for the player. a_value(morph) -> float.
	template <class ValueOf>
	void AddMorphs(std::vector<Row>& a_out, const MorphTab& a_tab, bool a_female, ValueOf&& a_value)
	{
		if (a_tab.femaleOnly && !a_female) {
			return;
		}
		const std::string callback = a_tab.callback;
		a_out.push_back({ "Reset", callback + "Reset", a_tab.key, 0.0f, kResetAt, 1.0f, 0.0f, { To::kReset, "", a_tab.morphKey } });
		for (const auto& m : a_tab.morphs) {
			a_out.push_back({ m.label, callback + a_tab.between + m.name, a_tab.key, a_tab.min, a_tab.max, a_tab.step, a_value(m.name),
				{ To::kMorph, m.name, a_tab.morphKey } });
		}
	}

	// ---- "Reset" and the history -----------------------------------------------------

	// The history puts a row back by sending its older value. For "Reset" that
	// says nothing by itself: the row rests at 0 after it acted, and what has to
	// come back is every morph it cleared. This follows the row's finished
	// gestures as the history does, and answers what each one means. Values is
	// what a reset cleared.
	template <class Values>
	class ResetTrail
	{
	public:
		enum class Act
		{
			kNothing,
			kClear,   // clear the morphs, and give Cleared() what they held
			kRestore  // put back what Taken() returns
		};

		// a_back: the value comes from the history, not from the hand.
		Act Take(float a_v, bool a_back)
		{
			const int v = static_cast<int>(std::lround(a_v));
			if (a_back && v < kActs && !_steps.empty() && _steps.back().before == v) {
				auto step = std::move(_steps.back());
				_steps.pop_back();
				_at = v;
				if (step.after >= kActs) {
					_taken = std::move(step.cleared);
					return Act::kRestore;
				}
				return Act::kNothing;
			}
			if (v == _at) {
				return Act::kNothing;
			}
			_steps.push_back({ _at, v, {} });
			if (v >= kActs) {
				_at = 0;  // it acted: the row goes back to rest
				return Act::kClear;
			}
			_at = v;
			return Act::kNothing;
		}

		void Cleared(Values a_values)
		{
			if (!_steps.empty()) {
				_steps.back().cleared = std::move(a_values);
			}
		}

		const Values& Taken() const { return _taken; }

		// What the row shows.
		float At() const { return static_cast<float>(_at); }

		void Forget()
		{
			_steps.clear();
			_taken = {};
			_at = 0;
		}

	private:
		static constexpr int kActs = static_cast<int>(kResetAt);

		struct Step
		{
			int    before;
			int    after;
			Values cleared;
		};

		std::vector<Step> _steps;
		Values            _taken{};
		int               _at = 0;
	};
}
