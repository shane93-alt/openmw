#version 120

// Edge adaptive spatial upsampling, after AMD FidelityFX Super Resolution 1.0 (EASU).
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved. Used under the MIT license.

uniform sampler2D source;
uniform vec2 sourceSize;
uniform vec2 targetSize;

vec3 fetch(vec2 cell)
{
    return texture2D(source, (cell + 0.5) / sourceSize).rgb;
}

float luma(vec3 c)
{
    return c.b * 0.5 + (c.r * 0.5 + c.g);
}

void measure(inout vec2 dir, inout float len, float w, float up, float left, float mid, float right, float down)
{
    float dirX = right - left;
    float lenX = clamp(abs(dirX) / max(max(abs(right - mid), abs(mid - left)), 1e-5), 0.0, 1.0);
    float dirY = down - up;
    float lenY = clamp(abs(dirY) / max(max(abs(down - mid), abs(mid - up)), 1e-5), 0.0, 1.0);
    dir += vec2(dirX, dirY) * w;
    len += (lenX * lenX + lenY * lenY) * w;
}

void tap(inout vec3 sum, inout float weight, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec3 c)
{
    vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len;
    float d2 = min(dot(v, v), clp);
    float wB = 0.4 * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB = 1.5625 * wB * wB - 0.5625;
    float w = wB * wA * wA;
    sum += c * w;
    weight += w;
}

void main()
{
    vec2 pp = gl_FragCoord.xy * sourceSize / targetSize - 0.5;
    vec2 fp = floor(pp);
    pp -= fp;

    vec3 b = fetch(fp + vec2(0.0, -1.0));
    vec3 c = fetch(fp + vec2(1.0, -1.0));
    vec3 e = fetch(fp + vec2(-1.0, 0.0));
    vec3 f = fetch(fp);
    vec3 g = fetch(fp + vec2(1.0, 0.0));
    vec3 h = fetch(fp + vec2(2.0, 0.0));
    vec3 i = fetch(fp + vec2(-1.0, 1.0));
    vec3 j = fetch(fp + vec2(0.0, 1.0));
    vec3 k = fetch(fp + vec2(1.0, 1.0));
    vec3 l = fetch(fp + vec2(2.0, 1.0));
    vec3 n = fetch(fp + vec2(0.0, 2.0));
    vec3 o = fetch(fp + vec2(1.0, 2.0));

    float bL = luma(b), cL = luma(c), eL = luma(e), fL = luma(f), gL = luma(g), hL = luma(h);
    float iL = luma(i), jL = luma(j), kL = luma(k), lL = luma(l), nL = luma(n), oL = luma(o);

    vec2 dir = vec2(0.0);
    float len = 0.0;
    measure(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
    measure(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
    measure(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);
    measure(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);

    float dirR = dot(dir, dir);
    dir = dirR < 1.0 / 32768.0 ? vec2(1.0, 0.0) : dir / sqrt(dirR);
    len = len * 0.5;
    len *= len;
    float stretch = 1.0 / max(abs(dir.x), abs(dir.y));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 - 0.29 * len;
    float clp = 1.0 / lob;

    vec3 lowest = min(min(f, g), min(j, k));
    vec3 highest = max(max(f, g), max(j, k));
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    tap(sum, weight, vec2(0.0, -1.0) - pp, dir, len2, lob, clp, b);
    tap(sum, weight, vec2(1.0, -1.0) - pp, dir, len2, lob, clp, c);
    tap(sum, weight, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, i);
    tap(sum, weight, vec2(0.0, 1.0) - pp, dir, len2, lob, clp, j);
    tap(sum, weight, -pp, dir, len2, lob, clp, f);
    tap(sum, weight, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, e);
    tap(sum, weight, vec2(1.0, 1.0) - pp, dir, len2, lob, clp, k);
    tap(sum, weight, vec2(2.0, 1.0) - pp, dir, len2, lob, clp, l);
    tap(sum, weight, vec2(2.0, 0.0) - pp, dir, len2, lob, clp, h);
    tap(sum, weight, vec2(1.0, 0.0) - pp, dir, len2, lob, clp, g);
    tap(sum, weight, vec2(1.0, 2.0) - pp, dir, len2, lob, clp, o);
    tap(sum, weight, vec2(0.0, 2.0) - pp, dir, len2, lob, clp, n);

    gl_FragColor = vec4(clamp(sum / weight, lowest, highest), 1.0);
}
