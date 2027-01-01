#version 120

#include "lib/core/fragment.h.glsl"
#include "lib/particle/soft.glsl"

uniform sampler2D impactNoise;
uniform float impactTime;
uniform vec2 screenRes;
uniform float near;
uniform float far;
uniform bool isReflection;

varying vec3 markView;
varying vec3 markMiddle;
varying vec3 markAlong;
varying vec3 markNormal;
varying vec4 markColour;
varying vec4 markMore;
varying vec4 markSize;

float cloud(vec2 p) { return texture2D(impactNoise, p).g; }

void main()
{
    float age = impactTime - markMore.x;
    if (isReflection || age < 0.0 || age > markMore.y)
        discard;

    // where the scene is, in the measures of the box
    vec3 size = vec3(markSize.xy, markMore.w);
    float scene = viewDepth(sampleOpaqueDepthTex(gl_FragCoord.xy / screenRes).x, near, far);
    vec3 there = markView * (scene / markView.z) - markMiddle;
    vec3 real = vec3(dot(there, markAlong), dot(there, cross(markNormal, markAlong)), dot(there, markNormal));
    vec3 local = real / size;
    vec3 facing = cross(dFdx(real), dFdy(real));
    if (any(greaterThan(abs(local), vec3(1.0))))
        discard;

    // only what faces the same way, more or less
    float flatness = abs(facing.z) / max(length(facing), 1e-12);
    // and nothing that stands on it or lies there, like feet and the fallen
    float fit = smoothstep(0.35, 0.65, flatness) * (1.0 - smoothstep(0.55, 1.0, abs(local.z)))
        * (1.0 - smoothstep(4.0, 9.0, real.z));

    float chance = markMore.z, kind = markSize.z, whole = age / markMore.y;
    float fade = fit * markColour.a * (1.0 - smoothstep(0.7, 1.0, whole));
    vec2 at = local.xy;
    vec2 seed = vec2(chance * 13.7, chance * 5.3);
    vec2 real2 = real.xy;
    vec3 tint = vec3(1.0);
    float cover = 0.0;

    if (kind < 1.5)
    {
        float grown = kind < 0.5 ? 1.0 : clamp(sqrt(age / 26.0), 0.12, 1.0);
        vec2 p = at / grown;
        float warp = cloud(real2 * 0.013 + seed) - 0.5, fine = texture2D(impactNoise, real2 * 0.05 + seed.yx).b - 0.5;
        float r = length(p) + warp * (kind < 0.5 ? 0.85 : 0.45) + fine * 0.22;
        float body = 1.0 - smoothstep(0.42, 0.50, r);
        if (kind < 0.5)
        {
            // little ones thrown out of the big one
            for (int ring = 0; ring < 2; ++ring)
            {
                vec2 cell = p * (ring == 0 ? 3.5 : 6.5) + seed * float(ring + 2);
                vec2 id = floor(cell);
                vec2 rnd = fract(sin(vec2(dot(id, vec2(127.1, 311.7)), dot(id, vec2(269.5, 183.3)))) * 43758.5453);
                float d = length(fract(cell) - 0.25 - 0.5 * rnd);
                float have = step(length(p), 0.95) * step(0.45 + 0.4 * length(p), rnd.x);
                body = max(body, have * (1.0 - smoothstep(0.10 + 0.16 * rnd.y, 0.15 + 0.16 * rnd.y, d)));
            }
        }
        float thick = clamp((0.5 - r) * 3.0, 0.0, 1.0);
        float dry = smoothstep(25.0, 140.0, age);
        vec3 fresh = markColour.rgb * mix(2.0, 1.25, thick) + vec3(0.03, 0.02, 0.02);
        vec3 old = fresh * vec3(0.52, 0.75, 0.75) + vec3(0.04, 0.03, 0.02);
        tint = mix(fresh, old, dry);
        // the rim dries darker
        tint *= 1.0 - 0.35 * smoothstep(0.30, 0.46, r) * body;
        cover = body * mix(0.96, 0.86, dry);
    }
    else if (kind < 2.5)
    {
        float n = cloud(real2 * 0.010 + seed) * 0.6 + texture2D(impactNoise, real2 * 0.031 + seed.yx).b * 0.4;
        float rays = texture2D(impactNoise, vec2(atan(at.y, at.x) * 0.5 / 3.14159 * 0.5 + chance, 0.3 + chance)).b;
        float r = length(at) * (0.80 + 0.45 * rays);
        cover = (1.0 - smoothstep(0.18, 0.85, r + (n - 0.5) * 0.45)) * 0.93;
        // ash lies in the middle
        float ash = smoothstep(0.55, 0.8, texture2D(impactNoise, real2 * 0.06 + seed).a) * (1.0 - smoothstep(0.0, 0.5, r));
        tint = mix(vec3(0.085, 0.075, 0.07), vec3(0.36, 0.35, 0.34), ash * 0.6);
    }
    else if (kind < 3.5)
    {
        float n = cloud(real2 * 0.012 + seed), needles = texture2D(impactNoise, real2 * 0.09 + seed.yx).a;
        float r = length(at) + (n - 0.5) * 0.6;
        float melt = smoothstep(0.35, 1.0, whole);
        float ice = 1.0 - smoothstep(0.35 - 0.3 * melt, 0.85 - 0.5 * melt, r);
        ice *= 0.55 + 0.65 * smoothstep(0.35, 0.75, needles + 0.35 * (1.0 - r));
        // brighter and bluer than what is below: nothing of it is taken away
        vec3 rime = markColour.rgb * vec3(0.55, 0.72, 0.98) * clamp(ice, 0.0, 1.0) * fade;
        gl_FragData[0] = vec4(rime, 0.0);
#if !@disableNormals
        gl_FragData[1] = vec4(0.0);
#endif
        return;
    }
    else if (kind < 4.5)
    {
        float bend = (cloud(vec2(at.x * 0.10 + seed.x, chance)) - 0.5) * 0.7;
        float d = abs(at.y - bend), thin = (1.0 - at.x * at.x);
        float cut = 1.0 - smoothstep(0.10 * thin, 0.28 * thin + 0.02, d);
        tint = vec3(0.34);
        cover = cut * step(0.02, thin) * 0.85;
    }
    else
    {
        float n = cloud(real2 * 0.014 + seed), bubbles = texture2D(impactNoise, real2 * 0.07 + seed.yx).a;
        float r = length(at) + (n - 0.5) * 0.8;
        cover = (1.0 - smoothstep(0.35, 0.75, r)) * (0.65 + 0.35 * bubbles);
        tint = markColour.rgb * (0.7 + 0.4 * bubbles);
    }

    cover *= fade;
    if (cover < 0.004)
        discard;
    gl_FragData[0] = vec4(tint * cover, cover);
#if !@disableNormals
    gl_FragData[1] = vec4(0.0);
#endif
}
