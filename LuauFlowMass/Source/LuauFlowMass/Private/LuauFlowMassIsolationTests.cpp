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
    auto* Child = Root->CreateRuntime(42);
    auto* Primary = ULuauFlowMassSubsystem::Find(World, 0);
    auto* Secondary = ULuauFlowMassSubsystem::Find(World, 42);
    if (!TestTrue(TEXT("Mass contexts"), Child && Primary && Secondary && Primary != Secondary)) return false;
    TestTrue(TEXT("One world access registry"), &Primary->GetAccessRegistry() == &Secondary->GetAccessRegistry());
    FLuauFlowWorldConfig Config;
    Config.StepDriverMode = ELuauFlowStepDriver::MassPhase;
    if (!TestTrue(TEXT("Independent phase providers"), Root->BootWithConfig(Config) && Child->BootWithConfig(Config))) return false;
    TestTrue(TEXT("Separate staging"), Primary->GetInboundStaging() != Secondary->GetInboundStaging());
    const auto Hold = Child->OnCheckHostIdle.AddLambda([](bool& bIdle) { bIdle = false; });
    TestFalse(TEXT("Fenced producer prevents reset"), Child->ResetRuntime());
    TestFalse(TEXT("Fenced producer prevents destroy"), Root->DestroyRuntime(42));
    Child->OnCheckHostIdle.Remove(Hold);
    TestTrue(TEXT("Release after fence"), Root->DestroyRuntime(42));
    TestNull(TEXT("No fallback"), ULuauFlowMassSubsystem::Find(World, 42));
    TestTrue(TEXT("Primary still running"), Root->GetVMState() == ELuauFlowVMState::Running);
    return true;
}
#endif
