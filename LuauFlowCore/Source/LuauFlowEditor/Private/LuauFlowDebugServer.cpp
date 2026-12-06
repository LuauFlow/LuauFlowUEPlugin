// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowDebugServer.h"

#include "Common/TcpSocketBuilder.h"
#include "Dom/JsonObject.h"
#include "HAL/PlatformProcess.h"
#include "HAL/RunnableThread.h"
#include "Interfaces/IPluginManager.h"
#include "LuauFlowEditorToolPaths.h"
#include "LuauFlowSubsystem.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

namespace
{
constexpr int32 MaxHeader = 4096;
constexpr int32 MaxPayload = 1024 * 1024;
constexpr int32 MaxQueuedMessages = 128;
constexpr int32 ThreadId = 1;

TSharedRef<FJsonObject> Object() { return MakeShared<FJsonObject>(); }

void CloseSocket(FSocket*& Socket)
{
    if (Socket)
    {
        Socket->Close();
        ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
        Socket = nullptr;
    }
}

int32 HeaderEnd(const TArray<uint8>& Buffer)
{
    for (int32 Index = 0; Index + 3 < FMath::Min(Buffer.Num(), MaxHeader); ++Index)
    {
        if (Buffer[Index] == '\r' && Buffer[Index + 1] == '\n' && Buffer[Index + 2] == '\r' && Buffer[Index + 3] == '\n')
        {
            return Index;
        }
    }
    return INDEX_NONE;
}

FString StringField(const FJsonObject& ObjectValue, const TCHAR* Name)
{
    FString Value;
    ObjectValue.TryGetStringField(Name, Value);
    return Value;
}

int32 IntField(const FJsonObject& ObjectValue, const TCHAR* Name, int32 Default = 0)
{
    int32 Value = Default;
    ObjectValue.TryGetNumberField(Name, Value);
    return Value;
}

TSharedPtr<FJsonObject> ObjectField(const FJsonObject& ObjectValue, const TCHAR* Name)
{
    const TSharedPtr<FJsonObject>* Found = nullptr;
    return ObjectValue.TryGetObjectField(Name, Found) ? *Found : nullptr;
}

FString Normalize(FString Path)
{
    FPaths::NormalizeFilename(Path);
    FPaths::CollapseRelativeDirectories(Path);
    return Path;
}
}

FLuauFlowDebugServer::FLuauFlowDebugServer(TUniqueFunction<ULuauFlowSubsystem*()> InResolveSubsystem)
    : ResolveSubsystem(MoveTemp(InResolveSubsystem))
{
    if (const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("LuauFlowCore")))
    {
        CoreScripts = FLuauFlowEditorToolPaths::Resolve(Plugin->GetBaseDir(), FPaths::ProjectDir()).CoreScriptsDir;
    }
}

FLuauFlowDebugServer::~FLuauFlowDebugServer()
{
    EndSession();
    Stop();
    if (Thread)
    {
        Thread->WaitForCompletion();
        delete Thread;
    }
    CloseSocket(Listener);
}

bool FLuauFlowDebugServer::Start(uint16 RequestedPort)
{
    Listener = FTcpSocketBuilder(TEXT("LuauFlow DAP listener")).AsNonBlocking()
        .BoundToEndpoint(FIPv4Endpoint(FIPv4Address(127, 0, 0, 1), RequestedPort)).Listening(1);
    if (!Listener)
    {
        return false;
    }
    const TSharedRef<FInternetAddr> Address = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->CreateInternetAddr();
    Listener->GetAddress(*Address);
    Port = static_cast<uint16>(Address->GetPort());
    Thread = FRunnableThread::Create(this, TEXT("LuauFlowDAP"));
    return Thread != nullptr;
}

uint32 FLuauFlowDebugServer::Run()
{
    FSocket* Client = nullptr;
    uint32 Connection = 0;
    TArray<uint8> Received;
    FOutgoing Sending;
    int32 Sent = 0;
    const auto Disconnect = [&]
    {
        CloseSocket(Client);
        ++PendingRequests;
        Incoming.Enqueue(FIncoming{Connection, nullptr, true});
        Received.Reset();
        Sending = {};
        Sent = 0;
    };
    while (!bStopping.Load())
    {
        if (!Client)
        {
            bool bPending = false;
            if (PendingRequests.Load() >= MaxQueuedMessages || !Listener->HasPendingConnection(bPending) || !bPending)
            {
                FPlatformProcess::SleepNoStats(0.005f);
                continue;
            }
            Client = Listener->Accept(TEXT("LuauFlow DAP client"));
            if (!Client)
            {
                continue;
            }
            ++Connection;
            Client->SetNonBlocking(true);
            Client->SetNoDelay(true);
        }
        if (AbortConnection.Load() == Connection)
        {
            Disconnect();
            continue;
        }

        while (Sending.Bytes.IsEmpty() && Outgoing.Dequeue(Sending))
        {
            --PendingResponses;
            if (Sending.Connection == Connection)
            {
                break;
            }
            Sending = {};
        }
        if (!Sending.Bytes.IsEmpty() && Client->Wait(ESocketWaitConditions::WaitForWrite, FTimespan::Zero()))
        {
            int32 Count = 0;
            if (!Client->Send(Sending.Bytes.GetData() + Sent, Sending.Bytes.Num() - Sent, Count))
            {
                if (ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->GetLastErrorCode() != SE_EWOULDBLOCK)
                {
                    Disconnect();
                    continue;
                }
                Count = 0;
            }
            Sent += Count;
            if (Sent == Sending.Bytes.Num())
            {
                if (Sending.bClose)
                {
                    Client->Shutdown(ESocketShutdownMode::Write);
                    Disconnect();
                    continue;
                }
                Sending = {};
                Sent = 0;
            }
        }
        if (Client->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromMilliseconds(5)))
        {
            uint8 Bytes[8192];
            int32 Count = 0;
            if (!Client->Recv(Bytes, UE_ARRAY_COUNT(Bytes), Count))
            {
                Disconnect();
                continue;
            }
            if (Count == 0)
            {
                continue;
            }
            Received.Append(Bytes, Count);
            if (!ReadMessages(Received, Connection))
            {
                Disconnect();
            }
        }
    }
    CloseSocket(Client);
    return 0;
}

bool FLuauFlowDebugServer::ReadMessages(TArray<uint8>& Buffer, uint32 Connection)
{
    while (!Buffer.IsEmpty())
    {
        const int32 End = HeaderEnd(Buffer);
        if (End == INDEX_NONE)
        {
            return Buffer.Num() < MaxHeader;
        }
        const FUTF8ToTCHAR Header(reinterpret_cast<const UTF8CHAR*>(Buffer.GetData()), End);
        TArray<FString> Lines;
        FString(Header.Length(), Header.Get()).ParseIntoArrayLines(Lines, false);
        int32 Length = INDEX_NONE;
        for (const FString& Line : Lines)
        {
            FString Key, Value;
            if (Line.Split(TEXT(":"), &Key, &Value) && Key.Equals(TEXT("Content-Length"), ESearchCase::IgnoreCase))
            {
                if (Length != INDEX_NONE || !LexTryParseString(Length, *Value.TrimStartAndEnd()) || Length <= 0 || Length > MaxPayload)
                {
                    return false;
                }
            }
        }
        if (Length == INDEX_NONE)
        {
            return false;
        }
        const int32 Start = End + 4;
        if (Buffer.Num() - Start < Length)
        {
            return true;
        }
        const FUTF8ToTCHAR Text(reinterpret_cast<const UTF8CHAR*>(Buffer.GetData() + Start), Length);
        TSharedPtr<FJsonObject> Request;
        if (PendingRequests.Load() >= MaxQueuedMessages ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(FString(Text.Length(), Text.Get())), Request) || !Request)
        {
            return false;
        }
        ++PendingRequests;
        Incoming.Enqueue(FIncoming{Connection, MoveTemp(Request), false});
        Buffer.RemoveAt(0, Start + Length, EAllowShrinking::No);
    }
    return true;
}

void FLuauFlowDebugServer::Send(TSharedRef<FJsonObject> Message, bool bClose)
{
    if (!ActiveConnection)
    {
        return;
    }
    if (PendingResponses.Load() >= MaxQueuedMessages)
    {
        AbortConnection.Store(ActiveConnection);
        return;
    }
    Message->SetNumberField(TEXT("seq"), NextSequence++);
    FString Json;
    FJsonSerializer::Serialize(Message, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json));
    const FTCHARToUTF8 Payload(*Json);
    if (Payload.Length() > MaxPayload)
    {
        AbortConnection.Store(ActiveConnection);
        return;
    }
    const FString Header = FString::Printf(TEXT("Content-Length: %d\r\n\r\n"), Payload.Length());
    const FTCHARToUTF8 HeaderUtf8(*Header);
    FOutgoing Packet;
    Packet.Connection = ActiveConnection;
    Packet.bClose = bClose;
    Packet.Bytes.Reserve(HeaderUtf8.Length() + Payload.Length());
    Packet.Bytes.Append(reinterpret_cast<const uint8*>(HeaderUtf8.Get()), HeaderUtf8.Length());
    Packet.Bytes.Append(reinterpret_cast<const uint8*>(Payload.Get()), Payload.Length());
    ++PendingResponses;
    Outgoing.Enqueue(MoveTemp(Packet));
}

void FLuauFlowDebugServer::Emit(const TCHAR* Event, const TSharedPtr<FJsonObject>& Body, bool bClose)
{
    const auto Message = Object();
    Message->SetStringField(TEXT("type"), TEXT("event"));
    Message->SetStringField(TEXT("event"), Event);
    if (Body)
    {
        Message->SetObjectField(TEXT("body"), Body);
    }
    Send(Message, bClose);
}

void FLuauFlowDebugServer::Detach()
{
    if (ULuauFlowSubsystem* Flow = Attached.Get(); Flow && Flow->GetRuntimeId() == RuntimeId)
    {
        Flow->DetachDebugger();
    }
    Attached.Reset();
    RuntimeId = 0;
    bInitialized = bConfigured = bReportedStop = false;
    Variables.Reset();
}

void FLuauFlowDebugServer::EndSession()
{
    check(IsInGameThread());
    if (ActiveConnection)
    {
        Emit(TEXT("terminated"), nullptr, true);
        LastClosedConnection = ActiveConnection;
        ActiveConnection = 0;
    }
    Detach();
}

void FLuauFlowDebugServer::Tick()
{
    check(IsInGameThread());
    if (RuntimeId)
    {
        const ULuauFlowSubsystem* Flow = Attached.Get();
        if (!Flow || Flow->GetRuntimeId() != RuntimeId || Flow->GetVMState() == ELuauFlowVMState::Faulted)
        {
            EndSession();
        }
    }
    FIncoming Packet;
    int32 Budget = MaxQueuedMessages;
    while (Budget-- > 0 && Incoming.Dequeue(Packet))
    {
        --PendingRequests;
        if (Packet.bDisconnected)
        {
            if (Packet.Connection == ActiveConnection)
            {
                ActiveConnection = 0;
                Detach();
            }
            LastClosedConnection = Packet.Connection;
            continue;
        }
        if (Packet.Connection == LastClosedConnection)
        {
            continue;
        }
        if (ActiveConnection != Packet.Connection)
        {
            Detach();
            ActiveConnection = Packet.Connection;
            NextSequence = NextVariableId = 1;
            LineOffset = 0;
            FirstColumn = 1;
        }
        HandleRequest(*Packet.Request);
    }
    PollStopped();
}

void FLuauFlowDebugServer::PollStopped()
{
    const ULuauFlowSubsystem* Flow = Attached.Get();
    if (bConfigured && Flow && Flow->GetVMState() == ELuauFlowVMState::DebugPaused && !bReportedStop)
    {
        const auto Body = Object();
        const auto Reason = Flow->GetDebugStopReason();
        Body->SetStringField(TEXT("reason"), Reason == ELuauFlowDebugStop::Breakpoint ? TEXT("breakpoint") :
            Reason == ELuauFlowDebugStop::Step ? TEXT("step") : TEXT("pause"));
        Body->SetNumberField(TEXT("threadId"), ThreadId);
        Body->SetBoolField(TEXT("allThreadsStopped"), true);
        Emit(TEXT("stopped"), Body);
        bReportedStop = true;
    }
}

FString FLuauFlowDebugServer::ToVirtualSource(const FString& Path, const ULuauFlowSubsystem& Flow) const
{
    if (Path.StartsWith(TEXT("@")))
    {
        return Normalize(Path);
    }
    const FString Full = Normalize(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), Path));
    FString Match;
    int32 BestLength = 0;
    const auto MatchRoot = [&](const FString& Alias, const FString& Directory)
    {
        const FString Prefix = Normalize(Directory) + TEXT("/");
        if (Prefix.Len() > BestLength && Full.StartsWith(Prefix, ESearchCase::IgnoreCase))
        {
            BestLength = Prefix.Len();
            Match = TEXT("@") + Alias / Full.Mid(BestLength);
        }
    };
    for (const auto& Root : Flow.GetScriptRoots())
    {
        MatchRoot(Root.Key, Root.Value);
    }
    if (!CoreScripts.IsEmpty())
    {
        MatchRoot(TEXT("luauflow"), CoreScripts / TEXT("LuauFlow"));
        MatchRoot(TEXT("luauflow-gen"), CoreScripts / TEXT("Generated"));
    }
    return Match;
}

FString FLuauFlowDebugServer::ToClientSource(const FString& Source, const ULuauFlowSubsystem& Flow) const
{
    int32 Slash = 0;
    if (!Source.StartsWith(TEXT("@")) || !Source.FindChar(TEXT('/'), Slash))
    {
        return Source;
    }
    const FString Alias = Source.Mid(1, Slash - 1);
    const FString Relative = Source.Mid(Slash + 1) + TEXT(".luau");
    if (!CoreScripts.IsEmpty() && (Alias == TEXT("luauflow") || Alias == TEXT("luauflow-gen")))
    {
        const FString Checkout = CoreScripts / (Alias == TEXT("luauflow") ? TEXT("LuauFlow") : TEXT("Generated")) / Relative;
        if (FPaths::FileExists(Checkout))
        {
            return Checkout;
        }
    }
    const FString* Root = Flow.GetScriptRoots().Find(Alias);
    return Root ? *Root / Relative : Source;
}

int32 FLuauFlowDebugServer::ReferenceVariable(FVariableReference Reference)
{
    if (Variables.Num() >= 4096)
    {
        return 0;
    }
    const int32 Id = NextVariableId++;
    Variables.Add(Id, Reference);
    return Id;
}

void FLuauFlowDebugServer::HandleRequest(const FJsonObject& Request)
{
    if (StringField(Request, TEXT("type")) != TEXT("request"))
    {
        return;
    }
    const FString Command = StringField(Request, TEXT("command"));
    const auto Response = Object();
    Response->SetStringField(TEXT("type"), TEXT("response"));
    Response->SetStringField(TEXT("command"), Command);
    Response->SetNumberField(TEXT("request_seq"), IntField(Request, TEXT("seq")));
    const auto Body = Object();
    const auto Reply = [&](const TCHAR* Error = nullptr)
    {
        Response->SetBoolField(TEXT("success"), Error == nullptr);
        if (Error)
        {
            Response->SetStringField(TEXT("message"), Error);
        }
        else
        {
            Response->SetObjectField(TEXT("body"), Body);
        }
        Send(Response);
    };
    const TSharedPtr<FJsonObject> Args = ObjectField(Request, TEXT("arguments"));
    const FJsonObject Empty;
    const FJsonObject& Arguments = Args ? *Args : Empty;
    ULuauFlowSubsystem* Flow = Attached.Get();

    if (Command == TEXT("initialize") && !bInitialized)
    {
        bool bLinesStartAt1 = true, bColumnsStartAt1 = true;
        Arguments.TryGetBoolField(TEXT("linesStartAt1"), bLinesStartAt1);
        Arguments.TryGetBoolField(TEXT("columnsStartAt1"), bColumnsStartAt1);
        LineOffset = bLinesStartAt1 ? 0 : 1;
        FirstColumn = bColumnsStartAt1 ? 1 : 0;
        bInitialized = true;
        Body->SetBoolField(TEXT("supportsConfigurationDoneRequest"), true);
        Body->SetBoolField(TEXT("supportsConditionalBreakpoints"), true);
        Reply();
    }
    else if (Command == TEXT("disconnect"))
    {
        Reply();
        EndSession();
    }
    else if (Command == TEXT("attach") && bInitialized && !Flow)
    {
        Flow = ResolveSubsystem ? ResolveSubsystem() : nullptr;
        if (!Flow || !Flow->AttachDebugger())
        {
            Reply(TEXT("Start a PIE world with a running loose-source LuauFlow VM before attaching."));
            return;
        }
        Attached = Flow;
        RuntimeId = Flow->GetRuntimeId();
        Reply();
        Emit(TEXT("initialized"));
    }
    else if (!Flow)
    {
        Reply(TEXT("Attach to a LuauFlow VM first."));
    }
    else if (Command == TEXT("configurationDone") || Command == TEXT("setExceptionBreakpoints"))
    {
        bConfigured |= Command == TEXT("configurationDone");
        Reply();
    }
    else if (Command == TEXT("setBreakpoints"))
    {
        const TSharedPtr<FJsonObject> Source = ObjectField(Arguments, TEXT("source"));
        const FString Path = Source ? ToVirtualSource(StringField(*Source, TEXT("path")), *Flow) : FString();
        const TArray<TSharedPtr<FJsonValue>>* Requested = nullptr;
        TArray<FLuauFlowDebugBreakpoint> Breakpoints;
        if (Arguments.TryGetArrayField(TEXT("breakpoints"), Requested))
        {
            if (Requested->Num() > 1024)
            {
                Reply(TEXT("Too many source breakpoints."));
                return;
            }
            for (const auto& Value : *Requested)
            {
                const TSharedPtr<FJsonObject>* Entry = nullptr;
                if (!Value->TryGetObject(Entry))
                {
                    Reply(TEXT("Expected a source breakpoint object."));
                    return;
                }
                const int32 Line = IntField(**Entry, TEXT("line"), -1);
                Breakpoints.Add({Line >= 0 && Line < MAX_int32 ? Line + LineOffset : 0, StringField(**Entry, TEXT("condition"))});
            }
        }
        const bool bMapped = !Path.IsEmpty() && Flow->SetDebugBreakpoints(Path, Breakpoints);
        TArray<TSharedPtr<FJsonValue>> Values;
        for (const auto& Breakpoint : Breakpoints)
        {
            const auto Value = Object();
            const bool bVerified = bMapped && Breakpoint.bAccepted && Breakpoint.ResolvedLine > 0;
            Value->SetBoolField(TEXT("verified"), bVerified);
            Value->SetNumberField(TEXT("line"), bVerified ? Breakpoint.ResolvedLine - LineOffset : Breakpoint.Line - LineOffset);
            if (!bVerified)
            {
                Value->SetStringField(TEXT("message"), Breakpoint.bAccepted ? TEXT("Waiting for executable source at this location.") :
                    TEXT("Invalid source, line, or condition. Conditions accept local/upvalue fields and literal comparisons."));
            }
            Values.Add(MakeShared<FJsonValueObject>(Value));
        }
        Body->SetArrayField(TEXT("breakpoints"), MoveTemp(Values));
        Reply();
    }
    else if (Command == TEXT("threads"))
    {
        const auto Value = Object();
        Value->SetNumberField(TEXT("id"), ThreadId);
        Value->SetStringField(TEXT("name"), TEXT("LuauFlow"));
        Body->SetArrayField(TEXT("threads"), {MakeShared<FJsonValueObject>(Value)});
        Reply();
    }
    else if (Command == TEXT("pause"))
    {
        const bool bPaused = Flow->GetVMState() == ELuauFlowVMState::DebugPaused || Flow->RequestDebugPause();
        Reply(bPaused ? nullptr : TEXT("LuauFlow could not schedule a pause."));
    }
    else if (Flow->GetVMState() != ELuauFlowVMState::DebugPaused)
    {
        Reply(TEXT("The LuauFlow frame is running."));
    }
    else if (Command == TEXT("stackTrace"))
    {
        TArray<FLuauFlowDebugFrame> Frames;
        Flow->GetDebugStack(Frames);
        TArray<TSharedPtr<FJsonValue>> Values;
        const int32 First = FMath::Clamp(IntField(Arguments, TEXT("startFrame")), 0, Frames.Num());
        const int32 Levels = IntField(Arguments, TEXT("levels"));
        const int32 Count = Levels > 0 ? FMath::Min(Levels, Frames.Num() - First) : Frames.Num() - First;
        for (int32 Index = First; Index < First + Count; ++Index)
        {
            const auto& Frame = Frames[Index];
            const auto Location = Object();
            const FString Path = ToClientSource(Frame.Source, *Flow);
            Location->SetStringField(TEXT("name"), FPaths::GetCleanFilename(Path));
            Location->SetStringField(TEXT("path"), Path);
            const auto Value = Object();
            Value->SetNumberField(TEXT("id"), Frame.Id);
            Value->SetStringField(TEXT("name"), Frame.Name);
            Value->SetNumberField(TEXT("line"), Frame.Line - LineOffset);
            Value->SetNumberField(TEXT("column"), FirstColumn);
            Value->SetObjectField(TEXT("source"), Location);
            Values.Add(MakeShared<FJsonValueObject>(Value));
        }
        Body->SetArrayField(TEXT("stackFrames"), MoveTemp(Values));
        Body->SetNumberField(TEXT("totalFrames"), Frames.Num());
        Reply();
    }
    else if (Command == TEXT("scopes"))
    {
        TArray<TSharedPtr<FJsonValue>> Values;
        const int32 Frame = IntField(Arguments, TEXT("frameId"));
        for (const bool bUpvalues : {false, true})
        {
            const auto Value = Object();
            Value->SetStringField(TEXT("name"), bUpvalues ? TEXT("Upvalues") : TEXT("Locals"));
            Value->SetNumberField(TEXT("variablesReference"), ReferenceVariable({Frame, 0, bUpvalues}));
            Value->SetBoolField(TEXT("expensive"), false);
            Values.Add(MakeShared<FJsonValueObject>(Value));
        }
        Body->SetArrayField(TEXT("scopes"), MoveTemp(Values));
        Reply();
    }
    else if (Command == TEXT("variables"))
    {
        const FVariableReference* Reference = Variables.Find(IntField(Arguments, TEXT("variablesReference")));
        TArray<FLuauFlowDebugVariable> Native;
        if (!Reference || !(Reference->TableId ? Flow->GetDebugTable(Reference->TableId, Native) :
            Flow->GetDebugVariables(Reference->FrameId, Reference->bUpvalues, Native)))
        {
            Reply(TEXT("Invalid variable reference for this stop."));
            return;
        }
        TArray<TSharedPtr<FJsonValue>> Values;
        for (const auto& Variable : Native)
        {
            const auto Value = Object();
            Value->SetStringField(TEXT("name"), Variable.Name);
            Value->SetStringField(TEXT("value"), Variable.Value);
            Value->SetStringField(TEXT("type"), Variable.Type);
            Value->SetNumberField(TEXT("variablesReference"), Variable.TableId ? ReferenceVariable({0, Variable.TableId}) : 0);
            Values.Add(MakeShared<FJsonValueObject>(Value));
        }
        Body->SetArrayField(TEXT("variables"), MoveTemp(Values));
        Reply();
    }
    else
    {
        const TMap<FString, ELuauFlowDebugResume> Modes{
            {TEXT("continue"), ELuauFlowDebugResume::Continue}, {TEXT("next"), ELuauFlowDebugResume::StepOver},
            {TEXT("stepIn"), ELuauFlowDebugResume::StepInto}, {TEXT("stepOut"), ELuauFlowDebugResume::StepOut}
        };
        const auto* Mode = Modes.Find(Command);
        if (!Mode || !Flow->ResumeDebugStep(*Mode))
        {
            Reply(TEXT("Unsupported request or LuauFlow could not resume."));
            return;
        }
        Variables.Reset();
        bReportedStop = false;
        Body->SetBoolField(TEXT("allThreadsContinued"), true);
        Reply();
        const auto Continued = Object();
        Continued->SetNumberField(TEXT("threadId"), ThreadId);
        Continued->SetBoolField(TEXT("allThreadsContinued"), true);
        Emit(TEXT("continued"), Continued);
        PollStopped();
    }
}

TUniquePtr<LuauFlowEditor::IDebugServer> LuauFlowEditor::StartDebugServer(uint16 Port,
    TUniqueFunction<ULuauFlowSubsystem*()> ResolveSubsystem)
{
    check(IsInGameThread());
    auto Server = MakeUnique<FLuauFlowDebugServer>(MoveTemp(ResolveSubsystem));
    if (!Server->Start(Port))
    {
        return nullptr;
    }
    return Server;
}
