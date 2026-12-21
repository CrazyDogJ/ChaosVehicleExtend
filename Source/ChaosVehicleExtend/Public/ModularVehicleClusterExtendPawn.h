// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "ModularVehicleExtendComponent.h"
#include "ChaosModularVehicle/ModularVehicleClusterPawn.h"
#include "ModularVehicleClusterExtendPawn.generated.h"

UCLASS(BlueprintType, Blueprintable)
class CHAOSVEHICLEEXTEND_API AModularVehicleClusterExtendPawn : public AModularVehicleClusterPawn
{
	GENERATED_UCLASS_BODY()

	UPROPERTY(BlueprintReadOnly, EditAnywhere, Category = "Vehicle Extend")
	UModularVehicleExtendComponent* VehicleExtendComponent;
	
	UFUNCTION()
	UModularVehicleExtendComponent* GetVehicleSimulationExtendComponent() const { return Cast<UModularVehicleExtendComponent>(VehicleSimComponent); }
	virtual void EnableInput(APlayerController* PlayerController) override;
	virtual void DisableInput(APlayerController* PlayerController) override;

private:
	friend class UModularVehicleExtendComponent;
	void BeginLocalDriverInput(APawn* Driver, bool bDisableDriverInput);
	void EndLocalDriverInput();
	void PopDriverInput();

	TWeakObjectPtr<APlayerController> InputController;
	TWeakObjectPtr<APawn> SuppressedDriver;
	TWeakObjectPtr<UInputMappingContext> AddedMapping;
	TWeakObjectPtr<UInputComponent> PushedInput;
	bool bCreatedDriverInput = false;
	bool bPreviousInputEnabled = true;
};
