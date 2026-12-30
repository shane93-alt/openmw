#ifndef OPENMW_COMPONENTS_SCENEUTIL_HANGINGCLOTH_H
#define OPENMW_COMPONENTS_SCENEUTIL_HANGINGCLOTH_H

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <osg/Array>
#include <osg/Matrixf>
#include <osg/Vec3f>

namespace SceneUtil
{
    /// @brief Skirts and robes that hang and swing instead of being stretched along with the legs.
    /// @par A net of points is laid around the part that hangs free. The bones say where it would like to be; weight,
    /// momentum, the threads between the points and the legs inside decide where it is. The mesh follows the net.
    class HangingCloth
    {
    public:
        struct Leg
        {
            osg::Vec3f mHip;
            osg::Vec3f mKnee;
            osg::Vec3f mAnkle;
        };

        /// @param positions the garment as it was made, on a standing figure
        /// @param legs left and right, in the same space
        /// @return null when nothing hangs free here, as with trousers
        static std::unique_ptr<HangingCloth> create(const osg::Vec3Array& positions, const std::array<Leg, 2>& legs);

        /// @param positions,normals as the bones have placed them; changed to how the cloth falls
        /// @param toWorld from the space of the positions to the world
        /// @param legs in the space of the positions
        void update(osg::Vec3Array& positions, osg::Vec3Array* normals, const osg::Matrixf& toWorld,
            const std::array<Leg, 2>& legs, double time);

    private:
        static constexpr int sAround = 20;
        static constexpr int sDown = 8;
        static constexpr int sPoints = sAround * sDown;
        static constexpr int sNear = 4;

        struct Follower
        {
            unsigned mVertex = 0;
            std::array<int, 4> mPoints{};
            std::array<float, 4> mWeights{};
            float mFree = 0.f;
        };

        using Net = std::array<osg::Vec3f, sPoints>;

        static int at(int around, int down) { return down * sAround + (around + sAround) % sAround; }
        static osg::Vec3f slope(const Net& net, int around, int down);

        std::array<std::array<unsigned, sNear>, sPoints> mAnchors{};
        std::array<std::array<float, sNear>, sPoints> mAnchorWeights{};
        std::array<float, sPoints> mLengthDown{};
        std::array<float, sPoints> mLengthAround{};
        // how close every point may come to the thighs and the shins
        std::array<std::array<float, 4>, sPoints> mRoom{};
        std::vector<Follower> mFollowers;
        float mLegLength = 1.f;

        Net mNow{};
        Net mBefore{};
        double mLastTime = -1.0;
    };
}

#endif
