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

float simpleNoise(vec2 p) {
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

// Bruit de valeur lisse (value noise) -> ecume organique, sans rayures de grille.
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    float a=simpleNoise(i), b=simpleNoise(i+vec2(1,0)), c=simpleNoise(i+vec2(0,1)), d=simpleNoise(i+vec2(1,1));
    vec2 u = f*f*(3.0-2.0*f);
    return mix(mix(a,b,u.x), mix(c,d,u.x), u.y);
}

// Heatmap bleu->cyan->vert->jaune->rouge pour t in [0,1].
vec3 heatmap(float t) {
    t = clamp(t, 0.0, 1.0);
    return clamp(vec3(1.5 - abs(4.0*t - 3.0),
                      1.5 - abs(4.0*t - 2.0),
                      1.5 - abs(4.0*t - 1.0)), 0.0, 1.0);
}

void main() {
    vec3 fromLightVector = normalize(light_position - v_position);
    vec3 normal     = normalize(v_normal);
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
    // incline la normale geometrique par la pente des rides (composantes x,z du tangent)
    vec3 N = normalize(normal + vec3(tn.x, 0.0, tn.y) * rippleStrength);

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

    // --- Couleur par profondeur : eau mince = turquoise, profonde = bleu marine ---
    // Rampe plus serree (/12) + bleu profond plus sombre -> vrai contraste cote<->large.
    float depthFactor = clamp(f_waterHeight / 12.0, 0.0, 1.0);
    vec3 shallowWaterColor = vec3(0.16, 0.58, 0.66);
    vec3 deepWaterColor    = vec3(0.01, 0.09, 0.22);
    vec3 waterTint = mix(shallowWaterColor, deepWaterColor, depthFactor);

    // --- Specular soleil sur la normale RIDEE -> scintillement (glitter) au lieu d'un seul spot ---
    vec3 reflectedLight = reflect(-fromLightVector, N);
    float specular = pow(max(dot(reflectedLight, viewVector), 0.0), shineDamper);
    vec3 specularHighlights = vec3(1.5, 1.5, 1.2) * specular * reflectivity;

    // --- Ecume : seulement les faces vraiment raides (cretes) et l'eau tres mince (trait de
    // cote). UV en espace MONDE (xz) -> pas de rayures liees a la hauteur. Motif brise par du
    // bruit pour eviter la grille reguliere de foamPattern.
    vec2  foamUV    = v_position.xz * 0.15;
    float slope     = 1.0 - abs(dot(normal, vec3(0.0, 1.0, 0.0)));
    float crestFoam = smoothstep(0.30, 0.65, slope);              // crete : pente franche
    float shoreFoam = 1.0 - smoothstep(0.1, 1.2, f_waterHeight);  // rivage : eau tres mince
    // Motif d'ecume en value-noise (anime), multi-echelle -> pas de rayures diagonales.
    float pat  = 0.55*vnoise(foamUV*3.0 + time*0.30) + 0.45*vnoise(foamUV*7.0 - time*0.20);
    float foam = clamp(max(crestFoam, shoreFoam) * smoothstep(0.35, 0.85, pat), 0.0, 1.0);

    // === Composition ===
    // Teinte SEULEMENT le terme refracte (sous l'eau) -> le reflet reste net (plus de voile laiteux),
    // l'eau garde sa couleur en transparence. Plus de contraste qu'un mix global a plat.
    refractColor.rgb = mix(refractColor.rgb, waterTint, 0.6);
    fragColor = mix(refractColor, reflectColor, fresnel);   // Fresnel pilote reflet vs transparence
    fragColor.rgb += specularHighlights;                    // brillance soleil (scintille avec les rides)
    // Layer 2 : f_isWaveFront porte maintenant l'ECUME ADVECTEE [0,1] (trainees derriere les
    // deferlements + bande au rivage). Texturee par le meme value-noise -> pas un aplat blanc.
    float fieldFoam = clamp(f_isWaveFront, 0.0, 1.0) * smoothstep(0.20, 0.80, pat);
    float totalFoam = clamp(max(foam, fieldFoam), 0.0, 1.0);
    vec3  foamColor = vec3(0.92, 0.96, 1.0);                 // blanc legerement bleute
    fragColor.rgb = mix(fragColor.rgb, foamColor, totalFoam);

    // L'ecume dense est opaque (cache le fond) ; l'eau claire reste translucide.
    fragColor.a = mix(0.9, 1.0, totalFoam);
}
