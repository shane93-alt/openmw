#ifndef OPENMW_MWRENDER_WAVES_H
#define OPENMW_MWRENDER_WAVES_H

#include <osg/Geometry>
#include <osg/Vec2f>
#include <osg/ref_ptr>

namespace MWRender
{
    /// Rings around the viewer, from far to near, so that near waves are drawn over those behind them
    osg::ref_ptr<osg::Geometry> createWaveGeometry();

    /// Height of what rolls onto a beach, on top of the open sea
    /// @param rise how steeply the ground goes up here
    float waveSurf(float depth, float rise, float height, double time);

    /// Height of the open sea for waves of height one. The same as in lib/water/waves.glsl
    float waveOpen(const osg::Vec2f& position, double time);

    /// How much of the open sea's waves there is room for in water of this depth
    float waveRoom(float depth);
}

#endif
