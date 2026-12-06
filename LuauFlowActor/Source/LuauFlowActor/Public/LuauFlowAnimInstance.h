// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Animation/AnimInstance.h"
#include "LuauFlowPresentationTypes.h"
#include "LuauFlowAnimInstance.generated.h"

struct FLuauFlowAnimSnapshot
{
    FLuauFlowSyncedState State;
    FVector LookAtLocation = FVector::ZeroVector;
    bool bHasLookAt = false;
};

UCLASS(Transient, Blueprintable)
class LUAUFLOWACTOR_API ULuauFlowAnimInstance : public UAnimInstance
{
    GENERATED_BODY()

public:
    void NativeUpdateAnimation(float DeltaSeconds) override;
    void NativeThreadSafeUpdateAnimation(float DeltaSeconds) override;
    void CaptureAnimSnapshotOnGameThread();

    UPROPERTY(Transient, BlueprintReadOnly, Category = "LuauFlow")
    int64 StateFlags = 0;

    UPROPERTY(Transient, BlueprintReadOnly, Category = "LuauFlow")
    uint8 Stance = 0;

    UPROPERTY(Transient, BlueprintReadOnly, Category = "LuauFlow")
    FVector LookAtLocation = FVector::ZeroVector;

    UPROPERTY(Transient, BlueprintReadOnly, Category = "LuauFlow")
    bool bHasLookAt = false;

    UPROPERTY(Transient, BlueprintReadOnly, Category = "LuauFlow")
    bool bIsMoving = false;

    UPROPERTY(Transient, BlueprintReadOnly, Category = "LuauFlow")
    bool bIsDead = false;

    UPROPERTY(Transient, BlueprintReadOnly, Category = "LuauFlow")
    bool bIsStunned = false;

    UPROPERTY(Transient, BlueprintReadOnly, Category = "LuauFlow")
    bool bIsInteracting = false;

private:
    FLuauFlowAnimSnapshot Snapshot;
};
