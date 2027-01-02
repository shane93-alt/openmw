#ifndef LIB_LIGHT_BOUNCE
#define LIB_LIGHT_BOUNCE

// Light that arrives by way of walls and ground, looked up by position.
// Keep in sync with components/sceneutil/bouncelight.hpp
#if @bounceLight

uniform sampler3D bounceMap;
// where the first point of the grid is, and how far apart they are
uniform vec4 bounceOrigin;
uniform float bounceStrength;

vec4 bounceTap(vec3 at, float layer)
{
    return texture3D(bounceMap, vec3((at.xy + 0.5) / 40.0, (clamp(at.z, 0.0, 15.0) + 0.5 + layer * 16.0) / 64.0));
}

// Turns the light that comes from everywhere into the light that really gets here
vec3 bouncedLight(vec3 ambient, vec3 viewPos, vec3 viewNormal, mat4 invView, float indoors)
{
    vec3 plain = ambient * mix(0.86, 0.38, indoors);
    if (bounceStrength <= 0.0)
        return plain;
    vec3 normal = (invView * vec4(viewNormal, 0.0)).xyz;
    vec3 position = (invView * vec4(viewPos, 1.0)).xyz;
    // step off the surface, or a wall would be lit from its other side
    vec3 at = (position - bounceOrigin.xyz) / bounceOrigin.w + normal * 0.45;
    vec3 inside = min(at, vec3(39.0, 39.0, 15.0) - at);
    float here = bounceStrength * smoothstep(0.0, 3.0, min(inside.x, min(inside.y, inside.z * 2.0)));
    if (here <= 0.0)
        return plain;

    vec4 n = vec4(normal, 1.0);
    float sky = clamp(dot(bounceTap(at, 0.0), n), 0.0, 1.0);
    vec3 bounce = max(vec3(dot(bounceTap(at, 1.0), n), dot(bounceTap(at, 2.0), n), dot(bounceTap(at, 3.0), n)), vec3(0.0));
    // under a roof or in a gorge the sky is small; deep in a corner a room is darker than in its middle
    float open = mix(mix(0.44, 1.06, sky * (0.55 + 0.45 * sky)), 0.08 + 0.36 * sky * sky, indoors);
    vec3 light = ambient * open + bounce * mix(1.35, 2.40, indoors);
    // never so black that one is blind
    return max(mix(plain, light, here), mix(vec3(0.062, 0.072, 0.092), vec3(0.070, 0.064, 0.058), indoors));
}

#endif
#endif
