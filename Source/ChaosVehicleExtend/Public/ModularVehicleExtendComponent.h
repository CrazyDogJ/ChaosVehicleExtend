// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "VehicleModuleBaseActor.h"
#include "ChaosModularVehicle/ModularVehicleBaseComponent.h"
#include "PhysicsEngine/ClusterUnionComponent.h"
#include "ModularVehicleExtendComponent.generated.h"

USTRUCT(BlueprintType)
struct FSimTreeUpdatesHandle
{
	GENERATED_BODY()

	Chaos::FSimTreeUpdates TreeUpdatesOut;
	// 修复：更新中的模块指针只在同步广播期间有效，蓝图保存的副本可能过期。
	TWeakPtr<const Chaos::FSimTreeUpdates> ActiveUpdates;
};

USTRUCT(BlueprintType)
struct FVehicleSeat
{
	GENERATED_BODY()
	
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	AActor* Actor = nullptr;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	UPrimitiveComponent* Primitive = nullptr;
	
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FName Socket;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FTransform Offset = FTransform::Identity;
};

class AAIController;
class UGeometryCollectionComponent;
class UInputMappingContext;
struct FVehicleMassTracking;

UENUM(BlueprintType)
enum class EVehicleDriverControlType : uint8
{
	None,
	Player,
	AI,
	AutoDrive
};

USTRUCT()
struct FVehicleDriverState
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<APawn> Driver = nullptr;

	UPROPERTY()
	EVehicleDriverControlType Type = EVehicleDriverControlType::None;

	UPROPERTY()
	bool bDisableDriverInput = false;

	UPROPERTY()
	bool bPossessed = false;
};

UENUM(BlueprintType)
enum class EVehicleCenterOfMassMode : uint8
{
	Automatic,
	Offset,
	Override
};

USTRUCT(BlueprintType)
struct FVehicleCenterOfMassSettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Center of Mass")
	EVehicleCenterOfMassMode Mode = EVehicleCenterOfMassMode::Automatic;

	/** Cluster-local offset or absolute position, in cm. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Center of Mass", meta=(Units="cm", EditCondition="Mode != EVehicleCenterOfMassMode::Automatic"))
	FVector Value = FVector::ZeroVector;

	// Late attachment updates can give peers different local mass centers. Only Offset uses
	// the server's measured baseline. Automatic always defers to the local Chaos solver.
	UPROPERTY(Transient)
	FVector ServerBaseline = FVector::ZeroVector;

	UPROPERTY(Transient)
	bool bHasServerBaseline = false;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FVehicleDriverChanged, APawn*, NewDriver);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FVehicleDriverControlTypeChanged, EVehicleDriverControlType, NewType);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FVehicleLocalDriverChanged, APawn*, LocalDriverPawn);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FOnSimComponentCreated, USceneComponent*, SimComp, int, TransformIndex, FSimTreeUpdatesHandle, UpdateHandle);

UCLASS(ClassGroup=(Custom), meta=(BlueprintSpawnableComponent))
class CHAOSVEHICLEEXTEND_API UModularVehicleExtendComponent : public UModularVehicleBaseComponent
{
	GENERATED_BODY()

public:
	UModularVehicleExtendComponent();
	
	UPROPERTY(BlueprintAssignable, Category = "Events")
	FOnClusterUnionAddedComponent OnComponentAddedEvent;

	UPROPERTY(BlueprintAssignable, Category = "Events")
	FOnClusterUnionRemovedComponent OnComponentRemovedEvent;
	
	UPROPERTY(BlueprintAssignable, Category = "Events")
	FOnSimComponentCreated OnSimComponentCreated;

	// Temp removing components.
	UPROPERTY(BlueprintReadOnly, VisibleAnywhere, Category = "State")
	TArray<UPrimitiveComponent*> RemovingComponents;

	// Temp adding components.
	UPROPERTY(BlueprintReadOnly, VisibleAnywhere, Category = "State")
	TMap<UPrimitiveComponent*, FVehicleModuleAttachment> CachedAddingComponents;

	// Current vehicle modules.
	UPROPERTY(BlueprintReadOnly, VisibleAnywhere, Replicated, Category = "State")
	TArray<AVehicleModuleBaseActor*> CurrentModules;

	UPROPERTY(BlueprintReadOnly, VisibleAnywhere, Replicated, Category = "State")
	TArray<FVehicleSeat> VehicleSeats;
	
	UFUNCTION(BlueprintPure, Category = "Modular Vehicle Extend")
	bool IsRemovingComponents() const
	{
		return RemovingComponents.Num() > 0;
	}

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Modular Vehicle Extend")
	void RemoveVehicleModule(AVehicleModuleBaseActor* ModuleActor);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Modular Vehicle Extend")
	void AddVehicleModule(AVehicleModuleBaseActor* ModuleActor, const FVehicleModuleAttachment& AttachmentData);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Modular Vehicle Extend")
	void AddAttachment(const FVehicleSeat& SeatSetting, bool bAttach = true);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Modular Vehicle Extend")
	void RemoveAttachment(AActor* Actor, bool bAttach = true);
	
	/** Visual correction time in seconds after Chaos resimulation. Zero keeps the engine setting.
	 * Existing Network Physics Settings overrides always take precedence. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Modular Vehicle Extend|Network Physics", meta=(ClampMin="0", ClampMax="1", Units="s"))
	float VehicleCorrectionSeconds = 0.5f;

	/** Optional local mapping. An already active mapping is left untouched. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Modular Vehicle Extend|Driver")
	TObjectPtr<UInputMappingContext> DriverInputMappingContext;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Modular Vehicle Extend|Driver")
	int32 DriverInputMappingPriority = 100;

	/** Keep the controller on Driver. Input suppression applies to local players only. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category="Modular Vehicle Extend|Driver")
	bool BeginDriverControl(APawn* Driver, bool bDisableDriverInput = false);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category="Modular Vehicle Extend|Driver")
	bool EndDriverControl(APawn* Driver);

	/** Claims an empty vehicle for server-side SetInput* calls. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category="Modular Vehicle Extend|Driver")
	bool BeginAutoDrive();

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category="Modular Vehicle Extend|Driver")
	bool EndAutoDrive();

	/** Releases the current session, including a direct controller possession. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category="Modular Vehicle Extend|Driver")
	bool ForceEndDriverControl();

	/** External driver, or this vehicle while directly possessed. Null for AutoDrive. */
	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	APawn* GetDriverPawn() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	AController* GetDriverController() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	APlayerController* GetDriverPlayerController() const;

	/** AI controllers normally exist only on the server. */
	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	AAIController* GetDriverAIController() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	EVehicleDriverControlType GetDriverControlType() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	bool IsDriverControlled() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	bool IsVehicleControlOccupied() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	bool IsLocalPlayerDriving() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	bool IsAIDriving() const { return GetDriverControlType() == EVehicleDriverControlType::AI; }

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	bool IsAutoDriving() const { return GetDriverControlType() == EVehicleDriverControlType::AutoDrive; }

	/** True for the local player or the authoritative AI that can produce input. */
	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Driver")
	bool CanForwardDriverInput(const APawn* Driver) const;

	UPROPERTY(BlueprintAssignable, Category="Modular Vehicle Extend|Driver")
	FVehicleDriverChanged OnDriverChanged;

	UPROPERTY(BlueprintAssignable, Category="Modular Vehicle Extend|Driver")
	FVehicleDriverControlTypeChanged OnDriverControlTypeChanged;

	/** Only the local player's machine, after input setup or cleanup. */
	UPROPERTY(BlueprintAssignable, Category="Modular Vehicle Extend|Driver")
	FVehicleLocalDriverChanged OnLocalDriverChanged;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, ReplicatedUsing=OnRep_CenterOfMassSettings, Category="Modular Vehicle Extend|Center of Mass")
	FVehicleCenterOfMassSettings CenterOfMassSettings;

	/** Green = natural, red = effective, both in the cluster's local frame. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Modular Vehicle Extend|Center of Mass")
	bool bDebugDrawCenterOfMass = false;

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category="Modular Vehicle Extend|Center of Mass")
	void SetCenterOfMassOffset(FVector Offset);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category="Modular Vehicle Extend|Center of Mass")
	void SetCenterOfMassOverride(FVector Position);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category="Modular Vehicle Extend|Center of Mass")
	void ResetCenterOfMass();

	/** Queue a fresh physics-thread measurement and reapply the replicated setting. */
	UFUNCTION(BlueprintCallable, Category="Modular Vehicle Extend|Center of Mass")
	void RefreshCenterOfMass();

	/** Last confirmed physics sample, in cluster-local centimeters. */
	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Center of Mass")
	FVector GetVehicleCenterOfMass() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Center of Mass")
	FVector GetVehicleCenterOfMassWorldSpace() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Center of Mass")
	FVector GetNaturalCenterOfMass() const;

	UFUNCTION(BlueprintPure, Category="Modular Vehicle Extend|Center of Mass")
	bool HasVehicleCenterOfMass() const;

private:
	UPROPERTY(ReplicatedUsing=OnRep_DriverState)
	FVehicleDriverState DriverState;

	UFUNCTION()
	void OnRep_DriverState();

	UFUNCTION()
	void OnRep_CenterOfMassSettings();

	TWeakObjectPtr<AController> DriverController;
	TWeakObjectPtr<AActor> PreviousOwner;
	TWeakObjectPtr<APawn> LocalDriver;
	TWeakObjectPtr<APawn> NotifiedDriver;
	EVehicleDriverControlType NotifiedType = EVehicleDriverControlType::None;
	bool bLocalDriverSuppressed = false;
	bool bWasAutonomous = false;
	bool bSendingNeutralInput = false;
	bool bAppliedCorrection = false;
	bool bReleasingControl = false;
	bool bEndingPlay = false;
	TOptional<bool> LastStreamingReady;
	TSharedPtr<FVehicleMassTracking> MassTracking;

	FActorComponentTickFunction VehicleVisualTick;
	TArray<TWeakObjectPtr<UGeometryCollectionComponent>> DeferredVisuals;
	void DeferExistingVehicleVisuals();
	void DeferVehicleVisual(UPrimitiveComponent* Component);
	void RestoreVehicleVisuals();
	void UpdateVehicleVisuals();

	bool CanClaimControl() const;
	void UpdateDriverControl();
	void PublishDriverState();
	void ReleaseDriverControl();
	void SendNeutralInput();
	void StopInputRelay();
	void ClearPendingInput();
	void UpdateLocalInput(APawn* NewDriver);
	void SetMassSettings(EVehicleCenterOfMassMode Mode, FVector Value);
	void TickCenterOfMass();
	void StopCenterOfMass();

	UFUNCTION()
	void OnDriverControllerChanged(APawn* Pawn, AController* OldController, AController* NewController);

	UFUNCTION()
	void OnDriverEndPlay(AActor* Actor, EEndPlayReason::Type Reason);

	UFUNCTION()
	void OnVehicleControllerChanged(APawn* Pawn, AController* OldController, AController* NewController);

protected:
	virtual void BeginPlay() override;
	virtual void OnCreatePhysicsState() override;
	virtual void OnDestroyPhysicsState() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void RegisterComponentTickFunctions(bool bRegister) override;
	void BroadcastSimComponentCreated(USceneComponent* Component, int32 TransformIndex, const Chaos::FSimTreeUpdates& Updates);

	void UpdateStreamingLevel();
	
	virtual void GetLifetimeReplicatedProps(TArray<class FLifetimeProperty>& OutLifetimeProps) const override;

	virtual void TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	
	virtual void CreateAssociatedSimComponents(USceneComponent* ParentComponent, USceneComponent* AttachedComponent, int ParentIndex, int TransformIndex, Chaos::FSimTreeUpdates& TreeUpdatesOut) override;
	virtual void CreateIndependentSimComponents(USceneComponent* RootComponent, USceneComponent* AttachedComponent, int ParentIndex, int TransformIndex, Chaos::FSimTreeUpdates& TreeUpdatesOut) override;

	virtual void AddComponentToSimulationImpl(UPrimitiveComponent* Component, const TArray<FClusterUnionBoneData>& BonesData, const TArray<FClusterUnionBoneData>& RemovedBoneIDs, bool bIsNew) override;
	virtual void RemoveComponentFromSimulationImpl(UPrimitiveComponent* Component, const TArray<FClusterUnionBoneData>& RemovedBonesData) override;
};
