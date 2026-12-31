#ifndef OPENMW_MWRENDER_FALLINGBODY_H
#define OPENMW_MWRENDER_FALLINGBODY_H

#include <array>
#include <functional>
#include <string_view>
#include <vector>

#include <osg/Callback>
#include <osg/MatrixTransform>
#include <osg/Matrixf>
#include <osg/Quat>
#include <osg/Vec3f>
#include <osg/ref_ptr>

namespace MWRender
{
    /// @brief A body with no life left in it: joints held together by bones, pulled down and stopped by the world.
    /// @par Works in the space of the world. Knows nothing of the scene, so that it can be tried out on its own.
    class BodyPhysics
    {
    public:
        enum Point
        {
            Head,
            Neck,
            ShoulderL,
            ElbowL,
            HandL,
            ShoulderR,
            ElbowR,
            HandR,
            HipL,
            KneeL,
            AnkleL,
            ToeL,
            HipR,
            KneeR,
            AnkleR,
            ToeR,
            Count
        };

        struct Contact
        {
            osg::Vec3f mPosition;
            osg::Vec3f mNormal;
        };

        /// Whatever solid lies between two places
        using Caster = std::function<bool(const osg::Vec3f& from, const osg::Vec3f& to, Contact& contact)>;

        void start(const std::array<osg::Vec3f, Count>& points, const osg::Vec3f& forward, const osg::Vec3f& velocity,
            const osg::Vec3f& push, float size);

        void update(float duration, const Caster& cast);

        const std::array<osg::Vec3f, Count>& getPoints() const { return mPoints; }

        bool isSettled() const { return mSettled; }

    private:
        struct Link
        {
            int mA;
            int mB;
            float mShortest;
            float mLongest;
            float mStiffness;
        };

        void step(const Caster& cast);
        void hold(const Link& link, float stiffness);
        void bend(int first, int middle, int last, const osg::Vec3f& way, float least);
        void collide(const Caster& cast);

        std::array<osg::Vec3f, Count> mPoints;
        std::array<osg::Vec3f, Count> mBefore;
        std::array<bool, Count> mTouching{};
        std::vector<Link> mLinks;
        // The last strength of the muscles, gone in a moment
        std::vector<Link> mMuscles;
        osg::Vec3f mStart;
        float mSize = 1.f;
        float mTime = 0.f;
        float mLeft = 0.f;
        float mCalm = 0.f;
        bool mSettled = false;
    };

    /// Puts a bone where the falling body has it, whatever the animation says
    class BodyFall
    {
    public:
        using Finder = std::function<osg::MatrixTransform*(std::string_view)>;
        using Adder = std::function<void(osg::MatrixTransform*, osg::Callback*)>;

        BodyFall();
        ~BodyFall();

        /// Connects to the bones. Has to be called again whenever the animation's controllers are replaced.
        void attach(osg::Node* root, const Finder& find, const Adder& add);

        /// @return false when this isn't a body with arms and legs
        bool start(const osg::Vec3f& velocity, const osg::Vec3f& push);
        bool isFalling() const { return mFalling; }
        void stop();

        void update(float duration, const BodyPhysics::Caster& cast);

    private:
        class BoneCallback;

        static constexpr int sBones = 20;

        struct Pose
        {
            osg::Quat mRotate;
            osg::Vec3f mPosition;
        };

        osg::Matrixf getToWorld() const;

        osg::Node* mRoot = nullptr;
        std::array<osg::MatrixTransform*, sBones> mNodes{};
        std::array<osg::ref_ptr<BoneCallback>, sBones> mCallbacks;
        std::array<Pose, sBones> mStart;
        std::array<osg::Vec3f, BodyPhysics::Count> mStartPoints;
        BodyPhysics mPhysics;
        osg::Quat mFacing;
        bool mComplete = false;
        bool mFalling = false;
    };
}

#endif
