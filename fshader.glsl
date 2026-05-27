#version 150
in vec3 v_position;
in vec3 v_normal;
in float f_waterHeight;
in float f_groundHeight;
in vec4 clipSpace;
in vec2 f_texCoord;
out vec4 fragColor;
in float f_adjacentheight;
in vec2 f_velocity;

uniform vec3 light_position;

uniform sampler2D reflectionTexture;
uniform sampler2D refractionTexture;
uniform sampler2D dudvMap;
uniform float time;

const float microwavestrength = 0.03;
const float microwavespeed =0.03f;
in vec3 toCameraVector;

const float shineDamper = 20.0;
const float reflectivity =0.6;

// Fonction pour générer des caustics procéduraux
float causticPattern(vec2 uv, float time) {
    vec2 p = mod(uv * 6.28318, 6.28318) - 250.0;
    vec2 i = vec2(p);
    float c = 1.0;
    float intensity = 0.01;

    for (int n = 0; n < 5; n++) {
        float t = time * (1.0 - (3.5 / float(n+1)));
        i = p + vec2(cos(t - i.x) + sin(t + i.y), sin(t - i.y) + cos(t + i.x));
        c += 1.0/length(vec2(p.x / (sin(i.x+t)/intensity), p.y / (cos(i.y+t)/intensity)));
    }
    c /= float(5);
    c = 1.17-pow(c, 1.4);
    c = pow(abs(c), 8.0);
    return clamp(c, 0.0, 2.0);
}

// Fonction pour générer du foam procédural basé sur la vélocité
float foamPattern(vec2 uv, float time, float velocity) {
    // Bruit procédural simple
    float foam = sin(uv.x * 20.0 + time * 2.0) * cos(uv.y * 20.0 + time * 2.0);
    foam += sin(uv.x * 30.0 - time * 3.0) * cos(uv.y * 30.0 - time * 3.0);
    foam = (foam + 2.0) / 4.0;

    // Plus la vélocité est forte, plus il y a de mousse
    float foamIntensity = smoothstep(1.0, 5.0, velocity);
    return foam * foamIntensity;
}

// Fonction de bruit simple pour casser les patterns
float simpleNoise(vec2 p) {
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

void main() {

    vec3 fromLightVector = normalize(light_position - v_position);

    // normalized device space
    vec2 ndc = (clipSpace.xy/clipSpace.w)/2.0 + 0.5;
    vec2 refractTexCoords = vec2(ndc.x, ndc.y);
    vec2 reflectTexCoords = vec2(ndc.x, -ndc.y);

    // Distorsions ULTRA LÉGÈRES avec bruit pour casser les patterns
    vec3 normalizedNormal = normalize(v_normal);

    // Ajouter un bruit très léger pour casser le pattern de grille
    float noise = simpleNoise(v_position.xz * 0.5 + time * 0.01) * 0.002;

    // Réduire ENCORE PLUS l'effet des normales
    vec2 normalDistortion = normalizedNormal.xz * 0.003; // Divisé par 5
    vec2 noiseDistortion = vec2(noise, noise);
    vec2 totalDistortion = normalDistortion + noiseDistortion;

    reflectTexCoords += totalDistortion;
    reflectTexCoords.x = clamp(reflectTexCoords.x, 0.001, 0.999);
    reflectTexCoords.y = clamp(reflectTexCoords.y, -0.999, -0.001);

    refractTexCoords += totalDistortion;
    refractTexCoords = clamp(refractTexCoords, 0.001, 0.999);

    vec4 reflectColor = texture2D(reflectionTexture, reflectTexCoords);
    vec4 refractColor = texture2D(refractionTexture, refractTexCoords);

    vec3 viewVector = normalize(toCameraVector);
    float refractivefactor = dot(viewVector,vec3(0.0,1.0,0.0));
    refractivefactor = pow(refractivefactor,0.25);
    vec3 normal =v_normal;
    normal =normalize(v_normal);


    vec3 reflectedLight = reflect(normalize(fromLightVector), normal);
    float specular = max(dot(reflectedLight, viewVector), 0.0);
    specular = pow(specular, shineDamper);
    vec3 specularHighlights = vec3(1.5, 1.5, 1.2) * specular * reflectivity;

    float heightFactor = clamp(f_waterHeight / 30.0, 0.0, 1.0);

    // Couleurs de l'eau PROPRES et réalistes
    vec3 deepWaterColor = vec3(0.02, 0.15, 0.3);      // Bleu profond naturel
    vec3 shallowWaterColor = vec3(0.15, 0.5, 0.75);   // Bleu clair turquoise

    vec3 waterTint = mix(deepWaterColor, shallowWaterColor, heightFactor);

    // PAS de caustics, PAS de foam - CLEAN
    // Juste une légère accentuation des vagues via les normales
    float waveVisibility = 1.0 - abs(dot(normalize(v_normal), vec3(0.0, 1.0, 0.0)));
    waveVisibility = pow(waveVisibility, 3.0); // Très doux

    // === RENDU FINAL ULTRA CLEAN ===
    // Mélanger réflexion et réfraction
    fragColor = mix(reflectColor, refractColor, refractivefactor);

    // Appliquer une teinte d'eau très subtile
    fragColor.rgb = mix(fragColor.rgb, waterTint, 0.1);

    // Accentuation très légère des vagues (pas de pattern)
    fragColor.rgb += vec3(0.02, 0.03, 0.04) * waveVisibility;

    // Highlights spéculaires pour la brillance
    fragColor.rgb += specularHighlights;

    // Transparence
    fragColor.a = 0.85;

}
