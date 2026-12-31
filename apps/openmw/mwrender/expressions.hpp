#ifndef OPENMW_MWRENDER_EXPRESSIONS_H
#define OPENMW_MWRENDER_EXPRESSIONS_H

#include <array>
#include <vector>

#include <osg/ref_ptr>

namespace osg
{
    class Node;
}

namespace SceneUtil
{
    class MorphGeometry;
}

namespace MWRender
{
    /// @brief More for a face to do than talking and blinking.
    /// @par Heads know how to open the mouth and how to close the eyes. That tells where the mouth and the eyes are, and
    /// from there it follows where the corners of the mouth, the cheeks and the brows have to go for a smile or a frown.
    class Expressions
    {
    public:
        enum Shape
        {
            Smile,
            Sad,
            Anger,
            Raised,
            Pain,
            Round,
            Wide,
            /// The two that the head came with, on top of what its own animation does
            Open,
            Shut,
            Count
        };

        struct Times
        {
            float mTalkStart = 0.f;
            float mTalkStop = 0.f;
            float mBlinkStart = 0.f;
            float mBlinkStop = 0.f;
        };

        Expressions();
        ~Expressions();

        /// @param head the node with the head in it
        void attach(osg::Node& head, const Times& times);

        void set(const std::array<float, Count>& weights);

        /// How much the eyes of this head can narrow before they look shut, from 0 to 1
        float getEyeRoom() const { return mEyeRoom; }

    private:
        struct Part
        {
            osg::ref_ptr<SceneUtil::MorphGeometry> mGeometry;
            std::size_t mFirst = 0;
        };

        std::vector<Part> mParts;
        std::array<float, Count> mWeights{};
        float mEyeRoom = 1.f;
    };
}

#endif
