#version 120

#if @useGPUShader4
    #extension GL_EXT_gpu_shader4: require
#endif

varying vec2 uv;

uniform sampler2D diffuseMap;

#if @normalMap
uniform sampler2D normalMap;
#endif

#if @blendMap
uniform sampler2D blendMap;
#endif

varying float euclideanDepth;
varying float linearDepth;

#define PER_PIXEL_LIGHTING (@normalMap || @specularMap || @forcePPL)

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

uniform vec2 screenRes;
uniform float near;
uniform float far;

uniform mat4 texMat0;
uniform mat4 texMat1;

#include "lib/core/fragment.h.glsl"

#include "lib/material/vertexcolors.glsl"
#include "shadows_fragment.glsl"

#include "lib/material/parallax.glsl"
#include "fog.glsl"
#include "compatibility/normals.glsl"
#if @parallax
#define RM_TRUE_HEIGHT
#endif
#include "lib/remaster/surface.glsl"

centroid varying vec4 passColor;

#if @footprints
uniform sampler2D footMap;
uniform float footShow;
#endif

#if @roadMap
// The roads, drawn over whatever ground they cross. Every kind of ground comes out the same here, so how they blend no longer matters
uniform sampler2D roadMap, roadDirt, roadDirtRelief, roadStone, roadStoneRelief;
uniform vec4 roadArea;
float rmRoadIn(vec2 world) { return (texture2D(roadMap, (world - roadArea.xy) / roadArea.zw).r * 255.0 - 128.0) * 2.0; }
#endif

void main()
{
#if @blendMap
    // where this kind of ground is not present at all there is nothing to work out
    float rmHere = texture2D(blendMap, (texMat1 * vec4(uv, 0.0, 1.0)).xy).a;
    if (rmHere < 0.002)
    {
        gl_FragData[0] = vec4(0.0);
#if !@disableNormals
        gl_FragData[1] = vec4(0.0);
#endif
        return;
    }
#endif
    Material material = getMaterial();

    vec2 adjustedUV = (texMat0 * vec4(uv, 0.0, 1.0)).xy;

    vec3 rmFlat = normalize(gl_NormalMatrix * passNormal);
    float rmTall = 0.5, rmMiddle = rmLuma(texture2D(diffuseMap, adjustedUV, 5.5).rgb);
    RmFrame rmF = rmFrame(adjustedUV, rmFlat, passViewPos);
    float rmFine = isReflection ? 0.0 : 1.0;
    rmF.close *= rmFine;
    // steep ground: lay the picture on the slope from the side, instead of stretching it down from above
    vec3 rmWN = normalize((osg_ViewMatrixInverse * vec4(rmFlat, 0.0)).xyz);
    vec3 rmW = (osg_ViewMatrixInverse * vec4(passViewPos, 1.0)).xyz, rmWdx = dFdx(rmW), rmWdy = dFdy(rmW);
    vec2 rmTopUV = adjustedUV, rmSideUV = adjustedUV;
    RmFrame rmFTop = rmF, rmFSide = rmF;
    float rmSteep = 0.0;
    // far land is one finished picture per square and has no sides to look up
    if (abs(rmWN.z) < 0.78 && texMat0[0][0] > 1.5)
    {
        float rmRagged = 0.5 * sin(rmW.x * 0.023 + 2.1 * sin(rmW.y * 0.031 + rmW.z * 0.017)) + 0.5 * sin(rmW.y * 0.061 + rmW.z * 0.047 + 1.7 * sin(rmW.x * 0.053));
        if (abs(rmWN.x) + 0.06 * rmRagged > abs(rmWN.y)) { rmSideUV = rmW.yz / 512.0; rmFSide.dx = rmWdx.yz / 512.0; rmFSide.dy = rmWdy.yz / 512.0; }
        else { rmSideUV = rmW.xz / 512.0; rmFSide.dx = rmWdx.xz / 512.0; rmFSide.dy = rmWdy.xz / 512.0; }
        rmFSide.world = clamp(sqrt(abs(rmF.det) / max(abs(rmFSide.dx.x * rmFSide.dy.y - rmFSide.dx.y * rmFSide.dy.x), 1e-14)), 1.0, 700.0);
        rmSteep = smoothstep(0.27, 0.37, 1.0 - abs(rmWN.z) + 0.05 * rmRagged);
        if (rmSteep > 0.5) { rmF = rmFSide; adjustedUV = rmSideUV; }
    }
#if @parallax
    adjustedUV = rmParallax(normalMap, adjustedUV, rmFlat, passViewPos, rmF, rmMiddle, 1.8 * rmFine, rmTall);
#elif !@normalMap
    adjustedUV = rmParallax(diffuseMap, adjustedUV, rmFlat, passViewPos, rmF, rmMiddle, 0.55 * rmFine, rmTall);
#endif
    vec4 diffuseTex = rmSteep > 0.0 ? rmTex(diffuseMap, adjustedUV, rmF.dx, rmF.dy) : texture2D(diffuseMap, adjustedUV);
    if (rmSteep > 0.0 && rmSteep < 1.0)
        diffuseTex = rmSteep > 0.5 ? mix(rmTex(diffuseMap, rmTopUV, rmFTop.dx, rmFTop.dy), diffuseTex, rmSteep) : mix(diffuseTex, rmTex(diffuseMap, rmSideUV, rmFSide.dx, rmFSide.dy), rmSteep);
    gl_FragData[0] = vec4(diffuseTex.xyz, 1.0);

    vec4 diffuseColor = getDiffuseColor(material, passColor);
    vec3 rmLandTint = pow(max(passColor.xyz, vec3(0.02)), vec3(-0.50));
    diffuseColor.xyz *= rmLandTint;
    gl_FragData[0].a *= diffuseColor.a;

#if @blendMap
    gl_FragData[0].a *= rmHere;
#endif

#if @normalMap
    vec4 normalTex = rmTex(normalMap, adjustedUV, rmF.dx, rmF.dy);
    vec3 normal = normalTex.xyz * 2.0 - 1.0;
#if @reconstructNormalZ
    normal.z = sqrt(1.0 - dot(normal.xy, normal.xy));
#endif
    vec3 viewNormal = normalToView(normal);
#else
    vec3 viewNormal = normalize(gl_NormalMatrix * passNormal);
#endif

    float rmCavity = 1.0;
#if @parallax
    viewNormal = rmTrueRelief(normalTex, normalize(gl_NormalMatrix * passNormal), rmF, rmFine);
    rmCavity = mix(0.62, 1.04, smoothstep(0.12, 0.62, normalTex.a));
#elif !@normalMap
    viewNormal = rmRelief(diffuseMap, adjustedUV, viewNormal, rmF, rmMiddle, 0.72, rmCavity);
#endif

    float rmRoad = 0.0;
#if @roadMap
    vec2 rmRoadAt = (rmW.xy - roadArea.xy) / roadArea.zw;
    vec2 rmRoadMap = texture2D(roadMap, rmRoadAt).rg;
    float rmIn = (rmRoadMap.r * 255.0 - 128.0) * 2.0;       // how far inside the road's edge, in game units
    if (rmIn > -60.0 && rmW.z > -4.0)
    {
        float rmFar = length(passViewPos);
        float rmUneven = sin(rmW.x * 0.0131 + 1.7 * sin(rmW.y * 0.0093)) * 9.0 + sin(rmW.y * 0.0371 + 1.3 * sin(rmW.x * 0.0293)) * 5.0;
        vec2 rmDx = rmWdx.xy / 420.0, rmDy = rmWdy.xy / 420.0, rmRoadUV = rmW.xy / 420.0;
        vec2 rmLaidUV = rmRoadUV * 1.55, rmSx = rmDx * 1.55, rmSy = rmDy * 1.55;
        vec4 rmDirtN = rmTex(roadDirtRelief, rmRoadUV, rmDx, rmDy), rmStoneN = rmTex(roadStoneRelief, rmLaidUV, rmSx, rmSy);
        vec3 rmDirt = rmTex(roadDirt, rmRoadUV, rmDx, rmDy).rgb, rmStone = rmTex(roadStone, rmLaidUV, rmSx, rmSy).rgb;
        // the dirt takes on the colour of the land it runs through
        vec3 rmLand = texture2D(diffuseMap, rmTopUV, 9.0).rgb;
        rmDirt *= mix(vec3(1.0), clamp(rmLand / vec3(0.370, 0.327, 0.250), 0.55, 1.7), 0.34) * vec3(1.20, 1.12, 1.04);
        // trodden pale in the middle, damp and dark in the ruts and along the edge
        float rmPaved = smoothstep(0.35, 0.65, rmRoadMap.g);
        float rmWorn = rmIn + rmUneven * 0.6;
        float rmRut = exp(-pow((rmWorn - 46.0) / 13.0, 2.0)) * (1.0 - rmPaved);
        float rmLoose = smoothstep(8.0, 34.0, rmWorn);
        rmDirt *= mix(0.72, 1.12, rmLoose) * (1.0 - 0.30 * rmRut);
        // the paving is worn: dirt lies in the joints and creeps in from the sides, and some stones are gone
        float rmGone = 0.5 + 0.5 * sin(rmW.x * 0.0057 + 2.3 * sin(rmW.y * 0.0043)) * sin(rmW.y * 0.0071 + 1.9 * sin(rmW.x * 0.0037));
        float rmLaid = rmPaved * smoothstep(-0.10, 0.10, rmStoneN.a - 0.22 - 0.75 * smoothstep(32.0, 6.0, rmIn + rmUneven) - 0.50 * smoothstep(0.86, 0.99, rmGone));
        vec3 rmWay = mix(rmDirt * mix(1.0, 0.62, rmPaved), rmStone * 1.2, rmLaid);
        vec4 rmWayN = mix(rmDirtN, rmStoneN, rmLaid);
        // a crisp edge close by, broken up by pebbles and the lie of the ground, softer far off
        float rmSoftEdge = mix(5.0, 26.0, clamp(rmFar / 6000.0, 0.0, 1.0));
        rmRoad = smoothstep(-rmSoftEdge, rmSoftEdge, rmIn - 6.0 + rmUneven * 0.7 + (rmDirtN.a - 0.5) * 26.0) * (1.0 - smoothstep(0.5, 0.9, rmSteep));
        // a dark lip of soil just outside
        float rmLip = smoothstep(-44.0, -6.0, rmIn + rmUneven * 0.7) * (1.0 - rmRoad);
        gl_FragData[0].rgb *= 1.0 - 0.46 * rmLip;
        gl_FragData[0].rgb = mix(gl_FragData[0].rgb, rmWay, rmRoad);
        vec2 rmStep = vec2(48.0, 0.0);
        vec2 rmUp = vec2(rmRoadIn(rmW.xy + rmStep) - rmRoadIn(rmW.xy - rmStep), rmRoadIn(rmW.xy + rmStep.yx) - rmRoadIn(rmW.xy - rmStep.yx)) / 96.0;
        float rmSlope = rmRut * 2.0 * (rmWorn - 46.0) / 169.0 * 3.2 - exp(-pow((rmWorn + 2.0) / 12.0, 2.0)) * 0.22;     // the ruts press in, the bed lies a little lower
        vec3 rmLean = normalize(vec3(-rmUp * rmSlope, 1.0));
        vec3 rmRoadFlat = normalize(rmFlat + (gl_ModelViewMatrix * vec4(rmLean - vec3(0.0, 0.0, 1.0), 0.0)).xyz);
        RmFrame rmRoadF = rmFrame(rmRoadUV, rmFlat, passViewPos);
        vec3 rmRoadN = rmTrueRelief(rmWayN, rmRoadFlat, rmRoadF, rmFine);
        viewNormal = normalize(mix(viewNormal, rmRoadN, rmRoad));
        rmCavity = mix(rmCavity, mix(0.66, 1.04, smoothstep(0.12, 0.60, rmWayN.a)) * (1.0 - 0.12 * rmRut), rmRoad);
    }
#endif

#if @footprints
    // where somebody has walked: pressed down, with a little rim around it
    float rmTrodden = footShow * (1.0 - smoothstep(420.0, 800.0, length(passViewPos))) * (1.0 - 0.8 * rmRoad) * (1.0 - rmSteep);
    if (rmTrodden > 0.0 && !isReflection && texMat0[0][0] > 1.5)
    {
        vec2 rmFoot = rmW.xy / 2048.0;
        const vec2 rmDot = vec2(0.9 / 2048.0, 0.0);
        float rmPress = (texture2D(footMap, rmFoot).r - 0.50196) * 2.0;
        vec2 rmTilt = vec2(texture2D(footMap, rmFoot + rmDot.xy).r - texture2D(footMap, rmFoot - rmDot.xy).r,
            texture2D(footMap, rmFoot + rmDot.yx).r - texture2D(footMap, rmFoot - rmDot.yx).r);
        if (abs(rmPress) + abs(rmTilt.x) + abs(rmTilt.y) > 0.006)
        {
            vec3 rmBent = vec3(-rmTilt * 3.2 * rmTrodden, 0.0);
            viewNormal = normalize(viewNormal + (gl_ModelViewMatrix * vec4(rmBent, 0.0)).xyz);
            float rmSunk = max(-rmPress, 0.0) * rmTrodden;
            gl_FragData[0].rgb *= 1.0 - 0.34 * rmSunk + 0.10 * max(rmPress, 0.0) * rmTrodden;
            rmCavity *= 1.0 - 0.38 * rmSunk;
        }
    }
#endif

    // no need to look for shade in a mirror image closely, nor at all on ground that is turned away from the sun
    vec3 rmToSun = normalize(sun.position.xyz);
    if (isReflection) rmShadowLooks = 1.0;
    float shadowing = max(dot(viewNormal, rmToSun), dot(rmFlat, rmToSun)) > 0.0 ? unshadowedLightRatio(linearDepth) : 0.0;
    vec3 lighting, specular;
#if !PER_PIXEL_LIGHTING
    lighting = mix(shadedLighting, passLighting, shadowing);
    specular = mix(shadedSpecular, passSpecular, shadowing);
#else
#if @specularMap
    float shininess = 128.0; // TODO: make configurable
    vec3 specularColor = vec3(diffuseTex.a);
#else
    float shininess = rmPower(gl_FragData[0].xyz * 0.8, 0.0);
    vec3 specularColor = getSpecularColor(material, passColor).xyz;
#endif
    vec3 diffuseLight, ambientLight, specularLight;
    vec3 rmSunDir = normalize(sun.position.xyz);
#if @parallax
    if (rmFine > 0.5 && rmRoad < 0.5)
    shadowing *= rmOwnShade(normalMap, adjustedUV, rmFlat, rmSunDir, rmF, rmMiddle, rmTall, length(passViewPos));
#elif !@normalMap
    if (rmFine > 0.5 && rmRoad < 0.5)
    shadowing *= rmOwnShade(diffuseMap, adjustedUV, rmFlat, rmSunDir, rmF, rmMiddle, rmTall, length(passViewPos));
#endif
    doLighting(gl_FragCoord.xy, passViewPos, viewNormal, shininess, shadowing, diffuseLight, ambientLight, specularLight);
    vec3 rmWorldNormal = normalize((osg_ViewMatrixInverse * vec4(viewNormal, 0.0)).xyz);
    float rmSunUp = (osg_ViewMatrixInverse * vec4(rmSunDir, 0.0)).z;
    ambientLight = rmAmbient(ambientLight, rmWorldNormal, sun.diffuse.xyz, rmSunUp) * rmCavity;
    diffuseLight *= mix(1.0, rmCavity, 0.45);
    vec3 rmShine = specularLight * rmFresnel(viewNormal, normalize(passViewPos)) * rmCavity * rmCavity;
    lighting = diffuseColor.xyz * diffuseLight + getAmbientColor(material, passColor).xyz * rmLandTint * ambientLight + getEmissionColor(material, passColor).xyz;
    specular = specularColor * specularLight * 0.5 + rmShine * diffuseColor.xyz;
    clampLighting(lighting);
#endif

    gl_FragData[0].xyz = gl_FragData[0].xyz * lighting + specular;

    gl_FragData[0] = applyFogAtDist(gl_FragData[0], passViewPos, euclideanDepth, linearDepth, near, far);

#if !@disableNormals
    // Terrain normals are now additively blended the same way as terrain color is, thus using color's alpha.
    // Remaster: how level the land really is travels along as the length of the normal (2 = a slope, 4 = level)
    gl_FragData[1] = vec4(normalize(viewNormal) * (1.0 + smoothstep(0.985, 0.998, normalize(passNormal).z)) + 0.5, gl_FragData[0].a);
#endif

    applyShadowDebugOverlay();
}
