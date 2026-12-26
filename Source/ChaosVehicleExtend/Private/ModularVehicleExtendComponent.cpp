// Fill out your copyright notice in the Description page of Project Settings.

#include "ModularVehicleExtendComponent.h"

#include "LockedModularVehicleSimulation.h"

#include "GeometryCollection/GeometryCollectionComponent.h"
#include "Misc/App.h"
#include "Net/UnrealNetwork.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "PBDRigidsSolver.h"
#include "Physics/NetworkPhysicsComponent.h"
#include "Physics/NetworkPhysicsSettingsComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "WorldPartition/WorldPartitionLevelStreamingPolicy.h"
#include "WorldPartition/WorldPartitionSubsystem.h"

UModularVehicleExtendComponent::UModularVehicleExtendComponent()
{
	VehicleVisualTick.bCanEverTick = true;
	VehicleVisualTick.bAllowTickOnDedicatedServer = false;
	VehicleVisualTick.TickGroup = TG_PostPhysics;
	VehicleVisualTick.EndTickGroup = TG_PostPhysics;
}

void UModularVehicleExtendComponent::RegisterComponentTickFunctions(bool bRegister)
{
	Super::RegisterComponentTickFunctions(bRegister);
	if (!bRegister)
	{
		RestoreVehicleVisuals();
		VehicleVisualTick.UnRegisterTickFunction();
	}
	else if (ClusterUnionComponent && GetWorld()->IsGameWorld() && FApp::CanEverRender()
		&& GetNetMode() != NM_DedicatedServer && SetupActorComponentTickFunction(&VehicleVisualTick))
	{
		VehicleVisualTick.Target = this;
		DeferExistingVehicleVisuals();
	}
}

void UModularVehicleExtendComponent::DeferExistingVehicleVisuals()
{
	// A replicated union may already have children when ticks or physics are recreated.
	if (VehicleVisualTick.IsTickFunctionRegistered() && IsValid(ClusterUnionComponent))
	{
		for (UPrimitiveComponent* Component : ClusterUnionComponent->GetPrimitiveComponents())
		{
			DeferVehicleVisual(Component);
		}
	}
}

void UModularVehicleExtendComponent::DeferVehicleVisual(UPrimitiveComponent* Component)
{
	auto* Collection = Cast<UGeometryCollectionComponent>(Component);
	if (VehicleVisualTick.IsTickFunctionRegistered() && IsValid(Collection) && Collection->GetCustomRenderer()
		&& Collection->GetUpdateCustomRendererOnPostPhysicsSync() && !Collection->IsRootBroken())
	{
		// Chaos pulls the collection before it moves the parent union. Only take over
		// renderers which would normally refresh during that early callback.
		Collection->SetUpdateCustomRendererOnPostPhysicsSync(false);
		DeferredVisuals.AddUnique(Collection);
	}
}

void UModularVehicleExtendComponent::RestoreVehicleVisuals()
{
	for (const auto& WeakCollection : DeferredVisuals)
	{
		if (auto* Collection = WeakCollection.Get())
		{
			Collection->SetUpdateCustomRendererOnPostPhysicsSync(true);
		}
	}
	DeferredVisuals.Reset();
}

void UModularVehicleExtendComponent::UpdateVehicleVisuals()
{
	for (int32 Index = DeferredVisuals.Num() - 1; Index >= 0; --Index)
	{
		auto* Collection = DeferredVisuals[Index].Get();
		if (!Collection)
		{
			DeferredVisuals.RemoveAtSwap(Index);
			continue;
		}
		if (!IsValid(ClusterUnionComponent) || !Collection->IsRegistered() || Collection->IsRootBroken())
		{
			Collection->SetUpdateCustomRendererOnPostPhysicsSync(true);
			DeferredVisuals.RemoveAtSwap(Index);
			if (Collection->IsRegistered())
			{
				Collection->RefreshCustomRenderer();
			}
			continue;
		}
		if (Collection->IsAttachedTo(ClusterUnionComponent))
		{
			// Preserve the interpolated particle poses, including wheel spin, travel
			// and steering. Only their component-space reference frame has changed.
			Collection->RebaseDynamicCollectionTransformsOnNewWorldTransform();
		}
		Collection->RefreshCustomRenderer();
	}
}

void UModularVehicleExtendComponent::OnCreatePhysicsState()
{
	Super::OnCreatePhysicsState();
	if (VehicleSimulationPT)
	{
		// UE 5.8.4 registers the component, not the simulation pointer. Install before the first step.
		VehicleSimulationPT = MakeUnique<FLockedModularVehicleSimulation>(*VehicleSimulationPT);
	}
	DeferExistingVehicleVisuals();
	RefreshCenterOfMass();
	LastStreamingReady.Reset();

	if (!ClusterUnionComponent || !NetworkPhysicsComponent || !FMath::IsFinite(VehicleCorrectionSeconds)
		|| VehicleCorrectionSeconds <= 0.f
		|| !GetOwner() || GetOwner()->GetNetMode() != NM_Client
		|| GetOwner()->GetPhysicsReplicationMode() != EPhysicsReplicationMode::Resimulation
		|| GetOwner()->FindComponentByClass<UNetworkPhysicsSettingsComponent>())
	{
		return;
	}

	// Per-vehicle render interpolation only. Keep resimulation, units and hard-snap limits intact.
	if (auto* Object = ClusterUnionComponent->GetPhysicsObjectByName(NAME_None))
	{
		FNetworkPhysicsSettingsResimulationErrorCorrection Settings;
		if (!FNetworkPhysicsSettingsResimulationErrorCorrection::FromPhysicObject(Object, Settings))
		{
			Settings.bOverrideResimErrorInterpolationSettings = true;
			Settings.ResimErrorCorrectionDuration = FMath::Clamp(VehicleCorrectionSeconds, 0.01f, 1.f);
			Settings.ApplySettings_External(Object);
			bAppliedCorrection = true;
		}
	}
}

void UModularVehicleExtendComponent::OnDestroyPhysicsState()
{
	RestoreVehicleVisuals();
	StopCenterOfMass();
	if (bAppliedCorrection && ClusterUnionComponent)
	{
		FNetworkPhysicsSettingsResimulationErrorCorrection::ResetSettings_External(
			ClusterUnionComponent->GetPhysicsObjectByName(NAME_None));
	}
	bAppliedCorrection = false;
	Super::OnDestroyPhysicsState();
}

void UModularVehicleExtendComponent::RemoveVehicleModule(AVehicleModuleBaseActor* ModuleActor)
{
	// 修复：装卸请求可能早于物理初始化，或在模块销毁后到达。
	if (!IsValid(ModuleActor) || !IsValid(ModuleActor->RootMeshComponent) || !ClusterUnionComponent)
	{
		return;
	}
	
	CurrentModules.Remove(ModuleActor);
	
	RemovingComponents.Add(ModuleActor->RootMeshComponent);

	ClusterUnionComponent->RemoveComponentFromCluster(ModuleActor->RootMeshComponent);
}

void UModularVehicleExtendComponent::AddVehicleModule(AVehicleModuleBaseActor* ModuleActor, const FVehicleModuleAttachment& AttachmentData)
{
	// 修复：装卸请求可能早于物理初始化，或在模块销毁后到达。
	if (!IsValid(ModuleActor) || !IsValid(ModuleActor->RootMeshComponent) || !ClusterUnionComponent)
	{
		return;
	}
	
	CurrentModules.Add(ModuleActor);
	
	if (IsRemovingComponents())
	{
		CachedAddingComponents.Add(ModuleActor->RootMeshComponent, AttachmentData);
	}
	else
	{
		ModuleActor->SetAttachmentData(AttachmentData);
		ClusterUnionComponent->AddComponentToCluster(ModuleActor->RootMeshComponent, {0});
	}
}

void UModularVehicleExtendComponent::AddAttachment(const FVehicleSeat& SeatSetting, const bool bAttach)
{
	if (!IsValid(SeatSetting.Actor) || !IsValid(SeatSetting.Primitive))
	{
		return;
	}

	if (bAttach)
	{
		if (!SeatSetting.Actor->AttachToComponent(SeatSetting.Primitive,
			FAttachmentTransformRules::SnapToTargetIncludingScale, SeatSetting.Socket))
		{
			return;
		}
		if (!SeatSetting.Offset.Equals(FTransform::Identity))
		{
			SeatSetting.Actor->SetActorRelativeTransform(SeatSetting.Offset);
		}
	}

	FVehicleSeat* Existing = VehicleSeats.FindByPredicate([Actor = SeatSetting.Actor](const FVehicleSeat& Seat)
	{
		return Seat.Actor == Actor;
	});
	if (Existing)
	{
		*Existing = SeatSetting;
	}
	else
	{
		VehicleSeats.Add(SeatSetting);
	}
}

void UModularVehicleExtendComponent::RemoveAttachment(AActor* Actor, const bool bAttach)
{
	if (Actor)
	{
		const auto Index = VehicleSeats.IndexOfByPredicate([Actor](const FVehicleSeat& Seat)
		{
			return Seat.Actor == Actor;
		});

		if (VehicleSeats.IsValidIndex(Index))
		{
			if (bAttach)
			{
				VehicleSeats[Index].Actor->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
			}
			
			VehicleSeats.RemoveAt(Index);
		}
	}
}

void UModularVehicleExtendComponent::UpdateStreamingLevel()
{
	const auto WPS = GetWorld()->GetSubsystem<UWorldPartitionSubsystem>();
	if (!WPS || !ClusterUnionComponent || !ClusterUnionComponent->GetPhysicsObjectByName(NAME_None) || !GetOwner() || !VehicleSimulationPT)
	{
		return;
	}
	
	const auto Location = GetOwner()->GetActorLocation();
	auto Query = FWorldPartitionStreamingQuerySource(Location);
	Query.Radius = 1.0f;
	Query.bUseGridLoadingRange = false;
	const auto IsStreamingCompleted = WPS->IsStreamingCompleted(EWorldPartitionRuntimeCellState::Activated, {Query}, true);

	// SetSimulatePhysics queues both rigid state and anchoring commands on a cluster union.
	if (LastStreamingReady.IsSet() && LastStreamingReady.GetValue() == IsStreamingCompleted)
	{
		return;
	}
	FPhysScene* Scene = GetWorld()->GetPhysicsScene();
	Chaos::FPhysicsSolver* Solver = Scene ? Scene->GetSolver() : nullptr;
	if (!Solver)
	{
		return;
	}
	LastStreamingReady = IsStreamingCompleted;
	ClusterUnionComponent->SetSimulatePhysics(IsStreamingCompleted);

	// DestroyVehicleSim defers deletion of this simulation on the same solver queue.
	Solver->EnqueueCommandImmediate([Simulation = VehicleSimulationPT.Get(), IsStreamingCompleted]()
	{
		if (Simulation->SimModuleTree)
		{
			Simulation->SimModuleTree->SetSimulationEnabled(IsStreamingCompleted);
		}
	});
}

void UModularVehicleExtendComponent::GetLifetimeReplicatedProps(TArray<class FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(ThisClass, CurrentModules);
	DOREPLIFETIME(ThisClass, VehicleSeats);
	DOREPLIFETIME(ThisClass, DriverState);
	DOREPLIFETIME(ThisClass, CenterOfMassSettings);
}

void UModularVehicleExtendComponent::TickComponent(float DeltaTime, enum ELevelTick TickType,
	FActorComponentTickFunction* ThisTickFunction)
{
	if (ThisTickFunction == &VehicleVisualTick)
	{
		UpdateVehicleVisuals();
		return;
	}

	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	UpdateStreamingLevel();
	UpdateDriverControl();
	TickCenterOfMass();
}

void UModularVehicleExtendComponent::BroadcastSimComponentCreated(USceneComponent* Component, int32 TransformIndex, const Chaos::FSimTreeUpdates& Updates)
{
	// 修复：广播返回后自动令蓝图拿到的更新句柄失效。
	const auto Active = MakeShared<Chaos::FSimTreeUpdates>(Updates);
	FSimTreeUpdatesHandle Handle{Updates, Active};
	OnSimComponentCreated.Broadcast(Component, TransformIndex, Handle);
}

void UModularVehicleExtendComponent::CreateAssociatedSimComponents(USceneComponent* ParentComponent,
                                                                   USceneComponent* AttachedComponent, int ParentIndex, int TransformIndex, Chaos::FSimTreeUpdates& TreeUpdatesOut)
{
	Super::CreateAssociatedSimComponents(ParentComponent, AttachedComponent, ParentIndex, TransformIndex,
	                                     TreeUpdatesOut);

	BroadcastSimComponentCreated(AttachedComponent, TransformIndex, TreeUpdatesOut);
}

void UModularVehicleExtendComponent::CreateIndependentSimComponents(USceneComponent* RootComponent,
	USceneComponent* AttachedComponent, int ParentIndex, int TransformIndex, Chaos::FSimTreeUpdates& TreeUpdatesOut)
{
	Super::CreateIndependentSimComponents(RootComponent, AttachedComponent, ParentIndex, TransformIndex,
	                                      TreeUpdatesOut);
	
	BroadcastSimComponentCreated(AttachedComponent, TransformIndex, TreeUpdatesOut);
}

void UModularVehicleExtendComponent::AddComponentToSimulationImpl(UPrimitiveComponent* Component,
	const TArray<FClusterUnionBoneData>& BonesData, const TArray<FClusterUnionBoneData>& RemovedBoneIDs, bool bIsNew)
{
	Super::AddComponentToSimulationImpl(Component, BonesData, RemovedBoneIDs, bIsNew);
	DeferVehicleVisual(Component);

	TSet<int32> BoneIDsSet;
	Algo::Transform(BonesData, BoneIDsSet, &FClusterUnionBoneData::ID);
	OnComponentAddedEvent.Broadcast(Component, BoneIDsSet, bIsNew);
}

void UModularVehicleExtendComponent::RemoveComponentFromSimulationImpl(UPrimitiveComponent* InComponent,
	const TArray<FClusterUnionBoneData>& RemovedBonesData)
{
	if (auto* Collection = Cast<UGeometryCollectionComponent>(InComponent);
		IsValid(Collection) && DeferredVisuals.RemoveSingleSwap(Collection) != 0)
	{
		Collection->SetUpdateCustomRendererOnPostPhysicsSync(true);
		if (Collection->IsRegistered())
		{
			Collection->RefreshCustomRenderer();
		}
	}
	Super::RemoveComponentFromSimulationImpl(InComponent, RemovedBonesData);

	RemovingComponents.Remove(InComponent);
	// Destroy module actor.
	if (InComponent)
	{
		if (const auto VehicleModuleActor = Cast<AVehicleModuleBaseActor>(InComponent->GetOwner()))
		{
			VehicleModuleActor->Destroy(true);
		}
	}
	
	if (!IsRemovingComponents() && CachedAddingComponents.Num() > 0)
	{
		// 修复：添加模块可同步触发更新事件，先取走当前批次。
		auto Pending = MoveTemp(CachedAddingComponents);
		for (const auto& Comp : Pending)
		{
			if (!IsValid(Comp.Key) || !ClusterUnionComponent) continue;
			if (const auto VehicleModuleActor = Cast<AVehicleModuleBaseActor>(Comp.Key->GetOwner()))
			{
				VehicleModuleActor->SetAttachmentData(Comp.Value);
			}
			ClusterUnionComponent->AddComponentToCluster(Comp.Key, {0});
		}
	}
	
	OnComponentRemovedEvent.Broadcast(InComponent);
}
