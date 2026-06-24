#version 430
// Surfacage screen-space (van der Laan 2009, version degradee, SANS curvature flow) :
// depth -> position oeil -> normale par differences finies -> fresnel Schlick + reflexion skybox,
// teinte de profondeur par la thickness. Compositing avec l'ocean planaire = reporte (Etape 2),
// donc la refraction est un simple degrade d'eau (pas d'echantillonnage de la scene).
in vec2 uv; out vec4 frag;
uniform sampler2D depthTex, thickTex;
uniform samplerCube skybox;
uniform mat4 invView; uniform vec3 camPos;
uniform float proj00, proj11; uniform vec2 invRes;

vec3 eyeAt(vec2 t){
    float d = texture(depthTex,t).r;
    if(d>=1e8) return vec3(0.0,0.0,1e9);
    vec2 ndc = t*2.0-1.0;
    return vec3(ndc.x*d/proj00, ndc.y*d/proj11, -d);
}
void main(){
    float d = texture(depthTex,uv).r;
    if(d>=1e8) discard;                       // pas de fluide ici
    vec3 P  = eyeAt(uv);
    vec3 Px1=eyeAt(uv+vec2(invRes.x,0)), Px0=eyeAt(uv-vec2(invRes.x,0));
    vec3 Py1=eyeAt(uv+vec2(0,invRes.y)), Py0=eyeAt(uv-vec2(0,invRes.y));
    // choisit le plus petit ecart (evite les normales fausses sur la silhouette)
    vec3 ddx = abs(Px1.z-P.z)<abs(P.z-Px0.z) ? (Px1-P) : (P-Px0);
    vec3 ddy = abs(Py1.z-P.z)<abs(P.z-Py0.z) ? (Py1-P) : (P-Py0);
    vec3 N  = normalize(cross(ddx,ddy));
    vec3 Nw = normalize(mat3(invView)*N);
    vec3 Pw = (invView*vec4(P,1.0)).xyz;
    vec3 Vw = normalize(camPos-Pw);
    if(dot(Nw,Vw)<0.0) Nw=-Nw;
    vec3 R  = reflect(-Vw,Nw);
    vec3 reflC = texture(skybox,R).rgb;
    float thick = texture(thickTex,uv).r;
    // R1.5 : absorption Beer-Lambert par canal (rouge absorbe le plus -> eau bleu-vert qui fonce avec
    // l'epaisseur traversee). Remplace le degrade shallow/deep arbitraire par de l'absorption physique.
    // ponytail: pas de refraction de SCENE (besoin d'un FBO couleur de l'arriere-plan -> reporte au
    // pipeline glwidget) ; ici la couleur transmise = teinte d'eau attenuee, deja bien plus lisible.
    vec3 absorb = vec3(0.34, 0.12, 0.08);          // sigma(lambda) : r>g>b
    vec3 T = exp(-absorb*thick);                    // transmittance
    vec3 deep = vec3(0.015,0.11,0.17);
    vec3 refrC = deep + T*vec3(0.22,0.48,0.52);     // fin -> cyan clair, epais -> bleu profond
    float fres = 0.02+0.98*pow(1.0-max(dot(Nw,Vw),0.0),5.0);
    vec3 col = mix(refrC, reflC, fres);
    // ecume : cretes (normale qui s'ecarte de l'horizon = surface raide) + lisere fin (levre/gerbe).
    float crest = smoothstep(0.55, 0.95, 1.0-abs(Nw.y));   // surface presque verticale = crete/levre
    float lip   = smoothstep(2.2, 0.5, thick);              // bord fin de la lame
    float foam  = clamp(max(crest*0.6, lip*0.7), 0.0, 1.0);
    col = mix(col, vec3(0.92,0.95,0.97), foam*0.6);
    // Eau epaisse OPAQUE, fines epaisseurs (levre/gerbe/silhouette) translucides -> corps d'eau
    // volumetrique lisible en solo (Mode B).
    float alpha = clamp(thick*0.25, 0.0, 1.0);
    frag = vec4(col, alpha);
}
