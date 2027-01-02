#include "lampshadows.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include <osg/ClipControl>
#include <osg/Depth>
#include <osg/Image>
#include <osg/PolygonOffset>
#include <osg/Program>
#include <osg/Uniform>
#include <osgUtil/CullVisitor>

#include <components/sceneutil/glextensions.hpp>
#include <components/sceneutil/nodecallback.hpp>
#include <components/shader/shadermanager.hpp>

namespace SceneUtil
{
    namespace
    {
        constexpr const char* sCameraName = "LampShadowCamera";

        // Distance from the viewer where lamp shadows start to fade and where they are gone
        constexpr float sFadeStart = 1600.f;
        constexpr float sFadeEnd = 2200.f;

        const std::array<osg::Vec3f, LampShadows::sFaces> sForward = {
            osg::Vec3f(1, 0, 0),
            osg::Vec3f(-1, 0, 0),
            osg::Vec3f(0, 1, 0),
            osg::Vec3f(0, -1, 0),
            osg::Vec3f(0, 0, 1),
            osg::Vec3f(0, 0, -1),
        };

        const std::array<osg::Vec3f, LampShadows::sFaces> sUp = {
            osg::Vec3f(0, 0, 1),
            osg::Vec3f(0, 0, 1),
            osg::Vec3f(0, 0, 1),
            osg::Vec3f(0, 0, 1),
            osg::Vec3f(0, 1, 0),
            osg::Vec3f(0, 1, 0),
        };

        // The scene is drawn from here rather than being a child of the camera, so it isn't updated more than once
        class DrawSceneCallback : public NodeCallback<DrawSceneCallback, osg::Node*, osgUtil::CullVisitor*>
        {
        public:
            explicit DrawSceneCallback(osg::Group* scene)
                : mScene(scene)
            {
            }

            void operator()(osg::Node* node, osgUtil::CullVisitor* cv) { mScene->accept(*cv); }

        private:
            osg::ref_ptr<osg::Group> mScene;
        };

        class ExcludeCallback : public NodeCallback<ExcludeCallback, osg::Node*, osgUtil::CullVisitor*>
        {
        public:
            void operator()(osg::Node* node, osgUtil::CullVisitor* cv)
            {
                const osg::Camera* camera = cv->getCurrentCamera();
                if (camera != nullptr && camera->getName() == sCameraName)
                    return;
                traverse(node, cv);
            }
        };
    }

    osg::ref_ptr<osg::StateSet> LampShadows::createCastingStateSet(Shader::ShaderManager& shaderManager)
    {
        osg::ref_ptr<osg::StateSet> casting = new osg::StateSet;
        const std::string useGPUShader4 = SceneUtil::getGLExtensions().isGpuShader4Supported ? "1" : "0";
        casting->setAttributeAndModes(
            shaderManager.getProgram(shaderManager.getShader("lampshadow.vert"),
                shaderManager.getShader("shadowcasting.frag",
                    { { "alphaFunc", std::to_string(GL_ALWAYS) }, { "alphaToCoverage", "0" }, { "adjustCoverage", "1" },
                        { "useGPUShader4", useGPUShader4 } })),
            osg::StateAttribute::ON | osg::StateAttribute::OVERRIDE);

        // Bound where an object has no texture of its own
        osg::ref_ptr<osg::Image> white = new osg::Image;
        white->allocateImage(1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE);
        std::fill_n(white->data(), 4, static_cast<unsigned char>(255));
        casting->setTextureAttribute(0, new osg::Texture2D(white), osg::StateAttribute::ON);
        casting->addUniform(new osg::Uniform("diffuseMap", 0));
        casting->addUniform(new osg::Uniform("useDiffuseMapForShadowAlpha", true));
        casting->addUniform(new osg::Uniform("alphaTestShadows", true));
        casting->setMode(GL_CULL_FACE, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
        casting->setMode(GL_BLEND, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
        osg::ref_ptr<osg::Depth> depth = new osg::Depth(osg::Depth::LESS, 0.0, 1.0, true);
        casting->setAttributeAndModes(depth, osg::StateAttribute::ON | osg::StateAttribute::OVERRIDE);
        // Same as the sun's shadow maps: ordinary depth, whatever the main camera uses
        if (SceneUtil::getGLExtensions().isClipControlSupported)
            casting->setAttribute(
                new osg::ClipControl(osg::ClipControl::LOWER_LEFT, osg::ClipControl::NEGATIVE_ONE_TO_ONE),
                osg::StateAttribute::ON | osg::StateAttribute::OVERRIDE);
        return casting;
    }

    osg::ref_ptr<osg::Callback> LampShadows::createDrawSceneCallback(osg::Group* scene)
    {
        return new DrawSceneCallback(scene);
    }

    LampShadows::LampShadows(osg::Group* rootNode, osg::Group* scene, osg::Camera* mainCamera,
        Shader::ShaderManager& shaderManager, unsigned int castingMask, unsigned int cameraMask, int maxLamps)
        : mMainCamera(mainCamera)
        , mSlots(static_cast<size_t>(std::clamp(maxLamps, 1, sMaxLamps)))
        , mCameraMask(cameraMask)
        , mTextureUnit(shaderManager.reserveGlobalTextureUnits(Shader::ShaderManager::Slot::LampShadows))
    {
        mDepthTexture = new osg::Texture2D;
        mDepthTexture->setTextureSize(sTileSize * sFaces, sTileSize * sMaxLamps);
        mDepthTexture->setSourceFormat(GL_DEPTH_COMPONENT);
        mDepthTexture->setInternalFormat(GL_DEPTH_COMPONENT24);
        mDepthTexture->setSourceType(GL_UNSIGNED_INT);
        mDepthTexture->setWrap(osg::Texture::WRAP_S, osg::Texture::CLAMP_TO_EDGE);
        mDepthTexture->setWrap(osg::Texture::WRAP_T, osg::Texture::CLAMP_TO_EDGE);
        mDepthTexture->setFilter(osg::Texture::MIN_FILTER, osg::Texture::NEAREST);
        mDepthTexture->setFilter(osg::Texture::MAG_FILTER, osg::Texture::NEAREST);

        const osg::ref_ptr<osg::StateSet> casting = createCastingStateSet(shaderManager);
        const osg::ref_ptr<osg::Callback> drawScene = createDrawSceneCallback(scene);

        for (size_t i = 0; i < mSlots.size(); ++i)
        {
            for (int face = 0; face < sFaces; ++face)
            {
                osg::ref_ptr<osg::Camera> camera = new osg::Camera;
                camera->setName(sCameraName);
                camera->setComputeNearFarMode(osg::CullSettings::DO_NOT_COMPUTE_NEAR_FAR);
                camera->setRenderOrder(osg::Camera::PRE_RENDER, -1);
                camera->setRenderTargetImplementation(osg::Camera::FRAME_BUFFER_OBJECT);
                camera->setReferenceFrame(osg::Camera::ABSOLUTE_RF_INHERIT_VIEWPOINT);
                camera->setNodeMask(0);
                camera->setCullMask(castingMask);
                camera->setCullMaskLeft(castingMask);
                camera->setCullMaskRight(castingMask);
                camera->setCullingActive(false);
                // The viewport lives in the camera's state set, so each camera needs a state set of its own
                camera->setStateSet(new osg::StateSet(*casting, osg::CopyOp::SHALLOW_COPY));
                camera->setViewport(face * sTileSize, static_cast<int>(i) * sTileSize, sTileSize, sTileSize);
                camera->setClearMask(GL_DEPTH_BUFFER_BIT);
                camera->setClearDepth(1.0);
                camera->attach(osg::Camera::DEPTH_BUFFER, mDepthTexture);
                // Otherwise every camera gets a colour buffer as large as the whole depth texture
                camera->setImplicitBufferAttachmentMask(0, 0);
                camera->setCullingMode(osg::CullSettings::DEFAULT_CULLING | osg::CullSettings::FAR_PLANE_CULLING
                    | osg::CullSettings::SMALL_FEATURE_CULLING);
                camera->setSmallFeatureCullingPixelSize(4.f);
                camera->setCullCallback(drawScene);
                rootNode->addChild(camera);
                mSlots[i].mCameras[face] = camera;
            }
        }
    }

    void LampShadows::draw(Slot& slot, const osg::Vec3f& position, float farPlane)
    {
        slot.mPosition = position;
        slot.mFar = farPlane;
        slot.mDrawn = true;

        // Tiles see slightly more than a quarter turn, so filtering never reads from the neighbouring tile
        const double scale = 1.0 - 2.0 * sTileBorder / static_cast<double>(sTileSize);
        const double nearPlane = sNear;
        const osg::Matrixd projection(scale, 0, 0, 0, 0, scale, 0, 0, 0, 0, -(farPlane + nearPlane) / (farPlane - nearPlane), -1, 0, 0,
            -2.0 * farPlane * nearPlane / (farPlane - nearPlane), 0);

        for (int face = 0; face < sFaces; ++face)
        {
            osg::Camera* camera = slot.mCameras[face];
            camera->setProjectionMatrix(projection);
            camera->setViewMatrixAsLookAt(position, position + sForward[face], sUp[face]);
            camera->setNodeMask(mCameraMask);
        }
    }

    void LampShadows::update(const std::vector<LightManager::LightSourceTransform>& lights, const Light* sun,
        float radiusMultiplier, size_t frame)
    {
        bool daylight = false;
        if (mOutdoors && sun != nullptr)
        {
            const osg::Vec4f& color = sun->getDiffuse();
            daylight = color.x() * 0.30f + color.y() * 0.59f + color.z() * 0.11f > 0.5f;
        }
        struct Candidate
        {
            int mId;
            osg::Vec3f mPosition;
            float mFar;
            float mDistance;
            float mScore;
        };

        const osg::Vec3f eye = mMainCamera->getInverseViewMatrix().getTrans();
        std::vector<Candidate> candidates;

        for (const auto& light : lights)
        {
            if (daylight)
                break;

            LightSource* source = light.mLightSource;
            if (!source->getCastsShadow() || source->getEmpty())
                continue;
            if (source->getLight(frame)->getDiffuse().x() < 0.f)
                continue;

            // The shine of a weapon is no lamp: from so close by it would only draw stripes
            if (source->getName() == sNoShadowName)
                continue;

            const osg::Vec3f position = light.mWorldMatrix.getTrans();
            const float distance = (position - eye).length();
            if (distance >= sFadeEnd)
                continue;

            const float radius = source->getRadius() * radiusMultiplier;
            const int id = source->getId();
            // Large lamps nearby matter most. Those well above or below are likely on another floor.
            float score = std::max(distance - radius * 0.5f, 0.f) / std::max(radius, 32.f);
            if (!mOutdoors && std::abs(position.z() - eye.z()) > 260.f)
                score = score * 2.f + 1.f;
            // Lamps at similar distances shouldn't keep swapping places
            if (std::any_of(mSlots.begin(), mSlots.end(), [&](const Slot& slot) { return slot.mId == id; }))
                score *= 0.8f;
            candidates.push_back({ id, position, std::max(radius, sNear * 4.f), distance, score });
        }

        const size_t count = std::min(candidates.size(), mSlots.size());
        std::partial_sort(candidates.begin(), candidates.begin() + count, candidates.end(),
            [](const Candidate& left, const Candidate& right) { return left.mScore < right.mScore; });
        candidates.resize(count);

        std::vector<const Candidate*> bySlot(mSlots.size(), nullptr);
        std::vector<const Candidate*> waiting;
        for (const Candidate& candidate : candidates)
        {
            const auto it = std::find_if(
                mSlots.begin(), mSlots.end(), [&](const Slot& slot) { return slot.mId == candidate.mId; });
            if (it != mSlots.end())
                bySlot[it - mSlots.begin()] = &candidate;
            else
                waiting.push_back(&candidate);
        }

        for (size_t i = 0; i < mSlots.size(); ++i)
        {
            Slot& slot = mSlots[i];
            for (const auto& camera : slot.mCameras)
                camera->setNodeMask(0);

            if (bySlot[i] != nullptr)
                continue;

            slot.mId = -1;
            slot.mDrawn = false;
            slot.mFadeIn = 0.f;
            if (!waiting.empty())
            {
                bySlot[i] = waiting.front();
                slot.mId = waiting.front()->mId;
                waiting.erase(waiting.begin());
            }
        }

        // Moving lamps can't wait. Of the others only one is drawn, new ones first.
        int chosen = -1;
        for (size_t i = 0; i < mSlots.size(); ++i)
        {
            Slot& slot = mSlots[i];
            if (bySlot[i] == nullptr)
                continue;

            slot.mDistanceFade = 1.f - std::clamp((bySlot[i]->mDistance - sFadeStart) / (sFadeEnd - sFadeStart), 0.f, 1.f);

            if (!slot.mDrawn)
            {
                if (chosen == -1)
                    chosen = static_cast<int>(i);
            }
            else if ((slot.mPosition - bySlot[i]->mPosition).length2() > 0.25f || slot.mFar != bySlot[i]->mFar)
                draw(slot, bySlot[i]->mPosition, bySlot[i]->mFar);
        }

        const bool refresh = !mOutdoors || frame % 4 == 0;
        for (size_t step = 0; refresh && chosen == -1 && step < mSlots.size(); ++step)
        {
            const size_t i = (mNext + step) % mSlots.size();
            if (bySlot[i] != nullptr)
            {
                chosen = static_cast<int>(i);
                mNext = i + 1;
            }
        }

        if (chosen != -1)
            draw(mSlots[chosen], bySlot[chosen]->mPosition, bySlot[chosen]->mFar);

        for (Slot& slot : mSlots)
            if (slot.mDrawn)
                slot.mFadeIn = std::min(slot.mFadeIn + 0.05f, 1.f);
    }

    void LampShadows::setDefaults(osg::StateSet* stateset) const
    {
        stateset->setTextureAttribute(mTextureUnit, mDepthTexture, osg::StateAttribute::ON);
        stateset->addUniform(new osg::Uniform("lampShadowMap", mTextureUnit));
        stateset->addUniform(new osg::Uniform("lampShadowCount", 0));
        stateset->addUniform(new osg::Uniform(osg::Uniform::FLOAT_VEC4, "lampShadowPosition", sMaxLamps));
        stateset->addUniform(new osg::Uniform(osg::Uniform::FLOAT, "lampShadowFar", sMaxLamps));
        stateset->addUniform(new osg::Uniform("lampShadowInvView", osg::Matrixf()));
        stateset->addUniform(new osg::Uniform("lampShadowIndoors", 0.f));
    }

    void LampShadows::apply(osg::StateSet* stateset, const osg::Matrixf& viewMatrix) const
    {
        osg::Uniform* positions = stateset->getUniform("lampShadowPosition");
        osg::Uniform* farPlanes = stateset->getUniform("lampShadowFar");

        for (size_t i = 0; i < mSlots.size(); ++i)
        {
            const Slot& slot = mSlots[i];
            const float strength = slot.mDrawn ? slot.mFadeIn * slot.mDistanceFade : 0.f;
            positions->setElement(static_cast<unsigned int>(i), osg::Vec4f(slot.mPosition * viewMatrix, strength));
            farPlanes->setElement(static_cast<unsigned int>(i), slot.mFar);
        }

        stateset->getUniform("lampShadowCount")->set(static_cast<int>(mSlots.size()));
        stateset->getUniform("lampShadowIndoors")->set(mOutdoors ? 0.f : 1.f);
        stateset->getUniform("lampShadowInvView")->set(osg::Matrixf::inverse(viewMatrix));
    }

    void LampShadows::excludeFromLampShadows(osg::Node* node)
    {
        node->addCullCallback(new ExcludeCallback);
    }
}
