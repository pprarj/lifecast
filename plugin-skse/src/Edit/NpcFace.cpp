// NpcFace.cpp
// Lifecast

#include "Edit/NpcFace.h"
#include "Edit/NpcBody.h"
#include "Edit/NpcHead.h"
#include "Edit/NpcKeep.h"

#include "Edit/NpcSave.h"

#include "Core/SkeeLink.h"

#include <fstream>
#include <set>

namespace Lifecast::Edit::NpcFace
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using HeadPart = RE::BGSHeadPart;
		using HeadPartType = RE::BGSHeadPart::HeadPartType;
		using Morphs = RE::BGSHeadPart::MorphIndices;
		namespace Keep = NpcKeep;

		// A rebuilt head is read once two reads this far apart are equal, and
		// not before kSettleMin; kSettleMax gives up on it.
		constexpr auto kSettleMin = std::chrono::milliseconds(30);
		constexpr auto kSettleGap = std::chrono::milliseconds(15);
		constexpr auto kSettleMax = std::chrono::milliseconds(2000);

		constexpr const char* kNoShape = "This face's shape can't be changed: its morphs are missing.";

		// A part swapped in takes the shape move of the part it replaced only if
		// each of its vertices is this close to one of the old part's.
		constexpr float kCarryReach = 2.0f;

		// ---- what is kept ----------------------------------------------------------

		struct KeptPiece
		{
			std::string               name;
			HeadPart*                 part{ nullptr };
			std::uint32_t             vertices{ 0 };
			std::vector<Keep::Vec3>   wanted;   // the finished shape, in the rebuilt piece's space
			std::vector<Keep::Offset> offsets;  // what the sculpt adds
			std::vector<Keep::Vec3>   rebuilt;  // the shape the rebuild gave it, before the sculpt
			std::string               why;      // why the shape is left as rebuilt
			bool                      added{ false };  // swapped in by an edit: no finished piece of its own
		};

		struct Record
		{
			NpcSnapshot            package;  // the base before the first edit
			Keep::Head             live;     // the finished head
			std::vector<KeptPiece> pieces;
			RE::BGSTextureSet*     skin{ nullptr };    // the finished face's textures, when the base does not give them
			int                    hairRgb{ -1 };      // the finished head's hair tint, when the base does not give it
			bool                   measured{ false };  // the comparison was made, or cannot be
			bool                   sculpted{ false };  // a sculpt was sent to RaceMenu
			bool                   finished{ false };
			bool                   shapeMoves{ true };
			// E31: a preset was loaded: its shape stands in for the sculpt of the
			// pieces, on every rebuild; its body goes with the next one only.
			std::optional<NpcBodyData::Shape> shape;
			std::string                       bodyOnce;
			// E29: what the save keeps (NpcSave).
			RE::FormID                      ref{ 0 };  // the character the preset was loaded on
			std::string                     preset;    // the .jslot text of the last rebuild
			std::vector<NpcSaveData::Paint> paint;     // what each piece was last painted with
		};

		std::unordered_map<const RE::TESNPC*, Record>            g_records;
		std::unordered_map<const RE::TESNPC*, RE::BGSColorForm*> g_hairForms;

		// Head parts changed in memory, with what they had.
		struct PartFix
		{
			std::array<RE::BSFixedString, Morphs::kTotal> tris;
			bool                                          trisChanged{ false };
			RE::BGSTextureSet*                            textures{ nullptr };
			bool                                          texturesChanged{ false };
			std::set<const RE::TESNPC*>                   owners;
		};
		std::map<HeadPart*, PartFix> g_fixes;

		// ---- the rebuild under way ----------------------------------------------------

		enum class Stage
		{
			kNone,
			kMeasuring,  // the head was rebuilt as it was, to be compared with the finished one
			kChecking,   // the head was rebuilt as it should be: read once for the log
		};

		struct Work
		{
			Stage                  stage{ Stage::kNone };
			int                    pass{ 1 };
			RE::ActorHandle        actor;
			RE::TESNPC*            base{ nullptr };
			std::string            why;
			Clock::time_point      loadedAt{};
			Keep::Head             old;   // the head before the load
			Keep::Head             last;  // the last read
			Clock::time_point      lastAt{};
			NpcSnapshot            wanted;  // what the player chose
			NpcSnapshot            placed;  // what the base was given for the measure
			std::vector<HeadPart*> newParts;
		};

		Work g_work;

		RE::TESNPC*   g_openedBase = nullptr;
		// What an earlier session finished, as it was when this one opened.
		std::optional<Record> g_openedRecord;
		Keep::Head    g_openedHead;
		// The swapped pieces the log has named this session: once each.
		std::set<std::pair<RE::FormID, std::string>> g_swappedSaid;
		std::uint32_t g_rebuilds = 0;
		double        g_rebuildMs = 0.0;

		double Ms(Clock::duration a_d) { return std::chrono::duration<double, std::milli>(a_d).count(); }

		Record* Find(const RE::TESNPC* a_base)
		{
			const auto it = g_records.find(a_base);
			return it != g_records.end() ? &it->second : nullptr;
		}

		// ---- head parts --------------------------------------------------------------------

		void AddWithExtras(std::vector<HeadPart*>& a_list, HeadPart* a_part, int a_depth = 0)
		{
			if (!a_part || a_depth > 8 || std::find(a_list.begin(), a_list.end(), a_part) != a_list.end()) {
				return;
			}
			a_list.push_back(a_part);
			for (auto* extra : a_part->extraParts) {
				AddWithExtras(a_list, extra, a_depth + 1);
			}
		}

		RE::BSTArray<HeadPart*>* RaceParts(const RE::TESNPC* a_base)
		{
			auto*      race = a_base ? const_cast<RE::TESNPC*>(a_base)->GetRace() : nullptr;
			const auto sex = a_base && a_base->GetSex() == RE::SEX::kFemale ? RE::SEXES::kFemale : RE::SEXES::kMale;
			auto*      face = race ? race->faceRelatedData[sex] : nullptr;
			return face ? face->headParts : nullptr;
		}

		// Every part a rebuild draws: the base's, the race's for the types the
		// base names none of, and the parts those bring along.
		std::vector<HeadPart*> WornParts(const RE::TESNPC* a_base)
		{
			std::vector<HeadPart*> list;
			const auto             s = NpcSnapshot::Capture(a_base);
			for (auto* p : s.heads) {
				AddWithExtras(list, p);
			}
			if (const auto* race = RaceParts(a_base)) {
				for (auto* p : *race) {
					if (p && !s.Part(p->type.get())) {
						AddWithExtras(list, p);
					}
				}
			}
			return list;
		}

		bool PlayerWears(HeadPart* a_part)
		{
			auto*      player = RE::PlayerCharacter::GetSingleton();
			const auto worn = WornParts(player ? player->GetActorBase() : nullptr);
			return std::find(worn.begin(), worn.end(), a_part) != worn.end();
		}

		HeadPart* PartNamed(const std::vector<HeadPart*>& a_list, const std::string& a_name)
		{
			for (auto* p : a_list) {
				if (p->formEditorID.c_str() && Keep::SameName(p->formEditorID.c_str(), a_name)) {
					return p;
				}
			}
			return nullptr;
		}

		std::string TriOf(const HeadPart* a_part, std::uint32_t a_which)
		{
			const char* path = a_part ? a_part->morphs[a_which].model.c_str() : nullptr;
			return path ? path : "";
		}

		// The path RaceMenu files a part's sculpt under: its character-creation
		// morphs, else its expressions, else its race morphs.
		std::string HostOf(const HeadPart* a_part)
		{
			for (const std::uint32_t which : { Morphs::kChargenMorph, Morphs::kDefaultMorph, Morphs::kRaceMorph }) {
				if (auto path = TriOf(a_part, which); !path.empty()) {
					return path;
				}
			}
			return {};
		}

		// The vertex count of a morph file the game can open, or -1.
		int TriVertices(const std::string& a_path)
		{
			static std::unordered_map<std::string, int> s_known;
			if (a_path.empty()) {
				return -1;
			}
			std::string key = a_path;
			for (auto& c : key) {
				c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			if (!key.starts_with("meshes\\")) {
				key.insert(0, "meshes\\");
			}
			if (const auto it = s_known.find(key); it != s_known.end()) {
				return it->second;
			}
			int                          n = -1;
			RE::BSResourceNiBinaryStream stream(key.c_str());
			std::array<char, 12>         head{};
			if (stream.good() && stream.read(head.data(), static_cast<std::uint32_t>(head.size()))) {
				n = static_cast<int>(Keep::TriVertices(head));
				n = n > 0 ? n : -1;
			}
			s_known.emplace(key, n);
			return n;
		}

		PartFix& FixOf(HeadPart* a_part, const RE::TESNPC* a_owner)
		{
			auto [it, added] = g_fixes.try_emplace(a_part);
			if (added) {
				for (std::uint32_t i = 0; i < Morphs::kTotal; ++i) {
					it->second.tris[i] = a_part->morphs[i].model;
				}
				it->second.textures = a_part->textureSet;
			}
			it->second.owners.insert(a_owner);
			return it->second;
		}

		// Parts whose morph files another part can be lent: the race's own of
		// that type first, then those that use a file of the same name.
		std::vector<HeadPart*> Donors(const RE::TESNPC* a_base, HeadPart* a_part)
		{
			std::vector<HeadPart*> list;
			const auto             add = [&](HeadPart* a_p) {
				if (a_p && a_p != a_part && a_p->type.get() == a_part->type.get() && !g_fixes.contains(a_p) &&
					std::find(list.begin(), list.end(), a_p) == list.end()) {
					list.push_back(a_p);
				}
			};
			if (const auto* race = RaceParts(a_base)) {
				for (auto* p : *race) {
					add(p);
				}
			}
			const std::string stem = Keep::StemOf(HostOf(a_part));
			auto*             data = RE::TESDataHandler::GetSingleton();
			if (data && !stem.empty()) {
				for (auto* p : data->GetFormArray<HeadPart>()) {
					if (p && Keep::StemOf(HostOf(p)) == stem) {
						add(p);
					}
				}
			}
			return list;
		}

		// A morph file the part names and nobody ships, or none at all: the
		// game's own takes its place, in memory, when it was made for the same
		// number of vertices.
		bool LendMorphs(const RE::TESNPC* a_base, HeadPart* a_part, std::uint32_t a_vertices)
		{
			std::array<bool, Morphs::kTotal> need{};
			bool                             any = false;
			for (std::uint32_t i = 0; i < Morphs::kTotal; ++i) {
				need[i] = TriVertices(TriOf(a_part, i)) < 0;
				any = any || need[i];
			}
			if (!any) {
				return false;
			}
			for (auto* donor : Donors(a_base, a_part)) {
				if (TriVertices(TriOf(donor, Morphs::kChargenMorph)) != static_cast<int>(a_vertices)) {
					continue;
				}
				bool changed = false;
				for (std::uint32_t i = 0; i < Morphs::kTotal; ++i) {
					const std::string path = TriOf(donor, i);
					if (!need[i] || TriVertices(path) != static_cast<int>(a_vertices)) {
						continue;
					}
					auto& fix = FixOf(a_part, a_base);
					spdlog::info("[npc] keep: part {:08X} '{}' morph file {} '{}' is missing - '{}' ({} vertices) takes its place, in memory",
						a_part->GetFormID(), a_part->formEditorID.c_str(), i, TriOf(a_part, i), path, a_vertices);
					a_part->morphs[i].model = path.c_str();
					fix.trisChanged = true;
					changed = true;
				}
				if (changed) {
					return true;
				}
			}
			spdlog::info("[npc] keep: part {:08X} '{}' ({} vertices) has missing morph files, and no part of the game has ones that fit",
				a_part->GetFormID(), a_part->formEditorID.c_str(), a_vertices);
			return false;
		}

		void UndoFixes(const RE::TESNPC* a_owner)
		{
			for (auto it = g_fixes.begin(); it != g_fixes.end();) {
				auto* part = it->first;
				auto& fix = it->second;
				if (fix.owners.erase(a_owner) == 0 || !fix.owners.empty()) {
					++it;
					continue;
				}
				if (fix.trisChanged) {
					for (std::uint32_t i = 0; i < Morphs::kTotal; ++i) {
						part->morphs[i].model = fix.tris[i];
					}
				}
				if (fix.texturesChanged) {
					part->textureSet = fix.textures;
				}
				spdlog::info("[npc] keep: part {:08X} '{}' has its own files again", part->GetFormID(), part->formEditorID.c_str());
				it = g_fixes.erase(it);
			}
		}

		// ---- textures ------------------------------------------------------------------------

		// A texture set of these textures. It has no plugin and is never saved.
		RE::BGSTextureSet* MakeSet(const Keep::Piece& a_from, const RE::BGSTextureSet* a_like, bool a_face)
		{
			using Flag = RE::BGSTextureSet::Flag;
			auto* set = RE::IFormFactory::Create<RE::BGSTextureSet>();
			if (!set) {
				spdlog::warn("[npc] keep: no texture set could be made - the textures stay as rebuilt");
				return nullptr;
			}
			for (std::size_t i = 0; i < Keep::kSlots; ++i) {
				// Records name a texture from the textures folder on.
				const auto path = i == Keep::kTintSlot ? std::string() : Keep::PlainPath(a_from.textures[i]);
				set->textures[i].textureName = path.c_str();
			}
			if (a_like) {
				set->flags = a_like->flags;
			} else if (a_face) {
				set->flags.set(Flag::kFacegenTextures, Flag::kHasModelSpaceNormalMap);
			}
			return set;
		}

		std::string Slots(const Keep::Piece& a_from, const Keep::Piece& a_to)
		{
			std::string out;
			for (const auto i : Keep::TexturesThatDiffer(a_from, a_to)) {
				out += std::format("{}[{}] '{}' -> '{}'", out.empty() ? "" : ", ", i, a_from.textures[i], a_to.textures[i]);
			}
			return out;
		}

		bool TexturesKnown(const Keep::Piece* a_a, const Keep::Piece* a_b) { return a_a && a_b && a_a->hasTextures && a_b->hasTextures; }

		// ---- the preset route --------------------------------------------------------------------

		// The tint RaceMenu gives a mapped head: the NPC's own, and not the empty
		// RaceMenu default.
		std::string TintOf(const RE::TESNPC* a_npc)
		{
			auto* file = a_npc ? a_npc->GetFile(0) : nullptr;
			if (!file) {
				return {};
			}
			const std::uint32_t id = a_npc->GetFormID();
			const std::uint32_t local = (id >> 24) == 0xFE ? (id & 0xFFF) : (id & 0xFFFFFF);
			return std::format("Textures\\Actors\\Character\\FaceGenData\\FaceTint\\{}\\{:08X}.dds", file->GetFilename(), local);
		}

		void CleanMorphs(RE::TESNPC* a_base)
		{
			if (!a_base->faceData) {
				return;
			}
			std::array<float, Keep::kFaceMorphs> m{};
			for (std::size_t i = 0; i < m.size(); ++i) {
				m[i] = a_base->faceData->morphs[i];
			}
			if (const auto n = Keep::CleanMorphs(m)) {
				for (std::size_t i = 0; i < m.size(); ++i) {
					a_base->faceData->morphs[i] = m[i];
				}
				spdlog::info("[npc] keep: {} invalid face morphs written as 0", n);
			}
		}

		std::vector<Keep::Sculpt> SculptOf(const RE::TESNPC* a_base, const Record& a_rec)
		{
			const auto               worn = WornParts(a_base);
			std::vector<std::string> hosts;
			for (const auto* p : worn) {
				hosts.push_back(HostOf(p));
			}
			std::vector<Keep::Sculpt> list;
			for (const auto& p : a_rec.pieces) {
				if (p.offsets.empty()) {
					continue;
				}
				if (std::find(worn.begin(), worn.end(), p.part) == worn.end()) {
					if (g_swappedSaid.emplace(a_base->GetFormID(), p.name).second) {
						spdlog::info("[npc] keep: '{}' was swapped - its shape difference is not sent (said once a session)", p.name);
					}
					continue;
				}
				std::string host = HostOf(p.part);
				if (!Keep::HostIsFree(hosts, host)) {
					spdlog::info("[npc] keep: '{}' left as rebuilt: its morph file '{}' is shared with another worn part", p.name, host);
					continue;
				}
				list.push_back({ std::move(host), p.vertices, &p.offsets });
			}
			return list;
		}

		// The file RaceMenu wrote, with the sculpt and without the face texture:
		// that one is on the base already, and may have no plugin to name.
		// With a record that took a preset, that preset's shape and, once, its body;
		// with a_custom, RaceMenu's sliders as that text has them.
		bool EditPreset(const std::string& a_file, const std::vector<Keep::Sculpt>& a_sculpt, int a_hairRgb, const Record* a_rec,
			const std::string* a_custom)
		{
			std::string text;
			{
				std::ifstream in(a_file, std::ios::binary);
				text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
			}
			if (text.empty()) {
				return false;
			}
			Keep::DropMember(text, "actor", "headTexture");
			if (a_rec && !a_rec->bodyOnce.empty()) {
				auto body = NpcBodyData::BodyButSkin(text, a_rec->bodyOnce);
				if (body.empty()) {
					return false;
				}
				text = std::move(body);
			}
			if (a_custom && !NpcBodyData::SetCustom(text, *a_custom)) {
				return false;
			}
			if (!(a_rec && a_rec->shape ? NpcBodyData::SetShape(text, *a_rec->shape) : Keep::SetSculpt(text, a_sculpt)) ||
				(a_hairRgb >= 0 && !Keep::SetMember(text, "actor", "hairColor", std::to_string(a_hairRgb)))) {
				return false;
			}
			std::ofstream out(a_file, std::ios::binary | std::ios::trunc);
			out.write(text.data(), static_cast<std::streamsize>(text.size()));
			return out.good();
		}

		void SetDetails(RE::TESNPC* a_base, RE::BGSTextureSet* a_set)
		{
			if (!a_base->headRelatedData) {
				if (!a_set) {
					return;
				}
				a_base->headRelatedData = new RE::TESNPC::HeadRelatedData();
				a_base->headRelatedData->hairColor = nullptr;
			}
			a_base->headRelatedData->faceDetails = a_set;
		}

		// Saves the base, loads it back: RaceMenu maps the base to the preset and
		// rebuilds the head. With a record, what is kept goes along. The load
		// takes the body morphs, node transforms and overrides of the same file
		// too: RaceMenu clears them on every load, and a face-only one would
		// leave the NPC without them.
		bool Load(RE::Actor* a_actor, RE::TESNPC* a_base, Record* a_rec, const char* a_why, const std::string* a_custom = nullptr)
		{
			CleanMorphs(a_base);
			const auto before = NpcSnapshot::Capture(a_base);

			auto*      details = before.faceDetails;
			const bool hasSkin = a_rec && a_rec->skin;
			if (hasSkin && details == a_rec->package.faceDetails) {
				details = a_rec->skin;
			}
			const bool ownSkin = hasSkin && details == a_rec->skin;
			const int  hairRgb = a_rec && before.hairColor == a_rec->package.hairColor ? a_rec->hairRgb : -1;
			const auto sculpt = a_rec && !a_rec->shape ? SculptOf(a_base, *a_rec) : std::vector<Keep::Sculpt>{};

			const std::string name = std::format("LifecastNpc_{:08X}", a_base->GetFormID());
			const std::string save = std::format("Data\\SKSE\\Plugins\\CharGen\\Exported\\{}.jslot", name);
			const std::string load = std::format("SKSE\\Plugins\\CharGen\\Exported\\{}.jslot", name);
			const std::string tint = TintOf(a_base);
			std::error_code   ec;
			std::filesystem::remove(save, ec);

			const auto t0 = Clock::now();
			if (hasSkin && before.faceDetails == a_rec->skin) {
				SetDetails(a_base, a_rec->package.faceDetails);  // the set made here has no plugin for RaceMenu to write
			}
			Core::SkeeLink::SavePreset(a_actor, save.c_str(), nullptr);  // returns false by design; the file says
			SetDetails(a_base, details);
			const bool written = std::filesystem::exists(save, ec);
			const bool edited = written && EditPreset(save, sculpt, hairRgb, a_rec, a_custom);
			const auto t1 = Clock::now();
			const bool loaded = written && Core::SkeeLink::LoadPreset(a_actor, load.c_str(), tint.empty() ? nullptr : tint.c_str());
			const auto t2 = Clock::now();
			if (written && !edited) {
				spdlog::warn("[npc] keep: the preset could not be edited - the head is rebuilt without the kept shape and hair tint");
			}
			if (a_rec && written && loaded) {
				// E29: the save keeps the preset the head was last built from.
				std::ifstream in(save, std::ios::binary);
				a_rec->preset.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
				a_rec->ref = a_actor->GetFormID();
			}
			if (a_rec && edited && loaded && (!sculpt.empty() || a_rec->shape)) {
				a_rec->sculpted = true;
			}
			const bool body = a_rec && !a_rec->bodyOnce.empty();
			if (body && edited && loaded) {
				a_rec->bodyOnce.clear();
			}

			// RaceMenu starts from the race's parts and takes a part only when its
			// race list names the NPC's race. One it left out comes back here.
			const auto             after = NpcSnapshot::Capture(a_base);
			std::vector<HeadPart*> lost;
			for (auto* p : before.heads) {
				if (p && !p->flags.any(HeadPart::Flag::kIsExtraPart) &&
					std::find(after.heads.begin(), after.heads.end(), p) == after.heads.end()) {
					lost.push_back(p);
				}
			}
			if (loaded && !lost.empty()) {
				auto heads = before.heads;
				for (auto* p : after.heads) {
					if (p && !before.Part(p->type.get())) {
						heads.push_back(p);
					}
				}
				SetHeadParts(a_base, heads);
				a_actor->DoReset3D(true);
				for (const auto* p : lost) {
					spdlog::info("[npc] keep: part {:08X} '{}' was left out of the rebuild by RaceMenu - put back", p->GetFormID(),
						p->formEditorID.c_str());
				}
			}
			if (a_base->headRelatedData && after.hairColor != before.hairColor) {
				a_base->headRelatedData->hairColor = before.hairColor;
				spdlog::info("[npc] keep: the load had changed the hair colour form - put back");
			}

			++g_rebuilds;
			g_rebuildMs += Ms(t2 - t0);
			spdlog::info("[npc] rebuild #{} ({}): base {:08X} save {:.2f} ms (file {}) load {:.2f} ms (returned {}) total {:.2f} ms tint '{}' - "
						 "sculpt {}, face textures {}, hair tint {}{}",
				g_rebuilds, a_why, a_base->GetFormID(), Ms(t1 - t0), !written ? "MISSING" : edited ? "written" : "NOT edited", Ms(t2 - t1),
				loaded, Ms(t2 - t0), tint,
				a_rec && a_rec->shape ? std::string("of the preset loaded") : std::format("for {} pieces", sculpt.size()), ownSkin ? "of the finished head" : "the base's",
				hairRgb >= 0 ? std::format("of the finished head ({:06X})", hairRgb) : std::string("the base's"),
				body ? ", with the preset's body" : "");
			return loaded;
		}

		void Wait(Stage a_stage, RE::Actor* a_actor, RE::TESNPC* a_base, Keep::Head a_old)
		{
			g_work.stage = a_stage;
			g_work.actor = a_actor->GetHandle();
			g_work.base = a_base;
			g_work.loadedAt = Clock::now();
			g_work.old = std::move(a_old);
			g_work.last.clear();
			g_work.lastAt = {};
		}

		// ---- the first edit ------------------------------------------------------------------------

		// What the player changed while the head was being compared goes to what
		// the base will be given back.
		void TakeNewEdits(const RE::TESNPC* a_base)
		{
			const auto now = NpcSnapshot::Capture(a_base);
			auto&      was = g_work.placed;
			auto&      to = g_work.wanted;
			for (std::size_t i = 0; i < now.morphs.size(); ++i) {
				if (now.morphs[i] != was.morphs[i]) {
					to.morphs[i] = now.morphs[i];
				}
			}
			for (std::size_t i = 0; i < now.parts.size(); ++i) {
				if (now.parts[i] != was.parts[i]) {
					to.parts[i] = now.parts[i];
				}
			}
			for (auto* p : now.heads) {
				if (p && std::find(was.heads.begin(), was.heads.end(), p) == was.heads.end() &&
					!p->flags.any(HeadPart::Flag::kIsExtraPart)) {
					g_work.newParts.push_back(p);
				}
			}
			if (now.weight != was.weight) {
				to.weight = now.weight;
			}
			if (now.hairColor != was.hairColor) {
				to.hairColor = now.hairColor;
			}
			if (now.faceDetails != was.faceDetails) {
				to.faceDetails = now.faceDetails;
			}
			was = now;
		}

		// The player's choices on the base, after the comparison or in its place.
		void GiveWanted(RE::TESNPC* a_base)
		{
			TakeNewEdits(a_base);
			g_work.wanted.PutBack(a_base);
			for (auto* p : g_work.newParts) {
				a_base->ChangeHeadPart(p);
			}
			g_work.newParts.clear();
		}

		// The comparison cannot go on: the choices go to the base, and the next
		// edit starts it again.
		void Abandon(const char* a_why)
		{
			if (g_work.stage == Stage::kMeasuring && g_work.base) {
				spdlog::warn("[npc] keep: the comparison stopped - {}", a_why);
				GiveWanted(g_work.base);
			}
			g_work = {};
		}

		// The base as it was before the first edit, rebuilt: the head the
		// finished one is compared with.
		void StartMeasure(RE::Actor* a_actor, RE::TESNPC* a_base, const Record& a_rec, int a_pass)
		{
			a_rec.package.PutBack(a_base);
			auto old = NpcHead::Read(a_actor);
			Load(a_actor, a_base, nullptr, a_pass == 1 ? "as it was, to compare" : "as it was, with the lent morph files");
			g_work.placed = NpcSnapshot::Capture(a_base);
			g_work.pass = a_pass;
			Wait(Stage::kMeasuring, a_actor, a_base, std::move(old));
		}

		// Compares, piece by piece. Returns whether a part was lent morph files,
		// and so has to be rebuilt and compared again.
		bool Compare(RE::TESNPC* a_base, Record& a_rec, const Keep::Head& a_rebuilt)
		{
			const auto worn = WornParts(a_base);
			bool       lent = false;
			a_rec.pieces.clear();
			a_rec.shapeMoves = true;
			for (const auto& live : a_rec.live) {
				KeptPiece k;
				k.name = live.name;
				k.part = PartNamed(worn, live.name);
				k.vertices = live.vertices;
				const auto* now = Keep::Find(a_rebuilt, live.name);
				const bool  face = k.part && k.part->type.get() == HeadPartType::kFace;

				k.why = !k.part ? "the base has no part of this name" : Keep::WhyNot(live, now);
				if (now) {
					k.rebuilt = now->shape;
				}
				Keep::Distance before;
				float          spread = 0.0f;
				if (k.why.empty()) {
					k.wanted = Keep::ToSpaceOf(live, *now, spread);
					if (k.wanted.empty()) {
						k.why = "no bone in common";
					} else {
						before = Keep::Compare(k.wanted, now->shape);
						k.offsets = Keep::Offsets(k.wanted, now->shape);
						if (!k.offsets.empty() && HostOf(k.part).empty()) {
							k.why = "the part names no morph file";
							k.offsets.clear();
						}
					}
				}
				const std::string tri = TriOf(k.part, Morphs::kChargenMorph);
				const int         triVertices = TriVertices(tri);
				const bool        chargen = now && triVertices == static_cast<int>(now->vertices);
				if (face) {
					a_rec.shapeMoves = now && now->fod && chargen;
				}
				// The face needs its character-creation morphs for the sliders; any
				// other piece needs its files only when the rebuild gave it no FOD.
				if (g_work.pass == 1 && k.part && now && ((face && !chargen) || (live.fod && !now->fod))) {
					lent = LendMorphs(a_base, k.part, now->vertices) || lent;
				}
				spdlog::info("[npc] keep rebuilt '{}' (part {:08X} type {}, morph file '{}' {}): vertices {} finished / {} rebuilt, FOD {} / {}, "
							 "difference {}{}, textures {}, {}",
					k.name, k.part ? k.part->GetFormID() : 0u, k.part ? static_cast<int>(k.part->type.underlying()) : -1, tri,
					triVertices < 0 ? std::string("missing") : std::format("{} vertices", triVertices), live.vertices, now ? now->vertices : 0u,
					live.fod ? "yes" : "no", now && now->fod ? "yes" : "no",
					before.ok ? std::format("mean {:.4f} max {:.4f}", before.mean, before.max) : std::string("not measured"),
					spread > 0.05f ? std::format(" (the bones disagree by up to {:.3f})", spread) : std::string(),
					!TexturesKnown(&live, now)                        ? std::string("not compared") :
					Keep::TexturesThatDiffer(live, *now).empty() ? std::string("the same") :
																		"differ: " + Slots(live, *now),
					!k.why.empty() ? "left as rebuilt: " + k.why : std::format("{} vertices to move", k.offsets.size()));
				a_rec.pieces.push_back(std::move(k));
			}
			return lent;
		}

		void KeepTextures(const RE::TESNPC* a_base, Record& a_rec, const Keep::Head& a_rebuilt)
		{
			bool hairRead = false;
			for (const auto& k : a_rec.pieces) {
				const auto* live = Keep::Find(a_rec.live, k.name);
				const auto* now = Keep::Find(a_rebuilt, k.name);
				if (!live || !now || !k.part) {
					continue;
				}
				const auto type = k.part->type.get();
				if (live->hasHairTint && now->hasHairTint && (!hairRead || type == HeadPartType::kHair)) {
					hairRead = true;
					// RaceMenu draws a preset's 0-255 colour as twice its 0-1 value.
					const auto  byte = [](float a_v) { return std::clamp(static_cast<int>(std::lround(a_v * 0.5f * 255.0f)), 0, 255); };
					const auto& a = live->hairTint;
					const auto& b = now->hairTint;
					a_rec.hairRgb = Keep::Length(Keep::Sub(a, b)) > 0.02f ? (byte(a.x) << 16) | (byte(a.y) << 8) | byte(a.z) : -1;
					spdlog::info("[npc] keep: hair tint of '{}' is ({:.3f} {:.3f} {:.3f}) finished, ({:.3f} {:.3f} {:.3f}) rebuilt - {}", k.name,
						a.x, a.y, a.z, b.x, b.y, b.z, a_rec.hairRgb >= 0 ? "kept" : "the same");
				}
				if (!TexturesKnown(live, now) || Keep::TexturesThatDiffer(*live, *now).empty()) {
					continue;
				}
				if (type == HeadPartType::kFace) {
					a_rec.skin = MakeSet(*live, a_rec.package.faceDetails ? a_rec.package.faceDetails : k.part->textureSet, true);
					spdlog::info("[npc] keep: skin - the face '{}' gets the finished head's textures ({})", k.name,
						a_rec.skin ? "set made" : "NO set");
					continue;
				}
				// A part's textures are set on the part, for whoever wears it and is
				// rebuilt: never on one of the player's.
				if (PlayerWears(k.part)) {
					spdlog::info("[npc] keep: '{}' left with the rebuilt textures: the player wears the same part", k.name);
					continue;
				}
				auto& fix = FixOf(k.part, a_base);
				if (fix.texturesChanged) {
					spdlog::info("[npc] keep: '{}' left with the rebuilt textures: the part has another NPC's", k.name);
					continue;
				}
				if (auto* set = MakeSet(*live, k.part->textureSet, false)) {
					k.part->textureSet = set;
					fix.texturesChanged = true;
					spdlog::info("[npc] keep: '{}' gets the finished head's textures, in memory", k.name);
				}
			}
		}

		// The rebuilt head is there to compare. Returns false when it has to be
		// rebuilt once more first.
		bool Measured(RE::Actor* a_actor, RE::TESNPC* a_base, Record& a_rec, const Keep::Head& a_rebuilt)
		{
			TakeNewEdits(a_base);
			a_rec.package.PutBack(a_base);  // an edit made meanwhile is not part of the comparison
			CleanMorphs(a_base);
			g_work.placed = NpcSnapshot::Capture(a_base);
			if (Compare(a_base, a_rec, a_rebuilt)) {
				StartMeasure(a_actor, a_base, a_rec, 2);
				return false;
			}
			KeepTextures(a_base, a_rec, a_rebuilt);
			if (!a_rec.shapeMoves) {
				spdlog::info("[npc] keep: sliders off - the rebuilt face has no FOD, or no morph file for its vertices");
			}
			a_rec.measured = true;

			GiveWanted(a_base);
			Load(a_actor, a_base, &a_rec, g_work.why.c_str());
			Wait(Stage::kChecking, a_actor, a_base, a_rebuilt);
			return true;
		}

		// ---- textures on the rebuilt head ---------------------------------------------------

		// A head rebuilt through a RaceMenu preset is drawn with the textures its
		// meshes name: the face with the race's skin, the parts without their
		// texture sets (measured in the E26 boot). The finished head's textures,
		// and a swapped-in part's own set, go straight onto the rebuilt geometry
		// (D392): on that NPC's head only, never on a record.

		// A path the texture set can keep: the game's string pool holds it.
		const char* Pooled(const std::string& a_path)
		{
			static std::unordered_map<std::string, RE::BSFixedString> s_pool;
			auto it = s_pool.find(a_path);
			if (it == s_pool.end()) {
				it = s_pool.emplace(a_path, RE::BSFixedString(a_path.c_str())).first;
			}
			return it->second.c_str();
		}

		RE::BSGeometry* GeometryOf(RE::Actor* a_actor, const Keep::Piece& a_piece)
		{
			auto*           face = a_actor ? a_actor->GetFaceNodeSkinned() : nullptr;
			RE::BSGeometry* found = nullptr;
			if (face) {
				RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* a_geo) {
					if (reinterpret_cast<std::uintptr_t>(a_geo) == a_piece.geometry) {
						found = a_geo;
						return RE::BSVisit::BSVisitControl::kStop;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			return found;
		}

		// Gives one geometry a material of its own with these textures.
		bool Paint(RE::BSGeometry* a_geo, RE::BSTextureSet* a_set)
		{
			auto* lighting = a_geo ? a_geo->lightingShaderProp_cast() : nullptr;
			auto* material = lighting ? static_cast<RE::BSLightingShaderMaterialBase*>(lighting->GetBaseMaterial()) : nullptr;
			if (!material || !a_set) {
				return false;
			}
			auto* copy = static_cast<RE::BSLightingShaderMaterialBase*>(material->Create());
			if (!copy) {
				return false;
			}
			copy->CopyMembers(material);
			copy->ClearTextures();
			copy->OnLoadTextureSet(0, a_set);
			lighting->SetMaterial(copy, true);
			lighting->SetupGeometry(a_geo);
			lighting->FinishSetupGeometry(a_geo);
			copy->~BSLightingShaderMaterialBase();
			RE::free(copy);
			return true;
		}

		// These paths, with the tint the rebuild gave the piece.
		RE::BSTextureSet* SetOf(const Keep::Piece& a_from, const Keep::Piece& a_now)
		{
			auto* set = RE::BSShaderTextureSet::Create();
			if (!set) {
				return nullptr;
			}
			for (std::size_t i = 0; i < Keep::kSlots; ++i) {
				const auto& path = i == Keep::kTintSlot ? a_now.textures[i] : a_from.textures[i];
				set->SetTexturePath(static_cast<RE::BSTextureSet::Texture>(i), Pooled(path));
			}
			return set;
		}

		// A part's own texture set, as the textures the head reads.
		Keep::Piece OwnTextures(const HeadPart* a_part, const Keep::Piece& a_now)
		{
			Keep::Piece p;
			p.hasTextures = true;
			for (std::size_t i = 0; i < Keep::kSlots; ++i) {
				// A record names a texture from the textures folder on; the head reads it with the folder.
				const char* name = a_part->textureSet->textures[i].textureName.c_str();
				const auto  path = Keep::PlainPath(name ? name : "");
				p.textures[i] = path.empty() ? std::string() : "textures\\" + path;
			}
			p.textures[Keep::kTintSlot] = a_now.textures[Keep::kTintSlot];
			return p;
		}

		// A texture set's paths, as the head reads them.
		std::array<std::string, Keep::kSlots> PathsOf(const RE::BGSTextureSet* a_set)
		{
			std::array<std::string, Keep::kSlots> out;
			if (!a_set) {
				return out;
			}
			for (std::size_t i = 0; i < Keep::kSlots; ++i) {
				const char* name = a_set->textures[i].textureName.c_str();
				const auto  path = Keep::PlainPath(name ? name : "");
				out[i] = path.empty() ? std::string() : "textures\\" + path;
			}
			return out;
		}

		std::string SlotsText(const std::vector<int>& a_slots)
		{
			std::string out;
			for (const int i : a_slots) {
				out += std::format("{}{}", out.empty() ? "" : " ", i);
			}
			return out.empty() ? std::string("none") : out;
		}

		// D403: the complexion chosen changes only what it is (Keep::SlotsOf);
		// the rest of the face keeps the package's skin, so the neck shows no
		// seam. Puts the complexion's own slots into a_want; returns them.
		std::string TakeComplexion(const RE::TESNPC* a_base, Keep::Piece& a_want)
		{
			const auto*              chosen = a_base->headRelatedData ? a_base->headRelatedData->faceDetails : nullptr;
			const RE::BGSTextureSet* raceDefault = nullptr;
			if (const auto* race = a_base->race) {
				const auto sex = a_base->GetSex();
				if (sex == RE::SEXES::kMale || sex == RE::SEXES::kFemale) {
					if (const auto* face = race->faceRelatedData[sex]) {
						raceDefault = face->defaultFaceDetailsTextureSet;
					}
				}
			}
			const auto own = PathsOf(chosen);
			const auto slots = Keep::SlotsOf(own, PathsOf(raceDefault));
			for (const int i : slots.taken) {
				a_want.textures[i] = own[i];
			}
			std::string paths;
			for (const int i : slots.taken) {
				paths += std::format("{}[{}] '{}'", paths.empty() ? "" : ", ", i, own[i]);
			}
			spdlog::info("[npc] keep: complexion {:08X} '{}': takes slots {} ({}); its skin slots {} stay the package's; race default {}",
				chosen ? chosen->GetFormID() : 0u, chosen ? chosen->GetFormEditorID() : "", SlotsText(slots.taken),
				paths.empty() ? std::string("nothing") : paths, SlotsText(slots.refused),
				raceDefault ? std::format("{:08X}", raceDefault->GetFormID()) : std::string("none - every slot it names counts"));
			return SlotsText(slots.taken);
		}

		// The face of the finished head, under whatever name it had.
		const Keep::Piece* LiveFace(const Record& a_rec)
		{
			for (const auto& p : a_rec.pieces) {
				if (!p.added && p.part && p.part->type.get() == HeadPartType::kFace) {
					return Keep::Find(a_rec.live, p.name);
				}
			}
			return nullptr;
		}

		// Paints each rebuilt piece whose textures are not the ones it should
		// show. Returns how many were painted.
		int PaintHead(RE::Actor* a_actor, const RE::TESNPC* a_base, Record& a_rec, const Keep::Head& a_now)
		{
			std::vector<NpcSaveData::Paint> plan;
			const auto* hrd = a_base->headRelatedData;
			const bool  ownSkin = a_rec.skin && hrd && (hrd->faceDetails == a_rec.skin || hrd->faceDetails == a_rec.package.faceDetails);
			const auto  worn = WornParts(a_base);
			int         painted = 0;
			for (const auto& now : a_now) {
				auto* part = PartNamed(worn, now.name);
				if (!part || !now.hasTextures) {
					continue;
				}
				const KeptPiece* k = nullptr;
				for (const auto& p : a_rec.pieces) {
					if (p.part == part && Keep::SameName(p.name, now.name)) {
						k = &p;
					}
				}
				const auto* live = k && !k->added ? Keep::Find(a_rec.live, now.name) : nullptr;
				if (!live && a_rec.shape && part->type.get() == HeadPartType::kFace) {
					live = LiveFace(a_rec);  // D421: a preset's face keeps the skin the neck has
				}
				Keep::Piece want;
				std::string whence;
				if (live && live->hasTextures) {
					want = *live;
					whence = "the finished head's textures";
					if (part->type.get() == HeadPartType::kFace && !ownSkin) {
						whence += " and the complexion's slots " + TakeComplexion(a_base, want);
					}
				} else if (!live && part->textureSet) {
					want = OwnTextures(part, now);
					whence = "its own texture set";
				} else {
					continue;
				}
				// E29: every piece's textures go to the save, painted now or not: a
				// head built again draws its meshes' own.
				NpcSaveData::Paint entry;
				entry.piece = now.name;
				for (std::size_t i = 0; i < Keep::kSlots; ++i) {
					entry.textures[i] = i == Keep::kTintSlot ? std::string() : want.textures[i];
				}
				plan.push_back(std::move(entry));
				const auto differ = Keep::TexturesThatDiffer(want, now);
				if (differ.empty()) {
					continue;
				}
				auto* geo = GeometryOf(a_actor, now);
				auto* set = geo ? SetOf(want, now) : nullptr;
				const bool ok = set && Paint(geo, set);
				spdlog::info("[npc] keep: painted '{}' with {} - {} ({} slots)", now.name, whence, ok ? "done" : "FAILED", differ.size());
				painted += ok ? 1 : 0;
			}
			a_rec.paint = std::move(plan);
			return painted;
		}

		// ---- a part swapped in ---------------------------------------------------------------

		std::string TexturesText(const Keep::Piece& a_p)
		{
			std::string out;
			for (std::size_t i = 0; i < Keep::kSlots; ++i) {
				if (!a_p.textures[i].empty()) {
					out += std::format("{}[{}] '{}'", out.empty() ? "" : ", ", i, a_p.textures[i]);
				}
			}
			return out.empty() ? std::string("none read") : out;
		}

		// Every rebuilt piece the record does not know is logged as the others
		// are, and given the shape move of the part of its type it replaced.
		// Returns whether a shape was carried, and so the head needs one more
		// rebuild to show it.
		bool TakeNewPieces(const RE::TESNPC* a_base, Record& a_rec, const Keep::Head& a_now)
		{
			const auto worn = WornParts(a_base);
			bool       carried = false;
			for (const auto& now : a_now) {
				bool known = false;
				for (const auto& p : a_rec.pieces) {
					known = known || Keep::SameName(p.name, now.name);
				}
				auto* part = PartNamed(worn, now.name);
				if (known || !part) {
					continue;
				}
				const std::string tri = TriOf(part, Morphs::kChargenMorph);
				const int         triVertices = TriVertices(tri);
				spdlog::info("[npc] keep: new piece '{}' (part {:08X} '{}' type {}, mesh '{}', morph file '{}' {}): vertices {}, FOD {}, "
							 "textures {}, own texture set {}",
					now.name, part->GetFormID(), part->formEditorID.c_str(), static_cast<int>(part->type.underlying()), part->GetModel(), tri,
					triVertices < 0 ? std::string("missing") : std::format("{} vertices", triVertices), now.vertices, now.fod ? "yes" : "no",
					TexturesText(now), part->textureSet ? std::format("{:08X}", part->textureSet->GetFormID()) : std::string("none"));

				KeptPiece k;
				k.name = now.name;
				k.part = part;
				k.vertices = now.vertices;
				k.rebuilt = now.shape;
				k.added = true;
				if (part->type.get() == HeadPartType::kFace) {
					a_rec.shapeMoves = now.fod && triVertices == static_cast<int>(now.vertices);
				}
				// The part it replaced: of the same type, no longer worn, moved.
				const KeptPiece* old = nullptr;
				for (const auto& p : a_rec.pieces) {
					if (p.part && p.part->type.get() == part->type.get() && !p.offsets.empty() && !p.rebuilt.empty() &&
						std::find(worn.begin(), worn.end(), p.part) == worn.end() && (!old || (old->added && !p.added))) {
						old = &p;
					}
				}
				float reach = 0.0f;
				if (a_rec.shape) {
					k.why = "the preset brings the shape";
				} else if (!old) {
					k.why = "the part it replaced was not moved";
				} else if (HostOf(part).empty()) {
					k.why = "the part names no morph file";
				} else {
					k.wanted = Keep::CarryOver(old->rebuilt, old->wanted, now.shape, kCarryReach, reach);
					k.offsets = k.wanted.empty() ? std::vector<Keep::Offset>{} : Keep::Offsets(k.wanted, now.shape);
					if (k.wanted.empty()) {
						k.why = std::format("not in the place of '{}' (a vertex {:.2f} away)", old->name, reach);
					}
				}
				if (k.why.empty()) {
					spdlog::info("[npc] keep: '{}' shape carried over from '{}' ({} vertices to move, nearest at most {:.3f} away)", k.name,
						old->name, k.offsets.size(), reach);
					carried = carried || !k.offsets.empty();
				} else {
					spdlog::info("[npc] keep: '{}' left as rebuilt: {}", k.name, k.why);
				}
				a_rec.pieces.push_back(std::move(k));
			}
			return carried;
		}

		// The proof in the log: how far each kept piece is from the finished head.
		void Check(const RE::TESNPC* a_base, const Record& a_rec, const Keep::Head& a_now)
		{
			const auto s = NpcSnapshot::Capture(a_base);
			auto       clean = a_rec.package.morphs;
			Keep::CleanMorphs(clean);
			const bool moved = std::memcmp(s.morphs.data(), clean.data(), sizeof(float) * Keep::kUsedMorphs) != 0 ||
			                   s.parts != a_rec.package.parts;
			const auto worn = WornParts(a_base);
			for (const auto& k : a_rec.pieces) {
				const auto* now = Keep::Find(a_now, k.name);
				const bool  on = k.part && std::find(worn.begin(), worn.end(), k.part) != worn.end();
				if (k.added) {
					if (on && now) {
						const auto d = k.wanted.empty() ? Keep::Distance{} : Keep::Compare(k.wanted, now->shape);
						const auto own = k.part->textureSet ? OwnTextures(k.part, *now) : Keep::Piece{};
						spdlog::info("[npc] keep after '{}' (swapped in): difference {}, textures {}{}", k.name,
							d.ok ? std::format("mean {:.4f} max {:.4f}", d.mean, d.max) : std::string("not measured"),
							!k.part->textureSet                              ? std::string("of its mesh (no texture set)") :
							Keep::TexturesThatDiffer(own, *now).empty() ? std::string("its own") :
																			   "differ: " + Slots(own, *now),
							k.why.empty() ? std::string() : " - left as rebuilt: " + k.why);
					}
					continue;
				}
				const auto* live = Keep::Find(a_rec.live, k.name);
				if (!on || !now || !live) {
					spdlog::info("[npc] keep after '{}': {}", k.name, on ? "NOT in the head" : "swapped or not worn");
					continue;
				}
				const auto d = k.wanted.empty() ? Keep::Distance{} : Keep::Compare(k.wanted, now->shape);
				spdlog::info("[npc] keep after '{}': difference {}{}, textures {}{}", k.name,
					d.ok ? std::format("mean {:.4f} max {:.4f}", d.mean, d.max) : std::string("not measured"),
					!d.ok ? "" : a_rec.shape ? " (the preset's shape)" : moved ? " (the edit moved the shape)" : "",
					!TexturesKnown(live, now)                          ? std::string("not compared") :
					Keep::TexturesThatDiffer(*live, *now).empty() ? std::string("as before") :
																		 "differ: " + Slots(*live, *now),
					k.why.empty() ? std::string() : " - left as rebuilt: " + k.why);
			}
		}
	}

	namespace
	{
		// The base's record, made on its first edit in this run of the game.
		Record& RecordFor(RE::Actor* a_actor, RE::TESNPC* a_base, const NpcSnapshot& a_before)
		{
			if (auto* rec = Find(a_base)) {
				return *rec;
			}
			NpcSave::Touched(a_base, a_before, a_actor->GetFormID());
			auto& rec = g_records[a_base];
			rec.package = a_before;
			rec.live = g_openedBase == a_base && !g_openedHead.empty() ? std::move(g_openedHead) : NpcHead::Read(a_actor);
			g_openedHead.clear();
			return rec;
		}
	}

	void Opened(RE::Actor* a_actor, RE::TESNPC* a_base)
	{
		Abandon("another session opened");
		g_rebuilds = 0;
		g_rebuildMs = 0.0;
		g_openedBase = a_base;
		g_openedHead.clear();
		g_swappedSaid.clear();
		g_openedRecord.reset();
		if (const auto* rec = Find(a_base)) {
			g_openedRecord = *rec;
			spdlog::info("[npc] keep: base {:08X} was edited before - {} pieces kept from then", a_base->GetFormID(), rec->pieces.size());
			return;
		}
		const auto t0 = Clock::now();
		g_openedHead = NpcHead::Read(a_actor);
		std::size_t vertices = 0;
		for (const auto& p : g_openedHead) {
			vertices += p.shape.size();
		}
		spdlog::info("[npc] keep: the finished head of {:08X} read in {:.2f} ms - {} pieces, {} vertices with FOD", a_base->GetFormID(),
			Ms(Clock::now() - t0), g_openedHead.size(), vertices);
	}

	void Rebuild(RE::Actor* a_actor, RE::TESNPC* a_base, const NpcSnapshot& a_before, const char* a_why)
	{
		if (!a_actor || !a_base) {
			spdlog::warn("[npc] rebuild ({}): the NPC is gone", a_why);
			return;
		}
		if (Busy()) {
			TakeNewEdits(a_base);
			spdlog::info("[npc] keep: an edit came during the comparison - it goes with the next rebuild");
			return;
		}
		auto* rec = Find(a_base);
		if (rec && rec->measured) {
			auto old = NpcHead::Read(a_actor);
			Load(a_actor, a_base, rec, a_why);
			Wait(Stage::kChecking, a_actor, a_base, std::move(old));
			return;
		}
		rec = &RecordFor(a_actor, a_base, a_before);
		if (rec->live.empty()) {
			spdlog::warn("[npc] keep: the finished head could not be read - left as rebuilt");
			rec->measured = true;
			Load(a_actor, a_base, rec, a_why);
			return;
		}
		g_work = {};
		g_work.wanted = NpcSnapshot::Capture(a_base);
		g_work.why = a_why;
		StartMeasure(a_actor, a_base, *rec, 1);
	}

	bool Busy()
	{
		return g_work.stage == Stage::kMeasuring;
	}

	bool Tick()
	{
		if (g_work.stage == Stage::kNone) {
			return false;
		}
		const auto now = Clock::now();
		if (now - g_work.loadedAt < kSettleMin || now - g_work.lastAt < kSettleGap) {
			return false;
		}
		auto  actor = g_work.actor.get();
		auto* rec = Find(g_work.base);
		if (!actor || !rec) {
			Abandon("the NPC is gone");
			return true;
		}
		auto       head = NpcHead::Read(actor.get());
		const bool late = now - g_work.loadedAt > kSettleMax;
		const bool ready = !head.empty() && !NpcHead::Same(head, g_work.old) && NpcHead::Same(head, g_work.last);
		if (!ready && !late) {
			g_work.last = std::move(head);
			g_work.lastAt = now;
			return false;
		}
		if (!ready) {
			spdlog::warn("[npc] keep: the rebuilt head did not settle within {} ms ({} pieces, {})", kSettleMax.count(), head.size(),
				NpcHead::Same(head, g_work.old) ? "unchanged" : "changing");
			if (g_work.stage == Stage::kMeasuring) {
				// Nothing to compare with: the edit itself still has to show.
				auto* base = g_work.base;
				const std::string why = g_work.why;
				Abandon("no rebuilt head to compare with");
				Load(actor.get(), base, rec, why.c_str());
				return true;
			}
		}
		spdlog::info("[npc] keep: head read {:.0f} ms after the rebuild", Ms(now - g_work.loadedAt));
		if (g_work.stage == Stage::kMeasuring) {
			return Measured(actor.get(), g_work.base, *rec, head);
		}
		auto* base = g_work.base;
		if (TakeNewPieces(base, *rec, head)) {
			const std::string why = g_work.why.empty() ? std::string("a swapped-in part takes the kept shape") : g_work.why;
			Load(actor.get(), base, rec, "a swapped-in part takes the kept shape");
			Wait(Stage::kChecking, actor.get(), base, std::move(head));
			g_work.why = why;
			return true;
		}
		if (PaintHead(actor.get(), base, *rec, head) > 0) {
			head = NpcHead::Read(actor.get());  // the log reads what was painted
		}
		Check(base, *rec, head);
		g_work = {};
		return true;
	}

	bool Cancel(RE::Actor* a_actor, RE::TESNPC* a_base, const NpcSnapshot& a_before)
	{
		g_work = {};
		if (!a_base) {
			return false;
		}
		if (const auto it = g_hairForms.find(a_base); it != g_hairForms.end() && it->second && it->second == a_before.hairColor) {
			it->second->color = a_before.hairRgb;
		}
		auto* rec = Find(a_base);
		if (!rec) {
			a_before.PutBack(a_base);
			return false;
		}
		if (rec->finished) {
			a_before.PutBack(a_base);
			if (a_actor && g_rebuilds > 0) {
				const bool preset = rec->shape.has_value();
				if (g_openedRecord && g_openedBase == a_base) {
					*rec = *g_openedRecord;
				}
				const auto custom = NpcBody::OpenedCustomMorphs();
				Load(a_actor, a_base, rec, "cancel: the face an earlier session finished", preset && !rec->shape ? &custom : nullptr);
			}
			return false;
		}
		if (a_actor && rec->sculpted) {
			const auto custom = NpcBody::OpenedCustomMorphs();
			Load(a_actor, a_base, nullptr, "cancel: the kept shape taken off", rec->shape ? &custom : nullptr);
		}
		a_before.PutBack(a_base);
		UndoFixes(a_base);
		g_records.erase(a_base);
		return true;
	}

	void Finished(const RE::TESNPC* a_base)
	{
		if (auto* rec = Find(a_base)) {
			rec->finished = true;
		}
	}

	bool ShapeMoves(const RE::TESNPC* a_base, std::string& a_why)
	{
		const auto* rec = Find(a_base);
		if (!rec || rec->shapeMoves) {
			return true;
		}
		a_why = kNoShape;
		return false;
	}

	RE::BGSTextureSet* Complexion(const RE::TESNPC* a_base)
	{
		const auto* hrd = a_base ? a_base->headRelatedData : nullptr;
		auto*       set = hrd ? hrd->faceDetails : nullptr;
		const auto* rec = set ? Find(a_base) : nullptr;
		return rec && set == rec->skin ? rec->package.faceDetails : set;
	}

	RE::BGSColorForm* OwnHairColor(const RE::TESNPC* a_base)
	{
		if (!a_base) {
			return nullptr;
		}
		auto& form = g_hairForms[a_base];
		if (!form) {
			form = RE::IFormFactory::Create<RE::BGSColorForm>();
		}
		return form;
	}

	// ---- the save (E29) -------------------------------------------------------------

	std::vector<RE::TESNPC*> FinishedBases()
	{
		std::vector<RE::TESNPC*> out;
		for (auto& [base, rec] : g_records) {
			if (rec.finished) {
				out.push_back(const_cast<RE::TESNPC*>(base));
			}
		}
		return out;
	}

	bool Persisted(const RE::TESNPC* a_base, NpcSaveData::Npc& a_out)
	{
		const auto* rec = Find(a_base);
		if (!rec || !rec->finished || rec->preset.empty()) {
			return false;
		}
		a_out.ref = rec->ref;
		a_out.preset = rec->preset;
		a_out.paint = rec->paint;
		a_out.lends.clear();
		for (const auto& [part, fix] : g_fixes) {
			if (!fix.trisChanged || !fix.owners.contains(a_base)) {
				continue;
			}
			for (std::uint32_t i = 0; i < Morphs::kTotal; ++i) {
				const char* now = part->morphs[i].model.c_str();
				const char* was = fix.tris[i].c_str();
				if (now && *now && (!was || std::string_view(now) != std::string_view(was))) {
					a_out.lends.push_back({ part->GetFormID(), i, now });
				}
			}
		}
		return true;
	}

	bool Has(const RE::TESNPC* a_base) { return Find(a_base) != nullptr; }

	bool Working(const RE::TESNPC* a_base) { return g_work.stage != Stage::kNone && g_work.base == a_base; }

	void Forget(const RE::TESNPC* a_base)
	{
		if (g_work.base == a_base) {
			g_work = {};
		}
		UndoFixes(a_base);
		g_records.erase(a_base);
	}

	bool LendAgain(const RE::TESNPC* a_owner, RE::BGSHeadPart* a_part, std::uint32_t a_index, const char* a_path)
	{
		if (!a_part || a_index >= Morphs::kTotal || !a_path) {
			return false;
		}
		auto& fix = FixOf(a_part, a_owner);
		a_part->morphs[a_index].model = a_path;
		fix.trisChanged = true;
		return true;
	}

	std::string TintPath(const RE::TESNPC* a_base) { return TintOf(a_base); }

	std::vector<std::pair<std::string, std::string>> PieceHosts(const RE::TESNPC* a_base)
	{
		std::vector<std::pair<std::string, std::string>> out;
		for (const auto* p : WornParts(a_base)) {
			const char* name = p->formEditorID.c_str();
			auto        host = HostOf(p);
			if (name && *name && !host.empty()) {
				out.emplace_back(name, std::move(host));
			}
		}
		return out;
	}

	std::vector<std::string> PieceNames(const std::vector<RE::BGSHeadPart*>& a_parts)
	{
		std::vector<HeadPart*> list;
		for (auto* p : a_parts) {
			AddWithExtras(list, p);
		}
		std::vector<std::string> out;
		for (const auto* p : list) {
			const char* name = p->formEditorID.c_str();
			const char* mesh = p->GetModel();
			if (name && *name && mesh && *mesh) {
				out.emplace_back(name);
			}
		}
		return out;
	}

	bool IsOwnHairColor(const RE::TESNPC* a_base, const RE::BGSColorForm* a_form)
	{
		const auto it = g_hairForms.find(a_base);
		return a_form && it != g_hairForms.end() && it->second == a_form;
	}

	int PaintPlan(RE::Actor* a_actor, const std::vector<NpcSaveData::Paint>& a_plan, const Keep::Head& a_now, int& a_named)
	{
		int painted = 0;
		a_named = 0;
		for (const auto& now : a_now) {
			const auto* entry = NpcSaveData::PaintFor(a_plan, now.name);
			if (!entry || !now.hasTextures) {
				continue;
			}
			++a_named;
			Keep::Piece want = now;
			for (std::size_t i = 0; i < Keep::kSlots; ++i) {
				if (i != Keep::kTintSlot) {
					want.textures[i] = entry->textures[i];
				}
			}
			const auto differ = Keep::TexturesThatDiffer(want, now);
			if (differ.empty()) {
				continue;
			}
			auto*      geo = GeometryOf(a_actor, now);
			auto*      set = geo ? SetOf(want, now) : nullptr;
			const bool ok = set && Paint(geo, set);
			spdlog::info("[npc-save] painted '{}' with the saved textures - {} ({} slots)", now.name, ok ? "done" : "FAILED",
				differ.size());
			painted += ok ? 1 : 0;
		}
		return painted;
	}

	// ---- presets (E31) ----------------------------------------------------------------

	void TakePreset(RE::Actor* a_actor, RE::TESNPC* a_base, const NpcSnapshot& a_before, NpcBodyData::Shape a_shape, std::string a_text,
		const char* a_why)
	{
		if (!a_actor || !a_base || Busy()) {
			return;
		}
		auto& rec = RecordFor(a_actor, a_base, a_before);
		rec.shape = std::move(a_shape);
		rec.bodyOnce = std::move(a_text);
		Rebuild(a_actor, a_base, a_before, a_why);
	}

	bool SavePresetFile(RE::Actor* a_actor, RE::TESNPC* a_base, const std::string& a_file, const std::string& a_mark)
	{
		if (!a_actor || !a_base) {
			return false;
		}
		const auto* rec = Find(a_base);
		const auto  s = NpcSnapshot::Capture(a_base);
		// The finished head's skin was made in memory and has no plugin to name:
		// what the package names takes its place in the file.
		const bool own = rec && rec->skin && s.faceDetails == rec->skin;
		if (own) {
			SetDetails(a_base, rec->package.faceDetails);
		}
		Core::SkeeLink::SavePreset(a_actor, a_file.c_str(), nullptr);  // returns false by design; the file says
		if (own) {
			SetDetails(a_base, rec->skin);
		}
		std::string text;
		{
			std::ifstream in(a_file, std::ios::binary);
			text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		}
		const int hairRgb = rec && s.hairColor == rec->package.hairColor ? rec->hairRgb : -1;
		if (!NpcBodyData::SetRootMember(text, NpcBodyData::kMark, a_mark) ||
			(hairRgb >= 0 && !Keep::SetMember(text, "actor", "hairColor", std::to_string(hairRgb)))) {
			spdlog::warn("[npc-preset] \"{}\" could not be read back ({} bytes)", a_file, text.size());
			return false;
		}
		std::ofstream out(a_file, std::ios::binary | std::ios::trunc);
		out.write(text.data(), static_cast<std::streamsize>(text.size()));
		return out.good();
	}

	std::uint32_t Rebuilds() { return g_rebuilds; }
	double        RebuildMs() { return g_rebuildMs; }
}
