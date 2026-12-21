#include "ModularVehicleExtendComponent.h"

#include "AIController.h"
#include "ChaosModularVehicle/InputProducer.h"
#include "GameFramework/PlayerController.h"
#include "ModularVehicleClusterExtendPawn.h"
#include "Physics/NetworkPhysicsComponent.h"

namespace
{
	EVehicleDriverControlType ControllerType(const AController* Controller)
	{
		if (Cast<APlayerController>(Controller))
		{
			return EVehicleDriverControlType::Player;
		}
		return Controller ? EVehicleDriverControlType::AI : EVehicleDriverControlType::None;
	}
}

void UModularVehicleExtendComponent::BeginPlay()
{
	Super::BeginPlay();
	bEndingPlay = false;
	if (APawn* Vehicle = Cast<APawn>(GetOwner()); Vehicle && Vehicle->HasAuthority())
	{
		Vehicle->ReceiveControllerChangedDelegate.AddUniqueDynamic(this, &ThisClass::OnVehicleControllerChanged);
		UpdateDriverControl();
	}
}

void UModularVehicleExtendComponent::OnVehicleControllerChanged(APawn*, AController*, AController*)
{
	// A native UnPossess followed immediately by BeginDriverControl must not wait for Tick.
	UpdateDriverControl();
}

APawn* UModularVehicleExtendComponent::GetDriverPawn() const
{
	APawn* Vehicle = Cast<APawn>(GetOwner());
	return Vehicle && (Vehicle->GetController() || DriverState.bPossessed) ? Vehicle : DriverState.Driver.Get();
}

AController* UModularVehicleExtendComponent::GetDriverController() const
{
	const APawn* Driver = GetDriverPawn();
	return IsValid(Driver) ? Driver->GetController() : nullptr;
}

APlayerController* UModularVehicleExtendComponent::GetDriverPlayerController() const
{
	return Cast<APlayerController>(GetDriverController());
}

AAIController* UModularVehicleExtendComponent::GetDriverAIController() const
{
	return Cast<AAIController>(GetDriverController());
}

EVehicleDriverControlType UModularVehicleExtendComponent::GetDriverControlType() const
{
	const APawn* Vehicle = Cast<APawn>(GetOwner());
	return Vehicle && Vehicle->GetController() ? ControllerType(Vehicle->GetController()) : DriverState.Type;
}

bool UModularVehicleExtendComponent::IsDriverControlled() const
{
	const EVehicleDriverControlType Type = GetDriverControlType();
	return Type == EVehicleDriverControlType::Player || Type == EVehicleDriverControlType::AI;
}

bool UModularVehicleExtendComponent::IsVehicleControlOccupied() const
{
	return GetDriverControlType() != EVehicleDriverControlType::None;
}

bool UModularVehicleExtendComponent::IsLocalPlayerDriving() const
{
	const APlayerController* PC = GetDriverPlayerController();
	return PC && PC->GetLocalPlayer() && CanForwardDriverInput(GetDriverPawn());
}

bool UModularVehicleExtendComponent::CanForwardDriverInput(const APawn* Driver) const
{
	const APawn* Vehicle = Cast<APawn>(GetOwner());
	if (bEndingPlay || !IsValid(Vehicle) || !IsValid(Driver) || GetDriverPawn() != Driver
		|| Vehicle->GetLocalRole() == ROLE_SimulatedProxy || !IsLocallyControlled())
	{
		return false;
	}

	const AController* Controller = Driver->GetController();
	if (!IsValid(Controller) || Controller->GetPawn() != Driver || !Controller->IsLocalController()
		|| (Driver != Vehicle && (Vehicle->GetOwner() != Controller || DriverState.Type != ControllerType(Controller))))
	{
		return false;
	}
	return Controller->IsPlayerController() || Vehicle->HasAuthority();
}

bool UModularVehicleExtendComponent::CanClaimControl() const
{
	const APawn* Vehicle = Cast<APawn>(GetOwner());
	return !bEndingPlay && !bReleasingControl && IsValid(Vehicle) && Vehicle->HasAuthority()
		&& Vehicle->GetIsReplicated() && !Vehicle->IsActorBeingDestroyed() && !Vehicle->GetController()
		&& !IsVehicleControlOccupied() && !Vehicle->GetNetConnection() && !Cast<AController>(Vehicle->GetOwner())
		&& (bSendingNeutralInput || !IsLocallyControlled());
}

bool UModularVehicleExtendComponent::BeginDriverControl(APawn* Driver, bool bDisableDriverInput)
{
	APawn* Vehicle = Cast<APawn>(GetOwner());
	if (!IsValid(Vehicle) || !Vehicle->HasAuthority() || Vehicle->GetController() || bEndingPlay
		|| !IsValid(Driver) || Driver == Vehicle || Driver->GetWorld() != GetWorld() || Driver->IsActorBeingDestroyed())
	{
		return false;
	}

	AController* Controller = Driver->GetController();
	APlayerController* PC = Cast<APlayerController>(Controller);
	if (!IsValid(Controller) || Controller->GetPawn() != Driver || (!PC && !Cast<AAIController>(Controller)))
	{
		return false;
	}

	if (DriverState.Driver)
	{
		return DriverState.Driver == Driver && DriverController.Get() == Controller && Vehicle->GetOwner() == Controller;
	}
	if (!CanClaimControl())
	{
		return false;
	}

	StopInputRelay();
	PreviousOwner = Vehicle->GetOwner();
	bWasAutonomous = Vehicle->GetRemoteRole() == ROLE_AutonomousProxy;
	DriverController = Controller;
	DriverState.Driver = Driver;
	DriverState.Type = ControllerType(Controller);
	DriverState.bDisableDriverInput = PC && bDisableDriverInput;
	Driver->ReceiveControllerChangedDelegate.AddUniqueDynamic(this, &ThisClass::OnDriverControllerChanged);
	Driver->OnEndPlay.AddUniqueDynamic(this, &ThisClass::OnDriverEndPlay);

	// Network Physics can resolve either type of controller via Owner on an unpossessed pawn.
	Vehicle->FlushNetDormancy();
	Vehicle->SetOwner(Controller);
	Vehicle->SetAutonomousProxy(PC && !PC->IsLocalController());
	if (!PC && !NetworkPhysicsComponent)
	{
		// Without network prediction the engine falls back to a PlayerController-only check.
		SetLocallyControlled(true);
	}
	PublishDriverState();
	return true;
}

bool UModularVehicleExtendComponent::EndDriverControl(APawn* Driver)
{
	if (!GetOwner() || !GetOwner()->HasAuthority() || !Driver || DriverState.Driver != Driver || bReleasingControl)
	{
		return false;
	}
	ReleaseDriverControl();
	return true;
}

bool UModularVehicleExtendComponent::BeginAutoDrive()
{
	if (!CanClaimControl())
	{
		return false;
	}

	StopInputRelay();
	GetOwner()->FlushNetDormancy();
	DriverState.Type = EVehicleDriverControlType::AutoDrive;
	SetLocallyControlled(true);
	PublishDriverState();
	return true;
}

bool UModularVehicleExtendComponent::EndAutoDrive()
{
	if (!GetOwner() || !GetOwner()->HasAuthority() || !IsAutoDriving() || bReleasingControl)
	{
		return false;
	}
	ReleaseDriverControl();
	return true;
}

bool UModularVehicleExtendComponent::ForceEndDriverControl()
{
	APawn* Vehicle = Cast<APawn>(GetOwner());
	if (!IsValid(Vehicle) || !Vehicle->HasAuthority() || bReleasingControl || !IsVehicleControlOccupied())
	{
		return false;
	}
	if (AController* Controller = Vehicle->GetController())
	{
		Controller->UnPossess();
		if (!IsVehicleControlOccupied())
		{
			return true;
		}
	}
	ReleaseDriverControl();
	return true;
}

void UModularVehicleExtendComponent::StopInputRelay()
{
	if (bSendingNeutralInput || DriverState.Type == EVehicleDriverControlType::AutoDrive
		|| (DriverState.Type == EVehicleDriverControlType::AI && !NetworkPhysicsComponent))
	{
		SetLocallyControlled(false);
		bSendingNeutralInput = false;
	}
}

void UModularVehicleExtendComponent::ClearPendingInput()
{
	// Do not modify the PT input or rewind history. Only discard unconsumed controls.
	if (auto* Producer = Cast<UVehicleDefaultInputProducer>(GetInputProducer()))
	{
		Producer->MergedInput.ZeroValues();
	}
}

void UModularVehicleExtendComponent::ReleaseDriverControl()
{
	if (bReleasingControl)
	{
		return;
	}
	TGuardValue<bool> Guard(bReleasingControl, true);
	APawn* Vehicle = Cast<APawn>(GetOwner());
	if (APawn* Driver = DriverState.Driver.Get(); IsValid(Driver))
	{
		Driver->ReceiveControllerChangedDelegate.RemoveDynamic(this, &ThisClass::OnDriverControllerChanged);
		Driver->OnEndPlay.RemoveDynamic(this, &ThisClass::OnDriverEndPlay);
	}

	const bool bExternal = !DriverState.bPossessed && (DriverState.Type == EVehicleDriverControlType::Player
		|| DriverState.Type == EVehicleDriverControlType::AI);
	StopInputRelay();
	ClearPendingInput();
	DriverState = {};
	if (IsValid(Vehicle) && !Vehicle->IsActorBeingDestroyed())
	{
		if (bExternal && !Vehicle->GetController() && Vehicle->GetOwner() == DriverController.Get())
		{
			Vehicle->SetAutonomousProxy(bWasAutonomous);
			Vehicle->SetOwner(PreviousOwner.Get());
		}
		if (!bEndingPlay && !Vehicle->GetController())
		{
			SendNeutralInput();
		}
	}
	DriverController.Reset();
	PreviousOwner.Reset();
	PublishDriverState();
}

void UModularVehicleExtendComponent::SendNeutralInput()
{
	// A single idle frame can be overwritten by the last remote input in Chaos history.
	if (IsValid(NetworkPhysicsComponent) && !NetworkPhysicsComponent->GetIsRelayingLocalInputs()
		&& !Cast<AController>(GetOwner()->GetOwner()))
	{
		SetLocallyControlled(true);
		bSendingNeutralInput = true;
	}
}

void UModularVehicleExtendComponent::UpdateDriverControl()
{
	APawn* Vehicle = Cast<APawn>(GetOwner());
	if (!IsValid(Vehicle) || bEndingPlay)
	{
		return;
	}

	if (Vehicle->HasAuthority())
	{
		AController* Native = Vehicle->GetController();
		if (bSendingNeutralInput && (Native || Cast<AController>(Vehicle->GetOwner())
			|| !NetworkPhysicsComponent || !NetworkPhysicsComponent->GetIsRelayingLocalInputs()))
		{
			StopInputRelay();
		}
		if (Native && (!DriverState.bPossessed || DriverState.Type != ControllerType(Native)))
		{
			if (DriverState.Type != EVehicleDriverControlType::None)
			{
				ReleaseDriverControl();
			}
			DriverState.Type = ControllerType(Native);
			DriverState.bPossessed = true;
			if (DriverState.Type == EVehicleDriverControlType::AI && !NetworkPhysicsComponent)
			{
				SetLocallyControlled(true);
			}
			PublishDriverState();
			return;
		}
		if ((!Native && DriverState.bPossessed)
			|| (!DriverState.bPossessed && IsDriverControlled() && (!IsValid(DriverState.Driver)
				|| !DriverController.IsValid() || DriverState.Driver->GetController() != DriverController.Get()
				|| DriverController->GetPawn() != DriverState.Driver || Vehicle->GetOwner() != DriverController.Get()))
			|| (IsAutoDriving() && Cast<AController>(Vehicle->GetOwner())))
		{
			ReleaseDriverControl();
			return;
		}
	}
	// Owner, role, driver and their controllers can become available in different network updates.
	OnRep_DriverState();
}

void UModularVehicleExtendComponent::PublishDriverState()
{
	if (IsValid(GetOwner()) && !GetOwner()->IsActorBeingDestroyed())
	{
		GetOwner()->ForceNetUpdate();
	}
	OnRep_DriverState();
}

void UModularVehicleExtendComponent::OnRep_DriverState()
{
	APawn* Driver = bEndingPlay ? nullptr : GetDriverPawn();
	const EVehicleDriverControlType Type = bEndingPlay ? EVehicleDriverControlType::None : GetDriverControlType();
	UpdateLocalInput(Driver && Driver != GetOwner() && IsLocalPlayerDriving() ? Driver : nullptr);

	if (NotifiedDriver.IsStale() || NotifiedDriver.Get() != Driver)
	{
		NotifiedDriver = Driver;
		OnDriverChanged.Broadcast(Driver);
	}
	if (NotifiedType != Type)
	{
		NotifiedType = Type;
		OnDriverControlTypeChanged.Broadcast(Type);
	}
}

void UModularVehicleExtendComponent::UpdateLocalInput(APawn* NewDriver)
{
	if (!LocalDriver.IsStale() && LocalDriver.Get() == NewDriver
		&& (!NewDriver || bLocalDriverSuppressed == DriverState.bDisableDriverInput))
	{
		return;
	}

	if (auto* Vehicle = Cast<AModularVehicleClusterExtendPawn>(GetOwner()))
	{
		Vehicle->EndLocalDriverInput();
		ClearPendingInput();
		if (NewDriver)
		{
			Vehicle->BeginLocalDriverInput(NewDriver, DriverState.bDisableDriverInput);
		}
	}
	LocalDriver = NewDriver;
	bLocalDriverSuppressed = NewDriver && DriverState.bDisableDriverInput;
	OnLocalDriverChanged.Broadcast(NewDriver);
}

void UModularVehicleExtendComponent::OnDriverControllerChanged(APawn* Pawn, AController* OldController, AController* NewController)
{
	if (Pawn == DriverState.Driver && (!NewController || NewController != DriverController.Get()))
	{
		ReleaseDriverControl();
	}
}

void UModularVehicleExtendComponent::OnDriverEndPlay(AActor* Actor, EEndPlayReason::Type Reason)
{
	if (Actor == DriverState.Driver)
	{
		ReleaseDriverControl();
	}
}

void UModularVehicleExtendComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	bEndingPlay = true;
	if (APawn* Vehicle = Cast<APawn>(GetOwner()))
	{
		Vehicle->ReceiveControllerChangedDelegate.RemoveDynamic(this, &ThisClass::OnVehicleControllerChanged);
	}
	if (GetOwner() && GetOwner()->HasAuthority() && DriverState.Type != EVehicleDriverControlType::None)
	{
		ReleaseDriverControl();
	}
	StopInputRelay();
	UpdateLocalInput(nullptr);
	StopCenterOfMass();
	Super::EndPlay(EndPlayReason);
}
