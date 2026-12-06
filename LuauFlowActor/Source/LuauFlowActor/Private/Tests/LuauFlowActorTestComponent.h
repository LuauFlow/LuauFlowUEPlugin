// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowComponent.h"
#include "LuauFlowActorTestComponent.generated.h"

UCLASS(Transient, NotBlueprintable)
class ULuauFlowActorTestComponent : public ULuauFlowComponent
{
    GENERATED_BODY()

public:
#if WITH_DEV_AUTOMATION_TESTS
    TArray<uint8> Played;
    int32 Stops = 0;

protected:
    void PlayReplicatedAction(uint8 ActionId) override { Played.Add(ActionId); }
    void StopReplicatedAction() override { ++Stops; }
#endif
};
