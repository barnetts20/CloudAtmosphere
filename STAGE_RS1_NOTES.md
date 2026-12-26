# Stage RS1: real-scale planets, the galaxy march's lessons in the cloud march

Owner's approval, 2026-11-19 14:24 (Unified Universe, D-295): "Yes we can apply our lessons learned at this point to cloudatmosphere". Context: Unified Universe's planets run at real scale (the home planet 5,142 km), where the clouds read too thick, streaked and grainy (Unified Universe Docs/SHIPS_PLANETS.md §12).

## What changed

Two march handles in the actor's Sampling group (Advanced Graphics). Their class defaults keep the march exactly as it was; Unified Universe turns them on for its planets.

- **`StepFootprint`** (0, about 0.5 to use; no cost). A cloud sample's noise mips follow max(the pixel's width, StepFootprint × its step's length) instead of the pixel's alone (`AtmosphereMarch.ush`, `PixelFootprint`). Detail finer than a step is read as its mean, so a long step blurs it instead of drawing it at one random point (grain). From the galaxy march, D-265: "the fade is the step's".
- **`StepTaps`** (1, 2 to 8 to use; one field read per extra tap). A coarse cloud step reads the field at that many points spread over its run, at the step's own jitter, and averages the density (material and the rest density-weighted); the light, the air and the depth are still read once. Entry refinement substeps take one read. From the galaxy march, D-262 (paradigm C): there, 4 taps took the per-pixel error from 3.1% to 0.7% for 1.9× the march time. Not measured on the clouds.

Plumbing: `FAtmosphereSamplingParams` → `FAtmosphereMarchParams` (`FillMarchParams`) → `FAtmosphereCommonParameters` (`FillCommonParameters`) → the march's globals beside `LatticeGrowth` (`AtmospherePlan.ush`; `ATMO_MAX_STEP_TAPS` 8). The bake is untouched (it averages its texel's footprint already, and its lattice is shared by every pixel).

## Thin shells (no core change)

Unified Universe sets a real-scale shell per planet through the seeded actor's `Locks` (`Planet.HeightScale`, `Shape.CloudThickness`): the atmosphere's depth from the planet's scale height (60 km at Earth's gravity and temperature, ×T/g), so 0.015 of the radius on its home planet, and a weather layer of 12 km on the same scale. That is below the harness's 0.03–0.05 floor ("thinner shells lengthen grazing chords the bake doesn't shorten") and above the shadow map's precision floor (~0.005). What to watch: the bake's grazing chords in thickness units grow as HeightScale^-1/2 (about 2.2× from 0.05 to 0.01), so at low sun its budgeted steps are coarser; `ATMO_BAKE_MAX_STEPS` (256) is the handle if low-sun shadows go soft or blotchy.

## Not done

- Detail layers within a range of the camera with steps capped by their frequency (the galaxy's D-265/D-266 bubble): `DetailFadeNear`/`Far` already fade them; the step cap is not here.
- Strands: the flow stretches the noise along the wind (`Warp.WarpStretch`); a shaped coverage noise (a power over its mean, after GAMER) and erosion by warped detail would break streaks. A tune first.
- No offline check exists for these shaders here: verified only by the owner's build and eye (Unified Universe REVIEW_TONIGHT §107, UE-106).

## Stage RS2: the atmosphere's output for later passes

Owner, 2026-11-19 14:42 (Unified Universe): "stars are too visible on the day side of the planet; stars and sky are visible through the clouds where the clouds should be opaque". Unified Universe draws its stars after the upscaler (sub-pixel points would shimmer under TSR), so after this plugin's composite: over the clouds and the day sky. `CloudAtmosphere_GetViewOutput(GraphBuilder, View, Color, Tint, Rect)` (`AtmosphereViewExtension.h`) hands later passes in the same graph this frame's resolved output for the view: Color rgb the in-scattered light (unexposed), a the green transmittance; Tint r and g the red and blue; texel (0, 0) at the composited scene colour's `Rect.Min`. The extension records it after its composite (`CloudAtmosphereViewOutputs::Publish`, render thread, matched by graph, view and frame). No change to what this plugin draws.

## Test

1. Build. In a level with an atmosphere actor, Advanced Graphics > Sampling: StepFootprint 0 and StepTaps 1 look exactly as before (A/B).
2. StepFootprint 0.5: inside and above the deck, distant cloud is smoother, near cloud unchanged; no cost (`CloudAtmosphere.MarchSweep` or `stat gpu`).
3. StepTaps 2 / 4 / 8: grain falls, most at grazing views and far cloud; the march's time rises (MarchSweep at each).
4. HeightScale 0.015, CloudThickness 0.2 (a real-scale shell on a 5,000 km planet): low sun, the shadows and the terminator.

## Stage RS3: far cloud as the mean of the cloud; the sim on a game's clock

Owner, 2026-11-19 17:26 (Unified Universe): "distant cloud ... from far away becomes consumed by artifacting" (round blobs over the whole disc), and "time scale needs to apply to cloud speed factors as well".

- **`Sampling.NoisePrefilter`** (0 off, bit for bit; Unified Universe sets 0.2). Once the footprint reaches the structure volume's base octaves (far views, and the shadow map's outer levels), coverage and erosion cut the smooth base noise into round blobs: the threshold of the mean noise, not the mean of the thresholded noise (the PITFALL `TR_NoiseLod` already names). The field now takes the mean over the octaves the mip removed: their spread, `NoisePrefilter × 2^(Lod − the coarsest mip)` (`TR_PrefilterSpread`: an fBm's removed spread doubles each mip), and three-point Gauss-Hermite in the noise (the read value and ±√3 spreads, weights 4/6, 1/6, 1/6) through the whole density chain, the step's profile mean included (`TR_StepMeanDensity`, factored out of `TR_DensityInColumn`). Below a spread of 0.01 it is skipped (near views pay nothing); above, two more evaluations of the density's closed form per structure read, no extra fetches. One packer (`NoisePrefilter` in `FTerrestrialFieldParameters`, in the shadow key), so the bake and the march agree. Live handles: `r.CloudAtmosphere.NoisePrefilterScale` (1; 0 off everywhere) and `r.CloudAtmosphere.NoisePrefilterMipShift` (0; −1 starts it a mip nearer).
- **`UFlowSimSubsystem::SetTimeScale`** (1, as before). A multiplier on the config's `SimSpeed`, set at run time, so a game with its own clock keeps the weather's pace without writing the config asset: the steps per frame (`GetEffectiveSimSpeed`), the logs, and a kept field's spin. Unified Universe sets it so the sim's day (4π / PlanetaryVorticity) is the planet's solar day on its universe clock, and locks `Planet.SpinRatio` 0 on its planets: they turn themselves now, and the field's frame is the planet's.

### Test (RS3)

1. `r.CloudAtmosphere.NoisePrefilterScale 0`: far cloud as before (the blobs); 1: soft, even cloud far off, near cloud unchanged; `stat gpu` both ways.
2. A level without Unified Universe: the sim runs as before (time scale 1).


## Stage RS4: the cloud shadow under a turning light and from far away

Owner, 2026-11-19 21:59 (Unified Universe, the planet's day on its clock; screenshots from orbit at time scale 0): "there is definitely an issue with the shadowmaps it flickers around in chunks while i transit around it in flight mode and has the issue with sunrise/sunset and fast speed scales". Shaders only; nothing in the bake or its schedule changes.

- **From far away: the footprint's level of detail.** Levels 1 and 2 are centred on the camera's projection along the light, snapped to their texels, rebaked a few frames apart as the camera moves. From orbit that projection lands anywhere on the disc (at the limb from the terminator side), so the sharper inner windows, and level 2's detail grain, sat in a patch of the view that hopped at each rebake. The read now takes a finer level only where the level outside it is too coarse for the pixel: all of it where that level's texel is 2 pixel footprints or more, none at 1 (`AtmoShadow_FinerUse`, `ATMO_SHADOW_LOD_START`/`END`), by distance alone, so it does not move with the windows. From the ground nothing changes (the footprints there are far below a texel). At 1080p and a 90° view, with the default radii and a 1024 map, level 2 hands to level 1 between about 0.3 and 0.6 planet radii from the camera and level 1 to level 0 between about 0.85 and 1.7, and a level with no share is not fetched (cheaper from orbit). The march's reader carries the view (`AtmoShadow_SetView`: the camera planet-local and `Atmo_PixelAngle`); geometry's shadow uses that reader too (`AtmoShadow_SurfaceOptDepthWith`), so the ground under the clouds takes the same levels. A reader without a view (MakeReader alone) reads as before.
- **Under a turning light: the light's pivot.** Each level is read in the light it was baked with (rightly: its basis and depths are that light's), and a level is refreshed about every 12 frames at the default schedule. With the planet's day on a game clock the light turns continuously, so each level held its shadows where the sun was when it was baked and stepped them on at each rebake, the levels a few frames apart from each other: chunks. At low sun a ground shadow lies tens of kilometres from its cloud and moves by that much over a small turn, so sunrise, sunset and a fast clock showed it most. A point below the deck's middle is now read behind its pivot, `LocalPos + (L − LevelL) d`, d the distance along the current light to the deck's middle (`AtmoShadowFrame::PivotRadius`, CloudBase + ½ CloudThickness; whole under the lowest base, `PivotBase`, easing to 0 at the middle; none on the deep deck): the level's ray through that point crosses the deck where the current light's ray does, so ground and low-cloud shadows move with the sun between bakes and the levels agree. What is left is the cloud's own motion between bakes, the path's small change of slant, and the bake's history (still reprojected without the pivot, at its small weight).

- **A bake a frame late (found on the owner's first test, 2026-11-20 08:49: "the shadow portion of it (ground shadow from clouds) flickers in then immediately disappears on a frequent interval while flying around or the speed scale is high").** `UFlowSimSubsystem` sends the frame's bake requests in its Tick (a tickable object, after the actor tick groups up to TG_PostPhysics). An atmosphere whose host ticks it later (Unified Universe ticks its planets and their parts in TG_PostUpdateWork, so they read the planet where it is this frame) requested after that: its request waited for the next frame's Tick, while `CommitShadowBake` had already recorded the new camera and light and the march was packed with them. Each finished level was therefore read for one frame at its new camera and light over its old texels: a shadow flashing in the wrong place at every rebake (every few frames) whenever the camera or the sun moved. The subsystem now also sends any requests left after all actors have ticked (`OnWorldPostActorTick`, before the frame renders and after the sim's step in `OnWorldPreActorTick`), so a request goes out in the frame it was made from any tick group.

### Test (RS4)

0. In flight and at a fast clock: no shadow flashing in for a frame and gone (the late bake). `r.CloudAtmosphere.ShadowBake.Log 1` logs each level's rebake.
1. From orbit (2-3 planet radii), fly around the planet at time scale 0: no patches flickering across the disc. `r.CloudAtmosphere.March.Ablate 8192`: the old reads, for comparison.
2. On the ground and in low flight at sunrise and sunset, then at a fast clock (a day a minute): the cloud shadows sweep smoothly instead of stepping in chunks. `r.CloudAtmosphere.March.Ablate 16384`: the old reads.
3. Midday on the ground: no visible change from RS3 (both corrections are near zero there).
4. `stat gpu`: the march about as before on the ground, a little cheaper from orbit.

## Stage RS5: far cloud by its light, the noise's spread measured

Owner, 2026-11-21 09:33 (Unified Universe): "what about the cloud layer at a distance? The bug where it loses the correct cloud shapes and goes white with circular cutouts?" RS3's prefilter was on in the owner's last run (`prefilter 0.20` in the log) and did not fix it. Owner's approval for this stage: "Both, staged (Recommended)" (Unified Universe D-307).

**What was wrong (measured offline, Unified Universe `farcloud/slab.py`).** Two things, the second the main one.

- **RS3's spread was far too small at middle distances.** Its law, `NoisePrefilter × 2^(Lod − coarsest)`, spreads a noise's variance evenly from the texel to the whole volume. Cloud noise holds most of its variance at its base octave, so the middle mips take out far more than the law says: at the home planet's scale the law gave ~0.02 at 10 radii, where a base-octave noise has ~0.15–0.2 gone.
- **The march exponentiates the mean density.** A pixel whose footprint holds several clouds and the gaps between them sees their transmittance averaged: half covered by opaque cloud is half clear. The march multiplies `exp(-density × step)`, so it takes the transmittance of the mean density, which is opaque wherever the footprint holds any thick cloud. RS3 made the mean density right, but it is the wrong quantity to exponentiate. The far deck turned solid white, clear only where no noise in the footprint made cloud: round holes on the coverage field. Offline, a 64-texel footprint: the true deck 55% cloud, the march 73% (white, round holes).

**What changed.**

- **The spread measured from the volume** (`AtmosphereNoiseSpread.h/.cpp/.usf`). Once per volume asset, a compute pass takes, for every mip L, the second moments of mip 0 about mip L read at the same point (trilinear, as the field reads), per channel pair, over a 64³ sample; a readback lands a few frames later. The CPU weighs the pairs by the genus blend's typical weights (the four genera's, each to unit length) into the blended noise's standard deviation per mip (`NoiseSpreadA`–`D`, mips 0–15, in the shadow key) and the correlation length, log2 texels where half the variance is gone. `TR_PrefilterSpread` reads the table once it is in (`NoisePrefilter.z`); until then, and with `r.CloudAtmosphere.NoiseSpreadMeasured 0`, RS3's law. RS3's own path (three nodes) uses the measured spread too.
- **The unresolved deck** (`Sampling.bUnresolvedCloud`, off by default; Unified Universe turns it on for its planets; `r.CloudAtmosphere.UnresolvedCloud` -1 per actor, 0 off, 1 on everywhere). Where the mips took out spread, `TR_UnresolvedDensity` replaces the density of the mean: the column's transmittance expected over the noise's spread (five-point Gauss-Hermite, the column's profile through its height, one noise read per column: the structure is columnar), a slanted chord counted as `1 + Slant × Across / Correlation` independent cells (`r.CloudAtmosphere.UnresolvedSlant` 0.25, fitted offline), and each step given the share of the column's `-ln T` its own mean density carries, so the steps through the column multiply back to that transmittance and the scattering, which takes out what it puts in, follows it. The share is 1 with no spread: near cloud is the field as before, bit for bit. The march hands the field fair-weather cloud's extinction and the view ray's slant per sample (`UnresolvedBeta`, `UnresolvedRadial`); the bake hands its own extinction (`AbsMax`) and the light ray's slant, so the outer shadow levels, whose texels are wider than a cloud, no longer shadow as if their whole footprint were cloud. Not on the deep deck.

**Offline (a supersampled slab against the march's model, 0–80° from the vertical, 2–96 texel footprints):** cloud seen within 0.01–0.04 of truth everywhere; the mean density's 0.3–0.5 over (0.79 against 0.40 straight down at 96 texels; 0.995 against 0.64 at 80°). Per pixel the error halves (one spread per mip for the whole volume, not each footprint's own: a second-moment mip chain would close the rest).

**Cost:** the measurement once per volume (a fraction of a millisecond, 64³ samples). Per far structure read, ten evaluations of the density's closed form (`TR_StepMeanDensity`) instead of RS3's three, no more fetches; nothing where the spread is under 0.01 (near cloud).

### Test (RS5)

1. Build (a new shader: `AtmosphereNoiseSpread.usf`; new pins in `FTerrestrialFieldParameters`). `r.CloudAtmosphere.UnresolvedCloud 1` in a level of your own (or Unified Universe's planets, on by default there).
2. Fly out from the deck to 5–50 planet radii: the cloud cover reads grey where it is broken and white where it is solid, with the weather's shapes, no solid white plate and no round holes. `r.CloudAtmosphere.UnresolvedCloud 0`: the old look, for comparison.
3. Grazing views of the deck from orbit (the limb): cloud thicker toward the limb, as it should be, but not a solid band. `r.CloudAtmosphere.UnresolvedSlant 0` / `1` brackets it.
4. The ground's cloud shadows seen from orbit: as broken as the cloud above them.
5. Near the deck and on the ground: no change (A/B with the CVar).
6. `stat gpu`: the march from orbit with the CVar 0 and 1.
