// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowTypes.h"
#include "UObject/Object.h"
#include "LuauFlowScriptBinding.generated.h"

class ULuauFlowSubsystem;
class UWorld;
namespace lf { struct MessageView; }

enum class ELuauFlowRuntimeUnavailableReason : uint8
{
    BootFailed,
    Faulted,
    Reset,
    WorldTeardown
};

class ILuauFlowVirtualIntentExecutor
{
public:
    virtual ~ILuauFlowVirtualIntentExecutor() = default;
    virtual bool SupportsIntent(uint16 MessageId) const = 0;
    virtual bool ExecuteIntent(FLuauFlowHandle LogicalHandle, const lf::MessageView& Msg,
        const FLuauFlowActionTicket* OptionalTicket) = 0;
    virtual void CancelAction(FLuauFlowHandle LogicalHandle, uint32 Token) = 0;
    virtual void OnBindingStopping(FLuauFlowHandle LogicalHandle) = 0;
    virtual void HandleRequestDespawn(FLuauFlowHandle LogicalHandle, uint8 Reason) = 0;
    virtual void OnRuntimeUnavailable(uint64 OldRuntimeId, ELuauFlowRuntimeUnavailableReason Reason) {}
};

// Configure on the game thread before Start. The host owns the binding's lifecycle.
UCLASS(BlueprintType)
class LUAUFLOWRUNTIME_API ULuauFlowScriptBinding : public UObject
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = "LuauFlow")
    FString ScriptModule;

    UPROPERTY(EditAnywhere, Category = "LuauFlow")
    uint32 SpawnFlags = 0;

    UPROPERTY(EditAnywhere, Category = "LuauFlow")
    uint32 Seed = 0;

    TSharedPtr<ILuauFlowVirtualIntentExecutor> Executor;

    uint32 RuntimeKey = 0;
    bool Start(UWorld* World);
    bool PostSignal(FName SignalName, int32 Param = 0, FLuauFlowHandle Other = {});
    bool WriteInboundRaw(uint16 MessageId, const void* Payload, uint16 Size);
    template<typename TMsg> bool PostMessage(const TMsg& Msg)
    {
        return WriteInboundRaw(TMsg::MessageId, &Msg, TMsg::WireSize);
    }
    void Stop(uint8 Reason = 0);
    bool ResetForRebind();
    bool IsActive() const { return bActive; }
    FLuauFlowHandle GetHandle() const { return BoundHandle; }
    uint64 GetRuntimeId() const { return BoundRuntimeId; }
    TSharedPtr<ILuauFlowVirtualIntentExecutor> GetExecutor() const { return ActiveExecutor; }

private:
    friend class ULuauFlowSubsystem;

    void Revoke();
    void ClearIdentity();
    void RuntimeUnavailable(uint64 OldRuntimeId, ELuauFlowRuntimeUnavailableReason Reason);

    TWeakObjectPtr<ULuauFlowSubsystem> Subsystem;
    TSharedPtr<ILuauFlowVirtualIntentExecutor> ActiveExecutor;
    FLuauFlowHandle BoundHandle;
    uint64 BoundRuntimeId = 0;
    uint8 StopReason = 0;
    bool bActive = false;
    bool bClosedPendingDestroy = false;
    bool bStopping = false;
};
