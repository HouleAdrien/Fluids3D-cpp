#version 150
// U5/Phase3 : maillage du rouleau deferlant (curtain throwed forward), genere cote CPU
// a partir des fronts detectes. Espace identique a l'eau (coords grille -> model_matrix).
in vec3 vertex;
in vec3 normal;
in vec2 foamUV;     // (u across width, v along arc 0=crete .. 1=lip)

uniform mat4 mvp_matrix;
uniform mat3 normal_matrix;

out vec3 v_normal;
out vec2 v_uv;
out float v_arc;

void main() {
    gl_Position = mvp_matrix * vec4(vertex, 1.0);
    v_normal = normalize(normal_matrix * normal);
    v_uv  = foamUV;
    v_arc = foamUV.y;
}
