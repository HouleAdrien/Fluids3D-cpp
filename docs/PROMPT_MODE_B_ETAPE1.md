# Prompt /goal — Mode B Étape 1 : transformer le proto FLIP en vrai solveur (volume + couplage + perf + surfaçage)

## Mission
L'**Étape 0** (porte de décision) est **FAITE, verdict GO** : un proto PIC/FLIP staggered MAC sur GPU
dans une dalle 3D, vague dam-break scriptée, surfaçage screen-space crade. Il produit un déferlement
**déversant** crédible mais **perd du volume** (« tout rétrécit ») et n'est pas couplé à la SWE.
Objectif de l'Étape 1 : en faire un **vrai solveur** qui *tient l'eau*, déferle en **plongeant**, et
tourne en quasi-temps réel. Le code du proto est à **faire évoluer, pas jeter** (il est écrit propre
pour ça). Faire **1 → 2 → 3 → 4 dans l'ordre**, en validant chacun par capture avant de passer au suivant.

## État réutilisable (déjà en place)
- **Module isolé** : `headers/TallCellFlip.h` + `sources/TallCellFlip.cpp`, piloté par `GLWidget::m_flip`
  (créé à l'init + sur `RebuildMesh`, lancé/dessiné si `m_tuning.breakMode==1`). Mode A intact.
- **Passes compute** (dans `shaders.qrc`) : `flip_clear / flip_p2g (atomicAdd point fixe) / flip_normalize
  / flip_divergence / flip_jacobi / flip_subtract / flip_g2p (gravité sur particule)`.
- **Rendu** : `flip_point_vshader` + `flip_depth_fshader` (R32F) + `flip_thick_fshader` (R16F additif)
  + `flip_fullscreen_vshader` + `flip_surface_fshader` (fresnel Schlick + skybox + teinte profondeur).
- **Toggle solo** : en Mode B l'eau planaire est cachée (le combo « Type de déferlement » sert de bascule
  A/B) ; `FLUIDS_FLIP_KEEPOCEAN=1` réaffiche les deux.
- **Knobs env (calibration sans recompiler)** : `FLUIDS_BREAKMODE=1`,
  `FLUIDS_FLIP_{NX,NY,NZ,H,JACOBI,FLIPNESS,RADIUS,OX,OY,OZ,DAMH,DAMFRAC,V0,PPC}`, `FLUIDS_FLIP_PROFILE=1`.
- **Perf proto mesurée** : solveur ~17 ms/step (158 k particules, 98 k cellules, 30 Jacobi) ;
  render SSFR ~80–150 ms = **goulot pur fillrate de sprites** (très optimisable).
- Réf. complète + perf + priorités : section « Étape 0 — RÉSULTAT » de `PLAN_DEFERLEMENT.md`.
  Plumbing compute gabarit : `SWEFluid::initCompute`. Mémoire projet : `modeb-flip-etape0-go`.

## Contraintes
- Unités **physiques** (m, m/s) partout (cohérent avec le fix `*dt` de la SWE).
- Ne pas casser le **Mode A** ni le rendu planaire. Garder le code Mode B **isolé** (jetable d'un bloc).
- **ponytail** : le plus court qui marche, stdlib/feature native d'abord, pas d'archi générique
  spéculative. Garder/étendre les knobs `FLUIDS_FLIP_*` (calibration).
- Valider chaque étape par **capture** avant la suivante (ne pas tout empiler puis déboguer).

## Test (harnais capture, sans interaction)
```
$env:FLUIDS_CAPTURE_DIR=".capture_e1"; $env:FLUIDS_BREAKMODE="1"; $env:FLUIDS_FLIP_PROFILE="1"
$env:FLUIDS_CAP_STEPS="8"; $env:FLUIDS_CAP_SHOTS="22"; $env:FLUIDS_CAP_RADIUS="58"; $env:FLUIDS_CAP_HEIGHT="16"
# build : qmake + mingw32-make -j8 dans build\ (cf. run.bat / capture.ps1), puis lancer l'exe.
```
Lire les PNG + `log.txt` (stats + lignes `[FLIP] step GPU` / `render avg`).

---

## 1. VRAI SOLVEUR — corriger le rétrécissement (volume) ⟵ commencer ici
Le proto perd du volume : projection **Jacobi sous-convergée** + dalle en **boîte fermée** (l'eau ne peut
que se tasser). Trois leviers :
- **a) Pression Red-Black Gauss-Seidel** : remplacer le Jacobi par un GS rouge-noir (≈2× convergence/passe,
  en place). Petit changement de `flip_jacobi.comp` : uniforme `phase` (0/1), ne mettre à jour que les
  cellules où `(i+j+k)&1 == phase`, lire/écrire le **même** buffer pression (plus de ping-pong) ; côté C++
  faire `2*iters` dispatches alternant la phase, avec barrière entre chaque. Monter le défaut d'itérations.
  (MGPCG = upgrade ultérieur seulement si nécessaire.)
- **b) Reseeding de particules** : maintenir ~`PPC` particules/cellule fluide (supprimer le surplus dans
  les cellules trop pleines, réémettre dans les cellules fluides sous-peuplées). C'est le correctif
  standard de perte de volume FLIP. Peut se faire CPU (readback compteur/cellule) ou GPU.
- **c) Ouvrir la boîte** : le côté mer de la dalle doit être **inflow/outflow** (pas un mur solide), et le
  fond/rivage restent solides. Sinon l'eau ne fait que se tasser.
- **Critère** : sur ~1000 pas, la hauteur d'eau au repos reste ~stable (pas d'effondrement continu) ;
  une colonne au repos ne « fond » pas. Vérifier en capture longue (`FLUIDS_CAP_STEPS` élevé).

## 2. COUPLAGE SWE → FLIP — obtenir un vrai plongeant
Remplacer le dam-break scripté par l'**onde SWE incidente comme condition d'entrée** de la dalle :
- Poser la dalle sur la **zone de break** de la SWE (réutiliser `detectFrontCPU` / le centroïde du
  rouleau, ou la bande où le breaker index est élevé).
- À chaque pas, **injecter** au bord mer de la dalle la hauteur + vitesse SWE (lues via
  `getWaterHeight`/`getWaterVelocity` ou le champ GPU) comme **inflow** (émission de particules /
  conditions de faces) → l'onde shoale dans la dalle et **plonge** sur la pente bathymétrique.
- (Optionnel, plus tard) couplage retour FLIP → SWE à l'impact (cf. `recordImpact` côté Mode A).
- **Critère** : une vraie **lèvre qui surplombe et s'enroule** (tube), pas seulement un bore déversant ;
  synchronisé avec la houle SWE.

## 3. PERF DU RENDU — viser le temps réel
Le render est fillrate-bound (sprites). Sans toucher la physique :
- **SSFR demi-résolution** (depth + thickness en demi-rés, upsample au compositing).
- **Thickness depth-cullée** (tester contre la depth des particules / une depth de scène) au lieu d'additif
  plein écran ; **cap** du `gl_PointSize` ; ajuster densité particules / `RADIUS`.
- **Critère** : render < ~16 ms à résolution native sur la scène de test (mesuré via `FLUIDS_FLIP_PROFILE`).

## 4. LISSAGE DE SURFACE — lisibilité
- Ajouter un **lissage de la depth** avant les normales : **bilatéral séparable** (le plus court) ou
  **curvature flow** (van der Laan) si besoin. Facteur `fshader.glsl` (fresnel/refl/refr) pour un look
  unifié avec l'eau planaire.
- **Critère** : surface « eau » lisse (plus de « chou-fleur » métaballs), lèvre/tube lisibles.

---

## Après l'Étape 1 (contexte, ne pas faire ici)
- **Étape 2** : compositing feutré dalle ↔ eau planaire (feathering du bord) — la moitié difficile.
- **Étape 3** : particules diffuses spray/écume/bulles (Ihmsen 2012).
- *tall cells* pour le bulk profond (le staggered est déjà en place) si la perf/mémoire l'exige.
- Passe debug finale sur les DEUX modes (défauts connus du Mode A + l'`ASSERT` de teardown capture).

## Références
- Chentanez & Müller 2011, *Real-time Eulerian water — restricted tall cell grid* — https://dl.acm.org/doi/10.1145/1964921.1964977
- van der Laan, Green & Sainz 2009, *Screen Space Fluid Rendering with Curvature Flow* — https://dl.acm.org/doi/10.1145/1507149.1507164
- NVIDIA (Green) GDC 2010, *Screen Space Fluid Rendering for Games* — https://developer.download.nvidia.com/presentations/2010/gdc/Direct3D_Effects.pdf
- Ihmsen 2012, *Unified Spray, Foam and Bubbles* — https://cg.informatik.uni-freiburg.de/publications/2012_CGI_sprayFoamBubbles.pdf
- Réf. GPU PIC/FLIP OpenGL (gabarit) : https://github.com/loganzartman/gl-pic-fluid
- Plan : `PLAN_DEFERLEMENT.md`. Réf. SWE/rouleau : `ROLLER_AND_SWE.md`.
