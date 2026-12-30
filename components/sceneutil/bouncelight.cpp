#include "bouncelight.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include <osg/Uniform>

#include <components/debug/debuglog.hpp>

#ifndef GL_RGBA16F_ARB
#define GL_RGBA16F_ARB 0x881A
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT 0x140B
#endif

namespace SceneUtil
{
    namespace
    {
        constexpr int sRays = 32;
        constexpr float sPi = 3.14159265f;
        constexpr float sSpacingIndoors = 112.f;
        constexpr float sSpacingOutdoors = 256.f;
        constexpr float sReachIndoors = 3000.f;
        constexpr float sReachOutdoors = 7000.f;
        // A point that mostly sees the back of things is inside a wall or under the ground
        constexpr float sBehind = 0.22f;

        std::uint16_t toHalf(float value)
        {
            std::uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            const std::uint32_t sign = (bits >> 16) & 0x8000u;
            const int exponent = static_cast<int>((bits >> 23) & 0xffu) - 127 + 15;
            if (exponent <= 0)
                return static_cast<std::uint16_t>(sign);
            if (exponent >= 31)
                return static_cast<std::uint16_t>(sign | 0x7bffu);
            return static_cast<std::uint16_t>(
                sign | (static_cast<std::uint32_t>(exponent) << 10) | ((bits >> 13) & 0x3ffu));
        }

        float luminance(const osg::Vec3f& color)
        {
            return color.x() * 0.30f + color.y() * 0.59f + color.z() * 0.11f;
        }

        osg::Vec3f times(const osg::Vec3f& a, const osg::Vec3f& b)
        {
            return osg::Vec3f(a.x() * b.x(), a.y() * b.y(), a.z() * b.z());
        }

        float along(const osg::Vec4f& layer, const osg::Vec3f& normal)
        {
            return std::max(
                0.f, layer.x() * normal.x() + layer.y() * normal.y() + layer.z() * normal.z() + layer.w());
        }

        float uniform(std::minstd_rand& random)
        {
            return static_cast<float>(random() - std::minstd_rand::min())
                / static_cast<float>(std::minstd_rand::max() - std::minstd_rand::min());
        }
    }

    int BounceLight::sTextureUnit = -1;

    BounceLight::BounceLight(osg::Camera* mainCamera, int textureUnit)
        : mMainCamera(mainCamera)
        , mTextureUnit(textureUnit)
        , mOrder(sCount)
        , mProbes(sCount)
        , mScene(std::make_shared<Scene>())
    {
        sTextureUnit = textureUnit;

        for (int i = 0; i < sCount; ++i)
            mOrder[i] = i;
        const auto distance = [](int i) {
            const float x = static_cast<float>(i % sSizeX) - sSizeX * 0.5f + 0.5f;
            const float y = static_cast<float>((i / sSizeX) % sSizeY) - sSizeY * 0.5f + 0.5f;
            const float z = static_cast<float>(i / (sSizeX * sSizeY)) - sSizeZ * 0.5f + 0.5f;
            return x * x + y * y + z * z * 1.5f;
        };
        std::stable_sort(
            mOrder.begin(), mOrder.end(), [&](int left, int right) { return distance(left) < distance(right); });

        for (Frame& frame : mFrames)
        {
            frame.mImage = new osg::Image;
            frame.mImage->allocateImage(sSizeX, sSizeY, sSizeZ * sLayers, GL_RGBA, GL_HALF_FLOAT);
            frame.mImage->setInternalTextureFormat(GL_RGBA16F_ARB);
            std::memset(frame.mImage->data(), 0, frame.mImage->getTotalSizeInBytes());

            frame.mTexture = new osg::Texture3D;
            frame.mTexture->setTextureSize(sSizeX, sSizeY, sSizeZ * sLayers);
            frame.mTexture->setInternalFormat(GL_RGBA16F_ARB);
            frame.mTexture->setSourceFormat(GL_RGBA);
            frame.mTexture->setSourceType(GL_HALF_FLOAT);
            frame.mTexture->setFilter(osg::Texture::MIN_FILTER, osg::Texture::LINEAR);
            frame.mTexture->setFilter(osg::Texture::MAG_FILTER, osg::Texture::LINEAR);
            frame.mTexture->setWrap(osg::Texture::WRAP_S, osg::Texture::CLAMP_TO_EDGE);
            frame.mTexture->setWrap(osg::Texture::WRAP_T, osg::Texture::CLAMP_TO_EDGE);
            frame.mTexture->setWrap(osg::Texture::WRAP_R, osg::Texture::CLAMP_TO_EDGE);
            frame.mTexture->setResizeNonPowerOfTwoHint(false);
            frame.mTexture->setUseHardwareMipMapGeneration(false);
            frame.mTexture->setUnRefImageDataAfterApply(false);
            frame.mTexture->setDataVariance(osg::Object::DYNAMIC);
            frame.mTexture->setImage(frame.mImage);
        }
    }

    BounceLight::~BounceLight()
    {
        stop();
    }

    void BounceLight::start(RayCaster rayCaster, int threads)
    {
        stop();
        mRayCaster = std::move(rayCaster);
        mQuit = false;
        for (int i = 0; i < threads; ++i)
            mThreads.emplace_back([this, i] { run(static_cast<unsigned>(i) * 7919u + 17u); });
        Log(Debug::Info) << "Bounced light: " << sCount << " points, " << threads << " threads";
    }

    void BounceLight::stop()
    {
        {
            const std::lock_guard lock(mMutex);
            mQuit = true;
        }
        mWake.notify_all();
        for (std::thread& thread : mThreads)
            thread.join();
        mThreads.clear();
        const std::lock_guard lock(mMutex);
        mActive = false;
    }

    void BounceLight::setOutdoors(bool outdoors)
    {
        if (mOutdoors == outdoors)
            return;
        mOutdoors = outdoors;
        forget();
    }

    void BounceLight::forget()
    {
        ++mPlace;
        mStrength = 0.f;
        mLastScene = 0;
    }

    void BounceLight::update(const std::vector<LightManager::LightSourceTransform>& lights, const Light* sun,
        float radiusMultiplier, size_t frame)
    {
        if (mThreads.empty() || sun == nullptr)
            return;

        const osg::Vec3f eye = mMainCamera->getInverseViewMatrix().getTrans();

        // What shines, looked at a few times a second
        if (mLastScene == 0 || frame - mLastScene >= 12)
        {
            mLastScene = std::max<size_t>(frame, 1);
            auto scene = std::make_shared<Scene>();
            scene->mOutdoors = mOutdoors;
            scene->mToSun = osg::Vec3f(sun->getPosition().x(), sun->getPosition().y(), sun->getPosition().z());
            scene->mToSun.normalize();
            scene->mSunColor = osg::Vec3f(sun->getDiffuse().x(), sun->getDiffuse().y(), sun->getDiffuse().z());
            scene->mAmbient = osg::Vec3f(sun->getAmbient().x(), sun->getAmbient().y(), sun->getAmbient().z());
            const bool daylight = mOutdoors && luminance(scene->mSunColor) > 0.5f;
            for (const auto& light : lights)
            {
                if (daylight)
                    break;
                LightSource* const source = light.mLightSource;
                if (source->getEmpty())
                    continue;
                const Light* const shine = source->getLight(frame);
                const osg::Vec3f color(shine->getDiffuse().x(), shine->getDiffuse().y(), shine->getDiffuse().z());
                const float bright = luminance(color);
                if (bright < 0.02f)
                    continue;
                const osg::Vec3f position = light.mWorldMatrix.getTrans();
                const float radius = source->getRadius() * radiusMultiplier;
                if ((position - eye).length() > radius + 5000.f)
                    continue;
                // the same colour and strength the surfaces see, see lib/light/util.glsl
                const osg::Vec3f grey(bright, bright, bright);
                scene->mLamps.push_back({ position, (grey * 0.3f + color * 0.7f) * (mOutdoors ? 1.f : 2.7f), radius,
                    shine->getConstantAttenuation(), shine->getLinearAttenuation(),
                    shine->getQuadraticAttenuation() });
            }
            const std::lock_guard lock(mMutex);
            mScene = std::move(scene);
        }

        // Keep the grid around the player
        Grid grid;
        grid.mPlace = mPlace;
        grid.mSpacing = mOutdoors ? sSpacingOutdoors : sSpacingIndoors;
        const osg::Vec3f at = eye / grid.mSpacing;
        Cell wanted{ static_cast<int>(std::floor(at.x())) - sSizeX / 2 + 1,
            static_cast<int>(std::floor(at.y())) - sSizeY / 2 + 1,
            static_cast<int>(std::floor(at.z())) - sSizeZ / 2 + 1 };

        std::shared_ptr<const Result> result;
        {
            const std::lock_guard lock(mMutex);
            grid.mOrigin = mGrid.mOrigin;
            const bool elsewhere = mGrid.mPlace != grid.mPlace || mGrid.mSpacing != grid.mSpacing;
            const auto far = [](int a, int b, int limit) { return std::abs(a - b) >= limit; };
            if (elsewhere || far(wanted.x, grid.mOrigin.x, 3) || far(wanted.y, grid.mOrigin.y, 3)
                || far(wanted.z, grid.mOrigin.z, 2))
            {
                const Cell old = mGrid.mOrigin;
                grid.mOrigin = wanted;
                std::vector<Probe> probes(sCount);
                if (!elsewhere)
                {
                    const int dx = wanted.x - old.x;
                    const int dy = wanted.y - old.y;
                    const int dz = wanted.z - old.z;
                    for (int z = 0; z < sSizeZ; ++z)
                        for (int y = 0; y < sSizeY; ++y)
                            for (int x = 0; x < sSizeX; ++x)
                                if (x + dx >= 0 && x + dx < sSizeX && y + dy >= 0 && y + dy < sSizeY && z + dz >= 0
                                    && z + dz < sSizeZ)
                                    probes[index(x, y, z)] = mProbes[index(x + dx, y + dy, z + dz)];
                }
                mProbes = std::move(probes);
                mGrid = grid;
                mNext = 0;
                mFilling = true;
            }
            mActive = true;
            result = mResult;
        }
        mWake.notify_all();

        const bool ready = result != nullptr && result->mGrid.mPlace == mPlace;
        if (ready)
            mStrength = std::min(mStrength + 0.02f, result->mReady);

        Frame& own = mFrames[frame % 2];
        own.mStrength = ready ? mStrength : 0.f;
        if (ready && own.mShown != result)
        {
            std::memcpy(own.mImage->data(), result->mPacked.data(), result->mPacked.size() * sizeof(std::uint16_t));
            own.mImage->dirty();
            const Grid& shown = result->mGrid;
            own.mOrigin = osg::Vec4f(osg::Vec3f(static_cast<float>(shown.mOrigin.x),
                                         static_cast<float>(shown.mOrigin.y), static_cast<float>(shown.mOrigin.z))
                    * shown.mSpacing,
                shown.mSpacing);
            own.mShown = std::move(result);
        }
    }

    void BounceLight::setDefaults(osg::StateSet* stateset)
    {
        if (sTextureUnit < 0)
            return;
        stateset->addUniform(new osg::Uniform("bounceMap", sTextureUnit));
        stateset->addUniform(new osg::Uniform("bounceOrigin", osg::Vec4f(0, 0, 0, 1)));
        stateset->addUniform(new osg::Uniform("bounceStrength", 0.f));
    }

    void BounceLight::apply(osg::StateSet* stateset, size_t frame) const
    {
        const Frame& own = mFrames[frame % 2];
        stateset->setTextureAttribute(mTextureUnit, own.mTexture, osg::StateAttribute::ON);
        stateset->getUniform("bounceOrigin")->set(own.mOrigin);
        stateset->getUniform("bounceStrength")->set(own.mStrength);
    }

    osg::Vec3f BounceLight::lightAt(const osg::Vec3f& position, const osg::Vec3f& normal, const Scene& scene,
        const Result* last, std::minstd_rand& random) const
    {
        Hit blocked;
        const osg::Vec3f from = position + normal * 3.f;
        osg::Vec3f light;

        if (scene.mOutdoors)
        {
            const float facing = scene.mToSun * normal;
            if (facing > 0.f && luminance(scene.mSunColor) > 0.01f
                && !mRayCaster(from, from + scene.mToSun * 9000.f, blocked))
                light += scene.mSunColor * facing;
        }

        // One lamp out of all that reach here, the stronger the likelier
        float total = 0.f;
        float chosenWeight = 0.f;
        const Lamp* chosen = nullptr;
        for (const Lamp& lamp : scene.mLamps)
        {
            osg::Vec3f to = lamp.mPosition - from;
            const float distance2 = to.length2();
            if (distance2 >= lamp.mRadius * lamp.mRadius)
                continue;
            const float distance = std::sqrt(distance2);
            const float facing = distance > 1.f ? (to * normal) / distance : 1.f;
            if (facing <= 0.f)
                continue;
            float edge = std::clamp((distance / lamp.mRadius - 0.75f) / 0.25f, 0.f, 1.f);
            edge = 1.f - edge * edge;
            const float weight = facing * edge * edge
                / std::max(lamp.mConstant + lamp.mLinear * distance + lamp.mQuadratic * distance2, 0.25f);
            const float importance = weight * luminance(lamp.mColor);
            if (importance <= 0.f)
                continue;
            total += importance;
            if (uniform(random) * total <= importance)
            {
                chosen = &lamp;
                chosenWeight = weight;
            }
        }
        if (chosen != nullptr)
        {
            osg::Vec3f to = chosen->mPosition - from;
            const float distance = to.length();
            // its own holder does not stand in the light
            const float reach = distance - 34.f;
            if (reach <= 4.f || !mRayCaster(from, from + to * (reach / distance), blocked))
                light += chosen->mColor * chosenWeight * (total / (chosenWeight * luminance(chosen->mColor)));
        }

        // and what that surface itself got second-hand
        float sky = 0.6f;
        if (last != nullptr)
        {
            const osg::Vec3f at = (from + normal * (last->mGrid.mSpacing * 0.4f)) / last->mGrid.mSpacing;
            const int x = static_cast<int>(std::lround(at.x())) - last->mGrid.mOrigin.x;
            const int y = static_cast<int>(std::lround(at.y())) - last->mGrid.mOrigin.y;
            const int z = static_cast<int>(std::lround(at.z())) - last->mGrid.mOrigin.z;
            if (x >= 0 && x < sSizeX && y >= 0 && y < sSizeY && z >= 0 && z < sSizeZ)
            {
                const Layers& layers = last->mLayers[index(x, y, z)];
                sky = along(layers[0], normal);
                light += osg::Vec3f(along(layers[1], normal), along(layers[2], normal), along(layers[3], normal));
            }
        }
        light += scene.mAmbient * std::min(sky, 1.f);

        const float bright = luminance(light);
        return bright > 1.6f ? light * (1.6f / bright) : light;
    }

    BounceLight::Probe BounceLight::look(
        const osg::Vec3f& position, const Scene& scene, const Result* last, std::minstd_rand& random) const
    {
        Probe probe;
        const float turn = uniform(random) * 2.f * sPi;
        const float shift = uniform(random);
        const float tilt = uniform(random) * 2.f * sPi;
        const osg::Quat rotation(tilt, osg::Vec3f(1, 0, 0), turn, osg::Vec3f(0, 0, 1), 0.0, osg::Vec3f(0, 1, 0));
        const float reach = scene.mOutdoors ? sReachOutdoors : sReachIndoors;
        int behind = 0;

        const auto add = [&](int layer, const osg::Vec3f& direction, float value) {
            probe.mLayers[layer] += osg::Vec4f(direction * (2.f * value), value);
        };

        for (int i = 0; i < sRays; ++i)
        {
            const float z = 1.f - 2.f * (static_cast<float>(i) + shift) / static_cast<float>(sRays);
            const float ring = std::sqrt(std::max(0.f, 1.f - z * z));
            const float angle = static_cast<float>(i) * 2.39996323f;
            const osg::Vec3f direction = rotation * osg::Vec3f(ring * std::cos(angle), ring * std::sin(angle), z);

            Hit hit;
            if (!mRayCaster(position, position + direction * reach, hit))
            {
                if (scene.mOutdoors)
                    add(0, direction, direction.z() > -0.15f ? 1.f : 0.3f);
                else
                    ++behind;
                continue;
            }
            if (hit.mNormal * direction > 0.f)
            {
                ++behind;
                continue;
            }

            if (!scene.mOutdoors)
            {
                // no sky here: how open the room is stands in for it
                const float open = std::min((hit.mPosition - position).length() / 420.f, 1.f);
                add(0, direction, 0.35f + 0.65f * open);
            }

            // stone and wood indoors, soil and rock outside; what they give back is tinted by what they are
            const osg::Vec3f albedo = hit.mGround ? osg::Vec3f(0.34f, 0.30f, 0.23f)
                : scene.mOutdoors                 ? osg::Vec3f(0.38f, 0.35f, 0.30f)
                                                  : osg::Vec3f(0.44f, 0.38f, 0.31f);
            const osg::Vec3f back = times(albedo, lightAt(hit.mPosition, hit.mNormal, scene, last, random));
            add(1, direction, back.x());
            add(2, direction, back.y());
            add(3, direction, back.z());
        }

        for (osg::Vec4f& layer : probe.mLayers)
            layer /= static_cast<float>(sRays);
        probe.mBehind = static_cast<float>(behind) / static_cast<float>(sRays);
        probe.mTimes = 1;
        return probe;
    }

    void BounceLight::run(unsigned seed)
    {
        std::minstd_rand random(seed);
        size_t rest = 0;

        while (true)
        {
            Grid grid;
            int chosen = -1;
            bool filling = false;
            std::shared_ptr<const Scene> scene;
            std::shared_ptr<const Result> last;
            {
                std::unique_lock lock(mMutex);
                mWake.wait(lock, [&] { return mQuit || mActive; });
                if (mQuit)
                    return;

                // New points first, then all of them in turn for as long as the light may change
                while (mFilling && mNext < mOrder.size() && mProbes[mOrder[mNext]].mTimes != 0)
                    ++mNext;
                if (mNext >= mOrder.size())
                {
                    if (mFilling)
                        mSincePublish = sCount;
                    mFilling = false;
                    mNext = 0;
                }
                chosen = mOrder[mNext++];
                filling = mFilling || mProbes[chosen].mTimes < 6;
                grid = mGrid;
                scene = mScene;
                if (mResult != nullptr && mResult->mGrid.mPlace == grid.mPlace
                    && mResult->mGrid.mSpacing == grid.mSpacing)
                    last = mResult;
            }

            const osg::Vec3f position
                = osg::Vec3f(static_cast<float>(grid.mOrigin.x + chosen % sSizeX),
                      static_cast<float>(grid.mOrigin.y + (chosen / sSizeX) % sSizeY),
                      static_cast<float>(grid.mOrigin.z + chosen / (sSizeX * sSizeY)))
                * grid.mSpacing;
            const Probe seen = look(position, *scene, last.get(), random);

            bool full = false;
            {
                const std::lock_guard lock(mMutex);
                if (mGrid == grid)
                {
                    Probe& probe = mProbes[chosen];
                    ++probe.mTimes;
                    const float share = std::max(1.f / static_cast<float>(probe.mTimes), 0.10f);
                    for (int i = 0; i < sLayers; ++i)
                        probe.mLayers[i] = probe.mLayers[i] * (1.f - share) + seen.mLayers[i] * share;
                    probe.mBehind = probe.mBehind * (1.f - share) + seen.mBehind * share;
                }
                if (++mSincePublish >= 3000)
                {
                    mSincePublish = 0;
                    full = true;
                }
            }
            if (full)
                publish();

            // Once everything has been seen there is no hurry
            if (!filling && ++rest % 4 == 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    void BounceLight::publish()
    {
        auto result = std::make_shared<Result>();
        std::vector<Probe> probes;
        {
            const std::lock_guard lock(mMutex);
            result->mGrid = mGrid;
            probes = mProbes;
        }

        size_t seen = 0;
        std::vector<char> good(sCount);
        for (int i = 0; i < sCount; ++i)
        {
            seen += probes[i].mTimes != 0;
            good[i] = probes[i].mTimes != 0 && probes[i].mBehind <= sBehind;
        }
        // The near ones come first, and they are what shows
        result->mReady = std::clamp((static_cast<float>(seen) / sCount - 0.10f) / 0.25f, 0.f, 1.f);

        // Points inside walls take on what their neighbours in the open see
        for (int pass = 0; pass < 3; ++pass)
        {
            std::vector<char> next = good;
            for (int z = 0; z < sSizeZ; ++z)
                for (int y = 0; y < sSizeY; ++y)
                    for (int x = 0; x < sSizeX; ++x)
                    {
                        const int i = index(x, y, z);
                        if (good[i])
                            continue;
                        Layers sum{};
                        float weight = 0.f;
                        for (int dz = -1; dz <= 1; ++dz)
                            for (int dy = -1; dy <= 1; ++dy)
                                for (int dx = -1; dx <= 1; ++dx)
                                {
                                    const int nx = x + dx, ny = y + dy, nz = z + dz;
                                    if (nx < 0 || nx >= sSizeX || ny < 0 || ny >= sSizeY || nz < 0 || nz >= sSizeZ)
                                        continue;
                                    const int other = index(nx, ny, nz);
                                    if (!good[other])
                                        continue;
                                    const float w = 1.f / static_cast<float>(dx * dx + dy * dy + dz * dz);
                                    for (int k = 0; k < sLayers; ++k)
                                        sum[k] += probes[other].mLayers[k] * w;
                                    weight += w;
                                }
                        if (weight <= 0.f)
                            continue;
                        for (int k = 0; k < sLayers; ++k)
                            probes[i].mLayers[k] = sum[k] / weight;
                        next[i] = 1;
                    }
            good = std::move(next);
        }

        result->mLayers.resize(sCount);
        result->mPacked.resize(static_cast<size_t>(sCount) * sLayers * 4);
        for (int i = 0; i < sCount; ++i)
        {
            Layers& layers = result->mLayers[i];
            if (good[i])
                layers = probes[i].mLayers;
            else
                layers[0] = osg::Vec4f(0.f, 0.f, 0.f, 0.7f);
            for (int k = 0; k < sLayers; ++k)
                for (int c = 0; c < 4; ++c)
                    result->mPacked[(static_cast<size_t>(k) * sCount + i) * 4 + c] = toHalf(layers[k][c]);
        }

        const std::lock_guard lock(mMutex);
        if (mGrid.mPlace == result->mGrid.mPlace)
            mResult = std::move(result);
    }
}
