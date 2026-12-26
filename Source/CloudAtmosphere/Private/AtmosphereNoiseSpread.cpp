// AtmosphereNoiseSpread.cpp - Stage RS5: the cloud noise's spread per mip,
// measured once per volume (AtmosphereNoiseSpread.h, AtmosphereNoiseSpread.usf).

#include "AtmosphereNoiseSpread.h"

#include "CoreGlobals.h"
#include "Engine/Texture.h"
#include "UObject/ObjectKey.h"

#include "DataDrivenShaderPlatformInfo.h"
#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "RHI.h"
#include "RHIGPUReadback.h"
#include "RHIStaticStates.h"
#include "ShaderParameterStruct.h"
#include "TextureResource.h"

#include <atomic>

namespace
{
	/** Channel pairs per mip: xx xy xz xw yy yz yw zz zw ww. */
	constexpr int32 NoiseSpreadPairs = 10;

	/** Fixed point of the sums: a group's 64 squares are at most 64, and 4096
	 *  groups keep the worst total under 2^31 at this scale. */
	constexpr float NoiseSpreadFixedPoint = 1024.0f;

	/** Samples per axis at most: the stride grows past it. */
	constexpr int32 NoiseSpreadSamplesPerAxis = 64;

	/** Frames between polls of a readback in flight. */
	constexpr uint32 NoiseSpreadPollFrames = 4;
}

BEGIN_SHADER_PARAMETER_STRUCT(FAtmosphereNoiseSpreadParameters, )
	SHADER_PARAMETER_TEXTURE(Texture3D, SpreadVolume)
	SHADER_PARAMETER_SAMPLER(SamplerState, SpreadSampler)
	SHADER_PARAMETER(FUintVector4, SpreadSize)
	SHADER_PARAMETER(uint32, SpreadStride)
	SHADER_PARAMETER(float, SpreadScale)
	SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<int>, SpreadSums)
END_SHADER_PARAMETER_STRUCT()

class FAtmosphereNoiseSpreadCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FAtmosphereNoiseSpreadCS);

	using FParameters = FAtmosphereNoiseSpreadParameters;
	SHADER_USE_PARAMETER_STRUCT(FAtmosphereNoiseSpreadCS, FGlobalShader);

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

IMPLEMENT_GLOBAL_SHADER(FAtmosphereNoiseSpreadCS,
	"/Plugin/CloudAtmosphere/Private/AtmosphereNoiseSpread.usf", "MainNoiseSpreadCS", SF_Compute);

namespace
{
	/** One volume's measurement. The render thread writes Moments, Levels and
	 *  then State; the game thread reads them only once State says ready. */
	struct FSpreadMeasurement
	{
		enum : int32 { Idle = 0, InFlight = 1, Ready = 2, Failed = 3 };

		std::atomic<int32> State{ Idle };
		std::atomic<bool> bPollQueued{ false };

		/** Render thread only. */
		TUniquePtr<FRHIGPUBufferReadback> Readback;
		double Samples = 0.0;

		/** Per mip, the residual's second moments: written once, before State goes Ready. */
		double Moments[FCloudNoiseSpread::MaxMips][NoiseSpreadPairs] = {};
		int32 Levels = 0;

		uint64 LastPollFrame = 0;

		/** A readback still in flight when the map is torn down at exit is let
		 *  go, not freed: the RHI may already be gone. */
		~FSpreadMeasurement()
		{
			(void)Readback.Release();
		}
	};

	using FSpreadMeasurementRef = TSharedRef<FSpreadMeasurement, ESPMode::ThreadSafe>;

	/** Game thread only. */
	TMap<FObjectKey, FSpreadMeasurementRef>& Measurements()
	{
		static TMap<FObjectKey, FSpreadMeasurementRef> Map;
		return Map;
	}

	/** Dispatches the pass and its readback. Render thread. */
	void Dispatch_RenderThread(FRHICommandListImmediate& RHICmdList, FTextureResource* Resource,
		const FSpreadMeasurementRef& Measurement)
	{
		check(IsInRenderingThread());

		FTextureRHIRef Texture = Resource ? Resource->TextureRHI : FTextureRHIRef();
		TShaderMapRef<FAtmosphereNoiseSpreadCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));

		if (!Texture.IsValid() || !Shader.IsValid() || Texture->GetDesc().Dimension != ETextureDimension::Texture3D)
		{
			// Not loaded yet: the next request tries again.
			Measurement->State.store(FSpreadMeasurement::Idle);
			return;
		}

		const FRHITextureDesc& Desc = Texture->GetDesc();
		const FIntVector Size(Desc.Extent.X, Desc.Extent.Y, Desc.Depth);
		const int32 Levels = FMath::Clamp((int32)Desc.NumMips, 1, FCloudNoiseSpread::MaxMips);

		if (Levels < 2)
		{
			// No mips: the field reads mip 0 everywhere, and nothing is averaged away.
			Measurement->Levels = Levels;
			Measurement->State.store(FSpreadMeasurement::Ready);
			return;
		}

		const int32 Stride = FMath::Max(1, FMath::DivideAndRoundUp(Size.GetMax(), NoiseSpreadSamplesPerAxis));
		const FIntVector Samples(
			FMath::DivideAndRoundUp(Size.X, Stride),
			FMath::DivideAndRoundUp(Size.Y, Stride),
			FMath::DivideAndRoundUp(Size.Z, Stride));

		FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("CloudAtmosphere.NoiseSpread"));

		const uint32 Sums = (uint32)(FCloudNoiseSpread::MaxMips * NoiseSpreadPairs);

		FRDGBufferRef Buffer = GraphBuilder.CreateBuffer(
			FRDGBufferDesc::CreateBufferDesc(sizeof(int32), Sums), TEXT("CloudAtmosphere.NoiseSpread"));

		FRDGBufferUAVRef UAV = GraphBuilder.CreateUAV(Buffer, PF_R32_SINT);
		AddClearUAVPass(GraphBuilder, UAV, 0u);

		FAtmosphereNoiseSpreadParameters* P = GraphBuilder.AllocParameters<FAtmosphereNoiseSpreadParameters>();
		P->SpreadVolume = Texture;
		P->SpreadSampler = TStaticSamplerState<SF_Trilinear, AM_Wrap, AM_Wrap, AM_Wrap>::GetRHI();
		P->SpreadSize = FUintVector4((uint32)Size.X, (uint32)Size.Y, (uint32)Size.Z, (uint32)Levels);
		P->SpreadStride = (uint32)Stride;
		P->SpreadScale = NoiseSpreadFixedPoint;
		P->SpreadSums = UAV;

		FComputeShaderUtils::AddPass(GraphBuilder,
			RDG_EVENT_NAME("AtmosphereNoiseSpread %dx%dx%d, %d mips", Size.X, Size.Y, Size.Z, Levels),
			Shader, P, FComputeShaderUtils::GetGroupCount(Samples, 4));

		Measurement->Readback = MakeUnique<FRHIGPUBufferReadback>(TEXT("CloudAtmosphere.NoiseSpreadReadback"));
		AddEnqueueCopyPass(GraphBuilder, Measurement->Readback.Get(), Buffer, Sums * sizeof(int32));

		GraphBuilder.Execute();

		Measurement->Samples = (double)Samples.X * (double)Samples.Y * (double)Samples.Z;
		Measurement->Levels = Levels;
	}

	/** Reads the sums back once they have landed. Render thread: a readback is
	 *  locked there. */
	void Poll_RenderThread(const FSpreadMeasurementRef& Measurement)
	{
		check(IsInRenderingThread());

		Measurement->bPollQueued.store(false);

		FRHIGPUBufferReadback* Readback = Measurement->Readback.Get();

		if (!Readback || !Readback->IsReady())
		{
			return;
		}

		const int32 Sums = FCloudNoiseSpread::MaxMips * NoiseSpreadPairs;
		const int32* Data = static_cast<const int32*>(Readback->Lock(Sums * sizeof(int32)));

		if (!Data)
		{
			Measurement->Readback.Reset();
			Measurement->State.store(FSpreadMeasurement::Failed);
			return;
		}

		const double Norm = 1.0 / (FMath::Max(Measurement->Samples, 1.0) * (double)NoiseSpreadFixedPoint);

		for (int32 Mip = 0; Mip < FCloudNoiseSpread::MaxMips; ++Mip)
		{
			for (int32 Pair = 0; Pair < NoiseSpreadPairs; ++Pair)
			{
				Measurement->Moments[Mip][Pair] = (double)Data[Mip * NoiseSpreadPairs + Pair] * Norm;
			}
		}

		Readback->Unlock();
		Measurement->Readback.Reset();

		Measurement->State.store(FSpreadMeasurement::Ready);
	}

	/** The blended noise's variance at a mip: W' C W / |W|^2, C from the ten pairs. */
	double BlendedVariance(const double (&Pairs)[NoiseSpreadPairs], const FVector4f& W)
	{
		const double X = W.X, Y = W.Y, Z = W.Z, A = W.W;

		const double Quadratic =
			X * X * Pairs[0] + Y * Y * Pairs[4] + Z * Z * Pairs[7] + A * A * Pairs[9]
			+ 2.0 * (X * Y * Pairs[1] + X * Z * Pairs[2] + X * A * Pairs[3]
				+ Y * Z * Pairs[5] + Y * A * Pairs[6] + Z * A * Pairs[8]);

		return FMath::Max(Quadratic / FMath::Max(X * X + Y * Y + Z * Z + A * A, 1e-12), 0.0);
	}
}

FCloudNoiseSpread CloudNoiseSpread::Get(UTexture* Volume, const FVector4f& Weights)
{
	check(IsInGameThread());

	FCloudNoiseSpread Out;

	if (!Volume)
	{
		return Out;
	}

	TMap<FObjectKey, FSpreadMeasurementRef>& Map = Measurements();
	const FObjectKey Key(Volume);

	if (!Map.Contains(Key))
	{
		Map.Add(Key, MakeShared<FSpreadMeasurement, ESPMode::ThreadSafe>());
	}

	const FSpreadMeasurementRef Measurement = Map.FindChecked(Key);
	const int32 State = Measurement->State.load();

	if (State == FSpreadMeasurement::Idle)
	{
		FTextureResource* Resource = Volume->GetResource();

		if (Resource)
		{
			Measurement->State.store(FSpreadMeasurement::InFlight);
			Measurement->LastPollFrame = GFrameCounter;

			ENQUEUE_RENDER_COMMAND(CloudNoiseSpreadDispatch)(
				[Resource, Measurement](FRHICommandListImmediate& RHICmdList)
				{
					Dispatch_RenderThread(RHICmdList, Resource, Measurement);
				});
		}

		return Out;
	}

	if (State == FSpreadMeasurement::InFlight)
	{
		if (GFrameCounter - Measurement->LastPollFrame >= NoiseSpreadPollFrames && !Measurement->bPollQueued.exchange(true))
		{
			Measurement->LastPollFrame = GFrameCounter;

			ENQUEUE_RENDER_COMMAND(CloudNoiseSpreadPoll)(
				[Measurement](FRHICommandListImmediate&)
				{
					Poll_RenderThread(Measurement);
				});
		}

		return Out;
	}

	if (State != FSpreadMeasurement::Ready)
	{
		return Out;
	}

	// Equal weights where the blend gives none.
	const FVector4f W = (FMath::Abs(Weights.X) + FMath::Abs(Weights.Y) + FMath::Abs(Weights.Z) + FMath::Abs(Weights.W) > 1e-6f)
		? Weights : FVector4f(1.0f, 1.0f, 1.0f, 1.0f);

	const int32 Levels = FMath::Clamp(Measurement->Levels, 1, FCloudNoiseSpread::MaxMips);

	double Variance[FCloudNoiseSpread::MaxMips] = {};

	for (int32 Mip = 1; Mip < Levels; ++Mip)
	{
		Variance[Mip] = BlendedVariance(Measurement->Moments[Mip], W);
	}

	// Past the volume's last mip, all of its variance is gone: the coarsest's.
	for (int32 Mip = Levels; Mip < FCloudNoiseSpread::MaxMips; ++Mip)
	{
		Variance[Mip] = Variance[Levels - 1];
	}

	for (int32 Mip = 0; Mip < FCloudNoiseSpread::MaxMips; ++Mip)
	{
		Out.StdPerMip[Mip] = (float)FMath::Sqrt(Variance[Mip]);
	}

	// The correlation length: where half the variance has gone, between mips.
	const double Total = Variance[FCloudNoiseSpread::MaxMips - 1];
	Out.CorrelationLog2 = (float)(Levels - 1);

	if (Total > 0.0)
	{
		for (int32 Mip = 1; Mip < Levels; ++Mip)
		{
			if (Variance[Mip] >= 0.5 * Total)
			{
				const double Below = Variance[Mip - 1];
				const double Span = FMath::Max(Variance[Mip] - Below, 1e-12);

				Out.CorrelationLog2 = (float)((Mip - 1) + FMath::Clamp((0.5 * Total - Below) / Span, 0.0, 1.0));
				break;
			}
		}
	}

	Out.bValid = true;

	return Out;
}
