# Prompt de continuation — Déferlement réaliste (tube hybride + mode volumétrique tall-cell/FLIP)

> À donner à une session suivante. Brief auto-suffisant : contexte, état, plan, fichiers, pièges, vérif.
> Plan d'implémentation détaillé : `PLAN_DEFERLEMENT.md`. Réf. technique du sim/rouleau : `ROLLER_AND_SWE.md`.

## Mission
Rendre le **déferlement des vagues réaliste** dans ce simulateur (Qt6 + OpenGL 4.3 compute, scène plage GEBCO) :
un **tube qui s'enroule vraiment** + **éclaboussures** + **fond de l'eau visible**.
Deux représentations **commutables par un toggle dans l'IHM** :
- **Mode A — Tube hybride** (à faire en premier) : garde la SWE, remplace le rouleau balistique.
- **Mode B — Volumétrique tall-cell + FLIP** (plus tard) : le « rendu volumétrique parfait ».

## État actuel du repo (déjà fait cette session)
- **Physique SWE réparée** : `update_velocities.comp` faisait `v += g·grad` SANS `dt` → vitesses non bornées collées au clamp (`vmax≈530`), donc aucun cambrage → vagues droites, pas de vrai déferlement. Corrigé en `v += g·grad·dt`. Désormais `vmax≈15` (physique), les vagues **shoalent et déferlent pour de vrai** (`maxBI>0.4`). Voir mémoire `velocity-scale-and-clamp.md`.
  - Cascade associée : `m_velClamp` 40→2 ; `getFluidDeltaTime` 2e-4→0.01·speed ; `m_swSubSteps` 8→3 ; batteur temporel `m_wavePhase += ω·dt` (`m_wavePhaseSpeed`=ω rad/s, déf. 0.8) ; vitesse UI déf. 1.0×→0.5×.
- **Rouleau actuel = particules balistiques indépendantes** (`SWEFluid::emitAndIntegrate`/`buildRollerMesh`) recalibrées à l'échelle physique (`m_sheetG=-9.81`, etc.). **Problème non résolu** : chaque particule suit une parabole → la nappe se dresse ~verticale et retombe, **jamais de tube qui s'enroule**. C'est CE point que le Mode A doit régler.
- **Détection de crête réutilisable** : `SWEFluid::detectFrontCPU` + `updateWaveLines` produisent des polylignes de crête persistantes (avec advection #2 / grâce anti-clignotement). C'est l'entrée des deux modes.
- **IHM** (`sources/window.cpp`) : sliders live Amplitude/Fréquence/Longueur de crête/Seuil/Avance/Hauteur/Durée, câblés via `GLWidget` setters → `SWEFluid`. Pattern `applyTuning`/`readTuning` (réapplique après `RebuildMesh`, `readTuning` amorce depuis l'objet pour que `FLUIDS_*` gagne au démarrage).
- **Rendu** : eau **planaire** (heightfield, VBO écrit par `scatter.comp`) avec **FBO réflexion + réfraction projectives** (`fshader.glsl`, uniforms `reflectionTexture`/`refractionTexture`, fresnel Schlick, teinte par profondeur, écume). **Le fond est donc DÉJÀ visible** via la réfraction. Rouleau dessiné par `drawWaveRoller` (`glwidget.cpp:521`), shaders `wave_roller_*.glsl`.
- **Capture/vérif** (env, pas de recompile) : `FLUIDS_CAPTURE_DIR`, `FLUIDS_CAP_SEEK/STEPS/SHOTS`, **`FLUIDS_CAP_RADIUS`/`FLUIDS_CAP_HEIGHT`** (vue rapprochée de profil, ajoutés cette session). Build+capture : `./capture.ps1 -Qt "C:\Qt\6.11.1\mingw_64\bin" -Mingw "C:\Qt\Tools\mingw1310_64\bin"`. Log par frame : `surf[..] dev vmax maxWaveH maxBI` + `roller OUI/non`. NB : pour que les vagues traversent les 200 cellules et déferlent, ~2000 pas de seek.
- Doc de référence à jour : `ROLLER_AND_SWE.md`.

## §0 — Architecture commune : toggle de mode (à poser en premier, petit)
- `enum class BreakMode { ParametricTube, TallCellFlip };` + `m_breakMode` dans `SWEFluid` (déf. `ParametricTube`).
- `SWEFluid::setBreakMode(...)` + pass-through `GLWidget::SetBreakMode` (mémorisé pour survivre à `RebuildMesh`, comme `applyTuning`).
- IHM : `QComboBox` « Type de déferlement » (Tube paramétrique / Volumétrique) dans le groupe « Rouleau » de `window.cpp`, connecté à `glWidget->SetBreakMode`.
- Branche unique dans `updateBreakingWaves` et dans `paintGL` (au niveau `drawWaveRoller:521`). Mode B peut rester un **stub no-op** → le toggle existe sans bloquer A. Ponytail : simple enum + branche, pas d'usine.

## §1 — Mode A : Tube hybride (PRIORITÉ)
### A) Tube paramétrique qui surplombe (remplace les particules balistiques)
Clé : une **courbe de section explicite** peut **surplomber / être multi-valuée** (≠ parabole, ≠ heightfield) → vrai tube.
- Par segment de crête (depuis `updateWaveLines` : position, tangente, hauteur, sens du courant), construire une **section transversale** crête → projection avant → **par-dessus** → bas-arrière (lèvre qui plonge et referme le tube), balayée le long de la crête, avec épaisseur.
- Profil animé **`round → breaking → collapsing`** (modèle SBGames 2010), stade piloté par le **breaker index local (BI)**.
- Remplace `emitAndIntegrate`/`buildRollerMesh` ; garde le slot `drawWaveRoller`. Adapter `wave_roller_vshader/fshader.glsl` (UV.v = crête→lèvre, déjà câblé pour l'écume). Recycler les sliders Avance/Hauteur/Durée en contrôles de profil (ampleur du surplomb, taille, persistance).
### B) Spray / écume — particules sprites
- Émettre des gouttelettes à la lèvre/impact (transition `breaking→collapsing`), balistique sous gravité réelle, vie courte, rendu **sprites additifs** (whitewater concentré à l'impact, classif. légère façon Ihmsen 2012). Template : `sources/sphere.cpp`.
### C) Fond : déjà visible (réfraction) ; option : renforcer teinte/atténuation par profondeur.
### Risque faible, aucun solveur 3D. Vérif : capture rapprochée de profil → voir le surplomb + la plonge + le spray.

## §2 — Mode B : Volumétrique « tall-cell (colonnes d'eau) + FLIP » (PLUS TARD)
**Correction importante** : ce n'est PAS un simple patch FLIP couplé à la SWE. C'est la **grille tall-cell restreinte (Chentanez & Müller 2011)** :
- **Colonnes d'eau (« tall cells »)** pour le bulk profond, +**quelques cellules 3D régulières fines près de la surface** (là où l'overturning compte), un seul solveur **Eulérien GPU** (projection de pression).
- **Particules FLIP** dans la couche de surface pour les détails fins / l'overturning / le spray.
- C'est CE combo **colonnes + FLIP** qui donne le rendu volumétrique « parfait », et il **garde l'esprit colonne** (proche SWE — on n'enterre pas l'idée colonne, on l'upgrade ; la bathymétrie reste le fond solide).
- **Surfaçage : screen-space** (van der Laan 2009 : depth → curvature-flow → thickness → normales → fresnel/refl/refr **factorisés depuis `fshader.glsl`** pour un look unifié). PAS marching cubes (level-set 3D absent, lourd/blobby pour une lèvre fine, artefacts de grille).
- **Compositing** par depth avec l'océan planaire + feathering du bord = la moitié difficile.
- **Étape 0 = prototype jetable** (solveur tall-cell+FLIP minimal + vague scriptée + rendu screen-space crade) pour juger **overturning + perf** AVANT d'investir. Si KO → on reste en Mode A.
- Risques : stabilité/perf du solve de pression, conservation de volume, cohérence visuelle volumétrique↔planaire. Multi-semaines.

## Ordre d'exécution
1. §0 toggle (FLIP = stub). 2. §1 Mode A : tube → vérif capture → spray → vérif. 3. §2 Mode B après validation de A, en commençant par le prototype Étape 0.

## Pièges connus
- `applyTuning` poussait les défauts de la struct et **écrasait les `FLUIDS_*`** ; corrigé via `readTuning` (amorce depuis l'objet). Garder ce pattern pour tout nouveau knob.
- Le rendu planaire (FBO réfraction) **suppose un plan d'eau** : le volumétrique casse cette hypothèse → le surfaçage/compositing est le vrai gros morceau du Mode B.
- Échelle de vitesse désormais **physique** (m/s) : tout nouveau réglage (spray, FLIP) en unités physiques, pas les anciens « grands nombres sim ».

## Références
- Thürey 2007, *Real-time Breaking Waves for Shallow Water Simulations* — https://matthias-research.github.io/pages/publications/breakingWaves.pdf
- Chentanez & Müller 2011, *Real-time Eulerian water simulation using a restricted tall cell grid* (Mode B) — https://dl.acm.org/doi/10.1145/1964921.1964977
- SBGames 2010, *A Model for Real Time Ocean Breaking Waves Animation* (tube paramétrique, Mode A) — https://sbgames.org/papers/sbgames10/computing/full/full4.pdf ; brevet US7561993
- van der Laan, Green & Sainz 2009, *Screen Space Fluid Rendering with Curvature Flow* — https://dl.acm.org/doi/10.1145/1507149.1507164
- NVIDIA (Green) GDC 2010, *Screen Space Fluid Rendering for Games* — https://developer.download.nvidia.com/presentations/2010/gdc/Direct3D_Effects.pdf
- Ihmsen 2012, *Unified Spray, Foam and Bubbles for Particle-Based Fluids* — https://cg.informatik.uni-freiburg.de/publications/2012_CGI_sprayFoamBubbles.pdf
- Réf. GPU PIC/FLIP OpenGL : https://github.com/loganzartman/gl-pic-fluid
