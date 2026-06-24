# Plan réalisme — Mode B volumétrique (FLIP) + couplage SWE + rendu + archi

But : faire que le Mode B ressemble à de **vraies vagues côtières** (et non à un blob qui bouge),
tuer les **« bulles » au rendu rapproché**, mutualiser ce qui peut l'être avec la SWE, et
restructurer le projet pour la lisibilité.

Ce document est ordonné par **retour sur effort** : la Partie 1 (rendu) donne le plus gros gain
visuel immédiat ; la Partie 2 (solveur) rend le mouvement crédible ; la Partie 3 (côtier/SWE)
donne l'âme « vague » ; la Partie 4 situe SPH/Lague ; la Partie 5 nettoie l'archi ; la Partie 6
est la feuille de route phasée.

> Réfs principales : van der Laan-Green-Sainz 2009 (curvature flow), Green/NVIDIA GDC 2010,
> Truong & Yuksel 2018 (narrow-range filter), Yu & Turk 2013 (anisotropic kernels), Zhu & Bridson
> 2005 (FLIP), Jiang et al. 2015 (APIC), Ferstl et al. 2016 (narrow-band FLIP), Bridson
> *Fluid Simulation for Computer Graphics* (PCG/MIC), Chentanez & Müller 2011 (tall cell),
> Thürey et al. 2007 (breaking waves SWE), Ihmsen et al. 2012 (spray/foam/bubbles), Macklin &
> Müller 2013 (PBF), Müller et al. 2003 (SPH), Clavet et al. 2005 (near-pressure / double density),
> Sebastian Lague *Coding Adventure: Simulating Fluids* + repo `SebLague/Fluid-Sim`.

---

## 0. Diagnostic de l'existant (au niveau du code)

### 0.1 Solveur FLIP (`sources/TallCellFlip.cpp`, `flip_*.comp`)
Pipeline/pas : P2G (`flip_p2g.comp`, atomicAdd point-fixe) → normalize → divergence
(`flip_divergence.comp`, + contrôle de volume densité) → pression **RB-Gauss-Seidel ~40 balayages**
(`flip_jacobi.comp`) → soustraction gradient → G2P (`flip_g2p.comp`, mix PIC/FLIP **flipness 0.95**,
gravité explicite particule, collisions bathy).

Faiblesses concrètes qui font « ça ne ressemble pas à du fluide » :
1. **Pas d'extrapolation de vitesse dans l'air.** Dans `flip_g2p` les `sampU/V/W` ne moyennent que
   les faces de poids non nul ; juste au-dessus de la surface (la zone la plus VISIBLE) la vitesse
   grille est nulle/garbage → advection fausse, jitter, particules qui « collent ». C'est le défaut
   n°1 de crédibilité.
2. **FLIP flipness 0.95** = quasi full-FLIP → **bruit** caractéristique (les particules gardent leur
   bruit haute fréquence). Aucun amortissement type APIC → surface qui grésille.
3. **Pression sous-convergée.** RB-GS 40 balayages sur ~64×11×64 ne résout pas le Poisson →
   **divergence résiduelle** → volume qui pompe/tremble, incompressibilité approximative.
4. **Surface libre « marche d'escalier ».** Air = `p=0` au centre de cellule (Dirichlet fantôme),
   pas de **ghost-fluid** (Enright/Gibou) → la pression de surface est décalée d'½ cellule → vagues
   molles, pas de tension de crête.
5. **Contrôle de volume = rustine.** `divg -= volStiff*max(dens-1,0)` (terme source de divergence sur
   sur-densité) compense l'absence de reseeding mais introduit une dilatation artificielle.
6. **Pas de reseeding / maintien de densité** → dérive de densité, trous, agglutination → couverture
   « blobby » et volume qui fond.
7. **Résolution basse + uniforme.** Depuis le passage « couvre toute la grille », `h≈3.125 m`,
   dalle 64×11×64. Le détail de surface est plafonné par la taille de cellule ; pas de tall cells
   pour le bulk profond (gaspillage en profondeur, sous-résolution en surface).
8. **Gravité sur la particule** (ok) mais combinée au point 1 → particules d'air balistiques bruitées.

### 0.2 Rendu SSFR (`flip_*` glsl, `TallCellFlip::render`)
Demi-résolution : depth point-sprites (sphères) → **bilatéral séparable** (`flip_depth_blur_fshader`)
→ thickness additive → normales par différences finies + Fresnel + skybox + écume (thickness).

Pourquoi « bulles pas belles » de près :
1. **Rayon de splat énorme** : `radius = 0.9*h ≈ 2.8 m`. Grosses sphères + particules clairsemées
   (sim coarse) → chou-fleur de métaballes.
2. **Bilatéral ≠ lissage de surface.** Le bilatéral préserve les silhouettes (bien) mais **ne lisse
   pas la courbure interne** : les bosses sphère-par-sphère survivent. Le fix moderne (narrow-range
   filter / curvature flow) n'est pas là.
3. **Demi-résolution** upscalée → escaliers + normales facettées de près.
4. **Normales par différences finies sur depth demi-res** → bruitées, accentuent les bosses.
5. **Pas de réfraction de la scène** derrière l'eau (juste un dégradé), Beer-Lambert approximatif,
   écume binaire. → lecture « plastique ».

### 0.3 Couplage SWE→FLIP (`TallCellFlip::step` + `flip_g2p`)
Wavemaker bord-mer : échantillonne (vitesse onshore, surface Y) SWE par colonne → mélange la vitesse
horizontale des particules de la bande d'entrée + lift vertical vers la surface incidente. Correct
comme générateur, mais **mono-directionnel et purement cinématique** (pas de profil de houle, pas de
zone de relaxation, pas de continuité de flux). La SWE et le FLIP ne partagent **aucune** équation.

### 0.4 Structure du projet
- **~30 shaders en vrac à la racine** (`.comp` SWE, `flip_*.comp/.glsl`, render `.glsl`).
- `glwidget.cpp` = **god-object** (init GL, rendu scène, eau, sphères physiques, capture, input,
  orchestration sim A et B). `SWEFluid.cpp` très gros.
- Pas de couche d'abstraction GPU (création buffer/programme dupliquée entre SWE et FLIP).
- Fichiers `plan*.md`, `PROMPT_*.md`, `.capture_*` qui encombrent la racine.

---

## 1. RENDU — tuer les bulles (gain visuel max, effort moyen)

Ordre d'implémentation (chaque étape est visible isolément) :

### 1.1 Réduire le rayon de splat + densité de surface (quick win)
- `radius ≈ 0.5–0.6·spacing` au lieu de `0.9·h`. Le **spacing** des particules = `h / ppc^{1/3}`.
  Avec ppc=4 → spacing≈0.63·h, donc `radius≈0.35·h`. Les splats restent jointifs grâce au lissage
  (1.2/1.3) au lieu de se chevaucher en gros blobs.
- Monter `ppc` à 8 dans la zone de surface (cf. reseeding 2.4) pour densifier la lame.

### 1.2 Remplacer le bilatéral par un **Narrow-Range Filter** (Truong & Yuksel 2018) — LE fix
C'est l'algo conçu exactement contre le « blobby ». Principe : filtre séparable sur la depth en
espace écran, mais la **fenêtre de gamme est dynamique et asymétrique** autour de la profondeur du
pixel — bornée par `[d−μ·r, d+ (low/high clamp)]` — ce qui lisse l'intérieur de la surface **sans**
arrondir les silhouettes ni « gonfler » les bords (le défaut du gaussien/bilatéral). Particules
individuelles → surface lisse, contours nets.
- Pseudocode (passe séparable H puis V) : pour chaque échantillon voisin, **clamp** sa profondeur
  dans une plage étroite autour du centre (`clampLow = d − thresholdRatio·worldRadius`,
  `clampHigh = d + thresholdRatio·worldRadius`), pondération gaussienne spatiale uniquement ; si
  l'échantillon sort de la plage, on le **remplace par le clamp** (pas de réjection → pas de trous).
- Paramètres typiques : rayon de filtre 5–10 px (pleine res), `thresholdRatio` ~ 1·rayon-monde.
- **Alternative/complément : Curvature Flow** (van der Laan 2009) : itérer `∂z/∂t = ∇·(∇z/|...|)`
  (déplacer la depth selon la courbure moyenne H en espace écran). 30–60 itérations, très lisse,
  mais plus cher et peut « ramollir » crêtes ; le narrow-range donne le meilleur ratio qualité/coût.

### 1.3 Passer en **pleine résolution** (ou upsample guidé par depth)
Le demi-res est la 2ᵉ cause des escaliers/bulles de près. Deux options :
- (a) Rendre depth+thickness en **pleine résolution** (coût fillrate ×4, mais le narrow-range coûte
  moins que le curvature flow ; à mesurer).
- (b) Garder demi-res mais **upsampler la depth en joint-bilateral** (poids guidé par la depth
  pleine-res des sprites) avant les normales. Compromis si la perf coince.

### 1.4 Normales depuis la depth lissée, robustes
Recalculer N depuis la depth APRÈS narrow-range, en espace œil, avec le schéma min-écart déjà
présent (bon). En pleine res les normales deviennent propres → fini les facettes.

### 1.5 Shading physique : Beer-Lambert + réfraction + Fresnel + écume
- **Absorption Beer-Lambert** sur la thickness : `T = exp(-σ·thickness)` par canal (σ_r>σ_g>σ_b →
  bleu-vert profond), `couleur_eau = mix(couleurDiffuse, T·sceneDerrière, ...)`. Remplace le dégradé
  shallow/deep actuel par de l'absorption réaliste.
- **Réfraction de la scène** : échantillonner la couleur de la scène (déjà rendue dans le FBO cible)
  à `uv + N.xy·k/depth` → l'eau laisse voir le fond déformé. (Réutiliser le pattern reflection/
  refraction FBO déjà présent côté SWE planaire, cf. `WaterFrameBuffers`.)
- **Fresnel Schlick** (déjà là) entre réfraction et réflexion skybox.
- **Écume** : pas seulement par thickness fine ; piloter par (a) courbure de surface (crêtes), (b)
  champ d'écume advecté (cf. 3.5). Rendu additif doux, pas binaire.

### 1.6 (Optionnel, qualité max) splatting anisotrope — Yu & Turk 2013
Pour réduire le blobby À LA SOURCE : déformer chaque splat en **ellipsoïde** aligné sur la
distribution locale des voisins (PCA de la position des voisins → matrice G). Surface beaucoup plus
plane là où l'eau est calme, garde le détail aux crêtes. Plus cher (voisinage par particule) — à
réserver si narrow-range ne suffit pas.

**Priorité rendu :** 1.2 (narrow-range) > 1.1 (rayon/densité) > 1.3 (pleine res) > 1.5 (Beer-Lambert
+ réfraction) > 1.4 > 1.6.

---

## 2. SOLVEUR — que ça se comporte comme un fluide (gain crédibilité, effort élevé)

### 2.1 Extrapolation de vitesse dans l'air (fix n°1, peu cher)
Après la projection, propager la vitesse des faces fluides vers les faces d'air voisines (quelques
balayages de « fast sweep » / propagation par voisinage), pour que `sampU/V/W` en G2P aient une
vitesse valide juste au-dessus de la surface. Supprime le jitter et le collage de surface. Un nouveau
petit compute `flip_extrapolate.comp` (3–5 balayages) suffit.

### 2.2 Passer de FLIP 0.95 à **APIC** (Jiang et al. 2015)
APIC remplace le transfert PIC/FLIP par un transfert **affine** : chaque particule porte une matrice
`C` (gradient local de vitesse) en plus de `v`. P2G/G2P deviennent
`v_face = Σ w (v_p + C_p·(x_face − x_p))`. Avantages : **pas de bruit** (contrairement au FLIP) tout
en **conservant l'énergie/le moment angulaire** (contrairement au PIC qui dissipe). C'est le standard
moderne pour « ça a l'air d'un fluide ». Coût : stocker `C` (mat3) par particule, modifier P2G et G2P.
- Fallback bon marché si APIC trop lourd : baisser flipness à ~0.95→**0.97 PIC-blend** non — au
  contraire, **réduire** vers 0.9 et ajouter un léger amortissement ; mais APIC est le vrai correctif.

### 2.3 Mieux résoudre la pression
RB-GS 40 ne converge pas. Options par effort croissant :
- (a) **Plus de balayages + sur-relaxation (SOR)** : facteur ω≈1.7 sur le RB-GS → convergence ~2-3×.
  Quasi gratuit (1 ligne dans `flip_jacobi.comp`).
- (b) **MIC(0)-PCG** (Bridson) — gradient conjugué préconditionné, le standard CPU ; sur GPU c'est
  plus de plomberie (réductions). 
- (c) **Multigrid GPU** (V-cycle) — le plus rapide pour gros domaines, le plus de travail.
- Recommandation : (a) tout de suite ; viser (c) si on monte en résolution.
- **Free-surface correct** : ajouter le **ghost-fluid** (pression de surface interpolée selon la
  fraction de remplissage de la cellule d'air) → crêtes plus nettes, tension de surface implicite.

### 2.4 Reseeding / maintien de densité (Narrow-Band FLIP, Ferstl 2016)
- Compter les particules/cellule (déjà fait : `pcount`). **Réinjecter** dans les cellules fluides
  sous-peuplées (<ppc/2), **supprimer** les sur-peuplées (>2·ppc). Supprime trous, agglutination et
  dérive de volume → couverture stable.
- **Narrow-band** : ne garder une bande FLIP que près de la surface (±2-3 cellules), remplir le bulk
  profond par une vitesse de grille pure (Eulérien) → moins de particules, surface aussi détaillée.
  Synergique avec les **tall cells** (2.6).

### 2.5 Conditions aux limites propres
- Solides : Neumann `∂p/∂n=0` (déjà), mais ajouter **separating BC** (l'eau peut décoller du fond,
  pas y être aspirée) et frottement bathy paramétrable.
- Surface : `p=0` via ghost-fluid (cf. 2.3).

### 2.6 Tall cells pour le bulk profond (Chentanez & Müller 2011)
Au lieu d'une grille uniforme `ny` cellules, **1 colonne = quelques cellules régulières en surface +
1 grosse « tall cell » pour toute la colonne d'eau profonde**. Permet une **surface haute résolution
à coût mémoire/temps faible** (l'essentiel du réalisme est dans les ~3 m supérieurs). C'est
exactement le nom de la classe (`TallCellFlip`) — la promesse n'est pas encore tenue.

### 2.7 (Côtier) tension de surface & viscosité légères
Tension de surface (force ∝ courbure) aide les lèvres/filaments de déferlement ; une viscosité
faible calme le grésillement. Optionnels, après APIC.

**Priorité solveur :** 2.1 (extrapolation) > 2.3a (SOR) > 2.4 (reseeding) > 2.2 (APIC) >
2.3-ghost > 2.6 (tall cells) > 2.5 > 2.7.

---

## 3. VAGUES CÔTIÈRES & MUTUALISATION AVEC LA SWE (l'âme « vague »)

### 3.1 Ce qui peut être PARTAGÉ entre SWE et 3D
La SWE est la version **moyennée sur la profondeur** des équations de Navier-Stokes à surface libre
sous hypothèse **hydrostatique** (`∂p/∂z = -ρg` → `p = ρg(η−z)`). On peut donc partager :
- **Conservation de masse/quantité de mouvement** : même bilan ; la SWE donne `(η, ū)` (hauteur,
  vitesse moyenne).
- **Pression hydrostatique comme ESTIMATION INITIALE** du solveur 3D : initialiser `p = ρg(η−z)`
  dans la dalle avant le PCG → convergence bien plus rapide (le 3D ne corrige que la partie
  non-hydrostatique). Mutualisation directe et gratuite.
- **Profil de vitesse 3D depuis la SWE** : reconstruire un profil vertical depuis `ū` via la théorie
  linéaire (Airy) : en eau peu profonde, `u(z) ≈ ū` (quasi uniforme), `w(z) ≈ ū·(z−b)/(η−b)·∂η/∂x`.
  → injecter un champ 3D **physique** au bord, pas un simple « pousse onshore ».
- **Continuité du flux** au raccord : imposer `∫ u(z) dz = ū·H` à l'interface SWE↔FLIP.

### 3.2 Architecture hybride recommandée : SWE au large, FLIP près du bord
- **SWE partout** (déjà le cas, pas cher, propage la houle, le shoaling, la réfraction).
- **FLIP seulement dans la zone de déferlement** (la frange côtière où H/d franchit le seuil), placé
  automatiquement sur le trait de côte (le placement avait été retiré ; à refaire DANS la grille).
- **Zone de relaxation / wavemaker** (best practice houle, cf. relaxation zones type OpenFOAM
  waves2Foam) : sur une bande, mélanger progressivement la solution 3D vers la cible SWE
  `φ = (1−α)·φ_3D + α·φ_SWE`, α de 1 (bord) à 0 (intérieur). Remplace le wavemaker cinématique
  actuel → houle entrante propre, pas de réflexion parasite au bord.

### 3.3 Physique des vagues à reproduire
- **Shoaling (loi de Green)** : l'amplitude croît quand la profondeur diminue,
  `H ∝ d^{-1/4}` (eau peu profonde). La SWE le fait déjà partiellement ; s'assurer que le FLIP en
  hérite via le wavemaker.
- **Déferlement** : seuil **depth-limited** `H/d ≈ 0.78` (McCowan) — déjà utilisé côté SWE
  (`breakDepthRatio`). **Type de déferlement** via le **nombre d'Iribarren**
  `ξ = tanβ / √(H/L₀)` : ξ<0.5 spilling (déversant), 0.5–3.3 **plunging (rouleau/barrel)**, >3.3
  surging. → pour un vrai barrel, calibrer la **pente de plage** et la cambrure pour viser ξ∈[0.5,3].
- **Dispersion (Boussinesq)** : la SWE pure est non-dispersive (toutes les longueurs d'onde vont à
  `√(gd)`) → fronts trop raides. Un terme **Boussinesq** (correction dispersive `∝ ∂³η`) donne des
  trains d'ondes réalistes avant déferlement. Amélioration côté SWE, bénéficie au FLIP en aval.

### 3.4 Le déferlement plongeant (barrel) en 3D
C'est ce que le FLIP doit apporter (la SWE ne peut pas overturner). Conditions : assez de résolution
verticale en crête (tall cells aident), APIC (la crête garde son énergie/forme), extrapolation (la
lèvre projetée retombe correctement). La crête se retourne → tube → impact → splash.

### 3.5 Écume / embruns / bulles (Ihmsen et al. 2012)
Système de **particules diffuses** généré là où l'énergie de surface est forte :
- **Critère de génération** par particule : combiner **nombre de Weber** (We = ρ·v²·l/σ, énergie
  cinétique vs tension de surface), **courbure de crête** et **vitesse relative** → si dépassent des
  seuils, émettre N particules diffuses.
- **Classer** chaque particule diffuse par sa densité locale : **spray** (peu de voisins, balistique
  + gravité), **foam** (en surface, advecté avec le fluide, durée de vie), **bubbles** (immergées,
  remontent). 
- **Rendu** : spray/foam en point-sprites additifs (un début existe côté rouleau SWE :
  `spray-and-roller-draworder`), bubbles via thickness.

### 3.6 Calibration physique côtière (unités SI)
Fixer une scène réaliste : profondeur au large 5–15 m, **période** T=6–10 s, longueur d'onde
`L₀ = gT²/2π` (≈56 m pour T=6 s), **pente de plage** 1:20→1:50, amplitude 0.5–2 m. En déduire dt
(CFL `dt < h/√(gd)` + CFL advection), substeps, et le seuil de déferlement. La mémoire
`velocity-scale-and-clamp` documente déjà la mise à l'échelle physique de la SWE — l'étendre au FLIP.

**Priorité côtier :** 3.1 (pression hydrostatique init — gratuit) > 3.2 (relaxation zone + FLIP
nearshore) > 3.5 (écume Ihmsen) > 3.3-Iribarren (calibration barrel) > 3.4 > 3.3-Boussinesq.

---

## 4. SPH / Sebastian Lague — quoi emprunter, quoi pas

**Son approche** (*Coding Adventure: Simulating Fluids*, repo `SebLague/Fluid-Sim`, Unity compute) :
SPH avec **double densité / near-pressure** (technique de **Clavet et al. 2005**) — en plus de la
densité/pression classiques, une **near-density** avec un kernel plus piqué génère une **near-pressure
toujours répulsive** qui empêche l'agglutination (le « clumping » qui rendrait le SPH grumeleux).
Kernels de lissage type Müller (poly6 densité, spiky gradient pression, laplacien viscosité), rayon
de lissage h, **spatial hashing GPU** (grille uniforme + tri des particules par cellule pour le
voisinage en O(1)), viscosité, intégration prédiction-relaxation, collisions de bornes simples,
rendu screen-space/raymarché.

**Directement réutilisable ici :**
- La **near-pressure (Clavet)** comme anti-agglutination — applicable même en FLIP/APIC pour densifier
  joliment la surface (alternative propre au « volStiff » rustine actuel).
- Le **spatial hashing GPU** (tri par cellule) — utile pour le reseeding (2.4), les voisinages du
  splatting anisotrope (1.6) et un éventuel système d'écume (3.5).
- Ses **patterns de compute shaders** (dispatch, buffers, tri bitonique) — bonnes références d'implé.

**À NE PAS copier tel quel :**
- **SPH pur pour de l'océan côtier à grande échelle** : SPH est faiblement incompressible (équation
  d'état raide → petits pas de temps) et coûteux pour de grands volumes calmes. Le **FLIP/APIC +
  grille** (ce qu'on a) est mieux adapté à une lame d'eau étendue + déferlement localisé. 
- Garder donc **FLIP→APIC** comme cœur, et n'emprunter au SPH/Lague que les **briques** ci-dessus.
  (Pivoter tout en SPH/PBF — Macklin & Müller 2013 — serait un autre projet, pas une amélioration.)

---

## 5. Restructuration du projet (lisibilité)

### 5.1 Arborescence des shaders (le plus gros désordre)
Déplacer les ~30 shaders racine vers une hiérarchie ; mettre à jour `shaders.qrc` (les chemins `:/`
changent → adapter les `makeCompute(":/...")`). Proposition :
```
shaders/
  common/        glsl partagés (helpers)
  swe/           advect, update_height, update_velocities, scatter, normals,
                 wavemaker, break_dissipate, advect_maccormack
  flip/          flip_*.comp + flip_*.glsl
  render/        vshader/fshader, grid_*, sphere_*, sun_*, skybox_*, ray_*, wave_roller_*
```

### 5.2 Casser le god-object `glwidget`
Extraire des responsabilités (chacune testable/lisible) :
- `SceneRenderer` : passes de rendu (reflection/refraction/main, skybox, grille, sphères).
- `SimController` : orchestration des pas SWE et FLIP, choix Mode A/B, dt/substeps.
- `CaptureController` : la logique `runCaptureStep` + caméra orbitale (déjà isolable).
- `InputHandler` : souris/clavier/picking sphères.
- `glwidget` ne garde que le câblage Qt/contexte GL.

### 5.3 Couche GPU commune
Factoriser le code dupliqué SWE/FLIP : un mini-helper `GpuBuffer` / `ComputePass`
(création buffer, bind base, dispatch, barrier) — `TallCellFlip` et `SWEFluid` réécrits dessus.
Réduit fortement le bruit (les `glBindBufferBase(...,n,...)` répétitifs).

### 5.4 Découpage des modules sim
- `swe/` : `SWEFluid` (+ rouleau Thürey en sous-module `swe/Roller`).
- `flip/` : `TallCellFlip` (→ renommer `VolumetricFluid` ou `FlipFluid` ; « TallCell » est trompeur
  tant que les tall cells ne sont pas faites).
- Interface commune `IFluidMode { step(dt); render(...); }` pour Mode A / Mode B.

### 5.5 Hygiène racine
- Déplacer `plan*.md`, `PROMPT_*.md`, `ROLLER_AND_SWE.md` dans `docs/`.
- `.gitignore` les `.capture*/`, `build/`, `.qtcreator/`, `.omc/`, scripts perso (`cap_e2.ps1`).

---

## 6. Feuille de route phasée (impact / effort)

| Phase | Contenu | Impact | Effort |
|------|---------|--------|--------|
| **R1** | Narrow-range filter (1.2) + rayon/densité (1.1) | Élevé (tue les bulles) | Moyen |
| **R2** | Pleine-res ou upsample guidé (1.3) + normales (1.4) | Élevé | Moyen |
| **R3** | Beer-Lambert + réfraction scène + Fresnel + écume (1.5) | Élevé | Moyen |
| **S1** | Extrapolation vitesse air (2.1) + SOR pression (2.3a) | Élevé (crédibilité) | Faible |
| **S2** | Reseeding densité (2.4) | Moyen-élevé | Moyen |
| **S3** | APIC (2.2) | Élevé (anti-bruit) | Élevé |
| **C1** | Pression hydrostatique init depuis SWE (3.1) | Moyen | Faible |
| **C2** | Zone de relaxation + FLIP nearshore (3.2) + calibration (3.6) | Élevé (vraie houle) | Élevé |
| **C3** | Écume/embruns Ihmsen (3.5) | Élevé (lecture déferlement) | Moyen |
| **S4** | Tall cells (2.6) + ghost-fluid (2.3) | Moyen (perf+netteté) | Élevé |
| **A1** | Restructuration shaders + glwidget (5.x) | Lisibilité | Moyen |
| **C4** | Boussinesq SWE + Iribarren barrel (3.3) | Moyen (finition) | Élevé |

**Recommandation de démarrage** : faire **R1 + S1** d'abord (deux plus gros ratios gain/effort : la
surface cesse d'être grumeleuse ET le mouvement cesse de grésiller), valider en capture solo, puis
R2/R3 (rendu fini) et S2/S3 (fluide crédible), avant d'attaquer C2 (le vrai côtier) et le ménage A1.
```
```

---

### Annexe — équations clés (mémo)
- Poisson pression : `∇²p = (ρ/Δt) ∇·u*`, projection `u = u* − (Δt/ρ)∇p`.
- Hydrostatique (init partagé SWE↔3D) : `p₀(z) = ρg(η − z)`.
- APIC transfert : `m_i v_i = Σ_p w_ip m_p (v_p + C_p (x_i − x_p))`, `C_p = (Σ ...)·D_p⁻¹`.
- Beer-Lambert : `T(λ) = exp(−σ(λ)·d)`.
- Shoaling (Green) : `H₂/H₁ = (d₁/d₂)^{1/4}`.
- Déferlement (McCowan) : casse si `H/d ≳ 0.78`.
- Iribarren : `ξ = tanβ / √(H/L₀)` → spilling/plunging/surging.
- CFL : `Δt ≤ C·h / (|u|max + √(g·d))`.
- Near-pressure (Clavet) : densité piquée `ρ̃ = Σ (1−r/h)³`, pression répulsive `P̃ = k̃ ρ̃`.
