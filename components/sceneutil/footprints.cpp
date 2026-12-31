#include "footprints.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>

#include <osg/State>
#include <osg/Uniform>

namespace SceneUtil
{
    namespace
    {
        constexpr unsigned char sFlat = 128;
        constexpr float sLife = 170.f;
        constexpr std::size_t sMost = 900;

        int wrap(int at)
        {
            return ((at % Footprints::sSize) + Footprints::sSize) % Footprints::sSize;
        }

        float smooth(float low, float high, float value)
        {
            const float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
            return t * t * (3.f - 2.f * t);
        }

        /// How far outside an oval something is: below 1 is within
        float oval(float x, float y, float wide, float high)
        {
            return std::sqrt(x * x / (wide * wide) + y * y / (high * high));
        }
    }

    /// Brings changed pieces of the picture to the GPU, on the thread that draws
    class Footprints::Upload : public osg::Texture2D::SubloadCallback
    {
    public:
        struct Piece
        {
            int mX;
            int mY;
            int mWidth;
            int mHeight;
            std::vector<unsigned char> mDots;
        };

        void add(Piece&& piece)
        {
            const std::lock_guard<std::mutex> lock(mMutex);
            mPieces.push_back(std::move(piece));
        }

        void load(const osg::Texture2D& /*texture*/, osg::State& /*state*/) const override
        {
            const std::vector<unsigned char> flat(static_cast<std::size_t>(sSize) * sSize, sFlat);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glTexImage2D(
                GL_TEXTURE_2D, 0, GL_LUMINANCE8, sSize, sSize, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, flat.data());
            put();
        }

        void subload(const osg::Texture2D& /*texture*/, osg::State& /*state*/) const override { put(); }

    private:
        mutable std::mutex mMutex;
        mutable std::vector<Piece> mPieces;

        void put() const
        {
            std::vector<Piece> pieces;
            {
                const std::lock_guard<std::mutex> lock(mMutex);
                if (mPieces.empty())
                    return;
                pieces.swap(mPieces);
            }
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            for (const Piece& piece : pieces)
                glTexSubImage2D(GL_TEXTURE_2D, 0, piece.mX, piece.mY, piece.mWidth, piece.mHeight, GL_LUMINANCE,
                    GL_UNSIGNED_BYTE, piece.mDots.data());
        }
    };

    Footprints::Footprints(int textureUnit)
        : mTextureUnit(textureUnit)
        , mPicture(static_cast<std::size_t>(sSize) * sSize, sFlat)
        , mUpload(new Upload)
        , mTexture(new osg::Texture2D)
    {
        mTexture->setTextureSize(sSize, sSize);
        mTexture->setInternalFormat(GL_LUMINANCE8);
        mTexture->setSourceFormat(GL_LUMINANCE);
        mTexture->setSourceType(GL_UNSIGNED_BYTE);
        mTexture->setFilter(osg::Texture::MIN_FILTER, osg::Texture::LINEAR);
        mTexture->setFilter(osg::Texture::MAG_FILTER, osg::Texture::LINEAR);
        mTexture->setWrap(osg::Texture::WRAP_S, osg::Texture::REPEAT);
        mTexture->setWrap(osg::Texture::WRAP_T, osg::Texture::REPEAT);
        mTexture->setUseHardwareMipMapGeneration(false);
        mTexture->setResizeNonPowerOfTwoHint(false);
        mTexture->setDataVariance(osg::Object::DYNAMIC);
        mTexture->setSubloadCallback(mUpload);
    }

    Footprints::~Footprints() = default;

    float Footprints::strength(const Print& print)
    {
        // Sharp for a while, then the edges crumble
        return print.mDepth * (1.f - smooth(0.25f, 1.f, print.mAge / sLife));
    }

    void Footprints::redraw(const osg::Vec2f& middle, float reach)
    {
        const int left = static_cast<int>(std::floor(middle.x() - reach));
        const int bottom = static_cast<int>(std::floor(middle.y() - reach));
        const int size = static_cast<int>(std::ceil(reach * 2.f)) + 1;

        std::vector<float> press(static_cast<std::size_t>(size) * size, 0.f);
        for (const Print& print : mPrints)
        {
            const osg::Vec2f way = print.mPlace - middle;
            const float far = reach + reachOf(print);
            if (std::abs(way.x()) > far || std::abs(way.y()) > far)
                continue;
            const float deep = strength(print);
            if (deep <= 0.01f)
                continue;
            const float s = std::sin(print.mYaw);
            const float c = std::cos(print.mYaw);
            for (int j = 0; j < size; ++j)
            {
                for (int i = 0; i < size; ++i)
                {
                    const float dx = (left + i + 0.5f - print.mPlace.x()) / print.mSize;
                    const float dy = (bottom + j + 0.5f - print.mPlace.y()) / print.mSize;
                    // Along the foot, and across it with the big toe on the inside
                    const float y = dx * s + dy * c;
                    const float x = (dx * c - dy * s) * (print.mLeft ? -1.f : 1.f);
                    if (std::abs(x) > 12.f || std::abs(y) > 19.f)
                        continue;
                    const float ball = oval(x + 0.5f, y - 4.6f, 4.1f, 7.2f);
                    const float heel = oval(x - 0.1f, y + 7.2f, 3.1f, 4.4f);
                    const float arch = oval(x - 0.9f, y + 1.4f, 2.3f, 6.f);
                    const float sole = std::min({ ball, heel, arch + 0.06f });
                    const float inside = 1.f - smooth(0.78f, 1.06f, sole);
                    // Weight rests on the heel and pushes off from the ball
                    const float weight = 0.72f + 0.28f * std::max(1.f - ball, 1.f - heel);
                    const float rim = smooth(0.95f, 1.18f, sole) * (1.f - smooth(1.2f, 1.62f, sole));
                    float& dot = press[static_cast<std::size_t>(j) * size + i];
                    const float here = (rim * 0.34f - inside * weight) * deep;
                    // A foot flattens the rim of an older print, and older prints don't rise within a newer one
                    dot = here < 0.f ? std::min(dot, here) : (dot < 0.f ? dot : std::max(dot, here));
                }
            }
        }

        for (int j = 0; j < size; ++j)
            for (int i = 0; i < size; ++i)
                mPicture[static_cast<std::size_t>(wrap(bottom + j)) * sSize + wrap(left + i)]
                    = static_cast<unsigned char>(std::clamp(
                        sFlat + press[static_cast<std::size_t>(j) * size + i] * 125.f + 0.5f, 0.f, 255.f));

        // The square may lie across the seams of the picture
        for (int y = 0; y < size;)
        {
            const int fromY = wrap(bottom + y);
            const int high = std::min(size - y, sSize - fromY);
            for (int x = 0; x < size;)
            {
                const int fromX = wrap(left + x);
                const int wide = std::min(size - x, sSize - fromX);
                Upload::Piece piece{ fromX, fromY, wide, high, {} };
                piece.mDots.reserve(static_cast<std::size_t>(wide) * high);
                for (int row = 0; row < high; ++row)
                {
                    const auto from = mPicture.begin() + static_cast<std::ptrdiff_t>(fromY + row) * sSize + fromX;
                    piece.mDots.insert(piece.mDots.end(), from, from + wide);
                }
                mUpload->add(std::move(piece));
                x += wide;
            }
            y += high;
        }
    }

    void Footprints::add(const osg::Vec3f& position, float yaw, float size, float depth, bool left)
    {
        Print print;
        print.mPlace.set(position.x(), position.y());
        print.mYaw = yaw;
        print.mSize = size;
        print.mDepth = std::clamp(depth, 0.f, 1.f);
        print.mDrawn = print.mDepth;
        print.mLeft = left;
        // Standing about does not dig a hole
        for (const Print& other : mPrints)
            if ((other.mPlace - print.mPlace).length2() < 9.f && std::abs(other.mYaw - yaw) < 0.3f && other.mAge < 20.f)
                return;
        mPrints.push_back(print);
        if (mPrints.size() > sMost)
        {
            const Print gone = mPrints.front();
            mPrints.pop_front();
            redraw(gone.mPlace, reachOf(gone));
        }
        redraw(print.mPlace, reachOf(print));
    }

    void Footprints::update(const osg::Vec3f& viewer, float duration, float rate, bool outdoors)
    {
        mShow = outdoors ? 1.f : 0.f;
        if (mPrints.empty())
            return;
        for (Print& print : mPrints)
            print.mAge += duration * rate;

        // A few at a time: they change slowly
        for (int i = 0; i < 12 && !mPrints.empty(); ++i)
        {
            if (mNext >= mPrints.size())
                mNext = 0;
            Print& print = mPrints[mNext];
            const float away = std::max(
                std::abs(print.mPlace.x() - viewer.x()), std::abs(print.mPlace.y() - viewer.y()));
            const float now = strength(print);
            if (now <= 0.02f || away > sReach)
            {
                const Print gone = print;
                mPrints.erase(mPrints.begin() + static_cast<std::ptrdiff_t>(mNext));
                redraw(gone.mPlace, reachOf(gone));
                continue;
            }
            if (print.mDrawn - now > 0.05f)
            {
                print.mDrawn = now;
                redraw(print.mPlace, reachOf(print));
            }
            ++mNext;
        }
    }

    void Footprints::clear()
    {
        while (!mPrints.empty())
        {
            const Print gone = mPrints.front();
            mPrints.pop_front();
            redraw(gone.mPlace, reachOf(gone));
        }
        mNext = 0;
    }

    void Footprints::setDefaults(osg::StateSet* stateset) const
    {
        stateset->addUniform(new osg::Uniform("footMap", mTextureUnit));
        stateset->addUniform(new osg::Uniform("footShow", 0.f));
    }

    void Footprints::apply(osg::StateSet* stateset) const
    {
        osg::Uniform* show = stateset->getUniform("footShow");
        if (show == nullptr)
        {
            setDefaults(stateset);
            show = stateset->getUniform("footShow");
        }
        stateset->setTextureAttribute(mTextureUnit, mTexture, osg::StateAttribute::ON);
        show->set(mShow);
    }
}
