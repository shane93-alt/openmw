#include "terrainstorage.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

#include <components/esm3/loadland.hpp>
#include <components/esm4/loadltex.hpp>
#include <components/esm4/loadtxst.hpp>
#include <components/esm4/loadwrld.hpp>

#include "../mwbase/environment.hpp"
#include "../mwworld/esmstore.hpp"

#include "landmanager.hpp"

namespace MWRender
{

    TerrainStorage::TerrainStorage(Resource::ResourceSystem* resourceSystem, std::string_view normalMapPattern,
        std::string_view normalHeightMapPattern, bool autoUseNormalMaps, std::string_view specularMapPattern,
        bool autoUseSpecularMaps)
        : ESMTerrain::Storage(resourceSystem->getVFS(), normalMapPattern, normalHeightMapPattern, autoUseNormalMaps,
            specularMapPattern, autoUseSpecularMaps)
        , mLandManager(new LandManager(
              ESM::Land::DATA_VCLR | ESM::Land::DATA_VHGT | ESM::Land::DATA_VNML | ESM::Land::DATA_VTEX))
        , mResourceSystem(resourceSystem)
    {
        mResourceSystem->addResourceManager(mLandManager.get());
    }

    TerrainStorage::~TerrainStorage()
    {
        mResourceSystem->removeResourceManager(mLandManager.get());
    }

    bool TerrainStorage::hasData(ESM::ExteriorCellLocation cellLocation)
    {
        const MWWorld::ESMStore& esmStore = *MWBase::Environment::get().getESMStore();

        if (ESM::isEsm4Ext(cellLocation.mWorldspace))
        {
            const ESM4::World* worldspace = esmStore.get<ESM4::World>().find(cellLocation.mWorldspace);
            if (!worldspace->mParent.isZeroOrUnset() && worldspace->mParentUseFlags & ESM4::World::UseFlag_Land)
                cellLocation.mWorldspace = worldspace->mParent;

            return esmStore.get<ESM4::Land>().search(cellLocation) != nullptr;
        }
        else
        {
            return esmStore.get<ESM::Land>().search(cellLocation.mX, cellLocation.mY) != nullptr;
        }
    }

    static void BoundUnion(float& minX, float& maxX, float& minY, float& maxY, float x, float y)
    {
        if (x < minX)
            minX = x;
        if (x > maxX)
            maxX = x;
        if (y < minY)
            minY = y;
        if (y > maxY)
            maxY = y;
    }

    void TerrainStorage::getBounds(float& minX, float& maxX, float& minY, float& maxY, ESM::RefId worldspace)
    {
        minX = 0;
        minY = 0;
        maxX = 0;
        maxY = 0;

        const MWWorld::ESMStore& esmStore = *MWBase::Environment::get().getESMStore();

        if (ESM::isEsm4Ext(worldspace))
        {
            const ESM4::World* worldRec = esmStore.get<ESM4::World>().find(worldspace);
            if (!worldRec->mParent.isZeroOrUnset() && worldRec->mParentUseFlags & ESM4::World::UseFlag_Land)
                worldspace = worldRec->mParent;

            const auto& lands = esmStore.get<ESM4::Land>().getLands();
            for (const auto& [landPos, _] : lands)
            {
                if (landPos.mWorldspace == worldspace)
                {
                    BoundUnion(minX, maxX, minY, maxY, static_cast<float>(landPos.mX), static_cast<float>(landPos.mY));
                }
            }
        }
        else
        {
            MWWorld::Store<ESM::Land>::iterator it = esmStore.get<ESM::Land>().begin();
            for (; it != esmStore.get<ESM::Land>().end(); ++it)
            {
                BoundUnion(minX, maxX, minY, maxY, static_cast<float>(it->mX), static_cast<float>(it->mY));
            }
        }
        // since grid coords are at cell origin, we need to add 1 cell
        maxX += 1;
        maxY += 1;
    }

    LandManager* TerrainStorage::getLandManager() const
    {
        return mLandManager.get();
    }

    std::shared_ptr<const ESMTerrain::LandObject> TerrainStorage::getLand(ESM::ExteriorCellLocation cellLocation)
    {
        return mLandManager->getLand(cellLocation);
    }

    const VFS::Path::Normalized* TerrainStorage::getLandTexture(std::uint16_t index, int plugin)
    {
        const MWWorld::ESMStore& esmStore = *MWBase::Environment::get().getESMStore();
        if (const ESM::Path* const path = esmStore.get<ESM::LandTexture>().search(index, plugin))
            return &path->getNormalized();
        return nullptr;
    }

    float TerrainStorage::getSoftness(const osg::Vec3f& position, ESM::RefId worldspace)
    {
        constexpr float cellSize = 8192.f;
        constexpr int side = ESM::Land::LAND_TEXTURE_SIZE;
        const int cellX = static_cast<int>(std::floor(position.x() / cellSize));
        const int cellY = static_cast<int>(std::floor(position.y() / cellSize));
        const std::shared_ptr<const ESMTerrain::LandObject> land
            = getLand(ESM::ExteriorCellLocation(cellX, cellY, worldspace));
        const ESM::LandData* const data = land == nullptr ? nullptr : land->getData(ESM::Land::DATA_VTEX);
        if (data == nullptr)
            return 0.f;
        const int x = std::clamp(static_cast<int>((position.x() / cellSize - cellX) * side), 0, side - 1);
        const int y = std::clamp(static_cast<int>((position.y() / cellSize - cellY) * side), 0, side - 1);
        const std::uint16_t texture = data->getTextures()[static_cast<std::size_t>(y * side + x)];
        if (texture == 0)
            return 0.8f;
        const VFS::Path::Normalized* const name = getLandTexture(texture - 1, land->getPlugin());
        if (name == nullptr)
            return 0.f;
        const auto known = mSoftness.find(name);
        if (known != mSoftness.end())
            return known->second;

        const std::string_view text = name->value();
        const auto has = [&](std::string_view word) { return text.find(word) != std::string_view::npos; };
        float soft = 0.f;
        if (has("ice") || has("cobble") || has("lavacrust") || has("lava0") || has("lavaflow"))
            soft = 0.f;
        else if (has("snow"))
            soft = has("rock") || has("grass") ? 0.6f : 1.f;
        else if (has("road"))
            soft = 0.45f;
        else if (has("ashland") || has("_ash"))
            soft = 1.f;
        else if (has("sand"))
            soft = 0.9f;
        else if (has("mud") || has("muck"))
            soft = 0.95f;
        else if (has("rock") || has("stone"))
            soft = 0.f;
        else if (has("gravel") || has("crackedearth"))
            soft = 0.35f;
        else if (has("dirt"))
            soft = has("grass") || has("scrub") ? 0.35f : 0.6f;
        else if (has("scrub") || has("undergrowth") || has("moss"))
            soft = 0.25f;
        mSoftness.emplace(name, soft);
        return soft;
    }

    const ESM4::LandTexture* TerrainStorage::getEsm4LandTexture(ESM::RefId ltexId) const
    {
        const MWWorld::ESMStore& esmStore = *MWBase::Environment::get().getESMStore();
        return esmStore.get<ESM4::LandTexture>().search(ltexId);
    }

    const ESM4::TextureSet* TerrainStorage::getEsm4TextureSet(ESM::RefId txstId) const
    {
        const MWWorld::ESMStore& esmStore = *MWBase::Environment::get().getESMStore();
        return esmStore.get<ESM4::TextureSet>().search(txstId);
    }
}
