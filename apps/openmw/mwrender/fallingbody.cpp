#include "fallingbody.hpp"

#include <algorithm>
#include <cmath>

#include <osg/Node>
#include <osg/NodeVisitor>

namespace MWRender
{
    namespace
    {
        constexpr float sStep = 1.f / 90.f;
        constexpr float sGravity = 627.f;
        constexpr int sRounds = 10;
        // Bodies that never find rest are left alone after this long
        constexpr float sLongest = 9.f;

        using P = BodyPhysics;

        // How thick a body is at each point
        constexpr std::array<float, P::Count> sThickness
            = { 7.5f, 7.f, 7.f, 4.f, 3.5f, 7.f, 4.f, 3.5f, 8.f, 5.f, 4.5f, 3.f, 8.f, 5.f, 4.5f, 3.f };

        constexpr std::array<float, P::Count> sLightness
            = { 1.f, 0.6f, 0.6f, 1.2f, 1.5f, 0.6f, 1.2f, 1.5f, 0.5f, 0.9f, 1.1f, 1.4f, 0.5f, 0.9f, 1.1f, 1.4f };

        osg::Vec3f normalized(osg::Vec3f vector)
        {
            vector.normalize();
            return vector;
        }

        /// The rotation that carries one pair of directions to another
        osg::Quat fromTo(const osg::Vec3f& up0, const osg::Vec3f& side0, const osg::Vec3f& up1, const osg::Vec3f& side1)
        {
            const auto frame = [](const osg::Vec3f& up, const osg::Vec3f& side) {
                const osg::Vec3f z = normalized(up);
                const osg::Vec3f x = normalized(side - z * (side * z));
                const osg::Vec3f y = z ^ x;
                return osg::Matrixf(x.x(), x.y(), x.z(), 0, y.x(), y.y(), y.z(), 0, z.x(), z.y(), z.z(), 0, 0, 0, 0, 1)
                    .getRotate();
            };
            return frame(up0, side0).inverse() * frame(up1, side1);
        }

        osg::Quat follow(const osg::Quat& base, const osg::Vec3f& from, const osg::Vec3f& to)
        {
            osg::Quat rest;
            rest.makeRotate(base * from, to);
            return base * rest;
        }

        osg::Quat between(const osg::Quat& a, const osg::Quat& b, float share)
        {
            osg::Quat result;
            result.slerp(share, a, b);
            return result;
        }
    }

    void BodyPhysics::start(const std::array<osg::Vec3f, Count>& points, const osg::Vec3f& /*forward*/,
        const osg::Vec3f& velocity, const osg::Vec3f& push, float size)
    {
        mPoints = points;
        mSize = size;
        mTime = mLeft = mCalm = 0.f;
        mSettled = false;
        mTouching.fill(false);
        mStart = (points[HipL] + points[HipR]) * 0.5f;

        const float height = std::max(points[Neck].z() - std::min(points[AnkleL].z(), points[AnkleR].z()), 1.f);
        const float low = std::min(points[AnkleL].z(), points[AnkleR].z());
        for (int i = 0; i < Count; ++i)
        {
            // The push is felt most high up, so the body topples
            const float share = std::clamp((points[i].z() - low) / height, 0.f, 1.1f);
            mBefore[i] = mPoints[i] - (velocity + push * share) * sStep;
        }

        const auto distance = [&](int a, int b) { return (points[a] - points[b]).length(); };
        mLinks.clear();
        const auto rigid = [&](int a, int b) { mLinks.push_back({ a, b, distance(a, b), distance(a, b), 1.f }); };
        const auto loose = [&](int a, int b, float shortest, float longest, float stiffness) {
            mLinks.push_back({ a, b, shortest, longest, stiffness });
        };

        // The back gives a little, all else is bone
        const float back = distance(Neck, HipL) * 0.5f + distance(Neck, HipR) * 0.5f;
        for (const int hip : { HipL, HipR })
        {
            loose(Neck, hip, back * 0.84f, back * 1.01f, 0.8f);
            for (const int shoulder : { ShoulderL, ShoulderR })
                loose(shoulder, hip, distance(shoulder, hip) * 0.74f, distance(shoulder, hip) * 1.10f, 0.6f);
        }
        rigid(ShoulderL, ShoulderR);
        rigid(HipL, HipR);
        rigid(Neck, ShoulderL);
        rigid(Neck, ShoulderR);
        rigid(Neck, Head);
        for (const int shoulder : { ShoulderL, ShoulderR })
            loose(Head, shoulder, distance(Head, shoulder) * 0.72f, distance(Head, shoulder) * 1.35f, 0.7f);
        for (const int hip : { HipL, HipR })
            loose(Head, hip, back * 0.98f, 1000.f, 0.7f);

        for (const int side : { 0, 1 })
        {
            const int shoulder = side == 0 ? ShoulderL : ShoulderR;
            const int hip = side == 0 ? HipL : HipR;
            rigid(shoulder, shoulder + 1);
            rigid(shoulder + 1, shoulder + 2);
            rigid(hip, hip + 1);
            rigid(hip + 1, hip + 2);
            rigid(hip + 2, hip + 3);
            const float arm = distance(shoulder, shoulder + 1) + distance(shoulder + 1, shoulder + 2);
            const float leg = distance(hip, hip + 1) + distance(hip + 1, hip + 2);
            loose(shoulder, shoulder + 2, arm * 0.34f, arm * 0.985f, 1.f);
            loose(hip, hip + 2, leg * 0.40f, leg * 0.992f, 1.f);
            // the foot stays at an angle to the shin
            const float shin = distance(hip + 1, hip + 3);
            loose(hip + 1, hip + 3, shin * 0.93f, shin * 1.09f, 0.9f);
            // no knee reaches the chin, and no elbow the other side
            loose(shoulder, hip + 1, back * 0.62f, 1000.f, 0.7f);
            loose(Neck, hip + 1, back * 0.66f, 1000.f, 0.7f);
            const int otherShoulder = side == 0 ? ShoulderR : ShoulderL;
            loose(otherShoulder, shoulder + 1, distance(ShoulderL, ShoulderR) * 0.80f, 1000.f, 0.8f);
            loose(shoulder + 1, hip, back * 0.34f, 1000.f, 0.7f);
            loose(shoulder + 2, hip, 9.f * size, 1000.f, 0.7f);
            loose(shoulder + 2, Head, 11.f * size, 1000.f, 0.7f);
            loose(shoulder + 2, Neck, 13.f * size, 1000.f, 0.7f);
        }
        loose(KneeL, KneeR, 10.f * size, back * 1.35f, 0.8f);
        loose(AnkleL, AnkleR, 8.f * size, back * 2.1f, 0.8f);
        loose(HandL, HandR, 6.f * size, 1000.f, 0.8f);

        mMuscles.clear();
        const auto muscle = [&](int a, int b) { mMuscles.push_back({ a, b, distance(a, b), distance(a, b), 1.f }); };
        muscle(HipL, AnkleL);
        muscle(HipR, AnkleR);
        muscle(ShoulderL, HandL);
        muscle(ShoulderR, HandR);
        muscle(Neck, KneeL);
        muscle(Neck, KneeR);
        muscle(ElbowL, HipL);
        muscle(ElbowR, HipR);
        muscle(Head, HipL);
        muscle(Head, HipR);
    }

    void BodyPhysics::update(float duration, const Caster& cast)
    {
        if (mSettled)
            return;
        mLeft = std::min(mLeft + duration, 0.08f);
        while (mLeft >= sStep && !mSettled)
        {
            mLeft -= sStep;
            step(cast);
        }
    }

    void BodyPhysics::hold(const Link& link, float stiffness)
    {
        osg::Vec3f delta = mPoints[link.mB] - mPoints[link.mA];
        const float length = delta.length();
        if (length < 0.01f)
            return;
        const float wanted = std::clamp(length, link.mShortest, link.mLongest);
        if (wanted == length)
            return;
        const float a = sLightness[link.mA];
        const float b = sLightness[link.mB];
        delta *= (length - wanted) / length * stiffness / (a + b);
        mPoints[link.mA] += delta * a;
        mPoints[link.mB] -= delta * b;
    }

    void BodyPhysics::bend(int first, int middle, int last, const osg::Vec3f& way, float least)
    {
        // Knees and elbows only bend one way
        const osg::Vec3f line = mPoints[last] - mPoints[first];
        const float length2 = line.length2();
        if (length2 < 1.f)
            return;
        const float share = std::clamp(((mPoints[middle] - mPoints[first]) * line) / length2, 0.f, 1.f);
        const osg::Vec3f out = mPoints[middle] - (mPoints[first] + line * share);
        osg::Vec3f direction = way - line * ((way * line) / length2);
        if (direction.length2() < 0.04f)
            return;
        direction.normalize();
        const float wrong = least - out * direction;
        if (wrong <= 0.f)
            return;
        const osg::Vec3f move = direction * (wrong * 0.35f);
        mPoints[middle] += move;
        mPoints[first] -= move * 0.35f;
        mPoints[last] -= move * 0.35f;
    }

    void BodyPhysics::collide(const Caster& cast)
    {
        const osg::Vec3f up(0.f, 0.f, 1.f);
        for (int i = 0; i < Count; ++i)
        {
            const float thick = sThickness[i] * mSize;
            mTouching[i] = false;

            // Through nothing on the way here
            const osg::Vec3f moved = mPoints[i] - mBefore[i];
            const float far = moved.length();
            Contact contact;
            osg::Vec3f normal;
            if (far > 0.05f)
            {
                const osg::Vec3f direction = moved / far;
                if (cast(mBefore[i], mPoints[i] + direction * thick, contact))
                {
                    osg::Vec3f facing = contact.mNormal;
                    if (facing * direction > 0.f)
                        facing = -facing;
                    const float inside = thick - (mPoints[i] - contact.mPosition) * facing;
                    if (inside > 0.f)
                    {
                        mPoints[i] += facing * inside;
                        normal = facing;
                        mTouching[i] = true;
                    }
                }
            }

            // And always above the floor
            const float reach = 16.f * mSize;
            if (cast(mPoints[i] + up * reach, mPoints[i] - up * thick, contact) && contact.mNormal.z() > 0.25f)
            {
                const float inside = thick - (mPoints[i] - contact.mPosition) * contact.mNormal;
                if (inside > 0.f && inside < reach + thick)
                {
                    mPoints[i] += contact.mNormal * inside;
                    normal = contact.mNormal;
                    mTouching[i] = true;
                }
            }

            if (mTouching[i])
            {
                // No bounce, and cloth and skin drag. Steep slopes still let a body slide, stairs hold it before long.
                osg::Vec3f speed = mPoints[i] - mBefore[i];
                const float into = speed * normal;
                osg::Vec3f along = speed - normal * into;
                const bool holds = normal.z() > 0.70f;
                const float grip = holds ? 0.38f : 0.06f;
                const float still = normal.z() > 0.82f || mTime < 0.9f ? 0.03f : 0.17f;
                along *= 1.f - grip;
                if (holds && along.length2() < still * still)
                    along = osg::Vec3f();
                mBefore[i] = mPoints[i] - along - normal * std::max(into, 0.f) * 0.1f;
            }
        }
    }

    void BodyPhysics::step(const Caster& cast)
    {
        mTime += sStep;
        // Whatever still trembles after a while comes to rest
        const float loss = mTime < 2.f ? 0.994f : std::max(0.994f - (mTime - 2.f) * 0.03f, 0.90f);
        std::array<float, Count> speeds;
        for (int i = 0; i < Count; ++i)
        {
            osg::Vec3f speed = (mPoints[i] - mBefore[i]) * loss;
            // Nothing in a body moves faster than this, or thin floors would not stop it
            const float fastest = 1400.f * sStep;
            if (speed.length() > fastest)
                speed *= fastest / speed.length();
            mBefore[i] = mPoints[i];
            mPoints[i] += speed;
            mPoints[i].z() -= sGravity * sStep * sStep;
            speeds[i] = (mPoints[i] - mBefore[i]).length();
        }

        const float strength = std::clamp(1.f - mTime / 0.45f, 0.f, 1.f);
        for (int round = 0; round < sRounds; ++round)
        {
            if (strength > 0.f)
                for (const Link& link : mMuscles)
                    hold(link, 0.05f * strength);

            // Which way the body faces: across the hips and shoulders, and up the back
            const osg::Vec3f middle = (mPoints[HipL] + mPoints[HipR]) * 0.5f;
            const osg::Vec3f spine = normalized(mPoints[Neck] - middle);
            const osg::Vec3f hips = normalized(mPoints[HipR] - mPoints[HipL]);
            const osg::Vec3f shoulders = normalized(mPoints[ShoulderR] - mPoints[ShoulderL]);
            const osg::Vec3f hipsForward = normalized(spine ^ hips);
            const osg::Vec3f chestForward = normalized(spine ^ shoulders);
            bend(HipL, KneeL, AnkleL, hipsForward, 0.6f * mSize);
            bend(HipR, KneeR, AnkleR, hipsForward, 0.6f * mSize);
            bend(ShoulderL, ElbowL, HandL, -chestForward, 0.4f * mSize);
            bend(ShoulderR, ElbowR, HandR, -chestForward, 0.4f * mSize);

            // Thighs swing far to the front and hardly to the back
            for (const int hip : { HipL, HipR })
            {
                const osg::Vec3f thigh = mPoints[hip + 1] - mPoints[hip];
                const float behind = -(thigh * hipsForward) - thigh.length() * 0.35f;
                if (behind > 0.f)
                {
                    const osg::Vec3f move = hipsForward * (behind * 0.3f);
                    mPoints[hip + 1] += move;
                    mPoints[hip] -= move * 0.5f;
                }
                // toes point the way the knee does
                const osg::Vec3f shin = normalized(mPoints[hip + 2] - mPoints[hip + 1]);
                osg::Vec3f toes = hipsForward - shin * (hipsForward * shin);
                if (toes.length2() > 0.1f)
                {
                    toes.normalize();
                    const osg::Vec3f foot = mPoints[hip + 3] - mPoints[hip + 2];
                    const float wrong = foot.length() * 0.3f - foot * toes;
                    if (wrong > 0.f)
                        mPoints[hip + 3] += toes * (wrong * 0.3f);
                }
            }
            // The back does not twist like a rope
            const float twist = hips * shoulders;
            if (twist < 0.70f)
            {
                const osg::Vec3f move = (hips - shoulders * twist) * ((0.70f - twist) * 2.5f * mSize);
                mPoints[ShoulderR] += move;
                mPoints[ShoulderL] -= move;
                mPoints[HipR] -= move * 0.6f;
                mPoints[HipL] += move * 0.6f;
            }

            for (const Link& link : mLinks)
                hold(link, link.mStiffness);
        }

        // Whoever dies on a cliff does not leave for good
        const osg::Vec3f middle = (mPoints[HipL] + mPoints[HipR]) * 0.5f;
        osg::Vec3f away = middle - mStart;
        away.z() = 0.f;
        if (const float far = away.length(); far > 220.f)
        {
            const osg::Vec3f back = away * ((far - 220.f) / far);
            for (int i = 0; i < Count; ++i)
            {
                mPoints[i] -= back;
                mBefore[i] -= back;
            }
        }

        // Bones pass movement on, they do not make any: a joint may be dragged along but not flung
        float quickest = 0.f;
        for (const float speed : speeds)
            quickest = std::max(quickest, speed);
        for (int i = 0; i < Count; ++i)
        {
            const osg::Vec3f speed = mPoints[i] - mBefore[i];
            const float length = speed.length();
            const float most = std::min(speeds[i] * 1.12f + 0.12f, quickest + 0.05f);
            if (length > most)
                mBefore[i] = mPoints[i] - speed * (most / length);
        }

        collide(cast);

        float fastest = 0.f;
        for (int i = 0; i < Count; ++i)
            fastest = std::max(fastest, (mPoints[i] - mBefore[i]).length2());
        mCalm = std::sqrt(fastest) / sStep < (mTime < 3.f ? 9.f : 22.f) ? mCalm + sStep : 0.f;
        mSettled = (mCalm > 0.5f && mTime > 0.8f) || mTime > sLongest;
    }

    namespace
    {
        enum Bone
        {
            Pelvis,
            Spine,
            Spine1,
            Spine2,
            Neck,
            Head,
            ClavicleL,
            UpperArmL,
            ForearmL,
            HandL,
            ClavicleR,
            UpperArmR,
            ForearmR,
            HandR,
            ThighL,
            CalfL,
            FootL,
            ThighR,
            CalfR,
            FootR,
            BoneCount
        };

        struct BoneInfo
        {
            std::string_view mName;
            int mParent;
        };

        constexpr std::array<BoneInfo, BoneCount> sBody = { {
            { "bip01 pelvis", -1 },
            { "bip01 spine", Pelvis },
            { "bip01 spine1", Spine },
            { "bip01 spine2", Spine1 },
            { "bip01 neck", Spine2 },
            { "bip01 head", Neck },
            { "bip01 l clavicle", Neck },
            { "bip01 l upperarm", ClavicleL },
            { "bip01 l forearm", UpperArmL },
            { "bip01 l hand", ForearmL },
            { "bip01 r clavicle", Neck },
            { "bip01 r upperarm", ClavicleR },
            { "bip01 r forearm", UpperArmR },
            { "bip01 r hand", ForearmR },
            { "bip01 l thigh", Pelvis },
            { "bip01 l calf", ThighL },
            { "bip01 l foot", CalfL },
            { "bip01 r thigh", Pelvis },
            { "bip01 r calf", ThighR },
            { "bip01 r foot", CalfR },
        } };
    }

    class BodyFall::BoneCallback : public osg::Callback
    {
    public:
        explicit BoneCallback(osg::Node* root)
            : mRoot(root)
        {
        }

        bool run(osg::Object* object, osg::Object* data) override
        {
            osg::MatrixTransform* const node = object->asNode()->asTransform()->asMatrixTransform();
            if (mActive)
            {
                osg::Matrixd parent;
                if (node->getNumParents() > 0)
                {
                    const osg::NodePathList paths = node->getParent(0)->getParentalNodePaths(mRoot);
                    if (!paths.empty())
                        parent = osg::computeLocalToWorld(paths[0]);
                }
                const osg::Matrixd wanted
                    = osg::Matrixd::rotate(osg::Quat(mPose.mRotate)) * osg::Matrixd::translate(mPose.mPosition);
                node->setMatrix(wanted * osg::Matrixd::inverse(parent));
            }
            return traverse(object, data);
        }

        osg::Node* mRoot;
        Pose mPose;
        bool mActive = false;
    };

    BodyFall::BodyFall() = default;
    BodyFall::~BodyFall() = default;

    osg::Matrixf BodyFall::getToWorld() const
    {
        const osg::NodePathList paths = mRoot->getParentalNodePaths();
        return paths.empty() ? osg::Matrixf() : osg::Matrixf(osg::computeLocalToWorld(paths[0]));
    }

    void BodyFall::attach(osg::Node* root, const Finder& find, const Adder& add)
    {
        static_assert(sBones == BoneCount);
        mComplete = true;
        for (int i = 0; i < BoneCount; ++i)
        {
            osg::MatrixTransform* const node = find(sBody[i].mName);
            if (node == nullptr)
            {
                mComplete = false;
                mFalling = false;
                return;
            }
            if (mCallbacks[i] == nullptr || node != mNodes[i] || root != mRoot)
                mCallbacks[i] = new BoneCallback(root);
            mNodes[i] = node;
        }
        mRoot = root;
        for (int i = 0; i < BoneCount; ++i)
        {
            mCallbacks[i]->mActive = mFalling;
            add(mNodes[i], mCallbacks[i]);
        }
    }

    void BodyFall::stop()
    {
        mFalling = false;
        for (const osg::ref_ptr<BoneCallback>& callback : mCallbacks)
            if (callback != nullptr)
                callback->mActive = false;
    }

    bool BodyFall::start(const osg::Vec3f& velocity, const osg::Vec3f& push)
    {
        if (!mComplete || mRoot == nullptr)
            return false;
        const osg::Matrixf toWorld = getToWorld();
        const float scale = static_cast<float>(toWorld.getScale().z());

        for (int i = 0; i < BoneCount; ++i)
        {
            const osg::NodePathList paths = mNodes[i]->getParentalNodePaths(mRoot);
            if (paths.empty())
                return false;
            const osg::Matrixd bone = osg::computeLocalToWorld(paths[0]);
            mStart[i].mPosition = bone.getTrans();
            mStart[i].mRotate = bone.getRotate();
        }

        // Where joints are, seen from the root. Heads and toes reach further than their bones begin.
        const auto at = [&](int bone) { return mStart[bone].mPosition; };
        mStartPoints[P::Neck] = at(Neck);
        const osg::Vec3f crown = at(Head) - at(Neck);
        mStartPoints[P::Head] = at(Head) + normalized(crown) * 7.f;
        mStartPoints[P::ShoulderL] = at(UpperArmL);
        mStartPoints[P::ElbowL] = at(ForearmL);
        mStartPoints[P::HandL] = at(HandL) + (at(HandL) - at(ForearmL)) * 0.2f;
        mStartPoints[P::ShoulderR] = at(UpperArmR);
        mStartPoints[P::ElbowR] = at(ForearmR);
        mStartPoints[P::HandR] = at(HandR) + (at(HandR) - at(ForearmR)) * 0.2f;
        mStartPoints[P::HipL] = at(ThighL);
        mStartPoints[P::KneeL] = at(CalfL);
        mStartPoints[P::AnkleL] = at(FootL);
        mStartPoints[P::HipR] = at(ThighR);
        mStartPoints[P::KneeR] = at(CalfR);
        mStartPoints[P::AnkleR] = at(FootR);
        const osg::Vec3f across = at(ThighR) - at(ThighL);
        const osg::Vec3f spine = at(Neck) - (at(ThighL) + at(ThighR)) * 0.5f;
        if (across.length() < 1.f || spine.length() < 5.f)
            return false;
        const osg::Vec3f forward = normalized(spine ^ across);
        for (const bool left : { true, false })
        {
            const osg::Vec3f ankle = at(left ? FootL : FootR);
            const osg::Vec3f shin = normalized(ankle - at(left ? CalfL : CalfR));
            const osg::Vec3f toes = normalized(forward - shin * (forward * shin) * 0.7f);
            mStartPoints[left ? P::ToeL : P::ToeR] = ankle + toes * 11.f;
        }

        std::array<osg::Vec3f, P::Count> points;
        for (int i = 0; i < P::Count; ++i)
            points[i] = mStartPoints[i] * toWorld;
        mPhysics.start(points, osg::Vec3f(), velocity, push, scale);
        mFalling = true;
        for (int i = 0; i < BoneCount; ++i)
        {
            mCallbacks[i]->mPose = mStart[i];
            mCallbacks[i]->mActive = true;
        }
        return true;
    }

    void BodyFall::update(float duration, const BodyPhysics::Caster& cast)
    {
        if (!mFalling)
            return;
        mPhysics.update(duration, cast);

        // The place of the actor may still change after the body lies still, so this is done every time
        const osg::Matrixf fromWorld = osg::Matrixf::inverse(getToWorld());
        std::array<osg::Vec3f, P::Count> now;
        for (int i = 0; i < P::Count; ++i)
            now[i] = mPhysics.getPoints()[i] * fromWorld;
        const std::array<osg::Vec3f, P::Count>& was = mStartPoints;

        const auto middle = [](const std::array<osg::Vec3f, P::Count>& p) { return (p[P::HipL] + p[P::HipR]) * 0.5f; };
        const osg::Vec3f spine0 = was[P::Neck] - middle(was);
        const osg::Vec3f spine1 = now[P::Neck] - middle(now);
        const osg::Quat hips = fromTo(spine0, was[P::HipR] - was[P::HipL], spine1, now[P::HipR] - now[P::HipL]);
        const osg::Quat chest
            = fromTo(spine0, was[P::ShoulderR] - was[P::ShoulderL], spine1, now[P::ShoulderR] - now[P::ShoulderL]);

        std::array<osg::Quat, BoneCount> turned;
        turned[Pelvis] = hips;
        turned[Spine] = between(hips, chest, 0.25f);
        turned[Spine1] = between(hips, chest, 0.55f);
        turned[Spine2] = between(hips, chest, 0.85f);
        const osg::Quat head = follow(chest, was[P::Head] - was[P::Neck], now[P::Head] - now[P::Neck]);
        turned[Neck] = between(chest, head, 0.5f);
        turned[Head] = head;
        const auto limb = [&](int clavicle, int first, const osg::Quat& base, int point) {
            if (clavicle >= 0)
                turned[clavicle] = base;
            turned[first] = follow(base, was[point + 1] - was[point], now[point + 1] - now[point]);
            turned[first + 1] = follow(turned[first], was[point + 2] - was[point + 1], now[point + 2] - now[point + 1]);
            turned[first + 2] = turned[first + 1];
        };
        limb(ClavicleL, UpperArmL, chest, P::ShoulderL);
        limb(ClavicleR, UpperArmR, chest, P::ShoulderR);
        limb(-1, ThighL, hips, P::HipL);
        limb(-1, ThighR, hips, P::HipR);
        turned[FootL] = follow(turned[CalfL], was[P::ToeL] - was[P::AnkleL], now[P::ToeL] - now[P::AnkleL]);
        turned[FootR] = follow(turned[CalfR], was[P::ToeR] - was[P::AnkleR], now[P::ToeR] - now[P::AnkleR]);

        std::array<osg::Vec3f, BoneCount> places;
        for (int i = 0; i < BoneCount; ++i)
        {
            if (i == Pelvis)
                places[i] = middle(now) + turned[i] * osg::Vec3f(mStart[i].mPosition - middle(was));
            else
            {
                const int parent = sBody[i].mParent;
                places[i] = places[parent] + turned[parent] * osg::Vec3f(mStart[i].mPosition - mStart[parent].mPosition);
            }
            mCallbacks[i]->mPose.mRotate = mStart[i].mRotate * turned[i];
            mCallbacks[i]->mPose.mPosition = places[i];
        }
    }
}
