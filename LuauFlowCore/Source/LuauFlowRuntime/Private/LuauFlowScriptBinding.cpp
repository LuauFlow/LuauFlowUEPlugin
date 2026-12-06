// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowScriptBinding.h"

#include "Engine/World.h"
#include "LuauFlowSubsystem.h"
#include "LuauFlowUEConvert.h"
#include "Templates/UnrealTemplate.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowScriptBinding)

bool ULuauFlowScriptBinding::Start(UWorld* World)
{
    check(IsInGameThread());
    if (bActive || bClosedPendingDestroy || !Executor || ScriptModule.IsEmpty())
    {
        return false;
    }
    ULuauFlowSubsystem* Flow = World ? World->GetSubsystem<ULuauFlowSubsystem>() : nullptr;
    if (!Flow || Flow->GetVMState() != ELuauFlowVMState::Running ||
        Flow->GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::HostLifecycleAuto)
    {
        return false;
    }

    const lf::NameId Script = Flow->InternName(ScriptModule);
    if (Script == 0)
    {
        return false;
    }
    const uint64 RuntimeId = Flow->GetRuntimeId();
    const FLuauFlowHandle Handle = Flow->CreateEntity(ELuauFlowHostType::Virtual, Script, SpawnFlags, 0, Seed);
    if (!Handle.IsValid() || Flow->GetRuntimeId() != RuntimeId || Flow->GetVMState() != ELuauFlowVMState::Running)
    {
        return false;
    }

    Subsystem = Flow;
    BoundRuntimeId = RuntimeId;
    BoundHandle = Handle;
    ActiveExecutor = Executor;
    bActive = true;
    Flow->ScriptBindings.Add(Handle.Raw, this);
    return true;
}

bool ULuauFlowScriptBinding::PostSignal(FName SignalName, int32 Param, FLuauFlowHandle Other)
{
    check(IsInGameThread());
    ULuauFlowSubsystem* Flow = Subsystem.Get();
    if (!bActive || !Flow || Flow->GetRuntimeId() != BoundRuntimeId || SignalName.IsNone())
    {
        return false;
    }
    const lf::NameId Name = Flow->InternName(SignalName.ToString());
    return Name != 0 && PostMessage(lf::gen::Core::Signal{Name, Param, LuauFlow::FromUE(Other)});
}

bool ULuauFlowScriptBinding::WriteInboundRaw(uint16 MessageId, const void* Payload, uint16 Size)
{
    check(IsInGameThread());
    ULuauFlowSubsystem* Flow = Subsystem.Get();
    return bActive && Flow && BoundRuntimeId == Flow->GetRuntimeId() &&
        Flow->WriteInboundRaw(MessageId, BoundHandle, Payload, Size) == lf::BufferStatus::Ok;
}

void ULuauFlowScriptBinding::Revoke()
{
    if (bActive)
    {
        bActive = false;
        bClosedPendingDestroy = true;
        TGuardValue<bool> Stopping(bStopping, true);
        const auto StoppingExecutor = MoveTemp(ActiveExecutor);
        StoppingExecutor->OnBindingStopping(BoundHandle);
    }
}

void ULuauFlowScriptBinding::Stop(uint8 Reason)
{
    check(IsInGameThread());
    if (!bActive)
    {
        return;
    }
    const uint64 RuntimeId = BoundRuntimeId;
    const FLuauFlowHandle Handle = BoundHandle;
    StopReason = Reason;
    Revoke();
    if (ULuauFlowSubsystem* Flow = Subsystem.Get(); Flow && BoundRuntimeId == RuntimeId && BoundHandle == Handle &&
        Flow->GetRuntimeId() == RuntimeId)
    {
        if (Flow->GetVMState() == ELuauFlowVMState::Running)
        {
            Flow->DestroyEntity(Handle, Reason);
        }
        else if (Flow->GetVMState() == ELuauFlowVMState::DebugPaused)
        {
            Flow->PendingBindingStops.Add(Handle.Raw);
        }
    }
}

bool ULuauFlowScriptBinding::ResetForRebind()
{
    Stop();
    return !bActive && !bClosedPendingDestroy;
}

void ULuauFlowScriptBinding::ClearIdentity()
{
    Subsystem.Reset();
    BoundRuntimeId = 0;
    BoundHandle = {};
    bClosedPendingDestroy = false;
}

void ULuauFlowScriptBinding::RuntimeUnavailable(uint64 OldRuntimeId, ELuauFlowRuntimeUnavailableReason Reason)
{
    const auto UnavailableExecutor = ActiveExecutor;
    Revoke();
    ClearIdentity();
    if (UnavailableExecutor)
    {
        UnavailableExecutor->OnRuntimeUnavailable(OldRuntimeId, Reason);
    }
}
