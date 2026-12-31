#version 120

#include "lib/core/vertex.h.glsl"

// Blood, sparks, flames and everything else that flies for a moment. See apps/openmw/mwrender/impacts.cpp
uniform vec2 screenRes;

varying vec2 flyAt;
varying vec4 flyColour;
varying vec4 flyMore;       // age from 0 to 1, chance, seconds, kind
varying vec3 flyView;
varying float flySize;
varying float flyThin;

void main()
{
    vec2 corner = gl_MultiTexCoord0.xy;
    float size = gl_MultiTexCoord0.z;
    float kind = gl_MultiTexCoord0.w;
    vec4 middle = gl_ModelViewMatrix * gl_Vertex;
    float far = length(middle.xyz);
    vec4 colour = gl_Color;
    float thin = 0.0;

    // right in front of the eyes, clouds and flames stay small and thin, so that one can see past them
    if ((kind > 0.5 && kind < 1.5) || (kind > 2.5 && kind < 4.5))
    {
        float by = 1.0 - smoothstep(70.0, 260.0, far);
        size = mix(size, min(size, far * 0.13), by);
        if (kind > 2.5 && kind < 3.5) thin = by;
        else colour.a *= mix(1.0, 0.55, by);
    }

    // nothing gets smaller than a dot, it only gets fainter
    float dots = size * gl_ProjectionMatrix[1][1] * 0.5 * screenRes.y / max(far, 1.0);
    if (kind < 0.5 || (kind > 1.5 && kind < 2.5) || kind > 3.5)
        if (dots < 0.8)
        {
            float less = max(dots / 0.8, 0.05);
            size /= less;
            colour.a *= less;
            if (kind > 1.5) colour.rgb *= less;
        }

    vec3 along = mat3(gl_ModelViewMatrix) * gl_MultiTexCoord1.xyz;
    vec3 look = middle.xyz / max(far, 1e-3);
    vec3 shown = along - look * dot(along, look);
    float reach = length(shown);
    if (reach > 1e-3 && (kind < 0.5 || (kind > 1.5 && kind < 2.5) || (kind > 4.5 && kind < 5.5)))
    {
        vec3 ahead = shown / reach;
        vec3 side = normalize(cross(ahead, look));
        middle.xyz += along * corner.x + ahead * corner.x * size + side * corner.y * size;
    }
    else
    {
        float c = cos(gl_MultiTexCoord1.w), s = sin(gl_MultiTexCoord1.w);
        // flames always point up
        if (kind > 2.5 && kind < 3.5) { c = cos(gl_MultiTexCoord1.w * 0.12); s = sin(gl_MultiTexCoord1.w * 0.12); }
        vec3 right = normalize(cross(look, mat3(gl_ModelViewMatrix) * vec3(0.0, 0.0, 1.0) + vec3(0.0, 1e-4, 0.0)));
        vec3 up = cross(right, look);
        vec2 turned = vec2(corner.x * c - corner.y * s, corner.x * s + corner.y * c) * size;
        middle.xyz += right * turned.x + up * turned.y * (kind > 2.5 && kind < 3.5 ? 1.35 : 1.0);
    }
    flyAt = corner;
    flyColour = colour;
    flyMore = vec4(gl_MultiTexCoord2.xyz, kind);
    flyView = middle.xyz;
    flySize = size;
    flyThin = thin;
    gl_Position = viewToClip(middle);
}
