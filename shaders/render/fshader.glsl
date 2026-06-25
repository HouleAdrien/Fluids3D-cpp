#version 150
in vec3 v_position;
in vec3 v_normal;
in float f_waterHeight;
in float f_groundHeight;
in vec4 clipSpace;
in vec2 f_texCoord;
out vec4 fragColor;
in float f_adjacentheight;
in float f_isWaveFront;   // U5/Phase3
in vec2 f_velocity;
in vec2 f_cellUV;         // R2: stable per-cell coord for foam UVs

uniform vec3 light_position;

uniform sampler2D reflectionTexture;
uniform sampler2D refractionTexture;
uniform sampler2D dudvMap;
uniform sampler2D normalMap;   // micro-rides : perturbe la normale optique (etait charge mais inutilise)
uniform float time;

const float rippleScale = 0.05;  // 1/m : taille des micro-rides en espace monde
const float rippleStrength = 0.45; // inclinaison des rides ajoutee a la normale geometrique
const float dudvStrength = 0.012;  // distorsion reflet/refraction par la dudv

uniform int   debugHeight;   // 1 = heatmap de la deviation de surface (debug visuel)
uniform float waterBase;     // niveau au repos (BaseWaterHeight)

in vec3 toCameraVector;

const float shineDamper = 60.0;   // highlight plus serre
const float reflectivity = 0.38;  // glints moins crames (les rides multiplient deja les reflets)

// Heatmap bleu->cyan->vert->jaune->rouge pour t in [0,1].
vec3 heatmap(float t) {
    t = clamp(t, 0.0, 1.0);
    return clamp(vec3(1.5 - abs(4.0*t - 3.0),
                      1.5 - abs(4.0*t - 2.0),
                      1.5 - abs(4.0*t - 1.0)), 0.0, 1.0);
}

void main() {
    vec3 fromLightVector = normalize(light_position - v_position);
    // R1: vshader morphs the surface (chop+jet barrel) but forwards the FLAT pre-morph normal ->
    // the folded lip was lit as a flat plane (facets, wrong shading). Rebuild the geometric normal
    // from the MORPHED world position via screen-space derivatives so shading follows the real tube;
    // the ripple detail normal is re-added below. ponytail: dFdx face normal is faceted per-tri but
    // acceptable at gridRes 600 — promote to a geometry shader only if the lip reads polygonal.
    vec3 geoN = normalize(cross(dFdx(v_position), dFdy(v_position)));
    if (geoN.y < 0.0) geoN = -geoN;                  // keep it pointing up
    vec3 normal     = geoN;
    // Steepness of the geometric (morphed) surface -> drives the facet-dissolving ripple boost below
    // and the foam/SSS lip masks. The morph throws coarse rows forward; flat dFdx normals make those
    // read as glass facets, so on steep faces we let micro-ripple dominate -> water chop, not shards.
    float steepFace = smoothstep(0.20, 0.62, 1.0 - abs(dot(geoN, vec3(0.0, 1.0, 0.0))));
    vec3 viewVector = normalize(toCameraVector);

    // --- DEBUG : heatmap de la deviation de surface (amplitude des vagues, en m) ---
    // FLUIDS_DEBUG_HEIGHT=1. Rouge = creux profond, vert = repos, magenta = grosse crete.
    if (debugHeight == 1) {
        float dev = (f_waterHeight + f_groundHeight) - waterBase;  // surface - repos
        fragColor = vec4(heatmap(0.5 + dev / 12.0), 1.0);          // +/-6 m -> pleine echelle
        return;
    }

    // --- Reflexion / refraction projectives ---
    vec2 ndc = (clipSpace.xy / clipSpace.w) / 2.0 + 0.5;
    vec2 refractTexCoords = ndc;
    vec2 reflectTexCoords = vec2(ndc.x, -ndc.y);

    // --- Micro-rides : 2 couches de normalMap qui defilent (UV en espace MONDE xz) ->
    // la surface n'est plus une plaque lisse ; ces rides pilotent distorsion, Fresnel et specular.
    // dudvMap : petit decalage anime des UV pour casser la repetition de la texture.
    vec2 ruv = v_position.xz * rippleScale;
    float t  = time * 0.03;
    vec2 duv = (texture(dudvMap, ruv + vec2(t, 0.0)).rg
              + texture(dudvMap, ruv * 1.7 + vec2(-t * 0.7, t * 0.5)).rg - 1.0) * dudvStrength;
    vec3 nm1 = texture(normalMap, ruv      + duv + vec2(t, 0.0)).rgb * 2.0 - 1.0;
    vec3 nm2 = texture(normalMap, ruv * 1.7 + duv + vec2(-t * 0.7, t * 0.5)).rgb * 2.0 - 1.0;
    vec3 tn  = normalize(nm1 + nm2);                 // tangent-space (z = haut monde)
    // incline la normale geometrique par la pente des rides (composantes x,z du tangent).
    // R1 facet fix: on steep/breaking faces the ripple is boosted so it DOMINATES the per-triangle
    // dFdx normal -> the coarse morph facets dissolve into water chop instead of glass shards.
    float rip = rippleStrength * (1.0 + 3.0 * steepFace);
    vec3 N = normalize(normal + vec3(tn.x, 0.0, tn.y) * rip);

    // Distorsion des coords projetees : dudv (micro) + pente des rides (macro).
    vec2 distortion = duv + N.xz * 0.012;
    reflectTexCoords += distortion;
    reflectTexCoords.x = clamp(reflectTexCoords.x, 0.001, 0.999);
    reflectTexCoords.y = clamp(reflectTexCoords.y, -0.999, -0.001);
    refractTexCoords = clamp(refractTexCoords + distortion, 0.001, 0.999);

    vec4 reflectColor = texture(reflectionTexture, reflectTexCoords);
    vec4 refractColor = texture(refractionTexture, refractTexCoords);

    // --- Fresnel de Schlick (F0 eau ~ 0.02) : reflet aux angles rasants, transparence de face.
    // Sur la normale RIDEE -> le Fresnel scintille avec les rides au lieu d'etre uniforme.
    float fresnel = 0.02 + 0.98 * pow(1.0 - max(dot(viewVector, N), 0.0), 5.0);
    fresnel = min(fresnel, 0.72);   // R6: cap abaisse -> moins laiteux, garde la couleur d'eau en rasant

    // --- Depth-based colour with EXPONENTIAL absorption (Beer-Lambert-ish). Research: amateur water
    // looks MILKY because the depth tint is weak/linear, so a pale shallow colour washes everything.
    // Exp falloff -> even 2-3 m reads "deep" -> rich saturated teal at depth, clear turquoise shallow,
    // giving the deep-blue -> bright-foam tonal range. (Halisavakis / gameidea / roystan.)
    float depth01 = 1.0 - exp(-f_waterHeight * 0.4);   // ~.33@1m .55@2m .70@3m .86@5m
    vec3 shallowWaterColor = vec3(0.22, 0.76, 0.74);   // clear turquoise (haut-fond)
    vec3 deepWaterColor    = vec3(0.06, 0.34, 0.48);   // pleasing ocean blue (rich, not black)
    vec3 waterTint = mix(shallowWaterColor, deepWaterColor, depth01);

    // --- Specular soleil sur la normale RIDEE -> scintillement (glitter) au lieu d'un seul spot ---
    vec3 reflectedLight = reflect(-fromLightVector, N);
    float rdv      = max(dot(reflectedLight, viewVector), 0.0);
    float specular = pow(rdv, shineDamper);
    float sunGlint = pow(rdv, 220.0);                        // lobe etroit -> scintillement vif du soleil
    vec3 specularHighlights = (vec3(1.5, 1.5, 1.2) * specular
                             + vec3(2.4, 2.2, 1.7) * sunGlint) * reflectivity;

    // === Composition === (foam removed — viewing the bare wave SHAPE)
    // Tint only the refracted (under-water) term so the reflection stays crisp; absorption rises fast
    // with depth (exp ramp) -> shallow see-through, deep richly tinted.
    float tintAmount = mix(0.28, 0.82, depth01);
    refractColor.rgb = mix(refractColor.rgb, waterTint, tintAmount);
    fragColor = mix(refractColor, reflectColor, fresnel);   // Fresnel: reflection vs transparency
    fragColor.rgb += specularHighlights;                    // sun glint (glitters with the ripples)

    // Soft shoreline: very thin water fades to transparent so the terrain shows through (no cell step).
    float shoreAlpha = smoothstep(0.0, 1.5, f_waterHeight);
    fragColor.a = shoreAlpha;
}
