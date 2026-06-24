# Plan — Déferlement réaliste : tube hybride (maintenant) + mode volumétrique tall-cell/FLIP (toggle UI, plus tard)

> Plan d'implémentation. Brief de démarrage associé : `PROMPT_DEFERLEMENT_SUITE.md`. Réf. technique : `ROLLER_AND_SWE.md`.

## Context

La physique SWE est désormais correcte (fix `*dt` de `update_velocities` : `vmax` 530→~15, les vagues shoalent et déferlent pour de vrai). **Le seul vrai manque, c'est la FORME du rouleau** : particules **balistiques indépendantes** (chacune une parabole) → ça se dresse ~vertical et retombe, jamais de tube qui s'enroule. Plus : pas de spray dédié.

On ne part PAS d'emblée sur le volumétrique : le look côtier réaliste de référence (Thürey) est **hybride** (heightfield + nappes façonnées + spray), pas du FLIP. Donc :
- **Maintenant** : approche **hybride** (tube paramétrique + spray), réutilise SWE + rendu actuels.
- **Plus tard** : version **volumétrique tall-cell + FLIP** comme **mode alternatif sélectionnable via un toggle IHM**.

Architecture pensée dès maintenant autour d'un **mode de déferlement commutable**.

---

## État (v0 — 2026-06-23)

**§0 toggle : FAIT.** `enum BreakMode` + `m_breakMode` + `setBreakMode`/`SetBreakMode` + combo IHM. Mode B = stub no-op.

**§1A tube paramétrique : FAIT.** `buildRollerMesh` balaie une **section de curl explicite** le long de la crête (`curl(tau,phimax,R)` = arc qui part de la crête, se jette devant, par-dessus, puis replonge → **multivalué en Y = vrai tube qui s'enroule**). `phimax` ← `breakStage` (round→breaking), `R` ← `waveH`, rétréci par `collapse` (`unmatchedT`). Les particules balistiques sont remplacées. Vérifié en capture rapprochée : barrel avec creux, lèvre qui surplombe et plonge (`.capture_final/shot_01.png`).

**§1B spray : FAIT (v0).** Gouttelettes émises à la lèvre (`W(k,1)`) quand `breakStage>0.3`, balistiques sous gravité physique (sous-pas 0.02 s dans `updateSpray`), rendues en **point-sprites additifs** (shaders inline dans `glwidget`, pas de fichier/qrc). Émission **cadencée en temps** (∝ dtSim) → densité identique capture vs live. Rendu **en dernier** (après skybox/soleil), `depthMask` off.

**§1C fond : FAIT** (déjà visible via réfraction ; sable net sous l'eau).

### Défauts connus de la v0 (à reprendre en passe debug §1, après §2)
1. **Rouleau noir vu de dos** (préexistant §1A) : un translucide dessiné avant le skybox écrit la profondeur, bloque le ciel, se compose sur le clear sombre → noir au-dessus de l'horizon. Le rouleau est **laissé tel quel** car le fond sombre sert accidentellement de silhouette qui fait lire le barrel en 3D de face ; le dessiner après le ciel l'aplatit. Vrai fix = **meilleur shading du rouleau** (rim/depth-darkening, pas un simple bump d'alpha). Cf. mémoire `spray-and-roller-draworder`.
2. **Spray discret/subtil** : peu de points de crête déferlent en même temps → gerbe modeste ; lit mieux en live qu'en capture. Knobs : taux `22.0f` dans `buildRollerMesh`, `m_sprayLife`, `m_sprayCap`, `pointScale`.
3. **Tube un peu « ballon »/aplati selon l'angle**, facettes du dôme visibles de l'intérieur.
4. **Code mort** : `emitAndIntegrate`/`Particle`/`LinePt.trail` (ancienne nappe balistique) plus appelés → supprimables.

---

## §0. Architecture commune : mode commutable (toggle UI) ✅ FAIT
- `enum class BreakMode { ParametricTube, TallCellFlip };` + membre `m_breakMode` dans `headers/SWEFluid.h` (déf. `ParametricTube`).
- `SWEFluid::setBreakMode(...)` + pass-through `GLWidget::SetBreakMode` (mémorisé pour survivre à `RebuildMesh`, comme `applyTuning`/`readTuning`).
- IHM (`sources/window.cpp`, groupe « Rouleau ») : `QComboBox` « Type de déferlement » → `Tube paramétrique` / `Volumétrique (tall-cell/FLIP)`, connecté à `glWidget->SetBreakMode`.
- Branche unique dans `SWEFluid::updateBreakingWaves` et dans `glwidget.cpp paintGL` (au niveau `drawWaveRoller:521`). Mode B reste un **stub no-op** tant qu'il n'est pas implémenté → le toggle existe sans bloquer A.
- Ponytail : simple enum + branche, pas d'interface/usine.

---

## §1. Mode A — Tube hybride ✅ FAIT (v0 — voir « État » + « Défauts connus » ci-dessus)

### A) Tube paramétrique qui surplombe (remplace les particules balistiques)
Clé : une **courbe de section explicite** peut **surplomber / être multi-valuée** (≠ parabole, ≠ heightfield) → vrai tube.
- Réutiliser la détection de crête (`SWEFluid::updateWaveLines`/`detectFrontCPU`) : polyligne persistante + tangente + hauteur + sens du courant.
- Par segment de crête : **section transversale** crête → projection avant → **par-dessus** → bas-arrière (lèvre qui plonge et referme le tube), balayée le long de la crête, avec épaisseur. Profil animé **`round → breaking → collapsing`** (SBGames 2010), stade piloté par le **breaker index local (BI)**.
- Remplace `emitAndIntegrate`/`buildRollerMesh` ; garde le slot `drawWaveRoller`. Adapter `wave_roller_vshader/fshader.glsl` (UV.v = crête→lèvre, déjà câblé écume). Recycler sliders Avance/Hauteur/Durée en contrôles de profil.
- Avantage : enroulement **garanti**, contrôlable, ~1 ms, composite avec le rendu actuel. Aucun couplage/pression/surfaçage.

### B) Spray / écume — particules sprites
- Gouttelettes émises à la lèvre/impact (transition `breaking→collapsing`), balistique sous gravité **physique**, vie courte, rendu **sprites additifs** (concentration à l'impact, classif. légère façon Ihmsen 2012). Template : `sources/sphere.cpp`.

### C) Fond de l'eau
- Déjà visible via `refractionTexture` (`fshader.glsl`). Option : renforcer teinte/atténuation par profondeur.

### Fichiers (Mode A)
- **Modifié** : `sources/SWEFluid.{h,cpp}` (enum + `updateTube()` + émission spray), `wave_roller_vshader.glsl`/`wave_roller_fshader.glsl`, `sources/glwidget.cpp` (branche dessin + setter mode), `sources/window.cpp` (combo).
- **Nouveau** (si spray GPU) : `spray.comp` + buffers → `shaders.qrc` + `fluid3D.pro`. Sinon spray CPU via pattern `sphere.cpp`.
- **Réutilisé** : détection de crête, FBO réflexion/réfraction (`glwidget.cpp:174`), bathymétrie `GridGeometry`, sliders live, harnais capture.

### Risque faible. Vérif : capture rapprochée de profil (`FLUIDS_CAP_RADIUS/HEIGHT`) → surplomb + plonge + spray + fond. Critère : tube qui surplombe et plonge, écume à l'impact, plus de particules verticales.

---

## §2. Mode B — Volumétrique « tall-cell (colonnes d'eau) + FLIP » (PLUS TARD, derrière le toggle)

Le « rendu volumétrique parfait » = **grille tall-cell restreinte (Chentanez & Müller 2011)**, PAS un simple patch FLIP :
- **Colonnes d'eau (« tall cells »)** pour le bulk profond + **cellules 3D régulières fines près de la surface**, un seul solveur **Eulérien GPU** (projection de pression).
- **Particules FLIP** dans la couche de surface pour overturning / détails fins / spray.
- Garde l'**esprit colonne** (proche SWE — on upgrade la SWE, on ne la jette pas) ; bathymétrie = fond solide.
- **Surfaçage : screen-space** (van der Laan 2009 : depth → curvature-flow → thickness → normales → fresnel/refl/refr **factorisés depuis `fshader.glsl`** pour un look unifié). PAS marching cubes (level-set 3D absent, lourd/blobby pour une lèvre fine, artefacts de grille).
- **Compositing** par depth + feathering du bord avec l'océan planaire = la moitié difficile.

### Étapes Mode B
- **Étape 0 (porte de décision)** : ✅ FAIT — verdict **GO** (voir section dédiée ci-dessous).
- **Étape 1** : solveur dans `sources/TallCellFlip.{h,cpp}` (colonnes + cellules surface + particules FLIP ; passes compute P2G → gravité → marquage/solides=bathymétrie → pression → G2P → advection ; réutilise le plumbing compute de `SWEFluid`).
- **Étape 2** : surfaçage screen-space + compositing (feathering du bord).
- **Étape 3** : particules diffuses spray/écume/bulles (Ihmsen 2012).
- Risques : stabilité/perf du solve de pression, conservation de volume, cohérence visuelle volumétrique↔planaire. Multi-semaines.

---

---

## Étape 0 — Prototype tall-cell+FLIP : RÉSULTAT (2026-06-23) — verdict **GO**

**Question de la porte** : *le combo colonnes + FLIP donne-t-il un overturning crédible à un framerate acceptable sur cette scène ?* → **OUI, ça vaut l'Étape 1.** Le proto n'est PAS jeté : il est écrit propre pour devenir la base du solveur final (demande utilisateur).

### Ce qui a été construit
- **Module isolé** `headers/TallCellFlip.{h}` + `sources/TallCellFlip.cpp` (jetable/évolutif d'un bloc). Piloté par `GLWidget` (membre `m_flip`), lancé quand `breakMode==1`, recréé sur `RebuildMesh`. Mode A intact.
- **Solveur PIC/FLIP staggered MAC sur GPU** dans une **dalle 3D** posée sur la bathymétrie (cellules régulières — pas encore les *tall cells* du bulk, cf. upgrades). Passes compute (recopient le plumbing de `SWEFluid::initCompute`) : `flip_clear` → `flip_p2g` (atomicAdd point fixe) → `flip_normalize` → `flip_divergence` → `flip_jacobi`×N → `flip_subtract` → `flip_g2p` (gravité **sur la particule** → la gerbe hors-grille retombe). Marquage solide = bathymétrie échantillonnée à l'init.
- **Vague scriptée** : dam-break + poussée onshore (côté mer auto-détecté par la bathy la plus profonde). NON couplé à la SWE (comme prévu pour le proto).
- **Surfaçage screen-space crade** (van der Laan dégradé, SANS curvature flow) : sprites sphères → depth (R32F) + thickness (R16F additif) → normales par différences finies → fresnel Schlick + réflexion skybox + teinte profondeur. Composé par-dessus la scène (compositing fin avec l'eau planaire = reporté).
- **Knobs env** (calibration sans recompiler) : `FLUIDS_BREAKMODE`, `FLUIDS_FLIP_{NX,NY,NZ,H,JACOBI,FLIPNESS,RADIUS,OX,OY,OZ,DAMH,DAMFRAC,V0,PPC}`, `FLUIDS_FLIP_PROFILE`.

### Observations (captures `.capture_modeB`, `_modeB2`, `_modeB3`)
- **Overturning crédible** : le bore shoale, **la face se redresse**, une **crête écumeuse** se forme avec **spray balistique** projeté au-dessus du lip ; sloshing en bassin stable sur ≥22 frames, pas d'explosion. Profil d'onde net (creux+crête) à grille fine (`modeB3/shot_11`, `shot_15`).
- **Type de déferlement = déversant (spilling)**, pas encore un **tube plongeant** propre : le dam-break donne un bore turbulent. Un *vrai barrel* demande une **onde incidente calibrée qui shoale sur la pente** (→ Étape 1, couplage SWE).
- **Lisibilité** limitée par l'absence de lissage (surface « chou-fleur ») et la taille des sprites — purement cosmétique (Étape 2).

### Perf (profilage GPU `glFinish`, ~1620×1009)
| config | particules | cellules | Jacobi | step solveur | render SSFR |
|---|---|---|---|---|---|
| 64×24×64 h=1 | 158 k | 98 k | 30 | **~17 ms** | ~150 ms (radius 0.9) |
| 72×28×72 h=0.85 | 235 k | 145 k | 30 | **~25 ms** | **~80 ms** (radius 0.5) |
- **Render = goulot, mais c'est du pur fillrate de sprites** : radius 0.9→0.5 a quasi **halvé** le render *malgré +50 % de particules*. Optimisations évidentes non faites (half-res SSFR, thickness depth-cullé, moins de particules/itérations) → real-time atteignable.
- **Solveur** déjà interactif à basse réso (64³, ~20 itér, moins de particules ≈ ~10 ms). La projection Jacobi tient (pas d'instabilité observée).

### Décision : **GO Étape 1**, dans cet ordre de priorité
1. **Couplage SWE → FLIP** : injecter l'onde SWE qui shoale comme condition d'entrée de la dalle (au lieu du dam-break scripté) → obtenir un **vrai plongeant**, et placer la dalle sur la zone de break (centroïde du rouleau SWE).
2. **Perf render** : SSFR half-res + thickness depth-cullé + cap point-size + densité/itérations ajustées → viser < 16 ms total.
3. **Lissage de surface** (bilatéral/curvature flow van der Laan) → tube lisible.
4. *(Étape 1 « propre »)* tall cells pour le bulk profond, staggered déjà en place ; *(Étape 2)* compositing feutré dalle↔eau planaire ; *(Étape 3)* spray/écume diffus (Ihmsen).

### Défauts/limites connus du proto (à reprendre)
- Pas de couplage SWE, pas de compositing planaire, pas d'occlusion par le terrain au surfaçage (la dalle est dessinée par-dessus).
- Surface non lissée ; sprites métaballs grossiers de près.
- `ASSERT failure in GLWidget` au **tout dernier teardown en mode capture** (timer/slot sur objet en cours de destruction) — n'affecte pas les images (sauvées avant), à diagnostiquer hors-Étape-0.

---

## Ordre d'exécution
1. ✅ §0 toggle. 2. ✅ §1 Mode A : tube + spray (v0). 3. **→ §2 Mode B** : commencer par le prototype Étape 0 (porte de décision). 4. **Passe debug finale sur les DEUX modes** une fois §2 posé : reprendre les « Défauts connus » du Mode A (rouleau noir de dos, spray, code mort) + débugger le Mode B.

## Pièges connus
- `applyTuning` poussait les défauts struct et **écrasait les `FLUIDS_*`** ; corrigé via `readTuning`. Garder ce pattern.
- Rendu planaire (FBO réfraction) **suppose un plan d'eau** → le volumétrique casse l'hypothèse : surfaçage/compositing = gros morceau du Mode B.
- Échelle de vitesse désormais **physique** (m/s) : nouveaux réglages en unités physiques.

## Références
- Thürey 2007, *Real-time Breaking Waves for Shallow Water Simulations* — https://matthias-research.github.io/pages/publications/breakingWaves.pdf
- Chentanez & Müller 2011, *Real-time Eulerian water simulation using a restricted tall cell grid* (Mode B) — https://dl.acm.org/doi/10.1145/1964921.1964977
- SBGames 2010, *A Model for Real Time Ocean Breaking Waves Animation* (tube paramétrique, Mode A) — https://sbgames.org/papers/sbgames10/computing/full/full4.pdf ; brevet US7561993
- van der Laan, Green & Sainz 2009, *Screen Space Fluid Rendering with Curvature Flow* — https://dl.acm.org/doi/10.1145/1507149.1507164
- NVIDIA (Green) GDC 2010, *Screen Space Fluid Rendering for Games* — https://developer.download.nvidia.com/presentations/2010/gdc/Direct3D_Effects.pdf
- Ihmsen 2012, *Unified Spray, Foam and Bubbles for Particle-Based Fluids* — https://cg.informatik.uni-freiburg.de/publications/2012_CGI_sprayFoamBubbles.pdf
- Réf. GPU PIC/FLIP OpenGL : https://github.com/loganzartman/gl-pic-fluid
