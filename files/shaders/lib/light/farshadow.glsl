#ifndef LIB_LIGHT_FARSHADOW
#define LIB_LIGHT_FARSHADOW

// The sun's shadows far away. Keep in sync with components/sceneutil/farshadows.hpp
#define FAR_SHADOW_TILES 4.0
#define FAR_SHADOW_SIZE 2048.0
#define FAR_SHADOW_WIDTH 16384.0
#define FAR_SHADOW_BORDER 0.04
#define FAR_SHADOW_TOP 24000.0
#define FAR_SHADOW_BOTTOM -4000.0

uniform sampler2DShadow farShadowMap;
uniform mat4 farShadowInvView;
uniform vec3 farShadowSun;
uniform vec4 farShadowTile[16];

// How much of the sun arrives at a spot, 0 to 1
float farShadow(vec3 viewPos)
{
    if (farShadowSun.z <= 0.0)
        return 1.0;
    vec3 at = (farShadowInvView * vec4(viewPos, 1.0)).xyz;
    // follow the ray down to sea level: that is the spot on the map
    vec2 tile = floor((at.xy - farShadowSun.xy * at.z) / FAR_SHADOW_WIDTH);
    vec2 slot = mod(tile, FAR_SHADOW_TILES);
    vec4 known = farShadowTile[int(slot.x + slot.y * FAR_SHADOW_TILES + 0.5)];
    if (abs(known.z - tile.x) + abs(known.w - tile.y) > 0.5)
        return 1.0;
    // the sun has moved a little since this tile was drawn
    vec2 inside = ((at.xy - known.xy * at.z) / FAR_SHADOW_WIDTH - tile - 0.5) / (1.0 + 2.0 * FAR_SHADOW_BORDER) + 0.5;
    float reach = length(viewPos);
    // step off the ground a little, more so where the map is seen at a slant
    float depth = (FAR_SHADOW_TOP - at.z - 14.0 - reach * 0.0006) / (FAR_SHADOW_TOP - FAR_SHADOW_BOTTOM);

    vec2 texel = vec2(1.0 / (FAR_SHADOW_SIZE * FAR_SHADOW_TILES));
    vec2 uv = (slot + clamp(inside, 0.001, 0.999)) / FAR_SHADOW_TILES;
    float spin = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec2 turn = vec2(cos(spin), sin(spin)) * texel * 0.9;
    float lit = shadow2D(farShadowMap, vec3(uv + turn, depth)).r + shadow2D(farShadowMap, vec3(uv - turn, depth)).r
        + shadow2D(farShadowMap, vec3(uv + vec2(-turn.y, turn.x), depth)).r
        + shadow2D(farShadowMap, vec3(uv + vec2(turn.y, -turn.x), depth)).r;

    // the map has an edge too
    float fade = 1.0 - smoothstep(19000.0, 24000.0, reach);
    return mix(1.0, lit * 0.25, fade * farShadowSun.z);
}

#endif
