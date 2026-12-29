#ifndef LIB_LIGHT_LAMPSHADOW
#define LIB_LIGHT_LAMPSHADOW

// Keep in sync with components/sceneutil/lampshadows.hpp
#define LAMP_SHADOW_MAX 12
#define LAMP_SHADOW_TILE 512.0
#define LAMP_SHADOW_BORDER 8.0
#define LAMP_SHADOW_NEAR 3.0

uniform sampler2D lampShadowMap;
uniform int lampShadowCount;
// view space position, strength
uniform vec4 lampShadowPosition[LAMP_SHADOW_MAX];
uniform float lampShadowFar[LAMP_SHADOW_MAX];
uniform mat4 lampShadowInvView;
// 1 inside buildings and caves: there the lamps light the room, not a glow from nowhere
uniform float lampShadowIndoors;

float lampShadowTap(vec2 texel, float reference)
{
    float depth = texture2D(lampShadowMap, (texel + 0.5) / (LAMP_SHADOW_TILE * vec2(6.0, float(LAMP_SHADOW_MAX)))).r;
    return depth < reference ? 0.0 : 1.0;
}

// How much of a lamp's light arrives here, 0 to 1. Lamps without a shadow map always light everything.
float lampShadow(vec3 lightPos, vec3 viewPos, vec3 viewNormal)
{
    int slot = -1;
    for (int i = 0; i < lampShadowCount; ++i)
    {
        vec3 delta = lampShadowPosition[i].xyz - lightPos;
        if (lampShadowPosition[i].w > 0.0 && dot(delta, delta) < 1.0)
        {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return 1.0;

    mat3 toWorld = mat3(lampShadowInvView[0].xyz, lampShadowInvView[1].xyz, lampShadowInvView[2].xyz);
    vec3 d = toWorld * (viewPos - lightPos);
    // step off the surface by about one and a half texels
    float dist = max(max(abs(d.x), abs(d.y)), abs(d.z));
    d += toWorld * viewNormal * (0.4 + dist * 3.0 / LAMP_SHADOW_TILE);

    vec3 a = abs(d);
    float face, depth;
    vec2 uv;
    if (a.x >= a.y && a.x >= a.z)
    {
        face = d.x > 0.0 ? 0.0 : 1.0;
        depth = a.x;
        uv = vec2(d.x > 0.0 ? -d.y : d.y, d.z);
    }
    else if (a.y >= a.z)
    {
        face = d.y > 0.0 ? 2.0 : 3.0;
        depth = a.y;
        uv = vec2(d.y > 0.0 ? d.x : -d.x, d.z);
    }
    else
    {
        face = d.z > 0.0 ? 4.0 : 5.0;
        depth = a.z;
        uv = vec2(d.z > 0.0 ? -d.x : d.x, d.y);
    }

    float far = lampShadowFar[slot];
    if (depth <= LAMP_SHADOW_NEAR || depth >= far)
        return 1.0;

    uv = uv / depth * (1.0 - 2.0 * LAMP_SHADOW_BORDER / LAMP_SHADOW_TILE) * 0.5 + 0.5;
    vec2 texel = uv * LAMP_SHADOW_TILE - 0.5;
    vec2 base = floor(texel);
    vec2 f = texel - base;
    base += vec2(face, float(slot)) * LAMP_SHADOW_TILE;

    float biased = max(depth - 0.5 - depth * 0.006, LAMP_SHADOW_NEAR);
    float reference = far / (far - LAMP_SHADOW_NEAR) * (1.0 - LAMP_SHADOW_NEAR / biased);

    // 3x3 box of bilinear samples
    float lit = 0.0;
    for (int y = -1; y <= 2; ++y)
    {
        float wy = y == -1 ? 1.0 - f.y : (y == 2 ? f.y : 1.0);
        for (int x = -1; x <= 2; ++x)
        {
            float wx = x == -1 ? 1.0 - f.x : (x == 2 ? f.x : 1.0);
            lit += wx * wy * lampShadowTap(base + vec2(float(x), float(y)), reference);
        }
    }
    lit /= 9.0;

    // Some light always bounces back from the walls
    return mix(1.0, lit, 0.88 * lampShadowPosition[slot].w);
}

#endif
