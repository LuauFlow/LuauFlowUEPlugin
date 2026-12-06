// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "UObject/Object.h"
#include "LuauFlowVisLogProxy.generated.h"

UCLASS(Transient)
class ULuauFlowVisLogProxy final : public UObject
{
    GENERATED_BODY()

public:
    UWorld* GetWorld() const override;
};
