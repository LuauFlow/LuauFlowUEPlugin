// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Subsystems/WorldSubsystem.h"
#include "LuauFlowMassStandardSubsystem.generated.h"

UCLASS()
class ULuauFlowMassStandardSubsystem : public UWorldSubsystem
{
    GENERATED_BODY()

    bool DoesSupportWorldType(EWorldType::Type WorldType) const override;
    void Initialize(FSubsystemCollectionBase& Collection) override;
};
