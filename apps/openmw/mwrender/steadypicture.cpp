#include "steadypicture.hpp"

#include <algorithm>
#include <cmath>

#include <osg/GLExtensions>
#include <osg/State>

#include <components/debug/debuglog.hpp>
#include <components/sceneutil/depth.hpp>
#include <components/settings/values.hpp>
#include <components/shader/shadermanager.hpp>

#include "fsr2bridge.hpp"

#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_RG16F
#define GL_RG16F 0x822F
#endif
#ifndef GL_RG
#define GL_RG 0x8227
#endif

namespace MWRender
{
    namespace
    {
        osg::ref_ptr<osg::Texture2D> createTexture(int width, int height, GLenum internal, GLenum format)
        {
            osg::ref_ptr<osg::Texture2D> texture = new osg::Texture2D;
            texture->setTextureSize(width, height);
            texture->setInternalFormat(internal);
            texture->setSourceFormat(format);
            texture->setSourceType(GL_HALF_FLOAT);
            texture->setFilter(osg::Texture::MIN_FILTER, osg::Texture::LINEAR);
            texture->setFilter(osg::Texture::MAG_FILTER, osg::Texture::LINEAR);
            texture->setWrap(osg::Texture::WRAP_S, osg::Texture::CLAMP_TO_EDGE);
            texture->setWrap(osg::Texture::WRAP_T, osg::Texture::CLAMP_TO_EDGE);
            texture->setResizeNonPowerOfTwoHint(false);
            texture->setUseHardwareMipMapGeneration(false);
            return texture;
        }

        osg::Matrixd onlyTurn(osg::Matrixd matrix)
        {
            matrix.setTrans(osg::Vec3d());
            return matrix;
        }
    }

    SteadyPicture::SteadyPicture(Shader::ShaderManager& shaderManager)
        : mStateSet(new osg::StateSet)
        , mInverseProjection(new osg::Uniform("inverseProjection", osg::Matrixf()))
        , mToWorld(new osg::Uniform("toWorld", osg::Matrixf()))
        , mFromWorldBefore(new osg::Uniform("fromWorldBefore", osg::Matrixf()))
        , mEyeMove(new osg::Uniform("eyeMove", osg::Vec3f()))
        , mJitterUniform(new osg::Uniform("jitter", osg::Vec2f()))
        , mMoverCount(new osg::Uniform("moverCount", 0))
        , mMoverPlace(new osg::Uniform(osg::Uniform::FLOAT_VEC4, "moverPlace", sMostMovers))
        , mMoverMove(new osg::Uniform(osg::Uniform::FLOAT_VEC4, "moverMove", sMostMovers))
        , mMoverShape(new osg::Uniform(osg::Uniform::FLOAT, "moverTurn", sMostMovers))
    {
        mStateSet->setAttributeAndModes(shaderManager.getProgram("motion"));
        mStateSet->setMode(GL_BLEND, osg::StateAttribute::OFF);
        mStateSet->setMode(GL_DEPTH_TEST, osg::StateAttribute::OFF);
        mStateSet->addUniform(new osg::Uniform("depthMap", 0));
        for (osg::Uniform* uniform : { mInverseProjection.get(), mToWorld.get(), mFromWorldBefore.get(), mEyeMove.get(),
                 mJitterUniform.get(), mMoverCount.get(), mMoverPlace.get(), mMoverMove.get(), mMoverShape.get() })
            mStateSet->addUniform(uniform);
    }

    SteadyPicture::~SteadyPicture() = default;

    void SteadyPicture::prepare(int width, int height)
    {
        mWidth = width;
        mHeight = height;
        mHasLast = false;
        mFsr.reset();
        std::string reason;
        mFsr = Fsr2Bridge::create(width, height, SceneUtil::AutoDepth::isReversed(), reason);
        if (mFsr == nullptr)
        {
            mFailed = true;
            Log(Debug::Warning) << "FSR 2 is not available: " << reason;
            return;
        }
        Log(Debug::Info) << "FSR 2 smooths the picture at " << width << "x" << height;
        mMotion = createTexture(width, height, GL_RG16F, GL_RG);
        mMotion->setFilter(osg::Texture::MIN_FILTER, osg::Texture::NEAREST);
        mMotion->setFilter(osg::Texture::MAG_FILTER, osg::Texture::NEAREST);
        mOutput = createTexture(width, height, GL_RGBA16F, GL_RGBA);
        mMotionFbo = new osg::FrameBufferObject;
        mMotionFbo->setAttachment(osg::Camera::COLOR_BUFFER0, osg::FrameBufferAttachment(mMotion));
        // Only so that the texture exists before anything is written to it
        mOutputFbo = new osg::FrameBufferObject;
        mOutputFbo->setAttachment(osg::Camera::COLOR_BUFFER0, osg::FrameBufferAttachment(mOutput));
    }

    osg::Texture* SteadyPicture::draw(osg::RenderInfo& renderInfo, std::size_t frameId, osg::Texture* scene,
        osg::Texture* opaqueScene, osg::Texture* depth, const std::function<void()>& drawTriangle)
    {
        const Moment now = mMoments[frameId];
        if (mFailed || !now.mFresh || scene == nullptr || opaqueScene == nullptr || depth == nullptr)
            return scene;
        mMoments[frameId].mFresh = false;

        osg::State& state = *renderInfo.getState();
        const unsigned id = state.getContextID();
        if (scene->getTextureWidth() != mWidth || scene->getTextureHeight() != mHeight)
        {
            prepare(scene->getTextureWidth(), scene->getTextureHeight());
            if (mFailed)
                return scene;
            mOutputFbo->apply(state, osg::FrameBufferObject::DRAW_FRAMEBUFFER);
        }

        const osg::Vec3d eye = osg::Matrixd::inverse(now.mView).getTrans();
        const osg::Vec3d eyeBefore = mHasLast ? osg::Matrixd::inverse(mLast.mView).getTrans() : eye;
        const bool jumped = !mHasLast || (eye - eyeBefore).length() > 1500.0 || now.mTime - mLast.mTime > 1.0;
        const Moment& before = jumped ? now : mLast;

        // All around the eye, where numbers are small
        mInverseProjection->set(osg::Matrixf(osg::Matrixd::inverse(now.mProjection)));
        mToWorld->set(osg::Matrixf(osg::Matrixd::inverse(onlyTurn(now.mView))));
        mFromWorldBefore->set(osg::Matrixf(onlyTurn(before.mView) * before.mProjection));
        mEyeMove->set(osg::Vec3f(jumped ? osg::Vec3d() : eye - eyeBefore));
        mJitterUniform->set(osg::Vec2f(
            now.mJitter.x() * 2.f / static_cast<float>(mWidth), now.mJitter.y() * 2.f / static_cast<float>(mHeight)));
        const std::size_t count = jumped ? 0 : std::min(now.mMovers.size(), sMostMovers);
        mMoverCount->set(static_cast<int>(count));
        for (std::size_t i = 0; i < count; ++i)
        {
            const Mover& mover = now.mMovers[i];
            const unsigned slot = static_cast<unsigned>(i);
            mMoverPlace->setElement(slot, osg::Vec4f(osg::Vec3f(mover.mPlace - eye), mover.mRadius));
            mMoverMove->setElement(slot, osg::Vec4f(osg::Vec3f(mover.mMove), mover.mHeight));
            mMoverShape->setElement(slot, mover.mTurn);
        }

        mMotionFbo->apply(state, osg::FrameBufferObject::DRAW_FRAMEBUFFER);
        glViewport(0, 0, mWidth, mHeight);
        state.haveAppliedAttribute(osg::StateAttribute::VIEWPORT);
        mStateSet->setTextureAttribute(0, depth);
        state.pushStateSet(mStateSet);
        state.apply();
        drawTriangle();
        state.popStateSet();

        const auto handle = [&](osg::Texture* texture) {
            osg::Texture::TextureObject* object = texture->getTextureObject(id);
            if (object == nullptr)
            {
                state.setActiveTextureUnit(0);
                texture->apply(state);
                object = texture->getTextureObject(id);
            }
            return object != nullptr ? object->id() : 0u;
        };

        Fsr2Bridge::Input input;
        input.mColor = handle(scene);
        input.mOpaqueColor = handle(opaqueScene);
        input.mDepth = handle(depth);
        input.mDepthFormat = 0x8CAD; // GL_DEPTH32F_STENCIL8, which says no more than that it is a depth
        input.mMotion = handle(mMotion);
        input.mOutput = handle(mOutput);
        input.mJitterX = now.mJitter.x();
        input.mJitterY = now.mJitter.y();
        input.mMilliseconds = static_cast<float>(std::clamp((now.mTime - mLast.mTime) * 1000.0, 1.0, 100.0));
        input.mNear = now.mNear;
        input.mFar = now.mFar;
        input.mFovRadians = now.mFov;
        input.mSharpness = Settings::video().mSteadySharpness;
        input.mReset = jumped;
        const bool done = mFsr->dispatch(input);

        // It has its own ways with OpenGL, and the state here knows nothing of them
        state.setLastAppliedProgramObject(nullptr);
        state.dirtyAllModes();
        state.dirtyAllAttributes();
        state.setActiveTextureUnit(0);

        mLast = now;
        mHasLast = true;
        if (!done)
        {
            Log(Debug::Warning) << "FSR 2 failed, going on without it";
            mFailed = true;
            return scene;
        }
        return mOutput;
    }
}
