#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Engine/EngineBaseTypes.h"
#include "TerrestrialShadowMap.h"
#include "FlowSimTypes.h"
#include "FlowSimSubsystem.generated.h"

class FFlowSimulation;
class UFlowSnapshot;
class UTextureRenderTarget2D;
class UTextureRenderTarget2DArray;
class UWorld;

/** Game-thread driver for the flow sim.
 *
 *  A WORLD SUBSYSTEM, NOT A SCENE VIEW EXTENSION: a planet's weather is world
 *  state, and a view extension would step the sim once per viewport, reflection
 *  capture or PIE window. The work is enqueued from the game tick in its own
 *  command list rather than inside the scene's render graph.
 *
 *  THE CONFIG IS RE-READ EVERY TICK, so the asset can be tuned live. Only the
 *  grid dimensions are latched; changing those reallocates and re-seeds.
 *
 *  ONE SIM, MANY PLANETS. Atmospheres claim the sim every tick; the nearest
 *  drives it, and the others draw the field copy they kept when they last did.
 *  The render targets are created at run time, sized to the running grid.
 *
 *  PITFALL: BlueprintType is load-bearing. K2Node_GetSubsystem only offers
 *  classes marked with it; without it every BlueprintCallable member below is
 *  unreachable. */
UCLASS(BlueprintType)
class CLOUDATMOSPHERE_API UFlowSimSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	// -- UWorldSubsystem ----------------------------------------------------

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	// -- FTickableGameObject ------------------------------------------------

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableInEditor() const override { return true; }
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	// -- Shadow bake --------------------------------------------------------

	/** Queue one cloud shadow map for this frame. Called by each planet every
	 *  tick; consumed by the next Tick and not retained. False when unusable.
	 *  HOSTED HERE FOR ORDERING: sharing the tick puts the flow texture's write
	 *  before the bake's read. It holds no state and runs whether or not the sim
	 *  runs. ONE MAP PER PLANET, NOT PER VIEW: a second viewport shares the
	 *  first's camera-derived layer fades. */
	bool RequestShadowBake(const FTerrestrialShadowParams& InParams);

	// -- Ownership ----------------------------------------------------------

	/** Bids for the sim this frame with the claimant's active config; called by
	 *  each claiming atmosphere every tick and resolved as the next frame starts.
	 *  The nearest claimant drives the sim until another is nearer by a margin. A
	 *  new owner or config restarts the sim from that config's InitialState, after
	 *  the outgoing owner's field is copied into the Keep target it bid with.
	 *  AN OWNER'S CONFIG WINS: it overrides FlowSim.Start on the next frame. */
	void ClaimSimulation(const UObject* Claimant, UFlowSimConfig* InConfig, double Distance,
		UTextureRenderTarget2DArray* Keep);

	/** Moves the running sim from From to To without a restart, when Claimant
	 *  drives it under From, and Claimant's bids this frame from From to To: a
	 *  config replaced by its runtime copy. */
	void AdoptConfig(const UObject* Claimant, UFlowSimConfig* From, UFlowSimConfig* To);

	/** Gives up the sim if Claimant drives it, stopping the sim until the next
	 *  bid; bKeepField copies its field into its Keep target first. */
	void ReleaseClaim(const UObject* Claimant, bool bKeepField);

	bool IsOwner(const UObject* Claimant) const { return Claimant && Owner.Get() == Claimant; }

	/** The atlas the sim writes and the field reads; null until the sim first steps. */
	UTextureRenderTarget2DArray* GetFlowTarget() const { return FlowTarget; }

	/** The debug view, one texel per cell, while bDebugView is on; null otherwise. */
	UTextureRenderTarget2D* GetDebugTarget() const;

	/** Takes, once, the display time and config a claimant's kept field was at.
	 *  False when nothing was kept for it since the last call. */
	bool TakeKeptClock(const UObject* Claimant, double& OutTime, UFlowSimConfig*& OutConfig);

	// -- Control ------------------------------------------------------------

	/** Begin stepping against this config. Always reseeds, or restores the
	 *  config's InitialState when it has one. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	void StartSimulation(UFlowSimConfig* InConfig);

	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	void StopSimulation();

	/** Discard the field and re-seed, or re-upload InitialState if one is set. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	void ResetSimulation();

	/** Capture the live state into a snapshot asset. BLOCKS on the GPU (flush,
	 *  readback, a few megabytes copied): an authoring operation, not a runtime one.
	 *  Refused, and logged, until the sim steps after a start or reset. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	bool SaveSnapshot(UFlowSnapshot* Target);

	/** Queue N substeps, run at up to 64 a frame in place of the clock's own
	 *  steps; a paused sim stays paused after them. An unpaused spin-up runs
	 *  first; within a paused one they run at the spin-up step and count toward
	 *  it, and those past its end run at the running step. A reset drops them. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	void StepOnce(int32 NumSteps = 1);

	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	bool IsSpinningUp() const { return StepsCompleted < SpinUpTarget; }

	/** Stage A11: the sim's render-thread object, for a render command that reads its state
	 *  (FFlowSimulation::AddClimateCapturePass_RenderThread). Use it only from render commands
	 *  enqueued while the subsystem lives: its deletion is enqueued after them. */
	FFlowSimulation* GetSimulation() const { return Simulation; }

	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	bool IsRunning() const { return bRunning; }

	/** The config the sim steps against, whichever caller started it; null
	 *  before the first start. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	UFlowSimConfig* GetConfig() const { return Config; }

	/** Stage RS3: a multiplier on the config's SimSpeed, set at run time by a
	 *  game that keeps its own clock (a time scale, a day length), so the
	 *  weather keeps its pace without writing the config asset. 1: the config's
	 *  speed, as before; 0 freezes the sim, as SimSpeed 0 does. Every use of
	 *  SimSpeed takes it: the steps per frame and a kept field's spin. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	void SetTimeScale(float InTimeScale) { TimeScale = FMath::Max(InTimeScale, 0.0f); }

	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	float GetTimeScale() const { return TimeScale; }

	/** The sim time a second of world time runs: the config's SimSpeed times the
	 *  time scale. 0 without a config. */
	float GetEffectiveSimSpeed() const { return Config ? FMath::Max(Config->SimSpeed, 0.0f) * TimeScale : 0.0f; }

	/** Simulated time elapsed. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	float GetSimulatedTime() const { return (float)SimulatedTime; }

	/** Sim time of the state the output shows, one step or less behind
	 *  GetSimulatedTime; anything animated alongside the field clocks off this.
	 *  The sim steps before actors tick, so actors read the state this frame renders.
	 *  PITFALL: READ BEFORE THE STEP, IT LAGS THE RENDERED FIELD BY A FRAME, and at
	 *  high SimSpeed the noise phases miss zero where the sim resets them, snapping
	 *  the field. Double: reduce any phase from it before narrowing to float. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	double GetDisplayTime() const { return SimulatedTime - (1.0 - StateBlend) * CurrentStep; }

	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	int64 GetStepsCompleted() const { return StepsCompleted; }

	/** Stage T5a: how long the climate's means (UFlowSimConfig::ClimateTurnovers) have run past
	 *  the spin-up, in turnovers of sim time (0 while spinning up), since the reset or restore that
	 *  started them. */
	double GetClimateTurnovers() const;

	/** Stage T5b: the climate window has run and its snapshot is held (UFlowSimConfig::
	 *  bClimateSnapshot), until the next reset. */
	bool IsClimateSnapshotReady() const { return ClimateWindowEnd >= 0 && StepsCompleted >= ClimateWindowEnd; }

	/** Stage T5b: the running state has a climate window (it was reset with bClimateSnapshot on;
	 *  the config's flag changed since applies at the next reset). */
	bool HasClimateWindow() const { return ClimateWindowEnd >= 0; }

	/** Stage T5b: counts the resets, each a new climate window: a reader takes each window's
	 *  snapshot once. */
	uint32 GetClimateWindowSerial() const { return ClimateWindowSerial; }

	/** R2 (K2): the running window no longer counts (no snapshot from it; a new serial), without
	 *  a reset: a restart deferred to the claims' resolve (a new config next frame) must not let
	 *  the outgoing config's window, ending meanwhile, pass for the new seed's. */
	void InvalidateClimateWindow()
	{
		ClimateWindowStart = -1;
		ClimateWindowEnd = -1;
		ClimateWindowSerial++;
	}

	/** Stage T5b: whether any planet drives the sim. */
	bool HasOwner() const { return Owner.IsValid(); }

	/** Stage T5b: whether the sim steps (running, and not paused by its config or an override). */
	bool IsAdvancing() const;

	/** Steps the last frame took: the cost readout for SimSpeed. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	int32 GetStepsLastFrame() const { return LastSubsteps; }

	/** Current Courant number: peak rate * step * GridLongitude / 2pi, at the
	 *  step the last frame took. Above 0.33 the numerical diffusion becomes a
	 *  real dissipation term, so it is worth watching when tuning DragRate. */
	UFUNCTION(BlueprintCallable, Category = "Flow Sim")
	float GetCourant() const;

	/** The params, derived values included, the next frame builds at the last
	 *  frame's step. False with no config. For inspection only. */
	bool GetRunningParams(FFlowSimParams& OutParams) const
	{
		if (!Config)
		{
			return false;
		}

		BuildParams(OutParams, CurrentStep);
		return true;
	}

private:
	/** Steps the sim ahead of every actor's tick; Tick steps instead on a frame
	 *  that has no actor ticks. */
	void OnPreActorTick(UWorld* InWorld, ELevelTick TickType, float DeltaTime);

	/** Stage RS4: the bakes requested after Tick, from actors in the late tick
	 *  groups (TG_PostUpdateWork, TG_LastDemotable), go out after every actor's
	 *  tick and before the frame renders. Tick has already sent the ones before
	 *  it; this sends the rest. */
	void OnPostActorTick(UWorld* InWorld, ELevelTick TickType, float DeltaTime);

	/** Once per frame: resolves claims, auto-starts if unclaimed, then StepSimulation. */
	void Advance(float DeltaTime);

	/** One atmosphere's bid; see ClaimSimulation. */
	struct FSimClaim
	{
		TWeakObjectPtr<const UObject> Claimant;
		TWeakObjectPtr<UFlowSimConfig> Config;
		double Distance = 0.0;
		TWeakObjectPtr<UTextureRenderTarget2DArray> Keep;
	};

	/** The bids made since the last frame started. */
	TArray<FSimClaim> Claims;

	/** The atmosphere driving the sim, and where its field is kept when it stops. */
	TWeakObjectPtr<const UObject> Owner;
	TWeakObjectPtr<UTextureRenderTarget2DArray> OwnerKeep;

	/** True once any atmosphere has claimed the sim: the auto-start is for
	 *  worlds with none. */
	bool bEverClaimed = false;

	/** Frames advanced, so the auto-start waits a frame for the first bids. */
	int32 FramesAdvanced = 0;

	/** Picks this frame's owner from the last frame's bids, keeps the outgoing
	 *  owner's field and restarts the sim on a change of owner or config. */
	void ResolveClaims();

	/** Copies the flow atlas into Keep, sizing Keep to match, and records the
	 *  clock the copy holds for KeptFor. */
	void KeepFlow(UTextureRenderTarget2DArray* Keep, const UObject* KeptFor);

	/** Kept clocks not yet taken: the display time and the config. */
	struct FKeptClock
	{
		double Time = 0.0;
		TWeakObjectPtr<UFlowSimConfig> Config;
	};

	TMap<TWeakObjectPtr<const UObject>, FKeptClock> KeptClocks;

	/** The sim's half of the frame. Every early-out here is a reason the field
	 *  should not advance, which is why the bake is not inside it. */
	void StepSimulation(float DeltaTime);

	FDelegateHandle PreActorTickHandle;
	FDelegateHandle PostActorTickHandle;

	/** Set by OnPreActorTick, cleared by Tick. */
	bool bSteppedThisFrame = false;

	/** Drains ShadowRequests into one render command each. */
	void BakeShadowMap();

	/** This frame's bakes, one per planet, cleared on consumption; each request
	 *  names its own destination, so none is keyed by requester. */
	TArray<FTerrestrialShadowParams> ShadowRequests;

	/** Builds the flat render-thread snapshot at a step. False without a config
	 *  or before the flow target exists, and the params then lack its resource. */
	bool BuildParams(FFlowSimParams& OutParams, float Step) const;

	/** Creates the render targets on first use and sizes them to the grid.
	 *  Returns false without a config. */
	bool PrepareTargets();

	UPROPERTY(Transient)
	TObjectPtr<UFlowSimConfig> Config;

	/** Stage RS3: SetTimeScale's multiplier on SimSpeed. */
	float TimeScale = 1.0f;

	/** The cube atlas the sim resamples its output onto, RGBA16F with
	 *  4 * LayerCount slices; see FlowField.ush. */
	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2DArray> FlowTarget;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> DebugTarget;

	FFlowSimulation* Simulation = nullptr;

	/** Hands the render thread the InitialState payload, if usable. True when a
	 *  restore was queued, so the caller can skip spin-up. */
	bool QueueInitialState();

	/** Consults UFlowSimSettings and starts if this world type wants it. Runs from
	 *  the second frame: Initialize is too early to resolve soft references
	 *  reliably, and by then the first frame's atmospheres have bid. */
	void TryAutoStart();

	/** Logs any setting that is authored but currently has no effect: an inert
	 *  parameter raises no error and looks applied in the details panel. */
	void ReportInertSettings() const;

	/** Logs the speed, the steps it takes per frame at 60 fps, and the Courant
	 *  numbers at that step. Reported, never enforced. */
	void ReportCourant() const;

	/** Logs the stack's mode wave speeds, how far the thermal shear is past the
	 *  point storms grow at, and warns when the balanced interfaces reach the
	 *  edge of the stack. */
	void ReportStack() const;

	bool bTriedAutoStart = false;

	/** The last frame's step, at which the Courant number and params are read. */
	float CurrentStep = 1e-5f;

	/** Sim time owed past the latest state, under one step. */
	float PendingTime = 0.0f;

	/** Output blend between the last two states; see FFlowSimParams::StateBlend. */
	float StateBlend = 1.0f;

	int32 LastSubsteps = 0;

	/** 0 normal, 1 past FlowSimStep::WarnPerFrame, 2 at the hang guard. Logged
	 *  when it changes. */
	int32 StepLoadLevel = 0;

	/** Double precision: a float stops resolving a small step within hours. */
	double SimulatedTime = 0.0;
	int64 StepsCompleted = 0;

	/** Stage T5a: SimulatedTime at the reset or restore that started the climate's means, and
	 *  the turnovers of spin-up ahead of them then. */
	double ClimateStartTime = 0.0;
	double ClimateSpinUpTurnovers = 0.0;

	/** Stage T5b: the climate window's steps [Start, End), the spin-up's last (-1: none), and
	 *  the resets' count. */
	int64 ClimateWindowStart = -1;
	int64 ClimateWindowEnd = -1;
	uint32 ClimateWindowSerial = 0;

	/** The step clock, FFlowSimParams::AnchorTime and AnchorStep at ClockStep:
	 *  re-anchored at the current time when the step changes, and at zero
	 *  ClockStep after a reset or restore. */
	double ClockAnchorTime = 0.0;
	int64 ClockAnchorStep = 0;
	float ClockStep = 0.0f;

	/** The grid the running state was reset at. A config grid that differs
	 *  resets the sim, since the state is reallocated either way. */
	FIntVector RunningGrid = FIntVector::ZeroValue;

	/** Substeps to run before free-running. Set from SpinUpTurnovers at each
	 *  reset that seeds; zero after a restore. */
	int32 SpinUpTarget = 0;

	/** Manual steps queued by StepOnce, honoured even while paused. */
	int32 PendingManualSteps = 0;

	bool bRunning = false;
};