#version 120

varying vec2 airAt;
varying vec4 airColour;
varying float airKind;

void main()
{
    float r = length(airAt);
    float cover;
    if (airKind > 3.5)
    {
        // a bright body and a soft shine around it
        cover = exp(-r * r * 60.0) * 2.4 + 0.10 * pow(max(1.0 - r, 0.0), 3.0);
        gl_FragData[0] = vec4(airColour.rgb * cover, 0.0);
    }
    else
    {
        if (airKind > 0.5 && airKind < 1.5)
        {
            // pointed at both ends
            float wide = (1.0 - airAt.x * airAt.x) * 0.95;
            cover = smoothstep(0.0, 0.12, wide - abs(airAt.y));
            cover *= 1.0;
        }
        else
            cover = 1.0 - smoothstep(0.45, 1.0, r);
        cover *= airColour.a;
        if (cover < 0.004)
            discard;
        vec3 colour = airColour.rgb;
        if (airKind > 0.5 && airKind < 1.5)
            colour *= 0.75 + 0.35 * smoothstep(0.0, 0.10, abs(airAt.y));
        gl_FragData[0] = vec4(colour * cover, cover);
    }
#if !@disableNormals
    gl_FragData[1] = vec4(0.0);
#endif
}
