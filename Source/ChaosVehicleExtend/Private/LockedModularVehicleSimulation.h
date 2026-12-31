#pragma once

#include "ChaosModularVehicle/ModularVehicleSimulationCU.h"
#include "Misc/EngineVersionComparison.h"

// UE 5.8.4 and 5.9 take a shared lock in both ActionTreeUpdates and GenerateReplicationStructure.
// Only Simulate is virtual. Keep the engine's simulation and replace its tree update step.
class FLockedModularVehicleSimulation final : public FModularVehicleSimulation
{
public:
	explicit FLockedModularVehicleSimulation(FModularVehicleSimulation& Initial)
		: FModularVehicleSimulation(Initial.bUsingNetworkPhysicsPrediction, Initial.NetMode)
	{
		// CreateVehicleSim and SetupInputConfiguration have run, before the first physics input.
		SimModuleTree = MoveTemp(Initial.SimModuleTree);
		InputQuantizationType = Initial.InputQuantizationType;
		InputNameMap = MoveTemp(Initial.InputNameMap);
		StateNameMap = MoveTemp(Initial.StateNameMap);
		TestInputBufferStartFrame = Initial.TestInputBufferStartFrame;
		bIsLoopingTestInputBuffer = Initial.bIsLoopingTestInputBuffer;
		TestInputBuffer = MoveTemp(Initial.TestInputBuffer);
		NextTreeUpdatesInternal = MoveTemp(Initial.NextTreeUpdatesInternal);
		VehicleSimulationCallback = MoveTemp(Initial.VehicleSimulationCallback);
	}

#if UE_VERSION_OLDER_THAN(5, 9, 0)
	virtual void Simulate(UWorld* World, float DeltaSeconds, const FModularVehicleAsyncInput& Input,
		FModularVehicleAsyncOutput& Output, IPhysicsProxyBase* Proxy) override
	{
		CacheRootParticle(Proxy);
		ApplyPendingTreeUpdates();
		SimulateModuleTree(World, DeltaSeconds, Input, Output, Proxy);
	}
#else
	virtual void Simulate(UWorld* World, float DeltaSeconds, const FModularVehicleAsyncInput& Input,
		FModularVehicleAsyncOutput& Output, IPhysicsProxyBase* Proxy, Chaos::FPBDRigidParticleHandle* RigidHandle) override
	{
		RootParticle = RigidHandle;
		ApplyPendingTreeUpdates();
		SimulateModuleTree(World, DeltaSeconds, Input, Output, Proxy, RigidHandle);
	}
#endif

private:
	void ApplyPendingTreeUpdates()
	{
		// AppendTreeUpdates on the game thread can also change the queue, even during IsEmpty().
		UE::TWriteScopeLock Lock(TreeConfigurationLock);
		if (!SimModuleTree || NextTreeUpdatesInternal.IsEmpty())
		{
			return;
		}

		for (const Chaos::FSimTreeUpdates& Update : NextTreeUpdatesInternal)
		{
			SimModuleTree->AppendTreeUpdates(Update);
			FModularVehicleBuilder::FixupTreeLinks(SimModuleTree);
			for (const Chaos::FPendingModuleAdds& Add : Update.GetNewModules())
			{
				if (const auto* Module = Add.NewSimModule)
				{
					NewlyCreatedModuleGuids.Emplace(Module->GetSimType(), Module->GetGuid(), Module->GetTreeIndex());
				}
			}
		}
		NextTreeUpdatesInternal.Reset();

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
		static const IConsoleVariable* DumpTree = IConsoleManager::Get().FindConsoleVariable(
			TEXT("p.ModularVehicle.DumpModuleTreeStructure.Enabled"));
		if (DumpTree && DumpTree->GetBool())
		{
			for (const auto& Node : SimModuleTree->GetSimulationModuleTree())
			{
				if (Node.SimModule)
				{
					FString Description;
					Node.SimModule->GetDebugString(Description);
					UE_LOG(LogTemp, Log, TEXT("Vehicle module: %s"), *Description);
				}
			}
		}
#endif
	}
};
