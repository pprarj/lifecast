// NpcHead.cpp
// Lifecast

#include "Edit/NpcHead.h"

namespace Lifecast::Edit::NpcHead
{
	namespace
	{
		namespace Keep = NpcKeep;

		// BSFaceGenBaseMorphExtraData ("FOD"): the morphed base of a face piece.
		struct FodView : public RE::NiExtraData
		{
			RE::NiPoint3* vertexData;        // 18
			std::uint32_t modelVertexCount;  // 20 - the length of vertexData
			std::uint32_t vertexCount;       // 24
		};

		Keep::Xform ToXform(const RE::NiTransform& a_t)
		{
			Keep::Xform x;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					x.r[r][c] = a_t.rotate.entry[r][c];
				}
			}
			x.t = { a_t.translate.x, a_t.translate.y, a_t.translate.z };
			x.s = a_t.scale;
			return x;
		}

		Keep::Piece ReadPiece(RE::BSGeometry* a_geo)
		{
			Keep::Piece p;
			p.name = a_geo->name.c_str() ? a_geo->name.c_str() : "";
			p.geometry = reinterpret_cast<std::uintptr_t>(a_geo);
			if (auto* extra = a_geo->GetExtraData("FOD")) {
				const auto* rtti = extra->GetRTTI();
				if (rtti && rtti->GetName() && std::strcmp(rtti->GetName(), "BSFaceGenBaseMorphExtraData") == 0) {
					const auto*         fod = static_cast<const FodView*>(extra);
					const std::uint32_t n = fod->modelVertexCount;
					if (fod->vertexData && n > 0 && n < 200000) {
						p.fod = true;
						p.shape.reserve(n);
						for (std::uint32_t i = 0; i < n; ++i) {
							p.shape.push_back({ fod->vertexData[i].x, fod->vertexData[i].y, fod->vertexData[i].z });
						}
					}
				}
			}
			if (auto* skin = a_geo->GetGeometryRuntimeData().skinInstance.get()) {
				if (const auto* part = skin->skinPartition.get()) {
					p.vertices = part->vertexCount;
				}
				if (const auto* data = skin->skinData.get(); data && skin->bones) {
					const std::uint32_t bones = (std::min)(data->GetBoneCount(), 256u);
					for (std::uint32_t i = 0; i < bones; ++i) {
						const auto* bone = skin->bones[i];
						if (bone && bone->name.c_str()) {
							p.bones.push_back({ bone->name.c_str(), ToXform(data->GetBoneDataSkinToBone(i)) });
						}
					}
				}
			}
			if (p.vertices == 0) {
				p.vertices = static_cast<std::uint32_t>(p.shape.size());
			}
			auto* lighting = a_geo->lightingShaderProp_cast();
			auto* material = lighting ? static_cast<RE::BSLightingShaderMaterialBase*>(lighting->GetBaseMaterial()) : nullptr;
			if (material) {
				if (auto* set = material->textureSet.get()) {
					p.hasTextures = true;
					for (std::size_t i = 0; i < Keep::kSlots; ++i) {
						const char* path = set->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(i));
						p.textures[i] = path ? path : "";
					}
				}
				if (material->GetFeature() == RE::BSShaderMaterial::Feature::kHairTint) {
					const auto& tint = static_cast<RE::BSLightingShaderMaterialHairTint*>(material)->tintColor;
					p.hasHairTint = true;
					p.hairTint = { tint.red, tint.green, tint.blue };
				}
			}
			return p;
		}
	}

	NpcKeep::Head Read(RE::Actor* a_actor)
	{
		Keep::Head head;
		auto*      root = a_actor ? a_actor->Get3D(false) : nullptr;
		auto*      face = root ? a_actor->GetFaceNodeSkinned() : nullptr;
		if (!face) {
			return head;
		}
		RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* a_geo) {
			if (a_geo) {
				head.push_back(ReadPiece(a_geo));
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return head;
	}

	bool Same(const NpcKeep::Head& a_a, const NpcKeep::Head& a_b)
	{
		return std::equal(a_a.begin(), a_a.end(), a_b.begin(), a_b.end(), [](const Keep::Piece& a_x, const Keep::Piece& a_y) {
			return a_x.geometry == a_y.geometry && a_x.name == a_y.name && a_x.fod == a_y.fod && a_x.textures == a_y.textures &&
			       a_x.shape.size() == a_y.shape.size() &&
			       (a_x.shape.empty() || std::memcmp(a_x.shape.data(), a_y.shape.data(), a_x.shape.size() * sizeof(Keep::Vec3)) == 0);
		});
	}
}
