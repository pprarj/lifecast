// NpcBody.cpp
// Lifecast

#include "Edit/NpcBody.h"
#include "Edit/EditedActor.h"
#include "Edit/NpcBodyData.h"

#include "Core/ObodyLink.h"
#include "Core/SkeeLink.h"
#include "Panel/Stage.h"

#include <fstream>

namespace Lifecast::Edit::NpcBody
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		namespace Data = NpcBodyData;

		// RaceMenu's own key on a node: what a worn item moves (high heels). It
		// is not written to a preset and is not ours to put back.
		constexpr const char* kInternal = "internal";

		struct Moves  // one reading of RaceMenu's node transforms
		{
			struct Pos { std::string node, key; Skee::INiTransformInterface::Position v; };
			struct Rot { std::string node, key; Skee::INiTransformInterface::Rotation v; };
			struct Sca { std::string node, key; float v; };
			struct Mod { std::string node, key; Skee::skee_u32 v; };
			std::vector<Pos> pos;
			std::vector<Rot> rot;
			std::vector<Sca> sca;
			std::vector<Mod> mod;
		};

		struct Kept
		{
			RE::FormID           ref{ 0 };
			Data::Body           body;
			std::string          custom{ "[]" };
			std::array<Moves, 2> moves;  // third person, first person
			bool                 overlays{ false };
			bool                 obody{ false };  // OBody answered
			std::string          obodyPreset;
			float                headWas{ 0.0f };  // the head over the feet when this gesture began; 0 between gestures
		};

		Kept g_kept;

		Skee::TESObjectREFR* SkeeRef(RE::Actor* a_actor)
		{
			// TESObjectREFR is Actor's first base (Core/SkeeLink explains).
			return reinterpret_cast<Skee::TESObjectREFR*>(static_cast<RE::TESObjectREFR*>(a_actor));
		}

		// The head bone over the root of the body, as drawn; 0 without either.
		float HeadOverFeet(RE::Actor* a_actor)
		{
			auto* root = a_actor ? a_actor->Get3D(false) : nullptr;
			auto* head = root ? root->GetObjectByName("NPC Head [Head]") : nullptr;
			return head ? head->world.translate.z - root->world.translate.z : 0.0f;
		}

		bool UpdateSkeleton(RE::Actor* a_actor)
		{
			auto* root = a_actor ? a_actor->Get3D(false) : nullptr;
			if (!root) {
				return false;
			}
			RE::NiUpdateData data{ 0.0f, RE::NiUpdateData::Flag::kDirty };
			root->Update(data);
			return true;
		}

		// One of RaceMenu's interfaces, when it is as new as the header says.
		template <class T>
		T* Ask(const char* a_name)
		{
			auto* map = Core::SkeeLink::GetInterfaceMap();
			auto* raw = map ? map->QueryInterface(a_name) : nullptr;
			if (!raw || raw->GetVersion() < static_cast<std::uint32_t>(T::kCurrentPluginVersion)) {
				spdlog::warn("[npc-body] RaceMenu's {} interface is {} - that part of the body is left alone", a_name,
					raw ? std::format("version {}, too old", raw->GetVersion()) : std::string("missing"));
				return nullptr;
			}
			return static_cast<T*>(raw);
		}

		class Collector : public Skee::INiTransformInterface::NodeVisitor
		{
		public:
			explicit Collector(Moves& a_out) :
				_out(a_out) {}

			bool VisitPosition(const char* a_n, const char* a_k, Skee::INiTransformInterface::Position& a_v) override
			{
				if (Ours(a_n, a_k)) {
					_out.pos.push_back({ a_n, a_k, a_v });
				}
				return false;
			}
			bool VisitRotation(const char* a_n, const char* a_k, Skee::INiTransformInterface::Rotation& a_v) override
			{
				if (Ours(a_n, a_k)) {
					_out.rot.push_back({ a_n, a_k, a_v });
				}
				return false;
			}
			bool VisitScale(const char* a_n, const char* a_k, float a_v) override
			{
				if (Ours(a_n, a_k)) {
					_out.sca.push_back({ a_n, a_k, a_v });
				}
				return false;
			}
			bool VisitScaleMode(const char* a_n, const char* a_k, Skee::skee_u32 a_v) override
			{
				if (Ours(a_n, a_k)) {
					_out.mod.push_back({ a_n, a_k, a_v });
				}
				return false;
			}

		private:
			static bool Ours(const char* a_n, const char* a_k) { return a_n && a_k && std::string_view(a_k) != kInternal; }

			Moves& _out;
		};

		Moves ReadMoves(Skee::INiTransformInterface* a_iface, RE::Actor* a_actor, bool a_firstPerson, bool a_female)
		{
			Moves     out;
			Collector c(out);
			a_iface->VisitNodes(SkeeRef(a_actor), a_firstPerson, a_female, c);
			return out;
		}

		// A value as RaceMenu takes it, from one read of a preset.
		class Variant : public Skee::IOverrideInterface::SetVariant
		{
		public:
			explicit Variant(const Data::Value& a_v) :
				_v(a_v) {}

			Type GetType() override
			{
				switch (_v.type) {
				case 2: return Type::String;
				case 3: return Type::Int;
				case 4: return Type::Float;
				case 5: return Type::Bool;
				default: return Type::None;
				}
			}
			Skee::skee_i32 Int() override { return static_cast<Skee::skee_i32>(static_cast<std::int64_t>(_v.number)); }
			float          Float() override { return static_cast<float>(_v.number); }
			const char*    String() override { return _v.text.c_str(); }
			bool           Bool() override { return _v.number != 0.0; }

		private:
			const Data::Value& _v;
		};

		bool IsFemale(const RE::TESNPC* a_base) { return a_base && a_base->GetSex() == RE::SEX::kFemale; }

		// ---- putting back, section by section ---------------------------------------

		void PutNodes(RE::Actor* a_actor, bool a_female)
		{
			auto* overrides = Ask<Skee::IOverrideInterface>("Override");
			auto* overlays = Ask<Skee::IOverlayInterface>("Overlay");
			if (!overrides) {
				return;
			}
			auto* ref = SkeeRef(a_actor);
			overrides->RemoveAllNodeOverridesByReference(ref);
			if (overlays) {
				overlays->RevertOverlays(ref, true, true);  // the paint on the nodes goes too, not only its record
				overlays->RevertHeadOverlays(ref, true, true);
			}
			for (const auto& o : g_kept.body.nodes) {
				Variant v(o.value);
				overrides->AddNodeOverride(ref, a_female, o.node.c_str(), static_cast<Skee::skee_u16>(o.key),
					static_cast<Skee::skee_u8>(o.index), v);
			}
			// Put on the nodes by name, not with ApplyNodeOverrides, which does not
			// come to an NPC's overlays (Edit/Overlays.cpp, Write). The overlays
			// themselves are built again: taking a record away leaves its colour
			// on the node, and the next paint on that layer would wear it.
			overrides->SetNodeProperties(ref, true);
			if (overlays && g_kept.overlays && overlays->HasOverlays(ref)) {
				overlays->AddOverlays(ref, true);
			}
		}

		void PutSkin(RE::Actor* a_actor, bool a_female)
		{
			auto* overrides = Ask<Skee::IOverrideInterface>("Override");
			if (!overrides) {
				return;
			}
			auto* ref = SkeeRef(a_actor);
			overrides->RemoveAllSkinOverridesByReference(ref);
			for (const auto& o : g_kept.body.skin) {
				Variant v(o.value);
				overrides->AddSkinOverride(ref, a_female, o.firstPerson, o.slotMask, static_cast<Skee::skee_u16>(o.key),
					static_cast<Skee::skee_u8>(o.index), v);
			}
			overrides->SetSkinProperties(ref, true);
		}

		void PutMoves(RE::Actor* a_actor, bool a_female)
		{
			auto* iface = Ask<Skee::INiTransformInterface>("NiTransform");
			if (!iface) {
				return;
			}
			auto* ref = SkeeRef(a_actor);
			for (int i = 0; i < 2; ++i) {
				const bool first = i == 1;
				const auto now = ReadMoves(iface, a_actor, first, a_female);
				const auto drop = [&](const auto& a_list) {
					for (const auto& e : a_list) {
						iface->RemoveNodeTransform(ref, first, a_female, e.node.c_str(), e.key.c_str());
					}
				};
				drop(now.pos);
				drop(now.rot);
				drop(now.sca);
				drop(now.mod);
				auto& was = g_kept.moves[i];
				for (auto& e : was.pos) {
					iface->AddNodeTransformPosition(ref, first, a_female, e.node.c_str(), e.key.c_str(), e.v);
				}
				for (auto& e : was.rot) {
					iface->AddNodeTransformRotation(ref, first, a_female, e.node.c_str(), e.key.c_str(), e.v);
				}
				for (const auto& e : was.sca) {
					iface->AddNodeTransformScale(ref, first, a_female, e.node.c_str(), e.key.c_str(), e.v);
				}
				for (const auto& e : was.mod) {
					iface->AddNodeTransformScaleMode(ref, first, a_female, e.node.c_str(), e.key.c_str(), e.v);
				}
				// A node that only the edit had moved is updated by name: the
				// update of all of them goes over the ones RaceMenu still lists.
				const auto update = [&](const auto& a_list) {
					for (const auto& e : a_list) {
						iface->UpdateNodeTransforms(ref, first, a_female, e.node.c_str());
					}
				};
				update(now.pos);
				update(now.rot);
				update(now.sca);
				update(now.mod);
			}
			iface->UpdateNodeAllTransforms(ref);
		}

		void PutMorphs(RE::Actor* a_actor)
		{
			std::vector<Core::SkeeLink::MorphValue> values;
			for (const auto& m : g_kept.body.morphs) {
				values.push_back({ m.name, m.key, m.value });
			}
			std::size_t written = 0;
			if (!Core::SkeeLink::ClearBodyMorphs(a_actor)) {
				return;
			}
			Core::SkeeLink::WriteBodyMorphs(a_actor, values, written);
			Core::SkeeLink::ApplyBodyMorphs(a_actor);
		}

		void PutObody(RE::Actor* a_actor)
		{
			const auto now = Core::ObodyLink::CurrentOnActor(a_actor);
			if (!g_kept.obody || !now.ready || now.preset == g_kept.obodyPreset) {
				return;
			}
			const auto r = g_kept.obodyPreset.empty() ? Core::ObodyLink::UndoOnActor(a_actor) :
			                                            Core::ObodyLink::AssignToActor(a_actor, g_kept.obodyPreset);
			spdlog::info("[npc-body] OBody on {}: \"{}\" -> \"{}\" ({})", EditedActor::Who(a_actor), now.preset, g_kept.obodyPreset,
				Core::ObodyLink::ToString(r));
		}

		void TakeOverlays(RE::Actor* a_actor, const char* a_when)
		{
			if (auto* overlays = Ask<Skee::IOverlayInterface>("Overlay")) {
				overlays->RemoveOverlays(SkeeRef(a_actor), true);
				spdlog::info("[npc-body] overlay nodes taken off {} again ({})", EditedActor::Who(a_actor), a_when);
			}
		}

		bool HasOverlays(RE::Actor* a_actor)
		{
			auto* overlays = Ask<Skee::IOverlayInterface>("Overlay");
			return overlays && overlays->HasOverlays(SkeeRef(a_actor));
		}
	}

	bool HasNode(RE::Actor* a_actor, const char* a_node)
	{
		auto* root = a_actor ? a_actor->Get3D(false) : nullptr;
		return root && root->GetObjectByName(RE::BSFixedString(a_node)) != nullptr;
	}

	Values Scales(RE::Actor* a_actor, RE::TESNPC* a_base, const char* a_key)
	{
		Values out;
		auto*  iface = a_actor && a_base ? Ask<Skee::INiTransformInterface>("NiTransform") : nullptr;
		if (iface) {
			for (const auto& s : ReadMoves(iface, a_actor, false, IsFemale(a_base)).sca) {
				if (s.key == a_key) {
					out[s.node] = s.v;
				}
			}
		}
		return out;
	}

	bool SetScale(RE::Actor* a_actor, RE::TESNPC* a_base, const char* a_node, const char* a_key, float a_value, bool a_final)
	{
		auto* iface = a_actor && a_base ? Ask<Skee::INiTransformInterface>("NiTransform") : nullptr;
		if (!iface) {
			return false;
		}
		auto*      ref = SkeeRef(a_actor);
		const bool female = IsFemale(a_base);
		for (const bool first : { false, true }) {
			if (a_value == 1.0f) {
				iface->RemoveNodeTransformScale(ref, first, female, a_node, a_key);
			} else {
				iface->AddNodeTransformScale(ref, first, female, a_node, a_key, a_value);
			}
		}
		if (auto* tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask([handle = a_actor->GetHandle(), female, node = std::string(a_node), a_value, a_final]() {
				const auto actor = handle.get();
				auto*      moves = actor ? Ask<Skee::INiTransformInterface>("NiTransform") : nullptr;
				if (!moves) {
					return;
				}
				if (g_kept.headWas <= 0.0f) {
					g_kept.headWas = HeadOverFeet(actor.get());
				}
				moves->UpdateNodeTransforms(SkeeRef(actor.get()), false, female, node.c_str());
				moves->UpdateNodeTransforms(SkeeRef(actor.get()), true, female, node.c_str());
				UpdateSkeleton(actor.get());
				Panel::Stage::FollowNpc();
				if (a_final) {
					const float was = std::exchange(g_kept.headWas, 0.0f);
					const float now = HeadOverFeet(actor.get());
					spdlog::info("[npc-body] scale \"{}\" {:.3f} drawn on {}: head over the feet {:.2f} -> {:.2f} (x {:.3f})", node, a_value,
						EditedActor::Who(actor.get()), was, now, was > 0.0f ? now / was : 0.0f);
				}
			});
		}
		return true;
	}

	void Redraw(RE::Actor* a_actor, const char* a_why)
	{
		const float was = HeadOverFeet(a_actor);
		if (!UpdateSkeleton(a_actor)) {
			return;
		}
		Panel::Stage::FollowNpc();
		spdlog::info("[npc-body] skeleton of {} drawn again ({}): head over the feet {:.2f} -> {:.2f}", EditedActor::Who(a_actor), a_why, was,
			HeadOverFeet(a_actor));
	}

	Values Morphs(RE::Actor* a_actor, const char* a_key, std::size_t* a_others)
	{
		std::vector<Core::SkeeLink::MorphValue> all;
		Values                                  out;
		std::size_t                             others = 0;
		if (a_actor && Core::SkeeLink::ReadBodyMorphs(a_actor, all)) {
			for (auto& m : all) {
				if (m.key == a_key) {
					out[m.name] = m.value;
				} else {
					++others;
				}
			}
		}
		if (a_others) {
			*a_others = others;
		}
		return out;
	}

	std::string PresetText(RE::Actor* a_actor, RE::TESNPC* a_base)
	{
		if (!a_actor || !a_base) {
			return {};
		}
		const std::string file = std::format("Data\\SKSE\\Plugins\\CharGen\\Exported\\LifecastNpcBody_{:08X}.jslot", a_base->GetFormID());
		std::error_code   ec;
		std::filesystem::create_directories(std::filesystem::path(file).parent_path(), ec);
		std::filesystem::remove(file, ec);
		// A face texture set made in memory has no plugin for RaceMenu to write.
		auto*      hrd = a_base->headRelatedData;
		auto*      details = hrd ? hrd->faceDetails : nullptr;
		const bool hide = details && !details->GetFile(0);
		if (hide) {
			hrd->faceDetails = nullptr;
		}
		Core::SkeeLink::SavePreset(a_actor, file.c_str(), nullptr);  // returns false by design; the file says
		if (hide) {
			hrd->faceDetails = details;
		}
		std::string text;
		{
			std::ifstream in(file, std::ios::binary);
			text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		}
		std::filesystem::remove(file, ec);
		return Data::IsObject(text) ? text : std::string();
	}

	void Opened(RE::Actor* a_actor, RE::TESNPC* a_base)
	{
		const auto t0 = Clock::now();
		g_kept = {};
		g_kept.ref = a_actor->GetFormID();
		const auto text = PresetText(a_actor, a_base);
		g_kept.body = Data::BodyOf(text);
		if (auto custom = Data::MemberOf(text, "morphs", "custom"); custom && custom->starts_with('[')) {
			g_kept.custom = std::move(*custom);
		}
		const bool female = IsFemale(a_base);
		if (auto* iface = Ask<Skee::INiTransformInterface>("NiTransform")) {
			for (int i = 0; i < 2; ++i) {
				g_kept.moves[i] = ReadMoves(iface, a_actor, i == 1, female);
			}
		}
		g_kept.overlays = HasOverlays(a_actor);
		const auto obody = Core::ObodyLink::CurrentOnActor(a_actor);
		g_kept.obody = obody.ready;
		g_kept.obodyPreset = obody.preset;
		const auto& f = g_kept.body.flat;
		spdlog::info("[npc-body] the body of {} read in {:.2f} ms: {}overrides {} skin {} transforms {} morphs {}, overlay nodes {}, OBody {}",
			EditedActor::Who(a_actor), std::chrono::duration<double, std::milli>(Clock::now() - t0).count(),
			g_kept.body.read ? "" : "NOT READ - ", f[0].size(), f[1].size(), f[2].size(), f[3].size(), g_kept.overlays ? "yes" : "no",
			obody.ready ? "\"" + obody.preset + "\"" : std::string("not there"));
	}

	void PutBack(RE::Actor* a_actor, RE::TESNPC* a_base)
	{
		if (!a_actor || !a_base || g_kept.ref != a_actor->GetFormID()) {
			spdlog::warn("[npc-body] put back: the character whose body was kept is gone");
			return;
		}
		// OBody first: it writes morphs of its own, and those are put back after.
		PutObody(a_actor);
		const auto diff = Data::Compare(g_kept.body, Data::BodyOf(PresetText(a_actor, a_base)));
		spdlog::info("[npc-body] put back on {}: {}", EditedActor::Who(a_actor), diff.Equal() ? "nothing had changed" : Data::Describe(diff));
		if (!diff.read) {
			return;
		}
		const bool female = IsFemale(a_base);
		if (diff.sections[0].Any()) {
			PutNodes(a_actor, female);
		}
		if (diff.sections[1].Any()) {
			PutSkin(a_actor, female);
		}
		if (diff.sections[2].Any()) {
			PutMoves(a_actor, female);
		}
		if (diff.sections[3].Any()) {
			PutMorphs(a_actor);
		}
	}

	void DropNewOverlays(RE::Actor* a_actor)
	{
		if (!a_actor || g_kept.ref != a_actor->GetFormID() || g_kept.overlays || !HasOverlays(a_actor)) {
			return;
		}
		TakeOverlays(a_actor, "none were there when the editor opened");
		// A load made before this has queued the building of the nodes, and that
		// task does not ask whether they are still wanted.
		SKSE::GetTaskInterface()->AddTask([handle = a_actor->GetHandle()]() {
			const auto held = handle.get();
			if (auto* actor = held.get()) {
				TakeOverlays(actor, "after the preset's own tasks");
			}
		});
	}

	void Closed(RE::Actor* a_actor, RE::TESNPC* a_base, const char* a_state)
	{
		if (!a_actor || !a_base || g_kept.ref != a_actor->GetFormID()) {
			spdlog::info("[npc-body] closed ({}): the character is gone - not compared", a_state);
			g_kept = {};
			return;
		}
		const auto diff = Data::Compare(g_kept.body, Data::BodyOf(PresetText(a_actor, a_base)));
		const auto obody = Core::ObodyLink::CurrentOnActor(a_actor);
		spdlog::info("[npc-body] closed ({}) {}: {}{}", a_state, EditedActor::Who(a_actor), Data::Describe(diff),
			!obody.ready || !g_kept.obody         ? std::string() :
			obody.preset == g_kept.obodyPreset ? std::string(", OBody the same") :
												 std::format(", OBody \"{}\" -> \"{}\"", g_kept.obodyPreset, obody.preset));
		g_kept = {};
	}

	std::string OpenedCustomMorphs() { return g_kept.custom; }
}
