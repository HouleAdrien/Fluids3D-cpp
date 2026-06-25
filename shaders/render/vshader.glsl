#version 150

in vec4 vertex;          // The original vertex position
in vec3 normal;          // The normal at the vertex
in vec2 texCoord;

in float waterHeight;    // Height of the water at the vertex, from your fluid motion computation
in float groundHeight;
in float adjacentheight;
in float isWaveFront;    // U5/Phase3 : 1.0 si front de vague detecte
in vec2 velocity;        // Velocity of the water at this vertex

out vec3 v_position;     // Passed to the fragment shader: position of the vertex
out vec3 v_normal;       // Passed to the fragment shader: normal of the vertex after applying wave effect
out float f_waterHeight; // Passed to the fragment shader: height of the water
out float f_groundHeight;
out vec4 clipSpace;
out vec2 f_texCoord;
out vec3 toCameraVector;
out float f_adjacentheight;
out float f_isWaveFront;  // U5/Phase3
out vec2 f_velocity;     // Pass velocity to fragment shader
out vec2 f_cellUV;       // R2: stable per-cell [0,1] coord (NOT morph-displaced) for foam UVs

uniform vec3 cameraPos;
uniform mat4 mvp_matrix;     // Model-View-Projection matrix
uniform mat3 normal_matrix;  // Normal matrix for transforming normals
uniform mat4 model_matrix;
uniform float waterBase;     // niveau au repos (BaseWaterHeight) — partage avec le fshader
uniform float cellsPerMetre; // = 1/metresPerCell : convertit le deplacement horizontal du morph (metres)
                             // en unites de grille (x,z sont en cellules). 1.0 quand 1 cellule = 1 m.
const float tiling = 10.0;

// Phase 4A/4B (docs/REALISM_PLAN.md) : la SWE est un champ de hauteur mono-valeur -> il ne peut
// pas deferler tout seul. On fabrique le DEFERLEMENT en deformant la surface SWE elle-meme (au lieu
// d'un 2e maillage "rideau" pose dessus, qui faisait moche). Chaque sommet est pousse dans le sens
// du courant proportionnellement a sa hauteur de crete : les cretes (hautes/rapides) depassent le
// creux devant -> la face avant se redresse, et la ou ca DEFERLE (ecume f_isWaveFront) on pousse
// bien plus fort + on souleve la levre -> la crete bascule par-dessus le creux = une vraie lame.
// L'ecume (champ de mousse) recouvre cette crete deformee -> whitewater. La houle au large, peu
// ecumeuse, ne fait que s'affuter. ponytail: gains code en dur, a promouvoir en FLUIDS_* au besoin.
// La surface SWE est maintenant LISSEE au rendu (scatter.comp) -> on peut pousser fort pour
// fabriquer un vrai surplomb (barrel) sans dents de scie. waterHeight/velocity recus ici sont deja
// lisses. On borne quand meme le deplacement pour eviter l'auto-intersection extreme.
// La SWE est mono-valeur (un seul y par x,z) -> elle ne peut pas se replier. On FABRIQUE le rouleau en
// projetant la crete le long d'un ARC dont l'angle theta tourne avec l'intensite du brisant :
//   houle au large      -> simple affutage avant (chop), pas d'arc ;
//   debut de deferlement -> theta ~ vertical : la levre MONTE et s'avance (startbreak) ;
//   plein rouleau        -> theta passe 90deg : la levre est jetee EN AVANT par-dessus la face (middlebreak) ;
//   effondrement (barrel)-> theta > 90deg : la pointe REDESCEND -> le tube se referme = creux (collapse).
// La longueur du jet croit avec la hauteur de crete et est concentree sur le HAUT (steep) -> seul le
// sommet depasse la face d'en dessous = surplomb + creux. Quand la vague redevient petite, l'arc se
// reduit tout seul -> elle redevient une houle plus petite. ponytail: consts en dur, promouvoir en
// FLUIDS_*/sliders si tu veux tuner la forme du barrel a chaud.
const float crestSkew = 0.8;   // affutage avant de toute crete (chop houle), cellules / m de crete
const float maxFold   = 4.0;   // borne du chop horizontal (cellules)
const float curlStart = 0.4;   // hauteur de crete (m) ou l'arc du brisant commence (Phase 1: gate abaisse au
const float curlBand  = 1.2;   //   scale reel des brisants ~1-2 m, valide hors-ligne via debug/morph_xsection.py)
const float curlMax   = 2.0;   // angle max ajoute (rad) : 0.4+2.0=2.4rad~137deg -> levre jetee en avant puis plonge
                               //   (2.4 surenroulait la levre en spirale fermee ; 2.0 = tube ouvert lisible)
const float throwGain = 3.0;   // longueur du jet par m de crete (cellules avant / m vertical)
const float maxThrow  = 8.0;   // borne de la longueur du jet

void main() {
    v_position = vertex.xyz ;

    float surf  = waterHeight + groundHeight - waterBase;   // surface au-dessus du niveau de repos
    float crest = max(surf, 0.0);                           // seules les cretes se deforment, pas les creux
    float spd   = length(velocity);
    vec2  dir   = spd > 1e-3 ? velocity / spd : vec2(0.0);  // sens de propagation (vers la cote)
    // The barrel must form COHERENTLY (neighbouring vertices thrown by similar amounts) or the mesh
    // tears into slats/shards. So gate the throw by SMOOTH quantities only: crest height (smoothed
    // field) + a SHOALING gate from the still-water DEPTH (smooth bathymetry), NOT the noisy per-cell
    // break flag isWaveFront (which flips 0/1 between cells -> venetian-blind slats). Waves barrel in
    // shallow water, so this localises the curl to the surf zone; R5's tall antinodes keep it discrete.
    float stillDepth = waterBase - groundHeight;                       // rest depth (m), smooth
    float shoalGate  = 1.0 - smoothstep(2.0, 8.0, stillDepth);         // 1 in the shallow surf .. 0 offshore

    // Tout le morph est calcule en METRES puis la composante HORIZONTALE est convertie en cellules
    // (x,z de v_position sont des indices de cellule) -> le rouleau garde la meme taille physique quelle
    // que soit la resolution de la grille (cellsPerMetre=1/metresPerCell).
    // Arc du brisant, concentre sur le HAUT de la vague (steep) et gate par le deferlement (fw).
    // theta tourne de ~vertical -> avant -> plongeant ; L est la longueur du jet (nulle hors levre).
    float steep = smoothstep(curlStart, curlStart + curlBand, crest);  // 0 sous la levre .. 1 a la crete
    float theta = 0.4 + curlMax * steep;                               // rad : monte -> bascule -> plonge
    float L     = min(throwGain * crest, maxThrow) * steep * shoalGate; // smooth throw -> coherent fold, no slats
    float chopM = min(crestSkew * crest, maxFold);                     // affutage avant (houle), metres
    float horizM= chopM + sin(theta) * L;                              // deplacement AVANT total (metres)
    float vertM = cos(theta) * L;                                      // deplacement VERTICAL (metres) : + monte, - plonge
    vec3  disp  = vec3(dir.x, 0.0, dir.y) * (horizM * cellsPerMetre)   // horizontal -> cellules
                + vec3(0.0, vertM, 0.0);                               // vertical reste en metres (y)

    vec3  skewed = v_position + disp;

    vec4 worldPos= model_matrix* vec4(skewed, 1.0);

    clipSpace= mvp_matrix * vec4(skewed, 1.0);

    gl_Position = clipSpace;
    v_position =worldPos.xyz;
    v_normal = normalize(normal_matrix * normal);

    f_waterHeight = waterHeight;

    f_groundHeight = groundHeight;
    f_texCoord = vec2(vertex.x/2.0 +0.5,vertex.y/2.0+0.5)*tiling;

    toCameraVector = cameraPos - worldPos.xyz;
    f_adjacentheight=adjacentheight;
    f_isWaveFront = isWaveFront;
    f_velocity = velocity;
    f_cellUV = texCoord;     // R2: stable cell coord -> foam stops crawling/blocking with the morph throw
}
