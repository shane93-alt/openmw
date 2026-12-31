#include "ridewaves.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

#include <osg/ComputeBoundsVisitor>

#include <components/misc/strings/algorithm.hpp>
#include <components/misc/strings/lower.hpp>

#include "../mwworld/class.hpp"
#include "../mwworld/ptr.hpp"

#include "animation.hpp"
#include "objects.hpp"
#include "vismask.hpp"

namespace MWRender
{
    namespace
    {
        constexpr float sFar = 7000.f;

        float towards(float from, float to, float rate, float duration)
        {
            return from + (to - from) * (1.f - std::exp(-rate * duration));
        }
    }

    bool isBoat(std::string_view model)
    {
        const std::size_t slash = model.find_last_of("/\\");
        const std::string_view name = slash == std::string_view::npos ? model : model.substr(slash + 1);
        constexpr std::array<std::string_view, 6> names{ "ex_de_ship.nif", "ex_gondola_01.nif", "ex_de_rowboat.nif",
            "ex_longboat.nif", "ex_longboat01.nif", "ex_longboat02.nif" };
        return std::any_of(names.begin(), names.end(),
            [&](std::string_view boat) { return Misc::StringUtils::ciEqual(boat, name); });
    }

    bool isAboard(const osg::BoundingBoxf& box, const osg::Vec3f& away)
    {
        if (away.z() < box._min.z() - 10.f || away.z() > box._max.z() + 40.f)
            return false;
        // The outline of a hull is rounder than a box
        const float x = std::abs(away.x() - box.center().x()) / ((box._max.x() - box._min.x()) * 0.5f);
        const float y = std::abs(away.y() - box.center().y()) / ((box._max.y() - box._min.y()) * 0.5f);
        return x * x * x + y * y * y < 0.95f;
    }

    void RideWaves::Motion::follow(float target, float frequency, float damping, float duration)
    {
        // In small steps, or a slow frame would throw a boat into the air
        const int steps = std::clamp(static_cast<int>(std::ceil(duration * 90.f)), 1, 12);
        const float step = duration / steps;
        for (int i = 0; i < steps; ++i)
        {
            mSpeed += ((target - mValue) * frequency * frequency - mSpeed * 2.f * damping * frequency) * step;
            mValue += mSpeed * step;
        }
    }

    RideWaves::~RideWaves()
    {
        clear();
    }

    void RideWaves::refresh(Rider& rider)
    {
        const osg::Vec3f place = rider.mNode->getPosition();
        const osg::Quat facing = rider.mNode->getAttitude();
        // Whoever moved it since then knows better where it belongs
        if (!rider.mPut || place != rider.mPutPlace)
            rider.mPlace = place;
        if (!rider.mPut || facing != rider.mPutFacing)
            rider.mFacing = facing;
    }

    void RideWaves::release(Rider& rider)
    {
        refresh(rider);
        if (rider.mPut)
        {
            rider.mNode->setPosition(rider.mPlace);
            rider.mNode->setAttitude(rider.mFacing);
        }
        rider.mPut = false;
    }

    void RideWaves::clear()
    {
        for (auto& [node, rider] : mRiders)
            release(rider);
        mRiders.clear();
        mBoats.clear();
        mLook = 0.f;
    }

    void RideWaves::look(const osg::Vec3f& viewer, const Objects& objects, const MWWorld::Ptr& player)
    {
        for (auto& [node, boat] : mBoats)
            boat.mSeen = false;
        for (auto& [node, rider] : mRiders)
            rider.mAboard = false;

        objects.forEach([&](Animation& animation) {
            const MWWorld::Ptr ptr = animation.getPtr();
            if (ptr.isEmpty() || ptr.getClass().isActor())
                return;
            const ESM::RefId& id = ptr.getCellRef().getRefId();
            auto kind = mKinds.find(id);
            if (kind == mKinds.end())
                kind = mKinds.emplace(id, isBoat(ptr.getClass().getModel(ptr).value())).first;
            if (!kind->second)
                return;
            Transform* const node = ptr.getRefData().getBaseNode();
            if (node == nullptr || node->getNumParents() == 0)
                return;
            const osg::Vec3f place = ptr.getRefData().getPosition().asVec3();
            if ((place - viewer).length2() > sFar * sFar)
                return;
            Boat& boat = mBoats[node];
            boat.mSeen = true;
            boat.mPlace = place;
            if (boat.mNode != nullptr)
                return;

            boat.mNode = node;
            const auto known = mRiders.find(node);
            boat.mFacing = known != mRiders.end() && known->second.mPut ? known->second.mFacing : node->getAttitude();
            osg::ComputeBoundsVisitor bounds;
            bounds.setTraversalMask(~(Mask_ParticleSystem | Mask_Effect | Mask_UpdateVisitor));
            for (unsigned int i = 0; i < node->getNumChildren(); ++i)
                node->getChild(i)->accept(bounds);
            const osg::BoundingBox& box = bounds.getBoundingBox();
            const float scale = ptr.getCellRef().getScale();
            boat.mBox = osg::BoundingBoxf(box._min * scale, box._max * scale);
            boat.mLong = boat.mBox._max.y() - boat.mBox._min.y() > boat.mBox._max.x() - boat.mBox._min.x();
            boat.mPhase = std::fmod(std::abs(place.x() * 0.013f + place.y() * 0.007f), 6.2832f);
        });

        std::erase_if(mBoats, [](const auto& boat) { return !boat.second.mSeen; });
        if (mBoats.empty())
            return;

        const auto board = [&](const MWWorld::Ptr& ptr) {
            if (ptr.isEmpty() || !ptr.isInCell())
                return;
            Transform* const node = ptr.getRefData().getBaseNode();
            if (node == nullptr || node->getNumParents() == 0)
                return;
            const osg::Vec3f place = ptr.getRefData().getPosition().asVec3();
            for (auto& [key, boat] : mBoats)
            {
                float share = 1.f;
                if (key != node)
                {
                    osg::Vec3f away = place - boat.mPlace;
                    away = boat.mFacing.inverse() * away;
                    const osg::BoundingBoxf& box = boat.mBox;
                    if (!isAboard(box, away))
                        continue;
                    const std::string name = Misc::StringUtils::lowerCase(ptr.getCellRef().getRefId().toDebugString());
                    // The quay stays where it is, and one end of a plank lies on it
                    if (name.find("dock") != std::string::npos || name.find("terrain") != std::string::npos
                        || name.find("flora") != std::string::npos)
                        continue;
                    if (name.find("plank") != std::string::npos)
                        share = 0.5f;
                }
                Rider& rider = mRiders[node];
                if (rider.mNode == nullptr)
                {
                    rider.mNode = node;
                    rider.mShare = key == node || !ptr.getClass().isActor() ? share : 0.f;
                }
                rider.mBoat = boat.mNode.get();
                rider.mMost = share;
                rider.mAboard = true;
                break;
            }
        };
        objects.forEach([&](Animation& animation) { board(animation.getPtr()); });
        board(player);
    }

    void RideWaves::update(float duration, double time, const osg::Vec3f& viewer, const Objects& objects,
        const MWWorld::Ptr& player, float level, float rough, const Sea& surface, const Sea& sea, const Ground& ground)
    {
        if (rough <= 0.f)
        {
            if (!mRiders.empty() || !mBoats.empty())
                clear();
            return;
        }
        duration = std::min(duration, 0.2f);

        mLook -= duration;
        // While the player walks on board there is no waiting
        if (mLook <= 0.f)
        {
            mLook = mBoats.empty() ? 1.f : 0.12f;
            look(viewer, objects, player);
        }
        if (mBoats.empty() && mRiders.empty())
            return;

        for (auto& [node, boat] : mBoats)
        {
            const osg::BoundingBoxf& box = boat.mBox;
            const osg::Vec3f half = (box._max - box._min) * 0.5f;
            const float length = std::max(half.x(), half.y());
            const float width = std::min(half.x(), half.y());
            const osg::Vec3f along = boat.mFacing * (boat.mLong ? osg::Vec3f(0, 1, 0) : osg::Vec3f(1, 0, 0));
            const osg::Vec3f across = boat.mFacing * (boat.mLong ? osg::Vec3f(1, 0, 0) : osg::Vec3f(0, 1, 0));
            osg::Vec3f middle = boat.mPlace + boat.mFacing * osg::Vec3f(box.center().x(), box.center().y(), 0.f);
            middle.z() = level;
            boat.mPivot = middle;

            // Those that lie on the bottom, or on land, stay there
            const float draught = level - (boat.mPlace.z() + box._min.z());
            const float depth = level - ground(middle);
            const float afloat = draught < 1.f || boat.mPlace.z() + box._max.z() < level
                ? 0.f
                : std::clamp((depth - draught) / 30.f + 0.4f, 0.f, 1.f) * (depth > 25.f ? 1.f : 0.f);

            const float reach = 0.62f;
            const float bow = sea(middle + along * (length * reach));
            const float stern = sea(middle - along * (length * reach));
            const float left = sea(middle - across * (width * reach));
            const float right = sea(middle + across * (width * reach));
            const float mean = (surface(middle + along * (length * 0.5f)) + surface(middle - along * (length * 0.5f))
                                   + 2.f * surface(middle))
                / 4.f;

            // Water is never quite still, and a boat always finds something to rock about
            const bool large = length > 600.f;
            const float t = static_cast<float>(std::fmod(time, 10000.0)) + boat.mPhase * 7.f;
            const float restless = (large ? 0.0035f : 0.012f) * (0.55f + std::min(rough / 24.f, 2.f));
            const float idleRoll
                = (std::sin(t * (large ? 0.83f : 1.43f)) + 0.6f * std::sin(t * (large ? 0.51f : 0.89f) + 1.7f)) * restless;
            const float idlePitch
                = (std::sin(t * (large ? 0.61f : 1.07f) + 0.8f) + 0.5f * std::sin(t * 0.37f + 2.9f)) * restless * 0.4f;
            const float idleHeave = (std::sin(t * 0.72f + 0.3f) + 0.5f * std::sin(t * 1.13f + 1.f)) * restless * 130.f;

            const float mostRoll = large ? 0.055f : 0.16f;
            const float mostPitch = large ? 0.03f : 0.12f;
            // More than the sheltered water around a quay would do by itself, or nobody would notice
            const float lively = 1.35f;
            const float pitch = std::clamp(std::atan2(bow - stern, 2.f * length * reach) * lively + idlePitch,
                                    -mostPitch, mostPitch)
                * afloat;
            const float roll = std::clamp(std::atan2(right - left, 2.f * width * reach) * lively + idleRoll, -mostRoll,
                                   mostRoll)
                * afloat;
            const float heave = std::clamp(mean + idleHeave, -rough * 1.3f, rough * 1.3f) * afloat;

            boat.mHeave.follow(heave, large ? 3.6f : 6.5f, 0.85f, duration);
            boat.mPitch.follow(pitch, large ? 1.5f : 2.8f, 0.5f, duration);
            boat.mRoll.follow(roll, large ? 1.3f : 2.5f, 0.3f, duration);

            // The bow goes up around the axis across the boat, the side to the right up around the one along it
            boat.mTurn = osg::Quat(boat.mPitch.mValue, along ^ osg::Vec3f(0, 0, 1))
                * osg::Quat(boat.mRoll.mValue, across ^ osg::Vec3f(0, 0, 1));
            boat.mShift.set(0.f, 0.f, boat.mHeave.mValue);
        }

        for (auto iter = mRiders.begin(); iter != mRiders.end();)
        {
            Rider& rider = iter->second;
            const auto boat = mBoats.find(rider.mBoat);
            if (rider.mNode->getNumParents() == 0)
            {
                iter = mRiders.erase(iter);
                continue;
            }
            const bool aboard = rider.mAboard && boat != mBoats.end();
            rider.mShare = towards(rider.mShare, aboard ? rider.mMost : 0.f, 6.f, duration);
            if (boat == mBoats.end() || (!aboard && rider.mShare < 0.01f))
            {
                release(rider);
                iter = mRiders.erase(iter);
                continue;
            }

            refresh(rider);
            osg::Quat turn;
            turn.slerp(rider.mShare, osg::Quat(), boat->second.mTurn);
            const osg::Vec3f& pivot = boat->second.mPivot;
            rider.mPutPlace = pivot + turn * (rider.mPlace - pivot) + boat->second.mShift * rider.mShare;
            rider.mPutFacing = rider.mFacing * turn;
            rider.mNode->setPosition(rider.mPutPlace);
            rider.mNode->setAttitude(rider.mPutFacing);
            // Rounded the way the node keeps it, to know it again
            rider.mPutPlace = rider.mNode->getPosition();
            rider.mPutFacing = rider.mNode->getAttitude();
            rider.mPut = true;
            ++iter;
        }
    }
}
