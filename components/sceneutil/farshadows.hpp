#ifndef OPENMW_COMPONENTS_SCENEUTIL_FARSHADOWS_H
#define OPENMW_COMPONENTS_SCENEUTIL_FARSHADOWS_H

#include <array>
#include <cstddef>

#include <osg/Camera>
#include <osg/Group>
#include <osg/Matrixf>
#include <osg/StateSet>
#include <osg/Texture2D>
#include <osg/Vec2f>
#include <osg/ref_ptr>

#include <components/sceneutil/lightmanager.hpp>

namespace Shader
{
    class ShaderManager;
}

namespace SceneUtil
{
    /// @brief The sun's shadows beyond the reach of the ordinary shadow maps: hills, towns and trees far away.
    /// @par Everything is slid along the sun's rays down to sea level, so one flat map of the land holds all shadows:
    /// each spot remembers how high the topmost thing is that blocks the sun there. The map is cut into tiles that
    /// stay where they are in the world. They are redrawn one at a time, so the work is spread over many frames.
    class FarShadows
    {
    public:
        // Keep in sync with lib/light/farshadow.glsl
        static constexpr int sTiles = 4;
        static constexpr int sTileSize = 2048;
        static constexpr float sTileWidth = 16384.f;
        // A strip around each tile, as a part of its width, so that neighbours overlap
        static constexpr float sBorder = 0.04f;
        static constexpr float sTop = 24000.f;
        static constexpr float sBottom = -4000.f;

        FarShadows(osg::Group* rootNode, osg::Group* scene, osg::Camera* mainCamera,
            Shader::ShaderManager& shaderManager, unsigned int castingMask, unsigned int cameraMask);

        void setOutdoors(bool outdoors) { mOutdoors = outdoors; }

        /// Called once per frame. Picks the tile to redraw.
        void update(const Light* sun, size_t frame);

        void setDefaults(osg::StateSet* stateset) const;
        void apply(osg::StateSet* stateset, const osg::Matrixf& viewMatrix) const;

    private:
        struct Tile
        {
            int mX = 0;
            int mY = 0;
            bool mDrawn = false;
            // How far a ray moves sideways for one unit of height, when this tile was drawn
            osg::Vec2f mSlant;
            size_t mFrame = 0;
        };

        void draw(size_t index, int x, int y, const osg::Vec2f& slant, size_t frame);

        osg::ref_ptr<osg::Camera> mMainCamera;
        osg::ref_ptr<osg::Texture2D> mDepthTexture;
        // Taking turns, so that nothing changes that the drawing thread may still be reading
        std::array<osg::ref_ptr<osg::Camera>, 2> mCameras;
        std::array<Tile, sTiles * sTiles> mTiles;
        osg::Vec2f mSlant;
        unsigned int mCameraMask;
        int mTextureUnit;
        float mStrength = 0.f;
        bool mOutdoors = false;
    };
}

#endif
