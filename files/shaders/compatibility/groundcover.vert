#version 120

#if @useGPUShader4
    #extension GL_EXT_gpu_shader4: require
#endif

#include "lib/core/vertex.h.glsl"

#define GROUNDCOVER

attribute vec4 aOffset;
attribute vec3 aRotation;

#if @diffuseMap
varying vec2 diffuseMapUV;
uniform mat4 texMat@diffuseMapUV;
#endif

#if @normalMap
varying vec2 normalMapUV;
uniform mat4 texMat@normalMapUV;
#endif

// Other shaders respect forcePPL, but legacy groundcover mods were designed to work with vertex lighting.
// They may do not look as intended with per-pixel lighting, so ignore this setting for now.
#define PER_PIXEL_LIGHTING @normalMap

varying float euclideanDepth;
varying float linearDepth;

#if !PER_PIXEL_LIGHTING
centroid varying vec3 shadedLighting;
centroid varying vec3 passLighting;
#include "lib/light/clamp.glsl"
#include "lib/light/struct.glsl"
uniform DirectionalLight sun;
#endif

varying vec3 passNormal;
varying vec3 passViewPos;

#include "shadows_vertex.glsl"
#include "compatibility/normals.glsl"
#include "lib/view/depth.glsl"

uniform float osg_SimulationTime;
uniform mat4 osg_ViewMatrixInverse;
uniform mat4 osg_ViewMatrix;
uniform float windSpeed;
uniform vec3 playerPos;

centroid varying vec4 passColor;

#if @groundcoverStompMode == 0
#else
    #define STOMP 1
    #if @groundcoverStompMode == 2
        #define STOMP_HEIGHT_SENSITIVE 1
    #endif
    #define STOMP_INTENSITY_LEVEL @groundcoverStompIntensity
#endif

#if @groundMap
uniform sampler2D groundMap;
uniform vec3 groundOrigin;
// the land is made of triangles, two to a square; that is the ground the grass has to meet
float rmLand(vec2 p)
{
    vec2 at = (p - groundOrigin.xy) / 128.0, c = floor(at), f = at - c;
    vec2 o = vec2(0.5 / 193.0), s = vec2(1.0 / 193.0);
    float h00 = texture2DLod(groundMap, c * s + o, 0.0).a, h11 = texture2DLod(groundMap, (c + 1.0) * s + o, 0.0).a;
    float h10 = texture2DLod(groundMap, (c + vec2(1.0, 0.0)) * s + o, 0.0).a, h01 = texture2DLod(groundMap, (c + vec2(0.0, 1.0)) * s + o, 0.0).a;
    if (mod(c.x + c.y, 2.0) < 0.5)
        return f.x > f.y ? h00 + (h10 - h00) * f.x + (h11 - h10) * f.y : h00 + (h11 - h01) * f.x + (h01 - h00) * f.y;
    return f.x + f.y < 1.0 ? h00 + (h10 - h00) * f.x + (h01 - h00) * f.y : h11 + (h01 - h11) * (1.0 - f.x) + (h10 - h11) * (1.0 - f.y);
}
#endif

vec2 groundcoverDisplacement(in vec3 worldpos, float h)
{
    vec2 windDirection = vec2(1.0);
    vec3 footPos = playerPos;
    vec3 windVec = vec3(windSpeed * windDirection, 1.0);

    float v = length(windVec);
    vec2 displace = vec2(2.0 * windVec + 0.1);
    vec2 harmonics = vec2(0.0);

    harmonics += vec2((1.0 - 0.10*v) * sin(1.0*osg_SimulationTime + worldpos.xy / 1100.0));
    harmonics += vec2((1.0 - 0.04*v) * cos(2.0*osg_SimulationTime + worldpos.xy / 750.0));
    harmonics += vec2((1.0 + 0.14*v) * sin(3.0*osg_SimulationTime + worldpos.xy / 500.0));
    harmonics += vec2((1.0 + 0.28*v) * sin(5.0*osg_SimulationTime + worldpos.xy / 200.0));

    vec2 stomp = vec2(0.0);
#if STOMP
    float d = length(worldpos.xy - footPos.xy);
#if STOMP_INTENSITY_LEVEL == 0
    // Gentle intensity
    const float STOMP_RANGE = 50.0; // maximum distance from player that grass is affected by stomping
    const float STOMP_DISTANCE = 20.0; // maximum distance stomping can move grass
#elif STOMP_INTENSITY_LEVEL == 1
    // Reduced intensity
    const float STOMP_RANGE = 80.0;
    const float STOMP_DISTANCE = 40.0;
#elif STOMP_INTENSITY_LEVEL == 2
    // MGE XE intensity
    const float STOMP_RANGE = 150.0;
    const float STOMP_DISTANCE = 60.0;
#endif
    if (d < STOMP_RANGE && d > 0.0)
        stomp = (STOMP_DISTANCE / d - STOMP_DISTANCE / STOMP_RANGE) * (worldpos.xy - footPos.xy);

#ifdef STOMP_HEIGHT_SENSITIVE
    stomp *= clamp((worldpos.z - footPos.z) / h, 0.0, 1.0);
#endif
#endif

    return clamp(0.02 * h, 0.0, 1.0) * (harmonics * displace + stomp);
}

mat4 rotation(in vec3 angle)
{
    float sin_x = sin(angle.x);
    float cos_x = cos(angle.x);
    float sin_y = sin(angle.y);
    float cos_y = cos(angle.y);
    float sin_z = sin(angle.z);
    float cos_z = cos(angle.z);

    return mat4(
        cos_z*cos_y+sin_x*sin_y*sin_z, -sin_z*cos_x, cos_z*sin_y+sin_z*sin_x*cos_y, 0.0,
        sin_z*cos_y+cos_z*sin_x*sin_y, cos_z*cos_x, sin_z*sin_y-cos_z*sin_x*cos_y, 0.0,
        -sin_y*cos_x, sin_x, cos_x*cos_y, 0.0,
        0.0, 0.0, 0.0, 1.0);
}

mat3 rotation3(in mat4 rot4)
{
    return mat3(
        rot4[0].xyz,
        rot4[1].xyz,
        rot4[2].xyz);
}

void main(void)
{
    Material material = getMaterial();

    vec3 position = aOffset.xyz;
    float scale = aOffset.w;

    mat4 rotation = rotation(aRotation);
    vec4 rmVertex = gl_Vertex;
    vec3 rmNormal = gl_Normal.xyz;
    bool rmBlade = false;
#if @diffuseMap
    // Grass of single blades: the normal says which way the edge lies from the middle, and which number the blade has.
    // Further away there are fewer of them, and the ones that stay get wider, so that the ground stays as full.
    rmBlade = gl_MultiTexCoord@diffuseMapUV.x > 2.0 && gl_MultiTexCoord@diffuseMapUV.x < 8.0;
    if (rmBlade)
    {
        float rmAway = length((gl_ModelViewMatrix * vec4(position, 1.0)).xyz);
        float rmKept = mix(1.0, 0.13, pow(clamp((rmAway - 700.0) / 4300.0, 0.0, 1.0), 0.62));
        rmKept *= 1.0 - smoothstep(@groundcoverFadeStart, @groundcoverFadeEnd, rmAway);
        float rmGrown = clamp((rmKept - gl_Normal.z) / 0.05 + 0.001, 0.0, 1.0);
        float rmWide = min(pow(max(rmKept, 0.05), -0.62), 3.6);
        // never thinner than a dot of the picture, or it breaks up into a dotted line
        rmWide *= clamp(0.55 * rmAway / 1250.0 / max(length(gl_Normal.xy) * scale * rmWide, 1e-3), 1.0, 2.2);
        rmVertex.xy += gl_Normal.xy * (rmWide * (0.35 + 0.65 * rmGrown) - 1.0);
        rmVertex.z = mix(-4.0, rmVertex.z, rmGrown);
        if (rmGrown <= 0.0)
            rmVertex.xyz = vec3(0.0, 0.0, -4.0);
        // a blade takes most of its light from above, whichever way it is turned
        vec2 rmEdge = gl_Normal.xy / max(length(gl_Normal.xy), 1e-5) * (fract(gl_MultiTexCoord@diffuseMapUV.x * 8.0) < 0.5 ? -1.0 : 1.0);
        rmNormal = normalize(vec3(-rmEdge.y * 0.55, rmEdge.x * 0.55, 0.85));
    }
#endif
    vec4 displacedVertex = rotation * scale * rmVertex;

    displacedVertex = vec4(displacedVertex.xyz + position, 1.0);

    vec4 worldPos = osg_ViewMatrixInverse * gl_ModelViewMatrix * displacedVertex;
#if @diffuseMap
    // stones are drawn like grass, but no wind moves them. Their place in the picture tells them apart
    bool rmStone = gl_MultiTexCoord@diffuseMapUV.x > 8.0;
#else
    bool rmStone = false;
#endif
    vec3 rmRoot = (osg_ViewMatrixInverse * gl_ModelViewMatrix * vec4(position, 1.0)).xyz;
    float rmUp = (rmBlade ? max(rmVertex.z, 0.0) : gl_Vertex.z) * scale;
#if @groundMap
    if (groundOrigin.z > 0.0)
    {
        // every blade by itself: on a slope the clump follows the ground instead of sticking out of it
        float rmOff = rmLand(rmRoot.xy) - rmRoot.z;
        if (abs(rmOff) < 70.0)
        {
            vec2 rmFoot = rmBlade ? (rotation * vec4(gl_Vertex.xy, 0.0, 0.0)).xy * scale + rmRoot.xy : rmStone ? rmRoot.xy : worldPos.xy;
            float rmSoil = rmLand(rmFoot);
            float rmLeaning = worldPos.z - rmRoot.z - rmUp;     // what the tilt of the whole clump put in
            worldPos.z = mix(worldPos.z + rmOff, rmSoil + rmUp + (rmStone ? rmLeaning : 0.0), rmStone ? 0.0 : 1.0) - (rmBlade ? 2.0 : rmStone ? 3.0 : 2.5);
        }
    }
#endif
    if (!rmStone)
    {
        if (rmBlade)
            worldPos.xy += groundcoverDisplacement(worldPos.xyz, rmUp);
        else
        {
            // ferns and flowers: wind moves the tips a little, and a foot bends the plant as a whole. Nothing gets longer
            vec2 rmWave = vec2(sin(1.7 * osg_SimulationTime + rmRoot.x / 90.0 + worldPos.y / 60.0), cos(1.4 * osg_SimulationTime + rmRoot.y / 80.0 + worldPos.x / 70.0));
            worldPos.xy += rmWave * (0.5 + 1.2 * windSpeed) * clamp(rmUp / 30.0, 0.0, 1.0) * 1.6;
            vec2 rmFrom = rmRoot.xy - playerPos.xy;
            float rmNear = length(rmFrom), rmPress = (1.0 - smoothstep(18.0, 62.0, rmNear)) * step(abs(rmRoot.z - playerPos.z), 90.0);
            float rmTip = clamp(rmUp / 40.0, 0.0, 1.0);
            worldPos.xy += rmFrom / max(rmNear, 1.0) * rmPress * rmTip * 9.0;
            worldPos.z -= rmPress * max(rmUp, 0.0) * 0.45;
        }
    }
    vec4 viewPos = osg_ViewMatrix * worldPos;
    passViewPos = viewPos.xyz;
    gl_ClipVertex = viewPos;
    euclideanDepth = length(viewPos.xyz);

    if (length(gl_ModelViewMatrix * vec4(position, 1.0)) > @groundcoverFadeEnd)
        gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
    else
        gl_Position = viewToClip(viewPos);

    linearDepth = getLinearDepth(gl_Position.z, viewPos.z);

    passNormal = rotation3(rotation) * rmNormal;
    // far away a field is lit as one, not blade by blade
    if (!rmStone)
        passNormal = normalize(mix(normalize(passNormal), vec3(0.0, 0.0, 1.0), 0.9 * smoothstep(600.0, 2800.0, euclideanDepth)));
    normalToViewMatrix = gl_NormalMatrix;
#if @normalMap
    normalToViewMatrix *= generateTangentSpace(gl_MultiTexCoord7.xyzw * rotation, passNormal);
#endif

#if (!PER_PIXEL_LIGHTING || @shadows_enabled)
    vec3 viewNormal = normalize(gl_NormalMatrix * passNormal);
#endif

#if @diffuseMap
    diffuseMapUV = (texMat@diffuseMapUV * gl_MultiTexCoord@diffuseMapUV).xy;
#endif

#if @normalMap
    normalMapUV = (texMat@normalMapUV * gl_MultiTexCoord@normalMapUV).xy;
#endif

#if PER_PIXEL_LIGHTING
    passViewPos = viewPos.xyz;
#else
    float shininess = max(1e-4, material.shininess);
    vec3 viewDir = viewPos.xyz / euclideanDepth;

    vec3 sunDiffuse, sunAmbient, unusedSpecular1, pointDiffuse, pointAmbient, unusedSpecular2;
    directionalLighting(viewDir, viewNormal, shininess, sunDiffuse, sunAmbient, unusedSpecular1);
    pointLighting(clipToScreen(gl_Position), viewDir, viewPos.xyz, viewNormal, shininess, pointDiffuse, pointAmbient, unusedSpecular2);
    // Remaster: blades are thin. They take light from all round, glow when the sun is behind them, and no two clumps are quite alike
    vec3 rmSun = normalize(sun.position.xyz);
    float rmThrough = pow(max(dot(viewDir, rmSun), 0.0), 4.0);
    sunDiffuse = sun.diffuse.xyz * (0.46 + 0.28 * clamp(dot(viewNormal, rmSun), 0.0, 1.0) + 0.60 * rmThrough);
    float rmClump = 0.5 + 0.25 * sin(position.x / 173.0 + 1.7 * sin(position.y / 211.0)) + 0.25 * sin(position.y / 97.0 + 2.3 * sin(position.x / 139.0));
    vec3 rmTint = mix(vec3(0.84, 0.90, 0.86), vec3(1.16, 1.06, 0.92), rmClump);
    sunDiffuse *= rmTint; sunAmbient *= rmTint;
    if (rmStone)
    {
        // solid things have a bright and a dark side
        sunDiffuse = sun.diffuse.xyz * max(dot(viewNormal, rmSun), 0.0);
        sunAmbient *= (0.72 + 0.28 * passNormal.z) / rmTint;
    }
    shadedLighting = pointDiffuse + pointAmbient + sunAmbient;
    passLighting = shadedLighting + sunDiffuse;
    // no blade is brighter than the ground it grows on
    if (!rmStone)
    {
        shadedLighting *= vec3(0.86, 0.80, 0.78); passLighting *= vec3(0.80, 0.735, 0.70);
        if (rmBlade)
        {
            shadedLighting *= gl_Color.xyz; passLighting *= gl_Color.xyz;
        }
    }
    clampLighting(shadedLighting);
    clampLighting(passLighting);
#endif

#if (@shadows_enabled)
    setupShadowCoords(viewPos, viewNormal);
#endif
}
