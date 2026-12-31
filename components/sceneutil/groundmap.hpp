#ifndef OPENMW_COMPONENTS_SCENEUTIL_GROUNDMAP_H
#define OPENMW_COMPONENTS_SCENEUTIL_GROUNDMAP_H

#include <functional>
#include <future>
#include <memory>

#include <osg/Image>
#include <osg/StateSet>
#include <osg/Texture2D>
#include <osg/Vec4f>
#include <osg/ref_ptr>

namespace SceneUtil
{
    class Footprints;

    /// @brief How high the ground is and what colour it has, for the cells around the player.
    /// @par Rocks and walls look it up by position, and take on some of the ground where they stand in it.
    class GroundMap
    {
    public:
        // Three by three cells, one dot for every corner of the ground. Keep in sync with lib/remaster/ground.glsl
        static constexpr int sCells = 3;
        static constexpr int sCorners = sCells * 64 + 1;
        static constexpr float sCellSize = 8192.f;

        /// Makes the picture for the cells around this one: colour, and height above zero in the fourth part.
        /// Runs on a thread of its own.
        using Painter = std::function<osg::ref_ptr<osg::Image>(int cellX, int cellY)>;

        explicit GroundMap(int textureUnit);
        ~GroundMap();

        GroundMap(const GroundMap&) = delete;
        GroundMap& operator=(const GroundMap&) = delete;

        void setFootprints(std::shared_ptr<Footprints> prints) { mFootprints = std::move(prints); }
        const std::shared_ptr<Footprints>& getFootprints() const { return mFootprints; }

        void setPainter(Painter painter) { mPainter = std::move(painter); }

        /// Called once per frame. There is no ground to stand in indoors.
        void update(const osg::Vec3f& position, bool outdoors);

        /// Something else entirely lies here now
        void forget();

        /// Waits for the thread, and never starts another
        void finish();

        void apply(osg::StateSet* stateset) const;
        static void setDefaults(osg::StateSet* stateset);

    private:
        struct Picture
        {
            int mCellX = 0;
            int mCellY = 0;
            osg::ref_ptr<osg::Image> mImage;
        };

        static int sTextureUnit;

        int mTextureUnit;
        std::shared_ptr<Footprints> mFootprints;
        Painter mPainter;
        std::future<Picture> mNext;
        osg::ref_ptr<osg::Texture2D> mTexture;
        int mCellX = 0;
        int mCellY = 0;
        bool mKnown = false;
        bool mStale = false;
        float mStrength = 0.f;
    };
}

#endif
