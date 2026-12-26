#include "VehicleOverlapClusterComponent.h"

#include "Chaos/ImplicitObject.h"
#include "Chaos/ShapeInstance.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "Physics/GenericPhysicsInterface.h"
#include "PhysicsEngine/PhysicsObjectExternalInterface.h"

bool UVehicleOverlapClusterComponent::ComponentOverlapMultiImpl(TArray<FOverlapResult>& OutOverlaps, const UWorld* World,
	const FVector& Pos, const FQuat& Rot, ECollisionChannel TestChannel, const FComponentQueryParams& Params,
	const FCollisionObjectQueryParams& ObjectQueryParams) const
{
	// The primitive implementation calls BodyInstance.OverlapMulti, but a cluster union has no body instance.
	Chaos::FPhysicsObjectHandle Object = GetPhysicsObjectById(0);
	if (!Object || !World || !World->GetPhysicsScene() || !IsQueryCollisionEnabled()) return false;

	FComponentQueryParams Query(Params);
	Query.AddIgnoredComponent_LikelyDuplicatedRoot(this);
	VisitAllCurrentChildComponents([&Query](UPrimitiveComponent* Child)
	{
		if (Child) Query.AddIgnoredComponent(Child);
		return true;
	});

	const FCollisionResponseParams Responses(GetCollisionResponseToChannels());
	const Chaos::FRigidTransform3 QueryPose(Pos, Rot);
	TArray<FOverlapResult> Hits;
	bool bBlockingHit = false;

	FLockedReadPhysicsObjectExternalInterface Read = FPhysicsObjectExternalInterface::LockRead(Object);
	if (Read->AreAllDisabled({ &Object, 1 })) return false;
	for (const Chaos::FShapeInstanceProxy* Shape : Read->GetAllThreadShapes({ &Object, 1 }))
	{
		if (!Shape || !Shape->GetQueryEnabled() || !Shape->GetGeometry()) continue;
		if (Params.ShapeCollisionMask && !(Params.ShapeCollisionMask &
			CollisionEnabledFromFlags(true, Shape->GetSimEnabled(), Shape->GetIsProbe()))) continue;

		// A single clustered child may contain several transformed convex hulls. A bounding box
		// would also trigger items outside those hulls, for example in the gap between the wheels.
		Shape->GetGeometry()->VisitLeafObjects([&](const Chaos::FImplicitObject* Leaf, const Chaos::FRigidTransform3& LocalPose,
			int32, int32, int32)
		{
			if (!Leaf->IsConvex()) return;
			const auto Pose = LocalPose * QueryPose;
			Hits.Reset();
			bBlockingHit |= FGenericPhysicsInterface::GeomOverlapMulti(World, *Leaf, Pose.GetTranslation(), Pose.GetRotation(),
				Hits, TestChannel, Query, Responses, ObjectQueryParams);

			// Overlap-only queries return false even when Hits contains touches. Merge duplicate
			// touches from different hulls while preserving other components' multi-body indices.
			for (const FOverlapResult& Hit : Hits)
			{
				if (!OutOverlaps.ContainsByPredicate([&Hit](const FOverlapResult& Other)
				{
					return Hit.Component == Other.Component && Hit.GetItemIndex() == Other.GetItemIndex();
				}))
				{
					OutOverlaps.Add(Hit);
				}
			}
		});
	}
	return bBlockingHit;
}
