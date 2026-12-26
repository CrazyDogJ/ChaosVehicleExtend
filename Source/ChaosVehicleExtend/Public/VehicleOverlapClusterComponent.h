#pragma once

#include "CoreMinimal.h"
#include "ChaosModularVehicle/ClusterUnionVehicleComponent.h"
#include "VehicleOverlapClusterComponent.generated.h"

/** Uses the union's game-thread shapes for the normal primitive overlap event pipeline. */
UCLASS()
class CHAOSVEHICLEEXTEND_API UVehicleOverlapClusterComponent : public UClusterUnionVehicleComponent
{
	GENERATED_BODY()

protected:
	virtual bool ComponentOverlapMultiImpl(TArray<FOverlapResult>& OutOverlaps, const UWorld* World,
		const FVector& Pos, const FQuat& Rot, ECollisionChannel TestChannel, const FComponentQueryParams& Params,
		const FCollisionObjectQueryParams& ObjectQueryParams) const override;
};
