#ifndef MWRENDER_TERRAINSTORAGE_H
#define MWRENDER_TERRAINSTORAGE_H

#include <memory>

#include <components/esmterrain/storage.hpp>

#include <components/resource/resourcesystem.hpp>

#include <map>

namespace MWRender
{

    class LandManager;

    /// @brief Connects the ESM Store used in OpenMW with the ESMTerrain storage.
    class TerrainStorage : public ESMTerrain::Storage
    {
    public:
        TerrainStorage(Resource::ResourceSystem* resourceSystem, std::string_view normalMapPattern = {},
            std::string_view normalHeightMapPattern = {}, bool autoUseNormalMaps = false,
            std::string_view specularMapPattern = {}, bool autoUseSpecularMaps = false);
        ~TerrainStorage();

        std::shared_ptr<const ESMTerrain::LandObject> getLand(ESM::ExteriorCellLocation cellLocation) override;
        const VFS::Path::Normalized* getLandTexture(std::uint16_t index, int plugin) override;

        const ESM4::LandTexture* getEsm4LandTexture(ESM::RefId ltexId) const override;
        const ESM4::TextureSet* getEsm4TextureSet(ESM::RefId txstId) const override;

        bool hasData(ESM::ExteriorCellLocation cellLocation) override;

        /// Get bounds of the whole terrain in cell units
        void getBounds(float& minX, float& maxX, float& minY, float& maxY, ESM::RefId worldspace) override;

        LandManager* getLandManager() const;

        /// How deep a foot sinks into the ground here, from 0 for rock to 1 for ash and snow
        float getSoftness(const osg::Vec3f& position, ESM::RefId worldspace);

    private:
        std::unique_ptr<LandManager> mLandManager;
        std::map<const VFS::Path::Normalized*, float> mSoftness;

        Resource::ResourceSystem* mResourceSystem;
    };

}

#endif
