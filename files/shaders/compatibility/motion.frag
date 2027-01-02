#version 120

// Where was this spot of the world on the last picture? Keep in sync with apps/openmw/mwrender/steadypicture.cpp

#define MOST_MOVERS 24

varying vec2 uv;

uniform sampler2D depthMap;
uniform mat4 inverseProjection;
uniform mat4 toWorld;
uniform mat4 fromWorldBefore;
uniform vec3 eyeMove;
uniform vec2 jitter;

uniform int moverCount;
// all relative to the eye: place and radius, move and height, turn
uniform vec4 moverPlace[MOST_MOVERS];
uniform vec4 moverMove[MOST_MOVERS];
uniform float moverTurn[MOST_MOVERS];

void main()
{
    float depth = texture2D(depthMap, uv).r;
#if @reverseZ
    // hands and weapon go where the eye goes
    if (depth >= 0.5)
    {
        gl_FragData[0] = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float clipDepth = depth;
    bool sky = depth <= 0.0;
#else
    float clipDepth = depth * 2.0 - 1.0;
    bool sky = depth >= 1.0;
#endif
    // the picture was shifted by a part of a dot; that is not movement
    vec2 at = uv * 2.0 - 1.0 - jitter;
    vec4 view = inverseProjection * vec4(at, clipDepth, 1.0);
    vec3 here = (toWorld * vec4(view.xyz / view.w, 0.0)).xyz;

    vec3 before = here;
    if (!sky)
    {
        // people and creatures, each in a cylinder of their own
        float best = 1.0;
        for (int i = 0; i < moverCount; ++i)
        {
            vec3 off = here - moverPlace[i].xyz;
            float out_ = length(off.xy) / moverPlace[i].w;
            if (out_ < best && off.z > 2.5 && off.z < moverMove[i].w)
            {
                best = out_;
                float s = sin(moverTurn[i]), c = cos(moverTurn[i]);
                before = moverPlace[i].xyz - moverMove[i].xyz + vec3(off.x * c - off.y * s, off.x * s + off.y * c, off.z);
            }
        }
        before += eyeMove;
    }
    vec4 clip = fromWorldBefore * vec4(before, 1.0);
    vec2 was = clip.xy / max(clip.w, 1e-4);
    gl_FragData[0] = vec4((was - at) * 0.5, 0.0, 1.0);
}
