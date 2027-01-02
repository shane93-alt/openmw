#ifndef LIB_LIGHT_LAMPSHADOW
#define LIB_LIGHT_LAMPSHADOW

// Keep in sync with components/sceneutil/lampshadows.hpp
#define LAMP_SHADOW_MAX 12
#define LAMP_SHADOW_TILE 1024.0
#define LAMP_SHADOW_BORDER 8.0
#define LAMP_SHADOW_NEAR 16.0

uniform sampler2D lampShadowMap;
uniform int lampShadowCount;
// view space position, strength
uniform vec4 lampShadowPosition[LAMP_SHADOW_MAX];
uniform float lampShadowFar[LAMP_SHADOW_MAX];
uniform mat4 lampShadowInvView;
// 1 inside buildings and caves: there the lamps light the room, not a glow from nowhere
uniform float lampShadowIndoors;

vec2 lampShadowTurn;

float lampShadowDepth(vec2 texel, vec2 tile)
{
    texel = clamp(texel, vec2(0.0), vec2(LAMP_SHADOW_TILE - 1.0)) + tile;
    return texture2D(lampShadowMap, (floor(texel) + 0.5) / (LAMP_SHADOW_TILE * vec2(6.0, float(LAMP_SHADOW_MAX)))).r;
}

vec2 lampShadowSpot(int i, float count)
{
    float r = sqrt((float(i) + 0.5) / count), a = float(i) * 2.3999632;
    vec2 p = vec2(cos(a), sin(a)) * r;
    return vec2(p.x * lampShadowTurn.x - p.y * lampShadowTurn.y, p.x * lampShadowTurn.y + p.y * lampShadowTurn.x);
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
    vec3 d = toWorld * (viewPos - lightPos), n = toWorld * viewNormal;
    float dist = max(max(abs(d.x), abs(d.y)), abs(d.z));
    d += n * (0.5 + dist * 4.0 / LAMP_SHADOW_TILE);

    // the face of the cube this spot is seen through: across, up and along
    vec3 a = abs(d), q, m;
    float face;
    if (a.x >= a.y && a.x >= a.z)
    {
        float s = d.x > 0.0 ? 1.0 : -1.0;
        face = d.x > 0.0 ? 0.0 : 1.0;
        q = vec3(-s * d.y, d.z, a.x); m = vec3(-s * n.y, n.z, s * n.x);
    }
    else if (a.y >= a.z)
    {
        float s = d.y > 0.0 ? 1.0 : -1.0;
        face = d.y > 0.0 ? 2.0 : 3.0;
        q = vec3(s * d.x, d.z, a.y); m = vec3(s * n.x, n.z, s * n.y);
    }
    else
    {
        float s = d.z > 0.0 ? 1.0 : -1.0;
        face = d.z > 0.0 ? 4.0 : 5.0;
        q = vec3(-s * d.x, d.y, a.z); m = vec3(-s * n.x, n.y, s * n.z);
    }
    float depth = q.z, far = lampShadowFar[slot];
    if (depth <= LAMP_SHADOW_NEAR || depth >= far)
        return 1.0;

    const float HALF = (1.0 - 2.0 * LAMP_SHADOW_BORDER / LAMP_SHADOW_TILE) * 0.5;
    vec2 ray = q.xy / depth, tile = vec2(face, float(slot)) * LAMP_SHADOW_TILE;
    vec2 middle = (ray * HALF + 0.5) * LAMP_SHADOW_TILE;
    float scale = far / (far - LAMP_SHADOW_NEAR), texels = HALF * LAMP_SHADOW_TILE / depth;   // texels to a unit of length here
    float plane = dot(m, q), slack = 0.5 + depth * 0.006;

    // the bowl or bracket under a torch does not hide the street below it
    float under = face == 5.0 && lampShadowIndoors < 0.5 ? 40.0 : 0.0;

    // what stands in between, and how far in front of this spot? A flame is a few units wide
    const float FLAME = 7.0;
    float search = clamp(FLAME * 0.8 * texels, 2.5, 26.0), blockers = 0.0, sum = 0.0;
    for (int i = 0; i < 8; ++i)
    {
        vec2 o = lampShadowSpot(i, 8.0) * search;
        float z = LAMP_SHADOW_NEAR / max(1.0 - lampShadowDepth(middle + o, tile) / scale, 1e-5);
        // the surface itself at that place, so that it never shades itself
        float own = plane / min(dot(m, vec3(ray + o / (HALF * LAMP_SHADOW_TILE), 1.0)), -1e-3);
        if (own < 0.0 || own > depth) own = depth;
        if (z < max(own, 0.55 * depth) - slack && z > under) { blockers += 1.0; sum += z; }
    }
    if (blockers < 0.5)
        return 1.0;
    float gap = max(depth - sum / blockers, 0.0), blur = clamp(FLAME * gap / max(sum / blockers, 4.0) * texels * 0.5, 1.6, 26.0);

    float lit = 0.0;
    for (int i = 0; i < 16; ++i)
    {
        vec2 o = lampShadowSpot(i, 16.0) * blur;
        float own = plane / min(dot(m, vec3(ray + o / (HALF * LAMP_SHADOW_TILE), 1.0)), -1e-3);
        if (own < 0.0 || own > depth) own = depth;
        float at = max(max(own, 0.55 * depth) - slack, LAMP_SHADOW_NEAR);
        float there = lampShadowDepth(middle + o, tile);
        lit += there < scale * (1.0 - LAMP_SHADOW_NEAR / at) && there > scale * (1.0 - LAMP_SHADOW_NEAR / max(under, LAMP_SHADOW_NEAR)) ? 0.0 : 1.0;
    }
    lit /= 16.0;

    // Some light always bounces back from the walls
    return mix(1.0, lit, 0.93 * lampShadowPosition[slot].w);
}

#endif
