// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "CoreMinimal.h"
#include "Engine/World.h"

#if ENABLE_VISUAL_LOG && !UE_BUILD_SHIPPING

#include "LuauFlowVisLogProxy.h"
#include "UObject/StrongObjectPtr.h"

class ULuauFlowSubsystem;

class FLuauFlowEditorVisLog
{
public:
    void Start();
    void Stop();

private:
    struct FObserver
    {
        FDelegateHandle Added;
        FDelegateHandle Removing;
        FDelegateHandle Outbound;
        FDelegateHandle AfterStep;
        TStrongObjectPtr<ULuauFlowVisLogProxy> Proxy;
        uint64 RuntimeId = 0;
        uint64 GhostDrops = 0;
        uint32 LastFrame = 0;
        bool bFaultLogged = false;
    };

    void OnWorldInitialized(UWorld* World, const UWorld::InitializationValues);
    void OnWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources);
    void Attach(UWorld* World);
    void AttachInstance(ULuauFlowSubsystem& Instance);
    void DetachInstance(ULuauFlowSubsystem& Instance);
    void Detach(ULuauFlowSubsystem& Subsystem, FObserver& Observer);
    void RecordFrame(ULuauFlowSubsystem& Subsystem, const uint8* Data, uint32 Size, uint32 Count, uint32 Frame);

    FDelegateHandle WorldInitialized;
    FDelegateHandle WorldCleanup;
    TMap<TWeakObjectPtr<ULuauFlowSubsystem>, FObserver> Observers;
};

#endif
