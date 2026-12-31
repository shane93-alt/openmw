#version 120

#include "lib/core/fragment.h.glsl"
#include "lib/particle/soft.glsl"

uniform sampler2D impactNoise;
uniform vec3 impactLight;
uniform vec2 screenRes;
uniform float near;
uniform float far;
uniform bool isReflection;

varying vec2 flyAt;
varying vec4 flyColour;
varying vec4 flyMore;
varying vec3 flyView;
varying float flySize;
varying float flyThin;

// How hot things glow
vec3 heat(float t)
{
    return vec3(min(t * 2.3, 1.0), min(t * t * 1.12, 1.0), min(t * t * t * 0.62, 1.0)) * (0.55 + 0.95 * t);
}

void main()
{
    float age = flyMore.x, chance = flyMore.y, kind = flyMore.w;
    float r = length(flyAt);
    vec4 result = vec4(0.0);

    // where it goes into something solid it thins out, and it never sticks to the viewer's face
    float behind = -viewDepth(sampleOpaqueDepthTex(gl_FragCoord.xy / screenRes).x, near, far) + flyView.z;
    float soft = clamp(behind / max(flySize * 0.45, 0.3), 0.0, 1.0);
    if (isReflection) soft = 1.0;
    float close = smoothstep(5.0, 22.0, -flyView.z);

    if (kind < 0.5)
    {
        // drop: round, wet, darker at its edge
        float cover = 1.0 - smoothstep(0.65, 1.0, r);
        float shine = pow(max(1.0 - length(flyAt - vec2(0.2, 0.35)), 0.0), 6.0);
        vec3 colour = flyColour.rgb * (1.0 - 0.45 * r) * impactLight + shine * 0.35 * impactLight;
        result = vec4(colour, 1.0) * cover * flyColour.a * (1.0 - smoothstep(0.85, 1.0, age));
    }
    else if (kind < 1.5)
    {
        // puff
        vec2 at = flyAt * 0.22 + vec2(chance * 7.3, chance * 3.1);
        float cloud = texture2D(impactNoise, at + vec2(0.0, -flyMore.z * 0.05)).g * 0.65 + texture2D(impactNoise, at * 2.3 + flyMore.z * 0.04).b * 0.35;
        float shape = max(1.0 - r, 0.0);
        float cover = smoothstep(0.0, 0.62, shape * (0.15 + 1.75 * cloud * cloud + 0.35 * cloud) - 0.22 * age - 0.03);
        cover *= flyColour.a * smoothstep(0.0, 0.08, age) * (1.0 - age) * soft * close;
        vec3 colour = flyColour.rgb * mix(impactLight, vec3(1.0), 0.18) * (0.72 + 0.45 * cloud + 0.15 * flyAt.y);
        result = vec4(colour, 1.0) * cover;
    }
    else if (kind < 2.5)
    {
        // spark: white hot, then the colour it has, then gone
        float body = exp(-flyAt.y * flyAt.y * 5.0) * (1.0 - smoothstep(0.55, 1.0, abs(flyAt.x)));
        float hot = 1.0 - age;
        vec3 colour = mix(flyColour.rgb, vec3(1.0, 0.95, 0.88), hot * hot * 0.7);
        result = vec4(colour * body * (0.25 + 1.9 * hot * hot) * flyColour.a, 0.0);
    }
    else if (kind < 3.5)
    {
        // flame: noise eats it up from the outside
        vec2 at = flyAt * vec2(0.20, 0.135) + vec2(chance * 9.1, chance * 5.7 - flyMore.z * 0.42);
        vec2 warp = texture2D(impactNoise, at * 1.3 + vec2(0.37, -flyMore.z * 0.20)).gb - 0.5;
        float lick = texture2D(impactNoise, at + warp * 0.13).g * 0.55 + texture2D(impactNoise, at * 2.3 + warp * 0.22 + vec2(0.3, -flyMore.z * 0.30)).b * 0.45;
        lick = smoothstep(0.22, 0.82, lick);
        vec2 body = flyAt * vec2(1.0 + 0.35 * max(flyAt.y, 0.0), 0.9) + warp * vec2(0.9, 0.5);
        float shape = max(1.0 - length(body), 0.0);
        float left = shape * (0.22 + 1.75 * lick) - age * 0.50 * (1.25 - lick);
        // close to the eyes only its licking edges stay
        left -= flyThin * (0.05 + 0.20 * (1.0 - lick));
        float cover = smoothstep(0.0, 0.30, left) * (1.0 - smoothstep(0.85, 1.0, length(flyAt))) * soft * close * flyColour.a * smoothstep(0.0, 0.06, age);
        float warm = clamp(left * 1.15 + 0.22 * (1.0 - age), 0.0, 1.0);
        warm *= 1.0 - 0.27 * flyThin;
        cover *= 1.0 - 0.25 * flyThin;
        vec3 colour = heat(warm) * 1.12;
        // young flames mostly add light, old ones turn into smoke
        result = vec4(colour * cover, cover * (0.42 + 0.45 * age));
    }
    else if (kind < 4.5)
    {
        float cover = exp(-r * r * 9.0) + 0.35 * pow(max(1.0 - r, 0.0), 2.0);
        cover *= (1.0 - smoothstep(0.35, 1.0, age)) * smoothstep(0.0, 0.05, age + 0.02);
        if (flySize > 3.0) cover *= soft * close * 0.8;
        vec3 colour = mix(flyColour.rgb, vec3(1.0), 0.55 * exp(-r * r * 30.0));
        result = vec4(colour * cover * flyColour.a * (1.0 - smoothstep(0.8, 1.0, r)) * 1.25, 0.0);
    }
    else if (kind < 5.5)
    {
        // one piece of a lightning bolt
        float line = exp(-flyAt.y * flyAt.y * 42.0) * 1.7;
        float halo = exp(-flyAt.y * flyAt.y * 5.0) * 0.45;
        float ends = 1.0 - smoothstep(0.86, 1.0, abs(flyAt.x));
        result = vec4((vec3(0.95, 0.97, 1.0) * line + flyColour.rgb * halo) * ends * flyColour.a * (1.0 - age * age), 0.0);
    }
    else
    {
        // chip of stone or ice: a few flat sides
        float angle = atan(flyAt.y, flyAt.x) + chance * 6.2832;
        float edge = 0.62 + 0.25 * sin(floor(angle * 0.8 + 3.0) * 12.9898 + chance * 40.0);
        float cover = 1.0 - smoothstep(edge - 0.08, edge + 0.08, r * (0.85 + 0.15 * abs(sin(angle * 2.5))));
        float side = 0.65 + 0.55 * fract(sin(floor(angle * 0.8 + 3.0) * 78.233 + chance * 9.0) * 43758.5);
        result = vec4(flyColour.rgb * impactLight * side, 1.0) * cover * flyColour.a * (1.0 - smoothstep(0.7, 1.0, age));
    }

    if (max(max(result.r, result.g), max(result.b, result.a)) < 0.003)
        discard;
    gl_FragData[0] = result;
#if !@disableNormals
    gl_FragData[1] = vec4(0.0);
#endif
}
