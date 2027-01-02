#include "water.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <sstream>

#include <osg/ClipNode>
#include <osg/Depth>
#include <osg/Fog>
#include <osg/FrontFace>
#include <osg/GLExtensions>
#include <osg/Geometry>
#include <osg/Group>
#include <osg/PositionAttitudeTransform>
#include <osg/ViewportIndexed>

#include <osgUtil/CullVisitor>
#include <osgUtil/IncrementalCompileOperation>

#include <components/resource/imagemanager.hpp>
#include <components/resource/resourcesystem.hpp>
#include <components/resource/scenemanager.hpp>

#include <components/sceneutil/depth.hpp>
#include <components/sceneutil/fog.hpp>
#include <components/sceneutil/material.hpp>
#include <components/sceneutil/rtt.hpp>
#include <components/sceneutil/shadow.hpp>
#include <components/sceneutil/waterutil.hpp>

#include <components/misc/constants.hpp>
#include <components/stereo/stereomanager.hpp>

#include <components/nifosg/controller.hpp>

#include <components/shader/shadermanager.hpp>

#include <components/esm3/loadcell.hpp>

#include <components/fallback/fallback.hpp>

#include <components/settings/values.hpp>
#include <components/vfs/manager.hpp>

#include "../mwworld/cellstore.hpp"

#include "renderbin.hpp"
#include "ripples.hpp"
#include "ripplesimulation.hpp"
#include "util.hpp"
#include "vismask.hpp"
#include "waves.hpp"

#ifndef GL_SAMPLES
#define GL_SAMPLES 0x80A9
#endif

namespace MWRender
{

    // --------------------------------------------------------------------------------------------------------------------------------

    /// @brief Allows to cull and clip meshes that are below a plane. Useful for reflection camera effects.
    /// Also handles flipping of the plane when the eye point goes below it.
    /// To use, simply create the scene as subgraph of this node, then do setPlane(const osg::Plane& plane);
    class ClipCullNode : public osg::Group
    {
        class PlaneCullCallback : public SceneUtil::NodeCallback<PlaneCullCallback, osg::Node*, osgUtil::CullVisitor*>
        {
        public:
            /// @param cullPlane The culling plane (in world space).
            PlaneCullCallback(const osg::Plane* cullPlane)
                : mCullPlane(cullPlane)
            {
            }

            void operator()(osg::Node* node, osgUtil::CullVisitor* cv)
            {
                osg::Polytope::PlaneList origPlaneList
                    = cv->getProjectionCullingStack().back().getFrustum().getPlaneList();

                osg::Plane plane = *mCullPlane;
                plane.transform(*cv->getCurrentRenderStage()->getInitialViewMatrix());

                osg::Vec3d eyePoint = cv->getEyePoint();
                if (mCullPlane->intersect(osg::BoundingSphere(osg::Vec3d(0, 0, eyePoint.z()), 0)) > 0)
                    plane.flip();

                cv->getProjectionCullingStack().back().getFrustum().add(plane);

                traverse(node, cv);

                // undo
                cv->getProjectionCullingStack().back().getFrustum().set(origPlaneList);
            }

        private:
            const osg::Plane* mCullPlane;
        };

        class FlipCallback : public SceneUtil::NodeCallback<FlipCallback, osg::Node*, osgUtil::CullVisitor*>
        {
        public:
            FlipCallback(const osg::Plane* cullPlane)
                : mCullPlane(cullPlane)
            {
            }

            void operator()(osg::Node* node, osgUtil::CullVisitor* cv)
            {
                osg::Vec3d eyePoint = cv->getEyePoint();

                osg::RefMatrix* modelViewMatrix = new osg::RefMatrix(*cv->getModelViewMatrix());

                // apply the height of the plane
                // we can't apply this height in the addClipPlane() since the "flip the below graph" function would
                // otherwise flip the height as well
                modelViewMatrix->preMultTranslate(mCullPlane->getNormal() * ((*mCullPlane)[3] * -1));

                // flip the below graph if the eye point is above the plane
                if (mCullPlane->intersect(osg::BoundingSphere(osg::Vec3d(0, 0, eyePoint.z()), 0)) > 0)
                {
                    modelViewMatrix->preMultScale(osg::Vec3(1, 1, -1));
                }

                // move the plane back along its normal a little bit to prevent bleeding at the water shore
                const float fov = Settings::camera().mFieldOfView;
                constexpr double clipFudgeMin = 2.5; // minimum offset of clip plane
                constexpr double clipFudgeScale = -15000.0;
                double clipFudge
                    = std::abs(std::abs((*mCullPlane)[3]) - eyePoint.z()) * fov / clipFudgeScale - clipFudgeMin;
                modelViewMatrix->preMultTranslate(mCullPlane->getNormal() * clipFudge);

                cv->pushModelViewMatrix(modelViewMatrix, osg::Transform::RELATIVE_RF);
                traverse(node, cv);
                cv->popModelViewMatrix();
            }

        private:
            const osg::Plane* mCullPlane;
        };

    public:
        ClipCullNode()
        {
            addCullCallback(new PlaneCullCallback(&mPlane));

            mClipNodeTransform = new osg::Group;
            mClipNodeTransform->addCullCallback(new FlipCallback(&mPlane));
            osg::Group::addChild(mClipNodeTransform);

            mClipNode = new osg::ClipNode;

            mClipNodeTransform->addChild(mClipNode);
        }

        void setPlane(const osg::Plane& plane)
        {
            if (plane == mPlane)
                return;
            mPlane = plane;

            mClipNode->getClipPlaneList().clear();
            mClipNode->addClipPlane(
                new osg::ClipPlane(0, osg::Plane(mPlane.getNormal(), 0))); // mPlane.d() applied in FlipCallback
            mClipNode->setStateSetModes(*getOrCreateStateSet(), osg::StateAttribute::ON);
            mClipNode->setCullingActive(false);
        }

    private:
        osg::ref_ptr<osg::Group> mClipNodeTransform;
        osg::ref_ptr<osg::ClipNode> mClipNode;

        osg::Plane mPlane;
    };

    /// This callback on the Camera has the effect of a RELATIVE_RF_INHERIT_VIEWPOINT transform mode (which does not
    /// exist in OSG). We want to keep the View Point of the parent camera so we will not have to recreate LODs.
    class InheritViewPointCallback
        : public SceneUtil::NodeCallback<InheritViewPointCallback, osg::Node*, osgUtil::CullVisitor*>
    {
    public:
        InheritViewPointCallback() {}

        void operator()(osg::Node* node, osgUtil::CullVisitor* cv)
        {
            osg::ref_ptr<osg::RefMatrix> modelViewMatrix = new osg::RefMatrix(*cv->getModelViewMatrix());
            cv->popModelViewMatrix();
            cv->pushModelViewMatrix(modelViewMatrix, osg::Transform::ABSOLUTE_RF_INHERIT_VIEWPOINT);
            traverse(node, cv);
        }
    };

    /// Moves water mesh away from the camera slightly if the camera gets too close on the Z axis.
    /// The offset works around graphics artifacts that occurred with the GL_DEPTH_CLAMP when the camera gets extremely
    /// close to the mesh (seen on NVIDIA at least). Must be added as a Cull callback.
    class FudgeCallback : public SceneUtil::NodeCallback<FudgeCallback, osg::Node*, osgUtil::CullVisitor*>
    {
    public:
        void operator()(osg::Node* node, osgUtil::CullVisitor* cv)
        {
            const float fudge = 0.2f;
            if (std::abs(cv->getEyeLocal().z()) < fudge)
            {
                float diff = fudge - cv->getEyeLocal().z();
                osg::RefMatrix* modelViewMatrix = new osg::RefMatrix(*cv->getModelViewMatrix());

                if (cv->getEyeLocal().z() >= 0)
                    modelViewMatrix->preMultTranslate(osg::Vec3f(0, 0, -diff));
                else
                    modelViewMatrix->preMultTranslate(osg::Vec3f(0, 0, diff));

                cv->pushModelViewMatrix(modelViewMatrix, osg::Transform::RELATIVE_RF);
                traverse(node, cv);
                cv->popModelViewMatrix();
            }
            else
                traverse(node, cv);
        }
    };

    class RainSettingsUpdater : public SceneUtil::StateSetUpdater
    {
    public:
        RainSettingsUpdater() = default;

        void setRainIntensity(float rainIntensity) { mRainIntensity = rainIntensity; }

    protected:
        void setDefaults(osg::StateSet* stateset) override
        {
            osg::ref_ptr<osg::Uniform> rainIntensityUniform = new osg::Uniform("rainIntensity", 0.0f);
            stateset->addUniform(rainIntensityUniform.get());
        }

        void apply(osg::StateSet* stateset, osg::NodeVisitor* /*nv*/) override
        {
            osg::ref_ptr<osg::Uniform> rainIntensityUniform = stateset->getUniform("rainIntensity");
            if (rainIntensityUniform != nullptr)
                rainIntensityUniform->set(mRainIntensity);
        }

    private:
        float mRainIntensity{ 0.f };
    };

    /// Remembers how much of the water could really be seen in the latest frames, and how much was hidden by land.
    /// Written by the draw thread, read by the cull thread.
    class WaterVisibility : public osg::Referenced
    {
    public:
        /// @param share part of the picture that is covered by water
        void addResult(float share, unsigned frameNumber)
        {
            constexpr float littleShare = 0.006f;
            mHiddenResults = share > 0.f ? 0 : mHiddenResults + 1;
            mLittleResults = share > littleShare ? 0 : mLittleResults + 1;
            mResultFrame = frameNumber;
        }

        /// None of the water can be seen.
        bool isHidden(unsigned frameNumber) const { return isCertain(mHiddenResults, frameNumber); }

        /// At most a narrow strip of water can be seen, mostly at the horizon.
        bool isLittle(unsigned frameNumber) const { return isCertain(mLittleResults, frameNumber); }

    private:
        std::atomic<unsigned> mHiddenResults{ 0 };
        std::atomic<unsigned> mLittleResults{ 0 };
        std::atomic<unsigned> mResultFrame{ 0 };

        bool isCertain(unsigned results, unsigned frameNumber) const
        {
            constexpr unsigned enoughResults = 8;
            constexpr unsigned maxAge = 6;
            return results >= enoughResults && frameNumber - mResultFrame <= maxAge;
        }
    };

    /// Finds out where in the picture there can be any water, from the shape of the land. What would only be seen in
    /// other parts of the picture need not be drawn into the reflection.
    class WaterOutline
    {
    public:
        struct Area
        {
            float mLeft = -1.f;
            float mRight = 1.f;
            float mBottom = -1.f;
            float mTop = 1.f;
        };

        std::function<float(const osg::Vec3f&)> mGroundHeight;

        /// @return false when it can't tell
        bool find(const osg::Matrixd& view, const osg::Matrixd& projection, float level, Area& area)
        {
            if (!mGroundHeight)
                return false;
            const osg::Matrixd back = osg::Matrixd::inverse(view);
            const osg::Matrixd unproject = osg::Matrixd::inverse(projection);
            const osg::Vec3d eye = back.getTrans();
            if (eye.z() < level + 90.0)
                return false;

            learn(eye);

            ++mFrame;
            // A different place within every field each time, so that nothing slips through for long
            const double shiftX = std::fmod(mFrame * 0.7548776662, 1.0);
            const double shiftY = std::fmod(mFrame * 0.5698402910, 1.0);
            int left = sWide, right = -1, bottom = sHigh, top = -1;
            for (int j = 0; j < sHigh; ++j)
            {
                for (int i = 0; i < sWide; ++i)
                {
                    const osg::Vec3d screen(
                        (i + shiftX) / sWide * 2.0 - 1.0, (j + shiftY) / sHigh * 2.0 - 1.0, 0.5);
                    osg::Vec3d to = osg::Matrixd::transform3x3(screen * unproject, back);
                    unsigned& last = mLast[j * sWide + i];
                    if (seesWater(eye, to, level))
                        last = mFrame;
                    if (last == 0 || mFrame - last > 14)
                        continue;
                    left = std::min(left, i);
                    right = std::max(right, i);
                    bottom = std::min(bottom, j);
                    top = std::max(top, j);
                }
            }
            if (right < 0)
                return false;
            // Ripples take their reflection from a little further away
            constexpr float margin = 0.17f;
            area.mLeft = left * 2.f / sWide - 1.f - margin;
            area.mRight = (right + 1) * 2.f / sWide - 1.f + margin;
            area.mBottom = bottom * 2.f / sHigh - 1.f - margin;
            area.mTop = (top + 1) * 2.f / sHigh - 1.f + margin;
            return true;
        }

    private:
        static constexpr int sWide = 40;
        static constexpr int sHigh = 24;
        static constexpr int sFields = 32;
        static constexpr float sField = 8192.f / sFields;
        static constexpr int sReach = 8;

        /// The lowest ground in every small field of a cell
        using Lowest = std::array<float, sFields * sFields>;
        std::map<std::pair<int, int>, std::unique_ptr<Lowest>> mCells;
        std::array<const Lowest*, (2 * sReach + 1) * (2 * sReach + 1)> mAround{};
        int mMiddleX = std::numeric_limits<int>::max();
        int mMiddleY = 0;
        std::array<unsigned, sWide * sHigh> mLast{};
        unsigned mFrame = 0;

        void learn(const osg::Vec3d& eye)
        {
            const int x = static_cast<int>(std::floor(eye.x() / 8192.0));
            const int y = static_cast<int>(std::floor(eye.y() / 8192.0));
            const bool moved = x != mMiddleX || y != mMiddleY;
            mMiddleX = x;
            mMiddleY = y;
            if (moved)
            {
                if (mCells.size() > 900)
                    mCells.clear();
                for (int j = -sReach; j <= sReach; ++j)
                    for (int i = -sReach; i <= sReach; ++i)
                    {
                        const auto found = mCells.find({ x + i, y + j });
                        mAround[(j + sReach) * (2 * sReach + 1) + i + sReach]
                            = found == mCells.end() ? nullptr : found->second.get();
                    }
            }
            // One new cell at a time, the nearest first
            for (int ring = 0; ring <= sReach; ++ring)
                for (int j = -ring; j <= ring; ++j)
                    for (int i = -ring; i <= ring; ++i)
                    {
                        const Lowest*& cell = mAround[(j + sReach) * (2 * sReach + 1) + i + sReach];
                        if (std::max(std::abs(i), std::abs(j)) != ring || cell != nullptr)
                            continue;
                        cell = measure(x + i, y + j);
                        return;
                    }
        }

        const Lowest* measure(int cellX, int cellY)
        {
            std::array<float, (sFields + 1) * (sFields + 1)> corners;
            for (int j = 0; j <= sFields; ++j)
                for (int i = 0; i <= sFields; ++i)
                {
                    // Not quite to the edge, which belongs to the next cell
                    const float x = cellX * 8192.f + std::min(i * sField, 8191.f);
                    const float y = cellY * 8192.f + std::min(j * sField, 8191.f);
                    corners[j * (sFields + 1) + i] = mGroundHeight(osg::Vec3f(x, y, 0.f));
                }
            auto cell = std::make_unique<Lowest>();
            for (int j = 0; j < sFields; ++j)
                for (int i = 0; i < sFields; ++i)
                {
                    const float* const corner = &corners[j * (sFields + 1) + i];
                    (*cell)[j * sFields + i]
                        = std::min({ corner[0], corner[1], corner[sFields + 1], corner[sFields + 2] });
                }
            return (mCells[{ cellX, cellY }] = std::move(cell)).get();
        }

        /// Far below everything where nothing is known yet
        float lowest(double x, double y) const
        {
            const int fieldX = static_cast<int>(std::floor(x / sField)) - (mMiddleX - sReach) * sFields;
            const int fieldY = static_cast<int>(std::floor(y / sField)) - (mMiddleY - sReach) * sFields;
            constexpr int all = (2 * sReach + 1) * sFields;
            if (fieldX < 0 || fieldY < 0 || fieldX >= all || fieldY >= all)
                return -100000.f;
            const Lowest* const cell = mAround[fieldY / sFields * (2 * sReach + 1) + fieldX / sFields];
            return cell == nullptr ? -100000.f : (*cell)[fieldY % sFields * sFields + fieldX % sFields];
        }

        bool seesWater(const osg::Vec3d& eye, const osg::Vec3d& to, float level) const
        {
            if (to.z() >= -1e-6)
                return false;
            const double reach = (level - eye.z()) / to.z();
            const osg::Vec3d end = eye + to * reach;
            const double distance = std::hypot(end.x() - eye.x(), end.y() - eye.y());
            if (distance > 70000.0)
                // Out at sea, or behind the horizon
                return true;
            // Waves reach a little above the shore
            if (lowest(end.x(), end.y()) > level + 60.f)
                return false;
            const int steps = static_cast<int>(distance / 300.0);
            for (int i = 1; i < steps; ++i)
            {
                const osg::Vec3d at = eye + to * (reach * i / steps);
                if (at.z() < lowest(at.x(), at.y()) - 20.f)
                    return false;
            }
            return true;
        }
    };

    class Reflection : public SceneUtil::RTTNode
    {
    public:
        Reflection(uint32_t rttSize, bool isInterior)
            : RTTNode(rttSize, rttSize, 0, false, 0, StereoAwareness::Aware, shouldAddMSAAIntermediateTarget())
        {
            setInterior(isInterior);
            setDepthBufferInternalFormat(GL_DEPTH32F_STENCIL8);
            mClipCullNode = new ClipCullNode;
        }

        void setDefaults(osg::Camera* camera) override
        {
            camera->setReferenceFrame(osg::Camera::RELATIVE_RF);
            camera->setSmallFeatureCullingPixelSize(Settings::water().mSmallFeatureCullingPixelSize);
            camera->setName("ReflectionCamera");
            // Ripples hide the difference between the full and the lighter versions of the models.
            camera->setLODScale(3.f);
            camera->addCullCallback(new OnlyWhereWaterIs(this));
            camera->addCullCallback(new InheritViewPointCallback);

            // Inform the shader that we're in a reflection
            camera->getOrCreateStateSet()->addUniform(new osg::Uniform("isReflection", true));

            // XXX: should really flip the FrontFace on each renderable instead of forcing clockwise.
            osg::ref_ptr<osg::FrontFace> frontFace(new osg::FrontFace);
            frontFace->setMode(osg::FrontFace::CLOCKWISE);
            camera->getOrCreateStateSet()->setAttributeAndModes(frontFace, osg::StateAttribute::ON);

            camera->addChild(mClipCullNode);
            camera->setNodeMask(Mask_RenderToTexture);

            SceneUtil::ShadowManager::instance().disableShadowsForStateSet(*camera->getOrCreateStateSet());
        }

        void apply(osg::Camera* camera) override
        {
            camera->setViewMatrix(mViewMatrix);
            // Objects cannot be made out in the reflection when there is that little water.
            camera->setCullMask(mLittleWater ? mNodeMask & ~(Mask_Static | Mask_Object | Mask_Groundcover) : mNodeMask);
        }

        void setVisibility(osg::ref_ptr<WaterVisibility> visibility) { mVisibility = std::move(visibility); }

        void setGroundHeight(std::function<float(const osg::Vec3f&)> height)
        {
            mOutline.mGroundHeight = std::move(height);
        }

        bool keepPrevious(unsigned frameNumber) const override
        {
            if (mVisibility == nullptr || Stereo::getStereo())
                return false;
            mLittleWater = !mInterior && mVisibility->isLittle(frameNumber);
            return mVisibility->isHidden(frameNumber);
        }

        void setInterior(bool isInterior)
        {
            mInterior = isInterior;
            mNodeMask = calcNodeMask();
        }

        void setWaterLevel(float waterLevel)
        {
            mLevel = waterLevel;
            mViewMatrix = osg::Matrix::scale(1, 1, -1) * osg::Matrix::translate(0, 0, 2 * waterLevel);
            mClipCullNode->setPlane(osg::Plane(osg::Vec3d(0, 0, 1), osg::Vec3d(0, 0, waterLevel)));
        }

        void setScene(osg::Node* scene)
        {
            if (mScene)
                mClipCullNode->removeChild(mScene);
            mScene = scene;
            mClipCullNode->addChild(scene);
        }

        void showWorld(bool show)
        {
            if (show)
                mNodeMask = calcNodeMask();
            else
                mNodeMask = calcNodeMask() & ~sToggleWorldMask;
        }

    private:
        class OnlyWhereWaterIs
            : public SceneUtil::NodeCallback<OnlyWhereWaterIs, osg::Node*, osgUtil::CullVisitor*>
        {
        public:
            explicit OnlyWhereWaterIs(Reflection* reflection)
                : mReflection(reflection)
            {
            }

            void operator()(osg::Node* node, osgUtil::CullVisitor* cv)
            {
                mReflection->narrow(*cv);
                traverse(node, cv);
            }

        private:
            Reflection* mReflection;
        };

        void narrow(osgUtil::CullVisitor& cv)
        {
            if (mInterior || Stereo::getStereo())
                return;
            // The mirror undoes itself
            const osg::Matrixd& mirrored = *cv.getModelViewMatrix();
            const osg::Matrixd& projection = *cv.getProjectionMatrix();
            WaterOutline::Area area;
            if (!mOutline.find(osg::Matrixd::inverse(mViewMatrix) * mirrored, projection, mLevel, area))
                return;
            const auto edge = [&](int axis, double sign, double at) {
                osg::Vec4d plane;
                for (int i = 0; i < 4; ++i)
                    plane[i] = sign * (projection(i, axis) - at * projection(i, 3));
                return osg::Plane(plane);
            };
            for (osg::Plane plane : { edge(0, 1.0, area.mLeft), edge(0, -1.0, area.mRight), edge(1, 1.0, area.mBottom),
                     edge(1, -1.0, area.mTop) })
            {
                plane.makeUnitLength();
                cv.getProjectionCullingStack().back().getFrustum().add(plane);
                plane.transformProvidingInverse(mirrored);
                cv.getCurrentCullingSet().getFrustum().add(plane);
            }
        }

        WaterOutline mOutline;
        float mLevel = 0.f;

        unsigned int calcNodeMask()
        {
            int reflectionDetail = Settings::water().mReflectionDetail;
            reflectionDetail = std::clamp(reflectionDetail, mInterior ? 2 : 0, 5);
            unsigned int extraMask = 0;
            if (reflectionDetail >= 1)
                extraMask |= Mask_Terrain;
            if (reflectionDetail >= 2)
                extraMask |= Mask_Static;
            if (reflectionDetail >= 3)
                extraMask |= Mask_Effect | Mask_ParticleSystem | Mask_Object;
            if (reflectionDetail >= 4)
                extraMask |= Mask_Player | Mask_Actor;
            if (reflectionDetail >= 5)
                extraMask |= Mask_Groundcover;
            return Mask_Scene | Mask_Sky | Mask_Lighting | extraMask;
        }

        osg::ref_ptr<ClipCullNode> mClipCullNode;
        osg::ref_ptr<osg::Node> mScene;
        osg::Node::NodeMask mNodeMask;
        osg::Matrix mViewMatrix{ osg::Matrix::identity() };
        osg::ref_ptr<WaterVisibility> mVisibility;
        mutable bool mLittleWater = false;
        bool mInterior;
    };

    /// DepthClampCallback enables GL_DEPTH_CLAMP for the current draw, if supported.
    /// Also counts the pixels of the water that can be seen.
    class DepthClampCallback : public osg::Drawable::DrawCallback
    {
    public:
        explicit DepthClampCallback(osg::ref_ptr<WaterVisibility> visibility)
            : mVisibility(std::move(visibility))
        {
        }

        void drawImplementation(osg::RenderInfo& renderInfo, const osg::Drawable* drawable) const override
        {
            osg::GLExtensions* const ext = renderInfo.getState()->get<osg::GLExtensions>();
            const bool counting
                = mVisibility != nullptr && ext->isOcclusionQuerySupported && beginQuery(*ext, *renderInfo.getState());

            draw(renderInfo, drawable);

            if (counting)
                ext->glEndQuery(GL_SAMPLES_PASSED_ARB);
        }

    private:
        struct Query
        {
            GLuint mId = 0;
            unsigned mFrame = 0;
            float mAllSamples = 1.f;
            bool mPending = false;
        };

        osg::ref_ptr<WaterVisibility> mVisibility;
        mutable std::array<Query, 8> mQueries;
        mutable std::size_t mNextQuery = 0;

        bool beginQuery(osg::GLExtensions& ext, osg::State& state) const
        {
            // Oldest first, and only those that are ready, so this never waits for the GPU.
            for (std::size_t i = 0; i < mQueries.size(); ++i)
            {
                Query& query = mQueries[(mNextQuery + i) % mQueries.size()];
                if (!query.mPending)
                    continue;
                GLint ready = 0;
                ext.glGetQueryObjectiv(query.mId, GL_QUERY_RESULT_AVAILABLE_ARB, &ready);
                if (ready == 0)
                    break;
                GLuint samples = 0;
                ext.glGetQueryObjectuiv(query.mId, GL_QUERY_RESULT_ARB, &samples);
                query.mPending = false;
                mVisibility->addResult(static_cast<float>(samples) / query.mAllSamples, query.mFrame);
            }

            Query& query = mQueries[mNextQuery];
            if (query.mPending)
                return false;
            if (query.mId == 0)
                ext.glGenQueries(1, &query.mId);
            query.mFrame = state.getFrameStamp()->getFrameNumber();
            query.mPending = true;
            GLint samplesPerPixel = 0;
            glGetIntegerv(GL_SAMPLES, &samplesPerPixel);
            const osg::Viewport* const viewport = state.getCurrentViewport();
            query.mAllSamples = viewport == nullptr
                ? 1.f
                : static_cast<float>(
                    std::max(viewport->width() * viewport->height(), 1.0) * std::max(samplesPerPixel, 1));
            mNextQuery = (mNextQuery + 1) % mQueries.size();
            ext.glBeginQuery(GL_SAMPLES_PASSED_ARB, query.mId);
            return true;
        }

        static void draw(osg::RenderInfo& renderInfo, const osg::Drawable* drawable)
        {
            static bool supported = osg::isGLExtensionOrVersionSupported(
                renderInfo.getState()->getContextID(), "GL_ARB_depth_clamp", 3.3f);
            if (!supported)
            {
                drawable->drawImplementation(renderInfo);
                return;
            }

            glEnable(GL_DEPTH_CLAMP);

            drawable->drawImplementation(renderInfo);

            // restore default
            glDisable(GL_DEPTH_CLAMP);
        }
    };

    Water::Water(osg::Group* parent, osg::Group* sceneRoot, Resource::ResourceSystem* resourceSystem,
        osgUtil::IncrementalCompileOperation* ico)
        : mVisibility(new WaterVisibility)
        , mRainSettingsUpdater(nullptr)
        , mParent(parent)
        , mSceneRoot(sceneRoot)
        , mResourceSystem(resourceSystem)
        , mEnabled(true)
        , mToggled(true)
        , mTop(0)
        , mInterior(false)
        , mShowWorld(true)
        , mCullCallback(nullptr)
        , mShaderWaterStateSetUpdater(nullptr)
    {
        mSimulation = std::make_unique<RippleSimulation>(mSceneRoot, resourceSystem);

        mWaterGeom = SceneUtil::createWaterGeometry(Constants::CellSizeInUnits * 150, 40, 900);
        mWaterGeom->setDrawCallback(new DepthClampCallback(mVisibility));
        // The callback has to run for every frame, so it must not end up in a display list.
        mWaterGeom->setUseDisplayList(false);
        mWaterGeom->setUseVertexBufferObjects(true);
        mWaterGeom->setNodeMask(Mask_Water);
        mWaterGeom->setDataVariance(osg::Object::STATIC);
        mWaterGeom->setName("Water Geometry");

        mWaterNode = new osg::PositionAttitudeTransform;
        mWaterNode->setName("Water Root");
        mWaterNode->addChild(mWaterGeom);
        mWaterNode->addCullCallback(new FudgeCallback);

        // simple water fallback for the local map
        osg::ref_ptr<osg::Geometry> geom2(osg::clone(mWaterGeom.get(), osg::CopyOp::DEEP_COPY_NODES));
        geom2->setDrawCallback(new DepthClampCallback(nullptr));
        createSimpleWaterStateSet(geom2, Fallback::Map::getFloat("Water_Map_Alpha"));
        geom2->setNodeMask(Mask_SimpleWater);
        geom2->setName("Simple Water Geometry");
        mWaterNode->addChild(geom2);

        mSceneRoot->addChild(mWaterNode);

        setHeight(mTop);

        updateWaterMaterial();

        if (ico)
            ico->add(mWaterNode);
    }

    void Water::setCullCallback(osg::Callback* callback)
    {
        if (mCullCallback)
        {
            mWaterNode->removeCullCallback(mCullCallback);
            if (mReflection)
                mReflection->removeCullCallback(mCullCallback);
        }

        mCullCallback = callback;

        if (callback)
        {
            mWaterNode->addCullCallback(callback);
            if (mReflection)
                mReflection->addCullCallback(callback);
        }
    }

    void Water::updateWaterMaterial()
    {
        if (mShaderWaterStateSetUpdater)
        {
            mWaterNode->removeCullCallback(mShaderWaterStateSetUpdater);
            mShaderWaterStateSetUpdater = nullptr;
        }
        if (mReflection)
        {
            mParent->removeChild(mReflection);
            mReflection = nullptr;
        }
        if (mRipples)
        {
            mParent->removeChild(mRipples);
            mRipples = nullptr;
            mSimulation->setRipples(nullptr);
        }

        // Waves need a mesh that is fine around the viewer; the flat pictures of the simple water need their old one
        const osg::ref_ptr<osg::Geometry> mesh = Settings::water().mShader
            ? createWaveGeometry()
            : SceneUtil::createWaterGeometry(Constants::CellSizeInUnits * 150, 40, 900);
        mWaterGeom->setVertexArray(mesh->getVertexArray());
        mWaterGeom->setTexCoordArray(0, mesh->getTexCoordArray(0));
        mWaterGeom->setNormalArray(mesh->getNormalArray(), osg::Array::BIND_OVERALL);
        mWaterGeom->setPrimitiveSetList(mesh->getPrimitiveSetList());

        mWaterNode->setStateSet(nullptr);
        mWaterGeom->setStateSet(nullptr);
        mWaterGeom->setUpdateCallback(nullptr);

        if (Settings::water().mShader)
        {
            const unsigned int rttSize = Settings::water().mRttSize;

            mReflection = new Reflection(rttSize, mInterior);
            mReflection->setGroundHeight(mGroundHeight);
            mReflection->setWaterLevel(mTop);
            mReflection->setScene(mSceneRoot);
            mReflection->setVisibility(mVisibility);
            if (mCullCallback)
                mReflection->addCullCallback(mCullCallback);
            mParent->addChild(mReflection);

            mRipples = new Ripples(mResourceSystem);
            mSimulation->setRipples(mRipples);
            mParent->addChild(mRipples);

            showWorld(mShowWorld);

            createShaderWaterStateSet(mWaterNode);
        }
        else
            createSimpleWaterStateSet(mWaterGeom, Fallback::Map::getFloat("Water_World_Alpha"));

        mResourceSystem->getSceneManager()->setUpNormalsRTForStateSet(mWaterGeom->getOrCreateStateSet(), true);

        updateVisible();
    }

    osg::Vec3d Water::getPosition() const
    {
        return mWaterNode->getPosition();
    }

    osg::Drawable* Water::getDrawable() const
    {
        return mWaterGeom;
    }

    void Water::createSimpleWaterStateSet(osg::Node* node, float alpha)
    {
        osg::ref_ptr<osg::StateSet> stateset
            = SceneUtil::createSimpleWaterStateSet(alpha, MWRender::RenderBin_DepthSorted);

        node->setStateSet(stateset);
        node->setUpdateCallback(nullptr);
        mRainSettingsUpdater = nullptr;

        // Add animated textures
        std::vector<osg::ref_ptr<osg::Texture2D>> textures;
        const int frameCount = std::clamp(Fallback::Map::getInt("Water_SurfaceFrameCount"), 0, 320);
        std::string_view texture = Fallback::Map::getString("Water_SurfaceTexture");
        for (int i = 0; i < frameCount; ++i)
        {
            std::ostringstream texname;
            texname << "textures/water/" << texture << std::setw(2) << std::setfill('0') << i << ".dds";
            const VFS::Path::Normalized path(texname.str());
            osg::ref_ptr<osg::Texture2D> tex(new osg::Texture2D(mResourceSystem->getImageManager()->getImage(path)));
            tex->setWrap(osg::Texture::WRAP_S, osg::Texture::REPEAT);
            tex->setWrap(osg::Texture::WRAP_T, osg::Texture::REPEAT);
            mResourceSystem->getSceneManager()->applyFilterSettings(tex);
            textures.push_back(tex);
        }

        if (textures.empty())
            return;

        float fps = Fallback::Map::getFloat("Water_SurfaceFPS");

        osg::ref_ptr<NifOsg::FlipController> controller(new NifOsg::FlipController(0, 1.f / fps, textures));
        controller->setSource(std::make_shared<SceneUtil::FrameTimeSource>());
        node->setUpdateCallback(controller);

        stateset->setTextureAttribute(0, textures[0], osg::StateAttribute::ON);

        // use a shader to render the simple water, ensuring that fog is applied per pixel as required.
        // this could be removed if a more detailed water mesh, using some sort of paging solution, is implemented.
        Resource::SceneManager* sceneManager = mResourceSystem->getSceneManager();
        sceneManager->recreateShaders(node);
    }

    class ShaderWaterStateSetUpdater : public SceneUtil::StateSetUpdater
    {
    public:
        ShaderWaterStateSetUpdater(Water* water, Resource::ResourceSystem* resourceSystem, Reflection* reflection,
            Ripples* ripples, osg::ref_ptr<osg::Program> program, osg::ref_ptr<osg::Texture2D> normalMap)
            : mWater(water)
            , mReflection(reflection)
            , mRipples(ripples)
            , mProgram(std::move(program))
            , mNormalMap(std::move(normalMap))
            , mResourceSystem(resourceSystem)
            , mOpaqueDepthTextureUnit(resourceSystem->getSceneManager()->getShaderManager().reserveGlobalTextureUnits(
                  Shader::ShaderManager::Slot::OpaqueDepthTexture))
            , mOpaqueColorTextureUnit(resourceSystem->getSceneManager()->getShaderManager().reserveGlobalTextureUnits(
                  Shader::ShaderManager::Slot::OpaqueColorTexture))
        {
        }

        void setDefaults(osg::StateSet* stateset) override
        {
            stateset->addUniform(new osg::Uniform("normalMap", 0));
            stateset->setTextureAttribute(0, mNormalMap, osg::StateAttribute::ON);
            stateset->setMode(GL_CULL_FACE, osg::StateAttribute::OFF);
            stateset->setAttributeAndModes(mProgram, osg::StateAttribute::ON);

            stateset->addUniform(new osg::Uniform("reflectionMap", 1));
            stateset->addUniform(new osg::Uniform("opaqueColorTex", mOpaqueColorTextureUnit));
            stateset->addUniform(new osg::Uniform("opaqueDepthTex", mOpaqueDepthTextureUnit));
            stateset->setMode(GL_BLEND, osg::StateAttribute::ON);
            stateset->addUniform(new osg::Uniform("waterSurface", true));
            stateset->setRenderBinDetails(MWRender::RenderBin_DepthSorted, "DepthSortedBin");
            // LESS keeps water clamped to the far plane from drawing over the sky.
            osg::ref_ptr<osg::Depth> depth = new SceneUtil::AutoDepth(osg::Depth::LESS);
            depth->setWriteMask(false);
            stateset->setAttributeAndModes(depth, osg::StateAttribute::ON);

            if (mRipples)
            {
                stateset->addUniform(new osg::Uniform("rippleMap", 4));
            }
            stateset->addUniform(new osg::Uniform("nodePosition", osg::Vec3f(mWater->getPosition())));
            stateset->addUniform(new osg::Uniform("waveHeight", 0.f));
        }

        void apply(osg::StateSet* stateset, osg::NodeVisitor* nv) override
        {
            osgUtil::CullVisitor* cv = static_cast<osgUtil::CullVisitor*>(nv);
            stateset->setTextureAttribute(1, mReflection->getColorTexture(cv), osg::StateAttribute::ON);
            stateset->setTextureAttribute(mOpaqueColorTextureUnit,
                mResourceSystem->getSceneManager()->getOpaqueColorTex(cv->getTraversalNumber()),
                osg::StateAttribute::ON);
            stateset->setTextureAttribute(mOpaqueDepthTextureUnit,
                mResourceSystem->getSceneManager()->getOpaqueDepthTex(cv->getTraversalNumber()),
                osg::StateAttribute::ON);

            if (mRipples)
            {
                stateset->setTextureAttribute(4, mRipples->getColorTexture(), osg::StateAttribute::ON);
            }
            stateset->getUniform("nodePosition")->set(osg::Vec3f(mWater->getPosition()));
            stateset->getUniform("waveHeight")->set(mWater->getWaveHeight());
        }

    private:
        Water* mWater;
        Reflection* mReflection;
        Ripples* mRipples;
        osg::ref_ptr<osg::Program> mProgram;
        osg::ref_ptr<osg::Texture2D> mNormalMap;
        Resource::ResourceSystem* mResourceSystem;
        int mOpaqueDepthTextureUnit;
        int mOpaqueColorTextureUnit;
    };

    void Water::createShaderWaterStateSet(osg::Node* node)
    {
        // use a define map to conditionally compile the shader
        std::map<std::string, std::string> defineMap;
        const int rippleDetail = Settings::water().mRainRippleDetail;
        defineMap["waterRefraction"] = std::string(Settings::water().mRefraction ? "1" : "0");
        defineMap["rainRippleDetail"] = std::to_string(rippleDetail);
        defineMap["rippleMapWorldScale"] = std::to_string(RipplesSurface::sWorldScaleFactor);
        defineMap["rippleMapSize"] = std::to_string(RipplesSurface::sRTTSize) + ".0";
        defineMap["sunlightScattering"] = Settings::water().mSunlightScattering ? "1" : "0";
        // Which way rivers run, see mat/flow.py
        constexpr VFS::Path::NormalizedView flowImage("textures/flow map.dds");
        constexpr VFS::Path::NormalizedView flowText("textures/flow map.txt");
        const VFS::Manager* const vfs = mResourceSystem->getVFS();
        const bool rivers = vfs->exists(flowImage) && vfs->exists(flowText);
        defineMap["flowMap"] = rivers ? "1" : "0";
        if (rivers)
        {
            osg::Vec4f area;
            const Files::IStreamPtr stream = vfs->get(flowText);
            *stream >> area.x() >> area.y() >> area.z() >> area.w();
            osg::ref_ptr<osg::Texture2D> flow
                = new osg::Texture2D(mResourceSystem->getImageManager()->getImage(flowImage));
            flow->setWrap(osg::Texture::WRAP_S, osg::Texture::CLAMP_TO_EDGE);
            flow->setWrap(osg::Texture::WRAP_T, osg::Texture::CLAMP_TO_EDGE);
            flow->setFilter(osg::Texture::MIN_FILTER, osg::Texture::LINEAR);
            flow->setFilter(osg::Texture::MAG_FILTER, osg::Texture::LINEAR);
            flow->setResizeNonPowerOfTwoHint(false);
            osg::StateSet* const stateset = node->getOrCreateStateSet();
            stateset->setTextureAttribute(2, flow, osg::StateAttribute::ON);
            stateset->addUniform(new osg::Uniform("flowMap", 2));
            stateset->addUniform(new osg::Uniform("flowArea", area));
        }
        defineMap["wobblyShores"] = Settings::water().mWobblyShores ? "1" : "0";

        Stereo::shaderStereoDefines(defineMap);

        Shader::ShaderManager& shaderMgr = mResourceSystem->getSceneManager()->getShaderManager();
        osg::ref_ptr<osg::Program> program = shaderMgr.getProgram("water", defineMap);

        constexpr VFS::Path::NormalizedView waterImage("textures/omw/water_nm.png");
        osg::ref_ptr<osg::Texture2D> normalMap(
            new osg::Texture2D(mResourceSystem->getImageManager()->getImage(waterImage)));
        normalMap->setWrap(osg::Texture::WRAP_S, osg::Texture::REPEAT);
        normalMap->setWrap(osg::Texture::WRAP_T, osg::Texture::REPEAT);
        mResourceSystem->getSceneManager()->applyFilterSettings(normalMap);

        mRainSettingsUpdater = new RainSettingsUpdater();
        node->setUpdateCallback(mRainSettingsUpdater);

        mShaderWaterStateSetUpdater = new ShaderWaterStateSetUpdater(
            this, mResourceSystem, mReflection, mRipples, std::move(program), std::move(normalMap));
        node->addCullCallback(mShaderWaterStateSetUpdater);
    }

    void Water::processChangedSettings(const Settings::CategorySettingVector& settings)
    {
        updateWaterMaterial();
    }

    Water::~Water()
    {
        mParent->removeChild(mWaterNode);

        if (mReflection)
        {
            mParent->removeChild(mReflection);
            mReflection = nullptr;
        }
        if (mRipples)
        {
            mParent->removeChild(mRipples);
            mRipples = nullptr;
            mSimulation->setRipples(nullptr);
        }
    }

    void Water::listAssetsToPreload(std::vector<VFS::Path::Normalized>& textures)
    {
        const int frameCount = std::clamp(Fallback::Map::getInt("Water_SurfaceFrameCount"), 0, 320);
        std::string_view texture = Fallback::Map::getString("Water_SurfaceTexture");
        for (int i = 0; i < frameCount; ++i)
        {
            std::ostringstream texname;
            texname << "textures/water/" << texture << std::setw(2) << std::setfill('0') << i << ".dds";
            textures.emplace_back(texname.str());
        }
    }

    void Water::setEnabled(bool enabled)
    {
        mEnabled = enabled;
        updateVisible();
    }

    void Water::changeCell(const MWWorld::CellStore* store)
    {
        bool isInterior = !store->getCell()->isExterior();
        bool wasInterior = mInterior;
        if (!isInterior)
        {
            mWaterNode->setPosition(
                getSceneNodeCoordinates(store->getCell()->getGridX(), store->getCell()->getGridY()));
            mInterior = false;
        }
        else
        {
            mWaterNode->setPosition(osg::Vec3f(0, 0, mTop));
            mInterior = true;
        }
        if (mInterior != wasInterior && mReflection)
            mReflection->setInterior(mInterior);
    }

    void Water::setHeight(const float height)
    {
        mTop = height;

        mSimulation->setWaterHeight(height);

        osg::Vec3f pos = mWaterNode->getPosition();
        pos.z() = height;
        mWaterNode->setPosition(pos);

        if (mReflection)
            mReflection->setWaterLevel(mTop);
    }

    void Water::setRainIntensity(float rainIntensity)
    {
        if (mRainSettingsUpdater)
            mRainSettingsUpdater->setRainIntensity(rainIntensity);
    }

    void Water::setGroundHeight(std::function<float(const osg::Vec3f&)> height)
    {
        mGroundHeight = std::move(height);
        if (mReflection)
            mReflection->setGroundHeight(mGroundHeight);
    }

    void Water::setWind(float wind)
    {
        mWantedWaveHeight = 4.f + 56.f * std::clamp(wind, 0.f, 0.9f);
        // Whoever arrives in the middle of a storm finds the sea already rough
        if (mWaveHeight == 0.f)
            mWaveHeight = mWantedWaveHeight * mShelter;
    }

    void Water::update(float dt, bool paused)
    {
        if (!paused)
        {
            mWaveHeight += (mWantedWaveHeight * mShelter - mWaveHeight) * (1.f - std::exp(-dt / 9.f));
            mSimulation->update(dt);
        }

        if (mRipples)
        {
            mRipples->setPaused(paused);
        }
    }

    void Water::updateVisible()
    {
        bool visible = mEnabled && mToggled;
        mWaterNode->setNodeMask(visible ? ~0u : 0u);
        if (mReflection)
            mReflection->setNodeMask(visible ? Mask_RenderToTexture : 0u);
        if (mRipples)
            mRipples->setNodeMask(visible ? Mask_RenderToTexture : 0u);
    }

    bool Water::toggle()
    {
        mToggled = !mToggled;
        updateVisible();
        return mToggled;
    }

    bool Water::isUnderwater(const osg::Vec3f& pos) const
    {
        return pos.z() < mTop && mToggled && mEnabled;
    }

    bool Water::isUnderWaves(const osg::Vec3f& pos, double time) const
    {
        if (!mToggled || !mEnabled)
            return false;
        const float height = getWaveHeight();
        if (height <= 0.f || std::abs(pos.z() - mTop) > height * 1.2f + 14.f)
            return isUnderwater(pos);
        return pos.z() < mTop + getSurface(pos, time);
    }

    float Water::getSurface(const osg::Vec3f& pos, double time) const
    {
        // The same as waveAt in lib/water/waves.glsl
        const float height = getWaveHeight();
        const auto depthAt = [&](float x, float y) {
            return mGroundHeight ? mTop - mGroundHeight(pos + osg::Vec3f(x, y, 0.f)) : 2000.f;
        };
        const float depth = depthAt(0.f, 0.f);
        float sum = height * waveOpen(osg::Vec2f(pos.x(), pos.y()), time) * waveRoom(depth);
        if (depth > 4.f && depth < 560.f)
        {
            const osg::Vec2f rise((depthAt(110.f, 0.f) - depthAt(-110.f, 0.f)) / 220.f,
                (depthAt(0.f, 110.f) - depthAt(0.f, -110.f)) / 220.f);
            sum += waveSurf(depth, rise.length(), height, time);
        }
        return sum;
    }

    float Water::getLift(const osg::Vec3f& pos, double time) const
    {
        const float depth = mGroundHeight ? mTop - mGroundHeight(pos) : 2000.f;
        const float room = std::max(waveRoom(depth), std::clamp((depth - 30.f) / 500.f, 0.f, 0.3f));
        return getWaveHeight() * waveOpen(osg::Vec2f(pos.x(), pos.y()), time) * room;
    }

    osg::Vec3f Water::getSceneNodeCoordinates(int gridX, int gridY)
    {
        return osg::Vec3f(static_cast<float>(gridX * Constants::CellSizeInUnits + (Constants::CellSizeInUnits / 2)),
            static_cast<float>(gridY * Constants::CellSizeInUnits + (Constants::CellSizeInUnits / 2)), mTop);
    }

    void Water::addEmitter(const MWWorld::Ptr& ptr, float scale, float force)
    {
        mSimulation->addEmitter(ptr, scale, force);
    }

    void Water::removeEmitter(const MWWorld::Ptr& ptr)
    {
        mSimulation->removeEmitter(ptr);
    }

    void Water::updateEmitterPtr(const MWWorld::Ptr& old, const MWWorld::Ptr& ptr)
    {
        mSimulation->updateEmitterPtr(old, ptr);
    }

    void Water::emitRipple(const osg::Vec3f& pos)
    {
        mSimulation->emitRipple(pos);
    }

    void Water::removeCell(const MWWorld::CellStore* store)
    {
        mSimulation->removeCell(store);
    }

    void Water::clearRipples()
    {
        mSimulation->clear();
    }

    void Water::showWorld(bool show)
    {
        if (mReflection)
            mReflection->showWorld(show);
        mShowWorld = show;
    }

}
