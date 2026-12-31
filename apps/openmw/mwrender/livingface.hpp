#ifndef OPENMW_MWRENDER_LIVINGFACE_H
#define OPENMW_MWRENDER_LIVINGFACE_H

#include <memory>

#include <osg/Callback>
#include <osg/Vec3f>
#include <osg/Vec4f>
#include <osg/ref_ptr>

namespace MWRender
{
    /// @brief Where somebody looks, and the small movements of a head that is never quite still.
    class LivingFace
    {
    public:
        struct State
        {
            /// Between the eyes, and which way the head points
            osg::Vec3f mHead;
            float mYaw = 0.f;
            /// Somebody worth looking at, if there is anyone
            bool mHasTarget = false;
            osg::Vec3f mTarget;
            /// How loudly they speak now, 0 to 1
            float mVoice = 0.f;
            bool mSpeaking = false;
            bool mAlive = true;
        };

        LivingFace();

        /// Tells the eyes in a picture where to look. Goes on the node that holds the head.
        osg::ref_ptr<osg::Callback> createCallback() const;

        void update(float duration, const State& state);

        /// What to add to the head's own direction, in radians
        float getPitch() const { return mPitch; }
        float getYaw() const { return mYaw; }

        /// How far the mouth is open, 0 to 1
        float getMouth() const { return mMouth; }

        /// True once whenever the eyes move so far that people blink
        bool takeBlink();

    private:
        void choose(const State& state);

        std::shared_ptr<osg::Vec4f> mGaze;
        osg::Vec3f mDirection;
        // Relative to where the head points
        float mGlanceYaw = 0.f;
        float mGlancePitch = 0.f;
        bool mAtTarget = false;
        bool mBlink = false;
        float mHold = 0.f;
        float mFlicker = 0.f;
        osg::Vec3f mDrift;
        float mTime;
        float mPitch = 0.f;
        float mYaw = 0.f;
        float mMouth = 0.f;
        float mStress = 0.f;
        float mNod = 0.f;
    };
}

#endif
