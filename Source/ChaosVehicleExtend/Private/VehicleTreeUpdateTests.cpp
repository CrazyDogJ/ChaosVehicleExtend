#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "LockedModularVehicleSimulation.h"
#include "Async/Async.h"
#include "Framework/Threading.h"
#include "Misc/AutomationTest.h"
#include "SimModule/ChassisModule.h"
#include "SimModule/WheelModule.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVehicleTreeUpdateTest, "ChaosVehicleExtend.Simulation.TreeReplication",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVehicleTreeUpdateTest::RunTest(const FString& Parameters)
{
	// Probe from another thread during DeleteNode. A shared writer would let this reader in.
	struct FProbeChassis final : Chaos::FChassisSimModule
	{
		FProbeChassis(FTransactionallySafeRWLock& InLock, bool& InBlocked)
			: FChassisSimModule(Chaos::FChassisSettings()), Lock(InLock), bBlocked(InBlocked) {}

		~FProbeChassis() override
		{
			bBlocked = Async(EAsyncExecution::Thread, [this]
			{
				if (!Lock.TryReadLock()) return true;
				Lock.ReadUnlock();
				return false;
			}).Get();
		}

		FTransactionallySafeRWLock& Lock;
		bool& bBlocked;
	};

	bool bBlocked = false;
	FModularVehicleSimulation Initial(true, NM_Standalone);
	Initial.SimModuleTree = MakeUnique<Chaos::FSimModuleTree>();
	FLockedModularVehicleSimulation Sim(Initial);
	Chaos::FSimTreeUpdates Add;
	auto* Root = new FProbeChassis(Sim.TreeConfigurationLock, bBlocked);
	Root->SetGuid(0);
	Add.AddRoot(Root);
	for (int32 Index = 1; Index <= 12; ++Index)
	{
		auto* Wheel = new Chaos::FWheelSimModule(Chaos::FWheelSettings());
		Wheel->SetGuid(Index);
		Add.AddNodeBelow(0, Wheel);
	}
	Sim.AppendTreeUpdates(&Add);

	auto Step = [&Sim]
	{
#if PHYSICS_THREAD_CONTEXT
		Chaos::FPhysicsThreadContextScope PhysicsScope(true);
#endif
		// No proxy is needed to consume tree updates. Skip the actual rigid body simulation.
		FModularVehicleAsyncOutput Output;
#if UE_VERSION_OLDER_THAN(5, 9, 0)
		Sim.Simulate(nullptr, 1.f / 60, FModularVehicleAsyncInput(), Output, nullptr);
#else
		Sim.Simulate(nullptr, 1.f / 60, FModularVehicleAsyncInput(), Output, nullptr, nullptr);
#endif
	};
	Step();
	Step();
	TestEqual(TEXT("Each module notified once"), Sim.NewlyCreatedModuleGuids.Num(), 13);
	FNetworkModularVehicleStates State;
	Sim.GenerateReplicationStructure(State);
	TestEqual(TEXT("Only wheels produce replication data"), State.ModuleData.Num(), 12);

	Chaos::FSimTreeUpdates Remove;
	for (int32 Index = 12; Index >= 0; --Index) Remove.RemoveNode(Index);
	Sim.AppendTreeUpdates(&Remove);
	Step();
	TestTrue(TEXT("Replication readers excluded during tree mutation"), bBlocked);
	Sim.GenerateReplicationStructure(State);
	TestTrue(TEXT("No stale replication data"), State.ModuleData.IsEmpty());
	return true;
}

#endif
