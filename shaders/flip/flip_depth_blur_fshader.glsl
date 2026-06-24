#version 430
// R1.2 : Narrow-Range Filter (Truong & Yuksel 2018) -- LE fix anti-"chou-fleur metaballs".
// Filtre separable sur la depth en espace ecran (lance H puis V). Au lieu d'un poids de GAMME
// (bilateral, qui preserve les bosses sphere-par-sphere et gonfle les bords), on CLAMP chaque
// echantillon voisin dans une plage etroite [d-thr, d+thr] autour de la profondeur du pixel, puis
// on n'applique qu'un poids spatial gaussien. Resultat : l'interieur de la surface est lisse, les
// silhouettes restent nettes, aucun trou (pas de rejection -> on clamp au lieu de jeter).
in vec2 uv; out float outD;
uniform sampler2D srcDepth;
uniform vec2 dir;        // pas d'un texel * direction
uniform float sigmaD;    // demi-plage de clamp (m) ~ rayon-monde du splat
void main(){
    float c = texture(srcDepth,uv).r;
    if(c>=1e8){ outD=c; return; }            // fond : marqueur conserve
    float lo=c-sigmaD, hi=c+sigmaD;
    float sum=c, wsum=1.0;
    for(int i=2;i<=18;i+=2){                   // reach 18 texels (couvre plusieurs bosses splat)
        float sw=exp(-float(i*i)/162.0);       // gaussienne spatiale seule (sigma~9 texels)
        for(int s=-1;s<=1;s+=2){
            float d=texture(srcDepth, uv+dir*float(i*s)).r;
            if(d>=1e8) d=hi;                   // bord/fond : pousse vers hi -> ne gonfle pas la silhouette
            d=clamp(d,lo,hi);                  // narrow-range : clamp au lieu de rejeter (pas de trous)
            sum+=d*sw; wsum+=sw;
        }
    }
    outD=sum/wsum;
}
