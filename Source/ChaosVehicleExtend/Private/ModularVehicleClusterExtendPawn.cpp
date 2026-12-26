// Fill out your copyright notice in the Description page of Project Settings.


#include "ModularVehicleClusterExtendPawn.h"

#include "ModularVehicleExtendComponent.h"
#include "VehicleOverlapClusterComponent.h"
#include "Components/InputComponent.h"
#include "Engine/InputDelegateBinding.h"
#include "Engine/LocalPlayer.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/PlayerController.h"
#include "InputMappingContext.h"

AModularVehicleClusterExtendPawn::AModularVehicleClusterExtendPawn(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer
		.SetDefaultSubobjectClass<UVehicleOverlapClusterComponent>(TEXT("ClusterUnionVehicleComponent0"))
		.SetDefaultSubobjectClass<UModularVehicleExtendComponent>(TEXT("VehicleSimComponent0")))
{
	VehicleExtendComponent = Cast<UModularVehicleExtendComponent>(VehicleSimComponent);
}

void AModularVehicleClusterExtendPawn::BeginLocalDriverInput(APawn* Driver, bool bDisableDriverInput)
{
	APlayerController* PC = Cast<APlayerController>(Driver->GetController());
	if (!PC || !PC->GetLocalPlayer() || GetController())
	{
		return;
	}

	InputController = PC;
	bPreviousInputEnabled = InputEnabled();
	EnableInput(PC);
	if (!PushedInput.IsValid())
	{
		// Never strand the character if the project's input component could not be created.
		return;
	}

	if (UInputMappingContext* Mapping = VehicleExtendComponent->DriverInputMappingContext)
	{
		auto* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer());
		if (Subsystem && !Subsystem->HasMappingContext(Mapping))
		{
			FModifyContextOptions Options;
			Options.bIgnoreAllPressedKeysUntilRelease = true;
			AddedMapping = Mapping;
			Subsystem->AddMappingContext(Mapping, VehicleExtendComponent->DriverInputMappingPriority, Options);
		}
	}

	if (bDisableDriverInput && Driver->InputEnabled())
	{
		SuppressedDriver = Driver;
		Driver->DisableInput(PC);
	}
}

void AModularVehicleClusterExtendPawn::EndLocalDriverInput()
{
	if (InputController.IsExplicitlyNull())
	{
		return;
	}
	PopDriverInput();
	if (bCreatedDriverInput && !GetController() && InputComponent)
	{
		DestroyPlayerInputComponent();
	}
	bCreatedDriverInput = false;

	if (APlayerController* PC = InputController.Get())
	{
		if (AddedMapping.IsValid())
		{
			if (auto* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
			{
				Subsystem->RemoveMappingContext(AddedMapping.Get());
			}
		}
	}
	AddedMapping.Reset();
	InputController.Reset();

	if (APawn* Driver = SuppressedDriver.Get())
	{
		// The original controller may have been destroyed or may already possess another pawn.
		Driver->EnableInput(nullptr);
	}
	SuppressedDriver.Reset();
	if (bPreviousInputEnabled)
	{
		Super::EnableInput(nullptr);
	}
	else
	{
		Super::DisableInput(nullptr);
	}
}

void AModularVehicleClusterExtendPawn::EnableInput(APlayerController* PlayerController)
{
	if (GetController() || InputController.IsExplicitlyNull())
	{
		Super::EnableInput(PlayerController);
		return;
	}
	APlayerController* PC = InputController.Get();
	if (!PC || (PlayerController && PlayerController != PC) || !VehicleExtendComponent
		|| !VehicleExtendComponent->CanForwardDriverInput(PC->GetPawn()))
	{
		return;
	}

	// Mirror APawn::PawnClientRestart's input setup without restarting the pawn or changing cameras.
	if (!InputComponent)
	{
		InputComponent = CreatePlayerInputComponent();
		if (!InputComponent)
		{
			return;
		}
		bCreatedDriverInput = true;
		SetupPlayerInputComponent(InputComponent);
		InputComponent->RegisterComponent();
		InputComponent->bBlockInput = bBlockInput;
		UInputDelegateBinding::BindInputDelegatesWithSubojects(this, InputComponent);
	}
	Super::EnableInput(nullptr);
	if (!PC->IsInputComponentInStack(InputComponent))
	{
		PC->PushInputComponent(InputComponent);
		PushedInput = InputComponent;
	}
}

void AModularVehicleClusterExtendPawn::DisableInput(APlayerController* PlayerController)
{
	if (GetController() || InputController.IsExplicitlyNull())
	{
		Super::DisableInput(PlayerController);
		return;
	}
	if (!PlayerController || PlayerController == InputController.Get())
	{
		PopDriverInput();
		Super::DisableInput(nullptr);
	}
}

void AModularVehicleClusterExtendPawn::PopDriverInput()
{
	if (InputController.IsValid() && PushedInput.IsValid())
	{
		InputController->PopInputComponent(PushedInput.Get());
	}
	PushedInput.Reset();
}
