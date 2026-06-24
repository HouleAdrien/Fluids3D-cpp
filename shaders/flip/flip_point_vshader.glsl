#version 430
// Point sprite des particules FLIP : passe le centre en espace oeil + taille ecran ~ 1/distance.
// Partage par la passe depth et la passe thickness.
layout(location=0) in vec4 inPos;       // xyz monde (le buffer SSBO pos lu comme attribut)
uniform mat4 view, proj;
uniform float pointScale, radius;        // pointScale = proj11 * viewportHeight
out vec3 eyeCenter;
void main(){
    vec4 e = view * vec4(inPos.xyz,1.0);
    eyeCenter = e.xyz;
    float ez = -e.z;                          // profondeur devant la camera (>0)
    if(ez < 0.05){                            // au/derriere le plan oeil -> jeter (sinon sprite geant)
        gl_Position = vec4(2.0,2.0,2.0,1.0);  // hors NDC : clippe
        gl_PointSize = 0.0; return;
    }
    gl_Position = proj * e;
    gl_PointSize = clamp(pointScale*radius/ez, 2.0, 64.0);  // cap : pas de carre plein ecran
}
