#ifndef OPENMW_MWRENDER_AIRBORNE_H
#define OPENMW_MWRENDER_AIRBORNE_H

#include <array>
#include <string>
#include <string_view>

#include <osg/Uniform>
#include <osg/Vec3d>
#include <osg/Vec3f>
#include <osg/ref_ptr>

namespace osg
{
    class Geometry;
    class Group;
}

namespace Shader
{
    class ShaderManager;
}

namespace MWRender
{
    /// @brief The small things that hang in the air around the player: motes and pollen in the sunlight, leaves that come
    /// down, flakes of ash, glitter over the snow, and fireflies at night.
    /// @par All of them are one drawing. Where each of them is gets worked out by the graphics card.
    class Airborne
    {
    public:
        enum Kind
        {
            Motes,
            Leaves,
            Ash,
            Glitter,
            Fireflies,
            Count
        };

        struct Place
        {
            std::string_view mRegion; ///< empty indoors
            bool mOutdoors = false;
            bool mUnderWater = false;
            float mHour = 12.f;
            float mWind = 0.f;
            float mRain = 0.f;
            float mWaterHeight = 0.f;
            osg::Vec3f mSunColour;
            osg::Vec3f mAmbient;
            osg::Vec3f mToSun;
        };

        Airborne(osg::Group* parent, Shader::ShaderManager& shaderManager, unsigned int mask);
        ~Airborne();

        Airborne(const Airborne&) = delete;
        Airborne& operator=(const Airborne&) = delete;

        void update(float duration, const Place& place);

    private:
        osg::ref_ptr<osg::Group> mParent;
        osg::ref_ptr<osg::Geometry> mGeometry;
        unsigned int mMask;
        std::array<float, Count> mAmount{};
        std::array<osg::Vec3d, Count> mDrift{};
        double mTime = 0.0;
        osg::ref_ptr<osg::Uniform> mAmountUniform;
        osg::ref_ptr<osg::Uniform> mDriftUniform;
        osg::ref_ptr<osg::Uniform> mTimeUniform;
        osg::ref_ptr<osg::Uniform> mSunUniform;
        osg::ref_ptr<osg::Uniform> mAmbientUniform;
        osg::ref_ptr<osg::Uniform> mToSunUniform;
        osg::ref_ptr<osg::Uniform> mWaterUniform;
        osg::ref_ptr<osg::Uniform> mWindUniform;
    };
}

#endif
