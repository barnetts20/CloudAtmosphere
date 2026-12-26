// AtmosphereNoiseSpread.h - Stage RS5: how much of a cloud noise volume each of
// its mips averages away, measured once per volume on the GPU.
//
// The field reads its structure noise at the mip a pixel's footprint needs and
// takes the octaves the mip removed back out as a spread about the value read
// (TerrestrialDeck.ush: TR_PrefilterSpread, TR_UnresolvedDensity). That spread
// is a property of the volume, so it is measured from it: per mip, the second
// moments of mip 0 about the mip read at the same point, per channel pair
// (AtmosphereNoiseSpread.usf), weighed here by the genus blend the field uses.

#pragma once

#include "CoreMinimal.h"

class UTexture;

/** The blended structure noise's spread, mip by mip, and its correlation length. */
struct FCloudNoiseSpread
{
	/** Mips the table holds: TerrestrialDeck.ush reads entries 0-15. */
	static constexpr int32 MaxMips = 16;

	/** Standard deviation of mip 0 about mip L, in the noise's own 0-1 units;
	 *  0 at mip 0, the coarsest mip's value past the volume's last. */
	float StdPerMip[MaxMips] = {};

	/** log2, in texels, of the footprint at which the mips have taken out half
	 *  the noise's variance: the size of its features. */
	float CorrelationLog2 = 0.0f;

	/** False until the measurement's readback has landed. */
	bool bValid = false;
};

namespace CloudNoiseSpread
{
	/** Volume's spread for noise blended by Weights (TR_BlendNoise's weights:
	 *  any scale), measured once per volume. The first call starts the
	 *  measurement; the result is invalid until its readback lands, a few
	 *  frames later. Game thread. */
	CLOUDATMOSPHERE_API FCloudNoiseSpread Get(UTexture* Volume, const FVector4f& Weights);
}
