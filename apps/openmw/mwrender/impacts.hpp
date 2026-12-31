#ifndef OPENMW_MWRENDER_IMPACTS_H
#define OPENMW_MWRENDER_IMPACTS_H

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <random>
#include <vector>

#include <osg/Matrixf>
#include <osg/PositionAttitudeTransform>
#include <osg/Texture2D>
#include <osg/Uniform>
#include <osg/Vec3f>
#include <osg/Vec4f>
#include <osg/observer_ptr>
#include <osg/ref_ptr>

namespace osg
{
    class Geometry;
    class Group;
}

namespace SceneUtil
{
    class LightSource;
}

namespace Shader
{
    class ShaderManager;
}

namespace MWRender
{
    /// @brief What fights and spells leave behind: drops of blood and the stains they make, sparks, dust, flames, frost,
    /// lightning, and the light all of that gives.
    /// @par Everything that flies is a small picture that turns to the viewer and is painted by the shader. Everything
    /// that sticks is a box: whatever the scene has inside of it takes the stain, stones, stairs and shoes alike.
    class Impacts
    {
    public:
        /// Keep in sync with impact.vert and impact.frag
        enum Kind : std::uint8_t
        {
            Drop,
            Puff,
            Spark,
            Flame,
            Glow,
            Arc,
            Shard
        };

        /// Keep in sync with mark.frag
        enum MarkKind : std::uint8_t
        {
            Splat,
            Pool,
            Scorch,
            Frost,
            Scratch,
            Acid
        };

        enum class Element
        {
            Fire,
            Frost,
            Shock,
            Poison,
            Arcane
        };

        struct Surface
        {
            osg::Vec3f mPosition;
            osg::Vec3f mNormal;
        };

        /// Finds the first wall or floor between two places
        using Finder = std::function<bool(const osg::Vec3f& from, const osg::Vec3f& to, Surface& found)>;

        Impacts(osg::Group* parent, Shader::ShaderManager& shaderManager, unsigned int particleMask,
            unsigned int lightMask, Finder finder);
        ~Impacts();

        Impacts(const Impacts&) = delete;
        Impacts& operator=(const Impacts&) = delete;

        /// @param away the way the blow went
        /// @param amount from 0 to 1
        void blood(const osg::Vec3f& position, const osg::Vec3f& away, float amount, const osg::Vec3f& colour);
        /// Blood that gathers below somebody who will not get up again
        void pool(const osg::Vec3f& position, float size, const osg::Vec3f& colour);
        void sparks(const osg::Vec3f& position, const osg::Vec3f& away, float amount);
        /// Dust and chips where something hard met a wall, wood or the ground
        void chips(const osg::Vec3f& position, const osg::Vec3f& normal, const osg::Vec3f& colour, float amount,
            bool scratch, const osg::Vec3f& along);

        /// Something of that element going off
        void burst(Element element, const osg::Vec3f& colour, const osg::Vec3f& position, float radius);
        /// Something of that element going on, around a place that moves
        /// @param half the size of the space it fills
        /// @param strength 1 for a hand that casts
        /// @return false if it only went on for longer
        bool stream(Element element, const osg::Vec3f& colour, osg::Node* node, const osg::Vec3f& offset,
            const osg::Vec3f& half, float strength, float life, bool light);

        void update(float duration, unsigned int frame, const osg::Vec3f& viewer, const osg::Vec3f& light);

        void clear();

    private:
        struct Particle
        {
            osg::Vec3f mPosition;
            osg::Vec3f mSpeed;
            osg::Vec4f mColour;
            float mSize = 1.f;
            /// Added to the size every second
            float mGrow = 0.f;
            float mAge = 0.f;
            float mLife = 1.f;
            float mDrag = 0.f;
            float mFall = 0.f;
            /// Turning strength around the vertical, for things that swirl
            float mSwirl = 0.f;
            float mTurn = 0.f;
            float mSeed = 0.f;
            Kind mKind = Puff;
        };

        struct Mark
        {
            osg::Vec3f mPosition;
            osg::Vec3f mNormal;
            osg::Vec3f mAlong;
            osg::Vec3f mColour;
            float mHalfLength = 1.f;
            float mHalfWidth = 1.f;
            float mBorn = 0.f;
            float mLife = 100.f;
            float mSeed = 0.f;
            float mStrength = 1.f;
            MarkKind mKind = Splat;
        };

        struct Flash
        {
            osg::ref_ptr<osg::PositionAttitudeTransform> mPlace;
            osg::ref_ptr<SceneUtil::LightSource> mSource;
            osg::Vec3f mColour;
            float mAge = 0.f;
            float mLife = 1.f;
            float mFlicker = 0.f;
            /// Shines as long as somebody says so
            bool mHeld = false;
        };

        struct Stream
        {
            Element mElement;
            osg::Vec3f mColour;
            osg::observer_ptr<osg::Node> mNode;
            osg::Vec3f mOffset;
            osg::Vec3f mHalf;
            osg::Vec3f mLast;
            float mStrength = 1.f;
            float mAge = 0.f;
            float mLife = 1.f;
            float mDue = 0.f;
            float mArcs = 0.f;
            int mFlash = -1;
            bool mStarted = false;
        };

        float any() { return mAny(mRandom); }
        float around() { return mAny(mRandom) * 2.f - 1.f; }
        osg::Vec3f anywhere();
        /// Somewhere around a way, within an opening from 0 to 1
        osg::Vec3f about(const osg::Vec3f& way, float open);

        Particle& add(Kind kind, const osg::Vec3f& position, const osg::Vec3f& speed, const osg::Vec4f& colour, float size,
            float grow, float life);
        void mark(MarkKind kind, const Surface& surface, const osg::Vec3f& along, float halfLength, float halfWidth,
            const osg::Vec3f& colour, float life, float strength, float later = 0.f);
        void lightning(const osg::Vec3f& from, const osg::Vec3f& to, float width, float life, const osg::Vec3f& colour,
            int branches);
        int flash(const osg::Vec3f& position, const osg::Vec3f& colour, float radius, float life, float flicker, bool held);
        void emit(Element element, const osg::Vec3f& colour, const osg::Vec3f& position, const osg::Vec3f& speed,
            float strength);
        static osg::Vec3f shine(Element element, const osg::Vec3f& colour);
        void drawParticles(const osg::Vec3f& viewer);
        void drawMarks();

        osg::ref_ptr<osg::Group> mParent;
        unsigned int mParticleMask;
        unsigned int mLightMask;
        Finder mFind;
        std::mt19937 mRandom;
        std::uniform_real_distribution<float> mAny{ 0.f, 1.f };

        /// Numbers stay small around here
        osg::Vec3d mOrigin;
        osg::ref_ptr<osg::PositionAttitudeTransform> mRoot;
        std::array<osg::ref_ptr<osg::Geometry>, 2> mParticleGeometry;
        std::array<osg::ref_ptr<osg::Geometry>, 2> mMarkGeometry;
        int mTurn = 0;
        osg::ref_ptr<osg::Uniform> mLightUniform;
        osg::ref_ptr<osg::Uniform> mTimeUniform;

        std::vector<Particle> mParticles;
        std::deque<Mark> mMarks;
        std::vector<Flash> mFlashes;
        std::vector<Stream> mStreams;
        float mTime = 0.f;
        bool mMarksChanged = true;
        int mMarksDrawn = 0;
    };
}

#endif
