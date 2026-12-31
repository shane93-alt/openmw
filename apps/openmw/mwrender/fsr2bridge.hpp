#ifndef OPENMW_MWRENDER_FSR2BRIDGE_H
#define OPENMW_MWRENDER_FSR2BRIDGE_H

#include <memory>
#include <string>

namespace MWRender
{
    /// @brief Keeps AMD's FidelityFX Super Resolution 2 apart from the rest, whose OpenGL headers do not get along with
    /// its own. Everything here has to be called by the thread that draws.
    class Fsr2Bridge
    {
    public:
        struct Input
        {
            unsigned mColor = 0;
            unsigned mOpaqueColor = 0;
            unsigned mDepth = 0;
            unsigned mDepthFormat = 0;
            unsigned mMotion = 0;
            unsigned mOutput = 0;
            float mJitterX = 0.f;
            float mJitterY = 0.f;
            float mMilliseconds = 16.f;
            float mNear = 1.f;
            float mFar = 1000.f;
            float mFovRadians = 1.f;
            float mSharpness = 0.f;
            bool mReset = false;
        };

        /// @return nullptr and a reason when it can't be had here
        static std::unique_ptr<Fsr2Bridge> create(int width, int height, bool reversedDepth, std::string& reason);
        ~Fsr2Bridge();

        /// Always the same size going in and coming out: this only smooths the picture, it does not enlarge it.
        bool dispatch(const Input& input);

        /// Where in its dot a frame looks, in parts of a dot from -0.5 to 0.5
        static void getJitter(int frame, float& x, float& y);

    private:
        struct Impl;
        explicit Fsr2Bridge(std::unique_ptr<Impl> impl);
        std::unique_ptr<Impl> mImpl;
    };
}

#endif
