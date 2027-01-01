#version 120

#pragma import_defines(FORCE_OPAQUE, DISTORTION)

#if @useGPUShader4
    #extension GL_EXT_gpu_shader4: require
#endif

#if @diffuseMap
uniform sampler2D diffuseMap;
varying vec2 diffuseMapUV;
#endif

#if @darkMap
uniform sampler2D darkMap;
varying vec2 darkMapUV;
#endif

#if @detailMap
uniform sampler2D detailMap;
varying vec2 detailMapUV;
#endif

#if @decalMap
uniform sampler2D decalMap;
varying vec2 decalMapUV;
#endif

#if @emissiveMap
uniform sampler2D emissiveMap;
varying vec2 emissiveMapUV;
#endif

#if @normalMap
uniform sampler2D normalMap;
varying vec2 normalMapUV;
#endif

#if @envMap
uniform sampler2D envMap;
varying vec2 envMapUV;
uniform vec4 envMapColor;
#endif

#if @specularMap
uniform sampler2D specularMap;
varying vec2 specularMapUV;
#endif

#if @bumpMap
uniform sampler2D bumpMap;
varying vec2 bumpMapUV;
uniform vec2 envMapLumaBias;
uniform mat2 bumpMapMatrix;
#endif

#if @glossMap
uniform sampler2D glossMap;
varying vec2 glossMapUV;
#endif

uniform vec2 screenRes;
uniform float near;
uniform float far;
uniform float alphaRef;
uniform float distortionStrength;
uniform float alpha;
uniform float actorFade;

#define PER_PIXEL_LIGHTING (@normalMap || @specularMap || @forcePPL)

centroid varying vec4 passColor;
varying float rmFur;
uniform vec4 gazeAt;
uniform vec4 stain;             // blood, frost, soot

#if !PER_PIXEL_LIGHTING
centroid varying vec3 shadedLighting;
centroid varying vec3 shadedSpecular;
centroid varying vec3 passLighting;
centroid varying vec3 passSpecular;
#else
#include "lib/light/clamp.glsl"
#endif
varying vec3 passViewPos;
varying vec3 passNormal;
#if @normalMap || @diffuseParallax
varying vec4 passTangent;
#endif

#if @additiveBlending
#define ADDITIVE_BLENDING
#endif

#include "lib/core/fragment.h.glsl"
#include "lib/material/parallax.glsl"
#include "lib/material/alpha.glsl"
#include "lib/util/distortion.glsl"

#include "fog.glsl"
#include "lib/material/vertexcolors.glsl"
#include "shadows_fragment.glsl"
#include "compatibility/normals.glsl"
#if @parallax
#define RM_TRUE_HEIGHT
#endif
#if @rockMap && @parallax && @diffuseMap && !@additiveBlending && !(defined(DISTORTION) && DISTORTION)
#define RM_ROCK 1
#define RM_ROCK_KIND @rockMap
#else
#define RM_ROCK 0
#endif
#include "lib/remaster/surface.glsl"
#include "lib/remaster/material.glsl"

#if @softParticles
#include "lib/particle/soft.glsl"

uniform float particleSize;
uniform bool particleFade;
uniform float softFalloffDepth;
#endif

#if @particleOcclusion
#include "lib/particle/occlusion.glsl"
uniform sampler2D orthoDepthMap;
varying vec3 orthoDepthMapCoord;
#endif

float rsDot(vec2 p) { p = fract(p * vec2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return fract((p.x + p.y) * p.y); }
float rsBlotch(vec2 p)
{
    vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
    return mix(mix(rsDot(i), rsDot(i + vec2(1.0, 0.0)), f.x), mix(rsDot(i + vec2(0.0, 1.0)), rsDot(i + vec2(1.0, 1.0)), f.x), f.y);
}

#if @groundMap
uniform sampler2D groundMap;
uniform vec3 groundOrigin;      // the corner of the map, and whether there is any ground here

float rmDot(vec2 p) { p = fract(p * vec2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return fract((p.x + p.y) * p.y); }
float rmBlotch(vec2 p)
{
    vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
    return mix(mix(rmDot(i), rmDot(i + vec2(1.0, 0.0)), f.x), mix(rmDot(i + vec2(0.0, 1.0)), rmDot(i + vec2(1.0, 1.0)), f.x), f.y);
}
#endif

void main()
{
#if @particleOcclusion
    applyOcclusionDiscard(orthoDepthMapCoord, texture2D(orthoDepthMap, orthoDepthMapCoord.xy * 0.5 + 0.5).r);
#endif

    Material material = getMaterial();
#if @diffuseMap
    vec2 rmUV = diffuseMapUV;
#endif
#if @normalMap
    vec2 rmNUV = normalMapUV;
#endif
#if @specularMap
    vec2 rmSUV = specularMapUV;
#endif

    // only offset diffuse and normal maps for now, other textures are more likely to be using a completely different UV set
    vec2 offset = vec2(0.0);

#if @diffuseParallax && !@parallax
    offset = getParallaxOffset(transpose(normalToViewMatrix) * normalize(-passViewPos), texture2D(diffuseMap, diffuseMapUV).a);
#endif

vec2 screenCoords = gl_FragCoord.xy / screenRes;

    vec3 rmFlat = normalize(gl_NormalMatrix * passNormal);
#if @diffuseMap && !@additiveBlending && !(defined(DISTORTION) && DISTORTION)
#define RM_SURFACE 1
    vec4 rmMean = texture2D(diffuseMap, rmUV, 12.0);
    float rmMiddle = rmLuma(rmBroad(diffuseMap, rmUV, 4.5));
    float rmLeafy = rmLeaf(rmMean);
    float rmSolid = step(0.93, rmMean.a);
    if (dot(rmFlat, passViewPos) > 0.0) rmFlat = -rmFlat;
#if RM_ROCK
    mat3 rmTurn = mat3(osg_ViewMatrixInverse);
    vec3 rmAt = (osg_ViewMatrixInverse * vec4(passViewPos, 1.0)).xyz / RM_ROCK_SIZE, rmFacing = normalize(rmTurn * rmFlat);
    vec3 rmAx = rmTurn * dFdx(passViewPos) / RM_ROCK_SIZE, rmAy = rmTurn * dFdy(passViewPos) / RM_ROCK_SIZE;
    vec3 rmPull = rmFacing * rmFacing; rmPull *= rmPull; rmPull /= rmPull.x + rmPull.y + rmPull.z;
    int rmOne = rmPull.x > rmPull.y ? (rmPull.x > rmPull.z ? 0 : 2) : (rmPull.y > rmPull.z ? 1 : 2);
    int rmTwo = rmOne == 0 ? (rmPull.y > rmPull.z ? 1 : 2) : rmOne == 1 ? (rmPull.x > rmPull.z ? 0 : 2) : (rmPull.x > rmPull.y ? 0 : 1);
    vec3 rmWays = vec3(rmFacing.x < 0.0 ? -1.0 : 1.0, rmFacing.y < 0.0 ? -1.0 : 1.0, 1.0);
    float rmLead = rmPull[rmOne], rmNext = rmPull[rmTwo];
    rmUV = rmSide(rmOne, rmWays[rmOne], rmAt) + float(rmOne) * 0.37;
    vec2 rmUV2 = rmSide(rmTwo, rmWays[rmTwo], rmAt) + float(rmTwo) * 0.37;
    rmNUV = rmUV;
#if @specularMap
    rmSUV = rmUV;
#endif
    RmFrame rmF = rmFrameOf(rmSide(rmOne, rmWays[rmOne], rmAx), rmSide(rmOne, rmWays[rmOne], rmAy), rmFlat, passViewPos);
    RmFrame rmF2 = rmFrameOf(rmSide(rmTwo, rmWays[rmTwo], rmAx), rmSide(rmTwo, rmWays[rmTwo], rmAy), rmFlat, passViewPos);
#else
    RmFrame rmF = rmFrame(rmUV, rmFlat, passViewPos);
#endif
    // no fine relief where nobody can see it: in the rippling mirror of the water, and on leaves a few steps away
    float rmFine = isReflection ? 0.0 : 1.0 - step(0.6, rmLeafy) * step(350.0, length(passViewPos));
    rmF.close *= rmFine;
    // hair is marked by a trace of glow too faint to see: a cap close to the head, and thin locks laid over it
    float rmLock = step(abs(material.emission.r - 0.008), 0.0015);
    float rmLoose = rmLock * step(0.005, material.emission.g);
    rmFine *= 1.0 - rmLock; rmF.close *= 1.0 - rmLock;
    float rmTall = 0.5;
#if RM_SURFACE && @specularMap
    float rmHair = 1.0;
    if (rmFur > 0.01)
        rmHair = rmStrand(diffuseMap, rmUV, rmF, rmFur, length(passViewPos));
    if (rmHair <= 0.0)
        discard;
#endif
#if !@normalMap && !@parallax && !@diffuseParallax
    // small things and people keep their shape; walls, floors, rocks and timber get real depth
    float rmDeep = rmFine * rmSolid * smoothstep(60.0, 130.0, rmF.world);
#if @specularMap && !@additiveBlending
    // cloth hangs flat: banners, tapestries, rugs and clothes get threads, not hills
    rmDeep *= 1.0 - smoothstep(0.10, 0.35, texture2D(specularMap, rmSUV).b);
#endif
    offset = rmParallax(diffuseMap, rmUV, rmFlat, passViewPos, rmF, rmMiddle, rmDeep, rmTall) - rmUV;
#elif @parallax
    // cloth and skin lie flat, walls and rocks have real depth
    float rmDeep = 1.8 * rmFine * rmSolid * smoothstep(60.0, 130.0, rmF.world);
#if RM_ROCK
    rmDeep *= 1.35 * smoothstep(0.0, 0.4, rmLead - rmNext);
#endif
#if @specularMap
    rmDeep *= 1.0 - smoothstep(0.10, 0.35, texture2D(specularMap, rmSUV).b);
#endif
    offset = rmParallax(normalMap, rmNUV, rmFlat, passViewPos, rmF, rmMiddle, rmDeep, rmTall) - rmNUV;
#endif
#else
#define RM_SURFACE 0
    float rmLeafy = 0.0;
#endif

#if @diffuseMap
#if RM_ROCK
    gl_FragData[0] = rmTex(diffuseMap, rmUV + offset, rmF.dx, rmF.dy);
#else
    gl_FragData[0] = texture2D(diffuseMap, rmUV + offset);
#endif

#if defined(DISTORTION) && DISTORTION
    gl_FragData[0].a *= getDiffuseColor(material, passColor).a;
    gl_FragData[0] = applyDistortion(gl_FragData[0], distortionStrength, gl_FragCoord.z, sampleOpaqueDepthTex(screenCoords / @distorionRTRatio).x);
    return;
#endif

#if @diffuseParallax
    gl_FragData[0].a = 1.0;
#else
    // Our leaf pictures already keep their gaps when they get small; they are marked by the alpha of the smallest copy
#ifdef RM_SURFACE
    if (abs(rmMean.a - 0.902) > 0.006)
#endif
        gl_FragData[0].a *= coveragePreservingAlphaScale(diffuseMap, rmUV + offset);
#endif
#else
    gl_FragData[0] = vec4(1.0);
#endif

    vec4 diffuseColor = getDiffuseColor(material, passColor);
#if RM_SURFACE
    // the cap thins out strand by strand towards its edge instead of ending in a line
    if (rmLock > 0.5 && rmLoose < 0.5)
    {
        gl_FragData[0].a = clamp(gl_FragData[0].a + diffuseColor.a * 2.0 - 1.0, 0.0, 1.0);
        diffuseColor.a = 1.0;
    }
#endif
    gl_FragData[0].a *= diffuseColor.a * alpha * actorFade;

#if @darkMap
    gl_FragData[0] *= texture2D(darkMap, darkMapUV);
    gl_FragData[0].a *= coveragePreservingAlphaScale(darkMap, darkMapUV);
#endif

    gl_FragData[0].a = alphaTest(gl_FragData[0].a, alphaRef);

#if @normalMap
#if RM_ROCK
    vec4 normalTex = rmTex(normalMap, rmNUV + offset, rmF.dx, rmF.dy);
#else
    vec4 normalTex = texture2D(normalMap, rmNUV + offset);
#endif
    vec3 normal = normalTex.xyz * 2.0 - 1.0;
#if @reconstructNormalZ
    normal.z = sqrt(1.0 - dot(normal.xy, normal.xy));
#endif
    vec3 viewNormal = normalToView(normal);
#else
    vec3 viewNormal = normalize(gl_NormalMatrix * passNormal);
#endif

    float rmCavity = 1.0;
#if RM_SURFACE && @specularMap && !@additiveBlending
    vec3 rmPlain = gl_FragData[0].xyz;
#define RM_MATERIAL 1
    RmMaterial rmM = rmReadMaterial(texture2D(specularMap, rmSUV));
    float rmReliefAmount = mix(1.0, 0.22, rmM.weave) * mix(1.0, 0.40, rmM.skin);
    // people and cloth: one steady scale, or every triangle of a stretched picture would show
    float rmWorld = rmF.world;
    rmF.world = mix(rmF.world, 55.0, step(0.45, max(rmM.weave, rmM.skin)));
#else
#define RM_MATERIAL 0
    float rmReliefAmount = 1.0;
#endif
#if RM_SURFACE
#if !@normalMap
    viewNormal = rmRelief(diffuseMap, rmUV + offset, viewNormal, rmF, rmMiddle, rmReliefAmount * (1.0 - 0.75 * rmLeafy) * mix(0.55, 1.0, rmSolid), rmCavity);
#elif @parallax
#if RM_MATERIAL
    rmF.world = rmWorld;
#endif
    // every leaf leans its own way, and that is what makes a crown glitter instead of being one flat cut-out
    viewNormal = rmTrueRelief(normalTex, normalize(gl_NormalMatrix * passNormal), rmF, rmLeafy > 0.5 && !isReflection ? 1.0 : rmFine);
    if (rmLeafy > 0.5) gl_FragData[0].xyz = mix(vec3(rmLuma(gl_FragData[0].xyz)), gl_FragData[0].xyz, 0.86);
    rmCavity = mix(0.62, 1.04, smoothstep(0.12, 0.62, normalTex.a));
#if RM_ROCK
    float rmTallHere = normalTex.a;
    if (rmNext > 0.03)
    {
        // where two sides meet, the higher stone of the two shows
        vec4 rmTex2 = rmTex(normalMap, rmUV2, rmF2.dx, rmF2.dy);
        float rmA = rmLead + normalTex.a * 0.45, rmB = rmNext + rmTex2.a * 0.45, rmTop = max(rmA, rmB) - 0.16;
        rmA = max(rmA - rmTop, 0.0); rmB = max(rmB - rmTop, 0.0);
        float rmShare = rmB / (rmA + rmB) * smoothstep(0.03, 0.10, rmNext);
        gl_FragData[0].xyz = mix(gl_FragData[0].xyz, rmTex(diffuseMap, rmUV2, rmF2.dx, rmF2.dy).xyz, rmShare);
        viewNormal = normalize(mix(viewNormal, rmTrueRelief(rmTex2, normalize(gl_NormalMatrix * passNormal), rmF2, rmFine), rmShare));
        rmTallHere = mix(rmTallHere, rmTex2.a, rmShare);
        rmCavity = mix(rmCavity, mix(0.62, 1.04, smoothstep(0.12, 0.62, rmTex2.a)), rmShare);
    }
    // seen from very near, the grain of the stone itself: the same picture again, much smaller
    float rmGrainy = (1.0 - smoothstep(90.0, 420.0, length(passViewPos))) * rmFine;
    if (rmGrainy > 0.01)
    {
        vec2 rmTiny = (rmUV + offset) * 6.3 + 0.17;
        vec4 rmGrit = rmTex(normalMap, rmTiny, rmF.dx * 6.3, rmF.dy * 6.3);
        RmFrame rmFG = rmF; rmFG.dx *= 6.3; rmFG.dy *= 6.3; rmFG.world /= 6.3;
        viewNormal = normalize(mix(viewNormal, rmTrueRelief(rmGrit, viewNormal, rmFG, rmFine), 0.55 * rmGrainy));
        gl_FragData[0].xyz *= mix(1.0, 0.70 + 0.55 * rmGrit.a, rmGrainy);
    }
    // big stones are not one even colour, and nothing repeats
    vec3 rmUsual = rmBroad(diffuseMap, rmUV, 0.0);
    float rmPatch = rmLuma(rmBroad(diffuseMap, (rmAt.xy + rmAt.z * vec2(0.31, -0.23)) * 0.137, 6.0)) / max(rmLuma(rmUsual), 0.02);
    gl_FragData[0].xyz *= mix(1.0, clamp(rmPatch, 0.55, 1.6), 0.7);
#if @rockMap == 1
    // what lies on top: moss where it is green and damp, pale dust in the ash
    float rmLies = smoothstep(0.50, 0.86, rmFacing.z + (rmTallHere - 0.55) * 0.45 + (rmPatch - 1.0) * 0.55);
    float rmDamp = smoothstep(0.10, 0.24, (rmUsual.r - rmUsual.b) / max(rmUsual.r, 0.02)) * smoothstep(-0.10, 0.02, (rmUsual.g - rmUsual.r) / max(rmUsual.r, 0.02) + 0.04);
    vec3 rmMoss = vec3(0.175, 0.195, 0.085) * (0.35 + 1.25 * rmTallHere) * mix(0.8, 1.25, clamp(rmPatch - 0.5, 0.0, 1.0));
    gl_FragData[0].xyz = mix(gl_FragData[0].xyz, rmMoss, rmLies * rmDamp * 0.72);
    gl_FragData[0].xyz *= 1.0 + 0.20 * rmLies * (1.0 - rmDamp);
#endif
#endif
#endif
#if RM_MATERIAL
    float rmCloth = smoothstep(0.2, 0.6, rmM.weave);
#else
    float rmCloth = 0.0;
#endif
    if (max(rmLeafy, rmLock) < 0.99)
        gl_FragData[0].xyz = mix(rmEven(gl_FragData[0].xyz, diffuseMap, rmUV + offset, rmF.world, rmCloth), gl_FragData[0].xyz, max(rmLeafy, rmLock));
    if (rmLock > 0.5) { viewNormal = normalize(gl_NormalMatrix * passNormal); rmCavity = 1.0; }
#endif
#if RM_MATERIAL
    if (rmFur > 0.01)
    {
        gl_FragData[0].xyz *= rmHair;
        rmM.weave = 0.6; rmM.grain = 0.0; rmM.skin = 0.0; rmM.metal = 0.0; rmM.smoothness = 0.20;
        rmCavity = mix(0.62, 1.05, rmFur);
        viewNormal = normalize(gl_NormalMatrix * passNormal);
    }
    else
    gl_FragData[0].xyz = mix(gl_FragData[0].xyz, rmPlain, 0.75 * rmM.skin);
    if (rmFur < 0.01 && !isReflection)
    {
    rmF.world = rmWorld;
    viewNormal = rmMicro(viewNormal, diffuseMap, rmUV + offset, rmF, rmM, rmCavity);
    }
#endif

#if RM_SURFACE && @groundMap
    // Rocks and walls stand in the ground, not on it: soil and grass creep up their feet
    float rmStands = smoothstep(120.0, 190.0, rmF.world) * groundOrigin.z * (1.0 - step(0.5, rmLeafy + rmLock)) * rmSolid;
#if RM_MATERIAL
    rmStands *= 1.0 - smoothstep(0.2, 0.5, max(rmM.weave, rmM.skin));
#endif
    if (rmStands > 0.0 && length(passViewPos) < 9000.0)
    {
        vec3 rmHere = (osg_ViewMatrixInverse * vec4(passViewPos, 1.0)).xyz;
        vec4 rmSoil = texture2D(groundMap, ((rmHere.xy - groundOrigin.xy) / 128.0 + 0.5) / 193.0);
        float rmOver = rmHere.z - rmSoil.a;
        if (rmOver > -90.0 && rmOver < 90.0)
        {
            vec2 rmSpot = rmHere.xy + rmHere.z * vec2(0.37, 0.61);
            float rmReach = 8.0 + 52.0 * rmBlotch(rmSpot / 71.0) * (0.4 + 0.9 * rmBlotch(rmSpot / 19.0));
#if @parallax
            float rmStick = normalTex.a;
#else
            float rmStick = 0.5;
#endif
#if RM_ROCK
            rmReach *= 1.25;
#endif
            float rmDirt = (1.0 - smoothstep(rmReach * 0.15, rmReach, rmOver + (rmStick - 0.5) * 22.0)) * smoothstep(-90.0, -50.0, rmOver) * rmStands;
            gl_FragData[0].xyz = mix(gl_FragData[0].xyz, rmSoil.rgb * (0.72 + 0.56 * rmStick), rmDirt * 0.86);
#if RM_MATERIAL
            rmM.metal *= 1.0 - rmDirt; rmM.smoothness *= 1.0 - 0.6 * rmDirt;
#endif
        }
    }
#endif

    vec3 viewVec = normalize(passViewPos);

#if @detailMap
    gl_FragData[0].xyz *= texture2D(detailMap, detailMapUV).xyz * 2.0;
#endif

#if @decalMap
    vec4 decalTex = texture2D(decalMap, decalMapUV);
    gl_FragData[0].xyz = mix(gl_FragData[0].xyz, decalTex.xyz, decalTex.a * diffuseColor.a);
#endif

#if @envMap

    vec2 envTexCoordGen = envMapUV;
    float envLuma = 1.0;

#if @normalMap
    // if using normal map + env map, take advantage of per-pixel normals for envTexCoordGen
    vec3 r = reflect( viewVec, viewNormal );
    float m = 2.0 * sqrt( r.x*r.x + r.y*r.y + (r.z+1.0)*(r.z+1.0) );
    envTexCoordGen = vec2(r.x/m + 0.5, r.y/m + 0.5);
#endif

#if @bumpMap
    vec4 bumpTex = texture2D(bumpMap, bumpMapUV);
    envTexCoordGen += bumpTex.rg * bumpMapMatrix;
    envLuma = clamp(bumpTex.b * envMapLumaBias.x + envMapLumaBias.y, 0.0, 1.0);
#endif

    vec3 envEffect = texture2D(envMap, envTexCoordGen).xyz * envMapColor.xyz * envLuma;

#if @glossMap
    envEffect *= texture2D(glossMap, glossMapUV).xyz;
#endif

#if @preLightEnv
    gl_FragData[0].xyz += envEffect;
#endif

#endif

#if RM_MATERIAL
    // eyes are wet: the painted ones are marked in the picture's own transparency
    float rmHead = step(abs(material.emission.r - 0.004), 0.0015) * rmM.skin;
    float rmEye = rmHead * (1.0 - smoothstep(0.25, 0.75, texture2D(diffuseMap, rmUV).a));
    // An eyelid that closes is a thin strip of the picture pulled over the whole eye. Its skin comes from right above it.
    if (rmHead > 0.0 && !isReflection && length(passViewPos) < 500.0)
    {
        vec3 rmPx = dFdx(passViewPos), rmPy = dFdy(passViewPos);
        float rmLx = max(length(rmPx), 1e-6);
        float rmAlong = dot(rmPy, rmPx) / rmLx;
        float rmLy = max(length(rmPy - rmPx * (rmAlong / rmLx)), 1e-6);
        vec2 rmA = dFdx(rmUV) / rmLx;
        vec2 rmB = (dFdy(rmUV) - rmA * rmAlong) / rmLy;
        float rmSum = dot(rmA, rmA) + dot(rmB, rmB);
        float rmArea = abs(rmA.x * rmB.y - rmA.y * rmB.x);
        float rmMost = sqrt(max(0.5 * (rmSum + sqrt(max(rmSum * rmSum - 4.0 * rmArea * rmArea, 0.0))), 1e-12));
        float rmLid = rmHead * (1.0 - smoothstep(0.14, 0.34, rmArea / (rmMost * rmMost)));
        if (rmLid > 0.0)
        {
            // pictures of faces stand upright
            vec2 rmUp = vec2(0.0, rmMost);
            // lashes and the shadow under the brow are left out, and so is the eye itself
            vec4 rmSkinSum = vec4(0.0);
            for (int i = 0; i < 6; ++i)
            {
                float rmFar = (i < 3 ? 0.7 : -0.7) * (1.0 + 0.8 * float(i < 3 ? i : i - 3));
                vec4 rmSample = texture2D(diffuseMap, rmUV + rmUp * rmFar, 2.0);
                float rmLight = rmLuma(rmSample.xyz);
                rmSkinSum += vec4(rmSample.xyz, 1.0) * (rmSample.a * rmSample.a * rmSample.a * rmSample.a * rmLight * rmLight * rmLight + 1e-5);
            }
            // only next to an eye
            rmLid *= smoothstep(0.003, 0.04, 1.0 - texture2D(diffuseMap, rmUV, 5.0).a);
            vec3 rmSkinHere = rmSkinSum.xyz / rmSkinSum.w * 0.88;
            gl_FragData[0].xyz = mix(gl_FragData[0].xyz, rmSkinHere, rmLid);
            viewNormal = normalize(mix(viewNormal, normalize(gl_NormalMatrix * passNormal), rmLid));
            rmEye *= 1.0 - rmLid;
        }
    }
    if (rmEye > 0.0)
    {
        vec3 rmPaint = texture2D(diffuseMap, rmUV).xyz;
        // the painted iris moves to where they look; what it leaves behind is the white
        if (gazeAt.w > 0.0)
        {
            vec3 rmHereEye = (osg_ViewMatrixInverse * vec4(passViewPos, 1.0)).xyz;
            vec3 rmLook = normalize(gazeAt.xyz - rmHereEye) * mat3(osg_ViewMatrixInverse);
            vec3 rmFace = normalize(gl_NormalMatrix * passNormal);
            rmLook -= rmFace * dot(rmLook, rmFace);
            rmLook *= min(1.0, 0.75 / max(length(rmLook), 1e-4));
            vec2 rmShift = rmSlide(rmF, rmLook * 0.50);
            vec4 rmMoved = texture2D(diffuseMap, rmUV - rmShift);
            float rmInside = 1.0 - smoothstep(0.35, 0.7, rmMoved.a);
            // red and golden eyes have no white in them
            float rmTinted = 1.0 - min(rmPaint.r, min(rmPaint.g, rmPaint.b)) / max(max(rmPaint.r, max(rmPaint.g, rmPaint.b)), 1e-3);
            vec3 rmWhite = mix(max(rmPaint, vec3(0.52, 0.50, 0.48)), rmPaint, smoothstep(0.35, 0.7, rmTinted));
            rmPaint = mix(rmWhite, rmMoved.xyz, rmInside);
        }
        // whites of the eye are never white; only the glass over them shines
        rmPaint = mix(vec3(rmLuma(rmPaint)), rmPaint, 0.88) * mix(vec3(0.80), vec3(0.62, 0.60, 0.59), smoothstep(0.45, 0.95, rmLuma(rmPaint)));
        gl_FragData[0].xyz = mix(gl_FragData[0].xyz, rmPaint, rmEye);
        rmM.skin *= 1.0 - rmEye; rmM.smoothness = mix(rmM.smoothness, 0.93, rmEye); rmM.weave = 0.0; rmM.grain = 0.0;
        viewNormal = normalize(mix(viewNormal, normalize(gl_NormalMatrix * passNormal), rmEye));
    }
#endif
#if RM_MATERIAL && @diffuseMap
    if (stain.w > 0.5)
    {
        // padded cloth below armour
        vec2 rsSew = rmUV * 9.0; rsSew = vec2(rsSew.x + rsSew.y, rsSew.x - rsSew.y);
        vec2 rsLine = abs(fract(rsSew) - 0.5);
        float rsSeam = smoothstep(0.38, 0.5, max(rsLine.x, rsLine.y));
        float rsWorn = rsBlotch(rmUV * 23.0) * 0.6 + rsBlotch(rmUV * 90.0) * 0.4;
        gl_FragData[0].xyz = vec3(0.150, 0.118, 0.088) * (0.72 + 0.5 * rsWorn) * (1.0 - 0.55 * rsSeam);
        rmM.skin = 0.0; rmM.metal = 0.0; rmM.weave = 0.75; rmM.smoothness = 0.12;
        rmCavity = 1.0 - 0.4 * rsSeam;
    }
    if (max(stain.x, max(stain.y, stain.z)) > 0.004)
    {
        // Spots of the same size on everything: how far one goes on the surface for a step in the picture, in
        // whole powers of two so that neighbouring triangles agree
        vec3 rsPx = dFdx(passViewPos), rsPy = dFdy(passViewPos); vec2 rsUx = dFdx(rmUV), rsUy = dFdy(rmUV);
        float rsDet = rsUx.x * rsUy.y - rsUx.y * rsUy.x; rsDet = abs(rsDet) < 1e-12 ? 1e-12 : rsDet;
        vec2 rsLong = vec2(length(rsPx * rsUy.y - rsPy * rsUx.y), length(rsPy * rsUx.x - rsPx * rsUy.x)) / abs(rsDet);
        rsLong = exp2(clamp(floor(log2(max(rsLong, vec2(1e-3))) + 0.5), 2.0, 9.0));
        vec2 rsAt = rmUV * rsLong * 0.16 + 3.7;
        float rsBig = rsBlotch(rsAt), rsSmall = rsBlotch(rsAt * 3.3 + 7.1), rsFine = rsBlotch(rsAt * 11.0 + 1.3);
        float rsAll = rsBig * 0.50 + rsSmall * 0.33 + rsFine * 0.17;
        if (stain.z > 0.004)
        {
            float rsSoot = smoothstep(0.78 - 0.70 * stain.z, 1.02 - 0.55 * stain.z, rsAll);
            gl_FragData[0].xyz *= mix(vec3(1.0), vec3(0.16, 0.145, 0.135), rsSoot * 0.92);
            rmM.smoothness *= 1.0 - 0.6 * rsSoot; rmM.metal *= 1.0 - 0.8 * rsSoot; rmM.skin *= 1.0 - 0.5 * rsSoot;
        }
        if (stain.x > 0.004)
        {
            float rsEdge = mix(0.84, 0.47, sqrt(clamp(stain.x, 0.0, 1.0)));
            float rsBlood = smoothstep(rsEdge, rsEdge + 0.04, rsAll);
            // small drops beside the big spots
            float rsDrop = rsBlotch(rsAt * 5.3 + 11.9);
            rsBlood = max(rsBlood, smoothstep(0.0, 0.05, rsDrop - mix(0.95, 0.80, clamp(stain.x * 1.6, 0.0, 1.0))) * 0.9);
            float rsThick = smoothstep(rsEdge + 0.03, rsEdge + 0.22, rsAll);
            gl_FragData[0].xyz = mix(gl_FragData[0].xyz, gl_FragData[0].xyz * vec3(0.42, 0.07, 0.06) + vec3(0.050, 0.003, 0.002), rsBlood * 0.94);
            gl_FragData[0].xyz *= 1.0 - 0.45 * rsThick;
            rmM.smoothness = mix(rmM.smoothness, 0.78, rsBlood); rmM.metal *= 1.0 - rsBlood; rmM.skin *= 1.0 - 0.8 * rsBlood; rmM.weave *= 1.0 - 0.8 * rsBlood;
        }
        if (stain.y > 0.004)
        {
            float rsIce = smoothstep(0.85 - 0.80 * stain.y, 1.05 - 0.62 * stain.y, rsAll);
            gl_FragData[0].xyz = mix(gl_FragData[0].xyz, vec3(0.62, 0.74, 0.84) * (0.75 + 0.35 * rsFine), rsIce * 0.82);
            rmM.smoothness = mix(rmM.smoothness, 0.66, rsIce); rmM.metal *= 1.0 - rsIce; rmM.skin *= 1.0 - rsIce; rmM.weave *= 1.0 - rsIce;
        }
    }
#endif
#if PER_PIXEL_LIGHTING && RM_SURFACE
    vec3 rmToSun = normalize(sun.position.xyz);
    float rmTurned = max(dot(viewNormal, rmToSun), dot(rmFlat, rmToSun));
#if RM_MATERIAL
    rmTurned += rmM.skin;
#endif
    if (isReflection) rmShadowLooks = 1.0;
    // what is turned away from the sun is dark without having to look for something in the way
    float shadowing = rmTurned + rmLeafy + rmLock > 0.0 ? unshadowedLightRatio(-passViewPos.z) : 0.0;
#else
    float shadowing = unshadowedLightRatio(-passViewPos.z);
#endif
    vec3 lighting, specular;
#if !PER_PIXEL_LIGHTING
    lighting = mix(shadedLighting, passLighting, shadowing);
    specular = mix(shadedSpecular, passSpecular, shadowing);
#else
#if RM_MATERIAL
    float shininess = rmGloss(rmM);
    vec3 specularColor = vec3(0.0);
#elif @specularMap
    vec4 specTex = texture2D(specularMap, rmSUV);
    float shininess = specTex.a * 255.0;
    vec3 specularColor = specTex.xyz;
#else
    float shininess = material.shininess;
    vec3 specularColor = getSpecularColor(material, passColor).xyz;
#endif
    vec3 diffuseLight, ambientLight, specularLight;
#if !@additiveBlending
    vec3 rmSunDir = normalize(sun.position.xyz);
#if RM_SURFACE && @parallax
    if (rmLeafy < 0.5)
    shadowing *= rmOwnShade(normalMap, rmNUV + offset, rmFlat, rmSunDir, rmF, rmMiddle, rmTall, length(passViewPos));
#elif RM_SURFACE && !@normalMap
#if RM_MATERIAL
    if (rmM.weave + rmM.skin < 0.5)
#endif
    if (rmFine > 0.5 && rmSolid > 0.5)
    shadowing *= rmOwnShade(diffuseMap, rmUV + offset, rmFlat, rmSunDir, rmF, rmMiddle, rmTall, length(passViewPos));
#endif
#if !@specularMap
    shininess = rmPower(gl_FragData[0].xyz, rmLeafy);
#endif
#endif

    doLighting(gl_FragCoord.xy, passViewPos, viewNormal, shininess, shadowing, diffuseLight, ambientLight, specularLight);

#if !@additiveBlending
    vec3 rmWorldNormal = normalize((osg_ViewMatrixInverse * vec4(viewNormal, 0.0)).xyz);
    float rmSunUp = (osg_ViewMatrixInverse * vec4(rmSunDir, 0.0)).z;
    ambientLight = rmAmbient(ambientLight, rmWorldNormal, sun.diffuse.xyz, rmSunUp) * rmCavity;
    diffuseLight *= mix(1.0, rmCavity, 0.45);
    // leaves are thin: light wraps around them and shines through from behind
    float rmWrap = max(dot(viewNormal, rmSunDir) * 0.45 + 0.55, 0.0);
    float rmThrough = pow(max(dot(viewVec, rmSunDir), 0.0), 3.0);
    diffuseLight += rmLeafy * sun.diffuse.xyz * shadowing * (0.15 * rmWrap + 0.42 * rmThrough);
    ambientLight *= 1.0 + 0.18 * rmLeafy;
    vec3 rmShine = specularLight * rmFresnel(viewNormal, viewVec) * rmCavity * rmCavity;
#else
    vec3 rmShine = vec3(0.0);
#endif
    lighting = diffuseColor.xyz * diffuseLight + getAmbientColor(material, passColor).xyz * ambientLight + getEmissionColor(material, passColor).xyz * material.emissiveMult;
    specular = specularColor * specularLight * material.specStrength * 0.5 + rmShine * diffuseColor.xyz;
#if RM_MATERIAL
    vec3 rmR = (osg_ViewMatrixInverse * vec4(reflect(viewVec, viewNormal), 0.0)).xyz;
    float rmAo = rmLuma(diffuseColor.xyz) * rmCavity;
    rmShade(rmM, gl_FragData[0].xyz, rmBroad(diffuseMap, rmUV, 5.0), lighting, specular, viewNormal, viewVec, rmSunDir, rmR, rmSunUp, shadowing, rmAo,
        ambientLight, diffuseLight, specularLight, diffuseColor.xyz);
#endif
#if RM_SURFACE
    if (rmLock > 0.5)
    {
        // light runs along hair in bands: a pale one from the surface, a wider tinted one from inside the strand
        vec3 rmAlong = dFdx(passViewPos) * dFdy(rmUV.x) - dFdy(passViewPos) * dFdx(rmUV.x);
        rmAlong -= viewNormal * dot(rmAlong, viewNormal);
        rmAlong /= max(length(rmAlong), 1e-9);
        vec3 rmHairN = viewNormal;
        vec3 rmHairColour = gl_FragData[0].xyz * diffuseColor.xyz;
        float rmPart = rmLuma(gl_FragData[0].xyz) - 0.62;
        vec3 rmHalf = normalize(rmSunDir - viewVec);
        float a1 = dot(normalize(rmAlong + rmHairN * (0.10 + 0.55 * rmPart)), rmHalf), a2 = dot(normalize(rmAlong - rmHairN * (0.14 - 0.55 * rmPart)), rmHalf);
        float s1 = pow(max(1.0 - a1 * a1, 0.0), 60.0), s2 = pow(max(1.0 - a2 * a2, 0.0), 9.0);
        float rmSide = dot(rmHairN, rmSunDir);
        float rmLit = smoothstep(-0.25, 0.45, rmSide) * shadowing;
        vec3 rmSun = sun.diffuse.xyz;
        float rmBehind = pow(max(dot(viewVec, rmSunDir), 0.0), 5.0) * shadowing;
        lighting += diffuseColor.xyz * rmSun * shadowing * 0.16 * smoothstep(-0.6, 0.1, rmSide) * (1.0 - smoothstep(0.1, 0.7, rmSide));
        specular = rmLit * rmSun * (vec3(0.075) * s1 + (rmHairColour * 0.42 + 0.01) * s2) * mix(0.45, 1.0, rmLoose);
        specular += rmHairColour * rmSun * rmBehind * 0.5 + specularLight * (rmHairColour * 0.5 + 0.02) * 0.5;
        // deeper strands sit in the shade of the ones above
        lighting *= mix(0.70, 0.84 + 0.30 * smoothstep(-0.25, 0.25, rmPart), rmLoose);
    }
#endif
    clampLighting(lighting);
#endif

    gl_FragData[0].xyz = gl_FragData[0].xyz * lighting + specular;

#if @envMap && !@preLightEnv
    gl_FragData[0].xyz += envEffect;
#endif

#if @emissiveMap
    gl_FragData[0].xyz += texture2D(emissiveMap, emissiveMapUV).xyz;
#endif

    gl_FragData[0] = applyFogAtPos(gl_FragData[0], passViewPos, near, far);

#if !defined(FORCE_OPAQUE) && @softParticles
    gl_FragData[0].a *= calcSoftParticleFade(
        viewVec,
        passViewPos,
        viewNormal,
        near,
        far,
        sampleOpaqueDepthTex(screenCoords).x,
        particleSize,
        particleFade,
        softFalloffDepth,
        waterEnabled,
        isReflection,
        waterHeight,
        osg_ViewMatrixInverse
    );
#endif

#if defined(FORCE_OPAQUE) && FORCE_OPAQUE
    // having testing & blending isn't enough - we need to write an opaque pixel to be opaque
    gl_FragData[0].a = 1.0;
#endif

#if !defined(FORCE_OPAQUE) && !@disableNormals
    gl_FragData[1].xyz = viewNormal * 0.5 + 0.5;
#endif

    applyShadowDebugOverlay();
}
