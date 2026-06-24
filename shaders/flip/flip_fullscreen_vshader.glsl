#version 430
// Triangle plein-ecran (sans VBO) pour la passe de surfacage.
out vec2 uv;
void main(){
    vec2 p = vec2((gl_VertexID==1)?3.0:-1.0, (gl_VertexID==2)?3.0:-1.0);
    uv = p*0.5+0.5;
    gl_Position = vec4(p,0.0,1.0);
}
