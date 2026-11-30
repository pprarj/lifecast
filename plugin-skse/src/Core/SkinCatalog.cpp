// SkinCatalog.cpp
// Lifecast

#include "SkinCatalog.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace Lifecast::Core::SkinCatalog
{
	namespace
	{
		namespace fs = std::filesystem;
		using json = nlohmann::json;

		constexpr auto kFolder = "Data/SKSE/Plugins/Lifecast/skins";

		std::vector<Entry> g_entries;

		struct PartName
		{
			const char*   key;
			std::uint32_t mask;
		};
		constexpr PartName kParts[] = {
			{ "body", 0x4 },
			{ "hands", 0x8 },
			{ "head", 0x1 },
			{ "feet", 0x80 },
		};
		constexpr const char* kTexKeys[] = { "diffuse", "normal", "specular", "subsurface" };

		void Refuse(const std::string& a_file, const std::string& a_id, const char* a_field, const std::string& a_why)
		{
			spdlog::warn("[skins] {}: entry \"{}\" refused - field {}: {}", a_file, a_id, a_field, a_why);
		}

		bool PathOk(const std::string& a_path, std::string& a_why)
		{
			if (a_path.empty()) {
				a_why = "empty path";
				return false;
			}
			if (a_path.size() > 1 && a_path[1] == ':') {
				a_why = "absolute path, it must be relative to Data";
				return false;
			}
			if (a_path.front() == '/' || a_path.front() == '\\') {
				a_why = "starts with a slash, it must be relative to Data";
				return false;
			}
			if (a_path.find("..") != std::string::npos) {
				a_why = "contains \"..\"";
				return false;
			}
			return true;
		}

		bool Exists(const std::string& a_path)
		{
			RE::BSResourceNiBinaryStream stream(a_path.c_str());
			return stream.good();
		}

		// Returns true and fills a_out when the entry is valid.
		bool ParseEntry(const std::string& a_file, const json& a_j, Entry& a_out)
		{
			std::string id = a_j.is_object() && a_j.contains("id") && a_j["id"].is_string() ? a_j["id"].get<std::string>() : "";
			if (!a_j.is_object()) {
				Refuse(a_file, id, "(entry)", "not an object");
				return false;
			}
			if (id.empty()) {
				Refuse(a_file, id, "id", "missing, empty or not text");
				return false;
			}
			a_out.id = id;
			a_out.source = "file";

			if (!a_j.contains("name") || !a_j["name"].is_string() || a_j["name"].get<std::string>().empty()) {
				Refuse(a_file, id, "name", "missing, empty or not text");
				return false;
			}
			a_out.name = a_j["name"].get<std::string>();

			const auto sex = a_j.contains("sex") && a_j["sex"].is_string() ? a_j["sex"].get<std::string>() : "";
			if (sex != "female" && sex != "male") {
				Refuse(a_file, id, "sex", "must be \"female\" or \"male\"");
				return false;
			}
			a_out.female = sex == "female";

			if (a_j.contains("races")) {
				if (!a_j["races"].is_array()) {
					Refuse(a_file, id, "races", "not a list");
					return false;
				}
				for (const auto& r : a_j["races"]) {
					if (!r.is_string() || r.get<std::string>().empty()) {
						Refuse(a_file, id, "races", "an element is not text");
						return false;
					}
					a_out.races.push_back(r.get<std::string>());
				}
			}

			if (!a_j.contains("parts") || !a_j["parts"].is_object() || a_j["parts"].empty()) {
				Refuse(a_file, id, "parts", "missing, empty or not an object");
				return false;
			}
			for (const auto& [key, val] : a_j["parts"].items()) {
				const PartName* known = nullptr;
				for (const auto& p : kParts) {
					if (key == p.key) {
						known = &p;
					}
				}
				if (!known) {
					Refuse(a_file, id, "parts", "unknown part \"" + key + "\" (body, hands, head, feet)");
					return false;
				}
				if (!val.is_object()) {
					Refuse(a_file, id, key.c_str(), "not an object");
					return false;
				}
				Part part;
				part.slotMask = known->mask;
				bool any = false;
				for (std::size_t i = 0; i < std::size(kTexKeys); ++i) {
					if (!val.contains(kTexKeys[i])) {
						continue;
					}
					if (!val[kTexKeys[i]].is_string()) {
						Refuse(a_file, id, kTexKeys[i], "part " + key + ": not text");
						return false;
					}
					auto        path = val[kTexKeys[i]].get<std::string>();
					std::string why;
					if (!PathOk(path, why)) {
						Refuse(a_file, id, kTexKeys[i], "part " + key + ": " + why);
						return false;
					}
					part.tex[i] = std::move(path);
					any = true;
				}
				if (!any) {
					Refuse(a_file, id, key.c_str(), "no texture (diffuse, normal, specular, subsurface)");
					return false;
				}
				a_out.parts.push_back(std::move(part));
			}

			if (a_j.contains("body")) {
				if (!a_j["body"].is_string()) {
					Refuse(a_file, id, "body", "not text");
					return false;
				}
				a_out.body = a_j["body"].get<std::string>();
			}
			return true;
		}

		bool Taken(const std::string& a_id)
		{
			for (const auto& e : g_entries) {
				if (e.id == a_id) {
					return true;
				}
			}
			return false;
		}

		// Selector of Skins, slots 2-4. The slot 1 skin lives in the actors
		// folder and also swaps a mesh, which a texture override cannot do, so
		// it is left out.
		void AdaptSelector()
		{
			struct Kind
			{
				const char* sex;
				bool        female;
				const char* body;
				const char* hands;
				const char* head;
			};
			const Kind kinds[] = {
				{ "female", true, "femalebody_1", "femalehands_1", "femalehead" },
				{ "male", false, "malebody_1", "malehands_1", "malehead" },
			};
			std::size_t added = 0;
			for (int slot = 2; slot <= 4; ++slot) {
				for (const auto& k : kinds) {
					const auto dir = std::format("textures\\aixbodyselector\\skin{:02d}\\{}\\", slot, k.sex);
					if (!Exists(dir + k.body + ".dds")) {
						continue;
					}
					Entry e;
					e.id = std::format("selector.slot{}.{}", slot, k.sex);
					e.name = std::format("Selector slot {}", slot);
					e.female = k.female;
					e.source = "selector";
					const std::pair<const char*, std::uint32_t> parts[] = { { k.body, 0x4 }, { k.hands, 0x8 }, { k.head, 0x1 } };
					for (const auto& [stem, mask] : parts) {
						Part p;
						p.slotMask = mask;
						const char* suffix[] = { "", "_msn", "_s", "_sk" };  // diffuse normal specular subsurface
						bool        any = false;
						for (std::size_t i = 0; i < 4; ++i) {
							const auto path = dir + stem + suffix[i] + ".dds";
							if (Exists(path)) {
								p.tex[i] = path;
								any = true;
							}
						}
						if (any) {
							e.parts.push_back(std::move(p));
						}
					}
					if (!Taken(e.id)) {
						g_entries.push_back(std::move(e));
						++added;
					}
				}
			}
			if (added == 0) {
				spdlog::info("[skins] Selector of Skins: no textures\\aixbodyselector\\skinNN folder found in the game's files - "
							 "no selector entry");
			} else {
				spdlog::info("[skins] Selector of Skins: {} entries from slots 2-4 (in memory only)", added);
			}
		}
	}

	std::uint8_t SkeeIndex(Tex a_kind)
	{
		switch (a_kind) {
		case Tex::kDiffuse:
			return 0;
		case Tex::kNormal:
			return 1;
		case Tex::kSubsurface:
			return 2;
		case Tex::kSpecular:
			return 7;
		default:
			return 0;
		}
	}

	void AddFromText(const std::string& a_label, const std::string& a_text, std::size_t& a_read, std::size_t& a_refused)
	{
		json doc = json::parse(a_text, nullptr, false);
		if (doc.is_discarded()) {
			// What the parser said and what it was given: the size and the first bytes
			// as hex, so a refusal of a file that looks valid can be told from a read
			// that came back short or wrong (1.7 E9, conserto 3).
			std::string why = "?";
			try {
				(void)json::parse(a_text);
			} catch (const std::exception& e) {
				why = e.what();
			}
			std::string head;
			for (std::size_t i = 0; i < a_text.size() && i < 16; ++i) {
				head += std::format("{:02x} ", static_cast<unsigned>(static_cast<unsigned char>(a_text[i])));
			}
			spdlog::warn("[skins] {}: not valid JSON - the file is refused whole ({}; {} bytes read; first bytes {})",
				a_label, why, a_text.size(), head);
			++a_refused;
			return;
		}
		const json* list = nullptr;
		if (doc.is_array()) {
			list = &doc;
		} else if (doc.is_object() && doc.contains("skins") && doc["skins"].is_array()) {
			list = &doc["skins"];
		} else {
			spdlog::warn("[skins] {}: neither a list nor an object with a \"skins\" list - the file is refused whole", a_label);
			++a_refused;
			return;
		}
		for (const auto& j : *list) {
			Entry e;
			if (!ParseEntry(a_label, j, e)) {
				++a_refused;
				continue;
			}
			if (Taken(e.id)) {
				spdlog::warn("[skins] {}: entry \"{}\" refused - field id: already taken by an earlier entry, the first one stays",
					a_label, e.id);
				++a_refused;
				continue;
			}
			for (const auto& p : e.parts) {
				for (const auto& t : p.tex) {
					if (!t.empty() && !Exists(t)) {
						spdlog::warn("[skins] {}: entry \"{}\": texture {} is not in the game's files (kept; it will show as missing)",
							a_label, e.id, t);
					}
				}
			}
			g_entries.push_back(std::move(e));
			++a_read;
		}
	}

	void Load()
	{
		g_entries.clear();
		std::error_code ec;
		std::size_t     files = 0;
		if (fs::is_directory(kFolder, ec)) {
			std::vector<fs::path> paths;
			for (const auto& it : fs::directory_iterator(kFolder, ec)) {
				if (it.is_regular_file() && it.path().extension() == ".json") {
					paths.push_back(it.path());
				}
			}
			std::sort(paths.begin(), paths.end());
			for (const auto& p : paths) {
				std::ifstream     in(p, std::ios::binary);
				std::stringstream text;
				text << in.rdbuf();
				std::size_t read = 0, refused = 0;
				AddFromText(p.filename().string(), text.str(), read, refused);
				spdlog::info("[skins] {}: {} read, {} refused", p.filename().string(), read, refused);
				++files;
			}
		}
		spdlog::info("[skins] folder {}: {} files", kFolder, files);
		AdaptSelector();
		spdlog::info("[skins] catalog ready: {} entries", g_entries.size());
	}

	const std::vector<Entry>& Entries()
	{
		return g_entries;
	}

	const Entry* Find(std::string_view a_id)
	{
		for (const auto& e : g_entries) {
			if (e.id == a_id) {
				return &e;
			}
		}
		return nullptr;
	}
}
