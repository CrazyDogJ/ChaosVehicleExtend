#include "ModularVehicleExtendComponent.h"

#include "Chaos/SimCallbackObject.h"
#include "Chaos/PhysicsProxyHandle.h"
#include "DrawDebugHelpers.h"
#include "PBDRigidsSolver.h"
#include "PhysicsProxy/ClusterUnionPhysicsProxy.h"
#include "Runtime/Experimental/Chaos/Private/Chaos/PhysicsObjectInternal.h"

// Commands for a proxy run in solver order. This record is only read/written on the physics thread.
// Animated children can have moved since Chaos last aggregated their mass. Keep the actual solver
// baseline instead of reconstructing it from their current transforms.
struct FVehicleMassBaseline
{
	FVector Natural = FVector::ZeroVector;
	FVector Applied = FVector::ZeroVector;
	bool bOverridden = false;
};

namespace
{
	struct FMassInput : Chaos::FSimCallbackInput
	{
		uint64 Revision = 0;
		FVehicleCenterOfMassSettings Settings;
		void Reset() { Revision = 0; }
	};

	struct FMassOutput : Chaos::FSimCallbackOutput
	{
		uint64 Revision = 0;
		double Mass = 0;
		FVector Natural = FVector::ZeroVector;
		FVector Actual = FVector::ZeroVector;
		void Reset() {}
	};

	// ClusterUnion can recalculate mass again after its GT add/remove notification. Check just the
	// parent before integration, with no child traversal, per-frame commands or UObject access.
	class FVehicleMassCallback final : public Chaos::TSimCallbackObject<FMassInput, FMassOutput,
		Chaos::ESimCallbackOptions::Presimulate | Chaos::ESimCallbackOptions::PreIntegrate>
	{
	public:
		FVehicleMassCallback(const Chaos::FPhysicsProxyHandle& InHandle, TSharedRef<FVehicleMassBaseline> InBaseline)
			: Handle(InHandle), Baseline(MoveTemp(InBaseline)) {}

		virtual FName GetFNameForStatId() const override { return TEXT("VehicleCenterOfMass"); }

		virtual void OnPreSimulate_Internal() override
		{
			if (const FMassInput* Input = GetConsumerInput_Internal(); Input && Input->Revision > Revision)
			{
				Revision = Input->Revision;
				Settings = Input->Settings;
				bReport = true;
			}
		}

		virtual void OnPreIntegrate_Internal() override
		{
			auto* Proxy = static_cast<Chaos::FClusterUnionPhysicsProxy*>(Handle.Get());
			auto* Particle = Proxy ? Proxy->GetParticle_Internal() : nullptr;
			if (!Revision || !Particle)
			{
				return;
			}

			const FVector Current = Particle->CenterOfMass();
			const double Mass = Particle->M();
			if (Mass <= UE_SMALL_NUMBER || !Proxy->HasChildren_Internal())
			{
				Baseline->bOverridden = false;
				if (LastMass > 0)
				{
					auto& Output = GetProducerOutputData_Internal();
					Output.Revision = Revision;
					Output.Mass = LastMass = 0;
					bReport = true;
				}
				return;
			}
			if (!bReport && Current == Baseline->Applied && Mass == LastMass)
			{
				return;
			}
			if (!Baseline->bOverridden || Current != Baseline->Applied)
			{
				Baseline->Natural = Current;
			}
			const FVector Natural = Settings.Mode == EVehicleCenterOfMassMode::Offset && Settings.bHasServerBaseline
				? Settings.ServerBaseline : Baseline->Natural;
			FVector Target = Natural;
			if (Settings.Mode == EVehicleCenterOfMassMode::Override)
			{
				Target = Settings.Value;
			}
			else if (Settings.Mode == EVehicleCenterOfMassMode::Offset)
			{
				Target += Settings.Value;
			}
			if (Current != Target)
			{
				Particle->SetCenterOfMass(Target);
			}
			Baseline->Applied = Particle->CenterOfMass();
			Baseline->bOverridden = Settings.Mode != EVehicleCenterOfMassMode::Automatic;
			auto& Output = GetProducerOutputData_Internal();
			Output.Revision = Revision;
			Output.Mass = LastMass = Mass;
			Output.Natural = Natural;
			Output.Actual = Baseline->Applied;
			bReport = false;
		}

	private:
		Chaos::FPhysicsProxyHandle Handle;
		TSharedRef<FVehicleMassBaseline> Baseline;
		FVehicleCenterOfMassSettings Settings;
		uint64 Revision = 0;
		double LastMass = 0;
		bool bReport = true;
	};

	Chaos::FClusterUnionPhysicsProxy* GetClusterProxy(UClusterUnionComponent* Cluster)
	{
		if (IsValid(Cluster))
		{
			if (auto* Object = Cluster->GetPhysicsObjectByName(NAME_None))
			{
				auto* Proxy = Object->PhysicsProxy();
				if (Proxy && Proxy->GetType() == Chaos::FClusterUnionPhysicsProxy::ConcreteType())
				{
					return static_cast<Chaos::FClusterUnionPhysicsProxy*>(Proxy);
				}
			}
		}
		return nullptr;
	}

}

// Only the game thread reads the reported snapshot. Physics owns Baseline.
struct FVehicleMassTracking
{
	Chaos::FPhysicsProxyHandle Handle;
	FVehicleMassCallback* Callback = nullptr;
	TSharedRef<FVehicleMassBaseline> Baseline = MakeShared<FVehicleMassBaseline>();
	uint64 Revision = 0;
	double Mass = 0;
	FVector Natural = FVector::ZeroVector;
	FVector Actual = FVector::ZeroVector;
	bool bReady = false;
};

void UModularVehicleExtendComponent::SetCenterOfMassOffset(FVector Offset)
{
	SetMassSettings(EVehicleCenterOfMassMode::Offset, Offset);
}

void UModularVehicleExtendComponent::SetCenterOfMassOverride(FVector Position)
{
	SetMassSettings(EVehicleCenterOfMassMode::Override, Position);
}

void UModularVehicleExtendComponent::ResetCenterOfMass()
{
	SetMassSettings(EVehicleCenterOfMassMode::Automatic, FVector::ZeroVector);
}

void UModularVehicleExtendComponent::SetMassSettings(EVehicleCenterOfMassMode Mode, FVector Value)
{
	AActor* Vehicle = GetOwner();
	if (!IsValid(Vehicle) || !Vehicle->HasAuthority() || Value.ContainsNaN() || bEndingPlay)
	{
		return;
	}
	Vehicle->FlushNetDormancy();
	CenterOfMassSettings.Mode = Mode;
	CenterOfMassSettings.Value = Value;
	if (Mode != EVehicleCenterOfMassMode::Offset)
	{
		CenterOfMassSettings.bHasServerBaseline = false;
		CenterOfMassSettings.ServerBaseline = FVector::ZeroVector;
	}
	Vehicle->ForceNetUpdate();
	RefreshCenterOfMass();
}

void UModularVehicleExtendComponent::OnRep_CenterOfMassSettings()
{
	RefreshCenterOfMass();
}

void UModularVehicleExtendComponent::RefreshCenterOfMass()
{
	auto* Proxy = GetClusterProxy(ClusterUnionComponent);
	if (bEndingPlay || !Proxy || CenterOfMassSettings.Value.ContainsNaN())
	{
		return;
	}
	auto* Solver = Proxy->GetSolver<Chaos::FPBDRigidsSolver>();
	if (!Solver)
	{
		return;
	}
	if (!MassTracking || MassTracking->Handle.Get() != Proxy)
	{
		StopCenterOfMass();
		MassTracking = MakeShared<FVehicleMassTracking>();
		MassTracking->Handle.Set(Proxy);
		MassTracking->Callback = Solver->CreateAndRegisterSimCallbackObject_External<FVehicleMassCallback>(
			MassTracking->Handle, MassTracking->Baseline);
	}
	auto* Input = MassTracking->Callback->GetProducerInputData_External();
	Input->Revision = ++MassTracking->Revision;
	Input->Settings = CenterOfMassSettings;
	if (GetOwner() && GetOwner()->HasAuthority())
	{
		Input->Settings.bHasServerBaseline = false;
	}
	MassTracking->bReady = false;
}

bool UModularVehicleExtendComponent::HasVehicleCenterOfMass() const
{
	return MassTracking && MassTracking->bReady && MassTracking->Handle.IsValid();
}

FVector UModularVehicleExtendComponent::GetVehicleCenterOfMass() const
{
	return MassTracking ? MassTracking->Actual : FVector::ZeroVector;
}

FVector UModularVehicleExtendComponent::GetNaturalCenterOfMass() const
{
	return MassTracking ? MassTracking->Natural : FVector::ZeroVector;
}

FVector UModularVehicleExtendComponent::GetVehicleCenterOfMassWorldSpace() const
{
	return ClusterUnionComponent ? ClusterUnionComponent->GetComponentTransform().TransformPositionNoScale(
		GetVehicleCenterOfMass()) : FVector::ZeroVector;
}

void UModularVehicleExtendComponent::TickCenterOfMass()
{
	if (!MassTracking || !MassTracking->Handle.IsValid())
	{
		if (MassTracking)
		{
			StopCenterOfMass();
		}
		if (ClusterUnionComponent && IsPhysicsStateCreated())
		{
			RefreshCenterOfMass();
		}
		return;
	}
	auto& State = *MassTracking;
	while (auto Output = State.Callback->PopFutureOutputData_External())
	{
		if (Output->Revision != State.Revision)
		{
			continue;
		}
		State.Mass = Output->Mass;
		State.bReady = State.Mass > 0;
		if (!State.bReady)
		{
			continue;
		}
		State.Natural = Output->Natural;
		State.Actual = Output->Actual;
		auto* Proxy = static_cast<Chaos::FClusterUnionPhysicsProxy*>(State.Handle.Get());
		if (Proxy && Proxy->GetParticle_External())
		{
			// Pull data includes mass and inertia, but does not mirror the center.
			Proxy->GetParticle_External()->SetCenterOfMass(State.Actual, false);
		}
	}
	if (State.bReady && CenterOfMassSettings.Mode == EVehicleCenterOfMassMode::Offset
		&& GetOwner()->HasAuthority() && GetOwner()->GetIsReplicated()
		&& (!CenterOfMassSettings.bHasServerBaseline || !CenterOfMassSettings.ServerBaseline.Equals(State.Natural, 0.001)))
	{
		GetOwner()->FlushNetDormancy();
		CenterOfMassSettings.ServerBaseline = State.Natural;
		CenterOfMassSettings.bHasServerBaseline = true;
		GetOwner()->ForceNetUpdate();
	}
#if ENABLE_DRAW_DEBUG
	if (bDebugDrawCenterOfMass && HasVehicleCenterOfMass() && ClusterUnionComponent && GetNetMode() != NM_DedicatedServer)
	{
		const FVector Natural = ClusterUnionComponent->GetComponentTransform().TransformPositionNoScale(GetNaturalCenterOfMass());
		const FVector Actual = GetVehicleCenterOfMassWorldSpace();
		DrawDebugSphere(GetWorld(), Natural, 8.f, 12, FColor::Green);
		DrawDebugSphere(GetWorld(), Actual, 5.f, 12, FColor::Red);
		DrawDebugLine(GetWorld(), Natural, Actual, FColor::Yellow);
		DrawDebugString(GetWorld(), Actual + FVector(0, 0, 20),
			FString::Printf(TEXT("%.1f kg   COM %s cm"), MassTracking->Mass, *GetVehicleCenterOfMass().ToCompactString()),
			nullptr, FColor::White, 0.f, true);
	}
#endif
}

void UModularVehicleExtendComponent::StopCenterOfMass()
{
	if (!MassTracking)
	{
		return;
	}
	auto* Callback = MassTracking->Callback;
	auto* Solver = Callback->GetSolver();
	Solver->UnregisterAndFreeSimCallbackObject_External(Callback);
	// A component-only recreation can keep the cluster alive. Undo our own offset in solver order.
	if (MassTracking->Handle.IsValid())
	{
		Solver->EnqueueCommandImmediate([Handle = MassTracking->Handle, Baseline = MassTracking->Baseline]()
		{
			auto* Proxy = static_cast<Chaos::FClusterUnionPhysicsProxy*>(Handle.Get());
			auto* Particle = Proxy ? Proxy->GetParticle_Internal() : nullptr;
			if (Baseline->bOverridden && Particle && Particle->CenterOfMass() == Baseline->Applied)
			{
				Particle->SetCenterOfMass(Baseline->Natural);
			}
		});
	}
	MassTracking.Reset();
}
