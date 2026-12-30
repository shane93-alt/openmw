#include "opaqueorder.hpp"

#include <algorithm>
#include <cmath>

#include <osg/AlphaFunc>
#include <osg/ColorMask>
#include <osg/PolygonOffset>
#include <osg/Program>
#include <osg/StateSet>
#include <osgUtil/RenderStage>

#include <components/sceneutil/depth.hpp>

namespace
{
    constexpr int sDepthBin = -1000;

    const char* const sVertex = R"(#version 120
uniform mat4 projectionMatrix;
void main()
{
    vec4 viewPos = gl_ModelViewMatrix * gl_Vertex;
    gl_Position = projectionMatrix * viewPos;
    gl_ClipVertex = viewPos;
}
)";

    const char* const sFragment = R"(#version 120
void main()
{
    gl_FragData[0] = vec4(1.0);
}
)";
}

namespace MWRender
{
    OpaqueOrder::OpaqueOrder(bool nearFirst, float depthFirstSize)
        : mNearFirst(nearFirst)
        , mDepthFirstSize(depthFirstSize)
        , mDepthOnly(new osg::StateSet)
    {
        constexpr auto force = osg::StateAttribute::ON | osg::StateAttribute::OVERRIDE;

        osg::ref_ptr<osg::Program> program = new osg::Program;
        program->addShader(new osg::Shader(osg::Shader::VERTEX, sVertex));
        program->addShader(new osg::Shader(osg::Shader::FRAGMENT, sFragment));

        mDepthOnly->setAttributeAndModes(program, force);
        mDepthOnly->setAttributeAndModes(new osg::ColorMask(false, false, false, false), force);
        mDepthOnly->setAttributeAndModes(new SceneUtil::AutoDepth, force);
        // A little farther away than the real thing, so that rounding never hides the surface itself.
        const float away = SceneUtil::AutoDepth::isReversed() ? -1.f : 1.f;
        mDepthOnly->setAttributeAndModes(new osg::PolygonOffset(2.f * away, 16.f * away), force);
        mDepthOnly->setMode(GL_BLEND, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
        // Large pieces only, and only what faces the camera: anything left out is simply drawn as before.
        mDepthOnly->setMode(GL_CULL_FACE, force);
    }

    void OpaqueOrder::prepare(osgUtil::RenderBin* stage)
    {
        if (mDepthFirstSize > 0.f)
            stage->find_or_insert(sDepthBin, "RenderBin");
        stage->setSortCallback(this);
    }

    const OpaqueOrder::Check& OpaqueOrder::check(const osgUtil::StateGraph* graph)
    {
        const auto found = mChecked.find(graph);
        if (found != mChecked.end())
            return found->second;

        Check result{ nullptr, true };
        if (graph->_parent)
            result = check(graph->_parent);

        if (const osg::StateSet* ss = graph->getStateSet())
        {
            if (ss->getUniform("projectionMatrix"))
            {
                // the first one is the view itself; another below it (the hands, the sky) has a view of its own
                if (result.mBase)
                    result.mSolid = false;
                else
                    result = Check{ graph, true };
            }
            else if (result.mBase)
            {
                const auto& modes = ss->getModeList();
                const auto blend = modes.find(GL_BLEND);
                if (blend != modes.end() && (blend->second & osg::StateAttribute::ON))
                    result.mSolid = false;
                for (const GLenum mode : { GLenum(GL_STENCIL_TEST), GLenum(GL_POLYGON_OFFSET_FILL) })
                {
                    const auto it = modes.find(mode);
                    if (it != modes.end() && (it->second & osg::StateAttribute::ON))
                        result.mSolid = false;
                }
                const auto depthTest = modes.find(GL_DEPTH_TEST);
                if (depthTest != modes.end() && !(depthTest->second & osg::StateAttribute::ON))
                    result.mSolid = false;

                for (const auto& [type, attribute] : ss->getAttributeList())
                {
                    switch (type.first)
                    {
                        case osg::StateAttribute::ALPHAFUNC:
                            if (static_cast<const osg::AlphaFunc*>(attribute.first.get())->getFunction()
                                != osg::AlphaFunc::ALWAYS)
                                result.mSolid = false;
                            break;
                        case osg::StateAttribute::DEPTH:
                        {
                            const auto* depth = static_cast<const osg::Depth*>(attribute.first.get());
                            if (!depth->getWriteMask() || depth->getFunction() != osg::Depth::LEQUAL)
                                result.mSolid = false;
                            break;
                        }
                        case osg::StateAttribute::FRONTFACE:
                        case osg::StateAttribute::COLORMASK:
                        case osg::StateAttribute::POLYGONMODE:
                        case osg::StateAttribute::CLIPPLANE:
                        case osg::StateAttribute::VIEWPORT:
                            result.mSolid = false;
                            break;
                        default:
                            break;
                    }
                }
            }
        }

        return mChecked.emplace(graph, result).first->second;
    }

    void OpaqueOrder::collect(const osgUtil::RenderBin& bin, osgUtil::RenderBin& target)
    {
        const bool ground = &bin != static_cast<const osgUtil::RenderBin*>(target.getStage());
        osgUtil::StateGraph* graph = nullptr;
        std::vector<osg::ref_ptr<osgUtil::RenderLeaf>> leaves;

        for (const osgUtil::StateGraph* source : const_cast<osgUtil::RenderBin&>(bin).getStateGraphList())
        {
            const osgUtil::StateGraph* tested = ground && source->_parent ? source->_parent : source;
            const Check* state = nullptr;
            for (const auto& leaf : source->_leaves)
            {
                if (!leaf->_drawable || !leaf->_modelview)
                    continue;
                // not worth it for what covers little of the screen
                const osg::BoundingSphere& bound = leaf->_drawable->getBound();
                if (!bound.valid() || bound.radius() < mDepthFirstSize * std::max(leaf->_depth, 1.f))
                    continue;
                if (!state)
                    state = &check(tested);
                if (!state->mSolid || !state->mBase)
                    break;
                if (!graph)
                    graph = const_cast<osgUtil::StateGraph*>(state->mBase)->find_or_insert(mDepthOnly.get());
                if (graph->_parent != state->mBase)
                    break;

                osg::ref_ptr<osgUtil::RenderLeaf> copy = new osgUtil::RenderLeaf(
                    leaf->_drawable, leaf->_projection.get(), leaf->_modelview.get(), leaf->_depth);
                leaves.push_back(copy);
            }
        }

        if (leaves.empty())
            return;

        std::sort(leaves.begin(), leaves.end(), [](const auto& l, const auto& r) { return l->_depth < r->_depth; });
        if (graph->leaves_empty())
            target.addStateGraph(graph);
        for (const auto& leaf : leaves)
        {
            graph->addLeaf(leaf.get());
            // counted once already, by the real one
            leaf->_dynamic = false;
        }
    }

    void OpaqueOrder::sortImplementation(osgUtil::RenderBin* bin)
    {
        if (mDepthFirstSize > 0.f)
        {
            auto& bins = bin->getRenderBinList();
            const auto target = bins.find(sDepthBin);
            if (target != bins.end())
            {
                mChecked.clear();
                collect(*bin, *target->second);
                const auto ground = bins.find(0);
                if (ground != bins.end())
                    collect(*ground->second, *target->second);
            }
        }

        if (mNearFirst)
        {
            // Coarse steps, so that pieces that share their state mostly stay together.
            std::vector<std::pair<int, osgUtil::StateGraph*>> order;
            auto& graphs = bin->getStateGraphList();
            order.reserve(graphs.size());
            for (osgUtil::StateGraph* graph : graphs)
            {
                graph->sortFrontToBack();
                const float distance = graph->_leaves.empty() ? 0.f : graph->_leaves.front()->_depth;
                order.emplace_back(static_cast<int>(2.f * std::log2(std::max(distance, 128.f))), graph);
            }
            std::stable_sort(
                order.begin(), order.end(), [](const auto& l, const auto& r) { return l.first < r.first; });
            std::transform(order.begin(), order.end(), graphs.begin(), [](const auto& v) { return v.second; });
        }
    }
}
