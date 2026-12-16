// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#if WITH_DEV_AUTOMATION_TESTS
#include "LuauFlowMassSubsystem.h"
#include "LuauFlowSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowMassInstanceIsolation, "LuauFlow.Mass.InstanceIsolation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowMassInstanceIsolation::RunTest(const FString&)
{
    const auto Values = UWorld::InitializationValues().InitializeScenes(false).CreatePhysicsScene(false)
        .CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false);
    auto* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Values);
    GEngine->CreateNewWorldContext(World->WorldType).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
    auto* Root = World->GetSubsystem<ULuauFlowSubsystem>();
    auto* Primary = ULuauFlowMassSubsystem::Find(World, 0);
    if (!TestNotNull(TEXT("Mass root"), Primary)) return false;
    Root->OnInstanceAdded.RemoveAll(Primary);
    Root->OnInstanceRemoving.RemoveAll(Primary);
    auto* Child = Root->CreateRuntime(42);
    auto* Running = Root->CreateRuntime(43);
    FLuauFlowWorldConfig Initial;
    Initial.StepDriverMode = ELuauFlowStepDriver::DefaultWorldTick;
    Initial.EntitySpawnPolicy = ELuauFlowEntitySpawnPolicy::ExternalCommandOnly;
    Initial.CompletionAuthority = ELuauFlowCompletionAuthority::ProjectSimulation;
    if (!TestTrue(TEXT("Boot before Mass subscription"), Running && Running->BootWithConfig(Initial))) return false;
    const uint64 RunningId = Running->GetRuntimeId();
    auto* Booting = Root->CreateRuntime(44);
    if (!TestNotNull(TEXT("Boot callback fixture"), Booting)) return false;
    const auto AddDuringBoot = Booting->OnConfigureRuntimeDelegate.AddLambda(
        [Primary](FLuauFlowRuntimeBootContext&) { Primary->ObserveRuntimes(); });
    if (!TestTrue(TEXT("Attach while booting"), Booting->BootWithConfig(Initial))) return false;
    Booting->OnConfigureRuntimeDelegate.Remove(AddDuringBoot);
    TestTrue(TEXT("Late attachment leaves the active VM intact"),
        ULuauFlowMassSubsystem::Find(World, 43) && Running->GetRuntimeId() == RunningId);
    for (uint32 LateKey : {43u, 44u})
    {
        auto* Late = ULuauFlowMassSubsystem::Find(World, LateKey);
        if (!TestTrue(TEXT("Late adapter waits for Boot"), Late && !Late->GetInboundStaging() &&
            !Late->CreateLogicalEntity(TEXT("@mass-test/task"), 0, NAME_None).IsValid())) return false;
    }
    auto* Secondary = ULuauFlowMassSubsystem::Find(World, 42);
    if (!TestTrue(TEXT("Mass contexts"), Child && Primary && Secondary && Primary != Secondary)) return false;
    TestTrue(TEXT("One world access registry"), &Primary->GetAccessRegistry() == &Secondary->GetAccessRegistry());
    FLuauFlowWorldConfig Config;
    Config.StepDriverMode = ELuauFlowStepDriver::MassPhase;
    if (!TestTrue(TEXT("Late host configures on next boot"), Running->ResetRuntime() &&
        Running->BootWithConfig(Initial))) return false;
    auto* Restored = ULuauFlowMassSubsystem::Find(World, 43);
    const auto Created = Restored->CreateLogicalEntity(TEXT("@mass-test/task"), 0, NAME_None);
    if (!TestTrue(TEXT("Restart installs dispatcher and cleanup"), Created.IsValid() &&
        Restored->FindBinding(Created) && Restored->DestroyLogicalEntity(Created, 0) &&
        !Restored->FindBinding(Created) && Root->DestroyRuntime(43))) return false;
    if (!TestTrue(TEXT("Register deferred driver"), Booting->ResetRuntime() &&
        Booting->BootWithConfig(Config) && Root->DestroyRuntime(44))) return false;
    if (!TestTrue(TEXT("Independent phase providers"), Root->BootWithConfig(Config) && Child->BootWithConfig(Config))) return false;
    TestTrue(TEXT("Separate staging"), Primary->GetInboundStaging() != Secondary->GetInboundStaging());
    const auto Hold = Child->OnCheckHostIdle.AddLambda([](bool& bIdle) { bIdle = false; });
    TestFalse(TEXT("Fenced producer prevents reset"), Child->ResetRuntime());
    TestFalse(TEXT("Fenced producer prevents destroy"), Root->DestroyRuntime(42));
    Child->OnCheckHostIdle.Remove(Hold);
    const FLuauFlowActionTicket Stale(Child->GetRuntimeId(), FLuauFlowHandle{(uint64(ELuauFlowHostType::Mass) << 56) | 1}, 1, 1);
    TestTrue(TEXT("Release after fence"), Root->DestroyRuntime(42));
    TestNull(TEXT("No fallback"), ULuauFlowMassSubsystem::Find(World, 42));
    for (int32 Cycle = 0; Cycle < 100; ++Cycle)
    {
        Child = Root->CreateRuntime(42);
        auto* Adapter = ULuauFlowMassSubsystem::Find(World, 42);
        if (!TestTrue(TEXT("Rebind to a fresh Mass adapter"), Child && Adapter && Adapter != Secondary)) return false;
        Root->OnInstanceAdded.Broadcast(*Child);
        if (!TestTrue(TEXT("One phase driver"), Adapter == ULuauFlowMassSubsystem::Find(World, 42) &&
            Child->BootWithConfig(Config))) return false;
        TestTrue(TEXT("Old receipt rejected"), Child->SubmitActionDone(Stale, lf::gen::Core::ActionResult::Succeeded)
            == lf::BufferStatus::InvalidTicket);
        if (!TestTrue(TEXT("Stop and destroy"), Child->ResetRuntime() && Root->DestroyRuntime(42) &&
            !ULuauFlowMassSubsystem::Find(World, 42))) return false;
    }
    TestTrue(TEXT("Primary still running"), Root->GetVMState() == ELuauFlowVMState::Running);
    return true;
}
#endif
