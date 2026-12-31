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

    void LivingFace::feel(float duration, const State& state)
    {
        std::array<float, Expressions::Count> wanted{};
        float rate = 5.f;
        if (!state.mAlive)
        {
            // Everything lets go
            wanted[Expressions::Shut] = 0.92f;
            wanted[Expressions::Open] = 0.22f;
            rate = 3.f;
        }
        else
        {
            // Small things cross a face now and then, even when nothing happens
            mPassingHold -= duration;
            if (mPassingHold <= 0.f)
            {
                mPassing.fill(0.f);
                if (Misc::Rng::rollClosedProbability() < 0.45f)
                {
                    constexpr Expressions::Shape small[]
                        = { Expressions::Raised, Expressions::Smile, Expressions::Sad, Expressions::Anger };
                    const int which = std::min(static_cast<int>(roll(0.f, 4.f)), 3);
                    mPassing[small[which]] = roll(0.15f, which == 3 ? 0.3f : 0.45f);
                    mPassingHold = roll(0.6f, 2.2f);
                }
                else
                    mPassingHold = roll(1.5f, 6.f);
            }
            const float busy = std::max({ state.mAnger, state.mFear, state.mPain });
            wanted = mPassing;
            for (float& value : wanted)
                value *= 1.f - std::min(busy * 1.5f, 1.f);

            const float calm = 1.f - busy;
            const float glad = std::max(state.mLiking, 0.f) * calm;
            const float cross = std::max(-state.mLiking, 0.f) * calm;
            const float anger = state.mAnger * (1.f - 0.6f * state.mPain) * (1.f - state.mFear);
            wanted[Expressions::Smile] += glad * 0.8f;
            wanted[Expressions::Raised] += glad * 0.15f + state.mFear * 0.95f;
            wanted[Expressions::Anger] += anger + cross * 0.6f;
            wanted[Expressions::Sad] += state.mFear * 0.55f + cross * 0.25f;
            wanted[Expressions::Pain] += state.mPain * 1.25f;
            // Brows go along with the words that matter
            wanted[Expressions::Raised] += (state.mSpeaking ? mNod * 0.7f : 0.f) * calm;
            // Wide eyes for fear, narrow ones for anger and pain
            wanted[Expressions::Shut] += (anger * 0.14f + state.mPain * 0.6f + glad * 0.08f) * state.mEyeRoom
                - state.mFear * 0.26f - (1.f - state.mEyeRoom) * 0.06f;
            wanted[Expressions::Open] += state.mPain * 0.42f + state.mFear * 0.22f;
            wanted[Expressions::Wide] += state.mFear * 0.3f + anger * 0.25f;
            rate = state.mPain > 0.3f ? 16.f : 6.f;

            // Lips are never open in quite the same way: some sounds round them, others pull them wide
            const float open = state.mSpeaking ? mMouth : 0.f;
            if (open > 0.12f && mSyllable <= 0.12f)
                mLips = roll(-1.f, 1.f);
            mSyllable = open > 0.12f ? std::max(mSyllable - duration * 1.6f, open) : open;
            if (mSyllable - open > 0.25f)
                mSyllable = 0.f;
            const float shape = std::min(open * 1.6f, 1.f);
            wanted[Expressions::Round] += std::max(-mLips, 0.f) * shape * 0.9f;
            wanted[Expressions::Wide] += std::max(mLips, 0.f) * shape * 0.8f;
        }

        for (std::size_t i = 0; i < wanted.size(); ++i)
        {
            const bool lips = i == Expressions::Round || i == Expressions::Wide;
            mShown[i] = towards(mShown[i], std::clamp(wanted[i], -0.3f, i == Expressions::Pain ? 1.4f : 1.1f), lips ? 14.f : rate, duration);
        }

        if (state.mAlive && state.mSpeaking)
        {
            mTalkBlink -= duration;
            constexpr float length = 0.17f;
            if (mTalkBlink < 0.f)
            {
                const float t = -mTalkBlink / length;
                if (t >= 1.f)
                    mTalkBlink = roll(1.4f, 4.5f);
                else
                    // Down fast, up slower
                    mShown[Expressions::Shut] = std::max(
                        mShown[Expressions::Shut], t < 0.35f ? t / 0.35f : std::min((1.f - t) / 0.45f, 1.f));
            }
        }
    }

    void LivingFace::update(float duration, const State& state)
    {
        if (duration <= 0.f)
            return;
        duration = std::min(duration, 0.1f);
        mTime += duration;

        // The mouth opens quickly and closes a little slower, and small sounds move it too
        // Every voice is recorded at a loudness of its own. What counts is how loud a sound is next to the others, or the
        // mouth of a loud one would hang open all the time and the mouth of a quiet one would never open.
        float open = 0.f;
        if (state.mSpeaking)
        {
            mLoudest = std::max({ mLoudest * std::exp(-duration * 0.35f), state.mVoice, 0.12f });
            const float part = std::clamp((state.mVoice / mLoudest - 0.14f) / 0.80f, 0.f, 1.f);
            open = std::pow(part, 0.85f) * std::min(0.62f + 0.38f * mLoudest, 1.f);
        }
        else
            mLoudest = 0.f;
        mMouth = towards(mMouth, open, open > mMouth ? 34.f : 24.f, duration);

        feel(duration, state);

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
