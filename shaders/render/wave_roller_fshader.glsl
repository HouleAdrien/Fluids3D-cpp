#version 150
// Whitewater du rouleau : blanc mousseux, plus dense/opaque vers le lip (v_arc grand),
// casse par du bruit. Eclairage diffus doux.
in vec3 v_normal;
in vec2 v_uv;
in float v_arc;
out vec4 fragColor;

uniform vec3 light_position;

float hash(vec2 p){ return fract(sin(dot(p, vec2(12.9898,78.233))) * 43758.5453); }

float foamNoise(vec2 p){
    vec2 i = floor(p), f = fract(p);
    float a=hash(i), b=hash(i+vec2(1,0)), c=hash(i+vec2(0,1)), d=hash(i+vec2(1,1));
    vec2 u = f*f*(3.0-2.0*f);
    return mix(mix(a,b,u.x), mix(c,d,u.x), u.y);
}

void main() {
    // Mousse : motif bruite multi-echelle, grumeleux. v_arc=0 a la crete (nappe d'eau fine),
    // v_arc=1 au lip/bord d'attaque -> la mousse se CONCENTRE au lip (le break ecume devant).
    float n = 0.6*foamNoise(v_uv*16.0) + 0.4*foamNoise(v_uv*44.0);
    float lip  = smoothstep(0.25, 0.95, v_arc);       // poids mousse le long de la nappe
    float foam = smoothstep(0.30, 0.80, n) * lip;

    // Whitewater : blanc lumineux. Vers la crete (lip~0) la nappe est une fine pellicule d'eau
    // bleutee translucide ; vers le lip elle devient mousse blanche opaque.
    vec3 water = vec3(0.70, 0.82, 0.92);
    vec3 col   = mix(water, vec3(1.0), foam);

    // Opacite : faible a la crete (eau fine), forte au lip (mousse) -> lecture de rouleau.
    float alpha = clamp(0.35 + 0.65*lip, 0.0, 1.0) * (0.70 + 0.30*foam);
    if (alpha < 0.10) discard;             // bords effiloches
    fragColor = vec4(col, alpha);
}
