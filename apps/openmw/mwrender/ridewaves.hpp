#ifndef OPENMW_MWRENDER_RIDEWAVES_H
#define OPENMW_MWRENDER_RIDEWAVES_H

#include <functional>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <osg/BoundingBox>
#include <osg/Quat>
#include <osg/Vec2f>
#include <osg/Vec3d>
#include <osg/Vec3f>
#include <osg/ref_ptr>

#include <components/esm/refid.hpp>
#include <components/sceneutil/positionattitudetransform.hpp>

namespace MWWorld
{
    class Ptr;
}

namespace MWRender
{
    class Objects;

    /// Is this the model of something that floats?
    bool isBoat(std::string_view model);

    /// Whether something stands on a boat
    /// @param box the boat in its own space
    /// @param away from the middle of the boat, in its space too
    bool isAboard(const osg::BoundingBoxf& box, const osg::Vec3f& away);

    /// @brief Boats that follow the sea, and take along what is on them.
    /// @par Only what is seen moves: to everything else a ship lies still, so that nobody loses their footing.
    class RideWaves
    {
    public:
        /// Height of the waves at a place, above still water
        using Sea = std::function<float(const osg::Vec3f&)>;
        using Ground = std::function<float(const osg::Vec3f&)>;

        ~RideWaves();

        /// @param level of still water
        /// @param rough how high the sea runs
        void update(float duration, double time, const osg::Vec3f& viewer, const Objects& objects, const MWWorld::Ptr& player, float level,
            float rough, const Sea& surface, const Sea& sea, const Ground& ground);

        /// Puts everything back where it belongs
        void clear();

        struct Motion
        {
            float mValue = 0.f;
            float mSpeed = 0.f;

            void follow(float target, float frequency, float damping, float duration);
        };

    private:
        using Transform = SceneUtil::PositionAttitudeTransform;

        struct Boat
        {
            osg::ref_ptr<Transform> mNode;
            osg::Vec3f mPlace;
            osg::Quat mFacing;
            /// In its own space, scaled
            osg::BoundingBoxf mBox;
            Motion mHeave;
            Motion mPitch;
            Motion mRoll;
            float mPhase = 0.f;
            bool mLong = false;
            bool mSeen = false;
            /// Where it is now, relative to where it lies
            osg::Quat mTurn;
            osg::Vec3f mShift;
            osg::Vec3f mPivot;
        };

        struct Rider
        {
            osg::ref_ptr<Transform> mNode;
            Transform* mBoat = nullptr;
            float mMost = 1.f;
            float mShare = 0.f;
            bool mAboard = false;
            // As the rest of the game has it
            osg::Vec3f mPlace;
            osg::Quat mFacing;
            // As it was put here last time
            osg::Vec3f mPutPlace;
            osg::Quat mPutFacing;
            bool mPut = false;
        };

        void look(const osg::Vec3f& viewer, const Objects& objects, const MWWorld::Ptr& player);
        static void refresh(Rider& rider);
        static void release(Rider& rider);

        std::unordered_map<ESM::RefId, bool> mKinds;
        std::unordered_map<const Transform*, Boat> mBoats;
        std::unordered_map<const Transform*, Rider> mRiders;
        float mLook = 0.f;
    };
}

#endif
