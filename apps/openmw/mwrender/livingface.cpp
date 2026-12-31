#include "livingface.hpp"

#include <algorithm>
#include <cmath>

#include <osg/StateSet>
#include <osg/Uniform>

#include <components/misc/rng.hpp>
#include <components/sceneutil/statesetupdater.hpp>

namespace MWRender
{
    namespace
    {
        constexpr float sPi = 3.14159265f;

        class GazeCallback : public SceneUtil::StateSetUpdater
        {
        public:
            explicit GazeCallback(std::shared_ptr<osg::Vec4f> gaze)
                : mGaze(std::move(gaze))
            {
            }

            void setDefaults(osg::StateSet* stateset) override
            {
                stateset->addUniform(new osg::Uniform("gazeAt", osg::Vec4f()));
            }

            void apply(osg::StateSet* stateset, osg::NodeVisitor* /*nv*/) override
            {
                stateset->getUniform("gazeAt")->set(*mGaze);
            }

        private:
            std::shared_ptr<osg::Vec4f> mGaze;
        };

        float roll(float from, float to)
        {
            return from + (to - from) * Misc::Rng::rollClosedProbability();
        }

        float towards(float from, float to, float rate, float duration)
        {
            return from + (to - from) * (1.f - std::exp(-rate * duration));
        }
    }

    LivingFace::LivingFace()
        : mGaze(std::make_shared<osg::Vec4f>())
        , mDirection(0.f, 1.f, 0.f)
        , mTime(roll(0.f, 100.f))
    {
    }

    osg::ref_ptr<osg::Callback> LivingFace::createCallback() const
    {
        return new GazeCallback(mGaze);
    }

    bool LivingFace::takeBlink()
    {
        const bool blink = mBlink;
        mBlink = false;
        return blink;
    }

    void LivingFace::choose(const State& state)
    {
        const bool before = mAtTarget;
        // Mostly at whoever is there, with a look elsewhere now and then. Nobody stares without end.
        mAtTarget = state.mHasTarget && (!before || Misc::Rng::rollClosedProbability() < 0.25f);
        if (mAtTarget)
        {
            mHold = roll(1.8f, 5.f);
            return;
        }
        const float wide = state.mHasTarget ? 0.6f : 1.f;
        mGlanceYaw = roll(-0.55f, 0.55f) * wide;
        mGlancePitch = roll(-0.22f, 0.12f) * wide;
        mHold = state.mHasTarget ? roll(0.4f, 1.3f) : roll(0.8f, 3.6f);
        if (Misc::Rng::rollClosedProbability() < 0.35f)
            mBlink = true;
    }

    void LivingFace::update(float duration, const State& state)
    {
        if (duration <= 0.f)
            return;
        duration = std::min(duration, 0.1f);
        mTime += duration;

        // The mouth opens quickly and closes a little slower, and small sounds move it too
        const float open = state.mSpeaking ? std::pow(std::clamp(state.mVoice, 0.f, 1.f), 0.75f) : 0.f;
        mMouth = towards(mMouth, open, open > mMouth ? 32.f : 17.f, duration);

        if (!state.mAlive)
        {
            // Dead eyes look at nothing
            mGaze->w() = 0.f;
            mPitch = mYaw = 0.f;
            return;
        }

        mHold -= duration;
        if (mHold <= 0.f || (mAtTarget && !state.mHasTarget))
            choose(state);

        osg::Vec3f wanted;
        if (mAtTarget)
        {
            wanted = state.mTarget - state.mHead;
            const float yaw = std::remainder(std::atan2(wanted.x(), wanted.y()) - state.mYaw, 2.f * sPi);
            // Not out of the corner of the eye for long
            if (std::abs(yaw) > 1.2f)
                mHold = 0.f;
        }
        else
        {
            const float yaw = state.mYaw + mGlanceYaw;
            wanted.set(std::sin(yaw) * std::cos(mGlancePitch), std::cos(yaw) * std::cos(mGlancePitch),
                std::sin(mGlancePitch));
        }
        wanted.normalize();

        // Eyes jump from one eye of the other to the other eye, and to the mouth
        mFlicker -= duration;
        if (mFlicker <= 0.f)
        {
            mFlicker = roll(0.25f, 1.1f);
            mDrift.set(roll(-0.035f, 0.035f), roll(-0.035f, 0.035f), roll(-0.03f, 0.02f));
        }
        wanted += mDrift;
        wanted.normalize();

        mDirection += (wanted - mDirection) * (1.f - std::exp(-38.f * duration));
        mDirection.normalize();
        *mGaze = osg::Vec4f(state.mHead + mDirection * 400.f, 1.f);

        // The head follows its breath and its thoughts, and nods along with loud words
        const float slow = mTime * 0.55f;
        const float calm = state.mSpeaking ? 1.6f : 1.f;
        mStress = towards(mStress, open, 6.f, duration);
        mNod = towards(mNod, state.mSpeaking ? std::clamp(open - mStress + 0.1f, 0.f, 1.f) : 0.f, 9.f, duration);
        const float pitch = (std::sin(slow * 1.7f) * 0.6f + std::sin(slow * 0.71f + 2.1f) * 0.8f) * 0.011f * calm;
        const float yaw = (std::sin(slow * 0.93f + 0.6f) * 0.8f + std::sin(slow * 0.37f + 4.f)) * 0.017f * calm;
        // and turns a little with the eyes. Heads count the other way round than compasses do.
        const float turn = mAtTarget ? 0.f : mGlanceYaw * 0.22f;
        mPitch = towards(mPitch, pitch - mNod * 0.075f, 7.f, duration);
        mYaw = towards(mYaw, yaw - turn, 3.5f, duration);
    }
}
