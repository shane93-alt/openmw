#include "bodymotion.hpp"

#include <algorithm>
#include <cmath>

#include <components/misc/rng.hpp>

namespace MWRender
{
    namespace
    {
        constexpr float sPi = 3.14159265f;

        constexpr std::string_view sNames[] = { "bip01 pelvis", "bip01 spine1", "bip01 spine2", "bip01 l clavicle",
            "bip01 r clavicle", "bip01 l thigh", "bip01 l calf", "bip01 l foot", "bip01 r thigh", "bip01 r calf",
            "bip01 r foot", "bip01 l upperarm", "bip01 l forearm", "bip01 l hand", "bip01 r upperarm", "bip01 r forearm",
            "bip01 r hand" };

        float towards(float from, float to, float rate, float duration)
        {
            return from + (to - from) * (1.f - std::exp(-rate * duration));
        }

        osg::Quat turn(float radians, const osg::Vec3f& axis)
        {
            return osg::Quat(radians, axis);
        }

        osg::Vec3f place(const osg::Matrixf& matrix)
        {
            return matrix.getTrans();
        }
    }

    void BoneMotion::operator()(osg::MatrixTransform* node, osg::NodeVisitor* nv)
    {
        osg::Matrix matrix = node->getMatrix();

        // Not every animation sets the position each frame
        const osg::Vec3f trans = matrix.getTrans();
        if (!mSeen || trans != mLastTrans)
            mCleanTrans = trans;
        matrix.setTrans(mCleanTrans);
        mClean = matrix;
        mSeen = true;

        if (!mRotate.zeroRotation() || mOffset.length2() > 0.f)
        {
            osg::Quat parent;
            if (node->getNumParents() > 0)
            {
                const osg::NodePathList paths = node->getParent(0)->getParentalNodePaths(mRoot);
                if (!paths.empty())
                    parent = osg::computeLocalToWorld(paths[0]).getRotate();
            }
            const osg::Quat back = parent.inverse();
            matrix.setRotate(matrix.getRotate() * parent * mRotate * back);
            matrix.setTrans(osg::Vec3d(mCleanTrans) + back * osg::Vec3d(mOffset));
            node->setMatrix(matrix);
        }
        mLastTrans = matrix.getTrans();

        traverse(node, nv);
    }

    BodyMotion::BodyMotion()
        : mTime(Misc::Rng::rollClosedProbability() * 100.f)
    {
    }

    void BodyMotion::attach(osg::Node* root, const std::function<osg::MatrixTransform*(std::string_view)>& find,
        const std::function<void(osg::MatrixTransform*, osg::Callback*)>& add)
    {
        for (int i = 0; i < Count; ++i)
        {
            osg::MatrixTransform* const node = find(sNames[i]);
            // The same bone keeps what is known about it
            if (node == nullptr)
                mBones[i] = nullptr;
            else if (mBones[i] == nullptr || node != mNodes[i] || root != mRoot)
                mBones[i] = new BoneMotion(root);
            mNodes[i] = node;
            if (mBones[i] != nullptr)
                add(node, mBones[i]);
        }
        mRoot = root;

        const auto follows = [&](Bone child, Bone parent) {
            return mNodes[child] != nullptr && mNodes[parent] != nullptr && mNodes[child]->getNumParents() > 0
                && mNodes[child]->getParent(0) == mNodes[parent];
        };
        mHasLegs = mBones[Pelvis] != nullptr && follows(CalfL, ThighL) && follows(FootL, CalfL) && follows(CalfR, ThighR)
            && follows(FootR, CalfR);
    }

    void BodyMotion::rest(int first)
    {
        for (int i = first; i < (first == ThighL ? static_cast<int>(UpperArmL) : static_cast<int>(Count)); ++i)
        {
            if (mBones[i] == nullptr)
                continue;
            mBones[i]->mRotate = osg::Quat();
            mBones[i]->mOffset = osg::Vec3f();
        }
    }

    void BodyMotion::struck(const osg::Vec3f& push, float amount, float height)
    {
        // The top goes along with a high blow and folds over a low one
        const float high = std::clamp((height - 0.45f) / 0.25f, -0.7f, 1.f);
        const osg::Vec3f turning(-push.y() * high, push.x() * std::abs(high), -push.x() * 0.9f + (height > 0.5f ? 0.2f : 0.f) * push.y());
        mFlinchSpeed += turning * (6.4f * amount);
        for (int i = 0; i < 3; ++i)
            mFlinchSpeed[i] = std::clamp(mFlinchSpeed[i], -9.f, 9.f);
    }

    void BodyMotion::update(float duration, const State& state, const GroundFinder& ground)
    {
        if (duration <= 0.f)
            return;
        duration = std::min(duration, 0.1f);

        if (!mStarted || (state.mPosition - mLastPosition).length2() > 200.f * 200.f)
        {
            mStarted = true;
            mLastPosition = state.mPosition;
            mLastYaw = state.mYaw;
            mSpeed = 0.f;
        }

        osg::Vec3f moved = state.mPosition - mLastPosition;
        moved.z() = 0.f;
        const float speed = moved.length() / duration;
        const float yaw = std::remainder(state.mYaw - mLastYaw, 2.f * sPi) / duration;
        const float quicker = std::clamp((speed - mSpeed) * 4.f, -600.f, 600.f);
        mSpeed = towards(mSpeed, speed, 6.f, duration);
        mLastPosition = state.mPosition;
        mLastYaw = state.mYaw;

        if (!state.mAlive)
        {
            rest(0);
            mStill = mWalk = 0.f;
            return;
        }

        // Out of breath soon after running, calm again after a while
        mEffort = speed > 180.f ? std::min(mEffort + duration / 9.f, 1.f) : std::max(mEffort - duration / 16.f, 0.f);
        mTime += duration * (1.f + 1.3f * mEffort);
        const float breath = std::sin(mTime * 2.f * sPi / 3.9f);
        const float chest = (0.5f + 0.5f * breath) * (0.9f + 1.5f * mEffort);

        const bool still = state.mStanding && mSpeed < 6.f && std::abs(yaw) < 0.6f;
        mStill = still ? std::min(mStill + duration / 0.35f, 1.f) : std::max(mStill - duration / 0.12f, 0.f);

        const bool walking = state.mStanding && !still;
        mWalk = walking ? std::min(mWalk + duration / 0.2f, 1.f) : std::max(mWalk - duration / 0.12f, 0.f);

        // Into the turn, forward when setting off and back when stopping
        const float fast = std::min(mSpeed / 250.f, 1.4f);
        mLean = towards(mLean, state.mStanding ? std::clamp(yaw * fast * 0.045f, -0.13f, 0.13f) : 0.f, 5.f, duration);
        mPitch = towards(
            mPitch, state.mStanding ? std::clamp(quicker * 0.00022f, -0.06f, 0.09f) + 0.035f * fast : 0.f, 5.f, duration);

        // Weight goes from one leg to the other every few seconds, never quite regularly
        const float slow = mTime * 2.f * sPi / 11.f;
        const float side = std::sin(slow) * 0.75f + std::sin(slow * 0.37f + 1.3f) * 0.45f;
        const float ease = mStill * mStill * (3.f - 2.f * mStill);
        const float across = std::clamp(side * 1.6f, -1.f, 1.f) * ease;

        const osg::Vec3f right(1.f, 0.f, 0.f);
        const osg::Vec3f forward(0.f, 1.f, 0.f);
        const osg::Vec3f upward(0.f, 0.f, 1.f);
        for (float left = duration; left > 0.f; left -= 0.008f)
        {
            const float step = std::min(left, 0.008f);
            mFlinchSpeed += (mFlinch * -135.f - mFlinchSpeed * 13.5f) * step;
            mFlinch += mFlinchSpeed * step;
        }
        const osg::Quat flinch = turn(mFlinch.x() * 0.5f, right) * turn(mFlinch.y() * 0.5f, forward)
            * turn(mFlinch.z() * 0.5f, upward);
        const float degree = sPi / 180.f;

        if (mBones[Spine1] != nullptr)
            mBones[Spine1]->mRotate = turn(chest * 0.55f * degree - mPitch * 0.6f, right)
                * turn(mLean * 0.6f + across * 1.1f * degree, forward) * flinch;
        if (mBones[Spine2] != nullptr)
            mBones[Spine2]->mRotate = turn(chest * 0.75f * degree - mPitch * 0.4f, right)
                * turn(mLean * 0.4f + across * 0.9f * degree, forward) * flinch;
        // Shoulders rise with the chest
        if (mBones[ClavicleL] != nullptr)
            mBones[ClavicleL]->mRotate = turn(chest * 1.5f * degree, forward);
        if (mBones[ClavicleR] != nullptr)
            mBones[ClavicleR]->mRotate = turn(-chest * 1.5f * degree, forward);

        updateHands(duration, state, ease);

        if (!mHasLegs)
            return;
        // Between standing and walking the feet never let go of the ground
        const float follow = std::min(ease + mWalk, 1.f);
        if (follow <= 0.f || !state.mNear)
        {
            rest(ThighL);
            mBones[Pelvis]->mOffset = osg::Vec3f();
            for (Leg& leg : mLegs)
                leg = Leg();
            mDrop = 0.f;
            return;
        }
        const osg::Vec3f sway(
            across * 1.5f, std::sin(slow * 0.61f + 0.7f) * 0.5f * ease, -std::abs(across) * 0.35f * ease);
        updateLegs(duration, state, ground, sway, follow);
    }

    void BodyMotion::updateHands(float duration, const State& state, float ease)
    {
        const auto roll = [](float from, float to) { return from + (to - from) * Misc::Rng::rollClosedProbability(); };
        const bool talking = state.mTalking && state.mNear;
        mTalk = towards(mTalk, talking ? ease : 0.f, talking ? 5.f : 3.5f, duration);
        mVoiceNow = towards(mVoiceNow, state.mVoice, 9.f, duration);
        if (mTalk < 0.005f)
        {
            for (int i = UpperArmL; i < Count; ++i)
                if (mBones[i] != nullptr)
                    mBones[i]->mRotate = osg::Quat();
            for (Gesture& gesture : mGestures)
                gesture = Gesture();
            return;
        }

        // Hands say it too: one of them mostly, sometimes both, with pauses in between
        mGestureWait -= duration;
        if (talking && mGestureWait <= 0.f)
        {
            const bool both = roll(0.f, 1.f) < 0.28f;
            const int main = roll(0.f, 1.f) < 0.68f ? 1 : 0;
            Gesture made;
            made.mLength = roll(0.9f, 2.1f);
            made.mRaise = roll(0.10f, 0.42f);
            made.mBend = roll(0.55f, 1.35f);
            made.mOut = roll(0.02f, 0.28f);
            made.mTurn = roll(-0.35f, 0.75f);
            made.mBeat = roll(0.4f, 1.f);
            for (int side = 0; side < 2; ++side)
                if ((both || side == main) && mGestures[side].mAge >= mGestures[side].mLength)
                    mGestures[side] = made;
            mGestureWait = made.mLength * roll(0.65f, 1.25f) + (roll(0.f, 1.f) < 0.3f ? roll(0.4f, 1.6f) : 0.f);
        }

        const osg::Vec3f right(1.f, 0.f, 0.f);
        const osg::Vec3f forward(0.f, 1.f, 0.f);
        const osg::Vec3f upward(0.f, 0.f, 1.f);
        for (int side = 0; side < 2; ++side)
        {
            const int first = side == 0 ? UpperArmL : UpperArmR;
            if (mBones[first] == nullptr || mBones[first + 1] == nullptr || mBones[first + 2] == nullptr)
                continue;
            Gesture& gesture = mGestures[side];
            gesture.mAge = std::min(gesture.mAge + duration, gesture.mLength + 0.001f);
            const float t = gesture.mLength > 0.f ? gesture.mAge / gesture.mLength : 1.f;
            // Up quickly, stays, comes down slowly
            const float up = std::clamp(t / 0.30f, 0.f, 1.f);
            const float down = std::clamp((1.f - t) / 0.42f, 0.f, 1.f);
            const float shape = up * up * (3.f - 2.f * up) * down * down * (3.f - 2.f * down) * mTalk;
            const float beat = gesture.mBeat * (mVoiceNow * 0.30f + 0.08f * std::sin(gesture.mAge * 9.f)) * shape;
            const float outward = side == 0 ? 1.f : -1.f;
            mBones[first]->mRotate = turn(gesture.mRaise * shape, right) * turn(gesture.mOut * shape * outward, forward);
            mBones[first + 1]->mRotate = turn(gesture.mBend * shape + beat, right) * turn(gesture.mOut * shape * outward * 0.8f, upward);
            mBones[first + 2]->mRotate = turn(gesture.mTurn * shape * outward, forward) * turn(-beat * 0.9f, right);
        }
    }

    void BodyMotion::updateLegs(
        float duration, const State& state, const GroundFinder& ground, const osg::Vec3f& sway, float ease)
    {
        for (int i = ThighL; i <= FootR; ++i)
            if (!mBones[i]->mSeen)
                return;

        const osg::NodePathList rootPaths = mRoot->getParentalNodePaths();
        const osg::NodePathList hipPaths = mNodes[ThighL]->getParent(0)->getParentalNodePaths(mRoot);
        if (rootPaths.empty() || hipPaths.empty())
            return;
        const osg::Matrixf toWorld = osg::computeLocalToWorld(rootPaths[0]);
        const float scale = std::max(static_cast<float>(toWorld.getScale().z()), 0.01f);
        const osg::Matrixf hips = osg::computeLocalToWorld(hipPaths[0]);
        const osg::Quat facing = toWorld.getRotate();

        // As the animation has it, without what was added last time
        osg::Vec3f hip[2], knee[2], ankle[2];
        const osg::Vec3f added = mBones[Pelvis]->mOffset;
        for (int side = 0; side < 2; ++side)
        {
            const int first = side == 0 ? ThighL : ThighR;
            const osg::Matrixf thigh = mBones[first]->mClean * hips;
            const osg::Matrixf calf = mBones[first + 1]->mClean * thigh;
            const osg::Matrixf foot = mBones[first + 2]->mClean * calf;
            hip[side] = place(thigh) - added;
            knee[side] = place(calf) - added;
            ankle[side] = place(foot) - added;
        }

        // Kneeling, sitting, one leg in the air: leave that alone
        const float height = std::min(hip[0].z(), hip[1].z());
        const bool walking = mWalk > 0.f;
        const float raised = walking ? 0.75f : 0.32f;
        const bool planted = height > 10.f && ankle[0].z() < height * raised && ankle[1].z() < height * raised
            && ankle[0].z() > -height * 0.1f && ankle[1].z() > -height * 0.1f;

        const float most = height * scale * 0.30f;
        float lowest = 0.f;
        for (int side = 0; side < 2; ++side)
        {
            float lift = 0.f;
            osg::Vec3f normal(0.f, 0.f, 1.f);
            osg::Vec3f at = ankle[side] * toWorld;
            at.z() = state.mPosition.z();
            float found = 0.f;
            if (planted && ground(at, most + 12.f, found, normal))
                lift = std::clamp(found - state.mPosition.z(), -most, most) / scale;
            // Steep things under one foot are edges, not slopes
            if (normal.z() < 0.6f)
                normal.set(0.f, 0.f, 1.f);
            Leg& leg = mLegs[side];
            leg.mLift = towards(leg.mLift, lift, walking ? 19.f : 11.f, duration);
            // A foot in the air hangs as the walk has it
            if (walking)
            {
                const float down = 1.f - std::clamp((ankle[side].z() / height - 0.14f) / 0.18f, 0.f, 1.f);
                normal = normal * down + osg::Vec3f(0.f, 0.f, 1.f - down);
            }
            leg.mNormal = leg.mNormal * 0.8f + (facing.inverse() * osg::Vec3d(normal)) * 0.2f;
            leg.mNormal.normalize();
            lowest = std::min(lowest, lift);
        }
        // The hips come down until the lower foot reaches the ground
        mDrop = towards(mDrop, walking ? lowest * 0.75f : lowest, walking ? 14.f : 9.f, duration);
        const osg::Vec3f offset = (planted ? sway : osg::Vec3f()) + osg::Vec3f(0.f, 0.f, mDrop * ease);

        for (int side = 0; side < 2; ++side)
        {
            const int first = side == 0 ? ThighL : ThighR;
            const osg::Vec3f start = hip[side] + offset;
            const osg::Vec3f target = ankle[side] + osg::Vec3f(0.f, 0.f, mLegs[side].mLift * ease);
            const osg::Vec3f upper = knee[side] - hip[side];
            const osg::Vec3f lower = ankle[side] - knee[side];
            const float l1 = upper.length();
            const float l2 = lower.length();
            osg::Vec3f straight = target - start;
            const float distance = straight.length();
            if (l1 < 1.f || l2 < 1.f || distance < 1.f)
                continue;
            straight /= distance;
            const float d = std::clamp(distance, std::abs(l1 - l2) + 0.5f, (l1 + l2) * 0.9985f);

            // The knee bends the way it already does, or forward
            osg::Vec3f bend = upper - straight * (upper * straight);
            if (bend.length() < l1 * 0.02f)
                bend = osg::Vec3f(0.f, 1.f, 0.f) - straight * straight.y();
            bend.normalize();
            const float along = (l1 * l1 - l2 * l2 + d * d) / (2.f * d);
            const float out = std::sqrt(std::max(l1 * l1 - along * along, 0.f));
            const osg::Vec3f newUpper = straight * along + bend * out;
            const osg::Vec3f newLower = straight * d - newUpper;

            osg::Quat thigh;
            thigh.makeRotate(upper, newUpper);
            osg::Quat calf;
            calf.makeRotate(thigh * lower, newLower);
            osg::Quat slope;
            slope.makeRotate(osg::Vec3f(0.f, 0.f, 1.f), mLegs[side].mNormal);
            osg::Quat tilt;
            tilt.slerp(0.8f * ease, osg::Quat(), slope);

            mBones[first]->mRotate = thigh;
            mBones[first + 1]->mRotate = calf;
            mBones[first + 2]->mRotate = (thigh * calf).inverse() * tilt;
        }
        mBones[Pelvis]->mOffset = offset;
    }
}
