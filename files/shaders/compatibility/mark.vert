#version 120

#include "lib/core/vertex.h.glsl"

// Stains: a box each, painted on whatever is inside. See apps/openmw/mwrender/impacts.cpp
varying vec3 markView;
varying vec3 markMiddle;
varying vec3 markAlong;
varying vec3 markNormal;
varying vec4 markColour;
varying vec4 markMore;      // when it began, how long it stays, chance, half of its depth
varying vec4 markSize;      // half its length and width, kind

void main()
{
    vec4 view = gl_ModelViewMatrix * gl_Vertex;
    markView = view.xyz;
    markAlong = mat3(gl_ModelViewMatrix) * gl_MultiTexCoord3.xyz;
    markNormal = mat3(gl_ModelViewMatrix) * gl_MultiTexCoord4.xyz;
    vec3 at = gl_MultiTexCoord0.xyz;
    markMiddle = view.xyz - markAlong * (at.x * gl_MultiTexCoord2.x) - cross(markNormal, markAlong) * (at.y * gl_MultiTexCoord2.y)
        - markNormal * (at.z * gl_MultiTexCoord1.w);
    markColour = gl_Color;
    markMore = gl_MultiTexCoord1;
    markSize = vec4(gl_MultiTexCoord2.xy, gl_MultiTexCoord0.w, 0.0);
    gl_Position = viewToClip(view);
}
