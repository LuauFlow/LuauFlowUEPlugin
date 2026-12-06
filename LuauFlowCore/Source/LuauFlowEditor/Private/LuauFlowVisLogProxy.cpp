// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowVisLogProxy.h"

#include "Engine/World.h"

UWorld* ULuauFlowVisLogProxy::GetWorld() const
{
    return Cast<UWorld>(GetOuter());
}
