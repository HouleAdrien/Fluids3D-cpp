# Prompt — Partie 2 : Mode B « Volumétrique tall-cell + FLIP » (commence par l'Étape 0)

## Mission
Implémenter le **Mode B** du déferlement, derrière le toggle IHM déjà en place (`BreakMode::TallCellFlip`,
aujourd'hui stub no-op). But final : un rendu **volumétrique** du déferlement (vraie lèvre 3D qui
s'enroule + spray volumétrique + fond visible), commutable avec le Mode A (tube paramétrique, déjà fait).

**NE PAS** se lancer direct dans le solveur complet. **Commencer par l'Étape 0 = prototype jetable /
porte de décision.** On juge *overturning + perf* sur du throwaway AVANT d'investir des semaines. Si
KO → on reste en Mode A et on jette le proto.

## État du repo (déjà fait, réutilisable)
- **§0 toggle FAIT** : `enum class BreakMode { ParametricTube, TallCellFlip }`, `m_breakMode`,
  `setBreakMode`/`GLWidget::SetBreakMode` (survit à RebuildMesh), combo « Type de déferlement » dans
  `window.cpp`. Branche dans `updateBreakingWaves` (`if TallCellFlip → return`) et dessin dans `paintGL`.
- **§1 Mode A FAIT (v0)** : tube paramétrique (`buildRollerMesh`) + spray additif. Ne pas y toucher.
- **SWE GPU zero-copy** : `SWEFluid::initCompute` montre tout le **plumbing compute OpenGL 4.3** à
  recopier (SSBO ping-pong, `glDispatchCompute`, barrières, `*.comp` dans `shaders.qrc`/`fluid3D.pro`).
  C'est le gabarit pour les passes du solveur tall-cell.
- **Bathymétrie** = fond solide, dans `GridGeometry` / `globalGridInfos.groundHeight` (grille 200×200,
  scène plage GEBCO). C'est le terrain solide du solveur.
- **Rendu eau planaire** : `fshader.glsl` contient déjà fresnel Schlick + réflexion/réfraction
  projectives + teinte profondeur + écume → à **factoriser** pour le surfaçage screen-space (look unifié).
- **Harnais capture** (sans recompiler) : `capture.ps1 -Qt "C:\Qt\6.11.1\mingw_64\bin" -Mingw
  "C:\Qt\Tools\mingw1310_64\bin" -Out .capture_modeB` ; env `FLUIDS_CAP_SEEK/STEPS/SHOTS/RADIUS/HEIGHT`.
  Log par frame. Les PNG se lisent directement pour juger.

## Étape 0 — Prototype jetable (LA SEULE CHOSE À FAIRE DANS CE PROMPT)
Objectif : répondre OUI/NON à « le combo colonnes + FLIP donne-t-il un overturning crédible à un
framerate acceptable sur cette scène ? ». Tout est **throwaway**, qualité crade assumée.
1. **Solveur tall-cell + FLIP minimal** (Chentanez & Müller 2011, version réduite) :
   - Colonnes d'eau pour le bulk + une fine bande de **cellules 3D régulières près de la surface** (là où
     l'overturning compte). Un seul solveur eulérien GPU (projection de pression).
   - **Particules FLIP** uniquement dans la couche de surface (overturning + détails).
   - Passes compute : P2G → gravité → marquage (solides = bathymétrie) → **pression** → G2P → advection.
     Recopier le plumbing de `SWEFluid::initCompute`.
   - ⚠️ Le **solve de pression** est le risque #1 (stabilité/perf). Itérer Jacobi quelques passes, pas un
     solveur exact. ponytail : le moins de code qui produit un overturning visible.
2. **Vague scriptée** (pas besoin de coupler à la SWE pour le proto) : une seule vague qui shoale sur la
   pente et déferle, pour observer l'overturning.
3. **Rendu screen-space crade** (van der Laan 2009, version dégradée) : depth des particules/cellules →
   (curvature-flow optionnel pour le proto) → thickness → normales → un fresnel/refl basique. Pas de
   compositing soigné avec l'océan planaire au stade proto. **PAS de marching cubes.**
4. **Câbler derrière le toggle** : quand `BreakMode::TallCellFlip`, lancer ce solveur+rendu au lieu du
   no-op. Mode A doit rester intact quand on rebascule.
5. **Juger** par capture (overturning visible ? combien de ms/frame ?). Écrire le verdict dans
   `PLAN_DEFERLEMENT.md`. Si KO → consigner pourquoi et **revenir au stub**, rester Mode A.

## Contraintes
- Ne casse pas le rendu planaire actuel ni le Mode A. Le volumétrique **casse l'hypothèse « plan d'eau »**
  du FBO réfraction → le compositing volumétrique↔planaire est explicitement reporté (post-Étape 0).
- Tout en **unités physiques** (m, m/s) comme le reste du projet depuis le fix `*dt`.
- Isole le code Mode B (ex. `sources/TallCellFlip.{h,cpp}` + `*.comp` dédiés) pour pouvoir le jeter
  proprement si l'Étape 0 est KO.
- ponytail : prototype = code le plus court qui tranche la question. Pas d'archi générique tant que
  l'Étape 0 n'a pas dit OUI.

## Après l'Étape 0 (NE PAS faire dans ce prompt, juste pour contexte)
Si OUI : Étape 1 solveur propre → Étape 2 surfaçage+compositing (feathering du bord, la moitié difficile)
→ Étape 3 particules diffuses spray/écume/bulles (Ihmsen 2012). Puis **passe debug finale sur les deux
modes** (cf. « Défauts connus » du Mode A : rouleau noir de dos, spray subtil, code mort).

## Références
- Chentanez & Müller 2011, *Real-time Eulerian water simulation using a restricted tall cell grid* —
  https://dl.acm.org/doi/10.1145/1964921.1964977
- van der Laan, Green & Sainz 2009, *Screen Space Fluid Rendering with Curvature Flow* —
  https://dl.acm.org/doi/10.1145/1507149.1507164
- NVIDIA (Green) GDC 2010, *Screen Space Fluid Rendering for Games* —
  https://developer.download.nvidia.com/presentations/2010/gdc/Direct3D_Effects.pdf
- Ihmsen 2012, *Unified Spray, Foam and Bubbles for Particle-Based Fluids* —
  https://cg.informatik.uni-freiburg.de/publications/2012_CGI_sprayFoamBubbles.pdf
- Réf. GPU PIC/FLIP OpenGL (gabarit) : https://github.com/loganzartman/gl-pic-fluid
- Plan complet : `PLAN_DEFERLEMENT.md`. Réf. technique SWE/rouleau : `ROLLER_AND_SWE.md`.
