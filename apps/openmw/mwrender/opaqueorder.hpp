#ifndef OPENMW_MWRENDER_OPAQUEORDER_H
#define OPENMW_MWRENDER_OPAQUEORDER_H

#include <map>
#include <vector>

#include <osg/ref_ptr>
#include <osgUtil/RenderBin>
#include <osgUtil/RenderLeaf>
#include <osgUtil/StateGraph>

namespace osg
{
    class StateSet;
}

namespace MWRender
{
    /// Draws the solid part of the scene from near to far, and lays down the depth of the large solid pieces first, so
    /// that the expensive shaders do not run for pixels that end up hidden. The picture is the same either way.
    class OpaqueOrder : public osgUtil::RenderBin::SortCallback
    {
    public:
        OpaqueOrder(bool nearFirst, float depthFirstSize);

        void sortImplementation(osgUtil::RenderBin* bin) override;

        /// to be called while culling, before anything is added to the stage
        void prepare(osgUtil::RenderBin* stage);

    private:
        struct Check
        {
            const osgUtil::StateGraph* mBase;
            bool mSolid;
        };

        const Check& check(const osgUtil::StateGraph* graph);
        void collect(const osgUtil::RenderBin& bin, osgUtil::RenderBin& target);

        bool mNearFirst;
        float mDepthFirstSize;
        osg::ref_ptr<osg::StateSet> mDepthOnly;
        std::map<const osgUtil::StateGraph*, Check> mChecked;
    };
}

#endif
