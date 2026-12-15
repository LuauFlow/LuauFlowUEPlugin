// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowAnimInstance.h"

#include "Animation/AnimInstanceProxy.h"
#include "GameFramework/Actor.h"
#include "LuauFlowActorSubsystem.h"
#include "LuauFlowComponent.h"
#include "LuauFlowSubsystem.h"
#include "luauflow/generated/CorePresentation.buffer.gen.hpp"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowAnimInstance)

void ULuauFlowAnimInstance::NativeUpdateAnimation(float DeltaSeconds)
{
    Super::NativeUpdateAnimation(DeltaSeconds);
    CaptureAnimSnapshotOnGameThread();
}

void ULuauFlowAnimInstance::CaptureAnimSnapshotOnGameThread()
{
    check(IsInGameThread());
    // Explicit captures share the same evaluation fence as the engine's animation pre-update.
    GetProxyOnGameThread<FAnimInstanceProxy>();

    Snapshot = {};
    const AActor* Owner = GetOwningActor();
    const ULuauFlowComponent* Component = Owner ? Owner->FindComponentByClass<ULuauFlowComponent>() : nullptr;
    if (!Component || !Component->bEnableSyncedStatePresentation)
    {
        return;
    }

    Snapshot.State = Component->SyncedState;
    UWorld* World = Owner->GetWorld();
    if (!World)
    {
        return;
    }
    const ULuauFlowSubsystem* Flow = ULuauFlowSubsystem::Find(World, Component->GetBindingRuntimeKey());
    const AActor* Target = nullptr;
    if (Flow && Flow->ShouldRunVM())
    {
        const ULuauFlowActorSubsystem* Actors = ULuauFlowActorSubsystem::Find(World, Component->GetBindingRuntimeKey());
        if (Actors && Snapshot.State.LookAt.GetEntityId() != 0)
        {
            Target = Actors->ResolveActorByEntityId(Snapshot.State.LookAt.GetEntityId());
        }
    }
    else
    {
        Target = Component->ReplicatedLookAtActor.Get();
    }
    if (Target)
    {
        Snapshot.LookAtLocation = Target->GetActorLocation();
        Snapshot.bHasLookAt = true;
    }
}

void ULuauFlowAnimInstance::NativeThreadSafeUpdateAnimation(float DeltaSeconds)
{
    Super::NativeThreadSafeUpdateAnimation(DeltaSeconds);
    using lf::gen::CorePresentation::StateFlags;
    const uint32 Flags = Snapshot.State.StateFlags;
    this->StateFlags = Flags;
    Stance = Snapshot.State.Stance;
    LookAtLocation = Snapshot.LookAtLocation;
    bHasLookAt = Snapshot.bHasLookAt;
    bIsMoving = (Flags & static_cast<uint32>(StateFlags::Moving)) != 0;
    bIsDead = (Flags & static_cast<uint32>(StateFlags::Dead)) != 0;
    bIsStunned = (Flags & static_cast<uint32>(StateFlags::Stunned)) != 0;
    bIsInteracting = (Flags & static_cast<uint32>(StateFlags::Interacting)) != 0;
}
