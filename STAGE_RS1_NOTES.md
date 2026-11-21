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
