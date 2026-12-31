#ifndef OPENMW_MWRENDER_BODYMOTION_H
#define OPENMW_MWRENDER_BODYMOTION_H

#include <array>
#include <functional>
#include <string_view>

#include <osg/MatrixTransform>
#include <osg/Quat>
#include <osg/Vec3f>
#include <osg/ref_ptr>

#include <components/sceneutil/nodecallback.hpp>

namespace MWRender
{
    /// Turns and moves a bone on top of its animation, in the space of the actor.
    class BoneMotion : public SceneUtil::NodeCallback<BoneMotion, osg::MatrixTransform*>
    {
    public:
        explicit BoneMotion(osg::Node* root)
            : mRoot(root)
        {
        }

        void operator()(osg::MatrixTransform* node, osg::NodeVisitor* nv);

        osg::Node* mRoot;
        osg::Quat mRotate;
        osg::Vec3f mOffset;
        /// Where the animation alone puts the bone, relative to its parent
        osg::Matrixf mClean;
        bool mSeen = false;

    private:
        osg::Vec3f mCleanTrans;
        osg::Vec3f mLastTrans;
    };

    /// @brief Life that the animations don't have: breathing, shifting weight from one leg to the other, leaning into
    /// turns, and feet that stand on the ground they are on, whatever its slope.
    class BodyMotion
    {
    public:
        struct State
        {
            osg::Vec3f mPosition;
            float mYaw = 0.f;
            bool mAlive = true;
            /// Upright, on the ground and free to move
            bool mStanding = true;
            /// Close enough for anyone to notice where the feet are
            bool mNear = false;
            /// Says something, and has nothing in the hands
            bool mTalking = false;
            /// How loudly, 0 to 1
            float mVoice = 0.f;
        };

        /// Height of the ground at a place and which way it faces. Returns false when there is none near.
        using GroundFinder = std::function<bool(const osg::Vec3f& position, float range, float& height, osg::Vec3f& normal)>;

        BodyMotion();

        /// @param find returns the animated bone of that name or nullptr
        void attach(osg::Node* root, const std::function<osg::MatrixTransform*(std::string_view)>& find,
            const std::function<void(osg::MatrixTransform*, osg::Callback*)>& add);

        void update(float duration, const State& state, const GroundFinder& ground);

        /// Somebody hits this body
        /// @param push the way of the blow in the space of the actor
        /// @param height from 0 at the feet to 1 at the top
        void struck(const osg::Vec3f& push, float amount, float height);

    private:
        enum Bone
        {
            Pelvis,
            Spine1,
            Spine2,
            ClavicleL,
            ClavicleR,
            ThighL,
            CalfL,
            FootL,
            ThighR,
            CalfR,
            FootR,
            UpperArmL,
            ForearmL,
            HandL,
            UpperArmR,
            ForearmR,
            HandR,
            Count
        };

        struct Leg
        {
            float mLift = 0.f;
            osg::Vec3f mNormal{ 0.f, 0.f, 1.f };
        };

        void updateLegs(float duration, const State& state, const GroundFinder& ground, const osg::Vec3f& sway,
            float follow);
        void rest(int first);
        void updateHands(float duration, const State& state, float ease);

        /// What an arm does while its owner talks
        struct Gesture
        {
            float mAge = 0.f;
            float mLength = 0.f;
            float mRaise = 0.f;
            float mBend = 0.f;
            float mOut = 0.f;
            float mTurn = 0.f;
            float mBeat = 0.f;
        };

        osg::Node* mRoot = nullptr;
        std::array<osg::ref_ptr<BoneMotion>, Count> mBones;
        std::array<osg::MatrixTransform*, Count> mNodes{};
        bool mHasLegs = false;

        float mTime;
        float mEffort = 0.f;
        float mStill = 0.f;
        /// How much the feet follow the ground while they walk
        float mWalk = 0.f;
        float mLean = 0.f;
        float mPitch = 0.f;
        float mDrop = 0.f;
        float mSpeed = 0.f;
        osg::Vec3f mFlinch;
        osg::Vec3f mFlinchSpeed;
        std::array<Gesture, 2> mGestures;
        float mGestureWait = 0.4f;
        float mTalk = 0.f;
        float mVoiceNow = 0.f;
        std::array<Leg, 2> mLegs;
        osg::Vec3f mLastPosition;
        float mLastYaw = 0.f;
        bool mStarted = false;
    };
}

#endif
