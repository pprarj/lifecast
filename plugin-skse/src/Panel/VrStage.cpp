// VrStage.cpp
// Lifecast - the body turn in Skyrim VR (D385, D386). See VrStage.h.
// Compiled only into the VR DLL (CMakeLists.txt, LIFECAST_VR).

#include "Panel/VrStage.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <Windows.h>

namespace Lifecast::Panel::VrStage
{
	namespace
	{
		// RaceMenu VR 2's own avatar rotation: read only, to see that it stays
		// at 0 (D386: its preview is the turn that came apart, E21).
		constexpr auto kProvider = "RaceMenuVR2";
		constexpr auto kSlider = "avatarYaw";

		constexpr double kRange = 180.0;
		constexpr double kDegrees = 57.29577951308232;
		// A request closer than this to the angle already asked is not a new
		// angle (the Stage's easing ends in steps far below it).
		constexpr double kSameAngle = 0.05;
		// The proof's tolerance between the turn and the next menu update: a
		// part that follows the root moves only by one frame of animation.
		constexpr double kFollowDegrees = 5.0;
		constexpr double kFollowUnits = 2.0;

		constexpr int kRequestsInFull = 12;
		constexpr int kFramesInFull = 3;
		constexpr std::size_t kSkinLines = 16;

		const double kNaN = std::numeric_limits<double>::quiet_NaN();

		// The parts the proof watches. The upper spine is the control: it is
		// carried by the root like the rest of the trunk.
		constexpr std::array<const char*, 9> kParts{ "NPC L Hand [LHnd]", "NPC R Hand [RHnd]", "NPC L Forearm [LLar]",
			"NPC R Forearm [RLar]", "NPC L Foot [Lft ]", "NPC R Foot [Rft ]", "NPC L Calf [LClf]", "NPC R Calf [RClf]",
			"NPC Spine2 [Spn2]" };

		using Process = RE::UI_MESSAGE_RESULTS (*)(RE::RaceSexMenu*, RE::UIMessage&);

		// --- state, all of it on the game's UI message thread except g_want ---

		std::atomic<double> g_want{ 0.0 };
		bool                g_installTried = false;
		Process             g_original = nullptr;
		bool                g_saidFlat = false;
		int                 g_requests = 0;
		double              g_lastAsked = 0.0;

		// The turn as written on the root, and what it replaced.
		bool                          g_owned = false;
		RE::NiPointer<RE::NiAVObject> g_root;
		RE::NiMatrix3                 g_native;
		RE::NiMatrix3                 g_written;
		double                        g_writtenDeg = 0.0;

		// The watched parts of the current root, found once per root.
		RE::NiAVObject*                                  g_partsOf = nullptr;
		std::array<RE::NiPointer<RE::NiAVObject>, 9>     g_part;
		std::array<RE::NiTransform, 9>                   g_afterTurn;
		RE::NiMatrix3                                    g_rootAfterTurn;
		bool                                             g_haveAfterTurn = false;
		bool                                             g_skinChecked = false;

		// Counted since the last arrival (or the opening).
		struct Window
		{
			int    turnedFrames = 0;
			int    comparedFrames = 0;
			int    rootRewritten = 0;
			int    rootLostTurn = 0;
			double worstDeg = 0.0;
			double worstUnits = 0.0;
			int    worstPart = -1;
			double worstAt = 0.0;
			double worstRootDeg = 0.0;
		};
		Window g_window;
		Window g_opening;
		int    g_framesInFull = 0;

		// --- small math ---

		RE::NiMatrix3 Rz(double a_deg)
		{
			const auto    c = static_cast<float>(std::cos(a_deg / kDegrees));
			const auto    s = static_cast<float>(std::sin(a_deg / kDegrees));
			RE::NiMatrix3 m;
			m.entry[0][0] = c;
			m.entry[0][1] = -s;
			m.entry[0][2] = 0.0f;
			m.entry[1][0] = s;
			m.entry[1][1] = c;
			m.entry[1][2] = 0.0f;
			m.entry[2][0] = 0.0f;
			m.entry[2][1] = 0.0f;
			m.entry[2][2] = 1.0f;
			return m;
		}

		// The angle between two rotations, in degrees.
		double AngleBetween(const RE::NiMatrix3& a_a, const RE::NiMatrix3& a_b)
		{
			double trace = 0.0;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					trace += static_cast<double>(a_a.entry[c][r]) * a_b.entry[c][r];
				}
			}
			const double cosine = (trace - 1.0) / 2.0;
			return std::acos(cosine < -1.0 ? -1.0 : (cosine > 1.0 ? 1.0 : cosine)) * kDegrees;
		}

		bool SameRotation(const RE::NiMatrix3& a_a, const RE::NiMatrix3& a_b)
		{
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					if (std::abs(a_a.entry[r][c] - a_b.entry[r][c]) > 0.0001f) {
						return false;
					}
				}
			}
			return true;
		}

		bool Finite(const RE::NiMatrix3& a_m)
		{
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					if (!std::isfinite(a_m.entry[r][c])) {
						return false;
					}
				}
			}
			return true;
		}

		double Yaw(const RE::NiMatrix3& a_m)
		{
			return std::atan2(a_m.entry[1][0], a_m.entry[0][0]) * kDegrees;
		}

		// a_part's world transform in the frame of a_root's world transform.
		RE::NiTransform Relative(const RE::NiAVObject* a_root, const RE::NiAVObject* a_part)
		{
			const auto&     r = a_root->world;
			const auto      back = r.rotate.Transpose();
			RE::NiTransform out;
			out.rotate = back * a_part->world.rotate;
			out.translate = back * (a_part->world.translate - r.translate);
			if (r.scale > 0.0f) {
				out.translate = out.translate * (1.0f / r.scale);
			}
			out.scale = a_part->world.scale;
			return out;
		}

		double Distance(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b)
		{
			const double x = a_a.x - a_b.x;
			const double y = a_a.y - a_b.y;
			const double z = a_a.z - a_b.z;
			return std::sqrt(x * x + y * y + z * z);
		}

		RE::NiAVObject* LiveRoot()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			return player ? player->Get3D(false) : nullptr;
		}

		void FindParts(RE::NiAVObject* a_root)
		{
			if (g_partsOf == a_root) {
				return;
			}
			g_partsOf = a_root;
			g_haveAfterTurn = false;
			int found = 0;
			for (std::size_t i = 0; i < kParts.size(); ++i) {
				g_part[i].reset(a_root->GetObjectByName(RE::BSFixedString(kParts[i])));
				found += g_part[i] ? 1 : 0;
			}
			spdlog::info("[vrturn] the root {} ('{}'): {} of {} watched parts found{}", fmt::ptr(a_root),
				a_root->name.c_str() ? a_root->name.c_str() : "", found, kParts.size(),
				found == static_cast<int>(kParts.size()) ? "" : " - the missing ones are left out of the proof");
		}

		// --- the slider of RaceMenu VR 2, read only ---

		bool ReadSlider(RE::GFxValue& a_cg, double& a_out)
		{
			if (!a_cg.HasMember("GetMenuExtensions")) {
				return false;
			}
			RE::GFxValue list;
			if (!a_cg.Invoke("GetMenuExtensions", &list) || !list.IsArray()) {
				return false;
			}
			for (std::uint32_t i = 0; i < list.GetArraySize(); ++i) {
				RE::GFxValue section;
				RE::GFxValue provider;
				RE::GFxValue controls;
				if (!list.GetElement(i, &section) || !section.GetMember("provider", &provider) || !provider.IsString() ||
					std::strcmp(provider.GetString(), kProvider) != 0 || !section.GetMember("controls", &controls) ||
					!controls.IsArray()) {
					continue;
				}
				for (std::uint32_t j = 0; j < controls.GetArraySize(); ++j) {
					RE::GFxValue control;
					RE::GFxValue id;
					RE::GFxValue value;
					if (controls.GetElement(j, &control) && control.GetMember("id", &id) && id.IsString() &&
						std::strcmp(id.GetString(), kSlider) == 0 && control.GetMember("value", &value) &&
						value.IsNumber()) {
						a_out = value.GetNumber();
						return true;
					}
				}
			}
			return false;
		}

		// --- the skin check, once per opening ---

		bool Under(const RE::NiAVObject* a_object, const RE::NiAVObject* a_root)
		{
			int depth = 0;
			for (auto* p = a_object; p && depth < 128; p = p->parent, ++depth) {
				if (p == a_root) {
					return true;
				}
			}
			return false;
		}

		void CheckSkins(RE::NiAVObject* a_root)
		{
			std::size_t shapes = 0;
			std::size_t lines = 0;
			std::size_t bonesAll = 0;
			std::size_t outsideAll = 0;
			std::size_t foreignAll = 0;
			std::vector<RE::NiAVObject*> stack{ a_root };
			std::size_t                  visited = 0;
			while (!stack.empty() && visited < 4096) {
				auto* object = stack.back();
				stack.pop_back();
				++visited;
				if (auto* node = object->AsNode()) {
					for (auto& child : node->GetChildren()) {
						if (child) {
							stack.push_back(child.get());
						}
					}
					continue;
				}
				auto* shape = object->AsGeometry();
				if (!shape) {
					continue;
				}
				auto* skin = shape->GetGeometryRuntimeData().skinInstance.get();
				if (!skin || !skin->bones) {
					continue;
				}
				++shapes;
				std::size_t count = skin->skinData ? skin->skinData->GetBoneCount() : 0;
				std::size_t outside = 0;
				std::size_t foreign = 0;
				std::string firstOutside;
				for (std::size_t i = 0; i < count; ++i) {
					auto* bone = skin->bones[i];
					if (!bone) {
						continue;
					}
					if (!Under(bone, a_root)) {
						++outside;
						if (firstOutside.empty() && bone->name.c_str()) {
							firstOutside = bone->name.c_str();
						}
					}
					if (skin->boneWorldTransforms && skin->boneWorldTransforms[i] != &bone->world) {
						++foreign;
					}
				}
				bonesAll += count;
				outsideAll += outside;
				foreignAll += foreign;
				if (lines < kSkinLines) {
					++lines;
					spdlog::info("[vrturn] skin of '{}': {} bones, {} not under the root{}, {} read a world transform "
								 "that is not the bone's own; root parent {} the root's subtree",
						shape->name.c_str() ? shape->name.c_str() : "", count, outside,
						firstOutside.empty() ? std::string() : fmt::format(" (first: '{}')", firstOutside), foreign,
						skin->rootParent ? (Under(skin->rootParent, a_root) ? "inside" : "OUTSIDE") : "absent from");
				}
			}
			spdlog::info("[vrturn] skin check: {} skinned shapes, {} bones in all, {} not under the root, {} reading "
						 "another transform ({} objects visited)",
				shapes, bonesAll, outsideAll, foreignAll, visited);
		}

		// --- the per-frame work ---

		void Compare(RE::NiAVObject* a_root, bool a_inFull)
		{
			if (!g_haveAfterTurn) {
				return;
			}
			const double rootDeg = AngleBetween(g_rootAfterTurn, a_root->world.rotate);
			std::string  parts;
			double       worstDeg = 0.0;
			double       worstUnits = 0.0;
			int          worstPart = -1;
			for (std::size_t i = 0; i < kParts.size(); ++i) {
				if (!g_part[i]) {
					continue;
				}
				const auto   now = Relative(a_root, g_part[i].get());
				const double deg = AngleBetween(g_afterTurn[i].rotate, now.rotate);
				const double units = Distance(g_afterTurn[i].translate, now.translate);
				if (deg + units > worstDeg + worstUnits) {
					worstDeg = deg;
					worstUnits = units;
					worstPart = static_cast<int>(i);
				}
				if (a_inFull) {
					parts += fmt::format("{}{} {:.1f} deg {:.1f} u", parts.empty() ? "" : ", ", kParts[i], deg, units);
				}
			}
			for (auto* w : { &g_window, &g_opening }) {
				++w->comparedFrames;
				if (worstDeg + worstUnits > w->worstDeg + w->worstUnits) {
					w->worstDeg = worstDeg;
					w->worstUnits = worstUnits;
					w->worstPart = worstPart;
					w->worstAt = g_writtenDeg;
				}
				if (rootDeg > w->worstRootDeg) {
					w->worstRootDeg = rootDeg;
				}
				if (rootDeg > kFollowDegrees) {
					++w->rootLostTurn;
				}
			}
			if (a_inFull) {
				spdlog::info("[vrturn] frame at {:.1f} deg, the turn against the next menu update: root {:.1f} deg; {}",
					g_writtenDeg, rootDeg, parts);
			}
		}

		// Before the native update: compare, then give the root its own
		// rotation back. On close, also update the subtree so the pose shows.
		void Before(bool a_close)
		{
			auto* root = LiveRoot();
			if (g_owned) {
				if (!root || root != g_root.get()) {
					spdlog::info("[vrturn] the avatar was replaced (or is gone) since the turn - nothing is written "
								 "back to the old one");
				} else {
					const bool inFull = g_framesInFull > 0;
					if (inFull) {
						--g_framesInFull;
					}
					Compare(root, inFull);
					if (SameRotation(root->local.rotate, g_written)) {
						root->local.rotate = g_native;
					} else {
						++g_window.rootRewritten;
						++g_opening.rootRewritten;
						if (g_opening.rootRewritten == 1) {
							spdlog::info("[vrturn] the root's rotation was rewritten by someone else between the turn "
										 "and the next menu update (yaw now {:.1f}, turn written {:.1f}) - left as found",
								Yaw(root->local.rotate), Yaw(g_written));
						}
					}
					if (a_close) {
						RE::NiUpdateData data{ 0.0f, RE::NiUpdateData::Flag::kDirty };
						root->Update(data);
					}
				}
				g_owned = false;
				g_root.reset();
				g_haveAfterTurn = false;
			}
			if (a_close) {
				if (g_opening.turnedFrames > 0) {
					spdlog::info("[vrturn] menu closed: {} frames turned in this opening; worst of the turn against "
								 "the next menu update {:.1f} deg {:.1f} u ({}, at {:.1f} deg); the root lost the turn in "
								 "{} of {} compared frames; the root's rotation rewritten by others {} times",
						g_opening.turnedFrames, g_opening.worstDeg, g_opening.worstUnits,
						g_opening.worstPart >= 0 ? kParts[g_opening.worstPart] : "none", g_opening.worstAt,
						g_opening.rootLostTurn, g_opening.comparedFrames, g_opening.rootRewritten);
				}
				g_want.store(0.0);
				g_lastAsked = 0.0;
				g_window = Window{};
				g_opening = Window{};
				g_partsOf = nullptr;
				for (auto& p : g_part) {
					p.reset();
				}
				g_skinChecked = false;
				g_framesInFull = 0;
			}
		}

		// After the native update: turn the root and update its subtree.
		void After()
		{
			const double want = g_want.load();
			if (std::abs(want) < kSameAngle) {
				return;
			}
			auto* root = LiveRoot();
			if (!root || !root->parent || !Finite(root->local.rotate)) {
				return;
			}
			FindParts(root);
			if (!g_skinChecked) {
				g_skinChecked = true;
				CheckSkins(root);
			}
			const RE::NiMatrix3 native = root->local.rotate;
			// The same turn the flat write makes (Stage.cpp TurnedBy): about the
			// root's parent's vertical axis, on top of the pose the native update
			// wrote this frame.
			const RE::NiMatrix3 written = Rz(want) * native;
			if (!Finite(written)) {
				return;
			}
			root->local.rotate = written;
			RE::NiUpdateData data{ 0.0f, RE::NiUpdateData::Flag::kDirty };
			root->Update(data);

			g_owned = true;
			g_root.reset(root);
			g_native = native;
			g_written = written;
			g_writtenDeg = want;
			for (std::size_t i = 0; i < kParts.size(); ++i) {
				if (g_part[i]) {
					g_afterTurn[i] = Relative(root, g_part[i].get());
				}
			}
			g_rootAfterTurn = root->world.rotate;
			g_haveAfterTurn = true;
			++g_window.turnedFrames;
			++g_opening.turnedFrames;
			if (g_opening.turnedFrames == 1) {
				g_framesInFull = kFramesInFull;
				spdlog::info("[vrturn] first turned frame: {:.1f} deg asked, root yaw {:.1f} -> {:.1f} (local), world "
							 "yaw {:.1f}",
					want, Yaw(native), Yaw(written), Yaw(root->world.rotate));
			}
		}

		RE::UI_MESSAGE_RESULTS Thunk(RE::RaceSexMenu* a_menu, RE::UIMessage& a_message)
		{
			const bool update = a_message.type == RE::UI_MESSAGE_TYPE::kUpdate;
			const bool close =
				a_message.type == RE::UI_MESSAGE_TYPE::kHide || a_message.type == RE::UI_MESSAGE_TYPE::kForceHide;
			auto*      ui = RE::UI::GetSingleton();
			const bool live = ui && ui->GetMenu<RE::RaceSexMenu>().get() == a_menu;
			if (live && (update || close)) {
				try {
					Before(close);
				} catch (...) {
					spdlog::error("[vrturn] the work before the menu update threw - the turn is dropped");
					g_owned = false;
					g_root.reset();
				}
			}
			const auto result = g_original(a_menu, a_message);
			if (live && update && ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME)) {
				try {
					After();
				} catch (...) {
					spdlog::error("[vrturn] the turn after the menu update threw - the turn is dropped");
					g_want.store(0.0);
				}
			}
			return result;
		}

		std::string ModuleOf(std::uintptr_t a_address)
		{
			HMODULE module = nullptr;
			if (!::GetModuleHandleExW(
					GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					reinterpret_cast<LPCWSTR>(a_address), &module)) {
				return "an unknown module";
			}
			char path[MAX_PATH]{};
			::GetModuleFileNameA(module, path, MAX_PATH);
			const char* name = std::strrchr(path, '\\');
			return name ? name + 1 : path;
		}

		bool Install()
		{
			if (g_installTried) {
				return g_original != nullptr;
			}
			g_installTried = true;
			try {
				REL::Relocation<std::uintptr_t> table{ RE::VTABLE_RaceSexMenu[0] };
				const auto before = reinterpret_cast<const std::uintptr_t*>(table.address())[4];
				g_original = reinterpret_cast<Process>(table.write_vfunc(4, &Thunk));
				spdlog::info("[vrturn] the race menu's update is wrapped; the entry wrapped was in {} (RaceMenu VR 2's "
							 "own wrapper stays under it)",
					ModuleOf(before));
			} catch (...) {
				g_original = nullptr;
				spdlog::error("[vrturn] could not wrap the race menu's update");
			}
			return g_original != nullptr;
		}
	}

	bool Turn(RE::GFxValue& a_cg, double a_deg, const std::function<bool()>& a_flat)
	{
		if (!Install()) {
			if (!g_saidFlat) {
				g_saidFlat = true;
				spdlog::warn("[vrturn] no wrapper on the race menu's update - the turn goes by SetPlayerRotation, "
							 "which did not turn the body in VR (E20)");
			}
			return a_flat();
		}
		const double deg = a_deg < -kRange ? -kRange : (a_deg > kRange ? kRange : a_deg);
		if (std::abs(deg - g_lastAsked) < kSameAngle) {
			return true;
		}
		g_lastAsked = deg;
		g_want.store(deg);
		++g_requests;
		if (g_requests <= kRequestsInFull) {
			double slider = kNaN;
			const bool have = ReadSlider(a_cg, slider);
			spdlog::info("[vrturn] turn request #{}: {:.1f} deg (RaceMenu VR 2 {} reads {})", g_requests, deg, kSlider,
				have ? fmt::format("{:.1f}", slider) : std::string("nothing"));
		}
		return true;
	}

	void Arrived(RE::GFxValue& a_cg, double a_deg)
	{
		double     slider = kNaN;
		const bool have = ReadSlider(a_cg, slider);
		auto*      root = LiveRoot();
		const auto& w = g_window;
		const bool follows = w.comparedFrames > 0 && w.worstDeg <= kFollowDegrees && w.worstUnits <= kFollowUnits;
		spdlog::info("[vrturn] turn arrived at {:.1f} deg: root yaw {:.1f} (local), {:.1f} (world); RaceMenu VR 2 {} "
					 "reads {}; since the last arrival {} turned frames, {} compared; worst of the turn against the next "
					 "menu update {:.1f} deg {:.1f} u ({}, at {:.1f} deg); root lost the turn in {} frames (worst {:.1f} "
					 "deg); root rewritten by others {} times -> {}",
			a_deg, root ? Yaw(root->local.rotate) : kNaN, root ? Yaw(root->world.rotate) : kNaN, kSlider,
			have ? fmt::format("{:.1f}", slider) : std::string("nothing"), w.turnedFrames, w.comparedFrames, w.worstDeg,
			w.worstUnits, w.worstPart >= 0 ? kParts[w.worstPart] : "none", w.worstAt, w.rootLostTurn, w.worstRootDeg,
			w.rootRewritten,
			w.comparedFrames == 0 ? "nothing compared (no turned frame yet)" :
			follows               ? "hands and feet FOLLOW the root" :
									"hands or feet do NOT follow the root");
		if (have && std::abs(slider) > kSameAngle) {
			spdlog::warn("[vrturn] RaceMenu VR 2's own {} is at {:.1f}, not 0: its preview turn is on top of this one",
				kSlider, slider);
		}
		g_window = Window{};
		g_framesInFull = (std::max)(g_framesInFull, 1);
	}
}
