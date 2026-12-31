#include "farshadows.hpp"

#include <algorithm>
#include <cmath>

#include <osg/PolygonOffset>
#include <osg/Uniform>

#include <components/sceneutil/lampshadows.hpp>
#include <components/shader/shadermanager.hpp>

namespace SceneUtil
{
    namespace
    {
        // The sun moves so slowly that nothing older than this many frames needs to be hurried
        constexpr size_t sCalmInterval = 4;

        // A tile whose sun differs this much from today's would show its shadows in the wrong place
        constexpr float sLargestTurn = 0.08f;

        size_t wrap(int value)
        {
            return static_cast<size_t>(((value % FarShadows::sTiles) + FarShadows::sTiles) % FarShadows::sTiles);
        }
    }

    FarShadows::FarShadows(osg::Group* rootNode, osg::Group* scene, osg::Camera* mainCamera,
        Shader::ShaderManager& shaderManager, unsigned int castingMask, unsigned int cameraMask)
        : mMainCamera(mainCamera)
        , mCameraMask(cameraMask)
        , mTextureUnit(shaderManager.reserveGlobalTextureUnits(Shader::ShaderManager::Slot::FarShadows))
    {
        mDepthTexture = new osg::Texture2D;
        mDepthTexture->setTextureSize(sTileSize * sTiles, sTileSize * sTiles);
        mDepthTexture->setSourceFormat(GL_DEPTH_COMPONENT);
        mDepthTexture->setInternalFormat(GL_DEPTH_COMPONENT24);
        mDepthTexture->setSourceType(GL_UNSIGNED_INT);
        mDepthTexture->setWrap(osg::Texture::WRAP_S, osg::Texture::CLAMP_TO_EDGE);
        mDepthTexture->setWrap(osg::Texture::WRAP_T, osg::Texture::CLAMP_TO_EDGE);
        mDepthTexture->setFilter(osg::Texture::MIN_FILTER, osg::Texture::LINEAR);
        mDepthTexture->setFilter(osg::Texture::MAG_FILTER, osg::Texture::LINEAR);
        mDepthTexture->setShadowComparison(true);
        mDepthTexture->setShadowCompareFunc(osg::Texture::LEQUAL);
        mDepthTexture->setMaxAnisotropy(1.f);

        const osg::ref_ptr<osg::StateSet> casting = LampShadows::createCastingStateSet(shaderManager);
        casting->setAttributeAndModes(
            new osg::PolygonOffset(1.5f, 4.f), osg::StateAttribute::ON | osg::StateAttribute::OVERRIDE);
        const osg::ref_ptr<osg::Callback> drawScene = LampShadows::createDrawSceneCallback(scene);

        for (osg::ref_ptr<osg::Camera>& camera : mCameras)
        {
            camera = new osg::Camera;
            // Terrain knows by this name that it needs to be drawn only once, without its colours
            camera->setName("ShadowCamera");
            camera->setComputeNearFarMode(osg::CullSettings::DO_NOT_COMPUTE_NEAR_FAR);
            camera->setRenderOrder(osg::Camera::PRE_RENDER, -2);
            camera->setRenderTargetImplementation(osg::Camera::FRAME_BUFFER_OBJECT);
            // Things far away look as simple in the map as they do in the picture
            camera->setReferenceFrame(osg::Camera::ABSOLUTE_RF_INHERIT_VIEWPOINT);
            camera->setNodeMask(0);
            camera->setCullMask(castingMask);
            camera->setCullMaskLeft(castingMask);
            camera->setCullMaskRight(castingMask);
            camera->setCullingActive(false);
            camera->setStateSet(new osg::StateSet(*casting, osg::CopyOp::SHALLOW_COPY));
            camera->setViewport(0, 0, sTileSize, sTileSize);
            camera->setClearMask(GL_DEPTH_BUFFER_BIT);
            camera->setClearDepth(1.0);
            camera->attach(osg::Camera::DEPTH_BUFFER, mDepthTexture);
            camera->setImplicitBufferAttachmentMask(0, 0);
            camera->setCullingMode(osg::CullSettings::VIEW_FRUSTUM_SIDES_CULLING
                | osg::CullSettings::SMALL_FEATURE_CULLING);
            camera->setSmallFeatureCullingPixelSize(5.f);
            camera->setCullCallback(drawScene);
            rootNode->addChild(camera);
        }
    }

    void FarShadows::draw(size_t index, int x, int y, const osg::Vec2f& slant, size_t frame)
    {
        Tile& tile = mTiles[index];
        tile.mX = x;
        tile.mY = y;
        tile.mDrawn = true;
        tile.mSlant = slant;
        tile.mFrame = frame;

        const double half = sTileWidth * (0.5 + sBorder);
        const double depth = sTop - sBottom;

        // Slides every point down along its ray to sea level, then looks at the land from straight above. Higher is
        // nearer to the sun, and so has the smaller depth.
        osg::Matrixd projection;
        projection(0, 0) = 1.0 / half;
        projection(1, 1) = 1.0 / half;
        projection(2, 0) = -slant.x() / half;
        projection(2, 1) = -slant.y() / half;
        projection(2, 2) = -2.0 / depth;
        projection(3, 2) = (sTop + sBottom) / depth;

        osg::Camera* camera = mCameras[frame % mCameras.size()];
        const int column = static_cast<int>(index % sTiles);
        const int row = static_cast<int>(index / sTiles);
        camera->setViewport(new osg::Viewport(static_cast<double>(column) * sTileSize, static_cast<double>(row) * sTileSize, sTileSize, sTileSize));
        camera->setViewMatrix(osg::Matrixd::translate(-(x + 0.5) * sTileWidth, -(y + 0.5) * sTileWidth, 0.0));
        camera->setProjectionMatrix(projection);
        camera->setNodeMask(mCameraMask);
    }

    void FarShadows::update(const Light* sun, size_t frame)
    {
        for (const osg::ref_ptr<osg::Camera>& camera : mCameras)
            camera->setNodeMask(0);

        mStrength = 0.f;
        if (!mOutdoors || sun == nullptr)
            return;

        const osg::Vec4f toSun = sun->getPosition();
        if (toSun.z() <= 0.f)
            return;
        mSlant = osg::Vec2f(toSun.x(), toSun.y()) / toSun.z();
        // Rays that nearly graze the land would throw shadows across half the world
        mStrength = 1.f - std::clamp((mSlant.length() - 5.f) / 2.f, 0.f, 1.f);
        if (mStrength <= 0.f)
            return;

        const osg::Vec3f eye = mMainCamera->getInverseViewMatrix().getTrans();
        const osg::Vec2f centre(
            (eye.x() - mSlant.x() * eye.z()) / sTileWidth, (eye.y() - mSlant.y() * eye.z()) / sTileWidth);
        const int firstX = static_cast<int>(std::round(centre.x())) - sTiles / 2;
        const int firstY = static_cast<int>(std::round(centre.y())) - sTiles / 2;

        // First whatever is missing, closest to the viewer. Then whatever is oldest.
        size_t chosen = mTiles.size();
        int chosenX = 0;
        int chosenY = 0;
        bool chosenMissing = false;
        float chosenScore = 0.f;
        for (int j = 0; j < sTiles; ++j)
        {
            for (int i = 0; i < sTiles; ++i)
            {
                const int x = firstX + i;
                const int y = firstY + j;
                const size_t index = wrap(y) * sTiles + wrap(x);
                Tile& tile = mTiles[index];
                if (tile.mX != x || tile.mY != y || (tile.mSlant - mSlant).length() > sLargestTurn)
                    tile.mDrawn = false;
                const bool missing = !tile.mDrawn;
                const float score = missing
                    ? -(osg::Vec2f(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f) - centre).length2()
                    : static_cast<float>(frame - tile.mFrame);
                if (chosen == mTiles.size() || (missing && !chosenMissing)
                    || (missing == chosenMissing && score > chosenScore))
                {
                    chosen = index;
                    chosenX = x;
                    chosenY = y;
                    chosenMissing = missing;
                    chosenScore = score;
                }
            }
        }

        if (chosenMissing || frame % sCalmInterval == 0)
            draw(chosen, chosenX, chosenY, mSlant, frame);
    }

    void FarShadows::setDefaults(osg::StateSet* stateset) const
    {
        stateset->setTextureAttribute(mTextureUnit, mDepthTexture, osg::StateAttribute::ON);
        stateset->addUniform(new osg::Uniform("farShadowMap", mTextureUnit));
        stateset->addUniform(new osg::Uniform("farShadowInvView", osg::Matrixf()));
        // sideways per unit of height for x and y, strength
        stateset->addUniform(new osg::Uniform("farShadowSun", osg::Vec3f()));
        // the tile's own slant, and which part of the world it shows
        stateset->addUniform(new osg::Uniform(osg::Uniform::FLOAT_VEC4, "farShadowTile", sTiles * sTiles));
    }

    void FarShadows::apply(osg::StateSet* stateset, const osg::Matrixf& viewMatrix) const
    {
        stateset->getUniform("farShadowInvView")->set(osg::Matrixf::inverse(viewMatrix));
        stateset->getUniform("farShadowSun")->set(osg::Vec3f(mSlant, mStrength));
        osg::Uniform* tiles = stateset->getUniform("farShadowTile");
        for (size_t i = 0; i < mTiles.size(); ++i)
        {
            const Tile& tile = mTiles[i];
            // No spot in the world lies in a tile that is a million tiles away
            const osg::Vec2f place
                = tile.mDrawn ? osg::Vec2f(static_cast<float>(tile.mX), static_cast<float>(tile.mY)) : osg::Vec2f(1.0e6f, 1.0e6f);
            tiles->setElement(
                static_cast<unsigned int>(i), osg::Vec4f(tile.mSlant.x(), tile.mSlant.y(), place.x(), place.y()));
        }
    }
}
