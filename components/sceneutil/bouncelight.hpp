#ifndef OPENMW_COMPONENTS_SCENEUTIL_BOUNCELIGHT_H
#define OPENMW_COMPONENTS_SCENEUTIL_BOUNCELIGHT_H

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include <osg/Camera>
#include <osg/Image>
#include <osg/StateSet>
#include <osg/Texture3D>
#include <osg/Vec3f>
#include <osg/Vec4f>
#include <osg/ref_ptr>

#include <components/sceneutil/lightmanager.hpp>

namespace SceneUtil
{
    /// @brief Light that arrives by way of walls, floors and the ground instead of straight from a lamp or the sun.
    /// @par A grid of points around the player each look about themselves with rays, on threads of their own: how much
    /// sky they see, and how brightly the surfaces around them are lit. Surfaces look the result up by position.
    class BounceLight
    {
    public:
        // Keep in sync with lib/light/bounce.glsl
        static constexpr int sSizeX = 40;
        static constexpr int sSizeY = 40;
        static constexpr int sSizeZ = 16;
        static constexpr int sCount = sSizeX * sSizeY * sSizeZ;
        // sky, red, green, blue. Each holds a direction and an average.
        static constexpr int sLayers = 4;

        struct Hit
        {
            osg::Vec3f mPosition;
            // not turned towards the ray: tells the back of a wall from its front
            osg::Vec3f mNormal;
            bool mGround = false;
        };
        using RayCaster = std::function<bool(const osg::Vec3f& from, const osg::Vec3f& to, Hit& hit)>;

        BounceLight(osg::Camera* mainCamera, int textureUnit);
        ~BounceLight();

        BounceLight(const BounceLight&) = delete;
        BounceLight& operator=(const BounceLight&) = delete;

        void start(RayCaster rayCaster, int threads);
        void stop();

        void setOutdoors(bool outdoors);

        /// The player is somewhere else
        void forget();

        /// Called once per frame when all the lights of the frame are known.
        void update(const std::vector<LightManager::LightSourceTransform>& lights, const Light* sun,
            float radiusMultiplier, size_t frame);

        void apply(osg::StateSet* stateset, size_t frame) const;

        /// For every light manager, also those without bounced light: the sampler needs a texture unit of its own
        static void setDefaults(osg::StateSet* stateset);

    private:
        using Layers = std::array<osg::Vec4f, sLayers>;

        struct Cell
        {
            int x = 0;
            int y = 0;
            int z = 0;
            bool operator==(const Cell& other) const { return x == other.x && y == other.y && z == other.z; }
        };

        struct Probe
        {
            Layers mLayers{};
            float mBehind = 0.f;
            unsigned mTimes = 0;
        };

        struct Lamp
        {
            osg::Vec3f mPosition;
            osg::Vec3f mColor;
            float mRadius;
            float mConstant;
            float mLinear;
            float mQuadratic;
        };

        struct Scene
        {
            osg::Vec3f mToSun;
            osg::Vec3f mSunColor;
            osg::Vec3f mAmbient;
            std::vector<Lamp> mLamps;
            bool mOutdoors = false;
        };

        struct Grid
        {
            Cell mOrigin;
            float mSpacing = 1.f;
            unsigned mPlace = 0;
            bool operator==(const Grid& other) const
            {
                return mOrigin == other.mOrigin && mSpacing == other.mSpacing && mPlace == other.mPlace;
            }
        };

        struct Result
        {
            Grid mGrid;
            std::vector<Layers> mLayers;
            std::vector<std::uint16_t> mPacked;
            float mReady = 0.f;
        };

        void run(unsigned seed);
        Probe look(const osg::Vec3f& position, const Scene& scene, const Result* last, std::minstd_rand& random) const;
        osg::Vec3f lightAt(const osg::Vec3f& position, const osg::Vec3f& normal, const Scene& scene,
            const Result* last, std::minstd_rand& random) const;
        void publish();

        static int index(int x, int y, int z) { return x + sSizeX * (y + sSizeY * z); }

        osg::ref_ptr<osg::Camera> mMainCamera;
        const int mTextureUnit;
        RayCaster mRayCaster;
        std::vector<std::thread> mThreads;
        std::vector<int> mOrder;

        mutable std::mutex mMutex;
        std::condition_variable mWake;
        bool mQuit = false;
        bool mActive = false;
        Grid mGrid;
        std::vector<Probe> mProbes;
        size_t mNext = 0;
        size_t mSincePublish = 0;
        bool mFilling = true;
        std::shared_ptr<const Scene> mScene;
        std::shared_ptr<const Result> mResult;

        bool mOutdoors = false;
        unsigned mPlace = 1;
        size_t mLastScene = 0;
        float mStrength = 0.f;

        struct Frame
        {
            osg::ref_ptr<osg::Image> mImage;
            osg::ref_ptr<osg::Texture3D> mTexture;
            std::shared_ptr<const Result> mShown;
            osg::Vec4f mOrigin;
            float mStrength = 0.f;
        };
        std::array<Frame, 2> mFrames;

        static int sTextureUnit;
    };
}

#endif
