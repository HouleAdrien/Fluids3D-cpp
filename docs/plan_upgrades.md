# Fluids3D — Plan d'upgrades (post zero-copy GPU)

Contexte : Phases 0–2 faites (plage GEBCO + bathymétrie, SWE sur compute shaders,
zero-copy où le compute écrit directement le VBO dessiné). Corrigé aussi :
auto-accélération au repos (gradient de la **surface libre** au lieu de la colonne),
front mouillé/sec (wet/dry), et "Courant" transformé en **batteur** (vagues sinusoïdales
régulières depuis le bord mer auto-détecté). Branches empilées :
`phase-0-beach` → `phase-1-gpu` → `phase-2-zerocopy` (main intact).

Outil de vérif : `.\capture.ps1 -Qt "C:\Qt\6.11.1\mingw_64\bin" -Mingw "C:\Qt\Tools\mingw1310_64\bin"`
(build + 10 PNG / 5 angles + log.txt dans `.capture\`). Mode capture déterministe :
`runCaptureStep` avance un nombre FIXE de pas (`kStepsPerShot`) et active le batteur ;
`FLUIDS_CPU=1` force le chemin CPU (parité). `run.bat` lance en mode interactif.

## Constats (à traiter)

1. **Les vagues perdent leur hauteur trop vite, même en eau profonde.** Cause = diffusion
   numérique de l'advection semi-lagrangienne bilinéaire (`Advect`/`InterpolateWaterH`/
   `InterpolateVelocity` dans `sources/SWEFluid.cpp`). L'interpolation bilinéaire est un
   filtre passe-bas : elle lisse les crêtes à chaque pas. Ce n'est PAS du shoaling
   physique (la profondeur ne devrait pas réduire l'amplitude en eau profonde).
2. **L'eau est difficile à lire (rendu trop plat / miroir).** Deux causes principales :
   - **Bug** `vshader.glsl:45` : `toCameraVector = cameraPos * worldPos.xyz` (multiplication
     composante par composante) au lieu de `cameraPos - worldPos.xyz`. Le vecteur vue est
     faux → Fresnel (`refractivefactor`) et spéculaire incorrects.
   - Teinte d'eau mélangée à seulement 0.1, pas d'écume, pas de Fresnel correct, pas de
     couleur par profondeur. La réflexion du ciel (uniforme) domine → surface plate.
3. **Résolution plafonnée à ~256² par les indices 16 bits.** `GridGeometry` ET `SWEFluid`
   allouent des indices `GLushort` et dessinent en `GL_UNSIGNED_SHORT` → débordent au-delà
   de 65 535 sommets. Les options 400/800 du combo actuel sont DÉJÀ cassées (mesh corrompu).
4. **Géométrie déjà GPU** : simu (compute), données de sommets (scatter zero-copy), normales
   (compute), shaders vertex/fragment = tout GPU ; seule la construction initiale de la
   topologie + le terrain sont CPU (statique, une fois). Le déplacement vertical est fait
   par le VBO (position.y écrite par `scatter.comp`).

---

## Track U1 — Indices 32 bits (débloque la résolution) — PETIT, prérequis

Passer `GLushort`/`GL_UNSIGNED_SHORT` → `GLuint`/`GL_UNSIGNED_INT` dans :
- `sources/GridGeometry.cpp` : `std::vector<GLushort> indices` (header `GridGeometry.h`),
  `indexBuf.allocate(... sizeof(GLushort))`, `glDrawElements(..., GL_UNSIGNED_SHORT, ...)`,
  `getIndex` retour `GLushort`.
- `sources/SWEFluid.cpp` : `std::vector<GLushort> indices`, l'allocate, le `glDrawElements`.
- Vérifier qu'aucun autre `GLushort` ne référence ces buffers.

✅ Capture : à 200² identique à avant (non-régression). Sans U1, tout test >256² est faux.

## Track U2 — Slider de résolution + batteur GPU (perf haute-rés) — MOYEN

Dépend de U1. Deux parties :

**(a) UI slider.** Remplacer `resolutionDropdown` (combo 100/200/400/800 dans
`sources/window.cpp`) par un `QSlider` (ex. 64 → 1024, pas 32 ou puissances de 2) + label
live. Reconstruire **au relâchement** (`sliderReleased`), pas à chaque tick (RebuildMesh
est cher). Câbler vers `GLWidget::RebuildMesh(res,res,gridSize)` (existe déjà).

**(b) Batteur GPU (lever le goulot CPU).** Aujourd'hui, batteur activé ⇒ `ApplyCurrent`
fait un `syncFieldFromGPU()` + modif CPU + ré-upload **à chaque sous-pas** (cf. note
`ponytail:` dans `ApplyCurrent`). À 1024² (~1M cellules) ça écroule le framerate. Écrire
un petit `wavemaker.comp` qui impose la surface sinusoïdale sur la bande du bord mer
**directement dans `m_hBuf[m_src]`** (uniforms : border, phase, amplitude, base, gridDims),
appelé après les 3 passes dans `shallowWaterStepGPU` → plus de readback quand le batteur
tourne. Garder le chemin CPU `ApplyCurrent` pour `m_useGPU=false`.

Pièges haute-rés : la lecture sphères (`getWaterHeight/Velocity`) reste un readback (déjà
gardé `if(!spheres.empty())`). `kStepsPerShot` du mode capture peut rester bas.

✅ Capture : slider à 512² et 800² → mesh net sans corruption, batteur fluide, pas de
chute de framerate liée au readback.

## Track U3 — Advection moins diffusive (vagues qui durent) — MOYEN, fort impact

Réduire la diffusion de l'advection pour que les vagues gardent leur hauteur :
- **MacCormack / BFECC** par-dessus le semi-lagrangien existant (sur GPU, dans le pipeline
  compute) : advect avant (φ̂), advect arrière (φ̃ = advect(φ̂,−dt)), erreur e=(φ−φ̃)/2,
  corrigé φ̂+e **avec limiteur** (clamp aux min/max des 4 cellules sources) pour éviter les
  overshoots/instabilités. +1 buffer, +2/3 dispatches (cheap GPU).
- Appliquer à la hauteur ET à la vitesse advectées (`advect.comp`).
- Synergie : U2 (plus haute résolution) rend déjà les crêtes plus nettes (Δx plus petit) ;
  MacCormack est la vraie correction.
- Stabilité : moins de diffusion = moins de stabilisation → garder le wet/dry et, si besoin,
  une viscosité artificielle minime localisée. Tester la parité CPU/GPU si on porte aussi
  le CPU (sinon documenter que MacCormack est GPU-only et CPU = référence diffusive).

✅ Capture : avec le batteur, une crête traverse la zone profonde en gardant ~son amplitude
(plus de décroissance forte hors shoaling). Comparer avant/après (mêmes `kStepsPerShot`).

## Track U4 — Rendu de l'eau (visualisation) — MOYEN, fort impact visuel

Cible : `vshader.glsl` + `fshader.glsl` (programme `m_program`). Les water_*.glsl ne sont
pas utilisés par le fluide.
1. **Corriger le vecteur vue** : `vshader.glsl` `toCameraVector = cameraPos - worldPos.xyz`.
   Débloque Fresnel + spéculaire corrects.
2. **Fresnel** propre : mix réflexion/réfraction = `pow(1 - max(dot(viewDir, normal),0), 5)`
   (Schlick) au lieu du `refractivefactor` actuel.
3. **Couleur par profondeur** : on a `f_groundHeight` et `f_waterHeight`. Profondeur =
   `waterHeight` (colonne). Teinter peu profond→turquoise, profond→bleu marine, et monter
   le poids de teinte (0.1 → ~0.3–0.5) pour que la mer lise comme de l'eau.
4. **Écume** (le gros gain de lisibilité) : réactiver/améliorer `foamPattern`. Écume aux
   crêtes (forte `|f_velocity|` ou pente de normale) et au trait de côte (profondeur faible).
   Se branchera sur le flag de déferlement de la Phase 3 (écume sur les rouleaux).
5. **Spéculaire soleil** net + léger sun-glint ; amplifier l'effet des normales pour que les
   pentes de vagues accrochent la lumière (`waveVisibility` actuel trop doux).
6. **Toggle debug** (option) : wireframe ou couleur par hauteur pour le dev.

✅ Capture : depuis un angle rasant, les vagues du batteur sont nettement visibles (relief +
écume de crête), couleur d'eau crédible, reflets cohérents.

## Track U5 — Vagues déferlantes (Phase 3, `plan.md` §ÉTAPE 3) — HEADLINE

Construit sur U3 (vagues qui survivent) + U4 (écume/visibilité). Suivre `plan.md` §ÉTAPE 3 :
- **§A Détection des fronts** (Éq.4 : `|∇H|>tH` ET `∇H·u<0`) + critère depth-limited demandé
  (déferle quand profondeur locale < ~1.3 × hauteur de vague ; exposer le seuil 1.3 en knob).
  Champ `isWaveFront` + overlay rouge (gain visuel immédiat avant le reste). La détection
  gagne à passer en compute (cohérent avec le pipeline GPU).
- **§B–E** lignes de vague → nappes de particules (rouleau) → rendu du rouleau (écume) →
  couplage retour SWE. Remplace aussi le "wall-off" wet/dry actuel par un vrai traitement
  depth-limited au rivage (moins de sur-raidissement artificiel).

✅ Capture : les vagues du batteur shoalent en arrivant sur la plage et déferlent près du
rivage (rouleau + écume), sans explosion.

---

## Ordre recommandé

1. **U1** (trivial, débloque tout le reste) puis **U4 #1 (fix vecteur vue)** — gains immédiats.
2. **U4** complet (voir les vagues) — paye tout de suite, indépendant.
3. **U3** (les vagues durent) — corrige la plainte "réduit trop vite".
4. **U2** (slider + batteur GPU) — monter en détail sans goulot.
5. **U5 / Phase 3** (déferlement) — la feature phare, profite de U3+U4.

U1, U3, U4 sont indépendants ; U2 dépend de U1 (+ batteur GPU pour la perf) ; U5 profite de
U3+U4. Chaque track : branche dédiée, build propre + capture concluante avant la suivante,
parité GPU/CPU surveillée (sauf si une passe devient GPU-only, à documenter).

## Knobs déjà en place
`m_wavePhaseSpeed` (fréquence), `m_waveAmplitude` (hauteur), `m_waveInletDepth` (largeur
bande) dans `headers/SWEFluid.h`. `kStepsPerShot` (capture) dans `glwidget.cpp`. Seuil
déferlement 1.3 à exposer en Phase 3.
