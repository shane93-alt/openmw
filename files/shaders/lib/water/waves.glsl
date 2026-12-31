#ifndef LIB_WATER_WAVES
#define LIB_WATER_WAVES

// The shape of the sea. Keep in sync with apps/openmw/mwrender/waves.cpp

// how high the sea runs, by weather
uniform float waveHeight;

#if @groundMap
uniform sampler2D groundMap;
uniform vec3 groundOrigin;

float waveBed(vec2 p)
{
    vec2 uv = (p - groundOrigin.xy) / 24576.0;
    if (groundOrigin.z <= 0.0)
        return -2000.0;
    vec2 edge = min(uv, 1.0 - uv);
    float inside = clamp(min(edge.x, edge.y) * 24.0, 0.0, 1.0);
    vec2 at = (uv * 192.0 + 0.5) / 193.0;
    const vec2 o = vec2(0.6 / 193.0, -0.6 / 193.0);
    float height = 0.25 * (texture2D(groundMap, at + o.xx).a + texture2D(groundMap, at + o.xy).a
        + texture2D(groundMap, at + o.yx).a + texture2D(groundMap, at + o.yy).a);
    return mix(-2000.0, height, inside);
}
#else
float waveBed(vec2 p) { return -2000.0; }
#endif

// Sharp crests and wide troughs, around a height of zero
void waveAdd(inout vec3 sum, vec2 p, float time, vec2 direction, float size, float share, float keep)
{
    float k = 6.2831853 / size;
    float a = dot(direction, p) * k - sqrt(627.0 * k) * time;
    float e = exp(sin(a));
    sum += share * keep * vec3((e - 1.26607) / 1.54, direction * (e * cos(a) * k / 1.54));
}

// Height and slope of the open sea for waves of height one. 'reach' tells when a wave is too small to be shown
vec3 waveOpen(vec2 p, float time, float distance, float reach)
{
    vec3 sum = vec3(0.0);
    waveAdd(sum, p, time, vec2(0.53, -0.848), 2600.0, 0.40, 1.0 - smoothstep(0.5, 1.0, distance / (2600.0 * reach)));
    waveAdd(sum, p, time, vec2(0.83, -0.558), 1730.0, 0.26, 1.0 - smoothstep(0.5, 1.0, distance / (1730.0 * reach)));
    waveAdd(sum, p, time, vec2(0.12, -0.993), 1090.0, 0.17, 1.0 - smoothstep(0.5, 1.0, distance / (1090.0 * reach)));
    waveAdd(sum, p, time, vec2(0.97, -0.243), 670.0, 0.11, 1.0 - smoothstep(0.5, 1.0, distance / (670.0 * reach)));
    waveAdd(sum, p, time, vec2(-0.31, -0.951), 410.0, 0.06, 1.0 - smoothstep(0.5, 1.0, distance / (410.0 * reach)));
    return sum;
}

float waveRoom(float depth) { return smoothstep(40.0, 900.0, depth); }

// Height and slope of the water here. 'surf' is how much a wave is breaking on a beach
vec3 waveAt(vec2 p, float level, float time, float distance, float reach, out float surf, out float crest)
{
    surf = crest = 0.0;
    if (waveHeight <= 0.0)
        return vec3(0.0);
    float depth = level - waveBed(p);
    vec3 open = waveOpen(p, time, distance, reach);
    float room = waveRoom(depth);
    crest = open.x * room;
    vec3 all = open * room * waveHeight;

    // rolling in: along a beach the waves turn until they follow the shore
    float shore = smoothstep(4.0, 70.0, depth) * (1.0 - smoothstep(260.0, 560.0, depth));
    if (shore > 0.0 && distance < 9000.0)
    {
        vec2 rise = vec2(waveBed(p - vec2(110.0, 0.0)) - waveBed(p + vec2(110.0, 0.0)),
            waveBed(p - vec2(0.0, 110.0)) - waveBed(p + vec2(0.0, 110.0))) / 220.0;
        shore *= (1.0 - smoothstep(0.25, 0.55, length(rise))) * (1.0 - smoothstep(5000.0, 9000.0, distance));
        float a = time * 0.95 + depth * 0.037;
        float e = exp(sin(a));
        float tall = shore * (2.5 + 0.2 * waveHeight);
        all += tall * vec3((e - 1.26607) / 1.54, rise * (e * cos(a) * 0.037 / 1.54));
        surf = shore * smoothstep(1.5, 2.6, e) * (1.0 - smoothstep(60.0, 210.0, depth));
    }
    return all;
}

#endif
