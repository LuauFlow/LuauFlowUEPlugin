// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassStandardTypes.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/InstancedStaticMeshComponent.h"
#include "LuauFlowMassVAT.h"
#include "MassRepresentationTypes.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowMassVATLayout, "LuauFlow.MassStandard.VATLayout",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowMassVATLayout::RunTest(const FString&)
{
    FMassLuauFlowSyncedStateFragment State;
    FMassLuauFlowActionStateFragment Action;
    FMassLuauFlowPresentationSettings Settings;
    Settings.IdleVATRowIndex = 7;
    TestEqual(TEXT("Default custom data width"), Settings.GetVATFloatCount(), 5);
    for (const uint32 Flags : {0u, 0xffffu, 0x01000001u, 0x80000001u, 0xffffffffu})
    {
        State.SyncedState.StateFlags = Flags;
        float Values[5];
        FLuauFlowMassVATData::FromState(State, Action, Settings).WriteFloats(Values);
        TestEqual(TEXT("Row"), Values[0], 7.0f);
        TestEqual(TEXT("Rate"), Values[2], 1.0f);
        TestEqual(TEXT("Reconstructed flags"), uint32(Values[3]) | (uint32(Values[4]) << 16), Flags);
    }
    Settings.bUseLegacyVATLayout = true;
    State.SyncedState.StateFlags = 0x01000001u;
    TestEqual(TEXT("Legacy custom data width"), Settings.GetVATFloatCount(), 4);
    float Legacy[5];
    FLuauFlowMassVATData::FromState(State, Action, Settings).WriteFloats(Legacy);
    TestEqual(TEXT("Legacy fourth channel receives the numeric mask"), Legacy[3], static_cast<float>(0x01000001u));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowMassVATStationary, "LuauFlow.MassStandard.VATStationary",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowMassVATStationary::RunTest(const FString&)
{
    using LuauFlow::MassVAT::PrepareStationaryAdds;
    const FMassEntityHandle A(1, 1), B(2, 1);
    for (const int32 ExistingWidth : {0, 4, 5})
    {
        auto* Component = NewObject<UInstancedStaticMeshComponent>();
        Component->SetNumCustomDataFloats(ExistingWidth);
        Component->AddInstance(FTransform::Identity);
        FMassISMCSharedDataMap Map;
        const FISMCSharedDataKey Key(Component);
        auto& Shared = Map.Add(Key, Component, true);
        FMassLODSignificanceRange Range;
        Range.ISMCSharedDataPtr = &Map;
        Range.StaticMeshRefs.Add(Key);
        bool bExists = false;
        Shared.GetMutableEntityPrimitiveToIdMap().FindOrAddId(A, FPrimitiveInstanceId{0}, bExists);
        Range.AddInstance(A, FTransform::Identity);
        Range.AddInstance(B, FTransform::Identity);
        Range.AddInstance(B, FTransform(FVector(3, 0, 0)));
        TestEqual(TEXT("Retain live ISM stride"), PrepareStationaryAdds(Shared, 5), ExistingWidth);
        TestEqual(TEXT("Only one new ID"), Shared.GetUpdateInstanceIds().Num(), 1);
        TestTrue(TEXT("Keep the last add and matching transform"),
            Shared.GetUpdateInstanceIds().Num() == 1 && Shared.GetUpdateInstanceIds()[0] == B &&
            Shared.GetStaticMeshInstanceTransforms()[0].GetLocation().X == 3.0);
        Shared.ResetAccumulatedData();
        Range.RemoveInstance(A);
        Range.AddInstance(A, FTransform::Identity);
        PrepareStationaryAdds(Shared, 5);
        TestEqual(TEXT("Remove then re-add remains valid"), Shared.GetUpdateInstanceIds().Num(), 1);
        Component->ClearInstances();
        TestEqual(TEXT("Empty component can take new layout"), PrepareStationaryAdds(Shared, 5), 5);
    }
    return true;
}
#endif
