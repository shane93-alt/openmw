#include "fsr2bridge.hpp"

#include <cmath>
#include <vector>

#ifdef OPENMW_FSR2
#include <SDL_video.h>

#include <ffx_fsr2.h>
#include <gl/ffx_fsr2_gl.h>
#endif

namespace MWRender
{
    void Fsr2Bridge::getJitter(int frame, float& x, float& y)
    {
        // The Halton sequence, eight places per picture as is usual when nothing is enlarged
        const auto halton = [](int index, int base) {
            float fraction = 1.f;
            float result = 0.f;
            for (int i = index; i > 0; i /= base)
            {
                fraction /= static_cast<float>(base);
                result += fraction * static_cast<float>(i % base);
            }
            return result;
        };
        x = halton(frame % 8 + 1, 2) - 0.5f;
        y = halton(frame % 8 + 1, 3) - 0.5f;
    }

#ifdef OPENMW_FSR2
    struct Fsr2Bridge::Impl
    {
        FfxFsr2Context mContext{};
        std::vector<char> mScratch;
        PFNGLBINDSAMPLERPROC mBindSampler = nullptr;
        PFNGLBINDIMAGETEXTUREPROC mBindImageTexture = nullptr;
        PFNGLUSEPROGRAMPROC mUseProgram = nullptr;
        PFNGLMEMORYBARRIERPROC mMemoryBarrier = nullptr;
        unsigned mWidth = 0;
        unsigned mHeight = 0;
        bool mReversed = true;
    };

    namespace
    {
        ffx_glProc getFunction(const char* name)
        {
            return reinterpret_cast<ffx_glProc>(SDL_GL_GetProcAddress(name));
        }
    }

    Fsr2Bridge::Fsr2Bridge(std::unique_ptr<Impl> impl)
        : mImpl(std::move(impl))
    {
    }

    Fsr2Bridge::~Fsr2Bridge()
    {
        ffxFsr2ContextDestroy(&mImpl->mContext);
    }

    std::unique_ptr<Fsr2Bridge> Fsr2Bridge::create(int width, int height, bool reversedDepth, std::string& reason)
    {
        auto impl = std::make_unique<Impl>();
        impl->mWidth = static_cast<unsigned>(width);
        impl->mHeight = static_cast<unsigned>(height);
        impl->mReversed = reversedDepth;
        impl->mBindSampler = reinterpret_cast<PFNGLBINDSAMPLERPROC>(getFunction("glBindSampler"));
        impl->mBindImageTexture = reinterpret_cast<PFNGLBINDIMAGETEXTUREPROC>(getFunction("glBindImageTexture"));
        impl->mUseProgram = reinterpret_cast<PFNGLUSEPROGRAMPROC>(getFunction("glUseProgram"));
        impl->mMemoryBarrier = reinterpret_cast<PFNGLMEMORYBARRIERPROC>(getFunction("glMemoryBarrier"));
        if (getFunction("glTextureView") == nullptr || getFunction("glSpecializeShader") == nullptr
            || impl->mBindImageTexture == nullptr)
        {
            reason = "OpenGL 4.6 is needed";
            return nullptr;
        }

        FfxFsr2ContextDescription description{};
        impl->mScratch.resize(ffxFsr2GetScratchMemorySizeGL());
        FfxErrorCode error = ffxFsr2GetInterfaceGL(
            &description.callbacks, impl->mScratch.data(), impl->mScratch.size(), getFunction);
        if (error != FFX_OK)
        {
            reason = "no interface, error " + std::to_string(error);
            return nullptr;
        }
        description.device = nullptr;
        description.maxRenderSize = { impl->mWidth, impl->mHeight };
        description.displaySize = { impl->mWidth, impl->mHeight };
        description.flags = FFX_FSR2_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR2_ALLOW_NULL_DEVICE_AND_COMMAND_LIST;
        if (reversedDepth)
            description.flags |= FFX_FSR2_ENABLE_DEPTH_INVERTED;
        error = ffxFsr2ContextCreate(&impl->mContext, &description);
        if (error != FFX_OK)
        {
            reason = "no context, error " + std::to_string(error);
            return nullptr;
        }
        return std::unique_ptr<Fsr2Bridge>(new Fsr2Bridge(std::move(impl)));
    }

    bool Fsr2Bridge::dispatch(const Input& input)
    {
        const unsigned width = mImpl->mWidth;
        const unsigned height = mImpl->mHeight;
        FfxFsr2DispatchDescription description{};
        description.color = ffxGetTextureResourceGL(input.mColor, width, height, GL_RGBA16F);
        description.depth = ffxGetTextureResourceGL(input.mDepth, width, height, input.mDepthFormat);
        description.motionVectors = ffxGetTextureResourceGL(input.mMotion, width, height, GL_RG16F);
        description.output = ffxGetTextureResourceGL(input.mOutput, width, height, GL_RGBA16F);
        description.colorOpaqueOnly = ffxGetTextureResourceGL(input.mOpaqueColor, width, height, GL_RGBA16F);
        description.enableAutoReactive = true;
        description.autoTcThreshold = 0.05f;
        description.autoTcScale = 1.f;
        description.autoReactiveScale = 5.f;
        description.autoReactiveMax = 0.9f;
        description.jitterOffset = { input.mJitterX, input.mJitterY };
        description.motionVectorScale = { static_cast<float>(width), static_cast<float>(height) };
        description.renderSize = { width, height };
        description.enableSharpening = input.mSharpness > 0.f;
        description.sharpness = input.mSharpness;
        description.frameTimeDelta = input.mMilliseconds;
        description.preExposure = 1.f;
        description.reset = input.mReset;
        description.cameraNear = mImpl->mReversed ? input.mFar : input.mNear;
        description.cameraFar = mImpl->mReversed ? input.mNear : input.mFar;
        description.cameraFovAngleVertical = input.mFovRadians;
        description.viewSpaceToMetersFactor = 1.f / 70.f;
        description.deviceDepthNegativeOneToOne = !mImpl->mReversed;
        const FfxErrorCode error = ffxFsr2ContextDispatch(&mImpl->mContext, &description);

        // Whatever is left bound would change how everything after this is drawn
        for (unsigned unit = 0; unit < 32; ++unit)
            mImpl->mBindSampler(unit, 0);
        for (unsigned unit = 0; unit < 8; ++unit)
            mImpl->mBindImageTexture(unit, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA16F);
        mImpl->mUseProgram(0);
        mImpl->mMemoryBarrier(GL_ALL_BARRIER_BITS);
        return error == FFX_OK;
    }
#else
    struct Fsr2Bridge::Impl
    {
    };

    Fsr2Bridge::Fsr2Bridge(std::unique_ptr<Impl> impl)
        : mImpl(std::move(impl))
    {
    }

    Fsr2Bridge::~Fsr2Bridge() = default;

    std::unique_ptr<Fsr2Bridge> Fsr2Bridge::create(int, int, bool, std::string& reason)
    {
        reason = "this engine was built without it";
        return nullptr;
    }

    bool Fsr2Bridge::dispatch(const Input&)
    {
        return false;
    }
#endif
}
