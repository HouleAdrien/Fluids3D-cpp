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
    // Mousse grumeleuse multi-echelle. Couvre TOUTE la nappe (pas seulement le lip) -> lecture
    // d'eau blanche brassee, pas d'un ruban de verre. v_arc=0 crete .. v_arc=1 lip.
    float n = 0.5*foamNoise(v_uv*14.0) + 0.32*foamNoise(v_uv*38.0) + 0.18*foamNoise(v_uv*92.0);
    float lip  = smoothstep(0.05, 0.85, v_arc);
    float foam = clamp((0.55 + 0.45*lip) * (0.55 + 0.6*n), 0.0, 1.0);

    // Eclairage diffus doux : donne du VOLUME a la mousse (sinon aplat blanc / facettes nues).
    vec3  N    = normalize(v_normal);
    vec3  L    = normalize(light_position);
    float diff = 0.72 + 0.28 * max(dot(N, L), 0.0);

    // Whitewater : blanc casse partout, legere teinte eau dans les creux de bruit.
    vec3 foamCol  = vec3(0.97, 0.98, 1.00);
    vec3 waterCol = vec3(0.66, 0.80, 0.90);
    vec3 col = mix(waterCol, foamCol, smoothstep(0.15, 0.7, foam)) * diff;

    // OPAQUE : la mousse cache la geometrie facettee derriere (fini l'effet cellophane / verre
    // brise translucide ou l'on voyait les triangles et la double-paroi). Bord de crete a peine
    // plus leger pour ne pas trancher net dans l'eau SWE.
    float alpha = clamp(0.86 + 0.14*lip, 0.0, 1.0);
    if (v_arc < 0.03 && n < 0.25) discard;   // fines volutes au tout bord de crete seulement
    fragColor = vec4(col, alpha);
}
