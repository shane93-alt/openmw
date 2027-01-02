#ifndef OPENMW_COMPONENTS_SCENEUTIL_LAMPSHADOWS_H
#define OPENMW_COMPONENTS_SCENEUTIL_LAMPSHADOWS_H

#include <array>
#include <cstddef>
#include <vector>

#include <osg/Callback>
#include <osg/Camera>
#include <osg/Group>
#include <osg/Matrixf>
#include <osg/StateSet>
#include <osg/Texture2D>
#include <osg/Vec3f>
#include <osg/ref_ptr>

#include <components/sceneutil/lightmanager.hpp>

namespace Shader
{
    class ShaderManager;
}

namespace SceneUtil
{
    /// @brief Shadows cast by lamps, candles and torches.
    /// @par The closest few lamps each own a row of six square tiles (one per cube face) in a shared depth texture.
    /// Lamps that stand still are redrawn in turn, one per frame. Lamps that move are redrawn every frame.
    class LampShadows
    {
    public:
        // Keep in sync with lib/light/lampshadow.glsl
        static constexpr int sMaxLamps = 12;
        static constexpr int sFaces = 6;
        static constexpr int sTileSize = 1024;
        static constexpr int sTileBorder = 8;
        static constexpr float sNear = 16.f;
        // Light sources of this name never cast shadows
        static constexpr const char* sNoShadowName = "WeaponShine";

        LampShadows(osg::Group* rootNode, osg::Group* scene, osg::Camera* mainCamera,
            Shader::ShaderManager& shaderManager, unsigned int castingMask, unsigned int cameraMask, int maxLamps);

        /// Picks the lamps to draw. Called once per frame when all the lights of the frame are known.
        void update(const std::vector<LightManager::LightSourceTransform>& lights, const Light* sun,
            float radiusMultiplier, size_t frame);

        /// Outdoors, lamps cast no shadows in daylight and are redrawn less often at night
        void setOutdoors(bool outdoors) { mOutdoors = outdoors; }

        /// Adds the texture and uniforms used by lib/light/lampshadow.glsl
        void setDefaults(osg::StateSet* stateset) const;

        void apply(osg::StateSet* stateset, const osg::Matrixf& viewMatrix) const;

        /// Draws nothing but depth, with holes where pictures have holes
        static osg::ref_ptr<osg::StateSet> createCastingStateSet(Shader::ShaderManager& shaderManager);

        /// Makes a camera draw the scene without being its parent
        static osg::ref_ptr<osg::Callback> createDrawSceneCallback(osg::Group* scene);

        /// Attach to the object that holds a lamp. A lamp's own casing must not block its light.
        static void excludeFromLampShadows(osg::Node* node);

    private:
        struct Slot
        {
            int mId = -1;
            osg::Vec3f mPosition;
            float mFar = 1.f;
            float mFadeIn = 0.f;
            float mDistanceFade = 0.f;
            bool mDrawn = false;
            std::array<osg::ref_ptr<osg::Camera>, sFaces> mCameras;
        };

        void draw(Slot& slot, const osg::Vec3f& position, float farPlane);

        osg::ref_ptr<osg::Camera> mMainCamera;
        osg::ref_ptr<osg::Texture2D> mDepthTexture;
        std::vector<Slot> mSlots;
        unsigned int mCameraMask;
        int mTextureUnit;
        size_t mNext = 0;
        bool mOutdoors = false;
    };
}

#endif
