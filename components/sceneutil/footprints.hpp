#ifndef OPENMW_COMPONENTS_SCENEUTIL_FOOTPRINTS_H
#define OPENMW_COMPONENTS_SCENEUTIL_FOOTPRINTS_H

#include <deque>
#include <vector>

#include <osg/StateSet>
#include <osg/Texture2D>
#include <osg/Vec2f>
#include <osg/Vec3f>
#include <osg/ref_ptr>

namespace SceneUtil
{
    /// @brief Where feet have pressed into soft ground around the player.
    /// @par A picture of the ground's surface that repeats itself in every direction: only what is near the player is
    /// ever in it. The ground looks up how deep it is trodden, and prints fill up again with time.
    class Footprints
    {
    public:
        /// How far the picture goes before it repeats, and how many dots it has. Keep in sync with terrain.frag
        static constexpr int sSize = 2048;
        static constexpr float sReach = 960.f;

        explicit Footprints(int textureUnit);
        ~Footprints();

        /// @param yaw which way the foot points, as compasses count
        /// @param size of the foot, 1 for a man
        /// @param depth from 0 to 1
        void add(const osg::Vec3f& position, float yaw, float size, float depth, bool left);

        /// @param rate how much faster than usual prints go away
        void update(const osg::Vec3f& viewer, float duration, float rate, bool outdoors);

        void clear();

        void apply(osg::StateSet* stateset) const;
        void setDefaults(osg::StateSet* stateset) const;

    private:
        struct Print
        {
            osg::Vec2f mPlace;
            float mYaw = 0.f;
            float mSize = 1.f;
            float mDepth = 0.f;
            float mAge = 0.f;
            float mDrawn = 0.f;
            bool mLeft = false;
        };

        class Upload;

        static float strength(const Print& print);
        static float reachOf(const Print& print) { return 19.f * print.mSize; }
        /// Draws everything within a square again
        void redraw(const osg::Vec2f& middle, float reach);

        int mTextureUnit;
        std::vector<unsigned char> mPicture;
        std::deque<Print> mPrints;
        std::size_t mNext = 0;
        osg::ref_ptr<Upload> mUpload;
        osg::ref_ptr<osg::Texture2D> mTexture;
        float mShow = 0.f;
    };
}

#endif
