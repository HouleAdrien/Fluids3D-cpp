#version 430
// Passe depth : chaque sprite = une sphere. On ecrit la profondeur oeil LINEAIRE (positive) du
// point de surface le plus proche (depth test entre particules) -> base du surfacage screen-space.
in vec3 eyeCenter;
uniform mat4 proj; uniform float radius;
layout(location=0) out float outDepth;
void main(){
    vec2 pc = gl_PointCoord*2.0-1.0; pc.y = -pc.y;
    float r2 = dot(pc,pc); if(r2>1.0) discard;
    float z = sqrt(1.0-r2);
    vec3 eyePos = eyeCenter + vec3(pc, z)*radius;   // +z = vers la camera
    vec4 clip = proj*vec4(eyePos,1.0);
    gl_FragDepth = clip.z/clip.w*0.5+0.5;
    outDepth = -eyePos.z;                            // profondeur oeil lineaire
}
