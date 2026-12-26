#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "ModularVehicleClusterExtendPawn.h"
#include "VehicleOverlapClusterComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/WorldSettings.h"
#include "GeometryCollection/GeometryCollectionComponent.h"
#include "GeometryCollection/GeometryCollectionObject.h"
#include "GeometryCollection/GeometryCollectionUtility.h"
#include "Materials/Material.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVehicleClusterOverlapTest, "ChaosVehicleExtend.Overlap.ClusterMotion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVehicleClusterOverlapTest::RunTest(const FString& Parameters)
{
	FTestWorldWrapper Fixture;
	if (!Fixture.CreateTestWorld(EWorldType::Game)) return false;
	UWorld* World = Fixture.GetTestWorld();
	World->GetWorldSettings()->DefaultGameMode = AGameModeBase::StaticClass();
	if (!Fixture.BeginPlayInTestWorld()) return false;

	// Use the actual pawn's root class without starting the drivetrain or depending on game assets.
	UClass* RootClass = GetDefault<AModularVehicleClusterExtendPawn>()->GetClusterUnionComponent()->GetClass();
	if (!TestTrue(TEXT("Vehicle uses overlap-aware root"), RootClass->IsChildOf(UVehicleOverlapClusterComponent::StaticClass()))) return false;
	auto* Owner = World->SpawnActor<AActor>();
	auto* Union = NewObject<UClusterUnionVehicleComponent>(Owner, RootClass);
	Owner->SetRootComponent(Union);
	Union->SetCollisionProfileName(TEXT("Vehicle"));
	Union->SetGenerateOverlapEvents(true);
	Union->RegisterComponent();
	Union->SetGravityEnabled(false);

	auto* Rest = NewObject<UGeometryCollection>();
	Rest->ResetFrom(*GeometryCollection::MakeCubeElement(FTransform::Identity, FVector(80), 1),
		TArray<UMaterial*>{ UMaterial::GetDefaultMaterial(MD_Surface) }, false);
	Rest->CreateSimulationData();
	auto* Chassis = NewObject<UGeometryCollectionComponent>(Owner);
	Chassis->SetRestCollection(Rest);
	Chassis->SetCollisionProfileName(TEXT("Vehicle"));
	Chassis->SetGenerateOverlapEvents(false);
	Chassis->SetEnableGravity(false);
	Chassis->SetSimulatePhysics(true);
	Chassis->RegisterComponent();
	Union->AddComponentToCluster(Chassis, {});
	for (int32 Step = 0; Step < 6; ++Step) Fixture.TickTestWorld(1.f / 60);
	if (!TestEqual(TEXT("Chassis joined union"), Union->NumChildClusterComponents(), 1)) return false;

	const FVector Delta(500, 0, 0);
	auto* Target = World->SpawnActor<AActor>();
	auto* Box = NewObject<UBoxComponent>(Target);
	Target->SetRootComponent(Box);
	Box->SetBoxExtent(FVector(10));
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Box->SetCollisionObjectType(ECC_PhysicsBody);
	Box->SetCollisionResponseToAllChannels(ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Overlap);
	Box->SetGenerateOverlapEvents(true);
	Box->SetWorldLocation(Union->GetComponentLocation() + Delta);
	Box->RegisterComponent();

	// PhysScene_Chaos delivers the completed physics step via a non-swept move.
	auto Move = [Union](const FVector& Offset)
	{
		Union->MoveComponent(Offset, Union->GetComponentQuat(), false, nullptr, MOVECOMP_SkipPhysicsMove);
	};
	TestFalse(TEXT("Initially outside"), Box->IsOverlappingComponent(Union));
	Move(Delta);
	TestTrue(TEXT("Target sees the vehicle root"), Box->IsOverlappingComponent(Union));
	TestTrue(TEXT("Vehicle sees the target"), Union->IsOverlappingComponent(Box));
	Move(-Delta);
	TestFalse(TEXT("Exit clears overlap"), Box->IsOverlappingComponent(Union));
	Box->SetGenerateOverlapEvents(false);
	Move(Delta);
	TestFalse(TEXT("Disabled target is ignored"), Box->IsOverlappingComponent(Union));
	return true;
}
#endif
