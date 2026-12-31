#ifndef OPENMW_MWRENDER_STEADYPICTURE_H
#define OPENMW_MWRENDER_STEADYPICTURE_H

#include <array>
#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

#include <osg/FrameBufferObject>
#include <osg/Matrixd>
#include <osg/RenderInfo>
#include <osg/StateSet>
#include <osg/Texture2D>
#include <osg/Uniform>
#include <osg/Vec2f>
#include <osg/Vec3f>
#include <osg/Vec4f>
#include <osg/ref_ptr>

namespace Shader
{
    class ShaderManager;
}

namespace MWRender
{
    class Fsr2Bridge;

    /// @brief Smooth edges and calm leaves from many frames instead of many samples, at full resolution.
    /// @par Works out for every dot of the picture where that same spot was a frame ago: from the depth for all that
    /// stands still, and from a list of movers for people and creatures. FSR 2 does the rest.
    class SteadyPicture
    {
    public:
        // Keep in sync with motion.frag
        static constexpr std::size_t sMostMovers = 24;

        /// Somebody who moved. The place is relative to nothing, the move is where they are now minus where they were.
        struct Mover
        {
            osg::Vec3d mPlace;
            osg::Vec3d mMove;
            float mRadius = 0.f;
            float mHeight = 0.f;
            float mTurn = 0.f;
        };

        struct Moment
        {
            osg::Matrixd mView;
            osg::Matrixd mProjection;
            osg::Vec2f mJitter;
            std::vector<Mover> mMovers;
            double mTime = 0.0;
            float mNear = 1.f;
            float mFar = 1000.f;
            float mFov = 1.f;
            bool mFresh = false;
        };

        explicit SteadyPicture(Shader::ShaderManager& shaderManager);
        ~SteadyPicture();

        /// If not, nothing should shake the camera for it
        bool isWorking() const { return !mFailed; }

        /// Set before the frame is drawn
        void setMoment(std::size_t frameId, Moment moment) { mMoments[frameId] = std::move(moment); }

        /// Called by the thread that draws. Returns the finished picture, or the one it was given if it can't.
        osg::Texture* draw(osg::RenderInfo& renderInfo, std::size_t frameId, osg::Texture* scene,
            osg::Texture* opaqueScene, osg::Texture* depth, const std::function<void()>& drawTriangle);

    private:
        void prepare(int width, int height);

        std::array<Moment, 2> mMoments;
        Moment mLast;
        bool mHasLast = false;

        osg::ref_ptr<osg::StateSet> mStateSet;
        osg::ref_ptr<osg::Uniform> mInverseProjection;
        osg::ref_ptr<osg::Uniform> mToWorld;
        osg::ref_ptr<osg::Uniform> mFromWorldBefore;
        osg::ref_ptr<osg::Uniform> mEyeMove;
        osg::ref_ptr<osg::Uniform> mJitterUniform;
        osg::ref_ptr<osg::Uniform> mMoverCount;
        osg::ref_ptr<osg::Uniform> mMoverPlace;
        osg::ref_ptr<osg::Uniform> mMoverMove;
        osg::ref_ptr<osg::Uniform> mMoverShape;

        osg::ref_ptr<osg::Texture2D> mMotion;
        osg::ref_ptr<osg::Texture2D> mOutput;
        osg::ref_ptr<osg::FrameBufferObject> mMotionFbo;
        osg::ref_ptr<osg::FrameBufferObject> mOutputFbo;
        std::unique_ptr<Fsr2Bridge> mFsr;
        std::atomic<bool> mFailed{ false };
        int mWidth = 0;
        int mHeight = 0;
    };
}

#endif
