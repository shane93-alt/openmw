#include "groundmap.hpp"

#include "footprints.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

#include <osg/Uniform>

#include <components/debug/debuglog.hpp>

namespace SceneUtil
{
    int GroundMap::sTextureUnit = -1;

    GroundMap::GroundMap(int textureUnit)
        : mTextureUnit(textureUnit)
    {
        sTextureUnit = textureUnit;
    }

    GroundMap::~GroundMap()
    {
        finish();
    }

    void GroundMap::finish()
    {
        mPainter = nullptr;
        if (mNext.valid())
            mNext.wait();
    }

    void GroundMap::forget()
    {
        mKnown = false;
        mStrength = 0.f;
        mStale = mNext.valid();
    }

    void GroundMap::update(const osg::Vec3f& position, bool outdoors)
    {
        if (mNext.valid() && mNext.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            try
            {
                Picture picture = mNext.get();
                if (!mStale && picture.mImage)
                {
                    osg::ref_ptr<osg::Texture2D> texture = new osg::Texture2D(picture.mImage);
                    texture->setInternalFormat(GL_RGBA32F_ARB);
                    texture->setSourceFormat(GL_RGBA);
                    texture->setSourceType(GL_FLOAT);
                    texture->setFilter(osg::Texture::MIN_FILTER, osg::Texture::LINEAR);
                    texture->setFilter(osg::Texture::MAG_FILTER, osg::Texture::LINEAR);
                    texture->setWrap(osg::Texture::WRAP_S, osg::Texture::CLAMP_TO_EDGE);
                    texture->setWrap(osg::Texture::WRAP_T, osg::Texture::CLAMP_TO_EDGE);
                    texture->setResizeNonPowerOfTwoHint(false);
                    texture->setUseHardwareMipMapGeneration(false);
                    texture->setUnRefImageDataAfterApply(true);
                    mTexture = std::move(texture);
                    mCellX = picture.mCellX;
                    mCellY = picture.mCellY;
                    mKnown = true;
                }
            }
            catch (const std::exception& e)
            {
                Log(Debug::Warning) << "Ground map: " << e.what();
                mPainter = nullptr;
            }
            mStale = false;
        }

        mStrength = outdoors && mKnown ? 1.f : 0.f;
        if (!outdoors || !mPainter || mNext.valid())
            return;

        // Move on only when the player is well inside another cell, not on every step across a border
        const auto wanted = [&](float at, int now) {
            const float cell = at / sCellSize;
            if (mKnown && cell > static_cast<float>(now) - 0.15f && cell < static_cast<float>(now) + 1.15f)
                return now;
            return static_cast<int>(std::floor(cell));
        };
        const int x = wanted(position.x(), mCellX);
        const int y = wanted(position.y(), mCellY);
        if (mKnown && x == mCellX && y == mCellY)
            return;
        mNext = std::async(std::launch::async, [painter = mPainter, x, y] {
            Picture picture;
            picture.mCellX = x;
            picture.mCellY = y;
            picture.mImage = painter(x, y);
            return picture;
        });
    }

    void GroundMap::setDefaults(osg::StateSet* stateset)
    {
        if (sTextureUnit < 0)
            return;
        stateset->addUniform(new osg::Uniform("groundMap", sTextureUnit));
        stateset->addUniform(new osg::Uniform("groundOrigin", osg::Vec3f(0, 0, 0)));
    }

    void GroundMap::apply(osg::StateSet* stateset) const
    {
        if (mFootprints)
            mFootprints->apply(stateset);
        if (mTexture)
            stateset->setTextureAttribute(mTextureUnit, mTexture, osg::StateAttribute::ON);
        stateset->getUniform("groundOrigin")
            ->set(osg::Vec3f((mCellX - 1) * sCellSize, (mCellY - 1) * sCellSize, mTexture ? mStrength : 0.f));
    }
}
