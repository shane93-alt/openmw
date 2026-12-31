#version 120

#include "lib/core/vertex.h.glsl"

// Motes, leaves, ash, glitter and fireflies around the player. See apps/openmw/mwrender/airborne.cpp
uniform mat4 osg_ViewMatrixInverse;
uniform float airAmount[5];
uniform vec3 airDrift[5];
uniform float airTime;
uniform vec3 airSun;
uniform vec3 airAmbient;
uniform vec3 airToSun;
uniform float airWater;
uniform float airWind;
#if @groundMap
uniform sampler2D groundMap;
uniform vec3 groundOrigin;
#endif

varying vec2 airAt;
varying vec4 airColour;
varying float airKind;

const vec3 BOX = vec3(1500.0, 1500.0, 700.0);

vec3 wave(vec3 often, vec3 when)
{
    // whole numbers of turns in the time after which it starts over
    return sin(airTime * floor(often * 100.0) * 0.01 + when * 6.2832);
}

void main()
{
    int kind = int(gl_Vertex.z + 0.5);
    vec4 chance = gl_MultiTexCoord0, own = gl_MultiTexCoord1;
    vec2 corner = gl_Vertex.xy;
    airAt = corner; airKind = gl_Vertex.z; airColour = vec4(0.0);
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    float amount = airAmount[kind];
    if (chance.w > amount)
        return;

    vec3 eye = osg_ViewMatrixInverse[3].xyz;
    vec3 middle = eye;
    float size = 0.4, alpha = 1.0;
    vec3 place = chance.xyz * BOX + airDrift[kind];
    float turning = airWind;
    if (kind == 0)
        place += wave(vec3(0.31, 0.27, 0.41) + own.xyz * 0.3, own.xyz) * vec3(14.0, 14.0, 8.0);
    else if (kind == 1)
        place += wave(vec3(0.9, 1.1, 1.6) + own.xyz * 0.5, own.xyz) * vec3(26.0, 26.0, 7.0);
    else if (kind == 4)
    {
        // wanders about, with short quick turns
        place += wave(vec3(0.11, 0.13, 0.09) + own.xyz * 0.12, own.yzx) * vec3(110.0, 110.0, 24.0)
            + wave(vec3(0.7, 0.8, 0.9) + own.zxy * 0.5, own.xyz) * vec3(16.0, 16.0, 9.0);
    }
    else
        place += wave(vec3(0.5, 0.6, 0.7) + own.xyz * 0.6, own.xyz) * vec3(12.0, 12.0, 6.0);
    vec3 away = mod(place - middle + BOX * 0.5, BOX) - BOX * 0.5;

    if (kind == 4)
    {
        // close to the ground, whatever height that is
        float ground = airWater;
#if @groundMap
        if (groundOrigin.z > 0.0)
            ground = max(ground, texture2DLod(groundMap, ((eye.xy + away.xy - groundOrigin.xy) / 128.0 + 0.5) / 193.0, 0.0).a);
#endif
        float above = 14.0 + 120.0 * own.z * own.z + 12.0 * sin(airTime * 0.4 + own.x * 6.2832);
        away.z = ground + above - eye.z;
    }
    vec3 at = eye + away;
    if (at.z < airWater + 1.0)
        return;

    float far = length(away);
    float fade = (1.0 - smoothstep(420.0, 720.0, far)) * smoothstep(9.0, 26.0, far);
    // where the box starts over, things fade as well
    fade *= 1.0 - smoothstep(280.0, 345.0, abs(away.z)) * (kind == 4 ? 0.0 : 1.0);
    // those that have just begun to be there grow
    fade *= smoothstep(0.0, 0.04, amount - chance.w + 0.02);
    if (fade <= 0.0)
        return;

    vec3 toEye = -away / max(far, 1e-3);
    vec3 toSun = normalize(airToSun);
    float ahead = max(dot(-toEye, toSun), 0.0);
    vec3 across = normalize(vec3(-toEye.y, toEye.x, 1e-4));
    vec3 up = cross(toEye, across);
    vec3 light = airAmbient + airSun * 0.55;
    if (kind == 0)
    {
        size = 0.28 + 0.35 * own.w * own.w;
        // seen against the sun they light up
        light = airAmbient * 0.9 + airSun * (0.35 + 1.5 * pow(ahead, 5.0));
        airColour = vec4(light * vec3(1.0, 0.95, 0.82), 1.0);
        alpha = 0.55;
    }
    else if (kind == 1)
    {
        size = 2.1 + 1.6 * own.w;
        // tumbles, and rolls over while it falls
        float a = airTime * floor(100.0 + own.x * 180.0) * 0.01 + own.y * 6.2832, b = airTime * floor(60.0 + own.z * 120.0) * 0.01 + own.w * 6.2832;
        vec3 one = vec3(cos(a) * cos(b), sin(a) * cos(b), sin(b));
        vec3 two = normalize(cross(one, vec3(sin(b), -cos(b * 0.7), 0.6)));
        across = one; up = two * 0.52;
        vec3 flat_ = normalize(cross(one, two));
        light = airAmbient + airSun * (0.25 + 0.6 * abs(dot(flat_, toSun)));
        vec3 leaf = own.y < 0.45 ? vec3(0.16, 0.19, 0.05) : own.y < 0.8 ? vec3(0.27, 0.20, 0.06) : vec3(0.25, 0.10, 0.04);
        airColour = vec4(leaf * light, 1.0);
    }
    else if (kind == 2)
    {
        size = 0.5 + 0.8 * own.w * own.w;
        float a = airTime * floor(80.0 + own.x * 200.0) * 0.01 + own.y * 6.2832;
        up *= 0.35 + 0.65 * abs(sin(a));
        airColour = vec4(mix(vec3(0.10, 0.095, 0.10), vec3(0.30, 0.28, 0.27), own.z) * light, 1.0);
        alpha = 0.8;
    }
    else if (kind == 3)
    {
        size = 0.30 + 0.3 * own.w;
        // crystals flash when they stand just right
        float flash = pow(max(sin(airTime * floor(120.0 + own.x * 260.0) * 0.01 + own.y * 6.2832), 0.0), 14.0);
        airColour = vec4(vec3(0.85, 0.92, 1.0) * (light * 0.75 + airSun * flash * 2.6), 1.0);
        alpha = 0.45 + 0.55 * flash;
    }
    else
    {
        size = 5.5;
        float beat = sin(airTime * floor(90.0 + own.x * 90.0) * 0.01 + own.y * 6.2832);
        float glow = smoothstep(-0.1, 0.75, beat);
        airColour = vec4(mix(vec3(0.75, 1.0, 0.25), vec3(1.0, 0.85, 0.30), own.w) * glow * 1.25, 0.0);
        alpha = 1.0;
        fade *= glow;
    }

    // nothing gets smaller than a dot, it only gets fainter
    float dots = size * gl_ProjectionMatrix[1][1] * 720.0 / max(far, 1.0);
    if (kind != 4 && dots < 0.9)
    {
        alpha *= dots * dots / 0.81;
        size *= 0.9 / max(dots, 0.05);
    }
    away += (across * corner.x + up * corner.y) * size;
    airColour.a = alpha * fade;
    if (kind == 4)
        airColour = vec4(airColour.rgb * fade, 0.0);
    gl_Position = viewToClip(vec4(away * mat3(osg_ViewMatrixInverse), 1.0));
}
