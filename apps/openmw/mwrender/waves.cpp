#include "waves.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include <osg/Math>

namespace MWRender
{
    namespace
    {
        struct Wave
        {
            osg::Vec2f mDirection;
            float mSize;
            float mShare;
        };

        // Keep in sync with lib/water/waves.glsl
        const std::array<Wave, 5> sWaves = { {
            { osg::Vec2f(0.53f, -0.848f), 2600.f, 0.40f },
            { osg::Vec2f(0.83f, -0.558f), 1730.f, 0.26f },
            { osg::Vec2f(0.12f, -0.993f), 1090.f, 0.17f },
            { osg::Vec2f(0.97f, -0.243f), 670.f, 0.11f },
            { osg::Vec2f(-0.31f, -0.951f), 410.f, 0.06f },
        } };
    }

    float waveOpen(const osg::Vec2f& position, double time)
    {
        float sum = 0.f;
        for (const Wave& wave : sWaves)
        {
            const double k = 2.0 * osg::PI / wave.mSize;
            const double angle = (wave.mDirection * position) * k - std::sqrt(627.0 * k) * time;
            sum += wave.mShare * static_cast<float>((std::exp(std::sin(angle)) - 1.26607) / 1.54);
        }
        return sum;
    }

    float waveSurf(float depth, float rise, float height, double time)
    {
        const auto smooth = [](float low, float high, float value) {
            const float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
            return t * t * (3.f - 2.f * t);
        };
        const float shore
            = smooth(4.f, 70.f, depth) * (1.f - smooth(260.f, 560.f, depth)) * (1.f - smooth(0.25f, 0.55f, rise));
        const double angle = time * 0.95 + depth * 0.037;
        return shore * (2.5f + 0.2f * height) * static_cast<float>((std::exp(std::sin(angle)) - 1.26607) / 1.54);
    }

    float waveRoom(float depth)
    {
        const float t = std::clamp((depth - 40.f) / 860.f, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    osg::ref_ptr<osg::Geometry> createWaveGeometry()
    {
        constexpr int around = 256;
        std::vector<float> rings;
        for (float radius = 24.f; radius < 26000.f; radius *= 1.0255f)
            rings.push_back(radius);
        for (float radius = 32000.f; radius < 700000.f; radius *= 1.6f)
            rings.push_back(radius);

        osg::ref_ptr<osg::Vec3Array> vertices = new osg::Vec3Array;
        vertices->push_back(osg::Vec3f());
        for (const float radius : rings)
        {
            for (int i = 0; i < around; ++i)
            {
                const double angle = 2.0 * osg::PI * i / around;
                vertices->push_back(osg::Vec3f(
                    static_cast<float>(std::cos(angle)) * radius, static_cast<float>(std::sin(angle)) * radius, 0.f));
            }
        }

        osg::ref_ptr<osg::DrawElementsUInt> triangles = new osg::DrawElementsUInt(GL_TRIANGLES);
        const auto corner = [](std::size_t ring, int i) {
            return static_cast<unsigned int>(1 + ring * around + static_cast<std::size_t>(i % around));
        };
        for (std::size_t ring = rings.size() - 1; ring > 0; --ring)
        {
            for (int i = 0; i < around; ++i)
            {
                triangles->push_back(corner(ring - 1, i));
                triangles->push_back(corner(ring, i));
                triangles->push_back(corner(ring, i + 1));
                triangles->push_back(corner(ring - 1, i));
                triangles->push_back(corner(ring, i + 1));
                triangles->push_back(corner(ring - 1, i + 1));
            }
        }
        for (int i = 0; i < around; ++i)
        {
            triangles->push_back(0);
            triangles->push_back(corner(0, i));
            triangles->push_back(corner(0, i + 1));
        }

        osg::ref_ptr<osg::Vec3Array> normals = new osg::Vec3Array;
        normals->push_back(osg::Vec3f(0, 0, 1));

        osg::ref_ptr<osg::Geometry> geometry = new osg::Geometry;
        geometry->setVertexArray(vertices);
        geometry->setNormalArray(normals, osg::Array::BIND_OVERALL);
        geometry->addPrimitiveSet(triangles);
        return geometry;
    }
}
