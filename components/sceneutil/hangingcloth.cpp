#include "hangingcloth.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace SceneUtil
{
    namespace
    {
        constexpr float sPi = 3.14159265f;
        constexpr float sStep = 1.f / 60.f;
        // a little under the real thing, so that heavy cloth does not look like chain
        constexpr float sGravity = 520.f;
        constexpr float sKeep = 0.955f;

        float smooth(float low, float high, float value)
        {
            const float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
            return t * t * (3.f - 2.f * t);
        }

        osg::Vec3f nearestOn(const osg::Vec3f& a, const osg::Vec3f& b, const osg::Vec3f& point)
        {
            const osg::Vec3f along = b - a;
            const float t = std::clamp(((point - a) * along) / std::max(along.length2(), 1e-6f), 0.f, 1.f);
            return a + along * t;
        }

        // thighs and shins
        std::array<std::pair<osg::Vec3f, osg::Vec3f>, 4> bonesOf(const std::array<HangingCloth::Leg, 2>& legs)
        {
            return { std::pair{ legs[0].mHip, legs[0].mKnee }, std::pair{ legs[0].mKnee, legs[0].mAnkle },
                std::pair{ legs[1].mHip, legs[1].mKnee }, std::pair{ legs[1].mKnee, legs[1].mAnkle } };
        }
    }

    namespace
    {
        osg::Vec3f sWind;
    }

    void setClothWind(const osg::Vec3f& wind)
    {
        sWind = wind;
    }

    osg::Vec3f getClothWind(const osg::Vec3f& place, double time)
    {
        if (sWind.length2() <= 0.f)
            return osg::Vec3f();
        // Gusts travel with the wind and never come twice the same way
        const float t = static_cast<float>(std::fmod(time, 20000.0));
        const float along = (place.x() * 0.53f - place.y() * 0.848f) / 700.f;
        const float gust = 0.52f + 0.30f * std::sin(t * 0.83f - along) + 0.18f * std::sin(t * 1.9f - along * 2.3f + 1.7f)
            + 0.12f * std::sin(t * 4.7f - along * 4.1f + place.x() * 0.011f);
        const float turn = 0.35f * std::sin(t * 0.47f + place.y() / 900.f) + 0.2f * std::sin(t * 1.31f + place.x() / 400.f);
        const osg::Vec3f side(-sWind.y(), sWind.x(), 0.f);
        return (sWind + side * turn + osg::Vec3f(0, 0, sWind.length() * 0.12f * std::sin(t * 2.3f + place.x() * 0.02f)))
            * std::max(gust, 0.05f);
    }

    osg::Vec3f HangingCloth::slope(const Net& net, int around, int down)
    {
        const osg::Vec3f side = net[at(around + 1, down)] - net[at(around - 1, down)];
        const osg::Vec3f fall = net[at(around, std::min(down + 1, sDown - 1))] - net[at(around, std::max(down - 1, 0))];
        osg::Vec3f normal = side ^ fall;
        normal.normalize();
        return normal;
    }

    std::unique_ptr<HangingCloth> HangingCloth::create(const osg::Vec3Array& positions, const std::array<Leg, 2>& legs)
    {
        const osg::Vec3f hips = (legs[0].mHip + legs[1].mHip) * 0.5f;
        const osg::Vec3f knees = (legs[0].mKnee + legs[1].mKnee) * 0.5f;
        osg::Vec3f up = hips - knees;
        const float thigh = up.normalize();
        osg::Vec3f right = legs[1].mHip - legs[0].mHip;
        right -= up * (right * up);
        const float apart = right.normalize();
        if (thigh < 1.f || apart < 0.5f)
            return nullptr;
        const osg::Vec3f front = up ^ right;

        // Trousers have nothing between the knees, in front or behind. A skirt does.
        int between[2] = { 0, 0 };
        float lowest = 0.f;
        osg::Vec2f sum;
        int count = 0;
        for (const osg::Vec3f& position : positions)
        {
            const osg::Vec3f p = position - knees;
            const float height = p * up;
            lowest = std::min(lowest, height);
            if (height > thigh * 0.8f)
                continue;
            sum += osg::Vec2f(p * right, p * front);
            ++count;
            if (std::abs(height) < thigh * 0.35f && std::abs(p * right) < apart * 0.22f)
                ++between[p * front > 0.f ? 0 : 1];
        }
        if (between[0] < 3 || between[1] < 3 || lowest > -thigh * 0.15f)
            return nullptr;
        const osg::Vec2f center = sum / static_cast<float>(count);

        auto cloth = std::unique_ptr<HangingCloth>(new HangingCloth);
        cloth->mLegLength = thigh;
        const float top = thigh * 0.98f;
        const float bottom = lowest;

        // Around in steps, down in steps, and how far out
        const auto place = [&](const osg::Vec3f& position) {
            const osg::Vec3f p = position - knees;
            const float x = p * right - center.x();
            const float y = p * front - center.y();
            return osg::Vec3f((std::atan2(y, x) / (2.f * sPi) + 0.5f) * sAround,
                (top - p * up) / (top - bottom) * (sDown - 1), std::sqrt(x * x + y * y));
        };

        std::vector<std::pair<unsigned, osg::Vec3f>> places;
        for (unsigned i = 0; i < positions.size(); ++i)
        {
            const osg::Vec3f spot = place(positions[i]);
            if (spot.y() > -1.5f)
                places.emplace_back(i, spot);
            if (spot.y() <= 0.f)
                continue;
            Follower follower;
            follower.mVertex = i;
            const int a = static_cast<int>(std::floor(spot.x()));
            const int d = std::clamp(static_cast<int>(std::floor(spot.y())), 0, sDown - 2);
            const float u = spot.x() - a;
            const float v = std::clamp(spot.y() - d, 0.f, 1.f);
            follower.mPoints = { at(a, d), at(a + 1, d), at(a, d + 1), at(a + 1, d + 1) };
            follower.mWeights = { (1.f - u) * (1.f - v), u * (1.f - v), (1.f - u) * v, u * v };
            follower.mFree = smooth(0.f, 2.2f, spot.y());
            cloth->mFollowers.push_back(follower);
        }
        if (cloth->mFollowers.size() < 24)
            return nullptr;

        Net rest;
        for (int d = 0; d < sDown; ++d)
        {
            for (int a = 0; a < sAround; ++a)
            {
                std::array<std::pair<float, unsigned>, sNear> best;
                best.fill({ std::numeric_limits<float>::max(), 0u });
                for (const auto& [vertex, spot] : places)
                {
                    float turn = std::abs(spot.x() - a);
                    turn = std::min(turn, sAround - turn);
                    const float drop = spot.y() - d;
                    // the outermost layer counts
                    const float distance = turn * turn + drop * drop - spot.z() / thigh * 0.02f;
                    if (distance < best.back().first)
                    {
                        best.back() = { distance, vertex };
                        std::sort(best.begin(), best.end());
                    }
                }
                const int point = at(a, d);
                float total = 0.f;
                for (int i = 0; i < sNear; ++i)
                {
                    if (best[i].first > 9.f)
                        return nullptr;
                    cloth->mAnchors[point][i] = best[i].second;
                    cloth->mAnchorWeights[point][i] = 1.f / (0.02f + std::max(best[i].first, 0.f));
                    total += cloth->mAnchorWeights[point][i];
                }
                rest[point] = osg::Vec3f();
                for (int i = 0; i < sNear; ++i)
                {
                    cloth->mAnchorWeights[point][i] /= total;
                    rest[point] += positions[cloth->mAnchors[point][i]] * cloth->mAnchorWeights[point][i];
                }
            }
        }

        const auto bones = bonesOf(legs);
        const float thick[4] = { thigh * 0.24f, thigh * 0.17f, thigh * 0.24f, thigh * 0.17f };
        for (int d = 0; d < sDown; ++d)
        {
            for (int a = 0; a < sAround; ++a)
            {
                const int point = at(a, d);
                cloth->mLengthDown[point] = d > 0 ? (rest[point] - rest[at(a, d - 1)]).length() : 0.f;
                cloth->mLengthAround[point] = (rest[at(a + 1, d)] - rest[point]).length();
                float nearest = std::numeric_limits<float>::max();
                for (const auto& [from, to] : bones)
                    nearest = std::min(nearest, (rest[point] - nearestOn(from, to, rest[point])).length());
                cloth->mFarthest[point] = nearest * 1.25f + thigh * (0.06f + 0.30f * d / (sDown - 1));
                for (int i = 0; i < 4; ++i)
                    cloth->mRoom[point][i] = std::min(thick[i],
                        (rest[point] - nearestOn(bones[i].first, bones[i].second, rest[point])).length() * 0.92f);
            }
        }
        return cloth;
    }

    void HangingCloth::update(osg::Vec3Array& positions, osg::Vec3Array* normals, const osg::Matrixf& toWorld,
        const std::array<Leg, 2>& legs, double time)
    {
        Net wanted;
        for (int point = 0; point < sPoints; ++point)
        {
            osg::Vec3f sum;
            for (int i = 0; i < sNear; ++i)
                sum += positions[mAnchors[point][i]] * mAnchorWeights[point][i];
            wanted[point] = toWorld.preMult(sum);
        }

        std::array<Leg, 2> world;
        for (int i = 0; i < 2; ++i)
            world[i] = Leg{ toWorld.preMult(legs[i].mHip), toWorld.preMult(legs[i].mKnee), toWorld.preMult(legs[i].mAnkle) };
        const float size = osg::Matrixf::transform3x3(osg::Vec3f(0, 0, 1), toWorld).length();
        const float reach = mLegLength * size;

        const double passed = time - mLastTime;
        const bool jumped = mLastTime < 0.0 || passed < 0.0 || passed > 0.25
            || (wanted[0] - mNow[0]).length2() > reach * reach * 4.f;
        if (jumped)
        {
            mNow = wanted;
            mBefore = wanted;
        }
        mLastTime = time;

        // A robe is heavy and full of legs: wind presses it against them and lifts the lee side a little, no more
        osg::Vec3f wind = getClothWind(wanted[0], time) * 0.42f;
        if (const float strength = wind.length(); strength > 170.f)
            wind *= 170.f / strength;
        wind *= size * sStep * sStep;
        const int steps = jumped ? 12 : std::clamp(static_cast<int>(std::lround(passed / sStep)), 0, 4);
        const auto bones = bonesOf(world);
        for (int step = 0; step < steps; ++step)
        {
            for (int d = 0; d < sDown; ++d)
            {
                // held at the waist, free at the hem
                const float t = static_cast<float>(d) / (sDown - 1);
                const float hold = d == 0 ? 1.f : 0.42f * (1.f - t) * (1.f - t) + 0.012f;
                for (int a = 0; a < sAround; ++a)
                {
                    const int point = at(a, d);
                    osg::Vec3f speed = (mNow[point] - mBefore[point]) * sKeep;
                    const float fastest = reach * 0.25f;
                    if (const float length = speed.length(); length > fastest)
                        speed *= fastest / length;
                    mBefore[point] = mNow[point];
                    const osg::Vec3f facing = slope(mBefore, a, d);
                    mNow[point] += speed + (facing * (wind * facing)) * 0.8f + wind * 0.2f
                        + osg::Vec3f(0, 0, -sGravity * size * sStep * sStep);
                    mNow[point] = mNow[point] * (1.f - hold) + wanted[point] * hold;
                }
            }
            for (int round = 0; round < 4; ++round)
            {
                for (int d = 1; d < sDown; ++d)
                {
                    for (int a = 0; a < sAround; ++a)
                    {
                        // threads down do not stretch. The upper end is the stronger one.
                        const int point = at(a, d);
                        const int above = at(a, d - 1);
                        const osg::Vec3f down = mNow[point] - mNow[above];
                        const float length = down.length();
                        const float most = mLengthDown[point] * size * 1.02f;
                        const float least = most * 0.84f;
                        if (length > most || (length < least && length > 1e-4f))
                        {
                            const osg::Vec3f wrong = down * ((length - std::clamp(length, least, most)) / length);
                            mNow[point] -= wrong * (d == 1 ? 1.f : 0.72f);
                            if (d > 1)
                                mNow[above] += wrong * 0.28f;
                        }
                    }
                    for (int a = 0; a < sAround; ++a)
                    {
                        // threads around may fold, but not stretch
                        const int point = at(a, d);
                        const int next = at(a + 1, d);
                        const osg::Vec3f side = mNow[next] - mNow[point];
                        const float length = side.length();
                        const float most = mLengthAround[point] * size * 1.06f;
                        const float least = mLengthAround[point] * size * 0.62f;
                        if (length > most || (length < least && length > 1e-4f))
                        {
                            const osg::Vec3f wrong = side * ((length - std::clamp(length, least, most)) / length * 0.5f);
                            mNow[point] += wrong;
                            mNow[next] -= wrong;
                        }
                    }
                    for (int a = 0; a < sAround; ++a)
                    {
                        const int point = at(a, d);
                        for (int i = 0; i < 4; ++i)
                        {
                            const osg::Vec3f inside = nearestOn(bones[i].first, bones[i].second, mNow[point]);
                            osg::Vec3f out = mNow[point] - inside;
                            const float room = mRoom[point][i] * size;
                            if (const float length = out.length(); length < room && length > 1e-4f)
                                mNow[point] = inside + out * (room / length);
                        }
                        // and never further off the legs than such a garment can be
                        osg::Vec3f nearest;
                        float shortest = std::numeric_limits<float>::max();
                        for (const auto& [from, to] : bones)
                        {
                            const osg::Vec3f inside = nearestOn(from, to, mNow[point]);
                            if (const float length = (mNow[point] - inside).length(); length < shortest)
                            {
                                shortest = length;
                                nearest = inside;
                            }
                        }
                        const float most = mFarthest[point] * size;
                        if (shortest > most)
                            mNow[point] = nearest + (mNow[point] - nearest) * (most / shortest);
                    }
                }
            }
        }

        const osg::Matrixf back = osg::Matrixf::inverse(toWorld);
        Net moved;
        Net turned;
        Net outside;
        const float farthest = reach * 1.2f;
        for (int point = 0; point < sPoints; ++point)
        {
            osg::Vec3f way = mNow[point] - wanted[point];
            if (const float length = way.length(); !(length < farthest))
                way = std::isfinite(length) ? way * (farthest / length) : osg::Vec3f();
            moved[point] = osg::Matrixf::transform3x3(way, back);
        }
        if (!std::isfinite(mNow[0].x() + mNow[sPoints - 1].z()))
            mLastTime = -1.0;
        for (int d = 0; normals && d < sDown; ++d)
            for (int a = 0; a < sAround; ++a)
                {
                    const osg::Vec3f before = slope(wanted, a, d);
                    turned[at(a, d)] = osg::Matrixf::transform3x3(slope(mNow, a, d) - before, back) * size;
                    outside[at(a, d)] = osg::Matrixf::transform3x3(before, back);
                }

        for (const Follower& follower : mFollowers)
        {
            osg::Vec3f way;
            osg::Vec3f turn;
            for (int i = 0; i < 4; ++i)
            {
                way += moved[follower.mPoints[i]] * follower.mWeights[i];
                if (normals)
                    turn += turned[follower.mPoints[i]] * follower.mWeights[i];
            }
            positions[follower.mVertex] += way * follower.mFree;
            if (normals)
            {
                osg::Vec3f& normal = (*normals)[follower.mVertex];
                // the inside of the cloth turns the other way
                normal += turn * (follower.mFree * (normal * outside[follower.mPoints[0]] < 0.f ? -1.f : 1.f));
                normal.normalize();
            }
        }
    }

    void HangingSheet::update(osg::Vec3Array& positions, osg::Vec3Array& normals, const osg::Matrixf& toWorld, double time)
    {
        if (positions.size() != 2 * sPoints || normals.size() != positions.size())
            return;
        const auto at = [](int across, int down) { return down * sAcross + across; };
        Net wanted;
        for (int point = 0; point < sPoints; ++point)
            wanted[point] = toWorld.preMult(positions[point]);

        const float size = osg::Matrixf::transform3x3(osg::Vec3f(0, 0, 1), toWorld).length();
        const double passed = time - mLastTime;
        const bool jumped = mLastTime < 0.0 || passed < 0.0 || passed > 0.5
            || (wanted[0] - mNow[0]).length2() > 200.f * 200.f;
        if (jumped)
        {
            mNow = wanted;
            mBefore = wanted;
            mWide = (wanted[at(1, 0)] - wanted[0]).length();
            // The bones of a banner may be bent already. The longest thread is the straight one.
            mHigh = 0.f;
            for (int d = 1; d < sDown; ++d)
                mHigh = std::max(mHigh, (wanted[at(0, d)] - wanted[at(0, d - 1)]).length());
        }
        mLastTime = time;
        if (mWide <= 0.f || mHigh <= 0.f)
            return;

        const float bend = 2.f * mHigh;
        const float slant = std::sqrt(mWide * mWide + mHigh * mHigh);
        const auto pull = [&](int a, int b, float length, float most, bool fixed) {
            const osg::Vec3f way = mNow[b] - mNow[a];
            const float now = way.length();
            if (now < 1e-4f)
                return;
            const osg::Vec3f wrong = way * ((now - length) / now * most);
            if (fixed)
                mNow[b] -= wrong;
            else
            {
                mNow[a] += wrong * 0.5f;
                mNow[b] -= wrong * 0.5f;
            }
        };

        const int steps = jumped ? 30 : std::clamp(static_cast<int>(std::lround(passed / sStep)), 0, 5);
        for (int step = 0; step < steps; ++step)
        {
            const double now = time - (steps - 1 - step) * sStep;
            for (int d = 1; d < sDown; ++d)
            {
                for (int a = 0; a < sAcross; ++a)
                {
                    const int point = at(a, d);
                    osg::Vec3f speed = (mNow[point] - mBefore[point]) * 0.985f;
                    if (const float length = speed.length(); length > mHigh * 1.5f)
                        speed *= mHigh * 1.5f / length;
                    // Wind only pushes against what faces it
                    const int a0 = std::max(a - 1, 0);
                    const int a1 = std::min(a + 1, sAcross - 1);
                    const int d1 = std::min(d + 1, sDown - 1);
                    osg::Vec3f face = (mNow[at(a1, d)] - mNow[at(a0, d)]) ^ (mNow[at(a, d1)] - mNow[at(a, d - 1)]);
                    face.normalize();
                    const osg::Vec3f wind = getClothWind(mNow[point] * 6.f, now) * 1.5f;
                    const osg::Vec3f push = face * (wind * face) + wind * 0.18f;
                    mBefore[point] = mNow[point];
                    mNow[point] += speed + (push + osg::Vec3f(0, 0, -sGravity)) * (size * sStep * sStep);
                    // A little of what the animation wants: it knows where the wall is
                    mNow[point] = mNow[point] * 0.996f + wanted[point] * 0.004f;
                }
            }
            for (int a = 0; a < sAcross; ++a)
                mNow[at(a, 0)] = mBefore[at(a, 0)] = wanted[at(a, 0)];
            for (int round = 0; round < 8; ++round)
            {
                for (int d = 1; d < sDown; ++d)
                {
                    for (int a = 0; a < sAcross; ++a)
                    {
                        pull(at(a, d - 1), at(a, d), mHigh, 1.f, d == 1);
                        if (a > 0)
                        {
                            pull(at(a - 1, d), at(a, d), mWide, 1.f, false);
                            pull(at(a - 1, d - 1), at(a, d), slant, 0.4f, d == 1);
                            pull(at(a, d - 1), at(a - 1, d), slant, 0.4f, d == 1);
                        }
                        if (d > 1)
                            pull(at(a, d - 2), at(a, d), bend, 0.10f, d == 2);
                        if (a > 1)
                            pull(at(a - 2, d), at(a, d), 2.f * mWide, 0.16f, false);
                    }
                }
            }
        }

        if (!std::isfinite(mNow[sPoints - 1].x() + mNow[sPoints / 2].z()))
        {
            mLastTime = -1.0;
            return;
        }
        const osg::Matrixf back = osg::Matrixf::inverse(toWorld);
        for (int d = 0; d < sDown; ++d)
        {
            for (int a = 0; a < sAcross; ++a)
            {
                const int point = at(a, d);
                osg::Vec3f face = (mNow[at(std::min(a + 1, sAcross - 1), d)] - mNow[at(std::max(a - 1, 0), d)])
                    ^ (mNow[at(a, std::min(d + 1, sDown - 1))] - mNow[at(a, std::max(d - 1, 0))]);
                face = osg::Matrixf::transform3x3(face, back);
                face.normalize();
                if (face * normals[point] < 0.f && d == 0)
                    face = -face;
                else if (d > 0 && face * normals[at(a, d - 1)] < 0.f)
                    face = -face;
                positions[point] = positions[point + sPoints] = back.preMult(mNow[point]);
                normals[point] = face;
                normals[point + sPoints] = -face;
            }
        }
    }
}
