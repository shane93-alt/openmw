#include "expressions.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <osg/NodeVisitor>
#include <osg/Transform>

#include <components/nifosg/controller.hpp>
#include <components/sceneutil/morphgeometry.hpp>

namespace MWRender
{
    namespace
    {
        float smooth(float low, float high, float value)
        {
            const float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
            return t * t * (3.f - 2.f * t);
        }

        struct Found
        {
            SceneUtil::MorphGeometry* mGeometry;
            const NifOsg::GeomMorpherController* mController;
            osg::Matrixf mToHead;
        };

        class FindFaces : public osg::NodeVisitor
        {
        public:
            FindFaces()
                : osg::NodeVisitor(TRAVERSE_ALL_CHILDREN)
            {
            }

            void apply(osg::Drawable& drawable) override
            {
                auto* const geometry = dynamic_cast<SceneUtil::MorphGeometry*>(&drawable);
                if (geometry == nullptr || geometry->getMorphTargetList().size() < 3)
                    return;
                for (const osg::Callback* callback = geometry->getUpdateCallback(); callback != nullptr;
                     callback = callback->getNestedCallback())
                    if (const auto* controller = dynamic_cast<const NifOsg::GeomMorpherController*>(callback))
                    {
                        mFound.push_back(Found{ geometry, controller, osg::computeLocalToWorld(getNodePath()) });
                        return;
                    }
            }

            std::vector<Found> mFound;
        };

        /// Half the distance between the eyes, and the heights of eyes and mouth
        struct Marks
        {
            float mEye = 0.f;
            float mEyes = 0.f;
            float mMouth = 0.f;
            /// How far the lids have to go to close them
            float mLids = 0.f;
        };

        /// Which target opens the mouth and which one closes the eyes
        std::pair<std::size_t, std::size_t> findTargets(const Found& found, const Expressions::Times& times)
        {
            const SceneUtil::MorphGeometry::MorphTargetList& targets = found.mGeometry->getMorphTargetList();
            const auto rise = [&](std::size_t target, float start, float stop) {
                float largest = 0.f;
                for (const osg::Vec3f& offset : *targets[target].getOffsets())
                    largest = std::max(largest, offset.length2());
                if (largest < 0.02f * 0.02f)
                    return -1.f;
                const float before = found.mController->getWeightAt(target, start);
                float most = 0.f;
                for (int i = 1; i <= 12; ++i)
                    most = std::max(most, found.mController->getWeightAt(target, start + (stop - start) * i / 12.f));
                return most - before;
            };
            std::pair<std::size_t, std::size_t> result{ 0, 0 };
            float best = 0.1f;
            for (std::size_t i = 1; i < targets.size(); ++i)
                if (const float value = rise(i, times.mTalkStart, times.mTalkStop); value > best)
                {
                    best = value;
                    result.first = i;
                }
            best = 0.1f;
            for (std::size_t i = 1; i < targets.size(); ++i)
                if (i != result.first)
                    if (const float value = rise(i, times.mBlinkStart, times.mBlinkStop); value > best)
                    {
                        best = value;
                        result.second = i;
                    }
            return result;
        }

        bool findMarks(const Found& found, std::size_t talk, std::size_t blink, Marks& marks)
        {
            const SceneUtil::MorphGeometry::MorphTargetList& targets = found.mGeometry->getMorphTargetList();
            const osg::Vec3Array& base = *targets[0].getOffsets();
            const osg::Vec3Array& lids = *targets[blink].getOffsets();
            const osg::Vec3Array& jaw = *targets[talk].getOffsets();
            if (lids.size() != base.size() || jaw.size() != base.size())
                return false;

            const auto drop = [&](const osg::Vec3Array& offsets, std::size_t i) {
                return std::max(-osg::Matrixf::transform3x3(offsets[i], found.mToHead).z(), 0.f);
            };
            float most = 0.f;
            for (std::size_t i = 0; i < base.size(); ++i)
                most = std::max(most, drop(lids, i));
            float sum[2] = { 0.f, 0.f };
            float across[2] = { 0.f, 0.f };
            float height = 0.f;
            for (std::size_t i = 0; i < base.size(); ++i)
            {
                const float weight = drop(lids, i);
                if (weight < most * 0.5f)
                    continue;
                const osg::Vec3f place = found.mToHead.preMult(base[i]);
                const int side = place.x() > 0.f ? 1 : 0;
                sum[side] += weight;
                across[side] += weight * std::abs(place.x());
                height += weight * place.z();
            }
            if (most < 0.05f || sum[0] <= 0.f || sum[1] <= 0.f)
                return false;
            marks.mLids = most;
            marks.mEye = 0.5f * (across[0] / sum[0] + across[1] / sum[1]);
            marks.mEyes = height / (sum[0] + sum[1]);

            // The lower lip goes down with the jaw and the upper one does not
            std::vector<std::pair<float, float>> middle;
            for (std::size_t i = 0; i < base.size(); ++i)
            {
                const osg::Vec3f place = found.mToHead.preMult(base[i]);
                if (std::abs(place.x()) < 1.f && place.z() < marks.mEyes - 1.5f && place.z() > marks.mEyes - 9.f)
                    middle.emplace_back(drop(jaw, i), place.z());
            }
            if (middle.size() < 8)
                return false;
            const auto percentile = [](std::vector<float>& values, float part) {
                const auto at = values.begin() + static_cast<std::ptrdiff_t>((values.size() - 1) * part);
                std::nth_element(values.begin(), at, values.end());
                return *at;
            };
            std::vector<float> values;
            for (const auto& [down, z] : middle)
                values.push_back(down);
            const float enough = 0.55f * percentile(values, 0.98f);
            values.clear();
            for (const auto& [down, z] : middle)
                if (down > enough)
                    values.push_back(z);
            if (values.size() < 3)
                return false;
            marks.mMouth = percentile(values, 0.97f);
            const float tall = marks.mEyes - marks.mMouth;
            return tall > 3.2f && tall < 6.8f && marks.mEye > 1.f && marks.mEye < 3.2f;
        }

        /// Some eyes are narrow to begin with
        float getRoom(const Marks& marks)
        {
            return smooth(0.07f, 0.19f, marks.mLids / std::max(marks.mEyes - marks.mMouth, 0.1f));
        }

        constexpr std::size_t sMade = Expressions::Open;

        /// Worked out once for every kind of head and kept with it
        class Shapes : public osg::Referenced
        {
        public:
            std::array<osg::ref_ptr<osg::Vec3Array>, sMade> mOffsets;
        };

        osg::ref_ptr<Shapes> makeShapes(const Found& found, const Marks& marks)
        {
            const osg::Vec3Array& base = *found.mGeometry->getMorphTarget(0).getOffsets();
            const osg::Matrixf back = osg::Matrixf::inverse(found.mToHead);
            const float d = marks.mEyes - marks.mMouth;
            const float eye = marks.mEye;
            const float mouth = marks.mMouth;
            const float brows = marks.mEyes + 0.42f * d;
            const float corners = 0.8f * eye;
            const float room = getRoom(marks);

            osg::ref_ptr<Shapes> shapes = new Shapes;
            for (osg::ref_ptr<osg::Vec3Array>& offsets : shapes->mOffsets)
                offsets = new osg::Vec3Array(static_cast<unsigned>(base.size()));

            for (std::size_t i = 0; i < base.size(); ++i)
            {
                const osg::Vec3f place = found.mToHead.preMult(base[i]);
                const float a = std::abs(place.x());
                const float front = 1.f - smooth(-2.45f, -0.35f, place.y());
                if (front <= 0.f)
                    continue;
                const float side = (place.x() < 0.f ? -1.f : 1.f) * smooth(0.f, 0.12f * d, a);
                const float off = std::abs(side);
                const auto around = [&](float x, float z, float wide, float high) {
                    const float dx = (a - x) / (wide * d);
                    const float dz = (place.z() - z) / (high * d);
                    return std::exp(-dx * dx - dz * dz) * front * d;
                };
                const float corner = around(corners, mouth, 0.30f, 0.26f) * off;
                const float cheek = around(1.12f * eye, mouth + 0.52f * d, 0.34f, 0.26f) * (0.55f + 0.45f * room);
                const float under = around(eye, marks.mEyes - 0.16f * d, 0.34f, 0.10f) * (0.2f + 0.8f * room);
                const float inner = around(0.38f * eye, brows, 0.24f, 0.22f);
                const float outer = around(1.35f * eye, brows, 0.36f, 0.22f);
                const float brow = around(0.9f * eye, brows, 0.8f, 0.24f);
                const float nose = around(0.30f * eye, mouth + 0.45f * d, 0.16f, 0.16f);
                const float upper = around(0.f, mouth + 0.13f * d, 0.45f, 0.12f);
                const float chin = around(0.f, mouth - 0.18f * d, 0.40f, 0.14f);
                const float lips = around(0.f, mouth, 0.42f, 0.22f);

                const auto put = [&](Expressions::Shape shape, float x, float y, float z) {
                    (*shapes->mOffsets[shape])[static_cast<unsigned>(i)]
                        = osg::Matrixf::transform3x3(osg::Vec3f(x, y, z), back);
                };
                put(Expressions::Smile, side * (corner * 0.085f + cheek * 0.02f), corner * 0.05f - cheek * 0.035f,
                    corner * 0.10f + cheek * 0.055f + under * 0.05f);
                put(Expressions::Sad, 0.f, 0.f, -corner * 0.115f + inner * 0.155f - outer * 0.06f + chin * 0.035f);
                put(Expressions::Anger, -side * inner * 0.06f, -inner * 0.03f,
                    -inner * 0.125f + outer * 0.02f + nose * 0.05f - corner * 0.045f + under * 0.03f);
                put(Expressions::Raised, 0.f, 0.f, brow * 0.14f);
                put(Expressions::Pain, side * corner * 0.10f, corner * 0.05f - cheek * 0.02f,
                    corner * 0.01f - inner * 0.15f + cheek * 0.075f + under * 0.09f + upper * 0.075f + nose * 0.04f
                        - chin * 0.03f);
                put(Expressions::Round, -side * corner * 0.11f, -lips * 0.06f, 0.f);
                put(Expressions::Wide, side * corner * 0.09f, corner * 0.045f, corner * 0.02f);
            }
            return shapes;
        }
    }

    Expressions::Expressions() = default;
    Expressions::~Expressions() = default;

    void Expressions::attach(osg::Node& head, const Times& times)
    {
        mParts.clear();
        mWeights.fill(0.f);

        FindFaces visitor;
        head.accept(visitor);
        // Beards and brows of their own follow the face they are on
        std::sort(visitor.mFound.begin(), visitor.mFound.end(), [](const Found& left, const Found& right) {
            return left.mGeometry->getMorphTarget(0).getOffsets()->size()
                > right.mGeometry->getMorphTarget(0).getOffsets()->size();
        });

        Marks marks;
        bool known = false;
        for (const Found& found : visitor.mFound)
        {
            const auto [talk, blink] = findTargets(found, times);
            if (talk == 0 || blink == 0)
                continue;
            if (!known && !(known = findMarks(found, talk, blink, marks)))
                return;

            osg::Vec3Array& base = *found.mGeometry->getMorphTarget(0).getOffsets();
            auto* shapes = dynamic_cast<Shapes*>(base.getUserData());
            if (shapes == nullptr)
            {
                const osg::ref_ptr<Shapes> made = makeShapes(found, marks);
                base.setUserData(made);
                shapes = made.get();
            }
            mEyeRoom = getRoom(marks);
            Part part{ found.mGeometry, found.mGeometry->getMorphTargetList().size() };
            const osg::ref_ptr<osg::Vec3Array> open = found.mGeometry->getMorphTarget(talk).getOffsets();
            const osg::ref_ptr<osg::Vec3Array> shut = found.mGeometry->getMorphTarget(blink).getOffsets();
            for (const osg::ref_ptr<osg::Vec3Array>& offsets : shapes->mOffsets)
                found.mGeometry->addMorphTarget(offsets, 0.f);
            found.mGeometry->addMorphTarget(open, 0.f);
            found.mGeometry->addMorphTarget(shut, 0.f);
            mParts.push_back(std::move(part));
        }
    }

    void Expressions::set(const std::array<float, Count>& weights)
    {
        if (mParts.empty())
            return;
        for (std::size_t i = 0; i < Count; ++i)
        {
            // Not worth moving thousands of points for
            const float weight = std::abs(weights[i]) < 0.01f ? 0.f : weights[i];
            if (weight == mWeights[i] || (weight != 0.f && std::abs(weight - mWeights[i]) < 0.012f))
                continue;
            mWeights[i] = weight;
            for (const Part& part : mParts)
            {
                part.mGeometry->getMorphTarget(static_cast<unsigned>(part.mFirst + i)).setWeight(weight);
                part.mGeometry->dirty();
            }
        }
    }
}
