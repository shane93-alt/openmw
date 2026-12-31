#include "airborne.hpp"

#include <algorithm>
#include <cmath>
#include <random>

#include <osg/BlendFunc>
#include <osg/Geometry>
#include <osg/Group>

#include <components/misc/strings/algorithm.hpp>
#include <components/misc/strings/lower.hpp>
#include <components/sceneutil/depth.hpp>
#include <components/shader/shadermanager.hpp>
#include <components/stereo/stereomanager.hpp>

#include "renderbin.hpp"

namespace MWRender
{
    namespace
    {
        // Keep in sync with airborne.vert
        constexpr std::array<int, Airborne::Count> sHowMany{ 900, 70, 700, 700, 220 };
        const osg::Vec3d sBox(1500.0, 1500.0, 700.0);

        float smooth(float low, float high, float value)
        {
            const float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
            return t * t * (3.f - 2.f * t);
        }

        class NoBounds : public osg::Drawable::ComputeBoundingBoxCallback
        {
        public:
            osg::BoundingBox computeBound(const osg::Drawable&) const override { return osg::BoundingBox(); }
        };
    }

    Airborne::Airborne(osg::Group* parent, Shader::ShaderManager& shaderManager, unsigned int mask)
        : mParent(parent)
        , mGeometry(new osg::Geometry)
        , mMask(mask)
    {
        int count = 0;
        for (const int many : sHowMany)
            count += many;

        // x and y: the corner, z: which kind
        osg::ref_ptr<osg::Vec3Array> corners = new osg::Vec3Array(osg::Array::BIND_PER_VERTEX);
        osg::ref_ptr<osg::Vec4Array> chance = new osg::Vec4Array(osg::Array::BIND_PER_VERTEX);
        osg::ref_ptr<osg::Vec4Array> more = new osg::Vec4Array(osg::Array::BIND_PER_VERTEX);
        osg::ref_ptr<osg::DrawElementsUShort> triangles = new osg::DrawElementsUShort(GL_TRIANGLES);
        corners->reserve(count * 4);
        std::mt19937 random(7);
        std::uniform_real_distribution<float> any(0.f, 1.f);
        for (int kind = 0; kind < Count; ++kind)
            for (int i = 0; i < sHowMany[kind]; ++i)
            {
                const unsigned short first = static_cast<unsigned short>(corners->size());
                const osg::Vec4f place(any(random), any(random), any(random), (i + 0.5f) / sHowMany[kind]);
                const osg::Vec4f own(any(random), any(random), any(random), any(random));
                for (const auto& [x, y] : { std::pair{ -1.f, -1.f }, { 1.f, -1.f }, { 1.f, 1.f }, { -1.f, 1.f } })
                {
                    corners->push_back(osg::Vec3f(x, y, static_cast<float>(kind)));
                    chance->push_back(place);
                    more->push_back(own);
                }
                for (const int corner : { 0, 1, 2, 0, 2, 3 })
                    triangles->push_back(static_cast<unsigned short>(first + corner));
            }
        mGeometry->setUseDisplayList(false);
        mGeometry->setUseVertexBufferObjects(true);
        mGeometry->setVertexArray(corners);
        mGeometry->setTexCoordArray(0, chance);
        mGeometry->setTexCoordArray(1, more);
        mGeometry->addPrimitiveSet(triangles);
        mGeometry->setCullingActive(false);
        mGeometry->setComputeBoundingBoxCallback(new NoBounds);
        mGeometry->setName("Airborne");

        osg::StateSet* const stateset = mGeometry->getOrCreateStateSet();
        Shader::ShaderManager::DefineMap defines;
        Stereo::shaderStereoDefines(defines);
        stateset->setAttributeAndModes(shaderManager.getProgram("airborne", defines), osg::StateAttribute::ON);
        osg::ref_ptr<osg::Depth> depth = new SceneUtil::AutoDepth;
        depth->setWriteMask(false);
        stateset->setAttributeAndModes(depth, osg::StateAttribute::ON);
        stateset->setAttributeAndModes(
            new osg::BlendFunc(osg::BlendFunc::ONE, osg::BlendFunc::ONE_MINUS_SRC_ALPHA), osg::StateAttribute::ON);
        stateset->setMode(GL_CULL_FACE, osg::StateAttribute::OFF);
        stateset->setRenderBinDetails(RenderBin_OcclusionQuery, "RenderBin");

        mAmountUniform = new osg::Uniform(osg::Uniform::FLOAT, "airAmount", Count);
        mDriftUniform = new osg::Uniform(osg::Uniform::FLOAT_VEC3, "airDrift", Count);
        mTimeUniform = new osg::Uniform("airTime", 0.f);
        mSunUniform = new osg::Uniform("airSun", osg::Vec3f());
        mAmbientUniform = new osg::Uniform("airAmbient", osg::Vec3f());
        mToSunUniform = new osg::Uniform("airToSun", osg::Vec3f(0, 0, 1));
        mWaterUniform = new osg::Uniform("airWater", 0.f);
        mWindUniform = new osg::Uniform("airWind", 0.f);
        for (const auto& uniform : { mAmountUniform, mDriftUniform, mTimeUniform, mSunUniform, mAmbientUniform,
                 mToSunUniform, mWaterUniform, mWindUniform })
        {
            uniform->setDataVariance(osg::Object::DYNAMIC);
            stateset->addUniform(uniform);
        }
        mGeometry->setNodeMask(0);
        mParent->addChild(mGeometry);
    }

    Airborne::~Airborne()
    {
        mParent->removeChild(mGeometry);
    }

    void Airborne::update(float duration, const Place& place)
    {
        std::array<float, Count> wanted{};
        const float day = smooth(5.5f, 7.5f, place.mHour) * (1.f - smooth(18.f, 20.f, place.mHour));
        const float night = 1.f - smooth(4.3f, 5.8f, place.mHour) * (1.f - smooth(19.6f, 21.f, place.mHour));
        const float dry = 1.f - std::min(place.mRain * 1.6f, 1.f);
        const float calm = 1.f - smooth(0.25f, 0.6f, place.mWind);
        if (place.mUnderWater)
            mAmount.fill(0.f);
        else if (!place.mOutdoors)
            wanted[Motes] = 0.4f;
        else
        {
            const std::string region = Misc::StringUtils::lowerCase(place.mRegion);
            const auto in = [&](std::initializer_list<std::string_view> names) {
                return std::any_of(names.begin(), names.end(),
                    [&](std::string_view name) { return region.find(name) != std::string::npos; });
            };
            float green = 0.35f;
            float leaves = 0.f;
            float flies = 0.f;
            if (in({ "ashlands", "molag mar", "red mountain" }))
            {
                green = 0.f;
                wanted[Ash] = region.find("ashlands") != std::string::npos ? 0.5f : 0.8f;
            }
            else if (in({ "felsaad", "moesring", "isinfier", "hirstaang", "brodir", "thirsk", "solstheim" }))
            {
                green = 0.f;
                wanted[Glitter] = in({ "hirstaang" }) ? 0.4f : 0.9f;
            }
            else if (in({ "bitter coast" }))
            {
                green = 0.9f;
                leaves = 0.8f;
                flies = 1.f;
            }
            else if (in({ "ascadian" }))
            {
                green = 1.f;
                leaves = 0.7f;
                flies = 0.7f;
            }
            else if (in({ "grazelands" }))
            {
                green = 1.f;
                flies = 0.35f;
            }
            else if (in({ "west gash" }))
            {
                green = 0.6f;
                leaves = 0.25f;
                flies = 0.2f;
            }
            wanted[Motes] = green * dry * (0.25f + 0.75f * day);
            // a script lets leaves come down from the trees; these are the ones a wind carries along
            wanted[Leaves] = leaves * smooth(0.12f, 0.6f, place.mWind);
            wanted[Fireflies] = flies * night * dry * calm;
            wanted[Ash] *= dry;
        }
        float most = 0.f;
        for (int i = 0; i < Count; ++i)
        {
            mAmount[i] += (wanted[i] - mAmount[i]) * (1.f - std::exp(-duration / 2.5f));
            if (mAmount[i] < 0.004f)
                mAmount[i] = 0.f;
            most = std::max(most, mAmount[i]);
        }
        mGeometry->setNodeMask(most > 0.f ? mMask : 0u);
        if (most <= 0.f)
            return;

        // The way the clouds and the grass go. Nothing jumps when the wind changes, and the numbers stay small.
        const double wind = place.mOutdoors ? 14.0 + 420.0 * std::min(place.mWind, 1.2f) : 2.0;
        const osg::Vec3d along(0.53, -0.848, 0.0);
        constexpr std::array<double, Count> carried{ 0.55, 0.8, 0.9, 0.8, 0.0 };
        constexpr std::array<double, Count> falls{ -1.0, -34.0, -15.0, -11.0, 0.0 };
        for (int i = 0; i < Count; ++i)
        {
            mDrift[i] += (along * (wind * carried[i]) + osg::Vec3d(0, 0, falls[i])) * duration;
            for (int axis = 0; axis < 3; ++axis)
                mDrift[i][axis] = std::fmod(mDrift[i][axis], sBox[axis]);
            mDriftUniform->setElement(i, osg::Vec3f(mDrift[i]));
            mAmountUniform->setElement(i, mAmount[i]);
        }
        // Every movement in there comes back to its beginning after so long
        mTime = std::fmod(mTime + duration, 628.3185307);
        mTimeUniform->set(static_cast<float>(mTime));
        mSunUniform->set(place.mSunColour);
        mAmbientUniform->set(place.mAmbient);
        mToSunUniform->set(place.mToSun);
        mWaterUniform->set(place.mOutdoors ? place.mWaterHeight : -1e6f);
        mWindUniform->set(std::min(place.mWind, 1.f));
    }
}
