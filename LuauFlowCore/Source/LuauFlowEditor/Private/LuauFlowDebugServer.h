// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Containers/Queue.h"
#include "HAL/Runnable.h"
#include "LuauFlowEditorTools.h"
#include "Templates/Atomic.h"

class FJsonObject;
class FRunnableThread;
class FSocket;

class FLuauFlowDebugServer final : public LuauFlowEditor::IDebugServer, private FRunnable
{
public:
    explicit FLuauFlowDebugServer(TUniqueFunction<ULuauFlowSubsystem*()> InResolveSubsystem);
    virtual ~FLuauFlowDebugServer() override;
    bool Start(uint16 RequestedPort);
    uint16 GetPort() const override { return Port; }
    void Tick() override;
    void EndSession() override;

private:
    struct FIncoming
    {
        uint32 Connection = 0;
        TSharedPtr<FJsonObject> Request;
        bool bDisconnected = false;
    };

    struct FOutgoing
    {
        uint32 Connection = 0;
        TArray<uint8> Bytes;
        bool bClose = false;
    };

    struct FVariableReference
    {
        int32 FrameId = 0;
        int32 TableId = 0;
        bool bUpvalues = false;
    };

    uint32 Run() override;
    void Stop() override { bStopping.Store(true); }
    bool ReadMessages(TArray<uint8>& Buffer, uint32 Connection);
    void HandleRequest(const FJsonObject& Request);
    void Send(TSharedRef<FJsonObject> Message, bool bClose = false);
    void Emit(const TCHAR* Event, const TSharedPtr<FJsonObject>& Body = nullptr, bool bClose = false);
    void PollStopped();
    void Detach();
    FString ToVirtualSource(const FString& Path, const ULuauFlowSubsystem& Flow) const;
    FString ToClientSource(const FString& Source, const ULuauFlowSubsystem& Flow) const;
    int32 ReferenceVariable(FVariableReference Reference);

    // The worker owns the client socket. It only exchanges protocol messages with the GameThread.
    FSocket* Listener = nullptr;
    FRunnableThread* Thread = nullptr;
    uint16 Port = 0;
    TAtomic<bool> bStopping{false};
    TAtomic<uint32> AbortConnection{0};
    TAtomic<int32> PendingRequests{0};
    TAtomic<int32> PendingResponses{0};
    TQueue<FIncoming, EQueueMode::Spsc> Incoming;
    TQueue<FOutgoing, EQueueMode::Spsc> Outgoing;

    TUniqueFunction<ULuauFlowSubsystem*()> ResolveSubsystem;
    TWeakObjectPtr<ULuauFlowSubsystem> Attached;
    uint64 RuntimeId = 0;
    uint32 ActiveConnection = 0;
    uint32 LastClosedConnection = 0;
    int32 NextSequence = 1;
    int32 NextVariableId = 1;
    int32 LineOffset = 0;
    int32 FirstColumn = 1;
    bool bInitialized = false;
    bool bConfigured = false;
    bool bReportedStop = false;
    FString CoreScripts;
    TMap<int32, FVariableReference> Variables;
};
