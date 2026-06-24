# Fluids3D - Simulation de Fluides 3D

![Qt](https://img.shields.io/badge/Qt-6.10.0-green)
![OpenGL](https://img.shields.io/badge/OpenGL-4.3+-blue)
![C++](https://img.shields.io/badge/C++-17-orange)

## Description

Fluids3D est une simulation de fluides en 3D utilisant les équations de Shallow Water (SWE - Shallow Water Equations) implémentée en C++ avec Qt et OpenGL. Le projet permet de simuler en temps réel le comportement de l'eau sur une grille géométrique avec des interactions physiques réalistes.

## Fonctionnalités

- **Simulation physique** : Équations de Shallow Water pour une simulation réaliste des fluides
- **Rendu 3D** : OpenGL avec shaders personnalisés pour un rendu visuel de qualité
- **Interaction** : Caméra navigable pour observer la simulation sous différents angles
- **Obstacles** : Support de sphères pouvant interagir avec le fluide
- **Effets visuels** :
  - Rendu de l'eau avec réflexions et réfractions
  - Skybox pour l'environnement
  - Grille de terrain personnalisable
  - Éclairage solaire

## Architecture du Projet

### Composants Principaux

- **SWEFluid** (`SWEFluid.h/cpp`) : Moteur de simulation des fluides (Shallow Water)
- **GridGeometry** (`GridGeometry.h/cpp`) : Gestion de la grille géométrique du terrain
- **WaterFrameBuffers** (`WaterFrameBuffers.h/cpp`) : Frame buffers pour le rendu de l'eau
- **Sphere** (`sphere.h/cpp`) : Objets sphériques interagissant avec le fluide
- **Camera** (`camera.h/cpp`) : Système de caméra 3D
- **GLWidget** (`glwidget.h/cpp`) : Widget OpenGL principal
- **MainWindow** (`mainwindow.h/cpp`) : Fenêtre principale

### Shaders

`vshader/fshader` (rendu principal), `water_*`, `grid_*`, `sphere_*`, `skybox_*`, `sun_*`, `ray_*`.

## Prérequis

- **Qt 6.10.0+** (Core, GUI, OpenGL, OpenGL Widgets)
- **MinGW 13.1.0**
- **OpenGL 4.3+** (requis pour les compute shaders — voir note plateforme)

## Compilation

**Qt Creator :** ouvrir `fluid3D.pro`, kit "Desktop Qt 6.10.0 MinGW 64-bit", Ctrl+B.

**Ligne de commande :**
```bash
cd C:/projets/Fluids3D-cpp
mkdir build && cd build
C:/qt/6.10.0/mingw_64/bin/qmake.exe ../fluid3D.pro -spec win32-g++ "CONFIG+=debug"
C:/qt/Tools/mingw1310_64/bin/mingw32-make.exe
```

## Problèmes Connus
- `undefined reference to __imp_glDrawBuffer` → `LIBS += -lopengl32` (déjà dans le `.pro`).
- `liblto_plugin.dll not found` → flags déjà ajoutés au `.pro` ; sinon réinstaller MinGW.

---

# Passage des calculs sur GPU (Compute Shaders)

## Choix technique : Compute Shaders OpenGL (pas CUDA)

| Critère | Compute OpenGL (retenu) | CUDA |
|---|---|---|
| Intégration | Même contexte/`.glsl`/`QOpenGLShaderProgram` | Toolkit séparé, interop GL↔CUDA |
| Portabilité | Windows / Linux | NVIDIA uniquement |
| Compilateur | Compatible MinGW | Exige MSVC sous Windows |
| Mémoire | SSBO = VBO → 0 copie possible | Interop `cudaGraphicsGLRegisterBuffer` |

CUDA ne se justifie que pour des grilles énormes (≥ 2048²). On utilise `QOpenGLShader::Compute` + `QOpenGLExtraFunctions`.

**Note plateforme :** Windows/Linux OK ; **macOS plafonné à 4.1 → pas de compute** (garder le repli CPU `m_useGPU=false`).

---

## ÉTAPE 1 — Déplacer les 3 calculs lourds sur GPU (pas-à-pas)

**Objectif :** déplacer UNIQUEMENT `Advect`, `Update_height`, `Update_velocities` sur GPU, sans toucher au rendu.
➡️ **Critère de réussite : l'eau bouge exactement comme avant.**

> ⚠️ Cette étape copie les données CPU↔GPU chaque frame : **pas plus rapide** tout de suite (normal). But = pipeline GPU qui marche et vérifiable. La vitesse vient à l'Étape 2.

### 1.1 — Contexte OpenGL 4.3
`main.cpp` (~l.30) et `sources/glwidget.cpp` (~l.90) :
```cpp
fmt.setVersion(4, 3);                 // au lieu de 3,2 / 4,0
fmt.setProfile(QSurfaceFormat::CoreProfile);
```

### 1.2 — Ajouter les 3 shaders
Créer `advect.comp`, `update_height.comp`, `update_velocities.comp` (code en bas), puis dans `shaders.qrc` :
```xml
<file>advect.comp</file>
<file>update_height.comp</file>
<file>update_velocities.comp</file>
```

### 1.3 — `headers/SWEFluid.h`
En haut :
```cpp
#include <QOpenGLExtraFunctions>
#include <QOpenGLContext>
#include <QDebug>
```
Dans `private:` :
```cpp
    bool m_useGPU = true;          // false => ancien chemin CPU (debug)
    bool m_gpuReady = false;
    QOpenGLShaderProgram* m_advectProg = nullptr;
    QOpenGLShaderProgram* m_heightProg = nullptr;
    QOpenGLShaderProgram* m_velProg    = nullptr;
    GLuint m_hBuf[2] = {0,0};       // hauteur, ping-pong
    GLuint m_vBuf[2] = {0,0};       // vitesse, ping-pong
    int    m_src = 0;
    std::vector<float> m_hCPU;
    std::vector<float> m_vCPU;      // (x,z) -> 2 floats / cellule
    void initCompute();
    void uploadFieldsToGPU();
    void readFieldsFromGPU();
    void shallowWaterStepGPU(float dt);
```

### 1.4 — `sources/SWEFluid.cpp`
Ajouter `#include <cstring>` puis coller :
```cpp
void SWEFluid::initCompute() {
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int N = gridWidth * gridDepth;
    auto makeProg = [](const char* path) {
        auto* p = new QOpenGLShaderProgram();
        if (!p->addShaderFromSourceFile(QOpenGLShader::Compute, path))
            qWarning() << "Compute compile FAIL" << path << p->log();
        if (!p->link()) qWarning() << "Compute link FAIL" << path << p->log();
        return p;
    };
    m_advectProg = makeProg(":/advect.comp");
    m_heightProg = makeProg(":/update_height.comp");
    m_velProg    = makeProg(":/update_velocities.comp");
    m_hCPU.resize(N); m_vCPU.resize(N * 2);
    ef->glGenBuffers(2, m_hBuf); ef->glGenBuffers(2, m_vBuf);
    for (int k = 0; k < 2; ++k) {
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_hBuf[k]);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float),   nullptr, GL_DYNAMIC_DRAW);
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_vBuf[k]);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*2*sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    m_src = 0; m_gpuReady = true;
    qDebug() << "GPU compute pret. Cellules:" << N;
}

void SWEFluid::uploadFieldsToGPU() {
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int N = gridWidth * gridDepth;
    for (int i = 0; i < N; ++i) {
        m_hCPU[i]       = globalGridInfos[i].waterHeight;
        m_vCPU[i*2+0]   = globalGridInfos[i].velocity.x();
        m_vCPU[i*2+1]   = globalGridInfos[i].velocity.y();
    }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_hBuf[m_src]);
    ef->glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, N*sizeof(float), m_hCPU.data());
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_vBuf[m_src]);
    ef->glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, N*2*sizeof(float), m_vCPU.data());
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
}

void SWEFluid::readFieldsFromGPU() {
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int N = gridWidth * gridDepth;
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_hBuf[m_src]);
    void* ph = ef->glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, N*sizeof(float), GL_MAP_READ_BIT);
    if (ph) { memcpy(m_hCPU.data(), ph, N*sizeof(float)); ef->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_vBuf[m_src]);
    void* pv = ef->glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, N*2*sizeof(float), GL_MAP_READ_BIT);
    if (pv) { memcpy(m_vCPU.data(), pv, N*2*sizeof(float)); ef->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    for (int i = 0; i < N; ++i) {
        globalGridInfos[i].waterHeight = m_hCPU[i];
        globalGridInfos[i].velocity    = QVector2D(m_vCPU[i*2+0], m_vCPU[i*2+1]);
    }
}

void SWEFluid::shallowWaterStepGPU(float dt) {
    if (!m_gpuReady) initCompute();
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int gx = (gridWidth+15)/16, gy = (gridDepth+15)/16;
    uploadFieldsToGPU();
    const int dst = 1 - m_src;
    // 1) ADVECT : src -> dst
    m_advectProg->bind();
    m_advectProg->setUniformValue("gridWidth", gridWidth);
    m_advectProg->setUniformValue("gridDepth", gridDepth);
    m_advectProg->setUniformValue("dt", dt);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_hBuf[dst]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_vBuf[dst]);
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    m_src = dst;
    // 2) UPDATE_HEIGHT (sur place)
    m_heightProg->bind();
    m_heightProg->setUniformValue("gridWidth", gridWidth);
    m_heightProg->setUniformValue("gridDepth", gridDepth);
    m_heightProg->setUniformValue("dt", dt);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    // 3) UPDATE_VELOCITIES (sur place)
    m_velProg->bind();
    m_velProg->setUniformValue("gridWidth", gridWidth);
    m_velProg->setUniformValue("gridDepth", gridDepth);
    m_velProg->setUniformValue("gravity", gravity);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    m_velProg->release();
    readFieldsFromGPU();
}
```

### 1.5 — Brancher dans `ShallowWaterStep()` (~l.137)
Remplacer le bloc `tempVertices ... Update_velocities(dt);` par :
```cpp
    if (m_useGPU) {
        shallowWaterStepGPU(dt);
        for (auto& v : globalGridInfos) v.fluidHeight = v.waterHeight + v.groundHeight;
    } else {
        std::vector<VertexData> tempVertices = globalGridInfos;
        Advect(tempVertices, globalGridInfos, dt);
        for (size_t i = 0; i < globalGridInfos.size(); ++i) {
            if (globalGridInfos[i].velocity.x()==0 && globalGridInfos[i].velocity.y()==0)
                tempVertices[i].waterHeight = globalGridInfos[i].waterHeight;
            globalGridInfos[i].velocity    = tempVertices[i].velocity;
            globalGridInfos[i].waterHeight = tempVertices[i].waterHeight;
        }
        Update_height(dt);
        for (auto& v : globalGridInfos) v.fluidHeight = v.waterHeight + v.groundHeight;
        Update_velocities(dt);
    }
```
**Laisser le reste inchangé** (`ApplyCurrent`, positions, `computeNormal`, recopie vers `vertices`).

### 1.6 — Contexte GL courant pendant la simu (CRUCIAL)
`updateSimulation()` (slot QTimer) n'a pas de contexte GL actif → wrap obligatoire :
```cpp
void GLWidget::updateSimulation() {
    if (!swefluid) return;
    makeCurrent();                              // <-- AJOUT
    const float dt = getFluidDeltaTime();
    for (int i = 0; i < m_physicsSubSteps; ++i)
        swefluid->ShallowWaterStep(dt);
    doneCurrent();                              // <-- AJOUT
    time += getShaderDeltaTime();
    m_needsBufferUpload = true;
    update();
}
```

✅ **Test :** l'eau bouge comme avant ; console `GPU compute pret.` ; bascule `m_useGPU` true/false ≈ identique.

### Code des 3 compute shaders

**advect.comp**
```glsl
#version 430
layout(local_size_x=16, local_size_y=16) in;
layout(std430, binding=0) readonly  buffer Hsrc { float hSrc[]; };
layout(std430, binding=1) readonly  buffer Vsrc { vec2  vSrc[]; };
layout(std430, binding=2) writeonly buffer Hdst { float hDst[]; };
layout(std430, binding=3) writeonly buffer Vdst { vec2  vDst[]; };
uniform int gridWidth, gridDepth; uniform float dt;
int idx(int x,int z){ return z*gridWidth+x; }
float interpH(float x,float z){
    int x0=clamp(int(floor(x)),0,gridWidth-1), x1=clamp(x0+1,0,gridWidth-1);
    int z0=clamp(int(floor(z)),0,gridDepth-1), z1=clamp(z0+1,0,gridDepth-1);
    float fx=x-float(x0), fz=z-float(z0);
    float r0=mix(hSrc[z0*gridWidth+x0],hSrc[z0*gridWidth+x1],fx);
    float r1=mix(hSrc[z1*gridWidth+x0],hSrc[z1*gridWidth+x1],fx);
    return mix(r0,r1,fz);
}
vec2 interpV(float x,float z){
    int x0=clamp(int(floor(x)),0,gridWidth-1), x1=clamp(x0+1,0,gridWidth-1);
    int z0=clamp(int(floor(z)),0,gridDepth-1), z1=clamp(z0+1,0,gridDepth-1);
    float fx=x-float(x0), fz=z-float(z0);
    vec2 r0=mix(vSrc[z0*gridWidth+x0],vSrc[z0*gridWidth+x1],fx);
    vec2 r1=mix(vSrc[z1*gridWidth+x0],vSrc[z1*gridWidth+x1],fx);
    return mix(r0,r1,fz);
}
void main(){
    int i=int(gl_GlobalInvocationID.x), j=int(gl_GlobalInvocationID.y);
    if(i>=gridWidth||j>=gridDepth) return;
    int c=idx(i,j);
    if(i<1||i>=gridWidth-1||j<1||j>=gridDepth-1){ hDst[c]=hSrc[c]; vDst[c]=vSrc[c]; return; }
    float x=float(i)-dt*vSrc[c].x, z=float(j)-dt*vSrc[c].y;
    float newH=interpH(x,z); vec2 newV=interpV(x,z);
    if(vSrc[c].x==0.0 && vSrc[c].y==0.0) newH=hSrc[c];
    hDst[c]=newH; vDst[c]=newV;
}
```

**update_height.comp**
```glsl
#version 430
layout(local_size_x=16, local_size_y=16) in;
layout(std430, binding=0) buffer Height   { float h[];   };
layout(std430, binding=1) buffer Velocity { vec2  vel[]; };
uniform int gridWidth, gridDepth; uniform float dt;
int idx(int x,int z){ return z*gridWidth+x; }
void main(){
    int i=int(gl_GlobalInvocationID.x), j=int(gl_GlobalInvocationID.y);
    if(i<1||i>=gridWidth-1||j<1||j>=gridDepth-1) return;
    float dVx=(vel[idx(i+1,j)].x-vel[idx(i-1,j)].x)/2.0;
    float dVz=(vel[idx(i,j+1)].y-vel[idx(i,j-1)].y)/2.0;
    float div=dt*(dVx+dVz);
    int c=idx(i,j); h[c]=h[c]-(h[c]*div);
}
```

**update_velocities.comp**
```glsl
#version 430
layout(local_size_x=16, local_size_y=16) in;
layout(std430, binding=0) buffer Height   { float h[];   };
layout(std430, binding=1) buffer Velocity { vec2  vel[]; };
uniform int gridWidth, gridDepth; uniform float gravity;
int idx(int x,int z){ return z*gridWidth+x; }
void main(){
    int i=int(gl_GlobalInvocationID.x), j=int(gl_GlobalInvocationID.y);
    if(i>=gridWidth||j>=gridDepth) return;
    int left=(i==0)?0:i-1, right=(i==gridWidth-1)?i:i+1;
    int down=(j==0)?0:j-1, up=(j==gridDepth-1)?j:j+1;
    float xGrad=(h[idx(right,j)]-h[idx(left,j)])/2.0;
    float zGrad=(h[idx(i,up)]-h[idx(i,down)])/2.0;
    int c=idx(i,j); vec2 v=vel[c];
    v.x+=gravity*xGrad; v.y+=gravity*zGrad; vel[c]=v;
}
```

---

## ÉTAPE 2 — Zero-copy (gagner en vitesse)

1. Porter `computeNormal` en `normals.comp` (normales en SSBO `vec4`).
2. Le compute écrit directement dans le **buffer dessiné** : SSBO **= VBO** → supprimer upload, readback ET `updateVertexBuffer()`. Simple : simuler+rendre la grille entière, masquer les cellules sèches dans le shader.
3. Garder les données GPU entre les `m_physicsSubSteps`.
4. Barrières : `GL_SHADER_STORAGE_BARRIER_BIT` entre passes ; `GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT` avant de dessiner un SSBO-VBO.
5. `std430` : pas de `vec3` nu (normales en `vec4`).

C'est ici que le gain de vitesse devient réel (surtout en agrandissant la grille).

---

## ÉTAPE 3 (Roadmap) — Vagues déferlantes

D'après Thürey, Müller-Fischer, Schirm, Gross — *Real-time Breaking Waves for Shallow Water Simulations* (2007). Le champ de hauteur 2D ne peut pas représenter une vague qui déferle : on **détecte** les fronts raides, on les suit avec des **lignes**, qui **engendrent des nappes de particules** formant le rouleau, rendu comme un maillage.

### Pré-requis
- Déjà disponible : `waterHeight`=h, `groundHeight`=o, `fluidHeight`=H=h+o, `velocity`=u, Δx=1.
- **Indispensable :** un fond incliné (plage/haut-fond) via `GridGeometry` — sur fond plat rien ne déferle.

### Plan en phases (lignes/particules CPU, détection GPU si besoin)

**A — Détection des fronts (Éq. 4) — DÉTAILLÉE.**
Cellule candidate si `|∇H| > tH` ET `∇H·u < 0` (le 2ᵉ test enlève l'arrière de la vague).
Seuil `tH = pH·g·dt/Δx`, avec `pH = 1/4`, `g = 9.81`, `Δx = 1`. On calcule ∇H (gradient de
`fluidHeight`) par différences centrées. 4 petites modifs :

**(1) `headers/SWEFluid.h`** — ajouter un champ à la fin de `VertexData` (n'affecte pas les offsets existants) :
```cpp
struct VertexData {
    // ... champs existants ...
    float adjacentheight;
    float isWaveFront = 0.0f;   // <-- AJOUT : 1.0 si front de vague detecte
};
```
Et dans `private:` de la classe :
```cpp
    float m_waveFrontPH = 0.25f;     // pH de l'article (augmenter si trop de cellules s'allument)
    int detectWaveFronts(float dt);  // renvoie le nb de cellules candidates
```

**(2) `sources/SWEFluid.cpp`** — la fonction (ajouter `#include <cmath>` si besoin) :
```cpp
int SWEFluid::detectWaveFronts(float dt) {
    const float g  = std::abs(gravity);          // 9.81 (gravity est stocke negatif)
    const float dx = 1.0f;                        // espacement de grille
    const float tH = m_waveFrontPH * g * dt / dx; // seuil de raideur

    for (auto& c : globalGridInfos) c.isWaveFront = 0.0f;

    int count = 0;
    for (int j = 1; j < gridDepth - 1; ++j) {
        for (int i = 1; i < gridWidth - 1; ++i) {
            const int c = idx(i, j);
            // gradient de H = fluidHeight, differences centrees
            const float gHx = (globalGridInfos[idx(i+1,j)].fluidHeight
                             -  globalGridInfos[idx(i-1,j)].fluidHeight) * 0.5f / dx;
            const float gHz = (globalGridInfos[idx(i,j+1)].fluidHeight
                             -  globalGridInfos[idx(i,j-1)].fluidHeight) * 0.5f / dx;
            const float mag = std::sqrt(gHx*gHx + gHz*gHz);

            const QVector2D u = globalGridInfos[c].velocity;
            const float dotGU = gHx * u.x() + gHz * u.y();

            if (mag > tH && dotGU < 0.0f) {       // Eq. (4)
                globalGridInfos[c].isWaveFront = 1.0f;
                ++count;
            }
        }
    }
    return count;
}
```
Appel : dans `ShallowWaterStep()`, **juste avant la boucle de recopie vers `vertices`** (après `computeNormal()`) :
```cpp
    int nWave = detectWaveFronts(dt);
    qDebug() << "Fronts detectes:" << nWave;
    // ... puis la boucle existante "for (int z = 0; ...)" qui copie vers vertices ...
```
La recopie `vertices[vi] = globalGridInfos[idx(x,z)]` propage automatiquement `isWaveFront`.

**(3) `sources/SWEFluid.cpp`, `drawGridGeometry()`** — exposer l'attribut au rendu :
```cpp
    bindAttr("isWaveFront", 1, offsetof(VertexData, isWaveFront));
```

**(4) Shaders.** `vshader.glsl` :
```glsl
in float isWaveFront;        // a cote des autres "in"
out float f_isWaveFront;     // a cote des autres "out"
// dans main() :
f_isWaveFront = isWaveFront;
```
`fshader.glsl` :
```glsl
in float f_isWaveFront;      // a cote des autres "in"
// tout a la fin de main(), apres le calcul de fragColor :
if (f_isWaveFront > 0.5)
    fragColor.rgb = mix(fragColor.rgb, vec3(1.0, 0.1, 0.1), 0.7); // rouge = front detecte
```

✅ **Test :** lance une vague (`CreateInitialWave`). Le front raide doit s'allumer en rouge et
suivre la vague ; la console affiche le nombre de cellules. Trop de rouge → augmente `m_waveFrontPH`
(0.4–0.6) ; pas assez → diminue-le.

> ⚠️ Dans ce projet, la grille de simulation (`globalGridInfos`) a `groundHeight = 0` partout :
> `fluidHeight == waterHeight`. La détection marche donc dès maintenant avec les vagues injectées
> (elles créent des fronts raides), mais pour un **déferlement réaliste par bas-fond**, il faudra
> mettre la topographie (`grid->getHeightAtPosition(x,z)`) dans `groundHeight` de la grille de simu
> à l'initialisation, pour que `H` reflète la bathymétrie.

**B — Lignes de vague.** Flood fill des candidats, puis suivi de la tangente `t=(g2,-g1)` pour des polylignes espacées de ~Δx ; rééchantillonner (insérer si >2Δx, fusionner si <Δx/2).

**C — Nappes de particules.** À intervalles `tg`, émettre une rangée de particules connectées le long de chaque ligne → quads = surface. Vitesse (Éq. 9) : `us = (1 + pv*g*(H-Hi))*ul` (plus rapide en crête). Intégration Euler + gravité.

**D — Rendu du rouleau.** Particules = sommets ; surface dupliquée décalée de `pm*n` pour l'épaisseur ; UV = (durée de vie, position sur la ligne) pour mélanger une texture d'écume en crête. Nouveau `wave_vshader/fshader`.

**E — Couplage retour SWE.** À l'impact : `H(x) -= pm`, redistribuer `pm/8` aux 8 voisins, émettre écume/éclaboussures.

**F (bonus) — Corps rigides (Section 7, utilise les sphères).** Stocker un volume déplacé `b(x)` ; propager `Δb` : `h(x') += α*Δb/4` (conserve le volume, `0<α<1`) ; force retour `F = h*b*u + g*Δx*Δy*b*ρ`.

### Branchement
Dans `ShallowWaterStep()`, après la SWE + `ApplyCurrent` : `detectWaveFronts()` → `buildWaveLines()` → `updateWavePatches(dt)`. Rendu des nappes dans `paintGL()` après l'eau. Seule la détection (A) gagne à passer en compute ; lignes/particules restent CPU (l'article tournait mono-thread CPU à 40–75 FPS sur ~160–200k cellules).

---

## Licence

Projet académique - Utilisation libre pour l'apprentissage et la recherche.
