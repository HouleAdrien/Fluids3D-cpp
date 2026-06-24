Mode B Étape 2 : compositing feutré dalle FLIP ↔ lame d'eau SWE (faire disparaître la couture)

## Mission
L'**Étape 1** est faite : le solveur FLIP tient l'eau (RB-GS + contrôle de volume densité), il est
couplé à la SWE (wavemaker au bord mer), rendu en demi-res SSFR + lissage bilatéral (~26 ms), et la
dalle se remplit désormais **au niveau de la lame d'eau** (flush, pas au-dessus). MAIS la dalle reste
une **plaque discrète posée dans l'océan planaire** : il y a une **couture visible** au bord (rim,
discontinuité de hauteur/normale, et la lame bouge alors que la dalle est ~statique). L'Étape 2 — *la
moitié difficile* — est de **fondre ce bord** : que le volumétrique et la lame ne fassent plus qu'**une
seule surface d'eau continue**, sans rupture visible, en mouvement cohérent. Faire **1 → 2 → 3 dans
l'ordre**, valider chaque sous-étape par capture **KEEPOCEAN=1** (overlay dalle + lame) AVANT la suivante.

## État réutilisable (déjà en place)
- **Dalle centrée** sur la grille (recouvre la zone d'eau SWE). Remplie par colonne jusqu'à la surface
  de la lame (`sol + getWaterHeight`, −1 rayon). Cf. `seedParticles` dans `sources/TallCellFlip.cpp`.
- **Lame SWE** : surface `position.y = fluidHeight = waterHeight + ground` (cf. `scatter.comp`), accès
  CPU via `getWaterHeight/getWaterVelocity` (frais après `syncFieldFromGPU()`, public). Pas plate :
  surf ~14.5..20.7 (repos 18).
- **Surfaçage FLIP** : `flip_surface_fshader.glsl` (depth demi-res lissée → normales → fresnel/skybox,
  teinte par thickness, alpha). Compose sur le FBO cible par-dessus la scène déjà dessinée (la lame
  planaire EST dessinée avant si `m_flipSolo` est faux / `FLUIDS_FLIP_KEEPOCEAN=1`).
- **Wavemaker bord mer** (`flip_g2p.comp`, buffer inflow per-colonne `m_inflowBuf`, binding 9) : sait
  déjà lire la hauteur+vitesse SWE au bord. Base pour une condition aux limites dynamique.
- **Knobs env** : `FLUIDS_FLIP_{INGAIN,INLIFT,INBAND,VOLK,PPC,SMOOTHD,RADIUS,KEEPOCEAN}`.
- Mémoire projet : `modeb-flip-etape1-volume`, `modeb-flip-etape1-coupling`, `modeb-flip-etape1-render`.

## Contraintes
- Unités **physiques** (m, m/s). Ne pas casser le **Mode A** ni le rendu planaire. Code Mode B isolé.
- **ponytail** : le plus court qui marche. Le compositing est un problème d'**écran** (masque de
  fondu) AVANT d'être un problème de solveur — privilégier la passe de surfaçage, pas une ré-archi.
- Valider chaque sous-étape par **capture KEEPOCEAN=1** (sans ça on ne voit pas la couture).

## Test (capture overlay dalle + lame)
```
$env:FLUIDS_CAPTURE_DIR=".capture_e2"; $env:FLUIDS_BREAKMODE="1"; $env:FLUIDS_FLIP_KEEPOCEAN="1"
$env:FLUIDS_CAP_STEPS="20"; $env:FLUIDS_CAP_SHOTS="12"; $env:FLUIDS_CAP_RADIUS="70"; $env:FLUIDS_CAP_HEIGHT="22"
# build : qmake + mingw32-make -j8 dans build\ (cf. run.bat), lancer l'exe. Logs -> <dir>/log.txt.
```
Lire les PNG (la couture dalle↔lame doit s'estomper d'une sous-étape à l'autre).

---

## 1. CONTINUITÉ DE HAUTEUR DYNAMIQUE — la dalle suit la lame au bord ⟵ commencer ici
Au repos elles sont flush (Étape 1), mais quand la houle passe la lame monte/descend (±3.5 m) et la
dalle décroche. Imposer la lame comme **condition aux limites** sur la bande de bord de la dalle :
- Étendre l'échantillonnage SWE de per-colonne-bord-mer → **toute la frange** de la dalle (les
  `inletBand` cellules de CHAQUE bord, pas seulement le bord mer), ou tout le footprint 2D.
- Dans `flip_g2p` : pour les particules de la frange, **rappeler la surface vers la surface SWE**
  locale (déjà fait pour le bord mer via `inLift` ; généraliser aux 4 bords). La frange devient un
  raccord qui colle à la lame ; l'intérieur reste libre (déferle).
- **Critère** : en KEEPOCEAN, le bord de la dalle monte/descend AVEC la lame (plus de marche au bord).

## 2. FEATHER DU BORD — masque de fondu en espace écran
La discontinuité restante est visuelle (rim, alpha franc). Fondre :
- Donner à la passe de surfaçage un **poids de fondu** = distance au bord de la dalle (0 au bord → 1 à
  l'intérieur). Le calculer soit par un champ "distance au bord" semé dans la dalle (par colonne, peu
  cher), soit via la thickness (fines épaisseurs = bord → déjà ~dispo).
- **Cross-fade** : `alpha_FLIP *= feather`. Là où feather→0, c'est la lame planaire (dessinée dessous)
  qui transparaît → raccord continu au lieu d'un rim. Optionnel : mélanger aussi la **normale** FLIP
  vers la normale plate de la lame au bord (évite la cassure d'éclairage).
- **Critère** : plus de rim/halo au bord ; on ne voit pas où finit le volumétrique et où commence la lame.

## 3. MASQUER LA LAME SOUS LA DALLE (anti-double-surface / z-fight)
La lame planaire est dessinée AUSSI sous la dalle → deux surfaces d'eau qui se chevauchent (scintillement,
teinte doublée). Couper la lame là où la dalle prend le relais :
- À l'init de la dalle, marquer les cellules SWE couvertes par le footprint de la dalle comme **non
  dessinées** (réutiliser `cellToVertex = -1`, cf. `scatter.comp` / `m_mapBuf`) — ou un test de
  profondeur/masque au compositing. Garder une **bande de recouvrement** = la zone de feather (§2).
- **Critère** : une seule surface d'eau partout ; pas de z-fight ni de teinte doublée dans la zone dalle.

---

## Après l'Étape 2 (contexte, ne pas faire ici)
- Replacer la dalle sur la **zone de break** pour un vrai plongeant (le placement trait-de-côte retiré
  en Étape 1 ; à refaire en restant DANS la grille), une fois le raccord invisible.
- Étape 3 : particules diffuses spray/écume/bulles (Ihmsen 2012).
- *tall cells* pour le bulk profond si perf/mémoire.
- Passe debug finale sur les DEUX modes (défauts Mode A + ASSERT teardown capture).

## Références
- van der Laan, Green & Sainz 2009, *Screen Space Fluid Rendering with Curvature Flow*.
- NVIDIA (Green) GDC 2010, *Screen Space Fluid Rendering for Games* (compositing/feather).
- Chentanez & Müller 2011, *Real-time Eulerian water — restricted tall cell grid* (couplage hauteur).
- Plan : `PLAN_DEFERLEMENT.md`. Réf. SWE/rouleau : `ROLLER_AND_SWE.md`.
