#include "impacts.hpp"

#include <algorithm>
#include <cmath>

#include <osg/BlendFunc>
#include <osg/CullFace>
#include <osg/Geometry>
#include <osg/Group>
#include <osg/Image>

#include <components/sceneutil/depth.hpp>
#include <components/sceneutil/lightmanager.hpp>
#include <components/sceneutil/lightutil.hpp>
#include <components/shader/shadermanager.hpp>
#include <components/stereo/stereomanager.hpp>

#include "renderbin.hpp"

namespace MWRender
{
    namespace
    {
        constexpr std::size_t sMostParticles = 6000;
        constexpr std::size_t sMostMarks = 260;
        constexpr float sPi = 3.14159265f;
        /// What falls gets this much faster every second
        constexpr float sGravity = 680.f;
        /// Never far away from the numbers a graphics card is good at
        constexpr float sRebase = 6000.f;

        class NoBounds : public osg::Drawable::ComputeBoundingBoxCallback
        {
        public:
            osg::BoundingBox computeBound(const osg::Drawable&) const override { return osg::BoundingBox(); }
        };

        osg::Vec3f unit(osg::Vec3f v, const osg::Vec3f& otherwise = osg::Vec3f(0, 0, 1))
        {
            return v.normalize() > 1e-5f ? v : otherwise;
        }

        /// Any way that lies in a surface
        osg::Vec3f within(const osg::Vec3f& normal, const osg::Vec3f& wanted)
        {
            const osg::Vec3f flat = wanted - normal * (wanted * normal);
            if (flat.length2() > 1e-4f)
                return unit(flat);
            return unit(normal ^ (std::abs(normal.z()) < 0.9f ? osg::Vec3f(0, 0, 1) : osg::Vec3f(1, 0, 0)));
        }

        /// Clouds that repeat themselves: a different one in every channel, each finer than the one before
        osg::ref_ptr<osg::Texture2D> makeNoise()
        {
            constexpr int size = 256;
            std::mt19937 random(11);
            std::uniform_real_distribution<float> any(0.f, 1.f);
            std::array<std::vector<float>, 4> picture;
            for (int channel = 0; channel < 4; ++channel)
            {
                picture[channel].assign(size * size, 0.f);
                float weight = 1.f;
                float total = 0.f;
                for (int cells = 4 << channel; cells <= size / 2; cells *= 2)
                {
                    std::vector<float> grid(cells * cells);
                    for (float& value : grid)
                        value = any(random);
                    for (int y = 0; y < size; ++y)
                        for (int x = 0; x < size; ++x)
                        {
                            const float fx = static_cast<float>(x) * cells / size;
                            const float fy = static_cast<float>(y) * cells / size;
                            const int ix = static_cast<int>(fx);
                            const int iy = static_cast<int>(fy);
                            const float tx = (fx - ix) * (fx - ix) * (3.f - 2.f * (fx - ix));
                            const float ty = (fy - iy) * (fy - iy) * (3.f - 2.f * (fy - iy));
                            const auto at = [&](int a, int b) { return grid[(b % cells) * cells + a % cells]; };
                            picture[channel][y * size + x] += weight
                                * ((at(ix, iy) * (1 - tx) + at(ix + 1, iy) * tx) * (1 - ty)
                                    + (at(ix, iy + 1) * (1 - tx) + at(ix + 1, iy + 1) * tx) * ty);
                        }
                    total += weight;
                    weight *= 0.55f;
                }
                const auto [low, high] = std::minmax_element(picture[channel].begin(), picture[channel].end());
                const float from = *low;
                const float range = std::max(*high - from, 1e-4f);
                for (float& value : picture[channel])
                    value = (value - from) / range;
            }
            osg::ref_ptr<osg::Image> image = new osg::Image;
            image->allocateImage(size, size, 1, GL_RGBA, GL_UNSIGNED_BYTE);
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x)
                    for (int channel = 0; channel < 4; ++channel)
                        image->data(x, y)[channel] = static_cast<unsigned char>(picture[channel][y * size + x] * 255.f);
            osg::ref_ptr<osg::Texture2D> texture = new osg::Texture2D(image);
            texture->setWrap(osg::Texture::WRAP_S, osg::Texture::REPEAT);
            texture->setWrap(osg::Texture::WRAP_T, osg::Texture::REPEAT);
            texture->setFilter(osg::Texture::MIN_FILTER, osg::Texture::LINEAR_MIPMAP_LINEAR);
            texture->setFilter(osg::Texture::MAG_FILTER, osg::Texture::LINEAR);
            return texture;
        }

        osg::ref_ptr<osg::Geometry> makeGeometry(const char* name, int extra)
        {
            osg::ref_ptr<osg::Geometry> geometry = new osg::Geometry;
            geometry->setUseDisplayList(false);
            geometry->setUseVertexBufferObjects(true);
            geometry->setDataVariance(osg::Object::DYNAMIC);
            geometry->setCullingActive(false);
            geometry->setComputeBoundingBoxCallback(new NoBounds);
            geometry->setName(name);
            geometry->setNodeMask(0);
            geometry->setVertexArray(new osg::Vec3Array(osg::Array::BIND_PER_VERTEX));
            geometry->setColorArray(new osg::Vec4Array(osg::Array::BIND_PER_VERTEX));
            for (int unit = 0; unit < extra; ++unit)
                geometry->setTexCoordArray(unit, new osg::Vec4Array(osg::Array::BIND_PER_VERTEX));
            geometry->addPrimitiveSet(new osg::DrawElementsUInt(GL_TRIANGLES));
            return geometry;
        }
    }

    Impacts::Impacts(osg::Group* parent, Shader::ShaderManager& shaderManager, unsigned int particleMask,
        unsigned int lightMask, Finder finder)
        : mParent(parent)
        , mParticleMask(particleMask)
        , mLightMask(lightMask)
        , mFind(std::move(finder))
        , mRandom(static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(this)))
        , mRoot(new osg::PositionAttitudeTransform)
    {
        Shader::ShaderManager::DefineMap defines;
        Stereo::shaderStereoDefines(defines);
        osg::ref_ptr<osg::Program> particles = shaderManager.getProgram("impact", defines);
        osg::ref_ptr<osg::Program> marks = shaderManager.getProgram("mark", defines);

        mLightUniform = new osg::Uniform("impactLight", osg::Vec3f(1, 1, 1));
        mLightUniform->setDataVariance(osg::Object::DYNAMIC);
        mTimeUniform = new osg::Uniform("impactTime", 0.f);
        mTimeUniform->setDataVariance(osg::Object::DYNAMIC);

        osg::StateSet* const shared = mRoot->getOrCreateStateSet();
        shared->setTextureAttribute(0, makeNoise());
        shared->addUniform(new osg::Uniform("impactNoise", 0));
        shared->addUniform(new osg::Uniform("opaqueDepthTex",
            shaderManager.reserveGlobalTextureUnits(Shader::ShaderManager::Slot::OpaqueDepthTexture)));
        shared->addUniform(mLightUniform);
        shared->addUniform(mTimeUniform);

        for (int i = 0; i < 2; ++i)
        {
            mParticleGeometry[i] = makeGeometry("Impacts", 3);
            osg::StateSet* stateset = mParticleGeometry[i]->getOrCreateStateSet();
            stateset->setAttributeAndModes(particles, osg::StateAttribute::ON);
            osg::ref_ptr<osg::Depth> depth = new SceneUtil::AutoDepth;
            depth->setWriteMask(false);
            stateset->setAttributeAndModes(depth, osg::StateAttribute::ON);
            stateset->setAttributeAndModes(
                new osg::BlendFunc(osg::BlendFunc::ONE, osg::BlendFunc::ONE_MINUS_SRC_ALPHA), osg::StateAttribute::ON);
            stateset->setMode(GL_CULL_FACE, osg::StateAttribute::OFF);
            stateset->setRenderBinDetails(RenderBin_OcclusionQuery, "RenderBin");
            mRoot->addChild(mParticleGeometry[i]);

            mMarkGeometry[i] = makeGeometry("Marks", 5);
            stateset = mMarkGeometry[i]->getOrCreateStateSet();
            stateset->setAttributeAndModes(marks, osg::StateAttribute::ON);
            stateset->setMode(GL_DEPTH_TEST, osg::StateAttribute::OFF);
            osg::ref_ptr<osg::Depth> untouched = new SceneUtil::AutoDepth(osg::Depth::ALWAYS);
            untouched->setWriteMask(false);
            stateset->setAttribute(untouched);
            // Multiplies: a stain in the shade stays in the shade
            stateset->setAttributeAndModes(
                new osg::BlendFunc(osg::BlendFunc::DST_COLOR, osg::BlendFunc::ONE_MINUS_SRC_ALPHA),
                osg::StateAttribute::ON);
            stateset->setAttributeAndModes(new osg::CullFace(osg::CullFace::FRONT), osg::StateAttribute::ON);
            stateset->setRenderBinDetails(RenderBin_Marks, "RenderBin");
            mRoot->addChild(mMarkGeometry[i]);
        }
        mParticles.reserve(1024);
        mParent->addChild(mRoot);
    }

    Impacts::~Impacts()
    {
        clear();
        mParent->removeChild(mRoot);
    }

    void Impacts::clear()
    {
        mParticles.clear();
        mMarks.clear();
        mStreams.clear();
        for (Flash& flash : mFlashes)
            mParent->removeChild(flash.mPlace);
        mFlashes.clear();
        mMarksChanged = true;
    }

    osg::Vec3f Impacts::anywhere()
    {
        const float z = around();
        const float angle = any() * 2.f * sPi;
        const float flat = std::sqrt(std::max(1.f - z * z, 0.f));
        return osg::Vec3f(std::cos(angle) * flat, std::sin(angle) * flat, z);
    }

    osg::Vec3f Impacts::about(const osg::Vec3f& way, float open)
    {
        return unit(unit(way) + anywhere() * open, way);
    }

    Impacts::Particle& Impacts::add(Kind kind, const osg::Vec3f& position, const osg::Vec3f& speed,
        const osg::Vec4f& colour, float size, float grow, float life)
    {
        if (mParticles.size() >= sMostParticles)
            mParticles[static_cast<std::size_t>(any() * 0.999f * mParticles.size())].mAge = 1e6f;
        Particle particle;
        particle.mKind = kind;
        particle.mPosition = position;
        particle.mSpeed = speed;
        particle.mColour = colour;
        particle.mSize = size;
        particle.mGrow = grow;
        particle.mLife = life;
        particle.mSeed = any();
        particle.mTurn = around() * sPi;
        mParticles.push_back(particle);
        return mParticles.back();
    }

    void Impacts::mark(MarkKind kind, const Surface& surface, const osg::Vec3f& along, float halfLength, float halfWidth,
        const osg::Vec3f& colour, float life, float strength, float later)
    {
        Mark mark;
        mark.mKind = kind;
        mark.mPosition = surface.mPosition;
        mark.mNormal = unit(surface.mNormal);
        mark.mAlong = within(mark.mNormal, along);
        mark.mHalfLength = halfLength;
        mark.mHalfWidth = halfWidth;
        mark.mColour = colour;
        mark.mBorn = mTime + later;
        mark.mLife = life;
        mark.mSeed = any();
        mark.mStrength = strength;
        mMarks.push_back(mark);
        if (mMarks.size() > sMostMarks)
            mMarks.pop_front();
        mMarksChanged = true;
    }

    void Impacts::blood(const osg::Vec3f& position, const osg::Vec3f& away, float amount, const osg::Vec3f& colour)
    {
        amount = std::clamp(amount, 0.05f, 1.f);
        const osg::Vec3f way = unit(away, osg::Vec3f(0, 1, 0));
        const osg::Vec4f drop(colour * 0.95f, 0.96f);
        const int count = 26 + static_cast<int>(58.f * amount);
        const int landing = 5 + static_cast<int>(9.f * amount);
        for (int i = 0; i < count; ++i)
        {
            const osg::Vec3f speed = about(way + osg::Vec3f(0, 0, 0.35f), 0.75f) * (70.f + 240.f * any() * (0.5f + amount));
            Particle& particle = add(Drop, position + anywhere() * 2.f, speed, drop,
                0.22f + 0.75f * any() * any() * any() + 0.3f * amount * any(), 0.f, 0.7f + 0.4f * any());
            particle.mFall = 1.f;
            particle.mDrag = 0.6f;
            if (i >= landing)
                continue;
            // Where this one comes down
            osg::Vec3f from = particle.mPosition;
            osg::Vec3f moving = speed;
            constexpr float step = 0.09f;
            for (float t = 0.f; t < 1.3f; t += step)
            {
                moving.z() -= sGravity * step;
                moving *= std::exp(-particle.mDrag * step);
                const osg::Vec3f to = from + moving * step;
                Surface found;
                if (mFind(from, to, found))
                {
                    const float part = (found.mPosition - from).length() / std::max((to - from).length(), 1e-3f);
                    particle.mLife = t + part * step;
                    // The flatter it comes in, the longer it gets
                    const float steep = std::abs(unit(moving) * unit(found.mNormal));
                    const float size = 2.2f + 4.2f * any() * any() + 1.6f * amount;
                    mark(Splat, found, moving, size * (1.f + 0.9f * (1.f - steep)), size, colour, 160.f + 60.f * any(),
                        0.95f, particle.mLife);
                    break;
                }
                from = to;
            }
        }
        for (int i = 0; i < 6 + static_cast<int>(8.f * amount); ++i)
        {
            Particle& mist = add(Puff, position + anywhere() * 3.f, about(way, 0.7f) * (30.f + 90.f * any()),
                osg::Vec4f(colour * 0.9f, 0.42f + 0.25f * amount), 2.5f + 2.f * any(), 26.f + 20.f * any(),
                0.22f + 0.25f * any());
            mist.mDrag = 3.f;
        }
        // A wall close behind gets most of it
        Surface found;
        if (amount > 0.2f && mFind(position, position + way * 170.f, found))
            mark(Splat, found, osg::Vec3f(0, 0, -1), 9.f + 16.f * amount * (0.6f + 0.4f * any()),
                8.f + 13.f * amount * (0.6f + 0.4f * any()), colour, 200.f, 0.95f, 0.12f);
        if (any() < 0.35f + 0.6f * amount
            && mFind(position + way * 10.f, position + way * (14.f + 30.f * any()) - osg::Vec3f(0, 0, 220), found))
            mark(Splat, found, way, 8.f + 14.f * amount * (0.5f + 0.5f * any()), 6.f + 9.f * amount * (0.5f + 0.5f * any()),
                colour, 200.f, 0.95f, 0.25f);
    }

    void Impacts::pool(const osg::Vec3f& position, float size, const osg::Vec3f& colour)
    {
        Surface found;
        if (mFind(position + osg::Vec3f(0, 0, 25), position - osg::Vec3f(0, 0, 90), found) && found.mNormal.z() > 0.75f)
            mark(Pool, found, anywhere(), size, size * (0.7f + 0.3f * any()), colour, 420.f, 1.f);
    }

    void Impacts::sparks(const osg::Vec3f& position, const osg::Vec3f& away, float amount)
    {
        const osg::Vec3f back = unit(away, osg::Vec3f(0, 0, 1));
        const int count = 22 + static_cast<int>(48.f * amount);
        for (int i = 0; i < count; ++i)
        {
            Particle& spark = add(Spark, position, about(back + osg::Vec3f(0, 0, 0.3f), 0.95f) * (90.f + 420.f * any() * any()),
                osg::Vec4f(1.f, 0.66f, 0.28f, 1.f), 0.22f + 0.22f * any(), 0.f, 0.2f + 0.55f * any() * any());
            spark.mFall = 0.85f;
            spark.mDrag = 1.6f;
        }
        add(Glow, position, osg::Vec3f(), osg::Vec4f(1.f, 0.72f, 0.4f, 1.f), 7.f + 7.f * amount, -40.f, 0.09f);
        flash(position + back * 6.f, osg::Vec3f(1.f, 0.66f, 0.34f) * (0.7f + 0.7f * amount), 190.f, 0.12f, 0.f, false);
    }

    void Impacts::chips(const osg::Vec3f& position, const osg::Vec3f& normal, const osg::Vec3f& colour, float amount,
        bool scratch, const osg::Vec3f& along)
    {
        const osg::Vec3f out = unit(normal);
        for (int i = 0; i < 5 + static_cast<int>(5.f * amount); ++i)
        {
            Particle& dust = add(Puff, position + out * 1.5f + anywhere() * 2.f, about(out, 0.8f) * (12.f + 46.f * any()),
                osg::Vec4f(colour, 0.42f), 3.f + 2.5f * any(), 18.f + 9.f * any(), 0.6f + 0.7f * any());
            dust.mDrag = 3.f;
        }
        for (int i = 0; i < 6 + static_cast<int>(12.f * amount); ++i)
        {
            Particle& chip = add(Shard, position + out, about(out, 0.85f) * (60.f + 170.f * any()),
                osg::Vec4f(colour * (0.6f + 0.5f * any()), 1.f), 0.3f + 0.9f * any() * any(), 0.f, 0.5f + 0.5f * any());
            chip.mFall = 1.f;
            chip.mDrag = 0.5f;
        }
        if (scratch)
            mark(Scratch, Surface{ position, normal }, along, 7.f + 7.f * amount, 1.6f + 1.2f * amount,
                osg::Vec3f(1, 1, 1), 300.f, 0.8f);
    }

    osg::Vec3f Impacts::shine(Element element, const osg::Vec3f& colour)
    {
        switch (element)
        {
            case Element::Fire:
                return osg::Vec3f(1.f, 0.50f, 0.17f);
            case Element::Frost:
                return osg::Vec3f(0.45f, 0.75f, 1.f);
            case Element::Shock:
                return osg::Vec3f(0.62f, 0.68f, 1.f);
            case Element::Poison:
                return osg::Vec3f(0.42f, 0.95f, 0.22f);
            case Element::Arcane:
                break;
        }
        // Never too dark or too pale to be seen
        const float most = std::max({ colour.x(), colour.y(), colour.z(), 0.01f });
        const osg::Vec3f full = colour / most;
        return osg::Vec3f(0.2f + 0.8f * full.x(), 0.2f + 0.8f * full.y(), 0.2f + 0.8f * full.z());
    }

    void Impacts::lightning(const osg::Vec3f& from, const osg::Vec3f& to, float width, float life,
        const osg::Vec3f& colour, int branches)
    {
        const osg::Vec3f whole = to - from;
        const float length = whole.length();
        if (length < 1.f)
            return;
        const int pieces = std::clamp(static_cast<int>(length / 6.f), 5, 18);
        osg::Vec3f last = from;
        for (int i = 1; i <= pieces; ++i)
        {
            const float t = static_cast<float>(i) / pieces;
            osg::Vec3f next = from + whole * t;
            if (i < pieces)
                next += anywhere() * (length * 0.55f / pieces) * (0.4f + any());
            Particle& piece = add(Arc, (last + next) * 0.5f, (next - last) * 0.5f, osg::Vec4f(colour, 1.f),
                width * (1.15f - 0.75f * t), 0.f, life * (0.7f + 0.6f * any()));
            piece.mDrag = -1.f; // stays where it is
            if (branches > 0 && any() < 0.28f)
                lightning(next, next + about(whole, 1.1f) * (length * (0.15f + 0.25f * any())), width * 0.6f, life, colour,
                    branches - 1);
            last = next;
        }
    }

    int Impacts::flash(
        const osg::Vec3f& position, const osg::Vec3f& colour, float radius, float life, float flicker, bool held)
    {
        std::size_t place = 0;
        while (place < mFlashes.size() && mFlashes[place].mPlace->getNumParents() > 0)
            ++place;
        if (place >= 14)
            return -1;
        if (place == mFlashes.size())
        {
            Flash flash;
            flash.mPlace = new osg::PositionAttitudeTransform;
            flash.mSource = new SceneUtil::LightSource;
            flash.mSource->setNodeMask(mLightMask);
            flash.mPlace->addChild(flash.mSource);
            mFlashes.push_back(flash);
        }
        Flash& flash = mFlashes[place];
        SceneUtil::Light light;
        SceneUtil::configureLight(light, radius, false);
        light.setDiffuse(osg::Vec4f());
        light.setSpecular(osg::Vec4f());
        light.setAmbient(osg::Vec4f());
        flash.mSource->setLight(light);
        flash.mSource->setRadius(radius);
        flash.mPlace->setPosition(position);
        flash.mColour = colour;
        flash.mAge = 0.f;
        flash.mLife = life;
        flash.mFlicker = flicker;
        flash.mHeld = held;
        mParent->addChild(flash.mPlace);
        return static_cast<int>(place);
    }

    void Impacts::emit(Element element, const osg::Vec3f& colour, const osg::Vec3f& position, const osg::Vec3f& speed,
        float strength)
    {
        const float big = std::sqrt(std::max(strength, 0.1f));
        switch (element)
        {
            case Element::Fire:
            {
                Particle& flame = add(Flame, position, speed + osg::Vec3f(around() * 14.f, around() * 14.f, 38.f + 40.f * any()),
                    osg::Vec4f(1, 1, 1, 0.9f), (4.6f + 3.2f * any()) * big, 11.f * big, 0.34f + 0.34f * any());
                flame.mDrag = 1.8f;
                if (any() < 0.30f)
                {
                    Particle& ember = add(Spark, position, speed * 0.5f + anywhere() * 50.f + osg::Vec3f(0, 0, 60.f * any()),
                        osg::Vec4f(1.f, 0.55f, 0.18f, 1.f), 0.13f + 0.12f * any(), 0.f, 0.5f + 0.8f * any());
                    ember.mFall = -0.05f;
                    ember.mDrag = 1.6f;
                    ember.mSwirl = 3.f * around();
                }
                if (any() < 0.16f)
                {
                    Particle& smoke = add(Puff, position + osg::Vec3f(0, 0, 6), speed * 0.4f + osg::Vec3f(0, 0, 50.f),
                        osg::Vec4f(0.10f, 0.095f, 0.09f, 0.20f), 4.f * big, 15.f, 0.9f + 0.6f * any());
                    smoke.mDrag = 1.2f;
                }
                break;
            }
            case Element::Frost:
            {
                Particle& mist = add(Puff, position, speed * 0.6f + anywhere() * 14.f - osg::Vec3f(0, 0, 14.f),
                    osg::Vec4f(1.10f, 1.32f, 1.55f, 0.34f), (3.6f + 3.f * any()) * big, 15.f * big, 0.6f + 0.5f * any());
                mist.mDrag = 1.6f;
                if (any() < 0.55f)
                {
                    Particle& crystal = add(any() < 0.5f ? Shard : Glow, position, speed * 0.5f + anywhere() * 46.f,
                        osg::Vec4f(1.05f, 1.3f, 1.6f, 1.f), 0.35f + 0.6f * any(), 0.f, 0.4f + 0.5f * any());
                    crystal.mFall = 0.35f;
                    crystal.mDrag = 1.f;
                }
                break;
            }
            case Element::Shock:
            {
                Particle& spark = add(Spark, position, speed * 0.4f + anywhere() * (70.f + 160.f * any()),
                    osg::Vec4f(0.62f, 0.72f, 1.f, 1.f), 0.2f + 0.2f * any(), 0.f, 0.12f + 0.22f * any());
                spark.mDrag = 3.f;
                if (any() < 0.4f)
                    add(Glow, position, speed * 0.7f, osg::Vec4f(0.35f, 0.42f, 1.f, 0.8f), (4.f + 5.f * any()) * big, -10.f,
                        0.12f);
                break;
            }
            case Element::Poison:
            {
                Particle& fume = add(Puff, position, speed * 0.5f + anywhere() * 16.f + osg::Vec3f(0, 0, 8.f),
                    osg::Vec4f(0.44f, 0.84f, 0.17f, 0.34f), (3.6f + 2.8f * any()) * big, 14.f * big, 0.8f + 0.6f * any());
                fume.mDrag = 1.6f;
                fume.mSwirl = 1.5f * around();
                if (any() < 0.4f)
                {
                    Particle& drop = add(Drop, position, speed * 0.4f + anywhere() * 60.f + osg::Vec3f(0, 0, 40.f),
                        osg::Vec4f(0.34f, 0.70f, 0.09f, 0.95f), 0.4f + 0.5f * any(), 0.f, 0.6f);
                    drop.mFall = 1.f;
                }
                break;
            }
            case Element::Arcane:
            {
                const osg::Vec3f bright = shine(element, colour);
                Particle& mote = add(Glow, position, speed * 0.5f + anywhere() * 24.f + osg::Vec3f(0, 0, 14.f),
                    osg::Vec4f(bright, 1.f), 0.6f + 1.6f * any() * any(), -0.4f, 0.5f + 0.7f * any());
                mote.mDrag = 1.5f;
                mote.mSwirl = 5.f;
                if (any() < 0.45f)
                {
                    Particle& veil = add(Glow, position, speed * 0.6f + anywhere() * 8.f, osg::Vec4f(bright * 0.34f, 1.f),
                        (5.f + 5.f * any()) * big, 5.f, 0.3f + 0.2f * any());
                    veil.mDrag = 2.f;
                }
                break;
            }
        }
    }

    void Impacts::burst(Element element, const osg::Vec3f& colour, const osg::Vec3f& position, float radius)
    {
        const float big = std::clamp(radius, 30.f, 500.f);
        const float size = std::sqrt(big / 60.f);
        const osg::Vec3f bright = shine(element, colour);
        flash(position + osg::Vec3f(0, 0, 14), bright * (1.6f + 0.5f * size), 320.f + big * 3.f,
            element == Element::Shock ? 0.30f : 0.65f, element == Element::Shock ? 1.f : 0.25f, false);
        add(Glow, position, osg::Vec3f(), osg::Vec4f(bright, 1.f), big * 0.55f, big * 0.9f, 0.16f);

        const auto ground = [&](MarkKind kind, float part, const osg::Vec3f& tint, float life, float strength) {
            Surface found;
            const osg::Vec3f start = position + osg::Vec3f(0, 0, 12);
            if (mFind(start, start - osg::Vec3f(0, 0, std::max(big, 60.f) + 40.f), found))
                mark(kind, found, anywhere(), big * part, big * part * (0.85f + 0.15f * any()), tint, life, strength);
            // and up to two walls
            int walls = 0;
            for (int i = 0; i < 6 && walls < 2; ++i)
            {
                const float angle = i * sPi / 3.f + any();
                if (mFind(start, start + osg::Vec3f(std::cos(angle), std::sin(angle), 0.1f) * (big * 0.8f), found)
                    && std::abs(found.mNormal.z()) < 0.7f)
                {
                    mark(kind, found, osg::Vec3f(0, 0, 1), big * part * 0.8f, big * part * 0.7f, tint, life, strength * 0.8f);
                    ++walls;
                }
            }
        };

        switch (element)
        {
            case Element::Fire:
            {
                for (int i = 0; i < 26 + static_cast<int>(14.f * size); ++i)
                {
                    const osg::Vec3f way = anywhere();
                    Particle& flame = add(Flame, position + way * (big * 0.16f * any()),
                        osg::Vec3f(way.x(), way.y(), std::abs(way.z()) * 0.9f + 0.1f) * (big * (1.4f + 3.6f * any())),
                        osg::Vec4f(1, 1, 1, 0.9f), (10.f + 9.f * any()) * size, 46.f * size, 0.30f + 0.55f * any());
                    flame.mDrag = 4.6f;
                }
                for (int i = 0; i < 60 + static_cast<int>(26.f * size); ++i)
                {
                    Particle& ember = add(Spark, position, about(osg::Vec3f(0, 0, 0.6f), 1.2f) * (160.f + 520.f * any()),
                        osg::Vec4f(1.f, 0.58f, 0.2f, 1.f), 0.28f + 0.34f * any(), 0.f, 0.5f + any());
                    ember.mFall = 0.45f;
                    ember.mDrag = 1.7f;
                }
                for (int i = 0; i < 14; ++i)
                {
                    Particle& smoke = add(Puff, position + anywhere() * (big * 0.45f), anywhere() * 40.f + osg::Vec3f(0, 0, 70.f),
                        osg::Vec4f(0.09f, 0.085f, 0.08f, 0.42f), 13.f * size, 26.f * size, 1.4f + 1.3f * any());
                    smoke.mDrag = 1.1f;
                }
                ground(Scorch, 0.75f, osg::Vec3f(1, 1, 1), 260.f, 0.92f);
                break;
            }
            case Element::Frost:
            {
                for (int i = 0; i < 30 + static_cast<int>(12.f * size); ++i)
                {
                    Particle& mist = add(Puff, position + anywhere() * (big * 0.25f), anywhere() * (big * (1.4f + 2.8f * any())),
                        osg::Vec4f(1.15f, 1.38f, 1.62f, 0.42f), 11.f * size, 30.f * size, 0.8f + 0.9f * any());
                    mist.mDrag = 3.4f;
                }
                for (int i = 0; i < 70; ++i)
                {
                    Particle& ice = add(any() < 0.65f ? Shard : Glow, position,
                        about(osg::Vec3f(0, 0, 0.5f), 1.2f) * (110.f + 360.f * any()), osg::Vec4f(1.05f, 1.3f, 1.6f, 1.f),
                        0.5f + 1.5f * any() * any(), 0.f, 0.6f + 0.7f * any());
                    ice.mFall = 0.9f;
                    ice.mDrag = 0.8f;
                }
                ground(Frost, 0.85f, osg::Vec3f(0.86f, 1.f, 1.f), 70.f, 0.95f);
                break;
            }
            case Element::Shock:
            {
                // Strikes again and again within a moment
                for (int wave = 0; wave < 4; ++wave)
                {
                    const float later = wave * 0.09f;
                    const std::size_t first = mParticles.size();
                    for (int i = 0; i < (wave == 0 ? 7 : 4); ++i)
                    {
                        osg::Vec3f end = position + anywhere() * (big * (0.8f + 0.6f * any()));
                        Surface found;
                        if (mFind(position + osg::Vec3f(0, 0, 4), end, found))
                            end = found.mPosition;
                        lightning(position + anywhere() * (wave * 4.f), end, 1.25f * size, 0.12f,
                            osg::Vec3f(0.62f, 0.72f, 1.f), 1);
                    }
                    if (wave > 0)
                        add(Glow, position, osg::Vec3f(), osg::Vec4f(0.4f, 0.48f, 1.f, 0.8f), big * 0.4f, 0.f, 0.08f);
                    for (std::size_t i = first; i < mParticles.size(); ++i)
                        mParticles[i].mAge = -later;
                }
                for (int i = 0; i < 70; ++i)
                    emit(element, colour, position + anywhere() * 4.f, anywhere() * 520.f, 1.6f);
                ground(Scorch, 0.32f, osg::Vec3f(1, 1, 1), 160.f, 0.75f);
                break;
            }
            case Element::Poison:
            {
                for (int i = 0; i < 34; ++i)
                {
                    Particle& fume = add(Puff, position + anywhere() * (big * 0.25f),
                        anywhere() * (big * (1.f + 2.4f * any())) + osg::Vec3f(0, 0, 14), osg::Vec4f(0.42f, 0.80f, 0.16f, 0.50f),
                        10.f * size, 26.f * size, 1.f + 1.1f * any());
                    fume.mDrag = 3.2f;
                    fume.mSwirl = 1.2f * around();
                }
                for (int i = 0; i < 34; ++i)
                {
                    Particle& drop = add(Drop, position, about(osg::Vec3f(0, 0, 0.8f), 1.1f) * (90.f + 230.f * any()),
                        osg::Vec4f(0.30f, 0.62f, 0.08f, 0.95f), 0.4f + 0.9f * any() * any(), 0.f, 0.8f);
                    drop.mFall = 1.f;
                    drop.mDrag = 0.5f;
                }
                ground(Acid, 0.70f, osg::Vec3f(0.62f, 0.80f, 0.34f), 110.f, 0.8f);
                break;
            }
            case Element::Arcane:
            {
                for (int i = 0; i < 90; ++i)
                {
                    const osg::Vec3f way = anywhere();
                    Particle& mote = add(Glow, position + way * 4.f, way * (big * (1.2f + 3.2f * any())),
                        osg::Vec4f(bright, 1.f), 0.9f + 2.6f * any() * any(), -0.8f, 0.6f + 0.9f * any());
                    mote.mDrag = 3.2f;
                    mote.mFall = -0.02f;
                    mote.mSwirl = 4.f;
                }
                for (int i = 0; i < 22; ++i)
                {
                    const osg::Vec3f way = anywhere();
                    Particle& veil = add(Glow, position + way * (big * 0.2f), way * (big * (0.8f + 1.6f * any())),
                        osg::Vec4f(bright * 0.35f, 1.f), 9.f * size, 14.f * size, 0.35f + 0.35f * any());
                    veil.mDrag = 3.f;
                    veil.mSwirl = 3.f;
                }
                break;
            }
        }
    }

    bool Impacts::stream(Element element, const osg::Vec3f& colour, osg::Node* node, const osg::Vec3f& offset,
        const osg::Vec3f& half, float strength, float life, bool light)
    {
        if (node == nullptr || mStreams.size() >= 40)
            return false;
        // The same thing again only goes on for longer
        for (Stream& known : mStreams)
            if (known.mNode.get() == node && known.mElement == element && known.mLife < 1e5f && life < 1e5f)
            {
                known.mLife = std::max(known.mLife, known.mAge + life);
                return false;
            }
        Stream stream;
        stream.mElement = element;
        stream.mColour = colour;
        stream.mNode = node;
        stream.mOffset = offset;
        stream.mHalf = half;
        stream.mStrength = strength;
        stream.mLife = life;
        if (light)
            stream.mFlash = flash(osg::Vec3f(0, 0, -1e6f), shine(element, colour) * (0.55f + 0.55f * strength),
                170.f + 190.f * strength, 0.25f, element == Element::Shock ? 1.f : element == Element::Fire ? 0.45f : 0.1f, true);
        mStreams.push_back(stream);
        return true;
    }

    void Impacts::update(float duration, unsigned int frame, const osg::Vec3f& viewer, const osg::Vec3f& light)
    {
        duration = std::min(duration, 0.1f);
        mTime += duration;
        mTimeUniform->set(mTime);
        mLightUniform->set(light);

        for (Stream& stream : mStreams)
        {
            osg::ref_ptr<osg::Node> node;
            const bool there = stream.mNode.lock(node) && node->getNumParents() > 0;
            stream.mAge += duration;
            if (!there || stream.mAge > stream.mLife)
            {
                stream.mAge = 1e9f;
                if (stream.mFlash >= 0)
                    mFlashes[stream.mFlash].mHeld = false;
                continue;
            }
            const osg::NodePathList paths = node->getParentalNodePaths();
            if (paths.empty() || duration <= 0.f)
                continue;
            const osg::Vec3f middle = osg::Vec3f(osg::computeLocalToWorld(paths[0]).getTrans()) + stream.mOffset;
            if (!stream.mStarted || (middle - stream.mLast).length2() > 400.f * 400.f)
                stream.mLast = middle;
            stream.mStarted = true;
            const osg::Vec3f moved = middle - stream.mLast;
            const osg::Vec3f speed = moved / duration;
            if (stream.mFlash >= 0)
                mFlashes[stream.mFlash].mPlace->setPosition(middle);
            // Far away nobody can see that there is less of it
            const float away = (middle - viewer).length();
            const float often = (stream.mElement == Element::Shock ? 60.f : 85.f) * stream.mStrength
                * std::clamp(1.6f - away / 2600.f, 0.15f, 1.f);
            stream.mDue += often * duration;
            for (; stream.mDue >= 1.f; stream.mDue -= 1.f)
            {
                const osg::Vec3f inside = anywhere() * std::cbrt(any());
                const osg::Vec3f place = stream.mLast + moved * any()
                    + osg::Vec3f(inside.x() * stream.mHalf.x(), inside.y() * stream.mHalf.y(), inside.z() * stream.mHalf.z());
                emit(stream.mElement, stream.mColour, place, speed * 0.12f, stream.mStrength);
            }
            // Small things have a bright heart. It is there for one picture and then made again.
            const float thin = std::min({ stream.mHalf.x(), stream.mHalf.y(), stream.mHalf.z() });
            if (std::max({ stream.mHalf.x(), stream.mHalf.y(), stream.mHalf.z() }) < 8.f)
            {
                const bool fire = stream.mElement == Element::Fire;
                const float fades = std::clamp((stream.mLife - stream.mAge) * 4.f, 0.f, 1.f);
                add(Glow, middle, osg::Vec3f(),
                    osg::Vec4f(shine(stream.mElement, stream.mColour) * (fire ? 0.8f : 1.45f) * fades, 1.f),
                    (thin * (fire ? 1.1f : 1.7f) + 2.f) * (0.9f + 0.2f * any()), 0.f, duration * 1.6f);
            }
            if (stream.mElement == Element::Shock)
            {
                stream.mArcs += duration;
                if (stream.mArcs > 0.04f)
                {
                    stream.mArcs = 0.f;
                    const auto edge = [&](float wide) {
                        const osg::Vec3f way = anywhere() * wide;
                        return middle
                            + osg::Vec3f(way.x() * (stream.mHalf.x() + 5.f), way.y() * (stream.mHalf.y() + 5.f),
                                way.z() * (stream.mHalf.z() + 5.f));
                    };
                    for (int i = 0; i < 2; ++i)
                        lightning(edge(1.f), edge(1.5f), 0.6f + 0.35f * stream.mStrength, 0.07f,
                            osg::Vec3f(0.60f, 0.70f, 1.f), 1);
                }
            }
            stream.mLast = middle;
        }
        std::erase_if(mStreams, [](const Stream& stream) { return stream.mAge > 1e8f; });

        for (Flash& flash : mFlashes)
        {
            if (flash.mPlace->getNumParents() == 0)
                continue;
            if (!flash.mHeld)
                flash.mAge += duration;
            const float left = 1.f - flash.mAge / flash.mLife;
            if (left <= 0.f)
            {
                mParent->removeChild(flash.mPlace);
                continue;
            }
            const float shake = 1.f - flash.mFlicker * 0.55f * any();
            const osg::Vec3f colour = flash.mColour * (left * left * shake);
            flash.mSource->getLight(frame)->setDiffuse(osg::Vec4f(colour, 1.f));
            flash.mSource->getLight(frame)->setSpecular(osg::Vec4f(colour, 1.f));
        }

        for (Particle& particle : mParticles)
        {
            particle.mAge += duration;
            if (particle.mAge < 0.f || particle.mKind == Arc)
                continue;
            particle.mSpeed.z() -= sGravity * particle.mFall * duration;
            particle.mSpeed *= std::exp(-particle.mDrag * duration);
            if (particle.mSwirl != 0.f)
            {
                const float angle = particle.mSwirl * duration;
                const float c = std::cos(angle);
                const float s = std::sin(angle);
                particle.mSpeed.set(particle.mSpeed.x() * c - particle.mSpeed.y() * s,
                    particle.mSpeed.x() * s + particle.mSpeed.y() * c, particle.mSpeed.z());
            }
            particle.mPosition += particle.mSpeed * duration;
            particle.mSize = std::max(particle.mSize + particle.mGrow * duration, 0.f);
        }
        std::erase_if(mParticles, [](const Particle& particle) { return particle.mAge >= particle.mLife; });
        while (!mMarks.empty() && mTime > mMarks.front().mBorn + mMarks.front().mLife)
        {
            mMarks.pop_front();
            mMarksChanged = true;
        }

        if ((viewer - osg::Vec3f(mOrigin)).length2() > sRebase * sRebase)
        {
            mOrigin.set(std::round(viewer.x() / 1000.f) * 1000.0, std::round(viewer.y() / 1000.f) * 1000.0,
                std::round(viewer.z() / 1000.f) * 1000.0);
            mMarksChanged = true;
        }
        mRoot->setPosition(mOrigin);
        mTurn = 1 - mTurn;
        drawParticles(viewer);
        drawMarks();
    }

    void Impacts::drawParticles(const osg::Vec3f& viewer)
    {
        osg::Geometry& geometry = *mParticleGeometry[mTurn];
        mParticleGeometry[1 - mTurn]->setNodeMask(0);
        geometry.setNodeMask(mParticles.empty() ? 0u : mParticleMask);
        if (mParticles.empty())
            return;

        // What covers things has to come from back to front
        std::vector<std::pair<float, const Particle*>> order;
        order.reserve(mParticles.size());
        for (const Particle& particle : mParticles)
            if (particle.mAge >= 0.f)
                order.emplace_back((particle.mPosition - viewer).length2(), &particle);
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

        auto& places = static_cast<osg::Vec3Array&>(*geometry.getVertexArray());
        auto& colours = static_cast<osg::Vec4Array&>(*geometry.getColorArray());
        std::array<osg::Vec4Array*, 3> more;
        for (int i = 0; i < 3; ++i)
            more[i] = static_cast<osg::Vec4Array*>(geometry.getTexCoordArray(i));
        auto& triangles = static_cast<osg::DrawElementsUInt&>(*geometry.getPrimitiveSet(0));
        places.clear();
        colours.clear();
        for (osg::Vec4Array* const array : more)
            array->clear();
        triangles.clear();

        const osg::Vec3f origin(mOrigin);
        for (const auto& [_, particle] : order)
        {
            const osg::Vec3f place = particle->mPosition - origin;
            osg::Vec3f stretch;
            if (particle->mKind == Arc)
                stretch = particle->mSpeed;
            else if (particle->mKind == Drop || particle->mKind == Spark)
                stretch = particle->mSpeed * 0.011f;
            const float age = particle->mAge / particle->mLife;
            const unsigned int first = static_cast<unsigned int>(places.size());
            static constexpr float corners[4][2] = { { -1.f, -1.f }, { 1.f, -1.f }, { 1.f, 1.f }, { -1.f, 1.f } };
            for (const auto& corner : corners)
            {
                const float x = corner[0];
                const float y = corner[1];
                places.push_back(place);
                colours.push_back(particle->mColour);
                more[0]->push_back(osg::Vec4f(x, y, particle->mSize, static_cast<float>(particle->mKind)));
                more[1]->push_back(osg::Vec4f(stretch, particle->mTurn + particle->mAge * (particle->mSeed - 0.5f) * 3.f));
                more[2]->push_back(osg::Vec4f(age, particle->mSeed, particle->mAge, 0.f));
            }
            for (const unsigned int corner : { 0u, 1u, 2u, 0u, 2u, 3u })
                triangles.push_back(first + corner);
        }
        places.dirty();
        colours.dirty();
        for (osg::Vec4Array* const array : more)
            array->dirty();
        triangles.dirty();
    }

    void Impacts::drawMarks()
    {
        if (mMarks.empty())
        {
            mMarkGeometry[0]->setNodeMask(0);
            mMarkGeometry[1]->setNodeMask(0);
            mMarksDrawn = 0;
            return;
        }
        if (mMarksChanged)
        {
            mMarksChanged = false;
            mMarksDrawn = 1 - mMarksDrawn;
            osg::Geometry& geometry = *mMarkGeometry[mMarksDrawn];
            auto& places = static_cast<osg::Vec3Array&>(*geometry.getVertexArray());
            auto& colours = static_cast<osg::Vec4Array&>(*geometry.getColorArray());
            std::array<osg::Vec4Array*, 5> more;
            for (int i = 0; i < 5; ++i)
                more[i] = static_cast<osg::Vec4Array*>(geometry.getTexCoordArray(i));
            auto& triangles = static_cast<osg::DrawElementsUInt&>(*geometry.getPrimitiveSet(0));
            places.clear();
            colours.clear();
            for (osg::Vec4Array* const array : more)
                array->clear();
            triangles.clear();
            const osg::Vec3f origin(mOrigin);
            for (const Mark& mark : mMarks)
            {
                const unsigned int first = static_cast<unsigned int>(places.size());
                const osg::Vec3f across = mark.mNormal ^ mark.mAlong;
                // Deep enough for rough ground, not so deep that it goes through a floor
                const float deep = std::clamp(std::min(mark.mHalfLength, mark.mHalfWidth) * 0.6f, 5.f, 26.f);
                for (int corner = 0; corner < 8; ++corner)
                {
                    const osg::Vec3f at((corner & 1) ? 1.f : -1.f, (corner & 2) ? 1.f : -1.f, (corner & 4) ? 1.f : -1.f);
                    places.push_back(mark.mPosition - origin + mark.mAlong * (at.x() * mark.mHalfLength)
                        + across * (at.y() * mark.mHalfWidth) + mark.mNormal * (at.z() * deep));
                    colours.push_back(osg::Vec4f(mark.mColour, mark.mStrength));
                    more[0]->push_back(osg::Vec4f(at, static_cast<float>(mark.mKind)));
                    more[1]->push_back(osg::Vec4f(mark.mBorn, mark.mLife, mark.mSeed, deep));
                    more[2]->push_back(osg::Vec4f(mark.mHalfLength, mark.mHalfWidth, 0.f, 0.f));
                    more[3]->push_back(osg::Vec4f(mark.mAlong, 0.f));
                    more[4]->push_back(osg::Vec4f(mark.mNormal, 0.f));
                }
                static constexpr unsigned int sides[36] = { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3,
                    3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 };
                for (const unsigned int corner : sides)
                    triangles.push_back(first + corner);
            }
            places.dirty();
            colours.dirty();
            for (osg::Vec4Array* const array : more)
                array->dirty();
            triangles.dirty();
        }
        mMarkGeometry[mMarksDrawn]->setNodeMask(mParticleMask);
        mMarkGeometry[1 - mMarksDrawn]->setNodeMask(0);
    }
}
