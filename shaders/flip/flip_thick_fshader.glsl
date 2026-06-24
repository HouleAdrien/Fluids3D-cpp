#version 430
// Passe thickness : blend additif, depth-test OFF -> accumule la "longueur de fluide traversee"
// (somme des cordes des spheres). Sert a teinter (Beer-Lambert) et a feutrer les bords.
in vec3 eyeCenter;
uniform float radius;
layout(location=0) out float outThick;
void main(){
    vec2 pc = gl_PointCoord*2.0-1.0; pc.y = -pc.y;
    float r2 = dot(pc,pc); if(r2>1.0) discard;
    float z = sqrt(1.0-r2);
    outThick = 2.0*z*radius;     // corde de la sphere
}
